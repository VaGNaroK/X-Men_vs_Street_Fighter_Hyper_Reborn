#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_renderer.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/interpreter.hpp"

#include <algorithm>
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

constexpr u64 kCyclesPerFrame = 150000u;

struct ScriptEvent {
    u64 start_frame = 0;
    u64 end_frame = 0;
    std::string buttons; // '+' separated: coin,start,up,down,left,right,lp,mp,hp,lk,mk,hk
};

struct ShotEvent {
    u64 frame = 0;
    fs::path path;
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

bool parse_shot_event(const std::string& spec, ShotEvent& out) {
    const auto p1 = spec.find(':');
    if (p1 == std::string::npos) return false;
    try {
        out.frame = std::stoull(spec.substr(0, p1));
        out.path = spec.substr(p1 + 1);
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

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " --assets <extracted_dir> [options]\n\n"
        << "Phase 2/4 Boot & Combat Trace-Guided Seed Discovery for XMVSF\n\n"
        << "Options:\n"
        << "  --assets <dir>             Directory with rom_data.bin, rom_opcodes.bin, gfx_4bpp.bin\n"
        << "  --frames <N>               Number of CPS-2 frames (59.64 Hz) to execute (default: 300)\n"
        << "  --seeds-out <path>         Output file for discovered function & indirect jump seeds\n"
        << "  --coin-frame <N>           Shorthand: pulse P1 Coin at frames [N, N+6)\n"
        << "  --start-frame <N>          Shorthand: pulse P1 Start at frames [N, N+6)\n"
        << "  --input <f0:f1:btns>       Scripted input pulse (repeatable, e.g. 700:706:right+lp)\n"
        << "  --shot <frame:out.ppm>     Render & save PPU PPM screenshot at frame (repeatable)\n"
        << "  --widescreen               Render screenshots at 480x224 instead of 384x224\n"
        << "  --dump-vram <path>         Save final 192 KB VRAM snapshot\n"
        << "  --dump-obj <path>          Save final 8 KB active Object RAM snapshot\n"
        << "  -h, --help                 Show this help\n";
}

std::size_t count_nonzero(std::span<const u8> buf) noexcept {
    std::size_t n = 0;
    for (u8 b : buf) {
        if (b != 0) ++n;
    }
    return n;
}

} // namespace

int main(int argc, char** argv) {
    fs::path assets_dir = "extracted";
    fs::path seeds_out = "extracted/discovered_seeds.txt";
    fs::path vram_out;
    fs::path obj_out;
    u64 num_frames = 300;
    bool widescreen = false;
    std::vector<ScriptEvent> script;
    std::vector<ShotEvent> shots;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--assets" && i + 1 < argc) {
            assets_dir = argv[++i];
        } else if (arg == "--frames" && i + 1 < argc) {
            num_frames = std::stoull(argv[++i]);
        } else if (arg == "--seeds-out" && i + 1 < argc) {
            seeds_out = argv[++i];
        } else if (arg == "--coin-frame" && i + 1 < argc) {
            const u64 f = std::stoull(argv[++i]);
            script.push_back({f, f + 6u, "coin"});
        } else if (arg == "--start-frame" && i + 1 < argc) {
            const u64 f = std::stoull(argv[++i]);
            script.push_back({f, f + 6u, "start"});
        } else if (arg == "--input" && i + 1 < argc) {
            ScriptEvent ev{};
            if (!parse_input_event(argv[++i], ev)) {
                std::cerr << "Invalid --input format (expected f0:f1:btns)\n";
                return 1;
            }
            script.push_back(std::move(ev));
        } else if (arg == "--shot" && i + 1 < argc) {
            ShotEvent se{};
            if (!parse_shot_event(argv[++i], se)) {
                std::cerr << "Invalid --shot format (expected frame:path.ppm)\n";
                return 1;
            }
            shots.push_back(std::move(se));
        } else if (arg == "--widescreen") {
            widescreen = true;
        } else if (arg == "--dump-vram" && i + 1 < argc) {
            vram_out = argv[++i];
        } else if (arg == "--dump-obj" && i + 1 < argc) {
            obj_out = argv[++i];
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    std::vector<u8> rom_data, rom_opcodes, gfx_4bpp;
    std::string err;

    if (!core::read_binary_file(assets_dir / "rom_data.bin", rom_data, err) ||
        !core::read_binary_file(assets_dir / "rom_opcodes.bin", rom_opcodes, err)) {
        std::cerr << "Error loading extracted ROMs: " << err << "\n";
        return 2;
    }
    if (!shots.empty()) {
        (void)core::read_binary_file(assets_dir / "gfx_4bpp.bin", gfx_4bpp, err);
    }

    hal::MemoryBus bus;
    bus.load_program_rom(rom_data, rom_opcodes);

    m68k::M68kContext ctx;
    ctx.reset(bus);

    m68k::M68kInterpreter interp(ctx, rom_opcodes);
    m68k::TraceCollector trace;
    trace.discovered_functions.insert(ctx.pc);

    hal::PpuRenderer renderer;
    std::vector<u16> fb;
    std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
    const int shot_w = widescreen ? 480 : hal::kCps2NativeWidth;
    const int shot_h = hal::kCps2NativeHeight;

    std::cout << "=== XMVSF Boot & Combat Trace-Guided Discovery ===\n";
    std::printf("Reset SSP=0x%08X  PC=0x%06X  Frames=%llu (~%.2f s)  ScriptEvents=%zu\n",
                ctx.ssp, ctx.pc,
                static_cast<unsigned long long>(num_frames),
                static_cast<double>(num_frames) / hal::kCps2RefreshHz,
                script.size());

    for (u64 f = 0; f < num_frames; ++f) {
        apply_script_inputs(f, script, bus.input());

        interp.run_cycles(kCyclesPerFrame / 2u, &trace);
        if (bus.ppu().raster_irq_line1() != 0 && bus.ppu().raster_irq_line1() < 262u) {
            interp.assert_irq(4u);
        }
        interp.run_cycles(kCyclesPerFrame / 2u, &trace);

        interp.assert_irq(2u);
        (void)interp.service_pending_irq(&trace);

        for (const auto& se : shots) {
            if (se.frame == f + 1u && !gfx_4bpp.empty()) {
                const auto ps = renderer.render_frame(bus, gfx_4bpp, shot_w, shot_h, fb);
                bus.ppu().extract_live_palette(bus.vram(), live_pal);
                if (hal::PpuRenderer::write_frame_ppm(se.path, fb, shot_w, shot_h, live_pal, err)) {
                    std::printf("  [Shot f=%llu] %s (sc1=%u sc2=%u sc3=%u sprites=%u/%u px)\n",
                                static_cast<unsigned long long>(se.frame),
                                se.path.string().c_str(),
                                ps.scroll1_pixels, ps.scroll2_pixels, ps.scroll3_pixels,
                                ps.sprites_drawn, ps.sprite_pixels);
                }
            }
        }
    }

    std::printf("\nTrace Execution Telemetry (%llu frames):\n", static_cast<unsigned long long>(num_frames));
    std::printf("  Total instructions         : %llu (unknown: %llu)\n",
                static_cast<unsigned long long>(trace.total_insns),
                static_cast<unsigned long long>(trace.unknown_insns));
    std::printf("  Unique PCs executed        : %zu\n", trace.pc_hits.size());
    std::printf("  V-Blank IRQs taken (Lvl 2) : %llu\n", static_cast<unsigned long long>(trace.vblank_irqs));
    std::printf("  Raster IRQs taken  (Lvl 4) : %llu\n", static_cast<unsigned long long>(trace.raster_irqs));
    std::printf("  Discovered function seeds  : %zu\n", trace.discovered_functions.size());
    std::printf("  Dynamic indirect targets   : %zu (from %zu indirect sites)\n",
                trace.indirect_targets.size(), trace.indirect_edges.size());
    std::printf("  Final PC / SR / A7         : 0x%06X / 0x%04X / 0x%08X\n", ctx.pc, ctx.sr, ctx.a[7]);
    std::printf("  Non-zero RAM bytes         : WorkRAM=%zu/65536  VRAM=%zu/196608  ObjRAM(bank %u)=%zu/8192\n",
                count_nonzero(bus.work_ram()),
                count_nonzero(bus.vram()),
                bus.active_obj_bank_index(),
                count_nonzero(bus.active_obj_ram()));

    if (!seeds_out.empty()) {
        if (seeds_out.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(seeds_out.parent_path(), ec);
        }
        std::ofstream ofs(seeds_out);
        if (!ofs) {
            std::cerr << "Error writing seeds file: " << seeds_out.string() << "\n";
            return 3;
        }
        ofs << "# Dynamically discovered XMVSF M68k function & indirect-jump seeds\n";
        for (u32 addr : trace.discovered_functions) {
            if (addr >= 0x000080u && addr < rom_opcodes.size() && (addr & 1u) == 0u) {
                char line[16]{};
                std::snprintf(line, sizeof(line), "%06X\n", addr);
                ofs << line;
            }
        }
        std::cout << "Wrote " << trace.discovered_functions.size()
                  << " dynamic seeds to " << seeds_out.string() << "\n";
    }

    if (!vram_out.empty()) (void)core::write_binary_file(vram_out, bus.vram(), err);
    if (!obj_out.empty())  (void)core::write_binary_file(obj_out, bus.active_obj_ram(), err);
    return 0;
}
