// TidyOS desktop: the panel on the right - time, date, weather, world times, a daily affirmation,
// and a world map shaded for day and night. (included in core.cpp, before the Desktop)
#include "worldmap.h"
#include "tzcalc.h"
#include "net.h"

// weather arrives from the web page (it looks it up: ip-api.com for the place, Open-Meteo for the forecast)
static struct { int temp = 0, code = -1, hi = 0, lo = 0; float lat = 0, lon = 0; bool haveLoc = false; char city[32] = ""; char err[48] = ""; } s_wx;
static volatile int s_wxVer = 0;

// from the page: "41|3|45|33|42.56|-82.63|Harsons Island", or "E|why|lat|lon"
void deskWeatherFromPage(const char * t)
{
  if (t[0] == 'E' && t[1] == '|') {
    const char * why = t + 2, * bar = strchr(why, '|');
    size_t n = bar ? (size_t)(bar - why) : strlen(why);
    snprintf(s_wx.err, sizeof(s_wx.err), "%.*s", (int)n, why);
    float la, lo;
    if (bar && sscanf(bar + 1, "%f|%f", &la, &lo) == 2) { s_wx.lat = la; s_wx.lon = lo; s_wx.haveLoc = true; }
    s_wxVer++;
    return;
  }
  int temp, code, hi, lo, n = 0;
  float la, lon;
  if (sscanf(t, "%d|%d|%d|%d|%f|%f|%n", &temp, &code, &hi, &lo, &la, &lon, &n) < 6) return;
  s_wx.temp = temp; s_wx.code = code; s_wx.hi = hi; s_wx.lo = lo;
  s_wx.lat = la; s_wx.lon = lon; s_wx.haveLoc = true;
  strlcpy(s_wx.city, n ? t + n : "", sizeof(s_wx.city));
  s_wx.err[0] = 0;
  s_wxVer++;
}

// news headlines, also from the page (NPR, or BBC News as a fallback)
static char s_news[6][120];
static int s_newsCount = 0;
static volatile int s_newsVer = 0;          // changes whenever the headlines do
// stock prices, also from the page (Anthropic, Nvidia and friends): "ANT 97.17 +1.20%"
static char s_stk[12][44];                  // (a quote is at most 40 letters)
static int s_stkCount = 0;
static volatile int s_stkVer = 0;

// temperatures every 3 hours over the last 4 days, for the little graph
static int8_t s_temps[40];
static int s_tempsN = 0;
static int s_cityT[3]; static bool s_cityHave = false;   // Moscow, Los Angeles, Tokyo (F)
void deskCityTempsFromPage(const char * t)
{
  s_cityHave = sscanf(t, "%d,%d,%d", &s_cityT[0], &s_cityT[1], &s_cityT[2]) == 3;
  s_wxVer++;
}
void deskTempsFromPage(const char * t)
{
  int n = 0;
  while (*t && n < 40) {
    char * e; long v = strtol(t, &e, 10);
    if (e == t) break;
    s_temps[n++] = (int8_t)(v < -99 ? -99 : v > 127 ? 127 : v);
    t = *e == ',' ? e + 1 : e;
  }
  s_tempsN = n;
  s_wxVer++;
}

void deskNewsFromPage(const char * t)
{
  s_newsCount = 0;
  while (*t && s_newsCount < 6) {
    const char * e = strchr(t, '\n');
    size_t n = e ? (size_t)(e - t) : strlen(t);
    snprintf(s_news[s_newsCount++], sizeof(s_news[0]), "%.*s", (int)n, t);
    t = e ? e + 1 : t + n;
  }
  s_newsVer++;
  s_wxVer++;
}
void deskPanelRefresh() { s_wxVer++; }       // (the Switches app changed which panel shows)
// the News switch: off clears the headlines and prices (the panel closes up); on asks the page for them again
void deskNewsSet(bool on)
{
  if (!on) { s_newsCount = 0; s_stkCount = 0; s_newsVer++; s_stkVer++; s_wxVer++; }
#ifdef TIDYOS_HTML5
  else screenMedia("w");
#endif
}


// ---- TidyOS Pro field conditions, from the page (see fieldWx() in screen.cpp): 4 days, every 3 h
struct FieldSeries { int16_t v[40]; uint8_t ok[40]; int n = 0; };
static FieldSeries s_fWind, s_fGust, s_fHum, s_fCape, s_fThun, s_fDuct, s_fKp;
static int s_fNow[5]; static float s_fInHg = 0; static bool s_fHaveNow = false;   // wind, gust, dir, RH, dew F
static int s_fSfi = -1; static char s_fXray[8] = ""; static char s_fAlert[3][64]; static int s_fAlertN = -1;
static void fieldParse(FieldSeries & f, const char * t)
{
  f.n = 0;
  while (f.n < 40) {
    if (*t == ',' ) { f.ok[f.n] = 0; f.v[f.n++] = 0; ++t; continue; }
    if (!*t) break;
    char * e; long v = strtol(t, &e, 10);
    if (e == t) break;
    f.ok[f.n] = 1; f.v[f.n++] = (int16_t)(v < -32000 ? -32000 : v > 32000 ? 32000 : v);
    t = *e == ',' ? e + 1 : e;
    if (!*e) break;
  }
}
void deskFieldFromPage(const char * t)
{
  const char * bar = strchr(t, '|');
  if (!bar) return;
  std::string k(t, bar - t); const char * v = bar + 1;
  if (k == "wind") fieldParse(s_fWind, v);
  else if (k == "gust") fieldParse(s_fGust, v);
  else if (k == "hum") fieldParse(s_fHum, v);
  else if (k == "cape") fieldParse(s_fCape, v);
  else if (k == "thun") fieldParse(s_fThun, v);
  else if (k == "duct") fieldParse(s_fDuct, v);
  else if (k == "kp") fieldParse(s_fKp, v);
  else if (k == "sfi") s_fSfi = atoi(v);
  else if (k == "xray") strlcpy(s_fXray, v, sizeof(s_fXray));
  else if (k == "now") { s_fHaveNow = sscanf(v, "%d,%d,%d,%d,%d,%f", &s_fNow[0], &s_fNow[1], &s_fNow[2], &s_fNow[3], &s_fNow[4], &s_fInHg) == 6; }
  else if (k == "alert") {
    s_fAlertN = 0;
    if (!strcmp(v, "?")) s_fAlertN = -2;
    else if (strcmp(v, "-"))
      while (*v && s_fAlertN < 3) { const char * e = strchr(v, '\n'); size_t n = e ? (size_t)(e - v) : strlen(v); snprintf(s_fAlert[s_fAlertN++], 64, "%.*s", (int)n, v); v = e ? e + 1 : v + n; }
  }
  s_wxVer++;
}

