#include "xmvsf/m68k/hybrid_runner.hpp"

namespace xmvsf::m68k {

namespace {
constexpr u64 kHybridCyclesPerFrame = 150000u;
} // namespace

HybridRunner::HybridRunner(
    hal::MemoryBus& bus,
    std::span<const u8> rom_opcodes_be,
    const std::unordered_map<u32, RecompFn>& dispatch_table)
    : bus_(bus),
      rom_opcodes_(rom_opcodes_be),
      dispatch_table_(dispatch_table),
      interp_(ctx_, rom_opcodes_be) {
    reset();
}

void HybridRunner::reset() {
    ctx_.reset(bus_);
    stats_ = HybridStats{};
    install_callbacks();
}

void HybridRunner::install_callbacks() {
    ctx_.dispatch_table = &dispatch_table_;
    ctx_.on_unmapped_target = [this](M68kContext&, u32 target_pc) {
        handle_unmapped_target(target_pc);
    };
}

void HybridRunner::handle_unmapped_target(u32 target_pc) {
    stats_.fallback_entries++;
    if (target_pc >= 0x000080u && target_pc < rom_opcodes_.size() && (target_pc & 1u) == 0u) {
        stats_.new_seeds.insert(target_pc);
    }

    ctx_.pc = target_pc & 0x00FFFFFFu;
    const u32 entry_sp = ctx_.a[7];
    const bool entry_sup = ctx_.supervisor();

    // Step the M68k reference interpreter until:
    // 1. Execution yields or finishes frame target
    // 2. Execution returns (RTS/RTE/RTR) to caller (A7 increased above entry_sp in same mode)
    // 3. Execution transitions to a mapped native C++20 function (via JSR/BSR/JMP/TRAP)
    while (!ctx_.yield_requested) {
        if (ctx_.cycles >= ctx_.cycle_limit && ctx_.on_cycle_budget) {
            ctx_.on_cycle_budget(ctx_);
            if (ctx_.yield_requested) break;
        }
        if (ctx_.pending_irq_mask != 0) {
            const u32 pre_pc = ctx_.pc;
            ctx_.service_pending_irq(pre_pc);
            if (ctx_.yield_requested) break;
            if (ctx_.pc != pre_pc) {
                // IRQ returned to pre_pc (already handled by RTE); continue cleanly
            }
        }
        if (ctx_.stopped) {
            if (ctx_.on_cycle_budget) {
                ctx_.cycles = ctx_.cycle_limit;
                ctx_.on_cycle_budget(ctx_);
                continue;
            }
            break;
        }

        const u32 cur_pc = ctx_.pc & 0x00FFFFFFu;
        const DecodedInsn peek = (cur_pc < rom_opcodes_.size())
            ? decode_m68k(rom_opcodes_, cur_pc)
            : DecodedInsn{};

        const bool is_ret = (peek.mnemonic == Mnemonic::RTS ||
                             peek.mnemonic == Mnemonic::RTE ||
                             peek.mnemonic == Mnemonic::RTR);

        interp_.step(nullptr);
        stats_.fallback_insns++;

        // Sentinel return from HybridRunner::call_subroutine (kSentinelRet = 0x00000000)
        if ((ctx_.pc & 0x00FFFFFFu) == 0u) {
            return;
        }

        // If RTS/RTE popped our caller's return frame, hand control right back to the native caller!
        if (is_ret) {
            if (ctx_.supervisor() == entry_sup && ctx_.a[7] > entry_sp) {
                return;
            }
            // Also if RTE switched back to supervisor mode (e.g. coroutine yield to 0x00032C)
            if (ctx_.pc == 0x00032Cu) {
                return;
            }
        }

        // If we jumped/called/trapped into a natively compiled function, re-enter native C++20!
        if (peek.flow == FlowKind::Call || peek.flow == FlowKind::UnconditionalJump ||
            peek.mnemonic == Mnemonic::TRAP) {
            const u32 next_tgt = ctx_.pc & 0x00FFFFFFu;
            if (dispatch_table_.count(next_tgt) > 0) {
                if (peek.flow == FlowKind::Call) {
                    const u32 expected_ret = (cur_pc + peek.length) & 0x00FFFFFFu;
                    ctx_.dispatch_indirect(next_tgt);
                    if (ctx_.yield_requested) return;
                    if (ctx_.pc != expected_ret) {
                        // Returned to a non-standard address (e.g., coroutine switch) -> unwind to caller
                        return;
                    }
                    continue;
                } else {
                    ctx_.dispatch_indirect(next_tgt);
                    return;
                }
            } else if (next_tgt >= 0x000080u && next_tgt < rom_opcodes_.size() && (next_tgt & 1u) == 0u) {
                stats_.new_seeds.insert(next_tgt);
            }
        }
    }
}

void HybridRunner::run_frames(
    u64 num_frames,
    std::function<void(u64 frame_idx, M68kContext&, hal::MemoryBus&)> on_frame) {
    for (u64 i = 0; i < num_frames; ++i) {
        if (on_frame) {
            on_frame(stats_.frames_executed, ctx_, bus_);
        }
        step_frame();
        if ((ctx_.pc & 0x00FFFFFFu) == 0u) break;
    }
}

void HybridRunner::step_frame() {
    // Exact CPS-2 262-scanline frame schedule (150,000 M68k cycles @ 59.64 Hz):
    //   Phase 0 (scanlines 0..15):  V-Blank completes -> top-of-frame PPU registers ready -> snapshot Slice 0
    //   Phase 1 (scanline line1):   Optional Level 4 Raster IRQ 1 -> snapshot Slice 1
    //   Phase 2 (scanline line2):   Optional Level 4 Raster IRQ 2 -> snapshot Slice 2
    //   Phase 3 (scanline 262):     Level 2 V-Blank asserted & cooperative frame yield
    constexpr u64 kTotalScanlines = 262u;
    constexpr u64 kActiveStartScanline = 16u;
    const u64 frame_start = ctx_.cycles;
    const u64 frame_end = frame_start + kHybridCyclesPerFrame;
    const u64 active_start_cycles = frame_start + (kHybridCyclesPerFrame * kActiveStartScanline) / kTotalScanlines;

    int phase = 0; // 0 = waiting for scanline 16, 1 = waiting for line1, 2 = waiting for line2, 3 = waiting for V-Blank
    u16 raster_line1 = 0u;
    u16 raster_line2 = 0u;

    auto schedule_after_active_start = [&](M68kContext& c) {
        // CPS-2 Raster IRQ 0 (0x80414E): stages like Catacombs/Sewer (071274) and 0722A2 write
        // 0x0000 here to fire Level 4 at scanline 0 (loading top-band Scroll 3 X/Y + shifting
        // bottom-band values for the mid-screen IRQ at 0x804150). Disabled when >= 240 (0x0200).
        if (bus_.ppu().raster_irq_line0() < 240u) {
            c.assert_irq(4u);
            c.service_pending_irq(c.pc);
        }
        bus_.ppu().begin_raster_frame();
        raster_line1 = bus_.ppu().raster_irq_line1();
        raster_line2 = bus_.ppu().raster_irq_line2();

        if (raster_line1 > 0u && raster_line1 < 240u) {
            phase = 1;
            const u64 target = frame_start + (kHybridCyclesPerFrame * raster_line1) / kTotalScanlines;
            c.cycle_limit = (target > c.cycles) ? target : (c.cycles + 64u);
        } else if (raster_line2 > 0u && raster_line2 < 240u) {
            phase = 2;
            const u64 target = frame_start + (kHybridCyclesPerFrame * raster_line2) / kTotalScanlines;
            c.cycle_limit = (target > c.cycles) ? target : (c.cycles + 64u);
        } else {
            phase = 3;
            c.cycle_limit = frame_end;
        }
    };

    ctx_.yield_requested = false;
    ctx_.cycle_limit = active_start_cycles;
    ctx_.on_cycle_budget = [&](M68kContext& c) {
        if (phase == 0) {
            schedule_after_active_start(c);
            return;
        }
        if (phase == 1) {
            // Schedule next event BEFORE running the Raster IRQ so it does not re-enter phase 1
            if (raster_line2 > raster_line1 && raster_line2 < 240u) {
                phase = 2;
                const u64 target = frame_start + (kHybridCyclesPerFrame * raster_line2) / kTotalScanlines;
                c.cycle_limit = (target > c.cycles + 2000u) ? target : (c.cycles + 2000u);
            } else {
                phase = 3;
                c.cycle_limit = frame_end;
            }
            c.assert_irq(4u);
            c.service_pending_irq(c.pc);
            bus_.ppu().record_raster_split(raster_line1);
            return;
        }
        if (phase == 2) {
            phase = 3;
            c.cycle_limit = frame_end;
            c.assert_irq(4u);
            c.service_pending_irq(c.pc);
            bus_.ppu().record_raster_split(raster_line2);
            return;
        }

        // Phase 3: End of frame — assert Level 2 V-Blank and yield with empty C++ call stack!
        stats_.frames_executed++;
        c.assert_irq(2u);
        stats_.vblank_irqs++;
        c.yield_requested = true;
    };

    while (!ctx_.yield_requested) {
        const u32 target = ctx_.pc & 0x00FFFFFFu;
        if (target == 0u) break;
        ctx_.dispatch_indirect(target);
    }
    stats_.native_calls = ctx_.native_calls;
}

HybridRunner::CpuSnapshot HybridRunner::capture_cpu() const noexcept {
    CpuSnapshot s{};
    s.d = ctx_.d;
    s.a = ctx_.a;
    s.usp = ctx_.usp;
    s.ssp = ctx_.ssp;
    s.pc = ctx_.pc;
    s.sr = ctx_.sr;
    s.pending_irq_mask = ctx_.pending_irq_mask;
    s.stopped = ctx_.stopped ? 1u : 0u;
    s.mvc2_assist_shield_mask = ctx_.mvc2_assist_shield_mask;
    s.mvc2_team_hyper_p2_mask = ctx_.mvc2_team_hyper_p2_mask;
    s.mvc2_in_p2_hook = ctx_.mvc2_in_p2_hook ? 1u : 0u;
    s.cycles = ctx_.cycles;
    return s;
}

void HybridRunner::restore_cpu(const CpuSnapshot& snap) noexcept {
    ctx_.d = snap.d;
    ctx_.a = snap.a;
    ctx_.usp = snap.usp;
    ctx_.ssp = snap.ssp;
    ctx_.pc = snap.pc;
    ctx_.sr = snap.sr;
    ctx_.pending_irq_mask = snap.pending_irq_mask;
    ctx_.stopped = (snap.stopped != 0);
    ctx_.mvc2_assist_shield_mask = snap.mvc2_assist_shield_mask;
    ctx_.mvc2_team_hyper_p2_mask = snap.mvc2_team_hyper_p2_mask;
    ctx_.mvc2_in_p2_hook = (snap.mvc2_in_p2_hook != 0u);
    ctx_.cycles = snap.cycles;
    ctx_.yield_requested = false;
}

void HybridRunner::call_subroutine(u32 entry_addr, u64 max_cycles) {
    // Isolate nested synthetic subroutine calls (e.g. Parry / Combo Breaker VFX sub_06B7F2):
    // 1. Mask all IRQs (SR=0x2700, pending_irq_mask=0) and clear STOP so a stray VBlank/Raster
    //    IRQ can NEVER fire inside the helper call and corrupt the live game stack or reset M68k.
    // 2. Preserve 128 bytes of stack RAM below A7 so pushing kSentinelRet and local frames
    //    leaves the caller's live stack memory 100% untouched.
    constexpr std::size_t kStackBackupBytes = 128u;
    std::array<u8, kStackBackupBytes> stack_backup{};
    const u32 sp_base = (ctx_.a[7] & 0x00FFFFFFu) - static_cast<u32>(kStackBackupBytes);
    for (std::size_t i = 0u; i < kStackBackupBytes; ++i) {
        stack_backup[i] = bus_.read8(sp_base + static_cast<u32>(i));
    }

    ctx_.stopped = false;
    ctx_.pending_irq_mask = 0u;
    ctx_.sr = 0x2700u; // Supervisor mode, IRQ priority mask = 7 (all maskable IRQs blocked)
    ctx_.yield_requested = false;
    ctx_.cycle_limit = ctx_.cycles + max_cycles;
    ctx_.on_cycle_budget = [](M68kContext& c) {
        c.yield_requested = true;
    };

    constexpr u32 kSentinelRet = 0x00000000u;
    ctx_.push32(kSentinelRet);
    ctx_.dispatch_indirect(entry_addr & 0x00FFFFFFu);
    stats_.native_calls = ctx_.native_calls;

    // Restore preserved stack bytes
    for (std::size_t i = 0u; i < kStackBackupBytes; ++i) {
        bus_.write8(sp_base + static_cast<u32>(i), stack_backup[i]);
    }
}

} // namespace xmvsf::m68k
