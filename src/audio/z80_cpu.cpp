#include "xmvsf/audio/z80_cpu.hpp"

#include <array>
#include <utility>

namespace xmvsf::audio {

namespace {

constexpr std::array<u8, 256> kSzpTable = []() {
    std::array<u8, 256> t{};
    for (u32 i = 0; i < 256u; ++i) {
        u8 fl = 0;
        if (i == 0u) fl |= z80_flag::kZ;
        if (i & 0x80u) fl |= z80_flag::kS;
        u32 bits = 0;
        for (int b = 0; b < 8; ++b) bits += (i >> b) & 1u;
        if ((bits & 1u) == 0u) fl |= z80_flag::kPV;
        t[i] = fl;
    }
    return t;
}();

} // namespace

void Z80Cpu::reset() noexcept {
    a = f = b = c = d = e = h = l = 0;
    a2 = f2 = b2 = c2 = d2 = e2 = h2 = l2 = 0;
    ix = iy = 0;
    sp = 0xFFFFu;
    pc = 0;
    i_reg = r_reg = 0;
    im = 0;
    iff1 = iff2 = false;
    halted = false;
    ei_delay = false;
    cycles = 0;
}

bool Z80Cpu::eval_cc(int cc) const noexcept {
    switch (cc & 7) {
        case 0: return (f & z80_flag::kZ) == 0;  // NZ
        case 1: return (f & z80_flag::kZ) != 0;  // Z
        case 2: return (f & z80_flag::kC) == 0;  // NC
        case 3: return (f & z80_flag::kC) != 0;  // C
        case 4: return (f & z80_flag::kPV) == 0; // PO
        case 5: return (f & z80_flag::kPV) != 0; // PE
        case 6: return (f & z80_flag::kS) == 0;  // P
        case 7: return (f & z80_flag::kS) != 0;  // M
    }
    return false;
}

u8 Z80Cpu::get_reg8(int idx, u16 hl_addr) const {
    switch (idx & 7) {
        case 0: return b;
        case 1: return c;
        case 2: return d;
        case 3: return e;
        case 4: return h;
        case 5: return l;
        case 6: return r8(hl_addr);
        case 7: return a;
    }
    return 0;
}

void Z80Cpu::set_reg8(int idx, u8 val, u16 hl_addr) {
    switch (idx & 7) {
        case 0: b = val; break;
        case 1: c = val; break;
        case 2: d = val; break;
        case 3: e = val; break;
        case 4: h = val; break;
        case 5: l = val; break;
        case 6: w8(hl_addr, val); break;
        case 7: a = val; break;
    }
}

u8 Z80Cpu::inc8(u8 v) noexcept {
    const u8 r = static_cast<u8>(v + 1u);
    u8 fl = (f & z80_flag::kC);
    if (r == 0) fl |= z80_flag::kZ;
    if (r & 0x80u) fl |= z80_flag::kS;
    if ((v & 0x0Fu) == 0x0Fu) fl |= z80_flag::kH;
    if (v == 0x7Fu) fl |= z80_flag::kPV;
    f = fl;
    return r;
}

u8 Z80Cpu::dec8(u8 v) noexcept {
    const u8 r = static_cast<u8>(v - 1u);
    u8 fl = static_cast<u8>((f & z80_flag::kC) | z80_flag::kN);
    if (r == 0) fl |= z80_flag::kZ;
    if (r & 0x80u) fl |= z80_flag::kS;
    if ((v & 0x0Fu) == 0x00u) fl |= z80_flag::kH;
    if (v == 0x80u) fl |= z80_flag::kPV;
    f = fl;
    return r;
}

void Z80Cpu::add8(u8 v, bool with_carry) noexcept {
    const u32 cin = (with_carry && (f & z80_flag::kC)) ? 1u : 0u;
    const u32 sum = u32(a) + u32(v) + cin;
    const u8 res = static_cast<u8>(sum & 0xFFu);
    u8 fl = 0;
    if (res == 0) fl |= z80_flag::kZ;
    if (res & 0x80u) fl |= z80_flag::kS;
    if (sum > 0xFFu) fl |= z80_flag::kC;
    if (((a & 0x0Fu) + (v & 0x0Fu) + cin) > 0x0Fu) fl |= z80_flag::kH;
    if ((~(a ^ v) & (a ^ res) & 0x80u) != 0) fl |= z80_flag::kPV;
    a = res;
    f = fl;
}

void Z80Cpu::sub8(u8 v, bool with_carry, bool store_a) noexcept {
    const u32 cin = (with_carry && (f & z80_flag::kC)) ? 1u : 0u;
    const i32 diff = i32(a) - i32(v) - i32(cin);
    const u8 res = static_cast<u8>(diff & 0xFF);
    u8 fl = z80_flag::kN;
    if (res == 0) fl |= z80_flag::kZ;
    if (res & 0x80u) fl |= z80_flag::kS;
    if (diff < 0) fl |= z80_flag::kC;
    if ((i32(a & 0x0Fu) - i32(v & 0x0Fu) - i32(cin)) < 0) fl |= z80_flag::kH;
    if (((a ^ v) & (a ^ res) & 0x80u) != 0) fl |= z80_flag::kPV;
    if (store_a) a = res;
    f = fl;
}

void Z80Cpu::and8(u8 v) noexcept {
    a &= v;
    f = static_cast<u8>(kSzpTable[a] | z80_flag::kH);
}

void Z80Cpu::xor8(u8 v) noexcept {
    a ^= v;
    f = kSzpTable[a];
}

void Z80Cpu::or8(u8 v) noexcept {
    a |= v;
    f = kSzpTable[a];
}

u16 Z80Cpu::add16(u16 lhs, u16 rhs) noexcept {
    const u32 sum = u32(lhs) + u32(rhs);
    u8 fl = static_cast<u8>(f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV));
    if (sum > 0xFFFFu) fl |= z80_flag::kC;
    if (((lhs & 0x0FFFu) + (rhs & 0x0FFFu)) > 0x0FFFu) fl |= z80_flag::kH;
    f = fl;
    return static_cast<u16>(sum & 0xFFFFu);
}

