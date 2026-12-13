/**
 * DSDCP v2 live integration test for WebClient/dsdcp.js against the headless DSD Mixer engine.
 */

import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const require = createRequire(import.meta.url);
const { DSDCPClient } = require('./dsdcp.js');

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(__dirname, '..');
const engineExe = path.join(repoRoot, 'build', 'DSDMixer_artefacts', 'Release', 'DSD Mixer.exe');

assert.ok(fs.existsSync(engineExe), `Engine executable not found: ${engineExe}`);

const WS_PORT = 9197;
const OSC_PORT = 9097;
const TEST_PIN = '739104';
const WS_URL = `ws://127.0.0.1:${WS_PORT}`;

function sleep(ms) {
    return new Promise((resolve) => setTimeout(resolve, ms));
}

async function testQrParsing() {
    const jsonQr = DSDCPClient.parseQrPairingPayload(
        '{"url":"wss://192.168.1.50:9100","code":"ONE_TIME_ABC","fingerprint":"AA:BB:CC"}'
    );
    assert.deepEqual(jsonQr, {
        url: 'wss://192.168.1.50:9100',
        code: 'ONE_TIME_ABC',
        fingerprint: 'AA:BB:CC'
    });

    const urlQr = DSDCPClient.parseQrPairingPayload('wss://10.0.0.5:9100');
    assert.deepEqual(urlQr, {
        url: 'wss://10.0.0.5:9100',
        code: '',
        fingerprint: ''
    });

    assert.equal(DSDCPClient.parseQrPairingPayload('not-a-url'), null);
}

async function waitForBadPinRejection() {
    for (let attempt = 0; attempt < 50; attempt++) {
        const result = await new Promise((resolve) => {
            const client = new DSDCPClient({ clientName: 'BadPinProbe', clientType: 'tablet' });
            let settled = false;
            const timer = setTimeout(() => {
                if (settled) return;
                settled = true;
                client.disconnect();
                resolve({ retry: true });
            }, 600);

            client.onError = (msg) => {
                const code = msg?.error?.code || msg?.code || 0;
                if (code === 4010 && !settled) {
                    settled = true;
                    clearTimeout(timer);
                    client.disconnect();
                    resolve({ rejectedWith4010: true });
                } else if (!settled) {
                    settled = true;
                    clearTimeout(timer);
                    client.disconnect();
                    resolve({ retry: true });
                }
            };
            client.connect({ url: WS_URL, pin: '000000', autoReconnect: false });
        });

        if (result.rejectedWith4010) {
            return;
        }
        await sleep(150);
    }
    throw new Error('Engine did not reject invalid PIN with 4010 within timeout');
}

async function connectValidClient() {
    return await new Promise((resolve, reject) => {
        const client = new DSDCPClient({ clientName: 'WebClientTest', clientType: 'tablet' });
        let welcomeMsg = null;
        let syncMsg = null;
        const paramChanges = [];

        client.onParamChanges = (changes) => {
            for (const c of changes) paramChanges.push(c);
        };

        const timer = setTimeout(() => {
            client.disconnect();
            reject(new Error('Timed out waiting for welcome + sync on valid PIN'));
        }, 4000);

        const maybeDone = () => {
            if (welcomeMsg && syncMsg) {
                clearTimeout(timer);
                resolve({ client, welcomeMsg, syncMsg, paramChanges });
            }
        };

        client.onWelcome = (msg) => {
            welcomeMsg = msg;
            maybeDone();
        };
        client.onSync = (msg) => {
            syncMsg = msg;
            maybeDone();
        };
        client.onError = (msg) => {
            clearTimeout(timer);
            client.disconnect();
            reject(new Error(`Unexpected protocol error: ${JSON.stringify(msg)}`));
        };

        client.connect({ url: WS_URL, pin: TEST_PIN, autoReconnect: false });
    });
}

