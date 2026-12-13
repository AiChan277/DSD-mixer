// ControlProtocolTests.cpp
// Stage A verification: DSDCPTypes, DSDCPSerializer, CommandDispatcher
//
// Test framework mirrors AudioEngineTests.cpp:
//   - Each test is a void function.
//   - Failures are reported via CHECK().
//   - Progress is reported via std::cout.
//   - main() runs all tests and prints a summary.

#include "TestCheck.h"
#include <iostream>
#include <cassert>
#include <cmath>
#include <string>

// JUCE modules needed for juce::JSON, juce::var, juce::String
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

// Engine subsystems (needed to create an AudioEngine for CommandDispatcher)
#include "Audio/AudioTypes.h"
#include "Audio/AudioEngine.h"
#include "Channel/ChannelManager.h"
#include "Output/OutputManager.h"
#include "Routing/RoutingEngine.h"
#include "Params/EngineParamRegistry.h"
#include "Session/PresetManager.h"
#include "Plugin/BuiltInPlugins.h"
#include "Graph/MixerBusBank.h"

// Stage A, B & C: control protocol
#include "Control/DSDCPTypes.h"
#include "Control/DSDCPSerializer.h"
#include "Control/CommandDispatcher.h"
#include "Control/MixerStateSnapshot.h"
#include "Control/StateObserver.h"
#include "Control/ClientManager.h"
#include "Control/WebSocketServer.h"
#include "Control/TlsIdentity.h"
#include "Control/OscCodec.h"
#include "Control/OscServer.h"
#include "Control/ControlServer.h"
#include "Audio/MultiDeviceManager.h"
#include "Application/UiSupervisor.h"
#include "Control/TelemetryShmLayout.h"
#include "Control/TelemetryShmWriter.h"
#include "Control/LocalLinkServer.h"
#include "Control/LocalSecurityWin32.h"
#include "Session/SessionManager.h"
#include "Plugin/PluginRack.h"
#include <qrcodegen.hpp>
#include <ixwebsocket/IXWebSocket.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <avrt.h>
#include <thread>
#include <chrono>
#include <condition_variable>
#include <limits>

using namespace dsd;
using namespace dsd::control;

// ---------------------------------------------------------------------------
// Helper: build a minimal DSDCP command JSON string for use in round-trip
// tests.  Saves repetitive string construction in tests.
// ---------------------------------------------------------------------------
static juce::String makeCommandJson(const juce::String& id,
                                    const juce::String& method,
                                    const juce::String& paramsJson)
{
    return "{\"type\":\"command\",\"id\":\"" + id +
           "\",\"method\":\"" + method +
           "\",\"params\":" + paramsJson + "}";
}

// ---------------------------------------------------------------------------
// Helper: build a DSDCPCommand struct directly (bypasses JSON parse layer)
// so that CommandDispatcher tests are not dependent on DSDCPSerializer.
// ---------------------------------------------------------------------------
static DSDCPCommand makeCommand(const juce::String& id,
                                CommandMethod       method,
                                const juce::String& paramsJson)
{
    DSDCPCommand cmd;
    cmd.id     = id;
    cmd.method = method;
    cmd.params = juce::JSON::parse(paramsJson);
    return cmd;
}

// ===========================================================================
// DSDCPTypes tests
// ===========================================================================

void testMessageTypeRoundTrip()
{
    std::cout << "[TEST] MessageType string round-trip..." << std::endl;

    // Every named type must round-trip through toString / messageTypeFromString.
    const MessageType types[] = {
        MessageType::Hello, MessageType::Welcome, MessageType::Command,
        MessageType::Response, MessageType::Event, MessageType::Sync,
        MessageType::Subscribe, MessageType::Ping, MessageType::Pong,
        MessageType::Error, MessageType::Goodbye,
    };
    for (auto t : types)
    {
        CHECK(messageTypeFromString(toString(t)) == t);
    }

    // Unknown strings must return Unknown.
    CHECK(messageTypeFromString("nonsense")  == MessageType::Unknown);
    CHECK(messageTypeFromString("")          == MessageType::Unknown);

    std::cout << "[PASS] MessageType string round-trip." << std::endl;
}

void testCommandMethodRoundTrip()
{
    std::cout << "[TEST] CommandMethod string round-trip..." << std::endl;

    const CommandMethod methods[] = {
        CommandMethod::ChannelMute, CommandMethod::ChannelGain,
        CommandMethod::ChannelFader, CommandMethod::ChannelPan,
        CommandMethod::ChannelPfl, CommandMethod::ChannelDm,
        CommandMethod::ChannelSolo, CommandMethod::ChannelOn,
        CommandMethod::ChannelPhase, CommandMethod::ChannelMono,
        CommandMethod::ChannelHpf, CommandMethod::ChannelPad,
        CommandMethod::ChannelName,
        CommandMethod::OutputMute, CommandMethod::OutputFader,
        CommandMethod::OutputMonitor, CommandMethod::OutputName,
        CommandMethod::RouteEnable, CommandMethod::RouteGain,
        CommandMethod::RoutePan, CommandMethod::SyncRequest,
    };
    for (auto m : methods)
    {
        CHECK(commandMethodFromString(toString(m)) == m);
    }

    CHECK(commandMethodFromString("nonsense.command") == CommandMethod::Unknown);
    CHECK(commandMethodFromString("")                 == CommandMethod::Unknown);

    std::cout << "[PASS] CommandMethod string round-trip." << std::endl;
}

void testDSDCPResponseHelpers()
{
    std::cout << "[TEST] DSDCPResponse factory helpers..." << std::endl;

    auto ok = DSDCPResponse::ok("req1");
    CHECK(ok.id      == "req1");
    CHECK(ok.success == true);

    auto fail = DSDCPResponse::fail("req2", ErrorCode::ParameterOutOfRange, "bad value");
    CHECK(fail.id           == "req2");
    CHECK(fail.success      == false);
    CHECK(fail.errorCode    == ErrorCode::ParameterOutOfRange);
    CHECK(fail.errorMessage == "bad value");

    std::cout << "[PASS] DSDCPResponse factory helpers." << std::endl;
}

