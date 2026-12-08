// TidyOS Pro - TidyOS for the Heltec WiFi LoRa 32 V4 (ESP32-S3), with 900 MHz / AMI field tools.
// Pin map and build-time settings.
#pragma once
#include "sdkconfig.h"

#define TIDYOS_PRO 1
#define TIDYOS_NAME "TidyOS Pro"
#if CONFIG_IDF_TARGET_ESP32S3
  #define TIDYOS_V4 1          // Heltec V4 / V4-R8 (and V3: same radio, no FEM, no GNSS header)
  // Heltec V3 (ESP32-S3FN8: 8 MB flash, no PSRAM): built with -DTIDYOS_V3. Same pins as the V4 for the
  // OLED, radio, PRG, LED, Vext and battery; no front-end module and no GNSS header. TidyOS Pro only (no Shelf).
  // Seeed XIAO ESP32S3 + Wio-SX1262 kit (ESP32-S3R8: 8 MB flash, 8 MB octal PSRAM): built with -DTIDYOS_XIAO.
  // No OLED, battery reading or GPS header of its own; 8-colour VGA, the SD card and an OLED go on its pins (below).
  #if defined(TIDYOS_XIAO)
    #define TIDYOS_BOARD "XIAO ESP32S3"
    #define TIDYOS_VGA_OUT 1   // a real VGA monitor as well as the browser (vga_s3.cpp)
  #elif defined(TIDYOS_V3)
    #define TIDYOS_BOARD "Heltec V3"
  #elif CONFIG_SPIRAM_MODE_OCT
    #define TIDYOS_BOARD "Heltec V4-R8"
  #else
    #define TIDYOS_BOARD "Heltec V4"
  #endif
  #ifndef TIDYOS_HTML5
    #define TIDYOS_HTML5       // no VGA on the S3: the desktop is always in the browser
  #endif
#elif CONFIG_IDF_TARGET_ESP32P4
  // Phase 1 target: Waveshare ESP32-P4-WIFI6-Touch-LCD-7B (and the other RigDeck P4 boards).
  // No VGA, no OLED, no status LED, no battery, no GNSS, no LoRa on the P4 boards.
  // Wi-Fi comes from the on-board ESP32-C6 via esp-hosted; the microSD is the 7B's
  // 4-bit SDMMC slot 0 (not SPI). The desktop is always in the browser.
  #define TIDYOS_P4 1
  #define TIDYOS_BOARD "ESP32-P4 7-inch"
  #ifndef TIDYOS_HTML5
    #define TIDYOS_HTML5       // no VGA on the P4: the desktop is always in the browser
  #endif
#endif

// 900 MHz LoRa (SX1262 radio): on by default on the S3 boards (V3/V4/XIAO have the radio),
// off by default on the P4 boards (no radio fitted). Override with -DTIDY_LORA=1 to force
// it on (a LoRa add-on board still needs a P4 pin map in rf_engine.cpp) or -DTIDY_LORA=0
// to force it off. When off, rf_engine.cpp compiles to stubs that report "no radio".
#ifndef TIDYOS_LORA
  #if defined(TIDYOS_P4)
    #define TIDYOS_LORA 0
  #else
    #define TIDYOS_LORA 1
  #endif
#endif

// ESP-NOW board-to-board mesh: the S3 boards have it; the P4's Wi-Fi goes through the
// C6 co-processor, and this Arduino core ships no ESP-NOW library for the P4 at all.
// When off, the Shelf/Coms mesh reports itself down (the web messaging still works).
#ifndef TIDYOS_ESPNOW
  #if defined(TIDYOS_P4)
    #define TIDYOS_ESPNOW 0
  #else
    #define TIDYOS_ESPNOW 1
  #endif
#endif

// Git-Store: the Cloudflare relay every board uses unless one is typed in (see gitstore/README.md)
#define TIDYOS_STORE_URL ""

#define TIDYOS_VERSION "3.6.8"

// Apps left out of every build to make room for the RF tools (build with -DTIDY_BROWSER=1 etc. to put one back)
#ifndef TIDY_BROWSER
#define TIDY_BROWSER 0
#endif
#ifndef TIDY_PICTURES
#if defined(TIDY_ALL_APPS) && TIDY_ALL_APPS
#define TIDY_PICTURES 1     // Pictures is back in the full build (3.6.1); its .cpp is built with -mtext-section-literals
#else
#define TIDY_PICTURES 0
#endif
#endif
#ifndef TIDY_HTML_APPS
#define TIDY_HTML_APPS 0
#endif

