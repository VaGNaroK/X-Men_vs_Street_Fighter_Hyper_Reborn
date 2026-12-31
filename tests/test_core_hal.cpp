#include "xmvsf/audio/audio_system.hpp"
#include "xmvsf/audio/qsound_dsp.hpp"
#include "xmvsf/audio/z80_cpu.hpp"
#include "xmvsf/core/cps2_crypt.hpp"
#include "xmvsf/core/cps2_gfx.hpp"
#include "xmvsf/core/rom_manifest.hpp"
#include "xmvsf/debug/flight_recorder.hpp"
#include "xmvsf/hal/air_dash.hpp"
#include "xmvsf/hal/combo_breaker.hpp"
#include "xmvsf/hal/country_flags.hpp"
#include "xmvsf/hal/custom_palette.hpp"
#include "xmvsf/hal/input_manager.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/hal/overlay_menu.hpp"
#include "xmvsf/hal/parry_system.hpp"
#include "xmvsf/hal/patch_system.hpp"
#include "xmvsf/hal/ppu_regs.hpp"
#include "xmvsf/hal/ppu_renderer.hpp"
#include "xmvsf/hal/roll_system.hpp"
#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/hal/training_mode.hpp"
#include "xmvsf/hal/video_gl.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"
#include "xmvsf/m68k/cfg_analyzer.hpp"
#include "xmvsf/m68k/cpu_context.hpp"
#include "xmvsf/m68k/decoder.hpp"
#include "xmvsf/m68k/interpreter.hpp"
#include "xmvsf/m68k/recompiler.hpp"
#include "xmvsf/net/lobby_client.hpp"
#include "xmvsf/net/netplay_session.hpp"
#include "xmvsf/net/online_overlay.hpp"
#include "xmvsf/net/player_identity.hpp"
#include "xmvsf/net/replay.hpp"
#include "xmvsf/net/replay_player.hpp"
#include "xmvsf/net/rollback.hpp"
#include "xmvsf/net/spectator.hpp"
#include "xmvsf/net/udp_transport.hpp"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace xmvsf;

int test_machine_trace();

#define CHECK(cond)                                                                        \
    do {                                                                                   \
        if (!(cond)) {                                                                     \
            std::fprintf(stderr, "TEST FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                                      \
        }                                                                                  \
    } while (0)

namespace {

int test_hashing() {
    const std::string crc_vec = "123456789";
    const u32 crc = core::compute_crc32(std::span<const u8>(
        reinterpret_cast<const u8*>(crc_vec.data()), crc_vec.size()));
    CHECK(crc == 0xCBF43926u);

    const std::string sha_vec = "abc";
    const std::string sha = core::compute_sha1_hex(std::span<const u8>(
        reinterpret_cast<const u8*>(sha_vec.data()), sha_vec.size()));
    CHECK(sha == "a9993e364706816aba3e25717850c26c9cd0d89d");
    return 0;
}

int test_cps2_key_and_feistel() {
    // 1. Dead-board key (all 0xFF) must decode to master_key={0xFFFFFFFF,0xFFFFFFFF}, range=[0xFF0000..0xFFFFFF]
    std::array<u8, 20> dead_key{};
    dead_key.fill(0xFFu);
    const auto dead_info = core::parse_cps2_key(dead_key);
    CHECK(dead_info.master_key[0] == 0xFFFFFFFFu);
    CHECK(dead_info.master_key[1] == 0xFFFFFFFFu);
    CHECK(dead_info.lower_byte == 0xFF0000u);
    CHECK(dead_info.upper_byte == 0xFFFFFFu);

    // Words outside [lower_byte/2..upper_byte/2] must pass through unchanged.
    std::vector<u16> in_words = {0x4E71u, 0x4E75u, 0x203Cu, 0x1234u};
    std::vector<u16> out_words(in_words.size(), 0u);
    core::cps2_decrypt_opcodes(in_words, out_words, dead_info);
    CHECK(out_words == in_words);

    // 2. Non-zero active key must transform words inside [0..upper_byte/2] and preserve words above upper_byte/2
    core::Cps2KeyInfo active{};
    active.master_key = {0x12345678u, 0x9ABCDEF0u};
    active.lower_byte = 0x000000u;
    active.upper_byte = 0x000004u; // word indices 0, 1, 2 decrypted; index 3 untouched
    core::cps2_decrypt_opcodes(in_words, out_words, active);
    CHECK(out_words[0] != in_words[0] || out_words[1] != in_words[1]);
    CHECK(out_words[3] == in_words[3]);

    // Determinism check: repeating with identical key gives bit-identical output
    std::vector<u16> out_words2(in_words.size(), 0u);
    core::cps2_decrypt_opcodes(in_words, out_words2, active);
    CHECK(out_words == out_words2);
    return 0;
}

int test_memory_bus_and_ppu() {
    hal::MemoryBus bus;

    // Dual-view ROM check
    std::vector<u8> data_rom(0x100, 0x00u);
    std::vector<u8> op_rom(0x100, 0x00u);
    write_be32(&data_rom[0x04], 0xAABBCCDDu);
    write_be32(&op_rom[0x04],   0x00000400u);
    bus.load_program_rom(data_rom, op_rom);

    CHECK(bus.read32(0x000004u) == 0xAABBCCDDu);
    CHECK(bus.fetch_opcode32(0x000004u) == 0x00000400u);

    // Work RAM Big-Endian read/write
    bus.write32(0xFF1234u, 0xDEADBEEFu);
    CHECK(bus.read16(0xFF1234u) == 0xDEADu);
    CHECK(bus.read16(0xFF1236u) == 0xBEEFu);
    CHECK(bus.read8(0xFF1235u) == 0xADu);

    // Object RAM double-buffering via 0x8040E0
    bus.write16(0x8040E0u, 0x0000u);
    bus.write16(0x708010u, 0x1122u);
    bus.write16(0x8040E0u, 0x0001u);
    CHECK(bus.read16(0x708010u) == 0x0000u);
    bus.write16(0x708010u, 0x3344u);
    // Mirror check (0x70A010 mirrors 0x708010)
    CHECK(bus.read16(0x70A010u) == 0x3344u);
    bus.write16(0x8040E0u, 0x0000u);
    CHECK(bus.read16(0x708010u) == 0x1122u);

    // CPS-A mirroring (0x800100 <-> 0x804100) and Palette VRAM decoding
    bus.write16(0x80010Au, 0x0100u); // Palette base = 0x10000 in VRAM
    CHECK(bus.read16(0x80410Au) == 0x0100u);
    CHECK(bus.ppu().palette_vram_offset() == 0x10000u);

    // CPS-2 palette brightness check: 0xFF00 (full bright red=255) vs 0x0F00 (1/3 dim red=85)
    bus.write16(0x910000u, 0xFF00u);
    bus.write16(0x910002u, 0x0F00u);
    bus.write16(0x91001Eu, 0xFFFFu); // Index 15 must always decode transparent
    std::array<hal::Rgba8, hal::kCps2PaletteColors> pal{};
    bus.ppu().extract_live_palette(bus.vram(), pal);
    CHECK(pal[0].r == 255 && pal[0].g == 0 && pal[0].b == 0 && pal[0].a == 255);
    CHECK(pal[1].r == 85 && pal[1].g == 0 && pal[1].b == 0 && pal[1].a == 255);
    CHECK(pal[15].a == 0);

    // CPS-B hardware 16x16 multiplier via mirrored 0x804140
    bus.write16(0x804140u, 1000u);
    bus.write16(0x804142u, 2000u);
    const u32 prod = (static_cast<u32>(bus.read16(0x800144u)) << 16) | bus.read16(0x800146u);
    CHECK(prod == 2000000u);

    // CPS-2 2P6B active-low input mapping
    bus.input().p1.right = true;
    bus.input().p1.hk = true;
    bus.input().p2.hk = true;
    CHECK((bus.read16(0x804000u) & 0x0001u) == 0u);
    CHECK((bus.read16(0x804010u) & 0x0004u) == 0u);
    CHECK((bus.read16(0x804020u) & 0x4000u) == 0u);

    // QSound shared RAM odd-byte mapping
    bus.write16(0x618000u, 0x005Au);
    CHECK((bus.read16(0x618000u) & 0x00FFu) == 0x5Au);
    CHECK(bus.read8(0x618001u) == 0x5Au);

    // Deterministic GGPO SaveState roundtrip (addon RAM must be part of the snapshot)
    bus.write8(0x660010u, 0xA5u);
    const auto snap = bus.capture_state(42);
    bus.write32(0xFF1234u, 0x00000000u);
    bus.write16(0x8040E0u, 0x0001u);
    bus.write8(0x660010u, 0x00u);
    CHECK(bus.restore_state(snap));
    CHECK(bus.read32(0xFF1234u) == 0xDEADBEEFu);
    CHECK(bus.read8(0x660010u) == 0xA5u);
    CHECK(bus.active_obj_bank_index() == 0u);

    // Tampered snapshot must be rejected
    auto bad_snap = snap;
    bad_snap.work_ram[0] ^= 0xFFu;
    CHECK(!bus.restore_state(bad_snap));

    return 0;
}

int test_m68k_decoder_and_alu() {
    // 1. Decode real XMVSF Reset Entry & Level 2 V-Blank opcodes
    std::vector<u8> rom(0x600, 0x00u);
    auto put16 = [&](u32 addr, u16 w) { write_be16(&rom[addr], w); };
    // Reset @ 0x00E2: MOVE #$2600, SR ; MOVE.W #$0000, $008040A0.L ; MOVEQ #0, D0 ; RTS
    put16(0x00E2, 0x46FCu); put16(0x00E4, 0x2600u);
    put16(0x00E6, 0x33FCu); put16(0x00E8, 0x0000u); put16(0x00EA, 0x0080u); put16(0x00EC, 0x40A0u);
    put16(0x00EE, 0x7000u);
    put16(0x00F0, 0x4E75u);

    const auto i0 = m68k::decode_m68k(rom, 0x00E2);
    CHECK(i0.mnemonic == m68k::Mnemonic::MOVE_TO_SR && i0.length == 4 && i0.src.imm == 0x2600u);

    const auto i1 = m68k::decode_m68k(rom, 0x00E6);
    CHECK(i1.mnemonic == m68k::Mnemonic::MOVE && i1.size == m68k::OpSize::Word && i1.length == 8);
    CHECK(i1.src.kind == m68k::EaKind::Immediate && i1.src.imm == 0u);
    CHECK(i1.dst.kind == m68k::EaKind::AbsLong && i1.dst.imm == 0x008040A0u);

    const auto i2 = m68k::decode_m68k(rom, 0x00EE);
    CHECK(i2.mnemonic == m68k::Mnemonic::MOVEQ && i2.dst.reg == 0 && i2.src.imm == 0u);

    const auto i3 = m68k::decode_m68k(rom, 0x00F0);
    CHECK(i3.mnemonic == m68k::Mnemonic::RTS && i3.flow == m68k::FlowKind::Return);

    // Level 2 V-Blank @ 0x0538: CLR.B $7A90(A5) ; MOVE.W $7A9A(A5), $008040E0.L ; MOVEM.L ... ; BSR.W $057E ; RTE
    put16(0x0538, 0x422Du); put16(0x053A, 0x7A90u);
    put16(0x053C, 0x33EDu); put16(0x053E, 0x7A9Au); put16(0x0540, 0x0080u); put16(0x0542, 0x40E0u);
    put16(0x0544, 0x48E7u); put16(0x0546, 0xFFFEu);
    put16(0x0548, 0x6100u); put16(0x054A, 0x0034u);
    put16(0x054C, 0x4CDFu); put16(0x054E, 0x7FFFu);
    put16(0x0550, 0x4E73u);

    const auto v0 = m68k::decode_m68k(rom, 0x0538);
    CHECK(v0.mnemonic == m68k::Mnemonic::CLR && v0.size == m68k::OpSize::Byte && v0.dst.reg == 5 && v0.dst.disp == 0x7A90);
    const auto v1 = m68k::decode_m68k(rom, 0x053C);
    CHECK(v1.mnemonic == m68k::Mnemonic::MOVE && v1.dst.imm == 0x008040E0u);
    const auto v2 = m68k::decode_m68k(rom, 0x0544);
    CHECK(v2.mnemonic == m68k::Mnemonic::MOVEM && !v2.movem_mem_to_reg && v2.src.imm == 0xFFFEu);
    const auto v3 = m68k::decode_m68k(rom, 0x0548);
    CHECK(v3.mnemonic == m68k::Mnemonic::BSR && v3.target_addr == 0x00057Eu);
    const auto v4 = m68k::decode_m68k(rom, 0x054C);
    CHECK(v4.mnemonic == m68k::Mnemonic::MOVEM && v4.movem_mem_to_reg && v4.dst.imm == 0x7FFFu);
    const auto v5 = m68k::decode_m68k(rom, 0x0550);
    CHECK(v5.mnemonic == m68k::Mnemonic::RTE && v5.flow == m68k::FlowKind::Return);

    // 2. Exact M68k ALU, CCR, Shift, BCD, and USP/SSP swap tests
    hal::MemoryBus bus;
    m68k::M68kContext ctx;
    ctx.reset(bus);

    // Signed overflow on 8-bit add: 0x7F + 0x01 = 0x80 -> N=1, V=1, Z=0, C=0, X=0
    const u32 r_add = ctx.add_op(0x7Fu, 0x01u, m68k::OpSize::Byte);
    CHECK(r_add == 0x80u && ctx.flag_n() && ctx.flag_v() && !ctx.flag_z() && !ctx.flag_c() && !ctx.flag_x());

    // Unsigned carry + zero: 0xFFFF + 0x0001 = 0x0000 -> C=1, X=1, Z=1, N=0, V=0
    const u32 r_wrap = ctx.add_op(0xFFFFu, 0x0001u, m68k::OpSize::Word);
    CHECK(r_wrap == 0u && ctx.flag_c() && ctx.flag_x() && ctx.flag_z() && !ctx.flag_n() && !ctx.flag_v());

    // ADDX preserves Z=1 when result is 0 (0 + 0 + X=0 -> Z stays 1; 0 + 0 + X=1 -> 1, Z=0)
    ctx.set_flags(false, false, true, false, false);
    CHECK(ctx.addx_op(0u, 0u, m68k::OpSize::Word) == 0u && ctx.flag_z());
    ctx.set_flags(true, false, true, false, false);
    CHECK(ctx.addx_op(0u, 0u, m68k::OpSize::Word) == 1u && !ctx.flag_z());

    // ASL overflow detection: 0x40 << 1 = 0x80 -> V=1, N=1, C=0
    CHECK(ctx.asl_op(0x40u, 1u, m68k::OpSize::Byte) == 0x80u && ctx.flag_v() && ctx.flag_n() && !ctx.flag_c());

    // ABCD: 0x29 + 0x35 = 0x64
    ctx.set_flags(false, false, true, false, false);
    CHECK(ctx.abcd_op(0x29u, 0x35u) == 0x64u && !ctx.flag_c());

    // Supervisor <-> User stack swap
    ctx.ssp = 0x00FF245Cu;
    ctx.a[7] = ctx.ssp;
    ctx.usp = 0x00FF1000u;
    ctx.set_sr(0x0000u); // Drop Supervisor bit -> A7 becomes USP
    CHECK(!ctx.supervisor() && ctx.a[7] == 0x00FF1000u && ctx.ssp == 0x00FF245Cu);
    ctx.set_sr(0x2700u); // Restore Supervisor bit -> A7 becomes SSP
    CHECK(ctx.supervisor() && ctx.a[7] == 0x00FF245Cu && ctx.usp == 0x00FF1000u);

    // A7 byte pre-decrement aligns by 2 on M68k
    const u32 sp_before = ctx.a[7];
    (void)ctx.ea_predec(7, m68k::OpSize::Byte);
    CHECK(ctx.a[7] == sp_before - 2u);

    return 0;
}

int test_eeprom_and_interpreter() {
    // 1. 93C46 EEPROM serial read/write roundtrip via CPS-2 0x804040 & 0x804020
    hal::MemoryBus bus;
    auto pulse = [&](bool cs, bool di) {
        const u16 base = static_cast<u16>((cs ? 0x4000u : 0u) | (di ? 0x1000u : 0u));
        bus.write16(0x804040u, base);
        bus.write16(0x804040u, static_cast<u16>(base | 0x2000u)); // rising CLK edge
        bus.write16(0x804040u, base);
    };
    auto send_bits = [&](u32 val, int nbits) {
        for (int i = nbits - 1; i >= 0; --i) {
            pulse(true, ((val >> i) & 1u) != 0);
        }
    };

    // EWEN: 1 00 110000 (9 bits)
    send_bits(0b100110000u, 9);
    pulse(false, false);

    // WRITE addr 0x05, data 0xCAFE: 1 01 000101 + 16-bit data
    send_bits(0b101000101u, 9);
    send_bits(0xCAFEu, 16);
    pulse(false, false);

    // READ addr 0x05: 1 10 000101 -> clock out 16 bits from bit 0 of 0x804020
    send_bits(0b110000101u, 9);
    u16 readback = 0;
    for (int i = 15; i >= 0; --i) {
        pulse(true, false);
        const bool bit_out = (bus.read16(0x804020u) & 1u) != 0;
        if (bit_out) readback |= static_cast<u16>(1u << i);
    }
    pulse(false, false);
    CHECK(readback == 0xCAFEu);
    CHECK(bus.eeprom().is_dirty());

    // 1b. EEPROM disk persistence roundtrip (atomic save -> reset -> load -> serial readback)
    {
        const std::filesystem::path tmp_nv = "/tmp/xmvsf_test_eeprom.bin";
        std::string eep_err;
        CHECK(bus.eeprom().save_to_file(tmp_nv, eep_err));
        CHECK(!bus.eeprom().is_dirty());
        bus.eeprom().reset();
        CHECK(bus.eeprom().words()[0x05] == 0xFFFFu);
        CHECK(bus.eeprom().load_from_file(tmp_nv, eep_err));
        CHECK(!bus.eeprom().is_dirty());
        CHECK(bus.eeprom().words()[0x05] == 0xCAFEu);
        std::error_code ec;
        std::filesystem::remove(tmp_nv, ec);
    }

    // 2. Interpreter execution & trace discovery on small M68k program
    std::vector<u8> rom(0x200, 0x00u);
    write_be32(&rom[0x00], 0x00FF2000u); // SSP
    write_be32(&rom[0x04], 0x00000100u); // PC
    // 0x0100: MOVEQ #10, D0 (700A) ; BSR.B $0108 (6104) ; MOVE.L D0, $00FF0000.L (23C0 00FF 0000) ; STOP #$2000 (4E72 2000)
    // 0x0108: ADDQ.L #5, D0 (5A80) ; RTS (4E75)
    write_be16(&rom[0x100], 0x700Au);
    write_be16(&rom[0x102], 0x6108u); // BSR.B -> pc_base(0x104) + 8 = 0x10C
    write_be16(&rom[0x104], 0x23C0u);
    write_be32(&rom[0x106], 0x00FF0000u);
    write_be16(&rom[0x10A], 0x4E72u);
    // Shift sub to 0x10C: wait STOP is 4 bytes (0x10A..0x10D), put sub at 0x110!
    write_be16(&rom[0x102], 0x610Cu); // 0x104 + 0x0C = 0x110
    write_be16(&rom[0x10C], 0x2000u);
    write_be16(&rom[0x110], 0x5A80u); // ADDQ.L #5, D0
    write_be16(&rom[0x112], 0x4E75u); // RTS

    bus.reset();
    bus.load_program_rom(rom, rom);
    m68k::M68kContext ctx;
    ctx.reset(bus);
    m68k::M68kInterpreter interp(ctx, rom);
    m68k::TraceCollector trace;

    interp.run_cycles(500u, &trace);
    CHECK(ctx.stopped);
    CHECK(ctx.d[0] == 15u);
    CHECK(bus.read32(0x00FF0000u) == 15u);
    CHECK(trace.discovered_functions.count(0x000110u) == 1u);
    CHECK(trace.unknown_insns == 0u);

    // 3. PPU Renderer smoke test: render 16x16 sprites into indexed framebuffer & verify CPS-2 coords/priority
    bus.reset();
    std::vector<u8> dummy_gfx(256, 0x33u); // Tile 0 filled with color index 3 (non-transparent)
    // Entry 0 (earlier in OBJ RAM): prio=4, pal=2 at visible (0, 0)
    bus.write16(0x708000u, 0x8000u); // x = 0, prio = 4
    bus.write16(0x708002u, 0x0000u); // y = 0 (maps to raster y=16 -> screen y=0)
    bus.write16(0x708004u, 0x0000u); // code = 0
    bus.write16(0x708006u, 0x0002u); // pal = 2, 1x1
    // Entry 1 (later in OBJ RAM): prio=2, pal=1 at same visible (0, 0) — must win sprite-vs-sprite overlap!
    bus.write16(0x708008u, 0x4000u); // x = 0, prio = 2
    bus.write16(0x70800Au, 0x0000u); // y = 0
    bus.write16(0x70800Cu, 0x0000u); // code = 0
    bus.write16(0x70800Eu, 0x0001u); // pal = 1, 1x1
    // Sentinel (yw >= 0x8000 terminates list)
    bus.write16(0x708010u, 0x0000u);
    bus.write16(0x708012u, 0x8000u);
    bus.write16(0x708014u, 0x0000u);
    bus.write16(0x708016u, 0x0000u);

    hal::PpuRenderer ppu_rend;
    std::vector<u16> fb;
    const auto pstats = ppu_rend.render_frame(bus, dummy_gfx, 384, 224, fb);
    CHECK(pstats.sprites_drawn == 1u);
    CHECK(pstats.sprite_pixels == 256u);
    CHECK(fb[0] == 0x0103u); // Entry 1 (pal=1) occluded Entry 0 (pal=2) despite lower spr_prio!
    CHECK(fb[16] == 0x000Fu); // transparent outside 16x16 sprite

    // 4. Widescreen widths expand symmetrically around raster X=256 (BUG-07/RF-04).
    //    The sprite (raster x=64) moves right by the origin shift: 384->0, 480->48, 512->64.
    for (const int w : {480, 512}) {
        std::vector<u16> wfb;
        const auto ws = ppu_rend.render_frame(bus, dummy_gfx, w, 224, wfb);
        CHECK(wfb.size() == static_cast<std::size_t>(w) * 224u);
        const int sx = 64 - (256 - w / 2);
        CHECK(ws.sprites_drawn == 1u);
        CHECK(ws.sprite_pixels == 256u);
        CHECK(wfb[static_cast<std::size_t>(sx)] == 0x0103u);
        if (sx > 0) CHECK(wfb[0] == 0x000Fu); // left of the sprite stays backdrop
    }

    // 5. CPS-2 hardware OBJ vs Scroll tie-breaker (Jungle stage water ripples):
    //    Scroll(p) occludes OBJ(p), while OBJ(p+1) renders in front of Scroll(p).
    bus.reset();
    std::vector<u8> tile_gfx(0x800200u, 0xFFu); // Transparent by default
    std::fill(tile_gfx.begin(), tile_gfx.begin() + 256, static_cast<u8>(0x33u));             // OBJ tile 0 = color 3
    std::fill(tile_gfx.begin() + 0x800000u, tile_gfx.begin() + 0x800100u, static_cast<u8>(0x33u)); // Scroll2 tile 0 = color 3
    // Configure Scroll 2 at VRAM base 0x0000 with prio=5 (prio_ctrl=0x3510, layer_ctrl enables Scroll 2)
    bus.write16(0x800104u, 0x0000u); // Scroll 2 VRAM base = 0x0000
    bus.write16(0x800110u, 0x0000u); // Scroll 2 X = 0
    bus.write16(0x800112u, 0x0000u); // Scroll 2 Y = 0
    bus.write16(0x800166u, 0x0084u); // CPS-B layer_control: enable Scroll 2 (bit 2) in slot 0 (lid=2)
    bus.write16(0x400004u, 0x3510u); // OBJ_OUT prio_ctrl: SC1=1, SC2=5, SC3=3
    // Fill Scroll 2 tilemap entries covering (0..31, 0..15) at raster (64..95, 16..31) -> tile_col=4..5, tile_row=1
    for (u32 tc : {4u, 5u}) {
        const u32 tidx = 1u + (tc << 4); // scroll2_tile_index(tc, 1)
        bus.write16(0x900000u + tidx * 4u, 0x0000u);      // code = 0 (non-transparent color 3)
        bus.write16(0x900000u + tidx * 4u + 2u, 0x0001u); // pal = 1 (Scroll 2 page 2 -> 0x41)
    }
    // Entry 0: OBJ with spr_prio=5 (equal to Scroll 2 prio=5) at (0, 0) -> MUST be occluded by Scroll 2!
    bus.write16(0x708000u, 0xA000u); // x = 0, prio = 5
    bus.write16(0x708002u, 0x0000u); // y = 0
    bus.write16(0x708004u, 0x0000u); // code = 0
    bus.write16(0x708006u, 0x0002u); // pal = 2
    // Entry 1: OBJ with spr_prio=6 (higher than Scroll 2 prio=5) at (16, 0) -> MUST render in front!
    bus.write16(0x708008u, 0xC010u); // x = 16, prio = 6
    bus.write16(0x70800Au, 0x0000u); // y = 0
    bus.write16(0x70800Cu, 0x0000u); // code = 0
    bus.write16(0x70800Eu, 0x0003u); // pal = 3
    // Sentinel
    bus.write16(0x708012u, 0x8000u);
    std::vector<u16> pfb;
    (void)ppu_rend.render_frame(bus, tile_gfx, 384, 224, pfb);
    CHECK(pfb[0] == 0x4103u);  // Scroll 2 (prio=5) occluded OBJ (prio=5)!
    CHECK(pfb[16] == 0x0303u); // OBJ (prio=6) rendered in front of Scroll 2 (prio=5)!
    return 0;
}

int test_z80_and_qsound_dsp() {
    // 1. Z80 CPU smoke test: runs real CPS-2 Z80 boot preamble (DI; IM 1; LD SP,$FFFF; LD A,$77; LD ($CFFF),A; HALT)
    std::array<u8, 65536> zmem{};
    const u8 prog[] = {0xF3, 0xED, 0x56, 0x31, 0xFF, 0xFF, 0x3E, 0x77, 0x32, 0xFF, 0xCF, 0x76};
    std::copy(std::begin(prog), std::end(prog), zmem.begin());

    audio::Z80Cpu z80;
    z80.reset();
    z80.mem_read = [&](u16 addr) { return zmem[addr]; };
    z80.mem_write = [&](u16 addr, u8 v) { zmem[addr] = v; };

    for (int i = 0; i < 10 && !z80.halted; ++i) {
        z80.step();
    }
    CHECK(z80.halted);
    CHECK(z80.im == 1u);
    CHECK(z80.sp == 0xFFFFu);
    CHECK(zmem[0xCFFFu] == 0x77u);

    // 2. QSound DSP 16-channel synthesis test (verifies (ch+1)%16 bank quirk + stereo output)
    audio::QSoundDsp dsp;
    dsp.reset();
    std::vector<u8> pcm(0x20000u, 0x40u); // +64 positive DC wave in bank 0 & bank 1
    dsp.load_sample_rom(pcm);

    auto qwrite = [&](u8 reg, u16 val) {
        dsp.write_port(0, static_cast<u8>(val >> 8));
        dsp.write_port(1, static_cast<u8>(val & 0xFFu));
        dsp.write_port(2, reg);
    };
    // Configure channel 0: bank is written via reg ((15<<3)+0) = 0x78!
    qwrite(0x78u, 0x8000u); // ch 0 bank = 0
    qwrite(0x01u, 0x0000u); // ch 0 addr = 0
    qwrite(0x02u, 0x1000u); // ch 0 rate = 1.0 (4.12 fixed point)
    qwrite(0x04u, 0x0100u); // ch 0 loop_len = 256
    qwrite(0x05u, 0x0200u); // ch 0 end_addr = 512
    qwrite(0x06u, 0x4000u); // ch 0 volume
    qwrite(0x80u, 0x0120u); // ch 0 center pan

    std::vector<i16> stereo;
    dsp.render_stereo_48k(256u, stereo);
    CHECK(stereo.size() == 512u);
    CHECK(dsp.stats().active_voices_peak >= 1u);
    CHECK(dsp.stats().peak_abs_sample > 1000);

    // 3. Upper-half QSound bank regression test (addr >= 0x8000 must NOT clamp to 0x7FFF!)
    dsp.reset();
    std::vector<u8> pcm_hi(0x20000u, 0x00u); // Lower half 0x0000..0x7FFF = silence
    // Fill 0x9000..0x9400 with non-zero alternating wave (+64 / -64)
    for (std::size_t i = 0x9000u; i < 0x9400u; ++i) {
        pcm_hi[i] = ((i & 4u) != 0) ? static_cast<u8>(0x40u) : static_cast<u8>(0xC0u);
    }
    dsp.load_sample_rom(pcm_hi);
    qwrite(0x78u, 0x8000u); // ch 0 bank = 0
    qwrite(0x01u, 0x9000u); // ch 0 addr = 0x9000 (signed -28672)
    qwrite(0x02u, 0x1000u); // ch 0 rate = 1.0
    qwrite(0x04u, 0x0200u); // ch 0 loop_len = 512
    qwrite(0x05u, 0x9400u); // ch 0 end_addr = 0x9400 (signed -27648)
    qwrite(0x06u, 0x4000u); // ch 0 volume
    qwrite(0x80u, 0x0120u); // ch 0 center pan
    stereo.clear();
    dsp.render_stereo_48k(256u, stereo);
    CHECK(dsp.stats().high_addr_writes >= 1u);
    CHECK(dsp.stats().peak_abs_sample > 1000);
    return 0;
}

int test_rollback_manager() {
    // 1. Input packing/unpacking roundtrip
    hal::InputState inp{};
    inp.p1.right = true; inp.p1.hp = true; inp.p1.coin = true;
    inp.p2.down = true; inp.p2.hk = true; inp.p2.start = true;
    const auto packed = net::pack_frame_input(inp);
    hal::InputState out{};
    net::unpack_frame_input(packed, out);
    CHECK(out.p1.right && out.p1.hp && out.p1.coin && !out.p1.left);
    CHECK(out.p2.down && out.p2.hk && out.p2.start && !out.p2.up);

    // 2. Deterministic RollbackManager resimulation proof on a stateful counter machine
    u32 sim_state = 100u;
    auto step_fn = [&](net::FrameInput fi, bool) {
        sim_state = sim_state * 3u + fi.p1_bits + fi.p2_bits * 7u;
    };
    auto save_fn = [&](u64 frame) {
        net::FullMachineState s{};
        s.frame_number = frame;
        s.cpu.d[0] = sim_state;
        s.checksum_crc32 = net::compute_full_state_crc32(s);
        return s;
    };
    auto load_fn = [&](const net::FullMachineState& s) {
        if (net::compute_full_state_crc32(s) != s.checksum_crc32) return false;
        sim_state = s.cpu.d[0];
        return true;
    };

    // Ground truth for 10 frames (P2 presses bit 5 at frames 3..6)
    u32 truth = 100u;
    for (u64 f = 0; f < 10; ++f) {
        const u16 p1 = static_cast<u16>(f + 1u);
        const u16 p2 = (f >= 3 && f <= 6) ? 0x20u : 0u;
        truth = truth * 3u + p1 + p2 * 7u;
    }

    // Rollback run with 4-frame network delay!
    net::RollbackManager rb(16);
    for (u64 f = 0; f < 10; ++f) {
        rb.advance_local_frame(static_cast<u16>(f + 1u), step_fn, save_fn);
        if (f >= 4) {
            const u64 rf = f - 4;
            const u16 rp2 = (rf >= 3 && rf <= 6) ? 0x20u : 0u;
            rb.receive_remote_input(rf, rp2, step_fn, save_fn, load_fn);
        }
    }
    for (u64 rf = 6; rf < 10; ++rf) {
        const u16 rp2 = (rf >= 3 && rf <= 6) ? 0x20u : 0u;
        rb.receive_remote_input(rf, rp2, step_fn, save_fn, load_fn);
    }

    CHECK(rb.stats().rollbacks_triggered >= 1u);
    CHECK(sim_state == truth);
    return 0;
}

int test_gamepad_and_2p_input() {
    // 1. SOCD cleaner: opposite directions neutralize, diagonals preserved
    hal::PlayerInput socd{};
    socd.left = true;
    socd.right = true;
    socd.down = true;
    hal::sanitize_socd(socd);
    CHECK(!socd.left && !socd.right && socd.down && !socd.up);

    socd.up = true;
    hal::sanitize_socd(socd);
    CHECK(!socd.up && !socd.down);

    // 2. Standard 6-button Capcom layout + analog deadzone + 3P/3K macros
    hal::GamepadSnapshot pad1{};
    pad1.connected = true;
    pad1.axis_lx = 22000;     // Right (> deadzone 10000)
    pad1.axis_ly = -5000;     // Within deadzone -> ignored
    pad1.btn_x = true;        // LP
    pad1.trigger_r = 16000;   // HK (> threshold 8000)
    pad1.btn_start = true;
    hal::PlayerInput p1{};
    hal::merge_gamepad_into_player(pad1, p1);
    CHECK(p1.right && !p1.up && !p1.down && !p1.left);
    CHECK(p1.lp && !p1.mp && !p1.hp && !p1.lk && !p1.mk && p1.hk && p1.start && !p1.coin);

    // 3P (LB) and 3K (LT) Hyper Combo / Tag macros
    hal::GamepadSnapshot pad2{};
    pad2.connected = true;
    pad2.dpad_down = true;
    pad2.dpad_left = true;
    pad2.btn_lb = true;       // 3P macro -> LP+MP+HP
    pad2.trigger_l = 20000;   // 3K macro -> LK+MK+HK
    pad2.btn_back = true;     // Coin
    hal::PlayerInput p2{};
    hal::merge_gamepad_into_player(pad2, p2);
    CHECK(p2.down && p2.left && p2.lp && p2.mp && p2.hp && p2.lk && p2.mk && p2.hk && p2.coin);

    // 3. Full CPS-2 2P6B hardware port verification (IN0=0x804000, IN1=0x804010, IN2=0x804020)
    hal::MemoryBus bus;
    bus.input().p1 = p1;
    bus.input().p2 = p2;
    bus.input().p2.start = true;
    bus.input().test = true;
    bus.input().service = true;

    const u16 in0 = bus.read16(0x804000u);
    const u16 in1 = bus.read16(0x804010u);
    const u16 in2 = bus.read16(0x804020u);

    // P1: right(0x0001), lp(0x0010), hk(IN1 0x0004), start(IN2 0x0100)
    CHECK((in0 & 0x0001u) == 0u && (in0 & 0x0010u) == 0u);
    CHECK((in1 & 0x0004u) == 0u);
    CHECK((in2 & 0x0100u) == 0u);

    // P2: left(0x0200), down(0x0400), lp/mp/hp(0x7000), lk/mk(IN1 0x0030), start(0x0200), coin(0x2000), hk(0x4000)
    // System (low byte 0x804021): test(0x0002), service(0x0004)
    CHECK((in0 & 0x7600u) == 0u);
    CHECK((in1 & 0x0030u) == 0u);
    CHECK((in2 & 0x6206u) == 0u);

    // 4. Display aspect-ratio viewport calculations (1080p fullscreen + windowed resize)
    const auto vp_4x3 = hal::compute_display_viewport(1920, 1080, 384, 224, hal::AspectMode::Arcade4x3);
    CHECK(vp_4x3.w == 1440 && vp_4x3.h == 1080 && vp_4x3.x == 240 && vp_4x3.y == 0);

    const auto vp_nat = hal::compute_display_viewport(1920, 1080, 384, 224, hal::AspectMode::Native);
    CHECK(vp_nat.h == 1080 && vp_nat.w == 1851 && vp_nat.x == 34 && vp_nat.y == 0);

    const auto vp_str = hal::compute_display_viewport(1920, 1080, 384, 224, hal::AspectMode::Stretch);
    CHECK(vp_str.w == 1920 && vp_str.h == 1080 && vp_str.x == 0 && vp_str.y == 0);

    // Widescreen 480x224 in Arcade4x3 scales proportionally to 5:3 (1800x1080 on 1080p!)
    const auto vp_wide = hal::compute_display_viewport(1920, 1080, 480, 224, hal::AspectMode::Arcade4x3);
    CHECK(vp_wide.w == 1800 && vp_wide.h == 1080 && vp_wide.x == 60 && vp_wide.y == 0);

    // 4b. OpenGL version string parsing (rejects Windows GDI Generic 1.1.0, accepts 3.0/3.1/3.3+)
    {
        int maj = 0, min = 0;
        CHECK(hal::parse_gl_version_string("1.1.0", maj, min) && maj == 1 && min == 1);
        CHECK(hal::parse_gl_version_string("3.1.0 - Build 9.17.10.4229", maj, min) && maj == 3 && min == 1);
        CHECK(hal::parse_gl_version_string("3.3.0 Core", maj, min) && maj == 3 && min == 3);
        CHECK(hal::parse_gl_version_string("4.6.0 NVIDIA 550.0", maj, min) && maj == 4 && min == 6);
        CHECK(!hal::parse_gl_version_string(nullptr, maj, min));
        CHECK(!hal::parse_gl_version_string("", maj, min));
        CHECK(!hal::parse_gl_version_string("invalid", maj, min));
    }

    // 5. Hold-Start 3s Pause Menu trigger, navigation, RGBA rendering, and INI config persistence
    hal::OverlayMenu menu;
    CHECK(!menu.is_open() && !menu.needs_overlay());
    for (int f = 1; f < hal::OverlayMenu::kHoldTriggerFrames; ++f) {
        CHECK(!menu.update_gameplay_hold(true));
        if (f >= hal::OverlayMenu::kHoldShowBarFrames) {
            CHECK(menu.needs_overlay());
        }
    }
    CHECK(menu.update_gameplay_hold(true)); // Exact 180th frame (3.0s) opens the Pause Menu!
    CHECK(menu.is_open());

    // Release Start, press Down -> Right on item 1 (Language: English -> Portuguese),
    // then Down -> Right on item 2 (Video Filter: Nearest -> Bilinear)
    hal::RuntimeConfig cfg{};
    hal::InputState mi{};
    CHECK(menu.update_menu_input(mi, false, false, cfg) == hal::MenuAction::None);
    mi.p1.down = true;
    CHECK(menu.update_menu_input(mi, false, false, cfg) == hal::MenuAction::None);
    CHECK(menu.selected_index() == 1);
    mi.p1.down = false;
    mi.p1.right = true;
    CHECK(menu.update_menu_input(mi, false, false, cfg) == hal::MenuAction::SettingsChanged);
    CHECK(cfg.language == hal::UiLanguage::Portuguese);
    mi.p1.right = false;
    mi.p1.down = true;
    CHECK(menu.update_menu_input(mi, false, false, cfg) == hal::MenuAction::None);
    CHECK(menu.selected_index() == 2);
    mi.p1.down = false;
    mi.p1.right = true;
    CHECK(menu.update_menu_input(mi, false, false, cfg) == hal::MenuAction::SettingsChanged);
    CHECK(cfg.filter_mode == hal::FilterMode::Bilinear);

    // Render RGBA8 overlay canvas in all 6 supported languages
    std::vector<u8> rgba;
    hal::MenuStatusInfo st{};
    st.audio_available = true;
    for (int l = 0; l < hal::kUiLanguageCount; ++l) {
        hal::RuntimeConfig lcfg = cfg;
        lcfg.language = static_cast<hal::UiLanguage>(l);
        menu.render_rgba(lcfg, st, rgba);
        CHECK(rgba.size() == static_cast<std::size_t>(hal::OverlayMenu::kCanvasWidth * hal::OverlayMenu::kCanvasHeight * 4));
        CHECK(rgba[3] > 0u); // Non-transparent backdrop
    }

    // Config INI save -> load roundtrip (including language=pt and custom keyboard bindings)
    cfg.crt_mode = hal::CrtMode::CrtCabinet;
    cfg.aspect_mode = hal::AspectMode::Arcade4x3;
    cfg.widescreen = true;
    cfg.free_play = true;
    cfg.audio_muted = true;
    cfg.secret_roster = false;
    cfg.secret_boost = false;
    cfg.parry_mode = hal::ParryMode::Easy;
    cfg.key_maps[0].bind_with_swap(hal::KeyAction::Lp, 29); // Z (scancode 29)
    cfg.key_maps[0].bind_with_swap(hal::KeyAction::Mp, 27); // X (scancode 27)
    cfg.key_maps[1].bind_with_swap(hal::KeyAction::Up, 12); // I (scancode 12)
    CHECK(hal::key_scancode_name(29) == "Z");
    CHECK(hal::parse_key_scancode("Z", 0) == 29);
    CHECK(hal::parse_key_scancode("KP4", 0) == 92);
    CHECK(hal::parse_key_scancode("LSHIFT", 0) == 225);
    const std::filesystem::path tmp_ini = "/tmp/xmvsf_test_cfg.ini";
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.language == hal::UiLanguage::Portuguese);
    CHECK(loaded.filter_mode == hal::FilterMode::Bilinear);
    CHECK(loaded.crt_mode == hal::CrtMode::CrtCabinet);
    CHECK(loaded.aspect_mode == hal::AspectMode::Arcade4x3);
    CHECK(loaded.widescreen && loaded.free_play && loaded.audio_muted && !loaded.fullscreen);
    CHECK(!loaded.secret_roster && !loaded.secret_boost && loaded.parry_mode == hal::ParryMode::Easy);
    CHECK(loaded.key_maps[0].get(hal::KeyAction::Lp) == 29);
    CHECK(loaded.key_maps[0].get(hal::KeyAction::Mp) == 27);
    CHECK(loaded.key_maps[1].get(hal::KeyAction::Up) == 12);
    std::error_code ec;
    std::filesystem::remove(tmp_ini, ec);

    // Interactive Keyboard Remapping via OverlayMenu (defaulting to Keyboard when no gamepad is present)
    {
        hal::OverlayMenu kmenu;
        kmenu.set_default_controls_keyboard(true);
        kmenu.open();
        hal::InputState neutral{};
        (void)kmenu.update_menu_input(neutral, false, false, cfg); // Release initial open() latch
        // Navigate down 9 times to item 9 (Button Config)
        for (int i = 0; i < 9; ++i) {
            hal::InputState dn{};
            dn.p1.down = true;
            (void)kmenu.update_menu_input(dn, false, false, cfg);
            (void)kmenu.update_menu_input(neutral, false, false, cfg);
        }
        // Enter Controls submenu (opens directly on P1 KEYBOARD)
        (void)kmenu.update_menu_input(neutral, true, false, cfg);
        (void)kmenu.update_menu_input(neutral, false, false, cfg);
        CHECK(kmenu.is_in_button_config());
        // Move down 2 rows (past Row 0=Player and Row 1=Device to Row 2=KeyAction::Up) and press confirm
        hal::InputState dn{};
        dn.p1.down = true;
        for (int s = 0; s < 2; ++s) {
            (void)kmenu.update_menu_input(dn, false, false, cfg);
            (void)kmenu.update_menu_input(neutral, false, false, cfg);
        }
        (void)kmenu.update_menu_input(neutral, true, false, cfg);
        CHECK(kmenu.is_capturing_key());
        // Press scancode 82 (UP arrow, previously P2's Up) -> binds P1 Up=82 and unbinds P2 Up (zero P1/P2 collision!)
        cfg.key_maps[1].set(hal::KeyAction::Up, 82);
        const auto act = kmenu.update_menu_input(neutral, false, false, cfg, hal::PadControl::None, 82);
        CHECK(act == hal::MenuAction::SettingsChanged);
        CHECK(!kmenu.is_capturing_key());
        CHECK(cfg.key_maps[0].get(hal::KeyAction::Up) == 82);
        CHECK(cfg.key_maps[1].get(hal::KeyAction::Up) == 0);
    }

    // Per-player auto-switch: P1 has USB Gamepad, P2 has NO USB Gamepad -> switching to P2 auto-selects Keyboard!
    {
        hal::OverlayMenu p2menu;
        p2menu.set_player_gamepads_connected(true, false);
        p2menu.open();
        hal::InputState neutral{};
        (void)p2menu.update_menu_input(neutral, false, false, cfg);
        hal::InputState dn{};
        dn.p1.down = true;
        for (int i = 0; i < 9; ++i) {
            (void)p2menu.update_menu_input(dn, false, false, cfg);
            (void)p2menu.update_menu_input(neutral, false, false, cfg);
        }
        // Enter Controls -> P1 has gamepad, so P1 starts on GAMEPAD
        (void)p2menu.update_menu_input(neutral, true, false, cfg);
        (void)p2menu.update_menu_input(neutral, false, false, cfg);
        CHECK(p2menu.is_in_button_config());
        // Toggle Row 0 (Player) to P2 -> P2 has no gamepad, so it auto-switches to KEYBOARD!
        (void)p2menu.update_menu_input(neutral, true, false, cfg);
        (void)p2menu.update_menu_input(neutral, false, false, cfg);
        CHECK(p2menu.button_config_player() == 1);
        for (int s = 0; s < 2; ++s) {
            (void)p2menu.update_menu_input(dn, false, false, cfg);
            (void)p2menu.update_menu_input(neutral, false, false, cfg);
        }
        (void)p2menu.update_menu_input(neutral, true, false, cfg);
        CHECK(p2menu.is_capturing_key()); // Immediately capturing P2 Keyboard!
    }
    return 0;
}

int test_secret_roster() {
    hal::MemoryBus bus;
    hal::SecretRoster sr;
    sr.set_enabled(true);
    sr.set_boost_enabled(true);

    // 1. Simulate Character Select Screen with P1 highlighting Akuma (0x1E)
    bus.write16(0xFF5104u, 0x0004u); // Char Select mode
    bus.write16(0xFF5144u, 0x0002u); // Active select sub-phase
    bus.write16(0xFF5146u, 0x0000u); // Team pick loop
    bus.write8(0xFF5101u, 0x01u);    // P1 joined
    bus.write8(0xFF5150u, 0x00u);    // P1 not finished
    bus.write8(0xFF5183u, 0x00u);    // Picking Char 1
    bus.write16(0xFF5184u, 0x0000u); // state_word = 0
    bus.write16(0xFF4052u, 0x001Eu); // Akuma
    bus.write16(0xFF50B0u, 0x001Eu);
    bus.write16(0xFF518Cu, 0x001Eu);

    // Neutral frame on Akuma -> syncs to 4x5 center-bottom cell (Row 3, Col 2)
    bus.input() = hal::InputState{};
    sr.pre_frame(bus);
    CHECK(sr.is_in_char_select());
    CHECK(sr.cursor_row(0) == 3u && sr.cursor_col(0) == 2u);
    CHECK(sr.hover_slot(0) == hal::SecretSlot::Akuma);
    sr.post_frame(bus);

    // Press UP from Akuma (3,2) -> SHADOW (2,2 = Charlie 0x20 + Shadow mode)
    bus.input().p1.up = true;
    sr.pre_frame(bus);
    CHECK(sr.cursor_row(0) == 2u && sr.cursor_col(0) == 2u);
    CHECK(sr.hover_slot(0) == hal::SecretSlot::Shadow);
    CHECK(bus.read16(0xFF4052u) == 0x0020u);
    CHECK(!bus.input().p1.up); // D-pad masked so M68k stays synchronized with 4x5 grid
    sr.post_frame(bus);

    // Release UP, press UP again -> ZERO CHUN-LI (1,2 = 0x24)
    bus.input() = hal::InputState{};
    sr.pre_frame(bus);
    sr.post_frame(bus);
    bus.input().p1.up = true;
    sr.pre_frame(bus);
    CHECK(sr.cursor_row(0) == 1u && sr.cursor_col(0) == 2u);
    CHECK(sr.hover_slot(0) == hal::SecretSlot::ZeroChunLi);
    CHECK(bus.read16(0xFF4052u) == 0x0024u);
    sr.post_frame(bus);

    // Release UP, press UP again -> RANDOM '?' (0,2)
    bus.input() = hal::InputState{};
    sr.pre_frame(bus);
    sr.post_frame(bus);
    bus.input().p1.up = true;
    sr.pre_frame(bus);
    CHECK(sr.cursor_row(0) == 0u && sr.cursor_col(0) == 2u);
    CHECK(sr.hover_slot(0) == hal::SecretSlot::Random);
    sr.post_frame(bus);

    // Press DOWN twice from Random (0,2) -> back to SHADOW (2,2) and lock in!
    for (int step = 0; step < 2; ++step) {
        bus.input() = hal::InputState{};
        sr.pre_frame(bus);
        sr.post_frame(bus);
        bus.input().p1.down = true;
        sr.pre_frame(bus);
        if (step == 0) sr.post_frame(bus);
    }
    CHECK(sr.cursor_row(0) == 2u && sr.cursor_col(0) == 2u);
    CHECK(sr.hover_slot(0) == hal::SecretSlot::Shadow);
    CHECK(bus.read16(0xFF4052u) == 0x0020u);

    // Simulate M68k locking in Shadow (state_word transitions 0 -> 2)
    bus.write16(0xFF5184u, 0x0002u);
    sr.post_frame(bus);
    CHECK(sr.team_has_shadow(0));
    CHECK(sr.hover_slot(0) == hal::SecretSlot::None);

    // Verify 4x5 Select Grid visibility, native framebuffer render, & compact SHADOW nameplate overlay
    CHECK(sr.is_secret_row_visible());
    std::vector<u8> ov;
    sr.render_overlay_rgba(bus, 384, 224, ov, true);
    CHECK(ov.size() == 384u * 224u * 4u);
    CHECK(ov[(144u * 384u + 16u) * 4u + 3u] == 255u); // SHADOW nameplate border

    // 2. Verify Shadow Battle Palette override & Combat Speed/Damage/Super boost
    bus.write16(0xFF5104u, 0x0008u); // In-Battle mode
    bus.write8(0xFF5100u, 0x01u);    // Active human game (not Attract/Intro)
    bus.write8(0xFF5000u, 0x08u);    // Active live round
    bus.write16(0xFF4052u, 0x0020u); // P1 Point = Shadow
    bus.write8(0xFF4000u, 0x01u);    // P1 struct active
    bus.write8(0xFF4400u, 0x01u);    // P2 struct active
    bus.write8(0xFF4220u, 0x00u);    // P1 Point active on-screen
    bus.write8(0xFF40D5u, 0x00u);    // Not in hitstun
    bus.write8(0xFF4085u, 0x00u);    // Not in hitstop
    bus.write32(0xFF400Cu, 0x00800000u); // X = 128.0
    bus.write16(0xFF403Eu, 0x0005u); // Anim frame duration = 5
    bus.write16(0xFF4452u, 0x0012u); // P2 Point = Ryu
    bus.write8(0xFF4620u, 0x00u);    // P2 Point active on-screen
    bus.write16(0xFF4210u, 0x0090u); // P1 Green HP ($210) = 144
    bus.write16(0xFF421Au, 0x0090u); // P1 Red Cap ($21A) = 144
    bus.write16(0xFF4610u, 0x0090u); // P2 Green HP ($210) = 144
    bus.write16(0xFF461Au, 0x0090u); // P2 Red Cap ($21A) = 144
    bus.write16(0xFF5044u, 0x0090u); // P2 HUD HP = 144
    bus.write16(0xFF4212u, 0x008Eu); // P1 Super gauge near level-up (142)
    bus.write8(0xFF4214u, 0x00u);    // P1 Super level 0

    // Seed CRAM brightness at VRAM 0x14000 + palette 12..14
    bus.write16(0x80410Au, 0x9140u); // palette base = 0x14000
    for (u32 c = 0; c < 48u; ++c) {
        bus.write16(0x914180u + c * 2u, 0xFF00u); // bright red original
    }
    std::array<hal::Rgba8, hal::kCps2PaletteColors> pal{};
    bus.ppu().extract_live_palette(bus.vram(), pal);
    sr.apply_palette_overrides(bus, pal);
    // Body index 1 must become dark shadow-indigo (r < b and much darker than 255)
    CHECK(pal[12u * 16u + 1u].r < 90u && pal[12u * 16u + 1u].b > pal[12u * 16u + 1u].r);
    // Psycho flame Pal+1 index 11 must be electric cyan-blue (b == 255)
    CHECK(pal[13u * 16u + 11u].b == 255u);

    // Prime tick 1, then on tick 2 walk forward +4.0 px & land a 10 HP punch -> Shadow adds +30% speed & +30% green HP dmg!
    sr.pre_frame(bus);
    sr.post_frame(bus); // battle_ticks = 1
    bus.write32(0xFF400Cu, 0x00840000u); // moved +4.0 px
    bus.write16(0xFF4610u, 0x0086u); // P2 real green HP ($210) took 10 HP punch -> 134
    bus.write16(0xFF5044u, 0x0086u);
    sr.pre_frame(bus);
    sr.post_frame(bus); // battle_ticks = 2
    CHECK(bus.read32(0xFF400Cu) > 0x00850000u); // +30% speed boost applied!
    CHECK(bus.read16(0xFF4610u) == 0x0083u);    // 134 - 3 (+30% bonus) = 131 real green HP!
    CHECK(bus.read8(0xFF4214u) == 1u);           // Super Level carried 0 -> 1!

    // Tick 3: Shadow trims anim_timer ($3E) from 5 -> 4 (+33% attack/action speed!)
    sr.pre_frame(bus);
    sr.post_frame(bus); // battle_ticks = 3
    CHECK(bus.read16(0xFF403Eu) == 0x0004u);

    // Hitstop timer (byte $85) active -> Shadow must not walk with the speed boost
    const u32 x_before_hitstop = bus.read32(0xFF400Cu);
    bus.write8(0xFF4085u, 0x05u);
    bus.write32(0xFF400Cu, x_before_hitstop + 0x00040000u); // +4.0 px
    sr.pre_frame(bus);
    sr.post_frame(bus); // battle_ticks = 4
    CHECK(bus.read32(0xFF400Cu) == x_before_hitstop + 0x00040000u);
    bus.write8(0xFF4085u, 0x00u);

    // Snapshot roundtrip
    const auto snap = sr.capture();
    sr.reset();
    CHECK(!sr.team_has_shadow(0));
    sr.restore(snap);
    CHECK(sr.team_has_shadow(0));
    return 0;
}

int test_parry_system() {
    hal::MemoryBus bus;
    hal::ParrySystem parry;
    parry.set_mode(hal::ParryMode::Classic);

    // Setup stage camera table at ROM 0x01E7EC + layer 4 -> WRAM 0xFF9000 (cam_x=256, cam_y=0)
    // and P1 on the left side of the screen (pos_x=416, pos_y=200) with CPS-2 obj_xoffs=64.
    std::vector<u8> rom(0x020000u, 0u);
    const u32 cam_wram = 0xFF9000u;
    rom[0x01E7ECu + 4u + 0u] = static_cast<u8>((cam_wram >> 24) & 0xFFu);
    rom[0x01E7ECu + 4u + 1u] = static_cast<u8>((cam_wram >> 16) & 0xFFu);
    rom[0x01E7ECu + 4u + 2u] = static_cast<u8>((cam_wram >> 8) & 0xFFu);
    rom[0x01E7ECu + 4u + 3u] = static_cast<u8>(cam_wram & 0xFFu);
    bus.load_program_rom(rom, rom);
    bus.write16(cam_wram + 0u, 256u);  // cam_x = 256
    bus.write16(cam_wram + 4u, 0u);    // cam_y = 0
    bus.ppu().write_obj_out16(0x08u, 64u); // obj_xoffs = 64
    bus.ppu().write_obj_out16(0x0Au, 0u);  // obj_yoffs = 0

    // Setup live battle round with P1 (facing right: $A3 == 1 per sub_012604) vs P2 (facing left: $A3 == 0)
    bus.write16(0xFF5104u, 0x0008u); // Battle mode
    bus.write8(0xFF5100u, 0x01u);    // Active human game (not Attract/Intro)
    bus.write8(0xFF5000u, 0x08u);    // Live round
    bus.write16(0xFF400Cu, 416u);    // P1 world_x = 416 -> screen_x = (416 - 256) - 64 = 96 (+12 hand = 108)
    bus.write16(0xFF4010u, 200u);    // P1 world_y = 200 -> screen_y = 200 - 52 = 148
    bus.write8(0xFF4030u, 0x04u);    // P1 camera layer = 4
    bus.write8(0xFF4000u, 0x01u);    // P1 struct active
    bus.write8(0xFF4400u, 0x01u);    // P2 struct active
    bus.write8(0xFF4220u, 0x00u);    // P1 Point active
    bus.write8(0xFF4620u, 0x00u);    // P2 Point active
    bus.write8(0xFF40A3u, 0x01u);    // P1 facing right ($A3=1 -> Forward = Right, Back = Left)
    bus.write8(0xFF44A3u, 0x00u);    // P2 facing left  ($A3=0 -> Forward = Left,  Back = Right)
    bus.write8(0xFF40A4u, 0x00u);    // P1 standing
    bus.write8(0xFF44A4u, 0x00u);    // P2 standing
    bus.write16(0xFF4210u, 0x0090u); // P1 HP = 144
    bus.write16(0xFF421Au, 0x0090u); // P1 Red Cap = 144
    bus.write16(0xFF5040u, 0x0090u); // P1 HUD HP = 144
    bus.write16(0xFF4610u, 0x0090u); // P2 HP = 144
    bus.write16(0xFF4212u, 0x0000u); // P1 Super Gauge = 0
    bus.write8(0xFF4214u, 0x00u);    // P1 Super Level = 0
    bus.write8(0xFF411Cu, 0x00u);    // P1 guard counter = 0

    // 0. Tapping Back (Left when facing right) must NOT arm Parry!
    bus.input() = hal::InputState{};
    bus.input().p1.left = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 0u);
    CHECK(bus.read8(0xFF4147u) == 0u);

    // 1. Tap Forward (Right for P1, Left for P2) -> opens 5-frame Classic High/Mid Parry window and arms $147!
    bus.input() = hal::InputState{};
    bus.input().p1.right = true;
    bus.input().p2.left = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 5u);
    CHECK(parry.window_frames(1) == 5u);
    CHECK(bus.read8(0xFF4147u) == 2u); // P1 $147 armed!
    CHECK(bus.read8(0xFF4547u) == 2u); // P2 $147 armed!

    // Simulate incoming physical Mid special hit from P2 contacting P1 guard
    // ($11C increments + 4 chip dmg + blockstun + native attacker contact hitstop $85 > 0)
    bus.write8(0xFF44A0u, 0x2Au);       // P2 executing attack
    bus.write32(0xFF44B0u, 0x00FF4000u);// P2 registered target = P1
    bus.write8(0xFF4485u, 0x08u);       // Native melee hitstop on P2
    bus.write8(0xFF411Cu, 0x01u);       // guard contact!
    bus.write8(0xFF40E2u, 0x00u);       // Mid height
    bus.write8(0xFF40A0u, 0x24u);       // Ground guard state
    bus.write16(0xFF4210u, 0x008Cu);    // Took 4 chip dmg -> 140
    bus.write16(0xFF421Au, 0x008Eu);    // Red cap dropped -> 142
    bus.write8(0xFF413Au, 0x14u);       // Blockstun timer
    bus.write16(0xFF403Eu, 0x0010u);    // Guard anim timer = 16
    bus.write32(0xFF4014u, 0xFFFD0000u);// Pushback velocity

    const u8 chain1 = parry.post_frame(bus);
    CHECK(chain1 == 1u);
    CHECK(parry.total_parries() == 1u);
    CHECK(bus.read16(0xFF4210u) == 0x0090u); // 0 chip damage restored!
    CHECK(bus.read16(0xFF421Au) == 0x0090u); // Red HP restored!
    CHECK(bus.read32(0xFF4014u) == 0u);      // Pushback cancelled!
    CHECK(bus.read8(0xFF4085u) == 12u);      // 12f Parry Freeze on defender!
    CHECK(bus.read8(0xFF4485u) == 16u);      // 16f freeze on melee attacker (+4f advantage)!
    CHECK(bus.read16(0xFF403Eu) == 1u);      // Instant guard recovery!
    CHECK(bus.read16(0xFF4212u) == 14u);     // +14 Super Meter bonus!
    CHECK(parry.needs_overlay());
    // Spark must land on P1's guard hand/chest (left side of screen), NOT offset onto P2's side!
    CHECK(parry.capture().spark_x[0] == 108);
    CHECK(parry.capture().spark_y[0] == 148);

    // 2. Verify electric-cyan palette flash & RGBA spark/callout overlay
    std::array<hal::Rgba8, hal::kCps2PaletteColors> pal{};
    pal[12u * 16u + 1u] = hal::Rgba8{40, 20, 20, 255};
    parry.apply_palette_overrides(bus, pal);
    CHECK(pal[12u * 16u + 1u].b > 200u && pal[12u * 16u + 1u].g > 180u);
    std::vector<u8> ov;
    parry.render_overlay_rgba(384, 224, ov, true);
    CHECK(ov.size() == 384u * 224u * 4u);

    // 3. Anti-mash during Parry Freeze ($85 == 12): tapping early MUST NOT open a banked window!
    //    Only rhythmic taps near the end of freeze ($85 <= 2) open the 5f Chain Parry window, and it decays every frame.
    //    Also verify projectile/beam Super Parry (P2 $85 == 0): shooter MUST NOT be frozen so multi-hit beams end normally!
    bus.write8(0xFF4485u, 0x00u); // Projectile/beam shooter has 0 body hitstop
    bus.input() = hal::InputState{};
    parry.pre_frame(bus);
    parry.post_frame(bus);
    // Mash Down early while still deep in 12f Parry Freeze ($85 == 12 > 2) -> rejected + cooldown penalty!
    bus.input().p1.down = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 0u);
    CHECK(parry.capture().cooldown_frames[0] == 12u);
    // Wait out cooldown & freeze, then tap Down on time at $85 == 2 -> opens 5f window that decays to 4 on next frame!
    bus.input() = hal::InputState{};
    for (int f = 0; f < 12; ++f) parry.pre_frame(bus);
    bus.write8(0xFF4085u, 0x02u); // Near end of freeze
    bus.input().p1.down = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 5u);
    bus.input() = hal::InputState{};
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 4u); // Window ALWAYS decays every frame!
    bus.write8(0xFF4085u, 0x00u); // Freeze ends
    bus.write8(0xFF411Cu, 0x02u); // 2nd guard contact (projectile/beam)!
    bus.write8(0xFF40E2u, 0x04u); // Low sweep / beam!
    const u8 chain2 = parry.post_frame(bus);
    CHECK(chain2 == 2u);
    CHECK(parry.chain_count(0) == 2u);
    CHECK(bus.read8(0xFF4485u) == 0u); // Shooter NOT frozen on projectile/beam Parry!

    // 4. Attack button immediately cancels Parry window & clears $147 so punches are never eaten!
    bus.write8(0xFF4085u, 0x00u);
    bus.input() = hal::InputState{};
    parry.pre_frame(bus);
    bus.input().p1.right = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 5u);
    bus.input().p1.lp = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 0u);
    CHECK(bus.read8(0xFF4147u) == 0u);

    // 5. Easy mode grants 10f ground / 8f air window
    parry.set_mode(hal::ParryMode::Easy);
    parry.reset();
    bus.input() = hal::InputState{};
    bus.input().p1.right = true;
    parry.pre_frame(bus);
    CHECK(parry.window_frames(0) == 10u);

    // 6. Snapshot roundtrip
    parry.set_mode(hal::ParryMode::Classic);
    const auto snap = parry.capture();
    parry.reset();
    CHECK(parry.window_frames(0) == 0u);
    parry.restore(snap);
    CHECK(parry.window_frames(0) == 10u);
    return 0;
}

