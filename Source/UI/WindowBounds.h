#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace dsd::WindowBounds
{
    struct ClampedWindowBounds
    {
        juce::Rectangle<int> clientBounds;
        juce::Rectangle<int> outerBounds;
    };

    /** Computes client and outer-frame window bounds centered on anchorScreenBounds
        and clamped so the entire outer frame (including native title bar) remains
        inside monitorWorkArea. */
    inline ClampedWindowBounds computeClampedBounds(
        const juce::Rectangle<int>& anchorScreenBounds,
        const juce::Rectangle<int>& monitorWorkArea,
        const juce::Point<int>& desiredClientSize,
        const juce::BorderSize<int>& frameBorder) noexcept
    {
        const int reqW = juce::jmax(1, desiredClientSize.x);
        const int reqH = juce::jmax(1, desiredClientSize.y);

        if (monitorWorkArea.isEmpty())
        {
            const juce::Rectangle<int> client(
                anchorScreenBounds.getCentreX() - reqW / 2,
                anchorScreenBounds.getCentreY() - reqH / 2,
                reqW, reqH);
            return { client, frameBorder.addedTo(client) };
        }

        const int horizFrame = frameBorder.getLeftAndRight();
        const int vertFrame = frameBorder.getTopAndBottom();
        const int maxClientW = juce::jmax(1, monitorWorkArea.getWidth() - horizFrame);
        const int maxClientH = juce::jmax(1, monitorWorkArea.getHeight() - vertFrame);

        const int clampedClientW = juce::jmin(reqW, maxClientW);
        const int clampedClientH = juce::jmin(reqH, maxClientH);

        const int outerW = clampedClientW + horizFrame;
        const int outerH = clampedClientH + vertFrame;

        const auto targetCentre = anchorScreenBounds.isEmpty()
            ? monitorWorkArea.getCentre()
            : anchorScreenBounds.getCentre();

        const int minX = monitorWorkArea.getX();
        const int maxX = juce::jmax(minX, monitorWorkArea.getRight() - outerW);
        const int minY = monitorWorkArea.getY();
        const int maxY = juce::jmax(minY, monitorWorkArea.getBottom() - outerH);

        const int outerX = juce::jlimit(minX, maxX, targetCentre.x - outerW / 2);
        const int outerY = juce::jlimit(minY, maxY, targetCentre.y - outerH / 2);

        const juce::Rectangle<int> outer(outerX, outerY, outerW, outerH);
        const juce::Rectangle<int> client = frameBorder.subtractedFrom(outer);
        return { client, outer };
    }

    /** Clamps a top-level window to the work area of the monitor holding anchor. */
    inline void clampWindowToAnchorMonitor(juce::TopLevelWindow& window,
                                           juce::Component* anchor,
                                           int desiredClientW = -1,
                                           int desiredClientH = -1)
    {
        juce::Component* anchorTop = anchor != nullptr ? anchor->getTopLevelComponent() : nullptr;
        if (anchorTop == nullptr || anchorTop == &window)
            anchorTop = juce::TopLevelWindow::getActiveTopLevelWindow();

        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto anchorScreenBounds = (anchorTop != nullptr && anchorTop != &window && !anchorTop->getBounds().isEmpty())
            ? anchorTop->getScreenBounds()
            : window.getScreenBounds();

        const auto* display = anchorScreenBounds.isEmpty()
            ? displays.getPrimaryDisplay()
            : displays.getDisplayForRect(anchorScreenBounds);
        if (display == nullptr)
            display = displays.getPrimaryDisplay();
        if (display == nullptr)
            return;

        const double globalScale = juce::Desktop::getInstance().getGlobalScaleFactor();
        const juce::Rectangle<int> workArea = (display->userArea.toDouble() / globalScale).toNearestInt();
        const juce::Point<int> clientSize(
            desiredClientW > 0 ? desiredClientW : juce::jmax(1, window.getWidth()),
            desiredClientH > 0 ? desiredClientH : juce::jmax(1, window.getHeight()));

        auto applyPass = [&]()
        {
            juce::BorderSize<int> frame = window.isUsingNativeTitleBar()
                ? juce::BorderSize<int>(32, 8, 8, 8)
                : juce::BorderSize<int>(0);
            if (auto* peer = window.getPeer())
            {
                if (const auto peerFrame = peer->getFrameSizeIfPresent())
                    frame = *peerFrame;
            }

            const auto clamped = computeClampedBounds(
                anchorScreenBounds.isEmpty() ? workArea : anchorScreenBounds,
                workArea,
                clientSize,
                frame);

            if (window.getBounds() != clamped.clientBounds)
                window.setBounds(clamped.clientBounds);
        };

        applyPass();
        applyPass(); // Re-clamp after peer adopts the target monitor's DPI scale and frame thickness.
    }

    /** Launches an async DialogWindow centered on anchor's top-level window and clamped
        to that monitor's work area. */
    inline juce::DialogWindow* launchClampedDialog(juce::DialogWindow::LaunchOptions& opts,
                                                   juce::Component* anchor)
    {
        juce::Component* anchorTop = anchor != nullptr ? anchor->getTopLevelComponent() : nullptr;
        if (anchorTop != nullptr)
            opts.componentToCentreAround = anchorTop;

        auto* dlg = opts.launchAsync();
        if (dlg != nullptr)
            clampWindowToAnchorMonitor(*dlg, anchorTop);
        return dlg;
    }
} // namespace dsd::WindowBounds
