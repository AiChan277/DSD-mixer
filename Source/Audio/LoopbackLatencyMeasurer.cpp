#include "Audio/LoopbackLatencyMeasurer.h"
#include "Audio/AudioDeviceManager.h"
#include "Audio/MultiDeviceManager.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <thread>

namespace dsd
{
    namespace
    {
        constexpr int kPrbsLength = 127;

        std::unique_ptr<juce::AudioIODeviceType> createTypeForMode(WasapiBackendMode mode)
        {
            const auto typeName = wasapiBackendModeToJuceTypeName(mode);
            std::unique_ptr<juce::AudioIODeviceType> created(
                juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(
                    mode == WasapiBackendMode::Exclusive ? juce::WASAPIDeviceMode::exclusive
                  : mode == WasapiBackendMode::LowLatency ? juce::WASAPIDeviceMode::sharedLowLatency
                                                          : juce::WASAPIDeviceMode::shared));
            if (created != nullptr)
                created->scanForDevices();
            (void)typeName;
            return created;
        }

        juce::String backendDisplayName(WasapiBackendMode mode)
        {
            switch (mode)
            {
                case WasapiBackendMode::Shared:     return "WASAPI Shared";
                case WasapiBackendMode::LowLatency: return "WASAPI Low Latency (IAudioClient3)";
                case WasapiBackendMode::Exclusive:  return "WASAPI Exclusive";
                default:                            return "WASAPI Shared";
            }
        }

        // RT-safe single full-duplex callback harness feeding precomputed PRBS into AudioEngine/output
        // while capturing device input samples into a preallocated buffer.
        class DuplexLoopbackCallback final : public juce::AudioIODeviceCallback
        {
        public:
            DuplexLoopbackCallback(AudioEngine& eng,
                                   std::vector<float> probeSamples,
                                   int warmupSamplesIn,
                                   int recordTotalSamplesIn)
                : engine(eng),
                  probe(std::move(probeSamples)),
                  warmupSamples(std::max(0, warmupSamplesIn)),
                  captured(static_cast<size_t>(std::max(1, recordTotalSamplesIn)), 0.0f)
            {
            }

            void audioDeviceAboutToStart(juce::AudioIODevice* device) override
            {
                if (device == nullptr)
                    return;

                const double sr = device->getCurrentSampleRate() > 0.0 ? device->getCurrentSampleRate() : DEFAULT_SAMPLE_RATE;
                const int bs = std::max(1, device->getCurrentBufferSizeSamples());
                scratchZeroIn.setSize(2, bs, false, true, true);
                scratchOut.setSize(2, bs, false, true, true);
                engine.audioDeviceAboutToStart(device);
                deviceInputLat.store(std::max(0, device->getInputLatencyInSamples()), std::memory_order_relaxed);
                deviceOutputLat.store(std::max(0, device->getOutputLatencyInSamples()), std::memory_order_relaxed);
                actualSampleRate.store(sr, std::memory_order_relaxed);
                actualBlockSize.store(bs, std::memory_order_relaxed);
                probeEmitStartSample = -1;
                streamPos = 0;
                recPos = 0;
                started.store(true, std::memory_order_release);
            }

            void audioDeviceStopped() override
            {
                engine.audioDeviceStopped();
                finished.store(true, std::memory_order_release);
            }

