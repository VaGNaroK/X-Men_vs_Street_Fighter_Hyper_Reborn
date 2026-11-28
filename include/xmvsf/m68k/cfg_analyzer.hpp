#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/m68k/decoder.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace xmvsf::m68k {

struct JumpTableInfo {
    u32 jump_insn_addr = 0;   // Address of the indirect JMP/JSR
    u32 table_addr = 0;       // Address of offset/pointer table in ROM data
    bool is_word_offsets = true;
    std::vector<u32> targets;
};

struct IndirectSite {
    u32 func_addr = 0;
    u32 insn_addr = 0;
    std::string disasm;
    bool resolved_by_table = false;
};

struct MmioAccess {
    u32 insn_addr = 0;
    u32 mmio_addr = 0;
    const char* region = "";
};

struct FunctionCfg {
    u32 entry_addr = 0;
    std::string name;
    std::map<u32, DecodedInsn> instructions; // Sorted by address
    std::set<u32> internal_labels;           // Intra-function branch targets
    std::set<u32> callees;                   // Direct BSR/JSR/tail-call targets
    std::vector<MmioAccess> mmio_accesses;
    bool is_interrupt_handler = false;
};

struct CfgStats {
    std::size_t function_count = 0;
    std::size_t instruction_count = 0;
    std::size_t unknown_insn_count = 0;
    std::size_t unique_code_bytes = 0;
    std::size_t jump_tables_resolved = 0;
    std::size_t jump_table_targets = 0;
    std::size_t unresolved_indirect_sites = 0;
};

struct CfgAnalysis {
    u32 reset_ssp = 0;
    u32 reset_pc = 0;
    std::map<u32, FunctionCfg> functions;
    std::vector<JumpTableInfo> jump_tables;
    std::vector<IndirectSite> indirect_sites;
    CfgStats stats{};
};

struct CfgOptions {
    std::size_t max_functions = 20000;
    std::size_t max_insns_per_function = 8192;
    u32 tail_call_distance_threshold = 0x2000u;
    bool discover_jump_tables = true;
    std::vector<u32> extra_seeds;
};

/// Performs recursive-descent static CFG analysis over a CPS-2 Dual-View ROM.
///
/// @param rom_opcodes_be Decrypted Big-Endian M68k opcode ROM (used for instruction decoding & reset vector)
/// @param rom_data_be    Unencrypted Big-Endian M68k data ROM (used for IRQ vectors & jump tables)
[[nodiscard]] CfgAnalysis analyze_cps2_cfg(
    std::span<const u8> rom_opcodes_be,
    std::span<const u8> rom_data_be,
    const CfgOptions& options = {});

} // namespace xmvsf::m68k
