#include "xmvsf/debug/flight_recorder.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>

#include "xmvsf/hal/memory_bus.hpp"

namespace xmvsf::debug {

namespace {

constexpr std::array<u32, 2> kAddrPointBase   = {0x00FF4000u, 0x00FF4400u};
constexpr u32 kAddrGameMode    = 0x00FF5104u; // -$2EFC(A5): 0x00=Title, 0x04=CharSelect, 0x08=Battle (verified 961004)
constexpr u32 kAddrRoundState  = 0x00FF5000u;
constexpr u32 kAddrSuperFreeze = 0x00FF500Au;
constexpr u32 kAddrInGame      = 0x00FF5100u;
constexpr u32 kAddrMatchTimer  = 0x00FF5108u;

constexpr u32 kOffActive       = 0x0000u;
constexpr u32 kOffHurtState    = 0x0006u;
constexpr u32 kOffPosX         = 0x000Cu;
constexpr u32 kOffPosY         = 0x0010u;
constexpr u32 kOffAnimPtr      = 0x0034u;
constexpr u32 kOffCharId2      = 0x0052u;
constexpr u32 kOffActionState  = 0x00A0u;
constexpr u32 kOffAirState     = 0x00A4u;
constexpr u32 kOffSpecialId    = 0x00A6u;
constexpr u32 kOffHitSubtype   = 0x00D5u;
constexpr u32 kOffTechFlag     = 0x0134u;
constexpr u32 kOffFighterHp    = 0x0210u;
constexpr u32 kOffSuperLevel   = 0x0214u;
constexpr u32 kOffHyperFlag    = 0x0257u;
constexpr u32 kOffTagCooldown  = 0x025Au;

[[nodiscard]] const char* char_name_for(u16 cid2) noexcept {
    switch (cid2) {
        case 0x00u: return "Wolverine";
        case 0x02u: return "Cyclops";
        case 0x04u: return "Storm";
        case 0x06u: return "Rogue";
        case 0x08u: return "Gambit";
        case 0x0Au: return "Sabretooth";
        case 0x0Cu: return "Juggernaut";
        case 0x0Eu: return "Magneto";
        case 0x10u: return "Apocalypse";
        case 0x12u: return "Ryu";
        case 0x14u: return "Ken";
        case 0x16u: return "Chun-Li";
        case 0x18u: return "Dhalsim";
        case 0x1Au: return "Zangief";
        case 0x1Cu: return "M.Bison";
        case 0x1Eu: return "Akuma";
        case 0x20u: return "Charlie";
        case 0x22u: return "Cammy";
        case 0x24u: return "ZeroChun";
        default:    return "Unknown";
    }
}

[[nodiscard]] const char* game_mode_name(u16 mode) noexcept {
    switch (mode) {
        case 0x0000u: return "Boot/Title";
        case 0x0002u: return "Attract/Demo";
        case 0x0004u: return "CharSelect";
        case 0x0006u: return "VsScreen";
        case 0x0008u: return "Battle";
        case 0x000Au: return "Victory/Continue";
        default:      return "Other";
    }
}

[[nodiscard]] const char* hurt_state_name(u16 hurt) noexcept {
    switch (hurt) {
        case 0x0000u: return "Normal";
        case 0x0004u: return "Block";
        case 0x0006u: return "Hit";
        case 0x0008u: return "Thrown/Grab";
        default:      return "HurtOther";
    }
}

[[nodiscard]] u16 pack_player_input(const hal::PlayerInput& inp) noexcept {
    u16 m = 0u;
    if (inp.up)      m |= (1u << 0);
    if (inp.down)    m |= (1u << 1);
    if (inp.left)    m |= (1u << 2);
    if (inp.right)   m |= (1u << 3);
    if (inp.lp)      m |= (1u << 4);
    if (inp.mp)      m |= (1u << 5);
    if (inp.hp)      m |= (1u << 6);
    if (inp.lk)      m |= (1u << 7);
    if (inp.mk)      m |= (1u << 8);
    if (inp.hk)      m |= (1u << 9);
    if (inp.assist1) m |= (1u << 10);
    if (inp.assist2) m |= (1u << 11);
    if (inp.start)   m |= (1u << 12);
    if (inp.coin)    m |= (1u << 13);
    return m;
}

[[nodiscard]] std::string format_input_mask(u16 m) {
    if (m == 0u) return "NEUTRAL";
    std::string out;
    auto add = [&](const char* tok) {
        if (!out.empty()) out.push_back('+');
        out += tok;
    };
    if (m & (1u << 0))  add("U");
    if (m & (1u << 1))  add("D");
    if (m & (1u << 2))  add("L");
    if (m & (1u << 3))  add("R");
    if (m & (1u << 4))  add("LP");
    if (m & (1u << 5))  add("MP");
    if (m & (1u << 6))  add("HP");
    if (m & (1u << 7))  add("LK");
    if (m & (1u << 8))  add("MK");
    if (m & (1u << 9))  add("HK");
    if (m & (1u << 10)) add("LB");
    if (m & (1u << 11)) add("LT");
    if (m & (1u << 12)) add("START");
    if (m & (1u << 13)) add("COIN");
    return out;
}

[[nodiscard]] std::string format_fighter_dump(int p, const hal::MemoryBus& bus) {
    const u32 base = kAddrPointBase[static_cast<std::size_t>(p)];
    const u16 cid  = bus.read16(base + kOffCharId2);
    char buf[256];
    std::snprintf(
        buf,
        sizeof(buf),
        "P%d(%s/0x%02X act=%u hp=%u lv=%u pos=(%d,%d) $06=0x%04X $A0=0x%02X $A4=0x%02X $A6=0x%02X $D5=0x%02X $257=%u $25A=%u anim=0x%06X)",
        p + 1,
        char_name_for(cid),
        static_cast<unsigned>(cid),
        static_cast<unsigned>(bus.read8(base + kOffActive)),
        static_cast<unsigned>(bus.read16(base + kOffFighterHp)),
        static_cast<unsigned>(bus.read8(base + kOffSuperLevel)),
        static_cast<int>(static_cast<i16>(bus.read16(base + kOffPosX))),
        static_cast<int>(static_cast<i16>(bus.read16(base + kOffPosY))),
        static_cast<unsigned>(bus.read16(base + kOffHurtState)),
        static_cast<unsigned>(bus.read8(base + kOffActionState)),
        static_cast<unsigned>(bus.read8(base + kOffAirState)),
        static_cast<unsigned>(bus.read8(base + kOffSpecialId)),
        static_cast<unsigned>(bus.read8(base + kOffHitSubtype)),
        static_cast<unsigned>(bus.read8(base + kOffHyperFlag)),
        static_cast<unsigned>(bus.read8(base + kOffTagCooldown)),
        static_cast<unsigned>(bus.read32(base + kOffAnimPtr) & 0x00FFFFFFu));
    return std::string(buf);
}

} // namespace

void GameplayFlightRecorder::configure(const std::filesystem::path& output_path, std::string session_header) {
    output_path_ = output_path;
    session_header_ = std::move(session_header);
    enabled_ = !output_path_.empty();
    reset();
    if (enabled_) {
        push_line("[F000000] [SESSION] Flight recorder started");
        flush();
    }
}

void GameplayFlightRecorder::reset() {
    ring_.clear();
    last_frame_ = 0u;
    last_flush_frame_ = 0u;
    total_events_ = 0u;
    dirty_ = false;
    prev_game_mode_ = 0xFFFFu;
    prev_round_state_ = 0xFFu;
    prev_super_freeze_ = 0u;
    super_freeze_run_ = 0u;
    super_freeze_reported_ = false;
    prev_input_mask_ = {0u, 0u};
    prev_fighters_ = {};
    prev_hal_ = {};
    frozen_fight_frames_ = 0u;
    softlock_reported_ = false;
    obj_corrupt_reported_ = false;
    prev_timer_val_ = 0xFFFFu;
    stall_count_ = 0u;
    freeze_count_ = 0u;
    last_snapshot_line_.clear();
}

void GameplayFlightRecorder::push_line(std::string line) {
    if (ring_.size() >= kMaxRingEntries) {
        ring_.pop_front();
    }
    ring_.push_back(std::move(line));
    ++total_events_;
    dirty_ = true;
}

void GameplayFlightRecorder::record_note(u64 frame, const char* tag, const std::string& message) {
    if (!enabled_) return;
    char prefix[48];
    std::snprintf(prefix, sizeof(prefix), "[F%06llu] [%s] ",
                  static_cast<unsigned long long>(frame), tag ? tag : "NOTE");
    push_line(std::string(prefix) + message);
}

void GameplayFlightRecorder::snapshot_fighters_to_ring(
    u64 frame, const hal::MemoryBus& bus, u32 m68k_pc, const char* reason) {
    char head[160];
    std::snprintf(
        head,
        sizeof(head),
        "[F%06llu] [SNAPSHOT] reason=%s PC=0x%06X mode=0x%04X round=0x%02X sf=%u timer=%u",
        static_cast<unsigned long long>(frame),
        reason,
        static_cast<unsigned>(m68k_pc & 0x00FFFFFFu),
        static_cast<unsigned>(bus.read16(kAddrGameMode)),
        static_cast<unsigned>(bus.read8(kAddrRoundState)),
        static_cast<unsigned>(bus.read8(kAddrSuperFreeze)),
        static_cast<unsigned>(bus.read16(kAddrMatchTimer)));
    push_line(std::string(head));
    push_line("    " + format_fighter_dump(0, bus));
    push_line("    " + format_fighter_dump(1, bus));
}

void GameplayFlightRecorder::record_frame(
    u64 frame,
    const hal::MemoryBus& bus,
    u32 m68k_pc,
    double frame_ms,
    const HalFrameEvents& hal_events) {
    if (!enabled_) return;
    last_frame_ = frame;
    bool urgent_flush = false;

    const u16 game_mode    = bus.read16(kAddrGameMode);
    const u8  round_state  = bus.read8(kAddrRoundState);
    const u8  super_freeze = bus.read8(kAddrSuperFreeze);
    const bool in_game     = (bus.read8(kAddrInGame) == 1u);
    const bool live_fight  = in_game && (game_mode == 0x0008u) && (round_state == 0x08u);

    // 1. Frame-time stall detection (CPU hang / video hiccup / loop stall)
    if (frame_ms >= kStallThresholdMs) {
        ++stall_count_;
        char buf[160];
        std::snprintf(
            buf,
            sizeof(buf),
            "[F%06llu] [STALL] frame_ms=%.1f PC=0x%06X mode=0x%04X round=0x%02X sf=%u",
            static_cast<unsigned long long>(frame),
            frame_ms,
            static_cast<unsigned>(m68k_pc & 0x00FFFFFFu),
            static_cast<unsigned>(game_mode),
            static_cast<unsigned>(round_state),
            static_cast<unsigned>(super_freeze));
        push_line(std::string(buf));
        snapshot_fighters_to_ring(frame, bus, m68k_pc, "FRAME_STALL");
        urgent_flush = true;
    }

    // 2. Game mode / Round state transitions
    if (game_mode != prev_game_mode_ || round_state != prev_round_state_) {
        char buf[180];
        std::snprintf(
            buf,
            sizeof(buf),
            "[F%06llu] [MODE] %s(0x%04X) round=0x%02X team=%s P1=%s vs P2=%s",
            static_cast<unsigned long long>(frame),
            game_mode_name(game_mode),
            static_cast<unsigned>(game_mode),
            static_cast<unsigned>(round_state),
            hal_events.team_mode_3v3 ? "3v3" : "2v2",
            char_name_for(bus.read16(kAddrPointBase[0] + kOffCharId2)),
            char_name_for(bus.read16(kAddrPointBase[1] + kOffCharId2)));
        push_line(std::string(buf));
        prev_game_mode_ = game_mode;
        prev_round_state_ = round_state;
        frozen_fight_frames_ = 0u;
        softlock_reported_ = false;
        obj_corrupt_reported_ = false;
    }

    // 3. Super Freeze start / end / stuck detection
    if (super_freeze != prev_super_freeze_) {
        char buf[140];
        std::snprintf(
            buf,
            sizeof(buf),
            "[F%06llu] [SUPER_FREEZE] %s (val=%u, dur=%uf)",
            static_cast<unsigned long long>(frame),
            (super_freeze != 0u) ? "START" : "END",
            static_cast<unsigned>(super_freeze),
            static_cast<unsigned>(super_freeze_run_));
        push_line(std::string(buf));
        prev_super_freeze_ = super_freeze;
        if (super_freeze == 0u) {
            super_freeze_run_ = 0u;
            super_freeze_reported_ = false;
        }
    }
    if (super_freeze != 0u && live_fight) {
        ++super_freeze_run_;
        if (super_freeze_run_ >= kSuperFreezeStuckLim && !super_freeze_reported_) {
            ++freeze_count_;
            super_freeze_reported_ = true;
            char buf[128];
            std::snprintf(buf, sizeof(buf), "[F%06llu] [FREEZE] SUPER_FREEZE_STUCK (%u frames)",
                          static_cast<unsigned long long>(frame), static_cast<unsigned>(super_freeze_run_));
            push_line(std::string(buf));
            snapshot_fighters_to_ring(frame, bus, m68k_pc, "SUPER_FREEZE_STUCK");
            urgent_flush = true;
        }
    }

    // 4. User Inputs (delta-logged whenever P1 or P2 changes)
    const std::array<u16, 2> cur_inp = {
        pack_player_input(bus.input().p1),
        pack_player_input(bus.input().p2),
    };
    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        if (cur_inp[pi] != prev_input_mask_[pi]) {
            char buf[128];
            std::snprintf(
                buf,
                sizeof(buf),
                "[F%06llu] [INPUT] P%d: %s",
                static_cast<unsigned long long>(frame),
                p + 1,
                format_input_mask(cur_inp[pi]).c_str());
            push_line(std::string(buf));
            prev_input_mask_[pi] = cur_inp[pi];
        }
    }

