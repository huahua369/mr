// sample/editor/view_math.h — 编辑器视口相机数学（vgui 轨道相机 ↔ mr 渲染约定）
//
// mr 以 lookAtRH + perspectiveRH_ZO 渲染（src/render/renderer.cpp:11553），
// vgui 轨道相机的 state 是唯一事实源（E03 起每帧写回 mr::ViewportView）。
// 这里集中射线/投影两套换算，E03 拾取、E04 自测与 E05 gizmo 共用，避免
// 多份手写矩阵漂移。坐标均为 viewport content 局部（x 右、y 下）。
#pragma once

#include <vgui/editor/viewport_camera.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace view_math {

inline glm::vec3 toGlm(vgui_editor_kit::camera_vec3 v)
{
    return glm::vec3(v.x, v.y, v.z);
}

inline glm::mat4 editorView(const vgui_editor_kit::viewport_camera& camera)
{
    const vgui_editor_kit::camera_state state = camera.get_state();
    return glm::lookAtRH(toGlm(camera.position()), toGlm(state.target),
        glm::vec3(0.0f, 1.0f, 0.0f));
}

inline glm::mat4 editorProjection(
    const vgui_editor_kit::viewport_camera& camera, float width, float height)
{
    const vgui_editor_kit::camera_state state = camera.get_state();
    return glm::perspectiveRH_ZO(glm::radians(state.fov_deg),
        float(width) / float(height), state.near_plane, state.far_plane);
}

// content 局部坐标 → 世界射线（fov 为垂直视场角）。
inline bool screenRay(const vgui_editor_kit::viewport_camera& camera, float x,
    float y, float width, float height, glm::vec3* origin, glm::vec3* direction)
{
    if (width <= 0 || height <= 0 || !origin || !direction)
        return false;
    const vgui_editor_kit::camera_state state = camera.get_state();
    const float nx = (x / float(width)) * 2.0f - 1.0f;
    const float ny = 1.0f - (y / float(height)) * 2.0f;
    const float tanHalf = std::tan(glm::radians(state.fov_deg) * 0.5f);
    const float aspect = float(width) / float(height);
    *origin = toGlm(camera.position());
    *direction = glm::normalize(toGlm(camera.forward())
        + toGlm(camera.right()) * (nx * tanHalf * aspect)
        + toGlm(camera.up()) * (ny * tanHalf));
    return true;
}

// 世界点 → content 局部坐标；相机平面后方或结果非有限返回 false。
inline bool projectPoint(const vgui_editor_kit::viewport_camera& camera,
    float width, float height, const glm::vec3& world, float* sx, float* sy)
{
    if (width <= 0 || height <= 0 || !sx || !sy)
        return false;
    const glm::mat4 vp = editorProjection(camera, width, height)
        * editorView(camera);
    const glm::vec4 clip = vp * glm::vec4(world, 1.0f);
    if (clip.w <= 1e-4f)
        return false;
    *sx = ((clip.x / clip.w) * 0.5f + 0.5f) * width;
    *sy = (1.0f - ((clip.y / clip.w) * 0.5f + 0.5f)) * height;
    return std::isfinite(*sx) && std::isfinite(*sy);
}

// 世界 AABB（8 角）→ content 矩形 {minX, minY, maxX, maxY}。任一角在相机
// 平面后方即放弃（近似投影不可靠）。
inline bool projectAabb(const vgui_editor_kit::viewport_camera& camera,
    float width, float height, const glm::vec3& bmin, const glm::vec3& bmax,
    glm::vec4* out)
{
    if (width <= 0 || height <= 0 || !out)
        return false;
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (int i = 0; i < 8; ++i)
    {
        const glm::vec3 corner(i & 1 ? bmax.x : bmin.x,
            i & 2 ? bmax.y : bmin.y, i & 4 ? bmax.z : bmin.z);
        float sx = 0, sy = 0;
        if (!projectPoint(camera, width, height, corner, &sx, &sy))
            return false;
        minX = std::min(minX, sx);
        maxX = std::max(maxX, sx);
        minY = std::min(minY, sy);
        maxY = std::max(maxY, sy);
    }
    *out = glm::vec4(minX, minY, maxX, maxY);
    return true;
}

} // namespace view_math
