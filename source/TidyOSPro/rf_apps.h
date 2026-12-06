#pragma once
// ====================================================================== TidyOS Pro field tools
// (included from apps.cpp, after the Ping app)
//
//   RF Sweep       live 902-928 MHz spectrum, peak hold and a waterfall
//   Meter Traffic  how busy the band and each channel are; one-channel burst counter
//   Site Survey    GPS-tagged readings logged to the SD card, drawn as a map; KML export
//   RF Exposure    power density worked out from the readings, against the FCC limits,
//                  plus a calculator for "this transmitter at this distance"
//   GPS            the GNSS module's fix, satellites and position
//   Wi-Fi Scan     2.4 GHz networks nearby, their channels and signal
//
// How the exposure figure is worked out (RF Exposure):
//   The radio reports power at its input in dBm. Corrected for the front-end gain and any
//   attenuator, that's the power P the antenna delivered. An antenna of gain G has an effective
//   area Ae = G * lambda^2 / (4 pi) (about 135 cm^2 for 2 dBi at 915 MHz), so the power density
//   that delivered it is S = P / Ae. Summing every channel's time-averaged power gives the
//   band's average density, compared with the FCC's 0.61 mW/cm^2 (general public, 915 MHz).
//   It's an estimate: the antenna's real gain, the board's own front-end gain and how the
//   signal arrives (direction, polarisation, reflections) all move it by several dB, and the
//   receiver tops out a little below 0 dBm, so right next to a transmitter it reads low
//   (it says so). For a measurement you can sign, use a calibrated RF exposure meter.

#include "rf_engine.h"
#include <unistd.h>
#include <Preferences.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>

static const RGB888 RF_BLUE(0, 85, 170), RF_CYAN(0, 170, 170), RF_GREEN(0, 170, 0), RF_RED(170, 0, 0), RF_YEL(255, 255, 85);

// value 0..1 -> blue, cyan, green, yellow, red (the 8-colour screen shows blue/cyan/green/red)
static RGB888 rfHeat(float v)
{
  if (v < 0.2f) return RF_BLUE;
  if (v < 0.4f) return RF_CYAN;
  if (v < 0.6f) return RF_GREEN;
  if (v < 0.8f) return RF_YEL;
  return RF_RED;
}

static std::string rfStamp()
{
  time_t t = time(nullptr); struct tm tmv; localtime_r(&t, &tmv);
  char b[32]; strftime(b, sizeof(b), "%Y%m%d-%H%M%S", &tmv);
  return b;
}

static std::string rfDir()
{
  std::string d = gSDMounted ? std::string(SD_MOUNT "/rf") : dataPath("rf");
  mkdir(d.c_str(), 0777);
  return d;
}

// after an app saves a CSV: say so in its title bar ("Wi-Fi Scan - saved wifi-20261121-153000.csv"),
// so it's clear a file was made and what it's called (it stays until the next one)
static void rfSavedNote(uiFrame * f, const char * app, const std::string & path, const char * verb = "saved")
{
  size_t sl = path.rfind('/');
  std::string t = std::string(app) + "  -  " + verb + " " + (sl == std::string::npos ? path : path.substr(sl + 1));
  f->setTitle(t.c_str());
  f->repaint();
}

static bool rfNeedRadio(const char * app)
{
  if (rf::wake()) return true;
  std::string m = std::string("The 900 MHz radio isn't working: ") + rf::lastError();
  gApp->messageBox(app, m.c_str(), "OK", nullptr, nullptr, uiMessageBoxIcon::Warning);
  return false;
}

static void rfFmtFreq(char * b, size_t n, int ch) { snprintf(b, n, "%.1f MHz", rf::chFreq(ch)); }

// ---------------------------------------------------------------- spectrum + waterfall view
class SpectrumView : public uiControl {
public:
  float lo = -130, hi = -30;        // dBm range shown
  int   sel = -1;                   // clicked channel
  bool  showWf = true;
  std::function<void(int)> onPick;
  SpectrumView(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow;
    setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id == UIEVT_MOUSEBUTTONDOWN) {
      Rect r = clientRect(uiOrigin::Window);
      int x = e->params.mouse.status.X - r.X1 - 30;
      int w = r.width() - 34;
      if (x >= 0 && x < w) { sel = x * rf::NCH / w; repaint(); if (onPick) onPick(sel); }
      return;
    }
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win);
    cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    if (!rf::gSpec) return;
    int gx = r.X1 + 30, gw = r.width() - 34;
    int specH = showWf ? r.height() * 55 / 100 : r.height() - 16;
    int gy = r.Y1 + 4, gh = specH - 4;
    auto Y = [&](float dbm) { float v = (dbm - lo) / (hi - lo); v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };
    auto X = [&](int ch) { return gx + ch * (gw - 1) / (rf::NCH - 1); };
    // grid, dBm labels
    cv->setPenColor(T.face);
    for (float d = -120; d <= hi; d += 20) { int y = Y(d); cv->drawLine(gx, y, gx + gw - 1, y); }
    for (int f = 905; f <= 925; f += 5) { int x = gx + (int)((f - rf::F0) / (rf::STEP * (rf::NCH - 1)) * (gw - 1)); cv->drawLine(x, gy, x, gy + gh - 1); }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    char b[16];
    for (float d = -120; d <= hi; d += 20) { snprintf(b, sizeof(b), "%d", (int)d); cv->drawText(&FONT_std_12, r.X1 + 2, Y(d) - 6, b); }
    float avg[rf::NCH], pk[rf::NCH], hold[rf::NCH], nf;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      memcpy(avg, rf::gSpec->avg, sizeof(avg)); memcpy(pk, rf::gSpec->peak, sizeof(pk)); memcpy(hold, rf::gSpec->hold, sizeof(hold));
      nf = rf::gSpec->noiseFloor;
    }
    // noise floor and busy threshold
    cv->setPenColor(RF_GREEN);
    int ny = Y(nf); for (int x = gx; x < gx + gw; x += 4) cv->drawLine(x, ny, x + 1, ny);
    cv->setPenColor(RF_RED);
    int ty = Y(nf + rf::gSettings.threshDb); for (int x = gx; x < gx + gw; x += 6) cv->drawLine(x, ty, x + 2, ty);
    // peak hold (grey), peak (blue), average (black, 2 px)
    auto line = [&](float * v, RGB888 c, bool thick) {
      cv->setPenColor(c);
      for (int i = 1; i < rf::NCH; ++i) {
        cv->drawLine(X(i - 1), Y(v[i - 1]), X(i), Y(v[i]));
        if (thick) cv->drawLine(X(i - 1), Y(v[i - 1]) - 1, X(i), Y(v[i]) - 1);
      }
    };
    line(hold, T.face == T.win ? T.shadow : RGB888(170, 170, 170), false);
    line(pk, RF_BLUE, false);
    line(avg, T.text, true);
    if (sel >= 0) { cv->setPenColor(RF_RED); int x = X(sel); cv->drawLine(x, gy, x, gy + gh - 1); }
    // frequency labels
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    int ly = gy + gh + 1;
    for (int f = 905; f <= 925; f += 5) {
      int x = gx + (int)((f - rf::F0) / (rf::STEP * (rf::NCH - 1)) * (gw - 1));
      snprintf(b, sizeof(b), "%d", f); cv->drawText(&FONT_std_12, x - 9, ly, b);
    }
    cv->drawText(&FONT_std_12, gx + gw - 26, ly, "MHz");
    if (!showWf) return;
    // waterfall: newest at the top
    int wy = ly + 14, wh = r.Y2 - wy - 1;
    if (wh < 8) return;
    int rows = rf::WF_ROWS, rowH = imax(1, wh / rows);
    std::lock_guard<std::mutex> lk(rf::gMx);
    for (int k = 0; k < rows; ++k) {
      int row = (rf::gSpec->wfHead - 1 - k + rows * 2) % rows;
      int y = wy + k * rowH;
      if (y + rowH > r.Y2) break;
      for (int c = 0; c < rf::NCH; ++c) {
        int8_t v = rf::gSpec->wf[row][c];
        if (v == -128) continue;
        float t = (v - (nf - 3)) / 30.0f;          // 0 = at the noise floor, 1 = 30 dB above it
        if (t < 0.12f) continue;                   // quiet: leave white
        cv->setBrushColor(rfHeat(t));
        int x1 = X(c), x2 = c + 1 < rf::NCH ? X(c + 1) - 1 : gx + gw - 1;
        cv->fillRectangle(x1, y, imax(x1, x2), y + rowH - 1);
      }
    }
  }
};

// ====================================================================== RF Sweep
class RfSweepApp : public AppFrame {
public:
  static AppFrame * inst;
  SpectrumView * view;
  uiButton * runBtn;
  uiLabel * status, * status2;
  uiTextEdit * antEd, * feEd, * attEd, * thrEd;
  uint32_t lastSweeps = 0;

  RfSweepApp() : AppFrame("RF Sweep  902-928 MHz", Point(4, 4), Size(632, 452), &inst) {
    runBtn = button("Start", cx, cy, 70);
    runBtn->onClick = [this]() { toggle(); };
    button("Reset", cx + 76, cy, 60)->onClick = [this]() { rf::resetStats(); view->repaint(); };
    button("Save CSV", cx + 142, cy, 80)->onClick = [this]() { saveCsv(); };
    button("Listen", cx + 228, cy, 64)->onClick = [this]() { listenHere(); };
    auto wfb = button("Waterfall", cx + 298, cy, 84);
    wfb->onClick = [this]() { view->showWf = !view->showWf; view->repaint(); };
    label("Ant dBi", cx + 392, cy + 3, 52, 18);
    antEd = edit("", cx + 444, cy, 40);
    label("Atten dB", cx + 490, cy + 3, 58, 18);
    attEd = edit("", cx + 548, cy, 40);
    view = new SpectrumView(this, Point(cx, cy + 28), Size(618, 330));
    view->onPick = [this](int) { refresh(true); };
    status = label("", cx, cy + 362, 618, 18);
    status2 = label("", cx, cy + 380, 618, 18);
    status2->labelStyle().textFont = &FONT_std_12;
    label("Front-end dB", cx, cy + 403, 84, 18);
    feEd = edit("", cx + 86, cy + 400, 44);
    label("Busy = noise +", cx + 140, cy + 403, 96, 18);
    thrEd = edit("", cx + 236, cy + 400, 40);
    button("Apply", cx + 282, cy + 400, 60)->onClick = [this]() { applySettings(); };
    auto hint = label("Click the graph to pick a channel. Black = average, blue = peak, grey = peak hold.", cx + 350, cy + 404, 268, 18);
    hint->labelStyle().textFont = &FONT_std_12;
    showSettings();
    if (rf::mode() == rf::Mode::Off && rf::wake()) rf::setMode(rf::Mode::Sweep);
    refresh(true);
    startTimer(400);
    onTimer = [this](uiTimerHandle) { refresh(false); };
  }

  void showSettings() {
    char b[16];
    snprintf(b, sizeof(b), "%.1f", rf::gSettings.antGainDbi); antEd->setText(b);
    snprintf(b, sizeof(b), "%.1f", rf::gSettings.attenDb);    attEd->setText(b);
    snprintf(b, sizeof(b), "%.1f", rf::gSettings.frontEndDb); feEd->setText(b);
    snprintf(b, sizeof(b), "%.0f", rf::gSettings.threshDb);   thrEd->setText(b);
  }
  void applySettings() {
    rf::gSettings.antGainDbi = atof(antEd->text());
    rf::gSettings.attenDb    = atof(attEd->text());
    rf::gSettings.frontEndDb = atof(feEd->text());
    float t = atof(thrEd->text()); rf::gSettings.threshDb = t < 3 ? 3 : t > 40 ? 40 : t;
    rf::saveSettings();
    showSettings();
    antEd->repaint(); attEd->repaint(); feEd->repaint(); thrEd->repaint();
    rf::resetStats();
  }
  void toggle() {
    if (!rfNeedRadio("RF Sweep")) return;
    rf::setMode(rf::mode() == rf::Mode::Sweep ? rf::Mode::Off : rf::Mode::Sweep);
    refresh(true);
  }
  void listenHere() {
    int ch = view->sel >= 0 ? view->sel : rf::gSpec ? rf::gSpec->bandPeakCh : 64;
    if (!rfNeedRadio("RF Sweep")) return;
    rf::setMode(rf::Mode::Listen, ch);
    openMeterTraffic();
  }
  void saveCsv() {
    if (!rf::gSpec) return;
    std::string path = rfDir() + "/sweep-" + rfStamp() + ".csv";
    std::string s = "channel,freq_mhz,avg_dbm,peak_dbm,hold_dbm,busy_pct,avg_mw_per_cm2\n";
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      for (int c = 0; c < rf::NCH; ++c) {
        char b[160];
        double busy = rf::gSpec->samples[c] ? 100.0 * rf::gSpec->busy[c] / rf::gSpec->samples[c] : 0;
        double mw = rf::gSpec->samples[c] ? rf::gSpec->linSum[c] / rf::gSpec->samples[c] : 0;
        double s_ = mw > 0 ? rf::powerDensity(10 * log10(mw), rf::gSettings.antGainDbi, rf::chFreq(c)) : 0;
        snprintf(b, sizeof(b), "%d,%.1f,%.1f,%.1f,%.1f,%.2f,%.3e\n", c, rf::chFreq(c), rf::gSpec->avg[c], rf::gSpec->peak[c], rf::gSpec->hold[c], busy, s_);
        s += b;
      }
      char b[200];
      snprintf(b, sizeof(b), "# noise floor %.1f dBm, %u sweeps, antenna %.1f dBi, atten %.1f dB, front-end %.1f dB",
               rf::gSpec->noiseFloor, (unsigned)rf::gSpec->sweeps, rf::gSettings.antGainDbi, rf::gSettings.attenDb, rf::gSettings.frontEndDb);
      s += b;
      if (rf::gGnss.fix) { snprintf(b, sizeof(b), ", at %.6f,%.6f", rf::gGnss.lat, rf::gGnss.lon); s += b; }
      s += "\n";
    }
    bool ok = writeFileStr(path.c_str(), s);
    if (ok) rfSavedNote(this, "RF Sweep", path);
    gApp->messageBox("RF Sweep", ok ? ("Saved " + path + " (opens in Tidy)").c_str() : "Couldn't save the file.", "OK", nullptr, nullptr, ok ? uiMessageBoxIcon::Info : uiMessageBoxIcon::Warning);
  }
  void refresh(bool force) {
    bool on = rf::mode() == rf::Mode::Sweep;
    runBtn->setText(on ? "Stop" : "Start");
    runBtn->buttonStyle().backgroundColor = on ? T.accent : T.face;
    runBtn->buttonStyle().textColor = on ? T.accentText : T.text;
    runBtn->repaint();
    if (!rf::gSpec) { status->setText(rf::lastError()); status->repaint(); return; }
    uint32_t sw = rf::gSpec->sweeps;
    if (sw == lastSweeps && !force) return;
    lastSweeps = sw;
    view->repaint();
    char b[200], f[20];
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      rfFmtFreq(f, sizeof(f), rf::gSpec->bandPeakCh);
      snprintf(b, sizeof(b), "Noise floor %.1f dBm   Peak %.1f dBm at %s   Busy %.1f%%   %s",
               rf::gSpec->noiseFloor, rf::gSpec->bandPeak, f, rf::gSpec->occupancy * 100,
               rf::gSpec->overload ? "OVERLOAD: too strong to read - move back or add an attenuator" : "");
      status->setText(b);
      if (view->sel >= 0) {
        int c = view->sel; rfFmtFreq(f, sizeof(f), c);
        double busy = rf::gSpec->samples[c] ? 100.0 * rf::gSpec->busy[c] / rf::gSpec->samples[c] : 0;
        snprintf(b, sizeof(b), "%s (ch %d): avg %.1f, peak %.1f, hold %.1f dBm, busy %.1f%%.   %u sweeps, %u ms each%s",
                 f, c, rf::gSpec->avg[c], rf::gSpec->peak[c], rf::gSpec->hold[c], busy, (unsigned)sw, (unsigned)rf::gSpec->sweepMs,
                 rf::wake() ? "" : "   (no radio)");
      } else
        snprintf(b, sizeof(b), "%u sweeps, %u ms each (radio working %u ms), 129 channels of 200 kHz.  Readings at the antenna, corrected below.",
                 (unsigned)sw, (unsigned)rf::gSpec->sweepMs, (unsigned)rf::gSpec->workMs);
      status2->setText(b);
    }
    status->repaint(); status2->repaint();
  }
};
AppFrame * RfSweepApp::inst = nullptr;
void openRfSweep() { if (!RfSweepApp::inst) new RfSweepApp(); RfSweepApp::inst->open(); }

