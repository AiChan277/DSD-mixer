/**
 * DSD Mixer Web Client — DHD TX2 Simple, Detailed, Producer Deck & 5.3 Dark Routing Matrix
 */

const CHANNEL_BANKS = [
    { id: 'ch1', label: 'Ch 1-8', start: 0, count: 8 },
    { id: 'ch2', label: 'Ch 9-16', start: 8, count: 8 },
    { id: 'ch3', label: 'Ch 17-24', start: 16, count: 8 },
    { id: 'ch4', label: 'Ch 25-32', start: 24, count: 8 }
];

const BUS_BANKS = [
    { id: 'grp', label: 'Groups' },
    { id: 'vca', label: 'VCAs' },
    { id: 'aux', label: 'Aux' },
    { id: 'mtx', label: 'Matrix' },
    { id: 'out', label: 'Outputs' },
    { id: 'master', label: 'Master/Mon' }
];

const BUILTIN_ROUTING_PRESETS = [
    { id: 'builtin.main', name: 'Main Matrix', rule: (_c, o) => o === 0 },
    { id: 'builtin.split', name: '1-to-1 Direct Split', rule: (c, o) => o === (c % 4) },
    { id: 'builtin.broadcast', name: 'Broadcast & Stream', rule: (_c, o) => o === 0 || o === 1 }
];

const SVG_NS = 'http://www.w3.org/2000/svg';

function makeSlot(kind, num, defaultName) {
    return {
        kind,
        num,
        name: defaultName,
        sourceKind: 'none',
        sourceDesc: 'None',
        fader: 0.0,
        gain: 0.0,
        pan: 0.0,
        delay: 0.0,
        hpfOn: false,
        hpfFreq: 80.0,
        hpfSlope: 12,
        phase: false,
        mono: false,
        pad: false,
        mute: false,
        solo: false,
        pfl: false,
        dm: false,
        on: true,
        monitor: false,
        peakL: 0.0,
        peakR: 0.0,
        rmsL: 0.0,
        rmsR: 0.0,
        peakHoldL: 0.0,
        peakHoldR: 0.0,
        clip: false,
        plugins: [],
        dsp: {
            'gate.threshold': -50.0,
            'gate.range': -80.0,
            'gate.attack': 1.0,
            'gate.release': 150.0,
            'eq.hpf.on': false,
            'eq.hpf.freq': 80.0,
            'eq.low.freq': 120.0,
            'eq.low.gain': 0.0,
            'eq.mid1.freq': 400.0,
            'eq.mid1.gain': 0.0,
            'eq.mid1.q': 1.0,
            'eq.mid2.freq': 3000.0,
            'eq.mid2.gain': 0.0,
            'eq.mid2.q': 1.0,
            'eq.high.freq': 8000.0,
            'eq.high.gain': 0.0,
            'eq.output': 0.0,
            'comp.threshold': -18.0,
            'comp.ratio': 3.0,
            'comp.attack': 10.0,
            'comp.release': 150.0,
            'comp.knee': 6.0,
            'comp.makeup': 0.0
        }
    };
}

