#include "Audio/MultiDeviceManager.h"
#include "Audio/AudioDeviceManager.h"
#include <iostream>
#include <algorithm>
#include <cmath>

namespace dsd
{
    namespace
    {
        // Soft knee just below full scale on dedicated DAC outputs.
        inline float softClip(float x) noexcept
        {
            if (x > 0.988f)
                return 0.988f + 0.0119f * std::tanh((x - 0.988f) / 0.0119f);
            if (x < -0.988f)
                return -0.988f + 0.0119f * std::tanh((x + 0.988f) / 0.0119f);
            return x;
        }

        struct BridgeOpenResult
        {
            std::unique_ptr<juce::AudioIODevice> device;
            WasapiBackendMode actualMode{WasapiBackendMode::Shared};
            double deviceRate{DEFAULT_SAMPLE_RATE};
            int deviceBufferSize{0};
            int deviceLatencySamples{0};
            bool fallbackUsed{false};
        };

        bool tryOpenWithType(juce::AudioIODeviceType* type,
                             const juce::String& devName,
                             bool isInput,
                             WasapiBackendMode mode,
                             double targetEngineRate,
                             int requestedBufSize,
                             BridgeOpenResult& out)
        {
            if (type == nullptr || devName.isEmpty() || devName == "None")
                return false;

            try
            {
                type->scanForDevices();
                std::unique_ptr<juce::AudioIODevice> dev(
                    isInput ? type->createDevice(juce::String(), devName)
                            : type->createDevice(devName, juce::String()));
                if (dev == nullptr)
                    return false;

                juce::BigInteger inChans;
                juce::BigInteger outChans;
                if (isInput)
                {
                    auto defLayout = dev->getDefaultInputChannels();
                    if (defLayout.has_value())
                        inChans = defLayout.value();
                    else
                        inChans.setRange(0, 2, true);
                }
                else
                {
                    auto defLayout = dev->getDefaultOutputChannels();
                    if (defLayout.has_value())
                        outChans = defLayout.value();
                    else
                        outChans.setRange(0, 2, true);
                }

                double openRate = 0.0;
                int openBufSize = 0;

                if (mode == WasapiBackendMode::Exclusive || mode == WasapiBackendMode::LowLatency)
                {
                    const auto rates = dev->getAvailableSampleRates();
                    if (mode == WasapiBackendMode::Exclusive && rates.contains(targetEngineRate))
                        openRate = targetEngineRate;

                    const auto sizes = dev->getAvailableBufferSizes();
                    if (requestedBufSize < 0 && !sizes.isEmpty())
                    {
                        openBufSize = sizes.getFirst();
                    }
                    else if (requestedBufSize > 0)
                    {
                        openBufSize = AudioDeviceManager::selectPreferredDefaultBufferSize(sizes, requestedBufSize);
                    }
                    else if (mode == WasapiBackendMode::LowLatency && !sizes.isEmpty())
                    {
                        // IAudioClient3 low-latency mode: pick 128 or smallest supported hardware quantum >= 128, else minimum supported.
                        openBufSize = AudioDeviceManager::selectPreferredDefaultBufferSize(sizes, DEFAULT_BUFFER_SIZE);
                    }
                    else
                    {
                        openBufSize = AudioDeviceManager::selectPreferredDefaultBufferSize(sizes, DEFAULT_BUFFER_SIZE);
                    }
                }

                const juce::String err = dev->open(inChans, outChans, openRate, openBufSize);
                if (err.isNotEmpty())
                    return false;

                out.device = std::move(dev);
                out.actualMode = wasapiBackendModeFromString(type->getTypeName().toStdString());
                out.deviceRate = out.device->getCurrentSampleRate() > 0.0
                    ? out.device->getCurrentSampleRate()
                    : DEFAULT_SAMPLE_RATE;
                out.deviceBufferSize = out.device->getCurrentBufferSizeSamples();
                out.deviceLatencySamples = isInput
                    ? std::max(0, out.device->getInputLatencyInSamples())
                    : std::max(0, out.device->getOutputLatencyInSamples());
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        bool openWasapiBridgeDevice(juce::AudioIODeviceType* primaryType,
                                    juce::AudioIODeviceType* fallbackSharedType,
                                    const juce::String& devName,
                                    bool isInput,
                                    WasapiBackendMode requestedMode,
                                    double targetEngineRate,
                                    int preferredBufferSize,
                                    bool allowFallback,
                                    BridgeOpenResult& out)
        {
            if (tryOpenWithType(primaryType, devName, isInput, requestedMode, targetEngineRate, preferredBufferSize, out))
            {
                out.fallbackUsed = false;
                return true;
            }

            if (allowFallback && fallbackSharedType != nullptr && fallbackSharedType != primaryType)
            {
                if (tryOpenWithType(fallbackSharedType, devName, isInput, WasapiBackendMode::Shared, targetEngineRate, 0, out))
                {
                    out.fallbackUsed = true;
                    return true;
                }
            }
            return false;
        }
    }

    // =========================================================================
    // WindowsDeviceInputSource
    // =========================================================================
    WindowsDeviceInputSource::WindowsDeviceInputSource(const juce::String& deviceName,
                                                       juce::AudioIODeviceType* deviceType,
                                                       WasapiBackendMode mode,
                                                       int preferredBufSize,
                                                       juce::AudioIODeviceType* fallbackSharedType,
                                                       bool allowFallback)
        : devName(deviceName), devType(deviceType), fallbackDevType(fallbackSharedType)
    {
        requestedMode = mode;
        preferredBufferSize = preferredBufSize;
        allowFallbackToShared = allowFallback;
        actualMode.store(mode, std::memory_order_relaxed);

        openDevice();
        MultiDeviceManager::getInstance().registerBridge(this);
    }

    WindowsDeviceInputSource::~WindowsDeviceInputSource()
    {
        MultiDeviceManager::getInstance().unregisterBridge(this);
        closeDevice();
    }

    bool WindowsDeviceInputSource::openDevice()
    {
        std::lock_guard<std::mutex> lock(deviceMutex);
        blockEngineAccess();

        if (devType == nullptr || devName.isEmpty() || devName == "None")
            return false;

        BridgeOpenResult res;
        if (!openWasapiBridgeDevice(devType, fallbackDevType, devName, true,
                                    requestedMode, targetSampleRate, preferredBufferSize,
                                    allowFallbackToShared, res))
        {
            return false;
        }

        device = std::move(res.device);
        deviceSampleRate = res.deviceRate;
        deviceSampleRateAtomic.store(res.deviceRate, std::memory_order_relaxed);
        actualMode.store(res.actualMode, std::memory_order_relaxed);
        deviceBufferSizeSamples.store(res.deviceBufferSize, std::memory_order_relaxed);
        deviceLatencySamples.store(res.deviceLatencySamples, std::memory_order_relaxed);
        fallbackOccurred.store(res.fallbackUsed, std::memory_order_relaxed);

        // Device (producer) rate -> engine (consumer) rate, drift-corrected.
        fifo.prepare(deviceSampleRate, targetSampleRate, 2);
        device->start(this);
        streamRunning.store(device->isPlaying(), std::memory_order_seq_cst);
        return device->isPlaying();
    }

    void WindowsDeviceInputSource::closeDevice()
    {
        std::lock_guard<std::mutex> lock(deviceMutex);
        blockEngineAccess();
        if (device != nullptr)
        {
            device->stop();
            device->close();
            device.reset();
        }
    }

    bool WindowsDeviceInputSource::reopenIfStopped()
    {
        const uint64_t callbacks = deviceCallbacks.load(std::memory_order_relaxed);
        const bool stalled = callbacks == lastSeenCallbacks;
        lastSeenCallbacks = callbacks;

        if (isStreaming() && !stalled)
            return true;

        closeDevice();
        const bool ok = openDevice();
        if (ok)
            reconnects.fetch_add(1, std::memory_order_relaxed);
        lastSeenCallbacks = deviceCallbacks.load(std::memory_order_relaxed);
        return ok;
    }

    void WindowsDeviceInputSource::prepare(double sampleRate, int /*maxBlockSize*/)
    {
        const double newRate = (sampleRate > 1000.0) ? sampleRate : 48000.0;
        const bool rateChanged = std::abs(newRate - targetSampleRate) > 0.5;
        targetSampleRate = newRate;

        if (rateChanged || !isStreaming())
        {
            closeDevice();
            openDevice();
        }
    }

    void WindowsDeviceInputSource::releaseResources()
    {
        closeDevice();
    }

    void WindowsDeviceInputSource::readBlock(juce::AudioBuffer<float>& buffer,
                                            const juce::AudioBuffer<float>& /*deviceInput*/,
                                            int numSamples)
    {
        if (!beginEngineAccess())
        {
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                buffer.clear(ch, 0, numSamples);
            return;
        }

        fifo.pull(buffer.getArrayOfWritePointers(), buffer.getNumChannels(), numSamples);
        endEngineAccess();
    }

    void WindowsDeviceInputSource::audioDeviceAboutToStart(juce::AudioIODevice* /*device*/)
    {
    }

    void WindowsDeviceInputSource::audioDeviceStopped()
    {
        streamRunning.store(false, std::memory_order_seq_cst);
    }

    void WindowsDeviceInputSource::audioDeviceError(const juce::String& /*errorMessage*/)
    {
        // Device lost (unplugged / driver reset): go silent; recovery reopens it.
        streamRunning.store(false, std::memory_order_seq_cst);
    }

    void WindowsDeviceInputSource::audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                                                   int numInputChannels,
                                                                   float* const* /*outputChannelData*/,
                                                                   int /*numOutputChannels*/,
                                                                   int numSamples,
                                                                   const juce::AudioIODeviceCallbackContext& /*context*/)
    {
        deviceCallbacks.fetch_add(1, std::memory_order_relaxed);
        if (inputChannelData == nullptr || numInputChannels <= 0 || numSamples <= 0)
            return;

        juce::ScopedNoDenormals noDenormals;
        fifo.push(inputChannelData, numInputChannels, numSamples);
    }

