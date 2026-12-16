#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
using SDL_GLContext = void*;

namespace xmvsf::hal {

enum class CrtMode : u8 {
    Off = 0,        ///< Pure sharp CPS-2 pixels (no scanlines)
    Scanlines = 1,  ///< Crisp 224p horizontal scanlines + subtle aperture grille
    CrtCabinet = 2, ///< Arcade CRT curvature + scanlines + phosphor grille + vignette
};

enum class FilterMode : u8 {
    Nearest = 0,       ///< Crisp nearest-neighbor pixels
    Bilinear = 1,      ///< Classic FBNeo-style smooth post-palette bilinear filtering
    SharpBilinear = 2, ///< Preserves pixel crispness while smoothing uneven-scale edges
};

enum class AspectMode : u8 {
    Native = 0,    ///< Square logical pixels (384:224 or 480:224 widescreen)
    Arcade4x3 = 1, ///< Authentic CPS-2 CRT cabinet aspect (4:3, scaled proportionally in widescreen)
    Stretch = 2,   ///< Fill entire window / fullscreen drawable area
};

struct ViewportRect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
};

/// Computes letterbox/pillarbox OpenGL viewport rectangle for the requested display aspect mode.
[[nodiscard]] ViewportRect compute_display_viewport(
    int win_w,
    int win_h,
    int logical_w,
    int logical_h,
    AspectMode mode) noexcept;

[[nodiscard]] const char* crt_mode_name(CrtMode mode) noexcept;
[[nodiscard]] const char* filter_mode_name(FilterMode mode) noexcept;
[[nodiscard]] const char* aspect_mode_name(AspectMode mode) noexcept;

/// Parses leading "<major>.<minor>" from an OpenGL GL_VERSION string (e.g. "3.1.0 - Build ..." or "1.1.0").
[[nodiscard]] bool parse_gl_version_string(const char* version_str, int& major_out, int& minor_out) noexcept;

struct VideoConfig {
    int window_width  = 1152; // 3x 384
    int window_height = 672;  // 3x 224
    int logical_width  = kCps2NativeWidth;  // Expandable for widescreen (e.g. 480 or 512)
    int logical_height = kCps2NativeHeight;
    bool vsync = true;
    bool fullscreen = false;
    CrtMode crt_mode = CrtMode::Off;
    FilterMode filter_mode = FilterMode::Nearest;
    AspectMode aspect_mode = AspectMode::Native;
    const char* title = "X-Men vs. Street Fighter - Native CPS-2 Runtime (HAL GL 3.0+)";
};

/// OpenGL 3.3 Core / 3.1 / 3.0 + SDL_Renderer (Direct3D/Software) PPU presentation backend.
///
/// Renders indexed (palette-ID + color-index) frames with live GPU palette lookup
/// from the CPS-2 4096-color Palette RAM (including 4-bit brightness & index-15 transparency),
/// and automatically falls back to SDL_Renderer (Direct3D 9/11 on Windows, Software as last resort)
/// when OpenGL 3.0+ is unavailable (e.g. Intel HD 2000 on Windows 10/11 without OpenGL ICD).
class VideoGL {
public:
    VideoGL() = default;
    ~VideoGL();

    VideoGL(const VideoGL&) = delete;
    VideoGL& operator=(const VideoGL&) = delete;

    [[nodiscard]] bool init(const VideoConfig& config, std::string& error_out);
    void shutdown() noexcept;

    /// Uploads the 4096-color live RGBA8 palette (256 subpalettes x 16 colors) to GPU.
    void upload_palette(std::span<const Rgba8, kCps2PaletteColors> palette) noexcept;

    /// Uploads an indexed framebuffer where each 16-bit pixel stores:
    /// - low byte  = color index within subpalette (0..15; 15 = transparent)
    /// - high byte = subpalette index (0..255)
    void upload_indexed_frame(std::span<const u16> indexed_pixels, int width, int height) noexcept;

