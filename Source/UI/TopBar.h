#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dsd::control
{
    class ControlServer;
}

namespace dsd
{
    class TopBar : public juce::Component
    {
    public:
        TopBar(AudioDeviceManager& devManager, AudioEngine& audioEngine, control::ControlServer* controlServer = nullptr);
        ~TopBar() override;

        std::function<void()> onSessionLoaded;
        std::function<void()> onPresetRecalled;

        void updateStats();
        void refreshPresetBar();
        bool handlePresetShortcut(int slot1Based);
        juce::PopupMenu buildToolsMenu() const;
        juce::PopupMenu buildPresetsMenu() const;

        int getVisiblePresetButtonCount() const noexcept;
        juce::Rectangle<int> getPresetButtonBounds(int index) const noexcept;
        std::vector<std::pair<juce::String, juce::Rectangle<int>>> getVisibleControlBounds() const;
        bool hasAnyVisibleControlOverlap() const;

        void resized() override;
        void paint(juce::Graphics& g) override;

    private:
        class PresetChipButton;
        class ShellButtonLookAndFeel;

        std::unique_ptr<ShellButtonLookAndFeel> shellButtonLf;
        AudioDeviceManager& deviceManagerRef;
        AudioEngine& audioEngineRef;
        control::ControlServer* controlServerRef{nullptr};

        juce::Label titleLabel;

        std::vector<std::unique_ptr<PresetChipButton>> presetButtons;
        std::vector<std::string> displayedPresetIds;
        juce::TextButton presetsMenuBtn{"Presets"};
        uint64_t lastPresetEpoch{0};
        uint64_t uiCommandSequence{1};

        juce::TextButton settingsBtn{"AUDIO DEVICE"};
        juce::TextButton matrixBtn{"ROUTING MATRIX"};
        juce::TextButton perfBtn{"PERF MONITOR"};
        juce::TextButton stageInspectorBtn{"STAGE METERS"};
        juce::TextButton remoteBtn{"REMOTE"};
        juce::TextButton toolsBtn{"TOOLS"};
        juce::TextButton saveSessionBtn{"SAVE .DSD"};
        juce::TextButton loadSessionBtn{"LOAD .DSD"};
        juce::TextButton moreBtn{"MORE"};
        std::vector<int> overflowActionIndices;

        juce::Label sampleRateLabel;
        juce::Label bufferSizeLabel;
        juce::Label engineStatusBadge;
        juce::Label cpuLoadLabel;

        juce::Rectangle<float> statusPodBounds;
        float presetDividerX{0.0f};
        float sessionDividerX{0.0f};
        std::array<float, 3> podDividerXs{ 0.0f, 0.0f, 0.0f };

        void recallPresetById(const std::string& presetId);
        void triggerStorePresetPrompt();
        void triggerActionByIndex(int actionIndex);
        void showPresetsMenu();
        void showMoreMenu();
        void openAudioSettingsDialog();
        void openRoutingMatrixDialog();
        void openPerformanceDialog();
        void openStageInspectorDialog();
        void openControlServerDialog();
        void showToolsMenu();
        void openToolDialog(std::unique_ptr<juce::Component> content, const juce::String& title);
        void onSaveSessionClicked();
        void onLoadSessionClicked();
    };
} // namespace dsd
