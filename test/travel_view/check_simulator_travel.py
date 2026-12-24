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


def write_minimal_xtc(path: Path):
    """Write a tiny valid one-page 480x800 1-bit XTC book (synthetic)."""
    page_width, page_height = 480, 800
    data_size = page_width * page_height // 8
    header = struct.pack(
        "<IBBHBBBB I Q Q Q Q I I",
        0x00435458,  # XTC\0
        1,
        0,
        1,  # one page
        0,
        0,
        0,
        0,  # no metadata/thumbnails/chapters
        0,
        0,
        56,  # page table offset
        72,  # data offset (56 + 16)
        0,
        0,
        0,  # padding
    )
    assert len(header) == 56
    entry = struct.pack("<QIHH", 72, 22 + data_size, page_width, page_height)
    page_header = struct.pack("<IHHBBIQ", 0x00475458, page_width, page_height, 0, 0, data_size, 0)
    assert len(page_header) == 22
    path.write_bytes(header + entry + page_header + b"\xff" * data_size)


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



HOME_TO_TRAVEL = (
    "0:WAIT:Entering activity: Home;"
    "300:DOWN;500:DOWN;700:DOWN;900:DOWN;1400:ENTER;"
    "1500:WAIT:Entering activity: Travel;"
    "250:WAIT:SYNTHETIC test card;"
)


