/**
 * DSD Mixer Web Client (Tablet Mixer + Button Deck over DSDCP v2)
 */

const BANKS = [
    { id: 'ch1', label: 'Ch 1-8', kind: 'channel', start: 0, count: 8 },
    { id: 'ch2', label: 'Ch 9-16', kind: 'channel', start: 8, count: 8 },
    { id: 'ch3', label: 'Ch 17-24', kind: 'channel', start: 16, count: 8 },
    { id: 'ch4', label: 'Ch 25-32', kind: 'channel', start: 24, count: 8 },
    { id: 'grp', label: 'Groups', kind: 'grp', start: 0, count: 4 },
    { id: 'vca', label: 'VCAs', kind: 'vca', start: 0, count: 4 },
    { id: 'aux', label: 'Aux', kind: 'aux', start: 0, count: 8 },
    { id: 'mtx', label: 'Matrix', kind: 'mtx', start: 0, count: 8 },
    { id: 'out', label: 'Outputs', kind: 'out', start: 0, count: 8 },
    { id: 'master', label: 'Master/Mon', kind: 'masterMon', start: 0, count: 2 }
];

const state = {
    client: new DSDCPClient({ clientName: 'DSD Web Remote', clientType: 'tablet' }),
    layout: 'tablet', // 'tablet' | 'deck'
    bankId: 'ch1',
    channelCount: 16,
    transportMode: 'wifi',
    presets: [
        { id: 'mode.singing', name: 'Singing', isBuiltInMode: true, active: false },
        { id: 'mode.chat', name: 'Chat', isBuiltInMode: true, active: false },
        { id: 'mode.narrator', name: 'Narrator', isBuiltInMode: true, active: false },
        { id: 'mode.radio', name: 'Radio', isBuiltInMode: true, active: false }
    ],
    activePresetId: '',
    activePresetModified: false,
    mainMicChannel: 1,
    coughPriorMuted: null,
    brbActive: false,
    talkbackActive: false,
    recActive: false,
    liveActive: false,
    alarmState: 'normal',
    isDragging: false,
    channels: Array.from({ length: 32 }, (_, i) => makeSlot('ch', i + 1, 'CH ' + String(i + 1).padStart(2, '0'))),
    groups: Array.from({ length: 4 }, (_, i) => makeSlot('grp', i + 1, 'GRP ' + (i + 1))),
    vcas: Array.from({ length: 4 }, (_, i) => makeSlot('vca', i + 1, 'VCA ' + (i + 1))),
    auxes: Array.from({ length: 8 }, (_, i) => makeSlot('aux', i + 1, 'AUX ' + (i + 1))),
    matrices: Array.from({ length: 8 }, (_, i) => makeSlot('mtx', i + 1, 'MTX ' + (i + 1))),
    outputs: Array.from({ length: 8 }, (_, i) => makeSlot('out', i + 1, 'OUT ' + (i + 1))),
    master: makeSlot('master', 1, 'MASTER'),
    monitor: makeSlot('mon', 1, 'MONITOR'),
    loudness: { momentaryLufs: null, integratedLufs: null, truePeakDb: null },
    system: { dspLoadPercent: null, xrunCount: 0 }
};

function makeSlot(kind, num, defaultName) {
    return {
        kind,
        num,
        name: defaultName,
        fader: 0.0,
        mute: false,
        solo: false,
        pfl: false,
        on: true,
        pan: 0.0,
        peakL: 0.0,
        peakR: 0.0,
        clip: false
    };
}

function faderRatioFromDb(db) {
    const clamped = Math.max(-60.0, Math.min(12.0, Number(db) || 0.0));
    return (clamped + 60.0) / 72.0;
}

function dbFromFaderRatio(ratio) {
    const clamped = Math.max(0.0, Math.min(1.0, ratio));
    const db = -60.0 + clamped * 72.0;
    return Math.abs(db) < 0.35 ? 0.0 : Math.round(db * 10.0) / 10.0;
}

function formatDb(db) {
    if (db <= -59.9) return '-inf dB';
    return (db > 0 ? '+' : '') + db.toFixed(1) + ' dB';
}

