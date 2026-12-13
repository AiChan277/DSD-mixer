#include "Application/DSDApplication.h"
#include "Application/CrashReporter.h"
#include "Audio/MultiDeviceManager.h"
#include "Plugin/PluginManager.h"
#include "Session/AppSettings.h"
#include "UI/MainView.h"
#include "UI/SnapshotGallery.h"
#include "Session/SceneManager.h"
#include <BinaryData.h>

namespace dsd
{
    void DSDApplication::initialise(const juce::String& commandLine)
    {
        juce::File snapshotOutDir;
        const bool isSnapshotMode = SnapshotGallery::parseOutputDirectory(getCommandLineParameterArray(), snapshotOutDir);
        snapshotModeActive = isSnapshotMode;

        // 0. Crash reports go to %APPDATA%\DSDMixer\crashes
        installCrashReporter();

        // 1. Initialize application preferences
        auto& settings = AppSettings::getInstance();

        // 2. Create Audio Engine
        audioEngine = std::make_unique<AudioEngine>();

        // 2b. Restore scene memory saved by the previous run (skipped in snapshot mode for determinism)
        if (!isSnapshotMode)
            SceneManager::getInstance().loadFromFile(SceneManager::getDefaultFile());

        // 3. Create and initialise Audio Device Manager (deterministic reference device in snapshot mode)
        deviceManager = std::make_unique<AudioDeviceManager>();
        if (isSnapshotMode)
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

        // 5. Auto-scan VST3 plugins in the background (skipped in snapshot mode to avoid scan status races)
        if (!isSnapshotMode)
            PluginManager::getInstance().startBackgroundAutoScan();

        // 6. Register audio engine as the real-time device callback
        if (!isSnapshotMode)
            deviceManager->addAudioCallback(audioEngine.get());

        // 7. Create and start DSD Control Server for remote control surfaces (Samsung A9)
        const int serverPort = settings.getRemoteServerPort();
        controlServer = std::make_unique<control::ControlServer>(*audioEngine, serverPort);

        if (isSnapshotMode || settings.getStartRemoteServerAuto())
        {
            std::string bindHost = isSnapshotMode
                ? control::ControlServer::getDefaultLanBindAddress()
                : control::ControlServer::sanitizeBindInterface(
                      settings.getRemoteServerBindInterface().trim().toStdString());
            bool started = controlServer->start(serverPort, bindHost);
            if (!started && bindHost != "127.0.0.1")
                started = controlServer->start(serverPort, "127.0.0.1");
            if (!started)
            {
                DBG("[DSDApplication] Warning: Remote Control Server failed to bind to port " << serverPort);
            }
        }

        // 8. Create Main GUI Window
        mainWindow = std::make_unique<MainWindow>(getApplicationName(), *deviceManager, *audioEngine, controlServer.get());

        // 9. Initialize System Tray Integration
        systemTray = std::make_unique<DSDSystemTray>(*mainWindow, controlServer.get());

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

    void DSDApplication::shutdown()
    {
        systemTray.reset();

        if (controlServer != nullptr)
        {
            controlServer->stop();
            controlServer.reset();
        }

        MultiDeviceManager::getInstance().shutdown();

        if (deviceManager != nullptr)
        {
            deviceManager->getJuceManager().removeChangeListener(this);
            if (!snapshotModeActive)
            {
                if (auto deviceXml = deviceManager->createStateXml())
                    AppSettings::getInstance().setAudioDeviceSetupXml(*deviceXml);
            }
            if (audioEngine != nullptr)
                deviceManager->removeAudioCallback(audioEngine.get());
        }

        mainWindow.reset();
        deviceManager.reset();
        audioEngine.reset();

        // Release JUCE objects held by static singletons while JUCE is still alive.
        AppSettings::getInstance().shutdown();
    }

    void DSDApplication::changeListenerCallback(juce::ChangeBroadcaster* source)
    {
        if (!snapshotModeActive && deviceManager != nullptr && source == &deviceManager->getJuceManager())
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
