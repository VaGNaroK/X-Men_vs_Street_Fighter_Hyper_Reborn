#include "xmvsf/net/player_identity.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>

namespace xmvsf::net {

namespace {

[[nodiscard]] std::string trim_ws(std::string_view sv) {
    std::size_t a = 0u;
    while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a]))) ++a;
    std::size_t b = sv.size();
    while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1u]))) --b;
    return std::string(sv.substr(a, b - a));
}

[[nodiscard]] u64 random_u64() {
    std::random_device rd;
    const u64 hi = static_cast<u64>(rd());
    const u64 lo = static_cast<u64>(rd());
    const u64 v = (hi << 32u) | lo;
    return (v != 0u) ? v : 0x5856534612345678ULL;
}

[[nodiscard]] std::string generate_token_hex() {
    const u64 a = random_u64();
    const u64 b = random_u64();
    char buf[33]{};
    std::snprintf(buf, sizeof(buf), "%016llX%016llX",
                  static_cast<unsigned long long>(a),
                  static_cast<unsigned long long>(b));
    return std::string(buf);
}

[[nodiscard]] bool is_valid_hex(std::string_view s, std::size_t exact_len) noexcept {
    if (s.size() != exact_len) return false;
    for (char ch : s) {
        if (!std::isxdigit(static_cast<unsigned char>(ch))) return false;
    }
    return true;
}

} // namespace

std::string format_player_id_hex(u64 id) {
    char buf[17]{};
    std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(id));
    return std::string(buf);
}

u64 parse_player_id_hex(std::string_view hex) noexcept {
    if (!is_valid_hex(hex, 16u)) return 0u;
    u64 v = 0u;
    for (char ch : hex) {
        v <<= 4u;
        if (ch >= '0' && ch <= '9') v |= static_cast<u64>(ch - '0');
        else if (ch >= 'A' && ch <= 'F') v |= static_cast<u64>(10 + (ch - 'A'));
        else if (ch >= 'a' && ch <= 'f') v |= static_cast<u64>(10 + (ch - 'a'));
    }
    return v;
}

std::string sanitize_nickname(std::string_view raw, u64 fallback_id) {
    std::string out;
    out.reserve(14u);
    for (char ch : raw) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalnum(uc) || ch == '_' || ch == '-') {
            out.push_back(static_cast<char>(std::toupper(uc)));
            if (out.size() >= 14u) break;
        }
    }
    if (out.size() < 3u) {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "P_%04X", static_cast<unsigned>(fallback_id & 0xFFFFu));
        return std::string(buf);
    }
    return out;
}

std::string sanitize_country_code(std::string_view raw) {
    std::string out;
    out.reserve(2u);
    for (char ch : raw) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (std::isalpha(uc)) {
            out.push_back(static_cast<char>(std::toupper(uc)));
            if (out.size() == 2u) break;
        }
    }
    return (out.size() == 2u) ? out : std::string("XX");
}

bool load_or_create_identity(const std::filesystem::path& path, PlayerIdentity& out) {
    out = PlayerIdentity{};
    bool loaded = false;

    if (std::ifstream ifs(path); ifs.is_open()) {
        std::string line;
        while (std::getline(ifs, line)) {
            const std::size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = trim_ws(std::string_view(line).substr(0u, eq));
            const std::string val = trim_ws(std::string_view(line).substr(eq + 1u));
            if (key == "player_id" && is_valid_hex(val, 16u)) {
                out.player_id = parse_player_id_hex(val);
                out.player_id_hex = format_player_id_hex(out.player_id);
            } else if (key == "auth_token" && is_valid_hex(val, 32u)) {
                out.auth_token_hex = val;
            } else if (key == "nickname") {
                out.nickname = val;
            } else if (key == "country") {
                out.country = val;
            } else if (key == "lobby_addr") {
                out.lobby_addr = val;
            } else if (key == "accept_challenges") {
                out.accept_challenges = (val != "0" && val != "false" && val != "off");
            }
        }
        loaded = (out.player_id != 0u && is_valid_hex(out.auth_token_hex, 32u));
    }

    if (!loaded) {
        out.player_id = random_u64();
        out.player_id_hex = format_player_id_hex(out.player_id);
        out.auth_token_hex = generate_token_hex();
        out.nickname = sanitize_nickname(out.nickname, out.player_id);
        out.country = out.country.empty() ? std::string("BR") : sanitize_country_code(out.country);
        return save_identity(path, out);
    }

    out.nickname = sanitize_nickname(out.nickname, out.player_id);
    out.country = out.country.empty() ? std::string("BR") : sanitize_country_code(out.country);
    return true;
}

bool save_identity(const std::filesystem::path& path, const PlayerIdentity& id) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << "# XMVSF: Hyper Reborn - Persistent Online Player Identity (DO NOT SHARE auth_token)\n";
    ofs << "player_id=" << format_player_id_hex(id.player_id) << "\n";
    ofs << "auth_token=" << id.auth_token_hex << "\n";
    ofs << "nickname=" << sanitize_nickname(id.nickname, id.player_id) << "\n";
    ofs << "country=" << sanitize_country_code(id.country) << "\n";
    ofs << "lobby_addr=" << id.lobby_addr << "\n";
    ofs << "accept_challenges=" << (id.accept_challenges ? 1 : 0) << "\n";
    return ofs.good();
}

std::filesystem::path resolve_user_profile_dir(const std::filesystem::path& fallback_dir) {
    auto get_env_str = [](const char* name) -> std::string {
        const char* val = std::getenv(name);
        return (val && *val) ? std::string(val) : std::string{};
    };

    if (const std::string override_dir = get_env_str("XMVSF_PROFILE_DIR"); !override_dir.empty()) {
        return std::filesystem::path(override_dir);
    }

#ifdef _WIN32
    if (const std::string appdata = get_env_str("APPDATA"); !appdata.empty()) {
        return std::filesystem::path(appdata) / "xmvsf-hyper-reborn";
    }
    if (const std::string local_appdata = get_env_str("LOCALAPPDATA"); !local_appdata.empty()) {
        return std::filesystem::path(local_appdata) / "xmvsf-hyper-reborn";
    }
    if (const std::string userprofile = get_env_str("USERPROFILE"); !userprofile.empty()) {
        return std::filesystem::path(userprofile) / ".config" / "xmvsf-hyper-reborn";
    }
#else
    if (const std::string xdg_cfg = get_env_str("XDG_CONFIG_HOME"); !xdg_cfg.empty()) {
        return std::filesystem::path(xdg_cfg) / "xmvsf-hyper-reborn";
    }
    if (const std::string home = get_env_str("HOME"); !home.empty()) {
        return std::filesystem::path(home) / ".config" / "xmvsf-hyper-reborn";
    }
#endif

    return fallback_dir;
}

std::filesystem::path resolve_persistent_profile_file(
    std::string_view filename, const std::filesystem::path& legacy_dir) {
    const std::filesystem::path profile_dir = resolve_user_profile_dir(legacy_dir);
    const std::filesystem::path target = profile_dir / std::filesystem::path(filename);

    std::error_code ec;
    if (!std::filesystem::exists(target, ec) && !legacy_dir.empty()) {
        const std::filesystem::path legacy = legacy_dir / std::filesystem::path(filename);
        if (legacy != target && std::filesystem::is_regular_file(legacy, ec)) {
            if (target.has_parent_path()) {
                std::filesystem::create_directories(target.parent_path(), ec);
            }
            (void)std::filesystem::copy_file(
                legacy, target, std::filesystem::copy_options::skip_existing, ec);
        }
    }
    return target;
}

} // namespace xmvsf::net
