# Travel view tests

- **Host policy tests**: `TravelViewTest` covers `DisplayPolicy` against the
  synthetic `bundle-v1` fixtures (text admission, omitted item kinds, static
  symbol eligibility, integer frame scale, and the fail-closed time/freshness
  policy: validity-sensitive items and symbols are hidden when trusted time is
  unknown, before `start`, after `end`, or past `refreshBy`; the public
  synthetic fixture is explicitly exempt) and `SleepDisplayPolicy` (private
  foreground forces a neutral sleep frame, disables Quick Resume/transparent
  retention and denies screenshots; non-private foreground keeps stock behavior).
- **Host store tests**: `TravelStoreTest` exercises the persistent two-slot
  store on an in-memory filesystem with write/replace fault injection and a
  freeze-after-fault abrupt-crash mode: two-slot publication and active-slot
  selection, streaming envelope/asset reads, staging import
  (`/travel/import/*.x4ct`) validation and cleanup, generation-floor rollback
  rejection, revocation tombstones surviving a higher-revision slot replay and
  a crash after a revoking commit before state update (merged from both valid
  slots before publish), authentication-before-manifest-parse ordering,
  missing `/state/revoked` or `/state/floor` fail-closed behavior, fresh-store
  initialization and power-loss recovery mid-asset and after commit, duplicate
  commit/asset corruption, and state healing on load.
- **Simulator layout check**: `check_simulator_travel.py` drives the pinned
  `crosspoint-simulator` headlessly (`SDL_VIDEODRIVER=dummy`) through the Home
  `Travel` tile for each panel program:
  - existing fixture path: details text in `[SIM] SCREEN:` output, symbol
    screenshot pixel-for-pixel against the fixture's 480x800 1-bit frame,
    Back returns Home, corrupt fixture rejected;
  - store import: staged g1/g2 commit to slots `a`/`b` with floor advancing,
    a staging directory whose name ends in `.x4ct` is skipped (not treated as
    a fatal I/O error), staging cleaned, symbol pixels match; corrupt and stale
    staged files are skipped without displacing the active slot; corrupt active
    slot fails closed with no fallback;
  - privacy: sleep from Travel in the three retention modes exercised here
    (Quick Resume, transparent, cover-transparent) renders a neutral screen
    (no Travel text in the sleep screen tail), removes
    `/.crosspoint/sleep_frame.bin`, and never saves a private frame; simulated
    physical screenshot chord is denied with no screenshot file written;
  - reader restore: a `.txt` book is opened, a 650 ms Confirm hold pushes
    Travel over the live reader, and Back restores the same `EpubReader`
    activity (not re-entered) with the previous page screenshot unchanged;
    a short Confirm press opens the stock reader menu instead of Travel;
  - reader gating: with `longPressMenuFunction` enabled, the Confirm hold does
    not open Travel; a minimal one-page `.xtc` checks the same short-press /
    hold-to-Travel / Back-restore behavior for `XtcReader`;
  - wake routing: sleeping from Travel while a reader is on the stack wakes to
    Home (not the reader behind the private view) and leaves no private frame.
  With `--cover-grid-program` it also checks a PSRAM cover-grid build does not
  expose a phantom Travel item. With `--overlay-program` (the touch/X4 Pro
  build) it checks a Frontlight overlay stacked over Travel still denies
  screenshots, and sleeping from that overlay renders the neutral private sleep
  screen without saving a frame; it also checks the Confirm hold stays
  disabled on touch boards.

The feature defaults to off in `src/FeatureFlags.h` (`CROSSPOINT_TRAVEL_VIEW=0`),
which `gen_i18n.py` reads so stock builds do not carry the Travel strings;
builds enable it with `-DCROSSPOINT_TRAVEL_VIEW=1`. Stock Home menus and
binaries then link no `TravelCore` symbols.

## Store and privacy details

