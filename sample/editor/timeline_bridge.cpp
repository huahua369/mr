// sample/editor/timeline_bridge.cpp — E08 Timeline 与动画（实现见头文件）

#include "timeline_bridge.h"

#include "outliner_bridge.h"

#include "core/log.h"
#include "gpu/ledger.h"

#include <vgui/editor/command_stack.h>
#include <vgui/editor/editor_context.h>
#include <vgui/editor/editor_shell.h>
#include <vgui/editor/timeline_view.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace {

namespace kit = vgui_editor_kit;

constexpr double kFrameRate = 30.0;

// 轨道色板（0xAARRGGBB）。
constexpr vgui_color kTrackColors[] = {
    0xFF5FA8FF, 0xFFD9A441, 0xFF7FD97F, 0xFFE57373,
    0xFFB48EE5, 0xFF64C8C8, 0xFFE5A8B8, 0xFFA8C864,
};

} // namespace

// -------------------------------------------------------------------------

timeline_bridge::timeline_bridge(mr::Renderer& renderer,
    kit::editor_shell& shell, kit::editor_context& context,
    outliner_bridge& outliner)
    : renderer_(renderer)
    , shell_(shell)
    , context_(context)
    , outliner_(outliner)
{
}

void timeline_bridge::wire()
{
    kit::timeline_view& timeline = shell_.timeline();
    // 关键帧是只读标记（计划口径），不接命令栈——locked 轨道 kit 本就拒绝
    // 编辑，这里再断开 undo 记录，杜绝假命令进栈。
    timeline.set_command_stack(nullptr);

    // scrub（含 Home/End/←→ 的 playhead 变化）→ 引擎 seek；越界由引擎按
    // 循环模式包装。静止帧的 set_playhead 镜像走不到这个分支（时间相同）。
    timeline.set_playhead_listener([this](double time)
    {
        const std::uint64_t selected = context_.selection();
        std::size_t boundClip = 0;
        if (selected != 0 && renderer_.entityClipBound(selected - 1, boundClip))
        {
            renderer_.seekEntityClip(selected - 1, float(time));
            return;
        }
        if (std::fabs(float(time) - renderer_.animationTime()) > 1e-4f)
            renderer_.seekAnimation(float(time));
    });

    // 播放/循环 UI → 引擎。程序化同步（syncPlaybackFromEngine）期间抑制回
    // 写，否则引擎侧改动会被 listener 翻回去。
    timeline.set_change_listener([this]
    {
        if (syncingTimeline_)
            return;
        const kit::timeline_view& timeline = shell_.timeline();
        const std::uint64_t selected = context_.selection();
        std::size_t boundClip = 0;
        if (selected != 0 && renderer_.entityClipBound(selected - 1, boundClip))
        {
            float speed = 1.0f;
            bool paused = false, loop = true;
            renderer_.entityClipPlayback(selected - 1, speed, paused, loop);
            renderer_.setEntityClipPlayback(selected - 1, speed,
                !timeline.playing(), timeline.loop());
            return;
        }
        renderer_.setAnimationPaused(!timeline.playing());
        renderer_.setAnimationLoop(timeline.loop());
    });
}

// ---- 轨道重建（只读标记）----------------------------------------------

void timeline_bridge::rebuildTracks()
{
    kit::timeline_view& timeline = shell_.timeline();
    timeline.clear_tracks();

    if (!renderer_.hasAnimation())
    {
        timeline.set_duration(1.0);
        return;
    }

    const mr::asset::Animation& clip =
        renderer_.scene().animations[renderer_.animationIndex()];

    // channels 按 node 分组，键时刻取并集；value = 通道类型序号（只读标记
    // 的展示值，不参与采样）。
    std::map<std::size_t, std::map<double, int>> grouped;
    for (const mr::asset::AnimationChannel& channel : clip.channels)
    {
        if (channel.node < 0)
            continue;
        const std::size_t node = std::size_t(channel.node);
        auto& keyframes = grouped[node];
        for (float time : channel.sampler.times)
            keyframes.insert({double(time), int(channel.path)});
    }

    int index = 0;
    for (const auto& [node, keyframes] : grouped)
    {
        kit::timeline_track track;
        track.name = outliner_.displayName(node + 1);
        track.locked = true; // kit 拒绝 locked 轨道上的编辑
        track.color = kTrackColors[index % int(sizeof(kTrackColors) / sizeof(kTrackColors[0]))];
        for (const auto& [time, path] : keyframes)
        {
            kit::timeline_keyframe keyframe;
            keyframe.time = time;
            keyframe.value = double(path);
            track.keyframes.push_back(std::move(keyframe));
        }
        timeline.add_track(std::move(track));
        ++index;
    }

    timeline.set_duration(renderer_.animationDuration());
    timeline.set_frame_rate(kFrameRate);
    syncPlaybackFromEngine();
}

