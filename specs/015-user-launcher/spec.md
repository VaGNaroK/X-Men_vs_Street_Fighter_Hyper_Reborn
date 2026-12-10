# Feature Specification: User Launcher & Portable Packaging (Linux AppImage + Windows Portable .exe)

**Feature Branch**: `015-user-launcher`
**Created**: 2026-12-09
**Status**: Implemented

---

## 1. Overview

Provide a clean-room, beginner-friendly **GUI Launcher** (`tools/xmvsf_launcher.py` + `./xmvsf-launcher`) and **cross-platform portable packaging** for *X-Men vs. Street Fighter: Hyper Reborn* (Capcom CPS-2, Euro `961004`) so end users and testers can:

1. Select their legally dumped ROM (`.zip` archive or unpacked ROM folder + `xmvsf.key`).
2. Run the entire **Extract → Static Recompile → Build** pipeline with **1 click** and live progress/console output.
3. Click **`PLAY`** with quick mode toggles (`3v3 MvC2` / `2v2 Arcade`, `Fullscreen`).
4. Click **`Report Bug`** to generate a sanitized, **100% Clean-Room** diagnostic report (OS, Git commit, `xmvsf_config.ini`, last runtime log & `NativeStats` — never ROMs or keys) and open GitHub Issues.
5. Distribute clean-room binaries as a **Linux `.AppImage`** (`XMVSF-Hyper-Reborn-x86_64.AppImage`) and a **Windows Portable `.exe`** bundle (`xmvsf_launcher.exe` + `xmvsf_runtime.exe` + `xmvsf_extract.exe` + `xmvsf_recomp.exe` + `SDL2.dll`).

---

## 2. Functional Requirements

| ID | Requirement | Acceptance Criteria |
| :--- | :--- | :--- |
| **RF-01** | ROM Picker supporting both `.zip` (`xmvsf.zip` / `xmvsfe.zip`) and unpacked ROM folders | `.zip` files are extracted safely to a temporary directory before calling `xmvsf_extract`; temporary dir is cleaned up on completion |
| **RF-02** | Optional `xmvsf.key` picker (auto-detected inside ROM folder/zip if present) | Passes `--key <path>` automatically when user selects an external key file |
| **RF-03** | 1-Click `Extract & Recompile` pipeline (`cmake` → `xmvsf_extract` → `xmvsf_recomp` → `cmake --build build --target xmvsf_runtime`) | Runs on a background thread without freezing the GUI; streams stdout/stderr live into a scrollable console with step progress |
| **RF-04** | Smart Ready Detection: if `extracted/rom_data.bin`, `extracted/gfx_4bpp.bin`, and `xmvsf_runtime` already exist, `PLAY` is enabled immediately | Returning users launch in 1 click without recompiling |
| **RF-05** | `PLAY` button with quick options (`3v3 MvC2` / `2v2 Arcade`, `Fullscreen`) | Launches `xmvsf_runtime` with `--assets <dir>` and captures stdout/stderr to `extracted/last_runtime.log` |
| **RF-06** | `Report Bug` generator (Clean-Room safe) | Collects OS, arch, Git hash, `xmvsf_config.ini`, and tail of `last_runtime.log`; strips user paths; copies to clipboard and opens GitHub Issues URL |
| **RF-07** | Portable Path Resolution (Source Checkout / Linux AppImage / Windows Portable `.exe`) | Detects `APPIMAGE`/`APPDIR` (Linux AppImage) and `sys.frozen` (Windows `.exe`) to locate bundled binaries and store user `extracted/` portably without admin rights or registry writes |
| **RF-08** | Automated Launcher Unit Tests (`tests/test_launcher.py`) | Tests `.zip` & folder ROM detection, portable path resolution, ready-state checks, and Clean-Room bug-report sanitization |
| **RF-09** | **Linux `.AppImage` Packaging** (`packaging/build_appimage.sh`) | Builds a self-contained `XMVSF-Hyper-Reborn-x86_64.AppImage` (AppDir, `.desktop`, icon, bundled `SDL2` libs, `xmvsf_launcher`, `xmvsf_extract`, `xmvsf_recomp`, `xmvsf_runtime`) with **zero** Capcom assets inside |
| **RF-10** | **Windows Portable `.exe` Packaging** (`packaging/build_windows_portable.ps1` + `.github/workflows/release.yml`) | Builds a zero-install portable Windows x64 bundle (`xmvsf_launcher.exe` via PyInstaller `--onefile --windowed`, `xmvsf_extract.exe`, `xmvsf_recomp.exe`, `xmvsf_runtime.exe`, `SDL2.dll`, runtime DLLs) with **zero** Capcom assets inside |

