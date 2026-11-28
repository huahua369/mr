# MR 场景编辑器规划

> 状态：**v0 全部里程碑（E01–E10）已落地**（E01–E02 2026-11-13、E03–E10 2026-11-14，见 `docs/implementation-checklist.md` 的 E01–E10 各节）；**v1.1 场景序列化、v1.2 逐实体动画、v1.3 物理接入、v1.4 glTF 回写导出、v1.5 pose 级 Scene/Game 分离、v1.6 每视口姿态、v1.6.1 Play 中编辑解锁、v1.6.2 fontconfig 配置探针已落地**（2026-11-15/18/22/28，v1.2 引擎公共面 106 → 110 符号，其余库侧零符号变化；v1.6.x 链收尾验证 2026-11-28 全绿——首个动画夹具合跑 + 62 门静态审计，见台账收尾节）。本文是 editor exe 的顶层设计，覆盖里程碑切分、模块边界、关键数据流和验证口径；已无未落地的 v1 注册方向，剩余为手工验收项（交互手感、第三方 glTF 查看器校验 v1.4 导出、SDK 布局实机）与按需项（M19-01 `mr_pose_*` C ABI 批次，待外部宿主提出），登记细节见台账各节「没证明 / 限制」。
>
> 前置：仓库树（M17-01 之后）、`docs/editor-runtime-reassessment-2026-11-12.md`、`include/mr/mr.h`、`external/vgui/docs/editor_roadmap.md`。

---

## 1. 目标与边界

### 1.1 要做什么

新建一个独立 exe **`mr_editor`**（工作副本：`sample/editor/`），提供一个类似 Unity 的场景编辑器 MVP，功能覆盖：

| Unity 面板 | mr_editor 对应 | 数据来源 |
|---|---|---|
| 菜单栏 / 工具栏 / 状态栏 | vgui editor_shell + toolbar + menubar | vgui 内置 |
| 场景视图（Scene View） | mr viewport × vgui viewport 组件 | mr 渲染 + vgui UI 覆盖 |
| 层级视图（Hierarchy） | mr entity 表 + vgui outliner | mr C ABI 内省 |
| Inspector | mr entity/material/light 参数 + vgui property_grid | mr C ABI getter / setter |
| Project / 资产浏览器 | 文件系统 + vgui asset_browser | 宿主文件扫描 |
| Game 视图 | 第二个 mr viewport（可切换渲染目标） | 同 Scene View |
| 动画窗口 | mr clip 控制 + vgui timeline | mr C ABI |
| Transform Gizmo | mr overlay lines + vgui gizmo 组件（平移/旋转/缩放） | mr 渲染 + vgui 输入 |
| 撤销 / 重做 | vgui command_stack | 宿主命令语义 + mr C ABI 调用 |
| 场景保存 / 打开 | 宿主序列化（glTF 或自有格式） | 宿主负责，mr 库只读 |

### 1.2 明确不做

沿用 `editor-runtime-reassessment-2026-11-12.md` 的边界判定：

- **mr 库侧**：不新增符号，只消费现有公共面（M17-01 的结构编辑 + M11 的 viewport/拾取/gizmo/精灵/材质因子，已满足编辑器后端）。
- **宿主不做**：动态拾取（蒙皮/morph 后 BVH 重烘）、纹理热替换、着色器热重载、物理求解器、骨骼级/顶点级拾取。这些是 v1 非目标。
- **跨平台**：只支持 Windows（D3D12）。Vulkan/Linux/Metal 留到后续里程碑。
- **场景序列化**：v0 只做 glTF 装载 + 运行期编辑、不做完整"另存为"。撤销/重做走 vgui command_stack 但不持久化命令日志。

### 1.3 技术栈

| 层 | 选型 | 版本 / 来源 |
|---|---|---|
| 宿主语言 | C++17 | 与 sample/app/main.cpp 同 |
| GUI 套件 | vgui editor_kit | git submodule @ `external/vgui` |
| 渲染后端 | mr C ABI | `mr.lib`（静态 CRT，与 sample/app 同链接方式） |
| 窗口 / 事件 | SDL3 | mr_core 已链接 `SDL3::SDL3`，vgui 自带 SDL3 后端 |
| 构建 | CMake + vcpkg x64-windows-static | 与主工程同 `CMAKE_MSVC_RUNTIME_LIBRARY` |
| 序列化（v0） | nlohmann/json（vcpkg） | 场景快照 JSON + glTF 导出占位 |

