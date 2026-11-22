// sample/editor/inspector_bridge.cpp — E04 Inspector 与双向绑定（实现见头文件）

#include "inspector_bridge.h"

#include "outliner_bridge.h"

#include "core/log.h"

#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/outliner_view.h>
#include <vgui/editor/property_grid.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

namespace {

using vgui_editor_kit::property_desc;
using vgui_editor_kit::property_grid;
using vgui_editor_kit::property_type;
using vgui_editor_kit::vector_semantic;

// ---- 标量/向量格式化（kit 的 canonical 字符串约定）-----------------------

std::string formatFloat(double v)
{
    if (std::isnan(v))
        return "nan";
    if (std::isinf(v))
        return v > 0 ? "+inf" : "-inf";
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.5g", v);
    return buf;
}

std::string formatVecN(const float* v, int n)
{
    std::string out;
    for (int i = 0; i < n; ++i)
    {
        if (i)
            out += ", ";
        out += formatFloat(v[i]);
    }
    return out;
}

bool parseFloatN(const std::string& text, float* out, int n)
{
    std::size_t start = 0;
    for (int i = 0; i < n; ++i)
    {
        const std::size_t comma = text.find(',', start);
        const std::string part = text.substr(start,
            comma == std::string::npos ? std::string::npos : comma - start);
        try
        {
            out[i] = float(std::stod(part));
        }
        catch (...)
        {
            return false;
        }
        if (comma == std::string::npos)
            return i == n - 1; // 最后一个分量后面没有逗号
        start = comma + 1;
    }
    return true;
}

// 材质因子是线性空间；颜色选择器吃 sRGB 十六进制。双向换算保证所见即所渲。
float linearToSrgb(float c)
{
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? 12.92f * c
        : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

float srgbToLinear(float c)
{
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f
        : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

unsigned hexByte(float linear)
{
    return unsigned(std::lround(linearToSrgb(linear) * 255.0f)) & 0xFFu;
}

float byteLinear(unsigned byte)
{
    return srgbToLinear(float(byte) / 255.0f);
}

std::string formatColorRgb(const glm::vec3& linear)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X",
        hexByte(linear.r), hexByte(linear.g), hexByte(linear.b));
    return buf;
}

std::string formatColorRgba(const glm::vec4& linear)
{
    char buf[24];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X",
        hexByte(linear.r), hexByte(linear.g), hexByte(linear.b),
        hexByte(linear.a));
    return buf;
}

bool parseHexByte(const std::string& hex, std::size_t offset, float* out)
{
    if (offset + 2 > hex.size())
        return false;
    char pair[3] = { hex[offset], hex[offset + 1], 0 };
    char* end = nullptr;
    const long v = std::strtol(pair, &end, 16);
    if (end != pair + 2)
        return false;
    *out = byteLinear(unsigned(v));
    return true;
}

bool parseColorRgb(const std::string& text, glm::vec3* out)
{
    std::string hex = text;
    hex.erase(std::remove(hex.begin(), hex.end(), ' '), hex.end());
    if (!hex.empty() && hex.front() == '#')
        hex.erase(hex.begin());
    float r = 0, g = 0, b = 0;
    if (hex.size() != 6
        || !parseHexByte(hex, 0, &r) || !parseHexByte(hex, 2, &g)
        || !parseHexByte(hex, 4, &b))
        return false;
    *out = glm::vec3(r, g, b);
    return true;
}

bool parseColorRgba(const std::string& text, glm::vec4* out)
{
    std::string hex = text;
    hex.erase(std::remove(hex.begin(), hex.end(), ' '), hex.end());
    if (!hex.empty() && hex.front() == '#')
        hex.erase(hex.begin());
    float r = 0, g = 0, b = 0, a = 1;
    if (hex.size() != 6 && hex.size() != 8)
        return false;
    if (!parseHexByte(hex, 0, &r) || !parseHexByte(hex, 2, &g)
        || !parseHexByte(hex, 4, &b))
        return false;
    if (hex.size() == 8 && !parseHexByte(hex, 6, &a))
        return false;
    *out = glm::vec4(r, g, b, a);
    return true;
}

// ---- 材质因子表（与 capi.cpp 的 packMaterialParams/storeMaterialParams
// 同一字段集；这里用成员指针直写 asset::Material，语义 = C ABI 的
// 「存字段、下一帧读」，无额外脏标记）-------------------------------------

struct scalar_field_entry
{
    const char* id;
    const char* label;
    float mr::asset::Material::* field;
    double lo, hi;        // has_range = false 时忽略
    bool has_range;
    double step;
};

struct color_field_entry
{
    const char* id;
    const char* label;
    glm::vec3 mr::asset::Material::* field;
};

