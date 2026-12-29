// TreeGen C++ —— 树模型编辑器与游戏预览示例
// 基于 TreeGen.html 算法移植，使用 SDL3 + OpenGL 3.3 Core + stb_truetype。
#include "treegen/TreeGen.h"

#include <SDL3/SDL.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#define SDL_OPENGL_1_NO_PROTOTYPES
#define SDL_OPENGL_1_FUNCTION_TYPEDEFS
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace treegen;
namespace glm { using vec2 = Vec2; using vec3 = Vec3; using vec4 = Vec4; using mat4 = glm::mat4; }

// ---------------------------------------------------------------------------
// OpenGL 函数加载（SDL_GL_GetProcAddress）
// ---------------------------------------------------------------------------
#define TG_GL_FUNCS(X) \
    X(glViewport, PFNGLVIEWPORTPROC) \
    X(glClearColor, PFNGLCLEARCOLORPROC) \
    X(glClear, PFNGLCLEARPROC) \
    X(glEnable, PFNGLENABLEPROC) \
    X(glDisable, PFNGLDISABLEPROC) \
    X(glDepthFunc, PFNGLDEPTHFUNCPROC) \
    X(glBlendFunc, PFNGLBLENDFUNCPROC) \
    X(glPolygonMode, PFNGLPOLYGONMODEPROC) \
    X(glGenTextures, PFNGLGENTEXTURESPROC) \
    X(glBindTexture, PFNGLBINDTEXTUREPROC) \
    X(glTexImage2D, PFNGLTEXIMAGE2DPROC) \
    X(glTexParameteri, PFNGLTEXPARAMETERIPROC) \
    X(glDeleteTextures, PFNGLDELETETEXTURESPROC) \
    X(glDrawArrays, PFNGLDRAWARRAYSPROC) \
    X(glDrawElements, PFNGLDRAWELEMENTSPROC) \
    X(glGenVertexArrays, PFNGLGENVERTEXARRAYSPROC) \
    X(glBindVertexArray, PFNGLBINDVERTEXARRAYPROC) \
    X(glDeleteVertexArrays, PFNGLDELETEVERTEXARRAYSPROC) \
    X(glGenBuffers, PFNGLGENBUFFERSPROC) \
    X(glBindBuffer, PFNGLBINDBUFFERPROC) \
    X(glBufferData, PFNGLBUFFERDATAPROC) \
    X(glDeleteBuffers, PFNGLDELETEBUFFERSPROC) \
    X(glVertexAttribPointer, PFNGLVERTEXATTRIBPOINTERPROC) \
    X(glEnableVertexAttribArray, PFNGLENABLEVERTEXATTRIBARRAYPROC) \
    X(glCreateShader, PFNGLCREATESHADERPROC) \
    X(glShaderSource, PFNGLSHADERSOURCEPROC) \
    X(glCompileShader, PFNGLCOMPILESHADERPROC) \
    X(glGetShaderiv, PFNGLGETSHADERIVPROC) \
    X(glGetShaderInfoLog, PFNGLGETSHADERINFOLOGPROC) \
    X(glCreateProgram, PFNGLCREATEPROGRAMPROC) \
    X(glAttachShader, PFNGLATTACHSHADERPROC) \
    X(glLinkProgram, PFNGLLINKPROGRAMPROC) \
    X(glGetProgramiv, PFNGLGETPROGRAMIVPROC) \
    X(glGetProgramInfoLog, PFNGLGETPROGRAMINFOLOGPROC) \
    X(glUseProgram, PFNGLUSEPROGRAMPROC) \
    X(glDeleteShader, PFNGLDELETESHADERPROC) \
    X(glDeleteProgram, PFNGLDELETEPROGRAMPROC) \
    X(glGetUniformLocation, PFNGLGETUNIFORMLOCATIONPROC) \
    X(glUniform1f, PFNGLUNIFORM1FPROC) \
    X(glUniform2f, PFNGLUNIFORM2FPROC) \
    X(glUniform3f, PFNGLUNIFORM3FPROC) \
    X(glUniform3fv, PFNGLUNIFORM3FVPROC) \
    X(glUniform4f, PFNGLUNIFORM4FPROC) \
    X(glUniform1i, PFNGLUNIFORM1IPROC) \
    X(glUniformMatrix4fv, PFNGLUNIFORMMATRIX4FVPROC) \
    X(glActiveTexture, PFNGLACTIVETEXTUREPROC)

#define TG_DECLARE_GL(name, pfn) static pfn name = nullptr;
TG_GL_FUNCS(TG_DECLARE_GL)
#undef TG_DECLARE_GL

static bool loadGlFunctions() {
    auto get = [](const char* name) { return SDL_GL_GetProcAddress(name); };
#define TG_BIND_GL(name, pfn) name = reinterpret_cast<pfn>(get(#name)); if (!name) { std::cerr << "缺少 OpenGL 函数: " << #name << "\n"; return false; }
    TG_GL_FUNCS(TG_BIND_GL)
#undef TG_BIND_GL
#undef TG_GL_FUNCS
    return true;
}

// ---------------------------------------------------------------------------
// 着色器：对应 TreeGen.html uG 中的 windShader 公式
// ---------------------------------------------------------------------------
static const char* kTreeVert = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec3 aColor;
layout(location = 3) in vec2 aUv;
layout(location = 4) in vec4 aWind; // x=高度权重 y=相位 z=柔韧度 w=跨度

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform float uTime;
uniform float uWindStrength;
uniform vec2 uBreeze;
uniform float uHeight;
uniform float uIsLeaf;

out vec3 vNormal;
out vec3 vColor;
out vec3 vWorldPos;
out vec2 vUv;

void main() {
    vec3 transformed = aPos;
    vec3 n = aNormal;
    if (uWindStrength > 0.0001) {
        vec4 origin = uModel * vec4(0.0, 0.0, 0.0, 1.0);
        float offset = dot(origin.xz, vec2(0.21, 0.33));
        float gust = sin(1.72 * uTime + offset + dot(aPos.xz, vec2(0.35, 0.22)));
        float weight = clamp(aPos.y / max(0.001, uHeight), 0.0, 1.0);
        float sway = uWindStrength * weight * weight * min(1.0, uHeight * 0.55);
        transformed.xz += uBreeze * sway * (0.084 + 0.112 * gust +
                          0.047 * sin(2.45 * uTime + aPos.y + offset));
        float phase = 6.283185 * aWind.y + offset;
        float rate = 8.0 + aWind.z * 7.0;
        float t = uTime * rate + phase;
        float tip = aWind.x * aWind.x * aWind.w * uWindStrength * (0.055 + 0.13 * aWind.z);
        float wave = sin(t) + 0.34 * sin(1.71 * t + 2.71 * phase);
        transformed += tip * (0.78 + 0.27 * gust) *
                       (n * wave + vec3(uBreeze.x, 0.35, uBreeze.y) * 0.48 * cos(t));
        // 叶片法线随颤动轻微摆动
        n = normalize(n + vec3(cos(t) * 0.12, 0.0, sin(t) * 0.12));
    }
    vec4 world = uModel * vec4(transformed, 1.0);
    vWorldPos = world.xyz;
    vNormal = normalize(mat3(uModel) * n);
    vColor = aColor;
    vUv = aUv;
    gl_Position = uViewProj * world;
}
)";

static const char* kTreeFrag = R"(
#version 330 core
in vec3 vNormal;
in vec3 vColor;
in vec3 vWorldPos;
in vec2 vUv;
uniform vec3 uSunDir;
uniform vec3 uSunColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec3 uFogColor;
uniform vec3 uCamPos;
uniform float uFogDensity;
uniform float uIsLeaf;
out vec4 fragColor;

void main() {
    vec3 N = normalize(vNormal);
    if (!gl_FrontFacing) N = -N;
    vec3 L = normalize(uSunDir);
    vec3 V = normalize(uCamPos - vWorldPos);
    float ndl = dot(N, L);
    float diffuse = max(0.0, ndl);
    float wrap = max(0.0, (ndl + 0.35) / 1.35);
    float hemi = 0.5 + 0.5 * N.y;
    vec3 ambient = mix(uGroundColor, uSkyColor, hemi) * 0.45;
    vec3 lit = vColor * (ambient + uSunColor * mix(diffuse, wrap, uIsLeaf));
    if (uIsLeaf > 0.5) {
        float back = max(0.0, dot(-N, L));
        lit += vColor * uSunColor * back * 0.28;
    }
    float dist = length(uCamPos - vWorldPos);
    float fog = 1.0 - exp(-pow(dist * uFogDensity, 1.6));
    fragColor = vec4(mix(lit, uFogColor, clamp(fog, 0.0, 1.0)), 1.0);
}
)";