**为什么 vgui？**
`vgui_game_editor.cpp` 就是现成的场景编辑器 dogfood —— dock 布局、outliner（含拖放改父子、行内重命名）、property_grid（类型化 + 命令栈集成）、viewport（相机导航、点击/框选、gizmo、网格、HDR/MSAA）、timeline、asset_browser、command_stack（撤销/重做）、shell（File New/Open/Save）全部有实现。我们做的是把它的 `phase0_renderer` 替换成 mr 库调用、把玩具 `game_scene` 数据模型替换成 mr C ABI 内省。

---

## 2. 架构

### 2.1 整体分层

```
┌──────────────────────────────────────────────────────┐
│                  mr_editor.exe（宿主）                │
│                                                      │
│  ┌───────────┐  ┌────────────┐  ┌──────────────────┐  │
│  │ editor    │  │ command    │  │ scene_document   │  │
│  │  shell    │  │ dispatcher │  │（数据模型 / 序列化）│  │
│  └─────┬─────┘  └─────┬──────┘  └────────┬─────────┘  │
│        │              │                  │            │
│  ┌─────┴──────────────┴──────────────────┴─────────┐  │
│  │                    glue layer                    │  │
│  │  mr_context + vgui_context + event bridge         │  │
│  └────────────────┬────────────────────┬───────────┘  │
│                   │                    │              │
│  ┌────────────────┴────────┐  ┌───────┴──────────┐   │
│  │        mr_core.lib       │  │   vgui.lib +    │   │
│  │  （渲染 / 资源 / 物理接线）│  │   vgui_editor  │   │
│  └──────────────────────────┘  └─────────────────┘   │
└──────────────────────────────────────────────────────┘
```

### 2.2 核心数据流

**初始化顺序：**
```
SDL_Init → mr_create(MrDesc{interop.present=HOST})
         → mr_push_event(SDL_EVENT_WINDOW_SHOWN, SDL_WINDOW)
         → vgui_create(SDL_WINDOW)
         → vgui_editor_shell（dock 布局 + menu + toolbar + status）
         → vgui_editor_context + command_stack
         → 创建 viewport FBO（mr viewport 管理）
         → 装载默认场景 glTF
         → 初始化 outliner/property/timeline 数据源
```

**每帧循环：**
```
while (running) {
    // 1. SDL 事件
    while (SDL_PollEvent(&e)) {
        vgui_sdl3_handle(&e);       // → vgui（UI 优先）
        mr_push_event(&e);          // → mr（viewport 输入）
        editor_dispatch(&e);        // → 宿主层（菜单/快捷键）
    }

    // 2. mr tick（固定步长）
    mr_tick(dt);
    mr_render();                     // 视口纹理已在 HOST 模式下由 mr 渲染到自己的 FBO

    // 3. vgui frame
    vgui_begin_frame();
      // dock shell 布局绘制
      // viewport 组件绑定 mr 视口纹理显示（宿主贴图）
      // outliner / property / timeline / asset_browser 数据刷新
    vgui_end_frame();

    // 4. present
    SDL_RenderPresent(renderer);
}
```

**关键设计决策：**
- mr 以 **`MR_PRESENT_HOST`** 模式运行 —— 它只把视口纹理通过 `MrViewportHandle.target` 交出给宿主，由宿主贴图到 vgui viewport 组件上。
- UI 事件路由优先级：**vgui（UI 面板上的事件吞掉）→ mr（视口上的输入）→ 宿主（菜单/快捷键）**。vgui 提供 `vgui_sdl3_handle(event)`，返回 bool 表示是否消费，宿主据此决定是否继续传递给 mr。
- **唯一运行时 SDL 实例**：mr 和 vgui 共用同一个 SDL_Window（主窗口 + SDL_Renderer），符合 mr 库 attached 形态的契约。

### 2.3 撤销 / 重做

v0 走 vgui command_stack 的标准接入方式：
- **类型化命令**（C++ functor 包装 mr C ABI 调用）：
  - `TransformCommand(entity, oldTRS, newTRS)`
  - `SetVisibleCommand(entity, old, new)`
  - `DuplicateCommand(entity → newEntity, parent)`
  - `RemoveCommand(entity → savedSnapshot)`
  - `ReparentCommand(entity, oldParent, newParent)`
  - `SetMaterialParamCommand(entity, param, old, new)`