constexpr scalar_field_entry kMaterialScalars[] = {
    {"emissive_strength", "Emissive Strength", &mr::asset::Material::emissiveStrength, 0, 0, false, 0.05},
    {"metallic", "Metallic", &mr::asset::Material::metallicFactor, 0, 1, true, 0.01},
    {"roughness", "Roughness", &mr::asset::Material::roughnessFactor, 0, 1, true, 0.01},
    {"alpha_cutoff", "Alpha Cutoff", &mr::asset::Material::alphaCutoff, 0, 1, true, 0.01},
    {"normal_scale", "Normal Scale", &mr::asset::Material::normalScale, 0, 0, false, 0.05},
    {"occlusion_strength", "Occlusion Strength", &mr::asset::Material::occlusionStrength, 0, 1, true, 0.01},
    {"ior", "IOR", &mr::asset::Material::ior, 1, 2, true, 0.01},
    {"specular", "Specular", &mr::asset::Material::specularFactor, 0, 1, true, 0.01},
    {"clearcoat", "Clearcoat", &mr::asset::Material::clearcoatFactor, 0, 1, true, 0.01},
    {"clearcoat_roughness", "Clearcoat Roughness", &mr::asset::Material::clearcoatRoughnessFactor, 0, 1, true, 0.01},
    {"clearcoat_normal_scale", "Clearcoat Normal Scale", &mr::asset::Material::clearcoatNormalScale, 0, 0, false, 0.05},
    {"sheen_roughness", "Sheen Roughness", &mr::asset::Material::sheenRoughnessFactor, 0, 1, true, 0.01},
    {"anisotropy", "Anisotropy", &mr::asset::Material::anisotropyStrength, 0, 1, true, 0.01},
    {"anisotropy_rotation", "Anisotropy Rotation (rad)", &mr::asset::Material::anisotropyRotation, 0, 0, false, 0.01},
    {"iridescence", "Iridescence", &mr::asset::Material::iridescenceFactor, 0, 1, true, 0.01},
    {"iridescence_ior", "Iridescence IOR", &mr::asset::Material::iridescenceIor, 1, 2, true, 0.01},
    {"iridescence_thickness_min", "Iridescence Thickness Min", &mr::asset::Material::iridescenceThicknessMinimum, 0, 0, false, 1},
    {"iridescence_thickness_max", "Iridescence Thickness Max", &mr::asset::Material::iridescenceThicknessMaximum, 0, 0, false, 1},
    {"transmission", "Transmission", &mr::asset::Material::transmissionFactor, 0, 1, true, 0.01},
    {"thickness", "Thickness", &mr::asset::Material::thicknessFactor, 0, 0, false, 0.01},
    {"attenuation_distance", "Attenuation Distance", &mr::asset::Material::attenuationDistance, 0, 0, false, 0.1},
    {"diffuse_transmission", "Diffuse Transmission", &mr::asset::Material::diffuseTransmissionFactor, 0, 1, true, 0.01},
    {"dispersion", "Dispersion", &mr::asset::Material::dispersion, 0, 0, false, 0.01},
};

constexpr color_field_entry kMaterialColors[] = {
    {"emissive", "Emissive", &mr::asset::Material::emissiveFactor},
    {"specular_color", "Specular Color", &mr::asset::Material::specularColorFactor},
    {"sheen_color", "Sheen Color", &mr::asset::Material::sheenColorFactor},
    {"attenuation_color", "Attenuation Color", &mr::asset::Material::attenuationColor},
    {"diffuse_transmission_color", "Diffuse Transmission Color", &mr::asset::Material::diffuseTransmissionColorFactor},
};

const scalar_field_entry* findScalarField(const std::string& field)
{
    for (const scalar_field_entry& entry : kMaterialScalars)
        if (field == entry.id)
            return &entry;
    return nullptr;
}

const color_field_entry* findColorField(const std::string& field)
{
    for (const color_field_entry& entry : kMaterialColors)
        if (field == entry.id)
            return &entry;
    return nullptr;
}

// "mat<slot>.<field>" / "light<slot>.<field>" → slot + field
bool parseSlotId(const std::string& id, std::size_t prefixLen,
    std::size_t* slot, std::string* field)
{
    const std::size_t dot = id.find('.');
    if (dot == std::string::npos || dot < prefixLen + 1)
        return false;
    try
    {
        *slot = std::stoul(id.substr(prefixLen, dot - prefixLen));
    }
    catch (...)
    {
        return false;
    }
    *field = id.substr(dot + 1);
    return true;
}

// ---- 与引擎记录无关的行文本（现值与快照共用）---------------------------

std::string materialFieldText(const mr::asset::Material& m,
    const std::string& field)
{
    if (field == "base_color")
        return formatColorRgba(m.baseColorFactor);
    if (const scalar_field_entry* entry = findScalarField(field))
        return formatFloat(m.*entry->field);
    if (const color_field_entry* entry = findColorField(field))
        return formatColorRgb(m.*entry->field);
    return {};
}

bool writeMaterialField(mr::asset::Material& m, const std::string& field,
    const std::string& value, std::string& error)
{
    if (field == "base_color")
    {
        glm::vec4 color;
        if (!parseColorRgba(value, &color))
        {
            error = "expected #RRGGBB or #RRGGBBAA";
            return false;
        }
        m.baseColorFactor = color;
        return true;
    }
    if (const scalar_field_entry* entry = findScalarField(field))
    {
        try
        {
            m.*entry->field = float(std::stod(value));
        }
        catch (...)
        {
            error = "expected a number";
            return false;
        }
        return true;
    }
    if (const color_field_entry* entry = findColorField(field))
    {
        glm::vec3 color;
        if (!parseColorRgb(value, &color))
        {
            error = "expected #RRGGBB";
            return false;
        }
        m.*entry->field = color;
        return true;
    }
    error = "unknown material field";
    return false;
}

std::string lightRecordText(const mr::asset::PunctualLight& l,
    const std::string& field)
{
    if (field == "type")
        return std::to_string(int(l.type));
    if (field == "color")
        return formatColorRgb(l.color);
    if (field == "intensity")
        return formatFloat(l.intensity);
    if (field == "range")
        return formatFloat(l.range);
    if (field == "inner_cone")
        return formatFloat(l.innerConeCos);
    if (field == "outer_cone")
        return formatFloat(l.outerConeCos);
    return {};
}

} // namespace

