#include "recomp_funcs.hpp"
#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_renderer.hpp"
#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/hybrid_runner.hpp"
#include "xmvsf/m68k/interpreter.hpp"

#include <array>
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

struct ScriptEvent {
    u64 start_frame = 0;
    u64 end_frame = 0;
    std::string buttons;
};

bool parse_input_event(const std::string& spec, ScriptEvent& out) {
    const auto p1 = spec.find(':');
    if (p1 == std::string::npos) return false;
    const auto p2 = spec.find(':', p1 + 1);
    if (p2 == std::string::npos) return false;
    try {
        out.start_frame = std::stoull(spec.substr(0, p1));
        out.end_frame = std::stoull(spec.substr(p1 + 1, p2 - p1 - 1));
        out.buttons = spec.substr(p2 + 1);
        return true;
    } catch (...) {
        return false;
    }
}

void apply_script_inputs(u64 frame, const std::vector<ScriptEvent>& events, hal::InputState& inp) {
    inp.p1 = hal::PlayerInput{};
    inp.p2 = hal::PlayerInput{};
    for (const auto& ev : events) {
        if (frame < ev.start_frame || frame >= ev.end_frame) continue;
        std::stringstream ss(ev.buttons);
        std::string tok;
        while (std::getline(ss, tok, '+')) {
            if (tok == "coin")       inp.p1.coin = true;
            else if (tok == "start") inp.p1.start = true;
            else if (tok == "up")    inp.p1.up = true;
            else if (tok == "down")  inp.p1.down = true;
            else if (tok == "left")  inp.p1.left = true;
            else if (tok == "right") inp.p1.right = true;
            else if (tok == "lp")    inp.p1.lp = true;
            else if (tok == "mp")    inp.p1.mp = true;
            else if (tok == "hp")    inp.p1.hp = true;
            else if (tok == "lk")    inp.p1.lk = true;
            else if (tok == "mk")    inp.p1.mk = true;
            else if (tok == "hk")    inp.p1.hk = true;
            else if (tok == "p2start") inp.p2.start = true;
            else if (tok == "p2lp")    inp.p2.lp = true;
        }
    }
}

bool compare_contexts(
    const char* test_name,
    const m68k::M68kContext& nat,
    const hal::MemoryBus& nat_bus,
    const m68k::M68kContext& ref,
    const hal::MemoryBus& ref_bus) {
    bool ok = true;
    for (std::size_t i = 0; i < 8; ++i) {
        if (nat.d[i] != ref.d[i]) {
            std::printf("  [DIFF %s] D%zu: native=0x%08X  interp=0x%08X\n", test_name, i, nat.d[i], ref.d[i]);
            ok = false;
        }
        if (nat.a[i] != ref.a[i]) {
            std::printf("  [DIFF %s] A%zu: native=0x%08X  interp=0x%08X\n", test_name, i, nat.a[i], ref.a[i]);
            ok = false;
        }
    }
    if (nat.sr != ref.sr) {
        std::printf("  [DIFF %s] SR: native=0x%04X  interp=0x%04X\n", test_name, nat.sr, ref.sr);
        ok = false;
    }
    if (nat.pc != ref.pc) {
        std::printf("  [DIFF %s] PC: native=0x%06X  interp=0x%06X\n", test_name, nat.pc, ref.pc);
        ok = false;
    }

    const auto s_nat = nat_bus.capture_state(0);
    const auto s_ref = ref_bus.capture_state(0);
    if (s_nat.checksum_crc32 != s_ref.checksum_crc32) {
        std::printf("  [DIFF %s] SaveState CRC32: native=0x%08X  interp=0x%08X\n",
                    test_name, s_nat.checksum_crc32, s_ref.checksum_crc32);
        ok = false;
    }

    if (ok) {
        std::printf("  [PASS] %-34s  CRC32=0x%08X  SR=0x%04X  A7=0x%08X\n",
                    test_name, s_nat.checksum_crc32, nat.sr, nat.a[7]);
    }
    return ok;
}