    // =========================================================================
    // WindowsDeviceOutputSink
    // =========================================================================
    WindowsDeviceOutputSink::WindowsDeviceOutputSink(const juce::String& deviceName,
                                                     juce::AudioIODeviceType* deviceType,
                                                     WasapiBackendMode mode,
                                                     int preferredBufSize,
                                                     juce::AudioIODeviceType* fallbackSharedType,
                                                     bool allowFallback)
        : devName(deviceName), devType(deviceType), fallbackDevType(fallbackSharedType)
    {
        requestedMode = mode;
        preferredBufferSize = preferredBufSize;
        allowFallbackToShared = allowFallback;
        actualMode.store(mode, std::memory_order_relaxed);

        openDevice();
        MultiDeviceManager::getInstance().registerBridge(this);
    }

    WindowsDeviceOutputSink::~WindowsDeviceOutputSink()
    {
        MultiDeviceManager::getInstance().unregisterBridge(this);
        closeDevice();
    }

    bool WindowsDeviceOutputSink::openDevice()
    {
        std::lock_guard<std::mutex> lock(deviceMutex);
        blockEngineAccess();

        if (devType == nullptr || devName.isEmpty() || devName == "None")
            return false;

        BridgeOpenResult res;
        if (!openWasapiBridgeDevice(devType, fallbackDevType, devName, false,
                                    requestedMode, targetSampleRate, preferredBufferSize,
                                    allowFallbackToShared, res))
        {
            return false;
        }

        device = std::move(res.device);
        deviceSampleRate = res.deviceRate;
        deviceSampleRateAtomic.store(res.deviceRate, std::memory_order_relaxed);
        actualMode.store(res.actualMode, std::memory_order_relaxed);
        deviceBufferSizeSamples.store(res.deviceBufferSize, std::memory_order_relaxed);
        deviceLatencySamples.store(res.deviceLatencySamples, std::memory_order_relaxed);
        fallbackOccurred.store(res.fallbackUsed, std::memory_order_relaxed);

        // Engine (producer) rate -> device (consumer) rate, drift-corrected.
        fifo.prepare(targetSampleRate, deviceSampleRate, 2);
        device->start(this);
        streamRunning.store(device->isPlaying(), std::memory_order_seq_cst);
        return device->isPlaying();
    }