function formatLufsValue(val) {
    if (val === null || val === undefined) return '--.-';
    const n = Number(val);
    if (!Number.isFinite(n) || n <= -199.0) return '-inf';
    return n.toFixed(1);
}

function linearToMeterPercent(lin) {
    if (!lin || lin <= 0.0001) return 0;
    const db = 20.0 * Math.log10(Math.max(1e-4, lin));
    return Math.max(0, Math.min(100, ((db + 60.0) / 60.0) * 100.0));
}

function setFooter(msg) {
    const el = document.getElementById('footer-message');
    if (el) el.textContent = msg;
}

function slotForParamPrefix(prefix, index1) {
    if (prefix === 'ch' && index1 >= 1 && index1 <= 32) return state.channels[index1 - 1];
    if (prefix === 'grp' && index1 >= 1 && index1 <= 4) return state.groups[index1 - 1];
    if (prefix === 'vca' && index1 >= 1 && index1 <= 4) return state.vcas[index1 - 1];
    if (prefix === 'aux' && index1 >= 1 && index1 <= 8) return state.auxes[index1 - 1];
    if (prefix === 'mtx' && index1 >= 1 && index1 <= 8) return state.matrices[index1 - 1];
    if (prefix === 'out' && index1 >= 1 && index1 <= 8) return state.outputs[index1 - 1];
    if (prefix === 'master') return state.master;
    if (prefix === 'mon') return state.monitor;
    return null;
}

function applyParamEntry(id, value) {
    if (id.startsWith('mon.')) {
        const key = id.slice(4);
        if (key === 'level') state.monitor.fader = Number(value);
        else if (key === 'mute') state.monitor.mute = Boolean(value);
        return;
    }

    if (id.startsWith('master.')) {
        const key = id.slice(7);
        if (key === 'fader') state.master.fader = Number(value);
        else if (key === 'mute') state.master.mute = Boolean(value);
        else if (key === 'name' && typeof value === 'string' && value.trim()) state.master.name = value.trim();
        return;
    }

    const parts = id.split('.');
    if (parts.length !== 3) return;
    const slot = slotForParamPrefix(parts[0], Number(parts[1]));
    if (!slot) return;

    const field = parts[2];
    if (field === 'fader') slot.fader = Number(value);
    else if (field === 'mute') slot.mute = Boolean(value);
    else if (field === 'solo') slot.solo = Boolean(value);
    else if (field === 'pfl') slot.pfl = Boolean(value);
    else if (field === 'on') slot.on = Boolean(value);
    else if (field === 'pan') slot.pan = Number(value);
    else if (field === 'name' && typeof value === 'string' && value.trim()) slot.name = value.trim();
}

function faderParamId(slot) {
    if (slot.kind === 'mon') return 'mon.level';
    if (slot.kind === 'master') return 'master.fader';
    return `${slot.kind}.${slot.num}.fader`;
}

function boolParamId(slot, field) {
    if (slot.kind === 'mon' || slot.kind === 'master') return `${slot.kind}.${field}`;
    return `${slot.kind}.${slot.num}.${field}`;
}

function currentBankSlots() {
    const bank = BANKS.find(b => b.id === state.bankId) || BANKS[0];
    if (bank.kind === 'channel') return state.channels.slice(bank.start, Math.min(state.channelCount, bank.start + bank.count));
    if (bank.kind === 'grp') return state.groups;
    if (bank.kind === 'vca') return state.vcas;
    if (bank.kind === 'aux') return state.auxes;
    if (bank.kind === 'mtx') return state.matrices;
    if (bank.kind === 'out') return state.outputs;
    return [state.master, state.monitor];
}

function renderPresets() {
    const container = document.getElementById('preset-grid');
    if (!container) return;
    container.innerHTML = '';

    for (const p of state.presets) {
        const btn = document.createElement('button');
        btn.type = 'button';
        const isActive = (p.id === state.activePresetId) || Boolean(p.active);
        btn.className = 'preset-btn' + (isActive ? ' active' : '');
        btn.textContent = p.name + (isActive && state.activePresetModified ? ' *' : '');
        btn.addEventListener('click', () => {
            if (!state.client.isAuthenticated) {
                setFooter('Connect to recall presets');
                return;
            }
            const t0 = performance.now();
            state.client.presetRecall(p.id).then(resp => {
                state.activePresetId = p.id;
                state.activePresetModified = false;
                const recallMs = resp.result?.recallMs ?? (performance.now() - t0);
                setFooter(`Recalled ${p.name} (${Number(recallMs).toFixed(2)} ms)`);
                updateTopBar();
                renderPresets();
            }).catch(err => setFooter(err.message));
        });
        container.appendChild(btn);
    }
}