static const char* kGroundVert = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uViewProj;
out vec3 vWorldPos;
void main() {
    vWorldPos = aPos;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

static const char* kGroundFrag = R"(
#version 330 core
in vec3 vWorldPos;
uniform vec3 uCamPos;
uniform vec3 uFogColor;
uniform vec3 uSunColor;
uniform float uFogDensity;
uniform float uShowGrid;
out vec4 fragColor;
void main() {
    float d = length(vWorldPos.xz);
    vec2 g = abs(fract(vWorldPos.xz * 0.5 - 0.5) - 0.5) / fwidth(vWorldPos.xz * 0.5);
    float line = 1.0 - min(min(g.x, g.y), 1.0);
    vec2 g10 = abs(fract(vWorldPos.xz * 0.05 - 0.5) - 0.5) / fwidth(vWorldPos.xz * 0.05);
    float major = 1.0 - min(min(g10.x, g10.y), 1.0);
    float grass = 0.5 + 0.5 * sin(vWorldPos.x * 0.37) * cos(vWorldPos.z * 0.41);
    vec3 base = mix(vec3(0.14, 0.20, 0.11), vec3(0.18, 0.25, 0.13), grass);
    base = mix(base, vec3(0.26, 0.30, 0.25), line * 0.28 * uShowGrid);
    base = mix(base, vec3(0.32, 0.36, 0.30), major * 0.45 * uShowGrid);
    base *= (0.55 + 0.45 * uSunColor);
    float fog = 1.0 - exp(-pow(length(uCamPos - vWorldPos) * uFogDensity, 1.6));
    fragColor = vec4(mix(base, uFogColor, clamp(fog, 0.0, 1.0)), 1.0);
}
)";

static const char* kImpostorVert = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUv;
uniform mat4 uViewProj;
uniform mat4 uModel;
uniform vec3 uCamPos;
uniform float uHeight;
uniform float uTime;
uniform float uWindStrength;
out vec2 vUv;
out vec3 vWorldPos;
void main() {
    vec3 center = vec3(0.0, uHeight * 0.5, 0.0);
    vec3 right = normalize(vec3(uCamPos.z - uModel[3].z, 0.0, -(uCamPos.x - uModel[3].x)));
    vec3 pos = center + right * aPos.x * (uHeight * 0.8) + vec3(0.0, aPos.y * uHeight * 0.5, 0.0);
    pos.x += sin(uTime * 1.7 + uModel[3].x) * pos.y * 0.004 * uWindStrength;
    vec4 world = uModel * vec4(pos, 1.0);
    vUv = aUv;
    vWorldPos = world.xyz;
    gl_Position = uViewProj * world;
}
)";

static const char* kImpostorFrag = R"(
#version 330 core
in vec2 vUv;
in vec3 vWorldPos;
uniform sampler2D uTex;
uniform vec3 uFogColor;
uniform vec3 uCamPos;
uniform float uFogDensity;
out vec4 fragColor;
void main() {
    vec4 c = texture(uTex, vUv);
    if (c.a < 0.08) discard;
    float fog = 1.0 - exp(-pow(length(uCamPos - vWorldPos) * uFogDensity, 1.6));
    fragColor = vec4(mix(c.rgb, uFogColor, clamp(fog, 0.0, 1.0)), c.a);
}
)";

static const char* kLineVert = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uViewProj;
void main() { gl_Position = uViewProj * vec4(aPos, 1.0); }
)";

static const char* kLineFrag = R"(
#version 330 core
uniform vec4 uColor;
out vec4 fragColor;
void main() { fragColor = uColor; }
)";

static const char* kUiVert = R"(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
out vec2 vUv;
void main() {
    vUv = vec2(aUv.x, 1.0 - aUv.y);
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

static const char* kUiFrag = R"(
#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
out vec4 fragColor;
void main() { fragColor = texture(uTex, vUv); }
)";

struct GlProgram {
    GLuint id = 0;
    std::map<std::string, GLint> locs;
    bool build(const char* vs, const char* fs, const char* name) {
        auto compile = [&](GLenum type, const char* src) -> GLuint {
            GLuint s = glCreateShader(type);
            glShaderSource(s, 1, &src, nullptr);
            glCompileShader(s);
            GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char buf[2048]; glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
                std::cerr << name << " 着色器编译失败:\n" << buf << "\n";
            }
            return s;
        };
        GLuint v = compile(GL_VERTEX_SHADER, vs);
        GLuint f = compile(GL_FRAGMENT_SHADER, fs);
        id = glCreateProgram();
        glAttachShader(id, v); glAttachShader(id, f);
        glLinkProgram(id);
        GLint ok = 0; glGetProgramiv(id, GL_LINK_STATUS, &ok);
        if (!ok) {
            char buf[2048]; glGetProgramInfoLog(id, sizeof(buf), nullptr, buf);
            std::cerr << name << " 着色器链接失败:\n" << buf << "\n";
        }
        glDeleteShader(v); glDeleteShader(f);
        return ok != 0;
    }
    GLint u(const char* name) {
        auto it = locs.find(name);
        if (it != locs.end()) return it->second;
        GLint l = glGetUniformLocation(id, name);
        locs[name] = l;
        return l;
    }
    void use() const { glUseProgram(id); }
};

struct GpuMesh {
    GLuint vao = 0, vbo = 0, ebo = 0;
    GLsizei indexCount = 0;
    void upload(const Mesh& mesh) {
        release();
        if (mesh.vertices.empty() || mesh.indices.empty()) return;
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(Vertex)),
                     mesh.vertices.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &ebo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(uint32_t)),
                     mesh.indices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, pos)));
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, normal)));
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, color)));
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, uv)));
        glEnableVertexAttribArray(4); glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, wind)));
        glBindVertexArray(0);
        indexCount = static_cast<GLsizei>(mesh.indices.size());
    }
    void release() {
        if (vao) glDeleteVertexArrays(1, &vao);
        if (vbo) glDeleteBuffers(1, &vbo);
        if (ebo) glDeleteBuffers(1, &ebo);
        vao = vbo = ebo = 0; indexCount = 0;
    }
};

struct GpuLod {
    GpuMesh wood, foliage;
    size_t triangles = 0;
    void upload(const TreeModel& m) {
        wood.upload(m.wood);
        foliage.upload(m.foliage);
        triangles = m.triangleCount();
    }
    void release() { wood.release(); foliage.release(); triangles = 0; }
};

// ---------------------------------------------------------------------------
// 轻量 UI：CPU 光栅化覆盖层 + stb_truetype 字形缓存（支持中文）
// ---------------------------------------------------------------------------
struct Glyph {
    int w = 0, h = 0, xoff = 0, yoff = 0;
    std::vector<uint8_t> alpha;
    float advance = 0.0f;
};

