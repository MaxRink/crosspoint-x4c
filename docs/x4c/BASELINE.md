# X4C travel baseline — pinned facts

Status: **local preparation only**. No firmware was flashed, no hardware was
tested, and this branch has not been committed or pushed.

## Repository state

| Item | Value |
| --- | --- |
| CrossPoint commit | `ba853763a557c9a7ab407ca3f4d18a3a00c47804` |
| CrossPoint branch | `baseline/pinned` (local; `x4c/travel-camera` reserved) |
| FreeInk submodule | `564922d1cf4d66f6df3829c3ffb94c171f7d143e` |
| FreeInk doc inspected | `freeink-sdk/docs/xteink-x4c-support.md` |
| Build target | `pio run -e x4c` (default), feature overlay not yet added |
| Pinned plan reference | FreeInk `dae6a49a...` for prose sources |

The plan's H1 source URL pins FreeInk `dae6a49`, but CrossPoint `ba853763`
records submodule `564922d`. `dae6a49` is a later FreeInk merge (20 Dec 2026)
than the submodule (17 Dec 2026). Do not claim the plan's H1 link is the
firmware's effective SDK revision. Build against the submodule recorded by the
CrossPoint commit, then decide whether to bump it explicitly in a separate
change. This is a W01 source-lock finding.

## X4C facts from the checked-out submodule

- ESP32-S3, 16 MB flash, 8 MB PSRAM; 800×480 monochrome panel; no touch, no
  frontlight. Panel controller is probed at boot among SSD1677 / UC8179 /
  UC8279. A panel/controller-specific full refresh is required for optical
  test fixtures.
- Buttons: side Left GPIO0 (previous), side Right GPIO7 (next), Power GPIO3,
  bottom Left GPIO5, Right GPIO2, Confirm GPIO8, Back GPIO9. GPIO4 is unused.
  That is seven usable buttons, not eight; the SDK document's phrase "eight
  discrete buttons" includes the unused GPIO4 input. The plan's "seven usable
  keys" is consistent; "eight buttons" is not.
- I²C: SDA 39 / SCL 38 at 400 kHz; BM8563 RTC 0x51, CW2017 gauge 0x63,
  QMI8658 IMU 0x6B. No IMU interrupt line is documented.
- SD: 1-bit SDMMC CLK 41, CMD 42, DAT0 40; GPIO6 active-low card power.
- USB OTG D− 19 / D+ 20; native USB-MSC.
- No documented imager, GNSS, NFC payment interface, secure element or haptic.
- Stock partition layout in the SDK: `app1 @ 0x7F0000`, `spiffs @ 0xFD0000`,
  `coredump @ 0xFE4000`. CrossPoint's own `partitions.csv` differs:
  `app0/app1 @ 0x10000/0x650000` (0x640000 each), `spiffs @ 0xC90000`.
  Do not mix stock and CrossPoint offsets in recovery instructions.

## CrossPoint code facts relevant to the plan

- `platformio.ini` has an `x4c` environment at the pinned commit, with
  `FREEINK_DEVICE_X4CLASSIC=1`, `FREEINK_CAP_USB_MSC=1`, PSRAM and native
  SDMMC. The plan's build environment claim is correct.
- The BLE page-turner section enables `CONFIG_BT_NIMBLE_ROLE_PERIPHERAL=n` and
  `ROLE_BROADCASTER=n`, with one connection and preferred MTU 23. The plan's
  "reviewed build disables peripheral and broadcaster roles" is correct for
  this pinned commit.
- `partitions.csv` is the CrossPoint layout in the plan (0x10000 / 0x650000 /
  0xC90000). The stock FreeInk layout is different; use the correct table per
  stage.
- `src/main.cpp` already saves `/.crosspoint/sleep_frame.bin` for Quick
  Resume and restores it only on a verified splashless wake. A travel display
  must not let a private ticket frame enter that path. Transparent/cover sleep
  modes also retain the framebuffer without Quick Resume; the guard is not just
  two predicates.
- The native SD firmware updater is a real no-USB recovery path:
  `SdFirmwareUpdateActivity` + `FirmwareFlasher::flashFromSdPath` validates the
  image, writes the inactive slot and rewrites `otadata` via
  `ota_boot::switchTo()`. It requires CrossPoint to already be in one slot and
  accepts untagged images, so it is a recovery route, not an integrity control.
- `CMD:SCREENSHOT` is **not** behind `CROSSPOINT_SERIAL_TEST_HOOKS` in the
  pinned tree; it can dump the raw framebuffer over serial in release builds.
  A private view must block or compile it out.
- `x4c` is a debug-tier environment: 250 ms serial wait, test hooks,
  `LOG_LEVEL=2`, and no `custom_sdkconfig`. Measure latency on
  `x4c-gh_release`; inspect its generated `sdkconfig.h` for the effective
  NimBLE roles/MTU. A travel overlay must extend the release flag set, not the
  debug one.
- The X4C has **no USB-C port**. It has one 4-pin magnetic pogo connector with
  a USB-C adapter. Test data across both magnet orientations, not "two ports".
- The official install path for the Chinese X4C is unproven: the web installer
  device list omits X4 Classic on the pin and on `develop`, and the unlocker
  has open CN failures. Treat flashing as blocked until a dated, unit-specific
  unlock/recovery check passes. The only unlock route is a one-way provisioning
  step that conflicts with a blanket "never write fuses" rule.
- The panel mount is unmeasured (`NO_FLIP`, bezel insets pending). 480×800
  portrait is an assumption; use runtime insets/orientation, not a hardcoded
  448 px width.
- OPDS and KOSync currently call `setInsecure()`; the linked TLS stack is
  wolfSSL 5.7.2, not Mbed TLS. No plan claim about verified certificates is
  true until a separate trust configuration is implemented and tested.
- Sleep-entry Wi-Fi exists for Sync On Sleep/plugins, and the S3 page-turner
  radio may start at Home. "Both radios off" and "zero unsolicited Wi-Fi" are
  conditional on settings and need explicit guards/tests.
- Sleep currently can join saved Wi-Fi for plugin delivery or book sync, with
  a 10-second join deadline per network and a low-battery skip. A phone-free
  ticket path must not rely on "CrossPoint never starts Wi-Fi at sleep"; the
  plan's proposed explicit no-network policy needs a code-level guard.
- `partitions.csv`/README lock warning: third-party units may be USB-locked;
  the official unlocker supports only CrossPoint/CrossInk. The plan's warning
  and "no blind recovery" rule are consistent with the pinned README.

## Environment observations

- PlatformIO installed at `~/.local/bin/pio` currently has a broken interpreter
  (`~/.local/pipx/venvs/platformio/bin/python` missing). It was not repaired in
  this prep. A build must use a working PlatformIO environment before claiming
  a compile gate.
- Local toolchain: Apple clang 21, CMake 4.5.1, Python 3.15.2; the project may
  pin different versions in `platformio.local.ini`/CI.

## Not done

- No `pio run -e x4c` build was attempted.
- No simulator build or panel screenshot.
- No recovery route was tested on a physical unit.
- No eFuse/secure-boot/flash-encryption state was inspected.
- No BM8563 alarm/wake probe was run.
