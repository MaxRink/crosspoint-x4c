# Travel view tests

- **Host policy tests**: `TravelViewTest` covers `DisplayPolicy` against the
  synthetic `bundle-v1` fixtures (text admission, omitted item kinds, static
  symbol eligibility and integer frame scale).
- **Simulator layout check**: `check_simulator_travel.py` drives the pinned
  `crosspoint-simulator` headlessly (`SDL_VIDEODRIVER=dummy`) through the Home
  `Travel` tile, verifies the details text in `[SIM] SCREEN:` output, checks
  the symbol screenshot pixel-for-pixel against the fixture's 480x800 1-bit
  frame, verifies Back returns to Home, and checks corrupt bundles are rejected.
  With `--cover-grid-program` it also checks a PSRAM cover-grid build does not
  expose a phantom Travel item.

The feature defaults to off in `src/FeatureFlags.h` (`CROSSPOINT_TRAVEL_VIEW=0`),
which `gen_i18n.py` reads so stock builds do not carry the Travel strings;
builds enable it with `-DCROSSPOINT_TRAVEL_VIEW=1`. Stock Home menus and
binaries then link no `TravelCore` symbols. `lib/TravelCore/BundleV1` still
requires a contiguous envelope body, so this view is a simulator/host slice
until a streaming reader and protected key custody exist.

Cover-grid Home has no Travel tab; the tile is omitted from the cover-grid menu
and cycling so it cannot become an invisible selection. Simulator screenshots
and run logs are **layout/simulator evidence only** — not optical, panel,
timing, power or hardware evidence.