function visibleBanks() {
    return BANKS.filter(b => b.kind !== 'channel' || b.start < state.channelCount);
}

function renderBankTabs() {
    const tabsEl = document.getElementById('bank-tabs');
    if (!tabsEl) return;
    const banks = visibleBanks();
    if (!banks.some(b => b.id === state.bankId)) {
        state.bankId = 'ch1';
    }
    tabsEl.innerHTML = '';
    for (const bank of banks) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'bank-tab' + (bank.id === state.bankId ? ' active' : '');
        btn.textContent = bank.label;
        btn.addEventListener('click', () => {
            state.bankId = bank.id;
            renderBankTabs();
            renderSurface();
        });
        tabsEl.appendChild(btn);
    }
}

function attachFaderDrag(trackEl, slot, valueEl, fillEl, thumbEl) {
    const updateFromClientY = (clientY) => {
        const rect = trackEl.getBoundingClientRect();
        if (rect.height <= 0) return;
        const ratio = 1.0 - (clientY - rect.top) / rect.height;
        const nextDb = dbFromFaderRatio(ratio);
        slot.fader = nextDb;
        const norm = faderRatioFromDb(nextDb);
        fillEl.style.height = (norm * 100).toFixed(1) + '%';
        thumbEl.style.bottom = (norm * 100).toFixed(1) + '%';
        valueEl.textContent = formatDb(nextDb);
        if (state.client.isAuthenticated) {
            state.client.paramSet(faderParamId(slot), nextDb, 5.0).catch(err => setFooter(err.message));
        }
    };

    let dragging = false;
    const stopDrag = () => {
        if (!dragging) return;
        dragging = false;
        state.isDragging = false;
    };
    trackEl.addEventListener('pointerdown', (e) => {
        dragging = true;
        state.isDragging = true;
        trackEl.setPointerCapture(e.pointerId);
        updateFromClientY(e.clientY);
    });
    trackEl.addEventListener('pointermove', (e) => {
        if (dragging) updateFromClientY(e.clientY);
    });
    trackEl.addEventListener('pointerup', stopDrag);
    trackEl.addEventListener('pointercancel', stopDrag);
    trackEl.addEventListener('dblclick', () => {
        slot.fader = 0.0;
        const norm = faderRatioFromDb(0.0);
        fillEl.style.height = (norm * 100).toFixed(1) + '%';
        thumbEl.style.bottom = (norm * 100).toFixed(1) + '%';
        valueEl.textContent = formatDb(0.0);
        if (state.client.isAuthenticated) {
            state.client.paramSet(faderParamId(slot), 0.0, 5.0).catch(() => {});
        }
    });
}