struct UiText {
    stbtt_fontinfo font{};
    std::vector<uint8_t> fontData;
    float scale = 1.0f;
    int ascent = 0;
    std::map<uint32_t, Glyph> cache;
    bool initFromMemory(const uint8_t* data, size_t size, float px) {
        if (!data || size < 128) return false;
        fontData.assign(data, data + size);
        int off = stbtt_GetFontOffsetForIndex(fontData.data(), 0);
        if (off < 0 || !stbtt_InitFont(&font, fontData.data(), off)) {
            fontData.clear();
            return false;
        }
        scale = stbtt_ScaleForPixelHeight(&font, px);
        int descent = 0;
        stbtt_GetFontVMetrics(&font, &ascent, &descent, nullptr);
        ascent = static_cast<int>(std::round(ascent * scale));
        return true;
    }
    bool loadEmbedded(float px) {
#ifdef _WIN32
        HRSRC res = FindResourceA(nullptr, MAKEINTRESOURCEA(1), "TTF");
        if (res) {
            HGLOBAL mem = LoadResource(nullptr, res);
            DWORD size = SizeofResource(nullptr, res);
            const uint8_t* data = mem ? static_cast<const uint8_t*>(LockResource(mem)) : nullptr;
            if (initFromMemory(data, size, px)) return true;
        }
#endif
        return false;
    }
    bool load(const std::vector<std::string>& paths, float px) {
        if (loadEmbedded(px)) return true;
        for (const auto& p : paths) {
            std::ifstream f(p, std::ios::binary);
            if (!f) continue;
            fontData.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            int off = stbtt_GetFontOffsetForIndex(fontData.data(), 0);
            if (stbtt_InitFont(&font, fontData.data(), off)) {
                scale = stbtt_ScaleForPixelHeight(&font, px);
                int descent = 0;
                stbtt_GetFontVMetrics(&font, &ascent, &descent, nullptr);
                ascent = static_cast<int>(std::round(ascent * scale));
                return true;
            }
        }
        return false;
    }
    const Glyph& glyph(uint32_t cp) {
        auto it = cache.find(cp);
        if (it != cache.end()) return it->second;
        Glyph g;
        int w = 0, h = 0, xo = 0, yo = 0;
        uint8_t* bmp = stbtt_GetCodepointBitmap(&font, 0, scale, static_cast<int>(cp), &w, &h, &xo, &yo);
        if (bmp) {
            g.w = w; g.h = h; g.xoff = xo; g.yoff = yo;
            g.alpha.assign(bmp, bmp + static_cast<size_t>(w * h));
            stbtt_FreeBitmap(bmp, nullptr);
        }
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&font, static_cast<int>(cp), &adv, &lsb);
        g.advance = adv * scale;
        return cache.emplace(cp, std::move(g)).first->second;
    }
    float width(const std::string& s) {
        float w = 0.0f;
        size_t i = 0;
        while (i < s.size()) {
            uint32_t cp = static_cast<uint8_t>(s[i]);
            size_t len = 1;
            if (cp >= 0xF0) len = 4; else if (cp >= 0xE0) len = 3; else if (cp >= 0xC0) len = 2;
            if (i + len > s.size()) len = 1;
            cp = 0;
            for (size_t k = 0; k < len; ++k) cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & (len == 1 ? 0xFFu : 0x3Fu));
            w += glyph(cp).advance;
            i += len;
        }
        return w;
    }
};

struct Overlay {
    int w = 0, h = 0;
    int clipTop = 0, clipBottom = 100000;
    std::vector<uint8_t> px;
    GLuint tex = 0, vao = 0, vbo = 0;
    UiText font;

    void init(int width, int height) {
        w = width; h = height;
        px.assign(static_cast<size_t>(w * h * 4), 0);
        if (font.loadEmbedded(15.0f)) {
            std::printf("UI 字体: 内嵌中文字体资源\n");
        } else {
            font.load({"C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/simhei.ttf",
                       "C:/Windows/Fonts/segoeui.ttf"}, 15.0f);
            std::printf("UI 字体: 系统字体\n");
        }
        std::fflush(stdout);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        float quad[] = {-1, -1, 0, 0,  1, -1, 1, 0,  1, 1, 1, 1,
                        -1, -1, 0, 0,  1, 1, 1, 1,  -1, 1, 0, 1};
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, nullptr);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, reinterpret_cast<void*>(8));
        glBindVertexArray(0);
    }
    void clear() { std::fill(px.begin(), px.end(), 0); clipTop = 0; clipBottom = h; }
    void blendPixel(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || x >= w || y < clipTop || y >= std::min(h, clipBottom) || a == 0) return;
        size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
        float sa = a / 255.0f;
        float da = px[i + 3] / 255.0f;
        float oa = sa + da * (1.0f - sa);
        if (oa <= 0.0f) return;
        for (int c = 0; c < 3; ++c) {
            float sc = (c == 0 ? r : c == 1 ? g : b) / 255.0f;
            px[i + static_cast<size_t>(c)] = static_cast<uint8_t>(std::clamp((sc * sa + px[i + static_cast<size_t>(c)] / 255.0f * da * (1.0f - sa)) / oa, 0.0f, 1.0f) * 255.0f);
        }
        px[i + 3] = static_cast<uint8_t>(std::clamp(oa, 0.0f, 1.0f) * 255.0f);
    }
    void rect(int x, int y, int rw, int rh, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        for (int j = std::max(0, y); j < std::min(h, y + rh); ++j)
            for (int i = std::max(0, x); i < std::min(w, x + rw); ++i)
                blendPixel(i, j, r, g, b, a);
    }
    void text(const std::string& s, int x, int y, uint8_t r = 228, uint8_t g = 236, uint8_t b = 228, uint8_t a = 255) {
        size_t i = 0;
        int cx = x;
        while (i < s.size()) {
            uint32_t cp = static_cast<uint8_t>(s[i]);
            size_t len = 1;
            if (cp >= 0xF0) len = 4; else if (cp >= 0xE0) len = 3; else if (cp >= 0xC0) len = 2;
            if (i + len > s.size()) len = 1;
            cp = 0;
            for (size_t k = 0; k < len; ++k) cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & (len == 1 ? 0xFFu : 0x3Fu));
            const Glyph& gl = font.glyph(cp);
            for (int gy = 0; gy < gl.h; ++gy)
                for (int gx = 0; gx < gl.w; ++gx)
                    blendPixel(cx + gx + gl.xoff, y + gy + font.ascent + gl.yoff, r, g, b,
                               static_cast<uint8_t>(gl.alpha[static_cast<size_t>(gy) * static_cast<size_t>(gl.w) + static_cast<size_t>(gx)] * (a / 255.0f)));
            cx += static_cast<int>(std::round(gl.advance));
            i += len;
        }
    }
    void draw(GlProgram& prog) {
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        prog.use();
        glUniform1i(prog.u("uTex"), 0);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
    }
};

// ---------------------------------------------------------------------------
// 立即模式控件
// ---------------------------------------------------------------------------
struct AppState {
    Recipe recipe = preset("European Oak");
    LodChain lod;
    Impostor impostor;
    std::vector<GpuLod> gpuLod;
    GLuint impostorTex = 0;
    GLuint lineVao = 0, lineVbo = 0;
    GLuint quadVao = 0, quadVbo = 0;
    GLsizei lineCount = 0;
    GLuint groundVao = 0, groundVbo = 0;

    bool showUi = true;
    bool panelLeft = true;
    bool panelRight = true;
    bool gameMode = false;
    bool autoLod = true;
    bool windOn = true;
    bool showLeaves = true;
    bool showColliders = false;
    bool showGrid = true;
    bool wireframe = false;
    bool freeFly = false;
    int forcedLod = -1;

    float windStrength = 0.55f;
    float windDir = 25.0f;
    float timeOfDay = 14.0f;
    int forestCount = 1;
    float time = 0.0f;
    bool dirty = true;
    bool lodDirty = true;
    std::string toast;
    float toastTimer = 0.0f;

    // 相机
    Vec3 orbitTarget{0.0f, 8.0f, 0.0f};
    float orbitYaw = 0.55f, orbitPitch = 0.18f, orbitDistance = 30.0f;
    Vec3 playerPos{0.0f, 1.7f, 14.0f};
    float playerYaw = 0.0f, playerPitch = 0.08f, playerVy = 0.0f;

    int mouseX = 0, mouseY = 0;
    bool dragging = false;
    bool cameraDrag = false;
    uint8_t dragButton = 1;
    int leftScroll = 0;
    std::function<void(float)> sliderApply;
    float sliderLo = 0.0f, sliderHi = 1.0f;
    int sliderX = 0, sliderW = 1;
    bool sliderInt = false;
    struct UiHit {
        int x, y, w, h;
        std::function<void()> action;
    };
    std::vector<UiHit> hits;
    float fps = 60.0f;
    size_t renderedTriangles = 0;
    int currentLod = 0;
};

static constexpr uint8_t kPanel[3] = {20, 26, 25};
static constexpr uint8_t kPanel2[3] = {30, 39, 36};
static constexpr uint8_t kAccent[3] = {88, 208, 152};
static constexpr uint8_t kText[3] = {224, 234, 226};
static constexpr uint8_t kMuted[3] = {139, 160, 148};

