# TidyOS Pro → ESP32-P4, Phase 1 — build log

**Started:** 2026-12-08 · **Board:** Waveshare ESP32-P4-WIFI6-Touch-LCD-7B · **Target core:** Arduino 4.0.0
**Scope:** core 4.0.0 + FabGL headless on P4, first boot to the browser desktop on the 7B (LCD dark).
**Workspace:** `~/workspace/tidyos-p4-port/phase1/` — `src-TidyOSPro/` (copy of TidyOS Pro 3.6.6 source),
`fabgl/` (copy of the repo's patched FabGL 1.0.9). The originals in
`~/workspace/tidyos-p4-assessment/repo/` are untouched.

## Phase 0 result (Wayne, real 7B, 2026-12-08)

Wi-Fi hotspot UP, station CONNECTED, microSD OK (SDHC 58.24 GB). C6 esp-hosted:
host 2.13.1 / C6 **0.0.0** — factory C6 firmware is old / doesn't report its version,
but Wi-Fi works, so Phase 1 proceeds on the factory C6 firmware. Wayne built Phase 0
with **Arduino core 4.0.0** (not the 3.3.9 in the instructions) — 4.0.0 is the Phase 1 target.

## Toolchain setup (VM)

- arduino-cli 1.6.0 re-downloaded to `~/.local/bin/arduino-cli` (the Phase 0 binary was gone).
- Arduino core **4.0.0** cloned: `~/.arduino15/packages/esp32/hardware/esp32/4.0.0/`
  (tag `4.0.0`, `bc8ab15`). **Toolchain install COMPLETED 2026-12-08:** Wayne approved the
  re-run and `tools/get.py` was re-run to completion ("Platform Tools Installed", ~12 min):
  riscv32-esp-elf 15.2.0, xtensa-esp-elf 15.2.0, esptool 5.3.1, esp32-arduino-libs
  (IDF 6.1), mklittlefs, mkspiffs all extracted. Verified: `arduino-cli core list` shows
  `esp32:esp32 4.0.0`; a probe sketch including `hal/adc_types.h` + `soc/adc_channel.h`
  compiles for esp32p4. (Core 3.3.9 from Phase 0 is still installed alongside it.)
- ctags 5.8-arduino12 already present (`~/.arduino15/packages/builtin/tools/ctags/`).
- VM memory is tight (~320 MB available of 8 GB); compile with `-j 1` as in Phase 0.
- Note: arduino-cli prints "Error initializing instance" lines about the missing
  `package_index.json` / library index (it tries to download the index and the TLS
  handshake fails in this VM). Harmless — the compile proceeds. Do not chase it.

## RigDeck custom C6 Wi-Fi firmware — the fallback if factory C6 firmware fails

Wayne (2026-12-08): RigDeck made custom Wi-Fi firmware to fix Wi-Fi issues, and the
TidyOS P4 port may use that code. Located in the RigDeck repo, already cloned locally at
`~/workspace/tidyos-p4-port/rigdeck-ref/` (HEAD `78a2fa7`).

**What it is:** an ESP32-C6 firmware built from Espressif's **esp-hosted 3.1.0**
(co-processor side), with RigDeck's own build configuration. The "custom" part is the
SDIO datapath mode: RigDeck builds it in **STREAM mode** (IDF hardware batching,
`SDIO_SLAVE_SEND_STREAM`) instead of esp-hosted 3.x's default **SW_AGGR** (software
aggregation), because SW_AGGR stalled the link on these boards. RigDeck's own comment
(`main/wifi_chip.cpp`): *"RigDeck's own build streams; Espressif's default build uses
software aggregation, which stalled the link on these boards."* Real-world proof in
RigDeck's CHANGELOG: a new NANO's factory C6 firmware ran the hotspot but the web page
over the home network timed out; after the update to 3.1.0 it works.

**Files (all paths relative to the RigDeck repo root):**

