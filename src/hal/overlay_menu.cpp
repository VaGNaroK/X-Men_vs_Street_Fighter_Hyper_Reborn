#include "xmvsf/hal/overlay_menu.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace xmvsf::hal {

namespace {

// Compact 8x8 monochrome ASCII bitmap font (32..95, uppercase + digits + punctuation)
// 1 byte per row, MSB = leftmost pixel.
struct Glyph8 {
    char ch;
    std::array<u8, 8> rows;
};

constexpr std::array<Glyph8, 56> kFont8x8 = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'!', {0x18,0x18,0x18,0x18,0x18,0x00,0x18,0x00}},
    {'%', {0x62,0x64,0x08,0x10,0x26,0x46,0x00,0x00}},
    {'(', {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}},
    {')', {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}},
    {'+', {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}},
    {',', {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}},
    {'-', {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}},
    {'/', {0x02,0x04,0x08,0x10,0x20,0x40,0x00,0x00}},
    {'0', {0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00}},
    {'1', {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}},
    {'2', {0x3C,0x66,0x06,0x1C,0x30,0x60,0x7E,0x00}},
    {'3', {0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}},
    {'4', {0x0C,0x1C,0x3C,0x6C,0x7E,0x0C,0x0C,0x00}},
    {'5', {0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}},
    {'6', {0x3C,0x60,0x7C,0x66,0x66,0x66,0x3C,0x00}},
    {'7', {0x7E,0x66,0x0C,0x18,0x18,0x18,0x18,0x00}},
    {'8', {0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}},
    {'9', {0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00}},
    {':', {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}},
    {'<', {0x0E,0x1C,0x38,0x70,0x38,0x1C,0x0E,0x00}},
    {'=', {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}},
    {'>', {0x70,0x38,0x1C,0x0E,0x1C,0x38,0x70,0x00}},
    {'[', {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}},
    {']', {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}},
    {'_', {0x00,0x00,0x00,0x00,0x00,0x00,0x7E,0x00}},
    {'|', {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00}},
    {'A', {0x3C,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}},
    {'B', {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}},
    {'C', {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}},
    {'D', {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}},
    {'E', {0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00}},
    {'F', {0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00}},
    {'G', {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00}},
    {'H', {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}},
    {'I', {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}},
    {'J', {0x1E,0x0C,0x0C,0x0C,0x6C,0x6C,0x38,0x00}},
    {'K', {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}},
    {'L', {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}},
    {'M', {0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00}},
    {'N', {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}},
    {'O', {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}},
    {'P', {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}},
    {'Q', {0x3C,0x66,0x66,0x66,0x6A,0x6C,0x36,0x00}},
    {'R', {0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}},
    {'S', {0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}},
    {'T', {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}},
    {'U', {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}},
    {'V', {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}},
    {'W', {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}},
    {'X', {0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}},
    {'Y', {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}},
    {'Z', {0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}},
    {'#', {0x24,0x7E,0x24,0x24,0x7E,0x24,0x00,0x00}},
    {'*', {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}},
}};

const std::array<u8, 8>& find_glyph(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kFont8x8) {
        if (g.ch == ch) return g.rows;
    }
    return kFont8x8[0].rows;
}

struct Color {
    u8 r, g, b, a;
};

void blend_pixel(std::vector<u8>& buf, int w, int h, int x, int y, Color c) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || c.a == 0) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4u;
    if (c.a == 255u || buf[off + 3u] == 0u) {
        buf[off + 0u] = c.r;
        buf[off + 1u] = c.g;
        buf[off + 2u] = c.b;
        buf[off + 3u] = c.a;
        return;
    }
    const u32 sa = c.a;
    const u32 inv = 255u - sa;
    buf[off + 0u] = static_cast<u8>((c.r * sa + buf[off + 0u] * inv) / 255u);
    buf[off + 1u] = static_cast<u8>((c.g * sa + buf[off + 1u] * inv) / 255u);
    buf[off + 2u] = static_cast<u8>((c.b * sa + buf[off + 2u] * inv) / 255u);
    buf[off + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (buf[off + 3u] * inv) / 255u));
}

void fill_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    const int x1 = std::min(w, x0 + rw);
    const int y1 = std::min(h, y0 + rh);
    for (int y = std::max(0, y0); y < y1; ++y) {
        for (int x = std::max(0, x0); x < x1; ++x) {
            blend_pixel(buf, w, h, x, y, c);
        }
    }
}

void stroke_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    fill_rect(buf, w, h, x0, y0, rw, 1, c);
    fill_rect(buf, w, h, x0, y0 + rh - 1, rw, 1, c);
    fill_rect(buf, w, h, x0, y0, 1, rh, c);
    fill_rect(buf, w, h, x0 + rw - 1, y0, 1, rh, c);
}

void draw_text(
    std::vector<u8>& buf,
    int w,
    int h,
    int x,
    int y,
    const std::string& text,
    Color fg,
    bool shadow = true) noexcept {
    int cx = x;
    const Color sh{8, 10, 18, 220};
    for (char ch : text) {
        const auto& rows = find_glyph(ch);
        for (int ry = 0; ry < 8; ++ry) {
            const u8 bits = rows[static_cast<std::size_t>(ry)];
            for (int rx = 0; rx < 8; ++rx) {
                if ((bits & (0x80u >> rx)) != 0) {
                    if (shadow) blend_pixel(buf, w, h, cx + rx + 1, y + ry + 1, sh);
                    blend_pixel(buf, w, h, cx + rx, y + ry, fg);
                }
            }
        }
        cx += 8;
    }
}

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// ============================================================================
// Multi-Language UI String Table (EN / PT / ES / FR / DE / IT)
// ============================================================================
struct UiStrings {
    const char* code;
    const char* lang_value;
    const char* hold_start;
    const char* header_main;
    const char* footer_main;
    const char* header_btn_p1;
    const char* header_btn_p2;
    const char* footer_btn;
    const char* footer_capture;
    const char* press_btn_prompt;
    const char* toast_settings_saved;
    const char* toast_saved_frame;
    const char* toast_loaded_frame;
    const char* toast_no_savestate;
    const char* toast_shot_saved;
    const char* toast_p1_reset;
    const char* toast_p2_reset;
    const char* toast_cap_cancel;
    const char* toast_bound_prefix;
    const char* toast_cap_timeout;
    // Main menu labels (22 items)
    const char* m_resume;
    const char* m_language;
    const char* m_filter;
    const char* m_crt;
    const char* m_aspect;
    const char* m_display;
    const char* m_resolution;
    const char* m_audio;
    const char* m_gamepads;
    const char* m_btn_config;
    const char* m_secret_roster;
    const char* m_secret_boost;
    const char* m_parry;
    const char* m_training;
    const char* m_train_disp;
    const char* m_team_mode;
    const char* m_save_state;
    const char* m_load_state;
    const char* m_screenshot;
    const char* m_test_menu;
    const char* m_reset;
    const char* m_quit;
    // Main menu value strings
    const char* v_off;
    const char* v_fullscreen;
    const char* v_windowed;
    const char* v_muted;
    const char* v_audio_on;
    const char* v_pad_swap;
    const char* v_pad_norm;
    const char* v_edit_pads;
    const char* v_sec_on;
    const char* v_off_arcade;
    const char* v_disabled;
    const char* v_bst_on;
    const char* v_off_normal;
    const char* v_parry_easy;
    const char* v_parry_classic;
    const char* v_trn_p2;
    const char* v_trn_full;
    const char* v_trn_off;
    const char* v_tdsp_all;
    const char* v_tdsp_box;
    const char* v_tdsp_inp;
    const char* v_tdsp_min;
    const char* v_capture;
    const char* v_empty;
    const char* v_frame_prefix;
    const char* v_save_ppm;
    const char* v_hw_f2;
    const char* v_reboot;
    const char* v_exit;
    // Button Config sub-menu labels (13 items)
    const char* b_edit_player;
    const char* b_player1;
    const char* b_player2;
    const char* b_lp;
    const char* b_mp;
    const char* b_hp;
    const char* b_lk;
    const char* b_mk;
    const char* b_hk;
    const char* b_a1;
    const char* b_a2;
    const char* b_start;
    const char* b_coin;
    const char* b_reset;
    const char* b_back;
};