int test_training_mode() {
    hal::MemoryBus bus;
    hal::TrainingSystem train;
    train.set_mode(hal::TrainingMode::P2Infinite);

    // Setup live battle round with low timer and damaged P2
    bus.write16(0xFF5104u, 0x0008u); // Battle mode
    bus.write8(0xFF5100u, 0x01u);    // In active human game (not Attract/Intro/Title)
    bus.write8(0xFF5101u, 0x01u);    // P1 joined (not Attract/Opening Intro)
    bus.write8(0xFF5000u, 0x08u);    // Live round
    bus.write8(0xFF5008u, 0x12u);    // Timer dropped to 12s
    bus.write8(0xFF5009u, 0x03u);    // Sub-second timer low
    bus.write8(0xFF4000u, 0x01u);    // P1 struct active
    bus.write8(0xFF4400u, 0x01u);    // P2 struct active
    bus.write8(0xFF4220u, 0x00u);    // P1 Point active
    bus.write8(0xFF4620u, 0x00u);    // P2 Point active
    bus.write16(0xFF4210u, 0x0090u); // P1 HP = 144
    bus.write16(0xFF4610u, 0x0090u); // P2 Point HP = 144
    bus.write16(0xFF461Au, 0x0090u); // P2 Red HP = 144
    bus.write16(0xFF4E10u, 0x0020u); // P2 Partner low HP = 32
    bus.write16(0xFF5044u, 0x0090u); // P2 HUD HP = 144

    // 1. Timer locked to 99s (0x99 / 0x28) & P2 partner topped up to 144
    train.pre_frame(bus);
    CHECK(bus.read8(0xFF5008u) == 0x99u);
    CHECK(bus.read8(0xFF5009u) == 0x28u);
    CHECK(bus.read16(0xFF4E10u) == 0x0090u); // Tagged-out P2 partner topped up!

    // Simulate P1 landing a 24 HP hit on P2 while in hitstun ($D5 = 1)
    bus.write16(0xFF4610u, 0x0078u); // 144 - 24 = 120
    bus.write16(0xFF461Au, 0x0084u);
    bus.write8(0xFF44D5u, 0x01u);    // P2 in hitstun
    train.post_frame(bus);
    CHECK(train.p2_combo_damage() == 24u);
    CHECK(train.p2_last_hit_damage() == 24u);
    CHECK(bus.read16(0xFF4610u) == 0x0078u); // Real damage stays visible during hitstun!
    CHECK(train.needs_overlay());

    // 2. Anti-KO safety floor: if P2 drops below 56 HP before next frame, auto-refill to 144 so P2 never KOs!
    bus.write16(0xFF4610u, 0x0028u); // 40 HP (< 56 safety floor)
    train.pre_frame(bus);
    CHECK(bus.read16(0xFF4610u) == 0x0090u);
    CHECK(bus.read16(0xFF5044u) == 0x0090u);
    // Simulate a lethal hit setting HP to 0 in a single frame -> instant KO prevention!
    bus.write16(0xFF4610u, 0x0000u);
    train.post_frame(bus);
    CHECK(bus.read16(0xFF4610u) == 0x0090u);

    // 3. Post-combo smooth HP regeneration once out of hitstun for 45+ frames
    bus.write8(0xFF44D5u, 0x00u);    // Hitstun ended
    bus.write16(0xFF4610u, 0x0078u); // 120 HP
    bus.write16(0xFF461Au, 0x0080u); // 128 Red HP
    for (int f = 0; f < 55; ++f) {
        train.pre_frame(bus);
        train.post_frame(bus);
    }
    CHECK(bus.read16(0xFF4610u) == 0x0090u); // Regenerated cleanly back to 144!
    CHECK(bus.read16(0xFF461Au) == 0x0090u);
    CHECK(bus.read16(0xFF5044u) == 0x0090u);

    // 4. Full mode: keeps both teams' HP protected AND Super Level at LV 3!
    train.set_mode(hal::TrainingMode::Full);
    bus.write16(0xFF4210u, 0x0020u); // P1 low HP = 32
    bus.write8(0xFF4214u, 0x00u);    // P1 Super LV 0
    bus.write8(0xFF4614u, 0x00u);    // P2 Super LV 0
    train.pre_frame(bus);
    CHECK(bus.read16(0xFF4210u) == 0x0090u); // P1 protected too!
    train.post_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 3u); // P1 LV 3 Super!
    CHECK(bus.read8(0xFF4614u) == 3u); // P2 LV 3 Super!

    // 5. Overlay rendering & Snapshot roundtrip
    std::vector<u8> ov;
    train.render_overlay_rgba(384, 224, ov, true);
    CHECK(ov.size() == 384u * 224u * 4u);
    const auto snap = train.capture();
    train.reset();
    CHECK(!train.needs_overlay());
    train.restore(snap);
    CHECK(train.needs_overlay());
    return 0;
}