    /// Uploads an RGBA8 overlay canvas (e.g. in-game Pause Menu / Hold-Start HUD) to composite over the game.
    void upload_overlay_rgba(std::span<const u8> rgba_pixels, int width, int height) noexcept;

    /// Hides the RGBA8 overlay layer.
    void clear_overlay() noexcept { overlay_visible_ = false; }

    /// Updates logical display dimensions (e.g. live toggle between 384x224 and 480x224 Widescreen).
    void set_logical_size(int width, int height) noexcept {
        if (width > 0 && height > 0) {
            config_.logical_width = width;
            config_.logical_height = height;
        }
    }

    /// Draws the indexed framebuffer with live palette shader and swaps buffers.
    void present() noexcept;

    // Live runtime display controls (F11/Alt+Enter, F3, F4)
    void set_fullscreen(bool enabled) noexcept;
    void toggle_fullscreen() noexcept;
    [[nodiscard]] bool is_fullscreen() const noexcept { return fullscreen_; }

    void set_crt_mode(CrtMode mode) noexcept { crt_mode_ = mode; }
    CrtMode cycle_crt_mode() noexcept;
    [[nodiscard]] CrtMode crt_mode() const noexcept { return crt_mode_; }

    void set_filter_mode(FilterMode mode) noexcept { filter_mode_ = mode; }
    FilterMode cycle_filter_mode() noexcept;
    [[nodiscard]] FilterMode filter_mode() const noexcept { return filter_mode_; }

    void set_aspect_mode(AspectMode mode) noexcept { aspect_mode_ = mode; }
    AspectMode cycle_aspect_mode() noexcept;
    [[nodiscard]] AspectMode aspect_mode() const noexcept { return aspect_mode_; }

    [[nodiscard]] bool is_initialized() const noexcept { return initialized_; }
    [[nodiscard]] int logical_width() const noexcept { return config_.logical_width; }
    [[nodiscard]] int logical_height() const noexcept { return config_.logical_height; }
    [[nodiscard]] int gl_major() const noexcept { return gl_major_; }
    [[nodiscard]] int gl_minor() const noexcept { return gl_minor_; }
    [[nodiscard]] bool using_sdl_renderer() const noexcept { return renderer_ != nullptr; }

private:
    struct GlFuncs;

    bool load_gl_functions(std::string& error_out);
    bool build_pipeline(std::string& error_out);
    bool init_sdl_renderer(std::string& error_out);
    void release_gl_resources() noexcept;

    VideoConfig config_{};
    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_ctx_ = nullptr;
    GlFuncs* gl_ = nullptr;

    // Automatic SDL_Renderer fallback (Direct3D 9/11 on Windows / Software)
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* sdl_frame_tex_ = nullptr;
    SDL_Texture* sdl_overlay_tex_ = nullptr;
    std::array<Rgba8, kCps2PaletteColors> cpu_palette_{};
    std::vector<Rgba8> cpu_rgba_buffer_;

    u32 vao_ = 0;
    u32 shader_program_ = 0;
    u32 overlay_program_ = 0;
    u32 tex_indexed_ = 0;
    u32 tex_palette_ = 0;
    u32 tex_overlay_ = 0;
    int loc_crt_mode_ = -1;
    int loc_filter_mode_ = -1;
    int loc_viewport_size_ = -1;
    int tex_width_ = 0;
    int tex_height_ = 0;
    int overlay_w_ = 0;
    int overlay_h_ = 0;
    bool overlay_visible_ = false;
    bool fullscreen_ = false;
    CrtMode crt_mode_ = CrtMode::Off;
    FilterMode filter_mode_ = FilterMode::Nearest;
    AspectMode aspect_mode_ = AspectMode::Native;
    int gl_major_ = 0;
    int gl_minor_ = 0;
    const char* glsl_version_header_ = "#version 330 core\n";
    bool initialized_ = false;
};

} // namespace xmvsf::hal
