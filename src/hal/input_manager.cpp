#include "xmvsf/hal/input_manager.hpp"

#include <SDL2/SDL.h>

#include <cstdio>

namespace xmvsf::hal {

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
    bool assist_buttons_enabled) noexcept {
    if (!pad.connected) return;

    // 8-way direction: D-Pad OR Left Analog Stick
    if (pad.dpad_up    || pad.axis_ly < -stick_deadzone) dst.up = true;
    if (pad.dpad_down  || pad.axis_ly >  stick_deadzone) dst.down = true;
    if (pad.dpad_left  || pad.axis_lx < -stick_deadzone) dst.left = true;
    if (pad.dpad_right || pad.axis_lx >  stick_deadzone) dst.right = true;

    // Standard Capcom CPS-2 6-Button Fighting Game Layout:
    //   Punches: X = LP, Y = MP, RB = HP
    //   Kicks  : A = LK, B = MK, RT = HK
    if (pad.btn_x) dst.lp = true;
    if (pad.btn_y) dst.mp = true;
    if (pad.btn_rb) dst.hp = true;
    if (pad.btn_a) dst.lk = true;
    if (pad.btn_b) dst.mk = true;
    if (pad.trigger_r > trigger_threshold) dst.hk = true;

    if (assist_buttons_enabled) {
        // 3v3 MvC2 Mode: dedicated Assist 1 (LB) & Assist 2 (LT) buttons!
        if (pad.btn_lb) dst.assist1 = true;
        if (pad.trigger_l > trigger_threshold) dst.assist2 = true;
    } else {
        // Classic 2v2 Arcade Macros:
        //   LB = 3P (LP+MP+HP) for instant Hyper Combos / Dashes
        //   LT = 3K (LK+MK+HK) for instant 3K Hypers / Tag assists
        if (pad.btn_lb) {
            dst.lp = true;
            dst.mp = true;
            dst.hp = true;
        }
        if (pad.trigger_l > trigger_threshold) {
            dst.lk = true;
            dst.mk = true;
            dst.hk = true;
        }
    }

    if (pad.btn_start) dst.start = true;
    if (pad.btn_back)  dst.coin = true;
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
        snap.trigger_l  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        snap.trigger_r  = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        snap.btn_a      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A) != 0;
        snap.btn_b      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B) != 0;
        snap.btn_x      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_X) != 0;
        snap.btn_y      = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y) != 0;
        snap.btn_lb     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER) != 0;
        snap.btn_rb     = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) != 0;
        snap.btn_start  = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START) != 0;
        // Accept both Back/Select (b6) and Guide/Home (b8) as Coin/Select — many USB arcade sticks wire Coin to b8.
        snap.btn_back   = (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) != 0) ||
                          (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE) != 0);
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
        // Axes 0 & 1 (stick X/Y)
        const int naxes = SDL_JoystickNumAxes(joy);
        if (naxes >= 2) {
            snap.axis_lx = SDL_JoystickGetAxis(joy, 0);
            snap.axis_ly = SDL_JoystickGetAxis(joy, 1);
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
    }
    return snap;
}

void InputManager::poll(InputState& out_input) noexcept {
    PlayerInput p1{};
    PlayerInput p2{};

    // 1. 2-Player Keyboard Controls (active whenever SDL video/keyboard is active)
    const Uint8* ks = SDL_GetKeyboardState(nullptr);
    if (ks) {
        // Player 1 Keyboard: WASD + J/K/L (Punches) + U/I/O (Kicks) + 5 (Coin) + 1 (Start)
        p1.up    = ks[SDL_SCANCODE_W] != 0;
        p1.down  = ks[SDL_SCANCODE_S] != 0;
        p1.left  = ks[SDL_SCANCODE_A] != 0;
        p1.right = ks[SDL_SCANCODE_D] != 0;
        p1.lp    = ks[SDL_SCANCODE_J] != 0;
        p1.mp    = ks[SDL_SCANCODE_K] != 0;
        p1.hp    = ks[SDL_SCANCODE_L] != 0;
        p1.lk    = ks[SDL_SCANCODE_U] != 0;
        p1.mk    = ks[SDL_SCANCODE_I] != 0;
        p1.hk    = ks[SDL_SCANCODE_O] != 0;
        p1.coin    = ks[SDL_SCANCODE_5] != 0;
        p1.start   = ks[SDL_SCANCODE_1] != 0;
        p1.assist1 = ks[SDL_SCANCODE_Q] != 0;
        p1.assist2 = ks[SDL_SCANCODE_E] != 0;

        // Player 2 Keyboard: Arrows + Numpad 4/5/6 (Punches) + Numpad 1/2/3 (Kicks) + 6 (Coin) + 2 (Start)
        // Also supports Numpad 7/8/9 as alternative Punches and Numpad 0 / Period for Assist 1 / Assist 2
        p2.up      = ks[SDL_SCANCODE_UP] != 0;
        p2.down    = ks[SDL_SCANCODE_DOWN] != 0;
        p2.left    = ks[SDL_SCANCODE_LEFT] != 0;
        p2.right   = ks[SDL_SCANCODE_RIGHT] != 0;
        p2.lp      = (ks[SDL_SCANCODE_KP_4] != 0) || (ks[SDL_SCANCODE_KP_7] != 0);
        p2.mp      = (ks[SDL_SCANCODE_KP_5] != 0) || (ks[SDL_SCANCODE_KP_8] != 0);
        p2.hp      = (ks[SDL_SCANCODE_KP_6] != 0) || (ks[SDL_SCANCODE_KP_9] != 0);
        p2.lk      = ks[SDL_SCANCODE_KP_1] != 0;
        p2.mk      = ks[SDL_SCANCODE_KP_2] != 0;
        p2.hk      = ks[SDL_SCANCODE_KP_3] != 0;
        p2.coin    = ks[SDL_SCANCODE_6] != 0;
        p2.start   = ks[SDL_SCANCODE_2] != 0;
        p2.assist1 = ks[SDL_SCANCODE_KP_0] != 0;
        p2.assist2 = ks[SDL_SCANCODE_KP_PERIOD] != 0;

        out_input.test    = ks[SDL_SCANCODE_F2] != 0;
        out_input.service = ks[SDL_SCANCODE_9] != 0;
    }

    // 2. USB Gamepads / Arcade Fightsticks (OR-merged into P1 & P2)
    if (initialized_) {
        SDL_GameControllerUpdate();
        SDL_JoystickUpdate();

        const GamepadSnapshot pad0 = sample_slot(0);
        const GamepadSnapshot pad1 = sample_slot(1);

        if (!swap_pads_) {
            merge_gamepad_into_player(pad0, p1, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_);
            merge_gamepad_into_player(pad1, p2, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_);
        } else {
            merge_gamepad_into_player(pad0, p2, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_);
            merge_gamepad_into_player(pad1, p1, kDefaultStickDeadzone, kDefaultTriggerThreshold, assist_buttons_enabled_);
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

} // namespace xmvsf::hal
