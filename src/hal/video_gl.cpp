#include "xmvsf/hal/video_gl.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace xmvsf::hal {

const char* crt_mode_name(CrtMode mode) noexcept {
    switch (mode) {
        case CrtMode::Off:        return "CRT Off";
        case CrtMode::Scanlines:  return "Arcade Scanlines";
        case CrtMode::CrtCabinet: return "CRT Cabinet";
    }
    return "Unknown";
}

const char* filter_mode_name(FilterMode mode) noexcept {
    switch (mode) {
        case FilterMode::Nearest:       return "Nearest (Sharp Pixels)";
        case FilterMode::Bilinear:      return "Bilinear (Soft / FBNeo)";
        case FilterMode::SharpBilinear: return "Sharp Bilinear (Crisp AA)";
    }
    return "Unknown";
}

const char* aspect_mode_name(AspectMode mode) noexcept {
    switch (mode) {
        case AspectMode::Native:    return "Native (Square Pixels)";
        case AspectMode::Arcade4x3: return "Arcade 4:3";
        case AspectMode::Stretch:   return "Stretch (Fill)";
    }
    return "Unknown";
}

bool parse_gl_version_string(const char* version_str, int& major_out, int& minor_out) noexcept {
    major_out = 0;
    minor_out = 0;
    if (!version_str || version_str[0] == '\0') {
        return false;
    }
    int maj = 0;
    int min = 0;
    if (std::sscanf(version_str, "%d.%d", &maj, &min) != 2) {
        return false;
    }
    if (maj < 0 || min < 0) {
        return false;
    }
    major_out = maj;
    minor_out = min;
    return true;
}

ViewportRect compute_display_viewport(
    int win_w,
    int win_h,
    int logical_w,
    int logical_h,
    AspectMode mode) noexcept {
    if (win_w <= 0 || win_h <= 0) {
        return ViewportRect{0, 0, 0, 0};
    }
    if (mode == AspectMode::Stretch || logical_w <= 0 || logical_h <= 0) {
        return ViewportRect{0, 0, win_w, win_h};
    }

    double target_aspect = static_cast<double>(logical_w) / static_cast<double>(logical_h);
    if (mode == AspectMode::Arcade4x3) {
        // CPS-2 native 384x224 displays at 4:3 on arcade CRT; expand proportionally for widescreen (480 -> 5:3)
        target_aspect = (4.0 / 3.0) * (static_cast<double>(logical_w) / static_cast<double>(kCps2NativeWidth));
    }

    const double win_aspect = static_cast<double>(win_w) / static_cast<double>(win_h);
    ViewportRect vp{0, 0, win_w, win_h};
    if (win_aspect > target_aspect) {
        vp.w = std::max(1, static_cast<int>(std::lround(static_cast<double>(win_h) * target_aspect)));
        vp.x = (win_w - vp.w) / 2;
    } else {
        vp.h = std::max(1, static_cast<int>(std::lround(static_cast<double>(win_w) / target_aspect)));
        vp.y = (win_h - vp.h) / 2;
    }
    return vp;
}

struct VideoGL::GlFuncs {
    PFNGLGENVERTEXARRAYSPROC glGenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC glBindVertexArray = nullptr;
    PFNGLDELETEVERTEXARRAYSPROC glDeleteVertexArrays = nullptr;
    PFNGLCREATESHADERPROC glCreateShader = nullptr;
    PFNGLSHADERSOURCEPROC glShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC glCompileShader = nullptr;
    PFNGLGETSHADERIVPROC glGetShaderiv = nullptr;
    PFNGLGETSHADERINFOLOGPROC glGetShaderInfoLog = nullptr;
    PFNGLDELETESHADERPROC glDeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC glCreateProgram = nullptr;
    PFNGLATTACHSHADERPROC glAttachShader = nullptr;
    PFNGLLINKPROGRAMPROC glLinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC glGetProgramiv = nullptr;
    PFNGLGETPROGRAMINFOLOGPROC glGetProgramInfoLog = nullptr;
    PFNGLUSEPROGRAMPROC glUseProgram = nullptr;
    PFNGLDELETEPROGRAMPROC glDeleteProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC glGetUniformLocation = nullptr;
    PFNGLUNIFORM1IPROC glUniform1i = nullptr;
    PFNGLUNIFORM2FPROC glUniform2f = nullptr;
    PFNGLACTIVETEXTUREPROC glActiveTexture = nullptr;
};

