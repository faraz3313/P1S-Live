// Smooth (anti-aliased) text. A font is drawn at double size and averaged down.
#pragma once
#include <Fonts/FreeSans18pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include "Cyd.h"
#include "BigFont.h"

extern CydScreen lcd;

enum Align { LEFT, CENTRE, RIGHT };
constexpr int BOX_W = 320, BOX_H = 44;
static uint8_t cover[BOX_W * BOX_H];  // How much of each pixel the text covers, 0 to 15
static uint16_t row[BOX_W];

static uint16_t mix(uint16_t fg, uint16_t bg, int a) {
  int r = ((fg >> 11) * a + (bg >> 11) * (15 - a)) / 15;
  int g = (((fg >> 5) & 63) * a + ((bg >> 5) & 63) * (15 - a)) / 15;
  int b = ((fg & 31) * a + (bg & 31) * (15 - a)) / 15;
  return (r << 11) | (g << 5) | b;
}

static void push(int x, int y, int w, int h, uint16_t fg, uint16_t bg) {
  for (int j = 0; j < h; j++) {
    for (int i = 0; i < w; i++) row[i] = mix(fg, bg, cover[j * w + i]);
    lcd.drawRGBBitmap(x, y + j, row, w, 1);
  }
}

int textWidth(const String &s, const GFXfont &font) {
  int width = 0;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c >= font.first && c <= font.last) width += font.glyph[c - font.first].xAdvance;
  }
  return (width + 1) / 2;
}

// Draws text into a box, clearing the whole box so old text never shows through.
void smoothText(int x, int y, int w, int h, const String &s, const GFXfont &font,
                uint16_t fg, uint16_t bg, Align align = LEFT) {
  memset(cover, 0, w * h);
  int width = textWidth(s, font);
  int pen = 2 * (align == LEFT ? 0 : align == CENTRE ? (w - width) / 2 : w - width);
  int baseline = 2 * (h - 5);
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c < font.first || c > font.last) continue;
    const GFXglyph &g = font.glyph[c - font.first];
    int bit = 0;
    for (int gy = 0; gy < g.height; gy++)
      for (int gx = 0; gx < g.width; gx++, bit++) {
        if (!(font.bitmap[g.bitmapOffset + bit / 8] & (0x80 >> (bit % 8)))) continue;
        int px = pen + g.xOffset + gx, py = baseline + g.yOffset + gy;
        if (px < 0 || py < 0 || px >= 2 * w || py >= 2 * h) continue;
        uint8_t &cell = cover[(py / 2) * w + px / 2];
        cell = min(15, cell + 4);
      }
    pen += g.xAdvance;
  }
  push(x, y, w, h, fg, bg);
}

// Large digits, "-" and "%".
void bigNumber(int x, int y, int w, int h, const String &s, uint16_t fg, uint16_t bg) {
  memset(cover, 0, w * h);
  int pen = 0;
  for (unsigned k = 0; k < s.length(); k++) {
    const Glyph4 *g = glyph2;
    while (g->code && g->code != s[k]) ++g;
    if (!g->code) continue;
    for (int gy = 0; gy < g->h; gy++)
      for (int gx = 0; gx < g->w; gx++) {
        int n = gy * g->w + gx;
        int a = (bitmap2[g->offset + n / 2] >> (n % 2 ? 0 : 4)) & 15;
        int px = pen + g->x + gx, py = h - 3 + g->y + gy;
        if (a && px >= 0 && py >= 0 && px < w && py < h) cover[py * w + px] = a;
      }
    pen += g->advance;
  }
  push(x, y, w, h, fg, bg);
}
