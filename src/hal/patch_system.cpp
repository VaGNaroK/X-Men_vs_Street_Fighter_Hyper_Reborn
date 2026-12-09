#include "xmvsf/hal/patch_system.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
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

[[nodiscard]] u32 read_bus_typed(const MemoryBus& bus, u32 addr, PatchValueType type) noexcept {
    switch (type) {
        case PatchValueType::U8:  return bus.read8(addr);
        case PatchValueType::U16: return bus.read16(addr);
        case PatchValueType::U32: return bus.read32(addr);
    }
    return 0u;
}

[[nodiscard]] bool eval_patch_cond(const MemoryBus& bus, const PatchEntry& e) noexcept {
    const u32 lhs = read_bus_typed(bus, e.cond_address, e.cond_type);
    const u32 rhs = e.cond_value;
    switch (e.cond_op) {
        case PatchCondOp::Eq: return lhs == rhs;
        case PatchCondOp::Ne: return lhs != rhs;
        case PatchCondOp::Lt: return lhs <  rhs;
        case PatchCondOp::Le: return lhs <= rhs;
        case PatchCondOp::Gt: return lhs >  rhs;
        case PatchCondOp::Ge: return lhs >= rhs;
    }
    return false;
}

[[nodiscard]] bool parse_value_type(std::string_view sv, PatchValueType& out) noexcept {
    const std::string low = to_lower_copy(sv);
    if (low == "u8")  { out = PatchValueType::U8;  return true; }
    if (low == "u16") { out = PatchValueType::U16; return true; }
    if (low == "u32") { out = PatchValueType::U32; return true; }
    return false;
}

[[nodiscard]] bool parse_cond_op(std::string_view sv, PatchCondOp& out) noexcept {
    const std::string low = to_lower_copy(sv);
    if (low == "==" || low == "eq") { out = PatchCondOp::Eq; return true; }
    if (low == "!=" || low == "ne") { out = PatchCondOp::Ne; return true; }
    if (low == "<"  || low == "lt") { out = PatchCondOp::Lt; return true; }
    if (low == "<=" || low == "le") { out = PatchCondOp::Le; return true; }
    if (low == ">"  || low == "gt") { out = PatchCondOp::Gt; return true; }
    if (low == ">=" || low == "ge") { out = PatchCondOp::Ge; return true; }
    return false;
}

[[nodiscard]] u64 max_value_for_type(PatchValueType t) noexcept {
    if (t == PatchValueType::U8)  return 0xFFu;
    if (t == PatchValueType::U16) return 0xFFFFu;
    return 0xFFFFFFFFu;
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
    watch_events_.clear();
}

