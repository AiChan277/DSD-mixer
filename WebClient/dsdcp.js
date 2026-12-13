/**
 * DSD Control Protocol (DSDCP v2 / v1) WebSocket Client Library
 * Supports PIN, one-time QR pairing code, and persistent 256-bit device tokens over wss:// or ws://.
 */

class DSDCPClient {
    constructor(options = {}) {
        this.ws = null;
        this.url = '';
        this.pin = '';
        this.pairingCode = '';
        this.deviceToken = '';
        this.expectedFingerprint = '';
        this.clientName = options.clientName || 'DSD Web Remote';
        this.clientType = options.clientType || 'tablet';
        this.clientId = null;
        this.deviceId = '';
        this.role = 'control';
        this.protocolVersion = 2;
        this.capabilities = null;

        this.isConnected = false;
        this.isAuthenticated = false;
        this.reconnectTimer = null;
        this.autoReconnect = true;
        this.reconnectIntervalMs = 2500;

        this.pingTimer = null;
        this.lastPingTime = 0;
        this.latencyMs = 0;

        this.nextSeq = 1;
        this.pendingCommands = new Map(); // key ("seq:<n>" | "id:<s>") -> { resolve, reject, timeout }

        this.onConnect = null;
        this.onDisconnect = null;
        this.onError = null;
        this.onWelcome = null;
        this.onDeviceTokenIssued = null;
        this.onSync = null;
        this.onParamChanges = null;
        this.onPresetEvent = null;
        this.onRoutingEvent = null;
        this.onLoudness = null;
        this.onSystemTelemetry = null;
        this.onChannelState = null;
        this.onOutputState = null;
        this.onRouteState = null;
        this.onMeters = null;
        this.onLatency = null;
    }

    static parseQrPairingPayload(rawText) {
        const trimmed = String(rawText || '').trim();
        if (!trimmed) return null;
        if (trimmed.startsWith('{')) {
            try {
                const parsed = JSON.parse(trimmed);
                if (parsed && typeof parsed.url === 'string') {
                    return {
                        url: parsed.url,
                        code: parsed.code ? String(parsed.code) : '',
                        fingerprint: parsed.fingerprint ? String(parsed.fingerprint) : ''
                    };
                }
            } catch (_) {
                return null;
            }
        }
        if (/^wss?:\/\//i.test(trimmed)) {
            return { url: trimmed, code: '', fingerprint: '' };
        }
        return null;
    }

    connect(urlOrConfig, legacyPin = '', legacyName = '') {
        let cfg;
        if (typeof urlOrConfig === 'string') {
            cfg = {
                url: urlOrConfig,
                pin: legacyPin,
                clientName: legacyName || this.clientName
            };
        } else {
            cfg = urlOrConfig || {};
        }

        this.url = cfg.url || this.url;
        this.pin = cfg.pin !== undefined ? String(cfg.pin) : this.pin;
        this.pairingCode = cfg.code !== undefined ? String(cfg.code) : this.pairingCode;
        this.deviceToken = cfg.token !== undefined ? String(cfg.token) : this.deviceToken;
        this.expectedFingerprint = cfg.fingerprint !== undefined ? String(cfg.fingerprint) : this.expectedFingerprint;
        if (cfg.clientName) this.clientName = cfg.clientName;
        if (cfg.clientType) this.clientType = cfg.clientType;
        this.autoReconnect = cfg.autoReconnect !== undefined ? Boolean(cfg.autoReconnect) : true;

        this._cleanupWs();

        try {
            const WsCtor = (typeof WebSocket !== 'undefined') ? WebSocket : globalThis.WebSocket;
            this.ws = new WsCtor(this.url);
            this.ws.binaryType = 'blob';

            this.ws.onopen = () => {
                this.isConnected = true;
                this._sendHello();
                this._startHeartbeat();
                if (this.onConnect) this.onConnect();
            };

            this.ws.onmessage = (event) => {
                this._handleMessage(event.data);
            };

            this.ws.onclose = () => {
                this._handleClose();
            };

            this.ws.onerror = (err) => {
                if (this.onError) this.onError({ error: { code: 5000, message: err?.message || 'WebSocket connection error' } });
            };
        } catch (e) {
            if (this.onError) this.onError({ error: { code: 5000, message: e.message || 'WebSocket construction failed' } });
            this._handleClose();
        }
    }

    disconnect() {
        this.autoReconnect = false;
        if (this.isConnected && this.ws) {
            this._sendGoodbye();
        }
        this._cleanupWs();
        if (this.onDisconnect) this.onDisconnect();
    }

    _cleanupWs() {
        this.isConnected = false;
        this.isAuthenticated = false;
        this._stopHeartbeat();

        for (const req of this.pendingCommands.values()) {
            clearTimeout(req.timeout);
            req.reject(new Error('Connection closed'));
        }
        this.pendingCommands.clear();

        if (this.ws) {
            this.ws.onopen = null;
            this.ws.onmessage = null;
            this.ws.onclose = null;
            this.ws.onerror = null;
            try { this.ws.close(); } catch (_) {}
            this.ws = null;
        }
    }