// 引擎 → timeline 的播放态同步（Inspector 行、Play 模式等引擎侧改动）+
// playhead 镜像。全程 syncingTimeline_ 抑制 listener 的引擎回写——镜像每
// 帧触发 notify_change，不抑制的话 listener 会在停止后把引擎翻回播放。
void timeline_bridge::syncPlaybackFromEngine()
{
    kit::timeline_view& timeline = shell_.timeline();
    syncingTimeline_ = true;
    if (renderer_.animationPaused() || renderer_.animationSpeed() <= 0.0f)
        timeline.pause();
    else
        timeline.play();
    timeline.set_loop(renderer_.animationLoop());
    timeline.set_playhead(renderer_.animationTime());
    syncingTimeline_ = false;
}

// ---- 每帧 --------------------------------------------------------------

void timeline_bridge::tick(float delta, bool selftestTimeline, bool selftestClips)
{
    selftestPending_ = selftestPending_ || selftestTimeline;
    clipsPending_ = clipsPending_ || selftestClips;

    const std::uint64_t generation = renderer_.worldGeneration();
    if (generation != seenGeneration_)
    {
        seenGeneration_ = generation;
        rebuildTracks();
    }

    // 引擎是唯一时钟：paused / speed≤0 / 循环包装都在 advanceAnimation 里
    //（v1.2 起槽时钟也在其中推进）。playhead 镜像单向（引擎 → timeline），
    // 全程抑制 listener 回写。
    renderer_.advanceAnimation(delta);
    syncPlaybackFromEngine();

    // v1.2：选中实体绑定 clip 时，timeline 镜像该实体的槽时钟。
    const std::uint64_t selected = context_.selection();
    if (selected != 0)
    {
        std::size_t boundClip = 0;
        if (renderer_.entityClipBound(selected - 1, boundClip))
        {
            float slotTime = 0.0f;
            float speed = 1.0f;
            bool paused = false, loop = true;
            renderer_.entityClipTime(selected - 1, slotTime);
            renderer_.entityClipPlayback(selected - 1, speed, paused, loop);
            syncingTimeline_ = true;
            shell_.timeline().set_playhead(slotTime);
            shell_.timeline().set_loop(loop);
            if (paused)
                shell_.timeline().pause();
            else
                shell_.timeline().play();
            syncingTimeline_ = false;
        }
    }

    // 引擎侧外部改动（Inspector 的 Paused/Speed 行、E10 的 Play/Stop）反向
    // 同步 timeline 播放态；mismatch 才调（内部抑制 listener 回写）。
    kit::timeline_view& timeline = shell_.timeline();
    const bool enginePlaying = !renderer_.animationPaused()
        && renderer_.animationSpeed() > 0.0f;
    if (enginePlaying != timeline.playing())
        syncPlaybackFromEngine();

    if (selftestPending_ && !selftestDone_ && renderer_.worldGeneration() != 0)
    {
        selftestDone_ = true;
        runSelftest();
    }

    if (clipsPending_ && !clipsDone_ && renderer_.worldGeneration() != 0)
    {
        if (!renderer_.hasAnimation())
        {
            mr::logInfo("selftest clips: fixture has no animation clip — nothing to verify");
            clipsDone_ = true;
        }
        else
            runClipsSelftest();
    }
}

// ---- --selftest-clips：双实体各自绑定不同 clip、各自时钟 ----------------

