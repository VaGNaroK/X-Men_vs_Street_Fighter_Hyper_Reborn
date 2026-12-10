# Feature Specification: Core Native C++20 CPS-2 Port

- **Spec ID**: `001-core-cps2-port`
- **Status**: `Implemented`
- **Target Version / Target Game**: *X-Men vs. Street Fighter* (Capcom CPS-2, Euro `961004`, ROM set `xmvsf`)

---

## 1. Overview & Goal
Deliver a clean-room, native C++20 PC port of *X-Men vs. Street Fighter* (CPS-2) powered by static M68k-to-C++20 recompilation (`xmvsf_recomp`), an accurate CPS-2 Hardware Abstraction Layer (PPU, MemoryBus, Z80 + QSound DSP, EEPROM, 2P Input), an OpenGL 3.3 Core frontend, and bit-exact GGPO-ready rollback serialization.

## 2. Clean-Room & Build Contract
- **No proprietary Capcom assets** (`xvs.*`, `xvse.*`, `xmvsf.key`, `extracted/`, `recomp_out/`) may ever exist in Git history.
- The user provides legal ROM files locally; `xmvsf_extract` decrypts CPS-2 XOR/key material and extracts graphics, sound, and M68k program binaries into `extracted/`.
- Builds cleanly with CMake + Ninja under `-std=c++20 -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` with **0 warnings**.

## 3. Subsystems & Functional Requirements

### 3.1 Extractor & Static M68k → C++20 Recompiler (`xmvsf_extract`, `xmvsf_recomp`, `xmvsf_diff`)
- **FR-001**: Decode CPS-2 ROMs (`xmvsf.key`) into normalized local assets in `extracted/`.
- **FR-002**: Statically lift M68k game code from merged entry seeds (`1,902` seeds → `2,954` native C++20 functions, `146,866` instructions, `1,403` jump tables) into `recomp_out/`.
- **FR-003**: `HybridRunner` executes recompiled C++20 natively and seamlessly falls back to the reference M68k interpreter for any undiscovered dynamic target while logging new seeds to `extracted/runtime_new_seeds.txt`.
- **FR-004**: `xmvsf_diff` provides instruction-level differential verification between the static recompiler and interpreter.

### 3.2 CPS-2 Video & PPU (`MemoryBus`, `PpuRegisters`, `PpuRenderer`, `VideoGL`)
- **FR-005**: Emulate CPS-2 Scroll 1/2/3, Rowscroll, Starfield, CRAM (32-bit RGBA), and OBJ linebuffer priority with Level 4 Raster IRQ splits.
- **FR-006**: Support `ObjSuppressRegion` in `PpuRenderer` for surgical masking of native hardware sprites without altering game ROM code.
- **FR-007**: OpenGL 3.3 Core renderer (`VideoGL`) supporting Windowed/Fullscreen, Aspect Ratio (`4:3`, `16:9` Widescreen `480x224`, `Stretch`, `Integer`), Filter (`Nearest`, post-palette `Bilinear`, `Sharp Bilinear`), `CRT` curvature/phosphor shader, and `Scanlines`.

### 3.3 Audio Pipeline (`AudioSystem`, `Z80Cpu`, `QSoundDsp`)
- **FR-008**: Accurate Z80 sound CPU (with IRQ latch & DAA fix) driving the 16-channel + ADPCM QSound DSP using signed `i16` phase addressing.
- **FR-009**: Low-latency SDL2 audio callback (`512`-sample buffer at 48 kHz) with dynamic range compression (DRC) and optional host-side synth SFX mixing.

### 3.4 Input & Persistence (`InputManager`, `Eeprom93C46`)
- **FR-010**: Full 2-Player keyboard + SDL GameController/Joystick support, including Linux X360 Wireless D-Pad axis/hat normalization.
- **FR-011**: Atomic `93C46` EEPROM persistence for high scores, DIP/test settings, and game unlocks.

### 3.5 Determinism & Rollback (`RollbackManager`, `FullMachineState`, `xmvsf_rollback_bench`)
- **FR-012**: `FullMachineState` captures 100% of CPU, RAM, PPU, Z80, QSound, EEPROM, and extension state in a deterministic, POD-friendly snapshot.
- **FR-013**: Resimulating 8 rollback frames must complete in `< 16.77 ms` (1 CPS-2 frame @ 59.6374 Hz) with 100% bit-exact CRC-32 parity.

## 4. Verification & Acceptance Criteria
- `cmake --build build`: 0 errors, 0 warnings.
- `ctest --test-dir build --output-on-failure`: 100% pass.
- `./build/xmvsf_rollback_bench`: bit-exact `CRC-32` match (`0x8975EA91`) and 8-frame resimulation `< 16.77 ms` (`~11.96 ms`).
- Live playtest achieves `~100.00%` native C++20 execution on steady-state gameplay.