const state = {
    client: new DSDCPClient({ clientName: 'DSD Web Remote', clientType: 'tablet' }),
    surfaceMode: 'simple', // 'simple' | 'detailed' | 'deck'
    detailedPage: 'channel', // 'channel' | 'sources' | 'eqdyn' | 'bus' | 'routing'
    channelBankId: 'ch1',
    busBankId: 'grp',
    mixFocus: 'main', // 'main' | 'out.1'..'out.4'
    meterMode: 'peak', // 'peak' | 'broadcast'
    selectedCh: 1,
    channelCount: 16,
    outputCount: 4,
    isDragging: false,
    transportMode: 'wifi',
    presets: [
        { id: 'mode.singing', name: 'Singing', isBuiltInMode: true, active: false, fadeMs: 3.0, scope: { mix: true, processing: true, routing: true, system: false } },
        { id: 'mode.chat', name: 'Chat', isBuiltInMode: true, active: false, fadeMs: 3.0, scope: { mix: true, processing: true, routing: true, system: false } },
        { id: 'mode.narrator', name: 'Narrator', isBuiltInMode: true, active: false, fadeMs: 3.0, scope: { mix: true, processing: true, routing: true, system: false } },
        { id: 'mode.radio', name: 'Radio', isBuiltInMode: true, active: false, fadeMs: 3.0, scope: { mix: true, processing: true, routing: true, system: false } }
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
    channels: Array.from({ length: 32 }, (_, i) => makeSlot('ch', i + 1, 'CH ' + String(i + 1).padStart(2, '0'))),
    groups: Array.from({ length: 4 }, (_, i) => makeSlot('grp', i + 1, 'GRP ' + (i + 1))),
    vcas: Array.from({ length: 4 }, (_, i) => makeSlot('vca', i + 1, 'VCA ' + (i + 1))),
    auxes: Array.from({ length: 8 }, (_, i) => makeSlot('aux', i + 1, 'AUX ' + (i + 1))),
    matrices: Array.from({ length: 8 }, (_, i) => makeSlot('mtx', i + 1, 'MTX ' + (i + 1))),
    outputs: Array.from({ length: 8 }, (_, i) => makeSlot('out', i + 1, 'OUT ' + (i + 1))),
    master: makeSlot('master', 1, 'MASTER'),
    monitor: { level: 0.0, dim: false, mute: false, mono: false, phaseCheck: false, pflLevel: 0.0, sourceKind: 0, sourceIndex: 0 },
    routes: {}, // key "ch:out" -> { enabled, level, pre, pan }
    collapsedGroups: new Set(),
    activeRoutingPresetName: 'Broadcast & Stream',
    routingPresetModified: false,
    focusCell: { rowKey: 'ch:1', col: 1 },
    lastSourceRevert: null, // 1-step client undo (OPEN-Q-4: global engine undo is M6-08)
    loudness: { momentaryLufs: null, integratedLufs: null, truePeakDb: null },
    system: { sampleRate: 48000, blockSize: 128, dspLoadPercent: 0.0, xrunCount: 0 }
};

function routeKey(ch1, out1) { return `${ch1}:${out1}`; }

function getRoute(ch1, out1) {
    const k = routeKey(ch1, out1);
    if (!state.routes[k]) {
        state.routes[k] = { enabled: out1 === 1, level: 0.0, pre: false, pan: 0.0 };
    }
    return state.routes[k];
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
    const n = Number(db);
    if (!Number.isFinite(n) || n <= -59.9) return '-inf dB';
    return (n > 0 ? '+' : '') + n.toFixed(1) + ' dB';
}

function formatLufsValue(val) {
    if (val === null || val === undefined) return '-inf';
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
    return null;
}

function applyParamEntry(id, value) {
    if (id.startsWith('mon.')) {
        const k = id.slice(4);
        if (k === 'level') state.monitor.level = Number(value);
        else if (k === 'dim') state.monitor.dim = Boolean(value);
        else if (k === 'mute') state.monitor.mute = Boolean(value);
        else if (k === 'mono') state.monitor.mono = Boolean(value);
        else if (k === 'phase_check') state.monitor.phaseCheck = Boolean(value);
        else if (k === 'pfl_level') state.monitor.pflLevel = Number(value);
        else if (k === 'source_kind') state.monitor.sourceKind = Number(value);
        else if (k === 'source_index') state.monitor.sourceIndex = Number(value);
        return;
    }

    if (id.startsWith('master.')) {
        const k = id.slice(7);
        if (k === 'fader') state.master.fader = Number(value);
        else if (k === 'mute') state.master.mute = Boolean(value);
        else if (k === 'name' && typeof value === 'string' && value.trim()) state.master.name = value.trim();
        return;
    }

    // Output route matrix send params: out.<O>.send.ch.<C>.<field>
    const sendMatch = /^out\.(\d+)\.send\.ch\.(\d+)\.(enabled|level|pre|pan)$/.exec(id);
    if (sendMatch) {
        const out1 = Number(sendMatch[1]);
        const ch1 = Number(sendMatch[2]);
        const field = sendMatch[3];
        const cell = getRoute(ch1, out1);
        if (field === 'enabled') cell.enabled = Boolean(value);
        else if (field === 'pre') cell.pre = Boolean(value);
        else cell[field] = Number(value);
        return;
    }

    // Channel EQ / Gate / Compressor params: ch.<N>.(gate|eq|comp).*
    const dspMatch = /^ch\.(\d+)\.((?:gate|eq|comp)\..+)$/.exec(id);
    if (dspMatch) {
        const ch = state.channels[Number(dspMatch[1]) - 1];
        if (ch) {
            const subKey = dspMatch[2];
            ch.dsp[subKey] = subKey === 'eq.hpf.on' ? Boolean(value) : Number(value);
        }
        return;
    }

    const parts = id.split('.');
    if (parts.length < 3) return;
    const slot = slotForParamPrefix(parts[0], Number(parts[1]));
    if (!slot) return;
    const field = parts.slice(2).join('.');

    if (field === 'fader') slot.fader = Number(value);
    else if (field === 'gain') slot.gain = Number(value);
    else if (field === 'pan') slot.pan = Number(value);
    else if (field === 'delay') slot.delay = Number(value);
    else if (field === 'mute') slot.mute = Boolean(value);
    else if (field === 'solo') slot.solo = Boolean(value);
    else if (field === 'pfl') slot.pfl = Boolean(value);
    else if (field === 'dm') slot.dm = Boolean(value);
    else if (field === 'on') slot.on = Boolean(value);
    else if (field === 'phase') slot.phase = Boolean(value);
    else if (field === 'mono') slot.mono = Boolean(value);
    else if (field === 'pad') slot.pad = Boolean(value);
    else if (field === 'hpf.on') slot.hpfOn = Boolean(value);
    else if (field === 'hpf.freq') slot.hpfFreq = Number(value);
    else if (field === 'hpf.slope') slot.hpfSlope = Number(value);
    else if (field === 'monitor') slot.monitor = Boolean(value);
    else if (field === 'name' && typeof value === 'string' && value.trim()) slot.name = value.trim();
}

function isChannelLiveMic(ch) {
    if (!ch) return false;
    return ch.num === state.mainMicChannel && !ch.mute && ch.on && ch.fader > -59.0;
}

function computeEchoRisk() {
    const mic = state.channels[state.mainMicChannel - 1];
    if (!isChannelLiveMic(mic)) return false;
    if (mic.dm) return true;
    for (let o = 1; o <= state.outputCount; o++) {
        const outBus = state.outputs[o - 1];
        if (!outBus) continue;
        const isMonitored = outBus.monitor || (state.monitor.sourceKind === 1 && state.monitor.sourceIndex === (o - 1));
        if (isMonitored && getRoute(mic.num, o).enabled && !outBus.mute) {
            return true;
        }
    }
    return false;
}

function isEqActive(ch) {
    const d = ch.dsp;
    return ch.hpfOn || d['eq.hpf.on']
        || Math.abs(d['eq.low.gain']) > 0.05
        || Math.abs(d['eq.mid1.gain']) > 0.05
        || Math.abs(d['eq.mid2.gain']) > 0.05
        || Math.abs(d['eq.high.gain']) > 0.05
        || Math.abs(d['eq.output']) > 0.05
        || ch.plugins.some(p => p.name === 'DSD EQ' && !p.bypassed);
}

function isDynActive(ch) {
    const d = ch.dsp;
    return ch.plugins.some(p => (p.name === 'DSD Gate' || p.name === 'DSD Compressor') && !p.bypassed)
        || Math.abs(d['comp.makeup']) > 0.05
        || d['comp.ratio'] > 3.05;
}

function isGainActive(ch) {
    return Math.abs(ch.gain) > 0.05 || ch.pad || ch.phase;
}

function makeSvgIcon(kind, colorCss, size = 14) {
    const svg = document.createElementNS(SVG_NS, 'svg');
    svg.setAttribute('width', String(size));
    svg.setAttribute('height', String(size));
    svg.setAttribute('viewBox', '0 0 16 16');

    if (kind === 'check') {
        const p = document.createElementNS(SVG_NS, 'path');
        p.setAttribute('d', 'M3 8.5 L6.5 12 L13 4.5');
        p.setAttribute('fill', 'none');
        p.setAttribute('stroke', colorCss);
        p.setAttribute('stroke-width', '2.2');
        p.setAttribute('stroke-linecap', 'round');
        p.setAttribute('stroke-linejoin', 'round');
        svg.appendChild(p);
    } else if (kind === 'dot') {
        const c = document.createElementNS(SVG_NS, 'circle');
        c.setAttribute('cx', '8');
        c.setAttribute('cy', '8');
        c.setAttribute('r', '4');
        c.setAttribute('fill', colorCss);
        svg.appendChild(c);
    } else if (kind === 'warn') {
        const tri = document.createElementNS(SVG_NS, 'path');
        tri.setAttribute('d', 'M8 2 L14.5 13.5 L1.5 13.5 Z');
        tri.setAttribute('fill', colorCss);
        svg.appendChild(tri);
        const line = document.createElementNS(SVG_NS, 'path');
        line.setAttribute('d', 'M8 6.2 L8 10.2 M8 11.8 L8 12.4');
        line.setAttribute('stroke', 'var(--shell-text-on-accent)');
        line.setAttribute('stroke-width', '1.6');
        line.setAttribute('stroke-linecap', 'round');
        svg.appendChild(line);
    }
    return svg;
}

function renderClockSvg(sec) {
    const svg = document.getElementById('clock-ring-svg');
    if (!svg) return;
    svg.innerHTML = '';
    const cx = 60;
    const cy = 60;
    const radius = 51;
    for (let i = 0; i < 60; i++) {
        const angle = ((i * 6) - 90) * (Math.PI / 180);
        const x = cx + radius * Math.cos(angle);
        const y = cy + radius * Math.sin(angle);
        const dot = document.createElementNS(SVG_NS, 'circle');
        dot.setAttribute('cx', x.toFixed(1));
        dot.setAttribute('cy', y.toFixed(1));
        const isHourMark = (i % 5 === 0);
        const isCurrent = i === sec;
        const isPassed = i <= sec;
        dot.setAttribute('r', isCurrent ? '2.8' : (isHourMark ? '1.8' : '1.1'));
        dot.setAttribute('fill', isCurrent
            ? 'var(--shell-state-live-bright)'
            : (isPassed ? 'var(--shell-accent)' : 'var(--shell-line)'));
        svg.appendChild(dot);
    }
}

function updateClock() {
    const now = new Date();
    const hh = String(now.getHours()).padStart(2, '0');
    const mm = String(now.getMinutes()).padStart(2, '0');
    const ss = now.getSeconds();
    const hms = `${hh}:${mm}:${String(ss).padStart(2, '0')}`;
    const topEl = document.getElementById('top-clock-hms');
    const rightEl = document.getElementById('right-clock-hms');
    if (topEl) topEl.textContent = hms;
    if (rightEl) rightEl.textContent = hms;
    renderClockSvg(ss);
}

function visibleChannelBanks() {
    return CHANNEL_BANKS.filter(b => b.start < state.channelCount);
}

function activeChannelBankSlots() {
    const bank = CHANNEL_BANKS.find(b => b.id === state.channelBankId) || CHANNEL_BANKS[0];
    return state.channels.slice(bank.start, Math.min(state.channelCount, bank.start + bank.count));
}

function effectiveStripTarget(ch) {
    if (state.mixFocus.startsWith('out.')) {
        const out1 = Number(state.mixFocus.slice(4));
        const r = getRoute(ch.num, out1);
        return {
            paramId: `out.${out1}.send.ch.${ch.num}.level`,
            value: r.level,
            onValue: r.enabled,
            isSend: true,
            out1
        };
    }
    return {
        paramId: `ch.${ch.num}.fader`,
        value: ch.fader,
        onValue: !ch.mute && ch.on,
        isSend: false,
        out1: 0
    };
}

function attachVerticalFader(trackEl, fillEl, thumbEl, valueEl, getValue, applyDb) {
    const updateFromY = (clientY) => {
        const rect = trackEl.getBoundingClientRect();
        if (rect.height <= 0) return;
        const ratio = 1.0 - (clientY - rect.top) / rect.height;
        const db = dbFromFaderRatio(ratio);
        const norm = faderRatioFromDb(db);
        fillEl.style.height = (norm * 100).toFixed(1) + '%';
        thumbEl.style.bottom = (norm * 100).toFixed(1) + '%';
        if (valueEl) valueEl.textContent = formatDb(db);
        applyDb(db);
    };

    let dragging = false;
    const stop = () => {
        if (!dragging) return;
        dragging = false;
        state.isDragging = false;
    };
    trackEl.addEventListener('pointerdown', (e) => {
        dragging = true;
        state.isDragging = true;
        trackEl.setPointerCapture(e.pointerId);
        updateFromY(e.clientY);
    });
    trackEl.addEventListener('pointermove', (e) => {
        if (dragging) updateFromY(e.clientY);
    });
    trackEl.addEventListener('pointerup', stop);
    trackEl.addEventListener('pointercancel', stop);
    trackEl.addEventListener('dblclick', () => {
        const norm = faderRatioFromDb(0.0);
        fillEl.style.height = (norm * 100).toFixed(1) + '%';
        thumbEl.style.bottom = (norm * 100).toFixed(1) + '%';
        if (valueEl) valueEl.textContent = formatDb(0.0);
        applyDb(0.0);
    });

    const initNorm = faderRatioFromDb(getValue());
    fillEl.style.height = (initNorm * 100).toFixed(1) + '%';
    thumbEl.style.bottom = (initNorm * 100).toFixed(1) + '%';
    if (valueEl) valueEl.textContent = formatDb(getValue());
}

function renderPresets() {
    const grid = document.getElementById('preset-grid');
    if (!grid) return;
    grid.innerHTML = '';

    const modes = state.presets.filter(p => p.isBuiltInMode);
    for (const p of modes) {
        const btn = document.createElement('button');
        btn.type = 'button';
        const isActive = (p.id === state.activePresetId) || Boolean(p.active);
        btn.className = 'preset-btn' + (isActive ? ' active' : '');
        btn.textContent = p.name.toUpperCase() + (isActive && state.activePresetModified ? ' *' : '');
        btn.addEventListener('click', () => recallPreset(p));
        grid.appendChild(btn);
    }
}

function recallPreset(p) {
    if (!state.client.isAuthenticated) {
        setFooter('Connect to recall presets');
        return;
    }
    const t0 = performance.now();
    state.client.presetRecall(p.id).then(resp => {
        state.activePresetId = p.id;
        state.activePresetModified = false;
        const ms = resp.result?.recallMs ?? (performance.now() - t0);
        setFooter(`Recalled ${p.name} (${Number(ms).toFixed(2)} ms)`);
        renderPresets();
        updateTopAndBroadcastStatus();
    }).catch(err => setFooter(err.message));
}

function renderBankTabs() {
    const tabsEl = document.getElementById('bank-tabs');
    if (!tabsEl) return;
    const banks = visibleChannelBanks();
    if (!banks.some(b => b.id === state.channelBankId)) state.channelBankId = 'ch1';
    tabsEl.innerHTML = '';

    for (const bank of banks) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'bank-tab' + (bank.id === state.channelBankId ? ' active' : '');
        btn.textContent = bank.label;
        btn.addEventListener('click', () => {
            state.channelBankId = bank.id;
            renderBankTabs();
            renderWorkspace();
        });
        tabsEl.appendChild(btn);
    }

    document.querySelectorAll('#mix-focus-group [data-mix]').forEach(btn => {
        btn.classList.toggle('active', btn.dataset.mix === state.mixFocus);
    });
}

function assignSourcePayload(chNum, payload) {
    if (!state.client.isAuthenticated) {
        setFooter('Connect to assign channel sources');
        return;
    }
    const ch = state.channels[chNum - 1];
    if (ch) {
        state.lastSourceRevert = {
            chNum,
            prevSource: ch.sourceKind === 'app'
                ? { kind: 'app', exe: ch.sourceDesc }
                : (ch.sourceKind === 'device' ? { kind: 'device', deviceName: ch.sourceDesc } : { kind: ch.sourceKind || 'none' })
        };
    }
    state.client.sourceAssign(chNum, payload).then(() => {
        setFooter(`Assigned ${payload.kind} to CH ${chNum}`);
        refreshSourceList();
    }).catch(err => setFooter(err.message));
}

