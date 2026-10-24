# 架构分析：mr 3D Renderer

本文是渲染器的技术分析，回答「用什么、怎么分层、数据怎么流动、哪些约定必须先固定、风险在哪里」。具体任务与验收标准见 [实施清单](implementation-checklist.md)，构建细节见 [构建与工具链](build-and-toolchain.md)。

> 状态说明（2026-10-24）：M0 垂直切片与 M1 静态 glTF PBR 查看器已落地（窗口、D3D12、DXIL、glTF 导入、PBR + 材质贴图、HDR/ACES、相机与剔除、2 帧在飞、截图、窗口冒烟）。本文同时记录已实现行为与后续目标；尚未实现的条目以清单勾选状态为准。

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
| 透明排序 |  | ✓（物体级） |  |  |  |
| IBL（辐照度 + 预过滤镜面 + BRDF LUT） |  |  | ✓ |  |  |
| 天空立方图背景（与 IBL 同源） |  |  | ✓ |  |  |
| KHR_lights_punctual / 点光聚光 |  |  | ✓ |  |  |
| MSAA 离屏解析 |  |  | ✓ |  |  |
| 骨骼动画/变形目标 |  |  |  | ✓ |  |
| Bloom/FXAA |  |  |  | ✓ |  |
| 异步加载/LOD/KTX2 |  |  |  | ✓ |  |
| Vulkan/Linux、Metal/macOS |  |  |  |  | ✓ |

M1 即「首个可用版本」，已完成（2026-10-24）；alpha BLEND 与双面材质提前到 M1 实现（物体级排序）。2 帧在飞/fence 回收已随 M1 收尾补齐。M2 方向光阴影（M2-01）、阴影调试（M2-02）、IBL（M2-03）与天空立方图（M2-04）已完成，其余 M2 能力仍在推进。所有 ✓ 均需通过清单中的验收项，不以「能跑」代替。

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

2026-10-24 实际布局：

```text
mr/
├─ vcpkg.json
├─ CMakeLists.txt
├─ CMakePresets.json
├─ assets/
│  ├─ models/
│  │  ├─ minimal_cube.glb
│  │  ├─ pbr_showcase.glb
│  │  └─ 外部 资产/外部场景.gltf
│  └─ textures/checker.bmp
├─ shaders/
│  ├─ scene.slang        # 4 个管线变体共用
│  ├─ shadow.slang       # 方向光深度-only
│  ├─ sky.slang          # 采样天空立方图的全屏背景
│  ├─ tonemap.slang
│  ├─ shadowmap_debug.slang
│  ├─ overlay_line.slang
│  ├─ sky_cube.slang     # 逐面逐 mip 渲染解析天空，生成常驻立方图
│  ├─ ibl_filter.slang   # 辐照度 / 镜面预过滤
│  ├─ brdf_lut.slang     # GGX BRDF 拆分和积分
│  └─ include/{mr_shared,sky_common,ibl_common}.slang
├─ src/
│  ├─ app/main.cpp
│  ├─ core/log.*
│  ├─ platform/window.*
│  ├─ gpu/device.*、resources.h
│  ├─ asset/gltf.*、texture.*、tinygltf_impl.cpp
│  └─ render/renderer.*、camera.*、frustum.h、shader_types.h
├─ tests/
│  ├─ test_math.cpp、test_gltf.cpp、test_render.cpp
│  └─ fixtures/          # sparse、interleaved、坏资产等
├─ tools/generate_test_assets.py
└─ docs/
```

