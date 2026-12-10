import assert from 'node:assert/strict';
import { afterEach, test } from 'node:test';
import { normalizeHost, request } from '../src/api/client.ts';
import {
  ack, alarms, cameraSlugId, cameraStatus, chatReply, displaySettings, httpUrl, integer,
  memories, meshActionResult, meshState, proposalResolution, reply, status, tasks,
} from '../src/api/protocol.ts';
import { knownCommand, lipSyncCommand } from '../src/utils/command.ts';
import { commitBleSettings, decodeBleSettings, encodeBleSettings } from '../src/api/ble-protocol.ts';
import { duration } from '../src/utils/format.ts';

const original = globalThis.fetch;
afterEach(() => { globalThis.fetch = original; });

test('o pacote BLE v1 usa cinco bytes e valida limites e versão', () => {
  const settings = { brightness: 255, volume: 100, mute: true, chirps: false };
  assert.deepEqual([...Buffer.from(encodeBleSettings(settings), 'base64')], [1, 255, 100, 1, 0]);
  assert.deepEqual(decodeBleSettings(encodeBleSettings(settings)), settings);
  assert.throws(() => encodeBleSettings({ ...settings, volume: 101 }));
  for (const packet of [[2, 80, 40, 0, 1], [1, 80, 40, 2, 1], [1, 80, 40]]) {
    assert.throws(() => decodeBleSettings(Buffer.from(packet).toString('base64')));
  }
});

test('a escrita BLE preserva ajustes não editados e aguarda a confirmação por leitura', async () => {
  const current = { brightness: 128, volume: 35, mute: false, chirps: true };
  const saved = { ...current, mute: true };
  const reads = [current, current, saved];
  const writes: string[] = [];
  const result = await commitBleSettings(async () => reads.shift()!, async value => { writes.push(value); }, { mute: true });
  assert.equal(writes.length, 1);
  assert.deepEqual(decodeBleSettings(writes[0]), saved);
  assert.deepEqual(result, saved);
});

test('a placa antiga tem fallback e a revisão nova informa faces e valores de tela', () => {
  const old = status({ ok: true, state: 'IDLE' });
  assert.equal(old.capabilities.emotions, null);
  assert.equal(old.capabilities.sounds, null);
  assert.equal(old.display, null);
  const display = { rotation: 3, inverted: true, brightness: 35 };
  const updated = status({ ok: true, state: 'IDLE', api_revision: 3, display,
    capabilities: { display: true, lip_sync: true, memory_proposals: true, emotions: ['NEUTRAL', 'CURIOUS', 'BORED', 'SILENT', 'ANGEL', 'COOL', 'CRAZY', 'LIAR'],
      sounds: ['happy', 'new_chime', 'new_chime', 'invalid value', 1] } });
  assert.deepEqual(updated.display, display);
  assert.equal(updated.capabilities.emotions?.at(-1), 'LIAR');
  assert.deepEqual(updated.capabilities.sounds, ['happy', 'new_chime']);
  assert.deepEqual(displaySettings({ ok: true, ...display }), display);
  assert.throws(() => displaySettings({ ok: true, ...display, brightness: 256 }));
});

test('a proposta distingue respostas antigas, pendências e resolução expirada', () => {
  assert.equal(chatReply({ ok: true, reply: 'Olá' }).proposal, undefined);
  assert.equal(chatReply({ ok: true, reply: 'Olá', memory_proposal: null }).proposal, null);
  const proposal = { id: '0123456789abcdef', fact: 'Prefere chá' };
  assert.deepEqual(chatReply({ ok: true, reply: 'Confirmar?', memory_proposal: proposal }).proposal, proposal);
  assert.throws(() => chatReply({ ok: true, reply: 'Confirmar?', memory_proposal: { ...proposal, id: 'antigo' } }));
  assert.deepEqual(proposalResolution({ ok: true, resolved: false, message: 'Expirou' }), { resolved: false, message: 'Expirou' });
});

test('sincronização labial usa formato aceito pelo firmware e valida limites', () => {
  assert.equal(lipSyncCommand('0,5', '1'), 'CMD:LIPSYNC=0.500000,1.000000');
  assert.ok(knownCommand('CMD:LIPSYNC=0,1'));
  assert.ok(!knownCommand('CMD:LIPSYNC=0,1,2'));
  assert.throws(() => lipSyncCommand('', '1'));
  assert.throws(() => lipSyncCommand('0', '1.01'));
});

