#include "xmvsf/hal/input_manager.hpp"

#include <SDL2/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace xmvsf::hal {

const char* pad_control_name(PadControl ctrl) noexcept {
    switch (ctrl) {
        case PadControl::None:  return "NONE";
        case PadControl::A:     return "A";
        case PadControl::B:     return "B";
        case PadControl::X:     return "X";
        case PadControl::Y:     return "Y";
        case PadControl::LB:    return "LB";
        case PadControl::RB:    return "RB";
        case PadControl::LT:    return "LT";
        case PadControl::RT:    return "RT";
        case PadControl::Back:  return "BACK";
        case PadControl::Start: return "START";
        case PadControl::Guide:       return "GUIDE";
        case PadControl::L3:          return "L3";
        case PadControl::R3:          return "R3";
        case PadControl::DpadUp:      return "DPAD_UP";
        case PadControl::DpadDown:    return "DPAD_DOWN";
        case PadControl::DpadLeft:    return "DPAD_LEFT";
        case PadControl::DpadRight:   return "DPAD_RIGHT";
        case PadControl::LStickUp:    return "LS_UP";
        case PadControl::LStickDown:  return "LS_DOWN";
        case PadControl::LStickLeft:  return "LS_LEFT";
        case PadControl::LStickRight: return "LS_RIGHT";
        case PadControl::RStickUp:    return "RS_UP";
        case PadControl::RStickDown:  return "RS_DOWN";
        case PadControl::RStickLeft:  return "RS_LEFT";
        case PadControl::RStickRight: return "RS_RIGHT";
        case PadControl::Auto:        return "AUTO";
    }
    return "NONE";
}

PadControl parse_pad_control(std::string_view name, PadControl fallback) noexcept {
    std::string up;
    up.reserve(name.size());
    for (char c : name) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (up == "NONE")  return PadControl::None;
    if (up == "A")     return PadControl::A;
    if (up == "B")     return PadControl::B;
    if (up == "X")     return PadControl::X;
    if (up == "Y")     return PadControl::Y;
    if (up == "LB")    return PadControl::LB;
    if (up == "RB")    return PadControl::RB;
    if (up == "LT")    return PadControl::LT;
    if (up == "RT")    return PadControl::RT;
    if (up == "BACK" || up == "SELECT") return PadControl::Back;
    if (up == "START") return PadControl::Start;
    if (up == "GUIDE" || up == "HOME")  return PadControl::Guide;
    if (up == "L3")    return PadControl::L3;
    if (up == "R3")    return PadControl::R3;
    if (up == "DPAD_UP" || up == "DPADUP")       return PadControl::DpadUp;
    if (up == "DPAD_DOWN" || up == "DPADDOWN")   return PadControl::DpadDown;
    if (up == "DPAD_LEFT" || up == "DPADLEFT")   return PadControl::DpadLeft;
    if (up == "DPAD_RIGHT" || up == "DPADRIGHT") return PadControl::DpadRight;
    if (up == "LS_UP" || up == "LSUP")           return PadControl::LStickUp;
    if (up == "LS_DOWN" || up == "LSDOWN")       return PadControl::LStickDown;
    if (up == "LS_LEFT" || up == "LSLEFT")       return PadControl::LStickLeft;
    if (up == "LS_RIGHT" || up == "LSRIGHT")     return PadControl::LStickRight;
    if (up == "RS_UP" || up == "RSUP")           return PadControl::RStickUp;
    if (up == "RS_DOWN" || up == "RSDOWN")       return PadControl::RStickDown;
    if (up == "RS_LEFT" || up == "RSLEFT")       return PadControl::RStickLeft;
    if (up == "RS_RIGHT" || up == "RSRIGHT")     return PadControl::RStickRight;
    if (up == "AUTO")                            return PadControl::Auto;
    return fallback;
}

