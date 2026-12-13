#include "Audio/AudioEngine.h"
#include <juce_core/juce_core.h>

namespace dsd
{
    AudioEngine::AudioEngine()
    {
        prepare(DEFAULT_SAMPLE_RATE, DEFAULT_BUFFER_SIZE, 2);
    }

    AudioEngine::~AudioEngine()
    {
        audioDeviceStopped();
    }

    void AudioEngine::prepare(double sampleRate, int maxBlockSize, int numInputs)
    {
        currentSampleRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        currentBlockSize = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        const int maxIn = std::max(2, numInputs);

        // Preallocate scratch buffers
        tempInputBuffer.setSize(maxIn, currentBlockSize, false, true, true);
        tempInputBuffer.clear();

        channelManager.prepare(currentSampleRate, currentBlockSize);
        routingEngine.prepare(currentSampleRate, currentBlockSize);
        autoDucker.prepare(currentSampleRate);
        busManager.prepare(currentSampleRate, currentBlockSize);
        outputManager.prepare(currentSampleRate, currentBlockSize);
        dspScheduler.setSampleRate(currentSampleRate);

        const double deadlineMs = (static_cast<double>(currentBlockSize) / currentSampleRate) * 1000.0;
        perfStats.deadlineMs.store(deadlineMs, std::memory_order_relaxed);
        perfStats.currentHeadroomMs.store(deadlineMs, std::memory_order_relaxed);
        perfStats.minHeadroomMs.store(deadlineMs, std::memory_order_relaxed);
        perfStats.activeWorkersCount.store(dspScheduler.getNumWorkers(), std::memory_order_relaxed);
    }

    void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
    {
        if (device == nullptr)
            return;

        const double sr = device->getCurrentSampleRate();
        const int bs = device->getCurrentBufferSizeSamples();
        const int numIn = device->getActiveInputChannels().countNumberOfSetBits();
        prepare(sr, bs, numIn);
    }

    void AudioEngine::audioDeviceStopped()
    {
        channelManager.releaseResources();
        routingEngine.releaseResources();
        busManager.releaseResources();
        outputManager.releaseResources();

        tempInputBuffer.setSize(0, 0);
    }

