#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/debug/machine_trace.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"

namespace xmvsf::m68k {

namespace {

// Telemetry only (never part of FullMachineState): last dispatch PCs for stall diagnosis.
thread_local std::array<u32, 8> tl_recent_pcs{};
thread_local u8 tl_recent_idx = 0u;

[[nodiscard]] constexpr u32 size_mask(OpSize sz) noexcept {
    switch (sz) {
        case OpSize::Byte: return 0x000000FFu;
        case OpSize::Word: return 0x0000FFFFu;
        case OpSize::Long: return 0xFFFFFFFFu;
    }
    return 0xFFFFFFFFu;
}

[[nodiscard]] constexpr u32 sign_bit(OpSize sz) noexcept {
    switch (sz) {
        case OpSize::Byte: return 0x00000080u;
        case OpSize::Word: return 0x00008000u;
        case OpSize::Long: return 0x80000000u;
    }
    return 0x80000000u;
}

[[nodiscard]] constexpr u32 bit_width(OpSize sz) noexcept {
    switch (sz) {
        case OpSize::Byte: return 8u;
        case OpSize::Word: return 16u;
        case OpSize::Long: return 32u;
    }
    return 32u;
}

} // namespace

void M68kContext::reset(hal::MemoryBus& memory_bus) noexcept {
    bus = &memory_bus;
    d.fill(0);
    a.fill(0);
    usp = 0;
    sr = 0x2700u;
    cycles = 0;
    pending_irq_mask = 0;
    mvc2_assist_shield_mask = 0;
    mvc2_team_hyper_p2_mask = 0;
    mvc2_in_p2_hook = false;
    stopped = false;
    yield_requested = false;
    native_calls = 0;
    fallback_calls = 0;
    // CPS-2 fetches initial SSP & PC via opcode bus (decrypted 0x000000..0x000007).
    ssp = bus->fetch_opcode32(0x000000u);
    pc  = bus->fetch_opcode32(0x000004u);
    a[7] = ssp;
}

u32 M68kContext::read_d(int reg, OpSize sz) const noexcept {
    return d[static_cast<std::size_t>(reg & 7)] & size_mask(sz);
}

void M68kContext::write_d(int reg, OpSize sz, u32 val) noexcept {
    auto& dst = d[static_cast<std::size_t>(reg & 7)];
    const u32 m = size_mask(sz);
    dst = (dst & ~m) | (val & m);
}

void M68kContext::write_a(int reg, OpSize sz, u32 val) noexcept {
    auto& dst = a[static_cast<std::size_t>(reg & 7)];
    if (sz == OpSize::Word) {
        dst = static_cast<u32>(static_cast<i32>(static_cast<i16>(val & 0xFFFFu)));
    } else {
        dst = val;
    }
}

void M68kContext::set_sr(u16 val) noexcept {
    const bool old_s = supervisor();
    sr = static_cast<u16>(val & sr_bits::kValidMask);
    const bool new_s = supervisor();
    if (old_s != new_s) {
        if (new_s) {
            usp = a[7];
            a[7] = ssp;
        } else {
            ssp = a[7];
            a[7] = usp;
        }
    }
}

void M68kContext::set_flags(bool x, bool n, bool z, bool v, bool c) noexcept {
    u16 f = 0;
    if (x) f |= sr_bits::kExtend;
    if (n) f |= sr_bits::kNegative;
    if (z) f |= sr_bits::kZero;
    if (v) f |= sr_bits::kOverflow;
    if (c) f |= sr_bits::kCarry;
    sr = static_cast<u16>((sr & ~sr_bits::kCcrMask) | f);
}

void M68kContext::set_nz00(u32 val, OpSize sz) noexcept {
    const u32 masked = val & size_mask(sz);
    const bool n = (masked & sign_bit(sz)) != 0;
    const bool z = (masked == 0);
    set_flags(flag_x(), n, z, false, false);
}

bool M68kContext::eval_cond(u8 cc) const noexcept {
    const bool c = flag_c();
    const bool v = flag_v();
    const bool z = flag_z();
    const bool n = flag_n();
    switch (cc & 0x0Fu) {
        case 0x0: return true;                   // T
        case 0x1: return false;                  // F
        case 0x2: return !c && !z;               // HI
        case 0x3: return c || z;                 // LS
        case 0x4: return !c;                     // CC / HS
        case 0x5: return c;                      // CS / LO
        case 0x6: return !z;                     // NE
        case 0x7: return z;                      // EQ
        case 0x8: return !v;                     // VC
        case 0x9: return v;                      // VS
        case 0xA: return !n;                     // PL
        case 0xB: return n;                      // MI
        case 0xC: return n == v;                 // GE
        case 0xD: return n != v;                 // LT
        case 0xE: return !z && (n == v);         // GT
        case 0xF: return z || (n != v);          // LE
    }
    return false;
}

u32 M68kContext::mem_read(u32 addr, OpSize sz) const noexcept {
    switch (sz) {
        case OpSize::Byte: return bus->read8(addr);
        case OpSize::Word: return bus->read16(addr);
        case OpSize::Long: return bus->read32(addr);
    }
    return 0;
}

u32 M68kContext::prog_read(u32 addr, OpSize sz) const noexcept {
    switch (sz) {
        case OpSize::Byte: return bus->fetch_opcode8(addr);
        case OpSize::Word: return bus->fetch_opcode16(addr);
        case OpSize::Long: return bus->fetch_opcode32(addr);
    }
    return 0;
}

void M68kContext::mem_write(u32 addr, OpSize sz, u32 val) noexcept {
    switch (sz) {
        case OpSize::Byte: bus->write8(addr, static_cast<u8>(val & 0xFFu)); break;
        case OpSize::Word: bus->write16(addr, static_cast<u16>(val & 0xFFFFu)); break;
        case OpSize::Long: bus->write32(addr, val); break;
    }
}

void M68kContext::push16(u16 v) noexcept {
    a[7] -= 2u;
    bus->write16(a[7], v);
}

void M68kContext::push32(u32 v) noexcept {
    if (v == 0x00BE8Cu && mvc2_assist_shield_mask != 0u) [[unlikely]] {
        // Shield active MvC2 Assist / Team Hyper partner slot(s) from Capcom's vanilla
        // Variable-Combo partner auto-swap routine (sub_011C40), while keeping native Tag-In intact.
        if ((mvc2_assist_shield_mask & 1u) != 0u) bus->write8(0xFF4800u, 0u);
        if ((mvc2_assist_shield_mask & 2u) != 0u) bus->write8(0xFF4C00u, 0u);
    } else if (v == 0x00A50Au && mvc2_assist_shield_mask != 0u) [[unlikely]] {
        // JSR $0007C600 at 0x00A504 (return address 0x00A50A) is Capcom's per-frame damage
        // resolution pass (sub_07C600 -> sub_07C664). Mirror pending hits from each team's Point
        // onto its live Assist BEFORE the pass runs so both take the same native hit (Happy Birthday).
        hal::mirror_pending_hits_to_assists(*bus, mvc2_assist_shield_mask);
    } else if ((v == 0x01EB50u || v == 0x01EC1Eu ||
                v == 0x01DBFAu || v == 0x01DC36u) && mvc2_team_hyper_p2_mask != 0u) [[unlikely]] {
        // Return addresses of Capcom's per-frame draw collection (`JSR $0000C010`, 0x01EB50 /
        // 0x01EC1E) and of the sprite emitter calls (`JSR $0001DD9E`, 0x01DBFA / 0x01DC36).
        // Submitting the virtual Partner 2 at either point guarantees it is in the draw list before
        // emission, independent of which frame routine the current game mode uses. The duplicate
        // guard inside `run_mvc2_partner2_pass(true)` keeps it queued only once per frame.
        run_mvc2_partner2_pass(true);
    } else if (v == 0x01DDE6u && bus != nullptr) [[unlikely]] {
        // Guard Capcom's sprite emitter (`sub_01DDE2 -> sub_01DE48 -> L_01DF20`) against a
        // corrupted/uninitialized object sprite pointer `$40(A0)`. On CPS-2 XMVSF, every valid
        // sprite descriptor lives in even-aligned ROM (`0x00010000..0x0037FFFE`) with a bounded
        // tile count (`1..256` when format != 4). If `$40(A0)` is odd, out-of-ROM, or has an
        // invalid tile count (0 -> 0xFFFF underflow or >256), `L_01DF20` loops thousands of times,
        // wraps OBJRAM (0x708000..0x709FFF), wipes all 1024 sprites, and stalls the M68k frame.
        // Zeroing a corrupted `$40(A0)` causes `01DDF0: BEQ $01DE2E` to cleanly skip that object.
        const u32 obj_addr = a[0] & 0x00FFFFFFu;
        const bool valid_obj =
            (obj_addr >= 0x00FF0000u && obj_addr <= 0x00FFFFBCu) ||
            (obj_addr >= 0x00FE0000u && obj_addr <= 0x00FE07BCu);
        if (valid_obj) {
            const u32 spr = bus->read32(obj_addr + 0x0040u);
            if (spr != 0u) {
                bool bad = ((spr & 1u) != 0u) || (spr < 0x00010000u) || (spr >= 0x00380000u);
                if (!bad) {
                    const u16 fmt = bus->read16(spr);
                    const u16 cnt = bus->read16(spr + 2u);
                    if (fmt != 4u && (cnt == 0u || cnt > 256u)) {
                        bad = true;
                    }
                }
                if (bad) {
                    bus->write32(obj_addr + 0x0040u, 0u);
                }
            }
        }
    }
    a[7] -= 4u;
    bus->write32(a[7], v);
}

void M68kContext::run_mvc2_partner2_pass(bool is_draw) noexcept {
    if (mvc2_in_p2_hook || mvc2_team_hyper_p2_mask == 0u || !dispatch_table || !bus) return;

    const bool dbg_hook = debug::trace_wants(debug::TraceKind::Hook);
    const bool dbg_sprite = debug::trace_wants(debug::TraceKind::Sprite);
    auto dbg_after = [&](u32 vbase, u32 target, u64 before) noexcept {
        if (!dbg_hook) return;
        std::array<u64, 8> v{};
        v[0] = is_draw ? 1u : 0u;
        v[1] = mvc2_team_hyper_p2_mask;
        v[2] = vbase;
        v[3] = target;
        v[4] = before;
        v[5] = (cycles > before) ? (cycles - before) : 0u;
        v[6] = yield_requested ? 1u : 0u;
        v[7] = bus->read8(vbase);
        debug::machine_trace().write(debug::make_record(debug::TraceKind::Hook,
                                                        debug::machine_trace().last_frame(), v));
        if (!dbg_sprite) return;
        std::array<u64, 8> s{};
        s[0] = vbase;
        s[1] = bus->read32(vbase + 0x008Cu); // $8C animation pointer
        s[2] = bus->read8(vbase + 0x0085u);  // $85 frame index
        s[3] = bus->read16(vbase + 0x0044u); // $44 sprite sort key
        s[4] = bus->read32(0x00FF6278u);    // sprite queue pointer
        s[6] = bus->read32(vbase + 0x0228u); // $228 CRAM pointer
        s[7] = (static_cast<u64>(bus->read8(vbase + 0x0048u)) << 8u) |
               bus->read8(vbase + 0x004Au);  // $48/$4A palette
        debug::machine_trace().write(debug::make_record(debug::TraceKind::Sprite,
                                                        debug::machine_trace().last_frame(), s));
    };

    const auto saved_d = d;
    const auto saved_a = a;
    const u16 saved_sr = sr;
    const u32 saved_pc = pc;
    const u64 saved_limit = cycle_limit;
    const bool saved_yield = yield_requested;
    const u8 saved_irq = pending_irq_mask;
    const auto saved_budget = on_cycle_budget;

    mvc2_in_p2_hook = true;
    // Bounded native work: 90,000 cycles/frame for tick (45,000 for draw) gives enough headroom
    // for Capcom's sub_01140C -> sub_009C70 CRAM Super-Flash dim loop (~45k cycles) used by
    // Sabretooth's Birdy Hyper and other 3rd-slot Hypers, while still preventing infinite hangs.
    cycle_limit = cycles + (is_draw ? 45000u : 90000u);
    yield_requested = false;
    pending_irq_mask = 0u;
    on_cycle_budget = [](M68kContext& c) { c.yield_requested = true; };

    for (int t = 0; t < 2; ++t) {
        if ((mvc2_team_hyper_p2_mask & static_cast<u8>(1u << t)) == 0u) continue;
        const u32 vbase = (t == 0) ? 0x00FE0000u : 0x00FE0400u;
        if (bus->read8(vbase) == 0u) continue;

        if (!is_draw) {
            // Freeze virtual Partner 2 cleanly during Capcom's global Super Freeze (0xFF500A != 0)
            // so all 3 fighters unleash simultaneously the instant the 44-frame Pause Time ends!
            if (bus->read8(0x00FF500Au) != 0u) {
                continue;
            }
            // Only execute Capcom's native fighter tick while virtual Partner 2 is actively
            // performing its Hyper Combo ($A0 == 0x2A, $4 == 2 = live combat at L_00C1C4).
            // Once it leaves $A0 == 0x2A (or is frozen at $4 == 4 = bare RTS at L_00E46A),
            // skip native ticking so it never enters normal player control or walks backwards.
            if (bus->read8(vbase + 0x00A0u) != 0x2Au || bus->read16(vbase + 0x0004u) != 2u) {
                continue;
            }
            // Reinforce neutral input latches ($82/$83 = 0x80) before ticking.
            bus->write8(vbase + 0x0082u, 0x80u);
            bus->write8(vbase + 0x0083u, 0x80u);
            bus->write8(0xFF5010u, 0u); // CLR.B -$2FF0(A5)
            a[5] = 0x00FF8000u;
            a[6] = vbase;
            push32(0x00FEFF00u);
            const u64 dbg_before = cycles;
            dispatch_indirect(0x0000C0B6u);
            dbg_after(vbase, 0x0000C0B6u, dbg_before);
            if (!yield_requested && bus->read8(0xFF5010u) != 0u &&
                bus->read8(vbase + 0x00A0u) == 0x2Au) {
                bus->write8(0xFF5010u, 0u);
                a[5] = 0x00FF8000u;
                a[6] = vbase;
                push32(0x00FEFF00u);
                const u64 dbg_before2 = cycles;
                dispatch_indirect(0x0000C0B6u);
                dbg_after(vbase, 0x0000C0B6u, dbg_before2);
            }
            if (yield_requested) {
                // Safety fallback: if this character's hyper routine hit the cycle budget,
                // freeze the virtual slot at $4=4 (L_00E46A bare RTS) so it never stalls.
                bus->write16(vbase + 0x0004u, 4u);
                bus->write8(vbase + 0x00A0u, 0u);
                bus->write8(vbase + 0x00D6u, 0u);
                bus->write8(vbase + 0x0259u, 0u);
                yield_requested = false;
            }
        } else {
            a[5] = 0x00FF8000u;
            a[6] = vbase;
            push32(0x00FEFF00u);
            const u64 dbg_before3 = cycles;
            dispatch_indirect(0x00004058u);
            dbg_after(vbase, 0x00004058u, dbg_before3);
            // The draw-collection hook can be reached several times per frame; never queue the
            // same fighter twice (deterministic: depends only on the draw-list state in Work RAM).
            const u32 list_top = bus->read32(0xFFE536u); // $6536(A5)
            const bool already_last = (list_top >= 0x00FFE540u && list_top < 0x01000000u) &&
                                      (bus->read32(list_top - 4u) == vbase);
            if (bus->read8(vbase + 1u) != 0u && !already_last) {
                a[5] = 0x00FF8000u;
                a[6] = vbase;
                push32(0x00FEFF00u);
                const u64 dbg_before4 = cycles;
                dispatch_indirect(0x00003F4Eu);
                dbg_after(vbase, 0x00003F4Eu, dbg_before4);
            }
        }
    }

    d = saved_d;
    a = saved_a;
    sr = saved_sr;
    pc = saved_pc;
    cycle_limit = saved_limit;
    yield_requested = saved_yield;
    pending_irq_mask = saved_irq;
    on_cycle_budget = saved_budget;
    mvc2_in_p2_hook = false;
}

u16 M68kContext::pop16() noexcept {
    const u16 v = bus->read16(a[7]);
    a[7] += 2u;
    return v;
}

u32 M68kContext::pop32() noexcept {
    const u32 v = bus->read32(a[7]);
    a[7] += 4u;
    return v;
}

u32 M68kContext::ea_postinc(int reg, OpSize sz) noexcept {
    const int r = reg & 7;
    const u32 addr = a[static_cast<std::size_t>(r)];
    u32 step = static_cast<u32>(sz);
    if (r == 7 && step == 1u) step = 2u; // M68k keeps SP word-aligned
    a[static_cast<std::size_t>(r)] += step;
    return addr;
}

u32 M68kContext::ea_predec(int reg, OpSize sz) noexcept {
    const int r = reg & 7;
    u32 step = static_cast<u32>(sz);
    if (r == 7 && step == 1u) step = 2u;
    a[static_cast<std::size_t>(r)] -= step;
    return a[static_cast<std::size_t>(r)];
}

u32 M68kContext::add_op(u32 dst, u32 src, OpSize sz, bool update_x) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u64 a_v = dst & m;
    const u64 b_v = src & m;
    const u64 sum = a_v + b_v;
    const u32 res = static_cast<u32>(sum) & m;

