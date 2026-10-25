# 架构分析：mr 3D Renderer

本文是渲染器的技术分析，回答「用什么、怎么分层、数据怎么流动、哪些约定必须先固定、风险在哪里」。具体任务与验收标准见 [实施清单](implementation-checklist.md)，构建细节见 [构建与工具链](build-and-toolchain.md)。

> 状态说明（2026-10-25）：M0 垂直切片、M1 静态 glTF PBR 查看器与 M2 全部十项（方向光阴影、阴影调试、IBL、天空立方图、实例化、OIT、点光/聚光、材质扩展、MSAA 离屏解析、性能与回归）已落地。本文同时记录已实现行为与后续目标；尚未实现的条目以清单勾选状态为准。

## 1. 目标

1. **游戏场景可用**：以 glTF 2.0 作为模型入口，支持 PBR 材质、节点层级、后续动画与蒙皮。
2. **薄而清晰的 GPU 层**：直接使用 SDL3 GPU API，不引入 SDL_Renderer 或其他图形抽象层；把 SDL_GPU 的细节限制在 `gpu` 模块内。
3. **平台可迁移**：Windows D3D12 先行，架构上不写死 D3D12；Vulkan/Metal 是后续里程碑，而不是重写。
4. **性能可度量**：帧预算、GPU 时钟、绘制统计、剔除与批处理从早期就留接口。
5. **渐进交付**：每个里程碑都有可运行、可验证的垂直切片，而不是长期只有基础设施。

### 非目标

- 通用游戏引擎（无 ECS、物理、音频、脚本、网络）。
- 编辑器、场景格式、资产导入 GUI。
- 光追、全局光照、体积渲染。
- 移动端/主机/Web（暂不设计）。

## 2. 功能范围与里程碑

| 能力 | M0 基础 | M1 静态 PBR（MVP） | M2 游戏核心 | M3 动画与规模 | M4 跨平台/发布 |
| --- | --- | --- | --- | --- | --- |
| 窗口/输入/高 DPI/全屏 | ✓ |  |  |  |  |
| SDL_GPU 设备/交换链 | ✓ |  |  |  |  |
| 2 帧在飞/fence 回收 | ✓（2 槽位） |  |  |  |  |
| 着色器离线编译与加载 | DXIL + SPIR-V 校验 |  |  |  | MSL/Metal |
| 深度缓冲/相机 | ✓ | ✓ |  |  |  |
| 视锥剔除 |  | ✓ |  |  |  |
| glTF 静态网格/节点层级 |  | ✓ |  |  |  |
| PBR 金属度-粗糙度贴图 |  | ✓ |  |  |  |
| HDR 中间缓冲 + ACES |  | ✓ |  |  |  |
| 方向光 + 半球环境光 |  | ✓ |  |  |  |
| CPU mip/默认纹理/sampler 缓存 |  | ✓ |  |  |  |
| alphaMask / alpha BLEND / 双面 |  | ✓ |  |  |  |
| 方向光阴影/PCF |  |  | ✓ |  |  |
| 实例化 |  |  | ✓ |  |  |
| 透明排序 |  | ✓（物体级） | ✓（逐像素加权混合 OIT） |  |  |
| IBL（辐照度 + 预过滤镜面 + BRDF LUT） |  |  | ✓ |  |  |
| 天空立方图背景（与 IBL 同源） |  |  | ✓ |  |  |
| KHR_lights_punctual / 点光聚光 |  |  | ✓ |  |  |
| KHR 材质扩展（texture_transform / emissive_strength） |  |  | ✓ |  |  |
| MSAA 离屏解析 |  |  | ✓ |  |  |
| 骨骼动画/变形目标 |  |  |  | ✓ |  |
| Bloom/FXAA |  |  |  | ✓ |  |
| 异步加载/LOD/KTX2 |  |  |  | ✓ |  |
| Vulkan/Linux、Metal/macOS |  |  |  |  | ✓ |

M1 即「首个可用版本」，已完成（2026-10-24）；alpha BLEND 与双面材质提前到 M1 实现（物体级排序）。2 帧在飞/fence 回收已随 M1 收尾补齐。M2 方向光阴影（M2-01）、阴影调试（M2-02）、IBL（M2-03）、天空立方图（M2-04）、实例化合批（M2-05）、逐像素半透明（M2-06）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）已完成，**M2 已收尾**。所有 ✓ 均需通过清单中的验收项，不以「能跑」代替。

## 3. 技术选型分析

### 3.1 图形后端：SDL3 GPU API

**结论**：使用 SDL_GPU（Windows 首选 D3D12 驱动），只保留这一条渲染路径。

| 方案 | 优点 | 代价/风险 | 结论 |
| --- | --- | --- | --- |
| SDL3 GPU API | 与 SDL3 窗口/输入天然集成；一套 API 覆盖 D3D12/Vulkan/Metal；显式管线、资源生命周期清晰 | 比隐式状态图形 API 更底层；无内置着色器编译器；统一绑定槽位有限；API 仍较年轻 | **采用** |
| 直接 Vulkan/D3D12 | 最大控制力、可针对平台优化 | 双后端成本高，早期进度会被基础设施拖慢 | 后期按需下沉，不作为起点 |
| SDL_Renderer | 简单 2D | 不具备现代 3D 管线能力 | 不采用 |

SDL3 GPU 的关键约束（来自已安装的 SDL 3.4.14 头文件）：

- NDC：`x,y ∈ [-1,1]`，**+Y 向上**；深度 `z ∈ [0,1]`，近平面为 0。
- 视口与纹理坐标原点：**左上角**，+Y 向下。
- 着色器格式按后端区分：D3D12 使用 DXIL，Vulkan 使用 SPIR-V，Metal 使用 MSL/metallib；运行时用 `SDL_GetGPUShaderFormats` 选择。
- 每个着色器阶段只有 4 个 uniform 槽位；没有传统意义上的 bindless/descriptor set 自由布局，需要在设计期冻结绑定约定。
- 顶点缓冲描述里 `instance_step_rate` 必须为 0（`SDL_CreateGPUGraphicsPipeline` 会以 release 断言拒绝非零值），实例步进恒为 1；分频只能靠 `SDL_GPU_VERTEXINPUTRATE_INSTANCE` 表达，做不到「每 2 个实例步进一次」。
- API 不提供 render graph，也不提供着色器在线编译；着色器必须在构建期产出。

### 3.2 着色器工具链：Slang（构建期）

- **源语言选 Slang**：一套源码覆盖 DXIL / SPIR-V / Metal 目标，具备模块化、generics 与编译期分支能力，适合逐步增长的 PBR、阴影与后处理着色器库，不需要维护多套语言版本。
- **离线编译**：用 vcpkg 的 host 工具 `slangc` 在构建期生成目标产物，不把 Slang 编译器作为运行时依赖，也不在启动时编译着色器。
- **首批产物**：DXIL（D3D12 运行）+ SPIR-V（编译校验，后续 Vulkan 直接使用）；Metal 里程碑再产出 MSL/metallib。
- **DXIL 签名（实测）**：`slangc` 产出未签名 DXIL，vcpkg 的 shader-slang 包内没有 `dxil.dll`。本机在 Windows 开发者模式下可被 D3D12 加载并正常渲染；正式发布必须补签名步骤，M0 验收项仍未关闭，详见构建文档。
- **绑定布局风险**：DXIL 与 SPIR-V 的 binding 映射由 Slang 生成，必须与 SDL_GPU pipeline 严格一致。约定固定资源槽位、保留编译日志与反射信息，并用 D3D12/Vulkan 两端实测兜底（见 §5.6）。
- **版本约束**：vcpkg 的 `shader-slang` 当前为 `2026.7.1#1`，该 port 不支持静态库与静态 CRT 的组合，因此只作为 host 工具使用，不进入目标程序；版本随 baseline 固定，升级时重新生成全部着色器并跑 M0 约定测试。

### 3.3 数学库：GLM

- 固定编译期宏：`GLM_FORCE_RADIANS`、`GLM_FORCE_DEPTH_ZERO_TO_ONE`，**不启用** `GLM_FORCE_LEFT_HANDED`（glTF 数据是右手系，强行切左手会污染资产与四元数语义）。
- 相机使用 RH 视图矩阵 + `perspectiveRH_ZO` 投影，直接匹配 SDL_GPU 的 `[0,1]` 深度和 +Y 向上的 NDC。
- 矩阵内存布局为 GLM 默认的列主序；Slang 侧统一使用 `column_major` 声明，避免「CPU 转置 / 着色器转置」二选一造成隐性错误。
- 单位：米；角度：弧度；FOV 固定 60°（垂直）。M1 相机的裁剪面按场景包围盒半径推导：`near = max(0.02, radius × 0.005)`，`far = max(1000, radius × 500)`，避免小模型深度精度浪费与大场景远裁。

### 3.4 glTF：tinygltf

- 固定使用成熟稳定的 **v2 API**（`tiny_gltf.h`）；tinygltf 3.0.0 同时提供 v3 头文件，但本方案不将其作为首期依赖，避免示例与生态不匹配。
- tinygltf 只负责语法解析与图片回调，不负责 GPU 资源。导入器必须把 glTF 的通用表示转换为渲染器自己的规范顶点布局、材质与场景结构。
- 图片解码使用 tinygltf 默认的 stb 回调（PNG/JPEG），满足首期需求；KTX2/BasisU、Draco 后续里程碑单独引入。
- 关键处理点：accessor 的 stride/offset/normalized/sparse、节点 TRS/矩阵、primitive 的索引类型、材质纹理的色彩空间、alphaMode、doubleSided、UV 集、POSITION min/max 包围盒。
- 安全边界：对文件大小、外部文件大小、accessor 越界、图片尺寸/通道做检查；glTF 外部 URI 相对模型文件目录解析，禁止逃逸到该目录之外。

### 3.5 依赖与构建形态

- vcpkg manifest 模式，固定 baseline；`shader-slang` 作为 **host** 依赖，只提供构建期 `slangc`，不进入目标链接。该 port 的动态链接限制只作用于 host 工具，与目标程序的静态 CRT 不冲突。
- 项目当前 CMakeLists 强制静态 CRT（`MultiThreaded`），与 vcpkg 默认的 `x64-windows`（`/MD`）冲突。**结论：使用 `x64-windows-static` 三元组**，保持现有运行库策略；这也是游戏 exe 自包含发布的合理选择。
- tinygltf 在 vcpkg 中没有导出 CMake config，需要按头文件路径接入（详见构建文档）。

## 4. 总体架构

### 4.1 分层与依赖方向

```mermaid
flowchart TB
    App[app<br/>入口/CLI/主循环/输入] --> Render[render<br/>帧编排/通道/绘制列表/相机]
    App --> Platform[platform<br/>SDL3 窗口/事件/路径]
    Render --> Asset[asset<br/>glTF 导入/图片解码/CPU 场景]
    Render --> GPU[gpu<br/>设备/RAII 资源]
    Render --> Platform
    Asset --> Core[core<br/>日志]
    GPU --> Core
    Render --> Core
    App --> Core
```

### 4.2 模块职责

| 模块 | 当前职责 | 明确不负责 |
| --- | --- | --- |
| `core` | `SDL_Log` 封装、日志级别与格式化 | 渲染、窗口、资产解析 |
| `platform` | SDL 视频初始化、窗口、事件转发、基础路径 | GPU 设备、资源、相机 |
| `gpu` | 设备创建/查询、buffer/texture/sampler/shader/pipeline 的 RAII 包装、上传辅助 | glTF、材质语义、通道编排 |
| `asset` | glTF 解析与规范化、accessor/节点/材质转换、图片解码、CPU `Scene` | GPU 资源、光照、绘制排序 |
| `render` | 相机与视锥、渲染目标、管线创建、绘制列表、uniform 组装、天空、色调映射、截图与统计 | 窗口创建、文件解析 |
| `app` | 入口、CLI、SDL 事件循环、相机输入映射、退出顺序 | 资源释放细节、glTF 细节 |

`src/scene` 与 `src/math` 尚未拆分：当前场景数据在 `asset::Scene`，相机/视锥在 `render`，矩阵直接用 GLM。等 M2 引入灯光/实例/动画后，再按实际边界拆出独立模块，避免为目录对称提前抽象。

实际分层（2026-10-24）：

1. `app` 负责 SDL 初始化、CLI、事件与主循环；`platform` 只封装窗口与路径；`render` 负责相机、视锥、渲染器与 GPU 通道编排。
2. **SDL_GPU 没有被完全包裹在 `gpu` 内**：`gpu` 提供设备与 RAII 资源，`render::Renderer` 直接调用 `SDL_BeginGPURenderPass` 等 API。这是为保持 M0/M1 的显式通道编排而接受的例外；未把 SDL_GPU 类型泄漏到 `app`/`asset`。
3. `asset` 只产出 CPU 侧 `Scene`（网格、材质、图片、sampler 描述），不依赖 GPU；GPU 上传由 `render::Renderer` 完成。
4. 跨层数据使用值类型与容器传递，GPU 资源由 RAII 独占持有；上传/截图在设备空闲或 fence 后释放 staging。

### 4.3 当前目录与后续规划

2026-10-25 实际布局：

