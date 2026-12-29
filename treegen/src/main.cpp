// TreeGen C++ —— 树模型编辑器与游戏预览示例
// 基于 TreeGen.html 算法移植，使用 SDL3 + OpenGL 3.3 Core + stb_truetype。
#include "treegen/PlantGen.h"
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
#include <shellapi.h>
#endif
#define SDL_OPENGL_1_NO_PROTOTYPES
#define SDL_OPENGL_1_FUNCTION_TYPEDEFS
#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_opengl_glext.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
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
    X(glGenerateMipmap, PFNGLGENERATEMIPMAPPROC) \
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
layout(location = 5) in vec4 aHang; // x=自由长度/4 y=每枝相位，对应原版 _HANG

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
        // 树干摆动（原版逐字）：force*weight²*min(1,height*.55)，
        // 调制 0.084 + 0.112*gust(0.27Hz) + 0.047*sin(2.45t+y)(0.39Hz)——稳定微倾+微颤
        float weight = clamp(aPos.y / max(0.001, uHeight), 0.0, 1.0);
        float sway = uWindStrength * weight * weight * min(1.0, uHeight * 0.55);
        transformed.xz += uBreeze * sway * (0.084 + 0.112 * gust +
                          0.047 * sin(2.45 * uTime + aPos.y + offset));
        // 叶片颤动（原版逐字，仅叶卡；原版枝干网格无此属性不走此项）
        float phase = 6.283185 * aWind.y + offset;
        float rate = 8.0 + aWind.z * 7.0;
        float t = uTime * rate + phase;
        float tip = uIsLeaf > 0.5 ? aWind.x * aWind.x * aWind.w * uWindStrength *
                    (0.055 + 0.13 * aWind.z) : 0.0;
        // 二次谐波 1.71×rate，相位不随谐波缩放（原版 tgAngle(tgRate*1.71)+2.71*phase）
        float wave = sin(t) + 0.34 * sin(1.71 * rate * uTime + 2.71 * phase);
        transformed += tip * (0.78 + 0.27 * gust) *
                       (n * wave + vec3(uBreeze.x, 0.35, uBreeze.y) * 0.48 * cos(t));
        // 叶片法线随颤动轻微摆动（仅叶卡）
        if (uIsLeaf > 0.5) n = normalize(n + vec3(cos(t) * 0.12, 0.0, sin(t) * 0.12));
        // 垂枝悬挂摆动（原版逐字 iv(mode='hang')）：枝条从顶端悬挂，自由长度决定幅度。
        // swing=free*min(1,.35+.4free)*min(2,force)；顺风向 (0.035+.05gust+.028sin(2.3t+beat))，
        // 侧向 (0.022*sin(1.37t+1.7beat))——两频独立构成椭圆轨迹
        if (aHang.x > 0.001) {
            float freeLen = aHang.x * 4.0;
            float swing = freeLen * min(1.0, 0.35 + 0.4 * freeLen) * min(2.0, uWindStrength);
            float beat = 6.283185 * aHang.y + offset;
            transformed.xz += uBreeze * swing *
                              (0.035 + 0.05 * gust + 0.028 * sin(2.3 * uTime + beat));
            transformed.xz += vec2(-uBreeze.y, uBreeze.x) * swing * 0.022 *
                              sin(1.37 * uTime + beat * 1.7);
        }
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
uniform sampler2D uBarkTex;
uniform float uUseBark;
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
    // 树干采样烘焙树皮纹理（沟壑明暗/色斑已烘入 RGB），叶片保持纯顶点色
    vec3 baseCol = vColor;
    if (uUseBark > 0.5) baseCol *= texture(uBarkTex, vUv).rgb;
    vec3 lit = baseCol * (ambient + uSunColor * mix(diffuse, wrap, uIsLeaf));
    if (uIsLeaf > 0.5) {
        float back = max(0.0, dot(-N, L));
        lit += baseCol * uSunColor * back * 0.28;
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
uniform float uHalfW;
uniform float uTime;
uniform float uWindStrength;
out vec2 vUv;
out vec3 vWorldPos;
void main() {
    vec3 center = vec3(0.0, uHeight * 0.5, 0.0);
    vec3 right = normalize(vec3(uCamPos.z - uModel[3].z, 0.0, -(uCamPos.x - uModel[3].x)));
    vec3 pos = center + right * aPos.x * uHalfW + vec3(0.0, aPos.y * uHeight * 0.5, 0.0);
    pos.x += sin(uTime * 1.7 + uModel[3].x) * pos.y * 0.004 * uWindStrength;
    vec4 world = uModel * vec4(pos, 1.0);
    vUv = vec2(aUv.x, 1.0 - aUv.y);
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
        glEnableVertexAttribArray(5); glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, hang)));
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
// 轻量 UI：CPU 光栅化覆盖层 + stb_truetype 多字体集（中文按码点自动回退）
// ---------------------------------------------------------------------------
struct Glyph {
    int w = 0, h = 0, xoff = 0, yoff = 0;
    int baselineDelta = 0;
    std::vector<uint8_t> alpha;
    float advance = 0.0f;
};

inline bool nextUtf8(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    const uint8_t b0 = static_cast<uint8_t>(s[i]);
    size_t len = 1;
    uint32_t mask = 0xFFu;
    if (b0 >= 0xF0u) { len = 4; mask = 0x07u; }
    else if (b0 >= 0xE0u) { len = 3; mask = 0x0Fu; }
    else if (b0 >= 0xC0u) { len = 2; mask = 0x1Fu; }
    if (i + len > s.size()) { len = 1; mask = 0xFFu; }
    cp = b0 & mask;
    for (size_t k = 1; k < len; ++k) {
        const uint8_t bk = static_cast<uint8_t>(s[i + k]);
        if ((bk & 0xC0u) != 0x80u) { cp = b0; len = 1; break; }
        cp = (cp << 6) | (bk & 0x3Fu);
    }
    i += len;
    return true;
}

struct FontFace {
    std::string name;
    std::vector<uint8_t> data;
    stbtt_fontinfo info{};
    float scale = 1.0f;
    int ascent = 0;
    bool init(const uint8_t* bytes, size_t size, int ttcIndex, float px, std::string label) {
        if (!bytes || size < 128) return false;
        data.assign(bytes, bytes + size);
        int off = stbtt_GetFontOffsetForIndex(data.data(), ttcIndex);
        if (off < 0 || !stbtt_InitFont(&info, data.data(), off)) { data.clear(); return false; }
        name = std::move(label);
        scale = stbtt_ScaleForPixelHeight(&info, px);
        int descent = 0, lineGap = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &lineGap);
        ascent = static_cast<int>(std::round(ascent * scale));
        return true;
    }
    bool has(uint32_t cp) const { return stbtt_FindGlyphIndex(&info, static_cast<int>(cp)) != 0; }
};

// 字体名匹配辅助：解析 TTF/TTC 的 name 表，支持英文名、中文名与文件名别名
inline uint16_t tgU16(const uint8_t* p) { return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]); }
inline uint32_t tgU32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
inline std::string normalizeFontName(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (unsigned char ch : s) {
        if (ch <= 0x20 || ch == '_' || ch == '-') {
            if (!prevSpace) out.push_back(' ');
            prevSpace = true;
        } else {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<unsigned char>(ch + 32);
            out.push_back(static_cast<char>(ch));
            prevSpace = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
inline std::string utf16beToUtf8(const uint8_t* p, size_t bytes) {
    std::string out;
    out.reserve(bytes);
    for (size_t i = 0; i + 1 < bytes; i += 2) {
        uint32_t c = (static_cast<uint32_t>(p[i]) << 8) | p[i + 1];
        if (c >= 0xD800 && c <= 0xDBFF && i + 3 < bytes) {
            uint32_t c2 = (static_cast<uint32_t>(p[i + 2]) << 8) | p[i + 3];
            if (c2 >= 0xDC00 && c2 <= 0xDFFF) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; }
        }
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}
inline bool readFileAt(std::ifstream& f, uint64_t off, void* dst, size_t n) {
    f.seekg(static_cast<std::streamoff>(off), std::ios::beg);
    f.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
    return static_cast<size_t>(f.gcount()) == n;
}

struct FontLocator {
    std::string path;
    int index = 0;
    std::string key() const { return path + "#" + std::to_string(index); }
};

class SystemFontIndex {
public:
    static const SystemFontIndex& get() {
        static SystemFontIndex index;
        return index;
    }
    const FontLocator* find(const std::string& fontName) const {
        const std::string key = normalizeFontName(fontName);
        if (key.empty()) return nullptr;
        auto it = byName_.find(key);
        return it == byName_.end() ? nullptr : &it->second;
    }
private:
    std::unordered_map<std::string, FontLocator> byName_;
    SystemFontIndex() { build(); }
    static void addAlias(std::unordered_map<std::string, FontLocator>& map, const std::string& alias, const FontLocator& loc) {
        const std::string norm = normalizeFontName(alias);
        if (!norm.empty() && !map.count(norm)) map.emplace(norm, loc);
    }
    static void scanFontFile(const std::filesystem::path& p,
                             std::unordered_map<std::string, FontLocator>& map) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return;
        uint8_t head[12];
        if (!readFileAt(f, 0, head, 12)) return;
        std::vector<uint32_t> offsets;
        if (head[0] == 't' && head[1] == 't' && head[2] == 'c' && head[3] == 'f') {
            const uint32_t count = std::min<uint32_t>(tgU32(head + 8), 64);
            std::vector<uint8_t> raw(static_cast<size_t>(count) * 4);
            if (!readFileAt(f, 12, raw.data(), raw.size())) return;
            for (uint32_t i = 0; i < count; ++i) offsets.push_back(tgU32(raw.data() + static_cast<size_t>(i) * 4));
        } else {
            offsets.push_back(0);
        }
        const std::string stem = p.stem().string();
        for (size_t fi = 0; fi < offsets.size(); ++fi) {
            uint8_t sfnt[12];
            if (!readFileAt(f, offsets[fi], sfnt, 12)) continue;
            const uint16_t numTables = tgU16(sfnt + 4);
            if (numTables == 0 || numTables > 512) continue;
            std::vector<uint8_t> dir(static_cast<size_t>(numTables) * 16);
            if (!readFileAt(f, offsets[fi] + 12, dir.data(), dir.size())) continue;
            uint64_t nameOff = 0;
            uint32_t nameLen = 0;
            for (uint16_t ti = 0; ti < numTables; ++ti) {
                const uint8_t* rec = dir.data() + static_cast<size_t>(ti) * 16;
                if (rec[0] == 'n' && rec[1] == 'a' && rec[2] == 'm' && rec[3] == 'e') {
                    nameOff = tgU32(rec + 8);
                    nameLen = tgU32(rec + 12);
                    break;
                }
            }
            if (nameOff == 0 || nameLen < 6 || nameLen > (1u << 20)) continue;
            std::vector<uint8_t> tab(nameLen);
            if (!readFileAt(f, nameOff, tab.data(), tab.size())) continue;
            const uint16_t count = tgU16(tab.data() + 2);
            const uint16_t stringOff = tgU16(tab.data() + 4);
            FontLocator loc;
            loc.path = p.string();
            loc.index = static_cast<int>(fi);
            bool any = false;
            const size_t recEnd = 6 + static_cast<size_t>(count) * 12;
            for (uint16_t ri = 0; ri < count; ++ri) {
                const size_t recOff = 6 + static_cast<size_t>(ri) * 12;
                if (recOff + 12 > recEnd || recOff + 12 > tab.size()) break;
                const uint8_t* rec = tab.data() + recOff;
                const uint16_t platform = tgU16(rec);
                const uint16_t encoding = tgU16(rec + 2);
                const uint16_t nameId = tgU16(rec + 6);
                const uint16_t len = tgU16(rec + 8);
                const uint16_t off = tgU16(rec + 10);
                if (nameId != 1 && nameId != 4 && nameId != 6 && nameId != 16) continue;
                const size_t begin = static_cast<size_t>(stringOff) + off;
                if (begin + len > tab.size()) continue;
                std::string text;
                if (platform == 3 || platform == 0) {
                    text = utf16beToUtf8(tab.data() + begin, len);
                } else if (platform == 1 && encoding == 0) {
                    text.assign(reinterpret_cast<const char*>(tab.data() + begin), len);
                } else {
                    continue;
                }
                if (!text.empty()) { addAlias(map, text, loc); any = true; }
            }
            if (any) addAlias(map, stem, loc);
        }
    }
    void build() {
#if defined(_WIN32)
        std::vector<std::filesystem::path> dirs;
        char buf[MAX_PATH] = {};
        if (GetEnvironmentVariableA("WINDIR", buf, MAX_PATH) > 0) dirs.emplace_back(std::filesystem::path(buf) / "Fonts");
        dirs.emplace_back("C:/Windows/Fonts");
        if (GetEnvironmentVariableA("LOCALAPPDATA", buf, MAX_PATH) > 0)
            dirs.emplace_back(std::filesystem::path(buf) / "Microsoft/Windows/Fonts");
#else
        std::vector<std::filesystem::path> dirs;
#endif
        std::set<std::string> seen;
        for (const auto& dir : dirs) {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code fec;
                if (!it->is_regular_file(fec)) continue;
                std::string ext = it->path().extension().string();
                for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ext != ".ttf" && ext != ".ttc") continue;  // stb_truetype 仅光栅化 TrueType 轮廓
                const std::string full = it->path().string();
                if (!seen.insert(full).second) continue;
                scanFontFile(it->path(), byName_);
            }
        }
    }
};