int test_mvc2_3v3_system() {
    // 1. Assist 1 / Assist 2 gamepad mapping (LB/LT in 3v3 mode) & FrameInput pack/unpack bits 12..13
    hal::GamepadSnapshot pad{};
    pad.connected = true;
    pad.btn_lb = true;
    pad.trigger_l = 20000;
    hal::PlayerInput p1_3v3{};
    hal::merge_gamepad_into_player(pad, p1_3v3, 10000, 8000, true);
    CHECK(p1_3v3.assist1 && p1_3v3.assist2);
    CHECK(!p1_3v3.lp && !p1_3v3.lk); // Must NOT trigger 3P/3K macros when 3v3 assist buttons enabled!

    const u16 packed = net::pack_player_input(p1_3v3);
    CHECK((packed & net::input_bit::kAssist1) != 0u);
    CHECK((packed & net::input_bit::kAssist2) != 0u);
    const hal::PlayerInput unpacked = net::unpack_player_input(packed);
    CHECK(unpacked.assist1 && unpacked.assist2);

    // 2. 3-Pick Character Select interception (Pick 1 -> Pick 2 -> intercepted for Pick 3!)
    hal::MemoryBus bus;
    std::vector<u8> fake_rom(0x120000u, 0u);
    // Seed ROM metadata for Akuma (0x1E): sprite_bank=0x0F, anim_ptr=0x00101234, hitbox_ptr=0x00105678
    fake_rom[0x08A964u + 0x1Eu + 1u] = 0x0Fu;
    fake_rom[0x08A98Au + 0x1Eu * 2u + 0u] = 0x00u;
    fake_rom[0x08A98Au + 0x1Eu * 2u + 1u] = 0x10u;
    fake_rom[0x08A98Au + 0x1Eu * 2u + 2u] = 0x12u;
    fake_rom[0x08A98Au + 0x1Eu * 2u + 3u] = 0x34u;
    fake_rom[0x08A9D6u + 0x1Eu * 2u + 0u] = 0x00u;
    fake_rom[0x08A9D6u + 0x1Eu * 2u + 1u] = 0x10u;
    fake_rom[0x08A9D6u + 0x1Eu * 2u + 2u] = 0x56u;
    fake_rom[0x08A9D6u + 0x1Eu * 2u + 3u] = 0x78u;
    bus.load_program_rom(fake_rom, fake_rom);

    hal::Mvc2TeamSystem mvc;
    mvc.set_mode(hal::TeamMode::Mvc2_3v3);

    bus.write16(0xFF5104u, 0x0004u); // Char Select
    bus.write16(0xFF5144u, 0x0002u); // Active select subphase
    bus.write16(0xFF5146u, 0x0000u); // Picking loop
    bus.write8(0xFF5101u, 0x01u);    // P1 joined
    bus.write8(0xFF5183u, 0x00u);    // P1 locked_count = 0
    bus.write16(0xFF5184u, 0x0000u); // state_word = 0 (pick 1)
    mvc.pre_frame(bus);
    mvc.post_frame(bus);

    // P1 locks Pick 1 = Ryu (0x12), Pick 2 = Cyclops (0x02) -> state_word hits 6
    bus.write16(0xFF4052u, 0x0012u); // Ryu
    bus.write16(0xFF4852u, 0x0002u); // Cyclops
    bus.write8(0xFF5183u, 0x01u);
    bus.write16(0xFF5184u, 0x0006u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).pick3_stage == 1u);
    CHECK(mvc.team(0).members[0].char_id == 0x0012u);
    CHECK(mvc.team(0).members[1].char_id == 0x0002u);

    // Confirm flash ends (state_word=8, done_mask=1) -> Mvc2TeamSystem intercepts for Pick #3!
    bus.write16(0xFF5184u, 0x0008u);
    bus.write8(0xFF5150u, 0x01u);
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).pick3_stage == 2u);
    CHECK(bus.read16(0xFF5184u) == 0x0004u);
    CHECK((bus.read8(0xFF5150u) & 0x01u) == 0u);
    mvc.post_frame(bus);

    // Duplicate pick (Cyclops 0x02 again) must be rejected!
    bus.write16(0xFF4852u, 0x0002u);
    bus.write16(0xFF5184u, 0x0006u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).pick3_stage == 2u);
    CHECK(bus.read16(0xFF5184u) == 0x0004u);

    // Valid 3rd pick: Akuma (0x1E) -> saved in members[2] & Partner slot restored to Cyclops (0x02)!
    bus.write16(0xFF4852u, 0x001Eu);
    bus.write16(0xFF5184u, 0x0006u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).pick3_stage == 3u);
    CHECK(mvc.team(0).members[2].char_id == 0x001Eu);
    CHECK(bus.read16(0xFF4852u) == 0x0002u);

    // 3. Battle Start: P1 Point=0xFF4000 (Ryu, $220=0), Partner=0xFF4800 (Cyclops, $220=1)
    bus.write16(0xFF5104u, 0x0008u); // Battle mode
    bus.write8(0xFF5100u, 0x01u);    // Active human game (not Attract/Intro)
    bus.write8(0xFF5000u, 0x08u);    // Live round
    bus.write8(0xFF4000u, 1u);       // P1 Point active
    bus.write8(0xFF4800u, 0u);       // P1 Partner benched
    bus.write16(0xFF400Cu, 0x0140u); // Point X = 320
    bus.write16(0xFF4010u, 0x00C8u); // Point Y = 200
    bus.write16(0xFF4254u, 0x00C8u); // Ground Y = 200
    bus.write8(0xFF40A3u, 1u);       // Facing right
    bus.write16(0xFF4210u, 0x0090u);
    bus.write16(0xFF421Au, 0x0090u);
    bus.write8(0xFF4220u, 0x00u);
    bus.write16(0xFF4A10u, 0x0090u);
    bus.write16(0xFF4A1Au, 0x0090u);
    bus.write8(0xFF4A20u, 0x01u);

    bus.write8(0xFF4400u, 1u);       // P2 Point active
    bus.write16(0xFF4452u, 0x0000u); // P2 Point (Wolverine)
    bus.write16(0xFF4C52u, 0x0014u); // P2 Partner (Ken)
    bus.write16(0xFF4610u, 0x0090u);
    bus.write16(0xFF4E10u, 0x0090u);
    bus.write8(0xFF4620u, 0x00u);
    bus.write8(0xFF4E20u, 0x01u);

    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.living_count(0) == 3);
    CHECK(mvc.living_count(1) == 3);
    CHECK(mvc.active_assist_mask() == 0u);

    // 4. Direct Manual Tag-In to Reserve 2 (Akuma) via Hold LT (assist2 >= 12f)!
    bus.input().p1 = hal::PlayerInput{};
    // Regression test: stale $D5(A6) == 0x02 with $06(A6) == 0 (free control) must NOT block Hold-Tag!
    bus.write8(0xFF40D5u, 0x02u);
    bus.input().p1.assist2 = true;
    for (int f = 0; f < hal::Mvc2TeamSystem::kHoldTagFrames; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    // Akuma (member 2) must be multiplexed into Partner HW slot (0xFF4800) with ROM tables & mirror updated!
    CHECK(mvc.team(0).slot_member[1] == 2u);
    CHECK(bus.read16(0xFF4852u) == 0x001Eu);
    CHECK(bus.read8(0xFF4847u) == 0x0Fu);
    CHECK(bus.read32(0xFF486Cu) == 0x00101234u);
    CHECK(bus.read32(0xFF4868u) == 0x00105678u);
    CHECK(bus.read16(0xFF4222u) == 0x001Eu);
    CHECK(bus.read16(0xFF50B2u) == 0x001Eu); // Mirror slot 1 updated for sub_00FF98!
    CHECK(mvc.team(0).tag_pulse_frames == 5u);

    // Next frames pulse clean HP+HK (frame 1 clears, frames 2..5 assert HP+HK until swap confirmed)
    bus.input().p1.assist2 = false;
    mvc.pre_frame(bus); // pulse 5 -> release edge
    CHECK(!bus.input().p1.hp && !bus.input().p1.hk);
    mvc.post_frame(bus);
    mvc.pre_frame(bus); // pulse 4 -> assert HP+HK!
    CHECK(bus.input().p1.hp && bus.input().p1.hk);
    // Simulate Capcom's sub_010250 swapping $220 between Point (0xFF4000) & Partner (0xFF4800)
    bus.write8(0xFF4220u, 0x01u); // Point now holds Akuma (slot_220 = 1)
    bus.write8(0xFF4A20u, 0x00u); // Partner now holds Ryu (slot_220 = 0)
    bus.write16(0xFF4052u, 0x001Eu);
    bus.write16(0xFF4852u, 0x0012u);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).point_index == 2u);    // Akuma is now Point!
    CHECK(mvc.team(0).slot_member[0] == 2u); // Akuma in 0xFF4000
    CHECK(mvc.team(0).slot_member[1] == 0u); // Ryu in 0xFF4800
    CHECK(mvc.team(0).tag_pulse_frames == 0u); // Cleared immediately on swap confirmation!

    // 5. LB Ground Press (Frame 1, 0-latency) -> crisp 1-frame 3P pulse (Wave-Dash / Advancing Guard)
    //    without sticky follow-up frames or duplicate release pulse, & LT Quick Tap -> 3K Macro (Super Jump)!
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.assist1 = true;
    mvc.pre_frame(bus); // Frame 1 of LB press -> immediate 3P pulse!
    CHECK(bus.input().p1.lp && bus.input().p1.mp && bus.input().p1.hp);
    CHECK(!bus.input().p1.lk && !bus.input().p1.mk && !bus.input().p1.hk);
    CHECK(mvc.team(0).active_assist_index == 0xFFu); // Must NOT call Assist on LB press!
    CHECK(mvc.team(0).macro_3p_frames == 0u);        // Crisp 1-frame ground pulse (no sticky punch frames!)
    mvc.post_frame(bus);

    // Frame 2 while still holding LB -> NO sticky 3P (cleanly allows Down crouch-cancel or Hold-to-Tag!)
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.assist1 = true;
    bus.input().p1.down = true;
    mvc.pre_frame(bus);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp);
    CHECK(bus.input().p1.down);
    mvc.post_frame(bus);

    // Release LB -> must NOT fire a duplicate 3P pulse on release!
    bus.input().p1 = hal::PlayerInput{};
    mvc.pre_frame(bus);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp);
    mvc.post_frame(bus);

    // Wave-dash loop: immediate second LB press fires 3P again on Frame 1!
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.assist1 = true;
    mvc.pre_frame(bus);
    CHECK(bus.input().p1.lp && bus.input().p1.mp && bus.input().p1.hp);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    mvc.pre_frame(bus);
    mvc.post_frame(bus);

    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.assist2 = true;
    for (int f = 0; f < 4; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    bus.input().p1.assist2 = false; // Release LT tap -> immediate 3K pulse!
    mvc.pre_frame(bus);
    CHECK(bus.input().p1.lk && bus.input().p1.mk && bus.input().p1.hk);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp);
    CHECK(mvc.team(0).active_assist_index == 0xFFu);
    mvc.post_frame(bus);
    for (int f = 0; f < 2; ++f) {
        bus.input().p1 = hal::PlayerInput{};
        mvc.pre_frame(bus);
        CHECK(bus.input().p1.lk && bus.input().p1.mk && bus.input().p1.hk);
        mvc.post_frame(bus);
    }

    // 5a. LP + LK (e.g. Cyclops dash attack) and 3K (LK+MK+HK) must NOT summon an Assist!
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.lp = true;
    bus.input().p1.lk = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).active_assist_index == 0xFFu);
    CHECK(bus.input().p1.lp && bus.input().p1.lk);
    mvc.post_frame(bus);

    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.lk = true;
    bus.input().p1.mk = true;
    bus.input().p1.hk = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).active_assist_index == 0xFFu);
    mvc.post_frame(bus);

    // 5b. MvC2 Assist 1 Call via LK + MK chord (calls A1 = Ryu; swallows LK/MK on trigger frame!)
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.lk = true;
    bus.input().p1.mk = true;
    mvc.pre_frame(bus);
    CHECK(!bus.input().p1.lk && !bus.input().p1.mk); // Swallowed cleanly so Point doesn't whiff a kick!
    CHECK(mvc.team(0).active_assist_index == 0u);    // A1 = (point 2 + 1) % 3 = 0 (Ryu)!
    CHECK(mvc.active_assist_mask() == 1u);
    CHECK(bus.read8(0xFF4800u) == 1u);               // Partner HW slot activated simultaneously!
    CHECK(mvc.team(0).members[0].role == static_cast<u8>(hal::FighterRoleState::AssistEnter));
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};

    // Step through AssistEnter (kAssistEnterFrames) -> transitions to AssistAttack (Ryu Hadoken: $A0=0x2A, $D6=0, $4D=4)
    for (int f = 0; f < hal::Mvc2TeamSystem::kAssistEnterFrames; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(0).members[0].role == static_cast<u8>(hal::FighterRoleState::AssistAttack));
    CHECK(bus.read8(0xFF48A0u) == 0x2Au);
    CHECK(bus.read8(0xFF48D6u) == 0x00u); // Ryu Hadoken!
    CHECK(bus.read8(0xFF484Du) == 0x04u);
    CHECK(bus.read8(0xFF4A59u) == 0x06u);

    // 6. CHAR_ASSIST_HIT Interruption + 1.35x Assist Punish Damage + Extended 240f Cooldown!
    bus.write16(0xFF4A10u, 0x0090u - 20u); // Simulate 20 base damage hit on Ryu Assist
    bus.write16(0xFF4806u, 0x0008u);       // Hurt state = hitstun
    bus.write8(0xFF48D5u, 10u);            // Hitstun = 10f
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).members[0].role == static_cast<u8>(hal::FighterRoleState::AssistHit));
    // 20 base + round(20 * 0.35 = 7) = 27 total damage -> 144 - 27 = 117 HP!
    CHECK(bus.read16(0xFF4A10u) == static_cast<u16>(0x0090u - 27u));
    CHECK(bus.read8(0xFF4906u) == 0u); // Exit invulnerability stripped!

    // Assist recovers on ground -> transitions to AssistExit -> leaps out -> 240f cooldown!
    bus.write16(0xFF4806u, 0x0000u);
    bus.write8(0xFF48D5u, 0u);
    bus.write16(0xFF4810u, 0x00C8u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).members[0].role == static_cast<u8>(hal::FighterRoleState::AssistExit));
    for (int f = 0; f < hal::Mvc2TeamSystem::kAssistExitFrames; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(0).active_assist_index == 0xFFu);
    CHECK(mvc.active_assist_mask() == 0u);
    CHECK(bus.read8(0xFF4800u) == 0u); // Cleanly deactivated!
    CHECK(mvc.team(0).members[0].assist_cooldown == hal::Mvc2TeamSystem::kAssistCooldownHit - 1u);

    // 6b. MvC2 Assist 2 Call via MK + HK chord (multiplexes A2 = Cyclops into Partner slot & spawns!)
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.mk = true;
    bus.input().p1.hk = true;
    mvc.pre_frame(bus);
    CHECK(!bus.input().p1.mk && !bus.input().p1.hk); // Swallowed cleanly!
    CHECK(mvc.team(0).active_assist_index == 1u);    // A2 = (point 2 + 2) % 3 = 1 (Cyclops)!
    CHECK(mvc.team(0).slot_member[1] == 1u);
    CHECK(bus.read16(0xFF4852u) == 0x0002u);         // Cyclops multiplexed in 0 frames!
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    // Let Cyclops exit cleanly (enter + attack timeout + exit)
    for (int f = 0; f < 100; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        if (mvc.team(0).active_assist_index == 0xFFu) break;
    }
    CHECK(mvc.team(0).active_assist_index == 0xFFu);
    CHECK(mvc.team(0).members[1].assist_cooldown > 0u);

    // 7. Regression check: Zangief (0x1A) Assist fires Double Lariat ($D6=0x00), NEVER Running Bear Grab ($D6=0x08)!
    bus.write16(0xFF4C52u, 0x001Au); // P2 Partner = Zangief
    mvc.reset();
    mvc.set_mode(hal::TeamMode::Mvc2_3v3);
    bus.write16(0xFF5104u, 0x0008u);
    bus.write8(0xFF5000u, 0x08u);
    bus.write8(0xFF4400u, 1u);
    bus.write8(0xFF4C00u, 0u);
    bus.write16(0xFF440Cu, 0x0200u);
    bus.write16(0xFF4410u, 0x00C8u);
    bus.write16(0xFF4654u, 0x00C8u);
    bus.write8(0xFF44A3u, 0u);
    bus.write16(0xFF4610u, 0x0090u);
    bus.write16(0xFF4E10u, 0x0090u);
    bus.write8(0xFF4620u, 0x00u);
    bus.write8(0xFF4E20u, 0x01u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    bus.input().p2 = hal::PlayerInput{};
    bus.input().p2.lk = true;
    bus.input().p2.mk = true;
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    bus.input().p2 = hal::PlayerInput{};
    for (int f = 0; f < hal::Mvc2TeamSystem::kAssistEnterFrames; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(1).members[1].role == static_cast<u8>(hal::FighterRoleState::AssistAttack));
    CHECK(bus.read8(0xFF4CA0u) == 0x2Au);
    CHECK(bus.read8(0xFF4CD6u) == 0x00u); // Zangief Double Lariat (strike, NOT command throw 0x08)!

    // 8. 3-Member KO Auto-Promotion & Stacked 3v3 HUD Snapshot roundtrip
    bus.write16(0xFF4E10u, 0x0000u); // P2 Partner (Zangief) = 0 HP after assist ends
    for (int f = 0; f < 36; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.living_count(1) == 2);
    CHECK(mvc.team(1).members[1].role == static_cast<u8>(hal::FighterRoleState::Ko));
    CHECK(mvc.team(1).slot_member[1] == 2u); // Living 3rd member auto-promoted into P2 Partner slot!
    CHECK(bus.read16(0xFF4E10u) == 0x0090u);

    std::vector<u8> ov;
    mvc.render_overlay_rgba(384, 224, ov, true);
    CHECK(ov.size() == 384u * 224u * 4u);
    const auto snap = mvc.capture();
    mvc.reset();
    CHECK(mvc.team(1).slot_member[1] == 1u);
    mvc.restore(snap);
    CHECK(mvc.team(1).slot_member[1] == 2u);

    // 9. Arcade Mode multi-stage 3v3 persistence: if P1 picked {Ryu, Wolverine, Cyclops} and
    //    promoted Cyclops into hardware slot 1 during Stage 1, Stage 2 (hw_c0=Ryu, hw_c1=Cyclops)
    //    must keep Wolverine as members[2] instead of replacing with a random fallback fighter!
    {
        auto s_arc = mvc.capture();
        s_arc.in_battle = 0u;
        s_arc.battle_initialized = 0u;
        s_arc.teams[0].pick3_stage = 3u;
        s_arc.teams[0].members[0].char_id = 0x0012u; // Ryu
        s_arc.teams[0].members[0].initialized = 1u;
        s_arc.teams[0].members[1].char_id = 0x0000u; // Wolverine
        s_arc.teams[0].members[1].initialized = 1u;
        s_arc.teams[0].members[2].char_id = 0x0002u; // Cyclops
        s_arc.teams[0].members[2].initialized = 1u;
        mvc.restore(s_arc);

        bus.write16(0xFF5104u, 0x0008u); // Stage 2 Battle
        bus.write8(0xFF5000u, 0x08u);
        bus.write16(0xFF4052u, 0x0012u); // hw_c0 = Ryu
        bus.write16(0xFF4852u, 0x0002u); // hw_c1 = Cyclops (promoted in Stage 1!)
        mvc.pre_frame(bus);
        CHECK(mvc.team(0).members[0].char_id == 0x0012u); // Ryu
        CHECK(mvc.team(0).members[1].char_id == 0x0002u); // Cyclops
        CHECK(mvc.team(0).members[2].char_id == 0x0000u); // Wolverine preserved (NOT random fallback!)
    }
    // 6. Apocalypse (0x10) Solo Boss in 3v3 Mode: must NEVER assign a 3rd CPU partner or promote
    //    into 0xFF4C00 (otherwise defeating Apocalypse leaves a ghost partner alive and soft-locks!).
    {
        hal::Mvc2TeamSystem boss_mvc;
        boss_mvc.set_mode(hal::TeamMode::Mvc2_3v3);
        bus.write16(0xFF5104u, 0x0008u); // Battle
        bus.write8(0xFF5000u, 0x08u);    // Live fight
        bus.write8(0xFF5100u, 1u);       // InGame
        bus.write8(0xFF4000u, 1u);       // P1 active
        bus.write16(0xFF4052u, 0x0000u); // P1 Point = Wolverine
        bus.write16(0xFF4210u, 144u);
        bus.write16(0xFF4852u, 0x0002u); // P1 Partner = Cyclops
        bus.write16(0xFF4A10u, 144u);
        bus.write8(0xFF4400u, 1u);       // P2 active
        bus.write16(0xFF4452u, 0x0010u); // P2 Point = Apocalypse (Solo Boss!)
        bus.write16(0xFF4610u, 144u);
        bus.write8(0xFF4C00u, 0u);       // P2 Partner inactive
        bus.write16(0xFF4C52u, 0x0010u);
        bus.write16(0xFF4E10u, 0u);      // P2 Partner HP = 0

        boss_mvc.pre_frame(bus);
        boss_mvc.post_frame(bus);
        CHECK(boss_mvc.team(1).members[0].char_id == 0x0010u);
        CHECK(boss_mvc.team(1).members[1].green_hp == 0u);
        CHECK(boss_mvc.team(1).members[2].green_hp == 0u);
        CHECK(boss_mvc.team(1).members[2].role == static_cast<u8>(hal::FighterRoleState::Ko));
        // Partner HW slot 0xFF4C00 must stay at 0 HP (no Juggernaut/fallback promoted!)
        CHECK(bus.read16(0xFF4E10u) == 0u);
    }

    // 7. Regression: Assist + HP+HK Tag-In collision & AssistHit safety timeout
    //    - Pressing HP+HK while an Assist is active must suppress HK so native Tag-In
    //      cannot swap Point/Partner mid-assist and leave a fighter frozen on stage.
    //    - An Assist stuck in AssistHit (hurt_st=0x0C) must auto-exit cleanly via 150f timeout.
    {
        hal::MemoryBus ab;
        hal::Mvc2TeamSystem amvc;
        amvc.set_mode(hal::TeamMode::Mvc2_3v3);
        ab.write16(0xFF5104u, 0x0008u); // Battle
        ab.write8(0xFF5000u, 0x08u);    // Live round
        ab.write8(0xFF5101u, 0x03u);
        ab.write8(0xFF4000u, 1u);       // P1 Point = Ken (0x14)
        ab.write16(0xFF4052u, 0x0014u);
        ab.write16(0xFF4210u, 144u);
        ab.write16(0xFF4254u, 472u);    // ground_y
        ab.write8(0xFF4400u, 1u);       // P2 Point = Gambit (0x08)
        ab.write16(0xFF4452u, 0x0008u);
        ab.write16(0xFF4610u, 144u);
        ab.write8(0xFF4800u, 1u);       // P1 Partner = Ryu (0x12) assisting
        ab.write8(0xFF4801u, 1u);
        ab.write16(0xFF4852u, 0x0012u);
        ab.write16(0xFF4A10u, 120u);
        ab.write16(0xFF4A54u, 472u);
        ab.write16(0xFF4806u, 0x000Cu); // Stuck in hurt_st=0x0C!
        ab.write16(0xFF4810u, 400u);    // Airborne above ground

        auto st = amvc.capture();
        st.in_battle = 1u;
        st.battle_initialized = 1u;
        st.teams[0].point_index = 0u;
        st.teams[0].active_assist_index = 1u;
        st.teams[0].assist_prev_hp = 120u;
        st.teams[0].members[0] = hal::TeamMember{.char_id = 0x0014u, .role = static_cast<u8>(hal::FighterRoleState::Point), .green_hp = 144u, .red_hp = 144u, .initialized = 1u};
        st.teams[0].members[1] = hal::TeamMember{.char_id = 0x0012u, .role = static_cast<u8>(hal::FighterRoleState::AssistHit), .green_hp = 120u, .red_hp = 120u, .initialized = 1u};
        st.teams[0].members[2] = hal::TeamMember{.char_id = 0x0000u, .role = static_cast<u8>(hal::FighterRoleState::Inactive), .green_hp = 144u, .red_hp = 144u, .initialized = 1u};
        st.teams[1].members[0] = hal::TeamMember{.char_id = 0x0008u, .role = static_cast<u8>(hal::FighterRoleState::Point), .green_hp = 144u, .red_hp = 144u, .initialized = 1u};
        amvc.restore(st);

        // HP+HK during active Assist must mask HK!
        ab.input().p1 = {};
        ab.input().p1.hp = true;
        ab.input().p1.hk = true;
        amvc.pre_frame(ab);
        CHECK(ab.input().p1.hp && !ab.input().p1.hk);

        // Advance 180 frames with partner stuck in hurt_st=0x0C -> must auto-exit and deactivate!
        ab.input().p1 = {};
        for (int f = 0; f < 180; ++f) {
            amvc.pre_frame(ab);
            amvc.post_frame(ab);
        }
        CHECK(amvc.team(0).active_assist_index == 0xFFu);
        CHECK(ab.read8(0xFF4800u) == 0u); // Partner cleanly deactivated off-stage!
    }

    // 10. 3v3 VS / Loading screen detection, deterministic slide-in counter & Apocalypse boss guard
    {
        hal::MemoryBus vb;
        std::vector<u8> vrom(0x4000u, 0u);
        vb.load_program_rom(vrom, vrom);
        hal::Mvc2TeamSystem vmvc;
        vmvc.set_mode(hal::TeamMode::Mvc2_3v3);

        vb.write8(0xFF5100u, 1u);     // in_game = 1
        vb.write16(0xFF5104u, 0x0004u); // CharSelect / VS mode
        vb.write16(0xFF5144u, 2u);    // sub_phase = 2
        vb.write16(0xFF5146u, 0u);    // loop_phase = 0 (still picking)
        vb.write16(0xFF4052u, 0x0002u); // P1 Point = Cyclops
        vb.write16(0xFF4852u, 0x0000u); // P1 Partner = Wolverine
        vb.write16(0xFF4452u, 0x0012u); // P2 Point = Ryu
        vb.write16(0xFF4C52u, 0x0014u); // P2 Partner = Ken

        CHECK(!vmvc.is_vs_screen_active(vb)); // Inactive while still on Select Grid (loop=0)!

        // 1P Arcade Stage Map ("STAGE 01 DEATH VALLEY", loop_phase = 2) must stay 100% native!
        vb.write16(0xFF5146u, 2u);
        CHECK(!vmvc.is_vs_screen_active(vb));

        // Transition to actual VS screen (loop_phase = 4)
        vb.write16(0xFF5146u, 4u);
        CHECK(vmvc.is_vs_screen_active(vb));
        vmvc.pre_frame(vb);
        vmvc.pre_frame(vb);
        CHECK(vmvc.capture().vs_screen_frames == 2u);

        // Render 3v3 VS overlay (portraits-only, no text clutter; empty gfx_4bpp must stay clean & transparent!)
        std::vector<u16> fb(384u * 224u, 0x000Fu);
        std::vector<u8> rgba;
        vmvc.render_vs_3v3_overlay_rgba(vb, {}, 384, 224, fb, rgba, true);
        CHECK(rgba.size() == 384u * 224u * 4u);
        bool any_opaque = false;
        for (std::size_t i = 3u; i < rgba.size(); i += 4u) {
            if (rgba[i] != 0u) { any_opaque = true; break; }
        }
        CHECK(!any_opaque);

        // Apocalypse solo boss (0x10) must stay 100% native Capcom VS screen
        vb.write16(0xFF4452u, 0x0010u);
        CHECK(!vmvc.is_vs_screen_active(vb));
        vb.write16(0xFF4452u, 0x0012u);

        // 2v2 Arcade mode must stay 100% native Capcom VS screen
        vmvc.set_mode(hal::TeamMode::Arcade2v2);
        CHECK(!vmvc.is_vs_screen_active(vb));
    }

    return 0;
}

