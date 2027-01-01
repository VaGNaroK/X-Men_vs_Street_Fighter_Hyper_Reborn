#include "xmvsf/audio/audio_system.hpp"
#include "xmvsf/core/cps2_gfx.hpp"
#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/hal/input_manager.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/debug/flight_recorder.hpp"
#include "xmvsf/debug/machine_trace.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/hal/overlay_menu.hpp"
#include "xmvsf/hal/air_dash.hpp"
#include "xmvsf/hal/combo_breaker.hpp"
#include "xmvsf/hal/custom_palette.hpp"
#include "xmvsf/hal/roll_system.hpp"
#include "xmvsf/hal/parry_system.hpp"
#include "xmvsf/hal/patch_system.hpp"
#include "xmvsf/hal/ppu_renderer.hpp"
#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/hal/training_mode.hpp"
#include "xmvsf/hal/video_gl.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/hybrid_runner.hpp"
#include "xmvsf/m68k/interpreter.hpp"
#include "xmvsf/net/lobby_client.hpp"
#include "xmvsf/net/netplay_session.hpp"
#include "xmvsf/net/online_overlay.hpp"
#include "xmvsf/net/player_identity.hpp"
#include "xmvsf/net/replay.hpp"
#include "xmvsf/net/replay_player.hpp"
#include "xmvsf/net/rollback.hpp"
#include "xmvsf/net/spectator.hpp"

#ifdef XMVSF_HAS_RECOMP
#include "recomp_funcs.hpp"
#endif

#include <SDL2/SDL.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace xmvsf;

namespace {

constexpr u64 kCyclesPerFrame = 150000u;

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " --assets <extracted_dir> [options]\n\n"
        << "Options:\n"
        << "  --assets <dir>                    Directory produced by xmvsf_extract\n"
        << "  --free-play                       Enable the CPS-2 board Free Play flag (0xFF5460)\n"
        << "  --widescreen                      Expand logical viewport from 384x224 to 416x224 (16:9)\n"
        << "  --ws-width <416|480|512>          Widescreen logical width (implies --widescreen)\n"
        << "  --fullscreen                      Start in borderless desktop fullscreen (toggle: F11 / Alt+Enter)\n"
        << "  --crt [scanlines|cabinet|off]     Select CRT/Scanlines shader mode (toggle: F3)\n"
        << "  --filter <nearest|bilinear|sharp> Select pixel smoothing filter (toggle: F8)\n"
        << "  --aspect <native|4:3|stretch>     Select display aspect mode (toggle: F4)\n"
        << "  --native                          Run statically recompiled C++20 game code (default when built)\n"
        << "  --interpreter                     Force legacy M68k interpreter mode instead of Native C++20\n"
        << "  --training [p2|full|off]          Enable Training Mode (infinite timer + P2 infinite HP)\n"
        << "  --3v3                             Start in 3v3 MvC2 Team Mode (3 picks, 3 KOs, Assists)\n"
        << "  --2v2                             Start in classic 2v2 Arcade Team Mode (overrides saved INI)\n"
        << "  --no-audio                        Disable Z80 + QSound audio subsystem\n"
        << "  --eeprom <file>                   Path to 128-byte 93C46 EEPROM NVRAM (default: <assets>/xmvsf_eeprom.bin)\n"
        << "  --no-eeprom-save                  Do not persist EEPROM NVRAM changes to disk\n"
        << "  --swap-pads                       Assign USB Gamepad 0 to P2 and Gamepad 1 to P1\n"
        << "  --debug-hotkeys                   Enable Shift+1..7/0 PPU layer, OBJ, tile & palette debug hotkeys\n"
        << "  --list-gamepads                   List detected USB gamepads/joysticks and exit\n"
        << "  --tile-preview                    Show raw decoded 16x16 tile atlas instead of live boot\n"
        << "  --headless-check                  Verify HAL asset loading & SaveState and exit\n"
        << "  --screenshot-frame <N> <out.ppm>  Run N frames headless and export live PPU PPM frame\n"
        << "  --dump-audio-wav <out.wav>        Record stereo 48 kHz QSound WAV during headless run\n"
        << "  --coin-frame <N>                  Pulse P1 Coin on frame N (for headless screenshot)\n"
        << "  --start-frame <N>                 Pulse P1 Start on frame N (for headless screenshot)\n"
        << "  --trace <file>                    Deterministic binary machine trace (read-only, ring buffer)\n"
        << "  --trace-level 0..3                Trace verbosity (0=off, 1=frames, 2=dispatch/slots, 3=full CRC)\n"
        << "  --trace-filter <hex mask>         Categories bitmask (default all)\n"
        << "  --trace-frames A:B                Only trace frames in [A,B]\n"
        << "  --trace-flush-every N             Flush the ring every N frames (default 60)\n"
        << "  --trace-watchdog-cycles N         Stall threshold for a single M68k dispatch (default 500000)\n"
        << "  --trace-text                      Text instead of binary records\n"
        << "  --host <port>                     Host GGPO UDP Rollback match on <port>\n"
        << "  --connect <ip:port>               Connect to GGPO UDP Rollback host at <ip:port>\n"
        << "  --delay <auto|0..6>               Netplay input delay in frames (default auto by ping)\n"
        << "  --lobby <ip:port>                 Connect to Online Lobby Server (F1=Challengers)\n"
        << "  --nick <name>                     Set & persist Online Nickname (3..14 chars)\n"
        << "  --country <CC>                    Set & persist 2-letter Country Flag (e.g. BR, JP, US)\n"
        << "  --accept-challenges <on|off>      Accept Arcade 'New Challenger!' requests (default on)\n"
        << "  --net-sim-rtt <ms>                Artificial RTT ms for local netplay stress testing\n"
        << "  --net-sim-loss <pct>              Artificial packet loss % for local netplay stress testing\n"
        << "  --replay <file.xvsrep>            Play a deterministic replay (supports Takeover & TAS Mode)\n"
        << "  -h, --help                        Show this help\n";
}

void build_tile_preview_frame(
    std::span<const u8> gfx_4bpp,
    u32 tile_offset,
    int width,
    int height,
    std::vector<u16>& out_indexed) {
    out_indexed.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0x000Fu);
    if (gfx_4bpp.empty()) return;

    const int cols = width / 16;
    const int rows = height / 16;
    std::array<u8, 256> tile_px{};

    for (int ty = 0; ty < rows; ++ty) {
        for (int tx = 0; tx < cols; ++tx) {
            const u32 tile_id = tile_offset + static_cast<u32>(ty * cols + tx);
            core::unpack_tile_16x16(gfx_4bpp, tile_id, tile_px);
            for (int y = 0; y < 16; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const u8 color_idx = tile_px[static_cast<std::size_t>(y * 16 + x)];
                    out_indexed[static_cast<std::size_t>((ty * 16 + y) * width + (tx * 16 + x))] =
                        static_cast<u16>(color_idx);
                }
            }
        }
    }
}

void seed_preview_palette_in_vram(hal::MemoryBus& bus) {
    bus.write16(0x80410Au, 0x0000u);
    static constexpr std::array<u16, 16> kCps2Pal = {
        0xF112u, 0xF346u, 0xF569u, 0xF89Cu,
        0xFBCFu, 0xFFFFu, 0xFE95u, 0xFC73u,
        0xFD33u, 0xF923u, 0xF48Eu, 0xF25Au,
        0xF4B6u, 0xFEC3u, 0xFB5Du, 0x0000u
    };
    for (u32 i = 0; i < 16u; ++i) {
        bus.write16(0x900000u + i * 2u, kCps2Pal[i]);
    }
}

void step_one_cps2_frame(hal::MemoryBus& bus, m68k::M68kInterpreter& interp) {
    constexpr u64 kTotalScanlines = 262u;
    const u64 active_start = (kCyclesPerFrame * 16u) / kTotalScanlines;
    interp.run_cycles(active_start);
    u64 spent = active_start;

    bus.ppu().begin_raster_frame();
    const u16 line1 = bus.ppu().raster_irq_line1();
    const u16 line2 = bus.ppu().raster_irq_line2();

    if (line1 > 0u && line1 < 240u) {
        const u64 t1 = (kCyclesPerFrame * line1) / kTotalScanlines;
        if (t1 > spent) {
            interp.run_cycles(t1 - spent);
            spent = t1;
        }
        interp.assert_irq(4u);
        (void)interp.service_pending_irq();
        interp.run_cycles(2000u);
        spent += 2000u;
        bus.ppu().record_raster_split(line1);
    }
    if (line2 > line1 && line2 < 240u) {
        const u64 t2 = (kCyclesPerFrame * line2) / kTotalScanlines;
        if (t2 > spent) {
            interp.run_cycles(t2 - spent);
            spent = t2;
        }
        interp.assert_irq(4u);
        (void)interp.service_pending_irq();
        interp.run_cycles(2000u);
        spent += 2000u;
        bus.ppu().record_raster_split(line2);
    }
    if (kCyclesPerFrame > spent) {
        interp.run_cycles(kCyclesPerFrame - spent);
    }
    interp.assert_irq(2u);
    (void)interp.service_pending_irq();
}