struct UiText {
    static constexpr const char* kDefaultFontNames = "Microsoft YaHei,SimHei,SimSun,Consolas";

    std::vector<FontFace> faces;
    std::map<uint32_t, Glyph> cache;
    std::set<std::string> loadedKeys;
    bool fallbackLoaded = false;
    float px = 15.0f;
    int ascent = 15;
    int primary = 0;
    int missing = 0;

    static std::vector<std::string> splitFontNames(const std::string& spec) {
        std::vector<std::string> out;
        std::string cur;
        auto flush = [&]() {
            size_t b = cur.find_first_not_of(" \t");
            size_t e = cur.find_last_not_of(" \t");
            if (b != std::string::npos) out.push_back(cur.substr(b, e - b + 1));
            cur.clear();
        };
        for (char ch : spec) {
            if (ch == ',' || ch == ';' || ch == '|') flush();
            else cur.push_back(ch);
        }
        flush();
        return out;
    }
    bool addFontByName(const std::string& name) {
        const FontLocator* loc = SystemFontIndex::get().find(name);
        if (!loc || loadedKeys.count(loc->key())) return false;
        std::ifstream f(loc->path, std::ios::binary);
        if (!f) return false;
        std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        FontFace face;
        if (!face.init(bytes.data(), bytes.size(), loc->index, px, name)) return false;
        loadedKeys.insert(loc->key());
        faces.push_back(std::move(face));
        return true;
    }
    void loadFromNames(const std::string& spec, float pixelHeight) {
        px = pixelHeight;
        faces.clear();
        loadedKeys.clear();
        cache.clear();
        missing = 0;
        fallbackLoaded = false;
        primary = 0;
        for (const auto& name : splitFontNames(spec)) addFontByName(name);
        if (faces.empty()) {
            for (const char* fb : {"Microsoft YaHei", "SimHei", "SimSun", "Segoe UI", "Arial"}) {
                if (addFontByName(fb)) break;
            }
        }
        if (!faces.empty()) ascent = faces[0].ascent;
        else ascent = static_cast<int>(std::round(px));
    }
    void ensureFallbackFonts() {
        if (fallbackLoaded) return;
        fallbackLoaded = true;
        for (const char* name : {"Microsoft YaHei", "SimHei", "SimSun", "DengXian", "KaiTi",
                                 "FangSong", "Arial Unicode MS", "Segoe UI Symbol", "Arial"}) {
            addFontByName(name);
        }
    }
    void setPrimary(int idx) {
        if (faces.empty()) return;
        int n = static_cast<int>(faces.size());
        primary = ((idx % n) + n) % n;
        ascent = faces[static_cast<size_t>(primary)].ascent;
        cache.clear();
    }
    bool loaded() const { return !faces.empty(); }
    const Glyph& glyph(uint32_t cp) {
        auto it = cache.find(cp);
        if (it != cache.end()) return it->second;
        Glyph g;
        bool found = false;
        auto probe = [&](const FontFace& face) -> bool {
            if (!face.has(cp)) return false;
            int w = 0, h = 0, xo = 0, yo = 0;
            uint8_t* bmp = stbtt_GetCodepointBitmap(&face.info, 0, face.scale, static_cast<int>(cp), &w, &h, &xo, &yo);
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&face.info, static_cast<int>(cp), &adv, &lsb);
            if (!bmp && adv <= 0) return false;
            g.w = w; g.h = h; g.xoff = xo; g.yoff = yo;
            g.baselineDelta = face.ascent - ascent;
            if (bmp) {
                g.alpha.assign(bmp, bmp + static_cast<size_t>(w * h));
                stbtt_FreeBitmap(bmp, nullptr);
            }
            g.advance = adv * face.scale;
            if (g.advance <= 0.0f) g.advance = static_cast<float>(w > 0 ? w : static_cast<int>(px * 0.5f));
            return true;
        };
        int n = static_cast<int>(faces.size());
        for (int k = 0; k < n; ++k) {
            if (probe(faces[static_cast<size_t>((primary + k) % n)])) { found = true; break; }
        }
        if (!found) {
            ensureFallbackFonts();
            n = static_cast<int>(faces.size());
            for (int k = 0; k < n; ++k) {
                if (probe(faces[static_cast<size_t>((primary + k) % n)])) { found = true; break; }
            }
        }
        if (!found) {
            ++missing;
            g.w = static_cast<int>(std::round(px * 0.5f));
            g.h = static_cast<int>(std::round(px * 0.75f));
            g.xoff = 0;
            g.yoff = -g.h;
            g.advance = static_cast<float>(g.w);
            g.alpha.assign(static_cast<size_t>(g.w * g.h), 0);
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x)
                    if (y == 0 || y == g.h - 1 || x == 0 || x == g.w - 1)
                        g.alpha[static_cast<size_t>(y) * static_cast<size_t>(g.w) + static_cast<size_t>(x)] = 160;
        }
        return cache.emplace(cp, std::move(g)).first->second;
    }
    float width(const std::string& s) {
        float w = 0.0f;
        size_t i = 0; uint32_t cp = 0;
        while (nextUtf8(s, i, cp)) w += glyph(cp).advance;
        return w;
    }
    std::string status() const {
        char buf[128];
        const char* name = faces.empty() ? "无字体" : faces[static_cast<size_t>(primary)].name.c_str();
        std::snprintf(buf, sizeof(buf), "%s · %zu 字库", name, faces.size());
        return buf;
    }
};

struct Overlay {
    int w = 0, h = 0;
    int clipTop = 0, clipBottom = 100000;
    std::vector<uint8_t> px;
    GLuint tex = 0, vao = 0, vbo = 0;
    UiText font;
    std::string fontSpec = UiText::kDefaultFontNames;