// ---- hasMatrix 节点的 TRS 读写（声明见头文件）---------------------------

namespace {

// 手工 T*R*S 分解（glTF 矩阵约定，不含 skew/透视）：平移取第 4 列，缩放取
// 列长，旋转由归一化列构造（行列式为负先翻一列再转四元数）。
void decomposeTrs(const glm::mat4& m, glm::vec3* translation, glm::quat* rotation,
    glm::vec3* scale)
{
    const glm::vec3 colX(m[0]), colY(m[1]), colZ(m[2]);
    glm::vec3 s(glm::length(colX), glm::length(colY), glm::length(colZ));
    if (glm::determinant(m) < 0.0f)
        s.x = -s.x;
    const glm::mat3 linear(glm::normalize(colX) * (s.x < 0.0f ? -1.0f : 1.0f),
        glm::normalize(colY), glm::normalize(colZ));
    *translation = glm::vec3(m[3]);
    *scale = s;
    *rotation = glm::quat_cast(linear);
}

} // namespace

bool readEditableTransform(mr::Renderer& renderer, std::size_t node,
    mr::EntityTransform& out)
{
    if (node >= renderer.entityCount()
        || !renderer.scene().nodes[node].inScene)
        return false;
    if (!renderer.scene().nodes[node].hasMatrix)
        return renderer.entityTransform(node, out);
    decomposeTrs(renderer.scene().nodes[node].localMatrix, &out.translation,
        &out.rotation, &out.scale);
    out.hasMatrix = true;
    return true;
}

bool materializeEntityTransform(mr::Renderer& renderer, std::size_t node)
{
    if (node >= renderer.entityCount()
        || !renderer.scene().nodes[node].inScene
        || !renderer.scene().nodes[node].hasMatrix)
        return false;
    mr::EntityTransform t;
    decomposeTrs(renderer.scene().nodes[node].localMatrix, &t.translation,
        &t.rotation, &t.scale);
    t.hasMatrix = false;
    return renderer.setEntityTransform(node, t);
}

// -------------------------------------------------------------------------

inspector_bridge::inspector_bridge(mr::Renderer& renderer,
    vgui_editor_kit::editor_shell& shell,
    vgui_editor_kit::editor_context& context, outliner_bridge& outliner,
    vgui_context* ui)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , outliner_(outliner)
    , ui_(ui)
{
}

inspector_bridge::~inspector_bridge()
{
    if (selectionListener_)
        context_.remove_selection_set_listener(selectionListener_);
}

void inspector_bridge::wire()
{
    property_grid& grid = shell_.properties();

    grid.set_multi_getter(
        [this](const std::string& id, std::uint64_t target)
        { return multiGet(id, target); });
    grid.set_multi_setter(
        [this](const std::string& id, std::uint64_t target,
            const std::string& value)
        { multiSet(id, target, value); });

    grid.set_change_listener([this](const std::string& id,
        const std::string& value)
    {
        if (id == "rotation_mode")
        {
            rotationQuat_ = value == "quat";
            // 不在 commit 回调里改行表：下一帧 tick 重建。
            rebuildPending_ = true;
        }
    });

    selectionListener_ = context_.add_selection_set_listener(
        [this](const std::vector<std::uint64_t>&) { rebuildRows(); });
}

void inspector_bridge::refreshGrid()
{
    shell_.properties().refresh();
}

void inspector_bridge::captureSnapshot()
{
    document_ = scene_document{};
    document_.generation = renderer_.worldGeneration();

    for (std::size_t node = 0; node < renderer_.entityCount(); ++node)
    {
        if (!renderer_.scene().nodes[node].inScene)
            continue;
        mr::EntityTransform transform;
        if (readEditableTransform(renderer_, node, transform))
            document_.transforms.emplace(node, transform);
    }
    for (std::size_t i = 0; i < renderer_.scene().materials.size(); ++i)
        document_.materials.emplace(i, renderer_.scene().materials[i]);
    for (std::size_t i = 0; i < renderer_.scene().lights.size(); ++i)
        document_.lights.emplace(i, renderer_.scene().lights[i]);

    mr::logInfo("inspector: defaults snapshot for generation %llu (%d transform(s), %d material(s), %d light(s))",
        (unsigned long long)document_.generation, int(document_.transforms.size()),
        int(document_.materials.size()), int(document_.lights.size()));
}

std::vector<std::size_t> inspector_bridge::materialsOf(
    std::size_t node) const
{
    std::vector<std::size_t> out;
    for (const mr::asset::Primitive& primitive : renderer_.scene().primitives)
    {
        if (primitive.node != int(node) || primitive.indexCount == 0)
            continue;
        if (std::find(out.begin(), out.end(), primitive.material) == out.end())
            out.push_back(primitive.material);
    }
    return out;
}

std::vector<std::size_t> inspector_bridge::lightsOf(std::size_t node) const
{
    std::vector<std::size_t> out;
    const std::vector<mr::asset::PunctualLight>& lights = renderer_.scene().lights;
    for (std::size_t i = 0; i < lights.size(); ++i)
        if (lights[i].node == int(node))
            out.push_back(i);
    return out;
}

// ---- 行值读/写 ----------------------------------------------------------

std::string inspector_bridge::transformFieldText(std::size_t node,
    const char* field) const
{
    mr::EntityTransform t;
    if (!readEditableTransform(renderer_, node, t))
        return {};
    const std::string key(field);
    if (key == "translation")
        return formatVecN(&t.translation.x, 3);
    if (key == "scale")
        return formatVecN(&t.scale.x, 3);
    if (key == "rotation")
    {
        if (rotationQuat_)
        {
            const float q[4] = { t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w };
            return formatVecN(q, 4);
        }
        const glm::vec3 euler = glm::degrees(glm::eulerAngles(t.rotation));
        return formatVecN(&euler.x, 3);
    }
    if (key == "visibility")
        return renderer_.scene().nodes[node].visible ? "true" : "false";
    return {};
}

