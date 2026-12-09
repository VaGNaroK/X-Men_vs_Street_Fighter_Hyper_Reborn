#include "xmvsf/m68k/interpreter.hpp"

namespace xmvsf::m68k {

namespace {

[[nodiscard]] bool is_mem_ea(EaKind k) noexcept {
    switch (k) {
        case EaKind::AddrInd:
        case EaKind::AddrPostInc:
        case EaKind::AddrPreDec:
        case EaKind::AddrDisp16:
        case EaKind::AddrIndex:
        case EaKind::AbsWord:
        case EaKind::AbsLong:
        case EaKind::PcDisp16:
        case EaKind::PcIndex:
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool is_pc_rel_ea(EaKind k) noexcept {
    return k == EaKind::PcDisp16 || k == EaKind::PcIndex;
}

} // namespace

u32 M68kInterpreter::eval_ea_addr(const EffectiveAddress& ea, OpSize sz) noexcept {
    auto idx_val = [&]() -> u32 {
        const u32 raw = ea.idx_is_addr ? ctx_.a[ea.idx_reg] : ctx_.d[ea.idx_reg];
        if (ea.idx_is_long) return raw;
        return static_cast<u32>(static_cast<i32>(static_cast<i16>(raw & 0xFFFFu)));
    };

    switch (ea.kind) {
        case EaKind::AddrInd:
            return ctx_.a[ea.reg];
        case EaKind::AddrPostInc:
            return ctx_.ea_postinc(ea.reg, sz);
        case EaKind::AddrPreDec:
            return ctx_.ea_predec(ea.reg, sz);
        case EaKind::AddrDisp16:
            return static_cast<u32>(ctx_.a[ea.reg] + static_cast<u32>(ea.disp));
        case EaKind::AddrIndex:
            return static_cast<u32>(ctx_.a[ea.reg] + static_cast<u32>(ea.disp) + idx_val());
        case EaKind::AbsWord:
        case EaKind::AbsLong:
        case EaKind::PcDisp16:
            return ea.imm;
        case EaKind::PcIndex:
            return static_cast<u32>(ea.imm + idx_val());
        default:
            return 0u;
    }
}

u32 M68kInterpreter::read_ea(const EffectiveAddress& ea, OpSize sz) noexcept {
    switch (ea.kind) {
        case EaKind::DataReg:
            return ctx_.read_d(ea.reg, sz);
        case EaKind::AddrReg:
            return (sz == OpSize::Word) ? (ctx_.a[ea.reg] & 0xFFFFu) : ctx_.a[ea.reg];
        case EaKind::Immediate:
            return ea.imm;
        case EaKind::Sr:
            return ctx_.sr;
        case EaKind::Ccr:
            return ctx_.ccr();
        case EaKind::Usp:
            return ctx_.usp;
        case EaKind::PcDisp16:
        case EaKind::PcIndex:
            // CPS-2 decrypts M68k Program Space (PC-relative) reads!
            return ctx_.prog_read(eval_ea_addr(ea, sz), sz);
        default:
            return ctx_.mem_read(eval_ea_addr(ea, sz), sz);
    }
}

void M68kInterpreter::write_ea(const EffectiveAddress& ea, OpSize sz, u32 val) noexcept {
    switch (ea.kind) {
        case EaKind::DataReg:
            ctx_.write_d(ea.reg, sz, val);
            break;
        case EaKind::AddrReg:
            ctx_.write_a(ea.reg, sz, val);
            break;
        case EaKind::Ccr:
            ctx_.set_ccr(static_cast<u8>(val & 0xFFu));
            break;
        case EaKind::Sr:
            ctx_.set_sr(static_cast<u16>(val & 0xFFFFu));
            break;
        case EaKind::Usp:
            ctx_.usp = val;
            break;
        default: {
            const u32 addr = eval_ea_addr(ea, sz);
            ctx_.mem_write(addr, sz, val);
            if (write_watch_fn_) [[unlikely]] {
                const u8 width = (sz == OpSize::Byte) ? 1u : ((sz == OpSize::Word) ? 2u : 4u);
                write_watch_fn_(write_watch_user_, last_step_pc_, addr, width, val);
            }
            break;
        }
    }
}

void M68kInterpreter::exec_movem(const DecodedInsn& insn) noexcept {
    const u32 step = (insn.size == OpSize::Long) ? 4u : 2u;
    const u16 mask = static_cast<u16>(insn.movem_mem_to_reg ? insn.dst.imm : insn.src.imm);
    const auto& mem = insn.movem_mem_to_reg ? insn.src : insn.dst;

    if (!insn.movem_mem_to_reg) {
        if (mem.kind == EaKind::AddrPreDec) {
            u32 addr = ctx_.a[mem.reg];
            for (int b = 0; b < 16; ++b) {
                if ((mask & (1u << b)) == 0) continue;
                const int r = 15 - b;
                addr -= step;
                const u32 v = (r < 8) ? ctx_.d[static_cast<std::size_t>(r)]
                                      : ctx_.a[static_cast<std::size_t>(r - 8)];
                ctx_.mem_write(addr, insn.size, v);
            }
            ctx_.a[mem.reg] = addr;
        } else {
            u32 addr = eval_ea_addr(mem, insn.size);
            for (int b = 0; b < 16; ++b) {
                if ((mask & (1u << b)) == 0) continue;
                const u32 v = (b < 8) ? ctx_.d[static_cast<std::size_t>(b)]
                                      : ctx_.a[static_cast<std::size_t>(b - 8)];
                ctx_.mem_write(addr, insn.size, v);
                addr += step;
            }
        }
    } else {
        const bool is_postinc = (mem.kind == EaKind::AddrPostInc);
        u32 addr = is_postinc ? ctx_.a[mem.reg] : eval_ea_addr(mem, insn.size);
        const bool pc_rel = is_pc_rel_ea(mem.kind);
        for (int b = 0; b < 16; ++b) {
            if ((mask & (1u << b)) == 0) continue;
            u32 v = 0;
            if (insn.size == OpSize::Word) {
                const u16 w = static_cast<u16>(pc_rel ? ctx_.prog_read(addr, OpSize::Word)
                                                      : ctx_.mem_r16(addr));
                v = static_cast<u32>(static_cast<i32>(static_cast<i16>(w)));
            } else {
                v = pc_rel ? ctx_.prog_read(addr, OpSize::Long) : ctx_.mem_r32(addr);
            }
            if (b < 8) ctx_.d[static_cast<std::size_t>(b)] = v;
            else       ctx_.a[static_cast<std::size_t>(b - 8)] = v;
            addr += step;
        }
        if (is_postinc) {
            ctx_.a[mem.reg] = addr;
        }
    }
}

void M68kInterpreter::exec_movep(const DecodedInsn& insn) noexcept {
    const bool to_mem = (insn.src.kind == EaKind::DataReg);
    const auto& mem = to_mem ? insn.dst : insn.src;
    const u8 dreg = to_mem ? insn.src.reg : insn.dst.reg;
    const u32 base = eval_ea_addr(mem, OpSize::Byte);

    if (to_mem) {
        const u32 v = ctx_.d[dreg];
        if (insn.size == OpSize::Long) {
            ctx_.mem_w8(base + 0u, static_cast<u8>((v >> 24) & 0xFFu));
            ctx_.mem_w8(base + 2u, static_cast<u8>((v >> 16) & 0xFFu));
            ctx_.mem_w8(base + 4u, static_cast<u8>((v >> 8) & 0xFFu));
            ctx_.mem_w8(base + 6u, static_cast<u8>(v & 0xFFu));
        } else {
            ctx_.mem_w8(base + 0u, static_cast<u8>((v >> 8) & 0xFFu));
            ctx_.mem_w8(base + 2u, static_cast<u8>(v & 0xFFu));
        }
    } else {
        if (insn.size == OpSize::Long) {
            ctx_.d[dreg] =
                (static_cast<u32>(ctx_.mem_r8(base + 0u)) << 24) |
                (static_cast<u32>(ctx_.mem_r8(base + 2u)) << 16) |
                (static_cast<u32>(ctx_.mem_r8(base + 4u)) << 8)  |
                static_cast<u32>(ctx_.mem_r8(base + 6u));
        } else {
            const u32 w = (static_cast<u32>(ctx_.mem_r8(base + 0u)) << 8) |
                          static_cast<u32>(ctx_.mem_r8(base + 2u));
            ctx_.write_d(dreg, OpSize::Word, w);
        }
    }
}

void M68kInterpreter::assert_irq(u8 level) noexcept {
    if (level >= 1u && level <= 7u) {
        pending_irq_mask_ |= static_cast<u8>(1u << level);
    }
}

bool M68kInterpreter::service_pending_irq(TraceCollector* trace) noexcept {
    if (pending_irq_mask_ == 0) return false;
    const u8 cur_mask = static_cast<u8>((ctx_.sr >> 8) & 7u);

    // Find highest pending IRQ level (7 down to 1)
    u8 level = 0;
    for (u8 l = 7u; l >= 1u; --l) {
        if ((pending_irq_mask_ & (1u << l)) != 0) {
            level = l;
            break;
        }
    }
    if (level == 0 || (level != 7u && level <= cur_mask)) {
        return false;
    }

    pending_irq_mask_ &= static_cast<u8>(~(1u << level));
    ctx_.stopped = false;
    const u16 old_sr = ctx_.sr;
    const u32 ret_pc = ctx_.pc;
    const u16 new_sr = static_cast<u16>((ctx_.sr & static_cast<u16>(~sr_bits::kIplMask)) | sr_bits::kSupervisor | static_cast<u16>((level & 7u) << 8));
    ctx_.set_sr(new_sr);
    ctx_.push32(ret_pc);
    ctx_.push16(old_sr);

    const u32 vec_addr = (24u + (level & 7u)) * 4u;
    ctx_.pc = ctx_.mem_r32(vec_addr) & 0x00FFFFFFu;

    if (trace && trace->enabled) {
        if (level == 2u) trace->vblank_irqs++;
        else if (level == 4u) trace->raster_irqs++;
        trace->discovered_functions.insert(ctx_.pc);
    }
    ctx_.cycles += 44u;
    return true;
}

u32 M68kInterpreter::step(TraceCollector* trace) {
    if (ctx_.stopped) {
        ctx_.cycles += 4u;
        return 4u;
    }

    const u32 cur_pc = ctx_.pc & 0x00FFFFFFu;
    last_step_pc_ = cur_pc;
    if (trace && trace->enabled) {
        trace->total_insns++;
        trace->pc_hits[cur_pc]++;
    }

    // Fetch instruction from ROM opcode view (or Work RAM if executing code copied to RAM)
    DecodedInsn insn{};
    if (cur_pc < rom_opcodes_.size()) {
        insn = decode_m68k(rom_opcodes_, cur_pc);
    } else {
        // Fallback: copy 10 bytes from MemoryBus into local buffer for RAM execution
        u8 ram_buf[12]{};
        for (u32 i = 0; i < 10u; ++i) {
            ram_buf[i] = ctx_.mem_r8(cur_pc + i);
        }
        insn = decode_m68k(std::span<const u8>(ram_buf, 10u), 0u);
        insn.addr = cur_pc;
        // Adjust PC-relative fields if executing from RAM
        if (insn.has_direct_target && (insn.mnemonic == Mnemonic::BRA || insn.mnemonic == Mnemonic::BSR ||
                                       insn.mnemonic == Mnemonic::Bcc || insn.mnemonic == Mnemonic::DBcc)) {
            insn.target_addr = (cur_pc + insn.target_addr) & 0x00FFFFFFu;
        }
    }

    const u32 next_pc = (cur_pc + insn.length) & 0x00FFFFFFu;
    ctx_.pc = next_pc;

    // Helper for single-eval RMW on memory or register
    auto rmw = [&](const EffectiveAddress& dst, OpSize sz, auto&& fn) {
        if (is_mem_ea(dst.kind)) {
            const u32 ea = eval_ea_addr(dst, sz);
            const u32 cur = is_pc_rel_ea(dst.kind) ? ctx_.prog_read(ea, sz) : ctx_.mem_read(ea, sz);
            ctx_.mem_write(ea, sz, fn(cur));
        } else if (dst.kind == EaKind::DataReg) {
            const u32 cur = ctx_.read_d(dst.reg, sz);
            ctx_.write_d(dst.reg, sz, fn(cur));
        } else if (dst.kind == EaKind::AddrReg) {
            const u32 cur = ctx_.a[dst.reg];
            ctx_.write_a(dst.reg, sz, fn(cur));
        } else if (dst.kind == EaKind::Ccr) {
            ctx_.set_ccr(static_cast<u8>(fn(ctx_.ccr())));
        } else if (dst.kind == EaKind::Sr) {
            ctx_.set_sr(static_cast<u16>(fn(ctx_.sr)));
        }
    };

    u32 cyc = 8u;

    switch (insn.mnemonic) {
        case Mnemonic::NOP:
            cyc = 4u;
            break;

        case Mnemonic::RESET:
            cyc = 132u;
            break;

        case Mnemonic::MOVE: {
            const u32 v = read_ea(insn.src, insn.size);
            write_ea(insn.dst, insn.size, v);
            ctx_.set_nz00(v, insn.size);
            break;
        }

        case Mnemonic::MOVEA: {
            const u32 v = read_ea(insn.src, insn.size);
            ctx_.write_a(insn.dst.reg, insn.size, v);
            break;
        }

        case Mnemonic::MOVEQ:
            ctx_.d[insn.dst.reg] = insn.src.imm;
            ctx_.set_nz00(insn.src.imm, OpSize::Long);
            cyc = 4u;
            break;

        case Mnemonic::MOVEM:
            exec_movem(insn);
            cyc = 24u;
            break;

        case Mnemonic::MOVEP:
            exec_movep(insn);
            cyc = 16u;
            break;

        case Mnemonic::MOVE_FROM_SR:
            write_ea(insn.dst, OpSize::Word, ctx_.sr);
            break;

        case Mnemonic::MOVE_TO_CCR:
            ctx_.set_ccr(static_cast<u8>(read_ea(insn.src, OpSize::Word) & 0xFFu));
            cyc = 12u;
            break;

        case Mnemonic::MOVE_TO_SR:
            ctx_.set_sr(static_cast<u16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu));
            cyc = 12u;
            break;

        case Mnemonic::MOVE_USP:
            if (insn.src.kind == EaKind::Usp) ctx_.a[insn.dst.reg] = ctx_.usp;
            else ctx_.usp = ctx_.a[insn.src.reg];
            cyc = 4u;
            break;

        case Mnemonic::LEA:
            ctx_.a[insn.dst.reg] = eval_ea_addr(insn.src, OpSize::Long);
            break;

        case Mnemonic::PEA:
            ctx_.push32(eval_ea_addr(insn.src, OpSize::Long));
            cyc = 12u;
            break;

        case Mnemonic::EXG: {
            u32& lhs = (insn.src.kind == EaKind::AddrReg) ? ctx_.a[insn.src.reg] : ctx_.d[insn.src.reg];
            u32& rhs = (insn.dst.kind == EaKind::AddrReg) ? ctx_.a[insn.dst.reg] : ctx_.d[insn.dst.reg];
            const u32 tmp = lhs;
            lhs = rhs;
            rhs = tmp;
            cyc = 6u;
            break;
        }

        case Mnemonic::SWAP: {
            const u32 v = (ctx_.d[insn.dst.reg] >> 16) | (ctx_.d[insn.dst.reg] << 16);
            ctx_.d[insn.dst.reg] = v;
            ctx_.set_nz00(v, OpSize::Long);
            cyc = 4u;
            break;
        }

        case Mnemonic::LINK:
            ctx_.push32(ctx_.a[insn.src.reg]);
            ctx_.a[insn.src.reg] = ctx_.a[7];
            ctx_.a[7] += insn.dst.imm;
            cyc = 16u;
            break;

        case Mnemonic::UNLK:
            ctx_.a[7] = ctx_.a[insn.src.reg];
            ctx_.a[insn.src.reg] = ctx_.pop32();
            cyc = 12u;
            break;

        case Mnemonic::ADD:
        case Mnemonic::ADDI:
        case Mnemonic::ADDQ:
            if (insn.dst.kind == EaKind::AddrReg) {
                ctx_.a[insn.dst.reg] += insn.src.imm;
            } else {
                const u32 s = read_ea(insn.src, insn.size);
                rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.add_op(cur, s, insn.size); });
            }
            break;

