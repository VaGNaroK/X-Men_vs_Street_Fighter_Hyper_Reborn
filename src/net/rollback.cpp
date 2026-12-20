#include "xmvsf/net/rollback.hpp"

#include "xmvsf/core/rom_manifest.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace xmvsf::net {

u16 pack_player_input(const hal::PlayerInput& p) noexcept {
    u16 b = 0;
    if (p.right) b |= input_bit::kRight;
    if (p.left)  b |= input_bit::kLeft;
    if (p.down)  b |= input_bit::kDown;
    if (p.up)    b |= input_bit::kUp;
    if (p.lp)    b |= input_bit::kLp;
    if (p.mp)    b |= input_bit::kMp;
    if (p.hp)    b |= input_bit::kHp;
    if (p.lk)    b |= input_bit::kLk;
    if (p.mk)    b |= input_bit::kMk;
    if (p.hk)    b |= input_bit::kHk;
    if (p.start)   b |= input_bit::kStart;
    if (p.coin)    b |= input_bit::kCoin;
    if (p.assist1) b |= input_bit::kAssist1;
    if (p.assist2) b |= input_bit::kAssist2;
    return b;
}

hal::PlayerInput unpack_player_input(u16 bits) noexcept {
    hal::PlayerInput p{};
    p.right   = (bits & input_bit::kRight)   != 0;
    p.left    = (bits & input_bit::kLeft)    != 0;
    p.down    = (bits & input_bit::kDown)    != 0;
    p.up      = (bits & input_bit::kUp)      != 0;
    p.lp      = (bits & input_bit::kLp)      != 0;
    p.mp      = (bits & input_bit::kMp)      != 0;
    p.hp      = (bits & input_bit::kHp)      != 0;
    p.lk      = (bits & input_bit::kLk)      != 0;
    p.mk      = (bits & input_bit::kMk)      != 0;
    p.hk      = (bits & input_bit::kHk)      != 0;
    p.start   = (bits & input_bit::kStart)   != 0;
    p.coin    = (bits & input_bit::kCoin)    != 0;
    p.assist1 = (bits & input_bit::kAssist1) != 0;
    p.assist2 = (bits & input_bit::kAssist2) != 0;
    return p;
}

FrameInput pack_frame_input(const hal::InputState& inp) noexcept {
    return FrameInput{pack_player_input(inp.p1), pack_player_input(inp.p2)};
}

void unpack_frame_input(FrameInput fi, hal::InputState& inp) noexcept {
    inp.p1 = unpack_player_input(fi.p1_bits);
    inp.p2 = unpack_player_input(fi.p2_bits);
}

