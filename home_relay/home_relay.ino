/**
 * ============================================================================
 * Lumo Smart Home Hub — Dual Bluetooth BLE + Wi-Fi/MQTT Relay Controller
 * Hardware: ESP32 / ESP32-C3 / ESP32-S3 + Multi-Channel Relay Module (1-16 CH)
 *
 * Supported Models:
 *   LUMO R1 (1 CH), LUMO R2 (2 CH), LUMO R3 (3 CH), LUMO R4 (4 CH),
 *   LUMO R6 (6 CH), LUMO Rs8 (8 CH), LUMO R12 (12 CH), LUMO R16 (16 CH)
 * 
 * Features:
 *   1. Bluetooth Low Energy (BLE) with name "Lumo-ESP32"
 *      - Direct local control from Chrome browser (Web Bluetooth) or Phone App
 *      - Dynamic Channel Announcement ("CONFIG:CHANNELS:<count>")
 *      - In-app Non-Blocking Wi-Fi Provisioning (scans & connects nearby 2.4GHz)
 *      - UUID: 4fafc201-1fb5-459e-8fcc-c5c9c331914b
 *      - Characteristic: beb5483e-36e1-4688-b7f5-ea07361b26a8
 *      - Negotiated 517-byte MTU for fast, complete network packet transfer
 *   2. Wi-Fi + Cloud MQTT (EMQX Cloud over verified TLS)
 *      - Worldwide control from SIM Mobile Data (4G/5G) or any remote Wi-Fi
 *      - Dynamic MQTT topics: home/esp32/relay1/set ... home/esp32/relay{N}/set
 *      - Wi-Fi credentials stored permanently in Flash memory (NVS Preferences)
 *      - Non-blocking (Bluetooth works even if Wi-Fi is disconnected)
 *   3. On-board hardware countdown timers that finish on the chip
 * ============================================================================
 */

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <Preferences.h>
#include <BLE.h>
#include <vector>
#include <time.h>
#include "mqtt_secrets.h"

// ── Hardware Configuration (Change NUM_CHANNELS to match your board!) ──────
// Set to 1, 2, 3, 4, 6, 8, 12, or 16
#define NUM_CHANNELS        1

