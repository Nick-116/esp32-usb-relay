#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <FastLED.h>
#include <PubSubClient.h>

// ── Pins ──────────────────────────────────────────────────────────────────────
#define LED_PIN     5
#define NUM_LEDS    1
#define BTN_PIN     2    // active LOW, internal pull-up
#define EN_PIN      3    // USB switch ENB: LOW = on (active LOW)
#define OCB_PIN     10   // USB switch OCB: read-only fault indicator
#define CURRENT_PIN 0    // ADC1_CH0 → INA180A1 Vout

// ── Constants ─────────────────────────────────────────────────────────────────
static const float     INA180_GAIN        = 20.0f;
static const IPAddress AP_IP(192, 168, 4, 1);
static const IPAddress AP_GW(192, 168, 4, 1);
static const IPAddress AP_SN(255, 255, 255, 0);
static const uint8_t   DNS_PORT           = 53;
static const uint32_t  CONNECT_TIMEOUT_MS = 15000;
static const uint32_t  CHECK_INTERVAL_MS  = 30000;
static const uint32_t  MQTT_RETRY_MS      = 5000;
static const uint32_t  MQTT_CURRENT_MS    = 5000;

// ── LED mode ──────────────────────────────────────────────────────────────────
enum class LedMode : uint8_t {
  USB_ON,
  USB_OFF,
  USB_ON_NO_WIFI,
  USB_OFF_NO_WIFI,
  WIFI_FLASH_BLUE,
};

// ── Shared state ──────────────────────────────────────────────────────────────
static volatile LedMode g_ledMode   = LedMode::USB_OFF_NO_WIFI;
static volatile bool    g_usbOn     = false;
static volatile bool    g_wifiReady = false;
static float            g_inaVoltMv = 0.0f;
static float            g_currentMa = 0.0f;
static float            g_shuntOhms = 0.01f;

static String g_deviceID;
static String g_apSSID;
static String g_hostname;

// MQTT config
static String   g_mqttBroker;
static uint16_t g_mqttPort = 1883;
static String   g_mqttUser;
static String   g_mqttPass;

// MQTT topics (built from device ID after MAC read)
static String g_mqttAvailTopic;
static String g_mqttStateTopic;
static String g_mqttCmdTopic;
static String g_mqttCurrentTopic;

static CRGB         leds[NUM_LEDS];
static WebServer    server(80);
static DNSServer    dnsServer;
static Preferences  prefs;
static WiFiClient   wifiClient;
static PubSubClient mqttClient(wifiClient);

static String g_ssid;
static String g_pass;
static bool   g_apMode         = true;
static bool   g_pendingConnect = false;
static String g_pendingSSID;
static String g_pendingPass;

// ── LED helpers ───────────────────────────────────────────────────────────────
static void updateLedMode() {
  if (g_ledMode == LedMode::WIFI_FLASH_BLUE) return;
  if (g_wifiReady)
    g_ledMode = g_usbOn ? LedMode::USB_ON : LedMode::USB_OFF;
  else
    g_ledMode = g_usbOn ? LedMode::USB_ON_NO_WIFI : LedMode::USB_OFF_NO_WIFI;
}