void Z80Cpu::adc16_hl(u16 rhs) noexcept {
    const u16 lhs = hl();
    const u32 cin = (f & z80_flag::kC) ? 1u : 0u;
    const u32 sum = u32(lhs) + u32(rhs) + cin;
    const u16 res = static_cast<u16>(sum & 0xFFFFu);
    u8 fl = 0;
    if (res == 0) fl |= z80_flag::kZ;
    if (res & 0x8000u) fl |= z80_flag::kS;
    if (sum > 0xFFFFu) fl |= z80_flag::kC;
    if (((lhs & 0x0FFFu) + (rhs & 0x0FFFu) + cin) > 0x0FFFu) fl |= z80_flag::kH;
    if ((~(lhs ^ rhs) & (lhs ^ res) & 0x8000u) != 0) fl |= z80_flag::kPV;
    set_hl(res);
    f = fl;
}

void Z80Cpu::sbc16_hl(u16 rhs) noexcept {
    const u16 lhs = hl();
    const u32 cin = (f & z80_flag::kC) ? 1u : 0u;
    const i32 diff = i32(lhs) - i32(rhs) - i32(cin);
    const u16 res = static_cast<u16>(diff & 0xFFFF);
    u8 fl = z80_flag::kN;
    if (res == 0) fl |= z80_flag::kZ;
    if (res & 0x8000u) fl |= z80_flag::kS;
    if (diff < 0) fl |= z80_flag::kC;
    if ((i32(lhs & 0x0FFFu) - i32(rhs & 0x0FFFu) - i32(cin)) < 0) fl |= z80_flag::kH;
    if (((lhs ^ rhs) & (lhs ^ res) & 0x8000u) != 0) fl |= z80_flag::kPV;
    set_hl(res);
    f = fl;
}

void Z80Cpu::daa() noexcept {
    u8 corr = 0;
    bool carry = (f & z80_flag::kC) != 0;
    const bool neg = (f & z80_flag::kN) != 0;
    const bool half = (f & z80_flag::kH) != 0;
    if (half || (!neg && (a & 0x0Fu) > 9u)) corr |= 0x06u;
    if (carry || a > 0x99u) {
        corr |= 0x60u;
        carry = true;
    }
    const u8 old_a = a;
    a = neg ? static_cast<u8>(a - corr) : static_cast<u8>(a + corr);
    u8 fl = static_cast<u8>(kSzpTable[a] | (neg ? z80_flag::kN : 0u));
    if (carry) fl |= z80_flag::kC;
    if (((old_a ^ a) & 0x10u) != 0) fl |= z80_flag::kH;
    f = fl;
}

