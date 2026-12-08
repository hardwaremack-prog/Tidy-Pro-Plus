// Minimal FabGL headless test for ESP32-P4 / Arduino core 4.0.0.
// Exercises the FabGL compile (all .cpp under the library src tree) and the
// headless display path TidyOS uses: VGA8Controller + setHeadless(true).
// No native display, no Wi-Fi, no SD — serial output only.
#include <Arduino.h>
#include "fabgl.h"

using namespace fabgl;

// Same pattern as TidyOS core.cpp: subclass to set the palette LUT
struct V8 : public VGA8Controller {
  void lut() { updateRGB2PaletteLUT(); }
};

static V8 displayController;

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("FabGLHeadlessTest: starting");

  displayController.setHeadless(true);
  displayController.begin();
  // 640x480, 8-bit colour, single buffered — the TidyOS headless framebuffer
  displayController.setResolution(VGA_640x480_60Hz, 640, 480, false);

  // Draw something into the framebuffer to prove the drawing layer works
  Canvas cv(&displayController);
  cv.selectFont(&fabgl::FONT_8x14);
  cv.setPenColor(Color::BrightWhite);
  cv.setBrushColor(Color::Blue);
  cv.clear();
  cv.drawText(20, 20, "FabGL headless on ESP32-P4");
  cv.drawRectangle(20, 50, 200, 30);
  cv.drawText(24, 58, "OK");

  Serial.println("FabGLHeadlessTest: framebuffer drawn");
  Serial.print("Free heap: "); Serial.println(ESP.getFreeHeap());
  Serial.print("Free PSRAM: "); Serial.println(ESP.getFreePsram());
}

void loop() {
  delay(1000);
}
