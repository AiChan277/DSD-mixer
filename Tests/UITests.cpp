#include "TestCheck.h"
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include "Channel/AudioChannel.h"
#include "DSP/GainProcessor.h"
#include "Session/AppSettings.h"
#include "Session/PresetManager.h"
#include "Application/UiSupervisor.h"
#include "Control/ControlServer.h"
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>
#include "UI/ChannelStrip.h"
#include "UI/DSDKnob.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/DSDSystemTray.h"
#include "UI/FaderComponent.h"
#include "UI/MainView.h"
#include "UI/MainWindow.h"
#include "UI/MeterComponent.h"
#include "Params/ParamStore.h"
#include "UI/PerformanceMonitorDialog.h"
#include "UI/WindowBounds.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <iostream>

static juce::MouseEvent makeWheelMouseEvent(juce::Component& target, juce::ModifierKeys mods)
{
    static juce::int64 nextTimeMs = 10000;
    const juce::Time t(++nextTimeMs);
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> pt(10.0f, 10.0f);
    return juce::MouseEvent(source, pt, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &target, &target, t, pt, t, 0, false);
}

static juce::MouseEvent makeDragMouseEvent(juce::Component& target, juce::Point<float> pt, juce::ModifierKeys mods = juce::ModifierKeys::leftButtonModifier)
{
    static juce::int64 nextDragTimeMs = 20000;
    const juce::Time t(++nextDragTimeMs);
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(source, pt, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &target, &target, t, pt, t, 0, false);
}

static void testMouseWheelHandling()
{
    std::cout << "[TEST] M0-05 Fader/knob wheel requires Ctrl; channel viewport scrolls on Shift or scrollbar..." << std::endl;

    juce::MouseWheelDetails wheelUp{};
    wheelUp.deltaY = 0.5f;
    juce::MouseWheelDetails wheelDown{};
    wheelDown.deltaY = -0.5f;

    // 1. Standalone FaderComponent & DSDKnob ignore wheel without Ctrl, respond with Ctrl
    {
        dsd::FaderComponent fader("TestFader");
        fader.setSize(40, 200);
        fader.setValue(0.0f, juce::dontSendNotification);

        fader.getSlider().mouseWheelMove(makeWheelMouseEvent(fader.getSlider(), juce::ModifierKeys()), wheelUp);
        CHECK(std::abs(fader.getValue() - 0.0f) < 0.001f);

        fader.getSlider().mouseWheelMove(makeWheelMouseEvent(fader.getSlider(), juce::ModifierKeys::ctrlModifier), wheelUp);
        CHECK(fader.getValue() > 0.05f);

        dsd::DSDKnob gain("GAIN", dsd::KnobStyle::GainKnob, dsd::MIN_GAIN_DB, dsd::MAX_GAIN_DB, 0.0);
        gain.setSize(60, 60);
        gain.mouseWheelMove(makeWheelMouseEvent(gain, juce::ModifierKeys()), wheelUp);
        CHECK(std::abs(gain.getValue() - 0.0) < 0.001);

        gain.mouseWheelMove(makeWheelMouseEvent(gain, juce::ModifierKeys::ctrlModifier), wheelUp);
        CHECK(gain.getValue() > 0.1);
    }

    // 2. MainView channel area: plain wheel over strip does nothing; Shift+wheel or wheel over scrollbar scrolls horizontally
    {
        dsd::AudioDeviceManager devMgr;
        dsd::AudioEngine engine;
        dsd::MainView mainView(devMgr, engine, nullptr);
        mainView.setSize(1280, 720);

        auto* strip0 = mainView.getFirstChannelStrip();
        CHECK(strip0 != nullptr);
        if (strip0 != nullptr)
        {
            auto& viewport = mainView.getChannelsViewport();
            auto& fader = strip0->getFader();
            auto& faderSlider = fader.getSlider();
            auto& gainKnob = strip0->getGainKnob();

            CHECK(viewport.getHorizontalScrollBar().isVisible());
            CHECK(viewport.getViewPositionX() == 0);

            // Plain wheel over fader and knob: neither moves value nor scrolls viewport
            faderSlider.mouseWheelMove(makeWheelMouseEvent(faderSlider, juce::ModifierKeys()), wheelDown);
            CHECK(std::abs(fader.getValue() - 0.0f) < 0.001f);
            CHECK(viewport.getViewPositionX() == 0);

            gainKnob.mouseWheelMove(makeWheelMouseEvent(gainKnob, juce::ModifierKeys()), wheelDown);
            CHECK(std::abs(gainKnob.getValue() - 0.0) < 0.001);
            CHECK(viewport.getViewPositionX() == 0);

            // Shift + wheel over fader: fader stays unchanged, viewport scrolls right
            faderSlider.mouseWheelMove(makeWheelMouseEvent(faderSlider, juce::ModifierKeys::shiftModifier), wheelDown);
            CHECK(std::abs(fader.getValue() - 0.0f) < 0.001f);
            CHECK(viewport.getViewPositionX() > 0);

            // Wheel directly over horizontal scrollbar (no modifiers): scrolls horizontally
            viewport.setViewPosition(0, 0);
            CHECK(viewport.getViewPositionX() == 0);
            auto& hbar = viewport.getHorizontalScrollBar();
            hbar.mouseWheelMove(makeWheelMouseEvent(hbar, juce::ModifierKeys()), wheelDown);
            CHECK(hbar.getCurrentRangeStart() > 0.0);
            CHECK(viewport.getViewPositionX() > 0);

            // Ctrl + wheel over fader: adjusts fader without scrolling viewport
            const int viewXBeforeCtrl = viewport.getViewPositionX();
            faderSlider.mouseWheelMove(makeWheelMouseEvent(faderSlider, juce::ModifierKeys::ctrlModifier), wheelUp);
            CHECK(fader.getValue() > 0.05f);
            CHECK(viewport.getViewPositionX() == viewXBeforeCtrl);
        }
    }

    std::cout << "[PASS] M0-05 Slider/knob wheel and viewport horizontal scroll handling passed." << std::endl;
}

