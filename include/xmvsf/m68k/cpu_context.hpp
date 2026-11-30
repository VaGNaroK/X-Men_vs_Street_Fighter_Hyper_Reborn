#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"

#include <array>
#include <functional>
#include <unordered_map>

namespace xmvsf::m68k {

enum class OpSize : u8 {
    Byte = 1,
    Word = 2,
    Long = 4,
};

/// Motorola 68000 SR/CCR flag bit masks.
namespace sr_bits {
inline constexpr u16 kCarry      = 0x0001u;
inline constexpr u16 kOverflow   = 0x0002u;
inline constexpr u16 kZero       = 0x0004u;
inline constexpr u16 kNegative   = 0x0008u;
inline constexpr u16 kExtend     = 0x0010u;
inline constexpr u16 kCcrMask    = 0x001Fu;
inline constexpr u16 kIplMask    = 0x0700u;
inline constexpr u16 kSupervisor = 0x2000u;
inline constexpr u16 kTrace      = 0x8000u;
inline constexpr u16 kValidMask  = 0xA71Fu;
} // namespace sr_bits

struct M68kContext;
using RecompFn = void (*)(M68kContext&);

/// Runtime CPU state and exact Motorola 68000 ALU/CCR/MMIO helpers used by recompiled C++20 code.
struct M68kContext {
    std::array<u32, 8> d{};
    std::array<u32, 8> a{};
    u32 usp = 0;
    u32 ssp = 0;
    u32 pc  = 0;
    u16 sr  = 0x2700u;
    u64 cycles = 0;
    u64 cycle_limit = ~0ull;
    u8 pending_irq_mask = 0;
    u8 mvc2_assist_shield_mask = 0;  ///< Bit 0 = P1 Assist/Hyper active, Bit 1 = P2 Assist/Hyper active (shields partner slot from sub_011C40)
    u8 mvc2_team_hyper_p2_mask = 0;  ///< Bit 0 = P1 Partner 2 (0xFE0000) active, Bit 1 = P2 Partner 2 (0xFE0400) active
    bool mvc2_in_p2_hook = false;    ///< Non-reentrant guard for virtual Partner 2 tick/draw pass
    bool stopped = false;
    bool yield_requested = false;

    // Telemetry counters for hybrid native C++20 execution
    u64 native_calls = 0;
    u64 fallback_calls = 0;

    hal::MemoryBus* bus = nullptr;
    const std::unordered_map<u32, RecompFn>* dispatch_table = nullptr;
    std::function<void(M68kContext&, u32)> on_unmapped_target;
    std::function<void(M68kContext&)> on_cycle_budget;

    void reset(hal::MemoryBus& memory_bus) noexcept;

    // Register sized accessors (preserving unmodified upper bits on Byte/Word writes)
    [[nodiscard]] u32 read_d(int reg, OpSize sz) const noexcept;
    void write_d(int reg, OpSize sz, u32 val) noexcept;
    void write_a(int reg, OpSize sz, u32 val) noexcept;

    // Status Register / CCR management (handles USP <-> SSP swap on S-bit change)
    void set_sr(u16 val) noexcept;
    void set_ccr(u8 val) noexcept {
        sr = static_cast<u16>((sr & ~sr_bits::kCcrMask) | (val & sr_bits::kCcrMask));
    }
    [[nodiscard]] u8 ccr() const noexcept { return static_cast<u8>(sr & sr_bits::kCcrMask); }
    [[nodiscard]] bool flag_c() const noexcept { return (sr & sr_bits::kCarry) != 0; }
    [[nodiscard]] bool flag_v() const noexcept { return (sr & sr_bits::kOverflow) != 0; }
    [[nodiscard]] bool flag_z() const noexcept { return (sr & sr_bits::kZero) != 0; }
    [[nodiscard]] bool flag_n() const noexcept { return (sr & sr_bits::kNegative) != 0; }
    [[nodiscard]] bool flag_x() const noexcept { return (sr & sr_bits::kExtend) != 0; }
    [[nodiscard]] bool supervisor() const noexcept { return (sr & sr_bits::kSupervisor) != 0; }

    void set_flags(bool x, bool n, bool z, bool v, bool c) noexcept;
    void set_nz00(u32 val, OpSize sz) noexcept;

    /// Evaluates all 16 Motorola 68000 condition codes (0=T, 1=F, 2=HI..15=LE).
    [[nodiscard]] bool eval_cond(u8 cc) const noexcept;

    // Memory bus accessors (Data Space vs Program Space for CPS-2 PC-relative reads!)
    [[nodiscard]] u8  mem_r8(u32 addr) const noexcept  { return bus->read8(addr); }
    [[nodiscard]] u16 mem_r16(u32 addr) const noexcept { return bus->read16(addr); }
    [[nodiscard]] u32 mem_r32(u32 addr) const noexcept { return bus->read32(addr); }
    [[nodiscard]] u32 mem_read(u32 addr, OpSize sz) const noexcept;
    [[nodiscard]] u32 prog_read(u32 addr, OpSize sz) const noexcept;