function renderMixerBank() {
    const bankEl = document.getElementById('fader-bank');
    if (!bankEl) return;
    bankEl.innerHTML = '';

    for (const slot of currentBankSlots()) {
        const card = document.createElement('div');
        card.className = 'strip-card';

        const header = document.createElement('div');
        header.className = 'strip-header';
        const nameSpan = document.createElement('span');
        nameSpan.className = 'strip-name';
        nameSpan.textContent = slot.name;
        const idSpan = document.createElement('span');
        idSpan.className = 'strip-id';
        idSpan.textContent = `${slot.kind.toUpperCase()} ${slot.num}`;
        header.append(nameSpan, idSpan);

        const btns = document.createElement('div');
        btns.className = 'strip-buttons';

        const muteBtn = document.createElement('button');
        muteBtn.type = 'button';
        muteBtn.className = 'mini-btn' + (slot.mute ? ' on-mute' : '');
        muteBtn.textContent = 'MUTE';
        muteBtn.addEventListener('click', () => {
            slot.mute = !slot.mute;
            muteBtn.className = 'mini-btn' + (slot.mute ? ' on-mute' : '');
            if (state.client.isAuthenticated) {
                state.client.paramSet(boolParamId(slot, 'mute'), slot.mute).catch(err => setFooter(err.message));
            }
        });
        btns.appendChild(muteBtn);

        if (slot.kind === 'ch') {
            const pflBtn = document.createElement('button');
            pflBtn.type = 'button';
            pflBtn.className = 'mini-btn' + (slot.pfl ? ' on-pfl' : '');
            pflBtn.textContent = 'PFL';
            pflBtn.addEventListener('click', () => {
                slot.pfl = !slot.pfl;
                pflBtn.className = 'mini-btn' + (slot.pfl ? ' on-pfl' : '');
                if (state.client.isAuthenticated) {
                    state.client.paramSet(boolParamId(slot, 'pfl'), slot.pfl).catch(err => setFooter(err.message));
                }
            });
            btns.appendChild(pflBtn);
        } else {
            const stBtn = document.createElement('button');
            stBtn.type = 'button';
            stBtn.className = 'mini-btn' + (slot.mute ? '' : ' on-active');
            stBtn.textContent = slot.mute ? 'OFF' : 'ON';
            stBtn.disabled = true;
            btns.appendChild(stBtn);
        }

        const body = document.createElement('div');
        body.className = 'strip-body';

        const track = document.createElement('div');
        track.className = 'fader-track';
        const fill = document.createElement('div');
        fill.className = 'fader-fill';
        const thumb = document.createElement('div');
        thumb.className = 'fader-thumb';
        const norm = faderRatioFromDb(slot.fader);
        fill.style.height = (norm * 100).toFixed(1) + '%';
        thumb.style.bottom = (norm * 100).toFixed(1) + '%';
        track.append(fill, thumb);

        const slotKey = `${slot.kind}:${slot.num}`;
        const meterCol = document.createElement('div');
        meterCol.className = 'meter-col';
        const barLBg = document.createElement('div');
        barLBg.className = 'meter-bar-bg';
        const barL = document.createElement('div');
        barL.className = 'meter-bar-fill' + (slot.clip ? ' clip' : '');
        barL.dataset.meterL = slotKey;
        barL.style.height = linearToMeterPercent(slot.peakL) + '%';
        barLBg.appendChild(barL);

        const barRBg = document.createElement('div');
        barRBg.className = 'meter-bar-bg';
        const barR = document.createElement('div');
        barR.className = 'meter-bar-fill' + (slot.clip ? ' clip' : '');
        barR.dataset.meterR = slotKey;
        barR.style.height = linearToMeterPercent(slot.peakR) + '%';
        barRBg.appendChild(barR);

        meterCol.append(barLBg, barRBg);
        body.append(track, meterCol);

        const readout = document.createElement('div');
        readout.className = 'strip-readout';
        const dbSpan = document.createElement('span');
        dbSpan.className = 'strip-db';
        dbSpan.textContent = formatDb(slot.fader);
        const clipSpan = document.createElement('span');
        clipSpan.className = 'mono-stat';
        clipSpan.dataset.clipKey = slotKey;
        clipSpan.textContent = slot.clip ? 'CLIP' : 'OK';
        readout.append(clipSpan, dbSpan);

        attachFaderDrag(track, slot, dbSpan, fill, thumb);
        card.append(header, btns, body, readout);
        bankEl.appendChild(card);
    }
}