void testParameterValidationHelpers()
{
    std::cout << "[TEST] Parameter validation helpers..." << std::endl;

    // --- requireChannelIndex ---
    {
        // Valid
        auto params = juce::JSON::parse("{\"channel\":0}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(!err.has_value());
        CHECK(idx == 0);
    }
    {
        // Upper boundary (15)
        auto params = juce::JSON::parse("{\"channel\":15}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(!err.has_value());
        CHECK(idx == 15);
    }
    {
        // Too high
        auto params = juce::JSON::parse("{\"channel\":16}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }
    {
        // Negative
        auto params = juce::JSON::parse("{\"channel\":-1}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }
    {
        // Missing
        auto params = juce::JSON::parse("{}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::MissingParameter);
    }
    {
        // Wrong type (string instead of int)
        auto params = juce::JSON::parse("{\"channel\":\"abc\"}");
        int idx = -1;
        auto err = requireChannelIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::InvalidParameterType);
    }

    // --- requireOutputIndex ---
    {
        auto params = juce::JSON::parse("{\"output\":3}");
        int idx = -1;
        auto err = requireOutputIndex(params, "x", idx);
        CHECK(!err.has_value());
        CHECK(idx == 3);
    }
    {
        auto params = juce::JSON::parse("{\"output\":4}");
        int idx = -1;
        auto err = requireOutputIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }
    {
        auto params = juce::JSON::parse("{\"output\":-1}");
        int idx = -1;
        auto err = requireOutputIndex(params, "x", idx);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }

    // --- requireBoolValue ---
    {
        auto params = juce::JSON::parse("{\"value\":true}");
        bool val = false;
        auto err = requireBoolValue(params, "x", val);
        CHECK(!err.has_value());
        CHECK(val == true);
    }
    {
        auto params = juce::JSON::parse("{\"value\":42}");
        bool val = false;
        auto err = requireBoolValue(params, "x", val);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::InvalidParameterType);
    }

    // --- requireFloatValue ---
    {
        auto params = juce::JSON::parse("{\"value\":0.0}");
        float val = 99.0f;
        auto err = requireFloatValue(params, "x", MIN_GAIN_DB, MAX_GAIN_DB, val);
        CHECK(!err.has_value());
        CHECK(std::abs(val - 0.0f) < 0.001f);
    }
    {
        // Above max gain
        auto params = juce::JSON::parse("{\"value\":25.0}");
        float val = 0.0f;
        auto err = requireFloatValue(params, "x", MIN_GAIN_DB, MAX_GAIN_DB, val);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }
    {
        // Below min gain
        auto params = juce::JSON::parse("{\"value\":-61.0}");
        float val = 0.0f;
        auto err = requireFloatValue(params, "x", MIN_GAIN_DB, MAX_GAIN_DB, val);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::ParameterOutOfRange);
    }
    {
        // Wrong type (string)
        auto params = juce::JSON::parse("{\"value\":\"loud\"}");
        float val = 0.0f;
        auto err = requireFloatValue(params, "x", MIN_GAIN_DB, MAX_GAIN_DB, val);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::InvalidParameterType);
    }

    std::cout << "[PASS] Parameter validation helpers." << std::endl;
}

// ===========================================================================
// DSDCPSerializer tests
// ===========================================================================

void testSerialiserParseFrame()
{
    std::cout << "[TEST] DSDCPSerializer::parseFrame..." << std::endl;

    // Valid command frame
    {
        auto res = parseFrame(makeCommandJson("42", "channel.mute",
                                             "{\"channel\":0,\"value\":true}"));
        CHECK(res.parseError.isEmpty());
        CHECK(res.type == MessageType::Command);
    }

    // Valid ping
    {
        auto res = parseFrame("{\"type\":\"ping\",\"timestamp\":12345}");
        CHECK(res.type == MessageType::Ping);
    }

    // Not JSON
    {
        auto res = parseFrame("not json at all");
        CHECK(res.type == MessageType::Unknown);
        CHECK(res.parseError.isNotEmpty());
    }

    // JSON but not an object
    {
        auto res = parseFrame("[1,2,3]");
        CHECK(res.type == MessageType::Unknown);
    }

    // JSON object but missing "type"
    {
        auto res = parseFrame("{\"method\":\"channel.mute\"}");
        CHECK(res.type == MessageType::Unknown);
        CHECK(res.parseError.isNotEmpty());
    }

    // Unknown type string
    {
        auto res = parseFrame("{\"type\":\"nonsense\"}");
        CHECK(res.type == MessageType::Unknown);
        // parseError may or may not be set — Unknown is the key signal
    }

    std::cout << "[PASS] DSDCPSerializer::parseFrame." << std::endl;
}

void testSerialiserExtractCommand()
{
    std::cout << "[TEST] DSDCPSerializer::extractCommand..." << std::endl;

    // Valid command
    {
        auto frame = parseFrame(makeCommandJson("cmd_1", "channel.mute",
                                               "{\"channel\":2,\"value\":false}"));
        DSDCPCommand cmd;
        auto err = extractCommand(frame, cmd);
        CHECK(!err.has_value());
        CHECK(cmd.id     == "cmd_1");
        CHECK(cmd.method == CommandMethod::ChannelMute);
        CHECK(static_cast<int>(cmd.params["channel"]) == 2);
    }

    // Missing method
    {
        auto frame = parseFrame("{\"type\":\"command\",\"id\":\"x\",\"params\":{}}");
        DSDCPCommand cmd;
        auto err = extractCommand(frame, cmd);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::MissingParameter);
    }

    // Unknown method
    {
        auto frame = parseFrame("{\"type\":\"command\",\"id\":\"x\","
                                "\"method\":\"magic.sparkles\",\"params\":{}}");
        DSDCPCommand cmd;
        auto err = extractCommand(frame, cmd);
        CHECK(err.has_value());
        CHECK(err->errorCode == ErrorCode::UnknownMethod);
    }

    // Command with no params field (should succeed — handlers validate params themselves)
    {
        auto frame = parseFrame("{\"type\":\"command\",\"id\":\"y\","
                                "\"method\":\"sync.request\"}");
        DSDCPCommand cmd;
        auto err = extractCommand(frame, cmd);
        CHECK(!err.has_value());
        CHECK(cmd.method == CommandMethod::SyncRequest);
    }

    std::cout << "[PASS] DSDCPSerializer::extractCommand." << std::endl;
}

void testSerialiserResponseRoundTrip()
{
    std::cout << "[TEST] DSDCPSerializer response serialisation round-trip..." << std::endl;

    // Success response
    {
        auto json = serialiseResponse(DSDCPResponse::ok("req_7"));
        auto parsed = juce::JSON::parse(json);
        CHECK(parsed["type"].toString()   == "response");
        CHECK(parsed["id"].toString()     == "req_7");
        CHECK(static_cast<bool>(parsed["success"]) == true);
        CHECK(!parsed.hasProperty("error"));
    }

    // Error response
    {
        auto json = serialiseResponse(DSDCPResponse::fail("req_8",
                                                          ErrorCode::ParameterOutOfRange,
                                                          "value too large"));
        auto parsed = juce::JSON::parse(json);
        CHECK(parsed["type"].toString()          == "response");
        CHECK(parsed["id"].toString()            == "req_8");
        CHECK(static_cast<bool>(parsed["success"]) == false);
        CHECK(static_cast<int>(parsed["error"]["code"]) ==
               static_cast<int>(ErrorCode::ParameterOutOfRange));
        CHECK(parsed["error"]["message"].toString() == "value too large");
    }

    // ping / pong
    {
        auto pingJson = serialisePing(999);
        auto p = juce::JSON::parse(pingJson);
        CHECK(p["type"].toString()        == "ping");
        CHECK(static_cast<int>(p["timestamp"]) == 999);

        auto pongJson = serialisePong(999);
        auto q = juce::JSON::parse(pongJson);
        CHECK(q["type"].toString()        == "pong");
        CHECK(static_cast<int>(q["timestamp"]) == 999);
    }

    // goodbye
    {
        auto g = juce::JSON::parse(serialiseGoodbye("test done"));
        CHECK(g["type"].toString()   == "goodbye");
        CHECK(g["reason"].toString() == "test done");
    }

    // error frame
    {
        auto e = juce::JSON::parse(
            serialiseError(ErrorCode::InternalError, "boom"));
        CHECK(e["type"].toString()               == "error");
        CHECK(static_cast<int>(e["error"]["code"]) ==
               static_cast<int>(ErrorCode::InternalError));
    }

    std::cout << "[PASS] DSDCPSerializer response serialisation round-trip." << std::endl;
}

// ===========================================================================
// CommandDispatcher tests
//
// We create a real AudioEngine (default-constructed, no audio hardware) so
// that CommandDispatcher tests exercise the actual engine setters.
// ===========================================================================

// Build an engine, initialise channels and outputs to a known state.
static std::unique_ptr<AudioEngine> makeTestEngine()
{
    auto engine = std::make_unique<AudioEngine>();
    engine->getChannelManager().initializeDefaultChannels(NUM_CHANNELS_LEVEL1);
    engine->getOutputManager().initializeDefaultOutputs(NUM_OUTPUT_BUSES_LEVEL1);
    engine->prepare(48000.0, 128, 2);
    return engine;
}

void testDispatcherChannelMute()
{
    std::cout << "[TEST] CommandDispatcher channel.mute..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Mute channel 0
    auto resp = disp.execute(makeCommand("m1", CommandMethod::ChannelMute,
                                         "{\"channel\":0,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(0)->getMute() == true);

    // Unmute channel 0
    resp = disp.execute(makeCommand("m2", CommandMethod::ChannelMute,
                                    "{\"channel\":0,\"value\":false}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(0)->getMute() == false);

    // Last valid channel (15)
    resp = disp.execute(makeCommand("m3", CommandMethod::ChannelMute,
                                    "{\"channel\":15,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(15)->getMute() == true);

    std::cout << "[PASS] CommandDispatcher channel.mute." << std::endl;
}

void testDispatcherInvalidChannelIndex()
{
    std::cout << "[TEST] CommandDispatcher invalid channel index..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Index too high (16)
    auto resp = disp.execute(makeCommand("e1", CommandMethod::ChannelMute,
                                          "{\"channel\":16,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Negative index
    resp = disp.execute(makeCommand("e2", CommandMethod::ChannelMute,
                                    "{\"channel\":-1,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher invalid channel index." << std::endl;
}

void testDispatcherInvalidOutputIndex()
{
    std::cout << "[TEST] CommandDispatcher invalid output index..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    auto resp = disp.execute(makeCommand("o1", CommandMethod::OutputMute,
                                          "{\"output\":4,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    resp = disp.execute(makeCommand("o2", CommandMethod::OutputMute,
                                    "{\"output\":-1,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher invalid output index." << std::endl;
}

void testDispatcherMissingParameter()
{
    std::cout << "[TEST] CommandDispatcher missing parameter..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Missing "channel"
    auto resp = disp.execute(makeCommand("mp1", CommandMethod::ChannelMute,
                                          "{\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::MissingParameter);

    // Missing "value"
    resp = disp.execute(makeCommand("mp2", CommandMethod::ChannelMute,
                                    "{\"channel\":0}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::MissingParameter);

    // Completely empty params
    resp = disp.execute(makeCommand("mp3", CommandMethod::ChannelMute, "{}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::MissingParameter);

    std::cout << "[PASS] CommandDispatcher missing parameter." << std::endl;
}

void testDispatcherInvalidParameterType()
{
    std::cout << "[TEST] CommandDispatcher invalid parameter type..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // channel is a string, should be int
    auto resp = disp.execute(makeCommand("t1", CommandMethod::ChannelMute,
                                          "{\"channel\":\"zero\",\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::InvalidParameterType);

    // value for mute is a number, should be bool
    resp = disp.execute(makeCommand("t2", CommandMethod::ChannelMute,
                                    "{\"channel\":0,\"value\":1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::InvalidParameterType);

    // value for gain is a string, should be number
    resp = disp.execute(makeCommand("t3", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":\"loud\"}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::InvalidParameterType);

    std::cout << "[PASS] CommandDispatcher invalid parameter type." << std::endl;
}

void testDispatcherUnknownCommand()
{
    std::cout << "[TEST] CommandDispatcher unknown command..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Build a command whose method is Unknown (bypasses JSON parse)
    DSDCPCommand cmd;
    cmd.id     = "uk1";
    cmd.method = CommandMethod::Unknown;
    cmd.params = juce::JSON::parse("{}");

    auto resp = disp.execute(cmd);
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::UnknownMethod);

    std::cout << "[PASS] CommandDispatcher unknown command." << std::endl;
}

void testDispatcherGainRange()
{
    std::cout << "[TEST] CommandDispatcher gain range validation..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Valid: 0 dB
    auto resp = disp.execute(makeCommand("g1", CommandMethod::ChannelGain,
                                          "{\"channel\":0,\"value\":0.0}"));
    CHECK(resp.success);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getGainDb() - 0.0f) < 0.001f);

    // Valid: boundary values ([-20, +20] dB trim range per BCAST 4.2 / H3)
    resp = disp.execute(makeCommand("g2", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":-20.0}"));
    CHECK(resp.success);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getGainDb() - (-20.0f)) < 0.001f);

    resp = disp.execute(makeCommand("g3", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":20.0}"));
    CHECK(resp.success);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getGainDb() - 20.0f) < 0.001f);

    // Invalid: above max (and old +24 dB bound)
    resp = disp.execute(makeCommand("g4", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":20.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    resp = disp.execute(makeCommand("g4b", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":24.0}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Invalid: below min (and old -60 dB bound)
    resp = disp.execute(makeCommand("g5", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":-20.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    resp = disp.execute(makeCommand("g5b", CommandMethod::ChannelGain,
                                    "{\"channel\":0,\"value\":-60.0}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher gain range validation." << std::endl;
}

void testDispatcherFaderRange()
{
    std::cout << "[TEST] CommandDispatcher fader range validation..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Valid boundaries
    auto resp = disp.execute(makeCommand("f1", CommandMethod::ChannelFader,
                                          "{\"channel\":0,\"value\":-60.0}"));
    CHECK(resp.success);

    resp = disp.execute(makeCommand("f2", CommandMethod::ChannelFader,
                                    "{\"channel\":0,\"value\":12.0}"));
    CHECK(resp.success);

    // Invalid: above max fader (12)
    resp = disp.execute(makeCommand("f3", CommandMethod::ChannelFader,
                                    "{\"channel\":0,\"value\":12.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Invalid: below min fader (-60)
    resp = disp.execute(makeCommand("f4", CommandMethod::ChannelFader,
                                    "{\"channel\":0,\"value\":-60.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Output fader same constraints
    resp = disp.execute(makeCommand("f5", CommandMethod::OutputFader,
                                    "{\"output\":0,\"value\":12.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher fader range validation." << std::endl;
}

void testDispatcherPanRange()
{
    std::cout << "[TEST] CommandDispatcher pan range validation..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Valid: centre
    auto resp = disp.execute(makeCommand("p1", CommandMethod::ChannelPan,
                                          "{\"channel\":0,\"value\":0.0}"));
    CHECK(resp.success);

    // Valid: hard left / right
    resp = disp.execute(makeCommand("p2", CommandMethod::ChannelPan,
                                    "{\"channel\":0,\"value\":-1.0}"));
    CHECK(resp.success);

    resp = disp.execute(makeCommand("p3", CommandMethod::ChannelPan,
                                    "{\"channel\":0,\"value\":1.0}"));
    CHECK(resp.success);

    // Invalid: > 1.0
    resp = disp.execute(makeCommand("p4", CommandMethod::ChannelPan,
                                    "{\"channel\":0,\"value\":1.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Invalid: < -1.0
    resp = disp.execute(makeCommand("p5", CommandMethod::ChannelPan,
                                    "{\"channel\":0,\"value\":-1.1}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher pan range validation." << std::endl;
}

void testDispatcherPflClearsDm()
{
    std::cout << "[TEST] PFL enabling clears DM..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Enable DM first
    auto resp = disp.execute(makeCommand("d1", CommandMethod::ChannelDm,
                                          "{\"channel\":0,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(0)->getDirectMonitor() == true);
    CHECK(engine->getChannelManager().getChannel(0)->getPfl()           == false);

    // Now enable PFL — must clear DM
    resp = disp.execute(makeCommand("pfl1", CommandMethod::ChannelPfl,
                                    "{\"channel\":0,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(0)->getPfl()           == true);
    CHECK(engine->getChannelManager().getChannel(0)->getDirectMonitor() == false);

    std::cout << "[PASS] PFL enabling clears DM." << std::endl;
}

void testDispatcherDmClearsPfl()
{
    std::cout << "[TEST] DM enabling clears PFL..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Enable PFL first
    auto resp = disp.execute(makeCommand("pfl2", CommandMethod::ChannelPfl,
                                          "{\"channel\":3,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(3)->getPfl()           == true);
    CHECK(engine->getChannelManager().getChannel(3)->getDirectMonitor() == false);

    // Now enable DM — must clear PFL
    resp = disp.execute(makeCommand("d2", CommandMethod::ChannelDm,
                                    "{\"channel\":3,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getChannelManager().getChannel(3)->getDirectMonitor() == true);
    CHECK(engine->getChannelManager().getChannel(3)->getPfl()           == false);

    std::cout << "[PASS] DM enabling clears PFL." << std::endl;
}

void testDispatcherOutputCommands()
{
    std::cout << "[TEST] CommandDispatcher output commands..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // Mute output 1
    auto resp = disp.execute(makeCommand("om1", CommandMethod::OutputMute,
                                          "{\"output\":1,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getOutputManager().getOutput(1)->getMute() == true);

    // Unmute
    resp = disp.execute(makeCommand("om2", CommandMethod::OutputMute,
                                    "{\"output\":1,\"value\":false}"));
    CHECK(resp.success);
    CHECK(engine->getOutputManager().getOutput(1)->getMute() == false);

    // Fader
    resp = disp.execute(makeCommand("of1", CommandMethod::OutputFader,
                                    "{\"output\":0,\"value\":-6.0}"));
    CHECK(resp.success);
    CHECK(std::abs(engine->getOutputManager().getOutput(0)->getFaderDb() - (-6.0f)) < 0.001f);

    // Monitor
    resp = disp.execute(makeCommand("oM1", CommandMethod::OutputMonitor,
                                    "{\"output\":2,\"value\":true}"));
    CHECK(resp.success);
    CHECK(engine->getOutputManager().getOutput(2)->getMonitor() == true);

    std::cout << "[PASS] CommandDispatcher output commands." << std::endl;
}

void testDispatcherRouteCommands()
{
    std::cout << "[TEST] CommandDispatcher route commands..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);
    auto& router = engine->getRoutingEngine();

    // Enable route ch=2 out=1
    auto resp = disp.execute(makeCommand("r1", CommandMethod::RouteEnable,
                                          "{\"channel\":2,\"output\":1,\"value\":true}"));
    CHECK(resp.success);
    CHECK(router.isRouteEnabled(2, 1) == true);

    // Set route gain
    resp = disp.execute(makeCommand("r2", CommandMethod::RouteGain,
                                    "{\"channel\":2,\"output\":1,\"value\":-6.0}"));
    CHECK(resp.success);
    CHECK(std::abs(router.getRouteGainDb(2, 1) - (-6.0f)) < 0.001f);

    // Set route pan
    resp = disp.execute(makeCommand("r3", CommandMethod::RoutePan,
                                    "{\"channel\":2,\"output\":1,\"value\":0.5}"));
    CHECK(resp.success);
    CHECK(std::abs(router.getRoutePan(2, 1) - 0.5f) < 0.001f);

    // Disable route
    resp = disp.execute(makeCommand("r4", CommandMethod::RouteEnable,
                                    "{\"channel\":2,\"output\":1,\"value\":false}"));
    CHECK(resp.success);
    CHECK(router.isRouteEnabled(2, 1) == false);

    // Invalid route channel
    resp = disp.execute(makeCommand("r5", CommandMethod::RouteEnable,
                                    "{\"channel\":16,\"output\":0,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Invalid route output
    resp = disp.execute(makeCommand("r6", CommandMethod::RouteEnable,
                                    "{\"channel\":0,\"output\":4,\"value\":true}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Route gain out of range
    resp = disp.execute(makeCommand("r7", CommandMethod::RouteGain,
                                    "{\"channel\":0,\"output\":0,\"value\":25.0}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    // Route pan out of range
    resp = disp.execute(makeCommand("r8", CommandMethod::RoutePan,
                                    "{\"channel\":0,\"output\":0,\"value\":2.0}"));
    CHECK(!resp.success);
    CHECK(resp.errorCode == ErrorCode::ParameterOutOfRange);

    std::cout << "[PASS] CommandDispatcher route commands." << std::endl;
}

void testDispatcherSyncRequest()
{
    std::cout << "[TEST] CommandDispatcher sync.request..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // sync.request takes no params — should always succeed
    auto resp = disp.execute(makeCommand("s1", CommandMethod::SyncRequest, "{}"));
    CHECK(resp.success);
    CHECK(resp.id == "s1");

    std::cout << "[PASS] CommandDispatcher sync.request." << std::endl;
}

void testDispatcherAllChannelBoolCommands()
{
    std::cout << "[TEST] CommandDispatcher all boolean channel commands..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);
    auto* ch = engine->getChannelManager().getChannel(5);

    struct BoolCase { CommandMethod method; std::function<bool()> getter; };
    BoolCase cases[] = {
        { CommandMethod::ChannelSolo,  [&]{ return ch->getSolo(); } },
        { CommandMethod::ChannelPhase, [&]{ return ch->getPhaseInvert(); } },
        { CommandMethod::ChannelMono,  [&]{ return ch->getForceMono(); } },
        { CommandMethod::ChannelHpf,   [&]{ return ch->getHpfEnabled(); } },
        { CommandMethod::ChannelPad,   [&]{ return ch->getPadEnabled(); } },
    };

    for (auto& c : cases)
    {
        auto on  = makeCommand("bc_on",  c.method, "{\"channel\":5,\"value\":true}");
        auto off = makeCommand("bc_off", c.method, "{\"channel\":5,\"value\":false}");

        auto r1 = disp.execute(on);
        CHECK(r1.success);
        CHECK(c.getter() == true);

        auto r2 = disp.execute(off);
        CHECK(r2.success);
        CHECK(c.getter() == false);
    }

    // channel.on maps to setDisableOutput(!val)
    auto ron = disp.execute(makeCommand("on1", CommandMethod::ChannelOn,
                                         "{\"channel\":5,\"value\":true}"));
    CHECK(ron.success);
    CHECK(ch->getDisableOutput() == false);

    auto roff = disp.execute(makeCommand("on2", CommandMethod::ChannelOn,
                                          "{\"channel\":5,\"value\":false}"));
    CHECK(roff.success);
    CHECK(ch->getDisableOutput() == true);

    std::cout << "[PASS] CommandDispatcher all boolean channel commands." << std::endl;
}

void testFullJsonRoundTrip()
{
    std::cout << "[TEST] Full JSON parse → dispatch → serialise round-trip..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    // 1. Build a wire-format JSON command string
    const auto wireIn = makeCommandJson("rt1", "channel.fader",
                                        "{\"channel\":7,\"value\":-12.0}");

    // 2. Parse the frame
    auto frame = parseFrame(wireIn);
    CHECK(frame.type == MessageType::Command);
    CHECK(frame.parseError.isEmpty());

    // 3. Extract command
    DSDCPCommand cmd;
    auto extractErr = extractCommand(frame, cmd);
    CHECK(!extractErr.has_value());
    CHECK(cmd.method == CommandMethod::ChannelFader);

    // 4. Dispatch
    auto resp = disp.execute(cmd);
    CHECK(resp.success);
    CHECK(std::abs(engine->getChannelManager().getChannel(7)->getFaderDb()
                    - (-12.0f)) < 0.001f);

    // 5. Serialise the response
    auto wireOut = serialiseResponse(resp);
    auto parsedOut = juce::JSON::parse(wireOut);
    CHECK(parsedOut["type"].toString()              == "response");
    CHECK(parsedOut["id"].toString()                == "rt1");
    CHECK(static_cast<bool>(parsedOut["success"])   == true);

    std::cout << "[PASS] Full JSON parse → dispatch → serialise round-trip." << std::endl;
}

// ===========================================================================
// Stage B: MixerStateSnapshot and StateObserver tests
// ===========================================================================

class MockObserverListener : public StateObserver::Listener
{
public:
    std::vector<std::vector<juce::String>> eventBatches;
    std::vector<juce::String> meterEvents;

    void onStateEvents(const std::vector<juce::String>& events) override
    {
        eventBatches.push_back(events);
    }

    void onMeterEvent(const juce::String& meterJson) override
    {
        meterEvents.push_back(meterJson);
    }

    void reset()
    {
        eventBatches.clear();
        meterEvents.clear();
    }
};

void testSnapshotCaptureAndEquality()
{
    std::cout << "[TEST] MixerStateSnapshot capture and equality..." << std::endl;

    auto engine = makeTestEngine();
    auto snap1 = captureSnapshot(*engine);
    auto snap2 = captureSnapshot(*engine);

    CHECK(snap1.channels.size() == 16);
    CHECK(snap1.outputs.size() == 4);
    CHECK(snap1.routing.size() == 16);
    CHECK(snap1.routing[0].size() == 4);

    // Initial snapshots of same engine state should compare equal
    CHECK(snap1.channels[0] == snap2.channels[0]);
    CHECK(snap1.outputs[0] == snap2.outputs[0]);
    CHECK(snap1.routing[0][0] == snap2.routing[0][0]);

    // Modify a channel on engine and capture snap3
    engine->getChannelManager().getChannel(0)->setMute(true);
    auto snap3 = captureSnapshot(*engine);
    CHECK(snap1.channels[0] != snap3.channels[0]);

    // Modify an output on engine and capture snap4
    engine->getOutputManager().getOutput(1)->setFaderDb(-12.0f);
    auto snap4 = captureSnapshot(*engine);
    CHECK(snap3.outputs[1] != snap4.outputs[1]);

    // Modify a route on engine and capture snap5
    engine->getRoutingEngine().setRouteEnabled(1, 2, true);
    auto snap5 = captureSnapshot(*engine);
    CHECK(snap4.routing[1][2] != snap5.routing[1][2]);

    std::cout << "[PASS] MixerStateSnapshot capture and equality." << std::endl;
}

void testSnapshotDiffing()
{
    std::cout << "[TEST] MixerStateSnapshot diffing..." << std::endl;

    auto engine = makeTestEngine();
    auto initialSnap = captureSnapshot(*engine);

    // Identical snapshots produce 0 diffs
    auto noDiffs = diffSnapshots(initialSnap, initialSnap);
    CHECK(noDiffs.empty());

    // 1. Channel diff
    auto modSnap1 = initialSnap;
    modSnap1.channels[2].faderDb = -18.5f;
    modSnap1.channels[2].mute = true;
    auto diffs1 = diffSnapshots(initialSnap, modSnap1);
    CHECK(diffs1.size() == 1);
    auto p1 = juce::JSON::parse(diffs1[0]);
    CHECK(p1["type"].toString() == "event");
    CHECK(p1["event"].toString() == "channel.state");
    CHECK(static_cast<int>(p1["channel"]) == 2);
    CHECK(static_cast<bool>(p1["state"]["mute"]) == true);
    CHECK(std::abs(static_cast<float>(p1["state"]["fader"]) - (-18.5f)) < 0.001f);

    // 2. Output diff
    auto modSnap2 = initialSnap;
    modSnap2.outputs[3].monitor = true;
    auto diffs2 = diffSnapshots(initialSnap, modSnap2);
    CHECK(diffs2.size() == 1);
    auto p2 = juce::JSON::parse(diffs2[0]);
    CHECK(p2["type"].toString() == "event");
    CHECK(p2["event"].toString() == "output.state");
    CHECK(static_cast<int>(p2["output"]) == 3);
    CHECK(static_cast<bool>(p2["state"]["monitor"]) == true);

    // 3. Route diff
    auto modSnap3 = initialSnap;
    modSnap3.routing[4][1].enabled = true;
    modSnap3.routing[4][1].sendGainDb = -3.0f;
    auto diffs3 = diffSnapshots(initialSnap, modSnap3);
    CHECK(diffs3.size() == 1);
    auto p3 = juce::JSON::parse(diffs3[0]);
    CHECK(p3["type"].toString() == "event");
    CHECK(p3["event"].toString() == "route.state");
    CHECK(static_cast<int>(p3["channel"]) == 4);
    CHECK(static_cast<int>(p3["output"]) == 1);
    CHECK(static_cast<bool>(p3["state"]["enabled"]) == true);
    CHECK(std::abs(static_cast<float>(p3["state"]["gain"]) - (-3.0f)) < 0.001f);

    // 4. Combined diffs across channels, outputs, routes
    auto modSnap4 = initialSnap;
    modSnap4.channels[0].gainDb = 6.0f;
    modSnap4.channels[5].solo = true;
    modSnap4.outputs[0].faderDb = -6.0f;
    modSnap4.routing[0][0].sendPan = -0.5f;
    auto diffs4 = diffSnapshots(initialSnap, modSnap4);
    CHECK(diffs4.size() == 4);

    std::cout << "[PASS] MixerStateSnapshot diffing." << std::endl;
}

void testSyncMessageGeneration()
{
    std::cout << "[TEST] Sync message snapshot generation..." << std::endl;

    auto engine = makeTestEngine();
    auto snap = captureSnapshot(*engine);

    auto syncJson = makeSyncJson(snap);
    auto parsed = juce::JSON::parse(syncJson);

    CHECK(parsed["type"].toString() == "sync");
    CHECK(parsed["channels"].isArray());
    CHECK(parsed["channels"].size() == 16);
    CHECK(parsed["outputs"].isArray());
    CHECK(parsed["outputs"].size() == 4);
    CHECK(parsed["routing"].isArray());
    CHECK(parsed["routing"].size() == 16 * 4);

    // Check channel 0 fields
    const auto& ch0 = parsed["channels"][0];
    CHECK(ch0.hasProperty("index"));
    CHECK(ch0.hasProperty("name"));
    CHECK(ch0.hasProperty("mute"));
    CHECK(ch0.hasProperty("gain"));
    CHECK(ch0.hasProperty("fader"));
    CHECK(ch0.hasProperty("pan"));
    CHECK(ch0.hasProperty("pfl"));
    CHECK(ch0.hasProperty("dm"));
    CHECK(ch0.hasProperty("solo"));
    CHECK(ch0.hasProperty("on"));
    CHECK(ch0.hasProperty("phase"));
    CHECK(ch0.hasProperty("mono"));
    CHECK(ch0.hasProperty("hpf"));
    CHECK(ch0.hasProperty("pad"));

    // Check output 0 fields
    const auto& out0 = parsed["outputs"][0];
    CHECK(out0.hasProperty("index"));
    CHECK(out0.hasProperty("name"));
    CHECK(out0.hasProperty("mute"));
    CHECK(out0.hasProperty("fader"));
    CHECK(out0.hasProperty("monitor"));

    // Check route fields
    const auto& r0 = parsed["routing"][0];
    CHECK(r0.hasProperty("channel"));
    CHECK(r0.hasProperty("output"));
    CHECK(r0.hasProperty("enabled"));
    CHECK(r0.hasProperty("gain"));
    CHECK(r0.hasProperty("pan"));

    std::cout << "[PASS] Sync message snapshot generation." << std::endl;
}

void testStateObserverDirtyCheckingAndEvents()
{
    std::cout << "[TEST] StateObserver dirty-checking and listener events..." << std::endl;

    auto engine = makeTestEngine();
    StateObserver observer(*engine);
    MockObserverListener listener;
    observer.addListener(&listener);

    // Polling without changes yields zero events
    auto events0 = observer.pollState();
    CHECK(events0.empty());
    CHECK(listener.eventBatches.empty());

    // Modify channel 1 via engine
    engine->getChannelManager().getChannel(1)->setMute(true);
    auto events1 = observer.pollState();
    CHECK(events1.size() == 1);
    CHECK(listener.eventBatches.size() == 1);
    CHECK(listener.eventBatches[0].size() == 1);

    auto p1 = juce::JSON::parse(listener.eventBatches[0][0]);
    CHECK(p1["type"].toString() == "event");
    CHECK(p1["event"].toString() == "channel.state");
    CHECK(static_cast<int>(p1["channel"]) == 1);
    CHECK(static_cast<bool>(p1["state"]["mute"]) == true);

    // Second poll without changes should produce 0 events
    listener.reset();
    auto events2 = observer.pollState();
    CHECK(events2.empty());
    CHECK(listener.eventBatches.empty());

    // Modify multiple things: Output 2 fader and Route (3, 1) enabled
    engine->getOutputManager().getOutput(2)->setFaderDb(-24.0f);
    engine->getRoutingEngine().setRouteEnabled(3, 1, true);

    auto events3 = observer.pollState();
    CHECK(events3.size() == 2);
    CHECK(listener.eventBatches.size() == 1);
    CHECK(listener.eventBatches[0].size() == 2);

    observer.removeListener(&listener);
    std::cout << "[PASS] StateObserver dirty-checking and listener events." << std::endl;
}

void testStateObserverSyncAndMeters()
{
    std::cout << "[TEST] StateObserver sync and meters..." << std::endl;

    auto engine = makeTestEngine();
    StateObserver observer(*engine);
    MockObserverListener listener;
    observer.addListener(&listener);

    // Full sync from observer
    auto syncJson = observer.getFullSyncJson();
    auto pSync = juce::JSON::parse(syncJson);
    CHECK(pSync["type"].toString() == "sync");
    CHECK(pSync["channels"].size() == 16);

    // Metering disabled initially
    CHECK(!observer.isMeteringEnabled());
    observer.setMeteringEnabled(true);
    CHECK(observer.isMeteringEnabled());

    // Meter interval validation (clamp to min 50ms)
    observer.setMeterIntervalMs(20);
    CHECK(observer.getMeterIntervalMs() == DSDCP_METER_MIN_INTERVAL_MS);
    observer.setMeterIntervalMs(120);
    CHECK(observer.getMeterIntervalMs() == 120);

    // Poll meters manually
    auto meterJson = observer.pollMeters();
    CHECK(listener.meterEvents.size() == 1);
    auto pMeter = juce::JSON::parse(meterJson);
    CHECK(pMeter["type"].toString() == "event");
    CHECK(pMeter["event"].toString() == "meters");
    CHECK(pMeter["channels"].size() == 16);
    CHECK(pMeter["outputs"].size() == 4);

    observer.removeListener(&listener);
    std::cout << "[PASS] StateObserver sync and meters." << std::endl;
}

void testEndToEndBidirectionalSync()
{
    std::cout << "[TEST] End-to-end bidirectional sync (remote command & desktop UI)..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher dispatcher(*engine);
    StateObserver observer(*engine);
    MockObserverListener listener;
    observer.addListener(&listener);

    // 1. Remote command flow: Client -> CommandDispatcher -> Engine -> StateObserver -> Remote Event
    auto cmd = makeCommand("cmd_mute", CommandMethod::ChannelMute, "{\"channel\":7,\"value\":true}");
    auto resp = dispatcher.execute(cmd);
    CHECK(resp.success);

    // StateObserver polls engine
    auto deltas = observer.pollState();
    CHECK(deltas.size() == 1);
    CHECK(listener.eventBatches.size() == 1);
    auto eventRemote = juce::JSON::parse(listener.eventBatches[0][0]);
    CHECK(eventRemote["type"].toString() == "event");
    CHECK(eventRemote["event"].toString() == "channel.state");
    CHECK(static_cast<int>(eventRemote["channel"]) == 7);
    CHECK(static_cast<bool>(eventRemote["state"]["mute"]) == true);

    listener.reset();

    // 2. Desktop UI flow: UI directly sets atomic parameter on AudioEngine -> StateObserver -> Remote Event
    // User moves output 0 fader in main desktop UI:
    engine->getOutputManager().getOutput(0)->setFaderDb(-14.5f);

    deltas = observer.pollState();
    CHECK(deltas.size() == 1);
    CHECK(listener.eventBatches.size() == 1);
    auto eventUI = juce::JSON::parse(listener.eventBatches[0][0]);
    CHECK(eventUI["type"].toString() == "event");
    CHECK(eventUI["event"].toString() == "output.state");
    CHECK(static_cast<int>(eventUI["output"]) == 0);
    CHECK(std::abs(static_cast<float>(eventUI["state"]["fader"]) - (-14.5f)) < 0.001f);

    observer.removeListener(&listener);
    std::cout << "[PASS] End-to-end bidirectional sync (remote command & desktop UI)." << std::endl;
}

// ===========================================================================
// Stage C: ClientManager, WebSocketServer, and ControlServer tests
// ===========================================================================

void testClientManagerRegistrationAndAuth()
{
    std::cout << "[TEST] ClientManager registration and auth..." << std::endl;

    ClientManager mgr;
    CHECK(ClientManager::isValidPin(mgr.getPin()));
    CHECK(mgr.setPin("482917"));
    CHECK(mgr.getPin() == "482917");
    CHECK(mgr.verifyPin("482917") == true);
    CHECK(mgr.verifyPin("111111") == false);

    // Register with invalid PIN
    auto c1 = mgr.registerClient("conn_1", nullptr, "A9", "control_surface", "000000");
    CHECK(c1 != nullptr);
    CHECK(c1->authenticated == false);
    CHECK(mgr.getConnectedCount() == 1);
    CHECK(mgr.getAuthenticatedCount() == 0);

    // Register with valid PIN
    auto c2 = mgr.registerClient("conn_2", nullptr, "Web", "monitor", "482917");
    CHECK(c2 != nullptr);
    CHECK(c2->authenticated == true);
    CHECK(c2->clientId == "c_2");
    CHECK(mgr.getConnectedCount() == 2);
    CHECK(mgr.getAuthenticatedCount() == 1);

    // Check default subscriptions
    CHECK(c2->isSubscribedTo("channel.state"));
    CHECK(c2->isSubscribedTo("output.state"));
    CHECK(c2->isSubscribedTo("route.state"));
    CHECK(!c2->isSubscribedTo("custom.state"));
    CHECK(!c2->meteringSubscribed);

    // Update subscriptions
    mgr.updateSubscriptions("conn_2", {"output.state"}, true, 75);
    CHECK(!c2->isSubscribedTo("channel.state"));
    CHECK(c2->isSubscribedTo("output.state"));
    CHECK(c2->meteringSubscribed == true);
    CHECK(c2->meterIntervalMs == 75);
    CHECK(mgr.hasAnyMeteringSubscriber() == true);

    // Unregister
    mgr.unregisterClient("conn_1");
    CHECK(mgr.getConnectedCount() == 1);
    CHECK(mgr.getClient("conn_1") == nullptr);

    mgr.clear();
    CHECK(mgr.getConnectedCount() == 0);

    std::cout << "[PASS] ClientManager registration and auth." << std::endl;
}

void testControlServerLifecycleAndPort()
{
    std::cout << "[TEST] ControlServer lifecycle and port..." << std::endl;

    const int port = 9187;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);

    CHECK(!server.isRunning());
    CHECK(server.getConnectedClientCount() == 0);

    bool started = server.start(port);
    CHECK(started);
    CHECK(server.isRunning());
    CHECK(server.getPort() == port);

    server.stop();
    CHECK(!server.isRunning());

    std::cout << "[PASS] ControlServer lifecycle and port." << std::endl;
}

void testControlServerClientConnectAndHandshake()
{
    std::cout << "[TEST] ControlServer client connect and handshake..." << std::endl;

    const int port = 9188;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    CHECK(server.setPin("619482"));
    bool serverStarted = server.start(port);
    CHECK(serverStarted);

    ix::WebSocket client;
    client.setUrl("ws://127.0.0.1:9188");

    std::mutex clientMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<bool> connected { false };

    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            std::lock_guard<std::mutex> lock(clientMutex);
            receivedMessages.push_back(msg->str);
        }
    });

    client.start();

    // Wait up to 2 seconds for connection
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // 1. Send hello with invalid PIN
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"TestPhone\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"000000\"}}");

    std::string errMsg;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (!receivedMessages.empty()) {
                errMsg = receivedMessages.back();
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!errMsg.empty());
    auto pErr = juce::JSON::parse(juce::String(errMsg));
    CHECK(pErr["type"].toString() == "error");
    CHECK(static_cast<int>(pErr["error"]["code"]) == static_cast<int>(ErrorCode::NotAuthenticated));

    // 2. Send hello with valid PIN
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"Samsung A9\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"619482\"}}");

    std::vector<std::string> msgs;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (receivedMessages.size() >= 2) {
                msgs = receivedMessages;
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(msgs.size() >= 2);
    auto pWelcome = juce::JSON::parse(juce::String(msgs[0]));
    CHECK(pWelcome["type"].toString() == "welcome");
    CHECK(pWelcome["protocol"].toString() == "DSDCP");
    CHECK(static_cast<int>(pWelcome["version"]) == 1);
    CHECK(static_cast<int>(pWelcome["session"]["capabilities"]["channels"]) == 16);

    auto pSync = juce::JSON::parse(juce::String(msgs[1]));
    CHECK(pSync["type"].toString() == "sync");
    CHECK(pSync["channels"].size() == 16);

    CHECK(server.getAuthenticatedClientCount() == 1);

    client.stop();
    server.stop();
    std::cout << "[PASS] ControlServer client connect and handshake." << std::endl;
}

void testControlServerCommandExecutionOverWebSocket()
{
    std::cout << "[TEST] ControlServer command execution over WebSocket..." << std::endl;

    const int port = 9189;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    bool serverStarted = server.start(port);
    CHECK(serverStarted);

    ix::WebSocket client;
    client.setUrl("ws://127.0.0.1:9189");

    std::mutex clientMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<bool> connected { false };

    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            std::lock_guard<std::mutex> lock(clientMutex);
            receivedMessages.push_back(msg->str);
        }
    });

    client.start();
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // Handshake
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"A9\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");

    // Wait for welcome & sync
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (receivedMessages.size() >= 2) {
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Send control command: channel.fader
    client.sendText("{\"type\":\"command\",\"id\":\"c_fad_1\",\"method\":\"channel.fader\",\"params\":{\"channel\":3,\"value\":-9.5}}");

    // Wait for response and delta event
    std::string respStr;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            for (const auto& m : receivedMessages) {
                auto p = juce::JSON::parse(juce::String(m));
                if (p["type"].toString() == "response" && p["id"].toString() == "c_fad_1") {
                    respStr = m;
                    break;
                }
            }
            if (!respStr.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!respStr.empty());
    auto pResp = juce::JSON::parse(juce::String(respStr));
    CHECK(static_cast<bool>(pResp["success"]) == true);

    // Verify engine state
    CHECK(std::abs(engine->getChannelManager().getChannel(3)->getFaderDb() - (-9.5f)) < 0.001f);

    // Trigger state observer poll and verify event is broadcast
    server.getStateObserver().pollState();

    std::string evStr;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            for (const auto& m : receivedMessages) {
                auto p = juce::JSON::parse(juce::String(m));
                if (p["type"].toString() == "event" && p["event"].toString() == "channel.state") {
                    if (static_cast<int>(p["channel"]) == 3) {
                        evStr = m;
                        break;
                    }
                }
            }
            if (!evStr.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!evStr.empty());
    auto pEv = juce::JSON::parse(juce::String(evStr));
    CHECK(std::abs(static_cast<float>(pEv["state"]["fader"]) - (-9.5f)) < 0.001f);

    client.stop();
    server.stop();
    std::cout << "[PASS] ControlServer command execution over WebSocket." << std::endl;
}

void testControlServerRestrictionOnSessionOperations()
{
    std::cout << "[TEST] ControlServer rejection of remote session load/save..." << std::endl;

    const int port = 9190;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    CHECK(server.setPin("395821"));
    bool serverStarted = server.start(port);
    CHECK(serverStarted);

    ix::WebSocket client;
    client.disableAutomaticReconnection();
    client.setUrl("ws://127.0.0.1:9190");

    std::mutex clientMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<bool> connected { false };

    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            std::lock_guard<std::mutex> lock(clientMutex);
            receivedMessages.push_back(msg->str);
        }
    });

    client.start();
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // Authenticate
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"A9\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"395821\"}}");
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (receivedMessages.size() >= 2) {
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Try session.load
    client.sendText("{\"type\":\"command\",\"id\":\"s_load_1\",\"method\":\"session.load\",\"params\":{\"path\":\"foo.dsd\"}}");

    auto waitForResponseId = [&](const char* expectedId) -> std::string
    {
        for (int i = 0; i < 200; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(clientMutex);
                for (const auto& m : receivedMessages)
                {
                    auto p = juce::JSON::parse(juce::String(m));
                    if (p["type"].toString() == "response" && p["id"].toString() == expectedId)
                    {
                        return m;
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return {};
    };

    const std::string respStr = waitForResponseId("s_load_1");
    CHECK(!respStr.empty());
    auto pResp = juce::JSON::parse(juce::String(respStr));
    CHECK(static_cast<bool>(pResp["success"]) == false);
    CHECK(static_cast<int>(pResp["error"]["code"]) == static_cast<int>(ErrorCode::PermissionDenied));

    // Try session.save
    client.sendText("{\"type\":\"command\",\"id\":\"s_save_1\",\"method\":\"session.save\",\"params\":{\"path\":\"foo.dsd\"}}");
    const std::string saveRespStr = waitForResponseId("s_save_1");
    CHECK(!saveRespStr.empty());
    auto pSaveResp = juce::JSON::parse(juce::String(saveRespStr));
    CHECK(static_cast<bool>(pSaveResp["success"]) == false);
    CHECK(static_cast<int>(pSaveResp["error"]["code"]) == static_cast<int>(ErrorCode::PermissionDenied));

    client.stop();
    server.stop();
    std::cout << "[PASS] ControlServer rejection of remote session load/save." << std::endl;
}

void testControlServerMeteringSubscription()
{
    std::cout << "[TEST] ControlServer metering subscription..." << std::endl;

    const int port = 9191;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    CHECK(server.setPin("572946"));
    bool serverStarted = server.start(port);
    CHECK(serverStarted);

    ix::WebSocket client;
    client.setUrl("ws://127.0.0.1:9191");

    std::mutex clientMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<bool> connected { false };

    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            std::lock_guard<std::mutex> lock(clientMutex);
            receivedMessages.push_back(msg->str);
        }
    });

    client.start();
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // Authenticate
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"A9\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"572946\"}}");
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (receivedMessages.size() >= 2) {
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    // Subscribe to meters
    CHECK(!server.getStateObserver().isMeteringEnabled());
    client.sendText("{\"type\":\"subscribe\",\"events\":[\"channel.state\"],\"meters\":{\"enabled\":true,\"intervalMs\":60}}");

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(server.getStateObserver().isMeteringEnabled());

    // Poll meters on observer
    server.getStateObserver().pollMeters();

    std::string meterMsg;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            for (const auto& m : receivedMessages) {
                auto p = juce::JSON::parse(juce::String(m));
                if (p["type"].toString() == "event" && p["event"].toString() == "meters") {
                    meterMsg = m;
                    break;
                }
            }
            if (!meterMsg.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!meterMsg.empty());
    auto pMeter = juce::JSON::parse(juce::String(meterMsg));
    CHECK(pMeter["channels"].size() == 16);
    CHECK(pMeter["outputs"].size() == 4);

    client.stop();
    server.stop();
    std::cout << "[PASS] ControlServer metering subscription." << std::endl;
}

void testControlServerDesktopIntegration()
{
    std::cout << "[TEST] ControlServer desktop integration & client querying (Stage D)..." << std::endl;

    const int port = 9192;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);

    // Default PIN check (CTRL SEC-4: random non-empty non-weak 6+ digit PIN)
    CHECK(ClientManager::isValidPin(server.getPin().toStdString()));
    CHECK(server.getPin() != "123456");

    // Change PIN
    server.setPin("849201");
    CHECK(server.getPin() == "849201");

    // Start server on 0.0.0.0
    bool started = server.start(port, "0.0.0.0");
    CHECK(started);
    CHECK(server.isRunning());

    // Initially empty clients list
    auto allClients0 = server.getAllClients();
    CHECK(allClients0.empty());

    // Connect client
    ix::WebSocket client;
    client.setUrl("ws://127.0.0.1:9192");

    std::atomic<bool> connected { false };
    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        }
    });

    client.start();
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // Send hello handshake
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"Samsung Galaxy A9\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"849201\"}}");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto allClients1 = server.getAllClients();
    CHECK(allClients1.size() == 1);
    CHECK(allClients1[0]->name == "Samsung Galaxy A9");
    CHECK(allClients1[0]->type == "control_surface");
    CHECK(allClients1[0]->authenticated == true);

    client.stop();
    server.stop();
    CHECK(!server.isRunning());

    std::cout << "[PASS] ControlServer desktop integration & client querying (Stage D)." << std::endl;
}

void testControlServerUsbAdbTransportEndpoint()
{
    std::cout << "[TEST] ControlServer USB/ADB loopback transport and security (Stage U)..." << std::endl;

    const int port = 9193;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    server.setPin("739281");

    // Start server binding to 0.0.0.0 so both LAN and loopback work
    bool started = server.start(port, "0.0.0.0");
    CHECK(started);
    CHECK(server.isRunning());

    // Connect client to loopback endpoint (ws://127.0.0.1:9193 as used by adb reverse)
    ix::WebSocket client;
    client.setUrl("ws://127.0.0.1:9193");

    std::mutex clientMutex;
    std::vector<std::string> receivedMessages;
    std::atomic<bool> connected { false };

    client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        if (msg->type == ix::WebSocketMessageType::Open) {
            connected = true;
        } else if (msg->type == ix::WebSocketMessageType::Message) {
            std::lock_guard<std::mutex> lock(clientMutex);
            receivedMessages.push_back(msg->str);
        }
    });

    client.start();
    for (int i = 0; i < 200 && !connected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(connected);

    // 1. Security check: Loopback/USB connection must NOT bypass PIN authentication
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"Samsung Galaxy A9 (USB)\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"000000\"}}");

    std::string errMsg;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (!receivedMessages.empty()) {
                errMsg = receivedMessages.back();
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!errMsg.empty());
    auto pErr = juce::JSON::parse(juce::String(errMsg));
    CHECK(pErr["type"].toString() == "error");
    CHECK(static_cast<int>(pErr["error"]["code"]) == static_cast<int>(ErrorCode::NotAuthenticated));
    CHECK(server.getAuthenticatedClientCount() == 0);

    // 2. Handshake with valid PIN over USB loopback
    client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"Samsung Galaxy A9 (USB)\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"739281\"}}");

    std::vector<std::string> msgs;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            if (receivedMessages.size() >= 2) {
                msgs = receivedMessages;
                receivedMessages.clear();
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(msgs.size() >= 2);
    auto pWelcome = juce::JSON::parse(juce::String(msgs[0]));
    CHECK(pWelcome["type"].toString() == "welcome");
    CHECK(server.getAuthenticatedClientCount() == 1);

    // 3. Command execution over USB loopback
    client.sendText("{\"type\":\"command\",\"id\":\"usb_cmd_1\",\"method\":\"channel.mute\",\"params\":{\"channel\":3,\"value\":true}}");

    std::string respStr;
    for (int i = 0; i < 200; ++i) {
        {
            std::lock_guard<std::mutex> lock(clientMutex);
            for (const auto& m : receivedMessages) {
                auto p = juce::JSON::parse(juce::String(m));
                if (p["type"].toString() == "response" && p["id"].toString() == "usb_cmd_1") {
                    respStr = m;
                    break;
                }
            }
            if (!respStr.empty()) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(!respStr.empty());
    auto pResp = juce::JSON::parse(juce::String(respStr));
    CHECK(static_cast<bool>(pResp["success"]) == true);
    CHECK(engine->getChannelManager().getChannel(3)->getMute() == true);

    client.stop();
    server.stop();
    std::cout << "[PASS] ControlServer USB/ADB loopback transport and security (Stage U)." << std::endl;
}

void testAuthHardeningPinRulesAndConstantTime()
{
    std::cout << "[TEST] M1-07 PIN validation, random default, empty/weak rejection, constant-time compare..." << std::endl;

    ClientManager mgr;
    const std::string defaultPin = mgr.getPin();
    CHECK(defaultPin.size() == 6);
    CHECK(ClientManager::isValidPin(defaultPin));
    CHECK(defaultPin != "123456");

    // Empty, length-invalid, non-digit, all-same, and sequential PINs must all be rejected
    const std::vector<std::string> weakOrInvalidPins = {
        "",
        "1",
        "12345",
        "1234567890123",
        "12ab56",
        "000000",
        "7777777",
        "999999999999",
        "123456",
        "012345",
        "456789",
        "654321",
        "987654",
        "789012",
        "210987"
    };
    for (const auto& bad : weakOrInvalidPins)
    {
        CHECK(!ClientManager::isValidPin(bad));
        CHECK(!mgr.setPin(bad));
        CHECK(mgr.getPin() == defaultPin); // untouched
        CHECK(!mgr.verifyPin(bad));
    }

    // Valid 6-digit and 12-digit PINs accepted
    CHECK(mgr.setPin("482915"));
    CHECK(mgr.getPin() == "482915");
    CHECK(mgr.verifyPin("482915"));
    CHECK(!mgr.verifyPin("482916"));
    CHECK(!mgr.verifyPin("48291"));
    CHECK(!mgr.verifyPin(""));

    CHECK(mgr.setPin("849201736251"));
    CHECK(mgr.getPin() == "849201736251");
    CHECK(mgr.verifyPin("849201736251"));
    CHECK(!mgr.verifyPin("849201736250"));

    // Constant-time equality checks
    CHECK(ClientManager::constantTimeEquals("482915", "482915"));
    CHECK(!ClientManager::constantTimeEquals("482915", "482916"));
    CHECK(!ClientManager::constantTimeEquals("482915", "48291"));
    CHECK(!ClientManager::constantTimeEquals("", "482915"));
    CHECK(ClientManager::constantTimeEquals("", ""));

    std::cout << "[PASS] M1-07 PIN rules & constant-time comparison passed." << std::endl;
}

void testAuthHardeningLockoutAndLog()
{
    std::cout << "[TEST] M1-07 Per-address exponential lockout (5 fails -> 1,2,4,...,900s) & failed log..." << std::endl;

    ClientManager mgr;
    CHECK(mgr.setPin("739204"));
    mgr.clearFailedAuthLog();

    using Clock = ClientManager::Clock;
    auto t = Clock::time_point(std::chrono::seconds(1000));
    const std::string attacker = "192.168.1.77";
    const std::string bystander = "192.168.1.88";

    // Failures 1..4 do not lock out yet
    for (int attempt = 1; attempt <= 4; ++attempt)
    {
        auto res = mgr.authenticateAddress(attacker, "000000", t);
        CHECK(res.status == AuthAttemptStatus::InvalidPin);
        CHECK(res.retryAfterSeconds == 0);
        CHECK(res.consecutiveFailures == attempt);
    }
    CHECK(mgr.getLockedOutAddressCount(t) == 0);

    // 5th failure locks for 1 second
    {
        auto res = mgr.authenticateAddress(attacker, "000000", t);
        CHECK(res.status == AuthAttemptStatus::InvalidPin);
        CHECK(res.retryAfterSeconds == 1);
        CHECK(res.consecutiveFailures == 5);
        CHECK(mgr.getLockedOutAddressCount(t) == 1);

        // Even correct PIN inside lockout window is rejected with LockedOut
        auto blocked = mgr.authenticateAddress(attacker, "739204", t + std::chrono::milliseconds(500));
        CHECK(blocked.status == AuthAttemptStatus::LockedOut);
        CHECK(blocked.retryAfterSeconds == 1);

        // Bystander address is NOT affected and authenticates cleanly
        auto okOther = mgr.authenticateAddress(bystander, "739204", t + std::chrono::milliseconds(500));
        CHECK(okOther.status == AuthAttemptStatus::Success);
    }

    // Exponential schedule after waiting out each window: 2, 4, 8, 16, 32, 64, 128, 256, 512, 900, 900
    const int expectedWaits[] = { 2, 4, 8, 16, 32, 64, 128, 256, 512, 900, 900 };
    t += std::chrono::seconds(1);
    for (int waitSec : expectedWaits)
    {
        auto res = mgr.authenticateAddress(attacker, "000000", t);
        CHECK(res.status == AuthAttemptStatus::InvalidPin);
        CHECK(res.retryAfterSeconds == waitSec);

        // Locked inside the new window
        auto stillLocked = mgr.authenticateAddress(attacker, "739204", t + std::chrono::seconds(waitSec) - std::chrono::milliseconds(100));
        CHECK(stillLocked.status == AuthAttemptStatus::LockedOut);

        t += std::chrono::seconds(waitSec);
    }

    // Once lockout expires, correct PIN succeeds and resets failure streak
    auto okAfter = mgr.authenticateAddress(attacker, "739204", t);
    CHECK(okAfter.status == AuthAttemptStatus::Success);
    CHECK(mgr.getLockedOutAddressCount(t) == 0);

    // Failed log recorded every failed & locked attempt with address and metadata
    const auto logEntries = mgr.getFailedAuthLog();
    CHECK(logEntries.size() >= 16);
    CHECK(logEntries.back().address == attacker);
    CHECK(!logEntries.back().timestampUtc.empty());

    // End-to-end WebSocket handshake lockout returning ErrorCode::LockedOut (4290)
    const int port = 9194;
    auto engine = makeTestEngine();
    ControlServer server(*engine, port);
    CHECK(server.setPin("482915"));
    CHECK(server.start(port, "127.0.0.1"));

    ix::WebSocket wsClient;
    wsClient.setUrl("ws://127.0.0.1:9194");
    std::mutex mu;
    std::vector<std::string> msgs;
    std::atomic<bool> opened{false};
    wsClient.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open) opened = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lk(mu);
            msgs.push_back(m->str);
        }
    });
    wsClient.start();
    for (int i = 0; i < 200 && !opened; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(opened);

    for (int i = 0; i < 6; ++i)
    {
        wsClient.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"BruteForce\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"999999\"}}");
        for (int w = 0; w < 200; ++w)
        {
            size_t count = 0;
            {
                std::lock_guard<std::mutex> lk(mu);
                count = msgs.size();
            }
            if (static_cast<int>(count) > i) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    CHECK(msgs.size() >= 6);
    auto sixth = juce::JSON::parse(juce::String(msgs[5]));
    CHECK(sixth["type"].toString() == "error");
    CHECK(static_cast<int>(sixth["error"]["code"]) == static_cast<int>(ErrorCode::LockedOut));
    CHECK(server.getClientManager().getFailedAuthLog().size() >= 6);

    wsClient.stop();
    server.stop();
    std::cout << "[PASS] M1-07 Lockout schedule (1..900s), failed log, and WebSocket LockedOut passed." << std::endl;
}

void testControlServerBindInterfaceIsolation()
{
    std::cout << "[TEST] M1-07 Bind interface selection & never defaulting to 0.0.0.0..." << std::endl;

    auto engine = makeTestEngine();
    ControlServer server(*engine, 9195);

    // 1. Default start(port) binds 127.0.0.1, NEVER 0.0.0.0
    CHECK(server.start(9195));
    CHECK(server.getBoundHost() == "127.0.0.1");
    CHECK(server.getBoundHost() != "0.0.0.0");
    server.stop();

    // 2. Default LAN helper picks first private IPv4 (or 127.0.0.1 if offline), never 0.0.0.0
    const std::string defLan = ControlServer::getDefaultLanBindAddress();
    CHECK(defLan != "0.0.0.0");
    const auto lans = ControlServer::getPrivateLanIPv4Addresses();
    if (!lans.empty())
    {
        const std::string& lanIp = lans.front();
        CHECK(defLan == lanIp);

        // Bind to private LAN interface only: LAN IP succeeds, loopback is not bound
        ControlServer lanServer(*engine, 9196);
        CHECK(lanServer.setPin("829417"));
        CHECK(lanServer.start(9196, lanIp));
        CHECK(lanServer.getBoundHost() == lanIp);

        ix::WebSocket lanClient;
        lanClient.setUrl("ws://" + lanIp + ":9196");
        std::atomic<bool> lanOk{false};
        lanClient.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
        {
            if (m->type == ix::WebSocketMessageType::Open) lanOk = true;
        });
        lanClient.start();
        for (int i = 0; i < 150 && !lanOk; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(lanOk);
        lanClient.stop();

        // Loopback probe must fail because server is bound ONLY to lanIp
        ix::WebSocket loopbackProbe;
        loopbackProbe.setUrl("ws://127.0.0.1:9196");
        std::atomic<bool> loConnected{false};
        loopbackProbe.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
        {
            if (m->type == ix::WebSocketMessageType::Open) loConnected = true;
        });
        loopbackProbe.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(!loConnected);
        loopbackProbe.stop();

        lanServer.stop();
    }

    // 3. Explicit sanitizeBindInterface rejects unknown hosts back to safe default, keeps explicit 0.0.0.0
    CHECK(ControlServer::sanitizeBindInterface("") != "0.0.0.0");
    CHECK(ControlServer::sanitizeBindInterface("8.8.8.8") != "8.8.8.8");
    CHECK(ControlServer::sanitizeBindInterface("127.0.0.1") == "127.0.0.1");
    CHECK(ControlServer::sanitizeBindInterface("0.0.0.0") == "0.0.0.0");

    std::cout << "[PASS] M1-07 Bind interface selection & isolation verified (default LAN=" << defLan << ")." << std::endl;
}

void testEveryV1CommandMapsAndWritesToParamStore()
{
    std::cout << "[TEST] M2-02 Every v1 control maps to a ParamStore ID and writes with Network tag..." << std::endl;

    auto engine = makeTestEngine();
    auto& store = engine->getParamStore();
    CommandDispatcher disp(*engine);

    const CommandMethod allControlMethods[] = {
        CommandMethod::ChannelMute, CommandMethod::ChannelGain, CommandMethod::ChannelFader,
        CommandMethod::ChannelPan, CommandMethod::ChannelPfl, CommandMethod::ChannelDm,
        CommandMethod::ChannelSolo, CommandMethod::ChannelOn, CommandMethod::ChannelPhase,
        CommandMethod::ChannelMono, CommandMethod::ChannelHpf, CommandMethod::ChannelPad,
        CommandMethod::ChannelName,
        CommandMethod::OutputMute, CommandMethod::OutputFader, CommandMethod::OutputMonitor,
        CommandMethod::OutputName,
        CommandMethod::RouteEnable, CommandMethod::RouteGain, CommandMethod::RoutePan
    };

    for (const auto method : allControlMethods)
    {
        const auto pid = dsd::paramIdForV1Command(method, 0, 0);
        CHECK(pid.has_value());
        if (pid)
        {
            CHECK(dsd::ParsedParamId::parse(*pid).has_value());
            CHECK(store.hasId(*pid));
        }
    }

    // Dispatch representative commands and verify ParamStore records the write & Network tag
    CHECK(disp.execute(makeCommand("ps1", CommandMethod::ChannelGain, "{\"channel\":0,\"value\":4.5}")).success);
    CHECK(std::abs(store.getFloatById("ch.1.gain") - 4.5f) < 1.0e-5f);
    CHECK(store.getLastSource(*store.findIndex("ch.1.gain")) == dsd::ParamWriteSource::Network);

    CHECK(disp.execute(makeCommand("ps2", CommandMethod::ChannelName, "{\"channel\":0,\"value\":\"HostMic\"}")).success);
    CHECK(store.getStringById("ch.1.name") == "HostMic");

    CHECK(disp.execute(makeCommand("ps3", CommandMethod::OutputFader, "{\"output\":1,\"value\":-9.0}")).success);
    CHECK(std::abs(store.getFloatById("out.2.fader") - (-9.0f)) < 1.0e-5f);
    CHECK(store.getLastSource(*store.findIndex("out.2.fader")) == dsd::ParamWriteSource::Network);

    CHECK(disp.execute(makeCommand("ps4", CommandMethod::RouteEnable, "{\"channel\":2,\"output\":1,\"value\":true}")).success);
    CHECK(store.getBoolById("out.2.send.ch.3.enabled") == true);
    CHECK(store.getLastSource(*store.findIndex("out.2.send.ch.3.enabled")) == dsd::ParamWriteSource::Network);

    std::cout << "[PASS] M2-02 All 20 v1 control methods mapped and verified in ParamStore." << std::endl;
}

void testRoutePanProtocolDrivesAudioOutput()
{
    std::cout << "[TEST] M2-03 route.pan protocol command pans live audio output..." << std::endl;

    auto engine = makeTestEngine();
    engine->prepare(48000.0, 128);
    // Keep OUT 03 independent of PFL/DM monitor takeover
    engine->getOutputManager().getOutput(2)->setMonitor(false);
    auto* ch0 = engine->getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));

    CommandDispatcher disp(*engine);
    CHECK(disp.execute(makeCommand("rp1", CommandMethod::RouteEnable, "{\"channel\":0,\"output\":2,\"value\":true}")).success);
    CHECK(disp.execute(makeCommand("rp2", CommandMethod::RoutePan,    "{\"channel\":0,\"output\":2,\"value\":-1.0}")).success);

    float outL[128]{};
    float outR[128]{};
    float* outPtrs[2] = { outL, outR };
    juce::AudioIODeviceCallbackContext ctx{};

    for (int b = 0; b < 8; ++b)
        engine->audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 128, ctx);

    const float magL_left = engine->getOutputManager().getOutput(2)->getBuffer().getMagnitude(0, 0, 128);
    const float magR_left = engine->getOutputManager().getOutput(2)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(magL_left > 0.2f);
    CHECK(magR_left < 1.0e-5f);

    CHECK(disp.execute(makeCommand("rp3", CommandMethod::RoutePan, "{\"channel\":0,\"output\":2,\"value\":1.0}")).success);
    for (int b = 0; b < 4; ++b)
        engine->audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 128, ctx);

    const float magL_right = engine->getOutputManager().getOutput(2)->getBuffer().getMagnitude(0, 0, 128);
    const float magR_right = engine->getOutputManager().getOutput(2)->getBuffer().getMagnitude(1, 0, 128);
    CHECK(magL_right < 1.0e-5f);
    CHECK(magR_right > 0.2f);

    std::cout << "[PASS] M2-03 route.pan protocol command steered audio L/R cleanly." << std::endl;
}

void testCommandPathOffMessageThreadDuringModalBlockM303()
{
    std::cout << "[TEST] M3-03 command execution & state observer off message thread during modal block..." << std::endl;

    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    CHECK(mm != nullptr);
    CHECK(mm->isThisTheMessageThread());

    auto engine = makeTestEngine();
    engine->getOutputManager().getOutput(2)->setMonitor(false);
    auto* ch0 = engine->getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));
    engine->getRoutingEngine().setRouteEnabled(0, 2, true);
    engine->prepare(48000.0, 128, 2);
    engine->setAudioCallbackActive(true);

    std::atomic<bool> stopAudio { false };
    auto audioTask = [&]()
    {
        float outL[128]{};
        float outR[128]{};
        float* outPtrs[2] = { outL, outR };
        juce::AudioIODeviceCallbackContext ctx{};
        while (!stopAudio.load(std::memory_order_acquire))
        {
            engine->audioDeviceIOCallbackWithContext(nullptr, 0, outPtrs, 2, 128, ctx);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    std::thread audioThread(audioTask);

    const int port = 9194;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port));

    std::mutex modalMutex;
    std::condition_variable modalCv;
    std::atomic<bool> clientDone { false };
    std::atomic<bool> clientPassed { false };
    double maxAckMs = 0.0;

    auto clientTask = [&]()
    {
        ix::WebSocket client;
        client.setUrl("ws://127.0.0.1:9194");

        std::mutex msgMutex;
        std::vector<std::string> messages;
        std::atomic<bool> connected { false };

        client.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg)
        {
            if (msg->type == ix::WebSocketMessageType::Open)
                connected = true;
            else if (msg->type == ix::WebSocketMessageType::Message)
            {
                std::lock_guard<std::mutex> lock(msgMutex);
                messages.push_back(msg->str);
            }
        });

        client.start();
        for (int i = 0; i < 200 && !connected; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));

        bool ok = connected.load();
        if (ok)
        {
            client.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"M303\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
            for (int i = 0; i < 200; ++i)
            {
                bool ready = false;
                {
                    std::lock_guard<std::mutex> lock(msgMutex);
                    if (messages.size() >= 2)
                    {
                        messages.clear();
                        ready = true;
                    }
                }
                if (ready)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }

            client.sendText("{\"type\":\"subscribe\",\"events\":[\"channel.state\"]}");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));

            const auto tStart = std::chrono::steady_clock::now();
            client.sendText("{\"type\":\"command\",\"id\":\"m303_fad\",\"method\":\"channel.fader\",\"params\":{\"channel\":0,\"value\":-12.0}}");
            client.sendText("{\"type\":\"command\",\"id\":\"m303_mute\",\"method\":\"channel.mute\",\"params\":{\"channel\":0,\"value\":true}}");

            bool gotFadAck = false, gotMuteAck = false;
            bool gotFadEvent = false, gotMuteEvent = false;
            for (int i = 0; i < 400; ++i)
            {
                {
                    std::lock_guard<std::mutex> lock(msgMutex);
                    for (const auto& m : messages)
                    {
                        auto p = juce::JSON::parse(juce::String(m));
                        const auto typeStr = p["type"].toString();
                        if (typeStr == "response")
                        {
                            const auto id = p["id"].toString();
                            const bool s = static_cast<bool>(p["success"]);
                            if (s && ((id == "m303_fad" && !gotFadAck) || (id == "m303_mute" && !gotMuteAck)))
                            {
                                const double elapsedMs = std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - tStart).count();
                                maxAckMs = (std::max)(maxAckMs, elapsedMs);
                                if (id == "m303_fad") gotFadAck = true;
                                if (id == "m303_mute") gotMuteAck = true;
                            }
                        }
                        else if (typeStr == "event" && p["event"].toString() == "channel.state")
                        {
                            if (static_cast<int>(p["channel"]) == 0 && p["state"].isObject())
                            {
                                if (p["state"].hasProperty("fader")
                                    && std::abs(static_cast<double>(p["state"]["fader"]) - (-12.0)) < 0.05)
                                    gotFadEvent = true;
                                if (p["state"].hasProperty("mute")
                                    && static_cast<bool>(p["state"]["mute"]) == true)
                                    gotMuteEvent = true;
                            }
                        }
                    }
                }
                if (gotFadAck && gotMuteAck && gotFadEvent && gotMuteEvent)
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }

            ok = ok && gotFadAck && gotMuteAck && gotFadEvent && gotMuteEvent;
            ok = ok && (maxAckMs < 100.0);
            ok = ok && (std::abs(ch0->getFaderDb() - (-12.0f)) < 0.05f);
            ok = ok && ch0->getMute();
        }

        client.stop();
        clientPassed.store(ok, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(modalMutex);
            clientDone.store(true, std::memory_order_release);
        }
        modalCv.notify_one();
    };
    std::thread clientThread(clientTask);

    // Block the JUCE MessageManager thread completely (simulating a native modal menu/dialog).
    // Any call to MessageManager::callAsync on the command or observer path would deadlock here.
    {
        std::unique_lock<std::mutex> lock(modalMutex);
        const bool finished = modalCv.wait_for(lock, std::chrono::seconds(5), [&]()
        {
            return clientDone.load(std::memory_order_acquire);
        });
        CHECK(finished);
    }

    clientThread.join();
    CHECK(clientPassed.load(std::memory_order_acquire));

    server.stop();
    stopAudio.store(true, std::memory_order_release);
    audioThread.join();
    engine->setAudioCallbackActive(false);

    std::cout << "[PASS] M3-03 command path + StateObserver verified off message thread (maxAckMs="
              << maxAckMs << ")." << std::endl;
}

void testDscpV2CoexistenceAndEnvelopeM304()
{
    std::cout << "[TEST] M3-04 DSDCP v1+v2 coexistence, v2 envelope, -inf, and 64 KiB cap..." << std::endl;

    auto engine = makeTestEngine();
    const int port = 9195;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port));

    auto connectAndHello = [&](int version, std::vector<std::string>& msgs, std::mutex& mtx, ix::WebSocket& ws)
    {
        ws.setUrl("ws://127.0.0.1:9195");
        std::atomic<bool> open{false};
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
        {
            if (m->type == ix::WebSocketMessageType::Open)
                open = true;
            else if (m->type == ix::WebSocketMessageType::Message)
            {
                std::lock_guard<std::mutex> lock(mtx);
                msgs.push_back(m->str);
            }
        });
        ws.start();
        for (int i = 0; i < 200 && !open; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(open);

        ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":" + std::to_string(version)
                    + ",\"client\":{\"name\":\"Client\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");

        bool gotWelcome = false;
        for (int i = 0; i < 200; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    auto p = juce::JSON::parse(juce::String(s));
                    if (p["type"].toString() == "welcome")
                    {
                        CHECK(static_cast<int>(p["version"]) == version);
                        gotWelcome = true;
                        break;
                    }
                }
                if (gotWelcome)
                {
                    msgs.clear();
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(gotWelcome);
    };

    ix::WebSocket ws1, ws2;
    std::mutex mtx1, mtx2;
    std::vector<std::string> msgs1, msgs2;
    connectAndHello(1, msgs1, mtx1, ws1);
    connectAndHello(2, msgs2, mtx2, ws2);

    // v1 client sends v1 command -> receives v1 response format ("success": true, "id": ...)
    ws1.sendText("{\"type\":\"command\",\"id\":\"v1_c\",\"method\":\"channel.fader\",\"params\":{\"channel\":1,\"value\":-5.0}}");
    // v2 client sends v2 command -> receives v2 response format ("ok": true, "seq": 1842, "appliedAtSample", "latencyMs")
    ws2.sendText("{\"type\":\"command\",\"seq\":1842,\"method\":\"param.set\",\"params\":{\"id\":\"ch.3.fader\",\"value\":\"-inf\",\"rampMs\":5}}");
    // v2 invalid command -> returns { type: "error", seq: 1843, code: 4001 }
    ws2.sendText("{\"type\":\"command\",\"seq\":1843,\"method\":\"param.set\",\"params\":{\"id\":\"ch.3.fader\",\"value\":999.0}}");

    bool gotV1 = false, gotV2Ok = false, gotV2Err = false;
    for (int i = 0; i < 200; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx1);
            for (const auto& s : msgs1)
            {
                auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "response" && p["id"].toString() == "v1_c")
                {
                    CHECK(static_cast<bool>(p["success"]) == true);
                    gotV1 = true;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(mtx2);
            for (const auto& s : msgs2)
            {
                auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "response" && static_cast<juce::int64>(p["seq"]) == 1842)
                {
                    CHECK(static_cast<bool>(p["ok"]) == true);
                    CHECK(p.hasProperty("appliedAtSample"));
                    CHECK(p.hasProperty("latencyMs"));
                    gotV2Ok = true;
                }
                if (p["type"].toString() == "error" && static_cast<juce::int64>(p["seq"]) == 1843)
                {
                    CHECK(static_cast<int>(p["code"]) == static_cast<int>(ErrorCode::ParameterOutOfRange));
                    gotV2Err = true;
                }
            }
        }
        if (gotV1 && gotV2Ok && gotV2Err)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(gotV1 && gotV2Ok && gotV2Err);
    CHECK(std::abs(engine->getChannelManager().getChannel(2)->getFaderDb() - dsd::MIN_FADER_DB) < 0.05f);

    // CP-5: Reject > 64 KiB frame cleanly
    juce::String bigPayload = "{\"type\":\"command\",\"seq\":1844,\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.name\",\"value\":\"";
    for (int k = 0; k < 66000; ++k)
        bigPayload << "a";
    bigPayload << "\"}}";
    const auto oversizeRes = parseFrame(bigPayload);
    CHECK(oversizeRes.type == MessageType::Unknown);
    CHECK(oversizeRes.parseError.contains("64 KiB"));

    ws1.stop();
    ws2.stop();
    server.stop();
    std::cout << "[PASS] M3-04 DSDCP v1+v2 coexistence, v2 envelope, -inf, and 64 KiB cap passed." << std::endl;
}

void testDscpV2EveryMethodM304()
{
    std::cout << "[TEST] M3-04 protocol verification per v2 method (CTRL 4.4)..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher disp(*engine);

    auto runV2 = [&](juce::int64 seq, const juce::String& method, const juce::String& paramsJson)
    {
        DSDCPCommand cmd;
        cmd.seq = seq;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        return disp.execute(cmd, 42, static_cast<uint64_t>(seq));
    };

    // 1. param.set + param.get (exact + glob)
    {
        auto r1 = runV2(1, "param.set", "{\"id\":\"ch.3.fader\",\"value\":-7.5,\"rampMs\":4.0}");
        CHECK(r1.success && r1.hasAppliedSample && r1.hasLatencyMs);
        CHECK(std::abs(engine->getParamStore().getFloatById("ch.3.fader") - (-7.5f)) < 0.01f);

        auto r2 = runV2(2, "param.set", "{\"id\":\"ch.1.name\",\"value\":\"Lead Vocal\"}");
        CHECK(r2.success);
        CHECK(engine->getChannelManager().getChannel(0)->getName() == "Lead Vocal");

        auto rBad = runV2(3, "param.set", "{\"id\":\"ch.99.nope\",\"value\":1.0}");
        CHECK(!rBad.success && rBad.errorCode == ErrorCode::NotFound);

        auto rGetOne = runV2(4, "param.get", "{\"id\":\"ch.3.fader\"}");
        CHECK(rGetOne.success);
        CHECK(std::abs(static_cast<double>(rGetOne.data["values"]["ch.3.fader"]) - (-7.5)) < 0.01);

        auto rGetGlob = runV2(5, "param.get", "{\"id\":\"ch.3.*\"}");
        CHECK(rGetGlob.success && static_cast<int>(rGetGlob.data["count"]) >= 12);
        CHECK(rGetGlob.data["values"].hasProperty("ch.3.gain"));
    }

    // 2. param.setMany (atomic)
    {
        auto rMany = runV2(6, "param.setMany", "{\"items\":[{\"id\":\"ch.2.fader\",\"value\":-11.0},{\"id\":\"ch.2.mute\",\"value\":true}],\"rampMs\":2.0}");
        CHECK(rMany.success && static_cast<int>(rMany.data["appliedCount"]) == 2);
        CHECK(std::abs(engine->getChannelManager().getChannel(1)->getFaderDb() - (-11.0f)) < 0.05f);
        CHECK(engine->getChannelManager().getChannel(1)->getMute());
    }

    // 3. param.safe
    {
        auto rSafeCh = runV2(7, "param.safe", "{\"id\":\"ch.4\",\"safe\":true}");
        CHECK(rSafeCh.success && engine->getPresetManager().isChannelSafe(4));
        auto rSafeParam = runV2(8, "param.safe", "{\"id\":\"ch.5.fader\",\"safe\":true}");
        CHECK(rSafeParam.success && engine->getPresetManager().isParamSafe("ch.5.fader"));
    }

    // 4. preset.list / preset.store / preset.recall / preset.delete
    {
        auto rList = runV2(9, "preset.list", "{}");
        CHECK(rList.success && rList.data["presets"].size() >= 4);

        auto rStore = runV2(10, "preset.store", "{\"id\":\"user.test_mix\",\"name\":\"Test Mix\",\"scope\":{\"mix\":true,\"processing\":true,\"routing\":true,\"system\":false}}");
        CHECK(rStore.success);

        // Mutate param before recalling
        CHECK(runV2(11, "param.set", "{\"id\":\"ch.3.fader\",\"value\":-2.0}").success);

        auto rRecall = runV2(12, "preset.recall", "{\"id\":\"user.test_mix\",\"transitionMs\":0.0}");
        CHECK(rRecall.success && rRecall.hasRecallTiming);
        CHECK(rRecall.recallMs < 10.0 && !rRecall.budgetExceeded);
        CHECK(std::abs(engine->getChannelManager().getChannel(2)->getFaderDb() - (-7.5f)) < 0.1f);

        auto rRecallName = runV2(13, "preset.recall", "{\"name\":\"Singing\"}");
        CHECK(rRecallName.success && engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeSingingId);

        auto rDelBuiltIn = runV2(14, "preset.delete", "{\"id\":\"mode.singing\"}");
        CHECK(!rDelBuiltIn.success && rDelBuiltIn.errorCode == ErrorCode::Conflict);

        auto rDelUser = runV2(15, "preset.delete", "{\"id\":\"user.test_mix\"}");
        CHECK(rDelUser.success);
    }

    // 5. source.assign & source.list
    {
        CHECK(runV2(16, "source.assign", "{\"ch\":1,\"source\":{\"kind\":\"sine\",\"frequencyHz\":880,\"amplitude\":0.3}}").success);
        CHECK(dynamic_cast<const dsd::SineGeneratorSource*>(engine->getChannelManager().getChannel(0)->getInputSource()) != nullptr);

        CHECK(runV2(17, "source.assign", "{\"ch\":2,\"source\":{\"kind\":\"noise\",\"amplitude\":0.1}}").success);
        CHECK(dynamic_cast<const dsd::NoiseGeneratorSource*>(engine->getChannelManager().getChannel(1)->getInputSource()) != nullptr);

        CHECK(runV2(18, "source.assign", "{\"ch\":3,\"source\":{\"kind\":\"device\",\"left\":0,\"right\":1}}").success);
        CHECK(dynamic_cast<const dsd::HardwareInputSource*>(engine->getChannelManager().getChannel(2)->getInputSource()) != nullptr);

        auto rSrcPlayer = runV2(19, "source.assign", "{\"ch\":1,\"source\":{\"kind\":\"player\"}}");
        CHECK(!rSrcPlayer.success && rSrcPlayer.errorCode == ErrorCode::NotImplemented && rSrcPlayer.errorMessage.contains("M7-06"));
        auto rSrcVirt = runV2(20, "source.assign", "{\"ch\":1,\"source\":{\"kind\":\"virtual\"}}");
        CHECK(!rSrcVirt.success && rSrcVirt.errorCode == ErrorCode::NotImplemented && rSrcVirt.errorMessage.contains("M9-01"));

        auto rSrcList = runV2(21, "source.list", "{\"ch\":1}");
        CHECK(rSrcList.success && rSrcList.data["channels"].size() == 1);
        CHECK(rSrcList.data["channels"][0]["source"]["kind"].toString() == "generator.sine");
    }

    // 6. plugin.list / plugin.bypass / plugin.param
    {
        auto gate = dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kGateId);
        CHECK(gate != nullptr);
        engine->getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::move(gate), "DSD Gate");

        auto rPlugList = runV2(22, "plugin.list", "{\"ch\":1}");
        CHECK(rPlugList.success && rPlugList.data["plugins"].size() == 1);

        CHECK(runV2(23, "plugin.bypass", "{\"ch\":1,\"slot\":1,\"bypassed\":true}").success);
        CHECK(engine->getChannelManager().getChannel(0)->getPluginRack().isBypassed(0));

        CHECK(runV2(24, "plugin.param", "{\"ch\":1,\"slot\":1,\"index\":0,\"value\":0.4}").success);
        const float pVal = engine->getChannelManager().getChannel(0)->getPluginRack().getSlot(0)->instance->getParameters()[0]->getValue();
        CHECK(std::abs(pVal - 0.4f) < 0.05f);
    }

    // 7. route.set
    {
        CHECK(runV2(25, "route.set", "{\"from\":\"ch.1\",\"to\":\"out.3\",\"enabled\":true,\"level\":-6.0,\"pre\":true,\"pan\":0.5}").success);
        CHECK(engine->getRoutingEngine().isRouteEnabled(0, 2));
        CHECK(engine->getRoutingEngine().isRoutePreFader(0, 2));
        CHECK(std::abs(engine->getRoutingEngine().getRouteGainDb(0, 2) - (-6.0f)) < 0.01f);
        CHECK(std::abs(engine->getRoutingEngine().getRoutePan(0, 2) - 0.5f) < 0.01f);
    }

    // 8. loudness.target / loudness.reset / limiter.set / duck.rule.set / system.info
    {
        CHECK(runV2(26, "loudness.target", "{\"bus\":\"out.2\",\"target\":-16.0}").success);
        CHECK(std::abs(engine->getOutputManager().getOutput(1)->getLoudnessTargetLufs() - (-16.0f)) < 0.01f);
        CHECK(runV2(27, "loudness.reset", "{\"bus\":\"out.2\"}").success);

        CHECK(runV2(28, "limiter.set", "{\"bus\":\"master\",\"enabled\":true,\"ceiling\":-1.5,\"release\":80.0}").success);
        CHECK(engine->getBusBank().getMaster(0)->getLimiter().isEnabled());
        CHECK(std::abs(engine->getBusBank().getMaster(0)->getLimiter().getCeilingDb() - (-1.5f)) < 0.01f);

        CHECK(runV2(29, "duck.rule.set", "{\"rule\":1,\"enabled\":true,\"trigger\":0,\"targets\":[2,3],\"thresholdDb\":-30.0,\"depthDb\":-9.0}").success);
        CHECK(engine->getAutoDucker().getRule(0).enabled.load());
        CHECK(engine->getAutoDucker().getRule(0).targetMask.load() == ((1u << 1) | (1u << 2)));

        auto rSys = runV2(30, "system.info", "{}");
        CHECK(rSys.success && static_cast<int>(rSys.data["blockSize"]) == 128);
        CHECK(rSys.data["latency"].hasProperty("totalInputToOutputMs"));
    }

    // 9. rec.* (M6-07) + delay.* / talkback.set + R-02 surface.lock stub (M6-08)
    {
        const juce::File tmpRec = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                      .getChildFile("dsd_m304_rec_probe.wav");
        const auto pJson = "{\"format\":\"float32\",\"tracks\":[\"ch.1.post_gain\",\"master\"],\"path\":\""
            + tmpRec.getFullPathName().replace("\\", "\\\\").toStdString() + "\"}";
        auto rRec = runV2(31, "rec.start", pJson);
        CHECK(rRec.success && rRec.data["recording"]);
        auto rMk = runV2(32, "rec.marker", "{\"label\":\"M304Probe\"}");
        CHECK(rMk.success && rMk.data["label"].toString() == "M304Probe");
        auto rStop = runV2(33, "rec.stop", "{}");
        CHECK(rStop.success && !rStop.data["recording"]);
        tmpRec.deleteFile();
        tmpRec.getSiblingFile(tmpRec.getFileNameWithoutExtension() + "_markers.csv").deleteFile();

        auto rDelBad = runV2(34, "delay.dump", "{\"bus\":\"master\"}");
        CHECK(!rDelBad.success && rDelBad.errorCode == ErrorCode::ParameterOutOfRange);
        CHECK(runV2(35, "delay.set", "{\"bus\":\"stream\",\"seconds\":10.0}").success);
        CHECK(runV2(36, "delay.dump", "{\"bus\":\"mtx.1\",\"seconds\":5.0}").success);
        auto rTb = runV2(37, "talkback.set", "{\"on\":true}");
        CHECK(rTb.success);
        CHECK(engine->getBusBank().isTalkbackEnabled());
        CHECK(runV2(38, "talkback.set", "{\"on\":false}").success);
        CHECK(!engine->getBusBank().isTalkbackEnabled());
        auto rLock = runV2(39, "surface.lock", "{\"locked\":true}");
        CHECK(rLock.success && rLock.data["locked"]);
        auto rBlk = runV2(40, "channel.fader", "{\"channel\":0,\"value\":-10.0}");
        CHECK(!rBlk.success && rBlk.errorCode == ErrorCode::SurfaceLocked);
        auto rAllowMute = runV2(41, "channel.mute", "{\"channel\":0,\"value\":true}");
        CHECK(rAllowMute.success);
        CHECK(runV2(42, "surface.lock", "{\"locked\":false}").success);
        CHECK(runV2(43, "channel.fader", "{\"channel\":0,\"value\":-10.0}").success);
    }

    std::cout << "[PASS] M3-04 every DSDCP v2 method verified cleanly." << std::endl;
}

void testDscpV2EventsAndTelemetryM304()
{
    std::cout << "[TEST] M3-04 DSDCP v2 topics (param/preset/loudness/meter/system)..." << std::endl;

    auto engine = makeTestEngine();
    const int port = 9196;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9196");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> open{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            open = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();
    for (int i = 0; i < 200 && !open; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(open);

    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"V2Tel\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    for (int i = 0; i < 200; ++i)
    {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2) { msgs.clear(); ready = true; }
        }
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    ws.sendText("{\"type\":\"subscribe\",\"topics\":[\"param\",\"preset\",\"loudness\",\"meter\",\"system\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    // Trigger param change + preset recall + force periodic poll
    ws.sendText("{\"type\":\"command\",\"seq\":100,\"method\":\"param.set\",\"params\":{\"id\":\"ch.2.fader\",\"value\":-4.0}}");
    ws.sendText("{\"type\":\"command\",\"seq\":101,\"method\":\"preset.recall\",\"params\":{\"name\":\"Chat\"}}");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    server.getStateObserver().pollV2Events(true);
    server.getStateObserver().pollMeters();

    bool gotParam = false, gotPreset = false, gotLoudness = false, gotSystem = false, gotMeter = false;
    for (int i = 0; i < 200; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : msgs)
            {
                auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "event")
                {
                    const auto ev = p["event"].toString();
                    if (ev == "param" && p.hasProperty("source") && p["changes"].isArray())
                        gotParam = true;
                    else if (ev == "preset" && p["activeId"].toString() == dsd::PresetManager::kModeChatId)
                        gotPreset = true;
                    else if (ev == "loudness" && p["buses"].isObject())
                        gotLoudness = true;
                    else if (ev == "system" && p.hasProperty("recallHistogram") && p.hasProperty("serverStates"))
                        gotSystem = true;
                    else if (ev == "meter" && p["channels"].isArray())
                        gotMeter = true;
                }
            }
        }
        if (gotParam && gotPreset && gotLoudness && gotSystem && gotMeter)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(gotParam);
    CHECK(gotPreset);
    CHECK(gotLoudness);
    CHECK(gotSystem);
    CHECK(gotMeter);

    ws.stop();
    server.stop();
    std::cout << "[PASS] M3-04 DSDCP v2 topics (param/preset/loudness/meter/system) passed." << std::endl;
}

void testOscCodecAndServerRoundTripM305()
{
    std::cout << "[TEST] M3-05 OSC server (UDP + TCP/SLIP + types i/f/s/T/F/N/d + -inf + bundles + feedback + malformed)..." << std::endl;

    auto engine = makeTestEngine();
    ControlServer server(*engine, 9197);
    // CP-4: OSC is off by default on ControlServer startup
    CHECK(!server.getOscServer().isRunning());

    OscServer& osc = server.getOscServer();
    CHECK(osc.start(0, 0, "127.0.0.1"));
    CHECK(osc.isRunning());
    const int udpPort = osc.getUdpPort();
    const int tcpPort = osc.getTcpPort();
    CHECK(udpPort > 0 && tcpPort > 0);

    // Allowlist check (CTRL 5): localhost allowed; arbitrary LAN denied unless allowlisted
    CHECK(osc.isClientIpAllowed("127.0.0.1"));
    CHECK(!osc.isClientIpAllowed("192.168.1.50"));
    osc.setClientAllowlist({"192.168.1.50"});
    CHECK(osc.isClientIpAllowed("192.168.1.50"));
    CHECK(!osc.isClientIpAllowed("192.168.1.51"));

    // Setup UDP feedback receiver socket on ephemeral port
    SOCKET fbRecvSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(fbRecvSock != INVALID_SOCKET);
    sockaddr_in fbAddr{};
    fbAddr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &fbAddr.sin_addr);
    fbAddr.sin_port = 0;
    CHECK(::bind(fbRecvSock, reinterpret_cast<const sockaddr*>(&fbAddr), sizeof(fbAddr)) == 0);
    int fbLen = sizeof(fbAddr);
    CHECK(::getsockname(fbRecvSock, reinterpret_cast<sockaddr*>(&fbAddr), &fbLen) == 0);
    const int fbPort = static_cast<int>(ntohs(fbAddr.sin_port));
    u_long nonBlocking = 1;
    ioctlsocket(fbRecvSock, FIONBIO, &nonBlocking);

    osc.setFeedbackEnabled(true);
    osc.setFeedbackTarget("127.0.0.1", fbPort);
    osc.setMeterFeedbackEnabled(true);

    // UDP sender socket
    SOCKET udpClient = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(udpClient != INVALID_SOCKET);
    sockaddr_in oscUdpDst{};
    oscUdpDst.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &oscUdpDst.sin_addr);
    oscUdpDst.sin_port = htons(static_cast<uint16_t>(udpPort));

    auto sendUdpMsg = [&](const OscMessage& m)
    {
        std::vector<uint8_t> pkt;
        CHECK(encodeOscMessage(m, pkt));
        const int sent = ::sendto(udpClient, reinterpret_cast<const char*>(pkt.data()),
                                  static_cast<int>(pkt.size()), 0,
                                  reinterpret_cast<const sockaddr*>(&oscUdpDst), sizeof(oscUdpDst));
        CHECK(sent == static_cast<int>(pkt.size()));
    };

    // 1. UDP messages: fader float, fader -inf float, bool T/F, double d, string s
    {
        OscMessage m1; m1.address = "/dsd/ch/3/fader"; m1.args.push_back(OscArg::makeFloat(-6.0f));
        sendUdpMsg(m1);

        OscMessage m2; m2.address = "/dsd/ch/4/fader"; m2.args.push_back(OscArg::makeFloat(-std::numeric_limits<float>::infinity()));
        sendUdpMsg(m2);

        OscMessage m3; m3.address = "/dsd/ch/1/mute"; m3.args.push_back(OscArg::makeBool(true));
        sendUdpMsg(m3);

        OscMessage m4; m4.address = "/dsd/ch/2/pan"; m4.args.push_back(OscArg::makeDouble(-0.75));
        sendUdpMsg(m4);

        OscMessage m5; m5.address = "/dsd/ch/1/name"; m5.args.push_back(OscArg::makeString("HostMic"));
        sendUdpMsg(m5);

        OscMessage m6; m6.address = "/dsd/preset/recall"; m6.args.push_back(OscArg::makeInt(2));
        sendUdpMsg(m6);

        OscMessage m7; m7.address = "/dsd/rec/start"; m7.args.push_back(OscArg::makeNil());
        sendUdpMsg(m7);

        OscMessage m8; m8.address = "/dsd/rec/marker"; m8.args.push_back(OscArg::makeString("OscCue"));
        sendUdpMsg(m8);
    }

    // 2. TCP + SLIP client (port 9001 behavior): send OSC message + #bundle over SLIP stream
    SOCKET tcpClient = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(tcpClient != INVALID_SOCKET);
    sockaddr_in oscTcpDst{};
    oscTcpDst.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &oscTcpDst.sin_addr);
    oscTcpDst.sin_port = htons(static_cast<uint16_t>(tcpPort));
    CHECK(::connect(tcpClient, reinterpret_cast<const sockaddr*>(&oscTcpDst), sizeof(oscTcpDst)) == 0);

    // Send TCP/SLIP /dsd/preset/recall/name s "Radio"
    {
        OscMessage mr;
        mr.address = "/dsd/preset/recall/name";
        mr.args.push_back(OscArg::makeString("Radio"));
        std::vector<uint8_t> pkt;
        CHECK(encodeOscMessage(mr, pkt));
        const auto slipPkt = slipEncode(pkt.data(), pkt.size());
        CHECK(::send(tcpClient, reinterpret_cast<const char*>(slipPkt.data()), static_cast<int>(slipPkt.size()), 0)
              == static_cast<int>(slipPkt.size()));
    }

    // Send #bundle containing /dsd/ch/5/fader -9.0 and /dsd/out/1/fader -3.0 over TCP/SLIP
    {
        OscMessage b1; b1.address = "/dsd/ch/5/fader"; b1.args.push_back(OscArg::makeFloat(-9.0f));
        OscMessage b2; b2.address = "/dsd/out/1/fader"; b2.args.push_back(OscArg::makeFloat(-3.0f));
        std::vector<uint8_t> p1, p2;
        CHECK(encodeOscMessage(b1, p1));
        CHECK(encodeOscMessage(b2, p2));

        std::vector<uint8_t> bundle;
        const char hdr[8] = { '#', 'b', 'u', 'n', 'd', 'l', 'e', '\0' };
        bundle.insert(bundle.end(), hdr, hdr + 8);
        for (int k = 0; k < 8; ++k) bundle.push_back(0); // timetag = 0
        auto pushU32 = [&](uint32_t v)
        {
            bundle.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
            bundle.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
            bundle.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
            bundle.push_back(static_cast<uint8_t>(v & 0xFF));
        };
        pushU32(static_cast<uint32_t>(p1.size()));
        bundle.insert(bundle.end(), p1.begin(), p1.end());
        pushU32(static_cast<uint32_t>(p2.size()));
        bundle.insert(bundle.end(), p2.begin(), p2.end());

        const auto slipBnd = slipEncode(bundle.data(), bundle.size());
        CHECK(::send(tcpClient, reinterpret_cast<const char*>(slipBnd.data()), static_cast<int>(slipBnd.size()), 0)
              == static_cast<int>(slipBnd.size()));
    }

    // Wait briefly for UDP + TCP/SLIP I/O thread to process everything
    for (int i = 0; i < 200; ++i)
    {
        if (engine->getOutputManager().getOutput(0)->getFaderDb() < -2.5f
            && engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeRadioId)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    CHECK(std::abs(engine->getChannelManager().getChannel(4)->getFaderDb() - (-9.0f)) < 0.05f);
    CHECK(std::abs(engine->getOutputManager().getOutput(0)->getFaderDb() - (-3.0f)) < 0.05f);
    CHECK(engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeRadioId);
    CHECK(engine->getChannelManager().getChannel(0)->getName() == "HostMic");
    CHECK(std::abs(engine->getChannelManager().getChannel(1)->getPan() - (-0.75f)) < 0.05f);
    CHECK(std::abs(engine->getChannelManager().getChannel(3)->getFaderDb() - dsd::MIN_FADER_DB) < 0.05f);
    CHECK(engine->getParamStore().getLastSource(*engine->getParamStore().findIndex("ch.5.fader")) == dsd::ParamWriteSource::Network);
    CHECK(engine->getRecorder().isRecording());
    const auto oscRecSnap = engine->getRecorder().getStatusSnapshot();
    CHECK(oscRecSnap.markers.size() == 1 && oscRecSnap.markers[0].label == "OscCue" && oscRecSnap.markers[0].source == "osc");
    engine->getRecorder().stopRecording();
    juce::File(oscRecSnap.wavPath).deleteFile();
    juce::File(oscRecSnap.csvPath).deleteFile();

    // 3. Verify optional feedback + 10 Hz /dsd/meter/<bus> packets arrived on fbRecvSock
    bool gotParamFb = false, gotMeterFb = false;
    std::vector<uint8_t> fbRx(4096);
    for (int i = 0; i < 60 && !(gotParamFb && gotMeterFb); ++i)
    {
        for (;;)
        {
            sockaddr_in from{};
            int fromLen = sizeof(from);
            const int n = ::recvfrom(fbRecvSock, reinterpret_cast<char*>(fbRx.data()),
                                     static_cast<int>(fbRx.size()), 0,
                                     reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n <= 0)
                break;
            std::vector<OscMessage> rxMsgs;
            std::string parseErr;
            if (parseOscPacket(fbRx.data(), static_cast<size_t>(n), rxMsgs, parseErr))
            {
                for (const auto& rm : rxMsgs)
                {
                    if (rm.address == "/dsd/ch/5/fader" || rm.address == "/dsd/out/1/fader")
                        gotParamFb = true;
                    if (rm.address == "/dsd/meter/master" || rm.address == "/dsd/meter/out/1")
                        gotMeterFb = true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(gotParamFb);
    CHECK(gotMeterFb);

    // 4. Reject malformed packets and > 8 KiB oversize packet cleanly
    const uint64_t badBefore = osc.getMalformedRejected();
    const uint8_t garbage[] = { 'n', 'o', 't', '_', 'o', 's', 'c', 0xFF, 0x01 };
    CHECK(!osc.processRawPacket(garbage, sizeof(garbage)));
    std::vector<uint8_t> oversize(OSC_MAX_PACKET_BYTES + 4, 0u);
    oversize[0] = '/';
    oversize[1] = 'a';
    CHECK(!osc.processRawPacket(oversize.data(), oversize.size()));
    CHECK(osc.getMalformedRejected() == badBefore + 2);

    closesocket(fbRecvSock);
    closesocket(udpClient);
    closesocket(tcpClient);
    osc.stop();
    server.stop();
    std::cout << "[PASS] M3-05 OSC server (UDP + TCP/SLIP + i/f/s/T/F/N/d + -inf + bundles + feedback) passed." << std::endl;
}

void testWssMbedTlsPinnedFingerprintAndStorageM306()
{
    std::cout << "[TEST] M3-06 wss:// Mbed TLS self-signed generation outside repo + pinned fingerprint..." << std::endl;

    // Isolated temp dir outside repository (R-11, R-16)
    const juce::File tmpTlsDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                     .getChildFile("dsd_m306_tls_test");
    tmpTlsDir.deleteRecursively();

    auto engine = makeTestEngine();
    const int port = 9198;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));

    // First-start generation outside repository
    CHECK(server.startWithTls(tmpTlsDir, port, "127.0.0.1"));
    CHECK(server.isRunning());
    CHECK(server.isTlsEnabled());

    const auto identity = server.getTlsIdentity();
    CHECK(juce::File(identity.certPath).existsAsFile());
    CHECK(juce::File(identity.keyPath).existsAsFile());
    CHECK(identity.sha256FingerprintCompact.size() == 64);
    CHECK(identity.sha256Fingerprint.size() == 95);

    // Ensure certs stay outside repository workspace and default points to AppData\DSDMixer\tls
    CHECK(!tmpTlsDir.isAChildOf(juce::File::getCurrentWorkingDirectory()));
    CHECK(TlsIdentityManager::getDefaultTlsDirectory().getFullPathName().contains("DSDMixer"));

    // Direct Mbed TLS TLS-handshake pinning verification: match succeeds, mismatch fails!
    std::string actualFp, pinErr;
    const bool pinOk = TlsIdentityManager::handshakeAndVerifyPinnedFingerprint(
        "127.0.0.1", port, identity.sha256Fingerprint, actualFp, pinErr);
    CHECK(pinOk);
    CHECK(actualFp == identity.sha256Fingerprint);

    std::string wrongFpActual, wrongPinErr;
    const std::string bogusFp(64, '0');
    CHECK(!TlsIdentityManager::handshakeAndVerifyPinnedFingerprint(
        "127.0.0.1", port, bogusFp, wrongFpActual, wrongPinErr));
    CHECK(wrongPinErr.find("mismatch") != std::string::npos);

    // End-to-end wss:// DSDCP v2 command over Mbed TLS using pinned certificate PEM
    ix::WebSocket wssClient;
    ix::SocketTLSOptions tlsOpts;
    tlsOpts.caFile = identity.certPath;
    wssClient.setTLSOptions(tlsOpts);
    wssClient.setUrl("wss://127.0.0.1:9198");

    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> open{false};
    wssClient.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            open = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    wssClient.start();
    for (int i = 0; i < 300 && !open; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(open);

    wssClient.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"WSS\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    wssClient.sendText("{\"type\":\"command\",\"seq\":601,\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":-8.5}}");

    bool gotAck = false;
    for (int i = 0; i < 300 && !gotAck; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : msgs)
            {
                auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "response" && static_cast<juce::int64>(p["seq"]) == 601 && static_cast<bool>(p["ok"]))
                {
                    gotAck = true;
                    break;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(gotAck);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getFaderDb() - (-8.5f)) < 0.05f);

    wssClient.stop();
    server.stop();

    // Second start reuses the persisted keypair & keeps identical SHA-256 fingerprint
    ControlServer server2(*engine, port);
    CHECK(server2.setPin("842719"));
    CHECK(server2.startWithTls(tmpTlsDir, port, "127.0.0.1"));
    CHECK(server2.getTlsFingerprint() == identity.sha256Fingerprint);
    server2.stop();

    tmpTlsDir.deleteRecursively();
    std::cout << "[PASS] M3-06 wss:// Mbed TLS handshake, SAN/pinning verification, and persistence passed." << std::endl;
}

void testQrContentAndOneTimePairingDeviceTokenM307()
{
    std::cout << "[TEST] M3-07 QR payload (wss URL + SHA-256 fingerprint + 1-time code), 256-bit token, persistence, revocation..." << std::endl;

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m307_pairing_test");
    tmpDir.deleteRecursively();
    tmpDir.createDirectory();
    const juce::File pairedFile = tmpDir.getChildFile("paired_devices.json");

    auto engine = makeTestEngine();
    const int port = 9199;
    {
        ControlServer server(*engine, port);
        server.getClientManager().setPairedDevicesFile(pairedFile, false);
        CHECK(server.startWithTls(tmpDir, port, "127.0.0.1"));

        const std::string fp = server.getTlsFingerprint();
        CHECK(fp.size() == 95);

        // Check QR content contains wss:// URL, SHA-256 fingerprint, and active one-time pairing code
        const juce::String qrJson = server.getPairingQrPayload("192.168.18.3");
        const auto qrVar = juce::JSON::parse(qrJson);
        CHECK(qrVar["url"].toString() == "wss://192.168.18.3:9199");
        CHECK(qrVar["fingerprint"].toString() == juce::String(fp));
        const juce::String oneTimeCode = qrVar["code"].toString();
        CHECK(oneTimeCode.length() >= 8);

        // Verify Nayuki qrcodegen produces a scannable QR symbol from the payload
        const auto qrSymbol = qrcodegen::QrCode::encodeText(qrJson.toRawUTF8(), qrcodegen::QrCode::Ecc::MEDIUM);
        CHECK(qrSymbol.getSize() >= 21);

        ix::SocketTLSOptions tlsOpts;
        tlsOpts.caFile = server.getTlsIdentity().certPath;

        // 1. Pair using one-time code -> receive 256-bit random deviceToken (64 hex chars)
        std::string issuedToken, issuedDevId;
        {
            ix::WebSocket ws;
            ws.setTLSOptions(tlsOpts);
            ws.setUrl("wss://127.0.0.1:9199");
            std::mutex mtx;
            std::vector<std::string> msgs;
            std::atomic<bool> open{false};
            ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
            {
                if (m->type == ix::WebSocketMessageType::Open) open = true;
                else if (m->type == ix::WebSocketMessageType::Message)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    msgs.push_back(m->str);
                }
            });
            ws.start();
            for (int i = 0; i < 300 && !open; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            CHECK(open);

            ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"A9 Tablet\",\"type\":\"control_surface\"},\"auth\":{\"code\":\""
                        + oneTimeCode.toStdString() + "\"}}");

            for (int i = 0; i < 200 && issuedToken.empty(); ++i)
            {
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    for (const auto& s : msgs)
                    {
                        auto p = juce::JSON::parse(juce::String(s));
                        if (p["type"].toString() == "welcome")
                        {
                            CHECK(p["session"]["role"].toString() == "control");
                            issuedToken = p["session"]["deviceToken"].toString().toStdString();
                            issuedDevId = p["session"]["deviceId"].toString().toStdString();
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            ws.stop();
        }
        CHECK(issuedToken.size() == 64); // 256-bit hex
        CHECK(!issuedDevId.empty());

        // 2. Replaying same one-time pairing code MUST fail
        {
            ix::WebSocket wsReplay;
            wsReplay.setTLSOptions(tlsOpts);
            wsReplay.setUrl("wss://127.0.0.1:9199");
            std::mutex mtx;
            std::vector<std::string> msgs;
            std::atomic<bool> open{false};
            wsReplay.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
            {
                if (m->type == ix::WebSocketMessageType::Open) open = true;
                else if (m->type == ix::WebSocketMessageType::Message)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    msgs.push_back(m->str);
                }
            });
            wsReplay.start();
            for (int i = 0; i < 300 && !open; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            CHECK(open);

            wsReplay.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"Replay\",\"type\":\"control_surface\"},\"auth\":{\"code\":\""
                              + oneTimeCode.toStdString() + "\"}}");
            bool gotErr = false;
            for (int i = 0; i < 200 && !gotErr; ++i)
            {
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    for (const auto& s : msgs)
                    {
                        auto p = juce::JSON::parse(juce::String(s));
                        if (p["type"].toString() == "error" && static_cast<int>(p["error"]["code"]) == static_cast<int>(ErrorCode::NotAuthenticated))
                            gotErr = true;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(gotErr);
            wsReplay.stop();
        }
        server.stop();

        // 3. Restart server & reload paired_devices.json -> token still authenticates cleanly!
        ControlServer server2(*engine, port);
        server2.getClientManager().setPairedDevicesFile(pairedFile, true);
        CHECK(server2.startWithTls(tmpDir, port, "127.0.0.1"));

        {
            ix::WebSocket wsTok;
            wsTok.setTLSOptions(tlsOpts);
            wsTok.setUrl("wss://127.0.0.1:9199");
            std::mutex mtx;
            std::vector<std::string> msgs;
            std::atomic<bool> open{false};
            wsTok.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
            {
                if (m->type == ix::WebSocketMessageType::Open) open = true;
                else if (m->type == ix::WebSocketMessageType::Message)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    msgs.push_back(m->str);
                }
            });
            wsTok.start();
            for (int i = 0; i < 300 && !open; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            CHECK(open);
            wsTok.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"A9\",\"type\":\"control_surface\"},\"auth\":{\"token\":\""
                           + issuedToken + "\"}}");
            bool gotWelcome = false;
            for (int i = 0; i < 200 && !gotWelcome; ++i)
            {
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    for (const auto& s : msgs)
                    {
                        auto p = juce::JSON::parse(juce::String(s));
                        if (p["type"].toString() == "welcome")
                        {
                            CHECK(p["session"]["deviceId"].toString().toStdString() == issuedDevId);
                            CHECK(!p["session"].hasProperty("deviceToken")); // token NOT re-issued on reconnect
                            gotWelcome = true;
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(gotWelcome);
            wsTok.stop();
        }

        // 4. Revoke paired device -> next reconnect rejected!
        CHECK(server2.getClientManager().revokePairedDevice(issuedDevId));
        {
            ix::WebSocket wsRev;
            wsRev.setTLSOptions(tlsOpts);
            wsRev.setUrl("wss://127.0.0.1:9199");
            std::mutex mtx;
            std::vector<std::string> msgs;
            std::atomic<bool> open{false};
            wsRev.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
            {
                if (m->type == ix::WebSocketMessageType::Open) open = true;
                else if (m->type == ix::WebSocketMessageType::Message)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    msgs.push_back(m->str);
                }
            });
            wsRev.start();
            for (int i = 0; i < 300 && !open; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            CHECK(open);
            wsRev.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"A9\",\"type\":\"control_surface\"},\"auth\":{\"token\":\""
                           + issuedToken + "\"}}");
            bool gotErr = false;
            for (int i = 0; i < 200 && !gotErr; ++i)
            {
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    for (const auto& s : msgs)
                    {
                        auto p = juce::JSON::parse(juce::String(s));
                        if (p["type"].toString() == "error" && static_cast<int>(p["error"]["code"]) == static_cast<int>(ErrorCode::NotAuthenticated))
                            gotErr = true;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            CHECK(gotErr);
            wsRev.stop();
        }
        server2.stop();
    }

    tmpDir.deleteRecursively();
    std::cout << "[PASS] M3-07 QR payload, one-time pairing, 256-bit token persistence & revocation passed." << std::endl;
}

void testClientRolesControlOperatorViewM307()
{
    std::cout << "[TEST] M3-07 Role enforcement per role: control vs operator vs view (CTRL SEC-6)..." << std::endl;

    auto engine = makeTestEngine();
    const int port = 9200;
    ControlServer server(*engine, port);
    CHECK(server.start(port, "127.0.0.1"));

    auto pairAndConnect = [&](ClientRole role, const std::string& clientName, ix::WebSocket& ws,
                              std::mutex& mtx, std::vector<std::string>& msgs)
    {
        const std::string code = server.generateOneTimePairingCode(role, 120);
        ws.setUrl("ws://127.0.0.1:9200");
        std::atomic<bool> open{false};
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
        {
            if (m->type == ix::WebSocketMessageType::Open) open = true;
            else if (m->type == ix::WebSocketMessageType::Message)
            {
                std::lock_guard<std::mutex> lock(mtx);
                msgs.push_back(m->str);
            }
        });
        ws.start();
        for (int i = 0; i < 200 && !open; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(open);

        ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\""
                    + clientName + "\",\"type\":\"control_surface\"},\"auth\":{\"code\":\"" + code + "\"}}");
        bool gotWelcome = false;
        for (int i = 0; i < 200 && !gotWelcome; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    auto p = juce::JSON::parse(juce::String(s));
                    if (p["type"].toString() == "welcome")
                    {
                        CHECK(p["session"]["role"].toString() == roleToString(role));
                        gotWelcome = true;
                    }
                }
                if (gotWelcome) msgs.clear();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(gotWelcome);
    };

    auto sendV2Wait = [&](ix::WebSocket& ws, std::mutex& mtx, std::vector<std::string>& msgs,
                          juce::int64 seq, const std::string& method, const std::string& paramsJson) -> juce::var
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.clear();
        }
        ws.sendText("{\"type\":\"command\",\"seq\":" + std::to_string(seq) + ",\"method\":\"" + method
                    + "\",\"params\":" + paramsJson + "}");
        for (int i = 0; i < 200; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    auto p = juce::JSON::parse(juce::String(s));
                    const auto t = p["type"].toString();
                    if ((t == "response" || t == "error") && static_cast<juce::int64>(p["seq"]) == seq)
                        return p;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return {};
    };

    ix::WebSocket wsCtrl, wsOp, wsView;
    std::mutex mCtrl, mOp, mView;
    std::vector<std::string> vCtrl, vOp, vView;
    pairAndConnect(ClientRole::Control,  "Ctrl", wsCtrl, mCtrl, vCtrl);
    pairAndConnect(ClientRole::Operator, "Op",   wsOp,   mOp,   vOp);
    pairAndConnect(ClientRole::View,     "View", wsView, mView, vView);

    // 1. Control role: routing + preset.store + param.set(gain) + limiter.set ALL allowed
    {
        auto r1 = sendV2Wait(wsCtrl, mCtrl, vCtrl, 1, "route.set", "{\"from\":\"ch.1\",\"to\":\"out.2\",\"enabled\":true}");
        CHECK(r1["type"].toString() == "response" && static_cast<bool>(r1["ok"]));
        auto r2 = sendV2Wait(wsCtrl, mCtrl, vCtrl, 2, "preset.store", "{\"id\":\"user.role_test\",\"name\":\"Role Test\"}");
        CHECK(r2["type"].toString() == "response" && static_cast<bool>(r2["ok"]));
        auto r3 = sendV2Wait(wsCtrl, mCtrl, vCtrl, 3, "param.set", "{\"id\":\"ch.1.gain\",\"value\":4.0}");
        CHECK(r3["type"].toString() == "response" && static_cast<bool>(r3["ok"]));
        auto r4 = sendV2Wait(wsCtrl, mCtrl, vCtrl, 4, "preset.delete", "{\"id\":\"user.role_test\"}");
        CHECK(r4["type"].toString() == "response" && static_cast<bool>(r4["ok"]));
    }

    // 2. Operator role: presets/faders/mutes allowed; routing, gain, source, preset store/delete, sys settings DENIED (4011)
    {
        auto a1 = sendV2Wait(wsOp, mOp, vOp, 10, "preset.recall", "{\"name\":\"Chat\"}");
        CHECK(a1["type"].toString() == "response" && static_cast<bool>(a1["ok"]));
        auto a2 = sendV2Wait(wsOp, mOp, vOp, 11, "param.set", "{\"id\":\"ch.2.fader\",\"value\":-5.0}");
        CHECK(a2["type"].toString() == "response" && static_cast<bool>(a2["ok"]));
        auto a3 = sendV2Wait(wsOp, mOp, vOp, 12, "channel.mute", "{\"channel\":1,\"value\":true}");
        CHECK(a3["type"].toString() == "response" && static_cast<bool>(a3["ok"]));

        auto d1 = sendV2Wait(wsOp, mOp, vOp, 13, "route.set", "{\"from\":\"ch.1\",\"to\":\"out.2\",\"enabled\":false}");
        CHECK(d1["type"].toString() == "error" && static_cast<int>(d1["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto d2 = sendV2Wait(wsOp, mOp, vOp, 14, "preset.store", "{\"name\":\"Forbidden\"}");
        CHECK(d2["type"].toString() == "error" && static_cast<int>(d2["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto d3 = sendV2Wait(wsOp, mOp, vOp, 15, "source.assign", "{\"ch\":1,\"source\":{\"kind\":\"sine\"}}");
        CHECK(d3["type"].toString() == "error" && static_cast<int>(d3["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto d4 = sendV2Wait(wsOp, mOp, vOp, 16, "param.set", "{\"id\":\"ch.1.gain\",\"value\":2.0}");
        CHECK(d4["type"].toString() == "error" && static_cast<int>(d4["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto d5 = sendV2Wait(wsOp, mOp, vOp, 17, "param.set", "{\"id\":\"out.1.send.ch.1.level\",\"value\":-6.0}");
        CHECK(d5["type"].toString() == "error" && static_cast<int>(d5["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto d6 = sendV2Wait(wsOp, mOp, vOp, 18, "limiter.set", "{\"bus\":\"master\",\"enabled\":false}");
        CHECK(d6["type"].toString() == "error" && static_cast<int>(d6["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
    }

    // 3. View role: read queries + telemetry allowed; ALL writes DENIED (4011)
    {
        auto q1 = sendV2Wait(wsView, mView, vView, 20, "param.get", "{\"id\":\"ch.2.fader\"}");
        CHECK(q1["type"].toString() == "response" && static_cast<bool>(q1["ok"]));
        auto q2 = sendV2Wait(wsView, mView, vView, 21, "system.info", "{}");
        CHECK(q2["type"].toString() == "response" && static_cast<bool>(q2["ok"]));

        auto w1 = sendV2Wait(wsView, mView, vView, 22, "param.set", "{\"id\":\"ch.2.fader\",\"value\":0.0}");
        CHECK(w1["type"].toString() == "error" && static_cast<int>(w1["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto w2 = sendV2Wait(wsView, mView, vView, 23, "preset.recall", "{\"name\":\"Singing\"}");
        CHECK(w2["type"].toString() == "error" && static_cast<int>(w2["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
        auto w3 = sendV2Wait(wsView, mView, vView, 24, "channel.mute", "{\"channel\":0,\"value\":true}");
        CHECK(w3["type"].toString() == "error" && static_cast<int>(w3["code"]) == static_cast<int>(ErrorCode::PermissionDenied));
    }

    wsCtrl.stop();
    wsOp.stop();
    wsView.stop();
    server.stop();
    std::cout << "[PASS] M3-07 control / operator / view role checks passed." << std::endl;
}

static void testParserFuzzing1MillionM308()
{
    std::cout << "[TEST] M3-08 Parser fuzzing (1,000,000 inputs per parser + oversize/nesting guards)..." << std::endl;

    uint64_t rngState = 0xD5D0308012345678ULL;
    auto nextU64 = [&rngState]() noexcept -> uint64_t
    {
        rngState ^= rngState >> 12;
        rngState ^= rngState << 25;
        rngState ^= rngState >> 27;
        return rngState * 0x2545F4914F6CDD1DULL;
    };

    const auto startTime = std::chrono::steady_clock::now();

    // -------------------------------------------------------------------------
    // 1. DSDCP JSON frame + command parser (parseFrame + extractCommand): 1,000,000 inputs
    // -------------------------------------------------------------------------
    {
        // Deeply nested JSON (> 64 levels) must reject cleanly without stack overflow
        std::string deepArr(128, '[');
        deepArr.append(128, ']');
        auto deepRes = parseFrame(juce::String::fromUTF8(deepArr.data(), static_cast<int>(deepArr.size())));
        CHECK(deepRes.type == MessageType::Unknown && deepRes.parseError.isNotEmpty());

        std::string deepObj;
        for (int k = 0; k < 80; ++k) deepObj += "{\"a\":";
        deepObj += "1";
        for (int k = 0; k < 80; ++k) deepObj += "}";
        auto deepObjRes = parseFrame(juce::String::fromUTF8(deepObj.data(), static_cast<int>(deepObj.size())));
        CHECK(deepObjRes.type == MessageType::Unknown && deepObjRes.parseError.isNotEmpty());

        // Exact 64 KiB boundary & >64 KiB rejection (CP-5)
        std::string atLimit = "{\"type\":\"ping\",\"timestamp\":1,\"pad\":\"" + std::string(DSDCP_MAX_MESSAGE_BYTES - 42, 'x') + "\"}";
        CHECK(atLimit.size() <= DSDCP_MAX_MESSAGE_BYTES);
        auto okBoundary = parseFrame(juce::String::fromUTF8(atLimit.data(), static_cast<int>(atLimit.size())));
        CHECK(okBoundary.type == MessageType::Ping);

        std::string oversize65k = "{\"type\":\"ping\",\"pad\":\"" + std::string(DSDCP_MAX_MESSAGE_BYTES, 'x') + "\"}";
        CHECK(oversize65k.size() > DSDCP_MAX_MESSAGE_BYTES);
        auto badOversize = parseFrame(juce::String::fromUTF8(oversize65k.data(), static_cast<int>(oversize65k.size())));
        CHECK(badOversize.type == MessageType::Unknown && badOversize.parseError.isNotEmpty());

        const std::vector<std::string> jsonSeeds = {
            R"({"type":"command","id":"1","method":"channel.mute","params":{"channel":0,"value":true}})",
            R"({"type":"command","seq":42,"method":"param.set","params":{"id":"ch.1.fader","value":"-inf"}})",
            R"({"type":"command","seq":7,"method":"param.setMany","params":{"items":[{"id":"ch.1.fader","value":-6.5},{"id":"ch.2.mute","value":true}]}})",
            R"({"type":"command","seq":9,"method":"preset.recall","params":{"name":"Singing"}})",
            R"({"type":"hello","protocol":"DSDCP","version":2,"client":{"name":"Fuzz","type":"test"},"token":"abc"})",
            R"({"type":"subscribe","topics":["param","meter","preset","system"]})",
            R"({"type":"ping","timestamp":123456})",
            R"({"type":"goodbye"})"
        };

        static constexpr const char kJsonCharset[] =
            "{}[]:,\"'\\truefalsn0123456789.-+eEabcdefghijklmnopqrstuvwxyz_/ \t\r\n\x7f";
        constexpr size_t kCharsetLen = sizeof(kJsonCharset) - 1;

        std::string buf;
        buf.reserve(512);
        DSDCPCommand cmd;
        int validCommands = 0;

        for (int i = 0; i < 1000000; ++i)
        {
            const uint64_t r = nextU64();
            const int mode = static_cast<int>(r & 3ULL);
            buf.clear();

            if (mode == 0)
            {
                const size_t len = static_cast<size_t>((r >> 8) % 64ULL);
                for (size_t j = 0; j < len; ++j)
                    buf.push_back(kJsonCharset[nextU64() % kCharsetLen]);
            }
            else if (mode == 1)
            {
                buf = jsonSeeds[static_cast<size_t>((r >> 8) % jsonSeeds.size())];
                const int mutations = 1 + static_cast<int>((r >> 16) % 4ULL);
                for (int m = 0; m < mutations && !buf.empty(); ++m)
                {
                    const size_t pos = static_cast<size_t>(nextU64() % buf.size());
                    buf[pos] = kJsonCharset[nextU64() % kCharsetLen];
                }
                if (((r >> 24) & 3ULL) == 0ULL && buf.size() > 4)
                    buf.resize(static_cast<size_t>(nextU64() % buf.size()));
            }
            else if (mode == 2)
            {
                const int openDepth = 1 + static_cast<int>((r >> 8) % 72ULL);
                for (int d = 0; d < openDepth; ++d)
                    buf.push_back(((d + static_cast<int>(r)) & 1) ? '[' : '{');
                buf.append("\"k\":1");
                if (((r >> 16) & 1ULL) != 0ULL)
                {
                    for (int d = openDepth - 1; d >= 0; --d)
                        buf.push_back(((d + static_cast<int>(r)) & 1) ? ']' : '}');
                }
            }
            else
            {
                buf = jsonSeeds[static_cast<size_t>((r >> 8) % jsonSeeds.size())];
                if ((r & 0x10ULL) != 0ULL && buf.size() > 16)
                    buf[buf.size() - 2] = '1';
            }

            const auto frame = parseFrame(juce::String::fromUTF8(buf.data(), static_cast<int>(buf.size())));
            if (frame.type == MessageType::Command)
            {
                const int ver = ((r & 0x20ULL) != 0ULL) ? DSDCP_VERSION_V2 : DSDCP_VERSION_V1;
                if (!extractCommand(frame, cmd, ver).has_value())
                    ++validCommands;
            }
        }
        CHECK(validCommands > 0);
    }

    // -------------------------------------------------------------------------
    // 2. OSC 1.0 packet parser (parseOscPacket): 1,000,000 inputs
    // -------------------------------------------------------------------------
    {
        std::vector<OscMessage> msgs;
        std::string err;

        // Exact 8 KiB boundary & >8 KiB rejection (CP-5)
        {
            OscMessage maxMsg;
            maxMsg.address = "/dsd/test"; // 12 bytes padded + ",s\0\0" (4 bytes) + strLen+pad
            std::string bigStr(OSC_MAX_PACKET_BYTES - 24u, 'a'); // total = 12 + 4 + (8168+1+padding=8172) = 8188 <= 8192
            maxMsg.args.push_back(OscArg::makeString(bigStr));
            std::vector<uint8_t> encoded;
            CHECK(encodeOscMessage(maxMsg, encoded));
            CHECK(encoded.size() <= OSC_MAX_PACKET_BYTES);
            CHECK(parseOscPacket(encoded.data(), encoded.size(), msgs, err));

            std::vector<uint8_t> over8k(OSC_MAX_PACKET_BYTES + 1u, 0);
            std::memcpy(over8k.data(), encoded.data(), (std::min)(encoded.size(), over8k.size()));
            CHECK(!parseOscPacket(over8k.data(), over8k.size(), msgs, err));
        }

        // Seed valid binary OSC messages + bundle
        std::vector<std::vector<uint8_t>> oscSeeds;
        {
            OscMessage m1;
            m1.address = "/dsd/ch.1.fader";
            m1.args.push_back(OscArg::makeFloat(-12.5f));
            std::vector<uint8_t> b1;
            encodeOscMessage(m1, b1);
            oscSeeds.push_back(b1);

            OscMessage m2;
            m2.address = "/dsd/preset/recall";
            m2.args.push_back(OscArg::makeString("Singing"));
            std::vector<uint8_t> b2;
            encodeOscMessage(m2, b2);
            oscSeeds.push_back(b2);

            std::vector<uint8_t> bundle = { '#', 'b', 'u', 'n', 'd', 'l', 'e', '\0', 0, 0, 0, 0, 0, 0, 0, 1 };
            auto appendElem = [&](const std::vector<uint8_t>& elem)
            {
                const uint32_t sz = static_cast<uint32_t>(elem.size());
                bundle.push_back(static_cast<uint8_t>((sz >> 24) & 0xFFu));
                bundle.push_back(static_cast<uint8_t>((sz >> 16) & 0xFFu));
                bundle.push_back(static_cast<uint8_t>((sz >> 8) & 0xFFu));
                bundle.push_back(static_cast<uint8_t>(sz & 0xFFu));
                bundle.insert(bundle.end(), elem.begin(), elem.end());
            };
            appendElem(b1);
            appendElem(b2);
            oscSeeds.push_back(std::move(bundle));
        }

        std::vector<uint8_t> pkt(256);
        int validOsc = 0;

        for (int i = 0; i < 1000000; ++i)
        {
            const uint64_t r = nextU64();
            const int mode = static_cast<int>(r & 3ULL);
            size_t len = 0;

            if (mode == 0)
            {
                len = static_cast<size_t>((r >> 8) % 96ULL);
                for (size_t j = 0; j < len; ++j)
                    pkt[j] = static_cast<uint8_t>(nextU64() & 0xFFu);
            }
            else if (mode == 1)
            {
                const auto& seed = oscSeeds[static_cast<size_t>((r >> 8) % oscSeeds.size())];
                len = seed.size();
                std::memcpy(pkt.data(), seed.data(), len);
                const size_t flips = 1u + static_cast<size_t>((r >> 16) % 4ULL);
                for (size_t f = 0; f < flips && len > 0; ++f)
                    pkt[static_cast<size_t>(nextU64() % len)] = static_cast<uint8_t>(nextU64() & 0xFFu);
                if (((r >> 24) & 3ULL) == 0ULL && len > 0)
                    len = static_cast<size_t>(nextU64() % len);
            }
            else if (mode == 2)
            {
                // Adversarial #bundle framing headers & extreme lengths
                static const uint8_t kBundleHdr[8] = { '#', 'b', 'u', 'n', 'd', 'l', 'e', 0 };
                std::memcpy(pkt.data(), kBundleHdr, 8);
                len = 16u + static_cast<size_t>((r >> 8) % 48ULL);
                for (size_t j = 8; j < len; ++j)
                    pkt[j] = static_cast<uint8_t>(nextU64() & 0xFFu);
            }
            else
            {
                const auto& seed = oscSeeds[static_cast<size_t>((r >> 8) % oscSeeds.size())];
                len = seed.size();
                std::memcpy(pkt.data(), seed.data(), len);
            }

            if (parseOscPacket(pkt.data(), len, msgs, err))
                ++validOsc;
        }
        CHECK(validOsc > 0);
    }

    // -------------------------------------------------------------------------
    // 3. RFC 1055 SLIP stream parser (SlipDecoder::feed): 1,000,000 chunks
    // -------------------------------------------------------------------------
    {
        SlipDecoder slip;
        std::vector<OscMessage> msgs;
        std::string err;

        OscMessage validMsg;
        validMsg.address = "/dsd/ch.2.mute";
        validMsg.args.push_back(OscArg::makeBool(true));
        std::vector<uint8_t> validRaw;
        encodeOscMessage(validMsg, validRaw);
        const std::vector<uint8_t> validSlip = slipEncode(validRaw.data(), validRaw.size());

        std::vector<uint8_t> chunk(64);
        int slipPackets = 0;
        auto onSlipPacket = [&](const uint8_t* pData, size_t pLen)
        {
            CHECK(pLen > 0 && pLen <= SlipDecoder::kMaxFrameBytes);
            ++slipPackets;
            parseOscPacket(pData, pLen, msgs, err);
        };

        for (int i = 0; i < 1000000; ++i)
        {
            const uint64_t r = nextU64();
            if ((r & 0xFFULL) == 0ULL)
            {
                slip.feed(validSlip.data(), validSlip.size(), onSlipPacket);
                continue;
            }
            const size_t len = 1u + static_cast<size_t>((r >> 8) % 24ULL);
            for (size_t j = 0; j < len; ++j)
            {
                const uint64_t x = nextU64();
                const uint8_t sel = static_cast<uint8_t>(x & 0x0Fu);
                if (sel == 0u)      chunk[j] = 0xC0u;
                else if (sel == 1u) chunk[j] = 0xDBu;
                else if (sel == 2u) chunk[j] = 0xDCu;
                else if (sel == 3u) chunk[j] = 0xDDu;
                else                chunk[j] = static_cast<uint8_t>(x >> 8);
            }
            slip.feed(chunk.data(), len, onSlipPacket);
        }

        // Verify oversize SLIP (>8 KiB without END) drops safely and next packet recovers
        const auto dropsBefore = slip.getOversizeDropCount();
        std::vector<uint8_t> giantRaw(OSC_MAX_PACKET_BYTES + 256u, 0x41u);
        slip.feed(giantRaw.data(), giantRaw.size(), onSlipPacket);
        static const uint8_t kEndByte = 0xC0u;
        slip.feed(&kEndByte, 1u, onSlipPacket);
        CHECK(slip.getOversizeDropCount() > dropsBefore);

        int recoveredValid = 0;
        slip.feed(validSlip.data(), validSlip.size(), [&](const uint8_t* pData, size_t pLen)
        {
            if (parseOscPacket(pData, pLen, msgs, err) && !msgs.empty() && msgs[0].address == "/dsd/ch.2.mute")
                ++recoveredValid;
        });
        CHECK(recoveredValid == 1);
        CHECK(slipPackets > 0);
    }

    const double elapsedSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
    std::cout << "[PASS] M3-08 3,000,000 fuzz inputs (DSDCP + OSC + SLIP) completed cleanly in "
              << elapsedSec << " s." << std::endl;
}

class TimingMockAudioDevice final : public juce::AudioIODevice
{
public:
    TimingMockAudioDevice(double sr, int bs)
        : juce::AudioIODevice("Loopback Clock", "WASAPI")
        , sampleRate_(sr)
        , bufferSize_(bs)
    {
        inChans_.setRange(0, 2, true);
        outChans_.setRange(0, 2, true);
    }

    juce::StringArray getOutputChannelNames() override { return { "Out 1", "Out 2" }; }
    juce::StringArray getInputChannelNames() override { return { "In 1", "In 2" }; }
    juce::Array<double> getAvailableSampleRates() override { return { sampleRate_ }; }
    juce::Array<int> getAvailableBufferSizes() override { return { bufferSize_ }; }
    int getDefaultBufferSize() override { return bufferSize_; }
    juce::String open(const juce::BigInteger&, const juce::BigInteger&, double sr, int bs) override
    {
        sampleRate_ = sr;
        bufferSize_ = bs;
        open_ = true;
        return {};
    }
    void close() override { playing_ = false; open_ = false; }
    bool isOpen() override { return open_; }
    void start(juce::AudioIODeviceCallback*) override { playing_ = true; }
    void stop() override { playing_ = false; }
    bool isPlaying() override { return playing_; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return bufferSize_; }
    double getCurrentSampleRate() override { return sampleRate_; }
    int getCurrentBitDepth() override { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return outChans_; }
    juce::BigInteger getActiveInputChannels() const override { return inChans_; }
    int getOutputLatencyInSamples() override { return bufferSize_; }
    int getInputLatencyInSamples() override { return bufferSize_; }

private:
    double sampleRate_;
    int bufferSize_;
    juce::BigInteger inChans_;
    juce::BigInteger outChans_;
    bool open_ { true };
    bool playing_ { true };
};

static double computePercentile(std::vector<double> vals, double pct)
{
    if (vals.empty())
        return 0.0;
    std::sort(vals.begin(), vals.end());
    const size_t idx = static_cast<size_t>(std::ceil((pct / 100.0) * static_cast<double>(vals.size() - 1u)));
    return vals[(std::min)(idx, vals.size() - 1u)];
}

static void runLoopbackTimingCase(int blockSize,
                                  int timedIterations,
                                  double recallLimitP99Ms,
                                  double cmdLimitP99Ms)
{
    auto engine = makeTestEngine();
    TimingMockAudioDevice clockDev(48000.0, blockSize);
    engine->audioDeviceAboutToStart(&clockDev);
    engine->getOutputManager().getOutput(0)->setMonitor(false);
    auto* ch0 = engine->getChannelManager().getChannel(0);
    CHECK(ch0 != nullptr);
    auto sine = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.5f);
    sine->setEnabled(true);
    ch0->setInputSource(std::move(sine));
    ch0->setMute(false);
    ch0->setFaderDb(0.0f);
    engine->getRoutingEngine().setRouteEnabled(0, 0, true);
    engine->getRoutingEngine().setRouteGainDb(0, 0, 0.0f);
    engine->getSnapshotEngine().resetLatencyMetrics();

    const int wsPort = (blockSize == 128) ? 9198 : 9199;
    ControlServer server(*engine, wsPort);
    CHECK(server.setPin("842719"));
    CHECK(server.start(wsPort));
    CHECK(server.getOscServer().start(0, -1, "127.0.0.1"));
    const int oscPort = server.getOscServer().getUdpPort();
    CHECK(oscPort > 0);

    // Start QPC-clocked audio callback thread simulating hardware 48 kHz blocks
    std::atomic<bool> stopAudio { false };
    std::atomic<uint64_t> blockCounter { 0 };
    std::atomic<int64_t> lastOutChangeQpc { 0 };
    std::atomic<float> lastOutAbsMax { 0.0f };

    std::thread audioThread([&]()
    {
        juce::AudioBuffer<float> inBuf(2, blockSize);
        juce::AudioBuffer<float> outBuf(8, blockSize);
        for (int s = 0; s < blockSize; ++s)
        {
            inBuf.setSample(0, s, 0.5f);
            inBuf.setSample(1, s, 0.5f);
        }
        juce::AudioIODeviceCallbackContext ctx{};
        float* outPtrs[8];
        for (int c = 0; c < 8; ++c)
            outPtrs[c] = outBuf.getWritePointer(c);

        const int64_t freq = juce::Time::getHighResolutionTicksPerSecond();
        const int64_t periodTicks = (freq * static_cast<int64_t>(blockSize)) / 48000LL;
        int64_t nextTick = juce::Time::getHighResolutionTicks() + periodTicks;

        float prevOutAbs = -1.0f;
        while (!stopAudio.load(std::memory_order_acquire))
        {
            while (juce::Time::getHighResolutionTicks() < nextTick && !stopAudio.load(std::memory_order_relaxed))
                std::this_thread::yield();
            if (stopAudio.load(std::memory_order_acquire))
                break;

            engine->audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outPtrs, 8, blockSize, ctx);
            const int64_t doneTicks = juce::Time::getHighResolutionTicks();

            float peak = 0.0f;
            if (auto* out0 = engine->getOutputManager().getOutput(0))
                peak = out0->getBuffer().getMagnitude(0, 0, blockSize);
            if (prevOutAbs >= 0.0f && std::abs(peak - prevOutAbs) > 0.01f)
                lastOutChangeQpc.store(doneTicks, std::memory_order_release);
            prevOutAbs = peak;
            lastOutAbsMax.store(peak, std::memory_order_relaxed);
            blockCounter.fetch_add(1, std::memory_order_release);

            nextTick += periodTicks;
            const int64_t now = juce::Time::getHighResolutionTicks();
            if (nextTick < now - periodTicks * 2)
                nextTick = now + periodTicks;
        }
    });

    // Warm up a few audio blocks
    while (blockCounter.load(std::memory_order_acquire) < 5)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));

    // Headless DSDCP v2 WebSocket loopback client
    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:" + std::to_string(wsPort));
    std::mutex wsMtx;
    std::condition_variable wsCv;
    std::vector<juce::var> wsMsgs;
    std::atomic<bool> wsOpen { false };
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            wsOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            auto parsed = juce::JSON::parse(juce::String(m->str));
            std::lock_guard<std::mutex> lk(wsMtx);
            wsMsgs.push_back(std::move(parsed));
            wsCv.notify_all();
        }
    });
    ws.start();
    for (int i = 0; i < 400 && !wsOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(wsOpen);

    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"LoopbackBench\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    {
        std::unique_lock<std::mutex> lk(wsMtx);
        CHECK(wsCv.wait_for(lk, std::chrono::seconds(2), [&]() { return wsMsgs.size() >= 2; }));
        wsMsgs.clear();
    }
    ws.sendText("{\"type\":\"subscribe\",\"topics\":[\"system\",\"preset\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(15));

    // Headless OSC UDP client socket
    SOCKET oscSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(oscSock != INVALID_SOCKET);
    sockaddr_in oscAddr{};
    oscAddr.sin_family = AF_INET;
    oscAddr.sin_port = htons(static_cast<uint16_t>(oscPort));
    inet_pton(AF_INET, "127.0.0.1", &oscAddr.sin_addr);

    auto sendDscpWait = [&](juce::int64 seq, const std::string& json) -> std::pair<double, juce::var>
    {
        const int64_t tSend = juce::Time::getHighResolutionTicks();
        ws.sendText(json);
        juce::var matched;
        std::unique_lock<std::mutex> lk(wsMtx);
        const bool ok = wsCv.wait_for(lk, std::chrono::seconds(2), [&]()
        {
            for (const auto& v : wsMsgs)
            {
                if (v["type"].toString() == "response" && static_cast<juce::int64>(v["seq"]) == seq)
                {
                    matched = v;
                    return true;
                }
            }
            return false;
        });
        wsMsgs.clear();
        const int64_t tAck = juce::Time::getHighResolutionTicks();
        CHECK(ok);
        return { juce::Time::highResolutionTicksToSeconds(tAck - tSend) * 1000.0, matched };
    };

    uint64_t rng = 0x309BEEFULL ^ static_cast<uint64_t>(blockSize);
    auto nextPhaseMs = [&]() noexcept -> double
    {
        rng ^= rng >> 12;
        rng ^= rng << 25;
        rng ^= rng >> 27;
        const double u = static_cast<double>(rng & 0xFFFFULL) / 65535.0;
        return u * (static_cast<double>(blockSize) / 48.0);
    };

    std::vector<double> wsRecallRttMs;
    std::vector<double> wsCmdRttMs;
    wsRecallRttMs.reserve(static_cast<size_t>(timedIterations));
    wsCmdRttMs.reserve(static_cast<size_t>(timedIterations));

    juce::int64 seq = 1;
    const double blockPeriodMs = static_cast<double>(blockSize) / 48.0;
    const int64_t freq = juce::Time::getHighResolutionTicksPerSecond();

    // Measure live loopback recalls & param commands across randomized sub-block arrival phases
    for (int i = 0; i < timedIterations; ++i)
    {
        // Jitter arrival within one block period via QPC spin-yield so arrivals sample random phases in [0, blockMs)
        const double jitterMs = nextPhaseMs();
        const int64_t targetTicks = juce::Time::getHighResolutionTicks()
                                  + static_cast<int64_t>((jitterMs / 1000.0) * static_cast<double>(freq));
        while (juce::Time::getHighResolutionTicks() < targetTicks)
            std::this_thread::yield();

        const bool useSinging = ((i & 1) == 0);
        const std::string presetName = useSinging ? "Singing" : "Radio";

        if ((i % 4) == 3)
        {
            // Every 4th recall arrives via OSC UDP /dsd/preset/recall/name
            OscMessage oscRec;
            oscRec.address = "/dsd/preset/recall/name";
            oscRec.args.push_back(OscArg::makeString(presetName));
            std::vector<uint8_t> pkt;
            encodeOscMessage(oscRec, pkt);
            ::sendto(oscSock, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()),
                     0, reinterpret_cast<const sockaddr*>(&oscAddr), sizeof(oscAddr));

            // Remote fader command via OSC
            OscMessage oscFad;
            oscFad.address = "/dsd/ch/1/fader";
            oscFad.args.push_back(OscArg::makeFloat(useSinging ? -2.0f : -14.0f));
            encodeOscMessage(oscFad, pkt);
            ::sendto(oscSock, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()),
                     0, reinterpret_cast<const sockaddr*>(&oscAddr), sizeof(oscAddr));
            // Wait ~1 block so audio thread consumes and records QPC latency
            const uint64_t prevB = blockCounter.load(std::memory_order_acquire);
            while (blockCounter.load(std::memory_order_acquire) <= prevB)
                std::this_thread::yield();
        }
        else
        {
            // DSDCP v2 recall
            const auto rSeq = seq++;
            const auto [rttRec, recResp] = sendDscpWait(
                rSeq,
                "{\"type\":\"command\",\"seq\":" + std::to_string(rSeq)
                    + ",\"method\":\"preset.recall\",\"params\":{\"name\":\"" + presetName + "\"}}");
            CHECK(static_cast<bool>(recResp["ok"]));
            wsRecallRttMs.push_back(rttRec);

            // DSDCP v2 param.set (remote fader)
            const auto cSeq = seq++;
            const float targetFad = useSinging ? -1.5f : -15.0f;
            const auto [rttCmd, cmdResp] = sendDscpWait(
                cSeq,
                "{\"type\":\"command\",\"seq\":" + std::to_string(cSeq)
                    + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":"
                    + std::to_string(targetFad) + "}}");
            CHECK(static_cast<bool>(cmdResp["ok"]));
            wsCmdRttMs.push_back(rttCmd);
        }
    }

    // Drain any final async OSC acks into SnapshotEngine histograms
    for (int k = 0; k < 5; ++k)
    {
        engine->getSnapshotEngine().drainEventsNonRt();
        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(std::ceil(blockPeriodMs)) + 2));
    }
    engine->getSnapshotEngine().drainEventsNonRt();

    const auto recallSummary = engine->getSnapshotEngine().getRecallLatencySummary();
    const auto cmdSummary = engine->getSnapshotEngine().getCommandLatencySummary();
    const double wsRecallP99 = computePercentile(wsRecallRttMs, 99.0);
    const double wsCmdP99 = computePercentile(wsCmdRttMs, 99.0);

    // Also verify output audio amplitude reacts on block transition (no frozen/silent audio path)
    {
        const auto uSeq = seq++;
        sendDscpWait(uSeq, "{\"type\":\"command\",\"seq\":" + std::to_string(uSeq)
                           + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":0.0}}");
        const uint64_t b0 = blockCounter.load(std::memory_order_acquire);
        while (blockCounter.load(std::memory_order_acquire) < b0 + 3)
            std::this_thread::yield();

        lastOutChangeQpc.store(0, std::memory_order_release);
        const auto mSeq1 = seq++;
        sendDscpWait(mSeq1, "{\"type\":\"command\",\"seq\":" + std::to_string(mSeq1)
                            + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.mute\",\"value\":true}}");
        const uint64_t b1 = blockCounter.load(std::memory_order_acquire);
        while (blockCounter.load(std::memory_order_acquire) < b1 + 3)
            std::this_thread::yield();

        const auto mSeq2 = seq++;
        sendDscpWait(mSeq2, "{\"type\":\"command\",\"seq\":" + std::to_string(mSeq2)
                            + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.mute\",\"value\":false}}");
        const uint64_t b2 = blockCounter.load(std::memory_order_acquire);
        while (blockCounter.load(std::memory_order_acquire) < b2 + 3)
            std::this_thread::yield();

        CHECK(lastOutChangeQpc.load(std::memory_order_acquire) != 0);
    }

    // Check system.info & system event carry both recallHistogram and commandHistogram with buckets
    const auto sysSeq = seq++;
    const auto [sysRtt, sysInfo] = sendDscpWait(
        sysSeq, "{\"type\":\"command\",\"seq\":" + std::to_string(sysSeq) + ",\"method\":\"system.info\",\"params\":{}}");
    (void) sysRtt;
    CHECK(static_cast<bool>(sysInfo["ok"]));
    const auto infoRes = sysInfo["result"];
    CHECK(infoRes["recallHistogram"].hasProperty("buckets") && infoRes["recallHistogram"]["buckets"].isArray());
    CHECK(infoRes["recallHistogram"].hasProperty("upperEdgesMs") && infoRes["recallHistogram"]["upperEdgesMs"].isArray());
    CHECK(static_cast<juce::int64>(infoRes["recallHistogram"]["count"]) >= timedIterations);
    CHECK(infoRes["commandHistogram"].hasProperty("buckets") && infoRes["commandHistogram"]["buckets"].isArray());
    CHECK(static_cast<juce::int64>(infoRes["commandHistogram"]["count"]) >= timedIterations);

    // Force a "system" telemetry event and verify it arrives with both histograms
    {
        std::lock_guard<std::mutex> lk(wsMtx);
        wsMsgs.clear();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));
    server.getStateObserver().pollV2Events(true);
    bool gotSystemEvent = false;
    {
        std::unique_lock<std::mutex> lk(wsMtx);
        wsCv.wait_for(lk, std::chrono::seconds(2), [&]()
        {
            for (const auto& v : wsMsgs)
            {
                if (v["type"].toString() == "event" && v["event"].toString() == "system")
                {
                    if (v["recallHistogram"].hasProperty("buckets")
                        && v["commandHistogram"].hasProperty("buckets")
                        && static_cast<juce::int64>(v["recallHistogram"]["count"]) >= timedIterations)
                    {
                        gotSystemEvent = true;
                        return true;
                    }
                }
            }
            return false;
        });
    }
    CHECK(gotSystemEvent);

    std::cout << "  [" << blockSize << " smp @ 48kHz] recall: n=" << recallSummary.count
              << " p50=" << recallSummary.p50Ms << " ms, p99=" << recallSummary.p99Ms
              << " ms, max=" << recallSummary.maxMs << " ms (wsRttP99=" << wsRecallP99
              << " ms, limit < " << recallLimitP99Ms << " ms)" << std::endl;
    std::cout << "  [" << blockSize << " smp @ 48kHz] command: n=" << cmdSummary.count
              << " p50=" << cmdSummary.p50Ms << " ms, p99=" << cmdSummary.p99Ms
              << " ms, max=" << cmdSummary.maxMs << " ms (wsRttP99=" << wsCmdP99
              << " ms, limit < " << cmdLimitP99Ms << " ms)" << std::endl;

    CHECK(recallSummary.p99Ms < recallLimitP99Ms);
    CHECK(cmdSummary.p99Ms < cmdLimitP99Ms);
    CHECK(wsRecallP99 < recallLimitP99Ms);
    CHECK(wsCmdP99 < cmdLimitP99Ms);
    CHECK(engine->getSnapshotEngine().getCommandOverflowCount() == 0);

    ::closesocket(oscSock);
    ws.stop();
    stopAudio.store(true, std::memory_order_release);
    if (audioThread.joinable())
        audioThread.join();
    engine->audioDeviceStopped();
    server.getOscServer().stop();
    server.stop();
}

static void testRecallAndCommandTimingM309()
{
    std::cout << "[TEST] M3-09 Recall & command timing (headles loopback @ 128/256 samples + 10k histogram)..." << std::endl;

    // 1. Live loopback client + timed 48 kHz engine at 256 samples (p99 < 10 ms) & 128 samples (p99 < 7 ms)
    runLoopbackTimingCase(256, 300, 10.0, 10.0);
    runLoopbackTimingCase(128, 300, 7.0, 7.0);

    // 2. PRESET 10 10,000-recall & 10,000-command histogram integrity check (zero eviction at 10k)
    {
        auto engine = makeTestEngine();
        TimingMockAudioDevice clockDev(48000.0, 128);
        engine->audioDeviceAboutToStart(&clockDev);
        engine->getSnapshotEngine().resetLatencyMetrics();

        juce::AudioBuffer<float> inBuf(2, 128);
        juce::AudioBuffer<float> outBuf(8, 128);
        inBuf.clear();
        juce::AudioIODeviceCallbackContext ctx{};
        float* outPtrs[8];
        for (int c = 0; c < 8; ++c)
            outPtrs[c] = outBuf.getWritePointer(c);

        const auto faderIdx = engine->getParamStore().findIndex("ch.1.fader");
        CHECK(faderIdx.has_value());

        for (int i = 0; i < 10000; ++i)
        {
            const std::string modeId = ((i & 1) == 0) ? "mode.singing" : "mode.radio";
            CHECK(engine->getPresetManager().recallPresetById(modeId, 0, static_cast<uint64_t>(i + 1), ParamWriteSource::Network));
            CHECK(engine->getSnapshotEngine().enqueueParamWrite(*faderIdx, ((i & 1) == 0) ? -1.0f : -6.0f, -1.0f, 0, static_cast<uint64_t>(i + 1), ParamWriteSource::Network));
            engine->audioDeviceIOCallbackWithContext(inBuf.getArrayOfReadPointers(), 2, outPtrs, 8, 128, ctx);
            if ((i & 63) == 63)
            {
                engine->getSnapshotEngine().drainEventsNonRt();
                engine->getSnapshotEngine().reclaimRetiredSnapshots(*engine);
            }
        }
        engine->getSnapshotEngine().drainEventsNonRt();
        engine->getSnapshotEngine().reclaimRetiredSnapshots(*engine);

        const auto rSum = engine->getSnapshotEngine().getRecallLatencySummary();
        const auto cSum = engine->getSnapshotEngine().getCommandLatencySummary();
        uint64_t bucketSumR = 0, bucketSumC = 0;
        for (auto b : rSum.bucketCounts) bucketSumR += b;
        for (auto b : cSum.bucketCounts) bucketSumC += b;
        CHECK(rSum.count == 10000 && bucketSumR == 10000);
        CHECK(cSum.count == 10000 && bucketSumC == 10000);
        CHECK(rSum.p99Ms < 7.0 && cSum.p99Ms < 7.0);
        engine->audioDeviceStopped();
        std::cout << "  [10k recall/cmd stress] recall n=" << rSum.count << " p50=" << rSum.p50Ms
                  << " ms p99=" << rSum.p99Ms << " ms | cmd n=" << cSum.count << " p99=" << cSum.p99Ms << " ms" << std::endl;
    }

    std::cout << "[PASS] M3-09 Recall & command timing passed (< 10 ms @ 256, < 7 ms @ 128)." << std::endl;
}

static void testRemoteOnlyEngineProcessM311()
{
    std::cout << "[TEST] M3-11 Remote-only headless engine process (DSDCP v2 + OSC recall/fader + --quit-after)..." << std::endl;

    const auto exeSelf = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto appExe = exeSelf.getParentDirectory()
        .getChildFile("DSDMixer_artefacts")
        .getChildFile("Release")
        .getChildFile("DSD Mixer.exe");
    CHECK(appExe.existsAsFile());
    if (!appExe.existsAsFile())
        return;

    juce::ChildProcess proc;
    const juce::StringArray cmdArgs {
        appExe.getFullPathName(),
        "--remote-only",
        "--isolated",
        "--bind=127.0.0.1",
        "--port=9195",
        "--osc-port=9095",
        "--pin=842719",
        "--quit-after=7"
    };
    CHECK(proc.start(cmdArgs));

    // Wait for ControlServer on ws://127.0.0.1:9195 to become ready
    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9195");
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<juce::var> msgs;
    std::atomic<bool> wsOpen { false };
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
        {
            wsOpen = true;
            cv.notify_all();
        }
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            auto parsed = juce::JSON::parse(juce::String(m->str));
            std::lock_guard<std::mutex> lk(mtx);
            msgs.push_back(std::move(parsed));
            cv.notify_all();
        }
    });

    for (int attempt = 0; attempt < 40 && !wsOpen; ++attempt)
    {
        if (attempt == 0)
            ws.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    CHECK(wsOpen);
    if (!wsOpen)
    {
        proc.kill();
        return;
    }

    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"RemoteOnlyClient\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    {
        std::unique_lock<std::mutex> lk(mtx);
        CHECK(cv.wait_for(lk, std::chrono::seconds(3), [&]() { return msgs.size() >= 2; }));
        msgs.clear();
    }

    auto sendWaitSeq = [&](juce::int64 seq, const std::string& json) -> juce::var
    {
        ws.sendText(json);
        juce::var out;
        std::unique_lock<std::mutex> lk(mtx);
        const bool ok = cv.wait_for(lk, std::chrono::seconds(3), [&]()
        {
            for (const auto& v : msgs)
            {
                if (v["type"].toString() == "response" && static_cast<juce::int64>(v["seq"]) == seq)
                {
                    out = v;
                    return true;
                }
            }
            return false;
        });
        msgs.clear();
        CHECK(ok);
        return out;
    };

    // 1. Preset recall & fader move via DSDCP v2
    const auto rRec = sendWaitSeq(1, "{\"type\":\"command\",\"seq\":1,\"method\":\"preset.recall\",\"params\":{\"name\":\"Radio\"}}");
    CHECK(static_cast<bool>(rRec["ok"]));
    const auto rFad = sendWaitSeq(2, "{\"type\":\"command\",\"seq\":2,\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":-9.5}}");
    CHECK(static_cast<bool>(rFad["ok"]));
    const auto rGet1 = sendWaitSeq(3, "{\"type\":\"command\",\"seq\":3,\"method\":\"param.get\",\"params\":{\"id\":\"ch.1.fader\"}}");
    CHECK(static_cast<bool>(rGet1["ok"]) && std::abs(static_cast<double>(rGet1["result"]["values"]["ch.1.fader"]) - (-9.5)) < 0.05);

    // 2. Preset recall & fader move via OSC UDP
    SOCKET oscSock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(oscSock != INVALID_SOCKET);
    sockaddr_in oscAddr{};
    oscAddr.sin_family = AF_INET;
    oscAddr.sin_port = htons(9095);
    inet_pton(AF_INET, "127.0.0.1", &oscAddr.sin_addr);

    auto sendOsc = [&](const OscMessage& m)
    {
        std::vector<uint8_t> pkt;
        CHECK(encodeOscMessage(m, pkt));
        const int sent = ::sendto(oscSock, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()),
                                  0, reinterpret_cast<const sockaddr*>(&oscAddr), sizeof(oscAddr));
        CHECK(sent == static_cast<int>(pkt.size()));
    };

    OscMessage oscRecall;
    oscRecall.address = "/dsd/preset/recall/name";
    oscRecall.args.push_back(OscArg::makeString("Chat"));
    sendOsc(oscRecall);

    OscMessage oscFader;
    oscFader.address = "/dsd/ch/2/fader";
    oscFader.args.push_back(OscArg::makeFloat(-6.25f));
    sendOsc(oscFader);

    ::closesocket(oscSock);

    bool oscApplied = false;
    for (int i = 0; i < 30 && !oscApplied; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        const auto pList = sendWaitSeq(10 + i * 2, "{\"type\":\"command\",\"seq\":" + std::to_string(10 + i * 2) + ",\"method\":\"preset.list\",\"params\":{}}");
        const auto pFad2 = sendWaitSeq(11 + i * 2, "{\"type\":\"command\",\"seq\":" + std::to_string(11 + i * 2) + ",\"method\":\"param.get\",\"params\":{\"id\":\"ch.2.fader\"}}");
        if (pList["result"]["activeName"].toString() == "Chat"
            && std::abs(static_cast<double>(pFad2["result"]["values"]["ch.2.fader"]) - (-6.25)) < 0.05)
        {
            oscApplied = true;
        }
    }
    CHECK(oscApplied);

    ws.stop();

    // 3. Verify --quit-after cleanly exits --remote-only process with exit code 0
    CHECK(proc.waitForProcessToFinish(12000));
    CHECK(proc.getExitCode() == 0);

    std::cout << "[PASS] M3-11 Remote-only process ran DSDCP v2 + OSC recall/fader & exited cleanly via --quit-after." << std::endl;
}

void testLatencyBreakdownTelemetryM403()
{
    std::cout << "[TEST] M4-03 DSDCP v2 system.info & system event per-path latency breakdown..." << std::endl;

    auto engine = makeTestEngine();
    engine->setPrimaryDeviceLatencies(96, 144);
    engine->getChannelManager().getChannel(0)->setInputSource(std::make_unique<dsd::HardwareInputSource>(0, 1));
    auto eqPlug = dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId);
    CHECK(eqPlug != nullptr);
    engine->getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::move(eqPlug), "EQ");
    engine->getOutputManager().getOutput(0)->setDeviceChannelOffset(0);
    engine->getOutputManager().getOutput(0)->getLimiter().setEnabled(true);
    engine->getRoutingEngine().setRouteEnabled(0, 0, true);

    ControlServer server(*engine, 9203);
    CHECK(server.setPin("842719"));
    CHECK(server.start(9203));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9203");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> open{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            open = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();

    for (int i = 0; i < 60 && !open; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(open.load());

    ws.sendText(R"({"type":"hello","protocol":"DSDCP","version":2,"client":{"name":"M403Tel","type":"control_surface"},"auth":{"pin":"842719"}})");
    for (int attempt = 0; attempt < 100; ++attempt)
    {
        bool gotWelcome = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2)
            {
                for (const auto& s : msgs)
                    if (s.find("welcome") != std::string::npos)
                        gotWelcome = true;
                if (gotWelcome)
                    msgs.clear();
            }
        }
        if (gotWelcome) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    auto popSeqResponse = [&](int seq) -> DSDCPResponse
    {
        DSDCPResponse out;
        for (int attempt = 0; attempt < 80; ++attempt)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (auto it = msgs.begin(); it != msgs.end(); ++it)
                {
                    juce::var parsed = juce::JSON::parse(juce::String(*it));
                    if (auto* o = parsed.getDynamicObject())
                    {
                        if (o->getProperty("type").toString() == "response"
                            && static_cast<int>(o->getProperty("seq")) == seq)
                        {
                            out.success = static_cast<bool>(o->getProperty("ok"));
                            out.data = o->getProperty("result");
                            msgs.erase(it);
                            return out;
                        }
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return out;
    };

    ws.sendText(R"({"type":"command","seq":1,"method":"system.info","params":{}})");
    const auto sysResp = popSeqResponse(1);
    CHECK(sysResp.success);
    const auto lat = sysResp.data["latency"];
    CHECK(static_cast<int>(lat["deviceInputSamples"]) == 96);
    CHECK(static_cast<int>(lat["deviceOutputSamples"]) == 144);
    CHECK(static_cast<int>(lat["dspBlockSamples"]) == 128);
    const int limSmp = engine->getOutputManager().getOutput(0)->getLimiter().getLatencySamples();
    CHECK(limSmp > 0);
    CHECK(static_cast<int>(lat["limiterLookAheadSamples"]) == limSmp);
    CHECK(static_cast<int>(lat["totalInputToOutputSamples"]) == 96 + 128 + limSmp + 144);
    CHECK(lat["paths"].isArray() && lat["paths"].size() >= 1);

    // Subscribe to "system" 1 Hz event and verify identical M4-03 keys arrive in event frame
    ws.sendText(R"({"type":"subscribe","topics":["system"]})");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    server.getStateObserver().pollV2Events(true);

    bool gotSystemEvent = false;
    for (int attempt = 0; attempt < 100 && !gotSystemEvent; ++attempt)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : msgs)
            {
                juce::var parsed = juce::JSON::parse(juce::String(s));
                if (auto* o = parsed.getDynamicObject())
                {
                    if (o->getProperty("type").toString() == "event"
                        && o->getProperty("event").toString() == "system")
                    {
                        const auto evLat = o->getProperty("latency");
                        CHECK(static_cast<int>(evLat["deviceInputSamples"]) == 96);
                        CHECK(static_cast<int>(evLat["deviceOutputSamples"]) == 144);
                        CHECK(static_cast<int>(evLat["limiterLookAheadSamples"]) == limSmp);
                        CHECK(evLat.hasProperty("paths"));
                        gotSystemEvent = true;
                        break;
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    CHECK(gotSystemEvent);
    ws.stop();

    std::cout << "[PASS] M4-03 DSDCP v2 system telemetry latency fields verified." << std::endl;
}

// ===========================================================================
// Entry point
// ===========================================================================

void testControlServerShutdownChurnRaceFix()
{
    std::cout << "[TEST] ControlServer WebSocket shutdown churn race fix (20 cycles)..." << std::endl;
    auto engine = makeTestEngine();
    for (int i = 0; i < 20; ++i)
    {
        const int port = 9210 + (i % 5);
        ControlServer server(*engine, port);
        CHECK(server.setPin("395821"));
        CHECK(server.start(port));

        ix::WebSocket ws;
        ws.disableAutomaticReconnection();
        ws.setUrl("ws://127.0.0.1:" + std::to_string(port));
        std::atomic<bool> open{false};
        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
        {
            if (m->type == ix::WebSocketMessageType::Open)
                open = true;
        });
        ws.start();
        for (int t = 0; t < 100 && !open.load(); ++t)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));

        if ((i % 2) == 0)
        {
            ws.stop();
            server.stop();
        }
        else
        {
            // Reverse teardown order: server stops while client is still open
            server.stop();
            ws.stop();
        }
    }
    std::cout << "[PASS] ControlServer WebSocket shutdown churn race fix (20 cycles)." << std::endl;
}

#ifdef _WIN32
namespace
{
    HANDLE openTestNamedPipeClient(const std::string& pipeName, DWORD timeoutMs = 2000)
    {
        const int needed = MultiByteToWideChar(CP_UTF8, 0, pipeName.c_str(), static_cast<int>(pipeName.size()), nullptr, 0);
        std::wstring wide(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, pipeName.c_str(), static_cast<int>(pipeName.size()), wide.data(), needed);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline)
        {
            HANDLE h = CreateFileW(wide.c_str(),
                                   GENERIC_READ | GENERIC_WRITE,
                                   0,
                                   nullptr,
                                   OPEN_EXISTING,
                                   0,
                                   nullptr);
            if (h != INVALID_HANDLE_VALUE)
                return h;
            if (GetLastError() == ERROR_PIPE_BUSY)
                WaitNamedPipeW(wide.c_str(), 50);
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return INVALID_HANDLE_VALUE;
    }

    bool writePipeExact(HANDLE h, const void* data, DWORD bytes)
    {
        const auto* ptr = static_cast<const uint8_t*>(data);
        DWORD sent = 0;
        while (sent < bytes)
        {
            DWORD w = 0;
            if (!WriteFile(h, ptr + sent, bytes - sent, &w, nullptr) || w == 0)
                return false;
            sent += w;
        }
        return true;
    }

    bool readPipeExact(HANDLE h, void* data, DWORD bytes)
    {
        auto* ptr = static_cast<uint8_t*>(data);
        DWORD got = 0;
        while (got < bytes)
        {
            DWORD r = 0;
            if (!ReadFile(h, ptr + got, bytes - got, &r, nullptr) || r == 0)
                return false;
            got += r;
        }
        return true;
    }

    bool writeTestPipeFrame(HANDLE h, const std::string& json)
    {
        const uint32_t len = static_cast<uint32_t>(json.size());
        std::string buf;
        buf.resize(4 + len);
        buf[0] = static_cast<char>(len & 0xFFu);
        buf[1] = static_cast<char>((len >> 8) & 0xFFu);
        buf[2] = static_cast<char>((len >> 16) & 0xFFu);
        buf[3] = static_cast<char>((len >> 24) & 0xFFu);
        std::memcpy(buf.data() + 4, json.data(), len);
        return writePipeExact(h, buf.data(), static_cast<DWORD>(buf.size()));
    }

    bool readTestPipeFrame(HANDLE h, std::string& outJson)
    {
        outJson.clear();
        uint8_t hdr[4]{};
        if (!readPipeExact(h, hdr, 4))
            return false;
        const uint32_t len = static_cast<uint32_t>(hdr[0])
                           | (static_cast<uint32_t>(hdr[1]) << 8)
                           | (static_cast<uint32_t>(hdr[2]) << 16)
                           | (static_cast<uint32_t>(hdr[3]) << 24);
        if (len == 0 || len > DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES)
            return false;
        outJson.resize(len);
        return readPipeExact(h, outJson.data(), static_cast<DWORD>(len));
    }

    bool readNextCommandReply(HANDLE h, juce::var& outVar, std::string& outRaw)
    {
        for (int tries = 0; tries < 64; ++tries)
        {
            if (!readTestPipeFrame(h, outRaw))
                return false;
            outVar = juce::JSON::parse(juce::String(outRaw));
            const auto ty = outVar["type"].toString();
            if (ty == "response" || ty == "error")
                return true;
        }
        return false;
    }

    double computePercentileMs(std::vector<double> samples, double pct)
    {
        if (samples.empty())
            return 0.0;
        std::sort(samples.begin(), samples.end());
        const size_t rawIdx = static_cast<size_t>(std::ceil(pct * static_cast<double>(samples.size())) - 1.0);
        const size_t idx = (std::min)(samples.size() - 1, rawIdx);
        return samples[idx];
    }

    template <typename Pred>
    bool waitUntilLocal(Pred&& pred, int timeoutMs)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (pred())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return pred();
    }
} // namespace
#endif

static void testLocalLinkAndTelemetryShmM503()
{
    std::cout << "[TEST] M5-03 Local link (user-only ACL, 4031, 4032, framing, seqlock, <1ms p99)..." << std::endl;
#ifdef _WIN32
    auto engine = makeTestEngine();
    CommandDispatcher dispatcher(*engine);
    StateObserver observer(*engine, 60);

    const std::string suffix = "-m503-" + std::to_string(GetCurrentProcessId());
    const std::string pipeName = buildCanonicalLocalPipeNameUtf8(suffix);
    const std::string shmName = buildCanonicalTelemetryShmNameUtf8(suffix);

    CHECK(pipeName.find("\\\\.\\pipe\\dsdmixer-S-") == 0);
    CHECK(shmName.find("Local\\DSDMixer-telemetry-") == 0);

    TelemetryShmWriter shmWriter(*engine, shmName, 60);
    CHECK(shmWriter.start());
    CHECK(verifyHandleHasStrictlyCurrentUserDacl(shmWriter.getMappingHandleForTesting()));

    LocalLinkServer server(*engine, dispatcher, observer, shmWriter, pipeName);
    std::atomic<int> mismatchCallbacks{0};
    std::atomic<bool> quitRequested{false};
    server.setProtocolMismatchCallback([&](int ver, const std::string&) {
        if (ver != DSDCP_VERSION_V2)
            mismatchCallbacks.fetch_add(1);
    });
    server.setQuitCallback([&]() { quitRequested.store(true); });

    CHECK(server.start());
    CHECK(server.isLastCreatedDaclStrictlyCurrentUser());
    observer.start();

    // 1. Version mismatch (4032)
    {
        HANDLE hBad = openTestNamedPipeClient(pipeName);
        CHECK(hBad != INVALID_HANDLE_VALUE);
        CHECK(writeTestPipeFrame(hBad, "{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":1,\"client\":{\"name\":\"old\",\"type\":\"local_ui\"}}"));
        std::string reply;
        CHECK(readTestPipeFrame(hBad, reply));
        const auto v = juce::JSON::parse(juce::String(reply));
        CHECK(v["type"].toString() == "error");
        CHECK(static_cast<int>(v["error"]["code"]) == 4032);
        CHECK(v["error"]["message"].toString().containsIgnoreCase("protocol version mismatch"));
        std::string extra;
        CHECK(!readTestPipeFrame(hBad, extra)); // server closed rejected client
        CloseHandle(hBad);
        CHECK(waitUntilLocal([&]() { return mismatchCallbacks.load() >= 1; }, 1000));
    }

    // 2. Primary hello -> welcome + sync + concurrent 4031 check
    HANDLE hUi = openTestNamedPipeClient(pipeName);
    CHECK(hUi != INVALID_HANDLE_VALUE);
    CHECK(writeTestPipeFrame(hUi, "{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"dsd-mixer-ui\",\"type\":\"local_ui\",\"buildId\":\"test\"}}"));
    std::string welcomeRaw, syncRaw;
    CHECK(readTestPipeFrame(hUi, welcomeRaw));
    CHECK(readTestPipeFrame(hUi, syncRaw));
    {
        const auto wv = juce::JSON::parse(juce::String(welcomeRaw));
        const auto sv = juce::JSON::parse(juce::String(syncRaw));
        CHECK(wv["type"].toString() == "welcome");
        CHECK(static_cast<int>(wv["version"]) == 2);
        CHECK(wv["session"]["role"].toString() == "admin");
        CHECK(sv["type"].toString() == "sync");
    }

    // Second concurrent UI client must receive 4031 while primary stays unaffected
    {
        HANDLE hSecond = openTestNamedPipeClient(pipeName);
        CHECK(hSecond != INVALID_HANDLE_VALUE);
        CHECK(writeTestPipeFrame(hSecond, "{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"dup\",\"type\":\"local_ui\"}}"));
        std::string dupReply;
        CHECK(readTestPipeFrame(hSecond, dupReply));
        const auto dv = juce::JSON::parse(juce::String(dupReply));
        CHECK(dv["type"].toString() == "error");
        CHECK(static_cast<int>(dv["error"]["code"]) == 4031);
        CHECK(dv["error"]["message"].toString().containsIgnoreCase("UI already connected"));
        std::string eof;
        CHECK(!readTestPipeFrame(hSecond, eof));
        CloseHandle(hSecond);
    }

    // Primary still answers ping cleanly
    {
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"ping\",\"timestamp\":12345}"));
        std::string pongRaw;
        CHECK(readTestPipeFrame(hUi, pongRaw));
        const auto pv = juce::JSON::parse(juce::String(pongRaw));
        CHECK(pv["type"].toString() == "pong");
        CHECK(static_cast<juce::int64>(pv["timestamp"]) == 12345);
    }

    // 3. No meter topic over pipe, even if subscribed
    {
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"subscribe\",\"topics\":[\"param\",\"meter\",\"loudness\"]}"));
        observer.pollMeters();
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"ping\",\"timestamp\":54321}"));
        std::string pongRaw;
        CHECK(readTestPipeFrame(hUi, pongRaw));
        const auto pv = juce::JSON::parse(juce::String(pongRaw));
        // Must receive pong directly without any meter frame injected ahead of it
        CHECK(pv["type"].toString() == "pong");
        CHECK(static_cast<juce::int64>(pv["timestamp"]) == 54321);
    }

    // 4. telemetry.map + ui.layout.set/get + >64KiB local frame support + SessionManager persistence + plugin.editor.open built-in guard
    {
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"command\",\"seq\":10,\"method\":\"telemetry.map\",\"params\":{}}"));
        std::string mapRaw;
        juce::var mv;
        CHECK(readNextCommandReply(hUi, mv, mapRaw));
        CHECK(static_cast<bool>(mv["ok"]));
        CHECK(mv["result"]["name"].toString() == juce::String(shmName));
        CHECK(static_cast<int>(mv["result"]["version"]) == static_cast<int>(DSD_TELEMETRY_SHM_VERSION));
        CHECK(static_cast<int>(mv["result"]["sizeBytes"]) == static_cast<int>(sizeof(TelemetryShmBlock)));

        // > 64 KiB layout payload (tests local 1 MiB ceiling > WebSocket 64 KiB cap)
        const std::string bigNote(70000, 'L');
        const std::string setLayoutCmd = "{\"type\":\"command\",\"seq\":11,\"method\":\"ui.layout.set\",\"params\":{\"layout\":{\"bank\":2,\"order\":[3,1,2],\"pad\":\"" + bigNote + "\"}}}";
        CHECK(setLayoutCmd.size() > DSDCP_MAX_MESSAGE_BYTES);
        CHECK(setLayoutCmd.size() < DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES);
        CHECK(writeTestPipeFrame(hUi, setLayoutCmd));
        std::string setRespRaw;
        juce::var sr;
        CHECK(readNextCommandReply(hUi, sr, setRespRaw));
        CHECK(static_cast<bool>(sr["ok"]));
        CHECK(static_cast<int>(sr["result"]["layout"]["bank"]) == 2);

        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"command\",\"seq\":12,\"method\":\"ui.layout.get\",\"params\":{}}"));
        std::string getRespRaw;
        juce::var gr;
        CHECK(readNextCommandReply(hUi, gr, getRespRaw));
        CHECK(static_cast<bool>(gr["ok"]));
        CHECK(static_cast<int>(gr["result"]["layout"]["bank"]) == 2);

        const auto tempSession = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                     .getChildFile("m503_ui_layout_test.dsd");
        AudioDeviceManager dummyDev;
        CHECK(SessionManager::saveSessionToFile(tempSession, *engine, dummyDev));
        auto reloaded = makeTestEngine();
        CHECK(SessionManager::loadSessionFromFile(tempSession, *reloaded, dummyDev));
        const auto reloadedLayout = juce::JSON::parse(juce::String(reloaded->getUiLayoutJson()));
        CHECK(static_cast<int>(reloadedLayout["bank"]) == 2);
        tempSession.deleteFile();

        // Built-in processor rejects plugin.editor.open per ARCH 12.5
        if (auto* ch1 = engine->getChannelManager().getChannel(0))
        {
            auto eq = BuiltInPlugins::create(BuiltInPlugins::kEqId);
            CHECK(eq != nullptr);
            ch1->getPluginRack().addPlugin(std::move(eq), "DSD EQ");
        }
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"command\",\"seq\":13,\"method\":\"plugin.editor.open\",\"params\":{\"ch\":1,\"slot\":1}}"));
        std::string peRaw;
        juce::var pev;
        CHECK(readNextCommandReply(hUi, pev, peRaw));
        CHECK(pev["type"].toString() == "error");
        CHECK(static_cast<int>(pev["code"]) == static_cast<int>(ErrorCode::CommandFailed));
    }

    // 5. Framing limits (0 length and > 1 MiB header rejected cleanly with 4003)
    {
        CHECK(writeTestPipeFrame(hUi, "{\"type\":\"goodbye\"}"));
        CloseHandle(hUi);
        hUi = INVALID_HANDLE_VALUE;
        CHECK(waitUntilLocal([&]() { return !server.hasActiveUiConnection(); }, 1000));

        // 0-byte frame triggers 4003 and disconnects
        HANDLE hZero = openTestNamedPipeClient(pipeName);
        CHECK(hZero != INVALID_HANDLE_VALUE);
        const uint8_t zeroHdr[4] = { 0, 0, 0, 0 };
        CHECK(writePipeExact(hZero, zeroHdr, 4));
        std::string zReply;
        CHECK(readTestPipeFrame(hZero, zReply));
        const auto zv = juce::JSON::parse(juce::String(zReply));
        CHECK(static_cast<int>(zv["error"]["code"]) == static_cast<int>(ErrorCode::InvalidParameterType));
        std::string zEof;
        CHECK(!readTestPipeFrame(hZero, zEof));
        CloseHandle(hZero);

        // > 1 MiB frame header triggers 4003 and disconnects
        HANDLE hHuge = openTestNamedPipeClient(pipeName);
        CHECK(hHuge != INVALID_HANDLE_VALUE);
        const uint32_t hugeLen = static_cast<uint32_t>(DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES + 1);
        const uint8_t hugeHdr[4] = {
            static_cast<uint8_t>(hugeLen & 0xFFu),
            static_cast<uint8_t>((hugeLen >> 8) & 0xFFu),
            static_cast<uint8_t>((hugeLen >> 16) & 0xFFu),
            static_cast<uint8_t>((hugeLen >> 24) & 0xFFu)
        };
        CHECK(writePipeExact(hHuge, hugeHdr, 4));
        std::string hReply;
        CHECK(readTestPipeFrame(hHuge, hReply));
        const auto hv = juce::JSON::parse(juce::String(hReply));
        CHECK(static_cast<int>(hv["error"]["code"]) == static_cast<int>(ErrorCode::InvalidParameterType));
        std::string hEof;
        CHECK(!readTestPipeFrame(hHuge, hEof));
        CloseHandle(hHuge);
    }

    // 6. C++ Seqlock torn-read test across Win32 shared memory view
    {
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, shmName.c_str(), static_cast<int>(shmName.size()), nullptr, 0);
        std::wstring wideShm(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, shmName.c_str(), static_cast<int>(shmName.size()), wideShm.data(), wlen);

        HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, wideShm.c_str());
        CHECK(hMap != nullptr);
        const auto* blockPtr = static_cast<const TelemetryShmBlock*>(
            MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TelemetryShmBlock)));
        CHECK(blockPtr != nullptr);

        std::atomic<bool> writerStop{false};
        std::thread writer([&]() {
            for (int k = 1; k <= 4000 && !writerStop.load(std::memory_order_relaxed); ++k)
            {
                const float v = static_cast<float>(k) * 0.0001f;
                if (auto* ch = engine->getChannelManager().getChannel(0))
                {
                    ch->getMeterValues().peakL.store(v, std::memory_order_relaxed);
                    ch->getMeterValues().peakR.store(v, std::memory_order_relaxed);
                    ch->getMeterInput().rmsL.store(v, std::memory_order_relaxed);
                    ch->getMeterInput().rmsR.store(v, std::memory_order_relaxed);
                }
                shmWriter.writeFrameNow();
            }
        });

        int verified = 0;
        for (int tries = 0; tries < 200000 && verified < 5000; ++tries)
        {
            const uint64_t s1 = std::atomic_ref<const uint64_t>(blockPtr->header.sequence).load(std::memory_order_acquire);
            if ((s1 & 1ull) != 0ull)
                continue;
            TelemetryShmBlock copy{};
            std::memcpy(&copy, blockPtr, sizeof(copy));
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint64_t s2 = std::atomic_ref<const uint64_t>(blockPtr->header.sequence).load(std::memory_order_acquire);
            if (s1 != s2)
                continue;

            CHECK(copy.header.magic == DSD_TELEMETRY_MAGIC);
            CHECK(copy.header.version == DSD_TELEMETRY_SHM_VERSION);
            CHECK(copy.header.structSize == sizeof(TelemetryShmBlock));
            // Within a single committed frame, all four fields stored above for ch[0] match cleanly!
            CHECK(std::fabs(copy.channels[0].peakL - copy.channels[0].peakR) < 1e-6f);
            CHECK(std::fabs(copy.channels[0].peakL - copy.channelInputs[0].rmsL) < 1e-6f);
            CHECK(std::fabs(copy.channelInputs[0].rmsL - copy.channelInputs[0].rmsR) < 1e-6f);
            ++verified;
        }
        writerStop.store(true);
        writer.join();
        CHECK(verified >= 1000);
        UnmapViewOfFile(blockPtr);
        CloseHandle(hMap);
    }

    // 7. Reconnect for input-to-CommandRing p99 < 1 ms benchmark + engine.quit
    {
        TimingMockAudioDevice dev(48000.0, 128);
        engine->audioDeviceAboutToStart(&dev);

        std::atomic<bool> drainStop{false};
        std::thread audioDrainer([&]() {
            juce::AudioBuffer<float> inB(2, 128), outB(8, 128);
            inB.clear();
            juce::AudioIODeviceCallbackContext ctx{};
            float* outP[8]{};
            for (int i = 0; i < 8; ++i) outP[i] = outB.getWritePointer(i);
            while (!drainStop.load(std::memory_order_relaxed))
            {
                engine->audioDeviceIOCallbackWithContext(inB.getArrayOfReadPointers(), 2, outP, 8, 128, ctx);
                std::this_thread::sleep_for(std::chrono::microseconds(1500));
            }
        });

        HANDLE hBench = openTestNamedPipeClient(pipeName);
        CHECK(hBench != INVALID_HANDLE_VALUE);
        CHECK(writeTestPipeFrame(hBench, "{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"bench\",\"type\":\"local_ui\"}}"));
        std::string wRaw, sRaw;
        CHECK(readTestPipeFrame(hBench, wRaw));
        CHECK(readTestPipeFrame(hBench, sRaw));

        std::vector<double> rttMs;
        rttMs.reserve(400);
        int okResponses = 0;
        for (int i = 0; i < 400; ++i)
        {
            const float val = -12.0f + static_cast<float>(i % 20) * 0.5f;
            const std::string cmd = "{\"type\":\"command\",\"seq\":" + std::to_string(100 + i)
                                  + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":"
                                  + std::to_string(val) + "}}";
            const auto t0 = std::chrono::steady_clock::now();
            const bool wrote = writeTestPipeFrame(hBench, cmd);
            bool gotOk = false;
            std::string reply;
            while (wrote && readTestPipeFrame(hBench, reply))
            {
                const auto rv = juce::JSON::parse(juce::String(reply));
                if (rv["type"].toString() == "response")
                {
                    gotOk = static_cast<bool>(rv["ok"]);
                    break;
                }
            }
            const auto t1 = std::chrono::steady_clock::now();
            if (wrote && gotOk)
                ++okResponses;
            rttMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
        }
        CHECK(okResponses == 400);

        const double p50 = computePercentileMs(rttMs, 0.50);
        const double p99 = computePercentileMs(rttMs, 0.99);
        std::cout << "  [M5-03 pipe IPC -> CommandRing] n=400 p50=" << p50 << " ms p99=" << p99 << " ms" << std::endl;
        CHECK(p99 < 1.0);

        CHECK(writeTestPipeFrame(hBench, "{\"type\":\"command\",\"seq\":999,\"method\":\"engine.quit\",\"params\":{}}"));
        std::string quitReply;
        for (;;)
        {
            CHECK(readTestPipeFrame(hBench, quitReply));
            const auto qv = juce::JSON::parse(juce::String(quitReply));
            if (qv["type"].toString() == "response")
            {
                CHECK(static_cast<bool>(qv["ok"]));
                CHECK(static_cast<bool>(qv["result"]["quitting"]));
                break;
            }
        }
        CHECK(waitUntilLocal([&]() { return quitRequested.load(); }, 1000));

        CloseHandle(hBench);
        drainStop.store(true);
        audioDrainer.join();
        engine->audioDeviceStopped();
    }

    observer.stop();
    server.stop();
    shmWriter.stop();