static void testDialogWorkAreaClamping()
{
    std::cout << "[TEST] M0-06 Dialog bounds clamping for maximized main window at 1.0 and 2.0 scale..." << std::endl;

    struct ScaleCase
    {
        float scale;
        juce::Rectangle<int> workArea;
    };

    const ScaleCase cases[] = {
        { 1.0f, juce::Rectangle<int>(0, 0, 1920, 1032) },      // 1920x1080 @ 1.0 minus taskbar
        { 2.0f, juce::Rectangle<int>(0, 0, 960, 516) },        // 1920x1080 @ 2.0 minus taskbar
        { 2.0f, juce::Rectangle<int>(1920, 0, 640, 376) },     // Secondary 200% monitor work area
    };

    const juce::Point<int> dialogSizes[] = {
        { 520, 440 }, // Audio Device
        { 820, 620 }, // Routing Matrix
        { 780, 480 }, // Stage Meters
        { 580, 620 }, // Remote Control Server
        { 580, 480 }, // Plugin Rack
    };

    const juce::BorderSize<int> nativeFrame(32, 8, 8, 8);

    for (const auto& sc : cases)
    {
        // Simulated TopBar anchor at very top of maximized MainWindow (what used to push title bars above workArea)
        const auto mainMaximized = sc.workArea;
        for (const auto& dlgSize : dialogSizes)
        {
            const auto res = dsd::WindowBounds::computeClampedBounds(mainMaximized, sc.workArea, dlgSize, nativeFrame);
            CHECK(res.outerBounds.getX() >= sc.workArea.getX());
            CHECK(res.outerBounds.getY() >= sc.workArea.getY());
            CHECK(res.outerBounds.getRight() <= sc.workArea.getRight());
            CHECK(res.outerBounds.getBottom() <= sc.workArea.getBottom());
            // Title bar region [outer.y .. client.y) must be fully inside workArea
            CHECK(res.clientBounds.getY() - nativeFrame.getTop() >= sc.workArea.getY());
            CHECK(res.clientBounds.getWidth() >= 1 && res.clientBounds.getHeight() >= 1);
        }
    }

    // Live Win32 DialogWindow + maximized MainWindow verification on this host
    {
        dsd::AudioDeviceManager devMgr;
        dsd::AudioEngine engine;
        dsd::MainWindow mainWin("DSD Mixer Test", devMgr, engine, nullptr);
        mainWin.setFullScreen(false);
        const auto* disp = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        CHECK(disp != nullptr);
        if (disp != nullptr)
        {
            const auto workArea = disp->userArea;
            mainWin.setBounds(workArea);

            auto content = std::make_unique<juce::Component>();
            content->setSize(580, 620);

            juce::DialogWindow::LaunchOptions opts;
            opts.content.setOwned(content.release());
            opts.dialogTitle = "Test Clamped Dialog";
            opts.componentToCentreAround = &mainWin;
            opts.dialogBackgroundColour = juce::Colours::black;
            opts.escapeKeyTriggersCloseButton = true;
            opts.useNativeTitleBar = true;
            opts.resizable = false;

            std::unique_ptr<juce::DialogWindow> dlg(dsd::WindowBounds::launchClampedDialog(opts, &mainWin));
            CHECK(dlg != nullptr);
            if (dlg != nullptr)
            {
                juce::BorderSize<int> frame(32, 8, 8, 8);
                if (auto* peer = dlg->getPeer())
                    frame = peer->getFrameSize();
                const auto outer = frame.addedTo(dlg->getScreenBounds());
                CHECK(outer.getY() >= workArea.getY());
                CHECK(outer.getX() >= workArea.getX());
                CHECK(outer.getRight() <= workArea.getRight());
                CHECK(outer.getBottom() <= workArea.getBottom());
                dlg->exitModalState(0);
                dlg->setVisible(false);
            }
        }
    }

    std::cout << "[PASS] M0-06 Dialog work-area clamping verified at 1.0 and 2.0 scale." << std::endl;
}

static void testSineSourceFromStripMenu()
{
    std::cout << "[TEST] M0-04 Sine Wave (1 kHz) generator from ChannelStrip menu..." << std::endl;

    dsd::AudioChannel channel(1, "CH 01");
    channel.prepare(48000.0, 128);

    juce::AudioDeviceManager devMgr;
    dsd::ChannelStrip strip(channel, devMgr);
    strip.selectInputSourceById(50); // "Sine Wave (1 kHz)"

    juce::AudioBuffer<float> silentDeviceInput(2, 128);
    silentDeviceInput.clear();

    for (int block = 0; block < 4; ++block)
        channel.processBlock(silentDeviceInput, 128);

    const float peakL = channel.getMeterInput().peakL.load(std::memory_order_relaxed);
    const float peakR = channel.getMeterInput().peakR.load(std::memory_order_relaxed);
    const float dbL = dsd::GainProcessor::linearToDb(peakL);
    const float dbR = dsd::GainProcessor::linearToDb(peakR);

    CHECK(peakL > 0.0f);
    CHECK(std::abs(dbL - (-12.0f)) <= 0.1f);
    CHECK(std::abs(dbR - (-12.0f)) <= 0.1f);

    std::cout << "  Pre-gain meter: L=" << dbL << " dBFS, R=" << dbR << " dBFS" << std::endl;
    std::cout << "[PASS] M0-04 Sine Wave generator enabled and measured at -12 dBFS +/- 0.1 dB." << std::endl;
}

