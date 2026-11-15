// sample/editor/timeline_bridge.h — E08 Timeline 与动画
//
// 引擎是唯一时钟：编辑器不调 mr_begin_frame（beginHostFrame 只泵异步装载），
// 动画时间只在宿主调 advanceAnimation(delta) 时前进（引擎内部处理 paused/
// speed≤0/loop 包装）。本桥每帧推进引擎时间，再把 animationTime() 镜像到
// timeline 的 playhead（kit 注释：external clock authoritative）：
//   * scrub（playhead_listener）→ seekAnimation——越界由引擎按循环模式包装；
//   * timeline 的播放/循环 UI（change_listener）→ setAnimationPaused/Loop；
//   * Inspector 的 Speed/Paused 行等引擎侧改动 → tick 里反向同步 timeline
//     播放态（mismatch 才调，避免与 change_listener 互搏）。
//
// 轨道 = 活动 clip 的 channels 按 node 分组（每节点一条、locked = true 的
// 只读关键帧标记——kit 会拒绝 locked 轨道上的编辑；关键帧时刻 = 该节点全部
// 通道键时刻并集，value = 通道类型序号）。计划里的 mr_entity_clip_* 是逐实
// 体 API，未实现——评估文档裁定全局单 clip 口径；切 clip 需重装载。

#pragma once

#include <cstdint>
#include <vector>

#include "render/renderer.h"

namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}
class outliner_bridge;

class timeline_bridge
{
public:
	timeline_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, outliner_bridge& outliner);

	void wire();

	// 每帧：引擎时钟推进 + playhead 镜像 + generation 轮询（轨道重建）。
	// 选中实体有 clip 绑定时（v1.2），playhead/scrub/播放态驱动该实体的槽；
	// 否则驱动全局时钟（现状）。
	void tick(float delta, bool selftestTimeline, bool selftestClips);

	// --selftest-* 的串行推进用：本桥的自检是否已完成（或本就未请求）。
	bool selftestFinished() const { return selftestDone_; }
	bool clipsFinished() const { return clipsDone_; }

private:
	void rebuildTracks();
	void syncPlaybackFromEngine();
	void runSelftest();

	mr::Renderer& renderer_;
	vgui_editor_kit::editor_shell& shell_;
	vgui_editor_kit::editor_context& context_;
	outliner_bridge& outliner_;

	std::uint64_t seenGeneration_ = 0;
	// kit 的 change_listener 对程序化 pause()/play() 同样触发——置位期间
	// 抑制「timeline → 引擎」回写，否则双向同步互搏（E10 停止后复播的根因）。
	bool syncingTimeline_ = false;

	bool selftestPending_ = false;
	bool selftestDone_ = false;
	void runClipsSelftest();

	bool clipsPending_ = false;
	bool clipsDone_ = false;
	int clipsStep_ = 0;
	std::vector<float> clipsBaseline_; // 绑定时刻的世界矩阵采样（平展）
};