function renderSimpleStrips() {
    const bankEl = document.getElementById('fader-bank');
    if (!bankEl) return;
    bankEl.innerHTML = '';

    for (const ch of activeChannelBankSlots()) {
        const target = effectiveStripTarget(ch);
        const strip = document.createElement('div');
        strip.className = 'tx2-strip' + (state.selectedCh === ch.num ? ' selected' : '');

        // Slate source-name key with live underline + drag-to-assign drop target
        const srcKey = document.createElement('button');
        srcKey.type = 'button';
        const isLive = isChannelLiveMic(ch) || (ch.on && !ch.mute && ch.peakL > 0.05);
        srcKey.className = 'tx2-source-key' + (isLive ? ' live' : '');
        const chNum = document.createElement('span');
        chNum.className = 'tx2-ch-num';
        chNum.textContent = `CH ${String(ch.num).padStart(2, '0')} | ${ch.sourceDesc}`;
        const chName = document.createElement('span');
        chName.className = 'tx2-ch-name';
        chName.textContent = ch.name;
        srcKey.append(chNum, chName);
        srcKey.addEventListener('click', () => {
            state.selectedCh = ch.num;
            if (state.surfaceMode === 'detailed') renderDetailedPage();
            renderSimpleStrips();
        });
        srcKey.addEventListener('dragover', (e) => {
            e.preventDefault();
            srcKey.classList.add('drag-hover');
        });
        srcKey.addEventListener('dragleave', () => srcKey.classList.remove('drag-hover'));
        srcKey.addEventListener('drop', (e) => {
            e.preventDefault();
            srcKey.classList.remove('drag-hover');
            const raw = e.dataTransfer?.getData('application/json');
            if (raw) {
                try {
                    assignSourcePayload(ch.num, JSON.parse(raw));
                } catch (_) {}
            }
        });

        // Fader with +12..-inf scale and stereo meter
        const area = document.createElement('div');
        area.className = 'tx2-fader-area';
        const fWrap = document.createElement('div');
        fWrap.className = 'fader-with-scale';
        const scale = document.createElement('div');
        scale.className = 'db-scale mono-stat';
        for (const t of ['+12', '0', '-10', '-20', '-40', '-inf']) {
            const s = document.createElement('span');
            s.textContent = t;
            scale.appendChild(s);
        }
        const track = document.createElement('div');
        track.className = 'fader-track';
        const fill = document.createElement('div');
        fill.className = 'fader-fill';
        const thumb = document.createElement('div');
        thumb.className = 'fader-thumb';
        track.append(fill, thumb);
        fWrap.append(scale, track);

        const meterCol = document.createElement('div');
        meterCol.className = 'meter-col';
        const bLBg = document.createElement('div');
        bLBg.className = 'meter-bar-bg';
        const bL = document.createElement('div');
        bL.className = 'meter-bar-fill';
        bL.dataset.meterL = `ch:${ch.num}`;
        bLBg.appendChild(bL);
        const bRBg = document.createElement('div');
        bRBg.className = 'meter-bar-bg';
        const bR = document.createElement('div');
        bR.className = 'meter-bar-fill';
        bR.dataset.meterR = `ch:${ch.num}`;
        bRBg.appendChild(bR);
        meterCol.append(bLBg, bRBg);
        area.append(fWrap, meterCol);

        const dbVal = document.createElement('div');
        dbVal.className = 'tx2-strip-db';

        attachVerticalFader(
            track,
            fill,
            thumb,
            dbVal,
            () => (target.isSend ? getRoute(ch.num, target.out1).level : ch.fader),
            (db) => {
                if (target.isSend) {
                    getRoute(ch.num, target.out1).level = db;
                } else {
                    ch.fader = db;
                }
                if (state.client.isAuthenticated) {
                    state.client.paramSet(target.paramId, db, 5.0).catch(err => setFooter(err.message));
                }
            }
        );

        // PFL key
        const pflBtn = document.createElement('button');
        pflBtn.type = 'button';
        pflBtn.className = 'tx2-pfl-btn' + (ch.pfl ? ' active' : '');
        pflBtn.textContent = 'PFL';
        pflBtn.addEventListener('click', () => {
            ch.pfl = !ch.pfl;
            pflBtn.classList.toggle('active', ch.pfl);
            if (state.client.isAuthenticated) {
                state.client.paramSet(`ch.${ch.num}.pfl`, ch.pfl).catch(err => setFooter(err.message));
            }
        });

        // GAIN / EQ / DYN chips lit only when active
        const chipsRow = document.createElement('div');
        chipsRow.className = 'tx2-proc-chips';
        const gChip = document.createElement('button');
        gChip.type = 'button';
        gChip.className = 'proc-chip' + (isGainActive(ch) ? ' active-gain' : '');
        gChip.textContent = 'GAIN';
        gChip.addEventListener('click', () => openDetailedOnChannel(ch.num, 'channel'));

        const eChip = document.createElement('button');
        eChip.type = 'button';
        eChip.className = 'proc-chip' + (isEqActive(ch) ? ' active-eq' : '');
        eChip.textContent = 'EQ';
        eChip.addEventListener('click', () => openDetailedOnChannel(ch.num, 'eqdyn'));

        const dChip = document.createElement('button');
        dChip.type = 'button';
        dChip.className = 'proc-chip' + (isDynActive(ch) ? ' active-dyn' : '');
        dChip.textContent = 'DYN';
        dChip.addEventListener('click', () => openDetailedOnChannel(ch.num, 'eqdyn'));
        chipsRow.append(gChip, eChip, dChip);

        // Bottom ON/Mute key (red when active & unmuted; slate when muted/off)
        const onBtn = document.createElement('button');
        onBtn.type = 'button';
        const liveOn = target.onValue;
        onBtn.className = 'tx2-on-key' + (liveOn ? ' live-on' : '');
        onBtn.textContent = target.isSend ? (liveOn ? 'SEND ON' : 'OFF') : (liveOn ? 'ON' : 'MUTED');
        onBtn.addEventListener('click', () => {
            if (target.isSend) {
                const cell = getRoute(ch.num, target.out1);
                cell.enabled = !cell.enabled;
                if (state.client.isAuthenticated) {
                    state.client.routeSet(`ch.${ch.num}`, `out.${target.out1}`, { enabled: cell.enabled }).catch(err => setFooter(err.message));
                }
            } else {
                ch.mute = !ch.mute;
                if (state.client.isAuthenticated) {
                    state.client.paramSet(`ch.${ch.num}.mute`, ch.mute).catch(err => setFooter(err.message));
                }
            }
            updateTopAndBroadcastStatus();
            renderSimpleStrips();
        });

        strip.append(srcKey, area, dbVal, pflBtn, chipsRow, onBtn);
        bankEl.appendChild(strip);
    }
    updateMetersDom();
}

function openDetailedOnChannel(chNum, page) {
    state.selectedCh = chNum;
    state.surfaceMode = 'detailed';
    state.detailedPage = page;
    localStorage.setItem('dsd_web_surface_mode', 'detailed');
    renderWorkspace();
}

function makeRotaryCard(label, min, max, val, unit, onChange) {
    const card = document.createElement('div');
    card.className = 'rotary-card';

    const title = document.createElement('span');
    title.className = 'input-label';
    title.textContent = label;

    const svg = document.createElementNS(SVG_NS, 'svg');
    svg.setAttribute('viewBox', '0 0 64 64');
    svg.setAttribute('class', 'rotary-svg');

    const bgArc = document.createElementNS(SVG_NS, 'circle');
    bgArc.setAttribute('cx', '32');
    bgArc.setAttribute('cy', '32');
    bgArc.setAttribute('r', '24');
    bgArc.setAttribute('fill', 'none');
    bgArc.setAttribute('stroke', 'var(--shell-line)');
    bgArc.setAttribute('stroke-width', '5');
    svg.appendChild(bgArc);

    const valArc = document.createElementNS(SVG_NS, 'circle');
    valArc.setAttribute('cx', '32');
    valArc.setAttribute('cy', '32');
    valArc.setAttribute('r', '24');
    valArc.setAttribute('fill', 'none');
    valArc.setAttribute('stroke', 'var(--shell-accent)');
    valArc.setAttribute('stroke-width', '5');
    const circ = 2 * Math.PI * 24;
    const norm = Math.max(0.02, Math.min(1, (Number(val) - min) / Math.max(1e-6, max - min)));
    valArc.setAttribute('stroke-dasharray', `${(norm * circ * 0.78).toFixed(1)} ${circ.toFixed(1)}`);
    valArc.setAttribute('transform', 'rotate(130 32 32)');
    svg.appendChild(valArc);

    const txt = document.createElementNS(SVG_NS, 'text');
    txt.setAttribute('x', '32');
    txt.setAttribute('y', '35');
    txt.setAttribute('text-anchor', 'middle');
    txt.setAttribute('fill', 'var(--shell-text-primary)');
    txt.setAttribute('font-size', '10');
    txt.setAttribute('font-family', 'JetBrains Mono, monospace');
    txt.textContent = Number(val).toFixed(Math.abs(max - min) > 100 ? 0 : 1);
    svg.appendChild(txt);

    const slider = document.createElement('input');
    slider.type = 'range';
    slider.min = String(min);
    slider.max = String(max);
    slider.step = Math.abs(max - min) >= 50 ? '1' : '0.1';
    slider.value = String(val);
    slider.style.width = '100%';
    slider.addEventListener('input', () => {
        const nextVal = Number(slider.value);
        const nNorm = Math.max(0.02, Math.min(1, (nextVal - min) / Math.max(1e-6, max - min)));
        valArc.setAttribute('stroke-dasharray', `${(nNorm * circ * 0.78).toFixed(1)} ${circ.toFixed(1)}`);
        txt.textContent = nextVal.toFixed(Math.abs(max - min) > 100 ? 0 : 1);
        onChange(nextVal);
    });

    const uLabel = document.createElement('span');
    uLabel.className = 'mono-stat';
    uLabel.textContent = unit || '';

    card.append(title, svg, slider, uLabel);
    return card;
}

function renderDetailedChannelSelector(container) {
    const bar = document.createElement('div');
    bar.className = 'bank-tabs ch-selector-bar';
    for (let i = 1; i <= state.channelCount; i++) {
        const ch = state.channels[i - 1];
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'bank-tab' + (state.selectedCh === i ? ' active' : '');
        b.textContent = `CH${i}: ${ch.name}`;
        b.addEventListener('click', () => {
            state.selectedCh = i;
            if (state.detailedPage === 'eqdyn' && state.client.isAuthenticated) {
                state.client.pluginList(i).then(r => {
                    if (r.result?.plugins) ch.plugins = r.result.plugins;
                    renderDetailedPage();
                }).catch(() => renderDetailedPage());
            } else {
                renderDetailedPage();
            }
        });
        bar.appendChild(b);
    }
    container.appendChild(bar);
}