// files dropped on the page: the page saves them in Incoming (on the SD card, or the board's own storage),
// then the drop box says they've been added to Incoming
static portMUX_TYPE s_dropMux = portMUX_INITIALIZER_UNLOCKED;
static char s_dropQ[8][100];
static volatile int s_dropW = 0, s_dropR = 0;
bool gitStoreDropAt(int x, int y);          // gitstore_app.h
static std::string dropDir() { return gSDMounted ? std::string(SD_MOUNT "/Incoming") : std::string(FLASH_HOME "/Incoming"); }
void deskDropStart(int x, int y)            // the page has files to send (screen server task); x, y = where they were dropped
{
  if (gitStoreDropAt(x, y)) return;         // onto Git-Store's box: straight to the cloud
  if (!gSDMounted && !gFlashMounted) { screenMedia("u nosd"); return; }
  std::string in = dropDir();
  mkdir(in.c_str(), 0777);
  fileServerMedia(true);
  screenMedia(("u go\t" + in + "/").c_str());               // the page sends them there
}
void deskDropped(const char * name)         // one has arrived in SD:/Incoming
{
  portENTER_CRITICAL(&s_dropMux);
  if (s_dropW - s_dropR < 8) { strlcpy(s_dropQ[s_dropW % 8], name, sizeof(s_dropQ[0])); s_dropW++; }
  portEXIT_CRITICAL(&s_dropMux);
}
// files dropped on the page land in Incoming: the drop box says so for a few seconds (no questions asked)
static char s_dropNote[100] = "";
static int s_dropNoteN = 0;
static uint32_t s_dropNoteAt = 0;
static int s_dropNoteSeq = 0;
static bool dropNoteOn() { return s_dropNoteN && millis() - s_dropNoteAt < 6000; }
// the music buttons' answers ("Volume 60%", the song) take the drop box's place for a few seconds
static char s_panNote1[28] = "", s_panNote2[100] = "";
static uint32_t s_panNoteAt = 0;
static bool panNoteOn() { return s_panNote1[0] && millis() - s_panNoteAt < 4000; }
static void deskNote(const char * l1, const std::string & l2)
{
  strlcpy(s_panNote1, l1, sizeof(s_panNote1)); strlcpy(s_panNote2, l2.c_str(), sizeof(s_panNote2));
  s_panNoteAt = millis(); s_dropNoteSeq++;
}
static Rect s_mp3Btn, s_volDnBtn, s_volUpBtn, s_nextBtn;     // the music buttons between the clock and the drop box
bool musicQuickPlaying();                         // media_apps.h
static void deskDropTick()                  // on the desktop's timer
{
  if (s_dropNoteN && !dropNoteOn()) { s_dropNoteN = 0; s_dropNoteSeq++; }      // (time's up: the box goes back)
  if (s_panNote1[0] && !panNoteOn()) { s_panNote1[0] = 0; s_dropNoteSeq++; }
  { static bool was = false; bool now = musicQuickPlaying(); if (now != was) { was = now; s_dropNoteSeq++; } }   // the Music button shows playing
  while (s_dropR != s_dropW) {
    char name[100];
    portENTER_CRITICAL(&s_dropMux);
    strlcpy(name, s_dropQ[s_dropR % 8], sizeof(name));
    s_dropR++;
    portEXIT_CRITICAL(&s_dropMux);
    strlcpy(s_dropNote, name, sizeof(s_dropNote));
    s_dropNoteN = dropNoteOn() ? s_dropNoteN + 1 : 1;
    s_dropNoteAt = millis();
    s_dropNoteSeq++;
    gStorageChanged = true;
    Serial.printf("[TidyOS] dropped file added to %s: %s\n", dropDir().c_str(), name);
  }
}

static const char * wxText(int c)
{
  if (c == 0) return "Clear";
  if (c == 1) return "Mostly clear";
  if (c == 2) return "Partly cloudy";
  if (c == 3) return "Cloudy";
  if (c == 45 || c == 48) return "Fog";
  if (c >= 51 && c <= 57) return "Drizzle";
  if (c >= 61 && c <= 67) return "Rain";
  if (c >= 71 && c <= 77) return "Snow";
  if (c >= 80 && c <= 82) return "Showers";
  if (c == 85 || c == 86) return "Snow showers";
  if (c >= 95) return "Thunderstorms";
  return "";
}

static const char * AFFIRM[] = {
  "I can do hard things, one step at a time.", "Today I choose patience with myself and others.",
  "Small progress is still progress.", "I am allowed to rest and start again.",
  "My curiosity makes the world bigger.", "I build things that help the people I love.",
  "Mistakes are how I learn.", "I have handled tough days before. I can handle this one.",
  "I bring something good to every room I walk into.", "I am proud of how far I have come.",
  "Kindness costs nothing and changes everything.", "I focus on what I can control.",
  "Every problem is a puzzle waiting for me.", "I am becoming the person I want to be.",
  "Good things are on their way to me.", "I listen, I learn, and I grow.",
  "Today is a fresh start.", "I make time for what matters most.",
  "My work has value, and so do I.", "I can ask for help - that is strength too.",
  "I keep my promises to myself.", "A calm mind finds the answer.",
  "I celebrate the wins, big and small.", "I am grateful for the people around me.",
  "Done is better than perfect.", "I am creative, capable and resourceful.",
  "I choose to see what is going right.", "Each day I get a little better.",
  "I can fix it, build it, or figure it out.", "My best is enough.",
  "I welcome new ideas.", "I take care of my body and my mind.",
  "I am patient with things that take time.", "I share what I know.",
  "Today I will make someone smile.", "I trust myself to make good choices.",
};
static const int NAFFIRM = sizeof(AFFIRM) / sizeof(AFFIRM[0]);

static void zoneTime(const char * tz, time_t now, struct tm & out)
{
  tzLocal(tz, now, out);                           // (no setenv: it leaked memory every call)
}

// the >> button: show the next affirmations too (up to 3); back to one each new day
static int s_affShown = 1, s_affDay = -1;
static Rect s_affBtn;

static const int PANEL_X = 344, PANEL_Y = 8, PANEL_W = 290, PANEL_H = 440;
static Rect deskPanelRect() { return Rect(PANEL_X, PANEL_Y, PANEL_X + PANEL_W - 1, PANEL_Y + PANEL_H - 1); }

// what the panel shows changes once a minute (or when weather arrives)
static int deskPanelSig()
{
  time_t now = time(nullptr);
#ifdef TIDYOS_PRO
  return (int)(now / 20) * 7 + s_wxVer + s_dropNoteSeq * 1009;          // every 20 s: the 900 MHz line is live
#endif
  return (int)(now / 60) * 7 + s_wxVer + s_affShown * 100003 + s_dropNoteSeq * 1009;
}

static void drawWorldMap(Canvas * cv, int x0, int y0, time_t now)
{
  // where the sun is overhead: declination from the day of the year, longitude from the UTC time
  struct tm u; gmtime_r(&now, &u);
  float doy = u.tm_yday + (u.tm_hour + u.tm_min / 60.0f) / 24.0f;
  float decl = -23.44f * cosf(2 * PI / 365.0f * (doy + 10)) * PI / 180;
  float sunLon = -15.0f * (u.tm_hour + u.tm_min / 60.0f - 12) * PI / 180;
  float sd = sinf(decl), cd = cosf(decl);
  const int W = 144, H = 72, S = 2, Y0 = 4, Y1 = 64;     // rows 4..63: 80N to 70S (the poles have little land)
  y0 -= Y0 * S;
  for (int y = Y0; y < Y1; ++y) {
    float lat = (90 - (y + 0.5f) * 180 / H) * PI / 180;
    float sl = sinf(lat), cl = cosf(lat);
    int runX = 0; RGB888 runC = T.win;
    for (int x = 0; x <= W; ++x) {
      RGB888 c = runC;
      if (x < W) {
        float lon = (-180 + (x + 0.5f) * 360 / W) * PI / 180;
        float h = sl * sd + cl * cd * cosf(lon - sunLon);           // sine of the sun's height
        bool land = WORLD_LAND[y * 18 + (x >> 3)] & (0x80 >> (x & 7));
        bool day = h > 0.05f || (h > -0.1f && ((x + y) & 1));        // a dithered dusk band
        c = land ? (day ? T.face : T.text) : (day ? T.win : T.accent);
      }
      if (x == 0) { runC = c; continue; }
      if (x == W || !(c == runC)) {
        cv->setBrushColor(runC);
        cv->fillRectangle(x0 + runX * S, y0 + y * S, x0 + x * S - 1, y0 + y * S + S - 1);
        runX = x; runC = c;
      }
    }
  }
  cv->setPenColor(T.text);
  cv->drawRectangle(x0 - 1, y0 + Y0 * S - 1, x0 + W * S, y0 + Y1 * S);
  // you are here (from the same lookup as the weather)
  if (s_wx.haveLoc) {
    int px = x0 + (int)((s_wx.lon + 180) / 360 * W * S), py = y0 + (int)((90 - s_wx.lat) / 180 * H * S);
    cv->setBrushColor(T.win);
    cv->fillEllipse(px, py, 11, 11);
    cv->setPenColor(T.text);
    cv->drawEllipse(px, py, 11, 11);
    cv->setBrushColor(T.text);
    cv->fillEllipse(px, py, 5, 5);
    cv->drawLine(px - 9, py, px - 6, py); cv->drawLine(px + 6, py, px + 9, py);
    cv->drawLine(px, py - 9, px, py - 6); cv->drawLine(px, py + 6, px, py + 9);
  }
}

