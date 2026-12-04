#!/usr/bin/env python3
"""Tab-filter contract for the wintopnv GUI process list.

Runs `wintopnv.exe --selftest <out.json>`, which switches every adapter tab
through the same select_dev() path a user click takes and reports what the
list control itself shows, read back through LVN_GETDISPINFO.

Asserts:
  * every visible row's "GPU device" cell equals the selected tab (GPU N)
  * the list's visible count equals the sampler's per-adapter row count
  * the row dump length equals the reported visible count
"""
import json
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build", "Release", "wintopnv.exe")

def main() -> int:
    if not os.path.exists(EXE):
        print(f"FAIL: {EXE} missing - run build.bat first")
        return 1

    # the single-instance mutex means the tester owns the app during this run
    subprocess.run(["taskkill", "/IM", "wintopnv.exe", "/F"],
                   capture_output=True)
    time.sleep(1.0)

    fd, out = tempfile.mkstemp(suffix=".json", prefix="wtp_selftest_")
    os.close(fd)
    try:
        p = subprocess.run([EXE, "--selftest", out], timeout=30)
        if p.returncode != 0:
            print(f"FAIL: selftest exited {p.returncode}")
            return 1
        with open(out, "r", encoding="utf-8") as f:
            data = json.load(f)
    finally:
        try:
            os.remove(out)
        except OSError:
            pass

    checks = 0
    def ok(cond: bool, msg: str) -> None:
        nonlocal checks
        if not cond:
            print(f"FAIL: {msg}")
            sys.exit(1)
        checks += 1

    ok(data.get("selftest") == "tab_filter", "missing selftest marker")
    tabs = data.get("tabs") or []
    ok(len(tabs) >= 1, "no tabs reported")
    ok([t["dev"] for t in tabs] == list(range(len(tabs))),
       f"tab devs not 0..n-1: {[t['dev'] for t in tabs]}")

    total_rows = 0
    for t in tabs:
        dev = t["dev"]
        ok(len(t["rows"]) == t["visible"],
           f"tab {dev}: dumped {len(t['rows'])} rows but visible={t['visible']}")
        ok(t["visible"] == t["table_dev_count"],
           f"tab {dev}: visible={t['visible']} != table_dev_count={t['table_dev_count']}")
        for r in t["rows"]:
            name, _, cell = r.rpartition("|")
            ok(cell == f"GPU {dev}",
               f"tab {dev}: row '{name}' carries device cell '{cell}'")
        total_rows += t["visible"]

    print(f"TAB FILTER TEST PASSED: {len(tabs)} tabs, "
          f"{total_rows} visible rows checked, {checks} assertions")
    return 0

if __name__ == "__main__":
    sys.exit(main())
