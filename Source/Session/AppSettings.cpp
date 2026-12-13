#include "Session/AppSettings.h"

namespace dsd
{
    AppSettings& AppSettings::getInstance()
    {
        static AppSettings instance;
        return instance;
    }

    AppSettings::AppSettings()
    {
        juce::PropertiesFile::Options options;
        options.applicationName     = "DSDMixer";
        options.filenameSuffix      = ".settings";
        options.folderName          = "DSDMixer";
        options.osxLibrarySubFolder = "Application Support";
        options.commonToAllUsers    = false;
        options.ignoreCaseOfKeyNames = true;
        options.doNotSave           = false;
        options.millisecondsBeforeSaving = 1000;
        options.storageFormat       = juce::PropertiesFile::storeAsXML;

        appProperties.setStorageParameters(options);
    }

    AppSettings::~AppSettings()
    {
        // Normally already closed by shutdown(); nothing JUCE-dependent here.
    }

    void AppSettings::shutdown()
    {
        appProperties.saveIfNeeded();
        appProperties.closeFiles();
    }

    bool AppSettings::getStartRemoteServerAuto() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getBoolValue("startRemoteServerAuto", true);
        return true;
    }

    void AppSettings::setStartRemoteServerAuto(bool autoStart)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("startRemoteServerAuto", autoStart);
            saveIfNeeded();
        }
    }

    int AppSettings::getRemoteServerPort() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getIntValue("remoteServerPort", 9100);
        return 9100;
    }

    void AppSettings::setRemoteServerPort(int port)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("remoteServerPort", port);
            saveIfNeeded();
        }
    }

    juce::String AppSettings::getRemoteServerBindInterface() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getValue("remoteServerBindInterface", "");
        return {};
    }

    void AppSettings::setRemoteServerBindInterface(const juce::String& bindHost)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("remoteServerBindInterface", bindHost);
            saveIfNeeded();
        }
    }

    bool AppSettings::getRemoteServerUseTls() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getBoolValue("remoteServerUseTls", false);
        return false;
    }

    void AppSettings::setRemoteServerUseTls(bool useTls)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("remoteServerUseTls", useTls);
            saveIfNeeded();
        }
    }

    bool AppSettings::getMinimizeToTray() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getBoolValue("minimizeToTray", true);
        return true;
    }

    void AppSettings::setMinimizeToTray(bool minimize)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("minimizeToTray", minimize);
            saveIfNeeded();
        }
    }

    bool AppSettings::getStartUi() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getBoolValue("startUi", true);
        return true;
    }

    void AppSettings::setStartUi(bool startUi)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("startUi", startUi);
            saveIfNeeded();
        }
    }

    bool AppSettings::getHasShownTrayMinimizeHint() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getBoolValue("hasShownTrayMinimizeHint", false);
        return false;
    }

    void AppSettings::setHasShownTrayMinimizeHint(bool shown)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("hasShownTrayMinimizeHint", shown);
            saveIfNeeded();
        }
    }

    int AppSettings::getCaptureLatencyMode() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getIntValue("captureLatencyMode", 1); // 1 = Low
        return 1;
    }

    void AppSettings::setCaptureLatencyMode(int mode)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("captureLatencyMode", mode);
            saveIfNeeded();
        }
    }

    std::unique_ptr<juce::XmlElement> AppSettings::getAudioDeviceSetupXml() const
    {
        if (auto* props = appProperties.getUserSettings())
            return props->getXmlValue("audioDeviceSetup");
        return {};
    }

    void AppSettings::setAudioDeviceSetupXml(const juce::XmlElement& xml)
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->setValue("audioDeviceSetup", &xml);
            saveIfNeeded();
        }
    }

    void AppSettings::clearAudioDeviceSetupXml()
    {
        if (auto* props = appProperties.getUserSettings())
        {
            props->removeValue("audioDeviceSetup");
            saveIfNeeded();
        }
    }

    void AppSettings::saveIfNeeded()
    {
        appProperties.saveIfNeeded();
    }
} // namespace dsd
