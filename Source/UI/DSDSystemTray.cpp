#include "UI/DSDSystemTray.h"
#include "UI/DSDTokens.h"
#include "UI/MainWindow.h"
#include "Application/UiSupervisor.h"
#include "Audio/AudioEngine.h"
#include "Channel/AudioChannel.h"
#include "Channel/ChannelManager.h"
#include "Control/ControlServer.h"
#include "Params/ParamStore.h"
#include "Params/SnapshotEngine.h"
#include "Session/AppSettings.h"
#include "Session/PresetManager.h"
#include <BinaryData.h>
#include <algorithm>
#include <sstream>

namespace dsd
{
    namespace
    {
        juce::Image makeTrayIconBadgeVariant(const juce::Image& baseIcon,
                                             bool withBadge,
                                             uint32_t badgeArgb)
        {
            constexpr int kSize = 32;
            juce::Image img(juce::Image::ARGB, kSize, kSize, true);
            juce::Graphics g(img);

            if (baseIcon.isValid())
            {
                g.drawImageWithin(baseIcon, 0, 0, kSize, kSize, juce::RectanglePlacement::centred);
            }
            else
            {
                g.setColour(tokens::colour(tokens::shell::accent));
                g.fillRoundedRectangle(2.0f, 2.0f, static_cast<float>(kSize - 4), static_cast<float>(kSize - 4), 4.0f);
            }

            if (withBadge)
            {
                constexpr float cx = 24.0f;
                constexpr float cy = 24.0f;
                constexpr float outerR = 7.0f;
                constexpr float innerR = 5.0f;
                g.setColour(tokens::colour(tokens::shell::bg_base));
                g.fillEllipse(cx - outerR, cy - outerR, outerR * 2.0f, outerR * 2.0f);
                g.setColour(tokens::colour(badgeArgb));
                g.fillEllipse(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);
            }

            return img;
        }
    } // namespace

    DSDSystemTray::DSDSystemTray(control::ControlServer* server,
                                 std::function<MainWindow*()> getWindowFn,
                                 std::function<MainWindow*()> openOrCreateWindowFn,
                                 bool remoteOnly)
        : controlServerRef(server),
          getWindowFn_(std::move(getWindowFn)),
          openOrCreateWindowFn_(std::move(openOrCreateWindowFn)),
          remoteOnlyMode(remoteOnly)
    {
        buildIconVariants();
        applyAlarmIcon(TrayAlarmState::Normal);
        setIconTooltip(buildStatusTooltip());
        startTimer(2000);
    }

    DSDSystemTray::DSDSystemTray(MainWindow& window, control::ControlServer* server)
        : DSDSystemTray(
              server,
              [&window]() -> MainWindow* { return &window; },
              [&window]() -> MainWindow*
              {
                  window.setVisible(true);
                  window.toFront(true);
                  return &window;
              },
              false)
    {
    }

    DSDSystemTray::~DSDSystemTray()
    {
        stopTimer();
    }

    void DSDSystemTray::buildIconVariants()
    {
        const auto baseIcon = juce::ImageCache::getFromMemory(BinaryData::LOGO_png, BinaryData::LOGO_pngSize);
        normalIcon_ = makeTrayIconBadgeVariant(baseIcon, false, 0);
        warningIcon_ = makeTrayIconBadgeVariant(baseIcon, true, tokens::shell::state_warn);
        alarmIcon_ = makeTrayIconBadgeVariant(baseIcon, true, tokens::shell::state_alarm);
    }

    juce::Image DSDSystemTray::getIconForState(TrayAlarmState state) const
    {
        switch (state)
        {
            case TrayAlarmState::Warning: return warningIcon_;
            case TrayAlarmState::Alarm:   return alarmIcon_;
            case TrayAlarmState::Normal:
            default:                      return normalIcon_;
        }
    }

    void DSDSystemTray::applyAlarmIcon(TrayAlarmState state)
    {
        currentAlarmState_ = state;
        const auto icon = getIconForState(state);
        if (icon.isValid())
            setIconImage(icon, icon);
    }

    void DSDSystemTray::setAudioEngine(AudioEngine* engine)
    {
        audioEngineRef = engine;
        refreshStatusFromEngineAndSupervisor();
    }

    void DSDSystemTray::setUiSupervisor(UiSupervisor* supervisor)
    {
        uiSupervisorRef = supervisor;
        refreshStatusFromEngineAndSupervisor();
    }