    const bool c = (sum > m);
    const bool v = (((~(a_v ^ b_v)) & (a_v ^ res)) & sb) != 0;
    const bool n = (res & sb) != 0;
    const bool z = (res == 0);
    set_flags(update_x ? c : flag_x(), n, z, v, c);
    return res;
}

u32 M68kContext::addx_op(u32 dst, u32 src, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u64 a_v = dst & m;
    const u64 b_v = src & m;
    const u64 x_in = flag_x() ? 1u : 0u;
    const u64 sum = a_v + b_v + x_in;
    const u32 res = static_cast<u32>(sum) & m;

    const bool c = (sum > m);
    const bool v = (((~(a_v ^ b_v)) & (a_v ^ res)) & sb) != 0;
    const bool n = (res & sb) != 0;
    // ADDX clears Z if res != 0, otherwise leaves Z unchanged!
    const bool z = (res == 0) ? flag_z() : false;
    set_flags(c, n, z, v, c);
    return res;
}

u32 M68kContext::sub_op(u32 dst, u32 src, OpSize sz, bool update_x) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u64 a_v = dst & m;
    const u64 b_v = src & m;
    const u64 diff = a_v - b_v;
    const u32 res = static_cast<u32>(diff) & m;

    const bool c = (b_v > a_v);
    const bool v = (((a_v ^ b_v) & (a_v ^ res)) & sb) != 0;
    const bool n = (res & sb) != 0;
    const bool z = (res == 0);
    set_flags(update_x ? c : flag_x(), n, z, v, c);
    return res;
}