static void testPerformanceMonitorCaptureLabelRefresh()
{
    std::cout << "[TEST] M0-07 Performance Monitor capture-path label refreshes on every source change..." << std::endl;

    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128, 2);

    dsd::AudioDeviceManager devMgr;
    auto* ch0 = engine.getChannelManager().getChannel(0);
    auto* ch1 = engine.getChannelManager().getChannel(1);
    CHECK(ch0 != nullptr);
    CHECK(ch1 != nullptr);

    dsd::ChannelStrip strip0(*ch0, devMgr.getJuceManager());
    strip0.setSize(120, 620);

    dsd::PerformanceMonitorDialog perfDlg(engine);
    perfDlg.setSize(640, 900);

    auto pumpTimers = [&perfDlg]()
    {
        perfDlg.timerCallback();
    };

    // 0. Clean state (None)
    const juce::String noneText = perfDlg.getSourceInfoText();
    CHECK(noneText.contains("None"));
    CHECK(!noneText.contains("Sine"));
    CHECK(!noneText.contains("Pink Noise"));
    CHECK(!noneText.contains("Direct Hardware"));

    // 1. Switch to Sine Wave (1 kHz)
    strip0.selectInputSourceById(50);
    pumpTimers();
    const juce::String sineText = perfDlg.getSourceInfoText();
    CHECK(sineText != noneText);
    CHECK(sineText.contains("CH 01"));
    CHECK(sineText.contains("Sine"));
    CHECK(sineText.contains("1 kHz"));
    CHECK(!sineText.contains("Pink Noise"));
    CHECK(perfDlg.getPathBreakdown1Text().contains("Internal Generator"));

    // 2. Switch to Pink Noise
    strip0.selectInputSourceById(51);
    pumpTimers();
    const juce::String noiseText = perfDlg.getSourceInfoText();
    CHECK(noiseText != sineText);
    CHECK(noiseText.contains("CH 01"));
    CHECK(noiseText.contains("Pink Noise"));
    CHECK(!noiseText.contains("Sine"));
    CHECK(perfDlg.getPathBreakdown1Text().contains("Internal Generator"));

    // 3. Switch to direct hardware device input
    strip0.selectInputSourceById(10);
    pumpTimers();
    const juce::String hwText = perfDlg.getSourceInfoText();
    CHECK(hwText != noiseText);
    CHECK(hwText.contains("CH 01"));
    CHECK(hwText.contains("Direct Hardware"));
    CHECK(hwText.contains("Primary In 1"));
    CHECK(!hwText.contains("Pink Noise"));
    CHECK(perfDlg.getPathBreakdown1Text().contains("Direct Hardware"));

    // 4. Switch to secondary channel summary and back to None
    ch1->setInputDeviceName("Pink Noise");
    ch1->setInputSource(std::make_unique<dsd::NoiseInputSource>());
    pumpTimers();
    const juce::String multiText = perfDlg.getSourceInfoText();
    CHECK(multiText.contains("2 active"));
    CHECK(multiText.contains("CH 01"));
    CHECK(multiText.contains("CH 02"));
    CHECK(multiText.contains("Pink Noise"));

    ch1->setInputDeviceName("None");
    ch1->setInputSource(std::make_unique<dsd::NullInputSource>());
    strip0.selectInputSourceById(1);
    pumpTimers();
    const juce::String resetText = perfDlg.getSourceInfoText();
    CHECK(resetText.contains("None"));
    CHECK(!resetText.contains("Direct Hardware"));

    std::cout << "[PASS] M0-07 Performance Monitor capture-path labels track Sine -> Pink Noise -> device input -> None." << std::endl;
}

static void testDefaultBlockSizeOnWasapiAndSettingsPersistence()
{
    std::cout << "[TEST] M0-08 WASAPI default block size (128 or smallest >= 128) & AppSettings persistence..." << std::endl;

    auto& settings = dsd::AppSettings::getInstance();
    const auto priorSavedXml = settings.getAudioDeviceSetupXml();
    settings.clearAudioDeviceSetupXml();

    // 1. Fresh install on WASAPI GUI runtime
    dsd::AudioDeviceManager freshMgr;
    CHECK(freshMgr.initialize(2, 2, nullptr));
    auto* cur = freshMgr.getJuceManager().getCurrentAudioDevice();
    CHECK(cur != nullptr);
    const auto avail = cur->getAvailableBufferSizes();
    const int expectedFresh = dsd::AudioDeviceManager::selectPreferredDefaultBufferSize(avail, dsd::DEFAULT_BUFFER_SIZE);
    CHECK(freshMgr.getCurrentBufferSize() == expectedFresh);
    CHECK(expectedFresh >= 128 || !avail.contains(128));
    std::cout << "  WASAPI default device: " << cur->getName().toStdString()
              << ", bufferSize=" << expectedFresh << " smp" << std::endl;

    // 2. Existing settings in AppSettings are kept verbatim
    int altSize = expectedFresh;
    for (int sz : avail)
    {
        if (sz != expectedFresh && sz >= 256)
        {
            altSize = sz;
            break;
        }
    }
    if (altSize != expectedFresh)
    {
        auto customSetup = freshMgr.getJuceManager().getAudioDeviceSetup();
        customSetup.bufferSize = altSize;
        CHECK(freshMgr.getJuceManager().setAudioDeviceSetup(customSetup, true).isEmpty());
        auto stateXml = freshMgr.createStateXml();
        CHECK(stateXml != nullptr);

        settings.setAudioDeviceSetupXml(*stateXml);
        auto loadedXml = settings.getAudioDeviceSetupXml();
        CHECK(loadedXml != nullptr);

        dsd::AudioDeviceManager existingMgr;
        CHECK(existingMgr.initialize(2, 2, loadedXml.get()));
        CHECK(existingMgr.getCurrentBufferSize() == altSize);
        std::cout << "  Preserved existing saved bufferSize=" << existingMgr.getCurrentBufferSize() << " smp" << std::endl;
    }

    if (priorSavedXml != nullptr)
        settings.setAudioDeviceSetupXml(*priorSavedXml);
    else
        settings.clearAudioDeviceSetupXml();

    std::cout << "[PASS] M0-08 WASAPI default block size and AppSettings persistence passed." << std::endl;
}

static void testDeterministicSnapshotDeviceState()
{
    std::cout << "[TEST] M0-03 Deterministic snapshot device state independent of Windows audio hardware..." << std::endl;

    dsd::AudioDeviceManager snapMgr;
    CHECK(snapMgr.initializeForSnapshot());
    auto* dev = snapMgr.getJuceManager().getCurrentAudioDevice();
    CHECK(dev != nullptr);
    CHECK(dev->getTypeName() == "Reference Audio");
    CHECK(dev->getName() == "Reference Output (Ch 1-2)");
    CHECK(snapMgr.getCurrentSampleRate() == 48000.0);
    CHECK(snapMgr.getCurrentBufferSize() == 128);
    CHECK(snapMgr.getJuceManager().getAvailableDeviceTypes().size() == 1);

    std::cout << "[PASS] M0-03 Snapshot device state fixed at Reference Audio, 48000 Hz, 128 smp." << std::endl;
}