u32 compute_full_state_crc32(const FullMachineState& state) noexcept {
    // Combine CRC-32 of every deterministic component cleanly (avoids padding-byte sensitivity)
    std::vector<u8> digest_buf;
    digest_buf.reserve(4096);

    auto append_raw = [&](const void* ptr, std::size_t n) {
        const auto* b = static_cast<const u8*>(ptr);
        digest_buf.insert(digest_buf.end(), b, b + n);
    };

    append_raw(&state.frame_number, sizeof(state.frame_number));
    append_raw(&state.has_audio, sizeof(state.has_audio));
    append_raw(&state.has_secret_roster, sizeof(state.has_secret_roster));
    append_raw(&state.has_parry, sizeof(state.has_parry));
    append_raw(&state.has_training, sizeof(state.has_training));
    append_raw(&state.has_mvc2_team, sizeof(state.has_mvc2_team));
    append_raw(&state.bus.checksum_crc32, sizeof(state.bus.checksum_crc32));
    append_raw(&state.eeprom.mem, sizeof(state.eeprom.mem));
    append_raw(&state.eeprom.state, sizeof(state.eeprom.state));
    append_raw(&state.eeprom.flags, sizeof(state.eeprom.flags));
    append_raw(&state.eeprom.cur_addr, sizeof(state.eeprom.cur_addr));
    append_raw(&state.eeprom.bits_remaining, sizeof(state.eeprom.bits_remaining));
    append_raw(&state.eeprom.shift_reg, sizeof(state.eeprom.shift_reg));

    append_raw(&state.cpu.d, sizeof(state.cpu.d));
    append_raw(&state.cpu.a, sizeof(state.cpu.a));
    append_raw(&state.cpu.usp, sizeof(state.cpu.usp));
    append_raw(&state.cpu.ssp, sizeof(state.cpu.ssp));
    append_raw(&state.cpu.pc, sizeof(state.cpu.pc));
    append_raw(&state.cpu.sr, sizeof(state.cpu.sr));
    append_raw(&state.cpu.pending_irq_mask, sizeof(state.cpu.pending_irq_mask));
    append_raw(&state.cpu.mvc2_assist_shield_mask, sizeof(state.cpu.mvc2_assist_shield_mask));
    append_raw(&state.cpu.mvc2_team_hyper_p2_mask, sizeof(state.cpu.mvc2_team_hyper_p2_mask));
    append_raw(&state.cpu.mvc2_in_p2_hook, sizeof(state.cpu.mvc2_in_p2_hook));
    append_raw(&state.cpu.stopped, sizeof(state.cpu.stopped));
    append_raw(&state.cpu.cycles, sizeof(state.cpu.cycles));

    if (state.has_audio) {
        append_raw(&state.audio.a, 16); // a..l2
        append_raw(&state.audio.ix, sizeof(state.audio.ix));
        append_raw(&state.audio.iy, sizeof(state.audio.iy));
        append_raw(&state.audio.sp, sizeof(state.audio.sp));
        append_raw(&state.audio.pc, sizeof(state.audio.pc));
        append_raw(&state.audio.i_reg, sizeof(state.audio.i_reg));
        append_raw(&state.audio.r_reg, sizeof(state.audio.r_reg));
        append_raw(&state.audio.im, sizeof(state.audio.im));
        append_raw(&state.audio.flags, sizeof(state.audio.flags));
        append_raw(&state.audio.z80_cycles, sizeof(state.audio.z80_cycles));
        append_raw(&state.audio.rom_bank, sizeof(state.audio.rom_bank));
        append_raw(&state.audio.sample_accum, sizeof(state.audio.sample_accum));
        const u32 zram_crc = core::compute_crc32(state.audio.z80_ram);
        append_raw(&zram_crc, sizeof(zram_crc));
        append_raw(&state.audio.dsp.voices, sizeof(state.audio.dsp.voices));
        append_raw(&state.audio.dsp.data_latch, sizeof(state.audio.dsp.data_latch));
        const u32 echo_crc = core::compute_crc32(std::span<const u8>(
            reinterpret_cast<const u8*>(state.audio.dsp.echo_buf.data()),
            state.audio.dsp.echo_buf.size() * sizeof(i16)));
        append_raw(&echo_crc, sizeof(echo_crc));
        append_raw(&state.audio.dsp.echo_end_pos, sizeof(state.audio.dsp.echo_end_pos));
        append_raw(&state.audio.dsp.echo_feedback, sizeof(state.audio.dsp.echo_feedback));
        append_raw(&state.audio.dsp.echo_pos, sizeof(state.audio.dsp.echo_pos));
        append_raw(&state.audio.dsp.echo_last, sizeof(state.audio.dsp.echo_last));
    }

    if (state.has_secret_roster) {
        append_raw(&state.secret_roster.hover_slot, sizeof(state.secret_roster.hover_slot));
        append_raw(&state.secret_roster.lock_flash_slot, sizeof(state.secret_roster.lock_flash_slot));
        append_raw(&state.secret_roster.team_shadow, sizeof(state.secret_roster.team_shadow));
        append_raw(&state.secret_roster.prev_left, sizeof(state.secret_roster.prev_left));
        append_raw(&state.secret_roster.prev_right, sizeof(state.secret_roster.prev_right));
        append_raw(&state.secret_roster.prev_down, sizeof(state.secret_roster.prev_down));
        append_raw(&state.secret_roster.prev_picking_first, sizeof(state.secret_roster.prev_picking_first));
        append_raw(&state.secret_roster.prev_hp, sizeof(state.secret_roster.prev_hp));
        append_raw(&state.secret_roster.prev_x, sizeof(state.secret_roster.prev_x));
        append_raw(&state.secret_roster.anim_frame, sizeof(state.secret_roster.anim_frame));
        append_raw(&state.secret_roster.battle_ticks, sizeof(state.secret_roster.battle_ticks));
        append_raw(&state.secret_roster.in_char_select, sizeof(state.secret_roster.in_char_select));
        append_raw(&state.secret_roster.on_akuma_mask, sizeof(state.secret_roster.on_akuma_mask));
        append_raw(&state.secret_roster.dup_warn_timer, sizeof(state.secret_roster.dup_warn_timer));
    }

    if (state.has_parry) {
        append_raw(&state.parry.window_frames, sizeof(state.parry.window_frames));
        append_raw(&state.parry.window_type, sizeof(state.parry.window_type));
        append_raw(&state.parry.cooldown_frames, sizeof(state.parry.cooldown_frames));
        append_raw(&state.parry.armed_slot, sizeof(state.parry.armed_slot));
        append_raw(&state.parry.prev_forward, sizeof(state.parry.prev_forward));
        append_raw(&state.parry.prev_down, sizeof(state.parry.prev_down));
        append_raw(&state.parry.pre_hp, sizeof(state.parry.pre_hp));
        append_raw(&state.parry.pre_red_hp, sizeof(state.parry.pre_red_hp));
        append_raw(&state.parry.pre_guard_cnt, sizeof(state.parry.pre_guard_cnt));
        append_raw(&state.parry.flash_timer, sizeof(state.parry.flash_timer));
        append_raw(&state.parry.release_timer, sizeof(state.parry.release_timer));
        append_raw(&state.parry.chain_count, sizeof(state.parry.chain_count));
        append_raw(&state.parry.chain_timer, sizeof(state.parry.chain_timer));
        append_raw(&state.parry.last_parry_kind, sizeof(state.parry.last_parry_kind));
        append_raw(&state.parry.spark_x, sizeof(state.parry.spark_x));
        append_raw(&state.parry.spark_y, sizeof(state.parry.spark_y));
        append_raw(&state.parry.parry_spr_ptr, sizeof(state.parry.parry_spr_ptr));
        append_raw(&state.parry.last_triggered_mask, sizeof(state.parry.last_triggered_mask));
        append_raw(&state.parry.total_parries, sizeof(state.parry.total_parries));
    }

    if (state.has_training) {
        append_raw(&state.training.pre_hp, sizeof(state.training.pre_hp));
        append_raw(&state.training.idle_frames, sizeof(state.training.idle_frames));
        append_raw(&state.training.p2_combo_dmg, sizeof(state.training.p2_combo_dmg));
        append_raw(&state.training.p2_last_combo_dmg, sizeof(state.training.p2_last_combo_dmg));
        append_raw(&state.training.p2_last_hit_dmg, sizeof(state.training.p2_last_hit_dmg));
        append_raw(&state.training.dmg_display_timer, sizeof(state.training.dmg_display_timer));
        append_raw(&state.training.in_battle, sizeof(state.training.in_battle));
    }

    if (state.has_mvc2_team) {
        for (const auto& tm : state.mvc2_team.teams) {
            for (const auto& m : tm.members) {
                append_raw(&m.char_id, sizeof(m.char_id));
                append_raw(&m.alt_color, sizeof(m.alt_color));
                append_raw(&m.is_shadow, sizeof(m.is_shadow));
                append_raw(&m.role, sizeof(m.role));
                append_raw(&m.assist_move_id, sizeof(m.assist_move_id));
                append_raw(&m.green_hp, sizeof(m.green_hp));
                append_raw(&m.red_hp, sizeof(m.red_hp));
                append_raw(&m.assist_cooldown, sizeof(m.assist_cooldown));
                append_raw(&m.red_regen_tick, sizeof(m.red_regen_tick));
                append_raw(&m.initialized, sizeof(m.initialized));
            }
            append_raw(&tm.slot_member, sizeof(tm.slot_member));
            append_raw(&tm.point_index, sizeof(tm.point_index));
            append_raw(&tm.active_assist_index, sizeof(tm.active_assist_index));
            append_raw(&tm.pick3_stage, sizeof(tm.pick3_stage));
            append_raw(&tm.prev_picking_first, sizeof(tm.prev_picking_first));
            append_raw(&tm.dup_warn_timer, sizeof(tm.dup_warn_timer));
            append_raw(&tm.promo_timer, sizeof(tm.promo_timer));
            append_raw(&tm.prev_point_220, sizeof(tm.prev_point_220));
            append_raw(&tm.assist_hold_frames, sizeof(tm.assist_hold_frames));
            append_raw(&tm.assist_consumed, sizeof(tm.assist_consumed));
            append_raw(&tm.prev_assist_chord, sizeof(tm.prev_assist_chord));
            append_raw(&tm.tag_pulse_frames, sizeof(tm.tag_pulse_frames));
            append_raw(&tm.macro_3p_frames, sizeof(tm.macro_3p_frames));
            append_raw(&tm.macro_3k_frames, sizeof(tm.macro_3k_frames));
            append_raw(&tm.assist_timer, sizeof(tm.assist_timer));
            append_raw(&tm.assist_prev_hp, sizeof(tm.assist_prev_hp));
            append_raw(&tm.assist_was_hit, sizeof(tm.assist_was_hit));
            append_raw(&tm.assist_dir, sizeof(tm.assist_dir));
            append_raw(&tm.team_hyper_active, sizeof(tm.team_hyper_active));
            append_raw(&tm.team_hyper_flash_timer, sizeof(tm.team_hyper_flash_timer));
            append_raw(&tm.team_hyper_participants, sizeof(tm.team_hyper_participants));
            append_raw(&tm.team_hyper_p2_active, sizeof(tm.team_hyper_p2_active));
            append_raw(&tm.team_hyper_hit_count, sizeof(tm.team_hyper_hit_count));
            append_raw(&tm.team_hyper_prev_opp_hp, sizeof(tm.team_hyper_prev_opp_hp));
            append_raw(&tm.team_hyper_prev_chord, sizeof(tm.team_hyper_prev_chord));
            append_raw(&tm.team_hyper_exit_timer, sizeof(tm.team_hyper_exit_timer));
            append_raw(&tm.team_hyper_partner_frames, sizeof(tm.team_hyper_partner_frames));
            append_raw(&tm.team_hyper_p2_attack_frames, sizeof(tm.team_hyper_p2_attack_frames));
            append_raw(&tm.team_hyper_point_frames, sizeof(tm.team_hyper_point_frames));
            append_raw(&tm.orphan_partner_frames, sizeof(tm.orphan_partner_frames));
            append_raw(&tm.team_hyper_chord_buf, sizeof(tm.team_hyper_chord_buf));
        }
        append_raw(&state.mvc2_team.in_char_select, sizeof(state.mvc2_team.in_char_select));
        append_raw(&state.mvc2_team.in_battle, sizeof(state.mvc2_team.in_battle));
        append_raw(&state.mvc2_team.battle_initialized, sizeof(state.mvc2_team.battle_initialized));
    }

    if (state.has_patches) {
        append_raw(&state.has_patches, sizeof(state.has_patches));
        append_raw(&state.patches.applied_once, sizeof(state.patches.applied_once));
    }

    if (state.has_air_dash) {
        append_raw(&state.has_air_dash, sizeof(state.has_air_dash));
        append_raw(&state.air_dash.mode, sizeof(state.air_dash.mode));
        for (const auto& p : state.air_dash.players) {
            append_raw(&p.used, sizeof(p.used));
            append_raw(&p.active_frames, sizeof(p.active_frames));
            append_raw(&p.elapsed, sizeof(p.elapsed));
            append_raw(&p.dir_x, sizeof(p.dir_x));
            append_raw(&p.dir_y, sizeof(p.dir_y));
            append_raw(&p.last_tap_dir, sizeof(p.last_tap_dir));
            append_raw(&p.last_tap_dy, sizeof(p.last_tap_dy));
            append_raw(&p.tap_timer, sizeof(p.tap_timer));
            append_raw(&p.prev_dir_x, sizeof(p.prev_dir_x));
            append_raw(&p.prev_dir_y, sizeof(p.prev_dir_y));
            append_raw(&p.prev_3p, sizeof(p.prev_3p));
            append_raw(&p.prev_atk_mask, sizeof(p.prev_atk_mask));
            append_raw(&p.saved_acc_y, sizeof(p.saved_acc_y));
            append_raw(&p.vfx_timer, sizeof(p.vfx_timer));
            append_raw(&p.vfx_x, sizeof(p.vfx_x));
            append_raw(&p.vfx_y, sizeof(p.vfx_y));
            append_raw(&p.vfx_dir_x, sizeof(p.vfx_dir_x));
            append_raw(&p.vfx_dir_y, sizeof(p.vfx_dir_y));
        }
    }

    if (state.has_roll) {
        append_raw(&state.has_roll, sizeof(state.has_roll));
        append_raw(&state.roll.mode, sizeof(state.roll.mode));
        for (const auto& p : state.roll.players) {
            append_raw(&p.active, sizeof(p.active));
            append_raw(&p.frame, sizeof(p.frame));
            append_raw(&p.dir_x, sizeof(p.dir_x));
            append_raw(&p.is_forward, sizeof(p.is_forward));
            append_raw(&p.is_guard_cancel, sizeof(p.is_guard_cancel));
            append_raw(&p.cooldown, sizeof(p.cooldown));
            append_raw(&p.prev_lp, sizeof(p.prev_lp));
            append_raw(&p.prev_mp, sizeof(p.prev_mp));
            append_raw(&p.lp_recent, sizeof(p.lp_recent));
            append_raw(&p.mp_recent, sizeof(p.mp_recent));
            append_raw(&p.swallow_lp_mp, sizeof(p.swallow_lp_mp));
            append_raw(&p.roll_kf_count, sizeof(p.roll_kf_count));
            append_raw(&p.crouch_kf_count, sizeof(p.crouch_kf_count));
            append_raw(&p.roll_seq_addr, sizeof(p.roll_seq_addr));
            append_raw(&p.crouch_seq_addr, sizeof(p.crouch_seq_addr));
            append_raw(&p.recover_seq_addr, sizeof(p.recover_seq_addr));
            append_raw(&p.box_table_addr, sizeof(p.box_table_addr));
            append_raw(&p.saved_sprite_ptr, sizeof(p.saved_sprite_ptr));
            append_raw(&p.saved_anim_timer, sizeof(p.saved_anim_timer));
            append_raw(&p.saved_hurt_74, sizeof(p.saved_hurt_74));
            append_raw(&p.saved_hurt_78, sizeof(p.saved_hurt_78));
            append_raw(&p.vfx_timer, sizeof(p.vfx_timer));
            append_raw(&p.vfx_guard, sizeof(p.vfx_guard));
            append_raw(&p.vfx_x, sizeof(p.vfx_x));
            append_raw(&p.vfx_y, sizeof(p.vfx_y));
            append_raw(&p.vfx_dir_x, sizeof(p.vfx_dir_x));
        }
    }

    if (state.has_combo_breaker) {
        append_raw(&state.has_combo_breaker, sizeof(state.has_combo_breaker));
        append_raw(&state.combo_breaker.mode, sizeof(state.combo_breaker.mode));
        for (const auto& d : state.combo_breaker.defenders) {
            append_raw(&d.active, sizeof(d.active));
            append_raw(&d.frame, sizeof(d.frame));
            append_raw(&d.in_air, sizeof(d.in_air));
            append_raw(&d.facing_dir, sizeof(d.facing_dir));
            append_raw(&d.cooldown, sizeof(d.cooldown));
            append_raw(&d.prev_mp, sizeof(d.prev_mp));
            append_raw(&d.prev_mk, sizeof(d.prev_mk));
            append_raw(&d.mp_recent, sizeof(d.mp_recent));
            append_raw(&d.mk_recent, sizeof(d.mk_recent));
            append_raw(&d.swallow_mp_mk, sizeof(d.swallow_mp_mk));
            append_raw(&d.guard_kf_count, sizeof(d.guard_kf_count));
            append_raw(&d.push_kf_count, sizeof(d.push_kf_count));
            append_raw(&d.guard_seq_addr, sizeof(d.guard_seq_addr));
            append_raw(&d.push_seq_addr, sizeof(d.push_seq_addr));
            append_raw(&d.saved_acc_y, sizeof(d.saved_acc_y));
            append_raw(&d.vfx_timer, sizeof(d.vfx_timer));
        }
        for (const auto& l : state.combo_breaker.launches) {
            append_raw(&l.phase, sizeof(l.phase));
            append_raw(&l.timer, sizeof(l.timer));
            append_raw(&l.dir_x, sizeof(l.dir_x));
            append_raw(&l.vel_y_fp8, sizeof(l.vel_y_fp8));
            append_raw(&l.prev_x, sizeof(l.prev_x));
            append_raw(&l.ground_y, sizeof(l.ground_y));
            append_raw(&l.fly_kf_count, sizeof(l.fly_kf_count));
            append_raw(&l.fall_kf_count, sizeof(l.fall_kf_count));
            append_raw(&l.down_kf_count, sizeof(l.down_kf_count));
            append_raw(&l.fly_seq_addr, sizeof(l.fly_seq_addr));
            append_raw(&l.fall_seq_addr, sizeof(l.fall_seq_addr));
            append_raw(&l.down_seq_addr, sizeof(l.down_seq_addr));
            append_raw(&l.wall_vfx_timer, sizeof(l.wall_vfx_timer));
            append_raw(&l.wall_vfx_x, sizeof(l.wall_vfx_x));
            append_raw(&l.wall_vfx_y, sizeof(l.wall_vfx_y));
        }
    }

    if (state.has_custom_palette) {
        append_raw(&state.has_custom_palette, sizeof(state.has_custom_palette));
        append_raw(&state.custom_palette.team_char_color, sizeof(state.custom_palette.team_char_color));
        append_raw(&state.custom_palette.preview_color, sizeof(state.custom_palette.preview_color));
        append_raw(&state.custom_palette.preview_active, sizeof(state.custom_palette.preview_active));
        append_raw(&state.custom_palette.prev_hover_char, sizeof(state.custom_palette.prev_hover_char));
        append_raw(&state.custom_palette.prev_assist1, sizeof(state.custom_palette.prev_assist1));
        append_raw(&state.custom_palette.prev_assist2, sizeof(state.custom_palette.prev_assist2));
        append_raw(&state.custom_palette.prev_picking_first, sizeof(state.custom_palette.prev_picking_first));
        append_raw(&state.custom_palette.prev_state_word, sizeof(state.custom_palette.prev_state_word));
        append_raw(&state.custom_palette.in_char_select, sizeof(state.custom_palette.in_char_select));
    }

    return core::compute_crc32(digest_buf);
}

