#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include "UI/TopBar.h"
#include "UI/ChannelStrip.h"
#include "UI/OutputBayPanel.h"
#include "UI/DSDLookAndFeel.h"
#include "Control/ControlServer.h"
#include "Control/StateObserver.h"
#include <vector>
#include <memory>
#include <atomic>

namespace dsd
{
    class MainView : public juce::Component,
                     public juce::Timer,
                     public juce::KeyListener,
                     public control::StateObserver::Listener
    {
    public:
        MainView(AudioDeviceManager& devManager, AudioEngine& audioEngine, control::ControlServer* controlServer = nullptr);
        ~MainView() override;

        void timerCallback() override;
        void updateAllUI();

        // StateObserver::Listener implementation
        void onStateEvents(const std::vector<juce::String>& events) override;

        // juce::KeyListener (UI 4.5: Ctrl+1..9 preset shortcuts)
        bool keyPressed(const juce::KeyPress& key, juce::Component* originatingComponent) override;

        void resized() override;
        void paint(juce::Graphics& g) override;

        ChannelStrip* getFirstChannelStrip() { return channelStrips.empty() ? nullptr : channelStrips[0].get(); }
        TopBar& getTopBar() noexcept { return topBar; }
        juce::Viewport& getChannelsViewport() noexcept { return channelsViewport; }

    private:
        class ChannelViewport final : public juce::Viewport
        {
        public:
            ChannelViewport();
            void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

        protected:
            juce::ScrollBar* createScrollBarComponent(bool isVertical) override;
        };

        AudioDeviceManager& deviceManagerRef;
        AudioEngine& audioEngineRef;
        control::ControlServer* controlServerRef { nullptr };

        DSDLookAndFeel customLookAndFeel;

        TopBar topBar;
        std::vector<std::unique_ptr<ChannelStrip>> channelStrips;
        OutputBayPanel outputBayPanel;

        ChannelViewport channelsViewport;
        juce::Component channelsContainer;
        std::atomic<bool> pendingUiRefresh { false };
        uint64_t lastSeenPresetEpoch { 0 };
    };
} // namespace dsd
