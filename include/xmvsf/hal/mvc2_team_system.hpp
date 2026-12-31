#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <span>
#include <vector>

namespace xmvsf::hal {

class CustomPaletteSystem;

/// Team Battle mode selectable in Pause Menu / INI config.
enum class TeamMode : u8 {
    Arcade2v2 = 0, // Pure Arcade XMVSF (2v2 Tag)
    Mvc2_3v3  = 1, // Marvel vs. Capcom 2 style 3v3 Team Battle (3 picks, 3 KOs, Assists)
};

/// State machine roles for each of the 6 persistent team members (3 per side).
enum class FighterRoleState : u8 {
    Inactive     = 0, // CHAR_INACTIVE: off-screen reserve (passively recovers red HP)
    Point        = 1, // CHAR_POINT: primary player-controlled fighter
    AssistEnter  = 2, // CHAR_ASSIST_ENTER: entering arena for Assist call
    AssistAttack = 3, // CHAR_ASSIST_ATTACK: performing signature Assist attack
    AssistHit    = 4, // CHAR_ASSIST_HIT: interrupted by opponent (1.35x punish dmg)
    AssistExit   = 5, // CHAR_ASSIST_EXIT: leaping out of arena back to reserve
    TagOut       = 6, // CHAR_TAG_OUT: manual/KO tag-out transition
    TagIn        = 7, // CHAR_TAG_IN: entering arena as new Point
    Ko           = 8, // CHAR_KO: defeated (0 HP, cannot be called or tagged in)
};

/// Persistent state for one of the 3 fighters on a team.
struct TeamMember {
    u16 char_id = 0x0012u;       // Doubled XMVSF char ID ($52: 0x00..0x24)
    u8  alt_color = 0u;          // Palette variant ($217: 0 or 1)
    u8  is_shadow = 0u;          // 1 if Shadow (Dark Charlie 0x20 via SecretRoster)
    u8  role = static_cast<u8>(FighterRoleState::Inactive);
    u8  assist_move_id = 0u;     // Signature assist move index (used in Phase 3)
    u16 green_hp = 0x0090u;      // Real current green HP (0..144)
    u16 red_hp = 0x0090u;        // Recoverable red HP cap (0..144)
    u16 assist_cooldown = 0u;    // Frames remaining before next Assist call
    u8  red_regen_tick = 0u;     // Off-screen passive red-HP regen divider
    u8  initialized = 0u;        // 1 once populated for current match
};

/// Native C++20 3v3 Team & MvC2 Assist Coordinator for XMVSF.
///
/// Virtualizes 6 persistent `TeamMember` fighters (3 per team) onto the 4 active CPS-2
/// hardware fighter slots (`0xFF4000`, `0xFF4400`, `0xFF4800`, `0xFF4C00`) with:
/// - 3-Pick Character Select flow (fully compatible with `SecretRoster` Shadow & Zero Chun-Li)
/// - 0-frame Reserve Slot Multiplexer using Capcom's verified ROM character tables
///   (`0x08A964`, `0x08A98A`, `0x08A9D6`, `0x08AFEC`, `0x08BC6C`) & 3-palette table (`0x1145A8`)
/// - 3-Member KO Auto-Promotion (round continues seamlessly until all 3 fighters reach 0 HP)
/// - Stacked 3v3 Reserve HUD (2 compact reserve bars below Point bar + 3-pick select strip)
/// - 100% deterministic POD `Snapshot` for SaveState / LoadState / GGPO Rollback.
class Mvc2TeamSystem {
public:
    struct TeamState {
        std::array<TeamMember, 3> members{};
        std::array<u8, 2> slot_member{0u, 1u}; // [0] = member in Point HW slot (FF4000/FF4400), [1] = Partner HW slot (FF4800/FF4C00)
        u8 point_index = 0u;                   // Active Point member (0..2)
        u8 active_assist_index = 0xFFu;        // Active Assist member (0..2) or 0xFF if none
        u8 pick3_stage = 0u;                   // 0=picks 1&2, 1=wait flash2, 2=picking 3rd, 3=done
        u8 prev_picking_first = 0u;
        u8 dup_warn_timer = 0u;
        u8 promo_timer = 0u;                   // Brief HUD highlight when 3rd fighter loads into partner slot
        u8 prev_point_220 = 0u;                // Tracks $220(Point) toggle to detect Capcom sub_010250 swaps
        std::array<u8, 2> assist_hold_frames{0u, 0u}; // Consecutive hold frames on LB (0) & LT (1)
        std::array<u8, 2> assist_consumed{0u, 0u};    // 1 after hold triggered Tag-In (prevents 3P/3K tap on release)
        std::array<u8, 2> prev_assist_chord{0u, 0u};  // Edge detector for LK+MK (A1) & MK+HK (A2) Assist chords
        std::array<u8, 2> assist_chord_swallow{0u, 0u}; // 1 while swallowing LK+MK / MK+HK until full release
        u8 tag_pulse_frames = 0u;              // Remaining frames to pulse clean HP+HK into native sub_013AA8
        u8 macro_3p_frames = 0u;               // Remaining frames to pulse 3P (LP+MP+HP = Dash) on LB quick tap
        u8 macro_3k_frames = 0u;               // Remaining frames to pulse 3K (LK+MK+HK = Super Jump) on LT quick tap
        u8 assist_timer = 0u;                  // Frame counter within current AssistEnter/Attack/Exit phase
        u16 assist_prev_hp = 0x0090u;          // Partner HP before current frame (for 1.35x punish delta)
        u8 assist_was_hit = 0u;                // 1 if Assist was interrupted (strips exit invuln, extends cooldown)
        u8 assist_dir = 1u;                    // Facing direction (1 = right, 0 = left) at Assist spawn

