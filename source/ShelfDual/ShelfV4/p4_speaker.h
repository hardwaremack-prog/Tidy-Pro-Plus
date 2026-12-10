// The Shelf on the ESP32-P4 7" board: its speaker (ES8311 codec + amplifier) plays MP3, WAV and MIDI
// files from the shelves. A player task on core 1 reads and decodes the file as it plays.
#pragma once
#if defined(SHELF_P4)
#include <Arduino.h>
#include <vector>

bool spkBegin();                                    // after the touch screen (it starts I2C)
bool spkOk();
String spkStatus();                                 // "Speaker ready" or why not
bool spkCanPlay(const String& name);                // .mp3 .wav .mid .midi
void spkPlayList(const std::vector<String>& paths, int index, bool shuffle);
void spkToggle();                                   // pause / play on
void spkNext();
void spkPrev();
void spkStop();
void spkSetVol(int pct);
int spkVol();
bool spkActive();                                   // a song is loaded (playing or paused)
bool spkPaused();
bool spkShuffle();
void spkSetShuffle(bool on);
String spkTitle();
String spkError();                                  // why the last song couldn't play ("" when fine)
void spkTime(uint32_t& posMs, uint32_t& lenMs);
int spkIndex();                                     // which song of the list (0-based), -1 when stopped
int spkCount();
uint32_t spkChanged();                              // goes up each time the song or state changes
#endif