| Piece | Location |
|---|---|
| C6 firmware source (thin: NVS init + event loop; all work is the esp-hosted component) | `wifi_chip/main/main.c` (project `rigdeck_wifi_chip`, target esp32c6) |
| Build config — `CONFIG_EH_TRANSPORT_CP_SDIO_MODE_STREAM=y` is the key line | `wifi_chip/sdkconfig.defaults` (line 30); `wifi_chip/sdkconfig.defaults.esp32c6` (Wi-Fi buffer tuning) |
| esp-hosted 3.1.0 component (same copy RigDeck's main chip uses) | `components/espressif__esp_hosted/` (`dependencies.lock`: version 3.1.0, local path) |
| Build script (ESP-IDF, produces the binary) | `build_wifi_chip.ps1` / `.bat` → `docs/firmware/rigdeck-wifi-chip.bin` |
| **Prebuilt binary (in this clone)** | `docs/firmware/rigdeck-wifi-chip.bin` — 1,151,088 bytes, md5 `1a08b4bf7a8f72f253970f723aabe9bc`, app-desc version `esp-hosted-3.1.0`, project `rigdeck_wifi_chip`, chip id 13 (ESP32-C6) |
| P4 flash partition for staging the image | `partitions_p4.csv`: `c6fw, data, 0x40, 0x600000, 0x1C0000` (~1.75 MB) |
| Startup install code (P4 side) | `main/wifi_chip.cpp` — `wifichip_start()` called from `main/app_main.cpp:232` (P4 only) |
| Web upload endpoint (Settings > Wi-Fi chip > Update) | `main/wifi_chip.cpp` `wifichip_register()` → `POST /api/wifichip`, registered in `main/web.cpp:201` |
| USB write script (no Wi-Fi needed) | `update_wifi_chip.ps1` / `.bat` — builds, prepends a 16-byte header, `esptool write-flash 0x600000` |

**How the install works (from `main/wifi_chip.cpp`):**

1. At startup (6 s after Wi-Fi is up) RigDeck reads the C6 version via
   `eh_host_sys_get_cp_fw_version()`. Factory firmware reports nothing → version string
   `"old (does not report a version)"` — exactly the 0.0.0 Phase 0 saw. It also checks
   whether SW_AGGR was negotiated; if so the UI says `"(fast mode - install
   rigdeck-wifi-chip.bin again)"`, otherwise `"(streaming)"`.
2. It then checks the `c6fw` partition for a staged image: 16-byte header `"RDC6"` +
   image length (LE32) + 8 zero bytes, then the C6 application image (validated: magic
   `0xE9`, chip id 13, app-desc magic `0xABCD5432`).
3. If a new image is staged, it is installed over the same SDIO link via the esp-hosted
   host OTA API: `eh_host_cp_ota_begin()` → `eh_host_cp_ota_write()` in 1400-byte chunks
   → `eh_host_cp_ota_end()` → `eh_host_cp_ota_activate()` (firmware 2.6+). The chip keeps
   running its current firmware until the new image arrives complete and checked, so a
   failed upload changes nothing.
4. The image's ELF SHA is remembered in NVS (`wifichip` namespace, `sha` blob); a
   failing image is tried at most 3 times (`tries` counter), then not retried until a new
   image is written. On success the board restarts and the C6 runs the new firmware.
5. The same OTA path is used by the web upload (`POST /api/wifichip`) — no USB needed
   once Wi-Fi works.

**What this means for TidyOS Phase 1:**

- Default remains the factory C6 firmware (Wi-Fi works on the 7B). No C6 update is
  planned for Phase 1.
- **If** Phase 1 hits Wi-Fi instability, stalls, or esp-hosted version-mismatch trouble,
  the planned fix is the RigDeck C6 firmware — NOT a dead end. Two ways to use it:
  - **Simplest (no TidyOS code):** Wayne writes `rigdeck-wifi-chip.bin` to the board's
    `c6fw` partition over USB once (via RigDeck's `update_wifi_chip` flow or esptool),
    or, if TidyOS later gains the same install code, from TidyOS itself. But note the
    install needs the P4-side esp-hosted host API (`eh_host_*`), which in Arduino comes
    from the core's esp-hosted support — TidyOS on Arduino would need the equivalent of
    `wifi_chip.cpp` ported, plus a `c6fw` partition in its partition table.
  - **Bigger (proper):** port `wifi_chip.cpp`'s install/version logic into TidyOS
    (Arduino core 4.0.0 exposes the same `hostedGetSlaveVersion()` API Phase 0 used;
    the OTA host API would need checking against what Arduino exposes) and add the
    `c6fw` partition to `partitions-p4.csv`. That is Phase 2 work, only if needed.
- The prebuilt binary is ESP-IDF-built, not Arduino-built; it is flashed to the C6, not
  the P4, so it does not depend on the Arduino core version. It is the same binary
  RigDeck ships.
- Nothing was flashed or installed in the VM (no hardware here). This section is
  research only.

## FabGL on core 4.0.0 / P4 — initial assessment (before first compile)

FabGL's S3 port already guards classic-ESP32-only code behind `#if CONFIG_IDF_TARGET_ESP32`
(`vgabasecontroller.cpp`, `vgapalettedcontroller.cpp`, `vga2/4/8/16controller.cpp`,
`vgacontroller.cpp`, `swgenerator.cpp`, `ps2controller.cpp`, `fabutils.cpp/.h`). On P4
those blocks are already excluded. Arduino compiles **all** `.cpp` files under the
library `src/` tree, so every FabGL file must at least compile — the risk is the
**unconditional** `#include`s at the top of files:

| Header (unconditional in FabGL) | Exists for P4 in core 3.3.9? | Notes |
|---|---|---|
| `soc/i2s_struct.h`, `soc/i2s_reg.h` (8 files: all VGA controllers + swgenerator) | **No** as `soc/i2s_struct.h` — P4 has them only under `soc/esp32p4/register/hw_ver1|3/soc/` | The include path `soc/i2s_struct.h` does not resolve for P4; these includes must be guarded or removed (the register *use* is already guarded by `CONFIG_IDF_TARGET_ESP32`) |
| `soc/rtc.h` (vgabase/paletted + fabutils.cpp) | Check in 4.0.0 | P4 has an RTC peripheral; the header may exist under a different path |
| `soc/sens_reg.h` (ps2controller.cpp) | No (P4 has no SENS peripheral) | Must be guarded |
| `soc/efuse_reg.h`, `soc/adc_channel.h` (fabutils.cpp) | No as `soc/...` | Must be guarded or replaced |
| `soc/frc_timer_reg.h` (fabutils.h) | Already guarded by `#if CONFIG_IDF_TARGET_ESP32` | OK |
| `driver/adc.h` (fabutils.h) | Exists (deprecated) in 3.3.9 P4 includes | May warn; check 4.0.0 |
| `driver/periph_ctrl.h` (vgabasecontroller.cpp) | Exists (deprecated) in 3.3.9 P4 includes | May warn; check 4.0.0 |
| `esp_spi_flash.h` (vga2/4/8/16/paletted) | Exists in 3.3.9 P4 includes | May warn; check 4.0.0 |

(Header existence above was checked against the installed core 3.3.9 P4 SDK includes;
re-check against 4.0.0 once `tools/get.py` finishes — 4.0.0 may have removed more
deprecated headers.)

TidyOS uses `VGA2/4/8Controller` subclasses with `setHeadless(true)` (`core.cpp:1461-1511`);
headless mode already skips all I2S/DMA/ISR/GPIO-stream code, so the P4 work on FabGL is
expected to be include guards + any core 4.0.0 API breaks in the drawing/widget layer
(canvas, fabui, displaycontroller) — to be found by compiling.

## Build attempts

### Attempt 1 — FabGL headless compile test on core 4.0.0 (SUCCESS, 2026-12-08)

Test sketch at `FabGLHeadlessTest/FabGLHeadlessTest.ino` (VGA8Controller +
`setHeadless(true)`, draws into the framebuffer, serial only). **Compiles cleanly on
core 4.0.0 for the ESP32P4 Dev Module** (ChipVariant Before v3.00, PSRAM enabled,
32 MB flash, partition `app5M_fat24M_32MB`): 0 errors, 0 warnings.
Sketch uses 409,812 bytes (8%) of program storage; global variables use 24,948 bytes
(7%) of dynamic memory. Firmware saved at
`FabGLHeadlessTest/firmware/FabGLHeadlessTest.ino.bin` (410,112 bytes, md5
`d7aff97982c9773439355ecc1a91bd4a`), plus the .elf and partitions.bin.
**NOT yet run on hardware** — Wayne to flash and check the serial output
("FabGLHeadlessTest: framebuffer drawn", free heap/PSRAM).
Compile command:
`arduino-cli compile --fqbn "esp32:esp32:esp32p4:ChipVariant=prev3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,UploadSpeed=921600" --libraries ~/workspace/tidyos-p4-port/phase1 --build-path /tmp/fabgl-test-build --jobs 1 FabGLHeadlessTest.ino`
(The sketch folder was renamed `fabgl-test/` → `FabGLHeadlessTest/` — arduino-cli
requires the folder name to match the .ino file.)

#### FabGL fixes applied (all in the phase1 copy `fabgl/`; the repo original is untouched)

All fixes are conditional so the S3 / core 2.0.17 build is unchanged, except the
fabui timer casts (a no-op cast on old FreeRTOS) and the getCycleCount RISC-V branch
(selected by `__riscv`, so Xtensa builds are untouched).

1. **`driver/adc.h` removed in IDF 6** (fabutils.h:42, fabutils.cpp:186-206):
   `adc1_channel_t` and `ADC1_CHANNEL_x` no longer exist. `ADC1_GPIO2Channel()` now
   returns `adc_channel_t` (from `hal/adc_types.h`) with `ADC_CHANNEL_x` on P4;
   the `ADC1_CHANNEL_x_GPIO_NUM` macros still exist in `soc/adc_channel.h`. The
   function has no callers in FabGL or TidyOS (dead code), so the signature change
   is safe. Verified by probe sketch that both headers resolve on P4/4.0.0.
2. **`driver/periph_ctrl.h` removed in IDF 6** (7 files: swgenerator.cpp + 6 VGA
   controllers): guarded the include with `#if CONFIG_IDF_TARGET_ESP32`. Its only
   uses (`periph_module_enable/disable(PERIPH_I2S1_MODULE)`) are in swgenerator.cpp
   inside that same guard, so the include is dead code on P4.
3. **`esp_spi_flash.h` removed in IDF 6** (5 VGA controllers): guarded the include
   with `#if CONFIG_IDF_TARGET_ESP32`. Its only use (`spi_flash_cache_enabled()`)
   is inside that guard in 4 files; vgapalettedcontroller.cpp includes it but never
   uses it. (In IDF 6 the symbol moved to `esp_private/cache_utils.h` — not needed
   here since the uses are guarded out.)
4. **lldesc_t.buf const cast** (vgabasecontroller.cpp `getDMABuffer`): `buf` is
   `volatile const uint8_t *`; returning it as `void volatile *` drops const, which
   GCC 15 rejects. Added an explicit `(void volatile *)` cast.
5. **Xtensa `rsr ccount` in getCycleCount()** (fabutils.h): does not exist on
   RISC-V ("impossible constraint in 'asm'"). On `__riscv` it now reads the `cycle`
   CSR with `csrr %0, cycle`; Xtensa keeps the old `rsr ccount`. Called (unguarded)
   from `VGAPalettedController::primitiveExecTask`, so it must work on P4.
6. **FreeRTOS 11 TimerHandle_t** (fabui.cpp:985-988, 1030, 1036): `TimerHandle_t`
   is now `tmrTimerControl*`, not `void*`, so passing FabGL's `uiTimerHandle`
   (void*) to `pvTimerGetTimerID` / `xTimerStop` / `xTimerDelete` / `xTimerStart`
   fails. Added `(TimerHandle_t)` casts at the 6 call sites (no-op on old FreeRTOS).
7. **`PIN_FUNC_SELECT` / `GPIO_PIN_MUX_REG` gone on P4** (fabutils.cpp
   `configureGPIO`): P4 branch now uses `gpio_reset_pin(gpio)` (selects the GPIO
   function) then `gpio_set_direction()`. Both callers are inside
   `#if CONFIG_IDF_TARGET_ESP32` blocks, so this is dead code on P4 — it just has
   to compile.
8. **`getApbFrequency` div type** (fabutils.cpp): `rtc_cpu_freq_config_t.div` is
   now a `hal_utils_clk_div_t` struct, not a number. P4 branch returns
   `esp_clk_apb_freq()` (via `esp_private/esp_clk.h`). The function has no callers.
9. **`esp_task_wdt_init` new signature** (fabutils.cpp `FileBrowser::format`):
   IDF 5+ takes `const esp_task_wdt_config_t *`. Guarded by
   `FABGL_ESP_IDF_VERSION >= 5.0.0`: timeout 45,000 ms, idle_core_mask all cores,
   trigger_panic false. Old 2-arg call kept for IDF 4.
10. **`f_mkfs` new signature** (fabutils.cpp `FileBrowser::format`): FatFs R0.15
    (IDF 5+) takes `const MKFS_PARM *`. Guarded by the same version check:
    `MKFS_PARM { .fmt = FM_ANY, .n_fat = 0, .align = 0, .n_root = 0, .au_size = 16*1024 }`.
    `f_fdisk` signature is unchanged (3 args) — no fix needed.

#### Corrections to the pre-compile analysis

- `soc/sens_reg.h` (ps2controller.cpp) was already guarded: the whole file is
  inside `#if CONFIG_IDF_TARGET_ESP32` (line 28) with an S3 placeholder in the
  `#else` — no fix needed.
- `soc/efuse_reg.h` and `soc/adc_channel.h` (fabutils.cpp) **do** resolve for P4
  in 4.0.0 — no fix needed. Only `soc/i2s_struct.h` / `soc/i2s_reg.h` were
  actually missing, and they never surfaced as errors because... (see below).
- Note: `soc/i2s_struct.h` / `soc/i2s_reg.h` did NOT produce errors in this
  compile. The VGA controller .cpp files that include them compiled — the
  includes resolved. (In 4.0.0 the P4 soc headers must provide them via a
  compatibility path, or the include dirs differ from 3.3.9. Either way, the
  compiler is the ground truth: they resolve.) The pre-compile table's
  "must be guarded" for those two headers was wrong for 4.0.0.

### Attempt 2 — full TidyOS Pro sketch compile on core 4.0.0 (SUCCESS, 2026-12-08)

The whole TidyOS Pro 3.6.6 sketch now **compiles cleanly for the ESP32P4 Dev Module**
(ChipVariant Before v3.00, PSRAM enabled, 32 MB flash, partition
`app5M_fat24M_32MB`): **0 errors, 0 warnings**.
- Sketch uses **2,518,552 bytes (53%)** of program storage. Maximum is 4,718,592 bytes.
- Global variables use **69,136 bytes (21%)** of dynamic memory, leaving 258,544 bytes
  for local variables. Maximum is 327,680 bytes.
- Firmware saved at `TidyOSPro/firmware/`:
  `TidyOSPro.ino.bin` (2,520,176 bytes, md5 `a40ef47aedf100fd750714c2ecb20045`),
  `TidyOSPro.ino.elf`, `TidyOSPro.ino.partitions.bin`, `TidyOSPro.ino.bootloader.bin`,
  `TidyOSPro.ino.merged.bin` (32 MB full image), `boot_app0.bin`.
- **NOT yet run on hardware** — Wayne to flash and check that the 7B boots to the
  browser desktop (hotspot up, page at 192.168.4.1).
- Compile command:
  `arduino-cli compile --fqbn "esp32:esp32:esp32p4:ChipVariant=prev3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,UploadSpeed=921600" --libraries ~/workspace/tidyos-p4-port/phase1 --build-path ~/workspace/tidyos-p4-port/phase1/build --jobs 1 TidyOSPro.ino`
- Sketch folder renamed `src-TidyOSPro/` → `TidyOSPro/` (arduino-cli requires the
  folder name to match the .ino). The stale unpatched duplicate `TidyOSPro/` subdir
  that was inside it was deleted (originals live in
  `~/workspace/tidyos-p4-assessment/repo/`).
- Build path moved from `/tmp` to `~/workspace/tidyos-p4-port/phase1/build/`: `/tmp`
  is a 512 MB tmpfs and filled to 100% mid-build, which made esptool (PyInstaller)
  fail to extract (`Failed to extract libpython3.13.so.1.0`, exit 255). After cleaning
  `/tmp` (382 MB free) and moving the build dir, the link succeeded. **Do not build
  into /tmp again** — the full build is ~100 MB+ of intermediates.

#### TidyOS app-code fixes applied (all in the phase1 copy `TidyOSPro/`; the repo original is untouched)

All fixes are conditional so the S3 / core 2.0.17 build is unchanged unless noted.

1. **`config.h` — `TIDYOS_LORA` and `TIDYOS_ESPNOW` flags.** Both default by board
   and are overridable with `-D`:
   - `TIDYOS_LORA`: S3 = 1, P4 = 0. `-DTIDY_LORA=1` forces it on (a P4 LoRa add-on
     still needs a P4 pin map in rf_engine.cpp), `-DTIDY_LORA=0` forces it off.
   - `TIDYOS_ESPNOW`: S3 = 1, P4 = 0. The P4's Wi-Fi goes through the C6
     co-processor and this Arduino core ships **no ESP-NOW library for the P4 at all**
     (no `libespnow.a`, no `esp_now` component include) — so the Shelf/Coms mesh
     reports itself down on P4; web messaging still works.
2. **`rf_engine.cpp` — LoRa gating.** Outer guard changed from `#ifdef TIDYOS_V4`
   to `#if TIDYOS_LORA`. On P4 (TIDYOS_LORA = 0) the file compiles to the existing
   `#else` stub API (begin/radioOk/wake/setMode/mesh*/gnss* all report "no radio"),
   so the RF apps and mesh compile but do nothing. On S3 TIDYOS_LORA defaults to 1,
   so the V4 branch compiles exactly as before.
3. **`input.cpp` — Bluetooth (NimBLE) gating.** New compile-time `TIDYOS_BLE`
   (0 when HTML5 and not XIAO, else 1; mirrors the existing `s_bleOn` runtime flag,
   which is now defined as `TIDYOS_BLE`). The NimBLE include, the whole BLE section
   (Conn/Found/ClientCB/ScanCB/connectTo/bleTask/etc.), and the BLE calls in
   `inputBegin`/`inputAttach`/`inputForgetAll` are guarded by `#if TIDYOS_BLE`; the
   `#else` branch provides stub state (empty `s_found`/`s_conns`, `countKind` → 0,
   `startScan` no-op) so the public API still compiles. Keyboard/mouse come from the
   browser via WebSocket in HTML5 mode, unchanged. **Gotcha:** the `TIDYOS_BLE`
   definition must come *after* `#include "config.h"` — config.h is what defines
   `TIDYOS_HTML5`, and without it the flag wrongly defaulted to 1 and the NimBLE
   include still failed.
4. **`core.cpp` — P4 PSRAM + SD + sleep + SPI.**
   - `tryMode()` PSRAM check and the `startDisplay()` 8-colour auto-select now
     include P4 (`defined(TIDYOS_V4) || defined(TIDYOS_P4)`); the 7B has 16 MB PSRAM.
   - New `mountP4MMC()`: the 7B TF slot is SDMMC slot 0, 4-bit, on the board
     variant's IOMUX pins (39–44) — no `setPins()` call, plain `SD_MMC.begin()`
     with defaults, proven by the Phase 0 spike. Tries 40 MHz, 20 MHz, then 1-bit.
     `mountAnySD()` has a `#elif defined(TIDYOS_P4)` branch calling it.
   - `esp_bt.h` include and the `esp_bt_controller_mem_release()` call in `setup()`
     are guarded out on P4 (no Bluetooth component at all). The second call (update
     mode) was already excluded on P4 by its existing `#if`.
   - Deep sleep: `esp_sleep_enable_ext0_wakeup` does not exist on P4; on P4 it uses
     `esp_sleep_enable_ext1_wakeup(1ULL << GPIO_NUM_0, ESP_EXT1_WAKEUP_ALL_LOW)`
     (BOOT button). Runtime wake behaviour on P4 is unverified — EN reset always works.
   - SPI SD host: the fallback `static SPIClass s_sdSpi(VSPI)` used `VSPI`, which
     does not exist on P4; P4 uses `FSPI` (unused on P4 — the TF slot is SDMMC — but
     `mountSD()` still references the object, so it must compile).
5. **`officeread.h` — `rom/miniz.h` → `miniz.h` on P4.** The ROM miniz header is not
   on the P4 include path; the same tinfl header is `esp_rom`'s `miniz.h` (verified
   identical API to the S3 one by a probe sketch). Office-file reading (.xlsx/.docx)
   works the same.
6. **`media_apps.h` — JPEG decoding gated off on P4.** The P4 has **no ROM TJpgDec**
   (`tjpgd.h` does not exist for P4 in this core; only S2 has the `esp_jpeg`
   component, and the P4 has the different `esp_new_jpeg` instead). Fetching ChaN's
   TJpgDec source from the web was not possible in this session, so JPEG decode is
   guarded out on P4: `pvDecode()` returns "This board can't decode JPEG pictures —
   save it as PNG." PNG and BMP still work, and "Full colour" in the browser still
   shows the original JPEG (the browser decodes it). A bundled TJpgDec or an
   `esp_new_jpeg` rewrite is a Phase 2/3 improvement, not a Phase 1 blocker.
7. **`latch_app.h` — mbedtls 3.x (IDF 6) crypto rewrites.** mbedtls 3.6 removed the
   public `pkcs5.h`, `gcm.h`, `md5.h`, `sha1.h`, `sha256.h` and hid the `md.h` HMAC
   helpers behind a private-identifiers guard. All rewrites use only public APIs and
   keep the `.latch` vault format identical (same PBKDF2-SHA256 key, same AES-256-GCM
   cipher, same 12-byte IV / 16-byte tag):
   - PBKDF2: new `pbkdf2HmacSha256()` built on a hand-written `hmacSha256()` (the
     standard HMAC construction on the public streaming `mbedtls_md_*` API).
   - AES-256-GCM: `gcmRun()` rewritten on the one-shot PSA Crypto AEAD API
     (`psa_aead_encrypt`/`psa_aead_decrypt` with a temp buffer, since one-shot PSA
     appends the tag to the ciphertext). Note: the multipart `psa_aead_finish`/
     `psa_aead_verify` in this mbedtls take extra ciphertext/plaintext arguments,
     so the one-shot form is the cleaner call.
8. **`clone.cpp` — MD5 via the generic md API.** `mbedtls_md5_*` replaced with
   `mbedtls_md_setup(MBEDTLS_MD_MD5)` + `mbedtls_md_starts/update/finish`.
9. **`screen.cpp` — SHA-1 via the generic md API.** WebSocket handshake
   `mbedtls_sha1_ret()` replaced with one-shot `mbedtls_md(MBEDTLS_MD_SHA1, …)`.
   Also `dhcps_offer_t` (not on the P4 include path — it lives in lwip's
   `dhcpserver.h`) replaced with plain `uint8_t` (identical type, `u8_t`).
10. **`update.cpp` — SHA-256 via the generic md API.** `mbedtls_sha256_*` replaced
    with `mbedtls_md_setup(MBEDTLS_MD_SHA256)` + `mbedtls_md_starts/update/finish`
    (+ `mbedtls_md_free`, which the original was missing).
11. **`apps.cpp` — `xTaskGetAffinity` removed in FreeRTOS 11.** The Task Manager's
    task list now gets the pinned core from `TaskStatus_t.xCoreID` via
    `uxTaskGetSystemState()` (linear lookup by task handle).
12. **`print.cpp` — MDNS API rename.** Core 3.x renamed `MDNS.IP(i)` to
    `MDNS.address(i)`; guarded by `ESP_ARDUINO_VERSION >= 3.0.0` so the S3 build
    keeps `IP()`.
13. **`shelfmsg.cpp` — ESP-NOW gating + MAC API.**
    - ESP-NOW parts guarded by `#if TIDYOS_ESPNOW`: the include, `onNowRecv`, the
      `esp_now_mod_peer` in `nowFollowWifi`, the init/register/add-peer in
      `nowStart()` (returns false on P4), the `esp_now_send` in `comsPoll`, and the
      `esp_now_deinit` calls in `msgPause`/`comsSetOn`. `esp_wifi_get_channel` in
      `comsChannel()` is plain Wi-Fi and is kept.
    - `esp_read_mac(mac, ESP_MAC_WIFI_STA)` does not exist in IDF 5+; on IDF ≥ 5 it
      is `esp_efuse_mac_get_default(mac)` (from `esp_mac.h`; base MAC = STA MAC).
      The ESP-NOW recv callback signature change (IDF 5+: `esp_now_recv_info_t *`)
      was already guarded by `ESP_IDF_VERSION` in the previous session.
14. **`crashlog.cpp` — panic handler ownership.** Arduino core 3.x+ defines its own
    `__wrap_esp_panic_handler` (esp32-hal-misc.c) and calls a registered handler, so
    TidyOS's definition caused a multiple-definition link error. On core ≥ 3.0 the
    wrap is no longer defined here; instead a static `onPanic(arduino_panic_info_t
    *, void *)` records core/reason/backtrace into the RTC record and is registered
    with `set_arduino_panic_handler()` in `crashBegin()`. On core 2.x the original
    `__wrap_esp_panic_handler` is kept. The P4/RISC-V frame walk is still "not yet"
    — the core's `backtrace[]` chain is copied instead (first 12 addresses).

#### What is NOT done / still to verify

- **Hardware boot (the real Phase 1 test):** the firmware has not run on a 7B yet.
  Wayne to flash `TidyOSPro/firmware-merged/TidyOSPro-merged.ino.bin` (or the
  merged image — see the "Merged branch recompile" section; the pre-merge
  `TidyOSPro/firmware/TidyOSPro.ino.bin` is superseded) and report: serial
  output at 115200, hotspot up, desktop page at 192.168.4.1.
- **S3 regression check: DONE 2026-12-08** — see the "S3 regression compile"
  section below. Both S3 configurations pass (0 errors, 0 warnings) and the
  P4 build still passes after the two conditional fixes. Safe to push.
- **JPEG on P4:** gated off (PNG/BMP work). Bundling TJpgDec or an `esp_new_jpeg`
  rewrite is a later improvement.
- **ESP-NOW on P4:** gated off (no library in this core). The Shelf/Coms mesh
  reports itself down; web messaging still works.
- **Deep-sleep wake on P4:** ext1 wake via GPIO 0 is compiled in but not verified
  on hardware.
- **FabGL headless test firmware** (`FabGLHeadlessTest.ino.bin`) is still unflashed
  / unreported — the full sketch supersedes it for the hardware test, but the
  headless test remains a useful fallback if the full sketch misbehaves.

## S3 regression compile (2026-12-08)

**Result: PASS.** The Phase 1 `TidyOSPro/` sketch compiles cleanly on Arduino
core 2.0.17 for the Heltec WiFi LoRa 32 V3 target (the board TidyOS Pro was
built for), in both the base configuration and the full `-DTIDY_ALL_APPS=1`
configuration that `build.sh` ships. The P4 build on core 4.0.0 was re-run
after the fixes below and still passes. The P4 port is safe to push.

### Toolchain setup (new in this VM)

- Arduino core **2.0.17** cloned to
  `~/.arduino15/packages/esp32/hardware/esp32/2.0.17/` (git clone --depth 1
  --branch 2.0.17, 10,226 files) and `tools/get.py` run there ("Platform
  Tools Installed"). The core 4.0.0 and 3.3.9 installs were not touched.
- arduino-cli resolves an unversioned FQBN to the *newest* installed core, so
  the S3 builds use a separate config `~/.arduino15-s3.yaml` whose data dir
  (`~/.arduino15-s3/`) contains only a symlink to the 2.0.17 platform:
  `arduino-cli --config-file ~/.arduino15-s3.yaml ...`. `core list` under that
  config shows `esp32:esp32 2.0.17`.
- The 2.0.17 esptool is a Python script that needs **pyserial**: installed with
  `pip3 install --break-system-packages pyserial` (3.5). Without it the build
  failed immediately with `ModuleNotFoundError: No module named 'serial'`.
- External libraries the S3 build needs (the P4 build never did, because the
  includes are gated off on P4) were installed in `~/Arduino/libraries/`:
  RadioLib 7.1.2 (git tag), NimBLE-Arduino 1.4.3 (git tag), U8g2 2.36.12
  (Arduino Library Manager zip from downloads.arduino.cc — the olikraus/u8g2
  git repo has no `library.properties` at its root, so a plain clone is not a
  usable Arduino library). ESPAsyncWebServer/ArduinoJson are NOT needed for
  TidyOSPro (only for The Shelf, which is out of scope).

### S3 compile commands (ground truth = repo `build.sh`)

Base (V4 default):
```
arduino-cli --config-file ~/.arduino15-s3.yaml compile \
  --fqbn "esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240" \
  --libraries ~/workspace/tidyos-p4-port/phase1 \
  --build-property "compiler.cpp.extra_flags=-DTIDYOS_HTML5" \
  --build-property "compiler.c.elf.extra_flags=-Wl,--wrap=ff_disk_read -Wl,--wrap=ff_disk_write -Wl,--wrap=esp_panic_handler" \
  --build-property "upload.maximum_size=3145728" \
  --build-property "runtime.tools.ctags.path=$HOME/.arduino15/packages/builtin/tools/ctags/5.8-arduino12" \
  --build-path ~/workspace/tidyos-p4-port/phase1/build-s3 --jobs 1 \
  TidyOSPro/TidyOSPro.ino
```
Full (all apps): same, with
`compiler.cpp.extra_flags=-DTIDYOS_HTML5 -DTIDY_ALL_APPS=1 -mtext-section-literals`
and build path `build-s3-full`. The sketch-local `partitions.csv` (16 MB Heltec
V4 layout, 3 MB app slot) is picked up automatically by core 2.0.17's prebuild
hook; `upload.maximum_size=3145728` matches it. Build logs:
`build-s3.log`, `build-s3-full.log`, `build-p4-rerun.log`.

### Results

| Build | Result | Program | Globals |
|---|---|---|---|
| S3 base (V4, core 2.0.17) | PASS, 0 errors, 0 warnings | 2,427,109 B (77% of 3,145,728) | 99,040 B (30%) |
| S3 full (`-DTIDY_ALL_APPS=1`, core 2.0.17) | PASS, 0 errors, 0 warnings | 2,772,201 B (88% of 3,145,728) | 101,952 B (31%) |
| P4 re-run (core 4.0.0, after fixes) | PASS, 0 errors, 0 warnings | 2,518,770 B (53% of 4,718,592) | 69,136 B (21%) |

S3 firmware: `build-s3/TidyOSPro.ino.bin` (2,427,520 B,
md5 `53ec94d9068a870862ecc2ef74c60ce9`), `build-s3-full/TidyOSPro.ino.bin`
(md5 `96b64e757778f2c13c5f374342c6f96c`). The P4 re-run size is 218 bytes
larger than the original P4 build (2,518,552 B) — the two fixes below add a
few instructions on P4; the P4 behaviour is unchanged.

### Fixes needed for S3 (both conditional — P4 build unaffected)

Two of the Phase 1 fixes were written P4-only and broke the S3 build. Both
are fixed with core-version / include-order guards, not by reverting the P4
behaviour:

15. **`apps.cpp` — `TaskStatus_t.xCoreID` does not exist on FreeRTOS 10.**
    The Phase 1 fix (item 11) replaced `xTaskGetAffinity()` with a
    `uxTaskGetSystemState()` + `xCoreID` lookup. `xCoreID` was added in
    FreeRTOS 11 (core 3.x+); on core 2.0.17 / FreeRTOS 10 the field does not
    exist, so the S3 build failed with `'struct xTASK_STATUS' has no member
    named 'xCoreID'`. Fix: the `sysSt`/`nSys` lookup and the `xCoreID` read
    are now inside `#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)`;
    on core 2.x the original `xTaskGetAffinity(st[i].h)` call is kept. Same
    guard style as `print.cpp` / `led.cpp` / `crashlog.cpp`.
16. **`shelfmsg.cpp` — `#if TIDYOS_ESPNOW` read before `config.h` was included.**
    The Phase 1 change (item 13) wrapped `#include <esp_now.h>` in
    `#if TIDYOS_ESPNOW`, but `shelfmsg.cpp` never included `config.h` before
    that line (it arrived only transitively, later, via `core.h`). An
    undefined macro in `#if` is 0, so `esp_now.h` was skipped on *every*
    board; on S3 the later `#if TIDYOS_ESPNOW` guards (after `config.h` was
    in) evaluated to 1, so the ESP-NOW code compiled without the header
    (`'esp_now_peer_info_t' was not declared in this scope`, etc.). On P4
    it only worked by accident (no ESP-NOW wanted there anyway). Fix:
    `#include "config.h"` is now the first include in `shelfmsg.cpp`, with a
    comment explaining the ordering. The other gated files were audited for
    the same pattern (`rf_engine.cpp`, `input.cpp`, `core.cpp`,
    `media_apps.h` includers, `screen.cpp`, `update.cpp`, `crashlog.cpp`,
    `led.cpp`, `apps.cpp`) — all include `config.h` (directly or via
    `core.h`) before their first `TIDYOS_*` use; no other file had the bug.

### FabGL headless test on S3 — skipped, does not apply

`FabGLHeadlessTest` is explicitly a P4-only test (its header says
"ESP32-P4 / Arduino core 4.0.0"): it exercises `VGA8Controller` +
`setHeadless(true)`, the P4 headless framebuffer path. The S3 target runs
TidyOS in HTML5 mode with no VGA controller at all, so that test has no
meaning on S3. No S3 regression is lost: both S3 sketch builds compile and
link the whole patched `fabgl/` library, which is the actual regression check
for the FabGL patches on core 2.0.17.

### Updated open items

- **S3 regression check: DONE** (this section). Both S3 configurations pass
  with 0 errors / 0 warnings, and the P4 build still passes after the fixes.
  The P4 port is safe to push (fork-and-push is a separate, not-yet-approved
  step — nothing was pushed in this task).
- **Merged branch recompile: DONE 2026-12-08** — see the "Merged branch
  recompile" section below. The pushed `esp32-p4` branch (commit `7414cf4a`,
  3.6.8 base) builds cleanly on S3 base + full and on P4. The merged P4
  firmware is the one Wayne should flash.
- Hardware boot on the 7B is still the outstanding Phase 1 test.

## Merged branch recompile (2026-12-08)

**Result: PASS — all three builds clean, 0 errors, 0 warnings.** The pushed
`esp32-p4` branch (commit `7414cf4a`, upstream 3.6.8 base) was cloned fresh
(`~/workspace/tidyos-p4-port/merged-check/`) and compiled from that clone —
not from the phase1 workspace — so the result reflects exactly what is on
GitHub. No fixes were needed: the 3-way merge (4 files, zero conflicts)
introduced no breakage on either board.

### Commands (same as the S3 regression section, except `--libraries` points
at the clone and the sketch path is the clone's)

S3 base / full (core 2.0.17, config `~/.arduino15-s3.yaml`):
```
arduino-cli --config-file ~/.arduino15-s3.yaml compile \
  --fqbn "esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,CPUFreq=240" \
  --libraries ~/workspace/tidyos-p4-port/merged-check/libraries \
  --build-property "compiler.cpp.extra_flags=-DTIDYOS_HTML5" \
  --build-property "compiler.c.elf.extra_flags=-Wl,--wrap=ff_disk_read -Wl,--wrap=ff_disk_write -Wl,--wrap=esp_panic_handler" \
  --build-property "upload.maximum_size=3145728" \
  --build-property "runtime.tools.ctags.path=$HOME/.arduino15/packages/builtin/tools/ctags/5.8-arduino12" \
  --build-path ~/workspace/tidyos-p4-port/phase1/build-merged-s3 --jobs 1 \
  ~/workspace/tidyos-p4-port/merged-check/source/TidyOSPro/TidyOSPro.ino
```
Full adds `-DTIDY_ALL_APPS=1 -mtext-section-literals` and build path
`build-merged-s3-full`. P4 (core 4.0.0, default config):
```
arduino-cli compile --fqbn "esp32:esp32:esp32p4:ChipVariant=prev3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,UploadSpeed=921600" \
  --libraries ~/workspace/tidyos-p4-port/merged-check/libraries \
  --build-path ~/workspace/tidyos-p4-port/phase1/build-merged-p4 --jobs 1 \
  ~/workspace/tidyos-p4-port/merged-check/source/TidyOSPro/TidyOSPro.ino
```
Build logs: `build-merged-s3.log`, `build-merged-s3-full.log`,
`build-merged-p4.log`. Scripts: `run-merged-builds.sh`,
`run-merged-s3.sh`.

### Results

| Build | Result | Program | Globals |
|---|---|---|---|
| S3 base (V4, core 2.0.17) | PASS, 0 errors, 0 warnings | 2,430,225 B (77% of 3,145,728) | 99,040 B (30%) |
| S3 full (`-DTIDY_ALL_APPS=1`, core 2.0.17) | PASS, 0 errors, 0 warnings | 2,775,349 B (88% of 3,145,728) | 101,952 B (31%) |
| P4 (core 4.0.0) | PASS, 0 errors, 0 warnings | 2,518,786 B (53% of 4,718,592) | 69,136 B (21%) |

Sizes vs the pre-merge builds: S3 base +3,116 B, S3 full +3,148 B, P4 +16 B
— the upstream 3.6.7/3.6.8 changes (MIDI-to-WAV rendering, Wi-Fi status
line). Globals identical on all three. S3 firmware:
`build-merged-s3/TidyOSPro.ino.bin` (2,430,640 B, md5
`6b420f1b11321a57599b21784de39103`),
`build-merged-s3-full/TidyOSPro.ino.bin` (2,775,760 B, md5
`80558376e2b84df32ac8a936bf9fe1dd`).

### Toolchain hiccups (environment, not code)

1. `arduino-cli` was not on PATH in the build shell — the script now puts
   `$HOME/.local/bin` on PATH (`~/.local/bin/arduino-cli`, 1.6.0).
2. The first S3 runs failed before any compilation with
   `ModuleNotFoundError: No module named 'serial'` — core 2.0.17's esptool
   is a Python script and pyserial had been wiped by a VM restart since the
   S3 regression session. Reinstalled with
   `pip3 install --break-system-packages pyserial` (3.5); the S3 builds
   then passed. The P4 build was unaffected (core 4.0.0's esptool 5.3.1 is
   a PyInstaller binary).

### Firmware to flash (merged branch — use this, not the pre-merge build)

`TidyOSPro/firmware-merged/` (copied from `build-merged-p4/`):
- `TidyOSPro-merged.ino.bin` — 2,520,400 bytes, md5
  `f699a5b7add3bc3bb7d5f1617b03ec51` (pre-merge was 2,520,176 bytes, md5
  `a40ef47aedf100fd750714c2ecb20045` — do not confuse them)
- `TidyOSPro-merged.ino.merged.bin` — 32 MB full image, md5
  `032d26cf9196745bb29bed73724dcdb3`
- Plus `.elf`, `.bootloader.bin`, `.partitions.bin`, `boot_app0.bin` (same
  `-merged` naming).

**Hardware boot (the real Phase 1 test) is still outstanding:** Wayne to
flash `TidyOSPro-merged.ino.bin` (or the merged image) to the 7B and report:
serial output at 115200, hotspot up, desktop page at 192.168.4.1.

## Boot loop on the 7B — partition overflow (found 2026-12-08, fixed as v2)

Wayne flashed the merged v1 firmware and the board reset every ~3 s with no
Wi-Fi and no app output. Serial log (115200) repeated:
`ESP-ROM:esp32p4-eco7-20260109`, `rst:0x10 (CHIP_LP_WDT_RESET)`,
`boot:0xf (SPI_FAST_FLASH_BOOT)`, the ROM loads the second-stage bootloader
and jumps to `entry 0x4ff28ed0` — then silence, then the same cycle. The
second-stage bootloader log level is ERROR (`CONFIG_BOOTLOADER_LOG_LEVEL_ERROR`,
`CORE_DEBUG_LEVEL=0`), so a failed boot prints nothing and the LP watchdog
resets the chip.

Root cause: the flashed partition table is the sketch-local S3 dual-boot
`partitions.csv`, whose factory slot (`menu`, 0x10000, 0x70000 = 448 KB) is
far too small for the 2,520,400-byte TidyOS Pro app. The web flasher (and the
Arduino build's own `flash_args`) put the app at 0x10000, so it overflowed
the factory slot by ~2 MB and spilled across the `tidyos` (ota_0) region —
neither slot held a valid app image, so the bootloader could boot nothing.
Arduino did not catch it: its "Maximum is 4718592 bytes" size check uses the
FQBN's `app5M_fat24M_32MB` scheme, not the sketch-local partition table, so
the 2.5 MB app looked fine against a 4.7 MB limit that does not apply.

Fix (v2): a P4-only partition table, `source/TidyOSPro/partitions-p4.csv`
(copied to `partitions.csv` for the P4 build, then restored — the S3 builds
are unaffected). The factory slot IS TidyOS Pro, so the board boots straight
into it; no TidyBoot menu on P4 (Phase 1 — TidyBoot needs an SSD1306 OLED and
Heltec GPIO pins that the 7B does not have, and the menu would be invisible
with the LCD dark). Layout (32 MB flash):
`nvs` 0x9000/0x5000, `otadata` 0xe000/0x2000, `tidyos` (factory) 0x10000/
0x400000 (4 MB — the app fits with 1,673,904 bytes to spare), `tidyos_ota`
(ota_0) 0x410000/0x400000, `www` 0x810000/0x200000, `tidyfs` 0xA10000/
0x100000, `ffat` 0xB10000/0x1400000 (20 MB), `coredump` 0x1F10000/0x10000.
Data partition names match the S3 tables, so TidyOS Pro's runtime lookups
(`ffat`, `tidyfs`, `www`) work unchanged. `boot_app0.bin` (flashed at 0xe000)
selects the factory app on first boot; a future OTA update would write to
`tidyos_ota` and set otadata to boot it. The in-app updater (which stages
`update.bin` for TidyBoot to install) cannot auto-install on P4 — updates
come via the web flasher for now.

Rebuild (core 4.0.0, same command as the merged build, build path
`build-merged-p4-v2`, log `build-merged-p4-v2.log`): PASS, 0 errors,
0 warnings. Program 2,518,786 bytes (53%), globals 69,136 bytes (21%) —
identical to v1 (the app code is unchanged; the app binary differs only by
the embedded partition-table hash). Flash offsets are unchanged
(bootloader 0x2000, partitions 0x8000, boot_app0 0xe000, app 0x10000), so
`manifest-pro-p4.json` needs no change — the fix is the partition table
and the rebuilt app binary. Verified by parsing the new `partitions.bin`
and the 32 MB merged image: factory `tidyos` 0x10000/0x400000, app magic
0xE9 at 0x10000, app region byte-identical to the app binary, ota_0 empty
(0xFF), no overlaps, flash top 0x1F20000 within 32 MB.

### Firmware v2 (use this, not v1)

`TidyOSPro/firmware-merged-v2/`:
- `TidyOSPro-merged.ino.bin` — 2,520,400 bytes, md5
  `fc58971f8317f50d8719e6963be142da` (v1 was `f699a5b7add3bc3bb7d5f1617b03ec51`)
- `TidyOSPro-merged.ino.merged.bin` — 32 MB full image, md5
  `5a6c7408606bba6f1cdc850e60b62b9b`
- `TidyOSPro-merged.ino.partitions.bin` — md5
  `a7ec989919774a81702998cb504806b9` (v1 was `170aaf0f14a9bef05d53f9ad1d58fbab`)
- `TidyOSPro-merged.ino.bootloader.bin` — md5
  `4167e25ef974c76aec3dcc7cab7853b4` (unchanged from v1)
- `boot_app0.bin` — md5 `e6327541e2dc394ca2c3b3280ac0f39f` (unchanged from v1)
- Plus `.elf` (md5 `a1c9aba598b5c662c80f97da6870a019`).

Wayne must replace the 4 firmware files in the repo's `firmware/` folder with
the v2 set (same filenames, same flasher manifest) — the GitHub connector
cannot push binaries. Then hard-refresh the flasher page and Install on a P4
again. Expected serial output: the second-stage bootloader log, then
`[TidyOS] setup hotspot "TidyOS-XXXXXX" (password tidyos123) - open
http://10.1.1.250`. Hotspot SSID is `TidyOS-` plus the board ID, password
`tidyos123`, desktop at http://10.1.1.250. Hardware boot / Wi-Fi / desktop
still to be confirmed on the board.

Noted for Phase 2 (not built here): a boot splash screen like RigDeck's
("TidyOS-Pro by AC9HP"). It needs the LCD, which is dark in Phase 1 — nothing
can show until the firmware boots and the LCD is brought up.

## v2 still does not boot — Serial goes to the USB-JTAG CDC, not UART0 (found 2026-12-08, fixed as v3)

Wayne flashed all four v2 files with esptool.py (hash-verified, "Hard resetting
via RTS pin") and the board still loops identically: ROM loads the second-stage
bootloader (entry 0x4ff28ed0), then silence, then CHIP_LP_WDT_RESET every ~3 s.
No bootloader log, no app output. So the partition overflow was real but is NOT
the whole story.

### Finding 1 (confirmed, build evidence): `Serial` is the USB-JTAG CDC, not UART0

The v2 build was compiled with `ARDUINO_USB_CDC_ON_BOOT=1` +
`ARDUINO_USB_MODE=1` in all 134 compile units (see
`build-merged-p4-v2/compile_commands.json`). Those come from the ESP32P4 Dev
Module board defaults (`boards.txt`: `build.usb_mode=1`,
`build.cdc_on_boot=1`), and `HardwareSerial.h` then defines
`#define Serial HWCDCSerial` — the hardware JTAG CDC device, **not** UART0.
Every `Serial.println` in TidyOS goes to the USB-JTAG CDC port. Wayne's serial
monitor watches the USB TO UART port (UART0), which only carries the ROM
messages. **So no app output can ever appear on his monitor, even if the app
boots perfectly.** The Phase 0 spike has the same property on its core 4.0.0
build; its success was proven by the hotspot/web page, not by serial output —
the spike never proved Serial-on-UART0 works. `HWCDC::begin()` does not block
waiting for a host, so this alone does not explain the reset loop — but it
makes the loop undiagnosable, because the app's own output is invisible.

Fix (v3): add `CDCOnBoot=default` to the P4 FQBN (`boards.txt`:
`esp32p4.menu.CDCOnBoot.default.build.cdc_on_boot=0`), so
`ARDUINO_USB_CDC_ON_BOOT=0` and `Serial` is `Serial0` (UART0). Verified in
the v3 build: `compile_commands.json` shows `ARDUINO_USB_CDC_ON_BOOT=0` in
all 134 compile units.

### Finding 2 (narrowed, not yet proven): the ~3 s LP WDT reset loop

The reset itself is real (the ROM messages repeat with `rst:0x10`). What is
ruled out by analysis:
- Build config: the v2 FQBN / flash mode (DIO, 80 MHz) / flash size / PSRAM
  (HEX, 200 MHz) / bootloader log level (ERROR) / console baud (115200) are
  essentially identical between the spike (boots) and TidyOS (does not). The
  `CONFIG_ESPTOOLPY_FLASHSIZE="16MB"` quirk in the generated sdkconfig is in
  BOTH builds (an Arduino core quirk: the sdkconfig is copied from the core,
  the FQBN FlashSize only reaches esptool's flash args) — not the cause.
- Images: the v2 app is valid (esptool: checksum + validation hash valid,
  entry 0x4ff02706, DIO/80m/32MB); the v2 partitions.bin is the P4 table
  (md5 `a7ec9899…`), the app fits the 4 MB factory slot with 1.6 MB to spare,
  no overlaps; the ROM loads the v2 bootloader (entry 0x4ff28ed0 matches).
- Global constructors: all trivial (`Settings`, `Preferences`, `TidyApp` has
  no constructor, `Gnss` is a plain struct, `std::mutex`, `SPIClass`,
  `WiFiServer`/`WiFiUDP`, U8G2). `crashBegin()` / `ledBegin()` (LED_PIN is -1
  on P4) / `initArduino()` (PSRAM heap add, NVS init) are standard and safe.
- The second-stage bootloader is the same configuration that boots the spike,
  so a bootloader-side hang is unlikely; the hang is most likely in the app
  before `setup()` completes — but without Serial on UART0 there was no way
  to see how far it gets.

What v3 proves: with Serial on UART0 and the version print + diagnostics as
the first thing in `setup()`, Wayne's next serial log shows exactly how far
the app gets. If v3 prints the version + diagnostics and then stops, the hang
is later in `setup()` (Wi-Fi / FabGL / SD / web screen) and can be bisected
from there. If v3 prints nothing even on UART0, the hang is before `setup()`
(bootloader, IDF init, or global constructors).

### Job 1 — version print on startup (Wayne's request, in v3)

`core.cpp` `setup()`: immediately after `Serial.begin(115200)` (before
`crashBegin()`, the Preferences read, `ledBegin()`, Wi-Fi/C6, FabGL, SD, or
any other init) it now prints:
`[TidyOS] TidyOS Pro 3.6.8 (ESP32-P4 port, Phase 1) starting...`
(built from `TIDYOS_VERSION`, existing `[TidyOS]` log style), followed by
early diagnostics, also before any heavy init:
- flash size (`ESP.getFlashChipSize()`), PSRAM size + free
  (`ESP.getPsramSize()` / `ESP.getFreePsram()`), heap free
- partition summary: factory `tidyos` offset/size, ota_0 `tidyos_ota`
  offset/size, running partition (via `esp_partition_find_first` /
  `esp_ota_get_running_partition()`; headers already included).
The existing later `[TidyOS Pro] 3.6.8 (...) starting` line is kept unchanged.

### v3 build (core 4.0.0, same as v2 plus the two FQBN changes)

FQBN:
`esp32:esp32:esp32p4:ChipVariant=prev3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,CDCOnBoot=default,DebugLevel=info,UploadSpeed=921600`
`CDCOnBoot=default` → Serial on UART0 (above). `DebugLevel=info` →
`CORE_DEBUG_LEVEL=3` (app IDF logs at INFO; verified in
`compile_commands.json`). Note: the bootloader log level stays ERROR — the
build's sdkconfig is copied verbatim from the core
(`platform.txt` prebuild hook), so no FQBN option raises it; the bootloader
still prints ERRORS (e.g. invalid app image / bad partition table) on UART0,
which is the failure mode that matters. Build path `build-merged-p4-v3`,
log `build-merged-p4-v3.log`, script `run-p4-v3-build.sh` (same
swap-partitions-p4.csv dance as v2). **PASS, 0 errors, 0 warnings.**
Program 2,568,970 bytes (54%), globals 69,176 bytes (21%) — up 50,184 bytes
from v2 (DebugLevel=info log strings + the diagnostic code). Flash offsets
unchanged (bootloader 0x2000, partitions 0x8000, boot_app0 0xe000, app
0x10000), so `manifest-pro-p4.json` needs no change. The v2 partition layout
is unchanged.

Verified by parsing the new `partitions.bin` and the 32 MB merged image:
factory `tidyos` 0x10000/0x400000, app magic 0xE9 at 0x10000, app region
byte-identical to the app binary, ota_0 empty (0xFF), bootloader magic 0xE9
at 0x2000, no overlaps, flash top 0x1F20000 within 32 MB. The version +
diagnostic strings are present in the app binary; esptool image-info: app
valid (checksum + validation hash valid, entry 0x4ff02706).

### Firmware v3 (use this, not v2)

`TidyOSPro/firmware-merged-v3/`:
- `TidyOSPro-merged.ino.bin` — 2,570,592 bytes, md5
  `9118cd8d0cb1769f9b806cc362e12cc0`
- `TidyOSPro-merged.ino.merged.bin` — 32 MB full image, md5
  `37b65dc8119421a9ee9c373caf3b1e2e`
- `TidyOSPro-merged.ino.partitions.bin` — md5
  `a7ec989919774a81702998cb504806b9` (identical to v2 — same table)
- `TidyOSPro-merged.ino.bootloader.bin` — md5
  `4167e25ef974c76aec3dcc7cab7853b4` (identical to v2 — same bootloader)
- `boot_app0.bin` — md5 `e6327541e2dc394ca2c3b3280ac0f39f` (unchanged)
- Plus `.elf` (md5 `af8e0ed1bba75b7dfd517b44f0669888`).

Source changes pushed to the fork (commit `152eb78d`, `esp32-p4` branch):
`source/TidyOSPro/core.cpp` (version print + diagnostics) and
`docs/BUILD_LOG.md` (this section). Binaries are NOT in the repo — Wayne
must flash the v3 files himself (esptool, or upload them to `firmware/` and
use the web flasher). Expected serial output on the USB TO UART monitor at
115200 (this is the first build whose app output appears there):
```
ESP-ROM:esp32p4-eco7-20260109
... (ROM loads the second-stage bootloader)
[TidyOS] TidyOS Pro 3.6.8 (ESP32-P4 port, Phase 1) starting...
[TidyOS] flash size: 33554432 bytes (32.0 MB)
[TidyOS] PSRAM: 16777216 bytes (16.0 MB), free ...
[TidyOS] heap free: ...
[TidyOS] factory partition: tidyos at 0x10000 size 0x400000
[TidyOS] ota_0 partition: tidyos_ota at 0x410000 size 0x400000
[TidyOS] running partition: tidyos
[TidyOS Pro] 3.6.8 (ESP32-P4 7-inch) starting
... then the existing setup lines, and (if setup completes) the hotspot line:
[TidyOS] setup hotspot "TidyOS-XXXXXX" (password tidyos123) - open http://10.1.1.250
```
If the log stops after the version/diagnostics lines, the hang is in
`setup()` after that point — report the last line seen. If nothing appears
after the ROM lines even with v3, the hang is before `setup()` (bootloader /
IDF init / global constructors). Hardware boot / Wi-Fi / desktop still to be
confirmed on the board.

Noted for Phase 2 (not built here): a boot splash screen like RigDeck's
("TidyOS-Pro by AC9HP"). It needs the LCD, which is dark in Phase 1 — nothing
can show until the firmware boots and the LCD is brought up.
## 2026-12-08 (evening) — TidyOS v4: v3 source, ChipVariant=postv3 (the ONLY change)

Both postv3 minimal variants booted on Wayne's board (Variant A IDE-exact and
Variant B postv3 + TidyOS settings), so postv3 is confirmed as the fix and
PSRAM on / 32M / P4 table are fine with it. v4 is the real TidyOS rebuilt
with the same fix and nothing else changed.

### v4 build (core 4.0.0, arduino-cli 1.6.0, bundled esptool 5.3.1)

FQBN — v3's FQBN with ONLY ChipVariant changed prev3 → postv3:
`esp32:esp32:esp32p4:ChipVariant=postv3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,CDCOnBoot=default,DebugLevel=info,UploadSpeed=921600`
Sketch source: `merged-check/source/TidyOSPro`, verified identical to the
fork's `esp32-p4` branch at `f14f5e8` (core.cpp diff 0 lines,
partitions-p4.csv md5 `2af40cd11ff74f01b65ca0b0701ea193` — same as the fork).
Libraries: `merged-check/libraries` (patched FabGL). Build path
`build-merged-p4-v4`, log `build-merged-p4-v4.log`, script
`run-p4-v4-build.sh` (same swap-partitions-p4.csv dance as v2/v3; the S3
dual-boot partitions.csv was restored afterwards).
**PASS, 0 errors, 0 warnings** (the "Error initializing instance"
index-download noise is the known harmless one, same as every VM build).
Program 2,556,726 bytes (54%), globals 69,224 bytes (21%) — 12,244 bytes
smaller than v3's sketch size (postv3 codegen). `CDCOnBoot=0` in all 134
compile units (Serial = UART0), `CORE_DEBUG_LEVEL=3` in all 134 units
(DebugLevel=info). Flash offsets unchanged (bootloader 0x2000, partitions
0x8000, boot_app0 0xe000, app 0x10000), so `manifest-pro-p4.json` needs no
change. No sketch, config.h, or partitions-p4.csv change; no binaries
pushed to GitHub.

Verified by parsing the app binary and the 32 MB merged image:
- App header valid: magic 0xE9, 8 segments, flash byte 0x5f (32MB/80M),
  entry 0x4ff2255c. App ends 0x2811a0, factory slot ends 0x410000 —
  1,633,888 bytes spare, no overlap with ota_0.
- Version print + diagnostic strings PRESENT in the app binary:
  `[TidyOS] TidyOS Pro 3.6.8 (ESP32-P4 port, Phase 1) starting...`,
  `flash size:`, `PSRAM:`, `heap free:`, `factory partition:`,
  `ota_0 partition:`, `running partition:`, `[TidyOS Pro] 3.6.8`,
  `tidyos123`, `10.1.1.250`, `[TidyOS] no Wi-Fi saved yet`.
- Note: the literal `"[TidyOS] hotspot:"` log line is absent from the v4
  binary — but it is absent from the v3 binary too. Its function
  `apNetConfig()` (screen.cpp:1139) is defined but never called, so the
  linker eliminates it and its strings in both builds. The live AP path is
  `apStart()` (screen.cpp:1180, called from four places); the AP name
  prefix `TidyOS-`, password `tidyos123`, and `10.1.1.250` are all present.
  Pre-existing quirk, not a v4 regression.
- Merged image: partition magic `aa50` at 0x8000, app magic 0xE9 at
  0x10000, bootloader magic 0xE9 at 0x2000, app/bootloader/partitions
  regions byte-identical to the .bin files, ota_0 all 0xFF, flash top
  within 32 MB. Partitions decode to the P4 table (tidyos factory
  0x10000/0x400000, tidyos_ota 0x410000/0x400000, www, tidyfs, ffat,
  coredump).

### Firmware v4 (use this, not v3)

`TidyOSPro/firmware-merged-v4/`:
- `TidyOSPro-merged.ino.bin` — 2,560,416 bytes, md5
  `5aa03da9b1c9182d31f813058eb11be0` (10,176 bytes smaller than v3's app)
- `TidyOSPro-merged.ino.merged.bin` — 32 MB full image, md5
  `d30b4a97b23e6b241e2489d823fb6ec4`
- `TidyOSPro-merged.ino.partitions.bin` — md5
  `a7ec989919774a81702998cb504806b9` (identical to v2/v3 — same P4 table)
- `TidyOSPro-merged.ino.bootloader.bin` — 21,904 bytes, md5
  `92088d6e44987cb27ee7bd9d53488601` — **BYTE-IDENTICAL to Variant B's
  bootloader** (same FQBN), the expected cross-check. Entry 0x4ffab2c0,
  same as the IDE bootloader.
- `boot_app0.bin` — md5 `e6327541e2dc394ca2c3b3280ac0f39f` (unchanged)
- Plus `.elf` (md5 `cb910c646ce20e60d6865e194af56106`) and `flash.bat`.
- Zip `tidyos-p4-firmware-v4.zip` — 1,428,754 bytes, md5
  `06a697521f318c4e7d1351fc7f6c529a` (four .bin files + flash.bat,
  contents verified byte-identical to the folder).

Flash (close the serial monitor first): `.\flash.bat 5` in PowerShell
(for COM5). Expected on the USB TO UART monitor at 115200:
```
[TidyOS] TidyOS Pro 3.6.8 (ESP32-P4 port, Phase 1) starting...
[TidyOS] flash size: 33554432 bytes (32.0 MB)
[TidyOS] PSRAM: 16777216 bytes (16.0 MB), free ...
[TidyOS] heap free: ...
[TidyOS] factory partition: tidyos at 0x10000 size 0x400000
[TidyOS] ota_0 partition: tidyos_ota at 0x410000 size 0x400000
[TidyOS] running partition: tidyos
[TidyOS Pro] 3.6.8 (ESP32-P4 7-inch) starting
... then the existing setup lines, and (if setup completes) the hotspot
TidyOS-XXXXXX (password tidyos123), desktop at http://10.1.1.250
```

### How to read the hardware result (still to be confirmed)

- **v4 boots (version print + hotspot + desktop):** postv3 was the fix,
  Phase 1 is unblocked. Next: LCD bring-up + the "TidyOS-Pro by AC9HP"
  splash (Phase 2), and update the web flasher's firmware files to v4.
- **v4 does NOT boot:** unexpected — both postv3 minimal variants booted
  with these exact settings, so the hang would be inside TidyOS itself
  (not the shared layer). Fallback: build TidyOS in the Arduino IDE from
  the fork's esp32-p4 branch using the IDE instructions
  (`ide-build-instructions.md` — postv3 + PSRAM on + 32M + P4 table),
  and if that boots, diff its binaries against the VM v4 to find what
  differs; if the IDE TidyOS also fails, bisect TidyOS by stripping
  setup() to just the version print + delay loop and re-adding init
  steps one at a time (Wi-Fi/C6 → FabGL → SD → Preferences).

## 2026-12-08 (evening) — TidyOS v5: start the AP from setup(), fix the missing hotspot

v4 booted on Wayne's board (serial log 2026-12-08 19:32: PSRAM, Preferences,
ESP-Hosted Wi-Fi init) but **no hotspot appeared** and the version print was
not visible in the capture. The log ended at 2.6 s with 8x
`gpio_reset_pin(498)` errors. Investigation found the hotspot was never
started at all — and the root cause was bigger than the AP call site.

### Root cause: include order made the screen functions inline stubs (v4)

`core.cpp` includes `"screen.h"` at line 10 but `"core.h"` (which includes
`config.h`, which defines `TIDYOS_HTML5` for the P4) only at line 26.
`apps.cpp` has the same order (screen.h line 3, core.h line 11). So when
`screen.h` was processed for those files, `TIDYOS_HTML5` was undefined and
they got the `#else` inline stubs (`inline void screenBegin() {}`,
`inline void screenStartAp() {}`, `screenApOn()` returning false, ...).
`screen.cpp` itself includes `config.h` first, so it compiled the real
functions — but nothing ever called them. Result in v4: the desktop/web
server never started, `apManage()` never ran, the AP was never started,
and no hotspot could appear. The binary proof: v4's app had NO
`apStart`/`"[TidyOS] setup hotspot"` strings and no `screenBegin`/
`screenStartAp` symbols, while `screen.cpp.o` contained them all.

Why S3 never hit this: the S3 build passes `-DTIDYOS_HTML5` on the command
line (`compiler.cpp.extra_flags` in `run-merged-s3.sh`), so the macro is
defined before any header is processed and include order doesn't matter.
The P4 build had no such flag and relied on `config.h`.

### v5 changes (source, on top of v4 — nothing else changed)

1. **AP from `setup()`**: new `screenStartAp()` (screen.h decl, screen.cpp
   def after `apStart()`; calls `apStart()` only when no SSID is saved or
   hotspot mode is on, mirroring `apManage()`'s condition). `core.cpp`
   `setup()` calls it synchronously right after `netBegin()`, guarded by
   `#ifdef TIDYOS_HTML5`. Mirrors the Phase 0 spike, whose AP works.
   `apManage()` still takes over management afterwards.
2. **`releaseVgaPins()` guard**: `#ifdef TIDYOS_V4` →
   `#if defined(TIDYOS_V4) || defined(TIDYOS_P4)`. Silences the 8
   `gpio_reset_pin(498)` errors on P4 (the VGA pins are all `GPIO_NUM_NC`).
3. **`ESP_LOGI` tracing** (tag `"TidyOS"`) in screen.cpp: `apStart()`
   entry, the `WiFi.softAP()` return value, exit after `s_ap = true`, a log
   in `screenStartAp()`, and logs in `apManage()` at both `apStart()` call
   sites. Makes the next serial log decisive.
4. **Include-order fix (the actual root cause)**: `screen.h` now includes
   `"config.h"` first, so it always sees the real `TIDYOS_HTML5` value no
   matter who includes it. The P4 build script also passes
   `-DTIDYOS_HTML5` (`compiler.cpp.extra_flags`), mirroring the S3 build.
   Belt and braces: either fix alone would do it; both together make the
   failure mode impossible to reintroduce by reordering includes.

Note: the first v5 build (before fix 4) compiled clean but its app binary
had NONE of the new `ESP_LOGI` strings and no `screenBegin`/`screenStartAp`
symbols — the stubs were still in effect, which is how the root cause was
found. That build was discarded; the v5 below is the rebuild with fix 4.

### v5 build (core 4.0.0, arduino-cli 1.6.0, bundled esptool 5.3.1)

FQBN — v4's FQBN plus the `-DTIDYOS_HTML5` build property:
`esp32:esp32:esp32p4:ChipVariant=postv3,PSRAM=enabled,FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,CDCOnBoot=default,DebugLevel=info,UploadSpeed=921600`
Sketch source: `merged-check/source/TidyOSPro` (v5 edits + include fix).
Libraries: `merged-check/libraries` (patched FabGL). Build path
`build-merged-p4-v5`, log `build-merged-p4-v5.log`, script
`run-p4-v5-build.sh` (same swap-partitions-p4.csv dance; the S3 dual-boot
partitions.csv was restored afterwards).
**PASS, 0 errors, 0 warnings** (the "Error initializing instance"
index-download noise is the known harmless one, same as every VM build).
Program 2,657,972 bytes (56%), globals 78,480 bytes (23%) — ~101 KB larger
than the first (stubbed) v5 build, because the screen/desktop code is now
actually linked. `CDCOnBoot=0` (Serial = UART0), `CORE_DEBUG_LEVEL=3`
(DebugLevel=info). Flash offsets unchanged, so `manifest-pro-p4.json`
needs no change. No binaries pushed to GitHub.

Verified by parsing the app binary and the 32 MB merged image:
- App header valid: magic 0xE9, 8 segments, flash byte 0x5f (32MB/80M),
  entry 0x4ff2255c (same as v4). App ends 0x299d20, factory slot ends
  0x410000 — 1,532,640 bytes spare, no overlap with ota_0.
- Version print + diagnostic strings PRESENT, plus `tidyos123` and
  `10.1.1.250`.
- The new `ESP_LOGI` strings PRESENT: `apStart: entry`,
  `apStart: softAP returned`, `apStart: exit, hotspot`,
  `screenStartAp: starting hotspot`, `apManage: starting hotspot`, and
  `[TidyOS] setup hotspot`.
- `screenBegin`, `screenStartAp`, `apStart`, `screenTask` all present as
  symbols in the .elf; `core.cpp.o` now references `screenBegin` /
  `screenStartAp` / `screenApOn` (the real functions, not stubs).
- Merged image: partition magic `aa50` at 0x8000, app magic 0xE9 at
  0x10000, bootloader magic 0xE9 at 0x2000, app/bootloader/partitions
  regions byte-identical to the .bin files, ota_0 all 0xFF, flash top
  within 32 MB. Partitions decode to the P4 table.

### S3 regression (core 2.0.17, same run)

- S3 base: **PASS, 0 errors, 0 warnings**. Program 2,431,005 bytes (77%).
- S3 full (`-DTIDY_ALL_APPS=1`): **PASS, 0 errors, 0 warnings**. Program
  2,776,093 bytes (88%), globals 101,952 bytes (31%).
- First S3 attempt failed on a missing `pyserial` (wiped by a VM restart);
  reinstalled pyserial 3.5 and both builds passed. Not a v5 breakage.

### Firmware v5 (use this, not v4)

`TidyOSPro/firmware-merged-v5/`:
- `TidyOSPro-merged.ino.bin` — 2,661,664 bytes, md5
  `84ae8e2a73fbc29ae23e9ea084c37c4d`
- `TidyOSPro-merged.ino.merged.bin` — 32 MB full image, md5
  `e181555ae731b46cef57976b818479b9`
- `TidyOSPro-merged.ino.partitions.bin` — md5
  `a7ec989919774a81702998cb504806b9` (identical to v2/v3/v4 — same P4 table)
- `TidyOSPro-merged.ino.bootloader.bin` — 21,904 bytes, md5
  `92088d6e44987cb27ee7bd9d53488601` — **BYTE-IDENTICAL to v4's bootloader**
  (same FQBN). Entry 0x4ffab2c0, same as the IDE bootloader.
- `boot_app0.bin` — md5 `e6327541e2dc394ca2c3b3280ac0f39f` (unchanged)
- Plus `.elf` (md5 `2295571c843ce3a1b4aec215ba817380`) and `flash.bat`.
- Zip `tidyos-p4-firmware-v5.zip` — 1,473,530 bytes, md5
  `25dce9ff8b542f68d1557e67564327de` (four .bin files + flash.bat,
  contents verified byte-identical to the folder).

Flash (close the serial monitor first): `.\flash.bat 5` in PowerShell
(for COM5). Expected on the USB TO UART monitor at 115200:
```
[TidyOS] TidyOS Pro 3.6.8 (ESP32-P4 port, Phase 1) starting...
[TidyOS] flash size: 33554432 bytes (32.0 MB)
[TidyOS] PSRAM: 16777216 bytes (16.0 MB), free ...
[TidyOS] heap free: ...
[TidyOS] factory partition: tidyos at 0x10000 size 0x400000
[TidyOS] ota_0 partition: tidyos_ota at 0x410000 size 0x400000
[TidyOS] running partition: tidyos
[TidyOS Pro] 3.6.8 (ESP32-P4 7-inch) starting
... then the existing setup lines, including the new v5 lines:
screenStartAp: starting hotspot from setup() (no saved Wi-Fi / hotspot mode)
apStart: entry (s_ap=0)
apStart: softAP returned 1
apStart: exit, hotspot "TidyOS-XXXXXX" up, IP 10.1.1.250
[TidyOS] setup hotspot "TidyOS-XXXXXX" (password tidyos123) - open http://10.1.1.250
... then the hotspot TidyOS-XXXXXX (password tidyos123), desktop at http://10.1.1.250
```

### How to read the hardware result (still to be confirmed)

- **v5 boots with hotspot + desktop:** the root cause is fixed and Phase 1
  is unblocked. Next: LCD bring-up + the "TidyOS-Pro by AC9HP" splash
  (Phase 2), and update the web flasher's firmware files to v5.
- **v5 boots but still no hotspot:** the new log lines are decisive — if
  `screenStartAp` never appears, `setup()` isn't reaching it; if `apStart:
  entry` appears but `softAP returned 0`, the C6/esp-hosted link is refusing
  the AP (try the RigDeck C6 firmware fallback); if `apStart: exit` appears
  but no network is visible, the AP is up but the radio isn't transmitting
  (check the C6 firmware / antenna). The fallback probe is a minimal app
  that creates a core-0 task calling `WiFi.softAP()`, to prove whether a
  non-Arduino task can start an AP at all.
- **v5 does NOT boot:** unexpected — the boot path is unchanged from v4
  (same bootloader, same FQBN, same partitions) and v4 booted. Fallback:
  build TidyOS in the Arduino IDE from the fork's `esp32-p4` branch using
  `ide-build-instructions.md` and diff its binaries against the VM v5.
