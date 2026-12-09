#include "xmvsf/hal/air_dash.hpp"

#include <algorithm>
#include <array>

#include "xmvsf/hal/memory_bus.hpp"

namespace xmvsf::hal {

namespace {

// Verified CPS-2 M68k fighter RAM offsets (Spec 014 Section 4)
constexpr std::array<u32, 2> kAddrPointBase = {0x00FF4000u, 0x00FF4400u};
constexpr u32 kAddrSuperFreeze  = 0x00FF500Au; // byte != 0 during global Super Freeze
constexpr u32 kAddrBattleHudOn  = 0x00FFFA9Cu; // word != 0 when battle HUD is active
constexpr u32 kAddrCameraX      = 0x00FF5124u; // word camera world X (fallback if 0)

constexpr u32 kOffActive        = 0x0000u; // byte
constexpr u32 kOffPosX          = 0x000Cu; // word
constexpr u32 kOffPosY          = 0x0010u; // word
constexpr u32 kOffVelX          = 0x0014u; // long (16.16 fixed-point)
constexpr u32 kOffAccX          = 0x0018u; // long (16.16 fixed-point)
constexpr u32 kOffVelY          = 0x001Cu; // long (16.16 fixed-point)
constexpr u32 kOffAccY          = 0x0020u; // long (16.16 fixed-point)
constexpr u32 kOffFacing        = 0x004Bu; // byte (0=right, 1=left)
constexpr u32 kOffCharId2       = 0x0052u; // word (0x00..0x24 even)
constexpr u32 kOffActionState   = 0x00A0u; // byte (0x2A=special/hyper, 0x1E=air recovery)
constexpr u32 kOffAirState      = 0x00A4u; // byte (0=ground, 2=crouch, 4/6=airborne)
constexpr u32 kOffHurtState     = 0x0100u; // word (!=0 when hurt/thrown)
constexpr u32 kOffHitstun       = 0x0148u; // byte (!=0 in hitstun/blockstun)

// Spec 014 Section 5 physics constants (16.16 fixed-point px/frame)
constexpr i32 kFwdSpeedX        = 0x00088000; // +8.5 px/frame
constexpr i32 kBackSpeedX       = 0x00078000; // +7.5 px/frame
constexpr i32 kDiagSpeedX       = 0x00068000; // +6.5 px/frame
constexpr i32 kDiagSpeedY       = 0x00050000; // +5.0 px/frame (upward positive in CPS-2)
constexpr i32 kVertSpeedY       = 0x00068000; // +6.5 px/frame (pure up/down 8-way)

[[nodiscard]] u8 attack_mask_for(const PlayerInput& inp) noexcept {
    u8 m = 0u;
    if (inp.lp) m |= 0x01u;
    if (inp.mp) m |= 0x02u;
    if (inp.hp) m |= 0x04u;
    if (inp.lk) m |= 0x08u;
    if (inp.mk) m |= 0x10u;
    if (inp.hk) m |= 0x20u;
    return m;
}

[[nodiscard]] bool is_airborne_state(u8 air_state) noexcept {
    return air_state == 4u || air_state == 6u;
}

} // namespace

void AirDashSystem::reset() noexcept {
    players_ = {};
}

bool AirDashSystem::has_native_air_dash(u16 char_id2) noexcept {
    // Storm (0x04), Rogue (0x06), Magneto (0x0E), M. Bison (0x1C) have authentic Capcom air dashes.
    return char_id2 == 0x0004u || char_id2 == 0x0006u ||
           char_id2 == 0x000Eu || char_id2 == 0x001Cu;
}

void AirDashSystem::apply_burst_velocity(MemoryBus& bus, u32 slot_base, const PlayerState& ps) const noexcept {
    i32 vx = 0;
    i32 vy = 0;
    const bool diagonal = (ps.dir_x != 0 && ps.dir_y != 0);
    if (diagonal) {
        vx = (ps.dir_x > 0) ? kDiagSpeedX : -kDiagSpeedX;
        vy = (ps.dir_y > 0) ? kDiagSpeedY : -kDiagSpeedY;
    } else if (ps.dir_x != 0) {
        const u8 facing = bus.read8(slot_base + kOffFacing);
        const bool is_fwd = (facing == 0u) ? (ps.dir_x > 0) : (ps.dir_x < 0);
        const i32 spd = is_fwd ? kFwdSpeedX : kBackSpeedX;
        vx = (ps.dir_x > 0) ? spd : -spd;
    } else if (ps.dir_y != 0) {
        vy = (ps.dir_y > 0) ? kVertSpeedY : -kVertSpeedY;
    }

    bus.write32(slot_base + kOffVelX, static_cast<u32>(vx));
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, static_cast<u32>(vy));
    bus.write32(slot_base + kOffAccY, 0u);
}

void AirDashSystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ == AirDashMode::Off) return;

    const bool battle_live = (bus.read16(kAddrBattleHudOn) != 0u);
    const bool super_freeze = (bus.read8(kAddrSuperFreeze) != 0u);

    for (int p = 0; p < 2; ++p) {
        auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.vfx_timer > 0u) --ps.vfx_timer;
        if (ps.tap_timer > 0u) --ps.tap_timer;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const auto& inp = (p == 0) ? bus.input().p1 : bus.input().p2;

        const i8 cur_dir_x = static_cast<i8>((inp.right ? 1 : 0) - (inp.left ? 1 : 0));
        const i8 cur_dir_y = static_cast<i8>((inp.up ? 1 : 0) - (inp.down ? 1 : 0));
        const u8 cur_atk   = attack_mask_for(inp);
        const bool cur_3p  = ((inp.lp && inp.mp && inp.hp) || (inp.assist1 && !inp.assist2));
        const bool rising_3p = cur_3p && (ps.prev_3p == 0u);
        const u8 rising_atk = static_cast<u8>(cur_atk & ~ps.prev_atk_mask);

        if (!battle_live || bus.read8(slot_base + kOffActive) == 0u) {
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_3p = cur_3p ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        const u16 char_id = bus.read16(slot_base + kOffCharId2);
        if (has_native_air_dash(char_id)) {
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_3p = cur_3p ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        const u8  air_state = bus.read8(slot_base + kOffAirState);
        const u8  action    = bus.read8(slot_base + kOffActionState);
        const u16 hurt      = bus.read16(slot_base + kOffHurtState);
        const u8  hitstun   = bus.read8(slot_base + kOffHitstun);

        // Landing resets the 1-per-jump air dash quota immediately.
        if (air_state == 0u || air_state == 2u) {
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            ps.last_tap_dir = 0;
            ps.tap_timer = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_3p = cur_3p ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        if (super_freeze) {
            ps.prev_dir_x = cur_dir_x;
            ps.prev_3p = cur_3p ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        const bool stunned_or_special = (hurt != 0u || hitstun != 0u || action == 0x2Au || action == 0x1Eu);

        // Active air dash burst management & attack-cancel check
        if (ps.active_frames > 0u) {
            if (stunned_or_special) {
                ps.active_frames = 0u;
                ps.elapsed = 0u;
            } else if (ps.elapsed >= kCancelMinFrame && rising_atk != 0u) {
                // Cancel cleanly into air normal/special, retaining 50% horizontal momentum
                const i32 cur_vx = static_cast<i32>(bus.read32(slot_base + kOffVelX));
                bus.write32(slot_base + kOffVelX, static_cast<u32>(cur_vx / 2));
                ps.active_frames = 0u;
                ps.elapsed = 0u;
            }
            ps.prev_dir_x = cur_dir_x;
            ps.prev_3p = cur_3p ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        // Check new air dash trigger when airborne and eligible
        if (is_airborne_state(air_state) && !stunned_or_special && ps.used == 0u) {
            // 1. Double-tap horizontal detection (F -> neutral -> F or B -> neutral -> B)
            bool triggered = false;
            i8 trig_x = 0;
            i8 trig_y = 0;

            if (cur_dir_x != 0 && ps.prev_dir_x == 0) {
                if (ps.tap_timer > 0u && ps.last_tap_dir == cur_dir_x) {
                    triggered = true;
                    trig_x = cur_dir_x;
                    trig_y = (mode_ == AirDashMode::EightWay) ? cur_dir_y : 0;
                    ps.tap_timer = 0u;
                    ps.last_tap_dir = 0;
                } else {
                    ps.last_tap_dir = cur_dir_x;
                    ps.tap_timer = kTapWindow;
                }
            }

            // 2. 3P (LB) + direction shortcut
            if (!triggered && rising_3p) {
                if (mode_ == AirDashMode::TwoWay) {
                    if (cur_dir_x != 0) {
                        triggered = true;
                        trig_x = cur_dir_x;
                        trig_y = 0;
                    }
                } else {
                    // 8-Way: any direction, or neutral defaults to forward!
                    if (cur_dir_x != 0 || cur_dir_y != 0) {
                        triggered = true;
                        trig_x = cur_dir_x;
                        trig_y = cur_dir_y;
                    } else {
                        const u8 facing = bus.read8(slot_base + kOffFacing);
                        triggered = true;
                        trig_x = (facing == 0u) ? 1 : -1;
                        trig_y = 0;
                    }
                }
            }

            if (triggered) {
                const u8 facing = bus.read8(slot_base + kOffFacing);
                const bool is_back_only = (trig_y == 0) &&
                    ((facing == 0u && trig_x < 0) || (facing != 0u && trig_x > 0));
                ps.used          = 1u;
                ps.dir_x         = trig_x;
                ps.dir_y         = trig_y;
                ps.active_frames = is_back_only ? kBackFrames : kForwardFrames;
                ps.elapsed       = 0u;
                ps.vfx_timer     = kVfxFrames;
                ps.vfx_x         = bus.read16(slot_base + kOffPosX);
                ps.vfx_y         = bus.read16(slot_base + kOffPosY);
                ps.vfx_dir_x     = trig_x;
                ps.vfx_dir_y     = trig_y;
                apply_burst_velocity(bus, slot_base, ps);
            }
        }

        ps.prev_dir_x = cur_dir_x;
        ps.prev_3p = cur_3p ? 1u : 0u;
        ps.prev_atk_mask = cur_atk;
    }
}

void AirDashSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ == AirDashMode::Off) return;
    if (bus.read16(kAddrBattleHudOn) == 0u || bus.read8(kAddrSuperFreeze) != 0u) return;

    for (int p = 0; p < 2; ++p) {
        auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.active_frames == 0u) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u8  air_state = bus.read8(slot_base + kOffAirState);
        const u8  action    = bus.read8(slot_base + kOffActionState);
        const u16 hurt      = bus.read16(slot_base + kOffHurtState);
        const u8  hitstun   = bus.read8(slot_base + kOffHitstun);

        if (!is_airborne_state(air_state) || hurt != 0u || hitstun != 0u ||
            action == 0x2Au || action == 0x1Eu) {
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            continue;
        }

        // Maintain crisp zero-gravity burst velocity while active
        apply_burst_velocity(bus, slot_base, ps);

        ++ps.elapsed;
        --ps.active_frames;
        if (ps.active_frames == 0u) {
            // Smooth exit: retain 50% horizontal velocity and let Capcom's native gravity take over
            const i32 cur_vx = static_cast<i32>(bus.read32(slot_base + kOffVelX));
            bus.write32(slot_base + kOffVelX, static_cast<u32>(cur_vx / 2));
        }
    }
}