        // --- 008: 3-Character Simultaneous Team Hyper Combo ---
        u8  team_hyper_active = 0u;            // 1 while this team's Team Hyper partners are on screen
        u8  team_hyper_flash_timer = 0u;       // Remaining MvC2 Super Flash banner frames (~42)
        u8  team_hyper_participants = 0u;      // 2 or 3 fighters launched by the current Team Hyper
        u8  team_hyper_p2_active = 0u;         // 1 while virtual Partner 2 slot (0xFE0000/FE0400) is in use
        u8  team_hyper_hit_count = 0u;         // Landed hits during current Team Hyper (hitstun decay after 8)
        u16 team_hyper_prev_opp_hp = 0x0090u;  // Opponent Point HP at frame start (0.45x damage scaling)
        u8  team_hyper_prev_chord = 0u;        // Rising-edge detector for LB+LT / HP+HK hyper input
        u8  team_hyper_enter_frames = 0u;      // MvC2-style jump-in arc frames before partners fire Hyper
        u8  team_hyper_leap_out_frames = 0u;   // MvC2-style leap-out arc frames after partners finish Hyper
        u8  team_hyper_exit_timer = 0u;        // Safety timeout (frames) before partners leap off-screen
        u8  team_hyper_partner_frames = 0u;    // Frames the hardware partner spent in $A0=0x2A (re-fire cap)
        u8  team_hyper_p2_attack_frames = 0u;  // Frames virtual Partner 2 spent in $A0=0x2A (re-fire cap)
        u8  team_hyper_point_frames = 0u;      // Frames Point spent in $A0=0x2A (infinite-Hyper safety cap)
        u8  team_hyper_p2_member = 0xFFu;      // Member index (0..2) owning Virtual Partner 2 CRAM block
        u8  team_hyper_p2_cram_frames = 0u;    // Post-frame CRAM refresh timer (keeps Birdy/projectiles uncorrupted)
        u8  team_hyper_p2_cram_saved = 0u;     // 1 while ext_cram_backup holds stage's original Palettes 24..26/27..29
        std::array<u16, 48> ext_cram_backup{}; // Saved stage OBJ palettes restored once Virtual Partner 2 + helpers exit
        u8  orphan_partner_frames = 0u;        // Watchdog for partner left active on-screen outside Assist/Hyper/Tag
        u8  point_hyper_paid = 0u;             // 1 while Point is mid-Hyper ($257 seen, $A0==0x2A) for discounted LB+LT cancel
        u8  vs_order_pick = 0u;                // Spec 028: 0=default, 1=A1 starts Point, 2=A2 starts Point (hold LB/LT on VS screen)
        u8  vs_orig_captured = 0u;             // 1 once original 3-member order was snapshotted on VS screen entry
        std::array<TeamMember, 3> vs_orig_members{}; // Original 3-member order on VS screen for live LB/LT preview & swap
        std::array<u8, 2> team_hyper_chord_buf{0u, 0u}; // 4-frame LB/LT chord tolerance buffer
    };

