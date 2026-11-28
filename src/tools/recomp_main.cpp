#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/m68k/cfg_analyzer.hpp"
#include "xmvsf/m68k/recompiler.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace xmvsf;

namespace {

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " --assets <extracted_dir> --out-dir <recomp_out_dir> [options]\n\n"
        << "Phase 2 Static CFG Analyzer & Motorola 68000 -> C++20 Recompiler for XMVSF\n\n"
        << "Options:\n"
        << "  --assets <dir>          Directory with rom_opcodes.bin and rom_data.bin\n"
        << "  --out-dir <dir>         Directory for generated C++20 sources and recomp_report.json\n"
        << "  --funcs-per-tu <N>      Functions per generated .cpp file (default: 150)\n"
        << "  --seed <hex_addr>       Additional function entry seed (can be repeated)\n"
        << "  --seeds-file <path>     Text file with one hex address per line\n"
        << "  --no-comments           Omit M68k disassembly comments in generated C++20\n"
        << "  --dump-disasm <addr>    Print disassembly of discovered function at hex address\n"
        << "  -h, --help              Show this help\n";
}

bool parse_hex_u32(const std::string& s, u32& out) {
    try {
        std::size_t idx = 0;
        const unsigned long v = std::stoul(s, &idx, 16);
        if (idx == 0) return false;
        out = static_cast<u32>(v) & 0x00FFFFFFu;
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

int main(int argc, char** argv) {
    fs::path assets_dir = "extracted";
    fs::path out_dir = "recomp_out";
    m68k::CfgOptions cfg_opts{};
    m68k::RecompileOptions emit_opts{};
    std::vector<u32> dump_addrs;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--assets" && i + 1 < argc) {
            assets_dir = argv[++i];
        } else if (arg == "--out-dir" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (arg == "--funcs-per-tu" && i + 1 < argc) {
            emit_opts.functions_per_tu = static_cast<std::size_t>(std::stoul(argv[++i]));
        } else if (arg == "--seed" && i + 1 < argc) {
            u32 addr = 0;
            if (!parse_hex_u32(argv[++i], addr)) {
                std::cerr << "Invalid --seed hex address\n";
                return 1;
            }
            cfg_opts.extra_seeds.push_back(addr);
        } else if (arg == "--seeds-file" && i + 1 < argc) {
            std::ifstream sf(argv[++i]);
            if (!sf) {
                std::cerr << "Cannot open seeds file\n";
                return 1;
            }
            std::string line;
            while (std::getline(sf, line)) {
                if (line.empty() || line[0] == '#') continue;
                u32 addr = 0;
                if (parse_hex_u32(line, addr)) {
                    cfg_opts.extra_seeds.push_back(addr);
                }
            }
        } else if (arg == "--no-comments") {
            emit_opts.emit_disasm_comments = false;
        } else if (arg == "--dump-disasm" && i + 1 < argc) {
            u32 addr = 0;
            if (parse_hex_u32(argv[++i], addr)) {
                dump_addrs.push_back(addr);
            }
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    std::vector<u8> rom_opcodes;
    std::vector<u8> rom_data;
    std::string err;

    if (!core::read_binary_file(assets_dir / "rom_opcodes.bin", rom_opcodes, err)) {
        std::cerr << "Error: " << err << "\n"
                  << "Run xmvsf_extract with xmvsf.key first to produce rom_opcodes.bin.\n";
        return 2;
    }
    if (!core::read_binary_file(assets_dir / "rom_data.bin", rom_data, err)) {
        std::cerr << "Error: " << err << "\n";
        return 2;
    }

    std::cout << "=== XMVSF Phase 2 Static CFG Analyzer & M68k -> C++20 Recompiler ===\n";
    std::cout << "Analyzing Dual-View ROM (" << rom_opcodes.size() << " bytes)...\n";

    const auto cfg = m68k::analyze_cps2_cfg(rom_opcodes, rom_data, cfg_opts);

    std::printf("\nCFG Analysis Summary:\n");
    std::printf("  Reset SSP / PC             : 0x%08X / 0x%06X\n", cfg.reset_ssp, cfg.reset_pc);
    std::printf("  Functions discovered       : %zu\n", cfg.stats.function_count);
    std::printf("  Instructions decoded       : %zu (unknown: %zu)\n",
                cfg.stats.instruction_count, cfg.stats.unknown_insn_count);
    std::printf("  Unique code bytes          : %zu bytes (%.2f KB)\n",
                cfg.stats.unique_code_bytes,
                static_cast<double>(cfg.stats.unique_code_bytes) / 1024.0);
    std::printf("  PC-relative jump tables    : %zu resolved (%zu targets)\n",
                cfg.stats.jump_tables_resolved, cfg.stats.jump_table_targets);
    std::printf("  Unresolved indirect sites  : %zu\n", cfg.stats.unresolved_indirect_sites);

    std::size_t mmio_funcs = 0;
    for (const auto& [addr, fn] : cfg.functions) {
        if (!fn.mmio_accesses.empty()) mmio_funcs++;
    }
    std::printf("  Functions touching MMIO    : %zu\n", mmio_funcs);

    for (u32 addr : dump_addrs) {
        if (auto it = cfg.functions.find(addr); it != cfg.functions.end()) {
            std::printf("\n--- Disassembly: %s (0x%06X, %zu insns) ---\n",
                        it->second.name.c_str(), addr, it->second.instructions.size());
            std::size_t shown = 0;
            for (const auto& [pc, insn] : it->second.instructions) {
                std::printf("  %06X: %-28s\n", pc, m68k::format_insn(insn).c_str());
                if (++shown >= 40) {
                    std::printf("  ... (%zu more instructions)\n", it->second.instructions.size() - shown);
                    break;
                }
            }
        }
    }

    emit_opts.output_dir = out_dir;
    const auto res = m68k::emit_cpp20_recompilation(cfg, emit_opts);
    if (!res.ok) {
        std::cerr << "Error emitting C++20 code: " << res.error << "\n";
        return 3;
    }

    std::printf("\nC++20 Recompilation Complete:\n");
    std::printf("  Output directory           : %s\n", out_dir.string().c_str());
    std::printf("  Files written              : %zu\n", res.files_written);
    std::printf("  Functions emitted          : %zu\n", res.functions_emitted);
    std::printf("  Instructions emitted       : %zu (unsupported: %zu)\n",
                res.instructions_emitted, res.unsupported_insns);
    return 0;
}