#endif
    std::cout << "[PASS] M5-03 Local link + Telemetry SHM passed." << std::endl;
}

#ifdef _WIN32
namespace
{
    juce::File findUiExeForSupervisorTest()
    {
        auto dir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        for (int depth = 0; depth < 6; ++depth)
        {
            const auto candidate = dir.getChildFile("ui").getChildFile("target").getChildFile("release").getChildFile("dsd-mixer-ui.exe");
            if (candidate.existsAsFile())
                return candidate;
            const auto sibling = dir.getChildFile("dsd-mixer-ui.exe");
            if (sibling.existsAsFile())
                return sibling;
            dir = dir.getParentDirectory();
        }
        return {};
    }

    bool terminateProcessByPid(uint32_t pid)
    {
        if (pid == 0)
            return false;
        HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (h == nullptr)
            return false;
        const BOOL ok = TerminateProcess(h, 1);
        WaitForSingleObject(h, 2000);
        CloseHandle(h);
        return ok != FALSE;
    }

    struct ScopedTempDirCleanup
    {
        juce::File dir;
        ~ScopedTempDirCleanup()
        {
            if (dir.exists())
                dir.deleteRecursively();
        }
    };
} // namespace
#endif

static void testUiSupervisorBackoffFallbackMismatchHotRestartAndGui8M504()
{
    std::cout << "[TEST] M5-04 Supervisor (backoff, 3-in-60s fallback, 4032 mismatch, hot restart, G-UI-8 20 kills)..." << std::endl;
#ifdef _WIN32
    const auto sourceUiExe = findUiExeForSupervisorTest();
    CHECK(sourceUiExe.existsAsFile());
    if (!sourceUiExe.existsAsFile())
        return;

    // Default policy check per ARCH 12.4
    {
        const UiSupervisorConfig def;
        CHECK(def.backoffMs[0] == 1000);
        CHECK(def.backoffMs[1] == 5000);
        CHECK(def.backoffMs[2] == 30000);
        CHECK(def.crashLimitCount == 3);
        CHECK(def.crashWindowMs == 60000);
    }

    const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("dsd_m504_sup_" + juce::String(static_cast<int>(GetCurrentProcessId())));
    tempDir.deleteRecursively();
    CHECK(tempDir.createDirectory());
    ScopedTempDirCleanup cleanup { tempDir };

    const auto stagedUiExe = tempDir.getChildFile("dsd-mixer-ui.exe");
    CHECK(sourceUiExe.copyFileTo(stagedUiExe));

    // Subtest A & B: Fast backoff schedule -> 3 crashes in 60s fallback -> Open UI -> Hot binary replacement restart -> 4032 mismatch
    {
        auto engine = makeTestEngine();
        CommandDispatcher dispatcher(*engine);
        StateObserver observer(*engine, 60);

        const std::string suffix = "-m504a-" + std::to_string(GetCurrentProcessId());
        const std::string pipeName = buildCanonicalLocalPipeNameUtf8(suffix);
        const std::string shmName  = buildCanonicalTelemetryShmNameUtf8(suffix);

        TelemetryShmWriter shmWriter(*engine, shmName, 60);
        CHECK(shmWriter.start());

        LocalLinkServer localServer(*engine, dispatcher, observer, shmWriter, pipeName);
        UiSupervisor supervisor;
        localServer.setProtocolMismatchCallback([&](int ver, const std::string& proto) {
            supervisor.notifyProtocolVersionMismatch(ver, proto);
        });
        CHECK(localServer.start());
        observer.start();

        UiSupervisorConfig cfg;
        cfg.uiExecutable = stagedUiExe;
        cfg.extraArgs = juce::StringArray { "--headless-link", "--pipe=" + juce::String(pipeName) };
        cfg.backoffMs = { 150, 350, 700 };
        cfg.crashLimitCount = 3;
        cfg.crashWindowMs = 60000;
        supervisor.configure(cfg);
        CHECK(supervisor.start(true));

        CHECK(waitUntilLocal([&]() {
            return supervisor.getState() == UiSupervisor::State::Running && localServer.hasActiveUiConnection();
        }, 4000));
        const uint32_t pid1 = supervisor.getCurrentChildPid();
        CHECK(pid1 != 0);

        // Crash #1 -> waits >= backoff[0] (150ms) and restarts
        const auto k1Start = std::chrono::steady_clock::now();
        CHECK(terminateProcessByPid(pid1));
        CHECK(waitUntilLocal([&]() {
            return supervisor.getLaunchCount() >= 2 && localServer.hasActiveUiConnection()
                && supervisor.getCurrentChildPid() != pid1;
        }, 4000));
        const double r1Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - k1Start).count();
        const uint32_t pid2 = supervisor.getCurrentChildPid();
        CHECK(r1Ms >= 110.0);
        CHECK(supervisor.getCrashCount() == 1);

        // Crash #2 -> waits >= backoff[1] (350ms) and restarts
        const auto k2Start = std::chrono::steady_clock::now();
        CHECK(terminateProcessByPid(pid2));
        CHECK(waitUntilLocal([&]() {
            return supervisor.getLaunchCount() >= 3 && localServer.hasActiveUiConnection()
                && supervisor.getCurrentChildPid() != pid2;
        }, 4000));
        const double r2Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - k2Start).count();
        const uint32_t pid3 = supervisor.getCurrentChildPid();
        CHECK(r2Ms >= 300.0);
        CHECK(supervisor.getCrashCount() == 2);

        // Crash #3 within 60s -> enters RemoteOnlyFallback and stops auto-restarting
        CHECK(terminateProcessByPid(pid3));
        CHECK(waitUntilLocal([&]() {
            return supervisor.getState() == UiSupervisor::State::RemoteOnlyFallback;
        }, 4000));
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        CHECK(supervisor.getState() == UiSupervisor::State::RemoteOnlyFallback);
        CHECK(supervisor.getLaunchCount() == 3);
        CHECK(supervisor.getCrashCount() == 3);

        // Open UI resets circuit breaker cleanly
        CHECK(supervisor.requestOpenUi());
        CHECK(waitUntilLocal([&]() {
            return supervisor.getLaunchCount() >= 4 && localServer.hasActiveUiConnection()
                && supervisor.getState() == UiSupervisor::State::Running;
        }, 4000));
        const uint32_t pid4 = supervisor.getCurrentChildPid();
        const uint64_t crashesBeforeHot = supervisor.getCrashCount();

        // Hot binary replacement + Restart UI (does not increment crash counter)
        const auto backupExe = tempDir.getChildFile("dsd-mixer-ui.exe.prev");
        backupExe.deleteFile();
        CHECK(stagedUiExe.moveFileTo(backupExe));
        CHECK(sourceUiExe.copyFileTo(stagedUiExe));
        CHECK(supervisor.requestRestartUi());
        CHECK(waitUntilLocal([&]() {
            return supervisor.getLaunchCount() >= 5 && localServer.hasActiveUiConnection()
                && supervisor.getCurrentChildPid() != pid4
                && supervisor.getState() == UiSupervisor::State::Running;
        }, 4000));
        CHECK(supervisor.getCrashCount() == crashesBeforeHot);

        // 4032 version mismatch -> enters VersionMismatch and stops auto-restarting
        supervisor.stop();
        UiSupervisorConfig badCfg = cfg;
        badCfg.extraArgs = juce::StringArray { "--bad-version=1", "--pipe=" + juce::String(pipeName) };
        supervisor.configure(badCfg);
        CHECK(supervisor.start(true));
        CHECK(waitUntilLocal([&]() {
            return supervisor.getState() == UiSupervisor::State::VersionMismatch;
        }, 4000));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(supervisor.getState() == UiSupervisor::State::VersionMismatch);

        const auto evLog = supervisor.getEventLog();
        bool sawCrash = false, sawRemoteOnly = false, sawRestart = false, sawMismatch = false;
        for (const auto& ev : evLog)
        {
            if (ev.kind == "ui.crash")            sawCrash = true;
            if (ev.kind == "ui.remote_only")      sawRemoteOnly = true;
            if (ev.kind == "ui.restart")          sawRestart = true;
            if (ev.kind == "ui.version_mismatch") sawMismatch = true;
        }
        CHECK(sawCrash && sawRemoteOnly && sawRestart && sawMismatch);
        std::cout << "  [M5-04] Subtests A+B passed (backoff, 3-in-60s fallback, hot restart, 4032)." << std::endl;

        supervisor.stop();
        observer.stop();
        localServer.stop();
        shmWriter.stop();
    }

    // Subtest C: G-UI-8 Automated (kill UI 20 times during 48 kHz render, <2s UI recovery, 0 dropped blocks, WebSocket stays connected and receives all 20 events)
    {
        auto engine = makeTestEngine();
        ControlServer controlServer(*engine, 9198);
        controlServer.setPin("582941");
        CHECK(controlServer.start(9198, "127.0.0.1", false));

        const std::string suffix = "-m504g8-" + std::to_string(GetCurrentProcessId());
        const std::string pipeName = buildCanonicalLocalPipeNameUtf8(suffix);
        const std::string shmName  = buildCanonicalTelemetryShmNameUtf8(suffix);
        CHECK(controlServer.startLocalLink(pipeName, shmName));
        auto* localServer = controlServer.getLocalLinkServer();
        CHECK(localServer != nullptr);

        // Continuous 48 kHz / 128-sample render thread (Pro Audio MMCSS scheduling matching WASAPI)
        TimingMockAudioDevice dev(48000.0, 128);
        engine->audioDeviceAboutToStart(&dev);
        {
            juce::AudioBuffer<float> warmIn(2, 128), warmOut(8, 128);
            warmIn.clear();
            juce::AudioIODeviceCallbackContext ctx{};
            float* outP[8]{};
            for (int i = 0; i < 8; ++i) outP[i] = warmOut.getWritePointer(i);
            engine->audioDeviceIOCallbackWithContext(warmIn.getArrayOfReadPointers(), 2, outP, 8, 128, ctx);
        }
        engine->resetPerformanceMetrics();

        timeBeginPeriod(1);
        std::atomic<bool> audioStop{false};
        std::atomic<uint64_t> renderedBlocks{0};
        std::thread audioThread([&]() {
            DWORD mmcssTaskIdx = 0;
            HANDLE hAvrt = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssTaskIdx);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

            juce::AudioBuffer<float> inB(2, 128), outB(8, 128);
            inB.clear();
            juce::AudioIODeviceCallbackContext ctx{};
            float* outP[8]{};
            for (int i = 0; i < 8; ++i) outP[i] = outB.getWritePointer(i);
            while (!audioStop.load(std::memory_order_relaxed))
            {
                engine->audioDeviceIOCallbackWithContext(inB.getArrayOfReadPointers(), 2, outP, 8, 128, ctx);
                renderedBlocks.fetch_add(1, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            if (hAvrt != nullptr)
                AvRevertMmThreadCharacteristics(hAvrt);
        });

        // Authenticated WebSocket remote client staying online throughout all 20 UI kills
        ix::WebSocket ws;
        ws.disableAutomaticReconnection();
        ws.setUrl("ws://127.0.0.1:9198");
        std::atomic<bool> wsOpen{false};
        std::atomic<int> wsDisconnects{0};
        std::mutex wsMtx;
        std::vector<double> paramEventValues;
        std::vector<int64_t> responseSeqs;

        ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
            if (msg->type == ix::WebSocketMessageType::Open)
            {
                wsOpen.store(true);
            }
            else if (msg->type == ix::WebSocketMessageType::Close)
            {
                wsOpen.store(false);
                wsDisconnects.fetch_add(1);
            }
            else if (msg->type == ix::WebSocketMessageType::Message)
            {
                const auto v = juce::JSON::parse(juce::String(msg->str));
                const auto ty = v["type"].toString();
                if (ty == "event" && v["event"].toString() == "param")
                {
                    if (const auto* changes = v["changes"].getArray())
                    {
                        std::lock_guard<std::mutex> lock(wsMtx);
                        for (const auto& item : *changes)
                        {
                            if (item["id"].toString() == "ch.1.fader")
                                paramEventValues.push_back(static_cast<double>(item["value"]));
                        }
                    }
                    else if (v["id"].toString() == "ch.1.fader")
                    {
                        std::lock_guard<std::mutex> lock(wsMtx);
                        paramEventValues.push_back(static_cast<double>(v["value"]));
                    }
                }
                else if (ty == "response" && v.hasProperty("seq"))
                {
                    std::lock_guard<std::mutex> lock(wsMtx);
                    responseSeqs.push_back(static_cast<int64_t>(v["seq"]));
                }
            }
        });
        ws.start();
        CHECK(waitUntilLocal([&]() { return wsOpen.load(); }, 3000));
        ws.send("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"g-ui-8-remote\",\"type\":\"tablet\"},\"auth\":{\"pin\":\"582941\"}}");
        ws.send("{\"type\":\"subscribe\",\"topics\":[\"param\",\"preset\"]}");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Real production backoff schedule {1000, 5000, 30000} and crashLimit=3
        UiSupervisor supervisor;
        UiSupervisorConfig cfg;
        cfg.uiExecutable = stagedUiExe;
        cfg.extraArgs = juce::StringArray { "--headless-link", "--pipe=" + juce::String(pipeName) };
        supervisor.configure(cfg);
        CHECK(supervisor.start(true));
        CHECK(waitUntilLocal([&]() {
            return supervisor.getState() == UiSupervisor::State::Running && localServer->hasActiveUiConnection();
        }, 4000));

        double maxFirstCrashRecoveryMs = 0.0;
        for (int k = 0; k < 20; ++k)
        {
            std::cout << "  [G-UI-8] kill #" << (k + 1) << "/20 ..." << std::endl;
            const uint32_t victimPid = supervisor.getCurrentChildPid();
            CHECK(victimPid != 0);
            const auto killAt = std::chrono::steady_clock::now();
            CHECK(terminateProcessByPid(victimPid));

            // Send WebSocket command concurrently while UI is dead/restarting
            const int64_t seqId = 700 + k;
            const double targetVal = -18.0 + static_cast<double>(k) * 0.5;
            const std::string cmdJson = "{\"type\":\"command\",\"seq\":" + std::to_string(seqId)
                                      + ",\"method\":\"param.set\",\"params\":{\"id\":\"ch.1.fader\",\"value\":"
                                      + std::to_string(targetVal) + "}}";
            ws.send(cmdJson);
            CHECK(waitUntilLocal([&]() {
                std::lock_guard<std::mutex> lock(wsMtx);
                return std::find(responseSeqs.begin(), responseSeqs.end(), seqId) != responseSeqs.end();
            }, 2000));

            if ((k % 3) == 2)
            {
                // 3rd crash in 60s enters RemoteOnlyFallback -> tray "Open UI" restores UI immediately
                CHECK(waitUntilLocal([&]() {
                    return supervisor.getState() == UiSupervisor::State::RemoteOnlyFallback;
                }, 4000));
                CHECK(supervisor.requestOpenUi());
                CHECK(waitUntilLocal([&]() {
                    return supervisor.getState() == UiSupervisor::State::Running
                        && supervisor.getCurrentChildPid() != victimPid
                        && localServer->hasActiveUiConnection();
                }, 4000));
            }
            else
            {
                // Auto-restart after backoff (crash 1 = 1000ms -> back < 2s per G-UI-8; crash 2 = 5000ms)
                const int waitTimeoutMs = ((k % 3) == 0) ? 2500 : 7500;
                CHECK(waitUntilLocal([&]() {
                    return supervisor.getState() == UiSupervisor::State::Running
                        && supervisor.getCurrentChildPid() != victimPid
                        && localServer->hasActiveUiConnection();
                }, waitTimeoutMs));
                if ((k % 3) == 0)
                {
                    const double recMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - killAt).count();
                    maxFirstCrashRecoveryMs = (std::max)(maxFirstCrashRecoveryMs, recMs);
                    CHECK(recMs < 2000.0);
                }
            }
        }

        // Wait briefly for final StateObserver param event flush to WebSocket
        CHECK(waitUntilLocal([&]() {
            std::lock_guard<std::mutex> lock(wsMtx);
            return paramEventValues.size() >= 20u;
        }, 2000));

        CHECK(wsOpen.load());
        CHECK(wsDisconnects.load() == 0);
        const auto misses = engine->getPerformanceStats().deadlineMissCount.load();
        if (misses != 0)
            std::cout << "  [G-UI-8 WARN] deadlineMissCount=" << misses << " peakMs=" << engine->getPerformanceStats().peakProcessingTimeMs.load() << std::endl;
        CHECK(misses == 0);
        CHECK(renderedBlocks.load() >= 1000);
        {
            std::lock_guard<std::mutex> lock(wsMtx);
            CHECK(paramEventValues.size() >= 20u);
            CHECK(std::fabs(paramEventValues.back() - (-18.0 + 19.0 * 0.5)) < 0.05);
        }

        std::cout << "  [G-UI-8] 20 UI kills passed: blocks=" << renderedBlocks.load()
                  << " dropped=0 wsDisconnects=0 wsParamEvents=" << paramEventValues.size()
                  << " maxFirstCrashRecoveryMs=" << maxFirstCrashRecoveryMs << std::endl;

        ws.stop();
        supervisor.stop();
        audioStop.store(true);
        audioThread.join();
        timeEndPeriod(1);
        engine->audioDeviceStopped();
        controlServer.stop();
    }
