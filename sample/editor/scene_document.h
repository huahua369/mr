// sample/editor/scene_document.h — v1.1 场景序列化（§2.1 的 scene_document 盒）
//
// 快照 = 已装载源列表 + 全部运行期编辑的完备状态，自有 JSON 格式
//（计划 §1.3 裁定的「场景快照 JSON」；glTF 回写仍占位）：
//   { version, sources[], nodes[{i,p,inScene,trs{t,r,s},visible,name,locked}],
//     materials[{i, 19 因子组}], lights[{i, 5 值}] }
//
// Save：nlohmann JSON 全量倾出（节点表含墓碑；TRS 走 readEditableTransform，
// matrix 编辑节点存分解后的真实值）。Open：读 JSON → requestModelLoad(sources)
//（vector 形态按序合并、resetSources）→ pending-apply 状态机等落地 → 分相
// 应用：A 墓碑移除 → B 运行期追加（old→new 父映射，复用 E06 模式）→
// C 基线 reparent 差分 → D TRS/可见性 diff（matrix 节点先 materialize——
// 快照值即分解值，写回视觉无损）→ E 显示名/锁 → F 材质/灯 diff。
// 应用前形状校验：节点表大小 / in-scene 数 / 源切片总长一致，源文件变过
// 即拒绝（快照与源文件版本绑定的假设）。

#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "render/renderer.h"

#include <vgui/vgui.h>

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}
class outliner_bridge;

class scene_document
{
public:
	scene_document(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, outliner_bridge& outliner,
		vgui_context* ui);

	// 单源世界的装载路径（main 的 currentModel）；Open glTF / file.new 时更新。
	void set_default_source(std::string path) { defaultSource_ = std::move(path); }
	// 自检快照的写出路径。
	void set_selftest_path(std::string path) { selftestPath_ = std::move(path); }

	// File 菜单：写快照；失败经三层提示并返回 false。
	bool save(const std::string& path);
	// File 菜单：读快照并请求装载（落地应用在 tick 状态机里）。
	bool open(const std::string& path);

	// 每帧：pending-apply 状态机 + --selftest-serialize 闭环。
	void tick(bool selftestSerialize);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

	using refresh_hook = std::function<void()>;
	void set_refresh_hook(refresh_hook hook) { refreshHook_ = std::move(hook); }

private:
	void applyPending();
	void applyPendingInner();
	void report(const std::string& message, bool error) const;
	void runSelftest();

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	outliner_bridge& outliner_;
	vgui_context* ui_ = nullptr;
	std::string defaultSource_;
	std::string selftestPath_;

	// pending-apply：等重装载落地后应用快照。
	std::string pendingJson_;
	std::uint64_t requestGeneration_ = 0;
	bool pendingApply_ = false;

	refresh_hook refreshHook_;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
	int selftestStep_ = 0;
	std::uint64_t selftestBaseGen_ = 0;
	std::uint64_t selftestAddedId_ = 0;
	float selftestMetallic_ = 0.0f;
	std::string selftestPathInUse_;
};