```text
mr/
├─ vcpkg.json
├─ CMakeLists.txt
├─ CMakePresets.json
├─ assets/
│  ├─ models/
│  │  ├─ minimal_cube.glb
│  │  ├─ pbr_showcase.glb
│  │  ├─ instance_showcase.glb   # 共享几何，验证实例合批
│  │  ├─ transparency_showcase.glb # 自相交/穿插/多层堆叠，验证 OIT
│  │  ├─ lights_showcase.glb     # directional + point + spot
│  │  ├─ light_probe.glb         # 等照度点位，核对亮度/衰减
│  │  └─ 外部 资产/外部场景.gltf
│  └─ textures/checker.bmp
├─ shaders/
│  ├─ scene.slang        # 4 个管线变体共用
│  ├─ oit.slang          # 只做片元：写两张累加目标，顶点阶段复用 scene.vert
│  ├─ shadow.slang       # 关键方向光深度-only
│  ├─ sky.slang          # 采样天空立方图的全屏背景
│  ├─ tonemap.slang      # OIT 合成 + 曝光 + ACES + sRGB 编码
│  ├─ shadowmap_debug.slang
│  ├─ overlay_line.slang
│  ├─ sky_cube.slang     # 逐面逐 mip 渲染解析天空，生成常驻立方图
│  ├─ ibl_filter.slang   # 辐照度 / 镜面预过滤
│  ├─ brdf_lut.slang     # GGX BRDF 拆分和积分
│  └─ include/{mr_shared,sky_common,ibl_common,scene_shade}.slang
├─ src/
│  ├─ app/main.cpp
│  ├─ core/log.*
│  ├─ platform/window.*
│  ├─ gpu/device.*、resources.h
│  ├─ asset/gltf.*、texture.*、tinygltf_impl.cpp
│  └─ render/renderer.*、camera.*、frustum.h、shader_types.h、instance_batch.h、oit.h、punctual_light.h
├─ tests/
│  ├─ test_math.cpp、test_gltf.cpp、test_render.cpp
│  └─ fixtures/          # sparse、interleaved、坏资产、lights_punctual 等
├─ tools/generate_test_assets.py
└─ docs/
```

构建期生成 `scene.{vert,frag}`、`shadow.{vert,frag}`、`sky.{vert,frag}`、`sky_cube.{vert,frag}`、`tonemap.{vert,frag}`、`shadowmap_debug.{vert,frag}`、`overlay_line.{vert,frag}`、`ibl_filter.{vert,frag}`、`brdf_lut.{vert,frag}` 与只有片元阶段的 `oit.frag` 共 19 个着色器产物的 DXIL/SPIR-V；运行期使用 stage 后缀 `vert`/`frag`（不是 Slang 的 `vertex`/`fragment`）。旧模板 `sample/` 与根 `include/` 仍不参与构建，后续清理；不纳入验收。

## 5. 运行时设计

### 5.1 初始化与关闭顺序

初始化：

1. 初始化 SDL 视频与事件子系统；读取配置/CLI。
2. 创建可缩放窗口（高 DPI 感知、最小尺寸、标题）。
3. 创建 GPU 设备：按平台选择驱动（Windows 优先 `direct3d12`），Debug 构建启用验证/调试层，日志记录实际后端、驱动、着色器格式。
4. 为窗口 claim 交换链，查询交换链格式，设置呈现模式（默认 VSYNC，可配置）。
5. 创建渲染器资源：着色器加载、管线、默认纹理（白/黑/平坦法线）、渲染目标。
6. 加载场景/资产，构建初始绘制列表。

关闭顺序必须镜像初始化：等待 GPU 空闲 → 释放场景/资产引用 → 释放渲染目标与管线 → 释放交换链 → 释放设备 → 销毁窗口 → 退出 SDL。**任何可能仍被在飞命令缓冲引用的资源，都必须走 fence 计数延迟释放。**

失败路径要求：每一阶段失败都输出可行动的错误（缺文件、着色器格式不支持、设备创建失败、驱动版本过低），而不是静默退出。

### 5.2 主循环与帧在飞

```mermaid
sequenceDiagram
    participant App
    participant R as Renderer
    participant G as SDL_GPU
    App->>App: PollEvents + 计时/输入
    App->>R: beginFrame(dt)
    R->>G: acquire command buffer
    R->>G: acquire swapchain texture
    alt 窗口最小化/无交换链
        R->>G: cancel command buffer
        R-->>App: 跳过渲染
    end
    App->>App: 更新相机/构建绘制列表（含视锥剔除与排序）
    R->>G: 主 HDR 通道：天空背景 → 不透明 → 半透明（--no-oit）
    R->>G: OIT 累加通道（可选，透明几何）
    R->>G: tonemap 通道（ACES + 可选 sRGB）→ 交换链
    R->>G: submit + present（附槽位 fence）
    Note over R,G: 2 帧在飞；复用槽位前等待其 fence；截图前等待全部 fence
```

固定约定：

- **帧在飞 = 2**（M0 设计目标，M1 收尾实现），每帧独占 HDR/D32 目标与 command buffer（MSAA 开启时再加一组多采样颜色/深度与 OIT 目标）；M3 再评估 3 帧以换取吞吐。
- 窗口最小化时交换链纹理可能不可用，必须跳过渲染并正确取消/提交空命令，不得解引用空纹理。
- 窗口尺寸变化使用像素尺寸（非逻辑尺寸）重建 HDR/深度/MSAA 目标；交换链由 SDL 管理，不手工重建。
- 帧间隔使用高精度计时器并做上限钳制（例如 100 ms），避免断点/挂起后物理式跳变；失焦时可暂停更新。
- VSync 默认开启；提供 `--novsync` 之类的诊断选项（具体 CLI 在 M0 冻结）。

当前实现状态：最小化时跳过并取消命令缓冲，dt 钳制与 FPS 统计已实现；失焦释放鼠标但继续渲染。**2 帧在飞已实现**：两套 HDR RGBA16F + D32 目标和两个 command buffer（M2-09 起每帧可含一组多采样颜色/深度与 OIT 目标，resolve 结果仍是这两张 1× HDR/OIT 目标），提交时用 `SDL_SubmitGPUCommandBufferAndAcquireFence` 获取槽位 fence，复用槽位前只等待该 fence，CPU 不再每帧同步 GPU 空闲。resize 时旧目标进入延迟释放队列，按退役时仍存活的 fence 数量递减，归零后释放；截图路径等待全部 fence 后复用槽位 0 的目标，并通过独立 fence 同步回读。M1 的几何/纹理上传只发生在初始化阶段，加载完成后等待一次 GPU 空闲即可释放 staging。

### 5.3 GPU 资源生命周期

- **RAII 封装（已实现）**：`gpu::Texture`、`gpu::Sampler`、`gpu::Shader`、`gpu::Pipeline` 等独占包装，析构即释放；resize 重建的 HDR/深度/MSAA/OIT/截图目标进入 `RetiredTargets` 队列，按在飞 fence 计数递减到 0 后释放，不阻塞主循环；关闭时仍以 `SDL_WaitForGPUIdle` 兜底。
- **管线创建策略（已实现）**：初始化时一次性创建 4 条 scene 变体（不透明/混合 × 背面剔除/双面）+ sky + 2 条 tonemap（sRGB 输出开关）+ 阴影/天空立方图/IBL/调试等启动期管线，运行期按索引选择；尚无通用 key → pipeline 缓存（M0-18 遗留）。
- **采样器缓存（已实现）**：按过滤/wrap/各向异性去重；glTF sampler 经 remap 表映射到共享条目，另含默认 sampler。
- **默认资源（已实现）**：1×1 sRGB 白/黑、线性白/平坦法线，按材质槽位回退，避免着色器分支。
- **资源统计（部分实现）**：记录上传字节、draw/visible/culled、帧耗时；常驻 buffer/texture 总字节与 GPU 计时接口未实现（M0-21 遗留）。

### 5.4 上传策略

- 静态资产：在加载阶段通过 transfer buffer 一次性上传顶点/索引/纹理；上传完成 fence 后释放 staging 资源。
- 动态数据：优先 SDL_GPU 的 push uniform；较大的逐帧数据使用帧 uniform buffer，按设备对齐要求分区，避免每 draw 单独分配。
- 纹理（已实现）：RGBA8 上传并处理行对齐；CPU 生成完整 mip 链——颜色图做 sRGB 感知的平均，法线图在降采样后重新归一化；每张图按材质槽需要创建 sRGB/线性两份 GPU 纹理，共用 mip 数据。M3 再评估计算着色器生成 mip。
- 所有拷贝/上传发生在明确的 copy pass 中，不与采样同一纹理的渲染通道冲突；HDR 目标只作为渲染目标，tonemap 采样时已结束该 pass。

### 5.5 渲染通道

M1（静态 PBR，已实现）：

1. **主 HDR 通道**：清屏后第一笔画全屏天空背景（顶点着色器生成三角形、输出远平面深度、深度测试 `LESS_OR_EQUAL`、深度写关闭），再画不透明几何，`--no-oit` 时最后画半透明；颜色目标 RGBA16F，深度 D32_FLOAT。天空放在最前是为了让场景资源只绑定一次，透明批次不再依赖「天空之后恢复状态」（见 §5.9）。MSAA 开启时本通道实际写入 `N×` 颜色/深度目标，并在 `EndRenderPass` 把颜色 resolve 到 1× `hdrColor`；深度不 resolve，tonemap 读到的仍是 1× HDR（见 §5.14）。
2. **不透明**：按双面/材质排序，深度测试 + 写入；PBR 直接光照（关键方向光 + 最多 8 个点光/聚光 + IBL 环境光）、五类贴图、法线贴图、顶点色、alphaMask、双面法线翻转。
3. **半透明（`--no-oit`）**：按世界 AABB 中心视深从远到近，关闭深度写，SRC_ALPHA/ONE_MINUS_SRC_ALPHA；不做逐三角形排序。
4. **色调映射**：全屏 pass，曝光 → ACES → 根据交换链格式决定是否手动 sRGB 编码。

M2 增量（阴影、阴影调试、IBL、天空盒、实例化、逐像素透明、点光/聚光、材质扩展与 MSAA 已实现）：

1. **阴影通道**：在主 HDR 通道前以深度-only pass 渲染关键方向光阴影图，αMask 投射、BLEND 不投射；主通道片元按光空间坐标采样并做 3×3 PCF。
2. **天空立方图通道**：启动时（主循环之前）逐面逐 mip 离屏渲染解析天空，得到常驻立方图；每帧的天空背景与 IBL 预计算都采样它（见 §5.9）。
3. **IBL 预计算通道**：启动时以一批全屏离屏 pass，从天空立方图生成辐照度立方图、镜面预过滤立方图与 BRDF LUT；每帧不再重算（见 §5.8）。
4. **不透明通道**：采样阴影、IBL 环境光与点光/聚光；背景与 IBL 共用同一张天空立方图，反射与画面不可能脱节。
5. **实例化合批**：剔除后的绘制列表按 (索引区间, 材质, 双面) 归组，同组以一次 `SDL_DrawGPUIndexedPrimitives` 绘制多个变换（见 §5.10）。
6. **半透明通道**：默认走加权混合 OIT——主 HDR 通道结束后另开一个通道，把透明几何以「两张累加目标 + 关闭深度写」叠加，再由 tonemap 通道合成（见 §5.11）。`--no-oit` 退回 M1 的物体级远到近排序，逐三角形排序始终不做。
7. **点光/聚光（M2-07）**：导入 `KHR_lights_punctual`，第一个 directional 取代内置太阳并拥有阴影；其余灯按重要性保留最多 8 个，经 `b2, space3` 的 `SceneLightsPS` 进入前向着色（见 §5.12）。
8. **材质扩展（M2-08）**：`KHR_texture_transform` 为五个贴图槽各带一个 2×2 线性变换加 offset，`KHR_materials_emissive_strength` 在导入时乘进 emissiveFactor；恒等变换也写入材质 uniform，无扩展资产保持原着色顺序（见 §5.13）。
9. **MSAA 离屏解析（M2-09）**：主 HDR 通道与 OIT 累加通道都可以在 `N×` 目标上光栅化，再 `STOREOP_RESOLVE` 到既有 1× HDR/累加/权重目标；深度复用多采样目标且不 resolve，tonemap 链路不变。`--msaa 1` 不分配任何多采样资源，逐字节保持旧输出。采样数默认 4，支持 1/2/4/8，启动时按设备能力逐级回退（见 §5.14）。Bloom/FXAA 留到 M3。

M3 增量：

- 可选深度预通道（减少过度绘制，需实测收益）。
- 骨骼动画/变形目标、多光源与 Forward+ 评估、GPU 剔除与 LOD、KTX2 压缩纹理。

**渲染通道拒绝「万能 RenderGraph」**：M1/M2 用显式阶段与显式资源依赖，等通道数量与重排需求真正出现后再抽象。

### 5.6 着色器、绑定与管线约定

已固化并实测的规则（M0/M1）：

- 入口点命名：`VSMain`、`PSMain`（计算阶段预留 `CSMain`）；`slangc` 用 `-entry` 显式指定，按入口与阶段分别生成产物。
- 着色器组：`scene`、`oit`、`shadow`、`sky`、`sky_cube`、`tonemap`、`shadowmap_debug`、`overlay_line`、`ibl_filter`、`brdf_lut`，运行时加载 `scene.vert`、`scene.frag`、`oit.frag` 等 19 个文件；构建目录另有 `-g` Debug 产物，不进版本库。`oit` 只有片元阶段——它的顶点输入必须与 scene 完全一致（同一份实例流与属性表），所以管线直接复用 `scene.vert`，避免两份顶点声明漂移。`shadow` 组复用 `SceneFrameVS`/`SceneMaterialPS` 与 baseColor 纹理槽，并按需读取实例流的 model 列（不读 normal 列）；`overlay_line` 复用 `SceneFrameVS` 的 `viewProjection`；`sky`、`sky_cube` 与两个 IBL 组共用同一个「顶点 ID 生成全屏三角形 + `position.y` 取反」的顶点着色器写法。场景片元的公共部分（PS 声明、GGX/阴影采样/IBL/点光衰减与 `shadeScene`）抽到 `include/scene_shade.slang`，`scene.frag` 与 `oit.frag` 各自只剩薄薄一层入口。
- 运行时按 `SDL_GetGPUShaderFormats` 选择格式：D3D12 加载 DXIL，Vulkan 加载 SPIR-V。当前 SPIR-V 仅编译校验。
- **DXIL 可加载性**：实测 `slangc` 产物未签名，开发者模式下 D3D12 可加载；签名与生产验证仍未完成（M4）。加载失败必须在管线创建阶段立即报错。
- **绑定表（D3D12 space / Slang 声明 / C++ 结构）**：

