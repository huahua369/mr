// sample/editor/scene_document.cpp — v1.1 场景序列化（实现见头文件）

#include "scene_document.h"

#include "inspector_bridge.h"   // readEditableTransform / materializeEntityTransform
#include "outliner_bridge.h"

#include "core/log.h"
#include "gpu/ledger.h"

#include <vgui/editor/command_stack.h>
#include <vgui/editor/console_view.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/outliner_view.h>

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <limits>
#include <cmath>
#include <fstream>
#include <map>
#include <unordered_map>
#include <vector>

namespace {

namespace kit = vgui_editor_kit;
using json = nlohmann::json;

constexpr int kSnapshotVersion = 1;

std::uint64_t nodeIdOf(std::uint64_t id)
{
    return id != 0 ? std::size_t(id - 1) : ~std::size_t(0);
}

json trsToJson(const mr::EntityTransform& t)
{
    return json{{"t", {t.translation.x, t.translation.y, t.translation.z}},
        {"r", {t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w}},
        {"s", {t.scale.x, t.scale.y, t.scale.z}}};
}

bool trsFromJson(const json& j, mr::EntityTransform& out)
{
    if (!j.contains("t") || !j.contains("r") || !j.contains("s"))
        return false;
    const auto& t = j["t"];
    const auto& r = j["r"];
    const auto& s = j["s"];
    if (!t.is_array() || t.size() != 3 || !r.is_array() || r.size() != 4
        || !s.is_array() || s.size() != 3)
        return false;
    out.translation = glm::vec3(t[0], t[1], t[2]);
    out.rotation = glm::normalize(glm::quat(float(r[3]), float(r[0]), float(r[1]),
        float(r[2])));
    out.scale = glm::vec3(s[0], s[1], s[2]);
    out.hasMatrix = false;
    return true;
}

// 材质因子：与 capi.cpp 的 MrMaterialParams 同字段集（19 组），逐字段 JSON。
json finiteOrEmpty(float v)
{
    // JSON 没有 infinity——非有限值（attenuation_distance 的规格默认等）
    // 序列化为 null，apply 侧按字段语义还原。
    return std::isfinite(v) ? json(v) : json();
}

void materialToJson(const mr::asset::Material& m, json& out)
{
    out["base_color"] = {m.baseColorFactor.x, m.baseColorFactor.y,
        m.baseColorFactor.z, m.baseColorFactor.w};
    out["emissive"] = {m.emissiveFactor.x, m.emissiveFactor.y, m.emissiveFactor.z};
    out["emissive_strength"] = finiteOrEmpty(m.emissiveStrength);
    out["metallic"] = finiteOrEmpty(m.metallicFactor);
    out["roughness"] = finiteOrEmpty(m.roughnessFactor);
    out["alpha_cutoff"] = finiteOrEmpty(m.alphaCutoff);
    out["normal_scale"] = finiteOrEmpty(m.normalScale);
    out["occlusion_strength"] = finiteOrEmpty(m.occlusionStrength);
    out["ior"] = finiteOrEmpty(m.ior);
    out["specular"] = finiteOrEmpty(m.specularFactor);
    out["specular_color"] = {m.specularColorFactor.x, m.specularColorFactor.y,
        m.specularColorFactor.z};
    out["clearcoat"] = finiteOrEmpty(m.clearcoatFactor);
    out["clearcoat_roughness"] = finiteOrEmpty(m.clearcoatRoughnessFactor);
    out["clearcoat_normal_scale"] = finiteOrEmpty(m.clearcoatNormalScale);
    out["sheen_color"] = {m.sheenColorFactor.x, m.sheenColorFactor.y,
        m.sheenColorFactor.z};
    out["sheen_roughness"] = finiteOrEmpty(m.sheenRoughnessFactor);
    out["anisotropy"] = finiteOrEmpty(m.anisotropyStrength);
    out["anisotropy_rotation"] = finiteOrEmpty(m.anisotropyRotation);
    out["iridescence"] = finiteOrEmpty(m.iridescenceFactor);
    out["iridescence_ior"] = finiteOrEmpty(m.iridescenceIor);
    out["iridescence_thickness_min"] = finiteOrEmpty(m.iridescenceThicknessMinimum);
    out["iridescence_thickness_max"] = finiteOrEmpty(m.iridescenceThicknessMaximum);
    out["transmission"] = finiteOrEmpty(m.transmissionFactor);
    out["thickness"] = finiteOrEmpty(m.thicknessFactor);
    out["attenuation_distance"] = finiteOrEmpty(m.attenuationDistance);
    out["attenuation_color"] = {m.attenuationColor.x, m.attenuationColor.y,
        m.attenuationColor.z};
    out["diffuse_transmission"] = finiteOrEmpty(m.diffuseTransmissionFactor);
    out["diffuse_transmission_color"] = {m.diffuseTransmissionColorFactor.x,
        m.diffuseTransmissionColorFactor.y, m.diffuseTransmissionColorFactor.z};
    out["dispersion"] = finiteOrEmpty(m.dispersion);
}

// 逐字段写回（apply 侧只对差异字段调用）。返回是否找到该字段。
bool writeMaterialField(mr::asset::Material& m, const std::string& field,
    const json& value)
{
    if (field == "base_color")
        m.baseColorFactor = glm::vec4(value[0], value[1], value[2], value[3]);
    else if (field == "emissive")
        m.emissiveFactor = glm::vec3(value[0], value[1], value[2]);
    else if (field == "emissive_strength")
        m.emissiveStrength = value;
    else if (field == "metallic")
        m.metallicFactor = value;
    else if (field == "roughness")
        m.roughnessFactor = value;
    else if (field == "alpha_cutoff")
        m.alphaCutoff = value;
    else if (field == "normal_scale")
        m.normalScale = value;
    else if (field == "occlusion_strength")
        m.occlusionStrength = value;
    else if (field == "ior")
        m.ior = value;
    else if (field == "specular")
        m.specularFactor = value;
    else if (field == "specular_color")
        m.specularColorFactor = glm::vec3(value[0], value[1], value[2]);
    else if (field == "clearcoat")
        m.clearcoatFactor = value;
    else if (field == "clearcoat_roughness")
        m.clearcoatRoughnessFactor = value;
    else if (field == "clearcoat_normal_scale")
        m.clearcoatNormalScale = value;
    else if (field == "sheen_color")
        m.sheenColorFactor = glm::vec3(value[0], value[1], value[2]);
    else if (field == "sheen_roughness")
        m.sheenRoughnessFactor = value;
    else if (field == "anisotropy")
        m.anisotropyStrength = value;
    else if (field == "anisotropy_rotation")
        m.anisotropyRotation = value;
    else if (field == "iridescence")
        m.iridescenceFactor = value;
    else if (field == "iridescence_ior")
        m.iridescenceIor = value;
    else if (field == "iridescence_thickness_min")
        m.iridescenceThicknessMinimum = value;
    else if (field == "iridescence_thickness_max")
        m.iridescenceThicknessMaximum = value;
    else if (field == "transmission")
        m.transmissionFactor = value;
    else if (field == "thickness")
        m.thicknessFactor = value;
    else if (field == "attenuation_distance")
        m.attenuationDistance = value.is_null()
            ? std::numeric_limits<float>::infinity() : float(value);
    else if (field == "attenuation_color")
        m.attenuationColor = glm::vec3(value[0], value[1], value[2]);
    else if (field == "diffuse_transmission")
        m.diffuseTransmissionFactor = value;
    else if (field == "diffuse_transmission_color")
        m.diffuseTransmissionColorFactor = glm::vec3(value[0], value[1], value[2]);
    else if (field == "dispersion")
        m.dispersion = value;
    else if (value.is_null())
        return true; // 上面各标量字段的 null = 无需还原（finite 值不受影响）
    else
        return false;
    return true;
}

} // namespace

