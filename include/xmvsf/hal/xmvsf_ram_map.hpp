#pragma once

#include <array>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal::ram {

// Verified XMVSF (Euro 961004) CPS-2 Work RAM addresses (A5 = 0xFF8000).
// Source of truth: ANALISE_BUGS_E_MELHORIAS.md, section 4.

/// Fighter structs (0x400 bytes each): [0] P1 Point, [1] P2 Point, [2] P1 Partner, [3] P2 Partner.
inline constexpr std::array<u32, 4> kFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};

inline constexpr u32 kOffActive    = 0x0000u; // byte: struct in use
inline constexpr u32 kOffHitstop   = 0x0085u; // byte: hitstop freeze timer (0 = not frozen)
inline constexpr u32 kOffPickIndex = 0x0220u; // byte: team pick index (0 = 1st, 1 = 2nd); swaps with the struct, NOT an on-screen flag
inline constexpr u32 kOffCamLayer  = 0x0030u; // byte: camera layer as a byte offset into the stage camera table
inline constexpr u32 kOffCamX      = 0x000Cu; // word: camera record X
inline constexpr u32 kOffCamY      = 0x0010u; // word: camera record Y

/// Stage camera base records (ROM table at 0x002182, verified on Euro 961004).
/// A fighter's 0x0030 layer is a byte offset: index = layer / 4, clamped to the last record.
inline constexpr std::array<u32, 5> kStageCameraBase = {
    0xFF51C0u, 0xFF51C0u, 0xFF52C0u, 0xFF5240u, 0xFF5340u
};

[[nodiscard]] constexpr u32 camera_base_for_layer(u8 layer) noexcept {
    const u32 index = static_cast<u32>(layer) / 4u;
    const u32 last = static_cast<u32>(kStageCameraBase.size() - 1u);
    return kStageCameraBase[index < last ? index : last];
}

/// Point struct slot of a team: always the fighter on screen. Tag-in/KO swap whole structs.
[[nodiscard]] constexpr int point_slot(int team) noexcept { return team & 1; }

/// Partner (bench) struct slot of a team.
[[nodiscard]] constexpr int partner_slot(int team) noexcept { return 2 + (team & 1); }

}  // namespace xmvsf::hal::ram