void timeline_bridge::runClipsSelftest()
{
    // 找两个被动画通道命中的在场景节点（showcase 的 clip 驱动多个节点）。
    std::vector<std::size_t> animated;
    for (const mr::asset::AnimationChannel& channel :
        renderer_.scene().animations.front().channels)
        if (channel.node >= 0 && renderer_.scene().nodes[channel.node].inScene
            && std::find(animated.begin(), animated.end(),
                   std::size_t(channel.node)) == animated.end())
            animated.push_back(std::size_t(channel.node));
    if (animated.size() < 2 || renderer_.scene().animations.size() < 2)
    {
        mr::logInfo("selftest clips: need 2 animated nodes and 2 clips — got %d/%d",
            int(animated.size()), int(renderer_.scene().animations.size()));
        clipsDone_ = true;
        return;
    }
    const std::size_t nodeA = animated[0];
    const std::size_t nodeB = animated[1];

    if (!renderer_.bindEntityClip(nodeA, 0) || !renderer_.bindEntityClip(nodeB, 1))
    {
        mr::logInfo("selftest clips: bind refused");
        clipsDone_ = true;
        return;
    }
    auto sampleWorld = [&](std::size_t node, std::vector<float>& out)
    {
        mr::NodeSnapshot snapshot;
        out.clear();
        if (renderer_.nodeSnapshot(node, snapshot))
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    out.push_back(snapshot.world[r][c]);
    };

    const float halfA = renderer_.scene().animations[0].duration * 0.5f;
    const float halfB = renderer_.scene().animations[1].duration * 0.5f;
    std::vector<float> a0, aMid, a0Again, b0, bMid;
    renderer_.seekEntityClip(nodeA, 0.0f);
    sampleWorld(nodeA, a0);
    renderer_.seekEntityClip(nodeA, halfA);
    sampleWorld(nodeA, aMid);
    renderer_.seekEntityClip(nodeA, 0.0f);
    sampleWorld(nodeA, a0Again);
    renderer_.seekEntityClip(nodeB, 0.0f);
    sampleWorld(nodeB, b0);
    renderer_.seekEntityClip(nodeB, halfB);
    sampleWorld(nodeB, bMid);

    const bool aMoves = a0 != aMid;
    const bool aDeterministic = a0 == a0Again;
    const bool bMoves = b0 != bMid;
    const bool independent = a0 != b0;
    mr::logInfo("selftest clips: A(node %d clip0) moves=%d deterministic=%d | B(node %d clip1) moves=%d | independent=%d",
        int(nodeA), int(aMoves), int(aDeterministic), int(nodeB), int(bMoves),
        int(independent));

    std::vector<float> aBound;
    renderer_.seekEntityClip(nodeA, halfA);
    sampleWorld(nodeA, aBound);
    renderer_.unbindEntityClip(nodeA);
    std::vector<float> aUnbound;
    sampleWorld(nodeA, aUnbound);
    mr::logInfo("selftest clips: unbind A -> pose changed=%d (global clip takes over)",
        int(aBound != aUnbound));

    const bool ok = aMoves && aDeterministic && bMoves && independent;
    mr::logInfo("selftest clips: %s | ledger %d live", ok ? "PASS" : "FAIL",
        mr::gpu::liveResourceCount(nullptr));
    clipsDone_ = true;
}

// ---- --selftest-timeline ------------------------------------------------

void timeline_bridge::runSelftest()
{
    if (!renderer_.hasAnimation())
    {
        mr::logInfo("selftest timeline: fixture has no animation clip — nothing to verify");
        return;
    }

    const float duration = renderer_.animationDuration();
    mr::logInfo("selftest timeline: clip '%s' duration %.3f s | %d track(s) | ledger %d live",
        renderer_.animationName().c_str(), double(duration),
        int(shell_.timeline().track_count()), mr::gpu::liveResourceCount(nullptr));

    // seek 中点（引擎按循环模式包装，duration 内的值原样落位）。
    renderer_.seekAnimation(duration * 0.5f);
    mr::logInfo("selftest timeline: seek mid -> time=%.4f (expected %.4f)",
        double(renderer_.animationTime()), double(duration * 0.5f));

    // 暂停冻结：两次 advance 时间不动；恢复后前进。
    renderer_.setAnimationPaused(true);
    renderer_.advanceAnimation(1.0f / 60.0f);
    renderer_.advanceAnimation(1.0f / 60.0f);
    const float frozen = renderer_.animationTime();
    mr::logInfo("selftest timeline: paused advance x2 -> time=%.4f (expected %.4f)",
        double(frozen), double(duration * 0.5f));
    renderer_.setAnimationPaused(false);
    renderer_.advanceAnimation(1.0f / 60.0f);
    mr::logInfo("selftest timeline: resumed advance -> time=%.4f (expected >%.4f)",
        double(renderer_.animationTime()), double(frozen));

    // scrub 路径：timeline set_playhead → playhead_listener → 引擎 seek。
    shell_.timeline().set_playhead(duration * 0.25);
    mr::logInfo("selftest timeline: scrub to quarter -> engine time=%.4f (expected %.4f)",
        double(renderer_.animationTime()), double(duration * 0.25f));

    mr::logInfo("selftest timeline: done | ledger %d live",
        mr::gpu::liveResourceCount(nullptr));
}
