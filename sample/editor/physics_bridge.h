// sample/editor/physics_bridge.h — v1.3 物理接入（编译期双形态）
//
// M10-02 冻结契约的编辑器落地：物理世界归宿主（本桥自建 Jolt
// PhysicsSystem），固定步长 dt 只来自 Play 模式的 tick 循环。v1.5 起
// 逐 tick 的体位姿经 setEntityRuntimeTransform 写进**运行期姿态层**——
// 编辑 TRS 一个字节不动（flushRuntimeWrites 同帧折叠进绘制姿态）：
//   * 一体一节点：只挂根节点 + 单位缩放；形状 = 子树世界包围盒的保守盒
//     （v1 简化：非网格碰撞体）；
//   * clip 驱动过滤：子树含通道目标节点的根不建体（M10-02 行 7）；
//   * Stop = 引擎清运行期姿态层——编辑姿态按构造自动恢复（Unity 数据
//     语义），无需任何基线回写；基线记录只用于体心 delta 换算。
//
// 编译期双形态：MR_PHYSICS_JOLT=ON 时 MR_EDITOR_PHYSICS=1、链接 Jolt::Jolt，
// pimpl 持有真实世界；OFF 时全 stub（默认 OFF 树的许可普查不动——feature
// 的设计意图）。两形态的公开 API 完全一致。

#pragma once

#include <cstdint>
#include <string>

namespace mr {
	class Renderer;
}
namespace vgui_editor_kit {
	class editor_context;
	class editor_shell;
}
class outliner_bridge;

class physics_bridge
{
public:
	physics_bridge(mr::Renderer& renderer, vgui_editor_kit::editor_shell& shell,
		vgui_editor_kit::editor_context& context, outliner_bridge& outliner);
	~physics_bridge();

	physics_bridge(const physics_bridge&) = delete;
	physics_bridge& operator=(const physics_bridge&) = delete;

	// MR_PHYSICS_JOLT=ON 构建为 true。
	bool available() const;

	// Play 模式边界：启动建世界（枚举合格根节点 + 读基线做 delta 换算基准）
	// 并开启运行期姿态层；停止拆世界并清层（编辑姿态按构造恢复）。
	bool playStart();
	void playStop();

	// 每个固定步长调用一次（M9 顺序：系统 → 动画 → 折叠）。
	void playTick(float fixedDt);

	// 自检/诊断读数（Node 仅统计动态体）。
	int debugBodyCount() const;
	std::uint64_t debugFirstBodyNode() const;
	std::string debugLine() const;

private:
	struct Impl;
	Impl* impl_ = nullptr; // OFF 构建为空
};
