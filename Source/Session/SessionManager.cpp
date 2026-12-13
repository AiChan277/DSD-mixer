#include "Session/SessionManager.h"
#include "Audio/AudioInputSource.h"
#include "Audio/MultiDeviceManager.h"
#include "Audio/WindowAudioCapture.h"
#include "Params/EngineParamRegistry.h"
#include "Plugin/PluginManager.h"
#include "Session/SceneManager.h"
#include "Session/SessionMigrator.h"
#include "Session/PresetManager.h"
#include <juce_data_structures/juce_data_structures.h>
#include <mutex>

namespace dsd
{
    namespace
    {
        std::mutex& migrationWarningsMutex()
        {
            static std::mutex mtx;
            return mtx;
        }

        juce::StringArray& migrationWarningsStorage()
        {
            static juce::StringArray warnings;
            return warnings;
        }

        juce::var encodeSendCell(int fromIdx, int toIdx, const RouteMatrixCell& cell)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty("from", fromIdx);
            o->setProperty("to", toIdx);
            o->setProperty("enabled", cell.enabled.load(std::memory_order_relaxed));
            o->setProperty("levelDb", cell.sendGainDb.load(std::memory_order_relaxed));
            o->setProperty("preFader", cell.preFader.load(std::memory_order_relaxed));
            o->setProperty("pan", cell.sendPan.load(std::memory_order_relaxed));
            return juce::var(o);
        }

