# Feature Specification: In-Game Pause Menu & Persistent Configuration

- **Spec ID**: `002-pause-menu-and-config`
- **Status**: `Implemented`
- **Primary Files**:
  - `include/xmvsf/ui/overlay_menu.hpp`, `src/ui/overlay_menu.cpp`
  - `src/runtime/main.cpp`

---

## 1. Overview & Goal
Provide a non-intrusive, arcade-friendly modal pause and configuration overlay rendered directly over the frozen OpenGL game frame, with persistent settings saved to `extracted/xmvsf_config.ini`.

## 2. User Stories & Functional Requirements
- **FR-001 (Activation)**: Open/close the overlay via `TAB` key or holding Player 1 `START` for 3 seconds (avoiding accidental triggers during normal arcade gameplay).
- **FR-002 (Live Frozen Preview)**: While the overlay is active, CPS-2 game simulation pauses cleanly while visual shader/aspect/CRT/scanline adjustments update immediately over the frozen frame.
- **FR-003 (Video Options)**:
  - Display mode (Windowed / Fullscreen)
  - Aspect Ratio (`4:3`, `16:9` Widescreen, `Stretch`, `Integer`)
  - Texture Filter (`Nearest`, `Bilinear`, `Sharp Bilinear`)
  - `CRT` toggle & `Scanlines` intensity
- **FR-004 (Gameplay Extensions)**:
  - `SECRET BOOST` toggle (controls `SecretRoster` combat buffs)
  - `SF3 PARRY` selector (`Classic`, `Easy`, `Off`)
- **FR-005 (Audio & System Actions)**:
  - Master volume / audio mute control
  - Resume Game, Soft Reset, and Quit to Desktop
- **FR-006 (Config Persistence)**: Save and reload all settings cleanly in `extracted/xmvsf_config.ini` (e.g., `secret_boost=`, `parry=`, video/audio keys), falling back safely to defaults when missing or partially populated.

## 3. Determinism & Rollback Contract
- The pause menu is strictly host-UI only: opening or closing it pauses the main simulation loop and never mutates CPS-2 RAM directly.
- Gameplay-affecting settings (`secret_boost`, `parry`) are mirrored into their respective deterministic subsystems and included in `FullMachineState`.

## 4. Verification & Acceptance Criteria
- Changing every option updates the live preview or runtime behavior immediately without glitches.
- Restarting `xmvsf_runtime` restores the exact saved settings from `extracted/xmvsf_config.ini`.
- Unit tests and build pass with 0 warnings.