def run_simulator(program: Path, sd_dir: Path, script: str, log_path: Path, extra_env=None, timeout=90):
    env = os.environ.copy()
    env.update(
        {
            "SDL_VIDEODRIVER": "dummy",
            "CROSSPOINT_SIM_SD": str(sd_dir),
            "CROSSPOINT_SIM_SCREEN_TEXT": "1",
            "CROSSPOINT_SIM_INPUT_SCRIPT": script,
            "CROSSPOINT_SIM_WAIT_TIMEOUT_MS": "20000",
        }
    )
    if extra_env:
        env.update(extra_env)
    try:
        result = subprocess.run(
            [str(program)],
            cwd=str(REPO_ROOT),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as error:
        partial = error.stdout or ""
        if isinstance(partial, bytes):
            partial = partial.decode("utf-8", errors="replace")
        log_path.write_text(partial, encoding="utf-8")
        raise AssertionError(f"{log_path.parent.name}: simulator timed out after {timeout}s; see {log_path}") from error
    log_path.write_text(result.stdout, encoding="utf-8")
    if result.returncode != 0:
        raise AssertionError(f"{log_path.parent.name}: simulator exited {result.returncode}; see {log_path}")
    return result.stdout


def write_settings(sd_dir: Path, values: dict):
    cache = sd_dir / ".crosspoint"
    cache.mkdir(parents=True, exist_ok=True)
    (cache / "settings.json").write_text(json.dumps(values), encoding="utf-8")
    (cache / "state.json").write_text(
        json.dumps({"openEpubPath": "", "showBootScreen": False}), encoding="utf-8"
    )
    return cache


def write_transparent_overlay(path: Path, width=480, height=800):
    row_bytes = width * 4
    pixel_bytes = row_bytes * height
    header = b"BM" + struct.pack("<IHHI", 54 + pixel_bytes, 0, 0, 54)
    header += struct.pack("<IiiHHIIiiII", 40, width, height, 1, 32, 0, pixel_bytes, 2835, 2835, 0, 0)
    # All-zero BGRA with alpha 0: a transparent overlay that would otherwise
    # leave the pre-sleep framebuffer visible.
    path.write_bytes(header + b"\x00" * pixel_bytes)


def run_store_import(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-store-import"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    staging = sd_dir / "travel" / "import"
    staging.mkdir(parents=True, exist_ok=True)
    # A directory whose name looks like a bundle must be skipped, not treated
    # as an I/O error that aborts the whole staging import.
    (staging / "000-dir.x4ct").mkdir()
    g1 = FIXTURE_DIR / FIXTURES[0]
    g2 = FIXTURE_DIR / FIXTURES[1]

    shutil.copy2(g1, staging / "card.x4ct")
    details_bmp = run_dir / "g1-details.bmp"
    symbol_bmp = run_dir / "g1-symbol.bmp"
    script = HOME_TO_TRAVEL + f"150:SHOT:{details_bmp};600:ENTER;1000:SHOT:{symbol_bmp};1300:QUIT"
    log = run_simulator(program, sd_dir, script, run_dir / "import-g1.log")
    if "Imported 1 staged bundle" not in log or "Using active slot a generation 1" not in log:
        raise AssertionError(f"{label}: import did not commit generation 1; see {run_dir / 'import-g1.log'}")
    if (staging / "card.x4ct").exists():
        raise AssertionError(f"{label}: staged g1 was not removed")
    if not (staging / "000-dir.x4ct").is_dir():
        raise AssertionError(f"{label}: staging directory entry was not left intact")
    if not (sd_dir / "travel-data" / "a" / "manifest.cbor").is_file() or not (
        sd_dir / "travel-data" / "a" / "commit.cbor"
    ).is_file():
        raise AssertionError(f"{label}: slot a files missing")
    if struct.unpack(">Q", (sd_dir / "state" / "floor").read_bytes())[0] != 1:
        raise AssertionError(f"{label}: floor did not advance to 1")
    if "SYNTHETIC test card" not in log:
        raise AssertionError(f"{label}: imported card not rendered")
    assert_frame_matches_bmp(symbol_bmp, g1)

    shutil.copy2(g2, staging / "card.x4ct")
    symbol_bmp2 = run_dir / "g2-symbol.bmp"
    script = HOME_TO_TRAVEL + f"600:ENTER;1000:SHOT:{symbol_bmp2};1300:QUIT"
    log = run_simulator(program, sd_dir, script, run_dir / "import-g2.log")
    if "Using active slot b generation 2" not in log:
        raise AssertionError(f"{label}: generation 2 did not switch to slot b; see {run_dir / 'import-g2.log'}")
    if (staging / "card.x4ct").exists():
        raise AssertionError(f"{label}: staged g2 was not removed")
    if struct.unpack(">Q", (sd_dir / "state" / "floor").read_bytes())[0] != 2:
        raise AssertionError(f"{label}: floor did not advance to 2")
    assert_frame_matches_bmp(symbol_bmp2, g2)

    corrupt = bytearray(g1.read_bytes())
    corrupt[-1] ^= 0xFF
    (staging / "bad.x4ct").write_bytes(corrupt)
    script = HOME_TO_TRAVEL + "150:QUIT"
    log = run_simulator(program, sd_dir, script, run_dir / "import-corrupt.log")
    if "staging import skipped: bundle-invalid (authentication-failed)" not in log:
        raise AssertionError(f"{label}: corrupt staged import was not rejected; see {run_dir / 'import-corrupt.log'}")
    if (staging / "bad.x4ct").exists():
        raise AssertionError(f"{label}: rejected staged file was not cleaned")
    if "Using active slot b generation 2" not in log:
        raise AssertionError(f"{label}: corrupt import displaced active slot")

    shutil.copy2(g1, staging / "old.x4ct")
    log = run_simulator(program, sd_dir, script, run_dir / "import-stale.log")
    if "staging import skipped: generation-not-advanced" not in log:
        raise AssertionError(f"{label}: stale staged import was not rejected; see {run_dir / 'import-stale.log'}")
    if (staging / "old.x4ct").exists():
        raise AssertionError(f"{label}: stale staged file was not cleaned")
    if "Using active slot b generation 2" not in log:
        raise AssertionError(f"{label}: stale import displaced active slot")

    # Corrupt the active slot; the floor still blocks the older slot, so no
    # card may be shown (and no legacy fixture is present to fall back to).
    manifest = sd_dir / "travel-data" / "b" / "manifest.cbor"
    data = bytearray(manifest.read_bytes())
    data[0] ^= 0x01
    manifest.write_bytes(data)
    corrupt_script = (
        "0:WAIT:Entering activity: Home;"
        "300:DOWN;500:DOWN;700:DOWN;900:DOWN;1400:ENTER;"
        "1500:WAIT:Entering activity: Travel;"
        "250:WAIT:No readable travel card;"
        "250:QUIT"
    )
    log = run_simulator(program, sd_dir, corrupt_script, run_dir / "active-corrupt.log")
    if "SYNTHETIC test card" in log:
        raise AssertionError(f"{label}: corrupted active slot rendered content; see {run_dir / 'active-corrupt.log'}")
    print(f"PASS {label}")


def run_sleep_privacy(program: Path, artifacts_dir: Path, sleep_mode: int, mode_name: str):
    label = f"{program.parent.name}-privacy-sleep-{mode_name}"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    cache = write_settings(
        sd_dir,
        {"uiTheme": 0, "orientation": 0, "sleepScreen": sleep_mode, "sleepTimeoutMinutes": 10},
    )
    if sleep_mode in (7, 8):
        write_transparent_overlay(sd_dir / "sleep-overlay.bmp")
    (cache / "sleep_frame.bin").write_bytes(b"STALE" + b"\x00" * (48000 - 5))
    script = HOME_TO_TRAVEL + "300:SLEEP;3500:ENTER"
    log = run_simulator(
        program,
        sd_dir,
        script,
        run_dir / "sleep.log",
        extra_env={"CROSSPOINT_SIM_INPUT_SCRIPT_AFTER_WAKE": "600:QUIT"},
        timeout=120,
    )
    if "Private view foreground: neutral sleep screen, quick resume disabled" not in log:
        raise AssertionError(f"{label}: private sleep guard did not run; see {run_dir / 'sleep.log'}")
    if (cache / "sleep_frame.bin").exists():
        raise AssertionError(f"{label}: sleep_frame.bin survived a private sleep")
    if "Entering activity: Sleep" not in log:
        raise AssertionError(f"{label}: sleep screen was not entered; see {run_dir / 'sleep.log'}")
    sleep_tail = log.split("Entering activity: Sleep", 1)[1]
    if "SYNTHETIC test card" in sleep_tail:
        raise AssertionError(f"{label}: private framebuffer leaked into sleep screen; see {run_dir / 'sleep.log'}")
    print(f"PASS {label}")


def run_private_sleep_wake_routing(program: Path, artifacts_dir: Path):
    """Sleeping from Travel over a reader must not wake straight into the book."""
    label = f"{program.parent.name}-private-sleep-wake-routing"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    (sd_dir / "restore.txt").write_text("RESTOREMARK page one.\n", encoding="utf-8")
    cache = write_settings(sd_dir, {"uiTheme": 0, "orientation": 0, "fontSize": 16, "sleepScreen": 6})
    (cache / "sleep_frame.bin").write_bytes(b"STALE" + b"\x00" * (48000 - 5))
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "300:DOWN;600:ENTER;"
        "1200:WAIT:Entering activity: EpubReader;"
        "2000:WAIT:SCREEN:.*RESTOREMARK;"
        "200:ENTER:850;"
        "1200:WAIT:Entering activity: Travel;"
        "250:WAIT:SYNTHETIC test card;"
        "200:SLEEP;"
        "1200:ENTER"
    )
    log = run_simulator(
        program,
        sd_dir,
        script,
        run_dir / "wake-routing.log",
        extra_env={"CROSSPOINT_SIM_INPUT_SCRIPT_AFTER_WAKE": "0:WAIT:Entering activity: Home;300:QUIT"},
        timeout=120,
    )
    if "Private view foreground: neutral sleep screen, quick resume disabled" not in log:
        raise AssertionError(f"{label}: private sleep guard did not run; see {run_dir / 'wake-routing.log'}")
    if (cache / "sleep_frame.bin").exists():
        raise AssertionError(f"{label}: sleep_frame.bin survived private sleep")
    if "Entering deep sleep" not in log:
        raise AssertionError(f"{label}: simulator did not enter deep sleep; see {run_dir / 'wake-routing.log'}")
    wake_log = log.split("Entering deep sleep", 1)[1]
    if "Entering activity: Home" not in wake_log or "Entering activity: EpubReader" in wake_log:
        raise AssertionError(f"{label}: wake routed into reader behind private view; see {run_dir / 'wake-routing.log'}")
    if "SYNTHETIC test card" in wake_log:
        raise AssertionError(f"{label}: private card content appeared after wake; see {run_dir / 'wake-routing.log'}")
    print(f"PASS {label}")


def run_screenshot_guard(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-screenshot-guard"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    script = HOME_TO_TRAVEL + "200:P:500;250:DOWN:500;1200:QUIT"
    log = run_simulator(program, sd_dir, script, run_dir / "screenshot.log")
    if "Screenshot denied: private view foreground" not in log:
        raise AssertionError(f"{label}: private screenshot guard did not run; see {run_dir / 'screenshot.log'}")
    if "Screenshot saved to" in log:
        raise AssertionError(f"{label}: private screenshot was saved; see {run_dir / 'screenshot.log'}")
    screenshots = sd_dir / "screenshots"
    if screenshots.exists() and list(screenshots.glob("*.bmp")):
        raise AssertionError(f"{label}: screenshot file created in private view")
    print(f"PASS {label}")


def run_reader_restore(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-reader-restore"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    (sd_dir / "restore.txt").write_text(
        "RESTOREMARK page one.\n\nAlpha beta gamma delta.\n", encoding="utf-8"
    )
    write_settings(sd_dir, {"uiTheme": 0, "orientation": 3, "fontSize": 16, "sleepScreen": 0})
    before_bmp = run_dir / "book-before.bmp"
    travel_bmp = run_dir / "travel-over-reader.bmp"
    after_bmp = run_dir / "book-after.bmp"
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "300:DOWN;600:ENTER;"
        "1200:WAIT:Entering activity: EpubReader;"
        "2000:WAIT:SCREEN:.*RESTOREMARK;"
        f"150:SHOT:{before_bmp};"
        "200:ENTER:850;"
        "1200:WAIT:Entering activity: Travel;"
        "250:WAIT:SYNTHETIC test card;"
        f"150:SHOT:{travel_bmp};"
        "250:BACK;"
        "1500:WAIT:SCREEN:.*RESTOREMARK;"
        f"150:SHOT:{after_bmp};"
        "250:QUIT"
    )
    log = run_simulator(program, sd_dir, script, run_dir / "restore.log", timeout=120)
    reader_entries = sum(
        1
        for line in log.splitlines()
        if not line.startswith("[SIM]") and "[ACT] Entering activity: EpubReader" in line
    )
    if reader_entries != 1:
        raise AssertionError(
            f"{label}: reader activity was entered {reader_entries} times instead of restored; "
            f"see {run_dir / 'restore.log'}"
        )
    if "Entering activity: Travel" not in log or "SYNTHETIC test card" not in log:
        raise AssertionError(f"{label}: Travel shortcut did not open; see {run_dir / 'restore.log'}")
    tail = log.split("[ACT] Entering activity: Travel", 1)[1]
    if "[ACT] Entering activity: EpubReader" in tail:
        raise AssertionError(f"{label}: Back relaunched reader; see {run_dir / 'restore.log'}")
    if not all(path.is_file() for path in (before_bmp, travel_bmp, after_bmp)):
        raise AssertionError(f"{label}: missing screenshots")
    if before_bmp.read_bytes() != after_bmp.read_bytes():
        raise AssertionError(f"{label}: restored page differs from prior page; see {run_dir}")
    settings = json.loads((sd_dir / ".crosspoint" / "settings.json").read_text(encoding="utf-8"))
    if settings.get("orientation") != 3 or settings.get("fontSize") != 16:
        raise AssertionError(f"{label}: reader rotation/font changed after Back: {settings}")
    print(f"PASS {label}")


def run_reader_short_press(program: Path, artifacts_dir: Path):
    """Short Confirm keeps the stock reader menu and never opens Travel."""
    label = f"{program.parent.name}-reader-short-press"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    sd_dir.mkdir(parents=True, exist_ok=True)
    (sd_dir / "restore.txt").write_text("RESTOREMARK page one.\n", encoding="utf-8")
    write_settings(sd_dir, {"uiTheme": 0, "orientation": 0, "fontSize": 16, "sleepScreen": 0})
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "300:DOWN;600:ENTER;"
        "1200:WAIT:Entering activity: EpubReader;"
        "2000:WAIT:SCREEN:.*RESTOREMARK;"
        "200:ENTER:80;"
        "1000:WAIT:Entering activity: EpubReaderMenu;"
        "200:BACK;"
        "600:QUIT"
    )
    log = run_simulator(program, sd_dir, script, run_dir / "short-press.log", timeout=90)
    if "Entering activity: Travel" in log:
        raise AssertionError(f"{label}: short Confirm opened Travel; see {run_dir / 'short-press.log'}")
    if "Entering activity: EpubReaderMenu" not in log:
        raise AssertionError(f"{label}: short Confirm did not keep stock menu; see {run_dir / 'short-press.log'}")
    print(f"PASS {label}")