---

## 3. Clean-Room & Packaging Invariants

- **Strict Clean-Room Distribution:** Neither the Linux `.AppImage` nor the Windows Portable `.exe` bundle may ever contain Capcom ROMs, `xmvsf.key`, `extracted/`, or ROM-derived `recomp_out/` C++ files. Users supply their own legally dumped ROM at first launch.
- **Portable Storage:**
  - **Source checkout:** uses `<repo>/extracted/` and `<repo>/build/`.
  - **Linux `.AppImage`:** reads bundled binaries from `$APPDIR/usr/bin/` and stores user assets in `${XDG_DATA_HOME:-~/.local/share}/xmvsf-hyper-reborn/extracted` (or `./extracted` next to the `.AppImage` if a `portable.txt` marker exists).
  - **Windows Portable `.exe`:** reads bundled `.exe` tools and stores `extracted/` directly beside `xmvsf_launcher.exe` (100% USB-stick portable, zero registry writes).
- **Graceful Fallback Without Local Compiler:** In pre-built portable packages (AppImage / Windows `.exe`), if no local C++20 toolchain (`cmake` + `g++`/`clang++`) is installed on the user's machine, the launcher runs `xmvsf_extract` and immediately enables **`PLAY`** using the bundled `xmvsf_runtime` executable; if a source tree + compiler is present, the full static recompilation step runs automatically.
- **Zero-Warning C++20 & Rollback Determinism:** Existing C++20 build (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`), `ctest`, and `xmvsf_rollback_bench` (`CRC-32 0x1851F2EA`) remain 100% unaffected.

---

## 4. Phased Implementation Plan

1. **Phase 1 — Clean-Room GUI Launcher (`tools/xmvsf_launcher.py`, `xmvsf-launcher`, `tests/test_launcher.py`):**
   - Implement Python 3 + Tkinter dark-arcade GUI (zero external dependencies) with ROM `.zip`/folder picker, optional `.key` picker, 1-click Extract & Recompile pipeline, live console log + progress bar, quick `PLAY` options (`3v3`/`2v2`, `Fullscreen`), portable path resolver (Source / AppImage / Windows `.exe`), and Clean-Room `Report Bug` dialog + GitHub Issues launcher.
   - Add automated Python unit tests in `tests/test_launcher.py` and wire into CTest.
2. **Phase 2 — Linux `.AppImage` Packager (`packaging/build_appimage.sh`, `packaging/xmvsf-hyper-reborn.desktop`, `packaging/xmvsf.svg`):**
   - Build clean-room `AppDir` with bundled `xmvsf_launcher`, `xmvsf_extract`, `xmvsf_recomp`, `xmvsf_runtime`, desktop entry, SVG icon, and `AppRun` script, producing `XMVSF-Hyper-Reborn-x86_64.AppImage` via `appimagetool`.
3. **Phase 3 — Windows Portable `.exe` Packager & CI Release Workflow (`packaging/build_windows_portable.ps1`, `.github/workflows/release.yml`):**
   - PowerShell script to compile Windows x64 binaries (`CMake` + MinGW64/MSVC), freeze `tools/xmvsf_launcher.py` into a standalone portable `xmvsf_launcher.exe` (PyInstaller), bundle `SDL2.dll` + runtime DLLs, and zip `XMVSF-Hyper-Reborn-win64-portable.zip`.
   - GitHub Actions workflow building both **Linux `.AppImage`** and **Windows Portable `.exe` (`.zip`)** artifacts automatically on version tags (`v*`) or manual dispatch.
