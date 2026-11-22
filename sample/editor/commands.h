// sample/editor/commands.h — E06 结构编辑：Add Empty / Duplicate / Delete 的
// 命令栈封装 + 拒绝三层提示（toast / status / console）
//
// 结构编辑唯一入口是 structure_editor：引擎调用 → 成功推命令（function_command
// + 共享状态，undo/redo 走 old→current id 映射）+ 结构变更钩子（outliner
// scene_changed、Inspector 刷新、账本 log）；失败按 asset_browser 形态三层
// 提示、节点不创建。拖拽 reparent 不经这里——kit 的 "Move node" 命令记
// undo，宿主 move_handler 只执行（见 outliner_bridge）。
//
// 撤销口径（计划 E06-4）：Add Empty 撤销 = 删新节点；Duplicate 撤销 = 删复制
// 根；Delete 撤销 = 按快照重 add（TRS/可见/父子/显示名，图元/灯/锁定不可恢
// 复——引擎墓碑无反向原语）；节点 id 在重 add 后会变，命令内做映射。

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

class structure_editor
{
public:
	structure_editor(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, outliner_bridge& outliner,
		vgui_context* ui);

	// Add Empty：parent 传 0（invalid）挂根；成功选中并返回 true。
	bool addEmpty(std::uint64_t parent);
	// Duplicate：顶层去重后逐个复制；蒙皮/morph 子树逐节点拒绝（节点不创建）。
	bool duplicate(const std::vector<std::uint64_t>& ids);
	// Delete：顶层过滤后整棵墓碑；undo 按快照重建结构。
	bool remove(const std::vector<std::uint64_t>& ids);
	// v1.5 Play 联锁：Play 中结构命令拒绝（节点索引是物理体与运行期姿态层的
	// 寻址键，换代会让它们悬空）。Deviation vs Unity「允许但丢弃」：直接拒绝。
	void set_play_locked(bool locked) { playLocked_ = locked; }
	bool play_locked() const { return playLocked_; }

	// --selftest-structure：add → move → duplicate → remove → 逐步 undo 的
	// 无头全链路；morph 夹具（--model morph_showcase.glb）下增加拒绝臂。
	void tick(bool selftestStructure);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

private:
	struct node_snapshot
	{
		std::uint64_t id = 0;        // object_id（节点索引 + 1）
		std::uint64_t parent = 0;    // 0 = 根
		mr::EntityTransform trs;
		bool visible = true;
		std::string name;            // 显示层名（override 或场景名）
	};

	bool topMost(const std::vector<std::uint64_t>& ids,
		std::vector<std::uint64_t>* out) const;
	void snapshotSubtree(std::uint64_t root, std::vector<node_snapshot>* out) const;
	void reportRejection(const std::string& message);
	void afterChange(const char* what);
	void runSelftest();

	// Delete 撤销重 add 会发新 id；栈里更早的命令（如 Duplicate 的 undo）要
	// 删的是「同一个逻辑子树现在的 id」——全栈共享 old→current 映射，创建
	// 节点的命令写入，删除类命令先解析再动手。
	std::uint64_t resolveId(std::uint64_t id) const;
	std::size_t inSceneCount() const;

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	outliner_bridge& outliner_;
	vgui_context* ui_ = nullptr;

	std::unordered_map<std::uint64_t, std::uint64_t> idRemap_;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
	bool playLocked_ = false;
};
