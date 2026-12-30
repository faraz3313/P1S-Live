// Read-only test: list the printer's files over FTPS (port 990).
// Send FILES in Serial Monitor. Only LIST is used; nothing is changed or downloaded.
#pragma once

static bool samePin(const byte *digest) {
  String hex; char b[3];
  for (int i = 0; i < 32; i++) { snprintf(b, sizeof(b), "%02X", digest[i]); hex += b; }
  return hex == prefs.getString("pin", "");
}

// Returns the reply code, or 0 on timeout.
static int ftpReply(PinSocket &c, String *text = nullptr) {
  uint32_t start = millis();
  String line;
  while (millis() - start < 8000) {
    if (!c.available()) { if (!c.connected()) break; delay(5); continue; }
    char ch = c.read();
    if (ch != '\n') { if (ch != '\r' && line.length() < 200) line += ch; continue; }
    if (line.length() >= 4 && isDigit(line[0]) && line[3] == ' ') {
      if (text) *text = line;
      return line.toInt();
    }
    line = "";
  }
  return 0;
}

static int ftpSend(PinSocket &c, const String &command, String *text = nullptr) {
  c.print(command + "\r\n");
  return ftpReply(c, text);
}

static void ftpList(PinSocket &control, mbedtls_ssl_session *session, const char *path, bool jobsOnly) {
  String reply;
  int n[6];
  if (ftpSend(control, "PASV", &reply) != 227 || reply.indexOf('(') < 0 ||
      sscanf(reply.c_str() + reply.indexOf('('), "(%d,%d,%d,%d,%d,%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]) != 6) {
    Serial.println("PASV failed: " + reply); return;
  }
  PinSocket data;
  data.setInsecure();
  if (!data.openTcp(n[4] * 256 + n[5])) { Serial.println("Data connection failed"); return; }
  int code = ftpSend(control, String("LIST ") + path, &reply);
  if (code != 150 && code != 125) { Serial.println(String(path) + " refused: " + reply); return; }
  if (!data.handshake(session) || (data.captured && !samePin(data.digest))) {
    Serial.println("Data TLS failed"); data.stop(); ftpReply(control, &reply); Serial.println(reply); return;
  }
  String line, kept[12];
  int entries = 0, matches = 0;
  uint32_t last = millis();
  while (millis() - last < 5000) {
    if (!data.available()) { if (!data.connected()) break; delay(5); continue; }
    char ch = data.read(); last = millis();
    if (ch != '\n') { if (ch != '\r' && line.length() < 200) line += ch; continue; }
    entries++;
    String lower = line; lower.toLowerCase();
    if (!jobsOnly || lower.endsWith(".3mf")) kept[matches++ % 12] = line;
    line = "";
  }
  data.stop();
  ftpReply(control, &reply);
  Serial.printf("%s: %d entries, %d shown of %d matching\n", path, entries, min(matches, 12), matches);
  for (int i = max(0, matches - 12); i < matches; i++) Serial.println("  " + kept[i % 12]);
  Serial.println("  End: " + reply);
}

// Connects to port 990, checks the certificate, then signs in.
bool ftpOpen(PinSocket &control) {
  control.setInsecure();
  if (!control.openTcp(990) || !control.handshake(nullptr)) { Serial.println("Port 990: connection failed"); return false; }
  if (!control.captured || !samePin(control.digest)) {
    Serial.println("Certificate differs from the pinned one. Access code not sent."); control.stop(); return false;
  }
  String reply;
  if (ftpReply(control) != 220 || ftpSend(control, "USER bblp") != 331 ||
      ftpSend(control, String("PASS ") + ACCESS, &reply) != 230) {
    Serial.println("Sign-in failed: " + reply); control.stop(); return false;
  }
  ftpSend(control, "PBSZ 0"); ftpSend(control, "PROT P");
  return true;
}

void listFiles() {
  Serial.printf("FILES test, free memory %u bytes\n", (unsigned)ESP.getFreeHeap());
  sock.stop();  // Frees memory; the status connection restarts afterwards.
  PinSocket control;
  if (!ftpOpen(control)) return;
  Serial.println("Signed in");
  ftpSend(control, "TYPE A");
  mbedtls_ssl_session session;
  mbedtls_ssl_session_init(&session);
  if (!control.saveSession(&session)) Serial.println("Could not save TLS session");
  ftpList(control, &session, "/", false);
  ftpList(control, &session, "/cache", true);
  ftpList(control, &session, "/model", true);
  mbedtls_ssl_session_free(&session);
  ftpSend(control, "QUIT");
  control.stop();
  Serial.printf("FILES test done, free memory %u bytes\n", (unsigned)ESP.getFreeHeap());
}