// ====================================================================== Meter Traffic
class BusyBars : public uiControl {
public:
  BusyBars(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    if (!rf::gSpec) return;
    int gx = r.X1 + 30, gw = r.width() - 34, gy = r.Y1 + 4, gh = r.height() - 22;
    float pct[rf::NCH], mx = 1;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      for (int c = 0; c < rf::NCH; ++c) { pct[c] = rf::gSpec->samples[c] ? 100.0f * rf::gSpec->busy[c] / rf::gSpec->samples[c] : 0; if (pct[c] > mx) mx = pct[c]; }
    }
    float top = mx <= 5 ? 5 : mx <= 10 ? 10 : mx <= 25 ? 25 : mx <= 50 ? 50 : 100;
    cv->setPenColor(T.face);
    for (int k = 1; k <= 4; ++k) { int y = gy + gh - gh * k / 4; cv->drawLine(gx, y, gx + gw - 1, y); }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    char b[16];
    for (int k = 0; k <= 4; ++k) { snprintf(b, sizeof(b), "%g%%", top * k / 4); cv->drawText(&FONT_std_12, r.X1 + 1, gy + gh - gh * k / 4 - 6, b); }
    for (int c = 0; c < rf::NCH; ++c) {
      int x1 = gx + c * gw / rf::NCH, x2 = gx + (c + 1) * gw / rf::NCH - 1;
      int h = (int)(gh * fminf(1, pct[c] / top));
      if (h <= 0) continue;
      cv->setBrushColor(rfHeat(pct[c] / top));
      cv->fillRectangle(x1, gy + gh - h, imax(x1, x2), gy + gh - 1);
    }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    for (int f = 905; f <= 925; f += 5) {
      int x = gx + (int)((f - rf::F0) / (rf::STEP * rf::NCH) * gw);
      snprintf(b, sizeof(b), "%d", f); cv->drawText(&FONT_std_12, x - 9, gy + gh + 3, b);
    }
  }
};

class TraceView : public uiControl {
public:
  TraceView(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    if (!rf::gListen) return;
    float tr[200]; int head; float nz;
    { std::lock_guard<std::mutex> lk(rf::gMx); memcpy(tr, rf::gListen->trace, sizeof(tr)); head = rf::gListen->traceHead; nz = rf::gListen->noise; }
    float lo = -130, hi = -20;
    int gx = r.X1 + 30, gw = r.width() - 34, gy = r.Y1 + 3, gh = r.height() - 6;
    auto Y = [&](float d) { float v = (d - lo) / (hi - lo); v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    char b[12];
    for (float d = -120; d <= -20; d += 25) { snprintf(b, sizeof(b), "%d", (int)d); cv->drawText(&FONT_std_12, r.X1 + 1, Y(d) - 6, b); }
    cv->setPenColor(RF_RED);
    int ty = Y(nz + rf::gSettings.threshDb); for (int x = gx; x < gx + gw; x += 6) cv->drawLine(x, ty, x + 2, ty);
    cv->setPenColor(RF_BLUE);
    int px = -1, py = 0;
    for (int i = 0; i < 200; ++i) {
      float v = tr[(head + i) % 200];
      int x = gx + i * (gw - 1) / 199, y = Y(v);
      if (px >= 0) cv->drawLine(px, py, x, y);
      px = x; py = y;
    }
  }
};

class MeterTrafficApp : public AppFrame {
public:
  static AppFrame * inst;
  BusyBars * bars;
  TraceView * trace;
  uiLabel * head, * l1, * l2, * l3;
  uiTextEdit * freqEd;
  uiButton * bandBtn, * oneBtn;
  uiListBox * list;

  MeterTrafficApp() : AppFrame("Meter Traffic", Point(10, 8), Size(620, 446), &inst) {
    bandBtn = button("Whole band", cx, cy, 100);
    bandBtn->onClick = [this]() { if (rfNeedRadio("Meter Traffic")) { rf::setMode(rf::Mode::Sweep); refresh(); } };
    oneBtn = button("One channel", cx + 106, cy, 100);
    oneBtn->onClick = [this]() { listen(); };
    label("MHz", cx + 214, cy + 3, 30, 18);
    freqEd = edit("915.0", cx + 244, cy, 60);
    freqEd->onKeyType = [this](uiKeyEventInfo const & k) { if (k.VK == VK_RETURN || k.VK == VK_KP_ENTER) listen(); };
    button("Stop", cx + 310, cy, 54)->onClick = [this]() { rf::setMode(rf::Mode::Off); refresh(); };
    button("Reset", cx + 370, cy, 56)->onClick = [this]() { rf::resetStats(); refresh(); };
    button("Save report", cx + 432, cy, 96)->onClick = [this]() { saveReport(); };
    head = label("", cx, cy + 28, 606, 18);
    bars = new BusyBars(this, Point(cx, cy + 48), Size(606, 170));
    trace = new TraceView(this, Point(cx, cy + 48), Size(606, 120));
    l1 = label("", cx, cy + 224, 606, 18);
    l2 = label("", cx, cy + 242, 606, 18);
    l3 = label("", cx, cy + 260, 606, 18);
    l1->labelStyle().textFont = l2->labelStyle().textFont = l3->labelStyle().textFont = &FONT_std_12;
    list = S(new uiListBox(this, Point(cx, cy + 282), Size(606, 124)));
    list->items().takeStrings();
    list->listBoxStyle().textFont = &FONT_8x14;
    list->listBoxStyle().itemHeight = 16;
    auto note = label("Counts energy bursts above the noise, so it works for OpenWay (hw 2/3/3.1) and Riva alike. It can't read or decode them.", cx, cy + 410, 606, 18);
    note->labelStyle().textFont = &FONT_std_12;
    if (rf::gListen && rf::mode() == rf::Mode::Listen) { char b[16]; snprintf(b, sizeof(b), "%.1f", rf::chFreq(rf::gListen->ch)); freqEd->setText(b); }
    else if (rf::mode() == rf::Mode::Off && rf::wake()) rf::setMode(rf::Mode::Sweep);
    refresh();
    startTimer(500);
    onTimer = [this](uiTimerHandle) { refresh(); };
  }

  void listen() {
    if (!rfNeedRadio("Meter Traffic")) return;
    float f = atof(freqEd->text());
    int ch = (int)lroundf((f - rf::F0) / rf::STEP);
    ch = ch < 0 ? 0 : ch >= rf::NCH ? rf::NCH - 1 : ch;
    char b[16]; snprintf(b, sizeof(b), "%.1f", rf::chFreq(ch)); freqEd->setText(b); freqEd->repaint();
    rf::setMode(rf::Mode::Listen, ch);
    refresh();
  }

  void busiest(std::vector<std::pair<float, int>> & v) {
    v.clear();
    for (int c = 0; c < rf::NCH; ++c)
      if (rf::gSpec->samples[c]) v.push_back({ 100.0f * rf::gSpec->busy[c] / rf::gSpec->samples[c], c });
    std::sort(v.begin(), v.end(), [](const std::pair<float, int> & a, const std::pair<float, int> & b) { return a.first > b.first; });
  }

  void refresh() {
    bool one = rf::mode() == rf::Mode::Listen;
    if (bars->state().visible == one) gApp->showWindow(bars, !one);
    if (trace->state().visible != one) gApp->showWindow(trace, one);
    bandBtn->buttonStyle().backgroundColor = rf::mode() == rf::Mode::Sweep ? T.accent : T.face;
    bandBtn->buttonStyle().textColor = rf::mode() == rf::Mode::Sweep ? T.accentText : T.text;
    oneBtn->buttonStyle().backgroundColor = one ? T.accent : T.face;
    oneBtn->buttonStyle().textColor = one ? T.accentText : T.text;
    bandBtn->repaint(); oneBtn->repaint();
    if (!rf::gSpec) { head->setText(rf::lastError()); head->repaint(); return; }
    char b[220];
    std::vector<std::string> rows;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      uint32_t secs = (millis() - (one ? rf::gListen->startedAt : rf::gSpec->resetAt)) / 1000;
      if (secs == 0) secs = 1;
      if (!one) {
        uint64_t bz = 0, n = 0;
        for (int c = 0; c < rf::NCH; ++c) { bz += rf::gSpec->busy[c]; n += rf::gSpec->samples[c]; }
        snprintf(b, sizeof(b), "Whole band, %u s: busy %.2f%% of the time on average.  Noise floor %.1f dBm.  %s",
                 (unsigned)secs, n ? 100.0 * bz / n : 0.0, rf::gSpec->noiseFloor, rf::mode() == rf::Mode::Off ? "(stopped)" : "");
        head->setText(b);
        std::vector<std::pair<float, int>> v; busiest(v);
        int active = 0; for (auto & p : v) if (p.first >= 1) ++active;
        snprintf(b, sizeof(b), "Channels with traffic (busy 1%% or more): %d of %d.", active, rf::NCH); l1->setText(b);
        snprintf(b, sizeof(b), "Strongest last sweep: %.1f dBm at %.1f MHz.  Peak hold anywhere: %.1f dBm.",
                 rf::gSpec->bandPeak, rf::chFreq(rf::gSpec->bandPeakCh), *std::max_element(rf::gSpec->hold, rf::gSpec->hold + rf::NCH)); l2->setText(b);
        l3->setText("Busiest channels:");
        for (int i = 0; i < (int)v.size() && i < 12; ++i) {
          int c = v[i].second;
          snprintf(b, sizeof(b), "%6.1f MHz  ch %3d   busy %5.1f%%   avg %6.1f  peak hold %6.1f dBm", rf::chFreq(c), c, v[i].first, rf::gSpec->avg[c], rf::gSpec->hold[c]);
          rows.push_back(b);
        }
      } else {
        auto & L = *rf::gListen;
        snprintf(b, sizeof(b), "%.1f MHz (ch %d), %u s: %u bursts = %.1f a minute, on the air %.2f%% of the time.",
                 rf::chFreq(L.ch), L.ch, (unsigned)secs, (unsigned)L.bursts, L.bursts * 60.0 / secs, L.busyMs * 100.0 / (secs * 1000.0));
        head->setText(b);
        snprintf(b, sizeof(b), "Noise here %.1f dBm, now %.1f dBm, busy above %.1f dBm.", L.noise, L.now, L.noise + rf::gSettings.threshDb); l1->setText(b);
        static const char * nm[8] = { "<2", "2-5", "5-10", "10-20", "20-50", "50-100", "100-250", "250+" };
        std::string h = "Burst lengths (ms):";
        for (int i = 0; i < 8; ++i) { snprintf(b, sizeof(b), "  %s: %u", nm[i], (unsigned)L.hist[i]); h += b; }
        l2->setText(h.c_str());
        l3->setText("Latest bursts:");
        for (int i = 0; i < L.recentN; ++i) {
          auto & bu = L.recent[(L.recentHead - 1 - i + 32) % 32];
          snprintf(b, sizeof(b), "%7.1f s ago   %5u ms   peak %4d dBm", (millis() - bu.atMs) / 1000.0, (unsigned)bu.lenMs, (int)bu.peakDbm);
          rows.push_back(b);
        }
      }
    }
    head->repaint(); l1->repaint(); l2->repaint(); l3->repaint();
    list->items().clear();
    for (auto & r : rows) list->items().append(r.c_str());
    list->repaint();
    (one ? (uiControl *)trace : (uiControl *)bars)->repaint();
  }

  void saveReport() {
    if (!rf::gSpec) return;
    std::string path = rfDir() + "/traffic-" + rfStamp() + ".csv";
    std::string s;
    char b[200];
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      if (rf::mode() == rf::Mode::Listen) {
        auto & L = *rf::gListen;
        uint32_t secs = imax(1, (int)((millis() - L.startedAt) / 1000));
        snprintf(b, sizeof(b), "# one channel %.1f MHz, %u s, %u bursts, %.2f%% on air, noise %.1f dBm\nago_s,len_ms,peak_dbm\n",
                 rf::chFreq(L.ch), (unsigned)secs, (unsigned)L.bursts, L.busyMs * 100.0 / (secs * 1000.0), L.noise);
        s += b;
        for (int i = 0; i < L.recentN; ++i) {
          auto & bu = L.recent[(L.recentHead - 1 - i + 32) % 32];
          snprintf(b, sizeof(b), "%.1f,%u,%d\n", (millis() - bu.atMs) / 1000.0, (unsigned)bu.lenMs, (int)bu.peakDbm); s += b;
        }
      } else {
        s = "freq_mhz,busy_pct,avg_dbm,hold_dbm\n";
        for (int c = 0; c < rf::NCH; ++c) {
          snprintf(b, sizeof(b), "%.1f,%.2f,%.1f,%.1f\n", rf::chFreq(c), rf::gSpec->samples[c] ? 100.0 * rf::gSpec->busy[c] / rf::gSpec->samples[c] : 0.0, rf::gSpec->avg[c], rf::gSpec->hold[c]);
          s += b;
        }
      }
    }
    bool ok = writeFileStr(path.c_str(), s);
    if (ok) rfSavedNote(this, "Meter Traffic", path);
    gApp->messageBox("Meter Traffic", ok ? ("Saved " + path).c_str() : "Couldn't save the file.", "OK", nullptr, nullptr, ok ? uiMessageBoxIcon::Info : uiMessageBoxIcon::Warning);
  }
};
AppFrame * MeterTrafficApp::inst = nullptr;
void openMeterTraffic() { if (!MeterTrafficApp::inst) new MeterTrafficApp(); MeterTrafficApp::inst->open(); }

// ====================================================================== Site Survey
struct SurveyPt { double lat, lon; float nf, peak, occ, sdens; uint32_t t; bool fix; int mark; };
static std::vector<SurveyPt> * s_svy = nullptr;    // in PSRAM via the default allocator
static std::string s_svyFile;
static volatile bool s_svyOn = false;
static int s_svyEvery = 5, s_svyMarks = 0;
static uint32_t s_svyLast = 0;

static float bandDensityNow()      // mW/cm^2 from the last sweep's averages (call with gMx held)
{
  double s = 0;
  for (int c = 0; c < rf::NCH; ++c) s += rf::powerDensity(rf::gSpec->avg[c], rf::gSettings.antGainDbi, rf::chFreq(c));
  return (float)s;
}

static void surveyAddPoint(int mark)
{
  if (!s_svy || !rf::gSpec) return;
  SurveyPt p;
  {
    std::lock_guard<std::mutex> lk(rf::gMx);
    p.lat = rf::gGnss.lat; p.lon = rf::gGnss.lon; p.fix = rf::gGnss.fix;
    p.nf = rf::gSpec->noiseFloor; p.peak = rf::gSpec->bandPeak; p.occ = rf::gSpec->occupancy;
    p.sdens = bandDensityNow();
  }
  p.t = time(nullptr); p.mark = mark;
  s_svy->push_back(p);
  if (!s_svyFile.empty()) {
    FILE * f = fopen(s_svyFile.c_str(), "a");
    if (f) {
      struct tm tmv; time_t tt = p.t; localtime_r(&tt, &tmv);
      char ts[24]; strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
      fprintf(f, "%s,%s,%.7f,%.7f,%d,%.1f,%.1f,%.2f,%.3e,%s\n", ts, p.fix ? "yes" : "no", p.lat, p.lon, rf::gGnss.sats,
              p.nf, p.peak, p.occ * 100, p.sdens, mark ? ("mark " + std::to_string(mark)).c_str() : "");
      fclose(f);
    }
  }
}

