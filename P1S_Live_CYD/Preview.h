// 3D preview. Reads only the plate picture from inside the current print file
// (a .3mf is a zip), saves it to flash, then shrinks it to a small thumbnail.
#pragma once
#include <LittleFS.h>
#include <miniz.h>

constexpr int THUMB = 88;
const char THUMB_FILE[] = "/thumb.raw";
static uint8_t netBuf[1024];

// ---- Ranged download ----------------------------------------------------

static void ftpDrain(PinSocket &c) {
  uint32_t last = millis();
  while (c.connected() && millis() - last < 700) {
    if (c.available()) { c.read(); last = millis(); } else delay(5);
  }
}

// The P1S refuses REST (starting part-way through a file), so read from the
// beginning and hang up as soon as the picture has arrived.
template <class F>
bool streamFile(PinSocket &control, mbedtls_ssl_session *session, const String &path, uint32_t size, F take) {
  String reply;
  int n[6];
  if (ftpSend(control, "PASV", &reply) != 227 || reply.indexOf('(') < 0 ||
      sscanf(reply.c_str() + reply.indexOf('('), "(%d,%d,%d,%d,%d,%d", &n[0], &n[1], &n[2], &n[3], &n[4], &n[5]) != 6) {
    Serial.println("PASV failed: " + reply); return false;
  }
  PinSocket data;
  data.setInsecure();
  if (!data.openTcp(n[4] * 256 + n[5])) return false;
  int code = ftpSend(control, "RETR " + path, &reply);
  if (code != 150 && code != 125) { Serial.println("RETR refused: " + reply); return false; }
  if (!data.handshake(session) || (data.captured && !samePin(data.digest))) { Serial.println("Data TLS failed"); return false; }
  uint32_t got = 0, last = millis(), start = millis();
  bool wanted = true;
  while (wanted && got < size && millis() - last < 8000 && millis() - start < 90000) {
    int ready = data.available();
    if (ready <= 0) { if (!data.connected()) break; delay(2); continue; }
    int r = data.read(netBuf, min((uint32_t)sizeof(netBuf), size - got));
    if (r <= 0) continue;
    wanted = take(netBuf, (size_t)r);
    got += r; last = millis();
  }
  data.stop();
  ftpDrain(control);
  Serial.printf("Read %u of %u bytes in %u s\n", (unsigned)got, (unsigned)size, (unsigned)((millis() - start) / 1000));
  return true;
}

static uint16_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return le16(p) | ((uint32_t)le16(p + 2) << 16); }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

// Watches the zip as it streams past and copies Metadata/plate_N.png to flash.
struct PictureFinder {
  enum Step { SEEK, HEADER, NAME, EXTRA, COPY, DONE } step = SEEK;
  String want;
  File out;
  uint32_t window = 0, left = 0, saved = 0;
  uint8_t head[26], name[64];
  int have = 0, method = 0;
  bool ok = false;

  bool write(const uint8_t *d, size_t n) {
    saved += n;
    if (saved > 600000 || out.write(d, n) != n) { step = DONE; return false; }
    return true;
  }

  // Returns false once nothing more is needed.
  bool feed(const uint8_t *d, size_t n) {
    for (size_t i = 0; i < n && step != DONE; i++) {
      uint8_t b = d[i];
      if (step == SEEK) {
        window = (window << 8) | b;
        if (window == 0x504B0304) { step = HEADER; have = 0; }
      } else if (step == HEADER) {
        head[have++] = b;
        if (have == 26) {
          have = 0;
          step = le16(head + 22) == want.length() ? NAME : SEEK;
        }
      } else if (step == NAME) {
        name[have++] = b;
        if (have == (int)want.length()) {
          if (memcmp(name, want.c_str(), have)) step = SEEK;
          else {
            method = le16(head + 4);
            left = le32(head + 14);  // 0 if the size is recorded after the data
            have = le16(head + 24);
            step = have ? EXTRA : COPY;
            window = 0;
          }
        }
      } else if (step == EXTRA) {
        if (--have == 0) step = COPY;
      } else if (left) {
        size_t take = min((size_t)left, n - i);
        if (write(d + i, take)) { left -= take; if (!left) { ok = true; step = DONE; } }
        i += take - 1;
      } else {
        // Size unknown: copy until the next zip record. Unpacking ignores the extra bytes.
        size_t j = i;
        for (; j < n; j++) {
          window = (window << 8) | d[j];
          if (window == 0x504B0708 || window == 0x504B0304 || window == 0x504B0102) { ok = true; break; }
        }
        size_t take = min(j + 1, n) - i;
        if (write(d + i, take) && ok) step = DONE;
        i += take - 1;
      }
    }
    return step != DONE;
  }
};