u8 Z80Cpu::exec_cb_alu(int op, u8 val) noexcept {
    const u8 cin = (f & z80_flag::kC) ? 1u : 0u;
    u8 res = val;
    u8 c_out = 0;
    switch (op & 7) {
        case 0: // RLC
            c_out = (val >> 7) & 1u;
            res = static_cast<u8>((val << 1) | c_out);
            break;
        case 1: // RRC
            c_out = val & 1u;
            res = static_cast<u8>((val >> 1) | (c_out << 7));
            break;
        case 2: // RL
            c_out = (val >> 7) & 1u;
            res = static_cast<u8>((val << 1) | cin);
            break;
        case 3: // RR
            c_out = val & 1u;
            res = static_cast<u8>((val >> 1) | (cin << 7));
            break;
        case 4: // SLA
            c_out = (val >> 7) & 1u;
            res = static_cast<u8>(val << 1);
            break;
        case 5: // SRA
            c_out = val & 1u;
            res = static_cast<u8>((val >> 1) | (val & 0x80u));
            break;
        case 6: // SLL (undocumented)
            c_out = (val >> 7) & 1u;
            res = static_cast<u8>((val << 1) | 1u);
            break;
        case 7: // SRL
            c_out = val & 1u;
            res = static_cast<u8>(val >> 1);
            break;
    }
    f = static_cast<u8>(kSzpTable[res] | c_out);
    return res;
}

u32 Z80Cpu::exec_cb() {
    const u8 op = fetch8();
    const int grp = (op >> 6) & 3;
    const int y   = (op >> 3) & 7;
    const int r   = op & 7;
    const u16 addr = hl();
    const u8 val = get_reg8(r, addr);

    if (grp == 0) {
        set_reg8(r, exec_cb_alu(y, val), addr);
        return (r == 6) ? 15u : 8u;
    } else if (grp == 1) {
        // BIT y, r
        const bool zero = ((val >> y) & 1u) == 0;
        u8 fl = static_cast<u8>((f & z80_flag::kC) | z80_flag::kH);
        if (zero) fl |= static_cast<u8>(z80_flag::kZ | z80_flag::kPV);
        if (y == 7 && !zero) fl |= z80_flag::kS;
        f = fl;
        return (r == 6) ? 12u : 8u;
    } else if (grp == 2) {
        // RES y, r
        set_reg8(r, static_cast<u8>(val & ~(1u << y)), addr);
        return (r == 6) ? 15u : 8u;
    } else {
        // SET y, r
        set_reg8(r, static_cast<u8>(val | (1u << y)), addr);
        return (r == 6) ? 15u : 8u;
    }
}