FullMachineState capture_full_state(
    u64 frame_number,
    const hal::MemoryBus& bus,
    const m68k::HybridRunner& runner,
    const audio::AudioSystem* audio_sys,
    const hal::SecretRoster* secret_roster,
    const hal::ParrySystem* parry_sys,
    const hal::TrainingSystem* training_sys,
    const hal::Mvc2TeamSystem* mvc2_team,
    const hal::PatchSystem* patch_sys,
    const hal::AirDashSystem* air_dash_sys,
    const hal::RollSystem* roll_sys,
    const hal::ComboBreakerSystem* combo_breaker_sys,
    const hal::CustomPaletteSystem* custom_palette_sys) noexcept {
    FullMachineState s{};
    s.frame_number = frame_number;
    s.bus = bus.capture_state(frame_number);
    s.eeprom = bus.eeprom().capture();
    s.cpu = runner.capture_cpu();
    if (audio_sys && audio_sys->is_initialized()) {
        s.has_audio = 1u;
        s.audio = audio_sys->capture();
    }
    if (secret_roster) {
        s.has_secret_roster = 1u;
        s.secret_roster = secret_roster->capture();
    }
    if (parry_sys) {
        s.has_parry = 1u;
        s.parry = parry_sys->capture();
    }
    if (training_sys) {
        s.has_training = 1u;
        s.training = training_sys->capture();
    }
    if (mvc2_team) {
        s.has_mvc2_team = 1u;
        s.mvc2_team = mvc2_team->capture();
    }
    if (patch_sys && patch_sys->any_active()) {
        s.has_patches = 1u;
        s.patches = patch_sys->capture();
    }
    if (air_dash_sys && air_dash_sys->enabled()) {
        s.has_air_dash = 1u;
        s.air_dash = air_dash_sys->capture();
    }
    if (roll_sys && roll_sys->enabled()) {
        s.has_roll = 1u;
        s.roll = roll_sys->capture();
    }
    if (combo_breaker_sys && combo_breaker_sys->enabled()) {
        s.has_combo_breaker = 1u;
        s.combo_breaker = combo_breaker_sys->capture();
    }
    if (custom_palette_sys && custom_palette_sys->is_enabled()) {
        s.has_custom_palette = 1u;
        s.custom_palette = custom_palette_sys->capture();
    }
    s.checksum_crc32 = compute_full_state_crc32(s);
    return s;
}

