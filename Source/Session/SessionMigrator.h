#pragma once

#include "Audio/AudioEngine.h"
#include "Params/ParamTypes.h"
#include <juce_core/juce_core.h>
#include <string>
#include <utility>
#include <vector>

namespace dsd
{
    struct MigratedPreset
    {
        std::string id;
        std::string name;
        std::vector<RecallClass> scope;
        float transitionMs{3.0f};
        std::vector<std::pair<std::string, float>> numericParams;
        std::vector<std::pair<std::string, std::string>> stringParams;
        bool sourceWasLegacy{false};
        int legacySlot{-1};
    };

    struct ScenesMigrationResult
    {
        bool success{false};
        bool createdBackup{false};
        juce::File backupFile;
        std::vector<MigratedPreset> presets;
        juce::String errorMessage;
    };

    // Migrates v1.2 session, scenes.json, and .dsdroute artifacts into v2 structures
    // while preserving backward compatibility (COMPATIBILITY section 5, ARCH section 10).
    class SessionMigrator
    {
    public:
        static constexpr int kCurrentSessionSchema = 2;

        static int detectSessionSchemaVersion(const juce::var& rootVar) noexcept;

        // Migrates a parsed v1.2 session JSON object into a normalized v2 representation
        // (stamping schema=2 while preserving legacy keys needed for exact v1.2 load fidelity).
        static juce::var migrateSessionVarToSchema2(const juce::var& rootVar);

        // Migrates v1.2 scenes.json into v2 presets and backs up original scenes.json -> scenes.v1.json
        // in the same directory when backupIfMissing is true.
        static ScenesMigrationResult migrateScenesFile(const juce::File& scenesFile,
                                                       bool backupIfMissing = true);

        static std::vector<MigratedPreset> migrateScenesVar(const juce::var& scenesArray);

        // Parses a v1.2 .dsdroute preset file into a routing-only preset descriptor.
        static bool importRoutingPresetFile(const juce::File& routeFile,
                                            MigratedPreset& outPreset);

        // Applies any migrated preset (routing-only or full mix/processing) onto an engine via ParamStore.
        static bool applyMigratedPreset(AudioEngine& engine,
                                        const MigratedPreset& preset,
                                        ParamWriteSource source = ParamWriteSource::Session);
    };
} // namespace dsd
