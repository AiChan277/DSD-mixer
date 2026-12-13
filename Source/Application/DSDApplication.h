#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include "Control/ControlServer.h"
#include "UI/MainWindow.h"
#include "UI/DSDSystemTray.h"
#include <memory>

namespace dsd
{
    class DSDApplication : public juce::JUCEApplication,
                           private juce::ChangeListener
    {
    public:
        DSDApplication() = default;
        ~DSDApplication() override = default;

        const juce::String getApplicationName() override       { return "DSD Mixer"; }
        const juce::String getApplicationVersion() override    { return "0.1.0"; }
        bool moreThanOneInstanceAllowed() override             { return false; }

        void initialise(const juce::String& commandLine) override;
        void shutdown() override;

        void systemRequestedQuit() override;
        void anotherInstanceStarted(const juce::String& commandLine) override;

    private:
        void changeListenerCallback(juce::ChangeBroadcaster* source) override;

        bool snapshotModeActive{false};
        std::unique_ptr<AudioEngine> audioEngine;
        std::unique_ptr<AudioDeviceManager> deviceManager;
        std::unique_ptr<control::ControlServer> controlServer;
        std::unique_ptr<MainWindow> mainWindow;
        std::unique_ptr<DSDSystemTray> systemTray;
    };
} // namespace dsd