namespace {

constexpr const char* kVertexShaderBody = R"GLSL(
out vec2 v_uv;
void main() {
    // Fullscreen triangle without VBO
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                    (gl_VertexID == 2) ? 3.0 : -1.0);
    v_uv = vec2((pos.x + 1.0) * 0.5, 1.0 - (pos.y + 1.0) * 0.5);
    gl_Position = vec4(pos, 0.0, 1.0);
}
)GLSL";

constexpr const char* kFragmentShaderBody = R"GLSL(
in vec2 v_uv;
out vec4 frag_color;

uniform usampler2D u_indexed;       // RG8UI: r = color_idx (0..15), g = subpalette (0..255)
uniform sampler2D  u_palette;       // RGBA8 16x256: live CPS-2 Palette RAM (RGB4444 + brightness)
uniform int        u_crt_mode;      // 0 = Off, 1 = Scanlines, 2 = CRT Cabinet
uniform int        u_filter_mode;   // 0 = Nearest, 1 = Bilinear (FBNeo), 2 = Sharp Bilinear
uniform vec2       u_viewport_size; // Active viewport dimensions in pixels

vec3 sample_cps2_pixel(ivec2 coord, ivec2 fb_size) {
    ivec2 c = clamp(coord, ivec2(0), fb_size - ivec2(1));
    uvec2 idx = texelFetch(u_indexed, c, 0).rg;
    uint color_idx = idx.r & 15u;
    uint pal_idx   = idx.g & 255u;
    if (color_idx == 15u) {
        return vec3(0.0, 0.0, 0.0);
    }
    return texelFetch(u_palette, ivec2(int(color_idx), int(pal_idx)), 0).rgb;
}

vec3 sample_filtered_rgb(vec2 fb_pos, ivec2 fb_size) {
    if (u_filter_mode == 0) {
        return sample_cps2_pixel(ivec2(floor(fb_pos)), fb_size);
    }

    // 4-tap post-palette RGB bilinear sampling (exact pixel centers at +0.5)
    vec2 p = fb_pos - vec2(0.5);
    ivec2 i0 = ivec2(floor(p));
    vec2 f = fract(p);

    if (u_filter_mode == 2) {
        // Sharp Bilinear: smooth only the sub-pixel boundary proportional to output pixel scale
        vec2 scale = max(u_viewport_size / vec2(fb_size), vec2(1.0));
        f = clamp((f - 0.5) * scale + 0.5, 0.0, 1.0);
    }

    vec3 c00 = sample_cps2_pixel(i0 + ivec2(0, 0), fb_size);
    vec3 c10 = sample_cps2_pixel(i0 + ivec2(1, 0), fb_size);
    vec3 c01 = sample_cps2_pixel(i0 + ivec2(0, 1), fb_size);
    vec3 c11 = sample_cps2_pixel(i0 + ivec2(1, 1), fb_size);
    return mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);
}

vec2 barrel_warp(vec2 uv) {
    vec2 cc = uv * 2.0 - 1.0;
    float r2 = dot(cc, cc);
    cc *= 1.0 + 0.075 * r2;
    return cc * 0.5 + 0.5;
}