// -------------------------------------------------------------------------

scene_document::scene_document(mr::Renderer& renderer, kit::editor_shell& shell,
    kit::editor_context& context, outliner_bridge& outliner, vgui_context* ui)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , outliner_(outliner)
    , ui_(ui)
{
}

void scene_document::report(const std::string& message, bool error) const
{
    vgui_toast_options options;
    vgui_toast_options_default(&options);
    options.level = error ? VGUI_TOAST_ERROR : VGUI_TOAST_INFO;
    options.duration = 3.5f;
    vgui_toast_show(ui_, message.c_str(), &options);
    shell_.set_status("scene: " + message);
    shell_.console().append(
        error ? kit::console_view::level::warning : kit::console_view::level::info,
        message, "scene");
    if (error)
        mr::logWarn("scene: %s", message.c_str());
    else
        mr::logInfo("scene: %s", message.c_str());
}

// ---- Save ---------------------------------------------------------------

bool scene_document::save(const std::string& path)
{
    if (renderer_.worldGeneration() == 0)
    {
        report("save refused: no scene loaded", true);
        return false;
    }
    const mr::asset::Scene& scene = renderer_.scene();

    json doc;
    doc["version"] = kSnapshotVersion;
    // 源列表：多源世界用已提交的源表；单源世界（sources 为空）用当前装载路径。
    json sources = json::array();
    if (scene.sources.empty())
        sources.push_back(defaultSource_);
    else
        for (const mr::asset::SceneSource& source : scene.sources)
            sources.push_back(source.path);
    doc["sources"] = sources;

    json nodes = json::array();
    for (std::size_t i = 0; i < scene.nodes.size(); ++i)
    {
        const mr::asset::SceneNode& node = scene.nodes[i];
        json entry;
        entry["i"] = i;
        entry["p"] = node.parent;
        entry["on"] = node.inScene;
        if (node.inScene)
        {
            mr::EntityTransform trs;
            readEditableTransform(renderer_, i, trs);
            entry["trs"] = trsToJson(trs);
            entry["v"] = node.visible;
            entry["n"] = outliner_.displayOverride(i + 1);
            entry["k"] = outliner_.isLocked(i + 1);
        }
        nodes.push_back(std::move(entry));
    }
    doc["nodes"] = std::move(nodes);

    json materials = json::array();
    for (std::size_t i = 0; i < scene.materials.size(); ++i)
    {
        json entry;
        entry["i"] = i;
        materialToJson(scene.materials[i], entry);
        materials.push_back(std::move(entry));
    }
    doc["materials"] = std::move(materials);

    json lights = json::array();
    for (std::size_t i = 0; i < scene.lights.size(); ++i)
    {
        const mr::asset::PunctualLight& light = scene.lights[i];
        json entry;
        entry["i"] = i;
        entry["color"] = {light.color.x, light.color.y, light.color.z};
        entry["intensity"] = light.intensity;
        entry["range"] = light.range;
        entry["inner"] = light.innerConeCos;
        entry["outer"] = light.outerConeCos;
        lights.push_back(std::move(entry));
    }
    doc["lights"] = std::move(lights);

    json slots = json::array();
    for (std::size_t i = 0; i < renderer_.entityClipSlotCount(); ++i)
    {
        mr::Renderer::AnimationSlot slot;
        if (!renderer_.entitySlotAt(i, slot))
            continue;
        json entry;
        entry["node"] = slot.node;
        entry["clip"] = slot.clip;
        entry["time"] = slot.time;
        entry["speed"] = slot.speed;
        entry["paused"] = slot.paused;
        entry["loop"] = slot.loop;
        slots.push_back(std::move(entry));
    }
    doc["slots"] = std::move(slots);

    std::ofstream file(path, std::ios::binary);
    if (!file)
    {
        report("save failed: cannot open " + path, true);
        return false;
    }
    file << doc.dump(2);
    if (!file.good())
    {
        report("save failed: write error on " + path, true);
        return false;
    }
    report("saved snapshot " + path + " (" + std::to_string(scene.nodes.size())
        + " nodes, " + std::to_string(scene.materials.size())
        + " materials, " + std::to_string(scene.lights.size()) + " lights)", false);
    return true;
}

