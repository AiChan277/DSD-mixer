#include "Control/TelemetryShmWriter.h"
#include "Audio/AudioEngine.h"
#include "Channel/AudioChannel.h"
#include "Channel/ChannelManager.h"
#include "Graph/MixerBusBank.h"
#include "Output/OutputBus.h"
#include "Output/OutputManager.h"

#ifdef _WIN32
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>

namespace dsd::control
{
    namespace
    {
        std::wstring utf8ToWide(const std::string& s)
        {
            if (s.empty())
                return {};
#ifdef _WIN32
            const int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
            if (needed <= 0)
                return {};
            std::wstring out(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), needed);
            return out;
#else
            return std::wstring(s.begin(), s.end());
#endif
        }

        uint64_t monotonicMicros() noexcept
        {
            const auto now = std::chrono::steady_clock::now().time_since_epoch();
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
        }

        void copyMeterValues(const MeterValues& mv, TelemetryMeterSlot& dst, float grDb, bool limiterActive) noexcept
        {
            dst.peakL           = mv.peakL.load(std::memory_order_relaxed);
            dst.peakR           = mv.peakR.load(std::memory_order_relaxed);
            dst.rmsL            = mv.rmsL.load(std::memory_order_relaxed);
            dst.rmsR            = mv.rmsR.load(std::memory_order_relaxed);
            dst.peakHoldL       = mv.peakHoldL.load(std::memory_order_relaxed);
            dst.peakHoldR       = mv.peakHoldR.load(std::memory_order_relaxed);
            dst.gainReductionDb = grDb;
            dst.clipFlags       = (mv.clipped.load(std::memory_order_relaxed) ? DSD_TELEMETRY_CLIP_POST : 0u)
                                | (limiterActive ? DSD_TELEMETRY_LIMITER_ACT : 0u);
        }

        void copyLoudnessValues(const LoudnessMeter& lm, float targetLufs, TelemetryLoudnessSlot& dst) noexcept
        {
            dst.momentaryLufs  = lm.getMomentaryLufs();
            dst.shortTermLufs  = lm.getShortTermLufs();
            dst.integratedLufs = lm.getIntegratedLufs();
            dst.truePeakDb     = lm.getTruePeakMaxDb();
            dst.targetLufs     = targetLufs;
            dst.valid          = 1u;
        }
    } // namespace

    TelemetryShmWriter::TelemetryShmWriter(AudioEngine& engine,
                                           const std::string& shmNameOverride,
                                           int publishHz)
        : engine_(engine),
          shmName_(shmNameOverride.empty() ? buildCanonicalTelemetryShmNameUtf8() : shmNameOverride),
          publishHz_(std::clamp(publishHz, 1, 240))
    {
    }

    TelemetryShmWriter::~TelemetryShmWriter()
    {
        stop();
    }

    bool TelemetryShmWriter::start()
    {
#ifndef _WIN32
        return false;
#else
        std::lock_guard<std::mutex> tlock(threadMutex_);
        if (running_.load(std::memory_order_acquire))
            return true;

        if (!securityDesc_.isValid())
            return false;

        const std::wstring wideName = utf8ToWide(shmName_);
        if (wideName.empty())
            return false;

        mappingHandle_ = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            static_cast<SECURITY_ATTRIBUTES*>(securityDesc_.getRawSecurityAttributes()),
            PAGE_READWRITE,
            0,
            static_cast<DWORD>(sizeof(TelemetryShmBlock)),
            wideName.c_str());

        if (mappingHandle_ == nullptr)
            return false;

        void* view = MapViewOfFile(mappingHandle_,
                                   FILE_MAP_ALL_ACCESS,
                                   0,
                                   0,
                                   sizeof(TelemetryShmBlock));
        if (view == nullptr)
        {
            CloseHandle(mappingHandle_);
            mappingHandle_ = nullptr;
            return false;
        }

        mappedBlock_ = static_cast<TelemetryShmBlock*>(view);
        std::memset(mappedBlock_, 0, sizeof(TelemetryShmBlock));
        nextEvenSeq_ = 0;

        // Publish initial frame before reporting ready so an immediate reader sees valid metadata.
        writeFrameNow();

        running_.store(true, std::memory_order_release);
        if (writerThread_.joinable())
            writerThread_.join();
        writerThread_ = std::thread([this] { runLoop(); });
        return true;