async function main() {
    await testQrParsing();

    const engineProc = spawn(engineExe, [
        '--remote-only',
        '--isolated',
        '--bind=127.0.0.1',
        `--port=${WS_PORT}`,
        `--osc-port=${OSC_PORT}`,
        `--pin=${TEST_PIN}`,
        '--quit-after=25'
    ], {
        cwd: repoRoot,
        stdio: 'ignore',
        windowsHide: true
    });

    const watchdog = setTimeout(() => {
        try { engineProc.kill(); } catch (_) {}
        console.error('Watchdog timeout exceeded (20 s)');
        process.exit(2);
    }, 20000);

    try {
        await waitForBadPinRejection();
        const { client, welcomeMsg, syncMsg, paramChanges } = await connectValidClient();

        assert.equal(welcomeMsg.version, 2);
        assert.equal(welcomeMsg.session?.role, 'control');
        assert.ok(Array.isArray(syncMsg.channels) && syncMsg.channels.length === 16);

        const chFaders = await client.paramGet('ch.*.fader');
        assert.equal(chFaders.ok, true);
        assert.ok(Object.keys(chFaders.result?.values || {}).length >= 16);
        assert.ok(typeof chFaders.result?.values?.['ch.16.fader'] === 'number');

        const plist = await client.presetList();
        const names = (plist.result?.presets || []).map((p) => p.name);
        for (const required of ['Singing', 'Chat', 'Narrator', 'Radio']) {
            assert.ok(names.includes(required), `Missing built-in preset ${required}`);
        }

        const recallResp = await client.presetRecall('mode.radio');
        assert.equal(recallResp.ok, true);

        await client.paramSet('ch.1.fader', -6.0);
        const faderGet = await client.paramGet('ch.1.fader');
        assert.ok(Math.abs(Number(faderGet.result?.values?.['ch.1.fader']) - (-6.0)) < 0.05);

        for (const id of ['grp.1.fader', 'vca.1.fader', 'aux.1.fader', 'mtx.1.fader', 'out.1.fader', 'master.fader', 'mon.level']) {
            const resp = await client.paramGet(id);
            assert.equal(resp.ok, true, `Expected ok for param.get ${id}`);
            assert.ok(typeof resp.result?.values?.[id] === 'number', `Expected numeric value for ${id}`);
        }

        await client.paramSet('ch.1.mute', true);
        await sleep(80);
        const sawMuteTrue = paramChanges.some((c) => c.id === 'ch.1.mute' && c.value === true);
        assert.ok(sawMuteTrue, 'Expected onParamChanges event for ch.1.mute=true');
        await client.paramSet('ch.1.mute', false);

        const info = await client.systemInfo();
        assert.equal(info.ok, true);
        assert.ok(typeof info.result?.dspLoadPercent === 'number');

        const tmpRecWav = path.join(os.tmpdir(), 'dsd_webclient_rec_test.wav');
        const tmpRecCsv = path.join(os.tmpdir(), 'dsd_webclient_rec_test_markers.csv');
        try { fs.unlinkSync(tmpRecWav); } catch (_) {}
        try { fs.unlinkSync(tmpRecCsv); } catch (_) {}
        const recOn = await client.recStart({ path: tmpRecWav, format: 'pcm24' });
        assert.equal(recOn.ok, true);
        assert.equal(recOn.result?.recording, true);
        const recOff = await client.recStop();
        assert.equal(recOff.ok, true);
        assert.equal(recOff.result?.recording, false);
        assert.ok(fs.existsSync(tmpRecWav), 'Expected recStart to create WAV file');
        try { fs.unlinkSync(tmpRecWav); } catch (_) {}
        try { fs.unlinkSync(tmpRecCsv); } catch (_) {}

        const tbOn = await client.talkbackSet(true);
        assert.equal(tbOn.ok, true);
        const tbOff = await client.talkbackSet(false);
        assert.equal(tbOff.ok, true);

        await assert.rejects(
            () => client.sourceAssign(2, { kind: 'player', path: 'test.wav' }),
            (err) => Number(err.code) === 5010
        );

        // M5-17 Detailed mode endpoints: source.list/assign, route.set, EQ/DYN params, routing preset store/recall/delete
        await client.sourceAssign(2, { kind: 'sine', frequencyHz: 1000, amplitude: 0.25 });
        const slist = await client.sourceList(2);
        assert.equal(slist.ok, true);
        assert.equal(slist.result?.channels?.[0]?.source?.kind, 'generator.sine');
        await client.sourceAssign(2, { kind: 'none' });

        await client.routeSet('ch.1', 'out.2', { enabled: true, level: -3.0, pre: false });
        const routeCheck = await client.paramGet('out.2.send.ch.1.enabled');
        assert.equal(routeCheck.result?.values?.['out.2.send.ch.1.enabled'], true);

        await client.paramSet('ch.1.eq.low.gain', 3.5);
        const eqGet = await client.paramGet('ch.1.eq.low.gain');
        assert.ok(Math.abs(Number(eqGet.result?.values?.['ch.1.eq.low.gain']) - 3.5) < 0.05);

        const pListRes = await client.pluginList(1);
        assert.equal(pListRes.ok, true);

        const stored = await client.presetStore('M517 Matrix Test', { mix: false, processing: false, routing: true, system: false }, 3.0);
        assert.equal(stored.ok, true);
        const storedId = stored.result?.id;
        assert.ok(storedId);
        const recMat = await client.presetRecall(storedId);
        assert.equal(recMat.ok, true);
        const delMat = await client.presetDelete(storedId);
        assert.equal(delMat.ok, true);

        client.disconnect();
        console.log('[PASS] WebClient DSDCP v2 integration test passed all checks');
    } finally {
        clearTimeout(watchdog);
        try { engineProc.kill(); } catch (_) {}
    }
}

main().catch((err) => {
    console.error('[FAIL] WebClient DSDCP v2 integration test:', err);
    process.exit(1);
});
