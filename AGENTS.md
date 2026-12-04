# AGENTS.md — wintopnv

Guide for coding agents working on this repository. Read this before changing anything.

## What this is

wintopnv: a live NVIDIA GPU monitor for Windows as a **resizable Win32 dialog**
(Task Manager style). Pure C11, zero third-party dependencies — only system
DLLs; NVML is loaded dynamically so the binary runs without NVIDIA drivers.
Single x64 GUI executable. MIT licensed.

Never add a third-party library. Never link the NVIDIA SDK at build time.
Never turn this into a console app; the product *is* the dialog.

## Build and test

```
build.bat                 configure (CMake, VS 2022, x64) + Release -> build\Release\wintopnv.exe
python tests/dump_test.py headless data contract (runs the exe with --dump)
```

`/W4 /WX` from day one — a new warning is a build failure. The build is x64
**on purpose**: NVML is only loadable from a same-bitness process on 64-bit
Windows, and 32-bit processes get a 3 GiB cap on reported dedicated VRAM.

The GUI itself cannot be asserted headlessly; after any change that touches
sampling or layout: run `build.bat`, `python tests/dump_test.py`, then launch
the exe and look at a real window (a `computer_use` capture works; see
Gotchas for why PrintWindow/CopyFromScreen may lie).

## Architecture

```
src/app/main.c        modeless dialog: init, reflow (WM_SIZE), tabs, DPI, INI settings, menu
src/app/sampler.c     worker thread: collect -> merge -> histories -> process table; posts WM_APP_SAMPLE
src/app/graph.c       custom control: filled 60 s history chart (percent or bytes)
src/app/stats.c       custom control: label/value sensor panel
src/app/proclist.c    LVS_OWNERDATA report view: sort, End task context menu
src/app/app.rc        dialog templates, menu, icon, version info, manifest (link with /MANIFEST:NO)
src/model/ src/platform/ src/providers/   data layer, byte-identical copy from nvtop4win
tools/gen_icon.py     regenerates src/app/app.ico (stdlib Python)
```

### Data-layer provenance

`src/model`, `src/platform/{platform.h,time.c,process.c}` and `src/providers`
are vendored **unchanged** from the sibling project nvtop4win (same author,
same MIT license) so its honesty semantics hold verbatim:

- Adapter utilisation = max(PDH 3D sum, vendor `utilization.gpu`).
- Invalid values render as `N/A`; never print an invented 0.
- The only estimate allowed is the VRAM-weighted compute share, marked `~`.
- Vendor rows pair to adapters by name ordinal (`gcm_match_rows`), never by index.

Fix data bugs in both repos or port them deliberately; do not fork semantics.
The `gcm_` prefix is historical and internal — keep identifiers, never use it
in user-visible strings; the product name is **wintopnv**.

### Threading contract

- The sampler thread owns collection; it holds `s->cs` only around model
  mutation and never calls into windows except `PostMessageW(WM_APP_SAMPLE)`.
- The UI thread takes `sampler_lock()` only to copy/formatted-read values
  (paint handlers, list display callbacks, sort). Never hold the lock across
  `SendMessage` to another control's thread; never call `proc_kill` under it.
- Graphs read `history` rings under the lock inside `WM_PAINT` — keep those
  critical sections short.

## GUI pitfalls that cost time before

- `WM_NOTIFY` (including `LVN_GETDISPINFOW`) goes to the **parent dialog**,
  not to a subclass of the list. Route it from the dialog proc
  (`proclist_notify(lv, nh)`).
- `ListView_GetItem/SetItem` are LVITEM macros (2 args). Header formats need
  `Header_GetItem/SetItem` on `ListView_GetHeader()`.
- `swprintf` writing into a buffer it also reads (`swprintf(b,..,b,..)`) is
  UB and visibly duplicates text — compose into `b` from a separate temp.
- `.rc` needs `IDC_STATIC` defined and does not know `DS_MODELESS`;
  `APSTUDIO_READONLY_SYMBOLS` before `#include <windows.h>` breaks style
  keywords. Manifest lives in the `.rc` — pair it with `/MANIFEST:NO`.
- Verification captures: `PrintWindow` may drop v6 common-control child
  surfaces (list header, status bar) and `CopyFromScreen` can return black —
  both are capture artifacts, not render bugs. A `computer_use` capture
  (needs BOTH pid and window_id) shows the truth.
- The process list intentionally shows **all** adapters (like Task Manager's
  Processes tab), with the adapter in the "GPU device" column; do not filter
  it by the selected tab.

## Conventions

- C11, MSVC-clean at `/W4 /WX`, `UNICODE/_UNICODE`, wide strings at the API.
- User settings: `%APPDATA%\wintopnv\settings.ini` via
  Get/WritePrivateProfileString — keep unknown-file tolerance (a corrupt ini
  must not brick startup).
- Version string lives in `src/app/main.c` (`WTP_VERSION`) and must match
  `FILEVERSION`/`PRODUCTVERSION` in `src/app/app.rc`.
- No machine-specific paths or usernames in tracked files.

## Publish hygiene

- Never commit `build/` or scratch captures.
- `docs/screenshot.png` is the README image — regenerate it when the UI look
  changes meaningfully.
