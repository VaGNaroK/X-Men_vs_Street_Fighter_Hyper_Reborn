#pragma once

#include "xmvsf/core/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace xmvsf::net {

/// Persistent per-installation player identity for Online Lobby & GGPO Netplay.
///
/// - `player_id` is a unique 64-bit hex ID generated once per installation.
/// - `auth_token` is a 128-bit secret hex token proving ownership of `player_id`
///   to the Lobby Server so no other player can hijack the reserved `nickname`.
/// - Stored in the persistent per-user config directory (`%APPDATA%/xmvsf-hyper-reborn/`
///   on Windows, `$XDG_CONFIG_HOME/xmvsf-hyper-reborn/` or `~/.config/xmvsf-hyper-reborn/`
///   on Linux/macOS) so upgrading versions or re-extracting ROM assets never rotates `player_id`.
struct PlayerIdentity {
    u64 player_id = 0u;
    std::string player_id_hex;  // 16 uppercase hex chars
    std::string auth_token_hex; // 32 uppercase hex chars (private)
    std::string nickname;       // 3..14 uppercase ASCII [A-Z0-9_-]
    std::string country;        // 2 uppercase ISO-3166-1 alpha-2 chars (e.g. "BR")
    std::string lobby_addr;     // Last used Lobby server "host:port" (remembered by Launcher)
    bool accept_challenges = true;
};

/// Formats a 64-bit player ID as 16 uppercase hex characters.
[[nodiscard]] std::string format_player_id_hex(u64 id);

/// Parses a 16-char hex player ID (returns 0 on invalid input).
[[nodiscard]] u64 parse_player_id_hex(std::string_view hex) noexcept;

/// Sanitizes a user-chosen nickname to 3..14 uppercase `[A-Z0-9_-]` chars.
[[nodiscard]] std::string sanitize_nickname(std::string_view raw, u64 fallback_id = 0u);

/// Sanitizes a 2-letter ISO country code to uppercase `[A-Z][A-Z]` (fallback `"BR"` or `"XX"`).
[[nodiscard]] std::string sanitize_country_code(std::string_view raw);

/// Loads `<path>`, or generates a fresh CSPRNG identity and saves it if missing/corrupt.
[[nodiscard]] bool load_or_create_identity(const std::filesystem::path& path, PlayerIdentity& out);

/// Persists `id` cleanly to `<path>` (preserving `player_id` and `auth_token`).
[[nodiscard]] bool save_identity(const std::filesystem::path& path, const PlayerIdentity& id);

/// Resolves the persistent per-user online profile directory outside any versioned/ROM folder:
/// - `XMVSF_PROFILE_DIR` env var if set (useful for multi-instance testing)
/// - Windows: `%APPDATA%/xmvsf-hyper-reborn` (fallback `%LOCALAPPDATA%` / `%USERPROFILE%/.config`)
/// - POSIX: `$XDG_CONFIG_HOME/xmvsf-hyper-reborn` (fallback `$HOME/.config/xmvsf-hyper-reborn`)
/// - Fallback: `fallback_dir` if no user home/config env vars are available.
[[nodiscard]] std::filesystem::path resolve_user_profile_dir(
    const std::filesystem::path& fallback_dir = {});

/// Resolves `<profile_dir>/<filename>` and automatically migrates `<legacy_dir>/<filename>`
/// on first run if the new file does not exist yet.
[[nodiscard]] std::filesystem::path resolve_persistent_profile_file(
    std::string_view filename, const std::filesystem::path& legacy_dir);

} // namespace xmvsf::net