static void testFaderComponentTaperMatchesPrintedScale()
{
    std::cout << "[TEST] M1-05 FaderComponent printed-scale pixel positions match FaderTaper..." << std::endl;

    dsd::FaderComponent fader("TestFader");
    fader.setBounds(0, 0, 72, 240);
    fader.resized();

    auto& slider = fader.getSlider();
    const double topY = slider.getPositionOfValue(dsd::FaderTaper::kMaxScaleDb);
    const double botY = slider.getPositionOfValue(dsd::FaderTaper::kMinScaleDb);
    const double trackSpan = botY - topY;
    CHECK(trackSpan > 50.0);

    for (const auto& mark : dsd::FaderTaper::kPrintedMarks)
    {
        const double prop = slider.valueToProportionOfLength(mark.db);
        CHECK(std::abs(prop - mark.normalizedPos) < 1.0e-6);

        const double expectedY = botY - mark.normalizedPos * trackSpan;
        const double actualY = slider.getPositionOfValue(mark.db);
        CHECK(std::abs(actualY - expectedY) < 0.01);
    }

    std::cout << "[PASS] M1-05 All 10 FaderComponent printed marks align with FaderTaper (< 0.01 px)." << std::endl;
}

static void testGainKnobRangeSensitivityAndStageADClipVisibility()
{
    std::cout << "[TEST] M1-11 Gain knob range [-20, +20], drag sensitivity, and stage A-D clip indicator..." << std::endl;

    dsd::AudioDeviceManager devMgr;
    CHECK(devMgr.initializeForSnapshot());
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);

    dsd::MainView mainView(devMgr, engine, nullptr);
    mainView.setSize(1280, 720);

    auto* strip0 = mainView.getFirstChannelStrip();
    auto* ch0 = engine.getChannelManager().getChannel(0);
    CHECK(strip0 != nullptr);
    CHECK(ch0 != nullptr);
    if (strip0 == nullptr || ch0 == nullptr)
        return;

    auto& gainKnob = strip0->getGainKnob();
    gainKnob.setSize(80, 64);

    // 1. Gain bounds [-20, +20] dB matching printed scale; -20 dB prints "-20.0 dB" (not "-inf")
    gainKnob.setValue(-25.0, true);
    CHECK(std::abs(gainKnob.getValue() - (-20.0)) < 0.001);
    CHECK(gainKnob.formatValue(-20.0) == "-20.0 dB");
    gainKnob.setValue(25.0, true);
    CHECK(std::abs(gainKnob.getValue() - 20.0) < 0.001);
    CHECK(gainKnob.formatValue(20.0) == "+20.0 dB");

    // 2. Drag up 40 px from 0 dB moves modestly (~5.6 dB, well below +20 dB; fixes H3)
    gainKnob.setValue(0.0, true);
    const juce::Point<float> dragStart(40.0f, 50.0f);
    const juce::Point<float> drag40px(40.0f, 10.0f);
    gainKnob.mouseDown(makeDragMouseEvent(gainKnob, dragStart));
    gainKnob.mouseDrag(makeDragMouseEvent(gainKnob, drag40px));
    const double after40px = gainKnob.getValue();
    CHECK(after40px > 4.0 && after40px < 8.0);
    CHECK(std::abs(ch0->getGainDb() - static_cast<float>(after40px)) < 0.05f);

    // 3. Stage B / C / D clip lights topMeter clip LED and turns IN dBFS readout red
    auto& topMeter = strip0->getTopMeter();
    auto& preReadout = strip0->getPreGainReadoutLabel();
    topMeter.setBounds(0, 0, 106, 22);

    auto paintTopMeterAndCheckRedClip = [&topMeter]() -> bool
    {
        juce::Image img(juce::Image::ARGB, 106, 22, true);
        {
            juce::Graphics g(img);
            topMeter.paint(g);
        }
        int redPixels = 0;
        for (int y = 0; y < 8; ++y)
        {
            for (int x = 96; x < 106; ++x)
            {
                const auto c = img.getPixelAt(x, y);
                if (c.getAlpha() >= 240 && c.getRed() >= 230 && c.getGreen() <= 50 && c.getBlue() <= 90)
                    ++redPixels;
            }
        }
        return redPixels > 0;
    };

    // Baseline unclipped state: raw input -12 dBFS (0.25f)
    ch0->getMeterPreGain().peakL.store(0.25f, std::memory_order_relaxed);
    ch0->getMeterPreGain().peakR.store(0.25f, std::memory_order_relaxed);
    ch0->resetAllStageClips();
    strip0->updateMeterFromAudio();
    CHECK(!topMeter.isClipState());
    CHECK(!paintTopMeterAndCheckRedClip());

    for (dsd::MeterStage stage : { dsd::MeterStage::PostGain, dsd::MeterStage::PostVST, dsd::MeterStage::PostFader })
    {
        ch0->getMeter(stage).clipped.store(true, std::memory_order_relaxed);
        strip0->updateMeterFromAudio();
        CHECK(topMeter.isClipState());
        CHECK(preReadout.findColour(juce::Label::textColourId) == dsd::DSDLookAndFeel::getMeterRed());
        CHECK(paintTopMeterAndCheckRedClip());

        // Clicking topMeter resets clip state across all stages A..D
        topMeter.mouseDown(makeDragMouseEvent(topMeter, { 50.0f, 5.0f }));
        CHECK(!ch0->hasAnyStageClipped());
        CHECK(!topMeter.isClipState());
        CHECK(!paintTopMeterAndCheckRedClip());
    }

    std::cout << "[PASS] M1-11 Gain range [-20, +20], drag sensitivity, and stage A-D clip LED verified." << std::endl;
}