| 阶段 | 槽位 | 资源 | 大小/内容 |
| --- | --- | --- | --- |
| VS | `b0, space1` | `SceneFrameVS` | 64 B：`viewProjection` |
| VS 顶点 slot 1 | 实例流（vertex buffer，不占 uniform 槽） | `shader::SceneDrawVS` | 128 B/实例：`model`、`normalMatrix` 的 8 个 `float4` 列，见 §5.10 |
| PS | `b0, space3` | `SceneFramePS` | 208 B：相机位置、方向光方向/强度、光色、天空/地面环境光、光 VP、阴影参数、阴影 texel 尺寸、IBL 开关与预过滤最大 mip、OIT 权重深度尺度 |
| PS | `b1, space3` | `SceneMaterialPS` | 224 B：4 个 float4 头（baseColor/emissive 因子、metallic/roughness/alphaCutoff/alphaMode、法线缩放/occlusion 强度）+ `uvTransformA[5]`（m00,m01,m10,m11）+ `uvTransformB[5]`（offset.xy），见 §5.13 |
| PS | `b2, space3` | `SceneLightsPS` | 528 B：`counts`（x = 活动灯数）+ 8 × 64 B 灯（position+range / direction+type / color+intensity / cone），见 §5.12 |
| PS | `t0..t4, space2` | 五类材质纹理 | baseColor、metallicRoughness、normal、occlusion、emissive |
| PS | `s0..s4, space2` | 对应 sampler | 每槽独立 sampler，可回退默认采样器 |
| PS | `t5/s5, space2` | 阴影图 + sampler | `D32_FLOAT`、nearest、clamp；阴影通道只绑定 baseColor `t0/s0` |
| PS | `t6/t7, space2` | 辐照度立方图 + 预过滤立方图 | `RGBA16F` cube；`iblParams.x` 为 0 时指向 1×1 占位贴图 |
| PS | `t8, space2` | BRDF LUT | `R16G16_FLOAT` 2D，uv = (NdotV, roughness) |
| PS | `s6..s8, space2` | IBL sampler | 三槽共用一个 linear/linear + CLAMP_TO_EDGE 采样器 |
| OIT PS | `b0/b1/b2, space3` + `t0..t8/s0..s8, space2` | 与 scene PS 完全相同 | `oit.frag` 复用同一份帧/材质/灯光常量与九类纹理绑定，只是将 `shadeScene` 的结果写入两张累加目标（见 §5.11） |
| sky PS | `b0, space3` / `t0,s0 space2` | `SkyPSUniforms` + 天空立方图 | 64 B：仅逆 VP；立方图 512² `RGBA16F`，linear/linear + CLAMP，采样 mip 0 |
| tonemap PS | `b0, space3` / `t0..t2,s0..s2 space2` | `TonemapPSUniforms` + HDR + OIT 累加 | 16 B：曝光、是否手动 sRGB 编码、是否合成 OIT；`t1` = `RGBA16F` 颜色/覆盖累加，`t2` = `R16G16_FLOAT` 权重与 ln(1-α) 累加，关闭 OIT 时指向 1×1 占位贴图 |
| shadowmap_debug PS | `b0, space3` / `t0,s0 space2` | `ShadowDebugPSUniforms` + 阴影图 | 16 B：是否手动 sRGB 编码、目标宽高比；D32 采样，nearest/clamp |
| overlay_line VS | `b0, space1` | `SceneFrameVS` | 64 B：复用 `viewProjection`；无片元资源 |
| sky_cube PS | `b0, space3` | `SkyCubePSUniforms` | 96 B：面索引 + 光照/天顶/地平线/地面颜色；无纹理，直接求值解析天空 |
| ibl_filter PS | `b0, space3` / `t0,s0 space2` | `IblFilterPSUniforms` + 天空立方图 | 32 B：面索引、粗糙度、源 mip、模式（辐照度/预过滤） |
| brdf_lut PS | 无 | — | 积分只依赖 uv 与编译期样本数，因此既不绑定纹理也不绑定 uniform 缓冲 |

- SPIR-V 映射：顶点 UBO set 1、像素 UBO set 3、纹理与采样器 set 2；矩阵统一 `column_major`，GLM 列主序直接上传，无转置。
- 顶点属性：slot 0 的 `TEXCOORD0..4` → location 0..4，依次为 position（float3）、normal（float3）、uv（float2）、tangent（float4）、color（float4）；slot 1 的 `TEXCOORD5..12` → location 5..12 是实例速率的 model/normalMatrix 列，深度-only 的 `shadow` 顶点输入只声明 5..8。布局不靠手写数字：属性偏移由 `offsetof(asset::Vertex, …)` 与 `offsetof(shader::SceneDrawVS, …)` 生成、`renderer.cpp` 有 `static_assert(sizeof(asset::Vertex) == 64)`；uniform 结构的大小/偏移在 `src/render/shader_types.h` 的结构定义处 `static_assert`，测试不复述这些数字。
- 材质缺图使用默认纹理；只有 alphaMode（不透明/混合）与双面（背面剔除开关）形成 4 条 scene 管线变体，另加 2 条 OIT 累加管线（双面决定 cull 模式，其余状态固定：两张累加目标、关闭深度写、`LESS` 深度测试）、1 条 depth-only 阴影管线、sky、2 条 tonemap（是否手动 sRGB）、2 条 shadow-map debug 全屏管线（交换链/截图格式）、1 条线框叠加管线（HDR + 深度附件、`LINELIST`、alpha 混合、关闭深度测试），以及 1 条天空立方图生成管线（`RGBA16F` 立方图颜色目标）与 2 条 IBL 预计算全屏管线（滤波、BRDF LUT，目标分别为 `RGBA16F` 立方图与 `R16G16_FLOAT` 2D）。alphaMask 在片元中 `discard`，不单独生成管线。M2-09 起 scene/OIT/sky/overlay 的 `multisample_state.sample_count` 跟随 `--msaa`，shadow/tonemap/debug 固定 1×。
- **SPIR-V 兼容性限制**：SDL_GPU Vulkan 使用合并图像采样器，Slang 当前输出分离的 texture/sampler binding，因此 SPIR-V 运行路径留到 M4 适配，不能把“编译通过”当作 Vulkan 可运行。
- 绑定失败或 shader 布局不匹配时，管线创建阶段立即报错；加载失败日志包含路径、stage/entry 与 SDL 错误。
- 着色器共享结构体与常量集中在 `shaders/include/mr_shared.slang`，C++ 侧 `shader_types.h` 逐字段对应并在**结构定义处**用 `static_assert` 校验可平凡拷贝与大小/偏移；禁止各 shader 重复定义结构体，也禁止测试再写一份运行期期望值（两份数字会在字段变动时漂移，见构建文档 §8）。
- 不做运行时编译或热重载，正式渲染链不链接任何 shader 编译器。

### 5.7 方向光阴影与调试视图（M2-01/M2-02，已实现）

- **资源与参数**：单张 `D32_FLOAT` 阴影图，默认 2048²（CLI 256–4096，2 的幂）；nearest + clamp sampler；`shadowBias`、`shadowNormalOffsetTexels`、`shadowPcfRadius` 可调。
- **光空间拟合**：关键方向光（默认内置太阳，导入 directional 时由第一个接管）与直接光一致构造 `lookAtRH`；将场景 AABB 8 角点变换到光空间取 XY 范围，取正方形正交范围并加 2% 余量；center 按 texel 网格取整（texel snapping），近远平面由光空间 Z 范围加余量得到；投影用 `orthoRH_ZO`，深度映射到 `[0,1]`。相机移动不改变光矩阵，因此静态场景阴影不会随相机抖动。
- **投射通道**：主 HDR 通道前执行 depth-only pass，目标清为 1.0；绘制列表独立按光源视锥筛选所有非 BLEND primitive（不受相机剔除影响），按材质排序；管线背面剔除关闭以兼容双面/负缩放几何，深度测试与写入均为 LESS；片元只做 alphaMask `discard`。日志统计 shadow draw 数。
- **接收**：世界位置沿**朝向光源**的几何法线做 normal offset（双面背光面自动翻转，避免自遮挡），变换到光空间；NDC 超出 `x/y ∈ [-1,1]` 或 `z ∈ [0,1]` 时直接返回 1。UV 为 `(ndc.x*0.5+0.5, 0.5-ndc.y*0.5)`（纹理 V 向下）；接收深度减 bias 后与阴影图比较，3×3 邻域取平均得到 PCF 因子。阴影只乘到直接光，环境光不受影响。
- **调试（M2-02）**：
  - `--shadow-debug` 在 scene 片元直接输出阴影因子灰度；`--no-shadows` 跳过投射并把因子固定为 1；三个调试开关（`--shadow-debug`/`--shadow-map-debug`/`--shadow-frustum-debug`）都会强制启用阴影通道，避免采样未初始化的阴影图。
  - `--shadow-map-debug`：主 HDR 通道照常渲染（保留阴影图内容），随后用独立全屏管线把整张 `D32_FLOAT` 阴影图采样到交换链/截图目标，替代 tonemap。片元把线性深度映射为暖色（近）→蓝色（远），深度 ≥ 0.99999（未写入）用背景色；`params.x` 控制 UNORM 目标是否需要手动 sRGB 编码。方形阴影图按目标宽高比等比缩放并用 2px 边框标出有效区域，避免 16:9 拉伸；使用 nearest/clamp sampler，D3D12 下以非比较采样读取深度。
  - `--shadow-frustum-debug`：初始化时由 `inverse(lightViewProjection)` 反推正交视锥 8 角点（NDC z 取 0/1），与场景 AABB 8 角点组成两组各 12 条边，共 48 个 `OverlayVertex`（position float4 + color float4，stride 32），上传到独立 vertex buffer。主 HDR 通道在几何之后绑定 `overlay_line` 管线绘制 `LINELIST`：黄色为光源视锥、青色为场景包围盒，SRC_ALPHA 混合、关闭深度测试与写入，额外 1 次 draw。map 调试开启时不叠加线框（输出以阴影图为准）。
  - 调试视图不写回任何渲染状态；阴影通道、PCF 与光矩阵逻辑保持不变。

坑点：`orthoRH_ZO` 的 NDC x/y 是 `[-1,1]`，不能直接当 UV 用；阴影图采样必须处理 V 方向，否则会出现大范围错误自阴影；方形 shadow map 调试视图必须按目标宽高比做等比映射，否则内容被拉伸。这些点已在实现中修正并记录于 §8。

### 5.8 图像化环境光 IBL（M2-03，已实现）

- **通道与资源**：初始化阶段（进入主循环前）在一条独立命令缓冲里以图形管线完成 55 个全屏 pass，随后提交并等 fence：辐照度立方图 32²×6 面、镜面预过滤立方图 128²×6 面×8 mip（均 `RGBA16F`、`COLOR_TARGET|SAMPLE`）、BRDF LUT 256²（`R16G16_FLOAT`）。SDL_GPU 通过 `SDL_GPUTextureType = CUBE` + `layer_count_or_depth = 6` 创建立方图，每个 pass 用 `SDL_GPUColorTargetInfo.mip_level` 与 `.layer_or_depth_plane` 选中一个面的一级 mip，并显式设置该 mip 大小的 viewport/scissor。**不使用计算着色器/UAV**，避免 D3D12 下立方图 UAV 的支持差异。
- **一致性**：卷积的输入就是 §5.9 的常驻天空立方图，与可见背景同源，反射与画面不可能脱节；面方向由 `iblCubeFaceDirection(face, uv)` 按采样器的主轴选择规则给出（`uv.y = 0` 为顶行），生成端与运行端共用该函数。
- **卷积约定**：辐照度用余弦加权半球 128 样本求平均，存储值即 ∫L·cosθdω/π，因此着色端漫反射环境光是 `albedo × irradiance`，不再乘 1/π；镜面用 GGX 重要性采样 128 样本并按 NdotL 加权（结果是 radiance 而非 irradiance），`roughness = level/(mipCount-1)`，源 mip 随粗糙度线性提升以复用天空立方图自身的模糊层级，权重为 0 时回退直接采样；BRDF LUT 以 256 样本积分 Karis 拆分和的 (A,B) 两个通道，uv = (NdotV, roughness)。
- **采样**：`ambientSpecular = prefiltered × (F0·A + B)`，环境 Fresnel 用 `fresnelSchlickRoughness`（以粗糙度压平）避免全金属在 NdotV→0 时整圈变黑；预过滤 mip 由 `iblParams.y = mipCount-1` 缩放。阴影仍只作用于直接光。
- **回退与占位**：`--no-ibl`、天空立方图生成失败，或纹理/管线/预计算任一环节失败时，`iblParams.x = 0`，片元退回 M1 的半球天空/地面环境光近似；两种情况都会绑定 1×1 的立方图与 LUT 占位贴图，因为 scene 片元声明了 9 个采样器槽，D3D12 要求全部合法绑定。IBL 产物常驻显存约 1.30 MiB，另有 §5.9 的 16.00 MiB 天空立方图。
- **清屏约定**：IBL pass 用 `LOADOP_DONT_CARE` 而不是 `LOADOP_CLEAR`——全屏三角形覆盖每一纹素，读取旧内容没有意义；同时避免 D3D12 调试层报 `CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE`（SDL 未为该贴图登记匹配的清屏值时会退到慢速 clear）。

坑点：Slang 会把 `(void)uniforms;` 这类「只为消警告」的空转换写成 `castToVoid` local inst，DXIL/SPIR-V 后端直接内部错误——不需要 uniform 缓冲的着色器应当彻底不声明它，并把 `num_uniform_buffers` 设为 0。

### 5.9 天空立方图（M2-04，已实现）