constexpr std::array<UiStrings, kUiLanguageCount> kUiStrings = {{
    // 0: ENGLISH
    {
        "en", "< ENGLISH >",
        "HOLD START: MENU",
        "X-MEN VS. SF - QUICK MENU",
        "UP/DN:NAV LT/RT:SET A/ENT:OK B/ESC:EXIT",
        "BUTTON CONFIG - PLAYER 1",
        "BUTTON CONFIG - PLAYER 2",
        "ENT/A:BIND LT/RT:CYCLE B/ESC:BACK",
        "PRESS ANY PAD BUTTON (ESC: CANCEL)",
        "[PRESS BTN...]",
        "SETTINGS SAVED", "SAVED FRAME ", "LOADED FRAME ", "NO SAVE STATE YET", "SHOT SAVED!",
        "P1 BUTTONS RESET", "P2 BUTTONS RESET", "CAPTURE CANCELLED", "BOUND -> ", "CAPTURE TIMEOUT",
        "RESUME GAME", "LANGUAGE", "VIDEO FILTER", "CRT SHADER", "ASPECT RATIO",
        "DISPLAY MODE", "RESOLUTION", "QSOUND AUDIO", "USB GAMEPADS", "BUTTON CONFIG",
        "SECRET ROSTER", "SECRET BOOST", "SF3 PARRY", "TRAINING MODE", "TRAIN DISPLAY",
        "TEAM MODE", "SAVE STATE (F5)", "LOAD STATE (F7)", "SCREENSHOT", "CPS-2 TEST MENU",
        "RESET GAME", "QUIT TO DESKTOP",
        "< OFF >", "< FULLSCREEN >", "< WINDOWED >", "< MUTED >", "< ON (48KHZ) >",
        "< SWAPPED P2/P1 >", "< NORMAL P1/P2 >", "EDIT P1/P2 >",
        "< ON (AKUMA L/R) >", "< OFF (ARCADE) >", "DISABLED", "< ON (+DMG/SPD) >", "< OFF (NORMAL) >",
        "< EASY (10F) >", "< CLASSIC (5F) >", "< P2 INF + TIME >", "< FULL HP+SUPER >",
        "TRAINING OFF", "< ALL + HITBOX >", "< HITBOX ONLY >", "< INP + FRAMEDATA >", "< MINIMAL >",
        "CAPTURE", "EMPTY", "FRAME ", "SAVE PPM", "HARDWARE F2", "REBOOT CPS-2", "EXIT",
        "EDIT PLAYER", "< PLAYER 1 >", "< PLAYER 2 >",
        "LIGHT PUNCH", "MEDIUM PUNCH", "HEAVY PUNCH",
        "LIGHT KICK", "MEDIUM KICK", "HEAVY KICK",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "COIN / SELECT",
        "RESET DEFAULTS", "BACK TO MENU",
    },
    // 1: PORTUGUES
    {
        "pt", "< PORTUGUES >",
        "SEGURE START: MENU",
        "X-MEN VS. SF - MENU RAPIDO",
        "C/B:NAV E/D:AJUSTE A/ENT:OK B/ESC:SAIR",
        "CONFIG BOTOES - JOGADOR 1",
        "CONFIG BOTOES - JOGADOR 2",
        "ENT/A:MAPEAR E/D:MUDAR B/ESC:VOLTAR",
        "APERTE UM BOTAO DO CONTROLE (ESC:S)",
        "[APERTE BTN..]",
        "CONFIG SALVA!", "FRAME SALVO ", "FRAME CARREG ", "SEM SAVE STATE", "FOTO SALVA!",
        "P1 BOTOES PADRAO", "P2 BOTOES PADRAO", "CAPTURA CANCELADA", "MAPEADO -> ", "TEMPO ESGOTADO",
        "CONTINUAR JOGO", "IDIOMA", "FILTRO VIDEO", "FILTRO CRT", "PROPORCAO",
        "MODO TELA", "RESOLUCAO", "AUDIO QSOUND", "CONTROLES USB", "CONFIG BOTOES",
        "PERS. SECRETOS", "BONUS SECRETOS", "PARRY SF3", "MODO TREINO", "HUD TREINO",
        "MODO EQUIPE", "SALVAR (F5)", "CARREGAR (F7)", "CAPTURAR TELA", "MENU TESTE CPS2",
        "REINICIAR JOGO", "SAIR DO JOGO",
        "< DESLIGADO >", "< TELA CHEIA >", "< JANELA >", "< MUDO >", "< LIG (48KHZ) >",
        "< INVERT. P2/P1 >", "< NORMAL P1/P2 >", "EDITAR P1/P2 >",
        "< LIG (AKUMA E/D) >", "< DESL (ARCADE) >", "DESATIVADO", "< LIG (+DANO/VEL) >", "< DESL (NORMAL) >",
        "< FACIL (10F) >", "< CLASSICO (5F) >", "< P2 INF + TEMPO >", "< VIDA+SUPER INF >",
        "TREINO DESL.", "< TUDO + HITBOX >", "< SO HITBOX >", "< INP + FRAMEDATA >", "< MINIMO >",
        "SALVAR", "VAZIO", "FRAME ", "SALVAR PPM", "HARDWARE F2", "REINIC. CPS-2", "SAIR",
        "EDITAR JOGADOR", "< JOGADOR 1 >", "< JOGADOR 2 >",
        "SOCO FRACO", "SOCO MEDIO", "SOCO FORTE",
        "CHUTE FRACO", "CHUTE MEDIO", "CHUTE FORTE",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "FICHA / SELECT",
        "RESTAURAR PADRAO", "VOLTAR AO MENU",
    },
    // 2: ESPANOL
    {
        "es", "< ESPANOL >",
        "MANTEN START: MENU",
        "X-MEN VS. SF - MENU RAPIDO",
        "AR/AB:NAV I/D:CAMB A/ENT:OK B/ESC:SALIR",
        "CONFIG BOTONES - JUGADOR 1",
        "CONFIG BOTONES - JUGADOR 2",
        "ENT/A:ASIG I/D:CAMB B/ESC:VOLVER",
        "PULSA UN BOTON DEL MANDO (ESC:CANC)",
        "[PULSA BTN...]",
        "AJUSTES GUARDADOS", "FRAME GUARD. ", "FRAME CARG. ", "SIN ESTADO GUARD.", "CAPTURA GUARDADA!",
        "P1 BOTONES DEF.", "P2 BOTONES DEF.", "CAPTURA CANCELADA", "ASIGNADO -> ", "TIEMPO AGOTADO",
        "REANUDAR JUEGO", "IDIOMA", "FILTRO VIDEO", "SHADER CRT", "REL. ASPECTO",
        "MODO PANTALLA", "RESOLUCION", "AUDIO QSOUND", "MANDOS USB", "CONFIG BOTONES",
        "PERS. SECRETOS", "MEJORA SECRETA", "PARRY SF3", "MODO ENTRENO", "HUD ENTRENO",
        "MODO EQUIPO", "GUARDAR (F5)", "CARGAR (F7)", "CAPTURA PANT.", "MENU TEST CPS-2",
        "REINICIAR JUEGO", "SALIR AL ESCR.",
        "< APAGADO >", "< PANT. COMP >", "< VENTANA >", "< SILENCIO >", "< SI (48KHZ) >",
        "< INVERT. P2/P1 >", "< NORMAL P1/P2 >", "EDITAR P1/P2 >",
        "< SI (AKUMA I/D) >", "< NO (ARCADE) >", "DESACTIV.", "< SI (+DANO/VEL) >", "< NO (NORMAL) >",
        "< FACIL (10F) >", "< CLASICO (5F) >", "< P2 INF + TIEMPO >", "< VIDA+SUPER INF >",
        "ENTRENO NO", "< TODO + HITBOX >", "< SOLO HITBOX >", "< INP + FRAMEDATA >", "< MINIMO >",
        "GUARDAR", "VACIO", "FRAME ", "GUARD. PPM", "HARDWARE F2", "REINIC. CPS-2", "SALIR",
        "EDITAR JUGADOR", "< JUGADOR 1 >", "< JUGADOR 2 >",
        "PUNO DEBIL", "PUNO MEDIO", "PUNO FUERTE",
        "PATADA DEBIL", "PATADA MEDIA", "PATADA FUERTE",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "FICHA / SELECT",
        "VALORES DEFECTO", "VOLVER AL MENU",
    },
    // 3: FRANCAIS
    {
        "fr", "< FRANCAIS >",
        "MAINTENIR START",
        "X-MEN VS. SF - MENU RAPIDE",
        "H/B:NAV G/D:REGL A/ENT:OK B/ESC:QUITT.",
        "CONFIG BOUTONS - JOUEUR 1",
        "CONFIG BOUTONS - JOUEUR 2",
        "ENT/A:LIER G/D:CHANG B/ESC:RETOUR",
        "APPUYEZ SUR UN BOUTON (ESC: ANNUL)",
        "[APPUYEZ...]",
        "REGLAGES SAUVES", "FRAME SAUVE ", "FRAME CHARGE ", "AUCUNE SAUVEGARDE", "CAPTURE SAUVEE!",
        "P1 BOUTONS INIT", "P2 BOUTONS INIT", "CAPTURE ANNULEE", "LIE -> ", "DELAI EXPIRE",
        "REPRENDRE", "LANGUE", "FILTRE VIDEO", "SHADER CRT", "FORMAT IMAGE",
        "AFFICHAGE", "RESOLUTION", "AUDIO QSOUND", "MANETTES USB", "CONFIG BOUTONS",
        "PERSO SECRETS", "BOOST SECRETS", "PARRY SF3", "ENTRAINEMENT", "HUD ENTRAIN.",
        "MODE EQUIPE", "SAUVER (F5)", "CHARGER (F7)", "CAPTURE ECRAN", "MENU TEST CPS-2",
        "REDEMARRER", "QUITTER",
        "< DESACTIVE >", "< PLEIN ECRAN >", "< FENETRE >", "< MUET >", "< OUI (48KHZ) >",
        "< INVERSE P2/P1 >", "< NORMAL P1/P2 >", "EDITER P1/P2 >",
        "< OUI (AKUMA G/D) >", "< NON (ARCADE) >", "DESACTIVE", "< OUI (+DEG/VIT) >", "< NON (NORMAL) >",
        "< FACILE (10F) >", "< CLASSIQUE (5F) >", "< P2 INF + TEMPS >", "< VIE+SUPER INF >",
        "ENTRAIN. OFF", "< TOUT + HITBOX >", "< HITBOX SEUL >", "< INP + FRAMEDATA >", "< MINIMAL >",
        "SAUVER", "VIDE", "FRAME ", "SAUV. PPM", "HARDWARE F2", "REBOOT CPS-2", "QUITTER",
        "EDITER JOUEUR", "< JOUEUR 1 >", "< JOUEUR 2 >",
        "POING LEGER", "POING MOYEN", "POING FORT",
        "PIED LEGER", "PIED MOYEN", "PIED FORT",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "CREDIT / SELECT",
        "REINITIALISER", "RETOUR AU MENU",
    },
    // 4: DEUTSCH
    {
        "de", "< DEUTSCH >",
        "START HALTEN: MENU",
        "X-MEN VS. SF - SCHNELLMENU",
        "H/R:NAV L/R:WERT A/ENT:OK B/ESC:ENDE",
        "TASTEN CONFIG - SPIELER 1",
        "TASTEN CONFIG - SPIELER 2",
        "ENT/A:BELEG L/R:WECHS B/ESC:ZUR.",
        "GAMEPAD-TASTE DRUECKEN (ESC:ABBR)",
        "[TASTE DRUCK.]",
        "GESPEICHERT!", "FRAME GESIC. ", "FRAME GELAD. ", "KEIN SPIELSTAND", "BILD GESPEICHERT!",
        "P1 STANDARD", "P2 STANDARD", "ABGEBROCHEN", "BELEGT -> ", "ZEIT ABGELAUFEN",
        "WEITERSPIELEN", "SPRACHE", "VIDEOFILTER", "CRT-SHADER", "BILDFORMAT",
        "ANZEIGEMODUS", "AUFLOESUNG", "QSOUND-AUDIO", "USB-GAMEPADS", "TASTEN CONFIG",
        "GEHEIME CHARS", "GEHEIM-BOOST", "SF3 PARRY", "TRAINING", "TRAINING HUD",
        "TEAM-MODUS", "SPEICHERN (F5)", "LADEN (F7)", "SCREENSHOT", "CPS-2 TESTMENU",
        "NEUSTARTEN", "BEENDEN",
        "< AUS >", "< VOLLBILD >", "< FENSTER >", "< STUMM >", "< EIN (48KHZ) >",
        "< GETAUSCHT P2/1 >", "< NORMAL P1/P2 >", "P1/P2 EDIT >",
        "< EIN (AKUMA L/R) >", "< AUS (ARCADE) >", "DEAKTIV.", "< EIN (+SCH/TEM) >", "< AUS (NORMAL) >",
        "< LEICHT (10F) >", "< KLASSIK (5F) >", "< P2 INF + ZEIT >", "< KP+SUPER INF >",
        "TRAINING AUS", "< ALLE + HITBOX >", "< NUR HITBOX >", "< INP + FRAMEDATA >", "< MINIMAL >",
        "SICHERN", "LEER", "FRAME ", "PPM SPEICH.", "HARDWARE F2", "CPS-2 NEUST.", "ENDE",
        "SPIELER WAEHLEN", "< SPIELER 1 >", "< SPIELER 2 >",
        "LEICHT. SCHLAG", "MITTL. SCHLAG", "STARK. SCHLAG",
        "LEICHTER TRITT", "MITTL. TRITT", "STARKER TRITT",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "MUENZE / SELECT",
        "STANDARDWERTE", "ZURUECK",
    },
    // 5: ITALIANO
    {
        "it", "< ITALIANO >",
        "TIENI START: MENU",
        "X-MEN VS. SF - MENU RAPIDO",
        "S/G:NAV S/D:IMP A/ENT:OK B/ESC:ESCI",
        "CONFIG TASTI - GIOCATORE 1",
        "CONFIG TASTI - GIOCATORE 2",
        "ENT/A:IMP S/D:CAMB B/ESC:INDIETRO",
        "PREMI UN TASTO DEL PAD (ESC:ANNUL)",
        "[PREMI TASTO.]",
        "IMPOSTAZ. SALVATE", "FRAME SALV. ", "FRAME CARIC. ", "NESSUN SALVATAGGIO", "FOTO SALVATA!",
        "P1 TASTI RESET", "P2 TASTI RESET", "CATTURA ANNULLATA", "IMP. -> ", "TEMPO SCADUTO",
        "RIPRENDI GIOCO", "LINGUA", "FILTRO VIDEO", "SHADER CRT", "PROPORZIONI",
        "SCHERMO", "RISOLUZIONE", "AUDIO QSOUND", "GAMEPAD USB", "CONFIG TASTI",
        "PERS. SEGRETI", "BOOST SEGRETI", "PARRY SF3", "ALLENAMENTO", "HUD ALLENAM.",
        "MODALITA TEAM", "SALVA (F5)", "CARICA (F7)", "SCREENSHOT", "MENU TEST CPS-2",
        "RIAVVIA GIOCO", "ESCI AL DESKTOP",
        "< SPENTO >", "< SCHERMO INT >", "< FINESTRA >", "< MUTO >", "< SI (48KHZ) >",
        "< INVERT. P2/P1 >", "< NORMAL P1/P2 >", "MODIF. P1/P2 >",
        "< SI (AKUMA S/D) >", "< NO (ARCADE) >", "DISATTIV.", "< SI (+DAN/VEL) >", "< NO (NORMALE) >",
        "< FACILE (10F) >", "< CLASSICO (5F) >", "< P2 INF + TEMPO >", "< VITA+SUPER INF >",
        "ALLENAM. OFF", "< TUTTO + HITBOX >", "< SOLO HITBOX >", "< INP + FRAMEDATA >", "< MINIMO >",
        "SALVA", "VUOTO", "FRAME ", "SALVA PPM", "HARDWARE F2", "RIAVV. CPS-2", "ESCI",
        "MOD. GIOCATORE", "< GIOCATORE 1 >", "< GIOCATORE 2 >",
        "PUGNO LEGGERO", "PUGNO MEDIO", "PUGNO FORTE",
        "CALCIO LEGGERO", "CALCIO MEDIO", "CALCIO FORTE",
        "ASSIST 1 / 3P", "ASSIST 2 / 3K", "START", "GETTONE / SEL",
        "RIPRISTINA DEF.", "TORNA AL MENU",
    },
}};

