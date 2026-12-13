#include "Application/DSDApplication.h"
#include "Application/CrashReporter.h"
#include "Audio/MultiDeviceManager.h"
#include "Plugin/PluginManager.h"
#include "Session/AppSettings.h"
#include "Session/SessionManager.h"
#include "UI/MainView.h"
#include "UI/SnapshotGallery.h"
#include "Session/SceneManager.h"
#include "Session/PresetManager.h"
#include <BinaryData.h>

namespace dsd
{
    namespace
    {
        juce::String extractArgValue(const juce::StringArray& args, const juce::String& prefix)
        {
            for (const auto& arg : args)
            {
                if (arg.startsWith(prefix))
                    return arg.fromFirstOccurrenceOf(prefix, false, false).unquoted();
            }
            return {};
        }
    } // namespace

    void DSDApplication::initialise(const juce::String& commandLine)
    {
        appAlive->store(true, std::memory_order_release);

        const auto args = getCommandLineParameterArray();
        juce::File snapshotOutDir;
        const bool isSnapshotMode = SnapshotGallery::parseOutputDirectory(args, snapshotOutDir);
        snapshotModeActive = isSnapshotMode;
        isolatedModeActive = args.contains("--isolated");

        const juce::String autosaveDirArg = extractArgValue(args, "--autosave-dir=");
        const juce::String intervalArg    = extractArgValue(args, "--autosave-interval-ms=");
        const juce::String loadSessionArg = extractArgValue(args, "--load-session=");
        const juce::String recoveryArg    = extractArgValue(args, "--recovery-action=").toLowerCase();

        if (intervalArg.isNotEmpty())
            autosaveIntervalMs = juce::jmax(100, intervalArg.getIntValue());

        // 0. Crash reports go to %APPDATA%\DSDMixer\crashes
        if (!isolatedModeActive)
            installCrashReporter();

        // 1. Initialize application preferences
        auto& settings = AppSettings::getInstance();

        // 2. Create Audio Engine
        audioEngine = std::make_unique<AudioEngine>();

        // 2b. Restore scene memory & preset library + first-start modes / v1.2 migration (skipped in snapshot / isolated mode)
        if (!isSnapshotMode && !isolatedModeActive)
        {
            SceneManager::getInstance().loadFromFile(SceneManager::getDefaultFile());
            audioEngine->getPresetManager().initializeLibraryOnDisk(
                PresetManager::getDefaultLibraryDirectory(),
                SceneManager::getDefaultFile());
        }

        // 3. Create and initialise Audio Device Manager (deterministic reference device in snapshot / isolated mode)
        deviceManager = std::make_unique<AudioDeviceManager>();
        if (isSnapshotMode || isolatedModeActive)
        {
            deviceManager->initializeForSnapshot();
        }
        else
        {
            const auto savedDeviceXml = settings.getAudioDeviceSetupXml();
            deviceManager->initialize(2, 2, savedDeviceXml.get());
            deviceManager->getJuceManager().addChangeListener(this);

            // 4. Initialize Multi-Device Manager for Windows Audio streams
            MultiDeviceManager::getInstance().initialize(deviceManager->getJuceManager());
        }

        // 5. Auto-scan VST3 plugins in the background (skipped in snapshot / isolated mode)
        if (!isSnapshotMode && !isolatedModeActive)
            PluginManager::getInstance().startBackgroundAutoScan();

        // 6. Register audio engine as the real-time device callback
        if (!isSnapshotMode && !isolatedModeActive)
            deviceManager->addAudioCallback(audioEngine.get());

        // 6b. Optional initial session load via CLI
        if (!isSnapshotMode && loadSessionArg.isNotEmpty())
        {
            const juce::File sessionFile(loadSessionArg);
            if (sessionFile.existsAsFile())
                SessionManager::loadSessionFromFile(sessionFile, *audioEngine, *deviceManager);
        }

        // 7. Create and start DSD Control Server for remote control surfaces (skipped in isolated mode)
        const int serverPort = settings.getRemoteServerPort();
        controlServer = std::make_unique<control::ControlServer>(*audioEngine, serverPort);

        if (!isSnapshotMode && !isolatedModeActive)
        {
            const auto tlsHost = control::ControlServer::sanitizeBindInterface(
                settings.getRemoteServerBindInterface().trim().toStdString());
            const auto tlsDir = control::TlsIdentityManager::getDefaultTlsDirectory();
            controlServer->ensureTlsIdentity(tlsDir, tlsHost);
            controlServer->getClientManager().setPairedDevicesFile(
                tlsDir.getParentDirectory().getChildFile("paired_devices.json"));
        }

        if (!isolatedModeActive && (isSnapshotMode || settings.getStartRemoteServerAuto()))
        {
            std::string bindHost = isSnapshotMode
                ? std::string("127.0.0.1")
                : control::ControlServer::sanitizeBindInterface(
                      settings.getRemoteServerBindInterface().trim().toStdString());
            const bool useWss = !isSnapshotMode && settings.getRemoteServerUseTls();
            if (isSnapshotMode)
                controlServer->getClientManager().setActivePairingCodeForSnapshot("SNAPSHOT-QR-00");
            bool started = controlServer->start(serverPort, bindHost, useWss);
            if (!started && bindHost != "127.0.0.1")
                started = controlServer->start(serverPort, "127.0.0.1", false);
            if (!started)
            {
                DBG("[DSDApplication] Warning: Remote Control Server failed to bind to port " << serverPort);
            }
        }

        // 8. Create Main GUI Window
        mainWindow = std::make_unique<MainWindow>(getApplicationName(), *deviceManager, *audioEngine, controlServer.get());

        // 9. Initialize System Tray Integration
        systemTray = std::make_unique<DSDSystemTray>(*mainWindow, controlServer.get());

        // 9b. Autosave + crash recovery setup (ARCHIVE section 10, skipped in --snapshot)
        if (!isSnapshotMode)
        {
            const juce::File autosaveDir = autosaveDirArg.isNotEmpty()
                ? juce::File(autosaveDirArg)
                : AutosaveManager::getDefaultDirectory();
            autosaveManager = std::make_unique<AutosaveManager>(autosaveDir);

            const bool hasRecovery = autosaveManager->stageRecoveryIfNeeded();
            autosaveManager->markSessionStarted();

            if (hasRecovery)
            {
                if (recoveryArg == "restore")
                {
                    applyRecoveredSession();
                    startTimer(autosaveIntervalMs);
                }
                else if (recoveryArg == "discard")
                {
                    autosaveManager->discardStagedRecovery();
                    startTimer(autosaveIntervalMs);
                }
                else
                {
                    auto aliveToken = appAlive;
                    juce::MessageManager::callAsync([this, aliveToken]()
                    {
                        if (!aliveToken->load(std::memory_order_acquire) || autosaveManager == nullptr)
                            return;

                        juce::AlertWindow::showOkCancelBox(
                            juce::MessageBoxIconType::QuestionIcon,
                            "Recover Unsaved Session",
                            "DSD Mixer did not shut down cleanly on the previous run. Restore the autosaved session?",
                            "Restore",
                            "Discard",
                            mainWindow.get(),
                            juce::ModalCallbackFunction::create([this, aliveToken](int result)
                            {
                                if (!aliveToken->load(std::memory_order_acquire) || autosaveManager == nullptr)
                                    return;
                                if (result == 1)
                                    applyRecoveredSession();
                                else
                                    autosaveManager->discardStagedRecovery();
                                startTimer(autosaveIntervalMs);
                            }));
                    });
                }
            }
            else
            {
                startTimer(autosaveIntervalMs);
            }
        }

        // Smoke-test mode: `--quit-after=<seconds>` runs normally (message loop,
        // audio device, timers) and then quits through the normal shutdown path.
        if (commandLine.contains("--quit-after="))
        {
            const int seconds = commandLine.fromFirstOccurrenceOf("--quit-after=", false, false).getIntValue();
            juce::Timer::callAfterDelay(juce::jmax(1, seconds) * 1000, []()
            {
                if (auto* app = juce::JUCEApplication::getInstance())
                    app->systemRequestedQuit();
            });
        }

        // Developer snapshot mode: `--snapshot=<folder>` renders the full UI gallery
        // (relative or absolute path) and quits. Normal launches write nothing.
        if (isSnapshotMode)
        {
            bool ok = false;
            if (mainWindow != nullptr && systemTray != nullptr)
            {
                if (auto* mainView = dynamic_cast<MainView*>(mainWindow->getContentComponent()))
                {
                    ok = SnapshotGallery::renderAll(
                        snapshotOutDir,
                        *mainView,
                        mainView->getTopBar(),
                        *systemTray,
                        *deviceManager,
                        *audioEngine,
                        controlServer.get());
                }
            }

            if (!ok)
                setApplicationReturnValue(1);

            juce::JUCEApplication::getInstance()->systemRequestedQuit();
            return;
        }
    }

