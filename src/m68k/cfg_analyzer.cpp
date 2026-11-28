#include "xmvsf/m68k/cfg_analyzer.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <limits>
#include <unordered_set>

namespace xmvsf::m68k {

namespace {

[[nodiscard]] bool is_valid_code_addr(u32 addr, std::size_t rom_size) noexcept {
    return (addr & 1u) == 0u && addr >= 0x000080u && static_cast<std::size_t>(addr) + 2u <= rom_size;
}

[[nodiscard]] const char* classify_mmio(u32 addr) noexcept {
    const u32 a = addr & 0x00FFFFFFu;
    if (a >= 0x400000u && a <= 0x40000Fu) return "CPS2_OBJ_OUT";
    if (a >= 0x618000u && a <= 0x619FFFu) return "QSOUND_SHRAM";
    if (a >= 0x700000u && a <= 0x70FFFFu) return "OBJ_RAM";
    if ((a >= 0x800100u && a <= 0x80013Fu) || (a >= 0x804100u && a <= 0x80413Fu)) return "CPS_A_REG";
    if ((a >= 0x800140u && a <= 0x80017Fu) || (a >= 0x804140u && a <= 0x80417Fu)) return "CPS_B_REG";
    if (a >= 0x804000u && a <= 0x8040FFu) return "CPS2_IO";
    if (a >= 0x900000u && a <= 0x92FFFFu) return "VRAM";
    return nullptr;
}

[[nodiscard]] std::string make_func_name(u32 addr, bool is_irq) {
    char buf[32]{};
    if (addr == 0x0000E2u) return "entry_reset_0000E2";
    if (addr == 0x000538u) return "irq_vblank_000538";
    if (addr == 0x000552u) return "irq_raster_000552";
    if (addr == 0x000560u) return "irq_level6_000560";
    std::snprintf(buf, sizeof(buf), "%s_%06X", is_irq ? "vec" : "sub", addr);
    return buf;
}

/// Attempts to recognize Capcom's idiomatic jump tables:
/// Pattern 1 (PC-relative 16-bit signed offset table):
///   MOVE.W table(PC,Dm.W), Dn
///   JMP    base(PC,Dn.W)       (table may sit right after JMP or after an intervening RTS)
/// Pattern 2 (PC-relative 32-bit function pointer table):
///   MOVEA.L table(PC,Dn.W), Am
///   JMP/JSR (Am)
/// Always reads table words/longs from unencrypted `rom_data_be` (CPS-2 Dual-View!).
bool try_discover_pc_jump_table(
    const DecodedInsn& jmp_insn,
    const std::map<u32, DecodedInsn>& func_insns,
    std::span<const u8> rom_opcodes_be,
    std::span<const u8> rom_data_be,
    JumpTableInfo& out_table) {
    auto it = func_insns.find(jmp_insn.addr);
    const DecodedInsn* prev = nullptr;
    if (it != func_insns.begin()) {
        auto pit = std::prev(it);
        if (pit->second.addr + pit->second.length == jmp_insn.addr) {
            prev = &pit->second;
        }
    }

    // Pattern 2: MOVEA.L table(PC,Dn), Am ; JMP/JSR (Am)
    // Note: M68k PC-relative reads use Program Space (FC=Program), so CPS-2 decrypts them -> read from rom_opcodes_be!
    if ((jmp_insn.mnemonic == Mnemonic::JMP || jmp_insn.mnemonic == Mnemonic::JSR) &&
        jmp_insn.dst.kind == EaKind::AddrInd &&
        prev != nullptr &&
        prev->mnemonic == Mnemonic::MOVEA &&
        prev->size == OpSize::Long &&
        prev->src.kind == EaKind::PcIndex &&
        prev->dst.kind == EaKind::AddrReg &&
        prev->dst.reg == jmp_insn.dst.reg) {
        u32 table_start = prev->src.imm;
        const u32 after_jmp = jmp_insn.addr + jmp_insn.length;
        if (table_start < after_jmp && table_start + 4u == after_jmp) {
            table_start = after_jmp;
        }
        if (!is_valid_code_addr(table_start, rom_opcodes_be.size())) {
            return false;
        }

        std::vector<u32> targets;
        constexpr std::size_t kMaxPtrEntries = 256;
        for (std::size_t idx = 0; idx < kMaxPtrEntries; ++idx) {
            const u32 entry_addr = table_start + static_cast<u32>(idx * 4u);
            if (entry_addr + 4u > rom_opcodes_be.size()) break;
            const u32 raw_ptr = read_be32(rom_opcodes_be.data() + entry_addr);
            if ((raw_ptr & 0xFF000000u) != 0u || !is_valid_code_addr(raw_ptr, rom_opcodes_be.size())) {
                break;
            }
            const DecodedInsn probe = decode_m68k(rom_opcodes_be, raw_ptr);
            if (probe.mnemonic == Mnemonic::Unknown ||
                probe.mnemonic == Mnemonic::LINE_A ||
                probe.mnemonic == Mnemonic::LINE_F ||
                probe.mnemonic == Mnemonic::ILLEGAL) {
                break;
            }
            targets.push_back(raw_ptr);
        }
        if (targets.size() >= 2u) {
            out_table.jump_insn_addr = jmp_insn.addr;
            out_table.table_addr = table_start;
            out_table.is_word_offsets = false;
            out_table.targets = std::move(targets);
            return true;
        }
        return false;
    }

    // Pattern 1: MOVE.W table(PC,Dm.W), Dn ; JMP base(PC,Dn.W)
    // Also uses PC-relative Program Space -> read 16-bit offsets from rom_opcodes_be!
    if (jmp_insn.mnemonic != Mnemonic::JMP || jmp_insn.dst.kind != EaKind::PcIndex) {
        return false;
    }

    const u32 jump_base = jmp_insn.dst.imm;
    u32 table_start = jmp_insn.addr + jmp_insn.length;

    bool has_word_load = false;
    if (prev != nullptr &&
        prev->mnemonic == Mnemonic::MOVE &&
        prev->size == OpSize::Word &&
        prev->src.kind == EaKind::PcIndex) {
        has_word_load = true;
        table_start = prev->src.imm;
    }
    if (!has_word_load && jump_base != table_start) {
        return false;
    }
    if (!is_valid_code_addr(table_start, rom_opcodes_be.size())) {
        return false;
    }

    u32 min_target = std::numeric_limits<u32>::max();
    std::vector<u32> targets;
    constexpr std::size_t kMaxEntries = 256;

    for (std::size_t idx = 0; idx < kMaxEntries; ++idx) {
        const u32 entry_addr = table_start + static_cast<u32>(idx * 2u);
        if (entry_addr >= min_target) break;
        if (entry_addr + 2u > rom_opcodes_be.size()) break;

        const i16 rel = static_cast<i16>(read_be16(rom_opcodes_be.data() + entry_addr));
        if ((rel & 1) != 0) break;
        if (rel < -0x2000 || rel > 0x6000) break;

        const i64 resolved = static_cast<i64>(jump_base) + static_cast<i64>(rel);
        if (resolved < 0x80 || static_cast<std::size_t>(resolved) + 2u > rom_opcodes_be.size()) break;
        const u32 tgt = static_cast<u32>(resolved);

        if (tgt >= table_start && tgt <= entry_addr) break;

        const DecodedInsn probe = decode_m68k(rom_opcodes_be, tgt);
        if (probe.mnemonic == Mnemonic::Unknown ||
            probe.mnemonic == Mnemonic::LINE_A ||
            probe.mnemonic == Mnemonic::LINE_F ||
            probe.mnemonic == Mnemonic::ILLEGAL) {
            break;
        }

        if (tgt > table_start && tgt < min_target) {
            min_target = tgt;
        }
        targets.push_back(tgt);
    }

    if (targets.size() < 2u) {
        return false;
    }

    out_table.jump_insn_addr = jmp_insn.addr;
    out_table.table_addr = table_start;
    out_table.is_word_offsets = true;
    out_table.targets = std::move(targets);
    return true;
}

} // namespace

CfgAnalysis analyze_cps2_cfg(
    std::span<const u8> rom_opcodes_be,
    std::span<const u8> rom_data_be,
    const CfgOptions& options) {
    CfgAnalysis result{};
    if (rom_opcodes_be.size() < 0x100u || rom_data_be.size() < 0x100u) {
        return result;
    }

    // Dual-View vectors: Reset SSP/PC from opcode bus, exception/IRQ vectors from data bus
    result.reset_ssp = read_be32(rom_opcodes_be.data() + 0x00u);
    result.reset_pc  = read_be32(rom_opcodes_be.data() + 0x04u) & 0x00FFFFFFu;

    std::deque<std::pair<u32, bool>> func_queue;
    std::unordered_set<u32> queued_funcs;

    auto enqueue_func = [&](u32 addr, bool is_irq) {
        addr &= 0x00FFFFFFu;
        if (!is_valid_code_addr(addr, rom_opcodes_be.size())) return;
        if (queued_funcs.size() >= options.max_functions) return;
        if (queued_funcs.insert(addr).second) {
            func_queue.emplace_back(addr, is_irq);
        }
    };

    enqueue_func(result.reset_pc, false);

    // Seed exception & autovector interrupt handlers from 0x000008..0x0000FF (rom_data_be)
    for (u32 vec_off = 0x08u; vec_off <= 0xFCu; vec_off += 4u) {
        const u32 target = read_be32(rom_data_be.data() + vec_off) & 0x00FFFFFFu;
        // Skip ASCII text or non-ROM pointers accidentally residing in unused vector slots
        if (target >= 0x0000E0u && target < rom_opcodes_be.size() && (target & 1u) == 0u) {
            const bool is_irq = (vec_off >= 0x60u && vec_off <= 0x7Cu);
            if (is_irq || vec_off <= 0x2Cu) {
                enqueue_func(target, is_irq);
            }
        }
    }

    for (u32 seed : options.extra_seeds) {
        enqueue_func(seed, false);
    }

    std::unordered_set<u32> global_code_bytes;

    while (!func_queue.empty()) {
        const auto [entry, is_irq] = func_queue.front();
        func_queue.pop_front();

        FunctionCfg fn{};
        fn.entry_addr = entry;
        fn.is_interrupt_handler = is_irq;
        fn.name = make_func_name(entry, is_irq);

        std::deque<u32> bb_queue;
        std::unordered_set<u32> visited_pc;
        bb_queue.push_back(entry);

        while (!bb_queue.empty() && fn.instructions.size() < options.max_insns_per_function) {
            u32 pc = bb_queue.front();
            bb_queue.pop_front();

            while (is_valid_code_addr(pc, rom_opcodes_be.size()) &&
                   fn.instructions.size() < options.max_insns_per_function) {
                if (!visited_pc.insert(pc).second) {
                    break;
                }

                const DecodedInsn insn = decode_m68k(rom_opcodes_be, pc);
                fn.instructions.emplace(pc, insn);

                for (u8 b = 0; b < insn.length; ++b) {
                    global_code_bytes.insert(pc + b);
                }

                // Record MMIO references on src/dst
                if (auto abs_src = extract_static_abs_addr(insn.src)) {
                    if (const char* reg = classify_mmio(*abs_src)) {
                        fn.mmio_accesses.push_back({pc, *abs_src, reg});
                    }
                }
                if (auto abs_dst = extract_static_abs_addr(insn.dst)) {
                    if (const char* reg = classify_mmio(*abs_dst)) {
                        fn.mmio_accesses.push_back({pc, *abs_dst, reg});
                    }
                }

                if (insn.mnemonic == Mnemonic::Unknown) {
                    break;
                }

                const u32 next_pc = pc + insn.length;

                switch (insn.flow) {
                    case FlowKind::Fallthrough:
                        // If PEA pushes a nearby PC-relative code label (Capcom coroutine return pattern,
                        // e.g. PEA $00032C(PC) before JMP (A1)), ensure that address is decoded as a label!
                        if (insn.mnemonic == Mnemonic::PEA && insn.src.kind == EaKind::PcDisp16) {
                            const u32 ret_lbl = insn.src.imm & 0x00FFFFFFu;
                            if (is_valid_code_addr(ret_lbl, rom_opcodes_be.size())) {
                                fn.internal_labels.insert(ret_lbl);
                                if (!visited_pc.count(ret_lbl)) {
                                    bb_queue.push_back(ret_lbl);
                                }
                            }
                        }
                        pc = next_pc;
                        break;

                    case FlowKind::Call:
                        if (insn.has_direct_target && is_valid_code_addr(insn.target_addr, rom_opcodes_be.size())) {
                            fn.callees.insert(insn.target_addr);
                            enqueue_func(insn.target_addr, false);
                        } else if (insn.is_indirect_flow) {
                            result.indirect_sites.push_back({entry, pc, format_insn(insn), false});
                        }
                        pc = next_pc;
                        break;

                    case FlowKind::ConditionalBranch:
                        if (insn.has_direct_target && is_valid_code_addr(insn.target_addr, rom_opcodes_be.size())) {
                            fn.internal_labels.insert(insn.target_addr);
                            if (!visited_pc.count(insn.target_addr)) {
                                bb_queue.push_back(insn.target_addr);
                            }
                        }
                        pc = next_pc;
                        break;

                    case FlowKind::UnconditionalJump:
                        if (insn.has_direct_target && is_valid_code_addr(insn.target_addr, rom_opcodes_be.size())) {
                            const u32 dist = (insn.target_addr > entry)
                                ? (insn.target_addr - entry)
                                : (entry - insn.target_addr);
                            const bool is_tail_call =
                                (insn.mnemonic == Mnemonic::JMP) &&
                                (queued_funcs.count(insn.target_addr) > 0 || dist > options.tail_call_distance_threshold);
                            if (is_tail_call) {
                                fn.callees.insert(insn.target_addr);
                                enqueue_func(insn.target_addr, false);
                            } else {
                                fn.internal_labels.insert(insn.target_addr);
                                if (!visited_pc.count(insn.target_addr)) {
                                    bb_queue.push_back(insn.target_addr);
                                }
                            }
                        } else if (insn.is_indirect_flow) {
                            JumpTableInfo jt{};
                            bool resolved = false;
                            if (options.discover_jump_tables &&
                                try_discover_pc_jump_table(insn, fn.instructions, rom_opcodes_be, rom_data_be, jt)) {
                                resolved = true;
                                for (u32 tgt : jt.targets) {
                                    if (!jt.is_word_offsets) {
                                        // 32-bit pointer tables dispatch to independent top-level task/handler functions!
                                        fn.callees.insert(tgt);
                                        enqueue_func(tgt, false);
                                    } else {
                                        fn.internal_labels.insert(tgt);
                                        if (!visited_pc.count(tgt)) {
                                            bb_queue.push_back(tgt);
                                        }
                                    }
                                }
                                result.stats.jump_tables_resolved++;
                                result.stats.jump_table_targets += jt.targets.size();
                                result.jump_tables.push_back(std::move(jt));
                            }
                            result.indirect_sites.push_back({entry, pc, format_insn(insn), resolved});
                        }
                        pc = 0; // Terminate basic block
                        break;

                    case FlowKind::Return:
                    case FlowKind::TrapOrStop:
                        pc = 0; // Terminate basic block
                        break;
                }
            }
        }

        // Remove any internal label that didn't end up decoded inside this function
        for (auto it = fn.internal_labels.begin(); it != fn.internal_labels.end(); ) {
            if (fn.instructions.count(*it) == 0) {
                it = fn.internal_labels.erase(it);
            } else {
                ++it;
            }
        }

        result.stats.instruction_count += fn.instructions.size();
        for (const auto& [addr, insn] : fn.instructions) {
            if (insn.mnemonic == Mnemonic::Unknown) {
                result.stats.unknown_insn_count++;
            }
        }
        result.functions.emplace(entry, std::move(fn));
    }

    result.stats.function_count = result.functions.size();
    result.stats.unique_code_bytes = global_code_bytes.size();
    for (const auto& site : result.indirect_sites) {
        if (!site.resolved_by_table) {
            result.stats.unresolved_indirect_sites++;
        }
    }
    return result;
}

} // namespace xmvsf::m68k
