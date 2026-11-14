// sample/editor/gizmo_bridge.h — E05 Gizmo（平移/旋转/缩放）+ 选中 AABB 线框
//
// kit viewport_gizmo 负责手柄绘制/命中/拖拽状态机/Esc 取消/增量吸附；宿主
// 提供 frame（枢轴 + 轴，按 gizmo 空间解析）、投影、射线与 undo 集成：
//   * begin：逐选中节点 materializeEntityTransform（matrix 编辑转 TRS）后
//     抓快照——局部 TRS + 父世界矩阵 + 世界位置/旋转；
//   * preview：从 begin 快照绝对重放 delta（无漂移），实体下一帧实时跟随，
//     Inspector 经 refresh hook 同步；
//   * commit：推一条 function_command("Translate/Rotate/Scale", after,
//     before)，Ctrl+Z/Ctrl+Y 整段还原/重做；
//   * cancel：还原 begin。
//
// 相对运动（多选）：平移 = 世界增量经父世界线性部分逆变换进局部 TRS；
// 旋转 = 世界位置绕枢轴转动 + 世界旋转左乘（父旋转送回局部）；缩放 = 位置
// 沿帧轴向枢轴收放 + 因子按「最近局部轴」映射进局部缩放（非均匀父缩放下
// 为近似，与 vgui 样例 editor_transform 同口径）。
//
// AABB 线框：每帧按选中集 nodeSnapshot 子树包围盒重建 12 棱 + 8 角内向刻
// 线，setHostLines 交给 mr 叠加层（深度测试关、tonemap 前，主/预览视口共享）。

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/renderer.h"

#include <vgui/editor/viewport_gizmo.h>
#include <vgui/vgui.h>

#include <glm/glm.hpp>

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}

class gizmo_bridge
{
public:
	gizmo_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, vgui_context* ui);
	~gizmo_bridge();

	gizmo_bridge(const gizmo_bridge&) = delete;
	gizmo_bridge& operator=(const gizmo_bridge&) = delete;

	void wire();

	// 每帧调用：AABB 线列表重建 + --selftest-pick 自测。
	void tick(bool selftestPick);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

	// 拖拽预览/提交/撤销后重拉 Inspector 行值；main.cpp 接 inspector.refreshGrid()，
	// E05 自测也走同一入口。
	using refresh_hook = std::function<void()>;
	void set_refresh_hook(refresh_hook hook) { refreshHook_ = std::move(hook); }

private:
	// begin 快照：拖拽数学钉住的一份 per-node 状态。
	struct node_trs
	{
		mr::EntityTransform local;
		glm::mat4 parentWorld{1.0f};
		glm::vec3 worldPos{0.0f};
		glm::quat worldRot{1.0f, 0.0f, 0.0f, 0.0f};
	};
	using trs_map = std::unordered_map<std::uint64_t, node_trs>;

	vgui_editor_kit::gizmo_frame frameForSelection();
	void onTransform(vgui_editor_kit::gizmo_phase phase,
		const vgui_editor_kit::gizmo_transform& transform);

	void beginCapture();
	bool applyGizmo(const vgui_editor_kit::gizmo_transform& transform);
	void pushCommand(const vgui_editor_kit::gizmo_transform& transform);
	void restoreBegin();
	bool changed(const vgui_editor_kit::gizmo_transform& transform) const;
	void writeTrs(const trs_map& snapshots);

	glm::quat worldQuatOf(std::size_t node) const;
	static glm::quat linearQuat(const glm::mat4& world);

	void rebuildHostLines();
	void runSelftest();

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	vgui_context* ui_ = nullptr;

	trs_map begin_;
	bool hadLines_ = false;      // 无选中转换沿才 clearHostLines，避免缓冲抖动
	refresh_hook refreshHook_;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
};
