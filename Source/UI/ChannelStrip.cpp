#include "UI/ChannelStrip.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/PluginRackDialog.h"
#include "DSP/GainProcessor.h"
#include "Audio/AudioInputSource.h"
#include "Audio/MultiDeviceManager.h"
#include "Audio/AudioTypes.h"
#include "Params/ParamStore.h"
#include "DSP/FaderTaper.h"

namespace dsd
{
    // =========================================================================
    // Constructor
    // =========================================================================
    ChannelStrip::ChannelStrip(AudioChannel& channel, juce::AudioDeviceManager& deviceManager, ParamStore* paramStore)
        : channelRef(channel),
          devMgrRef(deviceManager),
          paramStoreRef(paramStore),
          topMeter(false, true)
    {
        // 1. Input device selector
        inputDeviceSelector.setComponentID("sourceSelector");
        inputDeviceSelector.setTextWhenNothingSelected("None");
        inputDeviceSelector.onBeforePopup = [this]() { refreshDeviceList(); };
        inputDeviceSelector.onChange = [this]() { onDeviceSelected(); };
        addAndMakeVisible(inputDeviceSelector);
        refreshDeviceList();

        // 2. CH badge (in OLED top-center)
        chNumberBadge.setText(juce::String::formatted("CH %02d", channelRef.getChannelID()),
                              juce::dontSendNotification);
        chNumberBadge.setJustificationType(juce::Justification::centred);
        chNumberBadge.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        chNumberBadge.setColour(juce::Label::backgroundColourId, juce::Colour(0xff122238));
        chNumberBadge.setColour(juce::Label::outlineColourId,    juce::Colour(0xff2563EB));
        chNumberBadge.setColour(juce::Label::textColourId,       juce::Colour(0xffD0E4FF));
        addAndMakeVisible(chNumberBadge);

        // 3. Fader dB readout (in OLED, top-right)
        faderReadout.setJustificationType(juce::Justification::centredRight);
        faderReadout.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        faderReadout.setColour(juce::Label::textColourId, DSDLookAndFeel::getAccentAmber());
        faderReadout.setTooltip("Channel fader level (dB)");
        {
            const float fd = channelRef.getFaderDb();
            faderReadout.setText(
                fd <= -59.5f ? "-inf dB" : (juce::String(fd, 1) + " dB"),
                juce::dontSendNotification);
        }
        addAndMakeVisible(faderReadout);

        // 4. Channel name label (in OLED, middle pill)
        channelNameLabel.setText(channelRef.getName(), juce::dontSendNotification);
        channelNameLabel.setJustificationType(juce::Justification::centred);
        channelNameLabel.setFont(juce::FontOptions(10.5f, juce::Font::bold));
        channelNameLabel.setColour(juce::Label::backgroundColourId, juce::Colour(0xff14171E));
        channelNameLabel.setColour(juce::Label::outlineColourId,    juce::Colour(0xff2B303C));
        channelNameLabel.setColour(juce::Label::textColourId,       DSDLookAndFeel::getTextOnOled());
        channelNameLabel.setEditable(true);
        channelNameLabel.setTooltip("Click to rename channel");
        channelNameLabel.onTextChange = [this]()
        {
            const std::string txt = channelNameLabel.getText().toStdString();
            if (paramStoreRef != nullptr)
                writeStringParam("name", txt);
            else
                channelRef.setName(txt);
        };
        addAndMakeVisible(channelNameLabel);

        // 5. PRE-GAIN numeric dBFS readout (in OLED, lower row)
        preGainDbfsReadout.setText("IN: -oo dBFS", juce::dontSendNotification);
        preGainDbfsReadout.setJustificationType(juce::Justification::centred);
        preGainDbfsReadout.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        preGainDbfsReadout.setColour(juce::Label::textColourId, juce::Colour(0xffC0C5CC));
        preGainDbfsReadout.setTooltip("Pre-gain peak level (dBFS)");
        addAndMakeVisible(preGainDbfsReadout);

        // 6. PRE-GAIN meter (Stage A) + stage A-D clip indication - horizontal segmented LED bar
        topMeter.setClipResetCallback([this]()
        {
            channelRef.resetAllStageClips();
            updateMeterFromAudio();
        });
        topMeter.setTooltip("PRE-GAIN meter with stage A-D clip indicator (click to clear clip)");
        addAndMakeVisible(topMeter);

        // 7. GAIN knob
        gainKnob.setValue(channelRef.getGainDb(), false);
        gainKnob.formatValue = [](double v)
        {
            const double rounded = std::abs(v) < 0.05 ? 0.0 : v;
            return (rounded > 0.0 ? "+" : "") + juce::String(rounded, 1) + " dB";
        };
        gainKnob.onValueChanged = [this](double db)
        {
            const float val = static_cast<float>(db);
            if (paramStoreRef != nullptr)
                writeFloatParam("gain", val);
            else
                channelRef.setGainDb(val);
        };
        gainKnob.setTooltip("GAIN: channel pre-gain (-20 dB to +20 dB)");
        addAndMakeVisible(gainKnob);

        // 8. PAN knob
        panKnob.setBipolar(true);
        panKnob.setValue(static_cast<double>(channelRef.getPan()), false);
        panKnob.formatValue = [](double v)
        {
            if (std::abs(v) < 0.02)
                return juce::String("C");
            if (v < 0.0)
                return "L " + juce::String(static_cast<int>(std::round(-v * 100.0)));
            return "R " + juce::String(static_cast<int>(std::round(v * 100.0)));
        };
        panKnob.onValueChanged = [this](double panVal)
        {
            const float val = static_cast<float>(panVal);
            if (paramStoreRef != nullptr)
                writeFloatParam("pan", val);
            else
                channelRef.setPan(val);
        };
        panKnob.setTooltip("PAN: constant-power stereo pan (-1 = L, 0 = C, +1 = R)");
        addAndMakeVisible(panKnob);

        // 9. All buttons
        setupButtons();

        // 10. Hardware fader
        fader.setValue(channelRef.getFaderDb(), juce::dontSendNotification);
        fader.setOnValueChanged([this](float db)
        {
            if (paramStoreRef != nullptr)
                writeFloatParam("fader", db);
            else
                channelRef.setFaderDb(db);
            faderReadout.setText(
                db <= -59.5f ? "-inf dB" : (juce::String(db, 1) + " dB"),
                juce::dontSendNotification);
        });
        addAndMakeVisible(fader);
    }