#endif
    std::cout << "[PASS] M5-04 Supervisor + G-UI-8 (20 kills) passed." << std::endl;
}

namespace
{
    class TestEditorPlugin final : public juce::AudioPluginInstance
    {
    public:
        TestEditorPlugin()
            : juce::AudioPluginInstance(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
        {
        }
        const juce::String getName() const override { return "Test Editor VST3"; }
        void prepareToPlay(double, int) override {}
        void releaseResources() override {}
        void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override {}
        double getTailLengthSeconds() const override { return 0.0; }
        bool acceptsMidi() const override { return false; }
        bool producesMidi() const override { return false; }
        bool hasEditor() const override { return true; }
        juce::AudioProcessorEditor* createEditor() override
        {
            struct SimpleEd final : public juce::AudioProcessorEditor
            {
                explicit SimpleEd(juce::AudioProcessor& p) : juce::AudioProcessorEditor(p) { setSize(320, 220); }
                void paint(juce::Graphics& g) override { g.fillAll(juce::Colours::black); }
            };
            return new SimpleEd(*this);
        }
        int getNumPrograms() override { return 1; }
        int getCurrentProgram() override { return 0; }
        void setCurrentProgram(int) override {}
        const juce::String getProgramName(int) override { return {}; }
        void changeProgramName(int, const juce::String&) override {}
        void getStateInformation(juce::MemoryBlock&) override {}
        void setStateInformation(const void*, int) override {}
        void fillInPluginDescription(juce::PluginDescription& desc) const override
        {
            desc.name = "Test Editor VST3";
            desc.descriptiveName = "Test Editor VST3";
            desc.pluginFormatName = "VST3";
            desc.category = "Effect";
            desc.fileOrIdentifier = "test_editor_vst3_uid";
        }
    };