void main() {
    ivec2 fb_size = textureSize(u_indexed, 0);
    vec2 uv = (u_crt_mode == 2) ? barrel_warp(v_uv) : v_uv;

    // Mask out bezel area outside warped CRT tube
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        frag_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 fb_pos = uv * vec2(fb_size);
    vec3 col = sample_filtered_rgb(fb_pos, fb_size);

    if (u_crt_mode == 0) {
        frag_color = vec4(col, 1.0);
        return;
    }

    // Subtle horizontal phosphor warmth in CRT Cabinet mode when using Nearest
    if (u_crt_mode == 2 && u_filter_mode == 0) {
        ivec2 coord = ivec2(floor(fb_pos));
        vec3 col_l = sample_cps2_pixel(coord + ivec2(-1, 0), fb_size);
        vec3 col_r = sample_cps2_pixel(coord + ivec2( 1, 0), fb_size);
        col = col * 0.84 + (col_l + col_r) * 0.08;
    }

    // Authentic 224p horizontal scanline profile
    float scan_phase = fract(fb_pos.y) * 3.14159265;
    float scan_sin = sin(scan_phase);
    float scan_depth = (u_crt_mode == 2) ? 0.30 : 0.24;
    float scanline = mix(1.0 - scan_depth, 1.0, scan_sin * scan_sin);

    // Subtle RGB Trinitron/Nanao aperture grille mask based on output pixel X
    float px_x = v_uv.x * u_viewport_size.x;
    int triad = int(mod(floor(px_x), 3.0));
    vec3 mask = (triad == 0) ? vec3(1.03, 0.96, 0.96)
              : (triad == 1) ? vec3(0.96, 1.03, 0.96)
                             : vec3(0.96, 0.96, 1.03);

    float boost = (u_crt_mode == 2) ? 1.18 : 1.12;
    col = col * scanline * mask * boost;

    if (u_crt_mode == 2) {
        // Gentle arcade bezel corner vignette
        vec2 edge = uv * (1.0 - uv);
        float vig = clamp(pow(edge.x * edge.y * 18.0, 0.14), 0.0, 1.0);
        col *= mix(0.75, 1.0, vig);
    }

    frag_color = vec4(clamp(col, 0.0, 1.0), 1.0);
}
)GLSL";

constexpr const char* kOverlayFragBody = R"GLSL(
in vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_overlay;

void main() {
    frag_color = texture(u_overlay, v_uv);
}
)GLSL";

template <typename FnPtr>
bool load_proc(FnPtr& out, const char* name, std::string& err) {
    void* raw = SDL_GL_GetProcAddress(name);
    if (!raw) {
        err = std::string("Missing OpenGL 3.0+ function: ") + name;
        return false;
    }
    std::memcpy(&out, &raw, sizeof(out));
    return true;
}

} // namespace

VideoGL::~VideoGL() {
    shutdown();
}

bool VideoGL::load_gl_functions(std::string& error_out) {
    gl_ = new GlFuncs();
    return load_proc(gl_->glGenVertexArrays, "glGenVertexArrays", error_out) &&
           load_proc(gl_->glBindVertexArray, "glBindVertexArray", error_out) &&
           load_proc(gl_->glDeleteVertexArrays, "glDeleteVertexArrays", error_out) &&
           load_proc(gl_->glCreateShader, "glCreateShader", error_out) &&
           load_proc(gl_->glShaderSource, "glShaderSource", error_out) &&
           load_proc(gl_->glCompileShader, "glCompileShader", error_out) &&
           load_proc(gl_->glGetShaderiv, "glGetShaderiv", error_out) &&
           load_proc(gl_->glGetShaderInfoLog, "glGetShaderInfoLog", error_out) &&
           load_proc(gl_->glDeleteShader, "glDeleteShader", error_out) &&
           load_proc(gl_->glCreateProgram, "glCreateProgram", error_out) &&
           load_proc(gl_->glAttachShader, "glAttachShader", error_out) &&
           load_proc(gl_->glLinkProgram, "glLinkProgram", error_out) &&
           load_proc(gl_->glGetProgramiv, "glGetProgramiv", error_out) &&
           load_proc(gl_->glGetProgramInfoLog, "glGetProgramInfoLog", error_out) &&
           load_proc(gl_->glUseProgram, "glUseProgram", error_out) &&
           load_proc(gl_->glDeleteProgram, "glDeleteProgram", error_out) &&
           load_proc(gl_->glGetUniformLocation, "glGetUniformLocation", error_out) &&
           load_proc(gl_->glUniform1i, "glUniform1i", error_out) &&
           load_proc(gl_->glUniform2f, "glUniform2f", error_out) &&
           load_proc(gl_->glActiveTexture, "glActiveTexture", error_out);
}

