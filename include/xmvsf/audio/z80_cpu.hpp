#pragma once

#include "xmvsf/core/types.hpp"

#include <functional>

namespace xmvsf::audio {

/// Zilog Z80 CPU flag bit masks (register F).
namespace z80_flag {
inline constexpr u8 kC  = 0x01u; // Carry
inline constexpr u8 kN  = 0x02u; // Subtract
inline constexpr u8 kPV = 0x04u; // Parity / Overflow
inline constexpr u8 kH  = 0x10u; // Half-Carry
inline constexpr u8 kZ  = 0x40u; // Zero
inline constexpr u8 kS  = 0x80u; // Sign
} // namespace z80_flag

/// Self-contained Zilog Z80 CPU core for the Capcom CPS-2 audio subsystem (8 MHz).
/// Supports standard, CB, ED, DD (IX), FD (IY), and DDCB/FDCB instruction sets + IM 1 interrupts.
class Z80Cpu {
public:
    using MemReadFn  = std::function<u8(u16 addr)>;
    using MemWriteFn = std::function<void(u16 addr, u8 val)>;
    using IoReadFn   = std::function<u8(u16 port)>;
    using IoWriteFn  = std::function<void(u16 port, u8 val)>;

    u8 a = 0, f = 0;
    u8 b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    u8 a2 = 0, f2 = 0, b2 = 0, c2 = 0, d2 = 0, e2 = 0, h2 = 0, l2 = 0;
    u16 ix = 0, iy = 0, sp = 0xFFFFu, pc = 0;
    u8 i_reg = 0, r_reg = 0;
    u8 im = 0;
    bool iff1 = false, iff2 = false;
    bool halted = false;
    bool ei_delay = false;
    u64 cycles = 0;

    MemReadFn  mem_read;
    MemWriteFn mem_write;
    IoReadFn   io_read;
    IoWriteFn  io_write;

    void reset() noexcept;

    /// Executes one Z80 instruction and returns T-states consumed.
    u32 step();

    /// Triggers a maskable INT (IM 0/1/2). Returns true if accepted.
    bool trigger_irq(u8 vector = 0xFFu);

    /// Triggers a non-maskable NMI (jumps to 0x0066).
    void trigger_nmi();

    [[nodiscard]] u16 af() const noexcept { return static_cast<u16>((u16(a) << 8) | f); }
    [[nodiscard]] u16 bc() const noexcept { return static_cast<u16>((u16(b) << 8) | c); }
    [[nodiscard]] u16 de() const noexcept { return static_cast<u16>((u16(d) << 8) | e); }
    [[nodiscard]] u16 hl() const noexcept { return static_cast<u16>((u16(h) << 8) | l); }

    void set_af(u16 v) noexcept { a = static_cast<u8>(v >> 8); f = static_cast<u8>(v & 0xFFu); }
    void set_bc(u16 v) noexcept { b = static_cast<u8>(v >> 8); c = static_cast<u8>(v & 0xFFu); }
    void set_de(u16 v) noexcept { d = static_cast<u8>(v >> 8); e = static_cast<u8>(v & 0xFFu); }
    void set_hl(u16 v) noexcept { h = static_cast<u8>(v >> 8); l = static_cast<u8>(v & 0xFFu); }

private:
    u8  r8(u16 addr) const { return mem_read ? mem_read(addr) : 0xFFu; }
    void w8(u16 addr, u8 v) const { if (mem_write) mem_write(addr, v); }
    u16 r16(u16 addr) const { return static_cast<u16>(r8(addr) | (u16(r8(static_cast<u16>(addr + 1u))) << 8)); }
    void w16(u16 addr, u16 v) const {
        w8(addr, static_cast<u8>(v & 0xFFu));
        w8(static_cast<u16>(addr + 1u), static_cast<u8>(v >> 8));
    }

    u8  fetch8() { return r8(pc++); }
    u16 fetch16() { const u8 lo = fetch8(); const u8 hi = fetch8(); return static_cast<u16>(lo | (u16(hi) << 8)); }

    void push16(u16 v) { sp = static_cast<u16>(sp - 2u); w16(sp, v); }
    u16  pop16() { const u16 v = r16(sp); sp = static_cast<u16>(sp + 2u); return v; }

    u8  get_reg8(int idx, u16 hl_addr) const;
    void set_reg8(int idx, u8 val, u16 hl_addr);
    bool eval_cc(int cc) const noexcept;

    u8  inc8(u8 v) noexcept;
    u8  dec8(u8 v) noexcept;
    void add8(u8 v, bool with_carry) noexcept;
    void sub8(u8 v, bool with_carry, bool store_a) noexcept;
    void and8(u8 v) noexcept;
    void xor8(u8 v) noexcept;
    void or8(u8 v) noexcept;
    u16 add16(u16 lhs, u16 rhs) noexcept;
    void adc16_hl(u16 rhs) noexcept;
    void sbc16_hl(u16 rhs) noexcept;
    void daa() noexcept;

    u8 exec_cb_alu(int op, u8 val) noexcept;
    u32 exec_cb();
    u32 exec_ed();
    u32 exec_indexed(u16& idx_reg);
};

} // namespace xmvsf::audio