            void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                                  int numInputChannels,
                                                  float* const* outputChannelData,
                                                  int numOutputChannels,
                                                  int numSamples,
                                                  const juce::AudioIODeviceCallbackContext& context) override
            {
                const int cap = static_cast<int>(captured.size());
                const int probeLen = static_cast<int>(probe.size());

                if (scratchZeroIn.getNumSamples() >= numSamples)
                    scratchZeroIn.clear(0, numSamples);
                if (scratchOut.getNumSamples() >= numSamples)
                {
                    scratchOut.clear(0, numSamples);
                    engine.audioDeviceIOCallbackWithContext(
                        scratchZeroIn.getArrayOfReadPointers(), 2,
                        scratchOut.getArrayOfWritePointers(), 2,
                        numSamples, context);
                }

                // Wait for a callback where streamPos >= warmupSamples before launching the PRBS burst,
                // guaranteeing settled WASAPI reservoir alignment across 64/128/256 sizes.
                if (probeEmitStartSample < 0 && streamPos >= warmupSamples)
                    probeEmitStartSample = streamPos;

                for (int i = 0; i < numSamples; ++i)
                {
                    float tx = 0.0f;
                    if (probeEmitStartSample >= 0)
                    {
                        const int offset = (streamPos + i) - probeEmitStartSample;
                        if (offset >= 0 && offset < probeLen)
                            tx = probe[static_cast<size_t>(offset)];
                    }

                    for (int ch = 0; ch < numOutputChannels; ++ch)
                    {
                        if (outputChannelData[ch] != nullptr)
                            outputChannelData[ch][i] = tx;
                    }

                    if (probeEmitStartSample >= 0 && recPos < cap)
                    {
                        float rx = 0.0f;
                        if (numInputChannels > 0 && inputChannelData != nullptr && inputChannelData[0] != nullptr)
                            rx = inputChannelData[0][i];
                        captured[static_cast<size_t>(recPos++)] = std::isfinite(rx) ? rx : 0.0f;
                    }
                }

                streamPos += numSamples;
                if (probeEmitStartSample >= 0 && recPos >= cap)
                    finished.store(true, std::memory_order_release);
            }

            bool isFinished() const noexcept { return finished.load(std::memory_order_acquire); }
            bool hasStarted() const noexcept { return started.load(std::memory_order_acquire); }
            const std::vector<float>& getCaptured() const noexcept { return captured; }
            double getActualSampleRate() const noexcept { return actualSampleRate.load(std::memory_order_relaxed); }
            int getActualBlockSize() const noexcept { return actualBlockSize.load(std::memory_order_relaxed); }
            int getDeviceInputLatency() const noexcept { return deviceInputLat.load(std::memory_order_relaxed); }
            int getDeviceOutputLatency() const noexcept { return deviceOutputLat.load(std::memory_order_relaxed); }

        private:
            AudioEngine& engine;
            std::vector<float> probe;
            int warmupSamples{0};
            std::vector<float> captured;
            juce::AudioBuffer<float> scratchZeroIn{2, 256};
            juce::AudioBuffer<float> scratchOut{2, 256};
            int probeEmitStartSample{-1};
            int streamPos{0};
            int recPos{0};
            std::atomic<bool> started{false};
            std::atomic<bool> finished{false};
            std::atomic<double> actualSampleRate{DEFAULT_SAMPLE_RATE};
            std::atomic<int> actualBlockSize{0};
            std::atomic<int> deviceInputLat{0};
            std::atomic<int> deviceOutputLat{0};
        };