struct UiDraw {
    Overlay& ov;
    AppState& app;
    int offsetY = 0;
    static bool inside(int mx, int my, int x, int y, int w, int h) {
        return mx >= x && mx < x + w && my >= y && my < y + h;
    }
    void addHit(int x, int y, int w, int h, std::function<void()> action) {
        app.hits.push_back(AppState::UiHit{x, y, w, h, std::move(action)});
    }
    void section(int x, int y, int w, const char* title) {
        y -= offsetY;
        ov.rect(x, y, w, 26, 30, 41, 37, 240);
        ov.rect(x, y + 25, w, 1, 54, 74, 66, 255);
        ov.text(title, x + 12, y + 5, kAccent[0], kAccent[1], kAccent[2]);
    }
    void label(const std::string& s, int x, int y, uint8_t r = kText[0], uint8_t g = kText[1], uint8_t b = kText[2]) {
        ov.text(s, x, y - offsetY, r, g, b);
    }
    void button(int x, int y, int w, int h, const std::string& s, std::function<void()> action, bool highlight = false) {
        y -= offsetY;
        bool hov = inside(app.mouseX, app.mouseY, x, y, w, h);
        ov.rect(x, y, w, h, highlight ? 58 : (hov ? 52 : 38),
                highlight ? 148 : (hov ? 72 : 52), highlight ? 108 : (hov ? 62 : 46), 255);
        float tw = ov.font.width(s);
        ov.text(s, x + static_cast<int>((w - tw) * 0.5f), y + (h - 17) / 2, kText[0], kText[1], kText[2]);
        addHit(x, y, w, h, std::move(action));
    }
    void checkbox(int x, int y, const std::string& s, bool* value, std::function<void()> after = nullptr) {
        y -= offsetY;
        ov.rect(x, y, 16, 16, kPanel2[0], kPanel2[1], kPanel2[2]);
        if (*value) ov.rect(x + 3, y + 3, 10, 10, kAccent[0], kAccent[1], kAccent[2]);
        ov.text(s, x + 24, y, kText[0], kText[1], kText[2]);
        addHit(x, y, 190, 18, [value, after = std::move(after)]() mutable {
            *value = !*value;
            if (after) after();
        });
    }
    template <typename T>
    void slider(int x, int y, int w, const std::string& s, T* v, float lo, float hi,
                const char* fmt = "%.2f", bool integer = false, std::function<void()> after = nullptr) {
        int sy = y + 19 - offsetY;
        y -= offsetY;
        ov.text(s, x, y, kMuted[0], kMuted[1], kMuted[2]);
        char buf[64];
        std::snprintf(buf, sizeof(buf), fmt, static_cast<double>(*v));
        ov.text(buf, x + w - static_cast<int>(ov.font.width(buf)), y, kText[0], kText[1], kText[2]);
        ov.rect(x, sy, w, 6, 44, 58, 52, 255);
        float cur = static_cast<float>(*v);
        float t = std::clamp((cur - lo) / std::max(1e-6f, hi - lo), 0.0f, 1.0f);
        ov.rect(x, sy, static_cast<int>(t * w), 6, kAccent[0], kAccent[1], kAccent[2], 255);
        int knob = x + static_cast<int>(t * w);
        ov.rect(knob - 5, sy - 4, 10, 14, 232, 244, 236, 255);
        auto apply = [this, v, lo, hi, integer, after](float nt) {
            float nv = lo + std::clamp(nt, 0.0f, 1.0f) * (hi - lo);
            if (integer) nv = std::round(nv);
            *v = static_cast<T>(nv);
            app.dirty = true;
            if (after) after();
        };
        addHit(x, sy - 7, w, 20, [this, apply, lo, hi, integer, x, w]() mutable {
            app.sliderApply = apply;
            app.sliderLo = lo; app.sliderHi = hi;
            app.sliderInt = integer; app.sliderX = x; app.sliderW = w;
            app.dragging = true;
            float nt = std::clamp(static_cast<float>(app.mouseX - x) / static_cast<float>(std::max(1, w)), 0.0f, 1.0f);
            apply(nt);
        });
    }
};

// ---------------------------------------------------------------------------
// 场景资源与重建
// ---------------------------------------------------------------------------
static void initStaticGeometry(AppState& app) {
    float ground[] = {-200, 0, -200,  200, 0, -200,  200, 0, 200,
                      -200, 0, -200,  200, 0, 200,  -200, 0, 200};
    glGenVertexArrays(1, &app.groundVao);
    glBindVertexArray(app.groundVao);
    glGenBuffers(1, &app.groundVbo);
    glBindBuffer(GL_ARRAY_BUFFER, app.groundVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(ground), ground, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    glBindVertexArray(0);

    float quad[] = {-1, -1, 0, 0,  1, -1, 1, 0,  1, 1, 1, 1,
                    -1, -1, 0, 0,  1, 1, 1, 1,  -1, 1, 0, 1};
    glGenVertexArrays(1, &app.lineVao);
    glBindVertexArray(app.lineVao);
    glGenBuffers(1, &app.lineVbo);
    glBindBuffer(GL_ARRAY_BUFFER, app.lineVbo);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(12));
    glGenVertexArrays(1, &app.quadVao);
    glBindVertexArray(app.quadVao);
    glGenBuffers(1, &app.quadVbo);
    glBindBuffer(GL_ARRAY_BUFFER, app.quadVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, nullptr);
    glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(12));
    glBindVertexArray(0);
}

static void rebuildColliderLines(AppState& app) {
    std::vector<float> lines;
    auto push = [&](const Vec3& a, const Vec3& b) {
        lines.insert(lines.end(), {a.x, a.y, a.z, 0.0f, 0.0f,
                                   b.x, b.y, b.z, 0.0f, 0.0f});
    };
    for (const auto& c : app.lod.levels.empty() ? std::vector<Capsule>{} : app.lod.levels[0].model.colliders) {
        Vec3 d = c.b - c.a;
        float len = glm::length(d);
        if (len < 1e-4f) continue;
        Vec3 t = d / len;
        Vec3 ref = std::abs(t.y) > 0.95f ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
        Vec3 u = glm::normalize(glm::cross(t, ref));
        Vec3 v = glm::normalize(glm::cross(t, u));
        constexpr int kSeg = 8;
        for (int i = 0; i < kSeg; ++i) {
            float a0 = 2.0f * 3.14159265f * static_cast<float>(i) / kSeg;
            float a1 = 2.0f * 3.14159265f * static_cast<float>(i + 1) / kSeg;
            Vec3 r0 = (u * std::cos(a0) + v * std::sin(a0)) * c.radius;
            Vec3 r1 = (u * std::cos(a1) + v * std::sin(a1)) * c.radius;
            push(c.a + r0, c.b + r0);
            push(c.a + r0, c.a + r1);
            push(c.b + r0, c.b + r1);
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, app.lineVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(float)),
                 lines.data(), GL_STATIC_DRAW);
    app.lineCount = static_cast<GLsizei>(lines.size() / 5);
}

static void rebuildTree(AppState& app) {
    auto t0 = std::chrono::steady_clock::now();
    for (auto& g : app.gpuLod) g.release();
    app.gpuLod.clear();
    app.lod = buildLodChain(app.recipe, 3, 1.0f);
    app.gpuLod.resize(app.lod.levels.size());
    for (size_t i = 0; i < app.lod.levels.size(); ++i) app.gpuLod[i].upload(app.lod.levels[i].model);
    app.impostor = bakeImpostor(app.lod.levels.back().model, 128);
    if (!app.impostorTex) glGenTextures(1, &app.impostorTex);
    glBindTexture(GL_TEXTURE_2D, app.impostorTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, app.impostor.width, app.impostor.height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, app.impostor.rgba.data());
    rebuildColliderLines(app);
    app.dirty = false;
    app.lodDirty = true;
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const auto& m = app.lod.levels[0].model;
    std::printf("生成完成: %s | 三角形 %zu | 枝 %zu | 叶 %zu | 碰撞体 %zu | %.1f ms\n",
                app.recipe.name.c_str(), m.triangleCount(), m.branchCount, m.leafCount,
                m.colliders.size(), ms);
    std::fflush(stdout);
}

static void notify(AppState& app, const std::string& msg) {
    app.toast = msg;
    app.toastTimer = 3.0f;
}