    ChannelStrip::~ChannelStrip()
    {
        if (activeRackWindow != nullptr)
        {
            activeRackWindow->setVisible(false);
            delete activeRackWindow.getComponent();
        }
    }

    // =========================================================================
    // Device list
    // =========================================================================
    void ChannelStrip::refreshDeviceList()
    {
        inputDeviceSelector.clear(juce::dontSendNotification);

        inputDeviceSelector.addItem("None", 1);

        inputDeviceSelector.addSectionHeading("[ Direct Hardware Inputs ]");
        inputDeviceSelector.addItem("Primary In 1 (Mic / L) [Clean Direct]", 10);
        inputDeviceSelector.addItem("Primary In 2 (R) [Clean Direct]",        11);
        inputDeviceSelector.addItem("Primary In 1+2 (Stereo) [Clean Direct]", 12);

        runningApps = WindowAudioCapture::getRunningApplications();
        if (!runningApps.empty())
        {
            inputDeviceSelector.addSectionHeading("[ Application Audio (OBS Style) ]");
            for (size_t i = 0; i < runningApps.size(); ++i)
            {
                juce::String label = runningApps[i].appName;
                if (runningApps[i].windowTitle.isNotEmpty())
                    label += " (" + runningApps[i].windowTitle.substring(0, 25) + ")";
                inputDeviceSelector.addItem(label, 500 + static_cast<int>(i));
            }
        }

        auto winInputs = MultiDeviceManager::getInstance().getAvailableInputDevices();
        if (!winInputs.isEmpty())
        {
            inputDeviceSelector.addSectionHeading("[ Windows Audio Devices ]");
            for (int i = 0; i < winInputs.size(); ++i)
                inputDeviceSelector.addItem(winInputs[i], 100 + i);
        }

        inputDeviceSelector.addSectionHeading("[ Test Tone Generators ]");
        inputDeviceSelector.addItem("Sine Wave (1 kHz)", 50);
        inputDeviceSelector.addItem("Pink Noise",        51);

        const juce::String cur = channelRef.getInputDeviceName();
        if (cur.isEmpty() || cur == "None")
            inputDeviceSelector.setSelectedId(1, juce::dontSendNotification);
        else if (cur.containsIgnoreCase("Mic / L") || cur.containsIgnoreCase("Primary In 1"))
            inputDeviceSelector.setSelectedId(10, juce::dontSendNotification);
        else if (cur.containsIgnoreCase("Primary In 2"))
            inputDeviceSelector.setSelectedId(11, juce::dontSendNotification);
        else if (cur.containsIgnoreCase("Stereo") && cur.containsIgnoreCase("Primary"))
            inputDeviceSelector.setSelectedId(12, juce::dontSendNotification);
        else if (cur.containsIgnoreCase("Sine"))
            inputDeviceSelector.setSelectedId(50, juce::dontSendNotification);
        else if (cur.containsIgnoreCase("Noise"))
            inputDeviceSelector.setSelectedId(51, juce::dontSendNotification);
        else
        {
            int foundId = -1;
            for (size_t i = 0; i < runningApps.size(); ++i)
            {
                if (runningApps[i].appName.equalsIgnoreCase(cur))
                    { foundId = 500 + static_cast<int>(i); break; }
            }
            if (foundId < 0)
            {
                for (int i = 0; i < winInputs.size(); ++i)
                {
                    if (winInputs[i] == cur)
                        { foundId = 100 + i; break; }
                }
            }
            if (foundId > 0)
                inputDeviceSelector.setSelectedId(foundId, juce::dontSendNotification);
            else
                inputDeviceSelector.setText(cur, juce::dontSendNotification);
        }
    }

