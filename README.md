# wintopnv

A live GPU monitor for Windows with the console left where it belongs.
**Dialog-based, resizable, native Win32** — the Task Manager experience for
your NVIDIA GPU: utilization and dedicated-memory history graphs per adapter,
a full sensor panel, and a sortable per-process GPU usage list with *End task*.

![wintopnv](docs/screenshot.png)

Born from [nvtop4win](https://github.com/piyushraizada/nvtop4win) (the same
author's terminal monitor): wintopnv reuses its battle-tested DXGI +
performance-counter + NVML data layer verbatim and replaces the TUI with a
proper Windows dialog.

## Features

- **Tabs per GPU** — discrete NVIDIA and integrated adapters side by side
  (Optimus laptops included).
- **Task Manager-style history graphs** — utilization (0–100 %) and dedicated
  GPU memory (0–total), filled traces, 60-second window, dashed gridlines.
- **Sensor panel** — utilization, dedicated memory, temperature, fan, power
  draw/limit, core & memory clocks, PCIe link, driver version, device id.
- **Process list** — shows only the processes of the selected tab's adapter;
  GPU %, GPU memory, type, PID, CPU %, system memory, adapter, user, command
  line; click any column header to sort; right-click a row to *End task*
  (with confirmation).
- **Resizable** down to a compact panel, up to maximized; every region reflows.
  Per-Monitor v2 DPI aware.
- **Always on top**, selectable update interval (0.25–2 s), window placement
  remembered across runs.
- **No dependencies** — only system DLLs (`dxgi`, `pdh`, `psapi`, `comctl32`,
  …). NVML is loaded dynamically at runtime; the exe runs even with no NVIDIA
  driver installed. Single small x64 executable, no installer, no telemetry.

## Build

Requirements: Windows 10/11, Visual Studio 2022 with *Desktop development
with C++*, CMake ≥ 3.18 on `PATH`.

```bat
build.bat                -> build\Release\wintopnv.exe
python tests\dump_test.py   (headless data-contract test)
```

The build is x64 on purpose: it lets NVML load natively and removes the
3 GiB VRAM-reporting cap that 32-bit processes get. Code compiles with
`/W4 /WX` — warning-free.

## How the numbers get on screen

| Layer | Source | Provides |
|---|---|---|
| Identity & VRAM | DXGI | adapter names, totals, driver version (via `CheckInterfaceSupport`), device ids |
| Load & memory | Performance counters (`PdhAddEnglishCounterW`: `\GPU Engine`, `\GPU Adapter Memory`, `\GPU Process Memory`) | per-engine utilisation, per-process GPU + VRAM, vendor-neutral |
| Vendor extras | NVML loaded at runtime; falls back to a hidden `nvidia-smi` worker | temperature, power, clocks, fan, PCIe, true utilisation floor |

Honesty rules inherited from nvtop4win:

- Adapter utilisation = `max(counter 3D sum, vendor utilisation)` — some
  NVIDIA drivers never attribute compute work to WDDM engine counters, and
  NVML is the only witness when the GPU is pegged by CUDA.
- A value that cannot be measured shows **N/A**, never a fabricated `0`.
  Some drivers report 0 % for every process while `nvidia-smi` shows the GPU
  at full tilt; Windows simply cannot charge that work to a PID.
- The one sanctioned estimate — a per-process compute share attributed by
  VRAM ownership — is always printed with a leading `~`.

## Diagnostics

```bat
wintopnv.exe --dump C:\tmp\snapshot.json
```

Samples for ~3 intervals and writes a machine-readable snapshot (adapters,
sensors, process table) — the contract `tests/dump_test.py` asserts.

## License

MIT — see [LICENSE](LICENSE). GPU page layout inspired by Windows Task
Manager; terminal sibling project
[nvtop](https://github.com/Syllo/nvtop) inspired the original monitor.