// ---------------------------------------------------------------------------
// 渲染
// ---------------------------------------------------------------------------
static void renderScene(AppState& app, int width, int height, GlProgram& treeProg,
                        GlProgram& groundProg, GlProgram& impostorProg, GlProgram& lineProg,
                        GlProgram& uiProg, Overlay& ov) {
    float viewportX = app.showUi && app.panelLeft ? 300.0f : 0.0f;
    float viewportW = static_cast<float>(width) - viewportX -
                      (app.showUi && app.panelRight ? 286.0f : 0.0f);
    glViewport(static_cast<GLint>(viewportX), 0, std::max(1, static_cast<GLint>(viewportW)), height);
    float aspect = viewportW / std::max(1.0f, static_cast<float>(height));

    float tod = app.timeOfDay / 24.0f;
    float sunAngle = (tod - 0.25f) * 2.0f * 3.14159265f;
    float sunElev = std::sin(sunAngle);
    Vec3 sunDir = glm::normalize(Vec3(std::cos(sunAngle) * 0.8f, std::max(0.12f, sunElev), 0.45f));
    float day = std::clamp((sunElev + 0.15f) / 0.6f, 0.0f, 1.0f);
    Vec3 sunColor = glm::mix(Vec3(0.30f, 0.36f, 0.55f), Vec3(1.0f, 0.94f, 0.78f), day);
    Vec3 skyColor = glm::mix(Vec3(0.10f, 0.14f, 0.22f), Vec3(0.46f, 0.64f, 0.86f), day);
    Vec3 groundColor = glm::mix(Vec3(0.07f, 0.09f, 0.10f), Vec3(0.22f, 0.26f, 0.19f), day);
    Vec3 fogColor = glm::mix(skyColor, Vec3(0.70f, 0.78f, 0.80f), 0.28f * day);
    float fogDensity = app.gameMode ? 0.0065f : 0.0035f;

    Vec3 eye, target;
    if (app.gameMode) {
        eye = app.playerPos;
        float cp = std::cos(app.playerPitch), sp = std::sin(app.playerPitch);
        Vec3 fwd(std::sin(app.playerYaw) * cp, sp, -std::cos(app.playerYaw) * cp);
        target = eye + fwd;
    } else {
        float cp = std::cos(app.orbitPitch), sp = std::sin(app.orbitPitch);
        target = app.orbitTarget;
        eye = target + Vec3(std::sin(app.orbitYaw) * cp, sp, std::cos(app.orbitYaw) * cp) * app.orbitDistance;
    }
    glm::mat4 view = glm::lookAt(eye, target, Vec3(0, 1, 0));
    glm::mat4 proj = glm::perspective(3.14159265f / 4.0f, aspect, 0.1f, 500.0f);
    glm::mat4 vp = proj * view;

    glClearColor(fogColor.x, fogColor.y, fogColor.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

    // 地面与网格
    groundProg.use();
    glUniformMatrix4fv(groundProg.u("uViewProj"), 1, GL_FALSE, glm::value_ptr(vp));
    glUniform3fv(groundProg.u("uCamPos"), 1, glm::value_ptr(eye));
    glUniform3fv(groundProg.u("uFogColor"), 1, glm::value_ptr(fogColor));
    glUniform3fv(groundProg.u("uSunColor"), 1, glm::value_ptr(sunColor));
    glUniform1f(groundProg.u("uFogDensity"), fogDensity);
    glUniform1f(groundProg.u("uShowGrid"), app.showGrid ? 1.0f : 0.0f);
    glBindVertexArray(app.groundVao);
    glDrawArrays(GL_TRIANGLES, 0, 6);

    // 树木实例（中心主树 + 可选森林环绕）
    struct Instance { Vec3 pos; float yaw; float scale; };
    std::vector<Instance> instances;
    instances.push_back({Vec3(0, 0, 0), 0.0f, 1.0f});
    Rng frng(app.recipe.seed + 991u);
    for (int i = 1; i < app.forestCount; ++i) {
        float ang = static_cast<float>(i) * 2.39996323f;
        float dist = app.recipe.height * (0.55f + 0.42f * std::sqrt(static_cast<float>(i)));
        instances.push_back({Vec3(std::cos(ang) * dist, 0.0f, std::sin(ang) * dist),
                             frng.next() * 6.28318f, 0.72f + frng.next() * 0.55f});
    }

    float windDirRad = app.windDir * 3.14159265f / 180.0f;
    Vec2 breeze(std::cos(windDirRad), std::sin(windDirRad));
    float wStr = app.windOn ? app.windStrength : 0.0f;
    size_t tris = 0;
    int chosenLod = 0;
    for (const auto& inst : instances) {
        glm::mat4 model = glm::translate(glm::mat4(1.0f), inst.pos) *
                          glm::rotate(glm::mat4(1.0f), inst.yaw, Vec3(0, 1, 0)) *
                          glm::scale(glm::mat4(1.0f), Vec3(inst.scale));
        float dist = glm::length(eye - inst.pos);
        int level = app.forcedLod >= 0 ? std::min(app.forcedLod, 3)
                                       : app.lod.select(dist / inst.scale, 0);
        if (inst.pos.x == 0.0f && inst.pos.z == 0.0f) chosenLod = level;
        bool useImpostor = level >= 3 || (app.forcedLod < 0 && dist > app.recipe.height * 8.5f);
        if (useImpostor) {
            impostorProg.use();
            glUniformMatrix4fv(impostorProg.u("uViewProj"), 1, GL_FALSE, glm::value_ptr(vp));
            glUniformMatrix4fv(impostorProg.u("uModel"), 1, GL_FALSE, glm::value_ptr(model));
            glUniform3fv(impostorProg.u("uCamPos"), 1, glm::value_ptr(eye));
            glUniform3fv(impostorProg.u("uFogColor"), 1, glm::value_ptr(fogColor));
            glUniform1f(impostorProg.u("uFogDensity"), fogDensity);
            glUniform1f(impostorProg.u("uHeight"), app.recipe.height);
            glUniform1f(impostorProg.u("uTime"), app.time);
            glUniform1f(impostorProg.u("uWindStrength"), wStr);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, app.impostorTex);
            glUniform1i(impostorProg.u("uTex"), 0);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBindVertexArray(app.quadVao);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glDisable(GL_BLEND);
            tris += 2;
            continue;
        }
        level = std::min(level, static_cast<int>(app.gpuLod.size()) - 1);
        const GpuLod& gpu = app.gpuLod[static_cast<size_t>(level)];
        treeProg.use();
        glUniformMatrix4fv(treeProg.u("uViewProj"), 1, GL_FALSE, glm::value_ptr(vp));
        glUniformMatrix4fv(treeProg.u("uModel"), 1, GL_FALSE, glm::value_ptr(model));
        glUniform1f(treeProg.u("uTime"), app.time);
        glUniform1f(treeProg.u("uWindStrength"), wStr);
        glUniform2f(treeProg.u("uBreeze"), breeze.x, breeze.y);
        glUniform1f(treeProg.u("uHeight"), app.recipe.height);
        glUniform3fv(treeProg.u("uSunDir"), 1, glm::value_ptr(sunDir));
        glUniform3fv(treeProg.u("uSunColor"), 1, glm::value_ptr(sunColor));
        glUniform3fv(treeProg.u("uSkyColor"), 1, glm::value_ptr(skyColor));
        glUniform3fv(treeProg.u("uGroundColor"), 1, glm::value_ptr(groundColor));
        glUniform3fv(treeProg.u("uFogColor"), 1, glm::value_ptr(fogColor));
        glUniform3fv(treeProg.u("uCamPos"), 1, glm::value_ptr(eye));
        glUniform1f(treeProg.u("uFogDensity"), fogDensity);

        if (app.wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glUniform1f(treeProg.u("uIsLeaf"), 0.0f);
        glBindVertexArray(gpu.wood.vao);
        if (gpu.wood.indexCount) glDrawElements(GL_TRIANGLES, gpu.wood.indexCount, GL_UNSIGNED_INT, nullptr);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        if (app.showLeaves) {
            glUniform1f(treeProg.u("uIsLeaf"), 1.0f);
            glBindVertexArray(gpu.foliage.vao);
            if (gpu.foliage.indexCount) glDrawElements(GL_TRIANGLES, gpu.foliage.indexCount, GL_UNSIGNED_INT, nullptr);
        }
        tris += gpu.triangles;
    }
    app.currentLod = chosenLod;
    app.renderedTriangles = tris;

    if (app.showColliders && !app.gameMode) {
        lineProg.use();
        glUniformMatrix4fv(lineProg.u("uViewProj"), 1, GL_FALSE, glm::value_ptr(vp));
        glUniform4f(lineProg.u("uColor"), 1.0f, 0.55f, 0.15f, 1.0f);
        glBindVertexArray(app.lineVao);
        glDrawArrays(GL_LINES, 0, app.lineCount);
    }

    // 2D UI 覆盖层
    if (app.showUi) {
        glViewport(0, 0, width, height);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        ov.draw(uiProg);
        glDisable(GL_BLEND);
    }
}

// ---------------------------------------------------------------------------
// 编辑器界面
// ---------------------------------------------------------------------------
static void drawUi(Overlay& ov, AppState& app, int W, int H) {
    ov.clear();
    app.hits.clear();
    UiDraw ui{ov, app, 0};
    if (!app.showUi) {
        if (app.gameMode) {
            ov.rect(12, 12, 430, 28, kPanel[0], kPanel[1], kPanel[2], 200);
            ov.text("游戏预览 · WASD 移动 / 鼠标视角 / Shift 冲刺 / 空格跳跃 / Tab 返回编辑 / F1 面板",
                    20, 18, kText[0], kText[1], kText[2]);
        }
        return;
    }
    ov.rect(0, 0, W, 38, 18, 24, 22, 255);
    ov.rect(0, 37, W, 1, 52, 74, 62, 255);
    ov.text("TreeGen C++  ·  程序化树模型编辑器", 14, 10, kAccent[0], kAccent[1], kAccent[2]);
    ov.text(app.gameMode ? "游戏预览中" : "编辑模式", 310, 10, kMuted[0], kMuted[1], kMuted[2]);
    if (app.toastTimer > 0.0f) {
        ov.text(app.toast, 420, 10, 250, 210, 120);
    }
    ui.button(W - 165, 5, 150, 28, app.gameMode ? "返回编辑 (Tab)" : "进入游戏预览 (Tab)",
              [&]() { app.gameMode = !app.gameMode; app.showUi = !app.gameMode; },
              app.gameMode);

    const int L = 300, R = 286;
    ov.rect(0, 38, L, H - 38, kPanel[0], kPanel[1], kPanel[2], 250);
    ov.rect(W - R, 38, R, H - 38, kPanel[0], kPanel[1], kPanel[2], 250);
    ov.rect(L, 38, 1, H - 38, 46, 62, 54, 255);
    ov.rect(W - R - 1, 38, 1, H - 38, 46, 62, 54, 255);

    // 左栏：配方与生成参数
    ov.clipTop = 38; ov.clipBottom = H;
    ui.offsetY = app.leftScroll;
    int x = 12, w = L - 24, y = 48;
    auto names = presetNames();
    ui.section(x, y, w, "物种预设"); y += 32;
    int cur = 0;
    for (size_t i = 0; i < names.size(); ++i) if (names[i] == app.recipe.name) cur = static_cast<int>(i);
    ui.button(x, y, 42, 26, "<", [&]() {
        app.recipe = preset(names[(cur - 1 + static_cast<int>(names.size())) % static_cast<int>(names.size())]);
        app.dirty = true;
    });
    ui.button(x + 48, y, w - 96, 26, names[static_cast<size_t>(cur)], []() {});
    ui.button(x + w - 42, y, 42, 26, ">", [&]() {
        app.recipe = preset(names[(cur + 1) % static_cast<int>(names.size())]);
        app.dirty = true;
    });
    y += 34;
    ui.slider(x, y, w, "随机种子", &app.recipe.seed, 1.0f, 999999.0f, "%.0f", true, [&]() { app.dirty = true; });
    y += 36;
    ui.button(x, y, w, 26, "随机种子 / 重新生成", [&]() {
        app.recipe.seed = static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count() % 999999u);
        app.dirty = true;
    });
    y += 36;

    ui.section(x, y, w, "树干与结构"); y += 32;
    ui.slider(x, y, w, "树高 (m)", &app.recipe.height, 2.0f, 48.0f, "%.1f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "基部半径 (m)", &app.recipe.radius, 0.05f, 2.0f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "冠层起点", &app.recipe.start, 0.02f, 0.8f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "冠幅", &app.recipe.spread, 0.08f, 1.2f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "主枝上扬", &app.recipe.lift, -0.2f, 1.3f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "主枝数量", &app.recipe.branches, 4.0f, 64.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "每枝分叉", &app.recipe.forks, 1.0f, 14.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "主干弯曲", &app.recipe.bend, 0.0f, 1.0f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "扭转", &app.recipe.twist, 0.0f, 1.2f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "枝梢下垂", &app.recipe.droop, 0.0f, 1.0f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "不规则度", &app.recipe.irregularity, 0.0f, 1.0f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "倾斜", &app.recipe.lean, -0.5f, 0.5f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "根颈外扩", &app.recipe.flare, 0.0f, 1.0f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "树皮沟壑", &app.recipe.ridges, 0.0f, 2.5f, "%.2f", false, [&]() { app.dirty = true; }); y += 36;

    ui.section(x, y, w, "枝叶与冠形"); y += 32;
    ui.slider(x, y, w, "叶片密度", &app.recipe.density, 0.0f, 2.5f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "叶片尺寸", &app.recipe.leafSize, 0.04f, 0.5f, "%.3f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "冠层拱度", &app.recipe.crown.arch, -0.4f, 0.4f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "分叉上扬", &app.recipe.crown.forkLift, 0.2f, 1.6f, "%.2f", false, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "枝层数量", &app.recipe.crown.tiers, 0.0f, 12.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 36;
    ui.checkbox(x, y, "尖塔针叶冠形", &app.recipe.crown.spire, [&]() { app.dirty = true; }); y += 26;
    ui.button(x, y, 88, 24, "阔叶", [&]() { app.recipe.form = TreeForm::Broadleaf; app.dirty = true; },
              app.recipe.form == TreeForm::Broadleaf);
    ui.button(x + 94, y, 88, 24, "针叶", [&]() { app.recipe.form = TreeForm::Conifer; app.dirty = true; },
              app.recipe.form == TreeForm::Conifer);
    ui.button(x + 188, y, w - 188, 24, "灌木", [&]() { app.recipe.form = TreeForm::Shrub; app.dirty = true; },
              app.recipe.form == TreeForm::Shrub);
    y += 30;
    static const char* kShapes[] = {"椭圆", "栎叶", "枫叶", "针叶", "鳞叶", "披针", "圆叶", "复叶"};
    ui.button(x, y, 32, 24, "<", [&]() {
        app.recipe.leafShape = static_cast<LeafShape>((static_cast<int>(app.recipe.leafShape) + 7) % 8);
        app.dirty = true;
    });
    ui.button(x + 36, y, w - 72, 24, std::string("叶形: ") + kShapes[static_cast<int>(app.recipe.leafShape)], []() {});
    ui.button(x + w - 32, y, 32, 24, ">", [&]() {
        app.recipe.leafShape = static_cast<LeafShape>((static_cast<int>(app.recipe.leafShape) + 1) % 8);
        app.dirty = true;
    });
    y += 34;

    ui.section(x, y, w, "生长模拟 / 习性"); y += 32;
    ui.checkbox(x, y, "启用逐年资源竞争", &app.recipe.growth.enabled, [&]() { app.dirty = true; }); y += 26;
    ui.slider(x, y, w, "树龄 (年)", &app.recipe.growth.age, 1.0f, 200.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "光照", &app.recipe.growth.sunlight, 0.0f, 100.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "水分", &app.recipe.growth.water, 0.0f, 100.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 34;
    ui.slider(x, y, w, "肥力", &app.recipe.growth.fertility, 0.0f, 100.0f, "%.0f", true, [&]() { app.dirty = true; }); y += 36;
    static const char* kHabits[] = {"自然", "幼树", "古树", "风蚀", "截顶", "修剪", "风暴", "焦木"};
    ui.button(x, y, 32, 24, "<", [&]() {
        app.recipe = applyHabit(preset(app.recipe.name), static_cast<TreeHabit>((static_cast<int>(app.recipe.habit) + 7) % 8));
        app.dirty = true;
    });
    ui.button(x + 36, y, w - 72, 24, std::string("习性: ") + kHabits[static_cast<int>(app.recipe.habit)], []() {});
    ui.button(x + w - 32, y, 32, 24, ">", [&]() {
        app.recipe = applyHabit(preset(app.recipe.name), static_cast<TreeHabit>((static_cast<int>(app.recipe.habit) + 1) % 8));
        app.dirty = true;
    });
    y += 36;
    int maxScroll = std::max(0, y - H + 60);
    app.leftScroll = std::clamp(app.leftScroll, 0, maxScroll);

    // 右栏：视图、游戏预览与导出
    ui.offsetY = 0;
    int rx = W - R + 14, rw = R - 28;
    y = 48;
    ui.section(rx, y, rw, "运行统计"); y += 32;
    const auto& m = app.lod.levels.empty() ? TreeModel{} : app.lod.levels[0].model;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "FPS          %.0f", app.fps); ui.label(buf, rx, y); y += 22;
    std::snprintf(buf, sizeof(buf), "绘制三角形   %zu", app.renderedTriangles); ui.label(buf, rx, y); y += 22;
    std::snprintf(buf, sizeof(buf), "LOD0 顶点    %zu", m.wood.vertices.size() + m.foliage.vertices.size()); ui.label(buf, rx, y); y += 22;
    std::snprintf(buf, sizeof(buf), "枝条 / 叶片  %zu / %zu", m.branchCount, m.leafCount); ui.label(buf, rx, y); y += 22;
    std::snprintf(buf, sizeof(buf), "当前 LOD     %d %s", app.currentLod, app.currentLod >= 3 ? "(Impostor)" : ""); ui.label(buf, rx, y); y += 22;
    std::snprintf(buf, sizeof(buf), "碰撞胶囊     %zu", m.colliders.size()); ui.label(buf, rx, y); y += 30;

    ui.section(rx, y, rw, "游戏预览"); y += 32;
    ui.button(rx, y, rw, 30, app.gameMode ? "停止游戏预览 (Tab)" : "开始游戏预览 (Tab)",
              [&]() { app.gameMode = !app.gameMode; app.showUi = !app.gameMode; }, app.gameMode); y += 38;
    ui.slider(rx, y, rw, "风力", &app.windStrength, 0.0f, 1.5f, "%.2f"); y += 34;
    ui.slider(rx, y, rw, "风向 (°)", &app.windDir, 0.0f, 360.0f, "%.0f", true); y += 34;
    ui.slider(rx, y, rw, "时间 (时)", &app.timeOfDay, 0.0f, 24.0f, "%.1f", false); y += 34;
    ui.slider(rx, y, rw, "森林树数量", &app.forestCount, 1.0f, 20.0f, "%.0f", true); y += 34;
    ui.checkbox(rx, y, "自由飞行 (F)", &app.freeFly); y += 26;
    ui.checkbox(rx, y, "显示碰撞体", &app.showColliders); y += 26;
    ui.checkbox(rx, y, "显示地面网格", &app.showGrid); y += 30;

    ui.section(rx, y, rw, "LOD 与显示"); y += 32;
    ui.checkbox(rx, y, "自动 LOD", &app.autoLod, [&]() { if (app.autoLod) app.forcedLod = -1; }); y += 26;
    for (int i = 0; i < 4; ++i) {
        const char* lbl = i == 3 ? "Impostor" : (std::string("LOD ") + std::to_string(i)).c_str();
        ui.button(rx + i * (rw / 4), y, rw / 4 - 3, 24, lbl,
                  [&, i]() { app.autoLod = false; app.forcedLod = i; }, app.forcedLod == i && !app.autoLod);
    }
    y += 32;
    ui.checkbox(rx, y, "显示叶片", &app.showLeaves); y += 24;
    ui.checkbox(rx, y, "风动画", &app.windOn); y += 24;
    ui.checkbox(rx, y, "线框", &app.wireframe); y += 30;

    ui.section(rx, y, rw, "导出 / 文件"); y += 32;
    ui.button(rx, y, rw, 26, "导出 GLB (_WIND + 配方 + 碰撞体)", [&]() {
        std::string err;
        if (exportGLB(app.lod.levels[0].model, "tree.glb", err)) notify(app, "已导出 tree.glb");
        else notify(app, "导出失败: " + err);
    }); y += 30;
    ui.button(rx, y, rw, 26, "导出 OBJ + MTL", [&]() {
        std::string err;
        if (exportOBJ(app.lod.levels[0].model, "tree.obj", err)) notify(app, "已导出 tree.obj");
        else notify(app, "导出失败: " + err);
    }); y += 30;
    ui.button(rx, y, rw / 2 - 3, 26, "保存配方", [&]() {
        std::ofstream f("tree_recipe.json");
        f << recipeToJson(app.recipe);
        notify(app, "已保存 tree_recipe.json");
    });
    ui.button(rx + rw / 2 + 3, y, rw / 2 - 3, 26, "加载配方", [&]() {
        std::ifstream f("tree_recipe.json");
        if (f) {
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            Recipe r; std::string err;
            if (recipeFromJson(text, r, err)) { app.recipe = r; app.dirty = true; notify(app, "已加载配方"); }
            else notify(app, "解析失败: " + err);
        } else notify(app, "找不到 tree_recipe.json");
    });
    y += 38;
    ui.section(rx, y, rw, "操作提示"); y += 30;
    ui.label("左键拖动   旋转/面板", rx, y, kMuted[0], kMuted[1], kMuted[2]); y += 20;
    ui.label("右键拖动   平移视角", rx, y, kMuted[0], kMuted[1], kMuted[2]); y += 20;
    ui.label("滚轮       缩放/滚动", rx, y, kMuted[0], kMuted[1], kMuted[2]); y += 20;
    ui.label("Tab       切换游戏预览", rx, y, kMuted[0], kMuted[1], kMuted[2]); y += 20;
    ui.label("F1        显示/隐藏面板", rx, y, kMuted[0], kMuted[1], kMuted[2]); y += 20;
    ui.label("R         重新随机种子", rx, y, kMuted[0], kMuted[1], kMuted[2]);
}

// ---------------------------------------------------------------------------
// 游戏预览更新：第一人称漫游、重力、碰撞
// ---------------------------------------------------------------------------
static void updateGame(AppState& app, float dt) {
    const bool* keys = SDL_GetKeyboardState(nullptr);
    auto key = [&](SDL_Scancode s) { return keys[s] != false; };
    float cp = std::cos(app.playerPitch), sp = std::sin(app.playerPitch);
    Vec3 fwd(std::sin(app.playerYaw) * cp, sp, -std::cos(app.playerYaw) * cp);
    Vec3 flat = glm::normalize(Vec3(fwd.x, 0.0f, fwd.z));
    Vec3 right = glm::normalize(glm::cross(flat, Vec3(0, 1, 0)));
    float speed = key(SDL_SCANCODE_LSHIFT) ? 14.0f : 6.0f;
    Vec3 move(0.0f);
    if (key(SDL_SCANCODE_W)) move += flat;
    if (key(SDL_SCANCODE_S)) move -= flat;
    if (key(SDL_SCANCODE_D)) move += right;
    if (key(SDL_SCANCODE_A)) move -= right;
    if (glm::length(move) > 0.0f) app.playerPos += glm::normalize(move) * speed * dt;

    if (app.freeFly) {
        if (key(SDL_SCANCODE_SPACE)) app.playerPos.y += speed * dt;
        if (key(SDL_SCANCODE_C)) app.playerPos.y -= speed * dt;
    } else {
        app.playerVy -= 9.8f * dt;
        app.playerPos.y += app.playerVy * dt;
        if (app.playerPos.y <= 1.7f) { app.playerPos.y = 1.7f; app.playerVy = 0.0f; }
        if (key(SDL_SCANCODE_SPACE) && app.playerPos.y <= 1.71f) app.playerVy = 5.2f;
    }
    // 与树干/粗枝胶囊的简易水平碰撞
    for (const auto& c : app.lod.levels[0].model.colliders) {
        Vec3 ab = c.b - c.a;
        float t = glm::clamp(glm::dot(app.playerPos - c.a, ab) / std::max(1e-5f, glm::dot(ab, ab)), 0.0f, 1.0f);
        Vec3 p = c.a + ab * t;
        Vec3 diff = app.playerPos - p;
        diff.y = 0.0f;
        float d = glm::length(diff);
        float minD = c.radius + 0.42f;
        if (d < minD && d > 1e-4f) app.playerPos += (diff / d) * (minD - d);
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--selftest") {
        bool ok = true;
        for (const auto& name : presetNames()) {
            Recipe r = preset(name);
            TreeModel a = generateTree(r, 1.0f);
            TreeModel b = generateTree(r, 1.0f);
            bool deterministic = a.triangleCount() == b.triangleCount() &&
                                 a.wood.vertices.size() == b.wood.vertices.size() &&
                                 a.foliage.vertices.size() == b.foliage.vertices.size();
            bool boundsOk = a.bounds.max.y > r.height * 0.5f && a.bounds.min.y > -r.radius;
            LodChain lod = buildLodChain(r, 3, 1.0f);
            bool lodOk = lod.levels.size() == 3 &&
                         lod.levels[0].model.triangleCount() > lod.levels[1].model.triangleCount() &&
                         lod.levels[1].model.triangleCount() > lod.levels[2].model.triangleCount();
            bool lodSelect = lod.select(r.height * 0.5f, 0) == 0 &&
                             lod.select(r.height * 3.0f, 0) >= 1;
            Impostor imp = bakeImpostor(a, 64);
            bool impOk = imp.rgba.size() == 64u * 64u * 4u;
            std::string err;
            bool glb = exportGLB(a, "selftest_tree.glb", err);
            bool obj = exportOBJ(a, "selftest_tree.obj", err);
            std::string json = recipeToJson(r);
            Recipe loaded;
            bool jsonOk = recipeFromJson(json, loaded, err) && loaded.name == r.name &&
                          std::abs(loaded.height - r.height) < 1e-4f;
            bool growthOk = true;
            if (r.growth.enabled) {
                GrowthResult g = simulateGrowth(r);
                growthOk = g.height > 0.0f && g.radius > 0.0f;
            }
            std::printf("[%s] tri=%zu wood=%zu leaf=%zu branch=%zu colliders=%zu | det=%d bounds=%d lod=%d/%d imp=%d glb=%d obj=%d json=%d growth=%d\n",
                        name.c_str(), a.triangleCount(), a.wood.vertices.size(), a.foliage.vertices.size(),
                        a.branchCount, a.colliders.size(), deterministic, boundsOk, lodOk, lodSelect,
                        impOk, glb, obj, jsonOk, growthOk);
            ok = ok && deterministic && boundsOk && lodOk && lodSelect && impOk && glb && obj && jsonOk && growthOk
                 && a.triangleCount() > 1000 && !a.colliders.empty();
        }
        Recipe oak = preset("European Oak");
        oak.growth.enabled = true;
        GrowthResult g = simulateGrowth(oak);
        Recipe young = modulateByGrowth(oak, g);
        Recipe sapling = applyHabit(oak, TreeHabit::Sapling);
        bool habitOk = sapling.height < oak.height * 0.7f && young.height > 0.0f && !g.stage.empty();
        std::printf("生长模拟: stage=%s height=%.2f radius=%.3f mature=%.2f | 习性=%d\n",
                    g.stage.c_str(), g.height, g.radius, g.mature, habitOk);
        ok = ok && habitOk;
        std::printf("SELFTEST %s\n", ok ? "OK" : "FAIL");
        return ok ? 0 : 1;
    }

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr << "SDL 初始化失败: " << SDL_GetError() << "\n";
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window* window = SDL_CreateWindow("TreeGen C++ · 树模型编辑器 / 游戏预览", 1440, 900,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::cerr << "创建窗口失败: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    if (!gl || !loadGlFunctions()) {
        std::cerr << "OpenGL 3.3 上下文创建失败: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }
    SDL_GL_SetSwapInterval(1);
    int W = 0, H = 0;
    SDL_GetWindowSizeInPixels(window, &W, &H);

    GlProgram treeProg, groundProg, impostorProg, lineProg, uiProg;
    if (!treeProg.build(kTreeVert, kTreeFrag, "tree") ||
        !groundProg.build(kGroundVert, kGroundFrag, "ground") ||
        !impostorProg.build(kImpostorVert, kImpostorFrag, "impostor") ||
        !lineProg.build(kLineVert, kLineFrag, "line") ||
        !uiProg.build(kUiVert, kUiFrag, "ui")) {
        SDL_Quit();
        return 1;
    }
    AppState app;
    Overlay ov;
    ov.init(W, H);
    initStaticGeometry(app);
    rebuildTree(app);

    Uint64 last = SDL_GetTicksNS();
    bool quit = false;
    while (!quit) {
        Uint64 now = SDL_GetTicksNS();
        float dt = std::clamp(static_cast<float>((now - last) / 1e9), 0.001f, 0.1f);
        last = now;
        app.fps = app.fps * 0.9f + (1.0f / dt) * 0.1f;
        app.time += dt * (app.windOn ? 1.0f : 0.0f);
        if (app.toastTimer > 0.0f) app.toastTimer -= dt;

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) quit = true;
            else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                SDL_Keycode k = ev.key.key;
                if (k == SDLK_ESCAPE) {
                    if (app.gameMode) { app.gameMode = false; app.showUi = true; SDL_SetWindowRelativeMouseMode(window, false); }
                    else quit = true;
                } else if (k == SDLK_TAB) {
                    app.gameMode = !app.gameMode;
                    app.showUi = !app.gameMode;
                    SDL_SetWindowRelativeMouseMode(window, app.gameMode);
                    if (app.gameMode) { app.playerPos = Vec3(0, 1.7f, std::max(8.0f, app.recipe.height * 0.9f)); app.playerVy = 0; }
                } else if (k == SDLK_F1) {
                    app.showUi = !app.showUi;
                } else if (k == SDLK_R) {
                    app.recipe.seed = static_cast<uint32_t>(SDL_GetTicks() % 999999u);
                    app.dirty = true;
                } else if (k == SDLK_F) {
                    app.freeFly = !app.freeFly;
                } else if (k >= SDLK_0 && k <= SDLK_3) {
                    app.autoLod = false;
                    app.forcedLod = (k == SDLK_0) ? -1 : (k - SDLK_1);
                    if (k == SDLK_0) app.autoLod = true;
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                app.mouseX = static_cast<int>(ev.motion.x);
                app.mouseY = static_cast<int>(ev.motion.y);
                if (app.sliderApply && app.dragging) {
                    float nt = std::clamp(static_cast<float>(app.mouseX - app.sliderX) /
                                          static_cast<float>(std::max(1, app.sliderW)), 0.0f, 1.0f);
                    app.sliderApply(nt);
                } else if (app.gameMode && SDL_GetWindowRelativeMouseMode(window)) {
                    app.playerYaw += ev.motion.xrel * 0.0025f;
                    app.playerPitch = std::clamp(app.playerPitch - ev.motion.yrel * 0.0025f, -1.45f, 1.45f);
                } else if (app.cameraDrag) {
                    if (app.dragButton == SDL_BUTTON_RIGHT) {
                        float s = app.orbitDistance * 0.002f;
                        Vec3 right(std::cos(app.orbitYaw), 0, -std::sin(app.orbitYaw));
                        app.orbitTarget += right * (-ev.motion.xrel * s) + Vec3(0, ev.motion.yrel * s, 0);
                    } else {
                        app.orbitYaw -= ev.motion.xrel * 0.006f;
                        app.orbitPitch = std::clamp(app.orbitPitch + ev.motion.yrel * 0.006f, -0.15f, 1.35f);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                app.mouseX = static_cast<int>(ev.button.x);
                app.mouseY = static_cast<int>(ev.button.y);
                bool hit = false;
                if (app.showUi) {
                    for (auto it = app.hits.rbegin(); it != app.hits.rend(); ++it) {
                        if (app.mouseX >= it->x && app.mouseX < it->x + it->w &&
                            app.mouseY >= it->y && app.mouseY < it->y + it->h) {
                            if (it->action) it->action();
                            hit = true;
                            break;
                        }
                    }
                }
                if (!hit && !app.gameMode) {
                    app.cameraDrag = true;
                    app.dragButton = static_cast<uint8_t>(ev.button.button);
                } else if (!hit && app.gameMode && !SDL_GetWindowRelativeMouseMode(window)) {
                    SDL_SetWindowRelativeMouseMode(window, true);
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                app.cameraDrag = false;
                app.dragging = false;
                app.sliderApply = nullptr;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                if (app.showUi && app.mouseX < 300 && app.leftScroll >= 0) {
                    app.leftScroll = std::max(0, app.leftScroll - static_cast<int>(ev.wheel.y * 36));
                } else if (!app.gameMode) {
                    app.orbitDistance = std::clamp(app.orbitDistance * (1.0f - ev.wheel.y * 0.1f),
                                                   app.recipe.height * 0.25f, app.recipe.height * 8.0f);
                }
            }
        }

        if (app.dirty) rebuildTree(app);
        if (app.gameMode) updateGame(app, dt);
        drawUi(ov, app, W, H);
        renderScene(app, W, H, treeProg, groundProg, impostorProg, lineProg, uiProg, ov);
        SDL_GL_SwapWindow(window);
        int nw = 0, nh = 0;
        if (SDL_GetWindowSizeInPixels(window, &nw, &nh) && (nw != W || nh != H)) {
            W = nw; H = nh;
            ov.init(W, H);
        }
    }
    SDL_SetWindowRelativeMouseMode(window, false);
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}