        LoopbackMeasurementEntry tryDuplexMeasurement(WasapiBackendMode mode,
                                                      const LoopbackDevicePair& pair,
                                                      int requestedBlockSize,
                                                      double targetSampleRate)
        {
            LoopbackMeasurementEntry entry;
            entry.backendName = backendDisplayName(mode);
            entry.backendMode = mode;
            entry.transportMode = "duplex";
            entry.renderDevice = pair.renderDevice;
            entry.captureDevice = pair.captureDevice;
            entry.requestedBlockSize = requestedBlockSize;

            auto devType = createTypeForMode(mode);
            if (devType == nullptr)
            {
                entry.notes = "WASAPI device type unavailable";
                return entry;
            }

            std::unique_ptr<juce::AudioIODevice> device(devType->createDevice(pair.renderDevice, pair.captureDevice));
            if (device == nullptr)
            {
                entry.notes = "Failed to instantiate duplex AudioIODevice";
                return entry;
            }

            const auto rates = device->getAvailableSampleRates();
            double openRate = rates.contains(targetSampleRate) ? targetSampleRate
                                                               : (!rates.isEmpty() ? rates.getFirst() : targetSampleRate);
            const auto sizes = device->getAvailableBufferSizes();
            int openBuf = requestedBlockSize;
            if (!sizes.isEmpty() && !sizes.contains(requestedBlockSize))
                openBuf = AudioDeviceManager::selectPreferredDefaultBufferSize(sizes, requestedBlockSize);

            juce::BigInteger inChans, outChans;
            inChans.setRange(0, 2, true);
            outChans.setRange(0, 2, true);

            const juce::String openErr = device->open(inChans, outChans, openRate, openBuf);
            if (openErr.isNotEmpty())
            {
                entry.notes = "Duplex open failed: " + openErr;
                return entry;
            }

            AudioEngine engine;
            engine.getChannelManager().getChannel(0)->setInputSource(std::make_unique<HardwareInputSource>(0, 1));
            engine.getOutputManager().getOutput(0)->setDeviceChannelOffset(0);
            engine.getRoutingEngine().setRouteEnabled(0, 0, true);

            const auto probe = LoopbackLatencyMeasurer::generatePrbsProbe();
            const int srInt = static_cast<int>(std::llround(device->getCurrentSampleRate() > 0.0
                                                             ? device->getCurrentSampleRate()
                                                             : targetSampleRate));
            const int warmupSamples = std::max(srInt / 2, requestedBlockSize * 16);
            const int recordSamples = srInt / 2; // capture up to 500 ms after probe launch

            // Repeat up to 3 bursts to bypass initial WASAPI startup transient/glitch
            double bestConf = -1.0;
            double bestLag = 0.0;
            float bestPeak = 0.0f;
            bool anyOk = false;
            PathLatencyBreakdown bd;

            for (int trial = 0; trial < 3; ++trial)
            {
                DuplexLoopbackCallback cb(engine, probe, warmupSamples, recordSamples);
                device->start(&cb);

                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
                while (!cb.isFinished() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));

                bd = engine.getPathLatencyBreakdown(0, 0);
                entry.sampleRate = cb.getActualSampleRate();
                entry.actualOutputBlockSize = cb.getActualBlockSize();
                entry.actualInputBlockSize = cb.getActualBlockSize();
                device->stop();

                double exactLag = 0.0;
                double conf = 0.0;
                float peak = 0.0f;
                const bool ok = LoopbackLatencyMeasurer::findCorrelationLag(probe, cb.getCaptured(), exactLag, conf, peak);
                if (ok && (!anyOk || conf > bestConf || (conf > 0.90 && exactLag < bestLag)))
                {
                    anyOk = true;
                    bestConf = conf;
                    bestLag = exactLag;
                    bestPeak = peak;
                }
                else if (!anyOk && conf > bestConf)
                {
                    bestConf = conf;
                    bestPeak = peak;
                }
                if (anyOk && bestConf >= 0.95)
                    break;
            }
            device->close();

            entry.reportedEngineSamples = bd.totalSamples();
            entry.reportedEngineMs = bd.totalMs();

