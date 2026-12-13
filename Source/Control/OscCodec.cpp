#include "Control/OscCodec.h"
#include <algorithm>
#include <cstring>

namespace dsd::control
{
    namespace
    {
        inline constexpr uint8_t kSlipEnd    = 0xC0u;
        inline constexpr uint8_t kSlipEsc    = 0xDBu;
        inline constexpr uint8_t kSlipEscEnd = 0xDCu;
        inline constexpr uint8_t kSlipEscEsc = 0xDDu;
        inline constexpr int kMaxBundleDepth = 8;

        inline size_t align4(size_t n) noexcept
        {
            return (n + 3u) & ~static_cast<size_t>(3u);
        }

        bool readOscString(const uint8_t* data, size_t size, size_t& offset, std::string& outStr) noexcept
        {
            if (offset >= size)
                return false;

            const uint8_t* start = data + offset;
            const size_t avail = size - offset;
            const void* nulPtr = std::memchr(start, '\0', avail);
            if (nulPtr == nullptr)
                return false;

            const size_t strLen = static_cast<const uint8_t*>(nulPtr) - start;
            const size_t paddedLen = align4(strLen + 1u);
            if (paddedLen > avail)
                return false;

            outStr.assign(reinterpret_cast<const char*>(start), strLen);
            offset += paddedLen;
            return true;
        }

        bool readBigEndianU32(const uint8_t* data, size_t size, size_t& offset, uint32_t& outVal) noexcept
        {
            if (offset > size || size - offset < 4u)
                return false;
            const uint8_t* p = data + offset;
            outVal = (static_cast<uint32_t>(p[0]) << 24)
                   | (static_cast<uint32_t>(p[1]) << 16)
                   | (static_cast<uint32_t>(p[2]) << 8)
                   | static_cast<uint32_t>(p[3]);
            offset += 4u;
            return true;
        }

        bool readBigEndianU64(const uint8_t* data, size_t size, size_t& offset, uint64_t& outVal) noexcept
        {
            if (offset > size || size - offset < 8u)
                return false;
            const uint8_t* p = data + offset;
            outVal = (static_cast<uint64_t>(p[0]) << 56)
                   | (static_cast<uint64_t>(p[1]) << 48)
                   | (static_cast<uint64_t>(p[2]) << 40)
                   | (static_cast<uint64_t>(p[3]) << 32)
                   | (static_cast<uint64_t>(p[4]) << 24)
                   | (static_cast<uint64_t>(p[5]) << 16)
                   | (static_cast<uint64_t>(p[6]) << 8)
                   | static_cast<uint64_t>(p[7]);
            offset += 8u;
            return true;
        }

        void appendPaddedString(std::vector<uint8_t>& out, const std::string& s)
        {
            out.insert(out.end(), s.begin(), s.end());
            out.push_back(0u);
            while ((out.size() & 3u) != 0u)
                out.push_back(0u);
        }

        void appendBigEndianU32(std::vector<uint8_t>& out, uint32_t v)
        {
            out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
            out.push_back(static_cast<uint8_t>(v & 0xFFu));
        }

