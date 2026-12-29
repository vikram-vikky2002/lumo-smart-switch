// Runs the Google Home flow against the local bridge, step by step:
// login form -> code -> tokens -> SYNC -> QUERY -> offline check -> EXECUTE (ON/OFF) -> DISCONNECT.
// Start the server first (npm start), then run: node test-bridge.js
// Notes:
// - The EXECUTE steps really switch the relay on and off.
// - The offline check asks you to cut the board's power, then switch it back on.

require('dotenv/config');
const readline = require('readline/promises');
const { stdin: input, stdout: output } = require('process');

const BASE = process.env.TEST_BASE || 'http://localhost:3000';
const REDIRECT = 'http://localhost/callback'; // any URL works for this test
const DEVICE_ID = 'lumo-relay1';

let failures = 0;
function check(cond, msg) {
  console.log((cond ? 'PASS ' : 'FAIL ') + msg);
  if (!cond) failures++;
}

async function pause(question) {
  const rl = readline.createInterface({ input, output });
  await rl.question('\n>>> ' + question + ' Press Enter to continue... ');
  rl.close();
}

async function fulfil(token, intent, payload = {}) {
  const requestId = 'test-' + Date.now() + '-' + Math.random().toString(36).slice(2, 8);
  const res = await fetch(BASE + '/fulfillment', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + token },
    body: JSON.stringify({ requestId, inputs: [{ intent, payload }] }),
  });
  const body = await res.json().catch(() => ({}));
  check(body.requestId === requestId, `${intent}: response echoes requestId`);
  return { status: res.status, body };
}

function onOffCommand(on) {
  return {
    commands: [{
      devices: [{ id: DEVICE_ID }],
      execution: [{ command: 'action.devices.commands.OnOff', params: { on } }],
    }],
  };
}

async function queryDevice(token) {
  const r = await fulfil(token, 'action.devices.QUERY', { devices: [{ id: DEVICE_ID }] });
  return r.body.payload?.devices?.[DEVICE_ID];
}

async function main() {
  // 1. Login form (what you do on /auth). Expect a redirect with a code.
  const form = new URLSearchParams({
    client_id: process.env.OAUTH_CLIENT_ID,
    redirect_uri: REDIRECT,
    state: 'teststate',
    username: process.env.BRIDGE_USER,
    password: process.env.BRIDGE_PASS,
  });
  let res = await fetch(BASE + '/auth', { method: 'POST', body: form, redirect: 'manual' });
  const location = res.headers.get('location');
  check(res.status === 302 && !!location, 'login form redirects with a code');
  if (!location) return;
  const code = new URL(location).searchParams.get('code');
  check(!!code, 'authorization code received');

  // 2. Exchange the code for tokens, the way Google does (form-encoded).
  const tokenForm = new URLSearchParams({
    grant_type: 'authorization_code',
    code,
    client_id: process.env.OAUTH_CLIENT_ID,
    client_secret: process.env.OAUTH_CLIENT_SECRET,
  });
  res = await fetch(BASE + '/token', { method: 'POST', body: tokenForm });
  const tokens = await res.json();
  check(res.status === 200 && !!tokens.access_token, 'code exchanged for access token');
  if (!tokens.access_token) return;
  const token = tokens.access_token;

  // 3. Refresh token works too.
  const refreshForm = new URLSearchParams({
    grant_type: 'refresh_token',
    refresh_token: tokens.refresh_token,
    client_id: process.env.OAUTH_CLIENT_ID,
    client_secret: process.env.OAUTH_CLIENT_SECRET,
  });
  res = await fetch(BASE + '/token', { method: 'POST', body: refreshForm });
  check(res.status === 200 && !!(await res.json()).access_token, 'refresh token issues a new access token');

  // 4. Wrong client secret must be rejected.
  const badSecret = new URLSearchParams({
    grant_type: 'authorization_code',
    code: 'not-a-real-code',
    client_id: process.env.OAUTH_CLIENT_ID,
    client_secret: 'wrong-secret',
  });
  res = await fetch(BASE + '/token', { method: 'POST', body: badSecret });
  check(res.status === 401, 'token endpoint rejects a wrong client secret');

  // 5. Fulfillment must reject requests without a token.
  const noAuth = await fetch(BASE + '/fulfillment', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ requestId: 'x', inputs: [{ intent: 'action.devices.SYNC' }] }),
  });
  check(noAuth.status === 401, 'fulfillment rejects requests without a token');

  // 6. SYNC: the device list Google will show.
  let r = await fulfil(token, 'action.devices.SYNC');
  const devices = r.body.payload?.devices ?? [];
  check(devices.length === 1 && devices[0].id === DEVICE_ID, 'SYNC lists Lumo Relay 1');
  check(devices[0]?.type === 'action.devices.types.SWITCH', 'SYNC device type is SWITCH');

  // 7. QUERY while online.
  const online = await queryDevice(token);
  check(!!online && online.status === 'SUCCESS' && online.online === true, 'QUERY reports the board online');
  if (!online || online.online !== true) {
    console.log('      The board is offline, so the offline check and EXECUTE steps may not be valid.');
  }

  // 8. Offline check: you cut the board's power, the script checks the offline state.
  await pause('Cut the power to the ESP32 and wait about 30 seconds.');
  const offline = await queryDevice(token);
  check(!!offline && offline.online === false, 'QUERY reports the board offline after power-off');
  r = await fulfil(token, 'action.devices.EXECUTE', onOffCommand(true));
  check(r.body.payload?.commands?.[0]?.status === 'OFFLINE', 'EXECUTE while offline returns OFFLINE');

  await pause('Power the ESP32 back on and wait until the serial log shows the MQTT connection.');
  const back = await queryDevice(token);
  check(!!back && back.online === true, 'QUERY reports the board online again');

  // 9. EXECUTE ON, then check.
  r = await fulfil(token, 'action.devices.EXECUTE', onOffCommand(true));
  check(r.body.payload?.commands?.[0]?.status === 'SUCCESS', 'EXECUTE ON succeeds');
  await new Promise(resolve => setTimeout(resolve, 2000));
  check((await queryDevice(token))?.on === true, 'relay reports ON after EXECUTE ON');

  // 10. EXECUTE OFF, then check.
  r = await fulfil(token, 'action.devices.EXECUTE', onOffCommand(false));
  check(r.body.payload?.commands?.[0]?.status === 'SUCCESS', 'EXECUTE OFF succeeds');
  await new Promise(resolve => setTimeout(resolve, 2000));
  check((await queryDevice(token))?.on === false, 'relay reports OFF after EXECUTE OFF');

  // 11. DISCONNECT: Google sends it when the account is unlinked. Expect an empty body.
  res = await fetch(BASE + '/fulfillment', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + token },
    body: JSON.stringify({ requestId: 'disc-1', inputs: [{ intent: 'action.devices.DISCONNECT' }] }),
  });
  const disconnectBody = await res.json().catch(() => null);
  check(res.status === 200 && disconnectBody !== null && Object.keys(disconnectBody).length === 0, 'DISCONNECT returns an empty body');

  console.log(failures === 0 ? '\nAll checks passed.' : `\n${failures} check(s) failed.`);
}

main().catch(err => {
  console.error('Test crashed:', err.message);
  process.exit(1);
});