class SurveyMap : public uiControl {
public:
  int colorBy = 0;     // 0 noise floor, 1 busy %, 2 peak
  SurveyMap(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  float val(const SurveyPt & p) { return colorBy == 0 ? p.nf : colorBy == 1 ? p.occ * 100 : p.peak; }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    cv->setPenColor(T.text);
    if (!s_svy || s_svy->empty()) {
      cv->drawText(&FONT_std_14, r.X1 + 12, r.Y1 + 12, "No points yet. Start logging, then walk or drive the area.");
      cv->drawText(&FONT_std_12, r.X1 + 12, r.Y1 + 32, "RF Sweep keeps running while you log; each point is GPS + that moment's readings.");
      return;
    }
    double la0 = 1e9, la1 = -1e9, lo0 = 1e9, lo1 = -1e9; float v0 = 1e9, v1 = -1e9;
    for (auto & p : *s_svy) {
      if (!p.fix) continue;
      la0 = fmin(la0, p.lat); la1 = fmax(la1, p.lat); lo0 = fmin(lo0, p.lon); lo1 = fmax(lo1, p.lon);
      v0 = fminf(v0, val(p)); v1 = fmaxf(v1, val(p));
    }
    char b[96];
    if (la0 > la1) { cv->drawText(&FONT_std_14, r.X1 + 12, r.Y1 + 12, "Points logged, but no GPS fix yet - take the board outside."); return; }
    if (v1 - v0 < 1) v1 = v0 + 1;
    // keep the map square in metres
    double midLat = (la0 + la1) / 2, kx = cos(midLat * M_PI / 180);
    double spanX = fmax((lo1 - lo0) * kx, 1e-5), spanY = fmax(la1 - la0, 1e-5);
    int pad = 14, w = r.width() - pad * 2, h = r.height() - pad * 2 - 16;
    double sc = fmin(w / spanX, h / spanY);
    int ox = r.X1 + pad + (int)((w - spanX * sc) / 2), oy = r.Y1 + pad + (int)((h - spanY * sc) / 2);
    auto PX = [&](const SurveyPt & p) { return ox + (int)((p.lon - lo0) * kx * sc); };
    auto PY = [&](const SurveyPt & p) { return oy + (int)((la1 - p.lat) * sc); };
    cv->setPenColor(T.face);
    int lx = -1, ly = 0;
    for (auto & p : *s_svy) { if (!p.fix) continue; int x = PX(p), y = PY(p); if (lx >= 0) cv->drawLine(lx, ly, x, y); lx = x; ly = y; }
    for (auto & p : *s_svy) {
      if (!p.fix) continue;
      int x = PX(p), y = PY(p);
      cv->setBrushColor(rfHeat((val(p) - v0) / (v1 - v0)));
      cv->fillRectangle(x - 3, y - 3, x + 3, y + 3);
      if (p.mark) { cv->setPenColor(T.text); cv->setBrushColor(T.win); snprintf(b, sizeof(b), "%d", p.mark); cv->drawText(&FONT_std_12, x + 5, y - 6, b); }
    }
    // where we are now
    if (rf::gnssFixed()) {
      SurveyPt n; { std::lock_guard<std::mutex> lk(rf::gMx); n.lat = rf::gGnss.lat; n.lon = rf::gGnss.lon; }
      int x = PX(n), y = PY(n);
      cv->setPenColor(T.text); cv->drawRectangle(x - 6, y - 6, x + 6, y + 6); cv->drawLine(x - 9, y, x + 9, y); cv->drawLine(x, y - 9, x, y + 9);
    }
    // legend + scale
    int ly2 = r.Y2 - 16;
    const char * what = colorBy == 0 ? "noise floor dBm" : colorBy == 1 ? "busy %" : "peak dBm";
    for (int i = 0; i < 5; ++i) { cv->setBrushColor(rfHeat(i / 4.0f + 0.01f)); cv->fillRectangle(r.X1 + 8 + i * 16, ly2 + 2, r.X1 + 22 + i * 16, ly2 + 12); }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    snprintf(b, sizeof(b), "%.1f ... %.1f %s", v0, v1, what);
    cv->drawText(&FONT_std_12, r.X1 + 92, ly2 + 1, b);
    double metres = spanY * 111320.0;
    snprintf(b, sizeof(b), "map height %.0f m, %d points", metres, (int)s_svy->size());
    cv->drawText(&FONT_std_12, r.X2 - 200, ly2 + 1, b);
  }
};

class SiteSurveyApp : public AppFrame {
public:
  static AppFrame * inst;
  SurveyMap * map;
  uiButton * logBtn, * colBtn;
  uiTextEdit * everyEd;
  uiLabel * stat, * gps;
  SiteSurveyApp() : AppFrame("Site Survey", Point(8, 6), Size(624, 448), &inst) {
    logBtn = button("Start logging", cx, cy, 110);
    logBtn->onClick = [this]() { toggle(); };
    button("Mark here", cx + 116, cy, 84)->onClick = [this]() { if (s_svyOn) { surveyAddPoint(++s_svyMarks); map->repaint(); } };
    label("Every", cx + 208, cy + 3, 40, 18);
    everyEd = edit(std::to_string(s_svyEvery).c_str(), cx + 248, cy, 36);
    label("s", cx + 288, cy + 3, 12, 18);
    colBtn = button("Colour: noise", cx + 304, cy, 112);
    colBtn->onClick = [this]() { map->colorBy = (map->colorBy + 1) % 3; colBtn->setText(map->colorBy == 0 ? "Colour: noise" : map->colorBy == 1 ? "Colour: busy" : "Colour: peak"); colBtn->repaint(); map->repaint(); };
    button("Export KML", cx + 422, cy, 92)->onClick = [this]() { exportKml(); };
    button("Clear", cx + 520, cy, 90)->onClick = [this]() { if (s_svy && !s_svyOn) { s_svy->clear(); map->repaint(); } };
    gps = label("", cx, cy + 28, 610, 18);
    map = new SurveyMap(this, Point(cx, cy + 48), Size(610, 340));
    stat = label("", cx, cy + 392, 610, 18);
    stat->labelStyle().textFont = &FONT_std_12;
    auto n = label("Logs to SD:/rf/survey-*.csv (opens in Tidy). KML opens in Google Earth. Points without a GPS fix are kept but not mapped.", cx, cy + 410, 610, 18);
    n->labelStyle().textFont = &FONT_std_12;
    if (!s_svy) s_svy = new std::vector<SurveyPt>();
    refresh();
    startTimer(1000);
    onTimer = [this](uiTimerHandle) { tick(); };
  }
  void toggle() {
    if (s_svyOn) { s_svyOn = false; refresh(); return; }
    if (!rfNeedRadio("Site Survey")) return;
    if (rf::mode() != rf::Mode::Sweep) rf::setMode(rf::Mode::Sweep);
    int ev = atoi(everyEd->text()); s_svyEvery = ev < 1 ? 1 : ev > 600 ? 600 : ev;
    s_svyFile = rfDir() + "/survey-" + rfStamp() + ".csv";
    if (writeFileStr(s_svyFile.c_str(), "time,gps_fix,lat,lon,sats,noise_floor_dbm,peak_dbm,busy_pct,band_mw_per_cm2,note\n"))
      rfSavedNote(this, "Site Survey", s_svyFile, "logging to");
    s_svy->clear(); s_svyMarks = 0;
    s_svyOn = true; s_svyLast = 0;
    if (!rf::gGnss.present) gApp->messageBox("Site Survey", "No GPS module was found, so points are logged without a position.", "OK", nullptr, nullptr, uiMessageBoxIcon::Info);
    refresh();
  }
  void tick() {
    if (s_svyOn && millis() - s_svyLast >= (uint32_t)s_svyEvery * 1000) { s_svyLast = millis(); surveyAddPoint(0); map->repaint(); }
    else if (rf::gnssFixed()) map->repaint();
    refresh();
  }
  void refresh() {
    logBtn->setText(s_svyOn ? "Stop logging" : "Start logging");
    logBtn->buttonStyle().backgroundColor = s_svyOn ? T.accent : T.face;
    logBtn->buttonStyle().textColor = s_svyOn ? T.accentText : T.text;
    logBtn->repaint();
    char b[200];
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      auto & g = rf::gGnss;
      if (!g.present) snprintf(b, sizeof(b), "GPS: no module found on the GNSS header");
      else if (!g.fix) snprintf(b, sizeof(b), "GPS: searching... %d satellites in view", g.satsInView);
      else snprintf(b, sizeof(b), "GPS: %.6f, %.6f   %d sats, HDOP %.1f, %.0f m, %.0f km/h", g.lat, g.lon, g.sats, g.hdop, g.altM, g.speedKmh);
      gps->setText(b);
      if (rf::gSpec)
        snprintf(b, sizeof(b), "%s   Now: noise %.1f dBm, peak %.1f dBm, busy %.1f%%   %d points",
                 s_svyOn ? ("Logging to " + s_svyFile).c_str() : "Not logging.", rf::gSpec->noiseFloor, rf::gSpec->bandPeak, rf::gSpec->occupancy * 100, s_svy ? (int)s_svy->size() : 0);
      else snprintf(b, sizeof(b), "%s", rf::lastError());
      stat->setText(b);
    }
    gps->repaint(); stat->repaint();
  }
  void exportKml() {
    if (!s_svy || s_svy->empty()) return;
    std::string path = (s_svyFile.empty() ? rfDir() + "/survey-" + rfStamp() + ".csv" : s_svyFile);
    path = path.substr(0, path.size() - 4) + ".kml";
    float v0 = 1e9, v1 = -1e9;
    for (auto & p : *s_svy) if (p.fix) { v0 = fminf(v0, p.nf); v1 = fmaxf(v1, p.nf); }
    if (v1 - v0 < 1) v1 = v0 + 1;
    bool ok = writeFileWith(path.c_str(), [&](RSink & o) {
      o.put("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document><name>TidyOS Pro site survey</name>\n");
      static const char * col[5] = { "ffaa5500", "ffaaaa00", "ff00aa00", "ff55ffff", "ff0000aa" };   // aabbggrr
      for (int i = 0; i < 5; ++i) {
        char b[200]; snprintf(b, sizeof(b), "<Style id=\"s%d\"><IconStyle><color>%s</color><scale>0.7</scale><Icon><href>http://maps.google.com/mapfiles/kml/shapes/shaded_dot.png</href></Icon></IconStyle></Style>\n", i, col[i]);
        o.put(b);
      }
      for (auto & p : *s_svy) {
        if (!p.fix) continue;
        int k = (int)fminf(4, fmaxf(0, (p.nf - v0) / (v1 - v0) * 5));
        char b[400];
        struct tm tmv; time_t tt = p.t; localtime_r(&tt, &tmv); char ts[24]; strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
        snprintf(b, sizeof(b), "<Placemark><name>%s</name><description>%s&lt;br&gt;noise floor %.1f dBm&lt;br&gt;peak %.1f dBm&lt;br&gt;busy %.1f%%</description><styleUrl>#s%d</styleUrl><Point><coordinates>%.7f,%.7f,0</coordinates></Point></Placemark>\n",
                 p.mark ? ("Mark " + std::to_string(p.mark)).c_str() : "", ts, p.nf, p.peak, p.occ * 100, k, p.lon, p.lat);
        o.put(b);
      }
      o.put("</Document></kml>\n");
    });
    if (ok) rfSavedNote(this, "Site Survey", path);
    gApp->messageBox("Site Survey", ok ? ("Saved " + path).c_str() : "Couldn't save the KML file.", "OK", nullptr, nullptr, ok ? uiMessageBoxIcon::Info : uiMessageBoxIcon::Warning);
  }
  bool canClose() override {
    if (s_svyOn) return gApp->messageBox("Site Survey", "Stop logging and close?", "Stop", "Keep logging", nullptr, uiMessageBoxIcon::Question) == uiMessageBoxResult::Button1 ? (s_svyOn = false, true) : false;
    return true;
  }
};
AppFrame * SiteSurveyApp::inst = nullptr;
void openSiteSurvey() { if (!SiteSurveyApp::inst) new SiteSurveyApp(); SiteSurveyApp::inst->open(); }

// ====================================================================== RF Exposure
// Made for standing in a room full of meters: a live reading of how much 902-928 MHz power is around you,
// as a share of the FCC limit, a graph of it over the last minutes, the band as bars (which channels it
// comes from), the FCC's 30-minute average, and a CSV log you can keep running (minimised too).
//
// Every second it takes the sweep's running sums (rf::gSpec->linSum / samples) and works out each channel's
// average power over just that second, so nothing between two screen updates is missed. The channels' power
// densities are added up (each 200 kHz channel's time-average, summed = the band's time-average).
// It's an estimate - see the notes at the top of this file.

// a share of the limit people can read at a glance: "0.13%", or "1/1,100,000" when it's tiny
static void expoFmtShare(char * b, size_t n, double pct)
{
  if (pct <= 0) { snprintf(b, n, "0"); return; }
  if (pct >= 0.1) {
    if (pct >= 10) snprintf(b, n, "%.0f%%", pct); else if (pct >= 1) snprintf(b, n, "%.1f%%", pct); else snprintf(b, n, "%.2f%%", pct);
    return;
  }
  double r = 100.0 / pct, e = pow(10.0, floor(log10(r)) - 1);
  unsigned long long v = (unsigned long long)(llround(r / e) * e);      // two significant figures
  char d[32]; int k = 0; char t[32]; int m = snprintf(t, sizeof(t), "%llu", v);
  for (int i = 0; i < m; ++i) { d[k++] = t[i]; if ((m - 1 - i) % 3 == 0 && i < m - 1) d[k++] = ','; }
  d[k] = 0;
  snprintf(b, n, "1/%s", d);
}
static void expoFmtPct(char * b, size_t n, double pct)
{
  if (pct >= 10)       snprintf(b, n, "%.0f%%", pct);
  else if (pct >= 1)   snprintf(b, n, "%.1f%%", pct);
  else if (pct >= 0.1) snprintf(b, n, "%.2f%%", pct);
  else if (pct >= 0.001) snprintf(b, n, "%.4f%%", pct);
  else                 snprintf(b, n, "%.1e%%", pct);
}

struct ExpoData {
  static const int HIST = 1800;      // 30 min of 1-second points
  uint8_t now[HIST], avg[HIST];      // log-coded share of the limit (expoCode), 0 = no reading
  int head = 0, filled = 0;
  float band[rf::NCH];               // dBm per channel over the last second
  float noise = -120;
  int strongCh = -1;
};
// share of the FCC public limit (%) as one byte: half-dB steps from 1e-6 % (code 1) up to 100 % (code 161)
static uint8_t expoCode(double pct) { if (pct <= 0) return 0; double v = (10 * log10(pct) + 60) * 2 + 1; return v < 1 ? 1 : v > 255 ? 255 : (uint8_t)v; }
static double  expoPct(uint8_t c)   { return c ? pow(10.0, ((c - 1) / 2.0 - 60) / 10.0) : 0; }

// exposure over time: blue bars = each second, black line = the 30-minute average, red line = the limit
class ExpoChart : public uiControl {
public:
  ExpoData * d; int spanS = 600;
  ExpoChart(uiWindow * p, Point pos, Size sz, ExpoData * data) : uiControl(p, pos, sz, true, 0), d(data) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    int gx = r.X1 + 52, gw = r.width() - 56, gy = r.Y1 + 4, gh = r.height() - 20;
    // y: 0.00001 % (bottom) .. 1000 % (top), log
    const double lo = -5, hi = 3;
    auto Y = [&](double pct) { double v = pct > 0 ? (log10(pct) - lo) / (hi - lo) : 0; v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };
    static const char * lab[] = { "0.0001%", "0.01%", "1%", "100%" };
    for (int k = 0; k < 4; ++k) {
      double p = pow(10.0, -4 + 2 * k); int y = Y(p);
      cv->setPenColor(k == 3 ? RF_RED : T.face); cv->drawLine(gx, y, gx + gw - 1, y);
      cv->setPenColor(k == 3 ? RF_RED : T.text); cv->setBrushColor(T.win); cv->drawText(&FONT_std_12, r.X1 + 2, y - 6, lab[k]);
    }
    cv->setPenColor(RF_RED); cv->setBrushColor(T.win);
    cv->drawText(&FONT_std_12, gx + 4, Y(100) - 14, "FCC general-public limit");
    // time axis
    cv->setPenColor(T.text);
    char b[24];
    int ly = gy + gh + 2;
    for (int k = 0; k <= 4; ++k) {
      int x = gx + k * (gw - 1) / 4, s = spanS - k * spanS / 4;
      if (k == 4) snprintf(b, sizeof(b), "now"); else if (spanS >= 120) snprintf(b, sizeof(b), "-%d min", s / 60); else snprintf(b, sizeof(b), "-%d s", s);
      cv->drawText(&FONT_std_12, k == 4 ? x - 20 : k == 0 ? x : x - 18, ly, b);
    }
    if (!d->filled) { cv->drawText(&FONT_std_12, gx + gw / 2 - 90, gy + gh / 2, "Waiting for the first readings..."); return; }
    // one column per pixel: the highest second in it (bar), the 30-min average (line)
    int n = imin(d->filled, spanS);
    int px = -1, py = 0;
    for (int x = 0; x < gw; ++x) {
      int a = spanS - 1 - (int)((long)x * spanS / gw), bEnd = spanS - 1 - (int)((long)(x + 1) * spanS / gw);   // seconds ago
      if (bEnd < 0) bEnd = -1;
      uint8_t mx = 0, av = 0;
      for (int s = a; s > bEnd; --s) {
        if (s >= n) continue;
        int i = (d->head - 1 - s + ExpoData::HIST * 2) % ExpoData::HIST;
        if (d->now[i] > mx) mx = d->now[i];
        av = d->avg[i];
      }
      if (!mx) { px = -1; continue; }
      double p = expoPct(mx);
      cv->setPenColor(p >= 100 ? RF_RED : p >= 10 ? RF_YEL : RF_BLUE);
      cv->drawLine(gx + x, gy + gh - 1, gx + x, Y(p));
      if (av) {
        int y = Y(expoPct(av));
        cv->setPenColor(T.text);
        if (px >= 0) { cv->drawLine(px, py, gx + x, y); cv->drawLine(px, py - 1, gx + x, y - 1); }
        px = gx + x; py = y;
      }
    }
  }
};

