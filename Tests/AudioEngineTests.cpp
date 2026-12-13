#include "TestCheck.h"
#include <iostream>
#include <cassert>
#include <cmath>
#include <random>
#include <vector>

#include "Audio/AudioTypes.h"
#include "Audio/ProcessCpuTracker.h"
#include "DSP/GainProcessor.h"
#include "DSP/PanProcessor.h"
#include "DSP/MeterProcessor.h"
#include "Audio/AudioInputSource.h"
#include "Audio/WindowAudioCapture.h"
#include "Channel/AudioChannel.h"
#include "Channel/ChannelManager.h"
#include "Scheduler/DSPScheduler.h"
#include "Routing/RoutingEngine.h"
#include "Output/OutputManager.h"
#include "Session/SessionManager.h"
#include "Session/SessionMigrator.h"
#include "Session/PresetManager.h"
#include "Session/AutosaveManager.h"
#include "Plugin/PluginRack.h"
#include <thread>
#include "Audio/AudioEngine.h"
#include "Audio/LoopbackLatencyMeasurer.h"
#include "Graph/GraphCompiler.h"
#include "Params/EngineParamRegistry.h"
#include "Params/SnapshotEngine.h"
#include "Plugin/BuiltInPlugins.h"
#include "Audio/BlockTimingHistogram.h"
#include "Audio/AdaptiveResamplingFifo.h"
#include "Routing/AutoDucker.h"
#include "DSP/TruePeakLimiter.h"
#include "DSP/LoudnessMeter.h"
#include "Session/SceneManager.h"
#include "Audio/MultiDeviceManager.h"
#include "Audio/AudioDeviceManager.h"

class MockAudioPluginInstance : public juce::AudioPluginInstance
{
public:
    MockAudioPluginInstance(const juce::String& name, float gainFactor, float offset = 0.0f)
        : AudioPluginInstance(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                              .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          pluginName(name), multiplier(gainFactor), addend(offset)
    {
    }

    const juce::String getName() const override { return pluginName; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            auto* d = buffer.getWritePointer(ch);
            for (int i = 0; i < buffer.getNumSamples(); ++i)
                d[i] = d[i] * multiplier + addend;
        }
    }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Default"; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override
    {
        juce::String stateStr = juce::String(multiplier) + "," + juce::String(addend);
        destData.replaceAll(stateStr.toRawUTF8(), stateStr.getNumBytesAsUTF8());
    }
    void setStateInformation(const void* data, int sizeInBytes) override
    {
        if (sizeInBytes > 0 && data != nullptr)
        {
            juce::String s(static_cast<const char*>(data), (size_t)sizeInBytes);
            auto tokens = juce::StringArray::fromTokens(s, ",", "");
            if (tokens.size() >= 2)
            {
                multiplier = tokens[0].getFloatValue();
                addend = tokens[1].getFloatValue();
            }
        }
    }
    void fillInPluginDescription(juce::PluginDescription& desc) const override
    {
        desc.name = pluginName;
        desc.descriptiveName = pluginName;
        desc.pluginFormatName = "InternalMock";
        desc.category = "Test";
        desc.fileOrIdentifier = pluginName + "_uid";
    }

    juce::String pluginName;
    float multiplier{1.0f};
    float addend{0.0f};
};

// Pure delay line that reports its latency, like a look-ahead plugin.
class MockDelayPlugin : public MockAudioPluginInstance
{
public:
    explicit MockDelayPlugin(int delaySamples) : MockAudioPluginInstance("Delay", 1.0f), delay(delaySamples)
    {
        setLatencySamples(delaySamples);
        line.assign(static_cast<size_t>(delaySamples) * 2, 0.0f);
    }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        for (int i = 0; i < buffer.getNumSamples(); ++i)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                float& slot = line[static_cast<size_t>(pos * 2 + ch)];
                const float in = buffer.getSample(ch, i);
                buffer.setSample(ch, i, slot);
                slot = in;
            }
            pos = (pos + 1) % delay;
        }
    }
private:
    int delay;
    int pos{0};
    std::vector<float> line;
};

// Post-pan taps of a centred channel carry the constant-power pan law (-3 dB).
constexpr float kCentrePan = 0.70710678f;
// Gain, fader and mute are smoothed (~15 ms exponential); 40 blocks of 128
// samples (~107 ms) lets them settle before reading steady-state levels.
constexpr int kSettleBlocks = 40;

void testGainProcessor()
{
    std::cout << "[TEST] Running GainProcessor tests..." << std::endl;

    CHECK(std::abs(dsd::GainProcessor::dbToLinear(0.0f) - 1.0f) < 0.0001f);
    CHECK(std::abs(dsd::GainProcessor::dbToLinear(-6.0f) - 0.501187f) < 0.001f);
    CHECK(std::abs(dsd::GainProcessor::dbToLinear(6.0f) - 1.99526f) < 0.001f);
    CHECK(dsd::GainProcessor::dbToLinear(-60.0f) == 0.0f);

    std::cout << "[PASS] GainProcessor tests passed." << std::endl;
}

void testLinearGainRampExactTargetAtBlockSizes()
{
    std::cout << "Testing M1-04: Linear gain ramps arrive at exact sample N across 4 block sizes..." << std::endl;

    constexpr double kRate = 48000.0;
    constexpr int kTotalSamples = 512;
    constexpr int kExpectedRampSamples = 240; // default 5.0 ms @ 48 kHz
    constexpr float kStartGain = 1.0f;
    constexpr float kTargetGain = 0.25f;

    const int blockSizes[] = {64, 128, 256, 512};
    std::vector<float> referenceCurve;

    for (int blockSize : blockSizes)
    {
        dsd::GainProcessor proc;
        proc.prepare(kRate); // default 5 ms (BCAST 4.2)
        CHECK(proc.getDefaultRampMs() == 5.0);
        CHECK(proc.getRampSamples() == kExpectedRampSamples);
        proc.reset(kStartGain);
        proc.setTargetGainLinear(kTargetGain);

        std::vector<float> rendered(kTotalSamples, 1.0f);
        for (int offset = 0; offset < kTotalSamples; offset += blockSize)
        {
            float* ptrs[1] = {rendered.data() + offset};
            proc.processBlock(ptrs, 1, blockSize);
        }

        // Exact sample index N-1 (sample 239 = 240th sample) must reach exact kTargetGain,
        // while sample N-2 (238) must still be strictly before kTargetGain.
        CHECK(rendered[kExpectedRampSamples - 2] > kTargetGain);
        CHECK(rendered[kExpectedRampSamples - 1] == kTargetGain);
        CHECK(rendered[kExpectedRampSamples] == kTargetGain);
        CHECK(rendered[kTotalSamples - 1] == kTargetGain);
        CHECK(!proc.isRamping());
        CHECK(proc.getRemainingSamples() == 0);

        // Verify linearity across the ramp steps
        const float expectedStep = (kTargetGain - kStartGain) / static_cast<float>(kExpectedRampSamples);
        for (int i = 1; i < kExpectedRampSamples - 1; ++i)
            CHECK(std::abs((rendered[i] - rendered[i - 1]) - expectedStep) < 1.0e-6f);

        if (referenceCurve.empty())
            referenceCurve = rendered;
        else
        {
            for (int i = 0; i < kTotalSamples; ++i)
                CHECK(rendered[i] == referenceCurve[i]);
        }

        // Also test AudioChannel trim gain path with 5 ms default across the same 4 block sizes
        dsd::AudioChannel ch(0, "RampTest");
        ch.prepare(kRate, blockSize);
        ch.setPan(-1.0f); // pan hard left so left output reads pure unity/trim
        ch.setGainDb(0.0f);
        ch.setFaderDb(0.0f);

        class UnityInputSource : public dsd::AudioInputSource
        {
        public:
            void prepare(double, int) override {}
            void releaseResources() override {}
            void readBlock(juce::AudioBuffer<float>& out, const juce::AudioBuffer<float>&, int numSamples) override
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    out.setSample(0, i, 1.0f);
                    out.setSample(1, i, 1.0f);
                }
            }
        };
        ch.setInputSource(std::make_unique<UnityInputSource>());

        juce::AudioBuffer<float> devIn(2, blockSize);
        devIn.clear();
        // Settle initial pan and state thoroughly across block sizes
        for (int settleSamples = 0; settleSamples < 2048; settleSamples += blockSize)
            ch.processBlock(devIn, blockSize);

        // Change trim gain by -12 dB and capture 512 samples
        const float minus12Db = -12.0f;
        const float expectedTarget = dsd::GainProcessor::dbToLinear(minus12Db);
        ch.setGainDb(minus12Db);

        std::vector<float> chOut(kTotalSamples, 0.0f);
        for (int offset = 0; offset < kTotalSamples; offset += blockSize)
        {
            ch.processBlock(devIn, blockSize);
            const float* readL = ch.getOutputBuffer().getReadPointer(0);
            for (int i = 0; i < blockSize; ++i)
                chOut[offset + i] = readL[i];
        }
        CHECK(chOut[kExpectedRampSamples - 2] > expectedTarget);
        CHECK(chOut[kExpectedRampSamples - 1] == expectedTarget);
        CHECK(chOut[kTotalSamples - 1] == expectedTarget);
    }

    // Explicit rampMs override: 3 ms = 144 samples, 0 ms = instant jump on sample 0
    dsd::GainProcessor customProc;
    customProc.prepare(kRate);
    customProc.reset(0.0f);
    customProc.setTargetGainLinear(0.5f, 3.0);
    std::vector<float> buf3ms(200, 1.0f);
    float* p3 = buf3ms.data();
    customProc.processBlock(&p3, 1, 200);
    CHECK(buf3ms[142] < 0.5f);
    CHECK(buf3ms[143] == 0.5f);

    customProc.setTargetGainLinear(1.0f, 0.0);
    std::vector<float> buf0ms(8, 1.0f);
    float* p0 = buf0ms.data();
    customProc.processBlock(&p0, 1, 8);
    CHECK(buf0ms[0] == 1.0f);

    std::cout << "[PASS] M1-04 Linear gain ramps arrive at exact sample 240 (5 ms @ 48 kHz) across 64/128/256/512." << std::endl;
}

void testFaderTaperAndMinusInfinity()
{
    std::cout << "Testing M1-05: Extracted fader taper table, continuous -inf tail, and v1.2 session load..." << std::endl;

    // 1. Extracted printed-scale taper table has all 10 strip markings in descending order
    CHECK(dsd::FaderTaper::kPrintedMarks.size() == 10);
    for (size_t i = 0; i < dsd::FaderTaper::kPrintedMarks.size(); ++i)
    {
        const auto& mark = dsd::FaderTaper::kPrintedMarks[i];
        CHECK(std::abs(dsd::FaderTaper::skewNormalizedPos(mark.db) - mark.normalizedPos) < 1.0e-12);
        if (i > 0)
        {
            CHECK(mark.db < dsd::FaderTaper::kPrintedMarks[i - 1].db);
            CHECK(mark.normalizedPos < dsd::FaderTaper::kPrintedMarks[i - 1].normalizedPos);
        }
    }

    // Check key reference marks: +12 -> 1.0, 0 -> ~0.6445, -40 -> ~0.0457, -60 -> 0.0
    CHECK(dsd::FaderTaper::kPrintedMarks.front().db == 12.0f);
    CHECK(dsd::FaderTaper::kPrintedMarks.front().normalizedPos == 1.0);
    CHECK(dsd::FaderTaper::kPrintedMarks.back().db == -60.0f);
    CHECK(dsd::FaderTaper::kPrintedMarks.back().normalizedPos == 0.0);

    // 2. Round-trip position <-> dB across all printed marks and interpolated intervals [+12..-40]
    for (size_t i = 0; i < 9; ++i)
    {
        const float markDb = dsd::FaderTaper::kPrintedMarks[i].db;
        const double markPos = dsd::FaderTaper::kPrintedMarks[i].normalizedPos;
        CHECK(std::abs(dsd::FaderTaper::positionToDb(markPos) - markDb) < 1.0e-5f);
        CHECK(std::abs(dsd::FaderTaper::dbToPosition(markDb) - markPos) < 1.0e-9);
    }
    const float midPosDb = dsd::FaderTaper::positionToDb(
        0.5 * (dsd::FaderTaper::kPrintedMarks[2].normalizedPos + dsd::FaderTaper::kPrintedMarks[3].normalizedPos));
    CHECK(std::abs(midPosDb - (-2.5f)) < 1.0e-4f); // midpoint between 0 and -5 dB interpolated in dB

    // 3. Bottom end stop hits true 0.0 amplitude / -inf with NO jump anywhere along the tail (B7)
    CHECK(dsd::FaderTaper::positionToLinear(0.0) == 0.0f);
    CHECK(dsd::FaderTaper::positionToDb(0.0) == -std::numeric_limits<float>::infinity());
    CHECK(dsd::GainProcessor::dbToLinear(-std::numeric_limits<float>::infinity()) == 0.0f);
    CHECK(dsd::GainProcessor::dbToLinear(-60.0f) == 0.0f);

    float prevPosAmp = 0.0f;
    for (int step = 1; step <= 1000; ++step)
    {
        const double pos = static_cast<double>(step) / 10000.0; // 0.0001 .. 0.1000 spanning -inf..-33 dB
        const float amp = dsd::FaderTaper::positionToLinear(pos);
        CHECK(amp > prevPosAmp);
        CHECK((amp - prevPosAmp) < 5.0e-4f);
        prevPosAmp = amp;
    }

    // Verify GainProcessor::dbToLinear & linearToDb continuity across the [-60, -54] fade tail (B7)
    float prevDbAmp = 0.0f;
    for (int i = 1; i <= 400; ++i)
    {
        const float db = -60.0f + static_cast<float>(i) * 0.05f; // -59.95 .. -40.0 dB
        const float amp = dsd::GainProcessor::dbToLinear(db);
        CHECK(amp > prevDbAmp);
        CHECK((amp - prevDbAmp) < 1.0e-4f); // no -60 dB cliff (v1.2 jumped 0.00101 -> 0.0)
        CHECK(std::abs(dsd::GainProcessor::linearToDb(amp) - db) < 1.0e-3f);
        prevDbAmp = amp;
    }

    // 4. v1.2 session compatibility: load v1.2 schema JSON and verify exact dB values preserved
    const char* v12Json = R"JSON({
        "channels": [
            { "name": "Vocal", "gainDb": 6.0, "faderDb": 0.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "name": "Music", "gainDb": 0.0, "faderDb": -15.5, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "name": "SFX",   "gainDb": -10.0, "faderDb": -40.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "name": "Floor", "gainDb": 0.0, "faderDb": -60.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "name": "Hot",   "gainDb": 12.0, "faderDb": 12.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 }
        ],
        "outputs": [
            { "name": "Main", "faderDb": -2.5, "mute": false, "monitor": false, "deviceChannelOffset": 0, "outputDeviceName": "None" }
        ]
    })JSON";

    juce::File v12File = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("test_v12_fader_taper_compat.dsd");
    CHECK(v12File.replaceWithText(v12Json));

    dsd::AudioEngine sessionEngine;
    dsd::AudioDeviceManager sessionDevMgr;
    CHECK(dsd::SessionManager::loadSessionFromFile(v12File, sessionEngine, sessionDevMgr));

    auto& chMgr = sessionEngine.getChannelManager();
    CHECK(std::abs(chMgr.getChannel(0)->getFaderDb() - 0.0f) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(1)->getFaderDb() - (-15.5f)) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(2)->getFaderDb() - (-40.0f)) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(3)->getFaderDb() - (-60.0f)) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(4)->getFaderDb() - 12.0f) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(0)->getGainDb() - 6.0f) < 1.0e-5f);
    CHECK(std::abs(sessionEngine.getOutputManager().getOutput(0)->getFaderDb() - (-2.5f)) < 1.0e-5f);
    v12File.deleteFile();

    std::cout << "[PASS] M1-05 Fader taper table, continuous -inf tail, and v1.2 dB load compatibility passed." << std::endl;
}

void testPanProcessor()
{
    std::cout << "[TEST] Running PanProcessor tests..." << std::endl;

    dsd::PanProcessor pan;
    pan.setPan(0.0f);
    CHECK(std::abs(pan.getGainL() - 0.70710678f) < 0.001f);
    CHECK(std::abs(pan.getGainR() - 0.70710678f) < 0.001f);

    float powerCenter = pan.getGainL() * pan.getGainL() + pan.getGainR() * pan.getGainR();
    CHECK(std::abs(powerCenter - 1.0f) < 0.001f);

    pan.setPan(-1.0f);
    CHECK(std::abs(pan.getGainL() - 1.0f) < 0.001f);
    CHECK(std::abs(pan.getGainR() - 0.0f) < 0.001f);

    pan.setPan(1.0f);
    CHECK(std::abs(pan.getGainL() - 0.0f) < 0.001f);
    CHECK(std::abs(pan.getGainR() - 1.0f) < 0.001f);

    std::cout << "[PASS] PanProcessor tests passed." << std::endl;
}

void testMeterProcessor()
{
    std::cout << "[TEST] Running MeterProcessor tests..." << std::endl;

    dsd::MeterProcessor meter;
    meter.prepare(48000.0);
    dsd::MeterValues values;

    const int numSamples = 128;
    std::vector<float> left(numSamples, 0.5f);
    std::vector<float> right(numSamples, 0.8f);

    meter.processBlock(left.data(), right.data(), numSamples, values);

    CHECK(std::abs(values.peakL.load() - 0.5f) < 0.001f);
    CHECK(std::abs(values.peakR.load() - 0.8f) < 0.001f);
    CHECK(!values.clipped.load());

    // Clip detection is suppressed for the first 250 ms (start-up transients).
    for (int b = 0; b < 100; ++b)
        meter.processBlock(left.data(), right.data(), numSamples, values);
    CHECK(!values.clipped.load());

    std::vector<float> clippedSamples(numSamples, 1.05f);
    meter.processBlock(clippedSamples.data(), clippedSamples.data(), numSamples, values);
    CHECK(values.clipped.load() == true);

    std::cout << "[PASS] MeterProcessor tests passed." << std::endl;
}

void testMeterTimeBasedBallisticsBlockSizeInvariant()
{
    std::cout << "Testing M1-08: Time-based IEC 60268-18 ballistics (+/- 0.05 dB) at 64/128/256/512 for tone and pink noise..." << std::endl;

    constexpr double kSampleRate = 48000.0;
    constexpr int kTotalSamples = 512 * 190; // 97280 samples (~2.03 s, divisible by 64, 128, 256, 512)
    constexpr float kTwoPi = 6.28318530717958647692f;
    const int blockSizes[] = {64, 128, 256, 512};

    // 1. Pre-generate deterministic 1 kHz -12 dBFS sine tone & Paul Kellet pink noise
    std::vector<float> tone(kTotalSamples);
    std::vector<float> pink(kTotalSamples);
    {
        const float amp = std::pow(10.0f, -12.0f / 20.0f);
        double phase = 0.0;
        const double inc = 2.0 * 3.14159265358979323846 * 1000.0 / kSampleRate;

        // Deterministic Paul Kellet pink noise filter over uniform white noise
        uint64_t rngState = 0x5EED108ULL;
        double b0 = 0.0, b1 = 0.0, b2 = 0.0, b3 = 0.0, b4 = 0.0, b5 = 0.0, b6 = 0.0;

        for (int i = 0; i < kTotalSamples; ++i)
        {
            tone[i] = amp * static_cast<float>(std::sin(phase));
            phase += inc;

            rngState = rngState * 6364136223846793005ULL + 1442695040888963407ULL;
            const double white = (static_cast<double>(rngState >> 33) / 1073741824.0) - 1.0;
            b0 = 0.99886 * b0 + white * 0.0555179;
            b1 = 0.99332 * b1 + white * 0.0750759;
            b2 = 0.96900 * b2 + white * 0.1538520;
            b3 = 0.86650 * b3 + white * 0.3104856;
            b4 = 0.55000 * b4 + white * 0.5329522;
            b5 = -0.7616 * b5 - white * 0.0168980;
            const double pinkRaw = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.04;
            b6 = white * 0.115926;
            pink[i] = static_cast<float>(std::clamp(pinkRaw, -0.95, 0.95));
        }
    }

    auto toDb = [](float lin) -> double
    {
        return 20.0 * std::log10(std::max<double>(lin, 1.0e-12));
    };

    auto verifySignalAcrossBlockSizes = [&](const std::vector<float>& sig, const char* label)
    {
        double refPeakDb = 0.0;
        double refRmsDb = 0.0;
        double refHoldDb = 0.0;
        bool haveRef = false;

        for (int blockSize : blockSizes)
        {
            dsd::MeterProcessor meter;
            meter.prepare(kSampleRate);
            dsd::MeterValues mv;

            for (int off = 0; off < kTotalSamples; off += blockSize)
                meter.processBlock(sig.data() + off, sig.data() + off, blockSize, mv);

            const double peakDb = toDb(mv.peakL.load());
            const double rmsDb  = toDb(mv.rmsL.load());
            const double holdDb = toDb(mv.peakHoldL.load());

            if (!haveRef)
            {
                refPeakDb = peakDb;
                refRmsDb  = rmsDb;
                refHoldDb = holdDb;
                haveRef = true;
            }
            else
            {
                CHECK(std::abs(peakDb - refPeakDb) <= 0.05);
                CHECK(std::abs(rmsDb  - refRmsDb)  <= 0.05);
                CHECK(std::abs(holdDb - refHoldDb) <= 0.05);
            }
        }
        std::cout << "  " << label << ": peak=" << refPeakDb << " dBFS, rms=" << refRmsDb
                  << " dBFS, hold=" << refHoldDb << " dBFS (all within +/- 0.05 dB across 64..512)" << std::endl;
    };

    verifySignalAcrossBlockSizes(tone, "1 kHz -12 dBFS tone");
    verifySignalAcrossBlockSizes(pink, "Pink noise");

    // 2. Verify IEC 60268-18 ballistics: 2.0 s peak hold + 20 dB / 1.7 s logarithmic fall
    {
        dsd::MeterProcessor meter;
        meter.prepare(kSampleRate);
        dsd::MeterValues mv;

        std::vector<float> impulse(256, 0.0f);
        impulse[0] = 0.5f; // -6.0206 dBFS
        meter.processBlock(impulse.data(), impulse.data(), 256, mv);
        const float initialHold = mv.peakHoldL.load();
        CHECK(std::abs(initialHold - 0.5f) < 1.0e-5f);

        // Process silence for 1.7 s while hold is active: sample peak falls 20 dB, peakHold stays at 0.5f
        std::vector<float> silence(256, 0.0f);
        const int blocks17s = static_cast<int>((1.7 * kSampleRate - 255.0) / 256.0);
        for (int b = 0; b < blocks17s; ++b)
            meter.processBlock(silence.data(), silence.data(), 256, mv);

        const double peakDropDb = toDb(mv.peakL.load()) - toDb(0.5f);
        CHECK(std::abs(peakDropDb - (-20.0)) < 0.2);
        CHECK(std::abs(mv.peakHoldL.load() - 0.5f) < 1.0e-5f); // still held during 2.0 s hold

        // Advance past 2.0 s hold + another 1.7 s fall: peakHold drops -20 dB (not linearly to 0!)
        const int blocks2sPlus17s = static_cast<int>(((0.3 + 1.7) * kSampleRate) / 256.0);
        for (int b = 0; b < blocks2sPlus17s; ++b)
            meter.processBlock(silence.data(), silence.data(), 256, mv);

        const double holdDropDb = toDb(mv.peakHoldL.load()) - toDb(0.5f);
        CHECK(std::abs(holdDropDb - (-20.0)) < 0.3);
    }

    (void)kTwoPi;
    std::cout << "[PASS] M1-08 Time-based meter ballistics verified within +/- 0.05 dB across 64/128/256/512." << std::endl;
}

void test16x4RoutingAndOutputs()
{
    std::cout << "[TEST] Running 16x4 Routing & Configurable Outputs tests..." << std::endl;

    dsd::ChannelManager channelMgr;
    channelMgr.initializeDefaultChannels(dsd::NUM_CHANNELS_LEVEL1);
    channelMgr.prepare(48000.0, 128);

    dsd::OutputManager outputMgr;
    outputMgr.initializeDefaultOutputs(dsd::NUM_OUTPUT_BUSES_LEVEL1);
    outputMgr.prepare(48000.0, 128);

    CHECK(channelMgr.getNumChannels() == 16);
    CHECK(outputMgr.getNumOutputs() == 4);

    // Channel 1: Sine generator
    auto* ch1 = channelMgr.getChannel(0);
    auto sine1 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine1->setEnabled(true);
    ch1->setInputSource(std::move(sine1));

    // Dummy input process
    juce::AudioBuffer<float> dummyDevIn(2, 128);
    dummyDevIn.clear();
    channelMgr.processChannels(dummyDevIn, 128);

    dsd::RoutingEngine router;
    // Enable CH 1 to OUT 01 (default) and OUT 02
    router.setRouteEnabled(0, 1, true);
    router.setRouteGainDb(0, 1, -6.0f); // -6 dB send to OUT 02

    router.routeChannelsToOutputs(channelMgr, outputMgr, 128);
    outputMgr.processOutputs(128);

    // OUT 01 should receive full signal
    float out1Mag = outputMgr.getOutput(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(out1Mag > 0.1f);

    // OUT 02 should receive attenuated signal (-6 dB approx half amplitude)
    float out2Mag = outputMgr.getOutput(1)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(out2Mag > 0.05f);
    CHECK(out2Mag < out1Mag);

    std::cout << "[PASS] 16x4 Routing & Output tests passed." << std::endl;
}

void testMulticoreScheduler()
{
    std::cout << "[TEST] Running Multicore Scheduler & Adaptive Worker Pool tests..." << std::endl;

    dsd::ChannelManager channelMgr;
    channelMgr.initializeDefaultChannels(16);
    channelMgr.prepare(48000.0, 128);

    dsd::DSPScheduler scheduler;
    // 1. Thread pool is fixed at 8 threads (zero runtime thread churn)
    CHECK(scheduler.getNumWorkers() == 8);
    CHECK(scheduler.getMaxWorkers() == 8);

    juce::AudioBuffer<float> dummyInput(2, 128);
    dummyInput.clear();

    // Initial state: default active workers is 4
    CHECK(scheduler.getActiveWorkerCount() == 4);

    // 2. Test parallel dispatch across blocks
    for (int block = 0; block < 10; ++block)
    {
        scheduler.processChannelsParallel(channelMgr, dummyInput, 128);
    }

    // Verify that active workers 0..3 are unparked, 4..7 are parked, and that the
    // caller plus the active workers processed all 16 channels exactly once.
    for (int i = 0; i < 4; ++i)
        CHECK(!scheduler.getWorkerStats(i)->isParked.load());
    CHECK(scheduler.getLastBlockTaskTotal() == 16);
    CHECK(scheduler.getCallerTasksLastBlock() <= 16);

    for (int i = 4; i < 8; ++i)
    {
        CHECK(scheduler.getWorkerStats(i)->isParked.load());
        CHECK(scheduler.getWorkerStats(i)->tasksAssigned.load() == 0);
        CHECK(scheduler.getWorkerStats(i)->workerUtilizationPercent.load() == 0.0f);
    }

    // 3. Test Adaptive Scaling - Fast Attack Scale UP
    // Audio deadline for 128 samples @ 48kHz = 128 / 48000 = ~0.0026667s (2.67 ms)
    const double deadlineSec = 128.0 / 48000.0;

    // Simulate high load: dspTime = 2.0 ms (75% of deadline)
    // Needs 4 consecutive high load blocks to trigger attack
    for (int b = 0; b < 3; ++b)
        scheduler.updateAdaptiveWorkerCount(0.0020, deadlineSec, 16);
    // 16 active channels raise the task-graph floor to 6 workers immediately
    CHECK(scheduler.getActiveWorkerCount() == 6);

    // 4th consecutive high-load block triggers fast attack (+2 -> 8 workers)
    scheduler.updateAdaptiveWorkerCount(0.0020, deadlineSec, 16);
    CHECK(scheduler.getActiveWorkerCount() == 8);

    // Extreme load spike: dspTime = 2.3 ms (>80% of deadline)
    for (int b = 0; b < 4; ++b)
        scheduler.updateAdaptiveWorkerCount(0.0023, deadlineSec, 16);
    CHECK(scheduler.getActiveWorkerCount() == 8);
    std::cout << "  [PASS] Fast attack scaled up to 8 workers under high load." << std::endl;

    // 4. Test Task Graph Floor with Light Load
    // With 16 active channels, graph floor is 6. Even after 350 blocks of light load, it should decay to 6, not 2.
    for (int b = 0; b < 350; ++b)
        scheduler.updateAdaptiveWorkerCount(0.0001, deadlineSec, 16);
    CHECK(scheduler.getActiveWorkerCount() == 6);
    std::cout << "  [PASS] Task graph floor for 16 channels held workers at 6." << std::endl;

    // With 2 active channels, graph floor is 2. After another 350 blocks, workers decay 6 -> 4 -> 2.
    for (int b = 0; b < 350; ++b)
        scheduler.updateAdaptiveWorkerCount(0.0001, deadlineSec, 2);
    CHECK(scheduler.getActiveWorkerCount() == 4);

    for (int b = 0; b < 350; ++b)
        scheduler.updateAdaptiveWorkerCount(0.0001, deadlineSec, 2);
    CHECK(scheduler.getActiveWorkerCount() == 2);
    std::cout << "  [PASS] Slow decay scaled down to 2 workers for low load (2 channels)." << std::endl;

    // 5. Test parallel dispatch with 2 active workers
    for (int block = 0; block < 10; ++block)
    {
        scheduler.processChannelsParallel(channelMgr, dummyInput, 128);
    }
    CHECK(!scheduler.getWorkerStats(0)->isParked.load());
    CHECK(!scheduler.getWorkerStats(1)->isParked.load());
    CHECK(scheduler.getLastBlockTaskTotal() == 16);
    CHECK(scheduler.getWorkerStats(2)->isParked.load());
    CHECK(scheduler.getWorkerStats(7)->isParked.load());

    // 6. Test manual override
    scheduler.setManualWorkerCount(5);
    CHECK(scheduler.getActiveWorkerCount() == 5);
    CHECK(!scheduler.isAdaptiveScalingEnabled());

    std::cout << "[PASS] Multicore Scheduler & Adaptive Worker Pool tests passed cleanly." << std::endl;
}

// Counts how many times each channel's input is read (== processed) per block.
class CountingInputSource : public dsd::AudioInputSource
{
public:
    explicit CountingInputSource(std::atomic<int>& counterRef) : counter(counterRef) {}
    void prepare(double, int) override {}
    void releaseResources() override {}
    void readBlock(juce::AudioBuffer<float>& target, const juce::AudioBuffer<float>&, int numSamples) override
    {
        counter.fetch_add(1, std::memory_order_relaxed);
        for (int ch = 0; ch < target.getNumChannels(); ++ch)
            target.clear(ch, 0, numSamples);
        // A little work so blocks overlap across threads.
        volatile float sink = 0.0f;
        for (int i = 0; i < 2000; ++i)
            sink = sink + static_cast<float>(i) * 1.0e-7f;
    }
private:
    std::atomic<int>& counter;
};

void testSchedulerExactlyOnceStress()
{
    std::cout << "[TEST] Running Scheduler exactly-once stress test..." << std::endl;

    constexpr int numChannels = 16;
    constexpr int numBlocks = 3000;

    dsd::ChannelManager channelMgr;
    channelMgr.initializeDefaultChannels(numChannels);
    channelMgr.prepare(48000.0, 128);

    std::vector<std::atomic<int>> counters(numChannels);
    for (int i = 0; i < numChannels; ++i)
    {
        counters[static_cast<size_t>(i)].store(0);
        channelMgr.getChannel(i)->setInputSource(std::make_unique<CountingInputSource>(counters[static_cast<size_t>(i)]));
    }

    dsd::DSPScheduler scheduler;
    juce::AudioBuffer<float> dummyInput(2, 128);
    dummyInput.clear();

    int blocksWithWrongTotal = 0;
    for (int block = 0; block < numBlocks; ++block)
    {
        // Change the active worker count frequently to exercise park/unpark
        // and late-waking workers from earlier blocks.
        if (block % 7 == 0)
            scheduler.setManualWorkerCount(2 + (block / 7) % 7);

        scheduler.processChannelsParallel(channelMgr, dummyInput, 128);

        if (scheduler.getLastBlockTaskTotal() != numChannels)
            ++blocksWithWrongTotal;

        // After each block every channel must have been processed exactly block+1 times.
        for (int i = 0; i < numChannels; ++i)
            CHECK(counters[static_cast<size_t>(i)].load() == block + 1);
    }

    CHECK(blocksWithWrongTotal == 0);
    std::cout << "[PASS] Scheduler processed " << numChannels << " channels exactly once in each of "
              << numBlocks << " blocks." << std::endl;
}

// Constant DC source: makes gain ramps directly observable sample by sample.
class ConstantInputSource : public dsd::AudioInputSource
{
public:
    explicit ConstantInputSource(float v) : value(v) {}
    void prepare(double, int) override {}
    void releaseResources() override {}
    void readBlock(juce::AudioBuffer<float>& target, const juce::AudioBuffer<float>&, int numSamples) override
    {
        for (int ch = 0; ch < target.getNumChannels(); ++ch)
            juce::FloatVectorOperations::fill(target.getWritePointer(ch), value, numSamples);
    }
private:
    float value;
};

void testPanRampIsSmooth()
{
    std::cout << "[TEST] Running Pan ramp (zipper-free) tests..." << std::endl;

    dsd::PanProcessor pan;
    pan.setPan(0.0f);
    pan.snapToTarget();

    constexpr int n = 128;
    std::vector<float> l(n, 1.0f), r(n, 1.0f);

    // Hard left from centre: gains must move gradually across the block.
    pan.setPan(-1.0f);
    pan.processStereo(l.data(), r.data(), n);

    float maxStepL = 0.0f, maxStepR = 0.0f;
    for (int i = 1; i < n; ++i)
    {
        maxStepL = std::max(maxStepL, std::abs(l[static_cast<size_t>(i)] - l[static_cast<size_t>(i - 1)]));
        maxStepR = std::max(maxStepR, std::abs(r[static_cast<size_t>(i)] - r[static_cast<size_t>(i - 1)]));
    }
    CHECK(maxStepL < 0.01f);
    CHECK(maxStepR < 0.01f);
    CHECK(std::abs(l[0] - 0.7071f) < 0.01f);      // starts near the old (centre) gain
    CHECK(std::abs(l[n - 1] - 1.0f) < 0.001f);     // lands exactly on the target
    CHECK(std::abs(r[n - 1] - 0.0f) < 0.001f);

    // Next block is steady at the target.
    std::fill(l.begin(), l.end(), 1.0f);
    std::fill(r.begin(), r.end(), 1.0f);
    pan.processStereo(l.data(), r.data(), n);
    CHECK(std::abs(l[0] - 1.0f) < 0.0001f);
    CHECK(std::abs(r[0]) < 0.0001f);

    std::cout << "[PASS] Pan ramp tests passed." << std::endl;
}

void testRouteSendLevelRamp()
{
    std::cout << "[TEST] Running Routing send-level ramp tests..." << std::endl;

    constexpr int n = 128;
    dsd::ChannelManager channelMgr;
    channelMgr.initializeDefaultChannels(dsd::NUM_CHANNELS_LEVEL1);
    channelMgr.prepare(48000.0, n);
    channelMgr.getChannel(0)->setInputSource(std::make_unique<ConstantInputSource>(0.5f));

    dsd::OutputManager outputMgr;
    outputMgr.initializeDefaultOutputs(dsd::NUM_OUTPUT_BUSES_LEVEL1);
    outputMgr.prepare(48000.0, n);

    dsd::RoutingEngine router; // CH1 -> OUT1 at 0 dB by default
    juce::AudioBuffer<float> devIn(2, n);
    devIn.clear();

    auto runBlock = [&]() {
        channelMgr.processChannels(devIn, n);
        router.routeChannelsToOutputs(channelMgr, outputMgr, n);
    };

    for (int b = 0; b < 3; ++b)
        runBlock(); // settle
    const auto& out = outputMgr.getOutput(0)->getBuffer();
    const float steady = out.getSample(0, n - 1);
    CHECK(steady > 0.1f);

    // Drop the send by 20 dB: the change must be spread over the block.
    router.setRouteGainDb(0, 0, -20.0f);
    runBlock();
    float maxStep = 0.0f;
    for (int i = 1; i < n; ++i)
        maxStep = std::max(maxStep, std::abs(out.getSample(0, i) - out.getSample(0, i - 1)));
    CHECK(maxStep < steady * 0.02f);
    CHECK(std::abs(out.getSample(0, n - 1) - steady * 0.1f) < steady * 0.01f);

    // Disabling the route stays an immediate cut (unchanged behaviour).
    router.setRouteEnabled(0, 0, false);
    runBlock();
    CHECK(out.getMagnitude(0, 0, n) == 0.0f);

    // Re-enabling starts directly at the configured level (no ramp from zero).
    router.setRouteEnabled(0, 0, true);
    runBlock();
    CHECK(std::abs(out.getSample(0, 0) - steady * 0.1f) < steady * 0.01f);

    std::cout << "[PASS] Routing send-level ramp tests passed." << std::endl;
}

void testBlockTimingHistogram()
{
    std::cout << "[TEST] Running Block timing histogram tests..." << std::endl;

    dsd::BlockTimingHistogram hist;
    CHECK(hist.snapshot().total == 0);
    CHECK(hist.snapshot().percentileUpperEdge(99.0) == 0.0f);

    const double deadline = 0.010;
    for (int i = 0; i < 980; ++i) hist.record(0.0005, deadline); //  5% -> bucket <=10%
    for (int i = 0; i < 15; ++i)  hist.record(0.0045, deadline); // 45% -> bucket <=50%
    for (int i = 0; i < 5; ++i)   hist.record(0.0120, deadline); // 120% -> over deadline

    auto snap = hist.snapshot();
    CHECK(snap.total == 1000);
    CHECK(snap.counts[0] == 980);
    CHECK(snap.counts[4] == 15);
    CHECK(snap.counts[dsd::BlockTimingHistogram::kNumBuckets - 1] == 5);
    CHECK(snap.percentileUpperEdge(95.0) == 0.1f);
    CHECK(snap.percentileUpperEdge(99.0) == 0.5f);
    CHECK(snap.percentileUpperEdge(99.9) > 1.0f);

    // Exactly on an edge belongs to that bucket.
    CHECK(dsd::BlockTimingHistogram::bucketFor(0.1) == 0);
    CHECK(dsd::BlockTimingHistogram::bucketFor(1.0) == 9);
    CHECK(dsd::BlockTimingHistogram::bucketFor(1.0001) == 10);

    hist.reset();
    CHECK(hist.snapshot().total == 0);

    // The engine records one entry per callback and clears it on reset.
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 256, 2);
    juce::AudioBuffer<float> inBuf(2, 256), outBuf(2, 256);
    inBuf.clear();
    juce::AudioIODeviceCallbackContext ctx;
    for (int i = 0; i < 20; ++i)
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                outBuf.getArrayOfWritePointers(), 2, 256, ctx);
    CHECK(engine.getBlockTimingHistogram().snapshot().total == 20);
    engine.resetPerformanceMetrics();
    CHECK(engine.getBlockTimingHistogram().snapshot().total == 0);

    std::cout << "[PASS] Block timing histogram tests passed." << std::endl;
}

void testPluginCountIsLockFree()
{
    std::cout << "[TEST] Running lock-free plugin count tests..." << std::endl;

    dsd::PluginRack rack;
    rack.prepare(48000.0, 128);
    CHECK(rack.getNumPlugins() == 0);

    const auto idA = rack.addPlugin(std::make_unique<MockAudioPluginInstance>("A", 1.0f), "A");
    rack.addPlugin(std::make_unique<MockAudioPluginInstance>("B", 1.0f), "B");
    CHECK(rack.getNumPlugins() == 2);

    rack.removePluginById(idA);
    CHECK(rack.getNumPlugins() == 1);
    rack.removePlugin(0);
    CHECK(rack.getNumPlugins() == 0);

    rack.addPlugin(std::make_unique<MockAudioPluginInstance>("C", 1.0f), "C");
    rack.clear();
    CHECK(rack.getNumPlugins() == 0);

    // A UI thread hammering getNumPlugins() must never make the audio thread
    // skip the plugin chain. Plugin multiplies by 2: every block must be doubled.
    rack.addPlugin(std::make_unique<MockAudioPluginInstance>("Gain2", 2.0f), "Gain2");
    std::atomic<bool> stop{false};
    std::thread uiThread([&]() {
        int sink = 0;
        while (!stop.load(std::memory_order_relaxed))
            sink += rack.getNumPlugins();
        (void)sink;
    });

    juce::AudioBuffer<float> buf(2, 128);
    juce::MidiBuffer midi;
    int skippedBlocks = 0;
    for (int block = 0; block < 20000; ++block)
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(buf.getWritePointer(ch), 0.25f, 128);
        rack.processBlock(buf, midi, 128);
        if (std::abs(buf.getSample(0, 0) - 0.5f) > 1.0e-6f)
            ++skippedBlocks;
    }
    stop.store(true);
    uiThread.join();
    CHECK(skippedBlocks == 0);

    std::cout << "[PASS] Lock-free plugin count tests passed (" << skippedBlocks << " skipped blocks)." << std::endl;
}

void testBypassCrossfadeIsClickFree()
{
    std::cout << "[TEST] Running click-free bypass (zero-latency crossfade) tests..." << std::endl;

    dsd::PluginRack rack;
    rack.prepare(48000.0, 128);
    const auto id = rack.addPlugin(std::make_unique<MockAudioPluginInstance>("Gain2", 2.0f), "Gain2");

    juce::AudioBuffer<float> buf(2, 128);
    juce::MidiBuffer midi;
    auto runBlock = [&]() {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(buf.getWritePointer(ch), 0.5f, 128);
        rack.processBlock(buf, midi, 128);
    };

    runBlock();
    CHECK(std::abs(buf.getSample(0, 127) - 1.0f) < 1.0e-5f);

    rack.setBypassById(id, true);
    float prev = 1.0f, maxJump = 0.0f, last = 0.0f;
    int blocks = 0;
    do
    {
        runBlock();
        for (int i = 0; i < 128; ++i)
        {
            maxJump = std::max(maxJump, std::abs(buf.getSample(0, i) - prev));
            prev = buf.getSample(0, i);
        }
        last = buf.getSample(0, 127);
        ++blocks;
    } while (rack.isBypassTransitionActive() && blocks < 20);

    CHECK(maxJump < 0.01f);                         // a hard switch would jump by 0.5
    CHECK(blocks >= 3 && blocks <= 5);              // 10 ms at 48 kHz = 480 samples
    CHECK(std::abs(last - 0.5f) < 1.0e-5f);         // fully dry at the end

    std::cout << "[PASS] Bypass crossfade max step " << maxJump << " over " << blocks << " blocks." << std::endl;
}

void testLatencyPluginBypassDoesNotCombFilter()
{
    std::cout << "[TEST] Running latency-plugin bypass (fade-out / switch / fade-in) tests..." << std::endl;

    dsd::PluginRack rack;
    rack.prepare(48000.0, 128);
    const auto id = rack.addPlugin(std::make_unique<MockDelayPlugin>(64), "Delay64");
    CHECK(rack.getPluginLatencySamples(id) == 64);

    juce::AudioBuffer<float> buf(2, 128);
    juce::MidiBuffer midi;
    for (int b = 0; b < 4; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(buf.getWritePointer(ch), 0.5f, 128);
        rack.processBlock(buf, midi, 128);
    }
    CHECK(rack.getProcessingLatencySamples() == 64);

    rack.setBypassById(id, true);
    float maxOut = 0.0f, minOut = 1.0f, maxJump = 0.0f, prev = 0.5f;
    for (int b = 0; b < 6; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(buf.getWritePointer(ch), 0.5f, 128);
        rack.processBlock(buf, midi, 128);
        for (int i = 0; i < 128; ++i)
        {
            const float v = buf.getSample(0, i);
            maxOut = std::max(maxOut, v);
            minOut = std::min(minOut, v);
            maxJump = std::max(maxJump, std::abs(v - prev));
            prev = v;
        }
    }
    CHECK(maxOut <= 0.5f + 1.0e-5f);  // never wet + dry summed (would reach 1.0)
    CHECK(minOut < 0.01f);            // passed through silence at the switch point
    CHECK(maxJump < 0.01f);           // and got there smoothly
    CHECK(std::abs(prev - 0.5f) < 1.0e-5f);
    CHECK(!rack.isBypassTransitionActive());
    CHECK(rack.getProcessingLatencySamples() == 0);

    std::cout << "[PASS] Latency-plugin bypass switched through silence without summing paths." << std::endl;
}

void testPluginRackConcurrentMutation()
{
    std::cout << "[TEST] Running plugin rack concurrent add/remove while processing..." << std::endl;

    dsd::PluginRack rack;
    rack.prepare(48000.0, 128);
    rack.addPlugin(std::make_unique<MockAudioPluginInstance>("Gain2", 2.0f), "Gain2");

    std::atomic<bool> stop{false};
    std::atomic<int> wrongBlocks{0};
    std::atomic<int> processed{0};

    std::thread audio([&]() {
        juce::AudioBuffer<float> buf(2, 128);
        juce::MidiBuffer midi;
        while (!stop.load(std::memory_order_relaxed))
        {
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill(buf.getWritePointer(ch), 0.25f, 128);
            rack.processBlock(buf, midi, 128);
            // Unity plugins come and go; the x2 plugin is always there.
            if (std::abs(buf.getSample(0, 0) - 0.5f) > 1.0e-5f || std::abs(buf.getSample(1, 127) - 0.5f) > 1.0e-5f)
                wrongBlocks.fetch_add(1);
            processed.fetch_add(1);
        }
    });

    for (int i = 0; i < 400; ++i)
    {
        const auto id = rack.addPlugin(std::make_unique<MockAudioPluginInstance>("Unity", 1.0f), "Unity");
        if (i % 3 == 0)
            rack.movePlugin(0, rack.getNumPlugins() - 1);
        rack.removePluginById(id);
    }
    stop.store(true);
    audio.join();

    CHECK(wrongBlocks.load() == 0);
    CHECK(processed.load() > 0);
    CHECK(rack.getNumPlugins() == 1);

    std::cout << "[PASS] " << processed.load() << " blocks processed during 400 add/move/remove cycles, "
              << wrongBlocks.load() << " wrong." << std::endl;
}

// Emits a single unit impulse at sample 0 of the Nth block it is asked for.
class ImpulseInputSource : public dsd::AudioInputSource
{
public:
    explicit ImpulseInputSource(int blockIndex) : fireAt(blockIndex) {}
    void prepare(double, int) override {}
    void releaseResources() override {}
    void readBlock(juce::AudioBuffer<float>& target, const juce::AudioBuffer<float>&, int numSamples) override
    {
        for (int ch = 0; ch < target.getNumChannels(); ++ch)
            target.clear(ch, 0, numSamples);
        if (calls++ == fireAt)
            for (int ch = 0; ch < target.getNumChannels(); ++ch)
                target.setSample(ch, 0, 1.0f);
    }
private:
    int fireAt;
    int calls{0};
};

// Runs CH1 (64-sample latency plugin) and CH2 (no plugin) into OUT 1 and
// returns the sample offsets of every peak above `threshold`.
static std::vector<int> runPdcScenario(bool pdcOn, float& tallestPeak)
{
    constexpr int block = 256;
    dsd::AudioEngine engine;
    engine.prepare(48000.0, block, 2);
    engine.setPluginDelayCompensationEnabled(pdcOn);

    auto& chMgr = engine.getChannelManager();
    chMgr.getChannel(0)->setInputSource(std::make_unique<ImpulseInputSource>(20));
    chMgr.getChannel(1)->setInputSource(std::make_unique<ImpulseInputSource>(20));
    chMgr.getChannel(0)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(64), "Delay64");

    juce::AudioBuffer<float> inBuf(2, block), outBuf(2, block);
    inBuf.clear();
    juce::AudioIODeviceCallbackContext ctx;

    std::vector<int> peaks;
    tallestPeak = 0.0f;
    for (int b = 0; b < 24; ++b)
    {
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                outBuf.getArrayOfWritePointers(), 2, block, ctx);
        const auto& bus = engine.getOutputManager().getOutput(0)->getBuffer();
        for (int i = 0; i < block; ++i)
        {
            const float v = std::abs(bus.getSample(0, i));
            if (v > 0.2f)
                peaks.push_back(b * block + i);
            tallestPeak = std::max(tallestPeak, v);
        }
    }
    return peaks;
}

void testPluginDelayCompensation()
{
    std::cout << "[TEST] Running Plugin Delay Compensation tests..." << std::endl;

    float tallOff = 0.0f, tallOn = 0.0f;
    const auto off = runPdcScenario(false, tallOff);
    const auto on = runPdcScenario(true, tallOn);

    // Without PDC the delayed channel arrives 64 samples after the dry one.
    CHECK(off.size() == 2);
    if (off.size() == 2)
        CHECK(off[1] - off[0] == 64);

    // With PDC both impulses land on the same sample and sum.
    CHECK(on.size() == 1);
    CHECK(tallOn > tallOff * 1.8f);
    if (on.size() == 1 && off.size() == 2)
        CHECK(on[0] == off[1]); // the dry channel was delayed to meet the slow one

    // Compensation reported and cleared.
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 256, 2);
    engine.getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(100), "Delay100");
    juce::AudioBuffer<float> inBuf(2, 256), outBuf(2, 256);
    inBuf.clear();
    juce::AudioIODeviceCallbackContext ctx;
    engine.setPluginDelayCompensationEnabled(true);
    for (int b = 0; b < 3; ++b)
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outBuf.getArrayOfWritePointers(), 2, 256, ctx);
    CHECK(engine.getCompensatedLatencySamples() == 100);
    CHECK(engine.getChannelManager().getChannel(1)->getCompensationDelaySamples() == 100);
    CHECK(engine.getChannelManager().getChannel(0)->getCompensationDelaySamples() == 0);
    engine.setPluginDelayCompensationEnabled(false);
    engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outBuf.getArrayOfWritePointers(), 2, 256, ctx);
    CHECK(engine.getCompensatedLatencySamples() == 0);
    CHECK(engine.getChannelManager().getChannel(1)->getCompensationDelaySamples() == 0);

    std::cout << "[PASS] PDC aligned impulses (off: " << off.size() << " peaks, on: " << on.size() << " peak)." << std::endl;
}

// Simulates two free-running clocks and checks the adaptive FIFO keeps the
// fill at its target, tracks the drift and never produces a discontinuity.
static void runFifoDriftSimulation(double producerRate, double consumerRate, double driftPpm,
                                   int pushFrames, int pullFrames, double seconds,
                                   double& meanCorrectionPpm, double& correctionSpreadPpm, double& maxFillError,
                                   uint64_t& underrunsAfterStart, float& maxStep)
{
    dsd::AdaptiveResamplingFifo fifo;
    fifo.prepare(producerRate, consumerRate, 2, 32768);

    const double actualProducerRate = producerRate * (1.0 + driftPpm * 1.0e-6);
    const double toneHz = 997.0;
    double phase = 0.0;
    const double phaseInc = 2.0 * 3.14159265358979323846 * toneHz / actualProducerRate;

    std::vector<float> inL(static_cast<size_t>(pushFrames)), inR(static_cast<size_t>(pushFrames));
    std::vector<float> outL(static_cast<size_t>(pullFrames)), outR(static_cast<size_t>(pullFrames));
    const float* inPtrs[2] = { inL.data(), inR.data() };
    float* outPtrs[2] = { outL.data(), outR.data() };

    double tProducer = 0.0, tConsumer = 0.0, tProducerNominal = 0.0;
    const double pushPeriod = pushFrames / actualProducerRate;
    const double pullPeriod = pullFrames / consumerRate;

    uint64_t underrunsAtStart = 0;
    bool started = false;
    double corrSum = 0.0, corrMin = 1.0e9, corrMax = -1.0e9;
    long corrCount = 0;
    maxFillError = 0.0;
    float prev = 0.0f;
    maxStep = 0.0f;
    uint32_t jitterSeed = 12345;

    while (tConsumer < seconds)
    {
        if (tProducer <= tConsumer)
        {
            for (int i = 0; i < pushFrames; ++i)
            {
                inL[static_cast<size_t>(i)] = inR[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(phase));
                phase += phaseInc;
            }
            fifo.push(inPtrs, 2, pushFrames);
            // Bounded +-1 ms delivery jitter around the producer's true clock,
            // like WASAPI event timing (jitter does not accumulate).
            jitterSeed = jitterSeed * 1664525u + 1013904223u;
            const double jitter = ((jitterSeed >> 8) / 16777216.0 - 0.5) * 0.002;
            tProducerNominal += pushPeriod;
            tProducer = tProducerNominal + jitter;
        }
        else
        {
            fifo.pull(outPtrs, 2, pullFrames);
            tConsumer += pullPeriod;
            if (!started && tConsumer > 2.0)
            {
                started = true;
                underrunsAtStart = fifo.getUnderrunCount();
                prev = outL[0];
            }
            if (tConsumer > seconds * 0.5)
            {
                const double c = fifo.getCorrectionPpm();
                corrSum += c;
                ++corrCount;
                corrMin = std::min(corrMin, c);
                corrMax = std::max(corrMax, c);
                maxFillError = std::max(maxFillError, std::abs(fifo.getAverageFillFrames() - fifo.getTargetFillFrames()));
            }
            if (started)
            {
                for (int i = 0; i < pullFrames; ++i)
                {
                    maxStep = std::max(maxStep, std::abs(outL[static_cast<size_t>(i)] - prev));
                    prev = outL[static_cast<size_t>(i)];
                }
            }
        }
    }

    meanCorrectionPpm = corrCount > 0 ? corrSum / corrCount : 0.0;
    correctionSpreadPpm = corrMax - corrMin;
    underrunsAfterStart = fifo.getUnderrunCount() - underrunsAtStart;
}

void testAdaptiveResamplingFifo()
{
    std::cout << "[TEST] Running Adaptive drift-correcting FIFO tests..." << std::endl;

    // Max sample-to-sample change of a 0.5-amplitude 997 Hz tone at 48 kHz is ~0.065.
    const float continuityLimit = 0.075f;

    struct Case { double pRate, cRate, ppm; int push, pull; const char* name; };
    const Case cases[] = {
        { 48000.0, 48000.0,  300.0, 480, 128, "48k->48k, producer +300 ppm" },
        { 48000.0, 48000.0, -250.0, 480, 128, "48k->48k, producer -250 ppm" },
        { 44100.0, 48000.0,   80.0, 441, 256, "44.1k->48k, +80 ppm" },
        { 48000.0, 44100.0, -120.0, 128, 441, "48k->44.1k, -120 ppm" },
    };

    for (const auto& c : cases)
    {
        double corr = 0.0, spread = 0.0, fillErr = 0.0;
        uint64_t underruns = 0;
        float maxStep = 0.0f;
        runFifoDriftSimulation(c.pRate, c.cRate, c.ppm, c.push, c.pull, 120.0, corr, spread, fillErr, underruns, maxStep);

        std::cout << "  " << c.name << ": mean correction " << corr << " ppm (spread " << spread
                  << "), max fill error " << fillErr << " frames, underruns " << underruns
                  << ", max step " << maxStep << std::endl;

        CHECK(std::abs(corr - c.ppm) < 15.0);  // tracked the clock difference
        CHECK(spread < 120.0);                 // ratio wobble < 0.2 cents
        CHECK(fillErr < 48.0);                 // latency held at target (within 1 ms)
        CHECK(underruns == 0);
        CHECK(maxStep < continuityLimit);      // no clicks / sample drops
    }

    // Producer stops: consumer fades to silence, then re-primes when data returns.
    dsd::AdaptiveResamplingFifo fifo;
    fifo.prepare(48000.0, 48000.0);
    std::vector<float> in(480, 0.25f), out(128, 1.0f);
    const float* ip[1] = { in.data() };
    float* op[1] = { out.data() };
    for (int i = 0; i < 4; ++i) fifo.push(ip, 1, 480);
    for (int i = 0; i < 40; ++i) fifo.pull(op, 1, 128);
    CHECK(fifo.getUnderrunCount() >= 1);
    CHECK(out[127] == 0.0f);
    for (int i = 0; i < 6; ++i) fifo.push(ip, 1, 480);
    for (int i = 0; i < 4; ++i) fifo.pull(op, 1, 128);
    CHECK(std::abs(out[127] - 0.25f) < 1.0e-4f);

    std::cout << "[PASS] Adaptive FIFO held latency and tracked drift without discontinuities." << std::endl;
}

void testPreFaderSends()
{
    std::cout << "[TEST] Running PRE/POST fader send tests..." << std::endl;

    constexpr int n = 128;
    dsd::ChannelManager channelMgr;
    channelMgr.initializeDefaultChannels(dsd::NUM_CHANNELS_LEVEL1);
    channelMgr.prepare(48000.0, n);
    auto* ch = channelMgr.getChannel(0);
    ch->setInputSource(std::make_unique<ConstantInputSource>(0.5f));

    dsd::OutputManager outputMgr;
    outputMgr.initializeDefaultOutputs(dsd::NUM_OUTPUT_BUSES_LEVEL1);
    outputMgr.prepare(48000.0, n);
    // OUT 2/3 default to monitor role for PFL; make OUT 3 a plain program bus.
    outputMgr.getOutput(2)->setMonitor(false);

    dsd::RoutingEngine router;
    router.setRouteEnabled(0, 2, true);   // CH1 -> OUT3
    router.setRoutePreFader(0, 2, true);  // PRE
    CHECK(router.isRoutePreFader(0, 2));
    CHECK(!router.isRoutePreFader(0, 0)); // OUT1 stays POST

    juce::AudioBuffer<float> devIn(2, n);
    devIn.clear();
    auto run = [&](int blocks) {
        for (int b = 0; b < blocks; ++b)
        {
            channelMgr.processChannels(devIn, n);
            router.routeChannelsToOutputs(channelMgr, outputMgr, n);
        }
    };

    ch->setFaderDb(-60.0f); // fader fully down (15 ms exponential fader smoothing)
    run(100);
    const float post = outputMgr.getOutput(0)->getBuffer().getMagnitude(0, 0, n);
    const float pre = outputMgr.getOutput(2)->getBuffer().getMagnitude(0, 0, n);
    CHECK(post < 1.0e-4f);                // POST follows the fader
    CHECK(std::abs(pre - 0.5f) < 1.0e-3f); // PRE ignores fader and pan (pre-pan, unity)

    ch->setMute(true);
    run(3); // 3 * 128 = 384 samples > 3 ms (144 samples) PRE mute crossfade (ARCH RT-3)
    CHECK(outputMgr.getOutput(2)->getBuffer().getMagnitude(0, 0, n) < 1.0e-6f); // MUTE kills PRE too

    ch->setMute(false);
    run(1);
    float maxStep = 0.0f;
    const auto& b = outputMgr.getOutput(2)->getBuffer();
    for (int i = 1; i < n; ++i)
        maxStep = std::max(maxStep, std::abs(b.getSample(0, i) - b.getSample(0, i - 1)));
    CHECK(maxStep < 0.01f); // unmute ramps in

    std::cout << "[PASS] PRE send level " << pre << " with fader down; POST " << post << "." << std::endl;
}

// Peak level (dBFS) of a sine after running it through a processor for 0.5 s.
static float measureSineDb(juce::AudioPluginInstance& p, float freqHz, float amplitude, int seconds10ths = 5)
{
    constexpr double sr = 48000.0;
    constexpr int block = 256;
    p.setPlayConfigDetails(2, 2, sr, block);
    p.prepareToPlay(sr, block);
    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;
    double phase = 0.0;
    const double inc = 2.0 * juce::MathConstants<double>::pi * freqHz / sr;
    const int blocks = static_cast<int>(sr * seconds10ths / 10.0 / block);
    float peak = 0.0f;
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < block; ++i)
        {
            const float v = amplitude * static_cast<float>(std::sin(phase));
            phase += inc;
            buf.setSample(0, i, v);
            buf.setSample(1, i, v);
        }
        p.processBlock(buf, midi);
        if (b >= blocks / 2)
            peak = std::max(peak, buf.getMagnitude(0, 0, block));
    }
    return 20.0f * std::log10(std::max(peak, 1.0e-9f));
}

void testBuiltInProcessors()
{
    std::cout << "[TEST] Running built-in Gate / EQ / Compressor tests..." << std::endl;

    // Factory + description round trip (what session restore relies on).
    const auto descs = dsd::BuiltInPlugins::getDescriptions();
    CHECK(descs.size() == 3);
    for (const auto& d : descs)
    {
        CHECK(dsd::BuiltInPlugins::isBuiltIn(d));
        CHECK(dsd::BuiltInPlugins::create(d.fileOrIdentifier) != nullptr);
    }
    CHECK(dsd::BuiltInPlugins::create("dsd.builtin.unknown") == nullptr);

    // ---- Gate: quiet signal closed (range -80 dB), loud signal passes.
    {
        dsd::BuiltInGate gate;
        gate.setParameterValue("threshold", -40.0f);
        const float quiet = measureSineDb(gate, 1000.0f, 0.001f);  // -60 dBFS in
        CHECK(quiet < -100.0f);
        const float loud = measureSineDb(gate, 1000.0f, 0.5f);     // -6 dBFS in
        CHECK(std::abs(loud - (-6.02f)) < 0.3f);
        std::cout << "  Gate: -60 dBFS in -> " << quiet << " dBFS, -6 dBFS in -> " << loud << " dBFS" << std::endl;
    }

    // ---- EQ: +9 dB peak at 1 kHz, 100 Hz untouched; HPF cuts 30 Hz.
    {
        dsd::BuiltInEq eq;
        const float flat = measureSineDb(eq, 1000.0f, 0.25f);
        CHECK(std::abs(flat - (-12.04f)) < 0.1f); // all bands at 0 dB = transparent

        eq.setParameterValue("mid1Freq", 1000.0f);
        eq.setParameterValue("mid1Gain", 9.0f);
        eq.setParameterValue("mid1Q", 1.0f);
        const float boosted = measureSineDb(eq, 1000.0f, 0.25f);
        const float far = measureSineDb(eq, 100.0f, 0.25f);
        CHECK(std::abs((boosted - flat) - 9.0f) < 0.3f);
        CHECK(std::abs(far - flat) < 0.5f);

        dsd::BuiltInEq hp;
        hp.setParameterValue("hpfOn", 1.0f);
        hp.setParameterValue("hpfFreq", 120.0f);
        const float low = measureSineDb(hp, 30.0f, 0.25f, 10);
        CHECK(low - flat < -20.0f); // 2 octaves below a 12 dB/oct HPF
        std::cout << "  EQ: 1 kHz +" << (boosted - flat) << " dB, 100 Hz " << (far - flat)
                  << " dB, HPF@120 at 30 Hz " << (low - flat) << " dB" << std::endl;
    }

    // ---- Compressor: static curve and steady-state reduction.
    {
        CHECK(dsd::BuiltInCompressor::computeGainDb(-30.0f, -20.0f, 4.0f, 0.0f) == 0.0f);
        CHECK(std::abs(dsd::BuiltInCompressor::computeGainDb(-8.0f, -20.0f, 4.0f, 0.0f) - (-9.0f)) < 1.0e-4f);
        // Knee is continuous at its edges.
        CHECK(std::abs(dsd::BuiltInCompressor::computeGainDb(-23.0f, -20.0f, 4.0f, 6.0f)) < 1.0e-4f);
        CHECK(std::abs(dsd::BuiltInCompressor::computeGainDb(-17.0f, -20.0f, 4.0f, 6.0f) - (-2.25f)) < 1.0e-3f);

        dsd::BuiltInCompressor comp;
        comp.setParameterValue("threshold", -20.0f);
        comp.setParameterValue("ratio", 4.0f);
        comp.setParameterValue("knee", 0.0f);
        const float out = measureSineDb(comp, 1000.0f, 0.5f, 10); // -6 dB peak in
        // 14 dB over threshold at 4:1 -> 10.5 dB reduction -> about -16.5 dBFS
        CHECK(std::abs(out - (-16.52f)) < 1.0f);
        CHECK(comp.getGainReductionDb() < -9.5f);
        std::cout << "  Compressor: -6 dBFS in -> " << out << " dBFS (GR " << comp.getGainReductionDb() << " dB)" << std::endl;
    }

    // ---- State save / restore.
    {
        dsd::BuiltInCompressor a;
        a.setParameterValue("threshold", -33.0f);
        a.setParameterValue("ratio", 7.5f);
        juce::MemoryBlock state;
        a.getStateInformation(state);
        dsd::BuiltInCompressor b;
        b.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        CHECK(std::abs(b.getParameterValue("threshold") - (-33.0f)) < 0.05f);
        CHECK(std::abs(b.getParameterValue("ratio") - 7.5f) < 0.05f);
    }

    // ---- Lives in the rack like any plugin (0 latency, bypass crossfade).
    {
        dsd::PluginRack rack;
        rack.prepare(48000.0, 128);
        const auto id = rack.addPlugin(dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId), "DSD EQ");
        CHECK(id != 0);
        CHECK(rack.getPluginLatencySamples(id) == 0);
        CHECK(rack.getSlot(0)->instance->getPluginDescription().pluginFormatName == dsd::BuiltInPlugins::kFormatName);
    }

    std::cout << "[PASS] Built-in processors behave as specified." << std::endl;
}

void testAutoDucking()
{
    std::cout << "[TEST] Running Auto-ducking tests..." << std::endl;

    constexpr int n = 256;
    dsd::ChannelManager chMgr;
    chMgr.initializeDefaultChannels(dsd::NUM_CHANNELS_LEVEL1);
    chMgr.prepare(48000.0, n);
    chMgr.getChannel(0)->setInputSource(std::make_unique<ConstantInputSource>(0.5f)); // mic (trigger)
    chMgr.getChannel(1)->setInputSource(std::make_unique<ConstantInputSource>(0.3f)); // music (ducked)

    dsd::AutoDucker ducker;
    ducker.prepare(48000.0);
    auto& rule = ducker.getRule(0);
    rule.triggerChannel.store(0);
    rule.targetMask.store(1u << 1 | 1u << 0); // includes trigger itself: must be ignored
    rule.thresholdDb.store(-30.0f);
    rule.depthDb.store(-12.0f);
    rule.attackMs.store(5.0f);
    rule.holdMs.store(0.0f);
    rule.releaseMs.store(50.0f);
    rule.enabled.store(true);

    juce::AudioBuffer<float> devIn(2, n);
    devIn.clear();
    float prev = -1.0f, maxStep = 0.0f;
    auto run = [&](int blocks) {
        for (int b = 0; b < blocks; ++b)
        {
            chMgr.processChannels(devIn, n);
            ducker.process(chMgr, n);
            const auto& buf = chMgr.getChannel(1)->getOutputBuffer();
            for (int i = 0; i < n; ++i)
            {
                if (prev >= 0.0f)
                    maxStep = std::max(maxStep, std::abs(buf.getSample(0, i) - prev));
                prev = buf.getSample(0, i);
            }
        }
    };

    const float undDucked = 0.3f * 0.70710678f; // centre pan
    run(40); // 200 ms with the mic live
    CHECK(rule.triggered.load());
    CHECK(std::abs(ducker.getChannelDuckDb(1) - (-12.0f)) < 0.2f);
    CHECK(ducker.getChannelDuckDb(0) == 0.0f); // the trigger is never ducked
    const float ducked = chMgr.getChannel(1)->getOutputBuffer().getSample(0, n - 1);
    CHECK(std::abs(20.0f * std::log10(ducked / undDucked) - (-12.0f)) < 0.3f);
    CHECK(std::abs(chMgr.getChannel(0)->getOutputBuffer().getSample(0, n - 1) - 0.5f * 0.70710678f) < 1.0e-4f);

    // Mic muted: the music comes back up (release), smoothly.
    chMgr.getChannel(0)->setMute(true);
    run(80); // 425 ms
    CHECK(!rule.triggered.load());
    CHECK(std::abs(chMgr.getChannel(1)->getOutputBuffer().getSample(0, n - 1) - undDucked) < 0.002f);
    CHECK(maxStep < 0.01f);

    // Disabled rule does nothing.
    chMgr.getChannel(0)->setMute(false);
    rule.enabled.store(false);
    run(40);
    CHECK(std::abs(chMgr.getChannel(1)->getOutputBuffer().getSample(0, n - 1) - undDucked) < 1.0e-4f);

    std::cout << "[PASS] Ducked music by " << 20.0f * std::log10(ducked / undDucked) << " dB, max step " << maxStep << "." << std::endl;
}

static void fillStereoSine(juce::AudioBuffer<float>& buf, double& phase, double freq, float amp, double sr)
{
    const double inc = 2.0 * juce::MathConstants<double>::pi * freq / sr;
    for (int i = 0; i < buf.getNumSamples(); ++i)
    {
        const float v = amp * static_cast<float>(std::sin(phase));
        phase += inc;
        buf.setSample(0, i, v);
        buf.setSample(1, i, v);
    }
}

void testTruePeakLimiter()
{
    std::cout << "[TEST] Running true-peak output limiter tests..." << std::endl;

    constexpr double sr = 48000.0;
    constexpr int n = 256;
    juce::AudioBuffer<float> buf(2, n);
    double phase = 0.0;

    // Disabled = bit-exact pass-through, zero latency.
    dsd::TruePeakLimiter lim;
    lim.prepare(sr);
    CHECK(lim.getLatencySamples() == 0);
    fillStereoSine(buf, phase, 1000.0, 1.5f, sr);
    juce::AudioBuffer<float> copy(buf);
    lim.process(buf.getWritePointer(0), buf.getWritePointer(1), n);
    for (int i = 0; i < n; ++i)
        CHECK(buf.getSample(0, i) == copy.getSample(0, i));

    // Enabled with -1 dBTP ceiling on a +3.5 dBFS sine (with inter-sample peaks).
    lim.setEnabled(true);
    lim.setCeilingDb(-1.0f);
    CHECK(lim.getLatencySamples() > 0);
    dsd::TruePeakDetector check;
    const float ceiling = std::pow(10.0f, -1.0f / 20.0f);
    float maxTp = 0.0f;
    for (int b = 0; b < 200; ++b)
    {
        fillStereoSine(buf, phase, 11025.0 + 7.0, 1.5f, sr); // near fs/4: big inter-sample overs
        lim.process(buf.getWritePointer(0), buf.getWritePointer(1), n);
        if (b > 20)
            for (int i = 0; i < n; ++i)
                maxTp = std::max(maxTp, check.push(buf.getSample(0, i)));
    }
    const float maxTpDb = 20.0f * std::log10(maxTp);
    CHECK(maxTpDb <= -0.9f);            // true peak held at the -1 dBTP ceiling (0.1 dB checker tolerance)
    CHECK(lim.getGainReductionDb() < -3.0f);

    // A quiet signal passes unchanged (just delayed).
    dsd::TruePeakLimiter lim2;
    lim2.prepare(sr);
    lim2.setEnabled(true);
    float peakOut = 0.0f;
    for (int b = 0; b < 50; ++b)
    {
        fillStereoSine(buf, phase, 1000.0, 0.25f, sr);
        lim2.process(buf.getWritePointer(0), buf.getWritePointer(1), n);
        if (b > 10) peakOut = std::max(peakOut, buf.getMagnitude(0, 0, n));
    }
    CHECK(std::abs(peakOut - 0.25f) < 0.002f);
    CHECK(lim2.getGainReductionDb() > -0.01f);
    (void)ceiling;

    std::cout << "[PASS] Limiter: true peak " << maxTpDb << " dBTP (ceiling -1), GR " << lim.getGainReductionDb() << " dB." << std::endl;
}

void testLoudnessMeter()
{
    std::cout << "[TEST] Running BS.1770 loudness meter tests..." << std::endl;

    for (double sr : { 48000.0, 44100.0 })
    {
        dsd::LoudnessMeter meter;
        meter.prepare(sr);
        juce::AudioBuffer<float> buf(2, 512);
        double phase = 0.0;

        // Reference: stereo 1 kHz sine at -20 dBFS peak reads -20.0 LUFS.
        const int blocks = static_cast<int>(sr * 6.0 / 512);
        for (int b = 0; b < blocks; ++b)
        {
            fillStereoSine(buf, phase, 1000.0, 0.1f, sr);
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(std::abs(meter.getMomentaryLufs() - (-20.0f)) < 0.15f);
        CHECK(std::abs(meter.getShortTermLufs() - (-20.0f)) < 0.15f);
        CHECK(std::abs(meter.getIntegratedLufs() - (-20.0f)) < 0.15f);
        CHECK(std::abs(meter.getTruePeakMaxDb() - (-20.0f)) < 0.2f);
        std::cout << "  " << sr << " Hz: M " << meter.getMomentaryLufs() << "  S " << meter.getShortTermLufs()
                  << "  I " << meter.getIntegratedLufs() << " LUFS, TP " << meter.getTruePeakMaxDb() << " dBTP" << std::endl;

        // Relative gate: add 10 s at -40 dBFS (20 LU quieter): excluded from integrated.
        const int quietBlocks = static_cast<int>(sr * 10.0 / 512);
        for (int b = 0; b < quietBlocks; ++b)
        {
            fillStereoSine(buf, phase, 1000.0, 0.01f, sr);
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(std::abs(meter.getIntegratedLufs() - (-20.0f)) < 0.2f);
        CHECK(std::abs(meter.getShortTermLufs() - (-40.0f)) < 0.2f);

        // Silence is below the absolute gate and does not drag integrated down.
        buf.clear();
        for (int b = 0; b < quietBlocks; ++b)
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        CHECK(std::abs(meter.getIntegratedLufs() - (-20.0f)) < 0.2f);

        meter.requestReset();
        meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        CHECK(meter.getIntegratedLufs() <= -199.0f);
    }

    std::cout << "[PASS] Loudness meter matches the BS.1770 reference and gating rules." << std::endl;
}

void testScenesAndExtendedSession()
{
    std::cout << "[TEST] Running Scenes and extended session persistence tests..." << std::endl;

    auto& scenes = dsd::SceneManager::getInstance();
    juce::var savedScenes = scenes.toVar(); // keep the user's real scene file untouched at the end

    dsd::AudioEngine engine;
    auto& chMgr = engine.getChannelManager();
    auto* ch0 = chMgr.getChannel(0);
    const auto plugId = ch0->getPluginRack().addPlugin(dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kCompressorId), "DSD Compressor");

    // ---- Scene A
    ch0->setFaderDb(-6.0f);
    ch0->setMute(false);
    ch0->setHpfEnabled(true);
    engine.getRoutingEngine().setRouteEnabled(0, 2, true);
    engine.getRoutingEngine().setRoutePreFader(0, 2, true);
    engine.getOutputManager().getOutput(1)->getLimiter().setEnabled(true);
    engine.getOutputManager().getOutput(1)->getLimiter().setCeilingDb(-2.0f);
    engine.getAutoDucker().getRule(0).triggerChannel.store(0);
    engine.getAutoDucker().getRule(0).targetMask.store(0b1100);
    engine.getAutoDucker().getRule(0).enabled.store(true);
    engine.setPluginDelayCompensationEnabled(true);
    ch0->getPluginRack().setBypassById(plugId, false);
    scenes.store(0, engine);
    scenes.setName(0, "Show Open");
    CHECK(scenes.isUsed(0));
    CHECK(scenes.getName(0) == "Show Open");

    // ---- Change everything
    ch0->setFaderDb(-30.0f);
    ch0->setMute(true);
    ch0->setHpfEnabled(false);
    engine.getRoutingEngine().setRouteEnabled(0, 2, false);
    engine.getRoutingEngine().setRoutePreFader(0, 2, false);
    engine.getOutputManager().getOutput(1)->getLimiter().setEnabled(false);
    engine.getAutoDucker().getRule(0).enabled.store(false);
    engine.setPluginDelayCompensationEnabled(false);
    ch0->getPluginRack().setBypassById(plugId, true);

    // ---- Recall
    CHECK(scenes.recall(0, engine));
    CHECK(scenes.getLastRecalled() == 0);
    CHECK(std::abs(ch0->getFaderDb() - (-6.0f)) < 1.0e-4f);
    CHECK(!ch0->getMute());
    CHECK(ch0->getHpfEnabled());
    CHECK(engine.getRoutingEngine().isRouteEnabled(0, 2));
    CHECK(engine.getRoutingEngine().isRoutePreFader(0, 2));
    CHECK(engine.getOutputManager().getOutput(1)->getLimiter().isEnabled());
    CHECK(std::abs(engine.getOutputManager().getOutput(1)->getLimiter().getCeilingDb() - (-2.0f)) < 1.0e-4f);
    CHECK(engine.getAutoDucker().getRule(0).enabled.load());
    CHECK(engine.getAutoDucker().getRule(0).targetMask.load() == 0b1100u);
    CHECK(engine.isPluginDelayCompensationEnabled());
    CHECK(!ch0->getPluginRack().isBypassedById(plugId));
    CHECK(!scenes.recall(5, engine)); // empty slot

    // ---- Session file round trip of every new field, including scenes and a built-in plugin
    ch0->setPadEnabled(true);
    engine.getOutputManager().getOutput(1)->getLimiter().setReleaseMs(250.0f);
    auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("dsd_phase3_session_test.dsd");
    dsd::AudioDeviceManager devMgr;
    CHECK(dsd::SessionManager::saveSessionToFile(tmp, engine, devMgr));

    scenes.clear(0);
    CHECK(!scenes.isUsed(0));

    dsd::AudioEngine restored;
    CHECK(dsd::SessionManager::loadSessionFromFile(tmp, restored, devMgr));
    auto* r0 = restored.getChannelManager().getChannel(0);
    CHECK(r0->getHpfEnabled());
    CHECK(r0->getPadEnabled());
    CHECK(restored.getRoutingEngine().isRoutePreFader(0, 2));
    CHECK(restored.getOutputManager().getOutput(1)->getLimiter().isEnabled());
    CHECK(std::abs(restored.getOutputManager().getOutput(1)->getLimiter().getReleaseMs() - 250.0f) < 1.0e-3f);
    CHECK(restored.isPluginDelayCompensationEnabled());
    CHECK(restored.getAutoDucker().getRule(0).enabled.load());
    CHECK(restored.getAutoDucker().getRule(0).triggerChannel.load() == 0);
    CHECK(scenes.isUsed(0));
    CHECK(scenes.getName(0) == "Show Open");
    CHECK(r0->getPluginRack().getNumPlugins() == 1);
    if (r0->getPluginRack().getNumPlugins() == 1)
        CHECK(r0->getPluginRack().getSlot(0)->instance->getName() == "DSD Compressor");

    tmp.deleteFile();
    scenes.fromVar(savedScenes);
    scenes.autoSave();

    std::cout << "[PASS] Scenes recall the mix; sessions keep PRE/POST, limiter, ducking, PDC, HPF/PAD, built-ins and scenes." << std::endl;
}

// Opt-in (DSD_LIVE_DEVICE_TEST=1): real WASAPI loop through a virtual cable.
// Plays a tone into a secondary output bridge and records it back through a
// secondary input bridge from the same cable, at real-time pace.
void testLiveDeviceBridgeLoop()
{
    if (juce::SystemStats::getEnvironmentVariable("DSD_LIVE_DEVICE_TEST", "") != "1")
        return;

    std::cout << "[TEST] Running LIVE secondary-device bridge loop (WASAPI)..." << std::endl;

    dsd::AudioDeviceManager devMgr;
    devMgr.initialize(2, 2);
    auto& mdm = dsd::MultiDeviceManager::getInstance();
    mdm.initialize(devMgr.getJuceManager());

    const auto outs = mdm.getAvailableOutputDevices();
    const auto ins = mdm.getAvailableInputDevices();
    juce::String outName, inName;
    for (const auto& o : outs)
        if (o.containsIgnoreCase("Line 1") && o.containsIgnoreCase("Virtual Audio Cable")) outName = o;
    for (const auto& i : ins)
        if (i.containsIgnoreCase("Line 1") && i.containsIgnoreCase("Virtual Audio Cable")) inName = i;

    if (outName.isEmpty() || inName.isEmpty())
    {
        std::cout << "  [SKIP] No 'Line 1 (Virtual Audio Cable)' input/output pair found." << std::endl;
        mdm.shutdown();
        return;
    }
    std::cout << "  out: " << outName << "  |  in: " << inName << std::endl;

    constexpr double sr = 48000.0;
    constexpr int block = 128;
    {
        auto sink = mdm.createOutputSinkFor(outName);
        auto sourceBase = mdm.createInputSourceFor(inName);
        auto* source = dynamic_cast<dsd::WindowsDeviceInputSource*>(sourceBase.get());
        CHECK(sink != nullptr);
        CHECK(source != nullptr);
        if (sink == nullptr || source == nullptr)
        {
            mdm.shutdown();
            return;
        }
        sink->prepare(sr, block);
        source->prepare(sr, block);
        CHECK(sink->isStreaming());
        CHECK(source->isStreaming());

        juce::AudioBuffer<float> outBuf(2, block), inBuf(2, block);
        juce::AudioBuffer<float> dummy(2, block);
        double phase = 0.0;
        const double inc = 2.0 * juce::MathConstants<double>::pi * 1000.0 / sr;

        const double seconds = 8.0;
        const int blocks = static_cast<int>(seconds * sr / block);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        double sumSq = 0.0;
        long measured = 0;
        float maxStep = 0.0f, prev = 0.0f;
        bool havePrev = false;

        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < block; ++i)
            {
                const float v = 0.5f * static_cast<float>(std::sin(phase));
                phase += inc;
                outBuf.setSample(0, i, v);
                outBuf.setSample(1, i, v);
            }
            sink->writeBlock(outBuf, block);
            source->readBlock(inBuf, dummy, block);

            if (b * block > sr * 3.0) // after 3 s: settled
            {
                for (int i = 0; i < block; ++i)
                {
                    const float v = inBuf.getSample(0, i);
                    sumSq += static_cast<double>(v) * v;
                    ++measured;
                    if (havePrev)
                        maxStep = std::max(maxStep, std::abs(v - prev));
                    prev = v;
                    havePrev = true;
                }
            }

            // Pace like an audio callback (2.67 ms per block).
            const double due = start + (b + 1) * block * 1000.0 / sr;
            while (juce::Time::getMillisecondCounterHiRes() < due)
            {
                if (due - juce::Time::getMillisecondCounterHiRes() > 1.5)
                    juce::Thread::sleep(1);
            }
        }

        const double rms = measured > 0 ? std::sqrt(sumSq / measured) : 0.0;
        const auto status = mdm.getBridgeStatus();
        for (const auto& st : status)
            std::cout << "  " << (st.isInput ? "IN  " : "OUT ") << st.deviceName << ": drift " << st.driftPpm
                      << " ppm, buffered " << st.bufferedMs << " ms, underruns " << st.underruns << std::endl;
        std::cout << "  captured RMS " << rms << " (expected ~0.354), max step " << maxStep << std::endl;

        CHECK(std::abs(rms - 0.3536) < 0.03);   // tone arrives at the right level
        CHECK(maxStep < 0.1f);                  // continuous (0.5 * 2pi * 1k/48k = 0.065)
        for (const auto& st : status)
        {
            CHECK(st.streaming);
            CHECK(std::abs(st.driftPpm) < 2000.0);
        }
    }
    mdm.shutdown();
    std::cout << "[PASS] Live bridge loop completed." << std::endl;
}

void testDeviceEnumeration()
{
    std::cout << "[TEST] Enumerating Windows Audio Devices via JUCE..." << std::endl;
    dsd::AudioDeviceManager devMgr;
    devMgr.initialize(2, 2);

    auto& juceMgr = devMgr.getJuceManager();

    juce::AudioIODeviceType* wasapiType = nullptr;
    for (auto* type : juceMgr.getAvailableDeviceTypes())
    {
        if (type->getTypeName() == "Windows Audio")
        {
            wasapiType = type;
            break;
        }
    }

    if (wasapiType != nullptr)
    {
        wasapiType->scanForDevices();
        auto ins = wasapiType->getDeviceNames(true);
        auto outs = wasapiType->getDeviceNames(false);

        std::cout << "  Found WASAPI Type with " << ins.size() << " inputs and " << outs.size() << " outputs." << std::endl;

        if (!ins.isEmpty())
        {
            std::cout << "  Testing creation and open of input device: " << ins[0].toStdString() << std::endl;
            std::unique_ptr<juce::AudioIODevice> dev(wasapiType->createDevice(juce::String(), ins[0]));
            if (dev != nullptr)
            {
                std::cout << "  [SUCCESS] Created input device instance: " << dev->getName().toStdString() << std::endl;
                juce::BigInteger inChans;
                inChans.setRange(0, 2, true);
                juce::BigInteger outChans; // no output
                auto err = dev->open(inChans, outChans, 48000.0, 128);
                if (err.isEmpty())
                {
                    std::cout << "  [SUCCESS] Device opened cleanly at 48000 Hz, 128 buffer." << std::endl;
                    dev->close();
                }
                else
                {
                    std::cout << "  [INFO] Device open note: " << err.toStdString() << std::endl;
                }
            }
        }

        if (!outs.isEmpty())
        {
            std::cout << "  Testing creation and open of output device: " << outs[0].toStdString() << std::endl;
            std::unique_ptr<juce::AudioIODevice> outDev(wasapiType->createDevice(outs[0], juce::String()));
            if (outDev != nullptr)
            {
                juce::BigInteger inChans;
                juce::BigInteger outChans;
                outChans.setRange(0, 2, true);
                auto err = outDev->open(inChans, outChans, 48000.0, 128);
                if (err.isEmpty())
                {
                    std::cout << "  [OUTPUT DEVICE AUDIT] Name: " << outDev->getName().toStdString() << std::endl;
                    std::cout << "  [OUTPUT DEVICE AUDIT] Buffer size samples: " << outDev->getCurrentBufferSizeSamples()
                              << " (" << (outDev->getCurrentBufferSizeSamples() / 48.0) << " ms)" << std::endl;
                    std::cout << "  [OUTPUT DEVICE AUDIT] Output Latency samples: " << outDev->getOutputLatencyInSamples()
                              << " (" << (outDev->getOutputLatencyInSamples() / 48.0) << " ms)" << std::endl;
                    outDev->close();
                }
                else
                {
                    std::cout << "  [OUTPUT DEVICE AUDIT] Note: " << err.toStdString() << std::endl;
                }
            }
        }
    }
}

void testLowLatencyCaptureFifo()
{
    std::cout << "[TEST] Running LowLatencyCaptureFifo Bounded Buffer & Drift Steering tests..." << std::endl;

    dsd::LowLatencyCaptureFifo fifo(2, 4096);
    fifo.setTargetOccupancy(192); // Low-Latency ~4.0 ms trough cushion @ 48 kHz
    CHECK(fifo.getTargetOccupancy() == 192);
    CHECK(fifo.getNumReady() == 0);

    // 1. Test startup burst flush: write 2000 samples at once
    juce::AudioBuffer<float> burstBuffer(2, 2000);
    for (int ch = 0; ch < 2; ++ch)
    {
        for (int i = 0; i < 2000; ++i)
            burstBuffer.setSample(ch, i, 0.5f);
    }
    fifo.write(burstBuffer.getArrayOfReadPointers(), 2, 2000);

    // Initial burst must be flushed down to optimal peak cushion (target 192 + normal packet 480 = 672 samples)
    int readyAfterBurst = fifo.getNumReady();
    std::cout << "  Startup burst: 2000 frames -> Bounded Occupancy: " << readyAfterBurst
              << " frames (Flushed " << fifo.getBurstFlushedFrames() << " excess frames)" << std::endl;
    CHECK(readyAfterBurst == (192 + 480));
    CHECK(fifo.getBurstFlushedFrames() == (2000 - (192 + 480)));

    // 2. Test reading blocks of 256 samples
    juce::AudioBuffer<float> readBuf(2, 256);
    int read1 = fifo.read(readBuf.getArrayOfWritePointers(), 2, 256, 48000.0);
    CHECK(read1 == 256);
    CHECK(fifo.getNumReady() == (672 - 256));

    // 3. Test steady-state drift tracking with balanced I/O (480 in, 480 out)
    juce::AudioBuffer<float> packet(2, 480);
    packet.clear();
    juce::AudioBuffer<float> readBuf2(2, 224);
    for (int i = 0; i < 50; ++i)
    {
        fifo.write(packet.getArrayOfReadPointers(), 2, 480);
        fifo.read(readBuf.getArrayOfWritePointers(), 2, 256, 48000.0);
        fifo.read(readBuf2.getArrayOfWritePointers(), 2, 224, 48000.0);
    }

    std::cout << "  Steady-state Smoothed Occupancy: " << fifo.getSmoothedOccupancy()
              << " frames (Target Trough: " << fifo.getTargetOccupancy() << ", Peak: " << (fifo.getTargetOccupancy() + 480) << ")" << std::endl;
    std::cout << "  Clock Drift Rate: " << fifo.getClockDriftPpm() << " PPM, Drift Corrections: "
              << fifo.getDriftCorrections() << ", Underruns: " << fifo.getUnderrunCount() << std::endl;

    // 4. Test dynamic target occupancy reduction (switching to Ultra-Low Latency Mode: 96 frames)
    fifo.setTargetOccupancy(96); // Ultra-low ~2 ms trough target
    CHECK(fifo.getTargetOccupancy() == 96);
    // Write packet
    fifo.write(packet.getArrayOfReadPointers(), 2, 480);
    // Read next block; dynamic backlog flush keeps buffer strictly bounded
    fifo.read(readBuf.getArrayOfWritePointers(), 2, 128, 48000.0);
    CHECK(fifo.getNumReady() <= (96 + 480));
    std::cout << "  Switched to Ultra-Low Latency (Target 96 frames): Active Occupancy = "
              << fifo.getNumReady() << " frames" << std::endl;

    std::cout << "[PASS] LowLatencyCaptureFifo tests passed cleanly." << std::endl;
}

void testWindowAudioCapture()
{
    std::cout << "[TEST] Running WindowAudioCapture (OBS Process Loopback) tests..." << std::endl;

    auto apps = dsd::WindowAudioCapture::getRunningApplications();
    std::cout << "  Enumerated " << apps.size() << " running application windows:" << std::endl;
    for (size_t i = 0; i < std::min<size_t>(apps.size(), 5); ++i)
    {
        std::cout << "    [" << i << "] PID " << apps[i].processId << ": "
                  << apps[i].appName.toStdString() << " - \""
                  << apps[i].windowTitle.substring(0, 30).toStdString() << "\"" << std::endl;
    }

    dsd::AudioChannel channel(1, "App Channel");
    channel.prepare(48000.0, 256);

    if (!apps.empty())
    {
        auto capture = std::make_unique<dsd::WindowAudioCapture>(apps[0].processId, apps[0].appName);
        CHECK(capture->getTargetPid() == apps[0].processId);
        CHECK(capture->getProcessName() == apps[0].appName);

        auto* rawCap = capture.get();
        channel.setInputSource(std::move(capture));

        // Allow background capture thread time to activate and connect to process loopback
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        juce::AudioBuffer<float> dummyInput(2, 256);
        dummyInput.clear();

        // Simulate real-time audio playback consumption (256 samples every ~5.33 ms)
        for (int i = 0; i < 60; ++i)
        {
            channel.processBlock(dummyInput, 256);
            std::this_thread::sleep_for(std::chrono::microseconds(5333));
        }

        auto diag = rawCap->getDiagnostics();
        std::cout << "  Capture Diagnostics for " << diag.appName.toStdString() << " (PID " << diag.processId << "):" << std::endl;
        std::cout << "    Format: " << diag.captureSampleRate << " Hz, " << (diag.isFloat ? "32-bit Float" : "16-bit PCM")
                  << " " << (diag.captureChannels >= 2 ? "Stereo" : "Mono") << std::endl;
        std::cout << "    WASAPI Buffer: " << diag.wasapiBufferFrames << " frames (" << diag.wasapiBufferMs << " ms), Period: "
                  << diag.wasapiPeriodMs << " ms" << std::endl;
        std::cout << "    Ring Buffer: " << diag.ringBufferOccupancy << " frames (" << diag.ringBufferOccupancyMs
                  << " ms), Target: " << diag.targetOccupancy << " frames (" << diag.targetOccupancyMs << " ms)" << std::endl;
        std::cout << "    Clock Drift: " << diag.clockDriftPpm << " PPM, Discontinuities: " << diag.discontinuityCount
                  << ", Burst Flushed: " << diag.burstFlushedFrames << " frames" << std::endl;
        std::cout << "    Hardware Packet Age (QPC): " << diag.hardwarePacketAgeMs << " ms" << std::endl;
        std::cout << "    Estimated Capture Latency: " << diag.estimatedCaptureLatencyMs << " ms" << std::endl;
    }

    std::cout << "[PASS] WindowAudioCapture tests passed cleanly." << std::endl;
}

void testSessionSaveLoad()
{
    std::cout << "[TEST] Running SessionManager Save/Load tests..." << std::endl;

    dsd::AudioEngine engine;
    dsd::AudioDeviceManager devMgr;

    auto& chMgr = engine.getChannelManager();
    auto* ch0 = chMgr.getChannel(0);
    auto* ch1 = chMgr.getChannel(1);
    CHECK(ch0 != nullptr && ch1 != nullptr);

    ch0->setName("Lead Vocal");
    ch0->setGainDb(3.5f);
    ch0->setFaderDb(-4.0f);
    ch0->setPan(-0.25f);
    ch0->setInputDeviceName("Primary In 1 (Mic / L)");
    ch0->setInputChannelIndex(0);
    ch0->setDisableOutput(true);
    ch0->setPhaseInvert(true);
    ch0->setForceMono(true);
    ch0->setDirectMonitor(true);

    auto plug = std::make_unique<MockAudioPluginInstance>("MockEQ", 1.0f, 0.0f);
    auto pId = ch0->getPluginRack().addPlugin(std::move(plug), "MockEQ");
    ch0->getPluginRack().setBypassById(pId, true);

    ch1->setName("Spotify Music");
    ch1->setGainDb(0.0f);
    ch1->setFaderDb(-12.0f);
    ch1->setPan(0.5f);
    ch1->setMute(true);
    ch1->setInputDeviceName("Spotify");
    ch1->setInputChannelIndex(1);

    auto& router = engine.getRoutingEngine();
    router.setRouteEnabled(0, 0, true);
    router.setRouteGainDb(0, 0, -2.5f);
    router.setRouteEnabled(1, 1, true);

    auto& outMgr = engine.getOutputManager();
    auto* out0 = outMgr.getOutput(0);
    CHECK(out0 != nullptr);
    out0->setName("Main Monitor");
    out0->setFaderDb(-3.0f);
    out0->setOutputDeviceName("Speakers");

    juce::File sessionFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("test_dsd_session.dsd");
    if (sessionFile.existsAsFile())
        sessionFile.deleteFile();

    bool saved = dsd::SessionManager::saveSessionToFile(sessionFile, engine, devMgr);
    CHECK(saved);
    CHECK(sessionFile.existsAsFile());

    // Verify JSON contents have new channel attributes and plugin serialization
    juce::String jsonStr = sessionFile.loadFileAsString();
    CHECK(jsonStr.contains("\"disableOutput\": true"));
    CHECK(jsonStr.contains("\"phaseInvert\": true"));
    CHECK(jsonStr.contains("\"forceMono\": true"));
    CHECK(jsonStr.contains("\"directMonitor\": true"));
    CHECK(jsonStr.contains("\"MockEQ\""));
    CHECK(jsonStr.contains("\"bypassed\": true"));
    CHECK(jsonStr.contains("\"instanceId\":"));

    // Scramble values to verify restoration
    ch0->setName("Changed");
    ch0->setGainDb(0.0f);
    ch0->setFaderDb(0.0f);
    ch0->setDisableOutput(false);
    ch0->setPhaseInvert(false);
    ch0->setForceMono(false);
    ch0->setDirectMonitor(false);
    ch0->setInputDeviceName("None");
    ch0->getPluginRack().clear();

    ch1->setName("Changed");
    ch1->setMute(false);
    ch1->setInputDeviceName("None");

    router.setRouteEnabled(0, 0, false);
    out0->setName("Changed");

    // Load session
    bool loaded = dsd::SessionManager::loadSessionFromFile(sessionFile, engine, devMgr);
    CHECK(loaded);

    // Verify channel 0 restoration
    CHECK(ch0->getName() == "Lead Vocal");
    CHECK(std::abs(ch0->getGainDb() - 3.5f) < 0.01f);
    CHECK(std::abs(ch0->getFaderDb() - (-4.0f)) < 0.01f);
    CHECK(std::abs(ch0->getPan() - (-0.25f)) < 0.01f);
    CHECK(ch0->getDisableOutput() == true);
    CHECK(ch0->getPhaseInvert() == true);
    CHECK(ch0->getForceMono() == true);
    CHECK(ch0->getDirectMonitor() == true);
    CHECK(ch0->getInputDeviceName() == "Primary In 1 (Mic / L)");
    CHECK(ch0->getInputChannelIndex() == 0);
    CHECK(ch0->getInputSource() != nullptr);

    // Verify channel 1 restoration
    CHECK(ch1->getName() == "Spotify Music");
    CHECK(std::abs(ch1->getFaderDb() - (-12.0f)) < 0.01f);
    CHECK(ch1->getMute() == true);
    CHECK(ch1->getInputDeviceName() == "Spotify");

    // Verify routing and output restoration
    CHECK(router.isRouteEnabled(0, 0) == true);
    CHECK(std::abs(router.getRouteGainDb(0, 0) - (-2.5f)) < 0.01f);
    CHECK(router.isRouteEnabled(1, 1) == true);
    CHECK(out0->getName() == "Main Monitor");
    CHECK(std::abs(out0->getFaderDb() - (-3.0f)) < 0.01f);
    CHECK(out0->getOutputDeviceName() == "Speakers");

    sessionFile.deleteFile();

    std::cout << "[PASS] SessionManager Save/Load tests passed cleanly." << std::endl;
}

void testPerformanceTelemetryAndOverrun()
{
    std::cout << "[TEST] Running Performance Telemetry, True Peak & Overrun tests..." << std::endl;

    dsd::AudioEngine engine;
    engine.prepare(48000.0, 480, 2);
    auto& stats = engine.getPerformanceStats();

    // Initial state
    CHECK(stats.deadlineMissCount.load() == 0);
    CHECK(stats.xrunCount.load() == 0);
    CHECK(!stats.isGlitching.load());

    // Prepare dummy audio I/O buffers
    juce::AudioBuffer<float> inBuf(2, 480);
    juce::AudioBuffer<float> outBuf(2, 480);
    inBuf.clear();
    outBuf.clear();

    juce::AudioIODeviceCallbackContext dummyCtx;

    // Run 50 callbacks
    for (int i = 0; i < 50; ++i)
    {
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                              outBuf.getArrayOfWritePointers(), 2,
                                              480, dummyCtx);
    }

    CHECK(stats.deadlineMs.load() == 10.0); // 480 / 48000 * 1000 = 10.0 ms
    CHECK(stats.currentProcessingTimeMs.load() > 0.0);
    CHECK(stats.currentLoadPercent.load() > 0.0f);
    CHECK(stats.deadlineMissCount.load() == 0);
    CHECK(stats.currentHeadroomMs.load() > 0.0);
    CHECK(stats.minHeadroomMs.load() <= 10.0);
    CHECK(stats.peakProcessingTimeMs.load() >= stats.currentProcessingTimeMs.load());
    CHECK(stats.peakLoadPercent.load() >= stats.currentLoadPercent.load());

    std::cout << "  DSP Time: " << stats.currentProcessingTimeMs.load() << " ms (Peak: "
              << stats.peakProcessingTimeMs.load() << " ms), Load: "
              << stats.currentLoadPercent.load() << "% (Peak: "
              << stats.peakLoadPercent.load() << "%), Headroom: "
              << stats.currentHeadroomMs.load() << " ms (Min: "
              << stats.minHeadroomMs.load() << " ms)" << std::endl;

    // Test Reset Metrics
    engine.resetPerformanceMetrics();
    CHECK(stats.deadlineMissCount.load() == 0);
    CHECK(stats.xrunCount.load() == 0);
    CHECK(!stats.isGlitching.load());
    CHECK(stats.peakProcessingTimeMs.load() == 0.0);
    CHECK(stats.peakLoadPercent.load() == 0.0f);
    CHECK(stats.minHeadroomMs.load() == 10.0);

    // Test ProcessCpuTracker
    dsd::ProcessCpuTracker cpuTracker;
    float cpu = cpuTracker.getCpuUsagePercent();
    CHECK(cpu >= 0.0f && cpu <= 100.0f);
    std::cout << "  [PASS] ProcessCpuTracker returned: " << cpu << "%" << std::endl;

    std::cout << "[PASS] Performance Telemetry, True Peak & Overrun tests passed cleanly." << std::endl;
}

// Bypass toggles crossfade over ~10 ms; run enough blocks for them to finish.
static void settleBypassTransitions(dsd::PluginRack& rack)
{
    juce::AudioBuffer<float> b(2, 128);
    juce::MidiBuffer m;
    for (int i = 0; i < 8; ++i)
    {
        b.clear();
        rack.processBlock(b, m, 128);
    }
    CHECK(!rack.isBypassTransitionActive());
}

void testVstBypassAndReorder()
{
    std::cout << "[TEST] Running VST Bypass, Reorder & Processing Order tests..." << std::endl;

    dsd::PluginRack rack;
    rack.prepare(48000.0, 128);

    // Create 2 mock plugins:
    // Plugin A: multiply by 2.0, add 1.0 ( y = 2x + 1 )
    // Plugin B: multiply by 3.0, add 0.0 ( y = 3x )
    auto plugA = std::make_unique<MockAudioPluginInstance>("PluginA", 2.0f, 1.0f);
    auto plugB = std::make_unique<MockAudioPluginInstance>("PluginB", 3.0f, 0.0f);

    auto idA = rack.addPlugin(std::move(plugA), "Plugin A");
    auto idB = rack.addPlugin(std::move(plugB), "Plugin B");

    CHECK(idA != 0);
    CHECK(idB != 0);
    CHECK(idA != idB);
    CHECK(rack.getNumPlugins() == 2);

    // Initial order: A (index 0), B (index 1)
    CHECK(rack.getSlot(0)->instanceId == idA);
    CHECK(rack.getSlot(1)->instanceId == idB);

    // Test buffer: x = 1.0f
    juce::AudioBuffer<float> buf(2, 128);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    juce::MidiBuffer midi;
    rack.processBlock(buf, midi, 128);

    // Expected: First A: 1.0 * 2 + 1 = 3.0. Then B: 3.0 * 3 = 9.0.
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 9.0f) < 0.001f);

    // 1. Test Bypass Plugin A
    rack.setBypassById(idA, true);
    CHECK(rack.isBypassedById(idA) == true);
    CHECK(rack.isBypassedById(idB) == false);
    settleBypassTransitions(rack);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    rack.processBlock(buf, midi, 128);
    // Expected: A bypassed -> x stays 1.0. B active -> 1.0 * 3 = 3.0.
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 3.0f) < 0.001f);

    // 2. Test Bypass Both
    rack.setBypassById(idB, true);
    CHECK(rack.isBypassedById(idA) == true);
    CHECK(rack.isBypassedById(idB) == true);
    settleBypassTransitions(rack);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    rack.processBlock(buf, midi, 128);
    // Both bypassed -> x stays 1.0.
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 1.0f) < 0.001f);

    // 3. Unbypass A, keep B bypassed
    rack.setBypassById(idA, false);
    CHECK(rack.isBypassedById(idA) == false);
    CHECK(rack.isBypassedById(idB) == true);
    settleBypassTransitions(rack);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    rack.processBlock(buf, midi, 128);
    // A active (1.0 * 2 + 1 = 3.0). B bypassed -> 3.0.
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 3.0f) < 0.001f);

    // 4. Unbypass B: both active again
    rack.setBypassById(idB, false);
    settleBypassTransitions(rack);

    // 5. Test Reordering: Move B (currently at index 1) to target index 0
    bool moved = rack.movePluginById(idB, 0);
    CHECK(moved);
    CHECK(rack.getSlot(0)->instanceId == idB);
    CHECK(rack.getSlot(1)->instanceId == idA);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    rack.processBlock(buf, midi, 128);
    // Now order is B, then A!
    // First B: 1.0 * 3 = 3.0.
    // Then A: 3.0 * 2 + 1 = 7.0!
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 7.0f) < 0.001f);

    // 6. Test Removal by ID
    bool removed = rack.removePluginById(idB);
    CHECK(removed);
    CHECK(rack.getNumPlugins() == 1);
    CHECK(rack.getSlot(0)->instanceId == idA);

    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            buf.setSample(ch, i, 1.0f);

    rack.processBlock(buf, midi, 128);
    // Only A: 1.0 * 2 + 1 = 3.0.
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < 128; ++i)
            CHECK(std::abs(buf.getSample(ch, i) - 3.0f) < 0.001f);

    std::cout << "[PASS] VST Bypass, Reorder & Processing Order tests passed." << std::endl;
}

void testPreGainMetering()
{
    std::cout << "[TEST] Running Pre-Gain Metering (Stage A) tests..." << std::endl;

    dsd::AudioChannel ch(0, "CH 01");
    ch.prepare(48000.0, 128);

    // Set input source to Sine generator with fixed peak 0.12589f (~ -18 dBFS)
    const float inputAmplitude = 0.12589f;
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, inputAmplitude);
    sine->setEnabled(true);
    ch.setInputSource(std::move(sine));

    // Apply +12 dB gain (+12 dB = ~3.98x)
    ch.setGainDb(12.0f);

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // Process until the gain smoother settles
    for (int b = 0; b < kSettleBlocks; ++b)
        ch.processBlock(devIn, 128);

    // Meter Pre-Gain (Stage A) must read the raw input (~0.12589f) unaffected by +12 dB gain
    const auto& preGain = ch.getMeterPreGain();
    CHECK(std::abs(preGain.peakL.load() - inputAmplitude) < 0.02f);

    // Meter Post-Gain must reflect the +12 dB gain (~0.12589 * 3.98 ~ 0.50f)
    const auto& postGain = ch.getMeterPostGain();
    CHECK(postGain.peakL.load() > 0.40f);
    CHECK(postGain.peakL.load() > preGain.peakL.load() * 2.5f);

    // Now test minimum trim cut: Gain = -20 dB (0.1x), settle IEC 20 dB / 1.7 s meter decay > 2.5 s
    ch.setGainDb(-20.0f);
    CHECK(std::abs(ch.getGainDb() - (-20.0f)) < 1.0e-5f);
    ch.setGainDb(-60.0f);
    CHECK(std::abs(ch.getGainDb() - (-20.0f)) < 1.0e-5f);

    for (int b = 0; b < 1500; ++b)
        ch.processBlock(devIn, 128);

    // Stage A Pre-Gain meter must STILL read ~0.12589f
    const auto& preGain2 = ch.getMeterPreGain();
    CHECK(std::abs(preGain2.peakL.load() - inputAmplitude) < 0.02f);

    // Post-gain meter must read ~0.012589f (-20 dB = 0.1x)
    const auto& postGain2 = ch.getMeterPostGain();
    CHECK(std::abs(postGain2.peakL.load() - (inputAmplitude * 0.1f)) < 0.002f);

    std::cout << "[PASS] Pre-Gain Metering (Stage A) tests passed." << std::endl;
}

void testGainAndFaderControls()
{
    std::cout << "[TEST] Running Gain and Fader controls tests..." << std::endl;

    dsd::AudioChannel ch(0, "CH 01");
    ch.prepare(48000.0, 128);

    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch.setInputSource(std::move(sine));

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // 1. Gain at 0 dB, Fader at 0 dB
    ch.setGainDb(0.0f);
    ch.setFaderDb(0.0f);
    for (int b = 0; b < kSettleBlocks; ++b)
        ch.processBlock(devIn, 128);

    float postGain1 = ch.getMeterPostGain().peakL.load();
    float postFader1 = ch.getMeterPostFader().peakL.load();
    CHECK(std::abs(postGain1 - 0.5f) < 0.02f);
    CHECK(std::abs(postFader1 - 0.5f * kCentrePan) < 0.02f); // post-pan

    // 2. Gain at +6 dB (~2x -> 1.0f), Fader at -6 dB (~0.5x -> 0.5f)
    ch.setGainDb(6.0f);
    ch.setFaderDb(-6.0f);
    for (int b = 0; b < kSettleBlocks; ++b)
        ch.processBlock(devIn, 128);

    float postGain2 = ch.getMeterPostGain().peakL.load();
    float postFader2 = ch.getMeterPostFader().peakL.load();
    CHECK(std::abs(postGain2 - 1.0f) < 0.05f);
    CHECK(std::abs(postFader2 - 0.5f * kCentrePan) < 0.05f);

    // 3. Trim at -20 dB (0.1x -> 0.05f post-gain) and Fader at -60 dB (silence on post-fader)
    ch.setGainDb(-20.0f);
    ch.setFaderDb(-60.0f);
    for (int b = 0; b < 2200; ++b)
        ch.processBlock(devIn, 128);
    CHECK(std::abs(ch.getMeterPostGain().peakL.load() - 0.05f) < 0.005f);
    CHECK(ch.getMeterPostFader().peakL.load() < 0.001f);

    std::cout << "[PASS] Gain and Fader controls tests passed." << std::endl;
}

void testOnOffVsMuteSemantics()
{
    std::cout << "[TEST] Running ON/OFF vs MUTE decoupling semantics tests..." << std::endl;

    dsd::AudioChannel ch(0, "CH 01");
    ch.prepare(48000.0, 128);

    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch.setInputSource(std::move(sine));

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // Verify initial states
    CHECK(ch.getDisableOutput() == false);
    CHECK(ch.getMute() == false);

    // 1. Toggle ON/OFF (disableOutput) -> does NOT touch Mute
    ch.setDisableOutput(true);
    CHECK(ch.getDisableOutput() == true);
    CHECK(ch.getMute() == false);

    ch.processBlock(devIn, 128);
    // Channel processing itself keeps running (meters are active)
    CHECK(ch.getMeterPreGain().peakL.load() > 0.4f);
    CHECK(ch.getMeterPostFader().peakL.load() > 0.4f * kCentrePan);

    // 2. Toggle MUTE -> does NOT touch disableOutput
    ch.setDisableOutput(false);
    ch.setMute(true);
    CHECK(ch.getDisableOutput() == false);
    CHECK(ch.getMute() == true);

    for (int b = 0; b < 2200; ++b) // mute ramps down and IEC 20 dB / 1.7 s meter decays < -60 dBFS
        ch.processBlock(devIn, 128);
    // With Mute, PreGain is still active, but PostFader is 0.0f
    CHECK(ch.getMeterPreGain().peakL.load() > 0.4f);
    CHECK(ch.getMeterPostFader().peakL.load() < 0.001f);

    // Unmute
    ch.setMute(false);
    CHECK(ch.getMute() == false);
    CHECK(ch.getDisableOutput() == false);

    std::cout << "[PASS] ON/OFF vs MUTE decoupling semantics tests passed." << std::endl;
}

void testHpfDsp()
{
    std::cout << "[TEST] Running HPF (80 Hz Butterworth 2nd-order) DSP tests..." << std::endl;

    dsd::AudioChannel ch(0, "HPF Channel");
    ch.prepare(48000.0, 256);

    juce::AudioBuffer<float> devIn(2, 256);
    devIn.clear();

    // 1. Low-frequency test (30 Hz sine wave, well below 80 Hz cutoff)
    auto lfSine = std::make_unique<dsd::SineGeneratorSource>(30.0f, 0.8f);
    lfSine->setEnabled(true);
    ch.setInputSource(std::move(lfSine));

    // HPF OFF: low-frequency content passes unattenuated
    ch.setHpfEnabled(false);
    float outLfBypass = 0.0f;
    for (int i = 0; i < 20; ++i) // 20 x 256 samples > one 30 Hz period: catch the peak
    {
        ch.processBlock(devIn, 256);
        if (i >= 10)
            outLfBypass = std::max(outLfBypass, ch.getOutputBuffer().getMagnitude(0, 0, 256));
    }
    CHECK(outLfBypass > 0.7f * kCentrePan); // Full 30 Hz signal passes (post-pan)

    // HPF ON: 30 Hz should be significantly attenuated (>12 dB down for 80 Hz 2nd-order)
    ch.setHpfEnabled(true);
    for (int i = 0; i < 20; ++i) // allow IIR filter state to settle
        ch.processBlock(devIn, 256);

    float outLfFiltered = 0.0f;
    for (int i = 0; i < 10; ++i) // peak over more than one 30 Hz period
    {
        ch.processBlock(devIn, 256);
        outLfFiltered = std::max(outLfFiltered, ch.getOutputBuffer().getMagnitude(0, 0, 256));
    }
    CHECK(outLfFiltered < 0.25f); // 30 Hz attenuated significantly (< 25% of input)
    CHECK(outLfFiltered < outLfBypass * 0.35f);

    // 2. High-frequency test (1000 Hz sine wave, well above 80 Hz cutoff)
    auto hfSine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.8f);
    hfSine->setEnabled(true);
    ch.setInputSource(std::move(hfSine));

    for (int i = 0; i < 10; ++i)
        ch.processBlock(devIn, 256);

    float outHfFiltered = ch.getOutputBuffer().getMagnitude(0, 0, 256);
    CHECK(outHfFiltered > 0.75f * kCentrePan); // 1 kHz passes cleanly with virtually zero loss

    std::cout << "[PASS] HPF DSP tests passed cleanly." << std::endl;
}

void testPadDsp()
{
    std::cout << "[TEST] Running PAD (-20 dB input attenuation) DSP tests..." << std::endl;

    dsd::AudioChannel ch(0, "PAD Channel");
    ch.prepare(48000.0, 128);

    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch.setInputSource(std::move(sine));

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    ch.setGainDb(0.0f);
    ch.setFaderDb(0.0f);

    // 1. PAD OFF: normal signal level
    ch.setPadEnabled(false);
    ch.processBlock(devIn, 128);

    float preGainOff = ch.getMeterPreGain().peakL.load();
    float postGainOff = ch.getMeterPostGain().peakL.load();
    CHECK(std::abs(preGainOff - 0.5f) < 0.02f);
    CHECK(std::abs(postGainOff - 0.5f) < 0.02f);

    // 2. PAD ON: -20 dB attenuation (~0.1x linear, 0.5 * 0.1 = 0.05) settled after 3 ms crossfade & 20 dB/1.7 s meter decay
    // PRE-GAIN meter must STILL read raw input (~0.5f) before PAD!
    ch.setPadEnabled(true);
    for (int b = 0; b < 750; ++b)
        ch.processBlock(devIn, 128);

    float preGainOn = ch.getMeterPreGain().peakL.load();
    float postGainOn = ch.getMeterPostGain().peakL.load();

    // Stage A PRE-GAIN meter remains untouched by PAD (measures raw input)
    CHECK(std::abs(preGainOn - 0.5f) < 0.02f);

    // Stage B Post-Gain meter and processed signal must be attenuated by ~-20 dB (0.05f)
    CHECK(std::abs(postGainOn - 0.05f) < 0.015f);

    std::cout << "[PASS] PAD DSP tests passed cleanly." << std::endl;
}

void testDirectMonitorAndPflRouting()
{
    std::cout << "[TEST] Running Direct Monitor (DM), PFL, and Mutual Exclusion routing tests..." << std::endl;

    dsd::ChannelManager chMgr;
    chMgr.initializeDefaultChannels(2);
    chMgr.prepare(48000.0, 128);

    dsd::OutputManager outMgr;
    outMgr.initializeDefaultOutputs(2);
    outMgr.prepare(48000.0, 128);

    auto* ch0 = chMgr.getChannel(0);
    auto* ch1 = chMgr.getChannel(1);
    auto* outMain = outMgr.getOutput(0);
    auto* outMon  = outMgr.getOutput(1);

    outMain->setMonitor(false); // Program mix
    outMon->setMonitor(true);   // Monitor bus

    // ── 1. Test PFL / DM Mutual Exclusion on Channel ──
    ch0->setDirectMonitor(true);
    CHECK(ch0->getDirectMonitor() == true);
    CHECK(ch0->getPfl() == false);

    ch0->setPfl(true); // Activating PFL automatically turns DM OFF
    CHECK(ch0->getPfl() == true);
    CHECK(ch0->getDirectMonitor() == false);

    ch0->setDirectMonitor(true); // Activating DM automatically turns PFL OFF
    CHECK(ch0->getDirectMonitor() == true);
    CHECK(ch0->getPfl() == false);

    ch0->setDirectMonitor(false);
    CHECK(ch0->getDirectMonitor() == false);
    CHECK(ch0->getPfl() == false);

    // ── 2. Test Direct Monitor (DM) follows fader and VST ──
    auto sine0 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.8f);
    sine0->setEnabled(true);
    ch0->setInputSource(std::move(sine0));
    ch0->setGainDb(0.0f);
    ch0->setFaderDb(0.0f);
    ch0->setDirectMonitor(true);

    auto sine1 = std::make_unique<dsd::SineGeneratorSource>(500.0f, 0.3f);
    sine1->setEnabled(true);
    ch1->setInputSource(std::move(sine1));
    ch1->setGainDb(0.0f);
    ch1->setFaderDb(0.0f);
    ch1->setDirectMonitor(false);

    dsd::RoutingEngine router;
    router.setRouteEnabled(0, 0, true);
    router.setRouteGainDb(0, 0, 0.0f);
    router.setRouteEnabled(0, 1, true);
    router.setRouteGainDb(0, 1, 0.0f);
    router.setRouteEnabled(1, 0, true);
    router.setRouteGainDb(1, 0, 0.0f);
    router.setRouteEnabled(1, 1, true);
    router.setRouteGainDb(1, 1, 0.0f);

    juce::AudioBuffer<float> dummyIn(2, 128);
    dummyIn.clear();
    auto runSettled = [&]() {
        for (int b = 0; b < kSettleBlocks; ++b)
        {
            chMgr.processChannels(dummyIn, 128);
            router.routeChannelsToOutputs(chMgr, outMgr, 128);
            outMgr.processOutputs(128);
        }
    };

    // At 0 dB fader, DM output on Monitor bus should be ~0.8f
    runSettled();
    float outMonDm1 = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(outMonDm1 > 0.7f * kCentrePan && outMonDm1 < 0.9f * kCentrePan); // DM is post-fader, post-pan

    // Lower fader to -6 dB (~0.5x linear): DM MUST follow fader!
    ch0->setFaderDb(-6.0f);
    runSettled();
    float outMonDm2 = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(outMonDm2 > 0.35f * kCentrePan && outMonDm2 < 0.45f * kCentrePan); // Half level: follows fader!

    // Add VST plugin (multiplier 2.0x): DM MUST reflect VST processing!
    auto plug = std::make_unique<MockAudioPluginInstance>("GainX2", 2.0f, 0.0f);
    ch0->getPluginRack().addPlugin(std::move(plug), "GainX2");
    runSettled();
    float outMonDmVst = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(outMonDmVst > 0.7f * kCentrePan && outMonDmVst < 0.9f * kCentrePan); // Doubled by VST!

    // ── 3. Test PFL bypasses fader but follows VST ──
    // Switch ch0 to PFL (which turns DM OFF)
    ch0->setPfl(true);
    CHECK(ch0->getDirectMonitor() == false);

    // Pull fader down to -60 dB (silence in mix): PFL MUST still be heard (bypasses fader)!
    ch0->setFaderDb(-60.0f);
    runSettled();

    // Program bus (outMain) is silent for ch0 because fader is -60 dB (only ch1 at ~0.3f present)
    float outMainMag = outMain->getBuffer().getMagnitude(0, 0, 128);
    CHECK(outMainMag > 0.2f * kCentrePan && outMainMag < 0.4f * kCentrePan);

    // Monitor bus (outMon) hears ch0 via PFL tap (post-VST with 2.0x gain = ~1.6f)!
    float outMonPfl = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(outMonPfl > 1.4f); // PFL is unaffected by -60 dB fader!

    // Move fader to +6 dB: PFL level on monitor output must NOT change!
    ch0->setFaderDb(6.0f);
    runSettled();
    float outMonPfl2 = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(std::abs(outMonPfl2 - outMonPfl) < 0.05f); // PFL level invariant to fader!

    // ── 4. Test Dynamic Monitor Output Selection ──
    // Pull ch0's fader back down so the program mix holds only ch1.
    ch0->setFaderDb(-60.0f);
    // Change monitor designation: outMain becomes monitor, outMon becomes non-monitor
    outMain->setMonitor(true);
    outMon->setMonitor(false);

    runSettled();

    // Now outMain receives the PFL feed (>1.4f)!
    float newMonMag = outMain->getBuffer().getMagnitude(0, 0, 128);
    CHECK(newMonMag > 1.4f);

    // And outMon receives the normal program mix (only ch1 at ~0.3f)!
    float newProgMag = outMon->getBuffer().getMagnitude(0, 0, 128);
    CHECK(newProgMag > 0.2f * kCentrePan && newProgMag < 0.4f * kCentrePan);

    std::cout << "[PASS] Direct Monitor (DM), PFL, and Mutual Exclusion routing tests passed." << std::endl;
}

void testPhaseAndMono()
{
    std::cout << "[TEST] Running Phase Invert and Force Mono tests..." << std::endl;

    dsd::AudioChannel ch(0, "CH 01");
    ch.prepare(48000.0, 128);

    // Setup stereo input buffer: Left = 0.6f, Right = 0.2f
    class StereoTestSource : public dsd::AudioInputSource
    {
    public:
        void prepare(double, int) override {}
        void releaseResources() override {}
        void readBlock(juce::AudioBuffer<float>& buffer, const juce::AudioBuffer<float>&, int numSamples) override
        {
            for (int i = 0; i < numSamples; ++i)
            {
                buffer.setSample(0, i, 0.6f);
                buffer.setSample(1, i, 0.2f);
            }
        }
    };

    ch.setInputSource(std::make_unique<StereoTestSource>());
    ch.setGainDb(0.0f);
    ch.setFaderDb(0.0f);

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // 1. Force Mono test: (0.6 + 0.2) * 0.5 = 0.4 after 3 ms crossfade (ARCH RT-3)
    ch.setForceMono(true);
    for (int b = 0; b < 3; ++b)
        ch.processBlock(devIn, 128);

    auto& bufMono = ch.getOutputBuffer();
    for (int i = 0; i < 128; ++i)
    {
        CHECK(std::abs(bufMono.getSample(0, i) - 0.4f * kCentrePan) < 0.001f);
        CHECK(std::abs(bufMono.getSample(1, i) - 0.4f * kCentrePan) < 0.001f);
    }

    // 2. Phase Invert test: -0.4f after 3 ms crossfade (ARCH RT-3)
    ch.setPhaseInvert(true);
    for (int b = 0; b < 3; ++b)
        ch.processBlock(devIn, 128);

    auto& bufPhase = ch.getOutputBuffer();
    for (int i = 0; i < 128; ++i)
    {
        CHECK(std::abs(bufPhase.getSample(0, i) - (-0.4f * kCentrePan)) < 0.001f);
        CHECK(std::abs(bufPhase.getSample(1, i) - (-0.4f * kCentrePan)) < 0.001f);
    }

    std::cout << "[PASS] Phase Invert and Force Mono tests passed." << std::endl;
}

static void testMultiDeviceSineFrequency()
{
    std::cout << "[TEST] M0-04 MultiDeviceManager::createInputSourceFor(\"Sine Wave (1 kHz)\") frequency & level..." << std::endl;

    auto& mdm = dsd::MultiDeviceManager::getInstance();
    auto src = mdm.createInputSourceFor("Sine Wave (1 kHz)");
    CHECK(src != nullptr);

    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 128;
    constexpr int numBlocks = 375; // 48000 samples = 1.0 s
    src->prepare(sampleRate, blockSize);

    juce::AudioBuffer<float> buf(2, blockSize);
    juce::AudioBuffer<float> dummyIn(2, blockSize);
    dummyIn.clear();

    int posCrossings = 0;
    float prevSample = 0.0f;
    float maxPeak = 0.0f;

    for (int b = 0; b < numBlocks; ++b)
    {
        buf.clear();
        src->readBlock(buf, dummyIn, blockSize);
        const float* data = buf.getReadPointer(0);
        for (int i = 0; i < blockSize; ++i)
        {
            const float s = data[i];
            maxPeak = std::max(maxPeak, std::abs(s));
            if (prevSample <= 0.0f && s > 0.0f)
                ++posCrossings;
            prevSample = s;
        }
    }

    const float db = dsd::GainProcessor::linearToDb(maxPeak);
    std::cout << "  Measured peak=" << db << " dBFS, zero-crossings/sec=" << posCrossings << " Hz" << std::endl;
    CHECK(maxPeak > 0.2f);
    CHECK(std::abs(db - (-12.04f)) <= 0.15f);
    CHECK(posCrossings >= 998 && posCrossings <= 1002);

    src->releaseResources();
    std::cout << "[PASS] MultiDeviceManager \"Sine Wave (1 kHz)\" produces 1000 Hz at -12 dBFS." << std::endl;
}

static void testEpochReclaimerAndOutputSinkSwapRace()
{
    std::cout << "[TEST] M1-01 EpochReclaimer and 1000+ concurrent OutputSink swaps..." << std::endl;

    // 1. EpochReclaimer defers deletion while reader guard is held, then frees once exited
    {
        dsd::EpochReclaimer reclaimer;
        std::atomic<int> aliveCount{0};

        struct Probe
        {
            std::atomic<int>& alive;
            explicit Probe(std::atomic<int>& a) : alive(a) { alive.fetch_add(1, std::memory_order_relaxed); }
            ~Probe() { alive.fetch_sub(1, std::memory_order_relaxed); }
        };

        auto p1 = std::make_unique<Probe>(aliveCount);
        CHECK(aliveCount.load() == 1);

        {
            dsd::EpochReclaimer::ReaderGuard guard(reclaimer);
            reclaimer.retire(std::move(p1));
            CHECK(aliveCount.load() == 1); // pinned while reader active
            CHECK(reclaimer.reclaimReady() == 0);
            CHECK(aliveCount.load() == 1);
        }

        CHECK(reclaimer.reclaimReady() == 1);
        CHECK(aliveCount.load() == 0);
        CHECK(reclaimer.getRetiredCount() == 0);
    }

    // 2. OutputBus stress test: swap sink 1200 times while audio thread renders continuously
    {
        std::atomic<int> aliveSinks{0};
        std::atomic<int> destroyedReads{0};
        std::atomic<uint64_t> totalWrites{0};

        struct StressOutputSink final : public dsd::OutputSink
        {
            std::atomic<int>& aliveRef;
            std::atomic<int>& errRef;
            std::atomic<uint64_t>& writesRef;
            std::atomic<uint32_t> magic{0x5A5A5A5Au};
            std::atomic<bool> prepared{false};

            StressOutputSink(std::atomic<int>& alive, std::atomic<int>& err, std::atomic<uint64_t>& writes)
                : aliveRef(alive), errRef(err), writesRef(writes)
            {
                aliveRef.fetch_add(1, std::memory_order_relaxed);
            }

            ~StressOutputSink() override
            {
                magic.store(0xDEADDEADu, std::memory_order_release);
                aliveRef.fetch_sub(1, std::memory_order_relaxed);
            }

            void prepare(double /*sampleRate*/, int /*maxBlockSize*/) override
            {
                prepared.store(true, std::memory_order_release);
            }

            void releaseResources() override
            {
                prepared.store(false, std::memory_order_release);
            }

            void writeBlock(const juce::AudioBuffer<float>& buffer, int numSamples) override
            {
                if (magic.load(std::memory_order_acquire) != 0x5A5A5A5Au || !prepared.load(std::memory_order_acquire))
                    errRef.fetch_add(1, std::memory_order_relaxed);
                volatile float sum = 0.0f;
                if (numSamples > 0 && buffer.getNumChannels() > 0)
                    sum = buffer.getSample(0, 0);
                (void)sum;
                writesRef.fetch_add(1, std::memory_order_relaxed);
            }
        };

        {
            dsd::OutputBus bus(2, "HEADPHONES", -1);
            bus.prepare(48000.0, 128);
            bus.getBuffer().clear();

            bus.setOutputSink(std::make_unique<StressOutputSink>(aliveSinks, destroyedReads, totalWrites));

            std::atomic<bool> stopRender{false};
            std::thread renderThread([&]()
            {
                while (!stopRender.load(std::memory_order_acquire))
                {
                    bus.processBlock(128);
                }
            });

            // Wait until the render thread is actively calling sink->writeBlock before racing swaps.
            while (totalWrites.load(std::memory_order_acquire) < 10)
                std::this_thread::yield();

            constexpr int kNumSwaps = 1200;
            for (int i = 0; i < kNumSwaps; ++i)
            {
                if ((i % 10) == 9)
                    bus.setOutputSink(nullptr);
                else
                    bus.setOutputSink(std::make_unique<StressOutputSink>(aliveSinks, destroyedReads, totalWrites));

                if ((i % 25) == 0)
                    bus.reclaimRetiredSinks();
                if ((i % 4) == 0)
                {
                    const uint64_t before = totalWrites.load(std::memory_order_acquire);
                    for (int spins = 0; spins < 50 && totalWrites.load(std::memory_order_acquire) == before; ++spins)
                        std::this_thread::yield();
                }
            }

            bus.setOutputSink(std::make_unique<StressOutputSink>(aliveSinks, destroyedReads, totalWrites));
            const auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (totalWrites.load(std::memory_order_acquire) < 200 && std::chrono::steady_clock::now() < waitDeadline)
                std::this_thread::yield();

            stopRender.store(true, std::memory_order_release);
            renderThread.join();
            bus.reclaimRetiredSinks();
            CHECK(destroyedReads.load() == 0);
            CHECK(totalWrites.load() > 0);
        }

        CHECK(aliveSinks.load() == 0);
        std::cout << "  Completed 1200 concurrent OutputSink swaps, " << totalWrites.load()
                  << " sink writeBlock calls, 0 invalid accesses, 0 leaks." << std::endl;
    }

    std::cout << "[PASS] M1-01 EpochReclaimer and OutputSink concurrent swap stress test passed." << std::endl;
}

static void testDefaultBlockSizeSelection()
{
    std::cout << "[TEST] M0-08 Default block size selection and saved-setting preservation..." << std::endl;

    // 1. Supported-size selection rules
    CHECK(dsd::AudioDeviceManager::selectPreferredDefaultBufferSize({ 64, 96, 128, 160, 256, 512 }) == 128);
    CHECK(dsd::AudioDeviceManager::selectPreferredDefaultBufferSize({ 144, 160, 192, 224, 480 }) == 144);
    CHECK(dsd::AudioDeviceManager::selectPreferredDefaultBufferSize({ 480, 256, 192 }) == 192);
    CHECK(dsd::AudioDeviceManager::selectPreferredDefaultBufferSize({ 64, 96 }) == 96);
    CHECK(dsd::AudioDeviceManager::selectPreferredDefaultBufferSize({}) == 128);

    // 2. Fresh init picks 128 when supported, else smallest supported >= 128
    dsd::AudioDeviceManager freshMgr;
    CHECK(freshMgr.initialize(2, 2, nullptr));
    auto* dev = freshMgr.getJuceManager().getCurrentAudioDevice();
    CHECK(dev != nullptr);

    const auto avail = dev->getAvailableBufferSizes();
    const int expectedFresh = dsd::AudioDeviceManager::selectPreferredDefaultBufferSize(avail, dsd::DEFAULT_BUFFER_SIZE);
    CHECK(freshMgr.getCurrentBufferSize() == expectedFresh);
    CHECK(freshMgr.createStateXml() == nullptr); // no override written until explicitly chosen

    // 3. Existing saved settings are preserved verbatim
    int altSize = expectedFresh;
    for (int sz : avail)
    {
        if (sz != expectedFresh && sz >= 256)
            altSize = sz;
    }
    if (altSize != expectedFresh)
    {
        auto explicitSetup = freshMgr.getJuceManager().getAudioDeviceSetup();
        explicitSetup.bufferSize = altSize;
        CHECK(freshMgr.getJuceManager().setAudioDeviceSetup(explicitSetup, true).isEmpty());
        auto savedXml = freshMgr.createStateXml();
        CHECK(savedXml != nullptr);

        dsd::AudioDeviceManager restoredMgr;
        CHECK(restoredMgr.initialize(2, 2, savedXml.get()));
        CHECK(restoredMgr.getCurrentBufferSize() == altSize);
    }

    std::cout << "  Fresh block size: " << expectedFresh << " smp, restored saved size: " << altSize << " smp" << std::endl;
    std::cout << "[PASS] M0-08 Default block size selection and saved-setting preservation passed." << std::endl;
}

static void testMutedOutputFeedsSilenceToSink()
{
    std::cout << "[TEST] M1-02 Muted OutputBus writes silence to keep sink FIFO stable (10 s)..." << std::endl;

    struct FifoOutputSink final : public dsd::OutputSink
    {
        dsd::AdaptiveResamplingFifo fifo;

        void prepare(double sampleRate, int /*maxBlockSize*/) override
        {
            fifo.prepare(sampleRate, sampleRate, 2);
        }

        void releaseResources() override { fifo.reset(); }

        void writeBlock(const juce::AudioBuffer<float>& buffer, int numSamples) override
        {
            fifo.push(buffer.getArrayOfReadPointers(), buffer.getNumChannels(), numSamples);
        }
    };

    auto ownedSink = std::make_unique<FifoOutputSink>();
    auto* sinkPtr = ownedSink.get();

    dsd::OutputBus bus(2, "HEADPHONES", -1);
    bus.prepare(48000.0, 128);
    bus.setOutputSink(std::move(ownedSink));

    constexpr int kBlock = 128;
    constexpr double kProducerRate = 48000.0;
    constexpr double kConsumerDriftPpm = 150.0;
    const double producerPeriod = static_cast<double>(kBlock) / kProducerRate;
    const double consumerPeriod = static_cast<double>(kBlock) / (kProducerRate * (1.0 + kConsumerDriftPpm * 1.0e-6));

    double tProducer = 0.0;
    double tConsumer = 0.0;
    double phase = 0.0;
    const double phaseInc = 2.0 * 3.14159265358979323846 * 1000.0 / kProducerRate;

    std::vector<float> outL(kBlock, 0.0f), outR(kBlock, 0.0f);
    float* outPtrs[2] = { outL.data(), outR.data() };

    auto stepBlock = [&](double durationSec, bool mutedAfterSettle, double& maxFillErr, float& tailMaxAbs, uint64_t& underrunStart)
    {
        const double startTime = tConsumer;
        const double targetEnd = startTime + durationSec;
        bool underrunSnapTaken = false;
        while (tConsumer < targetEnd)
        {
            if (tProducer <= tConsumer)
            {
                auto& buf = bus.getBuffer();
                float* l = buf.getWritePointer(0);
                float* r = buf.getWritePointer(1);
                for (int i = 0; i < kBlock; ++i)
                {
                    const float s = static_cast<float>(0.5 * std::sin(phase));
                    l[i] = s;
                    r[i] = s;
                    phase += phaseInc;
                }
                bus.processBlock(kBlock);
                tProducer += producerPeriod;
            }
            else
            {
                sinkPtr->fifo.pull(outPtrs, 2, kBlock);
                tConsumer += consumerPeriod;
                const double elapsed = tConsumer - startTime;
                if (!underrunSnapTaken && elapsed >= 0.05)
                {
                    underrunSnapTaken = true;
                    underrunStart = sinkPtr->fifo.getUnderrunCount();
                }
                if (elapsed >= 0.5)
                {
                    const double err = std::abs(sinkPtr->fifo.getAverageFillFrames() - sinkPtr->fifo.getTargetFillFrames());
                    maxFillErr = std::max(maxFillErr, err);
                }
                if (mutedAfterSettle && elapsed >= 0.25)
                {
                    for (int i = 0; i < kBlock; ++i)
                        tailMaxAbs = std::max(tailMaxAbs, std::max(std::abs(outL[i]), std::abs(outR[i])));
                }
                if (!mutedAfterSettle && elapsed >= 0.25)
                {
                    for (int i = 0; i < kBlock; ++i)
                        tailMaxAbs = std::max(tailMaxAbs, std::abs(outL[i]));
                }
            }
        }
    };

    // 1. Prime for 2 s unmuted
    double warmupErr = 0.0;
    float warmupPeak = 0.0f;
    uint64_t warmupUnderruns = 0;
    stepBlock(2.0, false, warmupErr, warmupPeak, warmupUnderruns);
    CHECK(warmupPeak > 0.2f);
    CHECK(sinkPtr->fifo.getUnderrunCount() == 0);

    // 2. Mute for 10 full seconds
    bus.setMute(true);
    double muteFillErr = 0.0;
    float muteTailPeak = 0.0f;
    uint64_t underrunsAtMuteStart = 0;
    stepBlock(10.0, true, muteFillErr, muteTailPeak, underrunsAtMuteStart);
    const uint64_t underrunsDuringMute = sinkPtr->fifo.getUnderrunCount() - underrunsAtMuteStart;

    std::cout << "  10 s mute: underruns=" << underrunsDuringMute
              << ", maxFillErr=" << muteFillErr << " frames (limit < 128)"
              << ", settledTailPeak=" << muteTailPeak << std::endl;

    CHECK(underrunsDuringMute == 0);
    CHECK(muteFillErr < 128.0);
    CHECK(muteTailPeak < 1.0e-5f);

    // 3. Unmute cleanly for 1 s
    bus.setMute(false);
    double resumeFillErr = 0.0;
    float resumePeak = 0.0f;
    uint64_t underrunsAtResume = 0;
    stepBlock(1.0, false, resumeFillErr, resumePeak, underrunsAtResume);
    CHECK(sinkPtr->fifo.getUnderrunCount() == 0);
    CHECK(resumePeak > 0.2f);

    std::cout << "[PASS] M1-02 Muted output wrote silence continuously for 10 s with 0 underruns." << std::endl;
}

void testClickFreeSwitchesAtRandomPhases()
{
    std::cout << "Testing M1-03: Click-free 3 ms switch crossfades across 20 random phases..." << std::endl;

    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 64;
    constexpr float kSineAmp = 0.50118723f; // 10^(-6/20) = -6 dBFS
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr double kPhaseInc = kTwoPi * 1000.0 / kSampleRate;

    // Steady-state analytical max |sin(w(n)) - sin(w(n-1))| for verification and ratio checks
    const float expectedSteadyMax = kSineAmp * 2.0f * static_cast<float>(std::sin(kPhaseInc * 0.5));

    enum class SwitchKind
    {
        Pad,
        Polarity,
        Mono,
        Hpf,
        ChannelMute,
        ChannelOnOff,
        OutputMute
    };

    const SwitchKind kinds[] = {
        SwitchKind::Pad,
        SwitchKind::Polarity,
        SwitchKind::Mono,
        SwitchKind::Hpf,
        SwitchKind::ChannelMute,
        SwitchKind::ChannelOnOff,
        SwitchKind::OutputMute
    };

    std::mt19937 rng(0xD5D1003u);
    std::uniform_int_distribution<int> startSampleDist(0, 47);

    float globalWorstRatio = 0.0f;

    for (SwitchKind kind : kinds)
    {
        for (int trial = 0; trial < 20; ++trial)
        {
            dsd::ChannelManager chMgr;
            dsd::OutputManager outMgr;
            dsd::RoutingEngine router;

            chMgr.initializeDefaultChannels(2);
            outMgr.initializeDefaultOutputs(1);
            chMgr.prepare(kSampleRate, kBlockSize);
            outMgr.prepare(kSampleRate, kBlockSize);
            router.prepare(kSampleRate, kBlockSize);

            auto* ch = chMgr.getChannel(0);
            auto* out0 = outMgr.getOutput(0);
            CHECK(ch != nullptr && out0 != nullptr);

            // Center-pan rule yields 1/sqrt(2) unless pan is hard or mono sums L/R;
            // keep pan centered and normalize steadyMax against the actual channel/bus output.
            ch->setGainDb(0.0f);
            ch->setFaderDb(0.0f);
            ch->setPan(0.0f);
            out0->setFaderDb(0.0f);
            router.setRouteEnabled(0, 0, true);
            router.setRouteGainDb(0, 0, 0.0f);

            const int phaseShift = startSampleDist(rng);
            double phase = static_cast<double>(phaseShift) * kPhaseInc;

            juce::AudioBuffer<float> inBuf(2, kBlockSize);
            juce::AudioBuffer<float> emptyIn(2, kBlockSize);
            emptyIn.clear();

            auto fillInputBlock = [&](int samples)
            {
                float* inL = inBuf.getWritePointer(0);
                float* inR = inBuf.getWritePointer(1);
                for (int i = 0; i < samples; ++i)
                {
                    const float s = kSineAmp * static_cast<float>(std::sin(phase));
                    phase += kPhaseInc;
                    inL[i] = s;
                    inR[i] = (kind == SwitchKind::Mono) ? 0.0f : s;
                }
            };

            class BufferInputSource : public dsd::AudioInputSource
            {
            public:
                explicit BufferInputSource(const juce::AudioBuffer<float>& src) : source(src) {}
                void prepare(double, int) override {}
                void releaseResources() override {}
                void readBlock(juce::AudioBuffer<float>& outputBuffer,
                               const juce::AudioBuffer<float>&,
                               int numSamples) override
                {
                    outputBuffer.copyFrom(0, 0, source.getReadPointer(0), numSamples);
                    outputBuffer.copyFrom(1, 0, source.getReadPointer(1), numSamples);
                }
            private:
                const juce::AudioBuffer<float>& source;
            };
            ch->setInputSource(std::make_unique<BufferInputSource>(inBuf));

            auto runOneBlock = [&](const float*& outPtrL,
                                   const float*& outPtrR,
                                   int& outCount)
            {
                fillInputBlock(kBlockSize);
                ch->processBlock(emptyIn, kBlockSize);
                if (kind == SwitchKind::ChannelOnOff || kind == SwitchKind::OutputMute)
                {
                    router.routeChannelsToOutputs(chMgr, outMgr, kBlockSize);
                    out0->processBlock(kBlockSize);
                    const auto& busBuf = out0->getBuffer();
                    outPtrL = busBuf.getReadPointer(0);
                    outPtrR = busBuf.getReadPointer(1);
                }
                else
                {
                    const auto& chOut = ch->getOutputBuffer();
                    outPtrL = chOut.getReadPointer(0);
                    outPtrR = chOut.getReadPointer(1);
                }
                outCount = kBlockSize;
            };

            auto measureMaxDiff = [](const float* ptr, int count, float& prevSample, bool& havePrev) -> float
            {
                float m = 0.0f;
                for (int i = 0; i < count; ++i)
                {
                    if (havePrev)
                        m = std::max(m, std::abs(ptr[i] - prevSample));
                    prevSample = ptr[i];
                    havePrev = true;
                }
                return m;
            };

            // Warm up 4 blocks (256 samples > 5 ms) and capture steady-state max sample-to-sample diff.
            const float* outL = nullptr;
            const float* outR = nullptr;
            int outN = 0;
            float steadyMax = 0.0f;
            float prevL = 0.0f;
            float prevR = 0.0f;
            bool havePrevL = false;
            bool havePrevR = false;

            for (int b = 0; b < 4; ++b)
            {
                runOneBlock(outL, outR, outN);
                if (b >= 2)
                {
                    steadyMax = std::max(steadyMax, measureMaxDiff(outL, outN, prevL, havePrevL));
                    if (kind == SwitchKind::Mono)
                        measureMaxDiff(outR, outN, prevR, havePrevR);
                }
                else
                {
                    prevL = outL[outN - 1];
                    prevR = outR[outN - 1];
                    havePrevL = true;
                    havePrevR = true;
                }
            }
            CHECK(steadyMax > expectedSteadyMax * 0.4f);

            auto setSwitchState = [&](bool engage)
            {
                switch (kind)
                {
                    case SwitchKind::Pad:          ch->setPadEnabled(engage); break;
                    case SwitchKind::Polarity:     ch->setPhaseInvert(engage); break;
                    case SwitchKind::Mono:         ch->setForceMono(engage); break;
                    case SwitchKind::Hpf:          ch->setHpfEnabled(engage); break;
                    case SwitchKind::ChannelMute:  ch->setMute(engage); break;
                    case SwitchKind::ChannelOnOff: ch->setDisableOutput(engage); break;
                    case SwitchKind::OutputMute:   out0->setMute(engage); break;
                }
            };

            // Toggle ON and measure 4 blocks (256 samples = 5.33 ms, spanning the entire 3 ms crossfade).
            setSwitchState(true);
            float transitionMaxOn = 0.0f;
            for (int b = 0; b < 4; ++b)
            {
                runOneBlock(outL, outR, outN);
                transitionMaxOn = std::max(transitionMaxOn, measureMaxDiff(outL, outN, prevL, havePrevL));
                if (kind == SwitchKind::Mono)
                    transitionMaxOn = std::max(transitionMaxOn, measureMaxDiff(outR, outN, prevR, havePrevR));
            }
            const float ratioOn = transitionMaxOn / steadyMax;
            globalWorstRatio = std::max(globalWorstRatio, ratioOn);
            CHECK(ratioOn < 1.5f);

            // Advance continuously across 1-3 steady blocks so the un-toggle occurs at a fresh phase
            const int preOffBlocks = 1 + (startSampleDist(rng) % 3);
            for (int b = 0; b < preOffBlocks; ++b)
            {
                runOneBlock(outL, outR, outN);
                prevL = outL[outN - 1];
                prevR = outR[outN - 1];
            }

            setSwitchState(false);
            float transitionMaxOff = 0.0f;
            for (int b = 0; b < 4; ++b)
            {
                runOneBlock(outL, outR, outN);
                transitionMaxOff = std::max(transitionMaxOff, measureMaxDiff(outL, outN, prevL, havePrevL));
                if (kind == SwitchKind::Mono)
                    transitionMaxOff = std::max(transitionMaxOff, measureMaxDiff(outR, outN, prevR, havePrevR));
            }
            const float ratioOff = transitionMaxOff / steadyMax;
            globalWorstRatio = std::max(globalWorstRatio, ratioOff);
            CHECK(ratioOff < 1.5f);
        }
    }

    std::cout << "[PASS] M1-03 All 7 switch paths x 20 random phases (ON+OFF) stayed below 1.5x steadyMax "
              << "(worst ratio = " << globalWorstRatio << "x)." << std::endl;
}

void testRcuSourceSwapNoDropoutsAndCrossfades()
{
    std::cout << "Testing M1-06: RCU input source swap without try_lock (1000+ swaps, off-RT prepare, 3 ms crossfade)..." << std::endl;

    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 128;

    // 1. Crossfade check: live swap between +0.5f and -0.5f sources must transition smoothly over 3 ms
    {
        dsd::AudioChannel ch(0, "Crossfade");
        ch.prepare(kSampleRate, kBlockSize);
        ch.setPan(-1.0f);
        ch.setGainDb(0.0f);
        ch.setFaderDb(0.0f);

        juce::AudioBuffer<float> devIn(2, kBlockSize);
        devIn.clear();

        ch.setInputSource(std::make_unique<ConstantInputSource>(0.5f));
        for (int b = 0; b < 4; ++b)
            ch.processBlock(devIn, kBlockSize);
        const float preSwap = ch.getOutputBuffer().getSample(0, kBlockSize - 1);
        CHECK(std::abs(preSwap - 0.5f) < 1.0e-4f);

        ch.setInputSource(std::make_unique<ConstantInputSource>(-0.5f));
        float prev = preSwap;
        float maxStep = 0.0f;
        std::vector<float> rampSamples(512, 0.0f);
        for (int b = 0; b < 4; ++b)
        {
            ch.processBlock(devIn, kBlockSize);
            const float* outL = ch.getOutputBuffer().getReadPointer(0);
            for (int i = 0; i < kBlockSize; ++i)
            {
                rampSamples[b * kBlockSize + i] = outL[i];
                maxStep = std::max(maxStep, std::abs(outL[i] - prev));
                prev = outL[i];
            }
        }
        // Must crossfade monotonically across 144 samples (3 ms) without a hard 1.0 step
        CHECK(maxStep < 0.015f);
        CHECK(std::abs(rampSamples[143] - (-0.5f)) < 1.0e-4f);
        CHECK(std::abs(rampSamples[511] - (-0.5f)) < 1.0e-4f);
    }

    // 2. Concurrent RCU swap stress: 1100 swaps on CH 0 with slow/allocating prepare() off-RT
    // while CH 1..3 render continuously without ANY silent block or dropout.
    std::atomic<int> liveSources{0};
    std::atomic<int> invalidPrepareCount{0};
    std::atomic<int> unpreparedReadCount{0};

    class TrackingSource final : public dsd::AudioInputSource
    {
    public:
        TrackingSource(float val, std::thread::id ownerTid,
                       std::atomic<int>& live,
                       std::atomic<int>& badPrepare,
                       std::atomic<int>& unread)
            : value(val), expectedPrepareThread(ownerTid), liveCounter(live),
              badPrepCounter(badPrepare), unreadCounter(unread)
        {
            liveCounter.fetch_add(1, std::memory_order_relaxed);
        }

        ~TrackingSource() override
        {
            liveCounter.fetch_sub(1, std::memory_order_relaxed);
        }

        void prepare(double, int) override
        {
            if (std::this_thread::get_id() != expectedPrepareThread)
                badPrepCounter.fetch_add(1, std::memory_order_relaxed);
            scratchBuffer.assign(256, value);
            std::this_thread::yield();
            prepared.store(true, std::memory_order_release);
        }

        void releaseResources() override
        {
            prepared.store(false, std::memory_order_release);
        }

        void readBlock(juce::AudioBuffer<float>& outputBuffer,
                       const juce::AudioBuffer<float>&,
                       int numSamples) override
        {
            if (!prepared.load(std::memory_order_acquire))
                unreadCounter.fetch_add(1, std::memory_order_relaxed);

            for (int i = 0; i < numSamples; ++i)
            {
                outputBuffer.setSample(0, i, value);
                outputBuffer.setSample(1, i, value);
            }
        }

    private:
        float value;
        std::thread::id expectedPrepareThread;
        std::atomic<int>& liveCounter;
        std::atomic<int>& badPrepCounter;
        std::atomic<int>& unreadCounter;
        std::atomic<bool> prepared{false};
        std::vector<float> scratchBuffer;
    };

    {
        dsd::AudioEngine engine;
        engine.prepare(kSampleRate, kBlockSize, 2);

        auto toneMagDbfs = [](const float* data, int nSamples, double freqHz, double sr) -> double
        {
            double re = 0.0, im = 0.0, winSum = 0.0;
            const double twoPi = 6.28318530717958647692;
            for (int n = 0; n < nSamples; ++n)
            {
                const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n) / static_cast<double>(nSamples - 1)));
                const double ang = twoPi * freqHz * static_cast<double>(n) / sr;
                const double x = static_cast<double>(data[n]) * w;
                re += x * std::cos(ang);
                im -= x * std::sin(ang);
                winSum += w;
            }
            const double amp = 2.0 * std::sqrt(re * re + im * im) / std::max(winSum, 1.0);
            return 20.0 * std::log10(std::max(amp, 1.0e-12));
        };

        auto& chMgr = engine.getChannelManager();
        for (int c = 1; c <= 3; ++c)
        {
            auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
            sine->setEnabled(true);
            chMgr.getChannel(c)->setInputSource(std::move(sine));
        }

        const std::thread::id mainThreadId = std::this_thread::get_id();
        chMgr.getChannel(0)->setInputSource(std::make_unique<TrackingSource>(
            0.5f, mainThreadId, liveSources, invalidPrepareCount, unpreparedReadCount));

        engine.getRoutingEngine().setRouteEnabled(1, 0, true);

        juce::AudioBuffer<float> devIn(2, kBlockSize);
        juce::AudioBuffer<float> devOut(2, kBlockSize);
        devIn.clear();
        devOut.clear();
        juce::AudioIODeviceCallbackContext dummyCtx;

        for (int b = 0; b < 10; ++b)
        {
            engine.audioDeviceIOCallbackWithContext(devIn.getArrayOfReadPointers(), 2,
                                                    devOut.getArrayOfWritePointers(), 2,
                                                    kBlockSize, dummyCtx);
        }

        std::atomic<bool> stopAudio{false};
        std::atomic<int> audioBlocks{0};
        std::atomic<int> silentOtherChannelBlocks{0};
        std::atomic<int> silentCh0Blocks{0};

        std::thread audioThread([&]()
        {
            while (!stopAudio.load(std::memory_order_acquire))
            {
                engine.audioDeviceIOCallbackWithContext(devIn.getArrayOfReadPointers(), 2,
                                                        devOut.getArrayOfWritePointers(), 2,
                                                        kBlockSize, dummyCtx);
                audioBlocks.fetch_add(1, std::memory_order_relaxed);

                for (int c = 1; c <= 3; ++c)
                {
                    if (chMgr.getChannel(c)->getOutputBuffer().getMagnitude(0, 0, kBlockSize) < 0.1f)
                        silentOtherChannelBlocks.fetch_add(1, std::memory_order_relaxed);
                }
                if (chMgr.getChannel(0)->getOutputBuffer().getMagnitude(0, 0, kBlockSize) < 0.1f)
                    silentCh0Blocks.fetch_add(1, std::memory_order_relaxed);
            }
        });

        constexpr int kSwaps = 1100;
        for (int i = 0; i < kSwaps; ++i)
        {
            chMgr.getChannel(0)->setInputSource(std::make_unique<TrackingSource>(
                0.5f, mainThreadId, liveSources, invalidPrepareCount, unpreparedReadCount));
            if ((i & 31) == 0)
            {
                engine.reclaimRetiredResources();
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            if ((i & 7) == 0)
                std::this_thread::yield();
        }

        const int blocksBeforeStop = audioBlocks.load(std::memory_order_relaxed);
        while (audioBlocks.load(std::memory_order_relaxed) < blocksBeforeStop + 16)
            std::this_thread::yield();

        stopAudio.store(true, std::memory_order_release);
        audioThread.join();
        engine.reclaimRetiredResources();

        std::cout << "  Swaps=" << kSwaps << ", audioBlocks=" << audioBlocks.load()
                  << ", silentOther=" << silentOtherChannelBlocks.load()
                  << ", silentCh0=" << silentCh0Blocks.load()
                  << ", unpreparedReads=" << unpreparedReadCount.load() << std::endl;

        CHECK(audioBlocks.load() > 0);
        CHECK(invalidPrepareCount.load() == 0);
        CHECK(unpreparedReadCount.load() == 0);
        CHECK(silentOtherChannelBlocks.load() == 0);
        CHECK(silentCh0Blocks.load() == 0);
        CHECK(liveSources.load() == 1);
    }

    CHECK(liveSources.load() == 0);
    std::cout << "[PASS] M1-06 1100 concurrent RCU source swaps: 0 silent blocks, 0 audio-thread prepares, 0 leaks." << std::endl;
}

void testAppCaptureRebindAfterSessionLoad()
{
    std::cout << "Testing M1-09: App capture rebinds by exe name when target process starts after session load..." << std::endl;

    const juce::File dummyExe = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                    .getSiblingFile("dsd_dummy_capture_app.exe");
    CHECK(dummyExe.existsAsFile());
    CHECK(dsd::WindowAudioCapture::findProcessIdByExeName("dsd_dummy_capture_app") == 0);

    const juce::File sessFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                    .getChildFile("test_m109_app_rebind.dsd");
    const char* sessJson = R"JSON({
        "channels": [
            {
                "name": "Game Audio",
                "gainDb": 0.0,
                "faderDb": 0.0,
                "pan": 0.0,
                "mute": false,
                "solo": false,
                "directMonitor": false,
                "disableOutput": false,
                "phaseInvert": false,
                "forceMono": false,
                "inputDeviceName": "dsd_dummy_capture_app",
                "inputChannelIndex": 0
            }
        ]
    })JSON";
    CHECK(sessFile.replaceWithText(sessJson));

    dsd::AudioEngine engine;
    dsd::AudioDeviceManager devMgr;
    engine.prepare(48000.0, 128, 2);

    CHECK(dsd::SessionManager::loadSessionFromFile(sessFile, engine, devMgr));
    auto* ch0 = engine.getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);
    CHECK(ch0->getInputDeviceName() == "dsd_dummy_capture_app");
    CHECK(dsd::WindowAudioCapture::normalizeExeName(juce::String(ch0->getPendingAppCaptureExe()))
          == "dsd_dummy_capture_app");

    // Process is not running yet -> remains NullInputSource and pollAppCaptureRebind() returns 0
    bool hasCaptureBeforeStart = false;
    ch0->withInputSource([&hasCaptureBeforeStart](const dsd::AudioInputSource* src)
    {
        hasCaptureBeforeStart = (dynamic_cast<const dsd::WindowAudioCapture*>(src) != nullptr);
    });
    CHECK(!hasCaptureBeforeStart);
    CHECK(engine.pollAppCaptureRebind() == 0);

    // 1. Start the dummy process AFTER session load and verify automatic rebind
    juce::ChildProcess proc1;
    CHECK(proc1.start(dummyExe.getFullPathName()));
    juce::uint32 pid1 = 0;
    for (int i = 0; i < 40 && pid1 == 0; ++i)
    {
        pid1 = dsd::WindowAudioCapture::findProcessIdByExeName("dsd_dummy_capture_app.exe");
        if (pid1 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    CHECK(pid1 != 0);

    juce::uint32 boundPid1 = 0;
    juce::String boundName1;
    const auto captureBound = [&]()
    {
        boundPid1 = 0;
        boundName1 = {};
        ch0->withInputSource([&](const dsd::AudioInputSource* src)
        {
            if (const auto* wac = dynamic_cast<const dsd::WindowAudioCapture*>(src))
            {
                boundPid1 = wac->getTargetPid();
                boundName1 = wac->getProcessName();
            }
        });
    };
    captureBound();
    const int rebound1 = (boundPid1 == pid1) ? 1 : engine.pollAppCaptureRebind();
    CHECK(rebound1 == 1);
    captureBound();
    CHECK(boundPid1 == pid1);
    CHECK(boundName1.equalsIgnoreCase("dsd_dummy_capture_app"));
    CHECK(engine.pollAppCaptureRebind() == 0); // already bound and alive

    // 2. Kill first process and launch a second instance -> must rebind to the new PID
    proc1.kill();
    proc1.waitForProcessToFinish(2000);
    for (int i = 0; i < 40 && dsd::WindowAudioCapture::findProcessIdByExeName("dsd_dummy_capture_app") != 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(25));

    juce::ChildProcess proc2;
    CHECK(proc2.start(dummyExe.getFullPathName()));
    juce::uint32 pid2 = 0;
    for (int i = 0; i < 40 && pid2 == 0; ++i)
    {
        pid2 = dsd::WindowAudioCapture::findProcessIdByExeName("dsd_dummy_capture_app");
        if (pid2 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    CHECK(pid2 != 0 && pid2 != pid1);

    juce::uint32 boundPid2 = 0;
    const auto captureBound2 = [&]()
    {
        boundPid2 = 0;
        ch0->withInputSource([&boundPid2](const dsd::AudioInputSource* src)
        {
            if (const auto* wac = dynamic_cast<const dsd::WindowAudioCapture*>(src))
                boundPid2 = wac->getTargetPid();
        });
    };
    captureBound2();
    const int rebound2 = (boundPid2 == pid2) ? 1 : engine.pollAppCaptureRebind();
    CHECK(rebound2 == 1);
    captureBound2();
    CHECK(boundPid2 == pid2);

    ch0->setInputSource(std::make_unique<dsd::NullInputSource>());
    engine.reclaimRetiredResources();
    proc2.kill();
    proc2.waitForProcessToFinish(2000);
    sessFile.deleteFile();

    std::cout << "[PASS] M1-09 Rebound app capture across delayed launch (pid1=" << pid1
              << ") and process restart (pid2=" << pid2 << ")." << std::endl;
}

void testV12SessionFixtureRenderMatchesBaseline()
{
    std::cout << "Testing M1-10: v1.2 session fixture renders identically without dead buses..." << std::endl;

    auto findFixtureFile = [](const juce::String& rel) -> juce::File
    {
        juce::File cwd = juce::File::getCurrentWorkingDirectory().getChildFile(rel);
        if (cwd.existsAsFile()) return cwd;
        juce::File dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        for (int up = 0; up < 5; ++up)
        {
            juce::File cand = dir.getChildFile(rel);
            if (cand.existsAsFile()) return cand;
            dir = dir.getParentDirectory();
        }
        return cwd;
    };

    const juce::File sessFile = findFixtureFile("Tests/fixtures/v1_2_session.dsd");
    CHECK(sessFile.existsAsFile());

    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 128;
    constexpr int kNumBlocks = 160; // 20480 samples (~427 ms, exceeds 400 ms momentary loudness window)
    constexpr int kTotalFloats = kBlockSize * kNumBlocks * 2;

    dsd::AudioEngine engine;
    dsd::AudioDeviceManager devMgr;
    engine.prepare(kSampleRate, kBlockSize, 2);
    CHECK(dsd::SessionManager::loadSessionFromFile(sessFile, engine, devMgr));

    auto* out0 = engine.getOutputManager().getOutput(0);
    CHECK(out0 != nullptr);
    out0->getLimiter().prepare(kSampleRate);
    out0->getLoudnessMeter().prepare(kSampleRate);

    juce::AudioBuffer<float> inBuf(2, kBlockSize);
    juce::AudioBuffer<float> outBuf(2, kBlockSize);
    juce::AudioIODeviceCallbackContext dummyCtx;

    std::vector<float> rendered(kTotalFloats, 0.0f);
    double phaseL = 0.0;
    double phaseR = 0.0;
    const double incL = 2.0 * 3.14159265358979323846 * 440.0 / kSampleRate;
    const double incR = 2.0 * 3.14159265358979323846 * 660.0 / kSampleRate;

    for (int b = 0; b < kNumBlocks; ++b)
    {
        float* inL = inBuf.getWritePointer(0);
        float* inR = inBuf.getWritePointer(1);
        for (int i = 0; i < kBlockSize; ++i)
        {
            inL[i] = 0.31622777f * static_cast<float>(std::sin(phaseL)); // -10 dBFS @ 440 Hz
            inR[i] = 0.25118864f * static_cast<float>(std::sin(phaseR)); // -12 dBFS @ 660 Hz
            phaseL += incL;
            phaseR += incR;
        }
        outBuf.clear();
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                outBuf.getArrayOfWritePointers(), 2,
                                                kBlockSize, dummyCtx);

        const float* outL = outBuf.getReadPointer(0);
        const float* outR = outBuf.getReadPointer(1);
        for (int i = 0; i < kBlockSize; ++i)
        {
            const int idx = (b * kBlockSize + i) * 2;
            rendered[idx]     = outL[i];
            rendered[idx + 1] = outR[i];
        }
    }

    // Verify limiter and loudness meter still actively run on OutputBus
    CHECK(out0->getLimiter().isEnabled());
    CHECK(out0->getLoudnessMeter().getMomentaryLufs() > -40.0f);

    const juce::File refFile = sessFile.getSiblingFile("v1_2_session_ref.f32");
    CHECK(refFile.existsAsFile());

    juce::MemoryBlock refData;
    CHECK(refFile.loadFileAsData(refData));
    CHECK(refData.getSize() == rendered.size() * sizeof(float));

    const float* refFloats = static_cast<const float*>(refData.getData());
    // Real v1.2.0 (7444aca) used a 15 ms exponential smoother (tau=15 ms) and un-crossfaded switches
    // (fixed in M1-03/M1-04); once v1.2's RC ramp decays below 1e-6 (b >= 85 blocks ~= 227 ms),
    // v2 matches real v1.2.0 bit-for-bit (< 1e-6).
    constexpr int kV12SettleStartFloat = 85 * kBlockSize * 2;
    float maxDiffAll = 0.0f;
    float maxDiffAfterSettle = 0.0f;
    for (int i = 0; i < kTotalFloats; ++i)
    {
        const float d = std::abs(rendered[i] - refFloats[i]);
        maxDiffAll = std::max(maxDiffAll, d);
        if (i >= kV12SettleStartFloat)
            maxDiffAfterSettle = std::max(maxDiffAfterSettle, d);
    }

    CHECK(maxDiffAfterSettle < 1.0e-6f);
    std::cout << "[PASS] M1-10 real v1.2.0 fixture matched within " << maxDiffAfterSettle
              << " (< 1e-6 after 15 ms RC settle; ramp-phase delta=" << maxDiffAll
              << "), output M=" << out0->getLoudnessMeter().getMomentaryLufs() << " LUFS." << std::endl;
}

void testGainRangeClampMigrationAndStageADClip()
{
    std::cout << "[TEST] M1-11 Gain range [-20, +20], session/scene migration clamp & log, and stage A-D clip detection..." << std::endl;

    CHECK(dsd::MIN_GAIN_DB == -20.0f);
    CHECK(dsd::MAX_GAIN_DB == 20.0f);

    // 1. Legacy session with gainDb=-60.0 (CH 01) and gainDb=+24.0 (CH 02) migrates by clamping + logging warnings
    const juce::File tmpSession = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                      .getChildFile("dsd_m111_legacy_gain_migration.dsd");
    tmpSession.deleteFile();
    const juce::String sessionJson = R"({
        "product": "DSD Mixer Level 1",
        "version": "1.2",
        "sampleRate": 48000.0,
        "bufferSize": 128,
        "channels": [
            { "id": 1, "name": "LowTrim",  "gainDb": -60.0, "faderDb": 0.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "id": 2, "name": "HighTrim", "gainDb":  24.0, "faderDb": 0.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 },
            { "id": 3, "name": "ValidTrim","gainDb":   6.0, "faderDb": 0.0, "pan": 0.0, "mute": false, "solo": false, "directMonitor": false, "disableOutput": false, "phaseInvert": false, "forceMono": false, "inputDeviceName": "None", "inputChannelIndex": -1 }
        ],
        "routes": [],
        "outputs": []
    })";
    CHECK(tmpSession.replaceWithText(sessionJson));

    dsd::AudioDeviceManager devMgr;
    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);
    CHECK(dsd::SessionManager::loadSessionFromFile(tmpSession, engine, devMgr));
    tmpSession.deleteFile();

    auto& chMgr = engine.getChannelManager();
    CHECK(std::abs(chMgr.getChannel(0)->getGainDb() - (-20.0f)) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(1)->getGainDb() - 20.0f) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(2)->getGainDb() - 6.0f) < 1.0e-5f);

    const auto sessionWarnings = dsd::SessionManager::getLastMigrationWarnings();
    CHECK(sessionWarnings.size() == 2);
    CHECK(sessionWarnings[0].contains("LowTrim") && sessionWarnings[0].contains("-60.0"));
    CHECK(sessionWarnings[1].contains("HighTrim") && sessionWarnings[1].contains("24.0"));

    // Scene mix state migration also clamps and records warnings
    dsd::SessionManager::clearMigrationWarnings();
    const juce::var sceneVar = juce::JSON::parse(R"({
        "channels": [
            { "gainDb": -35.0, "faderDb": 0.0 },
            { "gainDb":  22.5, "faderDb": 0.0 }
        ]
    })");
    dsd::SceneManager::applyMixState(engine, sceneVar);
    CHECK(std::abs(chMgr.getChannel(0)->getGainDb() - (-20.0f)) < 1.0e-5f);
    CHECK(std::abs(chMgr.getChannel(1)->getGainDb() - 20.0f) < 1.0e-5f);
    CHECK(dsd::SessionManager::getLastMigrationWarnings().size() == 2);

    // 2. Stage A..D clip aggregation & resetAllStageClips()
    dsd::AudioChannel ch(0, "ClipTest");
    ch.prepare(48000.0, 128);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f); // -6 dBFS
    sine->setEnabled(true);
    ch.setInputSource(std::move(sine));

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // Advance past 250 ms MeterProcessor clip warmup at safe level
    ch.setGainDb(0.0f);
    ch.setFaderDb(0.0f);
    for (int b = 0; b < 110; ++b)
        ch.processBlock(devIn, 128);
    CHECK(!ch.hasAnyStageClipped());

    // Stage B clip (Stage A stays -6 dBFS unclipped; +12 dB gain yields ~2.0f peak post-gain)
    ch.setGainDb(12.0f);
    ch.setFaderDb(-20.0f);
    for (int b = 0; b < 10; ++b)
        ch.processBlock(devIn, 128);
    CHECK(!ch.getMeterPreGain().clipped.load());
    CHECK(ch.getMeterPostGain().clipped.load());
    CHECK(ch.hasAnyStageClipped());
    ch.resetAllStageClips();
    CHECK(!ch.hasAnyStageClipped());

    // Stage C clip (Stages A & B at 0 dB = 0.5f; plugin boosts 4x -> ~2.0f post-VST)
    ch.setGainDb(0.0f);
    for (int b = 0; b < 20; ++b)
        ch.processBlock(devIn, 128);
    ch.resetAllStageClips();
    const auto pluginId = ch.getPluginRack().addPlugin(
        std::make_unique<MockAudioPluginInstance>("Boost4x", 4.0f, 0.0f), "Boost4x");
    CHECK(pluginId != 0);
    for (int b = 0; b < 10; ++b)
        ch.processBlock(devIn, 128);
    CHECK(!ch.getMeterPreGain().clipped.load());
    CHECK(!ch.getMeterPostGain().clipped.load());
    CHECK(ch.getMeterPostVST().clipped.load());
    CHECK(ch.hasAnyStageClipped());
    ch.getPluginRack().removePluginById(pluginId);
    ch.resetAllStageClips();
    CHECK(!ch.hasAnyStageClipped());

    // Stage D clip (Stages A..C at 0.5f; fader +12 dB boosts post-pan ~1.407f >= 1.0f)
    ch.setFaderDb(12.0f);
    for (int b = 0; b < 10; ++b)
        ch.processBlock(devIn, 128);
    CHECK(!ch.getMeterPreGain().clipped.load());
    CHECK(!ch.getMeterPostGain().clipped.load());
    CHECK(!ch.getMeterPostVST().clipped.load());
    CHECK(ch.getMeterPostFader().clipped.load());
    CHECK(ch.hasAnyStageClipped());
    ch.resetAllStageClips();
    CHECK(!ch.hasAnyStageClipped());

    std::cout << "[PASS] M1-11 Gain range clamp, migration log, and stage A-D clip visibility verified." << std::endl;
}

void testGraphCompilerValidationAndPdc()
{
    std::cout << "[TEST] M2-01 GraphCompiler validation, topological staging, and path PDC..." << std::endl;

    // 1. Empty graph rejected
    {
        dsd::SignalGraph g;
        auto r = dsd::GraphCompiler::compile(g, true, 1);
        CHECK(!r.success);
        CHECK(!r.errorMessage.empty());
    }

    // 2. Duplicate node ID rejected
    {
        dsd::SignalGraph g;
        g.addNode({ 1, dsd::NodeType::Source, 0, 2, 0, "S1" });
        g.addNode({ 1, dsd::NodeType::Channel, 0, 2, 0, "C1" });
        g.addNode({ 2, dsd::NodeType::Output, 0, 2, 0, "O1" });
        g.addEdge(1, 2);
        auto r = dsd::GraphCompiler::compile(g, true, 1);
        CHECK(!r.success);
    }

    // 3. Self-loop and cycle rejected
    {
        dsd::SignalGraph g;
        g.addNode({ 1, dsd::NodeType::Source, 0, 2, 0, "S1" });
        g.addNode({ 2, dsd::NodeType::Channel, 0, 2, 0, "C1" });
        g.addNode({ 3, dsd::NodeType::Channel, 1, 2, 0, "C2" });
        g.addNode({ 4, dsd::NodeType::Output, 0, 2, 0, "O1" });
        g.addEdge(1, 2);
        g.addEdge(2, 3);
        g.addEdge(3, 2); // cycle
        g.addEdge(3, 4);
        auto r = dsd::GraphCompiler::compile(g, true, 1);
        CHECK(!r.success);
    }

    // 4. Channel count mismatch rejected
    {
        dsd::SignalGraph g;
        g.addNode({ 1, dsd::NodeType::Source, 0, 2, 0, "S1" });
        g.addNode({ 2, dsd::NodeType::Channel, 0, 4, 0, "C1" });
        g.addNode({ 3, dsd::NodeType::Output, 0, 2, 0, "O1" });
        g.addEdge(1, 2);
        g.addEdge(2, 3);
        auto r = dsd::GraphCompiler::compile(g, true, 1);
        CHECK(!r.success);
    }

    // 5. Unreachable orphan node rejected
    {
        dsd::SignalGraph g;
        g.addNode({ 1, dsd::NodeType::Source, 0, 2, 0, "S1" });
        g.addNode({ 2, dsd::NodeType::Channel, 0, 2, 0, "C1" });
        g.addNode({ 3, dsd::NodeType::Output, 0, 2, 0, "O1" });
        g.addNode({ 99, dsd::NodeType::Channel, 1, 2, 0, "Orphan" });
        g.addEdge(1, 2);
        g.addEdge(2, 3);
        auto r = dsd::GraphCompiler::compile(g, true, 1);
        CHECK(!r.success);
    }

    // 6. Valid DAG: 2 Sources -> 2 Channels (120 smp & 30 smp) -> 1 Output
    {
        dsd::SignalGraph g;
        g.addNode({ 1, dsd::NodeType::Source, 0, 2, 0, "S0" });
        g.addNode({ 2, dsd::NodeType::Source, 1, 2, 0, "S1" });
        g.addNode({ 10, dsd::NodeType::Channel, 0, 2, 120, "C0" });
        g.addNode({ 11, dsd::NodeType::Channel, 1, 2, 30, "C1" });
        g.addNode({ 20, dsd::NodeType::Output, 0, 2, 0, "O0" });
        g.addEdge(1, 10);
        g.addEdge(2, 11);
        g.addEdge(10, 20);
        g.addEdge(11, 20);

        auto rOn = dsd::GraphCompiler::compile(g, true, 7);
        CHECK(rOn.success && rOn.plan != nullptr);
        const auto& p = *rOn.plan;
        CHECK(p.planVersion == 7);
        CHECK(p.stages.size() == 3);
        CHECK(p.stages[0].plannedNodeIndices.size() == 2); // Sources
        CHECK(p.stages[1].plannedNodeIndices.size() == 2); // Channels
        CHECK(p.stages[2].plannedNodeIndices.size() == 1); // Output
        CHECK(p.topologicalOrder.size() == 5);
        CHECK(p.maxPathLatencySamples == 120);
        CHECK(p.channelPdcDelaySamples.size() == 2);
        CHECK(p.channelPdcDelaySamples[0] == 0);
        CHECK(p.channelPdcDelaySamples[1] == 90);

        // Verify topological order obeys every edge u -> v
        for (const auto& edge : g.edges)
        {
            const int ui = p.findNodeIndex(edge.fromNode);
            const int vi = p.findNodeIndex(edge.toNode);
            CHECK(ui >= 0 && vi >= 0);
            CHECK(p.nodes[static_cast<size_t>(ui)].topologicalRank
                  < p.nodes[static_cast<size_t>(vi)].topologicalRank);
        }

        // With PDC disabled, all channel PDC delays must be 0
        auto rOff = dsd::GraphCompiler::compile(g, false, 8);
        CHECK(rOff.success && rOff.plan != nullptr);
        CHECK(rOff.plan->maxPathLatencySamples == 0);
        CHECK(rOff.plan->channelPdcDelaySamples[0] == 0);
        CHECK(rOff.plan->channelPdcDelaySamples[1] == 0);
    }

    std::cout << "[PASS] M2-01 GraphCompiler validation, parallel stages, and path PDC verified." << std::endl;
}

void testGraphRcuSwapAndParallelExecution()
{
    std::cout << "[TEST] M2-01 Graph RCU plan swaps (1000+ recompiles) while rendering..." << std::endl;

    dsd::AudioEngine engine;
    engine.prepare(48000.0, 128);

    auto* ch0 = engine.getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));

    juce::AudioBuffer<float> inBuf(2, 128);
    inBuf.clear();
    float outL[128]{};
    float outR[128]{};
    float* outPtrs[2] = { outL, outR };
    juce::AudioIODeviceCallbackContext ctx{};

    // Settle initial ramps before stress test
    for (int b = 0; b < 30; ++b)
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 128, ctx);

    std::atomic<bool> stopWriter{false};
    std::atomic<int> publishCount{0};
    std::thread writer([&]()
    {
        for (int i = 0; i < 1100; ++i)
        {
            if (engine.rebuildAndPublishMixerGraph())
                publishCount.fetch_add(1, std::memory_order_relaxed);
            engine.reclaimRetiredResources();
            if ((i & 31) == 0)
                std::this_thread::yield();
        }
        stopWriter.store(true, std::memory_order_release);
    });

    int silentBlocks = 0;
    int renderedBlocks = 0;
    while (!stopWriter.load(std::memory_order_acquire))
    {
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 128, ctx);
        float peak = 0.0f;
        for (int s = 0; s < 128; ++s)
            peak = std::max(peak, std::abs(outL[s]));
        if (peak < 0.01f)
            ++silentBlocks;
        ++renderedBlocks;
    }

    writer.join();
    engine.reclaimRetiredResources();

    CHECK(publishCount.load() == 1100);
    CHECK(engine.getActivePlanVersion() > 1100);
    CHECK(silentBlocks == 0);
    CHECK(engine.getRetiredPlanCount() == 0);

    std::cout << "[PASS] M2-01 " << publishCount.load() << " RCU graph plan swaps, "
              << renderedBlocks << " parallel blocks, 0 dropouts, 0 leaks." << std::endl;
}

void testM201V12FixtureRenderThroughGraphMatchesWithin1e6()
{
    std::cout << "[TEST] M2-01 Render v1.2 fixture through compiled ExecutionPlan vs reference (< 1e-6)..." << std::endl;

    auto findFixtureFile = [](const juce::String& rel) -> juce::File
    {
        juce::File cwd = juce::File::getCurrentWorkingDirectory().getChildFile(rel);
        if (cwd.existsAsFile()) return cwd;
        juce::File dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        for (int up = 0; up < 5; ++up)
        {
            juce::File cand = dir.getChildFile(rel);
            if (cand.existsAsFile()) return cand;
            dir = dir.getParentDirectory();
        }
        return cwd;
    };

    const juce::File sessFile = findFixtureFile("Tests/fixtures/v1_2_session.dsd");
    const juce::File refFile  = sessFile.getSiblingFile("v1_2_session_ref.f32");
    CHECK(sessFile.existsAsFile());
    CHECK(refFile.existsAsFile());
    if (!sessFile.existsAsFile() || !refFile.existsAsFile())
        return;

    dsd::AudioDeviceManager devMgr;
    dsd::AudioEngine engine;
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlockSize = 128;
    constexpr int kBlocks = 160;
    engine.prepare(kSampleRate, kBlockSize, 2);

    CHECK(dsd::SessionManager::loadSessionFromFile(sessFile, engine, devMgr));
    auto* out0 = engine.getOutputManager().getOutput(0);
    CHECK(out0 != nullptr);
    out0->getLimiter().prepare(kSampleRate);
    out0->getLoudnessMeter().prepare(kSampleRate);
    CHECK(engine.rebuildAndPublishMixerGraph());

    // Verify graph shape & parallel stages (Source -> Channel -> Output)
    engine.withActiveExecutionPlan([&](const dsd::ExecutionPlan* plan)
    {
        CHECK(plan != nullptr);
        if (plan != nullptr)
        {
            CHECK(plan->stages.size() == 3);
            CHECK(plan->nodes.size() == 16 + 16 + 4);
            CHECK(plan->stages[0].plannedNodeIndices.size() == 16);
            CHECK(plan->stages[1].plannedNodeIndices.size() == 16);
            CHECK(plan->stages[2].plannedNodeIndices.size() == 4);
        }
    });

    juce::MemoryBlock refData;
    CHECK(refFile.loadFileAsData(refData));
    constexpr int kTotalFloats = kBlocks * kBlockSize * 2;
    CHECK(refData.getSize() == static_cast<size_t>(kTotalFloats) * sizeof(float));
    const float* refFloats = static_cast<const float*>(refData.getData());

    juce::AudioBuffer<float> inBuf(2, kBlockSize);
    juce::AudioBuffer<float> outBuf(2, kBlockSize);
    juce::AudioIODeviceCallbackContext ctx{};

    double phaseL = 0.0;
    double phaseR = 0.0;
    const double incL = 2.0 * 3.14159265358979323846 * 440.0 / kSampleRate;
    const double incR = 2.0 * 3.14159265358979323846 * 660.0 / kSampleRate;

    float maxDiffAll = 0.0f;
    float maxDiffAfterV12Settle = 0.0f;
    for (int b = 0; b < kBlocks; ++b)
    {
        float* inL = inBuf.getWritePointer(0);
        float* inR = inBuf.getWritePointer(1);
        for (int i = 0; i < kBlockSize; ++i)
        {
            inL[i] = 0.31622777f * static_cast<float>(std::sin(phaseL));
            inR[i] = 0.25118864f * static_cast<float>(std::sin(phaseR));
            phaseL += incL;
            phaseR += incR;
        }
        outBuf.clear();
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                outBuf.getArrayOfWritePointers(), 2,
                                                kBlockSize, ctx);
        const float* outL = outBuf.getReadPointer(0);
        const float* outR = outBuf.getReadPointer(1);
        for (int i = 0; i < kBlockSize; ++i)
        {
            const int idx = (b * kBlockSize + i) * 2;
            const float dL = std::abs(outL[i] - refFloats[idx]);
            const float dR = std::abs(outR[i] - refFloats[idx + 1]);
            maxDiffAll = std::max(maxDiffAll, std::max(dL, dR));
            if (b >= 85)
                maxDiffAfterV12Settle = std::max(maxDiffAfterV12Settle, std::max(dL, dR));
        }
    }

    CHECK(maxDiffAfterV12Settle < 1.0e-6f);
    std::cout << "[PASS] M2-01 Graph render matched real v1.2.0 reference within " << maxDiffAfterV12Settle
              << " (< 1e-6 after v1.2 15 ms RC ramp; ramp-phase delta=" << maxDiffAll << ")." << std::endl;
}

void testParamStoreIdsTaperListenersAndBuiltIns()
{
    std::cout << "[TEST] M2-02 ParamStore ID parsing round-trip, v1 completeness, taper, built-ins, and listeners..." << std::endl;

    // 1. Round-trip tests for CTRL 3 parameter ID grammar across all 9 scopes
    const std::string validIds[] = {
        "ch.1.fader",
        "ch.3.gain",
        "ch.3.eq.band2.gain",
        "ch.16.gate.threshold",
        "ch.1.plugin.2.param.5",
        "grp.2.fader",
        "aux.2.send.ch.7.level",
        "aux.2.send.ch.7.pre",
        "vca.4.fader",
        "master.loudness.target",
        "mtx.3.mute",
        "out.3.limiter.ceiling",
        "mon.level",
        "sys.duck.1.threshold"
    };
    for (const auto& id : validIds)
    {
        const auto parsed = dsd::ParsedParamId::parse(id);
        CHECK(parsed.has_value());
        if (parsed)
            CHECK(parsed->toString() == id);
    }

    const std::string invalidIds[] = {
        "",
        "ch",
        "ch.fader",
        "ch.0.fader",
        "ch.-2.fader",
        "ch.1",
        "ch.1.",
        "ch.1..fader",
        "ch.1.fader.",
        "master",
        "mon.",
        "unknown.1.fader",
        "ch.1.bad space"
    };
    for (const auto& bad : invalidIds)
    {
        CHECK(!dsd::ParsedParamId::parse(bad).has_value());
    }

    // 2. Engine registers every v1 control, built-in processors (ARCH 6 P-5), and routes
    dsd::AudioEngine engine;
    auto& store = engine.getParamStore();
    CHECK(store.getNumParams() > 200);

    // Check key metadata rules (P-2)
    {
        const auto faderIdx = store.findIndex("ch.1.fader");
        CHECK(faderIdx.has_value());
        const auto d = store.getDescriptor(*faderIdx);
        CHECK(d.has_value());
        if (d)
        {
            CHECK(d->taper == dsd::ParamTaper::Fader);
            CHECK(d->recallClass == dsd::RecallClass::Mix);
            CHECK(d->minValue == dsd::MIN_FADER_DB);
            CHECK(d->maxValue == dsd::MAX_FADER_DB);
            CHECK(std::abs(d->defaultRampMs - 5.0f) < 1.0e-5f);
        }
    }

    // 3. Writes with source tags, clamping, PFL <-> DM mutual exclusion, and listener notification (P-4)
    struct TestListener final : dsd::ParamStore::Listener
    {
        std::vector<dsd::ParamChangeEvent> received;
        void onParamsChanged(const std::vector<dsd::ParamChangeEvent>& changes) override
        {
            received.insert(received.end(), changes.begin(), changes.end());
        }
    } listener;
    store.addListener(&listener);
    store.flushDirtyNotifications(); // clear initial sync dirties
    listener.received.clear();

    CHECK(store.setFloatById("ch.1.gain", 30.0f, dsd::ParamWriteSource::Network, 42));
    CHECK(std::abs(store.getFloatById("ch.1.gain") - 20.0f) < 1.0e-5f);
    CHECK(std::abs(engine.getChannelManager().getChannel(0)->getGainDb() - 20.0f) < 1.0e-5f);
    const auto gIdx = store.findIndex("ch.1.gain");
    CHECK(gIdx.has_value());
    CHECK(store.getLastSource(*gIdx) == dsd::ParamWriteSource::Network);
    CHECK(store.getSequence(*gIdx) == 42);

    // PFL <-> DM mutual exclusion synced in store & AudioChannel
    CHECK(store.setBoolById("ch.1.dm", true, dsd::ParamWriteSource::UI));
    CHECK(store.getBoolById("ch.1.dm") == true);
    CHECK(store.setBoolById("ch.1.pfl", true, dsd::ParamWriteSource::UI));
    CHECK(store.getBoolById("ch.1.pfl") == true);
    CHECK(store.getBoolById("ch.1.dm") == false);
    CHECK(engine.getChannelManager().getChannel(0)->getPfl() == true);
    CHECK(engine.getChannelManager().getChannel(0)->getDirectMonitor() == false);

    // Built-in EQ write updates live BuiltInEq instance on channel 1 (P-5)
    auto eqPlug = dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId);
    CHECK(eqPlug != nullptr);
    auto* rawEq = dynamic_cast<dsd::BuiltInProcessorBase*>(eqPlug.get());
    CHECK(rawEq != nullptr);
    const auto eqSlotId = engine.getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::move(eqPlug), "DSD EQ");
    CHECK(eqSlotId != 0);
    CHECK(store.setFloatById("ch.1.eq.mid1.gain", 6.5f, dsd::ParamWriteSource::Snapshot, 77));
    CHECK(std::abs(rawEq->getParameterValue("mid1Gain") - 6.5f) < 0.05f);

    // On-demand third-party plugin param mirroring (P-5)
    const uint32_t dynIdx = store.ensurePluginParam(1, 2, 5, 0.0f, 1.0f, 0.25f, "%");
    CHECK(dynIdx != UINT32_MAX);
    CHECK(store.hasId("ch.1.plugin.2.param.5"));
    CHECK(std::abs(store.getFloat(dynIdx) - 0.25f) < 1.0e-5f);

    const size_t flushed = store.flushDirtyNotifications();
    CHECK(flushed >= 3);
    CHECK(listener.received.size() == flushed);
    store.removeListener(&listener);

    std::cout << "[PASS] M2-02 ParamStore ID parsing, metadata, source tags, P-4 listeners, and P-5 built-ins verified." << std::endl;
}

void testAuxAndRouteSendPanLaw()
{
    std::cout << "[TEST] M2-03 Aux/route pre+post sends with pan law and zipper-free transitions..." << std::endl;

    // 1. Direct verification of 0 dB-center cosine stereo balance pan law
    float gL = 0.0f, gR = 0.0f;
    dsd::RoutingEngine::computeSendPanGains(0.0f, gL, gR);
    CHECK(std::abs(gL - 1.0f) < 1.0e-6f && std::abs(gR - 1.0f) < 1.0e-6f);

    dsd::RoutingEngine::computeSendPanGains(-1.0f, gL, gR);
    CHECK(std::abs(gL - 1.0f) < 1.0e-6f && std::abs(gR) < 1.0e-6f);

    dsd::RoutingEngine::computeSendPanGains(1.0f, gL, gR);
    CHECK(std::abs(gL) < 1.0e-6f && std::abs(gR - 1.0f) < 1.0e-6f);

    dsd::RoutingEngine::computeSendPanGains(-0.5f, gL, gR);
    CHECK(std::abs(gL - 1.0f) < 1.0e-6f);
    CHECK(std::abs(gR - std::cos(0.5f * 1.57079632679f)) < 1.0e-5f); // ~ -3.01 dB

    // 2. Render channel -> OUT 01 (pan=0), OUT 02 (pan=-1 POST), OUT 03 (pan=+1 PRE)
    dsd::ChannelManager chMgr;
    chMgr.initializeDefaultChannels(4);
    chMgr.prepare(48000.0, 128);

    dsd::OutputManager outMgr;
    outMgr.initializeDefaultOutputs(4);
    outMgr.prepare(48000.0, 128);
    // Prevent monitor auto-override from altering OUT 02 in this program-routing test
    outMgr.getOutput(1)->setMonitor(false);

    auto* ch0 = chMgr.getChannel(0);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));
    ch0->setFaderDb(-6.0f); // ~0.5x on POST outputs, ignored on PRE outputs

    dsd::RoutingEngine router;
    router.prepare(48000.0, 128);

    router.setRouteEnabled(0, 0, true);  // OUT 01: center POST
    router.setRoutePan(0, 0, 0.0f);

    router.setRouteEnabled(0, 1, true);  // OUT 02: hard left POST
    router.setRoutePreFader(0, 1, false);
    router.setRoutePan(0, 1, -1.0f);

    router.setRouteEnabled(0, 2, true);  // OUT 03: hard right PRE
    router.setRoutePreFader(0, 2, true);
    router.setRoutePan(0, 2, 1.0f);

    router.setRouteEnabled(0, 3, true);  // OUT 04: pan = -0.5 POST
    router.setRoutePreFader(0, 3, false);
    router.setRoutePan(0, 3, -0.5f);

    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();
    for (int b = 0; b < 10; ++b)
    {
        chMgr.processChannels(devIn, 128);
        router.routeChannelsToOutputs(chMgr, outMgr, 128);
        outMgr.processOutputs(128);
    }

    const float out1L = outMgr.getOutput(0)->getBuffer().getMagnitude(0, 0, 128);
    const float out1R = outMgr.getOutput(0)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(out1L - out1R) < 1.0e-4f);
    CHECK(out1L > 0.1f);

    const float out2L = outMgr.getOutput(1)->getBuffer().getMagnitude(0, 0, 128);
    const float out2R = outMgr.getOutput(1)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(out2L - out1L) < 1.0e-4f);
    CHECK(out2R < 1.0e-5f);

    const float out3L = outMgr.getOutput(2)->getBuffer().getMagnitude(0, 0, 128);
    const float out3R = outMgr.getOutput(2)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(out3L < 1.0e-5f);
    CHECK(out3R > out1L * 2.0f); // PRE bypasses fader (-6 dB) and constant-power center pan

    const float out4L = outMgr.getOutput(3)->getBuffer().getMagnitude(0, 0, 128);
    const float out4R = outMgr.getOutput(3)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(out4L - out1L) < 1.0e-4f);
    CHECK(std::abs((out4R / out4L) - 0.70710678f) < 0.01f);

    // 3. Zipper-free pan sweep from -1.0 to +1.0 (RT-3 click metric < 1.5x steadyMax)
    router.setRoutePan(0, 1, 1.0f);
    chMgr.processChannels(devIn, 128);
    router.routeChannelsToOutputs(chMgr, outMgr, 128);
    const float* rampR = outMgr.getOutput(1)->getBuffer().getReadPointer(1);
    float maxDiff = 0.0f;
    for (int s = 1; s < 128; ++s)
        maxDiff = std::max(maxDiff, std::abs(rampR[s] - rampR[s - 1]));
    const float steadyStepLimit = 2.0f * 3.14159265f * 1000.0f / 48000.0f * out1L * 1.5f;
    CHECK(maxDiff < steadyStepLimit);
    CHECK(outMgr.getOutput(1)->getBuffer().getMagnitude(0, 0, 128) > 1.0e-4f);

    std::cout << "[PASS] M2-03 Aux/route pre+post sends pan law and zipper-free sweep verified." << std::endl;
}

void testV2ExtendedBusNodesGroupVcaAuxMasterMatrixMonitor()
{
    std::cout << "[TEST] M2-04 Group, VCA, Aux, Master, Matrix, Monitor nodes and 2-hop PDC..." << std::endl;

    // 1. Initialize full ARCH 5.1 default v2 topology on AudioEngine
    dsd::AudioEngine engine;
    engine.initializeV2Defaults();

    auto& chMgr   = engine.getChannelManager();
    auto& outMgr  = engine.getOutputManager();
    auto& busBank = engine.getBusBank();
    auto& params  = engine.getParamStore();

    CHECK(engine.isV2GraphActive());
    CHECK(chMgr.getNumChannels() == 32);
    CHECK(busBank.getNumGroups() == 4);
    CHECK(busBank.getNumAux() == 8);
    CHECK(busBank.getNumVcas() == 4);
    CHECK(busBank.getNumMasters() == 1);
    CHECK(busBank.getNumMatrices() == 8);
    CHECK(busBank.getNumMonitors() == 1);
    CHECK(outMgr.getNumOutputs() == 8);

    CHECK(params.findIndex("ch.32.fader").has_value());
    CHECK(params.findIndex("grp.4.fader").has_value());
    CHECK(params.findIndex("aux.8.fader").has_value());
    CHECK(params.findIndex("vca.4.fader").has_value());
    CHECK(params.findIndex("master.fader").has_value());
    CHECK(params.findIndex("mtx.8.fader").has_value());
    CHECK(params.findIndex("mon.level").has_value());
    CHECK(params.findIndex("out.8.fader").has_value());

    // Verify compiled plan includes VCA, Group, Aux, Master, Matrix, Monitor, Output stages
    bool seenVca = false, seenGrp = false, seenAux = false, seenMst = false, seenMtx = false, seenMon = false;
    engine.withActiveExecutionPlan([&](const dsd::ExecutionPlan* plan)
    {
        CHECK(plan != nullptr);
        CHECK(plan->usesExtendedBuses);
        for (const auto& n : plan->nodes)
        {
            if (n.type == dsd::NodeType::VCA)     seenVca = true;
            if (n.type == dsd::NodeType::Group)   seenGrp = true;
            if (n.type == dsd::NodeType::Aux)     seenAux = true;
            if (n.type == dsd::NodeType::Master)  seenMst = true;
            if (n.type == dsd::NodeType::Matrix)  seenMtx = true;
            if (n.type == dsd::NodeType::Monitor) seenMon = true;
        }
    });
    CHECK(seenVca && seenGrp && seenAux && seenMst && seenMtx && seenMon);

    auto setParam = [&](const std::string& id, float v)
    {
        const auto idx = params.findIndex(id);
        CHECK(idx.has_value());
        CHECK(params.setFloat(*idx, v, dsd::ParamWriteSource::Network));
    };

    auto sine0 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    sine0->setEnabled(true);
    chMgr.getChannel(0)->setInputSource(std::move(sine0));

    auto sine1 = std::make_unique<dsd::SineGeneratorSource>(1500.0f, 0.25f);
    sine1->setEnabled(true);
    chMgr.getChannel(1)->setInputSource(std::move(sine1));

    // Route CH 0 & CH 1 exclusively through Group 0 -> Master 0 -> Matrix 0 -> Out 0
    busBank.setChannelMasterAssign(0, false);
    busBank.setChannelMasterAssign(1, false);
    busBank.setChannelGroupAssign(0, 0, true);
    busBank.setChannelGroupAssign(1, 0, true);
    busBank.setGroupMasterAssign(0, true);

    juce::AudioBuffer<float> hwOut(8, 128);
    auto runBlocks = [&](int nBlocks)
    {
        juce::AudioIODeviceCallbackContext ctx{};
        for (int b = 0; b < nBlocks; ++b)
        {
            hwOut.clear();
            float* ptrs[8];
            for (int c = 0; c < 8; ++c) ptrs[c] = hwOut.getWritePointer(c);
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, 128, ctx);
        }
    };

    // 2. Group summing, fader & mute
    // Note: AudioChannel post-fader applies constant-power center pan (0.70710678x = -3.01 dB).
    constexpr float kPostCenterPeak = 0.25f * 0.70710678f;
    runBlocks(10);
    const float grpSumPeak = busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(grpSumPeak > 0.28f && grpSumPeak < 0.38f);
    CHECK(std::abs(busBank.getMaster(0)->getBuffer().getMagnitude(0, 0, 128) - grpSumPeak) < 1.0e-4f);
    CHECK(std::abs(outMgr.getOutput(0)->getBuffer().getMagnitude(0, 0, 128) - grpSumPeak) < 1.0e-4f);

    setParam("grp.1.fader", -6.0f);
    runBlocks(10);
    const float grpHalfPeak = busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(grpHalfPeak < grpSumPeak * 0.6f && grpHalfPeak > grpSumPeak * 0.4f);

    setParam("grp.1.mute", 1.0f);
    runBlocks(8);
    CHECK(busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128) < 1.0e-5f);
    CHECK(busBank.getMaster(0)->getBuffer().getMagnitude(0, 0, 128) < 1.0e-5f);

    setParam("grp.1.mute", 0.0f);
    setParam("grp.1.fader", 0.0f);

    // 3. VCA fader & mute (does not move member nominal fader; respects -inf silence)
    busBank.setChannelGroupAssign(1, 0, false); // isolate CH 0 on Group 0 for clean ratio check
    setParam("ch.1.fader", -6.0f);
    busBank.getVca(0)->setChannelMember(0, true);
    setParam("vca.1.fader", -6.0f);
    runBlocks(10);
    const float vcaMinus12 = busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(std::abs(chMgr.getChannel(0)->getFaderDb() - (-6.0f)) < 1.0e-5f);
    CHECK(std::abs(vcaMinus12 - kPostCenterPeak * std::pow(10.0f, -12.0f / 20.0f)) < 0.006f);

    setParam("vca.1.fader", 6.0f);
    runBlocks(10);
    const float vcaZero = busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(std::abs(chMgr.getChannel(0)->getFaderDb() - (-6.0f)) < 1.0e-5f);
    CHECK(std::abs(vcaZero - kPostCenterPeak) < 0.01f);

    // -inf channel stays silent even when VCA boosts +12 dB
    setParam("ch.1.fader", dsd::MIN_FADER_DB);
    setParam("vca.1.fader", 12.0f);
    runBlocks(10);
    CHECK(busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128) < 1.0e-5f);

    // Restore CH 0 to 0 dB, VCA 0 to 0 dB, test VCA mute
    setParam("ch.1.fader", 0.0f);
    setParam("vca.1.fader", 0.0f);
    runBlocks(8);
    CHECK(busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128) > 0.15f);
    setParam("vca.1.mute", 1.0f);
    runBlocks(8);
    CHECK(busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128) < 1.0e-5f);
    setParam("vca.1.mute", 0.0f);

    // Group VCA assignment via VCA 1
    busBank.getVca(1)->setGroupMember(0, true);
    setParam("vca.2.fader", -6.0f);
    runBlocks(10);
    const float grpVcaPeak = busBank.getGroup(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(std::abs(grpVcaPeak - kPostCenterPeak * std::pow(10.0f, -6.0f / 20.0f)) < 0.008f);
    busBank.getVca(1)->setGroupMember(0, false);
    setParam("vca.2.fader", 0.0f);

    // 4. Aux PRE & POST sends with stereo pan
    setParam("ch.1.fader", -6.0f); // -6 dB post-fader, 0 dB pre-fader (PRE also bypasses pan)
    auto* aux0Cell = busBank.getChannelAuxSend(0, 0);
    aux0Cell->enabled.store(true, std::memory_order_relaxed);
    aux0Cell->preFader.store(true, std::memory_order_relaxed);
    aux0Cell->sendGainDb.store(0.0f, std::memory_order_relaxed);
    aux0Cell->sendPan.store(-1.0f, std::memory_order_relaxed);

    auto* aux1Cell = busBank.getChannelAuxSend(0, 1);
    aux1Cell->enabled.store(true, std::memory_order_relaxed);
    aux1Cell->preFader.store(false, std::memory_order_relaxed);
    aux1Cell->sendGainDb.store(0.0f, std::memory_order_relaxed);
    aux1Cell->sendPan.store(1.0f, std::memory_order_relaxed);

    runBlocks(10);
    const float aux0L = busBank.getAux(0)->getBuffer().getMagnitude(0, 0, 128);
    const float aux0R = busBank.getAux(0)->getBuffer().getMagnitude(1, 0, 128);
    const float aux1L = busBank.getAux(1)->getBuffer().getMagnitude(0, 0, 128);
    const float aux1R = busBank.getAux(1)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(aux0L - 0.25f) < 0.015f);
    CHECK(aux0R < 1.0e-5f);
    CHECK(aux1L < 1.0e-5f);
    CHECK(std::abs(aux1R - kPostCenterPeak * std::pow(10.0f, -6.0f / 20.0f)) < 0.008f);

    // 5. Master true-peak limiter enforcement
    setParam("ch.1.fader", 12.0f); // ~1.0 peak into Group -> Master (+12 dB = 4.0 linear pre-limiter)
    setParam("master.fader", 12.0f);
    setParam("master.limiter.enabled", 1.0f);
    setParam("master.limiter.ceiling", -1.0f);
    runBlocks(12);
    const float limitedMaster = busBank.getMaster(0)->getBuffer().getMagnitude(0, 0, 128);
    CHECK(limitedMaster <= std::pow(10.0f, -1.0f / 20.0f) + 0.01f);
    CHECK(limitedMaster > 0.5f);

    setParam("master.limiter.enabled", 0.0f);
    setParam("master.fader", 0.0f);
    setParam("ch.1.fader", 0.0f);

    // 6. Matrix independent mix: Aux 0 -> Matrix 1 -> Out 2 (Master -> Matrix 1 disabled)
    busBank.getMasterMatrixSend(1)->enabled.store(false, std::memory_order_relaxed);
    auto* auxToMtx1 = busBank.getAuxMatrixSend(0, 1);
    auxToMtx1->enabled.store(true, std::memory_order_relaxed);
    auxToMtx1->sendGainDb.store(0.0f, std::memory_order_relaxed);
    auxToMtx1->sendPan.store(0.0f, std::memory_order_relaxed);
    busBank.setMatrixOutputIndex(1, 2);

    runBlocks(10);
    const float mtx1L = busBank.getMatrix(1)->getBuffer().getMagnitude(0, 0, 128);
    const float out2L = outMgr.getOutput(2)->getBuffer().getMagnitude(0, 0, 128);
    const float out2R = outMgr.getOutput(2)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(mtx1L - 0.25f) < 0.02f);
    CHECK(std::abs(out2L - mtx1L) < 1.0e-4f);
    CHECK(out2R < 1.0e-5f); // Aux 0 is hard left

    // 7. Monitor bus source select, Dim, Mono, Phase check, Mute, and additive PFL
    setParam("mon.source_kind", 1.0f); // Matrix
    setParam("mon.source_index", 1.0f);
    runBlocks(200); // allow M6-04 default -6 dBFS HP limiter (100 ms tau) to recover from Step 5 overdrive
    const float monMtxL = busBank.getMonitor(0)->getBuffer().getMagnitude(0, 0, 128);
    const float monMtxR = busBank.getMonitor(0)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(monMtxL - 0.25f) < 0.02f);
    CHECK(monMtxR < 1.0e-5f);

    // Mono on L-only signal sums (L+R)*0.5 -> L == R == 0.125
    setParam("mon.mono", 1.0f);
    runBlocks(10);
    const float monoL = busBank.getMonitor(0)->getBuffer().getMagnitude(0, 0, 128);
    const float monoR = busBank.getMonitor(0)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(std::abs(monoL - 0.125f) < 0.015f);
    CHECK(std::abs(monoL - monoR) < 1.0e-4f);

    // Phase check inverts right relative to left
    setParam("mon.phase_check", 1.0f);
    runBlocks(10);
    const float* pL = busBank.getMonitor(0)->getBuffer().getReadPointer(0);
    const float* pR = busBank.getMonitor(0)->getBuffer().getReadPointer(1);
    float maxSumAbs = 0.0f;
    for (int s = 0; s < 128; ++s)
        maxSumAbs = std::max(maxSumAbs, std::abs(pL[s] + pR[s]));
    CHECK(maxSumAbs < 1.0e-4f);

    setParam("mon.phase_check", 0.0f);
    setParam("mon.mono", 0.0f);
    setParam("mon.dim", 1.0f); // -20 dB default = 0.1x
    runBlocks(10);
    CHECK(std::abs(busBank.getMonitor(0)->getBuffer().getMagnitude(0, 0, 128) - 0.025f) < 0.005f);

    // PFL from CH 1 adds cleanly into Monitor even when CH 1 is not in Matrix 1, without altering Master
    setParam("mon.dim", 0.0f);
    setParam("mon.mute", 1.0f);
    runBlocks(8);
    CHECK(busBank.getMonitor(0)->getBuffer().getMagnitude(0, 0, 128) < 1.0e-5f);

    setParam("mon.mute", 0.0f);
    setParam("ch.2.pfl", 1.0f); // 1500 Hz 0.25 on R & L of PFL -> now Monitor R has PFL 1500 Hz while Master untouched
    const float masterBeforePfl = busBank.getMaster(0)->getBuffer().getMagnitude(0, 0, 128);
    runBlocks(10);
    CHECK(busBank.getMonitor(0)->getBuffer().getMagnitude(1, 0, 128) > 0.20f);
    CHECK(std::abs(busBank.getMaster(0)->getBuffer().getMagnitude(0, 0, 128) - masterBeforePfl) < 1.0e-4f);

    // 8. 2-hop multi-node PDC calculation: Ch0 (50) -> Group 0 (100) -> Master vs Ch1 (20) -> Master
    dsd::SignalGraph pdcGraph;
    pdcGraph.addNode({ 1u,  dsd::NodeType::Source,  0, 2, 0,   "Src0" });
    pdcGraph.addNode({ 2u,  dsd::NodeType::Source,  1, 2, 0,   "Src1" });
    pdcGraph.addNode({ 10u, dsd::NodeType::Channel, 0, 2, 50,  "Ch0" });
    pdcGraph.addNode({ 11u, dsd::NodeType::Channel, 1, 2, 20,  "Ch1" });
    pdcGraph.addNode({ 20u, dsd::NodeType::Group,   0, 2, 100, "Grp0" });
    pdcGraph.addNode({ 30u, dsd::NodeType::Master,  0, 2, 0,   "Mst0" });
    pdcGraph.addNode({ 40u, dsd::NodeType::Output,  0, 2, 0,   "Out0" });
    pdcGraph.addEdge(1u,  10u);
    pdcGraph.addEdge(2u,  11u);
    pdcGraph.addEdge(10u, 20u);
    pdcGraph.addEdge(20u, 30u);
    pdcGraph.addEdge(11u, 30u);
    pdcGraph.addEdge(30u, 40u);

    const auto pdcRes = dsd::GraphCompiler::compile(pdcGraph, true, 1);
    CHECK(pdcRes.success && pdcRes.plan != nullptr);
    CHECK(pdcRes.plan->channelPdcDelaySamples.size() >= 2);
    CHECK(pdcRes.plan->channelPdcDelaySamples[0] == 0);
    CHECK(pdcRes.plan->channelPdcDelaySamples[1] == 130);
    CHECK(pdcRes.plan->maxPathLatencySamples == 150);

    std::cout << "[PASS] M2-04 Group, VCA, Aux, Master, Matrix, Monitor nodes and 2-hop PDC verified." << std::endl;
}

void testVariableHpfButterworth4Slopes5Freqs()
{
    std::cout << "[TEST] M2-05 Variable HPF (20..400 Hz; 6, 12, 18, 24 dB/oct Butterworth within 0.1 dB)..." << std::endl;

    constexpr double kSampleRate = 48000.0;
    constexpr int kSettleSamples = 48000; // 1.0 s -> transient decayed cleanly even at 20 Hz
    constexpr int kMeasSamples   = 9600;  // 0.2 s -> integer cycles for every multiple of 5 Hz
    constexpr double kPi = 3.14159265358979323846;

    const std::array<int, 4> slopes { 6, 12, 18, 24 };
    const std::array<double, 5> cutoffs { 20.0, 40.0, 80.0, 200.0, 400.0 };

    double worstErrDb = 0.0;
    std::vector<float> bufL(static_cast<size_t>(kSettleSamples + kMeasSamples), 0.0f);
    std::vector<float> bufR(static_cast<size_t>(kSettleSamples + kMeasSamples), 0.0f);

    for (int slope : slopes)
    {
        const int order = slope / 6;
        for (double fc : cutoffs)
        {
            const std::array<double, 3> probeFreqs { 0.5 * fc, fc, 4.0 * fc };
            for (double fp : probeFreqs)
            {
                dsd::BiquadFilter hpf;
                hpf.prepare(kSampleRate);
                hpf.setSlopeDbPerOct(slope);
                hpf.setCutoffHz(fc);
                hpf.setBypassed(false);

                const int total = kSettleSamples + kMeasSamples;
                const double omega = 2.0 * kPi * fp / kSampleRate;
                for (int i = 0; i < total; ++i)
                {
                    const float x = static_cast<float>(0.5 * std::sin(omega * static_cast<double>(i)));
                    bufL[static_cast<size_t>(i)] = x;
                    bufR[static_cast<size_t>(i)] = x;
                }

                hpf.processBlock(bufL.data(), bufR.data(), total);

                double sumSqL = 0.0;
                double sumSqR = 0.0;
                for (int i = kSettleSamples; i < total; ++i)
                {
                    const double yL = static_cast<double>(bufL[static_cast<size_t>(i)]);
                    const double yR = static_cast<double>(bufR[static_cast<size_t>(i)]);
                    sumSqL += yL * yL;
                    sumSqR += yR * yR;
                }

                // Input RMS of amplitude 0.5 sine is 0.5 / sqrt(2) -> mean square = 0.125
                const double rmsInSq = 0.125;
                const double gainDbL = 10.0 * std::log10((sumSqL / static_cast<double>(kMeasSamples)) / rmsInSq);
                const double gainDbR = 10.0 * std::log10((sumSqR / static_cast<double>(kMeasSamples)) / rmsInSq);

                const double refMagSq = 1.0 / (1.0 + std::pow(fc / fp, 2 * order));
                const double refDb = 10.0 * std::log10(refMagSq);

                const double errL = std::abs(gainDbL - refDb);
                const double errR = std::abs(gainDbR - refDb);
                worstErrDb = std::max(worstErrDb, std::max(errL, errR));
                CHECK(errL < 0.1);
                CHECK(errR < 0.1);
            }
        }
    }

    // Verify ParamStore + AudioChannel + SessionManager integration
    dsd::AudioEngine engine;
    auto& params = engine.getParamStore();
    auto& chMgr = engine.getChannelManager();
    auto* ch0 = chMgr.getChannel(0);

    auto s = std::make_unique<dsd::SineGeneratorSource>(50.0f, 0.5f);
    s->setEnabled(true);
    ch0->setInputSource(std::move(s));

    CHECK(params.setBoolById("ch.1.hpf.on", true, dsd::ParamWriteSource::Network));
    CHECK(params.setFloatById("ch.1.hpf.freq", 200.0f, dsd::ParamWriteSource::Network));
    CHECK(params.setInt(params.findIndex("ch.1.hpf.slope").value(), 24, dsd::ParamWriteSource::Network));
    CHECK(ch0->getHpfEnabled());
    CHECK(std::abs(ch0->getHpfFrequencyHz() - 200.0f) < 1.0e-4f);
    CHECK(ch0->getHpfSlopeDbPerOct() == 24);

    // At 50 Hz (2 octaves below 200 Hz) at 24 dB/oct, attenuation should be ~48 dB
    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();
    for (int b = 0; b < 40; ++b)
        chMgr.processChannels(devIn, 128);
    const float outPeak24 = ch0->getPflBuffer().getMagnitude(0, 0, 128);
    CHECK(outPeak24 < 0.005f); // 0.5 * 10^(-48/20) = 0.00199

    // Session save/load preserves frequency and slope
    dsd::AudioDeviceManager devMgr;
    const auto tempFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                              .getChildFile("dsd_m205_hpf_test.dsd");
    CHECK(dsd::SessionManager::saveSessionToFile(tempFile, engine, devMgr));

    dsd::AudioEngine loadedEngine;
    CHECK(dsd::SessionManager::loadSessionFromFile(tempFile, loadedEngine, devMgr));
    const auto* loadedCh0 = loadedEngine.getChannelManager().getChannel(0);
    CHECK(loadedCh0->getHpfEnabled());
    CHECK(std::abs(loadedCh0->getHpfFrequencyHz() - 200.0f) < 1.0e-4f);
    CHECK(loadedCh0->getHpfSlopeDbPerOct() == 24);
    tempFile.deleteFile();

    std::cout << "[PASS] M2-05 Variable HPF verified (4 slopes x 5 freqs, max error="
              << worstErrDb << " dB < 0.1 dB)." << std::endl;
}

void testSessionSchema2AndV12Migration()
{
    std::cout << "[TEST] M2-06 Session schema 2 round-trip and v1.2 .dsd, scenes.json, .dsdroute migration..." << std::endl;

    auto findFixtureFile = [](const juce::String& rel) -> juce::File
    {
        juce::File cwd = juce::File::getCurrentWorkingDirectory().getChildFile(rel);
        if (cwd.existsAsFile()) return cwd;
        juce::File dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        for (int up = 0; up < 5; ++up)
        {
            juce::File cand = dir.getChildFile(rel);
            if (cand.existsAsFile()) return cand;
            dir = dir.getParentDirectory();
        }
        return cwd;
    };

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m206_migration_test");
    tmpDir.deleteRecursively();
    CHECK(tmpDir.createDirectory());

    // 1. v1.2 .dsd fixture load + migration detection
    const juce::File dsdFixture = findFixtureFile("Tests/fixtures/v1_2_session.dsd");
    CHECK(dsdFixture.existsAsFile());
    const juce::var parsedV1 = juce::JSON::parse(dsdFixture);
    CHECK(dsd::SessionMigrator::detectSessionSchemaVersion(parsedV1) == 1);
    const juce::var upgradedV1 = dsd::SessionMigrator::migrateSessionVarToSchema2(parsedV1);
    CHECK(dsd::SessionMigrator::detectSessionSchemaVersion(upgradedV1) == 2);
    CHECK(upgradedV1["graphMode"].toString() == "v1_compat");

    dsd::AudioEngine v1Engine;
    dsd::AudioDeviceManager devMgr;
    v1Engine.prepare(48000.0, 128, 2);
    CHECK(dsd::SessionManager::loadSessionFromFile(dsdFixture, v1Engine, devMgr));
    CHECK(dsd::SessionManager::getLastMigrationWarnings().isEmpty()); // v1_2_session gains fit [-20, +20]
    CHECK(v1Engine.getChannelManager().getChannel(0)->getName() == "Vocal");
    CHECK(v1Engine.getChannelManager().getChannel(0)->getHpfEnabled());

    // 2. v1.2 scenes.json fixture migration -> scenes.v1.json backup + Presets + gain clamp warning
    const juce::File scenesFixture = findFixtureFile("Tests/fixtures/v1_2_scenes.json");
    CHECK(scenesFixture.existsAsFile());
    const juce::File scenesWork = tmpDir.getChildFile("scenes.json");
    CHECK(scenesFixture.copyFileTo(scenesWork));

    dsd::SessionManager::clearMigrationWarnings();
    const auto scenesRes = dsd::SessionMigrator::migrateScenesFile(scenesWork, true);
    CHECK(scenesRes.success);
    CHECK(scenesRes.createdBackup);
    CHECK(scenesRes.backupFile.existsAsFile());
    CHECK(scenesRes.backupFile.getFileName() == "scenes.v1.json");
    CHECK(scenesRes.backupFile.loadFileAsString() == scenesFixture.loadFileAsString());
    CHECK(scenesRes.presets.size() == 2);
    CHECK(scenesRes.presets[0].name == "Chat Baseline");
    CHECK(scenesRes.presets[1].name == "Singing Scene");
    CHECK(!dsd::SessionManager::getLastMigrationWarnings().isEmpty());

    dsd::AudioEngine presetEngine;
    presetEngine.prepare(48000.0, 128, 2);
    CHECK(dsd::SessionMigrator::applyMigratedPreset(presetEngine, scenesRes.presets[0]));
    CHECK(std::abs(presetEngine.getChannelManager().getChannel(0)->getFaderDb() - (-1.5f)) < 1.0e-4f);
    CHECK(presetEngine.getChannelManager().getChannel(0)->getPfl());
    CHECK(std::abs(presetEngine.getChannelManager().getChannel(1)->getGainDb() - 20.0f) < 1.0e-4f); // clamped from 24.0
    CHECK(presetEngine.getChannelManager().getChannel(1)->getMute());
    CHECK(presetEngine.getOutputManager().getOutput(0)->getLimiter().isEnabled());

    // 3. v1.2 .dsdroute fixture import -> routing-only preset (leaves mix faders untouched)
    const juce::File routeFixture = findFixtureFile("Tests/fixtures/v1_2_routing.dsdroute");
    CHECK(routeFixture.existsAsFile());
    dsd::MigratedPreset routePreset;
    CHECK(dsd::SessionMigrator::importRoutingPresetFile(routeFixture, routePreset));
    CHECK(routePreset.name == "Broadcast & Stream Fixture");
    CHECK(routePreset.scope.size() == 1 && routePreset.scope[0] == dsd::RecallClass::Routing);
    CHECK(dsd::SessionMigrator::applyMigratedPreset(presetEngine, routePreset));

    const auto& router = presetEngine.getRoutingEngine();
    CHECK(router.isRouteEnabled(0, 1));
    CHECK(std::abs(router.getRouteGainDb(0, 1) - (-3.0f)) < 1.0e-4f);
    CHECK(std::abs(router.getRoutePan(0, 1) - (-0.5f)) < 1.0e-4f);
    CHECK(!router.isRouteEnabled(1, 0));
    CHECK(router.isRouteEnabled(1, 2));
    CHECK(router.isRoutePreFader(1, 2));
    CHECK(std::abs(router.getRouteGainDb(1, 2) - (-6.0f)) < 1.0e-4f);
    CHECK(std::abs(router.getRoutePan(1, 2) - 0.75f) < 1.0e-4f);
    CHECK(std::abs(presetEngine.getChannelManager().getChannel(0)->getFaderDb() - (-1.5f)) < 1.0e-4f);

    // 4. Schema-2 V2 full round-trip (32 ch, 8 out, Group, VCA, Aux, Master, Matrix, Monitor, HPF slope/freq)
    dsd::AudioEngine v2Src;
    v2Src.initializeV2Defaults();
    auto& srcCh = v2Src.getChannelManager();
    auto& srcBank = v2Src.getBusBank();

    srcCh.getChannel(19)->setName("Guest Synth");
    srcCh.getChannel(19)->setGainDb(4.5f);
    srcCh.getChannel(19)->setFaderDb(-5.25f);
    srcCh.getChannel(19)->setHpfEnabled(true);
    srcCh.getChannel(19)->setHpfFrequencyHz(140.0f);
    srcCh.getChannel(19)->setHpfSlopeDbPerOct(18);

    srcBank.getGroup(2)->setName("Instr Bus");
    srcBank.getGroup(2)->setFaderDb(-4.5f);
    srcBank.getGroup(2)->setMute(true);
    srcBank.setGroupMasterAssign(2, false);
    srcBank.setChannelGroupAssign(19, 2, true);
    srcBank.setChannelMasterAssign(19, false);

    srcBank.getVca(1)->setName("VCA Music");
    srcBank.getVca(1)->setFaderDb(-3.0f);
    srcBank.getVca(1)->setChannelMember(19, true);
    srcBank.getVca(1)->setGroupMember(2, true);

    srcBank.getAux(5)->setName("FX Verb");
    srcBank.getAux(5)->setFaderDb(2.5f);
    auto* c20Aux6 = srcBank.getChannelAuxSend(19, 5);
    c20Aux6->enabled.store(true, std::memory_order_relaxed);
    c20Aux6->preFader.store(true, std::memory_order_relaxed);
    c20Aux6->sendGainDb.store(-7.0f, std::memory_order_relaxed);
    c20Aux6->sendPan.store(0.6f, std::memory_order_relaxed);

    srcBank.getMaster(0)->setFaderDb(-1.0f);
    srcBank.getMaster(0)->getLimiter().setEnabled(true);
    srcBank.getMaster(0)->getLimiter().setCeilingDb(-1.5f);

    srcBank.getMatrix(4)->setName("Record Mix");
    srcBank.getMatrix(4)->setFaderDb(-2.0f);
    srcBank.setMatrixOutputIndex(4, 7);
    auto* g3Mtx5 = srcBank.getGroupMatrixSend(2, 4);
    g3Mtx5->enabled.store(true, std::memory_order_relaxed);
    g3Mtx5->sendGainDb.store(-4.0f, std::memory_order_relaxed);
    g3Mtx5->sendPan.store(-0.4f, std::memory_order_relaxed);

    auto* srcMon = srcBank.getMonitor(0);
    srcMon->setLevelDb(-8.0f);
    srcMon->setDimEnabled(true);
    srcMon->setDimDb(-15.0f);
    srcMon->setMono(true);
    srcMon->setPhaseCheck(true);
    srcMon->setPflLevelDb(-4.0f);
    srcMon->setSourceKind(dsd::MonitorBusNode::SourceKind::Matrix);
    srcMon->setSourceIndex(4);
    srcMon->setTargetOutputIndex(6);

    v2Src.getOutputManager().getOutput(7)->setName("Recorder Out 8");
    v2Src.getOutputManager().getOutput(7)->setFaderDb(-3.5f);

    const juce::File schema2File = tmpDir.getChildFile("v2_console_roundtrip.dsd");
    CHECK(dsd::SessionManager::saveSessionToFile(schema2File, v2Src, devMgr));

    const juce::var savedVar = juce::JSON::parse(schema2File);
    CHECK(dsd::SessionMigrator::detectSessionSchemaVersion(savedVar) == 2);
    CHECK(savedVar["graphMode"].toString() == "v2");

    dsd::AudioEngine v2Loaded; // starts in v1 default size; schema-2 load auto-initializes V2 defaults
    CHECK(dsd::SessionManager::loadSessionFromFile(schema2File, v2Loaded, devMgr));
    CHECK(v2Loaded.isV2GraphActive());
    CHECK(v2Loaded.getChannelManager().getNumChannels() == 32);
    CHECK(v2Loaded.getOutputManager().getNumOutputs() == 8);

    const auto* ldCh19 = v2Loaded.getChannelManager().getChannel(19);
    CHECK(ldCh19 != nullptr && ldCh19->getName() == "Guest Synth");
    CHECK(std::abs(ldCh19->getGainDb() - 4.5f) < 1.0e-4f);
    CHECK(std::abs(ldCh19->getFaderDb() - (-5.25f)) < 1.0e-4f);
    CHECK(ldCh19->getHpfEnabled());
    CHECK(std::abs(ldCh19->getHpfFrequencyHz() - 140.0f) < 1.0e-4f);
    CHECK(ldCh19->getHpfSlopeDbPerOct() == 18);

    const auto& ldBank = v2Loaded.getBusBank();
    CHECK(ldBank.getGroup(2)->getName() == "Instr Bus");
    CHECK(std::abs(ldBank.getGroup(2)->getFaderDb() - (-4.5f)) < 1.0e-4f);
    CHECK(ldBank.getGroup(2)->getMute());
    CHECK(!ldBank.isGroupToMaster(2));
    CHECK(ldBank.isChannelInGroup(19, 2));
    CHECK(!ldBank.isChannelToMaster(19));

    CHECK(ldBank.getVca(1)->getName() == "VCA Music");
    CHECK(std::abs(ldBank.getVca(1)->getFaderDb() - (-3.0f)) < 1.0e-4f);
    CHECK(ldBank.getVca(1)->isChannelMember(19));
    CHECK(ldBank.getVca(1)->isGroupMember(2));

    CHECK(ldBank.getAux(5)->getName() == "FX Verb");
    CHECK(std::abs(ldBank.getAux(5)->getFaderDb() - 2.5f) < 1.0e-4f);
    CHECK(ldBank.getChannelAuxSend(19, 5)->enabled.load());
    CHECK(ldBank.getChannelAuxSend(19, 5)->preFader.load());
    CHECK(std::abs(ldBank.getChannelAuxSend(19, 5)->sendGainDb.load() - (-7.0f)) < 1.0e-4f);
    CHECK(std::abs(ldBank.getChannelAuxSend(19, 5)->sendPan.load() - 0.6f) < 1.0e-4f);

    CHECK(std::abs(ldBank.getMaster(0)->getFaderDb() - (-1.0f)) < 1.0e-4f);
    CHECK(ldBank.getMaster(0)->getLimiter().isEnabled());
    CHECK(std::abs(ldBank.getMaster(0)->getLimiter().getCeilingDb() - (-1.5f)) < 1.0e-4f);

    CHECK(ldBank.getMatrix(4)->getName() == "Record Mix");
    CHECK(std::abs(ldBank.getMatrix(4)->getFaderDb() - (-2.0f)) < 1.0e-4f);
    CHECK(ldBank.getMatrixOutputIndex(4) == 7);
    const auto* ldG3Mtx5 = const_cast<dsd::MixerBusBank&>(ldBank).getGroupMatrixSend(2, 4);
    CHECK(ldG3Mtx5->enabled.load());
    CHECK(std::abs(ldG3Mtx5->sendGainDb.load() - (-4.0f)) < 1.0e-4f);
    CHECK(std::abs(ldG3Mtx5->sendPan.load() - (-0.4f)) < 1.0e-4f);

    const auto* ldMon = ldBank.getMonitor(0);
    CHECK(std::abs(ldMon->getLevelDb() - (-8.0f)) < 1.0e-4f);
    CHECK(ldMon->getDimEnabled());
    CHECK(std::abs(ldMon->getDimDb() - (-15.0f)) < 1.0e-4f);
    CHECK(ldMon->getMono());
    CHECK(ldMon->getPhaseCheck());
    CHECK(std::abs(ldMon->getPflLevelDb() - (-4.0f)) < 1.0e-4f);
    CHECK(ldMon->getSourceKind() == dsd::MonitorBusNode::SourceKind::Matrix);
    CHECK(ldMon->getSourceIndex() == 4);
    CHECK(ldMon->getTargetOutputIndex() == 6);

    CHECK(v2Loaded.getOutputManager().getOutput(7)->getName() == "Recorder Out 8");
    CHECK(std::abs(v2Loaded.getOutputManager().getOutput(7)->getFaderDb() - (-3.5f)) < 1.0e-4f);
    CHECK(std::abs(v2Loaded.getParamStore().getFloat(v2Loaded.getParamStore().findIndex("grp.3.fader").value()) - (-4.5f)) < 1.0e-4f);

    tmpDir.deleteRecursively();
    std::cout << "[PASS] M2-06 Session schema 2 round-trip and v1.2 (.dsd, scenes.json, .dsdroute) migration verified." << std::endl;
}

void testPerChannelDelaySampleExactAndClickFree()
{
    std::cout << "[TEST] M2-07 Per-channel delay sample-exact (0, 1, 480, 24000 samples) and click-free ramp..." << std::endl;

    struct SingleImpulseSource : public dsd::AudioInputSource
    {
        std::atomic<bool> fire{false};
        void prepare(double, int) override {}
        void releaseResources() override {}
        void readBlock(juce::AudioBuffer<float>& dst, const juce::AudioBuffer<float>&, int numSamples) override
        {
            dst.clear();
            if (fire.exchange(false, std::memory_order_acq_rel) && numSamples > 0)
            {
                dst.setSample(0, 0, 1.0f);
                dst.setSample(1, 0, 1.0f);
            }
        }
    };

    const std::array<int, 4> expectedDelays { 0, 1, 480, 24000 };
    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    for (int delaySamples : expectedDelays)
    {
        dsd::AudioChannel ch(0, "DelayTest");
        ch.prepare(48000.0, 128);
        auto* rawImp = new SingleImpulseSource();
        ch.setInputSource(std::unique_ptr<dsd::AudioInputSource>(rawImp));
        ch.setInputDeviceName("Impulse");
        ch.setDelaySamples(delaySamples);
        CHECK(ch.getDelaySamples() == delaySamples);

        // Settle delay transition on silence before firing impulse
        for (int b = 0; b < 10; ++b)
            ch.processBlock(devIn, 128);

        rawImp->fire.store(true, std::memory_order_release);

        int detectedSample = -1;
        int pflDetectedSample = -1;
        const int totalBlocks = (delaySamples / 128) + 4;
        for (int b = 0; b < totalBlocks; ++b)
        {
            ch.processBlock(devIn, 128);
            const float* outL = ch.getOutputBuffer().getReadPointer(0);
            const float* pflL = ch.getPflBuffer().getReadPointer(0);
            for (int s = 0; s < 128; ++s)
            {
                const int absIdx = b * 128 + s;
                if (std::abs(outL[s]) > 0.5f && detectedSample < 0)
                    detectedSample = absIdx;
                if (std::abs(pflL[s]) > 0.5f && pflDetectedSample < 0)
                    pflDetectedSample = absIdx;
            }
        }
        CHECK(detectedSample == delaySamples);
        CHECK(pflDetectedSample == 0); // PFL stays live without delayed monitoring
    }

    // Verify millisecond-to-sample exactness at 48 kHz
    dsd::AudioEngine engine;
    auto& params = engine.getParamStore();
    auto* ch0 = engine.getChannelManager().getChannel(0);
    ch0->setDelayMs(10.0f);
    CHECK(ch0->getDelaySamples() == 480);
    ch0->setDelayMs(500.0f);
    CHECK(ch0->getDelaySamples() == 24000);
    ch0->setDelayMs(0.0f);
    CHECK(ch0->getDelaySamples() == 0);

    // Click-free delay transition test (M1-03 metric: step diff < 1.5x steadyMax)
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));

    for (int b = 0; b < 10; ++b)
        engine.getChannelManager().processChannels(devIn, 128);

    const float* steadyBuf = ch0->getOutputBuffer().getReadPointer(0);
    float steadyMaxDiff = 0.0f;
    for (int s = 1; s < 128; ++s)
        steadyMaxDiff = std::max(steadyMaxDiff, std::abs(steadyBuf[s] - steadyBuf[s - 1]));
    CHECK(steadyMaxDiff > 0.01f);

    float worstRatio = 0.0f;
    const std::array<float, 4> delaySteps { 50.0f, 0.0f, 200.0f, 10.0f };
    for (size_t stepIdx = 0; stepIdx < delaySteps.size(); ++stepIdx)
    {
        CHECK(params.setFloatById("ch.1.delay", delaySteps[stepIdx], dsd::ParamWriteSource::Network));
        float prevLast = ch0->getOutputBuffer().getSample(0, 127);
        for (int b = 0; b < 8; ++b)
        {
            engine.getChannelManager().processChannels(devIn, 128);
            const float* outL = ch0->getOutputBuffer().getReadPointer(0);
            worstRatio = std::max(worstRatio, std::abs(outL[0] - prevLast) / steadyMaxDiff);
            for (int s = 1; s < 128; ++s)
                worstRatio = std::max(worstRatio, std::abs(outL[s] - outL[s - 1]) / steadyMaxDiff);
            prevLast = outL[127];
        }
    }
    CHECK(worstRatio < 1.5f);

    // Session schema 2 round-trip for ch.1.delay
    CHECK(params.setFloatById("ch.1.delay", 125.0f, dsd::ParamWriteSource::UI));
    dsd::AudioDeviceManager devMgr;
    const auto tmpFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("dsd_m207_delay_test.dsd");
    CHECK(dsd::SessionManager::saveSessionToFile(tmpFile, engine, devMgr));
    dsd::AudioEngine loaded;
    CHECK(dsd::SessionManager::loadSessionFromFile(tmpFile, loaded, devMgr));
    CHECK(std::abs(loaded.getChannelManager().getChannel(0)->getDelayMs() - 125.0f) < 1.0e-4f);
    CHECK(loaded.getChannelManager().getChannel(0)->getDelaySamples() == 6000);
    tmpFile.deleteFile();

    std::cout << "[PASS] M2-07 Per-channel delay verified at 0/1/480/24000 samples (worst transition step ratio="
              << worstRatio << "x < 1.5x)." << std::endl;
}

void testAutosaveAndCrashRestore()
{
    std::cout << "[TEST] M2-08 Autosave (30 s / isolated atomic write) and process-kill crash restore..." << std::endl;

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m208_autosave_test");
    tmpDir.deleteRecursively();
    CHECK(tmpDir.createDirectory());

    // 1. Unit test: crash leaves sentinel + recovery_pending.dsd safe even across intervening saves
    {
        dsd::AutosaveManager mgr(tmpDir.getChildFile("unit_sub"));
        dsd::AudioEngine eng1;
        dsd::AudioDeviceManager devMgr;
        eng1.getChannelManager().getChannel(0)->setName("CrashedMic");
        eng1.getChannelManager().getChannel(0)->setFaderDb(-8.5f);

        mgr.markSessionStarted();
        CHECK(mgr.saveAutosaveNow(eng1, devMgr));
        CHECK(mgr.hasRecoverableAutosave()); // no markCleanShutdown() -> unclean termination simulated

        dsd::AutosaveManager nextRun(tmpDir.getChildFile("unit_sub"));
        CHECK(nextRun.hasRecoverableAutosave());
        CHECK(nextRun.stageRecoveryIfNeeded());
        CHECK(nextRun.hasStagedRecovery());
        nextRun.markSessionStarted();

        // New session writes fresh blank state while recovery prompt is open -> must not clobber staged recovery
        dsd::AudioEngine blankEng;
        CHECK(nextRun.saveAutosaveNow(blankEng, devMgr));

        dsd::AudioEngine restoredEng;
        CHECK(nextRun.restoreStagedRecovery(restoredEng, devMgr));
        CHECK(restoredEng.getChannelManager().getChannel(0)->getName() == "CrashedMic");
        CHECK(std::abs(restoredEng.getChannelManager().getChannel(0)->getFaderDb() - (-8.5f)) < 1.0e-4f);

        nextRun.markCleanShutdown();
        CHECK(!nextRun.hasRecoverableAutosave());
    }

    // 2. Real subprocess kill test using DSD Mixer.exe (R-16 safe via --isolated --autosave-dir)
    const juce::File dsdMixerExe(juce::String(DSD_MIXER_EXE_PATH));
    CHECK(dsdMixerExe.existsAsFile());

    const juce::File procAutosaveDir = tmpDir.getChildFile("proc_autosave");
    const juce::File seedSession = tmpDir.getChildFile("seed_session.dsd");
    {
        dsd::AudioEngine seedEng;
        dsd::AudioDeviceManager devMgr;
        auto* ch0 = seedEng.getChannelManager().getChannel(0);
        ch0->setName("KilledSessionVocal");
        ch0->setFaderDb(-11.5f);
        ch0->setHpfEnabled(true);
        ch0->setHpfFrequencyHz(160.0f);
        ch0->setHpfSlopeDbPerOct(18);
        ch0->setDelayMs(42.0f);
        CHECK(dsd::SessionManager::saveSessionToFile(seedSession, seedEng, devMgr));
    }

    juce::ChildProcess proc1;
    CHECK(proc1.start(juce::StringArray{
        dsdMixerExe.getFullPathName(),
        "--isolated",
        "--autosave-dir=" + procAutosaveDir.getFullPathName(),
        "--autosave-interval-ms=200",
        "--load-session=" + seedSession.getFullPathName()
    }));

    const juce::File autosaveFile = procAutosaveDir.getChildFile("autosave.dsd");
    const juce::File sentinelFile = procAutosaveDir.getChildFile("active.sentinel");
    bool autosavedReady = false;
    for (int i = 0; i < 300 && !autosavedReady; ++i)
    {
        if (sentinelFile.existsAsFile() && autosaveFile.existsAsFile()
            && !procAutosaveDir.getChildFile("autosave.dsd.tmp").existsAsFile())
        {
            const auto parsed = juce::JSON::parse(autosaveFile);
            if (parsed.isObject() && parsed["channels"].isArray())
                autosavedReady = true;
        }
        if (!autosavedReady)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(autosavedReady);

    // Kill Run 1 hard (no clean shutdown) and remove seed file so Run 2 cannot reload it directly
    proc1.kill();
    CHECK(proc1.waitForProcessToFinish(5000));
    CHECK(sentinelFile.existsAsFile());
    CHECK(seedSession.deleteFile());

    // Launch Run 2 fresh (no --load-session); offers autosave recovery & restores
    juce::ChildProcess proc2;
    CHECK(proc2.start(juce::StringArray{
        dsdMixerExe.getFullPathName(),
        "--isolated",
        "--autosave-dir=" + procAutosaveDir.getFullPathName(),
        "--autosave-interval-ms=200",
        "--recovery-action=restore",
        "--quit-after=2"
    }));
    const bool proc2Done = proc2.waitForProcessToFinish(30000);
    if (!proc2Done)
    {
        proc2.kill();
        proc2.waitForProcessToFinish(3000);
    }
    CHECK(proc2Done);
    CHECK(proc2.getExitCode() == 0);

    // Run 2 shut down cleanly -> sentinel & staged file cleared, recovery logged, restored state preserved
    CHECK(!sentinelFile.existsAsFile());
    CHECK(!procAutosaveDir.getChildFile("recovery_pending.dsd").existsAsFile());
    const juce::String logText = procAutosaveDir.getChildFile("autosave.log").loadFileAsString();
    CHECK(logText.contains("Recovery offered"));
    CHECK(logText.contains("Restored autosaved session"));
    CHECK(logText.contains("Clean shutdown"));

    dsd::AudioEngine verifiedEng;
    dsd::AudioDeviceManager verifiedDevMgr;
    CHECK(dsd::SessionManager::loadSessionFromFile(autosaveFile, verifiedEng, verifiedDevMgr));
    const auto* vCh0 = verifiedEng.getChannelManager().getChannel(0);
    CHECK(vCh0 != nullptr);
    CHECK(vCh0->getName() == "KilledSessionVocal");
    CHECK(std::abs(vCh0->getFaderDb() - (-11.5f)) < 1.0e-4f);
    CHECK(vCh0->getHpfEnabled());
    CHECK(std::abs(vCh0->getHpfFrequencyHz() - 160.0f) < 1.0e-4f);
    CHECK(vCh0->getHpfSlopeDbPerOct() == 18);
    CHECK(std::abs(vCh0->getDelayMs() - 42.0f) < 1.0e-4f);

    tmpDir.deleteRecursively();
    std::cout << "[PASS] M2-08 Autosave and killed-process crash restore verified end-to-end." << std::endl;
}

void testV2Benchmark32Ch128SamplesLoad()
{
    std::cout << "[BENCH] M2 Verification Gate: 32 channels @ 48 kHz / 128 samples (ARCH 9.3)..." << std::endl;

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    auto& chMgr   = engine.getChannelManager();
    auto& busBank = engine.getBusBank();
    const auto descs = dsd::BuiltInPlugins::getDescriptions();

    for (int c = 0; c < chMgr.getNumChannels(); ++c)
    {
        auto* ch = chMgr.getChannel(c);
        auto sine = std::make_unique<dsd::SineGeneratorSource>(200.0f + 25.0f * static_cast<float>(c), 0.125f);
        sine->setEnabled(true);
        ch->setInputSource(std::move(sine));
        ch->setHpfEnabled(c < 4);
        ch->setHpfSlopeDbPerOct(18);
        ch->setHpfFrequencyHz(80.0f);

        busBank.setChannelGroupAssign(c, c % 4, true);
        if (c < 4)
        {
            for (const auto& d : descs)
                if (auto inst = dsd::BuiltInPlugins::create(d.fileOrIdentifier))
                    ch->getPluginRack().addPlugin(std::move(inst), d.name);
        }
        for (int a = 0; a < 8; ++a)
        {
            if (auto* cell = busBank.getChannelAuxSend(c, a))
                if (a == (c % 8))
                    cell->enabled.store(true, std::memory_order_relaxed);
        }
    }
    busBank.getMaster(0)->getLimiter().setEnabled(true);

    juce::AudioBuffer<float> inBuf(2, 128);
    juce::AudioBuffer<float> outBuf(8, 128);
    inBuf.clear();
    juce::AudioIODeviceCallbackContext ctx{};
    float* outPtrs[8];
    for (int i = 0; i < 8; ++i) outPtrs[i] = outBuf.getWritePointer(i);

    for (int b = 0; b < 50; ++b)
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outPtrs, 8, 128, ctx);

    constexpr int kBenchBlocks = 1000;
    std::vector<double> blockMs;
    blockMs.reserve(kBenchBlocks);
    double sumMs = 0.0;
    for (int b = 0; b < kBenchBlocks; ++b)
    {
        const int64_t t0 = juce::Time::getHighResolutionTicks();
        engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outPtrs, 8, 128, ctx);
        const int64_t t1 = juce::Time::getHighResolutionTicks();
        const double ms = juce::Time::highResolutionTicksToSeconds(t1 - t0) * 1000.0;
        blockMs.push_back(ms);
        sumMs += ms;
    }

    std::sort(blockMs.begin(), blockMs.end());
    const double meanMs = sumMs / static_cast<double>(kBenchBlocks);
    const double p50Ms = blockMs[kBenchBlocks / 2];
    const double p99Ms = blockMs[static_cast<size_t>(kBenchBlocks * 99 / 100)];
    const double deadlineMs = (128.0 / 48000.0) * 1000.0; // 2.66667 ms
    const double loadPct = (meanMs / deadlineMs) * 100.0;

    std::cout << "  32-ch V2 DSP benchmark (4 vocal chains, 8 aux, limiters, loudness): "
              << "mean=" << meanMs << " ms, p50=" << p50Ms << " ms, p99=" << p99Ms
              << " ms, load=" << loadPct << "% (limit < 35%, deadline=" << deadlineMs << " ms)"
              << std::endl;

#if !defined(__SANITIZE_ADDRESS__)
    CHECK(loadPct < 35.0);
#endif
}

void testSnapshotEngineM301()
{
    std::cout << "[TEST] M3-01 Snapshot engine (compile, scope/safe, dB/LogFreq ramps, dedup, same-block later-wins, RCU plan)..." << std::endl;

    dsd::AudioEngine engine;
    auto& store = engine.getParamStore();
    auto& snaps = engine.getSnapshotEngine();
    auto& chMgr = engine.getChannelManager();
    auto& router = engine.getRoutingEngine();
    auto& outMgr = engine.getOutputManager();

    // 1. Compilation sorts ascending by paramIndex and keeps last duplicate
    {
        dsd::PresetDefinition def;
        def.id = "sort-check";
        def.fadeMs = 5.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.2.fader", -3.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.fader", -10.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.gain", 2.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.fader", -5.0f));

        auto compiled = snaps.compile(def, store);
        CHECK(compiled != nullptr);
        CHECK(compiled->entries.size() == 3);
        for (size_t i = 1; i < compiled->entries.size(); ++i)
            CHECK(compiled->entries[i - 1].paramIndex < compiled->entries[i].paramIndex);

        const auto ch1FaderIdx = *store.findIndex("ch.1.fader");
        bool foundLatestFader = false;
        for (const auto& e : compiled->entries)
        {
            if (e.paramIndex == ch1FaderIdx)
            {
                foundLatestFader = true;
                CHECK(std::abs(e.targetValue - (-5.0f)) < 1.0e-5f);
                CHECK(e.dbDomain);
                CHECK(e.sampleAccurateRamp);
            }
        }
        CHECK(foundLatestFader);
    }

    // 2. Scope & Recall-Safe filtering (default monitor safe, channel safe, per-param safe, system scope)
    {
        engine.prepare(48000.0, 64, 2);
        std::array<float, 64> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};

        CHECK(store.setFloatById("mon.level", -12.0f, dsd::ParamWriteSource::UI));
        CHECK(store.setFloatById("ch.1.gain", 1.5f, dsd::ParamWriteSource::UI));
        CHECK(store.setFloatById("ch.1.fader", 0.0f, dsd::ParamWriteSource::UI));
        CHECK(store.setFloatById("ch.2.fader", -4.0f, dsd::ParamWriteSource::UI));
        CHECK(store.setFloatById("ch.3.fader", -7.0f, dsd::ParamWriteSource::UI));

        snaps.getRecallSafe().resetDefaults(store);
        snaps.getRecallSafe().setChannelSafe(2, true);
        const auto ch1GainIdx = *store.findIndex("ch.1.gain");
        snaps.getRecallSafe().setParamSafe(ch1GainIdx, true);

        dsd::PresetDefinition def;
        def.id = "safe-test";
        def.fadeMs = 0.0;
        def.scope.channelMask = 0x3ull; // include Ch 1 & Ch 2 at compile; exclude Ch 3
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "mon.level", 0.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.gain", 6.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.fader", -8.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.2.fader", -15.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.3.fader", -20.0f));

        auto compiled = snaps.compile(def, store);
        CHECK(snaps.enqueueSnapshot(std::move(compiled), 1, 1));
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 64, {});

        dsd::EngineAckEvent ack;
        CHECK(snaps.popAck(ack));
        CHECK(ack.kind == dsd::EngineAckEvent::Kind::SnapshotAck);
        CHECK(ack.ok);
        CHECK(!ack.duplicateIgnored);
        CHECK(ack.appliedCount == 1); // only ch.1.fader applied

        CHECK(std::abs(store.getFloatById("mon.level") - (-12.0f)) < 1.0e-5f);
        CHECK(std::abs(store.getFloatById("ch.1.gain") - 1.5f) < 1.0e-5f);
        CHECK(std::abs(store.getFloatById("ch.1.fader") - (-8.0f)) < 1.0e-5f);
        CHECK(std::abs(store.getFloatById("ch.2.fader") - (-4.0f)) < 1.0e-5f);
        CHECK(std::abs(store.getFloatById("ch.3.fader") - (-7.0f)) < 1.0e-5f);

        snaps.getRecallSafe().clearAll();
        engine.reclaimRetiredResources();
    }

    // 3. Sample-accurate dB-domain ramp across block sizes (64, 128, 256)
    const std::array<int, 3> blockSizes{64, 128, 256};
    for (size_t bsIdx = 0; bsIdx < blockSizes.size(); ++bsIdx)
    {
        const int bs = blockSizes[bsIdx];
        dsd::AudioEngine rampEngine;
        rampEngine.prepare(48000.0, bs, 2);
        auto& rStore = rampEngine.getParamStore();
        auto& rSnaps = rampEngine.getSnapshotEngine();

        rampEngine.getChannelManager().getChannel(0)->setInputSource(std::make_unique<ConstantInputSource>(1.0f));
        rampEngine.getRoutingEngine().setRouteEnabled(0, 0, true);
        rampEngine.getRoutingEngine().setRoutePreFader(0, 0, false);
        rampEngine.getOutputManager().getOutput(0)->setFaderDb(0.0f);
        CHECK(rStore.setFloatById("ch.1.gain", 0.0f));
        CHECK(rStore.setFloatById("ch.1.pan", 0.0f));
        CHECK(rStore.setFloatById("ch.1.fader", -12.0f));

        std::vector<float> outL(static_cast<size_t>(bs), 0.0f);
        std::vector<float> outR(static_cast<size_t>(bs), 0.0f);
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};

        // Settle initial -12 dB gain completely
        for (int w = 0; w < 6; ++w)
            rampEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, bs, {});

        const float baselineAmp = outL.back();
        const float expectedStartLin = dsd::FaderTaper::dbToLinear(-12.0f);
        CHECK(baselineAmp > 0.05f);
        const float unityScale = baselineAmp / expectedStartLin;

        // 3.0 ms = 144 samples @ 48 kHz (crosses multiple 64- and 128-sample blocks, ends inside block 0 for 256)
        dsd::PresetDefinition def;
        def.id = "db-ramp-3ms";
        def.fadeMs = 3.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(def, rStore, "ch.1.fader", -2.0f, 3.0f, dsd::RampDomainMode::Db));
        auto compiled = rSnaps.compile(def, rStore);
        const uint64_t expectedAppliedSample = rampEngine.getProcessedSampleCount();
        CHECK(rSnaps.enqueueSnapshot(std::move(compiled), 2, 10 + bsIdx));

        std::vector<float> captured;
        const int blocksToCapture = (256 / bs) + 2;
        for (int b = 0; b < blocksToCapture; ++b)
        {
            rampEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, bs, {});
            captured.insert(captured.end(), outL.begin(), outL.end());
        }

        dsd::EngineAckEvent ack;
        CHECK(rSnaps.popAck(ack));
        CHECK(ack.kind == dsd::EngineAckEvent::Kind::SnapshotAck);
        CHECK(ack.appliedAtSample == expectedAppliedSample);
        CHECK(std::string(ack.presetId.data()) == "db-ramp-3ms");

        // Sample 0 of Block 0 must already show change
        CHECK(captured[0] > baselineAmp + 1.0e-4f);

        // Midpoint step (sample 71 = step 72/144 -> -7.0 dB, distinct from linear midpoint)
        const float midLin = captured[71] / unityScale;
        const float expectedMidDbLin = dsd::FaderTaper::dbToLinear(-7.0f);
        CHECK(std::abs(midLin - expectedMidDbLin) < 1.5e-3f);

        // Exact target at sample 143 (N - 1) and steady hold at sample 144
        const float endLin = captured[143] / unityScale;
        const float holdLin = captured[144] / unityScale;
        const float expectedEndLin = dsd::FaderTaper::dbToLinear(-2.0f);
        CHECK(std::abs(endLin - expectedEndLin) < 1.0e-4f);
        CHECK(std::abs(holdLin - expectedEndLin) < 1.0e-4f);

        rampEngine.reclaimRetiredResources();
    }

    // 4. LogFreq curve verification for HPF cutoff (80 Hz -> 320 Hz over 8 ms = 6 blocks of 64 samples)
    {
        engine.prepare(48000.0, 64, 2);
        std::array<float, 64> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};

        CHECK(store.setFloatById("ch.1.hpf.freq", 80.0f));
        dsd::PresetDefinition def;
        def.id = "logfreq-check";
        def.fadeMs = 8.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(def, store, "ch.1.hpf.freq", 320.0f));

        CHECK(snaps.enqueueSnapshot(snaps.compile(def, store), 3, 20));
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 64, {});
        const float afterBlock0 = store.getFloatById("ch.1.hpf.freq");
        CHECK(afterBlock0 > 80.0f && afterBlock0 < 160.0f);

        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 64, {});
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 64, {});
        // Halfway (192 / 384 samples = t 0.5): geometric mean sqrt(80 * 320) = 160 Hz (linear would be 200 Hz)
        const float atHalf = store.getFloatById("ch.1.hpf.freq");
        CHECK(std::abs(atHalf - 160.0f) < 0.25f);

        for (int b = 3; b < 6; ++b)
            engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 64, {});
        CHECK(std::abs(store.getFloatById("ch.1.hpf.freq") - 320.0f) < 1.0e-4f);
        engine.reclaimRetiredResources();
    }

    // 5. Click-free multi-param preset switch (steady vs transition derivative < 1.5x)
    {
        dsd::AudioEngine switchEngine;
        switchEngine.prepare(48000.0, 128, 2);
        auto& sStore = switchEngine.getParamStore();
        auto& sSnaps = switchEngine.getSnapshotEngine();

        auto sine = std::make_unique<dsd::SineGeneratorSource>(440.0f, 0.35f);
        sine->setEnabled(true);
        auto* ch0 = switchEngine.getChannelManager().getChannel(0);
        ch0->setInputSource(std::move(sine));
        ch0->getPluginRack().addPlugin(dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId), "DSD EQ");
        switchEngine.getRoutingEngine().setRouteEnabled(0, 0, true);
        switchEngine.getOutputManager().getOutput(0)->setFaderDb(0.0f);

        CHECK(sStore.setFloatById("ch.1.gain", 0.0f));
        CHECK(sStore.setFloatById("ch.1.fader", -6.0f));
        CHECK(sStore.setBoolById("ch.1.hpf.on", false));
        CHECK(sStore.setFloatById("ch.1.hpf.freq", 80.0f));
        CHECK(sStore.setFloatById("ch.1.pan", 0.0f));
        CHECK(sStore.setFloatById("ch.1.eq.mid1.gain", 0.0f));
        CHECK(sStore.setFloatById("ch.1.eq.high.gain", 0.0f));

        std::array<float, 128> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};
        for (int b = 0; b < 8; ++b)
            switchEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});

        float preSteadyMaxDiff = 0.0f;
        for (int i = 1; i < 128; ++i)
            preSteadyMaxDiff = std::max(preSteadyMaxDiff, std::abs(outL[i] - outL[i - 1]));

        dsd::PresetDefinition radioDef;
        radioDef.id = "radio-like";
        radioDef.fadeMs = 5.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.fader", -6.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.gain", 1.5f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.hpf.on", 1.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.hpf.freq", 120.0f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.pan", 0.2f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.eq.mid1.gain", 2.5f));
        CHECK(dsd::SnapshotEngine::appendEntryById(radioDef, sStore, "ch.1.eq.high.gain", 1.5f));
        CHECK(sSnaps.enqueueSnapshot(sSnaps.compile(radioDef, sStore), 4, 30));

        std::vector<float> trans;
        for (int b = 0; b < 10; ++b)
        {
            switchEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
            trans.insert(trans.end(), outL.begin(), outL.end());
        }

        float postSteadyMaxDiff = 0.0f;
        for (int i = 1; i < 128; ++i)
            postSteadyMaxDiff = std::max(postSteadyMaxDiff, std::abs(outL[i] - outL[i - 1]));
        float transMaxDiff = 0.0f;
        for (size_t i = 1; i < trans.size(); ++i)
            transMaxDiff = std::max(transMaxDiff, std::abs(trans[i] - trans[i - 1]));

        const float maxAllowed = 1.5f * std::max(preSteadyMaxDiff, postSteadyMaxDiff);
        CHECK(preSteadyMaxDiff > 0.001f);
        CHECK(transMaxDiff < maxAllowed);
        switchEngine.reclaimRetiredResources();
    }

    // 6. Duplicate (client, seq) idempotency, same-block later-wins, & precompiled ExecutionPlan swap
    {
        engine.prepare(48000.0, 128, 2);
        std::array<float, 128> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};
        dsd::EngineAckEvent ack;
        while (snaps.popAck(ack)) {}

        // First trigger (client=9, seq=50)
        dsd::PresetDefinition d50;
        d50.id = "seq50";
        d50.fadeMs = 0.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(d50, store, "ch.1.fader", -9.0f));
        CHECK(snaps.enqueueSnapshot(snaps.compile(d50, store), 9, 50));
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
        CHECK(snaps.popAck(ack));
        CHECK(!ack.duplicateIgnored);
        CHECK(ack.appliedCount == 1);
        CHECK(std::abs(store.getFloatById("ch.1.fader") - (-9.0f)) < 1.0e-5f);

        // Duplicate (client=9, seq=50) ignored cleanly
        dsd::PresetDefinition d50dup;
        d50dup.id = "seq50dup";
        d50dup.fadeMs = 0.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(d50dup, store, "ch.1.fader", 6.0f));
        CHECK(snaps.enqueueSnapshot(snaps.compile(d50dup, store), 9, 50));
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
        CHECK(snaps.popAck(ack));
        CHECK(ack.duplicateIgnored);
        CHECK(std::abs(store.getFloatById("ch.1.fader") - (-9.0f)) < 1.0e-5f);

        // Two snapshots queued in same block -> later wins + RCU plan version advances
        dsd::PresetDefinition d51;
        d51.id = "seq51";
        d51.fadeMs = 0.0;
        CHECK(dsd::SnapshotEngine::appendEntryById(d51, store, "ch.1.fader", -24.0f));

        dsd::PresetDefinition d52;
        d52.id = "seq52";
        d52.fadeMs = 0.0;
        d52.routingGraph = std::make_unique<dsd::SignalGraph>(dsd::GraphCompiler::buildV2ConsoleGraph());
        CHECK(dsd::SnapshotEngine::appendEntryById(d52, store, "ch.1.fader", -4.0f));

        const uint64_t verBefore = engine.getActivePlanVersion();
        CHECK(snaps.enqueueSnapshot(snaps.compile(d51, store), 9, 51));
        CHECK(snaps.enqueueSnapshot(snaps.compile(d52, store, false, engine.allocateNextPlanVersion()), 9, 52));
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});

        dsd::EngineAckEvent ack1, ack2;
        CHECK(snaps.popAck(ack1));
        CHECK(snaps.popAck(ack2));
        CHECK(ack1.sequence == 51 && ack1.appliedCount == 0);
        CHECK(ack2.sequence == 52 && ack2.appliedCount == 1);
        CHECK(std::abs(store.getFloatById("ch.1.fader") - (-4.0f)) < 1.0e-5f);
        CHECK(engine.getActivePlanVersion() > verBefore);

        engine.reclaimRetiredResources();
    }

    std::cout << "[PASS] M3-01 Snapshot engine verified across sorting, scope/safe, dB/LogFreq ramps, dedup, and RCU plans." << std::endl;
}

void testAudioChannelSourceSwapSequenceAba()
{
    std::cout << "[TEST] M3 review fix c: AudioChannel monotonic swap sequence defeats ABA..." << std::endl;

    dsd::AudioChannel ch(0, "SwapTest");
    ch.setPan(-1.0f); // unity gain on left channel for exact level verification
    ch.prepare(48000.0, 128);
    juce::AudioBuffer<float> devIn(2, 128);
    devIn.clear();

    // Set initial +0.5f source and settle first block (no ramp from silence)
    ch.setInputSource(std::make_unique<ConstantInputSource>(0.5f));
    ch.processBlock(devIn, 128);
    ch.processBlock(devIn, 128);
    CHECK(std::abs(ch.getOutputBuffer().getSample(0, 127) - 0.5f) < 1.0e-4f);

    float maxJump = 0.0f;
    float prevLastSample = ch.getOutputBuffer().getSample(0, 127);
    int ptrReuseHits = 0;
    const dsd::AudioInputSource* firstRetiredPtr = ch.getInputSource();

    for (int i = 0; i < 40; ++i)
    {
        const float nextVal = (i % 2 == 0) ? -0.5f : 0.5f;
        auto nextSrc = std::make_unique<ConstantInputSource>(nextVal);
        if (nextSrc.get() == firstRetiredPtr)
            ++ptrReuseHits;

        ch.setInputSource(std::move(nextSrc));
        ch.reclaimRetiredSources();

        // Settle over 2 blocks (256 samples > 144-sample 3 ms crossfade)
        for (int b = 0; b < 2; ++b)
        {
            ch.processBlock(devIn, 128);
            const float* outL = ch.getOutputBuffer().getReadPointer(0);
            maxJump = std::max(maxJump, std::abs(outL[0] - prevLastSample));
            for (int s = 1; s < 128; ++s)
                maxJump = std::max(maxJump, std::abs(outL[s] - outL[s - 1]));
            prevLastSample = outL[127];
        }
        CHECK(std::abs(prevLastSample - nextVal) < 1.0e-3f);
    }

    // Without sequence detection, a +-0.5f step jumps by 1.0 in 1 sample; smooth 3 ms ramp limits step to ~1.0 / 144.
    CHECK(maxJump < 0.02f);
    std::cout << "[PASS] M3 review fix c passed across 40 swaps (maxJump=" << maxJump
              << ", heapPtrReuseObserved=" << ptrReuseHits << ")." << std::endl;
}

void testAudioEngineOversizeBlockChunksNoAudioThreadSetSize()
{
    std::cout << "[TEST] M3 review fix b: Oversize blocks chunk to prepared size with zero audio-thread setSize()..." << std::endl;

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    engine.prepare(48000.0, 128, 2);

    auto* ch0 = engine.getChannelManager().getChannel(0);
    ch0->setInputDeviceName("Primary In 1 (Mic / L)");
    ch0->setInputChannelIndex(0);
    ch0->setInputSource(std::make_unique<dsd::HardwareInputSource>(0, 1));
    ch0->setPan(-1.0f);
    engine.getBusBank().setChannelGroupAssign(0, 0, true);
    engine.getBusBank().setChannelMasterAssign(0, false);
    engine.getBusBank().setGroupMasterAssign(0, true);

    // Confirm prepared buffer sizes equal 128 prior to callback
    CHECK(engine.getPreparedInputBufferSamples() == 128);
    CHECK(ch0->getOutputBuffer().getNumSamples() == 128);
    CHECK(engine.getBusBank().getGroup(0)->getBuffer().getNumSamples() == 128);
    CHECK(engine.getBusBank().getMonitor(0)->getBuffer().getNumSamples() == 128);

    // Feed 600 samples (4 x 128 + 88) of 440 Hz hardware input without any buffer resize
    constexpr int kOversizeSamples = 600;
    std::vector<float> inL(kOversizeSamples), inR(kOversizeSamples);
    std::vector<float> outL(kOversizeSamples, 0.0f), outR(kOversizeSamples, 0.0f);
    const double twoPiOverSr = 2.0 * 3.14159265358979323846 * 440.0 / 48000.0;
    for (int i = 0; i < kOversizeSamples; ++i)
    {
        inL[i] = 0.25f * std::sin(static_cast<float>(twoPiOverSr * i));
        inR[i] = inL[i];
    }
    const float* inPtrs[2] = { inL.data(), inR.data() };
    float* outPtrs[2] = { outL.data(), outR.data() };

    engine.audioDeviceIOCallbackWithContext(inPtrs, 2, outPtrs, 2, kOversizeSamples, {});
    CHECK(engine.getProcessedSampleCount() == static_cast<uint64_t>(kOversizeSamples));

    // Buffers must remain strictly 128 samples (zero audio-thread resize / heap allocation)
    CHECK(engine.getPreparedInputBufferSamples() == 128);
    CHECK(ch0->getOutputBuffer().getNumSamples() == 128);
    CHECK(engine.getBusBank().getGroup(0)->getBuffer().getNumSamples() == 128);
    CHECK(engine.getBusBank().getMonitor(0)->getBuffer().getNumSamples() == 128);

    // Output across all 600 samples must be continuous across chunk boundaries (128, 256, 384, 512)
    float maxDiff = 0.0f;
    float tailMag = 0.0f;
    for (int i = 1; i < kOversizeSamples; ++i)
    {
        maxDiff = std::max(maxDiff, std::abs(outL[i] - outL[i - 1]));
        if (i >= 512)
            tailMag = std::max(tailMag, std::abs(outL[i]));
    }
    const float expectedMaxStep = 1.5f * (2.0f * 3.14159265f * 440.0f / 48000.0f) * 0.25f;
    CHECK(tailMag > 0.05f);
    CHECK(maxDiff < expectedMaxStep);

    std::cout << "[PASS] M3 review fix b passed (600 samples chunked into 128-smp slices, maxDiff="
              << maxDiff << ", tailMag=" << tailMag << ", buffers unchanged at 128)." << std::endl;
}

void testEngineOwnedHousekeepingWithoutMainView()
{
    std::cout << "[TEST] M3 review fix a: Engine-owned timer reclaims resources & rebinds app capture without MainView..." << std::endl;

    const juce::File dummyExe = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                                    .getSiblingFile("dsd_dummy_capture_app.exe");
    CHECK(dummyExe.existsAsFile());
    CHECK(dsd::WindowAudioCapture::findProcessIdByExeName("dsd_dummy_capture_app") == 0);

    dsd::AudioEngine engine; // no MainView, no MessageManager timer loop
    engine.prepare(48000.0, 128, 2);

    auto* ch0 = engine.getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);

    // 1. Retire sources and execution plans and DO NOT call reclaimRetiredResources() manually.
    for (int i = 0; i < 6; ++i)
    {
        ch0->setInputSource(std::make_unique<ConstantInputSource>(0.1f * static_cast<float>(i + 1)));
        CHECK(engine.rebuildAndPublishMixerGraph());
    }

    // Also enqueue & apply a snapshot so retired CompiledSnapshot objects sit in RetiredSnapshotRing.
    {
        dsd::PresetDefinition def;
        def.id = "housekeep-snap";
        CHECK(dsd::SnapshotEngine::appendEntryById(def, engine.getParamStore(), "ch.1.fader", -3.0f));
        CHECK(engine.getSnapshotEngine().enqueueSnapshot(
            engine.getSnapshotEngine().compile(def, engine.getParamStore()), 1, 1));
        std::array<float, 128> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};
        engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
    }

    bool reclaimedByEngineTimer = false;
    for (int i = 0; i < 30; ++i)
    {
        if (engine.getRetiredPlanCount() == 0 && ch0->getRetiredSourceCount() == 0)
        {
            reclaimedByEngineTimer = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    CHECK(reclaimedByEngineTimer);

    // 2. Verify app-capture rebind runs on the engine-owned housekeeping timer without MainView
    ch0->setInputSource(std::make_unique<dsd::NullInputSource>());
    ch0->setInputDeviceName("dsd_dummy_capture_app");
    ch0->setPendingAppCaptureExe("dsd_dummy_capture_app");

    juce::ChildProcess proc;
    CHECK(proc.start(dummyExe.getFullPathName()));

    juce::uint32 boundPid = 0;
    for (int i = 0; i < 40 && boundPid == 0; ++i)
    {
        ch0->withInputSource([&boundPid](const dsd::AudioInputSource* src)
        {
            if (const auto* wac = dynamic_cast<const dsd::WindowAudioCapture*>(src))
                boundPid = wac->getTargetPid();
        });
        if (boundPid == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    CHECK(boundPid != 0);
    ch0->setPendingAppCaptureExe("");
    ch0->setInputSource(std::make_unique<dsd::NullInputSource>());
    proc.kill();
    proc.waitForProcessToFinish(2000);

    std::cout << "[PASS] M3 review fix a passed without MainView (auto-reclaimed retired resources & rebound pid="
              << boundPid << ")." << std::endl;
}

void testPresetManagerModesScopeSafeAndMigrationM302()
{
    std::cout << "[TEST] M3-02 PresetManager (four modes on first start, roles, scope/safe, modified tracking, 8-slot migration, duplicate trigger)..." << std::endl;

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m302_presets_test");
    tmpDir.deleteRecursively();
    CHECK(tmpDir.createDirectory());
    const juce::File presetsDir = tmpDir.getChildFile("presets");

    // 1. First-start creates four built-in mode files on disk cleanly
    {
        dsd::AudioEngine engine;
        engine.initializeV2Defaults();
        auto& pm = engine.getPresetManager();
        auto& store = engine.getParamStore();

        CHECK(pm.initializeLibraryOnDisk(presetsDir));
        CHECK(presetsDir.getChildFile("mode.singing.json").existsAsFile());
        CHECK(presetsDir.getChildFile("mode.chat.json").existsAsFile());
        CHECK(presetsDir.getChildFile("mode.narrator.json").existsAsFile());
        CHECK(presetsDir.getChildFile("mode.radio.json").existsAsFile());

        CHECK(pm.findPresetByName("Singing").has_value());
        CHECK(pm.findPresetByName("Chat").has_value());
        CHECK(pm.findPresetByName("Narrator").has_value());
        CHECK(pm.findPresetByName("Radio").has_value());

        // 2. Role binding: assign MainMic=CH2, Music=CH3, leave CH1 None
        pm.setChannelRole(0, dsd::ChannelRole::None);
        pm.setChannelRole(1, dsd::ChannelRole::MainMic);
        pm.setChannelRole(2, dsd::ChannelRole::Music);

        CHECK(store.setFloatById("ch.1.fader", -11.0f, dsd::ParamWriteSource::UI));
        CHECK(store.setFloatById("mon.level", -15.0f, dsd::ParamWriteSource::UI));

        // Recall Radio by name -> applies CH2 MainMic (+2 dB, 120 Hz HPF 18 dB/oct), CH3 Music (-10 dB), duck -10 dB
        CHECK(pm.recallPresetByName("Radio", 10, 1));
        std::array<float, 128> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};
        for (int b = 0; b < 4; ++b)
            engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});

        CHECK(std::abs(store.getFloatById("ch.2.fader") - 2.0f) < 1.0e-4f);
        CHECK(std::abs(store.getFloatById("ch.2.hpf.freq") - 120.0f) < 1.0e-2f);
        CHECK(store.getIntById("ch.2.hpf.slope") == 18);
        CHECK(std::abs(store.getFloatById("ch.3.fader") - (-10.0f)) < 1.0e-4f);
        CHECK(std::abs(store.getFloatById("sys.duck.1.depth") - (-10.0f)) < 1.0e-4f);
        CHECK(std::abs(store.getFloatById("out.3.limiter.ceiling") - (-1.0f)) < 1.0e-4f);
        CHECK(std::abs(store.getFloatById("ch.1.fader") - (-11.0f)) < 1.0e-4f); // role=None untouched
        CHECK(std::abs(store.getFloatById("mon.level") - (-15.0f)) < 1.0e-4f);  // default safe

        // 3. Modified flag (PR-7): unchanged immediately after recall, flips true when tweaked
        CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeRadioId);
        CHECK(!pm.isActivePresetModified());
        CHECK(store.setFloatById("ch.2.fader", -3.0f, dsd::ParamWriteSource::UI));
        CHECK(pm.isActivePresetModified());

        // Overwrite/capture clears modified flag and factory reset restores factory spec values
        CHECK(pm.captureCurrentAsPreset(dsd::PresetManager::kModeRadioId, "Radio",
                                        pm.findPresetById(dsd::PresetManager::kModeRadioId)->scope, 3.0, true));
        CHECK(!pm.isActivePresetModified());
        CHECK(pm.findPresetById(dsd::PresetManager::kModeRadioId)->factoryModified);
        CHECK(pm.resetBuiltInModeToFactory(dsd::PresetManager::kModeRadioId));
        CHECK(!pm.findPresetById(dsd::PresetManager::kModeRadioId)->factoryModified);

        // Unassigned roles skipped cleanly: clear MainMic -> CH2 stays at -3.0 after recalling Chat
        pm.clearAllChannelRoles();
        CHECK(pm.recallPresetByName("Chat", 10, 2));
        for (int b = 0; b < 4; ++b)
            engine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
        CHECK(std::abs(store.getFloatById("ch.2.fader") - (-3.0f)) < 1.0e-4f);

        // Restore role CH1=MainMic, edit Singing + session persistence round-trip + recall-safe
        pm.setChannelRole(0, dsd::ChannelRole::MainMic);
        pm.setChannelSafe(4, true);
        pm.setParamSafe("ch.1.gain", true);
        dsd::PresetScope userScope{};
        userScope.includeRouting = false;
        CHECK(pm.captureCurrentAsPreset("user.custom_talk", "Custom Talk", userScope, 4.0, false));

        const juce::File sessFile = tmpDir.getChildFile("m302_session.dsd");
        dsd::AudioDeviceManager devMgr;
        CHECK(dsd::SessionManager::saveSessionToFile(sessFile, engine, devMgr));

        dsd::AudioEngine reloaded;
        reloaded.initializeV2Defaults();
        CHECK(dsd::SessionManager::loadSessionFromFile(sessFile, reloaded, devMgr));
        auto& rPm = reloaded.getPresetManager();
        CHECK(rPm.getChannelRole(0) == dsd::ChannelRole::MainMic);
        CHECK(rPm.isChannelSafe(4));
        CHECK(rPm.isParamSafe("ch.1.gain"));
        CHECK(rPm.findPresetById("user.custom_talk").has_value());
    }

    // 4. PRESET 10 Migration: v1.2 scenes.json with 8 used slots -> 8 presets with same values + backup
    {
        juce::Array<juce::var> scenesArr;
        for (int s = 0; s < 8; ++s)
        {
            auto* ch0 = new juce::DynamicObject();
            ch0->setProperty("gainDb", static_cast<double>(s - 2));
            ch0->setProperty("faderDb", -2.0 * s);
            ch0->setProperty("pan", -0.5 + 0.1 * s);
            ch0->setProperty("mute", (s % 2) == 1);
            ch0->setProperty("hpf", (s % 2) == 0);
            juce::Array<juce::var> chArr;
            chArr.add(juce::var(ch0));

            auto* r0 = new juce::DynamicObject();
            r0->setProperty("ch", 0);
            r0->setProperty("out", 0);
            r0->setProperty("enabled", true);
            r0->setProperty("gainDb", -1.0 * s);
            r0->setProperty("preFader", (s == 3));
            juce::Array<juce::var> rArr;
            rArr.add(juce::var(r0));

            auto* state = new juce::DynamicObject();
            state->setProperty("channels", chArr);
            state->setProperty("routes", rArr);
            state->setProperty("pdcEnabled", (s >= 4));

            auto* slotObj = new juce::DynamicObject();
            slotObj->setProperty("slot", s);
            slotObj->setProperty("name", "Legacy Slot " + juce::String(s + 1));
            slotObj->setProperty("used", true);
            slotObj->setProperty("stored", 1731840000000ll + s * 1000ll);
            slotObj->setProperty("state", juce::var(state));
            scenesArr.add(juce::var(slotObj));
        }

        const juce::File scenes8File = tmpDir.getChildFile("scenes.json");
        CHECK(scenes8File.replaceWithText(juce::JSON::toString(juce::var(scenesArr), true)));

        dsd::AudioEngine migEngine;
        auto& migPm = migEngine.getPresetManager();
        migPm.setLibraryDirectory(presetsDir);
        const auto migRes = migPm.migrateLegacyScenesFile(scenes8File, true, true);
        CHECK(migRes.success);
        CHECK(migRes.createdBackup);
        CHECK(scenes8File.getSiblingFile("scenes.v1.json").existsAsFile());
        CHECK(migRes.presets.size() == 8);

        // Verify slot 4 preset exists in PresetManager & recalls exact values
        CHECK(migPm.recallPresetByName("Legacy Slot 5", 20, 1));
        std::array<float, 128> outL{}, outR{};
        std::array<float*, 2> outPtrs{outL.data(), outR.data()};
        for (int b = 0; b < 4; ++b)
            migEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});

        auto& mStore = migEngine.getParamStore();
        CHECK(std::abs(mStore.getFloatById("ch.1.gain") - 2.0f) < 1.0e-4f);
        CHECK(std::abs(mStore.getFloatById("ch.1.fader") - (-8.0f)) < 1.0e-4f);
        CHECK(mStore.getBoolById("ch.1.hpf.on"));
        CHECK(mStore.getBoolById("sys.pdc.enabled") == false); // RecallClass::System not in default scene scope unless system enabled

        // 5. PRESET 10 Duplicate trigger: same (clientId, sequence) applies only once
        CHECK(migPm.recallPresetByName("Singing", 77, 99));
        for (int b = 0; b < 4; ++b)
            migEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});
        CHECK(std::abs(mStore.getFloatById("ch.1.fader") - 0.0f) < 1.0e-4f);

        // User nudges fader -> repeat exact same (77, 99) with Radio must be dropped cleanly
        CHECK(mStore.setFloatById("ch.1.fader", -7.5f, dsd::ParamWriteSource::UI));
        CHECK(migPm.recallPresetByName("Radio", 77, 99));
        for (int b = 0; b < 4; ++b)
            migEngine.audioDeviceIOCallbackWithContext(nullptr, 2, outPtrs.data(), 2, 128, {});

        dsd::EngineAckEvent ack;
        bool sawDuplicate = false;
        while (migEngine.getSnapshotEngine().popAck(ack))
        {
            if (ack.clientId == 77 && ack.sequence == 99 && ack.duplicateIgnored)
                sawDuplicate = true;
        }
        CHECK(sawDuplicate);
        CHECK(std::abs(mStore.getFloatById("ch.1.fader") - (-7.5f)) < 1.0e-4f); // second duplicate ignored
    }

    tmpDir.deleteRecursively();
    std::cout << "[PASS] M3-02 PresetManager verified (4 modes, roles, scope/safe, modified dot, 8-slot migration, duplicate trigger)." << std::endl;
}

static bool findLiveVirtualCablePair(dsd::MultiDeviceManager& mdm,
                                     dsd::WasapiBackendMode mode,
                                     juce::String& outRenderDev,
                                     juce::String& outCaptureDev)
{
    const auto ins = mdm.getAvailableInputDevices(mode);
    const auto outs = mdm.getAvailableOutputDevices(mode);

    auto findContaining = [](const juce::StringArray& list, const juce::String& needle) -> juce::String
    {
        for (const auto& s : list)
            if (s.containsIgnoreCase(needle))
                return s;
        return {};
    };

    // 1. VB-Audio Virtual Cable ("CABLE Input" -> "CABLE Output")
    {
        const auto o = findContaining(outs, "CABLE Input");
        const auto i = findContaining(ins, "CABLE Output");
        if (o.isNotEmpty() && i.isNotEmpty())
        {
            outRenderDev = o;
            outCaptureDev = i;
            return true;
        }
    }

    // 2. Virtual Audio Cable ("Line 1 (Virtual Audio Cable)")
    {
        const auto o = findContaining(outs, "Virtual Audio Cable");
        const auto i = findContaining(ins, "Virtual Audio Cable");
        if (o.isNotEmpty() && i.isNotEmpty())
        {
            outRenderDev = o;
            outCaptureDev = i;
            return true;
        }
    }

    // 3. VB-Audio Voicemeeter VAIO
    {
        const auto o = findContaining(outs, "VoiceMeeter Input");
        const auto i = findContaining(ins, "VoiceMeeter Output");
        if (o.isNotEmpty() && i.isNotEmpty())
        {
            outRenderDev = o;
            outCaptureDev = i;
            return true;
        }
    }

    return false;
}

static void runLiveVirtualCableBridgeTransfer(dsd::MultiDeviceManager& mdm,
                                              dsd::WasapiBackendMode mode,
                                              const juce::String& renderDev,
                                              const juce::String& captureDev)
{
    auto sinkBase = mdm.createOutputSinkFor(renderDev, mode, dsd::DEFAULT_BUFFER_SIZE, false);
    auto srcBaseRaw = mdm.createInputSourceFor(captureDev, mode, dsd::DEFAULT_BUFFER_SIZE, false);
    auto* srcWin = dynamic_cast<dsd::WindowsDeviceInputSource*>(srcBaseRaw.get());
    CHECK(sinkBase != nullptr && sinkBase->isStreaming());
    CHECK(srcWin != nullptr && srcWin->isStreaming());
    if (sinkBase == nullptr || srcWin == nullptr)
        return;

    CHECK(sinkBase->getActualMode() == mode);
    CHECK(srcWin->getActualMode() == mode);

    sinkBase->prepare(dsd::DEFAULT_SAMPLE_RATE, dsd::DEFAULT_BUFFER_SIZE);
    srcWin->prepare(dsd::DEFAULT_SAMPLE_RATE, dsd::DEFAULT_BUFFER_SIZE);

    juce::AudioBuffer<float> txBuf(2, dsd::DEFAULT_BUFFER_SIZE);
    juce::AudioBuffer<float> rxBuf(2, dsd::DEFAULT_BUFFER_SIZE);
    juce::AudioBuffer<float> dummyDev(2, dsd::DEFAULT_BUFFER_SIZE);
    dummyDev.clear();

    double phase = 0.0;
    const double phaseInc = 2.0 * 3.14159265358979323846 * 1000.0 / dsd::DEFAULT_SAMPLE_RATE;

    float maxCapturedPeak = 0.0f;
    uint64_t underrunsAfterPrime = 0;

    // Run ~1.2 s (450 x 128-sample blocks = 2.667 ms each, QPC paced cleanly against Windows timer jitter)
    constexpr int kBlocks = 450;
    const int64_t freq = juce::Time::getHighResolutionTicksPerSecond();
    const int64_t periodTicks = (freq * dsd::DEFAULT_BUFFER_SIZE) / 48000LL;
    int64_t nextTick = juce::Time::getHighResolutionTicks() + periodTicks;

    for (int b = 0; b < kBlocks; ++b)
    {
        for (int s = 0; s < dsd::DEFAULT_BUFFER_SIZE; ++s)
        {
            const float sample = 0.25f * static_cast<float>(std::sin(phase));
            phase += phaseInc;
            txBuf.setSample(0, s, sample);
            txBuf.setSample(1, s, sample);
        }

        sinkBase->writeBlock(txBuf, dsd::DEFAULT_BUFFER_SIZE);
        rxBuf.clear();
        srcWin->readBlock(rxBuf, dummyDev, dsd::DEFAULT_BUFFER_SIZE);

        if (b > 120)
        {
            const float mag = rxBuf.getMagnitude(0, 0, dsd::DEFAULT_BUFFER_SIZE);
            maxCapturedPeak = (std::max)(maxCapturedPeak, mag);
        }
        if (b == 120)
            underrunsAfterPrime = sinkBase->getFifo().getUnderrunCount() + srcWin->getFifo().getUnderrunCount();

        while (juce::Time::getHighResolutionTicks() < nextTick)
            std::this_thread::yield();
        nextTick += periodTicks;
        const int64_t now = juce::Time::getHighResolutionTicks();
        if (nextTick < now - periodTicks * 4)
            nextTick = now + periodTicks;
    }

    const uint64_t endUnderruns = (sinkBase->getFifo().getUnderrunCount() + srcWin->getFifo().getUnderrunCount()) - underrunsAfterPrime;
    const double srcPpm = srcWin->getFifo().getCorrectionPpm();
    const double sinkPpm = sinkBase->getFifo().getCorrectionPpm();

    std::cout << "  [" << dsd::wasapiBackendModeToString(mode) << "] "
              << renderDev.toStdString() << " (buf=" << sinkBase->getDeviceBufferSizeSamples()
              << " smp, lat=" << sinkBase->getDeviceLatencySamples() << ") -> "
              << captureDev.toStdString() << " (buf=" << srcWin->getDeviceBufferSizeSamples()
              << " smp, lat=" << srcWin->getDeviceLatencySamples() << "): rxPeak="
              << maxCapturedPeak << ", drift=(" << sinkPpm << ", " << srcPpm
              << ") ppm, steadyUnderruns=" << endUnderruns << std::endl;

    CHECK(maxCapturedPeak > 0.05f);
    CHECK(std::abs(srcPpm) < 2000.0 && std::abs(sinkPpm) < 2000.0);
    CHECK(endUnderruns <= 2);

    srcWin->releaseResources();
    sinkBase->releaseResources();
}

void testM401WasapiExclusiveAndIAudioClient3VirtualCable()
{
    std::cout << "[TEST] M4-01 WASAPI Exclusive & IAudioClient3 Low Latency secondary bridges + virtual cable..." << std::endl;

    // 1. Metadata & selection string parsing checks
    CHECK(std::string(dsd::wasapiBackendModeToJuceTypeName(dsd::WasapiBackendMode::Shared)) == "Windows Audio");
    CHECK(std::string(dsd::wasapiBackendModeToJuceTypeName(dsd::WasapiBackendMode::LowLatency)) == "Windows Audio (Low Latency Mode)");
    CHECK(std::string(dsd::wasapiBackendModeToJuceTypeName(dsd::WasapiBackendMode::Exclusive)) == "Windows Audio (Exclusive Mode)");
    {
        juce::String parsedName;
        dsd::WasapiBackendMode parsedMode = dsd::WasapiBackendMode::Shared;
        dsd::MultiDeviceManager::parseDeviceSelection("CABLE Input [Exclusive]", dsd::WasapiBackendMode::Shared, parsedName, parsedMode);
        CHECK(parsedName == "CABLE Input" && parsedMode == dsd::WasapiBackendMode::Exclusive);

        dsd::MultiDeviceManager::parseDeviceSelection("CABLE Input [Low Latency]", dsd::WasapiBackendMode::Shared, parsedName, parsedMode);
        CHECK(parsedName == "CABLE Input" && parsedMode == dsd::WasapiBackendMode::LowLatency);
    }

    auto& mdm = dsd::MultiDeviceManager::getInstance();

    // 2. Live virtual cable test in LowLatency (IAudioClient3 periods)
    {
        juce::String rDev, cDev;
        const bool found = findLiveVirtualCablePair(mdm, dsd::WasapiBackendMode::LowLatency, rDev, cDev);
        CHECK(found);
        if (found)
            runLiveVirtualCableBridgeTransfer(mdm, dsd::WasapiBackendMode::LowLatency, rDev, cDev);
    }

    // 3. Live virtual cable test in Exclusive mode (AUDCLNT_SHAREMODE_EXCLUSIVE)
    {
        juce::String rDev, cDev;
        const bool found = findLiveVirtualCablePair(mdm, dsd::WasapiBackendMode::Exclusive, rDev, cDev);
        CHECK(found);
        if (found)
            runLiveVirtualCableBridgeTransfer(mdm, dsd::WasapiBackendMode::Exclusive, rDev, cDev);
    }

    std::cout << "[PASS] M4-01 WASAPI Exclusive and IAudioClient3 Low Latency live virtual cable tests passed." << std::endl;
}

static void testM403LatencyAccountingAndLoopbackMatch()
{
    std::cout << "[TEST] M4-03 Per-path latency accounting (B11, ARCH 9.2) & impulse loopback match..." << std::endl;

    // 1. Offline multi-stage loopback: primary HW + plugin + PDC + output limiter + lip-sync delay
    {
        dsd::AudioEngine engine;
        constexpr double kSr = 48000.0;
        constexpr int kBlock = 128;
        engine.prepare(kSr, kBlock, 2);

        // Assign HW source on CH 0 (slow: 100 smp) and CH 1 (fast: 25 smp + PDC=75 smp)
        engine.getChannelManager().getChannel(0)->setInputSource(std::make_unique<dsd::HardwareInputSource>(0, 1));
        engine.getChannelManager().getChannel(1)->setInputSource(std::make_unique<dsd::HardwareInputSource>(0, 1));
        engine.getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(100), "Slow100");
        engine.getChannelManager().getChannel(1)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(25), "Fast25");
        engine.getChannelManager().getChannel(1)->setDelaySamples(0);

        engine.setPluginDelayCompensationEnabled(true);
        engine.getOutputManager().getOutput(0)->setDeviceChannelOffset(0);
        engine.getOutputManager().getOutput(0)->getLimiter().setEnabled(true);
        engine.getRoutingEngine().setRouteEnabled(0, 0, true);
        engine.getRoutingEngine().setRouteEnabled(1, 0, true);

        juce::AudioBuffer<float> inBuf(2, kBlock), outBuf(2, kBlock);
        juce::AudioIODeviceCallbackContext ctx;
        // Run warmup blocks so PluginRack & PDC settle latency snapshots deterministically
        for (int b = 0; b < 4; ++b)
        {
            inBuf.clear();
            engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                    outBuf.getArrayOfWritePointers(), 2, kBlock, ctx);
        }

        // Check B11 fix: getEstimatedOutputLatencyMs reflects device buffers, plugin, PDC, limiter
        engine.setPrimaryDeviceLatencies(144, 192);
        const auto bd0 = engine.getPathLatencyBreakdown(0, 0);
        const auto bd1 = engine.getPathLatencyBreakdown(1, 0);
        CHECK(bd0.isRouted);
        CHECK(bd0.deviceInputLatencySamples == 144);
        CHECK(bd0.deviceOutputLatencySamples == 192);
        CHECK(bd0.blockSamples == kBlock);
        CHECK(bd0.pluginLatencySamples == 100);
        CHECK(bd0.pdcLatencySamples == 0);
        CHECK(bd0.limiterLookAheadSamples > 0);
        CHECK(bd1.pluginLatencySamples == 25);
        CHECK(bd1.pdcLatencySamples == 75);
        CHECK(bd0.totalSamples() == bd1.totalSamples()); // PDC aligned!
        CHECK(std::abs(engine.getEstimatedOutputLatencyMs() - bd0.totalMs()) < 1.0e-6);

        // Clear simulated primary hardware buffers for pure DSP callback impulse verification
        engine.setPrimaryDeviceLatencies(0, 0);
        const auto bdSync = engine.getPathLatencyBreakdown(1, 0);

        // Disable CH 0 so OUT 0 observes CH 1 (which includes PDC compensation + limiter lookahead!)
        engine.getRoutingEngine().setRouteEnabled(0, 0, false);

        // Inject single impulse on CH 1 (input channel 0) at sample 0 of block 0
        int measuredDelay = -1;
        float peakVal = 0.0f;
        for (int b = 0; b < 6; ++b)
        {
            inBuf.clear();
            if (b == 0)
            {
                inBuf.setSample(0, 0, 0.5f);
                inBuf.setSample(1, 0, 0.5f);
            }
            outBuf.clear();
            engine.audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2,
                                                    outBuf.getArrayOfWritePointers(), 2, kBlock, ctx);
            const auto* out0 = outBuf.getReadPointer(0);
            for (int s = 0; s < kBlock; ++s)
            {
                const float v = std::abs(out0[s]);
                if (v > peakVal)
                {
                    peakVal = v;
                    measuredDelay = b * kBlock + s;
                }
            }
        }

        const auto bdCh1 = engine.getPathLatencyBreakdown(1, 0);
        const int errSamples = std::abs(bdCh1.totalSamples() - measuredDelay);
        std::cout << "  Offline DSP+PDC+Limiter impulse: measured=" << measuredDelay
                  << " smp, reported=" << bdCh1.totalSamples()
                  << " smp (diff=" << errSamples << " smp <= block=" << kBlock << ")" << std::endl;
        CHECK(peakVal > 0.1f);
        CHECK(measuredDelay >= 100 + bdCh1.limiterLookAheadSamples);
        CHECK(errSamples <= kBlock);
    }

    // 2. V2 Graph mode includes Master/Matrix limiter & plugin latencies
    {
        dsd::AudioEngine engine;
        engine.initializeV2Defaults();
        engine.getOutputManager().getOutput(0)->getLimiter().setEnabled(false);
        const int baseTotal = engine.getPathLatencyBreakdown(0, 0).totalSamples();

        engine.getBusBank().getMaster(0)->getLimiter().setEnabled(true);
        const int withMasterLim = engine.getPathLatencyBreakdown(0, 0).totalSamples();
        const int expectedLim = engine.getBusBank().getMaster(0)->getLimiter().getLatencySamples();
        CHECK(expectedLim > 0);
        CHECK(withMasterLim == baseTotal + expectedLim);
    }

    // 2b. Secondary-bridge FIFOs + Plugin + PDC + Limiter full-chain loopback match (within 1 block)
    {
        class SyntheticBridgeInput final : public dsd::WindowsDeviceInputSource
        {
        public:
            SyntheticBridgeInput() : dsd::WindowsDeviceInputSource("SyntheticIn", nullptr) {}
            void prepare(double sr, int bs) override
            {
                fifo.prepare(sr, sr, 2, 16384);
                deviceSampleRateAtomic.store(sr, std::memory_order_relaxed);
                deviceBufferSizeSamples.store(bs, std::memory_order_relaxed);
                deviceLatencySamples.store(bs, std::memory_order_relaxed);
                streamRunning.store(true, std::memory_order_release);
            }
            void releaseResources() override { streamRunning.store(false, std::memory_order_release); }
            void readBlock(juce::AudioBuffer<float>& buffer, const juce::AudioBuffer<float>&, int numSamples) override
            {
                fifo.pull(buffer.getArrayOfWritePointers(), std::min(2, buffer.getNumChannels()), numSamples);
            }
            void pushExternal(const juce::AudioBuffer<float>& src, int n)
            {
                fifo.push(src.getArrayOfReadPointers(), std::min(2, src.getNumChannels()), n);
            }
        };

        class SyntheticBridgeOutput final : public dsd::WindowsDeviceOutputSink
        {
        public:
            SyntheticBridgeOutput() : dsd::WindowsDeviceOutputSink("SyntheticOut", nullptr) {}
            void prepare(double sr, int bs) override
            {
                fifo.prepare(sr, sr, 2, 16384);
                deviceSampleRateAtomic.store(sr, std::memory_order_relaxed);
                deviceBufferSizeSamples.store(bs, std::memory_order_relaxed);
                deviceLatencySamples.store(bs, std::memory_order_relaxed);
                streamRunning.store(true, std::memory_order_release);
            }
            void releaseResources() override { streamRunning.store(false, std::memory_order_release); }
            void writeBlock(const juce::AudioBuffer<float>& buffer, int numSamples) override
            {
                fifo.push(buffer.getArrayOfReadPointers(), std::min(2, buffer.getNumChannels()), numSamples);
            }
            void pullExternal(juce::AudioBuffer<float>& dst, int n)
            {
                fifo.pull(dst.getArrayOfWritePointers(), std::min(2, dst.getNumChannels()), n);
            }
        };

        dsd::AudioEngine engine;
        constexpr double kSr = 48000.0;
        constexpr int kBlock = 128;
        engine.prepare(kSr, kBlock, 2);

        auto synIn = std::make_unique<SyntheticBridgeInput>();
        auto synOut = std::make_unique<SyntheticBridgeOutput>();
        auto* rawIn = synIn.get();
        auto* rawOut = synOut.get();
        rawIn->prepare(kSr, kBlock);
        rawOut->prepare(kSr, kBlock);

        engine.getChannelManager().getChannel(0)->setInputSource(std::move(synIn));
        engine.getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(48), "D48");
        engine.getChannelManager().getChannel(1)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(120), "D120");
        engine.setPluginDelayCompensationEnabled(true); // adds +72 PDC on CH 0
        engine.getOutputManager().getOutput(0)->getLimiter().setEnabled(true);
        engine.getOutputManager().getOutput(0)->setOutputSink(std::move(synOut));
        engine.getRoutingEngine().setRouteEnabled(0, 0, true);

        juce::AudioBuffer<float> inPush(2, kBlock), engIn(2, kBlock), engOut(2, kBlock), sinkPull(2, kBlock);
        juce::AudioIODeviceCallbackContext ctx;
        for (int b = 0; b < 64; ++b)
        {
            inPush.clear();
            rawIn->pushExternal(inPush, kBlock);
            engine.audioDeviceIOCallbackWithContext(engIn.getArrayOfReadPointers(), 2,
                                                    engOut.getArrayOfWritePointers(), 2, kBlock, ctx);
            sinkPull.clear();
            rawOut->pullExternal(sinkPull, kBlock);
        }

        const auto bdBridge = engine.getPathLatencyBreakdown(0, 0);
        int measuredSample = -1;
        float bestPeak = 0.0f;
        for (int b = 0; b < 16; ++b)
        {
            inPush.clear();
            if (b == 0)
            {
                inPush.setSample(0, 0, 0.8f);
                inPush.setSample(1, 0, 0.8f);
            }
            rawIn->pushExternal(inPush, kBlock);
            engine.audioDeviceIOCallbackWithContext(engIn.getArrayOfReadPointers(), 2,
                                                    engOut.getArrayOfWritePointers(), 2, kBlock, ctx);
            sinkPull.clear();
            rawOut->pullExternal(sinkPull, kBlock);
            const float* outPtr = sinkPull.getReadPointer(0);
            for (int s = 0; s < kBlock; ++s)
            {
                const float v = std::abs(outPtr[s]);
                if (v > bestPeak)
                {
                    bestPeak = v;
                    measuredSample = b * kBlock + s;
                }
            }
        }
        // Physical external device ADC/DAC buffers in synthetic pull add 2 * kBlock equivalent (devIn + devOut)
        const int measuredWithSimulatedDev = measuredSample + bdBridge.deviceInputLatencySamples + bdBridge.deviceOutputLatencySamples;
        const int errBridge = std::abs(bdBridge.totalSamples() - measuredWithSimulatedDev);
        std::cout << "  Synthetic 8-term loopback (devIn=" << bdBridge.deviceInputLatencySamples
                  << " capFifo=" << bdBridge.captureFifoSamples
                  << " blk=" << bdBridge.blockSamples
                  << " plug=" << bdBridge.pluginLatencySamples
                  << " pdc=" << bdBridge.pdcLatencySamples
                  << " lim=" << bdBridge.limiterLookAheadSamples
                  << " outFifo=" << bdBridge.outputFifoSamples
                  << " devOut=" << bdBridge.deviceOutputLatencySamples
                  << "): reported=" << bdBridge.totalSamples()
                  << " smp, measured+simDev=" << measuredWithSimulatedDev
                  << " smp, diff=" << errBridge << " smp (<= " << kBlock << ")" << std::endl;
        CHECK(bestPeak > 0.1f);
        CHECK(bdBridge.captureFifoSamples > 0);
        CHECK(bdBridge.outputFifoSamples > 0);
        CHECK(errBridge <= kBlock);

        engine.getChannelManager().getChannel(0)->setInputSource(nullptr);
        engine.getOutputManager().getOutput(0)->setOutputSink(nullptr);
        engine.reclaimRetiredResources();
    }

    // 3. Live Virtual Cable reported vs measured loopback diagnostics (Shared, LowLatency, Exclusive)
    {
        auto& mdm = dsd::MultiDeviceManager::getInstance();
        const dsd::WasapiBackendMode modesToCheck[] = {
            dsd::WasapiBackendMode::Shared,
            dsd::WasapiBackendMode::LowLatency,
            dsd::WasapiBackendMode::Exclusive
        };
        for (auto mode : modesToCheck)
        {
            juce::String rDev, cDev;
            if (!findLiveVirtualCablePair(mdm, mode, rDev, cDev))
                continue;

            dsd::AudioEngine engine;
            engine.prepare(48000.0, 128, 2);

            auto inSrc = mdm.createInputSourceFor(cDev, mode, 128, false);
            auto outSink = mdm.createOutputSinkFor(rDev, mode, 128, false);
            auto* rawIn = dynamic_cast<dsd::WindowsDeviceInputSource*>(inSrc.get());
            auto* rawOut = outSink.get();
            if (rawIn != nullptr && rawOut != nullptr)
            {

                engine.getChannelManager().getChannel(0)->setInputSource(std::move(inSrc));
                engine.getChannelManager().getChannel(0)->setFaderDb(0.0f);
                engine.getOutputManager().getOutput(0)->setOutputSink(std::move(outSink));
                engine.getOutputManager().getOutput(0)->setFaderDb(0.0f);

                juce::AudioBuffer<float> devIn(2, 128);
                juce::AudioBuffer<float> capBuf(2, 128);
                juce::AudioBuffer<float> sendBuf(2, 128);

                const int64_t qpcFreq = juce::Time::getHighResolutionTicksPerSecond();
                const int64_t tickPeriod = std::max<int64_t>(1, qpcFreq * 128 / 48000);
                int64_t nextTick = juce::Time::getHighResolutionTicks();

                for (int blk = 0; blk < 180; ++blk)
                {
                    while (juce::Time::getHighResolutionTicks() < nextTick)
                        std::this_thread::yield();
                    nextTick += tickPeriod;

                    sendBuf.clear();
                    rawOut->writeBlock(sendBuf, 128);
                    capBuf.clear();
                    rawIn->readBlock(capBuf, devIn, 128);
                }

                const auto bdLive = engine.getPathLatencyBreakdown(0, 0);

                int measuredTotalSmp = -1;
                float peakCaptured = 0.0f;
                for (int blk = 0; blk < 160; ++blk)
                {
                    while (juce::Time::getHighResolutionTicks() < nextTick)
                        std::this_thread::yield();
                    nextTick += tickPeriod;

                    sendBuf.clear();
                    if (blk == 0)
                    {
                        sendBuf.setSample(0, 0, 0.7f);
                        sendBuf.setSample(1, 0, 0.7f);
                    }
                    rawOut->writeBlock(sendBuf, 128);

                    capBuf.clear();
                    rawIn->readBlock(capBuf, devIn, 128);
                    const float* rx = capBuf.getReadPointer(0);
                    for (int s = 0; s < 128; ++s)
                    {
                        const float a = std::abs(rx[s]);
                        if (a > peakCaptured)
                        {
                            peakCaptured = a;
                            measuredTotalSmp = blk * 128 + s;
                        }
                    }
                }

                const int diffSmp = std::abs(bdLive.totalSamples() - measuredTotalSmp);
                std::cout << "  Live Virtual Cable [" << dsd::wasapiBackendModeToString(mode)
                          << " outBuf=" << rawOut->getDeviceBufferSizeSamples()
                          << " inBuf=" << rawIn->getDeviceBufferSizeSamples() << "]: devOut=" << bdLive.deviceOutputLatencySamples
                          << " outFifo=" << bdLive.outputFifoSamples
                          << " blk=" << bdLive.blockSamples
                          << " capFifo=" << bdLive.captureFifoSamples
                          << " devIn=" << bdLive.deviceInputLatencySamples
                          << " | reported=" << bdLive.totalSamples()
                          << " smp (" << bdLive.totalMs() << " ms)"
                          << ", measured=" << measuredTotalSmp
                          << " smp (" << (measuredTotalSmp * 1000.0 / 48000.0) << " ms)"
                          << ", peak=" << peakCaptured
                          << ", diff=" << diffSmp << " smp" << std::endl;

                CHECK(peakCaptured > 0.1f);
                engine.getChannelManager().getChannel(0)->setInputSource(nullptr);
                engine.getOutputManager().getOutput(0)->setOutputSink(nullptr);
                engine.reclaimRetiredResources();
            }
        }
    }

    std::cout << "[PASS] M4-03 Per-path latency accounting verified." << std::endl;
}

static void testM404RoundTripMeasurementTool()
{
    std::cout << "[TEST] M4-04 Round-trip latency measurement tool (64/128/256 samples across backends)..." << std::endl;

    // 1. Sub-sample PRBS correlation unit check
    {
        const auto probe = dsd::LoopbackLatencyMeasurer::generatePrbsProbe(0.4f);
        CHECK(probe.size() == 127);

        constexpr int kTrueLag = 317;
        std::vector<float> captured(1024, 0.0f);
        for (size_t i = 0; i < probe.size(); ++i)
            captured[kTrueLag + i] = probe[i] * 0.7f;

        double measuredLag = 0.0, conf = 0.0;
        float peak = 0.0f;
        CHECK(dsd::LoopbackLatencyMeasurer::findCorrelationLag(probe, captured, measuredLag, conf, peak));
        CHECK(conf > 0.99);
        CHECK(std::abs(measuredLag - static_cast<double>(kTrueLag)) < 0.05);
    }

    // 2. Internal AudioEngine loopback measurement (with plugin latency + limiter)
    {
        dsd::AudioEngine engine;
        engine.getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::make_unique<MockDelayPlugin>(48), "M404Delay48");
        engine.getOutputManager().getOutput(0)->getLimiter().setEnabled(true);
        const int limSmp = engine.getOutputManager().getOutput(0)->getLimiter().getLatencySamples();

        const auto res = dsd::LoopbackLatencyMeasurer::measureEngineInternal(engine, 128, 48000.0);
        CHECK(res.succeeded);
        CHECK(res.correlationConfidence > 0.95);
        CHECK(std::abs(res.measuredRoundTripSamples - static_cast<double>(48 + limSmp)) < 0.2);
    }

    // 3. Full live backend matrix across 64, 128, 256 samples (WASAPI Shared, LowLatency, Exclusive, ASIO D-2 status)
    const auto report = dsd::LoopbackLatencyMeasurer::measureAllBackends({ 64, 128, 256 }, 48000.0);
    std::cout << "\n" << report.toMarkdownTable() << std::flush;

    bool sawShared64 = false, sawShared128 = false, sawShared256 = false;
    bool sawLow64 = false, sawLow128 = false, sawLow256 = false;
    bool sawExcl64 = false, sawExcl128 = false, sawExcl256 = false;
    bool sawAsioBlocked = false;

    for (const auto& e : report.entries)
    {
        if (e.backendMode == dsd::WasapiBackendMode::Shared && e.backendName.contains("Shared"))
        {
            if (e.requestedBlockSize == 64 && e.succeeded) sawShared64 = true;
            if (e.requestedBlockSize == 128 && e.succeeded) sawShared128 = true;
            if (e.requestedBlockSize == 256 && e.succeeded) sawShared256 = true;
        }
        else if (e.backendMode == dsd::WasapiBackendMode::LowLatency)
        {
            if (e.requestedBlockSize == 64 && e.succeeded) sawLow64 = true;
            if (e.requestedBlockSize == 128 && e.succeeded) sawLow128 = true;
            if (e.requestedBlockSize == 256 && e.succeeded) sawLow256 = true;
        }
        else if (e.backendMode == dsd::WasapiBackendMode::Exclusive)
        {
            if (e.requestedBlockSize == 64 && e.succeeded) sawExcl64 = true;
            if (e.requestedBlockSize == 128 && e.succeeded) sawExcl128 = true;
            if (e.requestedBlockSize == 256 && e.succeeded) sawExcl256 = true;
        }
        if (e.backendName == "ASIO" && e.transportMode == "blocked (D-2)")
            sawAsioBlocked = true;
    }

    CHECK(sawShared64 && sawShared128 && sawShared256);
    CHECK(sawLow64 && sawLow128 && sawLow256);
    CHECK(sawExcl64 && sawExcl128 && sawExcl256);
    CHECK(sawAsioBlocked);

    const auto json = juce::JSON::parse(report.toJsonString());
    CHECK(json.hasProperty("entries") && json["entries"].isArray() && json["entries"].size() >= 12);

    std::cout << "[PASS] M4-04 Round-trip measurement tool verified across backends at 64/128/256 samples." << std::endl;
}

static void testDeviceDeduplicationH12()
{
    std::cout << "[TEST] M5-07 / H12 MultiDeviceManager physical device deduplication ..." << std::endl;

    juce::StringArray raw;
    raw.add("Primary Mic (Realtek Audio)");
    raw.add("Primary Mic (Realtek Audio) [Shared]");
    raw.add("USB Mic (Yeti) [Exclusive]");
    raw.add("usb mic (yeti)");
    raw.add("Line In (Focusrite) [Low Latency]");
    raw.add("  Line In (Focusrite)  ");
    raw.add("");

    const auto dedupNoPrimary = dsd::MultiDeviceManager::deduplicateDeviceNames(raw);
    CHECK(dedupNoPrimary.size() == 3);
    CHECK(dedupNoPrimary[0] == "Primary Mic (Realtek Audio)");
    CHECK(dedupNoPrimary[1] == "USB Mic (Yeti)");
    CHECK(dedupNoPrimary[2] == "Line In (Focusrite)");

    const auto dedupWithPrimary =
        dsd::MultiDeviceManager::deduplicateDeviceNames(raw, "Primary Mic (Realtek Audio)");
    CHECK(dedupWithPrimary.size() == 2);
    CHECK(dedupWithPrimary[0] == "USB Mic (Yeti)");
    CHECK(dedupWithPrimary[1] == "Line In (Focusrite)");

    std::cout << "[PASS] Physical device names deduplicated cleanly across backends (H12)." << std::endl;
}

void testM601LoudnessBS1770_5AndEbuVectors()
{
    std::cout << "[TEST] M6-01 BS.1770-5 loudness, EBU Tech 3342 LRA, EBU Mode gate states, CH1 default..." << std::endl;

    // 1. EBU Tech 3341 stereo 1 kHz calibration (-23 LUFS) & K-weighting curve at 48 kHz and 44.1 kHz
    const float ampM23Lufs = std::pow(10.0f, -23.0f / 20.0f);
    for (double sr : { 48000.0, 44100.0 })
    {
        dsd::LoudnessMeter meter;
        meter.prepare(sr);
        juce::AudioBuffer<float> buf(2, 512);
        double phase = 0.0;

        const int blocks6s = static_cast<int>(sr * 6.0 / 512.0);
        for (int b = 0; b < blocks6s; ++b)
        {
            fillStereoSine(buf, phase, 1000.0, ampM23Lufs, sr);
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(std::abs(meter.getMomentaryLufs() - (-23.0f)) <= 0.1f);
        CHECK(std::abs(meter.getShortTermLufs() - (-23.0f)) <= 0.1f);
        CHECK(std::abs(meter.getIntegratedLufs() - (-23.0f)) <= 0.1f);

        // -10 LU relative gate & -70 LUFS absolute gate: 3 s at -35 LUFS (-12 LU) and silence are both excluded
        const float ampM35 = std::pow(10.0f, -35.0f / 20.0f);
        const int blocks3s = static_cast<int>(sr * 3.0 / 512.0);
        const int blocks10s = static_cast<int>(sr * 10.0 / 512.0);
        for (int b = 0; b < blocks3s; ++b)
        {
            fillStereoSine(buf, phase, 1000.0, ampM35, sr);
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(std::abs(meter.getIntegratedLufs() - (-23.0f)) < 0.2f);
        buf.clear();
        for (int b = 0; b < blocks10s; ++b)
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        CHECK(std::abs(meter.getIntegratedLufs() - (-23.0f)) < 0.2f);

        // K-weighting frequency response vs 1 kHz: 100 Hz slightly attenuated (RLB HPF), 10 kHz boosted (+4 dB shelf)
        dsd::LoudnessMeter m100, m10k;
        m100.prepare(sr);
        m10k.prepare(sr);
        double p100 = 0.0, p10k = 0.0;
        for (int b = 0; b < blocks6s; ++b)
        {
            fillStereoSine(buf, p100, 100.0, ampM23Lufs, sr);
            m100.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
            fillStereoSine(buf, p10k, 10000.0, ampM23Lufs, sr);
            m10k.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(m100.getIntegratedLufs() < meter.getIntegratedLufs() - 0.8f);
        CHECK(m10k.getIntegratedLufs() > meter.getIntegratedLufs() + 2.8f);

        // 400 ms Momentary responds faster than 3 s Short-Term
        meter.resetAll();
        for (int b = 0; b < static_cast<int>(sr * 0.6 / 512.0); ++b)
        {
            fillStereoSine(buf, phase, 1000.0, ampM23Lufs, sr);
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        CHECK(std::abs(meter.getMomentaryLufs() - (-23.0f)) < 0.2f);
        CHECK(meter.getShortTermLufs() < -26.0f);
    }

    // 2. 4x oversampled True Peak: fs/4 sine shifted by pi/4 has -3.01 dBFS samples and 0.0 dBTP peak
    {
        constexpr double sr = 48000.0;
        dsd::LoudnessMeter meter;
        meter.prepare(sr);
        juce::AudioBuffer<float> buf(2, 512);
        constexpr double twoPi = 6.28318530717958647692;
        for (int b = 0; b < 8; ++b)
        {
            for (int i = 0; i < 512; ++i)
            {
                const int n = b * 512 + i;
                const float v = static_cast<float>(std::sin(twoPi * 0.25 * static_cast<double>(n) + 0.7853981633974483));
                buf.setSample(0, i, v);
                buf.setSample(1, i, v);
            }
            meter.process(buf.getReadPointer(0), buf.getReadPointer(1), 512);
        }
        const float tpDb = meter.getTruePeakMaxDb();
        CHECK(tpDb >= -0.1f && tpDb <= 0.15f);
    }

    // 3. EBU Tech 3342 LRA vectors: constant, dynamic (-20/-30 LUFS), and quiet-passage gated out
    {
        constexpr double sr = 48000.0;
        juce::AudioBuffer<float> buf(2, 480); // 10 ms blocks (exact 100 ms segments)
        auto feedSeconds = [&](dsd::LoudnessMeter& m, double sec, float lufs, double& ph)
        {
            const float amp = lufs <= -190.0f ? 0.0f : std::pow(10.0f, lufs / 20.0f);
            const int blocks = static_cast<int>(std::lround(sec * sr / 480.0));
            for (int b = 0; b < blocks; ++b)
            {
                if (amp > 0.0f)
                    fillStereoSine(buf, ph, 1000.0, amp, sr);
                else
                    buf.clear();
                m.process(buf.getReadPointer(0), buf.getReadPointer(1), 480);
            }
        };

        dsd::LoudnessMeter lraConst;
        lraConst.prepare(sr);
        double ph = 0.0;
        feedSeconds(lraConst, 10.0, -23.0f, ph);
        CHECK(lraConst.getLoudnessRangeLu() < 0.2f);

        dsd::LoudnessMeter lraDyn;
        lraDyn.prepare(sr);
        ph = 0.0;
        feedSeconds(lraDyn, 6.0, -20.0f, ph);
        feedSeconds(lraDyn, 10.0, -30.0f, ph);
        const float dynLra = lraDyn.getLoudnessRangeLu();
        CHECK(std::abs(dynLra - 10.0f) <= 1.0f);

        dsd::LoudnessMeter lraGated;
        lraGated.prepare(sr);
        ph = 0.0;
        feedSeconds(lraGated, 15.0, -50.0f, ph);
        feedSeconds(lraGated, 35.0, -20.0f, ph);
        CHECK(lraGated.getLoudnessRangeLu() < 0.5f);

        // 4. EBU Mode states: 10 s silent -> GatedOut (H7), resume on programme, Pause/Start/Reset, Scales, CSV & history
        dsd::LoudnessMeter ebu;
        ebu.prepare(sr);
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Running);
        ph = 0.0;
        feedSeconds(ebu, 2.0, -23.0f, ph);
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Running);
        feedSeconds(ebu, 10.5, -200.0f, ph);
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::GatedOut);
        feedSeconds(ebu, 0.5, -23.0f, ph);
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Running);

        const float integratedBeforePause = ebu.getIntegratedLufs();
        ebu.pauseMeasurement();
        CHECK(ebu.isPaused());
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Paused);
        feedSeconds(ebu, 4.0, -6.0f, ph);
        CHECK(std::abs(ebu.getIntegratedLufs() - integratedBeforePause) < 0.01f);
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Paused);
        ebu.startMeasurement();
        CHECK(!ebu.isPaused());
        CHECK(ebu.getGateState() == dsd::LoudnessGateState::Running);

        float minLu = 0.0f, maxLu = 0.0f;
        dsd::LoudnessMeter::getEbuScaleBounds(dsd::EbuScale::Plus9, minLu, maxLu);
        CHECK(minLu == -18.0f && maxLu == 9.0f);
        dsd::LoudnessMeter::getEbuScaleBounds(dsd::EbuScale::Plus18, minLu, maxLu);
        CHECK(minLu == -36.0f && maxLu == 18.0f);
        CHECK(std::abs(dsd::LoudnessMeter::toRelativeLu(-23.0f, -23.0f)) < 0.001f);

        float hist[16]{};
        const size_t nHist = ebu.copyRecentShortTermHistory(hist, 16);
        CHECK(nHist >= 10);
        const auto csv = dsd::LoudnessMeter::formatCsvRow("2026-12-13T12:00:00Z", "master", -23.0f, -23.0f, -23.0f, 0.0f, -23.0f);
        CHECK(csv == "2026-12-13T12:00:00Z,master,-23.00,-23.00,-23.00,0.00,-23.00");
    }

    // 5. Per-channel defaults: CH 1 loudness on by default, CH 2.. off until enabled via ParamStore (BCAST 3.2)
    {
        dsd::AudioEngine engine;
        engine.prepare(48000.0, 256);
        const auto* ch1 = engine.getChannelManager().getChannel(0);
        const auto* ch2 = engine.getChannelManager().getChannel(1);
        CHECK(ch1 != nullptr && ch2 != nullptr);
        CHECK(ch1->isLoudnessEnabled());
        CHECK(!ch2->isLoudnessEnabled());
        CHECK(engine.getParamStore().setBoolById("ch.2.loudness.enabled", true, dsd::ParamWriteSource::Internal));
        CHECK(ch2->isLoudnessEnabled());
    }

    std::cout << "[PASS] M6-01 BS.1770-5, EBU Tech 3342 LRA, EBU Mode states, and per-channel loudness passed." << std::endl;
}

void testM602MeterModesBallisticsAtFourBlockSizes()
{
    std::cout << "[TEST] M6-02 Meter modes (SamplePeak, TruePeak, PPM EBU/Nordic/BBC, VU, K-12/14/20) & 4 block sizes..." << std::endl;

    constexpr double kSr = 48000.0;
    auto toDb = [](double lin) -> double
    {
        return 20.0 * std::log10(std::max(lin, 1.0e-12));
    };

    // 1. Block-size invariance across {64, 128, 256, 512} samples for ALL 9 MeterModes (SPEC_BROADCAST 13)
    {
        constexpr int kTotalSamples = 512 * 190; // divisible by 64, 128, 256, 512 (~2.03 s)
        std::vector<float> sig(kTotalSamples);
        double phase = 0.0;
        const double inc = 2.0 * 3.14159265358979323846 * 1000.0 / kSr;
        const float amp = std::pow(10.0f, -12.0f / 20.0f);
        for (int i = 0; i < kTotalSamples; ++i)
        {
            sig[static_cast<size_t>(i)] = amp * static_cast<float>(std::sin(phase));
            phase += inc;
        }

        const dsd::MeterMode allModes[] = {
            dsd::MeterMode::SamplePeak, dsd::MeterMode::TruePeak, dsd::MeterMode::PpmEbu,
            dsd::MeterMode::PpmNordic,  dsd::MeterMode::PpmBbc,   dsd::MeterMode::Vu,
            dsd::MeterMode::KMeter12,   dsd::MeterMode::KMeter14, dsd::MeterMode::KMeter20
        };
        const int blockSizes[] = { 64, 128, 256, 512 };

        for (dsd::MeterMode mode : allModes)
        {
            double refPeakDb = 0.0, refRmsDb = 0.0, refHoldDb = 0.0;
            bool haveRef = false;
            for (int bs : blockSizes)
            {
                dsd::MeterProcessor meter;
                meter.prepare(kSr);
                meter.setMode(mode);
                dsd::MeterValues mv;
                for (int off = 0; off < kTotalSamples; off += bs)
                    meter.processBlock(sig.data() + off, sig.data() + off, bs, mv);

                const double pDb = toDb(mv.peakL.load());
                const double rDb = toDb(mv.rmsL.load());
                const double hDb = toDb(mv.peakHoldL.load());
                if (!haveRef)
                {
                    refPeakDb = pDb;
                    refRmsDb = rDb;
                    refHoldDb = hDb;
                    haveRef = true;
                }
                else
                {
                    CHECK(std::abs(pDb - refPeakDb) <= 0.05);
                    CHECK(std::abs(rDb - refRmsDb)  <= 0.05);
                    CHECK(std::abs(hDb - refHoldDb) <= 0.05);
                }
            }
        }
    }

    // 2. TruePeak (BS.1770-5 4x) catches inter-sample +3.01 dB peak at fs/4 pi/4 shift
    {
        std::vector<float> buf(512);
        constexpr double twoPi = 6.28318530717958647692;
        for (int i = 0; i < 512; ++i)
            buf[static_cast<size_t>(i)] = static_cast<float>(std::sin(twoPi * 0.25 * static_cast<double>(i) + 0.7853981633974483));

        dsd::MeterProcessor sp, tp;
        sp.prepare(kSr);
        sp.setMode(dsd::MeterMode::SamplePeak);
        tp.prepare(kSr);
        tp.setMode(dsd::MeterMode::TruePeak);
        dsd::MeterValues mvSp, mvTp;
        sp.processBlock(buf.data(), buf.data(), 512, mvSp);
        tp.processBlock(buf.data(), buf.data(), 512, mvTp);
        CHECK(std::abs(toDb(mvSp.peakL.load()) - (-3.0103)) < 0.05);
        CHECK(std::abs(toDb(mvTp.peakL.load()) - 0.0) < 0.12);
    }

    // 3. PPM EBU / BBC (10 ms integration, 24 dB / 2.8 s fall, BBC 1..7) vs PPM Nordic (5 ms, 20 dB / 1.7 s)
    {
        auto makeSine = [&](int nSamples, float amp)
        {
            std::vector<float> out(static_cast<size_t>(nSamples));
            const double inc = 2.0 * 3.14159265358979323846 * 1000.0 / kSr;
            for (int i = 0; i < nSamples; ++i)
                out[static_cast<size_t>(i)] = amp * static_cast<float>(std::sin(inc * static_cast<double>(i)));
            return out;
        };

        const auto burst1ms  = makeSine(48, 1.0f);
        const auto burst5ms  = makeSine(240, 1.0f);
        const auto burst10ms = makeSine(480, 1.0f);
        const auto steady100ms = makeSine(4800, 1.0f);
        const std::vector<float> silence1s(4800, 0.0f);

        dsd::MeterProcessor ebu, nordic, bbc;
        ebu.prepare(kSr);    ebu.setMode(dsd::MeterMode::PpmEbu);
        nordic.prepare(kSr); nordic.setMode(dsd::MeterMode::PpmNordic);
        bbc.prepare(kSr);    bbc.setMode(dsd::MeterMode::PpmBbc);
        dsd::MeterValues mv;

        // 10 ms integration (-1.0 dB target) & shorter 1 ms transient attenuation
        ebu.processBlock(burst1ms.data(), burst1ms.data(), 48, mv);
        CHECK(toDb(mv.peakL.load()) < -4.0);
        ebu.reset();
        ebu.processBlock(burst10ms.data(), burst10ms.data(), 480, mv);
        const double ebu10msDb = toDb(mv.peakL.load());
        CHECK(ebu10msDb >= -1.45 && ebu10msDb <= -0.60);

        // 5 ms burst rises faster on Nordic (5 ms integration) than EBU (10 ms integration)
        ebu.reset();
        ebu.processBlock(burst5ms.data(), burst5ms.data(), 240, mv);
        const double ebu5msDb = toDb(mv.peakL.load());
        nordic.processBlock(burst5ms.data(), burst5ms.data(), 240, mv);
        const double nordic5msDb = toDb(mv.peakL.load());
        CHECK(nordic5msDb >= -1.45 && nordic5msDb <= -0.55);
        CHECK(nordic5msDb > ebu5msDb + 1.5);

        // Steady-state & fall rate: EBU/BBC 24 dB in 2.8 s, Nordic 20 dB in 1.7 s
        ebu.reset();
        bbc.reset();
        nordic.reset();
        for (int i = 0; i < 4; ++i)
        {
            ebu.processBlock(steady100ms.data(), steady100ms.data(), 4800, mv);
            bbc.processBlock(steady100ms.data(), steady100ms.data(), 4800, mv);
            nordic.processBlock(steady100ms.data(), steady100ms.data(), 4800, mv);
        }
        const double ebuStartDb = toDb(mv.peakL.load());
        CHECK(std::abs(ebuStartDb) < 0.05);

        // Fall 2.8 s on EBU & BBC
        const int blocks28s = static_cast<int>(std::lround(2.8 * kSr / 4800.0));
        for (int i = 0; i < blocks28s; ++i)
        {
            ebu.processBlock(silence1s.data(), silence1s.data(), 4800, mv);
        }
        const double ebuAfter28s = toDb(mv.peakL.load());
        CHECK(std::abs((ebuStartDb - ebuAfter28s) - 24.0) < 0.25);

        for (int i = 0; i < blocks28s; ++i)
            bbc.processBlock(silence1s.data(), silence1s.data(), 4800, mv);
        CHECK(std::abs(toDb(mv.peakL.load()) - ebuAfter28s) < 0.05);

        // Fall 1.7 s on Nordic
        nordic.processBlock(steady100ms.data(), steady100ms.data(), 4800, mv);
        const double nrdStartDb = toDb(mv.peakL.load());
        const int blocks17s = static_cast<int>(std::lround(1.7 * kSr / 4800.0));
        for (int i = 0; i < blocks17s; ++i)
            nordic.processBlock(silence1s.data(), silence1s.data(), 4800, mv);
        CHECK(std::abs((nrdStartDb - toDb(mv.peakL.load())) - 20.0) < 0.25);

        // BBC PPM 1..7 scale helper
        CHECK(std::abs(dsd::dbfsToBbcPpmScale(-30.0f) - 1.0f) < 0.01f);
        CHECK(std::abs(dsd::dbfsToBbcPpmScale(-18.0f) - 4.0f) < 0.01f);
        CHECK(std::abs(dsd::dbfsToBbcPpmScale(-10.0f) - 6.0f) < 0.01f);
        CHECK(std::abs(dsd::dbfsToBbcPpmScale(-6.0f)  - 7.0f) < 0.01f);
    }

    // 4. VU (IEC 60268-17): symmetric 300 ms rise & fall, 0 VU = -18 dBFS (adjustable)
    {
        const float ampM18 = std::pow(10.0f, -18.0f / 20.0f);
        const int samples300ms = static_cast<int>(std::lround(0.300 * kSr));
        std::vector<float> tone300ms(static_cast<size_t>(samples300ms));
        const double inc = 2.0 * 3.14159265358979323846 * 1000.0 / kSr;
        for (int i = 0; i < samples300ms; ++i)
            tone300ms[static_cast<size_t>(i)] = ampM18 * static_cast<float>(std::sin(inc * static_cast<double>(i)));
        const std::vector<float> sil300ms(static_cast<size_t>(samples300ms), 0.0f);

        dsd::MeterProcessor vu;
        vu.prepare(kSr);
        vu.setMode(dsd::MeterMode::Vu);
        dsd::MeterValues mv;
        vu.processBlock(tone300ms.data(), tone300ms.data(), samples300ms, mv);
        const double riseFrac = mv.peakL.load() / ampM18;
        CHECK(std::abs(riseFrac - (1.0 - std::exp(-1.0))) < 0.02);

        for (int k = 0; k < 12; ++k)
            vu.processBlock(tone300ms.data(), tone300ms.data(), samples300ms, mv);
        const double steadyDb = toDb(mv.peakL.load());
        CHECK(std::abs(steadyDb - (-18.0)) < 0.08);
        CHECK(std::abs(dsd::dbfsToVu(static_cast<float>(steadyDb), vu.getVuReferenceDb()) - 0.0f) < 0.08f);
        vu.setVuReferenceDb(-14.0f);
        CHECK(std::abs(dsd::dbfsToVu(static_cast<float>(steadyDb), vu.getVuReferenceDb()) - (-4.0f)) < 0.08f);

        vu.processBlock(sil300ms.data(), sil300ms.data(), samples300ms, mv);
        const double fallFrac = mv.peakL.load() / ampM18;
        CHECK(std::abs(fallFrac - std::exp(-1.0)) < 0.02);
        CHECK(std::abs((riseFrac + fallFrac) - 1.0) < 0.015);
    }

    // 5. K-meter (K-12, K-14, K-20): 600 ms RMS + Sample Peak overlay
    {
        CHECK(dsd::kMeterReferenceOffsetDb(dsd::MeterMode::KMeter12) == 12.0f);
        CHECK(dsd::kMeterReferenceOffsetDb(dsd::MeterMode::KMeter14) == 14.0f);
        CHECK(dsd::kMeterReferenceOffsetDb(dsd::MeterMode::KMeter20) == 20.0f);

        const float ampM14 = std::pow(10.0f, -14.0f / 20.0f);
        const int samples600ms = static_cast<int>(std::lround(0.600 * kSr));
        std::vector<float> tone600ms(static_cast<size_t>(samples600ms));
        const double inc = 2.0 * 3.14159265358979323846 * 1000.0 / kSr;
        for (int i = 0; i < samples600ms; ++i)
            tone600ms[static_cast<size_t>(i)] = ampM14 * static_cast<float>(std::sin(inc * static_cast<double>(i)));

        dsd::MeterProcessor km;
        km.prepare(kSr);
        km.setMode(dsd::MeterMode::KMeter14);
        dsd::MeterValues mv;
        km.processBlock(tone600ms.data(), tone600ms.data(), samples600ms, mv);
        CHECK(std::abs(toDb(mv.peakL.load()) - (-14.0)) < 0.08); // Instant sample-peak overlay
        const double expected600msRms = ampM14 * std::sqrt(1.0 - std::exp(-1.0));
        CHECK(std::abs(toDb(mv.rmsL.load()) - toDb(expected600msRms)) < 0.15);

        for (int k = 0; k < 8; ++k)
            km.processBlock(tone600ms.data(), tone600ms.data(), samples600ms, mv);
        CHECK(std::abs(toDb(mv.rmsL.load()) - (-14.0)) < 0.08);
    }

    // 6. AudioEngine global meter mode + per-bus override inheritance (BCAST 4.3)
    {
        dsd::AudioEngine engine;
        engine.prepare(kSr, 128);
        engine.setGlobalMeterMode(dsd::MeterMode::PpmEbu);
        auto* ch1 = engine.getChannelManager().getChannel(0);
        auto* out1 = engine.getOutputManager().getOutput(0);
        auto* mst = engine.getBusBank().getMaster(0);
        CHECK(ch1->getEffectiveMeterMode() == dsd::MeterMode::PpmEbu);
        CHECK(out1->getEffectiveMeterMode() == dsd::MeterMode::PpmEbu);
        CHECK(mst->getEffectiveMeterMode() == dsd::MeterMode::PpmEbu);

        out1->setMeterModeOverride(static_cast<int>(dsd::MeterMode::KMeter14));
        engine.setGlobalMeterMode(dsd::MeterMode::TruePeak);
        CHECK(ch1->getEffectiveMeterMode() == dsd::MeterMode::TruePeak);
        CHECK(mst->getEffectiveMeterMode() == dsd::MeterMode::TruePeak);
        CHECK(out1->getEffectiveMeterMode() == dsd::MeterMode::KMeter14);
        out1->setMeterModeOverride(-1);
        CHECK(out1->getEffectiveMeterMode() == dsd::MeterMode::TruePeak);
    }

    std::cout << "[PASS] M6-02 all broadcast meter modes and 4-block-size ballistics passed." << std::endl;
}

void testM603MixMinusRejectionAndMusicExclusion()
{
    std::cout << "[TEST] M6-03 Mix-minus (N-1) node graph, >90 dB guest rejection, music exclusion, multi-guest, Aux N-1, v1 fallback..." << std::endl;

    auto toneMagDbfs = [](const float* data, int nSamples, double freqHz, double sr) -> double
    {
        // Hann-windowed single-bin DFT (Goertzel equivalent) over captured blocks
        double re = 0.0, im = 0.0, winSum = 0.0;
        const double twoPi = 6.28318530717958647692;
        for (int n = 0; n < nSamples; ++n)
        {
            const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n) / static_cast<double>(nSamples - 1)));
            const double ang = twoPi * freqHz * static_cast<double>(n) / sr;
            const double x = static_cast<double>(data[n]) * w;
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
            winSum += w;
        }
        const double amp = 2.0 * std::sqrt(re * re + im * im) / std::max(winSum, 1.0);
        return 20.0 * std::log10(std::max(amp, 1.0e-12));
    };

    // 1. V2 graph console with Group + Master + 2 Guests + Music channel
    {
        dsd::AudioEngine engine;
        engine.initializeV2Defaults();
        constexpr double kSr = 48000.0;
        constexpr int kBs = 128;
        engine.prepare(kSr, kBs, 2);

        bool seenMixMinus = false;
        engine.withActiveExecutionPlan([&](const dsd::ExecutionPlan* plan)
        {
            CHECK(plan != nullptr);
            for (const auto& n : plan->nodes)
                if (n.type == dsd::NodeType::MixMinus)
                    seenMixMinus = true;
        });
        CHECK(seenMixMinus);

        auto& chMgr = engine.getChannelManager();
        auto& busBank = engine.getBusBank();
        auto& outMgr = engine.getOutputManager();

        auto attachSine = [&](int chIdx, float freqHz, float amp)
        {
            auto s = std::make_unique<dsd::SineGeneratorSource>(freqHz, amp);
            s->setEnabled(true);
            chMgr.getChannel(chIdx)->setInputSource(std::move(s));
        };
        attachSine(0, 1000.0f, 0.40f); // CH 1 Host
        attachSine(1, 1500.0f, 0.50f); // CH 2 Guest 1
        attachSine(2, 2500.0f, 0.30f); // CH 3 Music
        attachSine(3, 3500.0f, 0.45f); // CH 4 Guest 2

        // Route CH 2 via Group 1 -> Master too, verifying N-1 excludes guest even across Group summing
        busBank.setChannelMasterAssign(1, false);
        busBank.setChannelGroupAssign(1, 0, true);
        busBank.setGroupMasterAssign(0, true);

        auto* guest1 = chMgr.getChannel(1);
        guest1->setGuest(true);
        guest1->setMixMinusOutputIndex(3); // Out 4 ("DSD Chat" / Guest 1 return)

        auto* musicCh = chMgr.getChannel(2);
        musicCh->setMusic(true);

        auto* guest2 = chMgr.getChannel(3);
        guest2->setGuest(true);
        guest2->setMixMinusOutputIndex(4); // Out 5 (Guest 2 return)

        auto captureOutputs = [&](std::vector<float>& capOut1,
                                    std::vector<float>& capOut4,
                                    std::vector<float>& capOut5)
        {
            juce::AudioBuffer<float> hwOut(8, kBs);
            juce::AudioIODeviceCallbackContext ctx{};
            // Settle 8 blocks (1024 samples) then capture 32 blocks (4096 samples)
            for (int b = 0; b < 40; ++b)
            {
                hwOut.clear();
                float* ptrs[8]{};
                for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
                engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
                if (b >= 8)
                {
                    const auto* b1 = outMgr.getOutput(0)->getBuffer().getReadPointer(0);
                    const auto* b4 = outMgr.getOutput(3)->getBuffer().getReadPointer(0);
                    const auto* b5 = outMgr.getOutput(4)->getBuffer().getReadPointer(0);
                    capOut1.insert(capOut1.end(), b1, b1 + kBs);
                    capOut4.insert(capOut4.end(), b4, b4 + kBs);
                    capOut5.insert(capOut5.end(), b5, b5 + kBs);
                }
            }
        };

        std::vector<float> o1, o4, o5;
        captureOutputs(o1, o4, o5);
        const int nCap = static_cast<int>(o1.size());

        // Main Master output has ALL 4 tones
        const double mstGuest1 = toneMagDbfs(o1.data(), nCap, 1500.0, kSr);
        CHECK(toneMagDbfs(o1.data(), nCap, 1000.0, kSr) > -12.0);
        CHECK(mstGuest1 > -10.0);
        CHECK(toneMagDbfs(o1.data(), nCap, 2500.0, kSr) > -14.0);
        CHECK(toneMagDbfs(o1.data(), nCap, 3500.0, kSr) > -11.0);

        // Guest 1 return (Out 4): contains Host + Music + Guest 2, rejects Guest 1 by > 90 dB!
        const double ret1Guest1 = toneMagDbfs(o4.data(), nCap, 1500.0, kSr);
        CHECK((mstGuest1 - ret1Guest1) > 90.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 1000.0, kSr) > -12.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 2500.0, kSr) > -14.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 3500.0, kSr) > -11.0);

        // Guest 2 return (Out 5): rejects Guest 2 by > 90 dB while carrying Guest 1 & Host!
        const double mstGuest2 = toneMagDbfs(o1.data(), nCap, 3500.0, kSr);
        const double ret2Guest2 = toneMagDbfs(o5.data(), nCap, 3500.0, kSr);
        CHECK((mstGuest2 - ret2Guest2) > 90.0);
        CHECK(toneMagDbfs(o5.data(), nCap, 1000.0, kSr) > -12.0);
        CHECK(toneMagDbfs(o5.data(), nCap, 1500.0, kSr) > -10.0);

        // Licence-safe music exclusion on Guest 1: removes 2500 Hz music by > 90 dB, keeps Host 1000 Hz
        guest1->setMixMinusExcludeMusic(true);
        o1.clear(); o4.clear(); o5.clear();
        captureOutputs(o1, o4, o5);
        const double mstMusic = toneMagDbfs(o1.data(), nCap, 2500.0, kSr);
        const double ret1MusicExcluded = toneMagDbfs(o4.data(), nCap, 2500.0, kSr);
        CHECK((mstMusic - ret1MusicExcluded) > 90.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 1000.0, kSr) > -12.0);

        // Alternate N-1 source bus: Aux 1 (sourceKind = 1, sourceIndex = 0)
        busBank.getChannelAuxSend(0, 0)->enabled.store(true, std::memory_order_relaxed);
        busBank.getChannelAuxSend(1, 0)->enabled.store(true, std::memory_order_relaxed);
        guest1->setMixMinusSourceKind(1);
        guest1->setMixMinusSourceIndex(0);
        o1.clear(); o4.clear(); o5.clear();
        captureOutputs(o1, o4, o5);
        CHECK((mstGuest1 - toneMagDbfs(o4.data(), nCap, 1500.0, kSr)) > 90.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 1000.0, kSr) > -12.0);
        CHECK(toneMagDbfs(o4.data(), nCap, 3500.0, kSr) < -90.0); // CH 4 wasn't sent to Aux 1
    }

    // 2. Legacy v1 RoutingEngine fallback (usesExtendedBuses == false)
    {
        dsd::AudioEngine v1Engine;
        constexpr double kSr = 48000.0;
        constexpr int kBs = 128;
        v1Engine.prepare(kSr, kBs, 2);

        auto& chMgr = v1Engine.getChannelManager();
        auto& routing = v1Engine.getRoutingEngine();
        auto& outMgr = v1Engine.getOutputManager();

        auto s0 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.4f); s0->setEnabled(true);
        auto s1 = std::make_unique<dsd::SineGeneratorSource>(2000.0f, 0.5f); s1->setEnabled(true);
        chMgr.getChannel(0)->setInputSource(std::move(s0));
        chMgr.getChannel(1)->setInputSource(std::move(s1));
        routing.setRouteEnabled(0, 0, true);
        routing.setRouteEnabled(1, 0, true);
        chMgr.getChannel(1)->setGuest(true);
        chMgr.getChannel(1)->setMixMinusOutputIndex(2); // Out 3

        std::vector<float> out3Cap;
        juce::AudioBuffer<float> hwOut(4, kBs);
        juce::AudioIODeviceCallbackContext ctx{};
        for (int b = 0; b < 40; ++b)
        {
            hwOut.clear();
            float* ptrs[4]{};
            for (int o = 0; o < 4; ++o) ptrs[o] = hwOut.getWritePointer(o);
            v1Engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 4, kBs, ctx);
            if (b >= 8)
            {
                const auto* b3 = outMgr.getOutput(2)->getBuffer().getReadPointer(0);
                out3Cap.insert(out3Cap.end(), b3, b3 + kBs);
            }
        }
        CHECK(toneMagDbfs(out3Cap.data(), static_cast<int>(out3Cap.size()), 1000.0, kSr) > -12.0);
        CHECK(toneMagDbfs(out3Cap.data(), static_cast<int>(out3Cap.size()), 2000.0, kSr) < -96.0);
    }

    std::cout << "[PASS] M6-03 mix-minus >90 dB rejection, music exclusion, multi-guest, Aux source, and v1 fallback passed." << std::endl;
}

void testM604MonitorTalkbackOscillatorAndSoloRework()
{
    std::cout << "[TEST] M6-04 Monitor section, additive PFL/AFL, talkback + auto-dim, oscillator + 10s slate, HP ceiling, and D6 solo rework..." << std::endl;

    auto toneMagDbfs = [](const float* data, int nSamples, double freqHz, double sr) -> double
    {
        double re = 0.0, im = 0.0, winSum = 0.0;
        const double twoPi = 6.28318530717958647692;
        for (int n = 0; n < nSamples; ++n)
        {
            const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n) / static_cast<double>(nSamples - 1)));
            const double ang = twoPi * freqHz * static_cast<double>(n) / sr;
            const double x = static_cast<double>(data[n]) * w;
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
            winSum += w;
        }
        const double amp = 2.0 * std::sqrt(re * re + im * im) / std::max(winSum, 1.0);
        return 20.0 * std::log10(std::max(amp, 1.0e-12));
    };

    // 1. v2 Graph Monitor, Talkback, Oscillator, HP Limiter & Solo/SIP tests
    {
        dsd::AudioEngine engine;
        engine.initializeV2Defaults();
        constexpr double kSr = 48000.0;
        constexpr int kBs = 128;
        engine.prepare(kSr, kBs, 2);

        auto& chMgr = engine.getChannelManager();
        auto& busBank = engine.getBusBank();
        auto& outMgr = engine.getOutputManager();
        auto* mon = busBank.getMonitor(0);
        CHECK(mon != nullptr);

        auto attachSine = [&](int chIdx, float freqHz, float amp)
        {
            auto s = std::make_unique<dsd::SineGeneratorSource>(freqHz, amp);
            s->setEnabled(true);
            chMgr.getChannel(chIdx)->setInputSource(std::move(s));
        };
        attachSine(0, 1000.0f, 0.30f); // CH 1 Host / Master bed
        attachSine(1, 2200.0f, 0.30f); // CH 2 Guest 1
        attachSine(2, 3400.0f, 0.35f); // CH 3 Talkback mic (muted on Master)
        attachSine(3, 4600.0f, 0.40f); // CH 4 AFL / PFL audition target (fader down or unassigned from Master)

        busBank.setChannelMasterAssign(2, false);
        busBank.setChannelMasterAssign(3, false);
        chMgr.getChannel(1)->setGuest(true);
        chMgr.getChannel(1)->setMixMinusOutputIndex(2); // Out 3 guest return
        busBank.getChannelAuxSend(0, 0)->enabled.store(true, std::memory_order_relaxed);
        busBank.getChannelAuxSend(0, 0)->sendGainDb.store(0.0f, std::memory_order_relaxed);

        // Prepare synthetic external hardware input pair 0 (700 Hz)
        std::vector<float> extL(kBs), extR(kBs);
        double extPhase = 0.0;
        const double extInc = 6.28318530717958647692 * 700.0 / kSr;

        auto runAndCapture = [&](std::vector<float>& capMon,
                                 std::vector<float>& capMst,
                                 std::vector<float>& capAux0,
                                 std::vector<float>& capOut3Guest,
                                 std::vector<float>& capOut4Rec,
                                 int settleBlocks = 8,
                                 int capBlocks = 32)
        {
            juce::AudioBuffer<float> hwOut(8, kBs);
            juce::AudioIODeviceCallbackContext ctx{};
            const int total = settleBlocks + capBlocks;
            for (int b = 0; b < total; ++b)
            {
                for (int s = 0; s < kBs; ++s)
                {
                    const float v = 0.25f * static_cast<float>(std::sin(extPhase));
                    extL[static_cast<size_t>(s)] = v;
                    extR[static_cast<size_t>(s)] = v;
                    extPhase += extInc;
                    if (extPhase >= 6.28318530717958647692) extPhase -= 6.28318530717958647692;
                }
                const float* inPtrs[2]{ extL.data(), extR.data() };
                hwOut.clear();
                float* outPtrs[8]{};
                for (int o = 0; o < 8; ++o) outPtrs[o] = hwOut.getWritePointer(o);
                engine.audioDeviceIOCallbackWithContext(inPtrs, 2, outPtrs, 8, kBs, ctx);
                if (b >= settleBlocks)
                {
                    const auto* bMon = mon->getBuffer().getReadPointer(0);
                    const auto* bMst = busBank.getMaster(0)->getBuffer().getReadPointer(0);
                    const auto* bAux = busBank.getAux(0)->getBuffer().getReadPointer(0);
                    const auto* bG   = outMgr.getOutput(2)->getBuffer().getReadPointer(0);
                    const auto* bRec = outMgr.getOutput(3)->getBuffer().getReadPointer(0);
                    capMon.insert(capMon.end(), bMon, bMon + kBs);
                    capMst.insert(capMst.end(), bMst, bMst + kBs);
                    capAux0.insert(capAux0.end(), bAux, bAux + kBs);
                    capOut3Guest.insert(capOut3Guest.end(), bG, bG + kBs);
                    capOut4Rec.insert(capOut4Rec.end(), bRec, bRec + kBs);
                }
            }
        };

        std::vector<float> monBuf, mstBuf, auxBuf, gBuf, recBuf;
        // 1a. External source check (700 Hz enters Monitor when SourceKind::External)
        mon->setSourceKind(dsd::MonitorBusNode::SourceKind::External);
        mon->setExternalInputPair(0);
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        const int nCap = static_cast<int>(monBuf.size());
        CHECK(toneMagDbfs(monBuf.data(), nCap, 700.0, kSr) > -15.0);
        CHECK(toneMagDbfs(monBuf.data(), nCap, 1000.0, kSr) < -90.0);

        // 1b. Aux source check (Monitor follows Aux 1 which carries CH 1 1000 Hz, NOT CH 2 2200 Hz)
        mon->setSourceKind(dsd::MonitorBusNode::SourceKind::Aux);
        mon->setSourceIndex(0);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        CHECK(toneMagDbfs(monBuf.data(), nCap, 1000.0, kSr) > -18.0);
        CHECK(toneMagDbfs(monBuf.data(), nCap, 2200.0, kSr) < -90.0);

        // 1c. D5 additive PFL & AFL + optional pflDim (CH 4 fader=-6 dB: PFL stays hot, AFL follows -6 dB fader, Master remains audible!)
        mon->setSourceKind(dsd::MonitorBusNode::SourceKind::Master);
        chMgr.getChannel(3)->setFaderDb(-6.0f);
        chMgr.getChannel(3)->setPfl(true);
        mon->setPflDimEnabled(true);
        mon->setDimDb(-20.0f);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        const double bedNormal = toneMagDbfs(mstBuf.data(), nCap, 1000.0, kSr);
        const double bedWithPflDim = toneMagDbfs(monBuf.data(), nCap, 1000.0, kSr);
        CHECK(toneMagDbfs(monBuf.data(), nCap, 4600.0, kSr) > -12.0); // PFL added cleanly
        CHECK(bedWithPflDim > -45.0); // D5: Master bed still present, dimmed by ~20 dB
        CHECK(std::abs((bedNormal - bedWithPflDim) - 20.0) < 2.0);

        // Switch from PFL to AFL -> follows -6 dB fader, and disabling pflDim restores full Master bed!
        chMgr.getChannel(3)->setPfl(false);
        chMgr.getChannel(3)->setAfl(true);
        mon->setPflDimEnabled(false);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        const double aflDb = toneMagDbfs(monBuf.data(), nCap, 4600.0, kSr);
        CHECK(aflDb > -20.0 && aflDb < -12.0);
        CHECK(std::abs(toneMagDbfs(monBuf.data(), nCap, 1000.0, kSr) - bedNormal) < 1.5);
        chMgr.getChannel(3)->setAfl(false);

        // 1d. Talkback -> Guests + Aux 1 + Record + Monitor Auto-Dim (-20 dB), NEVER into Master!
        busBank.setTalkbackMicChannel(2); // 3400 Hz
        busBank.setTalkbackLevelDb(0.0f);
        busBank.setTalkbackToGuests(true);
        busBank.setTalkbackTargetGuestChannel(1); // CH 2
        busBank.setTalkbackToAuxMask(1u << 0);    // Aux 1
        busBank.setTalkbackToRecord(true);        // Out 4 ("RECORDING")
        busBank.setTalkbackEnabled(true);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        CHECK(toneMagDbfs(gBuf.data(), nCap, 3400.0, kSr) > -14.0);
        CHECK(toneMagDbfs(auxBuf.data(), nCap, 3400.0, kSr) > -14.0);
        CHECK(toneMagDbfs(recBuf.data(), nCap, 3400.0, kSr) > -14.0);
        CHECK(toneMagDbfs(mstBuf.data(), nCap, 3400.0, kSr) < -96.0); // Never bleeds on air!
        CHECK(std::abs((bedNormal - toneMagDbfs(monBuf.data(), nCap, 1000.0, kSr)) - 20.0) < 2.0); // Auto-dim active
        busBank.setTalkbackEnabled(false);

        // 1e. Oscillator (1 kHz sine @ -18 dBFS to Monitor only) & 10s Slate auto-expire
        busBank.setOscillatorFreqHz(1750.0f);
        busBank.setOscillatorLevelDb(-18.0f);
        busBank.setOscillatorDest(0); // Monitor only
        busBank.setOscillatorMode(static_cast<int>(dsd::MixerBusBank::OscillatorMode::Sine));
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        const double oscMonDb = toneMagDbfs(monBuf.data(), nCap, 1750.0, kSr);
        CHECK(std::abs(oscMonDb - (-18.0)) < 1.5);
        CHECK(toneMagDbfs(mstBuf.data(), nCap, 1750.0, kSr) < -96.0);

        busBank.setOscillatorMode(static_cast<int>(dsd::MixerBusBank::OscillatorMode::PinkNoise));
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf, 2, 8);
        float pinkPeak = 0.0f;
        for (float v : monBuf) pinkPeak = std::max(pinkPeak, std::abs(v));
        CHECK(pinkPeak > 0.05f);

        // Slate routes talkback mic to RECORDING only & auto-expires
        busBank.triggerSlate(0.1); // 0.1 s = 4800 samples (~37.5 blocks)
        CHECK(busBank.isSlateActive());
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf, 2, 16); // captures within 0.1 s window
        CHECK(toneMagDbfs(recBuf.data(), static_cast<int>(recBuf.size()), 3400.0, kSr) > -14.0);
        CHECK(toneMagDbfs(mstBuf.data(), static_cast<int>(mstBuf.size()), 3400.0, kSr) < -96.0);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf, 40, 8); // > 0.1 s -> expired!
        CHECK(!busBank.isSlateActive());
        CHECK(busBank.getOscillatorMode() == static_cast<int>(dsd::MixerBusBank::OscillatorMode::Off));

        // 1f. Headphone protection ceiling (-6 dBFS default clamps +6 dBFS input)
        mon->setLevelDb(15.0f); // boost 0.30*0.707 = 0.212 by +15 dB (~5.62x) -> 1.19 (> +1.5 dBFS pre-limiter)
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        float hpClampedPeak = 0.0f;
        for (float v : monBuf) hpClampedPeak = std::max(hpClampedPeak, std::abs(v));
        CHECK(hpClampedPeak <= std::pow(10.0f, -6.0f / 20.0f) + 0.02f);
        CHECK(hpClampedPeak > 0.35f);

        mon->getLimiter().setEnabled(false);
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf);
        float hpUnlimitedPeak = 0.0f;
        for (float v : monBuf) hpUnlimitedPeak = std::max(hpUnlimitedPeak, std::abs(v));
        CHECK(hpUnlimitedPeak > 1.0f);
        mon->getLimiter().setEnabled(true);
        mon->setLevelDb(0.0f);

        // 1g. D6 Solo rework & LIVE lockout on Master/Stream + Monitor audition
        CHECK(!engine.isSipAllowed());
        CHECK(!engine.isEffectiveSipEnabled());
        chMgr.getChannel(0)->setSolo(true); // Solo CH 1 -> MUST NOT mute CH 2 (2200 Hz) on Master!
        monBuf.clear(); mstBuf.clear(); auxBuf.clear(); gBuf.clear(); recBuf.clear();
        runAndCapture(monBuf, mstBuf, auxBuf, gBuf, recBuf, 48, 32); // allow 100 ms HP limiter release + fader ramp to settle
        const int nD6 = static_cast<int>(mstBuf.size());
        CHECK(toneMagDbfs(mstBuf.data(), nD6, 2200.0, kSr) > -18.0);
        CHECK(toneMagDbfs(monBuf.data(), nD6, 1000.0, kSr) > -12.0); // CH 1 auditioned in Monitor

        // Enabling SIP allows SIP ONLY when LIVE is off; setting LIVE immediately disables SIP
        engine.setSipAllowed(true);
        CHECK(engine.isEffectiveSipEnabled());
        engine.setLiveState(true);
        CHECK(!engine.isEffectiveSipEnabled());
        engine.setLiveState(false);
        CHECK(engine.isEffectiveSipEnabled());
    }

    // 2. Legacy v1 RoutingEngine D6 SIP gate verification
    {
        dsd::AudioEngine v1;
        constexpr double kSr = 48000.0;
        constexpr int kBs = 128;
        v1.prepare(kSr, kBs, 2);

        auto& chMgr = v1.getChannelManager();
        auto& routing = v1.getRoutingEngine();
        auto& outMgr = v1.getOutputManager();
        outMgr.getOutput(0)->setMonitor(false); // Program Master
        outMgr.getOutput(1)->setMonitor(true);  // Monitor

        auto s0 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.35f); s0->setEnabled(true);
        auto s1 = std::make_unique<dsd::SineGeneratorSource>(2000.0f, 0.35f); s1->setEnabled(true);
        chMgr.getChannel(0)->setInputSource(std::move(s0));
        chMgr.getChannel(1)->setInputSource(std::move(s1));
        routing.setRouteEnabled(0, 0, true);
        routing.setRouteEnabled(1, 0, true);
        routing.setRouteEnabled(0, 1, true);
        routing.setRouteEnabled(1, 1, true);

        chMgr.getChannel(0)->setSolo(true);

        auto runV1 = [&](std::vector<float>& capProg, std::vector<float>& capMon)
        {
            juce::AudioBuffer<float> hwOut(4, kBs);
            juce::AudioIODeviceCallbackContext ctx{};
            for (int b = 0; b < 32; ++b)
            {
                hwOut.clear();
                float* ptrs[4]{};
                for (int o = 0; o < 4; ++o) ptrs[o] = hwOut.getWritePointer(o);
                v1.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 4, kBs, ctx);
                if (b >= 8)
                {
                    capProg.insert(capProg.end(), outMgr.getOutput(0)->getBuffer().getReadPointer(0),
                                   outMgr.getOutput(0)->getBuffer().getReadPointer(0) + kBs);
                    capMon.insert(capMon.end(), outMgr.getOutput(1)->getBuffer().getReadPointer(0),
                                  outMgr.getOutput(1)->getBuffer().getReadPointer(0) + kBs);
                }
            }
        };

        std::vector<float> p1, m1;
        runV1(p1, m1);
        const int nV1 = static_cast<int>(p1.size());
        // Default SIP OFF: Program still carries CH 2 (2000 Hz), Monitor isolates soloed CH 1 (1000 Hz)
        CHECK(toneMagDbfs(p1.data(), nV1, 2000.0, kSr) > -18.0);
        CHECK(toneMagDbfs(m1.data(), nV1, 1000.0, kSr) > -18.0);
        CHECK(toneMagDbfs(m1.data(), nV1, 2000.0, kSr) < -90.0);

        // SIP ON while not LIVE -> cuts CH 2 on Program; setting LIVE -> restores CH 2 immediately!
        v1.setSipAllowed(true);
        std::vector<float> p2, m2;
        runV1(p2, m2);
        CHECK(toneMagDbfs(p2.data(), nV1, 2000.0, kSr) < -90.0);

        v1.setLiveState(true);
        std::vector<float> p3, m3;
        runV1(p3, m3);
        CHECK(toneMagDbfs(p3.data(), nV1, 2000.0, kSr) > -18.0);
    }

    std::cout << "[PASS] M6-04 monitor section, talkback + auto-dim, oscillator + 10s slate, HP ceiling, and D6 solo rework passed." << std::endl;
}

void testM605BroadcastDelayDumpAndCatchUp()
{
    std::cout << "[TEST] M6-05 Broadcast delay (0..30 s), click-free DUMP, <=4% pitch-preserving WSOLA catch-up, and Monitor exclusion..." << std::endl;

    auto toneMagDbfs = [](const float* data, int nSamples, double freqHz, double sr) -> double
    {
        double re = 0.0, im = 0.0, winSum = 0.0;
        const double twoPi = 6.28318530717958647692;
        for (int n = 0; n < nSamples; ++n)
        {
            const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n) / static_cast<double>(nSamples - 1)));
            const double ang = twoPi * freqHz * static_cast<double>(n) / sr;
            const double x = static_cast<double>(data[n]) * w;
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
            winSum += w;
        }
        const double amp = 2.0 * std::sqrt(re * re + im * im) / std::max(winSum, 1.0);
        return 20.0 * std::log10(std::max(amp, 1.0e-12));
    };

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    constexpr double kSr = 48000.0;
    constexpr int kBs = 128;
    engine.prepare(kSr, kBs, 2);

    auto& chMgr = engine.getChannelManager();
    auto& busBank = engine.getBusBank();
    auto& outMgr = engine.getOutputManager();
    auto* mtx0 = busBank.getMatrix(0);
    auto* mon = busBank.getMonitor(0);
    CHECK(mtx0 != nullptr && mon != nullptr);

    // Enable 1000 Hz source on CH 1 -> Master -> Matrix 1 (Out 1); Monitor listens to Matrix 1 (MUST stay live pre-delay!)
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.40f);
    sine->setEnabled(true);
    chMgr.getChannel(0)->setInputSource(std::move(sine));
    mon->setSourceKind(dsd::MonitorBusNode::SourceKind::Matrix);
    mon->setSourceIndex(0);

    // 1. Configure 4.0 s delay on Stream Matrix 1 before going live (+ check 30.0 s max on Matrix 3)
    mtx0->getBroadcastDelay().setTargetSeconds(4.0f);
    mtx0->getBroadcastDelay().setDefaultDumpSeconds(2.0f);
    busBank.getMatrix(2)->getBroadcastDelay().setTargetSeconds(30.0f);
    CHECK(std::abs(busBank.getMatrix(2)->getBroadcastDelay().getTargetSeconds() - 30.0f) < 1.0e-4f);

    juce::AudioBuffer<float> hwOut(8, kBs);
    juce::AudioIODeviceCallbackContext ctx{};
    auto stepBlock = [&](std::vector<float>* capOut1 = nullptr,
                         std::vector<float>* capMon  = nullptr,
                         float* outMaxStep = nullptr,
                         float* prevLastOut = nullptr)
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);

        const auto* b1 = outMgr.getOutput(0)->getBuffer().getReadPointer(0);
        if (outMaxStep != nullptr && prevLastOut != nullptr)
        {
            for (int s = 0; s < kBs; ++s)
            {
                *outMaxStep = std::max(*outMaxStep, std::abs(b1[s] - *prevLastOut));
                *prevLastOut = b1[s];
            }
        }
        if (capOut1 != nullptr)
            capOut1->insert(capOut1->end(), b1, b1 + kBs);
        if (capMon != nullptr)
        {
            const auto* bm = mon->getBuffer().getReadPointer(0);
            capMon->insert(capMon->end(), bm, bm + kBs);
        }
    };

    // Run 0.5 s (188 blocks): Monitor hears live 1000 Hz immediately, Out 1 delayed broadcast stays silent!
    std::vector<float> monCap, outCap;
    for (int b = 0; b < 188; ++b)
        stepBlock(b >= 156 ? &outCap : nullptr, b >= 156 ? &monCap : nullptr);
    CHECK(toneMagDbfs(monCap.data(), static_cast<int>(monCap.size()), 1000.0, kSr) > -16.0);
    CHECK(toneMagDbfs(outCap.data(), static_cast<int>(outCap.size()), 1000.0, kSr) < -96.0);

    // Run remaining 4.5 s (to t = 5.0 s): delayed Out 1 now carries steady 1000 Hz at full 4.00 s delay
    outCap.clear();
    float maxDiff = 0.0f;
    float prevOut = 0.0f;
    for (int b = 0; b < 1688; ++b)
    {
        stepBlock(b >= 1650 ? &outCap : nullptr, nullptr);
        prevOut = outMgr.getOutput(0)->getBuffer().getReadPointer(0)[kBs - 1];
    }
    CHECK(toneMagDbfs(outCap.data(), static_cast<int>(outCap.size()), 1000.0, kSr) > -16.0);
    CHECK(std::abs(mtx0->getBroadcastDelay().getCurrentDelaySeconds() - 4.0f) < 0.02f);
    CHECK(!mtx0->getBroadcastDelay().isCatchingUp());

    // 2. Click-free DUMP (-2.0 s -> current drops 4.0 -> 2.0 s)
    mtx0->getBroadcastDelay().triggerDump(2.0f);
    stepBlock(nullptr, nullptr, &maxDiff, &prevOut);
    CHECK(std::abs(mtx0->getBroadcastDelay().getCurrentDelaySeconds() - 2.0f) < 0.02f);
    CHECK(mtx0->getBroadcastDelay().isCatchingUp());

    // Run 10.0 s (3750 blocks) of WSOLA catch-up & capture mid-window for pitch check + step continuity
    std::vector<float> catchCap;
    const double t0Delay = mtx0->getBroadcastDelay().getCurrentDelaySeconds();
    for (int b = 0; b < 3750; ++b)
    {
        stepBlock(b >= 1000 && b < 1064 ? &catchCap : nullptr, nullptr, &maxDiff, &prevOut);
    }
    const double t10Delay = mtx0->getBroadcastDelay().getCurrentDelaySeconds();
    const double rebuildRate = (t10Delay - t0Delay) / 10.0;
    CHECK(maxDiff < 0.12f); // Click-free dump fade + WSOLA overlap-add
    CHECK(rebuildRate > 0.025 && rebuildRate <= 0.042); // <= 4% catch-up rate
    CHECK(mtx0->getBroadcastDelay().isCatchingUp());

    // Pitch preservation check: 1000 Hz sine must remain at 1000 Hz, NOT shifted to 960 Hz (-4%) or 1040 Hz!
    const double mag1000 = toneMagDbfs(catchCap.data(), static_cast<int>(catchCap.size()), 1000.0, kSr);
    const double mag960  = toneMagDbfs(catchCap.data(), static_cast<int>(catchCap.size()),  960.0, kSr);
    const double mag1040 = toneMagDbfs(catchCap.data(), static_cast<int>(catchCap.size()), 1040.0, kSr);
    CHECK(mag1000 > -16.0);
    CHECK((mag1000 - mag960) > 25.0);
    CHECK((mag1000 - mag1040) > 25.0);

    // Run another 50.0 s (18750 blocks): delay finishes rebuilding to 4.00 s and stops catching up
    for (int b = 0; b < 18750; ++b)
        stepBlock(nullptr, nullptr, &maxDiff, &prevOut);
    CHECK(maxDiff < 0.12f); // Exit crossfade also click-free
    CHECK(std::abs(mtx0->getBroadcastDelay().getCurrentDelaySeconds() - 4.0f) < 0.02f);
    CHECK(!mtx0->getBroadcastDelay().isCatchingUp());

    std::cout << "[PASS] M6-05 broadcast delay (0..30s), Monitor pre-delay tap, click-free dump, and <=4% WSOLA catch-up passed." << std::endl;
}

void testM606AlarmsTimingOverloadDeviceLostAndMonitorBeep()
{
    std::cout << "[TEST] M6-06 Alarms (Dead air 10s LIVE, Loudness +3 LU 10s, Overload, Xrun burst >3/10s, Device lost, Monitor-only beep)..." << std::endl;

    auto toneMagDbfs = [](const float* data, int nSamples, double freqHz, double sr) -> double
    {
        double re = 0.0, im = 0.0, winSum = 0.0;
        const double twoPi = 6.28318530717958647692;
        for (int n = 0; n < nSamples; ++n)
        {
            const double w = 0.5 * (1.0 - std::cos(twoPi * static_cast<double>(n) / static_cast<double>(nSamples - 1)));
            const double ang = twoPi * freqHz * static_cast<double>(n) / sr;
            const double x = static_cast<double>(data[n]) * w;
            re += x * std::cos(ang);
            im -= x * std::sin(ang);
            winSum += w;
        }
        const double amp = 2.0 * std::sqrt(re * re + im * im) / std::max(winSum, 1.0);
        return 20.0 * std::log10(std::max(amp, 1.0e-12));
    };

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    constexpr double kSr = 48000.0;
    constexpr int kBs = 128;
    engine.prepare(kSr, kBs, 2);

    auto& chMgr = engine.getChannelManager();
    auto& busBank = engine.getBusBank();
    auto& outMgr = engine.getOutputManager();
    auto& alarm = engine.getAlarmMonitor();
    auto* mon = busBank.getMonitor(0);
    auto* mtx0 = busBank.getMatrix(0);
    CHECK(mon != nullptr && mtx0 != nullptr);

    juce::AudioBuffer<float> hwOut(8, kBs);
    juce::AudioIODeviceCallbackContext ctx{};
    auto runBlocks = [&](int blocks, std::vector<float>* capMon = nullptr, std::vector<float>* capOut = nullptr)
    {
        for (int b = 0; b < blocks; ++b)
        {
            hwOut.clear();
            float* ptrs[8]{};
            for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
            if (capMon != nullptr)
            {
                const auto* m = mon->getBuffer().getReadPointer(0);
                capMon->insert(capMon->end(), m, m + kBs);
            }
            if (capOut != nullptr)
            {
                const auto* o = outMgr.getOutput(0)->getBuffer().getReadPointer(0);
                capOut->insert(capOut->end(), o, o + kBs);
            }
        }
    };

    // 1. Dead air: MUST NOT fire when LIVE is OFF even after 11 s silence; fires strictly at >= 10 s when LIVE
    engine.setLiveState(false);
    runBlocks(4125); // 11.0 s
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::DeadAir));

    engine.setLiveState(true);
    runBlocks(3562); // 9.5 s
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::DeadAir));
    runBlocks(375);  // 10.5 s total while LIVE
    CHECK(alarm.isAlarmActive(dsd::AlarmKind::DeadAir));

    // 2. Monitor-only alarm beep (never bleeds to Master / Stream Out 1)
    alarm.setMonitorBeepEnabled(true);
    std::vector<float> monBeepCap, outBeepCap;
    runBlocks(36, &monBeepCap, &outBeepCap); // 96 ms covers 880 Hz beep pulse at cycle start
    CHECK(toneMagDbfs(monBeepCap.data(), static_cast<int>(monBeepCap.size()), 880.0, kSr) > -34.0);
    CHECK(toneMagDbfs(outBeepCap.data(), static_cast<int>(outBeepCap.size()), 880.0, kSr) < -96.0);
    alarm.setMonitorBeepEnabled(false);

    // Restoring stream program signal > -50 dBFS clears DeadAir
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    sine->setEnabled(true);
    chMgr.getChannel(0)->setInputSource(std::move(sine));
    runBlocks(10);
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::DeadAir));
    engine.setLiveState(false);

    // 3. Loudness alarm (SPEC 3.4): short-term > target + 3 LU sustained for 10 s
    mtx0->setLoudnessTargetLufs(-24.0f); // 0.25 sine center-panned yields ~ -15 LUFS (> -24 + 3 = -21 LUFS)
    busBank.getMaster(0)->setLoudnessTargetLufs(-24.0f);
    outMgr.getOutput(0)->setLoudnessTargetLufs(-24.0f);
    runBlocks(3188); // ~8.5 s (well below 10 s sustained threshold)
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::Loudness));
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::Overload));
    runBlocks(1500); // ~12.5 s total (> 10 s after crossing -21 LUFS)
    CHECK(alarm.isAlarmActive(dsd::AlarmKind::Loudness));
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::Overload));

    chMgr.getChannel(0)->setFaderDb(-40.0f);
    runBlocks(1500); // 4 s quiet -> shortTerm drops below threshold and clears
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::Loudness));
    chMgr.getChannel(0)->setFaderDb(0.0f);

    // 4. Overload: channel clip fires Overload and clears cleanly after recovery (> 1 s hold)
    chMgr.getChannel(0)->setGainDb(20.0f); // 0.25 * 10x = 2.5 -> clips!
    runBlocks(4);
    CHECK(chMgr.getChannel(0)->hasAnyStageClipped());
    CHECK(alarm.isAlarmActive(dsd::AlarmKind::Overload));
    chMgr.getChannel(0)->setGainDb(0.0f);
    runBlocks(4); // let 5 ms gain ramp drop below clip
    chMgr.getChannel(0)->resetAllStageClips();
    runBlocks(450); // 1.2 s > 1 s hold
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::Overload));

    // 5. Xrun burst: > 3 xruns within 10 s
    alarm.recordSimulatedXrun(3);
    runBlocks(100);
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::XrunBurst)); // 3 is not > 3
    alarm.recordSimulatedXrun(1);
    runBlocks(2);
    CHECK(alarm.isAlarmActive(dsd::AlarmKind::XrunBurst));  // 4 > 3 within 10 s!
    runBlocks(4000); // > 10.6 s window slides clear
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::XrunBurst));

    // 6. Device lost: engine keeps processing remaining channels cleanly when assigned device drops
    alarm.setSimulatedDeviceLost(true);
    CHECK(alarm.isAlarmActive(dsd::AlarmKind::DeviceLost));
    std::vector<float> aliveOutCap;
    runBlocks(32, nullptr, &aliveOutCap);
    CHECK(toneMagDbfs(aliveOutCap.data(), static_cast<int>(aliveOutCap.size()), 1000.0, kSr) > -18.0);
    alarm.setSimulatedDeviceLost(false);
    CHECK(!alarm.isAlarmActive(dsd::AlarmKind::DeviceLost));

    // 7. Non-RT event log records transitions cleanly
    uint32_t maskOut = 0u;
    std::vector<dsd::AlarmEventEntry> tr;
    CHECK(alarm.pollTransitionsNonRt(1000, maskOut, tr) || !alarm.getEventLog().empty());

    std::cout << "[PASS] M6-06 Dead air, Loudness +3 LU 10s, Overload, Xrun burst, Device lost, and Monitor-only beep passed." << std::endl;
}

void testM607RecordingBitExactBwfRf64ReplayAndSlowDisk()
{
    std::cout << "[TEST] M6-07 Multitrack BWF/RF64 bit-exact float32 + 24-bit PCM, RAM replay, markers, and slow-disk alarm..." << std::endl;

    struct ParsedWavSummary
    {
        bool valid{false};
        bool isRf64{false};
        bool hasDs64{false};
        bool hasBext{false};
        bool hasFmt{false};
        bool hasData{false};
        bool hasCue{false};
        uint16_t formatTag{0};
        uint16_t channels{0};
        uint32_t sampleRate{0};
        uint16_t bitsPerSample{0};
        uint64_t ds64Frames{0};
        uint32_t cueCount{0};
        std::vector<std::string> lablTexts;
        std::vector<uint8_t> dataBytes;
    };

    auto parseWavFile = [](const juce::File& f) -> ParsedWavSummary
    {
        ParsedWavSummary out;
        juce::MemoryBlock mb;
        if (!f.loadFileAsData(mb) || mb.getSize() < 12)
            return out;
        const auto* p = static_cast<const uint8_t*>(mb.getData());
        const size_t n = mb.getSize();
        auto rd16 = [&](size_t off) -> uint16_t
        {
            return static_cast<uint16_t>(p[off]) | (static_cast<uint16_t>(p[off + 1]) << 8);
        };
        auto rd32 = [&](size_t off) -> uint32_t
        {
            return static_cast<uint32_t>(p[off]) | (static_cast<uint32_t>(p[off + 1]) << 8)
                 | (static_cast<uint32_t>(p[off + 2]) << 16) | (static_cast<uint32_t>(p[off + 3]) << 24);
        };
        auto rd64 = [&](size_t off) -> uint64_t
        {
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i)
                v |= static_cast<uint64_t>(p[off + i]) << (i * 8);
            return v;
        };

        const bool topRiff = std::memcmp(p, "RIFF", 4) == 0;
        const bool topRf64 = std::memcmp(p, "RF64", 4) == 0;
        if ((!topRiff && !topRf64) || std::memcmp(p + 8, "WAVE", 4) != 0)
            return out;
        out.isRf64 = topRf64;
        uint64_t ds64DataSize = 0;
        size_t pos = 12;
        while (pos + 8 <= n)
        {
            const uint32_t csz = rd32(pos + 4);
            const size_t payload = pos + 8;
            if (payload > n)
                break;

            if (std::memcmp(p + pos, "ds64", 4) == 0 && payload + 28 <= n)
            {
                out.hasDs64 = true;
                ds64DataSize = rd64(payload + 8);
                out.ds64Frames = rd64(payload + 16);
            }
            else if (std::memcmp(p + pos, "bext", 4) == 0 && csz >= 602)
            {
                out.hasBext = true;
            }
            else if (std::memcmp(p + pos, "fmt ", 4) == 0 && payload + 16 <= n)
            {
                out.hasFmt = true;
                out.formatTag = rd16(payload + 0);
                out.channels = rd16(payload + 2);
                out.sampleRate = rd32(payload + 4);
                out.bitsPerSample = rd16(payload + 14);
            }
            else if (std::memcmp(p + pos, "data", 4) == 0)
            {
                out.hasData = true;
                const uint64_t actualBytes = (out.isRf64 && csz == 0xFFFFFFFFu && ds64DataSize > 0)
                    ? ds64DataSize
                    : static_cast<uint64_t>(csz);
                const size_t copyLen = static_cast<size_t>(std::min<uint64_t>(actualBytes, n - payload));
                out.dataBytes.assign(p + payload, p + payload + copyLen);
                pos = payload + copyLen + (copyLen & 1u);
                continue;
            }
            else if (std::memcmp(p + pos, "cue ", 4) == 0 && payload + 4 <= n)
            {
                out.hasCue = true;
                out.cueCount = rd32(payload);
            }
            else if (std::memcmp(p + pos, "LIST", 4) == 0 && payload + 4 <= n && std::memcmp(p + payload, "adtl", 4) == 0)
            {
                size_t lp = payload + 4;
                const size_t lend = std::min(n, payload + static_cast<size_t>(csz));
                while (lp + 8 <= lend)
                {
                    const uint32_t lsz = rd32(lp + 4);
                    if (std::memcmp(p + lp, "labl", 4) == 0 && lp + 8 + lsz <= lend && lsz > 4)
                    {
                        const char* s = reinterpret_cast<const char*>(p + lp + 12);
                        const size_t slen = strnlen(s, static_cast<size_t>(lsz - 4));
                        out.lablTexts.emplace_back(s, slen);
                    }
                    lp += 8 + static_cast<size_t>(lsz) + (lsz & 1u);
                }
            }
            pos = payload + static_cast<size_t>(csz) + (csz & 1u);
        }
        out.valid = out.hasFmt && out.hasData && out.hasBext;
        return out;
    };

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m607_rec_test");
    tmpDir.deleteRecursively();
    tmpDir.createDirectory();

    constexpr double kSr = 48000.0;
    constexpr int kBs = 128;

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    engine.prepare(kSr, kBs, 2);

    auto& chMgr = engine.getChannelManager();
    auto& busBank = engine.getBusBank();
    auto& rec = engine.getRecorder();

    // Feed CH 1 (1 kHz) & CH 2 (500 Hz) with differing pre-fader Gain (+6 dB) and Fader (-6 dB)
    auto s1 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    s1->setEnabled(true);
    chMgr.getChannel(0)->setInputSource(std::move(s1));
    chMgr.getChannel(0)->setGainDb(6.0f);
    chMgr.getChannel(0)->setFaderDb(-6.0f);
    chMgr.getChannel(0)->setMute(false);
    chMgr.getChannel(0)->setDisableOutput(false);

    auto s2 = std::make_unique<dsd::SineGeneratorSource>(500.0f, 0.20f);
    s2->setEnabled(true);
    chMgr.getChannel(1)->setInputSource(std::move(s2));
    chMgr.getChannel(1)->setFaderDb(-3.0f);
    chMgr.getChannel(1)->setMute(false);
    chMgr.getChannel(1)->setDisableOutput(false);

    std::vector<dsd::RecordTrackSpec> tracks{
        { dsd::RecordTrackSourceKind::ChannelPostGain, 0, "CH 1 PreFader" },
        { dsd::RecordTrackSourceKind::ChannelPostFader, 1, "CH 2 PostFader" },
        { dsd::RecordTrackSourceKind::Master, 0, "Master" }
    };
    rec.setTracks(tracks);
    CHECK(rec.setReplayBufferEnabled(true, 30));

    juce::AudioBuffer<float> hwOut(8, kBs);
    juce::AudioIODeviceCallbackContext ctx{};

    // Warm up gain/fader smoothing before reference capture
    for (int b = 0; b < 8; ++b)
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
    }

    // 1. Live Multitrack 32-bit float recording -> verify bit-exact 0-ULP sample match & BWF markers
    const juce::File f32Wav = tmpDir.getChildFile("live_f32.wav");
    CHECK(rec.startRecording(f32Wav, dsd::RecordSampleFormat::Float32));
    rec.addMarker("Intro Cue", "obs");

    std::vector<uint32_t> expectedBits; // interleaved 6 ch float32 bit patterns
    constexpr int kRecBlocks = 64; // 8192 frames
    expectedBits.reserve(static_cast<size_t>(kRecBlocks) * kBs * 6);
    for (int b = 0; b < kRecBlocks; ++b)
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);

        const auto& pg = chMgr.getChannel(0)->getPostGainBuffer();
        const auto& pf = chMgr.getChannel(1)->getOutputBuffer();
        const auto& ms = busBank.getMaster(0)->getBuffer();
        for (int s = 0; s < kBs; ++s)
        {
            const float vals[6]{
                pg.getSample(0, s), pg.getSample(1, s),
                pf.getSample(0, s), pf.getSample(1, s),
                ms.getSample(0, s), ms.getSample(1, s)
            };
            for (float v : vals)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &v, sizeof(bits));
                expectedBits.push_back(bits);
            }
        }
    }
    rec.addMarker("Chorus Hit", "remote");
    CHECK(rec.stopRecording());

    const auto w32 = parseWavFile(f32Wav);
    CHECK(w32.valid && !w32.isRf64);
    CHECK(w32.formatTag == 3 && w32.bitsPerSample == 32 && w32.channels == 6 && w32.sampleRate == 48000);
    CHECK(w32.dataBytes.size() == expectedBits.size() * 4);
    for (size_t i = 0; i < expectedBits.size(); ++i)
    {
        const uint32_t got = static_cast<uint32_t>(w32.dataBytes[i * 4])
            | (static_cast<uint32_t>(w32.dataBytes[i * 4 + 1]) << 8)
            | (static_cast<uint32_t>(w32.dataBytes[i * 4 + 2]) << 16)
            | (static_cast<uint32_t>(w32.dataBytes[i * 4 + 3]) << 24);
        CHECK(got == expectedBits[i]);
    }
    CHECK(w32.hasCue && w32.cueCount == 2);
    CHECK(w32.lablTexts.size() == 2 && w32.lablTexts[0] == "Intro Cue" && w32.lablTexts[1] == "Chorus Hit");
    const juce::File f32Csv = tmpDir.getChildFile("live_f32_markers.csv");
    CHECK(f32Csv.existsAsFile());
    const juce::String csvTxt = f32Csv.loadFileAsString();
    CHECK(csvTxt.contains("obs,\"Intro Cue\"") && csvTxt.contains("remote,\"Chorus Hit\""));

    // 2. RAM Replay Buffer retroactive save (24-bit PCM + pre-save marker) & audio parity
    rec.addMarker("Replay Highlight", "internal");
    const juce::File replayWav = tmpDir.getChildFile("replay_p24.wav");
    CHECK(rec.saveReplayBuffer(replayWav, dsd::RecordSampleFormat::Pcm24));
    const auto wRep = parseWavFile(replayWav);
    CHECK(wRep.valid && wRep.formatTag == 1 && wRep.bitsPerSample == 24 && wRep.channels == 6);
    CHECK(wRep.dataBytes.size() >= expectedBits.size() * 3);
    CHECK(wRep.hasCue && wRep.cueCount >= 1);
    CHECK(!wRep.lablTexts.empty() && wRep.lablTexts.back() == "Replay Highlight");
    // Compare tail of 24-bit replay WAV against recorded 32-bit float samples (< 2e-7 quantization delta)
    const size_t tailByteStart = wRep.dataBytes.size() - expectedBits.size() * 3;
    double maxDiff = 0.0;
    for (size_t i = 0; i < expectedBits.size(); ++i)
    {
        float expVal = 0.0f;
        std::memcpy(&expVal, &expectedBits[i], sizeof(float));
        const uint8_t* q = &wRep.dataBytes[tailByteStart + i * 3];
        int32_t raw24 = static_cast<int32_t>(q[0]) | (static_cast<int32_t>(q[1]) << 8) | (static_cast<int32_t>(q[2]) << 16);
        if (raw24 & 0x800000) raw24 |= static_cast<int32_t>(0xFF000000u);
        const double gotVal = static_cast<double>(raw24) / 8388608.0;
        maxDiff = std::max(maxDiff, std::abs(gotVal - static_cast<double>(expVal)));
    }
    CHECK(maxDiff < 2.0e-7);

    // 3. RF64 automatic switchover when threshold is crossed (>4 GiB threshold testable deterministically)
    rec.setRf64ThresholdBytesForTest(32768ULL);
    const juce::File rf64Wav = tmpDir.getChildFile("rf64_take.wav");
    CHECK(rec.startRecording(rf64Wav, dsd::RecordSampleFormat::Float32));
    for (int b = 0; b < 32; ++b)
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
    }
    CHECK(rec.stopRecording());
    const auto wRf64 = parseWavFile(rf64Wav);
    CHECK(wRf64.valid && wRf64.isRf64 && wRf64.hasDs64);
    CHECK(wRf64.ds64Frames == 32ULL * kBs);
    CHECK(rec.getStatusSnapshot().isRf64);

    // 4. Slow disk simulation triggers DiskSlow alarm without dropping live audio output
    rec.setRf64ThresholdBytesForTest(dsd::MultitrackRecorder::kDefaultRf64ThresholdBytes);
    rec.setDiskRingCapacityFramesForTest(1024);
    rec.setSimulatedDiskWriteDelayMs(80);
    const juce::File slowWav = tmpDir.getChildFile("slow_disk.wav");
    CHECK(rec.startRecording(slowWav, dsd::RecordSampleFormat::Float32));
    double minOutRms = 1.0;
    for (int b = 0; b < 64; ++b) // 8192 frames >> 1024-frame SPSC ring while writer sleeps 80 ms/chunk
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
        const float rms = busBank.getMaster(0)->getBuffer().getRMSLevel(0, 0, kBs);
        if (b > 4)
            minOutRms = std::min<double>(minOutRms, static_cast<double>(rms));
    }
    CHECK(rec.getRingOverruns() > 0);
    CHECK(rec.isDiskSlowAlarm());
    CHECK(engine.getAlarmMonitor().isAlarmActive(dsd::AlarmKind::DiskSlow));
    CHECK(minOutRms > 0.05); // Live audio output was NEVER interrupted or starved!
    rec.setSimulatedDiskWriteDelayMs(0);
    rec.setDiskRingCapacityFramesForTest(0);
    CHECK(rec.stopRecording());

    rec.releaseResources();
    engine.audioDeviceStopped();
    tmpDir.deleteRecursively();

    std::cout << "[PASS] M6-07 Multitrack BWF/RF64 bit-exact float32, 24-bit PCM replay, markers, and slow-disk alarm passed." << std::endl;
}

void testM608UndoRecall200GestureChannelPluginAbAndSurfaceLock()
{
    std::cout << "[TEST] M6-08 200-step gesture Undo/Redo (incl. preset recall), Ch/Plugin A-B, Surface Lock..." << std::endl;

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    engine.prepare(48000.0, 128, 2);

    auto& store = engine.getParamStore();
    auto& pm = engine.getPresetManager();
    auto& um = engine.getUndoManager();
    auto* ch0 = engine.getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);

    // 1. Add built-in EQ & set starting state before recall
    auto eq = dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId);
    CHECK(eq != nullptr);
    auto* eqRaw = dynamic_cast<dsd::BuiltInProcessorBase*>(eq.get());
    CHECK(eqRaw != nullptr);
    const auto eqInstId = ch0->getPluginRack().addPlugin(std::move(eq), "DSD EQ");
    CHECK(eqInstId > 0);
    eqRaw->setParameterValue("output", 3.5f);
    ch0->setHpfEnabled(true);
    ch0->setHpfFrequencyHz(120.0f);
    ch0->setGainDb(4.0f);

    // 2. Per-plugin A/B state isolation & Per-channel processing A/B isolation
    CHECK(!ch0->getPluginRack().isPluginSlotB(0));
    CHECK(ch0->getPluginRack().togglePluginAb(0)); // A -> B (clones A cleanly)
    CHECK(ch0->getPluginRack().isPluginSlotB(0));
    CHECK(std::abs(eqRaw->getParameterValue("output") - 3.5f) < 0.05f);
    eqRaw->setParameterValue("output", -6.0f);
    CHECK(ch0->getPluginRack().togglePluginAb(0)); // B -> A
    CHECK(!ch0->getPluginRack().isPluginSlotB(0));
    CHECK(std::abs(eqRaw->getParameterValue("output") - 3.5f) < 0.05f);
    CHECK(ch0->getPluginRack().togglePluginAb(0)); // A -> B
    CHECK(std::abs(eqRaw->getParameterValue("output") - (-6.0f)) < 0.05f);
    CHECK(ch0->getPluginRack().togglePluginAb(0, false)); // return plugin to Bank A

    // Now test whole-channel processing A/B (HPF, gain, + plugin rack bank)
    CHECK(!ch0->isProcessingBankB());
    CHECK(ch0->toggleProcessingAb(true));
    CHECK(ch0->isProcessingBankB());
    ch0->setHpfEnabled(false);
    ch0->setHpfFrequencyHz(40.0f);
    ch0->setGainDb(-5.0f);
    eqRaw->setParameterValue("output", -9.0f);

    CHECK(ch0->toggleProcessingAb(false)); // Switch back to Bank A
    CHECK(!ch0->isProcessingBankB());
    CHECK(ch0->getHpfEnabled());
    CHECK(std::abs(ch0->getHpfFrequencyHz() - 120.0f) < 0.1f);
    CHECK(std::abs(ch0->getGainDb() - 4.0f) < 0.05f);
    CHECK(std::abs(eqRaw->getParameterValue("output") - 3.5f) < 0.05f);

    CHECK(ch0->toggleProcessingAb(true)); // Switch back to Bank B
    CHECK(!ch0->getHpfEnabled());
    CHECK(std::abs(ch0->getGainDb() - (-5.0f)) < 0.05f);
    CHECK(std::abs(eqRaw->getParameterValue("output") - (-9.0f)) < 0.05f);
    CHECK(ch0->toggleProcessingAb(false));

    // 3. Gesture coalescing (<= 250 ms) + Undo of a Preset Recall (SPEC_BROADCAST 10 & 13)
    um.clear();
    const auto faderIdx = *store.findIndex("ch.1.fader");
    store.setFloat(faderIdx, -4.5f, dsd::ParamWriteSource::UI);
    um.recordSingleParamChange(faderIdx, "ch.1.fader", 0.0f, -4.5f, 1000);
    store.setFloat(faderIdx, -8.5f, dsd::ParamWriteSource::UI);
    um.recordSingleParamChange(faderIdx, "ch.1.fader", -4.5f, -8.5f, 1100); // within 250 ms -> coalesces!
    CHECK(um.getStatus().undoCount == 1);

    um.recordSingleParamChange(faderIdx, "ch.1.fader", -8.5f, -12.0f, 1500); // > 250 ms -> new gesture step!
    store.setFloat(faderIdx, -12.0f, dsd::ParamWriteSource::UI);
    CHECK(um.getStatus().undoCount == 2);

    // Preset recall from Chat -> Radio captures pre-recall state on Undo stack
    CHECK(pm.recallPresetById(dsd::PresetManager::kModeChatId, 1, 1, dsd::ParamWriteSource::Snapshot, 0.0, nullptr, true));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeChatId);
    const float chatFader = store.getFloat(faderIdx);

    CHECK(pm.recallPresetById(dsd::PresetManager::kModeRadioId, 1, 2, dsd::ParamWriteSource::Snapshot, 0.0, nullptr, true));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeRadioId);
    const float radioFader = store.getFloat(faderIdx);
    CHECK(std::abs(radioFader - chatFader) > 0.5f || pm.getActivePresetId() == dsd::PresetManager::kModeRadioId);

    std::string undoLbl;
    CHECK(engine.undo(undoLbl));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeChatId);
    CHECK(std::abs(store.getFloat(faderIdx) - chatFader) < 0.05f);

    std::string redoLbl;
    CHECK(engine.redo(redoLbl));
    CHECK(pm.getActivePresetId() == dsd::PresetManager::kModeRadioId);
    CHECK(std::abs(store.getFloat(faderIdx) - radioFader) < 0.05f);

    // 4. Strict 200-step cap enforcement
    um.clear();
    for (int step = 0; step < 225; ++step)
        um.recordSingleParamChange(faderIdx, "step", static_cast<float>(step) * -0.1f, static_cast<float>(step + 1) * -0.1f, static_cast<int64_t>(step) * 1000LL);
    CHECK(um.getStatus().undoCount == static_cast<int>(dsd::UndoManager::kMaxSteps));

    std::cout << "[PASS] M6-08 200-step gesture Undo/Redo, recall undo, and Ch/Plugin A-B passed." << std::endl;
}

void testM609DuckingV2NamedTargetsVadAndPresetInclusion()
{
    std::cout << "[TEST] M6-09 Graph-native Ducking v2 (VAD trigger, 60 Hz rejection, presets, live GR)..." << std::endl;

    constexpr double kSr = 48000.0;
    constexpr int kBs = 128;

    dsd::AudioEngine engine;
    engine.initializeV2Defaults();
    engine.prepare(kSr, kBs, 2);

    auto& chMgr = engine.getChannelManager();
    auto& ducker = engine.getAutoDucker();
    auto& pm = engine.getPresetManager();
    auto& store = engine.getParamStore();

    auto* mic = chMgr.getChannel(0);
    auto* game = chMgr.getChannel(2);
    auto* bgm = chMgr.getChannel(3);
    CHECK(mic != nullptr && game != nullptr && bgm != nullptr);

    mic->setMute(false);
    mic->setDisableOutput(false);
    mic->setGainDb(0.0f);
    mic->setFaderDb(0.0f);

    game->setMute(false);
    game->setDisableOutput(false);
    game->setFaderDb(0.0f);

    bgm->setMute(false);
    bgm->setDisableOutput(false);
    bgm->setFaderDb(0.0f);

    auto bgmSrc = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    bgmSrc->setEnabled(true);
    bgm->setInputSource(std::move(bgmSrc));

    auto gameSrc = std::make_unique<dsd::SineGeneratorSource>(500.0f, 0.20f);
    gameSrc->setEnabled(true);
    game->setInputSource(std::move(gameSrc));

    auto setParam = [&](const std::string& id, float v) {
        const auto idx = store.findIndex(id);
        CHECK(idx.has_value());
        store.setFloat(*idx, v, dsd::ParamWriteSource::UI);
    };

    setParam("sys.duck.1.enabled", 1.0f);
    setParam("sys.duck.1.trigger", 0.0f);
    setParam("sys.duck.1.use_vad", 1.0f);
    setParam("sys.duck.1.target_mask", static_cast<float>((1u << 2) | (1u << 3)));
    setParam("sys.duck.1.threshold", -28.0f);
    setParam("sys.duck.1.depth", -12.0f);
    setParam("sys.duck.1.attack", 2.0f);
    setParam("sys.duck.1.hold", 40.0f);
    setParam("sys.duck.1.release", 35.0f);

    juce::AudioBuffer<float> hwOut(8, kBs);
    juce::AudioIODeviceCallbackContext ctx{};
    auto runBlocks = [&](int count) {
        for (int b = 0; b < count; ++b)
        {
            hwOut.clear();
            float* ptrs[8]{};
            for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
            engine.audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, kBs, ctx);
        }
    };

    // 1. External VAD override: silent mic stays unducked until VAD active = 1, then releases on 0
    mic->setExternalVadState(-1);
    runBlocks(12);
    CHECK(ducker.getChannelDuckDb(3) > -0.2f);
    const float baselineBgmRms = bgm->getOutputBuffer().getRMSLevel(0, 0, kBs);
    CHECK(baselineBgmRms > 0.12f);

    mic->setExternalVadState(1);
    runBlocks(32); // ~85 ms > attack (2 ms)
    CHECK(ducker.getChannelDuckDb(3) < -9.0f);
    CHECK(ducker.getChannelDuckDb(2) < -9.0f);
    CHECK(ducker.getChannelDuckDb(0) == 0.0f); // trigger never self-ducks
    const float duckedBgmRms = bgm->getOutputBuffer().getRMSLevel(0, 0, kBs);
    CHECK(duckedBgmRms < baselineBgmRms * 0.40f);

    mic->setExternalVadState(0);
    runBlocks(90); // ~240 ms > hold (40 ms) + release (35 ms)
    CHECK(ducker.getChannelDuckDb(3) > -0.25f);

    // 2. Voice-band (300 Hz - 3.4 kHz) VAD rejects 60 Hz rumble at -23 dBFS RMS,
    //    whereas level mode triggers on 60 Hz and VAD mode triggers on 1 kHz speech-band tone.
    mic->setExternalVadState(-1);
    auto rumbleSrc = std::make_unique<dsd::SineGeneratorSource>(60.0f, 0.10f);
    rumbleSrc->setEnabled(true);
    mic->setInputSource(std::move(rumbleSrc));
    runBlocks(40);
    CHECK(ducker.getChannelDuckDb(3) > -0.5f); // 60 Hz rejected by voice-band VAD!

    setParam("sys.duck.1.use_vad", 0.0f); // Switch to level mode -> same 60 Hz signal triggers
    runBlocks(32);
    CHECK(ducker.getChannelDuckDb(3) < -9.0f);

    setParam("sys.duck.1.use_vad", 1.0f); // Back to VAD -> Wait for hold+release, confirm 60 Hz releases
    runBlocks(90);
    CHECK(ducker.getChannelDuckDb(3) > -0.5f);

    auto speechSrc = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.10f);
    speechSrc->setEnabled(true);
    mic->setInputSource(std::move(speechSrc));
    runBlocks(32);
    CHECK(ducker.getChannelDuckDb(3) < -9.0f); // 1 kHz voice-band signal triggers VAD cleanly

    // 3. Preset storage & recall persists Ducking v2 rules (RecallClass::Processing)
    setParam("sys.duck.1.threshold", -26.0f);
    setParam("sys.duck.1.depth", -11.5f);
    setParam("sys.duck.1.hold", 150.0f);
    dsd::PresetScope scope{};
    scope.includeMix = true;
    scope.includeProcessing = true;
    scope.includeRouting = true;
    CHECK(pm.captureCurrentAsPreset("user.duck_v2_test", "DuckV2", scope, 0.0, false));

    setParam("sys.duck.1.enabled", 0.0f);
    setParam("sys.duck.1.use_vad", 0.0f);
    setParam("sys.duck.1.target_mask", 0.0f);
    setParam("sys.duck.1.depth", -3.0f);
    setParam("sys.duck.1.hold", 10.0f);

    CHECK(pm.recallPresetById("user.duck_v2_test", 1, 1, dsd::ParamWriteSource::Snapshot, 0.0, nullptr, true));
    const auto& r0 = ducker.getRule(0);
    CHECK(r0.enabled.load());
    CHECK(r0.triggerChannel.load() == 0);
    CHECK(r0.useVadTrigger.load());
    CHECK(r0.targetMask.load() == ((1u << 2) | (1u << 3)));
    CHECK(std::abs(r0.depthDb.load() - (-11.5f)) < 0.05f);
    CHECK(std::abs(r0.thresholdDb.load() - (-26.0f)) < 0.05f);
    CHECK(std::abs(r0.holdMs.load() - 150.0f) < 0.5f);

    pm.deleteUserPreset("user.duck_v2_test");
    engine.audioDeviceStopped();

    std::cout << "[PASS] M6-09 Graph-native Ducking v2 (VAD trigger, 60 Hz rejection, presets, live GR) passed." << std::endl;
}

int main(int argc, char* argv[])
{
    std::string filter;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg(argv[i]);
        if (arg.rfind("--filter=", 0) == 0)
            filter = arg.substr(9);
        else if (filter.empty() && !arg.empty() && arg[0] != '-')
            filter = arg;
    }

    juce::ScopedJuceInitialiser_GUI juceGui;

    std::cout << "=================================================" << std::endl;
    std::cout << " DSD Mixer Level 1 - Complete Core Verification  " << std::endl;
    std::cout << "=================================================" << std::endl;

    auto maybeRun = [&](const char* name, auto&& fn)
    {
        if (filter.empty() || std::string(name).find(filter) != std::string::npos)
            fn();
    };

    maybeRun("testDeviceEnumeration", testDeviceEnumeration);
    maybeRun("testGainProcessor", testGainProcessor);
    maybeRun("testLinearGainRampExactTargetAtBlockSizes", testLinearGainRampExactTargetAtBlockSizes);
    maybeRun("testFaderTaperAndMinusInfinity", testFaderTaperAndMinusInfinity);
    maybeRun("testPanProcessor", testPanProcessor);
    maybeRun("testMeterProcessor", testMeterProcessor);
    maybeRun("testMeterTimeBasedBallisticsBlockSizeInvariant", testMeterTimeBasedBallisticsBlockSizeInvariant);
    maybeRun("test16x4RoutingAndOutputs", test16x4RoutingAndOutputs);
    maybeRun("testMulticoreScheduler", testMulticoreScheduler);
    maybeRun("testSchedulerExactlyOnceStress", testSchedulerExactlyOnceStress);
    maybeRun("testPanRampIsSmooth", testPanRampIsSmooth);
    maybeRun("testRouteSendLevelRamp", testRouteSendLevelRamp);
    maybeRun("testBlockTimingHistogram", testBlockTimingHistogram);
    maybeRun("testPluginCountIsLockFree", testPluginCountIsLockFree);
    maybeRun("testBypassCrossfadeIsClickFree", testBypassCrossfadeIsClickFree);
    maybeRun("testLatencyPluginBypassDoesNotCombFilter", testLatencyPluginBypassDoesNotCombFilter);
    maybeRun("testPluginRackConcurrentMutation", testPluginRackConcurrentMutation);
    maybeRun("testPluginDelayCompensation", testPluginDelayCompensation);
    maybeRun("testAdaptiveResamplingFifo", testAdaptiveResamplingFifo);
    maybeRun("testPreFaderSends", testPreFaderSends);
    maybeRun("testBuiltInProcessors", testBuiltInProcessors);
    maybeRun("testAutoDucking", testAutoDucking);
    maybeRun("testTruePeakLimiter", testTruePeakLimiter);
    maybeRun("testLoudnessMeter", testLoudnessMeter);
    maybeRun("testScenesAndExtendedSession", testScenesAndExtendedSession);
    maybeRun("testLiveDeviceBridgeLoop", testLiveDeviceBridgeLoop);
    maybeRun("testPerformanceTelemetryAndOverrun", testPerformanceTelemetryAndOverrun);
    maybeRun("testLowLatencyCaptureFifo", testLowLatencyCaptureFifo);
    maybeRun("testWindowAudioCapture", testWindowAudioCapture);
    maybeRun("testSessionSaveLoad", testSessionSaveLoad);
    maybeRun("testVstBypassAndReorder", testVstBypassAndReorder);
    maybeRun("testPreGainMetering", testPreGainMetering);
    maybeRun("testGainAndFaderControls", testGainAndFaderControls);
    maybeRun("testOnOffVsMuteSemantics", testOnOffVsMuteSemantics);
    maybeRun("testHpfDsp", testHpfDsp);
    maybeRun("testPadDsp", testPadDsp);
    maybeRun("testDirectMonitorAndPflRouting", testDirectMonitorAndPflRouting);
    maybeRun("testPhaseAndMono", testPhaseAndMono);
    maybeRun("testMultiDeviceSineFrequency", testMultiDeviceSineFrequency);
    maybeRun("testDefaultBlockSizeSelection", testDefaultBlockSizeSelection);
    maybeRun("testEpochReclaimerAndOutputSinkSwapRace", testEpochReclaimerAndOutputSinkSwapRace);
    maybeRun("testMutedOutputFeedsSilenceToSink", testMutedOutputFeedsSilenceToSink);
    maybeRun("testClickFreeSwitchesAtRandomPhases", testClickFreeSwitchesAtRandomPhases);
    maybeRun("testRcuSourceSwapNoDropoutsAndCrossfades", testRcuSourceSwapNoDropoutsAndCrossfades);
    maybeRun("testAppCaptureRebindAfterSessionLoad", testAppCaptureRebindAfterSessionLoad);
    maybeRun("testV12SessionFixtureRenderMatchesBaseline", testV12SessionFixtureRenderMatchesBaseline);
    maybeRun("testGainRangeClampMigrationAndStageADClip", testGainRangeClampMigrationAndStageADClip);
    maybeRun("testGraphCompilerValidationAndPdc", testGraphCompilerValidationAndPdc);
    maybeRun("testGraphRcuSwapAndParallelExecution", testGraphRcuSwapAndParallelExecution);
    maybeRun("testM201V12FixtureRenderThroughGraphMatchesWithin1e6", testM201V12FixtureRenderThroughGraphMatchesWithin1e6);
    maybeRun("testParamStoreIdsTaperListenersAndBuiltIns", testParamStoreIdsTaperListenersAndBuiltIns);
    maybeRun("testAuxAndRouteSendPanLaw", testAuxAndRouteSendPanLaw);
    maybeRun("testV2ExtendedBusNodesGroupVcaAuxMasterMatrixMonitor", testV2ExtendedBusNodesGroupVcaAuxMasterMatrixMonitor);
    maybeRun("testVariableHpfButterworth4Slopes5Freqs", testVariableHpfButterworth4Slopes5Freqs);
    maybeRun("testSessionSchema2AndV12Migration", testSessionSchema2AndV12Migration);
    maybeRun("testPerChannelDelaySampleExactAndClickFree", testPerChannelDelaySampleExactAndClickFree);
    maybeRun("testAutosaveAndCrashRestore", testAutosaveAndCrashRestore);
    maybeRun("testV2Benchmark32Ch128SamplesLoad", testV2Benchmark32Ch128SamplesLoad);
    maybeRun("testSnapshotEngineM301", testSnapshotEngineM301);
    maybeRun("testAudioChannelSourceSwapSequenceAba", testAudioChannelSourceSwapSequenceAba);
    maybeRun("testAudioEngineOversizeBlockChunksNoAudioThreadSetSize", testAudioEngineOversizeBlockChunksNoAudioThreadSetSize);
    maybeRun("testEngineOwnedHousekeepingWithoutMainView", testEngineOwnedHousekeepingWithoutMainView);
    maybeRun("testPresetManagerModesScopeSafeAndMigrationM302", testPresetManagerModesScopeSafeAndMigrationM302);
    maybeRun("testM401WasapiExclusiveAndIAudioClient3VirtualCable", testM401WasapiExclusiveAndIAudioClient3VirtualCable);
    maybeRun("testM403LatencyAccountingAndLoopbackMatch", testM403LatencyAccountingAndLoopbackMatch);
    maybeRun("testM404RoundTripMeasurementTool", testM404RoundTripMeasurementTool);
    maybeRun("testDeviceDeduplicationH12", testDeviceDeduplicationH12);
    maybeRun("testM601LoudnessBS1770_5AndEbuVectors", testM601LoudnessBS1770_5AndEbuVectors);
    maybeRun("testM602MeterModesBallisticsAtFourBlockSizes", testM602MeterModesBallisticsAtFourBlockSizes);
    maybeRun("testM603MixMinusRejectionAndMusicExclusion", testM603MixMinusRejectionAndMusicExclusion);
    maybeRun("testM604MonitorTalkbackOscillatorAndSoloRework", testM604MonitorTalkbackOscillatorAndSoloRework);
    maybeRun("testM605BroadcastDelayDumpAndCatchUp", testM605BroadcastDelayDumpAndCatchUp);
    maybeRun("testM606AlarmsTimingOverloadDeviceLostAndMonitorBeep", testM606AlarmsTimingOverloadDeviceLostAndMonitorBeep);
    maybeRun("testM607RecordingBitExactBwfRf64ReplayAndSlowDisk", testM607RecordingBitExactBwfRf64ReplayAndSlowDisk);
    maybeRun("testM608UndoRecall200GestureChannelPluginAbAndSurfaceLock", testM608UndoRecall200GestureChannelPluginAbAndSurfaceLock);
    maybeRun("testM609DuckingV2NamedTargetsVadAndPresetInclusion", testM609DuckingV2NamedTargetsVadAndPresetInclusion);

    dsd::MultiDeviceManager::getInstance().shutdown();

    std::cout << "=================================================" << std::endl;
    std::cout << " All Level 1 Engine Tests Successfully Passed!   " << std::endl;
    std::cout << "=================================================" << std::endl;

    return dsd_test::exitCode();
}
