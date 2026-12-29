// Google Home bridge for the Lumo relay.
// Google calls this server over HTTPS (account linking + fulfillment).
// The server turns those calls into the same MQTT messages the ESP32 already uses.

require('dotenv/config'); // reads google-bridge/.env for local runs

const express = require('express');
const crypto = require('crypto');
const mqtt = require('mqtt');

// Refuse to start with missing settings, so no request can match an unset value.
const REQUIRED_ENV = ['BRIDGE_USER', 'BRIDGE_PASS', 'OAUTH_CLIENT_ID', 'OAUTH_CLIENT_SECRET', 'MQTT_URL', 'MQTT_USER', 'MQTT_PASS'];
const missing = REQUIRED_ENV.filter(name => !process.env[name]);
if (missing.length) {
  console.error('Missing settings: ' + missing.join(', ') + '. Set them in .env or in Railway.');
  process.exit(1);
}

const PORT = process.env.PORT || 3000;
const BRIDGE_USER = process.env.BRIDGE_USER;           // login for the account-linking page
const BRIDGE_PASS = process.env.BRIDGE_PASS;
const OAUTH_CLIENT_ID = process.env.OAUTH_CLIENT_ID;   // from the Google Home developer console
const OAUTH_CLIENT_SECRET = process.env.OAUTH_CLIENT_SECRET;
const MQTT_URL = process.env.MQTT_URL;                 // e.g. mqtts://YOUR_BROKER_ADDRESS:8883
const MQTT_USER = process.env.MQTT_USER;
const MQTT_PASS = process.env.MQTT_PASS;

const AGENT_USER_ID = 'lumo-owner';
const DEVICE_ID = 'lumo-relay1';
const TOPIC_SET = 'home/esp32/relay1/set';
const TOPIC_STATE = 'home/esp32/relay1/state';
const TOPIC_STATUS = 'home/esp32/status';
const TOPIC_SCHED_SET = 'home/esp32/relay1/schedule/set';
const TOPIC_SCHED_STATE = 'home/esp32/relay1/schedule';
const TOPIC_EVENT = 'home/esp32/relay1/event';

// Latest values from the board, kept up to date by MQTT.
let relayOn = false;
let online = false;
let schedule = { en: false, on: '', off: '', ntp: false };
const switchLogs = []; // Recent switch events (newest first, max 100)

const TOKEN_SECRET = process.env.TOKEN_SECRET || OAUTH_CLIENT_SECRET;

// Short-lived in-memory store for single-use authorization codes (exchanged within seconds).
const authCodes = new Map();     // code -> { expires, clientId }

const randomToken = () => crypto.randomBytes(32).toString('hex');
const now = () => Date.now();

// Stateless HMAC-signed tokens so access and refresh tokens survive server restarts/redeploys.
function signToken(payload) {
  const data = Buffer.from(JSON.stringify(payload)).toString('base64url');
  const sig = crypto.createHmac('sha256', TOKEN_SECRET).update(data).digest('base64url');
  return `${data}.${sig}`;
}

function verifyToken(token, expectedType) {
  if (typeof token !== 'string') return null;
  const parts = token.split('.');
  if (parts.length !== 2) return null;
  const [data, sig] = parts;
  const expectedSig = crypto.createHmac('sha256', TOKEN_SECRET).update(data).digest('base64url');
  const sigBuf = Buffer.from(sig);
  const expectedBuf = Buffer.from(expectedSig);
  if (sigBuf.length !== expectedBuf.length || !crypto.timingSafeEqual(sigBuf, expectedBuf)) {
    return null;
  }
  try {
    const payload = JSON.parse(Buffer.from(data, 'base64url').toString('utf8'));
    if (payload.type !== expectedType) return null;
    if (payload.exp && payload.exp < now()) return null;
    return payload;
  } catch {
    return null;
  }
}

// ── MQTT ───────────────────────────────────────────────────────────────────
const mqttClient = mqtt.connect(MQTT_URL, {
  username: MQTT_USER,
  password: MQTT_PASS,
  clientId: 'lumo-bridge-' + randomToken().slice(0, 8),
  reconnectPeriod: 5000,
});