构建期生成 `scene.{vert,frag}`、`shadow.{vert,frag}`、`sky.{vert,frag}`、`sky_cube.{vert,frag}`、`tonemap.{vert,frag}`、`shadowmap_debug.{vert,frag}`、`overlay_line.{vert,frag}`、`ibl_filter.{vert,frag}`、`brdf_lut.{vert,frag}` 的 DXIL/SPIR-V 九组着色器产物；运行期使用 stage 后缀 `vert`/`frag`（不是 Slang 的 `vertex`/`fragment`）。旧模板 `sample/` 与根 `include/` 仍不参与构建，后续清理；不纳入验收。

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
    R->>G: 主 HDR 通道：不透明 → 天空（远平面、深度测试）→ 半透明
    R->>G: tonemap 通道（ACES + 可选 sRGB）→ 交换链
    R->>G: submit + present（附槽位 fence）
    Note over R,G: 2 帧在飞；复用槽位前等待其 fence；截图前等待全部 fence
```

固定约定：

- **帧在飞 = 2**（M0 设计目标，M1 收尾实现），每帧独占 HDR/D32 目标与 command buffer；M3 再评估 3 帧以换取吞吐。
- 窗口最小化时交换链纹理可能不可用，必须跳过渲染并正确取消/提交空命令，不得解引用空纹理。
- 窗口尺寸变化使用像素尺寸（非逻辑尺寸）重建 HDR/深度目标；交换链由 SDL 管理，不手工重建。
- 帧间隔使用高精度计时器并做上限钳制（例如 100 ms），避免断点/挂起后物理式跳变；失焦时可暂停更新。
- VSync 默认开启；提供 `--novsync` 之类的诊断选项（具体 CLI 在 M0 冻结）。

当前实现状态：最小化时跳过并取消命令缓冲，dt 钳制与 FPS 统计已实现；失焦释放鼠标但继续渲染。**2 帧在飞已实现**：两套 HDR RGBA16F + D32 目标和两个 command buffer，提交时用 `SDL_SubmitGPUCommandBufferAndAcquireFence` 获取槽位 fence，复用槽位前只等待该 fence，CPU 不再每帧同步 GPU 空闲。resize 时旧目标进入延迟释放队列，按退役时仍存活的 fence 数量递减，归零后释放；截图路径等待全部 fence 后复用槽位 0 的目标，并通过独立 fence 同步回读。M1 的几何/纹理上传只发生在初始化阶段，加载完成后等待一次 GPU 空闲即可释放 staging。

### 5.3 GPU 资源生命周期

- **RAII 封装（已实现）**：`gpu::Texture`、`gpu::Sampler`、`gpu::Shader`、`gpu::Pipeline` 等独占包装，析构即释放；resize 重建的 HDR/深度/截图目标进入 `RetiredTargets` 队列，按在飞 fence 计数递减到 0 后释放，不阻塞主循环；关闭时仍以 `SDL_WaitForGPUIdle` 兜底。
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

1. **主 HDR 通道**：清屏后先画不透明几何，再画全屏天空背景（顶点着色器生成三角形、输出远平面深度、深度测试 `LESS_OR_EQUAL`、深度写关闭，因此只填充未被几何覆盖的像素），最后画半透明；颜色目标 RGBA16F，深度 D32_FLOAT。
2. **不透明**：按双面/材质排序，深度测试 + 写入；PBR 直接光照（方向光 + 半球环境光）、五类贴图、法线贴图、顶点色、alphaMask、双面法线翻转。
3. **半透明**：按世界 AABB 中心视深从远到近，关闭深度写，SRC_ALPHA/ONE_MINUS_SRC_ALPHA；不做逐三角形排序。
4. **色调映射**：全屏 pass，曝光 → ACES → 根据交换链格式决定是否手动 sRGB 编码。

M2 增量（阴影、阴影调试、IBL 与天空盒已实现）：

1. **阴影通道**：在主 HDR 通道前以深度-only pass 渲染方向光阴影图，αMask 投射、BLEND 不投射；主通道片元按光空间坐标采样并做 3×3 PCF。
2. **天空立方图通道**：启动时（主循环之前）逐面逐 mip 离屏渲染解析天空，得到常驻立方图；每帧的天空背景与 IBL 预计算都采样它（见 §5.9）。
3. **IBL 预计算通道**：启动时以一批全屏离屏 pass，从天空立方图生成辐照度立方图、镜面预过滤立方图与 BRDF LUT；每帧不再重算（见 §5.8）。
4. **不透明通道**：采样阴影与 IBL 环境光；背景与 IBL 共用同一张天空立方图，反射与画面不可能脱节。
5. 逐三角形透明排序仍不做；如需更高质量再评估 OIT。
6. MSAA 离屏解析（Bloom/FXAA 留到 M3）。

M3 增量：

- 可选深度预通道（减少过度绘制，需实测收益）。
- 骨骼动画/变形目标、多光源与 Forward+ 评估、GPU 剔除与 LOD、KTX2 压缩纹理。

**渲染通道拒绝「万能 RenderGraph」**：M1/M2 用显式阶段与显式资源依赖，等通道数量与重排需求真正出现后再抽象。

### 5.6 着色器、绑定与管线约定

已固化并实测的规则（M0/M1）：

- 入口点命名：`VSMain`、`PSMain`（计算阶段预留 `CSMain`）；`slangc` 用 `-entry` 显式指定，按入口与阶段分别生成产物。
- 着色器组：`scene`、`shadow`、`sky`、`sky_cube`、`tonemap`、`shadowmap_debug`、`overlay_line`、`ibl_filter`、`brdf_lut` 各一对 vert/frag，运行时加载 `scene.vert`、`scene.frag` 等十八个文件；构建目录另有 `-g` Debug 产物，不进版本库。`shadow` 组复用 `SceneFrameVS`/`SceneDrawVS`/`SceneMaterialPS` 与 baseColor 纹理槽；`overlay_line` 复用 `SceneFrameVS` 的 `viewProjection`；`sky`、`sky_cube` 与两个 IBL 组共用同一个「顶点 ID 生成全屏三角形 + `position.y` 取反」的顶点着色器写法。
- 运行时按 `SDL_GetGPUShaderFormats` 选择格式：D3D12 加载 DXIL，Vulkan 加载 SPIR-V。当前 SPIR-V 仅编译校验。
- **DXIL 可加载性**：实测 `slangc` 产物未签名，开发者模式下 D3D12 可加载；签名与生产验证仍未完成（M4）。加载失败必须在管线创建阶段立即报错。
- **绑定表（D3D12 space / Slang 声明 / C++ 结构）**：

| 阶段 | 槽位 | 资源 | 大小/内容 |
| --- | --- | --- | --- |
| VS | `b0, space1` | `SceneFrameVS` | 64 B：`viewProjection` |
| VS | `b1, space1` | `SceneDrawVS` | 128 B：`model`、`normalMatrix` |
| PS | `b0, space3` | `SceneFramePS` | 192 B：相机位置、方向光方向/强度、光色、天空/地面环境光、光 VP、阴影参数、阴影 texel 尺寸、IBL 开关与预过滤最大 mip |
| PS | `b1, space3` | `SceneMaterialPS` | 64 B：baseColor/emissive 因子、metallic/roughness/alphaCutoff/alphaMode、法线缩放/occlusion 强度 |
| PS | `t0..t4, space2` | 五类材质纹理 | baseColor、metallicRoughness、normal、occlusion、emissive |
| PS | `s0..s4, space2` | 对应 sampler | 每槽独立 sampler，可回退默认采样器 |
| PS | `t5/s5, space2` | 阴影图 + sampler | `D32_FLOAT`、nearest、clamp；阴影通道只绑定 baseColor `t0/s0` |
| PS | `t6/t7, space2` | 辐照度立方图 + 预过滤立方图 | `RGBA16F` cube；`iblParams.x` 为 0 时指向 1×1 占位贴图 |
| PS | `t8, space2` | BRDF LUT | `R16G16_FLOAT` 2D，uv = (NdotV, roughness) |
| PS | `s6..s8, space2` | IBL sampler | 三槽共用一个 linear/linear + CLAMP_TO_EDGE 采样器 |
| sky PS | `b0, space3` / `t0,s0 space2` | `SkyPSUniforms` + 天空立方图 | 64 B：仅逆 VP；立方图 512² `RGBA16F`，linear/linear + CLAMP，采样 mip 0 |
| tonemap PS | `b0, space3` / `t0,s0 space2` | `TonemapPSUniforms` + HDR 纹理 | 16 B：曝光、是否手动 sRGB 编码 |
| shadowmap_debug PS | `b0, space3` / `t0,s0 space2` | `ShadowDebugPSUniforms` + 阴影图 | 16 B：是否手动 sRGB 编码、目标宽高比；D32 采样，nearest/clamp |
| overlay_line VS | `b0, space1` | `SceneFrameVS` | 64 B：复用 `viewProjection`；无片元资源 |
| sky_cube PS | `b0, space3` | `SkyCubePSUniforms` | 96 B：面索引 + 光照/天顶/地平线/地面颜色；无纹理，直接求值解析天空 |
| ibl_filter PS | `b0, space3` / `t0,s0 space2` | `IblFilterPSUniforms` + 天空立方图 | 32 B：面索引、粗糙度、源 mip、模式（辐照度/预过滤） |
| brdf_lut PS | 无 | — | 积分只依赖 uv 与编译期样本数，因此既不绑定纹理也不绑定 uniform 缓冲 |

- SPIR-V 映射：顶点 UBO set 1、像素 UBO set 3、纹理与采样器 set 2；矩阵统一 `column_major`，GLM 列主序直接上传，无转置。
- 顶点属性：`TEXCOORD0..4` → location 0..4，依次为 position（float3）、normal（float3）、uv（float2）、tangent（float4）、color（float4）。布局不靠手写数字：属性偏移由 `offsetof(asset::Vertex, …)` 生成、`renderer.cpp` 有 `static_assert(sizeof(asset::Vertex) == 64)`；uniform 结构的大小/偏移在 `src/render/shader_types.h` 的结构定义处 `static_assert`，测试不复述这些数字。
- 材质缺图使用默认纹理；只有 alphaMode（不透明/混合）与双面（背面剔除开关）形成 4 条 scene 管线变体，另加 1 条 depth-only 阴影管线、sky、2 条 tonemap（是否手动 sRGB）、2 条 shadow-map debug 全屏管线（交换链/截图格式）、1 条线框叠加管线（HDR + 深度附件、`LINELIST`、alpha 混合、关闭深度测试），以及 1 条天空立方图生成管线（`RGBA16F` 立方图颜色目标）与 2 条 IBL 预计算全屏管线（滤波、BRDF LUT，目标分别为 `RGBA16F` 立方图与 `R16G16_FLOAT` 2D）。alphaMask 在片元中 `discard`，不单独生成管线。
- **SPIR-V 兼容性限制**：SDL_GPU Vulkan 使用合并图像采样器，Slang 当前输出分离的 texture/sampler binding，因此 SPIR-V 运行路径留到 M4 适配，不能把“编译通过”当作 Vulkan 可运行。
- 绑定失败或 shader 布局不匹配时，管线创建阶段立即报错；加载失败日志包含路径、stage/entry 与 SDL 错误。
- 着色器共享结构体与常量集中在 `shaders/include/mr_shared.slang`，C++ 侧 `shader_types.h` 逐字段对应并在**结构定义处**用 `static_assert` 校验可平凡拷贝与大小/偏移；禁止各 shader 重复定义结构体，也禁止测试再写一份运行期期望值（两份数字会在字段变动时漂移，见构建文档 §8）。
- 不做运行时编译或热重载，正式渲染链不链接任何 shader 编译器。

### 5.7 方向光阴影与调试视图（M2-01/M2-02，已实现）

- **资源与参数**：单张 `D32_FLOAT` 阴影图，默认 2048²（CLI 256–4096，2 的幂）；nearest + clamp sampler；`shadowBias`、`shadowNormalOffsetTexels`、`shadowPcfRadius` 可调。
- **光空间拟合**：固定方向光（与直接光一致）构造 `lookAtRH`；将场景 AABB 8 角点变换到光空间取 XY 范围，取正方形正交范围并加 2% 余量；center 按 texel 网格取整（texel snapping），近远平面由光空间 Z 范围加余量得到；投影用 `orthoRH_ZO`，深度映射到 `[0,1]`。相机移动不改变光矩阵，因此静态场景阴影不会随相机抖动。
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
- **每帧采样**：`sky.slang` 的顶点着色器生成全屏三角形并输出 NDC `z = 1.0`，片元只做「逆 VP 重建视线方向 → `SampleLevel(skyCube, dir, 0)`」，`SkyPSUniforms` 只剩 64 B 的逆 VP。绘制时机在不透明批次之后、透明批次之前，管线开深度测试、`compare_op = LESS_OR_EQUAL`、关深度写：只有仍为清屏深度 1.0 的像素会被天空填充，几何轮廓不会被穿透，透明物体也能正常叠在天空上。
- **状态约定**：天空绘制会向 PS 槽 0 推送自己的常量缓冲，`renderContent` 必须在天空之后重新推送 `SceneFramePS` 再进入透明批次，否则场景片元读到的是 64 B 的逆 VP。
- **失败回退**：立方图、采样器、管线或生成 pass 任一环节失败，打印 warning、释放天空资源并继续启动——背景退回 HDR 清景色，`renderSky` 直接 early-return，IBL 也随之走半球环境光近似。天空不可用视为降级而非致命错误。
- **一次性开销**：48 个 pass（8 级 × 6 面）在一条独立命令缓冲里提交并等 fence，Release 实测 2.2–3.0 ms，只在 `initialize` 中执行一次；resize 与全屏切换都不会重新生成。

坑点：把天空画在不透明之后会占用 PS 槽 0 的 uniform 槽位，忘记重推帧常量缓冲时透明物体整片变黑；`LESS_OR_EQUAL` 而不是 `LESS`，否则与清屏深度 1.0 的比较会把天空整个丢掉。

## 6. glTF 资产管线

### 6.1 数据流

```text
.glTF/.GLB
  → tinygltf 解析（JSON/二进制缓冲、URI 回调、图片回调）
  → 导入器规范化（节点世界矩阵、网格 primitive、材质、图片、sampler、包围盒）
  → asset::Scene（扁平顶点/索引 + 带世界/法线矩阵的 primitive + material/image/sampler）
  → Renderer GPU 上传（顶点/索引、每图 sRGB/线性纹理、sampler 去重）
  → 每帧绘制列表（视锥剔除 + 不透明/半透明排序）
  → HDR 通道（不透明 → 天空背景（远平面、深度测试）→ 半透明）→ tonemap
