#include "Session/AutosaveManager.h"
#include "Session/SessionManager.h"

namespace dsd
{
    AutosaveManager::AutosaveManager(const juce::File& directory)
        : dir(directory.getFullPathName().isNotEmpty() ? directory : getDefaultDirectory())
    {
    }

    juce::File AutosaveManager::getDefaultDirectory()
    {
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("DSDMixer")
            .getChildFile("autosave");
    }

    void AutosaveManager::appendLog(const juce::String& message)
    {
        dir.createDirectory();
        const juce::String line = juce::Time::getCurrentTime().toISO8601(true) + " " + message + "\n";
        getLogFile().appendText(line);
    }

    bool AutosaveManager::hasRecoverableAutosave() const
    {
        return getSentinelFile().existsAsFile()
            && (getAutosaveFile().existsAsFile() || getStagedRecoveryFile().existsAsFile());
    }

    bool AutosaveManager::stageRecoveryIfNeeded()
    {
        if (getStagedRecoveryFile().existsAsFile())
        {
            appendLog("[Autosave] Recovery offered (existing staged recovery)");
            return true;
        }

        if (!getSentinelFile().existsAsFile() || !getAutosaveFile().existsAsFile())
            return false;

        dir.createDirectory();
        if (getAutosaveFile().moveFileTo(getStagedRecoveryFile()))
        {
            appendLog("[Autosave] Recovery offered from unclean shutdown");
            return true;
        }

        return false;
    }

    bool AutosaveManager::hasStagedRecovery() const
    {
        return getStagedRecoveryFile().existsAsFile();
    }

    bool AutosaveManager::restoreStagedRecovery(AudioEngine& engine, AudioDeviceManager& devManager)
    {
        const juce::File staged = getStagedRecoveryFile();
        if (!staged.existsAsFile())
            return false;

        const bool loaded = SessionManager::loadSessionFromFile(staged, engine, devManager);
        staged.deleteFile();
        appendLog(loaded ? "[Autosave] Restored autosaved session"
                         : "[Autosave] Failed to parse staged autosave");
        return loaded;
    }

    void AutosaveManager::discardStagedRecovery()
    {
        getStagedRecoveryFile().deleteFile();
        appendLog("[Autosave] User discarded staged autosave");
    }

    void AutosaveManager::markSessionStarted()
    {
        dir.createDirectory();
        const juce::String body = "started=" + juce::Time::getCurrentTime().toISO8601(true) + "\n";
        const juce::File tmp = dir.getChildFile("active.sentinel.tmp");
        if (tmp.replaceWithText(body))
        {
            const juce::File sentinel = getSentinelFile();
            sentinel.deleteFile();
            if (!tmp.moveFileTo(sentinel))
                sentinel.replaceWithText(body);
        }
        else
        {
            getSentinelFile().replaceWithText(body);
        }
    }

    void AutosaveManager::markCleanShutdown()
    {
        getSentinelFile().deleteFile();
        getStagedRecoveryFile().deleteFile();
        appendLog("[Autosave] Clean shutdown");
    }

    bool AutosaveManager::saveAutosaveNow(const AudioEngine& engine, const AudioDeviceManager& devManager)
    {
        if (!dir.createDirectory())
            return false;

        const juce::File tmp = dir.getChildFile("autosave.dsd.tmp");
        const juce::File target = getAutosaveFile();
        if (!SessionManager::saveSessionToFile(tmp, engine, devManager))
        {
            tmp.deleteFile();
            return false;
        }

        if (target.existsAsFile())
            target.deleteFile();
        if (!tmp.moveFileTo(target))
        {
            const bool copied = tmp.copyFileTo(target);
            tmp.deleteFile();
            return copied;
        }
        return true;
    }
} // namespace dsd