void print_controls_help(const hal::InputManager& input_mgr) {
    std::cout
        << "  P1 Keys : WASD=Move, J/K/L=LP/MP/HP, U/I/O=LK/MK/HK, 5=Coin, 1=Start\n"
        << "  P2 Keys : Arrows=Move, Num4/5/6=LP/MP/HP, Num1/2/3=LK/MK/HK, 6=Coin, 2=Start\n"
        << "  USB Pad : DPad/LStick=Move, X/Y/RB=Punches, A/B/RT=Kicks, LB=3P, LT=3K, Back=Coin, Start=Start\n"
        << "  Display : F3=CRT/Scanlines, F4=Aspect (Native/4:3/Stretch), F8=Filter (Nearest/Bilinear/Sharp), F11/Alt+Enter=Fullscreen\n"
        << "  Menu    : Hold START 2s (Gamepad/Keys) or press TAB -> Pause & Quick Settings Menu (auto-saved!)\n"
        << "  Secrets : On AKUMA press LEFT=Zero Chun-Li, RIGHT=Shadow (toggle Secret Roster/Boost in Pause Menu)\n"
        << "  Parry   : SF3 3rd Strike Parry (tap Forward=High/Mid/Air, Down=Low; toggle Classic/Easy/Off in Menu)\n"
        << "  Training: Infinite Timer & P2 Infinite HP (F9=Rec P2 Dummy, F10=Loop Dummy; Hitboxes/Inputs/FrameData in Menu)\n"
        << "  TeamMode: 2v2 Arcade / 3v3 MvC2 (LK+MK=Assist1, MK+HK=Assist2, LB/LT: Tap=3P Dash/3K SuperJump, Hold=Tag A1/A2)\n"
        << "  TeamHyper: LB+LT with 2+ Super Stocks -> 2/3-member MvC2 Team Hyper Combo (3 stocks = all 3 fighters!)\n"
        << "             HP+HK stays native Tag-In swap; keyboard P1=Q+E / P2=Num0+Num.\n"
        << "  Debug   : F5=Full SaveState, F6=Swap P1/P2 Pads, F7=Rollback Restore, F12=Shot, F2=Test, ESC=Quit\n";
    const auto pads = input_mgr.connected_summary();
    if (pads.empty()) {
        std::cout << "  USB Pads: None detected at startup (hot-plug supported anytime!)\n";
    } else {
        for (const auto& s : pads) {
            std::cout << "  USB Pad : " << s << "\n";
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    fs::path assets_dir = "extracted";
    hal::RuntimeConfig rt_cfg{};
    bool cli_widescreen = false, cli_fullscreen = false, cli_crt = false, cli_filter = false, cli_aspect = false, cli_swap = false, cli_training = false, cli_3v3 = false, cli_air_dash = false, cli_roll = false, cli_combo_breaker = false, cli_free_play = false;
    bool widescreen = false;
    int ws_width = 416; // widescreen logical width: 416 (CPS2Turbo 16:9 default), 480, or 512 (full raster)
    bool free_play = false;
    bool fullscreen = false;
    hal::AirDashMode air_dash_mode = hal::AirDashMode::Off;
    hal::RollMode roll_mode = hal::RollMode::KofGuard;
    hal::ComboBreakerMode combo_breaker_mode = hal::ComboBreakerMode::On;
    hal::CrtMode crt_mode = hal::CrtMode::Off;
    hal::FilterMode filter_mode = hal::FilterMode::Nearest;
    hal::AspectMode aspect_mode = hal::AspectMode::Native;
    hal::TrainingMode training_mode = hal::TrainingMode::Off;
    hal::TeamMode team_mode = hal::TeamMode::Arcade2v2;
#ifdef XMVSF_HAS_RECOMP
    bool native_mode = true;
#else
    [[maybe_unused]] bool native_mode = false;
#endif
    bool no_audio = false;
    bool no_eeprom_save = false;
    fs::path eeprom_path;
    bool swap_pads = false;
    bool list_gamepads = false;
    bool tile_preview = false;
    bool headless_check = false;
    i64 screenshot_frame = -1;
    fs::path screenshot_path;
    fs::path wav_path;
    i64 coin_frame = -1;
    i64 start_frame = -1;
    std::string trace_path;
    u8 trace_level = 1u;
    u32 trace_filter = debug::kFilterAll;
    u64 trace_flush_every = 60u;
    u64 trace_frame_lo = 0u;
    u64 trace_frame_hi = ~0ull;
    u64 trace_watchdog_cycles = 500000u;
    bool trace_text = false;
    bool debug_hotkeys = false;
    u16 net_host_port = 0u;
    std::string net_connect_str;
    u8 net_delay = 2u;
    bool net_delay_auto = true;
    std::string net_lobby_str;
    std::string net_nick_cli;
    std::string net_country_cli;
    bool net_accept_challenges = true;
    bool cli_accept_challenges = false;
    u32 net_sim_rtt_ms = 0u;
    u32 net_sim_loss_pct = 0u;
    fs::path replay_cli_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--assets" && i + 1 < argc) {
            assets_dir = argv[++i];
        } else if (arg == "--free-play") {
            free_play = true;
            cli_free_play = true;
        } else if (arg == "--debug-hotkeys") {
            debug_hotkeys = true;
        } else if (arg == "--widescreen") {
            widescreen = true;
            cli_widescreen = true;
        } else if (arg == "--ws-width" && i + 1 < argc) {
            const int v = std::stoi(argv[++i]);
            if (v != 416 && v != 480 && v != 512) {
                std::cerr << "--ws-width must be 416, 480, or 512\n";
                return 1;
            }
            ws_width = v;
            widescreen = true;
            cli_widescreen = true;
        } else if (arg == "--fullscreen") {
            fullscreen = true;
            cli_fullscreen = true;
        } else if (arg == "--crt") {
            cli_crt = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const std::string m = argv[++i];
                if (m == "off") crt_mode = hal::CrtMode::Off;
                else if (m == "cabinet" || m == "crt") crt_mode = hal::CrtMode::CrtCabinet;
                else crt_mode = hal::CrtMode::Scanlines;
            } else {
                crt_mode = hal::CrtMode::Scanlines;
            }
        } else if (arg == "--filter" && i + 1 < argc) {
            cli_filter = true;
            const std::string fl = argv[++i];
            if (fl == "bilinear" || fl == "soft" || fl == "linear") filter_mode = hal::FilterMode::Bilinear;
            else if (fl == "sharp" || fl == "sharp-bilinear") filter_mode = hal::FilterMode::SharpBilinear;
            else filter_mode = hal::FilterMode::Nearest;
        } else if (arg == "--aspect" && i + 1 < argc) {
            cli_aspect = true;
            const std::string a = argv[++i];
            if (a == "4:3" || a == "arcade") aspect_mode = hal::AspectMode::Arcade4x3;
            else if (a == "stretch" || a == "fill") aspect_mode = hal::AspectMode::Stretch;
            else aspect_mode = hal::AspectMode::Native;
        } else if (arg == "--native") {
            native_mode = true;
        } else if (arg == "--interpreter") {
            native_mode = false;
        } else if (arg == "--training") {
            cli_training = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const std::string tm = argv[++i];
                if (tm == "full" || tm == "2") training_mode = hal::TrainingMode::Full;
                else if (tm == "off" || tm == "0") training_mode = hal::TrainingMode::Off;
                else training_mode = hal::TrainingMode::P2Infinite;
            } else {
                training_mode = hal::TrainingMode::P2Infinite;
            }
        } else if (arg == "--3v3") {
            cli_3v3 = true;
            team_mode = hal::TeamMode::Mvc2_3v3;
        } else if (arg == "--2v2") {
            cli_3v3 = true;
            team_mode = hal::TeamMode::Arcade2v2;
        } else if (arg == "--air-dash" && i + 1 < argc) {
            cli_air_dash = true;
            const std::string ad = argv[++i];
            if (ad == "2way" || ad == "2") air_dash_mode = hal::AirDashMode::TwoWay;
            else if (ad == "8way" || ad == "8") air_dash_mode = hal::AirDashMode::EightWay;
            else air_dash_mode = hal::AirDashMode::Off;
        } else if (arg == "--roll" && i + 1 < argc) {
            cli_roll = true;
            const std::string rl = argv[++i];
            if (rl == "off" || rl == "0") roll_mode = hal::RollMode::Off;
            else if (rl == "classic" || rl == "1") roll_mode = hal::RollMode::Classic;
            else roll_mode = hal::RollMode::KofGuard;
        } else if (arg == "--combo-breaker" && i + 1 < argc) {
            cli_combo_breaker = true;
            const std::string cb = argv[++i];
            combo_breaker_mode = (cb == "off" || cb == "0")
                ? hal::ComboBreakerMode::Off : hal::ComboBreakerMode::On;
        } else if (arg == "--no-audio") {
            no_audio = true;
        } else if (arg == "--eeprom" && i + 1 < argc) {
            eeprom_path = argv[++i];
        } else if (arg == "--no-eeprom-save") {
            no_eeprom_save = true;
        } else if (arg == "--swap-pads") {
            swap_pads = true;
            cli_swap = true;
        } else if (arg == "--list-gamepads") {
            list_gamepads = true;
        } else if (arg == "--tile-preview") {
            tile_preview = true;
        } else if (arg == "--headless-check") {
            headless_check = true;
        } else if (arg == "--screenshot-frame" && i + 2 < argc) {
            screenshot_frame = std::stoll(argv[++i]);
            screenshot_path = argv[++i];
        } else if (arg == "--dump-audio-wav" && i + 1 < argc) {
            wav_path = argv[++i];
        } else if (arg == "--coin-frame" && i + 1 < argc) {
            coin_frame = std::stoll(argv[++i]);
        } else if (arg == "--start-frame" && i + 1 < argc) {
            start_frame = std::stoll(argv[++i]);
        } else if (arg == "--trace" && i + 1 < argc) {
            trace_path = argv[++i];
        } else if (arg == "--trace-level" && i + 1 < argc) {
            trace_level = static_cast<u8>(std::stoul(argv[++i]));
        } else if (arg == "--trace-filter" && i + 1 < argc) {
            trace_filter = static_cast<u32>(std::stoul(argv[++i], nullptr, 0));
        } else if (arg == "--trace-frames" && i + 1 < argc) {
            const std::string win = argv[++i];
            const auto colon = win.find(':');
            if (colon != std::string::npos) {
                trace_frame_lo = static_cast<u64>(std::stoull(win.substr(0, colon)));
                trace_frame_hi = static_cast<u64>(std::stoull(win.substr(colon + 1u)));
            }
        } else if (arg == "--trace-flush-every" && i + 1 < argc) {
            trace_flush_every = static_cast<u64>(std::stoull(argv[++i]));
        } else if (arg == "--trace-watchdog-cycles" && i + 1 < argc) {
            trace_watchdog_cycles = static_cast<u64>(std::stoull(argv[++i]));
        } else if (arg == "--trace-text") {
            trace_text = true;
        } else if (arg == "--host" && i + 1 < argc) {
            net_host_port = static_cast<u16>(std::stoul(argv[++i]) & 0xFFFFu);
        } else if (arg == "--connect" && i + 1 < argc) {
            net_connect_str = argv[++i];
        } else if (arg == "--delay" && i + 1 < argc) {
            const std::string dv = argv[++i];
            if (dv == "auto" || dv == "AUTO") {
                net_delay_auto = true;
            } else {
                net_delay_auto = false;
                net_delay = static_cast<u8>(std::min<unsigned long>(6ul, std::stoul(dv)));
            }
        } else if (arg == "--lobby" && i + 1 < argc) {
            net_lobby_str = argv[++i];
        } else if (arg == "--nick" && i + 1 < argc) {
            net_nick_cli = argv[++i];
        } else if (arg == "--country" && i + 1 < argc) {
            net_country_cli = argv[++i];
        } else if (arg == "--accept-challenges" && i + 1 < argc) {
            const std::string v = argv[++i];
            net_accept_challenges = (v != "off" && v != "0" && v != "false");
            cli_accept_challenges = true;
        } else if (arg == "--net-sim-rtt" && i + 1 < argc) {
            net_sim_rtt_ms = static_cast<u32>(std::stoul(argv[++i]));
        } else if (arg == "--net-sim-loss" && i + 1 < argc) {
            net_sim_loss_pct = static_cast<u32>(std::min<unsigned long>(100ul, std::stoul(argv[++i])));
        } else if (arg == "--replay" && i + 1 < argc) {
            replay_cli_path = argv[++i];
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (!trace_path.empty()) {
        debug::machine_trace().configure(trace_level, trace_filter, trace_path, trace_flush_every,
                                         trace_frame_lo, trace_frame_hi, trace_watchdog_cycles, trace_text);
        std::printf("[Trace] enabled: level=%u filter=0x%X file=%s\n",
                    static_cast<unsigned>(trace_level), static_cast<unsigned>(trace_filter), trace_path.c_str());
    }

    if (list_gamepads) {
        hal::InputManager probe;
        probe.set_swap_pads(swap_pads);
        std::string probe_err;
        if (!probe.init(probe_err)) {
            std::cerr << "Gamepad probe failed: " << probe_err << "\n";
            return 1;
        }
        const auto pads = probe.connected_summary();
        if (pads.empty()) {
            std::cout << "No USB gamepads or joysticks currently detected by SDL2.\n";
        } else {
            std::cout << "Detected USB controllers (" << pads.size() << "):\n";
            for (const auto& s : pads) {
                std::cout << "  - " << s << "\n";
            }
        }
        probe.shutdown();
        SDL_Quit();
        return 0;
    }

    std::vector<u8> rom_data;
    std::vector<u8> rom_opcodes;
    std::vector<u8> gfx_4bpp;
    std::vector<u8> z80_rom;
    std::vector<u8> qsound_pcm;
    std::string err;

    if (!core::read_binary_file(assets_dir / "rom_data.bin", rom_data, err)) {
        std::cerr << "Error loading extracted assets: " << err << "\n"
                  << "Run xmvsf_extract first to unpack user-supplied ROM files.\n";
        return 2;
    }
    if (fs::exists(assets_dir / "rom_opcodes.bin")) {
        (void)core::read_binary_file(assets_dir / "rom_opcodes.bin", rom_opcodes, err);
    }
    if (fs::exists(assets_dir / "gfx_4bpp.bin")) {
        (void)core::read_binary_file(assets_dir / "gfx_4bpp.bin", gfx_4bpp, err);
    }
    if (fs::exists(assets_dir / "z80_prog.bin")) {
        (void)core::read_binary_file(assets_dir / "z80_prog.bin", z80_rom, err);
    }
    if (fs::exists(assets_dir / "qsound_pcm.bin")) {
        (void)core::read_binary_file(assets_dir / "qsound_pcm.bin", qsound_pcm, err);
    }

    auto bus_ptr = std::make_unique<hal::MemoryBus>();
    hal::MemoryBus& bus = *bus_ptr;
    bus.load_program_rom(rom_data, rom_opcodes);
    // Clean-room in-memory fix for Capcom's 1996 Akuma LK Tatsumaki Zankukyaku damage bug:
    // Attack Property Table (0x08AA22, char 0x1E -> 0x096A82), ID 0x3A (LK Tatsu) @ 0x0971C2
    // has damage = 0x10 (16/hit) vs MK = 0x07 (7) and HK = 0x06 (6) (Ken's LK/MK/HK = 7/7/6).
    bus.patch_rom_data_u8(0x000971C2u, 0x10u, 0x07u);

    // Load persistent 93C46 EEPROM NVRAM for interactive sessions (or when explicitly passed via --eeprom)
    const bool eeprom_enabled = (!headless_check && screenshot_frame < 0 && !tile_preview) || !eeprom_path.empty();
    if (eeprom_path.empty()) {
        eeprom_path = assets_dir / "xmvsf_eeprom.bin";
    }
    if (eeprom_enabled && fs::exists(eeprom_path)) {
        std::string eep_err;
        if (bus.eeprom().load_from_file(eeprom_path, eep_err)) {
            std::printf("[EEPROM] Loaded 128-byte 93C46 NVRAM from %s\n", eeprom_path.string().c_str());
        } else {
            std::cerr << "[WARN] " << eep_err << " — starting with factory defaults.\n";
        }
    }

    auto flush_eeprom_if_dirty = [&](bool force_log) {
        if (!eeprom_enabled || no_eeprom_save) return;
        if (bus.eeprom().is_dirty() && bus.eeprom().is_idle()) {
            std::string eep_err;
            if (bus.eeprom().save_to_file(eeprom_path, eep_err)) {
                if (force_log) {
                    std::printf("[EEPROM] Saved 128-byte 93C46 NVRAM -> %s\n", eeprom_path.string().c_str());
                }
            } else {
                std::cerr << "[WARN] " << eep_err << "\n";
            }
        }
    };

    audio::AudioSystem audio_sys;
    const bool audio_active = !no_audio && !z80_rom.empty() && !qsound_pcm.empty();
    if (audio_active) {
        audio_sys.init(bus, z80_rom, qsound_pcm);
    }

    // Load saved user display/audio preferences (CLI flags explicitly passed take priority)
    const fs::path config_path = assets_dir / "xmvsf_config.ini";
    if (!headless_check && screenshot_frame < 0 && !tile_preview && fs::exists(config_path)) {
        if (hal::load_runtime_config(config_path, rt_cfg)) {
            std::printf("[Config] Loaded preferences from %s\n", config_path.string().c_str());
        }
    }
    if (cli_widescreen) rt_cfg.widescreen = widescreen;
    if (cli_free_play) rt_cfg.free_play = free_play;
    if (cli_fullscreen) rt_cfg.fullscreen = fullscreen;
    if (cli_crt)        rt_cfg.crt_mode = crt_mode;
    if (cli_filter)     rt_cfg.filter_mode = filter_mode;
    if (cli_aspect)     rt_cfg.aspect_mode = aspect_mode;
    if (cli_swap)       rt_cfg.swap_pads = swap_pads;
    if (cli_training)   rt_cfg.training_mode = training_mode;
    if (cli_3v3)        rt_cfg.team_mode = team_mode;
    if (cli_air_dash)   rt_cfg.air_dash_mode = air_dash_mode;
    if (cli_roll)          rt_cfg.roll_mode = roll_mode;
    if (cli_combo_breaker) rt_cfg.combo_breaker_mode = combo_breaker_mode;

    auto logical_width_for_cfg = [&]() -> int {
        return rt_cfg.widescreen ? ws_width : static_cast<int>(hal::kCps2NativeWidth);
    };
    int logical_w = logical_width_for_cfg();
    const int logical_h = hal::kCps2NativeHeight;

    std::printf("HAL initialized: rom_data=%zu bytes, rom_opcodes=%zu bytes, gfx=%zu bytes (%dx%d)\n",
                rom_data.size(), rom_opcodes.size(), gfx_4bpp.size(), logical_w, logical_h);
    std::printf("Vectors: Level2(VBlank)=0x%08X Level4(Raster)=0x%08X ResetPC(%s)=0x%08X\n",
                bus.read32(0x000068u),
                bus.read32(0x000070u),
                bus.has_decrypted_opcodes() ? "decrypted" : "encrypted!",
                bus.fetch_opcode32(0x000004u));

    if (headless_check) {
        auto snap = bus.capture_state(1);
        std::printf("Headless HAL check OK: SaveState=%zu bytes, CRC32=0x%08X\n",
                    sizeof(snap), snap.checksum_crc32);
        return 0;
    }

    // Headless live PPU screenshot export mode
    if (screenshot_frame >= 0) {
        if (!bus.has_decrypted_opcodes()) {
            std::cerr << "Error: rom_opcodes.bin required to execute game frames.\n";
            return 2;
        }
        m68k::M68kContext ctx;
        ctx.reset(bus);
        m68k::M68kInterpreter interp(ctx, rom_opcodes);
        std::vector<i16> wav_capture;

        for (i64 f = 0; f < screenshot_frame; ++f) {
            bus.input().p1.coin  = (coin_frame >= 0 && f >= coin_frame && f < coin_frame + 6);
            bus.input().p1.start = (start_frame >= 0 && f >= start_frame && f < start_frame + 6);
            if (rt_cfg.free_play) bus.write8(0xFF5460u, 1u); // board Free Play (verified 961004)
            if (bus.read8(0xFFFCFCu) >= 3u) bus.write8(0xFFFCFCu, 2u); // Default TURBO 2 (Euro 961004 factory EEPROM is 0x04 = Free Select!)
            if (bus.read8(0xFFFCFFu) != 0u) bus.write8(0xFFFCFFu, 0u); // Default MANUAL (skips NORMAL/AUTO Free Select popup on fresh EEPROM)
            step_one_cps2_frame(bus, interp);
            if (audio_active) {
                audio_sys.step_frame(wav_path.empty() ? nullptr : &wav_capture);
            }
        }
        flush_eeprom_if_dirty(true);

        if (audio_active) {
            const auto& ds = audio_sys.dsp().stats();
            std::printf("Audio (Real Z80 + QSound): z80_irqs=%llu qsound_writes=%llu peak_voices=%u peak_amp=%d/32767\n",
                        static_cast<unsigned long long>(audio_sys.z80_irqs_taken()),
                        static_cast<unsigned long long>(ds.register_writes),
                        ds.active_voices_peak,
                        static_cast<int>(ds.peak_abs_sample));
            if (!wav_path.empty()) {
                if (audio::QSoundDsp::write_wav_stereo_i16(wav_path, wav_capture, audio::kOutputSampleRateHz, err)) {
                    std::printf("Wrote stereo 48 kHz WAV: %s (%zu stereo frames)\n",
                                wav_path.string().c_str(), wav_capture.size() / 2u);
                } else {
                    std::cerr << "Error writing WAV: " << err << "\n";
                }
            }
        }

        hal::PpuRenderer renderer;
        std::vector<u16> fb;
        const auto stats = renderer.render_frame(bus, gfx_4bpp, logical_w, logical_h, fb);

        std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
        bus.ppu().extract_live_palette(bus.vram(), live_pal);

        if (!hal::PpuRenderer::write_frame_ppm(screenshot_path, fb, logical_w, logical_h, live_pal, err)) {
            std::cerr << "Error writing screenshot: " << err << "\n";
            return 3;
        }
        std::printf("Rendered frame %lld -> %s (sc1=%u px, sc2=%u px, sc3=%u px, sprites=%u / %u px)\n",
                    static_cast<long long>(screenshot_frame),
                    screenshot_path.string().c_str(),
                    stats.scroll1_pixels, stats.scroll2_pixels, stats.scroll3_pixels,
                    stats.sprites_drawn, stats.sprite_pixels);
        return 0;
    }

    // Interactive SDL2 + OpenGL 3.3 Core window
    hal::VideoConfig cfg{};
    cfg.logical_width = logical_w;
    cfg.logical_height = logical_h;
    cfg.window_width = hal::kCps2NativeWidth * 3;
    cfg.window_height = hal::kCps2NativeHeight * 3;
    cfg.fullscreen = rt_cfg.fullscreen;
    cfg.crt_mode = rt_cfg.crt_mode;
    cfg.filter_mode = rt_cfg.filter_mode;
    cfg.aspect_mode = rt_cfg.aspect_mode;

    hal::VideoGL video;
    if (!video.init(cfg, err)) {
        std::cerr << "VideoGL init failed: " << err << "\n";
        return 3;
    }

    std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
    std::vector<u16> fb;

    if (tile_preview || !bus.has_decrypted_opcodes()) {
        seed_preview_palette_in_vram(bus);
        bus.ppu().extract_live_palette(bus.vram(), live_pal);
        video.upload_palette(live_pal);

        u32 tile_offset = 0;
        bool dirty = true;
        bool running = true;
        std::cout << "HAL GFX Tile Atlas Preview (Left/Right arrows scroll, ESC quits).\n";
        while (running) {
            SDL_Event ev{};
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) running = false;
                else if (ev.type == SDL_KEYDOWN) {
                    if (ev.key.keysym.sym == SDLK_ESCAPE) running = false;
                    else if (ev.key.keysym.sym == SDLK_RIGHT) { tile_offset += 64; dirty = true; }
                    else if (ev.key.keysym.sym == SDLK_LEFT)  { tile_offset = (tile_offset >= 64) ? (tile_offset - 64) : 0; dirty = true; }
                }
            }
            if (dirty) {
                build_tile_preview_frame(gfx_4bpp, tile_offset, logical_w, logical_h, fb);
                video.upload_indexed_frame(fb, logical_w, logical_h);
                dirty = false;
            }
            video.present();
        }
    } else {
        hal::PpuRenderer renderer;
        hal::InputManager input_mgr;
        input_mgr.set_swap_pads(rt_cfg.swap_pads);
        input_mgr.set_assist_buttons_enabled(rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3);
        input_mgr.set_button_map(0, rt_cfg.pad_maps[0]);
        input_mgr.set_button_map(1, rt_cfg.pad_maps[1]);
        input_mgr.set_keyboard_map(0, rt_cfg.key_maps[0]);
        input_mgr.set_keyboard_map(1, rt_cfg.key_maps[1]);
        {
            std::string input_err;
            if (!input_mgr.init(input_err)) {
                std::cerr << "[WARN] Gamepad subsystem init failed (" << input_err << ") — keyboard only.\n";
            }
        }

        const auto frame_duration = std::chrono::microseconds(16768); // 1 / 59.637405 s

        if (audio_active) {
            std::string audio_err;
            if (!audio_sys.init_sdl_audio(audio_err)) {
                std::cerr << "[WARN] SDL Audio init failed (" << audio_err << ") — continuing muted.\n";
            } else {
                audio_sys.set_muted(rt_cfg.audio_muted);
            }
        }

        hal::OverlayMenu menu;
        hal::SecretRoster secret_roster;
        secret_roster.set_enabled(rt_cfg.secret_roster);
        secret_roster.set_boost_enabled(rt_cfg.secret_boost);
        hal::CustomPaletteSystem custom_palette;
        custom_palette.set_enabled(rt_cfg.custom_colors);
        {
            const fs::path user_pal_path = assets_dir / "palettes" / "custom_colors.ini";
            const std::size_t npals = custom_palette.load_user_palettes(user_pal_path);
            if (npals > 0u) {
                std::printf("[CustomColors] Loaded %zu custom palette(s) from %s\n",
                            npals, user_pal_path.string().c_str());
            }
        }
        hal::ParrySystem parry_sys;
        parry_sys.set_mode(rt_cfg.parry_mode);
        hal::AirDashSystem air_dash_sys;
        air_dash_sys.set_mode(rt_cfg.air_dash_mode);
        hal::RollSystem roll_sys;
        roll_sys.set_mode(rt_cfg.roll_mode);
        hal::ComboBreakerSystem combo_breaker_sys;
        combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
        hal::TrainingSystem training_sys;
        training_sys.set_mode(rt_cfg.training_mode);
        training_sys.set_show_hitboxes(rt_cfg.training_hitboxes);
        training_sys.set_show_input_history(rt_cfg.training_inputs);
        training_sys.set_show_frame_data(rt_cfg.training_framedata);
        training_sys.set_guard_mode(rt_cfg.training_guard);
        training_sys.set_dummy_slot_mode(rt_cfg.training_dummy_slot);
        hal::Mvc2TeamSystem mvc2_team;
        mvc2_team.set_mode(rt_cfg.team_mode);
        // 3v3 synergy: Training Mode must protect all 3 team members and report Assist damage.
        training_sys.bind_team_system(&mvc2_team);

        // Always-on, read-only Gameplay Flight Recorder (logs inputs, specials, throws, stalls & freezes
        // to extracted/debug_flight_recorder.log with periodic + urgent flush so force-close preserves data).
        debug::GameplayFlightRecorder flight_rec;
        {
            std::string hdr = std::string("Version=v") + XMVSF_VERSION_STRING +
                " TeamMode=" + (rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3 ? "3v3" : "2v2") +
                " AirDash=" + std::to_string(static_cast<int>(rt_cfg.air_dash_mode)) +
                " Roll=" + std::to_string(static_cast<int>(rt_cfg.roll_mode));
            flight_rec.configure(assets_dir / "debug_flight_recorder.log", std::move(hdr));
        }

        // Spec 013: Declarative RAM Patch & Watch System (off by default; loaded from extracted/xmvsf_patches.ini)
        hal::PatchSystem patch_sys;
        {
            const fs::path patches_path = assets_dir / "xmvsf_patches.ini";
            const auto pres = patch_sys.load_from_file(patches_path);
            for (const auto& perr : pres.errors) {
                std::fprintf(stderr, "[Patches] %s: %s\n", patches_path.string().c_str(), perr.c_str());
            }
            patch_sys.set_watch_log_path(assets_dir / "xmvsf_watches.log");
            patch_sys.sync_enabled_sections(rt_cfg.enabled_patch_sections);
            std::vector<std::string> sec_names;
            sec_names.reserve(patch_sys.section_count());
            for (const auto& s : patch_sys.sections()) sec_names.push_back(s.name);
            menu.set_patch_sections(std::move(sec_names));
            if (patch_sys.section_count() > 0u) {
                std::printf("[Patches] Loaded %zu section(s) from %s (%zu active, hash=0x%08X)\n",
                            patch_sys.section_count(), patches_path.string().c_str(),
                            patch_sys.active_section_count(), patch_sys.config_hash());
            }
        }
        std::vector<u8> overlay_rgba;
        int test_pulse_frames = 0;
        bool obj_inspector_on = false;
        int obj_inspector_hl  = -1;
        bool tile_viewer_on   = false;
        u32 tile_viewer_base  = 0x15400u;
        u8 tile_viewer_pal    = 12u;
        bool pal_viewer_on    = false;
        int pal_viewer_page   = 0;

        u64 frame = 0;
        auto apply_and_save_cfg = [&]() {
            const auto prev_team = mvc2_team.mode();
            const auto prev_ad   = air_dash_sys.mode();
            const auto prev_roll = roll_sys.mode();
            const auto prev_cb   = combo_breaker_sys.mode();
            const auto prev_par  = parry_sys.mode();
            const auto prev_trn  = training_sys.mode();

            const int new_w = logical_width_for_cfg();
            if (new_w != logical_w) {
                logical_w = new_w;
                video.set_logical_size(logical_w, logical_h);
            }
            video.set_filter_mode(rt_cfg.filter_mode);
            video.set_crt_mode(rt_cfg.crt_mode);
            video.set_aspect_mode(rt_cfg.aspect_mode);
            if (video.is_fullscreen() != rt_cfg.fullscreen) {
                video.set_fullscreen(rt_cfg.fullscreen);
            }
            if (audio_active) {
                audio_sys.set_muted(rt_cfg.audio_muted);
            }
            input_mgr.set_swap_pads(rt_cfg.swap_pads);
            input_mgr.set_assist_buttons_enabled(rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3);
            input_mgr.set_button_map(0, rt_cfg.pad_maps[0]);
            input_mgr.set_button_map(1, rt_cfg.pad_maps[1]);
            input_mgr.set_keyboard_map(0, rt_cfg.key_maps[0]);
            input_mgr.set_keyboard_map(1, rt_cfg.key_maps[1]);
            secret_roster.set_enabled(rt_cfg.secret_roster);
            secret_roster.set_boost_enabled(rt_cfg.secret_boost);
            custom_palette.set_enabled(rt_cfg.custom_colors);
            parry_sys.set_mode(rt_cfg.parry_mode);
            air_dash_sys.set_mode(rt_cfg.air_dash_mode);
            roll_sys.set_mode(rt_cfg.roll_mode);
            combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
            training_sys.set_mode(rt_cfg.training_mode);
            training_sys.set_show_hitboxes(rt_cfg.training_hitboxes);
            training_sys.set_show_input_history(rt_cfg.training_inputs);
            training_sys.set_show_frame_data(rt_cfg.training_framedata);
            training_sys.set_guard_mode(rt_cfg.training_guard);
            training_sys.set_dummy_slot_mode(rt_cfg.training_dummy_slot);
            mvc2_team.set_mode(rt_cfg.team_mode);
            patch_sys.sync_enabled_sections(rt_cfg.enabled_patch_sections);
            (void)hal::save_runtime_config(config_path, rt_cfg);
            if (prev_team != rt_cfg.team_mode || prev_ad != rt_cfg.air_dash_mode ||
                prev_roll != rt_cfg.roll_mode || prev_cb != rt_cfg.combo_breaker_mode ||
                prev_par  != rt_cfg.parry_mode || prev_trn != rt_cfg.training_mode) {
                flight_rec.record_note(
                    frame, "MENU",
                    std::string("Config updated: Team=") +
                    (rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3 ? "3v3" : "2v2") +
                    " AirDash=" + std::to_string(static_cast<int>(rt_cfg.air_dash_mode)) +
                    " Roll=" + std::to_string(static_cast<int>(rt_cfg.roll_mode)) +
                    " CB=" + std::to_string(static_cast<int>(rt_cfg.combo_breaker_mode)) +
                    " Parry=" + std::to_string(static_cast<int>(rt_cfg.parry_mode)) +
                    " Train=" + std::to_string(static_cast<int>(rt_cfg.training_mode)) +
                    " Stage=" + std::to_string(rt_cfg.stage_select));
            }
        };

        std::unordered_map<u32, m68k::RecompFn> dispatch;
#ifdef XMVSF_HAS_RECOMP
        if (native_mode) {
            dispatch = xmvsf::recomp::build_dispatch_table();
        }
#endif
        m68k::HybridRunner runner(bus, rom_opcodes, dispatch);
        std::unique_ptr<net::FullMachineState> saved_full;
        bool running = true;

        // Online Identity (persistent Nickname -> unique player_id), GGPO Netplay & Lobby Client
        const fs::path identity_path = net::resolve_persistent_profile_file("xmvsf_identity.ini", assets_dir);
        net::PlayerIdentity player_id{};
        (void)net::load_or_create_identity(identity_path, player_id);
        bool id_dirty = false;
        if (!net_nick_cli.empty()) {
            player_id.nickname = net::sanitize_nickname(net_nick_cli, player_id.player_id);
            id_dirty = true;
        }
        if (!net_country_cli.empty()) {
            player_id.country = net::sanitize_country_code(net_country_cli);
            id_dirty = true;
        }
        if (!net_lobby_str.empty() && net_lobby_str != player_id.lobby_addr) {
            player_id.lobby_addr = net_lobby_str;
            id_dirty = true;
        }
        if (cli_accept_challenges) {
            if (player_id.accept_challenges != net_accept_challenges) {
                player_id.accept_challenges = net_accept_challenges;
                id_dirty = true;
            }
        } else {
            net_accept_challenges = player_id.accept_challenges;
        }
        if (id_dirty) {
            (void)net::save_identity(identity_path, player_id);
        }

        const auto make_netplay_cfg = [&]() -> net::NetplayConfig {
            net::NetplayConfig nc;
            nc.rom_crc32 = 0u;
            nc.rules_hash = net::compute_rules_hash(
                static_cast<u8>(rt_cfg.team_mode),
                rt_cfg.secret_roster,
                rt_cfg.secret_boost,
                static_cast<u8>(rt_cfg.parry_mode),
                static_cast<u8>(rt_cfg.air_dash_mode),
                static_cast<u8>(rt_cfg.roll_mode),
                static_cast<u8>(rt_cfg.combo_breaker_mode),
                patch_sys.config_hash());
            nc.input_delay = net_delay;
            nc.player_id = player_id.player_id;
            nc.nickname = player_id.nickname;
            nc.country = player_id.country;
            nc.sim_rtt_ms = net_sim_rtt_ms;
            nc.sim_loss_pct = net_sim_loss_pct;
            return nc;
        };

        auto netplay_sess_ptr = std::make_unique<net::NetplaySession>();
        net::NetplaySession& netplay_sess = *netplay_sess_ptr;
        net::LobbyClient lobby_client;
        lobby_client.load_blocked_list(net::resolve_persistent_profile_file("xmvsf_blocked.ini", assets_dir));
        net::OnlineOverlay online_ui;
        bool prev_lobby_up = false, prev_lobby_down = false, prev_lobby_confirm = false, prev_lobby_block = false, prev_lobby_cancel = false;
        bool prev_lobby_left = false, prev_lobby_right = false, prev_lobby_chat = false;
        bool prev_chal_accept = false, prev_chal_decline = false;
        bool prev_train_coin_reset = false;
        bool had_incoming_chal = false;
        int netplay_ended_frames = 0;

        // Spec 027: Spectator Mode (Host broadcaster + Spectator mid-match/Frame-0 receiver)
        auto spec_broadcaster_ptr = std::make_unique<net::SpectatorBroadcaster>();
        net::SpectatorBroadcaster& spec_broadcaster = *spec_broadcaster_ptr;
        auto spec_receiver_ptr = std::make_unique<net::SpectatorReceiver>();
        net::SpectatorReceiver& spec_receiver = *spec_receiver_ptr;
        std::optional<hal::RuntimeConfig> pre_spec_cfg;

        // Deterministic Replay Recorder + Player + Replay Takeover + TAS Studio (Spec 025)
        const fs::path replays_dir = net::resolve_replays_dir(assets_dir);
        auto replay_rec_ptr = std::make_unique<net::ReplayRecorder>();
        net::ReplayRecorder& replay_rec = *replay_rec_ptr;
        auto replay_player_ptr = std::make_unique<net::ReplayPlayer>();
        net::ReplayPlayer& replay_player = *replay_player_ptr;
        std::optional<hal::RuntimeConfig> pre_replay_cfg;
        bool local_battle_was_active = false;
        bool replay_force_render = false;

        auto capture_state_now = [&](u64 f) -> net::FullMachineState {
            return net::capture_full_state(
                f, bus, runner, audio_active ? &audio_sys : nullptr,
                &secret_roster, &parry_sys, &training_sys, &mvc2_team,
                &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette);
        };
        auto restore_state_now = [&](const net::FullMachineState& st) -> bool {
            const bool ok = net::restore_full_state(
                st, bus, runner, audio_active ? &audio_sys : nullptr,
                &secret_roster, &parry_sys, &training_sys, &mvc2_team,
                &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette);
            if (ok) {
                frame = st.frame_number;
                replay_force_render = true;
            }
            return ok;
        };
        auto make_replay_rules = [&]() -> net::ReplayRules {
            net::ReplayRules r{};
            r.rules_hash = net::compute_rules_hash(
                static_cast<u8>(rt_cfg.team_mode),
                rt_cfg.secret_roster,
                rt_cfg.secret_boost,
                static_cast<u8>(rt_cfg.parry_mode),
                static_cast<u8>(rt_cfg.air_dash_mode),
                static_cast<u8>(rt_cfg.roll_mode),
                static_cast<u8>(rt_cfg.combo_breaker_mode),
                patch_sys.config_hash());
            r.team_mode = static_cast<u8>(rt_cfg.team_mode);
            r.secret_roster = rt_cfg.secret_roster ? 1u : 0u;
            r.secret_boost = rt_cfg.secret_boost ? 1u : 0u;
            r.parry_mode = static_cast<u8>(rt_cfg.parry_mode);
            r.air_dash_mode = static_cast<u8>(rt_cfg.air_dash_mode);
            r.roll_mode = static_cast<u8>(rt_cfg.roll_mode);
            r.combo_breaker_mode = static_cast<u8>(rt_cfg.combo_breaker_mode);
            r.free_play = rt_cfg.free_play ? 1u : 0u;
            r.stage_select = rt_cfg.stage_select;
            return r;
        };
        auto apply_replay_rules = [&](const net::ReplayRules& r) {
            rt_cfg.team_mode = (r.team_mode != 0u) ? hal::TeamMode::Mvc2_3v3 : hal::TeamMode::Arcade2v2;
            rt_cfg.secret_roster = (r.secret_roster != 0u);
            rt_cfg.secret_boost = (r.secret_boost != 0u);
            rt_cfg.parry_mode = static_cast<hal::ParryMode>(std::min<u8>(r.parry_mode, 2u));
            rt_cfg.air_dash_mode = static_cast<hal::AirDashMode>(std::min<u8>(r.air_dash_mode, 2u));
            rt_cfg.roll_mode = static_cast<hal::RollMode>(std::min<u8>(r.roll_mode, 2u));
            rt_cfg.combo_breaker_mode = (r.combo_breaker_mode != 0u) ? hal::ComboBreakerMode::On : hal::ComboBreakerMode::Off;
            rt_cfg.free_play = (r.free_play != 0u);
            rt_cfg.stage_select = r.stage_select;
            mvc2_team.set_mode(rt_cfg.team_mode);
            secret_roster.set_enabled(rt_cfg.secret_roster);
            secret_roster.set_boost_enabled(rt_cfg.secret_boost);
            parry_sys.set_mode(rt_cfg.parry_mode);
            air_dash_sys.set_mode(rt_cfg.air_dash_mode);
            roll_sys.set_mode(rt_cfg.roll_mode);
            combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
            training_sys.set_mode(hal::TrainingMode::Off);
        };
        auto refresh_menu_replays = [&]() {
            const auto list = net::list_replays(replays_dir, 60u);
            std::vector<hal::MenuReplayItem> items;
            items.reserve(list.size());
            for (const auto& entry : list) {
                hal::MenuReplayItem it{};
                it.path = entry.path;
                const char* tag = (entry.header.kind == net::ReplayKind::TasMovie) ? "[TAS] "
                                : (entry.header.kind == net::ReplayKind::AutoOnline) ? "[NET] "
                                : "";
                it.label = std::string(tag) + entry.header.p1_nick + " VS " + entry.header.p2_nick;
                const u32 secs = entry.header.total_frames / 60u;
                char mbuf[32]{};
                std::snprintf(mbuf, sizeof(mbuf), "%s %02u:%02u",
                              (entry.header.rules.team_mode != 0u) ? "3V3" : "2V2",
                              static_cast<unsigned>(secs / 60u),
                              static_cast<unsigned>(secs % 60u));
                it.meta = mbuf;
                items.push_back(std::move(it));
            }
            menu.set_replay_entries(std::move(items));
        };
        auto flush_active_replay_rec = [&]() {
            if (!replay_rec.is_recording()) return;
            const u32 rec_frames = replay_rec.recorded_frames();
            const u32 crc = capture_state_now(frame).checksum_crc32;
            fs::path saved_p;
            if (replay_rec.finish_and_save(replays_dir, crc, net::kDefaultMaxAutoReplays, 120u, &saved_p)) {
                std::printf("[Replay] Saved deterministic replay -> %s (%u frames)\n",
                            saved_p.string().c_str(),
                            static_cast<unsigned>(rec_frames));
            }
        };
        auto exit_replay_mode = [&]() {
            if (!replay_player.is_active()) return;
            replay_player.stop();
            if (pre_replay_cfg.has_value()) {
                rt_cfg = *pre_replay_cfg;
                pre_replay_cfg.reset();
                mvc2_team.set_mode(rt_cfg.team_mode);
                secret_roster.set_enabled(rt_cfg.secret_roster);
                secret_roster.set_boost_enabled(rt_cfg.secret_boost);
                parry_sys.set_mode(rt_cfg.parry_mode);
                air_dash_sys.set_mode(rt_cfg.air_dash_mode);
                roll_sys.set_mode(rt_cfg.roll_mode);
                combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
                training_sys.set_mode(rt_cfg.training_mode);
                training_sys.set_show_hitboxes(rt_cfg.training_hitboxes);
                training_sys.set_show_input_history(rt_cfg.training_inputs);
                training_sys.set_show_frame_data(rt_cfg.training_framedata);
                training_sys.set_guard_mode(rt_cfg.training_guard);
                training_sys.set_dummy_slot_mode(rt_cfg.training_dummy_slot);
            }
            if (audio_active) audio_sys.set_sdl_paused(false);
            local_battle_was_active = false;
            std::printf("[Replay] Exited replay/TAS mode.\n");
        };
        auto enter_replay_file = [&](const fs::path& path) -> bool {
            net::ReplayData rdata{};
            std::string rerr;
            if (!net::load_replay_file(path, rdata, &rerr)) {
                std::printf("[Replay] Failed to load %s: %s\n", path.string().c_str(), rerr.c_str());
                return false;
            }
            replay_rec.discard();
            local_battle_was_active = false;
            if (!pre_replay_cfg.has_value()) pre_replay_cfg = rt_cfg;
            apply_replay_rules(rdata.header.rules);
            if (rdata.initial_state.has_value()) {
                if (!restore_state_now(*rdata.initial_state)) {
                    std::printf("[Replay] Failed to restore initial snapshot for %s\n", path.string().c_str());
                    return false;
                }
            } else {
                const auto eep_snap = bus.eeprom().capture();
                bus.reset();
                bus.eeprom().restore(eep_snap);
                runner.reset();
                if (audio_active) audio_sys.reset();
                secret_roster.reset();
                custom_palette.reset();
                parry_sys.reset();
                air_dash_sys.reset();
                roll_sys.reset();
                combo_breaker_sys.reset();
                mvc2_team.reset();
                frame = 0u;
            }
            replay_player.start(std::move(rdata), path);
            replay_player.maybe_capture_keyframe(capture_state_now(frame));
            replay_force_render = true;
            if (audio_active) audio_sys.set_sdl_paused(false);
            std::printf("[Replay] Playing %s (%u frames, kind=%u)\n",
                        path.string().c_str(),
                        static_cast<unsigned>(replay_player.total_frames()),
                        static_cast<unsigned>(replay_player.header().kind));
            return true;
        };
        auto enter_fresh_tas_mode = [&]() {
            replay_rec.discard();
            local_battle_was_active = false;
            if (!pre_replay_cfg.has_value()) pre_replay_cfg = rt_cfg;
            const auto snap = capture_state_now(frame);
            net::ReplayHeader hdr{};
            hdr.kind = net::ReplayKind::TasMovie;
            hdr.rules = make_replay_rules();
            hdr.p1_nick = player_id.nickname;
            hdr.p1_country = player_id.country;
            hdr.p2_nick = "TAS";
            hdr.p2_country = "XX";
            replay_player.start_fresh_tas(hdr, &snap);
            replay_player.set_paused(true);
            replay_player.set_toast("TAS READY: SPACE=PLAY  .=+1F  F5-8=SLOTS  S=SAVE", 240);
            replay_force_render = true;
            if (audio_active) audio_sys.set_sdl_paused(true);
            std::printf("[TAS] Started fresh TAS movie at frame %llu.\n",
                        static_cast<unsigned long long>(frame));
        };

        auto leave_online_match_to_arcade = [&](u64 now_ms) {
            if (!netplay_sess.is_active()) return;
            flush_active_replay_rec();
            spec_broadcaster.stop();
            const std::string summary = netplay_sess.stats().format_summary();
            std::printf("[Netplay] %s\n", summary.c_str());
            flight_rec.record_note(frame, "NETPLAY", summary);
            netplay_sess.stop();
            online_ui.reset_match_score();
            netplay_ended_frames = 0;
            lobby_client.ensure_p2p_socket(now_ms);
            training_sys.set_mode(rt_cfg.training_mode);
            std::printf("[Netplay] Returned cleanly to local Arcade / Lobby.\n");
        };
        auto leave_spectator_mode = [&](u64 now_ms) {
            if (!spec_receiver.is_active()) return;
            lobby_client.leave_spectate(spec_receiver.info().match_id, now_ms);
            spec_receiver.stop();
            online_ui.reset_match_score();
            if (pre_spec_cfg.has_value()) {
                rt_cfg = *pre_spec_cfg;
                pre_spec_cfg.reset();
                mvc2_team.set_mode(rt_cfg.team_mode);
                training_sys.set_mode(rt_cfg.training_mode);
            }
            if (audio_active) audio_sys.set_sdl_paused(false);
            std::printf("[Spectator] Exited spectator mode cleanly.\n");
        };

        if (!replay_cli_path.empty()) {
            (void)enter_replay_file(replay_cli_path);
        }

        if (net_host_port != 0u) {
            if (netplay_sess.start_host(net_host_port, make_netplay_cfg())) {
                std::printf("[Netplay] Hosting GGPO UDP on port %u as %s [%s] (ID=%s, delay=%uf)\n",
                            static_cast<unsigned>(netplay_sess.local_port()),
                            player_id.nickname.c_str(), player_id.country.c_str(),
                            player_id.player_id_hex.c_str(), static_cast<unsigned>(net_delay));
            }
        } else if (!net_connect_str.empty()) {
            if (const auto addr = net::parse_net_address(net_connect_str); addr.has_value()) {
                if (netplay_sess.start_connect(*addr, 0u, make_netplay_cfg())) {
                    std::printf("[Netplay] Connecting GGPO UDP to %s as %s [%s] (ID=%s, delay=%uf)\n",
                                addr->to_string().c_str(),
                                player_id.nickname.c_str(), player_id.country.c_str(),
                                player_id.player_id_hex.c_str(), static_cast<unsigned>(net_delay));
                }
            }
        }

        if (!net_lobby_str.empty()) {
            if (const auto laddr = net::parse_net_address(net_lobby_str); laddr.has_value()) {
                const u8 tm_bit = (rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3) ? 1u : 0u;
                if (lobby_client.connect(*laddr, player_id, tm_bit, net_accept_challenges,
                                         net::LobbyPlayerStatus::Arcade, netplay_sess.local_port())) {
                    std::printf("[Lobby] Connecting to %s as %s [%s] (ID=%s, F1=Online Challengers)\n",
                                laddr->to_string().c_str(),
                                player_id.nickname.c_str(), player_id.country.c_str(),
                                player_id.player_id_hex.c_str());
                }
            }
        }

        if (!dispatch.empty()) {
            std::printf("XMVSF: Hyper Reborn v%s - NATIVE C++20 HYBRID MODE (%zu recompiled functions, Audio=%s) @ 59.64 Hz!\n",
                        XMVSF_VERSION_STRING, dispatch.size(), audio_active ? "Z80+QSound" : "OFF");
        } else {
            std::printf("XMVSF: Hyper Reborn v%s - CLEAN-ROOM PORTABLE MODE (M68k Interpreter, Audio=%s) @ 59.64 Hz!\n",
                        XMVSF_VERSION_STRING, audio_active ? "Z80+QSound" : "OFF");
        }
        print_controls_help(input_mgr);

        auto next_frame = std::chrono::steady_clock::now();
        while (running) {
                next_frame += frame_duration;
                bool key_confirm = false;
                bool key_block = false;
                bool key_chat = false;
                bool key_cancel = false;
                bool key_delete = false;
                int captured_scancode = 0;

                SDL_Event ev{};
                while (SDL_PollEvent(&ev)) {
                    input_mgr.handle_sdl_event(ev);
                    if (ev.type == SDL_QUIT) running = false;
                    else if (ev.type == SDL_KEYDOWN) {
                        const bool alt_held = (ev.key.keysym.mod & KMOD_ALT) != 0;
                        const SDL_Keycode sym = ev.key.keysym.sym;
                        if (menu.is_capturing_key()) {
                            if (ev.key.repeat == 0) {
                                if (sym == SDLK_ESCAPE) {
                                    key_cancel = true;
                                } else if (sym != SDLK_TAB) {
                                    captured_scancode = static_cast<int>(ev.key.keysym.scancode);
                                }
                            }
                        } else if (sym == SDLK_TAB) {
                            menu.set_player_gamepads_connected(
                                input_mgr.has_gamepad_for_player(0),
                                input_mgr.has_gamepad_for_player(1));
                            if (!menu.is_open()) refresh_menu_replays();
                            menu.toggle();
                            if (audio_active) audio_sys.set_sdl_paused(menu.is_open() || replay_player.is_paused());
                        } else if (sym == SDLK_F11 ||
                                   (alt_held && (sym == SDLK_RETURN || sym == SDLK_KP_ENTER))) {
                            rt_cfg.fullscreen = !rt_cfg.fullscreen;
                            apply_and_save_cfg();
                        } else if (menu.is_open()) {
                            if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE) key_confirm = true;
                            else if (sym == SDLK_DELETE) key_delete = true;
                            else if (sym == SDLK_ESCAPE || sym == SDLK_BACKSPACE) key_cancel = true;
                        } else if (replay_player.is_active()) {
                            const auto rmode = replay_player.mode();
                            if (sym == SDLK_ESCAPE) {
                                exit_replay_mode();
                            } else if (sym == SDLK_SPACE) {
                                replay_player.toggle_pause();
                                if (audio_active) audio_sys.set_sdl_paused(replay_player.is_paused());
                            } else if (sym == SDLK_PERIOD) {
                                replay_player.request_frame_step();
                                if (audio_active) audio_sys.set_sdl_paused(true);
                            } else if (sym == SDLK_F1) {
                                replay_player.begin_takeover(0, capture_state_now(frame));
                                if (audio_active) audio_sys.set_sdl_paused(false);
                            } else if (sym == SDLK_F2) {
                                replay_player.begin_takeover(1, capture_state_now(frame));
                                if (audio_active) audio_sys.set_sdl_paused(false);
                            } else if (sym == SDLK_BACKSPACE &&
                                       (rmode == net::ReplayMode::TakeoverP1 || rmode == net::ReplayMode::TakeoverP2)) {
                                (void)replay_player.retry_takeover(restore_state_now);
                            } else if (sym == SDLK_F3 &&
                                       (rmode == net::ReplayMode::TakeoverP1 || rmode == net::ReplayMode::TakeoverP2)) {
                                (void)replay_player.resume_watch_from_takeover(restore_state_now);
                            } else if (sym == SDLK_r && rmode != net::ReplayMode::TasRecord) {
                                replay_player.begin_tas_rerecord(3u);
                            } else if (sym == SDLK_s) {
                                fs::path tas_out;
                                const u32 crc = capture_state_now(frame).checksum_crc32;
                                if (replay_player.save_tas_movie(replays_dir, crc, &tas_out)) {
                                    std::printf("[TAS] Saved movie -> %s (rerecords=%u)\n",
                                                tas_out.string().c_str(),
                                                static_cast<unsigned>(replay_player.rerecord_count()));
                                }
                            } else if (sym == SDLK_F5 || sym == SDLK_F6 || sym == SDLK_F7 || sym == SDLK_F8) {
                                const std::size_t slot = static_cast<std::size_t>(sym - SDLK_F5);
                                (void)replay_player.save_tas_slot(slot, capture_state_now(frame));
                            } else if ((rmode == net::ReplayMode::TasRecord || replay_player.is_paused()) &&
                                       (sym == SDLK_1 || sym == SDLK_2 || sym == SDLK_3 || sym == SDLK_4)) {
                                const std::size_t slot = static_cast<std::size_t>(sym - SDLK_1);
                                (void)replay_player.load_tas_slot(slot, restore_state_now);
                            } else if (sym == SDLK_h) {
                                replay_player.toggle_training_overlay();
                                const bool ton = replay_player.training_overlay_on();
                                training_sys.set_show_hitboxes(ton);
                                training_sys.set_show_input_history(ton);
                                training_sys.set_show_frame_data(ton);
                                replay_player.set_toast(ton ? "OVERLAY: HITBOX + FRAMEDATA ON" : "OVERLAY: OFF", 90);
                            } else if (sym == SDLK_v) {
                                replay_player.toggle_hud_bar();
                            } else if (sym == SDLK_F12) {
                                const fs::path shot = assets_dir / ("frame_native_" + std::to_string(frame) + ".ppm");
                                const fs::path meta = assets_dir / ("frame_native_" + std::to_string(frame) + ".json");
                                if (hal::PpuRenderer::write_frame_ppm(shot, fb, logical_w, logical_h, live_pal, err)) {
                                    (void)hal::PpuRenderer::write_frame_metadata_json(
                                        meta, frame, logical_w, logical_h, bus, renderer.layer_mask(),
                                        patch_sys.enabled_section_names(), patch_sys.config_hash(), err);
                                    replay_player.set_toast("SHOT SAVED F" + std::to_string(frame), 90);
                                    std::printf("[Screenshot] Saved %s + %s\n", shot.string().c_str(), meta.string().c_str());
                                }
                            } else if (rmode == net::ReplayMode::Watch && sym == SDLK_LEFT) {
                                (void)replay_player.rewind(restore_state_now);
                            } else if (rmode == net::ReplayMode::Watch && sym == SDLK_RIGHT) {
                                replay_player.cycle_speed_faster();
                            } else if (rmode == net::ReplayMode::Watch && sym == SDLK_COMMA) {
                                replay_player.cycle_speed_slower();
                            }
                        } else if (sym == SDLK_F1) {
                            if ((ev.key.keysym.mod & KMOD_SHIFT) != 0 && netplay_sess.is_active()) {
                                leave_online_match_to_arcade(net::monotonic_time_ms());
                                online_ui.close_lobby();
                            } else if ((ev.key.keysym.mod & KMOD_SHIFT) != 0 && spec_receiver.is_active()) {
                                leave_spectator_mode(net::monotonic_time_ms());
                                online_ui.close_lobby();
                            } else {
                                online_ui.toggle_lobby();
                            }
                        } else if (online_ui.is_lobby_open()) {
                            if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE) key_confirm = true;
                            else if (sym == SDLK_b) key_block = true;
                            else if (sym == SDLK_c) key_chat = true;
                            else if (sym == SDLK_ESCAPE || sym == SDLK_BACKSPACE) key_cancel = true;
                        } else if (spec_receiver.is_active() && sym == SDLK_ESCAPE) {
                            leave_spectator_mode(net::monotonic_time_ms());
                        } else {
                            if (sym == SDLK_ESCAPE) running = false;
                            else if (sym == SDLK_F3) {
                                rt_cfg.crt_mode = video.cycle_crt_mode();
                                (void)hal::save_runtime_config(config_path, rt_cfg);
                            } else if (sym == SDLK_F4) {
                                rt_cfg.aspect_mode = video.cycle_aspect_mode();
                                (void)hal::save_runtime_config(config_path, rt_cfg);
                            } else if (sym == SDLK_F8) {
                                rt_cfg.filter_mode = video.cycle_filter_mode();
                                (void)hal::save_runtime_config(config_path, rt_cfg);
                            } else if (sym == SDLK_F9 && training_sys.is_enabled()) {
                                if ((ev.key.keysym.mod & KMOD_SHIFT) != 0) {
                                    training_sys.cycle_dummy_slot_mode();
                                    rt_cfg.training_dummy_slot = training_sys.dummy_slot_mode();
                                    (void)hal::save_runtime_config(config_path, rt_cfg);
                                } else {
                                    training_sys.toggle_dummy_record();
                                }
                            } else if (sym == SDLK_F10 && training_sys.is_enabled()) {
                                training_sys.toggle_dummy_playback(true);
                            } else if (sym == SDLK_BACKSPACE && training_sys.is_enabled() &&
                                       !netplay_sess.is_active()) {
                                const auto rpos = bus.input().p1.left ? hal::TrainingResetPos::LeftCorner
                                                : bus.input().p1.right ? hal::TrainingResetPos::RightCorner
                                                                       : hal::TrainingResetPos::Center;
                                (void)training_sys.reset_positions(bus, rpos);
                            } else if (sym == SDLK_F5) {
                                saved_full = std::make_unique<net::FullMachineState>(net::capture_full_state(frame, bus, runner, audio_active ? &audio_sys : nullptr, &secret_roster, &parry_sys, &training_sys, &mvc2_team, &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette));
                                std::printf("[FullSave] Captured frame %llu (CRC=0x%08X, %zu KB)\n",
                                            static_cast<unsigned long long>(frame),
                                            saved_full->checksum_crc32,
                                            sizeof(*saved_full) / 1024u);
                            } else if (sym == SDLK_F6) {
                                input_mgr.toggle_swap_pads();
                                rt_cfg.swap_pads = input_mgr.pads_swapped();
                                (void)hal::save_runtime_config(config_path, rt_cfg);
                            } else if (sym == SDLK_F7 && saved_full) {
                                if (net::restore_full_state(*saved_full, bus, runner, audio_active ? &audio_sys : nullptr, &secret_roster, &parry_sys, &training_sys, &mvc2_team, &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette)) {
                                    // Preserve active user gameplay toggles when manually loading a SaveState
                                    // (GGPO network rollback still restores snapshot modes directly via net::restore_full_state).
                                    air_dash_sys.set_mode(rt_cfg.air_dash_mode);
                                    roll_sys.set_mode(rt_cfg.roll_mode);
                                    combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
                                    parry_sys.set_mode(rt_cfg.parry_mode);
                                    frame = saved_full->frame_number;
                                    flight_rec.record_note(frame, "LOAD_STATE", "Manual F7 restore -> frame " + std::to_string(frame));
                                    std::printf("[Rollback] Restored full M68k+HAL+Audio state to frame %llu!\n",
                                                static_cast<unsigned long long>(frame));
                                }
                            } else if (sym == SDLK_F12) {
                                const fs::path shot = assets_dir / ("frame_native_" + std::to_string(frame) + ".ppm");
                                const fs::path meta = assets_dir / ("frame_native_" + std::to_string(frame) + ".json");
                                if (hal::PpuRenderer::write_frame_ppm(shot, fb, logical_w, logical_h, live_pal, err)) {
                                    (void)hal::PpuRenderer::write_frame_metadata_json(
                                        meta, frame, logical_w, logical_h, bus, renderer.layer_mask(),
                                        patch_sys.enabled_section_names(), patch_sys.config_hash(), err);
                                    std::printf("[Screenshot] Saved %s + %s\n", shot.string().c_str(), meta.string().c_str());
                                }
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 &&
                                       (sym == SDLK_1 || sym == SDLK_2 || sym == SDLK_3 || sym == SDLK_4)) {
                                auto lm = renderer.layer_mask();
                                const char* lname = "";
                                bool state_on = true;
                                if (sym == SDLK_1) { lm.scroll1 = !lm.scroll1; lname = "Scroll1"; state_on = lm.scroll1; }
                                else if (sym == SDLK_2) { lm.scroll2 = !lm.scroll2; lname = "Scroll2"; state_on = lm.scroll2; }
                                else if (sym == SDLK_3) { lm.scroll3 = !lm.scroll3; lname = "Scroll3"; state_on = lm.scroll3; }
                                else if (sym == SDLK_4) { lm.obj     = !lm.obj;     lname = "OBJ";     state_on = lm.obj; }
                                renderer.set_layer_mask(lm);
                                std::printf("[DebugLayer] %s: %s (SC1=%d SC2=%d SC3=%d OBJ=%d)\n",
                                            lname, state_on ? "ON" : "OFF",
                                            lm.scroll1 ? 1 : 0, lm.scroll2 ? 1 : 0, lm.scroll3 ? 1 : 0, lm.obj ? 1 : 0);
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && sym == SDLK_5) {
                                obj_inspector_on = !obj_inspector_on;
                                std::printf("[ObjInspector] %s (highlight=%d, suppressed=%zu)\n",
                                            obj_inspector_on ? "ON" : "OFF", obj_inspector_hl,
                                            renderer.suppressed_sprite_count());
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && sym == SDLK_6) {
                                tile_viewer_on = !tile_viewer_on;
                                if (tile_viewer_on) pal_viewer_on = false;
                                std::printf("[TileViewer] %s (base=0x%05X pal=%u)\n",
                                            tile_viewer_on ? "ON" : "OFF", tile_viewer_base,
                                            static_cast<unsigned>(tile_viewer_pal));
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && sym == SDLK_7) {
                                pal_viewer_on = !pal_viewer_on;
                                if (pal_viewer_on) tile_viewer_on = false;
                                std::printf("[PaletteViewer] %s (page=%d)\n",
                                            pal_viewer_on ? "ON" : "OFF", pal_viewer_page);
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && tile_viewer_on &&
                                       (sym == SDLK_LEFTBRACKET || sym == SDLK_RIGHTBRACKET)) {
                                if (sym == SDLK_RIGHTBRACKET) tile_viewer_base = (tile_viewer_base + 0x100u) & 0x3FF00u;
                                else tile_viewer_base = (tile_viewer_base >= 0x100u) ? (tile_viewer_base - 0x100u) : 0u;
                                std::printf("[TileViewer] base=0x%05X pal=%u\n", tile_viewer_base,
                                            static_cast<unsigned>(tile_viewer_pal));
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && tile_viewer_on &&
                                       (sym == SDLK_MINUS || sym == SDLK_EQUALS)) {
                                tile_viewer_pal = static_cast<u8>((static_cast<int>(tile_viewer_pal) + (sym == SDLK_EQUALS ? 1 : 255)) & 0xFF);
                                std::printf("[TileViewer] base=0x%05X pal=%u\n", tile_viewer_base,
                                            static_cast<unsigned>(tile_viewer_pal));
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && pal_viewer_on &&
                                       (sym == SDLK_LEFTBRACKET || sym == SDLK_RIGHTBRACKET)) {
                                pal_viewer_page = (pal_viewer_page + (sym == SDLK_RIGHTBRACKET ? 1 : 4)) % 5;
                                std::printf("[PaletteViewer] page=%d\n", pal_viewer_page);
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && obj_inspector_on &&
                                       (sym == SDLK_LEFTBRACKET || sym == SDLK_RIGHTBRACKET)) {
                                const auto sps = renderer.inspect_active_sprites(bus, logical_w, logical_h);
                                if (!sps.empty()) {
                                    int cur_pos = -1;
                                    for (std::size_t si = 0u; si < sps.size(); ++si) {
                                        if (static_cast<int>(sps[si].index) == obj_inspector_hl) {
                                            cur_pos = static_cast<int>(si);
                                            break;
                                        }
                                    }
                                    const int delta = (sym == SDLK_RIGHTBRACKET) ? 1 : -1;
                                    const int n = static_cast<int>(sps.size());
                                    if (cur_pos < 0) {
                                        obj_inspector_hl = static_cast<int>(sps[delta > 0 ? 0u : static_cast<std::size_t>(n - 1)].index);
                                    } else {
                                        const int next = cur_pos + delta;
                                        obj_inspector_hl = (next < 0 || next >= n) ? -1
                                            : static_cast<int>(sps[static_cast<std::size_t>(next)].index);
                                    }
                                    std::printf("[ObjInspector] Highlight index=%d\n", obj_inspector_hl);
                                }
                            } else if (debug_hotkeys && (ev.key.keysym.mod & KMOD_SHIFT) != 0 && sym == SDLK_0) {
                                if (obj_inspector_hl >= 0) {
                                    const std::size_t idx = static_cast<std::size_t>(obj_inspector_hl);
                                    const bool next_sup = !renderer.is_sprite_suppressed(idx);
                                    renderer.set_sprite_suppressed(idx, next_sup);
                                    std::printf("[ObjInspector] Sprite #%zu suppress=%s\n", idx, next_sup ? "ON" : "OFF");
                                } else {
                                    renderer.clear_suppressed_sprites();
                                    std::printf("[ObjInspector] Cleared all sprite suppressions\n");
                                }
                            }
                        }
                    }
                }

                input_mgr.poll(bus.input());

                if (menu.is_open()) {
                    menu.set_player_gamepads_connected(
                        input_mgr.has_gamepad_for_player(0),
                        input_mgr.has_gamepad_for_player(1));
                    const bool was_capturing = menu.is_capturing_button();
                    const hal::PadControl captured = was_capturing
                        ? input_mgr.poll_pressed_control(menu.button_config_player())
                        : hal::PadControl::None;
                    const hal::MenuAction act = menu.update_menu_input(
                        bus.input(), key_confirm, key_cancel, rt_cfg, captured, captured_scancode, key_delete);
                    if (!was_capturing && menu.is_capturing_button()) {
                        input_mgr.begin_button_capture(menu.button_config_player());
                    }
                    switch (act) {
                        case hal::MenuAction::Resume:
                            if (audio_active) audio_sys.set_sdl_paused(false);
                            break;
                        case hal::MenuAction::SettingsChanged: {
                            apply_and_save_cfg();
                            // Live re-render frozen frame so Widescreen/Filter/CRT/Secret palette changes preview immediately!
                            std::array<hal::ObjSuppressRegion, 2> sr_supp{};
                            const std::size_t sr_n = secret_roster.get_suppress_regions(logical_w, sr_supp);
                            std::array<hal::ObjSuppressRegion, 3> supp{};
                            std::size_t nsupp = 0u;
                            for (std::size_t si = 0u; si < sr_n; ++si) supp[nsupp++] = sr_supp[si];
                            if (mvc2_team.is_vs_screen_active(bus)) {
                                supp[nsupp++] = hal::ObjSuppressRegion{-256, -256, logical_w + 256, logical_h + 256, 0xFDu};
                            }
                            renderer.render_frame(bus, gfx_4bpp, logical_w, logical_h, fb,
                                                  std::span<const hal::ObjSuppressRegion>(supp.data(), nsupp));
                            bus.ppu().extract_live_palette(bus.vram(), live_pal);
                            custom_palette.apply_palette_overrides(bus, live_pal);
                            secret_roster.apply_palette_overrides(bus, live_pal);
                            parry_sys.apply_palette_overrides(bus, live_pal);
                            secret_roster.render_native_select_slots(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal);
                            mvc2_team.render_native_3v3_hud(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal, renderer.prio_buffer(), &custom_palette);
                            video.upload_palette(live_pal);
                            video.upload_indexed_frame(fb, logical_w, logical_h);
                            menu.set_toast(hal::ui_toast_label(rt_cfg.language, hal::UiToast::SettingsSaved));
                            break;
                        }
                        case hal::MenuAction::SaveState:
                            saved_full = std::make_unique<net::FullMachineState>(net::capture_full_state(frame, bus, runner, audio_active ? &audio_sys : nullptr, &secret_roster, &parry_sys, &training_sys, &mvc2_team, &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette));
                            menu.set_toast(std::string(hal::ui_toast_label(rt_cfg.language, hal::UiToast::SavedFrame)) + std::to_string(frame));
                            break;
                        case hal::MenuAction::LoadState:
                            if (saved_full && net::restore_full_state(*saved_full, bus, runner, audio_active ? &audio_sys : nullptr, &secret_roster, &parry_sys, &training_sys, &mvc2_team, &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette)) {
                                air_dash_sys.set_mode(rt_cfg.air_dash_mode);
                                roll_sys.set_mode(rt_cfg.roll_mode);
                                combo_breaker_sys.set_mode(rt_cfg.combo_breaker_mode);
                                parry_sys.set_mode(rt_cfg.parry_mode);
                                frame = saved_full->frame_number;
                                flight_rec.record_note(frame, "LOAD_STATE", "Menu LoadState -> frame " + std::to_string(frame));
                                std::array<hal::ObjSuppressRegion, 2> sr_supp{};
                                const std::size_t sr_n = secret_roster.get_suppress_regions(logical_w, sr_supp);
                                std::array<hal::ObjSuppressRegion, 3> supp{};
                                std::size_t nsupp = 0u;
                                for (std::size_t si = 0u; si < sr_n; ++si) supp[nsupp++] = sr_supp[si];
                                if (mvc2_team.is_vs_screen_active(bus)) {
                                    supp[nsupp++] = hal::ObjSuppressRegion{-256, -256, logical_w + 256, logical_h + 256, 0xFDu};
                                }
                                renderer.render_frame(bus, gfx_4bpp, logical_w, logical_h, fb,
                                                      std::span<const hal::ObjSuppressRegion>(supp.data(), nsupp));
                                bus.ppu().extract_live_palette(bus.vram(), live_pal);
                                custom_palette.apply_palette_overrides(bus, live_pal);
                                secret_roster.apply_palette_overrides(bus, live_pal);
                                parry_sys.apply_palette_overrides(bus, live_pal);
                                secret_roster.render_native_select_slots(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal);
                                mvc2_team.render_native_3v3_hud(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal, renderer.prio_buffer(), &custom_palette);
                                video.upload_palette(live_pal);
                                video.upload_indexed_frame(fb, logical_w, logical_h);
                                menu.set_toast(std::string(hal::ui_toast_label(rt_cfg.language, hal::UiToast::LoadedFrame)) + std::to_string(frame));
                            } else {
                                menu.set_toast(hal::ui_toast_label(rt_cfg.language, hal::UiToast::NoSaveState));
                            }
                            break;
                        case hal::MenuAction::Screenshot: {
                            const fs::path shot = assets_dir / ("frame_native_" + std::to_string(frame) + ".ppm");
                            const fs::path meta = assets_dir / ("frame_native_" + std::to_string(frame) + ".json");
                            if (hal::PpuRenderer::write_frame_ppm(shot, fb, logical_w, logical_h, live_pal, err)) {
                                (void)hal::PpuRenderer::write_frame_metadata_json(
                                    meta, frame, logical_w, logical_h, bus, renderer.layer_mask(),
                                    patch_sys.enabled_section_names(), patch_sys.config_hash(), err);
                                menu.set_toast(hal::ui_toast_label(rt_cfg.language, hal::UiToast::ShotSaved));
                            }
                            break;
                        }
                        case hal::MenuAction::EnterTestMenu:
                            test_pulse_frames = 4;
                            if (audio_active) audio_sys.set_sdl_paused(false);
                            break;
                        case hal::MenuAction::ResetGame: {
                            if (replay_player.is_active()) {
                                exit_replay_mode();
                            }
                            flush_active_replay_rec();
                            local_battle_was_active = false;
                            if (netplay_sess.is_active()) {
                                leave_online_match_to_arcade(net::monotonic_time_ms());
                            }
                            const auto eep_snap = bus.eeprom().capture();
                            bus.reset();
                            bus.eeprom().restore(eep_snap);
                            secret_roster.reset();
                            custom_palette.reset();
                            parry_sys.reset();
                            air_dash_sys.reset();
                            roll_sys.reset();
                            combo_breaker_sys.reset();
                            training_sys.reset();
                            mvc2_team.reset();
                            patch_sys.reset_runtime_state();
                            if (audio_active) {
                                bus.set_qsound_stub_enabled(false);
                                audio_sys.reset();
                                audio_sys.set_sdl_paused(false);
                            }
                            runner.reset();
                            frame = 0;
                            break;
                        }
                        case hal::MenuAction::PlayReplay:
                            if (netplay_sess.is_active()) {
                                leave_online_match_to_arcade(net::monotonic_time_ms());
                            }
                            if (!enter_replay_file(menu.selected_replay_path())) {
                                menu.set_toast("FAILED TO LOAD REPLAY");
                            }
                            break;
                        case hal::MenuAction::DeleteReplay: {
                            std::error_code del_ec;
                            const fs::path del_p = menu.selected_replay_path();
                            if (!del_p.empty() && fs::remove(del_p, del_ec)) {
                                std::printf("[Replay] Deleted %s\n", del_p.string().c_str());
                                refresh_menu_replays();
                                menu.set_toast(rt_cfg.language == hal::UiLanguage::Portuguese
                                    ? "REPLAY APAGADO" : "REPLAY DELETED");
                            } else {
                                menu.set_toast(rt_cfg.language == hal::UiLanguage::Portuguese
                                    ? "ERRO AO APAGAR" : "DELETE FAILED");
                            }
                            break;
                        }
                        case hal::MenuAction::StartTasMode:
                            if (netplay_sess.is_active()) {
                                leave_online_match_to_arcade(net::monotonic_time_ms());
                            }
                            enter_fresh_tas_mode();
                            break;
                        case hal::MenuAction::QuitGame:
                            running = false;
                            break;
                        case hal::MenuAction::None:
                            break;
                    }
                } else {
                    if (test_pulse_frames > 0) {
                        bus.input().test = true;
                        --test_pulse_frames;
                    }
                    const bool any_start = bus.input().p1.start || bus.input().p2.start;
                    const u64 now_ms = net::monotonic_time_ms();

                    // Poll Online Lobby & handle Arcade "New Challenger!" accept/decline + Match Start!
                    if (lobby_client.is_connected()) {
                        const u8 tm_bit = (rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3) ? 1u : 0u;
                        const auto lstatus = netplay_sess.is_active()
                            ? net::LobbyPlayerStatus::InMatch
                            : net::LobbyPlayerStatus::Arcade;
                        lobby_client.set_presence(tm_bit, net_accept_challenges, lstatus,
                                                  netplay_sess.is_active() ? netplay_sess.local_port() : lobby_client.p2p_local_port());
                        lobby_client.poll(now_ms);

                        // Trigger crisp arcade chime once when a "NEW CHALLENGER!" arrives during Arcade!
                        const bool has_inc = lobby_client.incoming_challenge().has_value();
                        if (has_inc && !had_incoming_chal && audio_active && !netplay_sess.is_active()) {
                            audio_sys.trigger_parry_sfx(2u);
                        }
                        had_incoming_chal = has_inc;

                        // Auto-return cleanly to local Arcade 2.5s after peer disconnect / error
                        if (netplay_sess.is_ended()) {
                            ++netplay_ended_frames;
                            if (netplay_ended_frames >= 150) {
                                leave_online_match_to_arcade(now_ms);
                            }
                        } else {
                            netplay_ended_frames = 0;
                        }

                        if (online_ui.is_lobby_open()) {
                            const bool up = bus.input().p1.up;
                            const bool dn = bus.input().p1.down;
                            const bool lt = bus.input().p1.left;
                            const bool rt = bus.input().p1.right;
                            const bool cf = key_confirm || bus.input().p1.lp;
                            const bool bk = key_block || bus.input().p1.hp;
                            const bool ch = key_chat || bus.input().p1.mp;
                            const bool cx = key_cancel || bus.input().p1.lk;
                            const auto act = online_ui.update_lobby_input(
                                up && !prev_lobby_up, dn && !prev_lobby_down,
                                cf && !prev_lobby_confirm, bk && !prev_lobby_block,
                                cx && !prev_lobby_cancel,
                                lobby_client, player_id,
                                lt && !prev_lobby_left, rt && !prev_lobby_right,
                                ch && !prev_lobby_chat);
                            prev_lobby_up = up; prev_lobby_down = dn;
                            prev_lobby_left = lt; prev_lobby_right = rt; prev_lobby_chat = ch;
                            prev_lobby_confirm = cf; prev_lobby_block = bk; prev_lobby_cancel = cx;
                            if (act == net::OnlineUiAction::SendChallenge) {
                                u8 chal_delay = net_delay;
                                if (net_delay_auto) {
                                    u32 est_ping = 60u;
                                    for (const auto& pl : lobby_client.players()) {
                                        if (pl.pid_hex == online_ui.selected_target_pid()) {
                                            est_ping = pl.ping_ms;
                                            break;
                                        }
                                    }
                                    chal_delay = net::recommend_input_delay_for_rtt(est_ping);
                                }
                                lobby_client.send_challenge(online_ui.selected_target_pid(), chal_delay, now_ms);
                            } else if (act == net::OnlineUiAction::SpectateMatch) {
                                lobby_client.request_spectate(online_ui.selected_target_pid(), now_ms);
                            } else if (act == net::OnlineUiAction::SendQuickChat) {
                                lobby_client.send_quick_chat(online_ui.selected_quick_chat_id(), now_ms);
                            } else if (act == net::OnlineUiAction::ToggleBlock) {
                                (void)lobby_client.toggle_block(online_ui.selected_target_pid(), online_ui.selected_target_nick());
                            }
                        } else {
                            prev_lobby_up = prev_lobby_down = prev_lobby_left = prev_lobby_right = false;
                            prev_lobby_confirm = prev_lobby_block = prev_lobby_chat = prev_lobby_cancel = false;
                        }

                        // Spec 027: Host spectator sync/NACK & Spectator stream ingestion
                        if (netplay_sess.is_active()) {
                            if (const auto sy = lobby_client.consume_spec_sync(); sy.has_value()) {
                                spec_broadcaster.set_spectator_count(sy->spectator_count);
                                if (sy->need_snapshot && frame > 0u) {
                                    spec_broadcaster.begin_snapshot_broadcast(capture_state_now(frame));
                                }
                            }
                            if (const auto nk = lobby_client.consume_spec_nack(); nk.has_value()) {
                                spec_broadcaster.handle_nack(*nk, lobby_client, now_ms);
                            }
                            spec_broadcaster.pump_snapshot_chunks(lobby_client, now_ms, 4u);
                        }
                        if (const auto ss = lobby_client.consume_spec_start(); ss.has_value()) {
                            if (replay_player.is_active()) exit_replay_mode();
                            if (netplay_sess.is_active()) leave_online_match_to_arcade(now_ms);
                            flush_active_replay_rec();
                            local_battle_was_active = false;
                            online_ui.close_lobby();
                            online_ui.reset_match_score();
                            if (!pre_spec_cfg.has_value()) pre_spec_cfg = rt_cfg;
                            rt_cfg.team_mode = (ss->team_mode != 0u) ? hal::TeamMode::Mvc2_3v3 : hal::TeamMode::Arcade2v2;
                            mvc2_team.set_mode(rt_cfg.team_mode);
                            training_sys.set_mode(hal::TrainingMode::Off);
                            bus.reset();
                            runner.reset();
                            if (audio_active) audio_sys.reset();
                            secret_roster.reset();
                            custom_palette.reset();
                            parry_sys.reset();
                            air_dash_sys.reset();
                            roll_sys.reset();
                            combo_breaker_sys.reset();
                            mvc2_team.reset();
                            frame = 0u;
                            spec_receiver.start(*ss);
                            std::printf("[Spectator] Watching match #%u: %s [%s] vs %s [%s]\n",
                                        static_cast<unsigned>(ss->match_id),
                                        ss->p1_nick.c_str(), ss->p1_country.c_str(),
                                        ss->p2_nick.c_str(), ss->p2_country.c_str());
                        }
                        if (lobby_client.consume_spec_ended() && spec_receiver.is_active()) {
                            leave_spectator_mode(now_ms);
                        }
                        if (spec_receiver.is_active()) {
                            for (const auto& pkt : lobby_client.consume_spec_binary_packets()) {
                                spec_receiver.ingest_packet(pkt, now_ms);
                            }
                            spec_receiver.poll_nack(lobby_client, now_ms);
                            if (const auto snap = spec_receiver.consume_ready_snapshot(); snap.has_value()) {
                                (void)restore_state_now(*snap);
                                std::printf("[Spectator] Synced mid-match snapshot at frame %llu!\n",
                                            static_cast<unsigned long long>(snap->frame_number));
                            }
                        } else {
                            (void)lobby_client.consume_spec_binary_packets();
                        }

                        if (lobby_client.incoming_challenge().has_value() && !netplay_sess.is_active()) {
                            const bool acc_now = bus.input().p1.start;
                            const bool dec_now = bus.input().p1.coin;
                            if (acc_now && !prev_chal_accept) {
                                lobby_client.ensure_p2p_socket(now_ms);
                                lobby_client.accept_challenge(lobby_client.p2p_local_port(), now_ms);
                            } else if (dec_now && !prev_chal_decline) {
                                lobby_client.decline_challenge(now_ms);
                            }
                            prev_chal_accept = acc_now;
                            prev_chal_decline = dec_now;
                        } else {
                            prev_chal_accept = prev_chal_decline = false;
                        }

                        if (const auto ms = lobby_client.consume_match_start(); ms.has_value()) {
                            if (replay_player.is_active()) exit_replay_mode();
                            flush_active_replay_rec();
                            local_battle_was_active = false;
                            online_ui.close_lobby();
                            online_ui.reset_match_score();
                            // Reset machine to deterministic Frame 0 so both peers start bit-exact!
                            bus.reset();
                            runner.reset();
                            if (audio_active) audio_sys.reset();
                            secret_roster.reset();
                            custom_palette.reset();
                            parry_sys.reset();
                            air_dash_sys.reset();
                            roll_sys.reset();
                            combo_breaker_sys.reset();
                            training_sys.set_mode(hal::TrainingMode::Off);
                            mvc2_team.reset();
                            frame = 0u;

                            auto ncfg = make_netplay_cfg();
                            ncfg.input_delay = ms->input_delay;
                            ncfg.relay_addr = ms->relay_addr;
                            ncfg.relay_match_id = ms->match_id;
                            // Hand off the exact NAT-probed UDP socket so home routers keep
                            // the symmetric pinhole open between both real-internet peers!
                            auto p2p_sock = lobby_client.take_p2p_socket();
                            if (p2p_sock.is_open()) {
                                (void)netplay_sess.start_punched(std::move(p2p_sock), ms->peer_addr, ms->is_host, ncfg);
                            } else if (ms->is_host) {
                                (void)netplay_sess.start_host(0u, ncfg);
                            } else {
                                (void)netplay_sess.start_connect(ms->peer_addr, 0u, ncfg);
                            }
                            if (ms->is_host && ms->match_id != 0u) {
                                spec_broadcaster.start_match(ms->match_id);
                            } else {
                                spec_broadcaster.stop();
                            }
                            if (rt_cfg.auto_replay) {
                                net::ReplayHeader rh{};
                                rh.kind = net::ReplayKind::AutoOnline;
                                rh.rules = make_replay_rules();
                                rh.p1_nick = ms->is_host ? player_id.nickname : ms->peer_nick;
                                rh.p1_country = ms->is_host ? player_id.country : ms->peer_country;
                                rh.p2_nick = ms->is_host ? ms->peer_nick : player_id.nickname;
                                rh.p2_country = ms->is_host ? ms->peer_country : player_id.country;
                                replay_rec.start(rh, nullptr);
                            }
                            std::printf("[Lobby] MATCH START vs %s [%s] (%s, role=%s, delay=%uf)\n",
                                        ms->peer_nick.c_str(), ms->peer_country.c_str(),
                                        ms->peer_addr.to_string().c_str(),
                                        ms->is_host ? "P1/HOST" : "P2/GUEST",
                                        static_cast<unsigned>(ms->input_delay));
                        }
                    }

                    if (!online_ui.is_lobby_open() && !replay_player.is_active() && menu.update_gameplay_hold(any_start)) {
                        refresh_menu_replays();
                        if (audio_active) audio_sys.set_sdl_paused(true);
                    } else if (!online_ui.is_lobby_open()) {
                        const auto t_step0 = std::chrono::steady_clock::now();
                        // Spec 026 (Training 2.0): P1 Coin/Select quick position reset (Center / Left / Right)
                        if (training_sys.is_enabled() && !netplay_sess.is_active() && !replay_player.is_active() &&
                            !lobby_client.incoming_challenge().has_value()) {
                            const bool in_live_fight =
                                (bus.read8(0x00FF5100u) == 1u &&
                                 bus.read16(0x00FF5104u) == 0x0008u &&
                                 bus.read8(0x00FF5000u) == 0x08u);
                            const bool coin_now = bus.input().p1.coin;
                            if (in_live_fight && coin_now && !prev_train_coin_reset) {
                                const auto rpos = bus.input().p1.left ? hal::TrainingResetPos::LeftCorner
                                                : bus.input().p1.right ? hal::TrainingResetPos::RightCorner
                                                                       : hal::TrainingResetPos::Center;
                                (void)training_sys.reset_positions(bus, rpos);
                            }
                            if (in_live_fight && coin_now) {
                                bus.input().p1.coin = false; // Suppress credit chime during Training reset
                            }
                            prev_train_coin_reset = coin_now;
                        } else {
                            prev_train_coin_reset = false;
                        }
                        const u16 raw_p1 = net::pack_player_input(bus.input().p1);
                        const u16 raw_p2 = net::pack_player_input(bus.input().p2);

                        auto run_one_deterministic_frame = [&](bool is_resim) {
                            training_sys.apply_dummy_pre(bus);
                            secret_roster.pre_frame(bus);
                            const u8 sr_move_mask = secret_roster.last_cursor_move_mask();
                            if (sr_move_mask != 0u) {
                                for (int p = 0; p < 2; ++p) {
                                    if ((sr_move_mask & (1u << p)) == 0u) continue;
                                    const auto saved_cpu = runner.capture_cpu();
                                    runner.ctx().a[5] = 0x00FF8000u;
                                    runner.ctx().d[1] = static_cast<u32>(p);
                                    runner.call_subroutine(0x00078A5Cu, 5000u);
                                    runner.restore_cpu(saved_cpu);
                                }
                            }
                            custom_palette.pre_frame(bus);
                            mvc2_team.pre_frame(bus);
                            runner.ctx().mvc2_assist_shield_mask = mvc2_team.active_assist_mask();
                            runner.ctx().mvc2_team_hyper_p2_mask = mvc2_team.active_team_hyper_p2_mask();
                            parry_sys.pre_frame(bus);
                            air_dash_sys.pre_frame(bus);
                            const u8 ad_launch_mask = air_dash_sys.last_launch_mask();
                            if (ad_launch_mask != 0u) {
                                for (int p = 0; p < 2; ++p) {
                                    if ((ad_launch_mask & (1u << p)) == 0u) continue;
                                    const auto saved_cpu = runner.capture_cpu();
                                    runner.ctx().a[5] = 0x00FF8000u;
                                    runner.ctx().a[6] = (p == 0) ? 0x00FF4000u : 0x00FF4400u;
                                    runner.ctx().a[0] = 0u;
                                    runner.call_subroutine(0x00065A20u, 20000u);
                                    const u32 vfx_obj = runner.ctx().a[0];
                                    if (vfx_obj >= 0x00FF0000u && vfx_obj < 0x00FFFFC0u &&
                                        bus.read16(vfx_obj + 0x24u) == 0x0034u) {
                                        bus.write16(vfx_obj + 0x04u, 0x0002u);
                                        bus.write16(vfx_obj + 0x4Eu, 0x0001u);
                                        bus.write16(vfx_obj + 0x50u, 0x000Eu);
                                    }
                                    runner.restore_cpu(saved_cpu);
                                }
                            }
                            roll_sys.pre_frame(bus);
                            const u8 cb_mask = combo_breaker_sys.pre_frame(bus);
                            if (cb_mask != 0u) {
                                if (audio_active && !is_resim) audio_sys.trigger_parry_sfx(1u);
                                for (int p = 0; p < 2; ++p) {
                                    if ((cb_mask & (1u << p)) == 0u) continue;
                                    const auto saved_cpu = runner.capture_cpu();
                                    const u32 fbase = (p == 0) ? 0x00FF4000u : 0x00FF4400u;
                                    runner.ctx().a[5] = 0x00FF8000u;
                                    runner.ctx().a[6] = fbase;
                                    runner.ctx().d[0] = 0u;
                                    runner.ctx().d[1] = bus.read16(fbase + 0x0Cu);
                                    runner.ctx().d[2] = bus.read16(fbase + 0x10u);
                                    runner.call_subroutine(0x0006B7F2u, 20000u);
                                    runner.restore_cpu(saved_cpu);
                                }
                            }
                            training_sys.pre_frame(bus);
                            if (patch_sys.any_active()) {
                                patch_sys.apply_pre_frame(bus);
                            }
                            if (patch_sys.any_watch_active()) {
                                runner.interpreter().set_write_watch(
                                    [](void* user, u32 pc, u32 addr, u8 width, u32 val) noexcept {
                                        static_cast<hal::PatchSystem*>(user)->notify_interpreter_write(pc, addr, width, val);
                                    },
                                    &patch_sys);
                            } else {
                                runner.interpreter().set_write_watch(nullptr, nullptr);
                            }
                            if (rt_cfg.free_play) bus.write8(0xFF5460u, 1u);
                            if (bus.read8(0xFFFCFCu) >= 3u) bus.write8(0xFFFCFCu, 2u);
                            if (bus.read8(0xFFFCFFu) != 0u) bus.write8(0xFFFCFFu, 0u);
                            const bool stage_in_game = (bus.read8(0x00FF5100u) == 1u);
                            const u16 stage_pre_mode = bus.read16(0x00FF5104u);
                            auto is_apocalypse_match = [&]() noexcept -> bool {
                                return bus.read16(0x00FF4052u) == 0x0010u ||
                                       bus.read16(0x00FF4452u) == 0x0010u ||
                                       bus.read16(0x00FF4852u) == 0x0010u ||
                                       bus.read16(0x00FF4C52u) == 0x0010u;
                            };
                            if (stage_in_game && rt_cfg.stage_select >= 0 && rt_cfg.stage_select <= 10 &&
                                stage_pre_mode != 0x0008u && !is_apocalypse_match()) {
                                bus.write8(0x00FF5113u, static_cast<u8>(rt_cfg.stage_select));
                            }
                            runner.step_frame();
                            if (stage_in_game && rt_cfg.stage_select >= 0 && rt_cfg.stage_select <= 10 &&
                                stage_pre_mode != 0x0008u && !is_apocalypse_match()) {
                                bus.write8(0x00FF5113u, static_cast<u8>(rt_cfg.stage_select));
                            }
                            if (runner.ctx().mvc2_team_hyper_p2_mask != 0u) {
                                runner.ctx().run_mvc2_partner2_pass(false);
                            }
                            const u8 parry_chain = parry_sys.post_frame(bus);
                            if (parry_chain > 0u) {
                                if (audio_active && !is_resim) audio_sys.trigger_parry_sfx(parry_chain);
                                const u8 pmask = parry_sys.last_triggered_mask();
                                for (int p = 0; p < 2; ++p) {
                                    if ((pmask & (1u << p)) == 0u) continue;
                                    const auto saved_cpu = runner.capture_cpu();
                                    const u32 fbase = (p == 0) ? 0x00FF4000u : 0x00FF4400u;
                                    runner.ctx().a[5] = 0x00FF8000u;
                                    runner.ctx().a[6] = fbase;
                                    runner.ctx().d[0] = 0u;
                                    runner.ctx().d[1] = bus.read16(fbase + 0x0Cu);
                                    runner.ctx().d[2] = bus.read16(fbase + 0x10u);
                                    runner.call_subroutine(0x0006B7F2u, 20000u);
                                    runner.restore_cpu(saved_cpu);
                                }
                            }
                            secret_roster.post_frame(bus);
                            custom_palette.post_frame(bus);
                            training_sys.post_frame(bus);
                            air_dash_sys.post_frame(bus);
                            roll_sys.post_frame(bus);
                            combo_breaker_sys.post_frame(bus);
                            mvc2_team.post_frame(bus);
                            if (patch_sys.any_watch_active()) {
                                patch_sys.sample_watches_post_frame(frame + 1u, bus);
                            }
                            if (audio_active) audio_sys.step_frame();
                            return std::pair<u8, u8>{parry_chain, cb_mask};
                        };

                        u8 parry_chain = 0u;
                        u8 cb_mask = 0u;
                        bool stepped_frame = false;

                        if (replay_player.is_active()) {
                            const int steps = replay_player.compute_steps_for_tick();
                            const net::FrameInput live_fi{raw_p1, raw_p2};
                            for (int s = 0; s < steps; ++s) {
                                const auto fi_opt = replay_player.next_frame_input(live_fi);
                                if (!fi_opt.has_value()) {
                                    if (audio_active) audio_sys.set_sdl_paused(true);
                                    break;
                                }
                                net::unpack_frame_input(*fi_opt, bus.input());
                                const bool fast_skip = (s + 1 < steps);
                                const auto [pc, cbm] = run_one_deterministic_frame(fast_skip);
                                if (!fast_skip) { parry_chain = pc; cb_mask = cbm; }
                                ++frame;
                                stepped_frame = true;
                                if ((replay_player.current_frame() % net::ReplayPlayer::kKeyframeInterval) == 0u) {
                                    replay_player.maybe_capture_keyframe(capture_state_now(frame));
                                }
                            }
                        } else if (spec_receiver.is_active()) {
                            const int steps = spec_receiver.compute_steps_for_tick();
                            for (int s = 0; s < steps; ++s) {
                                const auto fi_opt = spec_receiver.pop_next_input();
                                if (!fi_opt.has_value()) break;
                                net::unpack_frame_input(*fi_opt, bus.input());
                                const bool fast_skip = (s + 1 < steps);
                                const auto [pc, cbm] = run_one_deterministic_frame(fast_skip);
                                if (!fast_skip) { parry_chain = pc; cb_mask = cbm; }
                                ++frame;
                                stepped_frame = true;
                            }
                            if (stepped_frame) {
                                u32 p1_hp = 0u, p2_hp = 0u;
                                if (mvc2_team.is_3v3()) {
                                    for (const auto& m : mvc2_team.team(0).members) p1_hp += m.green_hp;
                                    for (const auto& m : mvc2_team.team(1).members) p2_hp += m.green_hp;
                                } else {
                                    p1_hp = static_cast<u32>(bus.read16(0x00FF4000u + 0x0210u)) +
                                            static_cast<u32>(bus.read16(0x00FF4800u + 0x0210u));
                                    p2_hp = static_cast<u32>(bus.read16(0x00FF4400u + 0x0210u)) +
                                            static_cast<u32>(bus.read16(0x00FF4C00u + 0x0210u));
                                }
                                online_ui.update_match_score(
                                    bus.read8(0x00FF5100u) == 1u,
                                    bus.read16(0x00FF5104u),
                                    bus.read8(0x00FF5101u),
                                    bus.read8(0x00FF5000u),
                                    p1_hp, p2_hp);
                            }
                        } else if (netplay_sess.is_active()) {
                            const auto step_cb = [&](net::FrameInput fi, bool is_resim) {
                                net::unpack_frame_input(fi, bus.input());
                                if (!is_resim && replay_rec.is_recording()) {
                                    replay_rec.record_frame(fi);
                                }
                                if (!is_resim && spec_broadcaster.has_spectators()) {
                                    spec_broadcaster.on_confirmed_frame(static_cast<u32>(frame), fi, lobby_client, now_ms);
                                }
                                const auto [pc, cbm] = run_one_deterministic_frame(is_resim);
                                if (!is_resim) { parry_chain = pc; cb_mask = cbm; }
                            };
                            const auto save_cb = [&](u64 f) -> net::FullMachineState {
                                return capture_state_now(f);
                            };
                            const auto load_cb = [&](const net::FullMachineState& st) -> bool {
                                return net::restore_full_state(
                                    st, bus, runner, audio_active ? &audio_sys : nullptr,
                                    &secret_roster, &parry_sys, &training_sys, &mvc2_team,
                                    &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette);
                            };
                            stepped_frame = netplay_sess.advance_frame(now_ms, raw_p1, step_cb, save_cb, load_cb);
                            if (stepped_frame && netplay_sess.stats().state == net::NetplayState::Running) {
                                u32 p1_hp = 0u;
                                u32 p2_hp = 0u;
                                if (mvc2_team.is_3v3()) {
                                    for (const auto& m : mvc2_team.team(0).members) p1_hp += m.green_hp;
                                    for (const auto& m : mvc2_team.team(1).members) p2_hp += m.green_hp;
                                } else {
                                    p1_hp = static_cast<u32>(bus.read16(0x00FF4000u + 0x0210u)) +
                                            static_cast<u32>(bus.read16(0x00FF4800u + 0x0210u));
                                    p2_hp = static_cast<u32>(bus.read16(0x00FF4400u + 0x0210u)) +
                                            static_cast<u32>(bus.read16(0x00FF4C00u + 0x0210u));
                                }
                                online_ui.update_match_score(
                                    bus.read8(0x00FF5100u) == 1u,
                                    bus.read16(0x00FF5104u),
                                    bus.read8(0x00FF5101u),
                                    bus.read8(0x00FF5000u),
                                    p1_hp,
                                    p2_hp);
                            }
                            if (stepped_frame) ++frame;
                        } else {
                            // Auto-record local Arcade/VS battles (Spec 025: keeps last 50 auto replays)
                            if (rt_cfg.auto_replay) {
                                const bool in_battle = (bus.read8(0x00FF5100u) == 1u && bus.read16(0x00FF5104u) == 0x0008u);
                                if (in_battle && !local_battle_was_active) {
                                    const auto snap = capture_state_now(frame);
                                    net::ReplayHeader rh{};
                                    rh.kind = net::ReplayKind::AutoArcade;
                                    rh.rules = make_replay_rules();
                                    rh.p1_nick = player_id.nickname;
                                    rh.p1_country = player_id.country;
                                    rh.p2_nick = "CPU";
                                    rh.p2_country = "XX";
                                    replay_rec.start(rh, &snap);
                                } else if (!in_battle && local_battle_was_active) {
                                    flush_active_replay_rec();
                                }
                                local_battle_was_active = in_battle;
                                if (replay_rec.is_recording()) {
                                    replay_rec.record_frame(net::FrameInput{raw_p1, raw_p2});
                                }
                            } else if (replay_rec.is_recording()) {
                                flush_active_replay_rec();
                                local_battle_was_active = false;
                            }
                            const auto [pc, cbm] = run_one_deterministic_frame(false);
                            parry_chain = pc;
                            cb_mask = cbm;
                            stepped_frame = true;
                            ++frame;
                        }

                        {
                            const double frame_ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - t_step0).count();
                            debug::HalFrameEvents hev{};
                            hev.parry_mask         = (parry_chain > 0u) ? parry_sys.last_triggered_mask() : 0u;
                            hev.combo_breaker_mask = cb_mask;
                            hev.air_dash_mask      = static_cast<u8>(
                                (air_dash_sys.player(0).active_frames > 0u ? 1u : 0u) |
                                (air_dash_sys.player(1).active_frames > 0u ? 2u : 0u));
                            hev.roll_mask          = static_cast<u8>(
                                (roll_sys.player(0).active != 0u ? 1u : 0u) |
                                (roll_sys.player(1).active != 0u ? 2u : 0u));
                            hev.team_hyper_mask    = static_cast<u8>(
                                (mvc2_team.team(0).team_hyper_active != 0u ? 1u : 0u) |
                                (mvc2_team.team(1).team_hyper_active != 0u ? 2u : 0u));
                            hev.assist_mask        = static_cast<u8>(
                                (mvc2_team.team(0).active_assist_index < 3u ? 1u : 0u) |
                                (mvc2_team.team(1).active_assist_index < 3u ? 2u : 0u));
                            hev.team_mode_3v3      = (rt_cfg.team_mode == hal::TeamMode::Mvc2_3v3) ? 1u : 0u;
                            flight_rec.record_frame(frame, bus, runner.ctx().pc, frame_ms, hev);
                        }

                        if (debug::machine_trace().enabled()) {
                            auto& tr = debug::machine_trace();
                            tr.set_frame(static_cast<u64>(frame));
                            if (debug::trace_wants(debug::TraceKind::Input)) {
                                std::array<u64, 8> iv{};
                                iv[0] = raw_p1;
                                iv[1] = net::pack_player_input(bus.input().p1);
                                iv[2] = raw_p2;
                                iv[3] = net::pack_player_input(bus.input().p2);
                                tr.write(debug::make_record(debug::TraceKind::Input, frame, iv));
                            }
                            if (debug::trace_wants(debug::TraceKind::Frame)) {
                                std::array<u64, 8> fv{};
                                fv[0] = raw_p1;
                                fv[1] = raw_p2;
                                fv[2] = 0u; // full CRC only at level 3 (see below)
                                fv[3] = runner.stats().frames_executed;
                                fv[4] = runner.stats().native_calls;
                                fv[5] = runner.stats().fallback_entries;
                                fv[6] = (static_cast<u64>(bus.read16(0xFF5104u)) << 8u) |
                                        bus.read8(0xFF5000u);
                                fv[7] = static_cast<u64>(mvc2_team.mode());
                                if (tr.level() >= 3u) {
                                    fv[2] = net::capture_full_state(frame, bus, runner,
                                        audio_active ? &audio_sys : nullptr, &secret_roster,
                                        &parry_sys, &training_sys, &mvc2_team, &patch_sys, &air_dash_sys, &roll_sys, &combo_breaker_sys, &custom_palette).checksum_crc32;
                                }
                                tr.write(debug::make_record(debug::TraceKind::Frame, frame, fv));
                                tr.flush();
                            }
                        }

                        if (stepped_frame || replay_force_render) {
                            replay_force_render = false;
                            if ((frame % 60u) == 0u) {
                                flush_eeprom_if_dirty(true);
                            }
                            std::array<hal::ObjSuppressRegion, 2> sr_supp{};
                            const std::size_t sr_n = secret_roster.get_suppress_regions(logical_w, sr_supp);
                            std::array<hal::ObjSuppressRegion, 3> supp{};
                            std::size_t nsupp = 0u;
                            for (std::size_t si = 0u; si < sr_n; ++si) supp[nsupp++] = sr_supp[si];
                            if (mvc2_team.is_vs_screen_active(bus)) {
                                supp[nsupp++] = hal::ObjSuppressRegion{-256, -256, logical_w + 256, logical_h + 256, 0xFDu};
                            }
                            renderer.render_frame(bus, gfx_4bpp, logical_w, logical_h, fb,
                                                  std::span<const hal::ObjSuppressRegion>(supp.data(), nsupp));
                            bus.ppu().extract_live_palette(bus.vram(), live_pal);
                            custom_palette.apply_palette_overrides(bus, live_pal);
                            secret_roster.apply_palette_overrides(bus, live_pal);
                            parry_sys.apply_palette_overrides(bus, live_pal);
                            secret_roster.render_native_select_slots(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal);
                            mvc2_team.render_native_3v3_hud(bus, gfx_4bpp, logical_w, logical_h, fb, live_pal, renderer.prio_buffer(), &custom_palette);
                            video.upload_palette(live_pal);
                            video.upload_indexed_frame(fb, logical_w, logical_h);
                        }
                    }
                }

                if (menu.needs_overlay()) {
                    hal::MenuStatusInfo st_info{};
                    st_info.has_savestate = static_cast<bool>(saved_full);
                    st_info.saved_frame = saved_full ? saved_full->frame_number : 0u;
                    st_info.audio_available = audio_active;
                    st_info.native_func_count = dispatch.size();
                    menu.render_rgba(rt_cfg, st_info, overlay_rgba);
                    video.upload_overlay_rgba(overlay_rgba, hal::OverlayMenu::kCanvasWidth, hal::OverlayMenu::kCanvasHeight);
                } else if (secret_roster.needs_overlay() || custom_palette.needs_overlay() ||
                           parry_sys.needs_overlay() ||
                           training_sys.needs_overlay() || mvc2_team.needs_overlay() ||
                           mvc2_team.is_vs_screen_active(bus) ||
                           air_dash_sys.needs_overlay() || roll_sys.needs_overlay() ||
                           combo_breaker_sys.needs_overlay() ||
                           online_ui.needs_render(lobby_client, netplay_sess, &spec_receiver) ||
                           replay_player.is_active() ||
                           patch_sys.any_active() || obj_inspector_on ||
                           tile_viewer_on || pal_viewer_on) {
                    bool cleared = false;
                    if (secret_roster.needs_overlay()) {
                        secret_roster.render_overlay_rgba(bus, logical_w, logical_h, overlay_rgba, true);
                        cleared = true;
                    }
                    if (custom_palette.needs_overlay()) {
                        custom_palette.render_overlay_rgba(bus, logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (mvc2_team.is_vs_screen_active(bus)) {
                        mvc2_team.render_vs_3v3_overlay_rgba(bus, gfx_4bpp, logical_w, logical_h, fb, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (mvc2_team.needs_overlay()) {
                        mvc2_team.render_overlay_rgba(logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (parry_sys.needs_overlay()) {
                        parry_sys.render_overlay_rgba(logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (air_dash_sys.needs_overlay()) {
                        air_dash_sys.render_overlay_rgba(bus, logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (roll_sys.needs_overlay()) {
                        roll_sys.render_overlay_rgba(bus, logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (combo_breaker_sys.needs_overlay()) {
                        combo_breaker_sys.render_overlay_rgba(bus, logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (training_sys.needs_overlay()) {
                        training_sys.render_overlay_rgba(logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (obj_inspector_on) {
                        renderer.render_sprite_inspector_rgba(bus, logical_w, logical_h, overlay_rgba, !cleared, obj_inspector_hl);
                        cleared = true;
                    }
                    if (tile_viewer_on) {
                        hal::PpuRenderer::render_tile_viewer_rgba(
                            gfx_4bpp, live_pal, tile_viewer_base, tile_viewer_pal,
                            logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    } else if (pal_viewer_on) {
                        hal::PpuRenderer::render_palette_viewer_rgba(
                            live_pal, pal_viewer_page, logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (patch_sys.any_active()) {
                        patch_sys.render_badge_rgba(logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    if (online_ui.needs_render(lobby_client, netplay_sess, &spec_receiver)) {
                        online_ui.render_rgba(
                            logical_w, logical_h, net::monotonic_time_ms(),
                            player_id, net_accept_challenges,
                            lobby_client, netplay_sess,
                            overlay_rgba, !cleared, &spec_receiver);
                        cleared = true;
                    }
                    if (replay_player.is_active()) {
                        replay_player.render_overlay_rgba(logical_w, logical_h, overlay_rgba, !cleared);
                        cleared = true;
                    }
                    video.upload_overlay_rgba(overlay_rgba, logical_w, logical_h);
                } else {
                    video.clear_overlay();
                }

                video.present();

                const auto now = std::chrono::steady_clock::now();
                if (now < next_frame) {
                    std::this_thread::sleep_until(next_frame);
                } else if (now - next_frame > std::chrono::milliseconds(50)) {
                    next_frame = now;
                }
            }
            // Print Native C++20 session telemetry & auto-harvest any new seeds discovered while playing!
            {
                const auto& st = runner.stats();
                const u64 total_disp = st.native_calls + st.fallback_entries;
                const double pct = (total_disp > 0)
                    ? (100.0 * static_cast<double>(st.native_calls) / static_cast<double>(total_disp))
                    : 100.0;
                std::printf("[NativeStats] frames=%llu  native_calls=%llu (%.2f%%)  fallbacks=%llu (%llu insns)  new_seeds=%zu\n",
                            static_cast<unsigned long long>(st.frames_executed),
                            static_cast<unsigned long long>(st.native_calls), pct,
                            static_cast<unsigned long long>(st.fallback_entries),
                            static_cast<unsigned long long>(st.fallback_insns),
                            st.new_seeds.size());
                if (!st.new_seeds.empty()) {
                    const fs::path seed_log = assets_dir / "runtime_new_seeds.txt";
                    std::set<u32> merged = st.new_seeds;
                    if (std::ifstream ifs(seed_log); ifs) {
                        std::string line;
                        while (std::getline(ifs, line)) {
                            if (line.empty() || line[0] == '#') continue;
                            try { merged.insert(static_cast<u32>(std::stoul(line, nullptr, 16)) & 0x00FFFFFFu); } catch (...) {}
                        }
                    }
                    if (std::ofstream ofs(seed_log); ofs) {
                        for (u32 addr : merged) {
                            char buf[16]{};
                            std::snprintf(buf, sizeof(buf), "%06X\n", addr);
                            ofs << buf;
                        }
                        std::printf("[NativeStats] Saved %zu harvested seeds -> %s\n",
                                    merged.size(), seed_log.string().c_str());
                    }
                }
            }
            flush_active_replay_rec();
            if (netplay_sess.is_active()) {
                const std::string summary = netplay_sess.stats().format_summary();
                std::printf("[Netplay] %s\n", summary.c_str());
                flight_rec.record_note(frame, "NETPLAY", summary);
            }
            flight_rec.record_note(
                frame, "EXIT",
                "Clean shutdown (frames=" + std::to_string(frame) +
                " stalls=" + std::to_string(flight_rec.stall_count()) +
                " freezes=" + std::to_string(flight_rec.freeze_count()) + ")");
            netplay_sess.stop();
            lobby_client.disconnect();
            flight_rec.flush();
            flush_eeprom_if_dirty(true);
            input_mgr.shutdown();
            audio_sys.shutdown_sdl_audio();
            video.shutdown();
            SDL_Quit();
            return 0;
    }

    video.shutdown();
    SDL_Quit();
    return 0;
}
