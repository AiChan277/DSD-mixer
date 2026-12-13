#include "Params/ParamTypes.h"
#include <cctype>
#include <limits>

namespace dsd
{
    namespace
    {
        bool isValidSegment(const std::string& seg) noexcept
        {
            if (seg.empty())
                return false;
            for (unsigned char ch : seg)
            {
                if (!(std::isalnum(ch) || ch == '_' || ch == '-'))
                    return false;
            }
            return true;
        }

        bool isValidDottedPath(const std::string& path) noexcept
        {
            if (path.empty())
                return false;

            size_t start = 0;
            while (start <= path.size())
            {
                const size_t dot = path.find('.', start);
                const std::string seg = (dot == std::string::npos)
                                            ? path.substr(start)
                                            : path.substr(start, dot - start);
                if (!isValidSegment(seg))
                    return false;
                if (dot == std::string::npos)
                    break;
                start = dot + 1;
            }
            return true;
        }

        std::optional<int> parsePositiveInt(const std::string& s) noexcept
        {
            if (s.empty())
                return std::nullopt;
            uint64_t val = 0;
            for (unsigned char ch : s)
            {
                if (!std::isdigit(ch))
                    return std::nullopt;
                val = val * 10ull + static_cast<uint64_t>(ch - '0');
                if (val > static_cast<uint64_t>((std::numeric_limits<int>::max)()))
                    return std::nullopt;
            }
            if (val == 0)
                return std::nullopt;
            return static_cast<int>(val);
        }
    } // namespace

    bool ParsedParamId::isIndexedScope(ParamScope s) noexcept
    {
        switch (s)
        {
            case ParamScope::Ch:
            case ParamScope::Grp:
            case ParamScope::Aux:
            case ParamScope::Vca:
            case ParamScope::Mtx:
            case ParamScope::Out:
                return true;
            case ParamScope::Master:
            case ParamScope::Mon:
            case ParamScope::Sys:
                return false;
        }
        return true;
    }

    const char* ParsedParamId::scopeToString(ParamScope s) noexcept
    {
        switch (s)
        {
            case ParamScope::Ch:     return "ch";
            case ParamScope::Grp:    return "grp";
            case ParamScope::Aux:    return "aux";
            case ParamScope::Vca:    return "vca";
            case ParamScope::Master: return "master";
            case ParamScope::Mtx:    return "mtx";
            case ParamScope::Out:    return "out";
            case ParamScope::Mon:    return "mon";
            case ParamScope::Sys:    return "sys";
        }
        return "ch";
    }

    std::optional<ParamScope> ParsedParamId::scopeFromString(const std::string& s) noexcept
    {
        if (s == "ch")     return ParamScope::Ch;
        if (s == "grp")    return ParamScope::Grp;
        if (s == "aux")    return ParamScope::Aux;
        if (s == "vca")    return ParamScope::Vca;
        if (s == "master") return ParamScope::Master;
        if (s == "mtx")    return ParamScope::Mtx;
        if (s == "out")    return ParamScope::Out;
        if (s == "mon")    return ParamScope::Mon;
        if (s == "sys")    return ParamScope::Sys;
        return std::nullopt;
    }

    std::optional<ParsedParamId> ParsedParamId::parse(const std::string& id)
    {
        const size_t dot1 = id.find('.');
        if (dot1 == std::string::npos || dot1 == 0)
            return std::nullopt;

        const auto scopeOpt = scopeFromString(id.substr(0, dot1));
        if (!scopeOpt)
            return std::nullopt;

        ParsedParamId out;
        out.scope = *scopeOpt;

        const size_t restPos = dot1 + 1;
        if (restPos >= id.size())
            return std::nullopt;

        if (isIndexedScope(out.scope))
        {
            const size_t dot2 = id.find('.', restPos);
            if (dot2 == std::string::npos)
                return std::nullopt;

            const auto idxOpt = parsePositiveInt(id.substr(restPos, dot2 - restPos));
            if (!idxOpt)
                return std::nullopt;

            out.index1Based = *idxOpt;
            out.path = id.substr(dot2 + 1);
        }
        else
        {
            out.index1Based = 0;
            out.path = id.substr(restPos);
        }

        if (!isValidDottedPath(out.path))
            return std::nullopt;

        return out;
    }

    std::string ParsedParamId::toString() const
    {
        std::string res = scopeToString(scope);
        if (isIndexedScope(scope))
        {
            res.push_back('.');
            res += std::to_string(index1Based);
        }
        res.push_back('.');
        res += path;
        return res;
    }
} // namespace dsd