    void mem_w8(u32 addr, u8 v) noexcept   { bus->write8(addr, v); }
    void mem_w16(u32 addr, u16 v) noexcept { bus->write16(addr, v); }
    void mem_w32(u32 addr, u32 v) noexcept { bus->write32(addr, v); }
    void mem_write(u32 addr, OpSize sz, u32 val) noexcept;

    // Stack helpers (A7)
    void push16(u16 v) noexcept;
    void push32(u32 v) noexcept;
    [[nodiscard]] u16 pop16() noexcept;
    [[nodiscard]] u32 pop32() noexcept;

    // Effective address post-increment / pre-decrement (handles A7 byte alignment = 2!)
    [[nodiscard]] u32 ea_postinc(int reg, OpSize sz) noexcept;
    [[nodiscard]] u32 ea_predec(int reg, OpSize sz) noexcept;

    // Exact M68k ALU operations with CCR updates
    [[nodiscard]] u32 add_op(u32 dst, u32 src, OpSize sz, bool update_x = true) noexcept;
    [[nodiscard]] u32 addx_op(u32 dst, u32 src, OpSize sz) noexcept;
    [[nodiscard]] u32 sub_op(u32 dst, u32 src, OpSize sz, bool update_x = true) noexcept;
    [[nodiscard]] u32 subx_op(u32 dst, u32 src, OpSize sz) noexcept;
    void cmp_op(u32 dst, u32 src, OpSize sz) noexcept;
    [[nodiscard]] u32 neg_op(u32 dst, OpSize sz) noexcept;
    [[nodiscard]] u32 negx_op(u32 dst, OpSize sz) noexcept;
    [[nodiscard]] u32 not_op(u32 dst, OpSize sz) noexcept;
    [[nodiscard]] u32 and_op(u32 dst, u32 src, OpSize sz) noexcept;
    [[nodiscard]] u32 or_op(u32 dst, u32 src, OpSize sz) noexcept;
    [[nodiscard]] u32 eor_op(u32 dst, u32 src, OpSize sz) noexcept;
    [[nodiscard]] u32 mulu_op(u16 dst, u16 src) noexcept;
    [[nodiscard]] u32 muls_op(i16 dst, i16 src) noexcept;
    [[nodiscard]] u32 divu_op(u32 dst, u16 src) noexcept;
    [[nodiscard]] u32 divs_op(i32 dst, i16 src) noexcept;
    [[nodiscard]] u8  abcd_op(u8 dst, u8 src) noexcept;
    [[nodiscard]] u8  sbcd_op(u8 dst, u8 src) noexcept;
    [[nodiscard]] u8  nbcd_op(u8 dst) noexcept;

    // Exact M68k shift & rotate operations
    [[nodiscard]] u32 asl_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 asr_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 lsl_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 lsr_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 rol_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 ror_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 roxl_op(u32 val, u32 count, OpSize sz) noexcept;
    [[nodiscard]] u32 roxr_op(u32 val, u32 count, OpSize sz) noexcept;

    // Bit manipulation
    void btst_op(u32 val, u32 bit_num, bool is_reg) noexcept;
    [[nodiscard]] u32 bchg_op(u32 val, u32 bit_num, bool is_reg) noexcept;
    [[nodiscard]] u32 bclr_op(u32 val, u32 bit_num, bool is_reg) noexcept;
    [[nodiscard]] u32 bset_op(u32 val, u32 bit_num, bool is_reg) noexcept;

    // Control flow, cooperative frame yield, & exceptions
    void rts() noexcept {
        pc = pop32();
        if (pc == 0x00BE8Cu && mvc2_assist_shield_mask != 0u) [[unlikely]] {
            if ((mvc2_assist_shield_mask & 1u) != 0u) bus->write8(0xFF4800u, 1u);
            if ((mvc2_assist_shield_mask & 2u) != 0u) bus->write8(0xFF4C00u, 1u);
        }
    }
    /// Runs the virtual Partner 2 tick (is_draw=false) or sprite draw (is_draw=true).
    /// Called explicitly by the runtime once per frame: the old address-based hooks
    /// (push32 0x00BFA8 / rts 0x01EB50) were never reached during live combat.
    void run_mvc2_partner2_pass(bool is_draw) noexcept;
    void rte() noexcept { const u16 new_sr = pop16(); pc = pop32(); set_sr(new_sr); }
    void rtr() noexcept { set_ccr(static_cast<u8>(pop16() & 0xFFu)); pc = pop32(); }
    void trap_exception(u32 vector_num, u32 next_pc) noexcept;
    void assert_irq(u8 level) noexcept;
    void service_pending_irq(u32 resume_pc);
    void check_budget(u32 cur_pc, u32 add_cycles);
    void exec_stop(u16 new_sr, u32 next_pc);
    void dispatch_indirect(u32 target_pc);
};

} // namespace xmvsf::m68k