    void init(int width, int height) {
        w = width; h = height;
        px.assign(static_cast<size_t>(w * h * 4), 0);
        font.loadFromNames(fontSpec, 15.0f);
        std::printf("UI 字体集: %s (字体名: %s)\n", font.status().c_str(), fontSpec.c_str());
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
    void ellipse(float cx, float cy, float rx, float ry, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (rx <= 0.0f || ry <= 0.0f) return;
        int x0 = static_cast<int>(std::floor(cx - rx)), x1 = static_cast<int>(std::ceil(cx + rx));
        int y0 = static_cast<int>(std::floor(cy - ry)), y1 = static_cast<int>(std::ceil(cy + ry));
        for (int y = std::max(clipTop, y0); y <= std::min(std::min(h - 1, clipBottom - 1), y1); ++y) {
            for (int x = std::max(0, x0); x <= std::min(w - 1, x1); ++x) {
                float dx = (static_cast<float>(x) + 0.5f - cx) / rx;
                float dy = (static_cast<float>(y) + 0.5f - cy) / ry;
                float d = dx * dx + dy * dy;
                if (d > 1.0f) continue;
                float edge = std::clamp((1.0f - d) * std::min(rx, ry) * 0.9f, 0.0f, 1.0f);
                blendPixel(x, y, r, g, b, static_cast<uint8_t>(a * edge));
            }
        }
    }
    void circle(float cx, float cy, float rad, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        ellipse(cx, cy, rad, rad, r, g, b, a);
    }
    void line(float x0, float y0, float x1, float y1, float thick, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        float dx = x1 - x0, dy = y1 - y0;
        int steps = static_cast<int>(std::max(std::fabs(dx), std::fabs(dy)) * 1.2f) + 1;
        int half = std::max(0, static_cast<int>(std::round(thick * 0.5f)));
        for (int i = 0; i <= steps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(std::max(1, steps));
            int spx = static_cast<int>(std::round(x0 + dx * t));
            int spy = static_cast<int>(std::round(y0 + dy * t));
            if (half == 0) blendPixel(spx, spy, r, g, b, a);
            else rect(spx - half, spy - half, half * 2 + 1, half * 2 + 1, r, g, b, a);
        }
    }
    void outline(int x, int y, int rw, int rh, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        rect(x, y, rw, 1, r, g, b, a);
        rect(x, y + rh - 1, rw, 1, r, g, b, a);
        rect(x, y, 1, rh, r, g, b, a);
        rect(x + rw - 1, y, 1, rh, r, g, b, a);
    }
    void text(const std::string& s, int x, int y, uint8_t r = 228, uint8_t g = 236, uint8_t b = 228, uint8_t a = 255) {
        size_t i = 0;
        int cx = x;
        uint32_t cp = 0;
        while (nextUtf8(s, i, cp)) {
            const Glyph& gl = font.glyph(cp);
            int baseline = font.ascent + gl.baselineDelta;
            for (int gy = 0; gy < gl.h; ++gy)
                for (int gx = 0; gx < gl.w; ++gx)
                    blendPixel(cx + gx + gl.xoff, y + gy + baseline + gl.yoff, r, g, b,
                               static_cast<uint8_t>(gl.alpha[static_cast<size_t>(gy) * static_cast<size_t>(gl.w) + static_cast<size_t>(gx)] * (a / 255.0f)));
            cx += static_cast<int>(std::round(gl.advance));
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
    GLuint barkTexture = 0;
    GLuint lineVao = 0, lineVbo = 0;
    GLuint quadVao = 0, quadVbo = 0;
    GLsizei lineCount = 0;
    GLuint groundVao = 0, groundVbo = 0;

    // 植株模式（第一期：叶莲座构建器，库面板"植株"分类）
    bool plantMode = false;
    PlantModel plant;
    GpuMesh plantWood, plantFoliage;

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
    Uint64 lastButtonMs = 0; // 按钮防误触冷却时间戳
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
    int libraryScroll = 0;
    int inspectorScroll = 0;
    int inspectorMaxScroll = 0;
    int inspectorTab = 0;
    int libraryFilter = 0; // 0 全部 1 阔叶 2 针叶 3 灌木
    std::string searchQuery;
    bool searchFocused = false;
    int searchRect[4] = {0, 0, 0, 0};
    float libraryContentHeight = 0.0f;
    float inspectorContentHeight = 0.0f;
    Uint64 lastBuildMs = 0;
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

static constexpr uint8_t kPanel[3] = {17, 24, 22};
static constexpr uint8_t kPanel2[3] = {26, 36, 33};
static constexpr uint8_t kPanel3[3] = {35, 49, 44};
static constexpr uint8_t kAccent[3] = {92, 214, 158};
static constexpr uint8_t kAccentDim[3] = {42, 96, 74};
static constexpr uint8_t kText[3] = {226, 236, 228};
static constexpr uint8_t kMuted[3] = {134, 156, 144};
static constexpr uint8_t kBorder[3] = {44, 60, 53};
static constexpr Uint64 kButtonDebounceMs = 150; // 按钮连点防误触冷却（毫秒）
static constexpr int kHeaderH = 46;
static constexpr int kStatusH = 26;
static constexpr int kLeftW = 304;
static constexpr int kRightW = 336;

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
    void addButtonHit(int x, int y, int w, int h, std::function<void()> action) {
        addHit(x, y, w, h, [&app = app, action = std::move(action)]() {
            if (!action) return;
            const Uint64 nowMs = SDL_GetTicks();
            if (nowMs - app.lastButtonMs < kButtonDebounceMs) return;
            app.lastButtonMs = nowMs;
            action();
        });
    }
    // 面板标题条，对应原版 h2.panelBar
    void panelBar(int x, int y, int w, int h, const std::string& title, const std::string& sub) {
        ov.rect(x, y, w, h, kPanel2[0], kPanel2[1], kPanel2[2], 255);
        ov.rect(x, y + h - 1, w, 1, kBorder[0], kBorder[1], kBorder[2], 255);
        ov.rect(x + 12, y + h / 2 - 7, 3, 14, kAccent[0], kAccent[1], kAccent[2], 255);
        ov.text(title, x + 22, y + (h - 17) / 2, kText[0], kText[1], kText[2]);
        if (!sub.empty()) {
            float tw = ov.font.width(title);
            ov.text(sub, x + 22 + static_cast<int>(tw) + 8, y + (h - 17) / 2, kMuted[0], kMuted[1], kMuted[2]);
        }
    }
    void section(int x, int y, int w, const char* title) {
        y -= offsetY;
        ov.rect(x, y, w, 28, 24, 33, 30, 220);
        ov.rect(x, y + 7, 3, 14, kAccent[0], kAccent[1], kAccent[2], 255);
        ov.text(title, x + 12, y + 6, kText[0], kText[1], kText[2]);
        ov.rect(x, y + 27, w, 1, kBorder[0], kBorder[1], kBorder[2], 180);
    }
    void label(const std::string& s, int x, int y, uint8_t r = kText[0], uint8_t g = kText[1], uint8_t b = kText[2]) {
        ov.text(s, x, y - offsetY, r, g, b);
    }
    void muted(const std::string& s, int x, int y) { label(s, x, y, kMuted[0], kMuted[1], kMuted[2]); }
    void button(int x, int y, int w, int h, const std::string& s, std::function<void()> action, bool highlight = false) {
        y -= offsetY;
        bool hov = inside(app.mouseX, app.mouseY, x, y, w, h);
        uint8_t br = highlight ? 46 : (hov ? 42 : 30);
        uint8_t bg = highlight ? 96 : (hov ? 60 : 46);
        uint8_t bb = highlight ? 76 : (hov ? 54 : 42);
        ov.rect(x, y, w, h, br, bg, bb, 255);
        ov.outline(x, y, w, h, highlight ? kAccent[0] : (hov ? static_cast<uint8_t>(72) : kBorder[0]),
                   highlight ? kAccent[1] : (hov ? static_cast<uint8_t>(96) : kBorder[1]),
                   highlight ? kAccent[2] : (hov ? static_cast<uint8_t>(84) : kBorder[2]), 255);
        float tw = ov.font.width(s);
        ov.text(s, x + static_cast<int>((w - tw) * 0.5f), y + (h - 17) / 2,
                kText[0], kText[1], kText[2]);
        // 防误触：同一按钮（以及任意按钮）在冷却时间内只触发一次，连点/双击不会重复执行动作
        if (action) addButtonHit(x, y, w, h, std::move(action));
    }
    void chip(int x, int y, int w, int h, const std::string& s, bool selected, std::function<void()> action) {
        y -= offsetY;
        bool hov = inside(app.mouseX, app.mouseY, x, y, w, h);
        if (selected) {
            ov.rect(x, y, w, h, 40, 86, 68, 255);
            ov.outline(x, y, w, h, kAccent[0], kAccent[1], kAccent[2], 255);
        } else {
            ov.rect(x, y, w, h, hov ? 38 : 28, hov ? 52 : 38, hov ? 47 : 34, 255);
            ov.outline(x, y, w, h, hov ? static_cast<uint8_t>(70) : kBorder[0], hov ? static_cast<uint8_t>(92) : kBorder[1], hov ? static_cast<uint8_t>(80) : kBorder[2], 255);
        }
        float tw = ov.font.width(s);
        ov.text(s, x + static_cast<int>((w - tw) * 0.5f), y + (h - 17) / 2,
                selected ? kAccent[0] : kText[0], selected ? kAccent[1] : kText[1], selected ? kAccent[2] : kText[2]);
        if (action) addButtonHit(x, y, w, h, std::move(action));
    }
    void checkbox(int x, int y, const std::string& s, bool* value, std::function<void()> after = nullptr) {
        y -= offsetY;
        bool hov = inside(app.mouseX, app.mouseY, x, y, 240, 20);
        ov.rect(x, y + 1, 16, 16, hov ? 40 : kPanel2[0], hov ? 55 : kPanel2[1], hov ? 49 : kPanel2[2], 255);
        ov.outline(x, y + 1, 16, 16, *value ? kAccent[0] : kBorder[0], *value ? kAccent[1] : kBorder[1],
                   *value ? kAccent[2] : kBorder[2], 255);
        if (*value) ov.rect(x + 4, y + 5, 8, 8, kAccent[0], kAccent[1], kAccent[2], 255);
        ov.text(s, x + 24, y, kText[0], kText[1], kText[2]);
        addHit(x, y, 240, 20, [value, after = std::move(after)]() mutable {
            *value = !*value;
            if (after) after();
        });
    }
    template <typename T>
    void slider(int x, int y, int w, const std::string& s, T* v, float lo, float hi,
                const char* fmt = "%.2f", bool integer = false, std::function<void()> after = nullptr, bool rebuild = true) {
        int sy = y + 22 - offsetY;
        y -= offsetY;
        ov.text(s, x, y, kMuted[0], kMuted[1], kMuted[2]);
        char buf[64];
        std::snprintf(buf, sizeof(buf), fmt, static_cast<double>(*v));
        ov.text(buf, x + w - static_cast<int>(ov.font.width(buf)), y, kText[0], kText[1], kText[2]);
        ov.rect(x, sy, w, 4, 40, 54, 48, 255);
        float cur = static_cast<float>(*v);
        float t = std::clamp((cur - lo) / std::max(1e-6f, hi - lo), 0.0f, 1.0f);
        ov.rect(x, sy, static_cast<int>(t * w), 4, kAccent[0], kAccent[1], kAccent[2], 255);
        int knob = x + static_cast<int>(t * w);
        bool hov = inside(app.mouseX, app.mouseY, x, sy - 8, w, 20);
        ov.circle(static_cast<float>(knob), static_cast<float>(sy + 2), hov || app.dragging ? 6.0f : 5.0f,
                  236, 246, 238, 255);
        auto apply = [&app = app, v, lo, hi, integer, after, rebuild](float nt) {
            float nv = lo + std::clamp(nt, 0.0f, 1.0f) * (hi - lo);
            if (integer) nv = std::round(nv);
            *v = static_cast<T>(nv);
            if (rebuild) app.dirty = true;
            if (after) after();
        };
        addHit(x, sy - 7, w, 20, [&app = app, apply, lo, hi, integer, x, w]() mutable {
            app.sliderApply = apply;
            app.sliderLo = lo; app.sliderHi = hi;
            app.sliderInt = integer; app.sliderX = x; app.sliderW = w;
            app.dragging = true;
            float nt = std::clamp(static_cast<float>(app.mouseX - x) / static_cast<float>(std::max(1, w)), 0.0f, 1.0f);
            apply(nt);
        });
    }
    void swatch(int x, int y, const std::string& s, const Vec3& c) {
        y -= offsetY;
        ov.text(s, x, y, kMuted[0], kMuted[1], kMuted[2]);
        int sw = 34;
        int sx = x + 256 - sw;
        uint8_t r = static_cast<uint8_t>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f);
        uint8_t g = static_cast<uint8_t>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f);
        uint8_t b = static_cast<uint8_t>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f);
        ov.rect(sx, y - 1, sw, 18, r, g, b, 255);
        ov.outline(sx, y - 1, sw, 18, kBorder[0], kBorder[1], kBorder[2], 255);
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

    float quad[] = {-1, -1, 0, 0, 0,   1, -1, 0, 1, 0,   1, 1, 0, 1, 1,
                    -1, -1, 0, 0, 0,   1, 1, 0, 1, 1,   -1, 1, 0, 0, 1};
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

// 植株重建（第一期：通用花构建器 + 叶莲座，对应原版 _ie/Pf/Tf）
static void rebuildPlant(AppState& app) {
    auto t0 = std::chrono::steady_clock::now();
    for (auto& g : app.gpuLod) g.release();
    app.gpuLod.clear();
    app.lod.levels.clear();
    app.plantWood.release();
    app.plantFoliage.release();
    app.plant = generatePlant(app.plant.recipe);
    app.plantWood.upload(app.plant.wood);
    app.plantFoliage.upload(app.plant.foliage);
    rebuildColliderLines(app);
    app.dirty = false;
    app.lodDirty = true;
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    std::printf("植株生成完成: %s | 三角形 %zu | 叶 %zu | 花 %zu | %.1f ms\n",
                app.plant.recipe.name.c_str(), app.plant.triangleCount(), app.plant.leafCount,
                app.plant.flowerCount, ms);
    std::fflush(stdout);
}

static void rebuildTree(AppState& app) {
    if (app.plantMode) {
        rebuildPlant(app);
        return;
    }
    auto t0 = std::chrono::steady_clock::now();
    for (auto& g : app.gpuLod) g.release();
    app.gpuLod.clear();
    app.lod = buildLodChain(app.recipe, 3, 1.0f);
    app.gpuLod.resize(app.lod.levels.size());
    for (size_t i = 0; i < app.lod.levels.size(); ++i) app.gpuLod[i].upload(app.lod.levels[i].model);
    app.impostor = bakeImpostor(app.lod.levels.front().model, 256);
    if (!app.impostorTex) glGenTextures(1, &app.impostorTex);
    glBindTexture(GL_TEXTURE_2D, app.impostorTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, app.impostor.width, app.impostor.height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, app.impostor.rgba.data());
    // 上传烘焙树皮纹理（完整细节层级生成，各 LOD 共用）
    const TreeModel& barkModel = app.lod.levels.front().model;
    if (!barkModel.barkTex.empty()) {
        if (!app.barkTexture) glGenTextures(1, &app.barkTexture);
        glBindTexture(GL_TEXTURE_2D, app.barkTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, barkModel.barkTexW, barkModel.barkTexH, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, barkModel.barkTex.data());
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    rebuildColliderLines(app);
    app.dirty = false;
    app.lodDirty = true;
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    const auto& m = app.lod.levels[0].model;
    if (!app.dragging) {
        std::printf("生成完成: %s | 三角形 %zu | 枝 %zu | 叶 %zu | 碰撞体 %zu | %.1f ms\n",
                    app.recipe.name.c_str(), m.triangleCount(), m.branchCount, m.leafCount,
                    m.colliders.size(), ms);
        std::fflush(stdout);
    }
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
    float viewportX = 0.0f, viewportY = 0.0f;
    float viewportW = static_cast<float>(width), viewportH = static_cast<float>(height);
    if (app.showUi && !app.gameMode) {
        viewportX = static_cast<float>(kLeftW);
        viewportY = static_cast<float>(kStatusH);
        viewportW = static_cast<float>(std::max(1, width - kLeftW - kRightW));
        viewportH = static_cast<float>(std::max(1, height - kHeaderH - kStatusH));
    }
    glViewport(static_cast<GLint>(viewportX), static_cast<GLint>(viewportY),
               static_cast<GLint>(viewportW), static_cast<GLint>(viewportH));
    float aspect = viewportW / std::max(1.0f, viewportH);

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
    if (!app.plantMode) {
        Rng frng(app.recipe.seed + 991u);
        for (int i = 1; i < app.forestCount; ++i) {
            float ang = static_cast<float>(i) * 2.39996323f;
            float dist = app.recipe.height * (0.55f + 0.42f * std::sqrt(static_cast<float>(i)));
            instances.push_back({Vec3(std::cos(ang) * dist, 0.0f, std::sin(ang) * dist),
                                 frng.next() * 6.28318f, 0.72f + frng.next() * 0.55f});
        }
    }

    float windDirRad = app.windDir * 3.14159265f / 180.0f;
    Vec2 breeze(std::cos(windDirRad), std::sin(windDirRad));
    float wStr = app.windOn ? app.windStrength : 0.0f;
    size_t tris = 0;
    int chosenLod = 0;
    for (const auto& inst : instances) {
        if (app.plantMode) {
            // 植株模式：仅中心植株，无 LOD/impostor/森林
            if (inst.pos.x != 0.0f || inst.pos.z != 0.0f) continue;
            treeProg.use();
            glUniformMatrix4fv(treeProg.u("uViewProj"), 1, GL_FALSE, glm::value_ptr(vp));
            glUniformMatrix4fv(treeProg.u("uModel"), 1, GL_FALSE,
                               glm::value_ptr(glm::rotate(glm::mat4(1.0f), inst.yaw, Vec3(0, 1, 0))));
            glUniform1f(treeProg.u("uTime"), app.time);
            glUniform1f(treeProg.u("uWindStrength"), wStr);
            glUniform2f(treeProg.u("uBreeze"), breeze.x, breeze.y);
            glUniform1f(treeProg.u("uHeight"), std::max(app.plant.recipe.height, 0.05f));
            glUniform3fv(treeProg.u("uSunDir"), 1, glm::value_ptr(sunDir));
            glUniform3fv(treeProg.u("uSunColor"), 1, glm::value_ptr(sunColor));
            glUniform3fv(treeProg.u("uSkyColor"), 1, glm::value_ptr(skyColor));
            glUniform3fv(treeProg.u("uGroundColor"), 1, glm::value_ptr(groundColor));
            glUniform3fv(treeProg.u("uFogColor"), 1, glm::value_ptr(fogColor));
            glUniform3fv(treeProg.u("uCamPos"), 1, glm::value_ptr(eye));
            glUniform1f(treeProg.u("uFogDensity"), fogDensity);
            if (app.wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
            glUniform1f(treeProg.u("uIsLeaf"), 0.0f);
            glUniform1f(treeProg.u("uUseBark"), 0.0f);
            glBindVertexArray(app.plantWood.vao);
            if (app.plantWood.indexCount) glDrawElements(GL_TRIANGLES, app.plantWood.indexCount, GL_UNSIGNED_INT, nullptr);
            if (app.showLeaves) {
                glUniform1f(treeProg.u("uIsLeaf"), 1.0f);
                glBindVertexArray(app.plantFoliage.vao);
                if (app.plantFoliage.indexCount) glDrawElements(GL_TRIANGLES, app.plantFoliage.indexCount, GL_UNSIGNED_INT, nullptr);
            }
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
            tris += app.plant.triangleCount();
            chosenLod = 0;
            continue;
        }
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
            glUniform1f(impostorProg.u("uHalfW"),
                        std::max(app.recipe.height * app.recipe.spread * 1.15f, app.recipe.radius * 4.0f));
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
        const bool hasBark = !app.lod.levels.empty() && !app.lod.levels.front().model.barkTex.empty();
        glUniform1f(treeProg.u("uUseBark"), hasBark ? 1.0f : 0.0f);
        if (hasBark) {
            glUniform1i(treeProg.u("uBarkTex"), 0);
            glBindTexture(GL_TEXTURE_2D, app.barkTexture);
        }
        glBindVertexArray(gpu.wood.vao);
        if (gpu.wood.indexCount) glDrawElements(GL_TRIANGLES, gpu.wood.indexCount, GL_UNSIGNED_INT, nullptr);
        if (app.showLeaves) {
            glUniform1f(treeProg.u("uIsLeaf"), 1.0f);
            glUniform1f(treeProg.u("uUseBark"), 0.0f);
            glBindVertexArray(gpu.foliage.vao);
            if (gpu.foliage.indexCount) glDrawElements(GL_TRIANGLES, gpu.foliage.indexCount, GL_UNSIGNED_INT, nullptr);
        }
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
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

    // 2D UI 覆盖层（游戏模式下只绘制左上角操作提示）
    if (app.showUi || app.gameMode) {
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
static const char* presetZhName(const std::string& name) {
    if (name == "White Oak" || name == "European Oak") return "夏栎（欧洲橡树）";
    if (name == "Sitka Spruce") return "西加云杉";
    if (name == "Downy Birch" || name == "Silver Birch") return "毛桦";
    if (name == "Sycamore Maple") return "欧亚槭";
    if (name == "Aleppo Pine") return "阿勒颇松";
    if (name == "Japanese Cedar") return "日本柳杉";
    if (name == "Weeping Willow") return "垂柳";
    if (name == "Common Hazel") return "欧榛";
    if (name == "Giant Sequoia") return "巨杉";
    if (name == "Early Crocus") return "早春番红花";
    if (name == "Russian Comfrey (Bocking 14)") return "俄国聚合草";
    if (name == "Wood Forget-Me-Not") return "林地勿忘我";
    if (name == "Snake's-Head Fritillary") return "蛇头贝母";
    if (name == "Harebell") return "圆叶风铃草";
    return name.c_str();
}

static const char* formLabel(TreeForm f) {
    switch (f) { case TreeForm::Broadleaf: return "阔叶"; case TreeForm::Conifer: return "针叶"; case TreeForm::Shrub: return "灌木"; }
    return "阔叶";
}
static const char* leafShapeLabel(LeafShape s) {
    switch (s) {
        case LeafShape::Oval: return "椭圆"; case LeafShape::Oak: return "栎叶"; case LeafShape::Maple: return "枫叶";
        case LeafShape::Needle: return "针叶"; case LeafShape::Scale: return "鳞叶"; case LeafShape::Lance: return "披针";
        case LeafShape::Round: return "圆叶"; case LeafShape::Compound: return "复叶";
    }
    return "椭圆";
}
static const char* habitLabel(TreeHabit h) {
    switch (h) {
        case TreeHabit::Natural: return "自然"; case TreeHabit::Sapling: return "幼树"; case TreeHabit::Old: return "古树";
        case TreeHabit::Windswept: return "风蚀"; case TreeHabit::Pollarded: return "截顶"; case TreeHabit::Pruned: return "修剪";
        case TreeHabit::Storm: return "风暴"; case TreeHabit::Charred: return "焦木";
    }
    return "自然";
}

static void frameTree(AppState& app) {
    if (app.plantMode) {
        float h = std::max(app.plant.recipe.height, 0.05f);
        app.orbitTarget = Vec3(0.0f, h * 0.45f, 0.0f);
        app.orbitDistance = std::max(0.35f, h * 4.5f);
        app.orbitPitch = 0.32f;
        app.orbitYaw = 0.62f;
        return;
    }
    app.orbitTarget = Vec3(0.0f, app.recipe.height * 0.5f, 0.0f);
    app.orbitDistance = std::max(4.0f, app.recipe.height * 1.55f);
    app.orbitPitch = 0.14f;
    app.orbitYaw = 0.62f;
}

static std::string lowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

static void drawTreeThumb(Overlay& ov, const Recipe& r, int x, int y, int w, int h) {
    ov.rect(x, y, w, h, 15, 22, 20, 255);
    ov.rect(x, y + h / 2, w, h / 2, 17, 25, 22, 255);
    ov.ellipse(static_cast<float>(x + w / 2), static_cast<float>(y + h - 7), w * 0.40f, 5.0f, 30, 42, 36, 255);
    auto toByte = [](float v, float boost = 1.0f) {
        return static_cast<uint8_t>(std::clamp(v * boost, 0.0f, 1.0f) * 255.0f);
    };
    uint8_t lr = toByte(r.leaf.r, 1.15f), lg = toByte(r.leaf.g, 1.15f), lb = toByte(r.leaf.b, 1.15f);
    uint8_t tr = toByte(r.tips.r, 1.1f), tg = toByte(r.tips.g, 1.1f), tb = toByte(r.tips.b, 1.1f);
    uint8_t br = toByte(r.bark.r, 1.05f), bg = toByte(r.bark.g, 1.05f), bb = toByte(r.bark.b, 1.05f);
    float cx = static_cast<float>(x + w / 2);
    float baseY = static_cast<float>(y + h - 8);
    float topY = static_cast<float>(y + 7);
    float treeH = baseY - topY;
    bool conifer = r.form == TreeForm::Conifer || r.crown.spire;
    if (conifer) {
        ov.line(cx, baseY, cx, topY + treeH * 0.16f, 2.4f, br, bg, bb, 255);
        int layers = 6;
        for (int i = 0; i < layers; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(layers - 1); // 0 顶 -> 1 底
            float cy = topY + treeH * (0.10f + 0.72f * t);
            float rx = (w * 0.36f) * (0.20f + 0.85f * t);
            float ry = treeH * 0.085f * (0.85f + 0.35f * t);
            uint8_t mr = static_cast<uint8_t>((lr * (1.0f - 0.35f * t) + tr * 0.35f * t));
            uint8_t mg = static_cast<uint8_t>((lg * (1.0f - 0.35f * t) + tg * 0.35f * t));
            uint8_t mb = static_cast<uint8_t>((lb * (1.0f - 0.35f * t) + tb * 0.35f * t));
            ov.ellipse(cx, cy, rx, ry, static_cast<uint8_t>(mr * 0.86f), static_cast<uint8_t>(mg * 0.86f),
                       static_cast<uint8_t>(mb * 0.86f), 240);
            ov.ellipse(cx - rx * 0.18f, cy - ry * 0.28f, rx * 0.68f, ry * 0.68f, mr, mg, mb, 235);
        }
    } else if (r.form == TreeForm::Shrub) {
        for (int i = -1; i <= 1; ++i) {
            float ex = cx + static_cast<float>(i) * w * 0.20f;
            float ey = baseY - treeH * (0.52f + 0.08f * static_cast<float>(i & 1));
            ov.line(cx + static_cast<float>(i) * 3.0f, baseY, ex, ey, 2.0f, br, bg, bb, 255);
            ov.ellipse(ex, ey, w * 0.18f, treeH * 0.16f, lr, lg, lb, 240);
            ov.ellipse(ex - 3.0f, ey - 3.0f, w * 0.12f, treeH * 0.11f, tr, tg, tb, 235);
        }
        ov.ellipse(cx, baseY - treeH * 0.42f, w * 0.26f, treeH * 0.20f, lr, lg, lb, 245);
        ov.ellipse(cx - 5.0f, baseY - treeH * 0.50f, w * 0.16f, treeH * 0.12f, tr, tg, tb, 235);
    } else {
        float lean = r.lean * 12.0f;
        float trunkTop = baseY - treeH * 0.58f;
        ov.line(cx, baseY, cx + lean, trunkTop, 3.0f, br, bg, bb, 255);
        ov.line(cx + lean, trunkTop, cx + lean - w * 0.16f, trunkTop - treeH * 0.10f, 1.6f, br, bg, bb, 255);
        ov.line(cx + lean, trunkTop * 0.99f, cx + lean + w * 0.15f, trunkTop - treeH * 0.08f, 1.6f, br, bg, bb, 255);
        // 树冠团簇
        float crownCX = cx + lean;
        float crownCY = topY + treeH * 0.36f;
        auto blob = [&](float ox, float oy, float rx, float ry, float mix) {
            uint8_t r0 = static_cast<uint8_t>(lr * (1.0f - mix) + tr * mix);
            uint8_t g0 = static_cast<uint8_t>(lg * (1.0f - mix) + tg * mix);
            uint8_t b0 = static_cast<uint8_t>(lb * (1.0f - mix) + tb * mix);
            ov.ellipse(crownCX + ox, crownCY + oy, rx, ry, static_cast<uint8_t>(r0 * 0.82f),
                       static_cast<uint8_t>(g0 * 0.82f), static_cast<uint8_t>(b0 * 0.82f), 240);
        };
        auto blobLit = [&](float ox, float oy, float rx, float ry, float mix) {
            uint8_t r0 = static_cast<uint8_t>(lr * (1.0f - mix) + tr * mix);
            uint8_t g0 = static_cast<uint8_t>(lg * (1.0f - mix) + tg * mix);
            uint8_t b0 = static_cast<uint8_t>(lb * (1.0f - mix) + tb * mix);
            ov.ellipse(crownCX + ox, crownCY + oy, rx, ry, r0, g0, b0, 245);
        };
        float cw = w * 0.36f;
        float ch = treeH * 0.36f;
        blob(-cw * 0.55f, ch * 0.30f, cw * 0.72f, ch * 0.62f, 0.05f);
        blob(cw * 0.55f, ch * 0.25f, cw * 0.72f, ch * 0.62f, 0.08f);
        blob(0.0f, ch * 0.42f, cw * 0.78f, ch * 0.55f, 0.12f);
        blobLit(-cw * 0.25f, -ch * 0.20f, cw * 0.66f, ch * 0.64f, 0.45f);
        blobLit(cw * 0.30f, -ch * 0.08f, cw * 0.58f, ch * 0.56f, 0.55f);
        blobLit(0.0f, ch * 0.05f, cw * 0.62f, ch * 0.56f, 0.35f);
    }
}

static void drawUi(Overlay& ov, AppState& app, int W, int H) {
    ov.clear();
    app.hits.clear();
    UiDraw ui{ov, app, 0};
    const int top = kHeaderH;
    const int panelBottom = H - kStatusH;
    if (!app.showUi) {
        if (app.gameMode) {
            ov.rect(12, 12, 620, 30, kPanel[0], kPanel[1], kPanel[2], 205);
            ov.text("游戏预览 · WASD 移动 / 鼠标视角 / Shift 冲刺 / 空格跳跃 / Tab 返回编辑 / F1 面板",
                    20, 18, kText[0], kText[1], kText[2]);
        } else {
            ov.rect(12, 12, 300, 30, kPanel[0], kPanel[1], kPanel[2], 205);
            ov.text("面板已隐藏 · 按 F1 恢复面板 / Tab 游戏预览", 20, 18, kText[0], kText[1], kText[2]);
        }
        return;
    }

    // ======================= 顶部栏 =======================
    ov.rect(0, 0, W, kHeaderH, 13, 19, 17, 255);
    ov.rect(0, kHeaderH - 1, W, 1, kBorder[0], kBorder[1], kBorder[2], 255);
    // 品牌树形徽标
    ov.circle(25.0f, 25.0f, 2.6f, 120, 82, 56, 255);
    ov.rect(23, 24, 4, 12, 120, 82, 56, 255);
    ov.circle(25.0f, 19.0f, 8.0f, 32, 106, 78, 255);
    ov.circle(19.0f, 24.0f, 6.5f, 44, 138, 104, 255);
    ov.circle(31.0f, 24.0f, 6.5f, 44, 138, 104, 255);
    ov.circle(22.0f, 17.0f, 4.0f, 92, 214, 158, 255);
    ov.text("TreeGen", 46, 13, kText[0], kText[1], kText[2]);
    int brandX = 46 + static_cast<int>(ov.font.width("TreeGen")) + 5;
    ov.text("Studio", brandX, 13, kAccent[0], kAccent[1], kAccent[2]);
    ov.text("v2.24 · C++ 原生", brandX + static_cast<int>(ov.font.width("Studio")) + 12, 15,
            kMuted[0], kMuted[1], kMuted[2]);

    // 模式切换
    ui.offsetY = 0;
    ui.chip(kLeftW + 18, 9, 74, 28, "网格编辑", !app.gameMode, []() {});
    ui.chip(kLeftW + 96, 9, 74, 28, "游戏预览", app.gameMode, [&app]() {
        app.gameMode = !app.gameMode;
        app.showUi = !app.gameMode;
        if (app.gameMode) {
            app.playerPos = Vec3(0.0f, 1.7f, std::max(8.0f, app.recipe.height * 0.9f));
            app.playerYaw = 0.0f; app.playerPitch = 0.08f; app.playerVy = 0.0f;
        }
    });

    // 右侧功能按钮
    std::string fontName = ov.font.faces.empty() ? "无字体" : ov.font.faces[static_cast<size_t>(ov.font.primary)].name;
    int bx = W - 12;
    ui.button(bx - 122, 9, 122, 28, app.gameMode ? "返回编辑 (Tab)" : "游戏预览 (Tab)", [&app]() {
        app.gameMode = !app.gameMode;
        app.showUi = !app.gameMode;
        if (app.gameMode) {
            app.playerPos = Vec3(0.0f, 1.7f, std::max(8.0f, app.recipe.height * 0.9f));
            app.playerYaw = 0.0f; app.playerPitch = 0.08f; app.playerVy = 0.0f;
        }
    }, app.gameMode);
    bx -= 130;
    ui.button(bx - 94, 9, 94, 28, app.showUi ? "隐藏面板" : "显示面板", [&app]() {
        app.showUi = !app.showUi;
        if (!app.showUi) notify(app, "面板已隐藏，按 F1 可恢复");
    });
    bx -= 102;
    std::string fontBtn = "字体: " + fontName + " (F2)";
    int fw = std::max(150, static_cast<int>(ov.font.width(fontBtn)) + 24);
    ui.button(bx - fw, 9, fw, 28, fontBtn, [&app, &ov]() {
        ov.font.setPrimary(ov.font.primary + 1);
        notify(app, "字体: " + (ov.font.faces.empty() ? std::string("无字体") : ov.font.faces[static_cast<size_t>(ov.font.primary)].name));
    });

    // ======================= 左侧：资产库 =======================
    ov.clipTop = top; ov.clipBottom = panelBottom;
    ov.rect(0, top, kLeftW, panelBottom - top, kPanel[0], kPanel[1], kPanel[2], 252);
    ov.rect(kLeftW - 1, top, 1, panelBottom - top, kBorder[0], kBorder[1], kBorder[2], 255);
    ui.offsetY = 0;
    ui.panelBar(0, top, kLeftW, 34, "资产库", "Asset library");

    int lx = 12, lw = kLeftW - 24;
    // 搜索框
    int searchY = top + 44;
    ov.rect(lx, searchY, lw, 30, 12, 17, 16, 255);
    ov.outline(lx, searchY, lw, 30, app.searchFocused ? kAccent[0] : kBorder[0],
               app.searchFocused ? kAccent[1] : kBorder[1], app.searchFocused ? kAccent[2] : kBorder[2], 255);
    ov.circle(static_cast<float>(lx + 16), static_cast<float>(searchY + 14), 4.2f, 150, 170, 158, 255);
    ov.circle(static_cast<float>(lx + 16), static_cast<float>(searchY + 14), 2.8f, 12, 17, 16, 255);
    ov.line(static_cast<float>(lx + 19), static_cast<float>(searchY + 17),
            static_cast<float>(lx + 23), static_cast<float>(searchY + 21), 1.4f, 150, 170, 158, 255);
    std::string shownQuery = app.searchQuery.empty() ? "搜索物种或学名…" : app.searchQuery;
    ov.text(shownQuery, lx + 30, searchY + 7,
            app.searchQuery.empty() ? kMuted[0] : kText[0], app.searchQuery.empty() ? kMuted[1] : kText[1],
            app.searchQuery.empty() ? kMuted[2] : kText[2]);
    if (app.searchFocused) {
        int caretX = lx + 30 + static_cast<int>(ov.font.width(shownQuery)) + 1;
        if (app.searchQuery.empty()) caretX = lx + 30;
        ov.rect(caretX, searchY + 7, 1, 16, kAccent[0], kAccent[1], kAccent[2], 255);
    }
    app.searchRect[0] = lx; app.searchRect[1] = searchY; app.searchRect[2] = lw; app.searchRect[3] = 30;
    ui.addHit(lx, searchY, lw, 30, [&app]() { app.searchFocused = true; });

    // 分类筛选（4 = 植株：第一期叶莲座构建器物种）
    static const char* kFilters[] = {"全部", "阔叶", "针叶", "灌木", "植株"};
    int chipW = (lw - 4 * 6) / 5;
    int filterY = searchY + 38;
    for (int i = 0; i < 5; ++i) {
        ui.chip(lx + i * (chipW + 6), filterY, chipW, 26, kFilters[i], app.libraryFilter == i, [&app, i]() {
            app.libraryFilter = i;
            app.libraryScroll = 0;
        });
    }

    // 过滤物种（植株分类走 PlantGen 预设表）
    std::vector<std::string> visibleNames;
    const bool plantFilter = app.libraryFilter == 4;
    if (plantFilter) {
        for (const auto& name : plantPresetNames()) {
            if (!app.searchQuery.empty()) {
                PlantRecipe pr = plantPreset(name);
                std::string q = lowerAscii(app.searchQuery);
                std::string hay = lowerAscii(name + " " + pr.name);
                if (hay.find(q) == std::string::npos) continue;
            }
            visibleNames.push_back(name);
        }
    } else {
    for (const auto& name : presetNames()) {
        Recipe pr = preset(name);
        bool isConifer = pr.form == TreeForm::Conifer || pr.crown.spire;
        bool passFilter = app.libraryFilter == 0 ||
                          (app.libraryFilter == 1 && !isConifer && pr.form == TreeForm::Broadleaf) ||
                          (app.libraryFilter == 2 && isConifer) ||
                          (app.libraryFilter == 3 && pr.form == TreeForm::Shrub);
        if (!passFilter) continue;
        if (!app.searchQuery.empty()) {
            std::string q = lowerAscii(app.searchQuery);
            std::string hay = lowerAscii(std::string(name) + " " + pr.species + " " + presetZhName(name));
            if (hay.find(q) == std::string::npos) continue;
        }
        visibleNames.push_back(name);
    }
    }
    char countBuf[96];
    std::snprintf(countBuf, sizeof(countBuf), "%d / %d 个%s", static_cast<int>(visibleNames.size()),
                  plantFilter ? static_cast<int>(plantPresetNames().size()) : static_cast<int>(presetNames().size()),
                  plantFilter ? "植株" : "物种");
    ui.offsetY = 0;
    ov.text(countBuf, lx, filterY + 34, kMuted[0], kMuted[1], kMuted[2]);

    // 物种卡片网格（可滚动）
    int listClipTop = filterY + 58;
    ov.clipTop = listClipTop; ov.clipBottom = panelBottom - 6;
    const int cols = 2;
    const int gap = 8;
    const int cardW = (lw - gap) / 2;
    const int cardH = 108;
    int rows = (static_cast<int>(visibleNames.size()) + cols - 1) / cols;
    int contentH = rows * (cardH + gap) + 6;
    int listViewH = (panelBottom - 6) - listClipTop;
    int maxScroll = std::max(0, contentH - listViewH);
    app.libraryScroll = std::clamp(app.libraryScroll, 0, maxScroll);
    app.libraryContentHeight = static_cast<float>(contentH);
    int listStartY = listClipTop + 4 - app.libraryScroll;
    for (size_t idx = 0; idx < visibleNames.size(); ++idx) {
        const std::string& name = visibleNames[idx];
        int row = static_cast<int>(idx) / cols;
        int col = static_cast<int>(idx) % cols;
        int cx0 = lx + col * (cardW + gap);
        int cy0 = listStartY + row * (cardH + gap);
        if (cy0 + cardH <= listClipTop || cy0 >= panelBottom - 6) continue;
        Recipe pr = preset(name);
        bool selected = plantFilter ? (app.plantMode && app.plant.recipe.name == name)
                                    : ((app.recipe.name == name && !app.plantMode) ||
                                       (name == "White Oak" && app.recipe.name == "European Oak" && !app.plantMode));
        bool hov = UiDraw::inside(app.mouseX, app.mouseY, cx0, cy0, cardW, cardH) &&
                   app.mouseY >= listClipTop && app.mouseY < panelBottom - 6;
        if (selected) {
            ov.rect(cx0, cy0, cardW, cardH, 28, 46, 40, 255);
            ov.outline(cx0, cy0, cardW, cardH, kAccent[0], kAccent[1], kAccent[2], 255);
        } else {
            ov.rect(cx0, cy0, cardW, cardH, hov ? 32 : 23, hov ? 44 : 32, hov ? 40 : 29, 255);
            ov.outline(cx0, cy0, cardW, cardH, hov ? static_cast<uint8_t>(74) : kBorder[0],
                       hov ? static_cast<uint8_t>(96) : kBorder[1], hov ? static_cast<uint8_t>(84) : kBorder[2], 255);
        }
        if (plantFilter) {
            // 植株卡片：基生叶莲座缩略（中心花头 + 放射叶瓣）
            PlantRecipe pr2 = plantPreset(name);
            auto toByte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
            ov.rect(cx0 + 7, cy0 + 7, cardW - 14, 58, 16, 23, 20, 255);
            float fx = static_cast<float>(cx0 + cardW / 2), fy = static_cast<float>(cy0 + 36);
            uint8_t tr = toByte(pr2.tips.r), tg = toByte(pr2.tips.g), tb = toByte(pr2.tips.b);
            for (int k = 0; k < 6; ++k) {
                float a = k * 1.0472f + 0.35f;
                ov.ellipse(fx + std::cos(a) * 12.0f, fy + std::sin(a) * 12.0f, 7.5f, 4.5f, tr, tg, tb, 255);
            }
            uint8_t cr = toByte(pr2.core.r), cg = toByte(pr2.core.g), cb = toByte(pr2.core.b);
            ov.ellipse(fx, fy, 6.0f, 6.0f, cr, cg, cb, 255);
            uint8_t lr = toByte(pr2.leaf.r * 1.1f), lg = toByte(pr2.leaf.g * 1.1f), lb = toByte(pr2.leaf.b * 1.1f);
            for (int k = 0; k < 8; ++k) {
                float a = k * 0.7854f + 0.15f;
                ov.ellipse(fx + std::cos(a) * 25.0f, fy + std::sin(a) * 22.0f, 8.0f, 3.0f, lr, lg, lb, 235);
            }
        } else {
            drawTreeThumb(ov, pr, cx0 + 7, cy0 + 7, cardW - 14, 58);
        }
        std::string zh = presetZhName(name);
        ov.text(zh, cx0 + 8, cy0 + 68, selected ? kAccent[0] : kText[0], selected ? kAccent[1] : kText[1],
                selected ? kAccent[2] : kText[2]);
        ov.text(plantFilter ? plantPreset(name).latin : pr.species, cx0 + 8, cy0 + 87, kMuted[0], kMuted[1], kMuted[2]);
        int hitY = std::max(cy0, listClipTop);
        int hitH = std::min(cy0 + cardH, panelBottom - 6) - hitY;
        if (hitH > 0) {
            if (plantFilter) {
                ui.addButtonHit(cx0, hitY, cardW, hitH, [&app, name]() {
                    app.plantMode = true;
                    app.plant.recipe = plantPreset(name);
                    // 信息胶囊/检查器标题桥接字段
                    app.recipe.name = app.plant.recipe.name;
                    app.recipe.species = app.plant.recipe.latin;
                    app.recipe.height = app.plant.recipe.height;
                    app.plantWood.release();
                    app.plantFoliage.release();
                    frameTree(app);
                    app.dirty = true;
                    app.inspectorScroll = 0;
                    notify(app, "已切换植株: " + std::string(presetZhName(name)));
                });
            } else {
            ui.addButtonHit(cx0, hitY, cardW, hitH, [&app, name]() {
                app.plantMode = false;
                app.plantWood.release();
                app.plantFoliage.release();
                app.recipe = preset(name);
                frameTree(app);
                app.dirty = true;
                app.inspectorScroll = 0;
                notify(app, "已切换物种: " + std::string(presetZhName(name)));
            });
            }
        }
    }
    if (visibleNames.empty()) {
        ui.offsetY = 0;
        ov.text("没有匹配的物种", lx + 12, listClipTop + 24, kMuted[0], kMuted[1], kMuted[2]);
    }

    // ======================= 右侧：属性检查器 =======================
    const int rx = W - kRightW;
    ov.clipTop = top; ov.clipBottom = panelBottom;
    ov.rect(rx, top, kRightW, panelBottom - top, kPanel[0], kPanel[1], kPanel[2], 252);
    ov.rect(rx, top, 1, panelBottom - top, kBorder[0], kBorder[1], kBorder[2], 255);
    ui.offsetY = 0;
    ui.panelBar(rx, top, kRightW, 34, "属性", "Inspector");

    int sbViewH = 0, sbContentTop = 0; // 检查器滚动条几何（植株模式保持 0）
    if (app.plantMode) {
        // 植株检查器（第一期：只读信息 + 统计；配方控件后续期接入）
        const int pix = rx + 16;
        const int piw = kRightW - 32;
        int py = top + 44;
        ov.circle(static_cast<float>(pix + 4), static_cast<float>(py + 9), 4.0f, kAccent[0], kAccent[1],
                  kAccent[2], 255);
        ov.text(presetZhName(app.plant.recipe.name), pix + 16, py, kText[0], kText[1], kText[2]);
        ov.text(app.plant.recipe.latin, pix + 16, py + 21, kMuted[0], kMuted[1], kMuted[2]);
        py += 46;
        const PlantRecipe& pl = app.plant.recipe;
        const char* formZh = pl.form == PlantForm::Goblet      ? "杯状 goblet"
                             : pl.form == PlantForm::Comfrey   ? "卷聚伞 comfrey"
                             : pl.form == PlantForm::Forget    ? "勿忘我 forget"
                             : pl.form == PlantForm::Fritillary ? "垂钟 fritillary"
                             : pl.form == PlantForm::Harebell  ? "铃铛 harebell"
                             : pl.form == PlantForm::Vetch     ? "蝶形花 vetch"
                             : pl.form == PlantForm::GroundIvy ? "连钱草 groundIvy"
                             : pl.form == PlantForm::DeadNettle ? "唇形轮生 deadNettle"
                             : pl.form == PlantForm::Mullein   ? "密穗 mullein"
                             : pl.form == PlantForm::Teasel    ? "刺头 teasel"
                             : pl.form == PlantForm::Lip       ? "唇形花 lip"
                             : pl.form == PlantForm::Raceme    ? "总状 raceme"
                             : pl.form == PlantForm::Umbel     ? "伞形 umbel"
                             : pl.form == PlantForm::Bract     ? "苞片花瓣 bract"
                             : pl.form == PlantForm::Pennywort ? "圆叶垫 pennywort"
                             : pl.form == PlantForm::Natans    ? "浮叶 natans"
                             : pl.form == PlantForm::Milfoil   ? "轮生羽叶 milfoil"
                             : pl.form == PlantForm::Starwort  ? "沉水线叶 starwort"
                             : pl.form == PlantForm::Crispus   ? "卷叶 crispus"
                             : pl.form == PlantForm::FringeLily ? "斑点叶垫 fringeLily"
                             : pl.form == PlantForm::Nuphar    ? "睡莲垫 nuphar"
                                                               : "漂浮株 frogbit";
        const char* varZh = pl.variant == PlantVariant::Fresh  ? "盛放"
                            : pl.variant == PlantVariant::Dry  ? "干枯"
                            : pl.variant == PlantVariant::Buds ? "含苞"
                            : pl.variant == PlantVariant::Faded ? "凋谢"
                            : pl.variant == PlantVariant::Peak  ? "盛花期"
                            : pl.variant == PlantVariant::Sparse ? "稀疏"
                            : pl.variant == PlantVariant::Young ? "幼株"
                            : pl.variant == PlantVariant::Ripe  ? "果期"
                                                                : "风染";
        auto prow = [&](const char* k, const std::string& v) {
            ov.text(k, pix, py, kMuted[0], kMuted[1], kMuted[2]);
            int vx2 = pix + piw - static_cast<int>(ov.font.width(v));
            ov.text(v, vx2, py, kText[0], kText[1], kText[2]);
            py += 24;
        };
        char pbuf[96];
        ui.section(pix, py, piw, "配方"); py += 34;
        prow("花型 form", formZh);
        std::snprintf(pbuf, sizeof(pbuf), "%.3f m", pl.height); prow("株高 height", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%d", pl.stems); prow("花茎数 stems", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%d", pl.count); prow("花被数 count", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%.3f / %.3f", pl.bladeLength, pl.bladeWidth);
        prow("莲座叶长/宽", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%.3f", pl.stature); prow("茎高 stature", pbuf);
        prow("变体 variant", varZh);
        ui.section(pix, py, piw, "结构"); py += 34;
        std::snprintf(pbuf, sizeof(pbuf), "%zu", app.plant.leafCount); prow("基生叶（莲座）", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%zu", app.plant.flowerCount); prow("花头", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%zu (%zu+%zu)", app.plant.triangleCount(),
                      app.plant.wood.triangleCount(), app.plant.foliage.triangleCount());
        prow("三角形", pbuf);
        std::snprintf(pbuf, sizeof(pbuf), "%u = 420000+id*193", pl.seed); prow("种子 seed", pbuf);
        app.inspectorContentHeight = static_cast<float>(py - top + 16);
        app.inspectorMaxScroll = 0;
        app.inspectorScroll = 0;
        ui.offsetY = 0;
    } else {
    const int ix = rx + 16;
    const int iw = kRightW - 32;
    int iy = top + 44;
    // 物种标题
    ov.circle(static_cast<float>(ix + 4), static_cast<float>(iy + 9), 4.0f, kAccent[0], kAccent[1], kAccent[2], 255);
    ov.text(presetZhName(app.recipe.name), ix + 16, iy, kText[0], kText[1], kText[2]);
    ov.text(app.recipe.species, ix + 16, iy + 21, kMuted[0], kMuted[1], kMuted[2]);
    // 标签
    int tagY = iy + 43;
    auto drawTag = [&](int& tx, int ty, const std::string& s) {
        int tw = static_cast<int>(ov.font.width(s)) + 14;
        ov.rect(tx, ty, tw, 22, 28, 39, 35, 255);
        ov.outline(tx, ty, tw, 22, kBorder[0], kBorder[1], kBorder[2], 255);
        ov.text(s, tx + 7, ty + 2, kMuted[0], kMuted[1], kMuted[2]);
        tx += tw + 6;
    };
    int tagX = ix;
    drawTag(tagX, tagY, formLabel(app.recipe.form));
    drawTag(tagX, tagY, leafShapeLabel(app.recipe.leafShape));
    drawTag(tagX, tagY, habitLabel(app.recipe.habit));

    // 分页标签
    int tabsY = tagY + 30;
    static const char* kTabs[] = {"形状", "材质", "场景", "LOD"};
    int tabW = (iw - 3 * 6) / 4;
    for (int i = 0; i < 4; ++i) {
        int tx0 = ix + i * (tabW + 6);
        bool sel = app.inspectorTab == i;
        bool hov = UiDraw::inside(app.mouseX, app.mouseY, tx0, tabsY, tabW, 30);
        if (sel) ov.rect(tx0, tabsY, tabW, 30, 32, 50, 44, 255);
        else if (hov) ov.rect(tx0, tabsY, tabW, 30, 26, 37, 33, 255);
        float tw = ov.font.width(kTabs[i]);
        ov.text(kTabs[i], tx0 + static_cast<int>((tabW - tw) * 0.5f), tabsY + 6,
                sel ? kAccent[0] : kText[0], sel ? kAccent[1] : kText[1], sel ? kAccent[2] : kText[2]);
        if (sel) ov.rect(tx0, tabsY + 28, tabW, 2, kAccent[0], kAccent[1], kAccent[2], 255);
        ui.addButtonHit(tx0, tabsY, tabW, 30, [&app, i]() {
            app.inspectorTab = i;
            app.inspectorScroll = 0;
        });
    }
    ov.rect(rx + 1, tabsY + 31, kRightW - 2, 1, kBorder[0], kBorder[1], kBorder[2], 200);

    // 检查器滚动区域
    int contentTop = tabsY + 36;
    int resetBarH = 42;
    int contentBottom = panelBottom - resetBarH;
    sbContentTop = contentTop;
    ov.clipTop = contentTop; ov.clipBottom = contentBottom;
    ui.offsetY = app.inspectorScroll;
    int y = contentTop + 8;
    auto addSliderRow = [&](const std::string& label, auto* field, float lo, float hi, const char* fmt = "%.2f",
                            bool integer = false, bool rebuild = true, std::function<void()> after = nullptr) {
        ui.slider(ix, y, iw, label, field, lo, hi, fmt, integer, after, rebuild);
        y += 42;
    };

    if (app.inspectorTab == 0) {
        // 随机种子行
        ui.label("随机种子", ix, y + 4, kMuted[0], kMuted[1], kMuted[2]);
        int seedBoxX = ix + 80;
        int seedBoxW = iw - 80 - 74;
        ov.rect(seedBoxX, y - 2, seedBoxW, 28, 12, 17, 16, 255);
        ov.outline(seedBoxX, y - 2, seedBoxW, 28, kBorder[0], kBorder[1], kBorder[2], 255);
        {
            char sbuf[32]; std::snprintf(sbuf, sizeof(sbuf), "%u", app.recipe.seed);
            ov.text(sbuf, seedBoxX + 9, y + 3, kText[0], kText[1], kText[2]);
        }
        ui.button(ix + iw - 68, y - 2, 68, 28, "随机", [&app]() {
            app.recipe.seed = static_cast<uint32_t>((SDL_GetTicks() * 2654435761u) % 999983u + 1u);
            app.dirty = true;
        });
        y += 40;

        ui.section(ix, y, iw, "树形结构"); y += 34;
        addSliderRow("树高 (m)", &app.recipe.height, 2.0f, 48.0f, "%.1f");
        addSliderRow("基部半径 (m)", &app.recipe.radius, 0.05f, 2.0f, "%.2f");
        addSliderRow("冠层起点", &app.recipe.start, 0.02f, 0.8f, "%.2f");
        addSliderRow("冠幅", &app.recipe.spread, 0.08f, 1.2f, "%.2f");
        addSliderRow("主枝上扬", &app.recipe.lift, -0.2f, 1.3f, "%.2f");
        addSliderRow("主枝数量", &app.recipe.branches, 4.0f, 64.0f, "%.0f", true);
        addSliderRow("每枝分叉", &app.recipe.forks, 1.0f, 14.0f, "%.0f", true);
        addSliderRow("主干弯曲", &app.recipe.bend, 0.0f, 1.0f, "%.2f");
        addSliderRow("扭转", &app.recipe.twist, 0.0f, 1.2f, "%.2f");
        addSliderRow("枝梢下垂", &app.recipe.droop, 0.0f, 1.0f, "%.2f");
        addSliderRow("不规则度", &app.recipe.irregularity, 0.0f, 1.0f, "%.2f");
        addSliderRow("倾斜", &app.recipe.lean, -0.5f, 0.5f, "%.2f");
        addSliderRow("根颈外扩", &app.recipe.flare, 0.0f, 1.0f, "%.2f");
        y += 4;
        ui.section(ix, y, iw, "生长习性"); y += 34;
        static const char* kHabitNames[] = {"自然", "幼树", "古树", "风蚀", "截顶", "修剪", "风暴", "焦木"};
        int hW = (iw - 3 * 6) / 4;
        for (int i = 0; i < 8; ++i) {
            int hx = ix + (i % 4) * (hW + 6);
            int hy = y + (i / 4) * 32;
            TreeHabit h = static_cast<TreeHabit>(i);
            ui.chip(hx, hy, hW, 26, kHabitNames[i], app.recipe.habit == h, [&app, h]() {
                std::string n = app.recipe.name;
                app.recipe = applyHabit(preset(n), h);
                app.dirty = true;
            });
        }
        y += 2 * 32 + 4;
    } else if (app.inspectorTab == 1) {
        ui.section(ix, y, iw, "冠形与叶形"); y += 34;
        // 树形
        int fW = (iw - 2 * 6) / 3;
        static const char* kForms[] = {"阔叶", "针叶", "灌木"};
        for (int i = 0; i < 3; ++i) {
            TreeForm f = static_cast<TreeForm>(i);
            ui.chip(ix + i * (fW + 6), y, fW, 26, kForms[i], app.recipe.form == f, [&app, f]() {
                app.recipe.form = f;
                app.recipe.crown.spire = (f == TreeForm::Conifer);
                app.dirty = true;
            });
        }
        y += 34;
        static const char* kShapes[] = {"椭圆", "栎叶", "枫叶", "针叶", "鳞叶", "披针", "圆叶", "复叶"};
        int sW = (iw - 3 * 6) / 4;
        for (int i = 0; i < 8; ++i) {
            int shx = ix + (i % 4) * (sW + 6);
            int shy = y + (i / 4) * 32;
            LeafShape s = static_cast<LeafShape>(i);
            ui.chip(shx, shy, sW, 26, kShapes[i], app.recipe.leafShape == s, [&app, s]() {
                app.recipe.leafShape = s;
                app.dirty = true;
            });
        }
        y += 2 * 32 + 2;
        addSliderRow("叶片密度", &app.recipe.density, 0.0f, 2.5f, "%.2f");
        addSliderRow("叶片尺寸", &app.recipe.leafSize, 0.04f, 0.5f, "%.3f");
        addSliderRow("冠层拱度", &app.recipe.crown.arch, -0.4f, 0.4f, "%.2f");
        addSliderRow("分叉上扬", &app.recipe.crown.forkLift, 0.2f, 1.6f, "%.2f");
        addSliderRow("枝层数量", &app.recipe.crown.tiers, 0.0f, 12.0f, "%.0f", true);
        addSliderRow("主干比例", &app.recipe.crown.stem, 0.2f, 1.0f, "%.2f");
        ui.checkbox(ix, y, "尖塔针叶冠形", &app.recipe.crown.spire, [&app]() { app.dirty = true; });
        y += 34;

        ui.section(ix, y, iw, "树皮与配色"); y += 34;
        ui.swatch(ix, y, "树皮颜色", app.recipe.bark); y += 26;
        ui.swatch(ix, y, "嫩枝颜色", app.recipe.youngBark); y += 26;
        ui.swatch(ix, y, "叶片颜色", app.recipe.leaf); y += 26;
        ui.swatch(ix, y, "叶梢颜色", app.recipe.tips); y += 32;
        addSliderRow("树皮尺度", &app.recipe.barkScale, 0.4f, 2.0f, "%.2f");
        addSliderRow("沟壑强度", &app.recipe.ridges, 0.0f, 2.5f, "%.2f");
        addSliderRow("地衣覆盖", &app.recipe.lichen, 0.0f, 1.0f, "%.2f");
        addSliderRow("色彩变化", &app.recipe.variation, 0.0f, 1.0f, "%.2f");
        addSliderRow("枝梢半径", &app.recipe.tipRadius, 0.01f, 0.25f, "%.3f");
        addSliderRow("风柔韧度", &app.recipe.windFlex, 0.0f, 1.2f, "%.2f");
    } else if (app.inspectorTab == 2) {
        ui.section(ix, y, iw, "生长模拟"); y += 34;
        ui.checkbox(ix, y, "启用逐年资源竞争", &app.recipe.growth.enabled, [&app]() { app.dirty = true; });
        y += 30;
        addSliderRow("树龄 (年)", &app.recipe.growth.age, 1.0f, 200.0f, "%.0f", true);
        addSliderRow("光照", &app.recipe.growth.sunlight, 0.0f, 100.0f, "%.0f", true);
        addSliderRow("水分", &app.recipe.growth.water, 0.0f, 100.0f, "%.0f", true);
        addSliderRow("肥力", &app.recipe.growth.fertility, 0.0f, 100.0f, "%.0f", true);
        addSliderRow("风力", &app.recipe.growth.wind, 0.0f, 100.0f, "%.0f", true);
        addSliderRow("太阳角度", &app.recipe.growth.sunAngle, 0.0f, 360.0f, "%.0f", true);
        y += 4;
        ui.section(ix, y, iw, "风与时间"); y += 34;
        addSliderRow("风力强度", &app.windStrength, 0.0f, 1.5f, "%.2f", false, false);
        addSliderRow("风向 (°)", &app.windDir, 0.0f, 360.0f, "%.0f", true, false);
        addSliderRow("时间 (时)", &app.timeOfDay, 0.0f, 24.0f, "%.1f", false, false);
        y += 4;
        ui.section(ix, y, iw, "游戏预览"); y += 34;
        ui.button(ix, y, iw, 30, app.gameMode ? "停止游戏预览 (Tab)" : "开始游戏预览 (Tab)", [&app]() {
            app.gameMode = !app.gameMode;
            app.showUi = !app.gameMode;
            if (app.gameMode) {
                app.playerPos = Vec3(0.0f, 1.7f, std::max(8.0f, app.recipe.height * 0.9f));
                app.playerYaw = 0.0f; app.playerPitch = 0.08f; app.playerVy = 0.0f;
            }
        }, app.gameMode);
        y += 38;
        ui.checkbox(ix, y, "自由飞行 (F)", &app.freeFly); y += 28;
        ui.checkbox(ix, y, "显示碰撞体", &app.showColliders); y += 28;
        addSliderRow("森林树数量", &app.forestCount, 1.0f, 20.0f, "%.0f", true, false);
    } else {
        ui.section(ix, y, iw, "视图与 LOD"); y += 34;
        ui.checkbox(ix, y, "显示地面网格", &app.showGrid); y += 28;
        ui.checkbox(ix, y, "显示叶片", &app.showLeaves); y += 28;
        ui.checkbox(ix, y, "风动画", &app.windOn); y += 28;
        ui.checkbox(ix, y, "线框模式", &app.wireframe); y += 28;
        ui.checkbox(ix, y, "自动 LOD", &app.autoLod, [&app]() { if (app.autoLod) app.forcedLod = -1; }); y += 30;
        static const char* kLodNames[] = {"LOD 0", "LOD 1", "LOD 2", "Impostor"};
        int lW = (iw - 3 * 6) / 4;
        for (int i = 0; i < 4; ++i) {
            bool sel = !app.autoLod && app.forcedLod == i;
            ui.chip(ix + i * (lW + 6), y, lW, 26, kLodNames[i], sel, [&app, i]() {
                app.autoLod = false;
                app.forcedLod = i;
            });
        }
        y += 38;
        ui.section(ix, y, iw, "导出与文件"); y += 34;
        ui.button(ix, y, iw, 30, "导出 GLB（含风权重与碰撞体）", [&app]() {
            std::string err;
            if (exportGLB(app.lod.levels[0].model, "tree.glb", err)) notify(app, "已导出 tree.glb");
            else notify(app, "导出失败: " + err);
        });
        y += 38;
        ui.button(ix, y, iw, 30, "导出 OBJ + MTL", [&app]() {
            std::string err;
            if (exportOBJ(app.lod.levels[0].model, "tree.obj", err)) notify(app, "已导出 tree.obj");
            else notify(app, "导出失败: " + err);
        });
        y += 38;
        int halfBtn = (iw - 8) / 2;
        ui.button(ix, y, halfBtn, 28, "保存配方", [&app]() {
            std::ofstream f("tree_recipe.json");
            f << recipeToJson(app.recipe);
            notify(app, "已保存 tree_recipe.json");
        });
        ui.button(ix + halfBtn + 8, y, halfBtn, 28, "加载配方", [&app]() {
            std::ifstream f("tree_recipe.json");
            if (f) {
                std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                Recipe r; std::string err;
                if (recipeFromJson(text, r, err)) {
                    app.recipe = r; app.dirty = true; frameTree(app); notify(app, "已加载配方");
                } else notify(app, "解析失败: " + err);
            } else notify(app, "找不到 tree_recipe.json");
        });
        y += 40;
        ui.section(ix, y, iw, "运行统计"); y += 34;
        const auto& m = app.lod.levels.empty() ? TreeModel{} : app.lod.levels[0].model;
        auto statRow = [&](const std::string& k, const std::string& v) {
            ui.label(k, ix, y, kMuted[0], kMuted[1], kMuted[2]);
            int vx = ix + iw - static_cast<int>(ov.font.width(v));
            ui.label(v, vx, y, kText[0], kText[1], kText[2]);
            y += 24;
        };
        char vb[64];
        std::snprintf(vb, sizeof(vb), "%.0f", app.fps); statRow("帧率 FPS", vb);
        std::snprintf(vb, sizeof(vb), "%zu", app.renderedTriangles); statRow("绘制三角形", vb);
        std::snprintf(vb, sizeof(vb), "%zu", m.wood.vertices.size() + m.foliage.vertices.size()); statRow("LOD0 顶点", vb);
        std::snprintf(vb, sizeof(vb), "%zu / %zu", m.branchCount, m.leafCount); statRow("枝条 / 叶片", vb);
        std::snprintf(vb, sizeof(vb), "%d%s", app.currentLod, app.currentLod >= 3 ? " (Impostor)" : ""); statRow("当前 LOD", vb);
        std::snprintf(vb, sizeof(vb), "%zu", m.colliders.size()); statRow("碰撞胶囊", vb);
        y += 4;
    }
    y += 12;

    // 计算滚动范围并钳制
    int contentHeight = (y - contentTop) + 8;
    int viewH = contentBottom - contentTop;
    sbViewH = viewH;
    app.inspectorContentHeight = static_cast<float>(contentHeight);
    app.inspectorMaxScroll = std::max(0, contentHeight - viewH);
    app.inspectorScroll = std::clamp(app.inspectorScroll, 0, app.inspectorMaxScroll);

    // 检查器底栏：重置 / 随机
    ui.offsetY = 0;
    ov.clipTop = top; ov.clipBottom = panelBottom;
    int rbY = contentBottom;
    ov.rect(rx, rbY, kRightW, resetBarH, kPanel2[0], kPanel2[1], kPanel2[2], 255);
    ov.rect(rx, rbY, kRightW, 1, kBorder[0], kBorder[1], kBorder[2], 255);
    int halfB = (iw - 8) / 2;
    ui.button(ix, rbY + 8, halfB, 26, "重置为预设", [&app]() {
        std::string n = app.recipe.name;
        app.recipe = preset(n);
        app.dirty = true;
        app.inspectorScroll = 0;
        frameTree(app);
        notify(app, "已重置为预设: " + std::string(presetZhName(n)));
    });
    ui.button(ix + halfB + 8, rbY + 8, halfB, 26, "随机种子", [&app]() {
        app.recipe.seed = static_cast<uint32_t>((SDL_GetTicks() * 2654435761u) % 999983u + 1u);
        app.dirty = true;
    });
    } // else: 树体检查器（植株模式跳过）

    // ======================= 视口叠加层 =======================
    const int vx = kLeftW;
    const int vy = top;
    const int vw = W - kLeftW - kRightW;
    ov.clipTop = vy; ov.clipBottom = panelBottom;
    ui.offsetY = 0;

    // 左上信息胶囊
    {
        char info[192];
        std::snprintf(info, sizeof(info), "%s  ·  %s  ·  H %.1f m  ·  三角 %zu",
                      presetZhName(app.recipe.name), app.recipe.species.c_str(),
                      app.recipe.height, app.renderedTriangles);
        int tw = static_cast<int>(ov.font.width(info));
        ov.rect(vx + 14, vy + 12, std::min(tw + 24, std::max(80, vw - 120)), 28, 11, 17, 15, 185);
        ov.outline(vx + 14, vy + 12, std::min(tw + 24, std::max(80, vw - 120)), 28, kBorder[0], kBorder[1], kBorder[2], 140);
        ov.text(info, vx + 26, vy + 17, kText[0], kText[1], kText[2]);
    }
    // 底部操作提示
    if (vw > 640) {
        const char* hint = "左键旋转 · 右键平移 · 滚轮缩放 · F 适应视图 · Tab 游戏预览";
        int tw = static_cast<int>(ov.font.width(hint));
        ov.rect(vx + 14, panelBottom - 38, tw + 20, 26, 11, 17, 15, 165);
        ov.text(hint, vx + 24, panelBottom - 34, kMuted[0], kMuted[1], kMuted[2]);
    }

    // 右上方位罗盘
    if (vw > 460) {
        float gx = static_cast<float>(W - kRightW - 54);
        float gy = static_cast<float>(vy + 48);
        ov.circle(gx, gy, 30.0f, 11, 17, 15, 175);
        for (float rr = 28.0f; rr >= 29.0f; rr -= 1.0f) {}
        ov.outline(static_cast<int>(gx - 30), static_cast<int>(gy - 30), 60, 60, kBorder[0], kBorder[1], kBorder[2], 160);
        float cy = std::cos(app.orbitYaw), sy = std::sin(app.orbitYaw);
        float ax = gx + cy * 18.0f, ay = gy + sy * 8.0f;
        float azx = gx - sy * 18.0f, azy = gy + cy * 8.0f;
        ov.line(gx, gy, ax, ay, 2.0f, 224, 92, 92, 255);
        ov.line(gx, gy, gx, gy - 18.0f, 2.0f, 120, 220, 140, 255);
        ov.line(gx, gy, azx, azy, 2.0f, 100, 152, 240, 255);
        ov.text("X", static_cast<int>(ax) + 3, static_cast<int>(ay) - 8, 224, 120, 120);
        ov.text("Y", static_cast<int>(gx) - 4, static_cast<int>(gy) - 36, 140, 224, 160);
        ov.text("Z", static_cast<int>(azx) - 10, static_cast<int>(azy) - 6, 120, 166, 240);
        ov.text("透视", static_cast<int>(gx) - 15, static_cast<int>(gy) + 16, kMuted[0], kMuted[1], kMuted[2]);
    }

    // 底部浮动工具条
    {
        struct ToolBtn { const char* label; int w; };
        static const ToolBtn toolDefs[] = {{"适应", 62}, {"网格", 62}, {"线框", 62}, {"风", 52}, {"叶片", 62}, {"碰撞", 62}, {"预览", 68}};
        int totalW = 0;
        for (const auto& d : toolDefs) totalW += d.w + 4;
        totalW += 12; // 分隔
        int tbX = vx + (vw - totalW) / 2;
        int tbY = panelBottom - 46;
        if (vw > 560) {
            ov.rect(tbX - 8, tbY - 5, totalW + 12, 40, 11, 17, 15, 190);
            ov.outline(tbX - 8, tbY - 5, totalW + 12, 40, kBorder[0], kBorder[1], kBorder[2], 150);
            int cx = tbX;
            for (int i = 0; i < 7; ++i) {
                if (i == 1 || i == 6) {
                    ov.rect(cx + 1, tbY + 6, 1, 18, kBorder[0], kBorder[1], kBorder[2], 220);
                    cx += 10;
                }
                bool active = false;
                if (i == 1) active = app.showGrid;
                else if (i == 2) active = app.wireframe;
                else if (i == 3) active = app.windOn;
                else if (i == 4) active = app.showLeaves;
                else if (i == 5) active = app.showColliders;
                else if (i == 6) active = app.gameMode;
                int bi = i;
                ui.chip(cx, tbY, toolDefs[i].w, 30, toolDefs[i].label, active, [&app, bi]() {
                    switch (bi) {
                        case 0: frameTree(app); break;
                        case 1: app.showGrid = !app.showGrid; break;
                        case 2: app.wireframe = !app.wireframe; break;
                        case 3: app.windOn = !app.windOn; break;
                        case 4: app.showLeaves = !app.showLeaves; break;
                        case 5: app.showColliders = !app.showColliders; break;
                        case 6:
                            app.gameMode = !app.gameMode;
                            app.showUi = !app.gameMode;
                            if (app.gameMode) {
                                app.playerPos = Vec3(0.0f, 1.7f, std::max(8.0f, app.recipe.height * 0.9f));
                                app.playerYaw = 0.0f; app.playerPitch = 0.08f; app.playerVy = 0.0f;
                            }
                            break;
                        default: break;
                    }
                });
                cx += toolDefs[i].w + 4;
            }
        }
    }

    // Toast 提示
    if (app.toastTimer > 0.0f && !app.toast.empty()) {
        int tw = static_cast<int>(ov.font.width(app.toast));
        int tx = vx + (vw - tw - 28) / 2;
        int ty = vy + 50;
        ov.rect(tx, ty, tw + 28, 30, 34, 28, 16, 225);
        ov.outline(tx, ty, tw + 28, 30, 140, 110, 50, 220);
        ov.text(app.toast, tx + 14, ty + 6, 250, 214, 128);
    }

    // 滚动条指示（资产库 / 检查器）
    if (maxScroll > 0) {
        int trackH = panelBottom - 6 - listClipTop;
        int barH = std::max(24, trackH * trackH / std::max(1, contentH));
        int barY = listClipTop + (trackH - barH) * app.libraryScroll / std::max(1, maxScroll);
        ov.rect(kLeftW - 5, barY, 3, barH, 70, 96, 84, 200);
    }
    if (!app.plantMode && app.inspectorMaxScroll > 0) {
        int trackH = sbViewH;
        int barH = std::max(24, trackH * trackH / std::max(1, static_cast<int>(app.inspectorContentHeight)));
        int barY = sbContentTop + (trackH - barH) * app.inspectorScroll / std::max(1, app.inspectorMaxScroll);
        ov.rect(W - 5, barY, 3, barH, 70, 96, 84, 200);
    }

    // ======================= 底部状态栏 =======================
    ov.clipTop = 0; ov.clipBottom = H;
    int sbY = H - kStatusH;
    ov.rect(0, sbY, W, kStatusH, 12, 18, 16, 255);
    ov.rect(0, sbY, W, 1, kBorder[0], kBorder[1], kBorder[2], 255);
    ov.text("v2.24.0 · TreeGen Studio C++", 12, sbY + 4, kMuted[0], kMuted[1], kMuted[2]);
    {
        char mid[160];
        std::snprintf(mid, sizeof(mid), "%s · %s · 种子 %u", presetZhName(app.recipe.name),
                      app.recipe.species.c_str(), app.plantMode ? app.plant.recipe.seed : app.recipe.seed);
        int tw = static_cast<int>(ov.font.width(mid));
        ov.text(mid, std::max(kLeftW, (W - tw) / 2), sbY + 4, kText[0], kText[1], kText[2]);
    }
    {
        char rightBuf[128];
        std::snprintf(rightBuf, sizeof(rightBuf), "FPS %.0f · 三角 %zu · LOD %d",
                      app.fps, app.renderedTriangles, app.currentLod);
        int tw = static_cast<int>(ov.font.width(rightBuf));
        ov.text(rightBuf, W - tw - 12, sbY + 4, kMuted[0], kMuted[1], kMuted[2]);
    }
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
    // 与树干/粗枝胶囊的简易水平碰撞（植株模式无碰撞体）
    for (const auto& c : app.plantMode ? std::vector<Capsule>{}
                          : app.lod.levels.empty() ? std::vector<Capsule>{} : app.lod.levels[0].model.colliders) {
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

static std::vector<std::string> utf8Args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide) {
        for (int i = 0; i < count; ++i) {
            const int len = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(len > 0 ? static_cast<size_t>(len - 1) : 0, '\0');
            if (len > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), len, nullptr, nullptr);
            out.push_back(std::move(s));
        }
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i] ? argv[i] : "");
    return out;
}

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8Args(argc, argv);
    std::string fontSpec = UiText::kDefaultFontNames;
    bool selftest = false;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--selftest") selftest = true;
        else if (args[i] == "--font" && i + 1 < args.size()) fontSpec = args[++i];
    }
    if (selftest) {
        bool ok = true;
        for (const auto& name : presetNames()) {
            Recipe r = preset(name);
            TreeModel a = generateTree(r, 1.0f);
            TreeModel b = generateTree(r, 1.0f);
            bool deterministic = a.triangleCount() == b.triangleCount() &&
                                 a.wood.vertices.size() == b.wood.vertices.size() &&
                                 a.foliage.vertices.size() == b.foliage.vertices.size();
            auto allFinite = [](const Mesh& m) {
                for (const auto& v : m.vertices) {
                    auto fin = [](float x) { return std::isfinite(x); };
                    if (!fin(v.pos.x) || !fin(v.pos.y) || !fin(v.pos.z) ||
                        !fin(v.normal.x) || !fin(v.normal.y) || !fin(v.normal.z) ||
                        !fin(v.color.x) || !fin(v.color.y) || !fin(v.color.z) || !fin(v.uv.x) || !fin(v.uv.y))
                        return false;
                }
                return true;
            };
            bool finiteOk = allFinite(a.wood) && allFinite(a.foliage);
            bool boundsOk = a.bounds.max.y > r.height * 0.5f &&
                            a.bounds.max.y < r.height * 1.35f &&
                            a.bounds.min.y > -r.height * 0.15f &&
                            a.bounds.max.x > r.radius && finiteOk;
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
            if (!boundsOk) {
                std::printf("  -> bounds min=(%.3f %.3f %.3f) max=(%.3f %.3f %.3f) r=%.3f h=%.3f finite=%d\n",
                            a.bounds.min.x, a.bounds.min.y, a.bounds.min.z,
                            a.bounds.max.x, a.bounds.max.y, a.bounds.max.z, r.radius, r.height, finiteOk);
            }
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
        // 植株系统（第一期：叶莲座构建器 + 通用花构建器，5 物种）
        {
            auto allFinitePlant = [](const Mesh& m) {
                for (const auto& v : m.vertices) {
                    auto fin = [](float x) { return std::isfinite(x); };
                    if (!fin(v.pos.x) || !fin(v.pos.y) || !fin(v.pos.z) || !fin(v.color.x) ||
                        !fin(v.color.y) || !fin(v.color.z) || !fin(v.uv.x) || !fin(v.uv.y) ||
                        !fin(v.hang.x) || !fin(v.hang.y) || !fin(v.wind.x) || !fin(v.wind.w))
                        return false;
                }
                return true;
            };
            bool plantOk = true;
            for (const auto& name : plantPresetNames()) {
                PlantRecipe pr = plantPreset(name);
                PlantModel a = generatePlant(pr);
                PlantModel b2 = generatePlant(pr);
                bool det = a.triangleCount() == b2.triangleCount() &&
                           a.wood.vertices.size() == b2.wood.vertices.size();
                bool fin = allFinitePlant(a.wood) && allFinitePlant(a.foliage);
                bool geo = a.triangleCount() > 50 && a.leafCount > 0 && a.flowerCount > 0;
                bool sizeOk = a.bounds.max.y > pr.height * 0.25f && a.bounds.max.y < pr.height * 2.5f &&
                              a.bounds.max.x > 0.0f;
                std::printf("[植株 %s] tri=%zu woodV=%zu leafV=%zu 叶=%zu 花=%zu | det=%d finite=%d geo=%d size=%d\n",
                            name.c_str(), a.triangleCount(), a.wood.vertices.size(),
                            a.foliage.vertices.size(), a.leafCount, a.flowerCount, det, fin, geo, sizeOk);
                if (!sizeOk || !geo) {
                    std::printf("  -> bounds min=(%.3f %.3f %.3f) max=(%.3f %.3f %.3f) h=%.3f\n",
                                a.bounds.min.x, a.bounds.min.y, a.bounds.min.z, a.bounds.max.x,
                                a.bounds.max.y, a.bounds.max.z, pr.height);
                }
                plantOk = plantOk && det && fin && geo && sizeOk;
            }
            std::printf("植株系统: %s\n", plantOk ? "OK" : "FAIL");
            ok = ok && plantOk;
        }
        UiText uiFont;
        uiFont.loadFromNames(fontSpec, 15.0f);
        const std::string sample = "TreeGen C++ 程序化树模型编辑器 物种预设 随机种子 树干与结构 枝叶与冠形 生长模拟 习性 运行统计 游戏预览 风力 风向 时间 森林树数量 自由飞行 显示碰撞体 显示地面网格 自动 线框 导出 保存配方 加载配方 操作提示 左键拖动 旋转 平移视角 滚轮 缩放 滚动 切换 重新 椭圆 栎叶 枫叶 针叶 鳞叶 披针 圆叶 复叶 自然 幼树 古树 风蚀 截顶 修剪 风暴 焦木 已导出 失败 找不到 解析";
        int chinese = 0, missing = 0;
        size_t fi = 0; uint32_t fcp = 0;
        while (nextUtf8(sample, fi, fcp)) {
            if (fcp >= 0x4E00u && fcp <= 0x9FFFu) {
                ++chinese;
                const Glyph& gl = uiFont.glyph(fcp);
                if (gl.alpha.empty()) ++missing;
            }
        }
        bool fontOk = !uiFont.faces.empty() && chinese > 100 && missing == 0;
        std::printf("字体集: %d 字库 | 字体名=%s | 中文码点=%d 缺字=%d | %s\n",
                    static_cast<int>(uiFont.faces.size()), fontSpec.c_str(), chinese, missing,
                    uiFont.status().c_str());
        ok = ok && fontOk;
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
    ov.fontSpec = fontSpec;
    ov.init(W, H);
    initStaticGeometry(app);
    frameTree(app);
    rebuildTree(app);
    SDL_StartTextInput(window);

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
            else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                if (app.searchFocused && app.showUi && !app.gameMode) {
                    app.searchQuery += ev.text.text;
                    app.libraryScroll = 0;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                SDL_Keycode k = ev.key.key;
                if (app.searchFocused && app.showUi && !app.gameMode) {
                    if (k == SDLK_ESCAPE) {
                        app.searchFocused = false;
                        app.searchQuery.clear();
                        app.libraryScroll = 0;
                    } else if (k == SDLK_BACKSPACE) {
                        while (!app.searchQuery.empty()) {
                            unsigned char lastByte = static_cast<unsigned char>(app.searchQuery.back());
                            app.searchQuery.pop_back();
                            if ((lastByte & 0xC0u) != 0x80u) break;
                        }
                        app.libraryScroll = 0;
                    } else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
                        app.searchFocused = false;
                    }
                    continue;
                }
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
                } else if (k == SDLK_F2) {
                    ov.font.setPrimary(ov.font.primary + 1);
                    notify(app, "字体: " + (ov.font.faces.empty() ? std::string("无字体") : ov.font.faces[static_cast<size_t>(ov.font.primary)].name));
                } else if (k == SDLK_R) {
                    app.recipe.seed = static_cast<uint32_t>(SDL_GetTicks() % 999999u);
                    app.dirty = true;
                } else if (k == SDLK_F) {
                    if (app.gameMode) app.freeFly = !app.freeFly;
                    else frameTree(app);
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
                    bool inSearch = app.mouseX >= app.searchRect[0] && app.mouseX < app.searchRect[0] + app.searchRect[2] &&
                                    app.mouseY >= app.searchRect[1] && app.mouseY < app.searchRect[1] + app.searchRect[3];
                    if (!inSearch && app.searchFocused) app.searchFocused = false;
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
                if (app.showUi && !app.gameMode) {
                    if (app.mouseX < kLeftW) {
                        if (!app.searchFocused) {
                            app.libraryScroll = std::max(0, app.libraryScroll - static_cast<int>(std::round(ev.wheel.y * 46)));
                        }
                    } else if (app.mouseX > W - kRightW) {
                        app.inspectorScroll = std::clamp(app.inspectorScroll - static_cast<int>(std::round(ev.wheel.y * 46)),
                                                         0, app.inspectorMaxScroll);
                    } else {
                        float minD = app.plantMode ? std::max(0.08f, app.plant.recipe.height * 0.6f)
                                                   : app.recipe.height * 0.25f;
                        float maxD = app.plantMode ? app.plant.recipe.height * 14.0f
                                                   : app.recipe.height * 8.0f;
                        app.orbitDistance = std::clamp(app.orbitDistance * (1.0f - ev.wheel.y * 0.1f),
                                                       minD, maxD);
                    }
                } else if (!app.gameMode) {
                    float minD = app.plantMode ? std::max(0.08f, app.plant.recipe.height * 0.6f)
                                               : app.recipe.height * 0.25f;
                    float maxD = app.plantMode ? app.plant.recipe.height * 14.0f
                                               : app.recipe.height * 8.0f;
                    app.orbitDistance = std::clamp(app.orbitDistance * (1.0f - ev.wheel.y * 0.1f),
                                                   minD, maxD);
                }
            }
        }

        if (app.dirty) {
            const Uint64 nowMs = SDL_GetTicks();
            if (!app.dragging || nowMs - app.lastBuildMs > 80) {
                rebuildTree(app);
                app.lastBuildMs = nowMs;
            }
        }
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