std::string key_scancode_name(int scancode) {
    if (scancode <= 0 || scancode >= static_cast<int>(SDL_NUM_SCANCODES)) {
        return "NONE";
    }
    switch (static_cast<SDL_Scancode>(scancode)) {
        case SDL_SCANCODE_UP:        return "UP";
        case SDL_SCANCODE_DOWN:      return "DOWN";
        case SDL_SCANCODE_LEFT:      return "LEFT";
        case SDL_SCANCODE_RIGHT:     return "RIGHT";
        case SDL_SCANCODE_SPACE:     return "SPACE";
        case SDL_SCANCODE_RETURN:    return "ENTER";
        case SDL_SCANCODE_KP_ENTER:  return "KPENTER";
        case SDL_SCANCODE_BACKSPACE: return "BKSP";
        case SDL_SCANCODE_LSHIFT:    return "LSHIFT";
        case SDL_SCANCODE_RSHIFT:    return "RSHIFT";
        case SDL_SCANCODE_LCTRL:     return "LCTRL";
        case SDL_SCANCODE_RCTRL:     return "RCTRL";
        case SDL_SCANCODE_LALT:      return "LALT";
        case SDL_SCANCODE_RALT:      return "RALT";
        case SDL_SCANCODE_KP_0:      return "KP0";
        case SDL_SCANCODE_KP_1:      return "KP1";
        case SDL_SCANCODE_KP_2:      return "KP2";
        case SDL_SCANCODE_KP_3:      return "KP3";
        case SDL_SCANCODE_KP_4:      return "KP4";
        case SDL_SCANCODE_KP_5:      return "KP5";
        case SDL_SCANCODE_KP_6:      return "KP6";
        case SDL_SCANCODE_KP_7:      return "KP7";
        case SDL_SCANCODE_KP_8:      return "KP8";
        case SDL_SCANCODE_KP_9:      return "KP9";
        case SDL_SCANCODE_KP_PERIOD: return "KP.";
        case SDL_SCANCODE_KP_PLUS:   return "KP+";
        case SDL_SCANCODE_KP_MINUS:  return "KP-";
        case SDL_SCANCODE_COMMA:     return ",";
        case SDL_SCANCODE_PERIOD:    return ".";
        case SDL_SCANCODE_SLASH:     return "/";
        case SDL_SCANCODE_SEMICOLON: return ";";
        case SDL_SCANCODE_APOSTROPHE:return "'";
        case SDL_SCANCODE_LEFTBRACKET:  return "[";
        case SDL_SCANCODE_RIGHTBRACKET: return "]";
        case SDL_SCANCODE_MINUS:     return "-";
        case SDL_SCANCODE_EQUALS:    return "=";
        default: break;
    }
    const char* raw = SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode));
    if (!raw || raw[0] == '\0') {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "SC%d", scancode);
        return buf;
    }
    std::string s(raw);
    for (char& ch : s) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    if (s.size() > 8u) {
        s.resize(8u);
    }
    return s;
}

