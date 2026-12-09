#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/interpreter.hpp"

#include <functional>
#include <set>
#include <span>
#include <unordered_map>

namespace xmvsf::m68k {

struct HybridStats {
    u64 frames_executed = 0;
    u64 native_calls = 0;
    u64 fallback_entries = 0;
    u64 fallback_insns = 0;
    u64 vblank_irqs = 0;
    std::set<u32> new_seeds;
};

/// Hybrid Native C++20 + M68k Interpreter Fallback Execution Engine (Phase 2/4).
///
/// Runs statically recompiled C++20 functions natively on the host CPU.
/// Whenever execution reaches an indirect target or mid-function resume PC not yet
/// in `dispatch_table`, seamlessly falls back to `M68kInterpreter`, records the address
/// as a new seed for `xmvsf_recomp`, and re-enters native C++20 at the first mapped target
/// or upon returning to the caller.
class HybridRunner {
public:
    HybridRunner(
        hal::MemoryBus& bus,
        std::span<const u8> rom_opcodes_be,
        const std::unordered_map<u32, RecompFn>& dispatch_table);

    /// Resets M68k CPU state to hardware Reset vector (SSP/PC from opcode bus).
    void reset();

    /// Runs `num_frames` frames (~150,000 M68k cycles/frame) in native C++20 hybrid mode.
    /// Optional `on_frame` callback fires at each V-Blank boundary (for rendering/input/screenshots).
    void run_frames(
        u64 num_frames,
        std::function<void(u64 frame_idx, M68kContext&, hal::MemoryBus&)> on_frame = {});

    /// Executes exactly 1 CPS-2 frame (~150,000 M68k cycles) and cleanly unwinds the host C++ stack
    /// at the frame boundary so `FullMachineState` can be snapshotted/restored bit-exact for GGPO rollback!
    void step_frame();

    /// Executes a single M68k subroutine call (e.g. for differential verification) until it returns.
    void call_subroutine(u32 entry_addr, u64 max_cycles = 20000000u);

    struct CpuSnapshot {
        std::array<u32, 8> d{};
        std::array<u32, 8> a{};
        u32 usp = 0;
        u32 ssp = 0;
        u32 pc  = 0;
        u16 sr  = 0x2700u;
        u8 pending_irq_mask = 0;
        u8 stopped = 0;
        u8 mvc2_assist_shield_mask = 0;
        u8 mvc2_team_hyper_p2_mask = 0;
        u8 mvc2_in_p2_hook = 0;
        u64 cycles = 0;
    };

    [[nodiscard]] CpuSnapshot capture_cpu() const noexcept;
    void restore_cpu(const CpuSnapshot& snap) noexcept;

    [[nodiscard]] M68kContext& ctx() noexcept { return ctx_; }
    [[nodiscard]] const M68kContext& ctx() const noexcept { return ctx_; }
    [[nodiscard]] M68kInterpreter& interpreter() noexcept { return interp_; }
    [[nodiscard]] const HybridStats& stats() const noexcept { return stats_; }

private:
    void install_callbacks();
    void handle_unmapped_target(u32 target_pc);

    hal::MemoryBus& bus_;
    std::span<const u8> rom_opcodes_;
    const std::unordered_map<u32, RecompFn>& dispatch_table_;
    M68kContext ctx_{};
    M68kInterpreter interp_;
    HybridStats stats_{};

    u64 target_frames_ = 0;
    std::function<void(u64, M68kContext&, hal::MemoryBus&)> frame_cb_;
};

} // namespace xmvsf::m68k