int test_mvc2_team_hyper_combo() {
    hal::MemoryBus bus;
    std::vector<u8> fake_rom(0x120000u, 0u);
    // Seed a valid animation-frame table for Juggernaut (3rd member, $52=0x0C) so the
    // pure-C++ virtual-fighter animation can select real pointers without any M68k code.
    constexpr u32 kAnimBase = 0x00118000u;
    constexpr u32 kAnimTbl  = 0x0008A930u; // 0x08A918 + 0x0C * 2
    fake_rom[kAnimTbl + 1u] = 0x11u;
    fake_rom[kAnimTbl + 2u] = 0x80u;
    fake_rom[kAnimBase + 0x2Au + 1u] = 0x10u;
    for (u32 p = 0u; p < 8u; ++p) {
        const u32 a = kAnimBase + 0x10u + p * 2u;
        const u16 off = static_cast<u16>(0x20u + p * 0x10u);
        fake_rom[a]      = static_cast<u8>(off >> 8);
        fake_rom[a + 1u] = static_cast<u8>(off & 0xFFu);
        fake_rom[kAnimBase + 0x30u + p * 0x10u + 7u] = static_cast<u8>(0x40u + p);
    }
    bus.load_program_rom(fake_rom, fake_rom);

    hal::Mvc2TeamSystem mvc;
    mvc.set_mode(hal::TeamMode::Mvc2_3v3);

    const auto setup_battle = [&]() {
        mvc.reset();
        bus.input().p1 = hal::PlayerInput{};
        bus.input().p2 = hal::PlayerInput{};
        bus.write16(0xFF5104u, 0x0008u);
        bus.write8(0xFF5100u, 0x01u);
        bus.write8(0xFF5000u, 0x08u);
        bus.write8(0xFF4000u, 1u);
        bus.write8(0xFF4800u, 0u);
        bus.write8(0xFF4400u, 1u);
        bus.write8(0xFF4C00u, 0u);
        bus.write16(0xFF4052u, 0x0012u); // P1 Point = Ryu
        bus.write16(0xFF4852u, 0x0002u); // P1 Partner = Cyclops
        bus.write16(0xFF4452u, 0x0000u); // P2 Point = Wolverine
        bus.write16(0xFF4C52u, 0x0014u); // P2 Partner = Ken
        bus.write16(0xFF400Cu, 0x0140u); // P1 Point X = 320
        bus.write16(0xFF4010u, 0x00C8u);
        bus.write16(0xFF4254u, 0x00C8u);
        bus.write8(0xFF40A3u, 1u);       // Facing right
        bus.write8(0xFF40A4u, 0u);       // Grounded
        bus.write16(0xFF4210u, 0x0090u);
        bus.write16(0xFF421Au, 0x0090u);
        bus.write8(0xFF4220u, 0u);
        bus.write16(0xFF4A10u, 0x0090u);
        bus.write16(0xFF4A1Au, 0x0090u);
        bus.write8(0xFF4A20u, 1u);
        bus.write16(0xFF440Cu, 0x0200u);
        bus.write16(0xFF4410u, 0x00C8u);
        bus.write16(0xFF4654u, 0x00C8u);
        bus.write8(0xFF44A3u, 0u);
        bus.write16(0xFF4610u, 0x0090u);
        bus.write16(0xFF4E10u, 0x0090u);
        bus.write8(0xFF4620u, 0u);
        bus.write8(0xFF4E20u, 1u);
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    };

    // 1. Two-bar MvC2 Team Hyper via LB+LT chord: Point + Partner 1 only.
    setup_battle();
    CHECK(mvc.living_count(0) == 3);
    CHECK(mvc.team(0).members[2].char_id == 0x000Cu); // deterministic 3rd pick = Juggernaut
    bus.write8(0xFF4214u, 2u);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 1u);
    CHECK(mvc.team(0).team_hyper_participants == 2u);
    CHECK(mvc.team(0).team_hyper_flash_timer == hal::Mvc2TeamSystem::kTeamHyperFlashFrames);
    CHECK(mvc.team(0).team_hyper_enter_frames == hal::Mvc2TeamSystem::kAssistEnterFrames);
    CHECK(bus.read8(0xFF4214u) == 0u); // 2 stocks consumed (native drain is clamped at 0)
    CHECK(bus.read8(0xFF4800u) == 1u);
    CHECK(bus.read8(0xFE0000u) == 0u); // No virtual Partner 2 on a 2-bar Hyper
    CHECK(mvc.active_assist_mask() == 1u);
    CHECK(mvc.active_team_hyper_p2_mask() == 0u);
    // Partner 1 starts in MvC2 jump-in arc (behind & above target_x = 320 - 35)
    CHECK(bus.read16(0xFF480Cu) == static_cast<u16>(320u - 35u - hal::Mvc2TeamSystem::kAssistEnterFrames * 4u));
    CHECK(bus.read8(0xFF4906u) == hal::Mvc2TeamSystem::kTeamHyperInvulnFrames);
    CHECK(bus.read8(0xFF40D6u) == 0x0Au); // Ryu Shinku Hadoken
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    // Finish the 8-frame jump-in arc -> lands at 320-35 and ignites Cyclops Mega Optic Blast!
    for (int f = 1; f < static_cast<int>(hal::Mvc2TeamSystem::kAssistEnterFrames); ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(0).team_hyper_enter_frames == 0u);
    CHECK(bus.read16(0xFF480Cu) == static_cast<u16>(320u - 35u));
    CHECK(bus.read8(0xFF4A59u) == 0x0Cu); // hardware partner joins the native VarCombo Hyper state
    CHECK(bus.read8(0xFF48D6u) == 0x04u); // Cyclops Mega Optic Blast hyper (0x011EDE)
    CHECK(bus.read8(0xFF48A0u) == 0x2Au); // partner runs the native hyper action

    // 2a. HP+HK must stay native Tag-In swap — it must NEVER steal the Team Hyper trigger.
    setup_battle();
    bus.write8(0xFF4214u, 3u);
    bus.input().p1.hp = true;
    bus.input().p1.hk = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 0u);
    CHECK(bus.read8(0xFF4214u) == 3u);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};

    // 2a-guard. Blocking / guardstun ($A0=0x24/0x26 or $F1!=0, where Capcom sub_015916 zeroes $06)
    //           and opponent Super Freeze (0xFF500A!=0) MUST block LB+LT Team Hyper Combo!
    setup_battle();
    bus.write8(0xFF4214u, 3u);
    bus.write16(0xFF4006u, 0x0000u); // sub_015916 explicitly clears $06(A6) on guard
    bus.write8(0xFF40A0u, 0x24u);    // Ground Guard (e.g. blocking Dhalsim's Yoga Inferno)
    bus.write8(0xFF40F1u, 0x0Cu);    // Guardstun flag
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 0u);
    CHECK(bus.read8(0xFF4214u) == 3u);
    CHECK(bus.read8(0xFF40A0u) == 0x24u);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    // Also verify $F1!=0 alone (between multi-hit guard frames) and opponent Super Freeze (0xFF500A=1)
    bus.write8(0xFF40A0u, 0x00u);
    bus.write8(0xFF40F1u, 0x0Cu);
    mvc.pre_frame(bus); // release edge
    mvc.post_frame(bus);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 0u);
    CHECK(bus.read8(0xFF4214u) == 3u);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    bus.write8(0xFF40F1u, 0x00u);
    bus.write8(0xFF500Au, 0x01u); // Opponent Super Freeze active
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 0u);
    CHECK(bus.read8(0xFF4214u) == 3u);
    mvc.post_frame(bus);
    bus.write8(0xFF500Au, 0x00u);
    bus.input().p1 = hal::PlayerInput{};

    // 2a-bis. Native Variable Combination (QCF + HP+HK -> $259 == 0x08) in 3v3 promotes to 2-char
    //         Team Hyper with $259 = 0x00 on Point so ALL 19 fighters play their Hyper voice lines!
    setup_battle();
    bus.write8(0xFF4214u, 3u); // Even with 3 stocks, QCF+HP+HK launches a 2-bar Double Hyper!
    bus.write8(0xFF40A0u, 0x2Au);
    bus.write8(0xFF4000u + 0x0259u, 0x08u); // Capcom native Variable Combination flag
    bus.write8(0xFF4000u + 0x0257u, 0x00u); // Before sub_011470 freeze
    mvc.post_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 1u);
    CHECK(mvc.team(0).team_hyper_participants == 2u);
    CHECK(bus.read8(0xFF4000u + 0x0259u) == 0x00u); // Full solo startup + voice ("Let's go, bub!")
    CHECK(bus.read8(0xFF4214u) == 1u); // Deducted exactly 2 stocks (3 - 2 = 1)

    // 2b. Three-bar Team Hyper via staggered LB -> LT chord (2 frames apart):
    //     validates 4-frame Xbox 360 digital LB / analog LT chord tolerance!
    setup_battle();
    bus.write8(0xFF4046u, 0x0Cu); // Native fighter OBJ priority ($46 = 0x0C -> spr_prio 6)
    // Simulate mid-combo stale move sub-phase ($8 != 0, $4C != 0) from canceling LP->LK->MP into Triple Hyper!
    bus.write32(0xFF4008u, 0x00000004u);
    bus.write8(0xFF404Cu, 0x02u);
    bus.write8(0xFF4214u, 3u);
    bus.input().p1.assist1 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_active == 0u);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    bus.input().p1.assist2 = true; // LT arrives 2 frames after LB release -> still triggers Triple Hyper!
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_participants == 3u);
    CHECK(bus.read32(0xFF4008u) == 0u); // $8(Point) cleared to phase 0 (prevents Wolverine infinite Berserker Barrage!)
    CHECK(bus.read8(0xFF404Cu) == 0u);  // $4C(Point) cleared to 0
    CHECK(mvc.team(0).macro_3p_frames == 0u);
    CHECK(mvc.team(0).macro_3k_frames == 0u);
    CHECK(bus.read8(0xFF4214u) == 0u);
    CHECK(bus.read8(0xFE0000u) == 1u);
    CHECK(mvc.active_team_hyper_p2_mask() == 1u);
    CHECK(bus.read16(0xFE000Cu) == static_cast<u16>(320u - 70u - hal::Mvc2TeamSystem::kAssistEnterFrames * 4u)); // Jump-in arc start
    CHECK(bus.read8(0xFE0046u) == 0x0Cu); // OBJ priority copied from Point (never 0 behind stage!)
    CHECK(bus.read8(0xFE0048u) == 9u);   // P1 Partner 2 borrows P2 Partner 1 OBJ palette slot 21..23 (0x9142A0, zero stage prop overlap!)
    CHECK(bus.read8(0xFE004Au) == 0xFFu);
    CHECK(bus.read32(0xFE0228u) == 0x9142A0u);
    // Native neutral init: zeroed input latches would be decoded as "hold back" -> walk away!
    CHECK(bus.read8(0xFE0082u) == 0x80u); // $82 neutral
    CHECK(bus.read8(0xFE0083u) == 0x80u); // $83 neutral
    CHECK(bus.read8(0xFE0001u) == 1u);
    CHECK(bus.read8(0xFE0002u) == 0u);  // P1 side
    CHECK(bus.read8(0xFE0003u) == 1u);
    CHECK(bus.read16(0xFE0044u) == 0x0080u);
    CHECK(bus.read32(0xFE00B0u) == 0xFF4400u); // opponent = P2 Point so hitboxes/projectiles land!
    CHECK(bus.read32(0xFE0224u) == 0xFF4000u); // $224 partner (Point) pointer
    CHECK(bus.read8(0xFF4259u) == 0x00u);      // Point uses normal Hyper flag so Capcom's sub_01140C triggers 44f Super Freeze + giant charbar!
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    // Complete 8-frame MvC2 jump-in arc -> Partner 2 lands at 320-70 and ignites its Hyper Combo!
    for (int f = 1; f < static_cast<int>(hal::Mvc2TeamSystem::kAssistEnterFrames); ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(bus.read16(0xFE000Cu) == static_cast<u16>(320u - 70u));
    CHECK(bus.read8(0xFE00A0u) == 0x2Au);
    CHECK(bus.read8(0xFE0259u) == 0x0Cu);
    CHECK(bus.read8(0xFE00D6u) != 0u);    // Real 0x011EDE hyper move ID installed!
    CHECK(bus.read16(0xFE0004u) == 2u);   // $4=2 (L_00C1C4 live combat, NOT $4=0 round-start intro!)

    // 2c. Initial ROM pose seeded before native tick runs; attack counter increments while $A0==0x2A,
    //     and Partner 1 ($48=6) stays distinct from Virtual Partner 2 ($48=9) during Triple Hyper.
    CHECK(bus.read32(0xFE008Cu) != 0u);
    CHECK(bus.read8(0xFF4848u) == 6u);
    CHECK(bus.read8(0xFE0048u) == 9u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).team_hyper_p2_attack_frames == 1u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(mvc.team(0).team_hyper_p2_attack_frames == 2u);

    // 3. 0.60x MvC2 Team Hyper damage scaling (~4 gray ruler segments; 40% floor refund — never zeroes 1..2 HP ticks!).
    mvc.pre_frame(bus);
    bus.write16(0xFF4610u, static_cast<u16>(0x0090u - 24u)); // raw 24 dmg -> 9 refunded -> 15 dealt
    mvc.post_frame(bus);
    CHECK(bus.read16(0xFF4610u) == 0x0081u); // 144 - 15 = 129
    // Verify 1 HP multi-hit tick (e.g. Royal Flush / Optic Blast) is NOT rounded to 0 damage!
    mvc.pre_frame(bus);
    bus.write16(0xFF4610u, 0x0080u); // raw 1 dmg
    mvc.post_frame(bus);
    CHECK(bus.read16(0xFF4610u) == 0x0080u); // 0 refunded -> full 1 HP dealt!
    for (int i = 0; i < 10; ++i) {
        mvc.pre_frame(bus);
        const u16 hp = bus.read16(0xFF4610u);
        bus.write16(0xFF4610u, static_cast<u16>(hp - 8u));
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(0).team_hyper_hit_count >= 10u);
    CHECK(bus.read8(0xFF46D5u) < 18u); // hitstun decayed below base after 8+ hits

    // 4. Partners finish Hyper and perform 14-frame MvC2 leap-out off-screen; both masks clear.
    for (int f = 0; f < 45; ++f) { // let the 42f Super Flash banner expire
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(mvc.team(0).team_hyper_flash_timer == 0u);
    bus.write8(0xFF48A0u, 0u);
    bus.write8(0xFE00A0u, 0u);
    mvc.pre_frame(bus);
    mvc.post_frame(bus);
    CHECK(bus.read8(0xFF4800u) == 1u); // both partners share the fixed lifetime
    CHECK(bus.read8(0xFE0000u) == 1u); // still alive before 96f
    CHECK(bus.read16(0xFE0004u) == 4u); // frozen at $4=4 (L_00E46A bare RTS) once $A0 leaves 0x2A!
    CHECK(mvc.active_team_hyper_p2_mask() == 1u);
    bool saw_leap_out = false;
    for (int f = 0; f < 120; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        if (mvc.team(0).team_hyper_leap_out_frames > 0u) saw_leap_out = true;
        if (bus.read8(0xFE0000u) == 0u) break;
    }
    CHECK(saw_leap_out);
    CHECK(bus.read8(0xFF4800u) == 0u); // HW partner cleanly leaped out & deactivated!
    CHECK(bus.read8(0xFE0000u) == 0u); // virtual partner cleanly gone at 96f (no lingering walk!)
    CHECK(mvc.team(0).team_hyper_active == 0u);
    CHECK(mvc.team(0).team_hyper_p2_active == 0u);
    CHECK(mvc.active_assist_mask() == 0u);
    CHECK(mvc.active_team_hyper_p2_mask() == 0u);
    CHECK(bus.read16(0xFF4052u) == 0x0012u); // Ryu still Point!
    CHECK(mvc.team(0).point_index == 0u);

    // 4b. Orphaned partner watchdog: if 0xFF4800 is left active idle outside Assist/Hyper/Tag
    //     (e.g. interrupted combo/tag transition), Mvc2TeamSystem cleanly dismisses it!
    bus.write8(0xFF4800u, 1u);
    bus.write8(0xFF4801u, 1u);
    bus.write8(0xFF48A0u, 0u);
    bus.write8(0xFF4A59u, 0u);
    for (int f = 0; f < 14; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(bus.read8(0xFF4800u) == 0u);
    CHECK(bus.read8(0xFF4801u) == 0u);
    CHECK(mvc.team(0).orphan_partner_frames == 0u);

    // 4c. sub_01DDE2 sprite-descriptor guard: corrupted $40(A0) (odd/low ROM or huge tile count)
    //     is cleanly zeroed before L_01DF20 can overflow OBJRAM and stall M68k; valid ROM headers pass.
    {
        std::vector<u8> rom_test(0x00020000u, 0u);
        // Valid sprite header at 0x00018000: fmt=0, cnt=12
        rom_test[0x00018002u] = 0x00u;
        rom_test[0x00018003u] = 0x0Cu;
        // Corrupted sprite header at 0x00018020: fmt=0, cnt=0x7000 (runaway L_01DF20)
        rom_test[0x00018022u] = 0x70u;
        rom_test[0x00018023u] = 0x00u;
        hal::MemoryBus sbus;
        sbus.load_program_rom(rom_test, rom_test);
        m68k::M68kContext ctx{};
        ctx.reset(sbus);
        ctx.a[7] = 0x00FF8000u;
        ctx.a[0] = 0x00FF6000u;
        // Case 1: odd low-ROM address (like 0x00001713 from frame 7731) -> zeroed
        sbus.write32(0x00FF6040u, 0x00001713u);
        ctx.push32(0x01DDE6u);
        CHECK(sbus.read32(0x00FF6040u) == 0u);
        // Case 2: huge tile count (0x7000) -> zeroed
        sbus.write32(0x00FF6040u, 0x00018020u);
        ctx.push32(0x01DDE6u);
        CHECK(sbus.read32(0x00FF6040u) == 0u);
        // Case 3: valid ROM sprite header (fmt=0, cnt=12) -> preserved untouched
        sbus.write32(0x00FF6040u, 0x00018000u);
        ctx.push32(0x01DDE6u);
        CHECK(sbus.read32(0x00FF6040u) == 0x00018000u);
    }

    // 5. All new state is CRC-hashed and restored bit-exact by GGPO rollback.
    net::FullMachineState s{};
    s.has_mvc2_team = 1u;
    s.bus.ext_fighter_ram[0] = 0x5Au;
    s.cpu.mvc2_team_hyper_p2_mask = 1u;
    s.cpu.mvc2_in_p2_hook = 1u;
    s.mvc2_team.teams[0].team_hyper_active = 1u;
    s.checksum_crc32 = net::compute_full_state_crc32(s);
    net::FullMachineState altered = s;
    CHECK(net::compute_full_state_crc32(altered) == s.checksum_crc32);
    altered.bus.checksum_crc32 ^= 1u; // Bus CRC covers ext_fighter_ram via MemoryBus::capture_state()
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.cpu.mvc2_team_hyper_p2_mask = 0u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.mvc2_team.teams[0].team_hyper_active = 0u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.mvc2_team.teams[0].orphan_partner_frames = 5u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.mvc2_team.teams[0].team_hyper_chord_buf[0] = 3u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.mvc2_team.teams[0].team_hyper_p2_attack_frames = 10u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);
    altered = s;
    altered.mvc2_team.teams[0].team_hyper_point_frames = 10u;
    CHECK(net::compute_full_state_crc32(altered) != s.checksum_crc32);

    std::vector<u8> opcodes(8u, 0u);
    std::unordered_map<u32, m68k::RecompFn> dispatch{};
    m68k::HybridRunner runner(bus, opcodes, dispatch);
    bus.write8(0xFE0000u, 0xA5u);
    runner.ctx().mvc2_team_hyper_p2_mask = 1u;
    runner.ctx().mvc2_assist_shield_mask = 3u;
    const auto full = net::capture_full_state(7u, bus, runner, nullptr, nullptr, nullptr, nullptr, &mvc);
    bus.write8(0xFE0000u, 0u);
    runner.ctx().mvc2_team_hyper_p2_mask = 0u;
    CHECK(net::restore_full_state(full, bus, runner, nullptr, nullptr, nullptr, nullptr, &mvc));
    CHECK(bus.read8(0xFE0000u) == 0xA5u);
    CHECK(runner.ctx().mvc2_team_hyper_p2_mask == 1u);
    CHECK(runner.ctx().mvc2_assist_shield_mask == 3u);

    // 6. Authentic Capcom Global Super Freeze (0xFF500A == 1) + Orange-Bar Partner Cut-In!
    setup_battle();
    bus.write8(0xFF5100u, 0x01u); // Active human game (not Attract/Title)
    bus.write8(0xFF5101u, 0x01u); // P1 active
    bus.write8(0xFF4214u, 3u);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(bus.read8(0xFF4259u) == 0x00u); // Point triggers Capcom's native sub_01140C Super Freeze!
    bus.write8(0xFF500Au, 1u);            // Simulate Capcom's active 44f Super Freeze (0xFF500A)
    mvc.post_frame(bus);
    // Advance past the 2-frame cascade delay so A1 orange bar is visible while frozen
    for (int f = 0; f < 8; ++f) mvc.post_frame(bus);
    std::vector<u16> fb_flash(384u * 224u, 0x000Fu);
    std::vector<u8> dummy_gfx(128u, 0x55u);
    std::array<hal::Rgba8, hal::kCps2PaletteColors> flash_pal{};
    mvc.render_native_3v3_hud(bus, dummy_gfx, 384, 224, fb_flash, flash_pal);
    CHECK(fb_flash[30u * 384u + 40u] == 0x000Fu); // Top band y=16..79 left 100% untouched for Capcom's giant charbar!
    bool banner_pixel = false;
    for (u16 px : fb_flash) {
        if (px != 0x000Fu) { banner_pixel = true; break; }
    }
    CHECK(banner_pixel);
    bus.write8(0xFF500Au, 0u);

    // Regression: a SOLO Hyper Combo (team_hyper_active == 0, OR opponent solo Super $257!=0)
    // must NEVER draw the 2/3-panel Team Hyper banner (leaves Capcom's native single portrait untouched!)
    {
        auto snap = mvc.capture();
        snap.teams[0].team_hyper_active = 0u;
        snap.teams[0].team_hyper_flash_timer = 20u; // Even if stale timer existed, active==0 blocks it!
        mvc.restore(snap);
        bus.write8(0xFF500Au, 1u);
        std::vector<u16> fb_solo(384u * 224u, 0x000Fu);
        mvc.render_native_3v3_hud(bus, dummy_gfx, 384, 224, fb_solo, flash_pal);
        bool solo_overwritten = false;
        for (u16 px : fb_solo) {
            if (px != 0x000Fu) { solo_overwritten = true; break; }
        }
        CHECK(!solo_overwritten);
        bus.write8(0xFF500Au, 0u);
    }

    // 7. Wolverine 2-bar regression: $D6=08 Berserker Barrage used to re-fire its hitbox forever
    //    and freeze the window. The partner now runs the hyper, but the re-fire guard must cap
    //    the action state and strip $D6/$259 so it can never loop.
    setup_battle();
    bus.write16(0xFF4852u, 0x0000u); // P1 Partner = Wolverine
    {
        auto snap = mvc.capture();
        snap.teams[0].members[1].char_id = 0x0000u;
        mvc.restore(snap);
    }
    bus.write8(0xFF4214u, 2u);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(mvc.team(0).team_hyper_participants == 2u);
    CHECK(bus.read8(0xFF4800u) == 1u);
    mvc.post_frame(bus);
    bus.input().p1 = hal::PlayerInput{};
    for (int f = 1; f < static_cast<int>(hal::Mvc2TeamSystem::kAssistEnterFrames); ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
    }
    CHECK(bus.read8(0xFF48D6u) == 0x08u); // Wolverine Berserker Barrage hyper installed on landing
    CHECK(bus.read8(0xFF4A59u) == 0x0Cu); // native VarCombo Hyper state
    CHECK(bus.read8(0xFF48A0u) == 0x2Au); // native action state advances the hyper
    for (int f = 0; f < static_cast<int>(hal::Mvc2TeamSystem::kTeamHyperVirtualExitFrames + hal::Mvc2TeamSystem::kAssistExitFrames) + 12; ++f) {
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        if (f == static_cast<int>(hal::Mvc2TeamSystem::kTeamHyperPartnerAttackFrames) + 2) {
            CHECK(bus.read8(0xFF48A0u) == 0u); // re-fire guard capped the action state
            CHECK(bus.read8(0xFF48D6u) == 0u); // ...and stripped the repeating special
            CHECK(bus.read8(0xFF4A59u) == 0u);
        }
    }
    CHECK(bus.read8(0xFF4800u) == 0u); // clean leap-out exit, no infinite hit loop

    // 8. Live-trace regression: outgoing partner HP/cid must be saved BEFORE the $A0..$21F
    //    clear, and a stale member $52=0 must be repaired (otherwise 3rd fighter spawns dead).
    setup_battle();
    bus.write16(0xFF4A10u, 0x0090u);      // outgoing hardware partner alive
    bus.write16(0xFF4852u, 0x0002u);      // outgoing partner cid = Cyclops
    auto stale = mvc.capture();
    stale.teams[0].members[0].char_id = 0u; // stale reserve member
    mvc.restore(stale);
    bus.write8(0xFF4214u, 3u);
    bus.input().p1.assist1 = true;
    bus.input().p1.assist2 = true;
    mvc.pre_frame(bus);
    CHECK(bus.read8(0xFF4800u) == 1u);
    CHECK(bus.read16(0xFF4852u) != 0u);         // repaired, never $52=0
    CHECK(bus.read8(0xFE0000u) == 1u);          // 3rd fighter actually spawned
    CHECK(bus.read16(0xFE0210u) == 0x0090u);    // ...and ALIVE, not 0 HP
    CHECK(bus.read16(0xFE0052u) != 0u);
    mvc.post_frame(bus);
    return 0;
}

// ============================================================================
// 007 T4.3 / T5.3 — Cross-feature synergy: Happy Birthday, Assist projectiles,
// Parry vs. opponent Assists and 3v3 Training Mode (all 3 members immortal).
// ============================================================================

/// Seeds a deterministic 3v3 live battle (P1: Ryu/Cyclops/Akuma, P2: Wolverine/Ken/Juggernaut)
/// directly on the bus, exactly like `test_mvc2_3v3_system` does after character select.
void seed_3v3_battle(hal::MemoryBus& bus) {
    bus.write16(0xFF5104u, 0x0008u); // Battle mode
    bus.write8(0xFF5100u, 0x01u);    // Active human game (not Attract/Intro)
    bus.write8(0xFF5000u, 0x08u);    // Live round
    bus.write8(0xFF4000u, 1u);       // P1 Point active
    bus.write8(0xFF4800u, 0u);       // P1 Partner benched
    bus.write16(0xFF4052u, 0x0012u); // Ryu
    bus.write16(0xFF4852u, 0x0002u); // Cyclops
    bus.write16(0xFF400Cu, 0x0140u);
    bus.write16(0xFF4010u, 0x00C8u);
    bus.write16(0xFF4054u, 0x00C8u); // Ground Y
    bus.write8(0xFF40A3u, 1u);
    bus.write16(0xFF4210u, 0x0090u);
    bus.write16(0xFF421Au, 0x0090u);
    bus.write8(0xFF4220u, 0x00u);
    bus.write16(0xFF4A10u, 0x0090u);
    bus.write16(0xFF4A1Au, 0x0090u);
    bus.write8(0xFF4A20u, 0x01u);

    bus.write8(0xFF4400u, 1u);       // P2 Point active
    bus.write8(0xFF4C00u, 0u);       // P2 Partner benched
    bus.write16(0xFF4452u, 0x0000u); // Wolverine
    bus.write16(0xFF4C52u, 0x0014u); // Ken
    bus.write16(0xFF440Cu, 0x0160u);
    bus.write16(0xFF4410u, 0x00C8u);
    bus.write16(0xFF4454u, 0x00C8u);
    bus.write8(0xFF44A3u, 0u);
    bus.write16(0xFF4610u, 0x0090u);
    bus.write16(0xFF461Au, 0x0090u);
    bus.write8(0xFF4620u, 0x00u);
    bus.write16(0xFF4E10u, 0x0090u);
    bus.write16(0xFF4E1Au, 0x0090u);
    bus.write8(0xFF4E20u, 0x01u);
}

int test_mvc2_cross_feature_synergy() {
    // ------------------------------------------------------------------
    // 1. Happy Birthday: pending-hit mirror from Point onto the active Assist
    // ------------------------------------------------------------------
    {
        hal::MemoryBus hb;
        // P2 Point carries a pending hit registered by P1's Assist (0xFF4800).
        hb.write8(0xFF4400u + 0x87u, 0x03u);          // $87 pending hit id
        hb.write32(0xFF4400u + 0x88u, 0xFF4800u);     // $88 attacker = P1 Assist
        hb.write8(0xFF4400u + 0x80u, 0x21u);          // $80 requested hit reaction
        hb.write8(0xFF4400u + 0x81u, 0x1Au);
        hb.write8(0xFF4400u + 0x85u, 0x02u);          // $85 impact frame
        hb.write8(0xFF4C00u, 1u);                     // P2 Assist on screen ($0 = 1)
        hb.write8(0xFF4C00u + 0x0106u, 0u);           // ...and vulnerable

        // Mask bit 1 = P2 Assist active; P1 side must stay untouched.
        hb.write8(0xFF4800u + 0x87u, 0u);
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0x03u);
        CHECK(hb.read32(0xFF4C00u + 0x88u) == 0xFF4800u);
        CHECK(hb.read8(0xFF4C00u + 0x80u) == 0x21u);
        CHECK(hb.read8(0xFF4800u + 0x87u) == 0u);

        // Startup / clean-exit invulnerability ($106 != 0) blocks the mirror.
        hb.write8(0xFF4C00u + 0x87u, 0u);
        hb.write8(0xFF4C00u + 0x0106u, 4u);
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0u);

        // Off-screen Assist ($0 == 0) blocks the mirror.
        hb.write8(0xFF4C00u + 0x0106u, 0u);
        hb.write8(0xFF4C00u, 0u);
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0u);

        // Same-team attacker is never mirrored, and an inactive mask is a no-op.
        hb.write8(0xFF4C00u, 1u);
        hb.write32(0xFF4400u + 0x88u, 0xFF4C00u);
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0u);
        hb.write32(0xFF4400u + 0x88u, 0xFF4800u);
        hal::mirror_pending_hits_to_assists(hb, 0x00u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0u);

        // A pending hit the Assist already owns is never overwritten.
        hb.write8(0xFF4C00u + 0x87u, 0x07u);
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0x07u);

        // An Assist standing far away from the strike is NOT caught by the same hit.
        hb.write8(0xFF4C00u + 0x87u, 0u);
        hb.write16(0xFF440Cu, 0x0080u); // P2 Point X = 128
        hb.write16(0xFF4C0Cu, 0x0300u); // P2 Assist X = 768 (far away)
        hal::mirror_pending_hits_to_assists(hb, 0x02u);
        CHECK(hb.read8(0xFF4C00u + 0x87u) == 0u);
        hb.write16(0xFF4C0Cu, 0x00A0u); // Assist right beside the Point (160 vs 128)

        // End-to-end wiring: the real `JSR $0007C600` (return address 0x00A50A) hook fires the
        // mirror right before Capcom's damage pass, without touching `recomp_out/`.
        hal::MemoryBus hook_bus;
        hook_bus.write8(0xFF4400u + 0x87u, 0x05u);
        hook_bus.write32(0xFF4400u + 0x88u, 0xFF4800u);
        hook_bus.write8(0xFF4C00u, 1u);
        hook_bus.write8(0xFF4C00u + 0x87u, 0u);
        m68k::M68kContext ctx;
        ctx.reset(hook_bus);
        ctx.mvc2_assist_shield_mask = 0x02u;
        ctx.push32(0x00A50Au);
        CHECK(hook_bus.read8(0xFF4C00u + 0x87u) == 0x05u);
        CHECK(hook_bus.read32(0xFF4C00u + 0x88u) == 0xFF4800u);
    }

    // ------------------------------------------------------------------
    // 2. Assist projectiles survive CHAR_ASSIST_EXIT: a whole Assist cycle
    //    never writes Work RAM outside the 4 native fighter structs.
    // ------------------------------------------------------------------
    {
        hal::MemoryBus bus;
        seed_3v3_battle(bus);
        bus.write8(0xFF5100u, 0x01u); // Active human game (not Attract/Intro/Title)
        bus.write8(0xFF5101u, 0x01u); // Active human player joined (not Attract/Opening Intro)
        hal::Mvc2TeamSystem mvc;
        mvc.set_mode(hal::TeamMode::Mvc2_3v3);
        mvc.pre_frame(bus);
        mvc.post_frame(bus);

        // Plant fake projectile/entity blobs in free Work RAM around the fighters.
        for (u32 addr = 0xFF5100u; addr < 0xFF5100u + 0x200u; addr += 2u) {
            bus.write16(addr, static_cast<u16>((addr * 7u) & 0xFFFFu));
        }
        auto before = std::vector<u8>(bus.work_ram().begin(), bus.work_ram().end());

        // Call P2 Assist 1 (Ken) via LK+MK and let the full ENTER -> ATTACK -> EXIT cycle finish.
        bus.input().p2 = hal::PlayerInput{};
        bus.input().p2.lk = true;
        bus.input().p2.mk = true;
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        bus.input().p2 = hal::PlayerInput{};
        for (int f = 0; f < 160 && mvc.assist_on_screen(1); ++f) {
            mvc.pre_frame(bus);
            mvc.post_frame(bus);
        }
        CHECK(!mvc.assist_on_screen(1));
        CHECK(bus.read8(0xFF4C00u) == 0u); // Assist slot cleanly deactivated

        const auto after = bus.work_ram();
        bool clobbered = false;
        u32 clobber_addr = 0u;
        for (std::size_t i = 0; i < after.size(); ++i) {
            const u32 addr = 0xFF0000u + static_cast<u32>(i);
            const bool fighter_struct = (addr >= 0xFF4000u && addr < 0xFF5000u);
            const bool team_mirror    = (addr >= 0xFF50B0u && addr < 0xFF50B8u); // sub_00FF98 mirror words
            if (fighter_struct || team_mirror) continue;
            if (before[i] != after[i]) {
                clobbered = true;
                clobber_addr = addr;
                break;
            }
        }
        if (clobbered) std::printf("  [FAIL] Assist cycle clobbered Work RAM at 0x%06X\n", clobber_addr);
        CHECK(!clobbered); // Projectile/entity RAM outside the fighter structs is untouched!
    }

    // ------------------------------------------------------------------
    // 3. SF3 Parry vs. an opponent MvC2 Assist: the Assist is the fighter
    //    that actually gets the 16f Parry Freeze (not the opponent Point).
    // ------------------------------------------------------------------
    {
        hal::MemoryBus bus;
        hal::ParrySystem parry;
        parry.set_mode(hal::ParryMode::Classic);

        bus.write16(0xFF5104u, 0x0008u);
        bus.write8(0xFF5100u, 0x01u);
        bus.write8(0xFF5000u, 0x08u);
        bus.write8(0xFF4000u, 1u);       // P1 Point (Ryu) attacking
        bus.write8(0xFF4220u, 0x00u);
        bus.write8(0xFF4800u, 1u);       // P1 Assist (Cyclops) attacking
        bus.write32(0xFF48B0u, 0xFF4400u); // Assist $B0 -> P2 Point (its registered target)
        bus.write8(0xFF48A0u, 0x2Au);      // Assist $A0 = special/attack
        bus.write16(0xFF4852u, 0x0002u);
        bus.write8(0xFF4400u, 1u);       // P2 Point (Wolverine) defending
        bus.write8(0xFF4620u, 0x00u);
        bus.write8(0xFF44A3u, 0x00u);    // P2 faces left -> Forward = Left
        bus.write8(0xFF44A4u, 0x00u);
        bus.write16(0xFF4610u, 0x0090u);
        bus.write16(0xFF461Au, 0x0090u);
        bus.write8(0xFF4214u, 0x00u);    // P1 super level
        bus.write8(0xFF4614u, 0x00u);    // P2 super level
        bus.write16(0xFF4612u, 0x0000u); // P2 gauge

        bus.input() = hal::InputState{};
        bus.input().p2.left = true;      // Tap Forward -> parry window on the defending Point
        parry.pre_frame(bus);
        CHECK(parry.window_frames(1) == 5u);
        CHECK(bus.read8(0xFF4547u) == 2u); // P2 $147 armed

        bus.write8(0xFF4885u, 0x08u);       // Native melee hitstop on attacking Assist
        bus.write8(0xFF451Cu, 0x01u);       // guard contact ($11C)
        bus.write8(0xFF44E2u, 0x00u);       // Mid height
        bus.write8(0xFF44A0u, 0x24u);       // Ground guard state
        bus.write16(0xFF4610u, 0x008Cu);    // 4 chip damage
        bus.write16(0xFF461Au, 0x008Eu);
        bus.write8(0xFF453Au, 0x14u);
        bus.write16(0xFF443Eu, 0x0010u);
        bus.write32(0xFF4414u, 0xFFFD0000u);

        const u8 chain = parry.post_frame(bus);
        CHECK(chain == 1u);
        CHECK(bus.read16(0xFF4610u) == 0x0090u);  // 0 damage
        CHECK(bus.read8(0xFF4485u) == 12u);       // defender freeze
        CHECK(bus.read8(0xFF4885u) == 16u);       // Assist that actually hit is frozen
        CHECK(bus.read8(0xFF4085u) == 0u);        // P1 Point was NOT the attacker
        CHECK(bus.read16(0xFF4612u) == 14u);      // +14 meter on the defender Point
    }

    // ------------------------------------------------------------------
    // 4. Training Mode + 3v3: all 3 P2 members immortal & Assist damage tracked
    // ------------------------------------------------------------------
    {
        hal::MemoryBus bus;
        seed_3v3_battle(bus);
        bus.write8(0xFF5100u, 0x01u); // Active human game (not Attract/Intro/Title)
        bus.write8(0xFF5101u, 0x01u); // Active human player joined (not Attract/Opening Intro)
        hal::Mvc2TeamSystem mvc;
        mvc.set_mode(hal::TeamMode::Mvc2_3v3);
        hal::TrainingSystem train;
        train.set_mode(hal::TrainingMode::P2Infinite);
        train.bind_team_system(&mvc);
        CHECK(train.team_system() == &mvc);

        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        CHECK(mvc.living_count(1) == 3);

        // Off-screen bank reserve (member #2) is immortal in Training Mode.
        auto snap = mvc.capture();
        snap.teams[1].members[2].green_hp = 10u;
        snap.teams[1].members[2].red_hp   = 40u;
        mvc.restore(snap);
        train.pre_frame(bus);
        train.post_frame(bus);
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        CHECK(mvc.team(1).members[2].green_hp == 0x0090u);
        CHECK(mvc.team(1).members[2].red_hp == 0x0090u);

        // Call P2 Assist 1 (Ken) via LK+MK and verify damage taken by the Assist is tracked & visible.
        bus.input().p2 = hal::PlayerInput{};
        bus.input().p2.lk = true;
        bus.input().p2.mk = true;
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        bus.input().p2 = hal::PlayerInput{};
        CHECK(mvc.assist_on_screen(1));

        train.pre_frame(bus);                     // records pre-step Assist HP (144)
        bus.write16(0xFF4E10u, 0x0090u - 20u);    // simulated 20 HP hit on the Assist
        train.post_frame(bus);
        CHECK(train.p2_combo_damage() == 20u);    // Assist damage tracked (Happy Birthday DMG HUD!)
        CHECK(train.p2_last_hit_damage() == 20u);
        CHECK(bus.read16(0xFF4E10u) == 0x0090u - 20u); // Damage stays visible on the Assist

        // Lethal hit on the Assist can never KO it in Training Mode.
        bus.write16(0xFF4E10u, 0x0000u);
        train.post_frame(bus);
        CHECK(bus.read16(0xFF4E10u) == 0x0090u);

        // Snapshot roundtrip keeps the new partner-tracking fields deterministic.
        const auto tsnap = train.capture();
        train.reset();
        train.restore(tsnap);
        CHECK(train.capture().idle_frames_partner[0] == tsnap.idle_frames_partner[0]);
        CHECK(train.capture().pre_partner_hp[1] == tsnap.pre_partner_hp[1]);
    }

    // ------------------------------------------------------------------
    // 5. Tag-In bookkeeping: after tagging Sabretooth in, Assist 1 must summon
    //    Wolverine (the old Point), never the fighter already on screen.
    // ------------------------------------------------------------------
    {
        hal::MemoryBus bus;
        seed_3v3_battle(bus);
        bus.write8(0xFF5100u, 0x01u); // Active human game (not Attract/Intro/Title)
        bus.write8(0xFF5101u, 0x01u); // Active human player joined (not Attract/Opening Intro)
        bus.write16(0xFF4052u, 0x0000u); // Point = Wolverine
        bus.write16(0xFF4852u, 0x0002u); // Partner = Cyclops
        hal::Mvc2TeamSystem mvc;
        mvc.set_mode(hal::TeamMode::Mvc2_3v3);
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        auto snap = mvc.capture();
        snap.teams[0].members[0].char_id = 0x0000u; // Wolverine
        snap.teams[0].members[1].char_id = 0x0002u; // Cyclops
        snap.teams[0].members[2].char_id = 0x000Au; // Sabretooth
        mvc.restore(snap);

        // Hold LT (A2 = Sabretooth) -> loads him into the Partner HW slot and pulses HP+HK.
        bus.input().p1 = hal::PlayerInput{};
        bus.input().p1.assist2 = true;
        for (int f = 0; f < hal::Mvc2TeamSystem::kHoldTagFrames; ++f) {
            mvc.pre_frame(bus);
            mvc.post_frame(bus);
        }
        bus.input().p1 = hal::PlayerInput{};
        CHECK(mvc.team(0).slot_member[1] == 2u);
        CHECK(bus.read16(0xFF4852u) == 0x000Au);

        // Native tag swap (sub_010250): $220 flips and the tagged fighter lands in the Point
        // slot; the Partner slot keeps the old partner char (observed on the real ROM).
        bus.write8(0xFF4220u, 0x01u);
        bus.write8(0xFF4A20u, 0x00u);
        bus.write16(0xFF4052u, 0x000Au); // Sabretooth is now the Point
        bus.write16(0xFF4852u, 0x0002u); // Partner slot still holds Cyclops
        mvc.pre_frame(bus);
        mvc.post_frame(bus);
        CHECK(mvc.team(0).point_index == 2u);        // bookkeeping follows the hardware
        CHECK(mvc.team(0).slot_member[1] == 1u);     // ...and knows the slot holds Cyclops

        // Let the synthetic HP+HK tag pulse drain before the next chord.
        for (int f = 0; f < 4; ++f) {
            mvc.pre_frame(bus);
            mvc.post_frame(bus);
        }
        CHECK(mvc.team(0).tag_pulse_frames == 0u);

        // Assist 1 (LK+MK) must reload Wolverine into the slot instead of re-summoning Sabretooth.
        bus.input().p1 = hal::PlayerInput{};
        bus.input().p1.lk = true;
        bus.input().p1.mk = true;
        mvc.pre_frame(bus);
        bus.input().p1 = hal::PlayerInput{};
        CHECK(mvc.team(0).active_assist_index == 0u);
        CHECK(bus.read16(0xFF4852u) == 0x0000u); // Wolverine really loaded in 0xFF4800
        mvc.post_frame(bus);
    }
    return 0;
}

int test_button_config_menu() {
    // 1. GamepadButtonMap default layout, clean swap without duplicates, and Guide Coin fallback.
    auto map = hal::GamepadButtonMap::default_capcom();
    CHECK(map.get(hal::GameButtonAction::Lp) == hal::PadControl::X);
    CHECK(map.get(hal::GameButtonAction::Hk) == hal::PadControl::RT);

    // Swapping LP -> A must cleanly move LK to X (no duplicate A binding).
    map.bind_with_swap(hal::GameButtonAction::Lp, hal::PadControl::A);
    CHECK(map.get(hal::GameButtonAction::Lp) == hal::PadControl::A);
    CHECK(map.get(hal::GameButtonAction::Lk) == hal::PadControl::X);

    hal::GamepadSnapshot pad{};
    pad.connected = true;
    pad.btn_a = true;
    pad.btn_guide = true; // Guide fallback for Coin when Coin == Back & Guide unbound
    hal::PlayerInput pinp{};
    hal::merge_gamepad_into_player(pad, pinp, 10000, 8000, true, &map);
    CHECK(pinp.lp && !pinp.lk);
    CHECK(pinp.coin);

    // Once Guide is explicitly bound to Start, Guide no longer triggers Coin fallback.
    map.bind_with_swap(hal::GameButtonAction::Start, hal::PadControl::Guide);
    pinp = hal::PlayerInput{};
    hal::merge_gamepad_into_player(pad, pinp, 10000, 8000, true, &map);
    CHECK(pinp.start && !pinp.coin);

    // Hitbox / custom directional remapping on Gamepad (AUTO + custom DPad/RStick/Button bindings).
    CHECK(map.get(hal::GameButtonAction::Up) == hal::PadControl::Auto);
    map.bind_with_swap(hal::GameButtonAction::Up, hal::PadControl::RStickUp);
    map.bind_with_swap(hal::GameButtonAction::Left, hal::PadControl::L3);
    hal::GamepadSnapshot hbox{};
    hbox.connected = true;
    hbox.axis_ry = -25000; // Right Stick Up -> custom Up
    hbox.btn_l3 = true;    // L3 -> custom Left
    hbox.dpad_down = true; // AUTO -> D-Pad Down still works!
    pinp = hal::PlayerInput{};
    hal::merge_gamepad_into_player(hbox, pinp, 10000, 8000, true, &map);
    CHECK(pinp.up && pinp.down && pinp.left && !pinp.right);
    // Reset Up/Left back to Auto for clean INI test
    map.set(hal::GameButtonAction::Up, hal::PadControl::DpadUp);
    map.set(hal::GameButtonAction::Left, hal::PadControl::Auto);

    // 2. INI persistence round-trip for P1 & P2 custom button & directional maps.
    hal::RuntimeConfig cfg_save{};
    cfg_save.pad_maps[0] = map;
    cfg_save.pad_maps[1].bind_with_swap(hal::GameButtonAction::Hp, hal::PadControl::L3);
    const std::filesystem::path ini_path = std::filesystem::temp_directory_path() / "xmvsf_test_btn_cfg.ini";
    CHECK(hal::save_runtime_config(ini_path, cfg_save));
    hal::RuntimeConfig cfg_load{};
    CHECK(hal::load_runtime_config(ini_path, cfg_load));
    std::error_code ec;
    std::filesystem::remove(ini_path, ec);
    CHECK(cfg_load.pad_maps[0] == cfg_save.pad_maps[0]);
    CHECK(cfg_load.pad_maps[1] == cfg_save.pad_maps[1]);

    // 3. OverlayMenu interactive BUTTON CONFIG sub-menu + live capture (directions + buttons).
    hal::OverlayMenu menu;
    menu.open();
    hal::InputState idle{};
    // Release initial edge latch
    (void)menu.update_menu_input(idle, false, false, cfg_load);
    // Navigate down 9 times to item 9 (BUTTON CONFIG)
    for (int i = 0; i < 9; ++i) {
        hal::InputState dn{};
        dn.p1.down = true;
        (void)menu.update_menu_input(dn, false, false, cfg_load);
        (void)menu.update_menu_input(idle, false, false, cfg_load);
    }
    CHECK(menu.selected_index() == 9);
    // Confirm -> enters BUTTON CONFIG sub-menu
    (void)menu.update_menu_input(idle, true, false, cfg_load);
    (void)menu.update_menu_input(idle, false, false, cfg_load);
    CHECK(menu.is_in_button_config());
    CHECK(!menu.is_capturing_button());

    // Move down 2 (past Player & Device to UP) and press Confirm -> captures RStickUp
    {
        hal::InputState dn{};
        dn.p1.down = true;
        for (int s = 0; s < 2; ++s) {
            (void)menu.update_menu_input(dn, false, false, cfg_load);
            (void)menu.update_menu_input(idle, false, false, cfg_load);
        }
    }
    (void)menu.update_menu_input(idle, true, false, cfg_load);
    CHECK(menu.is_capturing_button());
    const hal::MenuAction act_up = menu.update_menu_input(idle, false, false, cfg_load, hal::PadControl::RStickUp);
    CHECK(act_up == hal::MenuAction::SettingsChanged);
    CHECK(!menu.is_capturing_button());
    CHECK(cfg_load.pad_maps[0].get(hal::GameButtonAction::Up) == hal::PadControl::RStickUp);
    (void)menu.update_menu_input(idle, false, false, cfg_load); // release latched nav edge

    // Move down 3 (to RIGHT = row 5) and capture RStickRight; holding right on next frame must NOT cycle to AUTO!
    {
        hal::InputState dn{};
        dn.p1.down = true;
        for (int s = 0; s < 3; ++s) {
            (void)menu.update_menu_input(dn, false, false, cfg_load);
            (void)menu.update_menu_input(idle, false, false, cfg_load);
        }
    }
    (void)menu.update_menu_input(idle, true, false, cfg_load);
    CHECK(menu.is_capturing_button());
    const hal::MenuAction act_rt = menu.update_menu_input(idle, false, false, cfg_load, hal::PadControl::RStickRight);
    CHECK(act_rt == hal::MenuAction::SettingsChanged);
    CHECK(cfg_load.pad_maps[0].get(hal::GameButtonAction::Right) == hal::PadControl::RStickRight);
    // Simulate newly-bound RIGHT still held on the very next frame
    {
        hal::InputState rt_held{};
        rt_held.p1.right = true;
        (void)menu.update_menu_input(rt_held, false, false, cfg_load);
        (void)menu.update_menu_input(idle, false, false, cfg_load);
    }
    CHECK(cfg_load.pad_maps[0].get(hal::GameButtonAction::Right) == hal::PadControl::RStickRight);

    // Move down 1 (to LIGHT PUNCH = row 6) and capture R3
    {
        hal::InputState dn{};
        dn.p1.down = true;
        (void)menu.update_menu_input(dn, false, false, cfg_load);
        (void)menu.update_menu_input(idle, false, false, cfg_load);
    }
    (void)menu.update_menu_input(idle, true, false, cfg_load);
    CHECK(menu.is_capturing_button());

    // Render capture overlay cleanly
    std::vector<u8> rgba;
    hal::MenuStatusInfo st{};
    menu.render_rgba(cfg_load, st, rgba);
    CHECK(rgba.size() == static_cast<std::size_t>(hal::OverlayMenu::kCanvasWidth * hal::OverlayMenu::kCanvasHeight * 4));

    // Feed captured PadControl::R3 -> binds LP to R3 and emits SettingsChanged
    const hal::MenuAction act = menu.update_menu_input(idle, false, false, cfg_load, hal::PadControl::R3);
    CHECK(act == hal::MenuAction::SettingsChanged);
    CHECK(!menu.is_capturing_button());
    CHECK(cfg_load.pad_maps[0].get(hal::GameButtonAction::Lp) == hal::PadControl::R3);
    (void)menu.update_menu_input(idle, false, false, cfg_load); // release latched nav edge

    // Verify scrolling reaches START (row 14), COIN (row 15), RESET (row 16), and BACK (row 17)
    {
        hal::InputState dn{};
        dn.p1.down = true;
        for (int s = 0; s < 11; ++s) { // 6 -> 17 (BACK TO MENU)
            (void)menu.update_menu_input(dn, false, false, cfg_load);
            (void)menu.update_menu_input(idle, false, false, cfg_load);
        }
        (void)menu.update_menu_input(idle, true, false, cfg_load);
        CHECK(!menu.is_in_button_config());
    }
    return 0;
}