static void testUIWritesRouteThroughParamStore()
{
    std::cout << "[TEST] M2-02 UI controls write through ParamStore with ParamWriteSource::UI..." << std::endl;

    dsd::AudioDeviceManager devMgr;
    CHECK(devMgr.initializeForSnapshot());
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);
    auto& store = engine.getParamStore();

    dsd::MainView mainView(devMgr, engine, nullptr);
    mainView.setSize(1280, 720);

    auto* strip0 = mainView.getFirstChannelStrip();
    CHECK(strip0 != nullptr);
    if (strip0 == nullptr)
        return;

    strip0->getGainKnob().setValue(7.5, true);
    CHECK(std::abs(store.getFloatById("ch.1.gain") - 7.5f) < 1.0e-4f);
    CHECK(store.getLastSource(*store.findIndex("ch.1.gain")) == dsd::ParamWriteSource::UI);

    strip0->getPanKnob().setValue(-0.4, true);
    CHECK(std::abs(store.getFloatById("ch.1.pan") - (-0.4f)) < 1.0e-4f);
    CHECK(store.getLastSource(*store.findIndex("ch.1.pan")) == dsd::ParamWriteSource::UI);

    strip0->getFader().setValue(-12.0f, juce::sendNotificationSync);
    CHECK(std::abs(store.getFloatById("ch.1.fader") - (-12.0f)) < 1.0e-4f);
    CHECK(store.getLastSource(*store.findIndex("ch.1.fader")) == dsd::ParamWriteSource::UI);

    std::cout << "[PASS] M2-02 MainView ChannelStrip writes verified through ParamStore (UI tag)." << std::endl;
}

static void checkComponentTreeNoChildOverlapG_UI_6(const juce::Component& parent, const juce::String& label)
{
    const auto bounds = parent.getLocalBounds();
    const int n = parent.getNumChildComponents();
    for (int i = 0; i < n; ++i)
    {
        const auto* ci = parent.getChildComponent(i);
        if (ci == nullptr || !ci->isVisible())
            continue;
        CHECK(!ci->getBounds().isEmpty());
        CHECK(bounds.contains(ci->getBounds()));
        for (int j = i + 1; j < n; ++j)
        {
            const auto* cj = parent.getChildComponent(j);
            if (cj == nullptr || !cj->isVisible())
                continue;
            if (ci->getBounds().intersects(cj->getBounds()))
            {
                std::cerr << "  [G-UI-6 OVERLAP] " << label << ": child " << i << " "
                          << ci->getBounds().toString() << " intersects child " << j << " "
                          << cj->getBounds().toString() << std::endl;
                CHECK(false);
            }
        }
    }
}

static void testTopBarPresetBarAndNoOverlapM310()
{
    std::cout << "[TEST] M3-10 TopBar preset bar (4 modes + user presets, active/modified dot, Ctrl+1..9, G-UI-6 overlap check)..." << std::endl;

    dsd::AudioDeviceManager devMgr;
    CHECK(devMgr.initializeForSnapshot());
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);
    engine.getSnapshotEngine().recordRecallLatencyNonRt(1.42);

    dsd::MainView mainView(devMgr, engine, nullptr);
    auto& topBar = mainView.getTopBar();
    auto& pm = engine.getPresetManager();

    // 1. Default 4 modes at 1920x1080
    mainView.setSize(1920, 1080);
    CHECK(topBar.getVisiblePresetButtonCount() == 4);
    CHECK(!topBar.hasAnyVisibleControlOverlap());
    checkComponentTreeNoChildOverlapG_UI_6(topBar, "TopBar_4modes_1920");

    // 2. Ctrl+1..4 recall shortcuts + active highlight + modified dot rendering
    CHECK(mainView.keyPressed(juce::KeyPress('2', juce::ModifierKeys::ctrlModifier, 0), &mainView));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeChatId);
    CHECK(!pm.isActivePresetModified());

    CHECK(mainView.keyPressed(juce::KeyPress('1', juce::ModifierKeys::ctrlModifier, 0), &mainView));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeSingingId);
    CHECK(!pm.isActivePresetModified());

    auto* strip0 = mainView.getFirstChannelStrip();
    CHECK(strip0 != nullptr);
    strip0->getFader().setValue(-11.0f, juce::sendNotificationSync);
    topBar.updateStats();
    CHECK(pm.isActivePresetModified());

    // Render active modified button & verify both accent orange (#FF9100) and dark ink (#121417) pixels appear
    const auto activeRect = topBar.getPresetButtonBounds(0);
    CHECK(!activeRect.isEmpty());
    {
        juce::Image img(juce::Image::ARGB, topBar.getWidth(), topBar.getHeight(), true, juce::SoftwareImageType{});
        {
            juce::Graphics g(img);
            topBar.paintEntireComponent(g, true);
        }

        int accentPixels = 0;
        int darkDotOrTextPixels = 0;
        const auto accent = dsd::DSDLookAndFeel::getShellAccent();
        const auto darkCol = dsd::DSDLookAndFeel::getShellBgBase();
        for (int y = activeRect.getY() + 2; y < activeRect.getBottom() - 2; ++y)
        {
            for (int x = activeRect.getX() + 2; x < activeRect.getRight() - 2; ++x)
            {
                const auto p = img.getPixelAt(x, y);
                if (p == accent)
                    ++accentPixels;
                else if (std::abs(p.getRed() - darkCol.getRed()) <= 16
                         && std::abs(p.getGreen() - darkCol.getGreen()) <= 16
                         && std::abs(p.getBlue() - darkCol.getBlue()) <= 16)
                    ++darkDotOrTextPixels;
            }
        }
        CHECK(accentPixels > 50);
        CHECK(darkDotOrTextPixels > 20);
    }

    // Tooltip quotes shortcut and measured recall time
    engine.getSnapshotEngine().recordRecallLatencyNonRt(1.42);
    topBar.refreshPresetBar();
    auto* btn0 = topBar.getChildComponent(1); // check presets tooltip via child iteration
    bool foundTimingTooltip = false;
    for (int i = 0; i < topBar.getNumChildComponents(); ++i)
    {
        if (auto* ttc = dynamic_cast<juce::TooltipClient*>(topBar.getChildComponent(i)))
        {
            const auto tip = ttc->getTooltip();
            if (tip.contains("Singing") && tip.contains("Ctrl+1") && tip.contains("1.42 ms"))
            {
                foundTimingTooltip = true;
                break;
            }
        }
    }
    (void) btn0;
    CHECK(foundTimingTooltip);

    // 3. Add user presets, recall Ctrl+5, verify buildPresetsMenu & G-UI-6 overlap checks at ALL widths
    dsd::PresetScope userScope;
    CHECK(pm.captureCurrentAsPreset("user.acoustic", "Acoustic", userScope, 3.0, false));
    CHECK(pm.captureCurrentAsPreset("user.late_night_stream", "LateNight", userScope, 3.0, false));
    topBar.refreshPresetBar();
    CHECK(mainView.keyPressed(juce::KeyPress('5', juce::ModifierKeys::ctrlModifier, 0), &mainView));
    CHECK(pm.getActivePresetId() == "user.acoustic");

    const struct { int w; int h; const char* name; } kWidths[] = {
        { 1280, 720,  "1280x720" },
        { 1920, 1080, "1920x1080" },
        { 2560, 1440, "2560x1440" }
    };

    for (const auto& sz : kWidths)
    {
        mainView.setSize(sz.w, sz.h);
        topBar.updateStats();
        CHECK(!topBar.hasAnyVisibleControlOverlap());
        checkComponentTreeNoChildOverlapG_UI_6(topBar, juce::String("TopBar_") + sz.name);
        checkComponentTreeNoChildOverlapG_UI_6(mainView, juce::String("MainView_") + sz.name);
        CHECK(topBar.getVisiblePresetButtonCount() >= 4);
    }

    std::cout << "[PASS] M3-10 TopBar preset bar, Ctrl+1..9, active/modified dot, and G-UI-6 zero-overlap verified." << std::endl;
}