int parse_key_scancode(std::string_view name, int fallback) noexcept {
    if (name.empty()) return fallback;
    std::string u;
    u.reserve(name.size());
    for (char ch : name) {
        u.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    if (u == "NONE" || u == "0") return 0;
    if (u == "UP")      return SDL_SCANCODE_UP;
    if (u == "DOWN")    return SDL_SCANCODE_DOWN;
    if (u == "LEFT")    return SDL_SCANCODE_LEFT;
    if (u == "RIGHT")   return SDL_SCANCODE_RIGHT;
    if (u == "SPACE")   return SDL_SCANCODE_SPACE;
    if (u == "ENTER" || u == "RETURN") return SDL_SCANCODE_RETURN;
    if (u == "KPENTER") return SDL_SCANCODE_KP_ENTER;
    if (u == "BKSP" || u == "BACKSPACE") return SDL_SCANCODE_BACKSPACE;
    if (u == "LSHIFT")  return SDL_SCANCODE_LSHIFT;
    if (u == "RSHIFT")  return SDL_SCANCODE_RSHIFT;
    if (u == "LCTRL")   return SDL_SCANCODE_LCTRL;
    if (u == "RCTRL")   return SDL_SCANCODE_RCTRL;
    if (u == "LALT")    return SDL_SCANCODE_LALT;
    if (u == "RALT")    return SDL_SCANCODE_RALT;
    if (u == "KP0")     return SDL_SCANCODE_KP_0;
    if (u == "KP1")     return SDL_SCANCODE_KP_1;
    if (u == "KP2")     return SDL_SCANCODE_KP_2;
    if (u == "KP3")     return SDL_SCANCODE_KP_3;
    if (u == "KP4")     return SDL_SCANCODE_KP_4;
    if (u == "KP5")     return SDL_SCANCODE_KP_5;
    if (u == "KP6")     return SDL_SCANCODE_KP_6;
    if (u == "KP7")     return SDL_SCANCODE_KP_7;
    if (u == "KP8")     return SDL_SCANCODE_KP_8;
    if (u == "KP9")     return SDL_SCANCODE_KP_9;
    if (u == "KP.")     return SDL_SCANCODE_KP_PERIOD;
    if (u == "KP+")     return SDL_SCANCODE_KP_PLUS;
    if (u == "KP-")     return SDL_SCANCODE_KP_MINUS;
    if (u == ",")       return SDL_SCANCODE_COMMA;
    if (u == ".")       return SDL_SCANCODE_PERIOD;
    if (u == "/")       return SDL_SCANCODE_SLASH;
    if (u == ";")       return SDL_SCANCODE_SEMICOLON;
    if (u == "'")       return SDL_SCANCODE_APOSTROPHE;
    if (u == "[")       return SDL_SCANCODE_LEFTBRACKET;
    if (u == "]")       return SDL_SCANCODE_RIGHTBRACKET;
    if (u == "-")       return SDL_SCANCODE_MINUS;
    if (u == "=")       return SDL_SCANCODE_EQUALS;
    if (u.size() > 2u && u[0] == 'S' && u[1] == 'C') {
        int val = 0;
        if (std::sscanf(u.c_str() + 2, "%d", &val) == 1 &&
            val > 0 && val < static_cast<int>(SDL_NUM_SCANCODES)) {
            return val;
        }
    }
    const SDL_Scancode sc = SDL_GetScancodeFromName(u.c_str());
    if (sc != SDL_SCANCODE_UNKNOWN) {
        return static_cast<int>(sc);
    }
    return fallback;
}

bool is_pad_control_pressed(
    const GamepadSnapshot& pad,
    PadControl ctrl,
    i16 trigger_threshold,
    i16 stick_deadzone) noexcept {
    switch (ctrl) {
        case PadControl::None:        return false;
        case PadControl::A:           return pad.btn_a;
        case PadControl::B:           return pad.btn_b;
        case PadControl::X:           return pad.btn_x;
        case PadControl::Y:           return pad.btn_y;
        case PadControl::LB:          return pad.btn_lb;
        case PadControl::RB:          return pad.btn_rb;
        case PadControl::LT:          return pad.trigger_l > trigger_threshold;
        case PadControl::RT:          return pad.trigger_r > trigger_threshold;
        case PadControl::Back:        return pad.btn_back;
        case PadControl::Start:       return pad.btn_start;
        case PadControl::Guide:       return pad.btn_guide;
        case PadControl::L3:          return pad.btn_l3;
        case PadControl::R3:          return pad.btn_r3;
        case PadControl::DpadUp:      return pad.dpad_up;
        case PadControl::DpadDown:    return pad.dpad_down;
        case PadControl::DpadLeft:    return pad.dpad_left;
        case PadControl::DpadRight:   return pad.dpad_right;
        case PadControl::LStickUp:    return pad.axis_ly < -stick_deadzone;
        case PadControl::LStickDown:  return pad.axis_ly >  stick_deadzone;
        case PadControl::LStickLeft:  return pad.axis_lx < -stick_deadzone;
        case PadControl::LStickRight: return pad.axis_lx >  stick_deadzone;
        case PadControl::RStickUp:    return pad.axis_ry < -stick_deadzone;
        case PadControl::RStickDown:  return pad.axis_ry >  stick_deadzone;
        case PadControl::RStickLeft:  return pad.axis_rx < -stick_deadzone;
        case PadControl::RStickRight: return pad.axis_rx >  stick_deadzone;
        case PadControl::Auto:        return false;
    }
    return false;
}

void sanitize_socd(PlayerInput& p) noexcept {
    if (p.left && p.right) {
        p.left = false;
        p.right = false;
    }
    if (p.up && p.down) {
        p.up = false;
        p.down = false;
    }
}

void merge_gamepad_into_player(
    const GamepadSnapshot& pad,
    PlayerInput& dst,
    i16 stick_deadzone,
    i16 trigger_threshold,
    bool assist_buttons_enabled,
    const GamepadButtonMap* map) noexcept {
    if (!pad.connected) return;

    const GamepadButtonMap def = GamepadButtonMap::default_capcom();
    const GamepadButtonMap& m = map ? *map : def;

    auto pressed = [&](GameButtonAction act) noexcept -> bool {
        return is_pad_control_pressed(pad, m.get(act), trigger_threshold, stick_deadzone);
    };

    // 8-way direction: AUTO accepts D-Pad OR Left Analog Stick; custom bindings accept any PadControl
    const auto dir_pressed = [&](GameButtonAction act, bool auto_dpad, bool auto_lstick) noexcept -> bool {
        const PadControl ctrl = m.get(act);
        if (ctrl == PadControl::Auto) {
            return auto_dpad || auto_lstick;
        }
        return is_pad_control_pressed(pad, ctrl, trigger_threshold, stick_deadzone);
    };
    if (dir_pressed(GameButtonAction::Up,    pad.dpad_up,    pad.axis_ly < -stick_deadzone)) dst.up = true;
    if (dir_pressed(GameButtonAction::Down,  pad.dpad_down,  pad.axis_ly >  stick_deadzone)) dst.down = true;
    if (dir_pressed(GameButtonAction::Left,  pad.dpad_left,  pad.axis_lx < -stick_deadzone)) dst.left = true;
    if (dir_pressed(GameButtonAction::Right, pad.dpad_right, pad.axis_lx >  stick_deadzone)) dst.right = true;

    if (pressed(GameButtonAction::Lp)) dst.lp = true;
    if (pressed(GameButtonAction::Mp)) dst.mp = true;
    if (pressed(GameButtonAction::Hp)) dst.hp = true;
    if (pressed(GameButtonAction::Lk)) dst.lk = true;
    if (pressed(GameButtonAction::Mk)) dst.mk = true;
    if (pressed(GameButtonAction::Hk)) dst.hk = true;

    if (assist_buttons_enabled) {
        // 3v3 MvC2 Mode: dedicated Assist 1 (LB) & Assist 2 (LT) buttons!
        if (pressed(GameButtonAction::Assist1)) dst.assist1 = true;
        if (pressed(GameButtonAction::Assist2)) dst.assist2 = true;
    } else {
        // Classic 2v2 Arcade Macros: Assist1 (LB) = 3P, Assist2 (LT) = 3K.
        // Also keep assist1/assist2 set so Training Mode input history displays A1/A2 even
        // when AirDashSystem swallows LP+MP+HP during an air dash (Mvc2TeamSystem is off in 2v2).
        if (pressed(GameButtonAction::Assist1)) {
            dst.lp = true;
            dst.mp = true;
            dst.hp = true;
            dst.assist1 = true;
        }
        if (pressed(GameButtonAction::Assist2)) {
            dst.lk = true;
            dst.mk = true;
            dst.hk = true;
            dst.assist2 = true;
        }
    }

    if (pressed(GameButtonAction::Start)) dst.start = true;
    if (pressed(GameButtonAction::Coin))  dst.coin = true;

    // Arcade fightstick convenience: if Coin is still bound to Back and Guide isn't explicitly
    // bound to another action, accept Guide/Home (b8) as Coin too.
    if (m.get(GameButtonAction::Coin) == PadControl::Back && pad.btn_guide) {
        bool guide_bound = false;
        for (const PadControl c : m.bindings) {
            if (c == PadControl::Guide) {
                guide_bound = true;
                break;
            }
        }
        if (!guide_bound) dst.coin = true;
    }
}

InputManager::~InputManager() {
    shutdown();
}

bool InputManager::init(std::string& error_out) {
    if (initialized_) return true;

    // Allow gamepad polling even when SDL manages joystick events
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");

    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        error_out = std::string("SDL_InitSubSystem(GAMECONTROLLER|JOYSTICK) failed: ") + SDL_GetError();
        return false;
    }

#ifdef __linux__
    // Fix outdated SDL2 Linux GameControllerDB mapping for Xbox 360 Wireless Receiver (045e:02a1):
    // Modern Linux xpad emits BTN_DPAD_UP/DOWN/LEFT/RIGHT (0x220..0x223 -> b11/b12/b13/b14),
    // whereas older SDL2 DB entries mapped b11=left, b12=right, b13=up, b14=down.
    static constexpr const char* kLinuxX360WirelessMappings[] = {
        "0300a81c5e040000a102000000010000,X360 Wireless Controller,a:b0,b:b1,back:b6,dpdown:b12,dpleft:b13,dpright:b14,dpup:b11,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:Linux",
        "030000005e040000a102000000010000,X360 Wireless Controller,a:b0,b:b1,back:b6,dpdown:b12,dpleft:b13,dpright:b14,dpup:b11,guide:b8,leftshoulder:b4,leftstick:b9,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,x:b2,y:b3,platform:Linux",
    };
    for (const char* mapping : kLinuxX360WirelessMappings) {
        (void)SDL_GameControllerAddMapping(mapping);
    }
#endif

    SDL_GameControllerEventState(SDL_ENABLE);
    SDL_JoystickEventState(SDL_ENABLE);
    initialized_ = true;

    scan_existing_devices();
    return true;
}