// the last 4 days of temperatures, with the freezing line at 32 F (red where the screen has red)
static Rect s_graphRect;        // where the graph is (for the mouse)
static int s_graphHover = -1;   // the point under the mouse
static void drawTempGraph(Canvas * cv, int gx, int gy, int gw, int gh)
{
  s_graphRect = Rect(gx, gy, gx + gw, gy + gh);
  int lo = 999, hi = -999;
  for (int i = 0; i < s_tempsN; ++i) { lo = imin(lo, s_temps[i]); hi = imax(hi, s_temps[i]); }
  if (lo < 45 && hi > 20) { lo = imin(lo, 30); hi = imax(hi, 34); }     // keep the freezing line in view when it matters
  if (hi - lo < 6) { hi += 3; lo -= 3; }
  cv->setPenColor(T.shadow);
  cv->drawRectangle(gx, gy, gx + gw, gy + gh);
  auto Y = [&](int v) { return gy + gh - 2 - (v - lo) * (gh - 4) / (hi - lo); };
  // midnight lines, and each day's letter underneath (points are 3 hours apart, the last one is this hour)
  time_t now = time(nullptr);
  time_t tLast = now - now % 3600, t0 = tLast - (time_t)(s_tempsN - 1) * 3 * 3600;
  auto X = [&](time_t t) { return gx + 1 + (int)((t - t0) * (gw - 2) / (tLast - t0)); };
  struct tm m; localtime_r(&t0, &m);
  m.tm_hour = m.tm_min = m.tm_sec = 0; m.tm_mday += 1; m.tm_isdst = -1;
  time_t mid = mktime(&m);
  time_t segStart = t0;
  static const char * DL = "SMTWTFS";
  cv->setBrushColor(T.win);
  while (true) {
    time_t segEnd = mid <= tLast ? mid : tLast;
    if (mid <= tLast) { int x = X(mid); cv->setPenColor(T.shadow); for (int k = gy + 2; k < gy + gh; k += 4) cv->setPixel(x, k); }
    int x1 = X(segStart), x2 = X(segEnd);
    if (x2 - x1 >= 8) {
      time_t midT = segStart + (segEnd - segStart) / 2;
      struct tm d; localtime_r(&midT, &d);
      char s[2] = { DL[d.tm_wday % 7], 0 };
      cv->setPenColor(T.text);
      cv->drawText(&FONT_std_12, (x1 + x2) / 2 - 3, gy + gh + 1, s);
    }
    if (mid > tLast) break;
    segStart = mid;
    struct tm n; localtime_r(&mid, &n); n.tm_mday += 1; n.tm_hour = 0; n.tm_isdst = -1;
    mid = mktime(&n);
  }
  if (32 >= lo && 32 <= hi) {
    RGB888 red = gColors >= 8 ? themePal(6) : T.text;
    cv->setPenColor(red);
    int y = Y(32);
    for (int k = gx + 1; k < gx + gw; k += (gColors >= 8 ? 1 : 3)) cv->setPixel(k, y);
    if (gColors >= 8) for (int k = gx + 1; k < gx + gw; ++k) cv->setPixel(k, y + 1);
    // "freezing ->" to the left of the graph, pointing at the line
    cv->setPenColor(red);
#ifdef TIDYOS_HTML5                                  // (the VGA edition has no room left for the small font)
    int fw = cv->textExtent(&FONT_5x7, "freezing");
    cv->setBrushColor(T.win);
    cv->drawText(&FONT_5x7, gx - 13 - fw, y - 3, "freezing");
#endif
    cv->drawLine(gx - 11, y, gx - 2, y);
    cv->drawLine(gx - 5, y - 3, gx - 2, y);
    cv->drawLine(gx - 5, y + 3, gx - 2, y);
  }
  cv->setPenColor(T.accent);
  cv->setPenWidth(2);
  for (int i = 1; i < s_tempsN; ++i)
    cv->drawLine(gx + 1 + (i - 1) * (gw - 2) / (s_tempsN - 1), Y(s_temps[i - 1]), gx + 1 + i * (gw - 2) / (s_tempsN - 1), Y(s_temps[i]));
  cv->setPenWidth(1);
  // the mouse over the graph: that point's time and temperature
  if (s_graphHover >= 0 && s_graphHover < s_tempsN) {
    int i = s_graphHover, px = gx + 1 + i * (gw - 2) / (s_tempsN - 1), py = Y(s_temps[i]);
    cv->setPenColor(T.text);
    for (int k = gy + 1; k < gy + gh; k += 2) cv->setPixel(px, k);
    cv->setBrushColor(T.text);
    cv->fillEllipse(px, py, 5, 5);
    time_t when = tLast - (time_t)(s_tempsN - 1 - i) * 3 * 3600;
    struct tm w; localtime_r(&when, &w);
    static const char * DN[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    char b[32];
    snprintf(b, sizeof(b), "%s %d%s %d\xB0", DN[w.tm_wday % 7], w.tm_hour % 12 == 0 ? 12 : w.tm_hour % 12, w.tm_hour < 12 ? "am" : "pm", s_temps[i]);
    int tw = cv->textExtent(&FONT_std_12, b);
    int lx = imax(gx + 1, imin(px - tw / 2, gx + gw - tw - 3));
    cv->setBrushColor(T.win);
    cv->fillRectangle(lx - 2, gy + 1, lx + tw + 1, gy + 13);
    cv->setPenColor(T.text);
    cv->drawRectangle(lx - 2, gy + 1, lx + tw + 1, gy + 13);
    cv->drawText(&FONT_std_12, lx, gy + 1, b);
  }
}

#ifdef TIDYOS_PRO
// ---- TidyOS Pro: little 4-day graphs (one point every 3 h, newest on the right)
static void drawMini(Canvas * cv, int gx, int gy, int gw, int gh, const FieldSeries & f, int lo, int hi, RGB888 col,
                     bool bars, int ref = -99999, RGB888 refCol = RGB888(170, 0, 0))
{
  cv->setPenColor(T.shadow);
  cv->drawRectangle(gx, gy, gx + gw, gy + gh);
  if (f.n < 2) { cv->setPenColor(T.face); cv->drawLine(gx + 2, gy + gh / 2, gx + gw - 2, gy + gh / 2); return; }
  if (hi <= lo) hi = lo + 1;
  auto Y = [&](int v) { int c = v < lo ? lo : v > hi ? hi : v; return gy + gh - 2 - (c - lo) * (gh - 4) / (hi - lo); };
  auto X = [&](int i) { return gx + 1 + i * (gw - 2) / (f.n - 1); };
  // midnights (points are 3 h apart; the last one is this hour)
  time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
  int hoursBack = lt.tm_hour;
  cv->setPenColor(T.face);
  for (int d = 0; d < 5; ++d) {
    float idx = (f.n - 1) - (hoursBack + 24 * d) / 3.0f;
    if (idx <= 0) break;
    int x = gx + 1 + (int)(idx * (gw - 2) / (f.n - 1));
    for (int k = gy + 2; k < gy + gh; k += 3) cv->setPixel(x, k);
  }
  if (ref != -99999 && ref >= lo && ref <= hi) { cv->setPenColor(refCol); int y = Y(ref); for (int k = gx + 1; k < gx + gw; k += 2) cv->setPixel(k, y); }
  cv->setPenColor(col); cv->setBrushColor(col);
  if (bars) {
    for (int i = 0; i < f.n; ++i) if (f.ok[i]) {
      int x1 = gx + 1 + i * (gw - 2) / f.n, x2 = gx + (i + 1) * (gw - 2) / f.n;
      cv->fillRectangle(x1, Y(f.v[i]), imax(x1, x2 - 1), gy + gh - 2);
    }
  } else {
    for (int i = 1; i < f.n; ++i) if (f.ok[i - 1] && f.ok[i]) { cv->drawLine(X(i - 1), Y(f.v[i - 1]), X(i), Y(f.v[i])); cv->drawLine(X(i - 1), Y(f.v[i - 1]) - 1, X(i), Y(f.v[i]) - 1); }
  }
}
static int seriesMax(const FieldSeries & f, int dflt) { int m = -99999; for (int i = 0; i < f.n; ++i) if (f.ok[i] && f.v[i] > m) m = f.v[i]; return m == -99999 ? dflt : m; }
static int seriesMin(const FieldSeries & f, int dflt) { int m = 99999; for (int i = 0; i < f.n; ++i) if (f.ok[i] && f.v[i] < m) m = f.v[i]; return m == 99999 ? dflt : m; }
static int seriesLast(const FieldSeries & f) { for (int i = f.n - 1; i >= 0; --i) if (f.ok[i]) return f.v[i]; return -99999; }
static const char * compass(int deg) { static const char * C[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" }; return C[((deg + 22) / 45) % 8]; }

// HF bands, the usual rule of thumb from solar flux and Kp (an estimate, like the ham sites).
// 160 m and 80 m don't follow the solar flux: the sun's D layer soaks them up by day, so they open
// after dark, and a stirred-up field (high Kp) brings noise and absorption. So for them: the sun's
// height where you are (from the weather lookup; without it, the clock), then Kp.
// out: 160, 80, 40, 20, 15, 10 m. false = no solar data yet.
static bool hfRatings(const char * out[6])
{
  int kp10 = -99999;
  for (int i = s_fKp.n - 1; i >= 0; --i) if (s_fKp.ok[i]) { kp10 = s_fKp.v[i]; break; }
  if (s_fSfi <= 0 || kp10 == -99999) return false;
  float kp = kp10 / 10.0f;
  int sfi = s_fSfi;
  auto q = [&](int need) { return kp >= 5 ? "Poor" : sfi >= need + 30 ? "Good" : sfi >= need ? "Fair" : "Poor"; };
  float sunH;                                   // sine of the sun's height here
  {
    time_t now2 = time(nullptr); struct tm u; gmtime_r(&now2, &u);
    float doy = u.tm_yday + (u.tm_hour + u.tm_min / 60.0f) / 24.0f;
    float decl = -23.44f * cosf(2 * PI / 365.0f * (doy + 10)) * PI / 180;
    float sunLon = -15.0f * (u.tm_hour + u.tm_min / 60.0f - 12) * PI / 180;
    if (s_wx.haveLoc) {
      float la = s_wx.lat * PI / 180, lo = s_wx.lon * PI / 180;
      sunH = sinf(la) * sinf(decl) + cosf(la) * cosf(decl) * cosf(lo - sunLon);
    } else { struct tm l; localtime_r(&now2, &l); sunH = (l.tm_hour >= 7 && l.tm_hour < 17) ? 0.5f : (l.tm_hour >= 19 || l.tm_hour < 5) ? -0.5f : 0.0f; }
  }
  bool night = sunH < -0.1f, day = sunH > 0.1f;          // in between: dusk or dawn (the grey line)
  out[0] = day ? "Poor" : kp >= 4 ? "Poor" : night ? (kp < 3 ? "Good" : "Fair") : "Fair";
  out[1] = day ? (kp >= 5 ? "Poor" : "Local") : kp >= 5 ? "Poor" : night ? (kp < 4 ? "Good" : "Fair") : "Fair";
  out[2] = kp >= 5 ? "Fair" : "Good";
  out[3] = q(70); out[4] = q(100); out[5] = q(120);
  return true;
}

// a copy of everything above for the OLED's pages (oled.cpp), taken from its own task
#include "oled_data.h"
int msgUnreadTotal(); int comsUnread();
void deskSnapshot(DeskSnap & d)
{
  d.wxOk = s_wx.code >= 0;
  d.temp = s_wx.temp; d.hi = s_wx.hi; d.lo = s_wx.lo;
  strlcpy(d.cond, d.wxOk ? wxText(s_wx.code) : "", sizeof(d.cond));
  strlcpy(d.city, s_wx.city, sizeof(d.city));
  d.tempsN = s_tempsN; memcpy(d.temps, s_temps, sizeof(d.temps));
  auto cp = [](DeskSeries & o, const FieldSeries & f) { o.n = f.n; memcpy(o.v, f.v, sizeof(o.v)); memcpy(o.ok, f.ok, sizeof(o.ok)); };
  cp(d.wind, s_fWind); cp(d.gust, s_fGust); cp(d.hum, s_fHum); cp(d.cape, s_fCape); cp(d.thun, s_fThun); cp(d.duct, s_fDuct); cp(d.kp, s_fKp);
  d.haveNow = s_fHaveNow; d.windNow = s_fNow[0]; d.gustNow = s_fNow[1]; d.windDir = s_fNow[2]; d.rh = s_fNow[3]; d.dew = s_fNow[4]; d.inHg = s_fInHg;
  d.sfi = s_fSfi; strlcpy(d.xray, s_fXray, sizeof(d.xray));
  d.hfOk = hfRatings(d.hf);
  d.alertN = s_fAlertN;
  d.newsN = s_newsCount; for (int i = 0; i < s_newsCount && i < 6; ++i) strlcpy(d.news[i], s_news[i], sizeof(d.news[0]));
  for (int i = 0; i < 3; ++i) strlcpy(d.alert[i], s_fAlert[i], sizeof(d.alert[i]));
  d.unread = msgUnreadTotal() + comsUnread();
}

static int drawFieldPanel(Canvas * cv, Rect r, int x, int y, int bottom)
{   // (bottom: where the news and stock lines start; it gives up the Kp caption, then the alerts line, to fit)
  char b[96];
  const RGB888 red = gColors >= 8 ? themePal(6) : T.text, green = gColors >= 8 ? themePal(7) : T.accent, cyan = gColors >= 8 ? themePal(5) : T.accent;
  int colW = (PANEL_W - 30) / 2, gw = colW - 4, gh = 24;
  int x2 = x + colW + 10;
  cv->setPenColor(T.text); cv->setBrushColor(T.win);
  cv->drawLine(x, y - 3, r.X2 - 10, y - 3);
  // row 1: wind | humidity
  if (s_fHaveNow) snprintf(b, sizeof(b), "Wind %d mph %s, gust %d", s_fNow[0], compass(s_fNow[2]), s_fNow[1]);
  else snprintf(b, sizeof(b), "Wind (mph)");
  cv->drawText(&FONT_std_12, x, y, b);
  if (s_fHaveNow) snprintf(b, sizeof(b), "Humidity %d%%  dew %d\xB0", s_fNow[3], s_fNow[4]); else snprintf(b, sizeof(b), "Humidity (%%)");
  cv->drawText(&FONT_std_12, x2, y, b);
  y += 14;
  int wmax = imax(15, seriesMax(s_fGust, seriesMax(s_fWind, 15)) + 2);
  drawMini(cv, x, y, gw, gh, s_fGust, 0, wmax, T.face, true);       // gusts as grey bars
  drawMini(cv, x, y, gw, gh, s_fWind, 0, wmax, T.accent, false);    // wind as the line
  drawMini(cv, x2, y, gw, gh, s_fHum, 0, 100, cyan, false);
  y += gh + 5;
  // row 2: storms (CAPE bars, red ticks = thunderstorm in that 3 h) | tropo ducting
  int capeMax = seriesMax(s_fCape, 0), thunN = 0;
  for (int i = 0; i < s_fThun.n; ++i) thunN += s_fThun.ok[i] && s_fThun.v[i];
  if (thunN) snprintf(b, sizeof(b), "Storms: %d thunder spells", thunN);
  else snprintf(b, sizeof(b), capeMax >= 1000 ? "Storms: unstable air" : "Storms: none in 4 days");
  cv->drawText(&FONT_std_12, x, y, b);
  int dl = seriesLast(s_fDuct);
  const char * tro = dl == -99999 ? "Tropo: -" : dl <= -157 ? "Tropo: DUCTING" : dl <= -79 ? "Tropo: enhanced" : dl >= 0 ? "Tropo: sub-refractive" : "Tropo: normal";
  if (dl != -99999) snprintf(b, sizeof(b), "%s %d", tro, dl); else snprintf(b, sizeof(b), "%s", tro);
  cv->drawText(&FONT_std_12, x2, y, b);
  y += 14;
  drawMini(cv, x, y, gw, gh, s_fCape, 0, imax(1000, capeMax), RGB888(255, 170, 0), true);
  if (s_fThun.n > 1) {                                              // the thunder spells, as red marks along the top
    cv->setBrushColor(red);
    for (int i = 0; i < s_fThun.n; ++i) if (s_fThun.ok[i] && s_fThun.v[i]) {
      int x1 = x + 1 + i * (gw - 2) / s_fThun.n, xx2 = x + (i + 1) * (gw - 2) / s_fThun.n;
      cv->fillRectangle(x1, y + 1, imax(x1 + 1, xx2 - 1), y + 6);
    }
  }
  // ducting: N/km, normal about -40; the red line is -157 (a duct), green -79 (enhanced)
  int dlo = imin(-180, seriesMin(s_fDuct, -60) - 10), dhi = imax(0, seriesMax(s_fDuct, -20) + 10);
  drawMini(cv, x2, y, gw, gh, s_fDuct, dlo, dhi, T.accent, false, -157, red);
  { cv->setPenColor(green); int yy = y + gh - 2 - (-79 - dlo) * (gh - 4) / (dhi - dlo); if (-79 > dlo && -79 < dhi) for (int k = x2 + 1; k < x2 + gw; k += 3) cv->setPixel(k, yy); }
  y += gh + 5;
  // row 3: space weather + Kp history
  cv->setPenColor(T.text); cv->setBrushColor(T.win);
  int kp10 = seriesLast(s_fKp);
  std::string sw = "Sun:";
  if (s_fSfi > 0) { snprintf(b, sizeof(b), " SFI %d", s_fSfi); sw += b; }
  if (kp10 != -99999) { snprintf(b, sizeof(b), "  Kp %.1f", kp10 / 10.0); sw += b; }
  if (s_fXray[0]) { sw += "  X-ray "; sw += s_fXray; }
  if (sw == "Sun:") sw = "Sun: looking it up...";
  cv->drawText(&FONT_std_12, x, y, sw.c_str());
  // HF bands in one row across the graph (hfRatings: the same as the OLED shows):
  // the band on top, its rating under it; Good ones filled in, Poor ones in red
  const int GW = PANEL_W - 22;
  const char * hf[6];
  if (hfRatings(hf)) {
    static const char * BAND[6] = { "160m", "80m", "40m", "20m", "15m", "10m" };
    const fabgl::FontInfo * f = &FONT_std_12;
    for (int i = 0; i < 6; ++i) {
      int cx1 = x + i * GW / 6, cx2 = x + (i + 1) * GW / 6 - 2, cw = cx2 - cx1, ry = y + 13;
      cv->setPenColor(T.text); cv->setBrushColor(T.win);
      cv->drawText(f, cx1 + (cw - cv->textExtent(f, BAND[i])) / 2, ry, BAND[i]);
      bool good = !strcmp(hf[i], "Good"), poor = !strcmp(hf[i], "Poor");
      RGB888 fill = gColors >= 8 ? green : T.text;
      if (good) { cv->setBrushColor(fill); cv->fillRectangle(cx1, ry + 13, cx2, ry + 25); cv->setPenColor(T.win); cv->setBrushColor(fill); }
      else if (poor) cv->setPenColor(red);
      cv->drawText(f, cx1 + (cw - cv->textExtent(f, hf[i])) / 2, ry + 13, hf[i]);
      cv->setPenColor(T.text); cv->setBrushColor(T.win);
    }
    y += 26;
  }
  y += 14;
  drawMini(cv, x, y, GW, 16, s_fKp, 0, 90, kp10 >= 50 ? red : T.accent, true, 50, red);
  cv->setPenColor(T.text); cv->setBrushColor(T.win);
  bool caption = y + 63 <= bottom, alerts = y + 48 <= bottom || s_fAlertN > 0;   // (a real alert beats the stock line)
  if (caption) {                                            // what the graph is
    std::string lab = "Kp, last 4 days. Over the red line (5): storm, HF fades";
    while (lab.size() > 8 && cv->textExtent(&FONT_std_12, lab.c_str()) > GW) lab.pop_back();
    cv->drawText(&FONT_std_12, x, y + 18, lab.c_str());
  }
  y += caption ? 33 : 18;
  // row 4: NWS alerts
  if (!alerts) y -= 15;                                     // (no room: left out)
  else if (s_fAlertN == -1) cv->drawText(&FONT_std_12, x, y, "Alerts: looking them up...");
  else if (s_fAlertN == -2) cv->drawText(&FONT_std_12, x, y, "Alerts: NWS not reachable (US only)");
  else if (s_fAlertN == 0) cv->drawText(&FONT_std_12, x, y, "Alerts: none from the National Weather Service");
  else for (int i = 0; i < s_fAlertN && i < 1; ++i) {            // one line: the first alert (+ how many more)
    cv->setPenColor(red);
    std::string a = std::string("ALERT: ") + s_fAlert[i], more = s_fAlertN > 1 ? " (+" + std::to_string(s_fAlertN - 1) + ")" : "";
    while (a.size() > 6 && cv->textExtent(&FONT_std_12, (a + more).c_str()) > PANEL_W - 22) a.pop_back();
    a += more;
    cv->drawText(&FONT_std_12, x, y, a.c_str());
  }
  cv->setPenColor(T.text);
  y += 15;
  // row 5: this board's own readings, live
  if (rf::gSpec && rf::radioOk()) {
    std::lock_guard<std::mutex> lk(rf::gMx);
    if (rf::meshListening()) { int se, he; rf::meshCounts(se, he); snprintf(b, sizeof(b), "900 MHz: Coms mesh listening, %d sent, %d heard", se, he); }
    else if (rf::mode() == rf::Mode::Off) snprintf(b, sizeof(b), "900 MHz: radio idle (open RF Sweep)");
    else snprintf(b, sizeof(b), "900 MHz: noise %.0f dBm, busy %.1f%%", rf::gSpec->noiseFloor, rf::gSpec->occupancy * 100);
  } else snprintf(b, sizeof(b), "900 MHz: no radio");
  std::string ln = b;
  if (rf::gGnss.present) { snprintf(b, sizeof(b), "   GPS %s %d", rf::gGnss.fix ? "fix," : "no fix,", rf::gGnss.sats); ln += b; ln += " sats"; }
  cv->drawText(&FONT_std_12, x, y, ln.c_str());
  y += 15;
  return y;
}
#endif

// ---- the news and stock lines: every item in one loop ("item   |   item   |   ..."), gliding 2 pixels every
// 100 ms without stopping, round and round. The tag (NEWS / STOCKS) shows the direction; tapping it turns the
// flow round right where it is (remembered).
struct Ticker {
  const char * fwd, * back, * pref;           // tag text each way, and where the direction is remembered
  const char * items; int stride; int * count; volatile int * ver;   // item h is items + h * stride
  Rect rect = Rect(0, 0, -1, -1);
  bool rev = false, loaded = false;
  std::string str;                            // the loop: all items with separators
  std::vector<uint8_t> w;                     // each letter's width (worked out once per set of items)
  std::vector<uint8_t> head;                  // which item each letter belongs to (the dots under the tag)
  int built = -1, idx = 0, px = 0;            // the version the loop was built from; the letter at the left edge
  Ticker(const char * f, const char * b, const char * p, const char * it, int st, int * n, volatile int * v)
    : fwd(f), back(b), pref(p), items(it), stride(st), count(n), ver(v) {}
  const char * tag() const { return rev ? back : fwd; }
};
void deskStocksFromPage(const char * t)
{
  s_stkCount = 0;
  if (gSet.newsOn) while (*t && s_stkCount < 12) {
    const char * e = strchr(t, '\n');
    size_t n = e ? (size_t)(e - t) : strlen(t);
    if (n) snprintf(s_stk[s_stkCount++], sizeof(s_stk[0]), "%.*s", (int)(n < 40 ? n : 40), t);
    t = e ? e + 1 : t + n;
  }
  s_stkVer++;
  s_wxVer++;
}
static Ticker s_newsT("< NEWS", "NEWS >", "newsrev", &s_news[0][0], sizeof(s_news[0]), &s_newsCount, &s_newsVer);
static Ticker s_stkT("< STOCKS", "STOCKS >", "stockrev", &s_stk[0][0], sizeof(s_stk[0]), &s_stkCount, &s_stkVer);
static int tickTextX(Canvas * cv, Ticker & t) { return t.rect.X1 + 9 + cv->textExtent(&FONT_std_12, "< STOCKS") + 12; }
static void tickBuild(Canvas * cv, Ticker & t)
{
  if (t.built == *t.ver) return;
  t.built = *t.ver;
  t.str.clear(); t.w.clear(); t.head.clear();
  static const char * SEP = "   |   ";
  for (int h = 0; h < *t.count; ++h) {
    std::string part = std::string(t.items + h * t.stride) + SEP;
    for (char c : part) {
      char cs[2] = { c, 0 };
      t.str += c;
      t.w.push_back((uint8_t)imax(1, cv->textExtent(&FONT_std_12, cs)));
      t.head.push_back((uint8_t)h);
    }
  }
  t.idx = 0; t.px = 0;
}
static void drawTicker(Canvas * cv, Ticker & t)
{
  Rect k = t.rect;
  if (k.X2 <= k.X1) return;
  const fabgl::FontInfo * f = &FONT_std_12;
  cv->setBrushColor(T.win);
  cv->fillRectangle(k.X1, k.Y1, k.X2, k.Y2);
  if (!*t.count) return;
  tickBuild(cv, t);
  int n = t.str.size();
  if (!n) return;
  if (t.idx >= n) { t.idx = 0; t.px = 0; }
  int xs = tickTextX(cv, t), xe = k.X2 - 8, y = k.Y1 + 2;
  std::string vis;                                  // from the left-edge letter round the loop to the right edge
  int w = -t.px;
  for (int i = t.idx, c = 0; c < n && xs + w < xe; ++c, i = (i + 1) % n) { vis += t.str[i]; w += t.w[i]; }
  cv->setPenColor(T.text); cv->setBrushColor(T.win);
  cv->drawText(f, xs - t.px, y, vis.c_str());
  cv->setBrushColor(T.win);                         // tidy edges: letters sliding in and out
  cv->fillRectangle(k.X1, k.Y1, xs - 1, k.Y2);
  cv->fillRectangle(xe + 1, k.Y1, k.X2, k.Y2);
  int x0 = k.X1 + 9, tw = cv->textExtent(f, t.tag());      // the tag
  cv->setBrushColor(T.accent); cv->setPenColor(T.accentText);
  cv->fillRectangle(x0 - 3, k.Y1 + 1, x0 + tw + 2, k.Y2 - 1);
  cv->drawText(f, x0, k.Y1 + 2, t.tag());
  cv->setBrushColor(T.win); cv->setPenColor(T.text);
  int cur = t.head[t.idx], step = *t.count > 8 ? 4 : 6;
  for (int i = 0; i < *t.count; ++i) {              // little dots under the tag: the item at the left edge
    int dx = x0 + i * step - 1;
    if (i == cur) cv->fillRectangle(dx, k.Y2 - 1, dx + step - 3, k.Y2); else cv->drawLine(dx, k.Y2, dx + step - 3, k.Y2);
  }
}
static Rect tickerTagRect(Canvas * cv, Ticker & t)
{
  if (t.rect.X2 <= t.rect.X1) return Rect(0, 0, -1, -1);
  int x0 = t.rect.X1 + 9;
  return Rect(x0 - 3, t.rect.Y1, x0 + cv->textExtent(&FONT_std_12, t.tag()) + 2, t.rect.Y2);
}
static void tickerTurn(Ticker & t)
{
  t.rev = !t.rev;                                   // the flow turns round where it is
  s_prefs.putBool(t.pref, t.rev);
}
// every 100 ms; true when the line moved and needs redrawing
static bool tickerStep(Canvas * cv, Ticker & t)
{
  if (!t.loaded) { t.loaded = true; t.rev = s_prefs.getBool(t.pref, false); }
  if (!*t.count || t.rect.X2 <= t.rect.X1) return false;
  tickBuild(cv, t);
  int n = t.str.size();
  if (!n) return false;
  if (t.idx >= n) { t.idx = 0; t.px = 0; }
  if (!t.rev) {                                     // gliding left
    t.px += 2;
    while (t.px >= t.w[t.idx]) { t.px -= t.w[t.idx]; t.idx = (t.idx + 1) % n; }
  } else {                                          // gliding right
    t.px -= 2;
    while (t.px < 0) { t.idx = (t.idx + n - 1) % n; t.px += t.w[t.idx]; }
  }
  return true;
}
// both lines together: the area they cover (for repaints)
static Rect newsTickerRect()
{
  Rect a = s_newsT.rect, b = s_stkT.rect;
  if (b.X2 <= b.X1) return a;
  if (a.X2 <= a.X1) return b;
  return Rect(imin(a.X1, b.X1), imin(a.Y1, b.Y1), imax(a.X2, b.X2), imax(a.Y2, b.Y2));
}
static void drawNewsTicker(Canvas * cv) { drawTicker(cv, s_newsT); drawTicker(cv, s_stkT); }

#ifdef TIDYOS_HTML5
// a little resource box under the news: uptime, memory, network, storage (as many rows as fit above the map)
static void drawDeskStats(Canvas * cv, int x, int y, int xr, int yMax)
{
  // compact: the heading shares its line with uptime and CPU, and memory / storage are little bar graphs
  // side by side, so it all fits in the room above the map
  const fabgl::FontInfo * f = &FONT_std_12;
  const int LH = 14;
  if (y + LH + 4 > yMax) return;
  cv->setPenColor(T.text);
  cv->drawLine(x, y, xr, y);
  y += 3;
  cv->setBrushColor(T.win);
  char v[96];
  // 1: System Info:  up 2m  240 MHz  browser on
  unsigned long up = (unsigned long)(esp_timer_get_time() / 1000000ULL);
  unsigned d = up / 86400, h = up / 3600 % 24, m = up / 60 % 60;
  char ut[24];
  if (d) snprintf(ut, sizeof(ut), "%ud %uh", d, h); else if (h) snprintf(ut, sizeof(ut), "%uh %um", h, m); else snprintf(ut, sizeof(ut), "%um", m);
  cv->setPenColor(T.accent); cv->drawText(f, x, y, "System Info:");
  y += LH;
  if (y + LH > yMax) return;
  // UpTime: 2m   CPU 240 MHz   browser on
  cv->setPenColor(T.accent); cv->drawText(f, x, y, "UpTime:");
  int tx = x + cv->textExtent(f, "UpTime:") + 6;
  snprintf(v, sizeof(v), "%s   CPU %u MHz   %s", ut, (unsigned)getCpuFrequencyMhz(), screenViewer() ? "browser on" : "no browser");
  if (tx + cv->textExtent(f, v) > xr) snprintf(v, sizeof(v), "%s   CPU %u MHz", ut, (unsigned)getCpuFrequencyMhz());
  cv->setPenColor(T.text); cv->drawText(f, tx, y, v);
  y += LH;
  // a key, a little bar (how full) and what's free
  auto gauge = [&](int gx, int gw, const char * k, int64_t used, int64_t total, const char * freeTxt) {
    cv->setBrushColor(T.win);
    cv->setPenColor(T.accent); cv->drawText(f, gx, y, k);
    int bx = gx + cv->textExtent(f, k) + 4, bw = 40, by = y + 3, bh = 8;
    cv->setPenColor(T.text); cv->drawRectangle(bx, by, bx + bw - 1, by + bh - 1);
    int fill = total > 0 ? (int)((bw - 2) * (used > total ? total : used) / total) : 0;
    if (fill > 0) { cv->setBrushColor(used * 10 > total * 9 ? T.text : T.accent); cv->fillRectangle(bx + 1, by + 1, bx + fill, by + bh - 2); }
    cv->setBrushColor(T.win); cv->setPenColor(T.text);
    std::string t = freeTxt;
    int maxW = gx + gw - (bx + bw + 4);
    while (t.size() > 2 && cv->textExtent(f, t.c_str()) > maxW) t.resize(t.size() - 1);
    cv->drawText(f, bx + bw + 4, y, t.c_str());
  };
  auto sz = [](int64_t b, char * o, size_t n) {
    if (b >= 1000000000LL) snprintf(o, n, "%.1fG", b / 1e9); else if (b >= 1000000LL) snprintf(o, n, "%.0fM", b / 1e6); else snprintf(o, n, "%uK", (unsigned)(b / 1024));
  };
  // storage, looked at once a minute: the board's flash and the SD card
  static int64_t flT = 0, flU = 0, sdT = 0, sdU = 0; static uint32_t stAt = 0; static bool stSD = false;
  if (!stAt || millis() - stAt > 60000 || stSD != gSDMounted) {
    stAt = millis() | 1; stSD = gSDMounted; flT = flU = sdT = sdU = 0;
    int64_t t = 0, u = 0;
    if (internalFSInfo(t, u)) { flT = t; flU = u; }
    t = u = 0;
    if (gSDMounted && fabgl::FileBrowser::getFSInfo(fabgl::DriveType::SDCard, 0, &t, &u)) { sdT = t; sdU = u; }
  }
  if (y + LH > yMax) return;
  // 2: Ram [###  ] 24K free     Flash [##   ] 300K free
  int half = (xr - x) / 2;
  size_t rt = heap_caps_get_total_size(MALLOC_CAP_INTERNAL), rf = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);   // (the board's own RAM, as on the taskbar)
  char a[16], b[40];
  snprintf(b, sizeof(b), "%uK free", (unsigned)(rf / 1024));
  gauge(x, half - 6, "Ram", (int64_t)(rt - rf), (int64_t)rt, b);
  if (flT > 0) { sz(flT - flU, a, sizeof(a)); snprintf(b, sizeof(b), "%s free", a); gauge(x + half, half, "Flash", flU, flT, b); }
  else if (sdT > 0) { sz(sdT - sdU, a, sizeof(a)); snprintf(b, sizeof(b), "%s free", a); gauge(x + half, half, "SD", sdU, sdT, b); }
  y += LH;
  if (y + LH > yMax) return;
  // 3: the Wi-Fi it's on (signal, address), else the hotspot
  cv->setBrushColor(T.win);
  if (WiFi.status() == WL_CONNECTED) {
    IPAddress ip = WiFi.localIP();
    int rs = WiFi.RSSI();
    const char * q = rs > -60 ? "strong" : rs > -72 ? "good" : rs > -82 ? "weak" : "poor";
    snprintf(v, sizeof(v), "%u.%u.%u.%u  %d dBm %s", ip[0], ip[1], ip[2], ip[3], rs, q);
  } else if (screenApOn()) snprintf(v, sizeof(v), "Hotspot 10.1.1.250 (%d joined)", (int)WiFi.softAPgetStationNum());
  else snprintf(v, sizeof(v), "Not connected");
  cv->setPenColor(T.accent); cv->drawText(f, x, y, "Net");
  cv->setPenColor(T.text); cv->drawText(f, x + cv->textExtent(f, "Flash") + 6, y, v);
  y += LH;
  if (y + LH > yMax) return;
  // 4 (if there's room): the SD card, when the flash bar took the slot above
  if (flT > 0 && sdT > 0) { sz(sdT - sdU, a, sizeof(a)); char c2[24]; snprintf(c2, sizeof(c2), "%s free", a); gauge(x, half - 6, "SD", sdU, sdT, c2); }
}
#endif

static void drawDeskPanel(Canvas * cv)
{
  Rect r = deskPanelRect();
  cv->setBrushColor(T.win);
  // everything but the map: the map paints every one of its own pixels, so it's drawn over in place. (Blanking it
  // first left it empty for a moment while it was redrawn, and the browser could catch a line of it like that.)
  cv->fillRectangle(r.X1, r.Y1, r.X2, r.Y2 - 126);
  cv->fillRectangle(r.X1, r.Y2 - 3, r.X2, r.Y2);
  cv->setPenColor(T.text);
  cv->drawRectangle(r.X1, r.Y1, r.X2, r.Y2);
  int x = r.X1 + 10, y = r.Y1 + 6;
  char b[96];
  time_t now = time(nullptr);
  cv->setPenColor(T.text); cv->setBrushColor(T.win);
  if (now < 1600000000) {
    cv->fillRectangle(r.X1 + 1, r.Y2 - 126, r.X2 - 1, r.Y2 - 3);    // (no map yet)
    cv->drawText(&FONT_std_16, x, y + 6, "Waiting for the clock...");
    return;
  }
  struct tm t; localtime_r(&now, &t);
  static const char * DAY[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
  static const char * MON[12] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
  snprintf(b, sizeof(b), "%d:%02d %s", t.tm_hour % 12 == 0 ? 12 : t.tm_hour % 12, t.tm_min, t.tm_hour < 12 ? "AM" : "PM");
  cv->drawText(&FONT_std_24, x, y, b);
  const int clockW = cv->textExtent(&FONT_std_24, b) + 2;    // (the music buttons sit evenly after it)
  y += 30;
  snprintf(b, sizeof(b), "%s, %s %d, %d", DAY[t.tm_wday % 7], MON[t.tm_mon % 12], t.tm_mday, t.tm_year + 1900);
  cv->drawText(&FONT_std_14, x, y, b);
#ifdef TIDYOS_HTML5
  {                                                          // MP3, volume - / +, next: evenly between the time and the drop box
    int left = x + clockW, right = r.X2 - 92;               // the space between the time and the drop box
    const int D = 17, mw = 42, by = r.Y1 + 10;               // round buttons (Music a pill), 17 px: an odd size draws a round circle
    // the same space everywhere: time | Music | - | + | N | drop box
    int g = imax(2, (right - left - (mw + 3 * D)) / 5);
    int bx = left + g + imax(0, (right - left - (mw + 3 * D) - 5 * g) / 2);
    s_mp3Btn    = Rect(bx, by, bx + mw - 1, by + D - 1);
    s_volDnBtn  = Rect(s_mp3Btn.X2 + 1 + g, by, s_mp3Btn.X2 + g + D, by + D - 1);
    s_volUpBtn  = Rect(s_volDnBtn.X2 + 1 + g, by, s_volDnBtn.X2 + g + D, by + D - 1);
    s_nextBtn   = Rect(s_volUpBtn.X2 + 1 + g, by, s_volUpBtn.X2 + g + D, by + D - 1);
    bool on = musicQuickPlaying();
    auto btn = [&](const Rect & q, const char * t, bool hot) {
      int w = q.width(), h = q.height(), cy = q.Y1 + h / 2;
      RGB888 fill = hot ? T.accent : T.face;
      // a circle, or a pill: two half-circle ends joined by a box
      cv->setPenColor(T.shadow); cv->setBrushColor(fill);
      cv->fillEllipse(q.X1 + h / 2, cy, h, h); cv->drawEllipse(q.X1 + h / 2, cy, h, h);
      if (w > h) {
        cv->fillEllipse(q.X2 - h / 2, cy, h, h); cv->drawEllipse(q.X2 - h / 2, cy, h, h);
        cv->fillRectangle(q.X1 + h / 2, q.Y1, q.X2 - h / 2, q.Y2);
        cv->drawLine(q.X1 + h / 2, q.Y1, q.X2 - h / 2, q.Y1);
        cv->drawLine(q.X1 + h / 2, q.Y2, q.X2 - h / 2, q.Y2);
      }
      cv->setPenColor(hot ? T.accentText : T.text);
      cv->drawText(&FONT_std_12, (q.X1 + q.X2 + 1) / 2 - cv->textExtent(&FONT_std_12, t) / 2, cy - 6, t);
    };
    if (s_mp3Btn.X1 > left) {                                // (room for them beside the time)
      btn(s_mp3Btn, "Music", on);
      btn(s_volDnBtn, "-", false);
      btn(s_volUpBtn, "+", false);
      btn(s_nextBtn, "N", false);
    } else s_mp3Btn = s_volDnBtn = s_volUpBtn = s_nextBtn = Rect(0, 0, -1, -1);
    cv->setBrushColor(T.win);
  }
  {                                                          // the drop box, right of the time
    int bx1 = r.X2 - 92, by1 = r.Y1 + 6, bx2 = r.X2 - 8, by2 = r.Y1 + 34;
    cv->setPenColor(T.text);
    for (int k = bx1; k < bx2; k += 6) { cv->drawLine(k, by1, imin(k + 3, bx2), by1); cv->drawLine(k, by2, imin(k + 3, bx2), by2); }
    for (int k = by1; k < by2; k += 6) { cv->drawLine(bx1, k, bx1, imin(k + 3, by2)); cv->drawLine(bx2, k, bx2, imin(k + 3, by2)); }
    if (panNoteOn()) {                                      // what a music button just did
      char l2[100]; strlcpy(l2, s_panNote2, sizeof(l2));
      while (strlen(l2) > 3 && cv->textExtent(&FONT_std_12, l2) > bx2 - bx1 - 10) { l2[strlen(l2) - 4] = 0; strlcat(l2, "...", sizeof(l2)); }
      cv->setPenColor(T.accent);
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 1, s_panNote1);
      cv->setPenColor(T.text);
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 14, l2);
    } else if (dropNoteOn()) {                              // just arrived: say where it went
      char l1[24], l2[100];
      if (s_dropNoteN > 1) snprintf(l1, sizeof(l1), "%d added to Incoming", s_dropNoteN);
      else strlcpy(l1, "Added to Incoming", sizeof(l1));
      while (strlen(l1) > 3 && cv->textExtent(&FONT_std_12, l1) > bx2 - bx1 - 10) l1[strlen(l1) - 1] = 0;
      strlcpy(l2, s_dropNote, sizeof(l2));
      while (strlen(l2) > 3 && cv->textExtent(&FONT_std_12, l2) > bx2 - bx1 - 10) { l2[strlen(l2) - 4] = 0; strlcat(l2, "...", sizeof(l2)); }
      cv->setPenColor(T.accent);
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 1, l1);
      cv->setPenColor(T.text);
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 14, l2);
    } else {
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 1, "Drop files here");
      cv->drawText(&FONT_std_12, bx1 + 6, by1 + 14, gSDMounted ? "to the SD card" : "to the board");
    }
  }