static void testRemoteOnlySystemTrayOpenUiM311()
{
    std::cout << "[TEST] M3-11 Remote-only tray ('Open UI' without MainWindow) & lazy window open..." << std::endl;

    dsd::AudioDeviceManager devMgr;
    CHECK(devMgr.initializeForSnapshot());
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);

    std::unique_ptr<dsd::MainWindow> win;
    int openCalls = 0;
    dsd::DSDSystemTray tray(
        nullptr,
        [&]() -> dsd::MainWindow* { return win.get(); },
        [&]() -> dsd::MainWindow*
        {
            ++openCalls;
            if (win == nullptr)
                win = std::make_unique<dsd::MainWindow>("DSD Mixer", devMgr, engine, nullptr);
            win->setVisible(true);
            win->toFront(true);
            return win.get();
        },
        true);

    auto menuBefore = tray.buildContextMenu();
    bool sawOpenUi = false;
    bool sawRemoteOnlyStatus = false;
    {
        juce::PopupMenu::MenuItemIterator it(menuBefore);
        while (it.next())
        {
            const auto& item = it.getItem();
            if (item.text == "Open UI")
                sawOpenUi = true;
            if (item.text.contains("Remote-Only Engine"))
                sawRemoteOnlyStatus = true;
        }
    }
    CHECK(sawOpenUi && sawRemoteOnlyStatus);
    CHECK(win == nullptr);

    // Double-clicking the tray icon opens MainWindow lazily
    tray.mouseDoubleClick(makeDragMouseEvent(tray, { 4.0f, 4.0f }));
    CHECK(openCalls == 1 && win != nullptr && win->isVisible());

    auto menuAfter = tray.buildContextMenu();
    bool sawHide = false;
    {
        juce::PopupMenu::MenuItemIterator it(menuAfter);
        while (it.next())
        {
            if (it.getItem().text == "Hide DSD Mixer")
                sawHide = true;
        }
    }
    CHECK(sawHide);

    std::cout << "[PASS] M3-11 Remote-only tray ('Open UI') and lazy MainWindow open verified." << std::endl;
}

static void testUiSupervisorTrayIntegrationM504()
{
    std::cout << "[TEST] M5-04 Tray supervisor items (Restart UI, Remote-Only web URL, 4032 mismatch)..." << std::endl;
    ix::initNetSystem();

    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);
    dsd::control::ControlServer controlServer(engine, 9194);
    const bool wsOk = controlServer.start(9194, "127.0.0.1", false);
    CHECK(wsOk);

    // Stage a real existing executable path (ui/target/release/dsd-mixer-ui.exe if present, else current exe)
    const auto selfExe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    dsd::UiSupervisor supervisor;
    dsd::UiSupervisorConfig cfg;
    cfg.uiExecutable = selfExe;
    supervisor.configure(cfg);

    dsd::DSDSystemTray tray(
        &controlServer,
        []() -> dsd::MainWindow* { return nullptr; },
        []() -> dsd::MainWindow* { return nullptr; },
        true);
    tray.setUiSupervisor(&supervisor);

    auto hasItemContaining = [&](const juce::PopupMenu& menu, const juce::String& needle) {
        juce::PopupMenu::MenuItemIterator it(menu);
        while (it.next())
        {
            if (it.getItem().text.contains(needle))
                return true;
        }
        return false;
    };

    const auto baseMenu = tray.buildContextMenu();
    CHECK(hasItemContaining(baseMenu, "Open UI"));
    CHECK(hasItemContaining(baseMenu, "Restart UI"));
    CHECK(hasItemContaining(baseMenu, "Mode: Remote-Only Engine"));
    CHECK(hasItemContaining(baseMenu, "Web Client: http://127.0.0.1:9194"));

    // Simulate 4032 protocol mismatch -> tray shows "UI version mismatch" (ARCH 12.4)
    supervisor.notifyProtocolVersionMismatch(1, "DSDCP");
    tray.refreshStatusFromSupervisor();
    const auto mismatchMenu = tray.buildContextMenu();
    CHECK(hasItemContaining(mismatchMenu, "UI version mismatch"));

    controlServer.stop();
    std::cout << "[PASS] M5-04 Tray supervisor items passed." << std::endl;
}

static int countImageDiffPixels(const juce::Image& a, const juce::Image& b)
{
    if (!a.isValid() || !b.isValid() || a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight())
        return -1;
    int diff = 0;
    for (int y = 0; y < a.getHeight(); ++y)
    {
        for (int x = 0; x < a.getWidth(); ++x)
        {
            if (a.getPixelAt(x, y) != b.getPixelAt(x, y))
                ++diff;
        }
    }
    return diff;
}