def run_reader_hold_negative(program: Path, artifacts_dir: Path, long_press_mode: int = 2):
    """Confirm-hold must not open Travel when the long-press setting is not disabled."""
    label = f"{program.parent.name}-reader-hold-negative"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    sd_dir.mkdir(parents=True, exist_ok=True)
    (sd_dir / "restore.txt").write_text("RESTOREMARK page one.\n", encoding="utf-8")
    write_settings(
        sd_dir,
        {"uiTheme": 0, "orientation": 0, "fontSize": 16, "sleepScreen": 0,
         "longPressMenuFunction": long_press_mode},
    )
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "300:DOWN;600:ENTER;"
        "1200:WAIT:Entering activity: EpubReader;"
        "2000:WAIT:SCREEN:.*RESTOREMARK;"
        "200:ENTER:850;"
        "900:QUIT"
    )
    log = run_simulator(program, sd_dir, script, run_dir / "hold-negative.log", timeout=90)
    if "Entering activity: Travel" in log:
        raise AssertionError(f"{label}: Travel opened despite long-press action setting; see {run_dir / 'hold-negative.log'}")
    if "Entering activity: EpubReader" not in log:
        raise AssertionError(f"{label}: reader did not open; see {run_dir / 'hold-negative.log'}")
    print(f"PASS {label}")


