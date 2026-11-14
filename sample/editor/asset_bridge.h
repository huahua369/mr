// sample/editor/asset_bridge.h — E07 Asset 浏览器与多源装载
//
// ASSETS 面板由宿主供数（kit 无内置扫描器）：三个虚拟目录
//   world   已装载源（worldSourceInfo / scene().sources，type="Source"，
//           右键 remove → removeWorldSource，等下一代刷新）
//   models  assets/models 下的 .glb/.gltf（type="Model"，可拖出装载）
//   textures assets/textures 常见纹理（type="Texture"）
//
// 装载 = addWorldSource(path)（异步）：outId 立即返回，整表重合并落地后
// worldGeneration++、全部实体 id 作废。挂载父节点用 (sourceId, 源内偏移)
// 跨代追踪，落地后对源内根节点逐个 reparentEntityNode 挂到父下（引擎装载
// 路径无 parent 参数，根节点恒落场景根）。
//
// 拖放：outliner 资产行拖到某行 = 以该行为父挂载（asset_drop_handler）；
// 浏览器行拖到视口 = 挂根装载（viewport drop_listener，asset kind）；OS 文
// 件拖到 ASSETS 面板根 = import_handler 装载（kit 视口 drop target 不认
// files，v0 不改子模块）。

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "render/renderer.h"

#include <vgui/editor/asset_browser.h>
#include <vgui/vgui.h>

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}

class asset_bridge
{
public:
	asset_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, vgui_context* ui,
		std::string assetRoot);

	void wire();

	// 每帧：generation 轮询（命令栈清空 + 浏览器 reload）+ 装载状态机 +
	// --selftest-asset 闭环。
	void tick(bool selftestAsset);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }

private:
	// 跨代节点追踪：world 重合并后 id 全变，按 (sourceId, 源内偏移) 还原。
	struct tracked_node
	{
		std::uint32_t sourceId = 0;
		std::uint32_t offset = 0;
		bool valid = false;
	};

	tracked_node trackNode(std::uint64_t id) const;
	std::uint64_t resolveTracked(const tracked_node& track) const;
	std::vector<std::uint64_t> sourceRoots(std::uint32_t sourceId) const;

	bool mountSource(const std::string& path, tracked_node parent);
	void handleGenerationChanged();
	void runSelftest();

	// 浏览器虚拟目录
	bool navigate(const std::string& pathId,
		vgui_editor_kit::asset_browser::asset_directory* out) const;
	std::string pathForAsset(const std::string& name) const;
	void report(const std::string& message, bool error);
	std::size_t inSceneCount() const;

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	vgui_context* ui_ = nullptr;
	std::string assetRoot_;

	std::unordered_map<std::string, std::string> modelPaths_; // 文件名 → 全路径

	// 装载状态机
	enum class mount_state { idle, waiting };
	mount_state mountState_ = mount_state::idle;
	std::string mountPath_;
	tracked_node mountParent_;
	std::uint32_t mountSourceId_ = 0;
	std::uint64_t requestGeneration_ = 0;
	std::uint64_t seenGeneration_ = 0;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
	int selftestStep_ = 0;
	std::uint32_t selftestSourceId_ = 0;
	tracked_node selftestTrack_;
};