function renderDetailedChannelPage(body) {
    renderDetailedChannelSelector(body);
    const ch = state.channels[state.selectedCh - 1];

    const head = document.createElement('div');
    head.className = 'section-heading';
    head.innerHTML = `<span>CH ${String(ch.num).padStart(2, '0')} INPUT &amp; CONDITIONING (${ch.name})</span><span class="section-rule rule-amber"></span>`;
    body.appendChild(head);

    const knobs = document.createElement('div');
    knobs.className = 'rotary-grid';
    knobs.append(
        makeRotaryCard('GAIN', -20, 20, ch.gain, 'dB', (v) => {
            ch.gain = v;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.gain`, v).catch(e => setFooter(e.message));
        }),
        makeRotaryCard('PAN', -1, 1, ch.pan, 'L/R', (v) => {
            ch.pan = v;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.pan`, v).catch(e => setFooter(e.message));
        }),
        makeRotaryCard('HPF FREQ', 20, 400, ch.hpfFreq, 'Hz', (v) => {
            ch.hpfFreq = v;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.hpf.freq`, v).catch(e => setFooter(e.message));
        }),
        makeRotaryCard('DELAY', 0, 500, ch.delay, 'ms', (v) => {
            ch.delay = v;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.delay`, v).catch(e => setFooter(e.message));
        })
    );
    body.appendChild(knobs);

    const toggles = document.createElement('div');
    toggles.className = 'broadcast-actions-grid';
    toggles.style.gridTemplateColumns = 'repeat(auto-fill, minmax(136px, 1fr))';
    const makeToggle = (lbl, active, onClick) => {
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'action-btn' + (active ? ' active-alarm' : '');
        b.textContent = lbl + ': ' + (active ? 'ON' : 'OFF');
        b.addEventListener('click', onClick);
        return b;
    };
    toggles.append(
        makeToggle('HPF', ch.hpfOn, () => {
            ch.hpfOn = !ch.hpfOn;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.hpf.on`, ch.hpfOn).catch(() => {});
            renderDetailedPage();
        }),
        makeToggle('PHASE INV', ch.phase, () => {
            ch.phase = !ch.phase;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.phase`, ch.phase).catch(() => {});
            renderDetailedPage();
        }),
        makeToggle('FORCE MONO', ch.mono, () => {
            ch.mono = !ch.mono;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.mono`, ch.mono).catch(() => {});
            renderDetailedPage();
        }),
        makeToggle('PAD', ch.pad, () => {
            ch.pad = !ch.pad;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.pad`, ch.pad).catch(() => {});
            renderDetailedPage();
        })
    );

    const phantomBtn = document.createElement('button');
    phantomBtn.type = 'button';
    phantomBtn.className = 'action-btn disabled-state';
    phantomBtn.disabled = true;
    phantomBtn.textContent = '48V PHANTOM (OPEN-Q)';
    phantomBtn.title = 'Engine hardware preamp phantom power API not implemented yet (OPEN-Q-4, R-02)';
    toggles.appendChild(phantomBtn);

    body.appendChild(toggles);
}

function renderDetailedSourcesPage(body) {
    renderDetailedChannelSelector(body);
    const ch = state.channels[state.selectedCh - 1];

    const h1 = document.createElement('div');
    h1.className = 'section-heading';
    h1.innerHTML = `<span>DRAG OR CLICK TO ASSIGN TO CH ${ch.num} (${ch.sourceDesc})</span><span class="section-rule rule-blue"></span>`;
    body.appendChild(h1);

    const palette = document.createElement('div');
    palette.className = 'source-palette';
    const items = [
        { label: 'None (Clear)', payload: { kind: 'none' } },
        { label: 'Sine Wave (1 kHz)', payload: { kind: 'sine', frequencyHz: 1000, amplitude: 0.25 } },
        { label: 'Pink Noise Generator', payload: { kind: 'noise', amplitude: 0.125 } },
        { label: 'Hardware Ch 1-2', payload: { kind: 'device', left: 0, right: 1, deviceName: 'Device 1-2' } },
        { label: 'App: Discord.exe', payload: { kind: 'app', exe: 'Discord.exe' } },
        { label: 'App: Spotify.exe', payload: { kind: 'app', exe: 'Spotify.exe' } }
    ];

    for (const item of items) {
        const pill = document.createElement('button');
        pill.type = 'button';
        pill.className = 'source-pill';
        pill.draggable = true;
        pill.textContent = item.label;
        pill.addEventListener('dragstart', (e) => {
            e.dataTransfer?.setData('application/json', JSON.stringify(item.payload));
        });
        pill.addEventListener('click', () => assignSourcePayload(ch.num, item.payload));
        palette.appendChild(pill);
    }

    const undoBtn = document.createElement('button');
    undoBtn.type = 'button';
    undoBtn.className = 'slate-key' + (state.lastSourceRevert ? '' : ' disabled-state');
    undoBtn.disabled = !state.lastSourceRevert;
    undoBtn.textContent = state.lastSourceRevert
        ? `UNDO ASSIGN (CH ${state.lastSourceRevert.chNum})`
        : 'UNDO SOURCE (M6-08 GLOBAL)';
    undoBtn.addEventListener('click', () => {
        if (!state.lastSourceRevert || !state.client.isAuthenticated) return;
        const rev = state.lastSourceRevert;
        state.lastSourceRevert = null;
        state.client.sourceAssign(rev.chNum, rev.prevSource).then(() => refreshSourceList()).catch(e => setFooter(e.message));
    });
    palette.appendChild(undoBtn);

    body.appendChild(palette);
}

function renderDetailedEqDynPage(body) {
    renderDetailedChannelSelector(body);
    const ch = state.channels[state.selectedCh - 1];

    const hEq = document.createElement('div');
    hEq.className = 'section-heading';
    hEq.innerHTML = `<span>BUILT-IN 4-BAND EQ &amp; HPF (CH ${ch.num})</span><span class="section-rule rule-amber"></span>`;
    body.appendChild(hEq);

    const eqControls = document.createElement('div');
    eqControls.className = 'rotary-grid';
    const bindDsp = (label, key, min, max, unit) =>
        makeRotaryCard(label, min, max, ch.dsp[key], unit, (v) => {
            ch.dsp[key] = v;
            if (state.client.isAuthenticated) {
                state.client.paramSet(`ch.${ch.num}.${key}`, v).catch(e => setFooter(e.message));
            }
        });

    eqControls.append(
        bindDsp('HPF FREQ', 'eq.hpf.freq', 20, 400, 'Hz'),
        bindDsp('LOW FREQ', 'eq.low.freq', 30, 500, 'Hz'),
        bindDsp('LOW GAIN', 'eq.low.gain', -18, 18, 'dB'),
        bindDsp('MID1 FREQ', 'eq.mid1.freq', 100, 2000, 'Hz'),
        bindDsp('MID1 GAIN', 'eq.mid1.gain', -18, 18, 'dB'),
        bindDsp('MID2 FREQ', 'eq.mid2.freq', 800, 12000, 'Hz'),
        bindDsp('MID2 GAIN', 'eq.mid2.gain', -18, 18, 'dB'),
        bindDsp('HIGH FREQ', 'eq.high.freq', 2000, 16000, 'Hz'),
        bindDsp('HIGH GAIN', 'eq.high.gain', -18, 18, 'dB'),
        bindDsp('EQ OUTPUT', 'eq.output', -18, 18, 'dB')
    );
    body.appendChild(eqControls);

    const hDyn = document.createElement('div');
    hDyn.className = 'section-heading';
    hDyn.innerHTML = `<span>GATE &amp; COMPRESSOR (CH ${ch.num})</span><span class="section-rule rule-blue"></span>`;
    body.appendChild(hDyn);

    const dynGrid = document.createElement('div');
    dynGrid.className = 'rotary-grid';
    dynGrid.append(
        bindDsp('GATE THRESH', 'gate.threshold', -80, 0, 'dB'),
        bindDsp('GATE RANGE', 'gate.range', -80, 0, 'dB'),
        bindDsp('COMP THRESH', 'comp.threshold', -60, 0, 'dB'),
        bindDsp('COMP RATIO', 'comp.ratio', 1, 20, ':1'),
        bindDsp('COMP ATTACK', 'comp.attack', 0.1, 100, 'ms'),
        bindDsp('COMP RELEASE', 'comp.release', 10, 2000, 'ms'),
        bindDsp('COMP MAKEUP', 'comp.makeup', 0, 24, 'dB')
    );
    body.appendChild(dynGrid);
}

function busSlotsForCurrentTab() {
    if (state.busBankId === 'grp') return state.groups;
    if (state.busBankId === 'vca') return state.vcas;
    if (state.busBankId === 'aux') return state.auxes;
    if (state.busBankId === 'mtx') return state.matrices;
    if (state.busBankId === 'out') return state.outputs.slice(0, state.outputCount);
    return [state.master];
}