bool inspector_bridge::writeTransformField(std::size_t node,
    const char* field, const std::string& value, std::string& error)
{
    // matrix 编辑的节点先转成 TRS 表示，读写才与画面一致。
    materializeEntityTransform(renderer_, node);
    mr::EntityTransform t;
    if (!readEditableTransform(renderer_, node, t))
    {
        error = "entity is not addressable";
        return false;
    }
    const std::string key(field);
    if (key == "translation" || key == "scale")
    {
        float v[3];
        if (!parseFloatN(value, v, 3))
        {
            error = "expected \"x, y, z\"";
            return false;
        }
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
        {
            error = "components must be finite";
            return false;
        }
        (key == "translation" ? t.translation : t.scale) = glm::vec3(v[0], v[1], v[2]);
    }
    else if (key == "rotation")
    {
        if (rotationQuat_)
        {
            float q[4];
            if (!parseFloatN(value, q, 4))
            {
                error = "expected \"x, y, z, w\"";
                return false;
            }
            t.rotation = glm::normalize(glm::quat(q[3], q[0], q[1], q[2]));
        }
        else
        {
            float e[3];
            if (!parseFloatN(value, e, 3))
            {
                error = "expected \"x, y, z\" in degrees";
                return false;
            }
            t.rotation = glm::quat(glm::vec3(glm::radians(e[0]),
                glm::radians(e[1]), glm::radians(e[2])));
        }
        if (glm::length(t.rotation) < 1e-8f)
        {
            error = "rotation must be non-zero";
            return false;
        }
        t.rotation = glm::normalize(t.rotation);
    }
    else
    {
        error = "unknown transform field";
        return false;
    }
    if (!renderer_.setEntityTransform(node, t))
    {
        error = "engine refused the write";
        return false;
    }
    return true;
}

std::string inspector_bridge::materialSlotText(std::size_t node,
    std::size_t slot, const std::string& field) const
{
    const std::vector<std::size_t> list = materialsOf(node);
    if (slot >= list.size() || list[slot] >= renderer_.scene().materials.size())
        return {};
    return materialFieldText(renderer_.scene().materials[list[slot]], field);
}

bool inspector_bridge::writeMaterialSlot(std::size_t node, std::size_t slot,
    const std::string& field, const std::string& value, std::string& error)
{
    const std::vector<std::size_t> list = materialsOf(node);
    if (slot >= list.size())
    {
        error = "this node has no material in that slot";
        return false;
    }
    mr::asset::Material* m = renderer_.materialForWrite(list[slot]);
    if (!m)
    {
        error = "material index out of range";
        return false;
    }
    return writeMaterialField(*m, field, value, error);
}

std::string inspector_bridge::lightSlotText(std::size_t node, std::size_t slot,
    const std::string& field) const
{
    const std::vector<std::size_t> list = lightsOf(node);
    if (slot >= list.size() || list[slot] >= renderer_.scene().lights.size())
        return {};
    return lightRecordText(renderer_.scene().lights[list[slot]], field);
}

bool inspector_bridge::writeLightSlot(std::size_t node, std::size_t slot,
    const std::string& field, const std::string& value, std::string& error)
{
    const std::vector<std::size_t> list = lightsOf(node);
    if (slot >= list.size() || list[slot] >= renderer_.scene().lights.size())
    {
        error = "this node has no light in that slot";
        return false;
    }
    const std::size_t lightIndex = list[slot];
    const mr::asset::PunctualLight& current = renderer_.scene().lights[lightIndex];

    mr::LightValues values;
    values.color = current.color;
    values.intensity = current.intensity;
    values.range = current.range;
    values.innerConeCos = current.innerConeCos;
    values.outerConeCos = current.outerConeCos;

    // 宿主自校验（C ABI 同口径）：有限、非负、锥角 [0,1] 且 outer <= inner。
    auto number = [&value, &error](float* out) -> bool
    {
        try
        {
            *out = float(std::stod(value));
        }
        catch (...)
        {
            error = "expected a number";
            return false;
        }
        return true;
    };
    if (field == "color")
    {
        if (!parseColorRgb(value, &values.color))
        {
            error = "expected #RRGGBB";
            return false;
        }
        if (!std::isfinite(values.color.r) || !std::isfinite(values.color.g)
            || !std::isfinite(values.color.b))
        {
            error = "color must be finite";
            return false;
        }
    }
    else if (field == "intensity" || field == "range")
    {
        float v = 0;
        if (!number(&v))
            return false;
        if (!std::isfinite(v) || v < 0)
        {
            error = "must be finite and non-negative";
            return false;
        }
        (field == "intensity" ? values.intensity : values.range) = v;
    }
    else if (field == "inner_cone" || field == "outer_cone")
    {
        float v = 0;
        if (!number(&v))
            return false;
        if (!std::isfinite(v) || v < 0 || v > 1)
        {
            error = "cone cosine must be within [0, 1]";
            return false;
        }
        (field == "inner_cone" ? values.innerConeCos : values.outerConeCos) = v;
    }
    else
    {
        error = "unknown light field";
        return false;
    }
    if (values.outerConeCos > values.innerConeCos)
    {
        error = "outer cone must not exceed inner cone";
        return false;
    }
    if (!renderer_.setLightParams(lightIndex, values))
    {
        error = "light index out of range";
        return false;
    }
    return true;
}

