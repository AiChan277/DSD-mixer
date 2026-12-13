#include "UI/SnapshotGallery.h"
#include "Audio/AudioDeviceManager.h"
#include "Audio/AudioEngine.h"
#include "Control/ControlServer.h"
#include "Plugin/BuiltInPlugins.h"
#include "Plugin/PluginManager.h"
#include "UI/ControlServerDialog.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/DSDTokens.h"
#include "UI/DSDSystemTray.h"
#include "UI/MainView.h"
#include "UI/PerformanceMonitorDialog.h"
#include "UI/PluginRackDialog.h"
#include "UI/RoutingMatrixDialog.h"
#include "UI/StageInspectorDialog.h"
#include "UI/ToolsDialogs.h"
#include "UI/TopBar.h"
#include "UI/WindowBounds.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace dsd::SnapshotGallery
{
    namespace
    {
        struct ScaleSpec
        {
            const char* folder;
            float factor;
        };

        struct MainWidthSpec
        {
            int width;
            int height;
            const char* fileName;
        };

        constexpr ScaleSpec kScales[] = {
            { "scale_1.0", 1.0f },
            { "scale_1.5", 1.5f },
            { "scale_2.0", 2.0f },
        };

        constexpr MainWidthSpec kMainWidths[] = {
            { 1280, 720,  "main_view_1280x720.png" },
            { 1920, 1080, "main_view_1920x1080.png" },
            { 2560, 1440, "main_view_2560x1440.png" },
        };

        bool writePng(const juce::Image& image, const juce::File& file)
        {
            if (!image.isValid())
                return false;

            file.getParentDirectory().createDirectory();
            file.deleteFile();
            juce::FileOutputStream stream(file);
            if (!stream.openedOk())
                return false;

            juce::PNGImageFormat png;
            return png.writeImageToStream(image, stream);
        }

        bool renderComponent(juce::Component& component, const juce::File& file, float scaleFactor)
        {
            const auto r = component.getLocalBounds();
            if (r.isEmpty())
                return false;

            const int w = juce::roundToInt(scaleFactor * static_cast<float>(r.getWidth()));
            const int h = juce::roundToInt(scaleFactor * static_cast<float>(r.getHeight()));
            juce::Image image(component.isOpaque() ? juce::Image::RGB : juce::Image::ARGB,
                              w, h, true, juce::SoftwareImageType{});
            juce::Graphics g(image);
            if (w != r.getWidth() || h != r.getHeight())
                g.addTransform(juce::AffineTransform::scale(
                    static_cast<float>(w) / static_cast<float>(r.getWidth()),
                    static_cast<float>(h) / static_cast<float>(r.getHeight())));
            component.paintEntireComponent(g, true);
            return writePng(image, file);
        }

        class BackdropHost : public juce::Component
        {
        public:
            BackdropHost(juce::Component& child, juce::Colour background, int width, int height)
                : childComponent(child), bgColour(background)
            {
                addAndMakeVisible(childComponent);
                setSize(width, height);
            }

            void resized() override
            {
                childComponent.setBounds(getLocalBounds());
            }

            void paint(juce::Graphics& g) override
            {
                g.fillAll(bgColour);
            }

        private:
            juce::Component& childComponent;
            juce::Colour bgColour;
        };

        class PopupMenuCanvas : public juce::Component
        {
        public:
            PopupMenuCanvas(const juce::PopupMenu& menu, juce::LookAndFeel& lf)
                : lookAndFeel(lf)
            {
                setLookAndFeel(&lookAndFeel);
                const int border = lookAndFeel.getPopupMenuBorderSize();
                int maxW = 160;
                int y = border;

                juce::PopupMenu::MenuItemIterator it(menu);
                while (it.next())
                {
                    const auto& item = it.getItem();
                    Entry entry;
                    entry.item = item;

                    int itemW = 0;
                    int itemH = 0;
                    if (item.isSectionHeader)
                    {
                        lookAndFeel.getIdealPopupMenuSectionHeaderSizeWithOptions(item.text, -1, itemW, itemH, {});
                    }
                    else
                    {
                        lookAndFeel.getIdealPopupMenuItemSize(
                            item.text, item.isSeparator, 0, itemW, itemH);
                    }

                    entry.area = { border, y, itemW, itemH };
                    maxW = juce::jmax(maxW, itemW);
                    y += itemH;
                    entries.push_back(std::move(entry));
                }

                for (auto& e : entries)
                    e.area.setWidth(maxW);

                setSize(maxW + border * 2, y + border);
            }

            ~PopupMenuCanvas() override
            {
                setLookAndFeel(nullptr);
            }

            void paint(juce::Graphics& g) override
            {
                lookAndFeel.drawPopupMenuBackgroundWithOptions(g, getWidth(), getHeight(), {});
                const juce::PopupMenu::Options opts;
                for (const auto& entry : entries)
                {
                    if (entry.item.isSectionHeader)
                    {
                        lookAndFeel.drawPopupMenuSectionHeaderWithOptions(
                            g, entry.area, entry.item.text, opts);
                    }
                    else
                    {
                        lookAndFeel.drawPopupMenuItemWithOptions(
                            g, entry.area, false, entry.item, opts);
                    }
                }
            }

        private:
            struct Entry
            {
                juce::PopupMenu::Item item;
                juce::Rectangle<int> area;
            };

            juce::LookAndFeel& lookAndFeel;
            std::vector<Entry> entries;
        };

        class MaximizedDialogPlacementPreview final : public juce::Component
        {
        public:
            MaximizedDialogPlacementPreview(MainView& mainViewRef,
                                            control::ControlServer& server,
                                            int workWidth,
                                            int workHeight)
                : dialog(server),
                  workArea(0, 0, workWidth, workHeight)
            {
                mainViewRef.setSize(workWidth, workHeight);
                backdropSnapshot = juce::Image(
                    mainViewRef.isOpaque() ? juce::Image::RGB : juce::Image::ARGB,
                    workWidth, workHeight, true, juce::SoftwareImageType{});
                {
                    juce::Graphics bg(backdropSnapshot);
                    mainViewRef.paintEntireComponent(bg, true);
                }

                const juce::BorderSize<int> frame(32, 8, 8, 8);
                const auto clamped = WindowBounds::computeClampedBounds(
                    workArea,
                    workArea,
                    { dialog.getWidth(), dialog.getHeight() },
                    frame);
                outerBounds = clamped.outerBounds;
                clientBounds = clamped.clientBounds;

                addAndMakeVisible(dialog);
                dialog.setBounds(clientBounds);

                setSize(workWidth, workHeight);
            }

            void paint(juce::Graphics& g) override
            {
                if (backdropSnapshot.isValid())
                    g.drawImageAt(backdropSnapshot, 0, 0);
            }

            void paintOverChildren(juce::Graphics& g) override
            {
                // Draw the native-style outer frame and title bar around the dialog client area
                g.setColour(tokens::colour(tokens::legacy::preview_frame_bg));
                g.fillRect(outerBounds.getX(), outerBounds.getY(), outerBounds.getWidth(), clientBounds.getY() - outerBounds.getY());
                g.fillRect(outerBounds.getX(), clientBounds.getY(), clientBounds.getX() - outerBounds.getX(), outerBounds.getBottom() - clientBounds.getY());
                g.fillRect(clientBounds.getRight(), clientBounds.getY(), outerBounds.getRight() - clientBounds.getRight(), outerBounds.getBottom() - clientBounds.getY());
                g.fillRect(clientBounds.getX(), clientBounds.getBottom(), clientBounds.getWidth(), outerBounds.getBottom() - clientBounds.getBottom());

                g.setColour(tokens::colour(tokens::legacy::subtitle_dark));
                g.drawRect(outerBounds, 1);

                auto titleArea = outerBounds.withHeight(clientBounds.getY() - outerBounds.getY()).reduced(10, 0);
                g.setColour(tokens::colour(tokens::shell::text_primary));
                g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
                g.drawText("DSD Mixer - Remote Control Surface & Pairing",
                           titleArea.withTrimmedRight(32), juce::Justification::centredLeft, true);

                auto closeBtn = titleArea.removeFromRight(24).reduced(2, 6);
                g.setColour(tokens::colour(tokens::shell::text_secondary));
                g.drawLine(static_cast<float>(closeBtn.getX()), static_cast<float>(closeBtn.getY()),
                           static_cast<float>(closeBtn.getRight()), static_cast<float>(closeBtn.getBottom()), 1.4f);
                g.drawLine(static_cast<float>(closeBtn.getRight()), static_cast<float>(closeBtn.getY()),
                           static_cast<float>(closeBtn.getX()), static_cast<float>(closeBtn.getBottom()), 1.4f);
            }

        private:
            juce::Image backdropSnapshot;
            ControlServerDialog dialog;
            juce::Rectangle<int> workArea;
            juce::Rectangle<int> outerBounds;
            juce::Rectangle<int> clientBounds;
        };

        juce::File resolveDirectoryArg(const juce::String& raw)
        {
            const auto trimmed = raw.unquoted().trim();
            if (trimmed.isEmpty())
                return juce::File::getCurrentWorkingDirectory();
            if (juce::File::isAbsolutePath(trimmed))
                return juce::File(trimmed);
            return juce::File::getCurrentWorkingDirectory().getChildFile(trimmed);
        }
    } // namespace

    bool parseOutputDirectory(const juce::StringArray& args, juce::File& outDir)
    {
        for (int i = 0; i < args.size(); ++i)
        {
            const auto& arg = args[i];
            if (arg == "--snapshot")
            {
                if (i + 1 < args.size() && !args[i + 1].startsWith("--"))
                    outDir = resolveDirectoryArg(args[i + 1]);
                else
                    outDir = juce::File::getCurrentWorkingDirectory();
                return true;
            }
            if (arg.startsWith("--snapshot="))
            {
                outDir = resolveDirectoryArg(arg.fromFirstOccurrenceOf("=", false, false));
                return true;
            }
        }
        return false;
    }

    bool renderAll(const juce::File& outDir,
                   MainView& mainView,
                   TopBar& topBar,
                   DSDSystemTray& tray,
                   AudioDeviceManager& deviceManager,
                   AudioEngine& audioEngine,
                   control::ControlServer* controlServer)
    {
        if (!outDir.createDirectory())
            return false;

        bool allOk = true;
        auto* firstChannel = audioEngine.getChannelManager().getChannel(0);
        if (firstChannel == nullptr)
            return false;

        // 1. Clean-state channel strip + main view across widths and scales
        const auto origBounds = mainView.getBounds();
        mainView.updateAllUI();

        for (const auto& scale : kScales)
        {
            const auto scaleDir = outDir.getChildFile(scale.folder);
            scaleDir.createDirectory();

            mainView.setSize(1360, 720);
            if (auto* firstStrip = mainView.getFirstChannelStrip())
                allOk = renderComponent(*firstStrip, scaleDir.getChildFile("channel_strip.png"), scale.factor) && allOk;

            for (const auto& w : kMainWidths)
            {
                mainView.setSize(w.width, w.height);
                allOk = renderComponent(mainView, scaleDir.getChildFile(w.fileName), scale.factor) && allOk;
            }
        }
        mainView.setBounds(origBounds);

        // 2. Dialogs & menus (constructed once, snapped across all scales)
        juce::AudioDeviceSelectorComponent audioDeviceDlg(
            deviceManager.getJuceManager(), 1, 16, 1, 8, false, false, false, false);
        BackdropHost audioDeviceHost(audioDeviceDlg, DSDLookAndFeel::getConsoleDarkBg(), 520, 440);

        RoutingMatrixDialog routingDlg(
            audioEngine.getRoutingEngine(), audioEngine.getChannelManager(), audioEngine.getOutputManager());
        PerformanceMonitorDialog perfDlg(audioEngine);
        StageInspectorDialog stageDlg(
            audioEngine.getChannelManager(), audioEngine.getOutputManager(), audioEngine.getScheduler());
        ScenesDialog scenesDlg(audioEngine);
        AutoDuckDialog autoDuckDlg(audioEngine);
        LoudnessDialog loudnessDlg(audioEngine);
        PluginRackDialog rackEmptyDlg(*firstChannel);

        std::unique_ptr<ControlServerDialog> controlDlg;
        if (controlServer != nullptr)
        {
            // Keep Remote dialog PIN, pairing code, and security log deterministic in --snapshot (G-UI-2).
            controlServer->setPin("482915");
            controlServer->getClientManager().setActivePairingCodeForSnapshot("SNAPSHOT-QR-00");
            controlServer->getClientManager().clearFailedAuthLog();
            controlDlg = std::make_unique<ControlServerDialog>(*controlServer);
        }

        auto& lf = juce::LookAndFeel::getDefaultLookAndFeel();
        PopupMenuCanvas toolsMenuCanvas(topBar.buildToolsMenu(), lf);
        PopupMenuCanvas trayMenuCanvas(tray.buildContextMenu(), lf);

        for (const auto& scale : kScales)
        {
            const auto scaleDir = outDir.getChildFile(scale.folder);
            allOk = renderComponent(audioDeviceHost, scaleDir.getChildFile("audio_device.png"), scale.factor) && allOk;
            allOk = renderComponent(routingDlg, scaleDir.getChildFile("routing_matrix.png"), scale.factor) && allOk;
            allOk = renderComponent(perfDlg, scaleDir.getChildFile("performance_monitor.png"), scale.factor) && allOk;
            allOk = renderComponent(stageDlg, scaleDir.getChildFile("stage_meters.png"), scale.factor) && allOk;
            allOk = renderComponent(scenesDlg, scaleDir.getChildFile("scenes.png"), scale.factor) && allOk;
            allOk = renderComponent(autoDuckDlg, scaleDir.getChildFile("auto_duck.png"), scale.factor) && allOk;
            allOk = renderComponent(loudnessDlg, scaleDir.getChildFile("loudness.png"), scale.factor) && allOk;
            allOk = renderComponent(rackEmptyDlg, scaleDir.getChildFile("plugin_rack_empty.png"), scale.factor) && allOk;
            if (controlDlg != nullptr)
                allOk = renderComponent(*controlDlg, scaleDir.getChildFile("control_server.png"), scale.factor) && allOk;
            allOk = renderComponent(toolsMenuCanvas, scaleDir.getChildFile("tools_menu.png"), scale.factor) && allOk;
            allOk = renderComponent(trayMenuCanvas, scaleDir.getChildFile("tray_menu.png"), scale.factor) && allOk;

            if (controlServer != nullptr)
            {
                const int workW = juce::roundToInt(1920.0f / scale.factor);
                const int workH = juce::roundToInt(1032.0f / scale.factor);
                MaximizedDialogPlacementPreview clampedPreview(mainView, *controlServer, workW, workH);
                allOk = renderComponent(clampedPreview, scaleDir.getChildFile("dialog_clamped_maximized.png"), scale.factor) && allOk;
            }
        }
        mainView.setBounds(origBounds);

        // 3. Plugin Rack with DSD EQ + DSD EQ editor (cleanly removed afterwards)
        juce::PluginDescription eqDesc;
        for (const auto& desc : BuiltInPlugins::getDescriptions())
        {
            if (desc.fileOrIdentifier == BuiltInPlugins::kEqId)
            {
                eqDesc = desc;
                break;
            }
        }

        juce::String loadErr;
        auto eqPlugin = PluginManager::getInstance().loadPlugin(eqDesc, loadErr);
        if (eqPlugin != nullptr)
        {
            const auto eqId = firstChannel->getPluginRack().addPlugin(std::move(eqPlugin), eqDesc.name);
            PluginRackDialog rackEqDlg(*firstChannel);

            std::unique_ptr<juce::AudioProcessorEditor> eqEditor;
            if (auto* slot = firstChannel->getPluginRack().getSlotById(eqId); slot != nullptr && slot->instance != nullptr)
                eqEditor.reset(slot->instance->createEditorIfNeeded());

            std::unique_ptr<BackdropHost> eqEditorHost;
            if (eqEditor != nullptr)
            {
                const int ew = juce::jmax(240, eqEditor->getWidth());
                const int eh = juce::jmax(180, eqEditor->getHeight());
                eqEditorHost = std::make_unique<BackdropHost>(*eqEditor, tokens::colour(tokens::legacy::editor_window_bg), ew, eh);
            }

            for (const auto& scale : kScales)
            {
                const auto scaleDir = outDir.getChildFile(scale.folder);
                allOk = renderComponent(rackEqDlg, scaleDir.getChildFile("plugin_rack_eq.png"), scale.factor) && allOk;
                if (eqEditorHost != nullptr)
                    allOk = renderComponent(*eqEditorHost, scaleDir.getChildFile("dsd_eq_editor.png"), scale.factor) && allOk;
            }

            eqEditorHost.reset();
            eqEditor.reset();
            firstChannel->getPluginRack().removePluginById(eqId);
        }
        else
        {
            allOk = false;
        }

        return allOk;
    }
} // namespace dsd::SnapshotGallery