- **PropertyGrid 批量事务**：多选平移/旋转/缩放用 `begin_batch()`/`end_batch()` 包起来。
- **merge**：连续 Gizmo 拖拽帧合并为一条命令（`begin_batch` + `merge_on_same_type`），拖拽完成时 commit。
- M17-01 新符号（`mr_entity_add` / `mr_entity_duplicate` / `mr_entity_remove` / `mr_entity_reparent`）是结构编辑命令的底层原语。

---

## 3. 里程碑切分

### E01 — 脚手架与集成验证（~3 天）

**目标：** mr + vgui + SDL3 三合一窗口能启动、关闭正确。

**工作：**
1. `sample/editor/` 新建目录，CMakeLists.txt 加入 `add_executable(mr_editor ...)`，链接 `mr_core`、`vgui::vgui`、`vgui::vgui_editor`（待确认 vgui 导出目标名）。
2. vgui 通过 `add_subdirectory(external/vgui)` 接入（检查是否需要 `find_package(nlohmann_json)`）。
3. `MrDesc` 配置：`present = MR_PRESENT_HOST`、`interop.sdl_window = SDL_GetWindowFromID` 后的 handle（与 sample/app 的 attached 形态同）。
4. SDL 主循环 + vgui `vgui_begin_frame()`/`vgui_end_frame()` 空转 100 帧，验证内存账本 0 live。
5. vgui 启动默认 dock shell（中央区域空白）。

**验收：**
- 启动 1 秒、内存账本 `0 live`、无 SDL warning。
- Ctrl+Shift+Q 退出、账本归零。
- CMake 无 warning、CTest 不受影响。

**非工作：** 视口内容、outliner、任何 mr 渲染输出。

---

### E02 — 视口嵌入（~4 天）

**目标：** mr 的渲染输出能显示在 vgui viewport 组件上；至少一个 Scene View 可用。

**工作：**
1. 初始化时 `mr_viewport_create(desc)` 创建 FBO，取得 `MrViewportHandle.target`（SDL_GPUTexture 或 SDL Texture，取决于呈现模式）。
2. vgui viewport 组件的宿主纹理贴图桥接：mr 渲染帧后，把目标纹理传给 vgui（`vgui_viewport_set_host_texture(handle, sdl_texture)` 或等价 API）。
3. Scene View 基础功能：
   - 轨道相机导航（vgui viewport_camera 组件：中键平移、右键旋转、滚轮缩放、F 取景）。
   - 加载 fixture 场景（`test/fixtures/*.gltf`）并渲染出内容。
   - vgui overlay 层绘制网格（`vgui_viewport_grid`）+ 原点轴。
4. 分辨率：FBO 尺寸跟随 vgui viewport resize，`mr_viewport_resize()` + vgui 纹理重建。
5. 多视口：初始化 2 个 viewport（Scene + Game），共用同一个 mr 场景。

**验收：**
- 看到 fixture 场景渲染输出（立方体 + 法线方向正确）。
- 中键平移 / 右键轨道旋转 / F 取景正常。
- resize 不闪烁、账本稳定。
- Scene/Game 双视口同步更新。

---

### E03 — Outliner 与选择同步（~4 天）

**目标：** vgui outliner 显示 mr 场景树；点击视口实体与点击 outliner 双向选中。

**工作：**
1. mr → vgui outliner 数据源桥接（只读，从 `mr_entity_*` getter 拉）：
   - `mr_entity_count` / `mr_entity_children` / `mr_entity_name` / `mr_entity_parent`。
   - 建立 outliner 的 virtual row source（`row_get_child` / `row_get_data` / `row_id_from_index`）。
2. 视口点击：`mr_query_ray()`（鼠标像素 → 射线）→ 命中 → 设置选中集。
3. 选中集：单例 `SelectionState`，outliner 和 viewport 共用，变更时两边同步刷新。
4. outliner 行内重命名（调用 `mr_entity_rename` 若有；否则只在宿主显示层改）；可见/锁定切换按钮。
5. 右键上下文菜单（vgui）：复制、删除、重命名、清空选择。

**验收：**
- outliner 显示完整层级、图标（立方体=有图元、空=纯节点、灯泡=有灯）。
- 视口点击 → outliner 高亮；outliner 点击 → 视口实体叠加描边/高亮。
- 多选（框选 + Ctrl 点选）在 outliner 和视口间一致。

