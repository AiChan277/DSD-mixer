#include "UI/TopBar.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/DSDTokens.h"
#include "UI/WindowBounds.h"
#include "UI/RoutingMatrixDialog.h"
#include "UI/PerformanceMonitorDialog.h"
#include "UI/StageInspectorDialog.h"
#include "UI/ControlServerDialog.h"
#include "UI/ToolsDialogs.h"
#include "Control/ControlServer.h"
#include "Session/SessionManager.h"
#include "Session/PresetManager.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <cctype>
#include <cmath>

namespace dsd
{
    class TopBar::PresetChipButton final : public juce::Button
    {
    public:
        PresetChipButton(std::string id, juce::String displayName, int shortcutIndex1Based)
            : juce::Button(displayName)
            , presetId(std::move(id))
            , shortcutSlot(shortcutIndex1Based)
        {
            setWantsKeyboardFocus(true);
        }

        const std::string& getPresetId() const noexcept { return presetId; }
        int getShortcutSlot() const noexcept { return shortcutSlot; }

        void setPresetState(bool isActive, bool isModified, double lastRecallMs, juce::uint64 totalRecalls)
        {
            if (active != isActive || modified != isModified || lastMs != lastRecallMs || recalls != totalRecalls)
            {
                active = isActive;
                modified = isModified;
                lastMs = lastRecallMs;
                recalls = totalRecalls;
                repaint();
            }

            juce::String tip = getButtonText();
            if (shortcutSlot >= 1 && shortcutSlot <= 9)
                tip += " (Ctrl+" + juce::String(shortcutSlot) + ")";
            if (isModified)
                tip += " - Modified";
            if (recalls > 0)
                tip += juce::String::formatted(" | Last recall: %.2f ms", lastMs);
            setTooltip(tip);
        }

        int getDesiredWidth() const
        {
            const auto font = juce::Font(juce::FontOptions(12.0f, juce::Font::bold));
            juce::GlyphArrangement ga;
            ga.addLineOfText(font, getButtonText(), 0.0f, 0.0f);
            const int textW = static_cast<int>(std::ceil(ga.getBoundingBox(0, -1, true).getWidth()));
            return juce::jlimit(52, 148, textW + 28);
        }

        bool isActivePreset() const noexcept { return active; }
        bool isModifiedPreset() const noexcept { return modified; }

    protected:
        void paintButton(juce::Graphics& g, bool shouldDrawButtonAsHighlighted, bool /*shouldDrawButtonAsDown*/) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(0.5f);
            constexpr float radius = 3.0f;

            const auto bg = active
                ? DSDLookAndFeel::getShellAccent()
                : (shouldDrawButtonAsHighlighted
                       ? DSDLookAndFeel::getShellBgRaised().brighter(0.10f)
                       : DSDLookAndFeel::getShellBgRaised());
            g.setColour(bg);
            g.fillRoundedRectangle(bounds, radius);

            if (!active)
            {
                g.setColour(DSDLookAndFeel::getShellLine());
                g.drawRoundedRectangle(bounds, radius, 1.0f);
            }

            const auto textCol = active
                ? DSDLookAndFeel::getShellBgBase()
                : DSDLookAndFeel::getShellTextPrimary();
            g.setColour(textCol);

            const auto font = juce::Font(juce::FontOptions(12.0f, active ? juce::Font::bold : juce::Font::plain));
            g.setFont(font);

            juce::GlyphArrangement ga;
            ga.addLineOfText(font, getButtonText(), 0.0f, 0.0f);
            const float textW = ga.getBoundingBox(0, -1, true).getWidth();
            const float dotReserve = (active && modified) ? 9.0f : 0.0f;
            const float contentW = textW + dotReserve;
            const float startX = bounds.getCentreX() - (contentW * 0.5f);
            const auto textRect = juce::Rectangle<float>(startX, bounds.getY(), textW + 2.0f, bounds.getHeight());
            g.drawFittedText(getButtonText(), textRect.toNearestInt(), juce::Justification::centredLeft, 1);

            if (active && modified)
            {
                constexpr float dotDiam = 5.0f;
                const float dotX = startX + textW + 4.0f;
                const float dotY = bounds.getCentreY() - (dotDiam * 0.5f);
                g.setColour(textCol);
                g.fillEllipse(dotX, dotY, dotDiam, dotDiam);
            }
        }