// Pin definitions (ESP32-C3 SuperMini safe non-strapping GPIOs):
// Relay 1 -> GPIO 3, Manual Wall Switch 1 -> GPIO 4 (INPUT_PULLUP)
const int RELAY_PINS[16]  = {3, 5, 6, 7, 10, 1, 0, 20, 21, 18, 19, 12, 13, 14, 15, 25};
const int SWITCH_PINS[16] = {4, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
const int LED_PIN         = 8;       // ESP32-C3 Super Mini on-board LED (or GPIO 2 on classic ESP32)
const bool ACTIVE_LOW     = true;    // 5V 2-CH optocoupler relay (JD-VCC split): LOW = ON, HIGH = OFF
const bool LED_ACTIVE_LOW = true;    // ESP32-C3 LED is active LOW
const unsigned long SWITCH_DEBOUNCE_MS = 50;

// Wi-Fi TX power test: WIFI_POWER_8_5dBm for the low-power A/B test.
// Use WIFI_POWER_19_5dBm (the default) to restore full power.
const wifi_power_t WIFI_TX_POWER = WIFI_POWER_8_5dBm;

// ── BLE UUIDs (Must match Mobile / Web App) ───────────────────────────────
#define BLE_DEVICE_NAME     "Lumo-ESP32"
#define SERVICE_UUID        "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define CHARACTERISTIC_UUID "beb5483e-36e1-4688-b7f5-ea07361b26a8"

// ── Default Cloud MQTT Broker ─────────────────────────────────────────────
const char* DEFAULT_MQTT_HOST = "YOUR_BROKER_ADDRESS";
const uint16_t DEFAULT_MQTT_PORT = 8883;

// ── MQTT Topics ───────────────────────────────────────────────────────────
const char* TOPIC_STATUS = "home/esp32/status";
const char* TOPIC_SCHED_SET = "home/esp32/relay1/schedule/set";
const char* TOPIC_SCHED_STATE = "home/esp32/relay1/schedule";
const char* TOPIC_EVENT = "home/esp32/relay1/event";

// ── Daily On-Chip Schedule (NTP + Internal RTC) ───────────────────────────
const long NTP_GMT_OFFSET_SEC = 19800; // IST (UTC +05:30)
bool schedEnabled = false;
int schedOnMin = -1;     // Minutes since midnight (0..1439), -1 = disabled
int schedOffMin = -1;    // Minutes since midnight (0..1439), -1 = disabled
int lastSchedMinute = -1;
bool ntpConfigured = false;
unsigned long lastSchedCheck = 0;

// ── Global State ──────────────────────────────────────────────────────────
bool relayOn[16] = {false};
bool timerOn[16] = {false};
unsigned long offAt[16] = {0};
int lastSwitchReading[16] = {HIGH};
int stableSwitchState[16] = {HIGH};
unsigned long lastSwitchChangeMs[16] = {0};
unsigned long lastTick = 0;
unsigned long lastWifiCheck = 0;
unsigned long wifiConnectStart = 0;
bool isConnectingWifi = false;
bool wifiWasConnected = false;

// Wi-Fi Scanning Flags
bool scanWifiRequested = false;
bool isScanningWifi = false;

// NVS Persistent Storage
Preferences prefs;
String savedSsid = "";
String savedPass = "";

// BLE Globals (ESP32 Arduino 4.x BLE API)
static const BLEUUID LUMO_SERVICE_UUID(SERVICE_UUID);
static const BLEUUID LUMO_CHAR_UUID(CHARACTERISTIC_UUID);
BLEServer bleServer;
BLECharacteristic bleCharacteristic;
volatile bool bleClientConnected = false;
bool oldBleClientConnected = false;
volatile bool bleSyncPending = false;
uint8_t bleSyncStage = 0;
unsigned long bleSyncAt = 0;
portMUX_TYPE bleQueueMux = portMUX_INITIALIZER_UNLOCKED;
std::vector<String> bleCmdQueue;

// ── Device log over BLE ───────────────────────────────────────────────────
// DevLog writes to USB Serial as before and also into a ring buffer that
// loop() streams out on the log characteristic (notify only).
#define LOG_RING_SIZE 4096
static char logRing[LOG_RING_SIZE];
static volatile size_t logHead = 0;
static volatile size_t logTail = 0;
portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;
unsigned long lastLogFlush = 0;

class DevLogClass : public Print {
public:
  size_t write(uint8_t c) override {
    Serial.write(c);
    portENTER_CRITICAL(&logMux);
    size_t next = (logHead + 1) % LOG_RING_SIZE;
    if (next != logTail) {      // drop bytes if the ring is full
      logRing[logHead] = (char)c;
      logHead = next;
    }
    portEXIT_CRITICAL(&logMux);
    return 1;
  }
};
DevLogClass DevLog;

// Streams up to 180 bytes of buffered log text every 100 ms.
void flushDevLog() {
  if (!bleClientConnected) return;
  if (millis() - lastLogFlush < 100) return;
  lastLogFlush = millis();

  char buf[180];
  size_t n = 0;
  portENTER_CRITICAL(&logMux);
  while (n < sizeof(buf) && logTail != logHead) {
    buf[n++] = logRing[logTail];
    logTail = (logTail + 1) % LOG_RING_SIZE;
  }
  portEXIT_CRITICAL(&logMux);

  if (n > 0) {
    // Sent on the existing command characteristic with a "LOG:" prefix.
    // The stored value is restored to the relay status afterwards so
    // reads by the app still return relay state.
    String msg = "LOG:";
    msg.reserve(n + 4);
    for (size_t i = 0; i < n; i++) msg += buf[i];
    bleCharacteristic.setValue(msg);
    bleCharacteristic.notify();
    bleCharacteristic.setValue(getStatusString());
  }
}

// Network Globals
WiFiClientSecure netClient;
PubSubClient mqtt(netClient);

void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    DevLog.printf("[WiFi] Got IP: %s\n", WiFi.localIP().toString().c_str());
  } else if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    DevLog.printf("[WiFi] Disconnected from AP; reason=%u\n",
                  info.wifi_sta_disconnected.reason);
  }
}

// ── Helper: Apply Relay Physical Output ───────────────────────────────────
void applyRelay(int i) {
  if (i < 0 || i >= NUM_CHANNELS) return;
  bool level = ACTIVE_LOW ? !relayOn[i] : relayOn[i];
  digitalWrite(RELAY_PINS[i], level ? HIGH : LOW);
}

// ── Helper: Format Relay Status String for BLE (e.g. R1:0,R2:1,R3:0...) ───
String getStatusString() {
  String res = "";
  for (int i = 0; i < NUM_CHANNELS; i++) {
    if (i > 0) res += ",";
    res += "R" + String(i + 1) + ":" + String(relayOn[i] ? "1" : "0");
  }
  return res;
}