test('aceita mDNS e IPv4 e rejeita URLs que mudariam o destino', () => {
  assert.equal(normalizeHost(' HTTP://Ciborgue.Local:80/ '), 'http://ciborgue.local');
  assert.equal(normalizeHost('192.168.4.1'), 'http://192.168.4.1');
  for (const host of ['https://ciborgue.local', '256.0.0.1', 'x.local:81', 'x.local/api', 'abc@ciborgue.local']) {
    assert.throws(() => normalizeHost(host));
  }
});

test('valida status e usa valores seguros para telemetria incompleta', () => {
  const data = status({ ok: true, state: 'IDLE', timer_total_s: 200000, sfx_mute: 'false', led_b: 300 });
  assert.equal(data.timerTotal, 86400);
  assert.equal(data.mute, false);
  assert.equal(data.rgb[2], 255);
  assert.ok(Number.isNaN(data.temp));
  assert.throws(() => status({ ok: true }));
});

test('decodifica listas reais e preserva alarme único e desativado', () => {
  assert.deepEqual(tasks([{ id: 1, title: 'Teste', done: true }]), [{ id: 1, title: 'Teste', done: true }]);
  assert.deepEqual(memories(['uma memória']), ['uma memória']);
  assert.deepEqual(alarms([{ id: 1, hour: 9, minute: 5, enabled: false, daysMask: 0 }]),
    [{ id: 1, hour: 9, minute: 5, enabled: false, daysMask: 0, label: 'Despertador' }]);
  assert.throws(() => tasks([{ id: '1' }]));
  assert.throws(() => memories({ memories: [] }));
});

test('valida limites numéricos, duração e comandos parametrizados', () => {
  assert.equal(integer('086', 1, 86400, 'Timer'), 86);
  assert.throws(() => integer('1e2', 1, 86400, 'Timer'));
  assert.throws(() => integer('86401', 1, 86400, 'Timer'));
  assert.equal(duration(86400), '24:00:00');
  assert.equal(duration(-4), '00:00:00');
  assert.equal(knownCommand('CMD:TFT_BRI=255'), true);
  assert.equal(knownCommand('RGB:0,80,256'), false);
  assert.equal(knownCommand('STATE:PORTAL'), true);
  assert.equal(knownCommand('EMOTION:MALICE'), true);
});

test('envia GET e POST em JSON e usa o decodificador', async () => {
  globalThis.fetch = async (url, init) => {
    assert.equal(String(url), 'http://ciborgue.local/api/chat');
    assert.equal(init?.method, 'POST');
    assert.equal(new Headers(init?.headers).get('content-type'), 'application/json');
    assert.deepEqual(JSON.parse(String(init?.body)), { message: 'Olá' });
    return Response.json({ ok: true, reply: 'Olá!' });
  };
  assert.equal(await request('http://ciborgue.local', 'chat', reply, { message: 'Olá' }), 'Olá!');
  globalThis.fetch = async (_, init) => {
    assert.equal(init?.method, 'GET');
    assert.equal(init?.body, undefined);
    return Response.json({ ok: true, state: 'IDLE' });
  };
  assert.equal((await request('http://ciborgue.local', 'status', status)).state, 'IDLE');
});

test('trata HTTP, recusa, JSON inválido e timeout', async () => {
  globalThis.fetch = async () => new Response('offline', { status: 503 });
  await assert.rejects(request('http://ciborgue.local', 'status', status), /HTTP 503/);
  globalThis.fetch = async () => new Response('<html>');
  await assert.rejects(request('http://ciborgue.local', 'status', status), /JSON inválido/);
  globalThis.fetch = async () => Response.json({ ok: false });
  await assert.rejects(request('http://ciborgue.local', 'portal', ack, {}), /recusou/);
  globalThis.fetch = (_, init) => new Promise((_, reject) => {
    init?.signal?.addEventListener('abort', () => reject(new Error('aborted')));
  });
  await assert.rejects(request('http://ciborgue.local', 'status', status, undefined, { timeout: 5 }), /demorou/);
});

