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

/// Point struct slot of a team: always the fighter on screen. Tag-in/KO swap whole structs.
[[nodiscard]] constexpr int point_slot(int team) noexcept { return team & 1; }

/// Partner (bench) struct slot of a team.
[[nodiscard]] constexpr int partner_slot(int team) noexcept { return 2 + (team & 1); }

}  // namespace xmvsf::hal::ram
