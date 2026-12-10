#include "xmvsf/m68k/recompiler.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace xmvsf::m68k {

namespace {

[[nodiscard]] std::string hex32(u32 v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%08Xu", v);
    return buf;
}

[[nodiscard]] std::string hex24(u32 v) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "0x%06Xu", v & 0x00FFFFFFu);
    return buf;
}

[[nodiscard]] std::string label_name(u32 addr) {
    char buf[24]{};
    std::snprintf(buf, sizeof(buf), "L_%06X", addr & 0x00FFFFFFu);
    return buf;
}

[[nodiscard]] const char* opsize_expr(OpSize sz) noexcept {
    switch (sz) {
        case OpSize::Byte: return "OpSize::Byte";
        case OpSize::Word: return "OpSize::Word";
        case OpSize::Long: return "OpSize::Long";
    }
    return "OpSize::Word";
}

[[nodiscard]] std::string index_expr(const EffectiveAddress& ea) {
    const char* arr = ea.idx_is_addr ? "ctx.a" : "ctx.d";
    char buf[96]{};
    if (ea.idx_is_long) {
        std::snprintf(buf, sizeof(buf), "static_cast<i32>(%s[%u])", arr, ea.idx_reg);
    } else {
        std::snprintf(buf, sizeof(buf), "static_cast<i32>(static_cast<i16>(%s[%u] & 0xFFFFu))", arr, ea.idx_reg);
    }
    return buf;
}

/// Emits a C++ expression computing the effective memory address (for memory-based EAs).
[[nodiscard]] std::string emit_ea_addr(const EffectiveAddress& ea, OpSize sz) {
    char buf[160]{};
    switch (ea.kind) {
        case EaKind::AddrInd:
            std::snprintf(buf, sizeof(buf), "ctx.a[%u]", ea.reg);
            return buf;
        case EaKind::AddrPostInc:
            std::snprintf(buf, sizeof(buf), "ctx.ea_postinc(%u, %s)", ea.reg, opsize_expr(sz));
            return buf;
        case EaKind::AddrPreDec:
            std::snprintf(buf, sizeof(buf), "ctx.ea_predec(%u, %s)", ea.reg, opsize_expr(sz));
            return buf;
        case EaKind::AddrDisp16:
            std::snprintf(buf, sizeof(buf), "static_cast<u32>(ctx.a[%u] + static_cast<u32>(%d))", ea.reg, ea.disp);
            return buf;
        case EaKind::AddrIndex:
            return "static_cast<u32>(ctx.a[" + std::to_string(ea.reg) + "] + static_cast<u32>(" +
                   std::to_string(ea.disp) + ") + static_cast<u32>(" + index_expr(ea) + "))";
        case EaKind::AbsWord:
        case EaKind::AbsLong:
        case EaKind::PcDisp16:
            return hex32(ea.imm);
        case EaKind::PcIndex:
            return "static_cast<u32>(" + hex32(ea.imm) + " + static_cast<u32>(" + index_expr(ea) + "))";
        default:
            return "0u";
    }
}

