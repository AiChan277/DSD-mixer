#pragma once

// OSC 1.0 Codec & RFC 1055 SLIP Framing (SPEC_CONTROL_PROTOCOLS section 5, CP-5)
//
// Thread-safe, pure C++20 stateless packet parser/serializer plus bounded streaming
// SLIP decoder for TCP transport. Never throws; enforces the 8 KiB OSC packet cap.

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <functional>

namespace dsd::control
{
    inline constexpr size_t OSC_MAX_PACKET_BYTES = 8192; // CTRL CP-5 (8 KiB)
    inline constexpr int    OSC_DEFAULT_UDP_PORT = 9000;
    inline constexpr int    OSC_DEFAULT_TCP_PORT = 9001;

    struct OscArg
    {
        enum class Type : uint8_t
        {
            Int32 = 0,
            Float32,
            Float64,
            String,
            BoolTrue,
            BoolFalse,
            Nil
        };

        Type type { Type::Nil };
        int32_t i { 0 };
        float f { 0.0f };
        double d { 0.0 };
        std::string s;

        static OscArg makeInt(int32_t v) noexcept
        {
            OscArg a;
            a.type = Type::Int32;
            a.i = v;
            return a;
        }

        static OscArg makeFloat(float v) noexcept
        {
            OscArg a;
            a.type = Type::Float32;
            a.f = v;
            return a;
        }

        static OscArg makeDouble(double v) noexcept
        {
            OscArg a;
            a.type = Type::Float64;
            a.d = v;
            return a;
        }

        static OscArg makeString(std::string v)
        {
            OscArg a;
            a.type = Type::String;
            a.s = std::move(v);
            return a;
        }

        static OscArg makeBool(bool b) noexcept
        {
            OscArg a;
            a.type = b ? Type::BoolTrue : Type::BoolFalse;
            return a;
        }

        static OscArg makeNil() noexcept
        {
            OscArg a;
            a.type = Type::Nil;
            return a;
        }
    };

    struct OscMessage
    {
        std::string address;
        std::vector<OscArg> args;
    };

    // Parse an OSC 1.0 message or #bundle packet safely within OSC_MAX_PACKET_BYTES.
    bool parseOscPacket(const uint8_t* data,
                        size_t size,
                        std::vector<OscMessage>& outMessages,
                        std::string& outError,
                        int recursionDepth = 0) noexcept;

    // Encode a single OSC message (returns false if empty address or exceeds 8 KiB).
    bool encodeOscMessage(const OscMessage& msg, std::vector<uint8_t>& outBytes);

    // RFC 1055 SLIP frame encoding/decoding for OSC-over-TCP (port 9001).
    std::vector<uint8_t> slipEncode(const uint8_t* data, size_t size);

    class SlipDecoder
    {
    public:
        static constexpr size_t kMaxFrameBytes = OSC_MAX_PACKET_BYTES;

        void reset() noexcept;

        // Feeds incoming TCP stream bytes; invokes onPacket(const uint8_t*, size_t)
        // for each complete non-empty SLIP frame up to kMaxFrameBytes.
        // Oversize corrupted frames are dropped safely and recover on the next END byte.
        void feed(const uint8_t* data,
                  size_t size,
                  const std::function<void(const uint8_t*, size_t)>& onPacket);

        uint64_t getOversizeDropCount() const noexcept { return oversizeDrops_; }

    private:
        std::vector<uint8_t> buffer_;
        bool escaping_ { false };
        bool droppingOversize_ { false };
        uint64_t oversizeDrops_ { 0 };
    };

} // namespace dsd::control