    void DSDSystemTray::refreshStatusFromSupervisor()
    {
        refreshStatusFromEngineAndSupervisor();
    }

    TrayAlarmState DSDSystemTray::computeAlarmState() const
    {
        if (alarmOverrideForTest_.has_value())
            return *alarmOverrideForTest_;

        if (uiSupervisorRef != nullptr && uiSupervisorRef->getState() == UiSupervisor::State::VersionMismatch)
            return TrayAlarmState::Alarm;

        if (audioEngineRef != nullptr)
        {
            if (audioEngineRef->getAlarmMonitor().hasAnyAlarm())
                return TrayAlarmState::Alarm;

            const auto& stats = audioEngineRef->getPerformanceStats();
            if (stats.isGlitching.load(std::memory_order_relaxed))
                return TrayAlarmState::Alarm;

            const auto& chMgr = audioEngineRef->getChannelManager();
            for (int i = 0; i < chMgr.getNumChannels(); ++i)
            {
                if (const auto* ch = chMgr.getChannel(i); ch != nullptr && ch->hasAnyStageClipped())
                    return TrayAlarmState::Alarm;
            }

            if (stats.currentLoadPercent.load(std::memory_order_relaxed) >= 75.0f)
                return TrayAlarmState::Warning;
        }

        if (uiSupervisorRef != nullptr)
        {
            const auto st = uiSupervisorRef->getState();
            if (st == UiSupervisor::State::RemoteOnlyFallback || st == UiSupervisor::State::BackoffWaiting)
                return TrayAlarmState::Warning;
        }

        return TrayAlarmState::Normal;
    }

    juce::String DSDSystemTray::buildStatusTooltip() const
    {
        juce::String tip = "DSD Mixer";

        if (uiSupervisorRef != nullptr)
        {
            switch (uiSupervisorRef->getState())
            {
                case UiSupervisor::State::VersionMismatch:
                    tip += " [UI Version Mismatch]";
                    break;
                case UiSupervisor::State::RemoteOnlyFallback:
                    tip += " [Remote-Only Fallback]";
                    break;
                case UiSupervisor::State::BackoffWaiting:
                    tip += " [Restarting UI]";
                    break;
                default:
                    if (remoteOnlyMode)
                        tip += " [Remote-Only]";
                    break;
            }
        }
        else if (remoteOnlyMode)
        {
            tip += " [Remote-Only]";
        }

        const bool isLive = (liveStateQueryFn_ && liveStateQueryFn_());
        const bool isRec = (recordingStateQueryFn_ && recordingStateQueryFn_());
        if (isLive)
            tip += " [LIVE]";
        if (isRec)
            tip += " [REC]";
        if ((surfaceLockQueryFn_ && surfaceLockQueryFn_())
            || (audioEngineRef != nullptr && audioEngineRef->isSurfaceLocked()))
            tip += " [LOCK]";

        if (audioEngineRef != nullptr)
        {
            const auto& pm = audioEngineRef->getPresetManager();
            const auto activeId = pm.getActivePresetId();
            juce::String presetName = "None";
            if (!activeId.empty())
            {
                if (const auto rec = pm.findPresetById(activeId))
                    presetName = juce::String(rec->name);
                else
                    presetName = juce::String(activeId);
                if (pm.isActivePresetModified())
                    presetName += "*";
            }

            const float dspPct = audioEngineRef->getPerformanceStats().currentLoadPercent.load(std::memory_order_relaxed);
            tip += " | Preset: " + presetName + " | DSP: " + juce::String(dspPct, 1) + "%";
            const uint32_t alarmMask = audioEngineRef->getAlarmMonitor().getActiveMask();
            if (alarmMask != 0u)
            {
                juce::String names;
                for (const auto& id : AlarmMonitor::maskToIds(alarmMask))
                {
                    if (!names.isEmpty()) names += ",";
                    names += juce::String(id);
                }
                tip += " | ALARM: " + names;
            }
        }

        if (controlServerRef != nullptr)
        {
            const int clients = controlServerRef->getAuthenticatedClientCount();
            tip += " | Clients: " + juce::String(clients);
        }

        if (tip.length() > 124)
            tip = tip.substring(0, 121) + "...";
        return tip;
    }