function renderDetailedBusPage(body) {
    const tabs = document.createElement('div');
    tabs.className = 'bank-tabs';
    for (const b of BUS_BANKS) {
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'bank-tab' + (b.id === state.busBankId ? ' active' : '');
        btn.textContent = b.label;
        btn.addEventListener('click', () => {
            state.busBankId = b.id;
            renderDetailedPage();
        });
        tabs.appendChild(btn);
    }
    body.appendChild(tabs);

    const grid = document.createElement('div');
    grid.className = 'param-cards-grid';
    for (const bus of busSlotsForCurrentTab()) {
        const card = document.createElement('div');
        card.className = 'param-card';
        const top = document.createElement('div');
        top.className = 'param-card-top';
        top.innerHTML = `<span>${bus.name}</span><span class="mono-stat">${formatDb(bus.fader)}</span>`;

        const slider = document.createElement('input');
        slider.type = 'range';
        slider.min = '-60';
        slider.max = '12';
        slider.step = '0.5';
        slider.value = String(bus.fader);
        slider.addEventListener('input', () => {
            const v = Number(slider.value);
            bus.fader = v;
            top.lastChild.textContent = formatDb(v);
            const pid = bus.kind === 'master' ? 'master.fader' : `${bus.kind}.${bus.num}.fader`;
            if (state.client.isAuthenticated) state.client.paramSet(pid, v, 5.0).catch(() => {});
        });

        const muteBtn = document.createElement('button');
        muteBtn.type = 'button';
        muteBtn.className = 'action-btn' + (bus.mute ? ' active-alarm' : '');
        muteBtn.textContent = bus.mute ? 'MUTED' : 'ON';
        muteBtn.addEventListener('click', () => {
            bus.mute = !bus.mute;
            const pid = bus.kind === 'master' ? 'master.mute' : `${bus.kind}.${bus.num}.mute`;
            if (state.client.isAuthenticated) state.client.paramSet(pid, bus.mute).catch(() => {});
            renderDetailedPage();
        });

        card.append(top, slider, muteBtn);
        if (bus.kind === 'out') {
            const monBtn = document.createElement('button');
            monBtn.type = 'button';
            monBtn.className = 'slate-key' + (bus.monitor ? ' active' : '');
            monBtn.textContent = bus.monitor ? 'MONITORED: ON' : 'MONITORED: OFF';
            monBtn.addEventListener('click', () => {
                bus.monitor = !bus.monitor;
                if (state.client.isAuthenticated) state.client.paramSet(`out.${bus.num}.monitor`, bus.monitor).catch(() => {});
                updateTopAndBroadcastStatus();
                renderDetailedPage();
            });
            card.appendChild(monBtn);
        }
        grid.appendChild(card);
    }

    if (state.busBankId === 'master') {
        const monCard = document.createElement('div');
        monCard.className = 'param-card';
        monCard.innerHTML = `<div class="param-card-top"><span>MONITOR BUS</span><span class="mono-stat">${formatDb(state.monitor.level)}</span></div>`;
        const monSlider = document.createElement('input');
        monSlider.type = 'range';
        monSlider.min = '-60';
        monSlider.max = '12';
        monSlider.step = '0.5';
        monSlider.value = String(state.monitor.level);
        monSlider.addEventListener('input', () => {
            const v = Number(monSlider.value);
            state.monitor.level = v;
            monCard.firstChild.lastChild.textContent = formatDb(v);
            if (state.client.isAuthenticated) state.client.paramSet('mon.level', v, 5.0).catch(() => {});
        });
        const rowBtns = document.createElement('div');
        rowBtns.style.display = 'flex';
        rowBtns.style.gap = '4px';
        for (const [key, label] of [['dim', 'DIM'], ['mono', 'MONO'], ['mute', 'MUTE']]) {
            const b = document.createElement('button');
            b.type = 'button';
            b.style.flex = '1';
            b.className = 'action-btn' + (state.monitor[key] ? ' active-alarm' : '');
            b.textContent = label;
            b.addEventListener('click', () => {
                state.monitor[key] = !state.monitor[key];
                if (state.client.isAuthenticated) state.client.paramSet(`mon.${key}`, state.monitor[key]).catch(() => {});
                renderDetailedPage();
            });
            rowBtns.appendChild(b);
        }
        monCard.append(monSlider, rowBtns);
        grid.appendChild(monCard);
    }

    body.appendChild(grid);
}

function buildRoutingGroups() {
    const groups = [
        { id: 'grp_mics', label: 'Mics & Vocals', rows: [] },
        { id: 'grp_apps', label: 'Apps & Media', rows: [] },
        { id: 'grp_rest', label: 'Channels 9+', rows: [] }
    ];
    for (let i = 0; i < state.channelCount; i++) {
        const ch = state.channels[i];
        if (i < 2 || ch.num === state.mainMicChannel) groups[0].rows.push(ch);
        else if (i < 8) groups[1].rows.push(ch);
        else groups[2].rows.push(ch);
    }
    return groups.filter(g => g.rows.length > 0);
}

function destinationWarning(outBus) {
    const mic = state.channels[state.mainMicChannel - 1];
    if (outBus.monitor && isChannelLiveMic(mic) && getRoute(mic.num, outBus.num).enabled && !outBus.mute) {
        return { kind: 'echo', msg: 'Live mic routed to monitored output (echo risk)' };
    }
    let anyLiveSend = false;
    for (let i = 1; i <= state.channelCount; i++) {
        if (getRoute(i, outBus.num).enabled && !state.channels[i - 1].mute) {
            anyLiveSend = true;
            break;
        }
    }
    if (outBus.mute && anyLiveSend) {
        return { kind: 'muted', msg: 'Destination is muted with active channel sends' };
    }
    return null;
}

function applyRoutingMatrixPresetByName(presetName) {
    const userPreset = state.presets.find(p => p.name === presetName && p.scope?.routing);
    if (userPreset && state.client.isAuthenticated) {
        state.client.presetRecall(userPreset.id).then(() => {
            state.activeRoutingPresetName = presetName;
            state.routingPresetModified = false;
            renderDetailedPage();
        }).catch(err => setFooter(err.message));
        return;
    }

    const builtIn = BUILTIN_ROUTING_PRESETS.find(p => p.name === presetName);
    if (!builtIn) return;
    state.activeRoutingPresetName = builtIn.name;
    state.routingPresetModified = false;

    const promises = [];
    for (let c = 0; c < state.channelCount; c++) {
        for (let o = 0; o < state.outputCount; o++) {
            const en = builtIn.rule(c, o);
            getRoute(c + 1, o + 1).enabled = en;
            if (state.client.isAuthenticated) {
                promises.push(state.client.routeSet(`ch.${c + 1}`, `out.${o + 1}`, { enabled: en }).catch(() => {}));
            }
        }
    }
    Promise.all(promises).then(() => {
        updateTopAndBroadcastStatus();
        renderDetailedPage();
    });
}

