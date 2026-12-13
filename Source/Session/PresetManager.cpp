#include "Session/PresetManager.h"
#include "Audio/AudioEngine.h"
#include "Plugin/PluginManager.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace dsd
{
    namespace
    {
        std::string toLowerAscii(std::string s)
        {
            for (char& c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        std::string sanitizeFilenameId(const std::string& rawId)
        {
            std::string out;
            out.reserve(rawId.size());
            for (char c : rawId)
            {
                const unsigned char uc = static_cast<unsigned char>(c);
                if (std::isalnum(uc) || c == '.' || c == '-' || c == '_')
                    out.push_back(c);
                else
                    out.push_back('_');
            }
            return out.empty() ? "preset" : out;
        }

        bool isBuiltInModeId(const std::string& id) noexcept
        {
            return id == PresetManager::kModeSingingId
                || id == PresetManager::kModeChatId
                || id == PresetManager::kModeNarratorId
                || id == PresetManager::kModeRadioId;
        }

        const char* builtInModeDisplayName(const std::string& id) noexcept
        {
            if (id == PresetManager::kModeSingingId)  return "Singing";
            if (id == PresetManager::kModeChatId)     return "Chat";
            if (id == PresetManager::kModeNarratorId) return "Narrator";
            if (id == PresetManager::kModeRadioId)    return "Radio";
            return "Preset";
        }
    } // namespace

    PresetManager::PresetManager(AudioEngine& ownerEngine)
        : engine(ownerEngine)
    {
        channelRoles.fill(ChannelRole::None);
        channelRoles[0] = ChannelRole::MainMic; // CH 1 defaults to Main mic (SPEC_PRESET_SWITCHER 6)
        resetRecallSafesToDefaults();
        ensureBuiltInModes();
        engine.getParamStore().addListener(this);
    }

    PresetManager::~PresetManager()
    {
        engine.getParamStore().removeListener(this);
    }

    juce::File PresetManager::getDefaultLibraryDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("DSDMixer")
            .getChildFile("presets");
    }

    void PresetManager::setLibraryDirectory(const juce::File& dir)
    {
        std::lock_guard<std::mutex> lock(mutex);
        libraryDir = dir;
    }

    juce::File PresetManager::getLibraryDirectory() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return libraryDir;
    }

    bool PresetManager::writePresetFileAtomic(const PresetRecord& rec) const
    {
        if (libraryDir == juce::File{})
            return false;
        if (!libraryDir.isDirectory() && !libraryDir.createDirectory())
            return false;

        const juce::String fname = juce::String(sanitizeFilenameId(rec.id)) + ".json";
        const juce::File dst = libraryDir.getChildFile(fname);
        const juce::File tmp = libraryDir.getChildFile(fname + ".tmp");

        const juce::String payload = juce::JSON::toString(presetToVar(rec), true);
        if (!tmp.replaceWithText(payload))
            return false;

        if (!tmp.moveFileTo(dst))
        {
            tmp.deleteFile();
            return false;
        }
        return true;
    }

    bool PresetManager::initializeLibraryOnDisk(const juce::File& presetsDir,
                                              const juce::File& legacyScenesJson)
    {
        if (presetsDir == juce::File{})
            return false;
        if (!presetsDir.isDirectory() && !presetsDir.createDirectory())
            return false;

        {
            std::lock_guard<std::mutex> lock(mutex);
            libraryDir = presetsDir;
        }

        // Load existing .json presets on disk
        {
            std::lock_guard<std::mutex> lock(mutex);
            juce::Array<juce::File> files = presetsDir.findChildFiles(juce::File::findFiles, false, "*.json");
            for (const auto& f : files)
            {
                const auto parsed = juce::JSON::parse(f);
                if (auto rec = presetFromVar(parsed))
                {
                    rec->globalLibrary = true;
                    auto it = std::find_if(presets.begin(), presets.end(), [&](const PresetRecord& p)
                    {
                        return p.id == rec->id;
                    });
                    if (it != presets.end())
                        *it = *rec;
                    else
                        presets.push_back(std::move(*rec));
                }
            }
        }

        // Materialize all four built-in modes onto disk if missing
        static constexpr const char* kModeIds[] = {
            kModeSingingId, kModeChatId, kModeNarratorId, kModeRadioId
        };
        for (const char* modeId : kModeIds)
        {
            const juce::File modeFile = libraryDir.getChildFile(juce::String(sanitizeFilenameId(modeId)) + ".json");
            if (!modeFile.existsAsFile())
            {
                auto modeRec = findPresetById(modeId);
                if (!modeRec.has_value())
                    modeRec = makeFactoryBuiltInMode(modeId);
                modeRec->globalLibrary = true;
                saveOrUpdatePreset(*modeRec, true);
            }
        }

        // One-time v1.2 scenes.json migration (backs up scenes.v1.json)
        if (legacyScenesJson.existsAsFile())
        {
            const juce::File backup = legacyScenesJson.getSiblingFile("scenes.v1.json");
            if (!backup.existsAsFile())
                migrateLegacyScenesFile(legacyScenesJson, true, true);
        }

        return true;
    }

    void PresetManager::ensureBuiltInModes()
    {
        static constexpr const char* kModeIds[] = {
            kModeSingingId, kModeChatId, kModeNarratorId, kModeRadioId
        };

        std::lock_guard<std::mutex> lock(mutex);
        for (const char* id : kModeIds)
        {
            const bool exists = std::any_of(presets.begin(), presets.end(), [id](const PresetRecord& p)
            {
                return p.id == id;
            });
            if (!exists)
                presets.push_back(makeFactoryBuiltInMode(id));
        }
    }

    ScenesMigrationResult PresetManager::migrateLegacyScenesFile(const juce::File& scenesFile,
                                                                 bool backupIfMissing,
                                                                 bool saveToLibrary)
    {
        ScenesMigrationResult res = SessionMigrator::migrateScenesFile(scenesFile, backupIfMissing);
        if (!res.success)
            return res;

        for (const auto& mp : res.presets)
        {
            PresetRecord rec;
            rec.id = mp.id;
            rec.name = mp.name;
            rec.isBuiltInMode = false;
            rec.factoryModified = false;
            rec.globalLibrary = true;
            rec.sourceWasLegacy = mp.sourceWasLegacy;
            rec.legacySlot = mp.legacySlot;
            rec.fadeMs = static_cast<double>(mp.transitionMs);
            rec.scope.includeMix = false;
            rec.scope.includeProcessing = false;
            rec.scope.includeRouting = false;
            rec.scope.includeSystem = false;
            for (const RecallClass rc : mp.scope)
            {
                switch (rc)
                {
                    case RecallClass::Mix:        rec.scope.includeMix = true; break;
                    case RecallClass::Processing: rec.scope.includeProcessing = true; break;
                    case RecallClass::Routing:    rec.scope.includeRouting = true; break;
                    case RecallClass::System:     rec.scope.includeSystem = true; break;
                }
            }
            for (const auto& [k, v] : mp.numericParams)
                rec.numericParams[k] = v;
            for (const auto& [k, v] : mp.stringParams)
                rec.stringParams[k] = v;
            rec.updatedMs = juce::Time::currentTimeMillis();

            saveOrUpdatePreset(std::move(rec), saveToLibrary);
        }

        return res;
    }

    void PresetManager::setChannelRole(int ch0Based, ChannelRole role)
    {
        if (ch0Based < 0 || ch0Based >= kMaxRolesChannels)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        channelRoles[static_cast<size_t>(ch0Based)] = role;
    }

    ChannelRole PresetManager::getChannelRole(int ch0Based) const noexcept
    {
        if (ch0Based < 0 || ch0Based >= kMaxRolesChannels)
            return ChannelRole::None;
        std::lock_guard<std::mutex> lock(mutex);
        return channelRoles[static_cast<size_t>(ch0Based)];
    }

    void PresetManager::clearAllChannelRoles()
    {
        std::lock_guard<std::mutex> lock(mutex);
        channelRoles.fill(ChannelRole::None);
    }

    std::vector<int> PresetManager::getChannelsForRole(ChannelRole role) const
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<int> result;
        const int numCh = std::min(kMaxRolesChannels, engine.getChannelManager().getNumChannels());
        for (int i = 0; i < numCh; ++i)
        {
            if (channelRoles[static_cast<size_t>(i)] == role)
                result.push_back(i);
        }
        return result;
    }

    const char* PresetManager::roleToString(ChannelRole role) noexcept
    {
        switch (role)
        {
            case ChannelRole::MainMic: return "main_mic";
            case ChannelRole::Music:   return "music";
            case ChannelRole::Guest:   return "guest";
            case ChannelRole::Game:    return "game";
            case ChannelRole::None:
            default:                   return "none";
        }
    }

    ChannelRole PresetManager::roleFromString(const std::string& s) noexcept
    {
        const std::string low = toLowerAscii(s);
        if (low == "main_mic" || low == "main mic" || low == "mainmic") return ChannelRole::MainMic;
        if (low == "music") return ChannelRole::Music;
        if (low == "guest") return ChannelRole::Guest;
        if (low == "game")  return ChannelRole::Game;
        return ChannelRole::None;
    }

    void PresetManager::setChannelSafe(int ch1Based, bool safe)
    {
        if (ch1Based < 1 || ch1Based > kMaxRolesChannels)
            return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (safe)
                safeChannels.insert(ch1Based);
            else
                safeChannels.erase(ch1Based);
        }
        engine.getSnapshotEngine().getRecallSafe().setChannelSafe(ch1Based, safe);
    }

    bool PresetManager::isChannelSafe(int ch1Based) const
    {
        return engine.getSnapshotEngine().getRecallSafe().isChannelSafe(ch1Based);
    }

    void PresetManager::setParamSafe(const std::string& paramId, bool safe)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (safe)
                safeParamIds.insert(paramId);
            else
                safeParamIds.erase(paramId);
        }
        if (const auto idx = engine.getParamStore().findIndex(paramId))
            engine.getSnapshotEngine().getRecallSafe().setParamSafe(*idx, safe);
    }

    bool PresetManager::isParamSafe(const std::string& paramId) const
    {
        if (const auto idx = engine.getParamStore().findIndex(paramId))
            return engine.getSnapshotEngine().getRecallSafe().isParamSafe(*idx);
        std::lock_guard<std::mutex> lock(mutex);
        return safeParamIds.count(paramId) > 0;
    }

    std::vector<int> PresetManager::getSafeChannels() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<int> out(safeChannels.begin(), safeChannels.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    std::vector<std::string> PresetManager::getSafeParamIds() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<std::string> out(safeParamIds.begin(), safeParamIds.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    void PresetManager::resetRecallSafesToDefaults()
    {
        engine.getSnapshotEngine().registerDefaultSafes(engine.getParamStore());
        std::lock_guard<std::mutex> lock(mutex);
        safeChannels.clear();
        safeParamIds = {
            "mon.level",
            "mon.pfl_level",
            "mon.dim",
            "mon.dim_db",
            "mon.mute"
        };
    }

    std::unordered_map<std::string, float> PresetManager::buildFactoryRoleParams(const std::string& id) const
    {
        std::unordered_map<std::string, float> params;
        const int numCh = std::min(kMaxRolesChannels, engine.getChannelManager().getNumChannels());

        std::vector<int> mainMics;
        std::vector<int> musicChs;
        for (int c = 0; c < numCh; ++c)
        {
            if (channelRoles[static_cast<size_t>(c)] == ChannelRole::MainMic)
                mainMics.push_back(c);
            else if (channelRoles[static_cast<size_t>(c)] == ChannelRole::Music)
                musicChs.push_back(c);
        }

        uint32_t musicMask = 0;
        for (const int mc : musicChs)
        {
            if (mc >= 0 && mc < 31)
                musicMask |= (1u << static_cast<unsigned>(mc));
        }
        const int triggerCh = mainMics.empty() ? -1 : mainMics.front();

        const int streamOutNum = (engine.getOutputManager().getNumOutputs() >= 3) ? 3 : 1;
        const std::string streamPrefix = "out." + std::to_string(streamOutNum) + ".";

        if (id == kModeSingingId)
        {
            for (const int ch : mainMics)
            {
                const std::string p = "ch." + std::to_string(ch + 1) + ".";
                params[p + "hpf.on"] = 1.0f;
                params[p + "hpf.freq"] = 80.0f;
                params[p + "hpf.slope"] = 12.0f;
                params[p + "fader"] = 0.0f;
                params[p + "gate.threshold"] = -80.0f;
                params[p + "eq.hpf.on"] = 1.0f;
                params[p + "eq.hpf.freq"] = 80.0f;
                params[p + "eq.low.gain"] = 0.0f;
                params[p + "eq.mid1.gain"] = 0.0f;
                params[p + "eq.mid2.freq"] = 4000.0f;
                params[p + "eq.mid2.gain"] = 2.0f;
                params[p + "eq.high.freq"] = 12000.0f;
                params[p + "eq.high.gain"] = 2.0f;
                params[p + "comp.ratio"] = 3.0f;
                params[p + "comp.attack"] = 10.0f;
                params[p + "comp.release"] = 120.0f;
                params[p + "comp.threshold"] = -16.0f;
            }
            for (const int mc : musicChs)
                params["ch." + std::to_string(mc + 1) + ".fader"] = -6.0f;

            params["aux.1.fader"] = -14.0f;
            params["aux.1.mute"] = 0.0f;
            params["sys.duck.1.enabled"] = 0.0f;
            params["sys.duck.1.use_vad"] = 0.0f;
            params[streamPrefix + "limiter.enabled"] = 1.0f;
            params[streamPrefix + "limiter.ceiling"] = -1.0f;
            params["master.limiter.ceiling"] = -1.0f;
        }
        else if (id == kModeChatId)
        {
            for (const int ch : mainMics)
            {
                const std::string p = "ch." + std::to_string(ch + 1) + ".";
                params[p + "hpf.on"] = 1.0f;
                params[p + "hpf.freq"] = 100.0f;
                params[p + "hpf.slope"] = 18.0f;
                params[p + "fader"] = 0.0f;
                params[p + "gate.threshold"] = -46.0f;
                params[p + "eq.hpf.on"] = 1.0f;
                params[p + "eq.hpf.freq"] = 100.0f;
                params[p + "eq.low.gain"] = 0.0f;
                params[p + "eq.mid1.freq"] = 300.0f;
                params[p + "eq.mid1.gain"] = -2.0f;
                params[p + "eq.mid2.freq"] = 3000.0f;
                params[p + "eq.mid2.gain"] = 1.5f;
                params[p + "eq.high.gain"] = 0.0f;
                params[p + "comp.ratio"] = 4.0f;
                params[p + "comp.attack"] = 5.0f;
                params[p + "comp.release"] = 80.0f;
                params[p + "comp.threshold"] = -18.0f;
            }
            for (const int mc : musicChs)
                params["ch." + std::to_string(mc + 1) + ".fader"] = -18.0f;

            params["aux.1.mute"] = 1.0f;
            params["sys.duck.1.enabled"] = 1.0f;
            params["sys.duck.1.trigger"] = static_cast<float>(triggerCh);
            params["sys.duck.1.use_vad"] = 0.0f;
            params["sys.duck.1.target_mask"] = static_cast<float>(musicMask);
            params["sys.duck.1.threshold"] = -35.0f;
            params["sys.duck.1.depth"] = -12.0f;
            params["sys.duck.1.attack"] = 15.0f;
            params["sys.duck.1.hold"] = 250.0f;
            params["sys.duck.1.release"] = 500.0f;
            params[streamPrefix + "limiter.enabled"] = 1.0f;
            params[streamPrefix + "limiter.ceiling"] = -1.0f;
            params["master.limiter.ceiling"] = -1.0f;
        }
        else if (id == kModeNarratorId)
        {
            for (const int ch : mainMics)
            {
                const std::string p = "ch." + std::to_string(ch + 1) + ".";
                params[p + "hpf.on"] = 1.0f;
                params[p + "hpf.freq"] = 70.0f;
                params[p + "hpf.slope"] = 12.0f;
                params[p + "fader"] = 0.0f;
                params[p + "gate.threshold"] = -52.0f;
                params[p + "eq.hpf.on"] = 1.0f;
                params[p + "eq.hpf.freq"] = 70.0f;
                params[p + "eq.low.freq"] = 120.0f;
                params[p + "eq.low.gain"] = 1.5f;
                params[p + "eq.mid1.freq"] = 400.0f;
                params[p + "eq.mid1.gain"] = -1.5f;
                params[p + "eq.mid2.gain"] = 0.0f;
                params[p + "eq.high.gain"] = 0.0f;
                params[p + "comp.ratio"] = 2.5f;
                params[p + "comp.attack"] = 15.0f;
                params[p + "comp.release"] = 150.0f;
                params[p + "comp.threshold"] = -15.0f;
            }
            for (const int mc : musicChs)
                params["ch." + std::to_string(mc + 1) + ".fader"] = -24.0f;

            params["aux.1.fader"] = -24.0f;
            params["aux.1.mute"] = 0.0f;
            params["sys.duck.1.enabled"] = 1.0f;
            params["sys.duck.1.trigger"] = static_cast<float>(triggerCh);
            params["sys.duck.1.use_vad"] = 0.0f;
            params["sys.duck.1.target_mask"] = static_cast<float>(musicMask);
            params["sys.duck.1.threshold"] = -35.0f;
            params["sys.duck.1.depth"] = -15.0f;
            params["sys.duck.1.attack"] = 15.0f;
            params["sys.duck.1.hold"] = 250.0f;
            params["sys.duck.1.release"] = 500.0f;
            params[streamPrefix + "limiter.enabled"] = 1.0f;
            params[streamPrefix + "limiter.ceiling"] = -1.0f;
            params["master.limiter.ceiling"] = -1.0f;
        }
        else if (id == kModeRadioId)
        {
            for (const int ch : mainMics)
            {
                const std::string p = "ch." + std::to_string(ch + 1) + ".";
                params[p + "hpf.on"] = 1.0f;
                params[p + "hpf.freq"] = 120.0f;
                params[p + "hpf.slope"] = 18.0f;
                params[p + "fader"] = 2.0f;
                params[p + "gate.threshold"] = -44.0f;
                params[p + "eq.hpf.on"] = 1.0f;
                params[p + "eq.hpf.freq"] = 120.0f;
                params[p + "eq.low.freq"] = 150.0f;
                params[p + "eq.low.gain"] = 3.0f;
                params[p + "eq.mid1.freq"] = 600.0f;
                params[p + "eq.mid1.gain"] = -3.0f;
                params[p + "eq.mid2.freq"] = 3500.0f;
                params[p + "eq.mid2.gain"] = 3.0f;
                params[p + "eq.high.gain"] = 0.0f;
                params[p + "comp.ratio"] = 6.0f;
                params[p + "comp.attack"] = 2.0f;
                params[p + "comp.release"] = 60.0f;
                params[p + "comp.threshold"] = -22.0f;
            }
            for (const int mc : musicChs)
                params["ch." + std::to_string(mc + 1) + ".fader"] = -10.0f;

            params["aux.1.mute"] = 1.0f;
            params["sys.duck.1.enabled"] = 1.0f;
            params["sys.duck.1.trigger"] = static_cast<float>(triggerCh);
            params["sys.duck.1.use_vad"] = 0.0f;
            params["sys.duck.1.target_mask"] = static_cast<float>(musicMask);
            params["sys.duck.1.threshold"] = -35.0f;
            params["sys.duck.1.depth"] = -10.0f;
            params["sys.duck.1.attack"] = 10.0f;
            params["sys.duck.1.hold"] = 150.0f;
            params["sys.duck.1.release"] = 150.0f; // fast release per SPEC_PRESET_SWITCHER 6
            params[streamPrefix + "limiter.enabled"] = 1.0f;
            params[streamPrefix + "limiter.ceiling"] = -1.0f;
            params["master.limiter.ceiling"] = -1.0f;
        }

        return params;
    }

    PresetRecord PresetManager::makeFactoryBuiltInMode(const std::string& id) const
    {
        PresetRecord rec;
        rec.id = id;
        rec.name = builtInModeDisplayName(id);
        rec.isBuiltInMode = true;
        rec.factoryModified = false;
        rec.globalLibrary = true;
        rec.fadeMs = 3.0;
        rec.scope.includeMix = true;
        rec.scope.includeProcessing = true;
        rec.scope.includeRouting = (id == kModeRadioId);
        rec.scope.includeSystem = false;
        rec.numericParams = buildFactoryRoleParams(id);
        rec.updatedMs = juce::Time::currentTimeMillis();
        return rec;
    }

    std::vector<PresetRecord> PresetManager::listPresets() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return presets;
    }

    std::optional<PresetRecord> PresetManager::findPresetById(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& p : presets)
            if (p.id == id)
                return p;
        return std::nullopt;
    }

    std::optional<PresetRecord> PresetManager::findPresetByName(const std::string& name) const
    {
        const std::string target = toLowerAscii(name);
        std::lock_guard<std::mutex> lock(mutex);
        for (const auto& p : presets)
            if (toLowerAscii(p.name) == target)
                return p;
        return std::nullopt;
    }

    bool PresetManager::saveOrUpdatePreset(PresetRecord record, bool writeToLibraryIfGlobal)
    {
        if (record.id.empty())
            return false;
        if (isBuiltInModeId(record.id))
            record.isBuiltInMode = true;
        record.updatedMs = juce::Time::currentTimeMillis();

        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(presets.begin(), presets.end(), [&](const PresetRecord& p)
        {
            return p.id == record.id;
        });
        if (it != presets.end())
            *it = record;
        else
            presets.push_back(record);

        if (writeToLibraryIfGlobal && record.globalLibrary && libraryDir != juce::File{})
            writePresetFileAtomic(record);

        presetChangeEpoch.fetch_add(1, std::memory_order_release);
        return true;
    }

    bool PresetManager::captureCurrentAsPreset(const std::string& id,
                                               const std::string& name,
                                               const PresetScope& scope,
                                               double fadeMs,
                                               bool globalLibrary)
    {
        if (id.empty() || name.empty())
            return false;

        const auto& store = engine.getParamStore();
        PresetRecord rec;
        rec.id = id;
        rec.name = name;
        rec.isBuiltInMode = isBuiltInModeId(id);
        rec.factoryModified = rec.isBuiltInMode;
        rec.globalLibrary = globalLibrary || rec.isBuiltInMode;
        rec.fadeMs = std::clamp(fadeMs, 0.0, 10.0);
        rec.scope = scope;

        const size_t n = store.getNumParams();
        for (size_t i = 0; i < n; ++i)
        {
            const auto descOpt = store.getDescriptor(static_cast<uint32_t>(i));
            if (!descOpt.has_value())
                continue;
            const auto& desc = *descOpt;
            if (!scope.includesClass(desc.recallClass))
                continue;
            if (!scope.includesScope(desc.parsedId.scope, desc.parsedId.index1Based))
                continue;

            if (desc.type == ParamType::String)
                rec.stringParams[desc.id] = store.getStringById(desc.id);
            else
                rec.numericParams[desc.id] = store.getFloat(static_cast<uint32_t>(i));
        }

        // Capture third-party plugin state chunks (best-effort per SPEC_PRESET_SWITCHER 3)
        if (scope.includeProcessing)
        {
            const auto& chMgr = engine.getChannelManager();
            for (int c = 0; c < chMgr.getNumChannels(); ++c)
            {
                if (!scope.includesScope(ParamScope::Ch, c + 1))
                    continue;
                const auto* ch = chMgr.getChannel(c);
                if (ch == nullptr)
                    continue;
                const auto& rack = ch->getPluginRack();
                for (int s = 0; s < rack.getNumPlugins(); ++s)
                {
                    const auto* slot = rack.getSlot(s);
                    if (slot != nullptr && slot->instance != nullptr)
                    {
                        const auto desc = slot->instance->getPluginDescription();
                        if (desc.pluginFormatName != "DSD Built-in")
                        {
                            juce::MemoryBlock mb;
                            slot->instance->getStateInformation(mb);
                            PresetPluginChunk chunk;
                            chunk.channel0Based = c;
                            chunk.slot0Based = s;
                            chunk.pluginIdentifier = desc.fileOrIdentifier.toStdString();
                            chunk.base64State = mb.toBase64Encoding().toStdString();
                            chunk.bypassed = slot->bypassed.load(std::memory_order_relaxed);
                            rec.pluginChunks.push_back(std::move(chunk));
                        }
                    }
                }
            }
        }

        const bool ok = saveOrUpdatePreset(std::move(rec), true);
        if (ok)
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (activePresetId == id)
            {
                activeModifiedFlag.store(false, std::memory_order_release);
                activeBaselineValues.clear();
                for (size_t i = 0; i < n; ++i)
                {
                    const auto descOpt = store.getDescriptor(static_cast<uint32_t>(i));
                    if (descOpt.has_value() && descOpt->type != ParamType::String)
                        activeBaselineValues[descOpt->index] = store.getFloat(descOpt->index);
                }
            }
        }
        return ok;
    }

    bool PresetManager::deleteUserPreset(const std::string& id)
    {
        if (isBuiltInModeId(id))
            return false; // built-in modes cannot be deleted

        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(presets.begin(), presets.end(), [&](const PresetRecord& p)
        {
            return p.id == id;
        });
        if (it == presets.end())
            return false;

        if (libraryDir != juce::File{})
        {
            const juce::File f = libraryDir.getChildFile(juce::String(sanitizeFilenameId(id)) + ".json");
            f.deleteFile();
        }
        presets.erase(it);
        if (activePresetId == id)
        {
            activePresetId.clear();
            activePresetName.clear();
            activeBaselineValues.clear();
            activeModifiedFlag.store(false, std::memory_order_release);
        }
        presetChangeEpoch.fetch_add(1, std::memory_order_release);
        return true;
    }

    bool PresetManager::resetBuiltInModeToFactory(const std::string& id)
    {
        if (!isBuiltInModeId(id))
            return false;

        std::lock_guard<std::mutex> lock(mutex);
        PresetRecord fresh = makeFactoryBuiltInMode(id);
        auto it = std::find_if(presets.begin(), presets.end(), [&](const PresetRecord& p)
        {
            return p.id == id;
        });
        if (it != presets.end())
            *it = fresh;
        else
            presets.push_back(fresh);

        if (libraryDir != juce::File{})
            writePresetFileAtomic(fresh);
        return true;
    }

    void PresetManager::resolveEffectiveParams(const PresetRecord& rec,
                                               std::unordered_map<std::string, float>& outNumeric,
                                               std::unordered_map<std::string, std::string>& outStrings) const
    {
        if (rec.isBuiltInMode && !rec.factoryModified)
            outNumeric = buildFactoryRoleParams(rec.id);
        else
            outNumeric = rec.numericParams;

        outStrings = rec.stringParams;
    }

    std::unique_ptr<CompiledSnapshot> PresetManager::compilePresetById(const std::string& id) const
    {
        std::optional<PresetRecord> recOpt;
        std::unordered_map<std::string, float> numParams;
        std::unordered_map<std::string, std::string> strParams;
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto& p : presets)
            {
                if (p.id == id)
                {
                    recOpt = p;
                    resolveEffectiveParams(p, numParams, strParams);
                    break;
                }
            }
        }
        if (!recOpt.has_value())
            return nullptr;

        PresetDefinition def;
        def.id = recOpt->id;
        def.name = recOpt->name;
        def.fadeMs = recOpt->fadeMs;
        def.scope = recOpt->scope;

        const auto& store = engine.getParamStore();
        for (const auto& [paramId, targetVal] : numParams)
            SnapshotEngine::appendEntryById(def, store, paramId, targetVal);

        return engine.getSnapshotEngine().compile(def, store);
    }

    void PresetManager::applyBestEffortNonRtState(const PresetRecord& rec,
                                                  const std::unordered_map<std::string, std::string>& resolvedStrings)
    {
        auto& store = engine.getParamStore();
        for (const auto& [sid, sval] : resolvedStrings)
        {
            if (rec.scope.includeSystem)
                store.setStringById(sid, sval, ParamWriteSource::Snapshot);
        }

        if (rec.scope.includeProcessing && !rec.pluginChunks.empty())
        {
            auto& chMgr = engine.getChannelManager();
            const auto& rs = engine.getSnapshotEngine().getRecallSafe();
            for (const auto& chunk : rec.pluginChunks)
            {
                if (rs.isChannelSafe(chunk.channel0Based + 1))
                    continue;
                if (auto* ch = chMgr.getChannel(chunk.channel0Based))
                {
                    auto& rack = ch->getPluginRack();
                    if (auto* slot = rack.getSlot(chunk.slot0Based))
                    {
                        if (slot->instance != nullptr
                            && slot->instance->getPluginDescription().fileOrIdentifier.toStdString() == chunk.pluginIdentifier)
                        {
                            juce::MemoryBlock mb;
                            if (mb.fromBase64Encoding(chunk.base64State))
                                slot->instance->setStateInformation(mb.getData(), static_cast<int>(mb.getSize()));
                            rack.setBypassById(slot->instanceId, chunk.bypassed);
                        }
                    }
                }
            }
        }
    }

    bool PresetManager::recallPresetById(const std::string& id,
                                         uint32_t clientId,
                                         uint64_t sequence,
                                         ParamWriteSource source,
                                         std::optional<double> transitionMsOverride,
                                         uint64_t* outAckToken,
                                         bool applySynchronouslyIfOffline)
    {
        PresetRecord recCopy;
        std::unordered_map<std::string, float> numParams;
        std::unordered_map<std::string, std::string> strParams;
        bool found = false;

        {
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto& p : presets)
            {
                if (p.id == id)
                {
                    recCopy = p;
                    resolveEffectiveParams(p, numParams, strParams);
                    found = true;
                    break;
                }
            }
        }

        if (!found)
            return false;

        PresetDefinition def;
        def.id = recCopy.id;
        def.name = recCopy.name;
        def.fadeMs = (transitionMsOverride.has_value() && *transitionMsOverride >= 0.0)
                         ? *transitionMsOverride
                         : recCopy.fadeMs;
        def.scope = recCopy.scope;

        auto& store = engine.getParamStore();
        for (const auto& [paramId, targetVal] : numParams)
            SnapshotEngine::appendEntryById(def, store, paramId, targetVal);

        auto compiled = engine.getSnapshotEngine().compile(def, store);
        if (compiled == nullptr)
            return false;

        std::unordered_map<uint32_t, float> newBaseline;
        const auto& rs = engine.getSnapshotEngine().getRecallSafe();

        UndoStep undoStep;
        const bool recordUndo = !engine.getUndoManager().isSuppressed();
        if (recordUndo)
        {
            undoStep.label = "Recall " + recCopy.name;
            undoStep.timestampMs = juce::Time::currentTimeMillis();
            undoStep.hasPresetMetadata = true;
            {
                std::lock_guard<std::mutex> lock(mutex);
                undoStep.oldPresetId = activePresetId;
                undoStep.oldPresetName = activePresetName;
                undoStep.oldModified = activeModifiedFlag.load(std::memory_order_relaxed);
            }
            undoStep.newPresetId = recCopy.id;
            undoStep.newPresetName = recCopy.name;
            undoStep.newModified = false;
            undoStep.paramDeltas.reserve(compiled->entries.size());
        }

        for (const auto& e : compiled->entries)
        {
            if (rs.isParamSafe(e.paramIndex))
                continue;
            if (e.scope == ParamScope::Ch && e.scopeIndex1Based >= 1
                && rs.isChannelSafe(static_cast<int>(e.scopeIndex1Based)))
                continue;
            newBaseline[e.paramIndex] = e.targetValue;
            if (recordUndo)
            {
                const float curVal = store.getFloat(e.paramIndex);
                if (std::abs(curVal - e.targetValue) > 1.0e-6f)
                    undoStep.paramDeltas.push_back(UndoParamDelta{ e.paramIndex, curVal, e.targetValue });
            }
        }
        if (recordUndo)
        {
            for (const auto& [sid, newStr] : strParams)
            {
                const auto curStr = store.getStringById(sid);
                if (curStr != newStr)
                    undoStep.stringDeltas.push_back(UndoStringDelta{ sid, curStr, newStr });
            }
        }

        const int64_t tStartTicks = juce::Time::getHighResolutionTicks();
        uint64_t ackToken = 0;
        if (!engine.getSnapshotEngine().enqueueSnapshot(std::move(compiled), clientId, sequence, source, &ackToken))
            return false;

        if (outAckToken != nullptr)
            *outAckToken = ackToken;

        if (applySynchronouslyIfOffline && !engine.isAudioCallbackActive())
        {
            engine.getSnapshotEngine().applyAtBlockStart(
                engine, DEFAULT_BUFFER_SIZE, engine.getProcessedSampleCount(), tStartTicks);
            engine.getSnapshotEngine().drainEventsNonRt();
        }

        applyBestEffortNonRtState(recCopy, strParams);

        {
            std::lock_guard<std::mutex> lock(mutex);
            activePresetId = recCopy.id;
            activePresetName = recCopy.name;
            activePresetScope = recCopy.scope;
            activeBaselineValues = std::move(newBaseline);
            activeModifiedFlag.store(false, std::memory_order_release);
        }
        if (recordUndo)
            engine.getUndoManager().recordStep(std::move(undoStep));
        presetChangeEpoch.fetch_add(1, std::memory_order_release);
        return true;
    }

    void PresetManager::restoreActiveMetadataForUndo(const std::string& id, const std::string& name, bool modified)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            activePresetId = id;
            activePresetName = name;
            activeModifiedFlag.store(modified, std::memory_order_release);
        }
        presetChangeEpoch.fetch_add(1, std::memory_order_release);
    }

    bool PresetManager::recallPresetByName(const std::string& name,
                                           uint32_t clientId,
                                           uint64_t sequence,
                                           ParamWriteSource source,
                                           std::optional<double> transitionMsOverride,
                                           uint64_t* outAckToken,
                                           bool applySynchronouslyIfOffline)
    {
        const auto recOpt = findPresetByName(name);
        if (!recOpt.has_value())
            return false;
        return recallPresetById(recOpt->id, clientId, sequence, source, transitionMsOverride, outAckToken, applySynchronouslyIfOffline);
    }

    std::string PresetManager::getActivePresetId() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return activePresetId;
    }

    std::string PresetManager::getActivePresetName() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        return activePresetName;
    }

    bool PresetManager::isActivePresetModified() const
    {
        if (activeModifiedFlag.load(std::memory_order_acquire))
            return true;

        std::lock_guard<std::mutex> lock(mutex);
        if (activePresetId.empty())
            return false;

        const auto& store = engine.getParamStore();
        for (const auto& [paramIdx, baseVal] : activeBaselineValues)
        {
            const auto src = store.getLastSource(paramIdx);
            if (src == ParamWriteSource::Snapshot || src == ParamWriteSource::Session)
                continue;
            if (std::abs(store.getFloat(paramIdx) - baseVal) > 1.0e-3f)
                return true;
        }
        return false;
    }

    void PresetManager::clearActiveModifiedFlag()
    {
        activeModifiedFlag.store(false, std::memory_order_release);
    }

    void PresetManager::onParamsChanged(const std::vector<ParamChangeEvent>& changes)
    {
        if (changes.empty())
            return;

        std::string curId;
        PresetScope curScope;
        {
            std::lock_guard<std::mutex> lock(mutex);
            curId = activePresetId;
            curScope = activePresetScope;
        }
        if (curId.empty())
            return;

        const auto& store = engine.getParamStore();
        const auto& rs = engine.getSnapshotEngine().getRecallSafe();

        for (const auto& ev : changes)
        {
            if (ev.source == ParamWriteSource::Snapshot || ev.source == ParamWriteSource::Session)
                continue;
            if (rs.isParamSafe(ev.index))
                continue;
            const auto rc = store.getRecallClassFast(ev.index);
            const auto sc = store.getScopeFast(ev.index);
            const int ch1 = store.getScopeIndex1BasedFast(ev.index);
            if (sc == ParamScope::Ch && ch1 >= 1 && rs.isChannelSafe(ch1))
                continue;
            if (!curScope.includesClass(rc) || !curScope.includesScope(sc, ch1))
                continue;

            activeModifiedFlag.store(true, std::memory_order_release);
            return;
        }
    }

    juce::var PresetManager::presetToVar(const PresetRecord& rec)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("schema", 1);
        o->setProperty("id", juce::String(rec.id));
        o->setProperty("name", juce::String(rec.name));
        o->setProperty("isBuiltInMode", rec.isBuiltInMode);
        o->setProperty("factoryModified", rec.factoryModified);
        o->setProperty("globalLibrary", rec.globalLibrary);
        o->setProperty("sourceWasLegacy", rec.sourceWasLegacy);
        o->setProperty("legacySlot", rec.legacySlot);
        o->setProperty("fadeMs", rec.fadeMs);
        o->setProperty("updatedMs", rec.updatedMs);

        auto* sc = new juce::DynamicObject();
        sc->setProperty("mix", rec.scope.includeMix);
        sc->setProperty("processing", rec.scope.includeProcessing);
        sc->setProperty("routing", rec.scope.includeRouting);
        sc->setProperty("system", rec.scope.includeSystem);
        sc->setProperty("channelMask", juce::String::toHexString(static_cast<juce::int64>(rec.scope.channelMask)));
        o->setProperty("scope", juce::var(sc));

        auto* np = new juce::DynamicObject();
        std::vector<std::string> numKeys;
        numKeys.reserve(rec.numericParams.size());
        for (const auto& [k, _] : rec.numericParams)
            numKeys.push_back(k);
        std::sort(numKeys.begin(), numKeys.end());
        for (const auto& k : numKeys)
            np->setProperty(juce::String(k), rec.numericParams.at(k));
        o->setProperty("params", juce::var(np));

        auto* sp = new juce::DynamicObject();
        for (const auto& [k, v] : rec.stringParams)
            sp->setProperty(juce::String(k), juce::String(v));
        o->setProperty("strings", juce::var(sp));

        juce::Array<juce::var> chunks;
        for (const auto& c : rec.pluginChunks)
        {
            auto* co = new juce::DynamicObject();
            co->setProperty("ch", c.channel0Based);
            co->setProperty("slot", c.slot0Based);
            co->setProperty("id", juce::String(c.pluginIdentifier));
            co->setProperty("state", juce::String(c.base64State));
            co->setProperty("bypassed", c.bypassed);
            chunks.add(juce::var(co));
        }
        o->setProperty("pluginChunks", chunks);
        return juce::var(o);
    }

    std::optional<PresetRecord> PresetManager::presetFromVar(const juce::var& v)
    {
        if (!v.isObject())
            return std::nullopt;

        const auto idStr = v.getProperty("id", "").toString().toStdString();
        if (idStr.empty())
            return std::nullopt;

        PresetRecord rec;
        rec.id = idStr;
        rec.name = v.getProperty("name", juce::String(idStr)).toString().toStdString();
        rec.isBuiltInMode = static_cast<bool>(v.getProperty("isBuiltInMode", false));
        rec.factoryModified = static_cast<bool>(v.getProperty("factoryModified", false));
        rec.globalLibrary = static_cast<bool>(v.getProperty("globalLibrary", false));
        rec.sourceWasLegacy = static_cast<bool>(v.getProperty("sourceWasLegacy", false));
        rec.legacySlot = static_cast<int>(v.getProperty("legacySlot", -1));
        rec.fadeMs = static_cast<double>(v.getProperty("fadeMs", 3.0));
        rec.updatedMs = static_cast<juce::int64>(v.getProperty("updatedMs", 0));

        const juce::var sc = v.getProperty("scope", juce::var());
        if (sc.isObject())
        {
            rec.scope.includeMix = static_cast<bool>(sc.getProperty("mix", true));
            rec.scope.includeProcessing = static_cast<bool>(sc.getProperty("processing", true));
            rec.scope.includeRouting = static_cast<bool>(sc.getProperty("routing", true));
            rec.scope.includeSystem = static_cast<bool>(sc.getProperty("system", false));
            const juce::String hexMask = sc.getProperty("channelMask", "ffffffffffffffff").toString();
            rec.scope.channelMask = static_cast<uint64_t>(hexMask.getHexValue64());
        }

        if (const auto* np = v.getProperty("params", juce::var()).getDynamicObject())
        {
            for (const auto& prop : np->getProperties())
                rec.numericParams[prop.name.toString().toStdString()] = static_cast<float>(prop.value);
        }

        if (const auto* sp = v.getProperty("strings", juce::var()).getDynamicObject())
        {
            for (const auto& prop : sp->getProperties())
                rec.stringParams[prop.name.toString().toStdString()] = prop.value.toString().toStdString();
        }

        if (const auto* chunks = v.getProperty("pluginChunks", juce::var()).getArray())
        {
            for (const auto& c : *chunks)
            {
                if (!c.isObject())
                    continue;
                PresetPluginChunk pc;
                pc.channel0Based = static_cast<int>(c.getProperty("ch", 0));
                pc.slot0Based = static_cast<int>(c.getProperty("slot", 0));
                pc.pluginIdentifier = c.getProperty("id", "").toString().toStdString();
                pc.base64State = c.getProperty("state", "").toString().toStdString();
                pc.bypassed = static_cast<bool>(c.getProperty("bypassed", false));
                rec.pluginChunks.push_back(std::move(pc));
            }
        }

        return rec;
    }

    juce::var PresetManager::exportSessionPresetsToVar() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        juce::Array<juce::var> arr;
        for (const auto& p : presets)
        {
            if (!p.globalLibrary || p.isBuiltInMode)
                arr.add(presetToVar(p));
        }
        return arr;
    }

    void PresetManager::importSessionPresetsFromVar(const juce::var& v)
    {
        const auto* arr = v.getArray();
        if (arr == nullptr)
            return;

        for (const auto& item : *arr)
        {
            if (auto rec = presetFromVar(item))
                saveOrUpdatePreset(std::move(*rec), false);
        }
        ensureBuiltInModes();
    }

    juce::var PresetManager::exportRecallSafeToVar() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto* o = new juce::DynamicObject();
        juce::Array<juce::var> chArr;
        for (const int ch : safeChannels)
            chArr.add(ch);
        o->setProperty("channels", chArr);

        juce::Array<juce::var> pArr;
        for (const auto& pid : safeParamIds)
            pArr.add(juce::String(pid));
        o->setProperty("params", pArr);
        return juce::var(o);
    }

    void PresetManager::importRecallSafeFromVar(const juce::var& v)
    {
        if (!v.isObject())
            return;

        auto& rs = engine.getSnapshotEngine().getRecallSafe();
        rs.clearAll();
        {
            std::lock_guard<std::mutex> lock(mutex);
            safeChannels.clear();
            safeParamIds.clear();
        }

        if (const auto* chArr = v.getProperty("channels", juce::var()).getArray())
        {
            for (const auto& item : *chArr)
                setChannelSafe(static_cast<int>(item), true);
        }
        if (const auto* pArr = v.getProperty("params", juce::var()).getArray())
        {
            for (const auto& item : *pArr)
                setParamSafe(item.toString().toStdString(), true);
        }
    }

    juce::var PresetManager::exportChannelRolesToVar() const
    {
        std::lock_guard<std::mutex> lock(mutex);
        juce::Array<juce::var> arr;
        for (int i = 0; i < kMaxRolesChannels; ++i)
            arr.add(juce::String(roleToString(channelRoles[static_cast<size_t>(i)])));
        return arr;
    }

    void PresetManager::importChannelRolesFromVar(const juce::var& v)
    {
        const auto* arr = v.getArray();
        if (arr == nullptr)
            return;
        std::lock_guard<std::mutex> lock(mutex);
        channelRoles.fill(ChannelRole::None);
        for (int i = 0; i < arr->size() && i < kMaxRolesChannels; ++i)
            channelRoles[static_cast<size_t>(i)] = roleFromString((*arr)[i].toString().toStdString());
    }
} // namespace dsd
