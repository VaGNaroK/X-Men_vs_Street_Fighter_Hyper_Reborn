#include "xmvsf/debug/machine_trace.hpp"

#include <algorithm>

namespace xmvsf::debug {

namespace {

u8 min_level_for(TraceKind kind) noexcept {
    switch (kind) {
        case TraceKind::Frame:
        case TraceKind::Input:
        case TraceKind::Stall:
            return 1u;
        case TraceKind::Dispatch:
        case TraceKind::Fighter:
        case TraceKind::Team:
        case TraceKind::Hook:
        case TraceKind::Sprite:
        case TraceKind::Damage:
            return 2u;
        case TraceKind::None:
        default:
            return 255u;
    }
}

u32 filter_for(TraceKind kind) noexcept {
    switch (kind) {
        case TraceKind::Frame:    return kFilterFrame;
        case TraceKind::Input:    return kFilterInput;
        case TraceKind::Dispatch: return kFilterDispatch;
        case TraceKind::Fighter:  return kFilterFighter;
        case TraceKind::Team:     return kFilterTeam;
        case TraceKind::Hook:     return kFilterHook;
        case TraceKind::Sprite:   return kFilterSprite;
        case TraceKind::Damage:   return kFilterDamage;
        case TraceKind::Stall:    return kFilterStall;
        case TraceKind::None:
        default:                  return 0u;
    }
}

} // namespace

bool trace_wants(TraceKind kind) noexcept {
    const auto& t = machine_trace();
    if (!t.enabled()) return false;
    if (kind == TraceKind::None) return false;
    if (t.level() < min_level_for(kind)) return false;
    if ((t.filter() & filter_for(kind)) == 0u) return false;
    if (kind != TraceKind::Stall && !t.frame_in_window(t.last_frame())) return false;
    return true;
}

MachineTrace& machine_trace() noexcept {
    static MachineTrace instance;
    return instance;
}

void MachineTrace::configure(u8 level, u32 filter, std::string path, u64 flush_every,
                             u64 frame_lo, u64 frame_hi, u64 watchdog_cycles, bool text) noexcept {
    std::lock_guard<std::mutex> lock(file_mutex_);
    if (file_.is_open()) file_.close();
    level_ = level;
    filter_ = (filter == 0u) ? kFilterAll : filter;
    path_ = std::move(path);
    flush_every_ = std::max<u64>(1u, flush_every);
    frame_lo_ = frame_lo;
    frame_hi_ = std::max(frame_lo, frame_hi);
    watchdog_cycles_ = watchdog_cycles;
    text_ = text;
    write_.store(0u, std::memory_order_relaxed);
    flushed_ = 0u;
    ring_.fill(TraceRecord{});
    if (!path_.empty()) {
        file_.open(path_, std::ios::binary | std::ios::trunc);
    }
    enabled_.store(level_ > 0u && file_.is_open(), std::memory_order_release);
}

void MachineTrace::shutdown() noexcept {
    enabled_.store(false, std::memory_order_release);
    flush(true);
    std::lock_guard<std::mutex> lock(file_mutex_);
    if (file_.is_open()) file_.close();
}

void MachineTrace::clear() noexcept {
    std::lock_guard<std::mutex> lock(file_mutex_);
    ring_.fill(TraceRecord{});
    write_.store(0u, std::memory_order_relaxed);
    flushed_ = 0u;
}

std::size_t MachineTrace::pending() const noexcept {
    const u64 w = write_.load(std::memory_order_relaxed);
    return static_cast<std::size_t>(w - flushed_);
}

void MachineTrace::write(const TraceRecord& record) noexcept {
    if (!enabled_.load(std::memory_order_relaxed)) return;
    const u64 index = write_.fetch_add(1u, std::memory_order_relaxed);
    ring_[static_cast<std::size_t>(index % kCapacity)] = record;
}

void MachineTrace::flush(bool force) noexcept {
    if (!enabled_.load(std::memory_order_relaxed)) return;
    const u64 w = write_.load(std::memory_order_acquire);
    if (!force && w - flushed_ < flush_every_) return;
    if (w - flushed_ > kCapacity) flushed_ = w - kCapacity;

    std::lock_guard<std::mutex> lock(file_mutex_);
    if (!file_.is_open()) return;
    for (u64 i = flushed_; i < w; ++i) {
        const TraceRecord& r = ring_[static_cast<std::size_t>(i % kCapacity)];
        if (text_) {
            file_ << static_cast<unsigned>(r.kind) << '\t' << r.frame;
            for (u64 value : r.v) {
                file_ << '\t' << value;
            }
            file_ << '\n';
        } else {
            file_.write(reinterpret_cast<const char*>(&r), sizeof(TraceRecord));
        }
    }
    file_.flush();
    flushed_ = w;
}

} // namespace xmvsf::debug