bool VideoGL::build_pipeline(std::string& error_out) {
    auto compile = [&](GLenum type, const char* body) -> GLuint {
        GLuint sh = gl_->glCreateShader(type);
        const char* sources[2] = {glsl_version_header_, body};
        gl_->glShaderSource(sh, 2, sources, nullptr);
        gl_->glCompileShader(sh);
        GLint ok = 0;
        gl_->glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024]{};
            gl_->glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
            error_out = std::string("GLSL compile error: ") + log;
            gl_->glDeleteShader(sh);
            return 0;
        }
        return sh;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, kVertexShaderBody);
    if (!vs) return false;
    const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragmentShaderBody);
    if (!fs) {
        gl_->glDeleteShader(vs);
        return false;
    }

    const GLuint prog = gl_->glCreateProgram();
    gl_->glAttachShader(prog, vs);
    gl_->glAttachShader(prog, fs);
    gl_->glLinkProgram(prog);
    gl_->glDeleteShader(vs);
    gl_->glDeleteShader(fs);

    GLint linked = 0;
    gl_->glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[1024]{};
        gl_->glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        error_out = std::string("GLSL link error: ") + log;
        gl_->glDeleteProgram(prog);
        return false;
    }

    shader_program_ = prog;
    gl_->glGenVertexArrays(1, &vao_);

    // Live 4096-color palette texture (16x256 RGBA8)
    glGenTextures(1, &tex_palette_);
    glBindTexture(GL_TEXTURE_2D, tex_palette_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    // Indexed framebuffer texture (RG8UI)
    glGenTextures(1, &tex_indexed_);
    glBindTexture(GL_TEXTURE_2D, tex_indexed_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    gl_->glUseProgram(shader_program_);
    gl_->glUniform1i(gl_->glGetUniformLocation(shader_program_, "u_indexed"), 0);
    gl_->glUniform1i(gl_->glGetUniformLocation(shader_program_, "u_palette"), 1);
    loc_crt_mode_ = gl_->glGetUniformLocation(shader_program_, "u_crt_mode");
    loc_filter_mode_ = gl_->glGetUniformLocation(shader_program_, "u_filter_mode");
    loc_viewport_size_ = gl_->glGetUniformLocation(shader_program_, "u_viewport_size");

    // Overlay alpha-blended OSD pipeline (in-game Pause Menu + Hold-Start indicator)
    const GLuint ov_vs = compile(GL_VERTEX_SHADER, kVertexShaderBody);
    if (!ov_vs) return false;
    const GLuint ov_fs = compile(GL_FRAGMENT_SHADER, kOverlayFragBody);
    if (!ov_fs) {
        gl_->glDeleteShader(ov_vs);
        return false;
    }
    overlay_program_ = gl_->glCreateProgram();
    gl_->glAttachShader(overlay_program_, ov_vs);
    gl_->glAttachShader(overlay_program_, ov_fs);
    gl_->glLinkProgram(overlay_program_);
    gl_->glDeleteShader(ov_vs);
    gl_->glDeleteShader(ov_fs);
    GLint ov_linked = 0;
    gl_->glGetProgramiv(overlay_program_, GL_LINK_STATUS, &ov_linked);
    if (!ov_linked) {
        error_out = "GLSL overlay program link error";
        gl_->glDeleteProgram(overlay_program_);
        overlay_program_ = 0;
        return false;
    }
    gl_->glUseProgram(overlay_program_);
    gl_->glUniform1i(gl_->glGetUniformLocation(overlay_program_, "u_overlay"), 0);

    glGenTextures(1, &tex_overlay_);
    glBindTexture(GL_TEXTURE_2D, tex_overlay_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    return true;
}

void VideoGL::release_gl_resources() noexcept {
    if (gl_) {
        if (tex_indexed_) {
            glDeleteTextures(1, &tex_indexed_);
            tex_indexed_ = 0;
        }
        if (tex_palette_) {
            glDeleteTextures(1, &tex_palette_);
            tex_palette_ = 0;
        }
        if (tex_overlay_) {
            glDeleteTextures(1, &tex_overlay_);
            tex_overlay_ = 0;
        }
        if (overlay_program_) {
            gl_->glDeleteProgram(overlay_program_);
            overlay_program_ = 0;
        }
        if (shader_program_) {
            gl_->glDeleteProgram(shader_program_);
            shader_program_ = 0;
        }
        if (vao_) {
            gl_->glDeleteVertexArrays(1, &vao_);
            vao_ = 0;
        }
        delete gl_;
        gl_ = nullptr;
    }
    if (gl_ctx_) {
        SDL_GL_DeleteContext(gl_ctx_);
        gl_ctx_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    tex_width_ = 0;
    tex_height_ = 0;
    overlay_w_ = 0;
    overlay_h_ = 0;
    gl_major_ = 0;
    gl_minor_ = 0;
}

bool VideoGL::init_sdl_renderer(std::string& error_out) {
    window_ = SDL_CreateWindow(
        config_.title,
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        config_.window_width,
        config_.window_height,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
    if (!window_) {
        error_out = std::string("SDL_CreateWindow (SDL_Renderer fallback) failed: ") + SDL_GetError();
        return false;
    }

    const Uint32 accel_flags = static_cast<Uint32>(SDL_RENDERER_ACCELERATED) |
                               (config_.vsync ? static_cast<Uint32>(SDL_RENDERER_PRESENTVSYNC) : 0u);
    renderer_ = SDL_CreateRenderer(window_, -1, accel_flags);
    if (!renderer_) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) {
        error_out = std::string("SDL_CreateRenderer fallback failed: ") + SDL_GetError();
        SDL_DestroyWindow(window_);
        window_ = nullptr;
        return false;
    }

    SDL_RendererInfo info{};
    if (SDL_GetRendererInfo(renderer_, &info) == 0) {
        const bool is_accel = (info.flags & SDL_RENDERER_ACCELERATED) != 0;
        std::printf("[Video] SDL_Renderer fallback initialized (%s | %s)\n",
                    info.name ? info.name : "unknown",
                    is_accel ? "accelerated" : "software");
    } else {
        std::printf("[Video] SDL_Renderer fallback initialized\n");
    }
    return true;
}

bool VideoGL::init(const VideoConfig& config, std::string& error_out) {
    config_ = config;
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0) {
        error_out = std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError();
        return false;
    }

    const char* forced_backend = std::getenv("XMVSF_VIDEO_BACKEND");
    const bool force_sdl = forced_backend && std::strcmp(forced_backend, "sdl") == 0;

    // Automatic OpenGL context fallback cascade:
    // 1. OpenGL 3.3 Core (modern GPUs / macOS / Linux / Windows) -> GLSL #version 330 core
    // 2. OpenGL 3.1 (onboard Intel HD 2000/3000 Sandy Bridge, older GPUs) -> GLSL #version 140
    // 3. OpenGL 3.0 (legacy Mesa / VM / minimal onboard GPUs) -> GLSL #version 130
    // 4. SDL_Renderer (Direct3D 9/11 on Windows / Software) -> works on Intel HD 2000 without GL ICD
    struct GlAttempt {
        int major;
        int minor;
        int profile_mask;
        const char* glsl_header;
        const char* label;
    };
    static constexpr std::array<GlAttempt, 3> kAttempts = {{
        {3, 3, SDL_GL_CONTEXT_PROFILE_CORE, "#version 330 core\n", "OpenGL 3.3 Core"},
        {3, 1, 0,                           "#version 140\n",      "OpenGL 3.1"},
        {3, 0, 0,                           "#version 130\n",      "OpenGL 3.0"},
    }};

    bool gl_ready = false;
    std::string last_err;
    if (!force_sdl) {
        for (const auto& att : kAttempts) {
            SDL_GL_ResetAttributes();
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, att.major);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, att.minor);
            if (att.profile_mask != 0) {
                SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, att.profile_mask);
            }
            SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

            window_ = SDL_CreateWindow(
                config_.title,
                SDL_WINDOWPOS_CENTERED,
                SDL_WINDOWPOS_CENTERED,
                config_.window_width,
                config_.window_height,
                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN);
            if (!window_) {
                last_err = std::string("SDL_CreateWindow (") + att.label + ") failed: " + SDL_GetError();
                continue;
            }

            gl_ctx_ = SDL_GL_CreateContext(window_);
            if (!gl_ctx_) {
                last_err = std::string("SDL_GL_CreateContext (") + att.label + ") failed: " + SDL_GetError();
                release_gl_resources();
                continue;
            }

            const char* gl_ver_str = reinterpret_cast<const char*>(glGetString(GL_VERSION));
            const char* gl_ren_str = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
            int actual_major = 0;
            int actual_minor = 0;
            const bool parsed = parse_gl_version_string(gl_ver_str, actual_major, actual_minor);
            const bool meets_req = parsed &&
                (actual_major > att.major || (actual_major == att.major && actual_minor >= att.minor));
            if (!meets_req) {
                std::printf("[Video] Skipping %s: driver returned %s (%s)\n",
                            att.label,
                            gl_ver_str ? gl_ver_str : "unknown",
                            gl_ren_str ? gl_ren_str : "unknown");
                last_err = std::string(att.label) + " unavailable (driver returned " +
                           (gl_ver_str ? gl_ver_str : "unknown") + " | " +
                           (gl_ren_str ? gl_ren_str : "unknown") + ")";
                release_gl_resources();
                continue;
            }

            gl_major_ = actual_major;
            gl_minor_ = actual_minor;
            glsl_version_header_ = att.glsl_header;

            std::string pipeline_err;
            if (!load_gl_functions(pipeline_err) || !build_pipeline(pipeline_err)) {
                std::printf("[Video] Skipping %s: %s\n", att.label, pipeline_err.c_str());
                last_err = pipeline_err;
                release_gl_resources();
                continue;
            }

            std::printf("[Video] %s initialized (%s | %s)\n",
                        att.label,
                        gl_ver_str ? gl_ver_str : "unknown",
                        gl_ren_str ? gl_ren_str : "unknown");
            SDL_GL_SetSwapInterval(config_.vsync ? 1 : 0);
            gl_ready = true;
            break;
        }
    }

    if (!gl_ready) {
        if (!force_sdl) {
            std::printf("[Video] OpenGL 3.0+ unavailable (%s) — falling back to SDL_Renderer (Direct3D/Software)\n",
                        last_err.empty() ? "no compatible context" : last_err.c_str());
        }
        std::string sdl_err;
        if (!init_sdl_renderer(sdl_err)) {
            error_out = last_err.empty() ? sdl_err : (last_err + "; " + sdl_err);
            shutdown();
            return false;
        }
    }

    crt_mode_ = config_.crt_mode;
    filter_mode_ = config_.filter_mode;
    aspect_mode_ = config_.aspect_mode;
    initialized_ = true;
    if (config_.fullscreen) {
        set_fullscreen(true);
    }
    return true;
}