int test_training_mode_pro() {
    hal::MemoryBus bus;
    std::vector<u8> rom(0x360000u, 0u);
    // Seed a valid ROM box geometry table at 0x35A800:
    //   box[1] = Hurtbox (cx=-4, hw=20, cy=-84, hh=10)
    //   box[2] = Hitbox  (cx=-39, hw=32, cy=-75, hh=9)
    //   box[3] = Pushbox (cx=0, hw=26, cy=-44, hh=44)
    auto write_be16_rom = [&](u32 off, i16 val) {
        const u16 u = static_cast<u16>(val);
        rom[off + 0u] = static_cast<u8>((u >> 8) & 0xFFu);
        rom[off + 1u] = static_cast<u8>(u & 0xFFu);
    };
    write_be16_rom(0x35A800u + 1u * 8u + 0u, -4);
    write_be16_rom(0x35A800u + 1u * 8u + 2u, 20);
    write_be16_rom(0x35A800u + 1u * 8u + 4u, -84);
    write_be16_rom(0x35A800u + 1u * 8u + 6u, 10);
    write_be16_rom(0x35A800u + 2u * 8u + 0u, -39);
    write_be16_rom(0x35A800u + 2u * 8u + 2u, 32);
    write_be16_rom(0x35A800u + 2u * 8u + 4u, -75);
    write_be16_rom(0x35A800u + 2u * 8u + 6u, 9);
    write_be16_rom(0x35A800u + 3u * 8u + 0u, 0);
    write_be16_rom(0x35A800u + 3u * 8u + 2u, 26);
    write_be16_rom(0x35A800u + 3u * 8u + 4u, -44);
    write_be16_rom(0x35A800u + 3u * 8u + 6u, 44);
    bus.load_program_rom(rom, rom);

    bus.write16(0xFF5104u, 0x0008u); // Battle
    bus.write8(0xFF5100u, 0x01u);    // Active human game
    bus.write8(0xFF5101u, 0x01u);    // P1 joined
    bus.write8(0xFF5000u, 0x08u);    // Active round
    bus.write8(0xFF4000u, 1u);       // P1 active
    bus.write8(0xFF4400u, 1u);       // P2 active
    bus.write16(0xFF4210u, 0x0090u);
    bus.write16(0xFF4610u, 0x0090u);
    bus.write16(0xFF400Cu, 200u);
    bus.write16(0xFF4010u, 200u);
    bus.write8(0xFF404Bu, 1u);       // Facing right
    bus.write32(0xFF406Cu, 0x35A800u);
    bus.write16(0xFF4074u, 1u);      // Head hurtbox
    bus.write16(0xFF4070u, 2u);      // Active attack hitbox
    bus.write16(0xFF407Cu, 3u);      // Pushbox
    bus.write8(0xFF4082u, 0x80u);    // CanHit gate
    bus.write8(0xFF4083u, 0x80u);    // CanBeHit gate

    hal::TrainingSystem tr;
    tr.set_mode(hal::TrainingMode::Full);
    tr.set_show_hitboxes(true);
    tr.set_show_input_history(true);
    tr.set_show_frame_data(true);

    // 1. Input History + Hitbox collection
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.right = true;
    bus.input().p1.lp = true;
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.input_history_count() == 1u);
    CHECK(tr.input_history_at(0).dir_mask == 1u);
    CHECK(tr.input_history_at(0).btn_mask == 1u);
    CHECK(tr.collision_box_count() == 3u); // Push + Hurt + Hit

    // 1b. BUG-03: 2nd attack box (0x72) and 4th hurtbox (0x7A) are emitted;
    //     bit15 on an attack box means throw range (not a hitbox) and must be skipped.
    bus.write16(0xFF4072u, 3u);
    bus.write16(0xFF407Au, 1u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 5u); // Push + 2 Hurt (0x74,0x7A) + 2 Hit (0x70,0x72)
    bus.write16(0xFF4072u, 0x8001u);       // bit15 set -> throw range, ignored as hitbox
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 4u);
    bus.write16(0xFF4072u, 0u);
    bus.write16(0xFF407Au, 0u);

    // 1c. Gates: 0x83 == 0 hides hurtboxes, 0x82 == 0 hides attack boxes
    bus.write8(0xFF4083u, 0u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 2u); // Push + Hit
    bus.write8(0xFF4083u, 0x80u);
    bus.write8(0xFF4082u, 0u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 2u); // Push + Hurt
    bus.write8(0xFF4082u, 0x80u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 3u);

    // 1d. BUG-03: player-owned objects (projectiles) are enumerated through the per-player
    //     registry (0xFFE3D4 for P1, terminated by the P1 point pointer 0xFF4000).
    bus.write32(0xFFE3D4u, 0xFFE000u);   // P1 registry slot -> object
    bus.write32(0xFFE3D0u, 0xFF4000u);   // sentinel terminates the list
    bus.write32(0xFFE524u, 0xFF4400u);   // P2 registry empty
    bus.write8(0xFFE000u + 0x00u, 1u);
    bus.write16(0xFFE000u + 0x0Cu, 200u);
    bus.write16(0xFFE000u + 0x10u, 200u);
    bus.write8(0xFFE000u + 0x4Bu, 1u);
    bus.write32(0xFFE000u + 0x6Cu, 0x35A800u);
    bus.write16(0xFFE000u + 0x70u, 2u);  // projectile hitbox
    bus.write16(0xFFE000u + 0x74u, 1u);  // projectile hurtbox
    bus.write8(0xFFE000u + 0x82u, 0x80u);
    bus.write8(0xFFE000u + 0x83u, 0x80u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 5u); // P1 Push+Hurt+Hit + projectile Hurt+Hit
    bus.write32(0xFFE3D4u, 0xFF4000u);     // despawn projectile
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.collision_box_count() == 3u);

    // 2. Frame Data: 2f startup -> 2f active -> P1 recovers 3f before P2 -> ADV +3F!
    bus.write16(0xFF4070u, 0u);
    bus.write8(0xFF40A0u, 0u);
    bus.write8(0xFF4064u, 0u);
    tr.pre_frame(bus);
    tr.post_frame(bus);

    bus.write8(0xFF40A0u, 0x28u); // Attack starts (startup f1): action 0x28 + attack phase 0x80
    bus.write8(0xFF4064u, 0x80u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    bus.write16(0xFF4070u, 2u);   // Hitbox active (startup = 2f, active f1)
    bus.write8(0xFF44D5u, 10u);   // P2 enters hitstun
    tr.pre_frame(bus);
    tr.post_frame(bus);
    tr.pre_frame(bus);            // active f2
    tr.post_frame(bus);
    bus.write16(0xFF4070u, 0u);
    bus.write8(0xFF40A0u, 0u);    // P1 recovers!
    bus.write8(0xFF4064u, 0u);
    tr.pre_frame(bus);
    tr.post_frame(bus);
    for (int i = 0; i < 2; ++i) { // P2 still in hitstun for 2 more frames
        tr.pre_frame(bus);
        tr.post_frame(bus);
    }
    bus.write8(0xFF44D5u, 0u);    // P2 recovers 3 frames after P1 -> +3F advantage!
    tr.pre_frame(bus);
    tr.post_frame(bus);
    CHECK(tr.frame_data().has_startup);
    CHECK(tr.frame_data().last_startup == 2u);
    CHECK(tr.frame_data().last_active == 2u);
    CHECK(tr.frame_data().has_advantage);
    CHECK(tr.frame_data().last_advantage == 3);

    // 2b. Walk/crouch (action != 0, attack phase 0x64 == 0) must not start a measurement (BUG-04)
    hal::TrainingSystem tr_walk;
    tr_walk.set_mode(hal::TrainingMode::Full);
    tr_walk.set_show_frame_data(true);
    bus.write16(0xFF4070u, 0u);
    bus.write8(0xFF4064u, 0u);
    bus.write8(0xFF44D5u, 0u);
    for (u8 act : {u8{0x02u}, u8{0x0Cu}}) {
        bus.write8(0xFF40A0u, act);
        bus.write16(0xFF4070u, 2u);   // hitbox index set, but not an attack (0x64 == 0)
        tr_walk.pre_frame(bus);
        tr_walk.post_frame(bus);
    }
    CHECK(!tr_walk.frame_data().has_startup);

    // 2c. Hitstop freezes startup: 1f startup, 5f hitstop, then active hitbox -> startup stays 2f (BUG-04)
    hal::TrainingSystem tr_hs;
    tr_hs.set_mode(hal::TrainingMode::Full);
    tr_hs.set_show_frame_data(true);
    bus.write16(0xFF4070u, 0u);
    bus.write8(0xFF44D5u, 0u);
    bus.write8(0xFF40A0u, 0x28u);
    bus.write8(0xFF4064u, 0x80u);
    tr_hs.pre_frame(bus);
    tr_hs.post_frame(bus);            // startup f1
    bus.write8(0xFF4085u, 6u);        // P1 hitstop
    for (int i = 0; i < 5; ++i) {
        tr_hs.pre_frame(bus);
        tr_hs.post_frame(bus);
    }
    bus.write8(0xFF4085u, 0u);
    bus.write16(0xFF4070u, 2u);       // hitbox active on the unfrozen frame
    tr_hs.pre_frame(bus);
    tr_hs.post_frame(bus);
    CHECK(tr_hs.frame_data().has_startup);
    CHECK(tr_hs.frame_data().last_startup == 2u);

    // 3. P2 Dummy Record -> Loop Playback!
    tr.toggle_dummy_record();
    CHECK(tr.dummy_state() == hal::TrainingSystem::DummyState::Recording);
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.hp = true;
    tr.pre_frame(bus);
    CHECK(bus.input().p2.hp && !bus.input().p1.hp); // P1 redirected to P2 while recording!
    tr.post_frame(bus);
    tr.toggle_dummy_record();
    CHECK(tr.dummy_state() == hal::TrainingSystem::DummyState::Idle);
    CHECK(tr.dummy_recorded_frames() == 1u);

    tr.toggle_dummy_playback(true);
    CHECK(tr.dummy_state() == hal::TrainingSystem::DummyState::Looping);
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p2 = hal::PlayerInput{};
    tr.pre_frame(bus);
    CHECK(bus.input().p2.hp); // Replayed recorded HP into P2!
    tr.post_frame(bus);

    // 4. Overlay render & INI round-trip for Training Pro toggles
    std::vector<u8> rgba;
    tr.render_overlay_rgba(384, 224, rgba, true);
    CHECK(rgba.size() == 384u * 224u * 4u);

    hal::RuntimeConfig cfg{};
    cfg.training_hitboxes = true;
    cfg.training_inputs = false;
    cfg.training_framedata = true;
    const std::filesystem::path ini = std::filesystem::temp_directory_path() / "xmvsf_test_trn_pro.ini";
    CHECK(hal::save_runtime_config(ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(ini, loaded));
    std::error_code ec;
    std::filesystem::remove(ini, ec);
    CHECK(loaded.training_hitboxes && !loaded.training_inputs && loaded.training_framedata);
    return 0;
}

int test_native_3v3_hud() {
    hal::MemoryBus bus;
    // Build a minimal ROM containing:
    // - Battle HUD portrait tile table at 0x0073F6 for char_id2 = 0x00, 0x02, 0x04, 0x12, 0x14, 0x16
    // - Palette master table at 0x001145A8 pointing to 0x00120000 with distinct CPS-2 RGB444 colors
    std::vector<u8> rom(0x00130000u, 0u);
    auto write_be16_rom = [&](u32 off, u16 val) {
        rom[off + 0u] = static_cast<u8>((val >> 8u) & 0xFFu);
        rom[off + 1u] = static_cast<u8>(val & 0xFFu);
    };
    auto write_be32_rom = [&](u32 off, u32 val) {
        rom[off + 0u] = static_cast<u8>((val >> 24u) & 0xFFu);
        rom[off + 1u] = static_cast<u8>((val >> 16u) & 0xFFu);
        rom[off + 2u] = static_cast<u8>((val >> 8u) & 0xFFu);
        rom[off + 3u] = static_cast<u8>(val & 0xFFu);
    };

    // Map portrait tile word = 0x0001..0x0003 for all test characters (tile_code = 0x15401..0x15403)
    for (u32 cid = 0u; cid <= 0x24u; cid += 2u) {
        const u32 tbl = 0x000073F6u + (cid << 3u);
        write_be16_rom(tbl + 0u, 0x0001u);
        write_be16_rom(tbl + 2u, 0x0002u);
        write_be16_rom(tbl + 4u, 0x0003u);
        write_be32_rom(0x001145A8u + cid * 2u, 0x00120000u);
    }
    // Distinct warm gold/red CPS-2 palette at 0x00120000 (16 words)
    for (u32 c = 0u; c < 15u; ++c) {
        write_be16_rom(0x00120000u + c * 2u, static_cast<u16>(0xFF82u));
    }
    bus.load_program_rom(rom, rom);

    // Build synthetic 4bpp GFX buffer containing tiles up to 0x15420 filled with color index 5
    std::vector<u8> gfx_4bpp(static_cast<std::size_t>(0x15430u) * 128u, 0x55u);

    hal::Mvc2TeamSystem team;
    team.set_mode(hal::TeamMode::Mvc2_3v3);
    auto snap = team.capture();
    snap.in_battle = 1u;
    snap.teams[0].point_index = 0u;
    snap.teams[0].members[0] = hal::TeamMember{.char_id = 0x00u, .role = static_cast<u8>(hal::FighterRoleState::Point), .green_hp = 144u, .red_hp = 144u, .initialized = 1u};
    snap.teams[0].members[1] = hal::TeamMember{.char_id = 0x02u, .role = static_cast<u8>(hal::FighterRoleState::Inactive), .green_hp = 144u, .red_hp = 144u, .initialized = 1u}; // A1 alive
    snap.teams[0].members[2] = hal::TeamMember{.char_id = 0x04u, .role = static_cast<u8>(hal::FighterRoleState::Inactive), .green_hp = 72u, .red_hp = 108u, .initialized = 1u};  // A2 half green, 75% red
    snap.teams[1].point_index = 0u;
    snap.teams[1].members[0] = hal::TeamMember{.char_id = 0x12u, .role = static_cast<u8>(hal::FighterRoleState::Point), .green_hp = 144u, .red_hp = 144u, .initialized = 1u};
    snap.teams[1].members[1] = hal::TeamMember{.char_id = 0x14u, .role = static_cast<u8>(hal::FighterRoleState::Inactive), .green_hp = 144u, .red_hp = 144u, .initialized = 1u}; // A1 alive
    snap.teams[1].members[2] = hal::TeamMember{.char_id = 0x16u, .role = static_cast<u8>(hal::FighterRoleState::Inactive), .green_hp = 144u, .red_hp = 144u, .initialized = 1u}; // A2 full green
    team.restore(snap);

    std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
    live_pal[12u * 16u + 3u] = hal::Rgba8{11, 22, 33, 255};   // Sentinel in CPS-2 CRAM range
    live_pal[248u * 16u + 3u] = hal::Rgba8{44, 55, 66, 255};  // Sentinel in SecretRoster range

    // 1. Auto-hide during Attract/Opening Demo (0xFF5101 == 0) AND when Capcom hides Battle HUD (0xFFFA9C == 0)
    bus.write8(0xFF5101u, 0x00u);
    bus.write16(0xFFFA9Cu, 0x0087u);
    std::vector<u16> fb(384u * 224u, 0x000Fu);
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb, live_pal);
    CHECK(fb[52u * 384u + 155u] == 0x000Fu); // Untouched in Attract/Demo!

    bus.write8(0xFF5100u, 0x01u); // Active human game (not Attract/Title)
    bus.write8(0xFF5101u, 0x01u); // P1 joined
    bus.write16(0xFFFA9Cu, 0x0000u);
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb, live_pal);
    CHECK(fb[52u * 384u + 155u] == 0x000Fu); // Untouched when HUD hidden!

    // 2. Active Battle HUD (0xFF5101 != 0 && 0xFFFA9C != 0 && both Point fighters live) on 384x224
    bus.write16(0xFFFA9Cu, 0x0087u);
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb, live_pal);
    CHECK(fb[52u * 384u + 155u] == 0x000Fu); // Untouched during Opening Intro ("COMBINE YOUR POWERS") when fighters inactive!

    bus.write8(0xFF4000u, 0x01u); // P1 Point active
    bus.write8(0xFF4400u, 0x01u); // P2 Point active
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb, live_pal);

    // Zero overlap with Capcom's native Point portrait (y=14..36) & Partner Bar #2 (y=35..38)
    CHECK(fb[30u * 384u + 10u]  == 0x000Fu);
    CHECK(fb[36u * 384u + 100u] == 0x000Fu);

    // Palette isolation: CRAM (12) and SecretRoster (248) untouched; HUD bar (244) & A2 portraits (241/243) populated
    CHECK(live_pal[12u * 16u + 3u].r == 11u && live_pal[12u * 16u + 3u].g == 22u);
    CHECK(live_pal[248u * 16u + 3u].r == 44u && live_pal[248u * 16u + 3u].g == 55u);
    CHECK(live_pal[244u * 16u + 6u].g > 200u); // Capcom green HP core
    CHECK(live_pal[241u * 16u + 5u].r > 200u); // Decoded warm gold/red from ROM 0x00120000 for P1 A2

    // P1 A2 3rd parallelogram life bar at y=52 (below name + drop shadow): right-to-left fill -> green (6), red (9), empty (1)
    CHECK(fb[52u * 384u + 155u] == static_cast<u16>((244u << 8u) | 6u));
    CHECK(fb[52u * 384u + 85u]  == static_cast<u16>((244u << 8u) | 9u));
    CHECK(fb[52u * 384u + 42u]  == static_cast<u16>((244u << 8u) | 10u));
    // Capcom gray measurement ruler directly below Bar #3 at y=54
    CHECK(fb[54u * 384u + 100u] == static_cast<u16>((244u << 8u) | 10u));

    // P2 A2 3rd parallelogram life bar at y=52 (below name + drop shadow): full green (cidx 6)
    CHECK(fb[52u * 384u + 230u] == static_cast<u16>((244u << 8u) | 6u));
    CHECK(fb[52u * 384u + 340u] == static_cast<u16>((244u << 8u) | 6u));

    // P1 A2 (3rd fighter) mini-portrait sits in Box #2 (y=39..56) directly beside A2's bar (pal 241);
    // y=60..77 stays completely clear (no orphan 3rd box below)!
    CHECK(fb[46u * 384u + 14u] == static_cast<u16>((241u << 8u) | 5u));
    CHECK(fb[64u * 384u + 14u] == 0x000Fu);

    // 3. Widescreen 480x224 (ox = 48): bar anchored cleanly at ox + 38 .. ox + 174
    std::vector<u16> fb_wide(480u * 224u, 0x000Fu);
    team.render_native_3v3_hud(bus, gfx_4bpp, 480, 224, fb_wide, live_pal);
    CHECK(fb_wide[51u * 480u + (48u + 155u)] == static_cast<u16>((244u << 8u) | 6u));

    // 4. KO reserve desaturation & empty bar
    snap.teams[0].members[2].green_hp = 0u;
    snap.teams[0].members[2].red_hp = 0u;
    snap.teams[0].members[2].role = static_cast<u8>(hal::FighterRoleState::Ko);
    team.restore(snap);
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb, live_pal);
    const auto ko_col = live_pal[241u * 16u + 5u];
    CHECK(ko_col.r == ko_col.g && ko_col.g == ko_col.b && ko_col.r < 120u);
    CHECK(fb[51u * 384u + 155u] == static_cast<u16>((244u << 8u) | 10u));

    // 5. Capcom OBJ layer priority: fighters/hitsparks/combo numbers (obj_mask bit 7) pass IN FRONT of 3v3 HUD!
    std::vector<u16> fb_prio(384u * 224u, 0x000Fu);
    std::vector<u8> obj_mask(384u * 224u, 0x00u);
    const std::size_t fighter_px = 46u * 384u + 14u; // Inside P1 A1 portrait
    fb_prio[fighter_px]  = 0x0C07u;                  // Fighter sprite pixel (pal 12, cidx 7)
    obj_mask[fighter_px] = 0x80u;                    // Claimed by OBJ sprite
    team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb_prio, live_pal, obj_mask);
    CHECK(fb_prio[fighter_px] == 0x0C07u);           // Fighter stays IN FRONT!
    CHECK(fb_prio[46u * 384u + 15u] == static_cast<u16>((241u << 8u) | 5u)); // Adjacent background gets A2 portrait!

    // 6. Single-Bar 3-Character Giant Super Flash Cut-In (y=32..95 ONLY, zero extra bars!):
    //    Sets up synthetic ROM Giant Portrait macro (0x000FB396) and verifies Point (pal 240),
    //    A1 (pal 243), A2 (pal 246) render side-by-side inside the single y=32..95 orange bar (pal 249).
    {
        std::vector<u8> rom_cutin(0x002C0000u, 0u);
        auto wr16 = [&](u32 addr, u16 v) {
            rom_cutin[addr]     = static_cast<u8>(v >> 8u);
            rom_cutin[addr + 1] = static_cast<u8>(v & 0xFFu);
        };
        auto wr32 = [&](u32 addr, u32 v) {
            wr16(addr, static_cast<u16>(v >> 16u));
            wr16(addr + 2u, static_cast<u16>(v & 0xFFFFu));
        };
        // Point (char 0), A1 (char 2), A2 (char 4) all point to a 1-sprite 64x64 Giant Portrait using tile 0x10000
        const u32 anim_addr = 0x000FB3C8u;
        const u32 spr_ptr   = 0x002A7528u;
        const u32 pos_ptr   = 0x002BFE32u;
        for (u32 cid = 0u; cid <= 4u; cid += 2u) {
            wr16(0x000FB396u + cid, static_cast<u16>(anim_addr - 0x000FB396u));
        }
        wr32(anim_addr + 4u, spr_ptr);
        wr16(spr_ptr + 0u, 0x0002u);
        wr16(spr_ptr + 4u, 0x0000u); // 1 sprite (cnt = 0 + 1)
        wr32(spr_ptr + 6u, pos_ptr);
        wr16(spr_ptr + 10u, 0x0000u); // tile16 = 0 -> code = 0x10000
        rom_cutin[spr_ptr + 12u] = 0x33u; // 64x64 (nx=4, ny=4)
        rom_cutin[spr_ptr + 13u] = 0x00u; // pal_off = 0
        wr16(pos_ptr + 0u, 0x0000u); // pos_hdr = 0 (16-bit deltas)
        wr16(pos_ptr + 2u, 0x0000u); // dx = 0
        wr16(pos_ptr + 4u, 0x0000u); // dy = 0
        bus.load_program_rom(rom_cutin, rom_cutin);

        // Fill tile 0x10000..0x1003F in gfx_4bpp with solid pixel 5
        std::vector<u8> gfx_giant((0x10040u) * 128u, 0x55u);

        snap.teams[0].members[0].char_id = 0x0000u;
        snap.teams[0].members[1].char_id = 0x0002u;
        snap.teams[0].members[2].char_id = 0x0004u;
        snap.teams[0].members[2].green_hp = 144u;
        snap.teams[0].members[2].red_hp = 144u;
        snap.teams[0].members[2].role = static_cast<u8>(hal::FighterRoleState::Inactive);
        snap.teams[0].team_hyper_active = 1u;
        snap.teams[0].team_hyper_participants = 3u;
        snap.teams[0].team_hyper_flash_timer = 24u; // 20 frames elapsed -> all 3 slid in!
        team.restore(snap);
        bus.write16(0xFFFA9Cu, 0x0000u); // Capcom hides normal HUD during Super Flash
        bus.write8(0xFF4000u + 0x4Bu, 0u); // Facing left -> Front=78, Mid=196, Back=314

        // While 0xFF500A == 0 (Super Freeze not yet active), Cut-In stays hidden
        bus.write8(0x00FF500Au, 0u);
        std::vector<u16> fb_pre(384u * 224u, 0x000Fu);
        team.render_native_3v3_hud(bus, gfx_giant, 384, 224, fb_pre, live_pal, obj_mask);
        CHECK(fb_pre[60u * 384u + 78u] == 0x000Fu);

        // Once 0xFF500A == 1 (Super Freeze active), all 3 Giant Portraits appear in ONE y=32..95 bar!
        bus.write8(0x00FF500Au, 1u);
        std::vector<u16> fb_cutin(384u * 224u, 0x000Fu);
        team.render_native_3v3_hud(bus, gfx_giant, 384, 224, fb_cutin, live_pal, obj_mask);
        CHECK(fb_cutin[31u * 384u + 192u] == 0x000Fu); // Above single bar untouched!
        CHECK(fb_cutin[96u * 384u + 192u] == 0x000Fu); // Below single bar untouched (no extra bars!)
        CHECK(fb_cutin[60u * 384u + 78u]  == static_cast<u16>((240u << 8u) | 5u)); // Point (pal 240, Front)
        CHECK(fb_cutin[60u * 384u + 196u] == static_cast<u16>((243u << 8u) | 5u)); // A1 (pal 243, Mid)
        CHECK(fb_cutin[60u * 384u + 314u] == static_cast<u16>((246u << 8u) | 5u)); // A2 (pal 246, Back)
        CHECK(live_pal[249u * 16u + 3u].r > 220u && live_pal[249u * 16u + 3u].g > 120u && live_pal[249u * 16u + 3u].b < 20u); // Fiery orange bar!
    }

    // 7. 3v3 Character Select: Pick #2 standing sprite capture (pal 14 when Pick #1 = Wolverine)
    //    + mid-echelon recomposite during Pick #3 (pal 232) + live Card #3 portrait preview!
    {
        bus.load_program_rom(rom, rom);
        bus.write8(0xFF5101u, 0x01u);            // P1 active
        bus.write16(0xFF4000u + 0x52u, 0x0000u); // P1 Pick #1 = Wolverine -> Partner uses OBJ pal 14!
        bus.write16(0xFF4800u + 0x52u, 0x0002u); // P1 Pick #2 = Cyclops
        bus.write8(0xFF5180u + 0x03u, 1u);       // locked_count = 1

        // Place a synthetic Pick #2 standing sprite in OBJ RAM (pal 14, screen x=40, y=100 -> bx=104, by=116)
        // With obj_xoffs=0, obj_yoffs=0 -> xoffs=64, yoffs=16, origin_x=64, origin_y=16 -> screen (x,y) = (xw&3FF, yw&3FF)
        auto write_obj = [&](u32 idx, u16 xw, u16 yw, u16 cw, u16 aw) {
            const u32 addr = 0x700000u + idx * 8u;
            bus.write16(addr + 0u, xw);
            bus.write16(addr + 2u, yw);
            bus.write16(addr + 4u, cw);
            bus.write16(addr + 6u, aw);
        };
        write_obj(0u, 40u, 100u, 0x0001u, 0x000Eu); // 1x1 tile at (40,100), pal 14 (0x0E)
        write_obj(1u, 0u, 0x8000u, 0u, 0xFF00u);   // CPS-2 OBJ sentinel

        live_pal[14u * 16u + 5u] = hal::Rgba8{180, 90, 240, 255}; // Custom Violet color on Pick #2!

        // Stage 1 (Pick #2 confirmed): capture Pick #2 standing sprite & live custom palette
        auto s3 = team.capture();
        s3.in_battle = 0u;
        s3.in_char_select = 1u;
        s3.teams[0].pick3_stage = 1u;
        s3.teams[0].members[0].char_id = 0x0000u;
        s3.teams[0].members[1].char_id = 0x0002u;
        team.restore(s3);
        std::vector<u16> fb_sel(384u * 224u, 0x000Fu);
        team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb_sel, live_pal);

        // Stage 2 (picking Pick #3 = Storm 0x04): Pick #2 recomposites at (40+22, 100-28) = (62, 72) with pal 232!
        // Stands IN FRONT of Select Grid (pal 230), behind Pick #3 (pal 14) and 1P/2P cursor (pal 27)!
        bus.write16(0xFF4800u + 0x52u, 0x0004u); // Hovering Storm for Pick #3
        s3.teams[0].pick3_stage = 2u;
        team.restore(s3);
        fb_sel.assign(384u * 224u, 0x000Fu);
        fb_sel[74u * 384u + 63u] = static_cast<u16>((230u << 8u) | 2u); // Select Grid border (fighter stands IN FRONT!)
        fb_sel[74u * 384u + 64u] = static_cast<u16>((14u << 8u) | 3u);  // Pick #3 foreground pixel
        fb_sel[74u * 384u + 65u] = static_cast<u16>((27u << 8u) | 2u);  // 1P/2P cursor badge (stays on top)
        team.render_native_3v3_hud(bus, gfx_4bpp, 384, 224, fb_sel, live_pal);

        CHECK(fb_sel[74u * 384u + 63u] == static_cast<u16>((232u << 8u) | 5u)); // Saved Pick #2 stands IN FRONT of grid!
        CHECK(live_pal[232u * 16u + 5u].r == 180u && live_pal[232u * 16u + 5u].b == 240u); // Custom color preserved!
        CHECK(fb_sel[74u * 384u + 64u] == static_cast<u16>((14u << 8u) | 3u));  // Pick #3 stays in front!
        CHECK(fb_sel[74u * 384u + 65u] == static_cast<u16>((27u << 8u) | 2u));  // Cursor badge stays on top!
        // Card #3 (cx0 = 2 + 2*38 = 78, y = 2..23) renders live hovered Storm portrait (pal 242, cidx 5)!
        CHECK(fb_sel[12u * 384u + 96u] == static_cast<u16>((242u << 8u) | 5u));
    }
    return 0;
}

int test_patch_system_phase1() {
    hal::MemoryBus bus;
    hal::PatchSystem ps;

    // 1. Missing file is clean & inactive (off by default, preserves pure Arcade)
    const auto missing = ps.load_from_file(std::filesystem::temp_directory_path() / "xmvsf_no_such_patches.ini");
    CHECK(missing.ok && missing.errors.empty());
    CHECK(ps.section_count() == 0u && !ps.any_active());

    // 2. Parse valid sections + invalid lines -> readable errors without crashing, valid entries still load!
    const char* ini = R"(
# Comment line
patch = 0xFF4214, u8, freeze, 3 ; outside section -> error

[bad_header
[infinite_meter]
patch = 0xFF4214, u8, freeze, 3
patch = $FF4210, u16, freeze, 0x0090
patch = 0xFF5200, u32, freeze, 0x12345678
patch = 0xFF4215, u16, freeze, 1 ; unaligned u16 -> error
patch = 0x001000, u8, freeze, 1  ; ROM address (non-writable) -> error
patch = 0xFF4214, u8, freeze, 300 ; overflow u8 -> error
patch = 0xFF4214, u64, freeze, 1 ; unknown type -> error
patch = 0xFF4214, u8, bogus, 1   ; unknown mode -> error

[one_shot]
patch = 0xFF5102, u16, write_once, 42
)";
    const auto parsed = ps.load_from_string(ini);
    CHECK(!parsed.ok);
    CHECK(parsed.errors.size() == 7u);
    CHECK(ps.section_count() == 2u);
    CHECK(!ps.any_active()); // All sections start OFF by default!

    // Disabled sections must never touch RAM
    bus.write8(0xFF4214u, 0u);
    bus.write16(0xFF5102u, 0u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 0u);
    CHECK(bus.read16(0xFF5102u) == 0u);

    // 3. Freeze mode (u8, u16, u32): re-applies every frame even after game overwrites RAM
    const u32 hash_off = ps.config_hash();
    CHECK(ps.set_section_enabled("infinite_meter", true));
    CHECK(ps.any_active());
    CHECK(ps.config_hash() != hash_off);

    ps.apply_pre_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 3u);
    CHECK(bus.read16(0xFF4210u) == 0x0090u);
    CHECK(bus.read32(0xFF5200u) == 0x12345678u);

    // Game mutates RAM -> next apply_pre_frame freezes it back
    bus.write8(0xFF4214u, 1u);
    bus.write16(0xFF4210u, 0x0020u);
    bus.write32(0xFF5200u, 0u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 3u);
    CHECK(bus.read16(0xFF4210u) == 0x0090u);
    CHECK(bus.read32(0xFF5200u) == 0x12345678u);

    // 4. WriteOnce mode: writes exactly once, respects subsequent game writes, and round-trips via Snapshot!
    CHECK(ps.set_section_enabled("one_shot", true));
    const auto snap_before = ps.capture();
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5102u) == 42u);
    bus.write16(0xFF5102u, 99u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5102u) == 99u); // Must NOT overwrite again!

    // Restore pre-write snapshot (simulating GGPO rollback) -> write_once fires again deterministically!
    ps.restore(snap_before);
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5102u) == 42u);

    // 5. File round-trip test
    const std::filesystem::path pfile = std::filesystem::temp_directory_path() / "xmvsf_test_patches.ini";
    {
        std::ofstream ofs(pfile);
        ofs << "[demo]\npatch = 0xFF4214, u8, freeze, 2\n";
    }
    const auto from_disk = ps.load_from_file(pfile);
    std::error_code ec;
    std::filesystem::remove(pfile, ec);
    CHECK(from_disk.ok && from_disk.errors.empty());
    CHECK(ps.section_count() == 1u && !ps.is_section_enabled("demo"));
    return 0;
}

int test_patch_system_phase2() {
    hal::MemoryBus bus;
    hal::PatchSystem ps;

    // 1. Conditional `when` mode across operators (==, !=, <, >=) + invalid `when` diagnostics
    const char* ini = R"(
[battle_meter]
patch = 0xFF4214, u8, when, 3, 0xFF5104, u16, ==, 0x0008
patch = 0xFF5204, u16, when, 0x0090, 0xFF5208, u8, <, 50
patch = 0xFF4214, u8, when, 3 ; missing condition fields -> error
patch = 0xFF4214, u8, when, 3, 0xFF5104, u16, ??, 8 ; bad op -> error

[one_shot_rb]
patch = 0xFF5210, u16, write_once, 0xBEEF
)";
    const auto parsed = ps.load_from_string(ini);
    CHECK(!parsed.ok && parsed.errors.size() == 2u);
    CHECK(ps.section_count() == 2u);

    CHECK(ps.set_section_enabled("battle_meter", true));
    bus.write16(0xFF5104u, 0x0004u); // Char Select (not Battle)
    bus.write8(0xFF4214u, 0u);
    bus.write8(0xFF5208u, 80u);      // >= 50 -> condition false
    bus.write16(0xFF5204u, 0x0010u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 0u);
    CHECK(bus.read16(0xFF5204u) == 0x0010u);

    // Conditions become true -> both `when` patches fire!
    bus.write16(0xFF5104u, 0x0008u); // Battle!
    bus.write8(0xFF5208u, 20u);      // < 50!
    ps.apply_pre_frame(bus);
    CHECK(bus.read8(0xFF4214u) == 3u);
    CHECK(bus.read16(0xFF5204u) == 0x0090u);

    // 2. Output-only visual badge renders when active, empty when off
    std::vector<u8> badge;
    ps.render_badge_rgba(384, 224, badge, true);
    bool has_badge_px = false;
    for (std::size_t i = 3u; i < badge.size(); i += 4u) {
        if (badge[i] != 0u) { has_badge_px = true; break; }
    }
    CHECK(has_badge_px);

    // 3. FullMachineState capture/restore round-trips `applied_once` deterministically!
    std::vector<u8> dummy_rom(0x200u, 0u);
    bus.load_program_rom(dummy_rom, dummy_rom);
    const std::unordered_map<u32, m68k::RecompFn> empty_dispatch;
    m68k::HybridRunner runner(bus, dummy_rom, empty_dispatch);
    CHECK(ps.set_section_enabled("one_shot_rb", true));
    const auto full_before = net::capture_full_state(10u, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, &ps);
    CHECK(full_before.has_patches == 1u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5210u) == 0xBEEFu);
    bus.write16(0xFF5210u, 0x1111u);
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5210u) == 0x1111u);

    CHECK(net::restore_full_state(full_before, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, &ps));
    ps.apply_pre_frame(bus);
    CHECK(bus.read16(0xFF5210u) == 0xBEEFu); // Rollback restored write_once latch!

    // 4. OverlayMenu RAM PATCHES submenu + INI persistence in xmvsf_config.ini (RF-03)
    hal::RuntimeConfig cfg{};
    hal::OverlayMenu menu;
    menu.set_patch_sections({"battle_meter", "one_shot_rb"});
    menu.open();
    hal::InputState neutral{};
    // Wait for initial edge clear
    (void)menu.update_menu_input(neutral, false, false, cfg);
    // Navigate down 16 items to RAM PATCHES (item 16)
    for (int i = 0; i < 16; ++i) {
        hal::InputState down{};
        down.p1.down = true;
        (void)menu.update_menu_input(down, false, false, cfg);
        (void)menu.update_menu_input(neutral, false, false, cfg);
    }
    // Open RAM PATCHES submenu and toggle first section ("battle_meter") ON
    (void)menu.update_menu_input(neutral, true, false, cfg);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(menu.is_in_patch_menu());
    const auto act = menu.update_menu_input(neutral, true, false, cfg);
    CHECK(act == hal::MenuAction::SettingsChanged);
    CHECK(cfg.enabled_patch_sections.size() == 1u && cfg.enabled_patch_sections[0] == "battle_meter");

    const std::filesystem::path cfg_path = std::filesystem::temp_directory_path() / "xmvsf_test_patch_cfg.ini";
    CHECK(hal::save_runtime_config(cfg_path, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(cfg_path, loaded));
    std::error_code ec;
    std::filesystem::remove(cfg_path, ec);
    CHECK(loaded.enabled_patch_sections.size() == 1u && loaded.enabled_patch_sections[0] == "battle_meter");
    return 0;
}

int test_patch_system_phase3_watches() {
    hal::MemoryBus bus;
    hal::PatchSystem ps;

    const char* ini = R"(
[watch_test]
watch = 0xFF4214, u8, p1_meter
watch = 0xFF5200, u16, hp_word
watch = 0xFF5201, u16, unaligned_err
watch = 0xFF4214, u99, bad_type
)";
    const auto parsed = ps.load_from_string(ini);
    CHECK(!parsed.ok && parsed.errors.size() == 2u);
    CHECK(!ps.any_active());       // Watch-only section must NOT count as a simulation patch!
    CHECK(!ps.any_watch_active()); // Off by default!

    const std::filesystem::path log_path = std::filesystem::temp_directory_path() / "xmvsf_test_watches.log";
    std::error_code ec;
    std::filesystem::remove(log_path, ec);
    ps.set_watch_log_path(log_path);

    CHECK(ps.set_section_enabled("watch_test", true));
    CHECK(ps.any_watch_active());
    CHECK(!ps.any_active()); // Still zero simulation patches!

    // 1. Frame 1 initializes baseline without logging a spurious delta
    bus.write8(0xFF4214u, 0u);
    bus.write16(0xFF5200u, 0x0090u);
    ps.sample_watches_post_frame(1u, bus);
    CHECK(ps.recent_watch_events().empty());

    // 2. Direct RAM change (recompiled mode -> has_write_pc == false, pc=recomp in log)
    bus.write8(0xFF4214u, 2u);
    ps.sample_watches_post_frame(2u, bus);
    CHECK(ps.recent_watch_events().size() == 1u);
    CHECK(ps.recent_watch_events()[0].frame == 2u);
    CHECK(ps.recent_watch_events()[0].old_value == 0u);
    CHECK(ps.recent_watch_events()[0].new_value == 2u);
    CHECK(!ps.recent_watch_events()[0].has_write_pc);
    CHECK(ps.recent_watch_events()[0].label == "p1_meter");

    // 3. Interpreter write-PC attribution (RF-05): execute MOVE.W D0, (A0) at PC=0x000100!
    //    Opcode 0x3080 = MOVE.W D0, (A0)
    std::vector<u8> rom(0x200u, 0u);
    rom[0x0100u] = 0x30u;
    rom[0x0101u] = 0x80u;
    bus.load_program_rom(rom, rom);
    m68k::M68kContext ctx{};
    ctx.reset(bus);
    ctx.pc   = 0x000100u;
    ctx.d[0] = 0x0055u;
    ctx.a[0] = 0x00FF5200u;
    m68k::M68kInterpreter interp(ctx, rom);
    interp.set_write_watch(
        [](void* user, u32 pc, u32 addr, u8 width, u32 val) noexcept {
            static_cast<hal::PatchSystem*>(user)->notify_interpreter_write(pc, addr, width, val);
        },
        &ps);
    (void)interp.step();
    ps.sample_watches_post_frame(3u, bus);
    CHECK(bus.read16(0xFF5200u) == 0x0055u);
    CHECK(ps.recent_watch_events().size() == 2u);
    const auto& ev2 = ps.recent_watch_events()[1];
    CHECK(ev2.frame == 3u && ev2.old_value == 0x0090u && ev2.new_value == 0x0055u);
    CHECK(ev2.has_write_pc && ev2.write_pc == 0x000100u);

    // 4. Verify log file contains both `pc=recomp` and `pc=0x000100`
    std::ifstream ifs(log_path);
    std::string log_text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    std::filesystem::remove(log_path, ec);
    CHECK(log_text.find("pc=recomp") != std::string::npos);
    CHECK(log_text.find("pc=0x000100") != std::string::npos);
    return 0;
}