function renderDetailedRoutingPage(body) {
    // 5.3 Header: Preset Selector, Prev/Next, Rename, + Add Preset, Expand/Collapse All
    const toolbar = document.createElement('div');
    toolbar.className = 'matrix-toolbar';

    const presetGroup = document.createElement('div');
    presetGroup.className = 'matrix-preset-group';
    const userRoutingPresets = state.presets.filter(p => p.scope?.routing && !p.isBuiltInMode).map(p => p.name);
    const allPresetNames = [...BUILTIN_ROUTING_PRESETS.map(p => p.name), ...userRoutingPresets];

    const select = document.createElement('select');
    select.className = 'matrix-select';
    for (const name of allPresetNames) {
        const opt = document.createElement('option');
        opt.value = name;
        opt.textContent = name + (name === state.activeRoutingPresetName && state.routingPresetModified ? ' *' : '');
        opt.selected = (name === state.activeRoutingPresetName);
        select.appendChild(opt);
    }
    select.addEventListener('change', () => applyRoutingMatrixPresetByName(select.value));

    const prevBtn = document.createElement('button');
    prevBtn.type = 'button';
    prevBtn.className = 'slate-key';
    prevBtn.textContent = '<';
    prevBtn.addEventListener('click', () => {
        const idx = allPresetNames.indexOf(state.activeRoutingPresetName);
        const nextIdx = (idx <= 0 ? allPresetNames.length - 1 : idx - 1);
        applyRoutingMatrixPresetByName(allPresetNames[nextIdx]);
    });

    const nextBtn = document.createElement('button');
    nextBtn.type = 'button';
    nextBtn.className = 'slate-key';
    nextBtn.textContent = '>';
    nextBtn.addEventListener('click', () => {
        const idx = allPresetNames.indexOf(state.activeRoutingPresetName);
        const nextIdx = (idx + 1) % allPresetNames.length;
        applyRoutingMatrixPresetByName(allPresetNames[nextIdx]);
    });

    const addBtn = document.createElement('button');
    addBtn.type = 'button';
    addBtn.className = 'slate-key';
    addBtn.textContent = '+ ADD PRESET';
    addBtn.addEventListener('click', () => {
        if (!state.client.isAuthenticated) return setFooter('Connect to save routing presets');
        const nextName = 'Matrix ' + (allPresetNames.length + 1);
        state.client.presetStore(nextName, { mix: false, processing: false, routing: true, system: false }, 3.0)
            .then(() => state.client.presetList())
            .then(resp => {
                if (resp.result?.presets) state.presets = resp.result.presets;
                state.activeRoutingPresetName = nextName;
                state.routingPresetModified = false;
                setFooter(`Saved atomic routing preset ${nextName}`);
                renderDetailedPage();
            }).catch(e => setFooter(e.message));
    });

    presetGroup.append(select, prevBtn, nextBtn, addBtn);

    const treeActions = document.createElement('div');
    treeActions.className = 'matrix-tree-actions';
    const groups = buildRoutingGroups();
    const expAll = document.createElement('button');
    expAll.type = 'button';
    expAll.className = 'slate-key';
    expAll.textContent = 'EXPAND ALL';
    expAll.addEventListener('click', () => {
        state.collapsedGroups.clear();
        renderDetailedPage();
    });
    const colAll = document.createElement('button');
    colAll.type = 'button';
    colAll.className = 'slate-key';
    colAll.textContent = 'COLLAPSE ALL';
    colAll.addEventListener('click', () => {
        groups.forEach(g => state.collapsedGroups.add(g.id));
        renderDetailedPage();
    });
    treeActions.append(expAll, colAll);
    toolbar.append(presetGroup, treeActions);
    body.appendChild(toolbar);

    // 5.3 Table with counts + vertical destinations + warnings + tree + check/dot crosspoints + crosshair
    const wrap = document.createElement('div');
    wrap.className = 'matrix-scroll-wrap';
    const table = document.createElement('table');
    table.className = 'matrix-table';

    const thead = document.createElement('thead');
    const hdrRow = document.createElement('tr');
    const corner = document.createElement('th');
    corner.className = 'matrix-corner';
    corner.innerHTML = `<div class="mono-stat">DESTINATIONS (${state.outputCount})</div><div style="font-weight:700;margin-top:6px;">SOURCES (${state.channelCount})</div>`;
    hdrRow.appendChild(corner);

    for (let o = 1; o <= state.outputCount; o++) {
        const outBus = state.outputs[o - 1];
        const th = document.createElement('th');
        th.className = 'matrix-dest-hdr' + (state.focusCell.col === o ? ' crosshair' : '');
        const inner = document.createElement('div');
        inner.className = 'dest-hdr-inner';

        const warn = destinationWarning(outBus);
        const warnSlot = document.createElement('div');
        if (warn) {
            warnSlot.title = warn.msg;
            warnSlot.appendChild(makeSvgIcon('warn', warn.kind === 'echo' ? 'var(--shell-state-alarm)' : 'var(--shell-state-warn)', 14));
        }
        const vLbl = document.createElement('span');
        vLbl.className = 'dest-vertical-label';
        vLbl.textContent = outBus.name;
        inner.append(warnSlot, vLbl);
        th.appendChild(inner);
        hdrRow.appendChild(th);
    }
    thead.appendChild(hdrRow);
    table.appendChild(thead);

    const tbody = document.createElement('tbody');
    for (const grp of groups) {
        const collapsed = state.collapsedGroups.has(grp.id);
        const gTr = document.createElement('tr');
        const gKey = `grp:${grp.id}`;
        const gTh = document.createElement('td');
        const gHdr = document.createElement('div');
        gHdr.className = 'matrix-row-hdr group-row' + (state.focusCell.rowKey === gKey ? ' crosshair' : '');
        gHdr.innerHTML = `<span>${collapsed ? '[+]' : '[-]'} ${grp.label.toUpperCase()}</span><span class="mono-stat">(${grp.rows.length})</span>`;
        gHdr.addEventListener('click', () => {
            if (collapsed) state.collapsedGroups.delete(grp.id);
            else state.collapsedGroups.add(grp.id);
            renderDetailedPage();
        });
        gTh.appendChild(gHdr);
        gTr.appendChild(gTh);

        for (let o = 1; o <= state.outputCount; o++) {
            const td = document.createElement('td');
            const isFocused = (state.focusCell.rowKey === gKey && state.focusCell.col === o);
            const isCross = (state.focusCell.rowKey === gKey || state.focusCell.col === o);
            td.className = 'matrix-cell' + (isFocused ? ' focused' : (isCross ? ' crosshair' : ''));
            let onCount = 0;
            for (const c of grp.rows) {
                if (getRoute(c.num, o).enabled) onCount++;
            }
            const glyphCol = isFocused ? 'var(--shell-text-on-accent)' : 'var(--shell-state-ok)';
            if (onCount === grp.rows.length) {
                td.appendChild(makeSvgIcon('check', glyphCol));
            } else if (onCount > 0) {
                td.appendChild(makeSvgIcon('dot', isFocused ? 'var(--shell-text-on-accent)' : 'var(--shell-state-yellow)'));
            }
            td.addEventListener('click', () => {
                const nextEn = onCount < grp.rows.length;
                state.focusCell = { rowKey: gKey, col: o };
                for (const c of grp.rows) {
                    getRoute(c.num, o).enabled = nextEn;
                    if (state.client.isAuthenticated) state.client.routeSet(`ch.${c.num}`, `out.${o}`, { enabled: nextEn }).catch(() => {});
                }
                state.routingPresetModified = true;
                updateTopAndBroadcastStatus();
                renderDetailedPage();
            });
            gTr.appendChild(td);
        }
        tbody.appendChild(gTr);

        if (!collapsed) {
            for (const ch of grp.rows) {
                const rKey = `ch:${ch.num}`;
                const tr = document.createElement('tr');
                const rowTh = document.createElement('td');
                const rDiv = document.createElement('div');
                rDiv.className = 'matrix-row-hdr' + (state.focusCell.rowKey === rKey ? ' crosshair' : '');
                rDiv.innerHTML = `<span>CH ${String(ch.num).padStart(2, '0')} ${ch.name}</span>`;
                if (isChannelLiveMic(ch)) {
                    const liveTag = document.createElement('span');
                    liveTag.className = 'mono-stat';
                    liveTag.style.color = 'var(--shell-state-live-bright)';
                    liveTag.textContent = 'LIVE';
                    rDiv.appendChild(liveTag);
                }
                rowTh.appendChild(rDiv);
                tr.appendChild(rowTh);

                for (let o = 1; o <= state.outputCount; o++) {
                    const td = document.createElement('td');
                    const isFocused = (state.focusCell.rowKey === rKey && state.focusCell.col === o);
                    const isCross = (state.focusCell.rowKey === rKey || state.focusCell.col === o);
                    td.className = 'matrix-cell' + (isFocused ? ' focused' : (isCross ? ' crosshair' : ''));
                    const route = getRoute(ch.num, o);
                    if (route.enabled) {
                        td.appendChild(makeSvgIcon('check', isFocused ? 'var(--shell-text-on-accent)' : 'var(--shell-state-ok)'));
                    }
                    td.addEventListener('click', () => {
                        state.focusCell = { rowKey: rKey, col: o };
                        route.enabled = !route.enabled;
                        state.routingPresetModified = true;
                        if (state.client.isAuthenticated) {
                            state.client.routeSet(`ch.${ch.num}`, `out.${o}`, { enabled: route.enabled }).catch(e => setFooter(e.message));
                        }
                        updateTopAndBroadcastStatus();
                        renderDetailedPage();
                    });
                    tr.appendChild(td);
                }
                tbody.appendChild(tr);
            }
        }
    }
    table.appendChild(tbody);
    wrap.appendChild(table);
    body.appendChild(wrap);

    // Selected cell level / PRE / pan inspector
    const inspector = document.createElement('div');
    inspector.className = 'matrix-inspector';
    const focusChNum = state.focusCell.rowKey.startsWith('ch:') ? Number(state.focusCell.rowKey.slice(3)) : 1;
    const focusOutNum = state.focusCell.col || 1;
    const cell = getRoute(focusChNum, focusOutNum);
    const chObj = state.channels[focusChNum - 1];
    const outObj = state.outputs[focusOutNum - 1];
    const warn = outObj ? destinationWarning(outObj) : null;

    const lbl = document.createElement('span');
    lbl.className = 'mono-stat';
    lbl.textContent = `${chObj?.name || 'CH'} -> ${outObj?.name || 'OUT'} | ${formatDb(cell.level)} | ${cell.pre ? 'PRE' : 'POST'}` + (warn ? ` | [!] ${warn.msg}` : '');

    const controls = document.createElement('div');
    controls.style.display = 'flex';
    controls.style.gap = '6px';
    controls.style.alignItems = 'center';

    const lvlSlider = document.createElement('input');
    lvlSlider.type = 'range';
    lvlSlider.min = '-60';
    lvlSlider.max = '20';
    lvlSlider.step = '0.5';
    lvlSlider.value = String(cell.level);
    lvlSlider.addEventListener('input', () => {
        cell.level = Number(lvlSlider.value);
        lbl.textContent = `${chObj?.name || 'CH'} -> ${outObj?.name || 'OUT'} | ${formatDb(cell.level)} | ${cell.pre ? 'PRE' : 'POST'}`;
        if (state.client.isAuthenticated) {
            state.client.routeSet(`ch.${focusChNum}`, `out.${focusOutNum}`, { level: cell.level }).catch(() => {});
        }
    });

    const preBtn = document.createElement('button');
    preBtn.type = 'button';
    preBtn.className = 'slate-key' + (cell.pre ? ' active' : '');
    preBtn.textContent = cell.pre ? 'PRE FADER' : 'POST FADER';
    preBtn.addEventListener('click', () => {
        cell.pre = !cell.pre;
        if (state.client.isAuthenticated) {
            state.client.routeSet(`ch.${focusChNum}`, `out.${focusOutNum}`, { pre: cell.pre }).catch(() => {});
        }
        renderDetailedPage();
    });
    controls.append(lvlSlider, preBtn);
    inspector.append(lbl, controls);
    body.appendChild(inspector);
}

function renderDetailedPage() {
    const body = document.getElementById('detailed-page-body');
    const titleEl = document.getElementById('detailed-page-title');
    if (!body || !titleEl) return;

    document.querySelectorAll('#detailed-page-tabs .page-tab').forEach(btn => {
        btn.classList.toggle('active', btn.dataset.page === state.detailedPage);
    });

    const labels = {
        channel: 'CHANNEL INPUTS & CONDITIONING',
        sources: 'SOURCES & DRAG ASSIGNMENT',
        eqdyn: 'EQ & DYNAMICS OVERLAY',
        bus: 'BUSES, OUTPUTS & MONITOR',
        routing: 'ROUTING MATRIX (5.3)'
    };
    titleEl.textContent = labels[state.detailedPage] || 'DETAILED';
    body.innerHTML = '';

    if (state.detailedPage === 'channel') renderDetailedChannelPage(body);
    else if (state.detailedPage === 'sources') renderDetailedSourcesPage(body);
    else if (state.detailedPage === 'eqdyn') renderDetailedEqDynPage(body);
    else if (state.detailedPage === 'bus') renderDetailedBusPage(body);
    else renderDetailedRoutingPage(body);
}

