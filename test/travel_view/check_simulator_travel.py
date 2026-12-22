#!/usr/bin/env python3
"""Headless CrossPoint simulator check for the feature-gated Travel view.

This is layout/simulator evidence only: it proves the synthetic bundle is
decoded, policy-checked and painted into the host framebuffer. It says nothing
about e-ink optical contrast, panel timing, power or hardware behavior.

Usage:
  python3 test/travel_view/check_simulator_travel.py \\
    --program .pio/build/simulator_x4_classic_travel/program \\
    --program .pio/build/simulator_x4_classic_uc8179_travel/program \\
    --program .pio/build/simulator_x4_classic_uc8279_travel/program \\
    --artifacts .artifacts/travel-sim
"""

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
FIXTURE_DIR = REPO_ROOT / "test" / "bundle_v1" / "data"
FIXTURES = ("synthetic-g1.x4ct", "synthetic-g2.x4ct")
FRAME_BYTES = 480 * 800 // 8
EXPECTED_TEXT = (
    "SYNTHETIC test card",
    "SYNTHETIC TEST ITEM",
    "NOT A TICKET",
    "Nothing here is valid for travel",
)
SCREEN_SIZE = (480, 800)


def read_bmp(path: Path):
    data = path.read_bytes()
    if data[:2] != b"BM":
        raise AssertionError(f"{path}: not a BMP")
    offset = struct.unpack_from("<I", data, 10)[0]
    width, signed_height = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 32:
        raise AssertionError(f"{path}: expected 32-bit BMP, got {bpp}")
    height = abs(signed_height)
    stride = ((width * bpp + 31) // 32) * 4
    return data, offset, width, height, signed_height, stride


def assert_frame_matches_bmp(bmp_path: Path, bundle_path: Path):
    bundle = bundle_path.read_bytes()
    if len(bundle) < FRAME_BYTES + 32 + 9:
        raise AssertionError(f"{bundle_path}: too short")
    frame = bundle[-32 - FRAME_BYTES : -32]
    bmp, offset, width, height, signed_height, stride = read_bmp(bmp_path)
    if (width, height) != SCREEN_SIZE:
        raise AssertionError(f"{bmp_path}: unexpected screenshot size {width}x{height}")
    mismatches = 0
    for y in range(height):
        row_y = y if signed_height < 0 else height - 1 - y
        row = bmp[offset + row_y * stride : offset + row_y * stride + stride]
        for x in range(width):
            pixel = row[x * 4 : x * 4 + 3]
            is_black = pixel[0] < 128 and pixel[1] < 128 and pixel[2] < 128
            bit = (frame[y * (width // 8) + x // 8] >> (7 - (x % 8))) & 1
            if is_black != bool(bit):
                mismatches += 1
    if mismatches:
        raise AssertionError(f"{bmp_path}: {mismatches} frame pixels differ from {bundle_path.name}")


def run_one(program: Path, fixture: Path, artifacts_dir: Path, label: str):
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(fixture, travel_dir / fixture.name)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])

    details_bmp = run_dir / "travel-details.bmp"
    symbol_bmp = run_dir / "travel-symbol.bmp"
    home_bmp = run_dir / "home-back.bmp"
    log_path = run_dir / "run.log"
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:DOWN;500:DOWN;700:DOWN;900:DOWN;1400:ENTER;"
        "1500:WAIT:Entering activity: Travel;"
        f"250:SHOT:{details_bmp};"
        "600:ENTER;"
        f"1000:SHOT:{symbol_bmp};"
        "1300:BACK;"
        "1800:WAIT:Entering activity: Home;"
        f"400:SHOT:{home_bmp};"
        "700:QUIT"
    )
    env = os.environ.copy()
    env.update(
        {
            "SDL_VIDEODRIVER": "dummy",
            "CROSSPOINT_SIM_SD": str(sd_dir),
            "CROSSPOINT_SIM_SCREEN_TEXT": "1",
            "CROSSPOINT_SIM_INPUT_SCRIPT": script,
            "CROSSPOINT_SIM_WAIT_TIMEOUT_MS": "15000",
        }
    )
    if fixture.name != FIXTURES[0]:
        env["CROSSPOINT_SIM_TRAVEL_BUNDLE"] = f"/travel/{fixture.name}"

    result = subprocess.run(
        [str(program)],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=60,
    )
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode != 0:
        raise AssertionError(f"{label}: simulator exited {result.returncode}; see {log_path}")

    screen_lines = [line for line in result.stdout.splitlines() if line.startswith("[SIM] SCREEN:")]
    if not screen_lines:
        raise AssertionError(f"{label}: no screen text captured")
    details_screen = next((line for line in screen_lines if EXPECTED_TEXT[0] in line), None)
    if details_screen is None:
        raise AssertionError(f"{label}: details text missing from screen output")
    for expected in EXPECTED_TEXT:
        if expected not in details_screen:
            raise AssertionError(f"{label}: missing {expected!r} in {details_screen!r}")
    if not details_bmp.exists() or not symbol_bmp.exists() or not home_bmp.exists():
        raise AssertionError(f"{label}: missing screenshots in {run_dir}")
    _, _, details_w, details_h, _, _ = read_bmp(details_bmp)
    if (details_w, details_h) != SCREEN_SIZE:
        raise AssertionError(f"{details_bmp}: unexpected screenshot size {details_w}x{details_h}")
    assert_frame_matches_bmp(symbol_bmp, fixture)
    if result.stdout.count("Entering activity: Home") < 2 or "| Travel |" not in result.stdout:
        raise AssertionError(f"{label}: Back did not return to Home; see {log_path}")
    print(f"PASS {label} ({details_screen})")


def run_corrupt(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-corrupt"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    bundle = bytearray((FIXTURE_DIR / FIXTURES[0]).read_bytes())
    bundle[-1] ^= 0xFF
    (travel_dir / "corrupt.x4ct").write_bytes(bundle)
    log_path = run_dir / "run.log"
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:DOWN;500:DOWN;700:DOWN;900:DOWN;1400:ENTER;"
        "1500:WAIT:Entering activity: Travel;"
        "250:WAIT:No readable travel card;"
        "250:QUIT"
    )
    env = os.environ.copy()
    env.update(
        {
            "SDL_VIDEODRIVER": "dummy",
            "CROSSPOINT_SIM_SD": str(sd_dir),
            "CROSSPOINT_SIM_SCREEN_TEXT": "1",
            "CROSSPOINT_SIM_INPUT_SCRIPT": script,
            "CROSSPOINT_SIM_WAIT_TIMEOUT_MS": "15000",
            "CROSSPOINT_SIM_TRAVEL_BUNDLE": "/travel/corrupt.x4ct",
        }
    )
    result = subprocess.run(
        [str(program)],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=60,
    )
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode != 0:
        raise AssertionError(f"{label}: simulator exited {result.returncode}; see {log_path}")
    if "bundle rejected: authentication-failed" not in result.stdout:
        raise AssertionError(f"{label}: corrupt bundle was not rejected; see {log_path}")
    if "No readable travel card" not in result.stdout or "SYNTHETIC test card" in result.stdout:
        raise AssertionError(f"{label}: corrupt bundle rendered content; see {log_path}")
    print(f"PASS {label}")


def run_cover_grid(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-cover-grid"
    run_dir = artifacts_dir / label
    cache_dir = run_dir / "sd" / ".crosspoint"
    cache_dir.mkdir(parents=True, exist_ok=True)
    (cache_dir / "settings.json").write_text(json.dumps({"uiTheme": 4, "orientation": 0}), encoding="utf-8")
    (cache_dir / "state.json").write_text(
        json.dumps({"openEpubPath": "", "showBootScreen": False}), encoding="utf-8"
    )
    log_path = run_dir / "run.log"
    script = (
        "0:WAIT:Entering activity: Home;"
        "400:RIGHT;600:RIGHT;800:RIGHT;1000:RIGHT;"
        "1400:ENTER;"
        "1800:WAIT:Entering activity:;"
        "300:QUIT"
    )
    env = os.environ.copy()
    env.update(
        {
            "SDL_VIDEODRIVER": "dummy",
            "CROSSPOINT_SIM_SD": str(run_dir / "sd"),
            "CROSSPOINT_SIM_SCREEN_TEXT": "1",
            "CROSSPOINT_SIM_INPUT_SCRIPT": script,
            "CROSSPOINT_SIM_WAIT_TIMEOUT_MS": "15000",
        }
    )
    result = subprocess.run(
        [str(program)],
        cwd=str(REPO_ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=60,
    )
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode != 0:
        raise AssertionError(f"{label}: simulator exited {result.returncode}; see {log_path}")
    if "Entering activity: FileBrowser" not in result.stdout or "Entering activity: Travel" in result.stdout:
        raise AssertionError(f"{label}: phantom cover-grid Travel item; see {log_path}")
    print(f"PASS {label}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--program", action="append", required=True, type=Path)
    parser.add_argument("--cover-grid-program", action="append", type=Path, default=[])
    parser.add_argument("--fixture", action="append", choices=FIXTURES)
    parser.add_argument("--artifacts", type=Path, default=None)
    args = parser.parse_args()

    fixtures = [FIXTURE_DIR / name for name in (args.fixture or FIXTURES)]
    programs = [program.resolve() for program in args.program]
    cover_grid_programs = [program.resolve() for program in args.cover_grid_program]
    temp_dir = None
    if args.artifacts is None:
        temp_dir = tempfile.TemporaryDirectory(prefix="crosspoint-travel-sim-")
        artifacts_dir = Path(temp_dir.name).resolve()
    else:
        artifacts_dir = args.artifacts.resolve()
        artifacts_dir.mkdir(parents=True, exist_ok=True)

    failures = 0
    for program in programs:
        if not program.is_file():
            print(f"FAIL missing program {program}", file=sys.stderr)
            failures += 1
            continue
        try:
            run_corrupt(program, artifacts_dir)
        except AssertionError as error:
            print(f"FAIL {error}", file=sys.stderr)
            failures += 1
        for fixture in fixtures:
            label = f"{program.parent.name}-{fixture.stem}"
            try:
                run_one(program, fixture, artifacts_dir, label)
            except AssertionError as error:
                print(f"FAIL {error}", file=sys.stderr)
                failures += 1
    for program in cover_grid_programs:
        if not program.is_file():
            print(f"FAIL missing cover-grid program {program}", file=sys.stderr)
            failures += 1
            continue
        try:
            run_cover_grid(program, artifacts_dir)
        except AssertionError as error:
            print(f"FAIL {error}", file=sys.stderr)
            failures += 1
    if temp_dir is not None:
        temp_dir.cleanup()
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
