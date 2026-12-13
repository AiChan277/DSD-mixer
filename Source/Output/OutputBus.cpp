#include "Output/OutputBus.h"
#include "Audio/MultiDeviceManager.h"

namespace dsd
{
    OutputBus::OutputBus(BusID id, const std::string& initialName, int targetDeviceChOffset)
        : busID(id), name(initialName), deviceChannelOffset(targetDeviceChOffset)
    {
    }

    OutputBus::~OutputBus()
    {
        std::lock_guard<std::mutex> lock(sinkControlMutex);
        OutputSink* const tail = activeSink.exchange(nullptr, std::memory_order_seq_cst);
        if (tail != nullptr)
            sinkReclaimer.retire(std::unique_ptr<OutputSink>(tail));
        sinkReclaimer.drainAll();
    }

    std::string OutputBus::getOutputDeviceName() const
    {
        std::lock_guard<std::mutex> lock(deviceNameMutex);
        return outputDeviceName;
    }

    void OutputBus::setOutputDeviceName(const std::string& name)
    {
        std::unique_ptr<OutputSink> nextSink;
        if (deviceChannelOffset.load(std::memory_order_relaxed) < 0
            && name != "Default Master Out"
            && name != "None"
            && !name.empty())
        {
            nextSink = MultiDeviceManager::getInstance().createOutputSinkFor(name);
        }

        {
            std::lock_guard<std::mutex> lock(deviceNameMutex);
            outputDeviceName = name;
        }

        setOutputSink(std::move(nextSink));
    }

    void OutputBus::setOutputSink(std::unique_ptr<OutputSink> newSink)
    {
        std::lock_guard<std::mutex> lock(sinkControlMutex);
        if (newSink != nullptr)
        {
            newSink->prepare(preparedSampleRate.load(std::memory_order_relaxed),
                             preparedBlockSize.load(std::memory_order_relaxed));
        }

        OutputSink* const rawNew = newSink.release();
        OutputSink* const oldSink = activeSink.exchange(rawNew, std::memory_order_seq_cst);
        if (oldSink != nullptr)
            sinkReclaimer.retire(std::unique_ptr<OutputSink>(oldSink));
    }

    void OutputBus::reclaimRetiredSinks()
    {
        sinkReclaimer.reclaimReady();
    }

    size_t OutputBus::getRetiredSinkCount() const
    {
        return sinkReclaimer.getRetiredCount();
    }

    bool OutputBus::hasDedicatedSink() const noexcept
    {
        return activeSink.load(std::memory_order_acquire) != nullptr;
    }

    void OutputBus::prepare(double sampleRate, int maxBlockSize)
    {
        const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        const int safeBlock = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        preparedSampleRate.store(safeRate, std::memory_order_relaxed);
        preparedBlockSize.store(safeBlock, std::memory_order_relaxed);

        busBuffer.setSize(2, safeBlock, false, true, true);
        busBuffer.clear();

        faderProcessor.prepare(safeRate);
        faderProcessor.reset(GainProcessor::dbToLinear(faderDb.load()));
        faderRampTarget.value.store(faderDb.load(), std::memory_order_relaxed);
        lastFaderRampGen = faderRampTarget.writeGen.load(std::memory_order_acquire);

        muteRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        meterProcessor.prepare(safeRate);
        limiter.prepare(safeRate);
        loudness.prepare(safeRate);

        std::lock_guard<std::mutex> lock(sinkControlMutex);
        if (OutputSink* const sink = activeSink.load(std::memory_order_acquire))
            sink->prepare(safeRate, safeBlock);
    }

    void OutputBus::releaseResources()
    {
        busBuffer.setSize(0, 0);
        meterProcessor.reset();

        std::lock_guard<std::mutex> lock(sinkControlMutex);
        if (OutputSink* const sink = activeSink.load(std::memory_order_acquire))
            sink->releaseResources();
        sinkReclaimer.reclaimReady();
    }

    void OutputBus::setFaderDb(float db) noexcept
    {
        setFaderDbWithRamp(db, -1.0f, false);
    }

    void OutputBus::setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain) noexcept
    {
        const float clamped = std::clamp(db, MIN_FADER_DB, MAX_FADER_DB);
        faderDb.store(clamped, std::memory_order_relaxed);
        faderRampTarget.store(clamped, rampMs, rampInDbDomain);
    }

    void OutputBus::processBlock(int numSamples)
    {
        if (numSamples <= 0 || busBuffer.getNumChannels() < 2)
            return;

        const uint32_t fGen = faderRampTarget.writeGen.load(std::memory_order_acquire);
        if (fGen != lastFaderRampGen)
        {
            lastFaderRampGen = fGen;
            faderProcessor.setTargetGainDb(faderRampTarget.value.load(std::memory_order_relaxed),
                                           static_cast<double>(faderRampTarget.rampMs.load(std::memory_order_relaxed)),
                                           faderRampTarget.dbDomain.load(std::memory_order_relaxed));
        }
        faderProcessor.processBlock(busBuffer.getArrayOfWritePointers(), 2, numSamples);

        muteRamp.setTarget(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);
        if (muteRamp.isRamping())
        {
            float* l = busBuffer.getWritePointer(0);
            float* r = busBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = muteRamp.nextSample();
                l[i] *= g;
                r[i] *= g;
            }
        }
        else if (muteRamp.getCurrent() <= 0.0f)
        {
            busBuffer.clear(0, numSamples);
        }

        limiter.process(busBuffer.getWritePointer(0), busBuffer.getWritePointer(1), numSamples);
        loudness.process(busBuffer.getReadPointer(0), busBuffer.getReadPointer(1), numSamples);

        meterProcessor.processBlock(busBuffer.getReadPointer(0),
                                    busBuffer.getReadPointer(1),
                                    numSamples,
                                    meterValues);

        // Render to dedicated output sink via RCU atomic load guarded by epoch.
        // Muted outputs keep writing silence so secondary FIFOs and drift tracking remain stable (ARCH RT-5).
        EpochReclaimer::ReaderGuard readerGuard(sinkReclaimer);
        if (OutputSink* const sink = activeSink.load(std::memory_order_seq_cst))
        {
            sink->writeBlock(busBuffer, numSamples);
        }
    }
} // namespace dsd