void PatchSystem::reset_runtime_state() noexcept {
    state_ = Snapshot{};
    for (auto& sec : sections_) {
        for (auto& w : sec.watches) {
            w.initialized = false;
            w.last_value = 0u;
            w.last_write_pc = 0u;
            w.has_write_pc = false;
        }
    }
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
                            sections_.push_back(PatchSection{std::string(sec_name), false, {}, {}});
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
                    if (key != "patch" && key != "watch") {
                        res.ok = false;
                        res.errors.push_back("line " + std::to_string(line_no) + ": unknown key '" + key + "'");
                    } else if (current_sec >= sections_.size()) {
                        res.ok = false;
                        res.errors.push_back("line " + std::to_string(line_no) + ": '" + key + "' entry outside any [section]");
                    } else if (key == "watch") {
                        const auto parts = split_csv(rhs);
                        if (parts.size() < 2u || parts.size() > 3u) {
                            res.ok = false;
                            res.errors.push_back("line " + std::to_string(line_no) + ": watch requires 2 or 3 fields (address, type [, label])");
                        } else {
                            u64 addr64 = 0u;
                            PatchValueType wtype = PatchValueType::U8;
                            if (!parse_u64_token(parts[0], addr64) || addr64 > 0x00FFFFFFu) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid 24-bit watch address '" + std::string(parts[0]) + "'");
                            } else if (!parse_value_type(parts[1], wtype)) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid watch type '" + std::string(parts[1]) + "'");
                            } else if (wtype != PatchValueType::U8 && (addr64 & 1u) != 0u) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": unaligned watch address '" + std::string(parts[0]) + "'");
                            } else {
                                WatchEntry we{};
                                we.address = static_cast<u32>(addr64);
                                we.type = wtype;
                                we.label = (parts.size() == 3u) ? std::string(parts[2]) : std::string();
                                we.line_number = line_no;
                                sections_[current_sec].watches.push_back(std::move(we));
                            }
                        }
                    } else {
                        const auto parts = split_csv(rhs);
                        if (parts.size() != 4u && parts.size() != 8u) {
                            res.ok = false;
                            res.errors.push_back("line " + std::to_string(line_no) + ": expected 4 fields (write_once/freeze) or 8 fields (when)");
                        } else {
                            u64 addr64 = 0u;
                            u64 val64  = 0u;
                            PatchValueType ptype = PatchValueType::U8;
                            const bool type_ok = parse_value_type(parts[1], ptype);
                            const std::string mode_s = to_lower_copy(parts[2]);

                            bool mode_ok = true;
                            PatchMode pmode = PatchMode::Freeze;
                            if (mode_s == "write_once")  pmode = PatchMode::WriteOnce;
                            else if (mode_s == "freeze") pmode = PatchMode::Freeze;
                            else if (mode_s == "when")   pmode = PatchMode::When;
                            else mode_ok = false;

                            if (!parse_u64_token(parts[0], addr64) || addr64 > 0x00FFFFFFu) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid 24-bit address '" + std::string(parts[0]) + "'");
                            } else if (!type_ok) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid type '" + std::string(parts[1]) + "' (expected u8, u16, or u32)");
                            } else if (!mode_ok) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid mode '" + std::string(parts[2]) + "' (expected write_once, freeze, or when)");
                            } else if (pmode == PatchMode::When && parts.size() != 8u) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": mode 'when' requires 8 fields (addr, type, when, val, cond_addr, cond_type, cond_op, cond_val)");
                            } else if (pmode != PatchMode::When && parts.size() != 4u) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": mode '" + mode_s + "' takes exactly 4 fields");
                            } else if (!parse_u64_token(parts[3], val64)) {
                                res.ok = false;
                                res.errors.push_back("line " + std::to_string(line_no) + ": invalid value '" + std::string(parts[3]) + "'");
                            } else {
                                const u32 addr32 = static_cast<u32>(addr64);
                                if (val64 > max_value_for_type(ptype)) {
                                    res.ok = false;
                                    res.errors.push_back("line " + std::to_string(line_no) + ": value out of range for " + std::string(parts[1]));
                                } else if (!is_writable_cps2_ram(addr32, ptype)) {
                                    res.ok = false;
                                    res.errors.push_back("line " + std::to_string(line_no) + ": address '" + std::string(parts[0]) + "' is not aligned/writable CPS-2 RAM");
                                } else if (pmode == PatchMode::When) {
                                    u64 caddr64 = 0u;
                                    u64 cval64  = 0u;
                                    PatchValueType ctype = PatchValueType::U8;
                                    PatchCondOp cop = PatchCondOp::Eq;
                                    if (!parse_u64_token(parts[4], caddr64) || caddr64 > 0x00FFFFFFu) {
                                        res.ok = false;
                                        res.errors.push_back("line " + std::to_string(line_no) + ": invalid condition address '" + std::string(parts[4]) + "'");
                                    } else if (!parse_value_type(parts[5], ctype)) {
                                        res.ok = false;
                                        res.errors.push_back("line " + std::to_string(line_no) + ": invalid condition type '" + std::string(parts[5]) + "'");
                                    } else if ((ctype != PatchValueType::U8) && ((caddr64 & 1u) != 0u)) {
                                        res.ok = false;
                                        res.errors.push_back("line " + std::to_string(line_no) + ": unaligned condition address '" + std::string(parts[4]) + "'");
                                    } else if (!parse_cond_op(parts[6], cop)) {
                                        res.ok = false;
                                        res.errors.push_back("line " + std::to_string(line_no) + ": invalid condition operator '" + std::string(parts[6]) + "'");
                                    } else if (!parse_u64_token(parts[7], cval64) || cval64 > max_value_for_type(ctype)) {
                                        res.ok = false;
                                        res.errors.push_back("line " + std::to_string(line_no) + ": invalid/out-of-range condition value '" + std::string(parts[7]) + "'");
                                    } else {
                                        sections_[current_sec].entries.push_back(PatchEntry{
                                            addr32,
                                            ptype,
                                            pmode,
                                            static_cast<u32>(val64),
                                            static_cast<u32>(caddr64),
                                            ctype,
                                            cop,
                                            static_cast<u32>(cval64),
                                            line_no
                                        });
                                    }
                                } else {
                                    sections_[current_sec].entries.push_back(PatchEntry{
                                        addr32,
                                        ptype,
                                        pmode,
                                        static_cast<u32>(val64),
                                        0u,
                                        PatchValueType::U8,
                                        PatchCondOp::Eq,
                                        0u,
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
            } else if (e.mode == PatchMode::When) {
                if (eval_patch_cond(bus, e)) {
                    write_patch_value(bus, e);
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

void PatchSystem::sync_enabled_sections(const std::vector<std::string>& enabled_names) noexcept {
    for (auto& sec : sections_) {
        const bool want = std::find(enabled_names.begin(), enabled_names.end(), sec.name) != enabled_names.end();
        sec.enabled = want;
    }
}

std::vector<std::string> PatchSystem::enabled_section_names() const {
    std::vector<std::string> out;
    for (const auto& sec : sections_) {
        if (sec.enabled) out.push_back(sec.name);
    }
    return out;
}

std::size_t PatchSystem::active_section_count() const noexcept {
    std::size_t cnt = 0u;
    for (const auto& sec : sections_) {
        if (sec.enabled && !sec.entries.empty()) ++cnt;
    }
    return cnt;
}

bool PatchSystem::any_active() const noexcept {
    return active_section_count() > 0u;
}

bool PatchSystem::any_watch_active() const noexcept {
    for (const auto& sec : sections_) {
        if (sec.enabled && !sec.watches.empty()) return true;
    }
    return false;
}

void PatchSystem::set_watch_log_path(const std::filesystem::path& path) {
    watch_log_path_ = path;
}

void PatchSystem::notify_interpreter_write(u32 pc, u32 addr, u8 width_bytes, u32 /*val*/) noexcept {
    const u32 w_start = addr & 0x00FFFFFFu;
    const u32 w_end   = w_start + static_cast<u32>(width_bytes);
    for (auto& sec : sections_) {
        if (!sec.enabled) continue;
        for (auto& w : sec.watches) {
            const u32 sz = (w.type == PatchValueType::U8) ? 1u : ((w.type == PatchValueType::U16) ? 2u : 4u);
            const u32 a_start = w.address;
            const u32 a_end   = a_start + sz;
            if (w_start < a_end && a_start < w_end) {
                w.last_write_pc = pc & 0x00FFFFFFu;
                w.has_write_pc  = true;
            }
        }
    }
}

void PatchSystem::sample_watches_post_frame(u64 frame, const MemoryBus& bus) {
    std::ofstream ofs;
    auto ensure_log_open = [&]() -> bool {
        if (watch_log_path_.empty()) return false;
        if (!ofs.is_open()) {
            if (watch_log_path_.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(watch_log_path_.parent_path(), ec);
            }
            ofs.open(watch_log_path_, std::ios::app);
        }
        return ofs.is_open();
    };

    for (auto& sec : sections_) {
        if (!sec.enabled) continue;
        for (auto& w : sec.watches) {
            const u32 cur = read_bus_typed(bus, w.address, w.type);
            if (!w.initialized) {
                w.initialized  = true;
                w.last_value   = cur;
                w.has_write_pc = false;
                continue;
            }
            if (cur != w.last_value) {
                WatchChangeEvent ev{};
                ev.frame        = frame;
                ev.address      = w.address;
                ev.type         = w.type;
                ev.old_value    = w.last_value;
                ev.new_value    = cur;
                ev.write_pc     = w.last_write_pc;
                ev.has_write_pc = w.has_write_pc;
                ev.label        = w.label;

                if (watch_events_.size() >= 256u) {
                    watch_events_.erase(watch_events_.begin());
                }
                watch_events_.push_back(ev);

                if (ensure_log_open()) {
                    const char* tstr = (w.type == PatchValueType::U8) ? "u8"
                                     : ((w.type == PatchValueType::U16) ? "u16" : "u32");
                    char line_buf[192]{};
                    if (ev.has_write_pc) {
                        std::snprintf(line_buf, sizeof(line_buf),
                                      "frame=%llu addr=0x%06X type=%s old=0x%X new=0x%X pc=0x%06X%s%s\n",
                                      static_cast<unsigned long long>(ev.frame), ev.address, tstr,
                                      ev.old_value, ev.new_value, ev.write_pc,
                                      ev.label.empty() ? "" : " label=", ev.label.c_str());
                    } else {
                        std::snprintf(line_buf, sizeof(line_buf),
                                      "frame=%llu addr=0x%06X type=%s old=0x%X new=0x%X pc=recomp%s%s\n",
                                      static_cast<unsigned long long>(ev.frame), ev.address, tstr,
                                      ev.old_value, ev.new_value,
                                      ev.label.empty() ? "" : " label=", ev.label.c_str());
                    }
                    ofs << line_buf;
                }

                w.last_value = cur;
            }
            w.has_write_pc = false;
        }
    }
}

void PatchSystem::render_badge_rgba(
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }
    const std::size_t active_n = active_section_count();
    if (active_n == 0u) return;

    // Minimal 3x5 bitmap font for "PATCH:0-9" indicator badge (output-only, top-center-right)
    static constexpr auto glyph3x5 = [](char ch) noexcept -> std::array<u8, 5> {
        switch (ch) {
            case 'P': return {0x7, 0x5, 0x7, 0x4, 0x4};
            case 'A': return {0x2, 0x5, 0x7, 0x5, 0x5};
            case 'T': return {0x7, 0x2, 0x2, 0x2, 0x2};
            case 'C': return {0x7, 0x4, 0x4, 0x4, 0x7};
            case 'H': return {0x5, 0x5, 0x7, 0x5, 0x5};
            case ':': return {0x0, 0x2, 0x0, 0x2, 0x0};
            case '0': return {0x7, 0x5, 0x5, 0x5, 0x7};
            case '1': return {0x2, 0x6, 0x2, 0x2, 0x7};
            case '2': return {0x7, 0x1, 0x7, 0x4, 0x7};
            case '3': return {0x7, 0x1, 0x7, 0x1, 0x7};
            case '4': return {0x5, 0x5, 0x7, 0x1, 0x1};
            case '5': return {0x7, 0x4, 0x7, 0x1, 0x7};
            case '6': return {0x7, 0x4, 0x7, 0x5, 0x7};
            case '7': return {0x7, 0x1, 0x1, 0x1, 0x1};
            case '8': return {0x7, 0x5, 0x7, 0x5, 0x7};
            case '9': return {0x7, 0x5, 0x7, 0x1, 0x7};
            default:  return {0x0, 0x0, 0x0, 0x0, 0x0};
        }
    };

    const std::string label = "PATCH:" + std::to_string(active_n);
    const int bw = static_cast<int>(label.size()) * 4 + 5;
    const int bh = 9;
    const int bx = std::max(2, canvas_w - bw - 4);
    const int by = 2;

    auto put = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= canvas_w || y < 0 || y >= canvas_h) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas_w) + static_cast<std::size_t>(x)) * 4u;
        out_rgba[off + 0u] = r;
        out_rgba[off + 1u] = g;
        out_rgba[off + 2u] = b;
        out_rgba[off + 3u] = a;
    };

    for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
            const bool border = (x == 0 || y == 0 || x == bw - 1 || y == bh - 1);
            if (border) {
                put(bx + x, by + y, 255u, 184u, 48u, 235u);
            } else {
                put(bx + x, by + y, 24u, 14u, 40u, 210u);
            }
        }
    }
    int cx = bx + 3;
    for (char ch : label) {
        const auto rows = glyph3x5(ch);
        for (int ry = 0; ry < 5; ++ry) {
            for (int rx = 0; rx < 3; ++rx) {
                if ((rows[static_cast<std::size_t>(ry)] & (0x4u >> rx)) != 0u) {
                    put(cx + rx, by + 2 + ry, 255u, 232u, 96u, 255u);
                }
            }
        }
        cx += 4;
    }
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
            if (e.mode == PatchMode::When) {
                fnv1a_mix(h, e.cond_address);
                fnv1a_mix(h, static_cast<u32>(e.cond_type));
                fnv1a_mix(h, static_cast<u32>(e.cond_op));
                fnv1a_mix(h, e.cond_value);
            }
        }
    }
    return h;
}

} // namespace xmvsf::hal
