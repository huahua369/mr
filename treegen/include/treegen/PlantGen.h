#pragma once

// 植株系统（第一期：叶莲座构建器）——一比一还原 TreeGen.html 草本花卉生成器。
// 原版对应：Tf() 原语族（tube/bead/blade）、Pf() 叶莲座构建器（黄金角叶序）、
// _ie() 通用花构建器（goblet/fritillary/harebell/comfrey/forget 五分支）、
// W() 物种包装（seed=420000+id*193）。所有几何先在"株高分数"空间构建，
// 出口处统一乘以 recipe.height（与原版 Tf.r 的 t.height 乘法一致）。

#include <optional>
#include <string>
#include <vector>

#include "TreeGen.h"

namespace treegen {

// 花型，对应原版 Zt 的 form 字符串（_ie 五分支）
enum class PlantForm {
    Goblet,      // goblet —— 杯状（番红花）
    Comfrey,     // comfrey —— 卷聚伞花序（聚合草）
    Forget,      // forget —— 勿忘我（叶莲座走 Pf）
    Fritillary,  // fritillary —— 贝母（垂钟花被）
    Harebell,    // harebell —— 风铃草（垂吊铃铛）
};

// 物候变体，对应原版 variant/farmStage 字符串
enum class PlantVariant { Fresh, Dry, Buds, Faded, Peak, Sparse };

// 对应原版 Zt() 花卉配方（height/spread/leaf/tips/form/count/size/core/stems/
// bladeLength/bladeWidth/stature）+ 实体参数（seed/variation/density/lean/variant）
struct PlantRecipe {
    uint32_t seed = 716834;           // 原版 W() 公式 420000 + id*193
    std::string name = "Early Crocus";
    std::string latin = "Crocus tommasinianus";
    float height = 0.098f;            // m，整株乘数（原版实体 e.height）
    float spread = 0.85f;             // 株高分数
    Vec3 leaf{0.263f, 0.447f, 0.227f};  // 叶色 sRGB
    Vec3 tips{0.729f, 0.514f, 0.922f};  // 花色 sRGB
    PlantForm form = PlantForm::Goblet;
    int count = 6;                    // 花被/花瓣数
    float size = 0.245f;              // 花头尺寸（株高分数）
    Vec3 core{1.0f, 0.522f, 0.078f};    // 花心色 sRGB
    int stems = 6;                    // 花茎数
    float bladeLength = 0.67f;        // 基生叶长（株高分数）
    float bladeWidth = 0.015f;        // 基生叶宽（株高分数）
    float stature = 0.618f;           // 茎高比例
    float variation = 0.6f;           // 颜色/尺寸随机变化
    float density = 1.0f;             // 茎密度倍率
    float lean = 0.0f;                // 整株倾斜
    PlantVariant variant = PlantVariant::Fresh;
};

struct PlantModel {
    PlantRecipe recipe;
    Mesh wood;      // 茎管（uIsLeaf=0，无叶颤，仅摆动）
    Mesh foliage;   // 叶片/花瓣/果实（uIsLeaf=1，叶颤 + 摆动）
    Bounds bounds;  // 世界包围盒（米）
    size_t leafCount = 0;    // 基生叶（莲座叶）数
    size_t flowerCount = 0;  // 花头数
    size_t triangleCount() const noexcept { return wood.triangleCount() + foliage.triangleCount(); }
};

std::vector<std::string> plantPresetNames();
PlantRecipe plantPreset(const std::string& name);
PlantModel generatePlant(const PlantRecipe& recipe);

} // namespace treegen
