#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace dsd
{
    class FaderComponent : public juce::Component
    {
    public:
        FaderComponent(const juce::String& name = "Fader");
        ~FaderComponent() override = default;

        void setValue(float dbValue, juce::NotificationType notification = juce::sendNotification);
        float getValue() const noexcept;

        void setOnValueChanged(std::function<void(float)> callback) { onValueChanged = callback; }
        juce::Slider& getSlider() noexcept { return slider; }

        void resized() override;
        void paint(juce::Graphics& g) override;

    private:
        class CtrlWheelSlider final : public juce::Slider
        {
        public:
            void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;
        };

        CtrlWheelSlider slider;
        std::function<void(float)> onValueChanged;

        static float skewDb(float db) noexcept;
    };
} // namespace dsd