static bool savePicture(PinSocket &control, mbedtls_ssl_session *session, const String &path,
                        uint32_t size, int plate, int &method) {
  PictureFinder finder;
  finder.want = "Metadata/plate_" + String(plate) + ".png";
  finder.out = LittleFS.open("/pic.bin", "w");
  if (!finder.out || finder.want.length() > sizeof(finder.name)) return false;
  bool ok = streamFile(control, session, path, size,
                       [&](const uint8_t *d, size_t n) { return finder.feed(d, n); });
  finder.out.close();
  method = finder.method;
  if (!ok || !finder.ok || (method != 0 && method != 8)) { Serial.println("No usable " + finder.want); return false; }
  Serial.printf("Picture: %u bytes, method %d\n", (unsigned)finder.saved, method);
  return true;
}

// ---- Unpacking ----------------------------------------------------------

template <class S, class K>
bool inflateStream(uint32_t flags, S source, K sink) {
  tinfl_decompressor *d = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
  uint8_t *dict = (uint8_t *)malloc(TINFL_LZ_DICT_SIZE);
  static uint8_t in[1024];
  bool ok = false, more = true;
  size_t have = 0, pos = 0, out = 0;
  if (d && dict) {
    tinfl_init(d);
    for (;;) {
      if (pos == have && more) { have = source(in, sizeof(in)); pos = 0; if (!have) more = false; }
      size_t inLen = have - pos, outLen = TINFL_LZ_DICT_SIZE - out;
      tinfl_status st = tinfl_decompress(d, in + pos, &inLen, dict, dict + out, &outLen,
                                         flags | (more ? TINFL_FLAG_HAS_MORE_INPUT : 0));
      pos += inLen;
      if (outLen && !sink(dict + out, outLen)) break;
      out = (out + outLen) & (TINFL_LZ_DICT_SIZE - 1);
      if (st == TINFL_STATUS_DONE) { ok = true; break; }
      if (st < TINFL_STATUS_DONE) break;
      if (st == TINFL_STATUS_NEEDS_MORE_INPUT && !more && pos == have) break;
    }
  } else Serial.println("No memory to unpack");
  free(d); free(dict);
  return ok;
}

// Turns PNG scanlines into a THUMB x THUMB picture, one row at a time.
struct Shrinker {
  int w = 0, h = 0, bpp = 0, fill = 0, y = 0, ty = 0;
  uint8_t *cur = nullptr, *prev = nullptr;
  uint32_t sum[THUMB][3], count[THUMB];
  File out;

  bool begin(int width, int height, int bytes) {
    w = width; h = height; bpp = bytes; fill = y = ty = 0;
    memset(sum, 0, sizeof(sum)); memset(count, 0, sizeof(count));
    cur = (uint8_t *)calloc(w * bpp + 1, 1); prev = (uint8_t *)calloc(w * bpp + 1, 1);
    out = LittleFS.open(THUMB_FILE, "w");
    return cur && prev && out;
  }
  void end() { free(cur); free(prev); cur = prev = nullptr; if (out) out.close(); }

  void emit() {
    uint16_t line[THUMB];
    for (int x = 0; x < THUMB; x++) {
      uint32_t c = count[x] ? count[x] : 1;
      int r = sum[x][0] / c, g = sum[x][1] / c, b = sum[x][2] / c;
      line[x] = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    }
    out.write((uint8_t *)line, sizeof(line));
    memset(sum, 0, sizeof(sum)); memset(count, 0, sizeof(count));
    ty++;
  }

  void finishRow() {
    int len = w * bpp, type = cur[0];
    uint8_t *row = cur + 1, *up = prev + 1;
    for (int i = 0; i < len; i++) {
      int a = i >= bpp ? row[i - bpp] : 0, b = up[i], c = i >= bpp ? up[i - bpp] : 0;
      if (type == 1) row[i] += a;
      else if (type == 2) row[i] += b;
      else if (type == 3) row[i] += (a + b) / 2;
      else if (type == 4) {
        int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
        row[i] += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
      }
    }
    if (y * THUMB / h != ty) emit();
    for (int x = 0; x < w; x++) {
      const uint8_t *px = row + x * bpp;
      int alpha = bpp == 4 ? px[3] : 255;
      int tx = x * THUMB / w;
      // Transparent areas blend into the panel colour.
      const int back[3] = {24, 28, 33};
      for (int k = 0; k < 3; k++) sum[tx][k] += (px[k] * alpha + back[k] * (255 - alpha)) / 255;
      count[tx]++;
    }
    if (++y == h) emit();
    uint8_t *swap = prev; prev = cur; cur = swap;
  }