---

### E04 — Inspector 与双向绑定（~5 天）

**目标：** 选中实体的属性在 Inspector 里显示，修改属性立即反映到 mr 渲染。

**工作：**
1. Transform 面板（Vector3 位置/旋转/缩放，Euler 或四元数切换）：
   - 读：`mr_entity_transform`。
   - 写：`mr_entity_set_transform`，带 batch + merge 命令栈。
2. Material 参数面板（color/baseColor/metalness/roughness/emissive/... 全部 19 组因子）：
   - 读：`mr_material_params`。
   - 写：`mr_material_set_params`，property_grid 每行变更立即提交命令。
3. Light 面板（if entity has light：type/color/intensity/range/innerCone/outerCone）：
   - 读/写：`mr_light_*`。
4. 可见性开关：`mr_entity_set_visible`（父子继承）。
5. PropertyGrid 多选批量编辑（同类属性一起改、非同类只读）。
6. 重置按钮：恢复到装载时的默认值（快照在 `scene_document` 里）。

**验收：**
- Inspector 按实体类型显示对应属性组。
- Transform 改数值 → 视口实体立即动。
- 连续拖拽 Gizmo + 同步更新 Inspector 数值面板，松开后合并为一条命令。

---

### E05 — Gizmo（平移/旋转/缩放）（~5 天）

**目标：** Transform Gizmo 能移动/旋转/缩放选中实体，拖拽过程实时反馈，结束后走命令栈。

**工作：**
1. **两种 gizmo 方案二选一**：
   - **vgui viewport_gizmo**：内置 V05（平移）/ V07（旋转环 + 缩放轴 + 统一缩放 + W/E/R 模式切换）。用它的话只需要把选中实体的 world TRS 提供给 gizmo，并接收拖拽结束后的新 TRS。
   - **mr overlay lines 自绘**：用 `mr_overlay_set_lines` 画 gizmo 几何体，输入处理全在宿主。灵活但要自算 3D 手柄拾取。
   - **推荐用 vgui viewport_gizmo**（Phase 0 示例已接好，它的拖拽回调只需要宿主提供物体的世界空间框和相机参数）。
2. Gizmo 交互：
   - `mr_overlay` 画选中实体的 AABB 线框 + 顶点点（复用 M11-05 线列表）。
   - W/E/R 热键切换平移/旋转/缩放。
   - 空格切换世界空间 / 局部空间。
3. 吸附：
   - 平移 1m / 旋转 15° / 缩放 0.1（可配置）。
4. 多选中心：多个实体同时 Gizmo 时，手柄位置是选中集包围盒中心，拖拽后每个实体按相对量运动。

**验收：**
- W → 三轴箭头、E → 三个环、R → 三个轴 + 中央方块、切换流畅。
- 拖拽过程中实体实时跟随。
- Ctrl+Z 撤销到拖拽前状态、Ctrl+Y 重做。

---

### E06 — 结构编辑（M17-01 接入）（~4 天）

**目标：** 能新建空节点、复制子树、删除节点、改父子关系；全部走命令栈。

**工作：**
1. 菜单 + outliner 右键命令：
   - **Add Empty**（空节点）：`mr_entity_add(parent, &index, &name)` → 选中新节点。
   - **Duplicate**：`mr_entity_duplicate(source, &index, &name)` → 选中复制品。
   - **Delete**：`mr_entity_remove(node)` → 同时删其所有子节点（M17-01 自动递归）。
   - **Reparent**：outliner 拖放改父子 → `mr_entity_reparent(node, newParent)`。
2. Outliner 拖放改父子：
   - vgui outliner 的 drag_bridge + 宿主 drop handler，落到有效父节点 → 调 reparent。
3. **拒绝处理**：
   - 复制蒙皮 / morph 图元（M17-01 返回 `MR_ERR_UNAVAILABLE`）→ 属性栏弹提示、节点不创建。
   - 环检测（拖自己做自己的子）→ `MR_ERR_INVALID_ARGUMENT` → 宿主阻止。
   - 场景结构拒绝（装载中、表满）→ 宿主弹 warning。