// ---- 多目标模式 ---------------------------------------------------------

std::string inspector_bridge::multiGet(const std::string& id,
    std::uint64_t target)
{
    if (target == 0)
        return {};
    const std::size_t node = std::size_t(target - 1);
    if (node >= renderer_.entityCount()
        || !renderer_.scene().nodes[node].inScene)
        return {};
    if (id == "visibility")
        return transformFieldText(node, "visibility");
    if (id == "translation" || id == "rotation" || id == "scale")
        return transformFieldText(node, id.c_str());
    std::size_t slot = 0;
    std::string field;
    if (parseSlotId(id, 3, &slot, &field)) // "mat<slot>.<field>"
        return materialSlotText(node, slot, field);
    if (parseSlotId(id, 5, &slot, &field)) // "light<slot>.<field>"
        return lightSlotText(node, slot, field);
    return {};
}

void inspector_bridge::multiSet(const std::string& id, std::uint64_t target,
    const std::string& value)
{
    if (target == 0)
        return;
    const std::size_t node = std::size_t(target - 1);
    if (node >= renderer_.entityCount()
        || !renderer_.scene().nodes[node].inScene)
        return;
    std::string error;
    if (id == "visibility")
    {
        if (value == "true" || value == "false")
        {
            renderer_.setEntityVisible(node, value == "true");
            shell_.scene().set_object_visibility(target, value == "true");
        }
        return;
    }
    if (id == "translation" || id == "rotation" || id == "scale")
    {
        if (!writeTransformField(node, id.c_str(), value, error))
            shell_.properties().set_property_error(id, error);
        return;
    }
    std::size_t slot = 0;
    std::string field;
    if (parseSlotId(id, 3, &slot, &field))
    {
        if (!writeMaterialSlot(node, slot, field, value, error))
            shell_.properties().set_property_error(id, error);
        return;
    }
    if (parseSlotId(id, 5, &slot, &field))
    {
        if (!writeLightSlot(node, slot, field, value, error))
            shell_.properties().set_property_error(id, error);
        return;
    }
}

// ---- 行 schema ----------------------------------------------------------

void inspector_bridge::rebuildRows()
{
    if (rebuildInProgress_)
        return; // v1.5：网格换行通知引起的重入——外层重建已覆盖同一选区
    rebuildInProgress_ = true;
    rebuildRowsInner();
    rebuildInProgress_ = false;
}