int test_ppu_layers_and_json_capture() {
    hal::MemoryBus bus;
    std::vector<u8> dummy_rom(0x200u, 0u);
    bus.load_program_rom(dummy_rom, dummy_rom);
    const std::unordered_map<u32, m68k::RecompFn> empty_dispatch;
    m68k::HybridRunner runner(bus, dummy_rom, empty_dispatch);

    // Populate one visible OBJ sprite at index 0 (x=100, y=50, code=1, pal=3, 1x1)
    // and sentinel 0x8000 at index 1; fill synthetic GFX tile 1 with non-transparent color 4.
    std::vector<u8> gfx_4bpp(256u * 128u, 0x44u);
    bus.write16(0x00700000u, 0x00C4u); // xw: x=196 (screen_x = 196+64-64 = 196)
    bus.write16(0x00700002u, 0x0032u); // yw: y=50
    bus.write16(0x00700004u, 0x0001u); // cw: tile 1
    bus.write16(0x00700006u, 0x0003u); // aw: pal 3, 1x1
    bus.write16(0x0070000Au, 0x8000u); // sentinel at index 1

    const u32 crc_before = net::capture_full_state(42u, bus, runner).checksum_crc32;

    hal::PpuRenderer renderer;
    std::vector<u16> fb;
    const auto st_all = renderer.render_frame(bus, gfx_4bpp, 384, 224, fb);
    CHECK(st_all.sprites_drawn >= 1u && st_all.sprite_pixels > 0u);

    // Toggle OBJ off on output only -> zero sprite pixels drawn, FullMachineState CRC-32 IDENTICAL (RF-09)!
    hal::PpuLayerMask mask{};
    mask.obj = false;
    renderer.set_layer_mask(mask);
    const auto st_no_obj = renderer.render_frame(bus, gfx_4bpp, 384, 224, fb);
    CHECK(st_no_obj.sprites_drawn == 0u && st_no_obj.sprite_pixels == 0u);
    const u32 crc_after = net::capture_full_state(42u, bus, runner).checksum_crc32;
    CHECK(crc_before == crc_after);

    // RF-12: Write JSON metadata and verify frame, layers, active_patches, and sprites fields
    const std::filesystem::path jpath = std::filesystem::temp_directory_path() / "xmvsf_test_meta.json";
    std::string err;
    CHECK(hal::PpuRenderer::write_frame_metadata_json(
        jpath, 42u, 384, 224, bus, mask, {"infinite_meter"}, 0x12345678u, err));
    std::ifstream ifs(jpath);
    std::string jtxt((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    std::error_code ec;
    std::filesystem::remove(jpath, ec);
    CHECK(jtxt.find("\"frame\": 42") != std::string::npos);
    CHECK(jtxt.find("\"obj\": false") != std::string::npos);
    CHECK(jtxt.find("\"infinite_meter\"") != std::string::npos);
    CHECK(jtxt.find("\"index\": 0") != std::string::npos);
    CHECK(jtxt.find("\"pal\": 3") != std::string::npos);
    return 0;
}

int test_obj_sprite_inspector_and_suppress() {
    hal::MemoryBus bus;
    std::vector<u8> dummy_rom(0x200u, 0u);
    bus.load_program_rom(dummy_rom, dummy_rom);
    const std::unordered_map<u32, m68k::RecompFn> empty_dispatch;
    m68k::HybridRunner runner(bus, dummy_rom, empty_dispatch);

    std::vector<u8> gfx_4bpp(256u * 128u, 0x33u);
    // Two distinct sprites: index 0 at x=120, y=60 (pal 2), index 1 at x=220, y=60 (pal 5), sentinel at index 2
    bus.write16(0x00700000u, 0x0078u);
    bus.write16(0x00700002u, 0x003Cu);
    bus.write16(0x00700004u, 0x0001u);
    bus.write16(0x00700006u, 0x0002u);

    bus.write16(0x00700008u, 0x00DCu);
    bus.write16(0x0070000Au, 0x003Cu);
    bus.write16(0x0070000Cu, 0x0002u);
    bus.write16(0x0070000Eu, 0x0005u);

    bus.write16(0x00700012u, 0x8000u); // sentinel at index 2

    const u32 crc_before = net::capture_full_state(50u, bus, runner).checksum_crc32;

    hal::PpuRenderer renderer;
    const auto list = renderer.inspect_active_sprites(bus, 384, 224);
    CHECK(list.size() == 2u);
    CHECK(list[0].index == 0u && list[0].pal == 2u && !list[0].suppressed);
    CHECK(list[1].index == 1u && list[1].pal == 5u && !list[1].suppressed);

    std::vector<u16> fb;
    const auto st_both = renderer.render_frame(bus, gfx_4bpp, 384, 224, fb);
    CHECK(st_both.sprites_drawn == 2u);

    // RF-08: Suppress index 0 on output only -> only index 1 draws, OBJ RAM & CRC-32 untouched!
    renderer.set_sprite_suppressed(0u, true);
    CHECK(renderer.is_sprite_suppressed(0u) && renderer.suppressed_sprite_count() == 1u);
    const auto st_sup = renderer.render_frame(bus, gfx_4bpp, 384, 224, fb);
    CHECK(st_sup.sprites_drawn == 1u);
    CHECK(net::capture_full_state(50u, bus, runner).checksum_crc32 == crc_before);

    // RF-07: Bounding box + index overlay renders non-zero RGBA pixels without touching OBJ RAM
    std::vector<u8> ov;
    renderer.render_sprite_inspector_rgba(bus, 384, 224, ov, true, 1);
    CHECK(ov.size() == 384u * 224u * 4u);
    bool has_box_px = false;
    for (std::size_t i = 3u; i < ov.size(); i += 4u) {
        if (ov[i] != 0u) { has_box_px = true; break; }
    }
    CHECK(has_box_px);
    CHECK(net::capture_full_state(50u, bus, runner).checksum_crc32 == crc_before);

    renderer.clear_suppressed_sprites();
    CHECK(renderer.suppressed_sprite_count() == 0u);
    return 0;
}

int test_tile_and_palette_viewers() {
    std::vector<u8> gfx_4bpp(256u * 128u, 0x22u);
    std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
    live_pal[12u * 16u + 2u] = hal::Rgba8{240u, 80u, 40u, 255u};
    live_pal[244u * 16u + 6u] = hal::Rgba8{0u, 240u, 0u, 255u};

    // RF-10: Tile Viewer decodes gfx_4bpp tile with selected subpalette 12
    std::vector<u8> tv_rgba;
    hal::PpuRenderer::render_tile_viewer_rgba(gfx_4bpp, live_pal, 0u, 12u, 384, 224, tv_rgba, true);
    CHECK(tv_rgba.size() == 384u * 224u * 4u);
    bool saw_tile_color = false;
    for (std::size_t i = 0u; i < tv_rgba.size(); i += 4u) {
        if (tv_rgba[i] == 240u && tv_rgba[i + 1u] == 80u && tv_rgba[i + 2u] == 40u) {
            saw_tile_color = true;
            break;
        }
    }
    CHECK(saw_tile_color);

    // RF-11: Palette Viewer renders CRAM page 0 (pal 12) and Host LUT page 4 (pal 244)
    std::vector<u8> pv_rgba;
    hal::PpuRenderer::render_palette_viewer_rgba(live_pal, 0, 384, 224, pv_rgba, true);
    CHECK(pv_rgba.size() == 384u * 224u * 4u);
    bool saw_pal12 = false;
    for (std::size_t i = 0u; i < pv_rgba.size(); i += 4u) {
        if (pv_rgba[i] == 240u && pv_rgba[i + 1u] == 80u && pv_rgba[i + 2u] == 40u) {
            saw_pal12 = true;
            break;
        }
    }
    CHECK(saw_pal12);

    hal::PpuRenderer::render_palette_viewer_rgba(live_pal, 4, 384, 224, pv_rgba, true);
    bool saw_pal244 = false;
    for (std::size_t i = 0u; i < pv_rgba.size(); i += 4u) {
        if (pv_rgba[i] == 0u && pv_rgba[i + 1u] == 240u && pv_rgba[i + 2u] == 0u) {
            saw_pal244 = true;
            break;
        }
    }
    CHECK(saw_pal244);
    return 0;
}

int test_air_dash_phase1() {
    hal::MemoryBus bus;
    hal::AirDashSystem ad;

    auto setup_p1 = [&](u16 char_id, u8 air_state, u8 facing = 0x01u /* facing right: +0x4B bit0 */) {
        bus.write16(0x00FFFA9Cu, 1u); // Battle HUD active
        bus.write8(0x00FF5100u, 0x01u); // Active human game (not Opening Intro demo)
        bus.write8(0x00FF5000u, 0x08u); // Active live fight (after READY... FIGHT!)
        bus.write8(0x00FF500Au, 0u);  // No Super Freeze
        bus.write8(0x00FF4000u + 0x00u, 1u);      // Active
        bus.write16(0x00FF4000u + 0x210u, 144u);  // Living HP (> 0)
        bus.write16(0x00FF4000u + 0x0Cu, 180u);   // X
        bus.write16(0x00FF4000u + 0x10u, 60u);    // Y
        bus.write32(0x00FF4000u + 0x14u, 0u);     // VelX
        bus.write32(0x00FF4000u + 0x1Cu, 0u);     // VelY
        bus.write32(0x00FF4000u + 0x20u, 0x0000C000u); // Authentic Capcom downward gravity (+0xC000)
        bus.write16(0x00FF4000u + 0x254u, 204u);  // Ground Y
        bus.write8(0x00FF4000u + 0x4Bu, facing);  // Facing
        bus.write16(0x00FF4000u + 0x52u, char_id);
        bus.write8(0x00FF4000u + 0xA0u, 0u);      // Normal action
        bus.write8(0x00FF4000u + 0xA4u, air_state);
        bus.write16(0x00FF4000u + 0x06u, 0u);     // Control = own (0 = no hit/reeling)
        bus.write8(0x00FF4000u + 0xD5u, 0u);      // No hitstun
        bus.input().p1 = {};
    };

    // 1. Off by default -> no-op
    setup_p1(0x0012u /* Ryu */, 4u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    ad.post_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);
    CHECK(bus.read32(0x00FF4000u + 0x14u) == 0u);

    // 2. Native Air-Dash exclusion list: Storm (0x04), Rogue (0x06), Magneto (0x0E), Chun-Li (0x16), M. Bison (0x1C), Zero Chun-Li (0x24)
    CHECK(hal::AirDashSystem::has_native_air_dash(0x0004u));  // Storm
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x0006u)); // Rogue (keeps native fwd, gains universal back/diag)
    CHECK(hal::AirDashSystem::has_native_air_dash(0x000Eu));  // Magneto
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x0016u)); // Chun-Li (keeps native fwd, gains universal back/diag)
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x001Cu)); // M. Bison (full 8-way universal air dash)
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x0024u)); // Zero Chun-Li (keeps native fwd, gains universal back/diag)
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x0000u)); // Wolverine
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x0012u)); // Ryu
    CHECK(!hal::AirDashSystem::has_native_air_dash(0x001Eu)); // Akuma

    // Verify M. Bison (0x1C) gets full forward/back Universal Air Dash, and Rogue (0x06)
    // preserves native forward air dash while gaining Universal Back & Diagonal Air Dash!
    {
        hal::MemoryBus b;
        b.write8(0x00FF5100u, 1u);
        b.write16(0x00FFFA9Cu, 1u);
        b.write8(0x00FF5000u, 0x08u);
        b.write8(0x00FF4000u, 1u);
        b.write16(0x00FF4210u, 144u);  // Living HP (> 0)
        b.write8(0x00FF40A3u, 1u);     // Facing right
        b.write8(0x00FF40A4u, 4u);     // Airborne
        b.write16(0x00FF400Cu, 120u);
        b.write16(0x00FF4010u, 140u);
        b.write16(0x00FF4254u, 200u);

        hal::AirDashSystem ad;
        ad.set_mode(hal::AirDashMode::EightWay);

        // M. Bison (0x1C) forward air dash triggers!
        b.write16(0x00FF4052u, 0x001Cu);
        b.input().p1 = {};
        b.input().p1.right = true;
        b.input().p1.assist1 = true;
        ad.pre_frame(b);
        CHECK(ad.player(0).active_frames > 0u);
        CHECK(ad.player(0).dir_x == 1 && ad.player(0).dir_y == 0);

        // KO'd fighter (HP == 0) must NOT trigger Air Dash!
        ad.reset();
        b.write16(0x00FF4210u, 0u);
        ad.pre_frame(b);
        CHECK(ad.player(0).active_frames == 0u);
        b.write16(0x00FF4210u, 144u);

        // Rogue (0x06) forward air dash does NOT trigger Universal (stays native Capcom forward dash!)
        ad.reset();
        b.write16(0x00FF4052u, 0x0006u);
        b.input().p1 = {};
        b.input().p1.right = true;
        b.input().p1.assist1 = true;
        ad.pre_frame(b);
        CHECK(ad.player(0).active_frames == 0u);

        // Rogue (0x06) backward air dash DOES trigger Universal!
        b.input().p1 = {};
        ad.pre_frame(b);
        b.input().p1.left = true;
        b.input().p1.assist1 = true;
        ad.pre_frame(b);
        CHECK(ad.player(0).active_frames > 0u);
        CHECK(ad.player(0).dir_x == -1 && ad.player(0).dir_y == 0);

        // Rogue (0x06) up-forward diagonal DOES trigger Universal!
        ad.reset();
        b.input().p1 = {};
        b.input().p1.right = true;
        b.input().p1.up = true;
        b.input().p1.assist1 = true;
        ad.pre_frame(b);
        CHECK(ad.player(0).active_frames > 0u);
        CHECK(ad.player(0).dir_x == 1 && ad.player(0).dir_y == 1);
    }

    ad.set_mode(hal::AirDashMode::EightWay);
    setup_p1(0x000Eu /* Magneto */, 4u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    ad.post_frame(bus);
    CHECK(ad.player(0).active_frames == 0u); // Excluded!

    // 3. Double-tap Forward (F -> neutral -> F) must NOT trigger Air Dash (strictly 3P / LB only!)
    ad.reset();
    ad.set_mode(hal::AirDashMode::TwoWay);
    setup_p1(0x0012u /* Ryu */, 4u);
    bus.input().p1.right = true;
    ad.pre_frame(bus); ad.post_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);
    bus.input().p1.right = false;
    ad.pre_frame(bus); ad.post_frame(bus);
    bus.input().p1.right = true;
    ad.pre_frame(bus); ad.post_frame(bus);
    CHECK(ad.player(0).active_frames == 0u); // Double-tap must NOT trigger!
    // Trigger with LB (assist1) + Forward in 2-Way mode
    bus.input().p1.up = true; // Ignored in 2-Way!
    bus.input().p1.assist1 = true;
    const i16 pre_dash_x = static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu));
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);
    CHECK(ad.player(0).used == 1u);
    CHECK(ad.player(0).dir_x == 1 && ad.player(0).dir_y == 0); // Strictly horizontal in 2-Way
    CHECK(static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu)) > pre_dash_x); // True PosX step applied!
    CHECK(bus.read32(0x00FF4000u + 0x1Cu) == 0u);
    bus.input().p1.assist1 = false;

    // 4. Attack cancel after kCancelMinFrame carries forward momentum AND restores gravity!
    ad.post_frame(bus); // elapsed=1
    ad.pre_frame(bus); ad.post_frame(bus); // elapsed=2
    CHECK(bus.read32(0x00FF4000u + 0x20u) == 0u); // Zero gravity during burst
    bus.input().p1.hp = true; // j.HP cancel!
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);
    CHECK(static_cast<i32>(bus.read32(0x00FF4000u + 0x14u)) > 0); // Smooth forward carry-over
    CHECK(bus.read32(0x00FF4000u + 0x20u) == 0x0000C000u); // Gravity restored (no mid-air float!)

    // 5. 1-per-jump limit: cannot air dash again until landing ($A4 == 0)
    bus.input().p1.hp = false;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);
    bus.write8(0x00FF4000u + 0xA4u, 0u); // Land!
    bus.input().p1.assist1 = false;
    ad.pre_frame(bus);
    CHECK(ad.player(0).used == 0u);

    // 6. 8-Way 3P + Up-Forward diagonal on Wolverine (0x0000) -> NEGATIVE vel_y (upward in CPS-2!) + Snapshot
    ad.set_mode(hal::AirDashMode::EightWay);
    setup_p1(0x0000u /* Wolverine */, 6u /* Super Jump */);
    bus.input().p1.right = true;
    bus.input().p1.up = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);
    CHECK(ad.player(0).dir_x == 1 && ad.player(0).dir_y == 1);
    CHECK(static_cast<i32>(bus.read32(0x00FF4000u + 0x1Cu)) < 0); // Upward velocity in CPS-2 is negative!

    // 2 punches alone (LP+MP or MP+HP) must NOT trigger Air Dash — strictly 3P (LP+MP+HP) or LB!
    ad.reset();
    setup_p1(0x000Au /* Sabretooth */, 4u);
    bus.input().p1.right = true;
    bus.input().p1.down = true;
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);

    // Full 3P (LP+MP+HP) + Down-Forward diagonal -> POSITIVE vel_y (downward in CPS-2!) & natural gravity restore
    ad.reset();
    setup_p1(0x000Au /* Sabretooth */, 4u);
    bus.input().p1.right = true;
    bus.input().p1.down = true;
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    bus.input().p1.hp = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp); // Launch punches swallowed (no accidental j.HP!)
    CHECK(ad.player(0).dir_x == 1 && ad.player(0).dir_y == -1);
    CHECK(static_cast<i32>(bus.read32(0x00FF4000u + 0x1Cu)) > 0); // Downward velocity in CPS-2 is positive!
    // Simulate Mvc2TeamSystem's 3P release macro pulse mid-dash -> must be swallowed without cancelling!
    ad.post_frame(bus);
    ad.pre_frame(bus); ad.post_frame(bus); // elapsed = 2
    bus.input().p1.lp = true; bus.input().p1.mp = true; bus.input().p1.hp = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames > 0u); // Still dashing!
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp); // 3P macro pulse swallowed!
    for (int f = 0; f < static_cast<int>(hal::AirDashSystem::kForwardFrames); ++f) {
        ad.post_frame(bus);
        ad.pre_frame(bus);
    }
    CHECK(ad.player(0).active_frames == 0u);
    CHECK(bus.read32(0x00FF4000u + 0x20u) == 0x0000C000u); // Gravity restored on natural completion!

    // Re-trigger for Snapshot round-trip check
    ad.reset();
    setup_p1(0x0000u, 6u);
    bus.input().p1.right = true;
    bus.input().p1.up = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);

    const auto snap = ad.capture();
    ad.reset();
    CHECK(ad.player(0).active_frames == 0u);
    ad.restore(snap);
    CHECK(ad.mode() == hal::AirDashMode::EightWay);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);
    CHECK(ad.player(0).used == 1u);

    // 7. Hitstun ($06 != 0) lockout vs. stale $D5(A6) with $06 == 0 (free control)
    ad.reset();
    setup_p1(0x0014u /* Ken */, 4u);
    bus.write16(0x00FF4000u + 0x06u, 0x0006u); // True Capcom hitstun/reeling ($06 != 0)
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == 0u);

    // Stale $D5(A6) == 0x02 while $06(A6) == 0x0000 must NOT permanently disable Air Dash!
    ad.reset();
    setup_p1(0x0014u /* Ken */, 4u);
    bus.write16(0x00FF4000u + 0x06u, 0x0000u);
    bus.write8(0x00FF4000u + 0xD5u, 0x02u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);

    // 7b. 2v2 LB->3P hold parity: holding LP+MP+HP across frames 1..3 must keep advancing PosX smoothly
    //     while swallowing LP+MP+HP AND preserving assist1 for Training Mode's A1 input display!
    ad.reset();
    setup_p1(0x0012u /* Ryu */, 4u);
    bus.write16(0x00FF4000u + 0x0Cu, 120u);
    bus.write16(0x00FF4400u + 0x0Cu, 260u);
    bus.input().p1.right = true;
    bus.input().p1.lp = bus.input().p1.mp = bus.input().p1.hp = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus); // Frame 1 launch
    const i16 x_after_f1 = static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu));
    CHECK(x_after_f1 > 120);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp);
    CHECK(bus.input().p1.assist1); // Still visible to Training Mode input display!
    ad.post_frame(bus);
    // Frame 2: user still holding LB (3P + assist1)
    bus.input().p1.lp = bus.input().p1.mp = bus.input().p1.hp = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    const i16 x_after_f2 = static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu));
    CHECK(x_after_f2 > x_after_f1); // Must keep advancing horizontally, never stall!
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp && !bus.input().p1.hp);
    CHECK(bus.input().p1.assist1);

    // 8. Universal Air Dash pulses last_launch_mask() once on launch to spawn Capcom's native
    //    Super Jump sparkling cyan/blue pixel emitter (sub_065A20 -> $24=0x34).
    ad.reset();
    setup_p1(0x0012u, 4u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.last_launch_mask() == 0x01u);
    CHECK(!ad.needs_overlay());
    ad.post_frame(bus); // elapsed -> 1
    ad.pre_frame(bus);
    CHECK(ad.last_launch_mask() == 0x00u);
    ad.post_frame(bus); // elapsed -> 2
    ad.pre_frame(bus);
    CHECK(ad.last_launch_mask() == 0x00u);

    // 9. Diagonal air dash also triggers native Super Jump blue particles (last_launch_mask() bit 0)
    ad.reset();
    ad.set_mode(hal::AirDashMode::EightWay);
    setup_p1(0x0012u, 4u);
    bus.input().p1.right = true;
    bus.input().p1.up = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames > 0u);
    CHECK(ad.last_launch_mask() == 0x01u);
    CHECK(!ad.needs_overlay());

    // 10. Facing polarity: +0x4B bit0 = 1 -> facing right (runtime-verified on 961004).
    //     Forward = same side as the input; bit1 (vertical flip) must not change it.
    ad.reset();
    ad.set_mode(hal::AirDashMode::EightWay);
    setup_p1(0x0012u /* Ryu */, 4u, 0x01u /* facing right */);
    bus.write16(0x00FF4000u + 0x0Cu, 160u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu)) == 171); // kFwdStepPx (+11 px/f directly in PosX!)

    ad.reset();
    setup_p1(0x0012u, 4u, 0x03u /* facing right + flipped vertically */);
    bus.write16(0x00FF4000u + 0x0Cu, 160u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu)) == 171);

    ad.reset();
    setup_p1(0x0012u, 4u, 0x00u /* facing left */);
    bus.write16(0x00FF4000u + 0x0Cu, 160u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu)) == 170); // kBackStepPx (+10 px/f directly in PosX!)

    // Neutral 8-Way defaults to forward: facing left (bit0=0) with flip bit set -> dash toward -X
    ad.reset();
    setup_p1(0x0012u, 4u, 0x02u /* facing left + flipped */);
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames > 0u);
    CHECK(ad.player(0).dir_x == -1);

    ad.reset();
    setup_p1(0x0012u, 4u, 0x01u /* facing right */);
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).dir_x == 1);
    return 0;
}

int test_air_dash_phase2() {
    // 1. OverlayMenu index 17 cycles AirDashMode: Off -> TwoWay -> EightWay -> Off
    hal::OverlayMenu menu;
    hal::RuntimeConfig cfg{};
    hal::InputState neutral{};
    CHECK(cfg.air_dash_mode == hal::AirDashMode::EightWay); // default: 8-Way MvC2 (Launcher default)
    cfg.air_dash_mode = hal::AirDashMode::Off;               // start the cycle from Off
    menu.open();
    (void)menu.update_menu_input(neutral, false, false, cfg);
    for (int i = 0; i < 17; ++i) {
        hal::InputState down{};
        down.p1.down = true;
        (void)menu.update_menu_input(down, false, false, cfg);
        (void)menu.update_menu_input(neutral, false, false, cfg);
    }
    CHECK(menu.selected_index() == 17);
    hal::InputState right{};
    right.p1.right = true;
    hal::InputState left{};
    left.p1.left = true;
    CHECK(menu.update_menu_input(right, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.air_dash_mode == hal::AirDashMode::TwoWay);
    CHECK(menu.update_menu_input(right, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.air_dash_mode == hal::AirDashMode::EightWay);
    CHECK(menu.update_menu_input(right, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.air_dash_mode == hal::AirDashMode::Off);
    CHECK(menu.update_menu_input(left, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.air_dash_mode == hal::AirDashMode::EightWay);

    // 2. INI persistence round-trip for air_dash_mode
    const auto cfg_path = std::filesystem::temp_directory_path() / "xmvsf_test_air_dash_cfg.ini";
    CHECK(hal::save_runtime_config(cfg_path, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(cfg_path, loaded));
    CHECK(loaded.air_dash_mode == hal::AirDashMode::EightWay);
    std::error_code ec;
    std::filesystem::remove(cfg_path, ec);

    // 3. FullMachineState & CRC-32 round-trip with AirDashSystem
    hal::MemoryBus bus;
    std::unordered_map<u32, m68k::RecompFn> dispatch;
    m68k::HybridRunner runner(bus, std::span<const u8>{}, dispatch);
    hal::AirDashSystem ad;
    ad.set_mode(hal::AirDashMode::TwoWay);
    bus.write16(0x00FFFA9Cu, 1u);
    bus.write8(0x00FF5100u, 0x01u);
    bus.write8(0x00FF5000u, 0x08u);
    bus.write8(0x00FF4000u + 0x00u, 1u);
    bus.write16(0x00FF4000u + 0x210u, 144u);
    bus.write16(0x00FF4000u + 0x52u, 0x0012u); // Ryu
    bus.write8(0x00FF4000u + 0x4Bu, 0x01u);    // Facing right (+0x4B bit0)
    bus.write8(0x00FF4000u + 0xA4u, 4u);
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    ad.pre_frame(bus);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);

    const auto full = net::capture_full_state(42u, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &ad);
    CHECK(full.has_air_dash == 1u);
    CHECK(full.checksum_crc32 == net::compute_full_state_crc32(full));

    ad.reset();
    CHECK(ad.player(0).active_frames == 0u);
    CHECK(net::restore_full_state(full, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &ad));
    CHECK(ad.mode() == hal::AirDashMode::TwoWay);
    CHECK(ad.player(0).active_frames == hal::AirDashSystem::kForwardFrames);
    CHECK(ad.player(0).used == 1u);
    return 0;
}

int test_tag_swap_active_slots() {
    hal::MemoryBus bus;
    // After a tag-in the structs are swapped: Point pick index = 1, Partner pick index = 0
    bus.write8(0xFF4000u + hal::ram::kOffPickIndex, 1u);
    bus.write8(0xFF4800u + hal::ram::kOffPickIndex, 0u);
    CHECK(hal::ram::point_slot(0) == 0);
    CHECK(hal::ram::point_slot(1) == 1);
    CHECK(hal::ram::partner_slot(0) == 2);
    CHECK(hal::ram::partner_slot(1) == 3);
    CHECK(bus.read8(hal::ram::kFighterBase[0] + hal::ram::kOffPickIndex) == 1u);

    // Camera layer is a byte offset into the stage camera table (index = layer / 4).
    CHECK(hal::ram::camera_base_for_layer(0u) == 0xFF51C0u);
    CHECK(hal::ram::camera_base_for_layer(4u) == 0xFF51C0u);
    CHECK(hal::ram::camera_base_for_layer(8u) == 0xFF52C0u);
    CHECK(hal::ram::camera_base_for_layer(12u) == 0xFF5240u);
    CHECK(hal::ram::camera_base_for_layer(16u) == 0xFF5340u);
    CHECK(hal::ram::camera_base_for_layer(0xFFu) == 0xFF5340u); // clamped to the last record
    return 0;
}

int test_kof_roll_dodge() {
    // 1. Character eligibility (18 playable fighters, excludes Boss Apocalypse 0x10)
    CHECK(hal::RollSystem::is_roll_eligible_char(0x0000u)); // Wolverine
    CHECK(hal::RollSystem::is_roll_eligible_char(0x0012u)); // Ryu
    CHECK(hal::RollSystem::is_roll_eligible_char(0x0024u)); // Zero Chun-Li
    CHECK(!hal::RollSystem::is_roll_eligible_char(0x0010u)); // Apocalypse Boss

    hal::MemoryBus bus;
    hal::RollSystem roll;
    roll.set_mode(hal::RollMode::KofGuard);

    // Setup live battle with P1 (Ryu 0x12) at X=120 facing right, P2 (Wolverine 0x00) at X=180 facing left
    auto setup_fighters = [&]() {
        bus.write16(0x00FFFA9Cu, 1u);     // Battle HUD ON
        bus.write8(0x00FF5100u, 0x01u);   // Active human game (not Opening Intro demo)
        bus.write8(0x00FF5000u, 0x08u);   // Active live fight (after READY... FIGHT!)
        bus.write8(0x00FF500Au, 0u);      // Super Freeze OFF
        // P1 Point (0xFF4000)
        bus.write8(0x00FF4000u + 0x00u, 1u);
        bus.write16(0x00FF4000u + 0x06u, 0u);     // control = 0
        bus.write16(0x00FF4000u + 0x0Cu, 120u);   // X = 120
        bus.write16(0x00FF4000u + 0x10u, 200u);   // Y = 200
        bus.write8(0x00FF4000u + 0x4Bu, 0x01u);   // facing right (bit0=1)
        bus.write16(0x00FF4000u + 0x52u, 0x0012u);// Ryu
        bus.write16(0x00FF4000u + 0x7Cu, 4u);     // standing pushbox
        bus.write8(0x00FF4000u + 0x83u, 0x80u);   // vulnerable
        bus.write8(0x00FF4000u + 0xA0u, 0x00u);   // idle
        bus.write8(0x00FF4000u + 0xA4u, 0u);      // standing
        bus.write8(0x00FF4000u + 0xD5u, 0u);      // no hitstun
        bus.write8(0x00FF4000u + 0x214u, 2u);     // 2 Super stocks
        bus.write8(0x00FF4800u + 0x214u, 2u);     // Partner synced
        // P2 Point (0xFF4400)
        bus.write8(0x00FF4400u + 0x00u, 1u);
        bus.write16(0x00FF4400u + 0x0Cu, 180u);   // X = 180
        bus.write16(0x00FF4400u + 0x10u, 200u);
        bus.write8(0x00FF4400u + 0x4Bu, 0x00u);   // facing left (bit0=0)
        bus.write16(0x00FF4400u + 0x52u, 0x0000u);// Wolverine
        bus.input().p1 = {};
        bus.input().p2 = {};
    };

    setup_fighters();
    // 1b. Must NOT trigger during Round Intro / "READY... FIGHT!" (0xFF5000 != 0x08)
    //     OR during Opening Intro / Attract Demo fights (0xFF5100 == 0)!
    bus.write8(0x00FF5000u, 0x04u);
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF5100u, 0x00u); // Opening Intro / Attract Demo!
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();

    // 2. LP+MP+HP (LB / 3P) must NOT trigger Roll (preserves Dash/Air Dash!)
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    bus.input().p1.hp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    CHECK(bus.input().p1.lp && bus.input().p1.mp && bus.input().p1.hp);

    // Release buttons
    bus.input().p1 = {};
    roll.pre_frame(bus);

    // 3. Neutral LP+MP (without HP) launches Forward Roll, swallows LP & MP (zero stray punches!)
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 1u);
    CHECK(roll.player(0).is_forward == 1u);
    CHECK(roll.player(0).dir_x == 1);
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp); // Swallowed!
    CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x00u);  // Invincible!
    CHECK(bus.read16(0x00FF4000u + 0x7Cu) == 0u);    // Pushbox disabled
    CHECK(bus.read8(0x00FF4000u + 0x105u) > 0u);     // Native sub_0104D0 no-push cross-through timer!
    roll.post_frame(bus);
    CHECK(roll.needs_overlay());

    // Advance through entire 26-frame roll: check recovery vulnerability on frame 20 and cross-through P2 (X > 180)
    for (int f = 2; f <= static_cast<int>(hal::RollSystem::kTotalFrames); ++f) {
        bus.input().p1 = {};
        roll.pre_frame(bus);
        roll.post_frame(bus);
        if (f == static_cast<int>(hal::RollSystem::kInvulnEnd)) {
            CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x00u); // Still invincible on frame 19
        }
        if (f == static_cast<int>(hal::RollSystem::kInvulnEnd) + 1) {
            CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x80u); // Vulnerable recovery on frame 20!
        }
    }
    // One more frame completes the roll and auto-flips facing because P1 crossed past P2 (X > 180)
    bus.input().p1 = {};
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    const i16 final_x = static_cast<i16>(bus.read16(0x00FF4000u + 0x0Cu));
    CHECK(final_x > 180); // Crossed through P2!
    CHECK((bus.read8(0x00FF4000u + 0x4Bu) & 1u) == 0u); // Now facing left toward P2!
    CHECK(bus.read16(0x00FF4000u + 0x7Cu) == 4u);       // Pushbox restored!
    CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x80u);     // Vulnerability restored!

    // 4. Guard Cancel Roll: while blocking (action 0x24) with >= 1 Super stock, consumes 1 stock and rolls!
    roll.reset();
    setup_fighters();
    // 1b. Must NOT trigger during Round Intro / "READY... FIGHT!" (0xFF5000 != 0x08)
    //     OR during Opening Intro / Attract Demo fights (0xFF5100 == 0)!
    bus.write8(0x00FF5000u, 0x04u);
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF5100u, 0x00u); // Opening Intro / Attract Demo!
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF4000u + 0xA0u, 0x24u); // Standing Guard (blocking normal or Hyper)
    bus.write8(0x00FF4000u + 0xD5u, 14u);   // Blockstun active
    bus.write8(0x00FF4000u + 0x214u, 2u);   // 2 Super stocks
    bus.input().p1.left = true;             // Back + LP+MP -> Back Guard Cancel Roll
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 1u);
    CHECK(roll.player(0).is_guard_cancel == 1u);
    CHECK(roll.player(0).is_forward == 0u);
    CHECK(roll.player(0).dir_x == -1);
    CHECK(bus.read8(0x00FF4000u + 0x214u) == 1u); // Deducted 1 Super stock!
    CHECK(bus.read8(0x00FF4800u + 0x214u) == 1u); // Synced to partner!
    CHECK(bus.read8(0x00FF4000u + 0xD5u) == 0u);  // Blockstun cleared!

    // Guard Cancel Roll blocked when Super stocks == 0
    roll.reset();
    setup_fighters();
    // 1b. Must NOT trigger during Round Intro / "READY... FIGHT!" (0xFF5000 != 0x08)
    //     OR during Opening Intro / Attract Demo fights (0xFF5100 == 0)!
    bus.write8(0x00FF5000u, 0x04u);
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF5100u, 0x00u); // Opening Intro / Attract Demo!
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF4000u + 0xA0u, 0x26u); // Crouching Guard
    bus.write8(0x00FF4000u + 0x214u, 0u);   // 0 Super stocks
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);

    // 4b. Native Capcom Tech Hit (Ukemi) shortcut on LP+MP:
    //     When Capcom opens $134(A6)=0x78 during a knockdown fall, LP+MP arms $134=0xFF (013898: ST $134)
    //     without hijacking RollSystem state (ps.active remains 0), and skips when $134==0, KO, or Grab.
    roll.reset();
    setup_fighters();
    bus.write16(0x00FF4000u + 0x210u, 100u);  // Alive
    bus.write16(0x00FF4000u + 0x06u, 0x0002u);// Knockdown hitstun
    bus.write8(0x00FF4000u + 0xA4u, 4u);      // Falling in air
    bus.write8(0x00FF4000u + 0x134u, 0x78u);  // Capcom native tech window open
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(bus.read8(0x00FF4000u + 0x134u) == 0xFFu); // Armed natively!
    CHECK(roll.player(0).active == 0u);              // Zero conflict with RollSystem!
    CHECK(!bus.input().p1.lp && !bus.input().p1.mp); // Swallowed cleanly

    // Also works when LP+MP is HELD (not rising edge) AND even during Super Freeze!
    bus.write8(0x00FF500Au, 1u);             // Super Freeze active
    bus.write8(0x00FF4000u + 0x134u, 0x78u); // Fresh knockdown tech window
    bus.input().p1.lp = true;                // Still held from previous frame
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(bus.read8(0x00FF4000u + 0x134u) == 0xFFu); // Armed even when held + during Super Freeze!
    bus.write8(0x00FF500Au, 0u);

    // Also works during throws ($06==0x0008, where Capcom opens $134=0x78 at 0133AA!)
    roll.reset();
    setup_fighters();
    bus.write16(0x00FF4000u + 0x210u, 100u);
    bus.write16(0x00FF4000u + 0x06u, 0x0008u); // Throw state (013376)
    bus.write8(0x00FF4000u + 0xA4u, 4u);
    bus.write8(0x00FF4000u + 0x134u, 0x78u);   // Capcom opened $134=0x78 at 0133AA
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(bus.read8(0x00FF4000u + 0x134u) == 0xFFu);

    // Must NOT arm when $134==0 or KO ($210==0)
    for (int block_case = 0; block_case < 2; ++block_case) {
        roll.reset();
        setup_fighters();
        bus.write16(0x00FF4000u + 0x210u, block_case == 1 ? 0u : 100u);
        bus.write16(0x00FF4000u + 0x06u,  0x0002u);
        bus.write8(0x00FF4000u + 0xA4u, 4u);
        bus.write8(0x00FF4000u + 0x134u, block_case == 0 ? 0x00u : 0x78u);
        bus.input().p1.lp = true;
        bus.input().p1.mp = true;
        roll.pre_frame(bus);
        CHECK(bus.read8(0x00FF4000u + 0x134u) != 0xFFu);
    }

    // 5. GGPO Rollback snapshot + CRC-32 & RuntimeConfig INI round-trip
    roll.reset();
    setup_fighters();
    // 1b. Must NOT trigger during Round Intro / "READY... FIGHT!" (0xFF5000 != 0x08)
    //     OR during Opening Intro / Attract Demo fights (0xFF5100 == 0)!
    bus.write8(0x00FF5000u, 0x04u);
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    setup_fighters();
    bus.write8(0x00FF5100u, 0x00u); // Opening Intro / Attract Demo!
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    // 10b. Must NOT cancel an active Throw / Command Grab (e.g. Wolverine mounted head-claw throw):
    //      both when opponent is locked in grab ($06 == 0x0008) AND when attacker is mounted above ground_y!
    roll.reset();
    setup_fighters();
    bus.write8(0x00FF4000u + 0xA0u, 0x28u);   // Attacker in grab/attack state
    bus.write16(0x00FF4400u + 0x06u, 0x0008u); // Opponent locked in Throw/Grab
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);

    roll.reset();
    setup_fighters();
    bus.write16(0x00FF4400u + 0x06u, 0u);
    bus.write16(0x00FF4000u + 0x10u, 400u);   // Mounted above ground (pos_y < ground_y)
    bus.write16(0x00FF4000u + 0x254u, 472u);  // ground_y = 472
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 0u);
    bus.write16(0x00FF4000u + 0x254u, 0u);
    roll.reset();

    setup_fighters();
    bus.input().p1.lp = true;
    bus.input().p1.mp = true;
    roll.pre_frame(bus);
    CHECK(roll.player(0).active == 1u);

    std::vector<u8> dummy_opcodes(256u, 0u);
    std::unordered_map<u32, m68k::RecompFn> empty_tbl;
    m68k::HybridRunner runner(bus, dummy_opcodes, empty_tbl);
    const auto st1 = net::capture_full_state(100u, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &roll);
    CHECK(st1.has_roll == 1u);
    roll.reset();
    CHECK(roll.player(0).active == 0u);
    CHECK(net::restore_full_state(st1, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &roll));
    CHECK(roll.player(0).active == 1u);
    CHECK(roll.player(0).frame == 1u);

    hal::RuntimeConfig cfg{};
    CHECK(cfg.roll_mode == hal::RollMode::KofGuard); // Default ON!
    cfg.roll_mode = hal::RollMode::Classic;
    const auto tmp_ini = std::filesystem::temp_directory_path() / "xmvsf_test_roll_cfg.ini";
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.roll_mode == hal::RollMode::Classic);
    std::filesystem::remove(tmp_ini);
    return 0;
}