    // 5. Custom HAL mechanic triggers (rising edges)
    auto log_hal = [&](const char* name, u8 cur_mask, u8 prev_mask) {
        const u8 rising = static_cast<u8>(cur_mask & ~prev_mask);
        for (int p = 0; p < 2; ++p) {
            if ((rising & (1u << p)) != 0u) {
                char buf[128];
                std::snprintf(
                    buf,
                    sizeof(buf),
                    "[F%06llu] [HAL] P%d(%s) %s",
                    static_cast<unsigned long long>(frame),
                    p + 1,
                    char_name_for(bus.read16(kAddrPointBase[static_cast<std::size_t>(p)] + kOffCharId2)),
                    name);
                push_line(std::string(buf));
            }
        }
    };
    log_hal("PARRY",         hal_events.parry_mask,         prev_hal_.parry_mask);
    log_hal("COMBO_BREAKER", hal_events.combo_breaker_mask, prev_hal_.combo_breaker_mask);
    log_hal("AIR_DASH",      hal_events.air_dash_mask,      prev_hal_.air_dash_mask);
    log_hal("ROLL",          hal_events.roll_mask,          prev_hal_.roll_mask);
    log_hal("TEAM_HYPER",    hal_events.team_hyper_mask,    prev_hal_.team_hyper_mask);
    log_hal("ASSIST_CALL",   hal_events.assist_mask,        prev_hal_.assist_mask);
    prev_hal_ = hal_events;