function renderButtonDeck() {
    const grid = document.getElementById('deck-grid');
    if (!grid) return;
    grid.innerHTML = '';

    const tiles = currentBankSlots();
    for (const slot of tiles) {
        const tile = document.createElement('button');
        tile.type = 'button';
        tile.className = 'deck-tile' + (slot.mute ? ' muted' : '');

        const top = document.createElement('div');
        top.className = 'deck-tile-top';
        const nameSpan = document.createElement('span');
        nameSpan.className = 'deck-tile-name';
        nameSpan.textContent = slot.name;
        const stSpan = document.createElement('span');
        stSpan.className = 'deck-tile-state';
        stSpan.textContent = (slot.mute ? 'MUTED' : 'ON') + ' | ' + formatDb(slot.fader);
        top.append(nameSpan, stSpan);

        const meter = document.createElement('div');
        meter.className = 'deck-tile-meter';
        const meterFill = document.createElement('div');
        meterFill.className = 'deck-tile-meter-fill';
        meterFill.dataset.deckMeter = `${slot.kind}:${slot.num}`;
        meterFill.style.width = linearToMeterPercent(Math.max(slot.peakL, slot.peakR)) + '%';
        meter.appendChild(meterFill);

        tile.addEventListener('click', () => {
            slot.mute = !slot.mute;
            tile.className = 'deck-tile' + (slot.mute ? ' muted' : '');
            stSpan.textContent = (slot.mute ? 'MUTED' : 'ON') + ' | ' + formatDb(slot.fader);
            if (state.client.isAuthenticated) {
                state.client.paramSet(boolParamId(slot, 'mute'), slot.mute).catch(err => setFooter(err.message));
            }
        });

        tile.append(top, meter);
        grid.appendChild(tile);
    }
}

function renderSurface() {
    const faderBank = document.getElementById('fader-bank');
    const deckGrid = document.getElementById('deck-grid');
    const tabBtn = document.getElementById('mode-tablet-btn');
    const deckBtn = document.getElementById('mode-deck-btn');

    if (state.layout === 'deck') {
        faderBank.classList.add('hidden');
        deckGrid.classList.remove('hidden');
        tabBtn.classList.remove('active');
        deckBtn.classList.add('active');
        renderButtonDeck();
    } else {
        deckGrid.classList.add('hidden');
        faderBank.classList.remove('hidden');
        deckBtn.classList.remove('active');
        tabBtn.classList.add('active');
        renderMixerBank();
    }
}

function updateTopBar() {
    const presetObj = state.presets.find(p => p.id === state.activePresetId || p.active);
    const pName = presetObj ? presetObj.name : (state.activePresetId || '--');
    const pill = document.getElementById('active-preset-pill');
    if (pill) pill.textContent = `Preset: ${pName}${state.activePresetModified ? '*' : ''}`;

    document.getElementById('badge-live')?.classList.toggle('hidden', !state.liveActive);
    document.getElementById('badge-rec')?.classList.toggle('hidden', !state.recActive);
    document.getElementById('badge-alarm')?.classList.toggle('hidden', state.alarmState === 'normal');

    const dspEl = document.getElementById('stat-dsp');
    if (dspEl) {
        dspEl.textContent = state.system.dspLoadPercent !== null
            ? `DSP ${Number(state.system.dspLoadPercent).toFixed(1)}%`
            : 'DSP --.-%';
    }

    const lufs = state.loudness;
    if (lufs.momentaryLufs !== null) {
        document.getElementById('stat-lufs').textContent = `LUFS ${formatLufsValue(lufs.momentaryLufs)}`;
        document.getElementById('loud-m').textContent = `M ${formatLufsValue(lufs.momentaryLufs)} LUFS`;
        document.getElementById('loud-i').textContent = `I ${formatLufsValue(lufs.integratedLufs ?? -200)} LUFS`;
        document.getElementById('loud-tp').textContent = `TP ${formatLufsValue(lufs.truePeakDb ?? -200)} dBTP`;
    }

    const micSlot = state.channels[state.mainMicChannel - 1];
    const muteBtn = document.getElementById('btn-mute-mic');
    if (muteBtn && micSlot) {
        muteBtn.className = 'action-btn' + (micSlot.mute ? ' active-alarm' : '');
        muteBtn.textContent = micSlot.mute ? 'MIC MUTED' : 'MUTE MIC';
    }
}

