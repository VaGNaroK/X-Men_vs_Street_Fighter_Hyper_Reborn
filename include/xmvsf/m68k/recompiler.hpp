#pragma once

#include "xmvsf/m68k/cfg_analyzer.hpp"

#include <filesystem>
#include <string>

namespace xmvsf::m68k {

struct RecompileOptions {
    std::filesystem::path output_dir;
    std::size_t functions_per_tu = 150; // Chunked C++20 translation units for parallel compilation
    bool emit_disasm_comments = true;
};

struct RecompileResult {
    bool ok = false;
    std::size_t files_written = 0;
    std::size_t functions_emitted = 0;
    std::size_t instructions_emitted = 0;
    std::size_t unsupported_insns = 0;
    std::string error;
};

/// Emits compilable C++20 translation units, dispatch table header, and JSON CFG/MMIO report
/// from an analyzed CPS-2 CFG.
[[nodiscard]] RecompileResult emit_cpp20_recompilation(
    const CfgAnalysis& cfg,
    const RecompileOptions& options);

} // namespace xmvsf::m68k
