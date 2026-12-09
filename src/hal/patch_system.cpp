#include "xmvsf/hal/patch_system.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>

namespace xmvsf::hal {

namespace {

[[nodiscard]] std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] std::string to_lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] std::string_view strip_inline_comment(std::string_view sv) noexcept {
    const std::size_t pos_hash = sv.find('#');
    const std::size_t pos_semi = sv.find(';');
    const std::size_t cut = std::min(pos_hash, pos_semi);
    if (cut != std::string_view::npos) {
        sv = sv.substr(0, cut);
    }
    return trim_sv(sv);
}

[[nodiscard]] bool parse_u64_token(std::string_view raw, u64& out) noexcept {
    std::string_view tok = trim_sv(raw);
    if (tok.empty()) return false;

    int base = 10;
    if (tok.size() >= 2u && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
        tok.remove_prefix(2);
        base = 16;
    } else if (tok[0] == '$') {
        tok.remove_prefix(1);
        base = 16;
    }
    if (tok.empty()) return false;

    u64 val = 0u;
    const char* begin = tok.data();
    const char* end   = tok.data() + tok.size();
    const auto [ptr, ec] = std::from_chars(begin, end, val, base);
    if (ec != std::errc{} || ptr != end) return false;
    out = val;
    return true;
}

[[nodiscard]] bool is_writable_cps2_ram(u32 addr, PatchValueType type) noexcept {
    const u32 width = (type == PatchValueType::U8) ? 1u : ((type == PatchValueType::U16) ? 2u : 4u);
    if (width > 1u && (addr & 1u) != 0u) return false; // M68k requires even alignment for word/long

    const u32 end_incl = addr + width - 1u;
    if (end_incl < addr) return false; // overflow

    // Writable M68k RAM regions: Work RAM (0xFF0000..0xFFFFFF), Extended Virtual RAM (0xFE0000..0xFEFFFF),
    // and CPS-2 VRAM / CRAM / OBJ RAM (0x900000..0x92FFFF).
    const bool in_wram  = (addr >= 0x00FF0000u && end_incl <= 0x00FFFFFFu);
    const bool in_ext   = (addr >= 0x00FE0000u && end_incl <= 0x00FEFFFFu);
    const bool in_vram  = (addr >= 0x00900000u && end_incl <= 0x0092FFFFu);
    return in_wram || in_ext || in_vram;
}

[[nodiscard]] std::vector<std::string_view> split_csv(std::string_view sv) {
    std::vector<std::string_view> parts;
    std::size_t start = 0u;
    while (start <= sv.size()) {
        const std::size_t comma = sv.find(',', start);
        if (comma == std::string_view::npos) {
            parts.push_back(trim_sv(sv.substr(start)));
            break;
        }
        parts.push_back(trim_sv(sv.substr(start, comma - start)));
        start = comma + 1u;
    }
    return parts;
}

void write_patch_value(MemoryBus& bus, const PatchEntry& e) noexcept {
    switch (e.type) {
        case PatchValueType::U8:
            bus.write8(e.address, static_cast<u8>(e.value & 0xFFu));
            break;
        case PatchValueType::U16:
            bus.write16(e.address, static_cast<u16>(e.value & 0xFFFFu));
            break;
        case PatchValueType::U32:
            bus.write32(e.address, e.value);
            break;
    }
}

void fnv1a_mix(u32& h, u32 v) noexcept {
    for (int i = 0; i < 4; ++i) {
        h ^= static_cast<u8>((v >> (i * 8)) & 0xFFu);
        h *= 16777619u;
    }
}

} // namespace

void PatchSystem::clear() noexcept {
    sections_.clear();
    state_ = Snapshot{};
}

void PatchSystem::reset_runtime_state() noexcept {
    state_ = Snapshot{};
}