void VideoGL::set_fullscreen(bool enabled) noexcept {
    if (!window_) return;
    const Uint32 flags = enabled ? static_cast<Uint32>(SDL_WINDOW_FULLSCREEN_DESKTOP) : 0u;
    if (SDL_SetWindowFullscreen(window_, flags) == 0) {
        fullscreen_ = enabled;
        SDL_ShowCursor(enabled ? SDL_DISABLE : SDL_ENABLE);
        std::printf("[Video] Fullscreen: %s\n", fullscreen_ ? "ON" : "OFF");
    }
}

void VideoGL::toggle_fullscreen() noexcept {
    set_fullscreen(!fullscreen_);
}

CrtMode VideoGL::cycle_crt_mode() noexcept {
    crt_mode_ = static_cast<CrtMode>((static_cast<u8>(crt_mode_) + 1u) % 3u);
    std::printf("[Video] CRT mode: %s\n", crt_mode_name(crt_mode_));
    return crt_mode_;
}

FilterMode VideoGL::cycle_filter_mode() noexcept {
    filter_mode_ = static_cast<FilterMode>((static_cast<u8>(filter_mode_) + 1u) % 3u);
    std::printf("[Video] Filter mode: %s\n", filter_mode_name(filter_mode_));
    return filter_mode_;
}

