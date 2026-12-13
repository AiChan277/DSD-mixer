#pragma once

#include "Channel/ChannelManager.h"
#include "Graph/MixerBusBank.h"
#include "Output/OutputManager.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dsd
{
    enum class RecordSampleFormat : uint8_t
    {
        Pcm24   = 0, // 24-bit signed integer PCM (WAVE_FORMAT_PCM)
        Float32 = 1  // 32-bit IEEE float (WAVE_FORMAT_IEEE_FLOAT, bit-identical to engine float buffers)
    };

    inline constexpr const char* toString(RecordSampleFormat fmt) noexcept
    {
        return (fmt == RecordSampleFormat::Pcm24) ? "pcm24" : "float32";
    }

    enum class RecordTrackSourceKind : uint8_t
    {
        ChannelPostGain  = 0,
        ChannelPostFader = 1,
        Master           = 2,
        Matrix           = 3,
        Aux              = 4,
        Group            = 5,
        Output           = 6
    };

    struct RecordTrackSpec
    {
        RecordTrackSourceKind kind{RecordTrackSourceKind::Master};
        int index0{0};
        std::string label{"Master"};
    };

    struct RecordMarker
    {
        uint64_t sampleOffset{0};
        std::string label;
        std::string source{"internal"};
        std::string timestampStr;
    };

    struct RecordingStatusSnapshot
    {
        bool recording{false};
        bool replayEnabled{false};
        bool diskSlowAlarm{false};
        int replaySeconds{120};
        RecordSampleFormat format{RecordSampleFormat::Float32};
        uint64_t framesWritten{0};
        uint64_t replayBufferedFrames{0};
        uint64_t ringOverruns{0};
        uint64_t rf64Upgrades{0};
        bool isRf64{false};
        int channelCount{0};
        std::string wavPath;
        std::string csvPath;
        std::vector<RecordMarker> markers;
        std::vector<RecordTrackSpec> tracks;
    };

    /**
     * Lock-free multitrack BWF/RF64 WAV recorder + RAM replay buffer (SPEC_BROADCAST 9, M6-07).
     *
     * RT audio callback path captureBlockRT() pushes interleaved frames into preallocated
     * lock-free SPSC disk & RAM replay rings without ever allocating, locking, or doing disk I/O.
     * Slow disks raise diskSlowAlarm cleanly and never stall the audio thread (AGENTS R-04).
     */
    class MultitrackRecorder
    {
    public:
        static constexpr int kMaxTracks = 16;          // up to 16 stereo tracks = 32 WAV channels
        static constexpr int kMaxInterleavedCh = 32;
        static constexpr int kMinReplaySeconds = 30;
        static constexpr int kMaxReplaySeconds = 600;
        static constexpr uint64_t kDefaultRf64ThresholdBytes = 0xFFFF0000ULL; // ~4 GiB

        MultitrackRecorder()
        {
            armedTracks.push_back(RecordTrackSpec{ RecordTrackSourceKind::Master, 0, "Master" });
        }

        ~MultitrackRecorder()
        {
            stopRecording();
        }

        void prepare(double sampleRate, int maxBlockSize)
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            sr = (sampleRate > 1000.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
            maxBlock = std::max(64, maxBlockSize);
        }

        void releaseResources()
        {
            stopRecording();
            std::lock_guard<std::mutex> lock(controlMutex);
            replayCaptureActive.store(false, std::memory_order_release);
            waitForRtIdle();
            std::vector<float>().swap(replayRing);
            replayCapFrames = 0;
            replayTotalWritten.store(0, std::memory_order_relaxed);
            std::vector<float>().swap(diskRing);
            diskRingCapFrames = 0;
        }

        void setTracks(std::vector<RecordTrackSpec> tracks)
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            if (recordingActive.load(std::memory_order_relaxed))
                return;
            armedTracks.clear();
            for (const auto& t : tracks)
            {
                if (static_cast<int>(armedTracks.size()) >= kMaxTracks)
                    break;
                armedTracks.push_back(t);
            }
            if (armedTracks.empty())
                armedTracks.push_back(RecordTrackSpec{ RecordTrackSourceKind::Master, 0, "Master" });
        }

        std::vector<RecordTrackSpec> getTracks() const
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            return armedTracks;
        }

        void setSampleFormat(RecordSampleFormat fmt) noexcept
        {
            format.store(fmt, std::memory_order_relaxed);
        }
        RecordSampleFormat getSampleFormat() const noexcept
        {
            return format.load(std::memory_order_relaxed);
        }

        void setRf64ThresholdBytesForTest(uint64_t bytes) noexcept
        {
            rf64ThresholdBytes.store(std::max<uint64_t>(4096, bytes), std::memory_order_relaxed);
        }

        void setSimulatedDiskWriteDelayMs(int ms) noexcept
        {
            simulatedDiskDelayMs.store(std::max(0, ms), std::memory_order_relaxed);
        }

        void setDiskRingCapacityFramesForTest(size_t frames) noexcept
        {
            diskRingOverrideFramesForTest.store(frames, std::memory_order_relaxed);
        }

        bool setReplayBufferEnabled(bool enable, int seconds = 120)
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            const int clamped = std::clamp(seconds, kMinReplaySeconds, kMaxReplaySeconds);
            replayDurationSec = clamped;

            replayCaptureActive.store(false, std::memory_order_release);
            waitForRtIdle();
            // Brief yield if RT thread could be reading track array (snapshot barrier)
            if (!enable)
            {
                replayEnabled.store(false, std::memory_order_release);
                std::vector<float>().swap(replayRing);
                replayCapFrames = 0;
                replayTotalWritten.store(0, std::memory_order_relaxed);
                return true;
            }

            syncRtTrackConfigLocked();
            const int chCount = std::max(2, rtActiveTrackCount.load(std::memory_order_relaxed) * 2);
            const size_t frames = static_cast<size_t>(std::llround(static_cast<double>(clamped) * sr));
            replayCapFrames = frames;
            replayRing.assign(frames * static_cast<size_t>(chCount), 0.0f);
            replayChannelCount = chCount;
            replayTotalWritten.store(0, std::memory_order_release);
            replayEnabled.store(true, std::memory_order_release);
            replayCaptureActive.store(true, std::memory_order_release);
            return true;
        }

        bool startRecording(const juce::File& targetWavFile = juce::File(),
                            RecordSampleFormat reqFormat = RecordSampleFormat::Float32)
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            if (recordingActive.load(std::memory_order_relaxed))
                return true;

            juce::File wav = targetWavFile;
            if (wav == juce::File())
            {
                auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("DSDMixer_Recordings");
                dir.createDirectory();
                const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
                wav = dir.getChildFile("dsd_rec_" + stamp + ".wav");
            }
            else if (wav.isDirectory())
            {
                wav.createDirectory();
                const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
                wav = wav.getChildFile("dsd_rec_" + stamp + ".wav");
            }
            else
            {
                wav.getParentDirectory().createDirectory();
            }

            syncRtTrackConfigLocked();
            const int nCh = std::clamp(rtActiveTrackCount.load(std::memory_order_relaxed) * 2, 2, kMaxInterleavedCh);
            activeChannelCount = nCh;
            format.store(reqFormat, std::memory_order_relaxed);

            // Preallocate 4-second lock-free SPSC disk ring cleanly off RT
            const size_t overrideFrames = diskRingOverrideFramesForTest.load(std::memory_order_relaxed);
            const size_t ringFrames = (overrideFrames > 0)
                ? overrideFrames
                : static_cast<size_t>(std::max<int64_t>(16384, std::llround(4.0 * sr)));
            diskRingCapFrames = ringFrames;
            diskRing.assign(ringFrames * static_cast<size_t>(nCh), 0.0f);
            diskWriteFrames.store(0, std::memory_order_relaxed);
            diskReadFrames.store(0, std::memory_order_relaxed);
            ringOverruns.store(0, std::memory_order_relaxed);
            diskSlowAlarm.store(false, std::memory_order_relaxed);
            framesWrittenToFile.store(0, std::memory_order_relaxed);
            activeIsRf64.store(false, std::memory_order_relaxed);
            activeMarkers.clear();
            lastCaptureSampleStart.store(0, std::memory_order_relaxed);

            activeWavFile = wav;
            activeCsvFile = wav.getSiblingFile(wav.getFileNameWithoutExtension() + "_markers.csv");

            writerStop.store(false, std::memory_order_release);
            diskCaptureActive.store(true, std::memory_order_release);
            recordingActive.store(true, std::memory_order_release);
            stateEpoch.fetch_add(1, std::memory_order_release);

            writerThread = std::thread([this, wav, csv = activeCsvFile, nCh, fmt = reqFormat]()
            {
                runWriterThread(wav, csv, nCh, fmt);
            });
            return true;
        }

        bool stopRecording()
        {
            std::thread joinThread;
            {
                std::lock_guard<std::mutex> lock(controlMutex);
                if (!recordingActive.load(std::memory_order_relaxed) && !writerThread.joinable())
                    return false;

                diskCaptureActive.store(false, std::memory_order_release);
                writerStop.store(true, std::memory_order_release);
                joinThread = std::move(writerThread);
            }

            writerCv.notify_all();
            waitForRtIdle();
            if (joinThread.joinable())
                joinThread.join();

            std::lock_guard<std::mutex> lock(controlMutex);
            recordingActive.store(false, std::memory_order_release);
            stateEpoch.fetch_add(1, std::memory_order_release);
            return true;
        }

        RecordMarker addMarker(const std::string& label, const std::string& source = "remote")
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            RecordMarker m;
            m.sampleOffset = diskCaptureActive.load(std::memory_order_relaxed)
                ? diskWriteFrames.load(std::memory_order_relaxed)
                : replayTotalWritten.load(std::memory_order_relaxed);
            m.label = label.empty() ? ("Marker " + std::to_string(activeMarkers.size() + 1)) : label;
            m.source = source.empty() ? "internal" : source;
            const double sec = static_cast<double>(m.sampleOffset) / sr;
            const int totalSec = static_cast<int>(sec);
            const int hh = totalSec / 3600;
            const int mm = (totalSec % 3600) / 60;
            const int ss = totalSec % 60;
            char tc[32]{};
            std::snprintf(tc, sizeof(tc), "%02d:%02d:%02d", hh, mm, ss);
            m.timestampStr = tc;

            if (diskCaptureActive.load(std::memory_order_relaxed) || recordingActive.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> ml(markerMutex);
                activeMarkers.push_back(m);
            }
            else
            {
                std::lock_guard<std::mutex> ml(markerMutex);
                replayMarkers.push_back(m);
                while (replayMarkers.size() > 512)
                    replayMarkers.erase(replayMarkers.begin());
            }
            stateEpoch.fetch_add(1, std::memory_order_release);
            return m;
        }

        bool saveReplayBuffer(const juce::File& targetWavFile = juce::File(),
                              RecordSampleFormat reqFormat = RecordSampleFormat::Float32)
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            if (!replayEnabled.load(std::memory_order_acquire) || replayCapFrames == 0 || replayRing.empty())
                return false;

            // Temporarily pause RT replay writes cleanly while copying coherent RAM slice.
            replayCaptureActive.store(false, std::memory_order_release);
            waitForRtIdle();

            const uint64_t total = replayTotalWritten.load(std::memory_order_acquire);
            const uint64_t count = std::min<uint64_t>(total, static_cast<uint64_t>(replayCapFrames));
            const uint64_t startAbs = total - count;
            const int nCh = std::max(2, replayChannelCount);

            std::vector<float> linearCopy;
            linearCopy.resize(static_cast<size_t>(count) * static_cast<size_t>(nCh));
            for (uint64_t f = 0; f < count; ++f)
            {
                const size_t srcSlot = static_cast<size_t>((startAbs + f) % replayCapFrames) * static_cast<size_t>(nCh);
                const size_t dstSlot = static_cast<size_t>(f) * static_cast<size_t>(nCh);
                std::memcpy(&linearCopy[dstSlot], &replayRing[srcSlot], static_cast<size_t>(nCh) * sizeof(float));
            }

            std::vector<RecordMarker> shiftedMarkers;
            {
                std::lock_guard<std::mutex> ml(markerMutex);
                for (const auto& rm : replayMarkers)
                {
                    if (rm.sampleOffset >= startAbs && rm.sampleOffset <= total)
                    {
                        RecordMarker copy = rm;
                        copy.sampleOffset = std::min<uint64_t>(count, rm.sampleOffset - startAbs);
                        shiftedMarkers.push_back(std::move(copy));
                    }
                }
            }

            replayCaptureActive.store(true, std::memory_order_release);

            juce::File wav = targetWavFile;
            if (wav == juce::File())
            {
                auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("DSDMixer_Recordings");
                dir.createDirectory();
                const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
                wav = dir.getChildFile("dsd_replay_" + stamp + ".wav");
            }
            else
            {
                wav.getParentDirectory().createDirectory();
            }
            const juce::File csv = wav.getSiblingFile(wav.getFileNameWithoutExtension() + "_markers.csv");

            const bool ok = writeCompleteWavFile(wav, csv, linearCopy.data(), count, nCh, sr, reqFormat,
                                                 shiftedMarkers, rf64ThresholdBytes.load(std::memory_order_relaxed), nullptr);
            if (ok)
            {
                activeWavFile = wav;
                activeCsvFile = csv;
            }
            stateEpoch.fetch_add(1, std::memory_order_release);
            return ok;
        }

        // RT Audio Thread entry point (R-04: wait-free, zero allocations, zero locks).
        void captureBlockRT(const ChannelManager& channels,
                            const MixerBusBank& busBank,
                            const OutputManager& outputs,
                            int numSamples) noexcept
        {
            const bool doDisk = diskCaptureActive.load(std::memory_order_acquire);
            const bool doReplay = replayCaptureActive.load(std::memory_order_acquire);
            if ((!doDisk && !doReplay) || numSamples <= 0)
                return;

            struct ScopedRtFlag
            {
                std::atomic<bool>& flag;
                explicit ScopedRtFlag(std::atomic<bool>& f) noexcept : flag(f) { flag.store(true, std::memory_order_release); }
                ~ScopedRtFlag() noexcept { flag.store(false, std::memory_order_release); }
            } rtGuard(rtCaptureInFlight);

            const int trackCount = std::clamp(rtActiveTrackCount.load(std::memory_order_relaxed), 1, kMaxTracks);
            const int nCh = trackCount * 2;
            const int safeSamples = std::min(numSamples, kRtScratchMaxSamples);

            // Gather track buffers cleanly onto stack/fixed scratch arrays before ring pushes
            const float* srcPtrsL[kMaxTracks]{};
            const float* srcPtrsR[kMaxTracks]{};
            for (int t = 0; t < trackCount; ++t)
            {
                const auto& spec = rtTrackTable[static_cast<size_t>(t)];
                const juce::AudioBuffer<float>* buf = resolveTrackBufferRT(spec, channels, busBank, outputs);
                if (buf != nullptr && buf->getNumChannels() >= 2 && buf->getNumSamples() >= safeSamples)
                {
                    srcPtrsL[t] = buf->getReadPointer(0);
                    srcPtrsR[t] = buf->getReadPointer(1);
                }
            }

            if (doDisk && diskRingCapFrames > 0)
            {
                const uint64_t w = diskWriteFrames.load(std::memory_order_relaxed);
                const uint64_t r = diskReadFrames.load(std::memory_order_acquire);
                const uint64_t used = (w >= r) ? (w - r) : 0;
                const uint64_t avail = (static_cast<uint64_t>(diskRingCapFrames) > used)
                                         ? (static_cast<uint64_t>(diskRingCapFrames) - used)
                                         : 0;
                const uint64_t writeNow = std::min<uint64_t>(static_cast<uint64_t>(safeSamples), avail);
                if (writeNow < static_cast<uint64_t>(safeSamples))
                {
                    ringOverruns.fetch_add(1, std::memory_order_relaxed);
                    diskSlowAlarm.store(true, std::memory_order_relaxed);
                }
                for (uint64_t s = 0; s < writeNow; ++s)
                {
                    const size_t baseIdx = static_cast<size_t>((w + s) % diskRingCapFrames) * static_cast<size_t>(nCh);
                    for (int t = 0; t < trackCount; ++t)
                    {
                        const float vL = srcPtrsL[t] ? srcPtrsL[t][s] : 0.0f;
                        const float vR = srcPtrsR[t] ? srcPtrsR[t][s] : 0.0f;
                        diskRing[baseIdx + static_cast<size_t>(t * 2)]     = vL;
                        diskRing[baseIdx + static_cast<size_t>(t * 2 + 1)] = vR;
                    }
                }
                diskWriteFrames.store(w + writeNow, std::memory_order_release);
            }

            if (doReplay && replayCapFrames > 0 && replayChannelCount == nCh)
            {
                const uint64_t rw = replayTotalWritten.load(std::memory_order_relaxed);
                for (int s = 0; s < safeSamples; ++s)
                {
                    const size_t baseIdx = static_cast<size_t>((rw + static_cast<uint64_t>(s)) % replayCapFrames) * static_cast<size_t>(nCh);
                    for (int t = 0; t < trackCount; ++t)
                    {
                        const float vL = srcPtrsL[t] ? srcPtrsL[t][s] : 0.0f;
                        const float vR = srcPtrsR[t] ? srcPtrsR[t][s] : 0.0f;
                        replayRing[baseIdx + static_cast<size_t>(t * 2)]     = vL;
                        replayRing[baseIdx + static_cast<size_t>(t * 2 + 1)] = vR;
                    }
                }
                replayTotalWritten.store(rw + static_cast<uint64_t>(safeSamples), std::memory_order_release);
            }
        }

        bool isRecording() const noexcept { return recordingActive.load(std::memory_order_acquire); }
        bool isReplayEnabled() const noexcept { return replayEnabled.load(std::memory_order_acquire); }
        bool isDiskSlowAlarm() const noexcept { return diskSlowAlarm.load(std::memory_order_relaxed); }
        uint64_t getRingOverruns() const noexcept { return ringOverruns.load(std::memory_order_relaxed); }
        uint64_t getFramesWritten() const noexcept { return framesWrittenToFile.load(std::memory_order_relaxed); }
        uint64_t getStateEpoch() const noexcept { return stateEpoch.load(std::memory_order_acquire); }
        double getSampleRate() const noexcept { return sr; }

        RecordingStatusSnapshot getStatusSnapshot() const
        {
            std::lock_guard<std::mutex> lock(controlMutex);
            RecordingStatusSnapshot s;
            s.recording = recordingActive.load(std::memory_order_acquire);
            s.replayEnabled = replayEnabled.load(std::memory_order_acquire);
            s.diskSlowAlarm = diskSlowAlarm.load(std::memory_order_relaxed);
            s.replaySeconds = replayDurationSec;
            s.format = format.load(std::memory_order_relaxed);
            s.framesWritten = framesWrittenToFile.load(std::memory_order_relaxed);
            s.replayBufferedFrames = std::min<uint64_t>(replayTotalWritten.load(std::memory_order_relaxed),
                                                        static_cast<uint64_t>(replayCapFrames));
            s.ringOverruns = ringOverruns.load(std::memory_order_relaxed);
            s.rf64Upgrades = rf64Upgrades.load(std::memory_order_relaxed);
            s.isRf64 = activeIsRf64.load(std::memory_order_relaxed);
            s.channelCount = activeChannelCount;
            s.wavPath = activeWavFile.getFullPathName().toStdString();
            s.csvPath = activeCsvFile.getFullPathName().toStdString();
            s.tracks = armedTracks;
            {
                std::lock_guard<std::mutex> ml(markerMutex);
                s.markers = s.recording ? activeMarkers : replayMarkers;
            }
            return s;
        }

    private:
        void waitForRtIdle() noexcept
        {
            while (rtCaptureInFlight.load(std::memory_order_acquire))
                std::this_thread::yield();
        }

        struct RtTrackEntry
        {
            RecordTrackSourceKind kind{RecordTrackSourceKind::Master};
            int index0{0};
        };

        void syncRtTrackConfigLocked() noexcept
        {
            int count = 0;
            for (const auto& t : armedTracks)
            {
                if (count >= kMaxTracks)
                    break;
                rtTrackTable[static_cast<size_t>(count)].kind = t.kind;
                rtTrackTable[static_cast<size_t>(count)].index0 = t.index0;
                ++count;
            }
            rtActiveTrackCount.store(std::max(1, count), std::memory_order_release);
        }

        static const juce::AudioBuffer<float>* resolveTrackBufferRT(const RtTrackEntry& spec,
                                                                    const ChannelManager& channels,
                                                                    const MixerBusBank& busBank,
                                                                    const OutputManager& outputs) noexcept
        {
            switch (spec.kind)
            {
                case RecordTrackSourceKind::ChannelPostGain:
                    if (const auto* ch = channels.getChannel(spec.index0))
                        return &ch->getPostGainBuffer();
                    return nullptr;
                case RecordTrackSourceKind::ChannelPostFader:
                    if (const auto* ch = channels.getChannel(spec.index0))
                        return &ch->getOutputBuffer();
                    return nullptr;
                case RecordTrackSourceKind::Master:
                    if (const auto* m = busBank.getMaster(0))
                        return &m->getBuffer();
                    return nullptr;
                case RecordTrackSourceKind::Matrix:
                    if (const auto* m = busBank.getMatrix(spec.index0))
                        return &m->getBuffer();
                    return nullptr;
                case RecordTrackSourceKind::Aux:
                    if (const auto* a = busBank.getAux(spec.index0))
                        return &a->getBuffer();
                    return nullptr;
                case RecordTrackSourceKind::Group:
                    if (const auto* g = busBank.getGroup(spec.index0))
                        return &g->getBuffer();
                    return nullptr;
                case RecordTrackSourceKind::Output:
                    if (const auto* o = outputs.getOutput(spec.index0))
                        return &o->getBuffer();
                    return nullptr;
                default:
                    return nullptr;
            }
        }

        static void writeU16LE(uint8_t* dst, uint16_t v) noexcept
        {
            dst[0] = static_cast<uint8_t>(v & 0xFFu);
            dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        }

        static void writeU32LE(uint8_t* dst, uint32_t v) noexcept
        {
            dst[0] = static_cast<uint8_t>(v & 0xFFu);
            dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
            dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
            dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        }

        static void writeU64LE(uint8_t* dst, uint64_t v) noexcept
        {
            for (int i = 0; i < 8; ++i)
                dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
        }

        static void encodeSamples(const float* src,
                                  size_t numSamples,
                                  RecordSampleFormat fmt,
                                  std::vector<uint8_t>& outBytes)
        {
            if (fmt == RecordSampleFormat::Float32)
            {
                outBytes.resize(numSamples * 4);
                for (size_t i = 0; i < numSamples; ++i)
                {
                    uint32_t bits = 0;
                    std::memcpy(&bits, &src[i], sizeof(uint32_t));
                    writeU32LE(&outBytes[i * 4], bits);
                }
            }
            else
            {
                outBytes.resize(numSamples * 3);
                constexpr double kScale = 8388608.0;
                for (size_t i = 0; i < numSamples; ++i)
                {
                    const double scaled = std::llround(std::clamp(static_cast<double>(src[i]), -1.0, 1.0) * kScale);
                    const int32_t iv = static_cast<int32_t>(std::clamp<int64_t>(static_cast<int64_t>(scaled), -8388608LL, 8388607LL));
                    const uint32_t uv = static_cast<uint32_t>(iv);
                    outBytes[i * 3]     = static_cast<uint8_t>(uv & 0xFFu);
                    outBytes[i * 3 + 1] = static_cast<uint8_t>((uv >> 8) & 0xFFu);
                    outBytes[i * 3 + 2] = static_cast<uint8_t>((uv >> 16) & 0xFFu);
                }
            }
        }

        static void appendBextAndFmtChunks(std::vector<uint8_t>& hdr,
                                           int nCh,
                                           double sampleRate,
                                           RecordSampleFormat fmt)
        {
            // 1. RIFF/WAVE header (12 bytes)
            hdr.insert(hdr.end(), { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E' });

            // 2. 36-byte JUNK placeholder at offset 12 (upgraded in-place to ds64 if size >= RF64 threshold)
            hdr.insert(hdr.end(), { 'J', 'U', 'N', 'K', 28, 0, 0, 0 });
            hdr.resize(hdr.size() + 28, 0);

            // 3. BWF 'bext' chunk (602 fixed bytes + coding history padded even)
            const std::string codingHist = "A=" + std::string(fmt == RecordSampleFormat::Float32 ? "IEEE_FLOAT" : "PCM")
                + ",F=" + std::to_string(static_cast<int>(std::llround(sampleRate)))
                + ",W=" + std::string(fmt == RecordSampleFormat::Float32 ? "32" : "24")
                + ",M=multi,T=DSD Mixer v2\r\n";
            const size_t histPadded = codingHist.size() + (codingHist.size() & 1u);
            const uint32_t bextSize = static_cast<uint32_t>(602 + histPadded);
            const size_t bextStart = hdr.size();
            hdr.resize(bextStart + 8 + bextSize, 0);
            std::memcpy(&hdr[bextStart], "bext", 4);
            writeU32LE(&hdr[bextStart + 4], bextSize);
            auto* bData = &hdr[bextStart + 8];
            const std::string desc = "DSD Mixer Multitrack Broadcast Recording";
            const std::string orig = "DSD Mixer v2";
            const auto now = juce::Time::getCurrentTime();
            const std::string dateStr = now.formatted("%Y-%m-%d").toStdString();
            const std::string timeStr = now.formatted("%H:%M:%S").toStdString();
            std::memcpy(bData + 0,   desc.data(), std::min<size_t>(256, desc.size()));
            std::memcpy(bData + 256, orig.data(), std::min<size_t>(32, orig.size()));
            std::memcpy(bData + 320, dateStr.data(), std::min<size_t>(10, dateStr.size()));
            std::memcpy(bData + 330, timeStr.data(), std::min<size_t>(8, timeStr.size()));
            writeU16LE(bData + 346, 1); // BWF version 1
            std::memcpy(bData + 602, codingHist.data(), codingHist.size());

            // 4. 'fmt ' chunk (16 bytes)
            const uint16_t bitsPerSample = (fmt == RecordSampleFormat::Float32) ? 32u : 24u;
            const uint16_t bytesPerSample = bitsPerSample / 8u;
            const uint16_t blockAlign = static_cast<uint16_t>(nCh * bytesPerSample);
            const uint32_t srInt = static_cast<uint32_t>(std::llround(sampleRate));
            const uint32_t byteRate = srInt * blockAlign;
            const size_t fmtStart = hdr.size();
            hdr.resize(fmtStart + 24, 0);
            std::memcpy(&hdr[fmtStart], "fmt ", 4);
            writeU32LE(&hdr[fmtStart + 4], 16u);
            writeU16LE(&hdr[fmtStart + 8], fmt == RecordSampleFormat::Float32 ? 3u : 1u);
            writeU16LE(&hdr[fmtStart + 10], static_cast<uint16_t>(nCh));
            writeU32LE(&hdr[fmtStart + 12], srInt);
            writeU32LE(&hdr[fmtStart + 16], byteRate);
            writeU16LE(&hdr[fmtStart + 20], blockAlign);
            writeU16LE(&hdr[fmtStart + 22], bitsPerSample);

            // 5. 'data' chunk header (8 bytes)
            hdr.insert(hdr.end(), { 'd', 'a', 't', 'a', 0, 0, 0, 0 });
        }

        static void appendCueAndLabelChunks(std::vector<uint8_t>& tail,
                                            const std::vector<RecordMarker>& markers)
        {
            if (markers.empty())
                return;

            const uint32_t nCue = static_cast<uint32_t>(markers.size());
            const uint32_t cuePayloadSize = 4u + nCue * 24u;
            const size_t cueOff = tail.size();
            tail.resize(cueOff + 8 + cuePayloadSize, 0);
            std::memcpy(&tail[cueOff], "cue ", 4);
            writeU32LE(&tail[cueOff + 4], cuePayloadSize);
            writeU32LE(&tail[cueOff + 8], nCue);
            for (uint32_t i = 0; i < nCue; ++i)
            {
                auto* cp = &tail[cueOff + 12 + i * 24];
                writeU32LE(cp + 0, i + 1u);
                writeU32LE(cp + 4, static_cast<uint32_t>(std::min<uint64_t>(markers[i].sampleOffset, 0xFFFFFFFFULL)));
                std::memcpy(cp + 8, "data", 4);
                writeU32LE(cp + 12, 0u);
                writeU32LE(cp + 16, 0u);
                writeU32LE(cp + 20, static_cast<uint32_t>(std::min<uint64_t>(markers[i].sampleOffset, 0xFFFFFFFFULL)));
            }

            std::vector<uint8_t> adtl;
            adtl.insert(adtl.end(), { 'a', 'd', 't', 'l' });
            for (uint32_t i = 0; i < nCue; ++i)
            {
                const std::string& lbl = markers[i].label;
                const uint32_t strWithNul = static_cast<uint32_t>(lbl.size() + 1u);
                const uint32_t payload = 4u + strWithNul;
                const uint32_t paddedPayload = payload + (payload & 1u);
                const size_t off = adtl.size();
                adtl.resize(off + 8 + paddedPayload, 0);
                std::memcpy(&adtl[off], "labl", 4);
                writeU32LE(&adtl[off + 4], payload);
                writeU32LE(&adtl[off + 8], i + 1u);
                std::memcpy(&adtl[off + 12], lbl.data(), lbl.size());
            }

            const size_t listOff = tail.size();
            tail.resize(listOff + 8 + adtl.size());
            std::memcpy(&tail[listOff], "LIST", 4);
            writeU32LE(&tail[listOff + 4], static_cast<uint32_t>(adtl.size()));
            std::memcpy(&tail[listOff + 8], adtl.data(), adtl.size());
        }

        static void finalizeWavHeaderAndCsv(std::fstream& fp,
                                            const juce::File& csvFile,
                                            size_t dataOffset,
                                            uint64_t dataBytes,
                                            uint64_t totalFrames,
                                            const std::vector<RecordMarker>& markers,
                                            uint64_t rf64Threshold,
                                            bool* outIsRf64)
        {
            if ((dataBytes & 1ULL) != 0ULL)
            {
                const char padZero = 0;
                fp.seekp(static_cast<std::streamoff>(dataOffset + dataBytes));
                fp.write(&padZero, 1);
            }
            std::vector<uint8_t> tail;
            appendCueAndLabelChunks(tail, markers);
            if (!tail.empty())
            {
                fp.seekp(0, std::ios::end);
                fp.write(reinterpret_cast<const char*>(tail.data()), static_cast<std::streamsize>(tail.size()));
            }

            const uint64_t totalFileBytes = static_cast<uint64_t>(dataOffset) + dataBytes + tail.size() + (dataBytes & 1ULL);
            const bool useRf64 = (totalFileBytes >= rf64Threshold);
            if (outIsRf64)
                *outIsRf64 = useRf64;

            if (useRf64)
            {
                uint8_t top[12]{ 'R', 'F', '6', '4', 0xFF, 0xFF, 0xFF, 0xFF, 'W', 'A', 'V', 'E' };
                fp.seekp(0);
                fp.write(reinterpret_cast<const char*>(top), 12);

                uint8_t ds64[36]{};
                std::memcpy(ds64, "ds64", 4);
                writeU32LE(ds64 + 4, 28u);
                writeU64LE(ds64 + 8, totalFileBytes - 8ULL);
                writeU64LE(ds64 + 16, dataBytes);
                writeU64LE(ds64 + 24, totalFrames);
                writeU32LE(ds64 + 32, 0u);
                fp.seekp(12);
                fp.write(reinterpret_cast<const char*>(ds64), 36);

                uint8_t max32[4]{ 0xFF, 0xFF, 0xFF, 0xFF };
                fp.seekp(static_cast<std::streamoff>(dataOffset - 4));
                fp.write(reinterpret_cast<const char*>(max32), 4);
            }
            else
            {
                uint8_t sz[4]{};
                writeU32LE(sz, static_cast<uint32_t>(totalFileBytes - 8ULL));
                fp.seekp(4);
                fp.write(reinterpret_cast<const char*>(sz), 4);

                writeU32LE(sz, static_cast<uint32_t>(dataBytes));
                fp.seekp(static_cast<std::streamoff>(dataOffset - 4));
                fp.write(reinterpret_cast<const char*>(sz), 4);
            }
            fp.flush();

            std::ofstream csvOut(csvFile.getFullPathName().toStdString(), std::ios::binary | std::ios::trunc);
            if (csvOut.is_open())
            {
                csvOut << "index,sample,timecode,source,label\n";
                for (size_t i = 0; i < markers.size(); ++i)
                {
                    const auto& m = markers[i];
                    csvOut << (i + 1) << "," << m.sampleOffset << "," << m.timestampStr
                           << "," << m.source << ",\"" << m.label << "\"\n";
                }
            }
        }

        static bool writeCompleteWavFile(const juce::File& wavFile,
                                         const juce::File& csvFile,
                                         const float* interleaved,
                                         uint64_t totalFrames,
                                         int nCh,
                                         double sampleRate,
                                         RecordSampleFormat fmt,
                                         const std::vector<RecordMarker>& markers,
                                         uint64_t rf64Threshold,
                                         bool* outIsRf64)
        {
            std::fstream fp(wavFile.getFullPathName().toStdString(),
                            std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
            if (!fp.is_open())
                return false;

            std::vector<uint8_t> hdr;
            appendBextAndFmtChunks(hdr, nCh, sampleRate, fmt);
            fp.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));

            const size_t dataOffset = hdr.size();
            std::vector<uint8_t> chunkBytes;
            const uint64_t totalSamples = totalFrames * static_cast<uint64_t>(nCh);
            encodeSamples(interleaved, static_cast<size_t>(totalSamples), fmt, chunkBytes);
            if (!chunkBytes.empty())
                fp.write(reinterpret_cast<const char*>(chunkBytes.data()), static_cast<std::streamsize>(chunkBytes.size()));

            finalizeWavHeaderAndCsv(fp, csvFile, dataOffset, chunkBytes.size(), totalFrames,
                                    markers, rf64Threshold, outIsRf64);
            return fp.good();
        }

        void runWriterThread(const juce::File& wavFile,
                             const juce::File& csvFile,
                             int nCh,
                             RecordSampleFormat fmt)
        {
            std::fstream fp(wavFile.getFullPathName().toStdString(),
                            std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
            if (!fp.is_open())
            {
                diskSlowAlarm.store(true, std::memory_order_relaxed);
                return;
            }

            std::vector<uint8_t> hdr;
            appendBextAndFmtChunks(hdr, nCh, sr, fmt);
            fp.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
            const size_t dataOffset = hdr.size();

            uint64_t dataBytes = 0;
            uint64_t totalFrames = 0;
            std::vector<float> drainScratch;
            std::vector<uint8_t> encodeScratch;
            const uint64_t rf64Thresh = rf64ThresholdBytes.load(std::memory_order_relaxed);

            auto drainAvailable = [&]()
            {
                for (;;)
                {
                    const uint64_t r = diskReadFrames.load(std::memory_order_relaxed);
                    const uint64_t w = diskWriteFrames.load(std::memory_order_acquire);
                    if (w <= r)
                        break;

                    const int delayMs = simulatedDiskDelayMs.load(std::memory_order_relaxed);
                    if (delayMs > 0)
                        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));

                    const uint64_t chunkFrames = std::min<uint64_t>(w - r, 4096ULL);
                    drainScratch.resize(static_cast<size_t>(chunkFrames) * static_cast<size_t>(nCh));
                    for (uint64_t f = 0; f < chunkFrames; ++f)
                    {
                        const size_t srcSlot = static_cast<size_t>((r + f) % diskRingCapFrames) * static_cast<size_t>(nCh);
                        const size_t dstSlot = static_cast<size_t>(f) * static_cast<size_t>(nCh);
                        std::memcpy(&drainScratch[dstSlot], &diskRing[srcSlot], static_cast<size_t>(nCh) * sizeof(float));
                    }
                    diskReadFrames.store(r + chunkFrames, std::memory_order_release);

                    encodeSamples(drainScratch.data(), drainScratch.size(), fmt, encodeScratch);
                    fp.write(reinterpret_cast<const char*>(encodeScratch.data()),
                             static_cast<std::streamsize>(encodeScratch.size()));
                    dataBytes += encodeScratch.size();
                    totalFrames += chunkFrames;
                    framesWrittenToFile.store(totalFrames, std::memory_order_relaxed);
                    if ((dataOffset + dataBytes) >= rf64Thresh && !activeIsRf64.exchange(true, std::memory_order_relaxed))
                        rf64Upgrades.fetch_add(1, std::memory_order_relaxed);
                }
            };

            while (!writerStop.load(std::memory_order_acquire))
            {
                drainAvailable();
                std::unique_lock<std::mutex> lk(writerCvMutex);
                writerCv.wait_for(lk, std::chrono::milliseconds(10), [this]()
                {
                    return writerStop.load(std::memory_order_acquire)
                        || diskWriteFrames.load(std::memory_order_acquire) > diskReadFrames.load(std::memory_order_relaxed);
                });
            }
            drainAvailable();

            std::vector<RecordMarker> markersCopy;
            {
                std::lock_guard<std::mutex> ml(markerMutex);
                markersCopy = activeMarkers;
            }
            bool isRf64 = false;
            finalizeWavHeaderAndCsv(fp, csvFile, dataOffset, dataBytes, totalFrames,
                                    markersCopy, rf64Thresh, &isRf64);
            activeIsRf64.store(isRf64, std::memory_order_relaxed);
            if (isRf64)
                rf64Upgrades.store(1, std::memory_order_relaxed);
        }

        static constexpr int kRtScratchMaxSamples = 4096;

        mutable std::mutex controlMutex;
        mutable std::mutex markerMutex;
        double sr{DEFAULT_SAMPLE_RATE};
        int maxBlock{DEFAULT_BUFFER_SIZE};

        std::vector<RecordTrackSpec> armedTracks;
        std::array<RtTrackEntry, kMaxTracks> rtTrackTable{};
        std::atomic<int> rtActiveTrackCount{1};

        std::atomic<RecordSampleFormat> format{RecordSampleFormat::Float32};
        std::atomic<bool> recordingActive{false};
        std::atomic<bool> diskCaptureActive{false};
        std::atomic<bool> replayEnabled{false};
        std::atomic<bool> replayCaptureActive{false};
        std::atomic<bool> diskSlowAlarm{false};
        std::atomic<uint64_t> rf64ThresholdBytes{kDefaultRf64ThresholdBytes};
        std::atomic<int> simulatedDiskDelayMs{0};
        std::atomic<size_t> diskRingOverrideFramesForTest{0};

        std::vector<float> diskRing;
        size_t diskRingCapFrames{0};
        std::atomic<uint64_t> diskWriteFrames{0};
        std::atomic<uint64_t> diskReadFrames{0};
        std::atomic<uint64_t> ringOverruns{0};
        std::atomic<uint64_t> framesWrittenToFile{0};
        std::atomic<uint64_t> rf64Upgrades{0};
        std::atomic<bool> activeIsRf64{false};

        std::vector<float> replayRing;
        size_t replayCapFrames{0};
        int replayDurationSec{120};
        int replayChannelCount{2};
        std::atomic<uint64_t> replayTotalWritten{0};
        std::vector<RecordMarker> activeMarkers;
        std::vector<RecordMarker> replayMarkers;
        std::atomic<uint64_t> lastCaptureSampleStart{0};

        int activeChannelCount{2};
        juce::File activeWavFile;
        juce::File activeCsvFile;

        std::atomic<bool> writerStop{false};
        std::atomic<bool> rtCaptureInFlight{false};
        std::mutex writerCvMutex;
        std::condition_variable writerCv;
        std::thread writerThread;
        std::atomic<uint64_t> stateEpoch{1};
    };
} // namespace dsd
