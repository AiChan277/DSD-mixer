#include "Audio/AudioEngine.h"
#include "Audio/MultiDeviceManager.h"
#include "Params/EngineParamRegistry.h"
#include "Session/PresetManager.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <limits>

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
            bool sipEnabled{false};
            bool alarmBeepActive{false};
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
                        ctx->busBank->processMonitorNode(node.entityIndex,
                                                         *ctx->channelManager,
                                                         ctx->tempInputBuffer,
                                                         ctx->sipEnabled,
                                                         ctx->numSamples,
                                                         ctx->alarmBeepActive);
                    break;

                case NodeType::MixMinus:
                    if (ctx->busBank != nullptr)
                        ctx->busBank->processMixMinusNode(node.entityIndex,
                                                          *ctx->channelManager,
                                                          ctx->routingEngine,
                                                          ctx->plan->usesExtendedBuses,
                                                          ctx->numSamples);
                    break;

                case NodeType::Output:
                    if (ctx->plan->usesExtendedBuses && ctx->busBank != nullptr)
                    {
                        ctx->busBank->routeV2ToOutputNode(node.entityIndex,
                                                          *ctx->channelManager,
                                                          *ctx->outputManager,
                                                          ctx->numSamples);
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
                            ctx->numSamples,
                            ctx->sipEnabled);
                        if (ctx->busBank != nullptr)
                        {
                            ctx->busBank->accumulateMixMinusToOutput(node.entityIndex, *ctx->outputManager, ctx->numSamples);
                            ctx->busBank->applyBroadcastExtrasToOutput(node.entityIndex,
                                                                       *ctx->outputManager,
                                                                       *ctx->channelManager,
                                                                       ctx->numSamples);
                        }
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
        recorder.prepare(currentSampleRate, currentBlockSize);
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
        primaryDeviceInputLatencySamples.store(std::max(0, device->getInputLatencyInSamples()), std::memory_order_relaxed);
        primaryDeviceOutputLatencySamples.store(std::max(0, device->getOutputLatencyInSamples()), std::memory_order_relaxed);
        audioCallbackActive.store(true, std::memory_order_release);
    }

    void AudioEngine::audioDeviceStopped()
    {
        audioCallbackActive.store(false, std::memory_order_release);
        primaryDeviceInputLatencySamples.store(0, std::memory_order_relaxed);
        primaryDeviceOutputLatencySamples.store(0, std::memory_order_relaxed);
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
                const bool sipEnabled = isEffectiveSipEnabled();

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
                        busBank.processOscillatorBlock(channelManager, safeChunk);
                        if (!plan->usesExtendedBuses)
                            busBank.processAllActiveMixMinusNodes(channelManager, &routingEngine, false, safeChunk);
                        autoDuckApplied = true;
                    }

                    const bool alarmBeepActive = alarmMonitor.isMonitorBeepEnabled() && alarmMonitor.hasAnyAlarm();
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
                        anyDirectMonitor,
                        sipEnabled,
                        alarmBeepActive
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
                    busBank.processOscillatorBlock(channelManager, safeChunk);
                    routingEngine.routeChannelsToOutputs(channelManager, outputManager, safeChunk, sipEnabled);
                    outputManager.processOutputs(safeChunk);
                }
            }
            else
            {
                dspScheduler.processChannelsParallel(channelManager, tempInputBuffer, safeChunk);
                autoDucker.process(channelManager, safeChunk);
                busBank.processOscillatorBlock(channelManager, safeChunk);
                routingEngine.routeChannelsToOutputs(channelManager, outputManager, safeChunk, isEffectiveSipEnabled());
                outputManager.processOutputs(safeChunk);
            }
        }

        // ====================================================================
        // PHASE 5: Output Hardware Copy & Lock-Free Multitrack Capture (BCAST 9)
        // ====================================================================
        recorder.captureBlockRT(channelManager, busBank, outputManager, safeChunk);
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

        evaluateAudioAlarmsRT(numSamples);
    }

    void AudioEngine::evaluateAudioAlarmsRT(int numSamples) noexcept
    {
        AlarmRtBlockInput in;
        in.sampleRate = currentSampleRate;
        in.numSamples = numSamples;
        in.liveState = isLiveState();
        in.totalXrunCount = perfStats.deadlineMissCount.load(std::memory_order_relaxed)
                          + perfStats.xrunCount.load(std::memory_order_relaxed);
        alarmMonitor.setDiskSlowActive(recorder.isDiskSlowAlarm());

        const int numCh = channelManager.getNumChannels();
        for (int c = 0; c < numCh; ++c)
        {
            if (const auto* ch = channelManager.getChannel(c); ch != nullptr && ch->hasAnyStageClipped())
            {
                in.anyChannelClipped = true;
                break;
            }
        }

        const int checkN = std::max(1, std::min(numSamples, currentBlockSize));
        float streamPeak = 0.0f;
        if (v2GraphActive.load(std::memory_order_relaxed))
        {
            if (const auto* mtx0 = busBank.getMatrix(0))
            {
                const int nAvail = std::min(checkN, mtx0->getBuffer().getNumSamples());
                if (nAvail > 0 && mtx0->getBuffer().getNumChannels() >= 2)
                {
                    streamPeak = std::max(mtx0->getBuffer().getMagnitude(0, 0, nAvail),
                                          mtx0->getBuffer().getMagnitude(1, 0, nAvail));
                }
            }
        }
        else if (const auto* out0 = outputManager.getOutput(0))
        {
            const int nAvail = std::min(checkN, out0->getBuffer().getNumSamples());
            if (nAvail > 0 && out0->getBuffer().getNumChannels() >= 2)
            {
                streamPeak = std::max(out0->getBuffer().getMagnitude(0, 0, nAvail),
                                      out0->getBuffer().getMagnitude(1, 0, nAvail));
            }
        }
        in.streamPeakLinear = streamPeak;

        auto pushLoudBus = [&](const LoudnessMeter& lm, float targetLufs, bool active)
        {
            in.maxBusTruePeakDb = std::max(in.maxBusTruePeakDb, lm.getBlockTruePeakDb());
            if (in.numLoudnessBuses < AlarmRtBlockInput::kMaxLoudnessBuses)
            {
                auto& dst = in.loudnessBuses[static_cast<size_t>(in.numLoudnessBuses++)];
                dst.shortTermLufs = lm.getShortTermLufs();
                dst.targetLufs = targetLufs;
                dst.active = active;
            }
        };

        if (v2GraphActive.load(std::memory_order_relaxed))
        {
            if (const auto* mst = busBank.getMaster(0))
                pushLoudBus(mst->getLoudnessMeter(), mst->getLoudnessTargetLufs(), true);
            for (int m = 0; m < busBank.getNumMatrices(); ++m)
            {
                if (const auto* mtx = busBank.getMatrix(m))
                    pushLoudBus(mtx->getLoudnessMeter(), mtx->getLoudnessTargetLufs(), m == 0 || busBank.getMatrixOutputIndex(m) >= 0);
            }
        }
        for (int o = 0; o < outputManager.getNumOutputs(); ++o)
        {
            if (const auto* ob = outputManager.getOutput(o))
                pushLoudBus(ob->getLoudnessMeter(), ob->getLoudnessTargetLufs(), !ob->getMonitor());
        }

        alarmMonitor.evaluateAudioBlockRT(in);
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

    void AudioEngine::setPrimaryDeviceLatencies(int inputLatencySamples, int outputLatencySamples) noexcept
    {
        primaryDeviceInputLatencySamples.store(std::max(0, inputLatencySamples), std::memory_order_relaxed);
        primaryDeviceOutputLatencySamples.store(std::max(0, outputLatencySamples), std::memory_order_relaxed);
    }

    PathLatencyBreakdown AudioEngine::getPathLatencyBreakdown(int channelIndex, int outputIndex) const
    {
        PathLatencyBreakdown bd;
        bd.channelIndex = channelIndex;
        bd.outputIndex = outputIndex;
        const double sr = (currentSampleRate > 0.0) ? currentSampleRate : DEFAULT_SAMPLE_RATE;
        const int bs = (currentBlockSize > 0) ? currentBlockSize : DEFAULT_BUFFER_SIZE;
        bd.sampleRate = sr;
        bd.blockSamples = bs;

        const int primaryInLat = std::max(0, primaryDeviceInputLatencySamples.load(std::memory_order_relaxed));
        const int primaryOutLat = std::max(0, primaryDeviceOutputLatencySamples.load(std::memory_order_relaxed));

        bool usesExtended = false;
        withActiveExecutionPlan([&](const ExecutionPlan* plan)
        {
            usesExtended = (plan != nullptr && plan->usesExtendedBuses);
        });

        const auto* ch = channelManager.getChannel(channelIndex);
        if (ch != nullptr)
        {
            bd.pluginLatencySamples = std::max(0, ch->getPluginRack().getProcessingLatencySamples());
            bd.pdcLatencySamples = pdcEnabled.load(std::memory_order_relaxed)
                ? std::max(0, ch->getCompensationDelaySamples())
                : 0;
            bd.userDelaySamples = std::max(0, ch->getDelaySamples());

            ch->withInputSource([&](const AudioInputSource* src)
            {
                if (src == nullptr)
                    return;

                if (const auto* wac = dynamic_cast<const WindowAudioCapture*>(src))
                {
                    bd.hasAppCapture = true;
                    const auto diag = wac->getDiagnostics();
                    const double hwMs = (diag.hardwarePacketAgeMs > 0.1) ? diag.hardwarePacketAgeMs : diag.wasapiPeriodMs;
                    bd.deviceInputLatencySamples = std::max(0, static_cast<int>(std::llround(hwMs * sr * 0.001)));
                    const int ringFrames = (diag.ringBufferOccupancy > 0) ? diag.ringBufferOccupancy : diag.targetOccupancy;
                    bd.captureFifoSamples = std::max(0, ringFrames);
                }
                else if (const auto* wdi = dynamic_cast<const WindowsDeviceInputSource*>(src))
                {
                    bd.hasSecondaryInputBridge = true;
                    const double devRate = std::max(1000.0, wdi->getBridgeDeviceSampleRate());
                    const int devLatSamples = std::max(0, wdi->getDeviceLatencySamples());
                    bd.deviceInputLatencySamples = std::max(0, static_cast<int>(std::llround(static_cast<double>(devLatSamples) * sr / devRate)));

                    double fillMs = wdi->getFifo().getLatencyMs();
                    if (fillMs <= 0.0)
                    {
                        const double targetMinusPush = std::max(0.0, wdi->getFifo().getTargetFillFrames()
                                                                    - static_cast<double>(wdi->getDeviceBufferSizeSamples()));
                        fillMs = targetMinusPush * 1000.0 / devRate;
                    }
                    bd.captureFifoSamples = std::max(0, static_cast<int>(std::llround(fillMs * sr * 0.001)));
                }
                else if (dynamic_cast<const HardwareInputSource*>(src) != nullptr)
                {
                    bd.deviceInputLatencySamples = primaryInLat;
                }
            });
        }

        const auto* outBus = outputManager.getOutput(outputIndex);
        if (outBus != nullptr)
        {
            bd.limiterLookAheadSamples = std::max(0, outBus->getLimiter().getLatencySamples());
            outBus->withOutputSink([&](const OutputSink* sink)
            {
                if (const auto* wdo = dynamic_cast<const WindowsDeviceOutputSink*>(sink))
                {
                    bd.hasSecondaryOutputBridge = true;
                    const double devRate = std::max(1000.0, wdo->getBridgeDeviceSampleRate());
                    double fillMs = wdo->getFifo().getLatencyMs();
                    if (fillMs <= 0.0)
                    {
                        const double targetMinusPush = std::max(0.0, wdo->getFifo().getTargetFillFrames()
                                                                    - static_cast<double>(wdo->getDeviceBufferSizeSamples()));
                        fillMs = targetMinusPush * 1000.0 / devRate;
                    }
                    bd.outputFifoSamples = std::max(0, static_cast<int>(std::llround(fillMs * sr * 0.001)));

                    const int devOutSamples = std::max(0, wdo->getDeviceLatencySamples());
                    bd.deviceOutputLatencySamples = std::max(0, static_cast<int>(std::llround(static_cast<double>(devOutSamples) * sr / devRate)));
                }
                else if (outBus->getDeviceChannelOffset() >= 0)
                {
                    bd.deviceOutputLatencySamples = primaryOutLat;
                }
            });
        }

        bool routed = false;
        int extraBusPluginSamples = 0;
        int extraBusLimiterSamples = 0;

        if (!usesExtended)
        {
            routed = routingEngine.isRouteEnabled(channelIndex, outputIndex);
        }
        else if (ch != nullptr && outBus != nullptr)
        {
            auto busPluginLat = [](const MixBusNode* bus) -> int
            {
                return (bus != nullptr) ? std::max(0, bus->getPluginRack().getProcessingLatencySamples()) : 0;
            };
            auto busLimiterLat = [](const MixBusNode* bus) -> int
            {
                return (bus != nullptr) ? std::max(0, bus->getLimiter().getLatencySamples()) : 0;
            };

            const auto* masterBus = busBank.getMaster(0);
            const bool chToMaster = busBank.isChannelToMaster(channelIndex);
            const int numMtx = busBank.getNumMatrices();
            const int numGrp = busBank.getNumGroups();
            const int numAux = busBank.getNumAux();

            for (int m = 0; m < numMtx; ++m)
            {
                if (busBank.getMatrixOutputIndex(m) != outputIndex)
                    continue;

                const auto* mtxBus = busBank.getMatrix(m);
                const auto* mSend = busBank.getMasterMatrixSend(m);
                if (chToMaster && mSend != nullptr && mSend->enabled.load(std::memory_order_relaxed))
                {
                    routed = true;
                    extraBusPluginSamples = std::max(extraBusPluginSamples, busPluginLat(masterBus) + busPluginLat(mtxBus));
                    extraBusLimiterSamples = std::max(extraBusLimiterSamples, busLimiterLat(masterBus) + busLimiterLat(mtxBus));
                }

                for (int g = 0; g < numGrp; ++g)
                {
                    if (!busBank.isChannelInGroup(channelIndex, g))
                        continue;
                    const auto* grpBus = busBank.getGroup(g);
                    if (busBank.isGroupToMaster(g) && mSend != nullptr && mSend->enabled.load(std::memory_order_relaxed))
                    {
                        routed = true;
                        extraBusPluginSamples = std::max(extraBusPluginSamples, busPluginLat(grpBus) + busPluginLat(masterBus) + busPluginLat(mtxBus));
                        extraBusLimiterSamples = std::max(extraBusLimiterSamples, busLimiterLat(grpBus) + busLimiterLat(masterBus) + busLimiterLat(mtxBus));
                    }
                    if (const auto* gMtx = busBank.getGroupMatrixSend(g, m); gMtx != nullptr && gMtx->enabled.load(std::memory_order_relaxed))
                    {
                        routed = true;
                        extraBusPluginSamples = std::max(extraBusPluginSamples, busPluginLat(grpBus) + busPluginLat(mtxBus));
                        extraBusLimiterSamples = std::max(extraBusLimiterSamples, busLimiterLat(grpBus) + busLimiterLat(mtxBus));
                    }
                }

                for (int a = 0; a < numAux; ++a)
                {
                    const auto* chAux = busBank.getChannelAuxSend(channelIndex, a);
                    const auto* aMtx = busBank.getAuxMatrixSend(a, m);
                    if (chAux != nullptr && chAux->enabled.load(std::memory_order_relaxed)
                        && aMtx != nullptr && aMtx->enabled.load(std::memory_order_relaxed))
                    {
                        const auto* auxBus = busBank.getAux(a);
                        routed = true;
                        extraBusPluginSamples = std::max(extraBusPluginSamples, busPluginLat(auxBus) + busPluginLat(mtxBus));
                        extraBusLimiterSamples = std::max(extraBusLimiterSamples, busLimiterLat(auxBus) + busLimiterLat(mtxBus));
                    }
                }
            }

            if (routingEngine.isRouteEnabled(channelIndex, outputIndex))
                routed = true;
        }

        bd.pluginLatencySamples += extraBusPluginSamples;
        bd.limiterLookAheadSamples += extraBusLimiterSamples;
        bd.isRouted = routed;
        return bd;
    }

    ConsoleLatencySummary AudioEngine::getConsoleLatencySummary() const
    {
        ConsoleLatencySummary summary;
        const int numCh = channelManager.getNumChannels();
        const int numOut = outputManager.getNumOutputs();
        if (numCh <= 0 || numOut <= 0)
        {
            summary.headlinePath = getPathLatencyBreakdown(0, 0);
            return summary;
        }

        bool foundRoute = false;
        int minTotal = std::numeric_limits<int>::max();
        int maxTotal = 0;
        size_t headlineIdx = 0;

        for (int c = 0; c < numCh; ++c)
        {
            for (int o = 0; o < numOut; ++o)
            {
                auto bd = getPathLatencyBreakdown(c, o);
                if (!bd.isRouted)
                    continue;

                const int tot = bd.totalSamples();
                if (!foundRoute || tot > maxTotal)
                {
                    maxTotal = tot;
                    headlineIdx = summary.paths.size();
                }
                minTotal = std::min(minTotal, tot);
                foundRoute = true;
                summary.paths.push_back(std::move(bd));
            }
        }

        if (foundRoute)
        {
            summary.hasActiveRoutes = true;
            summary.headlinePath = summary.paths[headlineIdx];
            summary.minTotalSamples = minTotal;
            summary.maxTotalSamples = maxTotal;
            return summary;
        }

        // No explicit routes active yet: inspect default output (OUT 1) across channels with non-null sources,
        // or fallback to CH 1 -> OUT 1 so limiter / PDC / device buffer changes are always reflected.
        int fallbackMax = -1;
        for (int c = 0; c < numCh; ++c)
        {
            const auto* ch = channelManager.getChannel(c);
            if (ch == nullptr)
                continue;
            bool hasRealSource = false;
            ch->withInputSource([&](const AudioInputSource* src)
            {
                hasRealSource = (src != nullptr && dynamic_cast<const NullInputSource*>(src) == nullptr);
            });
            if (!hasRealSource && c > 0)
                continue;

            auto bd = getPathLatencyBreakdown(c, 0);
            const int tot = bd.totalSamples();
            if (fallbackMax < 0 || tot > fallbackMax)
            {
                fallbackMax = tot;
                summary.headlinePath = bd;
            }
            if (hasRealSource)
                summary.paths.push_back(std::move(bd));
        }

        if (fallbackMax < 0)
            summary.headlinePath = getPathLatencyBreakdown(0, 0);
        if (summary.paths.empty())
            summary.paths.push_back(summary.headlinePath);

        summary.minTotalSamples = summary.headlinePath.totalSamples();
        summary.maxTotalSamples = summary.headlinePath.totalSamples();
        for (const auto& p : summary.paths)
        {
            summary.minTotalSamples = std::min(summary.minTotalSamples, p.totalSamples());
            summary.maxTotalSamples = std::max(summary.maxTotalSamples, p.totalSamples());
        }
        return summary;
    }

    double AudioEngine::getEstimatedOutputLatencyMs() const noexcept
    {
        return getConsoleLatencySummary().headlinePath.totalMs();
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

    void AudioEngine::pollAssignedDeviceHealth()
    {
        bool anyLost = false;
        const int numCh = channelManager.getNumChannels();
        for (int c = 0; c < numCh && !anyLost; ++c)
        {
            if (const auto* ch = channelManager.getChannel(c))
            {
                ch->withInputSource([&](const AudioInputSource* src)
                {
                    if (const auto* bridge = dynamic_cast<const DeviceBridgeBase*>(src))
                    {
                        if (!bridge->isStreaming())
                            anyLost = true;
                    }
                });
            }
        }

        const int numOut = outputManager.getNumOutputs();
        for (int o = 0; o < numOut && !anyLost; ++o)
        {
            if (const auto* ob = outputManager.getOutput(o))
            {
                ob->withOutputSink([&](const OutputSink* sink)
                {
                    if (const auto* bridge = dynamic_cast<const DeviceBridgeBase*>(sink))
                    {
                        if (!bridge->isStreaming())
                            anyLost = true;
                    }
                });
            }
        }
        alarmMonitor.setHardwareDeviceLostActive(anyLost);
    }

    namespace
    {
        bool applyUndoOrRedoStep(UndoManager& mgr, AudioEngine& engine, const UndoStep& step, bool isUndo)
        {
            UndoManager::ScopedSuppress suppress(mgr);
            auto& store = engine.getParamStore();

            if (!step.paramDeltas.empty())
            {
                PresetDefinition def;
                def.id = isUndo ? "history.undo" : "history.redo";
                def.name = step.label;
                def.fadeMs = 3.0;
                def.ignoreRecallSafe = true;
                def.scope.includeMix = true;
                def.scope.includeProcessing = true;
                def.scope.includeRouting = true;
                def.scope.includeSystem = true;

                for (const auto& d : step.paramDeltas)
                {
                    SnapshotEntrySpec entry;
                    entry.paramIndex = d.paramIndex;
                    entry.targetValue = isUndo ? d.oldValue : d.newValue;
                    entry.rampMs = -1.0f;
                    def.entries.push_back(entry);
                }

                auto compiled = engine.getSnapshotEngine().compile(def, store);
                if (compiled == nullptr)
                    return false;

                const int64_t tStart = juce::Time::getHighResolutionTicks();
                if (!engine.getSnapshotEngine().enqueueSnapshot(
                        std::move(compiled), 0, 0, ParamWriteSource::UI, nullptr))
                    return false;

                if (!engine.isAudioCallbackActive())
                {
                    engine.getSnapshotEngine().applyAtBlockStart(
                        engine, DEFAULT_BUFFER_SIZE, engine.getProcessedSampleCount(), tStart);
                    engine.getSnapshotEngine().drainEventsNonRt();
                }
            }

            for (const auto& sd : step.stringDeltas)
            {
                store.setStringById(sd.paramId, isUndo ? sd.oldValue : sd.newValue, ParamWriteSource::UI);
            }

            if (step.hasPresetMetadata)
            {
                engine.getPresetManager().restoreActiveMetadataForUndo(
                    isUndo ? step.oldPresetId : step.newPresetId,
                    isUndo ? step.oldPresetName : step.newPresetName,
                    isUndo ? step.oldModified : step.newModified);
            }
            return true;
        }
    } // namespace

    bool UndoManager::undo(AudioEngine& engine, std::string& outLabel)
    {
        UndoStep step;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (undoStack.empty())
                return false;
            step = std::move(undoStack.back());
            undoStack.pop_back();
        }

        if (!applyUndoOrRedoStep(*this, engine, step, true))
        {
            std::lock_guard<std::mutex> lock(mutex);
            undoStack.push_back(std::move(step));
            return false;
        }

        outLabel = step.label;
        {
            std::lock_guard<std::mutex> lock(mutex);
            redoStack.push_back(std::move(step));
            stateEpoch.fetch_add(1, std::memory_order_release);
        }
        return true;
    }

    bool UndoManager::redo(AudioEngine& engine, std::string& outLabel)
    {
        UndoStep step;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (redoStack.empty())
                return false;
            step = std::move(redoStack.back());
            redoStack.pop_back();
        }

        if (!applyUndoOrRedoStep(*this, engine, step, false))
        {
            std::lock_guard<std::mutex> lock(mutex);
            redoStack.push_back(std::move(step));
            return false;
        }

        outLabel = step.label;
        {
            std::lock_guard<std::mutex> lock(mutex);
            undoStack.push_back(std::move(step));
            stateEpoch.fetch_add(1, std::memory_order_release);
        }
        return true;
    }
} // namespace dsd
