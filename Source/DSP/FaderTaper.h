#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace dsd
{
    /** Printed-scale fader taper extracted from FaderComponent (BCAST 4.2, M1-05).
        Keeps the exact normalized strip positions for all 10 printed marks
        (+12, +5, 0, -5, -10, -15, -20, -30, -40, -60) while providing a
        continuous amplitude fade to 0.0 (-inf) at the bottom end stop (B7). */
    struct FaderScaleMark
    {
        float db;
        const char* label;
        double normalizedPos; // 0.0 = bottom end stop, 1.0 = top (+12 dB)
    };

    class FaderTaper
    {
    public:
        static constexpr float kMinScaleDb = -60.0f;
        static constexpr float kMaxScaleDb = 12.0f;
        static constexpr float kMidpointDb = -6.0f;
        static constexpr float kTailStartDb = -54.0f;

        static inline constexpr std::array<FaderScaleMark, 10> kPrintedMarks = {{
            {  12.0f, "+12", 1.0000000000000000 },
            {   5.0f,  "+5", 0.78158388961352387 },
            {   0.0f,   "0", 0.64449426278032662 },
            {  -5.0f,  "-5", 0.52260132867692333 },
            { -10.0f, "-10", 0.41537285475675662 },
            { -15.0f, "-15", 0.32224713139016326 },
            { -20.0f, "-20", 0.24262810508792346 },
            { -30.0f, "-30", 0.12131405254396173 },
            { -40.0f, "-40", 0.045670226081299885 },
            { -60.0f, "-60", 0.0000000000000000 }
        }};

        /** Exact JUCE skew position matching FaderComponent's setSkewFactorFromMidPoint(-6.0). */
        static double skewNormalizedPos(double db) noexcept
        {
            if (!std::isfinite(db))
                return (db > 0.0) ? 1.0 : 0.0;
            if (db <= kMinScaleDb)
                return 0.0;
            if (db >= kMaxScaleDb)
                return 1.0;

            const double skew = std::log(0.5) / std::log((static_cast<double>(kMidpointDb) - kMinScaleDb)
                                                        / (static_cast<double>(kMaxScaleDb) - kMinScaleDb));
            const double norm = (db - kMinScaleDb) / (static_cast<double>(kMaxScaleDb) - kMinScaleDb);
            return std::pow(norm, skew);
        }

        /** Maps dB -> continuous linear amplitude with zero jump at -60 dB (fixes B7).
            Above -54 dB: exact 10^(db/20); [-60, -54]: linear fade in amplitude to 0.0 (-inf). */
        static inline float dbToLinear(float db) noexcept
        {
            if (!(db > kMinScaleDb)) // catches <= -60 dB, -inf, and NaN
                return 0.0f;
            if (db < kTailStartDb)
            {
                const float t = (db - kMinScaleDb) / (kTailStartDb - kMinScaleDb);
                return t * std::pow(10.0f, kTailStartDb / 20.0f);
            }
            return std::pow(10.0f, db / 20.0f);
        }

        /** Inverse mapping: linear amplitude -> dB (monotonic down to -60 dB / 0.0). */
        static inline float linearToDb(float linear) noexcept
        {
            if (linear <= 0.0f || !std::isfinite(linear))
                return -std::numeric_limits<float>::infinity();
            const float tailMaxLin = std::pow(10.0f, kTailStartDb / 20.0f);
            if (linear < tailMaxLin)
                return kMinScaleDb + (linear / tailMaxLin) * (kTailStartDb - kMinScaleDb);
            return 20.0f * std::log10(linear);
        }

        /** Piecewise dB interpolation between printed strip marks; continuous down to 0.0 at bottom stop. */
        static float positionToDb(double normalizedPos) noexcept
        {
            if (!std::isfinite(normalizedPos) || normalizedPos <= 0.0)
                return -std::numeric_limits<float>::infinity();
            if (normalizedPos >= 1.0)
                return kMaxScaleDb;

            // Above the -40 dB mark (marks 0..8): interpolate linearly in dB between printed positions.
            const auto& minus40Mark = kPrintedMarks[8];
            if (normalizedPos >= minus40Mark.normalizedPos)
            {
                for (size_t i = 0; i < 8; ++i)
                {
                    const auto& hi = kPrintedMarks[i];
                    const auto& lo = kPrintedMarks[i + 1];
                    if (normalizedPos >= lo.normalizedPos)
                    {
                        const double frac = (normalizedPos - lo.normalizedPos)
                                          / (hi.normalizedPos - lo.normalizedPos);
                        return static_cast<float>(lo.db + frac * (hi.db - lo.db));
                    }
                }
            }

            // Below the -40 dB mark down to the end stop (0.0): continuous in amplitude to -inf.
            const double amp = (normalizedPos / minus40Mark.normalizedPos) * 0.01; // 10^(-40/20) = 0.01
            return static_cast<float>(20.0 * std::log10(amp));
        }

        /** Inverse of positionToDb: converts dB (including -inf) to normalized track position [0.0, 1.0]. */
        static double dbToPosition(float db) noexcept
        {
            if (!std::isfinite(db))
                return (db > 0.0f) ? 1.0 : 0.0;
            if (db >= kMaxScaleDb)
                return 1.0;

            const auto& minus40Mark = kPrintedMarks[8];
            if (db >= minus40Mark.db)
            {
                for (size_t i = 0; i < 8; ++i)
                {
                    const auto& hi = kPrintedMarks[i];
                    const auto& lo = kPrintedMarks[i + 1];
                    if (db >= lo.db)
                    {
                        const double frac = static_cast<double>(db - lo.db)
                                          / static_cast<double>(hi.db - lo.db);
                        return lo.normalizedPos + frac * (hi.normalizedPos - lo.normalizedPos);
                    }
                }
            }

            if (db <= kMinScaleDb)
                return 0.0;
            const double amp = std::pow(10.0, static_cast<double>(db) / 20.0);
            return std::clamp((amp / 0.01) * minus40Mark.normalizedPos, 0.0, minus40Mark.normalizedPos);
        }

        /** Normalized track position [0.0, 1.0] -> linear amplitude (continuous to exact 0.0 at bottom stop). */
        static float positionToLinear(double normalizedPos) noexcept
        {
            if (!std::isfinite(normalizedPos) || normalizedPos <= 0.0)
                return 0.0f;
            if (normalizedPos >= 1.0)
                return std::pow(10.0f, kMaxScaleDb / 20.0f);

            const auto& minus40Mark = kPrintedMarks[8];
            if (normalizedPos <= minus40Mark.normalizedPos)
                return static_cast<float>((normalizedPos / minus40Mark.normalizedPos) * 0.01);

            const float db = positionToDb(normalizedPos);
            return std::pow(10.0f, db / 20.0f);
        }
    };
} // namespace dsd