    void DSDApplication::applyRecoveredSession()
    {
        if (autosaveManager == nullptr || audioEngine == nullptr || deviceManager == nullptr)
            return;

        if (autosaveManager->restoreStagedRecovery(*audioEngine, *deviceManager))
        {
            if (mainWindow != nullptr)
            {
                if (auto* mv = dynamic_cast<MainView*>(mainWindow->getContentComponent()))
                    mv->updateAllUI();
            }
            autosaveManager->saveAutosaveNow(*audioEngine, *deviceManager);
        }
    }

    void DSDApplication::timerCallback()
    {
        if (autosaveManager != nullptr && audioEngine != nullptr && deviceManager != nullptr)
            autosaveManager->saveAutosaveNow(*audioEngine, *deviceManager);
    }

    void DSDApplication::shutdown()
    {
        appAlive->store(false, std::memory_order_release);
        stopTimer();

        if (autosaveManager != nullptr)
        {
            autosaveManager->markCleanShutdown();
            autosaveManager.reset();
        }

        systemTray.reset();
        // Destroy MainWindow (and its MainView) before controlServer/deviceManager/audioEngine
        // because ~MainView unregisters from ControlServer::getStateObserver() and references them.
        mainWindow.reset();

        if (controlServer != nullptr)
        {
            controlServer->stop();
            controlServer.reset();
        }

        MultiDeviceManager::getInstance().shutdown();

        if (deviceManager != nullptr)
        {
            deviceManager->getJuceManager().removeChangeListener(this);
            if (!snapshotModeActive && !isolatedModeActive)
            {
                if (auto deviceXml = deviceManager->createStateXml())
                    AppSettings::getInstance().setAudioDeviceSetupXml(*deviceXml);
            }
            if (audioEngine != nullptr)
                deviceManager->removeAudioCallback(audioEngine.get());
        }

        deviceManager.reset();
        audioEngine.reset();

        // Release JUCE objects held by static singletons while JUCE is still alive.
        AppSettings::getInstance().shutdown();
    }

    void DSDApplication::changeListenerCallback(juce::ChangeBroadcaster* source)
    {
        if (!snapshotModeActive && !isolatedModeActive
            && deviceManager != nullptr && source == &deviceManager->getJuceManager())
        {
            if (auto deviceXml = deviceManager->createStateXml())
                AppSettings::getInstance().setAudioDeviceSetupXml(*deviceXml);
        }
    }

    void DSDApplication::systemRequestedQuit()
    {
        quit();
    }

    void DSDApplication::anotherInstanceStarted(const juce::String& /*commandLine*/)
    {
    }
} // namespace dsd
