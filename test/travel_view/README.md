# Travel view tests

- **Host policy tests**: `TravelViewTest` covers `DisplayPolicy` against the
  synthetic `bundle-v1` fixtures (text admission, omitted item kinds, static
  symbol eligibility and integer frame scale) and `SleepDisplayPolicy` (private
  foreground forces a neutral sleep frame, disables Quick Resume/transparent
  retention and denies screenshots; non-private foreground keeps stock behavior).
- **Host store tests**: `TravelStoreTest` exercises the persistent two-slot
  store on an in-memory filesystem with write/replace fault injection:
  two-slot publication and active-slot selection, streaming envelope/asset
  reads, staging import (`/travel/import/*.x4ct`) validation and cleanup,
  generation-floor rollback rejection, revocation tombstones surviving a
  higher-revision slot replay, corrupt slot/state fail-closed behavior, and
  power-loss cuts mid-asset, mid-manifest, mid-commit, and before/after state
  updates (including load-time state healing).
- **Simulator layout check**: `check_simulator_travel.py` drives the pinned
  `crosspoint-simulator` headlessly (`SDL_VIDEODRIVER=dummy`) through the Home
  `Travel` tile for each panel program:
  - existing fixture path: details text in `[SIM] SCREEN:` output, symbol
    screenshot pixel-for-pixel against the fixture's 480x800 1-bit frame,
    Back returns Home, corrupt fixture rejected;
  - store import: staged g1/g2 commit to slots `a`/`b` with floor advancing,
    staging cleaned, symbol pixels match; corrupt and stale staged files are
    skipped without displacing the active slot; corrupt active slot fails
    closed with no fallback;
  - privacy: sleep from Travel in Quick Resume, transparent and
    cover-transparent modes renders a neutral screen (no Travel text in the
    sleep screen tail), removes `/.crosspoint/sleep_frame.bin`, and never
    saves a private frame; simulated physical screenshot chord is denied with
    no screenshot file written;
  - reader restore: a `.txt` book is opened, a 650 ms Confirm hold pushes
    Travel over the live reader, and Back restores the same `EpubReader`
    activity (not re-entered) with the previous page screenshot unchanged.
  With `--cover-grid-program` it also checks a PSRAM cover-grid build does not
  expose a phantom Travel item.

The feature defaults to off in `src/FeatureFlags.h` (`CROSSPOINT_TRAVEL_VIEW=0`),
which `gen_i18n.py` reads so stock builds do not carry the Travel strings;
builds enable it with `-DCROSSPOINT_TRAVEL_VIEW=1`. Stock Home menus and
binaries then link no `TravelCore` symbols.

## Store and privacy details

`TravelStore` keeps the two-slot files under `/travel-data/{a,b}/` and the
generation floor/tombstone state separately under `/state/floor` and
`/state/revoked`. A commit writes assets and manifest first, reads them back
and verifies hashes/HMAC, then writes `commit.cbor` and finally advances the
floor/tombstones. Corrupt or missing protected state fails closed; a safe
crash point leaves the previous slot intact, while a crash after commit heals
state on the next load. The store path streams the envelope in chunks (manifest
<=16 KiB; 1 KiB asset chunks) and only loads the selected details/symbol asset
for rendering. The standalone `travelcore::parseBundle` host API still expects
a contiguous envelope (up to 4 MiB); the firmware view uses the streaming
store/envelope readers instead. Protected state here is a separate path on the
same SD card, not NVS/secure-element custody; production key custody and
authenticated transport remain out of scope for this slice.

On Back, Travel pops to the live reader activity rather than reloading the
book, preserving its page/chapter/font/rotation state; the 650 ms Confirm hold
is enabled only in Travel builds when the reader's Confirm long-press action is
disabled. Travel forces a neutral sleep frame and blocks the serial and
firmware screenshot paths while a private view is foreground.

## Reproduce host and simulator checks

The simulator project is the pinned `crosspoint-simulator` checkout (0.1.0 /
`841f1db`) as a sibling of this repository; `freeink-sdk` stays at the
CrossPoint submodule pin (`564922d`). Copy the example local PlatformIO file
and build the stock and Travel-enabled simulator profiles:

```sh
cp test/travel_view/platformio.simulator.ini.example platformio.local.ini
pio run -e simulator_x4_classic -e simulator_x4_classic_travel \
  -e simulator_x4_classic_uc8179_travel -e simulator_x4_classic_uc8279_travel \
  -e simulator_x4_pro_travel
python3 test/travel_view/check_simulator_travel.py \
  --program .pio/build/simulator_x4_classic_travel/program \
  --program .pio/build/simulator_x4_classic_uc8179_travel/program \
  --program .pio/build/simulator_x4_classic_uc8279_travel/program \
  --cover-grid-program .pio/build/simulator_x4_pro_travel/program \
  --stock-program .pio/build/simulator_x4_classic/program \
  --artifacts .artifacts/travel-store-privacy
```

Host checks are built in `.artifacts/host-build` with CMake (`-S test -B
.artifacts/host-build`) and run with `ctest --test-dir .artifacts/host-build
--output-on-failure`. The feature defaults to off; only the Travel profiles
add `-DCROSSPOINT_TRAVEL_VIEW=1`.

Simulator screenshots and run logs are **layout/simulator evidence only** — not
optical, panel, timing, power, battery, radio/BLE or hardware evidence.
