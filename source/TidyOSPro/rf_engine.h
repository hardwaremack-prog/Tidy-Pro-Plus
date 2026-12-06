// TidyOS Pro - the 900 MHz engine: the Heltec V4's SX1262 used as a receiver, plus its GNSS.
//
// The radio only ever listens here. It steps across 902-928 MHz in 200 kHz channels (the
// Wi-SUN / FAN channel plan Itron Riva and most 900 MHz AMI mesh networks use, 902.2-927.8 MHz),
// reading the SX1262's instantaneous RSSI. From that it builds:
//   - a live spectrum (average, peak and peak-hold per channel) and a waterfall
//   - the noise floor (the quietest quarter of the band) and band occupancy
//   - "busy" counts per channel: how often a channel was above noise + threshold (meter bursts)
//   - one-channel listening: burst counting and burst lengths at full speed
//   - an exposure estimate (power density) from the measured power and the antenna gain
//
// It measures signal strength at the radio, not a calibrated field strength. See rf_apps.h for
// how the exposure estimate is worked out and why it is only an estimate.
#pragma once
#include <Arduino.h>
#include <mutex>

namespace rf {

constexpr int   NCH     = 129;        // 902.2 ... 927.8 MHz
constexpr float F0      = 902.2f;
constexpr float STEP    = 0.2f;
constexpr int   WF_ROWS = 64;         // waterfall history (sweeps)
inline float chFreq(int ch) { return F0 + STEP * ch; }

enum class Mode : uint8_t { Off, Sweep, Listen, Mesh, TestTx, TestRx };   // Mesh: the 900 MHz Coms mesh (LoRa) while no RF app has the radio
                                                                         // TestTx / TestRx: Test Signal sending / hearing test packets

struct Settings {
  float antGainDbi   = 2.0f;    // stock Heltec V4 antenna is about 2 dBi; a Laird 902-928 whip is 3 dBi
  float frontEndDb   = 0.0f;    // correction for the V4's front-end (LNA) gain, from a calibration
  float attenDb      = 0.0f;    // an inline attenuator, if one is fitted
  float threshDb     = 10.0f;   // "busy" = this far above the noise floor
  int   dwellUs      = 1500;    // time on each channel per sweep (sweep mode)
};

// A signal heard during a sweep: neighbouring channels above noise + threshold in the same sweep count as one
// (a signal wider than 200 kHz). Kept in a ring; "seq" counts every hit ever, so each reader keeps its own place.
struct Hit {
  uint32_t atMs;                // millis() at the end of the sweep that heard it
  uint32_t epoch;               // wall-clock time (0 when the clock isn't set)
  uint8_t  ch;                  // strongest channel
  uint8_t  lo;                  // first channel it covered
  uint8_t  width;               // how many 200 kHz channels it covered
  int8_t   peakDbm;             // strongest sample (corrected)
  int8_t   noiseDbm;            // the noise floor then
};
constexpr int HIT_RING = 96;

struct Spectrum {
  float avg[NCH];               // dBm, average over the last sweep's samples
  float peak[NCH];              // dBm, highest sample in the last sweep
  float hold[NCH];              // dBm, peak hold since reset
  uint32_t busy[NCH];           // samples above noise + threshold, since reset
  uint32_t samples[NCH];        // samples taken, since reset
  double   linSum[NCH];         // sum of linear power (mW) of all samples, since reset (for the time average)
  float noiseFloor = -120;      // dBm: average of the quietest quarter of channels (last sweep)
  float bandPeak = -130;        // dBm: strongest sample of the last sweep
  int   bandPeakCh = 0;
  float occupancy = 0;          // 0..1: share of samples above threshold, last sweep
  bool  overload = false;       // last sweep had samples near the receiver's top end
  uint32_t sweeps = 0;          // since reset
  uint32_t sweepMs = 0;         // how long one sweep took
  uint32_t workMs = 0;          // of that, the radio's own work (tuning + listening); the rest went to other tasks
  uint32_t resetAt = 0;         // millis() at the last reset
  int8_t wf[WF_ROWS][NCH];      // waterfall: avg dBm per sweep, newest at wfHead-1
  int wfHead = 0;
  Hit hits[HIT_RING];           // signals heard (Band Watch), newest at (hitSeq - 1) % HIT_RING
  uint32_t hitSeq = 0;          // hits recorded since start-up (never reset, so readers can tell what's new)
};

struct Burst { uint32_t atMs; uint16_t lenMs; int8_t peakDbm; };
struct Listen {
  int ch = 64;
  float noise = -120;           // running noise estimate on this channel
  float now = -130;             // latest sample
  uint32_t bursts = 0, busyMs = 0, startedAt = 0;
  uint16_t hist[8] = {0};       // burst lengths: <2, <5, <10, <20, <50, <100, <250, >=250 ms
  Burst recent[32]; int recentN = 0, recentHead = 0;
  float trace[200]; int traceHead = 0;     // last 200 samples (~ every 5 ms), dBm
};

// Test Signal: short LoRa test packets ("TT", count, channel, power, board id) so another board can check what it
// hears. Its own sync word (0x2B), so Meshtastic and the Coms mesh ignore them.
struct TestCfg {
  int ch = 64;                  // the channel (fixed pattern; and what the receiver listens on)
  int bwKHz = 500;              // 500 or 125
  int outDbm = 2;               // roughly what leaves the antenna connector
  int pattern = 0;              // 0 one frequency, 1 hop around the band, 2 step up the band, 3 up and down the band
  int stepCh = 4;               // steps (2, 3): channels of 200 kHz at a time (1, 4 or 10)
  int everyMs = 1000;
};
struct TestPkt { uint32_t seq; uint32_t atMs; int8_t rssi; int8_t snr; uint8_t ch; int8_t txDbm; };
struct TestStats {
  // sending
  uint32_t sent = 0, txFail = 0, lastTxMs = 0; int txCh = 64;
  // hearing
  uint32_t heard = 0, lost = 0, bad = 0, lastSeq = 0, lastHeardMs = 0, firstSeq = 0; bool any = false;
  float rssi = 0, snr = 0, rssiMin = 0, rssiMax = -200, rssiSum = 0; uint16_t from = 0; int8_t fromDbm = 0;
  TestPkt recent[60]; int recentN = 0, recentHead = 0;
};
extern TestCfg   gTestCfg;      // set it, then setMode(TestTx / TestRx); after a change call testChanged()
extern TestStats gTest;         // guarded by gMx
void testChanged();             // settings changed: the radio picks them up (and the counts start again)
int  testChipDbm(int outDbm);   // what the radio chip is set to for that output (the V4's front end adds ~11 dB)
int  testOutMin();
int  testOutMax();

struct Gnss {
  bool present = false, fix = false;
  double lat = 0, lon = 0;
  float altM = 0, hdop = 99, speedKmh = 0, courseDeg = 0;
  int sats = 0, satsInView = 0;
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  uint32_t lastSentenceMs = 0, sentences = 0, fixAtMs = 0;
  int baud = 0, rxPin = -1;
};

extern Settings   gSettings;
extern Spectrum * gSpec;        // in PSRAM
extern Listen   * gListen;
extern Gnss       gGnss;
extern std::mutex gMx;          // guards gSpec, gListen, gGnss

void  powerDown();              // radio, front-end and GNSS off (before deep sleep)
bool  begin();                  // powers the radio; false = no radio found (its error is in lastError())
const char * lastError();
bool  radioOk();
void  setMode(Mode m, int ch = -1);
Mode  mode();
void  resetStats();
void  loadSettings();
void  saveSettings();

// corrected input power at the antenna connector, dBm (radio reading - front-end gain + attenuator)
inline float corrected(float rawDbm) { return rawDbm - gSettings.frontEndDb + gSettings.attenDb; }
// power density (mW/cm^2) of a plane wave that would put `dbm` into an antenna of gain `gDbi` at f MHz
float powerDensity(float dbm, float gDbi, float fMHz);
// FCC 47 CFR 1.1310 limits, mW/cm^2, 300-1500 MHz: general public f/1500, occupational f/300
inline float fccGeneral(float fMHz)      { return fMHz / 1500.0f; }
inline float fccOccupational(float fMHz) { return fMHz / 300.0f; }

// 900 MHz Coms mesh: the Shelf boards' LoRa text mesh (915.0 MHz, 125 kHz, SF9, CR 4/5, sync 0x12, 16-symbol
// preamble). The radio listens for it whenever it's wanted and no RF app (Sweep / Listen) is using the radio.
void  meshEnable(bool on);                                   // wanted or not
void  meshOnReceive(void (*fn)(const uint8_t *, size_t));    // called from the radio task for each packet heard
void  meshSend(const uint8_t * b, size_t n);                 // queued; goes out when the channel is clear
bool  meshListening();                                       // the radio is on the mesh right now
void  meshCounts(int & sent, int & heard);

// GNSS
bool gnssStart();               // looks for the module (once); true if NMEA is coming in
bool gnssFixed();

bool  gnssRunning();            // a GPS module was found and is being read
bool  wake();                  // start the radio if it isn't yet (the V3 starts it only when needed); radioOk()
}  // namespace rf

bool gnssPresent();             // for core.cpp: GPIO 39-42 are taken by the GNSS module
