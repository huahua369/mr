// sample/editor/outliner_bridge.h — E03 Outliner 与选择同步
//
// mr 场景是唯一事实源；本桥把它投影成 vgui outliner 的 virtual row
// source，并装上视口拾取/高亮回调：
//   1. outliner: root/child/name/icon（立方体=子树有图元、灯泡=节点挂灯、
//      空点=纯节点），过滤 inScene=0 的 tombstone；
//   2. 视口: 左键 queryRay 点选、框选投影包围盒求交、选中集屏幕空间框；
//   3. 选中集就是 editor_context（kit 已负责 outliner ↔ viewport 双向同步）；
//   4. 每帧把 vgui 轨道相机写回 mr 主视口的 ViewportView——拾取射线与
//      渲染画面共用同一套 lookAtRH + perspectiveRH_ZO 约定；
//   5. worldGeneration 变化（重新装载）时重建缓存、清空显示层重命名与选中；
//      结构编辑（复制/删除）走 refreshTree()，节点表 append-only 不换代。
//
// 重命名是显示层 override（mr 无 mr_entity_rename，库符号冻结）；锁定是
// 宿主侧状态（不可拾取 + 行灰显），可见性走 mr_entity_set_visible。

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <vgui/vgui.h>

namespace mr {
	class Renderer;
	struct Viewport;
}

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}
class structure_editor;

class outliner_bridge
{
public:
	outliner_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, vgui_context* ui);
	~outliner_bridge();

	outliner_bridge(const outliner_bridge&) = delete;
	outliner_bridge& operator=(const outliner_bridge&) = delete;

	// 安装 scene source、拾取回调与各 handler；在 shell.build() 之后调用。
	void wire();

	// 每帧调用（渲染前）：相机写回主视口 + worldGeneration 轮询。
	// selftestPick 置真时，首次检测到场景装载就做一次中心射线自测并打日志。
	void tick(mr::Viewport& mainViewport, bool selftestPick);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

	// 显示名（override → 场景名 → "Node N"）；Inspector 的 Name 行读它。
	std::string displayName(std::uint64_t id) const;
	// 显示层 override 原文（无 override 返回空）——场景序列化的存/取用。
	std::string displayOverride(std::uint64_t id) const
	{
		const auto it = nameOverrides_.find(id);
		return it != nameOverrides_.end() ? it->second : std::string();
	}
	// E06：显示层 override 的外部维护——Add Empty 命名、Delete 撤销迁移。
	void setDisplayName(std::uint64_t id, const std::string& name);
	void clearDisplayName(std::uint64_t id);
	// 锁（宿主侧状态）的读取与恢复——场景序列化用。
	bool isLocked(std::uint64_t id) const { return locked_.count(nodeFromId(id)) != 0; }
	void restoreLock(std::uint64_t id, bool locked);

	// E04：重命名/可见性/结构编辑（复制、删除）之后触发；main.cpp 把它接到
	// inspector_bridge::refreshGrid()，E05 的 gizmo 拖拽走同一入口。
	using mutation_hook = std::function<void()>;
	void set_mutation_hook(mutation_hook hook) { mutationHook_ = std::move(hook); }

	// E06：右键 new_child/duplicate/remove 委托给 structure_editor（命令栈 +
	// 拒绝提示）；未设置时保持 E03 内联行为。
	void set_structure_facade(structure_editor* facade) { facade_ = facade; }

	// v1.1：外部（scene_document 快照应用）改完引擎结构后调用——重建行缓存
	// + 树投影 + mutation 钩子。任何打到过期投影的行 UI 调用都会落空。
	void refreshAfterStructureChange();

private:
	// vgui object_id = mr 节点索引 + 1（vgui 0 = invalid，而节点 0 合法）。
	static std::uint64_t idFromNode(std::size_t node) { return node + 1; }
	// 无效返回 0（= invalid_object），调用方按 invalid 处理。
	static std::size_t nodeFromId(std::uint64_t id) { return id ? std::size_t(id - 1) : ~std::size_t(0); }

	// 重建 roots_/children_/lightNodes_ 缓存并刷新树投影；generation 轮询
	// 与结构编辑（复制/删除）都走这里。
	void refreshTree();
	// generation 变化：缓存重建 + 显示层状态作废 + 选中清空 + 相机取景。
	void onGenerationChanged();
	void syncVisibilityFlags();

	bool hasNode(std::uint64_t id) const;
	bool nodeVisible(std::size_t node) const;      // 节点自身开关
	bool nodeEffectiveVisible(std::size_t node) const; // 含祖先
	bool nodeLocked(std::size_t node) const;
	bool nodeHasGeometry(std::size_t node) const;   // 子树有图元（包围盒非退化）

	void notifyMutation();

	void buildIcons();
	void destroyIcons();

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	vgui_context* ui_ = nullptr;

	std::uint64_t generation_ = 0;          // 上次见到的 worldGeneration
	std::vector<std::size_t> roots_;        // in-scene 且 parent < 0，表序
	std::unordered_map<std::size_t, std::vector<std::size_t>> children_;
	std::unordered_set<std::size_t> lightNodes_;
	std::unordered_map<std::uint64_t, std::string> nameOverrides_;
	std::unordered_set<std::size_t> locked_;
	mutation_hook mutationHook_;
	structure_editor* facade_ = nullptr;

	// 程序生成 16x16 图标（无外部资源），vgui 纹理归 vgui 上下文。
	vgui_texture* iconCube_ = nullptr;
	vgui_texture* iconEmpty_ = nullptr;
	vgui_texture* iconLight_ = nullptr;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
};
