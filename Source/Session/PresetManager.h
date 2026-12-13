#pragma once

#include "Params/ParamStore.h"
#include "Params/SnapshotEngine.h"
#include "Session/SessionMigrator.h"
#include <juce_core/juce_core.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dsd
{
    class AudioEngine;

    enum class ChannelRole : uint8_t
    {
        None = 0,
        MainMic,
        Music,
        Guest,
        Game
    };

    struct PresetPluginChunk
    {
        int channel0Based{0};
        int slot0Based{0};
        std::string pluginIdentifier;
        std::string base64State;
        bool bypassed{false};
    };

    struct PresetRecord
    {
        std::string id;
        std::string name;
        bool isBuiltInMode{false};
        bool factoryModified{false};
        bool globalLibrary{false};
        bool sourceWasLegacy{false};
        int legacySlot{-1};
        double fadeMs{3.0};
        PresetScope scope{};
        std::unordered_map<std::string, float> numericParams;
        std::unordered_map<std::string, std::string> stringParams;
        std::vector<PresetPluginChunk> pluginChunks;
        juce::int64 updatedMs{0};
    };

    // High-level preset library, channel roles, recall-safe state, built-in modes,
    // modified tracking (PR-7), and v1.2 scenes.json migration (SPEC_PRESET_SWITCHER 3..6).
    class PresetManager : public ParamStore::Listener
    {
    public:
        static constexpr int kMaxRolesChannels = 64;
        static constexpr const char* kModeSingingId  = "mode.singing";
        static constexpr const char* kModeChatId     = "mode.chat";
        static constexpr const char* kModeNarratorId = "mode.narrator";
        static constexpr const char* kModeRadioId    = "mode.radio";

        explicit PresetManager(AudioEngine& ownerEngine);
        ~PresetManager() override;

        PresetManager(const PresetManager&) = delete;
        PresetManager& operator=(const PresetManager&) = delete;

        // First-start and disk global library (%APPDATA%\DSDMixer\presets\)
        static juce::File getDefaultLibraryDirectory();
        void setLibraryDirectory(const juce::File& dir);
        juce::File getLibraryDirectory() const;

        bool initializeLibraryOnDisk(const juce::File& presetsDir,
                                     const juce::File& legacyScenesJson = {});
        void ensureBuiltInModes();
        ScenesMigrationResult migrateLegacyScenesFile(const juce::File& scenesFile,
                                                      bool backupIfMissing = true,
                                                      bool saveToLibrary = true);

        // Per-session channel roles (SPEC_PRESET_SWITCHER 6)
        void setChannelRole(int ch0Based, ChannelRole role);
        ChannelRole getChannelRole(int ch0Based) const noexcept;
        void clearAllChannelRoles();
        std::vector<int> getChannelsForRole(ChannelRole role) const;
        static const char* roleToString(ChannelRole role) noexcept;
        static ChannelRole roleFromString(const std::string& s) noexcept;

        // Recall-safe configuration synced cleanly to SnapshotEngine (SPEC_PRESET_SWITCHER 5)
        void setChannelSafe(int ch1Based, bool safe);
        bool isChannelSafe(int ch1Based) const;
        void setParamSafe(const std::string& paramId, bool safe);
        bool isParamSafe(const std::string& paramId) const;
        std::vector<int> getSafeChannels() const;
        std::vector<std::string> getSafeParamIds() const;
        void resetRecallSafesToDefaults();

        // Preset CRUD
        std::vector<PresetRecord> listPresets() const;
        std::optional<PresetRecord> findPresetById(const std::string& id) const;
        std::optional<PresetRecord> findPresetByName(const std::string& name) const;
        bool saveOrUpdatePreset(PresetRecord record, bool writeToLibraryIfGlobal = true);
        bool captureCurrentAsPreset(const std::string& id,
                                    const std::string& name,
                                    const PresetScope& scope,
                                    double fadeMs = 3.0,
                                    bool globalLibrary = false);
        bool deleteUserPreset(const std::string& id);
        bool resetBuiltInModeToFactory(const std::string& id);

        // Compile + lock-free enqueue through SnapshotEngine
        std::unique_ptr<CompiledSnapshot> compilePresetById(const std::string& id) const;
        bool recallPresetById(const std::string& id,
                              uint32_t clientId = 0,
                              uint64_t sequence = 0,
                              ParamWriteSource source = ParamWriteSource::Snapshot,
                              std::optional<double> transitionMsOverride = std::nullopt,
                              uint64_t* outAckToken = nullptr,
                              bool applySynchronouslyIfOffline = false);
        bool recallPresetByName(const std::string& name,
                                uint32_t clientId = 0,
                                uint64_t sequence = 0,
                                ParamWriteSource source = ParamWriteSource::Snapshot,
                                std::optional<double> transitionMsOverride = std::nullopt,
                                uint64_t* outAckToken = nullptr,
                                bool applySynchronouslyIfOffline = false);

        // Active / modified state (PR-7)
        std::string getActivePresetId() const;
        std::string getActivePresetName() const;
        bool isActivePresetModified() const;
        void clearActiveModifiedFlag();
        void restoreActiveMetadataForUndo(const std::string& id, const std::string& name, bool modified);
        uint64_t getPresetChangeEpoch() const noexcept { return presetChangeEpoch.load(std::memory_order_acquire); }

        // Session schema 2 persistence
        juce::var exportSessionPresetsToVar() const;
        void importSessionPresetsFromVar(const juce::var& v);
        juce::var exportRecallSafeToVar() const;
        void importRecallSafeFromVar(const juce::var& v);
        juce::var exportChannelRolesToVar() const;
        void importChannelRolesFromVar(const juce::var& v);

        // Serialization helpers
        static juce::var presetToVar(const PresetRecord& rec);
        static std::optional<PresetRecord> presetFromVar(const juce::var& v);

        // ParamStore::Listener (tracks post-recall tweaks -> PR-7 modified dot)
        void onParamsChanged(const std::vector<ParamChangeEvent>& changes) override;

    private:
        PresetRecord makeFactoryBuiltInMode(const std::string& id) const;
        std::unordered_map<std::string, float> buildFactoryRoleParams(const std::string& id) const;
        void resolveEffectiveParams(const PresetRecord& rec,
                                    std::unordered_map<std::string, float>& outNumeric,
                                    std::unordered_map<std::string, std::string>& outStrings) const;
        void applyBestEffortNonRtState(const PresetRecord& rec,
                                       const std::unordered_map<std::string, std::string>& resolvedStrings);
        bool writePresetFileAtomic(const PresetRecord& rec) const;

        AudioEngine& engine;
        mutable std::mutex mutex;
        juce::File libraryDir;
        std::vector<PresetRecord> presets;
        std::array<ChannelRole, kMaxRolesChannels> channelRoles{};

        std::unordered_set<int> safeChannels;
        std::unordered_set<std::string> safeParamIds;

        std::string activePresetId;
        std::string activePresetName;
        PresetScope activePresetScope{};
        std::atomic<bool> activeModifiedFlag{false};
        std::atomic<uint64_t> presetChangeEpoch{0};
        std::unordered_map<uint32_t, float> activeBaselineValues;
    };
} // namespace dsd
