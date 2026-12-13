#include "Application/DSDApplication.h"
#include "Application/CrashReporter.h"
#include "Application/UiSupervisor.h"
#include "Audio/LoopbackLatencyMeasurer.h"
#include "Audio/MultiDeviceManager.h"
#include "Plugin/PluginManager.h"
#include "Session/AppSettings.h"
#include "Session/SessionManager.h"
#include "UI/MainView.h"
#include "UI/ChannelStrip.h"
#include "UI/DSDLookAndFeel.h"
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
        remoteOnlyModeActive = args.contains("--remote-only") && !isSnapshotMode;

        const bool measureLoopbackFlag = args.contains("--measure-loopback")
            || extractArgValue(args, "--measure-loopback=").isNotEmpty();
        if (measureLoopbackFlag)
        {
            const juce::String outPath = extractArgValue(args, "--measure-loopback=");
            const auto report = LoopbackLatencyMeasurer::measureAllBackends({ 64, 128, 256 }, DEFAULT_SAMPLE_RATE);
            const auto md = report.toMarkdownTable();
            const auto json = report.toJsonString();
            std::cout << md.toStdString() << std::flush;
            if (outPath.isNotEmpty())
            {
                juce::File f = juce::File::isAbsolutePath(outPath)
                    ? juce::File(outPath)
                    : juce::File::getCurrentWorkingDirectory().getChildFile(outPath);
                f.getParentDirectory().createDirectory();
                f.replaceWithText(outPath.endsWithIgnoreCase(".json") ? json : md);
            }
            MultiDeviceManager::getInstance().shutdown();
            quit();
            return;
        }

        const bool dumpStripGeometryFlag = args.contains("--dump-strip-geometry")
            || extractArgValue(args, "--dump-strip-geometry=").isNotEmpty();
        if (dumpStripGeometryFlag)
        {
            juce::String outPath = extractArgValue(args, "--dump-strip-geometry=");
            if (outPath.isEmpty())
                outPath = "ui/dsd-widgets/strip_geometry.toml";

            DSDLookAndFeel lnf;
            juce::LookAndFeel::setDefaultLookAndFeel(&lnf);
            juce::AudioDeviceManager dummyDevMgr;
            AudioChannel dummyCh(1, "MIC 01");
            ChannelStrip strip(dummyCh, dummyDevMgr, nullptr);
            strip.setSize(118, 640);
            strip.resized();

            const auto tomlText = strip.dumpGeometryToml();
            juce::File outFile = juce::File::isAbsolutePath(outPath)
                ? juce::File(outPath)
                : juce::File::getCurrentWorkingDirectory().getChildFile(outPath);
            outFile.getParentDirectory().createDirectory();
            const bool wrote = outFile.replaceWithText(tomlText);

            juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
            MultiDeviceManager::getInstance().shutdown();
            if (!wrote)
            {
                std::cerr << "[FAIL] Could not write strip geometry to " << outFile.getFullPathName().toStdString() << std::endl;
                setApplicationReturnValue(1);
            }
            else
            {
                std::cout << "[PASS] Wrote strip geometry to " << outFile.getFullPathName().toStdString() << std::endl;
            }
            quit();
            return;
        }

        const juce::String autosaveDirArg = extractArgValue(args, "--autosave-dir=");
        const juce::String intervalArg    = extractArgValue(args, "--autosave-interval-ms=");
        const juce::String loadSessionArg = extractArgValue(args, "--load-session=");
        const juce::String recoveryArg    = extractArgValue(args, "--recovery-action=").toLowerCase();
        const juce::String portArg        = extractArgValue(args, "--port=");
        const juce::String oscPortArg     = extractArgValue(args, "--osc-port=");
        const juce::String bindArg        = extractArgValue(args, "--bind=");
        const juce::String pinArg         = extractArgValue(args, "--pin=");
        const juce::String localPipeArg    = extractArgValue(args, "--local-pipe=");
        const juce::String telemetryShmArg = extractArgValue(args, "--telemetry-shm=");
        const bool forceLegacyJuceUi       = args.contains("--ui=juce");
        const juce::String uiExeArg        = extractArgValue(args, "--ui-exe=");
        const juce::String uiArgsArg       = extractArgValue(args, "--ui-args=");
        const bool startUiAutoFlag         = args.contains("--start-ui");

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

        // 7. Create and start DSD Control Server (and OSC in --remote-only)
        const int serverPort = portArg.isNotEmpty()
            ? juce::jlimit(1, 65535, portArg.getIntValue())
            : settings.getRemoteServerPort();
        controlServer = std::make_unique<control::ControlServer>(*audioEngine, serverPort);

        if (pinArg.isNotEmpty())
            controlServer->setPin(pinArg);

        if (!isSnapshotMode && !isolatedModeActive)
        {
            const auto tlsHost = control::ControlServer::sanitizeBindInterface(
                settings.getRemoteServerBindInterface().trim().toStdString());
            const auto tlsDir = control::TlsIdentityManager::getDefaultTlsDirectory();
            controlServer->ensureTlsIdentity(tlsDir, tlsHost);
            controlServer->getClientManager().setPairedDevicesFile(
                tlsDir.getParentDirectory().getChildFile("paired_devices.json"));
        }

        const bool shouldStartControlServer =
            (!isolatedModeActive && (isSnapshotMode || settings.getStartRemoteServerAuto() || remoteOnlyModeActive))
            || (remoteOnlyModeActive && (portArg.isNotEmpty() || oscPortArg.isNotEmpty()));

        if (shouldStartControlServer)
        {
            std::string bindHost = isSnapshotMode
                ? std::string("127.0.0.1")
                : (bindArg.isNotEmpty()
                       ? control::ControlServer::sanitizeBindInterface(bindArg.trim().toStdString())
                       : (isolatedModeActive
                              ? std::string("127.0.0.1")
                              : control::ControlServer::sanitizeBindInterface(
                                    settings.getRemoteServerBindInterface().trim().toStdString())));
            const bool useWss = !isSnapshotMode && !isolatedModeActive && settings.getRemoteServerUseTls();
            if (isSnapshotMode)
                controlServer->getClientManager().setActivePairingCodeForSnapshot("SNAPSHOT-QR-00");
            bool started = controlServer->start(serverPort, bindHost, useWss);
            if (!started && bindHost != "127.0.0.1")
                started = controlServer->start(serverPort, "127.0.0.1", false);
            if (!started)
            {
                DBG("[DSDApplication] Warning: Remote Control Server failed to bind to port " << serverPort);
            }

            if (remoteOnlyModeActive)
            {
                const int oscUdpPort = oscPortArg.isNotEmpty()
                    ? juce::jlimit(1, 65535, oscPortArg.getIntValue())
                    : control::OSC_DEFAULT_UDP_PORT;
                const int oscTcpPort = oscPortArg.isNotEmpty() ? -1 : control::OSC_DEFAULT_TCP_PORT;
                if (!controlServer->getOscServer().start(oscUdpPort, oscTcpPort, "127.0.0.1"))
                {
                    DBG("[DSDApplication] Warning: OSC Server failed to bind to port " << oscUdpPort);
                }
            }
        }

        // 7b. Start Local UI link + shared-memory telemetry publisher (ARCH 12.2, CTRL 4.7)
        std::string effectivePipeName;
        if (!isSnapshotMode)
        {
            std::string pipeOverride = localPipeArg.trim().toStdString();
            std::string shmOverride  = telemetryShmArg.trim().toStdString();
            if (isolatedModeActive)
            {
                const auto isoSuffix = "-iso-" + std::to_string(juce::Time::currentTimeMillis());
                if (pipeOverride.empty())
                    pipeOverride = control::buildCanonicalLocalPipeNameUtf8(isoSuffix);
                if (shmOverride.empty())
                    shmOverride = control::buildCanonicalTelemetryShmNameUtf8(isoSuffix);
            }
            if (controlServer->startLocalLink(pipeOverride, shmOverride))
            {
                if (auto* localLink = controlServer->getLocalLinkServer())
                {
                    effectivePipeName = localLink->getPipeName();
                    localLink->setQuitCallback([]() {
                        juce::MessageManager::callAsync([]() {
                            if (auto* app = juce::JUCEApplicationBase::getInstance())
                                app->systemRequestedQuit();
                        });
                    });

                    auto aliveToken = appAlive;
                    localLink->setProtocolMismatchCallback([this, aliveToken](int ver, const std::string& proto) {
                        juce::MessageManager::callAsync([this, aliveToken, ver, proto]() {
                            if (!aliveToken->load(std::memory_order_acquire))
                                return;
                            if (uiSupervisor != nullptr)
                                uiSupervisor->notifyProtocolVersionMismatch(ver, proto);
                            if (systemTray != nullptr)
                                systemTray->refreshStatusFromSupervisor();
                        });
                    });
                }
            }
        }

        // 8. Configure UI supervisor and create either supervised Rust UI or legacy JUCE window (ARCH 12.3/12.4)
        const juce::File uiExeFile = uiExeArg.isNotEmpty()
            ? juce::File(uiExeArg)
            : UiSupervisor::resolveDefaultUiExecutable();
        const bool rustUiAvailable = uiExeFile.existsAsFile();
        const bool launchRustUiNow = !isSnapshotMode
            && !forceLegacyJuceUi
            && !remoteOnlyModeActive
            && rustUiAvailable
            && (settings.getStartUi() || startUiAutoFlag);

        if (!isSnapshotMode && !forceLegacyJuceUi)
        {
            uiSupervisor = std::make_unique<UiSupervisor>();
            UiSupervisorConfig supCfg;
            supCfg.uiExecutable = uiExeFile;
            if (!effectivePipeName.empty())
                supCfg.extraArgs.add("--pipe=" + juce::String(effectivePipeName));
            if (uiArgsArg.isNotEmpty())
                supCfg.extraArgs.addTokens(uiArgsArg, true);
            uiSupervisor->configure(supCfg);

            auto aliveToken = appAlive;
            uiSupervisor->setEventCallback([](const UiSupervisorEvent& ev) {
                juce::Logger::writeToLog("[UiSupervisor] " + juce::String(ev.kind) + ": " + juce::String(ev.message));
            });
            uiSupervisor->setStateCallback([this, aliveToken](UiSupervisor::State) {
                juce::MessageManager::callAsync([this, aliveToken]() {
                    if (!aliveToken->load(std::memory_order_acquire))
                        return;
                    if (systemTray != nullptr)
                        systemTray->refreshStatusFromSupervisor();
                });
            });

            if (launchRustUiNow || (rustUiAvailable && remoteOnlyModeActive))
                uiSupervisor->start(launchRustUiNow);
        }

        if (!remoteOnlyModeActive && !launchRustUiNow)
            ensureMainWindowCreated();

        // 9. Initialize System Tray Integration (belongs to engine process; offers "Open UI", "Restart UI")
        systemTray = std::make_unique<DSDSystemTray>(
            controlServer.get(),
            [this]() -> MainWindow* { return mainWindow.get(); },
            [this]() -> MainWindow* { return ensureMainWindowCreated(); },
            remoteOnlyModeActive);
        systemTray->setAudioEngine(audioEngine.get());
        systemTray->setTalkbackAction(
            [this]() -> bool { return audioEngine != nullptr && audioEngine->getBusBank().isTalkbackEnabled(); },
            [this]() {
                if (audioEngine == nullptr)
                    return;
                const bool next = !audioEngine->getBusBank().isTalkbackEnabled();
                audioEngine->getParamStore().setBoolById("sys.talkback.on", next, ParamWriteSource::UI);
            });
        systemTray->setLiveStateQuery([this]() -> bool {
            return audioEngine != nullptr && audioEngine->isLiveState();
        });
        systemTray->setRecordingStateQuery([this]() -> bool {
            return audioEngine != nullptr && audioEngine->getRecorder().isRecording();
        });
        systemTray->setSurfaceLockAction(
            [this]() -> bool { return audioEngine != nullptr && audioEngine->isSurfaceLocked(); },
            [this]() {
                if (audioEngine == nullptr)
                    return;
                const bool next = !audioEngine->isSurfaceLocked();
                audioEngine->getParamStore().setBoolById("sys.surface.locked", next, ParamWriteSource::UI);
            });
        systemTray->setRecordAction([this]() {
            if (audioEngine == nullptr)
                return;
            auto& rec = audioEngine->getRecorder();
            if (rec.isRecording())
                rec.stopRecording();
            else
                rec.startRecording();
        });
        if (mainWindow != nullptr)
        {
            mainWindow->setMinimizedToTrayCallback([this]() {
                if (systemTray != nullptr)
                    systemTray->notifyMinimizedToTray(snapshotModeActive);
            });
        }
        if (uiSupervisor != nullptr)
            systemTray->setUiSupervisor(uiSupervisor.get());

        // 9b. Autosave + crash recovery setup (ARCHIVE section 10, skipped in --snapshot and pure --isolated)
        if (!isSnapshotMode && (!isolatedModeActive || autosaveDirArg.isNotEmpty()))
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

    MainWindow* DSDApplication::ensureMainWindowCreated()
    {
        if (mainWindow == nullptr && deviceManager != nullptr && audioEngine != nullptr)
        {
            mainWindow = std::make_unique<MainWindow>(
                getApplicationName(), *deviceManager, *audioEngine, controlServer.get());
            mainWindow->setMinimizedToTrayCallback([this]() {
                if (systemTray != nullptr)
                    systemTray->notifyMinimizedToTray(snapshotModeActive);
            });
        }
        return mainWindow.get();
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

        if (uiSupervisor != nullptr)
        {
            uiSupervisor->stop();
            uiSupervisor.reset();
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
