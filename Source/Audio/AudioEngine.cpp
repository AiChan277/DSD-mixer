#include "Audio/AudioEngine.h"
#include "Params/EngineParamRegistry.h"
#include "Session/PresetManager.h"
#include <juce_core/juce_core.h>

namespace dsd
{
    namespace
    {
        struct GraphStageTaskContext
        {
            const ExecutionPlan* plan{nullptr};
            const ExecutionStage* stage{nullptr};
            ChannelManager* channelManager{nullptr};
            RoutingEngine* routingEngine{nullptr};
            OutputManager* outputManager{nullptr};
            MixerBusBank* busBank{nullptr};
            const juce::AudioBuffer<float>* tempInputBuffer{nullptr};
            int numSamples{0};
            bool anySolo{false};
            bool anyPfl{false};
            bool anyDirectMonitor{false};
        };

        void executeGraphStageTask(void* rawCtx, int taskIdx) noexcept
        {
            const auto* ctx = static_cast<const GraphStageTaskContext*>(rawCtx);
            const uint32_t nodeIdx = ctx->stage->plannedNodeIndices[static_cast<size_t>(taskIdx)];
            const auto& node = ctx->plan->nodes[nodeIdx];

            switch (node.type)
            {
                case NodeType::Source:
                    if (auto* ch = ctx->channelManager->getChannel(node.entityIndex))
                        ch->acquireSourceStage(*ctx->tempInputBuffer, ctx->numSamples);
                    break;

                case NodeType::VCA:
                    if (node.entityIndex == 0 && ctx->busBank != nullptr)
                        ctx->busBank->applyVcaScalingToMembers(*ctx->channelManager);
                    break;

                case NodeType::Channel:
                    if (auto* ch = ctx->channelManager->getChannel(node.entityIndex))
                        ch->processChannelStage(ctx->numSamples);
                    break;

                case NodeType::Group:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processGroupNode(node.entityIndex, *ctx->channelManager, ctx->numSamples);
                    break;

                case NodeType::Aux:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processAuxNode(node.entityIndex, *ctx->channelManager, ctx->numSamples);
                    break;

                case NodeType::Master:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processMasterNode(node.entityIndex, *ctx->channelManager, ctx->numSamples);
                    break;

                case NodeType::Matrix:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processMatrixNode(node.entityIndex, ctx->numSamples);
                    break;

                case NodeType::Monitor:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processMonitorNode(node.entityIndex, *ctx->channelManager, ctx->numSamples);
                    break;

                case NodeType::Output:
                    if (ctx->plan->usesExtendedBuses && ctx->busBank != nullptr)
                    {
                        ctx->busBank->routeV2ToOutputNode(node.entityIndex, *ctx->outputManager, ctx->numSamples);
                    }
                    else
                    {
                        ctx->routingEngine->routeChannelsToSingleOutput(
                            *ctx->channelManager,
                            *ctx->outputManager,
                            node.entityIndex,
                            ctx->anySolo,
                            ctx->anyPfl,
                            ctx->anyDirectMonitor,
                            ctx->numSamples);
                        if (auto* outBus = ctx->outputManager->getOutput(node.entityIndex))
                            outBus->processBlock(ctx->numSamples);
                    }
                    break;

                default:
                    break;
            }
        }
    } // namespace

    AudioEngine::AudioEngine()
    {
        prepare(DEFAULT_SAMPLE_RATE, DEFAULT_BUFFER_SIZE, 2);
        registerEngineParameters(paramStore, *this);
        syncParamStoreFromEngine(paramStore, *this);
        snapshotEngine.registerDefaultSafes(paramStore);
        presetManager = std::make_unique<PresetManager>(*this);
        startHousekeepingThread();
    }

    AudioEngine::~AudioEngine()
    {
        stopHousekeepingThread();
        audioDeviceStopped();
        dspScheduler.stopWorkers();

        presetManager.reset();
        snapshotEngine.drainAndCleanup(planReclaimer);
        ExecutionPlan* remaining = activePlan.exchange(nullptr, std::memory_order_seq_cst);
        delete remaining;
        planReclaimer.drainAll();
    }