mqttClient.on('connect', () => {
  console.log('[MQTT] connected');
  mqttClient.subscribe([TOPIC_STATE, TOPIC_STATUS, TOPIC_SCHED_STATE, TOPIC_EVENT]);
});
mqttClient.on('error', (err) => console.log('[MQTT] error:', err.message));
mqttClient.on('message', (topic, payload) => {
  const value = payload.toString();
  if (topic === TOPIC_STATE) relayOn = value === 'ON';
  if (topic === TOPIC_STATUS) online = value === 'online';
  if (topic === TOPIC_SCHED_STATE) {
    try { schedule = JSON.parse(value); } catch { }
  }
  if (topic === TOPIC_EVENT) {
    try {
      const ev = JSON.parse(value);
      const ist = new Date().toLocaleString('en-IN', { timeZone: 'Asia/Kolkata', hour12: true });
      const entry = { ts: ist, on: !!ev.on, src: ev.src || 'unknown' };
      switchLogs.unshift(entry);
      if (switchLogs.length > 100) switchLogs.pop();
      console.log(`[EVENT] ${entry.ts} | ${entry.on ? 'ON' : 'OFF'} | via ${entry.src}`);
    } catch { }
  }
});

// ── Web app ────────────────────────────────────────────────────────────────
const app = express();
app.use(express.urlencoded({ extended: false }));
app.use(express.json());

app.get('/', (req, res) => res.send('Lumo Google bridge is running. <a href="/schedule">Open Schedule UI</a>'));

// ── Schedule UI & API (Basic Auth using BRIDGE_USER / BRIDGE_PASS) ─────────
function requireBasicAuth(req, res, next) {
  const auth = req.headers.authorization || '';
  if (auth.startsWith('Basic ')) {
    const [u, p] = Buffer.from(auth.slice(6), 'base64').toString().split(':');
    if (u === BRIDGE_USER && p === BRIDGE_PASS) return next();
  }
  res.setHeader('WWW-Authenticate', 'Basic realm="Lumo Schedule"');
  return res.status(401).send('Authentication required');
}

app.get('/api/schedule', requireBasicAuth, (req, res) => {
  res.json({ online, relayOn, schedule, logs: switchLogs });
});

app.post('/api/schedule', requireBasicAuth, (req, res) => {
  const en = req.body.en ? 1 : 0;
  const on = typeof req.body.on === 'string' ? req.body.on.trim() : '';
  const off = typeof req.body.off === 'string' ? req.body.off.trim() : '';
  const validTime = (t) => t === '' || /^([01]\d|2[0-3]):[0-5]\d$/.test(t);
  if (!validTime(on) || !validTime(off)) {
    return res.status(400).json({ error: 'Invalid time format (use HH:MM)' });
  }
  const payload = `${en},${on},${off}`;
  mqttClient.publish(TOPIC_SCHED_SET, payload, { qos: 1, retain: true });
  schedule = { ...schedule, en: !!en, on, off };
  res.json({ ok: true, schedule });
});

app.post('/api/relay', requireBasicAuth, (req, res) => {
  const wantOn = !!req.body.on;
  mqttClient.publish(TOPIC_SET, wantOn ? 'ON' : 'OFF', { qos: 1 });
  relayOn = wantOn;
  res.json({ ok: true, relayOn });
});

