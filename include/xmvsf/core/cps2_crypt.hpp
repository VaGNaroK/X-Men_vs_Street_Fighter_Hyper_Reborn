#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <span>

namespace xmvsf::core {

/// Parsed representation of a 20-byte MAME CPS-2 `.key` file.
struct Cps2KeyInfo {
    std::array<u32, 2> master_key{};  ///< 64-bit Feistel master key (2x32-bit).
    std::array<u16, 3> watchdog{};    ///< Watchdog trigger instruction words (1st, 2nd, 3rd).
    u16 obj_output_hi = 0;            ///< Bits 8..23 of CPS-2 object output address (normally 0x4000).
    u16 raw_word8 = 0;                ///< Usually 0x0900.
    u16 raw_word9 = 0;                ///< Range control word (0xFFFF for dead board).
    u32 lower_byte = 0;               ///< Inclusive byte start of encrypted opcode range.
    u32 upper_byte = 0;               ///< Exclusive/limit byte bound (MAME semantics: word a in [lower/2, upper/2]).
};

/// Decodes a 20-byte CPS-2 `.key` binary blob (MAME format) into keys and address bounds.
[[nodiscard]] Cps2KeyInfo parse_cps2_key(std::span<const u8, 20> raw_key) noexcept;

/// Decrypts a CPS-2 M68k program ROM using the 2x 4-round Feistel cipher (Andreas Naive / Nicola Salmoria).
///
/// @param rom_words  Input 16-bit logical M68k words (already word-swapped from ROM_LOAD16_WORD_SWAP).
/// @param dec_words  Output buffer of identical length to receive decrypted opcode words.
/// @param key_info   Parsed CPS-2 key and address limits.
void cps2_decrypt_opcodes(
    std::span<const u16> rom_words,
    std::span<u16> dec_words,
    const Cps2KeyInfo& key_info);

} // namespace xmvsf::core