u32 Z80Cpu::exec_ed() {
    const u8 op = fetch8();
    switch (op) {
        // IM 0/1/2
        case 0x46: case 0x4E: case 0x66: case 0x6E: im = 0; return 8u;
        case 0x56: case 0x76: im = 1; return 8u;
        case 0x5E: case 0x7E: im = 2; return 8u;

        // NEG
        case 0x44: case 0x4C: case 0x54: case 0x5C:
        case 0x64: case 0x6C: case 0x74: case 0x7C: {
            const u8 tmp = a;
            a = 0;
            sub8(tmp, false, true);
            return 8u;
        }

        // RETN / RETI
        case 0x45: case 0x55: case 0x65: case 0x75:
        case 0x5D: case 0x6D: case 0x7D:
            iff1 = iff2;
            pc = pop16();
            return 14u;
        case 0x4D:
            pc = pop16();
            return 14u;

        // LD I/R, A & LD A, I/R
        case 0x47: i_reg = a; return 9u;
        case 0x4F: r_reg = a; return 9u;
        case 0x57:
            a = i_reg;
            f = static_cast<u8>((f & z80_flag::kC) | (a == 0 ? z80_flag::kZ : 0u) |
                                (a & 0x80u ? z80_flag::kS : 0u) | (iff2 ? z80_flag::kPV : 0u));
            return 9u;
        case 0x5F:
            a = r_reg;
            f = static_cast<u8>((f & z80_flag::kC) | (a == 0 ? z80_flag::kZ : 0u) |
                                (a & 0x80u ? z80_flag::kS : 0u) | (iff2 ? z80_flag::kPV : 0u));
            return 9u;

        // RRD / RLD
        case 0x67: {
            const u8 m = r8(hl());
            w8(hl(), static_cast<u8>((m >> 4) | ((a & 0x0Fu) << 4)));
            a = static_cast<u8>((a & 0xF0u) | (m & 0x0Fu));
            f = static_cast<u8>((f & z80_flag::kC) | kSzpTable[a]);
            return 18u;
        }
        case 0x6F: {
            const u8 m = r8(hl());
            w8(hl(), static_cast<u8>((m << 4) | (a & 0x0Fu)));
            a = static_cast<u8>((a & 0xF0u) | (m >> 4));
            f = static_cast<u8>((f & z80_flag::kC) | kSzpTable[a]);
            return 18u;
        }

        // SBC/ADC HL, rr
        case 0x42: sbc16_hl(bc()); return 15u;
        case 0x52: sbc16_hl(de()); return 15u;
        case 0x62: sbc16_hl(hl()); return 15u;
        case 0x72: sbc16_hl(sp);   return 15u;
        case 0x4A: adc16_hl(bc()); return 15u;
        case 0x5A: adc16_hl(de()); return 15u;
        case 0x6A: adc16_hl(hl()); return 15u;
        case 0x7A: adc16_hl(sp);   return 15u;

        // LD (nn), rr & LD rr, (nn)
        case 0x43: w16(fetch16(), bc()); return 20u;
        case 0x53: w16(fetch16(), de()); return 20u;
        case 0x63: w16(fetch16(), hl()); return 20u;
        case 0x73: w16(fetch16(), sp);   return 20u;
        case 0x4B: set_bc(r16(fetch16())); return 20u;
        case 0x5B: set_de(r16(fetch16())); return 20u;
        case 0x6B: set_hl(r16(fetch16())); return 20u;
        case 0x7B: sp = r16(fetch16());    return 20u;

        // Block transfer: LDI, LDD, LDIR, LDDR
        case 0xA0: case 0xA8: case 0xB0: case 0xB8: {
            const bool dec = (op & 0x08u) != 0;
            const bool rep = (op & 0x10u) != 0;
            w8(de(), r8(hl()));
            set_hl(static_cast<u16>(hl() + (dec ? -1 : 1)));
            set_de(static_cast<u16>(de() + (dec ? -1 : 1)));
            set_bc(static_cast<u16>(bc() - 1u));
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kC)) |
                                (bc() != 0 ? z80_flag::kPV : 0u));
            if (rep && bc() != 0) {
                pc = static_cast<u16>(pc - 2u);
                return 21u;
            }
            return 16u;
        }

        // Block compare: CPI, CPD, CPIR, CPDR
        case 0xA1: case 0xA9: case 0xB1: case 0xB9: {
            const bool dec = (op & 0x08u) != 0;
            const bool rep = (op & 0x10u) != 0;
            const u8 m = r8(hl());
            const u8 res = static_cast<u8>(a - m);
            set_hl(static_cast<u16>(hl() + (dec ? -1 : 1)));
            set_bc(static_cast<u16>(bc() - 1u));
            u8 fl = static_cast<u8>((f & z80_flag::kC) | z80_flag::kN);
            if (res == 0) fl |= z80_flag::kZ;
            if (res & 0x80u) fl |= z80_flag::kS;
            if ((a & 0x0Fu) < (m & 0x0Fu)) fl |= z80_flag::kH;
            if (bc() != 0) fl |= z80_flag::kPV;
            f = fl;
            if (rep && bc() != 0 && res != 0) {
                pc = static_cast<u16>(pc - 2u);
                return 21u;
            }
            return 16u;
        }

        // IN r, (C) / OUT (C), r
        case 0x40: case 0x48: case 0x50: case 0x58:
        case 0x60: case 0x68: case 0x70: case 0x78: {
            const u8 v = io_read ? io_read(bc()) : 0xFFu;
            const int r = (op >> 3) & 7;
            if (r != 6) set_reg8(r, v, hl());
            f = static_cast<u8>((f & z80_flag::kC) | kSzpTable[v]);
            return 12u;
        }
        case 0x41: case 0x49: case 0x51: case 0x59:
        case 0x61: case 0x69: case 0x71: case 0x79: {
            const int r = (op >> 3) & 7;
            const u8 v = (r == 6) ? 0u : get_reg8(r, hl());
            if (io_write) io_write(bc(), v);
            return 12u;
        }

        default:
            return 8u;
    }
}