- **一张贴图两个用途**：M2-03 的 env 立方图原本只是预计算的中间产物，算完即弃。M2-04 把它提升为常驻的 `skyCube_`（512²×6 面×8 mip，`RGBA16F`，`COLOR_TARGET|SAMPLER`，16.00 MiB），同时作为每帧背景与 §5.8 卷积的输入。生成端因此只剩一份天空求值实现（`sky_cube.slang` + `sky_common.slang`），不需要为回退路径保留解析天空的片元组。
- **尺寸选择**：`mrEvaluateSky` 的太阳项是 `pow(cosθ, 512)`，半强度角半径约 3.0°。512² 每面约 0.176°/纹素（半径约 17 纹素）能画出圆盘，256² 只剩约 8 纹素会显块状。
- **mip 链**：与 CPU 生成贴图不同，这里每一级都直接以 `size >> level` 的分辨率重新对解析天空求值，等价于在该纹素覆盖的立体角上做点采样平均，所以越高的 mip 太阳盘越展宽、越暗，镜面预过滤可以直接按粗糙度线性取源 mip（`sourceMip = roughness × (mipLevels-1)`）而不必再叠一层模糊。代价是最末几级只有极少纹素落在太阳盘内，那里的采样是粗糙平均而非真正的积分——解析天空本身平滑，实测无可见瑕疵。
- **每帧采样**：`sky.slang` 的顶点着色器生成全屏三角形并输出 NDC `z = 1.0`，片元只做「逆 VP 重建视线方向 → `SampleLevel(skyCube, dir, 0)`」，`SkyPSUniforms` 只剩 64 B 的逆 VP。M2-07 起绘制时机改为**主 HDR 通道的第一笔**：天空先作为整屏背景，随后不透明与 `--no-oit` 半透明都叠在它上面。管线开深度测试、`compare_op = LESS_OR_EQUAL`、关深度写，因此它只在深度仍为清屏值 1.0 的像素上落笔；即使未来把它挪到几何之后也不会穿透轮廓，但正常路径就是整屏背景。
- **状态约定**：天空绘制会向 PS 槽 0 推送自己的常量缓冲，因此它被放在所有几何之前，随后 `bindSceneResources` 一次性绑定帧/材质/灯光常量、九类纹理与顶点/索引缓冲，任何几何批次都不再需要「天空之后恢复状态」。此前天空画在不透明之后，必须重新推送 `SceneFramePS` 并重绑顶点/索引缓冲，漏掉任意一项时 `--no-oit` 的透明批次会整片消失——纯透明场景最先暴露这个缺陷。
- **失败回退**：立方图、采样器、管线或生成 pass 任一环节失败，打印 warning、释放天空资源并继续启动——背景退回 HDR 清景色，`renderSky` 直接 early-return，IBL 也随之走半球环境光近似。天空不可用视为降级而非致命错误。
- **一次性开销**：48 个 pass（8 级 × 6 面）在一条独立命令缓冲里提交并等 fence，Release 实测 2.2–3.0 ms，只在 `initialize` 中执行一次；resize 与全屏切换都不会重新生成。

坑点：天空必须画在几何之前——它占 PS 槽 0 且自带 64 B 逆 VP 常量，画在中间就需要手动恢复整套场景绑定，`--no-oit` 的透明批次对此最敏感；`LESS_OR_EQUAL` 而不是 `LESS`，否则与清屏深度 1.0 的比较会把天空整个丢掉。

### 5.10 实例化合批（M2-05，已实现）

- **变换从常量缓冲搬到实例流**：`SceneDrawVS`（model + normalMatrix，128 B）不再是 per-draw UBO，而是 vertex slot 1 的实例速率顶点流；scene 顶点着色器声明 8 个 `float4` 列属性（location 5..12），shadow 只声明 model 的 4 列（5..8），因此两个顶点阶段的 `num_uniform_buffers` 都从 2 降到 1。绘制改为 `SDL_DrawGPUIndexedPrimitives(pass, indexCount, instanceCount, firstIndex, 0, firstInstance)`。
- **列序还原**：`slangc` 以 `-matrix-layout-column-major` 编译，一个 `float4` 属性对应矩阵的**一列**，而 Slang 的 `float4x4(a,b,c,d)` 构造按**行**取参，所以 `columnsToMatrix` 返回 `transpose(float4x4(c0,c1,c2,c3))`。这一步不能凭直觉：直接按行拼装会得到转置矩阵，而像素一致性检查是唯一可靠的判据。
- **分组键**：`InstanceKey{firstIndex, indexCount, material, doubleSided}`（`render/instance_batch.h`，纯函数、可单测）。`firstIndex/indexCount` 相同即同一段索引 + 同一份顶点，`material` 相同即同一套 PS 绑定与管线，`doubleSided` 决定 cull 模式所以必须入键；阴影管线恒为 cull-none，其键丢弃 `doubleSided` 以换更多合并。
- **加载器必须复用几何**：合批以「同一段索引区间」为前提，而旧加载器对每个节点都重新解码一份顶点/索引，N 个引用同一 mesh 的节点会产生 N 个不同的 `firstIndex`，键永远不相等。现在按 `(mesh, primitive, 是否镜像)` 缓存 `GeometryRange`，命中即只追加一个 drawable；镜像单独成段，因为负缩放的绕序修正烧进了索引缓冲而不是运行期处理。日志 `Shared geometry: %zu mesh ranges back %zu draws` 直接暴露复用率。
- **每帧重打包**：剔除先于分组，三段（不透明 | 透明 | 阴影投射）依次写入同一个 `instanceScratch_`，每段结束后把该段批次的 `firstInstance` 偏移到当前写入位置——这样视锥剔除不会在缓冲里留空洞，也不需要任何 compaction。容量 `2 × primitive 数`（不透明 + 透明 ≤ N，阴影 ≤ N），每个帧槽一份 vertex + transfer 缓冲，只在该槽 fence 已等待后写入。
- **透明段是否合批取决于半透明路径**：`--no-oit` 走 M1 的物体级远到近排序，透明段以 `mergeSameKey = false` 保持「一批一实例」，因为排序本身就是绘制顺序；OIT 打开后累加与顺序无关（§5.11），透明段才允许合并。不透明段允许合并，代价是同键批次按首现顺序排布、全局前到后顺序被打乱（只影响 overdraw，不影响结果）。`--no-instancing` 让所有段都不合并，用于逐像素对比。
- **与天空通道的相互作用**：M2-07 起天空是主通道第一笔，`renderSky` 之后由 `bindSceneResources` 一次性绑定帧/材质/灯光常量、两个顶点缓冲与索引缓冲，再开始所有几何批次；天空管线不声明顶点输入，不能指望后端把实例流绑定「带过去」。
- **统计**：`lastInstances()`/`lastShadowInstances()`/`lastBatches()` 与原有 draw 计数一起进 FPS 日志，`instances` 是写入缓冲的实例数、`batches` 是实际提交的绘制数，两者之比就是合批率。

坑点：SDL3 3.4.14 的 `SDL_GPUVertexBufferDescription.instance_step_rate` 必须为 0（非零会触发 release 断言并使管线创建失败），任何后端都不读取该字段；`makeBatches` 若按候选顺序直接追加 payload，批次区间就会覆盖到别的材质的变换上——合并路径必须先按键收集、再按批次写出。

### 5.11 逐像素半透明合成 OIT（M2-06，已实现）

- **为什么不是逐三角形排序**：物体级排序的失败模式是「同一个 mesh 自己穿过自己」与「两个各自有前后关系的物体互相穿插」——前者根本没有物体序可用，后者不存在全序。逐三角形排序要按重心深度排全部三角形（每帧 CPU 排序 + 索引缓冲重写），代价随透明三角形数增长，且对实例化流不成立。故选加权混合 OIT：片元级、顺序无关、与实例化天然兼容。
- **通道结构**：主 HDR 通道先画天空背景、再画不透明，但**不再画透明**；通道结束后另开一个渲染通道，颜色目标为两张全屏累加贴图（`RGBA16F` 存 `color·α·w, α·w`；`R16G16_FLOAT` 存 `w, ln(1-α)`），深度目标以 `LOADOP_LOAD` 复用主通道深度（`store_op` 因此从 `DONT_CARE` 改成 `STORE`），两张目标 `LOADOP_CLEAR` 清零、混合固定 `ONE/ONE/ADD`，管线关闭深度写、深度比较 `LESS`、cull 模式由双面决定。合成不新增全屏 pass，而是折进已有的 tonemap 通道。
- **权重**：`w = clamp(pow(α·0.9+0.1, 3) / (0.1 + zb²) · 0.1, 2e-4, 1)`，`zb = clamp(viewDistance / depthRange, 0, 1)`。深度用**世界空间视距**而不是 `SV_Position.z`——投影深度各后端约定不同，视距不会。`depthRange = |camera - boundsCenter| + boundsRadius` 每帧算好经 `SceneFramePS::oitParams.x` 下发，因此取景越近、同一段世界距离的权重差越大；把常数写死在着色器里会让 C++ 与 Slang 各持一份真相。上界 1 是给 fp16 累加用的：300 层也不会溢出，且分辨率无关。
- **覆盖度用 ln 而不是 Σαw/Σw**：朴素加权混合把覆盖度写成权重平均，结果是「层数的加权平均 α」，两层玻璃就只有单层的浓度——修复前实测比排序路径明显偏淡（720p 截图通道和最大差 162）。前到后合成的真实覆盖是 `prod(1-αᵢ)`，取对数即变成可加和，于是 `R16G16_FLOAT` 的 G 通道累加 `ln(1-α)`，tonemap 里 `coverage = 1 - exp(max(Σln, -30))`，颜色按 `coverage / alphaEst` 重新缩放。代价是零额外带宽（本来就要写这张目标），换来两条可验证的代数性质：单层严格等于 `SRC_ALPHA` 混合；等色多层严格等于排序混合。`α` 先夹到 0.999 保证 `ln` 有限。
- **与阴影通道的兼容**：OIT 片元走同一份 `shadeScene`，因此透明表面自身照样采样阴影图与 IBL；`buildDrawList` 依旧把 BLEND 排除在投射列表外（`transparency_showcase.glb` 15 个 primitive 只有 6 个 caster），所以玻璃不会投影，但地面阴影照常透过玻璃可见——合成发生在 tonemap，读的是已经带阴影的 HDR 背景。实测开关阴影全帧有 2625 个像素不同（其中 2622 个通道和 >8），差异落在玻璃覆盖的地面阴影带上。
- **与实例化/天空的顺序约定**：OIT 段的累加与顺序无关，所以透明段第一次允许合批（`appendRegion(transparentDraws_, instancingEnabled_ && oitEnabled_, …)`）；`--no-oit` 保持 M1 的「一批一实例 + 远到近」。OIT 通道在主 HDR 通道 `SDL_EndGPURenderPass` 之后另起，自己绑定管线、材质与累加目标，与天空/场景通道的绑定状态无关。
- **回退与占位**：`--no-oit` 完全走 M1 路径（`pbr_showcase.glb` 的 720p 截图与 M2-04/M2-05 基线逐字节一致，是这条回退的判据）。OIT 打开但某帧累加目标缺失（resize 竞态等）时，tonemap 用 1×1 占位贴图绑定并把 `oitEnabled` 置 0，透明物体那一帧不出现但画面不会坏——占位贴图无条件创建，否则这条分支自己会绑定空纹理。
- **开销**：每帧两张全屏目标（12 B/px）× 2 帧在飞，720p 约 21.1 MiB、1080p 约 47.5 MiB 额外显存；300 层重叠压力资产 Release 实测 720p 1.97–1.98 ms/帧 vs `--no-oit` 1.98–2.04，1080p 3.66–3.72 vs 3.57–3.61（+3%），而 draw 数因透明合批从 303 降到 4。默认 `pbr_showcase.glb` 两条路径差异在噪声内。

坑点：把覆盖度写成 `Σαw/Σw` 看起来只是近似细节，实际会让所有多层玻璃整体变淡，且无法用单测发现（单层性质照样成立）——必须同时断言「等色多层 == 排序混合」；权重目标的通道数也是正确性的一部分，`R16G16_FLOAT` 的 G 通道一旦被省掉（例如退回 `R16_FLOAT`），`ln(1-α)` 会被静默丢弃、`sums.y` 恒为 0，覆盖度归零使透明物体整片消失，而着色器不会报任何错。

### 5.12 点光/聚光（M2-07，已实现）