[[nodiscard]] const UiStrings& ui_str(UiLanguage lang) noexcept {
    const int idx = static_cast<int>(lang);
    if (idx >= 0 && idx < kUiLanguageCount) {
        return kUiStrings[static_cast<std::size_t>(idx)];
    }
    return kUiStrings[0];
}

} // namespace

const char* ui_toast_label(UiLanguage lang, UiToast id) noexcept {
    const auto& s = ui_str(lang);
    switch (id) {
        case UiToast::SettingsSaved: return s.toast_settings_saved;
        case UiToast::SavedFrame:    return s.toast_saved_frame;
        case UiToast::LoadedFrame:   return s.toast_loaded_frame;
        case UiToast::NoSaveState:   return s.toast_no_savestate;
        case UiToast::ShotSaved:     return s.toast_shot_saved;
    }
    return s.toast_settings_saved;
}

bool load_runtime_config(const std::filesystem::path& path, RuntimeConfig& out) noexcept {
    try {
        std::ifstream ifs(path);
        if (!ifs) return false;
        std::string line;
        while (std::getline(ifs, line)) {
            const std::string t = trim(line);
            if (t.empty() || t[0] == '#' || t[0] == ';') continue;
            const auto eq = t.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(t.substr(0, eq));
            const std::string v = trim(t.substr(eq + 1));

            if (k == "language") {
                if (v == "pt") out.language = UiLanguage::Portuguese;
                else if (v == "es") out.language = UiLanguage::Spanish;
                else if (v == "fr") out.language = UiLanguage::French;
                else if (v == "de") out.language = UiLanguage::German;
                else if (v == "it") out.language = UiLanguage::Italian;
                else out.language = UiLanguage::English;
            } else if (k == "filter") {
                if (v == "bilinear") out.filter_mode = FilterMode::Bilinear;
                else if (v == "sharp") out.filter_mode = FilterMode::SharpBilinear;
                else out.filter_mode = FilterMode::Nearest;
            } else if (k == "crt") {
                if (v == "scanlines") out.crt_mode = CrtMode::Scanlines;
                else if (v == "cabinet") out.crt_mode = CrtMode::CrtCabinet;
                else out.crt_mode = CrtMode::Off;
            } else if (k == "aspect") {
                if (v == "4:3") out.aspect_mode = AspectMode::Arcade4x3;
                else if (v == "stretch") out.aspect_mode = AspectMode::Stretch;
                else out.aspect_mode = AspectMode::Native;
            } else if (k == "widescreen") {
                out.widescreen = (v == "1" || v == "true");
            } else if (k == "free_play") {
                out.free_play = (v == "1" || v == "true");
            } else if (k == "fullscreen") {
                out.fullscreen = (v == "1" || v == "true");
            } else if (k == "audio_muted") {
                out.audio_muted = (v == "1" || v == "true");
            } else if (k == "swap_pads") {
                out.swap_pads = (v == "1" || v == "true");
            } else if (k == "secret_roster") {
                out.secret_roster = (v == "1" || v == "true");
            } else if (k == "secret_boost") {
                out.secret_boost = (v == "1" || v == "true");
            } else if (k == "custom_colors") {
                out.custom_colors = (v == "1" || v == "true" || v == "on");
            } else if (k == "stage_select") {
                if (v == "auto" || v == "-1" || v == "off") {
                    out.stage_select = -1;
                } else {
                    try {
                        const int sid = std::stoi(v);
                        out.stage_select = (sid >= 0 && sid <= 10) ? static_cast<i8>(sid) : static_cast<i8>(-1);
                    } catch (...) {
                        out.stage_select = -1;
                    }
                }
            } else if (k == "parry") {
                if (v == "off" || v == "0") out.parry_mode = ParryMode::Off;
                else if (v == "easy") out.parry_mode = ParryMode::Easy;
                else out.parry_mode = ParryMode::Classic;
            } else if (k == "training") {
                if (v == "p2" || v == "1" || v == "on") out.training_mode = TrainingMode::P2Infinite;
                else if (v == "full" || v == "2") out.training_mode = TrainingMode::Full;
                else out.training_mode = TrainingMode::Off;
            } else if (k == "training_hitboxes") {
                out.training_hitboxes = (v == "1" || v == "true");
            } else if (k == "training_inputs") {
                out.training_inputs = (v == "1" || v == "true");
            } else if (k == "training_framedata") {
                out.training_framedata = (v == "1" || v == "true");
            } else if (k == "training_guard") {
                if (v == "always" || v == "1") out.training_guard = DummyGuardMode::Always;
                else if (v == "after_hit" || v == "after1st" || v == "2") out.training_guard = DummyGuardMode::AfterFirstHit;
                else out.training_guard = DummyGuardMode::Off;
            } else if (k == "training_dummy_slot") {
                if (v == "2" || v == "slot2") out.training_dummy_slot = DummySlotMode::Slot2;
                else if (v == "3" || v == "slot3") out.training_dummy_slot = DummySlotMode::Slot3;
                else if (v == "random" || v == "rnd" || v == "4") out.training_dummy_slot = DummySlotMode::Random;
                else out.training_dummy_slot = DummySlotMode::Slot1;
            } else if (k == "team_mode") {
                if (v == "3v3" || v == "mvc2" || v == "1") out.team_mode = TeamMode::Mvc2_3v3;
                else out.team_mode = TeamMode::Arcade2v2;
            } else if (k == "air_dash_mode") {
                if (v == "2way" || v == "2" || v == "1") out.air_dash_mode = AirDashMode::TwoWay;
                else if (v == "8way" || v == "8") out.air_dash_mode = AirDashMode::EightWay;
                else out.air_dash_mode = AirDashMode::Off;
            } else if (k == "roll_mode") {
                if (v == "off" || v == "0" || v == "false") out.roll_mode = RollMode::Off;
                else if (v == "classic" || v == "1") out.roll_mode = RollMode::Classic;
                else out.roll_mode = RollMode::KofGuard;
            } else if (k == "combo_breaker") {
                out.combo_breaker_mode = (v == "off" || v == "0" || v == "false")
                    ? ComboBreakerMode::Off : ComboBreakerMode::On;
            } else if (k == "auto_replay") {
                out.auto_replay = !(v == "0" || v == "false" || v == "off");
            } else if (k == "patch_sections") {
                out.enabled_patch_sections.clear();
                std::size_t start = 0u;
                while (start < v.size()) {
                    const std::size_t comma = v.find(',', start);
                    const std::string item = trim(comma == std::string::npos
                        ? v.substr(start)
                        : v.substr(start, comma - start));
                    if (!item.empty()) {
                        out.enabled_patch_sections.push_back(item);
                    }
                    if (comma == std::string::npos) break;
                    start = comma + 1u;
                }
            } else if (k.size() >= 8 && (k.rfind("p1_key_", 0) == 0 || k.rfind("p2_key_", 0) == 0)) {
                const std::size_t pidx = (k[1] == '1') ? 0u : 1u;
                const std::string_view suffix = std::string_view(k).substr(7);
                static constexpr std::array<std::pair<std::string_view, KeyAction>, KeyboardButtonMap::kActionCount> kKeyActionNames = {{
                    {"up",    KeyAction::Up},
                    {"down",  KeyAction::Down},
                    {"left",  KeyAction::Left},
                    {"right", KeyAction::Right},
                    {"lp",    KeyAction::Lp},
                    {"mp",    KeyAction::Mp},
                    {"hp",    KeyAction::Hp},
                    {"lk",    KeyAction::Lk},
                    {"mk",    KeyAction::Mk},
                    {"hk",    KeyAction::Hk},
                    {"a1",    KeyAction::Assist1},
                    {"a2",    KeyAction::Assist2},
                    {"start", KeyAction::Start},
                    {"coin",  KeyAction::Coin},
                }};
                for (const auto& [ak, act] : kKeyActionNames) {
                    if (suffix == ak) {
                        const int def = out.key_maps[pidx].get(act);
                        out.key_maps[pidx].set(act, parse_key_scancode(v, def));
                        break;
                    }
                }
            } else if (k.size() >= 4 && (k.rfind("p1_", 0) == 0 || k.rfind("p2_", 0) == 0)) {
                const std::size_t pidx = (k[1] == '1') ? 0u : 1u;
                const std::string_view suffix = std::string_view(k).substr(3);
                static constexpr std::array<std::pair<std::string_view, GameButtonAction>, GamepadButtonMap::kActionCount> kActionKeys = {{
                    {"up",    GameButtonAction::Up},
                    {"down",  GameButtonAction::Down},
                    {"left",  GameButtonAction::Left},
                    {"right", GameButtonAction::Right},
                    {"lp",    GameButtonAction::Lp},
                    {"mp",    GameButtonAction::Mp},
                    {"hp",    GameButtonAction::Hp},
                    {"lk",    GameButtonAction::Lk},
                    {"mk",    GameButtonAction::Mk},
                    {"hk",    GameButtonAction::Hk},
                    {"a1",    GameButtonAction::Assist1},
                    {"a2",    GameButtonAction::Assist2},
                    {"start", GameButtonAction::Start},
                    {"coin",  GameButtonAction::Coin},
                }};
                for (const auto& [ak, act] : kActionKeys) {
                    if (suffix == ak) {
                        const PadControl def = out.pad_maps[pidx].get(act);
                        out.pad_maps[pidx].set(act, parse_pad_control(v, def));
                        break;
                    }
                }
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool save_runtime_config(const std::filesystem::path& path, const RuntimeConfig& cfg) noexcept {
    try {
        if (path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        auto tmp = path;
        tmp += ".tmp";
        {
            std::ofstream ofs(tmp, std::ios::trunc);
            if (!ofs) return false;
            const char* fl = (cfg.filter_mode == FilterMode::Bilinear) ? "bilinear"
                           : (cfg.filter_mode == FilterMode::SharpBilinear) ? "sharp"
                           : "nearest";
            const char* cr = (cfg.crt_mode == CrtMode::Scanlines) ? "scanlines"
                           : (cfg.crt_mode == CrtMode::CrtCabinet) ? "cabinet"
                           : "off";
            const char* as = (cfg.aspect_mode == AspectMode::Arcade4x3) ? "4:3"
                           : (cfg.aspect_mode == AspectMode::Stretch) ? "stretch"
                           : "native";
            const char* pr = (cfg.parry_mode == ParryMode::Off) ? "off"
                           : (cfg.parry_mode == ParryMode::Easy) ? "easy"
                           : "classic";
            const char* tr = (cfg.training_mode == TrainingMode::P2Infinite) ? "p2"
                           : (cfg.training_mode == TrainingMode::Full) ? "full"
                           : "off";
            const char* tm = (cfg.team_mode == TeamMode::Mvc2_3v3) ? "3v3" : "2v2";
            const char* ad = (cfg.air_dash_mode == AirDashMode::TwoWay) ? "2way"
                           : (cfg.air_dash_mode == AirDashMode::EightWay) ? "8way" : "off";
            const char* rm = (cfg.roll_mode == RollMode::Off) ? "off"
                           : (cfg.roll_mode == RollMode::Classic) ? "classic" : "kof";
            const char* tg = (cfg.training_guard == DummyGuardMode::Always) ? "always"
                           : (cfg.training_guard == DummyGuardMode::AfterFirstHit) ? "after_hit"
                           : "off";
            const char* ts = (cfg.training_dummy_slot == DummySlotMode::Slot2) ? "2"
                           : (cfg.training_dummy_slot == DummySlotMode::Slot3) ? "3"
                           : (cfg.training_dummy_slot == DummySlotMode::Random) ? "random"
                           : "1";
            ofs << "# XMVSF Native Runtime User Settings\n"
                << "language=" << ui_str(cfg.language).code << "\n"
                << "filter=" << fl << "\n"
                << "crt=" << cr << "\n"
                << "aspect=" << as << "\n"
                << "widescreen=" << (cfg.widescreen ? 1 : 0) << "\n"
                << "free_play=" << (cfg.free_play ? 1 : 0) << "\n"
                << "fullscreen=" << (cfg.fullscreen ? 1 : 0) << "\n"
                << "audio_muted=" << (cfg.audio_muted ? 1 : 0) << "\n"
                << "swap_pads=" << (cfg.swap_pads ? 1 : 0) << "\n"
                << "secret_roster=" << (cfg.secret_roster ? 1 : 0) << "\n"
                << "secret_boost=" << (cfg.secret_boost ? 1 : 0) << "\n"
                << "custom_colors=" << (cfg.custom_colors ? 1 : 0) << "\n"
                << "stage_select=" << (cfg.stage_select < 0 ? std::string("auto") : std::to_string(static_cast<int>(cfg.stage_select))) << "\n"
                << "parry=" << pr << "\n"
                << "training=" << tr << "\n"
                << "training_hitboxes=" << (cfg.training_hitboxes ? 1 : 0) << "\n"
                << "training_inputs=" << (cfg.training_inputs ? 1 : 0) << "\n"
                << "training_framedata=" << (cfg.training_framedata ? 1 : 0) << "\n"
                << "training_guard=" << tg << "\n"
                << "training_dummy_slot=" << ts << "\n"
                << "team_mode=" << tm << "\n"
                << "air_dash_mode=" << ad << "\n"
                << "roll_mode=" << rm << "\n"
                << "combo_breaker=" << (cfg.combo_breaker_mode == ComboBreakerMode::On ? "on" : "off") << "\n"
                << "auto_replay=" << (cfg.auto_replay ? 1 : 0) << "\n";
            ofs << "patch_sections=";
            for (std::size_t i = 0u; i < cfg.enabled_patch_sections.size(); ++i) {
                if (i > 0u) ofs << ",";
                ofs << cfg.enabled_patch_sections[i];
            }
            ofs << "\n";
            static constexpr std::array<std::pair<const char*, GameButtonAction>, GamepadButtonMap::kActionCount> kActionKeys = {{
                {"up",    GameButtonAction::Up},
                {"down",  GameButtonAction::Down},
                {"left",  GameButtonAction::Left},
                {"right", GameButtonAction::Right},
                {"lp",    GameButtonAction::Lp},
                {"mp",    GameButtonAction::Mp},
                {"hp",    GameButtonAction::Hp},
                {"lk",    GameButtonAction::Lk},
                {"mk",    GameButtonAction::Mk},
                {"hk",    GameButtonAction::Hk},
                {"a1",    GameButtonAction::Assist1},
                {"a2",    GameButtonAction::Assist2},
                {"start", GameButtonAction::Start},
                {"coin",  GameButtonAction::Coin},
            }};
            for (std::size_t p = 0; p < 2u; ++p) {
                for (const auto& [ak, act] : kActionKeys) {
                    ofs << "p" << (p + 1u) << "_" << ak << "="
                        << pad_control_name(cfg.pad_maps[p].get(act)) << "\n";
                }
            }
            static constexpr std::array<std::pair<const char*, KeyAction>, KeyboardButtonMap::kActionCount> kKeyActionNames = {{
                {"up",    KeyAction::Up},
                {"down",  KeyAction::Down},
                {"left",  KeyAction::Left},
                {"right", KeyAction::Right},
                {"lp",    KeyAction::Lp},
                {"mp",    KeyAction::Mp},
                {"hp",    KeyAction::Hp},
                {"lk",    KeyAction::Lk},
                {"mk",    KeyAction::Mk},
                {"hk",    KeyAction::Hk},
                {"a1",    KeyAction::Assist1},
                {"a2",    KeyAction::Assist2},
                {"start", KeyAction::Start},
                {"coin",  KeyAction::Coin},
            }};
            for (std::size_t p = 0; p < 2u; ++p) {
                for (const auto& [ak, act] : kKeyActionNames) {
                    ofs << "p" << (p + 1u) << "_key_" << ak << "="
                        << key_scancode_name(cfg.key_maps[p].get(act)) << "\n";
                }
            }
            if (!ofs) return false;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path, ec);
        if (ec) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

void OverlayMenu::open() noexcept {
    open_ = true;
    in_btn_config_ = false;
    in_patch_menu_ = false;
    in_replay_menu_ = false;
    replay_delete_confirm_idx_ = -1;
    capturing_ = false;
    capture_timeout_ = 0;
    hold_frames_ = 0;
    wait_start_release_ = true;
    prev_up_ = prev_down_ = prev_left_ = prev_right_ = true;
    prev_confirm_ = prev_cancel_ = prev_delete_ = true;
    repeat_timer_ = 0;
}

void OverlayMenu::close() noexcept {
    open_ = false;
    in_btn_config_ = false;
    in_patch_menu_ = false;
    in_replay_menu_ = false;
    replay_delete_confirm_idx_ = -1;
    capturing_ = false;
    capture_timeout_ = 0;
    hold_frames_ = 0;
    wait_start_release_ = false;
}

void OverlayMenu::toggle() noexcept {
    if (open_) close();
    else open();
}

bool OverlayMenu::update_gameplay_hold(bool start_held) noexcept {
    if (open_) return false;
    if (start_held) {
        if (++hold_frames_ >= kHoldTriggerFrames) {
            open();
            return true;
        }
    } else {
        hold_frames_ = 0;
    }
    return false;
}

MenuAction OverlayMenu::activate_or_adjust(int item, int dir, RuntimeConfig& cfg) noexcept {
    auto step_mod = [](int val, int d, int n) noexcept -> int {
        int r = (val + d) % n;
        if (r < 0) r += n;
        return r;
    };

    switch (item) {
        case 0: // Resume
            if (dir == 0) {
                close();
                return MenuAction::Resume;
            }
            return MenuAction::None;

        case 1: // UI Language (EN / PT / ES / FR / DE / IT)
            cfg.language = static_cast<UiLanguage>(
                step_mod(static_cast<int>(cfg.language), (dir == 0 ? 1 : dir), kUiLanguageCount));
            return MenuAction::SettingsChanged;

        case 2: // Video Filter
            cfg.filter_mode = static_cast<FilterMode>(
                step_mod(static_cast<int>(cfg.filter_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 3: // CRT Shader
            cfg.crt_mode = static_cast<CrtMode>(
                step_mod(static_cast<int>(cfg.crt_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 4: // Aspect Ratio
            cfg.aspect_mode = static_cast<AspectMode>(
                step_mod(static_cast<int>(cfg.aspect_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 5: // Fullscreen
            cfg.fullscreen = !cfg.fullscreen;
            return MenuAction::SettingsChanged;

        case 6: // Logical Resolution (384x224 vs 416x224 Widescreen)
            cfg.widescreen = !cfg.widescreen;
            return MenuAction::SettingsChanged;

        case 7: // Audio QSound
            cfg.audio_muted = !cfg.audio_muted;
            return MenuAction::SettingsChanged;

        case 8: // Gamepad Assignment
            cfg.swap_pads = !cfg.swap_pads;
            return MenuAction::SettingsChanged;

        case 9: // Button Config Sub-Menu (P1 / P2 Gamepad & Keyboard)
            if (dir == 0) {
                in_btn_config_ = true;
                capturing_ = false;
                btn_is_keyboard_ = !player_has_gamepad_[static_cast<std::size_t>(btn_player_ & 1)];
                btn_selected_ = 0;
                btn_scroll_ = 0;
            }
            return MenuAction::None;

        case 10: // Secret Roster (Akuma Left=Zero Chun-Li, Right=Shadow)
            cfg.secret_roster = !cfg.secret_roster;
            return MenuAction::SettingsChanged;

        case 11: // Secret Character Boost (+DMG / +Super Meter)
            cfg.secret_boost = !cfg.secret_boost;
            return MenuAction::SettingsChanged;

        case 12: // SF3: 3rd Strike Parry Mode (Off / Classic 5f / Easy 10f)
            cfg.parry_mode = static_cast<ParryMode>(
                step_mod(static_cast<int>(cfg.parry_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 13: // Training Mode (Off / P2 Infinite HP + Timer / Full HP + Super)
            cfg.training_mode = static_cast<TrainingMode>(
                step_mod(static_cast<int>(cfg.training_mode), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 14: { // Training Pro Display (INP+FD / ALL+BOXES / BOXES ONLY / OFF)
            int preset = 0;
            if (cfg.training_hitboxes && (cfg.training_inputs || cfg.training_framedata)) preset = 1;
            else if (cfg.training_hitboxes) preset = 2;
            else if (!cfg.training_inputs && !cfg.training_framedata) preset = 3;
            preset = step_mod(preset, (dir == 0 ? 1 : dir), 4);
            cfg.training_inputs    = (preset == 0 || preset == 1);
            cfg.training_framedata = (preset == 0 || preset == 1);
            cfg.training_hitboxes  = (preset == 1 || preset == 2);
            return MenuAction::SettingsChanged;
        }

        case 15: // Team Mode (2v2 Arcade / 3v3 MvC2)
            cfg.team_mode = (cfg.team_mode == TeamMode::Mvc2_3v3)
                ? TeamMode::Arcade2v2 : TeamMode::Mvc2_3v3;
            return MenuAction::SettingsChanged;

        case 16: // RAM Patches Sub-Menu (RF-03)
            if (dir == 0) {
                in_patch_menu_ = true;
                patch_selected_ = 0;
                patch_scroll_ = 0;
            }
            return MenuAction::None;

        case 17: { // Universal Air Dash (Spec 014: Off / 2-Way / 8-Way)
            const int cur = static_cast<int>(cfg.air_dash_mode);
            const int next = step_mod(cur, (dir == 0 ? 1 : dir), 3);
            cfg.air_dash_mode = static_cast<AirDashMode>(next);
            return MenuAction::SettingsChanged;
        }

        case 18: { // KOF Roll / Dodge (Spec 020: Off / Classic / KOF+Guard)
            const int cur = static_cast<int>(cfg.roll_mode);
            const int next = step_mod(cur, (dir == 0 ? 1 : dir), 3);
            cfg.roll_mode = static_cast<RollMode>(next);
            return MenuAction::SettingsChanged;
        }

        case 19: // Combo Breaker (Spec 021: MP+MK during combo, 1 Super stock)
            cfg.combo_breaker_mode = (cfg.combo_breaker_mode == ComboBreakerMode::On)
                ? ComboBreakerMode::Off : ComboBreakerMode::On;
            return MenuAction::SettingsChanged;

        case 20: // Board Free Play (verified on 961004: writes 0xFF5460 while enabled)
            cfg.free_play = !cfg.free_play;
            return MenuAction::SettingsChanged;

        case 21: // 6-Button Custom Character Colors (LP..HK + LB/LT preview)
            cfg.custom_colors = !cfg.custom_colors;
            return MenuAction::SettingsChanged;

        case 22: { // Stage Select (-1 = AUTO, 0..10 = Capcom Stage ID 0x00..0x0A)
            const int cur = static_cast<int>(cfg.stage_select) + 1; // 0..11
            const int next = step_mod(cur, (dir == 0 ? 1 : dir), 12);
            cfg.stage_select = static_cast<i8>(next - 1);
            return MenuAction::SettingsChanged;
        }

        case 23: // Auto Replay (Spec 025: auto-record Arcade/VS & Online, keep last 50)
            cfg.auto_replay = !cfg.auto_replay;
            return MenuAction::SettingsChanged;

        case 24: // Replays / TAS Studio Sub-Menu (Spec 025)
            if (dir == 0) {
                in_replay_menu_ = true;
                replay_selected_ = 0;
                replay_scroll_ = 0;
            }
            return MenuAction::None;

        case 25: // Dummy Guard (Spec 026: Off / Always / After 1st Hit)
            cfg.training_guard = static_cast<DummyGuardMode>(
                step_mod(static_cast<int>(cfg.training_guard), (dir == 0 ? 1 : dir), 3));
            return MenuAction::SettingsChanged;

        case 26: // Dummy Slot (Spec 026: Slot 1 / Slot 2 / Slot 3 / Random)
            cfg.training_dummy_slot = static_cast<DummySlotMode>(
                step_mod(static_cast<int>(cfg.training_dummy_slot), (dir == 0 ? 1 : dir), 4));
            return MenuAction::SettingsChanged;

        case 27: // Save State
            if (dir == 0) return MenuAction::SaveState;
            return MenuAction::None;

        case 28: // Load State
            if (dir == 0) return MenuAction::LoadState;
            return MenuAction::None;

        case 29: // Screenshot
            if (dir == 0) return MenuAction::Screenshot;
            return MenuAction::None;

        case 30: // CPS-2 Test Menu
            if (dir == 0) {
                close();
                return MenuAction::EnterTestMenu;
            }
            return MenuAction::None;

        case 31: // Reset Game
            if (dir == 0) {
                close();
                return MenuAction::ResetGame;
            }
            return MenuAction::None;

        case 32: // Quit
            if (dir == 0) {
                close();
                return MenuAction::QuitGame;
            }
            return MenuAction::None;

        default:
            return MenuAction::None;
    }
}

MenuAction OverlayMenu::activate_or_adjust_btn_config(int item, int dir, RuntimeConfig& cfg) noexcept {
    if (item == 0) { // Row 0: Player selector (P1 <-> P2); auto-picks Keyboard if that player has no USB gamepad!
        btn_player_ = 1 - (btn_player_ & 1);
        btn_is_keyboard_ = !player_has_gamepad_[static_cast<std::size_t>(btn_player_)];
        btn_scroll_ = 0;
        return MenuAction::None;
    }
    if (item == 1) { // Row 1: Device selector (GAMEPAD <-> KEYBOARD)
        btn_is_keyboard_ = !btn_is_keyboard_;
        btn_scroll_ = 0;
        return MenuAction::None;
    }

    const int action_count = btn_is_keyboard_
        ? static_cast<int>(KeyboardButtonMap::kActionCount)
        : static_cast<int>(GamepadButtonMap::kActionCount);
    const int reset_row = 2 + action_count;
    const int back_row  = 3 + action_count;

    if (item >= 2 && item < 2 + action_count) {
        if (dir == 0) {
            capturing_ = true;
            capture_timeout_ = kCaptureTimeoutFrames;
            return MenuAction::None;
        }
        if (!btn_is_keyboard_) {
            // Left/Right cycles physical PadControl manually (works even without controller plugged in)
            const auto act = static_cast<GameButtonAction>(item - 2);
            const bool is_dir = (item - 2) < 4;
            const int ctrl_count = is_dir
                ? (static_cast<int>(PadControl::Auto) + 1)
                : (static_cast<int>(PadControl::RStickRight) + 1);
            const int cur = static_cast<int>(cfg.pad_maps[static_cast<std::size_t>(btn_player_)].get(act));
            int next = (cur + dir) % ctrl_count;
            if (next < 0) next += ctrl_count;
            cfg.pad_maps[static_cast<std::size_t>(btn_player_)].bind_with_swap(act, static_cast<PadControl>(next));
            return MenuAction::SettingsChanged;
        }
        return MenuAction::None;
    }
    if (item == reset_row) { // Reset Defaults
        if (dir == 0) {
            const auto& ls = ui_str(cfg.language);
            if (btn_is_keyboard_) {
                cfg.key_maps[static_cast<std::size_t>(btn_player_)] =
                    (btn_player_ == 0) ? KeyboardButtonMap::default_p1() : KeyboardButtonMap::default_p2();
            } else {
                cfg.pad_maps[static_cast<std::size_t>(btn_player_)] = GamepadButtonMap::default_capcom();
            }
            set_toast(btn_player_ == 0 ? ls.toast_p1_reset : ls.toast_p2_reset);
            return MenuAction::SettingsChanged;
        }
        return MenuAction::None;
    }
    if (item == back_row) { // Back to Main Menu
        if (dir == 0) {
            in_btn_config_ = false;
            capturing_ = false;
        }
        return MenuAction::None;
    }
    return MenuAction::None;
}

MenuAction OverlayMenu::activate_or_adjust_patch_menu(int item, int dir, RuntimeConfig& cfg) noexcept {
    const int n = static_cast<int>(patch_sections_.size());
    if (item == n) { // Back to Main Menu
        if (dir == 0) {
            in_patch_menu_ = false;
        }
        return MenuAction::None;
    }
    if (item >= 0 && item < n) {
        const std::string& name = patch_sections_[static_cast<std::size_t>(item)];
        auto it = std::find(cfg.enabled_patch_sections.begin(), cfg.enabled_patch_sections.end(), name);
        if (it != cfg.enabled_patch_sections.end()) {
            cfg.enabled_patch_sections.erase(it);
        } else {
            cfg.enabled_patch_sections.push_back(name);
        }
        return MenuAction::SettingsChanged;
    }
    return MenuAction::None;
}

MenuAction OverlayMenu::activate_or_adjust_replay_menu(int item, int dir) noexcept {
    if (dir != 0) return MenuAction::None;
    const int n = static_cast<int>(replay_entries_.size());
    if (item == 0) {
        close();
        return MenuAction::StartTasMode;
    }
    if (item >= 1 && item <= n) {
        selected_replay_path_ = replay_entries_[static_cast<std::size_t>(item - 1)].path;
        close();
        return MenuAction::PlayReplay;
    }
    in_replay_menu_ = false;
    return MenuAction::None;
}

MenuAction OverlayMenu::update_menu_input(
    const InputState& inp,
    bool key_confirm,
    bool key_cancel,
    RuntimeConfig& cfg,
    PadControl captured_ctrl,
    int captured_scancode,
    bool key_delete) noexcept {
    if (!open_) return MenuAction::None;

    const bool start_now = inp.p1.start || inp.p2.start;
    if (wait_start_release_) {
        if (!start_now) {
            wait_start_release_ = false;
        }
    }

    const bool up      = inp.p1.up || inp.p2.up;
    const bool down    = inp.p1.down || inp.p2.down;
    const bool left    = inp.p1.left || inp.p2.left;
    const bool right   = inp.p1.right || inp.p2.right;
    // Gamepad A(LK) / X(LP) / Start (after release) OR Keyboard Enter/J/Space = Confirm
    const bool confirm = key_confirm || inp.p1.lk || inp.p2.lk || inp.p1.lp || inp.p2.lp ||
                         (!wait_start_release_ && start_now);
    // Gamepad B(MK) / Back(Coin) OR Keyboard ESC = Cancel/Resume
    const bool cancel  = key_cancel || inp.p1.mk || inp.p2.mk;
    const bool del_now = key_delete || inp.p1.hp || inp.p2.hp;

    // Interactive Button / Key Capture mode ("PRESS BUTTON..." / "PRESS KEY...")
    if (in_btn_config_ && capturing_) {
        const auto& ls = ui_str(cfg.language);
        MenuAction action = MenuAction::None;
        if (key_cancel) {
            capturing_ = false;
            capture_timeout_ = 0;
            set_toast(ls.toast_cap_cancel);
        } else if (btn_is_keyboard_ && captured_scancode > 0) {
            const auto act = static_cast<KeyAction>(
                std::clamp(btn_selected_ - 2, 0, static_cast<int>(KeyboardButtonMap::kActionCount) - 1));
            const std::size_t pidx = static_cast<std::size_t>(btn_player_ & 1);
            const std::size_t oidx = 1u - pidx;
            cfg.key_maps[pidx].bind_with_swap(act, captured_scancode);
            // Prevent one physical key from controlling both P1 and P2 simultaneously
            cfg.key_maps[oidx].unbind_scancode(captured_scancode);
            capturing_ = false;
            capture_timeout_ = 0;
            set_toast(std::string(ls.toast_bound_prefix) + key_scancode_name(captured_scancode));
            action = MenuAction::SettingsChanged;
        } else if (!btn_is_keyboard_ && captured_ctrl != PadControl::None) {
            const auto act = static_cast<GameButtonAction>(
                std::clamp(btn_selected_ - 2, 0, static_cast<int>(GamepadButtonMap::kActionCount) - 1));
            cfg.pad_maps[static_cast<std::size_t>(btn_player_)].bind_with_swap(act, captured_ctrl);
            capturing_ = false;
            capture_timeout_ = 0;
            set_toast(std::string(ls.toast_bound_prefix) + pad_control_name(captured_ctrl));
            action = MenuAction::SettingsChanged;
        } else if (--capture_timeout_ <= 0) {
            capturing_ = false;
            set_toast(ls.toast_cap_timeout);
        }
        if (!capturing_) {
            // Capture just finished/cancelled: latch all nav edges until released so a newly-bound
            // direction (e.g. RS_RIGHT) doesn't immediately trigger a +1 cycle on the next frame!
            prev_up_ = true;
            prev_down_ = true;
            prev_left_ = true;
            prev_right_ = true;
            repeat_timer_ = 0;
        } else {
            prev_up_ = up;
            prev_down_ = down;
            prev_left_ = left;
            prev_right_ = right;
        }
        prev_confirm_ = true;
        prev_cancel_ = true;
        return action;
    }

    auto edge = [](bool cur, bool prev) noexcept { return cur && !prev; };

    bool move_up = edge(up, prev_up_);
    bool move_down = edge(down, prev_down_);
    if (up || down) {
        if (++repeat_timer_ > 18 && (repeat_timer_ % 6) == 0) {
            if (up) move_up = true;
            if (down) move_down = true;
        }
    } else {
        repeat_timer_ = 0;
    }

    MenuAction action = MenuAction::None;
    if (in_replay_menu_) {
        const int n = static_cast<int>(replay_entries_.size());
        const int total = n + 2; // Start TAS + entries + BACK
        if (edge(cancel, prev_cancel_)) {
            in_replay_menu_ = false;
            replay_delete_confirm_idx_ = -1;
        } else if (move_up) {
            replay_selected_ = (replay_selected_ + total - 1) % total;
            replay_delete_confirm_idx_ = -1;
        } else if (move_down) {
            replay_selected_ = (replay_selected_ + 1) % total;
            replay_delete_confirm_idx_ = -1;
        } else if (edge(del_now, prev_delete_) && replay_selected_ >= 1 && replay_selected_ <= n) {
            const bool is_pt = (cfg.language == UiLanguage::Portuguese);
            if (replay_delete_confirm_idx_ == replay_selected_) {
                selected_replay_path_ = replay_entries_[static_cast<std::size_t>(replay_selected_ - 1)].path;
                replay_delete_confirm_idx_ = -1;
                action = MenuAction::DeleteReplay;
            } else {
                replay_delete_confirm_idx_ = replay_selected_;
                set_toast(is_pt ? "APERTE DEL/HP NOVAMENTE P/ APAGAR" : "PRESS DEL/HP AGAIN TO DELETE", 180);
            }
        } else if (edge(confirm, prev_confirm_)) {
            replay_delete_confirm_idx_ = -1;
            action = activate_or_adjust_replay_menu(replay_selected_, 0);
        }
    } else if (in_patch_menu_) {
        const int total = static_cast<int>(patch_sections_.size()) + 1; // sections + BACK
        if (edge(cancel, prev_cancel_)) {
            in_patch_menu_ = false;
        } else if (move_up) {
            patch_selected_ = (patch_selected_ + total - 1) % total;
        } else if (move_down) {
            patch_selected_ = (patch_selected_ + 1) % total;
        } else if (edge(left, prev_left_)) {
            action = activate_or_adjust_patch_menu(patch_selected_, -1, cfg);
        } else if (edge(right, prev_right_)) {
            action = activate_or_adjust_patch_menu(patch_selected_, +1, cfg);
        } else if (edge(confirm, prev_confirm_)) {
            action = activate_or_adjust_patch_menu(patch_selected_, 0, cfg);
        }
    } else if (in_btn_config_) {
        const int btn_total = btn_config_item_count();
        if (edge(cancel, prev_cancel_)) {
            in_btn_config_ = false;
            capturing_ = false;
        } else if (move_up) {
            btn_selected_ = (btn_selected_ + btn_total - 1) % btn_total;
        } else if (move_down) {
            btn_selected_ = (btn_selected_ + 1) % btn_total;
        } else if (edge(left, prev_left_)) {
            action = activate_or_adjust_btn_config(btn_selected_, -1, cfg);
        } else if (edge(right, prev_right_)) {
            action = activate_or_adjust_btn_config(btn_selected_, +1, cfg);
        } else if (edge(confirm, prev_confirm_)) {
            action = activate_or_adjust_btn_config(btn_selected_, 0, cfg);
        }
    } else {
        if (edge(cancel, prev_cancel_)) {
            close();
            action = MenuAction::Resume;
        } else if (move_up) {
            selected_ = (selected_ + kItemCount - 1) % kItemCount;
        } else if (move_down) {
            selected_ = (selected_ + 1) % kItemCount;
        } else if (edge(left, prev_left_)) {
            action = activate_or_adjust(selected_, -1, cfg);
        } else if (edge(right, prev_right_)) {
            action = activate_or_adjust(selected_, +1, cfg);
        } else if (edge(confirm, prev_confirm_)) {
            action = activate_or_adjust(selected_, 0, cfg);
        }
    }

    prev_up_ = up;
    prev_down_ = down;
    prev_left_ = left;
    prev_right_ = right;
    prev_confirm_ = confirm;
    prev_cancel_ = cancel;
    prev_delete_ = del_now;
    return action;
}

void OverlayMenu::render_rgba(
    const RuntimeConfig& cfg,
    const MenuStatusInfo& status,
    std::vector<u8>& out_rgba) const {
    const int W = kCanvasWidth;
    const int H = kCanvasHeight;
    const auto& ls = ui_str(cfg.language);
    out_rgba.assign(static_cast<std::size_t>(W) * static_cast<std::size_t>(H) * 4u, 0u);

    // Case 1: Compact "HOLD START FOR MENU" progress pill during active gameplay (0.5s .. 3.0s)
    if (!open_) {
        if (hold_frames_ < kHoldShowBarFrames) return;
        const int bx = 100, by = 188, bw = 184, bh = 24;
        fill_rect(out_rgba, W, H, bx, by, bw, bh, Color{10, 16, 36, 210});
        stroke_rect(out_rgba, W, H, bx, by, bw, bh, Color{245, 200, 48, 255});
        const std::string htxt(ls.hold_start);
        const int tx = bx + std::max(6, (bw - static_cast<int>(htxt.size()) * 8) / 2);
        draw_text(out_rgba, W, H, tx, by + 4, htxt, Color{255, 240, 140, 255});
        const float pct = std::clamp(
            static_cast<float>(hold_frames_) / static_cast<float>(kHoldTriggerFrames), 0.0f, 1.0f);
        const int bar_w = bw - 16;
        const int fill_w = static_cast<int>(pct * static_cast<float>(bar_w));
        fill_rect(out_rgba, W, H, bx + 8, by + 15, bar_w, 5, Color{30, 44, 78, 255});
        fill_rect(out_rgba, W, H, bx + 8, by + 15, fill_w, 5, Color{64, 224, 255, 255});
        return;
    }

    // Case 2: Full Pause / Quick Settings Modal Overlay
    // Subtle dark backdrop so user still sees live video filter/CRT/aspect changes behind the menu!
    fill_rect(out_rgba, W, H, 0, 0, W, H, Color{4, 8, 20, 132});

    const int px = 22, py = 1, pw = 340, ph = 222;
    fill_rect(out_rgba, W, H, px, py, pw, ph, Color{12, 20, 44, 226});
    stroke_rect(out_rgba, W, H, px, py, pw, ph, Color{245, 198, 42, 255});
    stroke_rect(out_rgba, W, H, px + 2, py + 2, pw - 4, ph - 4, Color{52, 168, 240, 220});

    // Header bar
    fill_rect(out_rgba, W, H, px + 3, py + 3, pw - 6, 11, Color{24, 46, 96, 240});
    if (in_replay_menu_) {
        const bool is_pt = (cfg.language == UiLanguage::Portuguese);
        draw_text(out_rgba, W, H, px + 14, py + 5,
                  is_pt ? "REPLAYS DETERMINISTICOS & TAS" : "DETERMINISTIC REPLAYS & TAS",
                  Color{255, 224, 72, 255});
        const int n = static_cast<int>(replay_entries_.size());
        const int total = n + 2; // 0=Start TAS, 1..n=Replays, n+1=Back
        if (replay_selected_ < replay_scroll_) replay_scroll_ = replay_selected_;
        else if (replay_selected_ >= replay_scroll_ + kVisibleRows) replay_scroll_ = replay_selected_ - kVisibleRows + 1;
        replay_scroll_ = std::clamp(replay_scroll_, 0, std::max(0, total - kVisibleRows));

        const int list_y = py + 18;
        const int row_h = 10;
        const int list_w = pw - 18;
        for (int vis = 0; vis < kVisibleRows && (replay_scroll_ + vis) < total; ++vis) {
            const int i = replay_scroll_ + vis;
            const int ry = list_y + vis * row_h;
            const bool sel = (i == replay_selected_);
            if (sel) {
                fill_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{38, 92, 168, 225});
                stroke_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{255, 224, 72, 230});
                draw_text(out_rgba, W, H, px + 9, ry + 1, ">", Color{255, 224, 72, 255});
            }
            const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
            if (i == 0) {
                draw_text(out_rgba, W, H, px + 18, ry + 1,
                          is_pt ? "+ INICIAR MODO TAS (GRAVAR)" : "+ START NEW TAS RECORDING",
                          sel ? Color{140, 255, 160, 255} : Color{110, 225, 145, 255});
            } else if (i <= n) {
                const auto& e = replay_entries_[static_cast<std::size_t>(i - 1)];
                const std::string lbl = e.label.substr(0, 22);
                const std::string met = e.meta.substr(0, 14);
                draw_text(out_rgba, W, H, px + 18, ry + 1, lbl, lbl_col);
                const int vx = px + 6 + list_w - 6 - static_cast<int>(met.size()) * 8;
                draw_text(out_rgba, W, H, vx, ry + 1, met,
                          sel ? Color{120, 248, 255, 255} : Color{148, 192, 236, 255});
            } else {
                draw_text(out_rgba, W, H, px + 18, ry + 1, ls.b_back, lbl_col);
            }
        }
        if (total > kVisibleRows) {
            const int sb_x = px + pw - 9;
            const int sb_y = list_y;
            const int sb_h = kVisibleRows * row_h - 2;
            fill_rect(out_rgba, W, H, sb_x, sb_y, 3, sb_h, Color{24, 38, 72, 200});
            const int thumb_h = std::max(16, (sb_h * kVisibleRows) / total);
            const int max_off = total - kVisibleRows;
            const int thumb_y = sb_y + ((sb_h - thumb_h) * replay_scroll_) / max_off;
            fill_rect(out_rgba, W, H, sb_x, thumb_y, 3, thumb_h, Color{96, 212, 255, 240});
        }
        fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
        if (toast_timer_ > 0 && !toast_msg_.empty()) {
            --toast_timer_;
            const Color tc = (replay_delete_confirm_idx_ >= 0)
                ? Color{255, 110, 90, 255}
                : Color{110, 255, 148, 255};
            draw_text(out_rgba, W, H, px + 10, py + ph - 14, toast_msg_, tc);
        } else {
            draw_text(out_rgba, W, H, px + 10, py + ph - 14,
                      n == 0 ? (is_pt ? "NENHUM REPLAY SALVO AINDA" : "NO SAVED REPLAYS YET")
                             : (is_pt ? "ENT:VER  DEL/HP:APAGAR  ESC:VOLTAR" : "ENT:WATCH  DEL/HP:DEL  ESC:BACK"),
                      Color{164, 186, 218, 255});
        }
        return;
    }
    if (in_patch_menu_) {
        draw_text(out_rgba, W, H, px + 14, py + 5, "RAM PATCHES (XMVSF_PATCHES.INI)", Color{255, 224, 72, 255});
        const int total = static_cast<int>(patch_sections_.size()) + 1;
        if (patch_selected_ < patch_scroll_) patch_scroll_ = patch_selected_;
        else if (patch_selected_ >= patch_scroll_ + kVisibleRows) patch_scroll_ = patch_selected_ - kVisibleRows + 1;
        patch_scroll_ = std::clamp(patch_scroll_, 0, std::max(0, total - kVisibleRows));

        const int list_y = py + 18;
        const int row_h = 10;
        const int list_w = pw - 18;
        for (int vis = 0; vis < kVisibleRows && (patch_scroll_ + vis) < total; ++vis) {
            const int i = patch_scroll_ + vis;
            const int ry = list_y + vis * row_h;
            const bool sel = (i == patch_selected_);
            if (sel) {
                fill_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{38, 92, 168, 225});
                stroke_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{255, 224, 72, 230});
                draw_text(out_rgba, W, H, px + 9, ry + 1, ">", Color{255, 224, 72, 255});
            }
            const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
            if (i < static_cast<int>(patch_sections_.size())) {
                const std::string& sname = patch_sections_[static_cast<std::size_t>(i)];
                const bool on = std::find(cfg.enabled_patch_sections.begin(),
                                          cfg.enabled_patch_sections.end(), sname) != cfg.enabled_patch_sections.end();
                std::string disp = sname.substr(0, 22);
                for (char& ch : disp) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                draw_text(out_rgba, W, H, px + 18, ry + 1, disp, lbl_col);
                const std::string val = on ? "< ON >" : "< OFF >";
                const Color val_col = on ? Color{110, 255, 148, 255} : Color{148, 192, 236, 255};
                const int vx = px + 6 + list_w - 6 - static_cast<int>(val.size()) * 8;
                draw_text(out_rgba, W, H, vx, ry + 1, val, val_col);
            } else {
                draw_text(out_rgba, W, H, px + 18, ry + 1, ls.b_back, lbl_col);
            }
        }
        fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
        draw_text(out_rgba, W, H, px + 10, py + ph - 14,
                  patch_sections_.empty() ? "NO SECTIONS IN EXTRACTED/XMVSF_PATCHES.INI" : ls.footer_main,
                  Color{164, 186, 218, 255});
        return;
    }
    if (in_btn_config_) {
        const bool is_pt = (cfg.language == UiLanguage::Portuguese);
        const bool is_es = (cfg.language == UiLanguage::Spanish);
        const char* hdr = nullptr;
        if (btn_is_keyboard_) {
            if (is_pt)      hdr = (btn_player_ == 0) ? "CONTROLES TECLADO - P1" : "CONTROLES TECLADO - P2";
            else if (is_es) hdr = (btn_player_ == 0) ? "CONTROLES TECLADO - P1" : "CONTROLES TECLADO - P2";
            else            hdr = (btn_player_ == 0) ? "KEYBOARD CONTROLS - P1" : "KEYBOARD CONTROLS - P2";
        } else {
            hdr = (btn_player_ == 0) ? ls.header_btn_p1 : ls.header_btn_p2;
        }
        draw_text(out_rgba, W, H, px + 14, py + 5, hdr, Color{255, 224, 72, 255});

        struct BtnRow {
            const char* label;
            std::string value;
        };
        std::vector<BtnRow> brows;
        brows.reserve(static_cast<std::size_t>(btn_config_item_count()));

        const char* dev_label = is_pt ? "DISPOSITIVO" : is_es ? "DISPOSITIVO" : "DEVICE";
        const char* dev_val = btn_is_keyboard_
            ? ((is_pt || is_es) ? "< TECLADO >" : "< KEYBOARD >")
            : "< GAMEPAD >";
        brows.push_back({ls.b_edit_player, (btn_player_ == 0) ? ls.b_player1 : ls.b_player2});
        brows.push_back({dev_label, dev_val});

        if (btn_is_keyboard_) {
            const auto& kmap = cfg.key_maps[static_cast<std::size_t>(btn_player_)];
            const char* key_prompt = is_pt ? "[ APERTE TECLA... ]"
                                   : is_es ? "[ PULSA TECLA... ]"
                                           : "[ PRESS KEY... ]";
            auto fmt_key = [&](int row_idx, KeyAction act) -> std::string {
                if (capturing_ && btn_selected_ == row_idx) {
                    return key_prompt;
                }
                return std::string("< ") + key_scancode_name(kmap.get(act)) + " >";
            };
            const char* lbl_up    = is_pt ? "CIMA (UP)"    : is_es ? "ARRIBA (UP)"   : "UP";
            const char* lbl_down  = is_pt ? "BAIXO (DOWN)" : is_es ? "ABAJO (DOWN)"  : "DOWN";
            const char* lbl_left  = is_pt ? "ESQ (LEFT)"   : is_es ? "IZQ (LEFT)"    : "LEFT";
            const char* lbl_right = is_pt ? "DIR (RIGHT)"  : is_es ? "DER (RIGHT)"   : "RIGHT";
            brows.push_back({lbl_up,    fmt_key(2,  KeyAction::Up)});
            brows.push_back({lbl_down,  fmt_key(3,  KeyAction::Down)});
            brows.push_back({lbl_left,  fmt_key(4,  KeyAction::Left)});
            brows.push_back({lbl_right, fmt_key(5,  KeyAction::Right)});
            brows.push_back({ls.b_lp,   fmt_key(6,  KeyAction::Lp)});
            brows.push_back({ls.b_mp,   fmt_key(7,  KeyAction::Mp)});
            brows.push_back({ls.b_hp,   fmt_key(8,  KeyAction::Hp)});
            brows.push_back({ls.b_lk,   fmt_key(9,  KeyAction::Lk)});
            brows.push_back({ls.b_mk,   fmt_key(10, KeyAction::Mk)});
            brows.push_back({ls.b_hk,   fmt_key(11, KeyAction::Hk)});
            brows.push_back({ls.b_a1,   fmt_key(12, KeyAction::Assist1)});
            brows.push_back({ls.b_a2,   fmt_key(13, KeyAction::Assist2)});
            brows.push_back({ls.b_start,fmt_key(14, KeyAction::Start)});
            brows.push_back({ls.b_coin, fmt_key(15, KeyAction::Coin)});
            brows.push_back({ls.b_reset, (btn_player_ == 0) ? "WASD+JKL" : "ARROWS+KP"});
            brows.push_back({ls.b_back, ""});
        } else {
            const auto& bmap = cfg.pad_maps[static_cast<std::size_t>(btn_player_)];
            auto fmt_bind = [&](int row_idx, GameButtonAction act) -> std::string {
                if (capturing_ && btn_selected_ == row_idx) {
                    return ls.press_btn_prompt;
                }
                return std::string("< ") + pad_control_name(bmap.get(act)) + " >";
            };
            const char* lbl_up    = is_pt ? "CIMA (UP)"    : is_es ? "ARRIBA (UP)"   : "UP";
            const char* lbl_down  = is_pt ? "BAIXO (DOWN)" : is_es ? "ABAJO (DOWN)"  : "DOWN";
            const char* lbl_left  = is_pt ? "ESQ (LEFT)"   : is_es ? "IZQ (LEFT)"    : "LEFT";
            const char* lbl_right = is_pt ? "DIR (RIGHT)"  : is_es ? "DER (RIGHT)"   : "RIGHT";
            brows.push_back({lbl_up,     fmt_bind(2,  GameButtonAction::Up)});
            brows.push_back({lbl_down,   fmt_bind(3,  GameButtonAction::Down)});
            brows.push_back({lbl_left,   fmt_bind(4,  GameButtonAction::Left)});
            brows.push_back({lbl_right,  fmt_bind(5,  GameButtonAction::Right)});
            brows.push_back({ls.b_lp,    fmt_bind(6,  GameButtonAction::Lp)});
            brows.push_back({ls.b_mp,    fmt_bind(7,  GameButtonAction::Mp)});
            brows.push_back({ls.b_hp,    fmt_bind(8,  GameButtonAction::Hp)});
            brows.push_back({ls.b_lk,    fmt_bind(9,  GameButtonAction::Lk)});
            brows.push_back({ls.b_mk,    fmt_bind(10, GameButtonAction::Mk)});
            brows.push_back({ls.b_hk,    fmt_bind(11, GameButtonAction::Hk)});
            brows.push_back({ls.b_a1,    fmt_bind(12, GameButtonAction::Assist1)});
            brows.push_back({ls.b_a2,    fmt_bind(13, GameButtonAction::Assist2)});
            brows.push_back({ls.b_start, fmt_bind(14, GameButtonAction::Start)});
            brows.push_back({ls.b_coin,  fmt_bind(15, GameButtonAction::Coin)});
            brows.push_back({ls.b_reset, "CAPCOM 6-BTN"});
            brows.push_back({ls.b_back,  ""});
        }

        const int total_rows = static_cast<int>(brows.size());
        const int vis_rows = std::min(total_rows, kBtnVisibleRows);
        const int max_scroll = std::max(0, total_rows - vis_rows);
        if (btn_selected_ < btn_scroll_) btn_scroll_ = btn_selected_;
        if (btn_selected_ >= btn_scroll_ + vis_rows) btn_scroll_ = btn_selected_ - vis_rows + 1;
        btn_scroll_ = std::clamp(btn_scroll_, 0, max_scroll);

        const int list_y = py + 20;
        const int row_h = 13;
        const int list_w = (max_scroll > 0) ? (pw - 18) : (pw - 12);
        for (int vis = 0; vis < vis_rows; ++vis) {
            const int i = btn_scroll_ + vis;
            const int ry = list_y + vis * row_h;
            const bool sel = (i == btn_selected_);
            const bool is_cap = (sel && capturing_);
            if (sel) {
                const Color bg = is_cap ? Color{148, 86, 18, 235} : Color{38, 92, 168, 225};
                const Color br = is_cap ? Color{255, 110, 64, 255} : Color{255, 224, 72, 230};
                fill_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h - 1, bg);
                stroke_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h - 1, br);
            }
            const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
            const Color val_col = is_cap ? Color{255, 255, 120, 255}
                                : (sel ? Color{120, 248, 255, 255} : Color{148, 192, 236, 255});
            if (sel) {
                draw_text(out_rgba, W, H, px + 10, ry + 2, ">", Color{255, 224, 72, 255});
            }
            draw_text(out_rgba, W, H, px + 20, ry + 2, brows[static_cast<std::size_t>(i)].label, lbl_col);
            if (!brows[static_cast<std::size_t>(i)].value.empty()) {
                const auto& val = brows[static_cast<std::size_t>(i)].value;
                const int vx = px + 6 + list_w - 8 - static_cast<int>(val.size()) * 8;
                draw_text(out_rgba, W, H, vx, ry + 2, val, val_col);
            }
        }
        if (max_scroll > 0) {
            const int sb_x = px + pw - 9;
            const int sb_y = list_y;
            const int sb_h = vis_rows * row_h - 2;
            fill_rect(out_rgba, W, H, sb_x, sb_y, 3, sb_h, Color{24, 36, 62, 220});
            const int thumb_h = std::max(14, (sb_h * vis_rows) / total_rows);
            const int thumb_y = sb_y + ((sb_h - thumb_h) * btn_scroll_) / max_scroll;
            fill_rect(out_rgba, W, H, sb_x, thumb_y, 3, thumb_h, Color{255, 224, 72, 235});
        }

        fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
        if (capturing_) {
            const char* cap_footer = btn_is_keyboard_
                ? (is_pt ? "APERTE QUALQUER TECLA  (ESC=CANCELAR)"
                 : is_es ? "PULSA CUALQUIER TECLA  (ESC=CANCELAR)"
                         : "PRESS ANY KEY TO BIND  (ESC=CANCEL)")
                : ls.footer_capture;
            draw_text(out_rgba, W, H, px + 10, py + ph - 14,
                      cap_footer, Color{255, 224, 96, 255});
        } else if (toast_timer_ > 0 && !toast_msg_.empty()) {
            --toast_timer_;
            draw_text(out_rgba, W, H, px + 10, py + ph - 14, toast_msg_, Color{110, 255, 148, 255});
        } else {
            draw_text(out_rgba, W, H, px + 10, py + ph - 14,
                      ls.footer_btn, Color{170, 202, 238, 255});
        }
        return;
    }

    draw_text(out_rgba, W, H, px + 14, py + 5, ls.header_main, Color{255, 224, 72, 255});

    // Build rows
    const char* filter_str = (cfg.filter_mode == FilterMode::Bilinear) ? "< BILINEAR >"
                           : (cfg.filter_mode == FilterMode::SharpBilinear) ? "< SHARP-BL >"
                           : "< NEAREST >";
    const char* crt_str = (cfg.crt_mode == CrtMode::Scanlines) ? "< SCANLINES >"
                        : (cfg.crt_mode == CrtMode::CrtCabinet) ? "< CRT CABINET >"
                        : ls.v_off;
    const char* aspect_str = (cfg.aspect_mode == AspectMode::Arcade4x3) ? "< ARCADE 4:3 >"
                           : (cfg.aspect_mode == AspectMode::Stretch) ? "< STRETCH >"
                           : "< NATIVE >";
    const char* fs_str = cfg.fullscreen ? ls.v_fullscreen : ls.v_windowed;
    const char* res_str = cfg.widescreen ? "< 416X224 WIDE >" : "< 384X224 ORIG >";
    const char* aud_str = !status.audio_available ? "N/A"
                        : (cfg.audio_muted ? ls.v_muted : ls.v_audio_on);
    const char* pad_str = cfg.swap_pads ? ls.v_pad_swap : ls.v_pad_norm;
    const char* sec_str = cfg.secret_roster ? ls.v_sec_on : ls.v_off_arcade;
    const char* bst_str = !cfg.secret_roster ? ls.v_disabled
                        : (cfg.secret_boost ? ls.v_bst_on : ls.v_off_normal);
    const char* pry_str = (cfg.parry_mode == ParryMode::Off) ? ls.v_off_arcade
                        : (cfg.parry_mode == ParryMode::Easy) ? ls.v_parry_easy
                        : ls.v_parry_classic;
    const char* trn_str = (cfg.training_mode == TrainingMode::P2Infinite) ? ls.v_trn_p2
                        : (cfg.training_mode == TrainingMode::Full) ? ls.v_trn_full
                        : ls.v_off_arcade;
    const char* tdsp_str = (cfg.training_mode == TrainingMode::Off) ? ls.v_trn_off
                         : (cfg.training_hitboxes && (cfg.training_inputs || cfg.training_framedata)) ? ls.v_tdsp_all
                         : cfg.training_hitboxes ? ls.v_tdsp_box
                         : (cfg.training_inputs || cfg.training_framedata) ? ls.v_tdsp_inp
                         : ls.v_tdsp_min;
    const char* team_str = (cfg.team_mode == TeamMode::Mvc2_3v3) ? "< 3V3 MVC2 >" : "< 2V2 ARCADE >";
    const char* ad_label = (cfg.language == UiLanguage::Portuguese) ? "DASH AEREO" : "AIR DASH";
    const char* ad_str   = (cfg.air_dash_mode == AirDashMode::TwoWay) ? "< 2-WAY (F/B) >"
                         : (cfg.air_dash_mode == AirDashMode::EightWay) ? "< 8-WAY MVC2 >"
                         : ls.v_off_arcade;
    const char* rl_label = (cfg.language == UiLanguage::Portuguese) ? "ESQUIVA ROLL"
                         : (cfg.language == UiLanguage::Spanish) ? "ESQUIVA ROLL"
                         : "ROLL DODGE";
    const char* rl_str   = (cfg.roll_mode == RollMode::Classic) ? "< CLASSIC >"
                         : (cfg.roll_mode == RollMode::KofGuard) ? "< KOF+GUARD >"
                         : ls.v_off_arcade;
    const char* stg_label = (cfg.language == UiLanguage::Portuguese) ? "SELETOR FASE"
                          : (cfg.language == UiLanguage::Spanish) ? "ESCENARIO"
                          : "STAGE SELECT";
    static constexpr std::array<const char*, 11> kStageValueNames = {{
        "< 00: APOCALYPSE >",
        "< 01: SHOWDOWN >",
        "< 02: DEATH VALLEY >",
        "< 03: THE CATARACT >",
        "< 04: TEMPLE FISTS >",
        "< 05: HILLTOP >",
        "< 06: MANHATTAN >",
        "< 07: INFERNO >",
        "< 08: CODE RED >",
        "< 09: DEAD OR LIVE >",
        "< 10: MALL MAYHEM >",
    }};
    const char* stg_str = (cfg.stage_select >= 0 && cfg.stage_select <= 10)
                        ? kStageValueNames[static_cast<std::size_t>(cfg.stage_select)]
                        : "< AUTO (ARCADE) >";

    char patch_val[48]{};
    if (patch_sections_.empty()) {
        std::snprintf(patch_val, sizeof(patch_val), "[NONE]");
    } else {
        int active_cnt = 0;
        for (const auto& sname : patch_sections_) {
            if (std::find(cfg.enabled_patch_sections.begin(),
                          cfg.enabled_patch_sections.end(), sname) != cfg.enabled_patch_sections.end()) {
                ++active_cnt;
            }
        }
        std::snprintf(patch_val, sizeof(patch_val), "< %d/%zu ON >", active_cnt, patch_sections_.size());
    }

    char load_val[32]{};
    if (status.has_savestate) {
        std::snprintf(load_val, sizeof(load_val), "%s%llu",
                      ls.v_frame_prefix, static_cast<unsigned long long>(status.saved_frame));
    } else {
        std::snprintf(load_val, sizeof(load_val), "%s", ls.v_empty);
    }

    char rep_val[32]{};
    std::snprintf(rep_val, sizeof(rep_val), "[%zu SAVED]", replay_entries_.size());
    const char* guard_str = (cfg.training_guard == DummyGuardMode::Always) ? "< ALWAYS >"
                          : (cfg.training_guard == DummyGuardMode::AfterFirstHit) ? "< AFTER 1ST >"
                          : "< OFF >";
    const char* slot_str  = (cfg.training_dummy_slot == DummySlotMode::Slot2) ? "< SLOT 2 >"
                          : (cfg.training_dummy_slot == DummySlotMode::Slot3) ? "< SLOT 3 >"
                          : (cfg.training_dummy_slot == DummySlotMode::Random) ? "< RANDOM >"
                          : "< SLOT 1 >";

    struct Row {
        const char* label;
        std::string value;
    };
    const std::array<Row, kItemCount> rows = {{
        {ls.m_resume,        ""},
        {ls.m_language,      ls.lang_value},
        {ls.m_filter,        filter_str},
        {ls.m_crt,           crt_str},
        {ls.m_aspect,        aspect_str},
        {ls.m_display,       fs_str},
        {ls.m_resolution,    res_str},
        {ls.m_audio,         aud_str},
        {ls.m_gamepads,      pad_str},
        {ls.m_btn_config,    ls.v_edit_pads},
        {ls.m_secret_roster, sec_str},
        {ls.m_secret_boost,  bst_str},
        {ls.m_parry,         pry_str},
        {ls.m_training,      trn_str},
        {ls.m_train_disp,    tdsp_str},
        {ls.m_team_mode,     team_str},
        {"RAM PATCHES",      patch_val},
        {ad_label,           ad_str},
        {rl_label,           rl_str},
        {"COMBO BREAKER",    cfg.combo_breaker_mode == ComboBreakerMode::On ? "< ON >" : ls.v_off_arcade},
        {"FREE PLAY",        cfg.free_play ? "< ON >" : "< OFF >"},
        {"6-BTN COLORS",     cfg.custom_colors ? "< ON >" : ls.v_off_arcade},
        {stg_label,          stg_str},
        {"AUTO REPLAY",      cfg.auto_replay ? "< ON (50) >" : "< OFF >"},
        {"REPLAYS / TAS",    rep_val},
        {"DUMMY GUARD",      guard_str},
        {"DUMMY SLOT",       slot_str},
        {ls.m_save_state,    ls.v_capture},
        {ls.m_load_state,    load_val},
        {ls.m_screenshot,    ls.v_save_ppm},
        {ls.m_test_menu,     ls.v_hw_f2},
        {ls.m_reset,         ls.v_reboot},
        {ls.m_quit,          ls.v_exit},
    }};

    // Smooth scrolling viewport so all items breathe cleanly with 10px rows and never touch the footer
    if (selected_ < scroll_offset_) {
        scroll_offset_ = selected_;
    } else if (selected_ >= scroll_offset_ + kVisibleRows) {
        scroll_offset_ = selected_ - kVisibleRows + 1;
    }
    scroll_offset_ = std::clamp(scroll_offset_, 0, std::max(0, kItemCount - kVisibleRows));

    const int list_y = py + 18;
    const int row_h = 10;
    const int list_w = pw - 18; // Leave 6px room for vertical scrollbar on the right
    for (int vis = 0; vis < kVisibleRows && (scroll_offset_ + vis) < kItemCount; ++vis) {
        const int i = scroll_offset_ + vis;
        const int ry = list_y + vis * row_h;
        const bool sel = (i == selected_);
        if (sel) {
            fill_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{38, 92, 168, 225});
            stroke_rect(out_rgba, W, H, px + 6, ry - 1, list_w, row_h, Color{255, 224, 72, 230});
        }
        const Color lbl_col = sel ? Color{255, 240, 110, 255} : Color{216, 228, 248, 255};
        const Color val_col = sel ? Color{120, 248, 255, 255} : Color{148, 192, 236, 255};
        if (sel) {
            draw_text(out_rgba, W, H, px + 9, ry + 1, ">", Color{255, 224, 72, 255});
        }
        draw_text(out_rgba, W, H, px + 18, ry + 1, rows[static_cast<std::size_t>(i)].label, lbl_col);
        if (!rows[static_cast<std::size_t>(i)].value.empty()) {
            const auto& val = rows[static_cast<std::size_t>(i)].value;
            const int vx = px + 6 + list_w - 6 - static_cast<int>(val.size()) * 8;
            draw_text(out_rgba, W, H, vx, ry + 1, val, val_col);
        }
    }

    // Crisp vertical scrollbar indicator on the right edge
    if (kItemCount > kVisibleRows) {
        const int sb_x = px + pw - 9;
        const int sb_y = list_y;
        const int sb_h = kVisibleRows * row_h - 2;
        fill_rect(out_rgba, W, H, sb_x, sb_y, 3, sb_h, Color{24, 38, 72, 200});
        const int thumb_h = std::max(16, (sb_h * kVisibleRows) / kItemCount);
        const int max_off = kItemCount - kVisibleRows;
        const int thumb_y = sb_y + ((sb_h - thumb_h) * scroll_offset_) / max_off;
        fill_rect(out_rgba, W, H, sb_x, thumb_y, 3, thumb_h, Color{96, 212, 255, 240});
    }

    // Footer / Toast status bar
    fill_rect(out_rgba, W, H, px + 3, py + ph - 17, pw - 6, 14, Color{10, 16, 32, 235});
    if (toast_timer_ > 0 && !toast_msg_.empty()) {
        --toast_timer_;
        draw_text(out_rgba, W, H, px + 10, py + ph - 14, toast_msg_, Color{110, 255, 148, 255});
    } else {
        draw_text(out_rgba, W, H, px + 10, py + ph - 14,
                  ls.footer_main, Color{164, 186, 218, 255});
    }
}

} // namespace xmvsf::hal