def run_xtc_restore(program: Path, artifacts_dir: Path):
    """XTC Confirm short/hold use the same gating and Back restores live reader."""
    label = f"{program.parent.name}-xtc-restore"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    write_minimal_xtc(sd_dir / "restore.xtc")
    write_settings(sd_dir, {"uiTheme": 0, "orientation": 0, "fontSize": 16, "sleepScreen": 0})
    pre_short_bmp = run_dir / "xtc-pre-short.bmp"
    before_bmp = run_dir / "xtc-before.bmp"
    travel_bmp = run_dir / "xtc-travel.bmp"
    after_bmp = run_dir / "xtc-after.bmp"
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "400:DOWN;700:ENTER;"
        "1500:WAIT:Entering activity: XtcReader;"
        f"300:SHOT:{pre_short_bmp};"
        "500:ENTER:80;"
        f"800:SHOT:{before_bmp};"
        "1000:ENTER:850;"
        "2000:WAIT:Entering activity: Travel;"
        "250:WAIT:SYNTHETIC test card;"
        f"150:SHOT:{travel_bmp};"
        "250:BACK;"
        "1500:SHOT:" + str(after_bmp) + ";"
        "1800:QUIT"
    )
    log = run_simulator(program, sd_dir, script, run_dir / "restore.log", timeout=120)
    xtc_entries = sum(
        1 for line in log.splitlines()
        if not line.startswith("[SIM]") and "[ACT] Entering activity: XtcReader" in line
    )
    if xtc_entries != 1:
        raise AssertionError(f"{label}: XTC reader entered {xtc_entries} times; see {run_dir / 'restore.log'}")
    travel_entries = sum(
        1
        for line in log.splitlines()
        if not line.startswith("[SIM]") and "[ACT] Entering activity: Travel" in line
    )
    if travel_entries != 1 or "SYNTHETIC test card" not in log:
        raise AssertionError(f"{label}: XTC hold did not open Travel once; see {run_dir / 'restore.log'}")
    if not all(path.is_file() for path in (pre_short_bmp, before_bmp, travel_bmp, after_bmp)):
        raise AssertionError(f"{label}: missing screenshots")
    if pre_short_bmp.read_bytes() != before_bmp.read_bytes():
        raise AssertionError(f"{label}: short Confirm press changed XTC page; see {run_dir}")
    if before_bmp.read_bytes() != after_bmp.read_bytes():
        raise AssertionError(f"{label}: XTC page differed after Back; see {run_dir}")
    print(f"PASS {label}")