u32 M68kContext::subx_op(u32 dst, u32 src, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u64 a_v = dst & m;
    const u64 b_v = src & m;
    const u64 x_in = flag_x() ? 1u : 0u;
    const u64 diff = a_v - b_v - x_in;
    const u32 res = static_cast<u32>(diff) & m;

    const bool c = (b_v + x_in > a_v);
    const bool v = (((a_v ^ b_v) & (a_v ^ res)) & sb) != 0;
    const bool n = (res & sb) != 0;
    const bool z = (res == 0) ? flag_z() : false;
    set_flags(c, n, z, v, c);
    return res;
}

void M68kContext::cmp_op(u32 dst, u32 src, OpSize sz) noexcept {
    (void)sub_op(dst, src, sz, false);
}

u32 M68kContext::neg_op(u32 dst, OpSize sz) noexcept {
    return sub_op(0u, dst, sz, true);
}

u32 M68kContext::negx_op(u32 dst, OpSize sz) noexcept {
    return subx_op(0u, dst, sz);
}

u32 M68kContext::not_op(u32 dst, OpSize sz) noexcept {
    const u32 res = (~dst) & size_mask(sz);
    set_nz00(res, sz);
    return res;
}

u32 M68kContext::and_op(u32 dst, u32 src, OpSize sz) noexcept {
    const u32 res = (dst & src) & size_mask(sz);
    set_nz00(res, sz);
    return res;
}