bool restore_full_state(
    const FullMachineState& state,
    hal::MemoryBus& bus,
    m68k::HybridRunner& runner,
    audio::AudioSystem* audio_sys,
    hal::SecretRoster* secret_roster,
    hal::ParrySystem* parry_sys,
    hal::TrainingSystem* training_sys,
    hal::Mvc2TeamSystem* mvc2_team,
    hal::PatchSystem* patch_sys,
    hal::AirDashSystem* air_dash_sys,
    hal::RollSystem* roll_sys,
    hal::ComboBreakerSystem* combo_breaker_sys,
    hal::CustomPaletteSystem* custom_palette_sys) noexcept {
    if (state.magic != 0x58565242u || state.version != 1u) {
        return false;
    }
    if (compute_full_state_crc32(state) != state.checksum_crc32) {
        return false;
    }
    if (!bus.restore_state(state.bus)) {
        return false;
    }
    bus.eeprom().restore(state.eeprom);
    bus.input().eeprom_do = bus.eeprom().read_do();
    runner.restore_cpu(state.cpu);
    if (state.has_audio && audio_sys && audio_sys->is_initialized()) {
        audio_sys->restore(state.audio);
    }
    if (state.has_secret_roster && secret_roster) {
        secret_roster->restore(state.secret_roster);
    }
    if (state.has_parry && parry_sys) {
        parry_sys->restore(state.parry);
    }
    if (state.has_training && training_sys) {
        training_sys->restore(state.training);
    }
    if (state.has_mvc2_team && mvc2_team) {
        mvc2_team->restore(state.mvc2_team);
    }
    if (patch_sys) {
        if (state.has_patches) {
            patch_sys->restore(state.patches);
        } else {
            patch_sys->reset_runtime_state();
        }
    }
    if (air_dash_sys) {
        if (state.has_air_dash) {
            air_dash_sys->restore(state.air_dash);
        } else {
            air_dash_sys->reset();
        }
    }
    if (roll_sys) {
        if (state.has_roll) {
            roll_sys->restore(state.roll);
        } else {
            roll_sys->reset();
        }
    }
    if (combo_breaker_sys) {
        if (state.has_combo_breaker) {
            combo_breaker_sys->restore(state.combo_breaker);
        } else {
            combo_breaker_sys->reset();
        }
    }
    if (custom_palette_sys) {
        if (state.has_custom_palette) {
            custom_palette_sys->restore(state.custom_palette);
        } else {
            custom_palette_sys->reset();
        }
    }
    return true;
}

