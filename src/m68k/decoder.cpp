#include "xmvsf/m68k/decoder.hpp"

#include <cstdio>
#include <sstream>

namespace xmvsf::m68k {

namespace {

class WordReader {
public:
    WordReader(std::span<const u8> mem, u32 start_addr) noexcept
        : mem_(mem), start_(start_addr), pos_(start_addr) {}

    [[nodiscard]] bool can_read(u32 bytes) const noexcept {
        return static_cast<std::size_t>(pos_) + bytes <= mem_.size();
    }

    [[nodiscard]] u32 current_addr() const noexcept { return pos_; }
    [[nodiscard]] u8 bytes_read() const noexcept { return static_cast<u8>(pos_ - start_); }

    [[nodiscard]] bool read_u16(u16& out) noexcept {
        if (!can_read(2)) return false;
        out = read_be16(mem_.data() + pos_);
        pos_ += 2;
        return true;
    }

    [[nodiscard]] bool read_u32(u32& out) noexcept {
        if (!can_read(4)) return false;
        out = read_be32(mem_.data() + pos_);
        pos_ += 4;
        return true;
    }

private:
    std::span<const u8> mem_;
    u32 start_;
    u32 pos_;
};

[[nodiscard]] bool decode_ea(
    WordReader& rd,
    u8 mode,
    u8 reg,
    OpSize sz,
    EffectiveAddress& out) noexcept {
    out = EffectiveAddress{};
    out.reg = reg & 7u;

    switch (mode & 7u) {
        case 0:
            out.kind = EaKind::DataReg;
            return true;
        case 1:
            out.kind = EaKind::AddrReg;
            return true;
        case 2:
            out.kind = EaKind::AddrInd;
            return true;
        case 3:
            out.kind = EaKind::AddrPostInc;
            return true;
        case 4:
            out.kind = EaKind::AddrPreDec;
            return true;
        case 5: {
            u16 w = 0;
            if (!rd.read_u16(w)) return false;
            out.kind = EaKind::AddrDisp16;
            out.disp = static_cast<i16>(w);
            return true;
        }
        case 6: {
            u16 ext = 0;
            if (!rd.read_u16(ext)) return false;
            out.kind = EaKind::AddrIndex;
            out.idx_is_addr = (ext & 0x8000u) != 0;
            out.idx_reg = static_cast<u8>((ext >> 12) & 7u);
            out.idx_is_long = (ext & 0x0800u) != 0;
            out.disp = static_cast<i8>(ext & 0xFFu);
            return true;
        }
        case 7:
            switch (reg & 7u) {
                case 0: {
                    u16 w = 0;
                    if (!rd.read_u16(w)) return false;
                    out.kind = EaKind::AbsWord;
                    out.imm = static_cast<u32>(static_cast<i32>(static_cast<i16>(w)));
                    return true;
                }
                case 1: {
                    u32 l = 0;
                    if (!rd.read_u32(l)) return false;
                    out.kind = EaKind::AbsLong;
                    out.imm = l;
                    return true;
                }
                case 2: {
                    out.pc_base = rd.current_addr();
                    u16 w = 0;
                    if (!rd.read_u16(w)) return false;
                    out.kind = EaKind::PcDisp16;
                    out.disp = static_cast<i16>(w);
                    out.imm = static_cast<u32>(static_cast<i64>(out.pc_base) + out.disp) & 0x00FFFFFFu;
                    return true;
                }
                case 3: {
                    out.pc_base = rd.current_addr();
                    u16 ext = 0;
                    if (!rd.read_u16(ext)) return false;
                    out.kind = EaKind::PcIndex;
                    out.idx_is_addr = (ext & 0x8000u) != 0;
                    out.idx_reg = static_cast<u8>((ext >> 12) & 7u);
                    out.idx_is_long = (ext & 0x0800u) != 0;
                    out.disp = static_cast<i8>(ext & 0xFFu);
                    out.imm = static_cast<u32>(static_cast<i64>(out.pc_base) + out.disp) & 0x00FFFFFFu;
                    return true;
                }
                case 4: {
                    out.kind = EaKind::Immediate;
                    if (sz == OpSize::Long) {
                        u32 l = 0;
                        if (!rd.read_u32(l)) return false;
                        out.imm = l;
                    } else {
                        u16 w = 0;
                        if (!rd.read_u16(w)) return false;
                        out.imm = (sz == OpSize::Byte) ? (w & 0xFFu) : w;
                    }
                    return true;
                }
                default:
                    return false;
            }
    }
    return false;
}

[[nodiscard]] bool read_imm(WordReader& rd, OpSize sz, u32& out) noexcept {
    if (sz == OpSize::Long) {
        return rd.read_u32(out);
    }
    u16 w = 0;
    if (!rd.read_u16(w)) return false;
    out = (sz == OpSize::Byte) ? (w & 0xFFu) : w;
    return true;
}

[[nodiscard]] bool decode_std_size(u8 bits, OpSize& out) noexcept {
    switch (bits & 3u) {
        case 0: out = OpSize::Byte; return true;
        case 1: out = OpSize::Word; return true;
        case 2: out = OpSize::Long; return true;
        default: return false;
    }
}

[[nodiscard]] EffectiveAddress make_dreg(u8 r) noexcept {
    EffectiveAddress ea{};
    ea.kind = EaKind::DataReg;
    ea.reg = r & 7u;
    return ea;
}

[[nodiscard]] EffectiveAddress make_areg(u8 r) noexcept {
    EffectiveAddress ea{};
    ea.kind = EaKind::AddrReg;
    ea.reg = r & 7u;
    return ea;
}

[[nodiscard]] EffectiveAddress make_imm(u32 v) noexcept {
    EffectiveAddress ea{};
    ea.kind = EaKind::Immediate;
    ea.imm = v;
    return ea;
}

void classify_jump_target(DecodedInsn& insn, const EffectiveAddress& ea, FlowKind kind) noexcept {
    insn.flow = kind;
    switch (ea.kind) {
        case EaKind::AbsWord:
        case EaKind::AbsLong:
        case EaKind::PcDisp16:
            insn.has_direct_target = true;
            insn.target_addr = ea.imm & 0x00FFFFFFu;
            insn.is_indirect_flow = false;
            break;
        default:
            insn.has_direct_target = false;
            insn.is_indirect_flow = true;
            break;
    }
}

[[nodiscard]] const char* cc_name(u8 cc) noexcept {
    static constexpr const char* kNames[16] = {
        "T", "F", "HI", "LS", "CC", "CS", "NE", "EQ",
        "VC", "VS", "PL", "MI", "GE", "LT", "GT", "LE"
    };
    return kNames[cc & 0x0Fu];
}

[[nodiscard]] const char* size_suffix(OpSize sz) noexcept {
    switch (sz) {
        case OpSize::Byte: return ".B";
        case OpSize::Word: return ".W";
        case OpSize::Long: return ".L";
    }
    return "";
}

[[nodiscard]] std::string format_ea(const EffectiveAddress& ea) {
    char buf[64]{};
    switch (ea.kind) {
        case EaKind::None: return "";
        case EaKind::DataReg: std::snprintf(buf, sizeof(buf), "D%u", ea.reg); return buf;
        case EaKind::AddrReg: std::snprintf(buf, sizeof(buf), "A%u", ea.reg); return buf;
        case EaKind::AddrInd: std::snprintf(buf, sizeof(buf), "(A%u)", ea.reg); return buf;
        case EaKind::AddrPostInc: std::snprintf(buf, sizeof(buf), "(A%u)+", ea.reg); return buf;
        case EaKind::AddrPreDec: std::snprintf(buf, sizeof(buf), "-(A%u)", ea.reg); return buf;
        case EaKind::AddrDisp16:
            if (ea.disp < 0) std::snprintf(buf, sizeof(buf), "-$%X(A%u)", static_cast<u32>(-ea.disp), ea.reg);
            else std::snprintf(buf, sizeof(buf), "$%X(A%u)", static_cast<u32>(ea.disp), ea.reg);
            return buf;
        case EaKind::AddrIndex:
            std::snprintf(buf, sizeof(buf), "%d(A%u,%c%u.%c)",
                ea.disp, ea.reg, ea.idx_is_addr ? 'A' : 'D', ea.idx_reg, ea.idx_is_long ? 'L' : 'W');
            return buf;
        case EaKind::AbsWord:
            std::snprintf(buf, sizeof(buf), "($%04X).W", ea.imm & 0xFFFFu);
            return buf;
        case EaKind::AbsLong:
            std::snprintf(buf, sizeof(buf), "$%08X.L", ea.imm);
            return buf;
        case EaKind::PcDisp16:
            std::snprintf(buf, sizeof(buf), "$%06X(PC)", ea.imm);
            return buf;
        case EaKind::PcIndex:
            std::snprintf(buf, sizeof(buf), "$%06X(PC,%c%u.%c)",
                ea.imm, ea.idx_is_addr ? 'A' : 'D', ea.idx_reg, ea.idx_is_long ? 'L' : 'W');
            return buf;
        case EaKind::Immediate:
            std::snprintf(buf, sizeof(buf), "#$%X", ea.imm);
            return buf;
        case EaKind::Ccr: return "CCR";
        case EaKind::Sr:  return "SR";
        case EaKind::Usp: return "USP";
        case EaKind::RegList:
            std::snprintf(buf, sizeof(buf), "regs($%04X)", ea.imm & 0xFFFFu);
            return buf;
    }
    return "?";
}

} // namespace

DecodedInsn decode_m68k(std::span<const u8> opcodes, u32 addr) noexcept {
    DecodedInsn insn{};
    insn.addr = addr;
    WordReader rd(opcodes, addr);

    u16 op = 0;
    if (!rd.read_u16(op)) {
        insn.mnemonic = Mnemonic::Unknown;
        insn.length = 2;
        return insn;
    }
    insn.opcode = op;

    const u8 group = static_cast<u8>((op >> 12) & 0x0Fu);
    const u8 rx    = static_cast<u8>((op >> 9) & 7u);
    const u8 opm   = static_cast<u8>((op >> 6) & 7u);
    const u8 eam   = static_cast<u8>((op >> 3) & 7u);
    const u8 ear   = static_cast<u8>(op & 7u);

    auto finish = [&](bool ok) -> DecodedInsn {
        if (!ok) {
            insn.mnemonic = Mnemonic::Unknown;
            insn.length = 2;
        } else {
            insn.length = rd.bytes_read();
        }
        return insn;
    };

    switch (group) {
        // =====================================================================
        // Line 0: Immediate ALU, Bit manipulation, MOVEP
        // =====================================================================
        case 0x0: {
            // Dynamic bit ops & MOVEP: bit 8 == 1
            if (op & 0x0100u) {
                if (eam == 1u) {
                    // MOVEP
                    u16 disp = 0;
                    if (!rd.read_u16(disp)) return finish(false);
                    insn.mnemonic = Mnemonic::MOVEP;
                    insn.size = (opm & 1u) ? OpSize::Long : OpSize::Word;
                    EffectiveAddress mem{};
                    mem.kind = EaKind::AddrDisp16;
                    mem.reg = ear;
                    mem.disp = static_cast<i16>(disp);
                    if (opm & 2u) {
                        insn.src = make_dreg(rx);
                        insn.dst = mem;
                    } else {
                        insn.src = mem;
                        insn.dst = make_dreg(rx);
                    }
                    return finish(true);
                }
                // BTST/BCHG/BCLR/BSET Dn, <ea>
                static constexpr Mnemonic kBitOps[4] = {
                    Mnemonic::BTST, Mnemonic::BCHG, Mnemonic::BCLR, Mnemonic::BSET
                };
                insn.mnemonic = kBitOps[opm & 3u];
                insn.size = (eam == 0u) ? OpSize::Long : OpSize::Byte;
                insn.src = make_dreg(rx);
                return finish(decode_ea(rd, eam, ear, insn.size, insn.dst));
            }

            // Static bit ops: 0x0800..0x08FF
            if (rx == 4u) {
                static constexpr Mnemonic kBitOps[4] = {
                    Mnemonic::BTST, Mnemonic::BCHG, Mnemonic::BCLR, Mnemonic::BSET
                };
                u16 bit_word = 0;
                if (!rd.read_u16(bit_word)) return finish(false);
                insn.mnemonic = kBitOps[opm & 3u];
                insn.size = (eam == 0u) ? OpSize::Long : OpSize::Byte;
                insn.src = make_imm(bit_word & 0xFFu);
                return finish(decode_ea(rd, eam, ear, insn.size, insn.dst));
            }

            // Immediate ALU: ORI(0), ANDI(1), SUBI(2), ADDI(3), EORI(5), CMPI(6)
            Mnemonic m = Mnemonic::Unknown;
            switch (rx) {
                case 0: m = Mnemonic::ORI;  break;
                case 1: m = Mnemonic::ANDI; break;
                case 2: m = Mnemonic::SUBI; break;
                case 3: m = Mnemonic::ADDI; break;
                case 5: m = Mnemonic::EORI; break;
                case 6: m = Mnemonic::CMPI; break;
                default: return finish(false);
            }
            OpSize sz{};
            if (!decode_std_size(opm, sz)) return finish(false);
            insn.mnemonic = m;
            insn.size = sz;

            // Special forms: ORI/ANDI/EORI #imm, CCR / SR
            if ((rx == 0u || rx == 1u || rx == 5u) && eam == 7u && ear == 4u && sz != OpSize::Long) {
                u32 imm = 0;
                if (!read_imm(rd, sz, imm)) return finish(false);
                insn.src = make_imm(imm);
                insn.dst.kind = (sz == OpSize::Byte) ? EaKind::Ccr : EaKind::Sr;
                return finish(true);
            }

            u32 imm = 0;
            if (!read_imm(rd, sz, imm)) return finish(false);
            insn.src = make_imm(imm);
            return finish(decode_ea(rd, eam, ear, sz, insn.dst));
        }

        // =====================================================================
        // Lines 1, 2, 3: MOVE.B, MOVE.L, MOVE.W / MOVEA
        // =====================================================================
        case 0x1:
        case 0x2:
        case 0x3: {
            const OpSize sz = (group == 0x1) ? OpSize::Byte
                            : (group == 0x3) ? OpSize::Word
                                             : OpSize::Long;
            const u8 dst_mode = opm;
            const u8 dst_reg  = rx;
            insn.size = sz;
            insn.mnemonic = (dst_mode == 1u) ? Mnemonic::MOVEA : Mnemonic::MOVE;
            if (!decode_ea(rd, eam, ear, sz, insn.src)) return finish(false);
            if (!decode_ea(rd, dst_mode, dst_reg, sz, insn.dst)) return finish(false);
            return finish(true);
        }

        // =====================================================================
        // Line 4: Miscellaneous (LEA, PEA, MOVEM, JMP, JSR, RTS, RTE, CLR, TST...)
        // =====================================================================
        case 0x4: {
            // Exact fixed 16-bit opcodes
            if (op == 0x4AFCu) { insn.mnemonic = Mnemonic::ILLEGAL; insn.flow = FlowKind::TrapOrStop; return finish(true); }
            if (op == 0x4E70u) { insn.mnemonic = Mnemonic::RESET; return finish(true); }
            if (op == 0x4E71u) { insn.mnemonic = Mnemonic::NOP; return finish(true); }
            if (op == 0x4E72u) {
                u16 imm = 0;
                if (!rd.read_u16(imm)) return finish(false);
                insn.mnemonic = Mnemonic::STOP;
                insn.src = make_imm(imm);
                insn.flow = FlowKind::TrapOrStop;
                return finish(true);
            }
            if (op == 0x4E73u) { insn.mnemonic = Mnemonic::RTE; insn.flow = FlowKind::Return; return finish(true); }
            if (op == 0x4E75u) { insn.mnemonic = Mnemonic::RTS; insn.flow = FlowKind::Return; return finish(true); }
            if (op == 0x4E76u) { insn.mnemonic = Mnemonic::TRAPV; return finish(true); }
            if (op == 0x4E77u) { insn.mnemonic = Mnemonic::RTR; insn.flow = FlowKind::Return; return finish(true); }

            // TRAP #vector (0x4E40..0x4E4F)
            if ((op & 0xFFF0u) == 0x4E40u) {
                insn.mnemonic = Mnemonic::TRAP;
                insn.src = make_imm(op & 0x0Fu);
                insn.flow = FlowKind::TrapOrStop;
                return finish(true);
            }
            // LINK An, #d16 (0x4E50..0x4E57)
            if ((op & 0xFFF8u) == 0x4E50u) {
                u16 disp = 0;
                if (!rd.read_u16(disp)) return finish(false);
                insn.mnemonic = Mnemonic::LINK;
                insn.size = OpSize::Word;
                insn.src = make_areg(ear);
                insn.dst = make_imm(static_cast<u32>(static_cast<i32>(static_cast<i16>(disp))));
                return finish(true);
            }
            // UNLK An (0x4E58..0x4E5F)
            if ((op & 0xFFF8u) == 0x4E58u) {
                insn.mnemonic = Mnemonic::UNLK;
                insn.src = make_areg(ear);
                return finish(true);
            }
            // MOVE USP (0x4E60..0x4E6F)
            if ((op & 0xFFF0u) == 0x4E60u) {
                insn.mnemonic = Mnemonic::MOVE_USP;
                insn.size = OpSize::Long;
                EffectiveAddress usp{};
                usp.kind = EaKind::Usp;
                if (op & 0x0008u) {
                    insn.src = usp;
                    insn.dst = make_areg(ear);
                } else {
                    insn.src = make_areg(ear);
                    insn.dst = usp;
                }
                return finish(true);
            }
            // JSR <ea> (0x4E80..0x4EBF)
            if ((op & 0xFFC0u) == 0x4E80u) {
                insn.mnemonic = Mnemonic::JSR;
                insn.size = OpSize::Long;
                if (!decode_ea(rd, eam, ear, OpSize::Long, insn.dst)) return finish(false);
                classify_jump_target(insn, insn.dst, FlowKind::Call);
                return finish(true);
            }
            // JMP <ea> (0x4EC0..0x4EFF)
            if ((op & 0xFFC0u) == 0x4EC0u) {
                insn.mnemonic = Mnemonic::JMP;
                insn.size = OpSize::Long;
                if (!decode_ea(rd, eam, ear, OpSize::Long, insn.dst)) return finish(false);
                classify_jump_target(insn, insn.dst, FlowKind::UnconditionalJump);
                return finish(true);
            }
            // LEA <ea>, An (bits 8..6 == 7)
            if (opm == 7u) {
                insn.mnemonic = Mnemonic::LEA;
                insn.size = OpSize::Long;
                if (!decode_ea(rd, eam, ear, OpSize::Long, insn.src)) return finish(false);
                insn.dst = make_areg(rx);
                return finish(true);
            }
            // CHK.W <ea>, Dn (bits 8..6 == 6)
            if (opm == 6u) {
                insn.mnemonic = Mnemonic::CHK;
                insn.size = OpSize::Word;
                if (!decode_ea(rd, eam, ear, OpSize::Word, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
            // SWAP Dn (0x4840..0x4847)
            if ((op & 0xFFF8u) == 0x4840u) {
                insn.mnemonic = Mnemonic::SWAP;
                insn.size = OpSize::Word;
                insn.dst = make_dreg(ear);
                return finish(true);
            }
            // PEA <ea> (0x4840..0x487F where mode != 0)
            if ((op & 0xFFC0u) == 0x4840u) {
                insn.mnemonic = Mnemonic::PEA;
                insn.size = OpSize::Long;
                return finish(decode_ea(rd, eam, ear, OpSize::Long, insn.src));
            }
            // EXT.W / EXT.L Dn (0x4880..0x4887, 0x48C0..0x48C7)
            if ((op & 0xFFB8u) == 0x4880u && eam == 0u) {
                insn.mnemonic = Mnemonic::EXT;
                insn.size = (op & 0x0040u) ? OpSize::Long : OpSize::Word;
                insn.dst = make_dreg(ear);
                return finish(true);
            }
            // MOVEM (0x4880..0x48FF reg->mem, 0x4C80..0x4CFF mem->reg)
            if ((op & 0xFB80u) == 0x4880u) {
                u16 mask = 0;
                if (!rd.read_u16(mask)) return finish(false);
                insn.mnemonic = Mnemonic::MOVEM;
                insn.size = (op & 0x0040u) ? OpSize::Long : OpSize::Word;
                insn.movem_mem_to_reg = (op & 0x0400u) != 0;
                EffectiveAddress rlist{};
                rlist.kind = EaKind::RegList;
                rlist.imm = mask;
                if (insn.movem_mem_to_reg) {
                    if (!decode_ea(rd, eam, ear, insn.size, insn.src)) return finish(false);
                    insn.dst = rlist;
                } else {
                    insn.src = rlist;
                    if (!decode_ea(rd, eam, ear, insn.size, insn.dst)) return finish(false);
                }
                return finish(true);
            }
            // NBCD (0x4800..0x483F)
            if ((op & 0xFFC0u) == 0x4800u) {
                insn.mnemonic = Mnemonic::NBCD;
                insn.size = OpSize::Byte;
                return finish(decode_ea(rd, eam, ear, OpSize::Byte, insn.dst));
            }
            // MOVE from SR (0x40C0..0x40FF)
            if ((op & 0xFFC0u) == 0x40C0u) {
                insn.mnemonic = Mnemonic::MOVE_FROM_SR;
                insn.size = OpSize::Word;
                insn.src.kind = EaKind::Sr;
                return finish(decode_ea(rd, eam, ear, OpSize::Word, insn.dst));
            }
            // MOVE to CCR (0x44C0..0x44FF)
            if ((op & 0xFFC0u) == 0x44C0u) {
                insn.mnemonic = Mnemonic::MOVE_TO_CCR;
                insn.size = OpSize::Word;
                insn.dst.kind = EaKind::Ccr;
                return finish(decode_ea(rd, eam, ear, OpSize::Word, insn.src));
            }
            // MOVE to SR (0x46C0..0x46FF)
            if ((op & 0xFFC0u) == 0x46C0u) {
                insn.mnemonic = Mnemonic::MOVE_TO_SR;
                insn.size = OpSize::Word;
                insn.dst.kind = EaKind::Sr;
                return finish(decode_ea(rd, eam, ear, OpSize::Word, insn.src));
            }
            // TAS (0x4AC0..0x4AFF)
            if ((op & 0xFFC0u) == 0x4AC0u) {
                insn.mnemonic = Mnemonic::TAS;
                insn.size = OpSize::Byte;
                return finish(decode_ea(rd, eam, ear, OpSize::Byte, insn.dst));
            }
            // Single-operand ALU: NEGX(0), CLR(1), NEG(2), NOT(3), TST(5)
            OpSize sz{};
            if (decode_std_size(opm, sz)) {
                Mnemonic m = Mnemonic::Unknown;
                switch (rx) {
                    case 0: m = Mnemonic::NEGX; break;
                    case 1: m = Mnemonic::CLR;  break;
                    case 2: m = Mnemonic::NEG;  break;
                    case 3: m = Mnemonic::NOT;  break;
                    case 5: m = Mnemonic::TST;  break;
                    default: return finish(false);
                }
                insn.mnemonic = m;
                insn.size = sz;
                return finish(decode_ea(rd, eam, ear, sz, insn.dst));
            }
            return finish(false);
        }

        // =====================================================================
        // Line 5: ADDQ, SUBQ, Scc, DBcc
        // =====================================================================
        case 0x5: {
            if ((opm & 3u) == 3u) {
                const u8 cc = static_cast<u8>((op >> 8) & 0x0Fu);
                insn.cc = cc;
                if (eam == 1u) {
                    // DBcc Dn, d16
                    const u32 pc_base = rd.current_addr();
                    u16 disp = 0;
                    if (!rd.read_u16(disp)) return finish(false);
                    insn.mnemonic = Mnemonic::DBcc;
                    insn.size = OpSize::Word;
                    insn.src = make_dreg(ear);
                    insn.flow = FlowKind::ConditionalBranch;
                    insn.has_direct_target = true;
                    insn.target_addr = static_cast<u32>(static_cast<i64>(pc_base) + static_cast<i16>(disp)) & 0x00FFFFFFu;
                    return finish(true);
                }
                // Scc <ea>
                insn.mnemonic = Mnemonic::Scc;
                insn.size = OpSize::Byte;
                return finish(decode_ea(rd, eam, ear, OpSize::Byte, insn.dst));
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            insn.mnemonic = (op & 0x0100u) ? Mnemonic::SUBQ : Mnemonic::ADDQ;
            insn.size = sz;
            insn.src = make_imm(rx == 0u ? 8u : rx);
            return finish(decode_ea(rd, eam, ear, sz, insn.dst));
        }

        // =====================================================================
        // Line 6: BRA, BSR, Bcc
        // =====================================================================
        case 0x6: {
            const u8 cc = static_cast<u8>((op >> 8) & 0x0Fu);
            const u32 pc_base = rd.current_addr();
            i32 disp = static_cast<i8>(op & 0xFFu);
            if (disp == 0) {
                u16 w = 0;
                if (!rd.read_u16(w)) return finish(false);
                disp = static_cast<i16>(w);
                insn.size = OpSize::Word;
            } else {
                insn.size = OpSize::Byte;
            }
            insn.cc = cc;
            insn.has_direct_target = true;
            insn.target_addr = static_cast<u32>(static_cast<i64>(pc_base) + disp) & 0x00FFFFFFu;
            if (cc == 0x0u) {
                insn.mnemonic = Mnemonic::BRA;
                insn.flow = FlowKind::UnconditionalJump;
            } else if (cc == 0x1u) {
                insn.mnemonic = Mnemonic::BSR;
                insn.flow = FlowKind::Call;
            } else {
                insn.mnemonic = Mnemonic::Bcc;
                insn.flow = FlowKind::ConditionalBranch;
            }
            return finish(true);
        }

        // =====================================================================
        // Line 7: MOVEQ
        // =====================================================================
        case 0x7: {
            if (op & 0x0100u) return finish(false);
            insn.mnemonic = Mnemonic::MOVEQ;
            insn.size = OpSize::Long;
            insn.src = make_imm(static_cast<u32>(static_cast<i32>(static_cast<i8>(op & 0xFFu))));
            insn.dst = make_dreg(rx);
            return finish(true);
        }

        // =====================================================================
        // Line 8: OR, DIVU, DIVS, SBCD
        // =====================================================================
        case 0x8: {
            if (opm == 3u || opm == 7u) {
                insn.mnemonic = (opm == 3u) ? Mnemonic::DIVU : Mnemonic::DIVS;
                insn.size = OpSize::Word;
                if (!decode_ea(rd, eam, ear, OpSize::Word, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
            if ((op & 0x01F0u) == 0x0100u) {
                insn.mnemonic = Mnemonic::SBCD;
                insn.size = OpSize::Byte;
                if (op & 0x0008u) {
                    insn.src.kind = EaKind::AddrPreDec; insn.src.reg = ear;
                    insn.dst.kind = EaKind::AddrPreDec; insn.dst.reg = rx;
                } else {
                    insn.src = make_dreg(ear);
                    insn.dst = make_dreg(rx);
                }
                return finish(true);
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            insn.mnemonic = Mnemonic::OR;
            insn.size = sz;
            if (opm & 4u) {
                insn.src = make_dreg(rx);
                return finish(decode_ea(rd, eam, ear, sz, insn.dst));
            } else {
                if (!decode_ea(rd, eam, ear, sz, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
        }

        // =====================================================================
        // Line 9 & Line D: SUB / SUBA / SUBX & ADD / ADDA / ADDX
        // =====================================================================
        case 0x9:
        case 0xD: {
            const bool is_add = (group == 0xD);
            if (opm == 3u || opm == 7u) {
                insn.mnemonic = is_add ? Mnemonic::ADDA : Mnemonic::SUBA;
                insn.size = (opm == 3u) ? OpSize::Word : OpSize::Long;
                if (!decode_ea(rd, eam, ear, insn.size, insn.src)) return finish(false);
                insn.dst = make_areg(rx);
                return finish(true);
            }
            if ((opm & 4u) != 0 && (eam == 0u || eam == 1u)) {
                OpSize sz{};
                if (!decode_std_size(opm & 3u, sz)) return finish(false);
                insn.mnemonic = is_add ? Mnemonic::ADDX : Mnemonic::SUBX;
                insn.size = sz;
                if (eam == 1u) {
                    insn.src.kind = EaKind::AddrPreDec; insn.src.reg = ear;
                    insn.dst.kind = EaKind::AddrPreDec; insn.dst.reg = rx;
                } else {
                    insn.src = make_dreg(ear);
                    insn.dst = make_dreg(rx);
                }
                return finish(true);
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            insn.mnemonic = is_add ? Mnemonic::ADD : Mnemonic::SUB;
            insn.size = sz;
            if (opm & 4u) {
                insn.src = make_dreg(rx);
                return finish(decode_ea(rd, eam, ear, sz, insn.dst));
            } else {
                if (!decode_ea(rd, eam, ear, sz, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
        }

        // =====================================================================
        // Line A & Line F: Unimplemented opcode traps
        // =====================================================================
        case 0xA:
            insn.mnemonic = Mnemonic::LINE_A;
            insn.flow = FlowKind::TrapOrStop;
            return finish(true);
        case 0xF:
            insn.mnemonic = Mnemonic::LINE_F;
            insn.flow = FlowKind::TrapOrStop;
            return finish(true);

        // =====================================================================
        // Line B: CMP, CMPA, CMPM, EOR
        // =====================================================================
        case 0xB: {
            if (opm == 3u || opm == 7u) {
                insn.mnemonic = Mnemonic::CMPA;
                insn.size = (opm == 3u) ? OpSize::Word : OpSize::Long;
                if (!decode_ea(rd, eam, ear, insn.size, insn.src)) return finish(false);
                insn.dst = make_areg(rx);
                return finish(true);
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            insn.size = sz;
            if (opm & 4u) {
                if (eam == 1u) {
                    insn.mnemonic = Mnemonic::CMPM;
                    insn.src.kind = EaKind::AddrPostInc; insn.src.reg = ear;
                    insn.dst.kind = EaKind::AddrPostInc; insn.dst.reg = rx;
                    return finish(true);
                }
                insn.mnemonic = Mnemonic::EOR;
                insn.src = make_dreg(rx);
                return finish(decode_ea(rd, eam, ear, sz, insn.dst));
            } else {
                insn.mnemonic = Mnemonic::CMP;
                if (!decode_ea(rd, eam, ear, sz, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
        }

        // =====================================================================
        // Line C: AND, MULU, MULS, ABCD, EXG
        // =====================================================================
        case 0xC: {
            if (opm == 3u || opm == 7u) {
                insn.mnemonic = (opm == 3u) ? Mnemonic::MULU : Mnemonic::MULS;
                insn.size = OpSize::Word;
                if (!decode_ea(rd, eam, ear, OpSize::Word, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
            if ((op & 0x01F0u) == 0x0100u) {
                insn.mnemonic = Mnemonic::ABCD;
                insn.size = OpSize::Byte;
                if (op & 0x0008u) {
                    insn.src.kind = EaKind::AddrPreDec; insn.src.reg = ear;
                    insn.dst.kind = EaKind::AddrPreDec; insn.dst.reg = rx;
                } else {
                    insn.src = make_dreg(ear);
                    insn.dst = make_dreg(rx);
                }
                return finish(true);
            }
            // EXG: 01000 (Dx,Dy), 01001 (Ax,Ay), 10001 (Dx,Ay)
            if ((op & 0x0130u) == 0x0100u) {
                const u8 exg_mode = static_cast<u8>((op >> 3) & 0x1Fu);
                if (exg_mode == 0x08u || exg_mode == 0x09u || exg_mode == 0x11u) {
                    insn.mnemonic = Mnemonic::EXG;
                    insn.size = OpSize::Long;
                    if (exg_mode == 0x08u) {
                        insn.src = make_dreg(rx);
                        insn.dst = make_dreg(ear);
                    } else if (exg_mode == 0x09u) {
                        insn.src = make_areg(rx);
                        insn.dst = make_areg(ear);
                    } else {
                        insn.src = make_dreg(rx);
                        insn.dst = make_areg(ear);
                    }
                    return finish(true);
                }
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            insn.mnemonic = Mnemonic::AND;
            insn.size = sz;
            if (opm & 4u) {
                insn.src = make_dreg(rx);
                return finish(decode_ea(rd, eam, ear, sz, insn.dst));
            } else {
                if (!decode_ea(rd, eam, ear, sz, insn.src)) return finish(false);
                insn.dst = make_dreg(rx);
                return finish(true);
            }
        }

        // =====================================================================
        // Line E: Shift & Rotate (ASL/ASR/LSL/LSR/ROXL/ROXR/ROL/ROR)
        // =====================================================================
        case 0xE: {
            const bool is_left = (op & 0x0100u) != 0;
            if ((opm & 3u) == 3u) {
                // Memory shift (always Word, count = 1)
                const u8 type = static_cast<u8>((op >> 9) & 3u);
                if (op & 0x0800u) return finish(false);
                static constexpr Mnemonic kRight[4] = {Mnemonic::ASR, Mnemonic::LSR, Mnemonic::ROXR, Mnemonic::ROR};
                static constexpr Mnemonic kLeft[4]  = {Mnemonic::ASL, Mnemonic::LSL, Mnemonic::ROXL, Mnemonic::ROL};
                insn.mnemonic = is_left ? kLeft[type] : kRight[type];
                insn.size = OpSize::Word;
                insn.src = make_imm(1u);
                return finish(decode_ea(rd, eam, ear, OpSize::Word, insn.dst));
            }
            OpSize sz{};
            if (!decode_std_size(opm & 3u, sz)) return finish(false);
            const u8 type = static_cast<u8>((op >> 3) & 3u);
            static constexpr Mnemonic kRight[4] = {Mnemonic::ASR, Mnemonic::LSR, Mnemonic::ROXR, Mnemonic::ROR};
            static constexpr Mnemonic kLeft[4]  = {Mnemonic::ASL, Mnemonic::LSL, Mnemonic::ROXL, Mnemonic::ROL};
            insn.mnemonic = is_left ? kLeft[type] : kRight[type];
            insn.size = sz;
            if (op & 0x0020u) {
                insn.src = make_dreg(rx);
            } else {
                insn.src = make_imm(rx == 0u ? 8u : rx);
            }
            insn.dst = make_dreg(ear);
            return finish(true);
        }
    }

    return finish(false);
}

std::string format_insn(const DecodedInsn& insn) {
    auto mn = [&]() -> std::string {
        switch (insn.mnemonic) {
            case Mnemonic::Unknown:      return "DC.W";
            case Mnemonic::MOVE:         return std::string("MOVE") + size_suffix(insn.size);
            case Mnemonic::MOVEA:        return std::string("MOVEA") + size_suffix(insn.size);
            case Mnemonic::MOVEQ:        return "MOVEQ";
            case Mnemonic::MOVEM:        return std::string("MOVEM") + size_suffix(insn.size);
            case Mnemonic::MOVEP:        return std::string("MOVEP") + size_suffix(insn.size);
            case Mnemonic::MOVE_FROM_SR: return "MOVE.W";
            case Mnemonic::MOVE_TO_CCR:  return "MOVE.W";
            case Mnemonic::MOVE_TO_SR:   return "MOVE.W";
            case Mnemonic::MOVE_USP:     return "MOVE.L";
            case Mnemonic::LEA:          return "LEA";
            case Mnemonic::PEA:          return "PEA";
            case Mnemonic::EXG:          return "EXG";
            case Mnemonic::SWAP:         return "SWAP";
            case Mnemonic::LINK:         return "LINK";
            case Mnemonic::UNLK:         return "UNLK";
            case Mnemonic::ADD:          return std::string("ADD") + size_suffix(insn.size);
            case Mnemonic::ADDA:         return std::string("ADDA") + size_suffix(insn.size);
            case Mnemonic::ADDI:         return std::string("ADDI") + size_suffix(insn.size);
            case Mnemonic::ADDQ:         return std::string("ADDQ") + size_suffix(insn.size);
            case Mnemonic::ADDX:         return std::string("ADDX") + size_suffix(insn.size);
            case Mnemonic::SUB:          return std::string("SUB") + size_suffix(insn.size);
            case Mnemonic::SUBA:         return std::string("SUBA") + size_suffix(insn.size);
            case Mnemonic::SUBI:         return std::string("SUBI") + size_suffix(insn.size);
            case Mnemonic::SUBQ:         return std::string("SUBQ") + size_suffix(insn.size);
            case Mnemonic::SUBX:         return std::string("SUBX") + size_suffix(insn.size);
            case Mnemonic::CMP:          return std::string("CMP") + size_suffix(insn.size);
            case Mnemonic::CMPA:         return std::string("CMPA") + size_suffix(insn.size);
            case Mnemonic::CMPI:         return std::string("CMPI") + size_suffix(insn.size);
            case Mnemonic::CMPM:         return std::string("CMPM") + size_suffix(insn.size);
            case Mnemonic::MULU:         return "MULU.W";
            case Mnemonic::MULS:         return "MULS.W";
            case Mnemonic::DIVU:         return "DIVU.W";
            case Mnemonic::DIVS:         return "DIVS.W";
            case Mnemonic::NEG:          return std::string("NEG") + size_suffix(insn.size);
            case Mnemonic::NEGX:         return std::string("NEGX") + size_suffix(insn.size);
            case Mnemonic::CLR:          return std::string("CLR") + size_suffix(insn.size);
            case Mnemonic::EXT:          return std::string("EXT") + size_suffix(insn.size);
            case Mnemonic::CHK:          return "CHK.W";
            case Mnemonic::ABCD:         return "ABCD";
            case Mnemonic::SBCD:         return "SBCD";
            case Mnemonic::NBCD:         return "NBCD";
            case Mnemonic::AND:          return std::string("AND") + size_suffix(insn.size);
            case Mnemonic::ANDI:         return std::string("ANDI") + size_suffix(insn.size);
            case Mnemonic::OR:           return std::string("OR") + size_suffix(insn.size);
            case Mnemonic::ORI:          return std::string("ORI") + size_suffix(insn.size);
            case Mnemonic::EOR:          return std::string("EOR") + size_suffix(insn.size);
            case Mnemonic::EORI:         return std::string("EORI") + size_suffix(insn.size);
            case Mnemonic::NOT:          return std::string("NOT") + size_suffix(insn.size);
            case Mnemonic::TST:          return std::string("TST") + size_suffix(insn.size);
            case Mnemonic::TAS:          return "TAS";
            case Mnemonic::ASL:          return std::string("ASL") + size_suffix(insn.size);
            case Mnemonic::ASR:          return std::string("ASR") + size_suffix(insn.size);
            case Mnemonic::LSL:          return std::string("LSL") + size_suffix(insn.size);
            case Mnemonic::LSR:          return std::string("LSR") + size_suffix(insn.size);
            case Mnemonic::ROL:          return std::string("ROL") + size_suffix(insn.size);
            case Mnemonic::ROR:          return std::string("ROR") + size_suffix(insn.size);
            case Mnemonic::ROXL:         return std::string("ROXL") + size_suffix(insn.size);
            case Mnemonic::ROXR:         return std::string("ROXR") + size_suffix(insn.size);
            case Mnemonic::BTST:         return "BTST";
            case Mnemonic::BCHG:         return "BCHG";
            case Mnemonic::BCLR:         return "BCLR";
            case Mnemonic::BSET:         return "BSET";
            case Mnemonic::BRA:          return std::string("BRA") + size_suffix(insn.size);
            case Mnemonic::BSR:          return std::string("BSR") + size_suffix(insn.size);
            case Mnemonic::Bcc:          return std::string("B") + cc_name(insn.cc) + size_suffix(insn.size);
            case Mnemonic::DBcc:         return std::string("DB") + cc_name(insn.cc);
            case Mnemonic::Scc:          return std::string("S") + cc_name(insn.cc);
            case Mnemonic::JMP:          return "JMP";
            case Mnemonic::JSR:          return "JSR";
            case Mnemonic::RTS:          return "RTS";
            case Mnemonic::RTE:          return "RTE";
            case Mnemonic::RTR:          return "RTR";
            case Mnemonic::NOP:          return "NOP";
            case Mnemonic::RESET:        return "RESET";
            case Mnemonic::STOP:         return "STOP";
            case Mnemonic::TRAP:         return "TRAP";
            case Mnemonic::TRAPV:        return "TRAPV";
            case Mnemonic::ILLEGAL:      return "ILLEGAL";
            case Mnemonic::LINE_A:       return "LINE_A";
            case Mnemonic::LINE_F:       return "LINE_F";
        }
        return "???";
    }();

    char buf[128]{};
    if (insn.mnemonic == Mnemonic::Unknown || insn.mnemonic == Mnemonic::LINE_A || insn.mnemonic == Mnemonic::LINE_F) {
        std::snprintf(buf, sizeof(buf), "%s $%04X", mn.c_str(), insn.opcode);
        return buf;
    }
    if (insn.mnemonic == Mnemonic::BRA || insn.mnemonic == Mnemonic::BSR || insn.mnemonic == Mnemonic::Bcc) {
        std::snprintf(buf, sizeof(buf), "%s $%06X", mn.c_str(), insn.target_addr);
        return buf;
    }
    if (insn.mnemonic == Mnemonic::DBcc) {
        std::snprintf(buf, sizeof(buf), "%s D%u, $%06X", mn.c_str(), insn.src.reg, insn.target_addr);
        return buf;
    }

    const std::string s = format_ea(insn.src);
    const std::string d = format_ea(insn.dst);
    if (!s.empty() && !d.empty()) return mn + " " + s + ", " + d;
    if (!s.empty()) return mn + " " + s;
    if (!d.empty()) return mn + " " + d;
    return mn;
}

std::optional<u32> extract_static_abs_addr(const EffectiveAddress& ea) noexcept {
    if (ea.kind == EaKind::AbsWord || ea.kind == EaKind::AbsLong) {
        return ea.imm & 0x00FFFFFFu;
    }
    return std::nullopt;
}

} // namespace xmvsf::m68k
