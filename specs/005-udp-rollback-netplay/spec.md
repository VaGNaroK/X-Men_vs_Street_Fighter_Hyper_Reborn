# Feature Specification: UDP Peer-to-Peer Rollback Netplay

- **Spec ID**: `005-udp-rollback-netplay`
- **Status**: `Draft`
- **Target Architecture**: Native UDP transport driving existing `RollbackManager` & `FullMachineState`

---

## 1. Overview & Goal
Connect the already-verified bit-exact `RollbackManager` (`< 16.77 ms` for 8-frame resimulation) to a lightweight, zero-dependency POSIX/BSD UDP peer-to-peer transport so two players can play *X-Men vs. Street Fighter* (including Secret Roster & SF3 Parry) online with GGPO-style rollback netcode.

## 2. User Stories & Functional Requirements
- **FR-001 (CLI Session Launch)**:
  - Host mode: `./build/xmvsf_runtime --host <port> [--delay <0..6>]`
  - Client mode: `./build/xmvsf_runtime --connect <ip:port> [--delay <0..6>]`
- **FR-002 (Handshake & Config Sync)**:
  - Exchange protocol version, ROM checksum, `secret_boost` flag, `parry` mode, and initial frame delay before entering frame 0 so both peers start with 100% identical simulation rules.
- **FR-003 (Redundant Input Packets)**:
  - Send compact UDP datagrams carrying the last `N` frames (`N=8`) of local 2-byte CPS-2 input masks plus peer acknowledgment frame and periodic `FullMachineState` CRC-32 checksums (every 60 frames) for instant desync detection.
- **FR-004 (Rollback & Frame Pacing)**:
  - Feed confirmed remote inputs into `RollbackManager`; predict missing inputs using last confirmed input, roll back and resimulate up to 8 frames on misprediction, and apply subtle fractional clock drift adjustment (time-sync) to keep both peers evenly paced.
- **FR-005 (Minimal Netplay HUD)**:
  - Render a compact top-corner status indicator showing RTT (`ms`), configured Input Delay (`f`), Rollback Frames (`rb`), and Desync warning if CRC-32 ever diverges.

## 3. Non-Functional & Determinism Requirements
- **NFR-001**: Zero audio glitches or double-triggered host SFX during rollback resimulation (suppress non-final resimulation SFX triggers).
- **NFR-002**: Non-blocking UDP socket polling (`< 0.1 ms` overhead per frame); graceful timeout/disconnect notification without freezing the main UI.
- **NFR-003**: Clean build with `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion` (0 warnings).

## 4. Open Questions / Design Decisions (To Resolve in `plan.md`)
1. Should spectator relay (`--spectate`) be deferred to a follow-up spec (`006-spectator-mode`)? *(Recommended: Yes, keep MVP 2-player P2P.)*
2. Should NAT traversal / hole punching be out of scope for v1 (direct IP / LAN / WireGuard / ZeroTail first)? *(Recommended: Yes.)*

## 5. Planned Verification Criteria
- Localhost loopback stress test (`127.0.0.1`) with artificial latency (`60 ms` RTT) and `3%` packet loss runs `3,600+` frames (`1` minute) with **0 CRC-32 desyncs**.
- `ctest` includes deterministic packet codec, frame-advantage, and rollback-integration unit tests.
- `xmvsf_rollback_bench` stays `< 16.77 ms` for 8-frame resimulation.