    private:
        std::string presetId;
        int shortcutSlot{0};
        bool active{false};
        bool modified{false};
        double lastMs{0.0};
        juce::uint64 recalls{0};
    };

    class TopBar::ShellButtonLookAndFeel final : public juce::LookAndFeel_V4
    {
    public:
        void drawButtonBackground(juce::Graphics& g,
                                  juce::Button& button,
                                  const juce::Colour& /*backgroundColour*/,
                                  bool shouldDrawButtonAsHighlighted,
                                  bool shouldDrawButtonAsDown) override
        {
            const auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
            constexpr float radius = 3.0f;
            auto bg = button.getToggleState()
                ? DSDLookAndFeel::getShellBgRaised().brighter(0.14f)
                : DSDLookAndFeel::getShellBgRaised();
            if (shouldDrawButtonAsDown)
                bg = DSDLookAndFeel::getShellLine();
            else if (shouldDrawButtonAsHighlighted)
                bg = bg.brighter(0.08f);

            g.setColour(bg);
            g.fillRoundedRectangle(bounds, radius);
            g.setColour(button.getToggleState()
                            ? DSDLookAndFeel::getShellStateOk()
                            : DSDLookAndFeel::getShellLine());
            g.drawRoundedRectangle(bounds, radius, 1.0f);
        }

        void drawButtonText(juce::Graphics& g,
                            juce::TextButton& button,
                            bool /*shouldDrawButtonAsHighlighted*/,
                            bool /*shouldDrawButtonAsDown*/) override
        {
            const auto font = juce::Font(juce::FontOptions(11.0f, juce::Font::bold));
            g.setFont(font);
            g.setColour(button.isEnabled()
                            ? button.findColour(juce::TextButton::textColourOffId)
                            : DSDLookAndFeel::getShellTextDisabled());
            g.drawFittedText(button.getButtonText(),
                             button.getLocalBounds().reduced(6, 2),
                             juce::Justification::centred,
                             1);
        }
    };

    TopBar::TopBar(AudioDeviceManager& devManager, AudioEngine& audioEngine, control::ControlServer* controlServer)
        : shellButtonLf(std::make_unique<ShellButtonLookAndFeel>()),
          deviceManagerRef(devManager),
          audioEngineRef(audioEngine),
          controlServerRef(controlServer)
    {
        titleLabel.setText("DSD", juce::dontSendNotification);
        titleLabel.setJustificationType(juce::Justification::centred);
        titleLabel.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        titleLabel.setColour(juce::Label::backgroundColourId, DSDLookAndFeel::getShellBgRaised());
        titleLabel.setColour(juce::Label::outlineColourId, DSDLookAndFeel::getShellLine());
        titleLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellTextPrimary());
        addAndMakeVisible(titleLabel);

        auto styleTopBtn = [this](juce::TextButton& btn)
        {
            btn.setLookAndFeel(shellButtonLf.get());
            btn.setColour(juce::TextButton::buttonColourId, DSDLookAndFeel::getShellBgRaised());
            btn.setColour(juce::TextButton::buttonOnColourId, DSDLookAndFeel::getShellLine());
            btn.setColour(juce::TextButton::textColourOffId, DSDLookAndFeel::getShellTextPrimary());
            btn.setColour(juce::TextButton::textColourOnId, DSDLookAndFeel::getShellTextPrimary());
        };

        styleTopBtn(presetsMenuBtn);
        presetsMenuBtn.setTooltip("User presets, overflow presets, store preset");
        presetsMenuBtn.onClick = [this]() { showPresetsMenu(); };
        addAndMakeVisible(presetsMenuBtn);

        styleTopBtn(settingsBtn);
        settingsBtn.onClick = [this]() { openAudioSettingsDialog(); };
        addAndMakeVisible(settingsBtn);

        styleTopBtn(matrixBtn);
        matrixBtn.onClick = [this]() { openRoutingMatrixDialog(); };
        addAndMakeVisible(matrixBtn);

        styleTopBtn(perfBtn);
        perfBtn.onClick = [this]() { openPerformanceDialog(); };
        addAndMakeVisible(perfBtn);

        styleTopBtn(stageInspectorBtn);
        stageInspectorBtn.onClick = [this]() { openStageInspectorDialog(); };
        addAndMakeVisible(stageInspectorBtn);

        styleTopBtn(remoteBtn);
        remoteBtn.onClick = [this]() { openControlServerDialog(); };
        addAndMakeVisible(remoteBtn);

        styleTopBtn(toolsBtn);
        toolsBtn.setTooltip("Scenes, auto-ducking, output loudness & limiters");
        toolsBtn.onClick = [this]() { showToolsMenu(); };
        addAndMakeVisible(toolsBtn);

        styleTopBtn(saveSessionBtn);
        saveSessionBtn.onClick = [this]() { onSaveSessionClicked(); };
        addAndMakeVisible(saveSessionBtn);

        styleTopBtn(loadSessionBtn);
        loadSessionBtn.onClick = [this]() { onLoadSessionClicked(); };
        addAndMakeVisible(loadSessionBtn);

        styleTopBtn(moreBtn);
        moreBtn.setTooltip("Additional tools & panels");
        moreBtn.onClick = [this]() { showMoreMenu(); };
        addChildComponent(moreBtn);

        sampleRateLabel.setText("48000 Hz", juce::dontSendNotification);
        sampleRateLabel.setJustificationType(juce::Justification::centred);
        sampleRateLabel.setFont(juce::FontOptions(10.5f));
        sampleRateLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::transparent_black));
        sampleRateLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellTextSecondary());
        addAndMakeVisible(sampleRateLabel);

        bufferSizeLabel.setText("128 smp (2.67 ms)", juce::dontSendNotification);
        bufferSizeLabel.setJustificationType(juce::Justification::centred);
        bufferSizeLabel.setFont(juce::FontOptions(10.5f));
        bufferSizeLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::transparent_black));
        bufferSizeLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellTextSecondary());
        addAndMakeVisible(bufferSizeLabel);

        engineStatusBadge.setText("AUDIO OK", juce::dontSendNotification);
        engineStatusBadge.setJustificationType(juce::Justification::centred);
        engineStatusBadge.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        engineStatusBadge.setColour(juce::Label::backgroundColourId, DSDLookAndFeel::getShellBgPanel());
        engineStatusBadge.setColour(juce::Label::outlineColourId, DSDLookAndFeel::getShellLine());
        engineStatusBadge.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellStateOk());
        addAndMakeVisible(engineStatusBadge);

        cpuLoadLabel.setText("DSP: 0.0% (0.00 ms)", juce::dontSendNotification);
        cpuLoadLabel.setJustificationType(juce::Justification::centredRight);
        cpuLoadLabel.setFont(juce::FontOptions(10.5f, juce::Font::bold));
        cpuLoadLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::transparent_black));
        cpuLoadLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellAccent());
        addAndMakeVisible(cpuLoadLabel);

        refreshPresetBar();
        updateStats();
    }

    TopBar::~TopBar()
    {
        for (juce::TextButton* btn : { &presetsMenuBtn, &settingsBtn, &matrixBtn, &perfBtn,
                                       &stageInspectorBtn, &remoteBtn, &toolsBtn, &saveSessionBtn,
                                       &loadSessionBtn, &moreBtn })
        {
            btn->setLookAndFeel(nullptr);
        }
    }

    void TopBar::openAudioSettingsDialog()
    {
        auto selector = std::make_unique<juce::AudioDeviceSelectorComponent>(
            deviceManagerRef.getJuceManager(),
            1, 16,
            1, 8,
            false, false, false, false);

        selector->setSize(520, 440);

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(selector.release());
        opts.dialogTitle = "DSD Mixer - Audio Device Setup";
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = false;

        WindowBounds::launchClampedDialog(opts, this);
    }

    void TopBar::openRoutingMatrixDialog()
    {
        auto dlg = std::make_unique<RoutingMatrixDialog>(audioEngineRef.getRoutingEngine(),
                                                        audioEngineRef.getChannelManager(),
                                                        audioEngineRef.getOutputManager(),
                                                        &audioEngineRef.getParamStore());

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(dlg.release());
        opts.dialogTitle = "DSD Mixer - 16x4 Routing Matrix";
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = true;

        WindowBounds::launchClampedDialog(opts, this);
    }

    void TopBar::openPerformanceDialog()
    {
        auto dlg = std::make_unique<PerformanceMonitorDialog>(audioEngineRef);

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(dlg.release());
        opts.dialogTitle = "DSD Mixer - Multicore Performance Monitor";
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = true;

        WindowBounds::launchClampedDialog(opts, this);
    }

    juce::PopupMenu TopBar::buildToolsMenu() const
    {
        juce::PopupMenu menu;
        menu.addItem(1, "Scenes...");
        menu.addItem(2, "Auto-Ducking...");
        menu.addItem(3, "Output Loudness & Limiters...");
        return menu;
    }

    void TopBar::showToolsMenu()
    {
        auto menu = buildToolsMenu();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&toolsBtn),
            [this](int result)
            {
                if (result == 1)
                    openToolDialog(std::make_unique<ScenesDialog>(audioEngineRef), "DSD Mixer - Scenes");
                else if (result == 2)
                    openToolDialog(std::make_unique<AutoDuckDialog>(audioEngineRef), "DSD Mixer - Auto-Ducking");
                else if (result == 3)
                    openToolDialog(std::make_unique<LoudnessDialog>(audioEngineRef), "DSD Mixer - Output Loudness & Limiters");
            });
    }

    void TopBar::openToolDialog(std::unique_ptr<juce::Component> content, const juce::String& title)
    {
        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(content.release());
        opts.dialogTitle = title;
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = true;
        WindowBounds::launchClampedDialog(opts, this);
    }

    void TopBar::openStageInspectorDialog()
    {
        auto dlg = std::make_unique<StageInspectorDialog>(
            audioEngineRef.getChannelManager(),
            audioEngineRef.getOutputManager(),
            audioEngineRef.getScheduler()
        );

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(dlg.release());
        opts.dialogTitle = "DSD Mixer - Signal Stage Inspector & Diagnostics";
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = true;

        WindowBounds::launchClampedDialog(opts, this);
    }

    void TopBar::openControlServerDialog()
    {
        if (controlServerRef == nullptr)
            return;

        auto dlg = std::make_unique<ControlServerDialog>(*controlServerRef);

        juce::DialogWindow::LaunchOptions opts;
        opts.content.setOwned(dlg.release());
        opts.dialogTitle = "DSD Mixer - Remote Control Surface & Pairing";
        opts.componentToCentreAround = this;
        opts.dialogBackgroundColour = DSDLookAndFeel::getConsoleDarkBg();
        opts.escapeKeyTriggersCloseButton = true;
        opts.useNativeTitleBar = true;
        opts.resizable = false;

        WindowBounds::launchClampedDialog(opts, this);
    }

    void TopBar::onSaveSessionClicked()
    {
        auto chooser = std::make_shared<juce::FileChooser>("Save DSD Mixer Session",
                                                            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
                                                            "*.dsd");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
            [this, chooser](const juce::FileChooser& fc)
            {
                auto file = fc.getResult();
                if (file != juce::File())
                {
                    if (file.getFileExtension() != ".dsd")
                        file = file.withFileExtension("dsd");

                    bool success = SessionManager::saveSessionToFile(file, audioEngineRef, deviceManagerRef);
                    if (success)
                    {
                        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Session Saved",
                            "Session saved to " + file.getFileName(), "OK");
                    }
                }
            });
    }

    void TopBar::onLoadSessionClicked()
    {
        auto chooser = std::make_shared<juce::FileChooser>("Load DSD Mixer Session",
                                                            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
                                                            "*.dsd");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this, chooser](const juce::FileChooser& fc)
            {
                auto file = fc.getResult();
                if (file.existsAsFile())
                {
                    bool success = SessionManager::loadSessionFromFile(file, audioEngineRef, deviceManagerRef);
                    if (success)
                    {
                        if (onSessionLoaded)
                            onSessionLoaded();

                        juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Session Loaded",
                            "Session loaded from " + file.getFileName(), "OK");
                    }
                }
            });
    }

    void TopBar::refreshPresetBar()
    {
        auto& pm = audioEngineRef.getPresetManager();
        const auto presets = pm.listPresets();
        const std::string activeId = pm.getActivePresetId();
        const bool modified = pm.isActivePresetModified();
        const auto recallStats = audioEngineRef.getSnapshotEngine().getRecallLatencySummary();
        const uint64_t epoch = pm.getPresetChangeEpoch();

        bool listChanged = (presets.size() != displayedPresetIds.size());
        if (!listChanged)
        {
            for (size_t i = 0; i < presets.size(); ++i)
            {
                if (presets[i].id != displayedPresetIds[i]
                    || presetButtons[i]->getButtonText().toStdString() != presets[i].name)
                {
                    listChanged = true;
                    break;
                }
            }
        }
        lastPresetEpoch = epoch;

        if (listChanged)
        {
            for (auto& btn : presetButtons)
                removeChildComponent(btn.get());
            presetButtons.clear();
            displayedPresetIds.clear();

            for (size_t i = 0; i < presets.size(); ++i)
            {
                const auto& rec = presets[i];
                const int slot = static_cast<int>(i) + 1;
                auto btn = std::make_unique<PresetChipButton>(rec.id, juce::String(rec.name), slot);
                const std::string capturedId = rec.id;
                btn->onClick = [this, capturedId]() { recallPresetById(capturedId); };
                addChildComponent(btn.get());
                displayedPresetIds.push_back(rec.id);
                presetButtons.push_back(std::move(btn));
            }
            lastPresetEpoch = epoch;
            resized();
        }

        const double displayMs = (recallStats.count > 0) ? recallStats.lastMs : 0.0;
        for (const auto& btn : presetButtons)
        {
            const bool isAct = (!activeId.empty() && btn->getPresetId() == activeId);
            btn->setPresetState(isAct, isAct && modified, displayMs, recallStats.count);
        }

        if (modified && !activeId.empty())
            presetsMenuBtn.setColour(juce::TextButton::textColourOffId, DSDLookAndFeel::getShellAccent());
        else
            presetsMenuBtn.setColour(juce::TextButton::textColourOffId, DSDLookAndFeel::getShellTextPrimary());
    }

    void TopBar::recallPresetById(const std::string& presetId)
    {
        auto& pm = audioEngineRef.getPresetManager();
        const bool syncOffline = !audioEngineRef.isAudioCallbackActive();
        const uint64_t seq = uiCommandSequence++;
        if (pm.recallPresetById(presetId, 0, seq, ParamWriteSource::UI, std::nullopt, nullptr, syncOffline))
        {
            audioEngineRef.getSnapshotEngine().drainEventsNonRt();
            refreshPresetBar();
            if (onPresetRecalled)
                onPresetRecalled();
        }
    }

    bool TopBar::handlePresetShortcut(int slot1Based)
    {
        if (slot1Based < 1 || slot1Based > 9)
            return false;
        const auto presets = audioEngineRef.getPresetManager().listPresets();
        const size_t idx = static_cast<size_t>(slot1Based - 1);
        if (idx >= presets.size())
            return false;
        recallPresetById(presets[idx].id);
        return true;
    }

    juce::PopupMenu TopBar::buildPresetsMenu() const
    {
        juce::PopupMenu menu;
        const auto& pm = audioEngineRef.getPresetManager();
        const auto presets = pm.listPresets();
        const std::string activeId = pm.getActivePresetId();

        menu.addSectionHeader("Built-in Modes & User Presets");
        for (size_t i = 0; i < presets.size(); ++i)
        {
            const auto& rec = presets[i];
            juce::String label(rec.name);
            if (i < 9)
                label += "  (Ctrl+" + juce::String(static_cast<int>(i + 1)) + ")";
            const bool isAct = (rec.id == activeId);
            menu.addItem(1000 + static_cast<int>(i), label, true, isAct);
        }

        menu.addSeparator();
        menu.addItem(9001, "Store Current Mix as New Preset...");
        if (!activeId.empty())
            menu.addItem(9002, "Overwrite Active Preset (" + juce::String(pm.getActivePresetName()) + ")");
        return menu;
    }

    void TopBar::showPresetsMenu()
    {
        auto menu = buildPresetsMenu();
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&presetsMenuBtn),
            [this](int result)
            {
                const auto presets = audioEngineRef.getPresetManager().listPresets();
                if (result >= 1000 && result < 1000 + static_cast<int>(presets.size()))
                {
                    recallPresetById(presets[static_cast<size_t>(result - 1000)].id);
                }
                else if (result == 9001)
                {
                    triggerStorePresetPrompt();
                }
                else if (result == 9002)
                {
                    auto& pm = audioEngineRef.getPresetManager();
                    const std::string activeId = pm.getActivePresetId();
                    if (auto recOpt = pm.findPresetById(activeId))
                    {
                        pm.captureCurrentAsPreset(recOpt->id, recOpt->name, recOpt->scope, recOpt->fadeMs, true);
                        refreshPresetBar();
                    }
                }
            });
    }

    void TopBar::triggerStorePresetPrompt()
    {
        auto* aw = new juce::AlertWindow("Store User Preset", "Enter a name for the new preset:", juce::MessageBoxIconType::QuestionIcon);
        aw->addTextEditor("name", "User Preset", "Name:");
        aw->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
        aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        aw->enterModalState(true,
            juce::ModalCallbackFunction::create([this, aw](int result)
            {
                if (result == 1)
                {
                    const auto name = aw->getTextEditorContents("name").trim().toStdString();
                    if (!name.empty())
                    {
                        std::string slug = "user.";
                        for (char ch : name)
                            slug.push_back(std::isalnum(static_cast<unsigned char>(ch)) ? static_cast<char>(std::tolower(static_cast<unsigned char>(ch))) : '_');
                        PresetScope scope;
                        audioEngineRef.getPresetManager().captureCurrentAsPreset(slug, name, scope, 3.0, true);
                        audioEngineRef.getPresetManager().recallPresetById(
                            slug, 0, uiCommandSequence++, ParamWriteSource::UI, std::nullopt, nullptr, !audioEngineRef.isAudioCallbackActive());
                        refreshPresetBar();
                        if (onPresetRecalled)
                            onPresetRecalled();
                    }
                }
                delete aw;
            }),
            false);
    }

    void TopBar::triggerActionByIndex(int actionIndex)
    {
        switch (actionIndex)
        {
            case 0: openAudioSettingsDialog(); break;
            case 1: openRoutingMatrixDialog(); break;
            case 2: openControlServerDialog(); break;
            case 3: onSaveSessionClicked(); break;
            case 4: onLoadSessionClicked(); break;
            case 5: showToolsMenu(); break;
            case 6: openPerformanceDialog(); break;
            case 7: openStageInspectorDialog(); break;
            default: break;
        }
    }

    void TopBar::showMoreMenu()
    {
        juce::PopupMenu menu;
        for (int idx : overflowActionIndices)
        {
            switch (idx)
            {
                case 0: menu.addItem(100 + idx, "Audio Device Setup..."); break;
                case 1: menu.addItem(100 + idx, "Routing Matrix..."); break;
                case 2: menu.addItem(100 + idx, remoteBtn.getButtonText() + "..."); break;
                case 3: menu.addItem(100 + idx, "Save Session (.dsd)..."); break;
                case 4: menu.addItem(100 + idx, "Load Session (.dsd)..."); break;
                case 5:
                    menu.addSubMenu("Tools", buildToolsMenu());
                    break;
                case 6: menu.addItem(100 + idx, "Performance Monitor..."); break;
                case 7: menu.addItem(100 + idx, "Stage Meters..."); break;
                default: break;
            }
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&moreBtn),
            [this](int result)
            {
                if (result >= 100 && result < 110)
                    triggerActionByIndex(result - 100);
                else if (result == 1)
                    openToolDialog(std::make_unique<ScenesDialog>(audioEngineRef), "DSD Mixer - Scenes");
                else if (result == 2)
                    openToolDialog(std::make_unique<AutoDuckDialog>(audioEngineRef), "DSD Mixer - Auto-Ducking");
                else if (result == 3)
                    openToolDialog(std::make_unique<LoudnessDialog>(audioEngineRef), "DSD Mixer - Output Loudness & Limiters");
            });
    }

    int TopBar::getVisiblePresetButtonCount() const noexcept
    {
        int count = 0;
        for (const auto& b : presetButtons)
            if (b != nullptr && b->isVisible())
                ++count;
        return count;
    }

    juce::Rectangle<int> TopBar::getPresetButtonBounds(int index) const noexcept
    {
        if (index < 0 || index >= static_cast<int>(presetButtons.size()))
            return {};
        return presetButtons[static_cast<size_t>(index)]->getBounds();
    }

    std::vector<std::pair<juce::String, juce::Rectangle<int>>> TopBar::getVisibleControlBounds() const
    {
        std::vector<std::pair<juce::String, juce::Rectangle<int>>> out;
        auto pushIfVisible = [&out](const juce::String& name, const juce::Component& c)
        {
            if (c.isVisible())
                out.emplace_back(name, c.getBounds());
        };

        pushIfVisible("titleLabel", titleLabel);
        for (size_t i = 0; i < presetButtons.size(); ++i)
        {
            if (presetButtons[i] != nullptr && presetButtons[i]->isVisible())
                out.emplace_back("preset:" + presetButtons[i]->getButtonText(), presetButtons[i]->getBounds());
        }
        pushIfVisible("presetsMenuBtn", presetsMenuBtn);
        pushIfVisible("settingsBtn", settingsBtn);
        pushIfVisible("matrixBtn", matrixBtn);
        pushIfVisible("remoteBtn", remoteBtn);
        pushIfVisible("saveSessionBtn", saveSessionBtn);
        pushIfVisible("loadSessionBtn", loadSessionBtn);
        pushIfVisible("toolsBtn", toolsBtn);
        pushIfVisible("perfBtn", perfBtn);
        pushIfVisible("stageInspectorBtn", stageInspectorBtn);
        pushIfVisible("moreBtn", moreBtn);
        pushIfVisible("sampleRateLabel", sampleRateLabel);
        pushIfVisible("bufferSizeLabel", bufferSizeLabel);
        pushIfVisible("engineStatusBadge", engineStatusBadge);
        pushIfVisible("cpuLoadLabel", cpuLoadLabel);
        return out;
    }

    bool TopBar::hasAnyVisibleControlOverlap() const
    {
        const auto barBounds = getLocalBounds();
        const auto items = getVisibleControlBounds();
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (items[i].second.isEmpty() || !barBounds.contains(items[i].second))
                return true;
            for (size_t j = i + 1; j < items.size(); ++j)
            {
                if (items[i].second.intersects(items[j].second))
                    return true;
            }
        }
        return false;
    }

    void TopBar::updateStats()
    {
        const auto& stats = audioEngineRef.getPerformanceStats();
        const float cpu = stats.cpuLoadPercent.load(std::memory_order_relaxed);
        const double procMs = stats.processingTimeMs.load(std::memory_order_relaxed);
        const uint64_t xruns = stats.xrunCount.load(std::memory_order_relaxed);
        const bool glitch = stats.isGlitching.load(std::memory_order_relaxed);

        cpuLoadLabel.setText(juce::String::formatted("DSP: %.1f%% (%.2f ms)", cpu, procMs), juce::dontSendNotification);

        const double sr = deviceManagerRef.getCurrentSampleRate();
        const int bs = deviceManagerRef.getCurrentBufferSize();
        const auto latSummary = audioEngineRef.getConsoleLatencySummary();
        const int totalLatSmp = latSummary.headlinePath.totalSamples();
        const double totalLatMs = latSummary.headlinePath.totalMs();
        sampleRateLabel.setText(juce::String::formatted("%.0f Hz", sr), juce::dontSendNotification);
        if (totalLatSmp > 0 && totalLatSmp != bs)
            bufferSizeLabel.setText(juce::String::formatted("%d smp | %.1f ms", bs, totalLatMs), juce::dontSendNotification);
        else
            bufferSizeLabel.setText(juce::String::formatted("%d smp (%.2f ms)", bs, (sr > 0.0) ? ((bs / sr) * 1000.0) : 0.0), juce::dontSendNotification);

        const auto& h = latSummary.headlinePath;
        bufferSizeLabel.setTooltip(juce::String::formatted(
            "DSP Block: %d smp (%.2f ms) | Total Path (CH %d -> OUT %d): %d smp (%.2f ms)\n"
            "DevIn %d + CapFIFO %d + Blk %d + VST %d + PDC %d + Lim %d + OutFIFO %d + DevOut %d smp",
            bs, (sr > 0.0) ? (bs * 1000.0 / sr) : 0.0,
            h.channelIndex + 1, h.outputIndex + 1, h.totalSamples(), h.totalMs(),
            h.deviceInputLatencySamples, h.captureFifoSamples, h.blockSamples,
            h.pluginLatencySamples, h.pdcLatencySamples, h.limiterLookAheadSamples,
            h.outputFifoSamples, h.deviceOutputLatencySamples));

        if (controlServerRef != nullptr)
        {
            if (controlServerRef->isRunning())
            {
                int authClients = controlServerRef->getAuthenticatedClientCount();
                if (authClients > 0)
                {
                    remoteBtn.setButtonText(juce::String::formatted("REMOTE (%d)", authClients));
                    remoteBtn.setToggleState(true, juce::dontSendNotification);
                }
                else
                {
                    remoteBtn.setButtonText("REMOTE (0)");
                    remoteBtn.setToggleState(false, juce::dontSendNotification);
                }
            }
            else
            {
                remoteBtn.setButtonText("REMOTE (OFF)");
                remoteBtn.setToggleState(false, juce::dontSendNotification);
            }
        }

        if (glitch || xruns > 0)
        {
            engineStatusBadge.setText(juce::String::formatted("GLITCH (%llu)", xruns), juce::dontSendNotification);
            engineStatusBadge.setColour(juce::Label::backgroundColourId, DSDLookAndFeel::getShellBgRaised());
            engineStatusBadge.setColour(juce::Label::outlineColourId, DSDLookAndFeel::getShellStateAlarm());
            engineStatusBadge.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellStateAlarm());
        }
        else
        {
            engineStatusBadge.setText("AUDIO OK", juce::dontSendNotification);
            engineStatusBadge.setColour(juce::Label::backgroundColourId, DSDLookAndFeel::getShellBgPanel());
            engineStatusBadge.setColour(juce::Label::outlineColourId, DSDLookAndFeel::getShellLine());
            engineStatusBadge.setColour(juce::Label::textColourId, DSDLookAndFeel::getShellStateOk());
        }

        refreshPresetBar();
        repaint();
    }

    void TopBar::resized()
    {
        const int barW = getWidth();
        const int barH = getHeight();
        if (barW <= 0 || barH <= 0)
            return;

        const int btnH = 26;
        const int btnY = (barH - btnH) / 2;
        constexpr int pad = 10;
        constexpr int gap = 4;

        // 1. Right zone: telemetry status pod anchored cleanly from the right edge
        const int podW = (std::min)(368, (std::max)(200, barW - (pad * 2)));
        const int rightEdge = barW - pad;
        const int podX = (std::max)(pad, rightEdge - podW);
        statusPodBounds = juce::Rectangle<float>(static_cast<float>(podX), static_cast<float>(btnY), static_cast<float>(podW), static_cast<float>(btnH));

        {
            int px = podX + 4;
            const int srW = 62;
            const int bsW = 106;
            const int stW = 70;
            const int cpW = (std::max)(40, (podX + podW - 4) - (px + srW + bsW + stW + 12));

            sampleRateLabel.setBounds(px, btnY, srW, btnH);
            px += srW + 2;
            podDividerXs[0] = static_cast<float>(px);
            px += 2;

            bufferSizeLabel.setBounds(px, btnY, bsW, btnH);
            px += bsW + 2;
            podDividerXs[1] = static_cast<float>(px);
            px += 2;

            engineStatusBadge.setBounds(px, btnY + 2, stW, btnH - 4);
            px += stW + 2;
            podDividerXs[2] = static_cast<float>(px);
            px += 2;

            cpuLoadLabel.setBounds(px, btnY, cpW, btnH);
        }

        // 2. Left zone: brand mark + flex preset bar + Presets menu
        int x = pad;
        titleLabel.setBounds(x, btnY, 38, btnH);
        x += 38 + 6;

        presetDividerX = static_cast<float>(x);
        x += 6;

        const int presetsMenuW = 58;
        const int minMidReserve = 128; // Guarantee space for primary control + MORE button
        const int maxPresetRight = (std::max)(x + presetsMenuW, podX - 10 - minMidReserve);

        for (size_t i = 0; i < presetButtons.size(); ++i)
        {
            auto& pb = *presetButtons[i];
            const int desiredW = pb.getDesiredWidth();
            const int roomNeededAfter = gap + presetsMenuW;
            if (x + desiredW + roomNeededAfter <= maxPresetRight)
            {
                pb.setVisible(true);
                pb.setBounds(x, btnY, desiredW, btnH);
                x += desiredW + gap;
            }
            else
            {
                pb.setVisible(false);
                pb.setBounds(0, 0, 0, 0);
            }
        }

        presetsMenuBtn.setVisible(true);
        presetsMenuBtn.setBounds(x, btnY, presetsMenuW, btnH);
        x += presetsMenuW + 8;

        // 3. Middle zone: priority-ordered tools/session controls with automatic overflow ("MORE")
        sessionDividerX = static_cast<float>(x);
        x += 8;

        const int midLimit = podX - 10;
        struct ActionSlot
        {
            int index;
            juce::TextButton* button;
            int width;
        };
        const ActionSlot actions[] = {
            { 0, &settingsBtn,       96 },
            { 1, &matrixBtn,        108 },
            { 2, &remoteBtn,         96 },
            { 3, &saveSessionBtn,    74 },
            { 4, &loadSessionBtn,    74 },
            { 5, &toolsBtn,          58 },
            { 6, &perfBtn,           94 },
            { 7, &stageInspectorBtn, 94 }
        };

        int totalAllW = 0;
        for (size_t i = 0; i < std::size(actions); ++i)
            totalAllW += actions[i].width + (i > 0 ? gap : 0);

        overflowActionIndices.clear();
        const int availMidW = midLimit - x;
        if (totalAllW <= availMidW)
        {
            moreBtn.setVisible(false);
            moreBtn.setBounds(0, 0, 0, 0);
            for (const auto& a : actions)
            {
                a.button->setVisible(true);
                a.button->setBounds(x, btnY, a.width, btnH);
                x += a.width + gap;
            }
        }
        else
        {
            constexpr int moreW = 56;
            const int itemsRightLimit = midLimit - moreW - gap;
            bool stopped = false;
            for (const auto& a : actions)
            {
                if (!stopped && (x + a.width <= itemsRightLimit))
                {
                    a.button->setVisible(true);
                    a.button->setBounds(x, btnY, a.width, btnH);
                    x += a.width + gap;
                }
                else
                {
                    stopped = true;
                    a.button->setVisible(false);
                    a.button->setBounds(0, 0, 0, 0);
                    overflowActionIndices.push_back(a.index);
                }
            }

            if (!overflowActionIndices.empty() && x + moreW <= midLimit)
            {
                moreBtn.setVisible(true);
                moreBtn.setBounds(x, btnY, moreW, btnH);
            }
            else
            {
                moreBtn.setVisible(false);
                moreBtn.setBounds(0, 0, 0, 0);
            }
        }
    }

    void TopBar::paint(juce::Graphics& g)
    {
        const auto bounds = getLocalBounds().toFloat();
        g.setColour(DSDLookAndFeel::getShellBgPanel());
        g.fillRect(bounds);

        g.setColour(DSDLookAndFeel::getShellLine());
        g.fillRect(0.0f, bounds.getBottom() - 1.0f, bounds.getWidth(), 1.0f);

        auto drawVertDivider = [&](float dx)
        {
            if (dx > 0.0f)
            {
                g.setColour(DSDLookAndFeel::getShellLine());
                g.drawVerticalLine(static_cast<int>(dx), 9.0f, bounds.getBottom() - 9.0f);
            }
        };
        drawVertDivider(presetDividerX);
        drawVertDivider(sessionDividerX);

        if (statusPodBounds.getWidth() > 0.0f)
        {
            g.setColour(DSDLookAndFeel::getShellBgBase());
            g.fillRoundedRectangle(statusPodBounds, 3.0f);
            g.setColour(DSDLookAndFeel::getShellLine());
            g.drawRoundedRectangle(statusPodBounds, 3.0f, 1.0f);

            for (float pdx : podDividerXs)
            {
                if (pdx > statusPodBounds.getX() && pdx < statusPodBounds.getRight())
                    g.drawVerticalLine(static_cast<int>(pdx), statusPodBounds.getY() + 4.0f, statusPodBounds.getBottom() - 4.0f);
            }
        }
    }
} // namespace dsd