#endif
    }

    void TelemetryShmWriter::stop()
    {
        {
            std::lock_guard<std::mutex> tlock(threadMutex_);
            running_.store(false, std::memory_order_release);
            wakeCv_.notify_all();
        }

        if (writerThread_.joinable() && writerThread_.get_id() != std::this_thread::get_id())
            writerThread_.join();

#ifdef _WIN32
        std::lock_guard<std::mutex> wlock(writerMutex_);
        if (mappedBlock_ != nullptr)
        {
            UnmapViewOfFile(mappedBlock_);
            mappedBlock_ = nullptr;
        }
        if (mappingHandle_ != nullptr)
        {
            CloseHandle(mappingHandle_);
            mappingHandle_ = nullptr;
        }
#endif
    }

    bool TelemetryShmWriter::writeFrameNow()
    {
        std::lock_guard<std::mutex> wlock(writerMutex_);
        if (mappedBlock_ == nullptr)
            return false;

        TelemetryShmBlock scratch{};
        populateBlock(scratch);
        commitSeqlockFrame(scratch);
        return true;
    }

    void TelemetryShmWriter::populateBlock(TelemetryShmBlock& scratch) const noexcept
    {
        const auto& stats = engine_.getPerformanceStats();
        const auto& chMgr = engine_.getChannelManager();
        const auto& busBank = engine_.getBusBank();
        const auto& outMgr = engine_.getOutputManager();
        const auto recallStats = engine_.getSnapshotEngine().getRecallLatencySummary();

        const uint32_t numCh  = static_cast<uint32_t>(std::min<int>(chMgr.getNumChannels(), DSD_TELEMETRY_MAX_CHANNELS));
        const uint32_t numOut = static_cast<uint32_t>(std::min<int>(outMgr.getNumOutputs(), DSD_TELEMETRY_MAX_OUTPUTS));

        scratch.header.magic              = DSD_TELEMETRY_MAGIC;
        scratch.header.version            = DSD_TELEMETRY_SHM_VERSION;
        scratch.header.structSize         = static_cast<uint32_t>(sizeof(TelemetryShmBlock));
#ifdef _WIN32
        scratch.header.writerPid          = static_cast<uint32_t>(GetCurrentProcessId());
#endif
        scratch.header.timestampUs        = monotonicMicros();
        scratch.header.sampleRate         = static_cast<uint32_t>(std::max(0.0, engine_.getCurrentSampleRate()));
        scratch.header.blockSize          = static_cast<uint32_t>(std::max(0, engine_.getCurrentBlockSize()));
        scratch.header.activeChannels     = numCh;
        scratch.header.activeBuses        = DSD_TELEMETRY_MAX_BUSES;
        scratch.header.activeOutputs      = numOut;
        scratch.header.activeWorkers      = static_cast<uint32_t>(std::max(0, engine_.getActiveWorkerCount()));
        scratch.header.xrunCount          = static_cast<uint32_t>(stats.deadlineMissCount.load(std::memory_order_relaxed));
        scratch.header.flags              =
            (engine_.isAudioCallbackActive() ? DSD_TELEMETRY_FLAG_AUDIO_ACTIVE : 0u)
            | (engine_.isV2GraphActive() ? DSD_TELEMETRY_FLAG_V2_GRAPH : 0u)
            | (remoteServerRunning_.load(std::memory_order_relaxed) ? DSD_TELEMETRY_FLAG_REMOTE_SERVER : 0u);
        scratch.header.dspLoadPercent     = stats.currentLoadPercent.load(std::memory_order_relaxed);
        scratch.header.dspPeakLoadPercent = stats.peakLoadPercent.load(std::memory_order_relaxed);
        scratch.header.dspProcessingMs    = static_cast<float>(stats.currentProcessingTimeMs.load(std::memory_order_relaxed));
        scratch.header.recallP99Ms        = static_cast<float>(recallStats.p99Ms);

        for (uint32_t i = 0; i < numCh; ++i)
        {
            if (const auto* ch = chMgr.getChannel(static_cast<int>(i)))
            {
                const auto& postMv = ch->getMeterValues();
                const auto& inMv   = ch->getMeterInput();
                const float duckGr = engine_.getAutoDucker().getChannelDuckDb(static_cast<int>(i));
                copyMeterValues(postMv, scratch.channels[i], duckGr, false);
                copyMeterValues(inMv, scratch.channelInputs[i], 0.0f, false);
                if (ch->hasAnyStageClipped())
                {
                    scratch.channels[i].clipFlags      |= DSD_TELEMETRY_CLIP_POST;
                    scratch.channelInputs[i].clipFlags |= DSD_TELEMETRY_CLIP_PRE;
                }
            }
        }

        // Buses [0..3]: Groups, [4..11]: Auxes, [12]: Master, [13..20]: Matrices, [21]: Monitor
        for (int g = 0; g < std::min(busBank.getNumGroups(), 4); ++g)
        {
            if (const auto* bus = busBank.getGroup(g))
                copyMeterValues(bus->getMeterValues(), scratch.buses[g], 0.0f, false);
        }
        for (int a = 0; a < std::min(busBank.getNumAux(), 8); ++a)
        {
            if (const auto* bus = busBank.getAux(a))
                copyMeterValues(bus->getMeterValues(), scratch.buses[4 + a], 0.0f, false);
        }
        if (const auto* mst = busBank.getMaster(0))
        {
            const float grDb = mst->getLimiter().getGainReductionDb();
            copyMeterValues(mst->getMeterValues(), scratch.buses[12], grDb, mst->getLimiter().isEnabled() && grDb > 0.05f);
            copyLoudnessValues(mst->getLoudnessMeter(), mst->getLoudnessTargetLufs(), scratch.loudness[8]);
        }
        for (int m = 0; m < std::min(busBank.getNumMatrices(), 8); ++m)
        {
            if (const auto* bus = busBank.getMatrix(m))
            {
                const float grDb = bus->getLimiter().getGainReductionDb();
                copyMeterValues(bus->getMeterValues(), scratch.buses[13 + m], grDb, bus->getLimiter().isEnabled() && grDb > 0.05f);
            }
        }
        if (const auto* mon = busBank.getMonitor(0))
            copyMeterValues(mon->getMeterValues(), scratch.buses[21], 0.0f, false);

        for (uint32_t o = 0; o < numOut; ++o)
        {
            if (const auto* out = outMgr.getOutput(static_cast<int>(o)))
            {
                const float grDb = out->getLimiter().getGainReductionDb();
                copyMeterValues(out->getMeterValues(), scratch.outputs[o], grDb, out->getLimiter().isEnabled() && grDb > 0.05f);
                copyLoudnessValues(out->getLoudnessMeter(), out->getLoudnessTargetLufs(), scratch.loudness[o]);
            }
        }
    }

    void TelemetryShmWriter::commitSeqlockFrame(const TelemetryShmBlock& scratch) noexcept
    {
        if (mappedBlock_ == nullptr)
            return;

        std::atomic_ref<uint64_t> seqRef(mappedBlock_->header.sequence);
        const uint64_t oddSeq  = nextEvenSeq_ + 1u;
        const uint64_t evenSeq = nextEvenSeq_ + 2u;

        // Publish odd sequence first with release ordering before writing payload bytes.
        seqRef.store(oddSeq, std::memory_order_release);
        std::atomic_thread_fence(std::memory_order_release);

        auto* dstBytes = reinterpret_cast<unsigned char*>(mappedBlock_) + sizeof(uint64_t);
        const auto* srcBytes = reinterpret_cast<const unsigned char*>(&scratch) + sizeof(uint64_t);
        std::memcpy(dstBytes, srcBytes, sizeof(TelemetryShmBlock) - sizeof(uint64_t));

        // Ensure all payload stores finish before flipping sequence to the next even number.
        std::atomic_thread_fence(std::memory_order_release);
        seqRef.store(evenSeq, std::memory_order_release);
        nextEvenSeq_ = evenSeq;
    }

    void TelemetryShmWriter::runLoop()
    {
        const auto period = std::chrono::microseconds(1000000 / std::max(1, publishHz_));
        auto nextWake = std::chrono::steady_clock::now() + period;

        while (running_.load(std::memory_order_acquire))
        {
            {
                std::unique_lock<std::mutex> lock(threadMutex_);
                wakeCv_.wait_until(lock, nextWake, [this] {
                    return !running_.load(std::memory_order_acquire);
                });
            }

            if (!running_.load(std::memory_order_acquire))
                break;

            writeFrameNow();

            const auto now = std::chrono::steady_clock::now();
            nextWake += period;
            if (nextWake < now)
                nextWake = now + period;
        }
    }
} // namespace dsd::control