void InputManager::shutdown() noexcept {
    if (!initialized_) return;
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        close_slot(i);
    }
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK);
    initialized_ = false;
}

void InputManager::scan_existing_devices() noexcept {
    const int num = SDL_NumJoysticks();
    for (int i = 0; i < num; ++i) {
        try_open_device(i);
    }
}

bool InputManager::has_instance_id(int instance_id) const noexcept {
    for (const auto& s : slots_) {
        if ((s.controller != nullptr || s.joystick != nullptr) && s.instance_id == instance_id) {
            return true;
        }
    }
    return false;
}

int InputManager::find_free_slot() const noexcept {
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        if (slots_[i].controller == nullptr && slots_[i].joystick == nullptr) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void InputManager::try_open_device(int device_index) noexcept {
    if (!initialized_ || device_index < 0) return;

    const SDL_JoystickID inst_id = SDL_JoystickGetDeviceInstanceID(device_index);
    if (inst_id >= 0 && has_instance_id(inst_id)) {
        return; // Already open (prevents duplicate opens from JOY + CONTROLLER events)
    }

    const int slot_idx = find_free_slot();
    if (slot_idx < 0) return;

    auto& slot = slots_[static_cast<std::size_t>(slot_idx)];
    const int player_num = swap_pads_ ? (2 - slot_idx) : (slot_idx + 1);

    if (SDL_IsGameController(device_index)) {
        SDL_GameController* gc = SDL_GameControllerOpen(device_index);
        if (!gc) return;
        SDL_Joystick* joy = SDL_GameControllerGetJoystick(gc);
        slot.controller = gc;
        slot.joystick = nullptr;
        slot.instance_id = joy ? SDL_JoystickInstanceID(joy) : inst_id;
        const char* raw_name = SDL_GameControllerName(gc);
        slot.name = raw_name ? raw_name : "USB GameController";
        slot.is_game_controller = true;
        std::printf("[Input] P%d USB Gamepad connected: %s (GameController)\n",
                    player_num, slot.name.c_str());
    } else {
        SDL_Joystick* joy = SDL_JoystickOpen(device_index);
        if (!joy) return;
        slot.controller = nullptr;
        slot.joystick = joy;
        slot.instance_id = SDL_JoystickInstanceID(joy);
        const char* raw_name = SDL_JoystickName(joy);
        slot.name = raw_name ? raw_name : "Generic USB Joystick";
        slot.is_game_controller = false;
        std::printf("[Input] P%d USB Joystick connected: %s (Raw HID %d btns / %d axes)\n",
                    player_num, slot.name.c_str(),
                    SDL_JoystickNumButtons(joy), SDL_JoystickNumAxes(joy));
    }
}

void InputManager::close_slot(std::size_t slot_idx) noexcept {
    if (slot_idx >= kMaxSlots) return;
    auto& slot = slots_[slot_idx];
    if (slot.controller) {
        SDL_GameControllerClose(slot.controller);
        slot.controller = nullptr;
    }
    if (slot.joystick) {
        SDL_JoystickClose(slot.joystick);
        slot.joystick = nullptr;
    }
    slot.instance_id = -1;
    slot.name.clear();
    slot.is_game_controller = false;
}

void InputManager::close_by_instance_id(int instance_id) noexcept {
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        if ((slots_[i].controller != nullptr || slots_[i].joystick != nullptr) &&
            slots_[i].instance_id == instance_id) {
            const int player_num = swap_pads_ ? (2 - static_cast<int>(i)) : (static_cast<int>(i) + 1);
            std::printf("[Input] P%d USB Controller disconnected: %s\n",
                        player_num, slots_[i].name.c_str());
            close_slot(i);
            return;
        }
    }
}

