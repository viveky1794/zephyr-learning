# Memory — esp32_ili9488

> Context snapshot of this folder, generated 2026-12-11 for future
> development sessions. Summarizes hand-written sources in full and
> generated/binary assets by metadata (raw pixel arrays omitted).
> Workspace root: `/home/vivek/workspace/zephyer-ws/esp32_ili9488`

## 1. Project summary

- **What:** Zephyr RTOS demo that drives an **ILI9488 TFT display
  (320×480, portrait, RGB888)** over SPI from an **ESP32** dev board.
  On boot it shows a solid red screen for 3 s, then a full-screen
  static bitmap, then idles forever.
- **Board:** `doit_esp32_devkit_v1`, qualifier `esp32/procpu`
  (see `CMakeLists.txt`, `README.md`, `build/build_info.yml`).
- **Framework/API:** Zephyr **display driver API** (`display_write`,
  `display_blanking_off`, …) over **MIPI-DBI over SPI**
  (`zephyr,mipi-dbi-spi` + `ilitek,ili9488`). No LVGL or other UI
  framework — raw framebuffer writes only.
- **Touch:** not used. Display is **write-only** (no MISO readback).

## 2. Folder layout

```text
esp32_ili9488/
├── CMakeLists.txt        # Zephyr app build, board preset
├── prj.conf              # Kconfig enables (8 lines)
├── app.overlay           # Devicetree: SPI3 + ILI9488 + backlight pin
├── README.md             # Build steps (short, incomplete — see §9)
├── memory.md             # This file
├── .gitignore            # 2 lines: build.log, ./build/
├── src/
│   ├── main.c                                # the whole application (~180 lines)
│   ├── image_320x480_bgr888_from_landscape.h # USED by main.c (2.96 MB)
│   ├── image_320x480_bgr888.h                # unused variant (2.96 MB)
│   └── image_100x100_bgr888.h                # unused test image (193 KB)
├── documents/            # reference material + image sources (not compiled)
│   ├── ILI9488DataSheet.pdf      # 10.8 MB datasheet
│   ├── ili9488.jpg               # 1404×808 photo of the display/module
│   ├── image.png                 # 1024×1536 PNG (3.1 MB)
│   ├── landscape_bgr888.h        # original 1672×941 array (30.3 MB)
│   └── image_*.h                 # byte-identical copies of the src/ headers
├── build/                # Zephyr/CMake build dir (untracked, regenerable)
└── cscope.* , tags, ctags.files  # editor index artifacts (untracked, HUGE — see §10)
```

Git: branch `esp32_ili9488` (origin `esp32_ili9488`, `master`), 2 commits
by vivek yadav — `f2d60ba` "1st base commit for the project",
`3e26e99` "Add necessary documents for this project".
At snapshot time HEAD was in a detached/rebasing state
(`* (no branch, rebasing esp32_ili9488)`) — check `git status` before
committing.

## 3. Build configuration

### `CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.20.0)
# Add this line so we do not need to pass the board name again and again during build
set(BOARD doit_esp32_devkit_v1/esp32/procpu)
find_package(Zephyr)
project(esp32_spi_display)
target_sources(app PRIVATE src/main.c)
```

Only `src/main.c` is compiled; the image headers are pulled in via
`#include` from `main.c`. Project name: `esp32_spi_display`.

### `prj.conf` (verbatim)

```text
CONFIG_SPI=y
CONFIG_GPIO=y
CONFIG_CONSOLE=y
CONFIG_SERIAL=y
CONFIG_PRINTK=y
CONFIG_DISPLAY=y
CONFIG_LOG=y
CONFIG_DISPLAY_LOG_LEVEL_DBG=n
```

Notes:

- There is **no explicit** `CONFIG_ILI9488`/`CONFIG_MIPI_DBI` in
  `prj.conf` — those are auto-selected by the devicetree overlay.
  Generated `build/zephyr/.config` confirms: `CONFIG_ILI9XXX=y`,
  `CONFIG_ILI9488=y`, `CONFIG_MIPI_DBI=y`, `CONFIG_MIPI_DBI_SPI=y`,
  `CONFIG_ESP32_SPIM=y`, and `CONFIG_ILI9XXX_READ` unset (write-only).
- `CONFIG_DISPLAY_LOG_LEVEL_DBG=n` leaves the display log at the
  default level (3) in the generated config.

