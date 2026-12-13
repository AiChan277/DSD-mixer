#include "Session/SessionMigrator.h"
#include "Audio/AudioTypes.h"
#include "Session/SessionManager.h"
#include <algorithm>
#include <cmath>

namespace dsd
{
    namespace
    {
        std::string sanitizePresetId(const juce::String& name, const std::string& fallback)
        {
            std::string out;
            out.reserve(static_cast<size_t>(name.length()));
            bool prevUnderscore = false;
            for (juce::juce_wchar ch : name.toLowerCase())
            {
                if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
                {
                    out.push_back(static_cast<char>(ch));
                    prevUnderscore = false;
                }
                else if (!prevUnderscore && !out.empty())
                {
                    out.push_back('_');
                    prevUnderscore = true;
                }
            }
            while (!out.empty() && out.back() == '_')
                out.pop_back();
            return out.empty() ? fallback : out;
        }
    } // namespace

    int SessionMigrator::detectSessionSchemaVersion(const juce::var& rootVar) noexcept
    {
        if (!rootVar.isObject())
            return 0;

        if (rootVar.hasProperty("schema"))
        {
            const int s = static_cast<int>(rootVar.getProperty("schema", 1));
            return std::max(1, s);
        }

        const juce::String ver = rootVar.getProperty("version", "1.2").toString();
        if (ver.startsWith("2"))
            return 2;

        return 1;
    }

    juce::var SessionMigrator::migrateSessionVarToSchema2(const juce::var& rootVar)
    {
        if (!rootVar.isObject())
            return rootVar;

        if (detectSessionSchemaVersion(rootVar) >= kCurrentSessionSchema)
            return rootVar;

        auto* srcObj = rootVar.getDynamicObject();
        if (srcObj == nullptr)
            return rootVar;

        auto dstObj = std::make_unique<juce::DynamicObject>(*srcObj);
        dstObj->setProperty("schema", kCurrentSessionSchema);
        if (!dstObj->hasProperty("graphMode"))
            dstObj->setProperty("graphMode", "v1_compat");
        dstObj->setProperty("migratedFromVersion", rootVar.getProperty("version", "1.2"));

        return juce::var(dstObj.release());
    }