// the band over the last second: a bar per 200 kHz channel, the strongest marked
class ExpoBand : public uiControl {
public:
  ExpoData * d;
  ExpoBand(uiWindow * p, Point pos, Size sz, ExpoData * data) : uiControl(p, pos, sz, true, 0), d(data) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    int gx = r.X1 + 52, gw = r.width() - 56, gy = r.Y1 + 4, gh = r.height() - 20;
    const float lo = -125, hi = -15;
    auto Y = [&](float dbm) { float v = (dbm - lo) / (hi - lo); v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };
    auto X = [&](int ch) { return gx + ch * gw / rf::NCH; };
    char b[16];
    for (float dB = -120; dB <= -20; dB += 25) {
      int y = Y(dB); cv->setPenColor(T.face); cv->drawLine(gx, y, gx + gw - 1, y);
      cv->setPenColor(T.text); cv->setBrushColor(T.win); snprintf(b, sizeof(b), "%d dBm", (int)dB); cv->drawText(&FONT_std_12, r.X1 + 2, y - 6, b);
    }
    for (int c = 0; c < rf::NCH; ++c) {
      float v = d->band[c];
      if (v < lo + 1) continue;
      float t = (v - (d->noise - 3)) / 40.0f;
      cv->setBrushColor(c == d->strongCh ? RF_RED : t < 0.15f ? T.face : rfHeat(t));
      int x1 = X(c), x2 = imax(x1, X(c + 1) - 2);
      cv->fillRectangle(x1, Y(v), x2, gy + gh - 1);
    }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    for (int f = 905; f <= 925; f += 5) {
      int x = gx + (int)((f - rf::F0) / (rf::STEP * rf::NCH) * gw);
      snprintf(b, sizeof(b), "%d", f); cv->drawText(&FONT_std_12, x - 9, gy + gh + 2, b);
    }
    cv->drawText(&FONT_std_12, gx + gw - 26, gy + gh + 2, "MHz");
  }
};

void openExposureCalc();

class RfExposureApp : public AppFrame {
public:
  static AppFrame * inst;
  ExpoData data;
  ExpoChart * chart; ExpoBand * bandV;
  uiButton * runBtn, * logBtn, * spanBtn;
  uiLabel * big, * side1, * side2, * verdict, * chartHdr, * st1, * st2;
  double prevLin[rf::NCH]; uint32_t prevSamp[rf::NCH]; bool havePrev = false;
  // each channel's latest 1-second mean (mW): a sweep takes longer than a second, so in any one second some channels
  // weren't visited; they count with their last reading instead of as nothing (which read about a quarter low)
  double lastMw[rf::NCH];
  // 30-minute average: 30 one-minute buckets of summed density, plus this minute's
  double minSum[30] = {0}; int minN[30] = {0}; int minHead = 0; double curSum = 0; int curN = 0;
  double sesSum = 0; uint32_t sesN = 0; double sesPeak = 0; bool sesOverload = false; uint32_t sesStart = 0;
  FILE * logF = nullptr; std::string logPath; int logLines = 0;

  RfExposureApp() : AppFrame("RF Exposure  902-928 MHz (estimate)", Point(4, 4), Size(632, 452), &inst) {
    runBtn = button("Stop", cx, cy, 64);
    runBtn->onClick = [this]() { toggle(); };
    button("Reset", cx + 70, cy, 60)->onClick = [this]() { resetAll(); };
    logBtn = button("Log to CSV", cx + 136, cy, 100);
    logBtn->onClick = [this]() { toggleLog(); };
    spanBtn = button("10 min", cx + 242, cy, 64);
    spanBtn->onClick = [this]() { cycleSpan(); };
    button("Calculator", cx + 312, cy, 86)->onClick = []() { openExposureCalc(); };
    auto hint = label("Hold it at chest height, away from you.", cx + 406, cy + 5, 212, 16);
    hint->labelStyle().textFont = &FONT_std_12;
    big = label("", cx, cy + 28, 330, 30);
    big->labelStyle().textFont = &FONT_std_22;
    side1 = label("", cx + 336, cy + 28, 282, 16); side1->labelStyle().textFont = &FONT_std_12;
    side2 = label("", cx + 336, cy + 44, 282, 16); side2->labelStyle().textFont = &FONT_std_12;
    verdict = label("", cx, cy + 62, 618, 18);
    chartHdr = label("", cx, cy + 82, 618, 16); chartHdr->labelStyle().textFont = &FONT_std_12;
    chart = new ExpoChart(this, Point(cx, cy + 98), Size(618, 156), &data);
    auto h2 = label("The band over the last second: a bar per 200 kHz channel (red = strongest). Tall bars = meters sending.", cx, cy + 258, 618, 16);
    h2->labelStyle().textFont = &FONT_std_12;
    bandV = new ExpoBand(this, Point(cx, cy + 274), Size(618, 104), &data);
    st1 = label("", cx, cy + 382, 618, 16); st1->labelStyle().textFont = &FONT_std_12;
    st2 = label("", cx, cy + 398, 618, 16); st2->labelStyle().textFont = &FONT_std_12;
    for (auto & v : data.band) v = -130;
    for (auto & v : lastMw) v = 0;
    sesStart = millis();
    // this app needs the sweep: take the radio if it's idle or on the Coms mesh (not from Meter Traffic)
    if ((rf::mode() == rf::Mode::Off || rf::mode() == rf::Mode::Mesh) && rf::wake()) rf::setMode(rf::Mode::Sweep);
    showHdr();
    tick();
    startTimer(1000);
    onTimer = [this](uiTimerHandle) { tick(); };
  }
  void onClosing() override { stopLog(); }

  void toggle() {
    if (!rfNeedRadio("RF Exposure")) return;
    rf::setMode(rf::mode() == rf::Mode::Sweep ? rf::Mode::Off : rf::Mode::Sweep);
    havePrev = false;
    showButtons();
  }
  void resetAll() {
    memset(data.now, 0, sizeof(data.now)); memset(data.avg, 0, sizeof(data.avg)); data.head = data.filled = 0;
    memset(minSum, 0, sizeof(minSum)); memset(minN, 0, sizeof(minN)); minHead = 0; curSum = 0; curN = 0;
    sesSum = 0; sesN = 0; sesPeak = 0; sesOverload = false; sesStart = millis(); havePrev = false;
    for (auto & v : lastMw) v = 0;
    chart->repaint();
  }
  void cycleSpan() {
    chart->spanS = chart->spanS == 120 ? 600 : chart->spanS == 600 ? 1800 : 120;
    spanBtn->setText(chart->spanS == 120 ? "2 min" : chart->spanS == 600 ? "10 min" : "30 min");
    spanBtn->repaint(); showHdr(); chart->repaint();
  }
  void showHdr() {
    char b[200];
    snprintf(b, sizeof(b), "Exposure, last %s: blue = each second (yellow over 10%%), black = the FCC 30-minute average. Log scale: each line is 100x.",
             chart->spanS == 120 ? "2 minutes" : chart->spanS == 600 ? "10 minutes" : "30 minutes");
    chartHdr->setText(b); chartHdr->repaint();
  }
  void showButtons() {
    bool on = rf::mode() == rf::Mode::Sweep;
    runBtn->setText(on ? "Stop" : "Start");
    runBtn->buttonStyle().backgroundColor = on ? T.accent : T.face;
    runBtn->buttonStyle().textColor = on ? T.accentText : T.text;
    runBtn->repaint();
    logBtn->setText(logF ? "Stop log" : "Log to CSV");
    logBtn->buttonStyle().backgroundColor = logF ? RF_RED : T.face;
    logBtn->buttonStyle().textColor = logF ? RGB888(255, 255, 255) : T.text;
    logBtn->repaint();
  }
  void toggleLog() {
    if (logF) { std::string p = logPath; stopLog(); rfSavedNote(this, "RF Exposure", p); showButtons(); return; }
    logPath = rfDir() + "/exposure-" + rfStamp() + ".csv";
    logF = fopen(logPath.c_str(), "w");
    if (!logF) { gApp->messageBox("RF Exposure", "Couldn't make the log file.", "OK", nullptr, nullptr, uiMessageBoxIcon::Warning); return; }
    fprintf(logF, "# RF exposure log, 902-928 MHz, one line a second. Antenna %.1f dBi, attenuator %.1f dB, front-end %.1f dB. Estimate, not a calibrated meter.\n",
            rf::gSettings.antGainDbi, rf::gSettings.attenDb, rf::gSettings.frontEndDb);
    fprintf(logF, "time,seconds,mw_per_cm2,pct_public_limit,avg30_pct,strongest_mhz,strongest_dbm,noise_dbm,overload\n");
    logLines = 0;
    rfSavedNote(this, "RF Exposure", logPath, "logging to");
    showButtons();
  }
  void stopLog() { if (logF) { fclose(logF); logF = nullptr; } }

  void tick() {
    showButtons();
    if (!rf::gSpec) { big->setText("No radio"); big->repaint(); verdict->setText(rf::lastError()); verdict->repaint(); return; }
    if (rf::mode() != rf::Mode::Sweep) {
      havePrev = false;
      verdict->setText(rf::mode() == rf::Mode::Listen ? "The radio is on one channel (Meter Traffic). Press Start to measure the whole band again."
                                                       : "Stopped. Press Start to measure.");
      verdict->labelStyle().textColor = T.text; verdict->repaint();
      return;
    }
    double lin[rf::NCH]; uint32_t sm[rf::NCH]; bool over; float nf;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      memcpy(lin, rf::gSpec->linSum, sizeof(lin)); memcpy(sm, rf::gSpec->samples, sizeof(sm));
      over = rf::gSpec->overload; nf = rf::gSpec->noiseFloor;
    }
    bool restart = !havePrev;
    for (int c = 0; c < rf::NCH && !restart; ++c) if (sm[c] < prevSamp[c]) restart = true;   // reset in RF Sweep
    if (restart) { memcpy(prevLin, lin, sizeof(lin)); memcpy(prevSamp, sm, sizeof(sm)); havePrev = true; return; }
    double S = 0, strongMw = 0; int strongCh = -1, got = 0, known = 0;
    for (int c = 0; c < rf::NCH; ++c) {
      uint32_t n = sm[c] - prevSamp[c];
      if (n) { double mw = (lin[c] - prevLin[c]) / n; if (mw > 0) { lastMw[c] = mw; ++got; } }
      double mw = lastMw[c];                       // this second's reading, or the channel's last one
      if (mw <= 0) { data.band[c] = -130; continue; }
      ++known;
      float dbm = 10 * log10(mw);
      data.band[c] = dbm;
      S += rf::powerDensity(dbm, rf::gSettings.antGainDbi, rf::chFreq(c));
      if (mw > strongMw) { strongMw = mw; strongCh = c; }
    }
    if (known < rf::NCH) { memcpy(prevLin, lin, sizeof(lin)); memcpy(prevSamp, sm, sizeof(sm)); return; }   // the first sweep isn't round yet
    memcpy(prevLin, lin, sizeof(lin)); memcpy(prevSamp, sm, sizeof(sm));
    if (!got) return;                                   // the sweep hasn't been round yet
    data.noise = nf; data.strongCh = strongCh;
    double lim = rf::fccGeneral(915), pct = S / lim * 100;
    // 30-minute average
    curSum += S; ++curN;
    if (curN >= 60) { minHead = (minHead + 1) % 30; minSum[minHead] = curSum; minN[minHead] = curN; curSum = 0; curN = 0; }
    double tot = curSum; int totN = curN;
    for (int k = 0; k < 30; ++k) { tot += minSum[k]; totN += minN[k]; }
    double avg30 = totN ? tot / totN : 0, avgPct = avg30 / lim * 100;
    sesSum += S; ++sesN; if (S > sesPeak) sesPeak = S; if (over) sesOverload = true;
    data.now[data.head] = expoCode(pct); data.avg[data.head] = expoCode(avgPct);
    data.head = (data.head + 1) % ExpoData::HIST; if (data.filled < ExpoData::HIST) ++data.filled;
    // the readout
    char b[220], p1[24], p2[24];
    expoFmtPct(p1, sizeof(p1), pct);
    expoFmtShare(p1, sizeof(p1), pct);
    snprintf(b, sizeof(b), "Now %s of the limit", p1); big->setText(b);
    big->labelStyle().textColor = pct >= 100 ? RF_RED : T.text;
    expoFmtShare(p1, sizeof(p1), avgPct);
    unsigned mins = totN / 60;
    snprintf(b, sizeof(b), "FCC 30-min average: %s of the limit (%u %s so far)", p1, mins ? mins : (unsigned)totN, mins ? "min" : "s"); side1->setText(b);
    expoFmtShare(p1, sizeof(p1), sesN ? sesSum / sesN / lim * 100 : 0); expoFmtShare(p2, sizeof(p2), sesPeak / lim * 100);
    unsigned ses = (millis() - sesStart) / 1000;
    snprintf(b, sizeof(b), "Since Reset (%u:%02u): average %s, worst second %s", ses / 60, ses % 60, p1, p2); side2->setText(b);
    const char * v = avgPct < 1 ? "Far below the FCC general-public limit." :
                     avgPct < 10 ? "Below the FCC general-public limit." :
                     avgPct < 50 ? "A noticeable share of the FCC general-public limit." :
                                   "Getting close to the FCC general-public limit: check with a calibrated meter.";
    snprintf(b, sizeof(b), "%s%s", v, sesOverload ? "  OVERLOAD seen: a meter was too close to read - real values are HIGHER." : "");
    verdict->setText(b);
    verdict->labelStyle().textColor = sesOverload || avgPct >= 50 ? RF_RED : avgPct < 10 ? RF_GREEN : T.text;
    double strongS = strongCh >= 0 ? rf::powerDensity(data.band[strongCh], rf::gSettings.antGainDbi, rf::chFreq(strongCh)) : 0;
    expoFmtPct(p1, sizeof(p1), pct);
    snprintf(b, sizeof(b), "Strongest: %.1f MHz at %.0f dBm (%.0f%% of what you get).  Now %s = %.2e uW/cm2, %.3f V/m.  Noise %.0f dBm.",
             strongCh >= 0 ? rf::chFreq(strongCh) : 0.0f, strongCh >= 0 ? data.band[strongCh] : -130.0f, S > 0 ? strongS / S * 100 : 0, p1, S * 1000, sqrt(S * 10 * 377), nf);
    st1->setText(b);
    snprintf(b, sizeof(b), "Antenna %.1f dBi, attenuator %.0f dB, front end %.0f dB (set in RF Sweep). Limit at 915 MHz: %.2f mW/cm2 public, %.2f occupational.",
             rf::gSettings.antGainDbi, rf::gSettings.attenDb, rf::gSettings.frontEndDb, lim, rf::fccOccupational(915));
    st2->setText(b);
    if (logF) {
      time_t t = time(nullptr); struct tm tmv; localtime_r(&t, &tmv); char ts[24]; strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
      fprintf(logF, "%s,%u,%.4e,%.4e,%.4e,%.1f,%.1f,%.1f,%d\n", ts, ses, S, pct, avgPct,
              strongCh >= 0 ? rf::chFreq(strongCh) : 0.0f, strongCh >= 0 ? data.band[strongCh] : -130.0f, nf, over ? 1 : 0);
      fflush(logF);                                // every line: a copy taken while it logs still has everything
      if (++logLines % 5 == 0) fsync(fileno(logF));
    }
    big->repaint(); side1->repaint(); side2->repaint(); verdict->repaint(); st1->repaint(); st2->repaint();
    chart->repaint(); bandV->repaint();
  }
};
AppFrame * RfExposureApp::inst = nullptr;
void openRfExposure() { if (!RfExposureApp::inst) new RfExposureApp(); RfExposureApp::inst->open(); }

// the old "one transmitter at a distance" calculator, now its own small window
class ExposureCalcApp : public AppFrame {
public:
  static AppFrame * inst;
  uiTextEdit * pwEd, * dutyEd, * gEd, * distEd, * nEd;
  uiLabel * calc, * calc2;
  ExposureCalcApp() : AppFrame("Exposure calculator", nextPos(560, 200), Size(560, 200), &inst) {
    auto h2 = label("One transmitter (or several alike) at a distance, far-field formula", cx, cy, 540, 18);
    h2->labelStyle().textFont = &FONT_std_14;
    label("Power W", cx, cy + 27, 60, 18);     pwEd = edit("1", cx + 60, cy + 24, 44);
    label("Duty %", cx + 112, cy + 27, 48, 18); dutyEd = edit("2", cx + 160, cy + 24, 40);
    label("Gain dBi", cx + 208, cy + 27, 56, 18); gEd = edit("2", cx + 264, cy + 24, 36);
    label("Distance m", cx + 306, cy + 27, 72, 18); distEd = edit("1", cx + 378, cy + 24, 40);
    label("How many", cx + 424, cy + 27, 60, 18); nEd = edit("1", cx + 486, cy + 24, 40);
    button("Work it out", cx, cy + 52, 100)->onClick = [this]() { work(); };
    calc = label("", cx + 108, cy + 55, 432, 18);
    calc2 = label("", cx, cy + 80, 540, 36);
    calc2->labelStyle().textFont = &FONT_std_12;
    auto n = label("S = P x G / (4 pi r^2). Limits (FCC 47 CFR 1.1310, 915 MHz): 0.61 mW/cm2 public, 3.05 occupational, averaged 30 min.", cx, cy + 122, 540, 32);
    n->labelStyle().textFont = &FONT_std_12;
    work();
  }
  void work() {
    float pw = atof(pwEd->text()), duty = atof(dutyEd->text()), g = atof(gEd->text()), d = atof(distEd->text());
    int n = atoi(nEd->text()); if (n < 1) n = 1;
    if (d < 0.05f) d = 0.05f;
    double peak = pw * 1000.0 * pow(10.0, g / 10.0) / (4 * M_PI * pow(d * 100.0, 2));
    double avg = peak * duty / 100.0 * n;
    double lim = rf::fccGeneral(915);
    char b[200];
    snprintf(b, sizeof(b), "%.4f mW/cm^2 average = %.2f%% of the public limit", avg, avg / lim * 100);
    calc->setText(b);
    snprintf(b, sizeof(b), "While one is sending: %.4f mW/cm^2 (%.1f%% of the limit). %s",
             peak, peak / lim * 100, d < 0.2f ? "Closer than 20 cm the simple formula overstates it (near field)." : "");
    calc2->setText(b);
    calc->repaint(); calc2->repaint();
  }
};
AppFrame * ExposureCalcApp::inst = nullptr;
void openExposureCalc() { if (!ExposureCalcApp::inst) new ExposureCalcApp(); ExposureCalcApp::inst->open(); }