void InputManager::handle_sdl_event(const SDL_Event& ev) noexcept {
    if (!initialized_) return;
    switch (ev.type) {
        case SDL_CONTROLLERDEVICEADDED:
            try_open_device(ev.cdevice.which);
            break;
        case SDL_CONTROLLERDEVICEREMOVED:
            close_by_instance_id(ev.cdevice.which);
            break;
        case SDL_JOYDEVICEADDED:
            try_open_device(ev.jdevice.which);
            break;
        case SDL_JOYDEVICEREMOVED:
            close_by_instance_id(ev.jdevice.which);
            break;
        default:
            break;
    }
}

void InputManager::toggle_swap_pads() noexcept {
    swap_pads_ = !swap_pads_;
    std::printf("[Input] Gamepad assignment swapped: Slot 0 -> P%d, Slot 1 -> P%d\n",
                swap_pads_ ? 2 : 1, swap_pads_ ? 1 : 2);
}

GamepadSnapshot InputManager::sample_slot(std::size_t slot_idx) const noexcept {
    GamepadSnapshot snap{};
    if (slot_idx >= kMaxSlots) return snap;
    const auto& slot = slots_[slot_idx];

    if (slot.controller) {
        SDL_GameController* gc = slot.controller;
        snap.connected  = true;
        snap.dpad_up    = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP) != 0;
        snap.dpad_down  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN) != 0;
        snap.dpad_left  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT) != 0;
        snap.dpad_right = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) != 0;
        // Also OR-merge physical Hat 0 if exposed (handles controllers/drivers that emit ABS_HAT0X/Y)
        if (SDL_Joystick* joy = SDL_GameControllerGetJoystick(gc); joy && SDL_JoystickNumHats(joy) > 0) {
            const Uint8 hat = SDL_JoystickGetHat(joy, 0);
            if (hat & SDL_HAT_UP)    snap.dpad_up = true;
            if (hat & SDL_HAT_DOWN)  snap.dpad_down = true;
            if (hat & SDL_HAT_LEFT)  snap.dpad_left = true;
            if (hat & SDL_HAT_RIGHT) snap.dpad_right = true;
        }
        snap.axis_lx    = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX);
        snap.axis_ly    = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
        snap.axis_rx    = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX);
        snap.axis_ry    = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY);
        snap.trigger_l  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        snap.trigger_r  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        snap.btn_a      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A) != 0;
        snap.btn_b      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B) != 0;
        snap.btn_x      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X) != 0;
        snap.btn_y      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y) != 0;
        snap.btn_lb     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) != 0;
        snap.btn_rb     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) != 0;
        snap.btn_start  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START) != 0;
        snap.btn_back   = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) != 0;
        snap.btn_guide  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE) != 0;
        snap.btn_l3     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSTICK) != 0;
        snap.btn_r3     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSTICK) != 0;
    } else if (slot.joystick) {
        SDL_Joystick* joy = slot.joystick;
        snap.connected = true;

        // Hat 0 (D-Pad on generic USB arcade sticks & HID pads)
        if (SDL_JoystickNumHats(joy) > 0) {
            const Uint8 hat = SDL_JoystickGetHat(joy, 0);
            snap.dpad_up    = (hat & SDL_HAT_UP) != 0;
            snap.dpad_down  = (hat & SDL_HAT_DOWN) != 0;
            snap.dpad_left  = (hat & SDL_HAT_LEFT) != 0;
            snap.dpad_right = (hat & SDL_HAT_RIGHT) != 0;
        }
        // Axes 0 & 1 (left stick X/Y) + Axes 2 & 3 (right stick X/Y if present)
        const int naxes = SDL_JoystickNumAxes(joy);
        if (naxes >= 2) {
            snap.axis_lx = SDL_JoystickGetAxis(joy, 0);
            snap.axis_ly = SDL_JoystickGetAxis(joy, 1);
        }
        if (naxes >= 4) {
            snap.axis_rx = SDL_JoystickGetAxis(joy, 2);
            snap.axis_ry = SDL_JoystickGetAxis(joy, 3);
        }
        // Standard 10-button USB arcade / HID layout fallback
        const int nbtns = SDL_JoystickNumButtons(joy);
        auto btn = [&](int idx) noexcept -> bool {
            return (idx < nbtns) && (SDL_JoystickGetButton(joy, idx) != 0);
        };
        snap.btn_a     = btn(0); // LK
        snap.btn_b     = btn(1); // MK
        snap.btn_x     = btn(2); // LP
        snap.btn_y     = btn(3); // MP
        snap.btn_lb    = btn(4); // 3P macro
        snap.btn_rb    = btn(5); // HP
        snap.trigger_l = btn(6) ? 32767 : 0; // 3K macro
        snap.trigger_r = btn(7) ? 32767 : 0; // HK
        snap.btn_back  = btn(8); // Coin / Select
        snap.btn_start = btn(9); // Start
        snap.btn_guide = btn(10);
        snap.btn_l3    = btn(11);
        snap.btn_r3    = btn(12);
    }
    return snap;
}

