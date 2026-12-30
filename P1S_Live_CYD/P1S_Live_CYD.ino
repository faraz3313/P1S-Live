// Board: ESP32 Dev Module, partition scheme "Huge APP", Arduino ESP32 4.0.0. Serial Monitor 115200.
// Libraries: Adafruit GFX + BusIO, PubSubClient 2.8, ArduinoJson 7.
// V2: web page, setup mode and Stop. Cloud mode may block pause and stop.
#include <WiFi.h>
#include <psa/crypto.h>
#include <mbedtls/ssl.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "Cyd.h"
#include "Ui.h"

CydScreen lcd;
Preferences prefs;
#include "Config.h"
bool setupWanted = false;

// PubSubClient must only use the TLS session that has passed the pin check.
class PinSocket : public WiFiClientSecure {
  bool opening = false;
public:
  int connect(IPAddress ip, uint16_t port) override { return opening ? WiFiClientSecure::connect(ip, port) : 0; }
  int connect(const char *host, uint16_t port) override { return opening ? WiFiClientSecure::connect(host, port) : 0; }
  byte digest[32] = {};
  bool captured = false;
  static int capture(void *ctx, mbedtls_x509_crt *cert, int depth, uint32_t *flags) {
    if (depth != 0) return 0;
    PinSocket *self = static_cast<PinSocket *>(ctx);
    size_t n = 0;
    if (!cert || !cert->raw.p || !cert->raw.len) return -1;
    psa_status_t status = psa_hash_compute(PSA_ALG_SHA_256, cert->raw.p, cert->raw.len, self->digest, 32, &n);
    self->captured = (status == PSA_SUCCESS && n == 32);
    if (!self->captured) return -1;
    *flags = 0;
    return 0;
  }
  bool openTcp(uint16_t port) {
    captured = false;
    setPlainStart();  // Defer handshake only. No plaintext application traffic.
    opening = true;
    bool ok = WiFiClientSecure::connect(cfg.host, port, 6000) == 1;
    opening = false;
    if (!ok || !stillInPlainStart()) { stop(); return false; }
    return true;
  }
  // A resumed session sends no certificate; it is already tied to the checked one.
  bool handshake(mbedtls_ssl_session *reuse) {
    mbedtls_ssl_conf_authmode(&sslclient->ssl_conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
    mbedtls_ssl_conf_verify(&sslclient->ssl_conf, capture, this);
    if (reuse) mbedtls_ssl_set_session(&sslclient->ssl_ctx, reuse);
    int result = startTLS();
    if (result < 0 || stillInPlainStart() || !connected()) { stop(); return false; }
    return true;
  }
  bool saveSession(mbedtls_ssl_session *out) { return mbedtls_ssl_get_session(&sslclient->ssl_ctx, out) == 0; }
  bool openSession() { return openTcp(8883) && handshake(nullptr); }
} sock;

#include "Files.h"
#include "Preview.h"

PubSubClient mqtt(sock);
JsonDocument filterDoc;

String state = "--", light = "--", fileName, gcodeFile, previewFor;
bool havePreview = false, loadingPreview = false;
uint32_t messageAt = 0, connectedAt = 0;
int pct = -1, mins = -1, bed = -1, bedSet = -1, nozzle = -1, nozzleSet = -1;
int layer = -1, total = -1, slot = -1, speedLevel = -1;
bool dirty = false, received = false, onMain = false;
uint32_t lastData = 0, lastDraw = 0, lastTry = 0;

// Command being tested
String pendingSeq, pendingName, message = "";
uint32_t pendingSince = 0, pauseArmed = 0, stopArmed = 0;
uint32_t seqNo = 0;

constexpr uint16_t BG = 0x0841, PANEL = 0x18E4, OFF = 0x2124, MINT = 0x37D5, WHITE = 0xFFFF, GREY = 0x9D13, AMBER = 0xFD67, RED = 0xF9C7;

String num(int v) { return v < 0 ? String("--") : String(v); }

// Full-screen notice used while connecting.
void page(const String &title, const String &detail = "") {
  static String last;
  if (!onMain && last == title + detail) return;
  last = title + detail; onMain = false;
  Serial.println(title + " " + detail);
  lcd.fillScreen(BG);
  smoothText(10, 56, 300, 32, "P1S", FreeSansBold18pt7b, MINT, BG, CENTRE);
  smoothText(10, 112, 300, 26, title, FreeSans18pt7b, WHITE, BG, CENTRE);
  smoothText(10, 146, 300, 22, detail, FreeSans18pt7b, GREY, BG, CENTRE);
}

bool live() { return received && mqtt.connected() && millis() - lastData < 90000; }
bool canPause() { return live() && (state == "RUNNING" || state == "PAUSE"); }
bool canStop() { return live() && (state == "RUNNING" || state == "PAUSE" || state == "PREPARE"); }

String lastButton[3];

void button(int i, int x, const String &label, bool enabled, uint16_t colour) {
  String now = label + (enabled ? "1" : "0");
  if (now == lastButton[i]) return;
  lastButton[i] = now;
  uint16_t back = enabled ? colour : OFF;
  lcd.fillRoundRect(x, 204, 98, 34, 10, back);
  smoothText(x + 4, 210, 90, 22, label, FreeSans18pt7b, enabled ? BG : GREY, back, CENTRE);
}

void drawButtons() {
  button(0, 8, light == "on" ? "Light off" : "Light on", live() && !pendingSeq.length(), MINT);
  String label = state == "PAUSE" ? "Resume" : (pauseArmed ? "Confirm?" : "Pause");
  button(1, 111, label, canPause() && !pendingSeq.length(), AMBER);
  button(2, 214, stopArmed ? "Confirm?" : "Stop", canStop() && !pendingSeq.length(), RED);
}

String stateName() {
  if (state == "RUNNING") return "Printing";
  if (state == "PAUSE") return "Paused";
  if (state == "FINISH") return "Finished";
  if (state == "FAILED") return "Failed";
  if (state == "PREPARE") return "Preparing";
  if (state == "IDLE") return "Idle";
  return state;
}

// File name without the slicer's extensions, shortened to fit.
String shortName(int width) {
  String n = fileName;
  n.replace(".gcode", ""); n.replace(".3mf", "");
  if (!n.length()) return "No file";
  if (textWidth(n, FreeSans18pt7b) <= width) return n;
  while (n.length() && textWidth(n + "...", FreeSans18pt7b) > width) n.remove(n.length() - 1);
  return n + "...";
}

void card(int x, const String &label, const String &value) {
  smoothText(x + 6, 160, 86, 19, label, FreeSans18pt7b, GREY, PANEL, CENTRE);
  smoothText(x + 2, 179, 94, 20, value, FreeSans18pt7b, WHITE, PANEL, CENTRE);
}

void drawMain() {
  if (!onMain) {
    lcd.fillScreen(BG); onMain = true;
    lastButton[0] = lastButton[1] = lastButton[2] = "";
    for (int x : {8, 111, 214}) lcd.fillRoundRect(x, 158, 98, 42, 10, PANEL);
    lcd.fillRoundRect(8, 56, THUMB + 4, THUMB + 4, 8, PANEL);
    if (!(havePreview && drawThumb(10, 58)))
      smoothText(14, 90, 80, 22, loadingPreview ? "Loading" : "No image", FreeSans18pt7b, GREY, PANEL, CENTRE);
  }
  uint16_t tone = state == "PAUSE" ? AMBER : state == "FAILED" ? RED : MINT;
  smoothText(10, 4, 80, 28, "P1S", FreeSansBold18pt7b, MINT, BG);
  smoothText(150, 6, 160, 24, stateName(), FreeSans18pt7b, tone, BG, RIGHT);
  // Command results take the file name's place for a few seconds.
  bool showMessage = message.length() && millis() - messageAt < 4000;
  smoothText(10, 32, 300, 22, showMessage ? message : shortName(300), FreeSans18pt7b, showMessage ? AMBER : WHITE, BG);
  bigNumber(112, 58, 198, 44, pct < 0 ? "--%" : String(pct) + "%", WHITE, BG);
  String left = mins < 0 ? "--" : String(mins / 60) + "h " + String(mins % 60) + "m left";
  smoothText(112, 104, 198, 22, left, FreeSans18pt7b, WHITE, BG);
  smoothText(112, 126, 198, 22, "Layer " + num(layer) + " / " + num(total), FreeSans18pt7b, GREY, BG);
  int bar = pct > 0 ? 304 * min(pct, 100) / 100 : 0;
  lcd.fillRoundRect(8, 149, 304, 6, 3, OFF);
  if (bar >= 6) lcd.fillRoundRect(8, 149, bar, 6, 3, tone);
  card(8, "Nozzle", num(nozzle) + " / " + num(nozzleSet));
  card(111, "Bed", num(bed) + " / " + num(bedSet));
  String ams = (slot < 0 || slot >= 254) ? "--" : String(slot + 1);
  card(214, "AMS slot", ams);
  drawButtons();
}

void say(const String &s) { message = s; messageAt = millis(); dirty = true; Serial.println(s); }

void updateValue(JsonVariantConst v, int &dest) {
  if (v.isNull()) return;
  int n = (int)roundf(v.as<float>());
  if (dest != n) { dest = n; dirty = true; }
}

// The printer echoes each command. Only react to the one this screen sent.
void checkReply(JsonObjectConst r) {
  if (r.isNull() || !pendingSeq.length() || r["sequence_id"].isNull()) return;
  if (r["sequence_id"].as<String>() != pendingSeq) return;
  String result = r["result"] | "";
  String reason = r["reason"] | "";
  String raw; serializeJson(r, raw); Serial.println("Reply: " + raw);
  if (!result.length() && !r["err_code"].isNull()) result = "error " + r["err_code"].as<String>();
  if (!result.length()) return;
  String lower = result; lower.toLowerCase();
  if (lower == "success") say(pendingName + ": accepted");
  else say(pendingName + ": refused " + reason);
  pendingSeq = "";
}

void onReport(char *, byte *data, unsigned int len) {
  JsonDocument doc;
  auto e = deserializeJson(doc, data, len, DeserializationOption::Filter(filterDoc));
  if (e) { Serial.println(e.c_str()); return; }
  checkReply(doc["system"].as<JsonObjectConst>());
  JsonObjectConst p = doc["print"].as<JsonObjectConst>();
  if (p.isNull() || !p.size()) return;
  checkReply(p);
  if (!received) dirty = true;
  received = true; lastData = millis();
  if (p["gcode_state"].is<const char *>()) {
    String s = p["gcode_state"].as<const char *>();
    if (s != state) { state = s; pauseArmed = stopArmed = 0; dirty = true; }
  }
  const char *task = p["subtask_name"] | (const char *)nullptr;
  if (!task || !*task) task = p["gcode_file"] | (const char *)nullptr;
  if (task && *task && fileName != task) { fileName = task; dirty = true; }
  const char *gfile = p["gcode_file"] | (const char *)nullptr;
  if (gfile && *gfile) gcodeFile = gfile;
  for (JsonObjectConst l : p["lights_report"].as<JsonArrayConst>()) {
    if (String(l["node"] | "") != "chamber_light") continue;
    String m = l["mode"] | "--";
    if (m != light) { light = m; dirty = true; }
  }
  updateValue(p["mc_percent"], pct); updateValue(p["mc_remaining_time"], mins);
  updateValue(p["bed_temper"], bed); updateValue(p["bed_target_temper"], bedSet);
  updateValue(p["nozzle_temper"], nozzle); updateValue(p["nozzle_target_temper"], nozzleSet);
  updateValue(p["layer_num"], layer); updateValue(p["total_layer_num"], total);
  updateValue(p["spd_lvl"], speedLevel);
  updateValue(p["ams"]["tray_now"], slot);
}

bool publish(const String &body) {
  String topic = "device/" + String(cfg.serial) + "/request";
  return mqtt.publish(topic.c_str(), body.c_str());
}

void sendCommand(const char *group, const String &command, const String &name, const String &extra) {
  if (!live() || pendingSeq.length()) return;
  pendingSeq = String(++seqNo);
  pendingName = name;
  pendingSince = millis();
  String body = "{\"" + String(group) + "\":{\"sequence_id\":\"" + pendingSeq +
                "\",\"command\":\"" + command + "\"" + extra + "}}";
  if (publish(body)) say(name + ": sent, waiting...");
  else { pendingSeq = ""; say(name + ": could not send"); }
}

void doLight() {
  String mode = light == "on" ? "off" : "on";
  sendCommand("system", "ledctrl", "Light " + mode,
              ",\"led_node\":\"chamber_light\",\"led_mode\":\"" + mode +
              "\",\"led_on_time\":500,\"led_off_time\":500,\"loop_times\":0,\"interval_time\":0");
}
void doPause() { sendCommand("print", "pause", "Pause", ",\"param\":\"\""); }
void doResume() { sendCommand("print", "resume", "Resume", ",\"param\":\"\""); }
void doStop() { sendCommand("print", "stop", "Stop", ",\"param\":\"\""); }

void handleTouch() {
  static bool down = false;
  static uint32_t lastTap = 0;
  int x, y;
  bool pressed = touchPoint(x, y);
  if (!pressed) { if (digitalRead(T_IRQ) == HIGH) down = false; return; }
  if (down || millis() - lastTap < 300) return;
  down = true; lastTap = millis();
  if (!onMain || y < 202 || pendingSeq.length()) return;
  if (x < 107) {
    if (live()) doLight();
  } else if (x < 213) {
    if (!canPause()) return;
    stopArmed = 0;
    if (state == "PAUSE") doResume();
    else if (!pauseArmed) { pauseArmed = millis(); say("Tap again to pause the print"); }
    else { pauseArmed = 0; doPause(); }
  } else {
    if (!canStop()) return;
    pauseArmed = 0;
    if (!stopArmed) { stopArmed = millis(); say("Tap again to STOP the print"); }
    else { stopArmed = 0; doStop(); }
  }
}
bool pairPrinter() {
  if (!sock.captured) { page("NO FINGERPRINT", "Login blocked"); return false; }
  String hex; char b[3];
  for (byte v : sock.digest) { snprintf(b, sizeof(b), "%02X", v); hex += b; }
  String saved = prefs.getString("pin", "");
  if (saved.length()) {
    if (saved == hex) return true;
    page("CERT CHANGED", "Login blocked. Send FORGET to re-pair.");
    return false;
  }
  page("USB PAIRING", "Serial Monitor 115200, send TRUST");
  Serial.println("TLS SHA256 " + hex);
  Serial.println("Check printer IP and trusted network. Send TRUST with Newline to pin this certificate.");
  uint32_t start = millis();
  while (millis() - start < 30000 && sock.connected()) {
    if (Serial.available()) {
      String cmd = Serial.readStringUntil('\n'); cmd.trim();
      if (cmd == "TRUST") return prefs.putString("pin", hex) > 0;
    }
    delay(20);
  }
  page("PAIR TIMEOUT", "Retrying");
  return false;
}

void loginPrinter() {
  sock.stop();
  page("CONNECTING", cfg.host);
  if (!sock.openSession()) { page("TLS FAILED", "Check printer IP and Wi-Fi"); return; }
  if (!pairPrinter()) { sock.stop(); return; }
  String id = "cyd-" + WiFi.macAddress(); id.replace(":", "");
  if (!mqtt.connect(id.c_str(), "bblp", cfg.access)) {
    page("MQTT FAILED", "Code " + String(mqtt.state())); sock.stop(); return;
  }
  String topic = "device/" + String(cfg.serial) + "/report";
  if (!mqtt.subscribe(topic.c_str())) { page("SUBSCRIBE FAILED"); sock.stop(); return; }
  pct = mins = bed = bedSet = nozzle = nozzleSet = layer = total = slot = speedLevel = -1;
  state = light = "--"; fileName = ""; received = dirty = false; pendingSeq = ""; pauseArmed = stopArmed = 0;
  lastData = connectedAt = millis();
  page("WAITING", "Awaiting printer reports");
  // Ask once for a full status, as the P1S otherwise sends only changes.
  publish("{\"pushing\":{\"sequence_id\":\"1\",\"command\":\"pushall\"}}");
}

#include "Web.h"

void setup() {
  Serial.begin(115200);
  for (int pin : {4, 16, 17}) { pinMode(pin, OUTPUT); digitalWrite(pin, HIGH); }  // RGB LED off
  lcd.begin(); lcd.setTextWrap(false); lcd.fillScreen(BG);
  touchBegin();
  if (!prefs.begin("p1scyd", false) || !mqtt.setBufferSize(32768)) {
    page("INIT FAILED"); while (true) delay(1000);
  }
  calibrate(lcd, prefs, false);
  ledcAttach(TFT_BL, 5000, 8);
  setBrightness(prefs.getInt("bright", 255));
  loadConfig();
  if (!LittleFS.begin(true)) Serial.println("Storage failed; no previews");
  LittleFS.remove(THUMB_FILE);
  const char *keys[] = {"gcode_state", "mc_percent", "mc_remaining_time", "bed_temper", "bed_target_temper",
                        "nozzle_temper", "nozzle_target_temper", "layer_num", "total_layer_num", "spd_lvl",
                        "lights_report", "subtask_name", "gcode_file", "command", "sequence_id", "result", "reason", "err_code"};
  for (auto k : keys) filterDoc["print"][k] = true;
  filterDoc["print"]["ams"]["tray_now"] = true;
  for (auto k : {"command", "sequence_id", "result", "reason", "err_code"}) filterDoc["system"][k] = true;
  seqNo = 20000 + esp_random() % 100000;  // Unlikely to match Handy's numbers
  sock.setInsecure();                     // Authenticated by SHA256 pin before MQTT login.
  mqtt.setServer(cfg.host, 8883); mqtt.setCallback(onReport); mqtt.setKeepAlive(30);
  if (!configured()) runSetup();
  WiFi.mode(WIFI_STA); WiFi.setSleep(false); WiFi.setAutoReconnect(true);
  WiFi.begin(cfg.wifi, cfg.pass);
  lastTry = millis() - 15000;
}

// Once per new print: fetch its picture. Status pauses while this runs.
void updatePreview() {
  if (!live() || pendingSeq.length() || pauseArmed || stopArmed || infoUntil || !fileName.length() || millis() - connectedAt < 3000) return;
  int at = gcodeFile.indexOf("plate_");
  int plate = at >= 0 ? max(1, (int)gcodeFile.substring(at + 6).toInt()) : 1;
  String key = fileName + "#" + String(plate);
  if (key == previewFor) return;
  previewFor = key;
  String name = fileName;
  havePreview = false; loadingPreview = true;
  onMain = false; drawMain();
  sock.stop();
  havePreview = fetchPreview(name, plate);
  loadingPreview = false; received = false;
  onMain = false; lastTry = millis() - 15000;  // Reconnect straight away
}

void serialCommands() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n'); cmd.trim();
  if (cmd == "FILES" && WiFi.status() == WL_CONNECTED) { listFiles(); onMain = false; lastTry = millis() - 15000; }
  if (cmd == "PREVIEW") previewFor = "";
  if (cmd == "SETUP") setupWanted = true;
  if (cmd == "CAL") { calibrate(lcd, prefs, true); onMain = false; dirty = true; }
  if (cmd == "FORGET") { prefs.remove("pin"); sock.stop(); Serial.println("Certificate pin cleared"); }
}