RollbackManager::RollbackManager(std::size_t max_rollback_frames)
    : ring_(std::max<std::size_t>(2u, max_rollback_frames + 1u)) {}

void RollbackManager::reset() noexcept {
    for (auto& s : ring_) {
        s.valid = false;
        s.frame = 0;
        s.remote_confirmed = false;
    }
    current_frame_ = 0;
    last_confirmed_p2_ = 0;
    stats_ = RollbackStats{};
}

void RollbackManager::advance_local_frame(
    u16 local_p1_bits,
    const StepCallback& step_cb,
    const SaveCallback& save_cb) {
    Slot& slot = slot_for(current_frame_);

    // Preserve confirmed remote input if packet arrived ahead of time
    const bool already_confirmed = (slot.valid && slot.frame == current_frame_ && slot.remote_confirmed);
    const u16 p2_bits = already_confirmed ? slot.input.p2_bits : last_confirmed_p2_;

    const auto t0 = std::chrono::steady_clock::now();
    slot.state_before = save_cb(current_frame_);
    const auto t1 = std::chrono::steady_clock::now();
    stats_.last_save_us = std::chrono::duration<double, std::micro>(t1 - t0).count();

    slot.valid = true;
    slot.frame = current_frame_;
    slot.input = FrameInput{local_p1_bits, p2_bits};
    slot.remote_confirmed = already_confirmed;

    step_cb(slot.input, false);
    current_frame_++;
    stats_.frames_advanced++;
}

