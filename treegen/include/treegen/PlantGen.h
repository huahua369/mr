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

// 花型，对应原版 Zt 的 form 字符串
enum class PlantForm {
    Goblet,      // goblet —— 杯状（番红花）
    Comfrey,     // comfrey —— 卷聚伞花序（聚合草）
    Forget,      // forget —— 勿忘我（叶莲座走 Pf）
    Fritillary,  // fritillary —— 贝母（垂钟花被）
    Harebell,    // harebell —— 风铃草（垂吊铃铛）
    // kie 家族（原版 Tie 表：豆科野豌豆/唇形/毛蕊花/川续断）
    Vetch,       // vetch —— 野豌豆（蝶形花）
    GroundIvy,   // groundIvy —— 连钱草
    DeadNettle,  // deadNettle —— 野芝麻（轮生唇形花）
    Mullein,     // mullein —— 毛蕊花（密穗）
    Teasel,      // teasel —— 川续断（卵圆刺头）
    // jie 家族（原版 Aie 表）与 Yie 家族（原版 Jie 表）
    Lip,         // lip —— 唇形二唇花（牛至）
    Raceme,      // raceme —— 总状花序（蒜芥）
    Umbel,       // umbel —— 伞形花序（伞形科）
    Bract,       // bract —— 苞片大花瓣（星形花）
    // Wie 家族（原版 Uie 表：水生植物）
    Pennywort,   // pennywort —— 沼泽金钱草（浮水圆叶垫）
    Natans,      // natans —— 浮叶眼子菜
    Milfoil,     // milfoil —— 穗状狐尾藻（轮生羽叶）
    Starwort,    // starwort —— 水马齿（线形沉水叶）
    Crispus,     // crispus —— 卷曲眼子菜
    FringeLily,  // fringeLily —— 花蔺（有斑点睡莲垫）
    Nuphar,      // nuphar —— 萍蓬草（大睡莲垫+杯状花）
    Frogbit,     // frogbit —— 水鳖（漂浮小株群）
};

// 家族 draw 函数（原版每张物种表 .map(draw:...) 绑定的构建器）
enum class PlantFamily {
    Generic,     // _ie —— 通用花构建器
    Stem,        // kie —— 直立茎家族（kie+Die/Eie/Oie/lp）
    LipUmbel,    // jie —— 唇形/总状/伞形茎家族
    Apiaceae,    // Yie —— 伞形科大伞序家族
    Water,       // Wie —— 水生植物家族
};

// 物候变体，对应原版 variant/farmStage 字符串
enum class PlantVariant { Fresh, Dry, Buds, Faded, Peak, Sparse, Young, Ripe, Windswept };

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
    PlantFamily family = PlantFamily::Generic;  // 所属家族 draw 构建器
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