AspectMode VideoGL::cycle_aspect_mode() noexcept {
    aspect_mode_ = static_cast<AspectMode>((static_cast<u8>(aspect_mode_) + 1u) % 3u);
    std::printf("[Video] Aspect mode: %s\n", aspect_mode_name(aspect_mode_));
    return aspect_mode_;
}

void VideoGL::shutdown() noexcept {
    if (sdl_overlay_tex_) {
        SDL_DestroyTexture(sdl_overlay_tex_);
        sdl_overlay_tex_ = nullptr;
    }
    if (sdl_frame_tex_) {
        SDL_DestroyTexture(sdl_frame_tex_);
        sdl_frame_tex_ = nullptr;
    }
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    cpu_rgba_buffer_.clear();
    release_gl_resources();
    overlay_visible_ = false;
    initialized_ = false;
}

void VideoGL::upload_palette(std::span<const Rgba8, kCps2PaletteColors> palette) noexcept {
    if (!initialized_) return;
    if (renderer_) {
        std::memcpy(cpu_palette_.data(), palette.data(), sizeof(cpu_palette_));
        return;
    }
    glBindTexture(GL_TEXTURE_2D, tex_palette_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 256, GL_RGBA, GL_UNSIGNED_BYTE, palette.data());
}

void VideoGL::upload_indexed_frame(std::span<const u16> indexed_pixels, int width, int height) noexcept {
    if (!initialized_ || width <= 0 || height <= 0) return;
    const std::size_t pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (indexed_pixels.size() < pixel_count) return;

    if (renderer_) {
        if (!sdl_frame_tex_ || width != tex_width_ || height != tex_height_) {
            if (sdl_frame_tex_) {
                SDL_DestroyTexture(sdl_frame_tex_);
            }
            sdl_frame_tex_ = SDL_CreateTexture(
                renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, width, height);
            tex_width_ = width;
            tex_height_ = height;
        }
        if (!sdl_frame_tex_) return;

        if (cpu_rgba_buffer_.size() < pixel_count) {
            cpu_rgba_buffer_.resize(pixel_count);
        }
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const u16 px = indexed_pixels[i];
            const u32 color_idx = static_cast<u32>(px & 0x0Fu);
            const u32 pal_idx = static_cast<u32>((px >> 8) & 0xFFu);
            if (color_idx == 15u) {
                cpu_rgba_buffer_[i] = Rgba8{0, 0, 0, 255};
            } else {
                const Rgba8 c = cpu_palette_[(pal_idx << 4) | color_idx];
                cpu_rgba_buffer_[i] = Rgba8{c.r, c.g, c.b, 255};
            }
        }
        SDL_UpdateTexture(sdl_frame_tex_, nullptr, cpu_rgba_buffer_.data(), width * 4);
        return;
    }

    glBindTexture(GL_TEXTURE_2D, tex_indexed_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    if (width != tex_width_ || height != tex_height_) {
        tex_width_ = width;
        tex_height_ = height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8UI, width, height, 0, GL_RG_INTEGER, GL_UNSIGNED_BYTE, indexed_pixels.data());
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RG_INTEGER, GL_UNSIGNED_BYTE, indexed_pixels.data());
    }
}