bool RollbackManager::receive_remote_input(
    u64 remote_frame,
    u16 confirmed_p2_bits,
    const StepCallback& step_cb,
    const SaveCallback& save_cb,
    const LoadCallback& load_cb) {
    last_confirmed_p2_ = confirmed_p2_bits;

    // Future frame packet: store it so advance_local_frame uses it directly without prediction
    if (remote_frame >= current_frame_) {
        if (remote_frame - current_frame_ < ring_.size()) {
            Slot& s = slot_for(remote_frame);
            s.valid = true;
            s.frame = remote_frame;
            s.input.p2_bits = confirmed_p2_bits;
            s.remote_confirmed = true;
        }
        return false;
    }

    // Past frame outside ring buffer cannot be rolled back
    const u64 depth = current_frame_ - remote_frame;
    if (depth >= ring_.size()) {
        return false;
    }

    Slot& target = slot_for(remote_frame);
    if (!target.valid || target.frame != remote_frame) {
        return false;
    }

    target.remote_confirmed = true;
    if (target.input.p2_bits == confirmed_p2_bits) {
        // Prediction was exact — zero rollback needed!
        return false;
    }

    // MISPREDICTION DETECTED -> Execute GGPO Rollback + Silent Resimulation!
    const auto t0 = std::chrono::steady_clock::now();

    if (!load_cb(target.state_before)) {
        return false;
    }
    target.input.p2_bits = confirmed_p2_bits;

    for (u64 f = remote_frame; f < current_frame_; ++f) {
        Slot& s = slot_for(f);
        if (f > remote_frame) {
            // Re-snapshot intermediate states along the corrected timeline
            s.state_before = save_cb(f);
            if (!s.remote_confirmed) {
                s.input.p2_bits = confirmed_p2_bits;
            }
        }
        step_cb(s.input, true);
    }

    const auto t1 = std::chrono::steady_clock::now();
    stats_.rollbacks_triggered++;
    stats_.total_resim_frames += depth;
    if (depth > stats_.max_rollback_depth) {
        stats_.max_rollback_depth = depth;
    }
    stats_.last_rollback_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return true;
}

} // namespace xmvsf::net
