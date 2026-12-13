#include "UI/MainWindow.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/WindowBounds.h"
#include "Session/AppSettings.h"
#include <BinaryData.h>

namespace dsd
{
    MainWindow::MainWindow(const juce::String& name, AudioDeviceManager& devManager, AudioEngine& audioEngine, control::ControlServer* controlServer)
        : DocumentWindow(name,
                         DSDLookAndFeel::getConsoleDarkBg(),
                         DocumentWindow::allButtons),
          audioEngine_(audioEngine)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new MainView(devManager, audioEngine, controlServer), true);

        auto icon = juce::ImageCache::getFromMemory(BinaryData::LOGO_png, BinaryData::LOGO_pngSize);
        if (icon.isValid())
            setIcon(icon);

        setResizable(true, true);
        setResizeLimits(1024, 600, 3840, 2160);
        centreWithSize(1360, 720);
        setVisible(true);
        WindowBounds::clampWindowToAnchorMonitor(*this, this, 1360, 720);
    }

    void MainWindow::closeButtonPressed()
    {
        if (AppSettings::getInstance().getMinimizeToTray())
        {
            setVisible(false);
            if (onMinimizedToTray_)
                onMinimizedToTray_();
        }
        else if (audioEngine_.isLiveState() || audioEngine_.getRecorder().isRecording())
        {
            const juce::String msg = audioEngine_.isLiveState()
                ? "LIVE mode is active. Closing DSD Mixer will interrupt live audio. Exit anyway?"
                : "A recording is currently in progress. Exit DSD Mixer anyway?";
            juce::AlertWindow::showOkCancelBox(
                juce::MessageBoxIconType::WarningIcon,
                "Confirm Exit - DSD Mixer",
                msg,
                "Exit DSD Mixer",
                "Cancel",
                this,
                juce::ModalCallbackFunction::create([](int choice)
                {
                    if (choice == 1)
                    {
                        if (auto* app = juce::JUCEApplication::getInstance())
                            app->systemRequestedQuit();
                    }
                }));
        }
        else
        {
            juce::JUCEApplication::getInstance()->systemRequestedQuit();
        }
    }
} // namespace dsd