def run_overlay_privacy(program: Path, artifacts_dir: Path):
    """Private Travel under a partial non-private overlay must stay private."""
    label = f"{program.parent.name}-overlay-privacy"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    travel_dir = sd_dir / "travel"
    travel_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(FIXTURE_DIR / FIXTURES[0], travel_dir / FIXTURES[0])
    cache = write_settings(
        sd_dir,
        {"uiTheme": 0, "orientation": 0, "sleepScreen": 6, "sleepTimeoutMinutes": 10},
    )
    (cache / "sleep_frame.bin").write_bytes(b"STALE" + b"\x00" * (48000 - 5))
    script = (
        HOME_TO_TRAVEL
        + "250:SWIPE:240,10,240,400,200;"
        + "650:WAIT:Entering activity: FrontlightPanel;"
        + "200:P:500;250:DOWN:500;"
        + "1200:SLEEP;3700:ENTER"
    )
    log = run_simulator(
        program,
        sd_dir,
        script,
        run_dir / "overlay.log",
        extra_env={"CROSSPOINT_SIM_INPUT_SCRIPT_AFTER_WAKE": "600:QUIT"},
        timeout=120,
    )
    if "Entering activity: FrontlightPanel" not in log:
        raise AssertionError(f"{label}: frontlight overlay did not open; see {run_dir / 'overlay.log'}")
    if "Screenshot denied: private view foreground" not in log or "Screenshot saved to" in log:
        raise AssertionError(f"{label}: private overlay screenshot not denied; see {run_dir / 'overlay.log'}")
    if (cache / "sleep_frame.bin").exists():
        raise AssertionError(f"{label}: sleep_frame.bin survived private overlay sleep")
    if "Private view foreground: neutral sleep screen, quick resume disabled" not in log:
        raise AssertionError(f"{label}: private overlay sleep guard did not run; see {run_dir / 'overlay.log'}")
    if "Entering activity: Sleep" not in log:
        raise AssertionError(f"{label}: sleep screen was not entered; see {run_dir / 'overlay.log'}")
    sleep_tail = log.split("Entering activity: Sleep", 1)[1]
    if "SYNTHETIC test card" in sleep_tail:
        raise AssertionError(f"{label}: private frame leaked through overlay sleep; see {run_dir / 'overlay.log'}")
    screenshots = sd_dir / "screenshots"
    if screenshots.exists() and list(screenshots.glob("*.bmp")):
        raise AssertionError(f"{label}: overlay screenshot file created in private view")
    print(f"PASS {label}")


