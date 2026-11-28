#include "recomp_funcs.hpp"
#include "xmvsf/audio/audio_system.hpp"
#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/m68k/hybrid_runner.hpp"
#include "xmvsf/net/rollback.hpp"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace xmvsf;

namespace {

u16 script_p1_for_frame(u64 f) noexcept {
    using namespace net::input_bit;
    if (f >= 500 && f < 506)   return kCoin;
    if (f >= 540 && f < 546)   return kStart;
    if (f >= 700 && f < 706)   return kLp;
    if (f >= 740 && f < 746)   return kLeft;
    if (f >= 770 && f < 776)   return kLp;
    if (f >= 830 && f < 836)   return kLp;
    if (f >= 1690 && f < 1710) return kRight;
    if (f >= 1715 && f < 1725) return kHp;
    if (f >= 1740 && f < 1744) return kDown;
    if (f >= 1744 && f < 1748) return static_cast<u16>(kDown | kRight);
    if (f >= 1748 && f < 1756) return static_cast<u16>(kRight | kHp);
    return 0u;
}

// Late remote P2 action injected during live combat (frames 1745..1751)
u16 script_p2_for_frame(u64 f) noexcept {
    using namespace net::input_bit;
    if (f >= 1745 && f < 1751) return static_cast<u16>(kCoin | kStart);
    return 0u;
}

} // namespace

