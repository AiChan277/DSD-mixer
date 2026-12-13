#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dsd
{
    class AudioEngine;
    class MainWindow;
    class UiSupervisor;

    namespace control
    {
        class ControlServer;
    }

    enum class TrayAlarmState
    {
        Normal = 0,
        Warning,
        Alarm
    };

    class DSDSystemTray : public juce::SystemTrayIconComponent,
                          private juce::Timer
    {
    public:
        DSDSystemTray(control::ControlServer* server,
                      std::function<MainWindow*()> getWindowFn,
                      std::function<MainWindow*()> openOrCreateWindowFn,
                      bool remoteOnly = false);
        DSDSystemTray(MainWindow& window, control::ControlServer* server);
        ~DSDSystemTray() override;

        void setAudioEngine(AudioEngine* engine);
        void setUiSupervisor(UiSupervisor* supervisor);
        void refreshStatusFromSupervisor();
        void refreshStatusFromEngineAndSupervisor();

        // TR-1: Show first-close-to-tray hint once and persist via AppSettings.
        void notifyMinimizedToTray(bool suppressOsBubbleForTest = false);
        int getMinimizeNotificationsShownCountForTest() const noexcept { return minimizeNotificationsShownForTest_; }

        // TR-2: Opens or focuses either the supervised Rust UI or the legacy JUCE MainWindow.
        void openOrFocusUi();
        void mouseDown(const juce::MouseEvent& e) override;
        void mouseDoubleClick(const juce::MouseEvent& e) override;

        // TR-3: 2-second status tooltip summarizing preset, LIVE/REC, clients, DSP load.
        juce::String buildStatusTooltip() const;

        // TR-4: Right-click context menu & dispatcher.
        juce::PopupMenu buildContextMenu() const;
        void handleMenuResult(int result);

        // TR-5: Exit confirmation when LIVE, recording, or remote clients are connected.
        bool shouldConfirmBeforeExit() const;
        juce::String buildExitConfirmationMessage() const;
        void requestExitWithConfirmation();

        // TR-6: Three static icon variants (no animation).
        TrayAlarmState computeAlarmState() const;
        TrayAlarmState getCurrentAlarmState() const noexcept { return currentAlarmState_; }
        juce::Image getIconForState(TrayAlarmState state) const;

        // Hooks for M6 LIVE/REC integrations and deterministic tests.
        void setLiveStateQuery(std::function<bool()> fn) { liveStateQueryFn_ = std::move(fn); }
        void setRecordingStateQuery(std::function<bool()> fn) { recordingStateQueryFn_ = std::move(fn); }
        void setQuitActionForTest(std::function<void()> fn) { quitActionForTest_ = std::move(fn); }
        void setExitConfirmationPromptForTest(std::function<bool(const juce::String&)> fn) { exitConfirmPromptForTest_ = std::move(fn); }
        void setAlarmStateOverrideForTest(std::optional<TrayAlarmState> state) { alarmOverrideForTest_ = state; refreshStatusFromEngineAndSupervisor(); }
        void setBrbAction(std::function<bool()> queryFn, std::function<void()> toggleFn)
        {
            brbActiveQueryFn_ = std::move(queryFn);
            brbToggleFn_ = std::move(toggleFn);
        }
        void setTalkbackAction(std::function<bool()> queryFn, std::function<void()> toggleFn)
        {
            talkbackActiveQueryFn_ = std::move(queryFn);
            talkbackToggleFn_ = std::move(toggleFn);
        }
        void setRecordAction(std::function<void()> toggleFn) { recordToggleFn_ = std::move(toggleFn); }
        void setSurfaceLockAction(std::function<bool()> queryFn, std::function<void()> toggleFn)
        {
            surfaceLockQueryFn_ = std::move(queryFn);
            surfaceLockToggleFn_ = std::move(toggleFn);
        }

    private:
        void timerCallback() override;
        void showContextMenu();
        void buildIconVariants();
        void applyAlarmIcon(TrayAlarmState state);
        void triggerQuit() const;
        int resolvePrimaryMicChannelIndex() const;
        bool isMainMicMuted() const;
        void toggleMainMicMute();

        control::ControlServer* controlServerRef{nullptr};
        AudioEngine* audioEngineRef{nullptr};
        UiSupervisor* uiSupervisorRef{nullptr};
        std::function<MainWindow*()> getWindowFn_;
        std::function<MainWindow*()> openOrCreateWindowFn_;
        bool remoteOnlyMode{false};

        TrayAlarmState currentAlarmState_{TrayAlarmState::Normal};
        juce::Image normalIcon_;
        juce::Image warningIcon_;
        juce::Image alarmIcon_;

        int minimizeNotificationsShownForTest_{0};
        mutable std::vector<std::string> lastBuiltPresetIds_;

        std::function<bool()> liveStateQueryFn_;
        std::function<bool()> recordingStateQueryFn_;
        std::function<void()> quitActionForTest_;
        std::function<bool(const juce::String&)> exitConfirmPromptForTest_;
        std::optional<TrayAlarmState> alarmOverrideForTest_;

        std::function<bool()> brbActiveQueryFn_;
        std::function<void()> brbToggleFn_;
        std::function<bool()> talkbackActiveQueryFn_;
        std::function<void()> talkbackToggleFn_;
        std::function<void()> recordToggleFn_;
        std::function<bool()> surfaceLockQueryFn_;
        std::function<void()> surfaceLockToggleFn_;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DSDSystemTray)
    };
} // namespace dsd