    _handleClose() {
        const wasConnected = this.isConnected;
        this.isConnected = false;
        this.isAuthenticated = false;
        this._stopHeartbeat();

        for (const req of this.pendingCommands.values()) {
            clearTimeout(req.timeout);
            req.reject(new Error('Disconnected'));
        }
        this.pendingCommands.clear();

        if (wasConnected && this.onDisconnect) {
            this.onDisconnect();
        }

        if (this.autoReconnect && !this.reconnectTimer) {
            this.reconnectTimer = setTimeout(() => {
                this.reconnectTimer = null;
                if (this.autoReconnect) {
                    this.connect({
                        url: this.url,
                        pin: this.pin,
                        code: this.pairingCode,
                        token: this.deviceToken,
                        fingerprint: this.expectedFingerprint,
                        clientName: this.clientName,
                        clientType: this.clientType,
                        autoReconnect: this.autoReconnect
                    });
                }
            }, this.reconnectIntervalMs);
        }
    }

    _sendHello() {
        const auth = {};
        if (this.deviceToken) {
            auth.token = this.deviceToken;
        } else if (this.pairingCode) {
            auth.code = this.pairingCode;
        } else {
            auth.pin = this.pin;
        }

        this._send({
            type: 'hello',
            protocol: 'DSDCP',
            version: 2,
            client: {
                name: this.clientName,
                type: this.clientType,
                id: this.deviceId || ('web_' + Math.random().toString(36).slice(2, 10))
            },
            auth
        });
    }

    _sendGoodbye() {
        this._send({
            type: 'goodbye',
            reason: 'User disconnected'
        });
    }

    _startHeartbeat() {
        this._stopHeartbeat();
        this.pingTimer = setInterval(() => {
            if (this.isConnected) {
                this.lastPingTime = Date.now();
                this._send({ type: 'ping', timestamp: Date.now() });
            }
        }, 5000);
    }

    _stopHeartbeat() {
        if (this.pingTimer) {
            clearInterval(this.pingTimer);
            this.pingTimer = null;
        }
    }

    _send(obj) {
        if (this.ws && this.ws.readyState === 1) {
            this.ws.send(JSON.stringify(obj));
        }
    }

    _handleMessage(data) {
        let msg;
        try {
            msg = JSON.parse(typeof data === 'string' ? data : String(data));
        } catch (e) {
            return;
        }

        switch (msg.type) {
            case 'welcome':
                this.isAuthenticated = true;
                this.clientId = msg.session?.clientId || null;
                this.role = msg.session?.role || 'control';
                this.protocolVersion = msg.version || 2;
                this.capabilities = msg.session?.capabilities || null;
                if (msg.session?.deviceToken) {
                    this.deviceToken = msg.session.deviceToken;
                    this.deviceId = msg.session.deviceId || this.deviceId;
                    this.pairingCode = '';
                    if (this.onDeviceTokenIssued) {
                        this.onDeviceTokenIssued({
                            deviceToken: this.deviceToken,
                            deviceId: this.deviceId,
                            role: this.role,
                            url: this.url,
                            fingerprint: this.expectedFingerprint
                        });
                    }
                }
                if (this.onWelcome) this.onWelcome(msg);
                this.subscribe(['param', 'preset', 'routing', 'loudness', 'system', 'meter', 'channel.state', 'output.state', 'route.state'], true, 50);
                break;

            case 'sync':
                if (this.onSync) this.onSync(msg);
                break;

            case 'event':
                this._handleEvent(msg);
                break;

            case 'response':
                this._handleResponse(msg);
                break;

            case 'pong':
                if (this.lastPingTime > 0) {
                    this.latencyMs = Math.max(0, Math.round(Date.now() - this.lastPingTime));
                    if (this.onLatency) this.onLatency(this.latencyMs);
                }
                break;

            case 'error':
                if (msg.seq !== undefined && this.pendingCommands.has('seq:' + msg.seq)) {
                    this._rejectPending('seq:' + msg.seq, msg.code || 5000, msg.message || 'Command failed');
                } else {
                    if (msg.error?.code === 4010 && this.deviceToken) {
                        // Saved device token invalidated/revoked; fall back to PIN/code on manual retry.
                        this.deviceToken = '';
                    }
                    if (this.onError) this.onError(msg);
                }
                break;

            default:
                break;
        }
    }

    _handleEvent(msg) {
        if (msg.event === 'param' && Array.isArray(msg.changes) && this.onParamChanges) {
            this.onParamChanges(msg.changes, msg.source || 'internal');
        } else if (msg.event === 'preset' && this.onPresetEvent) {
            this.onPresetEvent(msg);
        } else if (msg.event === 'routing' && this.onRoutingEvent) {
            this.onRoutingEvent(msg);
        } else if (msg.event === 'loudness' && msg.buses && this.onLoudness) {
            this.onLoudness(msg.buses);
        } else if (msg.event === 'system' && this.onSystemTelemetry) {
            this.onSystemTelemetry(msg);
        } else if (msg.event === 'channel.state' && this.onChannelState) {
            this.onChannelState(msg.channel, msg.state);
        } else if (msg.event === 'output.state' && this.onOutputState) {
            this.onOutputState(msg.output, msg.state);
        } else if (msg.event === 'route.state' && this.onRouteState) {
            this.onRouteState(msg.channel, msg.output, msg.state);
        } else if ((msg.event === 'meters' || msg.event === 'meter') && this.onMeters) {
            this.onMeters(msg.channels || [], msg.outputs || []);
        }
    }