// ---- Open + pending-apply ----------------------------------------------

bool scene_document::open(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        report("open failed: cannot open " + path, true);
        return false;
    }
    json doc;
    try
    {
        file >> doc;
    }
    catch (const std::exception& e)
    {
        report("open failed: bad JSON (" + std::string(e.what()) + ")", true);
        return false;
    }
    if (!doc.contains("version") || !doc["version"].is_number()
        || doc["version"].get<int>() != kSnapshotVersion
        || !doc.contains("sources") || !doc["sources"].is_array())
    {
        report("open failed: not a version-" + std::to_string(kSnapshotVersion)
            + " scene snapshot", true);
        return false;
    }
    std::vector<std::string> sources;
    for (const auto& source : doc["sources"])
        if (source.is_string())
            sources.push_back(source.get<std::string>());
    if (sources.empty())
    {
        report("open failed: snapshot names no sources", true);
        return false;
    }

    pendingJson_ = doc.dump();
    if (!renderer_.requestModelLoad(sources, 0))
    {
        report("open failed: reload request refused", true);
        pendingJson_.clear();
        return false;
    }
    pendingApply_ = true;
    requestGeneration_ = renderer_.worldGeneration();
    report("open: reloading " + std::to_string(sources.size())
        + " source(s) from snapshot " + path, false);
    return true;
}