    struct Snapshot {
        std::array<TeamState, 2> teams{};
        u8 in_char_select = 0u;
        u8 in_battle = 0u;
        u8 battle_initialized = 0u;
        u8 vs_screen_frames = 0u; // Deterministic frame counter on 3v3 VS / Loading screen
    };

    Mvc2TeamSystem() = default;

    void reset() noexcept;

    void set_mode(TeamMode mode) noexcept {
        if (mode_ != mode) {
            mode_ = mode;
            reset();
        }
    }
    [[nodiscard]] TeamMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool is_3v3() const noexcept { return mode_ == TeamMode::Mvc2_3v3; }

    /// Must be called BEFORE `runner.step_frame()` (after `secret_roster.pre_frame()`).
    void pre_frame(MemoryBus& bus) noexcept;

    /// Must be called AFTER `runner.step_frame()` and `secret_roster.post_frame()`.
    void post_frame(MemoryBus& bus) noexcept;

    /// True when the 3-Pick Select strip or Stacked 3v3 Battle HUD should be composited.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// True while in 3v3 mode on the VS / Loading screen (`mode == 0x0004, loop_phase != 0`, non-boss).
    [[nodiscard]] bool is_vs_screen_active(const MemoryBus& bus) const noexcept;

    /// Renders either the 3-Pick Character Select team bar OR the Team Hyper Combo Super Flash banner.
    void render_overlay_rgba(
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    /// Renders the 3v3 VS / Loading screen using Capcom's official multi-palette VS portraits
    /// from ROM (`0x000F9DE6`, `0x0011A27C`, `0x0011AE9C`) for all 3 fighters per team, preserving
    /// Capcom's animated golden sunrays behind and the native `VS` logo (`pal 24`) in front!
    void render_vs_3v3_overlay_rgba(
        const MemoryBus& bus,
        std::span<const u8> gfx_4bpp,
        int canvas_w,
        int canvas_h,
        std::span<const u16> indexed_fb,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    /// Spec 012: Renders the Native 3v3 Arcade HUD (3rd life bar `A2` + authentic ROM mini-portraits
    /// for reserves `A1` and `A2` from `0x0073F6`) directly into the indexed CPS-2 framebuffer (`fb`)
    /// using unused high LUT slots `live_pal[240..244]` so it passes through the CRT/Scanlines/Bilinear
    /// shader pipeline with zero CRAM collision and zero GGPO rollback overhead.
    void render_native_3v3_hud(
        const MemoryBus& bus,
        std::span<const u8> gfx_4bpp,
        int width,
        int height,
        std::vector<u16>& fb,
        std::span<Rgba8, kCps2PaletteColors> live_pal,
        std::span<const u8> obj_mask = {},
        const CustomPaletteSystem* custom_palette = nullptr) const noexcept;

    /// Helper: returns short uppercase arcade name for any XMVSF doubled character ID (`$52`).
    [[nodiscard]] static const char* char_short_name(u16 char_id2, bool is_shadow = false) noexcept;

    static constexpr u8  kHoldTagFrames       = 36u;  ///< Hold LB/LT >= 36f (~0.60s) -> Direct Manual Tag-In
    static constexpr u8  kAssistEnterFrames   = 6u;   ///< Drop-in entrance frames before firing signature special
    static constexpr u8  kAssistMaxAttackFrms = 72u;  ///< Safety timeout before leaping out
    static constexpr u8  kAssistExitFrames    = 14u;  ///< Leap-out exit arc frames
    static constexpr u16 kAssistCooldownNorm  = 120u; ///< 2.0s normal Assist cooldown
    static constexpr u16 kAssistCooldownHit   = 240u; ///< 4.0s extended Assist cooldown when punished

    // 008: MvC2 3-character simultaneous Team Hyper Combo tuning
    static constexpr u8  kTeamHyperFlashFrames   = 44u;  ///< Exact Capcom 0x2C Super Freeze duration (0xFF53EA)
    static constexpr u8  kTeamHyperInvulnFrames  = 28u;  ///< Startup invulnerability for all Hyper participants
    static constexpr u8  kTeamHyperChordWindow   = 4u;   ///< LB+LT chord tolerance (digital LB vs analog LT trigger)
    static constexpr u8  kTeamHyperExitTimeout   = 240u; ///< Safety timeout before hardware partner leaps off-screen
    static constexpr u8  kTeamHyperVirtualExitFrames = 136u; ///< Partner 1 & 2 on-screen lifetime (~2.28s @ 59.64Hz)
    static constexpr u8  kTeamHyperPartnerAttackFrames = 120u; ///< Max frames partners may hold $A0=0x2A (~2.01s)
    static constexpr u8  kTeamHyperPointMaxFrames = 210u;   ///< Safety cap for Point $A0=0x2A (~3.5s, lets Gambit Royal Flush finish natively!)

    [[nodiscard]] const TeamState& team(int t) const noexcept {
        return state_.teams[static_cast<std::size_t>(t & 1)];
    }
    [[nodiscard]] int living_count(int t) const noexcept;

    /// Bitmask of teams with an active on-screen MvC2 Assist (bit 0 = P1, bit 1 = P2).
    /// Wired into `M68kContext::mvc2_assist_shield_mask` before `runner.step_frame()`.
    [[nodiscard]] u8 active_assist_mask() const noexcept;

    /// True while an MvC2 Assist from `team` is on screen (CHAR_ASSIST_ENTER..CHAR_ASSIST_EXIT).
    [[nodiscard]] bool assist_on_screen(int t) const noexcept {
        return team(t).active_assist_index < 3u;
    }

    /// Member index currently resident in the Partner hardware slot (`0xFF4800`/`0xFF4C00`).
    [[nodiscard]] u8 partner_member(int t) const noexcept {
        return team(t).slot_member[1];
    }

    /// Training Mode integration: refills every off-screen bank member of `team` (the member not
    /// resident in the Point/Partner hardware slots) to full green/red HP so any later Tag-In or
    /// Assist call starts at `144`. Returns the number of members refilled.
    u8 refill_bench_hp(int t) noexcept;

    /// Bitmask of teams with an active virtual Partner 2 fighter slot (bit 0 = P1, bit 1 = P2).
    /// Wired into `M68kContext::mvc2_team_hyper_p2_mask` before `runner.step_frame()`.
    [[nodiscard]] u8 active_team_hyper_p2_mask() const noexcept;

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    void handle_char_select_pre(MemoryBus& bus) noexcept;
    void handle_char_select_post(MemoryBus& bus) noexcept;
    void init_battle_teams(MemoryBus& bus) noexcept;
    void handle_battle_inputs_pre(MemoryBus& bus) noexcept;
    void update_assist_fsm_post(MemoryBus& bus, int team_idx) noexcept;
    void begin_assist_call(MemoryBus& bus, int team_idx, u8 target_member) noexcept;
    void trigger_direct_tag_in(MemoryBus& bus, int team_idx, u8 target_member) noexcept;
    void load_member_into_partner_slot(MemoryBus& bus, int team_idx, u8 member_idx) noexcept;
    void load_char_cram_palettes(MemoryBus& bus, u32 cram_dest, u16 char_id2, u8 alt_color) noexcept;

    // --- 008: Team Hyper Combo state machine (zero-recomp_out C++20 hooks) ---
    void check_team_hyper_combo(MemoryBus& bus, int team_idx) noexcept;
    void launch_team_hyper_combo(MemoryBus& bus, int team_idx, u8 max_participants) noexcept;
    void update_team_hyper_post(MemoryBus& bus, int team_idx) noexcept;
    void spawn_team_hyper_fighter(
        MemoryBus& bus, int team_idx, u8 member_idx,
        u32 slot_base, u16 x_offset, u32 cram_dest) noexcept;

    // Cosmetic-only Character Select standing-sprite cache (P1/P2 Pick #2 & Pick #3)
    // so all 3 selected fighters remain visible simultaneously on the left/right panels
    // in 3v3 mode. Never affects simulation or GGPO Rollback determinism.
    struct SelectStandingSprite {
        i16 x = 0;
        i16 y = 0;
        u32 code = 0u;
        u8  nx = 1u;
        u8  ny = 1u;
        u8  flip_x = 0u;
        u8  flip_y = 0u;
        u8  pal_rel = 0u; // 0 = body palette, 1 = secondary palette (Wolverine claws)
    };
    struct SelectStandingSnap {
        bool valid = false;
        u16  char_id = 0xFFFFu;
        u8   sprite_count = 0u;
        std::array<SelectStandingSprite, 32> sprites{};
        std::array<std::array<Rgba8, 16>, 2> pals{};
    };

    TeamMode mode_ = TeamMode::Arcade2v2;
    Snapshot state_{};
    mutable std::array<SelectStandingSnap, 2> pick2_snap_{};
    mutable std::array<SelectStandingSnap, 2> pick3_snap_{};
    mutable std::array<u16, 2> select_pick3_anim_tick_{0u, 0u};
    mutable std::array<u16, 2> stage_map_anim_tick_{0u, 0u};
};

/// Happy Birthday (FR-005) collision matrix bridge.
///
/// Capcom's hit registration (`sub_07CB54` family) records a pending hit on the target fighter
/// pointed to by the attacker's `$B0(A6)` — in vanilla XMVSF that is ALWAYS the opponent Point.
/// The two 32-bit words `$87` (pending hit id) + `$88` (attacker pointer) plus `$80` (requested
/// hit reaction) are then resolved by Capcom's own per-frame damage pass (`sub_07C600` ->
/// `sub_07C664`, which dispatches through `sub_07C780`/`sub_07C79E` to map the attacker's `$52`
/// char id onto the matching opponent slot, and finally `sub_014BA4` for damage/hitstun/knockback).
///
/// Immediately BEFORE that pass, this helper mirrors a team's pending hit record from its Point
/// hardware slot onto its active Assist slot (`0xFF4800`/`0xFF4C00`). Capcom's unmodified pass
/// then resolves the exact same attack against both fighters on the same frame with native
/// damage, hitstun, knockdown and impact SFX — authentic MvC2 Happy Birthday.
///
/// The pending record lives exactly one frame in the real ROM, so each native hit is mirrored
/// once. Never mirrors when the Assist is off-screen, invulnerable (startup/clean exit
/// `$106 != 0`), already carrying its own pending hit, standing outside the strike range, or when
/// the recorded attacker belongs to the same team.
/// Purely deterministic: it only reads/writes Work RAM inside the 4 fighter structs.
void mirror_pending_hits_to_assists(MemoryBus& bus, u8 assist_mask) noexcept;

} // namespace xmvsf::hal
