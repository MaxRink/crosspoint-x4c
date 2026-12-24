# Local X4C fork checkpoint

This is a local, fork-ready checkout of
`crosspoint-reader/crosspoint-reader` at
`ba853763a557c9a7ab407ca3f4d18a3a00c47804`.

It exists so the X4C travel work has a clean baseline, a recorded FreeInk
submodule and a place to add feature-off overlays without touching the
upstream repository. It is **not** published, and no source change has been
committed.

Branches:

- `baseline/pinned` — the reviewed upstream commit plus the untracked
  `docs/x4c/` notes in this working tree.
- `x4c/travel-camera` — reserved for the first feature branch; not created yet.

Before any implementation:

1. Repair or install a working PlatformIO environment.
2. Record `git submodule status` and resolve the FreeInk pin discrepancy in
   `docs/x4c/BASELINE.md`.
3. Build the unchanged `x4c` environment and save the map, size and resolved
   SDK commit.
4. Decide whether this repository will be a private personal fork or receive
   upstreamable changes. Do not push without an explicit decision.

The upstream `AGENTS.md` applies. In particular, hardware testing is the
human's responsibility, and local commits require explicit approval.