function fetchInitialBusAndPresetState() {
    const client = state.client;
    if (!client.isAuthenticated) return;

    client.presetList().then(resp => {
        if (resp.result?.presets) {
            state.presets = resp.result.presets;
            state.activePresetId = resp.result.activeId || '';
            state.activePresetModified = Boolean(resp.result.activeModified);
            renderPresets();
            updateTopBar();
        }
    }).catch(() => {});

    client.systemInfo().then(resp => {
        if (resp.result) {
            state.system.dspLoadPercent = resp.result.dspLoadPercent ?? null;
            state.system.xrunCount = resp.result.xrunCount ?? 0;
            if (state.system.xrunCount > 0) state.alarmState = 'alarm';
            updateTopBar();
        }
    }).catch(() => {});

    for (const pattern of ['ch.*.fader', 'ch.*.mute', 'ch.*.pfl', 'ch.*.name', 'grp.*', 'vca.*', 'aux.*', 'mtx.*', 'out.*', 'master.*', 'mon.*']) {
        client.paramGet(pattern).then(resp => {
            const vals = resp.result?.values;
            if (vals && typeof vals === 'object') {
                if (pattern === 'ch.*.fader') {
                    const count = Object.keys(vals).length;
                    if (count > 0) {
                        state.channelCount = Math.min(32, Math.max(8, count));
                        renderBankTabs();
                    }
                }
                for (const [k, v] of Object.entries(vals)) {
                    applyParamEntry(k, v);
                }
                renderSurface();
                updateTopBar();
            }
        }).catch(() => {});
    }
}

function initClient() {
    const client = state.client;

    client.onConnect = () => {
        document.getElementById('status-dot').className = 'status-dot';
        document.getElementById('status-text').textContent = 'PAIRING';
    };

    client.onWelcome = (msg) => {
        document.getElementById('status-dot').className = 'status-dot connected';
        document.getElementById('status-text').textContent = 'ONLINE';
        document.getElementById('role-badge').textContent = msg.session?.role || '';
        document.getElementById('connection-modal')?.classList.add('hidden');
        document.getElementById('footer-server').textContent = client.url;
        setFooter(`Connected via DSDCP v${client.protocolVersion}`);
        fetchInitialBusAndPresetState();
    };

    client.onDeviceTokenIssued = (tok) => {
        localStorage.setItem('dsd_device_token', tok.deviceToken);
        localStorage.setItem('dsd_ws_url', tok.url);
    };

    client.onDisconnect = () => {
        document.getElementById('status-dot').className = 'status-dot';
        document.getElementById('status-text').textContent = 'OFFLINE';
        document.getElementById('stat-latency').textContent = 'RTT -- ms';
        setFooter('Disconnected; reconnecting...');
    };

    client.onError = (msg) => {
        const errMsg = msg?.error?.message || msg?.message || 'Error';
        setFooter(`Protocol error: ${errMsg}`);
    };

    client.onLatency = (ms) => {
        document.getElementById('stat-latency').textContent = `RTT ${ms} ms`;
    };

    client.onSync = (syncMsg) => {
        if (Array.isArray(syncMsg.channels)) {
            for (const ch of syncMsg.channels) {
                const slot = state.channels[ch.index];
                if (!slot) continue;
                slot.name = ch.name || slot.name;
                slot.mute = Boolean(ch.mute);
                slot.solo = Boolean(ch.solo);
                slot.pfl = Boolean(ch.pfl);
                slot.fader = Number(ch.fader ?? 0);
            }
        }
        if (Array.isArray(syncMsg.outputs)) {
            for (const o of syncMsg.outputs) {
                const slot = state.outputs[o.index];
                if (!slot) continue;
                slot.name = o.name || slot.name;
                slot.mute = Boolean(o.mute);
                slot.fader = Number(o.fader ?? 0);
            }
        }
        renderSurface();
        updateTopBar();
    };

    client.onParamChanges = (changes) => {
        for (const ev of changes) {
            applyParamEntry(ev.id, ev.value);
        }
        if (!state.isDragging) renderSurface();
        updateTopBar();
    };

    client.onPresetEvent = (ev) => {
        if (ev.id) state.activePresetId = ev.id;
        state.activePresetModified = Boolean(ev.modified);
        renderPresets();
        updateTopBar();
    };

    client.onLoudness = (buses) => {
        const masterOrOut = buses.master || buses['out.1'];
        if (masterOrOut) {
            state.loudness = masterOrOut;
            updateTopBar();
        }
    };

    client.onSystemTelemetry = (sys) => {
        if (sys.dspLoadPercent !== undefined) state.system.dspLoadPercent = sys.dspLoadPercent;
        if (sys.xrunCount !== undefined) {
            state.system.xrunCount = sys.xrunCount;
            if (sys.xrunCount > 0) state.alarmState = 'alarm';
        }
        updateTopBar();
    };

    client.onMeters = (channels, outputs) => {
        if (Array.isArray(channels)) {
            for (const m of channels) {
                const slot = state.channels[m.ch];
                if (!slot) continue;
                slot.peakL = Number(m.peakL || 0);
                slot.peakR = Number(m.peakR || 0);
                slot.clip = Boolean(m.clip);
            }
        }
        if (Array.isArray(outputs)) {
            for (const m of outputs) {
                const slot = state.outputs[m.out];
                if (!slot) continue;
                slot.peakL = Number(m.peakL || 0);
                slot.peakR = Number(m.peakR || 0);
                slot.clip = Boolean(m.clip);
            }
        }
        updateMetersDom();
    };
}

