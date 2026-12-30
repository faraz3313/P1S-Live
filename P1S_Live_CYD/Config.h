// Settings saved on the board. secrets.h only supplies the first values;
// after that, change them in setup mode.
#pragma once
#include "secrets.h"

struct Config { char wifi[33], pass[65], host[64], serial[24], access[17], web[17]; } cfg;

// Random password without look-alike characters.
String randomPassword(int length) {
  const char set[] = "abcdefghjkmnpqrstuvwxyz23456789";
  String s;
  for (int i = 0; i < length; i++) s += set[esp_random() % (sizeof(set) - 1)];
  return s;
}

void saveSetting(const char *key, const String &value, char *target, size_t size) {
  strlcpy(target, value.c_str(), size);
  prefs.putString(key, target);
}

static void loadSetting(const char *key, char *target, size_t size, const char *first) {
  if (prefs.isKey(key)) strlcpy(target, prefs.getString(key, "").c_str(), size);
  else if (strncmp(first, "YOUR_", 5)) saveSetting(key, first, target, size);
}

void loadConfig() {
  loadSetting("wifi", cfg.wifi, sizeof(cfg.wifi), WIFI_NAME);
  loadSetting("wpass", cfg.pass, sizeof(cfg.pass), WIFI_PASS);
  loadSetting("host", cfg.host, sizeof(cfg.host), HOST_IP);
  loadSetting("serial", cfg.serial, sizeof(cfg.serial), SERIAL_NO);
  loadSetting("access", cfg.access, sizeof(cfg.access), ACCESS);
  if (prefs.isKey("web")) strlcpy(cfg.web, prefs.getString("web", "").c_str(), sizeof(cfg.web));
  if (strlen(cfg.web) < 8) saveSetting("web", randomPassword(10), cfg.web, sizeof(cfg.web));
}

bool configured() { return cfg.wifi[0] && cfg.host[0] && cfg.serial[0] && cfg.access[0]; }