    void AudioEngine::audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                                      int numInputChannels,
                                                      float* const* outputChannelData,
                                                      int numOutputChannels,
                                                      int numSamples,
                                                      const juce::AudioIODeviceCallbackContext& /*context*/)
    {
        if (numSamples <= 0)
            return;

        // Flush denormals to zero for this callback. Decaying filter states
        // and plugin tails otherwise hit the slow denormal path on silence.
        juce::ScopedNoDenormals noDenormals;

        if (tempInputBuffer.getNumSamples() < numSamples)
            tempInputBuffer.setSize(std::max(2, std::max(numInputChannels, tempInputBuffer.getNumChannels())), numSamples, false, true, true);

        const int64_t startTicks = juce::Time::getHighResolutionTicks();

        // ====================================================================
        // PHASE 1: Copy Device Audio Inputs (Physical Microphones & Line Inputs)
        // ====================================================================
        const int numChannelsToCopy = std::min(numInputChannels, tempInputBuffer.getNumChannels());
        for (int ch = 0; ch < numChannelsToCopy; ++ch)
        {
            if (inputChannelData != nullptr && inputChannelData[ch] != nullptr)
                tempInputBuffer.copyFrom(ch, 0, inputChannelData[ch], numSamples);
            else
                tempInputBuffer.clear(ch, 0, numSamples);
        }
        for (int ch = numChannelsToCopy; ch < tempInputBuffer.getNumChannels(); ++ch)
            tempInputBuffer.clear(ch, 0, numSamples);

        // Plugin delay compensation targets (from each rack's latency last block)
        updateDelayCompensation();

        // ====================================================================
        // PHASE 2: Channel DSP Processing (Multicore Scheduler Parallel Dispatch)
        // ====================================================================
        dspScheduler.processChannelsParallel(channelManager, tempInputBuffer, numSamples);

        // Auto-ducking: keyed from post-fader channel signals, applied before routing
        autoDucker.process(channelManager, numSamples);

        // ====================================================================
        // PHASE 3: Routing Matrix 16x4 Accumulation
        // ====================================================================
        routingEngine.routeChannelsToOutputs(channelManager, outputManager, numSamples);

        // ====================================================================
        // PHASE 4: Output Buses DSP Processing (4 Independent Output Strips)
        // ====================================================================
        outputManager.processOutputs(numSamples);

        // ====================================================================
        // PHASE 5: Output Hardware Copy
        // ====================================================================
        outputManager.writeToDeviceOutputs(outputChannelData, numOutputChannels, numSamples);

        // ====================================================================
        // Performance Timing & Deadline Monitoring
        // ====================================================================
        const int64_t endTicks = juce::Time::getHighResolutionTicks();
        const double elapsedSec = juce::Time::highResolutionTicksToSeconds(endTicks - startTicks);
        const double elapsedMs = elapsedSec * 1000.0;
        const double deadlineSec = (currentSampleRate > 0.0) ? (static_cast<double>(numSamples) / currentSampleRate) : 0.010;
        const double deadlineMs = deadlineSec * 1000.0;

        // DSP Load (%) = (DSP Processing Time / DSP Deadline) * 100
        const float currentLoad = (deadlineSec > 0.0) ? static_cast<float>((elapsedSec / deadlineSec) * 100.0) : 0.0f;
        const double headroomMs = std::max(0.0, deadlineMs - elapsedMs);

        perfStats.currentProcessingTimeMs.store(elapsedMs, std::memory_order_relaxed);
        perfStats.processingTimeMs.store(elapsedMs, std::memory_order_relaxed);
        perfStats.currentLoadPercent.store(currentLoad, std::memory_order_relaxed);
        perfStats.cpuLoadPercent.store(currentLoad, std::memory_order_relaxed);
        perfStats.deadlineMs.store(deadlineMs, std::memory_order_relaxed);
        perfStats.currentHeadroomMs.store(headroomMs, std::memory_order_relaxed);
        blockTimingHistogram.record(elapsedSec, deadlineSec);

        // Rolling EMA smoothing (~250 ms window): alpha = 0.05
        float prevAvgLoad = perfStats.avgLoadPercent.load(std::memory_order_relaxed);
        float newAvgLoad = (prevAvgLoad <= 0.001f) ? currentLoad : (0.95f * prevAvgLoad + 0.05f * currentLoad);
        perfStats.avgLoadPercent.store(newAvgLoad, std::memory_order_relaxed);

        double prevAvgTime = perfStats.avgProcessingTimeMs.load(std::memory_order_relaxed);
        double newAvgTime = (prevAvgTime <= 0.001) ? elapsedMs : (0.95 * prevAvgTime + 0.05 * elapsedMs);
        perfStats.avgProcessingTimeMs.store(newAvgTime, std::memory_order_relaxed);

        // True Peak Tracking (Non-smoothed historical maximum)
        float prevPeakLoad = perfStats.peakLoadPercent.load(std::memory_order_relaxed);
        if (currentLoad > prevPeakLoad)
            perfStats.peakLoadPercent.store(currentLoad, std::memory_order_relaxed);

        double prevPeakTime = perfStats.peakProcessingTimeMs.load(std::memory_order_relaxed);
        if (elapsedMs > prevPeakTime)
            perfStats.peakProcessingTimeMs.store(elapsedMs, std::memory_order_relaxed);

        double prevMinHeadroom = perfStats.minHeadroomMs.load(std::memory_order_relaxed);
        if (headroomMs < prevMinHeadroom)
            perfStats.minHeadroomMs.store(headroomMs, std::memory_order_relaxed);

        // Deadline Miss (DSP Overrun) detection: calculation exceeded block duration
        if (elapsedSec > deadlineSec)
        {
            perfStats.deadlineMissCount.fetch_add(1, std::memory_order_relaxed);
            perfStats.isGlitching.store(true, std::memory_order_relaxed);
            perfStats.lastDeadlineMissTimestampMs.store(juce::Time::currentTimeMillis(), std::memory_order_relaxed);
        }
        else
        {
            perfStats.isGlitching.store(false, std::memory_order_relaxed);
        }

        perfStats.activeWorkersCount.store(dspScheduler.getActiveWorkerCount(), std::memory_order_relaxed);

        // ====================================================================
        // PHASE 6: Adaptive Worker Pool Boundary Evaluation
        // ====================================================================
        dspScheduler.updateAdaptiveWorkerCount(elapsedSec, deadlineSec, channelManager.getNumChannels());
    }

    void AudioEngine::updateDelayCompensation() noexcept
    {
        const int numCh = channelManager.getNumChannels();
        const bool enabled = pdcEnabled.load(std::memory_order_relaxed);

        int maxLatency = 0;
        if (enabled)
        {
            for (int i = 0; i < numCh; ++i)
                if (const auto* ch = channelManager.getChannel(i))
                    maxLatency = std::max(maxLatency, ch->getPluginRack().getProcessingLatencySamples());
            maxLatency = std::min(maxLatency, CompensationDelay::kMaxDelaySamples);
        }

        for (int i = 0; i < numCh; ++i)
        {
            if (auto* ch = channelManager.getChannel(i))
            {
                const int own = ch->getPluginRack().getProcessingLatencySamples();
                ch->setCompensationDelaySamples(enabled ? std::max(0, maxLatency - own) : 0);
            }
        }

        pdcLatencySamples.store(maxLatency, std::memory_order_relaxed);
    }

    std::vector<CaptureDiagnostics> AudioEngine::getActiveCaptureDiagnostics() const
    {
        std::vector<CaptureDiagnostics> diags;
        const int numCh = channelManager.getNumChannels();
        for (int i = 0; i < numCh; ++i)
        {
            if (const auto* ch = channelManager.getChannel(i))
            {
                ch->withInputSource([&](const AudioInputSource* src)
                {
                    if (const auto* wac = dynamic_cast<const WindowAudioCapture*>(src))
                        diags.push_back(wac->getDiagnostics());
                });
            }
        }
        return diags;
    }

    double AudioEngine::getEstimatedOutputLatencyMs() const noexcept
    {
        return (currentSampleRate > 0.0) ? (static_cast<double>(currentBlockSize) / currentSampleRate * 1000.0) : 0.0;
    }

    double AudioEngine::getDspBlockMs() const noexcept
    {
        return (currentSampleRate > 0.0) ? (static_cast<double>(currentBlockSize) / currentSampleRate * 1000.0) : 0.0;
    }

    void AudioEngine::setCaptureLatencyMode(CaptureLatencyMode mode)
    {
        WindowAudioCapture::setGlobalLatencyMode(mode);
        const int numCh = channelManager.getNumChannels();
        for (int i = 0; i < numCh; ++i)
        {
            if (auto* ch = channelManager.getChannel(i))
            {
                ch->withInputSource([mode](AudioInputSource* src)
                {
                    if (auto* wac = dynamic_cast<WindowAudioCapture*>(src))
                        wac->setLatencyMode(mode);
                });
            }
        }
    }

    CaptureLatencyMode AudioEngine::getCaptureLatencyMode() const noexcept
    {
        return WindowAudioCapture::getGlobalLatencyMode();
    }

    int AudioEngine::pollAppCaptureRebind()
    {
        int reboundCount = 0;
        const int numCh = channelManager.getNumChannels();
        for (int i = 0; i < numCh; ++i)
        {
            auto* ch = channelManager.getChannel(i);
            if (ch == nullptr)
                continue;

            const std::string targetExe = ch->getPendingAppCaptureExe();
            if (targetExe.empty())
                continue;

            bool alreadyBoundAndAlive = false;
            ch->withInputSource([&alreadyBoundAndAlive](const AudioInputSource* src)
            {
                if (const auto* wac = dynamic_cast<const WindowAudioCapture*>(src))
                {
                    if (WindowAudioCapture::isProcessAlive(wac->getTargetPid()))
                        alreadyBoundAndAlive = true;
                }
            });

            if (alreadyBoundAndAlive)
                continue;

            const juce::uint32 pid = WindowAudioCapture::findProcessIdByExeName(targetExe);
            if (pid != 0)
            {
                ch->setInputSource(std::make_unique<WindowAudioCapture>(pid, juce::String(targetExe)));
                ++reboundCount;
            }
        }
        return reboundCount;
    }

    int AudioEngine::pollAppCaptureRebindIfDue(juce::uint32 minIntervalMs)
    {
        const juce::uint32 now = juce::Time::getMillisecondCounter();
        const juce::uint32 prev = lastRebindPollMs.load(std::memory_order_relaxed);
        if (now - prev < minIntervalMs)
            return 0;
        lastRebindPollMs.store(now, std::memory_order_relaxed);
        return pollAppCaptureRebind();
    }
} // namespace dsd