    void DSDSystemTray::refreshStatusFromEngineAndSupervisor()
    {
        setIconTooltip(buildStatusTooltip());
        const auto nextAlarm = computeAlarmState();
        if (nextAlarm != currentAlarmState_)
            applyAlarmIcon(nextAlarm);
    }

    void DSDSystemTray::timerCallback()
    {
        refreshStatusFromEngineAndSupervisor();
    }

    void DSDSystemTray::notifyMinimizedToTray(bool suppressOsBubbleForTest)
    {
        auto& settings = AppSettings::getInstance();
        if (settings.getHasShownTrayMinimizeHint())
            return;

        settings.setHasShownTrayMinimizeHint(true);
        ++minimizeNotificationsShownForTest_;

        if (!suppressOsBubbleForTest)
        {
            showInfoBubble(
                "DSD Mixer keeps running",
                "Audio processing and remote servers stay active in the tray. Right-click this icon and choose Exit DSD Mixer to close.");
        }
    }

    void DSDSystemTray::openOrFocusUi()
    {
        if (uiSupervisorRef != nullptr && uiSupervisorRef->isSupervisingRustUi()
            && (getWindowFn_ == nullptr || getWindowFn_() == nullptr))
        {
            uiSupervisorRef->requestOpenUi();
            refreshStatusFromEngineAndSupervisor();
            return;
        }

        if (openOrCreateWindowFn_)
        {
            if (auto* w = openOrCreateWindowFn_())
            {
                w->setVisible(true);
                w->toFront(true);
            }
        }
    }

    void DSDSystemTray::mouseDoubleClick(const juce::MouseEvent& /*e*/)
    {
        openOrFocusUi();
    }

    void DSDSystemTray::mouseDown(const juce::MouseEvent& e)
    {
        if (e.mods.isPopupMenu() || e.mods.isRightButtonDown())
        {
            showContextMenu();
            return;
        }

        if (e.mods.isLeftButtonDown())
            openOrFocusUi();
    }

    int DSDSystemTray::resolvePrimaryMicChannelIndex() const
    {
        if (audioEngineRef == nullptr)
            return 0;

        const auto micChannels = audioEngineRef->getPresetManager().getChannelsForRole(ChannelRole::MainMic);
        const int totalCh = audioEngineRef->getChannelManager().getNumChannels();
        for (int chIdx : micChannels)
        {
            if (chIdx >= 0 && chIdx < totalCh)
                return chIdx;
        }
        return 0;
    }

    bool DSDSystemTray::isMainMicMuted() const
    {
        if (audioEngineRef == nullptr)
            return false;

        const int chIdx = resolvePrimaryMicChannelIndex();
        if (const auto* ch = audioEngineRef->getChannelManager().getChannel(chIdx))
            return ch->getMute();
        return false;
    }

    void DSDSystemTray::toggleMainMicMute()
    {
        if (audioEngineRef == nullptr)
            return;

        const int chIdx = resolvePrimaryMicChannelIndex();
        auto* ch = audioEngineRef->getChannelManager().getChannel(chIdx);
        if (ch == nullptr)
            return;

        const bool nextMuted = !ch->getMute();
        const std::string paramId = "ch." + std::to_string(chIdx + 1) + ".mute";
        auto& store = audioEngineRef->getParamStore();
        if (const auto pIdx = store.findIndex(paramId))
        {
            if (audioEngineRef->isAudioCallbackActive())
                audioEngineRef->getSnapshotEngine().enqueueParamWrite(*pIdx, nextMuted ? 1.0f : 0.0f, -1.0f, 0, 0, ParamWriteSource::UI);
            else
                store.setFloat(*pIdx, nextMuted ? 1.0f : 0.0f, ParamWriteSource::UI);
        }
        else
        {
            ch->setMute(nextMuted);
        }

        refreshStatusFromEngineAndSupervisor();
    }

