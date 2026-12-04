#!/usr/bin/env python3
"""wintopnv headless contract test.

Runs `wintopnv.exe --dump <tmp.json>`, then asserts the JSON carries real
adapter data. This is the non-UI smoke test; the GUI itself is verified by
hand on a real desktop.

Usage: python tests/dump_test.py [path-to-exe]
"""
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build" / "Release" / "wintopnv.exe"

checks = 0
fails = []


def check(cond, what):
    global checks
    checks += 1
    if not cond:
        fails.append(what)
        print(f"FAIL: {what}")


def main():
    if not EXE.exists():
        print(f"missing executable: {EXE} (run build.bat first)")
        return 2

    out = Path(tempfile.gettempdir()) / f"wintopnv_test_{int(time.time())}.json"
    if out.exists():
        out.unlink()
    proc = subprocess.run([str(EXE), "--dump", str(out)], timeout=60)
    check(proc.returncode == 0, f"--dump exit code {proc.returncode}")
    if not out.exists():
        print("FAIL: no dump file written")
        return 1
    data = json.loads(out.read_text(encoding="utf-8"))

    check(data.get("product") == "wintopnv", "product field")
    check(isinstance(data.get("adapters"), list) and len(data["adapters"]) >= 1,
          "at least one adapter")
    nvidia_seen = False
    for a in data["adapters"]:
        check(bool(a.get("name")), "adapter has a name")
        check(a.get("vram_total") is not None and a["vram_total"] > 0,
              f"adapter {a.get('name')}: vram_total > 0")
        check(a.get("gpu_util") is None or 0.0 <= a["gpu_util"] <= 100.0,
              "gpu_util in range")
        if "NVIDIA" in (a.get("name") or ""):
            nvidia_seen = True
            # vendor tier must fill these on an NVIDIA card
            check(a.get("temp_c") is not None, "NVIDIA card reports temperature")
            check(a.get("gpu_clock") is not None, "NVIDIA card reports core clock")
            check(a.get("driver", "").count(".") == 3, "driver version dotted")
    check(nvidia_seen, "an NVIDIA adapter is present on the test box")
    check(isinstance(data.get("processes"), list), "processes is a list")
    for p in data["processes"][:20]:
        check(bool(p.get("image")), "process row has an image name")
        check(p.get("gpu") is None or 0.0 <= p["gpu"] <= 100.0, "proc gpu in range")

    out.unlink(missing_ok=True)
    print(f"{checks - len(fails)}/{checks} checks passed")
    if fails:
        print("DUMP TEST FAILED")
        return 1
    print("DUMP TEST PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