int test_combo_breaker() {
    CHECK(hal::ComboBreakerSystem::is_eligible_char(0x0000u));
    CHECK(hal::ComboBreakerSystem::is_eligible_char(0x0012u));
    CHECK(!hal::ComboBreakerSystem::is_eligible_char(0x0010u)); // Apocalypse Boss

    hal::MemoryBus bus;
    hal::ComboBreakerSystem cb;
    cb.set_mode(hal::ComboBreakerMode::On);

    auto setup_combo = [&](u8 posture, u8 p1_stocks, u8 p2_action) {
        bus.write16(0x00FFFA9Cu, 1u);   // Battle HUD ON
        bus.write8(0x00FF5100u, 0x01u); // Active human game (not Opening Intro demo)
        bus.write8(0x00FF5000u, 0x08u); // Active live fight (after READY... FIGHT!)
        bus.write8(0x00FF500Au, 0u);    // Super Freeze OFF
        // P1 Defender (taking combo!)
        bus.write8(0x00FF4000u + 0x00u, 1u);
        bus.write16(0x00FF4000u + 0x06u, 0x000Cu); // reeling / hit
        bus.write16(0x00FF4000u + 0x0Cu, 160u);
        bus.write16(0x00FF4000u + 0x10u, posture == 4u ? 140u : 200u);
        bus.write16(0x00FF4000u + 0x52u, 0x0012u); // Ryu
        bus.write8(0x00FF4000u + 0x83u, 0x80u);
        bus.write8(0x00FF4000u + 0xA0u, 0x36u);    // hit reaction
        bus.write8(0x00FF4000u + 0xA4u, posture);
        bus.write8(0x00FF4000u + 0xD5u, 18u);      // hitstun
        bus.write8(0x00FF4000u + 0x214u, p1_stocks);
        bus.write8(0x00FF4800u + 0x214u, p1_stocks);
        // P2 Attacker (close range at X=210, 144 HP)
        bus.write8(0x00FF4400u + 0x00u, 1u);
        bus.write16(0x00FF4400u + 0x0Cu, 210u);
        bus.write16(0x00FF4400u + 0x10u, 200u);
        bus.write16(0x00FF4400u + 0x52u, 0x0000u); // Wolverine
        bus.write8(0x00FF4400u + 0xA0u, p2_action);
        bus.write16(0x00FF4400u + 0x210u, 144u);
        bus.write16(0x00FF5044u, 144u);
        bus.write16(0x00FF4400u + 0x254u, 200u);   // ground_y
        bus.input().p1 = {};
        bus.input().p2 = {};
    };

    // 1. Blocked when Super stocks == 0
    setup_combo(0u, 0u, 0x28u);
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 0u);
    CHECK(cb.defender(0).active == 0u);

    // 2. Ground Combo Breaker on MP+MK with 2 Super stocks -> spends 1 stock, invuln, immediate 3P-style pushback + HP dmg!
    cb.reset();
    setup_combo(0u, 2u, 0x28u); // P2 attacking (not blocking)
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 1u);
    CHECK(cb.defender(0).active == 1u);
    CHECK(!bus.input().p1.mp && !bus.input().p1.mk); // Swallowed!
    CHECK(bus.read8(0x00FF4000u + 0x214u) == 1u);    // 1 Super stock spent
    CHECK(bus.read8(0x00FF4800u + 0x214u) == 1u);    // Synced to partner
    CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x00u);  // Defender invincible
    CHECK(bus.read16(0x00FF4400u + 0x210u) == 137u); // Balanced Combo Breaker damage (144 - 7 = 137)
    CHECK(bus.read16(0x00FF5044u) == 137u);          // Synced to HUD
    CHECK(cb.launch(1).phase == static_cast<u8>(hal::ComboBreakerSystem::LaunchPhase::Flying));

    // Advance through 14f Advancing-Guard horizontal pushback + 20f defender anim:
    // opponent is pushed away smoothly, keeps inputs/PosY untouched (zero air stall!), and defender recovers cleanly!
    const u16 p2_start_x = bus.read16(0x00FF4400u + 0x0Cu);
    for (int f = 0; f < 25; ++f) {
        bus.input().p1 = {};
        bus.input().p2 = {};
        bus.input().p2.left = true; // Opponent keeps full input control (never swallowed!)
        (void)cb.pre_frame(bus);
        CHECK(bus.input().p2.left);
        cb.post_frame(bus);
    }
    CHECK(bus.read16(0x00FF4400u + 0x0Cu) > p2_start_x + 80u);
    CHECK(bus.read16(0x00FF4400u + 0x10u) == 200u); // PosY never hijacked!
    CHECK(cb.launch(1).phase == static_cast<u8>(hal::ComboBreakerSystem::LaunchPhase::None));
    CHECK(cb.defender(0).active == 0u);
    CHECK(bus.read8(0x00FF4000u + 0x83u) == 0x80u);

    // 3. Airborne Combo Breaker works in air juggle (posture == 4) and restores full
    //    6-button + 4-direction air control ($102=0x11, $142=0, $131=0, $AA=1, Action=0x1C) on exit!
    cb.reset();
    setup_combo(4u, 1u, 0x28u);
    // Simulate stale Capcom juggle/air-hit locks that previously blocked MK & air specials
    bus.write8(0x00FF4000u + 0x100u, 1u);
    bus.write8(0x00FF4000u + 0x102u, 0xFFu);
    bus.write8(0x00FF4000u + 0x130u, 1u);
    bus.write8(0x00FF4000u + 0x131u, 1u);
    bus.write16(0x00FF4000u + 0x142u, 0xFFFFu);
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 1u);
    CHECK(cb.defender(0).active == 1u);
    CHECK(cb.defender(0).in_air == 1u);

    // Step through full 20-frame defender push + exit frame
    for (int f = 0; f < static_cast<int>(hal::ComboBreakerSystem::kTotalDefenderFrames); ++f) {
        bus.input().p1 = {};
        cb.pre_frame(bus);
        cb.post_frame(bus);
    }
    CHECK(cb.defender(0).active == 0u);
    CHECK(bus.read8(0x00FF4000u + 0xA0u) == 0x1Cu);  // Super Jump air fall (allows L/R steering)
    CHECK(bus.read16(0x00FF4000u + 0x08u) == 2u);    // SubState = 2 (Airborne)
    CHECK(bus.read8(0x00FF4000u + 0xAAu) == 1u);     // Super Jump flag = 1
    CHECK(bus.read8(0x00FF4000u + 0x100u) == 0u);
    CHECK(bus.read8(0x00FF4000u + 0x102u) == 0x11u); // Cleared juggle 0xFF lock!
    CHECK(bus.read8(0x00FF4000u + 0x130u) == 0u);
    CHECK(bus.read8(0x00FF4000u + 0x131u) == 0u);    // Air specials unlocked!
    CHECK(bus.read16(0x00FF4000u + 0x142u) == 0u);   // All 6 air normal buttons unlocked!
    CHECK(bus.read8(0x00FF4000u + 0x85u) == 0u);     // Hitstop cleared!

    // Verify all 6 buttons (LP/MP/HP/LK/MK/HK) and all 4 directions pass through 100% untouched!
    bus.input().p1 = {};
    bus.input().p1.lp = bus.input().p1.mp = bus.input().p1.hp = true;
    bus.input().p1.lk = bus.input().p1.mk = bus.input().p1.hk = true;
    bus.input().p1.up = bus.input().p1.down = bus.input().p1.left = bus.input().p1.right = true;
    cb.pre_frame(bus);
    CHECK(bus.input().p1.lp && bus.input().p1.mp && bus.input().p1.hp);
    CHECK(bus.input().p1.lk && bus.input().p1.mk && bus.input().p1.hk);
    CHECK(bus.input().p1.up && bus.input().p1.down && bus.input().p1.left && bus.input().p1.right);

    // 3b. Must NOT trigger during opponent Hyper/Super Combo ($259 != 0) or Throw/Command Grab (ctrl == 0x08)!
    cb.reset();
    setup_combo(0u, 2u, 0x28u);
    bus.write8(0x00FF4400u + 0x259u, 0x08u); // Opponent performing Hyper Combo (e.g. Zangief Final Atomic Buster)
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 0u);
    CHECK(cb.defender(0).active == 0u);

    cb.reset();
    setup_combo(0u, 2u, 0x28u);
    bus.write8(0x00FF4400u + 0x259u, 0x00u);
    bus.write16(0x00FF4000u + 0x06u, 0x0008u); // Defender locked in Throw / Command Grab
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 0u);
    CHECK(cb.defender(0).active == 0u);

    // 3c. Anti-infinite: regular special ($259=0x04, e.g. Cyclops Gene Splice / Optic Blast)
    //     MUST allow Combo Breaker while airborne (posture=4) so air loops cannot bypass it!
    cb.reset();
    setup_combo(4u, 2u, 0x28u);
    bus.write8(0x00FF4400u + 0xA0u, 0x2Au);
    bus.write8(0x00FF4400u + 0x259u, 0x04u); // Regular special (< 0x08 Hyper)
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 1u);
    CHECK(cb.defender(0).active == 1u);

    // 3d. Ranged grounded projectiles: preserve Parry for casts 1..3, unlock Combo Breaker on 4th (>3)!
    cb.reset();
    setup_combo(0u, 2u, 0x28u);
    bus.write16(0x00FF4000u + 0x0Cu, 100u);
    bus.write16(0x00FF4400u + 0x0Cu, 320u); // Distance 220px (> kMeleeBreakRangePx=110)
    bus.write8(0x00FF4400u + 0x259u, 0x02u);
    for (int cast = 1; cast <= 2; ++cast) {
        bus.write8(0x00FF4400u + 0xA0u, 0x2Au); // Opponent casts projectile
        bus.input().p1 = {};
        cb.pre_frame(bus);
        bus.write8(0x00FF4400u + 0xA0u, 0x00u); // Recovery between casts
        cb.pre_frame(bus);
    }
    // Cast #3 at range on ground -> blocked to preserve Parry (opp_special_count == 3 <= 3)
    bus.write8(0x00FF4400u + 0xA0u, 0x2Au);
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 0u);
    CHECK(cb.defender(0).opp_special_count == 3u);
    CHECK(cb.defender(0).active == 0u);
    // Recovery then Cast #4 (> 3) -> Combo Breaker unlocks and triggers!
    bus.write8(0x00FF4400u + 0xA0u, 0x00u);
    bus.input().p1 = {};
    cb.pre_frame(bus);
    bus.write8(0x00FF4400u + 0xA0u, 0x2Au);
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 1u);
    CHECK(cb.defender(0).active == 1u);

    // Re-trigger once so snapshot test captures an active Combo Breaker state
    cb.reset();
    setup_combo(4u, 1u, 0x28u);
    bus.input().p1 = {};
    bus.input().p1.mp = true;
    bus.input().p1.mk = true;
    CHECK(cb.pre_frame(bus) == 1u);

    // 4. GGPO Rollback snapshot + CRC-32 & RuntimeConfig INI round-trip
    std::vector<u8> dummy_opcodes(256u, 0u);
    std::unordered_map<u32, m68k::RecompFn> empty_tbl;
    m68k::HybridRunner runner(bus, dummy_opcodes, empty_tbl);
    const auto st1 = net::capture_full_state(200u, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &cb);
    CHECK(st1.has_combo_breaker == 1u);
    cb.reset();
    CHECK(cb.defender(0).active == 0u);
    CHECK(net::restore_full_state(st1, bus, runner, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &cb));
    CHECK(cb.defender(0).active == 1u);

    hal::RuntimeConfig cfg{};
    CHECK(cfg.combo_breaker_mode == hal::ComboBreakerMode::On);
    cfg.combo_breaker_mode = hal::ComboBreakerMode::Off;
    const auto tmp_ini = std::filesystem::temp_directory_path() / "xmvsf_test_cb_cfg.ini";
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.combo_breaker_mode == hal::ComboBreakerMode::Off);
    std::filesystem::remove(tmp_ini);
    return 0;
}

int test_gameplay_flight_recorder() {
    hal::MemoryBus bus;
    const auto tmp_log = std::filesystem::temp_directory_path() / "xmvsf_test_flight_recorder.log";
    std::filesystem::remove(tmp_log);

    debug::GameplayFlightRecorder rec;
    rec.configure(tmp_log, "Version=v0.2.0-test TeamMode=2v2");
    CHECK(rec.enabled());

    // Enter live battle: P1 = Wolverine (0x00), P2 = Zangief (0x1A)
    bus.write8(0x00FF5100u, 1u);       // InGame = 1
    bus.write16(0x00FF5104u, 0x0008u); // Battle (verified -$2EFC(A5))
    bus.write8(0x00FF5000u, 0x08u);    // Live fight
    // Terminate OBJ RAM cleanly at entry 0 so normal frames don't trigger OBJ_RAM_CORRUPT
    bus.write16(0x00700002u, 0x8000u);
    bus.write16(0x00FF5108u, 99u);     // Timer = 99
    bus.write8(0x00FF4000u, 1u);       // P1 active
    bus.write16(0x00FF4052u, 0x0000u); // Wolverine
    bus.write16(0x00FF4210u, 144u);
    bus.write8(0x00FF4400u, 1u);       // P2 active
    bus.write16(0x00FF4452u, 0x001Au); // Zangief
    bus.write16(0x00FF4610u, 144u);

    rec.record_frame(1u, bus, 0x00013Cu, 16.0);

    // 1. User input + Special + Throw/Grab + HAL Air Dash
    bus.input().p1.right = true;
    bus.input().p1.assist1 = true;
    bus.write8(0x00FF40A0u, 0x2Au); // Special move
    bus.write8(0x00FF40A6u, 0x04u);
    bus.write16(0x00FF4406u, 0x0008u); // P2 Thrown/Grabbed!
    debug::HalFrameEvents hev{};
    hev.air_dash_mask = 1u;
    rec.record_frame(2u, bus, 0x001234u, 16.0, hev);

    // 2. Frame-time stall (> 50ms) triggers immediate stall log + flush
    rec.record_frame(3u, bus, 0x005678u, 85.5);
    CHECK(rec.stall_count() == 1u);

    // 3. Super Freeze stuck (> 180 frames) triggers [FREEZE] SUPER_FREEZE_STUCK
    bus.write8(0x00FF500Au, 1u);
    for (u64 f = 4u; f <= 4u + debug::GameplayFlightRecorder::kSuperFreezeStuckLim + 2u; ++f) {
        rec.record_frame(f, bus, 0x00999Au, 16.0);
    }
    CHECK(rec.freeze_count() == 1u);

    // 4. OBJ RAM corruption (1024 un-terminated sprites, 0 fighter sprites) triggers immediately on 1st frame!
    bus.write8(0x00FF500Au, 0u);
    for (u32 i = 0u; i < 1024u; ++i) {
        bus.write16(0x00700000u + i * 8u + 2u, 0x0100u);
        bus.write16(0x00700000u + i * 8u + 6u, 0x7078u);
    }
    rec.record_frame(300u, bus, 0x00ABCDu, 16.0);
    CHECK(rec.freeze_count() == 2u);

    rec.flush();
    CHECK(std::filesystem::exists(tmp_log));
    std::ifstream ifs(tmp_log);
    const std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    CHECK(content.find("[MODE] Battle(0x0008)") != std::string::npos);
    CHECK(content.find("[INPUT] P1: R+LB") != std::string::npos);
    CHECK(content.find("[SPECIAL] P1(Wolverine)") != std::string::npos);
    CHECK(content.find("Thrown/Grab(0x0008)") != std::string::npos);
    CHECK(content.find("[HAL] P1(Wolverine) AIR_DASH") != std::string::npos);
    CHECK(content.find("[STALL] frame_ms=85.5") != std::string::npos);
    CHECK(content.find("[FREEZE] SUPER_FREEZE_STUCK") != std::string::npos);
    CHECK(content.find("[FREEZE] OBJ_RAM_CORRUPT") != std::string::npos);

    std::filesystem::remove(tmp_log);

    // Regression: Z80 warm-reset handshake (0x619FFB = 0x00 -> 0x619FFF = 0x77) must ack even when qsound_stub is OFF
    bus.set_qsound_stub_enabled(false);
    bus.write8(0x00619FFFu, 0x00u);
    bus.write8(0x00619FFBu, 0x00u);
    CHECK(bus.read8(0x00619FFFu) == 0x77u);

    // Regression: HybridRunner::call_subroutine must preserve live stack RAM and not fire pending IRQs or stall on STOP
    {
        std::vector<u8> tiny_rom(0x0200u, 0u);
        // Reset SSP=0x00FF2400, PC=0x000100
        tiny_rom[0] = 0x00; tiny_rom[1] = 0xFF; tiny_rom[2] = 0x24; tiny_rom[3] = 0x00;
        tiny_rom[4] = 0x00; tiny_rom[5] = 0x00; tiny_rom[6] = 0x01; tiny_rom[7] = 0x00;
        // Subroutine at 0x0100: MOVEQ #$42, D0 (0x7042); RTS (0x4E75)
        tiny_rom[0x100] = 0x70; tiny_rom[0x101] = 0x42;
        tiny_rom[0x102] = 0x4E; tiny_rom[0x103] = 0x75;
        std::unordered_map<u32, m68k::RecompFn> empty_tbl;
        m68k::HybridRunner hr(bus, tiny_rom, empty_tbl);
        bus.write32(0x00FF23FCu, 0xDEADBEEFu); // Live stack guard below SP
        hr.ctx().stopped = true;
        hr.ctx().pending_irq_mask = 0xFFu;
        hr.call_subroutine(0x000100u, 5000u);
        CHECK((hr.ctx().d[0] & 0xFFu) == 0x42u);
        CHECK(bus.read32(0x00FF23FCu) == 0xDEADBEEFu); // Stack RAM untouched!
    }

    return 0;
}

int test_custom_palette() {
    hal::MemoryBus bus;
    std::vector<u8> dummy_rom(0x4000, 0u);
    bus.load_program_rom(dummy_rom, dummy_rom);

    hal::CustomPaletteSystem cp;
    CHECK(cp.is_enabled());

    // Enter Character Select (mode=4, sub_phase=2, loop=0, P1 joined, hovering Wolverine 0x00)
    bus.write16(0xFF5104u, 0x0004u);
    bus.write16(0xFF5144u, 0x0002u);
    bus.write16(0xFF5146u, 0x0000u);
    bus.write8(0xFF5101u, 0x01u);
    bus.write8(0xFF5150u, 0x00u);
    bus.write8(0xFF5180u + 0x03u, 0u); // Pick 1
    bus.write16(0xFF5180u + 0x04u, 0u);
    bus.write16(0xFF4000u + 0x52u, 0x0000u); // Wolverine

    // 1. Live LB/LT cycling: LT (assist2) steps C1 -> C2 -> C3
    bus.input().p1 = {};
    bus.input().p1.assist2 = true;
    cp.pre_frame(bus);
    CHECK(cp.needs_overlay());
    bus.input().p1.assist2 = false;
    cp.pre_frame(bus);
    bus.input().p1.assist2 = true; // C3 (HP / Brown)
    cp.pre_frame(bus);
    bus.input().p1.assist2 = false;
    cp.pre_frame(bus);

    // Confirm with any button while previewing C3 -> locks color 2 (C3) and normalizes to LP
    bus.input().p1.lp = true;
    cp.pre_frame(bus);
    CHECK(cp.color_for(0, 0x0000u) == 2u);
    CHECK(bus.input().p1.lp && !bus.input().p1.lk);

    // 2. Live LB/LT preview on Pick 2 (Cyclops 0x02, after Wolverine 0x00 on Pick 1):
    //    Capcom places Pick 2 at OBJ pal 14 when Pick 1 is Wolverine (04B7A2..04B7AE), NOT pal 18 (Sabretooth grid portrait)!
    bus.write8(0xFF5180u + 0x03u, 1u); // Pick 2
    bus.write16(0xFF4800u + 0x52u, 0x0002u); // Cyclops
    bus.input().p1 = {};
    cp.pre_frame(bus);
    // Press LB (Assist1): C1 -> C6 (SILVER)
    bus.input().p1.assist1 = true;
    cp.pre_frame(bus);
    CHECK(cp.needs_overlay());
    {
        std::array<hal::Rgba8, hal::kCps2PaletteColors> sel_pal{};
        sel_pal[14u * 16u + 2u] = hal::Rgba8{0, 68, 221, 255};   // Cyclops bodysuit on Pal 14 (Pick 1 = Wolverine)
        sel_pal[18u * 16u + 2u] = hal::Rgba8{204, 153, 51, 255}; // Sabretooth grid portrait on Pal 18 (MUST stay untouched!)
        cp.apply_palette_overrides(bus, sel_pal);
        CHECK(sel_pal[14u * 16u + 2u].r > 120u); // Transformed to Silver!
        CHECK(sel_pal[18u * 16u + 2u].r == 204u && sel_pal[18u * 16u + 2u].g == 153u && sel_pal[18u * 16u + 2u].b == 51u);
    }
    bus.input().p1 = {};
    // Change hover briefly so direct 6-button pick test starts fresh (preview_active = 0)
    bus.write16(0xFF4800u + 0x52u, 0x0012u);
    cp.pre_frame(bus);
    bus.write16(0xFF4800u + 0x52u, 0x0002u);
    cp.pre_frame(bus);
    bus.input().p1.mp = true;
    cp.pre_frame(bus);
    CHECK(cp.color_for(0, 0x0002u) == 1u);
    CHECK(bus.input().p1.lk && !bus.input().p1.lp);

    // 2b. Stage Presentation Map (mode=4, loop_phase == 2) uses the same standing fighter sprites
    //     in pal 12..17 so custom colors MUST apply; VS / Loading screen (loop_phase >= 4) &
    //     Victory Quote screen (mode > 8) use multi-palette portraits — MUST NOT be overwritten!
    {
        bus.write16(0xFF5104u, 0x0004u);
        bus.write16(0xFF5146u, 0x0002u); // Stage Presentation Map
        std::array<hal::Rgba8, hal::kCps2PaletteColors> stage_pal{};
        stage_pal[12u * 16u + 3u] = hal::Rgba8{238, 238, 0, 255};
        cp.apply_palette_overrides(bus, stage_pal);
        CHECK(!(stage_pal[12u * 16u + 3u].r == 238u && stage_pal[12u * 16u + 3u].g == 238u && stage_pal[12u * 16u + 3u].b == 0u));

        bus.write16(0xFF5146u, 0x0004u); // VS / Loading screen
        std::array<hal::Rgba8, hal::kCps2PaletteColors> vs_pal{};
        vs_pal[12u * 16u + 3u] = hal::Rgba8{238, 238, 0, 255};
        vs_pal[15u * 16u + 8u] = hal::Rgba8{255, 204, 136, 255};
        cp.apply_palette_overrides(bus, vs_pal);
        CHECK(vs_pal[12u * 16u + 3u].r == 238u && vs_pal[12u * 16u + 3u].g == 238u && vs_pal[12u * 16u + 3u].b == 0u);
        CHECK(vs_pal[15u * 16u + 8u].r == 255u && vs_pal[15u * 16u + 8u].g == 204u && vs_pal[15u * 16u + 8u].b == 136u);

        bus.write16(0xFF5104u, 0x000Cu); // Post-battle quote screen
        cp.apply_palette_overrides(bus, vs_pal);
        CHECK(vs_pal[12u * 16u + 3u].r == 238u && vs_pal[12u * 16u + 3u].g == 238u && vs_pal[12u * 16u + 3u].b == 0u);
    }

    // 3. Palette override in Battle (mode=8): transforms Wolverine's C3 clothing ([2..5]/[7..10]),
    //    keeps outline ([0]) and skin ([11..14]) 100% bit-exact untouched!
    bus.write16(0xFF5104u, 0x0008u);
    std::array<hal::Rgba8, hal::kCps2PaletteColors> live_pal{};
    live_pal[12u * 16u + 0u]  = hal::Rgba8{0, 0, 0, 255};       // Outline (untouched)
    live_pal[12u * 16u + 3u]  = hal::Rgba8{238, 238, 0, 255};   // Yellow suit (primary cloth)
    live_pal[12u * 16u + 8u]  = hal::Rgba8{0, 68, 187, 255};    // Blue boots (secondary cloth)
    live_pal[12u * 16u + 11u] = hal::Rgba8{255, 204, 136, 255}; // Skin highlight (untouched!)
    cp.apply_palette_overrides(bus, live_pal);
    CHECK(live_pal[12u * 16u + 0u].r == 0u && live_pal[12u * 16u + 0u].b == 0u);
    CHECK(live_pal[12u * 16u + 3u].g < 220u);  // Yellow suit -> Warm Tan
    CHECK(live_pal[12u * 16u + 8u].r > live_pal[12u * 16u + 8u].b); // Blue boots -> Chocolate Brown!
    CHECK(live_pal[12u * 16u + 11u].r == 255u && live_pal[12u * 16u + 11u].g == 204u && live_pal[12u * 16u + 11u].b == 136u);

    // White hit-flash frame must NOT be overwritten
    for (std::size_t c = 0u; c < 15u; ++c) {
        live_pal[12u * 16u + c] = hal::Rgba8{255, 255, 255, 255};
    }
    cp.apply_palette_overrides(bus, live_pal);
    CHECK(live_pal[12u * 16u + 1u].r == 255u && live_pal[12u * 16u + 1u].g == 255u && live_pal[12u * 16u + 1u].b == 255u);

    // 4. FullMachineState rollback capture/restore + INI round-trip
    std::unordered_map<u32, m68k::RecompFn> empty_disp;
    m68k::HybridRunner hr(bus, dummy_rom, empty_disp);
    const auto st = net::capture_full_state(42u, bus, hr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &cp);
    CHECK(st.has_custom_palette == 1u);
    cp.reset();
    CHECK(cp.color_for(0, 0x0000u) == 0u);
    CHECK(net::restore_full_state(st, bus, hr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &cp));
    CHECK(cp.color_for(0, 0x0000u) == 2u);
    CHECK(cp.color_for(0, 0x0002u) == 1u);

    hal::RuntimeConfig cfg{};
    CHECK(cfg.custom_colors == true);
    cfg.custom_colors = false;
    const auto tmp_ini = std::filesystem::temp_directory_path() / "xmvsf_test_custom_colors.ini";
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.custom_colors == false);
    std::error_code ec;
    std::filesystem::remove(tmp_ini, ec);

    return 0;
}

int test_stage_select() {
    hal::RuntimeConfig cfg{};
    CHECK(cfg.stage_select == -1); // default: AUTO (Arcade)

    // 1. OverlayMenu index 22 cycles stage_select: -1 -> 0 -> ... -> 10 -> -1
    hal::OverlayMenu menu;
    menu.open();
    hal::InputState neutral{};
    hal::InputState dn{};
    dn.p1.down = true;
    hal::InputState rt{};
    rt.p1.right = true;
    hal::InputState lt{};
    lt.p1.left = true;

    (void)menu.update_menu_input(neutral, false, false, cfg);
    for (int i = 0; i < 22; ++i) {
        (void)menu.update_menu_input(dn, false, false, cfg);
        (void)menu.update_menu_input(neutral, false, false, cfg);
    }
    CHECK(menu.selected_index() == 22);

    // Step right 11 times: -1 -> 0 -> 1 -> ... -> 10
    for (int expected = 0; expected <= 10; ++expected) {
        const auto act = menu.update_menu_input(rt, false, false, cfg);
        (void)menu.update_menu_input(neutral, false, false, cfg);
        CHECK(act == hal::MenuAction::SettingsChanged);
        CHECK(cfg.stage_select == expected);
    }
    // One more right wraps 10 -> -1 (AUTO)
    CHECK(menu.update_menu_input(rt, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.stage_select == -1);

    // Step left from -1 wraps to 10 (MALL MAYHEM)
    CHECK(menu.update_menu_input(lt, false, false, cfg) == hal::MenuAction::SettingsChanged);
    (void)menu.update_menu_input(neutral, false, false, cfg);
    CHECK(cfg.stage_select == 10);

    // Render smoke check
    std::vector<u8> rgba;
    hal::MenuStatusInfo st{};
    menu.render_rgba(cfg, st, rgba);
    CHECK(rgba.size() == static_cast<std::size_t>(hal::OverlayMenu::kCanvasWidth * hal::OverlayMenu::kCanvasHeight * 4));

    // 2. INI round-trip for explicit stage (0..10) and auto (-1)
    const auto tmp_ini = std::filesystem::temp_directory_path() / "xmvsf_test_stage_select.ini";
    cfg.stage_select = 6; // Manhattan
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    hal::RuntimeConfig loaded{};
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.stage_select == 6);

    cfg.stage_select = -1; // Auto
    CHECK(hal::save_runtime_config(tmp_ini, cfg));
    CHECK(hal::load_runtime_config(tmp_ini, loaded));
    CHECK(loaded.stage_select == -1);

    std::error_code ec;
    std::filesystem::remove(tmp_ini, ec);
    return 0;
}

int test_udp_netplay_and_lobby() {
    // 1. Wire packet codec round-trip (HandshakeReq + InputFrame + malformed rejection)
    {
        net::NetPacket tx{};
        tx.type = net::NetPacketType::HandshakeReq;
        tx.session_id = 0x11223344u;
        tx.handshake.rom_crc32 = 0xDEADBEEFu;
        tx.handshake.rules_hash = net::compute_rules_hash(1u, true, true, 1u, 1u, 2u, 1u, 0xCAFEu);
        tx.handshake.input_delay = 2u;
        tx.handshake.player_id = 0xA7F391C24B08E21DULL;
        net::copy_fixed_ascii(tx.handshake.nickname, "VAGNAROK");
        net::copy_fixed_ascii(tx.handshake.country, "BR");

        std::array<u8, 256> wire{};
        const std::size_t n = net::encode_net_packet(tx, wire);
        CHECK(n == 48u);

        net::NetPacket rx{};
        CHECK(net::decode_net_packet(std::span<const u8>(wire.data(), n), rx));
        CHECK(rx.type == net::NetPacketType::HandshakeReq);
        CHECK(rx.session_id == 0x11223344u);
        CHECK(rx.handshake.rom_crc32 == 0xDEADBEEFu);
        CHECK(rx.handshake.rules_hash == tx.handshake.rules_hash);
        CHECK(rx.handshake.player_id == 0xA7F391C24B08E21DULL);
        CHECK(std::string(rx.handshake.nickname.data()) == "VAGNAROK");
        CHECK(std::string(rx.handshake.country.data()) == "BR");

        wire[0] ^= 0xFFu; // Corrupt magic
        CHECK(!net::decode_net_packet(std::span<const u8>(wire.data(), n), rx));

        net::NetPacket inp{};
        inp.type = net::NetPacketType::InputFrame;
        inp.session_id = 0x55667788u;
        inp.input.latest_frame = 120u;
        inp.input.ack_frame = 118u;
        inp.input.crc_frame = 60u;
        inp.input.state_crc32 = 0xB6F324F5u;
        inp.input.input_count = 3u;
        inp.input.inputs[0] = 0x0011u;
        inp.input.inputs[1] = 0x0022u;
        inp.input.inputs[2] = 0x0033u;
        const std::size_t n2 = net::encode_net_packet(inp, wire);
        CHECK(n2 > 20u);
        CHECK(net::decode_net_packet(std::span<const u8>(wire.data(), n2), rx));
        CHECK(rx.input.latest_frame == 120u);
        CHECK(rx.input.state_crc32 == 0xB6F324F5u);
        CHECK(rx.input.input_count == 3u);
        CHECK(rx.input.inputs[2] == 0x0033u);
    }

    // 2. Persistent PlayerIdentity generation, sanitization & reload
    {
        const std::filesystem::path tmp_id = std::filesystem::temp_directory_path() / "xmvsf_test_identity.ini";
        std::error_code ec;
        std::filesystem::remove(tmp_id, ec);

        net::PlayerIdentity id1{};
        CHECK(net::load_or_create_identity(tmp_id, id1));
        CHECK(id1.player_id != 0u);
        CHECK(id1.player_id_hex.size() == 16u);
        CHECK(id1.auth_token_hex.size() == 32u);
        id1.nickname = net::sanitize_nickname("vagnarok_br!", id1.player_id);
        id1.country = net::sanitize_country_code("br");
        id1.lobby_addr = "192.168.100.8:7777";
        id1.accept_challenges = false;
        CHECK(id1.nickname == "VAGNAROK_BR");
        CHECK(id1.country == "BR");
        CHECK(net::save_identity(tmp_id, id1));

        net::PlayerIdentity id2{};
        CHECK(net::load_or_create_identity(tmp_id, id2));
        CHECK(id2.player_id == id1.player_id);
        CHECK(id2.auth_token_hex == id1.auth_token_hex);
        CHECK(id2.nickname == "VAGNAROK_BR");
        CHECK(id2.country == "BR");
        CHECK(id2.lobby_addr == "192.168.100.8:7777");
        CHECK(!id2.accept_challenges);
        CHECK(net::recommend_input_delay_for_rtt(15u) == 0u);
        CHECK(net::recommend_input_delay_for_rtt(42u) == 1u);
        CHECK(net::recommend_input_delay_for_rtt(85u) == 2u);
        CHECK(net::recommend_input_delay_for_rtt(130u) == 3u);
        CHECK(net::recommend_input_delay_for_rtt(210u) == 4u);
        std::filesystem::remove(tmp_id, ec);

        // Persistent user profile directory & automatic one-time migration from legacy assets dir
        const std::filesystem::path tmp_root = std::filesystem::temp_directory_path() / "xmvsf_test_profile_mig";
        const std::filesystem::path legacy_dir = tmp_root / "extracted_old";
        const std::filesystem::path profile_dir = tmp_root / "user_profile";
        std::filesystem::remove_all(tmp_root, ec);
        std::filesystem::create_directories(legacy_dir, ec);
        CHECK(net::save_identity(legacy_dir / "xmvsf_identity.ini", id1));

#ifdef _WIN32
        _putenv_s("XMVSF_PROFILE_DIR", profile_dir.string().c_str());
#else
        setenv("XMVSF_PROFILE_DIR", profile_dir.string().c_str(), 1);
#endif
        const std::filesystem::path migrated_path =
            net::resolve_persistent_profile_file("xmvsf_identity.ini", legacy_dir);
        CHECK(migrated_path == profile_dir / "xmvsf_identity.ini");
        CHECK(std::filesystem::is_regular_file(migrated_path));

        // Even after wiping the legacy extracted/ folder, the persistent profile keeps player_id + auth_token
        std::filesystem::remove_all(legacy_dir, ec);
        net::PlayerIdentity id3{};
        CHECK(net::load_or_create_identity(migrated_path, id3));
        CHECK(id3.player_id == id1.player_id);
        CHECK(id3.auth_token_hex == id1.auth_token_hex);
        CHECK(id3.nickname == "VAGNAROK_BR");

#ifdef _WIN32
        _putenv_s("XMVSF_PROFILE_DIR", "");
#else
        unsetenv("XMVSF_PROFILE_DIR");
#endif
        std::filesystem::remove_all(tmp_root, ec);
    }

    // 3. Pixel-art Country Flags (16x11) render distinct artwork per country
    {
        std::vector<u8> fb_br(32u * 32u * 4u, 0u);
        std::vector<u8> fb_jp(32u * 32u * 4u, 0u);
        hal::draw_country_flag_rgba(fb_br, 32, 32, 4, 4, "BR");
        hal::draw_country_flag_rgba(fb_jp, 32, 32, 4, 4, "JP");
        CHECK(fb_br != fb_jp);
        CHECK(hal::find_country_index("BR") == 0);
        CHECK(hal::find_country_index("JP") > 0);
    }

    // 3b. Persistent Block / Unblock player_id (anti-spam)
    {
        const std::filesystem::path tmp_blk = std::filesystem::temp_directory_path() / "xmvsf_test_blocked.ini";
        std::error_code ec;
        std::filesystem::remove(tmp_blk, ec);

        net::LobbyClient lc1;
        lc1.load_blocked_list(tmp_blk);
        CHECK(!lc1.is_blocked("BBBBCCCCDDDDEEEE"));
        CHECK(lc1.toggle_block("BBBBCCCCDDDDEEEE", "SPAMMER"));
        CHECK(lc1.is_blocked("BBBBCCCCDDDDEEEE"));

        // Reload in a fresh LobbyClient -> still blocked by player_id even if nick changes!
        net::LobbyClient lc2;
        lc2.load_blocked_list(tmp_blk);
        CHECK(lc2.is_blocked("BBBBCCCCDDDDEEEE"));
        CHECK(!lc2.toggle_block("BBBBCCCCDDDDEEEE", "NEW_NICK"));
        CHECK(!lc2.is_blocked("BBBBCCCCDDDDEEEE"));
        std::filesystem::remove(tmp_blk, ec);
    }

    // 4. Real localhost UDP Loopback Stress Test (60ms RTT + 3% packet loss, 180 frames -> 0 desyncs!)
    {
        net::NetplayConfig cfg_host{};
        cfg_host.rom_crc32 = 0x12345678u;
        cfg_host.rules_hash = net::compute_rules_hash(1u, true, true, 1u, 1u, 2u, 1u, 0u);
        cfg_host.input_delay = 2u;
        cfg_host.player_id = 0x1111222233334444ULL;
        cfg_host.nickname = "HOST_BR";
        cfg_host.country = "BR";
        cfg_host.sim_rtt_ms = 60u;
        cfg_host.sim_loss_pct = 3u;

        net::NetplayConfig cfg_guest = cfg_host;
        cfg_guest.player_id = 0x5555666677778888ULL;
        cfg_guest.nickname = "GUEST_JP";
        cfg_guest.country = "JP";

        net::NetplaySession host;
        net::NetplaySession guest;
        CHECK(host.start_host(0u, cfg_host));
        CHECK(host.local_port() != 0u);
        CHECK(guest.start_connect(net::NetAddress{"127.0.0.1", host.local_port()}, 0u, cfg_guest));

        // Deterministic synthetic simulation state for both peers
        struct SimState { u32 acc = 0x10203040u; u64 f = 0u; };
        SimState sh{}, sg{};
        auto make_step = [](SimState& s) {
            return [&](net::FrameInput fi, bool) {
                s.acc = (s.acc * 1664525u + 1013904223u) ^
                        (static_cast<u32>(fi.p1_bits) << 16u) ^ static_cast<u32>(fi.p2_bits);
                ++s.f;
            };
        };
        auto make_save = [](SimState& s) {
            return [&](u64 frame) -> net::FullMachineState {
                net::FullMachineState st{};
                st.frame_number = frame;
                st.cpu.pc = s.acc;
                st.checksum_crc32 = net::compute_full_state_crc32(st);
                return st;
            };
        };
        auto make_load = [](SimState& s) {
            return [&](const net::FullMachineState& st) -> bool {
                s.acc = st.cpu.pc;
                s.f = st.frame_number;
                return true;
            };
        };

        u64 sim_ms = 1000u;
        for (int tick = 0; tick < 60 && (!host.is_running() || !guest.is_running()); ++tick) {
            sim_ms += 17u;
            host.poll(sim_ms);
            guest.poll(sim_ms);
        }
        CHECK(host.is_running() && guest.is_running());
        CHECK(host.stats().remote_nick == "GUEST_JP");
        CHECK(host.stats().remote_country == "JP");
        CHECK(guest.stats().remote_nick == "HOST_BR");
        CHECK(guest.stats().remote_country == "BR");

        for (int step = 0; step < 300 && (host.stats().current_frame < 180u || guest.stats().current_frame < 180u); ++step) {
            sim_ms += 17u;
            const u16 p1_in = static_cast<u16>((step % 7 == 0) ? net::input_bit::kLp : net::input_bit::kRight);
            const u16 p2_in = static_cast<u16>((step % 5 == 0) ? net::input_bit::kHk : net::input_bit::kLeft);
            if (host.stats().current_frame < 180u) {
                (void)host.advance_frame(sim_ms, p1_in, make_step(sh), make_save(sh), make_load(sh));
            } else {
                host.poll(sim_ms);
            }
            if (guest.stats().current_frame < 180u) {
                (void)guest.advance_frame(sim_ms, p2_in, make_step(sg), make_save(sg), make_load(sg));
            } else {
                guest.poll(sim_ms);
            }
        }
        // Flush final packets so both peers finish any tail rollbacks
        for (int tail = 0; tail < 20; ++tail) {
            sim_ms += 17u;
            host.poll(sim_ms);
            guest.poll(sim_ms);
        }
        CHECK(host.stats().current_frame >= 180u);
        CHECK(guest.stats().current_frame >= 180u);
        CHECK(!host.stats().desync_detected);
        CHECK(!guest.stats().desync_detected);
        host.stop();
        guest.stop();
    }

    // 5. CGNAT UDP Relay automatic fallback triggers after 3000ms when direct P2P is blocked
    {
        net::UdpSocket s_guest;
        CHECK(s_guest.bind(0u));
        net::NetplayConfig cfg{};
        cfg.rules_hash = 0x12345678u;
        cfg.player_id = 0x1111222233334444ULL;
        cfg.nickname = "CGNAT_BR";
        cfg.country = "BR";
        cfg.relay_addr = net::NetAddress{"127.0.0.1", 59998u};
        cfg.relay_match_id = 99u;

        net::NetplaySession sess;
        // Point direct peer to an unreachable port so P2P never answers
        CHECK(sess.start_punched(std::move(s_guest), net::NetAddress{"127.0.0.1", 59999u}, false, cfg));
        const u64 t0 = net::monotonic_time_ms();
        sess.poll(t0 + 1000u);
        CHECK(!sess.stats().using_relay);
        sess.poll(t0 + net::NetplaySession::kRelayFallbackDelayMs + 100u);
        CHECK(sess.stats().using_relay);
        sess.stop();
    }

    // 6. OnlineOverlay win-score counter & compact centered HUD (must not overlap HP/character names)
    {
        net::OnlineOverlay ov;
        CHECK(ov.p1_wins() == 0u && ov.p2_wins() == 0u);
        // Live fight (round 0x08) -> P1 wins (0x0A, p1_hp > p2_hp)
        ov.update_match_score(true, 0x0008u, 0x03u, 0x08u, 144u, 144u);
        ov.update_match_score(true, 0x0008u, 0x03u, 0x0Au, 90u, 0u);
        // Repeated 0x0A frames must NOT double-count
        ov.update_match_score(true, 0x0008u, 0x03u, 0x0Au, 90u, 0u);
        CHECK(ov.p1_wins() == 1u && ov.p2_wins() == 0u);
        // Next fight: P2 wins
        ov.update_match_score(true, 0x0008u, 0x03u, 0x08u, 144u, 144u);
        ov.update_match_score(true, 0x0008u, 0x03u, 0x0Au, 0u, 45u);
        CHECK(ov.p1_wins() == 1u && ov.p2_wins() == 1u);
        // Draw (equal HP) increments neither
        ov.update_match_score(true, 0x0008u, 0x03u, 0x08u, 144u, 144u);
        ov.update_match_score(true, 0x0008u, 0x03u, 0x0Au, 0u, 0u);
        CHECK(ov.p1_wins() == 1u && ov.p2_wins() == 1u);
        ov.reset_match_score();
        CHECK(ov.p1_wins() == 0u && ov.p2_wins() == 0u);
    }
    return 0;
}

