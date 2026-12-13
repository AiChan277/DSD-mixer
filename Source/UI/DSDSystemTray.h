#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>

namespace dsd
{
    namespace control
    {
        class ControlServer;
    }

    class MainWindow;

    class DSDSystemTray : public juce::SystemTrayIconComponent
    {
    public:
        DSDSystemTray(control::ControlServer* server,
                      std::function<MainWindow*()> getWindowFn,
                      std::function<MainWindow*()> openOrCreateWindowFn,
                      bool remoteOnly = false);
        DSDSystemTray(MainWindow& window, control::ControlServer* server);
        ~DSDSystemTray() override = default;

        void mouseDoubleClick(const juce::MouseEvent& e) override;
        void mouseDown(const juce::MouseEvent& e) override;
        juce::PopupMenu buildContextMenu() const;

    private:
        void showContextMenu();

        control::ControlServer* controlServerRef{nullptr};
        std::function<MainWindow*()> getWindowFn_;
        std::function<MainWindow*()> openOrCreateWindowFn_;
        bool remoteOnlyMode{false};

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DSDSystemTray)
    };
} // namespace dsd