void inspector_bridge::rebuildRowsInner()
{
    property_grid& grid = shell_.properties();
    const std::uint64_t primary = context_.selection();
    const bool multi = context_.selection_count() > 1 && primary != 0;
    grid.set_multi_targets(multi
        ? context_.selection_ids()
        : std::vector<std::uint64_t>{});

    std::vector<property_desc> rows;
    const std::size_t node = primary != 0 ? std::size_t(primary - 1) : ~std::size_t(0);
    const bool valid = primary != 0 && node < renderer_.entityCount()
        && renderer_.scene().nodes[node].inScene;
    if (!valid)
    {
        grid.set_properties(std::move(rows));
        return;
    }

    // Name：只读（重命名在 outliner 走 F2/双击——同一 override、一条命令）。
    property_desc name;
    name.id = "name";
    name.label = "Name";
    name.category = "General";
    name.value = outliner_.displayName(primary);
    name.read_only = true;
    name.tooltip = "rename in the outliner (F2 / double-click)";
    rows.push_back(std::move(name));

    // ---- Transform ----
    const auto snapshotTransform = document_.transforms.find(node);

    property_desc translation;
    translation.id = "translation";
    translation.label = "Translation";
    translation.type = property_type::vector3;
    translation.category = "Transform";
    translation.semantic = vector_semantic::position;
    translation.value = transformFieldText(node, "translation");
    if (snapshotTransform != document_.transforms.end())
    {
        translation.default_value = formatVecN(&snapshotTransform->second.translation.x, 3);
        translation.has_default = true;
    }
    translation.get_value = [this, node]
    { return transformFieldText(node, "translation"); };
    translation.set_value = [this, node](const std::string& value)
    {
        std::string error;
        if (!writeTransformField(node, "translation", value, error))
            shell_.properties().set_property_error("translation", error);
        else
            shell_.properties().set_property_error("translation", "");
    };
    rows.push_back(std::move(translation));

    property_desc rotation;
    rotation.id = "rotation";
    rotation.label = "Rotation";
    rotation.type = rotationQuat_ ? property_type::vector4 : property_type::vector3;
    rotation.category = "Transform";
    rotation.semantic = vector_semantic::generic;
    rotation.value = transformFieldText(node, "rotation");
    if (snapshotTransform != document_.transforms.end())
    {
        // 默认值跟随当前显示模式（快照存的是四元数）。
        if (rotationQuat_)
        {
            const float q[4] = { snapshotTransform->second.rotation.x,
                snapshotTransform->second.rotation.y,
                snapshotTransform->second.rotation.z,
                snapshotTransform->second.rotation.w };
            rotation.default_value = formatVecN(q, 4);
        }
        else
        {
            const glm::vec3 euler = glm::degrees(
                glm::eulerAngles(snapshotTransform->second.rotation));
            rotation.default_value = formatVecN(&euler.x, 3);
        }
        rotation.has_default = true;
    }
    rotation.get_value = [this, node]
    { return transformFieldText(node, "rotation"); };
    rotation.set_value = [this, node](const std::string& value)
    {
        std::string error;
        if (!writeTransformField(node, "rotation", value, error))
            shell_.properties().set_property_error("rotation", error);
        else
            shell_.properties().set_property_error("rotation", "");
    };
    rows.push_back(std::move(rotation));

    property_desc rotationMode;
    rotationMode.id = "rotation_mode";
    rotationMode.label = "Rotation Mode";
    rotationMode.type = property_type::enumeration;
    rotationMode.category = "Transform";
    rotationMode.choices = {"Euler (XYZ, degrees)", "Quaternion (x, y, z, w)"};
    rotationMode.choice_values = {"euler", "quat"};
    rotationMode.value = rotationQuat_ ? "quat" : "euler";
    rows.push_back(std::move(rotationMode));

    property_desc scale;
    scale.id = "scale";
    scale.label = "Scale";
    scale.type = property_type::vector3;
    scale.category = "Transform";
    scale.semantic = vector_semantic::generic;
    scale.value = transformFieldText(node, "scale");
    if (snapshotTransform != document_.transforms.end())
    {
        scale.default_value = formatVecN(&snapshotTransform->second.scale.x, 3);
        scale.has_default = true;
    }
    scale.get_value = [this, node] { return transformFieldText(node, "scale"); };
    scale.set_value = [this, node](const std::string& value)
    {
        std::string error;
        if (!writeTransformField(node, "scale", value, error))
            shell_.properties().set_property_error("scale", error);
        else
            shell_.properties().set_property_error("scale", "");
    };
    rows.push_back(std::move(scale));

    property_desc visibility;
    visibility.id = "visibility";
    visibility.label = "Visible";
    visibility.type = property_type::boolean;
    visibility.category = "Transform";
    visibility.value = transformFieldText(node, "visibility");
    visibility.default_value = "true"; // importer 让每个节点可见
    visibility.has_default = true;
    visibility.tooltip = "own switch; drawn only when every ancestor is on too";
    visibility.get_value = [this, node]
    { return transformFieldText(node, "visibility"); };
    visibility.set_value = [this, node](const std::string& value)
    {
        if (value != "true" && value != "false")
            return;
        renderer_.setEntityVisible(node, value == "true");
        shell_.scene().set_object_visibility(node + 1, value == "true");
    };
    rows.push_back(std::move(visibility));

    // ---- Material：节点图元引用的每个材质一组（材质是共享资源）----------
    const std::vector<std::size_t> materials = materialsOf(node);
    for (std::size_t slot = 0; slot < materials.size(); ++slot)
    {
        const std::size_t materialIndex = materials[slot];
        if (materialIndex >= renderer_.scene().materials.size())
            continue;
        const mr::asset::Material& live = renderer_.scene().materials[materialIndex];
        const auto snapshot = document_.materials.find(materialIndex);
        const std::string category = "Material " + std::to_string(slot) + ": "
            + (live.name.empty() ? "(unnamed)" : live.name);

        auto addRow = [&](property_desc& desc, const std::string& field)
        {
            desc.id = "mat" + std::to_string(slot) + "." + field;
            desc.category = category;
            desc.value = materialFieldText(live, field);
            if (snapshot != document_.materials.end())
            {
                desc.default_value = materialFieldText(snapshot->second, field);
                desc.has_default = true;
            }
            desc.get_value = [this, node, slot, field]
            { return materialSlotText(node, slot, field); };
            desc.set_value = [this, node, slot, field, id = desc.id]
            (const std::string& value)
            {
                std::string error;
                if (!writeMaterialSlot(node, slot, field, value, error))
                    shell_.properties().set_property_error(id, error);
                else
                    shell_.properties().set_property_error(id, "");
            };
            rows.push_back(std::move(desc));
        };

        property_desc baseColor;
        baseColor.id = "mat" + std::to_string(slot) + ".base_color";
        baseColor.label = "Base Color";
        baseColor.type = property_type::color;
        addRow(baseColor, "base_color");

        for (const color_field_entry& entry : kMaterialColors)
        {
            property_desc desc;
            desc.label = entry.label;
            desc.type = property_type::color;
            addRow(desc, entry.id);
        }
        for (const scalar_field_entry& entry : kMaterialScalars)
        {
            property_desc desc;
            desc.label = entry.label;
            desc.type = property_type::number;
            desc.has_range = entry.has_range;
            desc.min_value = entry.lo;
            desc.max_value = entry.hi;
            desc.step = entry.step;
            addRow(desc, entry.id);
        }
    }

    // ---- Light：节点挂的每盏灯一组（type 只读 + 5 个可写值）------------
    const std::vector<std::size_t> lights = lightsOf(node);
    for (std::size_t slot = 0; slot < lights.size(); ++slot)
    {
        const std::size_t lightIndex = lights[slot];
        if (lightIndex >= renderer_.scene().lights.size())
            continue;
        const mr::asset::PunctualLight& live = renderer_.scene().lights[lightIndex];
        const auto snapshot = document_.lights.find(lightIndex);
        const std::string category = "Light " + std::to_string(slot);

        auto addRow = [&](property_desc& desc, const std::string& field)
        {
            desc.id = "light" + std::to_string(slot) + "." + field;
            desc.category = category;
            desc.value = lightRecordText(live, field);
            if (snapshot != document_.lights.end())
            {
                desc.default_value = lightRecordText(snapshot->second, field);
                desc.has_default = true;
            }
            desc.get_value = [this, node, slot, field]
            { return lightSlotText(node, slot, field); };
            desc.set_value = [this, node, slot, field, id = desc.id]
            (const std::string& value)
            {
                std::string error;
                if (!writeLightSlot(node, slot, field, value, error))
                    shell_.properties().set_property_error(id, error);
                else
                    shell_.properties().set_property_error(id, "");
            };
            rows.push_back(std::move(desc));
        };

        property_desc type;
        type.id = "light" + std::to_string(slot) + ".type";
        type.label = "Type";
        type.type = property_type::enumeration;
        type.category = category;
        type.choices = {"Directional", "Point", "Spot"};
        type.choice_values = {"0", "1", "2"};
        type.value = lightRecordText(live, "type");
        type.read_only = true; // 灯的身份随装载，运行期不可改
        rows.push_back(std::move(type));

        property_desc color;
        color.label = "Color";
        color.type = property_type::color;
        addRow(color, "color");
        for (const std::string field : {"intensity", "range", "inner_cone", "outer_cone"})
        {
            property_desc desc;
            desc.type = property_type::number;
            desc.step = 0.05;
            if (field != "range" && field != "intensity")
            {
                desc.has_range = true;
                desc.min_value = 0;
                desc.max_value = 1;
                desc.step = 0.01;
            }
            desc.label = field == "intensity" ? "Intensity"
                : field == "range" ? "Range"
                : field == "inner_cone" ? "Inner Cone (cos)"
                : "Outer Cone (cos)";
            addRow(desc, field);
        }
    }

    // ---- Animation：全局单 clip（评估文档口径）；切 clip 需重装载 --------
    if (renderer_.hasAnimation())
    {
        constexpr const char* kCategory = "Animation";
        const std::vector<mr::asset::Animation>& clips = renderer_.scene().animations;

        // 通道命中选中节点子树的 clip（沿祖先链上溯判定）。
        std::set<std::size_t> subtree{node};
        for (std::size_t scan = 0; scan < subtree.size(); ++scan)
        {
            const std::size_t parent = *std::next(subtree.begin(), int(scan));
            for (std::size_t i = 0; i < renderer_.entityCount(); ++i)
                if (renderer_.scene().nodes[i].inScene
                    && renderer_.scene().nodes[i].parent == int(parent))
                    subtree.insert(i);
        }
        std::string touching;
        for (const mr::asset::Animation& clip : clips)
        {
            const bool hits = std::any_of(clip.channels.begin(), clip.channels.end(),
                [&](const mr::asset::AnimationChannel& channel)
                {
                    return channel.node >= 0
                        && subtree.count(std::size_t(channel.node)) != 0;
                });
            if (hits)
            {
                if (!touching.empty())
                    touching += ", ";
                touching += clip.name.empty() ? "(unnamed)" : clip.name;
            }
        }

        // v1.2：逐实体绑定——选中实体可绑到命中子树的任一 clip（含 "(global)"
        // = 解绑回全局时钟）。绑定后追加该实体自己的 Time/Speed/Paused 行。
        std::size_t boundClip = 0;
        const bool bound = renderer_.entityClipBound(node, boundClip);

        property_desc activeClip;
        activeClip.id = "anim.active_clip";
        activeClip.label = "Active Clip";
        activeClip.type = property_type::enumeration;
        activeClip.category = kCategory;
        activeClip.choices.push_back("(global)");
        for (const mr::asset::Animation& clip : clips)
            activeClip.choices.push_back(clip.name.empty() ? "(unnamed)" : clip.name);
        activeClip.choice_values.push_back("__global__");
        for (std::size_t clip = 0; clip < clips.size(); ++clip)
            activeClip.choice_values.push_back(std::to_string(clip));
        activeClip.value = bound ? std::to_string(boundClip) : "__global__";
        activeClip.tooltip = "bind this entity's subtree to a clip (v1.2 mixer)";
        activeClip.get_value = [this, node, bound, boundClip]
        {
            std::size_t current = 0;
            const bool nowBound = renderer_.entityClipBound(node, current);
            if (nowBound)
                return std::to_string(current);
            return bound && current == boundClip ? std::to_string(boundClip)
                                                 : std::string("__global__");
        };
        activeClip.set_value = [this, node](const std::string& value)
        {
            if (value == "__global__")
            {
                renderer_.unbindEntityClip(node);
                return;
            }
            try
            {
                renderer_.bindEntityClip(node, std::stoul(value));
            }
            catch (...)
            {
            }
        };
        rows.push_back(std::move(activeClip));

        if (bound)
        {
            float slotTime = 0.0f;
            float slotSpeed = 1.0f;
            bool slotPaused = false;
            bool slotLoop = true;
            renderer_.entityClipTime(node, slotTime);
            renderer_.entityClipPlayback(node, slotSpeed, slotPaused, slotLoop);
            property_desc clipTime;
            clipTime.id = "anim.clip_time";
            clipTime.label = "Clip Time";
            clipTime.type = property_type::number;
            clipTime.category = kCategory;
            clipTime.step = 0.05;
            clipTime.value = formatFloat(slotTime);
            clipTime.get_value = [this, node]
            {
                float t = 0;
                renderer_.entityClipTime(node, t);
                return formatFloat(t);
            };
            clipTime.set_value = [this, node](const std::string& value)
            {
                try
                {
                    renderer_.seekEntityClip(node, std::stof(value));
                }
                catch (...)
                {
                }
            };
            rows.push_back(std::move(clipTime));

            property_desc clipSpeed;
            clipSpeed.id = "anim.clip_speed";
            clipSpeed.label = "Clip Speed";
            clipSpeed.type = property_type::number;
            clipSpeed.category = kCategory;
            clipSpeed.has_range = true;
            clipSpeed.min_value = 0;
            clipSpeed.max_value = 10;
            clipSpeed.step = 0.1;
            clipSpeed.value = formatFloat(slotSpeed);
            clipSpeed.tooltip = "per-entity playback speed (0 holds)";
            clipSpeed.get_value = [this, node]
            {
                float speed = 1.0f;
                bool paused = false, loop = true;
                renderer_.entityClipPlayback(node, speed, paused, loop);
                return formatFloat(speed);
            };
            clipSpeed.set_value = [this, node](const std::string& value)
            {
                try
                {
                    float speed = 1.0f;
                    bool paused = false, loop = true;
                    renderer_.entityClipPlayback(node, speed, paused, loop);
                    renderer_.setEntityClipPlayback(node, float(std::stod(value)),
                        paused, loop);
                }
                catch (...)
                {
                }
            };
            rows.push_back(std::move(clipSpeed));

            property_desc clipPaused;
            clipPaused.id = "anim.clip_paused";
            clipPaused.label = "Clip Paused";
            clipPaused.type = property_type::boolean;
            clipPaused.category = kCategory;
            clipPaused.value = slotPaused ? "true" : "false";
            clipPaused.get_value = [this, node]
            {
                float speed = 1.0f;
                bool paused = false, loop = true;
                renderer_.entityClipPlayback(node, speed, paused, loop);
                return paused ? "true" : "false";
            };
            clipPaused.set_value = [this, node](const std::string& value)
            {
                if (value != "true" && value != "false")
                    return;
                float speed = 1.0f;
                bool paused = false, loop = true;
                renderer_.entityClipPlayback(node, speed, paused, loop);
                renderer_.setEntityClipPlayback(node, speed, value == "true", loop);
            };
            rows.push_back(std::move(clipPaused));
        }

        property_desc touchingClips;
        touchingClips.id = "anim.touching";
        touchingClips.label = "Clips Touching Selection";
        touchingClips.type = property_type::text;
        touchingClips.category = kCategory;
        touchingClips.value = touching.empty() ? "(none)" : touching;
        touchingClips.read_only = true;
        rows.push_back(std::move(touchingClips));

        property_desc speed;
        speed.id = "anim.speed";
        speed.label = "Speed";
        speed.type = property_type::number;
        speed.category = kCategory;
        speed.has_range = true;
        speed.min_value = 0;
        speed.max_value = 10;
        speed.step = 0.1;
        speed.value = formatFloat(renderer_.animationSpeed());
        speed.tooltip = "0 holds the clip at the current position";
        speed.get_value = [this]
        { return formatFloat(renderer_.animationSpeed()); };
        speed.set_value = [this](const std::string& value)
        {
            try
            {
                const double v = std::stod(value);
                if (std::isfinite(v) && v >= 0 && v <= 10)
                    renderer_.setAnimationSpeed(float(v));
            }
            catch (...)
            {
            }
        };
        rows.push_back(std::move(speed));

        property_desc paused;
        paused.id = "anim.paused";
        paused.label = "Paused";
        paused.type = property_type::boolean;
        paused.category = kCategory;
        paused.value = renderer_.animationPaused() ? "true" : "false";
        paused.get_value = [this]
        { return renderer_.animationPaused() ? "true" : "false"; };
        paused.set_value = [this](const std::string& value)
        {
            if (value == "true" || value == "false")
                renderer_.setAnimationPaused(value == "true");
        };
        rows.push_back(std::move(paused));
    }

    grid.set_properties(std::move(rows));
}