// ── Helper: Format Wi-Fi Status String for BLE ────────────────────────────
String getWifiStatusString() {
  if (WiFi.status() == WL_CONNECTED) {
    return "WIFI_STATE:CONNECTED:" + WiFi.localIP().toString() + ":" + savedSsid;
  } else if (isConnectingWifi) {
    return "WIFI_STATE:CONNECTING:" + savedSsid;
  } else if (savedSsid.length() > 0) {
    return "WIFI_STATE:DISCONNECTED:" + savedSsid;
  } else {
    return "WIFI_STATE:DISCONNECTED";
  }
}

// ── Helper: Notify BLE Client ─────────────────────────────────────────────
void notifyBle(String msg) {
  if (bleCharacteristic && bleClientConnected) {
    bleCharacteristic.setValue(msg);
    bleCharacteristic.notify();
    DevLog.println("[BLE] Notified: " + msg);
  }
}

// ── Helper: Publish State over BLE and MQTT ───────────────────────────────
void publishState(int i) {
  if (i < 0 || i >= NUM_CHANNELS) return;

  // 1. MQTT publish (if connected)
  if (mqtt.connected()) {
    String stateTopic = "home/esp32/relay" + String(i + 1) + "/state";
    mqtt.publish(stateTopic.c_str(), relayOn[i] ? "ON" : "OFF", true);
  }

  // 2. BLE notify
  notifyBle(getStatusString());
}

// ── Helper: Publish Timer Countdown ───────────────────────────────────────
void publishTimer(int i) {
  if (i < 0 || i >= NUM_CHANNELS) return;
  long left = 0;
  if (timerOn[i]) {
    long ms = (long)(offAt[i] - millis());
    left = ms > 0 ? (ms + 999) / 1000 : 0;
  }
  char buf[12];
  snprintf(buf, sizeof(buf), "%ld", left);

  if (mqtt.connected()) {
    String timerTopic = "home/esp32/relay" + String(i + 1) + "/timer";
    mqtt.publish(timerTopic.c_str(), buf, true);
  }
}

void cancelTimer(int i) {
  if (i < 0 || i >= NUM_CHANNELS) return;
  if (!timerOn[i]) return;
  timerOn[i] = false;
  publishTimer(i);
}

// ── Start Connecting to Wi-Fi ─────────────────────────────────────────────
void startWifiConnection(String ssid, String pass) {
  savedSsid = ssid;
  savedPass = pass;
  isConnectingWifi = true;
  wifiWasConnected = false;
  wifiConnectStart = millis();

  WiFi.disconnect();
  delay(60);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.setTxPower(WIFI_TX_POWER);
  DevLog.printf("[WiFi] TX power set (test value)\n");
  WiFi.begin(savedSsid.c_str(), savedPass.c_str());
  DevLog.println("[WiFi] Connecting to: " + savedSsid);
  notifyBle("WIFI_STATE:CONNECTING:" + savedSsid);
}

// ── Wi-Fi Scan Handler (Called in loop()) ─────────────────────────────────
void handleWifiScan() {
  if (!scanWifiRequested) return;
  scanWifiRequested = false;
  isScanningWifi = true;

  DevLog.println("[WiFi] Starting 2.4 GHz scan...");

  // Ensure Station mode is active and radio is ready
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  delay(120);

  // Synchronous scan: scans all 2.4 GHz channels reliably without BLE coexistence aborts
  int16_t n = WiFi.scanNetworks(false, false);
  DevLog.printf("[WiFi] Scan finished! Found %d networks\n", n);

  if (n <= 0) {
    // Retry once after brief pause if RF was busy
    WiFi.scanDelete();
    delay(250);
    n = WiFi.scanNetworks(false, false);
    DevLog.printf("[WiFi] Scan retry finished! Found %d networks\n", n);
  }

  if (n <= 0) {
    DevLog.println("[WiFi] No networks found nearby.");
    notifyBle("WIFI_SCAN_EMPTY");
  } else {
    String reported[35];
    int reportedCount = 0;

    for (int i = 0; i < n && reportedCount < 25; i++) {
      String netSsid = WiFi.SSID(i);
      netSsid.trim();
      if (netSsid.length() == 0) continue;

      bool alreadyReported = false;
      for (int j = 0; j < reportedCount; j++) {
        if (reported[j] == netSsid) {
          alreadyReported = true;
          break;
        }
      }
      if (alreadyReported) continue;

      reported[reportedCount++] = netSsid;
      int rssi = WiFi.RSSI(i);
      bool locked = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);

      String netMsg = "WIFI_NET:" + netSsid + ":" + String(rssi) + ":" + (locked ? "1" : "0");
      delay(50);
      notifyBle(netMsg);
    }

    delay(50);
    notifyBle("WIFI_SCAN_END");
  }

  WiFi.scanDelete();
  isScanningWifi = false;

  // If we had a saved Wi-Fi and not connected, resume connection
  if (savedSsid.length() > 0 && WiFi.status() != WL_CONNECTED) {
    DevLog.println("[WiFi] Resuming connection to " + savedSsid);
    WiFi.begin(savedSsid.c_str(), savedPass.c_str());
    isConnectingWifi = true;
    wifiConnectStart = millis();
  }
}