function renderProducerButtonDeck() {
    const wrap = document.getElementById('deck-producer-wrap');
    if (!wrap) return;
    wrap.innerHTML = '';

    // Section 1: Show Modes
    const sec1 = document.createElement('section');
    sec1.className = 'deck-section';
    sec1.innerHTML = `<div class="section-heading"><span>SHOW MODES</span><span class="section-rule rule-amber"></span></div>`;
    const g1 = document.createElement('div');
    g1.className = 'deck-grid';
    for (const p of state.presets.filter(m => m.isBuiltInMode)) {
        const active = (p.id === state.activePresetId) || p.active;
        const tile = document.createElement('button');
        tile.type = 'button';
        tile.className = 'deck-tile' + (active ? ' warn-bar' : ' info-bar');
        if (active) tile.style.borderColor = 'var(--shell-accent)';
        tile.innerHTML = `<div class="deck-tile-top"><span class="deck-tile-name">${p.name.toUpperCase()}</span><span class="deck-tile-state">${active ? 'ACTIVE' : 'RECALL'}</span></div><div class="deck-tile-meter"><div class="deck-tile-meter-fill" style="width:${active ? 100 : 0}%"></div></div>`;
        tile.addEventListener('click', () => recallPreset(p));
        g1.appendChild(tile);
    }
    sec1.appendChild(g1);
    wrap.appendChild(sec1);

    // Section 2: Channel Key Grid
    const sec2 = document.createElement('section');
    sec2.className = 'deck-section';
    sec2.innerHTML = `<div class="section-heading"><span>CHANNELS (${state.channelBankId.toUpperCase()})</span><span class="section-rule rule-red"></span></div>`;
    const g2 = document.createElement('div');
    g2.className = 'deck-grid';
    for (const ch of activeChannelBankSlots()) {
        const tile = document.createElement('button');
        tile.type = 'button';
        tile.className = 'deck-tile' + (ch.mute ? ' muted' : '');
        const pct = linearToMeterPercent(Math.max(ch.peakL, ch.peakR)).toFixed(1);
        tile.innerHTML = `
            <div class="deck-tile-top">
                <span class="deck-tile-name">${ch.name}</span>
                <span class="deck-tile-state">${ch.mute ? 'MUTED' : 'ON'} | ${formatDb(ch.fader)}</span>
            </div>
            <div class="deck-tile-meter"><div class="deck-tile-meter-fill" data-deck-meter="ch:${ch.num}" style="width:${pct}%"></div></div>
        `;
        tile.addEventListener('click', () => {
            ch.mute = !ch.mute;
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${ch.num}.mute`, ch.mute).catch(() => {});
            updateTopAndBroadcastStatus();
            renderProducerButtonDeck();
        });
        g2.appendChild(tile);
    }
    sec2.appendChild(g2);
    wrap.appendChild(sec2);
}

function renderWorkspace() {
    const faderBank = document.getElementById('fader-bank');
    const detPanel = document.getElementById('detailed-panel');
    const tx2Wrap = document.getElementById('tx2-workspace');
    const deckWrap = document.getElementById('deck-producer-wrap');
    const mixBar = document.getElementById('mix-control-bar');

    document.getElementById('mode-simple-btn')?.classList.toggle('active', state.surfaceMode === 'simple');
    document.getElementById('mode-detailed-btn')?.classList.toggle('active', state.surfaceMode === 'detailed');
    document.getElementById('mode-deck-btn')?.classList.toggle('active', state.surfaceMode === 'deck');

    if (state.surfaceMode === 'deck') {
        tx2Wrap.classList.add('hidden');
        deckWrap.classList.remove('hidden');
        mixBar?.classList.remove('hidden');
        renderProducerButtonDeck();
    } else if (state.surfaceMode === 'detailed') {
        deckWrap.classList.add('hidden');
        tx2Wrap.classList.remove('hidden');
        mixBar?.classList.add('hidden');
        faderBank.classList.add('hidden');
        detPanel.classList.remove('hidden');
        renderDetailedPage();
    } else {
        deckWrap.classList.add('hidden');
        tx2Wrap.classList.remove('hidden');
        mixBar?.classList.remove('hidden');
        detPanel.classList.add('hidden');
        faderBank.classList.remove('hidden');
        renderSimpleStrips();
    }
}

function updateTopAndBroadcastStatus() {
    const mic = state.channels[state.mainMicChannel - 1];
    const micLive = isChannelLiveMic(mic);
    const echo = computeEchoRisk();

    const alertBar = document.getElementById('mic-alert-bar');
    if (alertBar) alertBar.classList.toggle('hidden', !micLive);
    document.getElementById('alert-echo-pill')?.classList.toggle('hidden', !echo);

    const monitoredBuses = state.outputs.slice(0, state.outputCount).filter(o => o.monitor);
    const monBusLabel = monitoredBuses.length > 0
        ? (monitoredBuses.length > 1 ? `OUT ${monitoredBuses.map(o => o.num).join('+')}` : monitoredBuses[0].name)
        : 'MAIN';
    const alertMon = document.getElementById('alert-mon-label');
    if (alertMon) alertMon.textContent = `MON ${state.monitor.mute ? 'OFF' : monBusLabel}`;
    const alertHp = document.getElementById('alert-hp-label');
    if (alertHp) alertHp.textContent = `HP ${state.monitor.mute ? 'OFF' : (state.monitor.dim ? 'DIM' : 'ON')}`;

    const topOnAir = document.getElementById('top-on-air-chip');
    if (topOnAir) {
        topOnAir.textContent = micLive ? 'ON AIR' : 'OFF AIR';
        topOnAir.classList.toggle('live', micLive);
    }

    const topMon = document.getElementById('top-monitor-chip');
    if (topMon) topMon.textContent = echo ? `MON ${monBusLabel} [ECHO]` : `MON ${monBusLabel}`;

    const rightOnAir = document.getElementById('right-on-air-block');
    if (rightOnAir) {
        rightOnAir.textContent = micLive ? 'MIC LIVE' : 'OFF AIR';
        rightOnAir.classList.toggle('live', micLive);
    }
    const rightSub = document.getElementById('right-clock-sub');
    if (rightSub) rightSub.textContent = micLive ? 'ON AIR' : 'STANDBY';

    const rateEl = document.getElementById('stat-rate');
    if (rateEl) rateEl.textContent = `${Math.round(state.system.sampleRate / 1000)} kHz`;
    const bufEl = document.getElementById('stat-buf');
    if (bufEl) bufEl.textContent = `${state.system.blockSize} smp`;
    const dspEl = document.getElementById('stat-dsp');
    if (dspEl) dspEl.textContent = `DSP ${Number(state.system.dspLoadPercent || 0).toFixed(1)}%`;

    const lamp = document.getElementById('device-lamp');
    if (lamp) {
        lamp.className = 'device-lamp' + (state.system.xrunCount > 0 ? ' alarm' : (state.system.dspLoadPercent > 35 ? ' warn' : ''));
    }

    const mVal = formatLufsValue(state.loudness.momentaryLufs);
    const iVal = formatLufsValue(state.loudness.integratedLufs);
    const tpVal = formatLufsValue(state.loudness.truePeakDb);
    const lufsStat = document.getElementById('stat-lufs');
    if (lufsStat) lufsStat.textContent = `LUFS ${mVal}`;
    const lm = document.getElementById('loud-m');
    if (lm) lm.textContent = `M ${mVal}`;
    const li = document.getElementById('loud-i');
    if (li) li.textContent = `I ${iVal}`;
    const ltp = document.getElementById('loud-tp');
    if (ltp) ltp.textContent = `TP ${tpVal}`;

    const muteMicBtn = document.getElementById('btn-mute-mic');
    if (muteMicBtn && mic) {
        muteMicBtn.classList.toggle('active-alarm', mic.mute);
        muteMicBtn.textContent = mic.mute ? 'MIC MUTED' : 'MUTE MIC';
    }
}

function updateMetersDom() {
    const useHold = state.meterMode === 'broadcast';
    for (const ch of activeChannelBankSlots()) {
        const key = `ch:${ch.num}`;
        const valL = useHold ? Math.max(ch.rmsL, ch.peakHoldL) : ch.peakL;
        const valR = useHold ? Math.max(ch.rmsR, ch.peakHoldR) : ch.peakR;
        const pctL = linearToMeterPercent(valL).toFixed(1) + '%';
        const pctR = linearToMeterPercent(valR).toFixed(1) + '%';
        const lEl = document.querySelector(`[data-meter-l="${key}"]`);
        const rEl = document.querySelector(`[data-meter-r="${key}"]`);
        const dEl = document.querySelector(`[data-deck-meter="${key}"]`);
        if (lEl) {
            lEl.style.height = pctL;
            lEl.className = 'meter-bar-fill' + (ch.clip ? ' clip' : (valL > 0.7 ? ' hot' : ''));
        }
        if (rEl) {
            rEl.style.height = pctR;
            rEl.className = 'meter-bar-fill' + (ch.clip ? ' clip' : (valR > 0.7 ? ' hot' : ''));
        }
        if (dEl) {
            dEl.style.width = linearToMeterPercent(Math.max(valL, valR)).toFixed(1) + '%';
        }
    }

    const mL = document.getElementById('master-meter-l');
    const mR = document.getElementById('master-meter-r');
    const mstPeakL = state.outputs[0]?.peakL || state.master.peakL || 0;
    const mstPeakR = state.outputs[0]?.peakR || state.master.peakR || 0;
    if (mL) mL.style.height = linearToMeterPercent(mstPeakL).toFixed(1) + '%';
    if (mR) mR.style.height = linearToMeterPercent(mstPeakR).toFixed(1) + '%';
}

function refreshSourceList() {
    if (!state.client.isAuthenticated) return;
    state.client.sourceList().then(resp => {
        const arr = resp.result?.channels || [];
        for (const entry of arr) {
            const ch = state.channels[Number(entry.ch) - 1];
            if (!ch) continue;
            if (entry.name) ch.name = entry.name;
            const src = entry.source || {};
            ch.sourceKind = src.kind || 'none';
            if (src.kind === 'app') ch.sourceDesc = src.exe || 'App';
            else if (src.kind === 'device') ch.sourceDesc = src.deviceName || 'Device';
            else if (src.kind === 'generator.sine') ch.sourceDesc = 'Sine 1k';
            else if (src.kind === 'generator.noise') ch.sourceDesc = 'Noise';
            else ch.sourceDesc = 'None';
        }
        renderWorkspace();
    }).catch(() => {});
}

function fetchInitialEngineState() {
    const c = state.client;
    if (!c.isAuthenticated) return;

    c.presetList().then(resp => {
        if (resp.result?.presets) {
            state.presets = resp.result.presets;
            state.activePresetId = resp.result.activeId || '';
            state.activePresetModified = Boolean(resp.result.activeModified);
            renderPresets();
            updateTopAndBroadcastStatus();
        }
    }).catch(() => {});

    c.systemInfo().then(resp => {
        const r = resp.result;
        if (r) {
            if (r.sampleRate) state.system.sampleRate = r.sampleRate;
            if (r.blockSize) state.system.blockSize = r.blockSize;
            state.system.dspLoadPercent = r.dspLoadPercent ?? 0;
            state.system.xrunCount = r.xrunCount ?? 0;
            if (r.buses?.outputs) state.outputCount = Math.min(8, Math.max(1, r.buses.outputs));
            updateTopAndBroadcastStatus();
        }
    }).catch(() => {});

    refreshSourceList();

    for (const pattern of [
        'ch.*.fader', 'ch.*.gain', 'ch.*.pan', 'ch.*.mute', 'ch.*.pfl', 'ch.*.on',
        'ch.*.phase', 'ch.*.mono', 'ch.*.pad', 'ch.*.hpf.*', 'ch.*.delay', 'ch.*.name',
        'ch.*.gate.*', 'ch.*.eq.*', 'ch.*.comp.*',
        'out.*.send.*', 'out.*.fader', 'out.*.mute', 'out.*.monitor', 'out.*.name',
        'grp.*', 'vca.*', 'aux.*', 'mtx.*', 'master.*', 'mon.*'
    ]) {
        c.paramGet(pattern).then(resp => {
            const vals = resp.result?.values;
            if (vals && typeof vals === 'object') {
                if (pattern === 'ch.*.fader') {
                    const cnt = Object.keys(vals).length;
                    if (cnt > 0) {
                        state.channelCount = Math.min(32, Math.max(8, cnt));
                        renderBankTabs();
                    }
                }
                for (const [k, v] of Object.entries(vals)) applyParamEntry(k, v);
                if (!state.isDragging) renderWorkspace();
                updateTopAndBroadcastStatus();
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
        fetchInitialEngineState();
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
        setFooter(`Protocol error: ${msg?.error?.message || msg?.message || 'Error'}`);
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
                if (ch.gain !== undefined) slot.gain = Number(ch.gain);
                if (ch.pan !== undefined) slot.pan = Number(ch.pan);
            }
        }
        if (Array.isArray(syncMsg.outputs)) {
            for (const o of syncMsg.outputs) {
                const slot = state.outputs[o.index];
                if (!slot) continue;
                slot.name = o.name || slot.name;
                slot.mute = Boolean(o.mute);
                slot.monitor = Boolean(o.monitor);
                slot.fader = Number(o.fader ?? 0);
            }
        }
        renderWorkspace();
        updateTopAndBroadcastStatus();
    };

    client.onParamChanges = (changes) => {
        for (const ev of changes) applyParamEntry(ev.id, ev.value);
        if (!state.isDragging) renderWorkspace();
        updateTopAndBroadcastStatus();
    };

    client.onPresetEvent = (ev) => {
        if (ev.id) state.activePresetId = ev.id;
        state.activePresetModified = Boolean(ev.modified);
        renderPresets();
        updateTopAndBroadcastStatus();
    };

    client.onRoutingEvent = () => {
        if (state.client.isAuthenticated) {
            state.client.paramGet('out.*.send.*').then(resp => {
                for (const [k, v] of Object.entries(resp.result?.values || {})) applyParamEntry(k, v);
                if (state.surfaceMode === 'detailed' && state.detailedPage === 'routing') renderDetailedPage();
                updateTopAndBroadcastStatus();
            }).catch(() => {});
        }
    };

    client.onLoudness = (buses) => {
        const masterOrOut = buses.master || buses['out.1'];
        if (masterOrOut) {
            state.loudness = masterOrOut;
            updateTopAndBroadcastStatus();
        }
    };

    client.onSystemTelemetry = (sys) => {
        if (sys.dspLoadPercent !== undefined) state.system.dspLoadPercent = sys.dspLoadPercent;
        if (sys.xrunCount !== undefined) state.system.xrunCount = sys.xrunCount;
        updateTopAndBroadcastStatus();
    };

    client.onMeters = (channels, outputs) => {
        if (Array.isArray(channels)) {
            for (const m of channels) {
                const slot = state.channels[m.ch];
                if (!slot) continue;
                slot.peakL = Number(m.peakL || 0);
                slot.peakR = Number(m.peakR || 0);
                slot.rmsL = Number(m.rmsL || m.peakL || 0);
                slot.rmsR = Number(m.rmsR || m.peakR || 0);
                slot.peakHoldL = Number(m.peakHoldL || m.peakL || 0);
                slot.peakHoldR = Number(m.peakHoldR || m.peakR || 0);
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

function wireMasterFader() {
    const track = document.getElementById('master-fader-track');
    const fill = document.getElementById('master-fader-fill');
    const thumb = document.getElementById('master-fader-thumb');
    const dbEl = document.getElementById('master-db-val');
    if (!track || !fill || !thumb || !dbEl) return;

    attachVerticalFader(
        track,
        fill,
        thumb,
        dbEl,
        () => state.master.fader,
        (db) => {
            state.master.fader = db;
            if (state.client.isAuthenticated) state.client.paramSet('master.fader', db, 5.0).catch(() => {});
        }
    );
}

function openPresetListModal() {
    const modal = document.getElementById('preset-list-modal');
    const body = document.getElementById('preset-list-body');
    if (!modal || !body) return;
    body.innerHTML = '';

    const note = document.createElement('p');
    note.className = 'mono-stat';
    note.style.whiteSpace = 'normal';
    note.textContent = 'Scope summary per preset (detailed parameter diff preview marked OPEN-Q-3).';
    body.appendChild(note);

    for (const p of state.presets) {
        const card = document.createElement('div');
        card.className = 'param-card';
        const sc = p.scope || {};
        const scopes = [sc.mix && 'MIX', sc.processing && 'PROC', sc.routing && 'ROUTE', sc.system && 'SYS'].filter(Boolean).join(', ') || 'ALL';
        card.innerHTML = `
            <div class="param-card-top">
                <span>${p.name}</span>
                <span class="mono-stat">${scopes} | fade ${Number(p.fadeMs || 3).toFixed(0)} ms</span>
            </div>
        `;
        const btn = document.createElement('button');
        btn.type = 'button';
        btn.className = 'primary-btn';
        btn.textContent = 'Recall';
        btn.addEventListener('click', () => {
            modal.classList.add('hidden');
            recallPreset(p);
        });
        card.appendChild(btn);
        body.appendChild(card);
    }

    modal.classList.remove('hidden');
}

function wireControls() {
    const setSurfaceMode = (mode) => {
        state.surfaceMode = mode;
        localStorage.setItem('dsd_web_surface_mode', mode);
        renderWorkspace();
    };
    document.getElementById('mode-simple-btn')?.addEventListener('click', () => setSurfaceMode('simple'));
    document.getElementById('mode-detailed-btn')?.addEventListener('click', () => setSurfaceMode('detailed'));
    document.getElementById('mode-deck-btn')?.addEventListener('click', () => setSurfaceMode('deck'));

    document.querySelectorAll('#detailed-page-tabs .page-tab').forEach(btn => {
        btn.addEventListener('click', () => {
            state.detailedPage = btn.dataset.page;
            renderDetailedPage();
        });
    });

    document.querySelectorAll('#mix-focus-group [data-mix]').forEach(btn => {
        btn.addEventListener('click', () => {
            state.mixFocus = btn.dataset.mix;
            renderBankTabs();
            renderSimpleStrips();
        });
    });

    document.getElementById('meter-peak-btn')?.addEventListener('click', () => {
        state.meterMode = 'peak';
        document.getElementById('meter-peak-btn').classList.add('active');
        document.getElementById('meter-bcast-btn').classList.remove('active');
        updateMetersDom();
    });
    document.getElementById('meter-bcast-btn')?.addEventListener('click', () => {
        state.meterMode = 'broadcast';
        document.getElementById('meter-bcast-btn').classList.add('active');
        document.getElementById('meter-peak-btn').classList.remove('active');
        setFooter('Display switched to RMS/Hold; calibrated PPM ballistics arrive in M6-02');
        updateMetersDom();
    });

    document.getElementById('preset-list-btn')?.addEventListener('click', openPresetListModal);
    document.getElementById('close-preset-list-btn')?.addEventListener('click', () => {
        document.getElementById('preset-list-modal')?.classList.add('hidden');
    });

    document.getElementById('btn-mute-mic')?.addEventListener('click', () => {
        const mic = state.channels[state.mainMicChannel - 1];
        if (!mic) return;
        mic.mute = !mic.mute;
        updateTopAndBroadcastStatus();
        renderWorkspace();
        if (state.client.isAuthenticated) {
            state.client.paramSet(`ch.${state.mainMicChannel}.mute`, mic.mute).catch(err => setFooter(err.message));
        }
    });

    const coughBtn = document.getElementById('btn-cough');
    if (coughBtn) {
        const engage = () => {
            const mic = state.channels[state.mainMicChannel - 1];
            if (!mic || state.coughPriorMuted !== null) return;
            state.coughPriorMuted = mic.mute;
            mic.mute = true;
            coughBtn.classList.add('active-alarm');
            updateTopAndBroadcastStatus();
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${state.mainMicChannel}.mute`, true).catch(() => {});
        };
        const release = () => {
            const mic = state.channels[state.mainMicChannel - 1];
            if (!mic || state.coughPriorMuted === null) return;
            const prev = state.coughPriorMuted;
            state.coughPriorMuted = null;
            mic.mute = prev;
            coughBtn.classList.remove('active-alarm');
            updateTopAndBroadcastStatus();
            if (state.client.isAuthenticated) state.client.paramSet(`ch.${state.mainMicChannel}.mute`, prev).catch(() => {});
        };
        coughBtn.addEventListener('pointerdown', engage);
        coughBtn.addEventListener('pointerup', release);
        coughBtn.addEventListener('pointercancel', release);
    }

    document.getElementById('btn-brb')?.addEventListener('click', () => setFooter('BRB mode completes in M7-13; toggle Mute Mic for immediate mute'));
    document.getElementById('btn-talkback')?.addEventListener('click', () => {
        if (!state.client.isAuthenticated) return setFooter('Talkback requires engine connection (M6-04)');
        state.client.talkbackSet(true).catch(e => setFooter(e.message));
    });
    document.getElementById('btn-rec')?.addEventListener('click', () => {
        if (!state.client.isAuthenticated) return setFooter('Recording requires engine connection (M6-07)');
        state.client.recStart().catch(e => setFooter(e.message));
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
        if (!document.fullscreenElement) document.documentElement.requestFullscreen?.().catch(() => {});
        else document.exitFullscreen?.().catch(() => {});
    });
}

document.addEventListener('DOMContentLoaded', () => {
    initClient();
    wireControls();
    wireMasterFader();
    updateClock();
    setInterval(updateClock, 1000);

    const q = new URLSearchParams(window.location.search);
    const savedMode = localStorage.getItem('dsd_web_surface_mode');
    const requestedMode = q.get('mode') || (q.get('layout') === 'deck' ? 'deck' : null) || savedMode || 'simple';
    if (['simple', 'detailed', 'deck'].includes(requestedMode)) {
        state.surfaceMode = requestedMode;
    }
    const requestedPage = q.get('page');
    if (['channel', 'sources', 'eqdyn', 'bus', 'routing'].includes(requestedPage)) {
        state.detailedPage = requestedPage;
    }

    renderPresets();
    renderBankTabs();
    renderWorkspace();
    updateTopAndBroadcastStatus();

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