        case Mnemonic::ADDA: {
            const u32 s = read_ea(insn.src, insn.size);
            if (insn.size == OpSize::Word) {
                ctx_.a[insn.dst.reg] += static_cast<u32>(static_cast<i32>(static_cast<i16>(s & 0xFFFFu)));
            } else {
                ctx_.a[insn.dst.reg] += s;
            }
            break;
        }

        case Mnemonic::ADDX: {
            const u32 s = read_ea(insn.src, insn.size);
            rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.addx_op(cur, s, insn.size); });
            break;
        }

        case Mnemonic::SUB:
        case Mnemonic::SUBI:
        case Mnemonic::SUBQ:
            if (insn.dst.kind == EaKind::AddrReg) {
                ctx_.a[insn.dst.reg] -= insn.src.imm;
            } else {
                const u32 s = read_ea(insn.src, insn.size);
                rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.sub_op(cur, s, insn.size); });
            }
            break;

        case Mnemonic::SUBA: {
            const u32 s = read_ea(insn.src, insn.size);
            if (insn.size == OpSize::Word) {
                ctx_.a[insn.dst.reg] -= static_cast<u32>(static_cast<i32>(static_cast<i16>(s & 0xFFFFu)));
            } else {
                ctx_.a[insn.dst.reg] -= s;
            }
            break;
        }

        case Mnemonic::SUBX: {
            const u32 s = read_ea(insn.src, insn.size);
            rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.subx_op(cur, s, insn.size); });
            break;
        }

        case Mnemonic::CMP:
        case Mnemonic::CMPI:
        case Mnemonic::CMPM: {
            const u32 s = read_ea(insn.src, insn.size);
            const u32 d = read_ea(insn.dst, insn.size);
            ctx_.cmp_op(d, s, insn.size);
            break;
        }

        case Mnemonic::CMPA: {
            const u32 s = read_ea(insn.src, insn.size);
            const u32 s32 = (insn.size == OpSize::Word)
                ? static_cast<u32>(static_cast<i32>(static_cast<i16>(s & 0xFFFFu)))
                : s;
            ctx_.cmp_op(ctx_.a[insn.dst.reg], s32, OpSize::Long);
            break;
        }

        case Mnemonic::MULU:
            ctx_.d[insn.dst.reg] = ctx_.mulu_op(
                static_cast<u16>(ctx_.d[insn.dst.reg] & 0xFFFFu),
                static_cast<u16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu));
            cyc = 54u;
            break;

        case Mnemonic::MULS:
            ctx_.d[insn.dst.reg] = ctx_.muls_op(
                static_cast<i16>(ctx_.d[insn.dst.reg] & 0xFFFFu),
                static_cast<i16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu));
            cyc = 54u;
            break;

        case Mnemonic::DIVU: {
            const u16 s = static_cast<u16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu);
            if (s == 0) ctx_.trap_exception(5u, next_pc);
            else ctx_.d[insn.dst.reg] = ctx_.divu_op(ctx_.d[insn.dst.reg], s);
            cyc = 120u;
            break;
        }

        case Mnemonic::DIVS: {
            const i16 s = static_cast<i16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu);
            if (s == 0) ctx_.trap_exception(5u, next_pc);
            else ctx_.d[insn.dst.reg] = ctx_.divs_op(static_cast<i32>(ctx_.d[insn.dst.reg]), s);
            cyc = 140u;
            break;
        }

        case Mnemonic::NEG:
            rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.neg_op(cur, insn.size); });
            break;

        case Mnemonic::NEGX:
            rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.negx_op(cur, insn.size); });
            break;

        case Mnemonic::CLR:
            write_ea(insn.dst, insn.size, 0u);
            ctx_.set_flags(ctx_.flag_x(), false, true, false, false);
            break;

        case Mnemonic::EXT: {
            const u8 r = insn.dst.reg;
            if (insn.size == OpSize::Word) {
                const u32 v = static_cast<u32>(static_cast<i16>(static_cast<i8>(ctx_.d[r] & 0xFFu))) & 0xFFFFu;
                ctx_.write_d(r, OpSize::Word, v);
                ctx_.set_nz00(v, OpSize::Word);
            } else {
                const u32 v = static_cast<u32>(static_cast<i32>(static_cast<i16>(ctx_.d[r] & 0xFFFFu)));
                ctx_.d[r] = v;
                ctx_.set_nz00(v, OpSize::Long);
            }
            cyc = 4u;
            break;
        }

        case Mnemonic::CHK: {
            const i16 bound = static_cast<i16>(read_ea(insn.src, OpSize::Word) & 0xFFFFu);
            const i16 v = static_cast<i16>(ctx_.d[insn.dst.reg] & 0xFFFFu);
            if (v < 0 || v > bound) {
                ctx_.trap_exception(6u, next_pc);
            }
            break;
        }

        case Mnemonic::ABCD: {
            const u8 s = static_cast<u8>(read_ea(insn.src, OpSize::Byte));
            rmw(insn.dst, OpSize::Byte, [&](u32 cur) { return ctx_.abcd_op(static_cast<u8>(cur), s); });
            break;
        }

        case Mnemonic::SBCD: {
            const u8 s = static_cast<u8>(read_ea(insn.src, OpSize::Byte));
            rmw(insn.dst, OpSize::Byte, [&](u32 cur) { return ctx_.sbcd_op(static_cast<u8>(cur), s); });
            break;
        }

        case Mnemonic::NBCD:
            rmw(insn.dst, OpSize::Byte, [&](u32 cur) { return ctx_.nbcd_op(static_cast<u8>(cur)); });
            break;

        case Mnemonic::AND:
        case Mnemonic::ANDI:
            if (insn.dst.kind == EaKind::Ccr) {
                ctx_.set_ccr(static_cast<u8>(ctx_.ccr() & insn.src.imm));
            } else if (insn.dst.kind == EaKind::Sr) {
                ctx_.set_sr(static_cast<u16>(ctx_.sr & insn.src.imm));
            } else {
                const u32 s = read_ea(insn.src, insn.size);
                rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.and_op(cur, s, insn.size); });
            }
            break;

        case Mnemonic::OR:
        case Mnemonic::ORI:
            if (insn.dst.kind == EaKind::Ccr) {
                ctx_.set_ccr(static_cast<u8>(ctx_.ccr() | insn.src.imm));
            } else if (insn.dst.kind == EaKind::Sr) {
                ctx_.set_sr(static_cast<u16>(ctx_.sr | insn.src.imm));
            } else {
                const u32 s = read_ea(insn.src, insn.size);
                rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.or_op(cur, s, insn.size); });
            }
            break;

        case Mnemonic::EOR:
        case Mnemonic::EORI:
            if (insn.dst.kind == EaKind::Ccr) {
                ctx_.set_ccr(static_cast<u8>(ctx_.ccr() ^ insn.src.imm));
            } else if (insn.dst.kind == EaKind::Sr) {
                ctx_.set_sr(static_cast<u16>(ctx_.sr ^ insn.src.imm));
            } else {
                const u32 s = read_ea(insn.src, insn.size);
                rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.eor_op(cur, s, insn.size); });
            }
            break;

        case Mnemonic::NOT:
            rmw(insn.dst, insn.size, [&](u32 cur) { return ctx_.not_op(cur, insn.size); });
            break;

        case Mnemonic::TST:
            ctx_.set_nz00(read_ea(insn.dst, insn.size), insn.size);
            break;

        case Mnemonic::TAS:
            rmw(insn.dst, OpSize::Byte, [&](u32 cur) {
                ctx_.set_nz00(cur, OpSize::Byte);
                return cur | 0x80u;
            });
            break;

        case Mnemonic::ASL:
        case Mnemonic::ASR:
        case Mnemonic::LSL:
        case Mnemonic::LSR:
        case Mnemonic::ROL:
        case Mnemonic::ROR:
        case Mnemonic::ROXL:
        case Mnemonic::ROXR: {
            const u32 cnt = (insn.src.kind == EaKind::DataReg) ? ctx_.d[insn.src.reg] : insn.src.imm;
            rmw(insn.dst, insn.size, [&](u32 cur) {
                switch (insn.mnemonic) {
                    case Mnemonic::ASL:  return ctx_.asl_op(cur, cnt, insn.size);
                    case Mnemonic::ASR:  return ctx_.asr_op(cur, cnt, insn.size);
                    case Mnemonic::LSL:  return ctx_.lsl_op(cur, cnt, insn.size);
                    case Mnemonic::LSR:  return ctx_.lsr_op(cur, cnt, insn.size);
                    case Mnemonic::ROL:  return ctx_.rol_op(cur, cnt, insn.size);
                    case Mnemonic::ROR:  return ctx_.ror_op(cur, cnt, insn.size);
                    case Mnemonic::ROXL: return ctx_.roxl_op(cur, cnt, insn.size);
                    case Mnemonic::ROXR: return ctx_.roxr_op(cur, cnt, insn.size);
                    default: return cur;
                }
            });
            cyc = 8u + 2u * (cnt & 63u);
            break;
        }

        case Mnemonic::BTST: {
            const bool is_reg = (insn.dst.kind == EaKind::DataReg);
            const u32 b = (insn.src.kind == EaKind::DataReg) ? ctx_.d[insn.src.reg] : insn.src.imm;
            ctx_.btst_op(read_ea(insn.dst, insn.size), b, is_reg);
            break;
        }

        case Mnemonic::BCHG:
        case Mnemonic::BCLR:
        case Mnemonic::BSET: {
            const bool is_reg = (insn.dst.kind == EaKind::DataReg);
            const u32 b = (insn.src.kind == EaKind::DataReg) ? ctx_.d[insn.src.reg] : insn.src.imm;
            rmw(insn.dst, insn.size, [&](u32 cur) {
                if (insn.mnemonic == Mnemonic::BCHG) return ctx_.bchg_op(cur, b, is_reg);
                if (insn.mnemonic == Mnemonic::BCLR) return ctx_.bclr_op(cur, b, is_reg);
                return ctx_.bset_op(cur, b, is_reg);
            });
            break;
        }

        case Mnemonic::Scc:
            write_ea(insn.dst, OpSize::Byte, ctx_.eval_cond(insn.cc) ? 0xFFu : 0x00u);
            break;

        case Mnemonic::DBcc:
            if (!ctx_.eval_cond(insn.cc)) {
                const u16 nv = static_cast<u16>((ctx_.d[insn.src.reg] & 0xFFFFu) - 1u);
                ctx_.write_d(insn.src.reg, OpSize::Word, nv);
                if (nv != 0xFFFFu) {
                    ctx_.pc = insn.target_addr;
                }
            }
            cyc = 10u;
            break;

        case Mnemonic::BRA:
            ctx_.pc = insn.target_addr;
            cyc = 10u;
            break;

        case Mnemonic::Bcc:
            if (ctx_.eval_cond(insn.cc)) {
                ctx_.pc = insn.target_addr;
                cyc = 10u;
            }
            break;

        case Mnemonic::BSR:
            ctx_.push32(next_pc);
            ctx_.pc = insn.target_addr;
            if (trace && trace->enabled) {
                trace->discovered_functions.insert(ctx_.pc);
            }
            cyc = 18u;
            break;

        case Mnemonic::JSR: {
            const u32 tgt = eval_ea_addr(insn.dst, OpSize::Long) & 0x00FFFFFFu;
            ctx_.push32(next_pc);
            ctx_.pc = tgt;
            if (trace && trace->enabled) {
                trace->discovered_functions.insert(tgt);
                if (insn.is_indirect_flow) {
                    trace->indirect_targets.insert(tgt);
                    trace->indirect_edges[cur_pc].insert(tgt);
                }
            }
            cyc = 18u;
            break;
        }

        case Mnemonic::JMP: {
            const u32 tgt = eval_ea_addr(insn.dst, OpSize::Long) & 0x00FFFFFFu;
            ctx_.pc = tgt;
            if (trace && trace->enabled && insn.is_indirect_flow) {
                trace->indirect_targets.insert(tgt);
                trace->discovered_functions.insert(tgt);
                trace->indirect_edges[cur_pc].insert(tgt);
            }
            cyc = 10u;
            break;
        }

        case Mnemonic::RTS:
            ctx_.rts();
            cyc = 16u;
            break;

        case Mnemonic::RTE:
            ctx_.rte();
            cyc = 20u;
            break;

        case Mnemonic::RTR:
            ctx_.rtr();
            cyc = 20u;
            break;

        case Mnemonic::STOP:
            ctx_.set_sr(static_cast<u16>(insn.src.imm & 0xFFFFu));
            ctx_.stopped = true;
            cyc = 4u;
            break;

        case Mnemonic::TRAP:
            ctx_.trap_exception(32u + (insn.src.imm & 0x0Fu), next_pc);
            if (trace && trace->enabled) {
                trace->discovered_functions.insert(ctx_.pc);
            }
            cyc = 34u;
            break;

        case Mnemonic::TRAPV:
            if (ctx_.flag_v()) {
                ctx_.trap_exception(7u, next_pc);
            }
            break;

        case Mnemonic::ILLEGAL:
        case Mnemonic::LINE_A:
        case Mnemonic::LINE_F:
        case Mnemonic::Unknown:
            if (trace && trace->enabled && insn.mnemonic == Mnemonic::Unknown) {
                trace->unknown_insns++;
            }
            ctx_.trap_exception(
                insn.mnemonic == Mnemonic::LINE_A ? 10u
              : insn.mnemonic == Mnemonic::LINE_F ? 11u : 4u,
                cur_pc);
            cyc = 34u;
            break;
    }

    ctx_.cycles += cyc;
    return cyc;
}

u64 M68kInterpreter::run_cycles(u64 cycle_budget, TraceCollector* trace) {
    u64 spent = 0;
    while (spent < cycle_budget) {
        if (pending_irq_mask_ != 0 && service_pending_irq(trace)) {
            spent += 44u;
            continue;
        }
        if (ctx_.stopped) {
            const u64 rem = cycle_budget - spent;
            ctx_.cycles += rem;
            spent += rem;
            break;
        }
        spent += step(trace);
    }
    return spent;
}

} // namespace xmvsf::m68k