    // =========================================================================
    // Sync UI from channel state
    // =========================================================================
    void ChannelStrip::updateUIFromChannel()
    {
        gainKnob.setValue(channelRef.getGainDb(), false);
        panKnob.setValue(static_cast<double>(channelRef.getPan()), false);

        const float fd = channelRef.getFaderDb();
        fader.setValue(fd, juce::dontSendNotification);
        faderReadout.setText(
            fd <= -59.5f ? "-inf dB" : (juce::String(fd, 1) + " dB"),
            juce::dontSendNotification);

        channelNameLabel.setText(channelRef.getName(), juce::dontSendNotification);

        // ON / OFF (mutually exclusive, independent of MUTE)
        const bool isOn = !channelRef.getDisableOutput();
        onBtn.setToggled(isOn, false);
        offBtn.setToggled(!isOn, false);

        // Console buttons
        muteBtn.setToggled(channelRef.getMute(), false);
        directMonitorBtn.setToggled(channelRef.getDirectMonitor(), false);
        phaseInvertBtn.setToggled(channelRef.getPhaseInvert(), false);
        monoBtn.setToggled(channelRef.getForceMono(), false);
        pflBtn.setToggled(channelRef.getPfl(), false);
        hpfBtn.setToggled(channelRef.getHpfEnabled(), false);
        padBtn.setToggled(channelRef.getPadEnabled(), false);
    }

    void ChannelStrip::selectInputSourceById(int itemId)
    {
        inputDeviceSelector.setSelectedId(itemId, juce::sendNotificationSync);
    }

