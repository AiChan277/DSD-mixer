#pragma once

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <memory>

namespace dsd
{
    class AppSettings
    {
    public:
        static AppSettings& getInstance();

        bool getStartRemoteServerAuto() const;
        void setStartRemoteServerAuto(bool autoStart);

        int getRemoteServerPort() const;
        void setRemoteServerPort(int port);

        juce::String getRemoteServerBindInterface() const;
        void setRemoteServerBindInterface(const juce::String& bindHost);

        bool getRemoteServerUseTls() const;
        void setRemoteServerUseTls(bool useTls);

        bool getMinimizeToTray() const;
        void setMinimizeToTray(bool minimize);

        bool getStartUi() const;
        void setStartUi(bool startUi);

        bool getHasShownTrayMinimizeHint() const;
        void setHasShownTrayMinimizeHint(bool shown);

        int getCaptureLatencyMode() const;
        void setCaptureLatencyMode(int mode);

        std::unique_ptr<juce::XmlElement> getAudioDeviceSetupXml() const;
        void setAudioDeviceSetupXml(const juce::XmlElement& xml);
        void clearAudioDeviceSetupXml();

        void saveIfNeeded();

        // Saves and releases the settings file. Must be called from
        // JUCEApplication::shutdown(): juce::PropertiesFile is a Timer, and
        // destroying it during static destruction (after JUCE has shut down)
        // crashes the process on exit.
        void shutdown();

    private:
        AppSettings();
        ~AppSettings();

        mutable juce::ApplicationProperties appProperties;
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AppSettings)
    };
} // namespace dsd