    // 6. Real-time Fighter Combat Events (Specials, Hypers, Throws/Grabs, Hits, Tech Hits, Tags, KOs)
    bool any_fighter_moved_or_changed = false;
    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const u32 base = kAddrPointBase[pi];
        auto& prev = prev_fighters_[pi];

        const u8  active     = bus.read8(base + kOffActive);
        const u16 cid        = bus.read16(base + kOffCharId2);
        const u16 hp         = bus.read16(base + kOffFighterHp);
        const u16 hurt       = bus.read16(base + kOffHurtState);
        const u16 pos_x      = bus.read16(base + kOffPosX);
        const u16 pos_y      = bus.read16(base + kOffPosY);
        const u32 anim_ptr   = bus.read32(base + kOffAnimPtr);
        const u8  action     = bus.read8(base + kOffActionState);
        const u8  air_state  = bus.read8(base + kOffAirState);
        const u8  special_id = bus.read8(base + kOffSpecialId);
        const u8  hyper_flag = bus.read8(base + kOffHyperFlag);
        const u8  tech_flag  = bus.read8(base + kOffTechFlag);
        const u8  super_lv   = bus.read8(base + kOffSuperLevel);

        if (pos_x != prev.pos_x || pos_y != prev.pos_y || action != prev.action ||
            hurt != prev.hurt || anim_ptr != prev.anim_ptr || hp != prev.hp) {
            any_fighter_moved_or_changed = true;
        }

