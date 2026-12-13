#pragma once

#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include <juce_core/juce_core.h>

namespace dsd
{
    // Periodic session autosave and unclean-shutdown recovery manager (ARCH section 10).
    // Writes atomically via temp file + rename to avoid corrupt autosaves on crash/kill.
    class AutosaveManager
    {
    public:
        static constexpr int kDefaultIntervalMs = 30000;

        explicit AutosaveManager(const juce::File& directory = getDefaultDirectory());

        static juce::File getDefaultDirectory();

        const juce::File& getDirectory() const noexcept { return dir; }
        juce::File getAutosaveFile() const { return dir.getChildFile("autosave.dsd"); }
        juce::File getStagedRecoveryFile() const { return dir.getChildFile("recovery_pending.dsd"); }
        juce::File getSentinelFile() const { return dir.getChildFile("active.sentinel"); }
        juce::File getLogFile() const { return dir.getChildFile("autosave.log"); }

        // True when a previous run left active.sentinel alongside an autosave file.
        bool hasRecoverableAutosave() const;

        // Moves autosave.dsd -> recovery_pending.dsd so subsequent periodic saves cannot
        // overwrite the crashed session while the recovery prompt is displayed.
        bool stageRecoveryIfNeeded();
        bool hasStagedRecovery() const;

        // Restores recovery_pending.dsd into engine + devManager and removes recovery_pending.dsd.
        bool restoreStagedRecovery(AudioEngine& engine, AudioDeviceManager& devManager);
        void discardStagedRecovery();

        void markSessionStarted();
        void markCleanShutdown();
        bool saveAutosaveNow(const AudioEngine& engine, const AudioDeviceManager& devManager);
        void appendLog(const juce::String& message);

    private:
        juce::File dir;
    };
} // namespace dsd
