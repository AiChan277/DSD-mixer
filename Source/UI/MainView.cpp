#include "UI/MainView.h"
#include "Session/PresetManager.h"

namespace dsd
{
    namespace
    {
        class HorizontalWheelScrollBar final : public juce::ScrollBar
        {
        public:
            HorizontalWheelScrollBar() : juce::ScrollBar(false) {}

            void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
            {
                if (e.mods.isCtrlDown() || e.mods.isAltDown() || e.mods.isCommandDown())
                    return;

                const float rawDelta = !juce::approximatelyEqual(wheel.deltaX, 0.0f)
                    ? wheel.deltaX
                    : wheel.deltaY;
                if (juce::approximatelyEqual(rawDelta, 0.0f))
                    return;

                float increment = 10.0f * rawDelta;
                if (increment < 0.0f)
                    increment = juce::jmin(increment, -1.0f);
                else if (increment > 0.0f)
                    increment = juce::jmax(increment, 1.0f);

                setCurrentRange(getCurrentRange() - getSingleStepSize() * static_cast<double>(increment),
                                juce::sendNotificationSync);
            }
        };
    } // namespace

    MainView::ChannelViewport::ChannelViewport()
    {
        recreateScrollbars();
    }

    juce::ScrollBar* MainView::ChannelViewport::createScrollBarComponent(bool isVertical)
    {
        if (!isVertical)
            return new HorizontalWheelScrollBar();
        return juce::Viewport::createScrollBarComponent(true);
    }

    void MainView::ChannelViewport::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
    {
        if (e.mods.isShiftDown() && !e.mods.isCtrlDown() && !e.mods.isAltDown() && !e.mods.isCommandDown())
        {
            useMouseWheelMoveIfNeeded(e, wheel);
            return;
        }
        // Without Shift, wheel over strips must neither scroll horizontally nor leak upward unexpectedly.
    }

    MainView::MainView(AudioDeviceManager& devManager, AudioEngine& audioEngine, control::ControlServer* controlServer)
        : deviceManagerRef(devManager),
          audioEngineRef(audioEngine),
          topBar(devManager, audioEngine, controlServer),
          outputBayPanel(audioEngine.getOutputManager(), devManager.getJuceManager(), &audioEngine.getParamStore())
    {
        juce::LookAndFeel::setDefaultLookAndFeel(&customLookAndFeel);
        setLookAndFeel(&customLookAndFeel);

        addAndMakeVisible(topBar);

        auto& channelMgr = audioEngineRef.getChannelManager();
        const int numChannels = channelMgr.getNumChannels();

        for (int i = 0; i < numChannels; ++i)
        {
            if (auto* ch = channelMgr.getChannel(i))
            {
                auto strip = std::make_unique<ChannelStrip>(*ch, deviceManagerRef.getJuceManager(), &audioEngineRef.getParamStore());
                channelsContainer.addAndMakeVisible(strip.get());
                channelStrips.push_back(std::move(strip));
            }
        }

        channelsViewport.setViewedComponent(&channelsContainer, false);
        channelsViewport.setScrollBarsShown(false, true);
        addAndMakeVisible(channelsViewport);

        addAndMakeVisible(outputBayPanel);

        topBar.onSessionLoaded = [this]()
        {
            updateAllUI();
        };
        topBar.onPresetRecalled = [this]()
        {
            lastSeenPresetEpoch = audioEngineRef.getPresetManager().getPresetChangeEpoch();
            updateAllUI();
        };

        if (controlServer != nullptr)
        {
            controlServerRef = controlServer;
            controlServerRef->getStateObserver().addListener(this);
        }

        lastSeenPresetEpoch = audioEngineRef.getPresetManager().getPresetChangeEpoch();
        setWantsKeyboardFocus(true);
        addKeyListener(this);
        startTimerHz(30);
        setSize(1360, 720);
    }

    MainView::~MainView()
    {
        removeKeyListener(this);
        if (controlServerRef != nullptr)
            controlServerRef->getStateObserver().removeListener(this);

        stopTimer();
        setLookAndFeel(nullptr);
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }

    void MainView::onStateEvents(const std::vector<juce::String>& /*events*/)
    {
        // M3-03: StateObserver runs on its own background thread; defer JUCE UI
        // updates onto the message-thread timerCallback rather than mutating UI here.
        pendingUiRefresh.store(true, std::memory_order_release);
    }

    void MainView::updateAllUI()
    {
        for (auto& strip : channelStrips)
        {
            if (strip != nullptr)
                strip->updateUIFromChannel();
        }
        outputBayPanel.updateAllUI();
    }

    bool MainView::keyPressed(const juce::KeyPress& key, juce::Component* /*originatingComponent*/)
    {
        if (key.getModifiers().isCtrlDown() && !key.getModifiers().isAltDown())
        {
            const int code = key.getKeyCode();
            if (code >= '1' && code <= '9')
                return topBar.handlePresetShortcut(code - '0');
        }
        return false;
    }

    void MainView::timerCallback()
    {
        const uint64_t presetEpoch = audioEngineRef.getPresetManager().getPresetChangeEpoch();
        const bool presetChanged = (presetEpoch != lastSeenPresetEpoch);
        if (presetChanged)
            lastSeenPresetEpoch = presetEpoch;

        if (pendingUiRefresh.exchange(false, std::memory_order_acq_rel) || presetChanged)
            updateAllUI();

        audioEngineRef.getParamStore().flushDirtyNotifications();
        topBar.updateStats();

        for (auto& strip : channelStrips)
        {
            if (strip != nullptr)
                strip->updateMeterFromAudio();
        }

        outputBayPanel.updateMeters();
    }

    void MainView::resized()
    {
        auto bounds = getLocalBounds();
        topBar.setBounds(bounds.removeFromTop(44));
        bounds.reduce(10, 10);

        const int outputPanelWidth = 420;
        outputBayPanel.setBounds(bounds.removeFromRight(outputPanelWidth));

        bounds.removeFromRight(10);
        channelsViewport.setBounds(bounds);

        const int stripWidth = 118;
        const int stripGap = 6;
        const int numStrips = static_cast<int>(channelStrips.size());
        const int totalWidth = numStrips * stripWidth + (numStrips - 1) * stripGap;

        // Viewport scrollbar height is 16px when horizontal scrollbar is shown
        const bool willShowScrollbar = (totalWidth > bounds.getWidth());
        const int scrollbarPad = willShowScrollbar ? 16 : 0;
        const int availableHeight = bounds.getHeight() - scrollbarPad;

        channelsContainer.setBounds(0, 0, juce::jmax(totalWidth, bounds.getWidth()), availableHeight);

        int currentX = 0;
        for (auto& strip : channelStrips)
        {
            if (strip != nullptr)
            {
                strip->setBounds(currentX, 0, stripWidth, availableHeight);
                currentX += stripWidth + stripGap;
            }
        }
    }

    void MainView::paint(juce::Graphics& g)
    {
        g.fillAll(DSDLookAndFeel::getConsoleDarkBg());
    }
} // namespace dsd