    std::vector<MigratedPreset> SessionMigrator::migrateScenesVar(const juce::var& scenesArray)
    {
        std::vector<MigratedPreset> result;
        const auto* arr = scenesArray.getArray();
        if (arr == nullptr)
            return result;

        for (const auto& item : *arr)
        {
            if (!item.isObject())
                continue;

            const bool used = static_cast<bool>(item.getProperty("used", false));
            const juce::var state = item.getProperty("state", juce::var());
            if (!used || !state.isObject())
                continue;

            const int slot = static_cast<int>(item.getProperty("slot", static_cast<int>(result.size())));
            const juce::String name = item.getProperty("name", "Scene " + juce::String(slot + 1)).toString();

            MigratedPreset preset;
            preset.legacySlot = slot;
            preset.id = "legacy_scene_" + std::to_string(slot + 1) + "_" + sanitizePresetId(name, "scene");
            preset.name = name.toStdString();
            preset.scope = { RecallClass::Mix, RecallClass::Processing, RecallClass::Routing };
            preset.transitionMs = 3.0f;
            preset.sourceWasLegacy = true;

            if (const auto* channels = state.getProperty("channels", juce::var()).getArray())
            {
                for (int i = 0; i < channels->size(); ++i)
                {
                    const auto& ch = (*channels)[i];
                    if (!ch.isObject())
                        continue;

                    const std::string pfx = "ch." + std::to_string(i + 1) + ".";
                    if (ch.hasProperty("gainDb"))
                    {
                        const float rawGain = static_cast<float>(ch["gainDb"]);
                        const float clamped = juce::jlimit(MIN_GAIN_DB, MAX_GAIN_DB, rawGain);
                        if (rawGain < MIN_GAIN_DB || rawGain > MAX_GAIN_DB)
                        {
                            SessionManager::recordMigrationWarning(
                                "Migrated scene \"" + name + "\" CH " + juce::String(i + 1)
                                + ": gainDb " + juce::String(rawGain, 1)
                                + " clamped to " + juce::String(clamped, 1) + " dB.");
                        }
                        preset.numericParams.emplace_back(pfx + "gain", clamped);
                    }
                    if (ch.hasProperty("faderDb"))
                        preset.numericParams.emplace_back(pfx + "fader", static_cast<float>(ch["faderDb"]));
                    if (ch.hasProperty("pan"))
                        preset.numericParams.emplace_back(pfx + "pan", static_cast<float>(ch["pan"]));
                    if (ch.hasProperty("mute"))
                        preset.numericParams.emplace_back(pfx + "mute", static_cast<bool>(ch["mute"]) ? 1.0f : 0.0f);
                    if (ch.hasProperty("solo"))
                        preset.numericParams.emplace_back(pfx + "solo", static_cast<bool>(ch["solo"]) ? 1.0f : 0.0f);
                    if (ch.hasProperty("disableOutput"))
                        preset.numericParams.emplace_back(pfx + "on", static_cast<bool>(ch["disableOutput"]) ? 0.0f : 1.0f);
                    if (ch.hasProperty("hpf"))
                        preset.numericParams.emplace_back(pfx + "hpf.on", static_cast<bool>(ch["hpf"]) ? 1.0f : 0.0f);
                    if (ch.hasProperty("hpfFreqHz"))
                        preset.numericParams.emplace_back(pfx + "hpf.freq", static_cast<float>(ch["hpfFreqHz"]));
                    if (ch.hasProperty("hpfSlopeDbPerOct"))
                        preset.numericParams.emplace_back(pfx + "hpf.slope", static_cast<float>(ch["hpfSlopeDbPerOct"]));
                    if (ch.hasProperty("delayMs"))
                        preset.numericParams.emplace_back(pfx + "delay", static_cast<float>(ch["delayMs"]));
                    if (ch.hasProperty("pad"))
                        preset.numericParams.emplace_back(pfx + "pad", static_cast<bool>(ch["pad"]) ? 1.0f : 0.0f);
                    if (ch.hasProperty("phaseInvert"))
                        preset.numericParams.emplace_back(pfx + "phase", static_cast<bool>(ch["phaseInvert"]) ? 1.0f : 0.0f);
                    if (ch.hasProperty("forceMono"))
                        preset.numericParams.emplace_back(pfx + "mono", static_cast<bool>(ch["forceMono"]) ? 1.0f : 0.0f);

                    const bool dm = static_cast<bool>(ch.getProperty("directMonitor", false));
                    const bool pfl = static_cast<bool>(ch.getProperty("pfl", false));
                    if (pfl)
                        preset.numericParams.emplace_back(pfx + "pfl", 1.0f);
                    else if (dm)
                        preset.numericParams.emplace_back(pfx + "dm", 1.0f);
                    else
                    {
                        preset.numericParams.emplace_back(pfx + "pfl", 0.0f);
                        preset.numericParams.emplace_back(pfx + "dm", 0.0f);
                    }
                }
            }

            if (const auto* routes = state.getProperty("routes", juce::var()).getArray())
            {
                for (const auto& r : *routes)
                {
                    if (!r.isObject())
                        continue;
                    const int c = static_cast<int>(r.getProperty("ch", -1));
                    const int o = static_cast<int>(r.getProperty("out", -1));
                    if (c < 0 || o < 0)
                        continue;
                    const std::string rPfx = "out." + std::to_string(o + 1) + ".send.ch." + std::to_string(c + 1) + ".";
                    if (r.hasProperty("enabled"))
                        preset.numericParams.emplace_back(rPfx + "enabled", static_cast<bool>(r["enabled"]) ? 1.0f : 0.0f);
                    if (r.hasProperty("gainDb"))
                        preset.numericParams.emplace_back(rPfx + "level", static_cast<float>(r["gainDb"]));
                    if (r.hasProperty("preFader"))
                        preset.numericParams.emplace_back(rPfx + "pre", static_cast<bool>(r["preFader"]) ? 1.0f : 0.0f);
                    if (r.hasProperty("pan"))
                        preset.numericParams.emplace_back(rPfx + "pan", static_cast<float>(r["pan"]));
                }
            }

            if (const auto* outputs = state.getProperty("outputs", juce::var()).getArray())
            {
                for (int o = 0; o < outputs->size(); ++o)
                {
                    const auto& ob = (*outputs)[o];
                    if (!ob.isObject())
                        continue;
                    const std::string oPfx = "out." + std::to_string(o + 1) + ".";
                    if (ob.hasProperty("faderDb"))
                        preset.numericParams.emplace_back(oPfx + "fader", static_cast<float>(ob["faderDb"]));
                    if (ob.hasProperty("mute"))
                        preset.numericParams.emplace_back(oPfx + "mute", static_cast<bool>(ob["mute"]) ? 1.0f : 0.0f);
                    if (ob.hasProperty("limiter"))
                        preset.numericParams.emplace_back(oPfx + "limiter.enabled", static_cast<bool>(ob["limiter"]) ? 1.0f : 0.0f);
                    if (ob.hasProperty("ceilingDb"))
                        preset.numericParams.emplace_back(oPfx + "limiter.ceiling", static_cast<float>(ob["ceilingDb"]));
                    if (ob.hasProperty("limiterReleaseMs"))
                        preset.numericParams.emplace_back(oPfx + "limiter.release", static_cast<float>(ob["limiterReleaseMs"]));
                }
            }

            if (state.hasProperty("pdcEnabled"))
                preset.numericParams.emplace_back("sys.pdc.enabled", static_cast<bool>(state["pdcEnabled"]) ? 1.0f : 0.0f);

            result.push_back(std::move(preset));
        }

        return result;
    }