void VideoGL::upload_overlay_rgba(std::span<const u8> rgba_pixels, int width, int height) noexcept {
    if (!initialized_ || width <= 0 || height <= 0) return;
    if (rgba_pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u) return;

    if (renderer_) {
        if (!sdl_overlay_tex_ || width != overlay_w_ || height != overlay_h_) {
            if (sdl_overlay_tex_) {
                SDL_DestroyTexture(sdl_overlay_tex_);
            }
            sdl_overlay_tex_ = SDL_CreateTexture(
                renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, width, height);
            if (sdl_overlay_tex_) {
                SDL_SetTextureBlendMode(sdl_overlay_tex_, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(sdl_overlay_tex_, SDL_ScaleModeNearest);
            }
            overlay_w_ = width;
            overlay_h_ = height;
        }
        if (sdl_overlay_tex_) {
            SDL_UpdateTexture(sdl_overlay_tex_, nullptr, rgba_pixels.data(), width * 4);
            overlay_visible_ = true;
        }
        return;
    }

    glBindTexture(GL_TEXTURE_2D, tex_overlay_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (width != overlay_w_ || height != overlay_h_) {
        overlay_w_ = width;
        overlay_h_ = height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels.data());
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba_pixels.data());
    }
    overlay_visible_ = true;
}