    void WindowsDeviceOutputSink::closeDevice()
    {
        std::lock_guard<std::mutex> lock(deviceMutex);
        blockEngineAccess();
        if (device != nullptr)
        {
            device->stop();
            device->close();
            device.reset();
        }
    }

    bool WindowsDeviceOutputSink::reopenIfStopped()
    {
        const uint64_t callbacks = deviceCallbacks.load(std::memory_order_relaxed);
        const bool stalled = callbacks == lastSeenCallbacks;
        lastSeenCallbacks = callbacks;

        if (isStreaming() && !stalled)
            return true;

        closeDevice();
        const bool ok = openDevice();
        if (ok)
            reconnects.fetch_add(1, std::memory_order_relaxed);
        lastSeenCallbacks = deviceCallbacks.load(std::memory_order_relaxed);
        return ok;
    }

    void WindowsDeviceOutputSink::prepare(double sampleRate, int /*maxBlockSize*/)
    {
        const double newRate = (sampleRate > 1000.0) ? sampleRate : 48000.0;
        const bool rateChanged = std::abs(newRate - targetSampleRate) > 0.5;
        targetSampleRate = newRate;

        if (rateChanged || !isStreaming())
        {
            closeDevice();
            openDevice();
        }
    }

    void WindowsDeviceOutputSink::releaseResources()
    {
        closeDevice();
    }