u32 M68kContext::or_op(u32 dst, u32 src, OpSize sz) noexcept {
    const u32 res = (dst | src) & size_mask(sz);
    set_nz00(res, sz);
    return res;
}

u32 M68kContext::eor_op(u32 dst, u32 src, OpSize sz) noexcept {
    const u32 res = (dst ^ src) & size_mask(sz);
    set_nz00(res, sz);
    return res;
}

u32 M68kContext::mulu_op(u16 dst, u16 src) noexcept {
    const u32 res = static_cast<u32>(dst) * static_cast<u32>(src);
    set_nz00(res, OpSize::Long);
    return res;
}

u32 M68kContext::muls_op(i16 dst, i16 src) noexcept {
    const u32 res = static_cast<u32>(static_cast<i32>(dst) * static_cast<i32>(src));
    set_nz00(res, OpSize::Long);
    return res;
}

u32 M68kContext::divu_op(u32 dst, u16 src) noexcept {
    if (src == 0) {
        set_flags(flag_x(), false, false, false, false);
        return dst;
    }
    const u32 q = dst / src;
    const u32 r = dst % src;
    if (q > 0xFFFFu) {
        set_flags(flag_x(), flag_n(), flag_z(), true, false);
        return dst;
    }
    const u32 res = ((r & 0xFFFFu) << 16) | (q & 0xFFFFu);
    set_nz00(q, OpSize::Word);
    return res;
}