// ── LED task (core 0) ─────────────────────────────────────────────────────────
static void ledTask(void*) {
  LedMode  prevMode  = LedMode::USB_OFF_NO_WIFI;
  uint32_t modeStart = 0;

  for (;;) {
    LedMode mode = g_ledMode;
    if (mode != prevMode) { modeStart = millis(); prevMode = mode; }

    switch (mode) {
      case LedMode::USB_ON:
        leds[0] = CRGB(0, 200, 0);
        FastLED.show();
        vTaskDelay(pdMS_TO_TICKS(50));
        break;

      case LedMode::USB_OFF:
        leds[0] = CRGB(0, 0, 0);
        FastLED.show();
        vTaskDelay(pdMS_TO_TICKS(100));
        break;

      case LedMode::USB_ON_NO_WIFI:
      case LedMode::USB_OFF_NO_WIFI: {
        bool usbOn = (mode == LedMode::USB_ON_NO_WIFI);
        uint32_t t = millis() % 5000u;
        leds[0] = (t < 150u) ? CRGB(220, 0, 0)
                              : (usbOn ? CRGB(0, 200, 0) : CRGB(0, 0, 0));
        FastLED.show();
        vTaskDelay(pdMS_TO_TICKS(16));
        break;
      }

      case LedMode::WIFI_FLASH_BLUE: {
        uint32_t e = millis() - modeStart;
        uint8_t  c = (uint8_t)(e / 150u);
        if (c >= 6) {
          g_ledMode = g_usbOn ? LedMode::USB_ON : LedMode::USB_OFF;
        } else {
          leds[0] = (c % 2u == 0u) ? CRGB(0, 0, 220) : CRGB(0, 0, 0);
          FastLED.show();
        }
        vTaskDelay(pdMS_TO_TICKS(16));
        break;
      }
    }
  }
}

// ── MQTT helpers ──────────────────────────────────────────────────────────────
static void mqttPublishState() {
  if (!mqttClient.connected()) return;
  mqttClient.publish(g_mqttStateTopic.c_str(), g_usbOn ? "ON" : "OFF", true);
}

static String buildDeviceJson() {
  return "{\"identifiers\":[\"esp32_usb_relay_" + g_deviceID + "\"],"
         "\"name\":\"ESP32 USB Relay " + g_deviceID + "\","
         "\"model\":\"ESP32-C3 USB Switch\","
         "\"manufacturer\":\"Custom\"}";
}

static void mqttPublishDiscovery() {
  String dev = buildDeviceJson();
  String id  = "esp32_usb_relay_" + g_deviceID;

  // Switch entity
  {
    String payload =
      "{\"name\":\"USB Switch\","
      "\"unique_id\":\"" + id + "_switch\","
      "\"state_topic\":\"" + g_mqttStateTopic + "\","
      "\"command_topic\":\"" + g_mqttCmdTopic + "\","
      "\"availability_topic\":\"" + g_mqttAvailTopic + "\","
      "\"payload_on\":\"ON\",\"payload_off\":\"OFF\","
      "\"device\":" + dev + "}";
    String topic = "homeassistant/switch/" + id + "/config";
    mqttClient.publish(topic.c_str(), payload.c_str(), true);
  }

  // Current sensor entity
  {
    String payload =
      "{\"name\":\"USB Current\","
      "\"unique_id\":\"" + id + "_current\","
      "\"state_topic\":\"" + g_mqttCurrentTopic + "\","
      "\"availability_topic\":\"" + g_mqttAvailTopic + "\","
      "\"unit_of_measurement\":\"mA\","
      "\"device_class\":\"current\","
      "\"state_class\":\"measurement\","
      "\"device\":" + dev + "}";
    String topic = "homeassistant/sensor/" + id + "_current/config";
    mqttClient.publish(topic.c_str(), payload.c_str(), true);
  }
}

// forward declaration needed by mqttCallback
static void setUSB(bool on);

static void mqttCallback(char* topic, byte* payload, unsigned int len) {
  String msg;
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
  if (String(topic) == g_mqttCmdTopic)
    setUSB(msg == "ON");
}

static void mqttConnect() {
  if (g_mqttBroker.isEmpty()) return;
  String clientId = g_hostname;
  bool ok = g_mqttUser.isEmpty()
    ? mqttClient.connect(clientId.c_str(),
        g_mqttAvailTopic.c_str(), 0, true, "offline")
    : mqttClient.connect(clientId.c_str(),
        g_mqttUser.c_str(), g_mqttPass.c_str(),
        g_mqttAvailTopic.c_str(), 0, true, "offline");
  if (ok) {
    mqttClient.publish(g_mqttAvailTopic.c_str(), "online", true);
    mqttClient.subscribe(g_mqttCmdTopic.c_str());
    mqttPublishDiscovery();
    mqttPublishState();
  }
}