bool AirDashSystem::needs_overlay() const noexcept {
    if (mode_ == AirDashMode::Off) return false;
    return players_[0].vfx_timer > 0u || players_[1].vfx_timer > 0u;
}

void AirDashSystem::render_overlay_rgba(
    const MemoryBus& bus,
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }
    if (!needs_overlay()) return;

    const auto put_px = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= canvas_w || y < 0 || y >= canvas_h) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas_w) +
                                 static_cast<std::size_t>(x)) * 4u;
        out_rgba[off + 0u] = r;
        out_rgba[off + 1u] = g;
        out_rgba[off + 2u] = b;
        out_rgba[off + 3u] = a;
    };

    const int ox = (canvas_w - 384) / 2;
    const int cam_x = static_cast<int>(bus.read16(kAddrCameraX));

    for (int p = 0; p < 2; ++p) {
        const auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.vfx_timer == 0u) continue;

        const int age = static_cast<int>(kVfxFrames - ps.vfx_timer);
        const int radius = 6 + age * 2;
        const u8 alpha = static_cast<u8>(std::max(0, 230 - age * 18));

        // Convert world coordinates to screen coordinates (CPS-2 Y=0 is ground bottom, ~208px)
        const int sx = ox + (static_cast<int>(ps.vfx_x) - cam_x);
        const int sy = 180 - static_cast<int>(ps.vfx_y);

        // Crisp Capcom-style cyan/gold wind-ring oval behind launch point
        for (int dy = -radius; dy <= radius; ++dy) {
            for (int dx = -radius / 2; dx <= radius / 2; ++dx) {
                const int dist2 = dx * dx * 4 + dy * dy;
                const int r2_out = radius * radius;
                const int r2_in  = std::max(0, (radius - 2) * (radius - 2));
                if (dist2 <= r2_out && dist2 >= r2_in) {
                    const bool core = (dist2 >= ((radius - 1) * (radius - 1)));
                    if (core) {
                        put_px(sx + dx, sy + dy, 255u, 248u, 168u, alpha);
                    } else {
                        put_px(sx + dx, sy + dy, 72u, 232u, 255u, alpha);
                    }
                }
            }
        }
    }
}

AirDashSystem::Snapshot AirDashSystem::capture() const noexcept {
    Snapshot snap{};
    snap.mode = static_cast<u8>(mode_);
    snap.players = players_;
    return snap;
}

void AirDashSystem::restore(const Snapshot& snap) noexcept {
    mode_ = static_cast<AirDashMode>(snap.mode <= 2u ? snap.mode : 0u);
    players_ = snap.players;
}

} // namespace xmvsf::hal