void loop() {
  static bool everConnected = false;
  serialCommands();
  checkCorner();
  if (setupWanted) runSetup();
  if (infoUntil && millis() > infoUntil) { infoUntil = 0; onMain = false; dirty = true; lastTry = millis() - 15000; }
  if (WiFi.status() == WL_CONNECTED) {
    everConnected = true;
    if (!webStarted) startWeb();
    web.handleClient();
  } else {
    // Wi-Fi never joined since power on: offer setup so it can be corrected.
    if (!everConnected && millis() > 60000) runSetup();
    if (infoUntil) { delay(20); return; }
    sock.stop(); page("WI-FI", "Joining network"); delay(200); return;
  }
  if (!mqtt.connected()) {
    if (infoUntil) { delay(20); return; }
    if (received) { page("DISCONNECTED"); received = false; }
    if (millis() - lastTry >= 15000) { loginPrinter(); lastTry = millis(); }
    delay(20); return;
  }
  if (!mqtt.loop()) return;
  if (millis() - lastData > 90000) {
    page("NO REPORTS", "Check serial number / firmware"); received = dirty = false; return;
  }
  handleTouch();
  updatePreview();
  if (!mqtt.connected()) return;
  if (message.length() && millis() - messageAt >= 4000) { message = ""; dirty = true; }
  if (pendingSeq.length() && millis() - pendingSince > 8000) {
    pendingSeq = ""; say(pendingName + ": no reply from printer");
  }
  if (pauseArmed && millis() - pauseArmed > 4000) { pauseArmed = 0; say("Pause cancelled"); }
  if (stopArmed && millis() - stopArmed > 4000) { stopArmed = 0; say("Stop cancelled"); }
  if (!infoUntil && received && dirty && millis() - lastDraw >= 300) { drawMain(); dirty = false; lastDraw = millis(); }
  delay(5);
}