void InputManager::poll(InputState& out_input) noexcept {
    PlayerInput p1{};
    PlayerInput p2{};

    // 1. 2-Player Keyboard Controls (remappable per player via Pause Menu -> Controls)
    int num_keys = 0;
    const Uint8* ks = SDL_GetKeyboardState(&num_keys);
    if (ks && num_keys > 0) {
        auto key_down = [&](int sc) noexcept -> bool {
            return sc > 0 && sc < num_keys && ks[sc] != 0;
        };
        auto poll_kb = [&](const KeyboardButtonMap& km, const KeyboardButtonMap* exclude, PlayerInput& dst) noexcept {
            auto kdown = [&](KeyAction act) noexcept -> bool {
                const int sc = km.get(act);
                if (exclude && exclude->uses_scancode(sc)) return false;
                return key_down(sc);
            };
            dst.up      = kdown(KeyAction::Up);
            dst.down    = kdown(KeyAction::Down);
            dst.left    = kdown(KeyAction::Left);
            dst.right   = kdown(KeyAction::Right);
            dst.lp      = kdown(KeyAction::Lp);
            dst.mp      = kdown(KeyAction::Mp);
            dst.hp      = kdown(KeyAction::Hp);
            dst.lk      = kdown(KeyAction::Lk);
            dst.mk      = kdown(KeyAction::Mk);
            dst.hk      = kdown(KeyAction::Hk);
            if (assist_buttons_enabled_) {
                // 3v3 MvC2 Mode: dedicated Assist 1 (LB) & Assist 2 (LT) buttons
                dst.assist1 = kdown(KeyAction::Assist1);
                dst.assist2 = kdown(KeyAction::Assist2);
            } else {
                // Classic 2v2 Arcade Macros: Assist1 (LB) = 3P (Dash / Advancing Guard), Assist2 (LT) = 3K (Super Jump).
                // Keep assist1/assist2 set so Training Mode input history displays A1/A2 during 2v2 air dash!
                if (kdown(KeyAction::Assist1)) {
                    dst.lp = true;
                    dst.mp = true;
                    dst.hp = true;
                    dst.assist1 = true;
                }
                if (kdown(KeyAction::Assist2)) {
                    dst.lk = true;
                    dst.mk = true;
                    dst.hk = true;
                    dst.assist2 = true;
                }
            }
            dst.start   = kdown(KeyAction::Start);
            dst.coin    = kdown(KeyAction::Coin);
        };
        poll_kb(key_maps_[0], nullptr, p1);
        poll_kb(key_maps_[1], &key_maps_[0], p2);

        out_input.test    = key_down(SDL_SCANCODE_F2);
        out_input.service = key_down(SDL_SCANCODE_9);
    }

    // 2. USB Gamepads / Arcade Fightsticks (OR-merged into P1 & P2)
    if (initialized_) {
        SDL_GameControllerUpdate();
        SDL_JoystickUpdate();

        const GamepadSnapshot pad0 = sample_slot(0);
        const GamepadSnapshot pad1 = sample_slot(1);

        if (!swap_pads_) {
            merge_gamepad_into_player(pad0, p1, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_, &button_maps_[0]);
            merge_gamepad_into_player(pad1, p2, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_, &button_maps_[1]);
        } else {
            merge_gamepad_into_player(pad0, p2, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_, &button_maps_[1]);
            merge_gamepad_into_player(pad1, p1, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_, &button_maps_[0]);
        }
    }

    // 3. Tournament SOCD cleaning (neutralizes simultaneous Left+Right or Up+Down)
    sanitize_socd(p1);
    sanitize_socd(p2);

    out_input.p1 = p1;
    out_input.p2 = p2;
}

