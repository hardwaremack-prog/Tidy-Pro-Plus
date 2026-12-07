// TidyOS file sharing: a small web page (like Shelf Lite) for copying files to and
// from the SD card from any phone or computer on the same Wi-Fi.
#pragma once
#include <string>

void        fileServerSet(bool on);    // starts / stops it (and remembers the choice)
bool        fileServerOn();
bool        fileServerRunning();   // its task is up (sharing, or sending music/pictures to the browser)
bool        fileServerPause();     // Optimize: stop sharing to free memory (true if it was running)
std::string fileServerUrl();           // "http://192.168.1.40" or "" when off / no Wi-Fi
void        netMdnsRefresh();          // hotspot on/off: announce the .local name again
void        netMdnsBegin();            // tidyos.local (shared with printer search)
// Music / pictures in the browser: runs the file server without changing the sharing setting
void        fileServerMedia(bool on);
bool        fileServerMediaReady();         // fileServerMedia(true), then wait (briefly) until it is listening
std::string fileServerMediaPath(const std::string & file);
std::string fileServerRunPath(const std::string & file);    // path-style URL for web pages (relative links work)   // "/api/file?path=..." on port fileServerPort()
int         fileServerPort();