// Edition. The VGA edition draws on a monitor and uses Bluetooth keyboard + mouse.
// The HTML5 edition shows the desktop in a web browser (keyboard + mouse come from the browser).
// The web flasher has both; when building yourself, uncomment the next line for HTML5.
// #define TIDYOS_HTML5
#ifdef TIDYOS_HTML5
  #define TIDYOS_EDITION "HTML5"
#else
  #define TIDYOS_EDITION "VGA"
#endif

#if defined(TIDYOS_XIAO)
// ---------------- Seeed XIAO ESP32S3 + Wio-SX1262 ----------------
// FabGL stays headless (the browser reads its screen memory); vga_s3.cpp sends the same picture to a monitor
// with the S3's LCD peripheral: 8 colours, 640x480 at 60 Hz, one 270 ohm resistor per colour.
#define VGA_RED1    GPIO_NUM_NC
#define VGA_RED0    GPIO_NUM_NC
#define VGA_GREEN1  GPIO_NUM_NC
#define VGA_GREEN0  GPIO_NUM_NC
#define VGA_BLUE1   GPIO_NUM_NC
#define VGA_BLUE0   GPIO_NUM_NC
#define VGA_HSYNC   GPIO_NUM_NC
#define VGA_VSYNC   GPIO_NUM_NC
#define XVGA_R      1      // D0 -> 270 ohm -> VGA pin 1 (red)
#define XVGA_G      2      // D1 -> 270 ohm -> VGA pin 2 (green)
#define XVGA_B      3      // D2 -> 270 ohm -> VGA pin 3 (blue)
#define XVGA_HS     4      // D3 -> 100 ohm -> VGA pin 13 (H sync)
#define XVGA_VS     43     // D6 -> 100 ohm -> VGA pin 14 (V sync)

// microSD: shares the radio's SPI bus (D8 SCK, D9 MISO, D10 MOSI), its own chip select on D7
#define SD_CS   44         // D7
#define SD_MISO 8          // D9
#define SD_CLK  7          // D8
#define SD_MOSI 9          // D10

// optional 4-pin I2C OLED (SSD1306 128x64) on D4 / D5; no reset pin and no Vext switch
#define OLED_SDA   5       // D4
#define OLED_SCL   6       // D5
#define OLED_RST   255     // (U8X8_PIN_NONE)
#define PIN_PRG    21      // the Wio-SX1262's user button (it also lights the XIAO's orange LED)
#define PIN_PRG2   0       // the XIAO's BOOT button works too

// Wio-SX1262 on the board-to-board connector (as Meshtastic's seeed_xiao_s3 variant)
#define LORA_NSS   41
#define LORA_SCK   7
#define LORA_MOSI  9
#define LORA_MISO  8
#define LORA_RST   42
#define LORA_BUSY  40
#define LORA_DIO1  39
#define LORA_RXEN  38      // RF switch: high to receive (DIO2 switches it for transmit)

#elif defined(TIDYOS_V4)
// No VGA: the screen memory only feeds the browser. FabGL never drives these (headless).
#define VGA_RED1    GPIO_NUM_NC
#define VGA_RED0    GPIO_NUM_NC
#define VGA_GREEN1  GPIO_NUM_NC
#define VGA_GREEN0  GPIO_NUM_NC
#define VGA_BLUE1   GPIO_NUM_NC
#define VGA_BLUE0   GPIO_NUM_NC
#define VGA_HSYNC   GPIO_NUM_NC
#define VGA_VSYNC   GPIO_NUM_NC

// ---------------- microSD card (SPI) on the V4 ----------------
// TidyOS Pro uses the GNSS module, which sits on GPIO 38-42 (and 34), so the card goes on
// GPIO 4 / 6 / 47 / 48 (the V4-R8 layout of The Shelf) on every V4. If no GNSS is fitted,
// the Shelf's in-line layout (42/41/40/39) is tried too, so a board wired for The Shelf works.
#define SD_CS   4
#define SD_MISO 6
#define SD_CLK  47
#define SD_MOSI 48
#define SD_INLINE_CS   42
#define SD_INLINE_MOSI 41
#define SD_INLINE_CLK  40
#define SD_INLINE_MISO 39

// ---------------- Built in to the Heltec V4 ----------------
#define OLED_SDA   17
#define OLED_SCL   18
#define OLED_RST   21
#define PIN_PRG    0       // PRG button
#define PIN_VEXT   36      // LOW = OLED / Vext power on (V4-R8: GPIO 40)
#define PIN_VEXT_R8 40
#define PIN_VBAT   1       // battery voltage, 390k / 100k divider
#define PIN_ADC_CTRL 37
#define PIN_LED    35