std::vector<std::string> InputManager::connected_summary() const {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        if (slots_[i].controller || slots_[i].joystick) {
            const int player_num = swap_pads_ ? (2 - static_cast<int>(i)) : (static_cast<int>(i) + 1);
            out.push_back("P" + std::to_string(player_num) + ": " + slots_[i].name +
                          (slots_[i].is_game_controller ? " [GameController]" : " [Raw USB Joystick]"));
        }
    }
    return out;
}

std::size_t InputManager::connected_count() const noexcept {
    std::size_t c = 0;
    for (const auto& s : slots_) {
        if (s.controller || s.joystick) ++c;
    }
    return c;
}

namespace {

[[nodiscard]] u32 sample_pad_control_mask(
    const GamepadSnapshot& pad, i16 trigger_threshold, i16 stick_deadzone) noexcept {
    if (!pad.connected) return 0u;
    u32 mask = 0u;
    for (u8 i = 1u; i <= static_cast<u8>(PadControl::RStickRight); ++i) {
        if (is_pad_control_pressed(pad, static_cast<PadControl>(i), trigger_threshold, stick_deadzone)) {
            mask |= (u32{1u} << i);
        }
    }
    return mask;
}

} // namespace

void InputManager::begin_button_capture(int player_idx) noexcept {
    if (!initialized_) return;
    SDL_GameControllerUpdate();
    SDL_JoystickUpdate();
    const std::size_t p = static_cast<std::size_t>(player_idx & 1);
    const std::size_t slot = swap_pads_ ? (1u - p) : p;
    capture_prev_mask_[p] = sample_pad_control_mask(
        sample_slot(slot), kDefaultTriggerThreshold, kDefaultStickDeadzone);
}

PadControl InputManager::poll_pressed_control(int player_idx) noexcept {
    if (!initialized_) return PadControl::None;
    SDL_GameControllerUpdate();
    SDL_JoystickUpdate();
    const std::size_t p = static_cast<std::size_t>(player_idx & 1);
    const std::size_t slot = swap_pads_ ? (1u - p) : p;
    const u32 cur = sample_pad_control_mask(
        sample_slot(slot), kDefaultTriggerThreshold, kDefaultStickDeadzone);
    const u32 rising = cur & ~capture_prev_mask_[p];
    capture_prev_mask_[p] = cur;
    if (rising == 0u) return PadControl::None;
    for (u8 i = 1u; i <= static_cast<u8>(PadControl::RStickRight); ++i) {
        if ((rising & (u32{1u} << i)) != 0u) {
            return static_cast<PadControl>(i);
        }
    }
    return PadControl::None;
}

} // namespace xmvsf::hal
