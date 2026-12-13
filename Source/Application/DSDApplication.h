#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include "Application/UiSupervisor.h"
#include "Control/ControlServer.h"
#include "Session/AutosaveManager.h"
#include "UI/MainWindow.h"
#include "UI/DSDSystemTray.h"
#include <atomic>
#include <memory>

namespace dsd
{
    class DSDApplication : public juce::JUCEApplication,
                           private juce::ChangeListener,
                           private juce::Timer
    {
    public:
        DSDApplication() = default;
        ~DSDApplication() override = default;

        const juce::String getApplicationName() override       { return "DSD Mixer"; }
        const juce::String getApplicationVersion() override    { return "0.1.0"; }
        bool moreThanOneInstanceAllowed() override             { return getCommandLineParameters().contains("--isolated"); }

        void initialise(const juce::String& commandLine) override;
        void shutdown() override;

        void systemRequestedQuit() override;
        void anotherInstanceStarted(const juce::String& commandLine) override;

    private:
        void changeListenerCallback(juce::ChangeBroadcaster* source) override;
        void timerCallback() override;
        void applyRecoveredSession();
        MainWindow* ensureMainWindowCreated();

        bool snapshotModeActive{false};
        bool isolatedModeActive{false};
        bool remoteOnlyModeActive{false};
        int autosaveIntervalMs{AutosaveManager::kDefaultIntervalMs};
        std::shared_ptr<std::atomic<bool>> appAlive{std::make_shared<std::atomic<bool>>(false)};
        std::unique_ptr<AutosaveManager> autosaveManager;
        std::unique_ptr<AudioEngine> audioEngine;
        std::unique_ptr<AudioDeviceManager> deviceManager;
        std::unique_ptr<control::ControlServer> controlServer;
        std::unique_ptr<UiSupervisor> uiSupervisor;
        std::unique_ptr<MainWindow> mainWindow;
        std::unique_ptr<DSDSystemTray> systemTray;
    };
} // namespace dsd
