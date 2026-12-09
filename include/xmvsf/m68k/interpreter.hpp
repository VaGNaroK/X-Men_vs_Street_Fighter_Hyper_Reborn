#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/decoder.hpp"

#include <set>
#include <span>
#include <unordered_map>

namespace xmvsf::m68k {

/// Dynamic execution telemetry & seed discovery collector for Phase 2 + Phase 4.
struct TraceCollector {
    bool enabled = true;
    u64 total_insns = 0;
    u64 unknown_insns = 0;
    u64 vblank_irqs = 0;
    u64 raster_irqs = 0;

    std::set<u32> discovered_functions;     // All dynamic BSR/JSR targets + indirect JMP/JSR targets
    std::set<u32> indirect_targets;         // Targets specifically reached via indirect JMP/JSR
    std::unordered_map<u32, u64> pc_hits;   // Execution frequency per PC (for hot-loop diagnostics)
    std::unordered_map<u32, std::set<u32>> indirect_edges; // src_pc -> set of dynamic targets
};

/// Exact single-step Motorola 68000 reference interpreter sharing `M68kContext` and `hal::MemoryBus`.
///
/// Serves two roles:
/// 1. Trace-guided discovery of indirect jump/call targets during real CPS-2 boot & gameplay.
/// 2. Reference oracle for frame-by-frame differential verification of recompiled C++20 code.
class M68kInterpreter {
public:
    M68kInterpreter(M68kContext& ctx, std::span<const u8> rom_opcodes_be) noexcept
        : ctx_(ctx), rom_opcodes_(rom_opcodes_be) {}

    /// Executes one M68k instruction at `ctx.pc`, returning approximate M68k cycles consumed.
    u32 step(TraceCollector* trace = nullptr);

    /// Asserts a hardware autovector IRQ line (e.g., level 2 = V-Blank, level 4 = Raster).
    /// Remains pending until the M68k SR IPL mask permits servicing it (just like real 68000 silicon).
    void assert_irq(u8 level) noexcept;

    /// Services the highest pending IRQ if SR IPL mask permits. Returns true if taken.
    bool service_pending_irq(TraceCollector* trace = nullptr) noexcept;

    /// Executes up to `cycle_budget` M68k cycles (one CPS-2 frame is ~150,000 effective cycles).
    u64 run_cycles(u64 cycle_budget, TraceCollector* trace = nullptr);

    /// Optional read-only write observer for Spec 013 (`RF-05`) watch PC attribution in interpreter mode.
    /// Zero overhead when null; does not apply to static recompiled code in `recomp_out/`.
    using WriteWatchFn = void (*)(void* user, u32 pc, u32 addr, u8 width_bytes, u32 val) noexcept;
    void set_write_watch(WriteWatchFn fn, void* user) noexcept {
        write_watch_fn_   = fn;
        write_watch_user_ = user;
    }

private:
    u32 eval_ea_addr(const EffectiveAddress& ea, OpSize sz) noexcept;
    u32 read_ea(const EffectiveAddress& ea, OpSize sz) noexcept;
    void write_ea(const EffectiveAddress& ea, OpSize sz, u32 val) noexcept;
    void exec_movem(const DecodedInsn& insn) noexcept;
    void exec_movep(const DecodedInsn& insn) noexcept;

    M68kContext& ctx_;
    std::span<const u8> rom_opcodes_;
    u8 pending_irq_mask_ = 0; ///< Bitmask of asserted IRQ levels 1..7
    u32 last_step_pc_ = 0u;
    WriteWatchFn write_watch_fn_ = nullptr;
    void* write_watch_user_ = nullptr;
};

} // namespace xmvsf::m68k