// ====================================================================== Band Watch (900 MHz activity monitor)
// Two windows that work together:
//   Band Watch   how busy the whole 902-928 MHz band has been: a history graph (share of the time something was
//                on the air, plus the strongest signal) going back up to 24 hours, and a "where in the band"
//                history underneath (time down, frequency across, colour = how strong).
//   Band Hits    every signal it picked up: its frequency, how strong it was (dBm, a bar, and how far above the
//                noise), how wide and when - newest first, or the busiest frequencies. Click one, then Listen.
// It uses the same sweep as RF Sweep / RF Exposure (they can run at the same time). The sweep notes every run of
// channels that beat noise + threshold (rf::Hit); Band Watch reads those once a second. Keep it open (minimised
// is fine) and it keeps recording; closing Band Watch ends the recording.
struct BandPt { uint16_t occ; int8_t peak; uint8_t hits; };          // a second: occ in 0.01 %, peak dBm (-128 none)
struct BandMinPt { uint16_t occ; int8_t peak; uint8_t pad; uint16_t hits; };   // a minute
struct BandRow { uint32_t epoch, ms; uint8_t ch, width; int8_t peak, noise; };
struct BandChan { uint32_t count, lastEpoch, lastMs; int8_t best; };

struct BandData {
  int SEC = 900, MINS = 1440, HROWS = 60, RECENT = 200;      // smaller without PSRAM (the V3)
  BandPt * sec = nullptr; int secHead = 0, secN = 0;
  BandMinPt * mins = nullptr; int minHead = 0, minN = 0;
  uint32_t curOcc = 0; int curN = 0; int8_t curPeak = -128; uint32_t curHits = 0;
  int8_t * heat = nullptr; int heatHead = 0, heatN = 0; int8_t heatCur[rf::NCH]; int rowS = 10, rowAge = 0;
  BandRow * recent = nullptr; int recHead = 0, recN = 0;
  BandChan chan[rf::NCH];
  uint32_t total = 0, startMs = 0, lastSeq = 0; bool seqInit = false;
  float noise = -120, occNow = 0; int perMin = 0; uint32_t minuteHits[60] = {0}; int mhHead = 0;
  int lastCh = -1; uint32_t lastSeenMs = 0;
  FILE * log = nullptr; std::string logPath;

  static void * grab(size_t n) { void * p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM); return p ? p : calloc(1, n); }
  bool alloc() {
    if (!psramFound()) { SEC = 300; MINS = 360; HROWS = 24; RECENT = 60; }
    sec = (BandPt *)grab(sizeof(BandPt) * SEC); mins = (BandMinPt *)grab(sizeof(BandMinPt) * MINS);
    heat = (int8_t *)grab(HROWS * rf::NCH); recent = (BandRow *)grab(sizeof(BandRow) * RECENT);
    clear();
    return sec && mins && heat && recent;
  }
  void release() { if (log) { fclose(log); log = nullptr; } free(sec); free(mins); free(heat); free(recent); sec = nullptr; mins = nullptr; heat = nullptr; recent = nullptr; }
  void clearHeat() { if (heat) memset(heat, -128, HROWS * rf::NCH); memset(heatCur, -128, sizeof(heatCur)); heatHead = heatN = 0; rowAge = 0; }
  void clear() {
    secHead = secN = minHead = minN = 0; curOcc = 0; curN = 0; curPeak = -128; curHits = 0;
    clearHeat(); recHead = recN = 0; total = 0; startMs = millis(); perMin = 0; memset(minuteHits, 0, sizeof(minuteHits)); mhHead = 0;
    for (auto & c : chan) { c.count = 0; c.lastEpoch = c.lastMs = 0; c.best = -128; }
    lastCh = -1; occNow = 0;
  }
  int8_t heatAt(int k, int c) const { return heat[((heatHead - 1 - k + HROWS * 2) % HROWS) * rf::NCH + c]; }   // k rows back
  const BandRow & rec(int k) const { return recent[(recHead - 1 - k + RECENT * 2) % RECENT]; }              // k back
};
static BandData * s_band = nullptr;

static void bandFmtTime(char * b, size_t n, uint32_t epoch, uint32_t ms)
{
  if (epoch) { time_t t = epoch; struct tm tmv; localtime_r(&t, &tmv); strftime(b, n, "%H:%M:%S", &tmv); return; }
  uint32_t s = (millis() - ms) / 1000;
  if (s < 60) snprintf(b, n, "%us ago", (unsigned)s); else snprintf(b, n, "%um ago", (unsigned)(s / 60));
}
static void bandBar(Canvas * cv, int x, int y, int w, int h, float dbm)
{
  float v = (dbm + 125) / 100.0f; v = v < 0 ? 0 : v > 1 ? 1 : v;
  cv->setPenColor(T.shadow); cv->setBrushColor(T.win); cv->drawRectangle(x, y, x + w - 1, y + h - 1);
  int segs = 10, sw = (w - 2) / segs;
  for (int i = 0; i < segs; ++i) {
    if ((i + 0.5f) / segs > v) break;
    cv->setBrushColor(rfHeat((float)i / (segs - 1)));
    cv->fillRectangle(x + 1 + i * sw, y + 1, x + i * sw + sw - 1, y + h - 2);
  }
}

// activity over time: bars = share of the time the band was busy (log scale), black line = strongest signal (dBm)
class BandChart : public uiControl {
public:
  int spanS = 900;
  BandChart(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    BandData * d = s_band; if (!d || !d->sec) return;
    int gx = r.X1 + 40, gw = r.width() - 40 - 34, gy = r.Y1 + 3, gh = r.height() - 17;
    auto Yo = [&](float pct) { float v = pct > 0 ? (log10f(pct) + 2) / 4 : 0; v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };  // 0.01 .. 100 %
    auto Yd = [&](float dbm) { float v = (dbm + 125) / 100; v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };       // -125 .. -25 dBm
    char b[24];
    static const char * pl[] = { "0.1%", "1%", "10%", "100%" };
    for (int k = 0; k < 4; ++k) {
      int y = Yo(powf(10, k - 1)); cv->setPenColor(T.face); cv->drawLine(gx, y, gx + gw - 1, y);
      cv->setPenColor(T.text); cv->setBrushColor(T.win); cv->drawText(&FONT_std_12, r.X1 + 2, y - 6, pl[k]);
    }
    for (int dB = -120; dB <= -40; dB += 40) { snprintf(b, sizeof(b), "%d", dB); cv->drawText(&FONT_std_12, gx + gw + 3, Yd(dB) - 6, b); }
    bool bySec = spanS <= d->SEC;                 // (the V3 keeps 5 minutes of seconds: longer spans go by the minute)
    int unit = bySec ? 1 : 60, n = spanS / unit, have = bySec ? d->secN : d->minN;
    // time axis
    for (int k = 0; k <= 4; ++k) {
      int x = gx + k * (gw - 1) / 4, s = spanS - k * spanS / 4;
      if (k == 4) snprintf(b, sizeof(b), "now");
      else if (s >= 7200) snprintf(b, sizeof(b), "-%dh", s / 3600);
      else if (s >= 120) snprintf(b, sizeof(b), "-%dm", s / 60);
      else snprintf(b, sizeof(b), "-%ds", s);
      cv->drawText(&FONT_std_12, k == 4 ? x - 18 : k == 0 ? x : x - 12, gy + gh + 2, b);
    }
    if (!have) { cv->drawText(&FONT_std_12, gx + gw / 2 - 120, gy + gh / 2 - 6, bySec ? "Listening... the first second is on its way." : "A bar a minute here: the first one comes after a minute."); return; }
    int px = -1, py = 0;
    for (int x = 0; x < gw; ++x) {
      int a = n - 1 - (int)((long)x * n / gw), bEnd = n - 1 - (int)((long)(x + 1) * n / gw);
      if (bEnd < -1) bEnd = -1;
      uint16_t occ = 0; int8_t pk = -128; bool any = false;
      for (int k = a; k > bEnd; --k) {
        if (k >= have || k < 0) continue;
        any = true;
        if (bySec) { const BandPt & p = d->sec[(d->secHead - 1 - k + d->SEC * 2) % d->SEC]; if (p.occ > occ) occ = p.occ; if (p.peak > pk) pk = p.peak; }
        else { const BandMinPt & p = d->mins[(d->minHead - 1 - k + d->MINS * 2) % d->MINS]; if (p.occ > occ) occ = p.occ; if (p.peak > pk) pk = p.peak; }
      }
      if (!any) { px = -1; continue; }
      float pct = occ / 100.0f;
      if (occ) {
        float t = (log10f(pct) + 2) / 4;
        cv->setPenColor(rfHeat(t < 0 ? 0 : t));
        cv->drawLine(gx + x, gy + gh - 1, gx + x, Yo(pct));
      }
      if (pk > -128) {
        int y = Yd(pk);
        cv->setPenColor(T.text);
        if (px >= 0 && gx + x - px <= 3) cv->drawLine(px, py, gx + x, y); else cv->drawLine(gx + x, y, gx + x, y);
        px = gx + x; py = y;
      } else px = -1;
    }
  }
};

// where in the band, over time: a row per 10 s / 1 min / 5 min (newest on top), a column per 200 kHz channel
class BandHeat : public uiControl {
public:
  int sel = -1;
  std::function<void(int)> onPick;
  BandHeat(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id == UIEVT_MOUSEBUTTONDOWN) {
      Rect r = clientRect(uiOrigin::Window);
      int x = e->params.mouse.status.X - r.X1 - 40, w = r.width() - 40 - 34;
      if (x >= 0 && x < w) { sel = x * rf::NCH / w; repaint(); if (onPick) onPick(sel); }
      return;
    }
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    BandData * d = s_band; if (!d || !d->heat) return;
    int gx = r.X1 + 40, gw = r.width() - 40 - 34, gy = r.Y1 + 2, gh = r.height() - 16;
    auto X = [&](int ch) { return gx + ch * gw / rf::NCH; };
    int rows = d->HROWS + 1, rowH = imax(1, gh / rows);
    rows = imin(rows, gh / rowH);
    char b[24];
    // the left: how long ago each band of rows is
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    cv->drawText(&FONT_std_12, r.X1 + 2, gy, "now");
    for (int k = 15; k < rows; k += 15) {
      int s = k * d->rowS;
      if (s >= 60) snprintf(b, sizeof(b), "-%dm", s / 60); else snprintf(b, sizeof(b), "-%ds", s);
      int y = gy + k * rowH; cv->drawText(&FONT_std_12, r.X1 + 2, y - 6, b);
      cv->setPenColor(T.face); cv->drawLine(gx, y, gx + gw - 1, y); cv->setPenColor(T.text);
    }
    float nz = d->noise;
    for (int k = 0; k < rows; ++k) {
      int y = gy + k * rowH;
      if (k > d->heatN) break;
      for (int c = 0; c < rf::NCH; ++c) {
        int8_t v = k == 0 ? d->heatCur[c] : d->heatAt(k - 1, c);
        if (v == -128) continue;
        float t = (v - nz) / 50.0f;                // 0 = at the noise floor, 1 = 50 dB above it
        cv->setBrushColor(rfHeat(t < 0 ? 0 : t));
        int x1 = X(c), x2 = imax(x1, X(c + 1) - 1);
        cv->fillRectangle(x1, y, x2, y + rowH - 1);
      }
    }
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    for (int f = 905; f <= 925; f += 5) { int x = gx + (int)((f - rf::F0) / (rf::STEP * rf::NCH) * gw); snprintf(b, sizeof(b), "%d", f); cv->drawText(&FONT_std_12, x - 9, gy + gh + 2, b); }
    cv->drawText(&FONT_std_12, gx + gw + 3, gy + gh + 2, "MHz");
    if (sel >= 0) { cv->setPenColor(RF_RED); int x = (X(sel) + X(sel + 1)) / 2; cv->drawLine(x, gy, x, gy + gh - 1); }
  }
};

void openBandHits();
void bandHitsRefresh();
void bandHitsClose();

class BandWatchApp : public AppFrame {
public:
  static AppFrame * inst;
  BandChart * chart; BandHeat * heatV;
  uiButton * runBtn, * spanBtn, * rowBtn;
  uiLabel * big, * hdr1, * hdr2, * st;
  double prevBusy = 0, prevSamp = 0; bool havePrev = false;
  rf::Hit got[rf::HIT_RING];       // the hits picked up this second (here, not on the UI task's stack)