u32 M68kContext::divs_op(i32 dst, i16 src) noexcept {
    if (src == 0) {
        set_flags(flag_x(), false, false, false, false);
        return static_cast<u32>(dst);
    }
    if (dst == static_cast<i32>(0x80000000u) && src == -1) {
        set_flags(flag_x(), flag_n(), flag_z(), true, false);
        return static_cast<u32>(dst);
    }
    const i32 q = dst / src;
    const i32 r = dst % src;
    if (q < -32768 || q > 32767) {
        set_flags(flag_x(), flag_n(), flag_z(), true, false);
        return static_cast<u32>(dst);
    }
    const u32 res = ((static_cast<u32>(static_cast<u16>(r)) << 16) | static_cast<u16>(q));
    set_nz00(static_cast<u32>(q), OpSize::Word);
    return res;
}

u8 M68kContext::abcd_op(u8 dst, u8 src) noexcept {
    const u32 x = flag_x() ? 1u : 0u;
    u32 lo = (dst & 0x0Fu) + (src & 0x0Fu) + x;
    if (lo > 9u) {
        lo += 6u;
    }
    u32 sum = (dst & 0xF0u) + (src & 0xF0u) + lo;
    bool c = false;
    if (sum > 0x99u) {
        sum += 0x60u;
        c = true;
    }
    const u8 res = static_cast<u8>(sum & 0xFFu);
    const bool z = (res == 0) ? flag_z() : false;
    set_flags(c, (res & 0x80u) != 0, z, false, c);
    return res;
}