- **导入**：顶层 `extensions.KHR_lights_punctual.lights[]` 是灯定义，节点的 `extensions.KHR_lights_punctual.light` 是实例。每个引用节点按世界矩阵生成一个实例：位置取世界平移列，方向取世界 `-Z`（glTF 灯光朝向）；同一灯被多个节点引用会产生多个实例，与 mesh 复用语义一致；节点缩放不影响强度。引用越界、缺 `light` 字段、未知 type 均加载失败并带节点/灯索引。
- **缺省值**：`color` 缺省白、`intensity` 缺省 1、`range` 缺省 0（无限远）、spot `innerConeAngle = 0`、`outerConeAngle = π/4`。角度在导入时转成余弦，并把 `innerCos` 夹到 `outerCos + 1e-4` 以内，避免着色器里退化成零宽度的 `smoothstep`。
- **关键光策略**：场景中**第一个** directional 实例取代内置太阳——方向、颜色、强度、阴影矩阵与天空太阳盘都来自它；其余 directional 作为无阴影方向灯进入 punctual 数组。场景里有灯但没有 directional 时关键光强度为 0、跳过阴影通道并打印 warning，环境光/IBL 照常。`--no-gltf-lights` 完全退回内置太阳 + 无 punctual 灯，用于回归对照。
- **上限与选择**：`light::kMaxPunctualLights = 8`，C++ 与 `SceneLightsPS` 数组共用同一个数字。超过时按重要性 `intensity / max(dNear, 0.5)²` 降序保留前 8（`dNear` 是灯到场景 AABB 的最近距离，directional 记 0；同分按导入顺序稳定）；`range > 0` 且 `dNear > range` 的灯对场景贡献恒为 0，直接丢弃。选择在加载后一次完成、不随相机变化；range 丢弃与上限丢弃分别计数并记录一次。
- **GPU 布局**：PS `b2, space3` 的 `SceneLightsPS` 528 B = `counts`（x = 活动灯数）+ 8 × 64 B；每灯 4 个 `float4`：position+range、direction+type（0 directional / 1 point / 2 spot）、color+intensity、cone（innerCos/outerCos）。scene 与 oit 片元共享同一绑定与同一份 `shadeScene`，因此透明表面和主通道拿到完全相同的光照；sky/tonemap/shadow/debug 管线不声明该缓冲。
- **着色**：直接光 BRDF 抽成 `shadeDirectLight()`——关键方向光调用一次并保留原有运算顺序（锁住既有像素基线），punctual 循环最多 8 次。point/spot 用 `1/max(d², 1e-6)`，`range > 0` 时再乘 UE4 距离窗 `saturate(1-(d/r)^4)²` 让边界平滑归零；spot 额外乘 `smoothstep(cosOuter, cosInner, dot(-L, axis))`。directional 不衰减。
- **阴影**：仍只有关键方向光投影（沿用 §5.7 的单张 shadow map）；点光/聚光不投影但照常参与直接光；BLEND 仍不投影。关键光强度为 0 时 `shadowParams.w = 0` 且不提交阴影通道。
- **单位与校准**：directional 强度直接沿用内置太阳的标度（默认 4.4），即把 glTF 的 lux 值按同一数字使用；point/spot 以 candela 理解，着色端乘 `1/d²`。两者物理单位不同，`--light-scale <k>`（默认 1，0..1000）只缩放导入灯强度，用于核对导出器单位，不改变内置太阳。
- **验收**：`lights_showcase.glb`（directional + spot + 冷暖点光 + 衰减球列）三种灯可见、spot 边界清晰、点光按平方反比衰减、方向光阴影方向正确；`light_probe.glb` 把「16 cd @ 2 m / 4 cd @ 1 m / 4 cd spot @ 1 m」放在等照度位置，曝光 1.1 下三个 pad 中心的同通道跨 pad 差 ≤2.1/255；`--no-gltf-lights` 与带灯渲染差 109,795 个像素，证明导入灯确实接管了关键光；无灯资产的既有基线逐字节不变。

坑点：`innerConeAngle == outerConeAngle` 会让 `smoothstep` 除零，导入期必须夹开；灯方向是节点世界矩阵的 `-Z` 而不是 `+Z`（glTF 灯光朝向与相机观察方向同为 `-Z`）；节点缩放不能乘进强度——candela 与位置无关，乘进去会让同一盏灯在不同缩放的节点下亮度不同。

### 5.13 材质扩展：UV 变换与自发光强度（M2-08，已实现）

- **范围**：只支持 `KHR_texture_transform` 与 `KHR_materials_emissive_strength`。五类 textureInfo（baseColor、metallicRoughness、normal、occlusion、emissive）各自可带 UV 变换；其他 `KHR_materials_*` 仍按 used=警告、required=失败处理。per-instance 材质覆盖与 UV1 不在本项。
- **导入**：`offset`/`scale` 必须是长度 2 的有限数值数组，`rotation` 必须有限，扩展 `texCoord` 必须为非负整数；缺省 `(0,0)`/`(1,1)`/`0`/沿用 textureInfo。畸形输入带材质名与槽位失败。`emissiveStrength` 缺省 1、必须有限且 ≥0，导入时乘进 `emissiveFactor` 并检查结果有限；GPU 端不新增字段。
- **UV 语义**：`uv' = offset + R(rotation) · diag(scale) · uv`，即 `m00 = cos·sx`、`m01 = −sin·sy`、`m10 = sin·sx`、`m11 = cos·sy`，offset 在旋转/缩放之后相加。只改变采样坐标，不移动顶点。CPU 参考实现位于 `src/asset/texture_transform.h`，`mr_render` 覆盖矩阵、apply、恒等判定与逆矩阵（含退化）。
- **texCoord**：引擎仍只有 UV0。扩展覆盖值或核心 `textureInfo.texCoord` 非 0 时警告一次并强制 UV0；扩展显式覆盖为 0 时不警告。这是回退而不是 UV1 支持。
- **GPU 布局**：`SceneMaterialPS` 从 64 B 增至 224 B：保留 4 个 float4 头，新增 `uvTransformA[5]`（`m00,m01,m10,m11`）与 `uvTransformB[5]`（`offset.xy`），每槽 32 B。恒等变换也显式写入，shader 不做「扩展是否存在」的分支；scene/OIT/shadow 共用该结构，shadow 只用 baseColor 槽。C++ 与 Slang 在结构定义处各有一份大小/偏移断言。
- **法线贴图**：用变换后的 UV 采样。顶点带切线时按 UV 矩阵线性部分的逆变换切线基：`T'=(m11·T−m10·B)/det`、`B'=(−m01·T+m00·B)/det`，再分别对 N 正交化并归一化；`tangentSign` 在进入该步骤前已经作用。`det = m00·m11 − m01·m10` 接近 0 时回退未变换切线帧并在导入时警告一次。无顶点切线的网格用变换后 UV 的屏幕空间导数 TBN。
- **阴影兼容**：shadow 片元的 alphaMask 丢弃必须用变换后的 baseColor UV，否则 MASK 主通道轮廓与投影会错位；深度-only 状态、实例流与阴影矩阵不变。
- **验收**：`material_extensions_showcase.glb` 的贴图球/MASK 板/strength 4 自发光球方向正确，`--shadow-map-debug` 确认 MASK 阴影镂空随变换；`uv_transform_extended` 与 `uv_transform_baked` 在 720p Release 下最大差 1 LSB（232 个像素，Debug 239 个均 ≤1 LSB）；带顶点切线的 `uv_transform_tangents_{extended,baked}` 有 1523 个像素差 1 LSB、2 个像素略高（单像素最大 11，源于插值后逆变换与逐顶点烘焙帧的非线性差异）；六份无扩展基线逐字节一致。

坑点：`SceneMaterialPS` 的槽位顺序必须与 GPU 端数组下标一致（0 baseColor、1 metallicRoughness、2 normal、3 occlusion、4 emissive），否则法线贴图会拿到 baseColor 的变换；Slang 侧不能把矩阵存成 `float2x2`（std140 的 16 B 对齐会让后面所有槽位错位），必须用两个 float4 数组；非均匀缩放下的切线逆变换是近似，不能宣称与 MikkTSpace 逐位一致。

### 5.14 MSAA 离屏解析（M2-09，已实现）

- **开关与能力查询**：`--msaa N` 接受 1/2/4/8，默认 4，采样数在启动时固定，运行期与 resize 都不改变。初始化对 HDR 颜色、深度以及 OIT 开启时的权重格式调用 `SDL_GPUTextureSupportsSampleCount`，从请求值逐级 8→4→2→1 回退，回退时打印 warning；本机 GTX 1650/D3D12 对 `RGBA16F`、`D32_FLOAT`、`R16G16_FLOAT` 均支持 1/2/4/8。
- **目标与 resolve**：每帧在飞在 MSAA 开启时新增多采样 `msaaColor`（`RGBA16F`、仅 `COLOR_TARGET`）与 `msaaDepth`（`D32_FLOAT`），OIT 开启时再加多采样 `msaaOitAccum`（`RGBA16F`）与 `msaaOitWeights`（`R16G16_FLOAT`）；均为 1 mip、不带 `SAMPLER`。1× 的 `hdrColor`/`oitAccum`/`oitWeights` 保留为 resolve 目标，也是 tonemap 唯一读取的来源。主通道颜色 `STOREOP_RESOLVE` → `hdrColor`，OIT 通道两张目标各自 resolve；resolve 在 `SDL_EndGPURenderPass` 执行，`cycle_resolve_texture = false`。深度不 resolve（SDL_GPU/D3D12 不支持解析深度），OIT 通道直接以多采样深度做逐样本深度测试；`--msaa 1` 不分配任何多采样目标，仍走原 `STORE` 路径。
- **管线一致性**：`multisample_state.sample_count` 必须与附件采样数一致，因此 scene 的 4 条变体、OIT 的 2 条、sky 与 overlay line 都跟随 `sampleCount_`；shadow、tonemap、shadow-map debug 仍为 1×。管线的采样数在启动时随配置一次性创建，不在运行期重建。
- **覆盖与着色**：MSAA 只改善几何覆盖边缘（球体轮廓、地面网格、透明玻璃边界），不启用 alpha-to-coverage、sample shading 或 per-sample 着色；材质内部像素的着色次数与 1× 相同，所以成本主要是带宽与 resolve，而非片元着色。MASK 的 `discard` 发生在片元阶段，其镂空边缘不会因 MSAA 获得额外抗锯齿；阴影贴图仍为 1×，阴影边缘继续由 PCF 处理。
- **OIT 交互**：透明几何在多采样目标上逐样本深度测试，累加色与 `ln(1-α)` 权重在 resolve 时取平均，边缘像素的部分覆盖自然转为部分权重/覆盖度。但加权混合 OIT 本身是近似，MSAA 只是在其上再叠一层覆盖近似，不能宣称与解析排序等价。
- **显存**：4× 每帧约 116 B/px（1× HDR 8 + 4× HDR 32 + 4× 深度 16 + 1× 累加 8 + 4× 累加 32 + 1× 权重 4 + 4× 权重 16）。两帧在飞：1080p 约 458.8 MiB（较 1× 增加 363.9 MiB）、1440p 约 815.6 MiB、4K 约 1835.2 MiB；8× 4K 约 3353.9 MiB，需按目标硬件选择档位。
- **验收**：`--msaa 1` 与 M2-08 的六份 720p Release 基线逐字节一致；4× 相对 1× 的差异全部落在几何/透明边缘（`pbr_showcase` OIT 3585 px、单通道最大 180，`transparency_showcase` OIT 3745 px、最大 131，`material_extensions_showcase` 4005 px、最大 116），画面内部无变化；对比图见 `docs/images/m2-09-msaa-compare.png`。Release 4K 填充受限场景 1× 107.7 FPS → 4× 87.3 FPS（约 −19%），720p/1080p/1440p 的 1/2/4/8 档差异在会话噪声内。Debug `--gpu-debug` 120 帧、resize/最小化/全屏 4000 帧脚本均 0 验证错误。

坑点：多采样纹理不能同时带 `SAMPLER`，所以任何需要采样的后处理都必须读 resolve 后的 1× 目标；深度不能 resolve，OIT 的深度测试要直接绑定多采样深度而不是 1× 深度，否则样本与颜色不匹配；管线采样数与附件不一致时 D3D12 会在创建/绑定阶段直接报错，而不是静默降级；`--msaa` 非法值（如 3）必须在解析参数时失败，不能交给运行期四舍五入。

## 6. glTF 资产管线

### 6.1 数据流

```text
.glTF/.GLB
  → tinygltf 解析（JSON/二进制缓冲、URI 回调、图片回调）
  → 导入器规范化（节点世界矩阵、网格 primitive、材质、图片、sampler、包围盒）
  → asset::Scene（扁平顶点/索引 + 带世界/法线矩阵的 primitive + material/image/sampler）
  → Renderer GPU 上传（顶点/索引、每图 sRGB/线性纹理、sampler 去重）
  → 每帧绘制列表（视锥剔除 → 不透明/半透明排序 → 按实例键合批）
  → HDR 通道（多采样时 resolve 到 1×；天空背景 → 不透明 → `--no-oit` 半透明）→ OIT 累加（可选，同样 resolve）→ tonemap
```

### 6.2 导入规范

**网格**

- 规范顶点布局（首期）：位置 `float3`、法线 `float3`、切线 `float4`、UV0 `float2`、顶点色 `float4`；缺省属性填默认值。
- 索引统一转换为 `uint32`，简化管线；代价是显存增大，M3 再按需压缩。
- 只接受三角形列表（`TRIANGLES`）；strip/fan/其他 primitive mode 先拒绝并给出明确日志。
- 处理 accessor 的 `byteOffset`、`byteStride`、normalized、sparse；缺法线时按面积加权生成；缺切线时留空，由片元着色器用屏幕空间导数构造 TBN（与 glTF 规范 MikkTSpace 的偏差已记录，M2 评估引入 MikkTSpace）。
- 从 POSITION accessor 的 min/max 得局部 AABB；缺失时遍历计算。负 determinant 节点在导入时翻转每个 primitive 的三角形绕序，并记录警告；法线使用逆转置矩阵，双面材质在片元中按 `SV_IsFrontFace` 翻转。
- 图片在 CPU 侧按槽位生成 sRGB/线性两份 GPU 纹理；同一图片被多材质引用时共享，行对齐与 mip 见 §5.4。
- **几何复用（M2-05）**：解码以 `(mesh, primitive, 是否镜像)` 为键缓存 `GeometryRange`（索引区间 + 局部 AABB），命中就只追加一个 drawable、不再重复解码顶点/索引。不做复用则 N 个引用同一 mesh 的节点会产生 N 段不同的 `firstIndex`，实例合批的键永远不相等（见 §5.10）；镜像变换必须单独成段，因为绕序修正烧进了索引缓冲而不是运行期处理。

**节点与场景**

- 支持 `scene`/`scenes` 选择；默认使用 `scene` 或第一个场景。
- 节点保留 `matrix` 或 TRS 生成的世界矩阵；遇到剪切变换时警告（法线用逆转置），负缩放按 determinant 翻转绕序。M3 动画再改为在 TRS 上插值。
- 世界矩阵按层级递归计算，深度上限 64；多 primitive 的 mesh 展开为多个绘制项，共享同一节点的世界变换与包围盒。

**灯光（M2-07）**