    _rejectPending(key, code, message) {
        const req = this.pendingCommands.get(key);
        if (!req) return;
        this.pendingCommands.delete(key);
        clearTimeout(req.timeout);
        const err = new Error(message);
        err.code = code;
        req.reject(err);
    }

    _handleResponse(msg) {
        const key = (msg.seq !== undefined && this.pendingCommands.has('seq:' + msg.seq))
            ? ('seq:' + msg.seq)
            : (msg.id && this.pendingCommands.has('id:' + msg.id) ? ('id:' + msg.id) : null);

        if (!key) return;
        const req = this.pendingCommands.get(key);
        this.pendingCommands.delete(key);
        clearTimeout(req.timeout);

        const isOk = (msg.ok === true) || (msg.success === true);
        if (isOk) {
            req.resolve(msg);
        } else {
            const err = new Error(msg.message || msg.error?.message || 'Command failed');
            err.code = msg.code || msg.error?.code || 5000;
            req.reject(err);
        }
    }

    sendCommand(method, params = {}, extra = {}) {
        return new Promise((resolve, reject) => {
            if (!this.isConnected || !this.isAuthenticated) {
                reject(new Error('Not connected or not authenticated'));
                return;
            }

            const seq = this.nextSeq++;
            const id = 'cmd_' + seq;
            const key = 'seq:' + seq;
            const cmd = Object.assign({
                type: 'command',
                seq,
                id,
                method,
                params
            }, extra);

            const timeout = setTimeout(() => {
                if (this.pendingCommands.has(key)) {
                    this.pendingCommands.delete(key);
                    reject(new Error('Command timeout (method: ' + method + ')'));
                }
            }, 3500);

            this.pendingCommands.set(key, { resolve, reject, timeout });
            this._send(cmd);
        });
    }

    subscribe(topics = ['param', 'preset', 'routing', 'loudness', 'system', 'meter'], meteringEnabled = true, intervalMs = 50) {
        this._send({
            type: 'subscribe',
            topics,
            events: topics,
            meters: {
                enabled: meteringEnabled,
                intervalMs: Math.max(50, intervalMs)
            }
        });
    }

    requestSync() {
        return this.sendCommand('sync.request', {});
    }

    paramSet(id, value, rampMs = null) {
        const params = { id, value };
        if (rampMs !== null && rampMs !== undefined) params.rampMs = Number(rampMs);
        return this.sendCommand('param.set', params);
    }

    paramGet(id) {
        return this.sendCommand('param.get', { id });
    }

    presetList() {
        return this.sendCommand('preset.list', {});
    }

    presetRecall(idOrName, byName = false, transitionMs = null) {
        const params = byName ? { name: String(idOrName) } : { id: String(idOrName) };
        if (transitionMs !== null && transitionMs !== undefined) params.transitionMs = Number(transitionMs);
        return this.sendCommand('preset.recall', params);
    }

    presetStore(name, scope = {}, fadeMs = 3.0, id = null) {
        const params = { name: String(name), scope, fadeMs: Number(fadeMs) };
        if (id) params.id = String(id);
        return this.sendCommand('preset.store', params);
    }

    presetDelete(id) {
        return this.sendCommand('preset.delete', { id: String(id) });
    }

    sourceList(ch = null) {
        const params = ch ? { ch: Number(ch) } : {};
        return this.sendCommand('source.list', params);
    }

    sourceAssign(ch, source) {
        return this.sendCommand('source.assign', { ch: Number(ch), source });
    }

    pluginList(ch) {
        return this.sendCommand('plugin.list', { ch: Number(ch) });
    }

    pluginBypass(ch, slot, bypassed) {
        return this.sendCommand('plugin.bypass', { ch: Number(ch), slot: Number(slot), bypassed: Boolean(bypassed) });
    }

    routeSet(from, to, fields = {}) {
        return this.sendCommand('route.set', Object.assign({ from: String(from), to: String(to) }, fields));
    }

    systemInfo() {
        return this.sendCommand('system.info', {});
    }

    loudnessReset() {
        return this.sendCommand('loudness.reset', {});
    }

    loudnessTarget(bus, targetLufs) {
        return this.sendCommand('loudness.target', { bus, targetLufs: Number(targetLufs) });
    }

    recStart(params = {}) { return this.sendCommand('rec.start', params || {}); }
    recStop() { return this.sendCommand('rec.stop', {}); }
    talkbackSet(enabled) { return this.sendCommand('talkback.set', { on: Boolean(enabled) }); }
    surfaceLock(locked) { return this.sendCommand('surface.lock', { locked: Boolean(locked) }); }
}

if (typeof module !== 'undefined' && module.exports) {
    module.exports = { DSDCPClient };
}
