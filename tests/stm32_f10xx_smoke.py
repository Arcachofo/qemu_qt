#!/usr/bin/env python3
"""Smoke test for the stm32-f10xx machine (step A stabilization).

Boots build/app-arm/qemu-system-arm with a stub POSIX shared-memory arena
(standing in for SimulIDE) and a 10-byte Thumb firmware, then checks that:

  1. the SoC realizes (osc / kernel load / APB freq lines present),
  2. QEMU reaches its main loop,
  3. without SimulIDE attached it exits via the expected 10s arena
     watchdog (`waitForSynch TIMEOUT`), not via assert/QOM errors.

Needs `-icount shift=auto`: without icount the warp timer asserts
(`icount_start_warp_timer`), same as a real SimulIDE launch which
always passes -icount.

Usage: python3 tests/stm32_f10xx_smoke.py [--qemu PATH] [--timeout SEC]
Exit 0 on PASS, 1 on FAIL.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
from multiprocessing import shared_memory

ARENA_SIZE = 120  # sizeof(qemuArena_t): base fields plus RX data/ready arrays

# Minimal Thumb firmware: SP + Reset vector, then `b .` (0xE7FE) loop.
FW = struct.pack("<II", 0x20005000, 0x08000009) + bytes.fromhex("fee7")

EXPECT_STDOUT = [
    "arena mapped",
    "ARM kernel loaded",
    "APB1 freq",
    "Qemu: initialized",
    "Qemu: starting main loop",
    "waitForSynch TIMEOUT",
]

FORBIDDEN = [
    "Assertion",
    "OBJECT_CHECK",
    "qemu-system-arm:",
    "Guest error",
    "hw_error",
]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default="build/app-arm/qemu-system-arm")
    ap.add_argument("--timeout", type=int, default=60)
    args = ap.parse_args()

    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    qemu = os.path.join(repo, args.qemu)
    if not os.path.isfile(qemu):
        print(f"FAIL: qemu binary not found: {qemu}")
        return 1

    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as f:
        f.write(FW)
        fw_path = f.name

    shm_name = f"qemu_smoke_{os.getpid()}"
    try:
        stale = shared_memory.SharedMemory(name=shm_name)
        stale.close()
        stale.unlink()
    except FileNotFoundError:
        pass
    shm = shared_memory.SharedMemory(name=shm_name, create=True,
                                     size=ARENA_SIZE)
    try:
        # NOTE: argv[1] is the shm key and argv[2] must be a dummy
        # program name: simuMain() strips the first two args and hands
        # the rest to qemu_init(), which expects argv[0] = prog name.
        cmd = [qemu, shm_name, "qemu-system-arm",
               "-M", "stm32-f10xx", "-kernel", fw_path,
               "-icount", "shift=auto",
               "-nographic", "-serial", "none", "-monitor", "none"]
        try:
            p = subprocess.run(cmd, capture_output=True, text=True,
                               timeout=args.timeout, cwd=repo)
            rc, out, err = p.returncode, p.stdout, p.stderr
        except subprocess.TimeoutExpired as e:
            print("FAIL: qemu did not exit within "
                  f"{args.timeout}s (expected ~10s arena watchdog)")
            print((e.stdout or "")[-1000:])
            return 1

        failures = []
        if rc != 1:
            failures.append(f"expected exit code 1 (arena watchdog), got {rc}")
        for marker in EXPECT_STDOUT:
            if marker not in out:
                failures.append(f"missing stdout marker: {marker!r}")
        for marker in FORBIDDEN:
            if marker in out or marker in err:
                failures.append(f"forbidden marker present: {marker!r}")

        if failures:
            print("FAIL:")
            for f_ in failures:
                print(f"  - {f_}")
            print("--- stdout tail ---")
            print(out[-2000:])
            print("--- stderr tail ---")
            print(err[-2000:])
            return 1

        print("PASS: stm32-f10xx boots to main loop, "
              "exits via arena watchdog as expected")
        return 0
    finally:
        shm.close()
        shm.unlink()
        os.unlink(fw_path)


if __name__ == "__main__":
    sys.exit(main())
