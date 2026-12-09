// Waveshare ESP32-P4-WIFI6-Touch-LCD-7B: the 7" screen as a big copy of a 128x64 OLED, plus its touch screen.
// Used by the boot menu (TidyBoot) and The Shelf, which both draw their screens with U8g2 as on the Heltecs:
// here U8G2_P4 keeps the 128x64 picture in memory (nothing goes out on I2C) and each sendBuffer() shows it
// 7 times bigger in the middle of the 1024x600 panel. TidyOS Pro has its own, full-size screen (p4_board.cpp).
// The same file is in source/TidyBoot and source/ShelfDual/ShelfV4: keep the two copies the same.
#pragma once
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include <Arduino.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <Preferences.h>
#include <string.h>
#include "esp_cache.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"

namespace p4lcd {
static const int W = 1024, H = 600, SCALE = 7, OW = 128 * SCALE, OH = 64 * SCALE, X0 = (W - OW) / 2, Y0 = (H - OH) / 2;
static const int PIN_RST = 33, PIN_BL = 32;
static const uint16_t FG = 0xE7DF, BG = 0x0861;      // pale blue-white on near black, like the OLEDs
static uint16_t * fb = nullptr;
static uint8_t last[1024];
static bool lastValid = false, blAttached = false;
static int blPct = 100;
static uint8_t gtAddr = 0;
static int gtW = W, gtH = H;
// TidyOS Pro's touch setup (3 taps) saves how the touch screen lines up with the panel; use the same
struct Cal { bool ok = false, swap = false; int x0 = 0, x1 = 1, y0 = 0, y1 = 1; };
static Cal cal;
static const int CX0 = 120, CX1 = W - 120, CY0 = 110, CY1 = H - 110;   // (its target positions)
inline void calLoad()
{
  Preferences p;
  if (!p.begin("p4board", true)) return;
  if (p.getInt("tcal", 0) == 1) {
    cal.swap = p.getInt("tsw", 0); cal.x0 = p.getInt("tx0", 0); cal.x1 = p.getInt("tx1", 1);
    cal.y0 = p.getInt("ty0", 0); cal.y1 = p.getInt("ty1", 1);
    cal.ok = cal.x1 != cal.x0 && cal.y1 != cal.y0;
  }
  p.end();
}
inline void mapRaw(int rx, int ry, int & px, int & py)
{
  if (cal.ok) {
    int a = cal.swap ? ry : rx, b = cal.swap ? rx : ry;
    px = CX0 + (a - cal.x0) * (CX1 - CX0) / (cal.x1 - cal.x0);
    py = CY0 + (b - cal.y0) * (CY1 - CY0) / (cal.y1 - cal.y0);
  } else { px = W - 1 - rx * W / gtW; py = ry * H / gtH; }   // not set up yet: the panel's usual way round
}

inline void backlight(int pct)
{
  blPct = pct;
  if (!blAttached) { blAttached = ledcAttach(PIN_BL, 5000, 10); if (blAttached) ledcOutputInvert(PIN_BL, true); }
  if (blAttached) ledcWrite(PIN_BL, (uint32_t)(1023 * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100));
}

inline bool begin()
{
  if (fb) return true;
  pinMode(PIN_RST, OUTPUT);
  digitalWrite(PIN_RST, LOW); delay(10); digitalWrite(PIN_RST, HIGH); delay(20);
  esp_ldo_channel_handle_t ldo = nullptr;
  esp_ldo_channel_config_t lc = {}; lc.chan_id = 3; lc.voltage_mv = 2500;
  if (esp_ldo_acquire_channel(&lc, &ldo) != ESP_OK) return false;
  esp_lcd_dsi_bus_config_t bc = {}; bc.bus_id = 0; bc.num_data_lanes = 2;
  bc.phy_clk_src = (mipi_dsi_phy_pllref_clock_source_t)0; bc.lane_bit_rate_mbps = 1000;
  esp_lcd_dsi_bus_handle_t bus = nullptr;
  if (esp_lcd_new_dsi_bus(&bc, &bus) != ESP_OK) return false;
  esp_lcd_dbi_io_config_t ioc = {}; ioc.virtual_channel = 0; ioc.lcd_cmd_bits = 8; ioc.lcd_param_bits = 8;
  esp_lcd_panel_io_handle_t io = nullptr;
  if (esp_lcd_new_panel_io_dbi(bus, &ioc, &io) != ESP_OK) return false;
  esp_lcd_dpi_panel_config_t pc = {};
  pc.virtual_channel = 0; pc.dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT; pc.dpi_clock_freq_mhz = 52;
  pc.pixel_format = LCD_COLOR_PIXEL_FORMAT_RGB565; pc.num_fbs = 1;
  pc.video_timing.h_size = W; pc.video_timing.v_size = H;
  pc.video_timing.hsync_pulse_width = 10; pc.video_timing.hsync_back_porch = 160; pc.video_timing.hsync_front_porch = 160;
  pc.video_timing.vsync_pulse_width = 1;  pc.video_timing.vsync_back_porch = 23;  pc.video_timing.vsync_front_porch = 12;
  esp_lcd_panel_handle_t panel = nullptr;
  if (esp_lcd_new_panel_dpi(bus, &pc, &panel) != ESP_OK) return false;
  static const uint8_t init[][2] = { { 0xB2, 0x10 }, { 0x80, 0x8B }, { 0x81, 0x78 }, { 0x82, 0x84 }, { 0x83, 0x88 },
                                     { 0x84, 0xA8 }, { 0x85, 0xE3 }, { 0x86, 0x88 } };   // EK79007, 2 lanes
  for (auto & c : init) esp_lcd_panel_io_tx_param(io, c[0], &c[1], 1);
  esp_lcd_panel_io_tx_param(io, 0x11, nullptr, 0); delay(120);                       // sleep out
  if (esp_lcd_panel_init(panel) != ESP_OK) return false;
  void * f = nullptr;
  if (esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &f) != ESP_OK || !f) return false;
  fb = (uint16_t *)f;
  for (int i = 0; i < W * H; ++i) fb[i] = 0;
  for (int y = Y0 - 6; y < Y0 + OH + 6; ++y) for (int x = X0 - 6; x < X0 + OW + 6; ++x) fb[y * W + x] = BG;
  esp_cache_msync(fb, W * H * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  backlight(blPct);
  return true;
}

// shows a U8g2 full buffer (128x64, SSD1306 page order: byte = 8 pixels down) on the panel
inline void mirror(const uint8_t * buf)
{
  if (!fb || !buf) return;
  if (lastValid && !memcmp(last, buf, 1024)) return;
  for (int page = 0; page < 8; ++page) {
    if (lastValid && !memcmp(last + page * 128, buf + page * 128, 128)) continue;
    for (int bit = 0; bit < 8; ++bit) {
      int y = page * 8 + bit;
      uint16_t * row = fb + (size_t)(Y0 + y * SCALE) * W + X0;
      for (int x = 0; x < 128; ++x) {
        uint16_t c = (buf[page * 128 + x] >> bit) & 1 ? FG : BG;
        for (int k = 0; k < SCALE; ++k) row[x * SCALE + k] = c;
      }
      for (int k = 1; k < SCALE; ++k) memcpy(row + (size_t)k * W, row, OW * 2);
      for (int k = 0; k < SCALE; ++k) esp_cache_msync(row + (size_t)k * W, OW * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }
  }
  memcpy(last, buf, 1024); lastValid = true;
}

// ---- touch (GT911 on I2C SDA 7 / SCL 8)
inline bool gtRead(uint16_t reg, uint8_t * b, int n)
{
  Wire.beginTransmission(gtAddr); Wire.write(reg >> 8); Wire.write(reg & 0xFF);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom((int)gtAddr, n) != n) return false;
  for (int i = 0; i < n; ++i) b[i] = Wire.read();
  return true;
}
inline bool touchBegin()
{
  Wire.begin(7, 8, 400000);
  // the GT911 needs ~200 ms after power-up before it answers: keep asking for up to a second, at both addresses
  for (int attempt = 0; attempt < 10; ++attempt) {
  if (attempt) delay(100); else if (millis() < 300) delay(300 - millis());
  for (uint8_t a : { (uint8_t)0x5D, (uint8_t)0x14 }) {
    gtAddr = a;
    uint8_t id[4], r[4];
    if (gtRead(0x8140, id, 4) && id[0] >= '0' && id[0] <= '9') {
      calLoad();
      if (gtRead(0x8048, r, 4)) { int w = r[0] | r[1] << 8, h = r[2] | r[3] << 8; if (w >= 100 && h >= 100 && w <= 4096 && h <= 4096) { gtW = w; gtH = h; } }
      return true;
    }
  }
  }
  gtAddr = 0;
  return false;
}
// true while a finger is down; x / y in the OLED picture's pixels (0..127, 0..63, clamped)
inline bool touch(int & x, int & y)
{
  static bool down = false;
  static int lx = 0, ly = 0;
  if (!gtAddr) return false;
  uint8_t b[6];
  if (!gtRead(0x814E, b, 6)) return down;
  if (b[0] & 0x80) {
    int n = b[0] & 0x0F;
    Wire.beginTransmission(gtAddr); Wire.write(0x81); Wire.write(0x4E); Wire.write(0); Wire.endTransmission();
    down = n > 0;
    if (down) {
      int tx, ty;
      mapRaw(b[2] | b[3] << 8, b[4] | b[5] << 8, tx, ty);
      lx = (tx - X0) / SCALE; ly = (ty - Y0) / SCALE;
      lx = lx < 0 ? 0 : lx > 127 ? 127 : lx; ly = ly < 0 ? 0 : ly > 63 ? 63 : ly;
    }
  }
  x = lx; y = ly;
  return down;
}
}  // namespace p4lcd

// U8g2 with no wires: the picture stays in memory and goes to the 7" panel
class U8G2_P4 : public U8G2 {
public:
  U8G2_P4(const u8g2_cb_t * rotation = U8G2_R0) : U8G2() {
    u8g2_Setup_ssd1306_i2c_128x64_noname_f(&u8g2, rotation, u8x8_byte_empty, u8x8_dummy_cb);
  }
  void sendBuffer() { U8G2::sendBuffer(); p4lcd::mirror(getBufferPtr()); }
  void setPowerSave(uint8_t on) { p4lcd::backlight(on ? 0 : 100); }      // screen sleep: backlight off
  void setContrast(uint8_t) {}
  void setBusClock(uint32_t) {}
};
#endif