    static void pumpWin32AndJuceMessagesMs(int totalMs)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(totalMs);
        while (std::chrono::steady_clock::now() < deadline)
        {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(5);
        }
    }
}

static void testPluginEditorOwnedAndDisconnectCleanupM511()
{
    std::cout << "[TEST] M5-11 Plugin editor window Win32 ownership and disconnect cleanup ..." << std::endl;
#ifdef _WIN32
    auto engine = makeTestEngine();
    auto* ch1 = engine->getChannelManager().getChannel(0);
    CHECK(ch1 != nullptr);
    const auto id = ch1->getPluginRack().addPlugin(std::make_unique<TestEditorPlugin>(), "Test Editor VST3");
    CHECK(id != 0);

    StateObserver observer(*engine, 60);
    CommandDispatcher dispatcher(*engine);
    const std::string suffix = "-m511-" + std::to_string(GetCurrentProcessId());
    const std::string shmName = buildCanonicalTelemetryShmNameUtf8(suffix);
    const std::string pipeName = buildCanonicalLocalPipeNameUtf8(suffix);
    TelemetryShmWriter writer(*engine, shmName, 60);
    CHECK(writer.start());
    LocalLinkServer server(*engine, dispatcher, observer, writer, pipeName);
    CHECK(server.start());
    observer.start();

    // Create a real top-level Win32 owner window simulating the UI process HWND
    HWND ownerHwnd = CreateWindowExW(0, L"STATIC", L"DSD UI Owner Mock",
                                     WS_OVERLAPPEDWINDOW, 40, 40, 400, 300,
                                     nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(ownerHwnd != nullptr);

    HANDLE hUi = openTestNamedPipeClient(pipeName);
    CHECK(hUi != INVALID_HANDLE_VALUE);
    CHECK(writeTestPipeFrame(hUi, "{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"dsd-mixer-ui\",\"type\":\"local_ui\",\"buildId\":\"test\"}}"));
    std::string welcomeRaw, syncRaw;
    CHECK(readTestPipeFrame(hUi, welcomeRaw));
    CHECK(readTestPipeFrame(hUi, syncRaw));

    const uint64_t rawOwner = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(ownerHwnd));
    const std::string openCmd =
        "{\"type\":\"command\",\"seq\":101,\"method\":\"plugin.editor.open\",\"params\":{\"ch\":1,\"slot\":1,\"ownerHwnd\":"
        + std::to_string(rawOwner)
        + ",\"bounds\":{\"x\":120,\"y\":120,\"width\":340,\"height\":240}}}";
    CHECK(writeTestPipeFrame(hUi, openCmd));
    std::string replyRaw;
    juce::var replyVar;
    CHECK(readNextCommandReply(hUi, replyVar, replyRaw));
    CHECK(static_cast<bool>(replyVar["ok"]));

    // Pump Win32/JUCE message loop so callAsync opens the editor window cleanly
    for (int i = 0; i < 60 && !ch1->getPluginRack().hasOpenPluginEditorById(id); ++i)
        pumpWin32AndJuceMessagesMs(20);
    CHECK(ch1->getPluginRack().hasOpenPluginEditorById(id));

    void* nativeEd = ch1->getPluginRack().getOpenPluginEditorNativeHandleById(id);
    CHECK(nativeEd != nullptr);
    HWND edHwnd = static_cast<HWND>(nativeEd);
    CHECK(IsWindow(edHwnd));
    CHECK(GetWindow(edHwnd, GW_OWNER) == ownerHwnd);

    // Disconnect UI pipe cleanly (simulates UI restart/exit) -> engine closes open editors
    CloseHandle(hUi);
    hUi = INVALID_HANDLE_VALUE;
    CHECK(waitUntilLocal([&]() { return !server.hasActiveUiConnection(); }, 1500));
    for (int i = 0; i < 60 && ch1->getPluginRack().hasOpenPluginEditorById(id); ++i)
        pumpWin32AndJuceMessagesMs(20);
    CHECK(!ch1->getPluginRack().hasOpenPluginEditorById(id));

    DestroyWindow(ownerHwnd);
    observer.stop();
    server.stop();
    writer.stop();
#endif
    std::cout << "[PASS] M5-11 Plugin editor window Win32 ownership and disconnect cleanup passed." << std::endl;
}

