#include "UI/ControlServerDialog.h"
#include "UI/DSDLookAndFeel.h"
#include "UI/DSDTokens.h"
#include "Session/AppSettings.h"
#include <juce_core/juce_core.h>
#include <qrcodegen.hpp>

namespace dsd
{
    void ControlServerDialog::QrCodePreview::setPayload(const juce::String& payload)
    {
        if (payload == currentPayload)
            return;
        currentPayload = payload;
        modules.clear();
        qrSize = 0;
        if (payload.isNotEmpty())
        {
            const auto qr = qrcodegen::QrCode::encodeText(payload.toRawUTF8(), qrcodegen::QrCode::Ecc::MEDIUM);
            qrSize = qr.getSize();
            modules.reserve(static_cast<size_t>(qrSize * qrSize));
            for (int y = 0; y < qrSize; ++y)
                for (int x = 0; x < qrSize; ++x)
                    modules.push_back(qr.getModule(x, y) ? 1u : 0u);
        }
        repaint();
    }

    void ControlServerDialog::QrCodePreview::paint(juce::Graphics& g)
    {
        g.fillAll(tokens::colour(tokens::legacy::white));
        if (qrSize <= 0 || modules.size() != static_cast<size_t>(qrSize * qrSize))
            return;

        const int quiet = 2;
        const int totalModules = qrSize + quiet * 2;
        const float avail = static_cast<float>(juce::jmin(getWidth(), getHeight()));
        const float cell = avail / static_cast<float>(totalModules);
        const float ox = (static_cast<float>(getWidth()) - avail) * 0.5f;
        const float oy = (static_cast<float>(getHeight()) - avail) * 0.5f;

        g.setColour(tokens::colour(tokens::legacy::black));
        for (int y = 0; y < qrSize; ++y)
        {
            for (int x = 0; x < qrSize; ++x)
            {
                if (modules[static_cast<size_t>(y * qrSize + x)] != 0u)
                {
                    g.fillRect(ox + static_cast<float>(x + quiet) * cell,
                               oy + static_cast<float>(y + quiet) * cell,
                               cell, cell);
                }
            }
        }
    }
    ControlServerDialog::ControlServerDialog(control::ControlServer& server)
        : serverRef(server)
    {
        // 1. Header
        titleLabel.setText("DSD CONTROL SURFACE - SERVER & PAIRING", juce::dontSendNotification);
        titleLabel.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        titleLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::title_dark));
        addAndMakeVisible(titleLabel);

        subtitleLabel.setText("DSDCP v1 WebSocket Remote Control for Samsung Galaxy A9 and Touch Devices", juce::dontSendNotification);
        subtitleLabel.setFont(juce::FontOptions(11.0f));
        subtitleLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::subtitle_dark));
        addAndMakeVisible(subtitleLabel);

        // Server Status Badge
        serverStatusBadge.setJustificationType(juce::Justification::centred);
        serverStatusBadge.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        addAndMakeVisible(serverStatusBadge);

        // Toggle Server Button (uses OnButton.png / OffButton.png via DSDLookAndFeel)
        toggleServerBtn.onClick = [this]() { toggleServerRunning(); };
        addAndMakeVisible(toggleServerBtn);

        // Port Configuration
        portLabel.setText("PORT:", juce::dontSendNotification);
        portLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        portLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::metal::text_primary));
        addAndMakeVisible(portLabel);

        portEditor.setText(juce::String(serverRef.getPort()), juce::dontSendNotification);
        portEditor.setFont(juce::FontOptions(12.0f));
        portEditor.setInputRestrictions(5, "0123456789");
        portEditor.setColour(juce::TextEditor::backgroundColourId, tokens::colour(tokens::legacy::input_bg));
        portEditor.setColour(juce::TextEditor::textColourId, tokens::colour(tokens::legacy::white));
        portEditor.setColour(juce::TextEditor::outlineColourId, tokens::colour(tokens::legacy::input_border));
        addAndMakeVisible(portEditor);

        applyPortBtn.onClick = [this]() { applyPort(); };
        addAndMakeVisible(applyPortBtn);

        // 2. Network Section
        networkSectionLabel.setText("NETWORK CONNECTION INFO", juce::dontSendNotification);
        networkSectionLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        networkSectionLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getAccentBlue());
        addAndMakeVisible(networkSectionLabel);

        bindLabel.setText("INTERFACE:", juce::dontSendNotification);
        bindLabel.setFont(juce::FontOptions(10.5f, juce::Font::bold));
        bindLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::metal::text_primary));
        addAndMakeVisible(bindLabel);

        bindInterfaceCombo.setColour(juce::ComboBox::backgroundColourId, tokens::colour(tokens::legacy::input_bg));
        bindInterfaceCombo.setColour(juce::ComboBox::textColourId, tokens::colour(tokens::legacy::white));
        bindInterfaceCombo.setColour(juce::ComboBox::outlineColourId, tokens::colour(tokens::legacy::input_border));
        bindInterfaceCombo.onChange = [this]() { applyBindInterface(); };
        addAndMakeVisible(bindInterfaceCombo);
        populateBindInterfaces();

        ipAddressesLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        ipAddressesLabel.setJustificationType(juce::Justification::topLeft);
        ipAddressesLabel.setBorderSize(juce::BorderSize<int>(6, 8, 6, 8));
        ipAddressesLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::terminal_green));
        ipAddressesLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::terminal_bg));
        ipAddressesLabel.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::terminal_border));
        addAndMakeVisible(ipAddressesLabel);

        instructionLabel.setText("Ensure the Samsung Galaxy A9 is connected to the same local Wi-Fi or USB network.\nEnter one of the above WebSocket URLs in the A9 control client.", juce::dontSendNotification);
        instructionLabel.setFont(juce::FontOptions(10.5f));
        instructionLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::instruction_dark));
        addAndMakeVisible(instructionLabel);

        addAndMakeVisible(qrPreview);

        // 3. PIN Pairing Section
        pinSectionLabel.setText("SECURITY & PIN PAIRING", juce::dontSendNotification);
        pinSectionLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        pinSectionLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::warn_rust));
        addAndMakeVisible(pinSectionLabel);

        pinDisplayLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 24.0f, juce::Font::bold));
        pinDisplayLabel.setJustificationType(juce::Justification::centred);
        pinDisplayLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::pin_card_bg));
        pinDisplayLabel.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::amber_border));
        pinDisplayLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::amber_text));
        addAndMakeVisible(pinDisplayLabel);

        regenPinBtn.onClick = [this]() { generateNewRandomPin(); };
        addAndMakeVisible(regenPinBtn);

        customPinEditor.setFont(juce::FontOptions(12.0f));
        customPinEditor.setInputRestrictions(12, "0123456789");
        customPinEditor.setTextToShowWhenEmpty("6-12 digit PIN", tokens::colour(tokens::legacy::muted_slate));
        customPinEditor.setColour(juce::TextEditor::backgroundColourId, tokens::colour(tokens::legacy::input_bg));
        customPinEditor.setColour(juce::TextEditor::textColourId, tokens::colour(tokens::legacy::white));
        customPinEditor.setColour(juce::TextEditor::outlineColourId, tokens::colour(tokens::legacy::input_border));
        addAndMakeVisible(customPinEditor);

        setPinBtn.onClick = [this]() { applyCustomPin(); };
        addAndMakeVisible(setPinBtn);

        // 4. Connected Devices Section
        clientsSectionLabel.setText("CONNECTED REMOTE DEVICES", juce::dontSendNotification);
        clientsSectionLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        clientsSectionLabel.setColour(juce::Label::textColourId, DSDLookAndFeel::getAccentBlue());
        addAndMakeVisible(clientsSectionLabel);

        noClientsLabel.setText("No remote devices currently connected.\nOpen the A9 control interface and enter the pairing PIN above.", juce::dontSendNotification);
        noClientsLabel.setFont(juce::FontOptions(11.5f));
        noClientsLabel.setJustificationType(juce::Justification::centred);
        noClientsLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::muted_slate));
        noClientsLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::terminal_bg));
        noClientsLabel.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::terminal_border));
        addAndMakeVisible(noClientsLabel);

        clientsViewport.setViewedComponent(&clientsContainer, false);
        clientsViewport.setScrollBarsShown(true, false);
        addAndMakeVisible(clientsViewport);

        failedAuthSectionLabel.setText("FAILED AUTHENTICATION LOG", juce::dontSendNotification);
        failedAuthSectionLabel.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        failedAuthSectionLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::warn_rust));
        addAndMakeVisible(failedAuthSectionLabel);

        failedAuthLogLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 10.5f, juce::Font::plain));
        failedAuthLogLabel.setJustificationType(juce::Justification::topLeft);
        failedAuthLogLabel.setBorderSize(juce::BorderSize<int>(6, 8, 6, 8));
        failedAuthLogLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::shell::text_secondary));
        failedAuthLogLabel.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::terminal_bg));
        failedAuthLogLabel.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::terminal_border));
        addAndMakeVisible(failedAuthLogLabel);

        updateStatusUI();
        updateClientsList();

        startTimerHz(2); // 2Hz refresh for UI
        setSize(580, 620);
    }

    ControlServerDialog::~ControlServerDialog()
    {
        stopTimer();
    }

    void ControlServerDialog::timerCallback()
    {
        updateStatusUI();
        updateClientsList();
    }

    void ControlServerDialog::updateStatusUI()
    {
        const bool running = serverRef.isRunning();
        const int port = serverRef.getPort();

        if (running)
        {
            serverStatusBadge.setText(juce::String::formatted("[ONLINE] SERVER RUNNING (PORT %d)", port), juce::dontSendNotification);
            serverStatusBadge.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::badge_green_bg));
            serverStatusBadge.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::badge_green_border));
            serverStatusBadge.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::terminal_green));
            toggleServerBtn.setButtonText("STOP SERVER");
            toggleServerBtn.setToggleState(true, juce::dontSendNotification);
        }
        else
        {
            serverStatusBadge.setText("[OFFLINE] SERVER STOPPED", juce::dontSendNotification);
            serverStatusBadge.setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::badge_red_bg));
            serverStatusBadge.setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::badge_red_border));
            serverStatusBadge.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::badge_red_text));
            toggleServerBtn.setButtonText("START SERVER");
            toggleServerBtn.setToggleState(false, juce::dontSendNotification);
        }

        const std::string boundHost = serverRef.getBoundHost();
        auto ips = juce::IPAddress::getAllAddresses(false);
        juce::String ipText;
        if (boundHost == "0.0.0.0")
        {
            ipText = "All Interfaces WebSocket Endpoints (0.0.0.0):\n";
            int validCount = 0;
            for (const auto& ip : ips)
            {
                if (!control::ControlServer::isPrivateLanIPv4(ip))
                    continue;
                ipText += "  * ws://" + ip.toString() + ":" + juce::String(port) + "\n";
                ++validCount;
            }
            if (validCount == 0)
                ipText += "  * ws://127.0.0.1:" + juce::String(port) + "\n";
        }
        else
        {
            ipText = "Bound WebSocket Endpoint (" + juce::String(boundHost) + "):\n";
            ipText += "  * ws://" + juce::String(boundHost) + ":" + juce::String(port) + "\n";
        }

        ipAddressesLabel.setText(ipText.trimEnd(), juce::dontSendNotification);
        qrPreview.setPayload(serverRef.getPairingQrPayload());

        juce::String pin = serverRef.getPin();
        // Format with spaces for readability; slightly smaller font for 7-12 digit PINs
        pinDisplayLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(),
                                                  pin.length() <= 6 ? 24.0f : 17.0f,
                                                  juce::Font::bold));
        juce::String spacedPin;
        for (int i = 0; i < pin.length(); ++i)
        {
            spacedPin += pin.substring(i, i + 1);
            if (i < pin.length() - 1)
                spacedPin += (pin.length() <= 6 ? "  " : " ");
        }
        pinDisplayLabel.setText(spacedPin, juce::dontSendNotification);

        const auto failed = serverRef.getClientManager().getFailedAuthLog();
        const int lockedCount = serverRef.getClientManager().getLockedOutAddressCount();
        if (failed.empty())
        {
            failedAuthLogLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::shell::text_secondary));
            failedAuthLogLabel.setText("No failed authentication attempts recorded.", juce::dontSendNotification);
        }
        else
        {
            failedAuthLogLabel.setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::fail_log_red));
            juce::String logText = juce::String::formatted("Failed attempts: %d (locked addresses: %d)\n",
                                                           static_cast<int>(failed.size()), lockedCount);
            const size_t start = failed.size() > 3 ? failed.size() - 3 : 0;
            for (size_t i = failed.size(); i-- > start;)
            {
                const auto& e = failed[i];
                logText += "  " + juce::String(e.timestampUtc) + "  " + juce::String(e.address)
                         + " [" + juce::String(e.reason) + " #" + juce::String(e.consecutiveFailures)
                         + (e.lockoutSeconds > 0 ? (", lock " + juce::String(e.lockoutSeconds) + "s") : "")
                         + "]\n";
            }
            failedAuthLogLabel.setText(logText.trimEnd(), juce::dontSendNotification);
        }
    }

    void ControlServerDialog::populateBindInterfaces()
    {
        comboBindHosts.clear();
        bindInterfaceCombo.clear(juce::dontSendNotification);

        int itemId = 1;
        const auto lanIps = control::ControlServer::getPrivateLanIPv4Addresses();
        for (const auto& ip : lanIps)
        {
            comboBindHosts.push_back(ip);
            bindInterfaceCombo.addItem(juce::String(ip) + " (Private LAN)", itemId++);
        }

        comboBindHosts.push_back("127.0.0.1");
        bindInterfaceCombo.addItem("127.0.0.1 (Localhost only)", itemId++);

        comboBindHosts.push_back("0.0.0.0");
        bindInterfaceCombo.addItem("0.0.0.0 (All interfaces)", itemId++);

        const std::string active = serverRef.isRunning()
            ? serverRef.getBoundHost()
            : control::ControlServer::sanitizeBindInterface(
                  AppSettings::getInstance().getRemoteServerBindInterface().trim().toStdString());
        int selectedIdx = 0;
        for (size_t i = 0; i < comboBindHosts.size(); ++i)
        {
            if (comboBindHosts[i] == active)
            {
                selectedIdx = static_cast<int>(i);
                break;
            }
        }
        bindInterfaceCombo.setSelectedId(selectedIdx + 1, juce::dontSendNotification);
    }

    void ControlServerDialog::applyBindInterface()
    {
        const int idx = bindInterfaceCombo.getSelectedId() - 1;
        if (idx < 0 || idx >= static_cast<int>(comboBindHosts.size()))
            return;

        const std::string host = comboBindHosts[static_cast<size_t>(idx)];
        AppSettings::getInstance().setRemoteServerBindInterface(juce::String(host));

        if (serverRef.isRunning())
        {
            int p = portEditor.getText().getIntValue();
            if (p <= 0 || p > 65535)
                p = serverRef.getPort();
            serverRef.stop();
            serverRef.start(p, host);
        }
        updateStatusUI();
        updateClientsList();
    }

    void ControlServerDialog::updateClientsList()
    {
        auto clients = serverRef.getAllClients();
        const bool hasClients = !clients.empty();

        noClientsLabel.setVisible(!hasClients);
        clientsViewport.setVisible(hasClients);

        if (!hasClients)
        {
            clientRows.clear();
            clientsContainer.removeAllChildren();
            return;
        }

        // Rebuild or resize client rows
        const int rowHeight = 36;
        const int totalHeight = static_cast<int>(clients.size()) * rowHeight;
        clientsContainer.setSize(clientsViewport.getWidth() > 0 ? clientsViewport.getWidth() - 10 : 540, totalHeight);

        clientRows.resize(clients.size());

        for (size_t i = 0; i < clients.size(); ++i)
        {
            const auto& c = clients[i];
            auto& row = clientRows[i];

            if (!row.nameLabel)
            {
                row.nameLabel = std::make_unique<juce::Label>();
                row.nameLabel->setFont(juce::FontOptions(12.0f, juce::Font::bold));
                row.nameLabel->setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::white));
                clientsContainer.addAndMakeVisible(row.nameLabel.get());

                row.idLabel = std::make_unique<juce::Label>();
                row.idLabel->setFont(juce::FontOptions(10.0f));
                row.idLabel->setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::muted_gray));
                clientsContainer.addAndMakeVisible(row.idLabel.get());

                row.statusBadge = std::make_unique<juce::Label>();
                row.statusBadge->setFont(juce::FontOptions(10.0f, juce::Font::bold));
                row.statusBadge->setJustificationType(juce::Justification::centred);
                clientsContainer.addAndMakeVisible(row.statusBadge.get());

                row.subLabel = std::make_unique<juce::Label>();
                row.subLabel->setFont(juce::FontOptions(10.0f));
                row.subLabel->setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::muted_silver));
                clientsContainer.addAndMakeVisible(row.subLabel.get());
            }

            row.nameLabel->setText(juce::String(c->name) + " (" + control::roleToString(c->role) + ")", juce::dontSendNotification);
            row.idLabel->setText("ID: " + juce::String(c->clientId), juce::dontSendNotification);

            if (c->authenticated)
            {
                row.statusBadge->setText("AUTH OK", juce::dontSendNotification);
                row.statusBadge->setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::badge_green_bg));
                row.statusBadge->setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::badge_green_border));
                row.statusBadge->setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::terminal_green));
            }
            else
            {
                row.statusBadge->setText("PENDING PIN", juce::dontSendNotification);
                row.statusBadge->setColour(juce::Label::backgroundColourId, tokens::colour(tokens::legacy::badge_amber_bg));
                row.statusBadge->setColour(juce::Label::outlineColourId, tokens::colour(tokens::legacy::amber_border));
                row.statusBadge->setColour(juce::Label::textColourId, tokens::colour(tokens::legacy::amber_text));
            }

            juce::String subStr = "Events: " + juce::String(static_cast<int>(c->subscriptions.size()));
            if (c->meteringSubscribed)
                subStr += " | Meters: " + juce::String(c->meterIntervalMs) + "ms";
            else
                subStr += " | Meters: off";
            row.subLabel->setText(subStr, juce::dontSendNotification);

            const int y = static_cast<int>(i) * rowHeight;
            const int w = clientsContainer.getWidth();
            row.nameLabel->setBounds(8, y + 2, 220, 18);
            row.idLabel->setBounds(8, y + 18, 220, 16);
            row.statusBadge->setBounds(240, y + 6, 88, 22);
            row.subLabel->setBounds(340, y + 6, w - 348, 22);
        }
    }

    void ControlServerDialog::generateNewRandomPin()
    {
        serverRef.setPin(juce::String(control::ClientManager::generateRandomPin(6)));
        updateStatusUI();
    }

    void ControlServerDialog::applyCustomPin()
    {
        const auto custom = customPinEditor.getText().trim();
        if (serverRef.setPin(custom))
        {
            customPinEditor.clear();
            updateStatusUI();
        }
    }

    void ControlServerDialog::toggleServerRunning()
    {
        if (serverRef.isRunning())
        {
            serverRef.stop();
        }
        else
        {
            int p = portEditor.getText().getIntValue();
            if (p <= 0 || p > 65535)
                p = control::DSDCP_DEFAULT_PORT;
            const int idx = bindInterfaceCombo.getSelectedId() - 1;
            const std::string host = (idx >= 0 && idx < static_cast<int>(comboBindHosts.size()))
                ? comboBindHosts[static_cast<size_t>(idx)]
                : control::ControlServer::getDefaultLanBindAddress();
            serverRef.start(p, host);
        }
        updateStatusUI();
        updateClientsList();
    }

    void ControlServerDialog::applyPort()
    {
        int p = portEditor.getText().getIntValue();
        if (p > 0 && p <= 65535)
        {
            if (serverRef.isRunning())
            {
                const std::string host = serverRef.getBoundHost();
                serverRef.stop();
                serverRef.start(p, host);
            }
            updateStatusUI();
        }
    }

    void ControlServerDialog::resized()
    {
        const int pad = 16;
        int y = pad;
        const int w = getWidth() - (pad * 2);

        // Header
        titleLabel.setBounds(pad, y, w, 22);
        y += 22;
        subtitleLabel.setBounds(pad, y, w, 16);
        y += 24;

        // Server Status & Toggle (total width w = 548)
        serverStatusBadge.setBounds(pad, y, 232, 28);
        toggleServerBtn.setBounds(pad + 240, y, 114, 28);

        portLabel.setBounds(pad + 362, y + 4, 42, 20);
        portEditor.setBounds(pad + 406, y, 56, 28);
        applyPortBtn.setBounds(pad + 468, y, 80, 28);
        y += 36;

        // Network Info Pod + QR Code Preview
        networkSectionLabel.setBounds(pad, y, w, 18);
        y += 20;
        const int qrSizePx = 88;
        const int leftNetW = w - qrSizePx - 10;
        bindLabel.setBounds(pad, y + 3, 76, 20);
        bindInterfaceCombo.setBounds(pad + 80, y, leftNetW - 80, 26);
        qrPreview.setBounds(pad + w - qrSizePx, y, qrSizePx, qrSizePx);
        y += 30;
        ipAddressesLabel.setBounds(pad, y, leftNetW, 56);
        y += 60;
        instructionLabel.setBounds(pad, y, w, 28);
        y += 32;

        // PIN Security Pod
        pinSectionLabel.setBounds(pad, y, w, 18);
        y += 20;

        pinDisplayLabel.setBounds(pad, y, 214, 36);
        regenPinBtn.setBounds(pad + 222, y + 4, 136, 28);
        customPinEditor.setBounds(pad + 366, y + 4, 94, 28);
        setPinBtn.setBounds(pad + 468, y + 4, 80, 28);
        y += 42;

        // Connected Devices & Security Log Pods
        clientsSectionLabel.setBounds(pad, y, w, 18);
        y += 22;

        const int logHeaderH = 18;
        const int logBoxH = 88;
        const int clientsBoxH = juce::jmax(80, getHeight() - y - pad - logHeaderH - logBoxH - 10);
        noClientsLabel.setBounds(pad, y, w, clientsBoxH);
        clientsViewport.setBounds(pad, y, w, clientsBoxH);
        y += clientsBoxH + 8;

        failedAuthSectionLabel.setBounds(pad, y, w, logHeaderH);
        y += 20;
        failedAuthLogLabel.setBounds(pad, y, w, logBoxH);
    }

    void ControlServerDialog::paint(juce::Graphics& g)
    {
        auto bounds = getLocalBounds().toFloat();
        g.fillAll(DSDLookAndFeel::getConsoleDarkBg());

        // Inner panels / dividers
        g.setColour(tokens::colour(tokens::legacy::divider_steel));
        g.drawRect(bounds, 1.0f);
    }

} // namespace dsd