u8 M68kContext::sbcd_op(u8 dst, u8 src) noexcept {
    const i32 x = flag_x() ? 1 : 0;
    i32 lo = static_cast<i32>(dst & 0x0Fu) - static_cast<i32>(src & 0x0Fu) - x;
    i32 borrow = 0;
    if (lo < 0) {
        lo -= 6;
        borrow = 0x10;
    }
    i32 hi = static_cast<i32>(dst & 0xF0u) - static_cast<i32>(src & 0xF0u) - borrow;
    bool c = false;
    if (hi < 0) {
        hi -= 0x60;
        c = true;
    }
    const u8 res = static_cast<u8>((hi & 0xF0) | (lo & 0x0F));
    const bool z = (res == 0) ? flag_z() : false;
    set_flags(c, (res & 0x80u) != 0, z, false, c);
    return res;
}

u8 M68kContext::nbcd_op(u8 dst) noexcept {
    return sbcd_op(0u, dst);
}

u32 M68kContext::asl_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    bool c = false;
    bool ov = false;
    for (u32 i = 0; i < cnt; ++i) {
        const bool old_msb = (v & sb) != 0;
        c = old_msb;
        v = (v << 1) & m;
        const bool new_msb = (v & sb) != 0;
        if (old_msb != new_msb) ov = true;
    }
    set_flags(c, (v & sb) != 0, v == 0, ov, c);
    return v;
}