static void pollMqtt() {
  if (g_apMode || !g_wifiReady || g_mqttBroker.isEmpty()) return;
  if (mqttClient.connected()) {
    mqttClient.loop();
    return;
  }
  static uint32_t lastAttempt = 0;
  if (millis() - lastAttempt >= MQTT_RETRY_MS) {
    lastAttempt = millis();
    mqttConnect();
  }
}

// ── USB control ───────────────────────────────────────────────────────────────
static void setUSB(bool on) {
  g_usbOn = on;
  digitalWrite(EN_PIN, on ? HIGH : LOW);
  updateLedMode();
  mqttPublishState();
  prefs.begin("usb", false);
  prefs.putBool("on", on);
  prefs.end();
}

static void pollButton() {
  static uint32_t lastDebounce = 0;
  static bool     lastState    = HIGH;
  bool state = digitalRead(BTN_PIN);
  if (state == LOW && lastState == HIGH && millis() - lastDebounce > 50) {
    lastDebounce = millis();
    setUSB(!g_usbOn);
  }
  lastState = state;
}

static void pollCurrent() {
  static uint32_t lastRead    = 0;
  static uint32_t lastPublish = 0;
  uint32_t now = millis();
  if (now - lastRead < 100) return;
  lastRead    = now;
  g_inaVoltMv = (float)analogReadMilliVolts(CURRENT_PIN);
  g_currentMa = g_inaVoltMv / (INA180_GAIN * g_shuntOhms);

  if (mqttClient.connected() && now - lastPublish >= MQTT_CURRENT_MS) {
    lastPublish = now;
    char buf[12];
    snprintf(buf, sizeof(buf), "%.1f", g_currentMa);
    mqttClient.publish(g_mqttCurrentTopic.c_str(), buf, false);
  }
}

// ── WiFi helpers ──────────────────────────────────────────────────────────────
static bool tryConnect(const String& ssid, const String& pass) {
  WiFi.disconnect(true);
  delay(100);
  WiFi.setHostname(g_hostname.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), pass.isEmpty() ? nullptr : pass.c_str());
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t > CONNECT_TIMEOUT_MS) { WiFi.disconnect(true); return false; }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
  return true;
}

static void enterAPMode() {
  mqttClient.disconnect();
  server.stop();
  dnsServer.stop();
  WiFi.disconnect(true, true);
  delay(200);
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(AP_IP, AP_GW, AP_SN);
  WiFi.softAP(g_apSSID.c_str());
  g_apMode    = true;
  g_wifiReady = false;
  updateLedMode();
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(DNS_PORT, "*", AP_IP);
  server.begin();
}

static void enterSTAMode() {
  server.stop();
  dnsServer.stop();
  g_apMode    = false;
  g_wifiReady = true;
  g_ledMode   = LedMode::WIFI_FLASH_BLUE;
  server.begin();
  mqttConnect();
}

// ── HTML ──────────────────────────────────────────────────────────────────────
static const char CTRL_HTML[] PROGMEM = R"html(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>USB Switch</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:system-ui,sans-serif;background:#111827;color:#f3f4f6;
     min-height:100vh;display:flex;align-items:center;justify-content:center;padding:16px}
.card{background:#1f2937;border-radius:16px;padding:32px;width:100%;max-width:380px;
      box-shadow:0 4px 32px rgba(0,0,0,.5)}
h1{font-size:.85rem;color:#6b7280;margin-bottom:24px;text-align:center;
   letter-spacing:.12em;text-transform:uppercase}
#btn{display:block;width:100%;padding:32px 16px;border:2px solid transparent;
     border-radius:12px;font-size:1.75rem;font-weight:700;cursor:pointer;
     transition:all .15s;margin-bottom:24px}
