#include "TestCheck.h"
#include "Channel/AudioChannel.h"
#include "DSP/GainProcessor.h"
#include "Session/AppSettings.h"
#include "UI/ChannelStrip.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <iostream>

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

int main()
{
    juce::ScopedJuceInitialiser_GUI juceGui;

    std::cout << "=================================================" << std::endl;
    std::cout << " DSD Mixer - UI Component & Interaction Tests    " << std::endl;
    std::cout << "=================================================" << std::endl;

    testSineSourceFromStripMenu();

    dsd::AppSettings::getInstance().shutdown();

    std::cout << "=================================================" << std::endl;
    std::cout << " UI Tests Finished                               " << std::endl;
    std::cout << "=================================================" << std::endl;

    return dsd_test::exitCode();
}