void scene_document::applyPending()
{
    try
    {
        applyPendingInner();
    }
    catch (const std::exception& e)
    {
        report(std::string("apply threw: ") + e.what(), true);
    }
    catch (...)
    {
        report("apply threw an unknown exception", true);
    }
}

void scene_document::applyPendingInner()
{
    const json doc = json::parse(pendingJson_, nullptr, false);
    pendingJson_.clear();
    if (doc.is_discarded() || !doc.contains("nodes"))
    {
        report("apply failed: snapshot unparsable", true);
        return;
    }
    const json& snapshotNodes = doc["nodes"];

    // 形状校验：同源同序的重装载给出同样的基线表；运行期追加节点
    //（index >= 当前表大小）按快照重 add 后总数应回到快照口径。
    std::size_t additions = 0;
    for (const json& entry : snapshotNodes)
        if (entry["i"].get<std::size_t>() >= renderer_.entityCount())
            ++additions;
    const std::size_t expected = snapshotNodes.size() - additions;
    if (renderer_.entityCount() != expected)
    {
        report("apply refused: source files changed (table " 
            + std::to_string(renderer_.entityCount()) + " vs snapshot base "
            + std::to_string(expected) + ")", true);
        return;
    }
    std::size_t inScene = 0;
    for (const mr::asset::SceneNode& node : renderer_.scene().nodes)
        inScene += node.inScene ? 1 : 0;
    // 快照的 in-scene 计数只算基线槽（i < 当前表大小）——追加节点在重装载
    // 落地时还不存在，由 apply 阶段 B 重建。
    std::size_t snapshotInScene = 0;
    for (const json& entry : snapshotNodes)
        if (entry["i"].get<std::size_t>() < renderer_.entityCount()
            && entry["on"].get<bool>())
            ++snapshotInScene;
    if (inScene != snapshotInScene)
    {
        report("apply refused: source files changed (in-scene "
            + std::to_string(inScene) + " vs snapshot "
            + std::to_string(snapshotInScene) + ")", true);
        return;
    }

    // A：墓碑移除——快照 on=false 且父在快照里 on=true（或无父）的顶层根。
    std::vector<std::uint64_t> removedRoots;
    std::unordered_map<std::uint64_t, bool> snapshotOn;
    for (const json& entry : snapshotNodes)
        snapshotOn[entry["i"].get<std::uint64_t>()] = entry["on"].get<bool>();
    for (const json& entry : snapshotNodes)
    {
        if (entry["on"].get<bool>())
            continue;
        const std::uint64_t index = entry["i"].get<std::uint64_t>();
        const std::uint64_t parent = entry["p"].get<int>() >= 0
            ? std::uint64_t(entry["p"].get<int>()) + 1 : 0;
        const bool parentAlive = parent == 0
            || (snapshotOn.count(parent) && snapshotOn[parent]);
        if (!parentAlive)
            removedRoots.push_back(index);
    }
    std::string error;
    for (std::uint64_t root : removedRoots)
        if (!renderer_.removeEntityNode(std::size_t(root - 1), error))
            report("apply: remove node " + std::to_string(root - 1)
                + " failed: " + error, true);

    // B：运行期追加（index >= 当前表大小），index 序重 add + 父映射。
    std::unordered_map<std::uint64_t, std::uint64_t> remap;
    for (const json& entry : snapshotNodes)
    {
        const std::uint64_t index = entry["i"].get<std::uint64_t>();
        if (index < renderer_.entityCount() || !entry["on"].get<bool>())
            continue;
        std::uint64_t parent = entry["p"].get<int>() >= 0
            ? std::uint64_t(entry["p"].get<int>()) + 1 : 0;
        if (parent != 0)
        {
            const auto found = remap.find(parent);
            parent = found != remap.end() ? found->second : parent;
        }
        std::uint32_t created = 0;
        if (!renderer_.addEntityNode(parent != 0 ? int(parent - 1) : -1, created,
                error))
        {
            report("apply: re-add node " + std::to_string(index)
                + " failed: " + error, true);
            continue;
        }
        remap[index] = std::uint64_t(created) + 1;
    }

    // C：基线 reparent 差分（快照父 != 现父；追加节点的父经映射解析）。
    for (const json& entry : snapshotNodes)
    {
        const std::uint64_t index = entry["i"].get<std::uint64_t>();
        if (index >= renderer_.entityCount() || !entry["on"].get<bool>())
            continue;
        std::uint64_t snapParent = entry["p"].get<int>() >= 0
            ? std::uint64_t(entry["p"].get<int>()) + 1 : 0;
        if (snapParent != 0)
        {
            const auto found = remap.find(snapParent);
            if (found != remap.end())
                snapParent = found->second;
        }
        const int currentParent = renderer_.scene().nodes[index].parent;
        const int wanted = snapParent != 0 ? int(snapParent - 1) : -1;
        if (currentParent != wanted)
        {
            if (!renderer_.reparentEntityNode(index, wanted, error))
                report("apply: reparent node " + std::to_string(index)
                    + " failed: " + error, true);
        }
    }

    // D：TRS / 可见性差分（追加节点先补 TRS/可见性，再统一走 diff）。
    for (const json& entry : snapshotNodes)
    {
        if (!entry["on"].get<bool>())
            continue;
        const std::uint64_t index = entry["i"].get<std::uint64_t>();
        if (index >= renderer_.entityCount())
            continue; // re-add 失败的追加节点：无槽可写
        const bool added = remap.count(index) != 0;
        mr::EntityTransform snapTrs;
        if (!trsFromJson(entry["trs"], snapTrs))
        {
            report("apply: node " + std::to_string(index) + " has a bad TRS", true);
            continue;
        }
        mr::EntityTransform current;
        const bool readable = readEditableTransform(renderer_, index, current);
        const bool trsDiffers = !readable
            || !glm::all(glm::epsilonEqual(current.translation, snapTrs.translation,
                1e-6f))
            || std::fabs(current.rotation.x - snapTrs.rotation.x) > 1e-6f
            || std::fabs(current.rotation.y - snapTrs.rotation.y) > 1e-6f
            || std::fabs(current.rotation.z - snapTrs.rotation.z) > 1e-6f
            || std::fabs(current.rotation.w - snapTrs.rotation.w) > 1e-6f
            || !glm::all(glm::epsilonEqual(current.scale, snapTrs.scale, 1e-6f));
        if (added || trsDiffers)
        {
            materializeEntityTransform(renderer_, index);
            if (!renderer_.setEntityTransform(index, snapTrs))
                report("apply: set transform on node " + std::to_string(index)
                    + " refused", true);
        }
        const bool snapVisible = entry["v"].get<bool>();
        if (added || renderer_.scene().nodes[index].visible != snapVisible)
        {
            renderer_.setEntityVisible(index, snapVisible);
            shell_.scene().set_object_visibility(index + 1, snapVisible);
        }
        // E：显示名 / 锁。
        const std::string name = entry["n"].get<std::string>();
        if (!name.empty() && name != outliner_.displayOverride(index + 1))
            outliner_.setDisplayName(index + 1, name);
        else if (name.empty() && !outliner_.displayOverride(index + 1).empty())
            outliner_.clearDisplayName(index + 1);
        const bool locked = entry["k"].get<bool>();
        if (locked != outliner_.isLocked(index + 1))
            outliner_.restoreLock(index + 1, locked);
    }

    // F：材质 / 灯差分。
    if (doc.contains("materials"))
        for (const json& entry : doc["materials"])
        {
            const std::size_t index = entry["i"].get<std::size_t>();
            mr::asset::Material* m = renderer_.materialForWrite(index);
            if (!m)
                continue;
            for (auto it = entry.begin(); it != entry.end(); ++it)
            {
                if (it.key() == "i")
                    continue;
                json currentJson;
                materialToJson(*m, currentJson);
                const bool bothEmpty = (currentJson[it.key()].is_null()
                    && it.value().is_null());
                if (bothEmpty || currentJson[it.key()] == it.value())
                    continue;
                writeMaterialField(*m, it.key(), it.value());
            }
        }
    if (doc.contains("lights"))
        for (const json& entry : doc["lights"])
        {
            const std::size_t index = entry["i"].get<std::size_t>();
            if (index >= renderer_.scene().lights.size())
                continue;
            const mr::asset::PunctualLight& light = renderer_.scene().lights[index];
            mr::LightValues values;
            values.color = light.color;
            values.intensity = light.intensity;
            values.range = light.range;
            values.innerConeCos = light.innerConeCos;
            values.outerConeCos = light.outerConeCos;
            bool differs = false;
            if (entry["color"][0] != values.color.x
                || entry["color"][1] != values.color.y
                || entry["color"][2] != values.color.z)
            {
                values.color = glm::vec3(entry["color"][0], entry["color"][1],
                    entry["color"][2]);
                differs = true;
            }
            if (float(entry["intensity"]) != values.intensity)
            {
                values.intensity = entry["intensity"];
                differs = true;
            }
            if (float(entry["range"]) != values.range)
            {
                values.range = entry["range"];
                differs = true;
            }
            if (float(entry["inner"]) != values.innerConeCos)
            {
                values.innerConeCos = entry["inner"];
                differs = true;
            }
            if (float(entry["outer"]) != values.outerConeCos)
            {
                values.outerConeCos = entry["outer"];
                differs = true;
            }
            if (differs && !renderer_.setLightParams(index, values))
                report("apply: light " + std::to_string(index) + " write refused",
                    true);
        }

    // 结构改完先重建 outliner 投影（restoreLock/可见性行 UI 打的是最新投影），
    // 再经 mutation 钩子同步 Inspector。
    outliner_.refreshAfterStructureChange();
    // G：逐实体 clip 绑定恢复（槽节点 = 快照 index，形状校验后稳定）。
    if (doc.contains("slots"))
        for (const json& entry : doc["slots"])
        {
            const std::size_t node = entry["node"].get<std::size_t>();
            const std::size_t clip = entry["clip"].get<std::size_t>();
            if (node >= renderer_.entityCount()
                || clip >= renderer_.scene().animations.size())
                continue;
            if (!renderer_.bindEntityClip(node, clip))
                continue;
            float speed = entry["speed"].get<float>();
            bool paused = entry["paused"].get<bool>();
            bool loop = entry["loop"].get<bool>();
            renderer_.setEntityClipPlayback(node, speed, paused, loop);
            renderer_.seekEntityClip(node, entry["time"].get<float>());
        }

    context_.commands().clear(); // world 变更语义：撤销不跨 Save/Open
    if (refreshHook_)
        refreshHook_();
    mr::logInfo("scene: snapshot applied (%d node(s), %d addition(s)) | ledger %d live",
        int(snapshotNodes.size()), int(additions),
        mr::gpu::liveResourceCount(nullptr));
}