static void testTrayFullBehaviourM512()
{
    std::cout << "[TEST] M5-12 Engine tray TR-0..TR-6 (UI-stopped ops, TR-1 hint, TR-2 click, TR-3 tooltip, TR-4 menu, TR-5 exit confirm, TR-6 icons)..." << std::endl;
    ix::initNetSystem();

    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);
    engine.getPresetManager().ensureBuiltInModes();
    engine.getPresetManager().setChannelRole(0, dsd::ChannelRole::MainMic);

    dsd::control::ControlServer controlServer(engine, 9193);
    controlServer.setPin("492817");
    CHECK(controlServer.start(9193, "127.0.0.1", false));

    // Supervisor configured with UI process stopped (TR-0)
    dsd::UiSupervisor supervisor;
    dsd::UiSupervisorConfig cfg;
    cfg.uiExecutable = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    supervisor.configure(cfg);

    int openCount = 0;
    std::unique_ptr<dsd::MainWindow> dummyNil;
    dsd::DSDSystemTray tray(
        &controlServer,
        [&]() -> dsd::MainWindow* { return dummyNil.get(); },
        [&]() -> dsd::MainWindow* { return nullptr; },
        true);
    // Point click handler cleanly to track UI-open invocations while testing MainWindow/Rust open hook
    dsd::DSDSystemTray clickTray(
        &controlServer,
        []() -> dsd::MainWindow* { return nullptr; },
        [&]() -> dsd::MainWindow* { ++openCount; return nullptr; },
        true);

    tray.setAudioEngine(&engine);
    tray.setUiSupervisor(&supervisor);

    // TR-2: Single left-click and double-click both invoke open/focus on clickTray
    clickTray.mouseDown(makeDragMouseEvent(clickTray, { 4.0f, 4.0f }, juce::ModifierKeys::leftButtonModifier));
    CHECK(openCount == 1);
    clickTray.mouseDoubleClick(makeDragMouseEvent(clickTray, { 4.0f, 4.0f }, juce::ModifierKeys::leftButtonModifier));
    CHECK(openCount == 2);

    // TR-1: First minimize-to-tray shows hint once and persists via AppSettings (restored afterwards per R-16)
    const bool prevHint = dsd::AppSettings::getInstance().getHasShownTrayMinimizeHint();
    dsd::AppSettings::getInstance().setHasShownTrayMinimizeHint(false);
    tray.notifyMinimizedToTray(true);
    CHECK(dsd::AppSettings::getInstance().getHasShownTrayMinimizeHint());
    CHECK(tray.getMinimizeNotificationsShownCountForTest() == 1);
    tray.notifyMinimizedToTray(true);
    CHECK(tray.getMinimizeNotificationsShownCountForTest() == 1);
    dsd::AppSettings::getInstance().setHasShownTrayMinimizeHint(prevHint);

    // TR-0 & TR-4: Menu & Presets submenu work with UI process stopped
    const auto menuBefore = tray.buildContextMenu();
    bool sawPresetsSub = false, sawMuteMic = false, sawBrb = false, sawTalkback = false, sawRec = false, sawExit = false;
    bool sawRadio = false, sawSinging = false;
    int radioItemId = -1;
    {
        juce::PopupMenu::MenuItemIterator it(menuBefore);
        while (it.next())
        {
            const auto& item = it.getItem();
            if (item.text == "Presets" && item.subMenu != nullptr)
            {
                sawPresetsSub = true;
                juce::PopupMenu::MenuItemIterator sub(*item.subMenu);
                while (sub.next())
                {
                    const auto& pItem = sub.getItem();
                    if (pItem.text.startsWith("Singing")) sawSinging = true;
                    if (pItem.text.startsWith("Radio"))
                    {
                        sawRadio = true;
                        radioItemId = pItem.itemID;
                    }
                }
            }
            if (item.text == "Mute Main Mic") sawMuteMic = true;
            if (item.text.startsWith("BRB")) sawBrb = true;
            if (item.text.startsWith("Talkback")) sawTalkback = true;
            if (item.text.startsWith("Record")) sawRec = true;
            if (item.text == "Exit DSD Mixer") sawExit = true;
        }
    }
    CHECK(sawPresetsSub && sawSinging && sawRadio && radioItemId >= 200);
    CHECK(sawMuteMic && sawBrb && sawTalkback && sawRec && sawExit);

    // Recall "Radio" preset while UI is stopped -> verify active preset and tick
    tray.handleMenuResult(radioItemId);
    CHECK(engine.getPresetManager().getActivePresetId() == dsd::PresetManager::kModeRadioId);

    bool radioTicked = false;
    const auto menuAfterPreset = tray.buildContextMenu();
    {
        juce::PopupMenu::MenuItemIterator it(menuAfterPreset);
        while (it.next())
        {
            const auto& item = it.getItem();
            if (item.text == "Presets" && item.subMenu != nullptr)
            {
                juce::PopupMenu::MenuItemIterator sub(*item.subMenu);
                while (sub.next())
                {
                    if (sub.getItem().text.startsWith("Radio") && sub.getItem().isTicked)
                        radioTicked = true;
                }
            }
        }
    }
    CHECK(radioTicked);

    // Toggle Mute Main Mic via tray (item 11) -> ch 0 mute flips without UI process
    CHECK(!engine.getChannelManager().getChannel(0)->getMute());
    tray.handleMenuResult(11);
    CHECK(engine.getChannelManager().getChannel(0)->getMute());
    tray.handleMenuResult(11);
    CHECK(!engine.getChannelManager().getChannel(0)->getMute());

    // TR-3: Tooltip summary
    bool fakeLive = false;
    bool fakeRec = false;
    tray.setLiveStateQuery([&]() { return fakeLive; });
    tray.setRecordingStateQuery([&]() { return fakeRec; });
    const auto tipIdle = tray.buildStatusTooltip();
    CHECK(tipIdle.contains("Preset: Radio"));
    CHECK(tipIdle.contains("DSP:"));
    CHECK(tipIdle.contains("Clients: 0"));
    fakeLive = true;
    fakeRec = true;
    const auto tipLiveRec = tray.buildStatusTooltip();
    CHECK(tipLiveRec.contains("[LIVE]"));
    CHECK(tipLiveRec.contains("[REC]"));
    fakeLive = false;
    fakeRec = false;

    // M6-08: Tray Lock Surface toggle (item 15) works with UI stopped
    CHECK(!engine.isSurfaceLocked());
    tray.handleMenuResult(15);
    CHECK(engine.isSurfaceLocked());
    CHECK(tray.buildStatusTooltip().contains("[LOCK]"));
    tray.handleMenuResult(15);
    CHECK(!engine.isSurfaceLocked());

    // TR-5: Exit confirmation when idle vs LIVE / remote clients connected
    int quitCount = 0;
    int promptCount = 0;
    bool confirmAnswer = false;
    tray.setQuitActionForTest([&]() { ++quitCount; });
    tray.setExitConfirmationPromptForTest([&](const juce::String&) { ++promptCount; return confirmAnswer; });

    CHECK(!tray.shouldConfirmBeforeExit());
    tray.handleMenuResult(99);
    CHECK(quitCount == 1 && promptCount == 0);

    fakeLive = true;
    CHECK(tray.shouldConfirmBeforeExit());
    confirmAnswer = false;
    tray.handleMenuResult(99);
    CHECK(promptCount == 1 && quitCount == 1); // cancelled!
    confirmAnswer = true;
    tray.handleMenuResult(99);
    CHECK(promptCount == 2 && quitCount == 2); // confirmed!
    fakeLive = false;

    // Connect a real authenticated WebSocket client -> TR-5 requires confirmation
    {
        ix::WebSocket ws;
        ws.disableAutomaticReconnection();
        ws.setUrl("ws://127.0.0.1:9193");
        std::atomic<bool> wsAuthed{false};
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Open)
                ws.send("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"tray-client\",\"type\":\"tablet\"},\"auth\":{\"pin\":\"492817\"}}");
            else if (msg->type == ix::WebSocketMessageType::Message)
            {
                const auto v = juce::JSON::parse(juce::String(msg->str));
                if (v["type"].toString() == "welcome")
                    wsAuthed.store(true);
            }
        });
        ws.start();
        for (int i = 0; i < 200 && !wsAuthed.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        CHECK(wsAuthed.load());
        CHECK(tray.shouldConfirmBeforeExit());
        CHECK(tray.buildExitConfirmationMessage().contains("remote client"));
        CHECK(tray.buildStatusTooltip().contains("Clients: 1"));
        ws.stop();
    }

    // TR-6: Three static alarm icon variants are valid and visually distinct
    const auto imgNormal = tray.getIconForState(dsd::TrayAlarmState::Normal);
    const auto imgWarn   = tray.getIconForState(dsd::TrayAlarmState::Warning);
    const auto imgAlarm  = tray.getIconForState(dsd::TrayAlarmState::Alarm);
    CHECK(countImageDiffPixels(imgNormal, imgWarn) > 10);
    CHECK(countImageDiffPixels(imgNormal, imgAlarm) > 10);
    CHECK(countImageDiffPixels(imgWarn, imgAlarm) > 10);

    CHECK(tray.getCurrentAlarmState() == dsd::TrayAlarmState::Normal);
    supervisor.notifyProtocolVersionMismatch(1, "DSDCP");
    tray.refreshStatusFromEngineAndSupervisor();
    CHECK(tray.getCurrentAlarmState() == dsd::TrayAlarmState::Alarm);
    supervisor.resetCircuitBreaker();
    engine.getPerformanceStats().currentLoadPercent.store(82.0f, std::memory_order_relaxed);
    tray.setUiSupervisor(nullptr);
    CHECK(tray.getCurrentAlarmState() == dsd::TrayAlarmState::Warning);

    controlServer.stop();
    std::cout << "[PASS] M5-12 Engine tray TR-0..TR-6 verified." << std::endl;
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceGui;

    std::string filter;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg(argv[i]);
        if (arg.rfind("--filter=", 0) == 0)
            filter = arg.substr(9);
        else if (filter.empty() && !arg.empty() && arg[0] != '-')
            filter = arg;
    }

    auto maybeRun = [&](const char* name, auto&& fn)
    {
        if (filter.empty() || std::string(name).find(filter) != std::string::npos)
            fn();
    };

    std::cout << "=================================================" << std::endl;
    std::cout << " DSD Mixer - UI Component & Interaction Tests    " << std::endl;
    std::cout << "=================================================" << std::endl;

    maybeRun("testSineSourceFromStripMenu", testSineSourceFromStripMenu);
    maybeRun("testMouseWheelHandling", testMouseWheelHandling);
    maybeRun("testDialogWorkAreaClamping", testDialogWorkAreaClamping);
    maybeRun("testPerformanceMonitorCaptureLabelRefresh", testPerformanceMonitorCaptureLabelRefresh);
    maybeRun("testDefaultBlockSizeOnWasapiAndSettingsPersistence", testDefaultBlockSizeOnWasapiAndSettingsPersistence);
    maybeRun("testDeterministicSnapshotDeviceState", testDeterministicSnapshotDeviceState);
    maybeRun("testFaderComponentTaperMatchesPrintedScale", testFaderComponentTaperMatchesPrintedScale);
    maybeRun("testGainKnobRangeSensitivityAndStageADClipVisibility", testGainKnobRangeSensitivityAndStageADClipVisibility);
    maybeRun("testUIWritesRouteThroughParamStore", testUIWritesRouteThroughParamStore);
    maybeRun("testTopBarPresetBarAndNoOverlapM310", testTopBarPresetBarAndNoOverlapM310);
    maybeRun("testRemoteOnlySystemTrayOpenUiM311", testRemoteOnlySystemTrayOpenUiM311);
    maybeRun("testUiSupervisorTrayIntegrationM504", testUiSupervisorTrayIntegrationM504);
    maybeRun("testTrayFullBehaviourM512", testTrayFullBehaviourM512);

    dsd::AppSettings::getInstance().shutdown();

    std::cout << "=================================================" << std::endl;
    std::cout << " UI Tests Finished                               " << std::endl;
    std::cout << "=================================================" << std::endl;

    return dsd_test::exitCode();
}