function updateMetersDom() {
    for (const slot of currentBankSlots()) {
        const key = `${slot.kind}:${slot.num}`;
        const pctL = linearToMeterPercent(slot.peakL).toFixed(1) + '%';
        const pctR = linearToMeterPercent(slot.peakR).toFixed(1) + '%';
        const lEl = document.querySelector(`[data-meter-l="${key}"]`);
        const rEl = document.querySelector(`[data-meter-r="${key}"]`);
        const clipEl = document.querySelector(`[data-clip-key="${key}"]`);
        const deckEl = document.querySelector(`[data-deck-meter="${key}"]`);
        if (lEl) {
            lEl.style.height = pctL;
            lEl.className = 'meter-bar-fill' + (slot.clip ? ' clip' : (slot.peakL > 0.7 ? ' hot' : ''));
        }
        if (rEl) {
            rEl.style.height = pctR;
            rEl.className = 'meter-bar-fill' + (slot.clip ? ' clip' : (slot.peakR > 0.7 ? ' hot' : ''));
        }
        if (clipEl) clipEl.textContent = slot.clip ? 'CLIP' : 'OK';
        if (deckEl) deckEl.style.width = linearToMeterPercent(Math.max(slot.peakL, slot.peakR)).toFixed(1) + '%';
    }
}

