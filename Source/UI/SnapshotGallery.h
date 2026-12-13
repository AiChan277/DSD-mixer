#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace dsd
{
    class AudioDeviceManager;
    class AudioEngine;
    class DSDSystemTray;
    class MainView;
    class TopBar;

    namespace control
    {
        class ControlServer;
    }

    namespace SnapshotGallery
    {
        /** Parses `--snapshot` or `--snapshot=<folder>` (relative or absolute path).
            Returns true when snapshot mode is requested. */
        bool parseOutputDirectory(const juce::StringArray& args, juce::File& outDir);

        /** Renders the full v1.2 UI snapshot gallery across scales (1.0, 1.5, 2.0)
            and main-view logical widths (1280, 1920, 2560). Returns true if every
            PNG was written cleanly. */
        bool renderAll(const juce::File& outDir,
                       MainView& mainView,
                       TopBar& topBar,
                       DSDSystemTray& tray,
                       AudioDeviceManager& deviceManager,
                       AudioEngine& audioEngine,
                       control::ControlServer* controlServer);
    } // namespace SnapshotGallery
} // namespace dsd