void testLoudnessControlLraAndGateStateM601()
{
    std::cout << "[TEST] M6-01 loudness.control (EBU Mode pause/start/reset/scale/relative, ch.N, mtx.N, loudness event)..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher dispatcher(*engine);

    juce::int64 nextSeq = 1;
    auto runCmd = [&](const char* method, const char* paramsJson)
    {
        DSDCPCommand cmd;
        cmd.seq = nextSeq++;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        return dispatcher.execute(cmd, 1, static_cast<uint64_t>(*cmd.seq), false);
    };

    // 1. EBU Mode pause / scale / relative / start on master
    auto rPause = runCmd("loudness.control", "{\"bus\":\"master\",\"action\":\"pause\",\"scale\":\"plus18\",\"relative\":true}");
    CHECK(rPause.success);
    CHECK(rPause.data["gateState"].toString() == "paused");
    CHECK(static_cast<bool>(rPause.data["paused"]));
    CHECK(rPause.data["scale"].toString() == "plus18");
    CHECK(static_cast<bool>(rPause.data["relative"]));
    CHECK(engine->getBusBank().getMaster(0)->getLoudnessMeter().getGateState() == LoudnessGateState::Paused);

    auto rStart = runCmd("loudness.control", "{\"bus\":\"master\",\"action\":\"start\",\"scale\":\"plus9\",\"relative\":false}");
    CHECK(rStart.success);
    CHECK(rStart.data["gateState"].toString() == "running");
    CHECK(!static_cast<bool>(rStart.data["paused"]));
    CHECK(rStart.data["scale"].toString() == "plus9");
    CHECK(!static_cast<bool>(rStart.data["relative"]));

    // 2. Per-channel enable on demand + target + reset on matrix
    CHECK(engine->getChannelManager().getChannel(0)->isLoudnessEnabled());
    CHECK(!engine->getChannelManager().getChannel(1)->isLoudnessEnabled());

    auto rCh2 = runCmd("loudness.control", "{\"bus\":\"ch.2\",\"action\":\"start\"}");
    CHECK(rCh2.success);
    CHECK(static_cast<bool>(rCh2.data["enabled"]));
    CHECK(engine->getChannelManager().getChannel(1)->isLoudnessEnabled());

    auto rCh1Target = runCmd("loudness.target", "{\"bus\":\"ch.1\",\"target\":-14.0}");
    CHECK(rCh1Target.success);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getLoudnessTargetLufs() - (-14.0f)) < 0.01f);

    auto rMtxReset = runCmd("loudness.control", "{\"bus\":\"mtx.1\",\"action\":\"reset\"}");
    CHECK(rMtxReset.success);

    // Validation errors
    CHECK(!runCmd("loudness.control", "{}").success);
    CHECK(!runCmd("loudness.control", "{\"bus\":\"master\"}").success);
    CHECK(!runCmd("loudness.control", "{\"bus\":\"master\",\"action\":\"bogus\"}").success);
    CHECK(!runCmd("loudness.control", "{\"bus\":\"master\",\"scale\":\"plus99\"}").success);
    CHECK(!runCmd("loudness.control", "{\"bus\":\"master\",\"enabled\":true}").success);
    CHECK(!runCmd("loudness.control", "{\"bus\":\"ch.99\",\"action\":\"start\"}").success);

    // 3. StateObserver "loudness" event includes lraLu, gateState, mtx.1, ch.1, ch.2 (excludes disabled ch.3)
    const int port = 9211;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9211");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> open{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            open = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();
    for (int i = 0; i < 200 && !open; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(open);

    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"M601\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    for (int i = 0; i < 200; ++i)
    {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2) { msgs.clear(); ready = true; }
        }
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    ws.sendText("{\"type\":\"subscribe\",\"topics\":[\"loudness\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    server.getStateObserver().pollV2Events(true);

    bool verifiedEvent = false;
    for (int i = 0; i < 200 && !verifiedEvent; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : msgs)
            {
                auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "event" && p["event"].toString() == "loudness")
                {
                    const auto buses = p["buses"];
                    CHECK(buses.hasProperty("master"));
                    CHECK(buses.hasProperty("out.1"));
                    CHECK(buses.hasProperty("mtx.1"));
                    CHECK(buses.hasProperty("ch.1"));
                    CHECK(buses.hasProperty("ch.2"));
                    CHECK(!buses.hasProperty("ch.3"));
                    const auto mst = buses["master"];
                    CHECK(mst.hasProperty("lraLu"));
                    CHECK(mst["gateState"].toString() == "running");
                    CHECK(mst["scale"].toString() == "plus9");
                    verifiedEvent = true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(verifiedEvent);

    ws.stop();
    server.stop();
    std::cout << "[PASS] M6-01 loudness.control, EBU Mode telemetry, and channel/matrix loudness passed." << std::endl;
}

void testMeterModeSetAndParamRegistryM602()
{
    std::cout << "[TEST] M6-02 meter.mode.set global + per-bus override + VU reference..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher dispatcher(*engine);
    juce::int64 nextSeq = 1;
    auto runCmd = [&](const char* method, const char* paramsJson)
    {
        DSDCPCommand cmd;
        cmd.seq = nextSeq++;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        return dispatcher.execute(cmd, 1, static_cast<uint64_t>(*cmd.seq), false);
    };

    auto rGlob = runCmd("meter.mode.set", "{\"mode\":\"ppm_ebu\",\"vuRefDbfs\":-14.0}");
    CHECK(rGlob.success);
    CHECK(rGlob.data["target"].toString() == "global");
    CHECK(rGlob.data["effectiveMode"].toString() == "ppm_ebu");
    CHECK(std::abs(static_cast<double>(rGlob.data["vuRefDbfs"]) - (-14.0)) < 0.01);
    CHECK(engine->getGlobalMeterMode() == MeterMode::PpmEbu);
    CHECK(engine->getOutputManager().getOutput(0)->getEffectiveMeterMode() == MeterMode::PpmEbu);
    CHECK(engine->getChannelManager().getChannel(0)->getEffectiveMeterMode() == MeterMode::PpmEbu);

    auto rOut1 = runCmd("meter.mode.set", "{\"target\":\"out.1\",\"mode\":\"ppm_bbc\"}");
    CHECK(rOut1.success && rOut1.data["effectiveMode"].toString() == "ppm_bbc");
    CHECK(engine->getOutputManager().getOutput(0)->getEffectiveMeterMode() == MeterMode::PpmBbc);
    CHECK(engine->getOutputManager().getOutput(1)->getEffectiveMeterMode() == MeterMode::PpmEbu);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"ch.2\",\"mode\":\"k_14\"}").success);
    CHECK(engine->getChannelManager().getChannel(1)->getEffectiveMeterMode() == MeterMode::KMeter14);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"master\",\"mode\":\"true_peak\"}").success);
    CHECK(engine->getBusBank().getMaster(0)->getEffectiveMeterMode() == MeterMode::TruePeak);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"grp.1\",\"mode\":\"ppm_nordic\"}").success);
    CHECK(engine->getBusBank().getGroup(0)->getEffectiveMeterMode() == MeterMode::PpmNordic);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"aux.1\",\"mode\":\"k_20\"}").success);
    CHECK(engine->getBusBank().getAux(0)->getEffectiveMeterMode() == MeterMode::KMeter20);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"mtx.1\",\"mode\":\"k_12\"}").success);
    CHECK(engine->getBusBank().getMatrix(0)->getEffectiveMeterMode() == MeterMode::KMeter12);

    CHECK(runCmd("meter.mode.set", "{\"target\":\"mon\",\"mode\":\"vu\"}").success);
    CHECK(engine->getBusBank().getMonitor(0)->getEffectiveMeterMode() == MeterMode::Vu);

    // Changing global moves non-overridden targets to true_peak, while out.1 stays ppm_bbc until inherit
    CHECK(runCmd("meter.mode.set", "{\"target\":\"global\",\"mode\":\"true_peak\"}").success);
    CHECK(engine->getOutputManager().getOutput(0)->getEffectiveMeterMode() == MeterMode::PpmBbc);
    CHECK(engine->getOutputManager().getOutput(1)->getEffectiveMeterMode() == MeterMode::TruePeak);

    auto rInh = runCmd("meter.mode.set", "{\"target\":\"out.1\",\"mode\":\"inherit\"}");
    CHECK(rInh.success && rInh.data["mode"].toString() == "inherit");
    CHECK(rInh.data["effectiveMode"].toString() == "true_peak");
    CHECK(engine->getOutputManager().getOutput(0)->getEffectiveMeterMode() == MeterMode::TruePeak);

    // ParamStore numeric sync round-trip
    CHECK(runCmd("param.set", "{\"id\":\"sys.meter.mode\",\"value\":5}").success);
    CHECK(engine->getGlobalMeterMode() == MeterMode::Vu);

    // Validation errors
    CHECK(!runCmd("meter.mode.set", "{}").success);
    CHECK(!runCmd("meter.mode.set", "{\"target\":\"global\",\"mode\":\"inherit\"}").success);
    CHECK(!runCmd("meter.mode.set", "{\"target\":\"global\",\"mode\":\"invalid_mode\"}").success);
    CHECK(!runCmd("meter.mode.set", "{\"target\":\"unknown.99\",\"mode\":\"vu\"}").success);

    std::cout << "[PASS] M6-02 meter.mode.set and ParamStore inheritance passed." << std::endl;
}