// ── Central Command Handler (Called by BLE and MQTT) ──────────────────────
void processCommand(String rawCmd) {
  rawCmd.trim();
  String cmd = rawCmd;
  cmd.toUpperCase();

  // ── Wi-Fi Configuration Commands ──
  if (cmd == "SCAN_WIFI") {
    scanWifiRequested = true;
    DevLog.println("[WiFi] Scan requested by client");
    return;
  }
  else if (rawCmd.startsWith("SET_WIFI:") || rawCmd.startsWith("set_wifi:")) {
    int firstColon = rawCmd.indexOf(':');
    int secondColon = rawCmd.indexOf(':', firstColon + 1);
    String newSsid = "";
    String newPass = "";
    if (firstColon != -1 && secondColon != -1) {
      newSsid = rawCmd.substring(firstColon + 1, secondColon);
      newPass = rawCmd.substring(secondColon + 1);
    } else if (firstColon != -1) {
      newSsid = rawCmd.substring(firstColon + 1);
      newPass = "";
    }
    newSsid.trim();
    newPass.trim();
    
    if (newSsid.length() > 0) {
      prefs.putString("ssid", newSsid);
      prefs.putString("pass", newPass);
      savedSsid = newSsid;
      savedPass = newPass;
      DevLog.println("[WiFi] Saved new credentials in Flash: " + newSsid);
      
      startWifiConnection(newSsid, newPass);
    }
    return;
  }
  else if (cmd == "GET_WIFI") {
    notifyBle(getWifiStatusString());
    return;
  }
  else if (cmd == "CLEAR_WIFI") {
    prefs.remove("ssid");
    prefs.remove("pass");
    savedSsid = "";
    savedPass = "";
    isConnectingWifi = false;
    wifiWasConnected = false;
    WiFi.disconnect(true);
    DevLog.println("[WiFi] Credentials cleared from Flash");
    notifyBle("WIFI_STATE:CLEARED");
    return;
  }

  // ── Generic Multi-Channel Relay Commands (R<id>_ON, R<id>_OFF, R<id>_TOGGLE, R<id>:1, R<id>:0) ──
  if (cmd.startsWith("R")) {
    int underscore = cmd.indexOf('_');
    int colon = cmd.indexOf(':');
    int splitIdx = (underscore != -1) ? underscore : colon;
    if (splitIdx != -1) {
      int ch = cmd.substring(1, splitIdx).toInt();
      if (ch >= 1 && ch <= NUM_CHANNELS) {
        String action = cmd.substring(splitIdx + 1);
        int idx = ch - 1;
        if (action == "ON" || action == "1") {
          relayOn[idx] = true;
        } else if (action == "OFF" || action == "0") {
          relayOn[idx] = false;
        } else if (action == "TOGGLE") {
          relayOn[idx] = !relayOn[idx];
        }
        applyRelay(idx);
        cancelTimer(idx);
        publishState(idx);
        publishSwitchEvent(idx, "ble");
        return;
      }
    }
  }

  // Number:State format (e.g. "1:ON", "2:OFF")
  int numColon = cmd.indexOf(':');
  if (numColon != -1) {
    int ch = cmd.substring(0, numColon).toInt();
    if (ch >= 1 && ch <= NUM_CHANNELS) {
      String action = cmd.substring(numColon + 1);
      int idx = ch - 1;
      if (action == "ON" || action == "1") {
        relayOn[idx] = true;
      } else if (action == "OFF" || action == "0") {
        relayOn[idx] = false;
      }
      applyRelay(idx);
      cancelTimer(idx);
      publishState(idx);
      publishSwitchEvent(idx, "ble");
      return;
    }
  }

  // All On / All Off
  if (cmd == "ALL_ON") {
    for (int i = 0; i < NUM_CHANNELS; i++) {
      relayOn[i] = true;
      applyRelay(i);
      cancelTimer(i);
    }
    for (int i = 0; i < NUM_CHANNELS; i++) publishState(i);
    return;
  } else if (cmd == "ALL_OFF") {
    for (int i = 0; i < NUM_CHANNELS; i++) {
      relayOn[i] = false;
      applyRelay(i);
      cancelTimer(i);
    }
    for (int i = 0; i < NUM_CHANNELS; i++) publishState(i);
    return;
  }

  // Status & Hardware Identification Query
  if (cmd == "STATUS" || cmd == "GET" || cmd == "IDENTIFY" || cmd == "GET_CONFIG") {
    notifyBle("CONFIG:CHANNELS:" + String(NUM_CHANNELS));
    delay(40);
    notifyBle(getStatusString());
    return;
  }

  // Timer Command: "TIMER:<channel>:<minutes>"
  if (cmd.startsWith("TIMER:")) {
    int c1 = cmd.indexOf(':');
    int c2 = cmd.indexOf(':', c1 + 1);
    if (c1 != -1 && c2 != -1) {
      int ch = cmd.substring(c1 + 1, c2).toInt();
      long mins = cmd.substring(c2 + 1).toInt();
      if (ch >= 1 && ch <= NUM_CHANNELS) {
        int idx = ch - 1;
        if (mins > 0) {
          relayOn[idx] = true;
          applyRelay(idx);
          publishState(idx);
          timerOn[idx] = true;
          offAt[idx] = millis() + (unsigned long)mins * 60000UL;
          publishTimer(idx);
        } else {
          cancelTimer(idx);
        }
      }
    }
    return;
  }

  DevLog.println("[CMD] Unrecognized command: " + rawCmd);
}