function wireControls() {
    document.getElementById('mode-tablet-btn')?.addEventListener('click', () => {
        state.layout = 'tablet';
        renderSurface();
    });
    document.getElementById('mode-deck-btn')?.addEventListener('click', () => {
        state.layout = 'deck';
        renderSurface();
    });

    document.getElementById('btn-mute-mic')?.addEventListener('click', () => {
        const micSlot = state.channels[state.mainMicChannel - 1];
        if (!micSlot) return;
        micSlot.mute = !micSlot.mute;
        updateTopBar();
        renderSurface();
        if (state.client.isAuthenticated) {
            state.client.paramSet(`ch.${state.mainMicChannel}.mute`, micSlot.mute).catch(err => setFooter(err.message));
        }
    });

    // Momentary Cough button: mutes main mic on press, restores on release
    const coughBtn = document.getElementById('btn-cough');
    if (coughBtn) {
        const engageCough = () => {
            const micSlot = state.channels[state.mainMicChannel - 1];
            if (!micSlot || state.coughPriorMuted !== null) return;
            state.coughPriorMuted = micSlot.mute;
            micSlot.mute = true;
            coughBtn.classList.add('active-alarm');
            updateTopBar();
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${state.mainMicChannel}.mute`, true).catch(() => {});
        };
        const releaseCough = () => {
            const micSlot = state.channels[state.mainMicChannel - 1];
            if (!micSlot || state.coughPriorMuted === null) return;
            const restore = state.coughPriorMuted;
            state.coughPriorMuted = null;
            micSlot.mute = restore;
            coughBtn.classList.remove('active-alarm');
            updateTopBar();
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${state.mainMicChannel}.mute`, restore).catch(() => {});
        };
        coughBtn.addEventListener('pointerdown', engageCough);
        coughBtn.addEventListener('pointerup', releaseCough);
        coughBtn.addEventListener('pointercancel', releaseCough);
    }

    document.getElementById('btn-brb')?.addEventListener('click', () => {
        setFooter('BRB mode completes in M7-13; toggle Mute Mic for immediate mute');
    });
    document.getElementById('btn-talkback')?.addEventListener('click', () => {
        if (!state.client.isAuthenticated) return setFooter('Talkback requires engine connection (M6-04)');
        state.client.talkbackSet(!state.talkbackActive).catch(err => setFooter(err.message));
    });
    document.getElementById('btn-rec')?.addEventListener('click', () => {
        if (!state.client.isAuthenticated) return setFooter('Recording requires engine connection (M6-07)');
        state.client.recStart().catch(err => setFooter(err.message));
    });

    document.getElementById('open-connect-btn')?.addEventListener('click', () => {
        document.getElementById('connection-modal')?.classList.remove('hidden');
    });
    document.getElementById('close-connect-btn')?.addEventListener('click', () => {
        document.getElementById('connection-modal')?.classList.add('hidden');
    });

    document.getElementById('transport-wifi-btn')?.addEventListener('click', () => {
        state.transportMode = 'wifi';
        document.getElementById('transport-wifi-btn').classList.add('active');
        document.getElementById('transport-usb-btn').classList.remove('active');
    });
    document.getElementById('transport-usb-btn')?.addEventListener('click', () => {
        state.transportMode = 'usb';
        document.getElementById('transport-usb-btn').classList.add('active');
        document.getElementById('transport-wifi-btn').classList.remove('active');
        document.getElementById('ws-url-input').value = 'ws://127.0.0.1:9100';
    });

    document.getElementById('qr-input')?.addEventListener('input', (e) => {
        const parsed = DSDCPClient.parseQrPairingPayload(e.target.value);
        if (parsed) {
            document.getElementById('ws-url-input').value = parsed.url;
            if (parsed.code) document.getElementById('pin-input').value = parsed.code;
            if (parsed.fingerprint) document.getElementById('fp-input').value = parsed.fingerprint;
        }
    });

    document.getElementById('unpair-btn')?.addEventListener('click', () => {
        localStorage.removeItem('dsd_device_token');
        state.client.deviceToken = '';
        setFooter('Cleared stored pairing token');
    });

    document.getElementById('connect-btn')?.addEventListener('click', () => {
        const url = document.getElementById('ws-url-input').value.trim();
        const pinOrCode = document.getElementById('pin-input').value.trim();
        const fp = document.getElementById('fp-input').value.trim();
        localStorage.setItem('dsd_ws_url', url);
        const isOneTimeCode = pinOrCode.length > 6;
        state.client.connect({
            url,
            pin: isOneTimeCode ? '' : pinOrCode,
            code: isOneTimeCode ? pinOrCode : '',
            token: localStorage.getItem('dsd_device_token') || '',
            fingerprint: fp
        });
    });

    document.getElementById('fullscreen-btn')?.addEventListener('click', () => {
        if (!document.fullscreenElement) {
            document.documentElement.requestFullscreen?.().catch(() => {});
        } else {
            document.exitFullscreen?.().catch(() => {});
        }
    });
}

document.addEventListener('DOMContentLoaded', () => {
    initClient();
    wireControls();
    renderPresets();
    renderBankTabs();
    renderSurface();
    updateTopBar();

    const q = new URLSearchParams(window.location.search);
    if (q.get('layout') === 'deck') {
        state.layout = 'deck';
        renderSurface();
    }

    const savedUrl = q.get('url') || localStorage.getItem('dsd_ws_url') || ('ws://' + (window.location.hostname || '127.0.0.1') + ':9100');
    const savedPin = q.get('pin') || '';
    const savedCode = q.get('code') || '';
    const savedFp = q.get('fingerprint') || '';
    const savedToken = localStorage.getItem('dsd_device_token') || '';

    document.getElementById('ws-url-input').value = savedUrl;
    document.getElementById('pin-input').value = savedCode || savedPin;
    document.getElementById('fp-input').value = savedFp;

    if (savedToken || savedPin || savedCode) {
        state.client.connect({
            url: savedUrl,
            pin: savedPin,
            code: savedCode,
            token: (savedPin || savedCode) ? '' : savedToken,
            fingerprint: savedFp
        });
    }
});