PatchParseResult PatchSystem::load_from_string(std::string_view ini_text) {
    clear();
    PatchParseResult res{};

    std::size_t current_sec = static_cast<std::size_t>(-1);
    std::size_t line_no = 0u;
    std::size_t pos = 0u;

    while (pos <= ini_text.size()) {
        const std::size_t nl = ini_text.find('\n', pos);
        std::string_view raw_line = (nl == std::string_view::npos)
            ? ini_text.substr(pos)
            : ini_text.substr(pos, nl - pos);
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.remove_suffix(1);
        }
        ++line_no;

        const std::string_view line = strip_inline_comment(raw_line);
        if (!line.empty()) {
            if (line.front() == '[') {
                if (line.back() != ']' || line.size() <= 2u) {
                    res.ok = false;
                    res.errors.push_back("line " + std::to_string(line_no) + ": malformed section header");
                } else {
                    const std::string_view sec_name = trim_sv(line.substr(1, line.size() - 2u));
                    if (sec_name.empty()) {
                        res.ok = false;
                        res.errors.push_back("line " + std::to_string(line_no) + ": empty section name");
                    } else {
                        // Reuse existing section if declared again, else append new (off by default)
                        auto it = std::find_if(sections_.begin(), sections_.end(),
                                               [&](const PatchSection& s) { return s.name == sec_name; });
                        if (it != sections_.end()) {
                            current_sec = static_cast<std::size_t>(it - sections_.begin());
                        } else {
                            sections_.push_back(PatchSection{std::string(sec_name), false, {}});
                            current_sec = sections_.size() - 1u;
                        }
                    }
                }
            } else {
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos) {
                    res.ok = false;
                    res.errors.push_back("line " + std::to_string(line_no) + ": expected 'patch = address, type, mode, value'");
                } else {
                    const std::string key = to_lower_copy(trim_sv(line.substr(0, eq)));
                    const std::string_view rhs = trim_sv(line.substr(eq + 1u));
                    if (key != "patch") {
                        res.ok = false;
                        res.errors.push_back("line " + std::to_string(line_no) + ": unknown key '" + key + "'");
                    } else if (current_sec >= sections_.size()) {
                        res.ok = false;
                        res.errors.push_back("line " + std::to_string(line_no) + ": 'patch' entry outside any [section]");
                    } else {
                        const auto parts = split_csv(rhs);
                        if (parts.size() != 4u) {
                            res.ok = false;
                            res.errors.push_back("line " + std::to_string(line_no) + ": expected 4 comma-separated fields (address, type, mode, value)");
                        } else {
                            u64 addr64 = 0u;
                            u64 val64  = 0u;
                            const std::string type_s = to_lower_copy(parts[1]);
                            const std::string mode_s = to_lower_copy(parts[2]);

                            bool type_ok = true;
                            PatchValueType ptype = PatchValueType::U8;
                            if (type_s == "u8")       ptype = PatchValueType::U8;
                            else if (type_s == "u16") ptype = PatchValueType::U16;
                            else if (type_s == "u32") ptype = PatchValueType::U32;
                            else type_ok = false;

                            bool mode_ok = true;
                            PatchMode pmode = PatchMode::Freeze;
                            if (mode_s == "write_once")  pmode = PatchMode::WriteOnce;
                            else if (mode_s == "freeze") pmode = PatchMode::Freeze;
                            else mode_ok = false;

                            if (!parse_u64_token(parts[0], addr64) || addr64 > 0x00FFFFFFu) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid 24-bit address '" + std::string(parts[0]) + "'");
                            } else if (!type_ok) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid type '" + std::string(parts[1]) + "' (expected u8, u16, or u32)");
                            } else if (!mode_ok) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid mode '" + std::string(parts[2]) + "' (expected write_once or freeze)");
                            } else if (!parse_u64_token(parts[3], val64)) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid value '" + std::string(parts[3]) + "'");
                            } else {
                                const u64 max_val = (ptype == PatchValueType::U8) ? 0xFFu
                                                  : ((ptype == PatchValueType::U16) ? 0xFFFFu : 0xFFFFFFFFu);
                                const u32 addr32 = static_cast<u32>(addr64);
                                if (val64 > max_val) {
                                    res.ok = false;
                                    res.errors.push_back("line " + std::to_string(line_no) + ": value out of range for " + type_s);
                                } else if (!is_writable_cps2_ram(addr32, ptype)) {
                                    res.ok = false;
                                    res.errors.push_back("line " + std::to_string(line_no) + ": address '" + std::string(parts[0]) + "' is not aligned/writable CPS-2 RAM");
                                } else {
                                    sections_[current_sec].entries.push_back(PatchEntry{
                                        addr32,
                                        ptype,
                                        pmode,
                                        static_cast<u32>(val64),
                                        line_no
                                    });
                                }
                            }
                        }
                    }
                }
            }
        }

        if (nl == std::string_view::npos) break;
        pos = nl + 1u;
    }

    return res;
}

PatchParseResult PatchSystem::load_from_file(const std::filesystem::path& path) {
    clear();
    if (!std::filesystem::exists(path)) {
        return PatchParseResult{true, {}};
    }
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        return PatchParseResult{false, {"failed to open patches file: " + path.string()}};
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return load_from_string(ss.str());
}

void PatchSystem::apply_pre_frame(MemoryBus& bus) noexcept {
    std::size_t flat_idx = 0u;
    for (const auto& sec : sections_) {
        if (!sec.enabled) {
            flat_idx += sec.entries.size();
            continue;
        }
        for (const auto& e : sec.entries) {
            if (e.mode == PatchMode::Freeze) {
                write_patch_value(bus, e);
            } else if (e.mode == PatchMode::WriteOnce) {
                if (flat_idx < kMaxTrackedPatches && state_.applied_once[flat_idx] == 0u) {
                    write_patch_value(bus, e);
                    state_.applied_once[flat_idx] = 1u;
                }
            }
            ++flat_idx;
        }
    }
}

bool PatchSystem::set_section_enabled(std::string_view name, bool enabled) noexcept {
    for (auto& sec : sections_) {
        if (sec.name == name) {
            sec.enabled = enabled;
            return true;
        }
    }
    return false;
}

bool PatchSystem::is_section_enabled(std::string_view name) const noexcept {
    for (const auto& sec : sections_) {
        if (sec.name == name) {
            return sec.enabled;
        }
    }
    return false;
}

bool PatchSystem::any_active() const noexcept {
    for (const auto& sec : sections_) {
        if (sec.enabled && !sec.entries.empty()) {
            return true;
        }
    }
    return false;
}

u32 PatchSystem::config_hash() const noexcept {
    u32 h = 2166136261u;
    for (const auto& sec : sections_) {
        if (!sec.enabled) continue;
        for (char ch : sec.name) {
            h ^= static_cast<u8>(ch);
            h *= 16777619u;
        }
        for (const auto& e : sec.entries) {
            fnv1a_mix(h, e.address);
            fnv1a_mix(h, static_cast<u32>(e.type));
            fnv1a_mix(h, static_cast<u32>(e.mode));
            fnv1a_mix(h, e.value);
        }
    }
    return h;
}

} // namespace xmvsf::hal