    juce::PopupMenu DSDSystemTray::buildContextMenu() const
    {
        juce::PopupMenu menu;
        lastBuiltPresetIds_.clear();

        auto* win = getWindowFn_ ? getWindowFn_() : nullptr;
        const bool isWindowVisible = (win != nullptr && win->isVisible());
        const bool supervisingRust = (uiSupervisorRef != nullptr && uiSupervisorRef->isSupervisingRustUi());
        const auto supState = supervisingRust ? uiSupervisorRef->getState() : UiSupervisor::State::Stopped;
        const bool fallbackRemoteOnly = (supState == UiSupervisor::State::RemoteOnlyFallback);

        menu.addItem(1, isWindowVisible ? "Hide DSD Mixer" : "Open UI");
        if (supervisingRust)
            menu.addItem(10, "Restart UI");

        if (supState == UiSupervisor::State::VersionMismatch)
            menu.addItem(102, "UI version mismatch", false, false);
        else if ((remoteOnlyMode || fallbackRemoteOnly) && win == nullptr)
            menu.addItem(101, "Mode: Remote-Only Engine", false, false);

        menu.addSeparator();

        // TR-4: Presets submenu (built-in modes + user presets, active ticked)
        if (audioEngineRef != nullptr)
        {
            juce::PopupMenu presetsMenu;
            const auto& pm = audioEngineRef->getPresetManager();
            const auto presets = pm.listPresets();
            const std::string activeId = pm.getActivePresetId();

            for (size_t i = 0; i < presets.size(); ++i)
            {
                const auto& p = presets[i];
                const int itemId = 200 + static_cast<int>(i);
                lastBuiltPresetIds_.push_back(p.id);
                const bool isActive = (p.id == activeId);
                juce::String label(p.name);
                if (isActive && pm.isActivePresetModified())
                    label += " *";
                presetsMenu.addItem(itemId, label, true, isActive);
            }
            if (presets.empty())
                presetsMenu.addItem(199, "No presets available", false, false);

            menu.addSubMenu("Presets", presetsMenu);

            menu.addItem(11, "Mute Main Mic", true, isMainMicMuted());
            if (brbToggleFn_)
                menu.addItem(12, "BRB", true, brbActiveQueryFn_ && brbActiveQueryFn_());
            else
                menu.addItem(12, "BRB (M7-13)", false, false);

            if (talkbackToggleFn_)
                menu.addItem(13, "Talkback", true, talkbackActiveQueryFn_ && talkbackActiveQueryFn_());
            else
                menu.addItem(13, "Talkback (M6-04)", false, false);

            if (recordToggleFn_)
                menu.addItem(14, (recordingStateQueryFn_ && recordingStateQueryFn_()) ? "Record Stop" : "Record Start",
                             true, (recordingStateQueryFn_ && recordingStateQueryFn_()));
            else
                menu.addItem(14, "Record Start (M6-07)", false, false);

            const bool isLocked = (surfaceLockQueryFn_ && surfaceLockQueryFn_())
                                  || (audioEngineRef != nullptr && audioEngineRef->isSurfaceLocked());
            menu.addItem(15, isLocked ? "Unlock Surface (Ctrl+L)" : "Lock Surface (Ctrl+L)", true, isLocked);

            menu.addSeparator();
        }

        // Remote Server Status & Controls
        if (controlServerRef != nullptr)
        {
            const bool isRunning = controlServerRef->isRunning();
            const int port = controlServerRef->getPort();
            const int authClients = controlServerRef->getAuthenticatedClientCount();

            juce::String statusStr = "Remote Server: ";
            if (isRunning)
                statusStr += "Running (Port " + juce::String(port) + ", " + juce::String(authClients) + " client" + (authClients == 1 ? "" : "s") + ")";
            else
                statusStr += "Stopped";

            menu.addItem(100, statusStr, false, false);
            if (isRunning && (remoteOnlyMode || fallbackRemoteOnly))
            {
                const auto scheme = controlServerRef->isTlsEnabled() ? "https://" : "http://";
                auto host = juce::String(controlServerRef->getBoundHost());
                if (host.isEmpty() || host == "0.0.0.0")
                    host = "127.0.0.1";
                menu.addItem(103, "Web Client: " + juce::String(scheme) + host + ":" + juce::String(port), false, false);
            }

            if (isRunning)
                menu.addItem(2, "Stop Remote Server");
            else
                menu.addItem(3, "Start Remote Server");
        }

        menu.addSeparator();

        const bool minimizeToTray = AppSettings::getInstance().getMinimizeToTray();
        menu.addItem(4, "Minimize to Tray on Close", true, minimizeToTray);

        menu.addSeparator();
        menu.addItem(99, "Exit DSD Mixer");

        return menu;
    }

    bool DSDSystemTray::shouldConfirmBeforeExit() const
    {
        if (liveStateQueryFn_ && liveStateQueryFn_())
            return true;
        if (recordingStateQueryFn_ && recordingStateQueryFn_())
            return true;
        if (controlServerRef != nullptr && controlServerRef->getAuthenticatedClientCount() > 0)
            return true;
        return false;
    }