bool diff_subroutine(
    const char* name,
    u32 entry_addr,
    std::span<const u8> rom_data,
    std::span<const u8> rom_opcodes,
    const std::unordered_map<u32, m68k::RecompFn>& dispatch,
    std::function<void(m68k::M68kContext&, hal::MemoryBus&)> setup = {}) {
    // 1. Native C++20 Recompiled Execution
    hal::MemoryBus nat_bus;
    nat_bus.load_program_rom(rom_data, rom_opcodes);
    m68k::HybridRunner runner(nat_bus, rom_opcodes, dispatch);
    runner.ctx().a[5] = 0x00FF8000u; // XMVSF global Work RAM base pointer
    if (setup) setup(runner.ctx(), nat_bus);
    runner.call_subroutine(entry_addr);

    // 2. Reference M68k Interpreter Execution
    hal::MemoryBus ref_bus;
    ref_bus.load_program_rom(rom_data, rom_opcodes);
    m68k::M68kContext ref_ctx;
    ref_ctx.reset(ref_bus);
    ref_ctx.a[5] = 0x00FF8000u;
    if (setup) setup(ref_ctx, ref_bus);

    constexpr u32 kSentinelRet = 0x00000000u;
    ref_ctx.push32(kSentinelRet);
    ref_ctx.pc = entry_addr;
    m68k::M68kInterpreter interp(ref_ctx, rom_opcodes);
    for (u64 step = 0; step < 5000000u && ref_ctx.pc != kSentinelRet; ++step) {
        interp.step(nullptr);
    }

    return compare_contexts(name, runner.ctx(), nat_bus, ref_ctx, ref_bus);
}

} // namespace