u32 M68kContext::asr_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    const u32 msb = v & sb;
    bool c = false;
    for (u32 i = 0; i < cnt; ++i) {
        c = (v & 1u) != 0;
        v = (v >> 1) | msb;
    }
    v &= m;
    set_flags(c, (v & sb) != 0, v == 0, false, c);
    return v;
}

u32 M68kContext::lsl_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    bool c = false;
    for (u32 i = 0; i < cnt; ++i) {
        c = (v & sb) != 0;
        v = (v << 1) & m;
    }
    set_flags(c, (v & sb) != 0, v == 0, false, c);
    return v;
}

u32 M68kContext::lsr_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    bool c = false;
    for (u32 i = 0; i < cnt; ++i) {
        c = (v & 1u) != 0;
        v >>= 1;
    }
    set_flags(c, (v & sb) != 0, v == 0, false, c);
    return v;
}

u32 M68kContext::rol_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u32 w = bit_width(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    const u32 r = cnt % w;
    if (r != 0) {
        v = ((v << r) | (v >> (w - r))) & m;
    }
    const bool c = (v & 1u) != 0;
    set_flags(flag_x(), (v & sb) != 0, v == 0, false, c);
    return v;
}

u32 M68kContext::ror_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    const u32 w = bit_width(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    if (cnt == 0) {
        set_nz00(v, sz);
        return v;
    }
    const u32 r = cnt % w;
    if (r != 0) {
        v = ((v >> r) | (v << (w - r))) & m;
    }
    const bool c = (v & sb) != 0;
    set_flags(flag_x(), (v & sb) != 0, v == 0, false, c);
    return v;
}

u32 M68kContext::roxl_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    bool x = flag_x();
    if (cnt == 0) {
        set_flags(x, (v & sb) != 0, v == 0, false, x);
        return v;
    }
    for (u32 i = 0; i < cnt; ++i) {
        const bool msb = (v & sb) != 0;
        v = ((v << 1) | (x ? 1u : 0u)) & m;
        x = msb;
    }
    set_flags(x, (v & sb) != 0, v == 0, false, x);
    return v;
}

u32 M68kContext::roxr_op(u32 val, u32 count, OpSize sz) noexcept {
    const u32 m = size_mask(sz);
    const u32 sb = sign_bit(sz);
    u32 v = val & m;
    const u32 cnt = count & 63u;
    bool x = flag_x();
    if (cnt == 0) {
        set_flags(x, (v & sb) != 0, v == 0, false, x);
        return v;
    }
    for (u32 i = 0; i < cnt; ++i) {
        const bool lsb = (v & 1u) != 0;
        v = (v >> 1) | (x ? sb : 0u);
        x = lsb;
    }
    v &= m;
    set_flags(x, (v & sb) != 0, v == 0, false, x);
    return v;
}

void M68kContext::btst_op(u32 val, u32 bit_num, bool is_reg) noexcept {
    const u32 b = bit_num & (is_reg ? 31u : 7u);
    const bool z = ((val >> b) & 1u) == 0;
    if (z) sr |= sr_bits::kZero;
    else   sr &= static_cast<u16>(~sr_bits::kZero);
}

u32 M68kContext::bchg_op(u32 val, u32 bit_num, bool is_reg) noexcept {
    const u32 b = bit_num & (is_reg ? 31u : 7u);
    btst_op(val, b, is_reg);
    return val ^ (1u << b);
}

u32 M68kContext::bclr_op(u32 val, u32 bit_num, bool is_reg) noexcept {
    const u32 b = bit_num & (is_reg ? 31u : 7u);
    btst_op(val, b, is_reg);
    return val & ~(1u << b);
}

u32 M68kContext::bset_op(u32 val, u32 bit_num, bool is_reg) noexcept {
    const u32 b = bit_num & (is_reg ? 31u : 7u);
    btst_op(val, b, is_reg);
    return val | (1u << b);
}