// ── Initialize Bluetooth Low Energy ───────────────────────────────────────
void setupBLE() {
  DevLog.println("[BLE] Initializing Bluetooth LE: " BLE_DEVICE_NAME " ...");

  BTStatus st = BLE.begin(BLE_DEVICE_NAME);
  if (!st) {
    DevLog.printf("[BLE] Init failed: %s\n", st.toString());
    return;
  }
  BLE.setMTU(517);

  bleServer = BLE.createServer();
  bleServer.onConnect([](BLEServer& s, const BLEConnInfo& conn) {
    bleClientConnected = true;
    digitalWrite(LED_PIN, LED_ACTIVE_LOW ? LOW : HIGH);
    DevLog.println("[BLE] Client connected!");

    // Defer initial announcements to loop() so we never block the BLE stack task
    bleSyncStage = 0;
    bleSyncAt = millis() + 150;
    bleSyncPending = true;
  });

  bleServer.onDisconnect([](BLEServer& s, const BLEConnInfo& conn, uint8_t reason) {
    bleClientConnected = false;
    bleSyncPending = false;
    digitalWrite(LED_PIN, LED_ACTIVE_LOW ? HIGH : LOW);
    DevLog.printf("[BLE] Client disconnected (reason=0x%02X)\n", reason);
  });

  bleServer.advertiseOnDisconnect(true);

  BLEService service = bleServer.createService(LUMO_SERVICE_UUID);

  bleCharacteristic = service.createCharacteristic(
    LUMO_CHAR_UUID,
    BLEProperty::Read    |
    BLEProperty::Write   |
    BLEProperty::WriteNR |
    BLEProperty::Notify  |
    BLEProperty::Indicate,
    BLEPermission::ReadWriteOpen
  );

  bleCharacteristic.onWrite([](BLECharacteristic& chr, const BLEConnInfo& conn) {
    String value = chr.getStringValue();
    if (value.length() > 0) {
      portENTER_CRITICAL(&bleQueueMux);
      bleCmdQueue.push_back(value);
      portEXIT_CRITICAL(&bleQueueMux);
    }
  });

  bleCharacteristic.setValue(getStatusString());

  bleServer.start();

  BLEAdvertising advertising = BLE.getAdvertising();
  advertising.addServiceUUID(LUMO_SERVICE_UUID);
  advertising.setScanResponse(true);
  advertising.setMinPreferred(0x06);
  advertising.setMaxPreferred(0x0C);
  BLE.startAdvertising();

  DevLog.println("[BLE] Advertising ready! Search for: " BLE_DEVICE_NAME);
}

// ── Daily Schedule Helpers (On-Chip NTP + RTC) ────────────────────────────
String formatHHMM(int mins) {
  if (mins < 0 || mins >= 1440) return "";
  char buf[6];
  snprintf(buf, sizeof(buf), "%02d:%02d", mins / 60, mins % 60);
  return String(buf);
}

bool getSyncedTime(struct tm& timeinfo) {
  if (!getLocalTime(&timeinfo, 0)) return false;
  return (timeinfo.tm_year + 1900) >= 2024;
}

void publishSchedule() {
  if (!mqtt.connected()) return;
  struct tm ti;
  bool synced = getSyncedTime(ti);
  String json = "{\"en\":" + String(schedEnabled ? "true" : "false") +
                ",\"on\":\"" + formatHHMM(schedOnMin) + "\"" +
                ",\"off\":\"" + formatHHMM(schedOffMin) + "\"" +
                ",\"ntp\":" + String(synced ? "true" : "false") + "}";
  mqtt.publish(TOPIC_SCHED_STATE, json.c_str(), true);
}