        void appendBigEndianU64(std::vector<uint8_t>& out, uint64_t v)
        {
            out.push_back(static_cast<uint8_t>((v >> 56) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 48) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 40) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 32) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
            out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
            out.push_back(static_cast<uint8_t>(v & 0xFFu));
        }
    } // namespace

    bool parseOscPacket(const uint8_t* data,
                        size_t size,
                        std::vector<OscMessage>& outMessages,
                        std::string& outError,
                        int recursionDepth) noexcept
    {
        try
        {
            if (recursionDepth == 0)
                outMessages.clear();

            if (data == nullptr || size == 0)
            {
                outError = "Empty OSC packet";
                return false;
            }
            if (size > OSC_MAX_PACKET_BYTES)
            {
                outError = "OSC packet exceeds 8 KiB limit";
                return false;
            }
            if (recursionDepth > kMaxBundleDepth)
            {
                outError = "OSC bundle nesting exceeds depth limit";
                return false;
            }

            // Check #bundle packet
            if (size >= 16u && std::memcmp(data, "#bundle\0", 8u) == 0)
            {
                size_t offset = 16u; // skip "#bundle\0" (8) + timetag (8)
                while (offset < size)
                {
                    uint32_t elemSize = 0;
                    if (!readBigEndianU32(data, size, offset, elemSize))
                    {
                        outError = "Truncated OSC bundle element size";
                        return false;
                    }
                    if (elemSize == 0 || elemSize > size - offset)
                    {
                        outError = "Invalid OSC bundle element size";
                        return false;
                    }
                    if (!parseOscPacket(data + offset, static_cast<size_t>(elemSize), outMessages, outError, recursionDepth + 1))
                        return false;
                    offset += static_cast<size_t>(elemSize);
                }
                return !outMessages.empty();
            }

            // Single OSC message
            size_t offset = 0;
            OscMessage msg;
            if (!readOscString(data, size, offset, msg.address))
            {
                outError = "Invalid or unterminated OSC address";
                return false;
            }
            if (msg.address.empty() || msg.address[0] != '/')
            {
                outError = "OSC address must begin with '/'";
                return false;
            }

            if (offset == size)
            {
                outMessages.push_back(std::move(msg));
                return true;
            }

            std::string typeTags;
            if (!readOscString(data, size, offset, typeTags))
            {
                outError = "Invalid or unterminated OSC type tags";
                return false;
            }
            if (typeTags.empty() || typeTags[0] != ',')
            {
                outError = "OSC type tag string must begin with ','";
                return false;
            }

            for (size_t i = 1; i < typeTags.size(); ++i)
            {
                const char tag = typeTags[i];
                switch (tag)
                {
                    case 'i':
                    {
                        uint32_t bits = 0;
                        if (!readBigEndianU32(data, size, offset, bits))
                        {
                            outError = "Truncated OSC int32 argument";
                            return false;
                        }
                        int32_t val = 0;
                        std::memcpy(&val, &bits, sizeof(val));
                        msg.args.push_back(OscArg::makeInt(val));
                        break;
                    }
                    case 'f':
                    {
                        uint32_t bits = 0;
                        if (!readBigEndianU32(data, size, offset, bits))
                        {
                            outError = "Truncated OSC float32 argument";
                            return false;
                        }
                        float val = 0.0f;
                        std::memcpy(&val, &bits, sizeof(val));
                        msg.args.push_back(OscArg::makeFloat(val));
                        break;
                    }
                    case 'd':
                    {
                        uint64_t bits = 0;
                        if (!readBigEndianU64(data, size, offset, bits))
                        {
                            outError = "Truncated OSC float64 argument";
                            return false;
                        }
                        double val = 0.0;
                        std::memcpy(&val, &bits, sizeof(val));
                        msg.args.push_back(OscArg::makeDouble(val));
                        break;
                    }
                    case 's':
                    {
                        std::string strVal;
                        if (!readOscString(data, size, offset, strVal))
                        {
                            outError = "Truncated or unaligned OSC string argument";
                            return false;
                        }
                        msg.args.push_back(OscArg::makeString(std::move(strVal)));
                        break;
                    }
                    case 'T':
                        msg.args.push_back(OscArg::makeBool(true));
                        break;
                    case 'F':
                        msg.args.push_back(OscArg::makeBool(false));
                        break;
                    case 'N':
                        msg.args.push_back(OscArg::makeNil());
                        break;
                    default:
                        outError = std::string("Unsupported OSC type tag: ") + tag;
                        return false;
                }
            }

            outMessages.push_back(std::move(msg));
            return true;
        }
        catch (...)
        {
            outError = "Internal OSC parser failure";
            return false;
        }
    }

    bool encodeOscMessage(const OscMessage& msg, std::vector<uint8_t>& outBytes)
    {
        outBytes.clear();
        if (msg.address.empty() || msg.address[0] != '/')
            return false;

        appendPaddedString(outBytes, msg.address);

        std::string tags = ",";
        tags.reserve(1 + msg.args.size());
        for (const auto& arg : msg.args)
        {
            switch (arg.type)
            {
                case OscArg::Type::Int32:     tags.push_back('i'); break;
                case OscArg::Type::Float32:   tags.push_back('f'); break;
                case OscArg::Type::Float64:   tags.push_back('d'); break;
                case OscArg::Type::String:    tags.push_back('s'); break;
                case OscArg::Type::BoolTrue:  tags.push_back('T'); break;
                case OscArg::Type::BoolFalse: tags.push_back('F'); break;
                case OscArg::Type::Nil:       tags.push_back('N'); break;
            }
        }
        appendPaddedString(outBytes, tags);

        for (const auto& arg : msg.args)
        {
            switch (arg.type)
            {
                case OscArg::Type::Int32:
                {
                    uint32_t bits = 0;
                    std::memcpy(&bits, &arg.i, sizeof(bits));
                    appendBigEndianU32(outBytes, bits);
                    break;
                }
                case OscArg::Type::Float32:
                {
                    uint32_t bits = 0;
                    std::memcpy(&bits, &arg.f, sizeof(bits));
                    appendBigEndianU32(outBytes, bits);
                    break;
                }
                case OscArg::Type::Float64:
                {
                    uint64_t bits = 0;
                    std::memcpy(&bits, &arg.d, sizeof(bits));
                    appendBigEndianU64(outBytes, bits);
                    break;
                }
                case OscArg::Type::String:
                    appendPaddedString(outBytes, arg.s);
                    break;
                case OscArg::Type::BoolTrue:
                case OscArg::Type::BoolFalse:
                case OscArg::Type::Nil:
                    break;
            }
            if (outBytes.size() > OSC_MAX_PACKET_BYTES)
                return false;
        }

        return outBytes.size() <= OSC_MAX_PACKET_BYTES;
    }

    std::vector<uint8_t> slipEncode(const uint8_t* data, size_t size)
    {
        std::vector<uint8_t> out;
        out.reserve(size + 8u);
        out.push_back(kSlipEnd);
        for (size_t i = 0; i < size; ++i)
        {
            const uint8_t b = data[i];
            if (b == kSlipEnd)
            {
                out.push_back(kSlipEsc);
                out.push_back(kSlipEscEnd);
            }
            else if (b == kSlipEsc)
            {
                out.push_back(kSlipEsc);
                out.push_back(kSlipEscEsc);
            }
            else
            {
                out.push_back(b);
            }
        }
        out.push_back(kSlipEnd);
        return out;
    }

    void SlipDecoder::reset() noexcept
    {
        buffer_.clear();
        escaping_ = false;
        droppingOversize_ = false;
    }

    void SlipDecoder::feed(const uint8_t* data,
                           size_t size,
                           const std::function<void(const uint8_t*, size_t)>& onPacket)
    {
        if (data == nullptr || size == 0)
            return;

        for (size_t i = 0; i < size; ++i)
        {
            const uint8_t b = data[i];
            if (b == kSlipEnd)
            {
                if (!droppingOversize_ && !buffer_.empty() && onPacket)
                    onPacket(buffer_.data(), buffer_.size());
                buffer_.clear();
                escaping_ = false;
                droppingOversize_ = false;
                continue;
            }

            if (droppingOversize_)
                continue;

            uint8_t outByte = b;
            if (escaping_)
            {
                escaping_ = false;
                if (b == kSlipEscEnd)
                    outByte = kSlipEnd;
                else if (b == kSlipEscEsc)
                    outByte = kSlipEsc;
                else
                    outByte = b;
            }
            else if (b == kSlipEsc)
            {
                escaping_ = true;
                continue;
            }

            if (buffer_.size() >= kMaxFrameBytes)
            {
                buffer_.clear();
                droppingOversize_ = true;
                ++oversizeDrops_;
                continue;
            }
            buffer_.push_back(outByte);
        }
    }

} // namespace dsd::control