### Build environment (recorded in `build/build_info.yml`)

| Item | Value |
|---|---|
| Zephyr version | 4.5.99 |
| West version | 1.5.0, topdir `/home/vivek/zephyrproject` |
| Zephyr base | `/home/vivek/zephyrproject/zephyr` |
| Toolchain | `zephyr` SDK at `/home/vivek/workspace/zephyer-ws/zephyr-sdk-1.0.1` |
| CMake | 3.28.3 (from `build/CMakeFiles`) |

### Build commands (from `README.md`)

```bash
source .venv/bin/activate   # NOTE: no .venv exists in this repo folder;
                            # recorded venv is /home/vivek/zephyrproject/.venv
west boards                 # sanity-check supported boards
west build -b doit_esp32_devkit_v1/esp32/procpu -p always .
```

`-b` is redundant because `CMakeLists.txt` presets `BOARD`, but keep
it for explicitness. No flash/run command is documented in the repo
(step 4 of the README build list is blank).

Existing build artifacts: `build/zephyr/zephyr.bin` (636 KB),
`build/zephyr/zephyr.elf` (2.6 MB), plus generated `zephyr.dts` /
`.config` reflecting the overlay below.

## 4. Hardware wiring

Canonical table is the comment header in `src/main.c`; pin numbers are
cross-checked against `app.overlay` and the board pinctrl
[`doit_esp32_devkit_v1-pinctrl.dtsi`, `spim3_default` = MOSI GPIO23,
SCK GPIO18, MISO GPIO19, CSEL GPIO5 — but CS is overridden to GPIO15
in the overlay, see §5].

| TFT pin | ESP32 | GPIO | Notes |
|---|---|---|---|
| VCC | 5V / 3.3V | — | module rated 3.3–5 V, ~0.62 W; prefer 5 V rail (see §12) |
| GND | GND | — | |
| CS | D15 | 15 | active-low, via `cs-gpios` in overlay |
| RESET | D4 | 4 | active-low (`reset-gpios`) |
| DC/RS | D2 | 2 | active-high (`dc-gpios`) |
| MOSI (SDI) | D23 | 23 | SPI3 MOSI |
| SCK | D18 | 18 | SPI3 clock |
| LED (backlight) | D32 | 32 | active-high via `zephyr,user` `bl-gpios = <&gpio1 0 …>` (see §12) |
| MISO (SDO) | — | (19 in pinctrl) | **not connected** — write-only mode |
| T_CLK, T_CS, T_DIN, T_DO, T_IRQ | — | — | touch pins unconnected/unused |

## 5. Devicetree overlay — `app.overlay`

(Apache-2.0 header, Copyright (c) 2020 Teslabs Engineering S.L.)

- Disables `spi2`; enables **`spi3`** with
  `pinctrl-0 = <&spim3_default>`, `cs-gpios = <&gpio0 15 GPIO_ACTIVE_LOW>`.
- Adds `/zephyr,user { bl-gpios = <&gpio1 0 GPIO_ACTIVE_HIGH>; }`
  — consumed by `main.c` to drive the backlight. (GPIO32 = gpio1 pin 0;
  `<&gpio0 32>` was invalid — see §12.)
- Adds node `esp32_mipi_dbi_tft_ili9488`, compatible
  `zephyr,mipi-dbi-spi`, with `dc-gpios` GPIO2,
  `reset-gpios` GPIO4 (active-low), `spi-dev = <&spi3>`,
  `write-only;`, `#address-cells = <1>`, `#size-cells = <0>`.
- Child display node `ili9488: display@0`,
  compatible `ilitek,ili9488`:
  - `mipi-max-frequency = <10000000>` (10 MHz SPI for bring-up; was 30 MHz)
  - `reg = <0>`
  - `pixel-format = <PANEL_PIXEL_FORMAT_RGB_888>`
  - `width = <320>`, `height = <480>`, `rotation = <0>` (portrait)
  - Panel tuning registers:
    `frmctr1 = [a0 11]`, `pwctrl1 = [17 15]`, `pwctrl2 = [41]`,
    `pgamctrl = [00 03 09 08 16 0a 3f 78 4c 09 0a 08 16 1a 0f]`,
    `ngamctrl = [00 16 19 03 0f 05 32 45 46 04 0e 0d 35 37 0f]`