    ScenesMigrationResult SessionMigrator::migrateScenesFile(const juce::File& scenesFile,
                                                             bool backupIfMissing)
    {
        ScenesMigrationResult res;
        if (!scenesFile.existsAsFile())
        {
            res.errorMessage = "scenes.json file does not exist: " + scenesFile.getFullPathName();
            return res;
        }

        const juce::var parsed = juce::JSON::parse(scenesFile);
        if (!parsed.isArray())
        {
            res.errorMessage = "scenes.json root is not a JSON array";
            return res;
        }

        const juce::File backup = scenesFile.getSiblingFile("scenes.v1.json");
        res.backupFile = backup;
        if (backupIfMissing && !backup.existsAsFile())
        {
            if (scenesFile.copyFileTo(backup))
                res.createdBackup = true;
        }

        res.presets = migrateScenesVar(parsed);
        res.success = true;
        return res;
    }

    bool SessionMigrator::importRoutingPresetFile(const juce::File& routeFile,
                                                  MigratedPreset& outPreset)
    {
        if (!routeFile.existsAsFile())
            return false;

        const juce::var rootVar = juce::JSON::parse(routeFile);
        if (!rootVar.isObject())
            return false;

        const auto* matrixArr = rootVar.getProperty("routingMatrix", juce::var()).getArray();
        if (matrixArr == nullptr)
            return false;

        const juce::String rawName = rootVar.getProperty("presetName", routeFile.getFileNameWithoutExtension()).toString();
        outPreset = {};
        outPreset.name = rawName.toStdString();
        outPreset.id = "route_" + sanitizePresetId(rawName, "routing");
        outPreset.scope = { RecallClass::Routing };
        outPreset.transitionMs = 0.0f;
        outPreset.sourceWasLegacy = true;

        for (const auto& cell : *matrixArr)
        {
            if (!cell.isObject())
                continue;
            const int ch = static_cast<int>(cell.getProperty("channelIdx", -1));
            const int out = static_cast<int>(cell.getProperty("outputIdx", -1));
            if (ch < 0 || out < 0)
                continue;

            const std::string rPfx = "out." + std::to_string(out + 1) + ".send.ch." + std::to_string(ch + 1) + ".";
            if (cell.hasProperty("enabled"))
                outPreset.numericParams.emplace_back(rPfx + "enabled", static_cast<bool>(cell["enabled"]) ? 1.0f : 0.0f);
            if (cell.hasProperty("sendGainDb"))
                outPreset.numericParams.emplace_back(rPfx + "level", static_cast<float>(cell["sendGainDb"]));
            if (cell.hasProperty("sendPan"))
                outPreset.numericParams.emplace_back(rPfx + "pan", static_cast<float>(cell["sendPan"]));
            if (cell.hasProperty("preFader"))
                outPreset.numericParams.emplace_back(rPfx + "pre", static_cast<bool>(cell["preFader"]) ? 1.0f : 0.0f);
            else
                outPreset.numericParams.emplace_back(rPfx + "pre", 0.0f);
        }

        return true;
    }

    bool SessionMigrator::applyMigratedPreset(AudioEngine& engine,
                                              const MigratedPreset& preset,
                                              ParamWriteSource source)
    {
        auto& store = engine.getParamStore();
        for (const auto& [id, val] : preset.numericParams)
        {
            store.setFloatById(id, val, source);
        }
        for (const auto& [id, strVal] : preset.stringParams)
        {
            store.setStringById(id, strVal, source);
        }
        return true;
    }
} // namespace dsd
