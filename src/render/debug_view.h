#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace mr {

enum class DebugView : std::uint8_t {
    None = 0,
    Aabb = 1,
    Frustum = 2,
    Normals = 3,
    Material = 4,
    Ao = 5,
    // CLI-only M23 fog coverage view and M27 water shading view. The C ABI
    // still publishes 0..5 and refuses 6 and above, so neither value crosses
    // the library boundary.
    Fog = 6,
    Water = 7,
};

inline constexpr std::uint32_t kDebugBoxEdges = 12;
inline constexpr std::uint32_t kDebugBoxVertices = kDebugBoxEdges * 2;

// Corner bits: 0 = +x, 1 = +y, 2 = far plane. The order matches
// Frustum::worldCorners().
inline constexpr std::array<std::array<std::uint8_t, 2>, kDebugBoxEdges> kDebugBoxEdgeIndices = { {
    { 0, 1 }, { 1, 3 }, { 3, 2 }, { 2, 0 },
    { 4, 5 }, { 5, 7 }, { 7, 6 }, { 6, 4 },
    { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
} };

inline const char* debugViewName(DebugView view)
{
    switch (view) {
    case DebugView::Aabb:
        return "aabb";
    case DebugView::Frustum:
        return "frustum";
    case DebugView::Normals:
        return "normals";
    case DebugView::Material:
        return "material";
    case DebugView::Ao:
        return "ao";
    case DebugView::Fog:
        return "fog";
    case DebugView::Water:
        return "water";
    case DebugView::None:
        break;
    }
    return "none";
}

inline bool parseDebugView(std::string_view text, DebugView& view)
{
    std::array<char, 16> lower{};
    if (text.empty() || text.size() >= lower.size()) {
        return false;
    }
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text[index];
        if (character >= 'A' && character <= 'Z') {
            lower[index] = static_cast<char>(character - 'A' + 'a');
        } else {
            lower[index] = character;
        }
    }
    const std::string_view name(lower.data(), text.size());
    if (name == "none") {
        view = DebugView::None;
    } else if (name == "aabb") {
        view = DebugView::Aabb;
    } else if (name == "frustum") {
        view = DebugView::Frustum;
    } else if (name == "normals") {
        view = DebugView::Normals;
    } else if (name == "material") {
        view = DebugView::Material;
    } else if (name == "ao") {
        view = DebugView::Ao;
    } else if (name == "fog") {
        view = DebugView::Fog;
    } else if (name == "water") {
        view = DebugView::Water;
    } else {
        return false;
    }
    return true;
}

inline bool debugViewIsLines(DebugView view)
{
    return view == DebugView::Aabb || view == DebugView::Frustum;
}

inline bool debugShading(DebugView view)
{
    return view == DebugView::Normals || view == DebugView::Material ||
        view == DebugView::Ao || view == DebugView::Fog ||
        view == DebugView::Water;
}

// Encoded into SceneFramePS::debugParams.x and TonemapPSUniforms::debugView.
// Line views have no shading override, so they encode as zero. The ao view is
// only meaningful while --ssao is on: without the pass the fragment stage that
// would read the buffer is not the one bound, and main.cpp resets the view.
inline std::uint32_t debugShadingCode(DebugView view)
{
    switch (view) {
    case DebugView::Normals:
        return 1;
    case DebugView::Material:
        return 2;
    case DebugView::Ao:
        return 3;
    case DebugView::Fog:
        return 4;
    case DebugView::Water:
        return 5;
    default:
        break;
    }
    return 0;
}

}