`TravelStore` keeps the two-slot files under `/travel-data/{a,b}/` and the
generation floor/tombstone state separately under `/state/floor` and
`/state/revoked`. A commit writes assets and manifest first, reads them back
and verifies hashes/HMAC, then writes `commit.cbor` and finally advances the
floor/tombstones. Both state temp files are synced before replacing the live
pair; a fresh store initializes an empty valid state before touching any slot,
so a power loss mid-first-import recovers to NoActive/retry instead of
stranding StateInvalid. A floor without its tombstone file is corrupt and fails
closed; deleting `/state/revoked` hides protected content. Publish and load
merge revocations from stored state plus every valid slot manifest before
deciding what may be published or displayed, so a crash after a revoking
commit but before state update cannot resurrect an item. The store verifies
the envelope HMAC before parsing the manifest (bounded to 16 KiB; assets are
validated in a second streaming pass), then loads only the selected
details/symbol asset for rendering. The standalone `travelcore::parseBundle`
host API still expects a contiguous envelope (up to 4 MiB); the firmware view
uses the streaming store/envelope readers instead. Protected state here is a
separate path on the same SD card, not NVS/secure-element custody; production
key custody and authenticated transport remain out of scope for this slice.

`SYNTHETIC_TEST_KEY`, the `/travel/synthetic-g1.x4ct` fixture fallback and the
staging/file reader path are compiled only for `SIMULATOR` builds. A device
build with `CROSSPOINT_TRAVEL_VIEW=1` has no provisioned trust anchor and
refuses to load bundles until key custody exists; it never falls back to the
public test key. Staging import skips directory entries that merely end in
`.x4ct`.

On Back, Travel pops to the live reader activity rather than reloading the
book, preserving its page/chapter/font/rotation state. The 650 ms Confirm hold
is enabled only in Travel builds, on non-touch boards, when the reader's
Confirm long-press action is disabled (`LP_MENU_DISABLED`) — the same helper
gates both `EpubReaderActivity` and `XtcReaderActivity`; touch boards keep
stock reader input. Travel clears and wipes its transient buffer and the shared
framebuffer on exit/sleep preparation. Privacy decisions cover the current
activity, any private activity on the stack (so a partial Frontlight overlay
cannot expose Travel), and the last painted private frame until a non-private
frame is actually painted (covering Back/pop races). Travel forces a neutral
sleep frame, removes `sleep_frame.bin`, and blocks the firmware and serial
screenshot paths while private; the serial guard remains source-audited rather
than simulator-injected. Sleeping from Travel over a reader persists
`lastSleepFromReader = false` (foreground reader only), so wake does not route
into the book behind the private view. Loading is synchronous on the UI task
and has only simulator/host memory coverage; watchdog/loading UX and real
panel/optical/power behavior remain hardware-blocked.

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
  --overlay-program .pio/build/simulator_x4_pro_travel/program \
  --stock-program .pio/build/simulator_x4_classic/program \
  --artifacts .artifacts/travel-store-privacy
```

Host checks are configured and built in `.artifacts/host-build` with CMake and
run with ctest:

```sh
cmake -S test -B .artifacts/host-build
cmake --build .artifacts/host-build --parallel 4
ctest --test-dir .artifacts/host-build --output-on-failure
```

The feature defaults to off; only the Travel profiles add
`-DCROSSPOINT_TRAVEL_VIEW=1`.

## Firmware build

The device environments are built with PlatformIO from this checkout:

```sh
pio run -e x4c-gh_release -e x4c-travel
```

`x4c-travel` extends the release environment with the same feature switch and
does not change the default board, partition offsets or flag-free release
behavior. The stock `x4c-gh_release` ELF must contain no `TravelCore` or
`TravelActivity` symbols; the Travel ELF contains them. The Travel device build
fails closed when no provisioned trust anchor exists and never falls back to
the public simulator test key. `HalTravelStoreFs` uses `HalFile::sync()` for
the durable flush required by `TravelStore`; the firmware HAL exposes that
method (the simulator HAL already had it).

Firmware binaries are build artifacts under `.pio/build/` and are not committed.
Do not flash either image on a unit without a verified recovery route and a
full-flash backup; the simulator and host results are not hardware evidence.

Simulator screenshots and run logs are **layout/simulator evidence only** — not
optical, panel, timing, power, battery, radio/BLE or hardware evidence.
