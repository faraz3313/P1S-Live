// Screen and touch drivers for the ESP32-2432S028. No extra libraries needed.
#pragma once
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SPITFT.h>
#include <Preferences.h>

// Screen settings. If the picture is wrong, change these.
constexpr uint8_t TFT_MADCTL = 0xA8;  // Mirrored or upside down: try 0x28, 0xE8 or 0x68.
constexpr bool TFT_INVERT = false;    // Colours look like a photo negative: set true.

constexpr int TFT_SCK=14, TFT_MISO=12, TFT_MOSI=13, TFT_CS=15, TFT_DC=2, TFT_BL=21;
constexpr int T_CLK=25, T_MISO=39, T_MOSI=32, T_CS=33, T_IRQ=36;

SPIClass tftSpi(HSPI);
SPIClass touchSpi(VSPI);

class CydScreen : public Adafruit_SPITFT {
public:
  CydScreen() : Adafruit_SPITFT(320, 240, &tftSpi, TFT_CS, TFT_DC, -1) {}
  void cmd(uint8_t c, int value = -1) {
    startWrite(); writeCommand(c); if (value >= 0) spiWrite((uint8_t)value); endWrite();
  }
  void begin(uint32_t freq = 40000000) override {
    tftSpi.begin(TFT_SCK, TFT_MISO, TFT_MOSI, -1);
    initSPI(freq);
    cmd(0x01); delay(150);          // Software reset
    cmd(0x11); delay(150);          // Leave sleep
    cmd(0x3A, 0x55);                // 16-bit colour
    cmd(0x36, TFT_MADCTL);          // Landscape
    cmd(TFT_INVERT ? 0x21 : 0x20);
    cmd(0x29); delay(20);           // Display on
    pinMode(TFT_BL, OUTPUT); digitalWrite(TFT_BL, HIGH);
  }
  void setAddrWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h) override {
    writeCommand(0x2A); SPI_WRITE16(x); SPI_WRITE16(x + w - 1);
    writeCommand(0x2B); SPI_WRITE16(y); SPI_WRITE16(y + h - 1);
    writeCommand(0x2C);
  }
};

struct TouchCal { bool swap; float ax, bx, ay, by; };
TouchCal cal;

void touchBegin() {
  pinMode(T_CS, OUTPUT); digitalWrite(T_CS, HIGH);
  pinMode(T_IRQ, INPUT);
  touchSpi.begin(T_CLK, T_MISO, T_MOSI, -1);
}

static int touchChannel(uint8_t command) {
  touchSpi.transfer(command);
  return touchSpi.transfer16(0) >> 3;
}

bool touchRaw(int &a, int &b) {
  if (digitalRead(T_IRQ) == HIGH) return false;
  long sa = 0, sb = 0;
  touchSpi.beginTransaction(SPISettings(2000000, MSBFIRST, SPI_MODE0));
  digitalWrite(T_CS, LOW);
  touchChannel(0xD0); touchChannel(0x90);  // Discard the first reading
  for (int i = 0; i < 4; i++) { sa += touchChannel(0xD0); sb += touchChannel(0x90); }
  digitalWrite(T_CS, HIGH);
  touchSpi.endTransaction();
  a = sa / 4; b = sb / 4;
  return a > 50 && b > 50 && a < 4050 && b < 4050;
}

bool touchPoint(int &x, int &y) {
  int a, b;
  if (!touchRaw(a, b)) return false;
  x = constrain((int)(cal.ax * (cal.swap ? b : a) + cal.bx), 0, 319);
  y = constrain((int)(cal.ay * (cal.swap ? a : b) + cal.by), 0, 239);
  return true;
}

static void tapTarget(CydScreen &lcd, int x, int y, int &a, int &b) {
  lcd.fillScreen(0x0000);
  lcd.setTextSize(2); lcd.setTextColor(0xFFFF);
  lcd.setCursor(76, 112); lcd.print("Tap the cross");
  lcd.drawFastHLine(x - 10, y, 21, 0xFFFF); lcd.drawFastVLine(x, y - 10, 21, 0xFFFF);
  while (digitalRead(T_IRQ) == LOW) delay(20);
  delay(300);
  while (!touchRaw(a, b)) delay(10);
  delay(100); touchRaw(a, b);
  while (digitalRead(T_IRQ) == LOW) delay(20);
}

// Three taps work out axis order and direction, then the result is saved.
void calibrate(CydScreen &lcd, Preferences &prefs, bool force) {
  // Saved per screen orientation, so changing TFT_MADCTL asks for new taps.
  String key = "cal" + String(TFT_MADCTL, HEX);
  if (!force && prefs.getBytes(key.c_str(), &cal, sizeof(cal)) == sizeof(cal)) return;
  for (;;) {
    int a0, b0, a1, b1, a2, b2;
    tapTarget(lcd, 20, 20, a0, b0);
    tapTarget(lcd, 300, 20, a1, b1);
    tapTarget(lcd, 20, 220, a2, b2);
    cal.swap = abs(b1 - b0) > abs(a1 - a0);
    float h0 = cal.swap ? b0 : a0, h1 = cal.swap ? b1 : a1;
    float v0 = cal.swap ? a0 : b0, v2 = cal.swap ? a2 : b2;
    if (fabsf(h1 - h0) < 500 || fabsf(v2 - v0) < 500) continue;  // Bad taps, retry
    cal.ax = 280.0f / (h1 - h0); cal.bx = 20 - cal.ax * h0;
    cal.ay = 200.0f / (v2 - v0); cal.by = 20 - cal.ay * v0;
    prefs.putBytes(key.c_str(), &cal, sizeof(cal));
    return;
  }
}
