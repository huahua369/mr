// sample/editor/inspector_bridge.h — E04 Inspector 与双向绑定
//
// PROPERTIES 面板（kit property_grid）接 mr 实体属性：
//   1. Transform：translation/rotation/scale（Euler 度数 ↔ 四元数切换），
//      读 entityTransform、写 setEntityTransform；vector_editor 的拖拽由
//      kit 天然合并成一条命令（E05 gizmo 复用同一写路径 + refresh 入口）。
//   2. Material：节点图元引用的全部因子组（与 mr.h MrMaterialParams 同字段
//      集，对应 capi.cpp packMaterialParams/storeMaterialParams 的 19 组），
//      经 materialForWrite 直写——C ABI 语义即「存字段、下一帧读」。
//   3. Light：type 只读 + 5 个可写值（宿主自校验：有限、非负、锥角 [0,1]
//      且 outer<=inner），写 setLightParams。
//   4. 可见性：setEntityVisible + outliner 眼睛状态同步。
//   5. 多选批量编辑：multi getter/setter，逐 target 应用、不适用跳过，值异
//      自动 "(mixed)"，一次 undo。
//   6. 重置 = kit 的 default_value/has_default（每行 R 按钮 + reset_all），
//      默认值来自 scene_document 装载快照。
//
// 身份映射沿用 E03：object_id = 节点索引 + 1；Name 行只读（重命名在
// outliner 走 F2/双击，经同一 override，避免一格改动记两条 undo）。

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/renderer.h"

#include <vgui/vgui.h>

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}
class outliner_bridge;

// 读一个节点的可编辑 TRS：hasMatrix 节点现场分解 localMatrix（不写回，显示
// 用），其余返回存储基线。Inspector 显示、装载快照与 gizmo 抓取共用——
// 直接读 entityTransform 会让 matrix 编辑的节点显示导入默认值并跳位。
bool readEditableTransform(mr::Renderer& renderer, std::size_t node,
	mr::EntityTransform& out);

// hasMatrix 节点一次性转为 TRS 表示（分解 localMatrix 并写回引擎，清
// has_matrix）；其余节点原样返回 false。E05 拖拽 begin 与 Inspector 写入前
// 调用，之后 TRS 读写与画面一致。
bool materializeEntityTransform(mr::Renderer& renderer, std::size_t node);

class inspector_bridge
{
public:
	inspector_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, outliner_bridge& outliner,
		vgui_context* ui);
	~inspector_bridge();

	inspector_bridge(const inspector_bridge&) = delete;
	inspector_bridge& operator=(const inspector_bridge&) = delete;

	void wire();

	// 每帧调用：worldGeneration 轮询（换代 → 重抓快照 + 重建行）+ 自测。
	void tick(bool selftestPick);

	// 外部模型变更后的行值重拉：outliner 重命名/可见性/结构编辑、E05 gizmo
	// 拖拽都调这里；只在行值层面同步，不重建 schema。
	void refreshGrid();

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

private:
	// ---- scene_document：装载默认值快照（重置按钮的数据源）--------------
	struct scene_document
	{
		std::uint64_t generation = 0;
		// 直接存引擎结构体副本，行默认值的格式化与现值走同一套 helper。
		std::unordered_map<std::size_t, mr::EntityTransform> transforms;
		std::unordered_map<std::size_t, mr::asset::Material> materials;
		std::unordered_map<std::size_t, mr::asset::PunctualLight> lights;
	};

	void captureSnapshot();
	void rebuildRows();
	// v1.5（vgui 0c36451）：行重建经 set_properties 的选区通知会重入自身
	//（网格换行 → 通知 → 本函数再进 set_properties → 网格撕裂态 UAF）——
	// rebuildRows 只是重入闸；实际构建在 rebuildRowsInner。
	bool rebuildInProgress_ = false;
	void rebuildRowsInner();
	void runSelftest();

	// 多目标模式（多选时由 grid 调用；单选走每行 get/set lambda）。
	std::string multiGet(const std::string& id, std::uint64_t target);
	void multiSet(const std::string& id, std::uint64_t target, const std::string& value);

	// 节点 → 材质/灯槽位（表序、去重），槽位号进行 id，多选按槽位映射。
	std::vector<std::size_t> materialsOf(std::size_t node) const;
	std::vector<std::size_t> lightsOf(std::size_t node) const;

	// 行值读/写（单选 lambda 与 multi getter/setter 共用同一条路径）。
	std::string transformFieldText(std::size_t node, const char* field) const;
	bool writeTransformField(std::size_t node, const char* field,
		const std::string& value, std::string& error);
	std::string materialSlotText(std::size_t node, std::size_t slot,
		const std::string& field) const;
	bool writeMaterialSlot(std::size_t node, std::size_t slot,
		const std::string& field, const std::string& value, std::string& error);
	std::string lightSlotText(std::size_t node, std::size_t slot,
		const std::string& field) const;
	bool writeLightSlot(std::size_t node, std::size_t slot,
		const std::string& field, const std::string& value, std::string& error);

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	outliner_bridge& outliner_;
	vgui_context* ui_ = nullptr;

	scene_document document_;
	bool rotationQuat_ = false;       // rotation 行显示四元数而非 Euler 度数
	bool rebuildPending_ = false;     // 下一帧 tick 重建（避免在 commit 回调里改行表）
	std::size_t selectionListener_ = 0;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
};