// ---- 每帧 --------------------------------------------------------------

void inspector_bridge::tick(bool selftestPick)
{
    selftestPending_ = selftestPending_ || selftestPick;

    const std::uint64_t generation = renderer_.worldGeneration();
    if (generation != document_.generation)
    {
        captureSnapshot();
        rebuildPending_ = true;
    }
    if (rebuildPending_)
    {
        rebuildPending_ = false;
        rebuildRows();
    }

    if (selftestPending_ && !selftestDone_ && document_.generation != 0
        && context_.selection() != 0
        && shell_.properties().row_count() > 0)
    {
        selftestDone_ = true;
        runSelftest();
    }
}

void inspector_bridge::runSelftest()
{
    property_grid& grid = shell_.properties();
    const std::uint64_t id = context_.selection();
    const std::size_t node = std::size_t(id - 1);
    mr::logInfo("selftest inspector: %d row(s) for \"%s\"",
        int(grid.row_count()), outliner_.displayName(id).c_str());

    const std::string before = grid.property_value("translation");
    float v[3];
    if (!parseFloatN(before, v, 3))
    {
        mr::logInfo("selftest inspector: translation row unparseable: %s",
            before.c_str());
        return;
    }

    const float next[3] = {v[0], v[1] + 0.5f, v[2]};
    const std::string edited = formatVecN(next, 3);
    const bool committed = grid.commit_property_value("translation", edited);
    mr::EntityTransform t;
    const float afterY = renderer_.entityTransform(node, t) ? t.translation.y : 0.0f;
    mr::logInfo("selftest inspector: translation y %s -> %s | commit=%d readback %.5g (expected %.5g)",
        before.c_str(), edited.c_str(), int(committed), afterY, double(v[1] + 0.5f));

    context_.commands().undo();
    mr::EntityTransform r;
    const float restoredY = renderer_.entityTransform(node, r) ? r.translation.y : 0.0f;
    mr::logInfo("selftest inspector: undo -> readback y=%.5g (expected %.5g)",
        restoredY, double(v[1]));
}