void testMixMinusCommandAndParamsM603()
{
    std::cout << "[TEST] M6-03 mixminus.set command and ParamStore integration..." << std::endl;

    auto engine = makeTestEngine();
    CommandDispatcher dispatcher(*engine);
    juce::int64 nextSeq = 1;
    auto runCmd = [&](const char* method, const char* paramsJson)
    {
        DSDCPCommand cmd;
        cmd.seq = nextSeq++;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        return dispatcher.execute(cmd, 1, static_cast<uint64_t>(*cmd.seq), false);
    };

    auto r1 = runCmd("mixminus.set",
                     "{\"ch\":2,\"guest\":true,\"excludeMusic\":true,\"sourceBus\":\"master\",\"output\":\"out.4\",\"level\":-3.0,\"mute\":false,\"talkback\":true}");
    CHECK(r1.success);
    const auto* ch2 = engine->getChannelManager().getChannel(1);
    CHECK(ch2 != nullptr);
    CHECK(ch2->isGuest());
    CHECK(ch2->getMixMinusExcludeMusic());
    CHECK(ch2->getMixMinusSourceKind() == 0);
    CHECK(ch2->getMixMinusOutputIndex() == 3);
    CHECK(std::abs(ch2->getMixMinusLevelDb() - (-3.0f)) < 0.01f);
    CHECK(!ch2->getMixMinusMute());
    CHECK(ch2->getMixMinusTalkbackEnabled());

    CHECK(runCmd("mixminus.set", "{\"ch\":\"ch.3\",\"music\":true}").success);
    CHECK(engine->getChannelManager().getChannel(2)->isMusic());

    CHECK(runCmd("mixminus.set", "{\"ch\":2,\"sourceBus\":\"aux.2\",\"output\":\"none\",\"talkback\":false}").success);
    CHECK(ch2->getMixMinusSourceKind() == 1);
    CHECK(ch2->getMixMinusSourceIndex() == 1);
    CHECK(ch2->getMixMinusOutputIndex() == -1);
    CHECK(!ch2->getMixMinusTalkbackEnabled());

    // Output name resolution ("Monitor", etc.)
    const auto out2Name = engine->getOutputManager().getOutput(1)->getName();
    const juce::String nameCmd = juce::String("{\"ch\":2,\"output\":\"") + juce::String(out2Name) + "\"}";
    CHECK(runCmd("mixminus.set", nameCmd.toRawUTF8()).success);
    CHECK(ch2->getMixMinusOutputIndex() == 1);

    // Validation errors
    CHECK(!runCmd("mixminus.set", "{\"guest\":true}").success);
    CHECK(!runCmd("mixminus.set", "{\"ch\":2}").success);
    CHECK(!runCmd("mixminus.set", "{\"ch\":99,\"guest\":true}").success);
    CHECK(!runCmd("mixminus.set", "{\"ch\":2,\"sourceBus\":\"bogus\"}").success);
    CHECK(!runCmd("mixminus.set", "{\"ch\":2,\"output\":\"nonexistent_device\"}").success);

    std::cout << "[PASS] M6-03 mixminus.set and ParamStore integration passed." << std::endl;
}

void testMonitorTalkbackOscillatorAflM604()
{
    std::cout << "[TEST] M6-04 monitor.set, talkback.set, oscillator.set, channel.afl, and OSC /dsd/talkback..." << std::endl;

    auto engine = makeTestEngine();
    engine->initializeV2Defaults();
    CommandDispatcher dispatcher(*engine);

    juce::int64 nextSeq = 1;
    auto runCmd = [&](const char* method, const char* paramsJson, ClientRole role = ClientRole::Control) -> DSDCPResponse
    {
        DSDCPCommand cmd;
        cmd.id = juce::String("c") + juce::String(nextSeq);
        cmd.seq = nextSeq++;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        std::string denyReason;
        if (!ClientManager::isCommandAllowedForRole(role, cmd, denyReason))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::PermissionDenied, juce::String(denyReason));
        return dispatcher.execute(cmd, 1, static_cast<uint64_t>(*cmd.seq), false);
    };

    auto& bank = engine->getBusBank();
    auto* mon = bank.getMonitor(0);
    CHECK(mon != nullptr);

    // 1. monitor.set controls & validation (plus Operator role permission)
    CHECK(runCmd("monitor.set",
                 "{\"source\":\"mtx.2\",\"levelDb\":-6.0,\"dim\":true,\"dimDb\":-18.0,\"mono\":true,\"phaseCheck\":true,\"pflLevelDb\":-3.0,\"pflDim\":true,\"limiterEnabled\":true,\"limiterCeilingDb\":-4.0,\"sipAllowed\":true}",
                 ClientRole::Operator).success);
    CHECK(mon->getSourceKind() == MonitorBusNode::SourceKind::Matrix);
    CHECK(mon->getSourceIndex() == 1);
    CHECK(std::abs(mon->getLevelDb() - (-6.0f)) < 0.01f);
    CHECK(mon->getDimEnabled());
    CHECK(std::abs(mon->getDimDb() - (-18.0f)) < 0.01f);
    CHECK(mon->getMono());
    CHECK(mon->getPhaseCheck());
    CHECK(std::abs(mon->getPflLevelDb() - (-3.0f)) < 0.01f);
    CHECK(mon->getPflDimEnabled());
    CHECK(mon->getLimiter().isEnabled());
    CHECK(std::abs(mon->getLimiter().getCeilingDb() - (-4.0f)) < 0.01f);
    CHECK(engine->isSipAllowed());

    CHECK(runCmd("monitor.set", "{\"source\":\"aux.3\"}").success);
    CHECK(mon->getSourceKind() == MonitorBusNode::SourceKind::Aux);
    CHECK(mon->getSourceIndex() == 2);
    CHECK(runCmd("monitor.set", "{\"source\":\"ext.2\"}").success);
    CHECK(mon->getSourceKind() == MonitorBusNode::SourceKind::External);
    CHECK(mon->getExternalInputPair() == 1);
    CHECK(runCmd("monitor.set", "{\"source\":\"master\",\"dim\":false,\"mono\":false,\"phaseCheck\":false}").success);
    CHECK(mon->getSourceKind() == MonitorBusNode::SourceKind::Master);
    CHECK(!mon->getDimEnabled());
    CHECK(!runCmd("monitor.set", "{}").success);
    CHECK(!runCmd("monitor.set", "{\"source\":\"bogus\"}").success);

    // 2. talkback.set controls & validation + OSC /dsd/talkback
    CHECK(runCmd("talkback.set",
                 "{\"on\":true,\"latch\":true,\"micCh\":2,\"levelDb\":-2.5,\"destination\":\"guest.4\"}",
                 ClientRole::Operator).success);
    CHECK(bank.isTalkbackEnabled());
    CHECK(!bank.isTalkbackMomentary());
    CHECK(bank.getTalkbackMicChannel() == 1);
    CHECK(std::abs(bank.getTalkbackLevelDb() - (-2.5f)) < 0.01f);
    CHECK(bank.getTalkbackToGuests());
    CHECK(bank.getTalkbackTargetGuestChannel() == 3);

    CHECK(runCmd("talkback.set", "{\"destination\":\"aux.2\",\"latch\":false}").success);
    CHECK(!bank.getTalkbackToGuests());
    CHECK(bank.getTalkbackToAuxMask() == (1u << 1));
    CHECK(bank.isTalkbackMomentary());

    CHECK(runCmd("talkback.set", "{\"destination\":\"all\"}").success);
    CHECK(bank.getTalkbackToGuests());
    CHECK(bank.getTalkbackToAuxMask() == 255u);
    CHECK(bank.getTalkbackToRecord());

    CHECK(runCmd("talkback.set", "{\"on\":false,\"destination\":\"none\"}").success);
    CHECK(!bank.isTalkbackEnabled());
    CHECK(!bank.getTalkbackToGuests());
    CHECK(bank.getTalkbackToAuxMask() == 0u);
    CHECK(!bank.getTalkbackToRecord());
    CHECK(!runCmd("talkback.set", "{}").success);
    CHECK(!runCmd("talkback.set", "{\"destination\":\"mars\"}").success);

    OscServer osc(*engine);
    OscMessage oscTbOn;
    oscTbOn.address = "/dsd/talkback";
    oscTbOn.args.push_back(OscArg::makeBool(true));
    CHECK(osc.dispatchMessage(oscTbOn));
    CHECK(bank.isTalkbackEnabled());
    OscMessage oscTbOff;
    oscTbOff.address = "/dsd/talkback";
    oscTbOff.args.push_back(OscArg::makeBool(false));
    CHECK(osc.dispatchMessage(oscTbOff));
    CHECK(!bank.isTalkbackEnabled());

    // 3. oscillator.set controls & 10s slate
    CHECK(runCmd("oscillator.set", "{\"mode\":\"sine\",\"freqHz\":1000.0,\"levelDb\":-18.0,\"dest\":\"monitor\"}").success);
    CHECK(bank.getOscillatorMode() == static_cast<int>(MixerBusBank::OscillatorMode::Sine));
    CHECK(std::abs(bank.getOscillatorFreqHz() - 1000.0f) < 0.01f);
    CHECK(std::abs(bank.getOscillatorLevelDb() - (-18.0f)) < 0.01f);
    CHECK(bank.getOscillatorDest() == 0);

    CHECK(runCmd("oscillator.set", "{\"slate\":true}").success);
    CHECK(bank.getOscillatorMode() == static_cast<int>(MixerBusBank::OscillatorMode::Slate));
    CHECK(bank.isSlateActive());
    CHECK(bank.getSlateRemainingSamples() > 400000);

    CHECK(runCmd("oscillator.set", "{\"mode\":\"off\"}").success);
    CHECK(!bank.isSlateActive());
    CHECK(!runCmd("oscillator.set", "{}").success);
    CHECK(!runCmd("oscillator.set", "{\"mode\":\"triangle\"}").success);

    // 4. channel.afl
    CHECK(runCmd("channel.afl", "{\"channel\":0,\"value\":true}", ClientRole::Operator).success);
    CHECK(engine->getChannelManager().getChannel(0)->getAfl());
    CHECK(runCmd("channel.afl", "{\"channel\":0,\"value\":false}", ClientRole::Operator).success);
    CHECK(!engine->getChannelManager().getChannel(0)->getAfl());

    std::cout << "[PASS] M6-04 monitor, talkback, oscillator, AFL, and OSC /dsd/talkback passed." << std::endl;
}

void testBroadcastDelayAndDumpM605()
{
    std::cout << "[TEST] M6-05 delay.set, delay.dump, ParamStore mtx.<N>.delay.*, Operator ACL, and system telemetry..." << std::endl;

    auto engine = makeTestEngine();
    engine->initializeV2Defaults();
    CommandDispatcher dispatcher(*engine);

    juce::int64 nextSeq = 1;
    auto runCmd = [&](const char* method, const char* paramsJson, ClientRole role = ClientRole::Control) -> DSDCPResponse
    {
        DSDCPCommand cmd;
        cmd.id = juce::String("d") + juce::String(nextSeq);
        cmd.seq = nextSeq++;
        cmd.protocolVersion = DSDCP_VERSION_V2;
        cmd.method = commandMethodFromString(method);
        cmd.params = juce::JSON::parse(paramsJson);
        std::string denyReason;
        if (!ClientManager::isCommandAllowedForRole(role, cmd, denyReason))
            return DSDCPResponse::forCommandFail(cmd, ErrorCode::PermissionDenied, juce::String(denyReason));
        return dispatcher.execute(cmd, 1, static_cast<uint64_t>(*cmd.seq), false);
    };

    // 1. delay.set configures targetSec (0..30) and dumpSeconds (0.5..30) on Matrix (alias "stream" -> mtx.1)
    auto rSet = runCmd("delay.set", "{\"bus\":\"stream\",\"seconds\":12.0,\"dumpSeconds\":5.5}");
    CHECK(rSet.success);
    CHECK(rSet.data["bus"].toString() == "mtx.1");
    CHECK(std::abs(static_cast<double>(rSet.data["targetSec"]) - 12.0) < 0.01);
    CHECK(std::abs(static_cast<double>(rSet.data["dumpSec"]) - 5.5) < 0.01);

    auto* mtx1 = engine->getBusBank().getMatrix(0);
    auto* mtx2 = engine->getBusBank().getMatrix(1);
    CHECK(mtx1 != nullptr && mtx2 != nullptr);
    CHECK(std::abs(mtx1->getBroadcastDelay().getTargetSeconds() - 12.0f) < 0.01f);
    CHECK(std::abs(mtx1->getBroadcastDelay().getDefaultDumpSeconds() - 5.5f) < 0.01f);

    // Secondary matrix addressing & validation errors
    CHECK(runCmd("delay.set", "{\"bus\":\"mtx.2\",\"seconds\":24.0}").success);
    CHECK(std::abs(mtx2->getBroadcastDelay().getTargetSeconds() - 24.0f) < 0.01f);
    CHECK(!runCmd("delay.set", "{\"bus\":\"stream\",\"seconds\":31.0}").success);
    CHECK(!runCmd("delay.set", "{\"bus\":\"master\",\"seconds\":5.0}").success);
    CHECK(!runCmd("delay.set", "{\"bus\":\"stream\"}").success);

    // Role enforcement: Operator allowed to trigger delay.dump, NOT alter delay.set setup
    CHECK(!runCmd("delay.set", "{\"bus\":\"stream\",\"seconds\":4.0}", ClientRole::Operator).success);
    auto rDumpOp = runCmd("delay.dump", "{\"bus\":\"stream\"}", ClientRole::Operator);
    CHECK(rDumpOp.success);
    CHECK(rDumpOp.data["bus"].toString() == "mtx.1");

    // 2. system.info & StateObserver "system" event expose broadcastDelay status per Matrix
    auto rSys = runCmd("system.info", "{}");
    CHECK(rSys.success);
    CHECK(rSys.data["broadcastDelay"].isArray());
    const auto* dArr = rSys.data["broadcastDelay"].getArray();
    CHECK(dArr != nullptr && dArr->size() == 8);
    CHECK((*dArr)[0]["bus"].toString() == "mtx.1");
    CHECK(std::abs(static_cast<double>((*dArr)[0]["targetSec"]) - 12.0) < 0.01);

    StateObserver observer(*engine, 60);
    observer.setSystemTelemetryEnabled(true);
    const auto events = observer.pollV2Events(true);
    bool seenDelayTelemetry = false;
    for (const auto& s : events)
    {
        auto parsed = juce::JSON::parse(s);
        if (parsed["event"].toString() == "system" && parsed["broadcastDelay"].isArray())
            seenDelayTelemetry = true;
    }
    CHECK(seenDelayTelemetry);

    std::cout << "[PASS] M6-05 delay.set, delay.dump, ParamStore, Operator ACL, and telemetry passed." << std::endl;
}