## 6. Application — `src/main.c`

Apache-2.0, Copyright (c) Vivek Yadav <zephyr.ninja23@gmail.com>,
~180 lines. Structure:

1. **Includes:** `stdio.h`, `string.h`, `zephyr/kernel.h`,
   `zephyr/device.h`, `zephyr/devicetree_generated.h`,
   `zephyr/sys/printk.h`, `zephyr/drivers/spi.h` (unused directly),
   `zephyr/drivers/gpio.h`, `zephyr/drivers/display.h`, and
   `"image_320x480_bgr888_from_landscape.h"`.
2. **Backlight:** `USER_NODE = DT_PATH(zephyr_user)`; if `bl-gpios`
   exists, `bl_gpio` spec is fetched at compile time. `backlight_on()`
   checks `gpio_is_ready_dt()`, configures `GPIO_OUTPUT_ACTIVE`,
   sets the pin, logs any failure code and the read-back level.
3. **`main()`:**
   - `backlight_on()` first (independent of display init).
   - `display_dev = DEVICE_DT_GET(DT_NODELABEL(ili9488))`;
     returns `-ENODEV` if `!device_is_ready()`.
   - Logs capabilities
     (`Resolution: %ux%u`, `Pixel Format: %u`) via `printk`.
   - `display_blanking_off(display_dev)`.
   - **Red test screen (3 s):** a `static uint8_t framebuf[320*20*3]`
     (19,200 bytes, in `.bss`) is filled with `0x00,0x00,0xFF` per
     pixel (BGR order = red, see colour-order note below) and written in 20-line strips:
     `display_write(dev, 0, y, &desc, framebuf)` for
     `y = 0, 20, …, 460`. This avoids a full 460,800-byte RAM
     framebuffer on the ESP32.
   - logs `Red screen displayed`, then `k_sleep(K_SECONDS(3))`
     (the `printk` runs before the sleep).
   - **Full image:** one `display_write(dev, 0, 0, &desc_image,
     image_bgr888)` with `width = IMAGE_WIDTH (320)`,
     `height = IMAGE_HEIGHT (480)`, `pitch = 320`,
     `buf_size = sizeof(image_bgr888)`.
   - `while (1) { k_sleep(K_SECONDS(1)); }` — idle forever;
     the trailing `return 0;` is unreachable.
4. `display_blanking_off`/`display_write` return codes are logged
   (`Image displayed` on success). No refresh loop, no input handling.

### Colour order (verified on hardware 2026-12-11)