            if (anyOk)
            {
                entry.succeeded = true;
                entry.measuredRoundTripSamples = bestLag;
                entry.measuredRoundTripMs = (entry.sampleRate > 0.0) ? (bestLag * 1000.0 / entry.sampleRate) : 0.0;
                entry.peakAmplitude = bestPeak;
                entry.correlationConfidence = bestConf;
                if (entry.actualOutputBlockSize != requestedBlockSize)
                    entry.notes = "Driver snapped block size to nearest supported " + juce::String(entry.actualOutputBlockSize) + " smp";
            }
            else
            {
                entry.peakAmplitude = bestPeak;
                entry.correlationConfidence = std::max(0.0, bestConf);
                entry.notes = "Low loopback correlation (" + juce::String(entry.correlationConfidence, 2) + ", peak=" + juce::String(bestPeak, 3) + ")";
            }
            return entry;
        }

        LoopbackMeasurementEntry tryBridgeMeasurement(WasapiBackendMode mode,
                                                      const LoopbackDevicePair& pair,
                                                      int requestedBlockSize,
                                                      double targetSampleRate)
        {
            LoopbackMeasurementEntry entry;
            entry.backendName = backendDisplayName(mode);
            entry.backendMode = mode;
            entry.transportMode = "bridge";
            entry.renderDevice = pair.renderDevice;
            entry.captureDevice = pair.captureDevice;
            entry.requestedBlockSize = requestedBlockSize;

            auto& mdm = MultiDeviceManager::getInstance();
            auto inSrc = mdm.createInputSourceFor(pair.captureDevice, mode, requestedBlockSize, false);
            auto outSink = mdm.createOutputSinkFor(pair.renderDevice, mode, requestedBlockSize, false);
            auto* rawIn = dynamic_cast<WindowsDeviceInputSource*>(inSrc.get());
            auto* rawOut = outSink.get();

            if (rawIn == nullptr || rawOut == nullptr || !rawIn->isStreaming() || !rawOut->isStreaming())
            {
                entry.notes = "Secondary bridge unavailable for " + pair.label;
                return entry;
            }

            AudioEngine engine;
            engine.prepare(targetSampleRate, requestedBlockSize, 2);
            engine.getChannelManager().getChannel(0)->setInputSource(std::move(inSrc));
            engine.getChannelManager().getChannel(0)->setFaderDb(0.0f);
            engine.getOutputManager().getOutput(0)->setOutputSink(std::move(outSink));
            engine.getOutputManager().getOutput(0)->setFaderDb(0.0f);

            const auto probe = LoopbackLatencyMeasurer::generatePrbsProbe();
            const int srInt = static_cast<int>(std::llround(targetSampleRate));
            const int warmupBlocks = std::max(80, (srInt / 2) / requestedBlockSize);
            const int recordSamples = srInt / 2;
            const int recordBlocks = std::max(1, (recordSamples + requestedBlockSize - 1) / requestedBlockSize);

            juce::AudioBuffer<float> devIn(2, requestedBlockSize);
            juce::AudioBuffer<float> capBuf(2, requestedBlockSize);
            juce::AudioBuffer<float> sendBuf(2, requestedBlockSize);
            devIn.clear();

            const int64_t qpcFreq = juce::Time::getHighResolutionTicksPerSecond();
            const int64_t tickPeriod = std::max<int64_t>(1, static_cast<int64_t>(std::llround(
                static_cast<double>(qpcFreq) * requestedBlockSize / targetSampleRate)));
            int64_t nextTick = juce::Time::getHighResolutionTicks();

            for (int b = 0; b < warmupBlocks; ++b)
            {
                while (juce::Time::getHighResolutionTicks() < nextTick)
                    std::this_thread::yield();
                nextTick += tickPeriod;

                sendBuf.clear();
                rawOut->writeBlock(sendBuf, requestedBlockSize);
                capBuf.clear();
                rawIn->readBlock(capBuf, devIn, requestedBlockSize);
            }

            const auto bd = engine.getPathLatencyBreakdown(0, 0);
            std::vector<float> captured(static_cast<size_t>(recordBlocks * requestedBlockSize), 0.0f);

            for (int b = 0; b < recordBlocks; ++b)
            {
                while (juce::Time::getHighResolutionTicks() < nextTick)
                    std::this_thread::yield();
                nextTick += tickPeriod;

                sendBuf.clear();
                const int base = b * requestedBlockSize;
                for (int s = 0; s < requestedBlockSize; ++s)
                {
                    const int idx = base + s;
                    if (idx < static_cast<int>(probe.size()))
                    {
                        sendBuf.setSample(0, s, probe[static_cast<size_t>(idx)]);
                        sendBuf.setSample(1, s, probe[static_cast<size_t>(idx)]);
                    }
                }
                rawOut->writeBlock(sendBuf, requestedBlockSize);

                capBuf.clear();
                rawIn->readBlock(capBuf, devIn, requestedBlockSize);
                const float* rx = capBuf.getReadPointer(0);
                for (int s = 0; s < requestedBlockSize; ++s)
                    captured[static_cast<size_t>(base + s)] = rx[s];
            }

            entry.sampleRate = targetSampleRate;
            entry.actualOutputBlockSize = rawOut->getDeviceBufferSizeSamples();
            entry.actualInputBlockSize = rawIn->getDeviceBufferSizeSamples();
            entry.reportedEngineSamples = bd.totalSamples();
            entry.reportedEngineMs = bd.totalMs();

            double exactLag = 0.0;
            double conf = 0.0;
            float peak = 0.0f;
            if (LoopbackLatencyMeasurer::findCorrelationLag(probe, captured, exactLag, conf, peak))
            {
                entry.succeeded = true;
                entry.measuredRoundTripSamples = exactLag;
                entry.measuredRoundTripMs = exactLag * 1000.0 / targetSampleRate;
                entry.peakAmplitude = peak;
                entry.correlationConfidence = conf;
                entry.notes = "Secondary bridge (" + pair.label + ")";
            }
            else
            {
                entry.peakAmplitude = peak;
                entry.correlationConfidence = conf;
                entry.notes = "Bridge loopback low correlation (" + juce::String(conf, 2) + ")";
            }

            engine.getChannelManager().getChannel(0)->setInputSource(nullptr);
            engine.getOutputManager().getOutput(0)->setOutputSink(nullptr);
            engine.reclaimRetiredResources();
            return entry;
        }
    } // namespace

    std::vector<float> LoopbackLatencyMeasurer::generatePrbsProbe(float amplitude)
    {
        // Maximal-length 7-bit Galois LFSR (x^7 + x^6 + 1), length 127, sharp autocorrelation peak.
        std::vector<float> out(kPrbsLength, 0.0f);
        uint8_t state = 0x7Fu;
        double sum = 0.0;
        for (int i = 0; i < kPrbsLength; ++i)
        {
            const uint8_t lsb = state & 1u;
            state >>= 1u;
            if (lsb)
                state ^= 0x60u;
            const float val = lsb ? amplitude : -amplitude;
            out[static_cast<size_t>(i)] = val;
            sum += val;
        }
        // Remove DC offset from 64 vs 63 chip imbalance.
        const float mean = static_cast<float>(sum / kPrbsLength);
        for (float& s : out)
            s -= mean;
        return out;
    }

    bool LoopbackLatencyMeasurer::findCorrelationLag(const std::vector<float>& probe,
                                                     const std::vector<float>& captured,
                                                     double& outExactLagSamples,
                                                     double& outConfidence,
                                                     float& outPeakAmplitude,
                                                     double minConfidence)
    {
        outExactLagSamples = 0.0;
        outConfidence = 0.0;
        outPeakAmplitude = 0.0f;

        if (probe.empty() || captured.size() < probe.size())
            return false;

        for (float v : captured)
            outPeakAmplitude = std::max(outPeakAmplitude, std::abs(v));

        if (outPeakAmplitude < 1.0e-4f)
            return false;

        double probeEnergy = 0.0;
        for (float p : probe)
            probeEnergy += static_cast<double>(p) * static_cast<double>(p);
        if (probeEnergy <= 0.0)
            return false;

        const size_t maxLag = captured.size() - probe.size();
        std::vector<double> corr(maxLag + 1, 0.0);
        size_t bestLag = 0;
        double bestNorm = -1.0;

        for (size_t lag = 0; lag <= maxLag; ++lag)
        {
            double dot = 0.0;
            double winEnergy = 0.0;
            for (size_t j = 0; j < probe.size(); ++j)
            {
                const double c = static_cast<double>(captured[lag + j]);
                dot += c * static_cast<double>(probe[j]);
                winEnergy += c * c;
            }
            const double denom = std::sqrt(probeEnergy * winEnergy);
            const double norm = (denom > 1.0e-12) ? (std::abs(dot) / denom) : 0.0;
            corr[lag] = norm;
            if (norm > bestNorm)
            {
                bestNorm = norm;
                bestLag = lag;
            }
        }

        outConfidence = std::max(0.0, bestNorm);
        double exact = static_cast<double>(bestLag);
        if (bestLag > 0 && bestLag + 1 <= maxLag)
        {
            const double ym = corr[bestLag - 1];
            const double y0 = corr[bestLag];
            const double yp = corr[bestLag + 1];
            const double denom = ym - 2.0 * y0 + yp;
            if (std::abs(denom) > 1.0e-9)
                exact += std::clamp(0.5 * (ym - yp) / denom, -0.5, 0.5);
        }
        outExactLagSamples = exact;
        return outConfidence >= minConfidence;
    }

    std::vector<LoopbackDevicePair> LoopbackLatencyMeasurer::discoverVirtualLoopbackPairs(WasapiBackendMode mode)
    {
        auto devType = createTypeForMode(mode);
        if (devType == nullptr)
            return {};

        const auto ins = devType->getDeviceNames(true);
        const auto outs = devType->getDeviceNames(false);

        auto findAllContaining = [](const juce::StringArray& list, const juce::String& needle) -> juce::String
        {
            for (const auto& s : list)
                if (s.containsIgnoreCase(needle))
                    return s;
            return {};
        };

        std::vector<LoopbackDevicePair> pairs;

        // 1. Virtual Audio Cable ("Line 1 (Virtual Audio Cable)") — often lowest driver buffer on Windows
        if (const auto vacOut = findAllContaining(outs, "Virtual Audio Cable");
            vacOut.isNotEmpty())
        {
            if (const auto vacIn = findAllContaining(ins, "Virtual Audio Cable"); vacIn.isNotEmpty())
                pairs.push_back({ "Virtual Audio Cable", vacOut, vacIn });
        }

        // 2. VB-Audio Virtual Cable ("CABLE Input" -> "CABLE Output")
        if (const auto vbOut = findAllContaining(outs, "CABLE Input");
            vbOut.isNotEmpty())
        {
            if (const auto vbIn = findAllContaining(ins, "CABLE Output"); vbIn.isNotEmpty())
                pairs.push_back({ "VB-Audio Virtual Cable", vbOut, vbIn });
        }

        // 3. VB-Audio Voicemeeter VAIO
        if (const auto vmOut = findAllContaining(outs, "VoiceMeeter Input");
            vmOut.isNotEmpty())
        {
            if (const auto vmIn = findAllContaining(ins, "VoiceMeeter Output"); vmIn.isNotEmpty())
                pairs.push_back({ "Voicemeeter VAIO", vmOut, vmIn });
        }

        return pairs;
    }

    LoopbackMeasurementEntry LoopbackLatencyMeasurer::measureEngineInternal(AudioEngine& engine,
                                                                            int blockSize,
                                                                            double sampleRate)
    {
        LoopbackMeasurementEntry entry;
        entry.backendName = "Internal Engine DSP";
        entry.transportMode = "offline";
        entry.renderDevice = "AudioEngine Out";
        entry.captureDevice = "AudioEngine In";
        entry.requestedBlockSize = blockSize;
        entry.actualOutputBlockSize = blockSize;
        entry.actualInputBlockSize = blockSize;
        entry.sampleRate = sampleRate;

        engine.prepare(sampleRate, blockSize, 2);
        engine.getChannelManager().getChannel(0)->setInputSource(std::make_unique<HardwareInputSource>(0, 1));
        engine.getChannelManager().getChannel(0)->setFaderDb(0.0f);
        engine.getOutputManager().getOutput(0)->setFaderDb(0.0f);
        engine.getRoutingEngine().setRouteEnabled(0, 0, true);

        const auto probe = generatePrbsProbe();
        const int warmupBlocks = 6;
        const int totalRecordBlocks = std::max(8, (static_cast<int>(probe.size()) + 4096) / std::max(1, blockSize));

        juce::AudioBuffer<float> inBuf(2, blockSize), outBuf(2, blockSize);
        juce::AudioIODeviceCallbackContext ctx;
        for (int b = 0; b < warmupBlocks; ++b)
        {
            inBuf.clear();
            outBuf.clear();
            engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                    outBuf.getArrayOfWritePointers(), 2, blockSize, ctx);
        }

        const auto bd = engine.getPathLatencyBreakdown(0, 0);
        entry.reportedEngineSamples = bd.totalSamples();
        entry.reportedEngineMs = bd.totalMs();

        std::vector<float> captured(static_cast<size_t>(totalRecordBlocks * blockSize), 0.0f);
        for (int b = 0; b < totalRecordBlocks; ++b)
        {
            inBuf.clear();
            const int base = b * blockSize;
            for (int s = 0; s < blockSize; ++s)
            {
                const int idx = base + s;
                if (idx < static_cast<int>(probe.size()))
                {
                    inBuf.setSample(0, s, probe[static_cast<size_t>(idx)]);
                    inBuf.setSample(1, s, probe[static_cast<size_t>(idx)]);
                }
            }
            outBuf.clear();
            engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                    outBuf.getArrayOfWritePointers(), 2, blockSize, ctx);
            const float* outPtr = outBuf.getReadPointer(0);
            for (int s = 0; s < blockSize; ++s)
                captured[static_cast<size_t>(base + s)] = outPtr[s];
        }

        double lag = 0.0, conf = 0.0;
        float peak = 0.0f;
        if (findCorrelationLag(probe, captured, lag, conf, peak))
        {
            entry.succeeded = true;
            entry.measuredRoundTripSamples = lag;
            entry.measuredRoundTripMs = (sampleRate > 0.0) ? (lag * 1000.0 / sampleRate) : 0.0;
            entry.peakAmplitude = peak;
            entry.correlationConfidence = conf;
        }
        return entry;
    }

    LoopbackMeasurementEntry LoopbackLatencyMeasurer::measureWasapiBackend(WasapiBackendMode mode,
                                                                         int requestedBlockSize,
                                                                         double targetSampleRate,
                                                                         const juce::String& preferredRender,
                                                                         const juce::String& preferredCapture)
    {
        std::vector<LoopbackDevicePair> pairs;
        if (preferredRender.isNotEmpty() && preferredCapture.isNotEmpty())
            pairs.push_back({ "Custom", preferredRender, preferredCapture });
        else
            pairs = discoverVirtualLoopbackPairs(mode);

        LoopbackMeasurementEntry best;
        best.backendName = backendDisplayName(mode);
        best.backendMode = mode;
        best.transportMode = "unavailable";
        best.requestedBlockSize = requestedBlockSize;
        best.sampleRate = targetSampleRate;
        best.notes = "No virtual loopback cable pair discovered";

        for (const auto& pair : pairs)
        {
            auto dup = tryDuplexMeasurement(mode, pair, requestedBlockSize, targetSampleRate);
            if (dup.succeeded)
            {
                if (!best.succeeded || dup.measuredRoundTripMs < best.measuredRoundTripMs)
                    best = std::move(dup);
                continue;
            }

            // If full-duplex fails (e.g., Exclusive mode buffer size mismatch between render & capture endpoints),
            // measure via AudioEngine secondary bridge path cleanly.
            auto br = tryBridgeMeasurement(mode, pair, requestedBlockSize, targetSampleRate);
            if (br.succeeded)
            {
                if (dup.notes.isNotEmpty())
                    br.notes += " [duplex note: " + dup.notes + "]";
                if (!best.succeeded || br.measuredRoundTripMs < best.measuredRoundTripMs)
                    best = std::move(br);
            }
            else if (!best.succeeded)
            {
                best = std::move(dup);
                if (br.notes.isNotEmpty())
                    best.notes += "; " + br.notes;
            }
        }
        return best;
    }

    LoopbackMeasurementReport LoopbackLatencyMeasurer::measureAllBackends(const std::vector<int>& blockSizes,
                                                                          double targetSampleRate,
                                                                          const juce::String& preferredRender,
                                                                          const juce::String& preferredCapture)
    {
        LoopbackMeasurementReport report;
        const WasapiBackendMode backends[] = {
            WasapiBackendMode::Shared,
            WasapiBackendMode::LowLatency,
            WasapiBackendMode::Exclusive
        };

        for (auto mode : backends)
        {
            for (int bs : blockSizes)
            {
                report.entries.push_back(
                    measureWasapiBackend(mode, bs, targetSampleRate, preferredRender, preferredCapture));
            }
        }

        // Report ASIO backend status at every requested block size cleanly (D-2 gated when JUCE_ASIO=0).
        std::unique_ptr<juce::AudioIODeviceType> asioType(juce::AudioIODeviceType::createAudioIODeviceType_ASIO());
        for (int bs : blockSizes)
        {
            LoopbackMeasurementEntry asioEntry;
            asioEntry.backendName = "ASIO";
            asioEntry.requestedBlockSize = bs;
            asioEntry.sampleRate = targetSampleRate;
            if (asioType == nullptr)
            {
                asioEntry.transportMode = "blocked (D-2)";
                asioEntry.notes = "Steinberg ASIO SDK not linked (JUCE_ASIO=0; owner-gated D-2, ADR-0004)";
            }
            else
            {
                asioType->scanForDevices();
                const auto devs = asioType->getDeviceNames();
                if (devs.isEmpty())
                {
                    asioEntry.transportMode = "unavailable";
                    asioEntry.notes = "No ASIO driver hardware present";
                }
                else
                {
                    asioEntry.transportMode = "available";
                    asioEntry.renderDevice = devs[0];
                    asioEntry.captureDevice = devs[0];
                    asioEntry.notes = "ASIO hardware detected: " + devs[0];
                }
            }
            report.entries.push_back(std::move(asioEntry));
        }

        return report;
    }

    juce::String LoopbackMeasurementReport::toMarkdownTable() const
    {
        juce::String out;
        out << "| Backend | Transport | Req Block | Actual Out/In | Rate (Hz) | Reported Engine | Measured Round-Trip | Conf | Pair / Notes |\n";
        out << "|---|---|---:|---:|---:|---:|---:|---:|---|\n";
        for (const auto& e : entries)
        {
            const juce::String actualBuf = (e.actualOutputBlockSize > 0)
                ? (juce::String(e.actualOutputBlockSize) + "/" + juce::String(e.actualInputBlockSize) + " smp")
                : juce::String("-");
            const juce::String repStr = (e.reportedEngineSamples > 0)
                ? juce::String::formatted("%d smp (%.2f ms)", e.reportedEngineSamples, e.reportedEngineMs)
                : juce::String("-");
            const juce::String measStr = e.succeeded
                ? juce::String::formatted("%.1f smp (%.2f ms)", e.measuredRoundTripSamples, e.measuredRoundTripMs)
                : juce::String("-");
            const juce::String confStr = e.succeeded ? juce::String(e.correlationConfidence, 2) : juce::String("-");
            const juce::String pairNote = e.renderDevice.isNotEmpty()
                ? (e.renderDevice + " -> " + e.captureDevice + (e.notes.isNotEmpty() ? (" (" + e.notes + ")") : ""))
                : e.notes;

            out << "| " << e.backendName
                << " | " << e.transportMode
                << " | " << e.requestedBlockSize
                << " | " << actualBuf
                << " | " << juce::String(e.sampleRate, 0)
                << " | " << repStr
                << " | " << measStr
                << " | " << confStr
                << " | " << pairNote << " |\n";
        }
        return out;
    }

    juce::String LoopbackMeasurementReport::toJsonString() const
    {
        juce::Array<juce::var> arr;
        for (const auto& e : entries)
        {
            auto obj = std::make_unique<juce::DynamicObject>();
            obj->setProperty("backendName", e.backendName);
            obj->setProperty("transportMode", e.transportMode);
            obj->setProperty("renderDevice", e.renderDevice);
            obj->setProperty("captureDevice", e.captureDevice);
            obj->setProperty("requestedBlockSize", e.requestedBlockSize);
            obj->setProperty("actualOutputBlockSize", e.actualOutputBlockSize);
            obj->setProperty("actualInputBlockSize", e.actualInputBlockSize);
            obj->setProperty("sampleRate", e.sampleRate);
            obj->setProperty("reportedEngineSamples", e.reportedEngineSamples);
            obj->setProperty("reportedEngineMs", e.reportedEngineMs);
            obj->setProperty("succeeded", e.succeeded);
            obj->setProperty("measuredRoundTripSamples", e.measuredRoundTripSamples);
            obj->setProperty("measuredRoundTripMs", e.measuredRoundTripMs);
            obj->setProperty("peakAmplitude", static_cast<double>(e.peakAmplitude));
            obj->setProperty("correlationConfidence", e.correlationConfidence);
            obj->setProperty("notes", e.notes);
            arr.add(juce::var(obj.release()));
        }
        auto root = std::make_unique<juce::DynamicObject>();
        root->setProperty("entries", arr);
        return juce::JSON::toString(juce::var(root.release()), false);
    }
} // namespace dsd
