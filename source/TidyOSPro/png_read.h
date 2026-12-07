#pragma once
// TidyOS: reads a .png row by row, with little memory - for the Pictures app.
// Inflate (stored, fixed and dynamic Huffman blocks, done the simple bit-by-bit way), un-filtering, and
// every colour type (grey, RGB, palette, with or without alpha; 1 to 16 bits). Not interlaced PNGs.
// Memory: two rows, plus a 32 KB window for repeats (part of it in 32-bit-only memory when short) (TidyOS's own screenshots
// only reach back one row, so they always fit).
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <string>
#if __has_include(<esp_heap_caps.h>)
#include <esp_heap_caps.h>
#endif

namespace pngr {
struct Huff { int16_t count[16]; int16_t sym[320]; };

struct Reader {
  FILE * f;
  uint32_t left = 0;            // bytes left in the current IDAT chunk
  bool eof = false;
  uint32_t bitbuf = 0; int bitcnt = 0;
  // the window of recent bytes that repeats copy from. A PNG made on a PC can copy from up to 32 KB back, so
  // the window must be the full 32 KB (a smaller one gives a garbled picture). It's four 8 KB pieces, so a
  // memory with no single free 32 KB block still works; only if even that fails does a piece go into the
  // ESP32's "32-bit only" memory, read and written a whole 4-byte word at a time (volatile: a 1-byte store
  // there is silently lost).
  uint8_t * seg[4] = {}; volatile uint32_t * segW[4] = {};
  uint32_t wsize = 0, wpos = 0, total = 0;
  inline void wput(uint32_t p, uint8_t b) {
    uint32_t s = p >> 13, o = p & 8191;
    if (seg[s]) { seg[s][o] = b; return; }
    int sh = (o & 3) * 8; uint32_t w = segW[s][o >> 2]; segW[s][o >> 2] = (w & ~(0xFFu << sh)) | ((uint32_t)b << sh);
  }
  inline uint8_t wget(uint32_t p) const {
    uint32_t s = p >> 13, o = p & 8191;
    if (seg[s]) return seg[s][o];
    uint32_t w = segW[s][o >> 2]; return (uint8_t)(w >> ((o & 3) * 8));
  }
  int wordSegs = 0;                                  // how many pieces had to go in 32-bit-only memory
  bool wordBad = false;                              // ...and that memory failed a write-and-read-back test
  bool allocWindow() {
    wsize = 32768; wordSegs = 0;
    for (int i = 0; i < 4; ++i) {
      seg[i] = (uint8_t *)malloc(8192);
      if (!seg[i]) {
        segW[i] = (volatile uint32_t *)heap_caps_malloc(8192, MALLOC_CAP_32BIT);
        if (!segW[i]) { freeWindow(); return false; }
        ++wordSegs;
        for (uint32_t k = 0; k < 2048; ++k) segW[i][k] = k * 2654435761u;          // does it hold what's written?
        for (uint32_t k = 0; k < 2048; ++k) if (segW[i][k] != k * 2654435761u) { wordBad = true; break; }
      }
    }
    return true;
  }
  void freeWindow() { for (int i = 0; i < 4; ++i) { free(seg[i]); seg[i] = nullptr; if (segW[i]) heap_caps_free((void *)segW[i]); segW[i] = nullptr; } }
  std::function<bool(uint8_t)> out;   // each inflated byte; false = stop
  std::string err;