Final configuration (Option B): DT sets `red-blue-swap;`, so the driver
clears the panel MADCTL BGR bit (`display_ili9xxx.c:411`) and the panel
follows the selected `PANEL_PIXEL_FORMAT_RGB_888` — whose Zephyr
documented memory layout is Byte0=B, Byte1=G, Byte2=R. Test pattern and
image headers are therefore sent/stored **BGR-ordered**, matching the
API. Bench chain: (MADCTL=BGR + BGR test) → blue; (MADCTL=BGR + RGB
data) → correct; (MADCTL=0 + RGB data) → blue again. Toggling the
MADCTL bit inverts colours, proving the hardware follows the setting
(related upstream issue zephyr#105521). See §12.

## 7. Image assets

All headers are auto-generated (`/* Auto-generated … */`,
`#pragma once`, `static const unsigned char …[]` ending in `};`).
**Warning:** the two 320×480 headers and `landscape_bgr888.h` all
define the **same symbols** (`IMAGE_WIDTH`, `IMAGE_HEIGHT`,
`IMAGE_BPP`, `image_bgr888`) — including more than one in a single
translation unit will clash. `main.c` includes only the
`_from_landscape` one.

| File | Size | Defines | Symbol | Used? | Identified by |
|---|---|---|---|---|---|
| `src/image_320x480_bgr888_from_landscape.h` | 2,956,976 B | `IMAGE_WIDTH 320`, `IMAGE_HEIGHT 480`, `IMAGE_BPP 3` | `image_bgr888[]` (460,800 B) | **Yes** — `#include`d in `main.c` | starts `0xAF, 0x5B, 0x03, …` (landscape photo colours, BGR order) |
| `src/image_320x480_bgr888.h` | 2,956,976 B | same as above | `image_bgr888[]` | No | starts `0xFE, 0xFE, …` (near-white image) |
| `src/image_100x100_bgr888.h` | 192,709 B | `IMAGE_100X100_WIDTH/HEIGHT 100`, `IMAGE_100X100_BPP 3` | `image_100x100_bgr888[]` (30,000 B) | No (early test image) | starts `0xFE, 0xFE, 0xFE, 0xFD, …` |
| `documents/landscape_bgr888.h` | 30,287,201 B | `IMAGE_WIDTH 1672`, `IMAGE_HEIGHT 941`, `IMAGE_BPP 3` | `image_bgr888[]` (4,719,576 B) | No — original asset, documents only | landscape photo at native res; the `_from_landscape` 320×480 header is presumably a resized/rotated conversion of it |
| `documents/image.png` | 3,125,839 B | — | — | No | PNG, 1024×1536 RGB (portrait; likely source of the near-white 320×480 header) |
| `documents/ili9488.jpg` | 97,409 B | — | — | No | JPEG 1404×808, photo of the display module |
| `documents/ILI9488DataSheet.pdf` | 10,826,145 B | — | — | No | ILI9488 datasheet (PDF 1.6) |

MD5 (documents copies are byte-identical duplicates of `src/`; a
temporary RGB-converted copy was created and removed during the
colour-order investigation — see §12):

```text
4798ed37ad3d7203156c0790aba47297  image_100x100_bgr888.h        (src/ == documents/, unused)
0f2fd9a64d7f2992c05e29d73ed74ffc  image_320x480_bgr888_from_landscape.h (src/ == documents/, USED)
f693b310f6c73d94758860dc69145316  image_320x480_bgr888.h        (src/ == documents/, unused)
8ae257cb92536254b32c2a3de9f14834  documents/landscape_bgr888.h  (documents only)
```

## 8. Runtime behaviour (expected)

1. Serial console prints `ILI9488 demo start`, resolution and pixel
   format from display capabilities.
2. Backlight on, display unblanked, solid **red** full screen.
3. After 3 s, full-screen bitmap (landscape-derived image) replaces it.
4. Thread sleeps in a 1 s loop forever. No further updates/input.

## 9. README

`README.md` (19 lines) contains only: venv activation, `west boards`,
the build command above, an empty step 4, and one reference link
(Arduino ILI9341 interfacing article on simple-circuit.com — note:
ILI9341, used as wiring/style reference for the 9488). Headings are
misspelled in the original ("Prerequisits", "Refrence"). No flashing,
wiring, or troubleshooting instructions.

## 10. Housekeeping / gotchas

- **`.gitignore` is ineffective for `build/`:** it contains
  `./build/` which does not match (git status shows `?? build/`).
  Fix to `build/` if cleaning up. Also missing ignores for the
  editor artifacts below.
- **Huge untracked editor artifacts in repo root:** `cscope.out`
  (~1.9 GB), `cscope.out.po` (~1.7 GB), `cscope.out.in` (~259 MB),
  `cscope.files` (~8.4 MB), plus `tags`/`ctags.files`. Do not commit;
  safe to delete/regenerate.
- `build/` is fully regenerable via the `west build -p always`
  command; do not commit it.
- Pinctrl `spim3_default` still muxes GPIO5 as SPI3 CSEL (board
  default), while the overlay's `cs-gpios` overrides chip-select to
  **GPIO15** — GPIO15 is the pin actually wired to TFT CS.
- Two same-size (2.96 MB) 320×480 headers in `src/` differ only in
  pixel data (same symbol names); swapping the displayed image = changing
  the `#include` in `main.c` (or regenerate with a conversion script —
  no conversion script exists in this repo).
- Full-screen image is sent in **one** `display_write` from flash
  `.rodata`; only the red test uses RAM strip-buffering.

## 11. Quick reference

| Topic | Value |
|---|---|
| Board | `doit_esp32_devkit_v1/esp32/procpu` |
| Display | ILI9488, 320×480 portrait, RGB888, 10 MHz SPI3, write-only |
| Pins | CS=15, RST=4, DC=2, MOSI=23, SCK=18, BL=32 |
| Entry file | `src/main.c` (`#include`s `image_320x480_bgr888_from_landscape.h`) |
| Build | `west build -b doit_esp32_devkit_v1/esp32/procpu -p always .` |
| Zephyr / SDK | 4.5.99 / zephyr-sdk-1.0.1 (see §3) |

## 12. Troubleshooting log — backlight dead (fixed 2026-12-11)

**Symptom:** serial log ran to completion (`…Red screen displayed`),
display device ready, but screen completely dark — no backlight, no colour.

**Root cause:** `app.overlay` had `bl-gpios = <&gpio0 32 …>`. On ESP32,
`gpio0` owns pads 0–31 (`ngpios=32`) and `gpio1` owns pads 32–39 exposed as
pins 0–7. `gpio_pin_configure()` rejects `pin >= GPIO_MAX_PINS_PER_PORT (32)`
with `-EINVAL`, so GPIO32 was never configured/driven. `backlight_on()`
ignored both GPIO return codes, so the failure was silent. All other pins
(CS15/DC2/RST4) are <32 on gpio0, which is why only the backlight broke.

**Fix applied:**

- `app.overlay`: `bl-gpios = <&gpio1 0 GPIO_ACTIVE_HIGH>` (GPIO32).
- `src/main.c`: `backlight_on()` now logs configure/set failures and the
  read-back level (`Backlight on (GPIO32 level=1)`); backlight is turned on
  before the display-ready check; `display_blanking_off`/`display_write`
  return codes are logged.
- `app.overlay`: SPI `mipi-max-frequency` 30 MHz → 10 MHz (bring-up over
  Dupont wires; reference Teslabs/BuyDisplay ILI9488 shield uses 25 MHz).
- ⚠️ Originally also switched the red test to BGR order (`00,00,FF`)
  assuming MADCTL BGR ⇒ BGR host stream. **Hardware disproved this**
  (see follow-up below) — reverted to RGB, and the used image header
  was converted BGR→RGB.

**Follow-up (same day, bench-verified):** backlight fix worked; screen
showed **solid blue for 3 s** (the "red" test), then the landscape image
with serial ending `Image displayed`. ⇒ Host stream byte order on this
panel is RGB (byte0→red), MADCTL bit notwithstanding. Fixed by reverting
test bytes to `FF,00,00` and converting
`src/image_320x480_bgr888_from_landscape.h` → `..._rgb888_...`
(`image_rgb888[]`, R/B swapped per pixel; BGR original kept in
`documents/`). Both unused BGR headers in `src/` were left as-is.

**Verified:** pristine `west build` succeeds; generated
`devicetree_generated.h` shows `bl_gpios` pin 0 on `gpio@3ff44800` (gpio1),
generated DTS `mipi-max-frequency = <0x989680>` (10 MHz).

**Bench result (latest build):** red test + correct photo confirmed
(Option A above works).

**MADCTL experiment (2026-12-11):** added `red-blue-swap;` only
(generated `red_blue_swap = 1`); RGB test + RGB image unchanged.
**Result: red test showed blue (colours inverted)** ⇒ MADCTL bit works
on this panel; the DT `pixel-format` selection alone never controlled
channel order (driver default BGR bit overrode it).

**Final configuration (Option B, applied same day):** keep
`red-blue-swap;`, test pattern back to BGR `00,00,FF`, original BGR
header restored in `src/` (temporary RGB-converted header removed).
Panel now follows the selected/documented `RGB_888` format. Pristine
build succeeds (`red_blue_swap = 1` verified in generated header);
**bench confirmation of this final build pending** — predicted correct
by symmetry with the two verified configurations above. Fallback if
unexpected: Option A (remove `red-blue-swap;`, RGB data) is bench-proven.

**If still dark after flashing this build:**

1. Check serial for `Backlight on (GPIO32 level=1)` — absence means the
   GPIO configure/set failed (real error now printed).
2. Measure voltage at the ESP32 D32 pin and at the module LED pin: expect
   ~3.3 V at both. D32 good but LED pin not → wire/contact/metering error.
3. Isolation test: move LED wire from D32 to the 3.3 V pin. Module manual
   (MSP3520-class, matching `documents/ili9488.jpg`): LED high = on, tie to
   3.3 V if uncontrolled. White glow ⇒ module fine, GPIO/wiring at fault.
4. If still dark with LED at 3.3 V: move module VCC from 3.3 V to the
   devkit 5 V/VBUS pin (module draws ~0.62 W; logic inputs remain 3.3 V
   ESP32 levels). LED pin itself must stay 3.3 V-level (GPIO or 3.3 V rail).