- 顶层 `extensions.KHR_lights_punctual.lights[]` 为定义，节点 `extensions.KHR_lights_punctual.light` 为实例；每个引用节点按世界矩阵生成实例（位置 = 平移列，方向 = 世界 `-Z`）。spot 角度导入即转余弦并夹开退化区间，缺省值见 §5.12。
- 场景中第一个 directional 作为关键光接管太阳、阴影与天空太阳盘；其余灯按重要性保留最多 8 个进入 `SceneLightsPS`，range 不可达与被上限截断的数量分别记录。`--no-gltf-lights` 完全回到内置太阳，`--light-scale` 只缩放导入灯。

**材质与纹理**

| glTF | 引擎处理 |
| --- | --- |
| `baseColorFactor` / `baseColorTexture` | 因子为线性；纹理按 sRGB 采样；alpha 参与透明/裁切 |
| `metallicFactor` / `roughnessFactor` / `metallicRoughnessTexture` | 因子为线性；纹理 G=粗糙度、B=金属度，线性采样 |
| `normalTexture` / `scale` | 线性；TBN 与 Y 方向约定须与 SDL_GPU 纹理坐标一致；带 `KHR_texture_transform` 时用变换后 UV，并按 UV 矩阵逆变换切线基（见 §5.13） |
| `occlusionTexture` / `strength` | 线性，取 R 通道；与 MR 常打包为同一图；可独立 UV 变换 |
| `emissiveFactor` / `emissiveTexture` | 因子线性；纹理 sRGB；M2-08 起 `KHR_materials_emissive_strength` 在导入时乘进因子 |
| `KHR_texture_transform` | 五个贴图槽各自支持 offset/rotation/scale，`uv' = offset + R·diag(scale)·uv`；GPU 每槽 32 B（见 §5.13） |
| `alphaMode` | 已实现 OPAQUE/MASK/BLEND；BLEND 使用混合管线、关闭深度写、按视深排序 |
| `doubleSided` | 关闭背面剔除；双面光照按 `SV_IsFrontFace` 翻转法线 |
| `sampler` | 过滤/wrap 映射为 SDL_GPU sampler 缓存键；缺省 repeat/linear；未引用的 sampler 回退默认 |
| `texCoord` | 仅支持 UV0；核心 `textureInfo.texCoord` 或扩展覆盖值非 0 时警告并回退到 UV0（M2-08） |

**纹理坐标与色彩空间**

- glTF 图片原点与 SDL_GPU 纹理坐标原点都在左上角，**不做 V 翻转**；用 checker/UV 网格资产验证。
- 颜色贴图（baseColor、emissive）用 sRGB 纹理格式，数据贴图（normal、MR、AO）用线性格式；不要同时做手动 gamma 与硬件 sRGB 转换，避免双重编码。
- CPU mip 对 sRGB 贴图先解码到线性再平均，避免暗部被压暗；法线 mip 重新归一化；M3 再评估 GPU 生成。

**扩展策略**

- `extensionsRequired` 中出现不支持的扩展：加载失败并输出扩展名，不做静默降级。
- `extensionsUsed` 中不支持的扩展：警告后忽略。
- 已支持：`KHR_lights_punctual`（M2-07，见 §5.12）、`KHR_texture_transform` 与 `KHR_materials_emissive_strength`（M2-08，见 §5.13）。计划：M3 支持 `KHR_mesh_quantization`、`KHR_draco_mesh_compression`、`KHR_texture_basisu` 及常见材质扩展。
- 首期明确不支持 Draco、KTX2、basisu、GPU instancing 扩展；遇到时给出可执行的错误信息。

### 6.3 资产注册表与缓存

当前（M1）没有按路径键控的资产注册表：一次只加载一个模型，`asset::Scene` 直接拥有 CPU 顶点、索引、图片与 sampler 描述；渲染器上传后仍保留 CPU 副本（`scene_.images` 未释放）。图片按索引共享 sRGB/线性 GPU 纹理，sampler 全局去重，重复引用不会重复上传。加载是阻塞的，日志记录场景统计、导入耗时与上传字节。

目标（M2/M3 需要多模型、实例与异步加载时）：key 改为「规范化路径 + 资产类型」；GPU 资源由注册表拥有，场景持有句柄；顶点/索引与图片 CPU 副本在上传完成后释放；卸载/替换走设备空闲或 fence 后的延迟销毁。异步加载之前，加载阶段允许阻塞，但必须有耗时日志。

## 7. 场景、光照与剔除

- **场景图（已实现）**：glTF 节点递归展开为多个绘制项，导入期计算世界矩阵与包围盒；没有独立 ECS/组件系统，灯光与相机目前不在场景图中。
- **相机（已实现）**：单个透视相机，60° 垂直 FOV，轨道与飞行两种模式；轨道支持旋转/平移/滚轮缩放，飞行支持 WASD/QE、相对鼠标、Shift/Ctrl 调速与俯仰限制 ±89°；失焦释放鼠标。初始取景按场景 AABB 自动适配，正交投影留给阴影。
- **灯光（已实现）**：M2-07 起读取 `KHR_lights_punctual`——第一个 directional 取代内置太阳并拥有唯一阴影，point/spot 按重要性保留最多 8 个经前向循环着色（§5.12）；没有灯的资产保持内置太阳。环境光默认走 GPU 预计算的 IBL（§5.8），`--no-ibl` 或预计算失败时回退半球天空/地面近似。`--no-gltf-lights` 完全退回内置太阳，`--light-scale` 校准导入强度。M3 评估 Forward+ 与点光/聚光阴影。
- **绘制列表（已实现）**：每个可见 primitive 一条，含首个索引/索引数、世界矩阵、法线矩阵、材质/纹理/sampler、AABB、双面与 alphaMode。不透明项按双面 → 材质排序，半透明项按世界 AABB 中心视深从远到近；容器复用，运行期不逐帧分配。阴影列表单独维护，按材质排序，只含非 BLEND primitive。
- **剔除（已实现）**：CPU 6 平面视锥剔除（世界 AABB 8 角点），统计 visible/culled；阴影通道复用同一逻辑换光源视锥，且与相机剔除独立；M3 再加入 GPU 剔除/遮挡剔除。
- **包围盒（已实现）**：从 POSITION min/max 得局部 AABB（缺失时遍历计算），节点变换后取 8 角点包围；蒙皮/变形目标的包围盒在 M3 另行扩展。

## 8. 坐标、绕序与矩阵契约

这是最容易产生「模型上下颠倒/法线反了/阴影抖动」的区域，必须在 M0/M1 用测试资产与单元测试固定：

| 项目 | 约定 |
| --- | --- |
| glTF 世界 | 右手系，+Y 向上，+Z 为资产正面，-Z 为相机观察方向，单位米 |
| SDL_GPU NDC | x/y ∈ [-1,1]，+Y 向上；深度 z ∈ [0,1] |
| SDL_GPU 视口/纹理 UV | 左上原点，+Y 向下 |
| 投影 | 相机 `glm::perspectiveRH_ZO`，阴影 `glm::orthoRH_ZO`；深度均为 0..1；相机裁剪面按场景包围盒推导（见 §3.3），默认下限 near 0.02 m / far 1000 m |
| 阴影 NDC → UV | 光空间 NDC x/y ∈ [-1,1]，UV = `(x*0.5+0.5, 0.5-y*0.5)`；不能把 NDC 直接当 UV |
| 阴影深度 | 接收深度 `ndc.z - bias`，与 D32 存储值比较，`receiver <= stored` 为可见；PCF 3×3 |
| 视图 | `glm::lookAtRH`；不启用 `GLM_FORCE_LEFT_HANDED` |
| 纹理 V | 不翻转；glTF 与 SDL_GPU 都是左上原点 |
| 顶点绕序 | glTF 正 determinant 为逆时针正面。实测在 GLM RH + `perspectiveRH_ZO` + CCW 外向几何下使用 `SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE` + `SDL_GPU_CULLMODE_BACK`；NDC 的 CCW 经视口变换后在渲染目标上仍为 CCW。负 determinant 节点在导入时翻转索引 |
| 矩阵存储 | GLM 列主序；Slang `column_major` 声明；统一乘法顺序 |
| 法线 | 模型空间 → 世界空间使用逆转置法线矩阵；双面材质在片元中翻转 |
| 半透明 | M2-06 起默认逐像素加权混合 OIT（§5.11）；`--no-oit` 退回 M1 的物体级远到近排序；不做逐三角形排序 |

**反 Z（reversed-Z）暂不采用**：标准 0..1 深度更直接，M1 先保证正确性；若大场景深度精度不足，M2 在相机/投影/深度比较/清屏值四处统一评估切换，避免零散修改。

## 9. 颜色与后处理

- 渲染全程在线性空间；纹理采样由 sRGB 格式完成解码，光照计算与混合在线性空间进行。
- 主颜色目标使用 RGBA16F HDR，保留高光与自发光超出 1.0 的值。
- MSAA（M2-09）：默认 4× 在 `RGBA16F`/`D32_FLOAT` 多采样目标上光栅化，通道结束 resolve 到 1× HDR；tonemap 仍只采样 1× 结果，因此曝光/ACES/截图的链路与 `--msaa 1` 完全相同。MSAA 只做几何覆盖抗锯齿，不是后处理 AA（FXAA/TAA 不在 M2）。
- 色调映射：曝光（EV）→ ACES 近似 → 输出；M1 即固定为这条链路，避免后期再改所有材质的输出假设。
- 交换链可能是 sRGB，也可能是 UNORM。M0 实测 D3D12 交换链为 `B8G8R8A8_UNORM`，因此在 tonemap 末端做一次精确 sRGB 编码；若未来后端返回 sRGB 交换链，则输出线性值交由硬件编码。**二者只能选其一。**
- Alpha：OPAQUE/MASK/BLEND 均可用；BLEND 在 HDR 之后由独立的累加通道收集（`RGBA16F` + `R16G16_FLOAT`），在 tonemap 通道最前面、曝光与 ACES 之前合成，因此透明层与不透明层走完全相同的色调映射链路，混合始终在线性空间进行。
- 截图（已实现）：通过独立 command buffer 从离屏 RGBA8 目标回读并保存 **BMP**；处理行对齐与上下方向，不经过交换链，因此无头模式可用。

## 10. 性能策略

- **减少 CPU 开销**：视锥剔除、按管线/材质排序、实例化合批（M2-05 已实现，见 §5.10）、避免每帧堆分配（帧分配器）、避免逐 draw 管线创建。
- **减少 GPU 开销**：不透明前到后排序、mip/anisotropy、可选的深度预通道、阴影图尺寸与更新频率控制、Bloom 使用低分辨率链路。
- **透明的成本上限**：OIT 的额外开销是「透明覆盖像素 × 层数」的一次 MRT 写入加两张全屏目标的读写，与 draw 数无关；权重上界 1 让 fp16 累加不会溢出，也不需要为层数分配任何东西。产品化的 300 层全屏压力资产（`oit_layers_300.glb`）在 1080p 4× 下串行化 GPU 提交跨度中位数 49.67 ms，`--no-oit` 为 38.99 ms；实例化把 302 draw 合到 3，但覆盖层数带来的带宽成本仍在（§5.11、M2-10 快照）。这是最坏情况用例，不是默认场景成本。
- **MSAA 的成本与上限**：片元着色次数不随采样数增加（无 per-sample shading），主要成本是多采样附件的带宽与 resolve；4× 每帧约 116 B/px，是 1× 的 4.8 倍。M2-10 串行化基准（1080p 4×、3 次重复中位数）：720p 4× 墙钟 1.44 ms、1080p 4× 2.72 ms、1440p 4× 4.98 ms；GPU 提交跨度中位数从 1080p 1× 的 0.44 ms 升至 4× 的 0.45 ms、8× 的 0.90 ms（墙钟主要由 CPU/呈现主导）。4K 1×/2×/4×/8× 的 GPU 提交跨度中位数为 3.20/4.37/4.32/4.72 ms，4K 8× 目标约 3.35 GiB。默认 4× 是画质/显存折中，8× 在 4K 下需显式选择（§5.14）。
- **着色器变体最小化**：默认纹理代替分支；只保留 alphaMode、法线贴图等必要维度；管线 cache key 统一。
- **纹理与带宽**：M1 已用 CPU mip；M3 评估 GPU mip/KTX2；图片单边上限 8192、每模型最多 128 张。
- **度量（已实现）**：draw/visible/culled、FPS、帧耗时、上传字节与导入耗时会周期性输出；M2-10 新增 `--benchmark`，预热后统计 CPU（`renderFrame` 全程，含槽位 fence 背压）、record（录制 + tonemap + 提交）、GPU 提交跨度（提交后等待该帧 fence，串行化）与墙钟的 mean/median/p95/max，并输出 draw 统计。SDL 3.4.14 没有 GPU timestamp/query API，因此**没有逐 pass GPU 时间**；需要逐 pass 数据用 PIX/NSight。Debug 构建默认启用验证层。
- **参考硬件与预算（M2-10 冻结）**：Intel i7-9750H、23.9 GiB RAM、NVIDIA GTX 1650 4 GiB、驱动 32.0.16.2101、Windows 25620、D3D12/DXIL、静态 CRT。1080p 默认 4× 的 benchmark 场景 GPU 提交跨度中位数预算 **≤4.0 ms**，实测 0.45 ms；跨会话漂移约 20%，只做同会话/同硬件判定，>10% 回退需登记。
- **M1 基线（GTX 1650，1280×720，隐藏窗口、`--novsync`）**：Debug 约 1.10–1.20 ms/帧，Release 约 0.96–1.40 ms/帧（2 帧在飞后 CPU 等待减少，序列噪声仍大）；场景导入约 40–55 ms（Debug）与 13 ms（Release）。

### 10.1 M2-10 基准结果（2026-10-25）

Release、隐藏窗口、`--novsync`；每配置 3 次重复后取 run 级中位数（4K 8× 为 3×120 帧，其余 600 帧）。绝对值仅同会话/同硬件可比。