#btn.on {background:#022c22;color:#6ee7b7;border-color:#065f46}
#btn.off{background:#111827;color:#4b5563;border-color:#374151}
#btn:active{transform:scale(.97)}
.metric{text-align:center;margin-bottom:24px}
.mv{font-size:2.8rem;font-weight:700;font-variant-numeric:tabular-nums;
    color:#f3f4f6;line-height:1.1;min-height:3rem}
.ml{font-size:.8rem;color:#6b7280;margin-top:6px}
.info{background:#111827;border-radius:8px;padding:12px 14px;
      font-size:.8rem;color:#6b7280;line-height:2}
code{font-family:monospace;font-weight:700;color:#d1d5db}
.cfg{display:block;text-align:center;margin-top:16px;color:#374151;
     font-size:.8rem;text-decoration:none;padding:6px}
.cfg:hover{color:#9ca3af}
</style></head><body>
<div class="card">
  <h1>USB Smart Switch</h1>
  <button id="btn" class="off" onclick="toggle()">&#x25CB; OFF</button>
  <div class="metric">
    <div class="mv" id="cur">&mdash;</div>
    <div class="ml">mA draw</div>
  </div>
  <div class="info" id="info">Connecting&hellip;</div>
  <a class="cfg" href="/settings">&#x2699; WiFi &amp; MQTT Settings</a>
</div>
<script>
let on=false;
async function toggle(){
  try{
    const d=await(await fetch('/api/usb',{method:'POST',
      headers:{'Content-Type':'application/x-www-form-urlencoded'},
      body:'state='+(on?'0':'1')})).json();
    apply(d);
  }catch(e){}
}
async function poll(){
  try{apply(await(await fetch('/api/status')).json());}catch(e){}
}
function apply(d){
  on=d.usb_on;
  const b=document.getElementById('btn');
  b.className=on?'on':'off';
  b.textContent=on?'⚡ ON':'○ OFF';
  document.getElementById('cur').textContent=on?d.current_ma.toFixed(1):'—';
  document.getElementById('info').innerHTML=
    'WiFi: <code>'+d.ssid+'</code><br>'+
    'IP&nbsp;&nbsp;&nbsp;&nbsp;: <code>'+d.ip+'</code><br>'+
    'Signal: <code>'+d.rssi+' dBm</code>';
}
setInterval(poll,500);poll();
</script></body></html>)html";

static const char SETTINGS_HTML[] PROGMEM = R"html(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Settings</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{font-family:system-ui,sans-serif;background:#111827;color:#f3f4f6;
     min-height:100vh;display:flex;align-items:center;justify-content:center;padding:16px}
.card{background:#1f2937;border-radius:12px;padding:32px;width:100%;max-width:420px;
      box-shadow:0 4px 32px rgba(0,0,0,.5)}
h1{font-size:1.1rem;margin-bottom:4px;color:#e5e7eb}
h2{font-size:.9rem;color:#9ca3af;margin-bottom:2px;margin-top:4px}
.sub{color:#6b7280;font-size:.85rem;margin-bottom:24px}
.alert{padding:10px 14px;border-radius:8px;margin-bottom:16px;font-size:.875rem;line-height:1.5}
.ok {background:#064e3b;color:#6ee7b7}
.err{background:#7f1d1d;color:#fca5a5}
.inf{background:#1e3a5f;color:#93c5fd}
label{display:block;font-size:.8rem;font-weight:600;color:#9ca3af;margin:12px 0 4px}
label small{font-weight:400;color:#4b5563}
input{width:100%;padding:9px 12px;border:1.5px solid #374151;border-radius:8px;
      background:#111827;color:#f3f4f6;font-size:.95rem;outline:none;transition:border .15s}
input:focus{border-color:#6366f1}
.divider{display:flex;align-items:center;gap:10px;margin:24px 0 12px;
         color:#4b5563;font-size:.75rem;letter-spacing:.06em;text-transform:uppercase}
.divider::before,.divider::after{content:'';flex:1;border-top:1px solid #374151}
.btn{display:block;width:100%;margin-top:16px;padding:11px;border:none;
     border-radius:8px;font-size:.95rem;font-weight:600;cursor:pointer;
     text-align:center;text-decoration:none}
.pri{background:#6366f1;color:#fff}.pri:hover{background:#4f46e5}
.dan{background:#374151;color:#f87171;margin-top:8px}.dan:hover{background:#4b5563}
.back{display:block;text-align:center;margin-top:16px;color:#4b5563;
      font-size:.85rem;text-decoration:none}.back:hover{color:#9ca3af}
</style></head><body>
<div class="card">
  <h1>&#x2699; Settings</h1>
  <p class="sub">%%HOSTNAME%%</p>
  %%ALERT%%
  <form method="POST" action="/save">
    <h2>&#x1F4F6; WiFi</h2>
    <label>Network (SSID)</label>
    <input name="ssid" type="text" value="%%SSID%%" placeholder="WiFi network name"
           required autocomplete="off" spellcheck="false">
    <label>Password</label>
    <input name="pass" type="password" placeholder="Leave blank for open network" autocomplete="off">

    <div class="divider">MQTT &mdash; Home Assistant</div>
    <h2>&#x1F4E1; MQTT</h2>
    <label>Broker address</label>
    <input name="mqtt_broker" type="text" value="%%MQTT_BROKER%%"
           placeholder="192.168.1.x or hostname" autocomplete="off" spellcheck="false">
    <label>Port</label>
    <input name="mqtt_port" type="number" value="%%MQTT_PORT%%" placeholder="1883" min="1" max="65535">
    <label>Username <small>(optional)</small></label>
    <input name="mqtt_user" type="text" value="%%MQTT_USER%%" autocomplete="off">
    <label>Password <small>%%MQTT_PASS_HINT%%</small></label>
    <input name="mqtt_pass" type="password" placeholder="%%MQTT_PASS_HINT%%" autocomplete="off">

    <button class="btn pri" type="submit">Save &amp; Connect</button>
  </form>
  %%RESET%%
  %%BACK%%
</div></body></html>)html";

// ── Page builder ──────────────────────────────────────────────────────────────
static String buildSettings(const String& msg = "", const char* cls = "inf") {
  String page = SETTINGS_HTML;
  page.replace("%%HOSTNAME%%",       g_hostname);
  page.replace("%%ALERT%%",          msg.isEmpty() ? "" :
    "<div class='alert " + String(cls) + "'>" + msg + "</div>");
  page.replace("%%SSID%%",           g_ssid);
  page.replace("%%MQTT_BROKER%%",    g_mqttBroker);
  page.replace("%%MQTT_PORT%%",      String(g_mqttPort));
  page.replace("%%MQTT_USER%%",      g_mqttUser);
  page.replace("%%MQTT_PASS_HINT%%", g_mqttPass.isEmpty() ? "optional" : "saved — leave blank to keep");
  page.replace("%%RESET%%",          (!g_apMode && WiFi.status() == WL_CONNECTED)
    ? "<a class='btn dan' href='/reset'>&#x1F504; Clear WiFi Credentials</a>" : "");
  page.replace("%%BACK%%",           (!g_apMode && WiFi.status() == WL_CONNECTED)
    ? "<a class='back' href='/'>&#x2190; Back to Control</a>" : "");
  return page;
}

// ── HTTP handlers ─────────────────────────────────────────────────────────────
static void handleRoot() {
  if (!g_apMode && WiFi.status() == WL_CONNECTED)
    server.send_P(200, "text/html", CTRL_HTML);
  else
    server.send(200, "text/html", buildSettings("Enter your WiFi credentials below."));
}

static void handleSettings() {
  server.send(200, "text/html", buildSettings());
}

static void handleSave() {
  String ssid = server.arg("ssid");
  if (ssid.isEmpty()) {
    server.send(400, "text/html", buildSettings("SSID cannot be empty.", "err"));
    return;
  }

  // Save MQTT settings and update live connection
  String mqttBroker  = server.arg("mqtt_broker");
  String mqttPortStr = server.arg("mqtt_port");
  String mqttUser    = server.arg("mqtt_user");
  String mqttPass    = server.arg("mqtt_pass");

  prefs.begin("mqtt", false);
  prefs.putString("broker", mqttBroker);
  prefs.putUShort("port",   mqttPortStr.isEmpty() ? 1883 : (uint16_t)mqttPortStr.toInt());
  prefs.putString("user",   mqttUser);
  if (!mqttPass.isEmpty()) prefs.putString("pass", mqttPass);
  prefs.end();

  g_mqttBroker = mqttBroker;
  g_mqttPort   = mqttPortStr.isEmpty() ? 1883 : (uint16_t)mqttPortStr.toInt();
  g_mqttUser   = mqttUser;
  if (!mqttPass.isEmpty()) g_mqttPass = mqttPass;

  if (!g_mqttBroker.isEmpty())
    mqttClient.setServer(g_mqttBroker.c_str(), g_mqttPort);
  mqttClient.disconnect();

  g_pendingSSID    = ssid;
  g_pendingPass    = server.arg("pass");
  g_pendingConnect = true;

  server.send(200, "text/html",
    buildSettings("Connecting to &#x201C;" + ssid + "&#x201D;&#x2026; "
                  "If the AP disappears reconnect to your network and find "
                  "the device at <b>" + g_hostname + "</b>."));
}

static void handleReset() {
  prefs.begin("wifi", false);
  prefs.remove("ssid");
  prefs.remove("pass");
  prefs.end();
  g_ssid = "";
  g_pass = "";
  server.send(200, "text/html", buildSettings("WiFi cleared. Switching to AP&#x2026;", "ok"));
  delay(1500);
  enterAPMode();
}

static void handleApiStatus() {
  bool ok = !g_apMode && WiFi.status() == WL_CONNECTED;
  String j = "{";
  j += "\"usb_on\":"      + String((bool)g_usbOn ? "true" : "false");
  j += ",\"wifi\":"       + String(ok ? "true" : "false");
  j += ",\"current_ma\":" + String(g_currentMa, 2);
  j += ",\"ina_mv\":"     + String(g_inaVoltMv,  2);
  j += ",\"ssid\":\""     + (ok ? WiFi.SSID() : String("-")) + "\"";
  j += ",\"ip\":\""       + (ok ? WiFi.localIP().toString() : String("-")) + "\"";
  j += ",\"rssi\":"       + String(ok ? WiFi.RSSI() : 0);
  j += "}";
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", j);
}

static void handleApiUSB() {
  if (server.hasArg("state"))
    setUSB(server.arg("state") == "1");
  handleApiStatus();
}

static void handleCaptive() {
  server.sendHeader("Location", "http://" + AP_IP.toString() + "/");
  server.send(302, "text/plain", "");
}

// ── Setup ─────────────────────────────────────────────────────────────────────
void setup() {
  FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(80);
  xTaskCreatePinnedToCore(ledTask, "led", 3072, nullptr, 1, nullptr, 0);

  pinMode(BTN_PIN, INPUT_PULLUP);
  pinMode(EN_PIN,  OUTPUT);
  pinMode(OCB_PIN, INPUT);
  digitalWrite(EN_PIN, LOW);

  // Derive unique 4-hex-char ID from MAC
  uint8_t mac[6];
  WiFi.mode(WIFI_STA);
  WiFi.macAddress(mac);
  char buf[5];
  snprintf(buf, sizeof(buf), "%02X%02X", mac[4], mac[5]);
  g_deviceID = String(buf);
  g_apSSID   = "ESP32-USB-Relay-" + g_deviceID;
  g_hostname = "ESP32-USB-Relay-" + g_deviceID;

  // MQTT topics
  String base        = "esp32_usb_relay_" + g_deviceID;
  g_mqttAvailTopic   = "homeassistant/switch/" + base + "/availability";
  g_mqttStateTopic   = "homeassistant/switch/" + base + "/state";
  g_mqttCmdTopic     = "homeassistant/switch/" + base + "/set";
  g_mqttCurrentTopic = "homeassistant/sensor/" + base + "_current/state";

  // Load preferences
  prefs.begin("wifi", true);
  g_ssid = prefs.getString("ssid", "");
  g_pass = prefs.getString("pass", "");
  prefs.end();

  prefs.begin("usb", true);
  bool savedUsb = prefs.getBool("on", false);
  prefs.end();

  prefs.begin("sensor", true);
  g_shuntOhms = prefs.getFloat("shunt", 0.01f);
  prefs.end();

  prefs.begin("mqtt", true);
  g_mqttBroker = prefs.getString("broker", "");
  g_mqttPort   = prefs.getUShort("port", 1883);
  g_mqttUser   = prefs.getString("user", "");
  g_mqttPass   = prefs.getString("pass", "");
  prefs.end();

  if (!g_mqttBroker.isEmpty())
    mqttClient.setServer(g_mqttBroker.c_str(), g_mqttPort);
  mqttClient.setCallback(mqttCallback);

  g_usbOn = savedUsb;
  digitalWrite(EN_PIN, savedUsb ? HIGH : LOW);
  updateLedMode();

  // Routes
  server.on("/",           HTTP_GET,  handleRoot);
  server.on("/settings",   HTTP_GET,  handleSettings);
  server.on("/save",       HTTP_POST, handleSave);
  server.on("/reset",      HTTP_GET,  handleReset);
  server.on("/api/status", HTTP_GET,  handleApiStatus);
  server.on("/api/usb",    HTTP_POST, handleApiUSB);
  server.on("/generate_204",        HTTP_GET, handleCaptive);
  server.on("/connecttest.txt",     HTTP_GET, handleCaptive);
  server.on("/hotspot-detect.html", HTTP_GET, handleCaptive);
  server.on("/ncsi.txt",            HTTP_GET, handleCaptive);
  server.onNotFound([]() {
    if (g_apMode) handleCaptive();
    else server.send(404, "text/plain", "Not found");
  });

  if (!g_ssid.isEmpty() && tryConnect(g_ssid, g_pass))
    enterSTAMode();
  else
    enterAPMode();
}

// ── Loop ──────────────────────────────────────────────────────────────────────
void loop() {
  if (g_apMode) dnsServer.processNextRequest();
  server.handleClient();
  pollButton();
  pollCurrent();
  pollMqtt();

  if (g_pendingConnect) {
    g_pendingConnect = false;
    if (tryConnect(g_pendingSSID, g_pendingPass)) {
      prefs.begin("wifi", false);
      prefs.putString("ssid", g_pendingSSID);
      prefs.putString("pass", g_pendingPass);
      prefs.end();
      g_ssid = g_pendingSSID;
      g_pass = g_pendingPass;
      enterSTAMode();
    } else {
      enterAPMode();
    }
  }

  static uint32_t lastWatchdog = 0;
  if (!g_apMode && millis() - lastWatchdog >= CHECK_INTERVAL_MS) {
    lastWatchdog = millis();
    if (WiFi.status() != WL_CONNECTED) {
      g_wifiReady = false;
      updateLedMode();
      if (!g_ssid.isEmpty() && tryConnect(g_ssid, g_pass))
        enterSTAMode();
      else
        enterAPMode();
    }
  }
}