test('decodifica campos novos de status, câmeras, mesh e URLs HTTP diretas', () => {
  const legacy = status({ ok: true, state: 'IDLE' });
  assert.equal(legacy.capabilities.cameras, false);
  assert.equal(legacy.capabilities.cameraUpsert, false);
  assert.equal(legacy.capabilities.mesh, false);
  assert.equal(legacy.sfxPhysical, null);
  assert.equal(legacy.bleEnabled, null);

  const modern = status({
    ok: true, state: 'IDLE', api_revision: 3,
    capabilities: { cameras: true, camera_upsert: true, mesh: true },
    pomo_active: true, pomo_phase: 'FOCUS', pomo_rem_s: 900, pomo_total_s: 1500, pomo_goal: 'Estudo',
    sfx_physical: false, ble_enabled: true,
    device_id: 'cib-1', device_name: 'Ciborgue Mesa', device_room: 'Escritorio', mesh_peers: 2,
    cam_active: true, cam_id: 'cam-1', cam_sentinel: true, cam_patrol: false,
  });
  assert.equal(modern.capabilities.cameras, true);
  assert.equal(modern.capabilities.cameraUpsert, true);
  assert.equal(modern.capabilities.mesh, true);
  assert.equal(modern.pomoPhase, 'FOCUS');
  assert.equal(modern.pomoTotal, 1500);
  assert.equal(modern.sfxPhysical, false);
  assert.equal(modern.bleEnabled, true);
  assert.equal(modern.deviceName, 'Ciborgue Mesa');
  assert.equal(modern.meshPeers, 2);
  assert.equal(modern.camActive, true);

  const cams = cameraStatus({
    ok: true, viewing: true, active_id: 'cam-1', active_name: 'Portão', active_badge: 'AO VIVO',
    sentinel_enabled: true, patrol_enabled: false, patrol_interval_s: 20, count: 1,
    cameras: [{ id: 'cam-1', name: 'Portão', mode: 'BRIDGE', sentinel: true, has_url: true }],
  });
  assert.equal(cams.viewing, true);
  assert.equal(cams.patrolIntervalS, 20);
  assert.equal(cams.cameras[0].name, 'Portão');

  const mState = meshState({
    ok: true, device_id: 'cib-1', device_name: 'Ciborgue', device_room: 'Sala',
    peers: [{ id: 'cib-2', name: 'Quarto', room: 'Quarto', ip: '192.168.1.33', state: 'IDLE', emotion: 'HAPPY', rssi: -55 }],
  });
  assert.equal(mState.peers[0].rssi, -55);
  assert.equal(meshActionResult({ ok: true, message: 'Enviado', peers: mState.peers }).message, 'Enviado');

  assert.equal(httpUrl(' http://192.168.1.50/snapshot.jpg '), 'http://192.168.1.50/snapshot.jpg');
  assert.throws(() => httpUrl('rtsp://192.168.1.50/onvif1'));
  assert.throws(() => httpUrl('javascript:alert(1)'));
  assert.equal(cameraSlugId('Portão Garagem!'), 'mob-portao-garagem');
});

test('propaga mensagens JSON de erro e valida novos comandos CMD', async () => {
  globalThis.fetch = async () => Response.json({ ok: false, error: 'Limite de 4 cameras atingido.' }, { status: 400 });
  await assert.rejects(request('http://ciborgue.local', 'cameras', cameraStatus, { action: 'upsert' }), /Limite de 4 cameras/);

  globalThis.fetch = async () => Response.json({ ok: false, message: 'Aguarde 42s antes de iniciar outro dialogo.' });
  await assert.rejects(request('http://ciborgue.local', 'mesh', meshActionResult, { action: 'dialog' }), /Aguarde 42s/);

  assert.equal(knownCommand('CMD:TASKS_CARD'), true);
  assert.equal(knownCommand('CMD:CAM_STOP'), true);
  assert.equal(knownCommand('CMD:CAM_VIEW=cam-1'), true);
  assert.equal(knownCommand('CMD:CAM_SENTINEL=1'), true);
  assert.equal(knownCommand('CMD:CAM_PATROL=1|15'), true);
  assert.equal(knownCommand('CMD:BLE=1'), true);
  assert.equal(knownCommand('CMD:IDENTITY=Robo|Sala'), true);
  assert.equal(knownCommand('CMD:LISTEN'), true);
  assert.equal(knownCommand('CMD:AUDIO_TEST'), true);
  assert.equal(knownCommand('CMD:MIC_TEST'), true);
  assert.equal(knownCommand('CMD:MIC_VAD=1'), true);
  assert.equal(knownCommand('CMD:MIC_THRESH=700'), true);
  assert.equal(knownCommand('CMD:TTS_VOICE=Kore'), true);
  assert.equal(knownCommand('CMD:SPEAK=Ola'), true);

  const audioStatus = status({
    ok: true, state: 'IDLE', api_revision: 3,
    capabilities: { physical_audio: true, voice_listen: true },
    sfx_physical: true, mic_vad: true, mic_rms: 312, mic_listening: true, tts_voice: 'Kore', tts_speaking: false,
  });
  assert.equal(audioStatus.capabilities.physicalAudio, true);
  assert.equal(audioStatus.capabilities.voiceListen, true);
  assert.equal(audioStatus.micVad, true);
  assert.equal(audioStatus.micRms, 312);
  assert.equal(audioStatus.micListening, true);
  assert.equal(audioStatus.ttsVoice, 'Kore');
});