| 场景 | 1080p 4× 墙钟 ms（FPS） | GPU 提交跨度中位数 ms | draws / shadow draws / batches |
| --- | --- | --- | --- |
| `benchmark_showcase`（62 primitive / 10 材质 / 6 灯） | 2.72（368） | 0.45 | 12 / 9 / 10 |
| `pbr_showcase` | 2.79（359） | — | 12 / 9 / 10 |
| `instance_showcase` | 2.77（361） | — | 9 / 6 / 7 |
| `transparency_showcase` | 2.76（362） | — | 14 / 3 / 12 |
| `lights_showcase` | 2.78（360） | — | 6 / 4 / 4 |
| `material_extensions_showcase` | 3.00（333） | — | 6 / 4 / 4 |

| 对照 | 1080p 4× 墙钟 ms | GPU 中位数 ms | 结论 |
| --- | --- | --- | --- |
| 默认 | 2.72 | 0.45 | 基准 |
| `--no-oit` | 2.84 | 0.41 | +4.4%，透明不再合批（15 draws / 13 batches） |
| `--no-instancing` | 2.90 | 0.61 | +6.6%，64 draws / 62 batches |
| `--no-shadows` | 2.92 | 0.52 | +7.4%，shadow draws 0 |
| `--no-ibl` | 2.88 | 0.48 | +5.9%，draw 统计不变 |

开关对照均 <10% 且在会话漂移内；`--camera-zoom 0.3` 的剔除样本为 visible 46 / culled 16、draws 7 / batches 5（720p 1.82 ms、1080p 3.48 ms；相机拉近后剩余几何覆盖更多像素，因此不宣称提速）。M2-10 的全部 720p Release 像素基线（pbr/transparency 的 OIT 与 `--no-oit`、lights、probe、material extensions）与 M2-09 逐字节一致，未发现需修复的渲染回退。

## 11. 风险登记

| 风险 | 影响 | 概率 | 缓解 |
| --- | --- | --- | --- |
| SDL_GPU API 限制（4 个 uniform 槽、无 bindless、无 render graph） | 中高 | 中 | M0 冻结绑定与 uniform 方案；按实际限制设计材质/光照；避免提前抽象 |
| Slang 生成的 DXIL 未签名或被驱动拒绝 | 高 | 中 | M0 实测开发者模式下可加载；正式签名/校验与 CI 加载测试必须在发布前补齐，不能依赖开发者模式 |
| Slang 跨后端绑定布局差异（DXIL/SPIR-V） | 高 | 中 | D3D12 已实测；SPIR-V 只有编译校验，SDL Vulkan 的合并图像采样器适配留到 M4；升级 Slang 后重跑约定测试 |
| 静态 CRT 与 vcpkg 三元组不匹配 | 构建失败 | 高 | 统一 `x64-windows-static`；CI/本机配置检查；不混用 `/MD` 库 |
| glTF 复杂度（sparse、负缩放、材质扩展、骨骼） | 高 | 高 | 规范导入器 + 明确支持矩阵 + 测试资产；不支持的扩展显式失败 |
| 坐标/UV/矩阵/绕序错误 | 高 | 高 | 约定表 + 专用测试网格 + 截图回归；M0 就验证 |
| GPU 资源生命周期错误（在飞资源被释放/改写） | 高 | 低 | 2 帧在飞 + fence + 延迟释放（已实现）；Debug 验证层 |
| 色彩空间双重编码或漏编码 | 中高 | 中 | 固定 sRGB 纹理列表；M0 查询交换链格式；灰阶/彩条测试图 |
| 性能不达标（绘制数/材质变体/阴影） | 中 | 中 | 统计与预算；排序、实例化、变体合并；M3 再做 GPU 剔除 |
| 加权混合 OIT 是近似：异色多层、自发光高亮层的合成不等于真排序 | 中 | 中 | 覆盖度用 `ln(1-α)` 精确化，单层与等色多层两条代数性质进单测；异色多层以 `transparency_showcase.glb` 截图评估；`--no-oit` 保留逐像素对照 |
| MSAA 显存/带宽随采样数线性增长，4K 8× 可达 3.3 GiB | 中 | 中 | 采样数启动时可配、默认 4；能力查询逐级回退；1× 不分配多采样资源；4K 1×/4×/8× 性能已测，8× 仅在显存允许时手动开启 |
| tinygltf 图片链路只支持 PNG/JPEG | 中 | 高 | 首期接受；KTX2/Draco 列入 M3；不支持的资产明确报错 |
| Windows 非 ASCII 路径/打包资产根目录 | 中 | 中 | 使用 SDL IO 读取入口文件 + 自定义 tinygltf 文件回调；统一资产根；Linux 大小写敏感测试 |
| 无 GPU 的低配/远程环境 | 低 | 中 | 设备创建失败给出诊断；暂不承诺软件光栅/WARP 路径 |

## 12. M0/M1/M2 验证结果与遗留问题

已验证（2026-10-24 起，最新 2026-10-25）：

1. `slangc` 的 target/profile/entry/include/depfile 参数与 CMake 集成可稳定生成 9 组着色器（18 个 vert/frag）的 DXIL + SPIR-V；DXIL 在开发者模式下被 D3D12 加载。SPIR-V 仅有编译校验。
2. Windows 上 SDL_GPU 实际选择 D3D12；交换链为 `B8G8R8A8_UNORM`、SDR 合成、VSYNC。
3. 绕序对应关系：CCW 正面 + `SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE` + 背面剔除，纹理方向与深度均正确；负缩放节点翻转索引后显示正确。
4. GLM 列主序与 Slang `column_major` 直接匹配；各组 uniform 大小/偏移有 `static_assert`（含 `ShadowDebugPSUniforms`），渲染结果正确，无额外 padding 问题。
5. resize、最大化、最小化/恢复、全屏切换可重建离屏目标并恢复渲染；切换瞬间可能跳帧，稳定后正常。
6. `x64-windows-static` 链接一致，exe 无 MSVC 运行库 DLL 依赖；`slangc` 位于项目内 host tools。
7. RGBA16F 颜色目标、D32_FLOAT 深度、sRGB/线性双纹理、CPU mip 与 BMP 截图链路已验证；checker 掠射面摩尔纹消失。
8. glTF 导入已接入：GLB/GLTF、外部 URI、GLB 内嵌资源、sparse、interleaved/normalized、uint8/16/32 索引、缺法线生成、负缩放、Unicode/空格路径；夹具同时覆盖损坏 accessor、缺图片、非三角形与不支持的 required 扩展。
9. `pbr_showcase.glb` 的 10 个 primitive 在 720p/1080p 截图全部可见：金属/粗糙度球、法线贴图、贴图立方体、alphaMask、自发光、双面卡片、BLEND 卡片、负缩放节点与地面。BLEND 通过像素值对比确认 `SRC_ALPHA` 生效。
10. Debug/Release CTest 3/3（`mr_math`、`mr_gltf`、`mr_render`）；Debug `--gpu-debug` 无验证错误。
11. **多 primitive 索引教训**：glTF 索引是 primitive 局部的，合并到单一顶点/索引缓冲时必须加 `baseVertex`，否则后续 primitive 会引用首个网格的顶点。导入器已修正，`mr_gltf` 断言每个 primitive 的索引落在自身顶点区间。
12. 性能基线：1280×720 隐藏窗口/`--novsync` 下 Debug 约 1.23–1.29 ms/帧、Release 约 1.21–1.31 ms/帧（2 帧在飞后 CPU 等待显著减少）；阴影通道 9 次 draw，与关闭阴影差异在测量噪声内；导入约 40–55 ms（Debug）/6–13 ms（Release）。
13. 方向光阴影：光空间 15.63×15.63 m、9 个 caster；所有物体投影方向/接触一致，默认 bias + normal offset 下地面与曲面无可见 acne，bias=0 时出现预期条纹；1024/2048/4096 与 PCF 1/2 切换正常；`--shadow-debug` 灰度因子确认遮挡区域；`--gpu-debug` 下 resize/最小化/全屏/截图无验证错误。M2-02：`--shadow-map-debug` 在 720p/1080p 正视整张 2048² 深度图（等比、2px 边框、空纹素背景），`--shadow-frustum-debug` 的黄色光锥/青色 AABB 线框与场景对齐；两次独立 frustum 渲染逐像素一致；默认 1080p 渲染与 M2-01 基线逐像素一致；连续 150 帧 map/frustum 会话无验证错误；frustum 调试额外 1 次 draw，帧耗时差异在噪声内。

14. IBL（M2-03）：启动时以离屏 pass 生成辐照度 32²、预过滤 128²×8 mip 与 256² BRDF LUT，常驻约 1.30 MiB；M2-04 之前还包含 env 立方图 256²×6 mip（共 91 pass、Release 约 6.5 ms），现在改读常驻天空立方图，剩 55 pass、Release 8.4–9.1 ms。1080p 截图下金属球出现天空/地面反射与地平线带，粗糙度球与马赛克立方体反射随粗糙度变宽；`--no-ibl` 时镜面球退化为硬边两色；Debug 与 Release 的 720p IBL 截图逐字节一致（PSNR = inf）。D3D12 调试层在两条路径下均无 error（IBL pass 改用 `LOADOP_DONT_CARE` 后消除了 91 条 clear-value 提示）；resize/最大化/最小化/全屏/关闭 3000 帧脚本退出码 0 且 IBL 只预计算一次；Release 1920×1080 `--novsync` 约 2.10–2.19 ms/帧，与 `--no-ibl` 的 2.10–2.15 ms/帧差异在噪声内。

15. 天空立方图（M2-04）：`sky_cube.slang` 启动时 48 个 pass（8 mip × 6 面）生成常驻 512²×6 面×8 mip `RGBA16F`（16.00 MiB、Release 2.2–3.0 ms），背景与 IBL 卷积共用它。720p/1080p 截图确认地平线环绕无接缝、天顶在上；`--shadow-debug` 轮廓无天空穿透，线框叠加仍在天空之上；`--no-ibl` 与开启 IBL 的天空条带逐字节一致（PSNR = inf）。Release 1920×1080 `--novsync`/1800 帧：绘制天空 2.51–2.64 ms/帧、跳过天空 2.71–2.73 ms/帧，差异在噪声内（本机跨会话绝对值漂移约 20%，仅同会话可比）；3000 帧窗口稳定性脚本退出码 0，立方图只生成一次。Debug 与 Release 的 720p 截图有 1 个像素相差 1 LSB（天空采样方向的浮点舍入），不再是逐字节一致。