def run_touch_reader_guard(program: Path, artifacts_dir: Path):
    """Touch boards keep stock reader Confirm behavior (Travel hold disabled)."""
    label = f"{program.parent.name}-touch-reader-guard"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    sd_dir.mkdir(parents=True, exist_ok=True)
    (sd_dir / "restore.txt").write_text("RESTOREMARK page one.\n", encoding="utf-8")
    write_settings(
        sd_dir,
        {"uiTheme": 0, "orientation": 0, "fontSize": 16, "sleepScreen": 0,
         "longPressMenuFunction": 1},
    )
    script = (
        "0:WAIT:Entering activity: Home;"
        "300:ENTER;"
        "800:WAIT:Entering activity: FileBrowser;"
        "300:DOWN;600:ENTER;"
        "1200:WAIT:Entering activity: EpubReader;"
        "2000:WAIT:SCREEN:.*RESTOREMARK;"
        "200:ENTER:850;"
        "900:QUIT"
    )
    log = run_simulator(program, sd_dir, script, run_dir / "touch-guard.log", timeout=90)
    if "Entering activity: Travel" in log:
        raise AssertionError(f"{label}: Travel hold triggered on touch board; see {run_dir / 'touch-guard.log'}")
    if "Entering activity: EpubReader" not in log:
        raise AssertionError(f"{label}: reader did not open; see {run_dir / 'touch-guard.log'}")
    print(f"PASS {label}")