  BandWatchApp() : AppFrame("Band Watch  902-928 MHz activity", Point(4, 2), Size(632, 274), &inst) {
    s_band = new BandData();
    if (!s_band->alloc()) { s_band->release(); delete s_band; s_band = nullptr; }
    runBtn = button("Stop", cx, cy, 56);
    runBtn->onClick = [this]() { toggle(); };
    button("Reset", cx + 60, cy, 52)->onClick = [this]() { if (s_band) s_band->clear(); havePrev = false; repaintAll(); };
    spanBtn = button("15 min", cx + 116, cy, 60);
    spanBtn->onClick = [this]() { cycleSpan(); };
    rowBtn = button("Rows 10 s", cx + 180, cy, 76);
    rowBtn->onClick = [this]() { cycleRows(); };
    button("Signals window", cx + 260, cy, 112)->onClick = []() { openBandHits(); };
    button("Listen", cx + 376, cy, 56)->onClick = [this]() { listen(); };
    st = label("", cx + 438, cy + 4, 180, 16); st->labelStyle().textFont = &FONT_std_12;
    big = label("", cx, cy + 26, 618, 18); big->labelStyle().textFont = &FONT_std_14;
    hdr1 = label("", cx, cy + 46, 618, 14); hdr1->labelStyle().textFont = &FONT_std_12;
    chart = new BandChart(this, Point(cx, cy + 60), Size(618, 80));
    hdr2 = label("", cx, cy + 142, 618, 14); hdr2->labelStyle().textFont = &FONT_std_12;
    heatV = new BandHeat(this, Point(cx, cy + 156), Size(618, imax(50, 274 - cy - 156 - 6)));
    heatV->onPick = [this](int ch) { char b[48]; snprintf(b, sizeof(b), "%.1f MHz picked: Listen", rf::chFreq(ch)); st->setText(b); st->repaint(); };
    if (!s_band) { big->setText("Not enough memory for Band Watch - close an app and try again."); return; }
    showHdrs();
    if ((rf::mode() == rf::Mode::Off || rf::mode() == rf::Mode::Mesh) && rf::wake()) rf::setMode(rf::Mode::Sweep);
    tick();
    startTimer(1000);
    onTimer = [this](uiTimerHandle) { tick(); };
    openBandHits();
  }
  void onClosing() override {
    bandHitsClose();
    if (s_band) { s_band->release(); delete s_band; s_band = nullptr; }
  }
  void repaintAll() { chart->repaint(); heatV->repaint(); bandHitsRefresh(); }
  void toggle() {
    if (!rfNeedRadio("Band Watch")) return;
    rf::setMode(rf::mode() == rf::Mode::Sweep ? rf::Mode::Off : rf::Mode::Sweep);
    havePrev = false; showButtons();
  }
  void listen() {
    int ch = heatV->sel >= 0 ? heatV->sel : s_band && s_band->lastCh >= 0 ? s_band->lastCh : 64;
    if (!rfNeedRadio("Band Watch")) return;
    rf::setMode(rf::Mode::Listen, ch);
    openMeterTraffic();
  }
  void cycleSpan() {
    static const int sp[] = { 120, 900, 3600, 6 * 3600, 24 * 3600 };
    static const char * nm[] = { "2 min", "15 min", "1 hour", "6 hours", "24 hours" };
    int i = 0; while (i < 5 && sp[i] != chart->spanS) ++i;
    i = (i + 1) % 5;
    if (s_band && !psramFound() && sp[i] > 6 * 3600) i = 0;          // the V3 keeps 6 hours
    chart->spanS = sp[i]; spanBtn->setText(nm[i]); spanBtn->repaint(); showHdrs(); chart->repaint();
  }
  void cycleRows() {
    if (!s_band) return;
    s_band->rowS = s_band->rowS == 10 ? 60 : s_band->rowS == 60 ? 300 : 10;
    s_band->clearHeat();
    rowBtn->setText(s_band->rowS == 10 ? "Rows 10 s" : s_band->rowS == 60 ? "Rows 1 min" : "Rows 5 min");
    rowBtn->repaint(); showHdrs(); heatV->repaint();
  }
  void showHdrs() {
    char b[200];
    const char * sp = chart->spanS == 120 ? "2 minutes" : chart->spanS == 900 ? "15 minutes" : chart->spanS == 3600 ? "hour" : chart->spanS == 21600 ? "6 hours" : "24 hours";
    snprintf(b, sizeof(b), "Whole band, last %s: bars = share of the time something was sending (left), black = strongest signal, dBm (right)", sp);
    hdr1->setText(b); hdr1->repaint();
    if (s_band) {
      int s = s_band->rowS * s_band->HROWS; char all[16];
      if (s >= 3600) snprintf(all, sizeof(all), "%d hour%s", s / 3600, s >= 7200 ? "s" : ""); else snprintf(all, sizeof(all), "%d min", s / 60);
      snprintf(b, sizeof(b), "Where in the band: a row per %s, newest on top (%s in all). Blue = faint, red = strong. Click a column to pick it.",
               s_band->rowS == 10 ? "10 s" : s_band->rowS == 60 ? "minute" : "5 minutes", all);
      hdr2->setText(b); hdr2->repaint();
    }
  }
  void showButtons() {
    bool on = rf::mode() == rf::Mode::Sweep;
    runBtn->setText(on ? "Stop" : "Start");
    runBtn->buttonStyle().backgroundColor = on ? T.accent : T.face;
    runBtn->buttonStyle().textColor = on ? T.accentText : T.text;
    runBtn->repaint();
  }
  void tick() {
    showButtons();
    BandData * d = s_band;
    if (!d) return;
    if (!rf::gSpec) { big->setText(rf::lastError()); big->repaint(); return; }
    bool sweeping = rf::mode() == rf::Mode::Sweep;
    double busy = 0, samp = 0; float nf; uint32_t seq;
    int ng = 0;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      for (int c = 0; c < rf::NCH; ++c) { busy += rf::gSpec->busy[c]; samp += rf::gSpec->samples[c]; }
      nf = rf::gSpec->noiseFloor; seq = rf::gSpec->hitSeq;
      if (!d->seqInit) { d->lastSeq = seq; d->seqInit = true; }
      if (seq - d->lastSeq > (uint32_t)rf::HIT_RING) d->lastSeq = seq - rf::HIT_RING;   // fell behind: keep what's still there
      for (; d->lastSeq != seq; ++d->lastSeq) got[ng++] = rf::gSpec->hits[d->lastSeq % rf::HIT_RING];
    }
    if (!sweeping) {
      havePrev = false;
      big->setText(rf::mode() == rf::Mode::Listen ? "The radio is listening to one channel (Meter Traffic). Press Start to watch the whole band again."
                                                  : "Stopped. Press Start to watch the band.");
      big->repaint();
      return;
    }
    if (!havePrev || samp < prevSamp) { prevBusy = busy; prevSamp = samp; havePrev = true; return; }
    double dS = samp - prevSamp, dB = busy - prevBusy;
    prevBusy = busy; prevSamp = samp;
    if (dS <= 0) return;                                  // no sweep finished this second
    d->noise = nf;
    float occ = (float)(dB / dS);                          // share of samples above noise + threshold
    d->occNow = occ;
    int8_t pk = -128;
    for (int i = 0; i < ng; ++i) {
      const rf::Hit & h = got[i];
      if (h.peakDbm > pk) pk = h.peakDbm;
      BandRow & r = d->recent[d->recHead]; r.epoch = h.epoch; r.ms = h.atMs; r.ch = h.ch; r.width = h.width; r.peak = h.peakDbm; r.noise = h.noiseDbm;
      d->recHead = (d->recHead + 1) % d->RECENT; if (d->recN < d->RECENT) d->recN++;
      BandChan & c = d->chan[h.ch]; c.count++; c.lastEpoch = h.epoch; c.lastMs = h.atMs; if (h.peakDbm > c.best) c.best = h.peakDbm;
      for (int k = h.lo; k < h.lo + h.width && k < rf::NCH; ++k) if (h.peakDbm > d->heatCur[k]) d->heatCur[k] = h.peakDbm;
      d->lastCh = h.ch; d->lastSeenMs = h.atMs; d->total++;
      if (d->log) {
        char ts[24]; bandFmtTime(ts, sizeof(ts), h.epoch, h.atMs);
        fprintf(d->log, "%s,%.1f,%d,%d,%d,%d\n", ts, rf::chFreq(h.ch), h.peakDbm, h.peakDbm - h.noiseDbm, h.width * 200, h.noiseDbm);
      }
    }
    if (d->log && ng) fflush(d->log);
    // this second
    BandPt & p = d->sec[d->secHead];
    p.occ = (uint16_t)fminf(10000, occ * 10000 + 0.5f); p.peak = pk; p.hits = (uint8_t)imin(255, ng);
    d->secHead = (d->secHead + 1) % d->SEC; if (d->secN < d->SEC) d->secN++;
    // signals in the last minute
    d->minuteHits[d->mhHead] = ng; d->mhHead = (d->mhHead + 1) % 60;
    d->perMin = 0; for (auto v : d->minuteHits) d->perMin += v;
    // this minute
    d->curOcc += p.occ; d->curN++; if (pk > d->curPeak) d->curPeak = pk; d->curHits += ng;
    if (d->curN >= 60) {
      BandMinPt & m = d->mins[d->minHead];
      m.occ = (uint16_t)(d->curOcc / d->curN); m.peak = d->curPeak; m.hits = (uint16_t)imin(65535, (int)d->curHits);
      d->minHead = (d->minHead + 1) % d->MINS; if (d->minN < d->MINS) d->minN++;
      d->curOcc = 0; d->curN = 0; d->curPeak = -128; d->curHits = 0;
    }
    // the "where in the band" row
    if (++d->rowAge >= d->rowS) {
      memcpy(d->heat + d->heatHead * rf::NCH, d->heatCur, rf::NCH);
      d->heatHead = (d->heatHead + 1) % d->HROWS; if (d->heatN < d->HROWS) d->heatN++;
      memset(d->heatCur, -128, sizeof(d->heatCur)); d->rowAge = 0;
    }
    // readout
    char b[220], f[24];
    if (d->recN) {
      const BandRow & r = d->rec(0);
      snprintf(f, sizeof(f), "%.1f MHz, %d dBm", rf::chFreq(r.ch), r.peak);
    } else snprintf(f, sizeof(f), "nothing yet");
    float pct = occ * 100; char pc[16];
    if (pct <= 0) snprintf(pc, sizeof(pc), "0%%"); else if (pct < 0.1f) snprintf(pc, sizeof(pc), "<0.1%%"); else snprintf(pc, sizeof(pc), pct >= 10 ? "%.0f%%" : "%.1f%%", pct);
    snprintf(b, sizeof(b), "Busy now %s    %d signals/min    Last: %s    Noise %.0f dBm", pc, d->perMin, f, nf);
    big->setText(b); big->repaint();
    unsigned up = (millis() - d->startMs) / 1000;
    snprintf(b, sizeof(b), "%u signals in %u:%02u:%02u", (unsigned)d->total, up / 3600, (up / 60) % 60, up % 60);
    if (heatV->sel < 0) { st->setText(b); st->repaint(); }
    chart->repaint(); heatV->repaint();
    if (ng || d->recN == 0) bandHitsRefresh();
  }
};
AppFrame * BandWatchApp::inst = nullptr;
void openBandWatch() { if (!BandWatchApp::inst) new BandWatchApp(); BandWatchApp::inst->open(); }

// the signals: a big readout of the latest (or the picked one), then a row each
class HitsView : public uiControl {
public:
  bool busiest = false;
  int sel = -1;                    // channel picked
  int first = 0;                   // scrolled down by
  std::function<void(int)> onPick;
  static const int TOP = 30, RH = 13;
  HitsView(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  int rowsFit() { return (clientRect(uiOrigin::Window).height() - TOP - RH - 2) / RH; }
  // the busiest channels, most heard first
  int busiestList(uint8_t * out, int max) {
    BandData * d = s_band; int n = 0;
    for (int c = 0; c < rf::NCH; ++c) if (d->chan[c].count) out[n++] = c;
    std::sort(out, out + n, [d](uint8_t a, uint8_t b) { return d->chan[a].count != d->chan[b].count ? d->chan[a].count > d->chan[b].count : d->chan[a].best > d->chan[b].best; });
    return imin(n, max);
  }
  int count() { BandData * d = s_band; if (!d) return 0; if (!busiest) return d->recN; uint8_t l[rf::NCH]; return busiestList(l, rf::NCH); }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id == UIEVT_MOUSEBUTTONDOWN && s_band) {
      Rect r = clientRect(uiOrigin::Window);
      int y = e->params.mouse.status.Y - r.Y1 - TOP - RH, i = y >= 0 ? y / RH + first : -1;
      if (i < 0) return;
      if (busiest) { uint8_t l[rf::NCH]; int n = busiestList(l, rf::NCH); if (i < n) sel = l[i]; }
      else if (i < s_band->recN) sel = s_band->rec(i).ch;
      repaint(); if (onPick) onPick(sel);
      return;
    }
    if (e->id == UIEVT_MOUSEWHEEL) { scroll(e->params.mouse.status.wheelDelta < 0 ? 3 : -3); return; }
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    BandData * d = s_band;
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    if (!d) { cv->drawText(&FONT_std_14, r.X1 + 8, r.Y1 + 8, "Band Watch is closed: open it to pick up signals."); return; }
    char b[96], t[24];
    // the big readout
    int ch = -1, pk = -128, nz = -120, w = 1; uint32_t ep = 0, ms = 0;
    if (sel >= 0 && d->chan[sel].count) {
      ch = sel; pk = d->chan[sel].best; ep = d->chan[sel].lastEpoch; ms = d->chan[sel].lastMs; nz = (int)d->noise;
      for (int k = 0; k < d->recN; ++k) if (d->rec(k).ch == sel) { w = d->rec(k).width; nz = d->rec(k).noise; break; }
    } else if (d->recN) { const BandRow & x = d->rec(0); ch = x.ch; pk = x.peak; ep = x.epoch; ms = x.ms; nz = x.noise; w = x.width; }
    if (ch >= 0) {
      snprintf(b, sizeof(b), "%.3f MHz", rf::chFreq(ch));
      cv->drawText(&FONT_std_22, r.X1 + 6, r.Y1 + 4, b);
      snprintf(b, sizeof(b), "%d dBm", pk);
      cv->setPenColor(pk >= -60 ? RF_RED : T.text);
      cv->drawText(&FONT_std_22, r.X1 + 156, r.Y1 + 4, b);
      bandBar(cv, r.X1 + 250, r.Y1 + 8, 132, 16, pk);
      cv->setPenColor(T.text);
      bandFmtTime(t, sizeof(t), ep, ms);
      snprintf(b, sizeof(b), "+%d dB over noise, %d kHz wide", pk - nz, w * 200);
      cv->drawText(&FONT_std_12, r.X1 + 392, r.Y1 + 2, b);
      if (sel >= 0 && ch == sel) snprintf(b, sizeof(b), "best of %u, last heard %s", (unsigned)d->chan[sel].count, t); else snprintf(b, sizeof(b), "heard %s", t);
      cv->drawText(&FONT_std_12, r.X1 + 392, r.Y1 + 15, b);
    } else cv->drawText(&FONT_std_14, r.X1 + 8, r.Y1 + 8, "Nothing picked up yet: anything louder than the noise shows here.");
    // headings
    int y = r.Y1 + TOP;
    cv->setPenColor(T.shadow); cv->drawLine(r.X1, y - 2, r.X2, y - 2);
    cv->setPenColor(T.text);
    static const int C[] = { 6, 70, 160, 220, 350, 440, 520 };
    if (!busiest) {
      const char * h[] = { "Time", "Frequency", "dBm", "Strength", "Over noise", "Width", "" };
      for (int i = 0; i < 6; ++i) cv->drawText(&FONT_std_12, r.X1 + C[i], y, h[i]);
    } else {
      const char * h[] = { "Frequency", "Times", "Best", "Strength", "Last heard", "Share", "" };
      for (int i = 0; i < 6; ++i) cv->drawText(&FONT_std_12, r.X1 + C[i], y, h[i]);
    }
    y += RH;
    int fit = rowsFit(), n = count();
    if (first > imax(0, n - fit)) first = imax(0, n - fit);
    uint8_t l[rf::NCH]; int nb = busiest ? busiestList(l, rf::NCH) : 0;
    for (int i = first; i < n && i < first + fit; ++i, y += RH) {
      int c, p, over = 0, wd = 1; uint32_t e2, m2, cnt = 0;
      if (!busiest) { const BandRow & x = d->rec(i); c = x.ch; p = x.peak; over = x.peak - x.noise; wd = x.width; e2 = x.epoch; m2 = x.ms; }
      else { if (i >= nb) break; c = l[i]; p = d->chan[c].best; e2 = d->chan[c].lastEpoch; m2 = d->chan[c].lastMs; cnt = d->chan[c].count; }
      if (c == sel) { cv->setBrushColor(T.face); cv->fillRectangle(r.X1 + 1, y, r.X2 - 1, y + RH - 1); }
      cv->setPenColor(T.text); cv->setBrushColor(c == sel ? T.face : T.win);
      bandFmtTime(t, sizeof(t), e2, m2);
      if (!busiest) {
        cv->drawText(&FONT_std_12, r.X1 + C[0], y, t);
        snprintf(b, sizeof(b), "%.1f MHz", rf::chFreq(c)); cv->drawText(&FONT_std_12, r.X1 + C[1], y, b);
        snprintf(b, sizeof(b), "%d", p); cv->drawText(&FONT_std_12, r.X1 + C[2], y, b);
        bandBar(cv, r.X1 + C[3], y + 2, 110, RH - 3, p);
        cv->setPenColor(T.text); cv->setBrushColor(c == sel ? T.face : T.win);
        snprintf(b, sizeof(b), "+%d dB", over); cv->drawText(&FONT_std_12, r.X1 + C[4], y, b);
        snprintf(b, sizeof(b), "%d kHz", wd * 200); cv->drawText(&FONT_std_12, r.X1 + C[5], y, b);
      } else {
        snprintf(b, sizeof(b), "%.1f MHz", rf::chFreq(c)); cv->drawText(&FONT_std_12, r.X1 + C[0], y, b);
        snprintf(b, sizeof(b), "%u", (unsigned)cnt); cv->drawText(&FONT_std_12, r.X1 + C[1], y, b);
        snprintf(b, sizeof(b), "%d dBm", p); cv->drawText(&FONT_std_12, r.X1 + C[2], y, b);
        bandBar(cv, r.X1 + C[3], y + 2, 110, RH - 3, p);
        cv->setPenColor(T.text); cv->setBrushColor(c == sel ? T.face : T.win);
        cv->drawText(&FONT_std_12, r.X1 + C[4], y, t);
        snprintf(b, sizeof(b), "%.1f%%", d->total ? 100.0 * cnt / d->total : 0.0); cv->drawText(&FONT_std_12, r.X1 + C[5], y, b);
      }
    }
    if (n > fit) {                                          // where the list is scrolled to
      int sy = r.Y1 + TOP + RH, sh = r.Y2 - sy - 1, th = imax(6, sh * fit / n), ty = sy + (sh - th) * first / imax(1, n - fit);
      cv->setBrushColor(T.face); cv->fillRectangle(r.X2 - 6, sy, r.X2 - 2, r.Y2 - 1);
      cv->setBrushColor(T.shadow); cv->fillRectangle(r.X2 - 6, ty, r.X2 - 2, ty + th);
    }
  }
  void scroll(int by) { first = imax(0, first + by); repaint(); }
};