    void WindowsDeviceOutputSink::writeBlock(const juce::AudioBuffer<float>& buffer, int numSamples)
    {
        if (numSamples <= 0 || !beginEngineAccess())
            return;

        fifo.push(buffer.getArrayOfReadPointers(), buffer.getNumChannels(), numSamples);
        endEngineAccess();
    }

    void WindowsDeviceOutputSink::audioDeviceAboutToStart(juce::AudioIODevice* /*device*/)
    {
    }

    void WindowsDeviceOutputSink::audioDeviceStopped()
    {
        streamRunning.store(false, std::memory_order_seq_cst);
    }

    void WindowsDeviceOutputSink::audioDeviceError(const juce::String& /*errorMessage*/)
    {
        streamRunning.store(false, std::memory_order_seq_cst);
    }

    void WindowsDeviceOutputSink::audioDeviceIOCallbackWithContext(const float* const* /*inputChannelData*/,
                                                                  int /*numInputChannels*/,
                                                                  float* const* outputChannelData,
                                                                  int numOutputChannels,
                                                                  int numSamples,
                                                                  const juce::AudioIODeviceCallbackContext& /*context*/)
    {
        deviceCallbacks.fetch_add(1, std::memory_order_relaxed);
        if (outputChannelData == nullptr || numOutputChannels <= 0 || numSamples <= 0)
            return;

        juce::ScopedNoDenormals noDenormals;
        fifo.pull(outputChannelData, numOutputChannels, numSamples);

        // Output limiting protection on dedicated DAC output
        for (int ch = 0; ch < numOutputChannels; ++ch)
        {
            if (float* p = outputChannelData[ch])
                for (int i = 0; i < numSamples; ++i)
                    p[i] = softClip(p[i]);
        }
    }

    // =========================================================================
    // MultiDeviceManager
    // =========================================================================
    MultiDeviceManager& MultiDeviceManager::getInstance()
    {
        static MultiDeviceManager instance;
        return instance;
    }