app.get('/schedule', requireBasicAuth, (req, res) => {
  const initialJson = JSON.stringify({ online, relayOn, schedule, logs: switchLogs }).replace(/</g, '\\u003c');
  res.send(`<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Front Gate Light — Schedule</title>
<style>
  body{font-family:system-ui,sans-serif;background:#0f172a;color:#f8fafc;margin:0;padding:20px;display:flex;justify-content:center}
  .card{background:#1e293b;border:1px solid #334155;border-radius:14px;padding:22px;width:100%;max-width:400px}
  h2{margin:0 0 6px;font-size:20px} .sub{color:#94a3b8;font-size:13px;margin-bottom:16px}
  .pill{display:inline-block;padding:4px 10px;border-radius:99px;font-size:12px;font-weight:600;margin-right:6px;background:#334155}
  .on{background:#14532d;color:#86efac} .off{background:#7f1d1d;color:#fca5a5}
  label{display:block;margin-top:14px;font-size:14px;color:#cbd5e1}
  input[type=time]{width:100%;box-sizing:border-box;padding:10px;margin-top:6px;border-radius:8px;border:1px solid #475569;background:#0f172a;color:#f8fafc;font-size:16px}
  .row{display:flex;gap:10px;margin-top:18px}
  button{flex:1;padding:12px;border:0;border-radius:8px;font-size:15px;font-weight:600;cursor:pointer}
  .save{background:#3b82f6;color:#fff} .btn-on{background:#22c55e;color:#052e16} .btn-off{background:#ef4444;color:#fff}
  .chk{display:flex;align-items:center;gap:10px;margin-top:16px;font-size:15px}
  .msg{margin-top:12px;font-size:13px;color:#93c5fd;min-height:18px}
</style>
</head>
<body>
<div class="card">
  <h2>Front Gate Light</h2>
  <div class="sub">On-Chip Daily Schedule (IST) — Works even when Wi-Fi is off</div>
  <div id="badges"><span class="pill">Loading...</span></div>
  <label class="chk"><input type="checkbox" id="en"> Enable Daily Schedule</label>
  <label>Turn ON Time (leave empty to skip)<input type="time" id="onTime"></label>
  <label>Turn OFF Time (leave empty to skip)<input type="time" id="offTime"></label>
  <div class="row"><button class="save" onclick="save()">Save Schedule</button></div>
  <div class="row">
    <button class="btn-on" onclick="setRelay(true)">Turn ON</button>
    <button class="btn-off" onclick="setRelay(false)">Turn OFF</button>
  </div>
  <div class="msg" id="msg"></div>
  <div style="display:flex;justify-content:space-between;align-items:center;margin:18px 0 8px">
    <h3 style="margin:0;font-size:15px;color:#cbd5e1">Recent Switch Logs</h3>
    <button onclick="load()" style="flex:0;padding:4px 10px;font-size:12px;background:#334155;color:#f8fafc">Refresh</button>
  </div>
  <div id="logs" style="max-height:220px;overflow:auto;font-size:12px;background:#0f172a;border:1px solid #334155;border-radius:8px;padding:8px">Loading...</div>
</div>
<script>
function render(d, updateInputs){
  if(updateInputs){
    document.getElementById('en').checked = !!d.schedule.en;
    document.getElementById('onTime').value = d.schedule.on || '';
    document.getElementById('offTime').value = d.schedule.off || '';
  }
  document.getElementById('badges').innerHTML =
    '<span class="pill '+(d.online?'on':'off')+'">'+(d.online?'ESP Online':'ESP Offline')+'</span>'+
    '<span class="pill '+(d.relayOn?'on':'off')+'">Light: '+(d.relayOn?'ON':'OFF')+'</span>'+
    '<span class="pill">NTP: '+(d.schedule.ntp?'Synced':'Waiting')+'</span>';
  const logsEl = document.getElementById('logs');
  logsEl.innerHTML = (d.logs && d.logs.length)
    ? d.logs.map(l => '<div style="padding:4px 0;border-bottom:1px solid #1e293b"><b>'+(l.on?'ON':'OFF')+'</b> &bull; '+l.src+' &bull; <span style="color:#94a3b8">'+l.ts+'</span></div>').join('')
    : '<div style="color:#94a3b8">No switch events logged yet.</div>';
}
async function load(updateInputs){
  try{
    const r = await fetch('/api/schedule', { credentials: 'same-origin' });
    if(!r.ok) throw new Error('HTTP ' + r.status);
    render(await r.json(), !!updateInputs);
  }catch(e){
    document.getElementById('msg').textContent = 'Load error: ' + e.message;
  }
}
async function save(){
  const body = { en: document.getElementById('en').checked, on: document.getElementById('onTime').value, off: document.getElementById('offTime').value };
  const r = await fetch('/api/schedule',{method:'POST',credentials:'same-origin',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
  document.getElementById('msg').textContent = r.ok ? 'Saved! (Queued via retained MQTT)' : 'Error saving schedule';
  setTimeout(() => load(true), 800);
}
async function setRelay(on){
  await fetch('/api/relay',{method:'POST',credentials:'same-origin',headers:{'Content-Type':'application/json'},body:JSON.stringify({on})});
  setTimeout(() => load(false), 500);
}
render(${initialJson}, true);
setInterval(() => load(false), 5000);
</script>
</body></html>`);
});

// Account linking, step 1: Google sends the user here.
app.get('/auth', (req, res) => {
  const { client_id, redirect_uri, state } = req.query;
  if (client_id !== OAUTH_CLIENT_ID) return res.status(400).send('Unknown client');
  res.send(`<!doctype html><html><body style="font-family:sans-serif;max-width:320px;margin:40px auto">
    <h2>Link Lumo</h2>
    <form method="post" action="/auth">
      <input type="hidden" name="client_id" value="${client_id}">
      <input type="hidden" name="redirect_uri" value="${redirect_uri}">
      <input type="hidden" name="state" value="${state}">
      <p><input name="username" placeholder="Username" required style="width:100%"></p>
      <p><input name="password" type="password" placeholder="Password" required style="width:100%"></p>
      <p><button type="submit">Link</button></p>
    </form></body></html>`);
});