class BandHitsApp : public AppFrame {
public:
  static AppFrame * inst;
  HitsView * view; uiButton * modeBtn, * logBtn; uiLabel * info;
  BandHitsApp() : AppFrame("Band Hits  - signals picked up", Point(4, 278), Size(632, 180), &inst) {
    modeBtn = button("Busiest", cx, cy, 64);
    modeBtn->onClick = [this]() { view->busiest = !view->busiest; view->first = 0; modeBtn->setText(view->busiest ? "Newest" : "Busiest"); modeBtn->repaint(); refresh(); };
    button("Listen", cx + 68, cy, 56)->onClick = [this]() { listen(); };
    button("Up", cx + 128, cy, 34)->onClick = [this]() { view->scroll(-view->rowsFit()); };
    button("Down", cx + 166, cy, 46)->onClick = [this]() { view->scroll(view->rowsFit()); };
    button("Save CSV", cx + 216, cy, 72)->onClick = [this]() { saveCsv(); };
    logBtn = button("Log", cx + 292, cy, 44);
    logBtn->onClick = [this]() { toggleLog(); };
    button("Clear", cx + 340, cy, 48)->onClick = [this]() { clearHits(); };
    info = label("", cx + 394, cy + 4, 224, 16); info->labelStyle().textFont = &FONT_std_12;
    view = new HitsView(this, Point(cx, cy + 26), Size(618, imax(60, 180 - cy - 26 - 6)));
    view->onPick = [this](int) { showInfo(); };
    refresh();
  }
  void refresh() { showButtons(); showInfo(); view->repaint(); }
  void showButtons() {
    bool lg = s_band && s_band->log;
    logBtn->setText(lg ? "Stop" : "Log");
    logBtn->buttonStyle().backgroundColor = lg ? RF_RED : T.face;
    logBtn->buttonStyle().textColor = lg ? RGB888(255, 255, 255) : T.text;
    logBtn->repaint();
  }
  void showInfo() {
    char b[80];
    if (!s_band) snprintf(b, sizeof(b), "Band Watch isn't running");
    else if (view->sel >= 0) snprintf(b, sizeof(b), "%.1f MHz picked: Listen to hear it", rf::chFreq(view->sel));
    else { int f = 0; for (auto & c : s_band->chan) if (c.count) ++f; snprintf(b, sizeof(b), "%u signals on %d frequencies", (unsigned)s_band->total, f); }
    info->setText(b); info->repaint();
  }
  void listen() {
    int ch = view->sel >= 0 ? view->sel : s_band && s_band->lastCh >= 0 ? s_band->lastCh : -1;
    if (ch < 0) { gApp->messageBox("Band Hits", "Nothing picked up yet to listen to.", "OK", nullptr, nullptr, uiMessageBoxIcon::Info); return; }
    if (!rfNeedRadio("Band Hits")) return;
    rf::setMode(rf::Mode::Listen, ch);
    openMeterTraffic();
  }
  void clearHits() {
    if (!s_band) return;
    s_band->recHead = s_band->recN = 0; s_band->total = 0; s_band->lastCh = -1;
    for (auto & c : s_band->chan) { c.count = 0; c.best = -128; c.lastEpoch = c.lastMs = 0; }
    view->sel = -1; view->first = 0; refresh();
  }
  void toggleLog() {
    if (!s_band) return;
    if (s_band->log) { fclose(s_band->log); s_band->log = nullptr; rfSavedNote(this, "Band Hits", s_band->logPath); showButtons(); return; }
    s_band->logPath = rfDir() + "/bandhits-" + rfStamp() + ".csv";
    s_band->log = fopen(s_band->logPath.c_str(), "w");
    if (!s_band->log) { gApp->messageBox("Band Hits", "Couldn't make the log file.", "OK", nullptr, nullptr, uiMessageBoxIcon::Warning); return; }
    fprintf(s_band->log, "time,freq_mhz,peak_dbm,over_noise_db,width_khz,noise_dbm\n");
    fflush(s_band->log);
    rfSavedNote(this, "Band Hits", s_band->logPath, "logging every signal to");
    showButtons();
  }
  void saveCsv() {
    BandData * d = s_band; if (!d) return;
    std::string path = rfDir() + "/bandwatch-" + rfStamp() + ".csv";
    FILE * f = fopen(path.c_str(), "w");
    if (!f) { gApp->messageBox("Band Hits", "Couldn't save the file.", "OK", nullptr, nullptr, uiMessageBoxIcon::Warning); return; }
    fprintf(f, "# Band Watch: busiest frequencies, %u signals\nfreq_mhz,times_heard,best_dbm,share_pct\n", (unsigned)d->total);
    for (int c = 0; c < rf::NCH; ++c) if (d->chan[c].count) fprintf(f, "%.1f,%u,%d,%.2f\n", rf::chFreq(c), (unsigned)d->chan[c].count, d->chan[c].best, d->total ? 100.0 * d->chan[c].count / d->total : 0.0);
    fprintf(f, "\n# newest signals first\ntime,freq_mhz,peak_dbm,over_noise_db,width_khz,noise_dbm\n");
    char t[24];
    for (int k = 0; k < d->recN; ++k) { const BandRow & x = d->rec(k); bandFmtTime(t, sizeof(t), x.epoch, x.ms); fprintf(f, "%s,%.1f,%d,%d,%d,%d\n", t, rf::chFreq(x.ch), x.peak, x.peak - x.noise, x.width * 200, x.noise); }
    fprintf(f, "\n# band activity, one line a minute (oldest first)\nminutes_ago,busy_pct,strongest_dbm,signals\n");
    for (int k = d->minN - 1; k >= 0; --k) { const BandMinPt & m = d->mins[(d->minHead - 1 - k + d->MINS * 2) % d->MINS]; fprintf(f, "%d,%.2f,%d,%u\n", k + 1, m.occ / 100.0, m.peak, (unsigned)m.hits); }
    bool ok = fclose(f) == 0;
    if (ok) rfSavedNote(this, "Band Hits", path);
    gApp->messageBox("Band Hits", ok ? ("Saved " + path + " (opens in Tidy)").c_str() : "Couldn't save the file.", "OK", nullptr, nullptr, ok ? uiMessageBoxIcon::Info : uiMessageBoxIcon::Warning);
  }
};
AppFrame * BandHitsApp::inst = nullptr;
void openBandHits() { if (!BandHitsApp::inst) new BandHitsApp(); BandHitsApp::inst->open(); }
void bandHitsRefresh() { if (BandHitsApp::inst) ((BandHitsApp *)BandHitsApp::inst)->refresh(); }
void bandHitsClose() { if (BandHitsApp::inst) { uiEvent e(BandHitsApp::inst, UIEVT_CLOSE); gApp->postEvent(&e); } }

// ====================================================================== Test Signal (900 MHz test transmitter)
// Sends short LoRa test packets so another board can check what it hears, or listens for them on this board.
//   Send     one frequency, hopping around the band, or stepping up it; 500 or 125 kHz wide; low / medium / high
//            power; a packet every 0.25 - 5 s. Stops by itself after 10 minutes. On the other board: Band Watch,
//            RF Sweep or Meter Traffic show it as a signal, and Test Signal > Hear decodes it.
//   Hear     listens on the same frequency and width and counts the packets: heard / missed (from their numbers),
//            signal strength and SNR of each, with a graph - a range and antenna test between two boards.
class TestRssiChart : public uiControl {
public:
  TestRssiChart(uiWindow * p, Point pos, Size sz) : uiControl(p, pos, sz, true, 0) {
    windowStyle().borderSize = 1; windowStyle().borderColor = T.shadow; windowStyle().activeBorderColor = T.shadow; setFocusIndex(-1);
  }
  void processEvent(uiEvent * e) override {
    uiControl::processEvent(e);
    if (e->id != UIEVT_PAINT) return;
    Rect r = clientRect(uiOrigin::Window);
    beginPaint(e, r);
    auto cv = canvas();
    cv->setBrushColor(T.win); cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2);
    int gx = r.X1 + 34, gw = r.width() - 38, gy = r.Y1 + 4, gh = r.height() - 8;
    auto Y = [&](float dbm) { float v = (dbm + 130) / 100; v = v < 0 ? 0 : v > 1 ? 1 : v; return gy + gh - 1 - (int)(v * (gh - 1)); };   // -130 .. -30
    char b[16];
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    for (int d = -120; d <= -40; d += 40) {
      int y = Y(d); cv->setPenColor(T.face); cv->drawLine(gx, y, gx + gw - 1, y);
      cv->setPenColor(T.text); snprintf(b, sizeof(b), "%d", d); cv->drawText(&FONT_std_12, r.X1 + 2, y - 6, b);
    }
    rf::TestPkt p[60]; int n;
    { std::lock_guard<std::mutex> lk(rf::gMx); n = rf::gTest.recentN; for (int k = 0; k < n; ++k) p[k] = rf::gTest.recent[(rf::gTest.recentHead - n + k + 60) % 60]; }
    if (!n) { cv->drawText(&FONT_std_12, gx + 8, gy + gh / 2 - 6, "Each packet heard shows here: signal strength (dBm), oldest left."); return; }
    int bw = imax(2, gw / 60);
    for (int k = 0; k < n; ++k) {
      int x = gx + k * bw, y = Y(p[k].rssi);
      float t = (p[k].rssi + 125) / 100.0f;
      cv->setBrushColor(rfHeat(t < 0 ? 0 : t > 1 ? 1 : t));
      cv->fillRectangle(x, y, x + bw - 2, gy + gh - 1);
      if (k && p[k].seq > p[k - 1].seq + 1) { cv->setPenColor(RF_RED); cv->drawLine(x - 1, gy, x - 1, gy + gh - 1); }   // missed packets before this one
    }
  }
};

class TestSignalApp : public AppFrame {
public:
  static AppFrame * inst;
  uiButton * sendTab, * hearTab, * goBtn, * freqBtn[4], * bwBtn, * patBtn, * pwrBtn, * evBtn, * stepBtn;
  uiLabel * freqL, * big, * line2, * line3, * note, * patL, * pwrL, * evL, * stepL;
  TestRssiChart * chart;
  bool hearing = false;
  uint32_t startedAt = 0;
  static const uint32_t SEND_LIMIT_MS = 10 * 60 * 1000;

  TestSignalApp() : AppFrame("Test Signal  900 MHz", nextPos(460, 330), Size(460, 330), &inst) {
    sendTab = button("Send", cx, cy, 70);
    sendTab->onClick = [this]() { setTab(false); };
    hearTab = button("Hear", cx + 74, cy, 70);
    hearTab->onClick = [this]() { setTab(true); };
    goBtn = button("Start", cx + 360, cy, 82);
    goBtn->onClick = [this]() { startStop(); };
    int y = cy + 32;
    label("Frequency", cx, y + 4, 80, 16);
    static const int steps[4] = { -10, -1, 1, 10 };
    static const char * st[4] = { "<<", "<", ">", ">>" };
    for (int i = 0; i < 4; ++i) {
      freqBtn[i] = button(st[i], cx + 84 + i * 36 + (i >= 2 ? 104 : 0), y, 32);
      int d = steps[i]; freqBtn[i]->onClick = [this, d]() { nudge(d); };
    }
    freqL = label("", cx + 160, y + 2, 100, 18); freqL->labelStyle().textFont = &FONT_std_14;
    bwBtn = button("", cx + 340, y, 102);
    bwBtn->onClick = [this]() { rf::gTestCfg.bwKHz = rf::gTestCfg.bwKHz == 500 ? 125 : 500; changed(); };
    y += 28;
    patL = label("Pattern", cx, y + 4, 80, 16);
    patBtn = button("", cx + 84, y, 170);
    patBtn->onClick = [this]() { rf::gTestCfg.pattern = (rf::gTestCfg.pattern + 1) % 4; changed(); };
    stepL = label("Step", cx + 262, y + 4, 40, 16);
    stepBtn = button("", cx + 304, y, 70);
    stepBtn->onClick = [this]() { int & s = rf::gTestCfg.stepCh; s = s == 1 ? 4 : s == 4 ? 10 : 1; changed(); };
    y += 28;
    pwrL = label("Power", cx, y + 4, 80, 16);
    pwrBtn = button("", cx + 84, y, 170);
    pwrBtn->onClick = [this]() { cyclePower(); };
    evL = label("Every", cx + 262, y + 4, 40, 16);
    evBtn = button("", cx + 304, y, 70);
    evBtn->onClick = [this]() { static const int ev[] = { 250, 500, 1000, 2000, 5000 }; int i = 0; while (i < 5 && ev[i] != rf::gTestCfg.everyMs) ++i; rf::gTestCfg.everyMs = ev[(i + 1) % 5]; changed(); };
    y += 34;
    big = label("", cx, y, 440, 22); big->labelStyle().textFont = &FONT_std_18;
    line2 = label("", cx, y + 24, 440, 16); line2->labelStyle().textFont = &FONT_std_12;
    line3 = label("", cx, y + 40, 440, 16); line3->labelStyle().textFont = &FONT_std_12;
    chart = new TestRssiChart(this, Point(cx, y + 60), Size(440, 70));
    note = label("", cx, y + 134, 440, 30); note->labelStyle().textFont = &FONT_std_12;
    static bool first = true;
    if (first) { rf::gTestCfg.outDbm = rf::testOutMin(); first = false; }   // starts on Low
    setTab(false);
    startTimer(500);
    onTimer = [this](uiTimerHandle) { tick(); };
  }
  void onClosing() override {
    if (rf::mode() == rf::Mode::TestTx || rf::mode() == rf::Mode::TestRx) rf::setMode(rf::Mode::Off);
  }
  bool running() { return rf::mode() == (hearing ? rf::Mode::TestRx : rf::Mode::TestTx); }
  void setTab(bool h) {
    if (running()) rf::setMode(rf::Mode::Off);       // switching sides stops the other one
    hearing = h;
    for (auto bt : { sendTab, hearTab }) { bool on = (bt == hearTab) == h; bt->buttonStyle().backgroundColor = on ? T.accent : T.face; bt->buttonStyle().textColor = on ? T.accentText : T.text; bt->repaint(); }
    for (auto c : std::initializer_list<uiWindow *>{ patBtn, pwrBtn, evBtn, patL, pwrL, evL }) gApp->showWindow(c, !h);
    showStep();
    gApp->showWindow(chart, h);
    note->setText(h ? "Set the same frequency and width as the board that's sending (on one frequency).\nMissed packets show as red lines in the graph."
                    : "Another board hears it in Band Watch, RF Sweep, Meter Traffic, or Test Signal > Hear.\nSending stops by itself after 10 minutes.");
    rf::testChanged();
    showSettings(); tick();
  }
  void changed() { rf::testChanged(); showSettings(); }
  void nudge(int d) { rf::gTestCfg.ch = (rf::gTestCfg.ch + d + rf::NCH) % rf::NCH; changed(); }
  void cyclePower() {
    int lo = rf::testOutMin(), hi = rf::testOutMax(), mid = (lo + hi) / 2;
    int & o = rf::gTestCfg.outDbm;
    o = o < mid ? mid : o < hi ? hi : lo;
    changed();
  }
  void showSettings() {
    char b[64];
    snprintf(b, sizeof(b), "%.1f MHz", rf::chFreq(rf::gTestCfg.ch)); freqL->setText(b); freqL->repaint();
    bwBtn->setText(rf::gTestCfg.bwKHz == 500 ? "500 kHz wide" : "125 kHz wide"); bwBtn->repaint();
    static const char * pn[4] = { "One frequency", "Hop around the band", "Step up the band", "Up and down the band" };
    patBtn->setText(pn[rf::gTestCfg.pattern]); patBtn->repaint();
    stepBtn->setText(rf::gTestCfg.stepCh == 1 ? "0.2 MHz" : rf::gTestCfg.stepCh == 4 ? "0.8 MHz" : "2 MHz"); stepBtn->repaint();
    showStep();
    int o = rf::gTestCfg.outDbm, lo = rf::testOutMin(), hi = rf::testOutMax();
    snprintf(b, sizeof(b), "%s  ~%d dBm", o <= lo ? "Low" : o >= hi ? "High" : "Medium", o); pwrBtn->setText(b); pwrBtn->repaint();
    snprintf(b, sizeof(b), "%g s", rf::gTestCfg.everyMs / 1000.0); evBtn->setText(b); evBtn->repaint();
  }
  void showStep() { bool on = !hearing && rf::gTestCfg.pattern >= 2; gApp->showWindow(stepBtn, on); gApp->showWindow(stepL, on); }
  void startStop() {
    if (running()) { rf::setMode(rf::Mode::Off); tick(); return; }
    if (!rfNeedRadio("Test Signal")) return;
    rf::testChanged();
    rf::setMode(hearing ? rf::Mode::TestRx : rf::Mode::TestTx);
    startedAt = millis();
    tick();
  }
  void tick() {
    bool on = running();
    if (on && !hearing && millis() - startedAt > SEND_LIMIT_MS) { rf::setMode(rf::Mode::Off); on = false; line3->setText("Stopped after 10 minutes. Press Start to send again."); line3->repaint(); }
    goBtn->setText(on ? "Stop" : "Start");
    goBtn->buttonStyle().backgroundColor = on ? (hearing ? T.accent : RF_RED) : T.face;
    goBtn->buttonStyle().textColor = on ? RGB888(255, 255, 255) : T.text;
    goBtn->repaint();
    rf::TestStats t;
    { std::lock_guard<std::mutex> lk(rf::gMx); t = rf::gTest; }
    char b[160];
    if (!hearing) {
      if (on) {
        snprintf(b, sizeof(b), "Sending: %u packets", (unsigned)t.sent); big->setText(b);
        snprintf(b, sizeof(b), "Last one on %.1f MHz, %d kHz wide, ~%d dBm%s", rf::chFreq(t.txCh), rf::gTestCfg.bwKHz, rf::gTestCfg.outDbm, t.txFail ? "  (some failed to send)" : "");
        line2->setText(b);
        unsigned left = (SEND_LIMIT_MS - imin(SEND_LIMIT_MS, millis() - startedAt)) / 1000;
        snprintf(b, sizeof(b), "Stops by itself in %u:%02u", left / 60, left % 60); line3->setText(b);
      } else if (rf::mode() != rf::Mode::Off) {
        big->setText("Another RF app has the radio"); line2->setText("Close it (or press Start here to take the radio)."); 
      } else { big->setText("Not sending"); line2->setText(t.sent ? "" : "Press Start to send test packets."); }
    } else {
      if (on && t.heard) {
        uint32_t total = t.heard + t.lost;
        snprintf(b, sizeof(b), "Heard %u of %u  (%u%%)", (unsigned)t.heard, (unsigned)total, (unsigned)(100 * t.heard / imax(1, (int)total)));
        big->setText(b);
        snprintf(b, sizeof(b), "Last: %.0f dBm, SNR %.1f dB, %.1f s ago.  Average %.0f dBm (%.0f to %.0f)",
                 t.rssi, t.snr, (millis() - t.lastHeardMs) / 1000.0, t.rssiSum / t.heard, t.rssiMin, t.rssiMax);
        line2->setText(b);
        snprintf(b, sizeof(b), "From board %04X sending ~%d dBm%s", t.from, t.fromDbm, t.bad ? "  (and some garbled packets)" : "");
        line3->setText(b);
      } else if (on) {
        snprintf(b, sizeof(b), "Listening on %.1f MHz...", rf::chFreq(rf::gTestCfg.ch)); big->setText(b);
        line2->setText(t.bad ? "Garbled packets only so far: check the width matches." : "Nothing yet. Check the other board is sending on this frequency and width.");
        line3->setText("");
      } else if (rf::mode() != rf::Mode::Off) {
        big->setText("Another RF app has the radio"); line2->setText("Close it (or press Start here to take the radio)."); line3->setText("");
      } else { big->setText("Not listening"); line2->setText("Press Start to listen for test packets."); line3->setText(""); }
      chart->repaint();
    }
    big->repaint(); line2->repaint(); line3->repaint();
  }
};
AppFrame * TestSignalApp::inst = nullptr;
void openTestSignal() { if (!TestSignalApp::inst) new TestSignalApp(); TestSignalApp::inst->open(); }