    void MultiDeviceManager::initialize(juce::AudioDeviceManager& hostManager)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            juceManagerRef = &hostManager;
        }
        capturePreferredSetup();
        hostManager.addChangeListener(this);
        recoveryTimer = std::make_unique<RecoveryTimer>(*this);
        recoveryTimer->startTimer(2000);
    }

    void MultiDeviceManager::shutdown()
    {
        recoveryTimer.reset();
        std::lock_guard<std::mutex> lock(mutex);
        if (juceManagerRef != nullptr)
            juceManagerRef->removeChangeListener(this);
        juceManagerRef = nullptr;
        ownedWasapiShared.reset();
        ownedWasapiLowLatency.reset();
        ownedWasapiExclusive.reset();
        havePreferredSetup = false;
    }

    void MultiDeviceManager::registerBridge(DeviceBridgeBase* bridge)
    {
        std::lock_guard<std::mutex> lock(bridgeMutex);
        if (bridge != nullptr && std::find(bridges.begin(), bridges.end(), bridge) == bridges.end())
            bridges.push_back(bridge);
    }

    void MultiDeviceManager::unregisterBridge(DeviceBridgeBase* bridge)
    {
        std::lock_guard<std::mutex> lock(bridgeMutex);
        bridges.erase(std::remove(bridges.begin(), bridges.end(), bridge), bridges.end());
    }

    std::vector<DeviceBridgeStatus> MultiDeviceManager::getBridgeStatus() const
    {
        std::lock_guard<std::mutex> lock(bridgeMutex);
        std::vector<DeviceBridgeStatus> out;
        out.reserve(bridges.size());
        for (const auto* b : bridges)
        {
            DeviceBridgeStatus st;
            st.deviceName = b->getBridgeDeviceName();
            st.isInput = dynamic_cast<const WindowsDeviceInputSource*>(b) != nullptr;
            st.streaming = b->isStreaming();
            st.backendMode = b->getActualMode();
            st.deviceSampleRate = b->getBridgeDeviceSampleRate();
            st.deviceBufferSizeSamples = b->getDeviceBufferSizeSamples();
            st.deviceLatencySamples = b->getDeviceLatencySamples();
            st.driftPpm = b->getFifo().getCorrectionPpm();
            st.bufferedMs = b->getFifo().getAverageFillMs();
            st.underruns = b->getFifo().getUnderrunCount();
            st.reconnects = b->getReconnectCount();
            out.push_back(st);
        }
        return out;
    }

    void MultiDeviceManager::capturePreferredSetup()
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (juceManagerRef == nullptr || juceManagerRef->getCurrentAudioDevice() == nullptr)
            return;

        preferredSetup = juceManagerRef->getAudioDeviceSetup();
        preferredTypeName = juceManagerRef->getCurrentAudioDeviceType();
        havePreferredSetup = true;
    }

    juce::String MultiDeviceManager::getPreferredPrimaryDeviceName() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!havePreferredSetup)
            return {};
        return preferredSetup.outputDeviceName.isNotEmpty() ? preferredSetup.outputDeviceName : preferredSetup.inputDeviceName;
    }

    bool MultiDeviceManager::isDeviceNamePresent(const juce::String& name) const
    {
        if (juceManagerRef == nullptr || name.isEmpty())
            return false;

        for (auto* type : juceManagerRef->getAvailableDeviceTypes())
        {
            if (type == nullptr || (preferredTypeName.isNotEmpty() && type->getTypeName() != preferredTypeName))
                continue;
            if (type->getDeviceNames(false).contains(name) || type->getDeviceNames(true).contains(name))
                return true;
        }
        return false;
    }

    void MultiDeviceManager::changeListenerCallback(juce::ChangeBroadcaster* /*source*/)
    {
        // A device change we did not cause: if the preferred device is still
        // present, the user chose a new device -> make it the preferred one.
        // If it vanished, this is JUCE's fallback -> keep the old preference.
        bool shouldCapture = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (juceManagerRef == nullptr || juceManagerRef->getCurrentAudioDevice() == nullptr || restoringPrimary)
                return;

            const juce::String preferredName = preferredSetup.outputDeviceName.isNotEmpty()
                                             ? preferredSetup.outputDeviceName : preferredSetup.inputDeviceName;
            shouldCapture = !havePreferredSetup || isDeviceNamePresent(preferredName);
        }

        if (shouldCapture)
            capturePreferredSetup();
    }

    void MultiDeviceManager::runRecoveryPass()
    {
        // 1. Secondary device bridges: reopen any that stopped or stalled.
        {
            std::lock_guard<std::mutex> lock(bridgeMutex);
            for (auto* b : bridges)
                if (b != nullptr)
                    b->reopenIfStopped();
        }

        // 2. Primary device: return to the user's device once it is back.
        std::lock_guard<std::mutex> lock(mutex);
        if (juceManagerRef == nullptr || !havePreferredSetup)
            return;

        const juce::String preferredName = preferredSetup.outputDeviceName.isNotEmpty()
                                         ? preferredSetup.outputDeviceName : preferredSetup.inputDeviceName;
        auto* current = juceManagerRef->getCurrentAudioDevice();
        const juce::String currentName = (current != nullptr) ? current->getName() : juce::String();

        if (currentName == preferredName || !isDeviceNamePresent(preferredName))
            return;

        restoringPrimary = true;
        if (preferredTypeName.isNotEmpty() && juceManagerRef->getCurrentAudioDeviceType() != preferredTypeName)
            juceManagerRef->setCurrentAudioDeviceType(preferredTypeName, false);
        const auto err = juceManagerRef->setAudioDeviceSetup(preferredSetup, true);
        restoringPrimary = false;

        if (err.isEmpty() && juceManagerRef->getCurrentAudioDevice() != nullptr)
            primaryRecoveries.fetch_add(1, std::memory_order_relaxed);
    }

    juce::String MultiDeviceManager::getPrimaryInputDeviceName() const
    {
        if (juceManagerRef != nullptr)
        {
            if (auto* dev = juceManagerRef->getCurrentAudioDevice())
                return dev->getName();
        }
        return {};
    }

    juce::String MultiDeviceManager::getPrimaryOutputDeviceName() const
    {
        if (juceManagerRef != nullptr)
        {
            if (auto* dev = juceManagerRef->getCurrentAudioDevice())
                return dev->getName();
        }
        return {};
    }

    juce::AudioIODeviceType* MultiDeviceManager::getWasapiDeviceType(WasapiBackendMode mode)
    {
        const juce::String targetName(wasapiBackendModeToJuceTypeName(mode));
        if (juceManagerRef != nullptr)
        {
            for (auto* type : juceManagerRef->getAvailableDeviceTypes())
            {
                if (type != nullptr && type->getTypeName() == targetName)
                    return type;
            }
            for (auto* type : juceManagerRef->getAvailableDeviceTypes())
            {
                if (type != nullptr && type->getTypeName() == "Windows Audio")
                    return type;
            }
            const auto& types = juceManagerRef->getAvailableDeviceTypes();
            if (types.size() > 0)
                return types[0];
        }

        // Headless/unit-test fallback: instantiate cached WASAPI types cleanly on Windows.
        auto getOrCreateOwned = [](std::unique_ptr<juce::AudioIODeviceType>& slot, juce::AudioIODeviceType* created)
        {
            if (slot == nullptr)
                slot.reset(created);
            return slot.get();
        };
        switch (mode)
        {
            case WasapiBackendMode::LowLatency:
                return getOrCreateOwned(ownedWasapiLowLatency, juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::sharedLowLatency));
            case WasapiBackendMode::Exclusive:
                return getOrCreateOwned(ownedWasapiExclusive, juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::exclusive));
            case WasapiBackendMode::Shared:
            default:
                return getOrCreateOwned(ownedWasapiShared, juce::AudioIODeviceType::createAudioIODeviceType_WASAPI(juce::WASAPIDeviceMode::shared));
        }
    }

    void MultiDeviceManager::parseDeviceSelection(const juce::String& rawSelection,
                                                  WasapiBackendMode defaultMode,
                                                  juce::String& outDeviceName,
                                                  WasapiBackendMode& outMode)
    {
        const juce::String trimmed = rawSelection.trim();
        if (trimmed.endsWithIgnoreCase(" [Exclusive]"))
        {
            outDeviceName = trimmed.dropLastCharacters(12).trim();
            outMode = WasapiBackendMode::Exclusive;
            return;
        }
        if (trimmed.endsWithIgnoreCase(" [Low Latency]"))
        {
            outDeviceName = trimmed.dropLastCharacters(14).trim();
            outMode = WasapiBackendMode::LowLatency;
            return;
        }
        if (trimmed.endsWithIgnoreCase(" [Shared]"))
        {
            outDeviceName = trimmed.dropLastCharacters(9).trim();
            outMode = WasapiBackendMode::Shared;
            return;
        }
        outDeviceName = trimmed;
        outMode = defaultMode;
    }

    juce::StringArray MultiDeviceManager::deduplicateDeviceNames(const juce::StringArray& rawNames,
                                                                   const juce::String& primaryDeviceName)
    {
        auto canonicalKey = [](const juce::String& s) -> juce::String
        {
            juce::String devName;
            WasapiBackendMode ignoredMode = WasapiBackendMode::Shared;
            parseDeviceSelection(s, WasapiBackendMode::Shared, devName, ignoredMode);
            if (devName.endsWithIgnoreCase(" [Clean Direct]"))
                devName = devName.dropLastCharacters(15).trim();
            return devName.trim().toLowerCase();
        };

        juce::StringArray out;
        juce::StringArray seenKeys;
        const juce::String primaryKey = primaryDeviceName.trim().isNotEmpty()
                                            ? canonicalKey(primaryDeviceName)
                                            : juce::String();

        for (const auto& item : rawNames)
        {
            const juce::String trimmed = item.trim();
            if (trimmed.isEmpty())
                continue;

            const juce::String key = canonicalKey(trimmed);
            if (key.isEmpty())
                continue;
            if (primaryKey.isNotEmpty() && key == primaryKey)
                continue;
            if (seenKeys.contains(key))
                continue;

            seenKeys.add(key);
            juce::String cleanDisplay;
            WasapiBackendMode ignoredMode = WasapiBackendMode::Shared;
            parseDeviceSelection(trimmed, WasapiBackendMode::Shared, cleanDisplay, ignoredMode);
            out.add(cleanDisplay);
        }
        return out;
    }

    juce::StringArray MultiDeviceManager::getAvailableInputDevices(WasapiBackendMode mode)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto* type = getWasapiDeviceType(mode);
        if (type != nullptr)
        {
            type->scanForDevices();
            return deduplicateDeviceNames(type->getDeviceNames(true), getPrimaryInputDeviceName());
        }
        return {};
    }

    juce::StringArray MultiDeviceManager::getAvailableOutputDevices(WasapiBackendMode mode)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto* type = getWasapiDeviceType(mode);
        if (type != nullptr)
        {
            type->scanForDevices();
            return deduplicateDeviceNames(type->getDeviceNames(false), getPrimaryOutputDeviceName());
        }
        return {};
    }

    std::unique_ptr<AudioInputSource> MultiDeviceManager::createInputSourceFor(const juce::String& selectionName)
    {
        juce::String devName;
        WasapiBackendMode mode = getDefaultSecondaryBackendMode();
        parseDeviceSelection(selectionName, mode, devName, mode);
        return createInputSourceFor(devName, mode, 0, true);
    }

    std::unique_ptr<AudioInputSource> MultiDeviceManager::createInputSourceFor(const juce::String& selectionName,
                                                                               WasapiBackendMode mode,
                                                                               int preferredBufferSize,
                                                                               bool allowFallback)
    {
        std::lock_guard<std::mutex> lock(mutex);

        if (selectionName.isEmpty() || selectionName == "None")
            return std::make_unique<NullInputSource>();

        if (selectionName.containsIgnoreCase("Sine Wave") || selectionName.containsIgnoreCase("1 kHz"))
        {
            auto s = std::make_unique<SineInputSource>(1000.0f);
            s->setEnabled(true);
            return s;
        }

        if (selectionName.containsIgnoreCase("Noise"))
            return std::make_unique<NoiseInputSource>();

        auto* primary = getWasapiDeviceType(mode);
        auto* fallback = getWasapiDeviceType(WasapiBackendMode::Shared);
        if (primary != nullptr)
        {
            return std::make_unique<WindowsDeviceInputSource>(
                selectionName, primary, mode, preferredBufferSize, fallback, allowFallback);
        }

        return std::make_unique<NullInputSource>();
    }

    std::unique_ptr<WindowsDeviceOutputSink> MultiDeviceManager::createOutputSinkFor(const juce::String& deviceName)
    {
        juce::String cleanName;
        WasapiBackendMode mode = getDefaultSecondaryBackendMode();
        parseDeviceSelection(deviceName, mode, cleanName, mode);
        return createOutputSinkFor(cleanName, mode, 0, true);
    }

    std::unique_ptr<WindowsDeviceOutputSink> MultiDeviceManager::createOutputSinkFor(const juce::String& deviceName,
                                                                                     WasapiBackendMode mode,
                                                                                     int preferredBufferSize,
                                                                                     bool allowFallback)
    {
        std::lock_guard<std::mutex> lock(mutex);

        if (deviceName.isEmpty() || deviceName == "None")
            return nullptr;

        auto* primary = getWasapiDeviceType(mode);
        auto* fallback = getWasapiDeviceType(WasapiBackendMode::Shared);
        if (primary != nullptr)
        {
            return std::make_unique<WindowsDeviceOutputSink>(
                deviceName, primary, mode, preferredBufferSize, fallback, allowFallback);
        }

        return nullptr;
    }
} // namespace dsd