void M68kContext::trap_exception(u32 vector_num, u32 next_pc) noexcept {
    const u16 old_sr = sr;
    set_sr(static_cast<u16>(sr | sr_bits::kSupervisor));
    push32(next_pc);
    push16(old_sr);
    pc = bus->read32((vector_num & 0xFFu) * 4u) & 0x00FFFFFFu;
}

void M68kContext::assert_irq(u8 level) noexcept {
    if (level >= 1u && level <= 7u) {
        pending_irq_mask |= static_cast<u8>(1u << level);
    }
}

void M68kContext::service_pending_irq(u32 resume_pc) {
    if (pending_irq_mask == 0 || yield_requested) return;
    const u8 cur_mask = static_cast<u8>((sr >> 8) & 7u);
    u8 level = 0;
    for (u8 l = 7u; l >= 1u; --l) {
        if ((pending_irq_mask & (1u << l)) != 0) {
            level = l;
            break;
        }
    }
    if (level == 0 || (level != 7u && level <= cur_mask)) {
        return;
    }

    pending_irq_mask &= static_cast<u8>(~(1u << level));
    stopped = false;
    const u16 old_sr = sr;
    const u16 new_sr = static_cast<u16>((sr & static_cast<u16>(~sr_bits::kIplMask)) |
                                        sr_bits::kSupervisor |
                                        static_cast<u16>((level & 7u) << 8));
    set_sr(new_sr);
    push32(resume_pc);
    push16(old_sr);
    cycles += 44u;

    const u32 handler_pc = bus->read32((24u + (level & 7u)) * 4u) & 0x00FFFFFFu;
    dispatch_indirect(handler_pc);
}

void M68kContext::check_budget(u32 cur_pc, u32 add_cycles) {
    cycles += add_cycles;
    if (pending_irq_mask != 0) {
        service_pending_irq(cur_pc);
        if (yield_requested) return;
    }
    if (cycles >= cycle_limit && on_cycle_budget) {
        pc = cur_pc;
        on_cycle_budget(*this);
        if (!yield_requested && pending_irq_mask != 0) {
            service_pending_irq(cur_pc);
        }
    }
}

void M68kContext::exec_stop(u16 new_sr, u32 next_pc) {
    set_sr(new_sr);
    stopped = true;
    pc = next_pc;
    while (stopped && !yield_requested) {
        if (pending_irq_mask != 0) {
            service_pending_irq(next_pc);
            if (!stopped) break;
        }
        if (on_cycle_budget) {
            cycles = cycle_limit;
            on_cycle_budget(*this);
        } else {
            break;
        }
    }
}

void M68kContext::dispatch_indirect(u32 target_pc) {
    target_pc &= 0x00FFFFFFu;
    pc = target_pc;

    if (debug::machine_trace().enabled()) {
        tl_recent_pcs[tl_recent_idx % 8u] = target_pc;
        ++tl_recent_idx;
    }
    const u64 dbg_start = cycles;

    bool dbg_fallback = false;
    if (dispatch_table) {
        if (auto it = dispatch_table->find(target_pc); it != dispatch_table->end()) {
            native_calls++;
            it->second(*this);
            dbg_fallback = false;
            goto dbg_done;
        }
    }
    if (on_unmapped_target) {
        fallback_calls++;
        on_unmapped_target(*this, target_pc);
        dbg_fallback = true;
    }

dbg_done:
    if (debug::machine_trace().enabled()) {
        const u64 spent = (cycles > dbg_start) ? (cycles - dbg_start) : 0u;
        if (debug::trace_wants(debug::TraceKind::Dispatch)) {
            debug::trace_dispatch(debug::machine_trace().last_frame(), target_pc,
                                  d, a, sr, spent, dbg_fallback);
        }
        if (spent > debug::machine_trace().watchdog_cycles()) {
            if (debug::trace_wants(debug::TraceKind::Stall)) {
                std::array<u32, 8> ordered{};
                for (u8 i = 0u; i < 8u; ++i) {
                    ordered[i] = tl_recent_pcs[(static_cast<u8>(tl_recent_idx + i)) % 8u];
                }
                debug::trace_stall(debug::machine_trace().last_frame(), target_pc, spent, ordered);
                debug::machine_trace().flush(true);
            }
            yield_requested = true;
        }
    }
}

} // namespace xmvsf::m68k