u32 Z80Cpu::exec_indexed(u16& idx_reg) {
    const u8 op = fetch8();
    auto idx_disp = [&]() -> u16 {
        const i8 d8 = static_cast<i8>(fetch8());
        return static_cast<u16>(idx_reg + static_cast<u16>(static_cast<i16>(d8)));
    };
    auto set_ixh = [&](u8 v) { idx_reg = static_cast<u16>((idx_reg & 0x00FFu) | (u16(v) << 8)); };
    auto set_ixl = [&](u8 v) { idx_reg = static_cast<u16>((idx_reg & 0xFF00u) | v); };
    auto ixh = [&]() -> u8 { return static_cast<u8>(idx_reg >> 8); };
    auto ixl = [&]() -> u8 { return static_cast<u8>(idx_reg & 0xFFu); };

    if (op == 0xCB) {
        const u16 addr = idx_disp();
        const u8 cb_op = fetch8();
        const int grp = (cb_op >> 6) & 3;
        const int y   = (cb_op >> 3) & 7;
        const int r   = cb_op & 7;
        const u8 val = r8(addr);
        if (grp == 0) {
            const u8 res = exec_cb_alu(y, val);
            w8(addr, res);
            if (r != 6) set_reg8(r, res, addr);
            return 23u;
        } else if (grp == 1) {
            const bool zero = ((val >> y) & 1u) == 0;
            u8 fl = static_cast<u8>((f & z80_flag::kC) | z80_flag::kH);
            if (zero) fl |= static_cast<u8>(z80_flag::kZ | z80_flag::kPV);
            if (y == 7 && !zero) fl |= z80_flag::kS;
            f = fl;
            return 20u;
        } else if (grp == 2) {
            const u8 res = static_cast<u8>(val & ~(1u << y));
            w8(addr, res);
            if (r != 6) set_reg8(r, res, addr);
            return 23u;
        } else {
            const u8 res = static_cast<u8>(val | (1u << y));
            w8(addr, res);
            if (r != 6) set_reg8(r, res, addr);
            return 23u;
        }
    }

    switch (op) {
        case 0x09: idx_reg = add16(idx_reg, bc()); return 15u;
        case 0x19: idx_reg = add16(idx_reg, de()); return 15u;
        case 0x29: idx_reg = add16(idx_reg, idx_reg); return 15u;
        case 0x39: idx_reg = add16(idx_reg, sp); return 15u;
        case 0x21: idx_reg = fetch16(); return 14u;
        case 0x22: w16(fetch16(), idx_reg); return 20u;
        case 0x2A: idx_reg = r16(fetch16()); return 20u;
        case 0x23: idx_reg = static_cast<u16>(idx_reg + 1u); return 10u;
        case 0x2B: idx_reg = static_cast<u16>(idx_reg - 1u); return 10u;
        case 0x24: set_ixh(inc8(ixh())); return 8u;
        case 0x25: set_ixh(dec8(ixh())); return 8u;
        case 0x26: set_ixh(fetch8()); return 11u;
        case 0x2C: set_ixl(inc8(ixl())); return 8u;
        case 0x2D: set_ixl(dec8(ixl())); return 8u;
        case 0x2E: set_ixl(fetch8()); return 11u;
        case 0x34: { const u16 a0 = idx_disp(); w8(a0, inc8(r8(a0))); return 23u; }
        case 0x35: { const u16 a0 = idx_disp(); w8(a0, dec8(r8(a0))); return 23u; }
        case 0x36: { const u16 a0 = idx_disp(); w8(a0, fetch8()); return 19u; }
        case 0xE1: idx_reg = pop16(); return 14u;
        case 0xE3: { const u16 v = r16(sp); w16(sp, idx_reg); idx_reg = v; return 23u; }
        case 0xE5: push16(idx_reg); return 15u;
        case 0xE9: pc = idx_reg; return 8u;
        case 0xF9: sp = idx_reg; return 10u;
        default: break;
    }

    // LD r, (IX+d) / LD (IX+d), r / undocumented IXH/IXL ops
    if (op >= 0x40 && op <= 0x7F && op != 0x76) {
        const int dst = (op >> 3) & 7;
        const int src = op & 7;
        if (dst == 6) {
            const u16 a0 = idx_disp();
            w8(a0, get_reg8(src, hl()));
            return 19u;
        }
        if (src == 6) {
            const u16 a0 = idx_disp();
            set_reg8(dst, r8(a0), hl());
            return 19u;
        }
        // Undocumented IXH/IXL register moves
        auto rd_ix = [&](int idx) -> u8 {
            if (idx == 4) return ixh();
            if (idx == 5) return ixl();
            return get_reg8(idx, hl());
        };
        const u8 v = rd_ix(src);
        if (dst == 4) set_ixh(v);
        else if (dst == 5) set_ixl(v);
        else set_reg8(dst, v, hl());
        return 8u;
    }

    // ALU A, (IX+d) or IXH/IXL
    if (op >= 0x80 && op <= 0xBF) {
        const int alu = (op >> 3) & 7;
        const int src = op & 7;
        u8 v = 0;
        u32 cyc = 8u;
        if (src == 6) { v = r8(idx_disp()); cyc = 19u; }
        else if (src == 4) v = ixh();
        else if (src == 5) v = ixl();
        else v = get_reg8(src, hl());

        switch (alu) {
            case 0: add8(v, false); break;
            case 1: add8(v, true);  break;
            case 2: sub8(v, false, true);  break;
            case 3: sub8(v, true,  true);  break;
            case 4: and8(v); break;
            case 5: xor8(v); break;
            case 6: or8(v);  break;
            case 7: sub8(v, false, false); break;
        }
        return cyc;
    }

    // Fallback for unprefixed opcode after redundant DD/FD
    pc = static_cast<u16>(pc - 1u);
    return 4u;
}