    void AudioEngine::startHousekeepingThread()
    {
        {
            std::lock_guard<std::mutex> lock(housekeepingMutex);
            if (housekeepingThread.joinable())
                return;
            housekeepingStop = false;
        }
        housekeepingThread = std::thread([this]()
        {
            for (;;)
            {
                std::unique_lock<std::mutex> lock(housekeepingMutex);
                if (housekeepingCv.wait_for(lock, std::chrono::milliseconds(40),
                                            [this]() { return housekeepingStop; }))
                {
                    break;
                }
                lock.unlock();
                reclaimRetiredResources();
            }
        });
    }

    void AudioEngine::stopHousekeepingThread() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(housekeepingMutex);
            housekeepingStop = true;
        }
        housekeepingCv.notify_all();
        if (housekeepingThread.joinable())
            housekeepingThread.join();
    }

    void AudioEngine::prepare(double sampleRate, int maxBlockSize, int numInputs)
    {
        currentSampleRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        currentBlockSize = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        const int maxIn = std::max(16, numInputs);

        // Preallocate scratch buffers
        tempInputBuffer.setSize(maxIn, currentBlockSize, false, true, true);
        tempInputBuffer.clear();

        channelManager.prepare(currentSampleRate, currentBlockSize);
        routingEngine.prepare(currentSampleRate, currentBlockSize);
        busBank.prepare(currentSampleRate, currentBlockSize);
        autoDucker.prepare(currentSampleRate);
        outputManager.prepare(currentSampleRate, currentBlockSize);
        dspScheduler.setSampleRate(currentSampleRate);
        snapshotEngine.prepare(currentSampleRate);
        rebuildAndPublishMixerGraph();
        registerEngineParameters(paramStore, *this);
        syncParamStoreFromEngine(paramStore, *this);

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
        audioCallbackActive.store(true, std::memory_order_release);
    }

    void AudioEngine::audioDeviceStopped()
    {
        audioCallbackActive.store(false, std::memory_order_release);
        channelManager.releaseResources();
        routingEngine.releaseResources();
        busBank.releaseResources();
        outputManager.releaseResources();

        tempInputBuffer.setSize(0, 0);
    }

    void AudioEngine::processAudioChunk(const float* const* inputChannelData,
                                          int numInputChannels,
                                          float* const* outputChannelData,
                                          int numOutputChannels,
                                          int sampleOffset,
                                          int chunkSamples,
                                          bool isFirstChunk,
                                          int64_t startTicks)
    {
        if (chunkSamples <= 0)
            return;

        const uint64_t chunkStartSample = processedSamplePos.load(std::memory_order_relaxed);
        if (isFirstChunk)
            snapshotEngine.applyAtBlockStart(*this, chunkSamples, chunkStartSample, startTicks);
        else
            snapshotEngine.advanceActiveRampsForChunk(paramStore, chunkSamples);

        // ====================================================================
        // PHASE 1: Copy Device Audio Inputs (Physical Microphones & Line Inputs)
        // ====================================================================
        const int numChannelsToCopy = std::min(numInputChannels, tempInputBuffer.getNumChannels());
        const int safeChunk = std::min(chunkSamples, tempInputBuffer.getNumSamples());
        for (int ch = 0; ch < numChannelsToCopy; ++ch)
        {
            if (inputChannelData != nullptr && inputChannelData[ch] != nullptr)
                tempInputBuffer.copyFrom(ch, 0, inputChannelData[ch] + sampleOffset, safeChunk);
            else
                tempInputBuffer.clear(ch, 0, safeChunk);
        }
        for (int ch = numChannelsToCopy; ch < tempInputBuffer.getNumChannels(); ++ch)
            tempInputBuffer.clear(ch, 0, safeChunk);

        // ====================================================================
        // PHASE 2..4: Signal Graph Parallel Execution (Source -> Channel -> Duck -> Output)
        // ====================================================================
        {
            EpochReclaimer::ReaderGuard planGuard(planReclaimer);
            const ExecutionPlan* plan = activePlan.load(std::memory_order_acquire);

            updateDelayCompensation(plan);

            if (plan != nullptr && !plan->stages.empty())
            {
                bool autoDuckApplied = false;
                bool anySolo = false;
                bool anyPfl = false;
                bool anyDirectMonitor = false;

                for (const auto& stage : plan->stages)
                {
                    if (stage.plannedNodeIndices.empty())
                        continue;

                    const NodeType firstType = plan->nodes[stage.plannedNodeIndices.front()].type;
                    if (!autoDuckApplied
                        && firstType != NodeType::Source
                        && firstType != NodeType::VCA
                        && firstType != NodeType::Channel)
                    {
                        autoDucker.process(channelManager, safeChunk);
                        anySolo = channelManager.hasAnySoloChannel();
                        anyPfl = channelManager.hasAnyPflChannel();
                        anyDirectMonitor = channelManager.hasAnyDirectMonitorChannel();
                        autoDuckApplied = true;
                    }

                    GraphStageTaskContext ctx{
                        plan,
                        &stage,
                        &channelManager,
                        &routingEngine,
                        &outputManager,
                        &busBank,
                        &tempInputBuffer,
                        safeChunk,
                        anySolo,
                        anyPfl,
                        anyDirectMonitor
                    };
                    dspScheduler.dispatchStageParallel(
                        static_cast<int>(stage.plannedNodeIndices.size()),
                        safeChunk,
                        &executeGraphStageTask,
                        &ctx);
                }

                if (!autoDuckApplied)
                {
                    autoDucker.process(channelManager, safeChunk);
                    routingEngine.routeChannelsToOutputs(channelManager, outputManager, safeChunk);
                    outputManager.processOutputs(safeChunk);
                }
            }
            else
            {
                dspScheduler.processChannelsParallel(channelManager, tempInputBuffer, safeChunk);
                autoDucker.process(channelManager, safeChunk);
                routingEngine.routeChannelsToOutputs(channelManager, outputManager, safeChunk);
                outputManager.processOutputs(safeChunk);
            }
        }

        // ====================================================================
        // PHASE 5: Output Hardware Copy
        // ====================================================================
        outputManager.writeToDeviceOutputs(outputChannelData, numOutputChannels, safeChunk, sampleOffset);
        processedSamplePos.fetch_add(static_cast<uint64_t>(safeChunk), std::memory_order_release);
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
        ScopedAudioThreadFlag rtGuard;

        const int preparedCap = std::max(1, std::min(currentBlockSize, tempInputBuffer.getNumSamples()));
        const int64_t startTicks = juce::Time::getHighResolutionTicks();

        int sampleOffset = 0;
        bool isFirstChunk = true;
        while (sampleOffset < numSamples)
        {
            const int chunkSamples = std::min(preparedCap, numSamples - sampleOffset);
            processAudioChunk(inputChannelData,
                              numInputChannels,
                              outputChannelData,
                              numOutputChannels,
                              sampleOffset,
                              chunkSamples,
                              isFirstChunk,
                              startTicks);
            sampleOffset += chunkSamples;
            isFirstChunk = false;
        }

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

    ExecutionPlan* AudioEngine::swapExecutionPlanFromAudioThread(ExecutionPlan* newPlan) noexcept
    {
        if (newPlan == nullptr)
            return nullptr;
        ExecutionPlan* oldRaw = activePlan.exchange(newPlan, std::memory_order_seq_cst);
        activePlanVersion.store(newPlan->planVersion, std::memory_order_release);
        return oldRaw;
    }

    void AudioEngine::retireOldExecutionPlanNonRt(ExecutionPlan* oldPlan)
    {
        if (oldPlan == nullptr)
            return;
        planReclaimer.retireRaw(oldPlan, [](void* p)
        {
            delete static_cast<ExecutionPlan*>(p);
        });
    }

    void AudioEngine::setPluginDelayCompensationEnabled(bool enabled)
    {
        pdcEnabled.store(enabled, std::memory_order_relaxed);
        rebuildAndPublishMixerGraph();
    }

    GraphCompileResult AudioEngine::publishSignalGraph(const SignalGraph& graph)
    {
        std::lock_guard<std::mutex> lock(graphControlMutex);
        const uint64_t nextVer = nextPlanVersion.fetch_add(1, std::memory_order_relaxed);
        auto res = GraphCompiler::compile(graph, pdcEnabled.load(std::memory_order_relaxed), nextVer);
        if (!res.success || res.plan == nullptr)
            return res;

        ExecutionPlan* newRaw = res.plan.release();
        ExecutionPlan* oldRaw = activePlan.exchange(newRaw, std::memory_order_seq_cst);
        activePlanVersion.store(nextVer, std::memory_order_release);

        if (oldRaw != nullptr)
        {
            planReclaimer.retireRaw(oldRaw, [](void* p)
            {
                delete static_cast<ExecutionPlan*>(p);
            });
        }

        // Caller takes ownership of returned plan status via getActivePlanVersion()/withActiveExecutionPlan().
        res.plan.reset();
        return res;
    }

    bool AudioEngine::rebuildAndPublishMixerGraph()
    {
        const int numCh = channelManager.getNumChannels();
        const int numOut = outputManager.getNumOutputs();
        std::vector<int> latencies(static_cast<size_t>(numCh), 0);
        for (int i = 0; i < numCh; ++i)
            if (const auto* ch = channelManager.getChannel(i))
                latencies[static_cast<size_t>(i)] = ch->getPluginRack().getProcessingLatencySamples();

        if (v2GraphActive.load(std::memory_order_relaxed))
        {
            V2ConsoleGraphConfig cfg;
            cfg.numChannels = numCh;
            cfg.numGroups = busBank.getNumGroups();
            cfg.numAux = busBank.getNumAux();
            cfg.numVcas = busBank.getNumVcas();
            cfg.numMasters = busBank.getNumMasters();
            cfg.numMatrices = busBank.getNumMatrices();
            cfg.numMonitors = busBank.getNumMonitors();
            cfg.numOutputs = numOut;
            cfg.channelLatencies = std::move(latencies);
            return publishSignalGraph(GraphCompiler::buildV2ConsoleGraph(cfg)).success;
        }

        const auto graph = GraphCompiler::buildMixerGraph(numCh, numOut, latencies);
        return publishSignalGraph(graph).success;
    }

    void AudioEngine::initializeV2Defaults()
    {
        channelManager.initializeDefaultChannels(DEFAULT_CHANNELS_V2);
        outputManager.initializeDefaultOutputs(DEFAULT_OUTPUTS_V2);
        busBank.initializeSizes(DEFAULT_GROUPS_V2,
                                DEFAULT_AUX_V2,
                                DEFAULT_VCAS_V2,
                                DEFAULT_MASTERS_V2,
                                DEFAULT_MATRICES_V2,
                                DEFAULT_MONITORS_V2);
        v2GraphActive.store(true, std::memory_order_relaxed);
        prepare(currentSampleRate, currentBlockSize, 2);
    }

    void AudioEngine::updateDelayCompensation(const ExecutionPlan* plan) noexcept
    {
        const int numCh = channelManager.getNumChannels();
        const bool enabled = pdcEnabled.load(std::memory_order_relaxed);

        int maxLatency = 0;
        bool matchesPlan = (plan != nullptr) && (plan->pdcEnabled == enabled)
                        && (static_cast<int>(plan->channelPdcDelaySamples.size()) >= numCh)
                        && (static_cast<int>(plan->channelIntrinsicLatencySamples.size()) >= numCh);

        for (int i = 0; i < numCh; ++i)
        {
            if (const auto* ch = channelManager.getChannel(i))
            {
                const int own = ch->getPluginRack().getProcessingLatencySamples();
                if (enabled)
                    maxLatency = std::max(maxLatency, own);

                // If runtime plugin latency changed without an explicit graph recompile,
                // keep compensation exact without waiting for a non-RT recompile.
                if (matchesPlan && plan->channelIntrinsicLatencySamples[static_cast<size_t>(i)] != own)
                    matchesPlan = false;
            }
        }
        maxLatency = enabled ? std::min(maxLatency, CompensationDelay::kMaxDelaySamples) : 0;

        for (int i = 0; i < numCh; ++i)
        {
            if (auto* ch = channelManager.getChannel(i))
            {
                if (matchesPlan)
                {
                    ch->setCompensationDelaySamples(plan->channelPdcDelaySamples[static_cast<size_t>(i)]);
                }
                else
                {
                    const int own = ch->getPluginRack().getProcessingLatencySamples();
                    ch->setCompensationDelaySamples(enabled ? std::max(0, maxLatency - own) : 0);
                }
            }
        }

        pdcLatencySamples.store(enabled && matchesPlan ? plan->maxPathLatencySamples : maxLatency,
                                std::memory_order_relaxed);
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
        const bool firstPoll = !hasPolledRebindOnce.exchange(true, std::memory_order_relaxed);
        if (!firstPoll && (now - prev) < minIntervalMs)
            return 0;
        lastRebindPollMs.store(now, std::memory_order_relaxed);
        return pollAppCaptureRebind();
    }
} // namespace dsd