  static uint32_t be(const uint8_t * p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
  // checks, for the log: each IDAT chunk's CRC (was the file read right?) and the zlib Adler-32 of everything
  // inflated (did the decoding come out right?)
  uint32_t crc = 0xFFFFFFFF, a1 = 1, a2 = 0; bool crcBad = false;
  void crcByte(uint8_t c) { crc ^= c; for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1))); }
  void crcStart() { crc = 0xFFFFFFFF; const char * t = "IDAT"; for (int i = 0; i < 4; ++i) crcByte(t[i]); }
  int rawByte() {                                   // the next byte of the zlib stream, across IDAT chunks
    while (left == 0) {
      if (eof) return -1;
      uint8_t crcb[4]; if (fread(crcb, 1, 4, f) == 4 && be(crcb) != (crc ^ 0xFFFFFFFF)) crcBad = true;   // the last chunk's CRC
      uint8_t h[8];
      if (fread(h, 1, 8, f) != 8) { eof = true; return -1; }
      uint32_t len = be(h);
      if (memcmp(h + 4, "IDAT", 4)) { eof = true; return -1; }
      left = len; crcStart();
    }
    int c = fgetc(f);
    if (c < 0) { eof = true; return -1; }
    --left;
    crcByte(c);
    return c;
  }
  int getBit() {
    if (!bitcnt) { int c = rawByte(); if (c < 0) { err = "That PNG is cut short."; return 0; } bitbuf = c; bitcnt = 8; }
    int b = bitbuf & 1; bitbuf >>= 1; --bitcnt; return b;
  }
  uint32_t getBits(int n) { uint32_t v = 0; for (int i = 0; i < n; ++i) v |= (uint32_t)getBit() << i; return v; }
  bool emit(uint8_t b) { wput(wpos, b); wpos = (wpos + 1) % wsize; ++total; a1 = (a1 + b) % 65521; a2 = (a2 + a1) % 65521; return out(b); }

  static void build(Huff & h, const uint8_t * len, int n) {
    int16_t offs[16];
    memset(h.count, 0, sizeof(h.count));
    for (int i = 0; i < n; ++i) h.count[len[i]]++;
    h.count[0] = 0;
    offs[1] = 0;
    for (int i = 1; i < 15; ++i) offs[i + 1] = offs[i] + h.count[i];
    for (int i = 0; i < n; ++i) if (len[i]) h.sym[offs[len[i]]++] = i;
  }
  int decode(const Huff & h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
      code |= getBit();
      int count = h.count[len];
      if (code - count < first) return h.sym[index + (code - first)];
      index += count; first += count; first <<= 1; code <<= 1;
      if (!err.empty()) return -1;
    }
    err = "That PNG is damaged.";
    return -1;
  }
  bool codes(const Huff & lh, const Huff & dh) {
    static const uint16_t LB[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t  LE[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t DB[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t  DE[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (;;) {
      int s = decode(lh);
      if (s < 0 || !err.empty()) return false;
      if (s < 256) { if (!emit(s)) return false; continue; }
      if (s == 256) return true;
      s -= 257;
      if (s >= 29) { err = "That PNG is damaged."; return false; }
      int len = LB[s] + getBits(LE[s]);
      int d = decode(dh);
      if (d < 0 || d >= 30) { err = "That PNG is damaged."; return false; }
      uint32_t dist = DB[d] + getBits(DE[d]);
      if (dist > total) { err = "That PNG is damaged."; return false; }
      if (dist > wsize) { err = "That PNG needs more memory than is free (close an app, or try a smaller picture)."; return false; }
      if (dist > wsize || dist > total) { err = "That PNG is damaged."; return false; }
      while (len--) { if (!emit(wget((wpos + wsize - dist) % wsize))) return false; }
    }
  }
  bool inflate() {
    int cmf = rawByte(), flg = rawByte();
    if (cmf < 0 || (cmf & 15) != 8 || ((cmf << 8) | flg) % 31) { err = "That PNG is damaged."; return false; }
    if (flg & 32) { err = "That PNG isn't supported."; return false; }
    Huff * lh = (Huff *)malloc(sizeof(Huff) * 2);
    if (!lh) { err = "Not enough memory to open this picture."; return false; }
    Huff * dh = lh + 1;
    bool last = false, ok = true;
    while (!last && ok) {
      last = getBit();
      int type = getBits(2);
      if (type == 0) {                                // stored
        bitcnt = 0;
        int a = rawByte(), b = rawByte(); rawByte(); rawByte();
        if (a < 0 || b < 0) { err = "That PNG is cut short."; ok = false; break; }
        int n = a | b << 8;
        while (n-- && ok) { int c = rawByte(); if (c < 0) { err = "That PNG is cut short."; ok = false; } else ok = emit(c); }
      } else if (type == 1) {                         // fixed codes
        uint8_t l[288];
        for (int i = 0; i < 144; ++i) l[i] = 8;
        for (int i = 144; i < 256; ++i) l[i] = 9;
        for (int i = 256; i < 280; ++i) l[i] = 7;
        for (int i = 280; i < 288; ++i) l[i] = 8;
        build(*lh, l, 288);
        for (int i = 0; i < 30; ++i) l[i] = 5;
        build(*dh, l, 30);
        ok = codes(*lh, *dh);
      } else if (type == 2) {                         // dynamic codes
        static const uint8_t ORD[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        int nlen = getBits(5) + 257, ndist = getBits(5) + 1, ncode = getBits(4) + 4;
        uint8_t l[320];
        memset(l, 0, sizeof(l));
        for (int i = 0; i < ncode; ++i) l[ORD[i]] = getBits(3);
        build(*lh, l, 19);
        int i = 0;
        while (i < nlen + ndist && err.empty()) {
          int s = decode(*lh);
          if (s < 0) break;
          if (s < 16) l[i++] = s;
          else {
            int rep, v = 0;
            if (s == 16) { if (!i) { err = "That PNG is damaged."; break; } v = l[i - 1]; rep = 3 + getBits(2); }
            else if (s == 17) rep = 3 + getBits(3);
            else rep = 11 + getBits(7);
            if (i + rep > nlen + ndist) { err = "That PNG is damaged."; break; }
            while (rep--) l[i++] = v;
          }
        }
        if (!err.empty()) { ok = false; break; }
        build(*lh, l, nlen);
        build(*dh, l + nlen, ndist);
        ok = codes(*lh, *dh);
      } else { err = "That PNG is damaged."; ok = false; }
      if (!err.empty()) ok = false;
    }
    free(lh);
    return ok;
  }
};

// Reads the PNG in f (at its start). info(w, h) is told the size first (false = stop); then row(y, rgb)
// gets each row as w RGB triples (alpha blended onto white). Returns "" or what went wrong.
inline std::string read(FILE * f, std::function<bool(int, int)> info, std::function<void(int, const uint8_t *)> row)
{
  uint8_t sig[8];
  if (fread(sig, 1, 8, f) != 8 || memcmp(sig, "\x89PNG\r\n\x1a\n", 8)) return "That isn't a PNG picture.";
  int w = 0, h = 0, bd = 0, ct = 0, il = 0;
  uint8_t pal[256][3]; uint8_t palA[256]; memset(palA, 255, sizeof(palA));
  int npal = 0;
  int trnsGrey = -1; int trnsR = -1, trnsG = -1, trnsB = -1;
  for (;;) {                                          // chunks up to the first IDAT
    uint8_t h8[8];
    if (fread(h8, 1, 8, f) != 8) return "That PNG has no picture in it.";
    uint32_t len = Reader::be(h8);
    if (!memcmp(h8 + 4, "IHDR", 4)) {
      uint8_t d[13]; if (len != 13 || fread(d, 1, 13, f) != 13) return "That PNG is damaged.";
      w = Reader::be(d); h = Reader::be(d + 4); bd = d[8]; ct = d[9]; il = d[12];
      fseek(f, 4, SEEK_CUR);
    } else if (!memcmp(h8 + 4, "PLTE", 4)) {
      npal = len / 3; if (npal > 256) npal = 256;
      fread(pal, 3, npal, f); fseek(f, len - npal * 3 + 4, SEEK_CUR);
    } else if (!memcmp(h8 + 4, "tRNS", 4)) {
      uint8_t d[256]; uint32_t k = len < 256 ? len : 256; fread(d, 1, k, f); fseek(f, len - k + 4, SEEK_CUR);
      if (ct == 3) memcpy(palA, d, k);
      else if (ct == 0 && k >= 2) trnsGrey = d[0] << 8 | d[1];
      else if (ct == 2 && k >= 6) { trnsR = d[0] << 8 | d[1]; trnsG = d[2] << 8 | d[3]; trnsB = d[4] << 8 | d[5]; }
    } else if (!memcmp(h8 + 4, "IDAT", 4)) {
      Reader r; r.f = f; r.left = len; r.crcStart();
      if (!w || !h) return "That PNG is damaged.";
      if (il) return "Interlaced PNGs aren't supported (save it again without interlacing).";
      int ch = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
      if (!ch || (bd != 1 && bd != 2 && bd != 4 && bd != 8 && bd != 16) || (ct == 3 && !npal)) return "This kind of PNG isn't supported.";
      int bpp = (ch * bd + 7) / 8;                    // bytes per pixel, for the filters (at least 1)
      long rbl = ((long)w * ch * bd + 7) / 8;
      if (rbl > 9000) return "That picture is too wide.";
      int rb = (int)rbl;
      if (!info(w, h)) return "";
      uint8_t * buf = (uint8_t *)malloc(rb * 2 + w * 3);
      if (!buf) return "Not enough memory to open this picture.";
      uint8_t * prev = buf, * cur = buf + rb, * rgb = buf + rb * 2;
      memset(prev, 0, rb);
      if (!r.allocWindow()) { free(buf); return "Not enough memory to open this picture (it needs about 40 KB free)."; }
#ifdef ARDUINO
      Serial.printf("[TidyOS] PNG %dx%d: window %d of 4 pieces in 32-bit-only memory\n", w, h, r.wordSegs);
#endif
      int y = 0, pos = -1, filter = 0;               // pos -1: waiting for the row's filter byte
      r.out = [&](uint8_t b) -> bool {
        if (y >= h) return true;                      // (past the last row: only finishing the stream for the check)
        if (pos < 0) { filter = b; pos = 0; return true; }
        int a = pos >= bpp ? cur[pos - bpp] : 0, u = prev[pos], c = pos >= bpp ? prev[pos - bpp] : 0;
        int v = b;
        switch (filter) {
          case 1: v += a; break;
          case 2: v += u; break;
          case 3: v += (a + u) / 2; break;
          case 4: { int p = a + u - c, pa = abs(p - a), pb = abs(p - u), pc = abs(p - c); v += (pa <= pb && pa <= pc) ? a : pb <= pc ? u : c; } break;
        }
        cur[pos++] = (uint8_t)v;
        if (pos < rb) return true;
        for (int x = 0; x < w; ++x) {                 // the row to RGB
          int R, G, B, A = 255;
          auto sample = [&](int i) -> int {           // the i-th sample of the row, as 0-255 (or 0-65535 raw for tRNS)
            if (bd == 8) return cur[i];
            if (bd == 16) return cur[i * 2];
            int bitp = i * bd, s = (cur[bitp >> 3] >> (8 - bd - (bitp & 7))) & ((1 << bd) - 1);
            return ct == 3 ? s : s * 255 / ((1 << bd) - 1);
          };
          if (ct == 3) { int k = sample(x); if (k >= npal) k = 0; R = pal[k][0]; G = pal[k][1]; B = pal[k][2]; A = palA[k]; }
          else if (ct == 0) { R = G = B = sample(x); if (trnsGrey >= 0 && bd <= 8 && (bd == 8 ? cur[x] : (cur[(x * bd) >> 3] >> (8 - bd - ((x * bd) & 7))) & ((1 << bd) - 1)) == trnsGrey) A = 0; }
          else if (ct == 4) { R = G = B = sample(x * 2); A = sample(x * 2 + 1); }
          else if (ct == 2) { R = sample(x * 3); G = sample(x * 3 + 1); B = sample(x * 3 + 2); if (bd == 8 && R == trnsR && G == trnsG && B == trnsB) A = 0; }
          else { R = sample(x * 4); G = sample(x * 4 + 1); B = sample(x * 4 + 2); A = sample(x * 4 + 3); }
          if (A < 255) { R = (R * A + 255 * (255 - A)) / 255; G = (G * A + 255 * (255 - A)) / 255; B = (B * A + 255 * (255 - A)) / 255; }
          rgb[x * 3] = R; rgb[x * 3 + 1] = G; rgb[x * 3 + 2] = B;
        }
        row(y, rgb);
        uint8_t * t = prev; prev = cur; cur = t;
        pos = -1;
        ++y;
        return true;
      };
      r.inflate();
      // the end of the stream: Adler-32 of everything inflated, big-endian, on a byte boundary
      r.bitcnt = 0;
      uint32_t ad = 0; bool adOk = false;
      if (y >= h) { int b0 = r.rawByte(), b1 = r.rawByte(), b2 = r.rawByte(), b3 = r.rawByte(); if (b3 >= 0) { ad = (uint32_t)b0 << 24 | b1 << 16 | b2 << 8 | b3; adOk = ad == ((r.a2 << 16) | r.a1); } }
      if (r.left == 0 && !r.eof) { uint8_t cb[4]; if (fread(cb, 1, 4, f) == 4 && r.be(cb) != (r.crc ^ 0xFFFFFFFF)) r.crcBad = true; }   // the last chunk's CRC
#ifdef ARDUINO
      Serial.printf("[TidyOS] PNG check: file read %s, decoding %s%s\n", r.crcBad ? "WRONG (CRC)" : "ok", adOk ? "ok" : "WRONG (Adler-32)", r.wordBad ? ", 32-bit-only memory failed its test" : "");
#endif
      std::string e = y >= h ? "" : (r.err.empty() ? "That PNG is cut short." : r.err);
      r.freeWindow(); free(buf);
      return e;
    } else fseek(f, len + 4, SEEK_CUR);
  }
}
}