// SX1262 LoRa radio
#define LORA_NSS   8
#define LORA_SCK   9
#define LORA_MOSI  10
#define LORA_MISO  11
#define LORA_RST   12
#define LORA_BUSY  13
#define LORA_DIO1  14
// Front-end module (GC1109 on V4.2, KCT8103L on V4.3). The V3 has none: these pins are left alone there.
#ifndef TIDYOS_V3
  #define HAS_FEM 1
  #define HAS_GNSS 1
#endif
#define FEM_POWER  7
#define FEM_EN     2
#define FEM_CPS    46
#define FEM_CTX    5

// GNSS header (L76K-type module). RX/TX are tried both ways round at start-up.
#define GNSS_RX    39      // ESP32 receives here (module TX)
#define GNSS_TX    38
#define GNSS_EN    34      // LOW = module powered
#define GNSS_RST   42
#define GNSS_WAKE  40
#define GNSS_PPS   41

#elif defined(TIDYOS_P4)
// ---------------- Waveshare ESP32-P4-WIFI6-Touch-LCD-7B (Phase 1) ----------------
// No VGA: the screen memory only feeds the browser. FabGL never drives these (headless).
#define VGA_RED1    GPIO_NUM_NC
#define VGA_RED0    GPIO_NUM_NC
#define VGA_GREEN1  GPIO_NUM_NC
#define VGA_GREEN0  GPIO_NUM_NC
#define VGA_BLUE1   GPIO_NUM_NC
#define VGA_BLUE0   GPIO_NUM_NC
#define VGA_HSYNC   GPIO_NUM_NC
#define VGA_VSYNC   GPIO_NUM_NC

// microSD: the 7B's 4-bit SDMMC slot 0 (IOMUX pins 39-44), via SD_MMC — NOT SPI,
// so no SD_* SPI pins are defined here. (The SD code must use SD_MMC on P4.)
// No OLED, no status LED, no battery, no GNSS, no LoRa, no front-end module.
#define OLED_SDA   255     // (U8X8_PIN_NONE — no OLED on the P4 boards)
#define OLED_SCL   255
#define OLED_RST   255
#define PIN_PRG    0       // BOOT button
// (No PIN_VEXT, PIN_VBAT, PIN_ADC_CTRL, PIN_LED, LORA_*, FEM_*, GNSS_* on P4.)

#else
// ---------------- VGA (8 GPIOs, 2 bits per colour + sync) ----------------
// Same pinout as the LilyGO/TTGO "FabGL VGA32" board, so FabGL demos work too.
#define VGA_RED1    GPIO_NUM_22   // red   MSB  -> 270 ohm -> VGA pin 1
#define VGA_RED0    GPIO_NUM_21   // red   LSB  -> 820 ohm -> VGA pin 1
#define VGA_GREEN1  GPIO_NUM_19   // green MSB  -> 270 ohm -> VGA pin 2
#define VGA_GREEN0  GPIO_NUM_18   // green LSB  -> 820 ohm -> VGA pin 2
#define VGA_BLUE1   GPIO_NUM_5    // blue  MSB  -> 270 ohm -> VGA pin 3
#define VGA_BLUE0   GPIO_NUM_4    // blue  LSB  -> 820 ohm -> VGA pin 3
#define VGA_HSYNC   GPIO_NUM_23   // -> 100 ohm -> VGA pin 13
#define VGA_VSYNC   GPIO_NUM_15   // -> 100 ohm -> VGA pin 14

// ---------------- microSD card (SPI) ----------------
#define SD_MISO 16
#define SD_MOSI 17
#define SD_CLK  14
#define SD_CS   13

// HTML5 edition only: the microSD module plugged straight onto GND, 19, 18, 5, 17 (the same
// "in-line" wiring as The Shelf on an ESP32). The VGA edition can't use it: 19, 18 and 5 are
// VGA colour pins there. The HTML5 edition tries this wiring first, then the one above.
#define SD_INLINE_MISO 19
#define SD_INLINE_CLK  18
#define SD_INLINE_MOSI 5
#define SD_INLINE_CS   17
#endif  // TIDYOS_V4

#define SD_MOUNT     "/SD"
#define FLASH_MOUNT  "/flash"
// Tidy Pro Plus (V4): the board's storage is the 7.4 MB "ffat" area, shared with The Shelf; TidyOS Pro's
// files live in its own folder there. (Classic ESP32: the SPIFFS area itself.)
#ifdef TIDYOS_V4
  #define FLASH_HOME FLASH_MOUNT "/TidyPro"
#else
  #define FLASH_HOME FLASH_MOUNT
#endif

// Screen
#define SCREEN_W 640
#define SCREEN_H 480