  bool feed(const uint8_t *d, size_t n) {
    while (n && y < h) {
      size_t take = min(n, (size_t)(w * bpp + 1 - fill));
      memcpy(cur + fill, d, take);
      fill += take; d += take; n -= take;
      if (fill == w * bpp + 1) { finishRow(); fill = 0; }
    }
    return true;
  }
};

static bool decodePng(const char *file) {
  File f = LittleFS.open(file, "r");
  uint8_t b[25];
  if (!f || f.read(b, 8) != 8 || be32(b) != 0x89504E47) { Serial.println("Not a PNG"); return false; }
  if (f.read(b, 25) != 25 || be32(b + 4) != 0x49484452) return false;
  int w = be32(b + 8), h = be32(b + 12), depth = b[16], colour = b[17], interlace = b[20];
  Serial.printf("PNG %d x %d, type %d\n", w, h, colour);
  if (w < THUMB || h < THUMB || w > 1024 || h > 1024 || depth != 8 || (colour != 2 && colour != 6) || interlace) return false;
  Shrinker *shrink = new Shrinker();
  bool ok = shrink->begin(w, h, colour == 6 ? 4 : 3);
  uint32_t left = 0;
  bool inData = false;
  // Supplies the contents of the IDAT chunks as one continuous stream.
  auto source = [&](uint8_t *buf, size_t max) -> size_t {
    while (!left) {
      uint8_t c[8];
      if (inData) f.seek(f.position() + 4);  // Skip the checksum
      inData = false;
      if (f.read(c, 8) != 8 || be32(c + 4) == 0x49454E44) return 0;
      if (be32(c + 4) == 0x49444154) { left = be32(c); inData = true; }
      else f.seek(f.position() + be32(c) + 4);
    }
    size_t n = f.read(buf, min((size_t)left, max));
    left -= n;
    return n;
  };
  if (ok) ok = inflateStream(TINFL_FLAG_PARSE_ZLIB_HEADER, source,
                             [&](const uint8_t *d, size_t n) { return shrink->feed(d, n); });
  ok = ok && shrink->ty == THUMB;
  shrink->end();
  delete shrink;
  f.close();
  return ok;
}

// ---- Putting it together --------------------------------------------------

bool fetchPreview(const String &name, int plate) {
  LittleFS.remove(THUMB_FILE);
  if (!name.length() || name.indexOf('\r') >= 0 || name.indexOf('\n') >= 0) return false;
  int method = 0;
  bool ok = false;
  {
    PinSocket control;
    if (!ftpOpen(control)) return false;
    ftpSend(control, "TYPE I");
    String path, reply;
    uint32_t size = 0;
    String base = name.substring(name.lastIndexOf('/') + 1);
    for (const char *dir : {"/cache/", "/"}) {
      for (const char *ext : {".3mf", ".gcode.3mf", ""}) {
        String tryPath = String(dir) + base + ext;
        if (ftpSend(control, "SIZE " + tryPath, &reply) == 213) {
          path = tryPath; size = strtoul(reply.c_str() + 4, nullptr, 10);
          break;
        }
      }
      if (size) break;
    }
    if (size > 22) {
      mbedtls_ssl_session session;
      mbedtls_ssl_session_init(&session);
      control.saveSession(&session);
      ok = savePicture(control, &session, path, size, plate, method);
      mbedtls_ssl_session_free(&session);
    } else Serial.println("Print file not found: " + name);
    control.stop();
  }
  // Network connections are closed, so unpacking has the most memory.
  if (ok && method == 8) {
    File in = LittleFS.open("/pic.bin", "r"), out = LittleFS.open("/pic.png", "w");
    ok = in && out && inflateStream(0, [&](uint8_t *b, size_t n) -> size_t { return in.read(b, n); },
                                    [&](const uint8_t *d, size_t n) { return out.write(d, n) == n; });
    in.close(); out.close();
  }
  if (ok) ok = decodePng(method == 8 ? "/pic.png" : "/pic.bin");
  if (!ok) LittleFS.remove(THUMB_FILE);
  LittleFS.remove("/pic.bin"); LittleFS.remove("/pic.png");
  Serial.printf("Preview %s, free memory %u\n", ok ? "ready" : "failed", (unsigned)ESP.getFreeHeap());
  return ok;
}

bool drawThumb(int x, int y) {
  File f = LittleFS.open(THUMB_FILE, "r");
  if (!f || f.size() != THUMB * THUMB * 2) return false;
  uint16_t line[THUMB];
  for (int j = 0; j < THUMB; j++) {
    f.read((uint8_t *)line, sizeof(line));
    lcd.drawRGBBitmap(x, y + j, line, THUMB, 1);
  }
  return true;
}
