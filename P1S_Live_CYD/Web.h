// Web page for everyday use, and a separate setup mode for changing settings.
#pragma once
#include <WebServer.h>
#include <DNSServer.h>

WebServer web(80);
bool webStarted = false;
uint32_t infoUntil = 0;

static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>P1S display</title><style>
body{font-family:system-ui,sans-serif;background:#0d1117;color:#eee;margin:0 auto;padding:16px;max-width:460px}
.c{background:#181d24;border-radius:14px;padding:14px;margin:10px 0}b{font-size:44px}
img{float:right;width:110px;height:110px;border-radius:10px}small{color:#9aa4b2}
progress{width:100%;height:10px}button{border:0;border-radius:10px;padding:12px 14px;margin:4px 4px 0 0;font-size:16px;background:#37d5a8}
button:disabled{background:#2a2f37;color:#777}.w{background:#ffad3b}.d{background:#ff5a4d}input{width:100%}
</style></head><body><h2>P1S <small id="state"></small></h2>
<div class="c"><img id="pic" alt=""><b id="pct">--</b><div id="time"></div><small id="layer"></small>
<div style="clear:both" id="file"></div><progress id="bar" max="100" value="0"></progress></div>
<div class="c" id="temps"></div><div class="c">
<button id="light" onclick="cmd('light')">Light</button>
<button id="pause" class="w" onclick="if(confirm(this.textContent+' the print?'))cmd(this.dataset.do)">Pause</button>
<button id="stop" class="d" onclick="if(confirm('STOP the print? This cannot be undone.'))cmd('stop')">Stop</button>
<p id="msg"></p></div>
<div class="c">Screen brightness<input type="range" min="20" max="255" id="bright" onchange="post('/brightness?v='+this.value)">
<button onclick="if(confirm('Open setup mode? The display leaves your Wi-Fi until you finish.'))post('/setup')">Change Wi-Fi or printer</button>
<button onclick="if(confirm('Restart the display?'))post('/reboot')">Restart display</button></div>
<script>
const $=i=>document.getElementById(i);let shown='';
const post=u=>fetch(u,{method:'POST',headers:{'X-P1S':'1'}});
const cmd=d=>post('/cmd?do='+d).then(update);
async function update(){try{const s=await(await fetch('/status')).json();
$('state').textContent=s.state;$('pct').textContent=s.pct<0?'--':s.pct+'%';
$('time').textContent=s.mins<0?'':Math.floor(s.mins/60)+'h '+s.mins%60+'m left';
$('layer').textContent='Layer '+s.layer+' / '+s.total;$('file').textContent=s.file;$('bar').value=Math.max(s.pct,0);
$('temps').textContent='Nozzle '+s.nozzle+' / '+s.nozzleSet+'   Bed '+s.bed+' / '+s.bedSet;
$('light').textContent=s.light=='on'?'Light off':'Light on';$('light').disabled=!s.live;
$('pause').textContent=s.paused?'Resume':'Pause';$('pause').dataset.do=s.paused?'resume':'pause';
$('pause').disabled=!s.canPause;$('stop').disabled=!s.canStop;$('msg').textContent=s.message;
if(document.activeElement!=$('bright'))$('bright').value=s.bright;
if(s.picture!=shown){shown=s.picture;$('pic').style.display=shown?'':'none';if(shown)$('pic').src='/preview.bmp?'+encodeURIComponent(shown);}
}catch(e){$('msg').textContent='Display not responding (it may be loading a preview)';}}
update();setInterval(update,2500);
</script></body></html>)HTML";

void setBrightness(int v) { ledcWrite(TFT_BL, constrain(v, 20, 255)); }

static bool allowed(bool change) {
  if (!web.authenticate("admin", cfg.web)) { web.requestAuthentication(); return false; }
  // Other websites cannot add this header, so they cannot send commands for you.
  if (change && !web.hasHeader("X-P1S")) { web.send(403, "text/plain", "Refused"); return false; }
  return true;
}

static void sendStatus() {
  if (!allowed(false)) return;
  JsonDocument d;
  d["state"] = stateName(); d["pct"] = pct; d["mins"] = mins; d["layer"] = num(layer); d["total"] = num(total);
  d["file"] = fileName; d["nozzle"] = num(nozzle); d["nozzleSet"] = num(nozzleSet);
  d["bed"] = num(bed); d["bedSet"] = num(bedSet); d["light"] = light; d["live"] = live();
  d["paused"] = state == "PAUSE"; d["canPause"] = canPause(); d["canStop"] = canStop();
  d["message"] = message; d["bright"] = prefs.getInt("bright", 255);
  d["picture"] = havePreview ? previewFor : String("");
  String out;
  serializeJson(d, out);
  web.send(200, "application/json", out);
}

static void sendPreview() {
  if (!allowed(false)) return;
  File f = LittleFS.open(THUMB_FILE, "r");
  if (!f || f.size() != THUMB * THUMB * 2) { web.send(404, "text/plain", "No preview"); return; }
  const int rowBytes = THUMB * 3, bytes = rowBytes * THUMB;  // 88 pixels needs no padding
  uint8_t h[54] = {'B', 'M'};
  auto put = [&](int at, int32_t v) { memcpy(h + at, &v, 4); };
  put(2, 54 + bytes); put(10, 54); put(14, 40); put(18, THUMB); put(22, -THUMB);
  h[26] = 1; h[28] = 24; put(34, bytes);
  web.setContentLength(54 + bytes);
  web.send(200, "image/bmp", "");
  web.sendContent((const char *)h, 54);
  uint16_t line[THUMB];
  uint8_t out[rowBytes];
  for (int y = 0; y < THUMB; y++) {
    f.read((uint8_t *)line, sizeof(line));
    for (int x = 0; x < THUMB; x++) {
      uint16_t c = line[x];
      out[x * 3] = (c & 31) << 3; out[x * 3 + 1] = ((c >> 5) & 63) << 2; out[x * 3 + 2] = (c >> 11) << 3;
    }
    web.sendContent((const char *)out, rowBytes);
  }
}

static void webCommand() {
  if (!allowed(true)) return;
  String what = web.arg("do");
  if (what == "light") doLight();
  else if (what == "pause" && state == "RUNNING") doPause();
  else if (what == "resume" && state == "PAUSE") doResume();
  else if (what == "stop" && canStop()) doStop();
  web.send(200, "text/plain", "OK");
}

void startWeb() {
  web.on("/", HTTP_GET, [] { if (allowed(false)) web.send_P(200, "text/html", PAGE); });
  web.on("/status", HTTP_GET, sendStatus);
  web.on("/preview.bmp", HTTP_GET, sendPreview);
  web.on("/cmd", HTTP_POST, webCommand);
  web.on("/brightness", HTTP_POST, [] {
    if (!allowed(true)) return;
    int v = constrain((int)web.arg("v").toInt(), 20, 255);
    prefs.putInt("bright", v); setBrightness(v);
    web.send(200, "text/plain", "OK");
  });
  web.on("/setup", HTTP_POST, [] { if (allowed(true)) { web.send(200, "text/plain", "OK"); setupWanted = true; } });
  web.on("/reboot", HTTP_POST, [] { if (allowed(true)) { web.send(200, "text/plain", "OK"); delay(300); ESP.restart(); } });
  const char *headers[] = {"X-P1S"};
  web.collectHeaders(headers, 1);
  web.begin();
  webStarted = true;
  Serial.println("Web page: http://" + WiFi.localIP().toString());
}

// ---- Info screen and setup mode -------------------------------------------

void showInfo() {
  onMain = false; infoUntil = millis() + 15000;
  lcd.fillScreen(BG);
  smoothText(10, 14, 300, 32, "Web page", FreeSansBold18pt7b, MINT, BG, CENTRE);
  String address = WiFi.status() == WL_CONNECTED ? "http://" + WiFi.localIP().toString() : String("Not on Wi-Fi");
  smoothText(10, 62, 300, 24, address, FreeSans18pt7b, WHITE, BG, CENTRE);
  smoothText(10, 100, 300, 22, "User: admin", FreeSans18pt7b, GREY, BG, CENTRE);
  smoothText(10, 126, 300, 22, "Password: " + String(cfg.web), FreeSans18pt7b, GREY, BG, CENTRE);
  smoothText(10, 190, 300, 22, "Hold the top-left corner for setup", FreeSans18pt7b, GREY, BG, CENTRE);
}

static String escaped(const char *s) {
  String o = s;
  o.replace("&", "&amp;"); o.replace("\"", "&quot;"); o.replace("<", "&lt;");
  return o;
}

static String field(const char *label, const char *name, const String &value, const char *type) {
  return String("<p>") + label + "<br><input name=\"" + name + "\" type=\"" + type + "\" value=\"" + value + "\" autocomplete=\"off\"></p>";
}

// The display makes its own protected Wi-Fi network. Restarts when finished.
void runSetup() {
  sock.stop();
  if (webStarted) web.stop();
  WiFi.disconnect(true);
  String pass = randomPassword(10);
  WiFi.mode(WIFI_AP);
  WiFi.softAP("P1S-Display", pass.c_str());
  DNSServer dns;
  dns.start(53, "*", WiFi.softAPIP());
  WebServer setupWeb(80);
  setupWeb.onNotFound([&] {
    String h = "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'><title>P1S setup</title>"
               "<style>body{font-family:system-ui;max-width:420px;margin:auto;padding:16px}input:not([type=checkbox]){width:100%;padding:8px}</style>"
               "<h2>P1S display setup</h2><form method=post action=/save>";
    h += field("Wi-Fi name (2.4 GHz)", "wifi", escaped(cfg.wifi), "text");
    h += field("Wi-Fi password (blank keeps current)", "wpass", "", "password");
    h += field("Printer IP address", "host", escaped(cfg.host), "text");
    h += field("Printer serial number", "serial", escaped(cfg.serial), "text");
    h += field("Printer access code (blank keeps current)", "access", "", "password");
    h += field("New web page password, 8 to 16 characters (blank keeps current)", "web", "", "password");
    h += "<p><label><input type=checkbox name=forget> This is a different printer (pair again)</label></p>"
         "<p><button>Save and restart</button></p></form><form method=post action=/cancel><button>Cancel</button></form>";
    setupWeb.send(200, "text/html", h);
  });
  setupWeb.on("/cancel", HTTP_POST, [&] { setupWeb.send(200, "text/plain", "Restarting"); delay(500); ESP.restart(); });
  setupWeb.on("/save", HTTP_POST, [&] {
    String w = setupWeb.arg("wifi"), p = setupWeb.arg("wpass"), h = setupWeb.arg("host");
    String s = setupWeb.arg("serial"), a = setupWeb.arg("access"), wp = setupWeb.arg("web");
    w.trim(); h.trim(); s.trim(); a.trim();
    if (!w.length() || w.length() > 32 || p.length() > 64 || !h.length() || h.length() > 63 || !s.length() ||
        s.length() > 23 || a.length() > 16 || (wp.length() && (wp.length() < 8 || wp.length() > 16))) {
      setupWeb.send(400, "text/plain", "Check the values and go back to try again.");
      return;
    }
    saveSetting("wifi", w, cfg.wifi, sizeof(cfg.wifi));
    if (p.length()) saveSetting("wpass", p, cfg.pass, sizeof(cfg.pass));
    saveSetting("host", h, cfg.host, sizeof(cfg.host));
    saveSetting("serial", s, cfg.serial, sizeof(cfg.serial));
    if (a.length()) saveSetting("access", a, cfg.access, sizeof(cfg.access));
    if (wp.length()) saveSetting("web", wp, cfg.web, sizeof(cfg.web));
    if (setupWeb.hasArg("forget")) prefs.remove("pin");
    setupWeb.send(200, "text/plain", "Saved. The display is restarting.");
    delay(800);
    ESP.restart();
  });
  setupWeb.begin();

  lcd.fillScreen(BG);
  smoothText(10, 10, 300, 32, "Setup mode", FreeSansBold18pt7b, MINT, BG, CENTRE);
  smoothText(10, 56, 300, 22, "1. Join Wi-Fi: P1S-Display", FreeSans18pt7b, WHITE, BG);
  smoothText(10, 82, 300, 22, "    Password: " + pass, FreeSans18pt7b, WHITE, BG);
  smoothText(10, 118, 300, 22, "2. Open http://192.168.4.1", FreeSans18pt7b, WHITE, BG);
  smoothText(10, 190, 300, 22, "Hold the screen to cancel", FreeSans18pt7b, GREY, BG, CENTRE);
  Serial.println("Setup mode started");

  uint32_t start = millis(), held = 0;
  while (millis() - start < 600000) {
    dns.processNextRequest();
    setupWeb.handleClient();
    if (digitalRead(T_IRQ) == LOW) {
      if (!held) held = millis();
      if (configured() && millis() - start > 5000 && millis() - held > 3000) break;
    } else held = 0;
    delay(5);
  }
  ESP.restart();
}

// Short tap on the top-left corner shows the web details; holding opens setup.
void checkCorner() {
  int x, y;
  if (!touchPoint(x, y) || x > 110 || y > 40) return;
  uint32_t start = millis();
  while (digitalRead(T_IRQ) == LOW) {
    if (millis() - start > 3000) { setupWanted = true; return; }
    delay(20);
  }
  showInfo();
}