        void decodeSendCell(RouteMatrixCell* cell, const juce::var& item) noexcept
        {
            if (cell == nullptr || !item.isObject())
                return;
            cell->enabled.store(static_cast<bool>(item.getProperty("enabled", false)), std::memory_order_relaxed);
            cell->sendGainDb.store(static_cast<float>(item.getProperty("levelDb", 0.0)), std::memory_order_relaxed);
            cell->preFader.store(static_cast<bool>(item.getProperty("preFader", false)), std::memory_order_relaxed);
            cell->sendPan.store(static_cast<float>(item.getProperty("pan", 0.0)), std::memory_order_relaxed);
        }
    }

    juce::StringArray SessionManager::getLastMigrationWarnings()
    {
        std::lock_guard<std::mutex> lock(migrationWarningsMutex());
        return migrationWarningsStorage();
    }

    void SessionManager::clearMigrationWarnings()
    {
        std::lock_guard<std::mutex> lock(migrationWarningsMutex());
        migrationWarningsStorage().clear();
    }

    void SessionManager::recordMigrationWarning(const juce::String& message)
    {
        juce::Logger::writeToLog("[Migration] " + message);
        std::lock_guard<std::mutex> lock(migrationWarningsMutex());
        migrationWarningsStorage().add(message);
    }
    bool SessionManager::saveSessionToFile(const juce::File& file,
                                          const AudioEngine& engine,
                                          const AudioDeviceManager& devManager)
    {
        auto rootObj = std::make_unique<juce::DynamicObject>();
        rootObj->setProperty("schema", SessionMigrator::kCurrentSessionSchema);
        rootObj->setProperty("product", "DSD Mixer");
        rootObj->setProperty("version", "2.0");
        rootObj->setProperty("graphMode", engine.isV2GraphActive() ? "v2" : "v1_compat");
        rootObj->setProperty("sampleRate", devManager.getCurrentSampleRate());
        rootObj->setProperty("bufferSize", devManager.getCurrentBufferSize());

        // 1. Serialize 16 Channels
        juce::Array<juce::var> channelsArray;
        const auto& chMgr = engine.getChannelManager();
        for (int i = 0; i < chMgr.getNumChannels(); ++i)
        {
            const auto* ch = chMgr.getChannel(i);
            if (ch == nullptr) continue;

            auto chObj = std::make_unique<juce::DynamicObject>();
            chObj->setProperty("id", ch->getChannelID());
            chObj->setProperty("name", juce::String(ch->getName()));
            chObj->setProperty("gainDb", ch->getGainDb());
            chObj->setProperty("faderDb", ch->getFaderDb());
            chObj->setProperty("pan", ch->getPan());
            chObj->setProperty("mute", ch->getMute());
            chObj->setProperty("solo", ch->getSolo());
            chObj->setProperty("directMonitor", ch->getDirectMonitor());
            chObj->setProperty("disableOutput", ch->getDisableOutput());
            chObj->setProperty("phaseInvert", ch->getPhaseInvert());
            chObj->setProperty("forceMono", ch->getForceMono());
            chObj->setProperty("hpfEnabled", ch->getHpfEnabled());
            chObj->setProperty("hpfFreqHz", ch->getHpfFrequencyHz());
            chObj->setProperty("hpfSlopeDbPerOct", ch->getHpfSlopeDbPerOct());
            chObj->setProperty("delayMs", ch->getDelayMs());
            chObj->setProperty("padEnabled", ch->getPadEnabled());
            chObj->setProperty("pfl", ch->getPfl());
            chObj->setProperty("inputDeviceName", juce::String(ch->getInputDeviceName()));
            chObj->setProperty("inputChannelIndex", ch->getInputChannelIndex());
            if (!ch->getPendingAppCaptureExe().empty())
                chObj->setProperty("pendingAppExe", juce::String(ch->getPendingAppCaptureExe()));

            // Serialize Plugins in Channel PluginRack
            juce::Array<juce::var> pluginsArray;
            const auto& rack = ch->getPluginRack();
            const int numPlugins = rack.getNumPlugins();
            for (int p = 0; p < numPlugins; ++p)
            {
                const auto* slot = rack.getSlot(p);
                if (slot != nullptr && slot->instance != nullptr)
                {
                    auto plugObj = std::make_unique<juce::DynamicObject>();
                    plugObj->setProperty("instanceId", static_cast<juce::int64>(slot->instanceId));
                    plugObj->setProperty("name", slot->name);
                    plugObj->setProperty("bypassed", slot->bypassed.load(std::memory_order_relaxed));

                    auto desc = slot->instance->getPluginDescription();
                    plugObj->setProperty("fileOrIdentifier", desc.fileOrIdentifier);
                    plugObj->setProperty("format", desc.pluginFormatName);

                    auto descXml = desc.createXml();
                    if (descXml != nullptr)
                        plugObj->setProperty("descXml", descXml->toString());

                    juce::MemoryBlock memBlock;
                    slot->instance->getStateInformation(memBlock);
                    plugObj->setProperty("state", memBlock.toBase64Encoding());

                    pluginsArray.add(juce::var(plugObj.release()));
                }
            }
            chObj->setProperty("plugins", pluginsArray);

            channelsArray.add(juce::var(chObj.release()));
        }
        rootObj->setProperty("channels", channelsArray);

        // 2. Serialize 16x4 Routing Matrix
        juce::Array<juce::var> matrixArray;
        const auto& router = engine.getRoutingEngine();
        for (int ch = 0; ch < NUM_CHANNELS_LEVEL1; ++ch)
        {
            for (int out = 0; out < NUM_OUTPUT_BUSES_LEVEL1; ++out)
            {
                auto routeObj = std::make_unique<juce::DynamicObject>();
                routeObj->setProperty("channelIdx", ch);
                routeObj->setProperty("outputIdx", out);
                routeObj->setProperty("enabled", router.isRouteEnabled(ch, out));
                routeObj->setProperty("sendGainDb", router.getRouteGainDb(ch, out));
                routeObj->setProperty("sendPan", router.getRoutePan(ch, out));
                routeObj->setProperty("preFader", router.isRoutePreFader(ch, out));
                matrixArray.add(juce::var(routeObj.release()));
            }
        }
        rootObj->setProperty("routingMatrix", matrixArray);

        // 3. Serialize 4 Output Buses
        juce::Array<juce::var> outputsArray;
        const auto& outMgr = engine.getOutputManager();
        for (int i = 0; i < outMgr.getNumOutputs(); ++i)
        {
            const auto* out = outMgr.getOutput(i);
            if (out == nullptr) continue;

            auto outObj = std::make_unique<juce::DynamicObject>();
            outObj->setProperty("id", out->getBusID());
            outObj->setProperty("name", juce::String(out->getName()));
            outObj->setProperty("faderDb", out->getFaderDb());
            outObj->setProperty("mute", out->getMute());
            outObj->setProperty("monitor", out->getMonitor());
            outObj->setProperty("deviceChannelOffset", out->getDeviceChannelOffset());
            outObj->setProperty("outputDeviceName", juce::String(out->getOutputDeviceName()));
            outObj->setProperty("limiterEnabled", out->getLimiter().isEnabled());
            outObj->setProperty("limiterCeilingDb", out->getLimiter().getCeilingDb());
            outObj->setProperty("limiterReleaseMs", out->getLimiter().getReleaseMs());
            outputsArray.add(juce::var(outObj.release()));
        }
        rootObj->setProperty("outputs", outputsArray);

        // 4. Schema 2 extended bus topology (Group, VCA, Aux, Master, Matrix, Monitor & sends)
        {
            const auto& busBank = engine.getBusBank();
            auto busesObj = std::make_unique<juce::DynamicObject>();

            juce::Array<juce::var> groupsArr;
            for (int g = 0; g < busBank.getNumGroups(); ++g)
            {
                if (const auto* grp = busBank.getGroup(g))
                {
                    auto o = std::make_unique<juce::DynamicObject>();
                    o->setProperty("id", g);
                    o->setProperty("name", juce::String(grp->getName()));
                    o->setProperty("faderDb", grp->getFaderDb());
                    o->setProperty("mute", grp->getMute());
                    o->setProperty("toMaster", busBank.isGroupToMaster(g));
                    groupsArr.add(juce::var(o.release()));
                }
            }
            busesObj->setProperty("groups", groupsArr);

            juce::Array<juce::var> vcaArr;
            for (int v = 0; v < busBank.getNumVcas(); ++v)
            {
                if (const auto* vca = busBank.getVca(v))
                {
                    auto o = std::make_unique<juce::DynamicObject>();
                    o->setProperty("id", v);
                    o->setProperty("name", juce::String(vca->getName()));
                    o->setProperty("faderDb", vca->getFaderDb());
                    o->setProperty("mute", vca->getMute());
                    o->setProperty("channelMask", static_cast<juce::int64>(vca->getChannelMemberMask()));
                    o->setProperty("groupMask", static_cast<juce::int64>(vca->getGroupMemberMask()));
                    vcaArr.add(juce::var(o.release()));
                }
            }
            busesObj->setProperty("vcas", vcaArr);

            juce::Array<juce::var> auxArr;
            for (int a = 0; a < busBank.getNumAux(); ++a)
            {
                if (const auto* aux = busBank.getAux(a))
                {
                    auto o = std::make_unique<juce::DynamicObject>();
                    o->setProperty("id", a);
                    o->setProperty("name", juce::String(aux->getName()));
                    o->setProperty("faderDb", aux->getFaderDb());
                    o->setProperty("mute", aux->getMute());
                    auxArr.add(juce::var(o.release()));
                }
            }
            busesObj->setProperty("auxes", auxArr);

            juce::Array<juce::var> masterArr;
            for (int m = 0; m < busBank.getNumMasters(); ++m)
            {
                if (const auto* mst = busBank.getMaster(m))
                {
                    auto o = std::make_unique<juce::DynamicObject>();
                    o->setProperty("id", m);
                    o->setProperty("name", juce::String(mst->getName()));
                    o->setProperty("faderDb", mst->getFaderDb());
                    o->setProperty("mute", mst->getMute());
                    o->setProperty("limiterEnabled", mst->getLimiter().isEnabled());
                    o->setProperty("limiterCeilingDb", mst->getLimiter().getCeilingDb());
                    o->setProperty("limiterReleaseMs", mst->getLimiter().getReleaseMs());
                    masterArr.add(juce::var(o.release()));
                }
            }
            busesObj->setProperty("masters", masterArr);

            juce::Array<juce::var> matrixArr;
            for (int x = 0; x < busBank.getNumMatrices(); ++x)
            {
                if (const auto* mtx = busBank.getMatrix(x))
                {
                    auto o = std::make_unique<juce::DynamicObject>();
                    o->setProperty("id", x);
                    o->setProperty("name", juce::String(mtx->getName()));
                    o->setProperty("faderDb", mtx->getFaderDb());
                    o->setProperty("mute", mtx->getMute());
                    o->setProperty("outputIndex", busBank.getMatrixOutputIndex(x));
                    o->setProperty("limiterEnabled", mtx->getLimiter().isEnabled());
                    o->setProperty("limiterCeilingDb", mtx->getLimiter().getCeilingDb());
                    o->setProperty("limiterReleaseMs", mtx->getLimiter().getReleaseMs());
                    if (const auto* mCell = busBank.getMasterMatrixSend(x))
                        o->setProperty("masterSend", encodeSendCell(0, x, *mCell));
                    matrixArr.add(juce::var(o.release()));
                }
            }
            busesObj->setProperty("matrices", matrixArr);

            if (const auto* mon = busBank.getMonitor(0))
            {
                auto o = std::make_unique<juce::DynamicObject>();
                o->setProperty("levelDb", mon->getLevelDb());
                o->setProperty("dimEnabled", mon->getDimEnabled());
                o->setProperty("dimDb", mon->getDimDb());
                o->setProperty("mute", mon->getMute());
                o->setProperty("mono", mon->getMono());
                o->setProperty("phaseCheck", mon->getPhaseCheck());
                o->setProperty("pflLevelDb", mon->getPflLevelDb());
                o->setProperty("sourceKind", static_cast<int>(mon->getSourceKind()));
                o->setProperty("sourceIndex", mon->getSourceIndex());
                o->setProperty("targetOutputIndex", mon->getTargetOutputIndex());
                busesObj->setProperty("monitor", juce::var(o.release()));
            }

            juce::Array<juce::var> chAssignArr;
            for (int c = 0; c < chMgr.getNumChannels(); ++c)
            {
                auto o = std::make_unique<juce::DynamicObject>();
                o->setProperty("ch", c);
                juce::int64 gMask = 0;
                for (int g = 0; g < busBank.getNumGroups(); ++g)
                    if (busBank.isChannelInGroup(c, g))
                        gMask |= (1ll << g);
                o->setProperty("groupMask", gMask);
                o->setProperty("toMaster", busBank.isChannelToMaster(c));
                chAssignArr.add(juce::var(o.release()));
            }
            busesObj->setProperty("channelAssignments", chAssignArr);

            juce::Array<juce::var> chAuxArr;
            for (int c = 0; c < chMgr.getNumChannels(); ++c)
                for (int a = 0; a < busBank.getNumAux(); ++a)
                    if (const auto* cell = busBank.getChannelAuxSend(c, a))
                        if (cell->enabled.load(std::memory_order_relaxed))
                            chAuxArr.add(encodeSendCell(c, a, *cell));
            busesObj->setProperty("channelAuxSends", chAuxArr);

            juce::Array<juce::var> grpAuxArr;
            for (int g = 0; g < busBank.getNumGroups(); ++g)
                for (int a = 0; a < busBank.getNumAux(); ++a)
                    if (const auto* cell = busBank.getGroupAuxSend(g, a))
                        if (cell->enabled.load(std::memory_order_relaxed))
                            grpAuxArr.add(encodeSendCell(g, a, *cell));
            busesObj->setProperty("groupAuxSends", grpAuxArr);

            juce::Array<juce::var> grpMtxArr;
            for (int g = 0; g < busBank.getNumGroups(); ++g)
                for (int x = 0; x < busBank.getNumMatrices(); ++x)
                    if (const auto* cell = busBank.getGroupMatrixSend(g, x))
                        if (cell->enabled.load(std::memory_order_relaxed))
                            grpMtxArr.add(encodeSendCell(g, x, *cell));
            busesObj->setProperty("groupMatrixSends", grpMtxArr);

            juce::Array<juce::var> auxMtxArr;
            for (int a = 0; a < busBank.getNumAux(); ++a)
                for (int x = 0; x < busBank.getNumMatrices(); ++x)
                    if (const auto* cell = busBank.getAuxMatrixSend(a, x))
                        if (cell->enabled.load(std::memory_order_relaxed))
                            auxMtxArr.add(encodeSendCell(a, x, *cell));
            busesObj->setProperty("auxMatrixSends", auxMtxArr);

            rootObj->setProperty("buses", juce::var(busesObj.release()));
        }

        // 5. Engine features: delay compensation, ducking, scene memory
        rootObj->setProperty("pdcEnabled", engine.isPluginDelayCompensationEnabled());
        rootObj->setProperty("autoDuck", SceneManager::encodeDuckRules(engine.getAutoDucker()));
        rootObj->setProperty("scenes", SceneManager::getInstance().toVar());
        const auto& pm = engine.getPresetManager();
        rootObj->setProperty("presets", pm.exportSessionPresetsToVar());
        rootObj->setProperty("recallSafe", pm.exportRecallSafeToVar());
        rootObj->setProperty("channelRoles", pm.exportChannelRolesToVar());
        rootObj->setProperty("activePresetId", juce::String(pm.getActivePresetId()));
        {
            const auto uiLayoutStr = engine.getUiLayoutJson();
            if (!uiLayoutStr.empty() && uiLayoutStr != "{}")
            {
                const auto parsedLayout = juce::JSON::parse(juce::String(uiLayoutStr));
                if (parsedLayout.isObject())
                    rootObj->setProperty("uiLayout", parsedLayout);
            }
        }

        // Write to file as formatted JSON
        juce::var rootVar(rootObj.release());
        juce::String jsonString = juce::JSON::toString(rootVar, true);
        return file.replaceWithText(jsonString);
    }

    bool SessionManager::loadSessionFromFile(const juce::File& file,
                                            AudioEngine& engine,
                                            AudioDeviceManager& /*devManager*/)
    {
        if (!file.existsAsFile())
            return false;

        juce::var rawRootVar = juce::JSON::parse(file);
        if (!rawRootVar.isObject())
            return false;

        const int detectedSchema = SessionMigrator::detectSessionSchemaVersion(rawRootVar);
        juce::var rootVar = (detectedSchema < SessionMigrator::kCurrentSessionSchema)
                                ? SessionMigrator::migrateSessionVarToSchema2(rawRootVar)
                                : rawRootVar;

        auto* rootObj = rootVar.getDynamicObject();
        if (rootObj == nullptr)
            return false;

        clearMigrationWarnings();
        const juce::String graphMode = rootVar.getProperty("graphMode", "v1_compat").toString();
        if (detectedSchema < SessionMigrator::kCurrentSessionSchema)
        {
            juce::Logger::writeToLog("[Migration] Upgraded legacy v1.2 session \""
                                     + file.getFileName() + "\" to schema 2 (graphMode="
                                     + graphMode + ").");
        }

        if (graphMode == "v2" && !engine.isV2GraphActive())
            engine.initializeV2Defaults();

        // Query running applications once for restoring app audio capture
        auto runningApps = WindowAudioCapture::getRunningApplications();
        auto winInputs = MultiDeviceManager::getInstance().getAvailableInputDevices();

        // 1. Restore Channels
        if (rootObj->hasProperty("channels"))
        {
            const auto* channelsVar = rootObj->getProperty("channels").getArray();
            if (channelsVar != nullptr)
            {
                auto& chMgr = engine.getChannelManager();
                for (int i = 0; i < channelsVar->size() && i < chMgr.getNumChannels(); ++i)
                {
                    const auto& item = (*channelsVar)[i];
                    if (!item.isObject()) continue;
                    auto* ch = chMgr.getChannel(i);
                    if (ch == nullptr) continue;

                    ch->setName(item["name"].toString().toStdString());
                    const float rawGainDb = static_cast<float>(item["gainDb"]);
                    const float clampedGainDb = juce::jlimit(MIN_GAIN_DB, MAX_GAIN_DB, rawGainDb);
                    if (rawGainDb < MIN_GAIN_DB || rawGainDb > MAX_GAIN_DB)
                    {
                        recordMigrationWarning(
                            "Channel " + juce::String(i + 1) + " (" + juce::String(ch->getName())
                            + "): trim gainDb " + juce::String(rawGainDb, 1)
                            + " dB exceeded [-20, +20] dB; clamped to "
                            + juce::String(clampedGainDb, 1) + " dB.");
                    }
                    ch->setGainDb(clampedGainDb);
                    ch->setFaderDb(static_cast<float>(item["faderDb"]));
                    ch->setPan(static_cast<float>(item["pan"]));
                    ch->setMute(static_cast<bool>(item["mute"]));
                    ch->setSolo(static_cast<bool>(item["solo"]));
                    ch->setDirectMonitor(static_cast<bool>(item["directMonitor"]));
                    ch->setDisableOutput(static_cast<bool>(item["disableOutput"]));
                    ch->setPhaseInvert(static_cast<bool>(item["phaseInvert"]));
                    ch->setForceMono(static_cast<bool>(item["forceMono"]));
                    ch->setHpfEnabled(static_cast<bool>(item.getProperty("hpfEnabled", false)));
                    ch->setHpfFrequencyHz(static_cast<float>(item.getProperty("hpfFreqHz", 80.0f)));
                    ch->setHpfSlopeDbPerOct(static_cast<int>(item.getProperty("hpfSlopeDbPerOct", 12)));
                    ch->setDelayMs(static_cast<float>(item.getProperty("delayMs", 0.0)));
                    ch->setPadEnabled(static_cast<bool>(item.getProperty("padEnabled", false)));
                    if (static_cast<bool>(item.getProperty("pfl", false)))
                        ch->setPfl(true);

                    // Restore Input Device & Source
                    juce::String devName = item.hasProperty("inputDeviceName") ? item["inputDeviceName"].toString() : "None";
                    juce::String pendingExeProp = item.hasProperty("pendingAppExe") ? item["pendingAppExe"].toString() : juce::String();
                    int chIdx = item.hasProperty("inputChannelIndex") ? static_cast<int>(item["inputChannelIndex"]) : -1;
                    ch->setInputDeviceName(devName.toStdString());
                    ch->setInputChannelIndex(chIdx);

                    if (devName.isEmpty() || devName == "None")
                    {
                        ch->setPendingAppCaptureExe("");
                        ch->setInputSource(std::make_unique<NullInputSource>());
                    }
                    else if (devName.containsIgnoreCase("Primary In 1") || devName.containsIgnoreCase("Mic / L"))
                    {
                        ch->setPendingAppCaptureExe("");
                        ch->setInputSource(std::make_unique<HardwareInputSource>(0, -1));
                    }
                    else if (devName.containsIgnoreCase("Primary In 2"))
                    {
                        ch->setPendingAppCaptureExe("");
                        ch->setInputSource(std::make_unique<HardwareInputSource>(1, -1));
                    }
                    else if (devName.containsIgnoreCase("Stereo") && devName.containsIgnoreCase("Primary"))
                    {
                        ch->setPendingAppCaptureExe("");
                        ch->setInputSource(std::make_unique<HardwareInputSource>(0, 1));
                    }
                    else if (devName.containsIgnoreCase("Sine"))
                    {
                        ch->setPendingAppCaptureExe("");
                        auto s = std::make_unique<SineInputSource>(1000.0f);
                        s->setEnabled(true);
                        ch->setInputSource(std::move(s));
                    }
                    else if (devName.containsIgnoreCase("Noise"))
                    {
                        ch->setPendingAppCaptureExe("");
                        ch->setInputSource(std::make_unique<NoiseInputSource>());
                    }
                    else
                    {
                        const juce::String appTarget = pendingExeProp.isNotEmpty() ? pendingExeProp : devName;

                        // Check if it's an application (Window Audio Capture)
                        bool appFound = false;
                        for (const auto& app : runningApps)
                        {
                            if (WindowAudioCapture::normalizeExeName(app.appName)
                                == WindowAudioCapture::normalizeExeName(appTarget))
                            {
                                ch->setPendingAppCaptureExe(app.appName.toStdString());
                                ch->setInputSource(std::make_unique<WindowAudioCapture>(app.processId, app.appName));
                                appFound = true;
                                break;
                            }
                        }

                        if (!appFound)
                        {
                            const juce::uint32 pid = WindowAudioCapture::findProcessIdByExeName(appTarget);
                            if (pid != 0)
                            {
                                ch->setPendingAppCaptureExe(appTarget.toStdString());
                                ch->setInputSource(std::make_unique<WindowAudioCapture>(pid, appTarget));
                                appFound = true;
                            }
                        }

                        if (!appFound)
                        {
                            // Check if it's a Windows device
                            bool devFound = false;
                            if (pendingExeProp.isEmpty())
                            {
                                for (const auto& wDev : winInputs)
                                {
                                    if (wDev.equalsIgnoreCase(devName))
                                    {
                                        ch->setPendingAppCaptureExe("");
                                        auto src = MultiDeviceManager::getInstance().createInputSourceFor(wDev);
                                        ch->setInputSource(std::move(src));
                                        devFound = true;
                                        break;
                                    }
                                }
                            }
                            if (!devFound)
                            {
                                // Preserve requested exe name so background polling rebinds when the app starts later (B10).
                                ch->setPendingAppCaptureExe(appTarget.toStdString());
                                ch->setInputSource(std::make_unique<NullInputSource>());
                            }
                        }
                    }

                    // Restore VST Plugins in PluginRack
                    auto& rack = ch->getPluginRack();
                    rack.clear();

                    if (item.hasProperty("plugins"))
                    {
                        const auto* plugArr = item["plugins"].getArray();
                        if (plugArr != nullptr)
                        {
                            for (const auto& pItem : *plugArr)
                            {
                                if (!pItem.isObject()) continue;
                                juce::String plugName = pItem["name"].toString();
                                bool bypassed = static_cast<bool>(pItem["bypassed"]);
                                juce::String fileOrId = pItem["fileOrIdentifier"].toString();

                                juce::PluginDescription desc;
                                bool haveDesc = false;
                                if (pItem.hasProperty("descXml"))
                                {
                                    auto xml = juce::XmlDocument::parse(pItem["descXml"].toString());
                                    if (xml != nullptr)
                                        haveDesc = desc.loadFromXml(*xml);
                                }

                                if (!haveDesc && fileOrId.isNotEmpty())
                                {
                                    desc.fileOrIdentifier = fileOrId;
                                    desc.name = plugName;
                                    desc.pluginFormatName = pItem.hasProperty("format") ? pItem["format"].toString() : "VST3";
                                    haveDesc = true;
                                }

                                juce::String loadErr;
                                std::unique_ptr<juce::AudioPluginInstance> instance;
                                if (haveDesc)
                                    instance = PluginManager::getInstance().loadPlugin(desc, loadErr);
                                if (instance == nullptr && fileOrId.isNotEmpty())
                                    instance = PluginManager::getInstance().loadPluginFromFile(juce::File(fileOrId), loadErr);

                                PluginInstanceID instId = 0;
                                if (pItem.hasProperty("instanceId"))
                                    instId = static_cast<PluginInstanceID>(pItem["instanceId"].toString().getLargeIntValue());

                                if (instance != nullptr)
                                {
                                    if (pItem.hasProperty("state"))
                                    {
                                        juce::MemoryBlock mem;
                                        if (mem.fromBase64Encoding(pItem["state"].toString()))
                                        {
                                            instance->setStateInformation(mem.getData(), static_cast<int>(mem.getSize()));
                                        }
                                    }
                                    const PluginInstanceID assignedId = rack.addPlugin(std::move(instance), plugName, instId);
                                    rack.setBypassById(assignedId, bypassed);
                                }
                            }
                        }
                    }
                }
            }
        }

        // 2. Restore 16x4 Routing Matrix
        if (rootObj->hasProperty("routingMatrix"))
        {
            const auto* matrixVar = rootObj->getProperty("routingMatrix").getArray();
            if (matrixVar != nullptr)
            {
                auto& router = engine.getRoutingEngine();
                for (const auto& item : *matrixVar)
                {
                    if (!item.isObject()) continue;
                    int ch = static_cast<int>(item["channelIdx"]);
                    int out = static_cast<int>(item["outputIdx"]);
                    router.setRouteEnabled(ch, out, static_cast<bool>(item["enabled"]));
                    router.setRouteGainDb(ch, out, static_cast<float>(item["sendGainDb"]));
                    router.setRoutePan(ch, out, static_cast<float>(item["sendPan"]));
                    router.setRoutePreFader(ch, out, static_cast<bool>(item.getProperty("preFader", false)));
                }
            }
        }

        // 3. Restore 4 Output Buses
        if (rootObj->hasProperty("outputs"))
        {
            const auto* outputsVar = rootObj->getProperty("outputs").getArray();
            if (outputsVar != nullptr)
            {
                auto& outMgr = engine.getOutputManager();
                for (int i = 0; i < outputsVar->size() && i < outMgr.getNumOutputs(); ++i)
                {
                    const auto& item = (*outputsVar)[i];
                    if (!item.isObject()) continue;
                    auto* out = outMgr.getOutput(i);
                    if (out == nullptr) continue;

                    out->setName(item["name"].toString().toStdString());
                    out->setFaderDb(static_cast<float>(item["faderDb"]));
                    out->setMute(static_cast<bool>(item["mute"]));
                    out->setMonitor(static_cast<bool>(item["monitor"]));
                    out->setDeviceChannelOffset(static_cast<int>(item["deviceChannelOffset"]));
                    out->getLimiter().setCeilingDb(static_cast<float>(item.getProperty("limiterCeilingDb", -1.0)));
                    out->getLimiter().setReleaseMs(static_cast<float>(item.getProperty("limiterReleaseMs", 100.0)));
                    out->getLimiter().setEnabled(static_cast<bool>(item.getProperty("limiterEnabled", false)));

                    if (item.hasProperty("outputDeviceName"))
                    {
                        juce::String outDev = item["outputDeviceName"].toString();
                        out->setOutputDeviceName(outDev.toStdString());
                    }
                }
            }
        }

        // 4. Restore schema-2 extended buses (if present)
        if (rootObj->hasProperty("buses") && rootObj->getProperty("buses").isObject())
        {
            const juce::var busesVar = rootObj->getProperty("buses");
            auto& busBank = engine.getBusBank();

            if (const auto* arr = busesVar["groups"].getArray())
            {
                for (int i = 0; i < arr->size() && i < busBank.getNumGroups(); ++i)
                {
                    if (auto* grp = busBank.getGroup(i))
                    {
                        const auto& item = (*arr)[i];
                        grp->setName(item["name"].toString().toStdString());
                        grp->setFaderDb(static_cast<float>(item.getProperty("faderDb", 0.0)));
                        grp->setMute(static_cast<bool>(item.getProperty("mute", false)));
                        busBank.setGroupMasterAssign(i, static_cast<bool>(item.getProperty("toMaster", true)));
                    }
                }
            }

            if (const auto* arr = busesVar["vcas"].getArray())
            {
                for (int i = 0; i < arr->size() && i < busBank.getNumVcas(); ++i)
                {
                    if (auto* vca = busBank.getVca(i))
                    {
                        const auto& item = (*arr)[i];
                        vca->setName(item["name"].toString().toStdString());
                        vca->setFaderDb(static_cast<float>(item.getProperty("faderDb", 0.0)));
                        vca->setMute(static_cast<bool>(item.getProperty("mute", false)));
                        vca->setChannelMemberMask(static_cast<uint64_t>(static_cast<juce::int64>(item.getProperty("channelMask", 0))));
                        vca->setGroupMemberMask(static_cast<uint32_t>(static_cast<juce::int64>(item.getProperty("groupMask", 0))));
                    }
                }
            }

            if (const auto* arr = busesVar["auxes"].getArray())
            {
                for (int i = 0; i < arr->size() && i < busBank.getNumAux(); ++i)
                {
                    if (auto* aux = busBank.getAux(i))
                    {
                        const auto& item = (*arr)[i];
                        aux->setName(item["name"].toString().toStdString());
                        aux->setFaderDb(static_cast<float>(item.getProperty("faderDb", 0.0)));
                        aux->setMute(static_cast<bool>(item.getProperty("mute", false)));
                    }
                }
            }

            if (const auto* arr = busesVar["masters"].getArray())
            {
                for (int i = 0; i < arr->size() && i < busBank.getNumMasters(); ++i)
                {
                    if (auto* mst = busBank.getMaster(i))
                    {
                        const auto& item = (*arr)[i];
                        mst->setName(item["name"].toString().toStdString());
                        mst->setFaderDb(static_cast<float>(item.getProperty("faderDb", 0.0)));
                        mst->setMute(static_cast<bool>(item.getProperty("mute", false)));
                        mst->getLimiter().setEnabled(static_cast<bool>(item.getProperty("limiterEnabled", false)));
                        mst->getLimiter().setCeilingDb(static_cast<float>(item.getProperty("limiterCeilingDb", -1.0)));
                        mst->getLimiter().setReleaseMs(static_cast<float>(item.getProperty("limiterReleaseMs", 100.0)));
                    }
                }
            }

            if (const auto* arr = busesVar["matrices"].getArray())
            {
                for (int i = 0; i < arr->size() && i < busBank.getNumMatrices(); ++i)
                {
                    if (auto* mtx = busBank.getMatrix(i))
                    {
                        const auto& item = (*arr)[i];
                        mtx->setName(item["name"].toString().toStdString());
                        mtx->setFaderDb(static_cast<float>(item.getProperty("faderDb", 0.0)));
                        mtx->setMute(static_cast<bool>(item.getProperty("mute", false)));
                        if (item.hasProperty("outputIndex"))
                            busBank.setMatrixOutputIndex(i, static_cast<int>(item["outputIndex"]));
                        mtx->getLimiter().setEnabled(static_cast<bool>(item.getProperty("limiterEnabled", false)));
                        mtx->getLimiter().setCeilingDb(static_cast<float>(item.getProperty("limiterCeilingDb", -1.0)));
                        mtx->getLimiter().setReleaseMs(static_cast<float>(item.getProperty("limiterReleaseMs", 100.0)));
                        if (item.hasProperty("masterSend"))
                            decodeSendCell(busBank.getMasterMatrixSend(i), item["masterSend"]);
                    }
                }
            }

            if (busesVar.hasProperty("monitor") && busesVar["monitor"].isObject())
            {
                if (auto* mon = busBank.getMonitor(0))
                {
                    const auto mVar = busesVar["monitor"];
                    mon->setLevelDb(static_cast<float>(mVar.getProperty("levelDb", 0.0)));
                    mon->setDimEnabled(static_cast<bool>(mVar.getProperty("dimEnabled", false)));
                    mon->setDimDb(static_cast<float>(mVar.getProperty("dimDb", -20.0)));
                    mon->setMute(static_cast<bool>(mVar.getProperty("mute", false)));
                    mon->setMono(static_cast<bool>(mVar.getProperty("mono", false)));
                    mon->setPhaseCheck(static_cast<bool>(mVar.getProperty("phaseCheck", false)));
                    mon->setPflLevelDb(static_cast<float>(mVar.getProperty("pflLevelDb", 0.0)));
                    const int k = std::clamp(static_cast<int>(mVar.getProperty("sourceKind", 0)), 0, 2);
                    mon->setSourceKind(static_cast<MonitorBusNode::SourceKind>(k));
                    mon->setSourceIndex(static_cast<int>(mVar.getProperty("sourceIndex", 0)));
                    mon->setTargetOutputIndex(static_cast<int>(mVar.getProperty("targetOutputIndex", -1)));
                }
            }

            if (const auto* arr = busesVar["channelAssignments"].getArray())
            {
                for (const auto& item : *arr)
                {
                    const int c = static_cast<int>(item.getProperty("ch", -1));
                    const uint32_t gMask = static_cast<uint32_t>(static_cast<juce::int64>(item.getProperty("groupMask", 0)));
                    for (int g = 0; g < busBank.getNumGroups(); ++g)
                        busBank.setChannelGroupAssign(c, g, ((gMask >> g) & 1u) != 0u);
                    if (item.hasProperty("toMaster"))
                        busBank.setChannelMasterAssign(c, static_cast<bool>(item["toMaster"]));
                }
            }

            for (int c = 0; c < engine.getChannelManager().getNumChannels(); ++c)
                for (int a = 0; a < busBank.getNumAux(); ++a)
                    if (auto* cell = busBank.getChannelAuxSend(c, a))
                        cell->enabled.store(false, std::memory_order_relaxed);
            if (const auto* arr = busesVar["channelAuxSends"].getArray())
                for (const auto& item : *arr)
                    decodeSendCell(busBank.getChannelAuxSend(static_cast<int>(item.getProperty("from", -1)),
                                                             static_cast<int>(item.getProperty("to", -1))),
                                   item);

            for (int g = 0; g < busBank.getNumGroups(); ++g)
                for (int a = 0; a < busBank.getNumAux(); ++a)
                    if (auto* cell = busBank.getGroupAuxSend(g, a))
                        cell->enabled.store(false, std::memory_order_relaxed);
            if (const auto* arr = busesVar["groupAuxSends"].getArray())
                for (const auto& item : *arr)
                    decodeSendCell(busBank.getGroupAuxSend(static_cast<int>(item.getProperty("from", -1)),
                                                           static_cast<int>(item.getProperty("to", -1))),
                                   item);

            for (int g = 0; g < busBank.getNumGroups(); ++g)
                for (int x = 0; x < busBank.getNumMatrices(); ++x)
                    if (auto* cell = busBank.getGroupMatrixSend(g, x))
                        cell->enabled.store(false, std::memory_order_relaxed);
            if (const auto* arr = busesVar["groupMatrixSends"].getArray())
                for (const auto& item : *arr)
                    decodeSendCell(busBank.getGroupMatrixSend(static_cast<int>(item.getProperty("from", -1)),
                                                              static_cast<int>(item.getProperty("to", -1))),
                                   item);

            for (int a = 0; a < busBank.getNumAux(); ++a)
                for (int x = 0; x < busBank.getNumMatrices(); ++x)
                    if (auto* cell = busBank.getAuxMatrixSend(a, x))
                        cell->enabled.store(false, std::memory_order_relaxed);
            if (const auto* arr = busesVar["auxMatrixSends"].getArray())
                for (const auto& item : *arr)
                    decodeSendCell(busBank.getAuxMatrixSend(static_cast<int>(item.getProperty("from", -1)),
                                                            static_cast<int>(item.getProperty("to", -1))),
                                   item);
        }

        // 5. Engine features (absent in pre-1.2 sessions: keep defaults)
        if (rootObj->hasProperty("pdcEnabled"))
            engine.setPluginDelayCompensationEnabled(static_cast<bool>(rootObj->getProperty("pdcEnabled")));
        if (rootObj->hasProperty("autoDuck"))
            SceneManager::decodeDuckRules(engine.getAutoDucker(), rootObj->getProperty("autoDuck"));
        if (rootObj->hasProperty("scenes"))
            SceneManager::getInstance().fromVar(rootObj->getProperty("scenes"));

        auto& pm = engine.getPresetManager();
        if (rootObj->hasProperty("channelRoles"))
            pm.importChannelRolesFromVar(rootObj->getProperty("channelRoles"));
        if (rootObj->hasProperty("recallSafe"))
            pm.importRecallSafeFromVar(rootObj->getProperty("recallSafe"));
        if (rootObj->hasProperty("presets"))
            pm.importSessionPresetsFromVar(rootObj->getProperty("presets"));
        if (rootObj->hasProperty("uiLayout") && rootObj->getProperty("uiLayout").isObject())
            engine.setUiLayoutJson(juce::JSON::toString(rootObj->getProperty("uiLayout"), false).toStdString());
        else
            engine.setUiLayoutJson("{}");

        engine.rebuildAndPublishMixerGraph();
        syncParamStoreFromEngine(engine.getParamStore(), engine);
        return true;
    }
} // namespace dsd