void publishSwitchEvent(int idx, const char* source) {
  struct tm ti;
  char tbuf[10] = "";
  if (getSyncedTime(ti)) {
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
  }
  DevLog.printf("[EVENT] Relay%d -> %s (src=%s%s%s)\n",
                idx + 1, relayOn[idx] ? "ON" : "OFF", source,
                tbuf[0] ? " at " : "", tbuf);
  if (idx == 0 && mqtt.connected()) {
    String json = "{\"on\":" + String(relayOn[0] ? "true" : "false") +
                  ",\"src\":\"" + String(source) + "\"" +
                  ",\"time\":\"" + String(tbuf) + "\"}";
    mqtt.publish(TOPIC_EVENT, json.c_str(), false);
  }
}

void handleDailySchedule() {
  if (!schedEnabled) return;
  if (millis() - lastSchedCheck < 5000) return;
  lastSchedCheck = millis();

  struct tm ti;
  if (!getSyncedTime(ti)) return;

  int nowMin = ti.tm_hour * 60 + ti.tm_min;
  if (nowMin == lastSchedMinute) return;
  lastSchedMinute = nowMin;

  if (schedOnMin >= 0 && nowMin == schedOnMin && !relayOn[0]) {
    DevLog.println("[SCHED] Daily ON triggered");
    relayOn[0] = true;
    applyRelay(0);
    publishState(0);
    publishSwitchEvent(0, "schedule");
    cancelTimer(0);
  }
  if (schedOffMin >= 0 && nowMin == schedOffMin && relayOn[0]) {
    DevLog.println("[SCHED] Daily OFF triggered");
    relayOn[0] = false;
    applyRelay(0);
    publishState(0);
    publishSwitchEvent(0, "schedule");
    cancelTimer(0);
  }
}

// ── MQTT Message Callback ─────────────────────────────────────────────────
void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  String t = topic;
  String body = "";
  for (unsigned int k = 0; k < len; k++) body += (char)payload[k];

  if (t == String(TOPIC_SCHED_SET)) {
    // Expected format: "1,18:30,06:00" (enabled, onTime, offTime)
    int c1 = body.indexOf(',');
    int c2 = body.indexOf(',', c1 + 1);
    if (c1 > 0 && c2 > c1) {
      schedEnabled = (body.substring(0, c1).toInt() == 1);
      auto parseHHMM = [](const String& s) -> int {
        int colon = s.indexOf(':');
        if (colon <= 0) return -1;
        int hh = s.substring(0, colon).toInt();
        int mm = s.substring(colon + 1).toInt();
        if (hh < 0 || hh > 23 || mm < 0 || mm > 59) return -1;
        return hh * 60 + mm;
      };
      schedOnMin = parseHHMM(body.substring(c1 + 1, c2));
      schedOffMin = parseHHMM(body.substring(c2 + 1));
      prefs.putBool("sched_en", schedEnabled);
      prefs.putInt("sched_on", schedOnMin);
      prefs.putInt("sched_off", schedOffMin);
      lastSchedMinute = -1;
      DevLog.printf("[SCHED] Updated: en=%d on=%d off=%d\n", schedEnabled, schedOnMin, schedOffMin);
      publishSchedule();
    }
    return;
  }

  for (int i = 0; i < NUM_CHANNELS; i++) {
    String setTopic = "home/esp32/relay" + String(i + 1) + "/set";
    String timerTopic = "home/esp32/relay" + String(i + 1) + "/timer/set";

    if (t == setTopic) {
      relayOn[i] = (body == "ON");
      applyRelay(i);
      publishState(i);
      publishSwitchEvent(i, "online");
      if (!relayOn[i]) cancelTimer(i);
    } else if (t == timerTopic) {
      long minutes = body.toInt();
      if (minutes > 0) {
        relayOn[i] = true;
        applyRelay(i);
        publishState(i);
        publishSwitchEvent(i, "online");
        timerOn[i] = true;
        offAt[i] = millis() + (unsigned long)minutes * 60000UL;
        publishTimer(i);
      } else {
        cancelTimer(i);
      }
    }
  }
}

