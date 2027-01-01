// 由上游 treegen-native 源码静态分析生成并经 C API 参数扰动探针验证。
// 上游 plant.cpp::grow() 按 asset/plantKind 分派到四条路径，各路径只读取 Recipe 的部分字段：
//   trees/  -> growTree（tree / shrub）
//   plants/ -> growPatch（flower / fern / crop / grass）
//   nature/ -> growNature（asset=nature，含浆果/真菌/仙人掌/枯落物等）
//   rocks/  -> growRock（asset=rock）
// 未出现在对应路径白名单中的配方键即使可写也不会影响输出。
// 例外：nature 路径的 fruit / bloom 来自本仓库 fork（huahua369/treegen-native）的游戏阶段参数。
// 例外：soil / terrain / water / sun / fertility / lightAngle 来自本仓库 fork 的立地环境模块
//（src/environment.cpp，在 grow() 分发前统一施加，tree 与 patch 路径均消费，nature / rock 不消费）。
#pragma once
#include <algorithm>
#include <iterator>
#include <string_view>

namespace treegen {
enum class NativePath { Tree, Patch, Nature, Rock };

inline NativePath nativePathOf(std::string_view kind) {
    if (kind == "rock") return NativePath::Rock;
    if (kind == "nature") return NativePath::Nature;
    if (kind == "flower" || kind == "fern" || kind == "crop" || kind == "grass") return NativePath::Patch;
    return NativePath::Tree;
}

inline bool nativePathAllows(NativePath path, std::string_view key) {
    if (key == "asset" || key == "detail" || key == "prairieMesh") return true;
    switch (path) {
        case NativePath::Tree: {
            static constexpr std::string_view kKeys[] = {
                "apex", "arrangement", "asymmetry", "autumn", "autumnColour", "bark", "barkResolution", "barkScale",
                "barkSource", "barkTransition", "barkType", "basalNotch", "bend", "branches", "coastalExposure", "curveRes",
                "density", "droop", "flare", "forks", "grain", "grainLean", "grooveDepth", "grooveScale",
                "habit", "height", "heightMode", "irregularity", "leaf", "leafAge", "leafBend", "leafCup",
                "leafCurl", "leafFingers", "leafFold", "leafForm", "leafLobes", "leafPairs", "leafRibs", "leafRoughness",
                "leafSize", "leafSource", "leafSpacing", "leafTeeth", "leafTwist", "leafWidth", "lean", "lichen",
                "lift", "lobeDepth", "margin", "needleBundle", "needleRise", "organ", "organColour", "organDensity",
                "organSize", "peelAmount", "peelLift", "pinnae", "planes", "radius", "resolution", "ridges",
                "ringRes", "roughness", "scaleRows", "scars",                 "seed", "shape", "fertility", "lightAngle", "soil", "terrain", "sun", "water", "splitTip", "spots",
                "spread", "start", "surfaceRoots", "taper", "terminalLeaf", "tipRadius", "tips", "toothDepth",
                "trunkNoise", "trunkNoiseScale", "trunkSmooth", "twigSmooth", "twist", "variant", "variation", "veinWidth",
                "veins", "venation", "weathering", "whorlSize", "width", "windAngle", "youngBark",
            };
            return std::ranges::find(kKeys, key) != std::end(kKeys);
        }
        case NativePath::Patch: {
            static constexpr std::string_view kKeys[] = {
                "arching", "density", "fertility", "frondArch", "frondWidth", "height", "leaf", "leafRoughness", "lean",
                "lightAngle", "planes", "resolution", "roughness", "seed", "soil", "spots", "spread", "sun", "terrain",
                "tips", "unfurl", "variant", "variation", "veins", "water", "width",
            };
            return std::ranges::find(kKeys, key) != std::end(kKeys);
        }
        case NativePath::Nature: {
            static constexpr std::string_view kKeys[] = {
                "bladeCount", "bladeScale", "bloom", "branchCount", "fruit", "height", "leaf", "lean",
                "resolution", "roughness", "seed", "spread", "stemCount", "stemThickness", "subBranches", "tips",
                "variant", "variation", "veins",
            };
            return std::ranges::find(kKeys, key) != std::end(kKeys);
        }
        case NativePath::Rock: {
            static constexpr std::string_view kKeys[] = {
                "depth", "fractures", "grain", "height", "layers", "lichen", "matrix", "mineral",
                "pattern", "pores", "relief", "resolution", "roughness", "roundness", "seed", "variant",
                "width",
            };
            return std::ranges::find(kKeys, key) != std::end(kKeys);
        }
    }
    return false;
}

}  // namespace treegen
