#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace dsd
{
    enum class AlarmKind : uint32_t
    {
        DeadAir         = 1u << 0,
        Overload        = 1u << 1,
        Loudness        = 1u << 2,
        DeviceLost      = 1u << 3,
        XrunBurst       = 1u << 4,
        RemoteIntrusion = 1u << 5,
        DiskSlow        = 1u << 6
    };

    inline constexpr const char* alarmKindId(AlarmKind k) noexcept
    {
        switch (k)
        {
            case AlarmKind::DeadAir:         return "dead_air";
            case AlarmKind::Overload:        return "overload";
            case AlarmKind::Loudness:        return "loudness";
            case AlarmKind::DeviceLost:      return "device_lost";
            case AlarmKind::XrunBurst:       return "xrun_burst";
            case AlarmKind::RemoteIntrusion: return "remote_intrusion";
            case AlarmKind::DiskSlow:        return "disk_slow";
            default:                         return "unknown";
        }
    }

    inline constexpr const char* alarmKindLabel(AlarmKind k) noexcept
    {
        switch (k)
        {
            case AlarmKind::DeadAir:         return "Dead Air";
            case AlarmKind::Overload:        return "Overload";
            case AlarmKind::Loudness:        return "Loudness Over Target";
            case AlarmKind::DeviceLost:      return "Device Lost";
            case AlarmKind::XrunBurst:       return "Xrun Burst";
            case AlarmKind::RemoteIntrusion: return "Remote Intrusion";
            case AlarmKind::DiskSlow:        return "Recorder Disk Slow";
            default:                         return "Alarm";
        }
    }

    struct AlarmEventEntry
    {
        int64_t timestampMs{0};
        AlarmKind kind{AlarmKind::DeadAir};
        bool active{false};
        std::string message;
    };

    struct LoudnessAlarmBusSample
    {
        float shortTermLufs{-200.0f};
        float targetLufs{-14.0f};
        bool active{false};
    };

    struct AlarmRtBlockInput
    {
        static constexpr int kMaxLoudnessBuses = 17; // 1 Master + 8 Matrices + 8 Outputs
        double sampleRate{48000.0};
        int numSamples{128};
        bool liveState{false};
        float streamPeakLinear{0.0f};
        bool anyChannelClipped{false};
        float maxBusTruePeakDb{-200.0f};
        uint64_t totalXrunCount{0};
        int numLoudnessBuses{0};
        std::array<LoudnessAlarmBusSample, kMaxLoudnessBuses> loudnessBuses{};
    };

    /**
     * Broadcast alarm monitor (SPEC_BROADCAST_FEATURES section 8, M6-06).
     *
     * Audio-thread evaluation uses only atomics and preallocated fixed arrays (R-04).
     * Non-RT event log diffing feeds StateObserver ("alarm" topic), tray, and status bar.
     */
    class AlarmMonitor
    {
    public:
        static constexpr uint32_t kAllAlarmBits =
            static_cast<uint32_t>(AlarmKind::DeadAir)
          | static_cast<uint32_t>(AlarmKind::Overload)
          | static_cast<uint32_t>(AlarmKind::Loudness)
          | static_cast<uint32_t>(AlarmKind::DeviceLost)
          | static_cast<uint32_t>(AlarmKind::XrunBurst)
          | static_cast<uint32_t>(AlarmKind::RemoteIntrusion)
          | static_cast<uint32_t>(AlarmKind::DiskSlow);

        void reset() noexcept
        {
            rtSamplePos = 0;
            deadAirQuietSamples = 0;
            overloadHoldSamples = 0;
            loudnessOverSamples.fill(0);
            xrunSampleTimes.fill(0);
            xrunHead = 0;
            xrunStored = 0;
            lastObservedXrunTotal = 0;
            rtMask.store(0u, std::memory_order_relaxed);
            deviceLostActive.store(false, std::memory_order_relaxed);
            simulatedDeviceLost.store(false, std::memory_order_relaxed);
            remoteIntrusionActive.store(false, std::memory_order_relaxed);
            diskSlowActive.store(false, std::memory_order_relaxed);
            simulatedXruns.store(0u, std::memory_order_relaxed);
            updateCombinedMask();
        }

        // Configurable thresholds (SPEC_BROADCAST 8)
        void setDeadAirThresholdDb(float db) noexcept { deadAirThresholdDb.store(std::clamp(db, -80.0f, -20.0f), std::memory_order_relaxed); }
        float getDeadAirThresholdDb() const noexcept { return deadAirThresholdDb.load(std::memory_order_relaxed); }
        void setDeadAirDurationSec(float sec) noexcept { deadAirDurationSec.store(std::clamp(sec, 1.0f, 60.0f), std::memory_order_relaxed); }
        float getDeadAirDurationSec() const noexcept { return deadAirDurationSec.load(std::memory_order_relaxed); }

        void setLoudnessOverLu(float lu) noexcept { loudnessOverLu.store(std::clamp(lu, 0.5f, 12.0f), std::memory_order_relaxed); }
        float getLoudnessOverLu() const noexcept { return loudnessOverLu.load(std::memory_order_relaxed); }
        void setLoudnessDurationSec(float sec) noexcept { loudnessDurationSec.store(std::clamp(sec, 1.0f, 60.0f), std::memory_order_relaxed); }
        float getLoudnessDurationSec() const noexcept { return loudnessDurationSec.load(std::memory_order_relaxed); }

        void setOverloadMaxDbTp(float dbTp) noexcept { overloadMaxDbTp.store(std::clamp(dbTp, -6.0f, 0.0f), std::memory_order_relaxed); }
        float getOverloadMaxDbTp() const noexcept { return overloadMaxDbTp.load(std::memory_order_relaxed); }

        void setXrunBurstThreshold(int maxAllowedInWindow) noexcept { xrunBurstCount.store(std::clamp(maxAllowedInWindow, 1, 20), std::memory_order_relaxed); }
        int getXrunBurstThreshold() const noexcept { return xrunBurstCount.load(std::memory_order_relaxed); }
        void setXrunWindowSec(float sec) noexcept { xrunWindowSec.store(std::clamp(sec, 1.0f, 60.0f), std::memory_order_relaxed); }
        float getXrunWindowSec() const noexcept { return xrunWindowSec.load(std::memory_order_relaxed); }

        void setMonitorBeepEnabled(bool en) noexcept { monitorBeepEnabled.store(en, std::memory_order_relaxed); }
        bool isMonitorBeepEnabled() const noexcept { return monitorBeepEnabled.load(std::memory_order_relaxed); }

        // Non-RT health injectors / state updaters
        void setHardwareDeviceLostActive(bool lost) noexcept
        {
            deviceLostActive.store(lost, std::memory_order_relaxed);
            updateCombinedMask();
        }
        void setSimulatedDeviceLost(bool lost) noexcept
        {
            simulatedDeviceLost.store(lost, std::memory_order_relaxed);
            updateCombinedMask();
        }
        bool isDeviceLostActive() const noexcept
        {
            return deviceLostActive.load(std::memory_order_relaxed) || simulatedDeviceLost.load(std::memory_order_relaxed);
        }

        void setRemoteIntrusionActive(bool active) noexcept
        {
            remoteIntrusionActive.store(active, std::memory_order_relaxed);
            updateCombinedMask();
        }
        bool isRemoteIntrusionActive() const noexcept
        {
            return remoteIntrusionActive.load(std::memory_order_relaxed);
        }

        void setDiskSlowActive(bool active) noexcept
        {
            diskSlowActive.store(active, std::memory_order_relaxed);
            updateCombinedMask();
        }
        bool isDiskSlowActive() const noexcept
        {
            return diskSlowActive.load(std::memory_order_relaxed);
        }

        void recordSimulatedXrun(uint32_t count = 1) noexcept
        {
            simulatedXruns.fetch_add(count, std::memory_order_relaxed);
        }

        uint32_t getActiveMask() const noexcept { return combinedMask.load(std::memory_order_acquire); }
        bool hasAnyAlarm() const noexcept { return getActiveMask() != 0u; }
        bool isAlarmActive(AlarmKind kind) const noexcept
        {
            return (getActiveMask() & static_cast<uint32_t>(kind)) != 0u;
        }

        void evaluateAudioBlockRT(const AlarmRtBlockInput& in) noexcept
        {
            const double sr = (in.sampleRate > 1000.0) ? in.sampleRate : 48000.0;
            const int64_t n = std::max(0, in.numSamples);
            rtSamplePos += n;

            uint32_t mask = 0u;

            // 1. Dead air: stream bus < -50 dBFS (configurable) for 10 s while LIVE
            if (in.liveState && n > 0)
            {
                const float lin = std::max(in.streamPeakLinear, 1.0e-10f);
                const float db = 20.0f * std::log10(lin);
                if (db < deadAirThresholdDb.load(std::memory_order_relaxed))
                    deadAirQuietSamples += n;
                else
                    deadAirQuietSamples = 0;

                const int64_t thresholdSamples = static_cast<int64_t>(std::llround(
                    static_cast<double>(deadAirDurationSec.load(std::memory_order_relaxed)) * sr));
                if (deadAirQuietSamples >= thresholdSamples)
                    mask |= static_cast<uint32_t>(AlarmKind::DeadAir);
            }
            else
            {
                deadAirQuietSamples = 0;
            }

            // 2. Overload: true peak above bus maximum or clip in any channel stage (held >= 1 s so observers catch transient clips)
            const float ovLimit = overloadMaxDbTp.load(std::memory_order_relaxed);
            if (in.anyChannelClipped || in.maxBusTruePeakDb > ovLimit)
            {
                overloadHoldSamples = static_cast<int64_t>(std::llround(sr));
                mask |= static_cast<uint32_t>(AlarmKind::Overload);
            }
            else if (overloadHoldSamples > 0)
            {
                overloadHoldSamples = std::max<int64_t>(0, overloadHoldSamples - n);
                if (overloadHoldSamples > 0)
                    mask |= static_cast<uint32_t>(AlarmKind::Overload);
            }

            // 3. Loudness (SPEC 3.4): short-term loudness > target + 3 LU sustained for 10 s
            const float overLu = loudnessOverLu.load(std::memory_order_relaxed);
            const int64_t loudThreshSamples = static_cast<int64_t>(std::llround(
                static_cast<double>(loudnessDurationSec.load(std::memory_order_relaxed)) * sr));
            const int count = std::clamp(in.numLoudnessBuses, 0, AlarmRtBlockInput::kMaxLoudnessBuses);
            bool anyLoudOver = false;
            for (int i = 0; i < count; ++i)
            {
                const auto& b = in.loudnessBuses[static_cast<size_t>(i)];
                if (b.active && b.shortTermLufs > -190.0f && b.shortTermLufs > (b.targetLufs + overLu))
                {
                    loudnessOverSamples[static_cast<size_t>(i)] += n;
                    if (loudnessOverSamples[static_cast<size_t>(i)] >= loudThreshSamples)
                        anyLoudOver = true;
                }
                else
                {
                    loudnessOverSamples[static_cast<size_t>(i)] = 0;
                }
            }
            if (anyLoudOver)
                mask |= static_cast<uint32_t>(AlarmKind::Loudness);

            // 4. Xrun burst: more than 3 xruns within 10 s window
            const uint64_t curXruns = in.totalXrunCount + simulatedXruns.load(std::memory_order_relaxed);
            if (curXruns > lastObservedXrunTotal)
            {
                const uint64_t delta = std::min<uint64_t>(curXruns - lastObservedXrunTotal, kMaxXrunRing);
                for (uint64_t k = 0; k < delta; ++k)
                {
                    xrunSampleTimes[static_cast<size_t>(xrunHead)] = rtSamplePos;
                    xrunHead = (xrunHead + 1) % kMaxXrunRing;
                    if (xrunStored < kMaxXrunRing)
                        ++xrunStored;
                }
                lastObservedXrunTotal = curXruns;
            }
            const int64_t winSamples = static_cast<int64_t>(std::llround(
                static_cast<double>(xrunWindowSec.load(std::memory_order_relaxed)) * sr));
            const int64_t cutoff = rtSamplePos - winSamples;
            int recentXruns = 0;
            for (int k = 0; k < xrunStored; ++k)
            {
                if (xrunSampleTimes[static_cast<size_t>(k)] >= cutoff)
                    ++recentXruns;
            }
            if (recentXruns > xrunBurstCount.load(std::memory_order_relaxed))
                mask |= static_cast<uint32_t>(AlarmKind::XrunBurst);

            rtMask.store(mask, std::memory_order_relaxed);
            updateCombinedMask();
        }

        // Monitor-only audible alarm tone (preallocated phase state, strictly excluded from Master/Stream).
        void renderMonitorBeepRT(float* monL, float* monR, int numSamples, double sampleRate) noexcept
        {
            if (monL == nullptr || monR == nullptr || numSamples <= 0)
                return;
            if (!monitorBeepEnabled.load(std::memory_order_relaxed) || !hasAnyAlarm())
            {
                beepSamplePos = 0;
                beepPhase = 0.0;
                return;
            }

            const double sr = (sampleRate > 1000.0) ? sampleRate : 48000.0;
            const int64_t cycleSamples = static_cast<int64_t>(std::llround(2.0 * sr));
            const int64_t pulseSamples = static_cast<int64_t>(std::llround(0.12 * sr));
            const double twoPi = 6.28318530717958647692;
            const double inc = twoPi * 880.0 / sr;
            constexpr float kBeepAmp = 0.06309573f; // -24 dBFS gentle alert tone

            for (int i = 0; i < numSamples; ++i)
            {
                const int64_t mod = beepSamplePos % cycleSamples;
                if (mod < pulseSamples)
                {
                    const float env = static_cast<float>(std::sin(3.14159265358979323846 * static_cast<double>(mod) / static_cast<double>(pulseSamples)));
                    const float tone = kBeepAmp * env * static_cast<float>(std::sin(beepPhase));
                    monL[i] += tone;
                    monR[i] += tone;
                }
                beepPhase += inc;
                if (beepPhase >= twoPi)
                    beepPhase -= twoPi;
                ++beepSamplePos;
            }
        }

        // Non-RT transition poll for StateObserver ("alarm" topic) and Event Log.
        bool pollTransitionsNonRt(int64_t nowMs, uint32_t& outMask, std::vector<AlarmEventEntry>& outTransitions)
        {
            outTransitions.clear();
            const uint32_t cur = getActiveMask();
            outMask = cur;

            std::lock_guard<std::mutex> lock(eventMutex);
            const uint32_t diff = cur ^ lastLoggedMask;
            if (diff == 0u)
                return false;

            static constexpr AlarmKind kOrder[] = {
                AlarmKind::DeadAir,
                AlarmKind::Overload,
                AlarmKind::Loudness,
                AlarmKind::DeviceLost,
                AlarmKind::XrunBurst,
                AlarmKind::RemoteIntrusion,
                AlarmKind::DiskSlow
            };
            for (const AlarmKind k : kOrder)
            {
                const uint32_t bit = static_cast<uint32_t>(k);
                if ((diff & bit) != 0u)
                {
                    const bool raised = (cur & bit) != 0u;
                    AlarmEventEntry entry;
                    entry.timestampMs = nowMs;
                    entry.kind = k;
                    entry.active = raised;
                    entry.message = std::string(alarmKindLabel(k)) + (raised ? " ACTIVE" : " cleared");
                    eventLog.push_back(entry);
                    while (eventLog.size() > 256)
                        eventLog.pop_front();
                    outTransitions.push_back(std::move(entry));
                }
            }
            lastLoggedMask = cur;
            return !outTransitions.empty();
        }

        std::vector<AlarmEventEntry> getEventLog() const
        {
            std::lock_guard<std::mutex> lock(eventMutex);
            return { eventLog.begin(), eventLog.end() };
        }

        void clearEventLog()
        {
            std::lock_guard<std::mutex> lock(eventMutex);
            eventLog.clear();
        }

        static std::vector<std::string> maskToIds(uint32_t mask)
        {
            std::vector<std::string> ids;
            static constexpr AlarmKind kOrder[] = {
                AlarmKind::DeadAir,
                AlarmKind::Overload,
                AlarmKind::Loudness,
                AlarmKind::DeviceLost,
                AlarmKind::XrunBurst,
                AlarmKind::RemoteIntrusion,
                AlarmKind::DiskSlow
            };
            for (const AlarmKind k : kOrder)
            {
                if ((mask & static_cast<uint32_t>(k)) != 0u)
                    ids.emplace_back(alarmKindId(k));
            }
            return ids;
        }

    private:
        void updateCombinedMask() noexcept
        {
            uint32_t nonRt = 0u;
            if (isDeviceLostActive())
                nonRt |= static_cast<uint32_t>(AlarmKind::DeviceLost);
            if (isRemoteIntrusionActive())
                nonRt |= static_cast<uint32_t>(AlarmKind::RemoteIntrusion);
            if (isDiskSlowActive())
                nonRt |= static_cast<uint32_t>(AlarmKind::DiskSlow);
            combinedMask.store(rtMask.load(std::memory_order_relaxed) | nonRt, std::memory_order_release);
        }

        static constexpr int kMaxXrunRing = 64;

        std::atomic<float> deadAirThresholdDb{-50.0f};
        std::atomic<float> deadAirDurationSec{10.0f};
        std::atomic<float> loudnessOverLu{3.0f};
        std::atomic<float> loudnessDurationSec{10.0f};
        std::atomic<float> overloadMaxDbTp{-1.0f};
        std::atomic<int>   xrunBurstCount{3};
        std::atomic<float> xrunWindowSec{10.0f};
        std::atomic<bool>  monitorBeepEnabled{false};

        int64_t rtSamplePos{0};
        int64_t deadAirQuietSamples{0};
        int64_t overloadHoldSamples{0};
        std::array<int64_t, AlarmRtBlockInput::kMaxLoudnessBuses> loudnessOverSamples{};
        std::array<int64_t, kMaxXrunRing> xrunSampleTimes{};
        int xrunHead{0};
        int xrunStored{0};
        uint64_t lastObservedXrunTotal{0};

        int64_t beepSamplePos{0};
        double beepPhase{0.0};

        std::atomic<uint32_t> rtMask{0u};
        std::atomic<bool> deviceLostActive{false};
        std::atomic<bool> simulatedDeviceLost{false};
        std::atomic<bool> remoteIntrusionActive{false};
        std::atomic<bool> diskSlowActive{false};
        std::atomic<uint32_t> simulatedXruns{0u};
        std::atomic<uint32_t> combinedMask{0u};

        mutable std::mutex eventMutex;
        uint32_t lastLoggedMask{0u};
        std::deque<AlarmEventEntry> eventLog;
    };
} // namespace dsd