// ── Non-Blocking Wi-Fi & MQTT Loop ────────────────────────────────────────
void checkWifiAndMqtt() {
  if (isScanningWifi || scanWifiRequested) return;
  if (savedSsid.length() == 0) return;
  if (MQTT_USERNAME[0] == '\0' || MQTT_PASSWORD[0] == '\0') return;

  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiWasConnected) {
      wifiWasConnected = true;
      isConnectingWifi = false;
      DevLog.println("[WiFi] Connected! IP: " + WiFi.localIP().toString());
      notifyBle(getWifiStatusString());
      if (!ntpConfigured) {
        configTime(NTP_GMT_OFFSET_SEC, 0, "pool.ntp.org", "time.nist.gov");
        ntpConfigured = true;
      }
    }
  } else {
    wifiWasConnected = false;
    if (isConnectingWifi && millis() - wifiConnectStart > 18000) {
      isConnectingWifi = false;
      DevLog.printf("[WiFi] Connection timed out; status=%d\n", WiFi.status());
      notifyBle("WIFI_STATE:FAILED");
    }

    if (!isConnectingWifi && millis() - lastWifiCheck > 25000) {
      lastWifiCheck = millis();
      DevLog.println("[WiFi] Re-attempting Wi-Fi connection to: " + savedSsid);
      isConnectingWifi = true;
      wifiConnectStart = millis();
      if (!WiFi.reconnect()) {
        DevLog.println("[WiFi] Reconnect request failed");
      }
      notifyBle("WIFI_STATE:CONNECTING:" + savedSsid);
    }
    return;
  }

  if (!mqtt.connected()) {
    static unsigned long lastMqttAttempt = 0;
    if (millis() - lastMqttAttempt > 6000) {
      lastMqttAttempt = millis();
      DevLog.println("[MQTT] Connecting to cloud broker: " + String(DEFAULT_MQTT_HOST));
      String id = "lumo-esp32-" + String((uint32_t)ESP.getEfuseMac(), HEX);

      if (mqtt.connect(id.c_str(), MQTT_USERNAME, MQTT_PASSWORD,
                       TOPIC_STATUS, 1, true, "offline")) {
        DevLog.println("[MQTT] Connected to Cloud Broker successfully!");
        mqtt.publish(TOPIC_STATUS, "online", true);
        mqtt.subscribe(TOPIC_SCHED_SET, 1);
        publishSchedule();
        for (int i = 0; i < NUM_CHANNELS; i++) {
          String setTopic = "home/esp32/relay" + String(i + 1) + "/set";
          String timerTopic = "home/esp32/relay" + String(i + 1) + "/timer/set";
          mqtt.subscribe(setTopic.c_str(), 1);
          mqtt.subscribe(timerTopic.c_str(), 1);
          publishState(i);
          publishTimer(i);
        }
      } else {
        DevLog.println("[MQTT] Connect failed, rc=" + String(mqtt.state()));
      }
    }
  } else {
    mqtt.loop();
  }
}

// ── Manual Wall Switch Handler (Edge-triggered toggle with debounce) ──────
void handleManualSwitches() {
  unsigned long now = millis();
  for (int i = 0; i < NUM_CHANNELS; i++) {
    if (SWITCH_PINS[i] < 0) continue;
    int reading = digitalRead(SWITCH_PINS[i]);
    if (reading != lastSwitchReading[i]) {
      lastSwitchReading[i] = reading;
      lastSwitchChangeMs[i] = now;
    }
    if ((now - lastSwitchChangeMs[i]) >= SWITCH_DEBOUNCE_MS && reading != stableSwitchState[i]) {
      stableSwitchState[i] = reading;
      relayOn[i] = !relayOn[i];
      applyRelay(i);
      cancelTimer(i);
      publishState(i);
      publishSwitchEvent(i, "wall_switch");
      DevLog.printf("[SWITCH] Relay %d toggled via wall switch -> %s\n",
                    i + 1, relayOn[i] ? "ON" : "OFF");
    }
  }
}