def run_stock_home(program: Path, artifacts_dir: Path):
    label = f"{program.parent.name}-stock-home"
    run_dir = artifacts_dir / label
    run_dir.mkdir(parents=True, exist_ok=True)
    sd_dir = run_dir / "sd"
    sd_dir.mkdir(parents=True, exist_ok=True)
    home_bmp = run_dir / "home.bmp"
    script = f"0:WAIT:Entering activity: Home;300:SHOT:{home_bmp};600:QUIT"
    log = run_simulator(program, sd_dir, script, run_dir / "home.log")
    home_screens = [line for line in log.splitlines() if line.startswith("[SIM] SCREEN:")]
    if not home_screens or "Entering activity: Home" not in log:
        raise AssertionError(f"{label}: Home did not render; see {run_dir / 'home.log'}")
    if any("Travel" in line for line in home_screens):
        raise AssertionError(f"{label}: feature-off Home exposed Travel; see {run_dir / 'home.log'}")
    if not home_bmp.is_file():
        raise AssertionError(f"{label}: missing Home screenshot")
    binary = program.read_bytes()
    for needle in (
        b"No readable travel card",
        b"Using active slot",
        b"travel-data/a",
        b"SCREENSHOT_DENIED",
        b"Screenshot denied: private view foreground",
    ):
        if needle in binary:
            raise AssertionError(f"{label}: feature-off binary contains {needle!r}")
    print(f"PASS {label}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--program", action="append", required=True, type=Path)
    parser.add_argument("--cover-grid-program", action="append", type=Path, default=[])
    parser.add_argument("--overlay-program", action="append", type=Path, default=[])
    parser.add_argument("--stock-program", action="append", type=Path, default=[])
    parser.add_argument("--fixture", action="append", choices=FIXTURES)
    parser.add_argument("--artifacts", type=Path, default=None)
    args = parser.parse_args()

    fixtures = [FIXTURE_DIR / name for name in (args.fixture or FIXTURES)]
    programs = [program.resolve() for program in args.program]
    cover_grid_programs = [program.resolve() for program in args.cover_grid_program]
    overlay_programs = [program.resolve() for program in args.overlay_program]
    stock_programs = [program.resolve() for program in args.stock_program]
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
        for check in (
            run_store_import,
            run_screenshot_guard,
            run_reader_restore,
            run_reader_short_press,
            run_reader_hold_negative,
            run_xtc_restore,
            run_private_sleep_wake_routing,
        ):
            try:
                check(program, artifacts_dir)
            except AssertionError as error:
                print(f"FAIL {error}", file=sys.stderr)
                failures += 1
        for mode, mode_name in ((6, "quick-resume"), (7, "transparent"), (8, "cover-transparent")):
            try:
                run_sleep_privacy(program, artifacts_dir, mode, mode_name)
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
    for program in overlay_programs:
        if not program.is_file():
            print(f"FAIL missing overlay program {program}", file=sys.stderr)
            failures += 1
            continue
        for check in (run_overlay_privacy, run_touch_reader_guard):
            try:
                check(program, artifacts_dir)
            except AssertionError as error:
                print(f"FAIL {error}", file=sys.stderr)
                failures += 1
    for program in stock_programs:
        if not program.is_file():
            print(f"FAIL missing stock program {program}", file=sys.stderr)
            failures += 1
            continue
        try:
            run_stock_home(program, artifacts_dir)
        except AssertionError as error:
            print(f"FAIL {error}", file=sys.stderr)
            failures += 1
    if temp_dir is not None:
        temp_dir.cleanup()
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