    // =========================================================================
    // Device selection
    // =========================================================================
    void ChannelStrip::onDeviceSelected()
    {
        const int id = inputDeviceSelector.getSelectedId();

        if (id <= 1)
        {
            channelRef.setInputChannelIndex(-1);
            channelRef.setInputDeviceName("None");
            channelRef.setPendingAppCaptureExe("");
            channelRef.setInputSource(std::make_unique<NullInputSource>());
        }
        else if (id == 10)
        {
            // Primary In 1 (Mic / L centered to stereo) - Direct Hardware
            channelRef.setInputChannelIndex(0);
            channelRef.setInputDeviceName("Primary In 1 (Mic / L)");
            channelRef.setPendingAppCaptureExe("");
            channelRef.setInputSource(std::make_unique<HardwareInputSource>(0, -1));
        }
        else if (id == 11)
        {
            // Primary In 2 (Right channel centered to stereo) - Direct Hardware
            channelRef.setInputChannelIndex(1);
            channelRef.setInputDeviceName("Primary In 2 (R)");
            channelRef.setPendingAppCaptureExe("");
            channelRef.setInputSource(std::make_unique<HardwareInputSource>(1, -1));
        }
        else if (id == 12)
        {
            // Primary In 1+2 (Stereo pair) - Direct Hardware
            channelRef.setInputChannelIndex(0);
            channelRef.setInputDeviceName("Primary In 1+2 (Stereo)");
            channelRef.setPendingAppCaptureExe("");
            channelRef.setInputSource(std::make_unique<HardwareInputSource>(0, 1));
        }
        else if (id == 50)
        {
            channelRef.setInputChannelIndex(0);
            channelRef.setInputDeviceName("Sine Wave (1 kHz)");
            channelRef.setPendingAppCaptureExe("");
            auto sine = std::make_unique<SineInputSource>(1000.0f);
            sine->setEnabled(true);
            channelRef.setInputSource(std::move(sine));
        }
        else if (id == 51)
        {
            channelRef.setInputChannelIndex(0);
            channelRef.setInputDeviceName("Pink Noise");
            channelRef.setPendingAppCaptureExe("");
            channelRef.setInputSource(std::make_unique<NoiseInputSource>());
        }
        else if (id >= 500 && id < 500 + static_cast<int>(runningApps.size()))
        {
            // Application Audio Capture (OBS Style Process Loopback)
            const size_t appIdx = static_cast<size_t>(id - 500);
            const auto& app = runningApps[appIdx];
            channelRef.setInputChannelIndex(static_cast<int>(appIdx));
            channelRef.setInputDeviceName(app.appName.toStdString());
            channelRef.setPendingAppCaptureExe(app.appName.toStdString());
            channelRef.setInputSource(std::make_unique<WindowAudioCapture>(app.processId, app.appName));
        }
        else if (id >= 100 && id < 500)
        {
            const juce::String selectedName = inputDeviceSelector.getText();
            channelRef.setInputChannelIndex(id - 100);
            channelRef.setInputDeviceName(selectedName.toStdString());
            channelRef.setPendingAppCaptureExe("");

            const juce::String primaryName = MultiDeviceManager::getInstance().getPrimaryInputDeviceName();
            if (primaryName.isNotEmpty() && selectedName.equalsIgnoreCase(primaryName))
            {
                channelRef.setInputSource(std::make_unique<HardwareInputSource>(0, -1));
            }
            else
            {
                auto source = MultiDeviceManager::getInstance().createInputSourceFor(selectedName);
                channelRef.setInputSource(std::move(source));
            }
        }
    }

    void ChannelStrip::writeFloatParam(const char* suffix, float value) noexcept
    {
        if (paramStoreRef == nullptr)
            return;
        const std::string id = "ch." + std::to_string(channelRef.getChannelID()) + "." + suffix;
        paramStoreRef->setFloatById(id, value, ParamWriteSource::UI);
    }

    void ChannelStrip::writeBoolParam(const char* suffix, bool value) noexcept
    {
        if (paramStoreRef == nullptr)
            return;
        const std::string id = "ch." + std::to_string(channelRef.getChannelID()) + "." + suffix;
        paramStoreRef->setBoolById(id, value, ParamWriteSource::UI);
    }

    void ChannelStrip::writeStringParam(const char* suffix, const std::string& value)
    {
        if (paramStoreRef == nullptr)
            return;
        const std::string id = "ch." + std::to_string(channelRef.getChannelID()) + "." + suffix;
        paramStoreRef->setStringById(id, value, ParamWriteSource::UI);
    }

    // =========================================================================
    // Button setup
    // =========================================================================
    void ChannelStrip::setupButtons()
    {
        // ── ON / OFF buttons ─────────────────────────────────────────────
        const bool isOn = !channelRef.getDisableOutput();
        onBtn.setToggleMode(false);
        onBtn.setToggled(isOn, false);
        onBtn.setTooltip("ON: activates channel output. Uses supplied illuminated button.");
        onBtn.onClick = [this]()
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("on", true);
            else
                channelRef.setDisableOutput(false);
            onBtn.setToggled(true, false);
            offBtn.setToggled(false, false);
        };
        addAndMakeVisible(onBtn);