// ── Setup ─────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(100);
  WiFi.onEvent(onWiFiEvent);

  DevLog.println("\n========================================");
  DevLog.println("  LUMO SMART HUB — ESP32 CONTROLLER     ");
  DevLog.printf ("  Configured Channels: %d Relays\n", NUM_CHANNELS);
  DevLog.println("========================================");

  // Initialize Relay Output Pins & Manual Wall Switch Input Pins
  for (int i = 0; i < NUM_CHANNELS; i++) {
    applyRelay(i);
    pinMode(RELAY_PINS[i], OUTPUT);
    applyRelay(i);
    if (SWITCH_PINS[i] >= 0) {
      pinMode(SWITCH_PINS[i], INPUT_PULLUP);
      lastSwitchReading[i] = digitalRead(SWITCH_PINS[i]);
      stableSwitchState[i] = lastSwitchReading[i];
      lastSwitchChangeMs[i] = millis();
    }
  }

  // Initialize LED Pin
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LED_ACTIVE_LOW ? HIGH : LOW);

  // Initialize NVS storage
  prefs.begin("lumo_cfg", false);
  savedSsid = prefs.getString("ssid", "");
  savedPass = prefs.getString("pass", "");
  schedEnabled = prefs.getBool("sched_en", false);
  schedOnMin = prefs.getInt("sched_on", -1);
  schedOffMin = prefs.getInt("sched_off", -1);

  // Initialize Wi-Fi in Station mode so radio is booted
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setTxPower(WIFI_TX_POWER);
  WiFi.disconnect();

  // Initialize Bluetooth Low Energy
  setupBLE();

  // Setup MQTT Client
  netClient.setCACert(MQTT_ROOT_CA);
  mqtt.setServer(DEFAULT_MQTT_HOST, DEFAULT_MQTT_PORT);
  mqtt.setCallback(onMqttMessage);
  if (MQTT_PASSWORD[0] == '\0') {
    DevLog.println("[MQTT] Add the EMQX password to mqtt_secrets.h before connecting.");
  }

  if (savedSsid.length() > 0) {
    DevLog.println("[WiFi] Found saved network in Flash: " + savedSsid);
    startWifiConnection(savedSsid, savedPass);
  } else {
    DevLog.println("[WiFi] No saved Wi-Fi found. Ready for in-app configuration over BLE.");
  }

  DevLog.println("[LUMO] Setup complete! Device is ready.");
}

// ── Main Loop ─────────────────────────────────────────────────────────────
void loop() {
  // 1. BLE Advertising restart on disconnect & deferred initial sync
  if (!bleClientConnected && oldBleClientConnected) {
    delay(100);
    BLE.startAdvertising();
    DevLog.println("[BLE] Restarted advertising");
    oldBleClientConnected = bleClientConnected;
  }
  if (bleClientConnected && !oldBleClientConnected) {
    oldBleClientConnected = bleClientConnected;
  }

  if (bleSyncPending && bleClientConnected && (long)(millis() - bleSyncAt) >= 0) {
    if (bleSyncStage == 0) {
      notifyBle("CONFIG:CHANNELS:" + String(NUM_CHANNELS));
      bleSyncStage = 1;
      bleSyncAt = millis() + 100;
    } else if (bleSyncStage == 1) {
      notifyBle(getStatusString());
      bleSyncStage = 2;
      bleSyncAt = millis() + 100;
    } else {
      notifyBle(getWifiStatusString());
      bleSyncPending = false;
    }
  }

  // Process queued BLE commands safely on the main loop task
  if (!bleCmdQueue.empty()) {
    std::vector<String> cmds;
    portENTER_CRITICAL(&bleQueueMux);
    cmds.swap(bleCmdQueue);
    portEXIT_CRITICAL(&bleQueueMux);
    for (const String& c : cmds) {
      processCommand(c);
    }
  }

  // 2. Manual wall switch input check
  handleManualSwitches();

  // 3. Hardware Timer Countdown on chip
  for (int i = 0; i < NUM_CHANNELS; i++) {
    if (timerOn[i] && (long)(millis() - offAt[i]) >= 0) {
      DevLog.println("[TIMER] Relay " + String(i + 1) + " finished. Turning OFF.");
      relayOn[i] = false;
      applyRelay(i);
      publishState(i);
      timerOn[i] = false;
      publishTimer(i);
    }
  }

  // 3. Periodic countdown sync every 10 seconds
  if (millis() - lastTick >= 10000) {
    lastTick = millis();
    for (int i = 0; i < NUM_CHANNELS; i++) {
      if (timerOn[i]) publishTimer(i);
    }
  }

  // 4. Non-blocking Wi-Fi scan handler
  handleWifiScan();

  // 4b. Periodic diagnostic status line (every 3 s)
  static unsigned long lastStatusLog = 0;
  if (millis() - lastStatusLog >= 3000) {
    lastStatusLog = millis();
    wl_status_t ws = WiFi.status();
    DevLog.printf("[STATUS] t=%lus wifi=%d rssi=%d ip=%s mqtt=%d heap=%u\n",
                  millis() / 1000, (int)ws,
                  ws == WL_CONNECTED ? WiFi.RSSI() : 0,
                  ws == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "-",
                  mqtt.connected() ? 1 : 0,
                  ESP.getFreeHeap());
  }

  // 4c. Stream buffered device logs to the BLE log characteristic
  flushDevLog();

  // 5. Non-blocking Wi-Fi & Cloud MQTT handling
  checkWifiAndMqtt();

  // 6. On-chip daily schedule check (works offline once NTP has synced)
  handleDailySchedule();

  delay(1);
}