void testAlarmsRemoteTopicIntrusionAndSystemInfoM606()
{
    std::cout << "[TEST] M6-06 Alarms (remote_intrusion lockout, alarm topic broadcast, sys.alarm.* config, system.info)..." << std::endl;

    auto engine = makeTestEngine();
    engine->initializeV2Defaults();

    // 1. Configurable ParamStore thresholds sync cleanly to AlarmMonitor
    auto& store = engine->getParamStore();
    CHECK(store.setFloatById("sys.alarm.dead_air_db", -45.0f, dsd::ParamWriteSource::Network, 1));
    CHECK(store.setFloatById("sys.alarm.dead_air_sec", 6.0f, dsd::ParamWriteSource::Network, 2));
    CHECK(store.setFloatById("sys.alarm.loudness_over_lu", 4.5f, dsd::ParamWriteSource::Network, 3));
    CHECK(store.setFloatById("sys.alarm.loudness_over_sec", 8.0f, dsd::ParamWriteSource::Network, 4));
    CHECK(store.setFloatById("sys.alarm.overload_dbtp", -2.0f, dsd::ParamWriteSource::Network, 5));
    CHECK(store.setIntById("sys.alarm.xrun_count", 5, dsd::ParamWriteSource::Network, 6));
    CHECK(store.setFloatById("sys.alarm.xrun_window_sec", 12.0f, dsd::ParamWriteSource::Network, 7));
    CHECK(store.setBoolById("sys.alarm.beep_enabled", true, dsd::ParamWriteSource::Network, 8));

    const auto& am = engine->getAlarmMonitor();
    CHECK(std::abs(am.getDeadAirThresholdDb() - (-45.0f)) < 0.01f);
    CHECK(std::abs(am.getDeadAirDurationSec() - 6.0f) < 0.01f);
    CHECK(std::abs(am.getLoudnessOverLu() - 4.5f) < 0.01f);
    CHECK(std::abs(am.getLoudnessDurationSec() - 8.0f) < 0.01f);
    CHECK(std::abs(am.getOverloadMaxDbTp() - (-2.0f)) < 0.01f);
    CHECK(am.getXrunBurstThreshold() == 5);
    CHECK(std::abs(am.getXrunWindowSec() - 12.0f) < 0.01f);
    CHECK(am.isMonitorBeepEnabled());

    // 2. Real WS intrusion lockout drives AlarmKind::RemoteIntrusion & pushes "alarm" topic event
    const int port = 9199;
    ControlServer server(*engine, port);
    CHECK(server.setPin("739154"));
    CHECK(server.start(port, "127.0.0.1", false));

    ix::WebSocket wsGood;
    wsGood.setUrl("ws://127.0.0.1:9199");
    std::mutex mtx;
    std::vector<std::string> goodMsgs;
    std::atomic<bool> goodOpen{false};
    wsGood.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            goodOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            goodMsgs.push_back(m->str);
        }
    });
    wsGood.start();
    for (int i = 0; i < 200 && !goodOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(goodOpen);

    wsGood.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"Watcher\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"739154\"}}");
    for (int i = 0; i < 200; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (goodMsgs.size() >= 2) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    wsGood.sendText("{\"type\":\"subscribe\",\"topics\":[\"alarm\",\"system\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    // Intruder client submits bad PINs until IP lockout triggers
    ix::WebSocket wsBad;
    wsBad.setUrl("ws://127.0.0.1:9199");
    std::atomic<bool> badOpen{false};
    std::atomic<bool> gotLockedOut{false};
    wsBad.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            badOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            const auto p = juce::JSON::parse(juce::String(m->str));
            if (static_cast<int>(p["error"]["code"]) == static_cast<int>(ErrorCode::LockedOut))
                gotLockedOut = true;
        }
    });
    wsBad.start();
    for (int i = 0; i < 200 && !badOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(badOpen);

    for (int attempt = 0; attempt < 8 && !gotLockedOut; ++attempt)
    {
        wsBad.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"Bad\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"000000\"}}");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(engine->getAlarmMonitor().isAlarmActive(AlarmKind::RemoteIntrusion));

    server.getStateObserver().pollV2Events(true);
    bool seenAlarmEvent = false;
    bool seenSystemAlarm = false;
    for (int i = 0; i < 100 && (!seenAlarmEvent || !seenSystemAlarm); ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : goodMsgs)
            {
                const auto p = juce::JSON::parse(juce::String(s));
                if (p["type"].toString() == "event")
                {
                    const auto ev = p["event"].toString();
                    if (ev == "alarm" && p["active"] && p["activeAlarms"].isArray())
                    {
                        for (const auto& a : *p["activeAlarms"].getArray())
                            if (a.toString() == "remote_intrusion")
                                seenAlarmEvent = true;
                    }
                    else if (ev == "system" && p["activeAlarms"].isArray())
                    {
                        for (const auto& a : *p["activeAlarms"].getArray())
                            if (a.toString() == "remote_intrusion")
                                seenSystemAlarm = true;
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(seenAlarmEvent);
    CHECK(seenSystemAlarm);

    // 3. system.info reports activeAlarms and alarmLog
    CommandDispatcher disp(*engine);
    DSDCPCommand sysCmd;
    sysCmd.id = "sys-alarm";
    sysCmd.seq = 1;
    sysCmd.protocolVersion = DSDCP_VERSION_V2;
    sysCmd.method = CommandMethod::SystemInfo;
    sysCmd.params = juce::JSON::parse("{}");
    const auto rSys = disp.execute(sysCmd, 1, 1, false);
    CHECK(rSys.success);
    CHECK(rSys.data["activeAlarms"].isArray());
    CHECK(rSys.data["alarmLog"].isArray() && rSys.data["alarmLog"].getArray()->size() >= 1);

    wsBad.stop();
    wsGood.stop();
    server.stop();

    std::cout << "[PASS] M6-06 remote_intrusion, alarm topic, sys.alarm.* config, and system.info passed." << std::endl;
}

void testRecordingDscpV2ReplayAndEventsM607()
{
    std::cout << "[TEST] M6-07 DSDCP v2 rec.start/rec.marker/rec.stop, replay buffer, and rec event topic..." << std::endl;

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("dsd_m607_ctrl_test");
    tmpDir.deleteRecursively();
    tmpDir.createDirectory();

    auto engine = makeTestEngine();
    auto s1 = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    s1->setEnabled(true);
    engine->getChannelManager().getChannel(0)->setInputSource(std::move(s1));
    engine->getChannelManager().getChannel(0)->setMute(false);
    engine->getChannelManager().getChannel(0)->setDisableOutput(false);

    const int port = 9207;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port, "127.0.0.1", false));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9207");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> wsOpen{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            wsOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();
    for (int i = 0; i < 200 && !wsOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(wsOpen);

    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"rec-ctrl\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    for (int i = 0; i < 200; ++i)
    {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2) { msgs.clear(); ready = true; }
        }
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ws.sendText("{\"type\":\"subscribe\",\"topics\":[\"rec\",\"system\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    auto sendV2 = [&](int seq, const std::string& method, const std::string& paramsJson)
    {
        const std::string id = "r-" + std::to_string(seq);
        const std::string payload = "{\"type\":\"command\",\"id\":\"" + id + "\",\"seq\":" + std::to_string(seq)
            + ",\"method\":\"" + method + "\",\"params\":" + paramsJson + "}";
        ws.sendText(payload);
        for (int i = 0; i < 100; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    const auto v = juce::JSON::parse(juce::String(s));
                    if (v["type"].toString() == "response" && v["id"].toString() == juce::String(id))
                        return v;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return juce::var();
    };

    const juce::File liveWav = tmpDir.getChildFile("ctrl_live.wav");
    const std::string pStart = "{\"format\":\"float32\",\"tracks\":[\"ch.1.post_gain\",\"master\"],\"replayEnabled\":true,\"replaySeconds\":30,\"path\":\""
        + liveWav.getFullPathName().replace("\\", "\\\\").toStdString() + "\"}";
    const auto rStart = sendV2(1, "rec.start", pStart);
    CHECK(rStart.hasProperty("ok") && static_cast<bool>(rStart["ok"]));
    CHECK(static_cast<bool>(rStart["result"]["recording"]) && static_cast<int>(rStart["result"]["channelCount"]) == 4);

    // Pump audio blocks so both live writer & RAM replay accumulate audio frames
    juce::AudioBuffer<float> hwOut(8, 128);
    float* ptrs[8]{};
    for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
    juce::AudioIODeviceCallbackContext ctx{};
    for (int b = 0; b < 32; ++b)
    {
        hwOut.clear();
        engine->audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, 128, ctx);
    }

    const auto rMarker = sendV2(2, "rec.marker", "{\"label\":\"Boss Intro\",\"source\":\"obs\"}");
    CHECK(rMarker.hasProperty("ok") && static_cast<bool>(rMarker["ok"]));
    CHECK(static_cast<int>(rMarker["result"]["markerCount"]) == 1);

    const auto rStop = sendV2(3, "rec.stop", "{}");
    CHECK(rStop.hasProperty("ok") && static_cast<bool>(rStop["ok"]));
    CHECK(!rStop["result"]["recording"] && static_cast<int64_t>(rStop["result"]["framesWritten"]) == 32 * 128);

    const juce::File replayWav = tmpDir.getChildFile("ctrl_replay.wav");
    const std::string pRep = "{\"saveReplay\":true,\"format\":\"pcm24\",\"path\":\""
        + replayWav.getFullPathName().replace("\\", "\\\\").toStdString() + "\"}";
    const auto rRep = sendV2(4, "rec.start", pRep);
    CHECK(rRep.hasProperty("ok") && static_cast<bool>(rRep["ok"]));
    CHECK(replayWav.existsAsFile() && replayWav.getSize() > 1000);

    const auto rSys = sendV2(5, "system.info", "{}");
    CHECK(rSys.hasProperty("ok") && static_cast<bool>(rSys["ok"]));
    CHECK(rSys["result"].hasProperty("recording") && static_cast<int64_t>(rSys["result"]["recording"]["replayBufferedFrames"]) >= 32 * 128);

    bool seenRecEvent = false;
    for (int i = 0; i < 60 && !seenRecEvent; ++i)
    {
        {
            std::lock_guard<std::mutex> lock(mtx);
            for (const auto& s : msgs)
            {
                const auto v = juce::JSON::parse(juce::String(s));
                if (v["type"].toString() == "event" && v["event"].toString() == "rec")
                    seenRecEvent = true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(seenRecEvent);

    ws.stop();
    server.stop();
    tmpDir.deleteRecursively();

    std::cout << "[PASS] M6-07 DSDCP v2 rec.start/marker/stop, replay buffer, system.info, and rec event passed." << std::endl;
}

void testUndoAbSurfaceLockAndLiveTrayM608()
{
    std::cout << "[TEST] M6-08 history.undo/redo (incl. preset.recall), channel.ab, plugin.ab, surface.lock 4230 allowlist, and OSC lock..." << std::endl;

    auto engine = makeTestEngine();
    engine->initializeV2Defaults();
    auto eq = dsd::BuiltInPlugins::create(dsd::BuiltInPlugins::kEqId);
    CHECK(eq != nullptr);
    auto* eqRaw = dynamic_cast<dsd::BuiltInProcessorBase*>(eq.get());
    CHECK(eqRaw != nullptr);
    CHECK(engine->getChannelManager().getChannel(0)->getPluginRack().addPlugin(std::move(eq), "DSD EQ") > 0);
    eqRaw->setParameterValue("output", 4.0f);

    const int port = 9208;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port, "127.0.0.1", false));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9208");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> wsOpen{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            wsOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();
    for (int i = 0; i < 200 && !wsOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(wsOpen);
    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"m608-ctl\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    for (int i = 0; i < 200; ++i)
    {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2) { msgs.clear(); ready = true; }
        }
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ws.sendText("{\"type\":\"subscribe\",\"topics\":[\"system\",\"param\"]}");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    auto sendV2 = [&](int seq, const std::string& method, const std::string& paramsJson)
    {
        const std::string id = "u-" + std::to_string(seq);
        const std::string payload = "{\"type\":\"command\",\"id\":\"" + id + "\",\"seq\":" + std::to_string(seq)
            + ",\"method\":\"" + method + "\",\"params\":" + paramsJson + "}";
        ws.sendText(payload);
        for (int i = 0; i < 100; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    const auto v = juce::JSON::parse(juce::String(s));
                    if ((v["type"].toString() == "response" || v["type"].toString() == "error")
                        && v["id"].toString() == juce::String(id))
                        return v;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return juce::var();
    };

    // 1. Preset recall -> history.undo restores previous preset & fader; history.redo reapplies
    CHECK(static_cast<bool>(sendV2(1, "preset.recall", "{\"id\":\"mode.chat\",\"transitionMs\":0}")["ok"]));
    const float chatFader = engine->getChannelManager().getChannel(0)->getFaderDb();
    CHECK(static_cast<bool>(sendV2(2, "preset.recall", "{\"id\":\"mode.radio\",\"transitionMs\":0}")["ok"]));
    CHECK(engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeRadioId);

    const auto rUndo = sendV2(3, "history.undo", "{}");
    CHECK(static_cast<bool>(rUndo["ok"]) && static_cast<bool>(rUndo["result"]["applied"]));
    CHECK(engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeChatId);
    CHECK(std::abs(engine->getChannelManager().getChannel(0)->getFaderDb() - chatFader) < 0.05f);

    const auto rRedo = sendV2(4, "history.redo", "{}");
    CHECK(static_cast<bool>(rRedo["ok"]) && static_cast<bool>(rRedo["result"]["applied"]));
    CHECK(engine->getPresetManager().getActivePresetId() == dsd::PresetManager::kModeRadioId);

    // 2. plugin.ab & channel.ab over DSDCP v2
    const auto rPlgB = sendV2(5, "plugin.ab", "{\"ch\":1,\"slot\":1,\"bank\":\"b\"}");
    CHECK(static_cast<bool>(rPlgB["ok"]) && rPlgB["result"]["bank"].toString() == "b");
    eqRaw->setParameterValue("output", -7.5f);
    const auto rPlgA = sendV2(6, "plugin.ab", "{\"ch\":1,\"slot\":1,\"bank\":\"a\"}");
    CHECK(static_cast<bool>(rPlgA["ok"]) && rPlgA["result"]["bank"].toString() == "a");
    CHECK(std::abs(eqRaw->getParameterValue("output") - 4.0f) < 0.05f);

    const auto rChB = sendV2(7, "channel.ab", "{\"ch\":\"ch.1\",\"bank\":\"b\"}");
    CHECK(static_cast<bool>(rChB["ok"]) && rChB["result"]["bank"].toString() == "b");
    const auto rChA = sendV2(8, "channel.ab", "{\"ch\":1,\"bank\":\"a\"}");
    CHECK(static_cast<bool>(rChA["ok"]) && rChA["result"]["bank"].toString() == "a");

    // 3. surface.lock enforces 4230 SurfaceLocked outside broadcast allowlist (presets, mute, talkback, delay dump, unlock)
    CHECK(static_cast<bool>(sendV2(9, "delay.set", "{\"bus\":\"stream\",\"seconds\":5.0}")["ok"]));
    const auto rLock = sendV2(10, "surface.lock", "{\"locked\":true}");
    CHECK(static_cast<bool>(rLock["ok"]) && static_cast<bool>(rLock["result"]["locked"]));

    // Blocked while locked -> code 4230 SurfaceLocked
    const auto eFader = sendV2(11, "param.set", "{\"id\":\"ch.1.fader\",\"value\":-18.0}");
    CHECK(eFader["type"].toString() == "error" && static_cast<int>(eFader["code"]) == static_cast<int>(ErrorCode::SurfaceLocked));
    const auto eDelaySet = sendV2(12, "delay.set", "{\"bus\":\"stream\",\"seconds\":12.0}");
    CHECK(eDelaySet["type"].toString() == "error" && static_cast<int>(eDelaySet["code"]) == static_cast<int>(ErrorCode::SurfaceLocked));
    const auto eAb = sendV2(13, "channel.ab", "{\"ch\":1,\"bank\":\"b\"}");
    CHECK(eAb["type"].toString() == "error" && static_cast<int>(eAb["code"]) == static_cast<int>(ErrorCode::SurfaceLocked));
    const auto eUndo = sendV2(14, "history.undo", "{}");
    CHECK(eUndo["type"].toString() == "error" && static_cast<int>(eUndo["code"]) == static_cast<int>(ErrorCode::SurfaceLocked));

    // Allowlisted while locked -> all succeed!
    CHECK(static_cast<bool>(sendV2(15, "preset.recall", "{\"id\":\"mode.singing\",\"transitionMs\":0}")["ok"]));
    CHECK(static_cast<bool>(sendV2(16, "param.set", "{\"id\":\"ch.1.mute\",\"value\":true}")["ok"]));
    CHECK(static_cast<bool>(sendV2(17, "param.set", "{\"id\":\"out.1.mute\",\"value\":true}")["ok"]));
    CHECK(static_cast<bool>(sendV2(18, "talkback.set", "{\"on\":true}")["ok"]));
    CHECK(static_cast<bool>(sendV2(19, "delay.dump", "{\"bus\":\"stream\",\"seconds\":2.0}")["ok"]));

    // OSC blocked on non-allowlisted fader while locked, allowed on /mute & /talkback
    OscServer osc(*engine);
    OscMessage oscFader; oscFader.address = "/dsd/ch/1/fader"; oscFader.args.push_back(OscArg::makeFloat(-22.0f));
    CHECK(!osc.dispatchMessage(oscFader));
    CHECK(juce::String(osc.getLastError()).contains("4230"));
    OscMessage oscMute; oscMute.address = "/dsd/ch/2/mute"; oscMute.args.push_back(OscArg::makeBool(true));
    CHECK(osc.dispatchMessage(oscMute));

    // system.info reflects surfaceLocked, canUndo, undoCount, liveState
    CHECK(static_cast<bool>(sendV2(20, "surface.lock", "{\"locked\":false}")["ok"]));
    CHECK(static_cast<bool>(sendV2(21, "param.set", "{\"id\":\"sys.live\",\"value\":true}")["ok"]));
    const auto rSys = sendV2(22, "system.info", "{}");
    CHECK(static_cast<bool>(rSys["ok"]) && !static_cast<bool>(rSys["result"]["surfaceLocked"]));
    CHECK(static_cast<bool>(rSys["result"]["liveState"]) && static_cast<bool>(rSys["result"]["canUndo"]));

    ws.stop();
    server.stop();
    std::cout << "[PASS] M6-08 history.undo/redo, channel.ab, plugin.ab, surface.lock 4230 allowlist, and OSC lock passed." << std::endl;
}

void testDuckingV2NamedTargetsVadTelemetryM609()
{
    std::cout << "[TEST] M6-09 Ducking v2 duck.rule.set named targets/trigger, VAD triggerMode, SHM GR, system.info, and preset recall..." << std::endl;

    auto engine = makeTestEngine();
    engine->initializeV2Defaults();
    engine->prepare(48000.0, 128, 2);

    auto& chMgr = engine->getChannelManager();
    chMgr.getChannel(0)->setName("Lead Mic");
    chMgr.getChannel(0)->setMute(false);
    chMgr.getChannel(0)->setDisableOutput(false);
    chMgr.getChannel(2)->setName("GameAudio");
    chMgr.getChannel(2)->setMute(false);
    chMgr.getChannel(2)->setDisableOutput(false);
    chMgr.getChannel(3)->setName("StreamMusic");
    chMgr.getChannel(3)->setMute(false);
    chMgr.getChannel(3)->setDisableOutput(false);

    const std::string shmName = buildCanonicalTelemetryShmNameUtf8("m609-duck");
    TelemetryShmWriter shmWriter(*engine, shmName, 60);
    CHECK(shmWriter.start());

    const int port = 9209;
    ControlServer server(*engine, port);
    CHECK(server.setPin("842719"));
    CHECK(server.start(port, "127.0.0.1", false));

    ix::WebSocket ws;
    ws.setUrl("ws://127.0.0.1:9209");
    std::mutex mtx;
    std::vector<std::string> msgs;
    std::atomic<bool> wsOpen{false};
    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& m)
    {
        if (m->type == ix::WebSocketMessageType::Open)
            wsOpen = true;
        else if (m->type == ix::WebSocketMessageType::Message)
        {
            std::lock_guard<std::mutex> lock(mtx);
            msgs.push_back(m->str);
        }
    });
    ws.start();
    for (int i = 0; i < 200 && !wsOpen; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    CHECK(wsOpen);
    ws.sendText("{\"type\":\"hello\",\"protocol\":\"DSDCP\",\"version\":2,\"client\":{\"name\":\"m609-ctl\",\"type\":\"control_surface\"},\"auth\":{\"pin\":\"842719\"}}");
    for (int i = 0; i < 200; ++i)
    {
        bool ready = false;
        {
            std::lock_guard<std::mutex> lock(mtx);
            if (msgs.size() >= 2) { msgs.clear(); ready = true; }
        }
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    auto sendV2 = [&](int seq, const std::string& method, const std::string& paramsJson)
    {
        const std::string id = "d-" + std::to_string(seq);
        const std::string payload = "{\"type\":\"command\",\"id\":\"" + id + "\",\"seq\":" + std::to_string(seq)
            + ",\"method\":\"" + method + "\",\"params\":" + paramsJson + "}";
        ws.sendText(payload);
        for (int i = 0; i < 100; ++i)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                for (const auto& s : msgs)
                {
                    const auto v = juce::JSON::parse(juce::String(s));
                    if ((v["type"].toString() == "response" || v["type"].toString() == "error")
                        && v["id"].toString() == juce::String(id))
                        return v;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return juce::var();
    };

    // 1. Configure duck rule with named trigger & targets + triggerMode "vad"
    const auto rSet = sendV2(
        1,
        "duck.rule.set",
        "{\"rule\":1,\"enabled\":true,\"trigger\":\"Lead Mic\",\"triggerMode\":\"vad\","
        "\"targets\":[\"GameAudio\",\"StreamMusic\"],\"thresholdDb\":-28.0,\"depthDb\":-12.0,"
        "\"attackMs\":2.0,\"holdMs\":40.0,\"releaseMs\":80.0}");
    CHECK(static_cast<bool>(rSet["ok"]));

    const auto& r0 = engine->getAutoDucker().getRule(0);
    CHECK(r0.enabled.load());
    CHECK(r0.triggerChannel.load() == 0);
    CHECK(r0.useVadTrigger.load());
    CHECK(r0.targetMask.load() == ((1u << 2) | (1u << 3)));
    CHECK(std::abs(r0.depthDb.load() - (-12.0f)) < 0.05f);

    // 2. Unknown target name returns ErrorCode::NotFound
    const auto rMissing = sendV2(2, "duck.rule.set", "{\"rule\":1,\"targets\":[\"NonexistentDeck\"]}");
    CHECK(rMissing["type"].toString() == "error");
    CHECK(static_cast<int>(rMissing["code"]) == static_cast<int>(ErrorCode::NotFound));

    // 3. Drive speech-band 1 kHz trigger -> verify live SHM gainReductionDb + system.info ducking payload
    auto micSrc = std::make_unique<dsd::SineGeneratorSource>(1000.0f, 0.25f);
    micSrc->setEnabled(true);
    chMgr.getChannel(0)->setInputSource(std::move(micSrc));

    auto musicSrc = std::make_unique<dsd::SineGeneratorSource>(500.0f, 0.20f);
    musicSrc->setEnabled(true);
    chMgr.getChannel(3)->setInputSource(std::move(musicSrc));

    juce::AudioBuffer<float> hwOut(8, 128);
    juce::AudioIODeviceCallbackContext ctx{};
    for (int b = 0; b < 40; ++b)
    {
        hwOut.clear();
        float* ptrs[8]{};
        for (int o = 0; o < 8; ++o) ptrs[o] = hwOut.getWritePointer(o);
        engine->audioDeviceIOCallbackWithContext(nullptr, 0, ptrs, 8, 128, ctx);
    }
    shmWriter.writeFrameNow();

    {
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, shmName.c_str(), static_cast<int>(shmName.size()), nullptr, 0);
        std::wstring wideShm(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, shmName.c_str(), static_cast<int>(shmName.size()), wideShm.data(), wlen);
        HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, wideShm.c_str());
        CHECK(hMap != nullptr);
        const auto* blockPtr = static_cast<const TelemetryShmBlock*>(
            MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(TelemetryShmBlock)));
        CHECK(blockPtr != nullptr);
        CHECK(blockPtr->channels[3].gainReductionDb < -6.0f);
        CHECK(blockPtr->channels[2].gainReductionDb < -6.0f);
        CHECK(blockPtr->channels[0].gainReductionDb == 0.0f);
        UnmapViewOfFile(blockPtr);
        CloseHandle(hMap);
    }

    const auto rSys = sendV2(3, "system.info", "{}");
    CHECK(static_cast<bool>(rSys["ok"]));
    const auto duckArr = rSys["result"]["ducking"];
    CHECK(duckArr.isArray() && duckArr.getArray()->size() == AutoDucker::kMaxRules);
    const auto d0 = (*duckArr.getArray())[0];
    CHECK(static_cast<int>(d0["rule"]) == 1);
    CHECK(static_cast<bool>(d0["enabled"]));
    CHECK(static_cast<bool>(d0["useVad"]));
    CHECK(d0["triggerChannelName"].toString().contains("Lead Mic"));
    CHECK(d0["targets"].isArray() && d0["targets"].getArray()->size() == 2);
    CHECK((*d0["targets"].getArray())[1]["name"].toString() == "StreamMusic");
    CHECK(static_cast<double>((*d0["targets"].getArray())[1]["gainReductionDb"]) < -6.0);

    // 4. Preset store/recall via DSDCP v2 preserves duck rule settings
    CHECK(static_cast<bool>(sendV2(4, "preset.store", "{\"id\":\"user.duckv2_proto\",\"name\":\"DuckV2Proto\"}")["ok"]));
    const auto savedRec = engine->getPresetManager().findPresetByName("DuckV2Proto");
    CHECK(savedRec.has_value());

    CHECK(static_cast<bool>(sendV2(5, "duck.rule.set", "{\"rule\":1,\"enabled\":false,\"useVad\":false,\"depthDb\":-3.0}")["ok"]));
    CHECK(!r0.enabled.load() && !r0.useVadTrigger.load());

    if (savedRec.has_value())
    {
        CHECK(static_cast<bool>(sendV2(6, "preset.recall", "{\"id\":\"" + savedRec->id + "\",\"transitionMs\":0}")["ok"]));
        CHECK(r0.enabled.load());
        CHECK(r0.useVadTrigger.load());
        CHECK(std::abs(r0.depthDb.load() - (-12.0f)) < 0.05f);

        engine->getPresetManager().deleteUserPreset(savedRec->id);
    }
    engine->audioDeviceStopped();
    ws.stop();
    server.stop();
    shmWriter.stop();

    std::cout << "[PASS] M6-09 Ducking v2 duck.rule.set, SHM GR telemetry, system.info, and preset recall passed." << std::endl;
}

template <typename Fn>
static void runTestWithTimeout(const char* name, int timeoutSeconds, Fn&& fn)
{
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;

    std::thread watchdog([&]()
    {
        std::unique_lock<std::mutex> lock(mtx);
        if (!cv.wait_for(lock, std::chrono::seconds(timeoutSeconds), [&]() { return done; }))
        {
            std::cerr << "\n[TIMEOUT] ControlProtocolTests hung in '" << name
                      << "' after " << timeoutSeconds << "s; aborting." << std::endl;
            std::cout << "\n[TIMEOUT] ControlProtocolTests hung in '" << name
                      << "' after " << timeoutSeconds << "s; aborting." << std::endl;
            std::cerr.flush();
            std::cout.flush();
            std::_Exit(2);
        }
    });

    fn();

    {
        std::lock_guard<std::mutex> lock(mtx);
        done = true;
    }
    cv.notify_one();
    watchdog.join();
}

static void runTests(const std::string& filter)
{
    auto maybeRun = [&](const char* name, int timeoutSeconds, auto&& fn)
    {
        if (filter.empty() || std::string(name).find(filter) != std::string::npos)
            runTestWithTimeout(name, timeoutSeconds, fn);
    };

    // --- DSDCPTypes ---
    maybeRun("testMessageTypeRoundTrip", 20, testMessageTypeRoundTrip);
    maybeRun("testCommandMethodRoundTrip", 20, testCommandMethodRoundTrip);
    maybeRun("testDSDCPResponseHelpers", 20, testDSDCPResponseHelpers);
    maybeRun("testParameterValidationHelpers", 20, testParameterValidationHelpers);

    // --- DSDCPSerializer ---
    maybeRun("testSerialiserParseFrame", 20, testSerialiserParseFrame);
    maybeRun("testSerialiserExtractCommand", 20, testSerialiserExtractCommand);
    maybeRun("testSerialiserResponseRoundTrip", 20, testSerialiserResponseRoundTrip);

    // --- CommandDispatcher (Stage A) ---
    maybeRun("testDispatcherChannelMute", 20, testDispatcherChannelMute);
    maybeRun("testDispatcherInvalidChannelIndex", 20, testDispatcherInvalidChannelIndex);
    maybeRun("testDispatcherInvalidOutputIndex", 20, testDispatcherInvalidOutputIndex);
    maybeRun("testDispatcherMissingParameter", 20, testDispatcherMissingParameter);
    maybeRun("testDispatcherInvalidParameterType", 20, testDispatcherInvalidParameterType);
    maybeRun("testDispatcherUnknownCommand", 20, testDispatcherUnknownCommand);
    maybeRun("testDispatcherGainRange", 20, testDispatcherGainRange);
    maybeRun("testDispatcherFaderRange", 20, testDispatcherFaderRange);
    maybeRun("testDispatcherPanRange", 20, testDispatcherPanRange);
    maybeRun("testDispatcherPflClearsDm", 20, testDispatcherPflClearsDm);
    maybeRun("testDispatcherDmClearsPfl", 20, testDispatcherDmClearsPfl);
    maybeRun("testDispatcherOutputCommands", 20, testDispatcherOutputCommands);
    maybeRun("testDispatcherRouteCommands", 20, testDispatcherRouteCommands);
    maybeRun("testDispatcherSyncRequest", 20, testDispatcherSyncRequest);
    maybeRun("testDispatcherAllChannelBoolCommands", 20, testDispatcherAllChannelBoolCommands);
    maybeRun("testFullJsonRoundTrip", 20, testFullJsonRoundTrip);

    // --- StateObserver & MixerStateSnapshot (Stage B) ---
    maybeRun("testSnapshotCaptureAndEquality", 20, testSnapshotCaptureAndEquality);
    maybeRun("testSnapshotDiffing", 20, testSnapshotDiffing);
    maybeRun("testSyncMessageGeneration", 20, testSyncMessageGeneration);
    maybeRun("testStateObserverDirtyCheckingAndEvents", 20, testStateObserverDirtyCheckingAndEvents);
    maybeRun("testStateObserverSyncAndMeters", 20, testStateObserverSyncAndMeters);
    maybeRun("testEndToEndBidirectionalSync", 20, testEndToEndBidirectionalSync);

    // --- ClientManager & ControlServer (Stage C) ---
    maybeRun("testClientManagerRegistrationAndAuth", 20, testClientManagerRegistrationAndAuth);
    maybeRun("testControlServerLifecycleAndPort", 20, testControlServerLifecycleAndPort);
    maybeRun("testControlServerClientConnectAndHandshake", 20, testControlServerClientConnectAndHandshake);
    maybeRun("testControlServerCommandExecutionOverWebSocket", 20, testControlServerCommandExecutionOverWebSocket);
    maybeRun("testControlServerRestrictionOnSessionOperations", 20, testControlServerRestrictionOnSessionOperations);
    maybeRun("testControlServerShutdownChurnRaceFix", 20, testControlServerShutdownChurnRaceFix);
    maybeRun("testControlServerMeteringSubscription", 20, testControlServerMeteringSubscription);

    // --- Desktop Integration (Stage D) ---
    maybeRun("testControlServerDesktopIntegration", 20, testControlServerDesktopIntegration);

    // --- USB / ADB Transport (Stage U) ---
    maybeRun("testControlServerUsbAdbTransportEndpoint", 20, testControlServerUsbAdbTransportEndpoint);

    // --- Authentication Hardening (M1-07) ---
    maybeRun("testAuthHardeningPinRulesAndConstantTime", 20, testAuthHardeningPinRulesAndConstantTime);
    maybeRun("testAuthHardeningLockoutAndLog", 20, testAuthHardeningLockoutAndLog);
    maybeRun("testControlServerBindInterfaceIsolation", 20, testControlServerBindInterfaceIsolation);
    maybeRun("testEveryV1CommandMapsAndWritesToParamStore", 20, testEveryV1CommandMapsAndWritesToParamStore);
    maybeRun("testRoutePanProtocolDrivesAudioOutput", 20, testRoutePanProtocolDrivesAudioOutput);
    maybeRun("testCommandPathOffMessageThreadDuringModalBlockM303", 20, testCommandPathOffMessageThreadDuringModalBlockM303);
    maybeRun("testDscpV2CoexistenceAndEnvelopeM304", 20, testDscpV2CoexistenceAndEnvelopeM304);
    maybeRun("testDscpV2EveryMethodM304", 20, testDscpV2EveryMethodM304);
    maybeRun("testDscpV2EventsAndTelemetryM304", 20, testDscpV2EventsAndTelemetryM304);
    maybeRun("testOscCodecAndServerRoundTripM305", 20, testOscCodecAndServerRoundTripM305);
    maybeRun("testWssMbedTlsPinnedFingerprintAndStorageM306", 20, testWssMbedTlsPinnedFingerprintAndStorageM306);
    maybeRun("testQrContentAndOneTimePairingDeviceTokenM307", 20, testQrContentAndOneTimePairingDeviceTokenM307);
    maybeRun("testClientRolesControlOperatorViewM307", 20, testClientRolesControlOperatorViewM307);
    maybeRun("testParserFuzzing1MillionM308", 60, testParserFuzzing1MillionM308);
    maybeRun("testRecallAndCommandTimingM309", 60, testRecallAndCommandTimingM309);
    maybeRun("testRemoteOnlyEngineProcessM311", 60, testRemoteOnlyEngineProcessM311);
    maybeRun("testLatencyBreakdownTelemetryM403", 20, testLatencyBreakdownTelemetryM403);
    maybeRun("testLocalLinkAndTelemetryShmM503", 30, testLocalLinkAndTelemetryShmM503);
    maybeRun("testUiSupervisorBackoffFallbackMismatchHotRestartAndGui8M504", 120, testUiSupervisorBackoffFallbackMismatchHotRestartAndGui8M504);
    maybeRun("testPluginEditorOwnedAndDisconnectCleanupM511", 30, testPluginEditorOwnedAndDisconnectCleanupM511);
    maybeRun("testLoudnessControlLraAndGateStateM601", 20, testLoudnessControlLraAndGateStateM601);
    maybeRun("testMeterModeSetAndParamRegistryM602", 20, testMeterModeSetAndParamRegistryM602);
    maybeRun("testMixMinusCommandAndParamsM603", 20, testMixMinusCommandAndParamsM603);
    maybeRun("testMonitorTalkbackOscillatorAflM604", 20, testMonitorTalkbackOscillatorAflM604);
    maybeRun("testBroadcastDelayAndDumpM605", 20, testBroadcastDelayAndDumpM605);
    maybeRun("testAlarmsRemoteTopicIntrusionAndSystemInfoM606", 30, testAlarmsRemoteTopicIntrusionAndSystemInfoM606);
    maybeRun("testRecordingDscpV2ReplayAndEventsM607", 30, testRecordingDscpV2ReplayAndEventsM607);
    maybeRun("testUndoAbSurfaceLockAndLiveTrayM608", 30, testUndoAbSurfaceLockAndLiveTrayM608);
    maybeRun("testDuckingV2NamedTargetsVadTelemetryM609", 30, testDuckingV2NamedTargetsVadTelemetryM609);
}

int main(int argc, char* argv[])
{
    ix::initNetSystem();
    juce::ScopedJuceInitialiser_GUI juceInit;

    std::string filter;
    for (int i = 1; i < argc; ++i)
    {
        const std::string arg(argv[i]);
        if (arg.rfind("--filter=", 0) == 0)
            filter = arg.substr(9);
        else if (filter.empty() && !arg.empty() && arg[0] != '-')
            filter = arg;
    }

    std::cout << "=========================================================" << std::endl;
    std::cout << " DSD Control Protocol — Test Suite (Stages A..U)        " << std::endl;
    std::cout << "=========================================================" << std::endl;

    runTests(filter);
    MultiDeviceManager::getInstance().shutdown();

    std::cout << "=========================================================" << std::endl;
    std::cout << " All Control Protocol & USB Transport Tests Passed!     " << std::endl;
    std::cout << "=========================================================" << std::endl;
    return dsd_test::exitCode();
}