int main(int argc, char** argv) {
    fs::path assets_dir = "extracted";
    u64 hybrid_frames = 900;
    fs::path native_shot = "extracted/frame_900_native.ppm";
    fs::path new_seeds_out = "extracted/hybrid_new_seeds.txt";
    bool dump_ppu = false;
    bool use_secret_roster = false;
    std::vector<ScriptEvent> script;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--assets" && i + 1 < argc) assets_dir = argv[++i];
        else if (arg == "--frames" && i + 1 < argc) hybrid_frames = std::stoull(argv[++i]);
        else if (arg == "--screenshot" && i + 1 < argc) native_shot = argv[++i];
        else if (arg == "--new-seeds-out" && i + 1 < argc) new_seeds_out = argv[++i];
        else if (arg == "--dump-ppu") dump_ppu = true;
        else if (arg == "--secret-roster") use_secret_roster = true;
        else if (arg == "--input" && i + 1 < argc) {
            ScriptEvent ev{};
            if (parse_input_event(argv[++i], ev)) script.push_back(std::move(ev));
        }
    }
    if (script.empty()) {
        script.push_back({500, 506, "coin"});
        script.push_back({540, 546, "start"});
    }

    std::vector<u8> rom_data, rom_opcodes, gfx_4bpp;
    std::string err;
    if (!core::read_binary_file(assets_dir / "rom_data.bin", rom_data, err) ||
        !core::read_binary_file(assets_dir / "rom_opcodes.bin", rom_opcodes, err)) {
        std::cerr << "Error loading ROMs: " << err << "\n";
        return 1;
    }
    (void)core::read_binary_file(assets_dir / "gfx_4bpp.bin", gfx_4bpp, err);

    const auto dispatch = xmvsf::recomp::build_dispatch_table();
    std::cout << "=== XMVSF Phase 4 Differential Verifier & Hybrid Native C++20 Runner ===\n";
    std::printf("Linked statically recompiled functions: %zu\n\n", dispatch.size());

    // Part 1: Bit-exact differential verification on real XMVSF subroutines!
    std::cout << "1. Bit-Exact Differential Verification (Native C++20 vs M68k Interpreter):\n";
    bool all_ok = true;

    // Test A: Full CPS-2 Power-On RAM/VRAM/ObjRAM/QSound Self-Test (sub_085956)!
    all_ok &= diff_subroutine("sub_085956 (Power-On Self-Test)", 0x085956u, rom_data, rom_opcodes, dispatch);

    // Test B: 6-Button Input Poller (sub_000BA2) with active P1/P2 buttons!
    all_ok &= diff_subroutine("sub_000BA2 (2P6B Input Poller)", 0x000BA2u, rom_data, rom_opcodes, dispatch,
        [](m68k::M68kContext&, hal::MemoryBus& bus) {
            bus.input().p1.right = true;
            bus.input().p1.lp = true;
            bus.input().p1.hk = true;
            bus.input().p2.start = true;
            bus.input().p2.hk = true;
        });

    // Test C: V-Blank Hardware Update Routine (sub_00057E)!
    all_ok &= diff_subroutine("sub_00057E (V-Blank PPU Update)", 0x00057Eu, rom_data, rom_opcodes, dispatch,
        [](m68k::M68kContext& ctx, hal::MemoryBus& bus) {
            bus.write16(0x00FF5440u, 0x9080u);
            bus.write16(0x00FF5442u, 0x90C0u);
            ctx.d[0] = 0x12345678u;
        });

    if (!all_ok) {
        std::cerr << "\nDIFFERENTIAL VERIFICATION FAILED!\n";
        return 2;
    }

    // Part 2: Full Hybrid Native C++20 Boot (900 frames + Coin + Start -> Character Select!)
    std::cout << "\n2. Full Hybrid Native C++20 Boot (" << hybrid_frames << " frames -> Character Select):\n";
    hal::MemoryBus bus;
    bus.load_program_rom(rom_data, rom_opcodes);
    m68k::HybridRunner runner(bus, rom_opcodes, dispatch);
    hal::SecretRoster secret_roster;
    secret_roster.set_enabled(use_secret_roster);
    secret_roster.set_boost_enabled(use_secret_roster);

    if (use_secret_roster) {
        for (u64 f = 0; f < hybrid_frames; ++f) {
            apply_script_inputs(f, script, bus.input());
            secret_roster.pre_frame(bus);
            runner.step_frame();
            secret_roster.post_frame(bus);
        }
    } else {
        runner.run_frames(hybrid_frames, [&](u64 f, m68k::M68kContext&, hal::MemoryBus& b) {
            apply_script_inputs(f, script, b.input());
        });
    }

    const auto& st = runner.stats();
    const u64 total_dispatches = st.native_calls + st.fallback_entries;
    const double native_pct = (total_dispatches > 0)
        ? (100.0 * static_cast<double>(st.native_calls) / static_cast<double>(total_dispatches))
        : 0.0;

    std::printf("  Frames executed            : %llu\n", static_cast<unsigned long long>(st.frames_executed));
    std::printf("  Native C++20 calls         : %llu (%.2f%% of dispatches)\n",
                static_cast<unsigned long long>(st.native_calls), native_pct);
    std::printf("  Interpreter fallbacks      : %llu entries (%llu insns)\n",
                static_cast<unsigned long long>(st.fallback_entries),
                static_cast<unsigned long long>(st.fallback_insns));
    std::printf("  Newly discovered seeds     : %zu\n", st.new_seeds.size());
    std::printf("  Final A7 / SR              : 0x%08X / 0x%04X\n", runner.ctx().a[7], runner.ctx().sr);

    // Optional PPU register & OBJ/Scroll diagnostic dump
    if (dump_ppu) {
        const auto& ppu = bus.ppu();
        std::printf("\n=== PPU DIAGNOSTIC DUMP (frame %llu) ===\n", static_cast<unsigned long long>(hybrid_frames));
        std::printf("  CPS-A: sc1=(%u,%u) base=0x%05X  sc2=(%u,%u) base=0x%05X  sc3=(%u,%u) base=0x%05X  rs_base=0x%05X rs_start=%u vid=0x%04X\n",
                    ppu.scroll1_x(), ppu.scroll1_y(), ppu.scroll1_vram_offset(),
                    ppu.scroll2_x(), ppu.scroll2_y(), ppu.scroll2_vram_offset(),
                    ppu.scroll3_x(), ppu.scroll3_y(), ppu.scroll3_vram_offset(),
                    ppu.rowscroll_vram_offset(), ppu.rowscroll_start(), ppu.video_control());
        std::printf("  CPS-B: layer_ctrl=0x%04X  pal_ctrl=0x%04X  hi_masks=[%04X %04X %04X %04X]\n",
                    ppu.layer_control(), ppu.palette_control(),
                    ppu.priority_mask(0), ppu.priority_mask(1), ppu.priority_mask(2), ppu.priority_mask(3));
        std::printf("  OBJ  : bank=%u  out=[%04X %04X %04X %04X %04X %04X]  xoffs=%u yoffs=%u\n",
                    bus.active_obj_bank_index(),
                    ppu.obj_out_raw()[0], ppu.obj_out_raw()[1], ppu.obj_out_raw()[2],
                    ppu.obj_out_raw()[3], ppu.obj_out_raw()[4], ppu.obj_out_raw()[5],
                    ppu.obj_x_offset(), ppu.obj_y_offset());

        // Inspect both OBJ RAM banks!
        for (u8 b = 0; b < 2; ++b) {
            const auto ob = bus.obj_ram_bank(b);
            std::size_t count = 0;
            u16 stop_yw = 0, stop_aw = 0;
            std::size_t after_stop_nonzero = 0;
            bool stopped = false;
            for (std::size_t i = 0; i < ob.size() / 8u; ++i) {
                const u16 xw = read_be16(ob.data() + i * 8u + 0u);
                const u16 yw = read_be16(ob.data() + i * 8u + 2u);
                const u16 cw = read_be16(ob.data() + i * 8u + 4u);
                const u16 aw = read_be16(ob.data() + i * 8u + 6u);
                if (!stopped && (yw >= 0x8000u || aw >= 0xFF00u)) {
                    stopped = true;
                    stop_yw = yw;
                    stop_aw = aw;
                    continue;
                }
                if (!stopped) ++count;
                else if (xw || yw || cw || aw) ++after_stop_nonzero;
            }
            std::printf("  OBJ bank %u: entries_before_stop=%zu (stop yw=0x%04X aw=0x%04X), nonzero_after_stop=%zu\n",
                        b, count, stop_yw, stop_aw, after_stop_nonzero);
        }

        // Print active OBJ bank entries with yw/aw details, highlighting large or unusual ones
        const auto obj = bus.active_obj_ram();
        const int xoffs_r = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
        const int yoffs_r = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
        std::size_t total_nonzero = 0;
        for (std::size_t i = 0; i < obj.size() / 8u; ++i) {
            const u16 xw = read_be16(obj.data() + i * 8u + 0u);
            const u16 yw = read_be16(obj.data() + i * 8u + 2u);
            const u16 cw = read_be16(obj.data() + i * 8u + 4u);
            const u16 aw = read_be16(obj.data() + i * 8u + 6u);
            if (xw == 0 && yw == 0 && cw == 0 && aw == 0) continue;
            ++total_nonzero;
            if (yw >= 0x8000u || aw >= 0xFF00u || i < 40 || (i > 180 && i < 230)) {
                int bx = static_cast<int>(xw & 0x3FFu);
                int by = static_cast<int>(yw & 0x3FFu);
                if (aw & 0x80u) { bx += xoffs_r; by += yoffs_r; }
                bx = (bx + 64 - xoffs_r) & 0x3FF; if (bx >= 0x300) bx -= 0x400;
                by = (by + 16 - yoffs_r) & 0x3FF; if (by >= 0x300) by -= 0x400;
                const u32 code = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3);
                std::printf("    obj[%3zu]: xw=%04X yw=%04X cw=%04X aw=%04X | sx=%4d sy=%4d %dx%d prio=%u code=0x%05X pal=%u%s\n",
                            i, xw, yw, cw, aw, bx - 64, by - 16,
                            ((aw >> 8) & 15) + 1, ((aw >> 12) & 15) + 1,
                            (xw >> 13) & 7, code, aw & 31,
                            (yw >= 0x8000u || aw >= 0xFF00u) ? " <-- SENTINEL" : "");
            }
        }
        std::printf("  Active OBJ total nonzero entries: %zu\n", total_nonzero);

        // Inspect CPS-A raw regs and CPS-B raw regs (for any bank/starfield regs!)
        std::printf("  CPS-A raw:");
        for (std::size_t i = 0; i < 32; ++i) {
            if (ppu.cps_a_raw()[i] != 0) std::printf(" [%02zX]=%04X", i * 2, ppu.cps_a_raw()[i]);
        }
        std::printf("\n  CPS-B raw:");
        for (std::size_t i = 0; i < 32; ++i) {
            if (ppu.cps_b_raw()[i] != 0) std::printf(" [%02zX]=%04X", i * 2, ppu.cps_b_raw()[i]);
        }
        std::printf("\n");

        // Render each scroll layer individually to /tmp/layer_sc1..3.ppm
        if (!gfx_4bpp.empty()) {
            std::array<hal::Rgba8, hal::kCps2PaletteColors> pal{};
            bus.ppu().extract_live_palette(bus.vram(), pal);
            const u16 saved_lc = bus.ppu().layer_control();
            for (int lid = 1; lid <= 3; ++lid) {
                hal::MemoryBus tmp = bus;
                // Enable ONLY layer `lid`
                const u16 mask = static_cast<u16>((1u << lid) | (static_cast<u16>(lid) << 6));
                tmp.ppu().cps_b_mut()[0x26 / 2] = mask;
                // Blank OBJ RAM so we see pure scroll layer
                tmp.write16(0x708002u, 0x8000u);
                hal::PpuRenderer rr;
                std::vector<u16> lfb;
                const auto ls = rr.render_frame(tmp, gfx_4bpp, hal::kCps2NativeWidth, hal::kCps2NativeHeight, lfb);
                const fs::path p = "/tmp/layer_sc" + std::to_string(lid) + ".ppm";
                (void)hal::PpuRenderer::write_frame_ppm(p, lfb, hal::kCps2NativeWidth, hal::kCps2NativeHeight, pal, err);
                std::printf("  Isolated Scroll %d -> %s (sc1=%u sc2=%u sc3=%u)\n",
                            lid, p.string().c_str(), ls.scroll1_pixels, ls.scroll2_pixels, ls.scroll3_pixels);
            }
            (void)saved_lc;
        }
    }

    // Render live PPU screenshot from Hybrid Native C++20 state!
    if (!gfx_4bpp.empty() && !native_shot.empty()) {
        hal::PpuRenderer renderer;
        std::vector<u16> fb;
        std::array<hal::ObjSuppressRegion, 2> supp{};
        const std::size_t nsupp = use_secret_roster
            ? secret_roster.get_suppress_regions(hal::kCps2NativeWidth, supp)
            : 0u;
        const auto pstats = renderer.render_frame(
            bus, gfx_4bpp, hal::kCps2NativeWidth, hal::kCps2NativeHeight, fb,
            std::span<const hal::ObjSuppressRegion>(supp.data(), nsupp));
        std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
        bus.ppu().extract_live_palette(bus.vram(), live_pal);
        if (use_secret_roster) {
            secret_roster.apply_palette_overrides(bus, live_pal);
            secret_roster.render_native_select_slots(
                bus, gfx_4bpp, hal::kCps2NativeWidth, hal::kCps2NativeHeight, fb, live_pal);
            if (secret_roster.needs_overlay()) {
                std::vector<u8> ov;
                secret_roster.render_overlay_rgba(bus, hal::kCps2NativeWidth, hal::kCps2NativeHeight, ov, true);
                // Write alpha-composited RGB PPM directly so we verify exact on-screen overlay visuals!
                std::ofstream ofs(native_shot, std::ios::binary | std::ios::trunc);
                ofs << "P6\n" << hal::kCps2NativeWidth << " " << hal::kCps2NativeHeight << "\n255\n";
                for (std::size_t idx = 0; idx < fb.size(); ++idx) {
                    const u16 px = fb[idx];
                    const u8 cidx = static_cast<u8>(px & 0x0Fu);
                    const u8 pidx = static_cast<u8>((px >> 8) & 0xFFu);
                    const hal::Rgba8 bg = (cidx == 15u) ? hal::Rgba8{0, 0, 0, 255}
                                                        : live_pal[static_cast<std::size_t>(pidx) * 16u + cidx];
                    const u32 a = ov[idx * 4u + 3u];
                    const u32 inv = 255u - a;
                    const u8 r = static_cast<u8>((ov[idx * 4u + 0u] * a + bg.r * inv) / 255u);
                    const u8 g = static_cast<u8>((ov[idx * 4u + 1u] * a + bg.g * inv) / 255u);
                    const u8 b = static_cast<u8>((ov[idx * 4u + 2u] * a + bg.b * inv) / 255u);
                    const char rgb[3] = {static_cast<char>(r), static_cast<char>(g), static_cast<char>(b)};
                    ofs.write(rgb, 3);
                }
                std::printf("  Native C++20 PPU + Secret  : %s (P1_char=0x%02X, shadow=%d, hover=%d)\n",
                            native_shot.string().c_str(),
                            bus.read16(0xFF4052u),
                            secret_roster.team_has_shadow(0) ? 1 : 0,
                            static_cast<int>(secret_roster.hover_slot(0)));
            } else if (hal::PpuRenderer::write_frame_ppm(native_shot, fb, hal::kCps2NativeWidth, hal::kCps2NativeHeight, live_pal, err)) {
                std::printf("  Native C++20 PPU + Secret  : %s (P1_char=0x%02X, P1_partner=0x%02X, shadow=%d)\n",
                            native_shot.string().c_str(),
                            bus.read16(0xFF4052u),
                            bus.read16(0xFF4852u),
                            secret_roster.team_has_shadow(0) ? 1 : 0);
            }
        } else if (hal::PpuRenderer::write_frame_ppm(native_shot, fb, hal::kCps2NativeWidth, hal::kCps2NativeHeight, live_pal, err)) {
            std::printf("  Native C++20 PPU Frame     : %s (sc1=%u px, sc2=%u px, sc3=%u px, sprites=%u / %u px)\n",
                        native_shot.string().c_str(),
                        pstats.scroll1_pixels, pstats.scroll2_pixels, pstats.scroll3_pixels,
                        pstats.sprites_drawn, pstats.sprite_pixels);
        }
    }

    if (!st.new_seeds.empty() && !new_seeds_out.empty()) {
        std::ofstream ofs(new_seeds_out);
        for (u32 addr : st.new_seeds) {
            char line[16]{};
            std::snprintf(line, sizeof(line), "%06X\n", addr);
            ofs << line;
        }
        std::printf("  Exported new seeds         : %s\n", new_seeds_out.string().c_str());
    }

    std::cout << "\nALL DIFFERENTIAL & HYBRID NATIVE C++20 CHECKS PASSED!\n";
    return 0;
}