4. **撤销语义**：
   - Add Empty 撤销 → `mr_entity_remove` 新节点（带父子恢复）。
   - Duplicate 撤销 → `mr_entity_remove` 根节点（子树自动回收）。
   - Remove 撤销 → 需要宿主保存删除前的节点快照（TRS/可见/父子），Add 回去再重新挂。
   - Reparent 撤销 → 反向 reparent。
5. 结构变更后刷新 outliner（vgui tree invalidate）+ 账本检查。

**验收：**
- Outliner 里能 Add / Duplicate / Delete / Drag。
- 复制 morph 夹具 → 拒绝 + 提示。
- 账本 0 live、结构变更后 nodeOrder 正确（MR_CAPI_MANIFEST_TEXT + finishStructuralEdit 已处理，宿主无需额外动作）。
- Ctrl+Z 全链路。

---

### E07 — Asset 浏览器与装载（~3 天）

**目标：** 把 glTF 拖到视口或 asset 浏览器 → 自动装载为新实体组。

**工作：**
1. vgui asset_browser：
   - 文件系统扫描（`assets/models/`、`assets/textures/`）+ 类型过滤。
   - 缩略图（先用占位方块，后续接入 ktx2/png 解码，v0 可以省）。
2. 拖放：
   - 视口悬停接收 SDL3 OS 文件拖入 → `mr_world_load_add("file:///path/to.gltf")`。
   - Outliner 里拖 glTF → 以选中节点为父挂载。
3. 多源装载状态：`mr_world_source_info` 读出已装载来源列表，显示在 Asset Browser。
4. 卸载：右键 asset browser 里的源 → `mr_world_load_remove(source)`。

**验收：**
- 拖 glTF 到视口 → 出现实体组、outliner 刷新。
- source_info 正确报告装载源。

---

### E08 — Timeline 与动画（~3 天）

**目标：** 动画 Clip 选择、播放控制、时间轴 scrub。

**工作：**
1. 选中实体 → Inspector 里显示可用 clip 列表（从 `mr_entity_clip_info` 读）。
2. vgui timeline_view：
   - 时间滑块 → `mr_entity_clip_set_time(entity, t)`（或全局时间）。
   - 播放/暂停/循环/速度控制 → `mr_entity_clip_set_playback`。
   - 关键帧标记（只读，不做编辑）。
3. Game 视图模式：播放时 tick 持续执行，Scene 视图暂停独立。

**验收：**
- fixture 场景带动画的节点：时间轴拖动 → 视口动作同步。
- 暂停 / 单步 / 变速正确。

---

### E09 — 布局持久化 + File 菜单（~2 天）

**目标：** 窗口关闭后重开能恢复 dock 布局；File 菜单基本动作。

**工作：**
1. vgui editor_shell 自带 `save_layout()` / `restore_layout()` 序列化（JSON），落到 `%APPDATA%/mr_editor/layout.json`。
2. File 菜单：
   - **New**：清空当前 world → 重新装载空场景（或保留世界但清空所有 source）。
   - **Open**：弹出原生 dialog → `mr_world_load_add` 系列 → 清除旧 source。
   - **Save / Save As**（占位）：v0 只弹"暂不支持"。
   - **Exit**：账本归零 → 正常退出。

**验收：**
- 调整 dock 布局 → 重启恢复。
- Ctrl+O → 弹文件对话框 → 选中 glTF → 视口更新。

---

### E10 — Game 视图 + Play 模式（~3 天）

**目标：** Scene View（编辑态）和 Game View（播放态）并存；Play 模式下 tick 持续、物理接入。

**工作：**
1. 第二个 mr viewport（Game），与 Scene 共享同一个 `mr_world`。
2. Play / Stop 按钮（Toolbar 里）：
   - Play → `mr_set_tick_params(enable_animation=1, ...)` 开始 tick。
   - Stop → 暂停 tick。
3. **物理**：v0 不接物理求解器（沿用现有边界），Play 模式只演示动画 + tick 系统。Jolt 样例可作为后续参考。

**验收：**
- Scene/Game 双视口同屏、Scene 暂停时 Game 仍在动。
- 账本稳定。

---

## 4. 依赖清单