int main(int argc, char** argv) {
    fs::path assets_dir = "extracted";
    u64 total_frames = 1760;
    u64 rollback_target = 1745;
    u64 rollback_depth = 8; // Late remote packet arrives 8 frames later at frame 1753!

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--assets" && i + 1 < argc) assets_dir = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) total_frames = std::stoull(argv[++i]);
        else if (arg == "--depth" && i + 1 < argc) rollback_depth = std::stoull(argv[++i]);
    }

    std::vector<u8> rom_data, rom_opcodes, z80_rom, qsound_pcm;
    std::string err;
    if (!core::read_binary_file(assets_dir / "rom_data.bin", rom_data, err) ||
        !core::read_binary_file(assets_dir / "rom_opcodes.bin", rom_opcodes, err) ||
        !core::read_binary_file(assets_dir / "z80_prog.bin", z80_rom, err) ||
        !core::read_binary_file(assets_dir / "qsound_pcm.bin", qsound_pcm, err)) {
        std::cerr << "Error loading extracted assets: " << err << "\n";
        return 1;
    }

    const auto dispatch = xmvsf::recomp::build_dispatch_table();
    std::cout << "=== XMVSF Phase 4 GGPO Rollback Determinism & Latency Benchmark ===\n";
    std::printf("Native C++20 functions: %zu  |  Full Machine State size: %zu bytes (%.1f KB)\n",
                dispatch.size(),
                sizeof(net::FullMachineState),
                static_cast<double>(sizeof(net::FullMachineState)) / 1024.0);
    std::printf("Scenario: 0..%llu frames (Boot -> Team Select -> Live Combat + Real Z80/QSound)\n",
                static_cast<unsigned long long>(total_frames));
    std::printf("Injecting %llu-frame remote input misprediction at frame %llu (packet arrives at frame %llu)\n\n",
                static_cast<unsigned long long>(rollback_depth),
                static_cast<unsigned long long>(rollback_target),
                static_cast<unsigned long long>(rollback_target + rollback_depth));

    // =========================================================================
    // Machine A: Ground Truth (all P1 & P2 inputs known on time, zero rollbacks)
    // =========================================================================
    hal::MemoryBus bus_a;
    bus_a.load_program_rom(rom_data, rom_opcodes);
    audio::AudioSystem audio_a;
    audio_a.init(bus_a, z80_rom, qsound_pcm);
    m68k::HybridRunner runner_a(bus_a, rom_opcodes, dispatch);

    for (u64 f = 0; f < total_frames; ++f) {
        net::unpack_frame_input(net::FrameInput{script_p1_for_frame(f), script_p2_for_frame(f)}, bus_a.input());
        runner_a.step_frame();
        audio_a.step_frame(nullptr, false);
    }
    const auto final_a = net::capture_full_state(total_frames, bus_a, runner_a, &audio_a);

    // =========================================================================
    // Machine B: GGPO Rollback Manager with delayed remote packets!
    // =========================================================================
    hal::MemoryBus bus_b;
    bus_b.load_program_rom(rom_data, rom_opcodes);
    audio::AudioSystem audio_b;
    audio_b.init(bus_b, z80_rom, qsound_pcm);
    m68k::HybridRunner runner_b(bus_b, rom_opcodes, dispatch);

    net::RollbackManager rb(16);
    auto step_b = [&](net::FrameInput fi, bool is_resim) {
        net::unpack_frame_input(fi, bus_b.input());
        runner_b.step_frame();
        audio_b.step_frame(nullptr, !is_resim);
    };
    auto save_b = [&](u64 frame) {
        return net::capture_full_state(frame, bus_b, runner_b, &audio_b);
    };
    auto load_b = [&](const net::FullMachineState& st) {
        return net::restore_full_state(st, bus_b, runner_b, &audio_b);
    };

    for (u64 f = 0; f < total_frames; ++f) {
        // Advance locally with P1 input (P2 is predicted until confirmed packet arrives!)
        rb.advance_local_frame(script_p1_for_frame(f), step_b, save_b);

        // Simulate network latency: remote P2 packet for frame (f + 1 - rollback_depth) arrives now!
        if (f + 1u >= rollback_depth) {
            const u64 arriving_frame = (f + 1u) - rollback_depth;
            rb.receive_remote_input(arriving_frame, script_p2_for_frame(arriving_frame), step_b, save_b, load_b);
        }
    }
    // Deliver remaining in-flight packets for the tail frames
    for (u64 rem = total_frames - rollback_depth; rem < total_frames; ++rem) {
        rb.receive_remote_input(rem, script_p2_for_frame(rem), step_b, save_b, load_b);
    }

    const auto final_b = net::capture_full_state(total_frames, bus_b, runner_b, &audio_b);
    const auto& rbs = rb.stats();

    std::printf("Rollback Telemetry:\n");
    std::printf("  Rollbacks triggered        : %llu\n", static_cast<unsigned long long>(rbs.rollbacks_triggered));
    std::printf("  Total resimulated frames   : %llu (max depth=%llu frames)\n",
                static_cast<unsigned long long>(rbs.total_resim_frames),
                static_cast<unsigned long long>(rbs.max_rollback_depth));
    std::printf("  SaveState latency          : %.1f us (%.3f ms)\n", rbs.last_save_us, rbs.last_save_us / 1000.0);
    std::printf("  Last %llu-frame rollback time : %.2f ms (frame budget @ 59.64 Hz = 16.77 ms)\n",
                static_cast<unsigned long long>(rbs.max_rollback_depth),
                rbs.last_rollback_ms);
    std::printf("  Ground Truth Full CRC-32   : 0x%08X (Bus=0x%08X, M68k PC=0x%06X, Z80 PC=0x%04X)\n",
                final_a.checksum_crc32, final_a.bus.checksum_crc32, final_a.cpu.pc, final_a.audio.pc);
    std::printf("  Post-Rollback Full CRC-32  : 0x%08X (Bus=0x%08X, M68k PC=0x%06X, Z80 PC=0x%04X)\n",
                final_b.checksum_crc32, final_b.bus.checksum_crc32, final_b.cpu.pc, final_b.audio.pc);
    const auto& qst = audio_a.dsp().stats();
    std::printf("  QSound Telemetry (0..%llu) : writes=%llu  high_addr=%llu  cross8000=%llu  cross0000=%llu  adpcm=%llu  peak_voices=%u  peak_amp=%d\n",
                static_cast<unsigned long long>(total_frames),
                static_cast<unsigned long long>(qst.register_writes),
                static_cast<unsigned long long>(qst.high_addr_writes),
                static_cast<unsigned long long>(qst.cross_8000_voices),
                static_cast<unsigned long long>(qst.cross_0000_voices),
                static_cast<unsigned long long>(qst.adpcm_writes),
                qst.active_voices_peak,
                static_cast<int>(qst.peak_abs_sample));

    if (rbs.rollbacks_triggered == 0 || final_a.checksum_crc32 != final_b.checksum_crc32) {
        std::cerr << "\n[FAIL] ROLLBACK DETERMINISM MISMATCH!\n";
        return 2;
    }

    std::cout << "\n[PASS] 100.00% BIT-EXACT MULTI-FRAME ROLLBACK DETERMINISM VERIFIED (M68k + HAL + EEPROM + Z80 + QSound)!\n";
    return 0;
}