// ====================================================================== GPS
class GpsApp : public AppFrame {
public:
  static AppFrame * inst;
  uiLabel * l[11];
  GpsApp() : AppFrame("GPS", Point(150, 60), Size(380, 300), &inst) {
    for (int i = 0; i < 11; ++i) { l[i] = label("", cx, cy + i * 20, 366, 18); }
    l[0]->labelStyle().textFont = &FONT_std_18;
    button("Save waypoint", cx, cy + 230, 120)->onClick = [this]() { waypoint(); };
    refresh();
    startTimer(1000);
    onTimer = [this](uiTimerHandle) { refresh(); };
  }
  static std::string dms(double v, bool lat) {
    char h = lat ? (v >= 0 ? 'N' : 'S') : (v >= 0 ? 'E' : 'W');
    v = fabs(v); int d = (int)v; double m = (v - d) * 60; int mi = (int)m; double s = (m - mi) * 60;
    char b[40]; snprintf(b, sizeof(b), "%d\xB0 %02d' %04.1f\" %c", d, mi, s, h); return b;
  }
  void refresh() {
    rf::Gnss g; { std::lock_guard<std::mutex> lk(rf::gMx); g = rf::gGnss; }
    char b[120];
    if (!g.present) {
      l[0]->setText("No GPS module found");
      l[1]->setText("Plug the GNSS module into the V4's GNSS header");
      l[2]->setText("and restart. (The SD card can't share GPIO 39-42.)");
      for (int i = 3; i < 11; ++i) l[i]->setText("");
    } else {
      l[0]->setText(g.fix ? "3D fix" : "Searching for satellites...");
      snprintf(b, sizeof(b), "Latitude   %.7f   %s", g.lat, dms(g.lat, true).c_str()); l[1]->setText(b);
      snprintf(b, sizeof(b), "Longitude  %.7f   %s", g.lon, dms(g.lon, false).c_str()); l[2]->setText(b);
      snprintf(b, sizeof(b), "Altitude   %.1f m  (%.0f ft)", g.altM, g.altM * 3.28084); l[3]->setText(b);
      snprintf(b, sizeof(b), "Satellites %d used, %d in view   HDOP %.1f", g.sats, g.satsInView, g.hdop); l[4]->setText(b);
      snprintf(b, sizeof(b), "Speed      %.1f km/h (%.1f mph), heading %.0f\xB0", g.speedKmh, g.speedKmh * 0.621371, g.courseDeg); l[5]->setText(b);
      if (g.year) snprintf(b, sizeof(b), "UTC        %04d-%02d-%02d %02d:%02d:%02d", g.year, g.month, g.day, g.hour, g.minute, g.second);
      else snprintf(b, sizeof(b), "UTC        (waiting)");
      l[6]->setText(b);
      snprintf(b, sizeof(b), "Module     %d baud, RX on GPIO %d, %u sentences", g.baud, g.rxPin, (unsigned)g.sentences); l[7]->setText(b);
      snprintf(b, sizeof(b), "Last data  %.1f s ago", (millis() - g.lastSentenceMs) / 1000.0); l[8]->setText(b);
      l[9]->setText(g.hdop < 2 ? "Accuracy: good (a few metres)" : g.hdop < 5 ? "Accuracy: fair" : "Accuracy: poor - give it a clear view of the sky");
      l[10]->setText("");
    }
    for (auto x : l) x->repaint();
  }
  void waypoint() {
    rf::Gnss g; { std::lock_guard<std::mutex> lk(rf::gMx); g = rf::gGnss; }
    if (!g.fix) { gApp->messageBox("GPS", "No fix yet.", "OK", nullptr, nullptr, uiMessageBoxIcon::Info); return; }
    std::string path = rfDir() + "/waypoints.csv";
    bool fresh = fileSize(path.c_str()) <= 0;
    FILE * f = fopen(path.c_str(), "a");
    if (f) {
      if (fresh) fputs("time,lat,lon,alt_m,sats,hdop\n", f);
      struct tm tmv; time_t tt = time(nullptr); localtime_r(&tt, &tmv); char ts[24]; strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
      fprintf(f, "%s,%.7f,%.7f,%.1f,%d,%.1f\n", ts, g.lat, g.lon, g.altM, g.sats, g.hdop);
      fclose(f);
      rfSavedNote(this, "GPS", path, "waypoint added to");
    }
    gApp->messageBox("GPS", f ? ("Added to " + path).c_str() : "Couldn't save.", "OK", nullptr, nullptr, uiMessageBoxIcon::Info);
  }
};
AppFrame * GpsApp::inst = nullptr;
void openGps() { if (!GpsApp::inst) new GpsApp(); GpsApp::inst->open(); }

// ====================================================================== Wi-Fi Scan
struct WifiRow { std::string ssid; int rssi, ch; uint8_t bssid[6]; wifi_auth_mode_t auth; };
static std::vector<WifiRow> s_wifi;
static volatile int s_wifiState = 0;    // 0 idle, 1 scanning, 2 done
static void wifiScanTask(void *)
{
  int n = WiFi.scanNetworks(false, true);
  std::vector<WifiRow> v;
  for (int i = 0; i < n; ++i) {
    WifiRow r; r.ssid = WiFi.SSID(i).c_str(); r.rssi = WiFi.RSSI(i); r.ch = WiFi.channel(i); r.auth = WiFi.encryptionType(i);
    memcpy(r.bssid, WiFi.BSSID(i), 6);
    v.push_back(r);
  }
  WiFi.scanDelete();
  std::sort(v.begin(), v.end(), [](const WifiRow & a, const WifiRow & b) { return a.rssi > b.rssi; });
  s_wifi.swap(v);
  s_wifiState = 2;
  vTaskDelete(nullptr);
}
class WifiScanApp : public AppFrame {
public:
  static AppFrame * inst;
  uiListBox * list; uiLabel * sum; uiButton * btn, * tidyBtn;
  int shown = -1;
  WifiScanApp() : AppFrame("Wi-Fi Scan", Point(60, 30), Size(540, 400), &inst) {
    btn = button("Scan", cx, cy, 70); btn->onClick = [this]() { scan(); };
    tidyBtn = button("Open in Tidy", cx + 76, cy, 104); tidyBtn->onClick = [this]() { toTidy(); };
    sum = label("", cx + 188, cy + 3, 338, 18);
    list = S(new uiListBox(this, Point(cx, cy + 28), Size(526, 330)));
    list->items().takeStrings();
    list->listBoxStyle().textFont = &FONT_8x14;
    list->listBoxStyle().itemHeight = 16;
    scan();
    startTimer(500);
    onTimer = [this](uiTimerHandle) { if (s_wifiState == 2 && shown != 2) show(); };
  }
  void scan() {
    if (s_wifiState == 1) return;
    s_wifiState = 1; shown = 1;
    sum->setText("Scanning 2.4 GHz channels 1-13..."); sum->repaint();
    xTaskCreatePinnedToCore(wifiScanTask, "wscan", 6144, nullptr, 1, nullptr, 0);
  }
  void show() {
    shown = 2;
    list->items().clear();
    int perCh[15] = {0};
    for (auto & r : s_wifi) {
      char b[120];
      const char * a = r.auth == WIFI_AUTH_OPEN ? "open" : r.auth == WIFI_AUTH_WEP ? "WEP" : r.auth == WIFI_AUTH_WPA3_PSK ? "WPA3" : r.auth == WIFI_AUTH_WPA2_WPA3_PSK ? "WPA2/3" : "WPA2";
      snprintf(b, sizeof(b), "%4d dBm  ch %2d  %-6s %02X:%02X:%02X:%02X:%02X:%02X  %s", r.rssi, r.ch, a,
               r.bssid[0], r.bssid[1], r.bssid[2], r.bssid[3], r.bssid[4], r.bssid[5], r.ssid.empty() ? "(hidden)" : r.ssid.c_str());
      list->items().append(b);
      if (r.ch > 0 && r.ch < 15) perCh[r.ch]++;
    }
    list->repaint();
    char b[160];
    int best = 1; for (int c : { 1, 6, 11 }) if (perCh[c] < perCh[best]) best = c;
    snprintf(b, sizeof(b), "%d networks. ch1 %d, ch6 %d, ch11 %d. Quietest: %d", (int)s_wifi.size(), perCh[1], perCh[6], perCh[11], best);
    sum->setText(b); sum->repaint();
  }
  // saves this scan as a CSV (SD:/rf/wifi-*.csv, or the board's own storage) and opens it in Tidy
  void toTidy() {
    if (s_wifiState != 2 || s_wifi.empty()) {
      gApp->messageBox("Wi-Fi Scan", s_wifiState == 1 ? "Still scanning - try again in a moment." : "No networks to export yet. Click Scan first.", "OK", nullptr, nullptr, uiMessageBoxIcon::Info);
      return;
    }
    char tb[32]; time_t t = time(nullptr); struct tm tmv; localtime_r(&t, &tmv); strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", &tmv);
    std::string loc;
    {
      std::lock_guard<std::mutex> lk(rf::gMx);
      if (rf::gGnss.fix) { char b[48]; snprintf(b, sizeof(b), "%.6f,%.6f", rf::gGnss.lat, rf::gGnss.lon); loc = b; } else loc = ",";
    }
    std::string s = "network,signal_dbm,channel,freq_mhz,security,bssid,scanned,lat,lon\n";
    for (auto & r : s_wifi) {
      std::string name = r.ssid.empty() ? "(hidden)" : r.ssid, q;
      for (char c : name) { if (c == '"') q += '"'; q += c; }       // CSV: double any quotes
      const char * a = r.auth == WIFI_AUTH_OPEN ? "open" : r.auth == WIFI_AUTH_WEP ? "WEP" : r.auth == WIFI_AUTH_WPA3_PSK ? "WPA3" : r.auth == WIFI_AUTH_WPA2_WPA3_PSK ? "WPA2/3" : "WPA2";
      int mhz = r.ch == 14 ? 2484 : 2407 + 5 * r.ch;
      char b[200];
      snprintf(b, sizeof(b), "\"%s\",%d,%d,%d,%s,%02X:%02X:%02X:%02X:%02X:%02X,%s,%s\n", q.c_str(), r.rssi, r.ch, mhz, a,
               r.bssid[0], r.bssid[1], r.bssid[2], r.bssid[3], r.bssid[4], r.bssid[5], tb, loc.c_str());
      s += b;
    }
    std::string path = rfDir() + "/wifi-" + rfStamp() + ".csv";
    if (!writeFileStr(path.c_str(), s)) {
      gApp->messageBox("Wi-Fi Scan", "Couldn't save the file (is the storage full?).", "OK", nullptr, nullptr, uiMessageBoxIcon::Warning);
      return;
    }
    rfSavedNote(this, "Wi-Fi Scan", path);
    openTidy(path.c_str());
  }
};
AppFrame * WifiScanApp::inst = nullptr;
void openWifiScan() { if (!WifiScanApp::inst) new WifiScanApp(); WifiScanApp::inst->open(); }

// ====================================================================== Clone (clone.cpp)
namespace clone {
extern volatile int gPct; extern volatile bool gBusy, gDone, gOk;
bool start(bool withShelf, bool autoPins);
bool shelfInstalled();
std::string status();
std::vector<std::string> logLines();
}
class CloneApp : public AppFrame {
public:
  static AppFrame * inst;
  uiButton * goBtn, * shelfBtn, * autoBtn;
  uiLabel * st, * pct;
  uiListBox * log;
  bool withShelf = false, autoPins = false;
  CloneApp() : AppFrame("Clone to another V4", Point(40, 12), Size(560, 436), &inst) {
    static const char * how[] = {
      "Copies this board's firmware onto another " TIDYOS_BOARD " by wire. Your settings, Wi-Fi password",
      "and files are NOT copied: the other board starts fresh, at the boot menu.",
      "",
      "  This board  GPIO 43 (TX)  ->  RX  (GPIO 44)  other V4",
      "  This board  GPIO 44 (RX)  <-  TX  (GPIO 43)  other V4",
      "  This board  GND           --  GND             other V4",
      "  Optional:   GPIO 3 -> RST,  GPIO 33 -> GPIO 0 (PRG)   (then it resets by itself)",
      "",
      "Power the other board from its own USB-C. Without the optional wires: on the other board",
      "hold PRG, tap RST, let go of PRG, then press Start.",
    };
    for (int i = 0; i < 10; ++i) { auto l = label(how[i], cx, cy + i * 16, 546, 16); l->labelStyle().textFont = i >= 3 && i <= 6 ? &FONT_8x14 : &FONT_std_12; }
    int y = cy + 168;
    shelfBtn = button("", cx, y, 200); shelfBtn->onClick = [this]() { if (clone::shelfInstalled()) withShelf = !withShelf; show(); };
    autoBtn = button("", cx + 206, y, 220); autoBtn->onClick = [this]() { autoPins = !autoPins; show(); };
    goBtn = button("Start", cx + 432, y, 114); goBtn->onClick = [this]() { go(); };
    st = label("", cx, y + 28, 546, 18);
    pct = label("", cx, y + 46, 546, 18);
    pct->labelStyle().textFont = &FONT_8x14;
    log = S(new uiListBox(this, Point(cx, y + 68), Size(546, 170)));
    log->items().takeStrings();
    log->listBoxStyle().textFont = &FONT_std_12;
    log->listBoxStyle().itemHeight = 15;
    show();
    startTimer(400);
    onTimer = [this](uiTimerHandle) { show(); };
  }
  void go() {
    if (clone::gBusy) return;
    if (gApp->messageBox("Clone", "This erases everything on the OTHER board and puts this firmware on it. Go ahead?", "Erase and copy", "Cancel", nullptr, uiMessageBoxIcon::Question) != uiMessageBoxResult::Button1) return;
    clone::start(withShelf, autoPins);
  }
  int lastN = -1;
  void show() {
    bool sh = clone::shelfInstalled();
    shelfBtn->setText(!sh ? "The Shelf: not installed here" : withShelf ? "[x] Include The Shelf" : "[ ] Include The Shelf");
    autoBtn->setText(autoPins ? "[x] Auto reset (GPIO 3 / 33)" : "[ ] Auto reset (GPIO 3 / 33)");
    goBtn->setText(clone::gBusy ? "Copying..." : "Start");
    shelfBtn->repaint(); autoBtn->repaint(); goBtn->repaint();
    st->setText(clone::status().c_str()); st->repaint();
    int p = clone::gPct;
    pct->setText(p >= 0 ? (bar(p / 100.0, 40) + " " + std::to_string(p) + "%").c_str() : ""); pct->repaint();
    auto L = clone::logLines();
    if ((int)L.size() != lastN) {
      lastN = L.size();
      log->items().clear(); for (auto & l : L) log->items().append(l.c_str()); log->repaint();
    }
  }
  bool canClose() override { return !clone::gBusy; }
};
AppFrame * CloneApp::inst = nullptr;
void openClone() { if (!CloneApp::inst) new CloneApp(); CloneApp::inst->open(); }

// ====================================================================== The Shelf (dual boot)
void openShelfSwitch()
{
  if (!clone::shelfInstalled()) {
    gApp->messageBox("The Shelf", "The Shelf isn't installed on this board. The TidyOS Pro web flasher can add it (dual boot).", "OK", nullptr, nullptr, uiMessageBoxIcon::Info);
    return;
  }
  if (gApp->messageBox("The Shelf", "Restart into The Shelf? (Restarting from The Shelf brings back the boot menu.)", "Restart", "Cancel", nullptr, uiMessageBoxIcon::Question) != uiMessageBoxResult::Button1) return;
  Preferences p;
  if (p.begin("tidyboot", false)) { p.putString("once", "shelf"); p.end(); }
  if (const esp_partition_t * m = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, "menu")) esp_ota_set_boot_partition(m);
  rf::powerDown();
  delay(200);
  ESP.restart();
}
