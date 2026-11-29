#pragma once

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {

/// Player button bitmask (active-high in host API; converted to CPS-2 active-low on read).
struct PlayerInput {
    bool right = false;
    bool left  = false;
    bool down  = false;
    bool up    = false;
    bool lp    = false; ///< Button 1 (Light Punch)
    bool mp    = false; ///< Button 2 (Medium Punch)
    bool hp    = false; ///< Button 3 (Heavy Punch)
    bool lk    = false; ///< Button 4 (Light Kick)
    bool mk    = false; ///< Button 5 (Medium Kick)
    bool hk    = false; ///< Button 6 (Heavy Kick)
    bool start = false;
    bool coin  = false;
    bool assist1 = false; ///< MvC2 3v3 Assist 1 (Gamepad LB / Keyboard Q / Numpad 0)
    bool assist2 = false; ///< MvC2 3v3 Assist 2 (Gamepad LT / Keyboard E / Numpad .)
};

/// CPS-2 2-Player / 6-Button (cps2_2p6b) I/O state mapped at 0x804000, 0x804010, 0x804020.
class InputState {
public:
    PlayerInput p1{};
    PlayerInput p2{};
    bool service = false;
    bool test    = false;
    bool eeprom_do = true; ///< 93C46 serial EEPROM data out bit (bit 0 of IN2 high byte / port bit).

    /// 0x804000: P1 & P2 directions + buttons 1..3 (active-low).
    [[nodiscard]] u16 read_in0() const noexcept {
        u16 val = 0xFFFFu;
        if (p1.right) val &= static_cast<u16>(~0x0001u);
        if (p1.left)  val &= static_cast<u16>(~0x0002u);
        if (p1.down)  val &= static_cast<u16>(~0x0004u);
        if (p1.up)    val &= static_cast<u16>(~0x0008u);
        if (p1.lp)    val &= static_cast<u16>(~0x0010u);
        if (p1.mp)    val &= static_cast<u16>(~0x0020u);
        if (p1.hp)    val &= static_cast<u16>(~0x0040u);

        if (p2.right) val &= static_cast<u16>(~0x0100u);
        if (p2.left)  val &= static_cast<u16>(~0x0200u);
        if (p2.down)  val &= static_cast<u16>(~0x0400u);
        if (p2.up)    val &= static_cast<u16>(~0x0800u);
        if (p2.lp)    val &= static_cast<u16>(~0x1000u);
        if (p2.mp)    val &= static_cast<u16>(~0x2000u);
        if (p2.hp)    val &= static_cast<u16>(~0x4000u);
        return val;
    }

    /// 0x804010: P1 buttons 4..6, P2 buttons 4..5 (active-low).
    [[nodiscard]] u16 read_in1() const noexcept {
        u16 val = 0xFFFFu;
        if (p1.lk) val &= static_cast<u16>(~0x0001u);
        if (p1.mk) val &= static_cast<u16>(~0x0002u);
        if (p1.hk) val &= static_cast<u16>(~0x0004u);
        if (p2.lk) val &= static_cast<u16>(~0x0010u);
        if (p2.mk) val &= static_cast<u16>(~0x0020u);
        return val;
    }

    /// 0x804020: Start/Coin/P2 HK (high byte 0x804020) + EEPROM DO/Test/Service (low byte 0x804021).
    /// Verified in recomp_out/: 000632 & 0782B6 (TEST = 0x804021 bit 1), 07809A & 0002B2 (SERVICE = 0x804021 bit 2).
    [[nodiscard]] u16 read_in2() const noexcept {
        u16 val = 0xFFFFu;
        if (p1.start) val &= static_cast<u16>(~0x0100u);
        if (p2.start) val &= static_cast<u16>(~0x0200u);
        if (p1.coin)  val &= static_cast<u16>(~0x1000u);
        if (p2.coin)  val &= static_cast<u16>(~0x2000u);
        if (p2.hk)    val &= static_cast<u16>(~0x4000u);
        if (!eeprom_do) val &= static_cast<u16>(~0x0001u);
        if (test)       val &= static_cast<u16>(~0x0002u);
        if (service)    val &= static_cast<u16>(~0x0004u);
        return val;
    }
};

} // namespace xmvsf::hal
