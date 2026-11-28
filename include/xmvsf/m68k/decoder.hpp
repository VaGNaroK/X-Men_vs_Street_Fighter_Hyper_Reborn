#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/m68k/cpu_context.hpp"

#include <optional>
#include <span>
#include <string>

namespace xmvsf::m68k {

enum class EaKind : u8 {
    None,
    DataReg,      // Dn
    AddrReg,      // An
    AddrInd,      // (An)
    AddrPostInc,  // (An)+
    AddrPreDec,   // -(An)
    AddrDisp16,   // (d16,An)
    AddrIndex,    // (d8,An,Xn.W/L)
    AbsWord,      // (xxx).W
    AbsLong,      // (xxx).L
    PcDisp16,     // (d16,PC) -> resolved target = pc_base + d16
    PcIndex,      // (d8,PC,Xn.W/L) -> base = pc_base + d8
    Immediate,    // #imm
    Ccr,          // CCR
    Sr,           // SR
    Usp,          // USP
    RegList,      // MOVEM 16-bit mask
};

struct EffectiveAddress {
    EaKind kind = EaKind::None;
    u8 reg = 0;            // Base register (0..7)
    u8 idx_reg = 0;        // Index register (0..7) for AddrIndex / PcIndex
    bool idx_is_addr = false;
    bool idx_is_long = false;
    i32 disp = 0;          // Signed displacement (d8 or d16)
    u32 imm = 0;           // Immediate, absolute address, or MOVEM mask
    u32 pc_base = 0;       // Address of extension word for PC-relative modes
};

enum class Mnemonic : u8 {
    Unknown,
    // Data movement
    MOVE, MOVEA, MOVEQ, MOVEM, MOVEP,
    MOVE_FROM_SR, MOVE_TO_CCR, MOVE_TO_SR, MOVE_USP,
    LEA, PEA, EXG, SWAP, LINK, UNLK,
    // Integer arithmetic
    ADD, ADDA, ADDI, ADDQ, ADDX,
    SUB, SUBA, SUBI, SUBQ, SUBX,
    CMP, CMPA, CMPI, CMPM,
    MULU, MULS, DIVU, DIVS,
    NEG, NEGX, CLR, EXT, CHK,
    // BCD
    ABCD, SBCD, NBCD,
    // Logical
    AND, ANDI, OR, ORI, EOR, EORI, NOT, TST, TAS,
    // Shift & Rotate
    ASL, ASR, LSL, LSR, ROL, ROR, ROXL, ROXR,
    // Bit manipulation
    BTST, BCHG, BCLR, BSET,
    // Control flow
    BRA, BSR, Bcc, DBcc, Scc,
    JMP, JSR, RTS, RTE, RTR,
    // System / misc
    NOP, RESET, STOP, TRAP, TRAPV, ILLEGAL,
    LINE_A, LINE_F,
};

enum class FlowKind : u8 {
    Fallthrough,        // Normal sequential instruction
    UnconditionalJump,  // BRA, JMP (no fallthrough)
    ConditionalBranch,  // Bcc, DBcc (branch target + fallthrough)
    Call,               // BSR, JSR (call target + fallthrough)
    Return,             // RTS, RTE, RTR (no fallthrough)
    TrapOrStop,         // TRAP, STOP, ILLEGAL, LINE_A, LINE_F
};

struct DecodedInsn {
    u32 addr = 0;
    u8 length = 2;       // Total bytes consumed (2..10)
    u16 opcode = 0;
    Mnemonic mnemonic = Mnemonic::Unknown;
    OpSize size = OpSize::Word;
    u8 cc = 0;           // Condition code (0..15) for Bcc/DBcc/Scc
    EffectiveAddress src{};
    EffectiveAddress dst{};

    FlowKind flow = FlowKind::Fallthrough;
    bool has_direct_target = false;
    u32 target_addr = 0; // Resolved target for BRA/BSR/Bcc/DBcc/JMP abs/PC/JSR abs/PC
    bool is_indirect_flow = false; // JMP/JSR via register/memory/indexed
    bool movem_mem_to_reg = false; // Direction for MOVEM
};

/// Decodes a single Motorola 68000 instruction at `addr` from Big-Endian `opcodes`.
[[nodiscard]] DecodedInsn decode_m68k(std::span<const u8> opcodes, u32 addr) noexcept;

/// Formats a decoded M68k instruction into readable Motorola-syntax assembly.
[[nodiscard]] std::string format_insn(const DecodedInsn& insn);

/// Returns true if the instruction writes to or reads from a known CPS-2 MMIO region.
[[nodiscard]] std::optional<u32> extract_static_abs_addr(const EffectiveAddress& ea) noexcept;

} // namespace xmvsf::m68k