    juce::String DSDSystemTray::buildExitConfirmationMessage() const
    {
        juce::StringArray reasons;
        if (liveStateQueryFn_ && liveStateQueryFn_())
            reasons.add("LIVE mode is active");
        if (recordingStateQueryFn_ && recordingStateQueryFn_())
            reasons.add("recording is in progress");
        if (controlServerRef != nullptr)
        {
            const int n = controlServerRef->getAuthenticatedClientCount();
            if (n > 0)
                reasons.add(juce::String(n) + " remote client" + (n == 1 ? " is" : "s are") + " connected");
        }
        return "DSD Mixer is currently active (" + reasons.joinIntoString(", ") + "). Exit and stop audio anyway?";
    }

    void DSDSystemTray::triggerQuit() const
    {
        if (quitActionForTest_)
        {
            quitActionForTest_();
            return;
        }
        if (auto* app = juce::JUCEApplicationBase::getInstance())
            app->systemRequestedQuit();
    }

    void DSDSystemTray::requestExitWithConfirmation()
    {
        if (!shouldConfirmBeforeExit())
        {
            triggerQuit();
            return;
        }

        const auto msg = buildExitConfirmationMessage();
        if (exitConfirmPromptForTest_)
        {
            if (exitConfirmPromptForTest_(msg))
                triggerQuit();
            return;
        }

        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Confirm Exit - DSD Mixer",
            msg,
            "Exit DSD Mixer",
            "Cancel",
            nullptr,
            juce::ModalCallbackFunction::create([this](int choice)
            {
                if (choice == 1)
                    triggerQuit();
            }));
    }

    void DSDSystemTray::handleMenuResult(int result)
    {
        if (result == 1)
        {
            auto* win = getWindowFn_ ? getWindowFn_() : nullptr;
            if (win == nullptr)
            {
                openOrFocusUi();
            }
            else
            {
                const bool vis = win->isVisible();
                win->setVisible(!vis);
                if (!vis)
                    win->toFront(true);
            }
        }
        else if (result == 10)
        {
            if (uiSupervisorRef != nullptr)
            {
                uiSupervisorRef->requestRestartUi();
                refreshStatusFromEngineAndSupervisor();
            }
        }
        else if (result == 11)
        {
            toggleMainMicMute();
        }
        else if (result == 12 && brbToggleFn_)
        {
            brbToggleFn_();
        }
        else if (result == 13 && talkbackToggleFn_)
        {
            talkbackToggleFn_();
        }
        else if (result == 14 && recordToggleFn_)
        {
            recordToggleFn_();
        }
        else if (result == 15)
        {
            if (surfaceLockToggleFn_)
            {
                surfaceLockToggleFn_();
            }
            else if (audioEngineRef != nullptr)
            {
                const bool next = !audioEngineRef->isSurfaceLocked();
                audioEngineRef->getParamStore().setBoolById("sys.surface.locked", next, ParamWriteSource::UI);
            }
            refreshStatusFromEngineAndSupervisor();
        }
        else if (result >= 200 && audioEngineRef != nullptr)
        {
            const size_t idx = static_cast<size_t>(result - 200);
            if (idx < lastBuiltPresetIds_.size())
            {
                audioEngineRef->getPresetManager().recallPresetById(
                    lastBuiltPresetIds_[idx], 0, 0, ParamWriteSource::Snapshot);
                refreshStatusFromEngineAndSupervisor();
            }
        }
        else if (result == 2)
        {
            if (controlServerRef != nullptr)
            {
                controlServerRef->stop();
                refreshStatusFromEngineAndSupervisor();
            }
        }
        else if (result == 3)
        {
            if (controlServerRef != nullptr)
            {
                const int p = AppSettings::getInstance().getRemoteServerPort();
                controlServerRef->start(p, "0.0.0.0");
                refreshStatusFromEngineAndSupervisor();
            }
        }
        else if (result == 4)
        {
            const bool cur = AppSettings::getInstance().getMinimizeToTray();
            AppSettings::getInstance().setMinimizeToTray(!cur);
        }
        else if (result == 99)
        {
            requestExitWithConfirmation();
        }
    }

    void DSDSystemTray::showContextMenu()
    {
        auto menu = buildContextMenu();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
            [this](int result)
            {
                handleMenuResult(result);
            });
    }
} // namespace dsd