bool Z80Cpu::trigger_irq(u8 vector) {
    if (!iff1 || ei_delay) return false;
    halted = false;
    iff1 = iff2 = false;
    push16(pc);
    if (im == 2) {
        const u16 tbl = static_cast<u16>((u16(i_reg) << 8) | vector);
        pc = r16(tbl);
        cycles += 19u;
    } else {
        // IM 1 (standard on Capcom CPS-2!) and IM 0 RST 38h
        pc = 0x0038u;
        cycles += 13u;
    }
    return true;
}

void Z80Cpu::trigger_nmi() {
    halted = false;
    iff2 = iff1;
    iff1 = false;
    push16(pc);
    pc = 0x0066u;
    cycles += 11u;
}

u32 Z80Cpu::step() {
    ei_delay = false;
    if (halted) {
        cycles += 4u;
        return 4u;
    }

    r_reg = static_cast<u8>((r_reg & 0x80u) | ((r_reg + 1u) & 0x7Fu));
    const u8 op = fetch8();
    u32 cyc = 4u;

    // 8-bit LD r, r' (0x40..0x7F except 0x76 HALT)
    if (op >= 0x40 && op <= 0x7F) {
        if (op == 0x76) {
            halted = true;
            cyc = 4u;
        } else {
            const int dst = (op >> 3) & 7;
            const int src = op & 7;
            const u16 addr = hl();
            set_reg8(dst, get_reg8(src, addr), addr);
            cyc = (dst == 6 || src == 6) ? 7u : 4u;
        }
        cycles += cyc;
        return cyc;
    }

    // 8-bit ALU A, r (0x80..0xBF)
    if (op >= 0x80 && op <= 0xBF) {
        const int alu = (op >> 3) & 7;
        const int src = op & 7;
        const u8 v = get_reg8(src, hl());
        switch (alu) {
            case 0: add8(v, false); break;
            case 1: add8(v, true);  break;
            case 2: sub8(v, false, true);  break;
            case 3: sub8(v, true,  true);  break;
            case 4: and8(v); break;
            case 5: xor8(v); break;
            case 6: or8(v);  break;
            case 7: sub8(v, false, false); break;
        }
        cyc = (src == 6) ? 7u : 4u;
        cycles += cyc;
        return cyc;
    }

    switch (op) {
        case 0x00: cyc = 4u; break; // NOP
        case 0x01: set_bc(fetch16()); cyc = 10u; break;
        case 0x11: set_de(fetch16()); cyc = 10u; break;
        case 0x21: set_hl(fetch16()); cyc = 10u; break;
        case 0x31: sp = fetch16();    cyc = 10u; break;

        case 0x02: w8(bc(), a); cyc = 7u; break;
        case 0x12: w8(de(), a); cyc = 7u; break;
        case 0x22: w16(fetch16(), hl()); cyc = 16u; break;
        case 0x32: w8(fetch16(), a); cyc = 13u; break;

        case 0x0A: a = r8(bc()); cyc = 7u; break;
        case 0x1A: a = r8(de()); cyc = 7u; break;
        case 0x2A: set_hl(r16(fetch16())); cyc = 16u; break;
        case 0x3A: a = r8(fetch16()); cyc = 13u; break;

        case 0x03: set_bc(static_cast<u16>(bc() + 1u)); cyc = 6u; break;
        case 0x13: set_de(static_cast<u16>(de() + 1u)); cyc = 6u; break;
        case 0x23: set_hl(static_cast<u16>(hl() + 1u)); cyc = 6u; break;
        case 0x33: sp = static_cast<u16>(sp + 1u);      cyc = 6u; break;

        case 0x0B: set_bc(static_cast<u16>(bc() - 1u)); cyc = 6u; break;
        case 0x1B: set_de(static_cast<u16>(de() - 1u)); cyc = 6u; break;
        case 0x2B: set_hl(static_cast<u16>(hl() - 1u)); cyc = 6u; break;
        case 0x3B: sp = static_cast<u16>(sp - 1u);      cyc = 6u; break;

        case 0x09: set_hl(add16(hl(), bc())); cyc = 11u; break;
        case 0x19: set_hl(add16(hl(), de())); cyc = 11u; break;
        case 0x29: set_hl(add16(hl(), hl())); cyc = 11u; break;
        case 0x39: set_hl(add16(hl(), sp));   cyc = 11u; break;

        // INC r / DEC r / LD r, n
        case 0x04: case 0x0C: case 0x14: case 0x1C:
        case 0x24: case 0x2C: case 0x34: case 0x3C: {
            const int r = (op >> 3) & 7;
            const u16 addr = hl();
            set_reg8(r, inc8(get_reg8(r, addr)), addr);
            cyc = (r == 6) ? 11u : 4u;
            break;
        }
        case 0x05: case 0x0D: case 0x15: case 0x1D:
        case 0x25: case 0x2D: case 0x35: case 0x3D: {
            const int r = (op >> 3) & 7;
            const u16 addr = hl();
            set_reg8(r, dec8(get_reg8(r, addr)), addr);
            cyc = (r == 6) ? 11u : 4u;
            break;
        }
        case 0x06: case 0x0E: case 0x16: case 0x1E:
        case 0x26: case 0x2E: case 0x36: case 0x3E: {
            const int r = (op >> 3) & 7;
            set_reg8(r, fetch8(), hl());
            cyc = (r == 6) ? 10u : 7u;
            break;
        }

        // Accumulator rotates & flags
        case 0x07: { // RLCA
            const u8 c_out = (a >> 7) & 1u;
            a = static_cast<u8>((a << 1) | c_out);
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) | c_out);
            cyc = 4u;
            break;
        }
        case 0x0F: { // RRCA
            const u8 c_out = a & 1u;
            a = static_cast<u8>((a >> 1) | (c_out << 7));
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) | c_out);
            cyc = 4u;
            break;
        }
        case 0x17: { // RLA
            const u8 cin = f & 1u;
            const u8 c_out = (a >> 7) & 1u;
            a = static_cast<u8>((a << 1) | cin);
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) | c_out);
            cyc = 4u;
            break;
        }
        case 0x1F: { // RRA
            const u8 cin = f & 1u;
            const u8 c_out = a & 1u;
            a = static_cast<u8>((a >> 1) | (cin << 7));
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) | c_out);
            cyc = 4u;
            break;
        }
        case 0x27: daa(); cyc = 4u; break;
        case 0x2F: a = static_cast<u8>(~a); f |= static_cast<u8>(z80_flag::kH | z80_flag::kN); cyc = 4u; break;
        case 0x37: f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) | z80_flag::kC); cyc = 4u; break;
        case 0x3F: {
            const bool old_c = (f & z80_flag::kC) != 0;
            f = static_cast<u8>((f & (z80_flag::kS | z80_flag::kZ | z80_flag::kPV)) |
                                (old_c ? z80_flag::kH : z80_flag::kC));
            cyc = 4u;
            break;
        }

        // EX AF, AF' & DJNZ / JR
        case 0x08: std::swap(a, a2); std::swap(f, f2); cyc = 4u; break;
        case 0x10: {
            const i8 d8 = static_cast<i8>(fetch8());
            b = static_cast<u8>(b - 1u);
            if (b != 0) { pc = static_cast<u16>(pc + d8); cyc = 13u; }
            else cyc = 8u;
            break;
        }
        case 0x18: { const i8 d8 = static_cast<i8>(fetch8()); pc = static_cast<u16>(pc + d8); cyc = 12u; break; }
        case 0x20: case 0x28: case 0x30: case 0x38: {
            const i8 d8 = static_cast<i8>(fetch8());
            if (eval_cc((op >> 3) & 3)) { pc = static_cast<u16>(pc + d8); cyc = 12u; }
            else cyc = 7u;
            break;
        }

        // RET cc / RET / EXX / JP (HL) / LD SP, HL
        case 0xC0: case 0xC8: case 0xD0: case 0xD8:
        case 0xE0: case 0xE8: case 0xF0: case 0xF8:
            if (eval_cc((op >> 3) & 7)) { pc = pop16(); cyc = 11u; }
            else cyc = 5u;
            break;
        case 0xC9: pc = pop16(); cyc = 10u; break;
        case 0xD9:
            std::swap(b, b2); std::swap(c, c2);
            std::swap(d, d2); std::swap(e, e2);
            std::swap(h, h2); std::swap(l, l2);
            cyc = 4u;
            break;
        case 0xE9: pc = hl(); cyc = 4u; break;
        case 0xF9: sp = hl(); cyc = 6u; break;

        // POP / PUSH
        case 0xC1: set_bc(pop16()); cyc = 10u; break;
        case 0xD1: set_de(pop16()); cyc = 10u; break;
        case 0xE1: set_hl(pop16()); cyc = 10u; break;
        case 0xF1: set_af(pop16()); cyc = 10u; break;
        case 0xC5: push16(bc()); cyc = 11u; break;
        case 0xD5: push16(de()); cyc = 11u; break;
        case 0xE5: push16(hl()); cyc = 11u; break;
        case 0xF5: push16(af()); cyc = 11u; break;

        // JP cc, nn / JP nn / CALL cc, nn / CALL nn
        case 0xC2: case 0xCA: case 0xD2: case 0xDA:
        case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
            const u16 nn = fetch16();
            if (eval_cc((op >> 3) & 7)) pc = nn;
            cyc = 10u;
            break;
        }
        case 0xC3: pc = fetch16(); cyc = 10u; break;
        case 0xC4: case 0xCC: case 0xD4: case 0xDC:
        case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
            const u16 nn = fetch16();
            if (eval_cc((op >> 3) & 7)) { push16(pc); pc = nn; cyc = 17u; }
            else cyc = 10u;
            break;
        }
        case 0xCD: { const u16 nn = fetch16(); push16(pc); pc = nn; cyc = 17u; break; }

        // ALU A, n
        case 0xC6: add8(fetch8(), false); cyc = 7u; break;
        case 0xCE: add8(fetch8(), true);  cyc = 7u; break;
        case 0xD6: sub8(fetch8(), false, true);  cyc = 7u; break;
        case 0xDE: sub8(fetch8(), true,  true);  cyc = 7u; break;
        case 0xE6: and8(fetch8()); cyc = 7u; break;
        case 0xEE: xor8(fetch8()); cyc = 7u; break;
        case 0xF6: or8(fetch8());  cyc = 7u; break;
        case 0xFE: sub8(fetch8(), false, false); cyc = 7u; break;

        // RST p
        case 0xC7: case 0xCF: case 0xD7: case 0xDF:
        case 0xE7: case 0xEF: case 0xF7: case 0xFF:
            push16(pc);
            pc = static_cast<u16>(op & 0x38u);
            cyc = 11u;
            break;

        // IO / EX / DI / EI
        case 0xD3: { const u8 p = fetch8(); if (io_write) io_write(static_cast<u16>((u16(a) << 8) | p), a); cyc = 11u; break; }
        case 0xDB: { const u8 p = fetch8(); a = io_read ? io_read(static_cast<u16>((u16(a) << 8) | p)) : 0xFFu; cyc = 11u; break; }
        case 0xE3: { const u16 v = r16(sp); w16(sp, hl()); set_hl(v); cyc = 19u; break; }
        case 0xEB: std::swap(d, h); std::swap(e, l); cyc = 4u; break;
        case 0xF3: iff1 = iff2 = false; cyc = 4u; break;
        case 0xFB: iff1 = iff2 = true; ei_delay = true; cyc = 4u; break;

        // Prefixes
        case 0xCB: cyc = exec_cb(); break;
        case 0xDD: cyc = exec_indexed(ix); break;
        case 0xED: cyc = exec_ed(); break;
        case 0xFD: cyc = exec_indexed(iy); break;
    }

    cycles += cyc;
    return cyc;
}

} // namespace xmvsf::audio