        offBtn.setToggleMode(false);
        offBtn.setToggled(!isOn, false);
        offBtn.setTooltip("OFF: deactivates channel output. Uses supplied unlit/illuminated button.");
        offBtn.onClick = [this]()
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("on", false);
            else
                channelRef.setDisableOutput(true);
            onBtn.setToggled(false, false);
            offBtn.setToggled(true, false);
        };
        addAndMakeVisible(offBtn);

        // ── MUTE button ──────────────────────────────────────────────────
        muteBtn.setToggled(channelRef.getMute(), false);
        muteBtn.setTooltip("MUTE: mutes post-fader output. Independent of ON/OFF.");
        muteBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("mute", state);
            else
                channelRef.setMute(state);
        };
        addAndMakeVisible(muteBtn);

        // ── PH button ────────────────────────────────────────────────────
        phaseInvertBtn.setToggled(channelRef.getPhaseInvert(), false);
        phaseInvertBtn.setTooltip("PH: phase / polarity invert (180 deg)");
        phaseInvertBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("phase", state);
            else
                channelRef.setPhaseInvert(state);
        };
        addAndMakeVisible(phaseInvertBtn);

        // ── MONO button ──────────────────────────────────────────────────
        monoBtn.setToggled(channelRef.getForceMono(), false);
        monoBtn.setTooltip("MONO: force mono sum (L+R)*0.5");
        monoBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("mono", state);
            else
                channelRef.setForceMono(state);
        };
        addAndMakeVisible(monoBtn);

        // ── PFL button ───────────────────────────────────────────────────
        pflBtn.setToggled(channelRef.getPfl(), false);
        pflBtn.setTooltip("PFL: Pre-Fader Listen - routes pre-fader / post-VST signal to monitor output. Mutually exclusive with DM.");
        pflBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("pfl", state);
            else
                channelRef.setPfl(state);
            if (state)
                directMonitorBtn.setToggled(false, false);
        };
        addAndMakeVisible(pflBtn);

        // ── HPF button ───────────────────────────────────────────────────
        hpfBtn.setButtonEnabled(true);
        hpfBtn.setToggled(channelRef.getHpfEnabled(), false);
        hpfBtn.setTooltip("HPF: 80 Hz 2nd-order Butterworth high-pass filter");
        hpfBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("hpf.on", state);
            else
                channelRef.setHpfEnabled(state);
        };
        addAndMakeVisible(hpfBtn);

        // ── PAD button ───────────────────────────────────────────────────
        padBtn.setButtonEnabled(true);
        padBtn.setToggled(channelRef.getPadEnabled(), false);
        padBtn.setTooltip("PAD: -20 dB input attenuation");
        padBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("pad", state);
            else
                channelRef.setPadEnabled(state);
        };
        addAndMakeVisible(padBtn);

        // ── VST rack button ──────────────────────────────────────────────
        vstRackBtn.setToggleMode(false);
        vstRackBtn.setTooltip("Open VST3 plugin rack for this channel");
        vstRackBtn.onClick = [this]() { openVstRackWindow(); };
        addAndMakeVisible(vstRackBtn);

        // ── DM button ────────────────────────────────────────────────────
        directMonitorBtn.setToggled(channelRef.getDirectMonitor(), false);
        directMonitorBtn.setTooltip("DM: Direct Monitor - routes post-fader / post-VST signal to monitor output. Mutually exclusive with PFL.");
        directMonitorBtn.onToggled = [this](bool state)
        {
            if (paramStoreRef != nullptr)
                writeBoolParam("dm", state);
            else
                channelRef.setDirectMonitor(state);
            if (state)
                pflBtn.setToggled(false, false);
        };
        addAndMakeVisible(directMonitorBtn);
    }

    // =========================================================================
    // Open VST rack window
    // =========================================================================
    void ChannelStrip::openVstRackWindow()
    {
        if (activeRackWindow != nullptr)
        {
            activeRackWindow->toFront(true);
            return;
        }
        activeRackWindow = new PluginRackWindow(
            "DSD Mixer - " + channelNameLabel.getText() + " VST3 Rack",
            channelRef,
            getTopLevelComponent());
    }

    // =========================================================================
    // Meter update (called from audio thread timer)
    // =========================================================================
    void ChannelStrip::updateMeterFromAudio()
    {
        const auto& mv = channelRef.getMeterInput();
        const float pL = mv.peakL.load(std::memory_order_relaxed);
        const float pR = mv.peakR.load(std::memory_order_relaxed);
        const float peakMax = juce::jmax(pL, pR);
        const float hL = mv.peakHoldL.load(std::memory_order_relaxed);
        const float hR = mv.peakHoldR.load(std::memory_order_relaxed);
        const bool  clip = channelRef.hasAnyStageClipped();

        topMeter.setMeterValues(pL, pR, hL, hR, clip);

        if (peakMax <= 0.001f)
        {
            preGainDbfsReadout.setText("IN: -oo dBFS", juce::dontSendNotification);
            preGainDbfsReadout.setColour(juce::Label::textColourId,
                                         clip ? DSDLookAndFeel::getMeterRed()
                                              : DSDLookAndFeel::getTextSecondary());
        }
        else
        {
            const float db = GainProcessor::linearToDb(peakMax);
            preGainDbfsReadout.setText("IN: " + juce::String(db, 1) + " dBFS",
                                       juce::dontSendNotification);
            if (clip || db >= -0.5f)
                preGainDbfsReadout.setColour(juce::Label::textColourId,
                                             DSDLookAndFeel::getMeterRed());
            else if (db >= -6.0f)
                preGainDbfsReadout.setColour(juce::Label::textColourId,
                                             DSDLookAndFeel::getMeterYellow());
            else
                preGainDbfsReadout.setColour(juce::Label::textColourId,
                                             DSDLookAndFeel::getMeterGreen());
        }

        const int vstCount = channelRef.getPluginRack().getNumPlugins();
        vstRackBtn.setText(vstCount > 0 ? "VST " + juce::String(vstCount) : "VST");
    }

    // =========================================================================
    // Layout — follows exact reference image proportions
    // =========================================================================
    void ChannelStrip::resized()
    {
        auto area = getLocalBounds().reduced(4, 4);

        // ── 1. Input selector at top (20px) ──────────────────────────
        inputDeviceSelector.setBounds(area.removeFromTop(20));
        area.removeFromTop(4);

        // ── 2. OLED display (82px) ────────────────────────────────────
        auto oledArea = area.removeFromTop(82);
        oledBounds = oledArea.toFloat();

        // Row 1: CH badge (left) + Fader dB readout (right) — 15px
        chNumberBadge.setBounds(oledArea.getX() + 18, oledArea.getY() + 4, 38, 15);
        faderReadout.setBounds(oledArea.getRight() - 48, oledArea.getY() + 4, 44, 15);

        // Row 2: Channel name pill box (centered) — 16px
        const int nameW = std::min(84, oledArea.getWidth() - 16);
        channelNameLabel.setBounds(oledArea.getCentreX() - nameW / 2, oledArea.getY() + 23, nameW, 16);

        // Row 3: IN: dBFS numeric text (centered) — 13px
        preGainDbfsReadout.setBounds(oledArea.getX() + 4, oledArea.getY() + 42, oledArea.getWidth() - 8, 13);

        // Row 4: Horizontal segmented LED meter bar — 21px
        topMeter.setBounds(oledArea.getX() + 6, oledArea.getY() + 57, oledArea.getWidth() - 12, 21);

        area.removeFromTop(5);

        // ── 3. GAIN knob (62px) ──────────────────────────────────────
        gainKnob.setBounds(area.removeFromTop(62));
        area.removeFromTop(4);

        // ── 4. PAN knob (left) + VST/DM buttons (right) — 46px ───────
        {
            auto panRow = area.removeFromTop(46);
            const int halfW = panRow.getWidth() / 2;
            panKnob.setBounds(panRow.removeFromLeft(halfW));

            auto btnSide = panRow;
            vstRackBtn.setBounds(btnSide.removeFromTop(20));
            btnSide.removeFromTop(3);
            directMonitorBtn.setBounds(btnSide.removeFromTop(20));
        }
        area.removeFromTop(4);

        // ── 5. Button matrix row 1: MUTE | PH | MONO (36px) ──────────
        {
            auto row1 = area.removeFromTop(36);
            const int btnW = (row1.getWidth() - 6) / 3;
            muteBtn.setBounds(row1.removeFromLeft(btnW));
            row1.removeFromLeft(3);
            phaseInvertBtn.setBounds(row1.removeFromLeft(btnW));
            row1.removeFromLeft(3);
            monoBtn.setBounds(row1);
        }
        area.removeFromTop(3);

        // ── 6. Button matrix row 2: PFL | HPF | PAD (36px) ───────────
        {
            auto row2 = area.removeFromTop(36);
            const int btnW = 33;
            pflBtn.setBounds(row2.removeFromLeft(btnW));
            row2.removeFromLeft(3);
            hpfBtn.setBounds(row2.removeFromLeft(btnW));
            row2.removeFromLeft(3);
            padBtn.setBounds(row2);
        }
        area.removeFromTop(4);

        // ── 7. ON / OFF buttons at bottom (50px) ──────────────────────
        area.removeFromBottom(2);
        auto botArea = area.removeFromBottom(50);
        const int halfW = (botArea.getWidth() - 6) / 2;
        onBtn.setBounds(botArea.removeFromLeft(halfW));
        botArea.removeFromLeft(6);
        offBtn.setBounds(botArea);

        area.removeFromBottom(4);

        // ── 8. Fader fills remaining space ────────────────────────────
        fader.setBounds(area);
    }

    // =========================================================================
    // Paint — console strip chassis
    // =========================================================================
    void ChannelStrip::paint(juce::Graphics& g)
    {
        auto bounds = getLocalBounds().toFloat();

        // 1. Light grey console chassis body
        g.setColour(DSDLookAndFeel::getConsoleStripBg());
        g.fillRoundedRectangle(bounds, 4.0f);

        // 2. Bevel border around entire strip
        g.setColour(DSDLookAndFeel::getConsoleBevel());
        g.drawRoundedRectangle(bounds, 4.0f, 1.2f);

        // 3. OLED display recessed black window
        if (oledBounds.getWidth() > 0)
        {
            g.setColour(DSDLookAndFeel::getOledBlack());
            g.fillRoundedRectangle(oledBounds, 3.5f);
            g.setColour(juce::Colour(0xff2A2E38));
            g.drawRoundedRectangle(oledBounds, 3.5f, 1.0f);

            // Red live indicator dot on left of CH badge
            const float dotX = oledBounds.getX() + 8.0f;
            const float dotY = oledBounds.getY() + 11.5f;

            // Outer red halo
            g.setColour(juce::Colour(0x35FF2020));
            g.fillEllipse(dotX - 5.0f, dotY - 5.0f, 10.0f, 10.0f);

            // Dark red bezel rim
            g.setColour(juce::Colour(0xff881010));
            g.fillEllipse(dotX - 3.8f, dotY - 3.8f, 7.6f, 7.6f);

            // Bright illuminated core
            g.setColour(juce::Colour(0xffFF2828));
            g.fillEllipse(dotX - 2.8f, dotY - 2.8f, 5.6f, 5.6f);

            // Specular lens highlight
            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.fillEllipse(dotX - 1.2f, dotY - 1.6f, 1.8f, 1.8f);
        }
    }

    juce::String ChannelStrip::dumpGeometryToml() const
    {
        auto fmtRect = [](const char* key, juce::Rectangle<float> r) -> juce::String
        {
            return juce::String(key) + " = { x = " + juce::String(r.getX(), 2)
                + ", y = " + juce::String(r.getY(), 2)
                + ", w = " + juce::String(r.getWidth(), 2)
                + ", h = " + juce::String(r.getHeight(), 2) + " }\n";
        };

        auto faderBounds = fader.getBounds().toFloat();
        auto& slider = const_cast<FaderComponent&>(fader).getSlider();
        auto sliderLocal = slider.getBounds().toFloat();
        auto sliderInStrip = sliderLocal.translated(faderBounds.getX(), faderBounds.getY());

        const float trackCenterX = std::floor(faderBounds.getX() + faderBounds.getWidth() * 0.50f);
        const float topPos = static_cast<float>(slider.getPositionOfValue(MAX_FADER_DB));
        const float botPos = static_cast<float>(slider.getPositionOfValue(MIN_FADER_DB));
        const float unityPos = static_cast<float>(slider.getPositionOfValue(0.0));
        const float trackY = faderBounds.getY() + sliderLocal.getY() + std::min(topPos, botPos);
        const float trackBot = faderBounds.getY() + sliderLocal.getY() + std::max(topPos, botPos);
        const float trackHeight = std::abs(botPos - topPos);
        const float capWidth = 25.0f;
        const float capHeight = 52.0f;
        const float capY = faderBounds.getY() + sliderLocal.getY() + unityPos - capHeight * 0.5f;

        juce::String out;
        out << "# Auto-generated by `DSD Mixer.exe --dump-strip-geometry` (SPEC_UI_REWORK section 2, G-UI-4)\n";
        out << "# Canonical logical pixels at 1.0x scale matching MainView / SnapshotGallery channel strip layout.\n\n";
        out << "[strip]\n";
        out << "width = " << getWidth() << ".0\n";
        out << "height = " << getHeight() << ".0\n";
        out << "padding = 4.0\n";
        out << "corner_radius = 4.0\n";
        out << "border_width = 1.2\n";
        out << "scale_factors = [1.0, 1.5, 2.0]\n\n";

        out << "[assets]\n";
        out << "knob = \"Knob.png\"\n";
        out << "fader_cap = \"Fader.png\"\n";
        out << "on_button = \"OnButton.png\"\n";
        out << "off_button = \"OffButton.png\"\n";
        out << "vst_button = \"BtnVst.png\"\n";
        out << "dm_button = \"BtnDm.png\"\n\n";

        out << "[colors]\n";
        out << "strip_bg = \"#D0D2D6\"\n";
        out << "bevel = \"#9DA0A8\"\n";
        out << "oled_black = \"#0A0B0D\"\n";
        out << "oled_border = \"#2A2E38\"\n";
        out << "text_primary = \"#2A2D33\"\n";
        out << "text_on_oled = \"#E8EAED\"\n";
        out << "accent_amber = \"#FFA000\"\n\n";

        out << "[rects]\n";
        out << fmtRect("input_selector", inputDeviceSelector.getBounds().toFloat());
        out << fmtRect("oled_panel", oledBounds);
        out << fmtRect("oled_ch_badge", chNumberBadge.getBounds().toFloat());
        out << fmtRect("oled_fader_readout", faderReadout.getBounds().toFloat());
        out << fmtRect("oled_name_label", channelNameLabel.getBounds().toFloat());
        out << fmtRect("oled_pre_gain_readout", preGainDbfsReadout.getBounds().toFloat());
        out << fmtRect("oled_top_meter", topMeter.getBounds().toFloat());
        out << fmtRect("gain_knob", gainKnob.getBounds().toFloat());
        out << fmtRect("pan_knob", panKnob.getBounds().toFloat());
        out << fmtRect("vst_btn", vstRackBtn.getBounds().toFloat());
        out << fmtRect("dm_btn", directMonitorBtn.getBounds().toFloat());
        out << fmtRect("mute_btn", muteBtn.getBounds().toFloat());
        out << fmtRect("ph_btn", phaseInvertBtn.getBounds().toFloat());
        out << fmtRect("mono_btn", monoBtn.getBounds().toFloat());
        out << fmtRect("pfl_btn", pflBtn.getBounds().toFloat());
        out << fmtRect("hpf_btn", hpfBtn.getBounds().toFloat());
        out << fmtRect("pad_btn", padBtn.getBounds().toFloat());
        out << fmtRect("fader", faderBounds);
        out << fmtRect("fader_slider", sliderInStrip);
        out << fmtRect("fader_track", juce::Rectangle<float>(trackCenterX - 2.5f, trackY, 5.0f, trackHeight));
        out << fmtRect("fader_cap_unity", juce::Rectangle<float>(trackCenterX - capWidth * 0.5f, capY, capWidth, capHeight));
        out << fmtRect("on_btn", onBtn.getBounds().toFloat());
        out << fmtRect("off_btn", offBtn.getBounds().toFloat());
        out << "\n[metrics]\n";
        out << "oled_clip_dot_x = " << juce::String(oledBounds.getX() + 8.0f, 2) << "\n";
        out << "oled_clip_dot_y = " << juce::String(oledBounds.getY() + 11.5f, 2) << "\n";
        out << "fader_track_center_x = " << juce::String(trackCenterX, 2) << "\n";
        out << "fader_top_screw_y = " << juce::String(trackY - 10.0f, 2) << "\n";
        out << "fader_bot_screw_y = " << juce::String(trackBot + 10.0f, 2) << "\n";
        out << "fader_screw_radius = 4.50\n";
        out << "knob_diameter = 36.00\n";
        out << "gain_knob_centre_x = " << juce::String(gainKnob.getX() + gainKnob.getWidth() * 0.40f, 2) << "\n";
        out << "gain_knob_centre_y = " << juce::String(gainKnob.getY() + 14.0f + 22.0f, 2) << "\n";
        out << "pan_knob_centre_x = " << juce::String(panKnob.getBounds().toFloat().getCentreX(), 2) << "\n";
        out << "pan_knob_centre_y = " << juce::String(panKnob.getY() + 20.0f, 2) << "\n\n";

        for (const auto& m : FaderTaper::kPrintedMarks)
        {
            const float yMark = faderBounds.getY() + sliderLocal.getY()
                              + static_cast<float>(slider.getPositionOfValue(m.db));
            out << "[[fader_marks]]\n";
            out << "label = \"" << m.label << "\"\n";
            out << "db = " << juce::String(m.db, 1) << "\n";
            out << "norm = " << juce::String(m.normalizedPos, 8) << "\n";
            out << "y_strip = " << juce::String(yMark, 2) << "\n\n";
        }

        return out;
    }

} // namespace dsd