#endif
  y += 24;
  // weather
  cv->drawLine(x, y - 4, r.X2 - 10, y - 4);
  if (s_wx.code >= 0) {
    snprintf(b, sizeof(b), "%d\xB0" "F  %s", s_wx.temp, wxText(s_wx.code));
    const fabgl::FontInfo * tf = (s_tempsN > 1 && cv->textExtent(&FONT_std_18, b) > 116) ? &FONT_std_14 : &FONT_std_18;
    while (s_tempsN > 1 && strlen(b) > 6 && cv->textExtent(tf, b) > 118) b[strlen(b) - 1] = 0;
    cv->drawText(tf, x, y, b);
    y += 24;
    snprintf(b, sizeof(b), "High %d\xB0  Low %d\xB0   %s", s_wx.hi, s_wx.lo, s_wx.city);
    while (strlen(b) > 10 && cv->textExtent(&FONT_std_12, b) > (s_tempsN > 1 ? 116 : PANEL_W - 22)) b[strlen(b) - 1] = 0;
    cv->drawText(&FONT_std_12, x, y, b);
    if (s_tempsN > 1) drawTempGraph(cv, r.X2 - 112, y - 23, 102, 26);
    y += 18;
  } else if (s_wx.err[0]) {
    cv->drawText(&FONT_std_14, x, y, "Weather unavailable");
    cv->drawText(&FONT_std_12, x, y + 20, s_wx.err);
    y += 42;
  } else {
#ifdef TIDYOS_HTML5
    if (!netConnected()) {              // on the hotspot only: nothing to look things up with
      cv->drawText(&FONT_std_14, x, y, "No Wi-Fi internet yet");
      cv->drawText(&FONT_std_12, x, y + 18, "Weather, temperatures and headlines need Wi-Fi:");
      cv->drawText(&FONT_std_12, x, y + 31, "Settings > Find networks > Connect.");
      y += 4;
    } else
    cv->drawText(&FONT_std_14, x, y, screenViewer() ? "Weather: looking it up..." : "Weather: shows with the browser open");
#else
    cv->drawText(&FONT_std_14, x, y, "Weather shows in the browser edition.");
#endif
    y += 42;
  }
  if (!gSet.tidyPanel) {
    // ---- the Pro panel: field conditions, then the news (and stocks, when there's room) just above the map
    s_affBtn = Rect(0, 0, -1, -1);                           // (the TidyOS panel's >> button isn't here)
    y = drawFieldPanel(cv, r, x, y, r.Y2 - 143 - (s_newsCount ? 17 : 0) - (s_stkCount ? 17 : 0) - 2);
    cv->setPenColor(T.text); cv->setBrushColor(T.win);
    int ny = r.Y2 - 143;                                     // the news line's top
    if (s_newsCount) { s_newsT.rect = Rect(r.X1 + 1, ny, r.X2 - 1, ny + 16); drawTicker(cv, s_newsT); }
    else s_newsT.rect = Rect(0, 0, -1, -1);
    int sy = s_newsCount ? ny - 17 : ny;
    if (s_stkCount && y <= sy - 2) { s_stkT.rect = Rect(r.X1 + 1, sy, r.X2 - 1, sy + 16); drawTicker(cv, s_stkT); }
    else s_stkT.rect = Rect(0, 0, -1, -1);
    if (!s_newsCount && !s_stkCount) cv->drawText(&FONT_std_12, x, r.Y2 - 140, "Grey line (HF propagation): day / night now");
  } else {
    // ---- the TidyOS panel (the Switches app's "Desktop panel"): world times, the affirmation, news and
    // stock lines, and the System Info box
    cv->drawLine(x, y - 2, r.X2 - 10, y - 2);
    y += 2;
    cv->setPenColor(T.accent);
    cv->drawText(&FONT_std_12, x, y, "World Time:");
    cv->setPenColor(T.text);
    y += 15;
    static const char * Z[3][2] = { { "Moscow", "MSK-3" }, { "Los Angeles", "PST8PDT,M3.2.0,M11.1.0" }, { "Tokyo", "JST-9" } };
    for (int i = 0; i < 3; ++i) {
      struct tm w; zoneTime(Z[i][1], now, w);
      cv->drawText(&FONT_std_14, x, y, Z[i][0]);
      snprintf(b, sizeof(b), "%d:%02d %s  %.3s", w.tm_hour % 12 == 0 ? 12 : w.tm_hour % 12, w.tm_min, w.tm_hour < 12 ? "AM" : "PM", DAY[w.tm_wday % 7]);
      int tw = cv->textExtent(&FONT_std_14, b);
      int tempW = cv->textExtent(&FONT_std_14, "-00\xB0");               // the temperature column on the right
      cv->drawText(&FONT_std_14, r.X2 - 12 - tempW - 12 - tw, y, b);
      if (s_cityHave) {
        char tb[12]; snprintf(tb, sizeof(tb), "%d\xB0", s_cityT[i]);
        cv->drawText(&FONT_std_14, r.X2 - 12 - cv->textExtent(&FONT_std_14, tb), y, tb);
      }
      y += 19;
    }
    // affirmation of the day, word-wrapped
    y += 4;
    cv->drawLine(x, y - 4, r.X2 - 10, y - 4);
    if (s_affDay != t.tm_yday) { s_affDay = t.tm_yday; s_affShown = 1; }
    s_affBtn = Rect(r.X2 - 40, y - 1, r.X2 - 10, y + 15);                     // the >> button
    cv->setBrushColor(T.face);
    cv->fillRectangle(s_affBtn.X1, s_affBtn.Y1, s_affBtn.X2, s_affBtn.Y2);
    cv->setPenColor(T.text);
    cv->drawRectangle(s_affBtn.X1, s_affBtn.Y1, s_affBtn.X2, s_affBtn.Y2);
    cv->setBrushColor(T.face);
    cv->drawText(&FONT_std_12, s_affBtn.X1 + 8, s_affBtn.Y1 + 1, ">>");
    cv->setBrushColor(T.win);
    cv->setPenColor(T.accent);
    cv->drawText(&FONT_std_12, x, y + 1, "Daily affirmation:");
    cv->setPenColor(T.text);
    y += 16;
    int base = (t.tm_yday + t.tm_year) % NAFFIRM;
    for (int k = 0; k < s_affShown; ++k) {
      std::string a = AFFIRM[(base + k) % NAFFIRM];
      const fabgl::FontInfo * af = s_affShown == 1 ? &FONT_std_14 : &FONT_std_12;
      int lh = s_affShown == 1 ? 18 : 14;
      int maxW = PANEL_W - 22, lines = 0, maxLines = s_affShown == 1 ? 3 : 2;
      while (!a.empty() && lines < maxLines) {
        size_t cut = a.size();
        while (cv->textExtent(af, a.substr(0, cut).c_str()) > maxW) { size_t sp = a.rfind(' ', cut - 1); if (sp == std::string::npos || sp == 0) break; cut = sp; }
        cv->drawText(af, x, y, a.substr(0, cut).c_str());
        a = cut < a.size() ? a.substr(cut + 1) : "";
        y += lh; ++lines; maxW = PANEL_W - 22;
      }
      y += 3;
    }
    // news and stocks: one line each, gliding along (the desktop's timer moves them and redraws just that strip)
    if (s_newsCount || s_stkCount) cv->drawLine(x, y - 2, r.X2 - 10, y - 2);
    if (s_newsCount && y + 17 < r.Y2 - 127) {
      s_newsT.rect = Rect(r.X1 + 1, y + 1, r.X2 - 1, y + 17);
      drawTicker(cv, s_newsT);
      y += 18;
    } else s_newsT.rect = Rect(0, 0, -1, -1);
    if (s_stkCount && y + 17 < r.Y2 - 127) {
      s_stkT.rect = Rect(r.X1 + 1, y + 1, r.X2 - 1, y + 17);
      drawTicker(cv, s_stkT);
      y += 18;
    } else s_stkT.rect = Rect(0, 0, -1, -1);
#ifdef TIDYOS_HTML5
    drawDeskStats(cv, x, (s_newsCount || s_stkCount) ? y + 3 : y, r.X2 - 10, r.Y2 - 128);
#endif
  }
  // the map sits at the bottom
  drawWorldMap(cv, r.X1 + (PANEL_W - 288) / 2, r.Y2 - 124, now);
}