int test_deterministic_replay_takeover_and_tas() {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::temp_directory_path() / "xmvsf_test_replays_025";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    // 1. Binary .xvsrep RLE save/load round-trip (with FullMachineState initial snapshot)
    {
        net::ReplayData orig{};
        orig.header.kind = net::ReplayKind::AutoArcade;
        orig.header.created_unix_ts = 1798200000ULL;
        orig.header.p1_nick = "VAGNAROK";
        orig.header.p1_country = "BR";
        orig.header.p2_nick = "KALLEW";
        orig.header.p2_country = "BR";
        orig.header.rules.team_mode = 1u;
        orig.header.rules.air_dash_mode = 2u;
        orig.header.rules.roll_mode = 2u;
        orig.header.rules.combo_breaker_mode = 1u;
        orig.header.rules.stage_select = 4;
        orig.header.final_crc32 = 0xCAFEBABEu;

        net::FullMachineState init_st{};
        init_st.frame_number = 777u;
        init_st.bus.work_ram[0] = 0x5Au;
        init_st.bus.work_ram[1024] = 0xA5u;
        init_st.checksum_crc32 = net::compute_full_state_crc32(init_st);
        orig.initial_state = init_st;
        orig.header.has_initial_state = 1u;

        // 500 frames with runs (tests RLE compression & exact decompression)
        for (u32 f = 0u; f < 500u; ++f) {
            const u16 p1 = (f < 200u) ? 0x0011u : (f < 350u ? 0x0022u : static_cast<u16>(f & 0xFFu));
            const u16 p2 = (f < 250u) ? 0x0044u : 0x0088u;
            orig.frames.push_back(net::FrameInput{p1, p2});
        }
        orig.header.total_frames = static_cast<u32>(orig.frames.size());

        const fs::path fpath = tmp_dir / net::make_replay_filename(orig.header);
        std::string err;
        CHECK(net::save_replay_file(fpath, orig, &err));

        // Fast header-only scan matches full metadata
        net::ReplayHeader hdr_only{};
        CHECK(net::load_replay_header(fpath, hdr_only, &err));
        CHECK(hdr_only.p1_nick == "VAGNAROK");
        CHECK(hdr_only.p2_nick == "KALLEW");
        CHECK(hdr_only.total_frames == 500u);
        CHECK(hdr_only.final_crc32 == 0xCAFEBABEu);
        CHECK(hdr_only.rules.stage_select == 4);

        // Full load matches every single frame & initial_state byte!
        net::ReplayData loaded{};
        CHECK(net::load_replay_file(fpath, loaded, &err));
        CHECK(loaded.frames.size() == orig.frames.size());
        for (std::size_t i = 0u; i < orig.frames.size(); ++i) {
            CHECK(loaded.frames[i] == orig.frames[i]);
        }
        CHECK(loaded.initial_state.has_value());
        CHECK(loaded.initial_state->frame_number == 777u);
        CHECK(loaded.initial_state->bus.work_ram[0] == 0x5Au);
        CHECK(loaded.initial_state->bus.work_ram[1024] == 0xA5u);
    }

    // 2. Auto-rotation keeps max_auto_keep auto replays and NEVER deletes Manual / TasMovie
    {
        const fs::path rot_dir = tmp_dir / "rotation";
        fs::create_directories(rot_dir, ec);
        for (u64 i = 0u; i < 6u; ++i) {
            net::ReplayData rd{};
            rd.header.kind = (i % 2u == 0u) ? net::ReplayKind::AutoArcade : net::ReplayKind::AutoOnline;
            rd.header.created_unix_ts = 1000u + i * 10u;
            rd.header.p1_nick = "P1";
            rd.header.p2_nick = "AUTO" + std::to_string(i);
            rd.frames.assign(10u, net::FrameInput{0x01u, 0x02u});
            rd.header.total_frames = 10u;
            CHECK(net::save_replay_file(rot_dir / ("auto_" + std::to_string(i) + ".xvsrep"), rd));
        }
        // Add 1 protected TasMovie and 1 protected Manual with OLDER timestamps
        {
            net::ReplayData tas{};
            tas.header.kind = net::ReplayKind::TasMovie;
            tas.header.created_unix_ts = 500u;
            tas.header.p1_nick = "TASER";
            tas.header.p2_nick = "CPU";
            tas.frames.assign(5u, net::FrameInput{0x05u, 0x00u});
            tas.header.total_frames = 5u;
            CHECK(net::save_replay_file(rot_dir / "tas_protected.xvsrep", tas));

            net::ReplayData fav{};
            fav.header.kind = net::ReplayKind::Manual;
            fav.header.created_unix_ts = 400u;
            fav.header.p1_nick = "FAV";
            fav.header.p2_nick = "CPU";
            fav.frames.assign(5u, net::FrameInput{0x09u, 0x00u});
            fav.header.total_frames = 5u;
            CHECK(net::save_replay_file(rot_dir / "fav_protected.xvsrep", fav));
        }
        const std::size_t deleted = net::prune_auto_replays(rot_dir, 3u);
        CHECK(deleted == 3u);
        const auto remaining = net::list_replays(rot_dir, 50u);
        CHECK(remaining.size() == 5u); // 3 newest auto + 1 tas + 1 manual!
        CHECK(fs::exists(rot_dir / "tas_protected.xvsrep"));
        CHECK(fs::exists(rot_dir / "fav_protected.xvsrep"));
    }

    // 3. ReplayPlayer: Watch, Rewind, SF6 Replay Takeover (P1 & P2), Retry & Resume Watch
    {
        net::ReplayData rd{};
        rd.header.kind = net::ReplayKind::AutoOnline;
        rd.header.p1_nick = "RYU";
        rd.header.p2_nick = "KEN";
        for (u32 f = 0u; f < 400u; ++f) {
            rd.frames.push_back(net::FrameInput{static_cast<u16>(0x0100u + f), static_cast<u16>(0x0200u + f)});
        }
        rd.header.total_frames = 400u;

        net::ReplayPlayer pl;
        pl.start(rd);
        CHECK(pl.is_active() && pl.mode() == net::ReplayMode::Watch);

        u64 sim_frame = 0u;
        auto make_st = [&](u64 f) {
            net::FullMachineState st{};
            st.frame_number = f;
            st.checksum_crc32 = static_cast<u32>(0xA0000000u + f);
            return st;
        };
        auto load_st = [&](const net::FullMachineState& st) -> bool {
            sim_frame = st.frame_number;
            return true;
        };

        pl.maybe_capture_keyframe(make_st(0u));
        for (u32 i = 0u; i < 220u; ++i) {
            const auto fi = pl.next_frame_input(net::FrameInput{0u, 0u});
            CHECK(fi.has_value());
            CHECK(fi->p1_bits == static_cast<u16>(0x0100u + i));
            CHECK(fi->p2_bits == static_cast<u16>(0x0200u + i));
            ++sim_frame;
            if ((pl.current_frame() % net::ReplayPlayer::kKeyframeInterval) == 0u) {
                pl.maybe_capture_keyframe(make_st(sim_frame));
            }
        }
        CHECK(pl.current_frame() == 220u);

        // Rewind jumps back to keyframe at 180
        CHECK(pl.rewind(load_st));
        CHECK(pl.current_frame() == 180u);
        CHECK(sim_frame == 180u);

        // SF6 Takeover P1 at frame 180: P1 uses live input, P2 keeps recorded input!
        pl.begin_takeover(0, make_st(180u));
        CHECK(pl.mode() == net::ReplayMode::TakeoverP1);
        const auto tk1 = pl.next_frame_input(net::FrameInput{0x00FFu, 0x0000u});
        CHECK(tk1.has_value());
        CHECK(tk1->p1_bits == 0x00FFu);
        CHECK(tk1->p2_bits == static_cast<u16>(0x0200u + 180u));
        ++sim_frame;

        // Retry Takeover restores exact anchor frame 180!
        CHECK(pl.retry_takeover(load_st));
        CHECK(pl.mode() == net::ReplayMode::TakeoverP1);
        CHECK(pl.current_frame() == 180u && sim_frame == 180u);

        // Resume Watch from Takeover restores anchor & returns to Watch mode
        CHECK(pl.resume_watch_from_takeover(load_st));
        CHECK(pl.mode() == net::ReplayMode::Watch);
        CHECK(pl.current_frame() == 180u);

        // 4. BizHawk-style TAS Mode: Rerecord, Save/Load Slot, Export tas_*.xvsrep
        pl.begin_tas_rerecord(3u);
        CHECK(pl.mode() == net::ReplayMode::TasRecord);
        CHECK(pl.rerecord_count() == 1u);
        CHECK(pl.total_frames() == 180u); // Truncated at cursor!

        CHECK(pl.save_tas_slot(0u, make_st(180u)));
        const auto rec_a = pl.next_frame_input(net::FrameInput{0x00AAu, 0x00BBu});
        CHECK(rec_a.has_value() && rec_a->p1_bits == 0x00AAu && rec_a->p2_bits == 0x00BBu);
        CHECK(pl.total_frames() == 181u);

        // Load TAS Slot 0: rewinds timeline to 180, increments rerecord_count -> 2!
        CHECK(pl.load_tas_slot(0u, load_st));
        CHECK(pl.current_frame() == 180u);
        CHECK(pl.total_frames() == 180u);
        CHECK(pl.rerecord_count() == 2u);

        // Record new optimized frame and export TAS movie
        const auto rec_b = pl.next_frame_input(net::FrameInput{0x00CCu, 0x00DDu});
        CHECK(rec_b.has_value() && rec_b->p1_bits == 0x00CCu);

        fs::path tas_saved;
        CHECK(pl.save_tas_movie(tmp_dir, 0xDEADBEEFu, &tas_saved));
        CHECK(fs::exists(tas_saved));
        net::ReplayData tas_loaded{};
        CHECK(net::load_replay_file(tas_saved, tas_loaded));
        CHECK(tas_loaded.header.kind == net::ReplayKind::TasMovie);
        CHECK(tas_loaded.header.rerecord_count == 2u);
        CHECK(tas_loaded.frames.size() == 181u);
        CHECK(tas_loaded.frames[180].p1_bits == 0x00CCu);

        // Verify HUD overlay renders cleanly without crashing
        std::vector<u8> rgba;
        pl.render_overlay_rgba(384, 224, rgba, true);
        CHECK(rgba.size() == 384u * 224u * 4u);

        // 5. OverlayMenu REPLAYS / TAS 2-tap DeleteReplay confirmation
        hal::OverlayMenu rmenu;
        hal::RuntimeConfig rcfg{};
        rmenu.set_replay_entries({hal::MenuReplayItem{tas_saved, "[TAS] RYU VS KEN", "3V3 00:03"}});
        rmenu.open();
        hal::InputState neutral{};
        // Release latched edges
        (void)rmenu.update_menu_input(neutral, false, false, rcfg);
        // Navigate down 24 times to row 24 ("REPLAYS / TAS")
        for (int s = 0; s < 24; ++s) {
            hal::InputState dn{};
            dn.p1.down = true;
            (void)rmenu.update_menu_input(dn, false, false, rcfg);
            (void)rmenu.update_menu_input(neutral, false, false, rcfg);
        }
        // Enter REPLAYS submenu, move to row 1 (saved TAS)
        (void)rmenu.update_menu_input(neutral, true, false, rcfg);
        (void)rmenu.update_menu_input(neutral, false, false, rcfg);
        CHECK(rmenu.is_in_replay_menu());
        {
            hal::InputState dn{};
            dn.p1.down = true;
            (void)rmenu.update_menu_input(dn, false, false, rcfg);
            (void)rmenu.update_menu_input(neutral, false, false, rcfg);
        }
        // 1st Delete press arms confirmation (does NOT delete yet)
        CHECK(rmenu.update_menu_input(neutral, false, false, rcfg, hal::PadControl::None, 0, true) == hal::MenuAction::None);
        (void)rmenu.update_menu_input(neutral, false, false, rcfg, hal::PadControl::None, 0, false);
        // 2nd Delete press emits MenuAction::DeleteReplay with exact path!
        CHECK(rmenu.update_menu_input(neutral, false, false, rcfg, hal::PadControl::None, 0, true) == hal::MenuAction::DeleteReplay);
        CHECK(rmenu.selected_replay_path() == tas_saved);
    }

    fs::remove_all(tmp_dir, ec);
    return 0;
}

int test_training_mode_2_0_lab() {
    hal::MemoryBus bus;
    hal::TrainingSystem tr;
    tr.set_mode(hal::TrainingMode::Full);

    // Seed active battle RAM
    bus.write8(0x00FF5100u, 1u);      // in_game = 1
    bus.write8(0x00FF5101u, 0x03u);   // P1 + P2 active
    bus.write16(0x00FF5104u, 0x0008u);// Battle mode
    bus.write8(0x00FF5000u, 0x08u);   // Round active
    bus.write8(0x00FF4000u, 1u);      // P1 live
    bus.write8(0x00FF4400u, 1u);      // P2 live
    bus.write16(0x00FF4000u + 0x000Cu, 0x01C0u); // P1 PosX = 448
    bus.write16(0x00FF4400u + 0x000Cu, 0x0240u); // P2 PosX = 576 -> center = 512 (0x0200)
    bus.write16(0x00FF4000u + 0x0010u, 0x0028u); // Ground Y = 40
    bus.write16(0x00FF4400u + 0x0010u, 0x0028u);
    bus.write16(0x00FF4000u + 0x0210u, 144u);
    bus.write16(0x00FF4400u + 0x0210u, 144u);

    // Run 1 pre_frame so arena_center_x / arena_ground_y are captured
    tr.pre_frame(bus);

    // 1. Quick Position Reset: LeftCorner / RightCorner / Center
    bus.write16(0x00FF4400u + 0x0210u, 80u); // Simulate P2 damage
    CHECK(tr.reset_positions(bus, hal::TrainingResetPos::LeftCorner));
    const i16 p1_lc = static_cast<i16>(bus.read16(0x00FF4000u + 0x000Cu));
    const i16 p2_lc = static_cast<i16>(bus.read16(0x00FF4400u + 0x000Cu));
    CHECK(p2_lc < p1_lc); // P2 cornered on the left wall, P1 pressing from right
    CHECK((bus.read8(0x00FF4000u + 0x004Bu) & 1u) == 0u); // P1 faces left
    CHECK((bus.read8(0x00FF4400u + 0x004Bu) & 1u) == 1u); // P2 faces right
    CHECK(bus.read16(0x00FF4400u + 0x0210u) == 144u);     // HP restored to 100%

    CHECK(tr.reset_positions(bus, hal::TrainingResetPos::RightCorner));
    const i16 p1_rc = static_cast<i16>(bus.read16(0x00FF4000u + 0x000Cu));
    const i16 p2_rc = static_cast<i16>(bus.read16(0x00FF4400u + 0x000Cu));
    CHECK(p1_rc < p2_rc && p2_rc > 0x0200); // P2 cornered on the right wall
    CHECK((bus.read8(0x00FF4000u + 0x004Bu) & 1u) == 1u); // P1 faces right
    CHECK((bus.read8(0x00FF4400u + 0x004Bu) & 1u) == 0u); // P2 faces left

    CHECK(tr.reset_positions(bus, hal::TrainingResetPos::Center));
    CHECK(static_cast<i16>(bus.read16(0x00FF4000u + 0x000Cu)) == 0x0200 - 64);
    CHECK(static_cast<i16>(bus.read16(0x00FF4400u + 0x000Cu)) == 0x0200 + 64);

    // 2. Auto-Block: Always & AfterFirstHit
    tr.set_guard_mode(hal::DummyGuardMode::Always);
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p2 = hal::PlayerInput{};
    tr.apply_dummy_pre(bus);
    CHECK(bus.input().p2.right && !bus.input().p2.left && !bus.input().p2.down);

    // Crouching P1 triggers crouch guard (Down + Back)
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p1.down = true;
    bus.input().p2 = hal::PlayerInput{};
    tr.apply_dummy_pre(bus);
    CHECK(bus.input().p2.right && bus.input().p2.down);

    // AfterFirstHit: does NOT block before hitstun, arms on hitstun, disarms after 45 idle frames
    tr.set_guard_mode(hal::DummyGuardMode::AfterFirstHit);
    CHECK(!tr.is_guard_armed());
    bus.input().p1 = hal::PlayerInput{};
    bus.input().p2 = hal::PlayerInput{};
    bus.write8(0x00FF4400u + 0x00D5u, 0u); // Not in hitstun
    tr.apply_dummy_pre(bus);
    CHECK(!bus.input().p2.right && !bus.input().p2.left); // Takes 1st hit!

    bus.write8(0x00FF4400u + 0x00D5u, 12u); // P2 enters hitstun!
    bus.input().p2 = hal::PlayerInput{};
    tr.apply_dummy_pre(bus);
    CHECK(tr.is_guard_armed());
    CHECK(bus.input().p2.right); // Immediately blocks any gap!

    // Leave hitstun for 45 frames -> guard auto-disarms for next combo attempt
    bus.write8(0x00FF4400u + 0x00D5u, 0u);
    for (int f = 0; f < 46; ++f) {
        bus.input().p2 = hal::PlayerInput{};
        tr.pre_frame(bus);
        tr.post_frame(bus);
    }
    CHECK(!tr.is_guard_armed());

    // 3. Multi-Slot Dummy (Slot 1 / 2 / 3) + Random Mix-up Playback
    tr.set_guard_mode(hal::DummyGuardMode::Off);
    // Record 2 frames in Slot 1 (LP)
    tr.set_dummy_slot_mode(hal::DummySlotMode::Slot1);
    tr.toggle_dummy_record();
    for (int f = 0; f < 2; ++f) {
        bus.input().p1 = hal::PlayerInput{};
        bus.input().p1.lp = true;
        tr.apply_dummy_pre(bus);
    }
    tr.toggle_dummy_record();
    CHECK(tr.dummy_recorded_frames(0u) == 2u);

    // Record 2 frames in Slot 2 (HK)
    tr.set_dummy_slot_mode(hal::DummySlotMode::Slot2);
    tr.toggle_dummy_record();
    for (int f = 0; f < 2; ++f) {
        bus.input().p1 = hal::PlayerInput{};
        bus.input().p1.hk = true;
        tr.apply_dummy_pre(bus);
    }
    tr.toggle_dummy_record();
    CHECK(tr.dummy_recorded_frames(1u) == 2u);
    CHECK(tr.dummy_recorded_frames(2u) == 0u); // Slot 3 stays empty

    // Playback in Random mode must ONLY select populated slots (0 or 1), never empty Slot 2!
    tr.set_dummy_slot_mode(hal::DummySlotMode::Random);
    tr.toggle_dummy_playback(true);
    CHECK(tr.dummy_state() == hal::TrainingSystem::DummyState::Looping);
    for (int f = 0; f < 80; ++f) {
        bus.input().p2 = hal::PlayerInput{};
        tr.apply_dummy_pre(bus);
        CHECK(tr.dummy_playing_slot() == 0u || tr.dummy_playing_slot() == 1u);
    }
    tr.stop_dummy();

    // Verify RuntimeConfig INI persistence for training_guard & training_dummy_slot
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path ini_p = fs::temp_directory_path() / "xmvsf_test_train20.ini";
    hal::RuntimeConfig wcfg{};
    wcfg.training_guard = hal::DummyGuardMode::AfterFirstHit;
    wcfg.training_dummy_slot = hal::DummySlotMode::Random;
    CHECK(hal::save_runtime_config(ini_p, wcfg));
    hal::RuntimeConfig rcfg{};
    CHECK(hal::load_runtime_config(ini_p, rcfg));
    CHECK(rcfg.training_guard == hal::DummyGuardMode::AfterFirstHit);
    CHECK(rcfg.training_dummy_slot == hal::DummySlotMode::Random);
    fs::remove(ini_p, ec);
    return 0;
}

int test_online_spectator_and_quick_chat() {
    // 1. Frame-0 Spectator fast-path: XVSP packets sync at frame 0 and buffer 60 frames before stepping
    {
        net::SpectatorMatchInfo info{};
        info.match_id = 77u;
        info.p1_nick = "VAGNAROK";
        info.p1_country = "BR";
        info.p2_nick = "KALLEW";
        info.p2_country = "BR";
        info.team_mode = 1u;

        net::SpectatorReceiver rx;
        rx.start(info);
        CHECK(rx.is_active() && !rx.is_synced() && rx.is_buffering());

        for (u32 b = 0u; b < 7u; ++b) {
            std::array<net::FrameInput, 10> batch{};
            for (u32 i = 0u; i < 10u; ++i) {
                batch[i] = net::FrameInput{static_cast<u16>(b * 10u + i + 1u), static_cast<u16>(0x100u + i)};
            }
            const auto pkt = net::SpectatorBroadcaster::build_xvsp_packet(77u, b * 10u, batch);
            rx.ingest_packet(pkt, 1000u + b * 160u);
        }
        CHECK(rx.is_synced());
        CHECK(rx.buffered_frames() == 70u);
        CHECK(rx.compute_steps_for_tick() == 1);
        const auto f0 = rx.pop_next_input();
        CHECK(f0.has_value() && f0->p1_bits == 1u && f0->p2_bits == 0x100u);
        CHECK(rx.current_frame() == 1u);
    }

    // 2. Mid-Match Spectator join: zero-RLE chunked XVSS snapshot reassembly + CRC-32 verification + post-snap XVSP
    {
        net::FullMachineState snap{};
        snap.frame_number = 1234u;
        snap.bus.work_ram[0] = 0x42u;
        snap.bus.work_ram[2048] = 0x99u;
        snap.checksum_crc32 = net::compute_full_state_crc32(snap);

        net::SpectatorBroadcaster tx;
        tx.start_match(88u);
        tx.set_spectator_count(1u);
        tx.begin_snapshot_broadcast(snap);

        // Loopback UDP relay between broadcaster & receiver
        net::UdpSocket srv_sock;
        CHECK(srv_sock.bind(0u));
        net::LobbyClient host_lobby;
        net::PlayerIdentity hid{};
        hid.player_id_hex = "0123456789ABCDEF";
        hid.auth_token_hex = "0123456789ABCDEF0123456789ABCDEF";
        hid.nickname = "HOST";
        hid.country = "BR";
        CHECK(host_lobby.connect(net::NetAddress{"127.0.0.1", srv_sock.local_port()},
                                 hid, 1u, true, net::LobbyPlayerStatus::InMatch, 0u));

        net::SpectatorMatchInfo info{};
        info.match_id = 88u;
        info.p1_nick = "HOST";
        info.p2_nick = "GUEST";
        net::SpectatorReceiver rx;
        rx.start(info);

        std::array<u8, 1400> buf{};
        net::NetAddress src;
        for (int tick = 0; tick < 60 && !rx.is_synced(); ++tick) {
            tx.pump_snapshot_chunks(host_lobby, 2000u + static_cast<u64>(tick) * 16u, 8u);
            for (int r = 0; r < 16; ++r) {
                const std::size_t n = srv_sock.recv_from(buf, src);
                if (n == 0u) break;
                if (n >= 12u && buf[0] == 'X' && buf[1] == 'V' && buf[2] == 'S' && buf[3] == 'S') {
                    rx.ingest_packet(std::span<const u8>(buf.data(), n), 2000u + static_cast<u64>(tick) * 16u);
                }
            }
        }
        CHECK(rx.is_synced());
        const auto got_snap = rx.consume_ready_snapshot();
        CHECK(got_snap.has_value());
        CHECK(got_snap->frame_number == 1234u);
        CHECK(got_snap->bus.work_ram[0] == 0x42u);
        CHECK(got_snap->bus.work_ram[2048] == 0x99u);
        CHECK(rx.current_frame() == 1234u);

        // Verify Spectator HUD renders cleanly without crashing
        net::OnlineOverlay ov;
        net::NetplaySession idle_net;
        std::vector<u8> rgba;
        ov.render_rgba(384, 224, 3000u, hid, true, host_lobby, idle_net, rgba, true, &rx);
        CHECK(rgba.size() == 384u * 224u * 4u);
        host_lobby.disconnect();
    }
    return 0;
}

int test_visual_polish_and_3v3_quick_order() {
    // 1. PPU 0xFDu VS screen suppression clears residual STAGE 02 portraits in pal 0..23 while preserving VS logo (pal 24+)
    {
        hal::MemoryBus bus;
        hal::PpuRenderer renderer;
        std::vector<u8> gfx(512u * 128u, 0x11u); // solid color 1 tiles
        auto write_obj = [&](u32 idx, u16 x, u16 y, u16 code, u16 attr) {
            const u32 a = 0x700000u + idx * 8u;
            bus.write16(a + 0u, x);
            bus.write16(a + 2u, y);
            bus.write16(a + 4u, code);
            bus.write16(a + 6u, attr);
        };
        write_obj(0u, 20u, 40u, 1u, 0x0002u);  // pal 2 (residual STAGE 02 portrait -> MUST be suppressed)
        write_obj(1u, 60u, 40u, 1u, 0x0017u);  // pal 23 (residual map portrait -> MUST be suppressed)
        write_obj(2u, 100u, 40u, 1u, 0x0018u); // pal 24 (VS logo -> MUST remain visible!)
        write_obj(3u, 0u, 0x8000u, 0u, 0xFF00u);

        std::vector<u16> fb(384u * 224u, 0x000Fu);
        const std::array<hal::ObjSuppressRegion, 1> supp{{{ -256, -256, 640, 480, 0xFDu }}};
        renderer.render_frame(bus, gfx, 384, 224, fb, supp);
        CHECK(fb[44u * 384u + 24u] == 0x000Fu); // pal 2 suppressed!
        CHECK(fb[44u * 384u + 64u] == 0x000Fu); // pal 23 suppressed!
        CHECK(fb[44u * 384u + 104u] != 0x000Fu); // pal 24 VS logo preserved!
    }

    // 2. 3v3 VS Screen Quick Order Select (hold LT -> promotes 3rd fighter to Point on battle start)
    {
        hal::MemoryBus bus;
        hal::Mvc2TeamSystem team;
        team.set_mode(hal::TeamMode::Mvc2_3v3);

        // Seed 3-member P1 team [Wolverine 0x00, Cyclops 0x02, Storm 0x04]
        auto snap = team.capture();
        snap.teams[0].pick3_stage = 3u;
        snap.teams[0].members[0].char_id = 0x0000u; snap.teams[0].members[0].initialized = 1u;
        snap.teams[0].members[1].char_id = 0x0002u; snap.teams[0].members[1].initialized = 1u;
        snap.teams[0].members[2].char_id = 0x0004u; snap.teams[0].members[2].initialized = 1u;
        team.restore(snap);

        bus.write8(0x00FF5100u, 1u);       // in_game
        bus.write8(0x00FF5101u, 0x01u);    // P1 active
        bus.write16(0x00FF5104u, 0x0004u); // CharSelect / VS
        bus.write16(0x00FF5144u, 2u);      // sub_phase = 2 (kAddrSelectSubPhase)
        bus.write16(0x00FF5146u, 4u);      // loop_phase = 4 (kAddrSelectLoop, VS screen)
        bus.write16(0x00FF4000u + 0x52u, 0x0000u);
        bus.write16(0x00FF4800u + 0x52u, 0x0002u);
        bus.write16(0x00FF4400u + 0x52u, 0x0012u);
        bus.write16(0x00FF4C00u + 0x52u, 0x0014u);

        // Hold LT (assist2) on VS screen -> swaps Storm (0x04) LIVE into Point (0xFF4052) BEFORE Battle!
        bus.input().p1.assist2 = true;
        team.pre_frame(bus);
        CHECK(team.team(0).vs_order_pick == 2u);
        CHECK(bus.read16(0x00FF4000u + 0x52u) == 0x0004u); // Storm already in Point BEFORE sub_00FEB2!
        CHECK(team.team(0).members[0].char_id == 0x0004u);

        // Transition into Battle -> Storm starts natively as Point with zero mid-fight Tag-In!
        bus.input().p1.assist2 = false;
        bus.write16(0x00FF5104u, 0x0008u);
        bus.write8(0x00FF5000u, 0x08u);
        team.pre_frame(bus);
        CHECK(team.team(0).members[0].char_id == 0x0004u);
        CHECK(team.team(0).tag_pulse_frames == 0u);
        CHECK(team.team(0).vs_order_pick == 0u);
    }
    return 0;
}

} // namespace

int main() {
    if (test_hashing() != 0) return 1;
    if (test_cps2_key_and_feistel() != 0) return 1;
    if (test_memory_bus_and_ppu() != 0) return 1;
    if (test_m68k_decoder_and_alu() != 0) return 1;
    if (test_eeprom_and_interpreter() != 0) return 1;
    if (test_z80_and_qsound_dsp() != 0) return 1;
    if (test_rollback_manager() != 0) return 1;
    if (test_gamepad_and_2p_input() != 0) return 1;
    if (test_secret_roster() != 0) return 1;
    if (test_tag_swap_active_slots() != 0) return 1;
    if (test_parry_system() != 0) return 1;
    if (test_training_mode() != 0) return 1;
    if (test_mvc2_3v3_system() != 0) return 1;
    if (test_mvc2_team_hyper_combo() != 0) return 1;
    if (test_mvc2_cross_feature_synergy() != 0) return 1;
    if (test_machine_trace() != 0) return 1;
    if (test_button_config_menu() != 0) return 1;
    if (test_training_mode_pro() != 0) return 1;
    if (test_native_3v3_hud() != 0) return 1;
    if (test_patch_system_phase1() != 0) return 1;
    if (test_patch_system_phase2() != 0) return 1;
    if (test_patch_system_phase3_watches() != 0) return 1;
    if (test_ppu_layers_and_json_capture() != 0) return 1;
    if (test_obj_sprite_inspector_and_suppress() != 0) return 1;
    if (test_tile_and_palette_viewers() != 0) return 1;
    if (test_air_dash_phase1() != 0) return 1;
    if (test_air_dash_phase2() != 0) return 1;
    if (test_kof_roll_dodge() != 0) return 1;
    if (test_combo_breaker() != 0) return 1;
    if (test_gameplay_flight_recorder() != 0) return 1;
    if (test_custom_palette() != 0) return 1;
    if (test_stage_select() != 0) return 1;
    if (test_udp_netplay_and_lobby() != 0) return 1;
    if (test_deterministic_replay_takeover_and_tas() != 0) return 1;
    if (test_training_mode_2_0_lab() != 0) return 1;
    if (test_online_spectator_and_quick_chat() != 0) return 1;
    if (test_visual_polish_and_3v3_quick_order() != 0) return 1;
    {
        // Guarded in-memory ROM data patch (e.g. Akuma LK Tatsumaki 0x0971C2: 0x10 -> 0x07)
        hal::MemoryBus b;
        std::vector<u8> fake_rom(0x00097200u, 0x00u);
        fake_rom[0x000971C2u] = 0x10u;
        b.load_program_rom(fake_rom);
        CHECK(!b.patch_rom_data_u8(0x000971C2u, 0x99u, 0x07u)); // Mismatching expected byte -> untouched
        CHECK(b.read8(0x000971C2u) == 0x10u);
        CHECK(b.patch_rom_data_u8(0x000971C2u, 0x10u, 0x07u));  // Matching expected byte -> patched
        CHECK(b.read8(0x000971C2u) == 0x07u);
        CHECK(!b.patch_rom_data_u8(0x003FFFFFu, 0x00u, 0x07u)); // Out of bounds -> false
    }
    std::printf("All XMVSF core, HAL, M68k, Audio, Gamepad/2P, ButtonConfig, TrainingPro, SecretRoster, CustomColors, StageSelect, SF3 Parry, 3v3 MvC2, Native 3v3 HUD, PatchSystem, DebugToolkit, AirDash, Team Hyper, Machine Trace & Rollback tests passed!\n");
    return 0;
}