void scene_document::tick(bool selftestSerialize)
{
    selftestPending_ = selftestPending_ || selftestSerialize;

    if (pendingApply_ && !renderer_.worldRequestPending())
    {
        pendingApply_ = false;
        if (renderer_.worldGeneration() != requestGeneration_)
            applyPending();
        else
            report("snapshot reload failed or was discarded", true);
    }

    if (selftestPending_ && !selftestDone_ && renderer_.worldGeneration() != 0)
        runSelftest();
}

// ---- --selftest-serialize ----------------------------------------------

void scene_document::runSelftest()
{
    switch (selftestStep_)
    {
    case 0:
    {
        selftestBaseGen_ = renderer_.worldGeneration();
        // 编辑组合：追加节点（改名 + 锁 + TRS + 隐藏 + 挂到 node 1 下）、
        // 基线节点 TRS 差分、隐藏基线节点、材质因子改写。
        std::uint32_t created = 0;
        std::string error;
        if (!renderer_.addEntityNode(-1, created, error))
        {
            mr::logInfo("selftest serialize: add failed: %s", error.c_str());
            selftestDone_ = true;
            return;
        }
        selftestAddedId_ = std::uint64_t(created) + 1;
        outliner_.setDisplayName(selftestAddedId_, "Serialized");
        outliner_.restoreLock(selftestAddedId_, true);
        mr::EntityTransform trs;
        trs.translation = glm::vec3(1.0f, 2.0f, 3.0f);
        renderer_.setEntityTransform(std::size_t(created), trs);
        renderer_.reparentEntityNode(std::size_t(created), 1, error);
        renderer_.setEntityVisible(std::size_t(created), false);
        if (renderer_.entityCount() > 2)
        {
            mr::EntityTransform base;
            if (readEditableTransform(renderer_, 2, base))
            {
                base.translation.x += 0.5f;
                materializeEntityTransform(renderer_, 2);
                renderer_.setEntityTransform(2, base);
            }
        }
        if (renderer_.entityCount() > 5)
            renderer_.setEntityVisible(5, false);
        if (mr::asset::Material* m = renderer_.materialForWrite(0))
        {
            selftestMetallic_ = m->metallicFactor;
            m->metallicFactor = 0.42f;
        }
        selftestPathInUse_ = selftestPath_;
        const bool saved = save(selftestPathInUse_);
        mr::logInfo("selftest serialize: edits applied + saved=%d (%s)", int(saved),
            selftestPathInUse_.c_str());
        // file.new 同语义：重装载当前模型，回到装载默认。
        renderer_.requestModelLoad(defaultSource_, 0);
        selftestStep_ = 1;
        break;
    }
    case 1:
        if (renderer_.worldRequestPending()
            || renderer_.worldGeneration() == selftestBaseGen_)
            return; // 等重装载落地
        mr::logInfo("selftest serialize: reloaded to defaults (generation %llu, count %d)",
            (unsigned long long)renderer_.worldGeneration(),
            int(renderer_.entityCount()));
        if (!open(selftestPathInUse_))
        {
            selftestDone_ = true;
            return;
        }
        selftestStep_ = 2;
        break;
    case 2:
        if (pendingApply_ || renderer_.worldRequestPending())
            return; // 等快照应用
        {
            const std::size_t added = std::size_t(selftestAddedId_ - 1);
            const int parent = renderer_.scene().nodes[added].parent;
            mr::EntityTransform trs;
            const bool readable = readEditableTransform(renderer_, added, trs);
            mr::asset::Material* m = renderer_.materialForWrite(0);
            mr::logInfo("selftest serialize: restored added node %d parent=%d (expected 1) trs=[%.2f %.2f %.2f] (expected 1 2 3) visible=%d (expected 0)",
                int(added), parent,
                double(trs.translation.x), double(trs.translation.y),
                double(trs.translation.z),
                int(renderer_.scene().nodes[added].visible));
            mr::logInfo("selftest serialize: name='%s' locked=%d (expected Serialized/1) metallic=%.3f (expected 0.420) node5visible=%d (expected 0) | ledger %d live",
                outliner_.displayOverride(selftestAddedId_).c_str(),
                int(outliner_.isLocked(selftestAddedId_)),
                m ? double(m->metallicFactor) : -1.0,
                renderer_.entityCount() > 5
                    ? int(renderer_.scene().nodes[5].visible) : -1,
                mr::gpu::liveResourceCount(nullptr));
            const bool ok = readable && parent == 1
                && std::fabs(trs.translation.x - 1.0f) < 1e-4f
                && std::fabs(trs.translation.y - 2.0f) < 1e-4f
                && std::fabs(trs.translation.z - 3.0f) < 1e-4f
                && !renderer_.scene().nodes[added].visible
                && outliner_.displayOverride(selftestAddedId_) == "Serialized"
                && outliner_.isLocked(selftestAddedId_)
                && m && std::fabs(m->metallicFactor - 0.42f) < 1e-6f
                && (renderer_.entityCount() <= 5
                    || !renderer_.scene().nodes[5].visible);
            mr::logInfo("selftest serialize: %s", ok ? "ALL RESTORED" : "MISMATCH");
        }
        selftestDone_ = true;
        break;
    }
}