[[nodiscard]] bool is_memory_ea(EaKind k) noexcept {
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

/// Emits a C++ expression reading a value of size `sz` from `ea`.
[[nodiscard]] std::string emit_ea_read(const EffectiveAddress& ea, OpSize sz) {
    char buf[128]{};
    switch (ea.kind) {
        case EaKind::DataReg:
            std::snprintf(buf, sizeof(buf), "ctx.read_d(%u, %s)", ea.reg, opsize_expr(sz));
            return buf;
        case EaKind::AddrReg:
            if (sz == OpSize::Word) {
                std::snprintf(buf, sizeof(buf), "(ctx.a[%u] & 0xFFFFu)", ea.reg);
            } else {
                std::snprintf(buf, sizeof(buf), "ctx.a[%u]", ea.reg);
            }
            return buf;
        case EaKind::Immediate:
            return hex32(ea.imm);
        case EaKind::Sr:
            return "static_cast<u32>(ctx.sr)";
        case EaKind::Ccr:
            return "static_cast<u32>(ctx.ccr())";
        case EaKind::Usp:
            return "ctx.usp";
        case EaKind::PcDisp16:
        case EaKind::PcIndex:
            // M68k PC-relative reads assert Program Space (FC=Program), decrypted on CPS-2!
            return "ctx.prog_read(" + emit_ea_addr(ea, sz) + ", " + opsize_expr(sz) + ")";
        default:
            return "ctx.mem_read(" + emit_ea_addr(ea, sz) + ", " + opsize_expr(sz) + ")";
    }
}

/// Emits a C++ statement writing `val_expr` to `ea` (computing EA once for memory).
void emit_ea_write(std::ostringstream& os, const EffectiveAddress& ea, OpSize sz, const std::string& val_expr) {
    switch (ea.kind) {
        case EaKind::DataReg:
            os << "    ctx.write_d(" << static_cast<u32>(ea.reg) << ", " << opsize_expr(sz) << ", " << val_expr << ");\n";
            break;
        case EaKind::AddrReg:
            os << "    ctx.write_a(" << static_cast<u32>(ea.reg) << ", " << opsize_expr(sz) << ", " << val_expr << ");\n";
            break;
        case EaKind::Ccr:
            os << "    ctx.set_ccr(static_cast<u8>(" << val_expr << " & 0xFFu));\n";
            break;
        case EaKind::Sr:
            os << "    ctx.set_sr(static_cast<u16>(" << val_expr << " & 0xFFFFu));\n";
            break;
        case EaKind::Usp:
            os << "    ctx.usp = " << val_expr << ";\n";
            break;
        default:
            os << "    ctx.mem_write(" << emit_ea_addr(ea, sz) << ", " << opsize_expr(sz) << ", " << val_expr << ");\n";
            break;
    }
}

/// Emits a read-modify-write helper for unary/binary ops so side-effecting EAs (`(An)+`, `-(An)`) evaluate once.
void emit_rmw(
    std::ostringstream& os,
    const EffectiveAddress& dst,
    OpSize sz,
    const std::string& compute_expr_using_cur) {
    if (is_memory_ea(dst.kind)) {
        os << "    { const u32 ea = " << emit_ea_addr(dst, sz) << "; "
           << "const u32 cur = ctx.mem_read(ea, " << opsize_expr(sz) << "); "
           << "ctx.mem_write(ea, " << opsize_expr(sz) << ", " << compute_expr_using_cur << "); }\n";
    } else if (dst.kind == EaKind::DataReg) {
        os << "    { const u32 cur = ctx.read_d(" << static_cast<u32>(dst.reg) << ", " << opsize_expr(sz) << "); "
           << "ctx.write_d(" << static_cast<u32>(dst.reg) << ", " << opsize_expr(sz) << ", " << compute_expr_using_cur << "); }\n";
    } else if (dst.kind == EaKind::AddrReg) {
        os << "    { const u32 cur = ctx.a[" << static_cast<u32>(dst.reg) << "]; "
           << "ctx.write_a(" << static_cast<u32>(dst.reg) << ", " << opsize_expr(sz) << ", " << compute_expr_using_cur << "); }\n";
    } else if (dst.kind == EaKind::Ccr) {
        os << "    { const u32 cur = ctx.ccr(); ctx.set_ccr(static_cast<u8>(" << compute_expr_using_cur << ")); }\n";
    } else if (dst.kind == EaKind::Sr) {
        os << "    { const u32 cur = ctx.sr; ctx.set_sr(static_cast<u16>(" << compute_expr_using_cur << ")); }\n";
    }
}

void emit_movem(std::ostringstream& os, const DecodedInsn& insn) {
    const u32 step = (insn.size == OpSize::Long) ? 4u : 2u;
    const u16 mask = static_cast<u16>(insn.movem_mem_to_reg ? insn.dst.imm : insn.src.imm);
    const auto& mem = insn.movem_mem_to_reg ? insn.src : insn.dst;

    if (!insn.movem_mem_to_reg) {
        // Register -> Memory
        if (mem.kind == EaKind::AddrPreDec) {
            // Pre-decrement order: bit 0 = A7 .. bit 7 = A0, bit 8 = D7 .. bit 15 = D0
            os << "    { u32 addr = ctx.a[" << static_cast<u32>(mem.reg) << "];\n";
            for (int b = 0; b < 16; ++b) {
                if ((mask & (1u << b)) == 0) continue;
                const int r = 15 - b;
                os << "      addr -= " << step << "u; ctx.mem_write(addr, " << opsize_expr(insn.size) << ", "
                   << (r < 8 ? ("ctx.d[" + std::to_string(r) + "]") : ("ctx.a[" + std::to_string(r - 8) + "]"))
                   << ");\n";
            }
            os << "      ctx.a[" << static_cast<u32>(mem.reg) << "] = addr; }\n";
        } else {
            os << "    { u32 addr = " << emit_ea_addr(mem, insn.size) << ";\n";
            for (int b = 0; b < 16; ++b) {
                if ((mask & (1u << b)) == 0) continue;
                os << "      ctx.mem_write(addr, " << opsize_expr(insn.size) << ", "
                   << (b < 8 ? ("ctx.d[" + std::to_string(b) + "]") : ("ctx.a[" + std::to_string(b - 8) + "]"))
                   << "); addr += " << step << "u;\n";
            }
            os << "    }\n";
        }
    } else {
        // Memory -> Register (word transfers sign-extend to 32-bit for BOTH Dn and An)
        const bool is_postinc = (mem.kind == EaKind::AddrPostInc);
        os << "    { u32 addr = "
           << (is_postinc ? ("ctx.a[" + std::to_string(mem.reg) + "]") : emit_ea_addr(mem, insn.size))
           << ";\n";
        for (int b = 0; b < 16; ++b) {
            if ((mask & (1u << b)) == 0) continue;
            std::string val = (insn.size == OpSize::Word)
                ? "static_cast<u32>(static_cast<i32>(static_cast<i16>(ctx.mem_r16(addr))))"
                : "ctx.mem_r32(addr)";
            if (b < 8) {
                os << "      ctx.d[" << b << "] = " << val << "; addr += " << step << "u;\n";
            } else {
                os << "      ctx.a[" << (b - 8) << "] = " << val << "; addr += " << step << "u;\n";
            }
        }
        if (is_postinc) {
            os << "      ctx.a[" << static_cast<u32>(mem.reg) << "] = addr;\n";
        }
        os << "    }\n";
    }
}

void emit_movep(std::ostringstream& os, const DecodedInsn& insn) {
    const bool to_mem = (insn.src.kind == EaKind::DataReg);
    const auto& mem = to_mem ? insn.dst : insn.src;
    const u8 dreg = to_mem ? insn.src.reg : insn.dst.reg;
    const std::string base = emit_ea_addr(mem, OpSize::Byte);

    if (to_mem) {
        if (insn.size == OpSize::Long) {
            os << "    { const u32 a = " << base << "; const u32 v = ctx.d[" << static_cast<u32>(dreg) << "]; "
               << "ctx.mem_w8(a, static_cast<u8>(v >> 24)); ctx.mem_w8(a + 2u, static_cast<u8>(v >> 16)); "
               << "ctx.mem_w8(a + 4u, static_cast<u8>(v >> 8)); ctx.mem_w8(a + 6u, static_cast<u8>(v)); }\n";
        } else {
            os << "    { const u32 a = " << base << "; const u32 v = ctx.d[" << static_cast<u32>(dreg) << "]; "
               << "ctx.mem_w8(a, static_cast<u8>(v >> 8)); ctx.mem_w8(a + 2u, static_cast<u8>(v)); }\n";
        }
    } else {
        if (insn.size == OpSize::Long) {
            os << "    { const u32 a = " << base << "; "
               << "ctx.d[" << static_cast<u32>(dreg) << "] = "
               << "(static_cast<u32>(ctx.mem_r8(a)) << 24) | (static_cast<u32>(ctx.mem_r8(a + 2u)) << 16) | "
               << "(static_cast<u32>(ctx.mem_r8(a + 4u)) << 8) | static_cast<u32>(ctx.mem_r8(a + 6u)); }\n";
        } else {
            os << "    { const u32 a = " << base << "; "
               << "ctx.write_d(" << static_cast<u32>(dreg) << ", OpSize::Word, "
               << "(static_cast<u32>(ctx.mem_r8(a)) << 8) | static_cast<u32>(ctx.mem_r8(a + 2u))); }\n";
        }
    }
}

bool emit_instruction(
    std::ostringstream& os,
    const FunctionCfg& fn,
    const DecodedInsn& insn,
    const CfgAnalysis& cfg,
    const std::unordered_map<u32, const JumpTableInfo*>& jt_by_addr,
    bool emit_comments) {
    if (emit_comments) {
        char hdr[160]{};
        std::snprintf(hdr, sizeof(hdr), "    /* %06X: %s */\n", insn.addr, format_insn(insn).c_str());
        os << hdr;
    }

    const u32 next_pc = insn.addr + insn.length;

    switch (insn.mnemonic) {
        case Mnemonic::NOP:
            os << "    ;\n";
            return true;

        case Mnemonic::RESET:
            os << "    /* RESET peripheral line (no-op in HAL) */\n";
            return true;

        case Mnemonic::MOVE: {
            os << "    { const u32 v = " << emit_ea_read(insn.src, insn.size) << "; ";
            if (is_memory_ea(insn.dst.kind)) {
                os << "ctx.mem_write(" << emit_ea_addr(insn.dst, insn.size) << ", " << opsize_expr(insn.size) << ", v); ";
            } else {
                os << "ctx.write_d(" << static_cast<u32>(insn.dst.reg) << ", " << opsize_expr(insn.size) << ", v); ";
            }
            os << "ctx.set_nz00(v, " << opsize_expr(insn.size) << "); }\n";
            return true;
        }

        case Mnemonic::MOVEA: {
            os << "    ctx.write_a(" << static_cast<u32>(insn.dst.reg) << ", " << opsize_expr(insn.size)
               << ", " << emit_ea_read(insn.src, insn.size) << ");\n";
            return true;
        }

        case Mnemonic::MOVEQ: {
            os << "    ctx.d[" << static_cast<u32>(insn.dst.reg) << "] = " << hex32(insn.src.imm)
               << "; ctx.set_nz00(" << hex32(insn.src.imm) << ", OpSize::Long);\n";
            return true;
        }

        case Mnemonic::MOVEM:
            emit_movem(os, insn);
            return true;

        case Mnemonic::MOVEP:
            emit_movep(os, insn);
            return true;

        case Mnemonic::MOVE_FROM_SR:
            emit_ea_write(os, insn.dst, OpSize::Word, "ctx.sr");
            return true;

        case Mnemonic::MOVE_TO_CCR:
            os << "    ctx.set_ccr(static_cast<u8>(" << emit_ea_read(insn.src, OpSize::Word) << " & 0xFFu));\n";
            return true;

        case Mnemonic::MOVE_TO_SR:
            os << "    ctx.set_sr(static_cast<u16>(" << emit_ea_read(insn.src, OpSize::Word)
               << " & 0xFFFFu)); ctx.service_pending_irq(" << hex24(next_pc)
               << "); if (ctx.yield_requested) return;\n";
            return true;

        case Mnemonic::MOVE_USP:
            if (insn.src.kind == EaKind::Usp) {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] = ctx.usp;\n";
            } else {
                os << "    ctx.usp = ctx.a[" << static_cast<u32>(insn.src.reg) << "];\n";
            }
            return true;

        case Mnemonic::LEA:
            os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] = " << emit_ea_addr(insn.src, OpSize::Long) << ";\n";
            return true;

        case Mnemonic::PEA:
            os << "    ctx.push32(" << emit_ea_addr(insn.src, OpSize::Long) << ");\n";
            return true;

        case Mnemonic::EXG: {
            const std::string lhs = (insn.src.kind == EaKind::AddrReg)
                ? ("ctx.a[" + std::to_string(insn.src.reg) + "]")
                : ("ctx.d[" + std::to_string(insn.src.reg) + "]");
            const std::string rhs = (insn.dst.kind == EaKind::AddrReg)
                ? ("ctx.a[" + std::to_string(insn.dst.reg) + "]")
                : ("ctx.d[" + std::to_string(insn.dst.reg) + "]");
            os << "    { const u32 tmp = " << lhs << "; " << lhs << " = " << rhs << "; " << rhs << " = tmp; }\n";
            return true;
        }

        case Mnemonic::SWAP: {
            const u32 r = insn.dst.reg;
            os << "    { const u32 v = (ctx.d[" << r << "] >> 16) | (ctx.d[" << r << "] << 16); "
               << "ctx.d[" << r << "] = v; ctx.set_nz00(v, OpSize::Long); }\n";
            return true;
        }

        case Mnemonic::LINK: {
            const u32 r = insn.src.reg;
            os << "    ctx.push32(ctx.a[" << r << "]); ctx.a[" << r << "] = ctx.a[7]; "
               << "ctx.a[7] += " << hex32(insn.dst.imm) << ";\n";
            return true;
        }

        case Mnemonic::UNLK: {
            const u32 r = insn.src.reg;
            os << "    ctx.a[7] = ctx.a[" << r << "]; ctx.a[" << r << "] = ctx.pop32();\n";
            return true;
        }

        case Mnemonic::ADD:
        case Mnemonic::ADDI:
        case Mnemonic::ADDQ: {
            if (insn.dst.kind == EaKind::AddrReg) {
                // ADDQ to An does not modify CCR and operates on all 32 bits!
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] += " << hex32(insn.src.imm) << ";\n";
                return true;
            }
            const std::string src_v = emit_ea_read(insn.src, insn.size);
            os << "    { const u32 s = " << src_v << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.add_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::ADDA: {
            if (insn.size == OpSize::Word) {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg)
                   << "] += static_cast<u32>(static_cast<i32>(static_cast<i16>("
                   << emit_ea_read(insn.src, OpSize::Word) << ")));\n";
            } else {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] += "
                   << emit_ea_read(insn.src, OpSize::Long) << ";\n";
            }
            return true;
        }

        case Mnemonic::ADDX: {
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size) << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.addx_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::SUB:
        case Mnemonic::SUBI:
        case Mnemonic::SUBQ: {
            if (insn.dst.kind == EaKind::AddrReg) {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] -= " << hex32(insn.src.imm) << ";\n";
                return true;
            }
            const std::string src_v = emit_ea_read(insn.src, insn.size);
            os << "    { const u32 s = " << src_v << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.sub_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::SUBA: {
            if (insn.size == OpSize::Word) {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg)
                   << "] -= static_cast<u32>(static_cast<i32>(static_cast<i16>("
                   << emit_ea_read(insn.src, OpSize::Word) << ")));\n";
            } else {
                os << "    ctx.a[" << static_cast<u32>(insn.dst.reg) << "] -= "
                   << emit_ea_read(insn.src, OpSize::Long) << ";\n";
            }
            return true;
        }

        case Mnemonic::SUBX: {
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size) << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.subx_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::CMP:
        case Mnemonic::CMPI:
        case Mnemonic::CMPM: {
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size)
               << "; const u32 d = " << emit_ea_read(insn.dst, insn.size)
               << "; ctx.cmp_op(d, s, " << opsize_expr(insn.size) << "); }\n";
            return true;
        }

        case Mnemonic::CMPA: {
            if (insn.size == OpSize::Word) {
                os << "    ctx.cmp_op(ctx.a[" << static_cast<u32>(insn.dst.reg)
                   << "], static_cast<u32>(static_cast<i32>(static_cast<i16>("
                   << emit_ea_read(insn.src, OpSize::Word) << "))), OpSize::Long);\n";
            } else {
                os << "    ctx.cmp_op(ctx.a[" << static_cast<u32>(insn.dst.reg) << "], "
                   << emit_ea_read(insn.src, OpSize::Long) << ", OpSize::Long);\n";
            }
            return true;
        }

        case Mnemonic::MULU:
            os << "    ctx.d[" << static_cast<u32>(insn.dst.reg) << "] = ctx.mulu_op(static_cast<u16>(ctx.d["
               << static_cast<u32>(insn.dst.reg) << "] & 0xFFFFu), static_cast<u16>("
               << emit_ea_read(insn.src, OpSize::Word) << "));\n";
            return true;

        case Mnemonic::MULS:
            os << "    ctx.d[" << static_cast<u32>(insn.dst.reg) << "] = ctx.muls_op(static_cast<i16>(ctx.d["
               << static_cast<u32>(insn.dst.reg) << "] & 0xFFFFu), static_cast<i16>("
               << emit_ea_read(insn.src, OpSize::Word) << "));\n";
            return true;

        case Mnemonic::DIVU:
            // Long divide: account cycles and allow a pending IRQ (e.g. VBlank calling the RNG)
            // to be taken before the next instruction, matching the interpreter/hardware order.
            os << "    ctx.d[" << static_cast<u32>(insn.dst.reg) << "] = ctx.divu_op(ctx.d["
               << static_cast<u32>(insn.dst.reg) << "], static_cast<u16>("
               << emit_ea_read(insn.src, OpSize::Word) << ")); ctx.check_budget(" << hex24(next_pc)
               << ", 120u); if (ctx.yield_requested) return;\n";
            return true;

        case Mnemonic::DIVS:
            os << "    ctx.d[" << static_cast<u32>(insn.dst.reg) << "] = ctx.divs_op(static_cast<i32>(ctx.d["
               << static_cast<u32>(insn.dst.reg) << "]), static_cast<i16>("
               << emit_ea_read(insn.src, OpSize::Word) << ")); ctx.check_budget(" << hex24(next_pc)
               << ", 140u); if (ctx.yield_requested) return;\n";
            return true;

        case Mnemonic::NEG:
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.neg_op(cur, ") + opsize_expr(insn.size) + ")");
            return true;

        case Mnemonic::NEGX:
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.negx_op(cur, ") + opsize_expr(insn.size) + ")");
            return true;

        case Mnemonic::CLR:
            emit_ea_write(os, insn.dst, insn.size, "0u");
            os << "    ctx.set_flags(ctx.flag_x(), false, true, false, false);\n";
            return true;

        case Mnemonic::EXT: {
            const u32 r = insn.dst.reg;
            if (insn.size == OpSize::Word) {
                os << "    { const u32 v = static_cast<u32>(static_cast<i16>(static_cast<i8>(ctx.d[" << r << "] & 0xFFu))) & 0xFFFFu; "
                   << "ctx.write_d(" << r << ", OpSize::Word, v); ctx.set_nz00(v, OpSize::Word); }\n";
            } else {
                os << "    { const u32 v = static_cast<u32>(static_cast<i32>(static_cast<i16>(ctx.d[" << r << "] & 0xFFFFu))); "
                   << "ctx.d[" << r << "] = v; ctx.set_nz00(v, OpSize::Long); }\n";
            }
            return true;
        }

        case Mnemonic::CHK:
            os << "    { const i16 bound = static_cast<i16>(" << emit_ea_read(insn.src, OpSize::Word)
               << "); const i16 v = static_cast<i16>(ctx.d[" << static_cast<u32>(insn.dst.reg) << "] & 0xFFFFu); "
               << "if (v < 0 || v > bound) { ctx.trap_exception(6u, " << hex24(next_pc) << "); return; } }\n";
            return true;

        case Mnemonic::ABCD:
            os << "    { const u8 s = static_cast<u8>(" << emit_ea_read(insn.src, OpSize::Byte) << ");\n";
            emit_rmw(os, insn.dst, OpSize::Byte, "ctx.abcd_op(static_cast<u8>(cur), s)");
            os << "    }\n";
            return true;

        case Mnemonic::SBCD:
            os << "    { const u8 s = static_cast<u8>(" << emit_ea_read(insn.src, OpSize::Byte) << ");\n";
            emit_rmw(os, insn.dst, OpSize::Byte, "ctx.sbcd_op(static_cast<u8>(cur), s)");
            os << "    }\n";
            return true;

        case Mnemonic::NBCD:
            emit_rmw(os, insn.dst, OpSize::Byte, "ctx.nbcd_op(static_cast<u8>(cur))");
            return true;

        case Mnemonic::AND:
        case Mnemonic::ANDI:
            if (insn.dst.kind == EaKind::Ccr) {
                os << "    ctx.set_ccr(static_cast<u8>(ctx.ccr() & " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            if (insn.dst.kind == EaKind::Sr) {
                os << "    ctx.set_sr(static_cast<u16>(ctx.sr & " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size) << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.and_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;

        case Mnemonic::OR:
        case Mnemonic::ORI:
            if (insn.dst.kind == EaKind::Ccr) {
                os << "    ctx.set_ccr(static_cast<u8>(ctx.ccr() | " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            if (insn.dst.kind == EaKind::Sr) {
                os << "    ctx.set_sr(static_cast<u16>(ctx.sr | " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size) << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.or_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;

        case Mnemonic::EOR:
        case Mnemonic::EORI:
            if (insn.dst.kind == EaKind::Ccr) {
                os << "    ctx.set_ccr(static_cast<u8>(ctx.ccr() ^ " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            if (insn.dst.kind == EaKind::Sr) {
                os << "    ctx.set_sr(static_cast<u16>(ctx.sr ^ " << hex32(insn.src.imm) << "));\n";
                return true;
            }
            os << "    { const u32 s = " << emit_ea_read(insn.src, insn.size) << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.eor_op(cur, s, ") + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;

        case Mnemonic::NOT:
            emit_rmw(os, insn.dst, insn.size, std::string("ctx.not_op(cur, ") + opsize_expr(insn.size) + ")");
            return true;

        case Mnemonic::TST:
            os << "    ctx.set_nz00(" << emit_ea_read(insn.dst, insn.size) << ", " << opsize_expr(insn.size) << ");\n";
            return true;

        case Mnemonic::TAS:
            emit_rmw(os, insn.dst, OpSize::Byte, "(ctx.set_nz00(cur, OpSize::Byte), (cur | 0x80u))");
            return true;

        case Mnemonic::ASL:
        case Mnemonic::ASR:
        case Mnemonic::LSL:
        case Mnemonic::LSR:
        case Mnemonic::ROL:
        case Mnemonic::ROR:
        case Mnemonic::ROXL:
        case Mnemonic::ROXR: {
            const char* fn_name = nullptr;
            switch (insn.mnemonic) {
                case Mnemonic::ASL:  fn_name = "ctx.asl_op"; break;
                case Mnemonic::ASR:  fn_name = "ctx.asr_op"; break;
                case Mnemonic::LSL:  fn_name = "ctx.lsl_op"; break;
                case Mnemonic::LSR:  fn_name = "ctx.lsr_op"; break;
                case Mnemonic::ROL:  fn_name = "ctx.rol_op"; break;
                case Mnemonic::ROR:  fn_name = "ctx.ror_op"; break;
                case Mnemonic::ROXL: fn_name = "ctx.roxl_op"; break;
                case Mnemonic::ROXR: fn_name = "ctx.roxr_op"; break;
                default: break;
            }
            const std::string cnt = (insn.src.kind == EaKind::DataReg)
                ? ("ctx.d[" + std::to_string(insn.src.reg) + "]")
                : hex32(insn.src.imm);
            os << "    { const u32 cnt = " << cnt << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string(fn_name) + "(cur, cnt, " + opsize_expr(insn.size) + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::BTST: {
            const bool is_reg = (insn.dst.kind == EaKind::DataReg);
            const std::string b = (insn.src.kind == EaKind::DataReg)
                ? ("ctx.d[" + std::to_string(insn.src.reg) + "]")
                : hex32(insn.src.imm);
            os << "    ctx.btst_op(" << emit_ea_read(insn.dst, insn.size) << ", " << b
               << ", " << (is_reg ? "true" : "false") << ");\n";
            return true;
        }

        case Mnemonic::BCHG:
        case Mnemonic::BCLR:
        case Mnemonic::BSET: {
            const char* op_fn = (insn.mnemonic == Mnemonic::BCHG) ? "ctx.bchg_op"
                              : (insn.mnemonic == Mnemonic::BCLR) ? "ctx.bclr_op"
                                                                  : "ctx.bset_op";
            const bool is_reg = (insn.dst.kind == EaKind::DataReg);
            const std::string b = (insn.src.kind == EaKind::DataReg)
                ? ("ctx.d[" + std::to_string(insn.src.reg) + "]")
                : hex32(insn.src.imm);
            os << "    { const u32 b = " << b << ";\n";
            emit_rmw(os, insn.dst, insn.size, std::string(op_fn) + "(cur, b, " + (is_reg ? "true" : "false") + ")");
            os << "    }\n";
            return true;
        }

        case Mnemonic::Scc:
            emit_ea_write(os, insn.dst, OpSize::Byte,
                "ctx.eval_cond(" + std::to_string(insn.cc) + "u) ? 0xFFu : 0x00u");
            return true;

        case Mnemonic::DBcc: {
            const u32 r = insn.src.reg;
            const bool is_back = (insn.target_addr <= insn.addr);
            if (fn.instructions.count(insn.target_addr)) {
                os << "    if (!ctx.eval_cond(" << static_cast<u32>(insn.cc) << "u)) { "
                   << "const u16 nv = static_cast<u16>((ctx.d[" << r << "] & 0xFFFFu) - 1u); "
                   << "ctx.write_d(" << r << ", OpSize::Word, nv); "
                   << "if (nv != 0xFFFFu) { ";
                if (is_back) {
                    os << "ctx.check_budget(" << hex24(insn.target_addr) << ", 16u); if (ctx.yield_requested) return; ";
                }
                os << "goto " << label_name(insn.target_addr) << "; } }\n";
            } else {
                os << "    if (!ctx.eval_cond(" << static_cast<u32>(insn.cc) << "u)) { "
                   << "const u16 nv = static_cast<u16>((ctx.d[" << r << "] & 0xFFFFu) - 1u); "
                   << "ctx.write_d(" << r << ", OpSize::Word, nv); "
                   << "if (nv != 0xFFFFu) { ctx.dispatch_indirect(" << hex24(insn.target_addr) << "); return; } }\n";
            }
            return true;
        }

        case Mnemonic::BRA:
            if (fn.instructions.count(insn.target_addr)) {
                if (insn.target_addr <= insn.addr) {
                    os << "    ctx.check_budget(" << hex24(insn.target_addr)
                       << ", 24u); if (ctx.yield_requested) return;\n";
                }
                os << "    goto " << label_name(insn.target_addr) << ";\n";
            } else if (auto it = cfg.functions.find(insn.target_addr); it != cfg.functions.end()) {
                os << "    ctx.native_calls++; " << it->second.name << "(ctx); return;\n";
            } else {
                os << "    ctx.dispatch_indirect(" << hex24(insn.target_addr) << "); return;\n";
            }
            return true;

        case Mnemonic::Bcc:
            if (fn.instructions.count(insn.target_addr)) {
                if (insn.target_addr <= insn.addr) {
                    os << "    if (ctx.eval_cond(" << static_cast<u32>(insn.cc) << "u)) { "
                       << "ctx.check_budget(" << hex24(insn.target_addr)
                       << ", 16u); if (ctx.yield_requested) return; goto "
                       << label_name(insn.target_addr) << "; }\n";
                } else {
                    os << "    if (ctx.eval_cond(" << static_cast<u32>(insn.cc) << "u)) goto "
                       << label_name(insn.target_addr) << ";\n";
                }
            } else {
                os << "    if (ctx.eval_cond(" << static_cast<u32>(insn.cc) << "u)) { ctx.dispatch_indirect("
                   << hex24(insn.target_addr) << "); return; }\n";
            }
            return true;

        case Mnemonic::BSR:
        case Mnemonic::JSR: {
            if (insn.has_direct_target) {
                if (auto it = cfg.functions.find(insn.target_addr); it != cfg.functions.end()) {
                    os << "    ctx.cycles += 18u; ctx.native_calls++; ctx.push32(" << hex24(next_pc) << "); "
                       << it->second.name << "(ctx); if (ctx.yield_requested || ctx.pc != " << hex24(next_pc) << ") return;\n";
                } else {
                    os << "    ctx.cycles += 18u; ctx.push32(" << hex24(next_pc) << "); ctx.dispatch_indirect("
                       << hex24(insn.target_addr) << "); if (ctx.yield_requested || ctx.pc != " << hex24(next_pc) << ") return;\n";
                }
            } else {
                os << "    { const u32 tgt = " << emit_ea_addr(insn.dst, OpSize::Long)
                   << " & 0x00FFFFFFu; ctx.cycles += 18u; ctx.push32(" << hex24(next_pc)
                   << "); ctx.dispatch_indirect(tgt); if (ctx.yield_requested || ctx.pc != " << hex24(next_pc) << ") return; }\n";
            }
            return true;
        }

        case Mnemonic::JMP: {
            // Collect any local PEA return labels in this function (Capcom coroutine scheduler pattern!)
            std::vector<u32> pea_labels;
            for (const auto& [a, ci] : fn.instructions) {
                if (ci.mnemonic == Mnemonic::PEA && ci.src.kind == EaKind::PcDisp16) {
                    const u32 r = ci.src.imm & 0x00FFFFFFu;
                    if (fn.instructions.count(r)) pea_labels.push_back(r);
                }
            }
            auto emit_post_dispatch_return = [&]() {
                if (!pea_labels.empty()) {
                    os << "      while (!ctx.yield_requested) {\n";
                    for (u32 lbl : pea_labels) {
                        os << "        if (ctx.pc == " << hex24(lbl) << ") goto " << label_name(lbl) << ";\n";
                    }
                    os << "        if (ctx.pc == 0u) return;\n"
                       << "        ctx.dispatch_indirect(ctx.pc);\n"
                       << "      }\n"
                       << "      return;\n";
                } else {
                    os << "      return;\n";
                }
            };

            if (insn.has_direct_target) {
                if (fn.instructions.count(insn.target_addr)) {
                    if (insn.target_addr <= insn.addr) {
                        os << "    ctx.check_budget(" << hex24(insn.target_addr)
                           << ", 16u); if (ctx.yield_requested) return;\n";
                    }
                    os << "    goto " << label_name(insn.target_addr) << ";\n";
                } else if (auto it = cfg.functions.find(insn.target_addr); it != cfg.functions.end()) {
                    os << "    ctx.native_calls++; " << it->second.name << "(ctx);\n";
                    emit_post_dispatch_return();
                } else {
                    os << "    ctx.dispatch_indirect(" << hex24(insn.target_addr) << ");\n";
                    emit_post_dispatch_return();
                }
            } else {
                os << "    { const u32 tgt = " << emit_ea_addr(insn.dst, OpSize::Long) << " & 0x00FFFFFFu;\n";
                if (auto jt_it = jt_by_addr.find(insn.addr); jt_it != jt_by_addr.end()) {
                    os << "      switch (tgt) {\n";
                    std::unordered_set<u32> emitted_cases;
                    for (u32 tgt : jt_it->second->targets) {
                        if (emitted_cases.insert(tgt).second && fn.instructions.count(tgt)) {
                            os << "        case " << hex24(tgt) << ": goto " << label_name(tgt) << ";\n";
                        }
                    }
                    os << "        default: ctx.dispatch_indirect(tgt); break;\n"
                       << "      }\n";
                } else {
                    os << "      ctx.dispatch_indirect(tgt);\n";
                }
                emit_post_dispatch_return();
                os << "    }\n";
            }
            return true;
        }

        case Mnemonic::RTS:
            os << "    ctx.cycles += 16u; ctx.rts(); return;\n";
            return true;

        case Mnemonic::RTE:
            os << "    ctx.cycles += 20u; ctx.rte(); return;\n";
            return true;

        case Mnemonic::RTR:
            os << "    ctx.cycles += 20u; ctx.rtr(); return;\n";
            return true;

        case Mnemonic::STOP:
            os << "    ctx.exec_stop(static_cast<u16>(" << hex32(insn.src.imm & 0xFFFFu) << "), "
               << hex24(next_pc) << "); if (ctx.yield_requested) return;\n";
            return true;

        case Mnemonic::TRAP:
            os << "    ctx.trap_exception(" << (32u + (insn.src.imm & 0x0Fu)) << "u, " << hex24(next_pc)
               << "); ctx.dispatch_indirect(ctx.pc); if (ctx.yield_requested || ctx.pc != " << hex24(next_pc) << ") return;\n";
            return true;

        case Mnemonic::TRAPV:
            os << "    if (ctx.flag_v()) { ctx.trap_exception(7u, " << hex24(next_pc) << "); return; }\n";
            return true;

        case Mnemonic::ILLEGAL:
        case Mnemonic::LINE_A:
        case Mnemonic::LINE_F:
        case Mnemonic::Unknown:
            os << "    ctx.trap_exception("
               << (insn.mnemonic == Mnemonic::LINE_A ? "10u"
                 : insn.mnemonic == Mnemonic::LINE_F ? "11u" : "4u")
               << ", " << hex24(insn.addr) << "); return;\n";
            return insn.mnemonic != Mnemonic::Unknown;
    }
    return false;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\' || c == '"') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

} // namespace

RecompileResult emit_cpp20_recompilation(
    const CfgAnalysis& cfg,
    const RecompileOptions& options) {
    RecompileResult res{};
    if (options.output_dir.empty()) {
        res.error = "output_dir is empty";
        return res;
    }

    std::error_code ec;
    std::filesystem::create_directories(options.output_dir, ec);
    if (ec) {
        res.error = "failed to create output_dir: " + ec.message();
        return res;
    }

    // Index jump tables by jump instruction address
    std::unordered_map<u32, const JumpTableInfo*> jt_by_addr;
    for (const auto& jt : cfg.jump_tables) {
        jt_by_addr[jt.jump_insn_addr] = &jt;
    }

    // 1. Emit recomp_funcs.hpp
    {
        std::ofstream hdr(options.output_dir / "recomp_funcs.hpp");
        if (!hdr) {
            res.error = "failed to open recomp_funcs.hpp";
            return res;
        }
        hdr << "#pragma once\n\n"
            << "#include \"xmvsf/m68k/cpu_context.hpp\"\n"
            << "#include <unordered_map>\n\n"
            << "namespace xmvsf::recomp {\n\n"
            << "using xmvsf::m68k::M68kContext;\n"
            << "using xmvsf::m68k::OpSize;\n"
            << "using xmvsf::m68k::RecompFn;\n\n";

        for (const auto& [addr, fn] : cfg.functions) {
            hdr << "void " << fn.name << "(M68kContext& ctx);\n";
        }
        hdr << "\n[[nodiscard]] std::unordered_map<xmvsf::u32, RecompFn> build_dispatch_table();\n\n"
            << "} // namespace xmvsf::recomp\n";
        res.files_written++;
    }

    // 2. Remove stale recomp_part_XX.cpp from previous runs before emitting new translation units
    {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(options.output_dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (name.rfind("recomp_part_", 0) == 0 && name.size() > 4 &&
                name.compare(name.size() - 4, 4, ".cpp") == 0) {
                std::filesystem::remove(entry.path(), ec);
            }
        }
    }

    // 3. Emit chunked translation units (recomp_part_XX.cpp)
    std::vector<const FunctionCfg*> fn_list;
    fn_list.reserve(cfg.functions.size());
    for (const auto& [addr, fn] : cfg.functions) {
        fn_list.push_back(&fn);
    }

    const std::size_t chunk_sz = (options.functions_per_tu == 0) ? 150u : options.functions_per_tu;
    const std::size_t num_parts = (fn_list.size() + chunk_sz - 1u) / chunk_sz;

    for (std::size_t p = 0; p < num_parts; ++p) {
        char fname[64]{};
        std::snprintf(fname, sizeof(fname), "recomp_part_%02zu.cpp", p);
        std::ofstream tu(options.output_dir / fname);
        if (!tu) {
            res.error = std::string("failed to open ") + fname;
            return res;
        }

        tu << "#include \"recomp_funcs.hpp\"\n\n"
           << "namespace xmvsf::recomp {\n\n";

        const std::size_t begin = p * chunk_sz;
        const std::size_t end = std::min(begin + chunk_sz, fn_list.size());

        for (std::size_t i = begin; i < end; ++i) {
            const FunctionCfg& fn = *fn_list[i];

            // Pre-compute which labels are actually referenced by gotos in this function
            // (prevents -Wunused-label warnings in generated C++20)
            std::unordered_set<u32> referenced_labels;
            if (!fn.instructions.empty() && fn.instructions.begin()->first != fn.entry_addr) {
                referenced_labels.insert(fn.entry_addr);
            }
            for (auto it = fn.instructions.begin(); it != fn.instructions.end(); ++it) {
                const DecodedInsn& insn = it->second;
                if ((insn.mnemonic == Mnemonic::BRA || insn.mnemonic == Mnemonic::Bcc ||
                     insn.mnemonic == Mnemonic::DBcc || (insn.mnemonic == Mnemonic::JMP && insn.has_direct_target)) &&
                    fn.instructions.count(insn.target_addr)) {
                    referenced_labels.insert(insn.target_addr);
                }
                if (insn.mnemonic == Mnemonic::PEA && insn.src.kind == EaKind::PcDisp16) {
                    const u32 r = insn.src.imm & 0x00FFFFFFu;
                    if (fn.instructions.count(r)) referenced_labels.insert(r);
                }
                if (insn.mnemonic == Mnemonic::JMP && !insn.has_direct_target) {
                    if (auto jt_it = jt_by_addr.find(insn.addr); jt_it != jt_by_addr.end()) {
                        for (u32 tgt : jt_it->second->targets) {
                            if (fn.instructions.count(tgt)) referenced_labels.insert(tgt);
                        }
                    }
                }
                // Check non-contiguous fallthrough across basic blocks
                const bool can_fall = (insn.flow == FlowKind::Fallthrough ||
                                       insn.flow == FlowKind::ConditionalBranch ||
                                       insn.flow == FlowKind::Call);
                if (can_fall) {
                    const u32 fall_pc = insn.addr + insn.length;
                    auto nxt = std::next(it);
                    if ((nxt == fn.instructions.end() || nxt->first != fall_pc) &&
                        fn.instructions.count(fall_pc)) {
                        referenced_labels.insert(fall_pc);
                    }
                }
            }

            std::ostringstream body;
            body << "void " << fn.name << "(M68kContext& ctx) {\n";
            if (!fn.instructions.empty() && fn.instructions.begin()->first != fn.entry_addr) {
                body << "    goto " << label_name(fn.entry_addr) << ";\n";
            }

            for (auto it = fn.instructions.begin(); it != fn.instructions.end(); ++it) {
                const DecodedInsn& insn = it->second;
                if (referenced_labels.count(insn.addr)) {
                    body << label_name(insn.addr) << ":\n";
                }

                if (!emit_instruction(body, fn, insn, cfg, jt_by_addr, options.emit_disasm_comments)) {
                    res.unsupported_insns++;
                }
                res.instructions_emitted++;

                // Maintain exact control flow if a fallthrough instruction isn't followed directly in address order
                const bool can_fall = (insn.flow == FlowKind::Fallthrough ||
                                       insn.flow == FlowKind::ConditionalBranch ||
                                       insn.flow == FlowKind::Call);
                if (can_fall) {
                    const u32 fall_pc = insn.addr + insn.length;
                    auto nxt = std::next(it);
                    if (nxt == fn.instructions.end() || nxt->first != fall_pc) {
                        if (fn.instructions.count(fall_pc)) {
                            body << "    goto " << label_name(fall_pc) << ";\n";
                        } else {
                            body << "    ctx.dispatch_indirect(" << hex24(fall_pc) << "); return;\n";
                        }
                    }
                }
            }
            body << "}\n\n";
            tu << body.str();
            res.functions_emitted++;
        }

        tu << "} // namespace xmvsf::recomp\n";
        res.files_written++;
    }

    // 3. Emit dispatch table TU (recomp_dispatch.cpp)
    {
        std::ofstream disp(options.output_dir / "recomp_dispatch.cpp");
        if (!disp) {
            res.error = "failed to open recomp_dispatch.cpp";
            return res;
        }
        disp << "#include \"recomp_funcs.hpp\"\n\n"
             << "namespace xmvsf::recomp {\n\n"
             << "std::unordered_map<xmvsf::u32, RecompFn> build_dispatch_table() {\n"
             << "    std::unordered_map<xmvsf::u32, RecompFn> tbl;\n"
             << "    tbl.reserve(" << cfg.functions.size() << "u);\n";
        for (const auto& [addr, fn] : cfg.functions) {
            disp << "    tbl.emplace(" << hex24(addr) << ", &" << fn.name << ");\n";
        }
        disp << "    return tbl;\n}\n\n} // namespace xmvsf::recomp\n";
        res.files_written++;
    }

    // 4. Emit JSON CFG / MMIO / Indirect Sites report
    {
        std::ofstream rpt(options.output_dir / "recomp_report.json");
        if (!rpt) {
            res.error = "failed to open recomp_report.json";
            return res;
        }
        rpt << "{\n"
            << "  \"reset_ssp\": \"" << hex32(cfg.reset_ssp) << "\",\n"
            << "  \"reset_pc\": \"" << hex24(cfg.reset_pc) << "\",\n"
            << "  \"stats\": {\n"
            << "    \"functions\": " << cfg.stats.function_count << ",\n"
            << "    \"instructions\": " << cfg.stats.instruction_count << ",\n"
            << "    \"unknown_instructions\": " << cfg.stats.unknown_insn_count << ",\n"
            << "    \"unique_code_bytes\": " << cfg.stats.unique_code_bytes << ",\n"
            << "    \"jump_tables_resolved\": " << cfg.stats.jump_tables_resolved << ",\n"
            << "    \"jump_table_targets\": " << cfg.stats.jump_table_targets << ",\n"
            << "    \"unresolved_indirect_sites\": " << cfg.stats.unresolved_indirect_sites << "\n"
            << "  },\n"
            << "  \"mmio_functions\": [\n";

        bool first_mmio = true;
        for (const auto& [addr, fn] : cfg.functions) {
            if (fn.mmio_accesses.empty()) continue;
            if (!first_mmio) rpt << ",\n";
            first_mmio = false;
            rpt << "    {\"func\": \"" << fn.name << "\", \"entry\": \"" << hex24(addr)
                << "\", \"access_count\": " << fn.mmio_accesses.size() << "}";
        }
        rpt << "\n  ],\n"
            << "  \"unresolved_indirect_sites\": [\n";

        bool first_ind = true;
        for (const auto& site : cfg.indirect_sites) {
            if (site.resolved_by_table) continue;
            if (!first_ind) rpt << ",\n";
            first_ind = false;
            rpt << "    {\"func\": \"" << hex24(site.func_addr)
                << "\", \"pc\": \"" << hex24(site.insn_addr)
                << "\", \"disasm\": \"" << json_escape(site.disasm) << "\"}";
        }
        rpt << "\n  ]\n}\n";
        res.files_written++;
    }

    res.ok = true;
    return res;
}

} // namespace xmvsf::m68k
