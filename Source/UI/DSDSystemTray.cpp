#include "UI/DSDSystemTray.h"
#include "UI/MainWindow.h"
#include "Application/UiSupervisor.h"
#include "Control/ControlServer.h"
#include "Session/AppSettings.h"
#include <BinaryData.h>

namespace dsd
{
    DSDSystemTray::DSDSystemTray(control::ControlServer* server,
                                 std::function<MainWindow*()> getWindowFn,
                                 std::function<MainWindow*()> openOrCreateWindowFn,
                                 bool remoteOnly)
        : controlServerRef(server),
          getWindowFn_(std::move(getWindowFn)),
          openOrCreateWindowFn_(std::move(openOrCreateWindowFn)),
          remoteOnlyMode(remoteOnly)
    {
        auto icon = juce::ImageCache::getFromMemory(BinaryData::LOGO_png, BinaryData::LOGO_pngSize);
        if (icon.isValid())
            setIconImage(icon, icon);

        setIconTooltip(remoteOnlyMode
            ? "DSD Mixer - Remote-Only Engine"
            : "DSD Mixer - Digital Audio Mixing Engine");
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

    void DSDSystemTray::setUiSupervisor(UiSupervisor* supervisor)
    {
        uiSupervisorRef = supervisor;
        refreshStatusFromSupervisor();
    }

    void DSDSystemTray::refreshStatusFromSupervisor()
    {
        if (uiSupervisorRef == nullptr)
        {
            setIconTooltip(remoteOnlyMode
                ? "DSD Mixer - Remote-Only Engine"
                : "DSD Mixer - Digital Audio Mixing Engine");
            return;
        }

        switch (uiSupervisorRef->getState())
        {
            case UiSupervisor::State::VersionMismatch:
                setIconTooltip("DSD Mixer - UI version mismatch");
                break;
            case UiSupervisor::State::RemoteOnlyFallback:
                setIconTooltip("DSD Mixer - Remote-Only Engine (UI fallback)");
                break;
            case UiSupervisor::State::BackoffWaiting:
                setIconTooltip("DSD Mixer - Restarting UI...");
                break;
            default:
                setIconTooltip(remoteOnlyMode
                    ? "DSD Mixer - Remote-Only Engine"
                    : "DSD Mixer - Digital Audio Mixing Engine");
                break;
        }
    }

    void DSDSystemTray::mouseDoubleClick(const juce::MouseEvent& /*e*/)
    {
        if (uiSupervisorRef != nullptr && uiSupervisorRef->isSupervisingRustUi())
        {
            uiSupervisorRef->requestOpenUi();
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

    void DSDSystemTray::mouseDown(const juce::MouseEvent& e)
    {
        if (e.mods.isPopupMenu() || e.mods.isRightButtonDown())
        {
            showContextMenu();
        }
    }

    juce::PopupMenu DSDSystemTray::buildContextMenu() const
    {
        juce::PopupMenu menu;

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

        // Close behavior preference
        const bool minimizeToTray = AppSettings::getInstance().getMinimizeToTray();
        menu.addItem(4, "Minimize to Tray on Close", true, minimizeToTray);

        menu.addSeparator();
        menu.addItem(99, "Exit DSD Mixer");

        return menu;
    }

    void DSDSystemTray::showContextMenu()
    {
        auto menu = buildContextMenu();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
            [this](int result)
            {
                if (result == 1)
                {
                    if (uiSupervisorRef != nullptr && uiSupervisorRef->isSupervisingRustUi()
                        && (getWindowFn_ == nullptr || getWindowFn_() == nullptr))
                    {
                        uiSupervisorRef->requestOpenUi();
                        refreshStatusFromSupervisor();
                        return;
                    }
                    auto* win = getWindowFn_ ? getWindowFn_() : nullptr;
                    if (win == nullptr)
                    {
                        if (openOrCreateWindowFn_)
                        {
                            if (auto* created = openOrCreateWindowFn_())
                            {
                                created->setVisible(true);
                                created->toFront(true);
                            }
                        }
                    }
                    else
                    {
                        bool vis = win->isVisible();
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
                        refreshStatusFromSupervisor();
                    }
                }
                else if (result == 2)
                {
                    if (controlServerRef != nullptr)
                        controlServerRef->stop();
                }
                else if (result == 3)
                {
                    if (controlServerRef != nullptr)
                    {
                        int p = AppSettings::getInstance().getRemoteServerPort();
                        controlServerRef->start(p, "0.0.0.0");
                    }
                }
                else if (result == 4)
                {
                    bool cur = AppSettings::getInstance().getMinimizeToTray();
                    AppSettings::getInstance().setMinimizeToTray(!cur);
                }
                else if (result == 99)
                {
                    juce::JUCEApplication::getInstance()->systemRequestedQuit();
                }
            });
    }
} // namespace dsd