16. 实例化合批（M2-05）：per-draw 变换常量缓冲改为 slot 1 实例速率顶点流，剔除后的绘制列表按 `InstanceKey{firstIndex,indexCount,material,doubleSided}` 归组，每帧按「不透明 | 透明 | 阴影」三段重打包进单一实例缓冲。新夹具 `instance_showcase.glb`（51 draw / 7 段共享几何）实测 batches 12、draws 14（`--no-instancing` 为 51/53），阴影段 45 投射 → 6 draw；`pbr_showcase.glb` 的 720p 截图与合批前的 M2-04 基线逐字节一致，新夹具的合批与逐绘制两张截图亦逐字节一致（矩阵列序还原与批次顺序的判据）。937 实例压力资产：draws 939→4、shadow 937→2，320×180 低填充 0.95 vs 1.09 ms/帧（1052 vs 914 FPS），720p 下 1.53 vs 1.66 ms（填充率主导）。Debug/Release 构建无新增警告、CTest 3/3，Debug 开验证层 3000 帧 + resize/最大化/最小化/全屏/关闭脚本退出码 0、0 error（默认模型与新夹具各一次）。
17. 逐像素半透明（M2-06）：透明几何从主通道拆到独立的加权混合累加通道（`RGBA16F` + `R16G16_FLOAT`，`ONE/ONE/ADD`、关闭深度写、深度 `LOADOP_LOAD`），合成折进 tonemap。新夹具 `transparency_showcase.glb`（15 primitive / 12 材质：单 primitive 内自相交的双球壳、两个互相穿插的球、5 层面板堆、遮住阴影的帘、MASK 卡片、不透明投射体）在 720p 下 OIT 与 `--no-oit` 有 14456 个像素不同（单通道最大 35、通道和最大 85，其中 11396 个像素通道和 >8，PSNR 48.08 dB），差异集中在穿插带且左右对比可见硬边顺序错乱的消除。两条代数性质进 `mr_render` 单测：单层 == `SRC_ALPHA`（误差 <1e-5）、5 层等色 == 排序混合（<1e-4），另有权重随距离/α 单调、权重界内、顺序无关与退化包围盒界。回归：`pbr_showcase.glb` 的 `--no-oit` Release 720p 截图与 M2-04/M2-05 基线**逐字节一致**，OIT 与基线最大差 1/255、仅 315 个像素（PSNR 87.5 dB）。阴影兼容：6 个 caster 不变（BLEND 不投射），开关阴影全帧 2625 个像素不同、其中 2622 个通道和 >8。Debug/Release CTest 3/3、无新增警告；Debug 开验证层跑 `--gpu-debug` 截图与 3000 帧 `--novsync` 均 0 error、退出码 0；cdb 挂 D3D12 调试层复测 6 帧：0 validation error，clear-value 性能警告仍为每帧 1 条 color + 2 条 depth-stencil（两张累加目标清成全零、与创建默认值一致，不新增警告）；resize/最大化/最小化/恢复/关闭脚本（6 次尺寸切换 + 三种窗口状态）退出码 0、目标重建 9 次、0 验证错误；`--no-oit --no-instancing --no-shadows --no-ibl`、`--shadow-map-debug`、`--shadow-frustum-debug`、`--no-oit --shadow-debug` 四种组合各 3 帧无错误。性能（Release、隐藏窗口、`--novsync`）：默认模型 720p 1.36–1.57 ms/帧、1080p 2.60–3.30 ms/帧，OIT 与 `--no-oit` 差异在噪声内；300 层压力资产 720p 1.97–1.98 vs 1.98–2.04、1080p 3.66–3.72 vs 3.57–3.61（+3%），draws 303→4。
18. `mr_math` 布局断言失败的根因（复盘）：`tests/test_math.cpp` 与 `src/render/shader_types.h` 各保存一份 uniform 布局期望值，M2-01 给 `SceneFramePS` 加阴影字段（80→176，M2-03 加 IBL 后 192）时只同步了头文件；旧的一份运行期 `CHECK(sizeof(SceneFramePS) == 80)` 一直留在测试里。它之所以长期「通过」：M2-01 期间一次 Debug 构建在 `renderer.cpp` 处 `ninja: build stopped`（SDL_GPUViewport 字段名错误），测试目标没有重新编译链接，随后单独跑的 `ctest` 用的仍是上一版二进制。现已把期望值收敛到头文件（编译期，所有 TU 包含即校验），测试删除重复检查，并把 `out/test-*.bat` 改为先构建再 ctest、构建失败即退出。反向验证：把头文件断言临时改成 176，Debug 构建退出码 2（`mr_core` 与 `mr_tests` 同时 FAILED），`test-debug.bat` 未进入 ctest 即退出码 1；恢复后 Debug/Release 均 `3/3 tests passed`。M2-06 给 `SceneFramePS` 再加一个 `float4`（192→208）时只改头文件一处断言，测试二进制靠包含同一份头文件自动跟上，没有第二份期望值可漂移。
19. 点光/聚光（M2-07）：`KHR_lights_punctual` 的导入（类型/默认值/父节点旋转/多节点复用/越界与未知类型）与选择/衰减数学（1/d²、range 窗、spot 边缘、0.5 m 重要性下限、range 不可达、前 8 截断）分别进 `mr_gltf` 与 `mr_render` 单测。新夹具 `lights_showcase.glb`（1 directional + 1 spot + 2 point + 衰减球列）加载出 4 个实例，关键光强度 1.40，选中 3 个 punctual、0 丢弃；`light_probe.glb` 三个 pad 中心在曝光 1.1 下为 (233.5,234.8,236.0)/(235.6,236.5,238.0)/(233.6,234.7,236.5)，同通道跨 pad 差 ≤2.1/255；曝光 0.5 下 ≤5.4/255（视角相关高光），`--light-scale 0 --exposure 0.5` 只剩环境光时三个 pad 一致。`--no-gltf-lights` 与带灯渲染差 109,795 个像素，确认导入灯接管了关键光；无灯资产 `pbr_showcase.glb` 的 OIT 与 `--no-oit` 720p 基线分别与 M2-06/M2-04 逐字节一致。Debug/Release CTest 3/3，Debug `--gpu-debug` 120 帧 0 验证错误；Release 720p `--novsync` 3000 帧均值 590–670 FPS，与 M2-06 同量级。顺带修复天空顺序（§5.9）：天空改为通道第一笔，纯透明场景的 `--no-oit` 路径恢复，所有既有基线仍逐字节一致。
20. 材质扩展（M2-08）：`KHR_texture_transform` 与 `KHR_materials_emissive_strength` 的导入、五槽位矩阵、`texCoord` 回退、`emissiveStrength` 乘算与五类畸形夹具进 `mr_gltf`；UV 矩阵/逆矩阵与切线基参考值进 `mr_render`。`SceneMaterialPS` 64→224 B（`uvTransformA[5]` + `uvTransformB[5]`），scene/OIT 各自按槽位采样，shadow 的 alphaMask 复用变换后的 baseColor UV；顶点切线按 UV 线性部分的逆变换后再正交化，无切线仍用导数 TBN。`material_extensions_showcase.glb` 的贴图球、MASK 板与 strength 4 自发光球显示正确，`--shadow-map-debug` 确认 MASK 镂空轮廓随变换。等价性：`uv_transform_extended` vs `uv_transform_baked` 在 720p Release 下最大差 1 LSB、232 个像素不同（Debug 239 个、≤1 LSB）；带顶点切线的对照资产有 1523 个像素差 1 LSB、2 个像素超过 1（单像素最大 11，属插值后逆变换与逐顶点烘焙帧的非线性差异）。六份无扩展 720p Release 基线（pbr OIT/`--no-oit`、transparency OIT/`--no-oit`、lights、probe）逐字节一致。Debug/Release CTest 3/3、无新增警告；Debug `--gpu-debug` 下 showcase/uv extended 各 120 帧、切线资产 30 帧均 0 验证错误。Release 720p `--novsync` 3000 帧采样均值：pbr 630.6 FPS、showcase 631.8 FPS，与 M2-07 的 590–670 同量级。
21. MSAA 离屏解析（M2-09）：`--msaa 1/2/4/8`（默认 4，非法值退出码 1），启动时用 `SDL_GPUTextureSupportsSampleCount` 查询 `RGBA16F`/`D32_FLOAT`/`R16G16_FLOAT` 并按 8→4→2→1 回退（本机全支持，未触发）。主 HDR 通道与 OIT 累加通道在 N× 目标光栅化后以 `STOREOP_RESOLVE` 写入既有 1× 目标，深度复用多采样目标且不 resolve；scene/OIT/sky/overlay 管线采样数与附件一致，shadow/tonemap/debug 保持 1×。`--msaa 1` 与 M2-08 六份 720p Release 基线逐字节一致（pbr OIT/`--no-oit`、transparency OIT/`--no-oit`、lights、probe），`material_extensions_showcase` 也与 M2-08 展示基线一致。4× 相对 1× 的差异只落在边缘：pbr OIT 3585 px（单通道最大 180）、transp OIT 3745（131）、material ext 4005（116）、pbr `--no-oit` 3585、transp `--no-oit` 3790；2× 2415（204）、8× 4169（180）。对比图 `docs/images/m2-09-msaa-compare.png` 可见球体轮廓、地面网格与 OIT 玻璃边界变平滑。显存 4× 约 116 B/px，两帧在飞 1080p 约 458.8 MiB（较 1× +363.9）、1440p 815.6、4K 1835.2，8× 4K 3353.9。Release 隐藏/`--novsync`：720p 1×/2×/4×/8× 依次 658.2/651.2/677.2/664.4 FPS，1080p 339.9/346.4/343.6/333.5，1440p 两轮 211–221/203–221/202–203；填充受限的 4K 1× 107.7 → 4× 87.3（约 −19%）→ 8× 88.3。Debug/Release CTest 3/3、无新增警告；Debug `--gpu-debug` 下 pbr/transparency 各 120 帧 4× 0 验证错误，resize/最小化/全屏 4000 帧脚本 9 次重建、8 次尺寸变化、0 验证错误、退出码 0；`--shadow-frustum-debug`/`--shadow-map-debug`/`--no-oit`/`--no-ibl`/`--no-shadows`/`--no-instancing` 组合正常。
22. 性能与回归（M2-10）：新增 `benchmark_showcase.glb`（62 primitive/10 材质/6 灯，draws 12 / shadow 9 / batches 10）与 `oit_layers_300.glb`（300 张 α=0.04 双面卡）；`--benchmark` 统计 CPU（含 fence 背压）、record、GPU 提交跨度（串行化 submit→fence）与墙钟的 mean/median/p95/max，`--camera-yaw/pitch/zoom` 让剔除样本可脚本化。参考硬件冻结为 i7-9750H / 23.9 GiB / GTX 1650 4 GiB / 驱动 32.0.16.2101；1080p 4× benchmark 场景 GPU 提交跨度中位数 0.45 ms（预算 4.0 ms），墙钟 2.72 ms / 368 FPS；720p/1080p/1440p/4K 的 1/2/4/8× 矩阵见 §10.1 与清单 M2-10 快照。开关对照（`--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl`）墙钟 2.84–2.92 ms，相对默认 +4.4%～+7.4%，均 <10%；剔除样本 visible 46 / culled 16、draws 12→7。300 层 OIT 在 1080p 4× 下 OIT/`--no-oit` GPU 中位数 49.67/38.99 ms，OIT 与排序路径中心最大差 3/255、无 NaN。全部 720p Release 基线（pbr/transparency 的 OIT 与 `--no-oit`、lights、probe、material extensions）逐字节一致；Debug `--gpu-debug` 基准场景 120 帧与 300 层 60 帧 0 验证错误；resize/最小化/全屏 4000 帧退出码 0、9 次目标重建、0 验证错误。未发现需修复的回退；M2-10 只新增计时与相机 CLI，未改渲染结果。

遗留风险与未完成项：

- DXIL 签名与无开发者模式加载未验证，发布路径缺失。
- SPIR-V 与 SDL Vulkan 的合并图像采样器不兼容，Vulkan 运行留到 M4。
- 通用管线缓存、Debug 断言与 10 分钟长稳尚未完成；2 帧在飞、fence 回收与运行期目标延迟释放已补齐。
- 缺切线仍用导数 TBN（带切线的网格在 UV 变换下使用逆变换后的切线基）；无 Bloom/FXAA/TAA。
- OIT 是加权混合近似：单层与等色多层精确，**异色多层**的颜色是权重平均而非真正的前到后合成，层数多时颜色会互相「抹平」；累加目标为 fp16，极亮自发光层堆叠理论上可损失精度（权重上界 1 已排除溢出）。不做逐三角形排序，也不处理透明物体之间的相对投射（BLEND 不写阴影）。
- IBL 环境来自解析天空而非外部 HDR 贴图，且只在启动时预计算一次，不支持运行期切换环境；辐照度/预过滤样本数与贴图尺寸为编译期常量。
- 天空同样是程序化解析模型（不支持外部 HDR 全景/立方图资产），立方图在启动时一次性生成、常驻 16.00 MiB，运行期改变光照需要重新生成。
- 阴影为单张关键方向光 shadow map，无 CSM/光锥裁剪；PCF 固定 3×3；低角度光可能需要按场景调 bias/normal offset。调试视图只覆盖当前关键光源与整张 shadow map，线框关闭深度测试（可透过几何看到），仅用于诊断。
- 点光/聚光：只有关键方向光投影，punctual 灯无阴影、无 cookie/IES；上限固定 8 个、按加载时重要性截断，无 Forward+/分簇，也尚未做光源视锥剔除；directional 按 lux 沿用内置太阳标度而 point/spot 按 candela，单位不一致，需要 `--light-scale` 校准；range 窗是 UE4 平滑近似（glTF 只定义 cutoff），spot 半影为固定 `smoothstep`，无纹理调制。
- 实例化：合批按 key 首现顺序排布，会打乱不透明批次的全局前到后顺序（只影响 overdraw）；实例缓冲每帧全量重传，无脏区间/增量更新；未接间接绘制与 GPU 剔除；per-instance 颜色/材质覆盖仍留待后续。主相机视锥的部分剔除样本已由 M2-10 的 `--camera-zoom 0.3` 补齐（visible 46 / culled 16、draws 12→7、batches 10→5），阴影段也验证了剔除与重打包共存。
- 材质扩展：仍只支持 UV0，扩展 `texCoord` 非 0 或核心 `texCoord` 非 0 时警告并回退；非均匀缩放下切线基是近似，det <1e-8 时回退未变换帧；`KHR_texture_transform` 只覆盖五个核心 PBR 贴图槽，clearcoat/sheen 等材质扩展未实现；per-instance 材质覆盖仍不在范围内。
- MSAA：只有几何覆盖抗锯齿，无 alpha-to-coverage、sample shading、深度 resolve，也没有后处理 AA；MASK `discard` 轮廓不额外平滑，阴影贴图仍为 1×（边缘靠 PCF）；OIT 的 MSAA 合成是「权重平均 + 覆盖近似」而非解析正确；采样数启动时固定，运行期不能切换；显存随采样数线性增长，8× 4K 约 3.3 GiB；只在 D3D12 验证，Vulkan 运行路径留待 M4。
- 性能度量：`--benchmark` 的 GPU 数字是逐帧串行化的提交→fence 跨度，包含驱动/队列开销，不是流水线稳态的纯 GPU 执行时间，也没有逐 pass 数据；4K 墙钟受 CPU 提交与隐藏窗口呈现影响，波动明显；基准夹具是合成场景，不能替代真实游戏负载；尚无自动 leak detection、CI 性能门禁与跨机器预算校准。
- 没有按路径键控的资产注册表，CPU 图像数据上传后未释放；M2 引入多模型时补。
- 尚未用真实 Khronos 样例做回归，showcase 为自有生成资产；M2 引入阴影/IBL 时补外部样例与许可证记录。
- D3D12 clear-value 性能警告仍存在（执行警告，非验证错误；M2-08 及之前每 2 帧会话 2 条 color + 4 条 depth-stencil，来自 HDR 颜色目标与主/阴影深度目标；M2-09 默认 4× 后清屏目标集合改变，条数未单独统计，警告类别不变）。新增全屏 pass 若覆盖全部纹素，用 `LOADOP_DONT_CARE` 可避开。

## 13. 里程碑映射

- **M0**：工程基线、vcpkg/CMake 接入、窗口、设备、交换链、着色器构建、深度测试、带纹理的立方体、约定测试（已完成；2 帧在飞/延迟释放已在 M1 收尾补齐，签名遗留）。
- **M1**：静态 glTF PBR 查看器（HDR + ACES + 方向光/环境光 + 贴图 + mip + alpha 模式 + 剔除 + 相机 + 截图）（已完成）。
- **M2**：阴影（M2-01、M2-02）、IBL（M2-03）、天空盒（M2-04）、实例化（M2-05）、半透明增强（M2-06 逐像素 OIT）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）已完成，M2 收尾。
- **M3**：骨骼动画/变形、异步加载、LOD、GPU mip、Bloom/FXAA、KTX2、调试可视化。
- **M4**：Vulkan/Linux、Metal/macOS、发布打包、CI 与回归。

详细任务、优先级和验收标准见 [实施清单](implementation-checklist.md)。
