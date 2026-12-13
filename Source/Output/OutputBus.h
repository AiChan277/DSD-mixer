#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "Audio/AudioTypes.h"
#include "Audio/EpochReclaimer.h"
#include "Output/OutputSink.h"
#include "DSP/GainProcessor.h"
#include "DSP/LinearSwitchRamp.h"
#include "DSP/MeterProcessor.h"
#include "DSP/TruePeakLimiter.h"
#include "DSP/LoudnessMeter.h"
#include <atomic>
#include <mutex>
#include <string>
#include <memory>

namespace dsd
{
    class OutputBus
    {
    public:
        OutputBus(BusID id, const std::string& initialName, int targetDeviceChOffset = -1);
        ~OutputBus();

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();

        void processBlock(int numSamples);

        BusID getBusID() const noexcept { return busID; }

        std::string getName() const { return name; }
        void setName(const std::string& newName) { name = newName; }

        std::string getOutputDeviceName() const;
        void setOutputDeviceName(const std::string& name);

        /** Atomically publishes a new output sink for the audio thread and retires any
            previous sink through EpochReclaimer (control/UI threads only). */
        void setOutputSink(std::unique_ptr<OutputSink> newSink);

        /** Reclaims previously retired sinks once the audio thread has passed their epochs. */
        void reclaimRetiredSinks();
        size_t getRetiredSinkCount() const;

        int getDeviceChannelOffset() const noexcept { return deviceChannelOffset.load(std::memory_order_relaxed); }
        void setDeviceChannelOffset(int offset) noexcept { deviceChannelOffset.store(offset, std::memory_order_relaxed); }

        void setFaderDb(float db) noexcept;
        void setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain = false) noexcept;
        float getFaderDb() const noexcept { return faderDb.load(std::memory_order_relaxed); }

        void setMute(bool isMuted) noexcept { mute.store(isMuted, std::memory_order_relaxed); }
        bool getMute() const noexcept { return mute.load(std::memory_order_relaxed); }

        void setMonitor(bool isMon) noexcept { monitor.store(isMon, std::memory_order_relaxed); }
        bool getMonitor() const noexcept { return monitor.load(std::memory_order_relaxed); }

        // Output protection and loudness (post-fader, post-limiter = what leaves the bus)
        TruePeakLimiter& getLimiter() noexcept { return limiter; }
        const TruePeakLimiter& getLimiter() const noexcept { return limiter; }
        LoudnessMeter& getLoudnessMeter() noexcept { return loudness; }
        const LoudnessMeter& getLoudnessMeter() const noexcept { return loudness; }
        void setLoudnessTargetLufs(float targetLufs) noexcept { loudnessTargetLufs.store(std::clamp(targetLufs, -36.0f, -6.0f), std::memory_order_relaxed); }
        float getLoudnessTargetLufs() const noexcept { return loudnessTargetLufs.load(std::memory_order_relaxed); }

        MeterValues& getMeterValues() noexcept { return meterValues; }
        const MeterValues& getMeterValues() const noexcept { return meterValues; }
        MeterProcessor& getMeterProcessor() noexcept { return meterProcessor; }
        const MeterProcessor& getMeterProcessor() const noexcept { return meterProcessor; }
        void setGlobalMeterMode(MeterMode mode) noexcept { meterProcessor.setGlobalMode(mode); }
        void setMeterModeOverride(int modeOrInherit) noexcept { meterProcessor.setModeOverride(modeOrInherit); }
        int getMeterModeOverride() const noexcept { return meterProcessor.getModeOverride(); }
        MeterMode getEffectiveMeterMode() const noexcept { return meterProcessor.getEffectiveMode(); }
        void setVuReferenceDb(float refDbfs) noexcept { meterProcessor.setVuReferenceDb(refDbfs); }

        juce::AudioBuffer<float>& getBuffer() noexcept { return busBuffer; }
        const juce::AudioBuffer<float>& getBuffer() const noexcept { return busBuffer; }

        bool hasDedicatedSink() const noexcept;

        template <typename Fn>
        void withOutputSink(Fn&& fn) const
        {
            EpochReclaimer::ReaderGuard readerGuard(sinkReclaimer);
            fn(activeSink.load(std::memory_order_seq_cst));
        }

    private:
        BusID busID;
        std::string name;
        std::string outputDeviceName{"None"};

        std::atomic<int> deviceChannelOffset{-1}; // e.g. 0 for Ch 1/2, 2 for Ch 3/4, -1 for null/unassigned
        std::atomic<float> faderDb{0.0f};
        std::atomic<bool> mute{false};
        std::atomic<bool> monitor{false};

        GainProcessor faderProcessor;
        AtomicRampTarget faderRampTarget;
        uint32_t lastFaderRampGen{0};
        LinearSwitchRamp muteRamp;
        MeterProcessor meterProcessor;
        MeterValues meterValues;
        TruePeakLimiter limiter;
        LoudnessMeter loudness;
        std::atomic<float> loudnessTargetLufs{-14.0f};

        juce::AudioBuffer<float> busBuffer;
        std::atomic<OutputSink*> activeSink{nullptr};
        mutable EpochReclaimer sinkReclaimer;
        mutable std::mutex sinkControlMutex;
        mutable std::mutex deviceNameMutex;
        std::atomic<double> preparedSampleRate{DEFAULT_SAMPLE_RATE};
        std::atomic<int> preparedBlockSize{DEFAULT_BUFFER_SIZE};
    };
} // namespace dsd