// Account linking, step 2: user submits the form.
app.post('/auth', (req, res) => {
  const { client_id, redirect_uri, state, username, password } = req.body;
  if (client_id !== OAUTH_CLIENT_ID) return res.status(400).send('Unknown client');
  if (username !== BRIDGE_USER || password !== BRIDGE_PASS) {
    return res.status(401).send('Wrong username or password');
  }
  const code = randomToken();
  authCodes.set(code, { expires: now() + 5 * 60 * 1000, clientId: client_id });
  const url = new URL(redirect_uri);
  url.searchParams.set('code', code);
  url.searchParams.set('state', state);
  res.redirect(url.toString());
});

// Account linking, step 3: Google exchanges the code for tokens.
app.post('/token', (req, res) => {
  const auth = req.headers.authorization || '';
  let clientId = req.body.client_id;
  let clientSecret = req.body.client_secret;
  if (auth.startsWith('Basic ')) {
    [clientId, clientSecret] = Buffer.from(auth.slice(6), 'base64').toString().split(':');
  }
  if (clientId !== OAUTH_CLIENT_ID || clientSecret !== OAUTH_CLIENT_SECRET) {
    return res.status(401).json({ error: 'invalid_client' });
  }

  const issue = () => {
    const access = signToken({ type: 'access', sub: AGENT_USER_ID, exp: now() + 60 * 60 * 1000 });
    return { access_token: access, token_type: 'Bearer', expires_in: 3600 };
  };

  if (req.body.grant_type === 'authorization_code') {
    const entry = authCodes.get(req.body.code);
    authCodes.delete(req.body.code);
    if (!entry || entry.expires < now()) return res.status(400).json({ error: 'invalid_grant' });
    const refresh = signToken({ type: 'refresh', sub: AGENT_USER_ID, iat: now() });
    return res.json({ ...issue(), refresh_token: refresh });
  }

  if (req.body.grant_type === 'refresh_token') {
    if (!verifyToken(req.body.refresh_token, 'refresh')) {
      return res.status(400).json({ error: 'invalid_grant' });
    }
    return res.json(issue());
  }

  res.status(400).json({ error: 'unsupported_grant_type' });
});

// ── Fulfillment: Google sends SYNC, QUERY, EXECUTE and DISCONNECT here ──────
function checkBearer(req) {
  const token = (req.headers.authorization || '').replace('Bearer ', '');
  return !!verifyToken(token, 'access');
}

function deviceState() {
  return { online, on: relayOn, status: 'SUCCESS' };
}

app.post('/fulfillment', (req, res) => {
  if (!checkBearer(req)) return res.status(401).json({ error: 'unauthorized' });

  const requestId = req.body.requestId;
  const input = req.body.inputs[0];

  if (input.intent === 'action.devices.SYNC') {
    return res.json({
      requestId,
      payload: {
        agentUserId: AGENT_USER_ID,
        devices: [{
          id: DEVICE_ID,
          type: 'action.devices.types.SWITCH',
          traits: ['action.devices.traits.OnOff'],
          name: { name: 'Lumo Relay 1' },
          willReportState: false,
          deviceInfo: { manufacturer: 'Lumo', model: 'ESP32-C3 relay', hwVersion: '1.0', swVersion: '1.0' },
        }],
      },
    });
  }

  if (input.intent === 'action.devices.QUERY') {
    return res.json({ requestId, payload: { devices: { [DEVICE_ID]: deviceState() } } });
  }

  if (input.intent === 'action.devices.EXECUTE') {
    const results = [];
    for (const command of input.payload.commands) {
      for (const execution of command.execution) {
        if (execution.command !== 'action.devices.commands.OnOff') continue;
        const wantOn = !!execution.params.on;
        if (!online) {
          results.push({ ids: command.devices.map(d => d.id), status: 'OFFLINE' });
          continue;
        }
        mqttClient.publish(TOPIC_SET, wantOn ? 'ON' : 'OFF', { qos: 1 });
        relayOn = wantOn;
        results.push({ ids: command.devices.map(d => d.id), status: 'SUCCESS', states: { online: true, on: wantOn } });
      }
    }
    return res.json({ requestId, payload: { commands: results } });
  }

  if (input.intent === 'action.devices.DISCONNECT') {
    return res.json({});
  }

  res.status(400).json({ error: 'unsupported_intent' });
});

app.listen(PORT, () => console.log(`Bridge listening on ${PORT}`));