```

### 6.2 导入规范

**网格**

- 规范顶点布局（首期）：位置 `float3`、法线 `float3`、切线 `float4`、UV0 `float2`、顶点色 `float4`；缺省属性填默认值。
- 索引统一转换为 `uint32`，简化管线；代价是显存增大，M3 再按需压缩。
- 只接受三角形列表（`TRIANGLES`）；strip/fan/其他 primitive mode 先拒绝并给出明确日志。
- 处理 accessor 的 `byteOffset`、`byteStride`、normalized、sparse；缺法线时按面积加权生成；缺切线时留空，由片元着色器用屏幕空间导数构造 TBN（与 glTF 规范 MikkTSpace 的偏差已记录，M2 评估引入 MikkTSpace）。
- 从 POSITION accessor 的 min/max 得局部 AABB；缺失时遍历计算。负 determinant 节点在导入时翻转每个 primitive 的三角形绕序，并记录警告；法线使用逆转置矩阵，双面材质在片元中按 `SV_IsFrontFace` 翻转。
- 图片在 CPU 侧按槽位生成 sRGB/线性两份 GPU 纹理；同一图片被多材质引用时共享，行对齐与 mip 见 §5.4。

**节点与场景**

- 支持 `scene`/`scenes` 选择；默认使用 `scene` 或第一个场景。
- 节点保留 `matrix` 或 TRS 生成的世界矩阵；遇到剪切变换时警告（法线用逆转置），负缩放按 determinant 翻转绕序。M3 动画再改为在 TRS 上插值。
- 世界矩阵按层级递归计算，深度上限 64；多 primitive 的 mesh 展开为多个绘制项，共享同一节点的世界变换与包围盒。

**材质与纹理**

| glTF | 引擎处理 |
| --- | --- |
| `baseColorFactor` / `baseColorTexture` | 因子为线性；纹理按 sRGB 采样；alpha 参与透明/裁切 |
| `metallicFactor` / `roughnessFactor` / `metallicRoughnessTexture` | 因子为线性；纹理 G=粗糙度、B=金属度，线性采样 |
| `normalTexture` / `scale` | 线性；TBN 与 Y 方向约定须与 SDL_GPU 纹理坐标一致 |
| `occlusionTexture` / `strength` | 线性，取 R 通道；与 MR 常打包为同一图 |
| `emissiveFactor` / `emissiveTexture` | 因子线性；纹理 sRGB；M2 支持 emissive strength 扩展 |
| `alphaMode` | 已实现 OPAQUE/MASK/BLEND；BLEND 使用混合管线、关闭深度写、按视深排序 |
| `doubleSided` | 关闭背面剔除；双面光照按 `SV_IsFrontFace` 翻转法线 |
| `sampler` | 过滤/wrap 映射为 SDL_GPU sampler 缓存键；缺省 repeat/linear；未引用的 sampler 回退默认 |
| `texCoord` | 仅支持 UV0；引用 UV1 时警告并回退到 UV0（M2 评估） |

**纹理坐标与色彩空间**

- glTF 图片原点与 SDL_GPU 纹理坐标原点都在左上角，**不做 V 翻转**；用 checker/UV 网格资产验证。
- 颜色贴图（baseColor、emissive）用 sRGB 纹理格式，数据贴图（normal、MR、AO）用线性格式；不要同时做手动 gamma 与硬件 sRGB 转换，避免双重编码。
- CPU mip 对 sRGB 贴图先解码到线性再平均，避免暗部被压暗；法线 mip 重新归一化；M3 再评估 GPU 生成。

**扩展策略**

- `extensionsRequired` 中出现不支持的扩展：加载失败并输出扩展名，不做静默降级。
- `extensionsUsed` 中不支持的扩展：警告后忽略。
- 计划：M2 支持 `KHR_lights_punctual`、`KHR_texture_transform`、`KHR_materials_emissive_strength`；M3 支持 `KHR_mesh_quantization`、`KHR_draco_mesh_compression`、`KHR_texture_basisu` 及常见材质扩展。
- 首期明确不支持 Draco、KTX2、basisu、GPU instancing 扩展；遇到时给出可执行的错误信息。

### 6.3 资产注册表与缓存

当前（M1）没有按路径键控的资产注册表：一次只加载一个模型，`asset::Scene` 直接拥有 CPU 顶点、索引、图片与 sampler 描述；渲染器上传后仍保留 CPU 副本（`scene_.images` 未释放）。图片按索引共享 sRGB/线性 GPU 纹理，sampler 全局去重，重复引用不会重复上传。加载是阻塞的，日志记录场景统计、导入耗时与上传字节。

目标（M2/M3 需要多模型、实例与异步加载时）：key 改为「规范化路径 + 资产类型」；GPU 资源由注册表拥有，场景持有句柄；顶点/索引与图片 CPU 副本在上传完成后释放；卸载/替换走设备空闲或 fence 后的延迟销毁。异步加载之前，加载阶段允许阻塞，但必须有耗时日志。

## 7. 场景、光照与剔除

- **场景图（已实现）**：glTF 节点递归展开为多个绘制项，导入期计算世界矩阵与包围盒；没有独立 ECS/组件系统，灯光与相机目前不在场景图中。
- **相机（已实现）**：单个透视相机，60° 垂直 FOV，轨道与飞行两种模式；轨道支持旋转/平移/滚轮缩放，飞行支持 WASD/QE、相对鼠标、Shift/Ctrl 调速与俯仰限制 ±89°；失焦释放鼠标。初始取景按场景 AABB 自动适配，正交投影留给阴影。
- **灯光（已实现）**：固定方向光 + 环境光；环境光默认走 GPU 预计算的 IBL（§5.8），`--no-ibl` 或预计算失败时回退半球天空/地面近似，参数都在渲染器常量中；方向光已有阴影（§5.7），尚无 glTF 灯光。M2 支持 `KHR_lights_punctual` 并限制数量，M3 评估 Forward+。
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
| 半透明 | M1 已实现：按世界 AABB 中心视深从远到近、关闭深度写；不做逐三角形排序/OIT |

**反 Z（reversed-Z）暂不采用**：标准 0..1 深度更直接，M1 先保证正确性；若大场景深度精度不足，M2 在相机/投影/深度比较/清屏值四处统一评估切换，避免零散修改。

## 9. 颜色与后处理

- 渲染全程在线性空间；纹理采样由 sRGB 格式完成解码，光照计算与混合在线性空间进行。
- 主颜色目标使用 RGBA16F HDR，保留高光与自发光超出 1.0 的值。
- 色调映射：曝光（EV）→ ACES 近似 → 输出；M1 即固定为这条链路，避免后期再改所有材质的输出假设。
- 交换链可能是 sRGB，也可能是 UNORM。M0 实测 D3D12 交换链为 `B8G8R8A8_UNORM`，因此在 tonemap 末端做一次精确 sRGB 编码；若未来后端返回 sRGB 交换链，则输出线性值交由硬件编码。**二者只能选其一。**
- Alpha：OPAQUE/MASK/BLEND 均可用；BLEND 在 HDR 中直接混合，按物体级排序并关闭深度写，已知会有逐三角形穿插。
- 截图（已实现）：通过独立 command buffer 从离屏 RGBA8 目标回读并保存 **BMP**；处理行对齐与上下方向，不经过交换链，因此无头模式可用。

## 10. 性能策略

- **减少 CPU 开销**：视锥剔除、按管线/材质排序、实例化（M2）、避免每帧堆分配（帧分配器）、避免逐 draw 管线创建。
- **减少 GPU 开销**：不透明前到后排序、mip/anisotropy、可选的深度预通道、阴影图尺寸与更新频率控制、Bloom 使用低分辨率链路。
- **着色器变体最小化**：默认纹理代替分支；只保留 alphaMode、法线贴图等必要维度；管线 cache key 统一。
- **纹理与带宽**：M1 已用 CPU mip；M3 评估 GPU mip/KTX2；图片单边上限 8192、每模型最多 128 张。
- **度量（部分实现）**：draw/visible/culled、FPS、帧耗时、上传字节与导入耗时会周期性输出；GPU 时间戳接口未接入。Debug 构建默认启用验证层。
- **M1 基线（GTX 1650，1280×720，隐藏窗口、`--novsync`）**：Debug 约 1.10–1.20 ms/帧，Release 约 0.96–1.40 ms/帧（2 帧在飞后 CPU 等待减少，序列噪声仍大）；场景导入约 40–55 ms（Debug）与 13 ms（Release）。性能目标待选定参考硬件后再冻结。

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
| tinygltf 图片链路只支持 PNG/JPEG | 中 | 高 | 首期接受；KTX2/Draco 列入 M3；不支持的资产明确报错 |
| Windows 非 ASCII 路径/打包资产根目录 | 中 | 中 | 使用 SDL IO 读取入口文件 + 自定义 tinygltf 文件回调；统一资产根；Linux 大小写敏感测试 |
| 无 GPU 的低配/远程环境 | 低 | 中 | 设备创建失败给出诊断；暂不承诺软件光栅/WARP 路径 |

## 12. M0/M1/M2 验证结果与遗留问题

已验证（2026-10-24）：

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

16. `mr_math` 布局断言失败的根因（复盘）：`tests/test_math.cpp` 与 `src/render/shader_types.h` 各保存一份 uniform 布局期望值，M2-01 给 `SceneFramePS` 加阴影字段（80→176，M2-03 加 IBL 后 192）时只同步了头文件；旧的一份运行期 `CHECK(sizeof(SceneFramePS) == 80)` 一直留在测试里。它之所以长期「通过」：M2-01 期间一次 Debug 构建在 `renderer.cpp` 处 `ninja: build stopped`（SDL_GPUViewport 字段名错误），测试目标没有重新编译链接，随后单独跑的 `ctest` 用的仍是上一版二进制。现已把期望值收敛到头文件（编译期，所有 TU 包含即校验），测试删除重复检查，并把 `out/test-*.bat` 改为先构建再 ctest、构建失败即退出。反向验证：把头文件断言临时改成 176，Debug 构建退出码 2（`mr_core` 与 `mr_tests` 同时 FAILED），`test-debug.bat` 未进入 ctest 即退出码 1；恢复后 Debug/Release 均 `3/3 tests passed`。

遗留风险与未完成项：

- DXIL 签名与无开发者模式加载未验证，发布路径缺失。
- SPIR-V 与 SDL Vulkan 的合并图像采样器不兼容，Vulkan 运行留到 M4。
- 通用管线缓存、Debug 断言与 10 分钟长稳尚未完成；2 帧在飞、fence 回收与运行期目标延迟释放已补齐。
- BLEND 只有物体级排序、无 OIT；缺切线仍用导数 TBN；无 MSAA/Bloom。
- IBL 环境来自解析天空而非外部 HDR 贴图，且只在启动时预计算一次，不支持运行期切换环境；辐照度/预过滤样本数与贴图尺寸为编译期常量。
- 天空同样是程序化解析模型（不支持外部 HDR 全景/立方图资产），立方图在启动时一次性生成、常驻 16.00 MiB，运行期改变光照需要重新生成。
- 阴影为单张固定方向光 shadow map，无 CSM/光锥裁剪；PCF 固定 3×3；低角度光可能需要按场景调 bias/normal offset。调试视图只覆盖当前固定光源与整张 shadow map，线框关闭深度测试（可透过几何看到），仅用于诊断。
- 没有按路径键控的资产注册表，CPU 图像数据上传后未释放；M2 引入多模型时补。
- 尚未用真实 Khronos 样例做回归，showcase 为自有生成资产；M2 引入阴影/IBL 时补外部样例与许可证记录。
- D3D12 clear-value 性能警告仍存在（执行警告，非验证错误；每 2 帧会话 2 条 color + 4 条 depth-stencil，来自 HDR 颜色目标与主/阴影深度目标）。新增全屏 pass 若覆盖全部纹素，用 `LOADOP_DONT_CARE` 可避开。

## 13. 里程碑映射

- **M0**：工程基线、vcpkg/CMake 接入、窗口、设备、交换链、着色器构建、深度测试、带纹理的立方体、约定测试（已完成；2 帧在飞/延迟释放已在 M1 收尾补齐，签名遗留）。
- **M1**：静态 glTF PBR 查看器（HDR + ACES + 方向光/环境光 + 贴图 + mip + alpha 模式 + 剔除 + 相机 + 截图）（已完成）。
- **M2**：阴影（M2-01、M2-02 已完成）、IBL（M2-03）与天空盒（M2-04）已完成，剩余实例化、点光/聚光、MSAA、材质扩展。
- **M3**：骨骼动画/变形、异步加载、LOD、GPU mip、Bloom/FXAA、KTX2、调试可视化。
- **M4**：Vulkan/Linux、Metal/macOS、发布打包、CI 与回归。

详细任务、优先级和验收标准见 [实施清单](implementation-checklist.md)。