        if (live_fight && active != 0u && prev.initialized != 0u) {
            const char* cname = char_name_for(cid);

            // Tag-In / Character swap on Point slot
            if (cid != prev.char_id && prev.char_id != 0xFFFFu) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [TAG] P%d swapped: %s -> %s (hp=%u)",
                              static_cast<unsigned long long>(frame), p + 1,
                              char_name_for(prev.char_id), cname, static_cast<unsigned>(hp));
                push_line(std::string(buf));
            }

            // Hyper Combo start ($257 != 0)
            if (hyper_flag != 0u && prev.hyper_flag == 0u) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [HYPER] P%d(%s) HYPER START id=0x%02X lv=%u pos=(%d,%d)",
                              static_cast<unsigned long long>(frame), p + 1, cname,
                              static_cast<unsigned>(special_id), static_cast<unsigned>(super_lv),
                              static_cast<int>(static_cast<i16>(pos_x)), static_cast<int>(static_cast<i16>(pos_y)));
                push_line(std::string(buf));
            } else if (action == 0x2Au && (prev.action != 0x2Au || special_id != prev.special_id)) {
                // Special Move start ($A0 == 0x2A)
                char buf[160];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [SPECIAL] P%d(%s) special=0x%02X air=%u pos=(%d,%d)",
                              static_cast<unsigned long long>(frame), p + 1, cname,
                              static_cast<unsigned>(special_id), static_cast<unsigned>(air_state),
                              static_cast<int>(static_cast<i16>(pos_x)), static_cast<int>(static_cast<i16>(pos_y)));
                push_line(std::string(buf));
            }

            // Throw / Grab / Hit / Block transitions ($06)
            if (hurt != prev.hurt) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [STATE] P%d(%s) %s(0x%04X)->%s(0x%04X) hp=%u $A0=0x%02X $D5=0x%02X",
                              static_cast<unsigned long long>(frame), p + 1, cname,
                              hurt_state_name(prev.hurt), static_cast<unsigned>(prev.hurt),
                              hurt_state_name(hurt), static_cast<unsigned>(hurt),
                              static_cast<unsigned>(hp), static_cast<unsigned>(action),
                              static_cast<unsigned>(bus.read8(base + kOffHitSubtype)));
                push_line(std::string(buf));
            }

            // Tech Hit / Ground Recovery ($A0 == 0x22 or $134 == 0xFF)
            if (action == 0x22u && prev.action != 0x22u) {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [TECH_HIT] P%d(%s) Ground Tech Roll ($A0=0x22)",
                              static_cast<unsigned long long>(frame), p + 1, cname);
                push_line(std::string(buf));
            } else if (tech_flag == 0xFFu && prev.tech_flag != 0xFFu) {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [TECH_ARM] P%d(%s) Tech Hit armed ($134=0xFF)",
                              static_cast<unsigned long long>(frame), p + 1, cname);
                push_line(std::string(buf));
            }

            // KO detection
            if (hp == 0u && prev.hp > 0u) {
                char buf[128];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [KO] P%d(%s) KO! (prev_hp=%u)",
                              static_cast<unsigned long long>(frame), p + 1, cname,
                              static_cast<unsigned>(prev.hp));
                push_line(std::string(buf));
            }
        }

        prev.active      = active;
        prev.char_id     = cid;
        prev.hp          = hp;
        prev.hurt        = hurt;
        prev.pos_x       = pos_x;
        prev.pos_y       = pos_y;
        prev.anim_ptr    = anim_ptr;
        prev.action      = action;
        prev.air_state   = air_state;
        prev.special_id  = special_id;
        prev.hyper_flag  = hyper_flag;
        prev.tech_flag   = tech_flag;
        prev.super_lv    = super_lv;
        prev.initialized = 1u;
    }

    // 7. Gameplay Soft-Lock / Freeze detector (fighters + idle anims + timer completely frozen)
    //    In live combat, idle fighter animations advance anim_ptr every ~6..12 frames even with
    //    zero input, so 180 consecutive frozen frames (~3s) is an unmistakable softlock!
    const u16 cur_timer = bus.read16(kAddrMatchTimer);
    if (live_fight && super_freeze == 0u) {
        const bool timer_moved = (cur_timer != prev_timer_val_);
        if (!any_fighter_moved_or_changed && !timer_moved) {
            ++frozen_fight_frames_;
            if (frozen_fight_frames_ >= kSoftlockFramesLim && !softlock_reported_) {
                ++freeze_count_;
                softlock_reported_ = true;
                char buf[140];
                std::snprintf(buf, sizeof(buf), "[F%06llu] [FREEZE] GAMEPLAY_SOFTLOCK (%u frames frozen)",
                              static_cast<unsigned long long>(frame), static_cast<unsigned>(frozen_fight_frames_));
                push_line(std::string(buf));
                snapshot_fighters_to_ring(frame, bus, m68k_pc, "GAMEPLAY_SOFTLOCK");
                urgent_flush = true;
            }
        } else {
            frozen_fight_frames_ = 0u;
            softlock_reported_ = false;
        }

        // 8. OBJ RAM Overflow / Corruption detector (catches 1024-sprite un-terminated OBJ RAM floods
        //    or vanished fighters immediately on the 1st frame!)
        const auto obj = bus.active_obj_ram();
        const std::size_t max_entries = obj.size() / 8u;
        std::size_t obj_count = 0u;
        std::size_t fighter_spr = 0u;
        for (std::size_t i = 0u; i < max_entries; ++i) {
            const u16 yw = static_cast<u16>((static_cast<u16>(obj[i * 8u + 2u]) << 8u) | obj[i * 8u + 3u]);
            const u16 aw = static_cast<u16>((static_cast<u16>(obj[i * 8u + 6u]) << 8u) | obj[i * 8u + 7u]);
            if (yw >= 0x8000u || aw >= 0xFF00u) break;
            ++obj_count;
            const u8 pal = static_cast<u8>(aw & 0x001Fu);
            if (pal == 12u || pal == 15u) ++fighter_spr;
        }
        const bool obj_corrupt = (obj_count >= 1000u) || (obj_count >= 512u && fighter_spr == 0u);
        if (obj_corrupt && !obj_corrupt_reported_) {
            ++freeze_count_;
            obj_corrupt_reported_ = true;
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "[F%06llu] [FREEZE] OBJ_RAM_CORRUPT (obj=%zu fighter_spr=%zu bank=%u)",
                          static_cast<unsigned long long>(frame), obj_count, fighter_spr,
                          static_cast<unsigned>(bus.active_obj_bank_index()));
            push_line(std::string(buf));
            snapshot_fighters_to_ring(frame, bus, m68k_pc, "OBJ_RAM_CORRUPT");
            urgent_flush = true;
        } else if (!obj_corrupt) {
            obj_corrupt_reported_ = false;
        }
    } else {
        frozen_fight_frames_ = 0u;
        softlock_reported_ = false;
        obj_corrupt_reported_ = false;
    }
    prev_timer_val_ = cur_timer;

    // Keep latest compact live state for the footer on flush
    if (urgent_flush || (dirty_ && (frame - last_flush_frame_) >= kPeriodicFlushFrames)) {
        char foot[160];
        std::snprintf(
            foot,
            sizeof(foot),
            "LastFrame=%llu PC=0x%06X mode=0x%04X round=0x%02X sf=%u stalls=%u freezes=%u",
            static_cast<unsigned long long>(frame),
            static_cast<unsigned>(m68k_pc & 0x00FFFFFFu),
            static_cast<unsigned>(game_mode),
            static_cast<unsigned>(round_state),
            static_cast<unsigned>(super_freeze),
            static_cast<unsigned>(stall_count_),
            static_cast<unsigned>(freeze_count_));
        last_snapshot_line_ = std::string(foot) + "\n  " + format_fighter_dump(0, bus) + "\n  " + format_fighter_dump(1, bus);
        flush();
    }
}

void GameplayFlightRecorder::flush() {
    if (!enabled_ || output_path_.empty()) return;
    try {
        if (output_path_.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(output_path_.parent_path(), ec);
        }
        std::ofstream out(output_path_, std::ios::out | std::ios::trunc);
        if (!out) return;
        out << "=== XMVSF Gameplay Flight Recorder (Clean-Room Debug Log) ===\n";
        if (!session_header_.empty()) {
            out << session_header_ << "\n";
        }
        out << "Events=" << total_events_
            << " RingEntries=" << ring_.size()
            << " Stalls=" << stall_count_
            << " Freezes=" << freeze_count_ << "\n";
        out << "-------------------------------------------------------------\n";
        for (const auto& line : ring_) {
            out << line << "\n";
        }
        if (!last_snapshot_line_.empty()) {
            out << "-------------------------------------------------------------\n";
            out << "[LAST_SNAPSHOT] " << last_snapshot_line_ << "\n";
        }
        out.flush();
        last_flush_frame_ = last_frame_;
        dirty_ = false;
    } catch (...) {
        // Never crash runtime on log I/O failure
    }
}

} // namespace xmvsf::debug