void VideoGL::present() noexcept {
    if (!initialized_) return;

    if (renderer_) {
        int win_w = 0, win_h = 0;
        SDL_GetRendererOutputSize(renderer_, &win_w, &win_h);

        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);

        const ViewportRect vp = compute_display_viewport(
            win_w, win_h, config_.logical_width, config_.logical_height, aspect_mode_);

        if (sdl_frame_tex_ && vp.w > 0 && vp.h > 0) {
            SDL_SetTextureScaleMode(
                sdl_frame_tex_,
                (filter_mode_ == FilterMode::Nearest) ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
            const SDL_Rect dst{vp.x, vp.y, vp.w, vp.h};
            SDL_RenderCopy(renderer_, sdl_frame_tex_, nullptr, &dst);

            if (crt_mode_ != CrtMode::Off && config_.logical_height > 0 && vp.h >= config_.logical_height * 2) {
                const Uint8 alpha = (crt_mode_ == CrtMode::CrtCabinet) ? 76u : 56u;
                SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(renderer_, 0, 0, 0, alpha);
                const double step = static_cast<double>(vp.h) / static_cast<double>(config_.logical_height);
                for (int row = 0; row < config_.logical_height; ++row) {
                    const int y = vp.y + static_cast<int>(std::floor((static_cast<double>(row) + 0.5) * step));
                    SDL_RenderDrawLine(renderer_, vp.x, y, vp.x + vp.w - 1, y);
                }
            }
        }

        if (overlay_visible_ && sdl_overlay_tex_ && overlay_w_ > 0 && overlay_h_ > 0 && vp.w > 0 && vp.h > 0) {
            const bool is_game_overlay = (overlay_w_ == config_.logical_width && overlay_h_ == config_.logical_height);
            SDL_SetTextureScaleMode(
                sdl_overlay_tex_,
                (is_game_overlay && filter_mode_ == FilterMode::Bilinear) ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
            const SDL_Rect ov_dst = is_game_overlay
                ? SDL_Rect{vp.x, vp.y, vp.w, vp.h}
                : [&]() {
                    const ViewportRect ov_vp = compute_display_viewport(
                        vp.w, vp.h, overlay_w_, overlay_h_, AspectMode::Native);
                    return SDL_Rect{vp.x + ov_vp.x, vp.y + ov_vp.y, ov_vp.w, ov_vp.h};
                }();
            SDL_RenderCopy(renderer_, sdl_overlay_tex_, nullptr, &ov_dst);
        }

        SDL_RenderPresent(renderer_);
        return;
    }

    int win_w = 0, win_h = 0;
    SDL_GL_GetDrawableSize(window_, &win_w, &win_h);

    glViewport(0, 0, win_w, win_h);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    const ViewportRect vp = compute_display_viewport(
        win_w, win_h, config_.logical_width, config_.logical_height, aspect_mode_);

    glViewport(vp.x, vp.y, vp.w, vp.h);
    gl_->glUseProgram(shader_program_);
    if (loc_crt_mode_ >= 0) {
        gl_->glUniform1i(loc_crt_mode_, static_cast<GLint>(crt_mode_));
    }
    if (loc_filter_mode_ >= 0) {
        gl_->glUniform1i(loc_filter_mode_, static_cast<GLint>(filter_mode_));
    }
    if (loc_viewport_size_ >= 0) {
        gl_->glUniform2f(loc_viewport_size_, static_cast<GLfloat>(vp.w), static_cast<GLfloat>(vp.h));
    }
    gl_->glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_indexed_);
    gl_->glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, tex_palette_);
    gl_->glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    if (overlay_visible_ && overlay_program_ != 0 && tex_overlay_ != 0) {
        // Match active game filter (Bilinear/Nearest) & aspect viewport for game-res overlays
        // (3v3 VS screen, arcade callouts), while keeping the 640x480 Pause Menu crisp & native!
        const bool is_game_overlay = (overlay_w_ == config_.logical_width && overlay_h_ == config_.logical_height);
        if (is_game_overlay) {
            glViewport(vp.x, vp.y, vp.w, vp.h);
        } else {
            const ViewportRect ov_vp = compute_display_viewport(
                vp.w, vp.h, overlay_w_, overlay_h_, AspectMode::Native);
            glViewport(vp.x + ov_vp.x, vp.y + ov_vp.y, ov_vp.w, ov_vp.h);
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl_->glUseProgram(overlay_program_);
        gl_->glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex_overlay_);
        const GLint ov_filter = (is_game_overlay && filter_mode_ == FilterMode::Bilinear) ? GL_LINEAR : GL_NEAREST;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, ov_filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, ov_filter);
        gl_->glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
    }

    SDL_GL_SwapWindow(window_);
}

} // namespace xmvsf::hal