| 依赖 | 版本 | vcpkg feature | 链接 |
|---|---|---|---|
| SDL3 | 已装 | x64-windows-static | 共享 SDL3.dll（DLL 形态 mr_core）或静态（零 DLL 形态）— **待决定**：editor exe 是宿主，选静态形态更自包含 |
| glm | 已装 | 同上 | mr_core 已链接 |
| KTX::ktx | 已装 | 同上 | mr_core 已链接 |
| draco::draco | 已装 | 同上 | mr_core 已链接 |
| nlohmann-json | 已装？ | 同上 | mr_core 可能未链接，需查 |
| vgui | git submodule | — | add_subdirectory |
| vgui 的依赖 | 需确认 | — | vgui 自带 vcpkg.json |

**SDL3 形态决定：**
- mr_core 静态形态（`Zero-DLL / x64-windows-static`）：mr.exe、mr_tests 用这个。editor exe 如果也用静态，就不需要 SDL3.dll 自包含。
- mr.dll 动态形态（链接 `x64-windows`）：editor 如果用 mr.dll，就需要 SDL3.dll 镜像。

**建议**：editor exe 用静态形态（自包含、分发简单）。vgui 自带 SDL3 后端，它期望 SDL3::SDL3 目标，跟 vcpkg 已装的一致。

---

## 5. 验证口径

每个里程碑结束跑完整构建 + 运行门禁：

| 步骤 | 内容 | 通过条件 |
|---|---|---|
| 构建 | `out/m10-04-build-release.bat` 等价脚本 | 零 warning |
| CTest | 仓库现有 6/6 | 不受影响 |
| 启动 | editor exe 空场景启动 | 1 秒内、账本 0 live |
| 退出 | 正常关闭 | 账本 0 live |
| D3D12 两帧像素确定性 | fixture 场景两跑逐字节 | md5 一致（沿用现有 capture 工具） |
| check_docs | `tools/check_docs.py` | 0 错误 |
| check_licenses | `tools/check_licenses.py` | 0 错误（vgui 需加入许可证普查） |
| 构建大小 | editor exe + 依赖 | ≤ 200 MiB（含 vgui + mr + SDL3 + glm） |

---

## 6. 风险与开放项

| 风险 | 影响 | 缓解 |
|---|---|---|
| vgui 与 mr_core 共用 SDL3 版本冲突（vcpkg 两份） | 启动崩溃或事件不通 | 统一用 vcpkg 的 SDL3::SDL3，vgui CMake 查它的 CMake config |
| vgui 导出目标名不确定（vgui::vgui? vgui_core?） | CMake 集成返工 | 先读 vgui CMakeLists.txt 确认 add_library 名 |
| vgui viewport 组件与 mr viewport FBO 桥接细节 | E02 阻塞 | Phase 0 示例 `phase0_renderer.cpp` 里已有桥接代码，直接照抄改 renderer |
| mr 库不提供场景序列化 | Save 按钮一直占位 | 后续里程碑补 glTF 回写（非 v0 范围） |
| 动态拾取（蒙皮/morph 后） | 角色拾取偏 | v1 非目标，Inspector 改 Transform 不受影响 |
| CMake 行数 / FATAL 断言 / MR_CAPI_SYMBOLS 等静态门禁 | 新增 CMake 行或符号会触发失败 | **editor exe 链接 mr_core 静态库，不进 MR_CAPI_SYMBOLS 列表**（那些都是 mr.dll / C ABI 导出符号），所以 CMake 行数和符号数断言不会变 |

---

## 7. 交付清单（每个里程碑）

| 里程碑 | 新文件 | 验证脚本 |
|---|---|---|
| E01 | `sample/editor/CMakeLists.txt`、`sample/editor/main.cpp` | `out/e01-build.bat`、`out/e01-run.bat` |
| E02 | `sample/editor/viewport_bridge.*` | 两帧像素 md5、resize 稳定性 |
| E03 | `sample/editor/outliner_bridge.*` | outliner 刷新、选中同步 |
| E04 | `sample/editor/inspector_bridge.*` | Transform / Material / Light 面板 |
| E05 | `sample/editor/gizmo_bridge.*` | W/E/R + 撤销 |
| E06 | `sample/editor/commands.*` | 结构编辑全链路 + morph 拒绝 |
| E07 | `sample/editor/asset_bridge.*` | glTF 拖入 |
| E08 | `sample/editor/timeline_bridge.*` | 时间轴 scrub |
| E09 | 同上迭代 | 布局持久化 + File 菜单 |
| E10 | 同上迭代 | Play 模式 + 双视口 |

每个里程碑完成后跑 `check_docs` / `check_licenses`（vgui 许可证普查）+ CTest 回归。
