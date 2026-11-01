# 架构分析：mr 3D Renderer

本文是渲染器的技术分析，回答「用什么、怎么分层、数据怎么流动、哪些约定必须先固定、风险在哪里」。具体任务与验收标准见 [实施清单](implementation-checklist.md)，构建细节见 [构建与工具链](build-and-toolchain.md)。

> 状态说明（2026-10-26）：M0 垂直切片、M1 静态 glTF PBR 查看器、M2 全部十项（方向光阴影、阴影调试、IBL、天空立方图、实例化、OIT、点光/聚光、材质扩展、MSAA 离屏解析、性能与回归），以及 M3-01 节点动画、M3-02 GPU 蒙皮、M3-03 变形目标、M3-04 异步加载与 M3-05 GPU mip 已落地。本文同时记录已实现行为与后续目标；尚未实现的条目以清单勾选状态为准。（本段保留 2026-10-26 的原始状态口径；此后里程碑的落地见 §5、§13 与实施清单。）

## 1. 目标

1. **游戏场景可用**：以 glTF 2.0 作为模型入口，支持 PBR 材质、节点层级、动画、蒙皮与后续的变形目标。
2. **薄而清晰的 GPU 层**：直接使用 SDL3 GPU API，不引入 SDL_Renderer 或其他图形抽象层；把 SDL_GPU 的细节限制在 `gpu` 模块内。
3. **平台可迁移**：Windows vulkan 先行，架构上不写死 Vulkan/D3D12/Metal 是后续里程碑，而不是重写。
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
| 着色器离线编译与加载 | ✓（DXIL + SPIR-V 校验；构建期 38/38 验证 + 截断自检，签名未做） |  |  |  | MSL/Metal |
| 深度缓冲/相机 | ✓ | ✓ |  |  |  |
| 视锥剔除 |  | ✓ |  |  |  |
| glTF 静态网格/节点层级 |  | ✓ |  |  |  |
| PBR 金属度-粗糙度贴图 |  | ✓ |  |  |  |
| HDR 中间缓冲 + ACES |  | ✓ |  |  |  |
| 方向光 + 半球环境光 |  | ✓ |  |  |  |
| 默认纹理/sampler 缓存 |  | ✓ |  |  |  |
| mip 链生成（M1 CPU → M3 GPU compute） |  | ✓（CPU） |  | ✓（GPU，`--no-gpu-mip` 退回 CPU） |  |
| alphaMask / alpha BLEND / 双面 |  | ✓ |  |  |  |
| 方向光阴影/PCF |  |  | ✓ |  |  |
| 实例化 |  |  | ✓ |  |  |
| 透明排序 |  | ✓（物体级） | ✓（逐像素加权混合 OIT） |  |  |
| IBL（辐照度 + 预过滤镜面 + BRDF LUT） |  |  | ✓ |  |  |
| 天空立方图背景（与 IBL 同源） |  |  | ✓ |  |  |
| KHR_lights_punctual / 点光聚光 |  |  | ✓ |  |  |
| KHR 材质扩展（texture_transform / emissive_strength） |  |  | ✓ |  |  |
| MSAA 离屏解析 |  |  | ✓ |  |  |
| 节点 TRS 动画/播放控制 |  |  |  | ✓ |  |
| 骨骼动画/GPU 蒙皮 |  |  |  | ✓ |  |
| 变形目标（morph） |  |  |  | ✓ |  |
| Bloom/FXAA |  |  |  | ✓（M3-08：阈值软膝 bloom + 一档 FXAA + 运行期曝光；TAA/SMAA/自动曝光未做） |  |
| 异步加载/LOD/纹理与几何压缩 |  |  |  | ✓（KTX2 M3-06、Draco M3-07；LOD 未做） |  |
| Vulkan/Linux、Metal/macOS |  |  |  |  | ✓ |

M1 即「首个可用版本」，已完成（2026-10-24）；alpha BLEND 与双面材质提前到 M1 实现（物体级排序）。2 帧在飞/fence 回收已随 M1 收尾补齐。M2 方向光阴影（M2-01）、阴影调试（M2-02）、IBL（M2-03）、天空立方图（M2-04）、实例化合批（M2-05）、逐像素半透明（M2-06）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）已完成，**M2 已收尾**。M3 的节点动画（M3-01）、GPU 蒙皮（M3-02）、变形目标（M3-03）、异步加载/运行期替换（M3-04）、GPU mip 生成（M3-05）、KTX2/BasisU 压缩纹理（M3-06）、Draco 几何压缩（M3-07）与后处理 Bloom/FXAA（M3-08）已完成。所有 ✓ 均需通过清单中的验收项，不以「能跑」代替。M0 遗留七项已于 2026-10-27 收尾：资源账本与泄漏报告、Debug 断言宏、多资源上传探针、按 key 的管线缓存、CPU 分段计时与 GPU 计时接口、构建期 DXIL 校验、Alt-Tab 与重复退出重开专项（机制见 §5.26，偏离见 §12 第 34 条）；唯一未关闭的是 DXIL 运行期签名，属工具链现状而非实现缺口。

## 3. 技术选型分析

### 3.1 图形后端：SDL3 GPU API

**结论**：使用 SDL_GPU（Windows 首选 vulkan 驱动），只保留这一条渲染路径。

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
- 图片解码使用 tinygltf 的 stb 回调（PNG/JPEG）；KTX2/BasisU 自 M3-06 起由 libktx 旁路读入与转码（见 §5.20）；`KHR_draco_mesh_compression` 自 M3-07 起由自有模块在导入器内解码后注入 accessor（见 §5.21），不使用 tinygltf 的内置 Draco 分支。
- 关键处理点：accessor 的 stride/offset/normalized/sparse、节点 TRS/矩阵、primitive 的索引类型、材质纹理的色彩空间、alphaMode、doubleSided、UV 集、POSITION min/max 包围盒。
- 安全边界：对文件大小、外部文件大小、accessor 越界、图片尺寸/通道做检查；glTF 外部 URI 相对模型文件目录解析，禁止逃逸到该目录之外。

### 3.5 依赖与构建形态

- vcpkg manifest 模式，固定 baseline；`shader-slang` 作为 **host** 依赖，只提供构建期 `slangc`，不进入目标链接。该 port 的动态链接限制只作用于 host 工具，与目标程序的静态 CRT 不冲突。
- 项目当前 CMakeLists 强制静态 CRT（`MultiThreaded`），与 vcpkg 默认的 `x64-windows`（`/MD`）冲突。**结论：使用 `x64-windows-static` 三元组**，保持现有运行库策略；这也是游戏 exe 自包含发布的合理选择。
- tinygltf 在 vcpkg 中没有导出 CMake config，需要按头文件路径接入（详见构建文档）。
- libktx（vcpkg `ktx` 4.4.2，Apache-2.0）提供 KTX2 容器读取与 BasisU 转码器；运行期只链接读/转码入口 `KTX::ktx`，不启用 Vulkan feature，也不调用任何 OpenGL 入口；夹具编码工具 `mr_ktx2_encode` 另链接写能力，不进入运行期。
- Google Draco（vcpkg `draco` 1.5.7#1，Apache-2.0）提供 `KHR_draco_mesh_compression` 位流解码；运行期链接 `draco::draco`，实际只拉取解码对象（静态库约 100.1 MiB，含编码器与工具符号，发布 exe 为 4.96 MiB）；离线夹具编码器 `mr_draco_encode` 另链接编码能力，不进入运行期。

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
| `asset` | glTF 解析与规范化、accessor/节点/材质/蒙皮/变形目标转换、动画轨道导入与采样（含 morph 权重通道）、调色板与 CPU 蒙皮/变形参考实现、图片解码（PNG/JPEG/`KHR_texture_basisu` KTX2 读入与 BasisU→BC7/RGBA8 转码）、`KHR_draco_mesh_compression` 位流解码与 accessor 注入、CPU `Scene`、后台解码队列（`AssetLoader`，M3-04） | GPU 资源、光照、绘制排序、任何 SDL_GPU 调用 |
| `render` | 相机与视锥、渲染目标、管线创建（按顶点变体惰性）、绘制列表、动画播放与姿态应用、蒙皮调色板与变形状态上传、RGBA8/BC7 纹理上传与 mip 生成策略、uniform 组装、天空、色调映射、后处理链（bloom 金字塔 + FXAA + 运行期曝光，M3-08）、截图与统计 | 窗口创建、文件解析 |
| `app` | 入口、CLI、SDL 事件循环、相机输入映射、退出顺序 | 资源释放细节、glTF 细节 |

`src/scene` 与 `src/math` 尚未拆分：当前场景数据在 `asset::Scene`，相机/视锥在 `render`，矩阵直接用 GLM。等 M2 引入灯光/实例/动画后，再按实际边界拆出独立模块，避免为目录对称提前抽象。

实际分层（2026-10-24）：

1. `app` 负责 SDL 初始化、CLI、事件与主循环；`platform` 只封装窗口与路径；`render` 负责相机、视锥、渲染器与 GPU 通道编排。
2. **SDL_GPU 没有被完全包裹在 `gpu` 内**：`gpu` 提供设备与 RAII 资源，`render::Renderer` 直接调用 `SDL_BeginGPURenderPass` 等 API。这是为保持 M0/M1 的显式通道编排而接受的例外；未把 SDL_GPU 类型泄漏到 `app`/`asset`。
3. `asset` 只产出 CPU 侧 `Scene`（网格、材质、图片、sampler 描述），不依赖 GPU；GPU 上传由 `render::Renderer` 完成。
4. 跨层数据使用值类型与容器传递，GPU 资源由 RAII 独占持有；上传/截图在设备空闲或 fence 后释放 staging。

### 4.3 当前目录与后续规划

2026-10-26 实际布局：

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
│  │  ├─ material_extensions_showcase.glb # UV 变换 + emissiveStrength
│  │  ├─ benchmark_showcase.glb  # 性能与回归基准
│  │  ├─ oit_layers_300.glb      # 300 层 OIT 压力用例
│  │  ├─ animation_showcase.glb  # 节点 TRS 动画（showcase / idle）
│  │  ├─ skinning_showcase.glb   # 双 skin 关节柱 + 非蒙皮标记
│  │  ├─ morph_showcase.glb      # 6 个 morph 几何块 / 15 目标 + 权重动画
│  │  ├─ load_stress.glb         # M3-04 压力资产：20.5 万顶点 + 五张大图，145.98 MiB 上传
│  │  ├─ ktx2_showcase.glb       # M3-06：UASTC/ETC1S/RGBA8 KTX2 + 同像素 PNG 回退
│  │  ├─ ktx2_showcase_png.glb   # 同上，第 5 张纹理改用同像素 PNG 孪生
│  │  ├─ draco_showcase.glb      # M3-07：3 个 Draco primitive（高模球 + 共享球 + 立方体 + 地面）
│  │  ├─ draco_showcase_raw.glb  # 同数据未压缩孪生，用于逐字节 A/B
│  │  └─ 外部 资产/外部场景.gltf
│  └─ textures/checker.bmp
├─ shaders/
│  ├─ scene.slang        # 顶点/片元基础源；MR_SKINNING、MR_MORPH 切换顶点路径
│  ├─ scene_morph.slang        # #define MR_MORPH 后包含 scene.slang，仅顶点阶段
│  ├─ scene_skin.slang   # #define MR_SKINNING 1 后包含 scene.slang，仅顶点阶段
│  ├─ scene_skin_morph.slang   # 蒙皮 + 变形顶点变体
│  ├─ oit.slang          # 只做片元：写两张累加目标，顶点阶段复用 scene.vert
│  ├─ shadow.slang       # 关键方向光深度-only
│  ├─ shadow_morph.slang / shadow_skin.slang / shadow_skin_morph.slang # 阴影顶点变体，片元复用 shadow.frag
│  ├─ sky.slang          # 采样天空立方图的全屏背景
│  ├─ tonemap.slang      # 曝光 + bloom 合成 + ACES + sRGB 编码（M3-08）
│  ├─ bloom_prefilter.slang   # 半分辨率 2×2 box tap + 软膝阈值（M3-08）
│  ├─ bloom_downsample.slang  # 13-tap 逐级降采样（M3-08）
│  ├─ bloom_upsample.slang    # 9-tap tent + ONE/ONE 原地累加（M3-08）
│  ├─ fxaa.slang         # sRGB 亮度上一档紧凑 FXAA（M3-08）
│  ├─ shadowmap_debug.slang
│  ├─ overlay_line.slang
│  ├─ sky_cube.slang     # 逐面逐 mip 渲染解析天空，生成常驻立方图
│  ├─ ibl_filter.slang   # 辐照度 / 镜面预过滤
│  ├─ brdf_lut.slang     # GGX BRDF 拆分和积分
│  ├─ mip_filter.slang   # 逐级 2×2 盒式平均（compute，写 scratch）
│  ├─ mip_copy.slang     # 全屏三角形逐 texel 拷进目标 mip
│  └─ include/{mr_shared,sky_common,ibl_common,scene_shade,oit_resolve}.slang
├─ src/
│  ├─ app/main.cpp
│  ├─ core/log.*
│  ├─ platform/window.*
│  ├─ gpu/device.*、resources.h
│  ├─ asset/gltf.*、path.*、registry.*、loader.*、animation.*、skinning.*、morph.*、ktx2.*、draco.*、texture.*、tinygltf_impl.cpp
│  └─ render/renderer.*、camera.*、frustum.h、shader_types.h、instance_batch.h、oit.h、punctual_light.h、mip.*、post.h
├─ tests/
│  ├─ test_math.cpp、test_gltf.cpp、test_render.cpp、test_loader.cpp、test_registry.cpp
│  └─ fixtures/          # sparse、interleaved、坏资产、lights_punctual、animation_sampling、skinning_sampling、morph_sampling、ktx2_*、draco_*、registry_shared_{a,b}.gltf + 两张共享 PNG 等
├─ tools/generate_test_assets.py
├─ tools/generate_registry_assets.py # M1-08：跨模型共享贴图夹具（复用 generate_test_assets 的助手）
├─ tools/generate_ktx2_assets.py # M3-06 夹具生成（调用 mr_ktx2_encode + 打包 GLB）
├─ tools/ktx2_encode.cpp         # mr_ktx2_encode：RGBA8/UASTC/ETC1S KTX2 离线编码器
├─ tools/generate_draco_assets.py # M3-07 夹具生成（调用 mr_draco_encode + 打包 GLB）
├─ tools/draco_encode.cpp         # mr_draco_encode：无损（量化位宽 0）Draco 离线编码器
└─ docs/
```

构建期生成 `scene.{vert,frag}`、`scene_morph.vert`、`scene_skin.vert`、`scene_skin_morph.vert`、`shadow.{vert,frag}`、`shadow_morph.vert`、`shadow_skin.vert`、`shadow_skin_morph.vert`、`sky.{vert,frag}`、`sky_cube.{vert,frag}`、`tonemap.{vert,frag}`、`shadowmap_debug.{vert,frag}`、`overlay_line.{vert,frag}`、`ibl_filter.{vert,frag}`、`brdf_lut.{vert,frag}`、`mip_copy.{vert,frag}`、`bloom_prefilter.{vert,frag}`、`bloom_downsample.{vert,frag}`、`bloom_upsample.{vert,frag}`、`fxaa.{vert,frag}`（后四个为 M3-08 新增），只有片元阶段的 `oit.frag` 与只有 compute 阶段的 `mip_filter.compute`、`cull.compute`（后者为 M3-09 新增），共 37 个着色器产物的 DXIL/SPIR-V（74 个文件）；运行期使用 stage 后缀 `vert`/`frag`/`compute`（不是 Slang 的 `vertex`/`fragment`）。旧模板 `sample/` 与根 `include/` 仍不参与构建，后续清理；不纳入验收。（**2026-11-01 更新**：这两个目录现在都已经是空目录（`ls -la` 核实），并按 M7-00 的 ABI 冻结被指定为落点——根 `include/mr/` 放公开头 `mr.h`/`mr_interop.h`，`sample/app/` 放由 `src/app/` 迁来的示例 CLI 宿主，`sample/` 下另放 C API 的 spike 宿主。目录本身在实施前仍不参与构建（**同日 S1 起此句失效**：`include/mr/mr.h` 与 `include/mr/mr_version.h.in` 已进入构建，`sample/api/host.c` 是 `mr_api_host` 的源；`sample/app/` 仍待 S3 从 `src/app/` 迁入，`mr_interop.h` 仍未创建；**同日 S3 起此句再次失效**：`sample/app/main.cpp`（85,298 B）与 `sample/app/mr.rc.in`（1,226 B）已从 `src/app/` 逐字节迁入、`src/app/` 目录已删除，`CMakeLists.txt:321` 的 `add_executable(mr sample/app/main.cpp)` 与 `:335` 的 `configure_file` 指向新路径，只有 `mr_interop.h` 仍未创建），本节其余口径不变，机制见 §5.43。）

## 5. 运行时设计

### 5.1 初始化与关闭顺序

初始化：

1. 初始化 SDL 视频与事件子系统；读取配置/CLI。
2. 创建可缩放窗口（高 DPI 感知、最小尺寸、标题）。
3. 创建 GPU 设备：按平台选择驱动（**Windows 优先 `vulkan`、`direct3d12` 兜底**，M4-09 的决定；原句「Windows 优先 `direct3d12`」自 M0 起成立、到 M4-01 结项时仍是合同，此处按作者 2026-10-28 的决定有意 supersede，历史与代价见 §12 第 38 条），`--driver` 显式指定时不做任何回退尝试，Debug 构建启用验证/调试层，日志记录实际后端、驱动、着色器格式。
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
    App->>App: 更新相机/推进动画 → 构建绘制列表（含视锥剔除与排序）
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

当前实现状态：最小化时跳过并取消命令缓冲，dt 钳制与 FPS 统计已实现；失焦释放鼠标但继续渲染。**2 帧在飞已实现**：两套 HDR RGBA16F + D32 目标和两个 command buffer（M2-09 起每帧可含一组多采样颜色/深度与 OIT 目标，resolve 结果仍是这两张 1× HDR/OIT 目标），提交时用 `SDL_SubmitGPUCommandBufferAndAcquireFence` 获取槽位 fence，复用槽位前只等待该 fence，CPU 不再每帧同步 GPU 空闲。resize 时旧目标进入延迟释放队列，按退役时仍存活的 fence 数量递减，归零后释放；截图路径等待全部 fence 后复用槽位 0 的目标，并通过独立 fence 同步回读。M1 的几何/纹理上传只发生在初始化阶段，加载完成后等待一次 GPU 空闲即可释放 staging；M3-04 起默认路径改为解码在 worker、上传按预算分帧、staging 由 fence 查询逐帧回收，主线程不再在加载帧上等待 GPU 空闲（见 §5.4、§5.18）。

### 5.3 GPU 资源生命周期

- **RAII 封装（已实现）**：`gpu::Texture`、`gpu::Sampler`、`gpu::Shader`、`gpu::Pipeline` 等独占包装，析构即释放；resize 重建的 HDR/深度/MSAA/OIT/截图目标进入 `RetiredTargets` 队列，按在飞 fence 计数递减到 0 后释放，不阻塞主循环；关闭时仍以 `SDL_WaitForGPUIdle` 兜底。M3-04 起同一条队列也接住**运行期换场景退下来的图片纹理**（替换路径只等自有 fence，绝不调用 `SDL_WaitForGPUIdle`）；buffer 因为销毁点在 `waitForAllFences` 之后、不可能与在飞帧竞争，仍直接 reset（见 §5.18）。
- **管线创建策略（已实现）**：初始化时一次性创建 4 条 scene 变体（不透明/混合 × 背面剔除/双面）+ sky + 2 条 tonemap（sRGB 输出开关）+ 阴影/天空立方图/IBL/调试等启动期管线，运行期按索引选择。M0-18 起 scene/shadow 两组（共 7 条）改由 `gpu::KeyedCache<GraphicsPipelineKey, gpu::GraphicsPipeline>` 持有（`renderer.h:675`，机制见 §5.26），天空立方图、OIT、后处理与叠加管线仍是各自成员、未接入缓存。管线是**变体级缓存**，跨场景槽复用、永不随槽销毁，换入只补齐缺失变体（见 §5.17）。
- **采样器缓存（已实现）**：按过滤/wrap/各向异性去重；glTF sampler 经 remap 表映射到共享条目，另含默认 sampler。
- **默认资源（已实现）**：1×1 sRGB 白/黑、线性白/平坦法线，按材质槽位回退，避免着色器分支。
- **资源统计（已实现）**：`uploadedBytes_` 只统计**场景资源实际提交到设备的字节**（顶点/索引/morph 增量按拷贝计、图片按 mip 级计）+ 每帧 storage 缓冲 + 默认纹理，`sceneBytes_` 是其中属于当前场景的部分，用于换入时精确扣除；天空立方图、IBL 与离屏目标不在这个数里，常驻总量由 `Renderer::logResidentMemory` 的 12 类账本承担（§5.24）。M0-22 起另有按设备分桶的 `gpu` 资源账本（八类 live/created/released/peak，§5.26），M0-21 起 `--pass-timings` 提供 8 段 CPU 计时与整帧 CPU 时间；GPU 计时仍只有接口（`gpuPassTimingAvailable()` 恒 false，SDL 3.4.14 无 timestamp query API）。

### 5.4 上传策略

- 静态资产：同步路径（`--no-async-load`、首帧前的默认模型）仍通过 transfer buffer 逐资源上传，上传完成 fence 后释放 staging 资源。默认路径（M3-04）改为**分块、非阻塞**：`PendingScene` 按 Vertices → Indices → MorphDeltas → Images → Done 五个相位推进，每帧在 `--load-budget`（GPU 字节）与 `--load-slice`（CPU 墙钟）两个预算内提交若干作业，只 acquire fence 不 wait，staging 由 `SDL_QueryGPUFence` 逐帧压缩回收（见 §5.18）。
- CPU mip 过滤只服务回退路径（M3-04 引入，M3-05 起不再是默认）：`downsampleMip` 保留整级包装给同步路径与 `buildMipChain`，异步路径把 1..N 级按 `kFilterBandRows = 32` 行一条带切开、把时间片用尽前停在带边界。分带不改像素——每个输出纹素只读同级 4 个纹素，带间无依赖；level 0 的**拷贝**保持原子（2048² = 16 MiB），因为切开只会让单帧字节突破预算而不省时间。sRGB 解码走 256 项 LUT。默认 GPU mip 失败（管线/scratch 创建失败、格式不支持 UAV）时，该视图退回这条链并 warning（§5.19）。
- 动态数据：优先 SDL_GPU 的 push uniform；较大的逐帧数据使用帧 uniform buffer，按设备对齐要求分区，避免每 draw 单独分配。
- 纹理（M3-05 起默认 GPU mip）：RGBA8 上传并处理行对齐；每张图按材质槽需要创建 sRGB/线性两份 GPU 纹理，共用同一份 mip 数据。只有 level 0 来自 CPU 字节（直接上传），1..N 级由 `mip_filter` compute 做 2×2 盒式过滤写入 scratch，再由 `mip_copy` 的渲染 pass 写进目标 mip——sRGB 视图借此由 RTV 完成编码（D3D12 的 sRGB 格式没有 UAV typed store），线性视图对称走同一条链；法线图在线性槽上平均后重新归一化，与 CPU 规则逐点一致。`--no-gpu-mip` 回到 M3-04 的 CPU 链（含行带切分），`--mip-probe` 逐级下载 GPU 结果与 CPU 参照对比（§5.19）。
- 每帧 GPU 存储缓冲（M3-02/M3-03）：蒙皮调色板与 morph 状态块都在 copy pass 里经 transfer buffer 全量写入，2 帧在飞各一套、只在该槽 fence 已等待后复用；两者静止时也一样写当前快照，差分上传与增量压缩都留待后续（代价分别约为矩阵数×64 B 与 `12 float4` 量级）。`morphDeltas` 与顶点/索引同属加载期一次上传、常驻。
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
9. **MSAA 离屏解析（M2-09）**：主 HDR 通道与 OIT 累加通道都可以在 `N×` 目标上光栅化，再 `STOREOP_RESOLVE` 到既有 1× HDR/累加/权重目标；深度复用多采样目标且不 resolve，tonemap 链路不变。`--msaa 1` 不分配任何多采样资源，逐字节保持旧输出。采样数默认 4，支持 1/2/4/8，启动时按设备能力逐级回退（见 §5.14）。Bloom/FXAA 已在 M3-08 接入这条 1× HDR 之后（见 §5.22）。

M3 增量：

- 节点动画（M3-01，已实现）：CPU 姿态采样与节点世界矩阵更新，不新增渲染通道；蒙皮图元继续走同一实例流。
- GPU 蒙皮（M3-02，已实现）：阴影与主/OIT 通道在绘制蒙皮图元前绑定调色板 storage buffer，使用 `scene_skin.vert`/`shadow_skin.vert` 变体；管线与通道结构不变（见 §5.16）。
- 变形目标（M3-03，已实现）：仍是主 HDR/OIT 与阴影三条通道，只是顶点阶段按（是否蒙皮 × 是否变形）四选一，morph 变体额外绑定增量与每帧状态两个 storage buffer（见 §5.17）。没有新增 pass、没有 CPU 回退路径。
- KTX2/BasisU（M3-06，已实现）：纹理来源换成 libktx 转码的 BC7 压缩链或原生 RGBA8，渲染通道、管线与绑定完全不变，只改图片解码与 GPU 上传的块格式/字节数（见 §5.20）。没有新增着色器入口。
- Draco 几何压缩（M3-07，已实现）：导入期在 worker 内解码 `KHR_draco_mesh_compression`，把属性与索引注入合成 accessor 后走原路径；渲染通道、管线与绑定完全不变（见 §5.21）。没有新增着色器入口。
- 后处理（M3-08，已实现）：HDR 通道之后、tonemap 之前插入 6 级半分辨率 `RGBA16F` bloom 金字塔（prefilter + 5 降采样 + 5 原地升采样，11 个全屏 pass），合成折进 tonemap；tonemap 之后可选一个 FXAA pass（1 个全屏 pass），仅 FXAA 开启时分配 LDR 离屏目标。`--shadow-map-debug` 绕过整条后处理（见 §5.22）。
- 待做：可选深度预通道（减少过度绘制，需实测收益）、GPU 剔除与 LOD、TAA/SMAA 与自动曝光等其余后处理（M3-08 之外）。多光源的 Forward+ 2D 分簇设计已冻结（M6-01，§5.42），P0 可行性探针、P1 数据布局/Compute 探针与 P2 片元入口/64 槽管线家族/每帧分簇 pass 均已落地，P3 资产、像素/性能门禁与 88 行快照已于 2026-10-31 收口（门禁 `M6-01 verify: PASS`），默认路径在未触发自动激活时仍为全局 8 个 punctual 灯。

**渲染通道拒绝「万能 RenderGraph」**：M1/M2 用显式阶段与显式资源依赖，等通道数量与重排需求真正出现后再抽象。

### 5.6 着色器、绑定与管线约定

已固化并实测的规则（M0/M1）：

- 入口点命名：`VSMain`、`PSMain`（计算阶段预留 `CSMain`）；`slangc` 用 `-entry` 显式指定，按入口与阶段分别生成产物。
- 着色器组：`scene`、`scene_morph`、`scene_skin`、`scene_skin_morph`、`oit`、`shadow`、`shadow_morph`、`shadow_skin`、`shadow_skin_morph`、`sky`、`sky_cube`、`tonemap`、`shadowmap_debug`、`overlay_line`、`ibl_filter`、`brdf_lut`、`mip_filter`（compute）、`mip_copy`（vert/frag）、`bloom_prefilter`、`bloom_downsample`、`bloom_upsample`、`fxaa`（后四个为 M3-08 新增，各含 VSMain + PSMain，因此每个入口一份独立 `.slang` 文件——构建规则的产物名不携带 entry 名）、`cull`（仅 compute，M3-09 新增）、`transmission`（仅片元，M5-03 新增，M5-04 起自己的 16 采样器 / 4 UBO 布局见 §5.38/§5.39）、`cluster_build`（仅 compute，M6-01 P1 新增；P2 起在 Forward+ 激活时作为每帧分簇 pass 驱动绘制，`--cluster-probe` 只是同一 compute 的回读诊断）、`scene_fp`/`oit_fp`/`transmission_fp`（仅片元，M6-01 P2 新增的 Forward+ 变体：各自 `#define MR_FORWARD_PLUS 1` 后包含原实现，FP 代码全部在 `#if MR_FORWARD_PLUS` 内，只有激活时创建管线），运行时加载 42 个文件 / 84 份产物（DXIL + SPIR-V）；构建目录另有 `-g` Debug 产物与 2 对从未加载的 `ibl_env.*` 残留（共 88 份），不进版本库。`scene_morph.slang`/`scene_skin.slang`/`scene_skin_morph.slang` 与三个 `shadow_*` 同族只做 `#define MR_MORPH 1` 与/或 `#define MR_SKINNING 1` 后包含基础源，因此四种顶点组合共用同一份顶点/片元实现，漂移面只剩预处理器分支；这六个组只有顶点阶段，片元仍用 `scene.frag`/`shadow.frag`。`oit` 只有片元阶段——它的顶点输入必须与 scene 完全一致（同一份实例流与属性表），所以管线按实例所需复用 `scene.vert`/`scene_morph.vert`/`scene_skin.vert`/`scene_skin_morph.vert`，避免两份顶点声明漂移；`transmission` 同样只有片元阶段并复用这四个顶点着色器（M5-03）。`shadow` 组复用 `SceneFrameVS`/`SceneMaterialPS` 与 baseColor 纹理槽，并按需读取实例流的 model 列（不读 normal 列）；`overlay_line` 复用 `SceneFrameVS` 的 `viewProjection`；`sky`、`sky_cube` 与两个 IBL 组共用同一个「顶点 ID 生成全屏三角形 + `position.y` 取反」的顶点着色器写法；`mip_copy` 也用同一写法，片元按 `SV_Position` 整数坐标 `Load` scratch。场景片元的公共部分（PS 声明、GGX/阴影采样/IBL/点光衰减与 `shadeScene`）抽到 `include/scene_shade.slang`，`scene.frag` 与 `oit.frag` 各自只剩薄薄一层入口；P2 的四个 `t16..t19, space2` 只读 storage buffer、tile 索引与分簇灯循环全部放在 `include/cluster_shade.slang` 与 `scene_shade.slang` 的 `#if MR_FORWARD_PLUS` 守卫内，基础入口与旧产物的预处理文本不变。
- 运行时按 `SDL_GetGPUShaderFormats` 选择格式：D3D12 加载 DXIL，Vulkan 加载 SPIR-V。当前 SPIR-V 仅编译校验。
- **DXIL 可加载性**：实测 `slangc` 产物未签名，开发者模式下 D3D12 可加载。M0-05 已把**验证**接入构建：39 个容器每次构建都由 `mr_dxil_validate` 送进 `dxil.dll` 的 `CLSID_DxcValidator`（与运行期加载器同一份代码），并含一条「截断 1 字节必须被拒」的自检（机制见 §5.26，实测记录见 §12 第 34 条）。**签名**在当前工具链不可得（DXC 1.9 的校验器在默认与 `InPlaceEdit` 两种 flags 下都不写 `SIGN` part，DXC 2026 的 `dxc.exe` 产物同样没有），无开发者模式机器的运行验证仍未完成——M4-04 用发布包重估了一次（0/37 个容器带 `SIGN` part），结论仍是未解决（见 §12 第 40 条）。加载失败必须在管线创建阶段立即报错。
- **绑定表（D3D12 space / Slang 声明 / C++ 结构）**：

| 阶段 | 槽位 | 资源 | 大小/内容 |
| --- | --- | --- | --- |
| VS | `b0, space1` | `SceneFrameVS` | 64 B：`viewProjection` |
| VS 顶点 slot 1 | 实例流（vertex buffer，不占 uniform 槽） | `shader::SceneDrawVS` | 144 B/实例：`model`、`normalMatrix` 的 8 个 `float4` 列 + `skinOffset` + `morphOffset` + 8 B padding；静态变体读 8 列，蒙皮变体只读 `skinOffset`，morph 变体把 `skinOffset`/`morphOffset` 当一个 `uint2`（location 13）读，见 §5.10/§5.16/§5.17 |
| VS | `t0, space0` | `StructuredBuffer<float4x4> skinPalette` | 仅蒙皮变体声明；每矩阵 64 B、最多 65536 个，`skinOffset + joint` 索引，缓冲用途含 `GRAPHICS_STORAGE_READ`（§5.16） |
| VS | `t0/t1, space0`（仅 morph）或 `t1/t2, space0`（蒙皮 + morph） | `StructuredBuffer<float4> morphDeltas`、`morphState` | 增量缓冲整场景一份（§5.17）：每个目标每个顶点 16/32/48 B（POSITION / +NORMAL / +TANGENT），由几何块头部给出基址与 stride；`morphState` 每帧重建，每个几何块 1 个头部 float4（`asuint` 还原 `deltaBase, vertexBase, targetCount \| layout<<16, 0`）+ `ceil(targetCount/4)` 个权重 float4。两个缓冲同样 `GRAPHICS_STORAGE_READ`，且**每个变体内部从 0 紧凑编号**：morph = 增量 0 / 状态 1，skin+morph = 调色板 0 / 增量 1 / 状态 2 |
| PS | `b0, space3` | `SceneFramePS` | 208 B：相机位置、方向光方向/强度、光色、天空/地面环境光、光 VP、阴影参数、阴影 texel 尺寸、IBL 开关与预过滤最大 mip、OIT 权重深度尺度 |
| PS | `b1, space3` | `SceneMaterialPS` | 544 B：10 个 float4 头（baseColor/emissive 因子、metallic/roughness/alphaCutoff/alphaMode、法线缩放/occlusion 强度、specularColorFactor、extensionParams 扩展开关位域、clearcoatParams、sheenParams、anisotropyParams、iridescenceParams）+ `uvTransformA[12]`（m00,m01,m10,m11）+ `uvTransformB[12]`（offset.xy），见 §5.13/§5.36/§5.37 |
| PS | `b2, space3` | `SceneLightsPS` | 528 B：`counts`（x = 活动灯数）+ 8 × 64 B 灯（position+range / direction+type / color+intensity / cone），见 §5.12 |
| PS | `t0..t11, space2` | 十二类材质纹理 | baseColor、metallicRoughness、normal、occlusion、emissive、specular、specularColor、clearcoat、clearcoatNormal、sheenColor、anisotropy、iridescenceThickness |
| PS | `s0..s11, space2` | 对应 sampler | 每槽独立 sampler，可回退默认采样器 |
| PS | `t12/s12, space2` | 阴影图 + sampler | `D32_FLOAT`、nearest、clamp；阴影通道只绑定 baseColor `t0/s0` |
| PS | `t13/t14, space2` | 辐照度立方图 + 预过滤立方图 | `RGBA16F` cube；`iblParams.x` 为 0 时指向 1×1 占位贴图 |
| PS | `t15, space2` | BRDF LUT | `R16G16_FLOAT` 2D，uv = (NdotV, roughness) |
| PS | `s13..s15, space2` | IBL sampler | 三槽共用一个 linear/linear + CLAMP_TO_EDGE 采样器 |
| OIT PS | `b0/b1/b2, space3` + `t0..t15/s0..s15, space2` | 与 scene PS 完全相同 | `oit.frag` 复用同一份帧/材质/灯光常量与十六个纹理槽（十二类材质 + 阴影 + 三个 IBL），只是将 `shadeScene` 的结果写入两张累加目标（见 §5.11） |
| transmission PS | `b0..b3, space3` + `t0..t15/s0..s15, space2` | 帧/材质/灯光 + `TransmissionPS` + 十六类纹理 | `transmission.frag` 的独立布局（M5-03，M5-04 扩到 16 槽，见 §5.38/§5.39）：槽 0..6 为材质 7 槽、7 transmission、8 thickness、9 diffuseTransmission（线性，读 A）、10 diffuseTransmissionColor（sRGB，读 RGB）、11 透射前颜色拷贝、12 阴影、13..15 IBL；`TransmissionPS` 272 B：`viewProjection`、`screenParams`、`transmissionParams`、`attenuationColor`、`diffuseParams`（factor/dispersion/扩散模式/色散开关）、`diffuseColor` 与 transmission/diffuse 各两组 UV 变换（64..256） |
| sky PS | `b0, space3` / `t0,s0 space2` | `SkyPSUniforms` + 天空立方图 | 64 B：仅逆 VP；立方图 512² `RGBA16F`，linear/linear + CLAMP，采样 mip 0 |
| tonemap PS | `b0, space3` / `t0..t3,s0..s3 space2` | `TonemapPSUniforms` + HDR + OIT 累加 + bloom | 32 B：曝光、是否手动 sRGB 编码、是否合成 OIT、是否合成 bloom、bloom 强度、padding；`t1` = `RGBA16F` 颜色/覆盖累加，`t2` = `R16G16_FLOAT` 权重与 ln(1-α) 累加，`t3` = `RGBA16F` bloom level 0；关闭 OIT/bloom 时各自指向 1×1 占位贴图 |
| bloom PS（prefilter） | `b0, space3` / `t0..t2,s0..s2 space2` | `BloomPSUniforms` + 1× HDR + OIT 累加 | 32 B：`thresholdKnee`（x 阈值、y knee、z 曝光、w 是否 resolve OIT）+ `texelSize`（**源**尺寸的倒数）；prefilter 读 1× HDR 与两张 OIT 累加目标（`thresholdKnee.w = 0` 时后两个槽仍绑占位但不采样），降/升采样只读 `t0` 上一级金字塔 |
| bloom PS（down/upsample） | `b0, space3` / `t0,s0 space2` | `BloomPSUniforms` + 上一级金字塔 | 同一份 32 B，`texelSize` 传**源**（上一级）尺寸倒数；升采样管线为 `ONE/ONE` 加性混合、`LOADOP_LOAD` 原地累加到下一级 |
| fxaa PS | `b0, space3` / `t0,s0 space2` | `FxaaPSUniforms` + LDR 离屏 | 16 B：`rcpFrame`（目标尺寸倒数）、是否目标为 sRGB 格式、padding；输入是 tonemap 写出的 `R8G8B8A8_UNORM` LDR |
| shadowmap_debug PS | `b0, space3` / `t0,s0 space2` | `ShadowDebugPSUniforms` + 阴影图 | 16 B：是否手动 sRGB 编码、目标宽高比；D32 采样，nearest/clamp |
| overlay_line VS | `b0, space1` | `SceneFrameVS` | 64 B：复用 `viewProjection`；无片元资源 |
| sky_cube PS | `b0, space3` | `SkyCubePSUniforms` | 96 B：面索引 + 光照/天顶/地平线/地面颜色；无纹理，直接求值解析天空 |
| ibl_filter PS | `b0, space3` / `t0,s0 space2` | `IblFilterPSUniforms` + 天空立方图 | 32 B：面索引、粗糙度、源 mip、模式（辐照度/预过滤） |
| brdf_lut PS | 无 | — | 积分只依赖 uv 与编译期样本数，因此既不绑定纹理也不绑定 uniform 缓冲 |
| mip_filter CS | `t0, space0` / `u0, space1` / `b0, space2` | 源 mip + scratch + `MipFilterParams` | 32 B：目标宽高、源宽高、源 level、法线标志、线性目标标志、padding；`numthreads(8,8,1)`，不用采样器与 push 常量之外的绑定（§5.19） |
| mip_copy VS/PS | 无 VS 资源；PS `t0, space2` + `s0, space2` | scratch 纹理 + 占位 sampler | 顶点只发 `SV_VertexID` 全屏三角形；SDL 要求采样槽与 sampler 一一对应，故声明并绑定一个不会被采样的 sampler（片元只用 `Load`） |

- SPIR-V 映射：顶点 UBO set 1、像素 UBO set 3、纹理与采样器 set 2；矩阵统一 `column_major`，GLM 列主序直接上传，无转置。
- 顶点属性：`asset::Vertex` 为 96 B。静态管线在 slot 0 声明 `TEXCOORD0..4` → location 0..4（position float3、normal float3、uv float2、tangent float4、color float4）；slot 1 的 `TEXCOORD5..12` → location 5..12 是实例速率的 model/normalMatrix 列，深度-only 的 `shadow` 顶点输入只声明 5..8。蒙皮管线在 slot 0 声明 location 0..4 加 `TEXCOORD5/6` → 5/6（JOINTS UINT4、WEIGHTS float4），slot 1 只声明 location 7 的 `skinOffset`（UINT）。M3-03 的 morph 变体只在 slot 1 追加一个 `TEXCOORD13`（UINT2 = `skinOffset` + `morphOffset`，两字段相邻）并要求 `SV_VertexID`（系统值，不占输入槽）：scene 侧属性数为静态 13 / morph 14 / 蒙皮 8 / 蒙皮 + 变形 8（此时 location 13 取代 7），shadow 侧为 7 / 8 / 6 / 6。布局不靠手写数字：属性偏移由 `offsetof(asset::Vertex, …)` 与 `offsetof(shader::SceneDrawVS, …)` 生成、`renderer.cpp` 有 `static_assert(sizeof(asset::Vertex) == 96)`；uniform 结构的大小/偏移在 `src/render/shader_types.h` 的结构定义处 `static_assert`，测试不复述这些数字。
- 材质缺图使用默认纹理；只有 alphaMode（不透明/混合）与双面（背面剔除开关）形成 4 条静态 scene 管线变体，另加 2 条 OIT 累加管线（双面决定 cull 模式，其余状态固定：两张累加目标、关闭深度写、`LESS` 深度测试）、2 条透射管线（M5-03 起，M5-04 复用同一通道与管线，与 opaque 同目标、无混合、深度测试与写入均为 `LESS`，只有场景里真的有透射/扩散透射材质时才创建，见 §5.38/§5.39）、1 条 depth-only 阴影管线、sky、2 条 tonemap（是否手动 sRGB）、2 条 shadow-map debug 全屏管线（交换链/截图格式）、1 条线框叠加管线（HDR + 深度附件、`LINELIST`、alpha 混合、关闭深度测试），以及 1 条天空立方图生成管线（`RGBA16F` 立方图颜色目标）与 2 条 IBL 预计算全屏管线（滤波、BRDF LUT，目标分别为 `RGBA16F` 立方图与 `R16G16_FLOAT` 2D）。M3-02 按同一组 alphaMode/双面/OIT 组合新增 6 条蒙皮 scene 管线与 1 条蒙皮阴影管线，蒙皮 OIT 复用 `scene_skin.vert` + `oit.frag`。**M3-03 起这些管线不再无条件创建**：`selectVertexVariants()` 按图元实际需要的顶点变体（静态 / morph / skin / skin+morph，静态恒含）汇成位集，只为集合内变体各建 6 条 scene + 1 条阴影（场景含透射材质时再加该变体的 2 条透射管线，总数 **32** 槽 = 4 变体 × 4 批 × 2 双面性），实测 `pbr_showcase.glb` 6 + 1、`skinning_showcase.glb` 12 + 2、`morph_showcase.glb` 18 + 3，`--no-morph` 时后者退回 12 + 2 且不分配 morph 缓冲。alphaMask 在片元中 `discard`，不单独生成管线。M2-09 起 scene/OIT/transmission/sky/overlay 的 `multisample_state.sample_count` 跟随 `--msaa`，shadow/tonemap/debug 固定 1×。M3-08 再加 3 条 bloom 全屏管线（prefilter/降采样各 1 条、升采样 1 条带 `ONE/ONE` 加性混合，全部 1×）与 2 条 FXAA 管线（交换链/截图格式各 1 条），与 tonemap 同样按目标格式而非变体集合创建，始终存在。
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
- **回退与占位**：`--no-ibl`、天空立方图生成失败，或纹理/管线/预计算任一环节失败时，`iblParams.x = 0`，片元退回 M1 的半球天空/地面环境光近似；两种情况都会绑定 1×1 的立方图与 LUT 占位贴图，因为 scene 片元声明了 16 个采样器槽（M5-02 起；M5-01 为 11 个），D3D12 要求全部合法绑定。IBL 产物常驻显存约 1.30 MiB，另有 §5.9 的 16.00 MiB 天空立方图。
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

- **变换从常量缓冲搬到实例流**：`SceneDrawVS`（model + normalMatrix，128 B；M3-02 追加 `skinOffset` 后 144 B）不再是 per-draw UBO，而是 vertex slot 1 的实例速率顶点流；scene 顶点着色器声明 8 个 `float4` 列属性（location 5..12），shadow 只声明 model 的 4 列（5..8），因此两个顶点阶段的 `num_uniform_buffers` 都从 2 降到 1。绘制改为 `SDL_DrawGPUIndexedPrimitives(pass, indexCount, instanceCount, firstIndex, 0, firstInstance)`。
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

坑点：`SceneMaterialPS` 的槽位顺序必须与 GPU 端数组下标一致（0 baseColor、1 metallicRoughness、2 normal、3 occlusion、4 emissive），否则法线贴图会拿到 baseColor 的变换；Slang 侧不能把矩阵存成 `float2x2`（std140 的 16 B 对齐会让后面所有槽位错位），必须用两个 float4 数组；非均匀缩放下的切线逆变换是近似，不能宣称与 MikkTSpace 逐位一致。〔M5-01 把该布局扩到 320 B、7 个槽（新增 specular/specularColor 与扩展开关字段），本节其余语义不变，见 §5.36。〕

### 5.14 MSAA 离屏解析（M2-09，已实现）

- **开关与能力查询**：`--msaa N` 接受 1/2/4/8，默认 4，采样数在启动时固定，运行期与 resize 都不改变。初始化对 HDR 颜色、深度以及 OIT 开启时的权重格式调用 `SDL_GPUTextureSupportsSampleCount`，从请求值逐级 8→4→2→1 回退，回退时打印 warning；本机 GTX 1650/D3D12 对 `RGBA16F`、`D32_FLOAT`、`R16G16_FLOAT` 均支持 1/2/4/8。
- **目标与 resolve**：每帧在飞在 MSAA 开启时新增多采样 `msaaColor`（`RGBA16F`、仅 `COLOR_TARGET`）与 `msaaDepth`（`D32_FLOAT`），OIT 开启时再加多采样 `msaaOitAccum`（`RGBA16F`）与 `msaaOitWeights`（`R16G16_FLOAT`）；均为 1 mip、不带 `SAMPLER`。1× 的 `hdrColor`/`oitAccum`/`oitWeights` 保留为 resolve 目标，也是 tonemap 唯一读取的来源。主通道颜色 `STOREOP_RESOLVE` → `hdrColor`，OIT 通道两张目标各自 resolve；resolve 在 `SDL_EndGPURenderPass` 执行，`cycle_resolve_texture = false`。深度不 resolve（SDL_GPU/D3D12 不支持解析深度），OIT 通道直接以多采样深度做逐样本深度测试；`--msaa 1` 不分配任何多采样目标，仍走原 `STORE` 路径。
- **管线一致性**：`multisample_state.sample_count` 必须与附件采样数一致，因此 scene 的 4 条变体、OIT 的 2 条、sky 与 overlay line 都跟随 `sampleCount_`；shadow、tonemap、shadow-map debug 仍为 1×。管线的采样数在启动时随配置一次性创建，不在运行期重建。
- **覆盖与着色**：MSAA 只改善几何覆盖边缘（球体轮廓、地面网格、透明玻璃边界），不启用 alpha-to-coverage、sample shading 或 per-sample 着色；材质内部像素的着色次数与 1× 相同，所以成本主要是带宽与 resolve，而非片元着色。MASK 的 `discard` 发生在片元阶段，其镂空边缘不会因 MSAA 获得额外抗锯齿；阴影贴图仍为 1×，阴影边缘继续由 PCF 处理。
- **OIT 交互**：透明几何在多采样目标上逐样本深度测试，累加色与 `ln(1-α)` 权重在 resolve 时取平均，边缘像素的部分覆盖自然转为部分权重/覆盖度。但加权混合 OIT 本身是近似，MSAA 只是在其上再叠一层覆盖近似，不能宣称与解析排序等价。
- **显存**：4× 每帧约 116 B/px（1× HDR 8 + 4× HDR 32 + 4× 深度 16 + 1× 累加 8 + 4× 累加 32 + 1× 权重 4 + 4× 权重 16）。两帧在飞：1080p 约 458.8 MiB（较 1× 增加 363.9 MiB）、1440p 约 815.6 MiB、4K 约 1835.2 MiB；8× 4K 约 3353.9 MiB，需按目标硬件选择档位。
- **验收**：`--msaa 1` 与 M2-08 的六份 720p Release 基线逐字节一致；4× 相对 1× 的差异全部落在几何/透明边缘（`pbr_showcase` OIT 3585 px、单通道最大 180，`transparency_showcase` OIT 3745 px、最大 131，`material_extensions_showcase` 4005 px、最大 116），画面内部无变化；对比图见 `docs/images/m2-09-msaa-compare.png`。Release 4K 填充受限场景 1× 107.7 FPS → 4× 87.3 FPS（约 −19%），720p/1080p/1440p 的 1/2/4/8 档差异在会话噪声内。Debug `--gpu-debug` 120 帧、resize/最小化/全屏 4000 帧脚本均 0 验证错误。

坑点：多采样纹理不能同时带 `SAMPLER`，所以任何需要采样的后处理都必须读 resolve 后的 1× 目标；深度不能 resolve，OIT 的深度测试要直接绑定多采样深度而不是 1× 深度，否则样本与颜色不匹配；管线采样数与附件不一致时 D3D12 会在创建/绑定阶段直接报错，而不是静默降级；`--msaa` 非法值（如 3）必须在解析参数时失败，不能交给运行期四舍五入。

### 5.15 节点动画（M3-01，已实现）

- **数据模型**：`asset::Scene` 增加节点表（父索引、`inScene`、原始局部矩阵、基 TRS、当前世界矩阵）与「父先于子」的 `nodeOrder`；`Primitive.node/localBounds` 记录图元所属节点与局部几何 AABB，`PunctualLight.node` 记录附着节点。带 `matrix` 的节点保留原矩阵、不参与 TRS 动画（glTF 不允许对 matrix 节点做 TRS 动画），其子节点照常继承；蒙皮节点暂按刚体节点播放，M3-02 接管。
- **导入**：只接受 `translation`、`rotation`、`scale` 三种 TRS path；输入时间必须是未归一化 FLOAT SCALAR 且严格递增，输出类型/数量与 path 匹配（cubic 为 3× 关键帧），rotation 关键帧导入时归一化。`KHR_animation_pointer`、未知 path/插值、缺失 sampler、重复 node+path、越界或不在选中场景的节点、matrix 节点通道均跳过并汇总 warning，不使整个资产失败；全部通道被跳过的 clip 丢弃；clip 时长取有效通道输入时间的最大值。`weights` 通道由 M3-03 接管，写入扁平权重向量的对应节点切片（见 §5.17）。
- **采样**：STEP 在关键帧区间取左键并在首尾钳制；LINEAR 对平移/缩放做 lerp、对旋转做最短路径 slerp（dot<0 时翻转符号）；CUBICSPLINE 用 Hermite 基与 `t1-t0` 缩放切线，旋转逐分量插值后归一化；早于首键/晚于末键钳制；`duration<=0` 的 clip 视为静态。`evaluateAnimationPose` 先写基 TRS 与通道值，再按 `nodeOrder` 合成局部/世界矩阵，保证父先于子。
- **播放与 CLI**：默认播放 clip 0；`--no-animation` 保持静态默认姿态；`--animation NAME|INDEX` 先精确匹配名称再回退数字索引，未找到时退出码 1 并列出可用 clip；`--animation-time`、`--animation-speed 0–10`（0 等价暂停）、`--animation-paused`、`--no-animation-loop`。运行期 Space 暂停/继续、Left/Right 前后 0.5 s、R 回到 0、L 切换循环；FPS 行追加 clip、时间、暂停/循环与速度。`--screenshot` 强制在初始时间暂停以保证重复运行像素一致；`--benchmark` 不强制暂停。
- **逐帧更新**：仅当存在选中 clip 且未暂停/速度>0/duration>0 时执行：采样通道 → 按遍历序合成局部 TRS 与世界矩阵 → 更新图元世界/法线矩阵及局部 AABB 的世界包围盒 → 更新附着灯位置/方向。相机与阴影 caster 剔除使用逐图元当前 AABB；实例化、合批、OIT 与阴影复用既有实例流，不新增 GPU 资源或着色器变体。
- **包围盒与阴影**：初始化时采样 clip 的全部关键帧时间与相邻中点（上限 256 个采样），与静态场景包围盒求并集，供自动取景、阴影正交视锥、灯选择与 OIT 深度尺度使用，避免动画越界被裁掉或因逐帧拟合产生阴影抖动；逐图元 AABB 仍逐帧更新。关键光方向随动画变化时重算阴影矩阵；灯的选择集合固定，不逐帧重排；`--shadow-frustum-debug` 线框仍停留在初始化状态。
- **绕序与退化**：几何索引的镜像绕序在加载时按默认姿态烘焙；动画若改变节点行列式符号，绕序不会自动切换，首次检测到 warning 并登记为限制。动画缩放到奇异附近时法线矩阵回退单位矩阵并 warning，避免 NaN/Inf 污染包围盒；灯节点变换塌缩时保留上一帧位姿并 warning。
- **验收**：`animation_showcase.glb` 两个 clip 在 t=0 均与 `--no-animation` 逐字节一致，六份 720p Release 基线不变；t=0.75/1.5 相对 t=0 分别有 84,834/96,695 个像素差异，t=6 整周期与静态一致，loop 下 t=7 等于 t=1。`animation_sampling.glb` 覆盖 STEP/LINEAR/CUBICSPLINE、最短路径、层级世界矩阵、首尾钳制与异常通道跳过。Debug `--gpu-debug` 120 帧、resize/最小化/全屏脚本均 0 验证错误；1080p 4× 下静态/暂停/播放三组墙钟 2.02–2.46 ms，差异在噪声内。对比图 `docs/images/m3-01-animation.png`。

坑点：`--screenshot` 的暂停必须发生在初始时间求值之后，否则截到的是默认姿态而不是 `--animation-time` 指定姿态；STEP 在恰好等于关键帧时间时取左键，不要用 `lower_bound` 误取右键；CUBICSPLINE 的四元数分量 Hermite 结果必须重新归一化；动画包围盒的初始化采样发生在渲染器取景与阴影拟合之前，晚于该步骤会得到错误阴影范围；matrix 节点的子节点仍要参与动画姿态合成，不能因为跳过该节点通道而丢掉整棵子树。

### 5.16 GPU 蒙皮（M3-02，已实现）

- **数据模型**：`asset::Scene` 增加 `skins`（关节节点索引 + `inverseBindMatrices`，缺失时补单位矩阵），`Primitive` 增加 `skin`（无效为 -1）与逐关节影响 AABB，`SceneNode` 继续作为关节的普通节点参与 M3-01 姿态合成。`asset::Vertex` 从 64 B 增至 96 B，尾部追加 `joints`（uvec4，局部关节索引）与 `weights`（vec4，导入时归一化）；未蒙皮顶点为零权重。蒙皮图元的网格节点 TRS 按 glTF 规范忽略，其子节点仍正常继承；非蒙皮图元完全沿用原实例矩阵路径。
- **导入与回退**：只支持 `JOINTS_0`/`WEIGHTS_0`、每顶点最多 4 个影响；`JOINTS_1..n`/`WEIGHTS_1..n` 忽略并 warning。JOINTS 接受 UNSIGNED_BYTE/UNSIGNED_SHORT，WEIGHTS 接受 FLOAT 或归一化 UNSIGNED_BYTE/UNSIGNED_SHORT；负/非有限权重记 0，有效权重重新归一化，全零回退 joint 0（权重 1），越界 joint 影响丢弃，全部无效同样回退。`inverseBindMatrices` 必须是 MAT4 FLOAT 且计数等于 joint 数；skin 索引越界、关节不在选中场景、缺 JOINTS/WEIGHTS、accessor 解码失败时该图元回退为不蒙皮（节点变换下的绑定姿态）并 warning，不使资产失败。单 skin 上限 1024 关节（导入期把该 skin 标记为无效），全局调色板上限 65536 矩阵（渲染器超限时回退并 warning）。
- **蒙皮数学**：世界空间调色板 `M_j = world(joint_j) * inverseBind_j`；顶点世界位置为 `Σ w_i · M_{j_i} · p`。法线与切线用四个影响矩阵的加权 3×3 线性部分变换后归一化，切线 `w` 符号保持不变；非均匀关节缩放不做逐关节逆转置，这是刻意保留的近似（见遗留）。权重已在导入期归一化，着色器直接混合。
- **调色板与更新**：每个蒙皮节点拥有一段连续调色板，该节点的所有图元共享；实例载荷的 `skinOffset`（`SceneDrawVS` 偏移 128）指向区间起点。调色板与实例流一样按 2 帧在飞各建一套 storage buffer + transfer buffer，在阴影与主通道之前上传；姿态变化（播放/seek/初始姿态）重算 CPU 矩阵，静止时仍每帧上传当前快照。初始化顺序为「构建调色板区间 → 刷新调色板与图元包围盒 → 计算动画包围盒 → 应用 t=0 姿态」，保证取景与阴影拟合看到最终姿态。
- **GPU 管线与绑定**：`scene_skin.slang` / `shadow_skin.slang` 只定义 `MR_SKINNING=1` 后包含基础源，生成 `scene_skin.vert`、`shadow_skin.vert` 两个阶段；场景侧 6 条变体（opaque/blend × 单双面 + OIT 两态）与 1 条阴影变体。蒙皮顶点流在 slot 0 读取 location 0..6（位置/法线/UV/切线/颜色/JOINTS/WEIGHTS），slot 1 只读 location 7 的 `skinOffset`；调色板以 `StructuredBuffer<float4x4>` 绑定在 vertex `t0, space0`，创建 shader 时 `num_storage_buffers=1`，buffer 用途含 `SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ`，主通道与阴影通道都必须在绘制前重新绑定。OIT 复用 `scene_skin.vert` + 现有 `oit.frag`，不新增片元路径。
- **包围盒与阴影**：导入期为每个蒙皮图元的每个关节累计「受该关节影响的顶点」的物体空间 AABB；逐帧用该关节的调色板矩阵变换 8 个角点并取并集，得到保守世界 AABB，供相机/阴影 caster 剔除与绘制排序使用。动画取景仍按关键帧 + 相邻中点采样（上限 256），蒙皮图元用同一套关节包围盒求并集；静态地面通常支配整体 bounds，因此自动取景与阴影拟合在绑定/动画路径一致。`--shadow-frustum-debug` 线框仍停留在初始化姿态。
- **CLI、统计与一致性**：`--no-skinning` 关闭调色板与蒙皮管线选择，蒙皮图元按节点变换绘制绑定姿态（用于 A/B 与回归）。日志打印 skin 数、关节数、蒙皮节点/图元数、调色板矩阵数与每帧字节，以及导入期/渲染器的回退原因。`--benchmark` 的 draws/batches/instances 语义不变；蒙皮与静态图元可按实例键同批，但按 `skinned` 标志选择管线。无 skin 资产不进入调色板/蒙皮路径，六份 720p 基线逐字节一致。
- **验收**：`skinning_showcase.glb` 在 t=0 与 `--no-animation`、`--no-skinning` t=0 逐字节一致；t=1.5 相对 t=0 有 14,839 px 差异（1.61%，单通道最大 197），`--no-skinning` t=1.5 与蒙皮 t=1.5 有 14,398 px（1.56%，最大 197），两根柱向外弯曲、法线/阴影与末端标记正确。`skinning_sampling.glb` 逐值核对调色板、LBS 位置/法线、逐关节包围盒、权重剪枝与各类回退。Debug `--gpu-debug` 120 帧与 resize/最小化/全屏脚本 0 验证错误；1080p 4× 下蒙皮/关闭的 GPU 提交跨度中位数 1.15/1.11 ms，均低于 4.0 ms 预算。对比图 `docs/images/m3-02-skinning.png`。

坑点：调色板 storage buffer 不绑定也能通过管线创建，但绘制时会读到空描述符或上一帧内容，主通道与阴影通道必须各自绑定；`SDL_BindGPUVertexStorageBuffers` 接收的是 `SDL_GPUBuffer* const*` 而不是 `SDL_GPUBufferBinding*`，传错类型在 MSVC 下是编译错误、在其它编译器下可能静默错位；`StructuredBuffer<float4x4>` 直接按 GLM 列主序读取，不能套用实例流属性的 `columnsToMatrix` 转置；蒙皮图元的模型矩阵虽然仍在实例载荷里，但着色器不能读它，否则会给已经处于世界空间的蒙皮结果再乘一次节点变换。

### 5.17 变形目标（M3-03，已实现）

- **数据模型**：`asset::Scene` 增加 `morphs`（每段共享几何一份 `MorphGeometry`，同 mesh 的多个 primitive、复用该 mesh 的多个节点共用同一块增量）、`nodeMorphWeights`（每个声明了 targets 的节点一个 `MorphWeightRange{offset,count}`）与扁平 `morphWeightDefaults`；`Primitive` 增加 `morph`（-1 = 无）、`morphWeightBase/Count`。`MorphGeometry` 存 `vertexBase/vertexCount`（用于把全局 `SV_VertexID` 折回块内顶点号）、`declaredTargetCount`（glTF 声明数，权重向量按它定长）与 `targetCount`（截断后着色器可索引数），增量按 `(localVertex * targetCount + target) * stride` 打包，`stride = layout + 1` 个 float4（16/32/48 B）。缺省属性存成零增量而不是分支，所以布局值同时就是步长信息，经头部 `layout<<16` 传给 GPU。
- **导入与回退**：只支持相对（additive）morph 的 `POSITION`/`NORMAL`/`TANGENT` 三类增量。旧式绝对目标由 `mesh.extras.targetAttributes` 或 primitive extras 声明，本项目按属性丢弃并 warning（宁可少一个属性，也不把绝对值当增量叠加），丢掉 POSITION 时该目标整体作废。accessor 必须 FLOAT、计数等于顶点数，否则**只丢该目标**并 warning，其余目标照常导入——被丢目标仍保留权重槽（增量为零），因此 `weights` 数组索引与 glTF 一一对应，后续 mesh 的槽位不会整体前移；NORMAL/TANGENT 不合格只丢对应属性并降一档布局。`targetAttributes` 之外的未知属性直接忽略并计数。每图元最多 16 个目标（`kMaxMorphTargetsPerPrimitive`），超出截断但权重槽照留；全局增量上限 `kMaxMorphDeltaFloat4s = 2ull << 20`（2 Mi）个 float4（32 MiB），超过就整块几何不建 morph 并 warning。非有限增量分量按零处理并计数。
- **权重语义**：`normalizeMorphWeights` 先把每个权重钳到 `[0,1]`（非有限/负记 0），再在**总和 > 1** 时整片除以总和——部分混合（和 < 1）不会被放大到满形变，这与 CPU 参考实现和着色器共用同一约定。`weights` 动画通道写入 `AnimationPose::weights[range.offset + primitive.morphWeightBase]`，归一化以图元自己声明的切片为单位；`path = "weights"` 的通道落在无 morph 的节点上会被跳过并 warning。matrix 节点允许挂 weights 通道（不触碰节点变换）。
- **数学顺序**：先 morph 后 skin，与 glTF 规范一致。顶点路径为 `p' = p + Σ wₜ·Δpₜ`、`n' = normalize(n + Σ wₜ·Δnₜ)`、`t' = normalize(t + Σ wₜ·Δtₜ)`（`w > 0` 才读增量，零权目标不产生带宽），退化到零向量时回退基值；法线/切线的增量缺失时保持基值。蒙皮阶段沿用 §5.16 的调色板混合，morph 结果作为其输入。`asset::applyMorphPosition/Normal/Tangent` 是这条路径的 CPU 参考实现，`mr_gltf` 逐值核对。
- **GPU 管线与绑定**：顶点变体按（是否蒙皮 × 是否变形）四个：`scene`/`scene_morph`/`scene_skin`/`scene_skin_morph`，`shadow` 同族四个；由 `selectVertexVariants()` 依场景实际需要惰性创建，每变体 6 条 scene + 1 条阴影，片元完全共用。实例载荷在既有 padding 里追加 `morphOffset`（与 `skinOffset` 相邻），morph 变体用**一个** `TEXCOORD13`（UINT2）读到两者，并要求 `SV_VertexID`（系统值，不占输入槽）。`morphDeltas` 加载时一次上传、常驻；`morphState` 每帧重建：每块 1 个头部 float4（整值以 `float4FromBits` 存位、着色器 `asuint` 还原，避免浮点转整误差）+ `ceil(targetCount/4)` 个权重 float4，2 帧在飞各一套 storage/transfer buffer，在阴影与主通道之前上传。**storage 索引按变体紧凑编号**（SDL 的绑定序号就是该管线自己的声明序号）：morph 变体 = 增量 0 / 状态 1，蒙皮变体 = 调色板 0，蒙皮 + 变形 = 调色板 0 / 增量 1 / 状态 2，`bindVariantStorage` 在切管线族时按位集重绑，并用 `kNoVariantBound` 哨兵避免同批重复绑定。这一点覆盖了设计冻结时的「全局 slot 0/1/2」写法，见本节末坑点。
- **包围盒与剔除**：`computeMorphBounds` 给出权重无关的保守上界 = 基 AABB ∪ 每个目标在 `w = 1` 时的位移盒，供相机/阴影 caster 剔除、自动取景与阴影正交拟合，因此形变中途不会因包围盒收缩导致阴影抖动或误剔除；蒙皮 + 变形图元再用 `morphDeltaBounds` 扩展逐关节影响盒（§5.16），两路并集。上界是保守的：形变最小时剔除范围偏大，这是为稳定性刻意接受的代价。`InstanceKey` 含 `skinned` 与 `morphed` 两个标志，四种组合互不合批；`morphOffset` 为 `kNoMorphOffset` 的实例走静态路径。
- **CLI、统计与一致性**：`--no-morph` 让所有 morph 图元退回其变体对应的非变形管线（静态或蒙皮），不分配 `morphDeltas`/`morphState`，用于 A/B 与回归。加载日志打印几何块数、导入/声明目标数、morph 图元数与增量字节；运行日志打印 `Morph: GPU additive | … | N delta float4 (x MiB) | M state float4 per frame`；被丢弃的目标/属性与回退原因逐条 warning。`--benchmark` 的 GPU 提交跨度包含 `morphState` 上传。无 morph 资产完全不进入这条路径。
- **验收**：`morph_showcase.glb`（2410 顶点 / 9 primitive / 6 个几何块 / 15 目标 / 13264 delta float4 = 212,224 B）的 t=0 与 `--no-morph`、`--no-animation` 逐字节一致；t=1.5 单目标满权相对 t=0 变 6,602 px（0.72%，单通道最大 178），t=2.25 多目标混合变 21,523 px（2.34%，最大 182），其中 `--no-morph` 对照仅变 1,439 px（关节旋转），morph 净贡献 21,329 px（2.31%，最大 181）且局限在变形网格区域（x∈[522,804]、y∈[368,533]），区域内无纯黑/纯白像素。六份 720p Release 基线与 M3-03 前的 23 个既有 DXIL（`out/shader-baseline-m3-03`）逐字节一致，4 个既有 SPIR-V（`scene`/`scene_skin`/`shadow`/`shadow_skin` 的 vert）只差调试名/装饰顺序与一处提前的 `OpLoad`。管线惰性创建对照：静态 6 + 1、蒙皮 12 + 2、含 morph 18 + 3、`--no-morph` 退回 12 + 2。Debug `--gpu-debug` 与 resize/最小化/全屏/F11/Space/Right 脚本 0 验证错误、退出码 0。内存与带宽见 §10.4，对比图 `docs/images/m3-03-morph.png`。

坑点：storage buffer 的绑定序号是**每条管线自己的声明序号**，把「全局 slot 1/2」直接传给只有两个缓冲的 morph 管线会让它读到调色板或空描述符，因此必须逐变体紧凑重绑；`SV_VertexID` 在 SDL_GPU/D3D12 下没有输入槽，只能靠 `vertexId - vertexBase` 折回块内索引，所以增量基址与 `vertexBase` 必须以整数位存进头部（浮点转换会丢精度）；权重归一化只能在 CPU 侧做一次并让着色器读归一化结果，两边各自归一化会因求和顺序产生可见差异；保守包围盒让 `--shadow-frustum-debug` 线框在形变中途看起来"过大"，这是设计而非 bug。

### 5.18 异步加载与运行期替换（M3-04，已实现）

- **线程切分**：`asset::AssetLoader`（`src/asset/loader.*`）只有一条懒启动的 worker 线程，它是 `asset::loadGltf` 的唯一调用者——tinygltf 与 stb 因此天然串行，不需要 `STBI_THREAD_LOCAL`，也不必担心导入器内部按次缓存的状态；worker 绝不触碰任何 GPU API，所有 `SDL_*GPU*` 调用仍留在拥有 device 的主线程。结果用 `std::move` 交出 `asset::Scene`（`std::vector` 移动，不复制像素），主线程用 `poll()` 非阻塞收取。`stop()` 固定为「停止接受新请求 → 让在跑的解码自然结束 → join」，绝不 `detach`。静态 CRT 下 `std::thread` 直接可用，CMake 没有新增 `find_package(Threads)`。
- **状态机与取消**：每个请求一个单调递增 id，状态 `Queued → Decoding → Ready/Failed`，外加 `Cancelled`（还在队列、解码前取消，worker 直接跳过）与 `Discarded`（已在解码、结果只能丢弃）。**解码不可中断**：tinygltf 没有可插入的检查点，杀线程会同时泄漏其分配并与 CRT/日志竞争，所以取消的语义是「结果丢弃」，延迟上界是该任务剩余解码时间——这是本项公开承认的成本，不是 bug。
- **单槽与 latest-wins**：队列不设长度上限，但渲染侧只保留一个「待上传槽」。后到的 `Ready` 结果取代正在分帧上传的旧槽（旧槽纹理进延迟销毁队列、其余句柄与 CPU 副本立即释放，日志 `Pending slot superseded: … | N job(s), X MiB submitted`），因为「最新请求才是调用者真正要的」；FIFO 会把整条队列的上传时间串进一次会话。已激活场景不受影响，替换只发生在待上传槽内。
- **错误传播**：`Failed{message}` 由主线程 `logError("Async load failed: …")` 后**保持当前场景不变、进程不退出**；只有首个场景失败才沿用 M1 起的退出码 1 语义。worker 内抛出的异常也被收为失败（`mr_loader` 有专门用例）。
- **分块上传**：`PendingScene` 按 `Vertices → Indices → MorphDeltas → Images → Done` 五个相位推进，每相位带自己的游标（图片还要按 sRGB/线性两个通道分别流式，`collectImageUsage` 决定某通道是否存在，双槽图片就是两条 mip 链）。作业粒度是「一个 buffer 的一段连续区间」或「一张纹理的若干 mip 级」；区间长度按元素大小向上对齐到 16 B，预算不足一个元素时也发一个，保证任何预算下都能推进。`gpu::Device` 为这条路新增了 `createBuffer`（空缓冲）、`uploadBufferRange`、`createTextureWithMipLevels` + `uploadTextureMipLevels(firstMip, count)`、非阻塞的 `uploadComplete` 与 `releaseUpload`，`PendingUpload{fence, transferBuffer}` 成对携带 staging。旧路径（每资源一次 wait）在 `--no-async-load` 下原样保留。
- **两个预算，缺一不可**：`--load-budget <KiB>`（默认 8192）限制一帧提交的 **GPU 字节**，`--load-slice <MS>`（默认 4）限制一帧花在与上传相关的 **CPU 墙钟**（实现为 `cpuDeadlineNs`）。实测证明只有字节预算不够：默认 8 MiB 下加载帧仍 mean 14.87 / p95 110.94 / max 214.88 ms，探针显示瓶颈帧 100 % 是 CPU mip 过滤——过滤不产生 GPU 字节，字节预算表达不了它。加上时间片后为 mean 5.6 / p95 9.1 / max ≤29.5 ms（量化见 §10.5）。
- **对冻结设计的修订**：设计原写「单个 mip 级不跨帧切开」。实现保留 **level 0 拷贝的原子性**（2048² 就是 16 MiB，≈9–15 ms，是本项承认的最大单块），但把 1..N 级的**过滤按 32 行一条带切开**（`kFilterBandRows`，约 1.6 ms/带）。这不会改变任何像素：每个输出纹素只读同级 4 个纹素，行带之间没有依赖，因此分带与整级过滤逐位相同。配套把 sRGB 解码折成 256 项 LUT（`srgbByteToLinear`，由既有 `srgbToLinear` 生成，输入只有 256 个字节值），过滤结果与同步路径一致而每输出纹素少三次 `pow`。`downsampleMip` 保留为「整级」薄包装，同步路径与 `buildMipChain` 行为不变。
- **提交不等待**：分块作业只 `SubmitGPUCommandBufferAndAcquireFence`、不 wait。D3D12 的队列次序保证后续 draw 读到已提交的数据，正确性不需要等待；fence 只用来判定 transfer buffer 何时可回收，`{fence, transferBuffer}` 对存在槽里逐帧用 `SDL_QueryGPUFence` 压缩回收，激活/丢弃时兜底 `releaseUpload`。
- **换入（swap）**：某帧发现槽 `Done` 就在一帧内激活——等自有 fence（`waitForAllFences`，实测该等待恒 0.00 ms，因为分帧上传期间每帧都已回收）→ 旧图片纹理进 `RetiredTargets` 队列、旧 buffer/材质绑定 reset → `scene_` 与其派生 CPU 状态（逐图元调色板区间、morph 块区间与基址、调色板矩阵数、绕序符号、灯光/动画选择、场景 AABB）整体换入 → 按新变体集合补齐管线（管线跨槽复用，不随槽销毁）→ 重建 samplers/材质绑定/实例、调色板与 morph 缓冲 → 逐帧刷新权重与调色板。相机只在**用户尚未操作过**时重新取景，reload 同一个模型不会把视角抢回去。四行常开日志：`Scene swap`、`Upload window`、`Swap split`、`CPU copies released`。
- **延迟销毁**：纹理可能仍被在飞的 2 帧采样，所以回收条件与 resize 目标一致——所有在飞槽的 fence 都已过期；buffer 的销毁点在 `waitForAllFences` 之后，本身已安全，故不再排队。替换路径**从不调用 `SDL_WaitForGPUIdle`**（那正是本项要消掉的停顿）。Debug `--gpu-debug` 连续替换后「等待中的销毁组」实测恒为 0。
- **CPU 副本释放**：激活后 `releaseSceneCpuCopies()` 用 swap-with-empty 真正归还 `vertices`/`indices`/`images[i].rgba`/`morphs[i].deltas` 的容量（`clear()` 不缩容），打印释放的 MiB（`load_stress.glb` 实测 79.31 MiB）；运行期仍需读的 `primitives`/`materials`/`nodes`/`skins`/`animations`/`lights`/morph 元数据/包围盒全部保留。这兑现了 §6.3 与 §10.4 挂着的两条承诺。
- **空场景帧**：首个槽就绪前 `renderContent` 跳过阴影/scene/OIT，只画天空 + tonemap 并正常 present，不绑定空的顶点/索引句柄。`--frames` 与 `--benchmark` 只计「场景已就绪」的帧，sky-only 帧单独统计为 `Benchmark loading frames`，所以既有截图流程与像素基线语义不变；`--load-during` 与 `--screenshot` 互斥（截图路径只渲染一帧），warning 并忽略。
- **CLI**：`--no-async-load` 回到同步阻塞路径（A/B、回归与退路）；`--load-budget KiB`（64–100000）；`--load-slice MS`（1–500）；`--load-during <frame=path>`（可重复）在第 N 帧入队一次运行期加载，用于脚本化测量；F3 异步重载当前模型。日志链为 `Async load queued` → `Async decode ready` → 逐帧 `Upload frame N: X MiB in Y ms` → `Scene swap`/`Upload window`/`Swap split`/`CPU copies released`。
- **验收**：23 个用例的异步与 `--no-async-load` 截图**逐字节一致**，六份冻结 720p 基线与 M3-01/02/03 夹具不变，既有 DXIL 全部不变（本项零着色器改动）。八个资产的「GPU upload」字节数在两条路径下报数完全相同，且多次替换后不漂移。`load_stress.glb` 的解码 250–450 ms、上传 145.98 MiB / 97 作业：分帧后单帧最大 29.5 ms，去掉预算的对照为 318–359 ms。Debug `--gpu-debug` 六套替换脚本 0 验证错误、退出码符合预期。数字见 §10.5 与清单 M3-04 快照。

坑点：字节的「分配」与「提交」是两件事——在 `beginPendingUpload` 里按 buffer 尺寸计一次、又在逐块拷贝里按字节计一次，会让异步路径比同步多报整整一份几何（实测 23.31 MiB）；只有拷贝侧计数才与设备占用一致，也才能与同步路径对齐。`--load-budget` 无法约束 CPU 过滤，必须另有时间片。带预算切片时，「比预算还大的一整级」只能安排在**当帧还没提交过任何东西**的帧里，否则单帧字节会突破预算（早期实现把 16 MiB 的 level 0 塞进已提交 6 MiB 的帧，最重帧 23.31 MiB；改为按 `frameDidWork` 排斥后回到 16.00 MiB）。纹理句柄必须在所有在飞 fence 过期后才销毁，否则验证层会报使用已释放资源。

### 5.19 GPU mip 生成（M3-05，已实现）

- **模块与默认值**：`render::MipGenerator`（`src/render/mip.{h,cpp}`）在设备创建后、加载场景前初始化，持有 1 条 `mip_filter` compute 管线（sRGB 与线性共用，靠 32 B `MipFilterParams` 里的 `linearTarget` 区分末位量化）、2 条 `mip_copy` 渲染管线（目标格式 `R8G8B8A8_UNORM_SRGB` / `R8G8B8A8_UNORM` 各一条）与一张临时 sampler。默认 `gpuMip = true`；`--no-gpu-mip` 让 `initializeMipGenerator` 直接跳过，图片走 M3-04 的 CPU 链，用于逐字节参照与故障退路。天空、IBL、默认 1×1 纹理不走这条路径。
- **每级命令结构**：对 L=1..N-1，compute pass 以最终纹理 level L-1 为 SRV（整条链可见，sRGB 由硬件解码）、scratch 为 UAV，`numthreads(8,8,1)` 覆盖 `max(1,w/2) × max(1,h/2)`，2×2 盒式平均并按 `min(2x, w-1)` 钳制源坐标；随即一个拷贝 pass 把 scratch 的 `(0,0,dw,dh)` 写进目标 mip。level 0 的 transfer 拷贝命令缓冲先提交，生成命令缓冲随后提交到同一队列，因此 compute 读 level 0 不需要 CPU 等待；一个视图一条命令缓冲、一个 fence 覆盖全部 level。scratch 尺寸是 `max(1,w/2) × max(1,h/2)`，sRGB 视图 `RGBA16F`（避免 8 位线性平均带纹）、线性视图 `RGBA8`，整条链复用同一张。
- **为什么不是 blit**：SDL 3.4.14 的 `SDL_BlitGPUTexture` 在目标 mip 某一维为 1 时静默不写——`D3D12_BeginRenderPass` 与 Vulkan 后端都用原始移位 `texture.width/height >> mip_level` 算默认 scissor，`1 >> 8` 变 0 即空 scissor，而 blit 只设置 viewport。`mip_copy` 的拷贝 pass 自己设置 `SDL_SetGPUViewport` 与 `SDL_SetGPUScissor(0,0,dw,dh)`，全屏三角形由 `SV_VertexID` 生成、`position.y` 取反以匹配 SDL 的 +Y 向上 NDC，片元用 `Texture2D.Load(int3(pixel.xy, 0))` 逐 texel 取值（NEAREST 语义，无滤波误差）。RTV 写 sRGB 目标时由硬件编码，与 CPU 的 LUT 路径在探针阈值内一致。该 workaround 不依赖后端分支，Vulkan 同样安全。
- **线性目标的舍入**：D3D12 的 UNORM store 对恰好 0.5 的平局取偶数，而 CPU 的 `floor(v*255+0.5)` 取上。1024×1 的锯齿用例在整链上放大成 mean 0.3748、max 1，因此线性视图在 compute 里先按 CPU 规则量化成 `floor(v*255+0.5)/255`，之后 UNORM store 就是精确的；sRGB 视图不做这一步（RTV 的编码与 CPU LUT 的差异由 ±2 阈值吸收）。
- **同步与异步**：`--no-async-load` 的 `createGpuImageTexture` 建整链纹理 → 上传 level 0 → 生成 → 等两者 fence → 释放 staging，每个视图仍阻塞完成；异步路径的图像作业变成「整条链」原子作业：提交 level 0 后立即记录并提交生成命令缓冲，`PendingUpload` 新增 `retained` 持住 scratch 直到同一 fence 过期。`--load-budget` 按**整链字节**记账（`load_stress` 的 2048² 视图是 21.33 MiB，超过 8 MiB 预算时沿用「本帧只发这一个作业」规则），`--load-slice` 在每个视图后检查一次。两条路径共用同一生成器，23 个用例截图逐字节一致。
- **失败回退**：计算管线/sampler/scratch 任一创建失败时，该视图 `logWarn` 并退回 `buildMipChain` 全链上传（此时 CPU 副本还在）；生成阶段失败会先等 level 0 的拷贝完成再替换纹理。初始化失败按既有语义让场景加载失败。
- **统计**：`uploadedBytes_`/`sceneBytes_` 仍是整链驻留字节（`load_stress` = 145.98 MiB），`Upload frame N: X MiB ... | staged Z MiB` 的 X 含 GPU 生成、Z 只含暂存；换入打印 `GPU mips: V view(s), L level(s), G MiB generated from S MiB staged in J job(s)`（本资产 8 视图 / 85 级 / 30.67 / 92.00 MiB / 8 作业）。scratch 不计入 `sceneBytes_`，随 fence 释放。性能与验收数字见 §10.6、§12 第 27 条。

### 5.20 KTX2/BasisU 与压缩纹理（M3-06，已实现）

- **读入与分流**：`asset::ktx2`（`src/asset/ktx2.{h,cpp}`）用 libktx 从内存创建 `ktxTexture2`（`KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT`），只接受 2D、单层、非立方图、非数组。判定 KTX2 的条件是 12 字节魔数、`mimeType == "image/ktx2"` 或 URI 以 `.ktx2` 结尾，因此损坏的 KTX2 也会进入 KTX2 路径而不是被 stb 误判，随后按核心图片回退。解码在 `decodeImageCallback`（worker 线程）内完成，结果按图片索引放进 `ImageDecodeContext`；PNG/JPEG 仍走 stb。
- **格式与转码**：`NeedsTranscoding()` 的 BasisU（UASTC/ETC1S）用 `ktxTexture2_TranscodeBasis(KTX_TTF_BC7_RGBA, 0)` 转 BC7；原生 `VK_FORMAT_BC7_*_BLOCK` 直接取块；原生 `VK_FORMAT_R8G8B8A8_{UNORM,SRGB}` 只取 level 0 填 `rgba`。其它原生格式（BC1/BC3/BC5/ASTC/ETC2 等）报出格式名并失败，不做隐式降级。BasisU 转码后的级数不足 `floor(log2(max(w,h)))+1` 时，改转 `KTX_TTF_RGBA32` 只取 level 0 并 warning，交给 M3-05 的链重新生成；`--no-ktx2` 对所有可转码 KTX2 走这条 RGBA32 退路。原生 BC7 在 `--no-ktx2` 下没有解码器，缺级原生 BC7 也无法重过滤，两者都明确报错。
- **数据模型**：`asset::ImageData` 增加 `format`（`Rgba8`/`Bc7`）、完整 `mips` 与 `valid()`/`byteSize()`。BC7 的 `rgba` 为空、`mips` 保存 `ceil(w/4)·ceil(h/4)·16` 的块；RGBA8 仍只填 `rgba`。颜色空间不取自 KTX2 的标记，而由材质槽位决定：baseColor/emissive 建 sRGB 视图，normal/MR/AO 建线性视图；同一张 KTX2 同时被两类槽位引用时，两份视图各上传一份 BC7 块（SDL 3.4.14 没有 texture view API），但仍只有 RGBA8 单份的一半。
- **glTF 源选择**：`KHR_texture_basisu` 进入支持列表；`textureRefFromInfo` 优先取扩展的 `source`，该图片不可用（损坏、不支持格式或原生 BC7 遇 `--no-ktx2`）时回退核心 `texture.source` 并 warning，两者都不可用才报错。`extensionsRequired` 含 `KHR_texture_basisu` 但文件里没有可用源时仍按 required 语义失败。日志 `KTX2: N image(s) | B MiB BC7 | R MiB RGBA8 equivalent | T ms transcode` 汇总本次加载的实际转码量。
- **GPU 上传**：BC7 使用 `SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB` / `SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM`，usage 只有 `SAMPLER`，级数完全来自容器，不走 `mip_filter`、也不走 CPU 过滤。`gpu::Device::TextureMipData` 增加 `byteSize`（0 表示旧的 `w·h·4`），`uploadTextureMipLevels` 用它计算拷贝字节与偏移，`pixels_per_row` 仍传 texel 宽度（SDL 按块宽自行换算行距）。同步路径一次上传整链；异步路径每个 mip 级是一个作业、按压缩字节扣 `--load-budget`，`--load-slice` 在每级之后检查。
- **回退与开关**：`--no-ktx2`（默认关）强制可转码 KTX2 转 RGBA8，仍优先使用 `KHR_texture_basisu` 的源，然后走 M3-05 的生成链；用于画质 A/B、排障与不支持 BC7 的环境。缺级、坏容器、不支持格式与核心回退都只影响该图片对应的纹理，不使整个资产失败（首场景失败时仍按既有语义退出码 1）。天空/IBL/默认 1×1 纹理不走 KTX2 路径。
- **统计与成本**：`uploadedBytes_`/`sceneBytes_` 按压缩后的实际驻留字节计（BC7 双视图按两份计），`Scene swap: ... | N upload job(s), X MiB on the device` 与 `Upload window` 直接反映压缩链的作业数与窗口。KTX2 夹具 5 张图换入 30 个作业 / 0.71 MiB 驻留，`--no-ktx2` 12 个作业 / 0.75 MiB；Release 截图会话的 swap 为 1.71–2.67 ms（Debug 稳定性/替换脚本 1.33–3.62 ms）。首次 libktx/BasisU 转码有一次初始化成本：Release 25.1–37.0 ms、Debug 107–131 ms，同进程第二次降到 0.91 ms（Debug 2.0–3.4 ms），之后每个夹具的 5 张图约 1–3 ms。没有新增着色器入口。
- **验收**：KTX2 与同像素 PNG 孪生场景逐字节一致、异步与 `--no-async-load` 逐字节一致；KTX2 与 `--no-ktx2` 的量化差异最大 51 / mean 0.0056 / 5191 px（0.563%）；六份 720p 基线与 28 入口/56 产物不变；Debug `--gpu-debug` 九套件 0 验证错误。性能与逐值见 §10.7、§12 第 28 条。

### 5.21 Draco 几何压缩（M3-07，已实现）

- **解码模块**：`asset::decodeDracoMesh`（`src/asset/draco.{h,cpp}`）从 `bufferView` 内存调用 `draco::Decoder::DecodeMeshFromBuffer`，只接受三角形网格；按扩展 `attributes` 的 uniqueId 找到 Draco 属性，用 `PointAttribute::ConvertValue<T>` 写成 accessor 声明的 `componentType`（BYTE/UNSIGNED_BYTE/SHORT/UNSIGNED_SHORT/UNSIGNED_INT/FLOAT），索引统一转 uint32；校验点数/面数、属性组件数、索引越界与 `kMaxVertices`/`kMaxIndices` 上限。不启用 Draco 编码器、point cloud 或 JS glue。
- **导入注入**：`KHR_draco_mesh_compression` 进入支持列表。`prepareDracoPrimitive` 在遍历节点时按 mesh/primitive 惰性解码一次：先验证扩展对象、`bufferView` 范围、每个属性 accessor 的组件布局、非 sparse、索引为无符号标量且非 normalized、primitive 为 TRIANGLES、必须带 indices、不得带 morph targets；解出的顶点属性与索引追加为合成 `model.buffers`/`bufferViews`，再改写 accessor 的 `bufferView`/`byteOffset`/`count`，后续 `AccessorDecoder` 与渲染路径完全不变。未被扩展映射覆盖的属性仍按普通未压缩 accessor 读取；同 mesh 多节点只解一次。
- **索引与顺序**：Draco 解码会重排 point/face 顺序并循环旋转三角形角点，因此解码后的索引流与未压缩孪生不逐元素相等；无损编码下属性值逐位精确，三角形集合（按角点规范化后排序）完全一致，渲染结果逐字节相同。测试以此几何等价为判据，不比较原始索引数组。
- **错误语义**：坏位流、bufferView/uniqueId 越界、accessor 计数或组件数不匹配、缺 indices、非三角形、Draco+morph 均使整份加载失败，错误带 `mesh[i] primitive[j]` 与原因，绝不把压缩字节当几何。`--no-draco`（默认 `draco = true`）遇到任何使用该扩展的 primitive 直接失败，提示去掉开关或导出未压缩几何；扩展在 `extensionsRequired` 中按支持处理。
- **统计**：换入日志 `Draco: N primitive(s) | C KiB compressed -> D KiB decoded | T ms decode`；压缩字节按唯一 bufferView 计一次（共享 mesh 不重复计），解出的几何字节进入既有 `uploadedBytes_`/`sceneBytes_`，位流本身不常驻。`Scene::dracoPrimitives` 只统计实际解码的 primitive 数，共享 mesh 的额外节点按 draw 计。
- **成本**：`draco_showcase.glb`（612,100 B）解出 18,749 顶点 / 110,634 索引 / 4 primitive，压缩 595.24 KiB → 801.99 KiB，Release 解码 13.52 ms、整场景导入 31.34 ms（未压缩孪生 824,408 B / 导入 9.30 ms）；Debug 验证层下解码 346–583 ms。稳态渲染与未压缩孪生无可测差异（1080p 4× 1.94 vs 2.02 ms，会话噪声内）。详见 §10.8、§12 第 29 条。

### 5.22 后处理：Bloom、FXAA 与运行期曝光（M3-08，已实现）

- **链路与顺序**：`renderContent → bloom 金字塔 → tonemap（曝光 → bloom 合成 → ACES → sRGB 编码）→ FXAA → 交换链/截图`。Bloom 在 tonemap 之前、作用于线性 HDR；FXAA 在 tonemap 之后、作用于 sRGB 编码后的 LDR。两个开关互不依赖，且 `--no-bloom --no-fxaa` 必须逐字节等于 M3-07：bloom 关闭时 tonemap 的 `bloomEnabled = 0` 走与旧实现逐位相同的分支，FXAA 关闭时 tonemap 直接写最终目标、不分配 LDR 离屏。`--shadow-map-debug` 绕过整条后处理（调试视图既不做 bloom 也不做 FXAA）。
- **Bloom 金字塔**：固定 `kBloomLevelCount = 6` 级 `RGBA16F`、每帧槽一份，`bloom::levelSize(size, level) = max(1, size >> (1 + level))`（level 0 即半分辨率，其后逐级减半）。三步：`bloom_prefilter`（半分辨率，4 个 ±0.5 **源** texel 的 box tap，因此 `texelSize` 传 1/1× 源尺寸、四个 tap 正好合成精确 2×2 box；软膝阈值作用于曝光之后的显示参考值，`thresholdKnee.z` 携带曝光）→ 5 次 `bloom_downsample`（13 tap：9 个外圈 @2 texel + 4 个内圈对角 @1 texel 权重 ×2，`(outerAvg + 2·innerAvg)/3`）→ 5 次 `bloom_upsample`（9 tap tent：中心 4/边 2/角 1，管线带 `ONE/ONE` 加性混合**原地**写回 `bloom[i-1]`），最终 `bloom[0]` 即合成源。全链无 jitter、无时间累积、无反馈，截图确定性可复现。三级共用 `BloomPSUniforms`（32 B：`thresholdKnee`、`texelSize`）。
- **阈值与合成**：阈值作用于 `hdr * exposure`，以「屏幕上的白」为单位，因而与 `--exposure`/`--light-scale` 无关；亮度 `L = dot(c, (0.2126, 0.7152, 0.0722))`，软膝二次 ramp（`knee = kBloomKneeScale 0.6 × threshold`）。合并不新增全屏 pass，折进 tonemap：`ACES((hdr + bloomIntensity · bloom) · exposure)`，`TonemapPSUniforms` 扩为 32 B（新增 `bloomEnabled`/`bloomIntensity`），片元采样槽 `t3/s3`。bloom 关闭时 `t3` 绑 1×1 `RGBA16F` 占位（与 OIT 占位同套路：绑定合法即可，内容永不读取，因此不上传——`createTextureWithPixels` 按 4 B/px 计算大小，会少填 16F 的一半）。
- **OIT 一致性与透明**：把 tonemap 里内联的 OIT resolve 抽成 `shaders/include/oit_resolve.slang` 的纯函数，`tonemap.slang` 与 `bloom_prefilter.slang` 共用，prefilter 的四个 tap 各自 resolve；因此透明几何在 bloom 里与在 tonemap 里看到的是同一张合成画面，`--no-bloom` 时是 no-op，M2-06 的单层/多层代数性质与像素结果不变。
- **FXAA**：自写紧凑 FXAA（`shaders/fxaa.slang`，16 B uniform：`rcpFrame`、`targetSrgb`），3×3 亮度邻域 + 方向性 4-tap 平均并按亮度回退到 2-tap，固定一档。亮度取 sRGB 编码值上的 `dot(rgb, (0.299, 0.587, 0.114))`；边缘阈值 1/6、最小 1/12、方向缩减 `max(corners·1/32, 1/128)`、跨度上限 8 texel。输入是 tonemap 写出的 LDR 离屏目标（`kScreenshotFormat = R8G8B8A8_UNORM`，仅 FXAA 开启时分配，`COLOR_TARGET | SAMPLER`），输出交换链/截图目标；目标为 sRGB 格式时片元先 `srgbToLinear` 再写，与 tonemap 的约定一致。本机交换链与截图目标都是 UNORM，所以永远是「tonemap 手动编码、FXAA 直传」。FXAA 开启时屏幕与截图必须经过同一个离屏目标，两者共用一条着色器链。
- **CPU 参考与常量**：`src/render/post.h` 集中 `kBloomLevelCount`/`kBloomKneeScale`/FXAA 三阈值与 `bloom::levelSize/kneeFor/contribution`、`fxaa::luma/direction/belowThreshold`，`mr_render` 逐值钉住，使 `shaders/*.slang` 与本头不会漂移超过表达式形状（沿用 `render/oit.h` 的做法）。
- **开关、CLI 与统计**：`--no-bloom`、`--no-fxaa`（两者默认开）、`--bloom-threshold V`（默认 1.0，0–100）、`--bloom-intensity V`（默认 0.10，0–10）；knee 系数、级数与采样模式是编译期常量。启动日志一行汇总 `Post: bloom on/off | threshold | intensity | 6 half-res pyramid levels | FXAA on/off | exposure`。`--exposure`（默认 1.1，0.01–100）语义不变且现在同时决定 bloom 阈值输入，新增运行期 `[`/`]` 键按 ÷/×1.1 调整并打日志；后处理开关本身启动时固定，运行期不切换。
- **着色器与产物**：新增 8 个入口（`bloom_prefilter`、`bloom_downsample`、`bloom_upsample`、`fxaa` 各含 VSMain/PSMain，每入口一份独立文件因为产物名不携带 entry 名）/16 份产物，总入口 28→36、产物 56→72（构建目录另有 2 对从未加载的 `ibl_env.*` 残留产物，共 76）。既有 56 份中只有 `tonemap.frag` 的 DXIL/SPIR-V 变化（`8fd0af39…`→`bec61257…`、`90b4566d…`→`341be974…`），其余 54 份与 `out/shader-baseline-m3-05` 逐字节一致；快照见 `out/m3-08-shader-md5.txt`。管线日志新增 `3 bloom, 2 fxaa`。
- **显存**：每帧槽 bloom 金字塔 + LDR 目标，720p 2.34 + 3.52 = 5.87 MiB、1080p 5.27 + 7.91 = 13.18 MiB，2 帧在飞翻倍（720p 11.7 / 1080p 26.4 MiB）；只在实际开启时分配，走 `ensureTargets` 创建/重建与 `retireTargets` 延迟销毁队列。
- **成本与验收**：1080p 4× 同会话四路 A/B（关 / 仅 bloom / 仅 FXAA / 全开 ×3 次，480 帧）GPU 提交跨度中位数 0.67–1.34 / 1.12–1.43 / 0.87–1.41 / 1.63–1.74 ms，墙钟均值 2.66–3.23 ms，12 次运行全部低于 4.0 ms 预算；draws 12 → 23 / 13 / 24（bloom +11、FXAA +1）。像素：`--no-bloom --no-fxaa` 与六份冻结 720p 基线及 23 用例矩阵的 M3-07 状态**逐字节一致**；后处理开启时 23 用例异步与 `--no-async-load` 逐字节一致、4 例重复截图逐字节一致；隔离差异 bloom（pbr max 107 / mean 0.4045 / 27.6%）与 FXAA（pbr max 143 / 3.16% 像素参与，但 71,867 通道 >2，集中在边缘）符合设计预期。Debug `--gpu-debug` 七套件 + 7 次替换 + 窗口脚本 0 验证错误、等待销毁组恒为 0。详见 §10.9、§12 第 30 条。

### 5.23 多级 LOD 与剔除增强（M3-09，已实现）

设计决策表见清单「M3-09 LOD/剔除增强设计」；本节记录落地的机制与代码位置，验收数字见 §10.10，与冻结设计的偏差登记在 §12 第 31 条。

- **资产约定**：LOD 用厂商扩展 `MSFT_lod` 的 **node 级**用法表达，不自造字段。挂在最高级别节点上的 `extensions.MSFT_lod.ids` 按质量递减给出后续级别的节点下标（携带者本身即 LOD0）；屏幕覆盖阈值取自同一节点的 `extras.MSFT_screencoverage`——长度等于级别数的数组，第 i 项是第 i 级的**下界**，`[0.5, 0.2, 0.01]` 即 LOD0 用于 1.0–0.5、LOD1 用于 0.5–0.2、LOD2 用于 0.2–0.01、**低于 0.01 不绘制**。缺失时用内置默认 `asset::kLodDefaultCoverage = {0.5, 0.2, 0.01, 0.0}`（按级别数取前 N 项，超过 4 级重复末项，`gltf.cpp:3198–3204`）——3 级链因此是 `{0.5, 0.2, 0.01}`，末端下界 0.01 而非 0.0。厂商文档正文与规范示例的键名大小写不一致，故 `extras` 查找不区分大小写（复用 `gltf.cpp` 的 `asciiLower`）。`MSFT_lod` 进入 `supportedRequiredExtension` 白名单（`gltf.cpp:1320`）；**材质级** LOD 不实现，检测到只 warning 一次（`gltf.cpp:3290`）。级别上限 `asset::kLodMaxLevels = 4`（`src/render/lod.h` 以 `lod::kMaxLevels` 别名复用），声明更多时只取前 4 级并把阈值数组同步截断（`planLodChain`，`gltf.cpp:3251–3260`），warning 一次，日志与统计都按截断后的级数计。链上任一级带 `skin >= 0` 或 morph 时整链作废，成员节点上的 punctual 灯忽略并 warning（`gltf.cpp:3163`）。
- **导入与校验**：链解析插在场景遍历之后、`finalizeSkinning` 之前（`loadLodChains` 调用于 `gltf.cpp:4198`，`finalizeSkinning` 定义在 `:3405`）。合格条件：ids 在范围内、目标节点当前不可达（`nodeState == 0`）、目标自身不是链根、不已属于其它链、`extras` 阈值长度等于级数且逐项为 `[0, 1]` 内的有限数、链内无重复杂数。**任一不合格整链作废并 warning，资产仍算加载成功且只画 LOD0**；`lod_invalid.glb` 一个夹具就命中 8 种各命名原因——`Ids out of range`、`Level already reachable`、`Target is a chain root`、`Repeated id`、`Coverage too short`、`Coverage not a number`、`Coverage out of range`、`Level is skinned`，另有一条 6 级链被截到 4 级仍存活（结果 `2 chain(s), 7 level(s) | 7 primitive(s) tagged | 8 chain(s) voided`）。CPU 单测用的孪生夹具 `lod_invalid.gltf` 覆盖得更全：11 条声明的链里 **10 条作废**（上面 8 种原因，外加 `Target morphs` 与第二条 `Level already reachable`——一条链的级别被前一条链占用），存活 `1 chain(s), 2 level(s) | 2 primitive(s) tagged`，`morph` 与 `skin` 两类禁制因此在单测里各自有断言。`collectLodMemberSubtree`（`:3117`）递归收下成员子树、`readLodCoverage`（`:3179`）读阈值、`planLodChain`（`:3237`）定级；合格后为成员读局部变换、置 `inScene = true`、`parent = 链根`并追加到 `nodeOrder` 末尾，于是 `evaluateAnimationPose` 的父先子后遍历天然给出成员每帧世界矩阵；几何完全复用 `appendPrimitive`/`GeometryCache`，成员子树的 primitive 打 `lod = 链号`、`lodLevel = 级号`（沿子树继承，嵌套链根覆盖继承），运行期按标签过滤而不是按索引区间；每级只记 `LodLevel{coverage, primitives, triangles}`（`src/asset/gltf.h:197`）供统计与「若全用 LOD0 会付出多少三角形」的对照，链本身是 `LodChain{root, levels}`。导入摘要一行 `MSFT_lod: N chain(s), M level(s) | P primitive(s) tagged | V chain(s) voided`（`:3397`）。
- **误差度量**：每链一个包围球，由**级别 0** 各 primitive 的当前世界 AABB 求并（`lod::sphereFromBounds`，`center = (min+max)/2`、`radius = 0.5·length(max-min)`，因此半径取到盒角、恒含几何），节点动画下每帧刷新：`Renderer::initializeLod`（`renderer.cpp:989`）在换入时建表，`Renderer::updateLodChoices`（`:1021`）每帧重算球心/半径并选级。屏幕覆盖取**投影半径比例**：`coverage = radius / (distance · tan(fovY/2))`，`distance = sqrt(dot(p-cam, p-cam))`，`fovY = 60°` 取自 `camera.h:20` 的 `kCameraFovYDegrees`（`camera.cpp:18` 的自动取景角同源，故取景与选级用同一个半角）（`lod::tanHalfFovY`）；`distance` 退化时返回 `FLT_MAX`，即相机进到链球内部必取最高级。选角度比例而非像素数，因此与分辨率无关，720p/1080p 的同一相机给出同一级别（`out/m3-09-verify.sh` 的 16:9 分辨率不变项），像素回归矩阵不会因窗口尺寸改变选择结果；4:3 下 tan 半角变化会移动边界，实测分布不同、作为记录项。CPU 与 GPU 按同一书写顺序求值，都用 `sqrt`，**禁用 `rsqrt`/`length()`**（近似倒数根号会翻转阈值附近的判定）。
- **选择规则**：纯函数 `lod::selectLevel`（`src/render/lod.h:76`）——`level = 第一个满足 coverage >= threshold[i] 的 i`，用 `>=` 所以恰好压在边界上的覆盖率留在精的一级；无匹配返回 `-1`，整链不绘制。**不做时间迟滞**：任何依赖上一帧选择的方案都会让单帧 `--screenshot` 与长运行分叉，破坏逐字节判定纪律；popping 作为已知限制登记。`--lod-max-level N` 不是「裁掉高级别后再补一个下界」，而是把候选区间截成 `min(levelCount, N+1)` 个（`lod.h:85`），因此**丢弃下界自动变成第 N 级的阈值**——`--lod-max-level 0` 仍会在远处丢链，这一点专门用来把「级别选择」与「末端丢弃」两个效果拆开验证。CLI 只接受 0–3，越界值（如 9）直接报错退出而不是静默钳制（`main.cpp:348`）。不提供 `--lod-scale` 一类的阈值缩放旋钮，距离用既有 `--camera-zoom` 驱动。
- **与既有机制的关系**：`buildDrawList` 里唯一的入口条件是 `primitive.lod >= 0`（`renderer.cpp:6067`），未打标的图元一个分支都不多走，故无链场景与 `--no-lod` 必须**逐字节一致**；为此不引入「投影小于 1 像素就剔除」这类作用于全部 primitive 的启发式，覆盖率下界只作用于链自带的阈值。视锥测试仍按逐 primitive AABB，不做按链合并。顺序是刻意的：先按同一选中级别决定阴影投射者（`:6071`，在相机视锥测试**之前**），再做相机视锥测试、最后才统计 LOD 丢弃（`:6078–6090`），所以**LOD 丢弃计数只包含相机视锥接受的那些**；探针按同一顺序镜像（`cull.slang:144–172`），冻结校验式即 `各级绘制数 + lod culled + 视锥剔除 == 打标图元数`。透明链成员排序语义、`--no-oit` 顺序与 OIT 无序累加均不受影响；`InstanceKey` 含 `firstIndex/indexCount`，不同级别天然不跨级合批，而选择以链根为单位，所以重复节点选中同级别时 M2-05 的批次布局不变。远处轮廓阴影随级别变粗、整链被丢时该链不再投影，都是已知限制。LOD 让 `transparentBatches_` 可能整帧为空，因而暴露出合成路径的一处陈旧：tonemap/bloom 的 OIT resolve 原本只看缓冲存在，会合成**别的机位**留下的累加图，现改为 `Renderer::oitComposited(frame)`（`:6403`，调用点 `:6659/:6716/:6744`）同时要求本帧 `renderOitPass` 真的跑过；`resolveOitAccum(0,0,bg) == bg` 恒成立，所以这道门对既有 23 用例矩阵逐字节中性。同一形状的「本帧为空就跳过、沿用上一帧结果」在 `renderShadowPass`（`:6541`）里仍然存在，但需要一条链的全部投射者同时被 LOD 丢掉才可能触发，当前任何门测位姿都到不了，作为潜在限制登记而不改。
- **GPU 剔除评估**：`shaders/cull.slang` 一个 compute 入口 `CSMain`（`[numthreads(64,1,1)]`，一 primitive 一线程，越界线程直接返回）。只读输入两个 storage buffer——`CullPrimitive{float4 boundsMin; float4 boundsMax; uint chain; uint level; uint flags; uint indexCount}`（48 B，`chain` 用「0 = 未打标，否则链号 + 1」避免有符号位域）与 `CullChain{float4 centerRadius; float4 coverage; uint levelCount; uint pad[3]}`（48 B）；uniform 240 B 传 **12 个平面**（0–5 相机视锥、6–11 光视锥，与 CPU 一样由 `Frustum::fromViewProjection` 生成后原样拷入）+ 相机位置 + tan 半角 + `maxLevel` + `lodEnabled` + `primitiveCount` + `shadowEnabled`，尾补 `pad[3]` 把 228 凑到声明的 240 B；三个结构以 `static_assert` 钉死 48/48/240 与逐字段偏移（`src/render/cull.h:63–82`），偏移一旦移动就是判定错误而不是编译失败。RW 输出头 **8 个 uint 里用 6 个**计数器（visible / frustumCulled / lodCulled / shadowVisible / trianglesDrawn / trianglesAtLod0，`InterlockedAdd`，余 2 个留空位），其后每 primitive 一个 uint 打包 `visible | shadow | chosenLevel(3 bit，0 = 未打标、1–4 = 选中级别 + 1、7 = 整链被丢) | reason(3 bit，0 绘制 / 1 视锥 / 2 级别不符 / 3 低于末端下界)`。链球由 CPU 每位姿上传（`cull.cpp:367–371`，取 `renderer.lodSpheres()`，与 CPU 端同源），GPU 独立做平面测试、覆盖率与级别选择——探针复核的是**判定本身**。评估结果不驱动绘制、运行期每帧不跑。绑定沿用 M3-05 compute 先例：RW 走 `SDL_BeginGPUComputePass` 的 storage buffer 绑定，只读走 `SDL_BindGPUComputeStorageBuffers`。判定顺序（阴影在相机视锥之前、LOD 丢弃只统计视锥接受者）与 CPU 完全同写，`cull.slang:144` 的注释明确写着「这是同一段序列，不是等价写法」。
- **探针位姿与判据**：`probePoses()`（`cull.cpp:275`）固定 20 个位姿——yaw {0, 90, 180, 270} × zoom {0.4, 1.0, 2.5, 6.0}（pitch 恒 −22°）加 4 个极端位姿 (33, 89, 0.1)、(200, −89, 10)、(−45, 0, 0.1)、(135, 45, 10)；每拍先 `camera().frame()` 复位再 `setOrbitView`，否则缩放会累积、位姿不再可复现，动画先 `seekAnimation(0)` 钉住。三方对照：GPU 计数器 vs `evaluateCpu` 的 CPU 参考用 `withinTolerance`（`cull.cpp:30`，相对 ±0.5 %，参考值 <200 时实际要求精确相等），**逐 primitive 打包字逐位精确比较**（`cull.cpp:394–399`，不容差），CPU 参考 vs 视图实际排队的绘制列表按同一容差比 6 项（visible/frustum/lod/shadow/两个三角数，`cull.cpp:410–420`，为此新增 `Renderer::lastShadowCasters()` 与 `buildProbeDrawList`）。任一不符则该位姿记失败，最终 `Cull probe: 20 pose(s) matched the CPU draw list` 或退出码非 0。
- **GPU 侧新增能力**：`Device::createComputePipeline` 在 `numReadwriteStorageTextures` 之后插入 `numReadwriteStorageBuffers` 形参（`gpu/device.h:79`），两个调用点都补值——`mip.cpp:265` 传 0，`cull.cpp:134` 传 1；新增阻塞的 `Device::downloadBufferRange`（`device.h:176`、`device.cpp:879`，照 `downloadTextureLevel` 的 DOWNLOAD transfer + fence + map + release，只用于探针，不进帧路径）。输入缓冲 `COMPUTE_STORAGE_READ`、输出 `COMPUTE_STORAGE_WRITE`；结果缓冲每拍以「8 个零字 + N 个零字」经 `createBufferWithData` 重建，`InterlockedAdd` 的目标因此不依赖 GPU clear（`cull.cpp:199–206`）；`cycle` 留 false，一次调用一个全新缓冲。`primitiveCount` 由宿主在 push uniform 前按当前缓冲长度覆写（`cull.cpp:236`），过期值不可能越界读。
- **CLI、统计与可视化**：`--no-lod`（默认开）、`--lod-max-level N`（0–3，默认 3，越界即 `logError` 退出）、`--cull-probe`、`--lod-debug`（`main.cpp:122–125`）；首次装载与每次换入都打（`logSceneSummary`，`renderer.cpp:740`，调用点 `:660` 与 `:4356`）`LOD: on | N chain(s), M level(s) | max level K[, thresholds from MSFT_lod extras]`，关闭时 `off (--no-lod)`。计数器 `lodChoiceLevels_[4]`（`lastLodPrimitives(level)`）、`lastLodCulledPrimitives_`、`lastTrianglesDrawn_`、`lastTrianglesAtLod0_`，链数取 `lodChainCount()`、级数取 `lodLevelCount()`，逐链选择读 `lodChoice(chain)`；`lastShadowCasters()` 为探针补。FPS 行追加 `" | lod a/b/c/d cull T | tris X of Y"`（`main.cpp:1002`）、Benchmark 行追加 `" | chains N | lod a/b/c/d | lod culled T | tris X of Y"`（`main.cpp:1064`），**两者都只在 `lodChainCount() != 0` 时**拼接，无链时行格式一字不改，既有脚本的 grep 不受影响。`--lod-debug` 复用 `overlay_line` 管线（不新增着色器、不改其 uniform），每帧按当前选择重建该级别实际几何的世界 AABB 并集线框（12 边 = 24 顶点、32 B/顶点；被丢弃的链退回级别 0 的并集并以暗红标出），L0 绿 / L1 黄 / L2 青 / L3 品红，颜色分量 >1.0 因为它们落在 tonemap 之前的 HDR 缓冲里；上限 512 框，即 512 × 24 × 32 B = **384 KiB/槽**（`createLodOverlayBuffers`，`renderer.cpp:5349`，只在 `--lod-debug` 且场景有链时分配，计入 `uploadedBytes_/sceneBytes_`）。缓冲走 `FrameResources::lodOverlayBuffer` + 配对 `lodOverlayTransfer`，遵守实例缓冲的「自己 fence 过了才重写」纪律——这是本项目第一份每帧重写的顶点缓冲。
- **判定与范围外**：`lod_showcase.glb --no-lod` 必须与剥掉 `MSFT_lod` 的 LOD0 孪生 `lod_showcase_lod0.glb` **逐字节一致**（链导入、成员抑制与绘制的最强无歧义判据）；`--cull-probe` 在固定 20 个确定性位姿上三方对照 GPU、CPU 参考与视图绘制列表，任一不符即退出码非 0。既有 72 份着色器产物必须逐字节不变（新增 `cull.compute` 一份入口 / 两份产物，36→37 入口、72→74 产物，构建目录连 4 份从未加载的 `ibl_env.*` 残留共 76→78 文件；`out/m3-08-shader-md5.txt` 的 76 项在 `out/m3-09-shader-md5.txt` 里 0 项变化，仅多出的两项就是 cull）。M3-08 的 23 用例像素矩阵在 LOD 默认开启后仍 23/23 **逐字节一致**（无链场景不进入新分支，`oitComposited` 门控也是像素中性的）。范围外：GPU 驱动渲染（indirect draw list，需重写合批与远到近排序且与 `--no-oit` 顺序语义冲突）、每帧 GPU 剔除与遮挡查询、材质级 LOD、meshlet/dither 过渡、LOD 运行期热切换与 UI、按路径键控的 LOD 资产注册表（后由 M1-08 以**整场景**粒度补做，不含逐级驻留，见 §5.27）、LOD × 蒙皮/变形、`EXT_meshopt_compression`/`KHR_mesh_quantization`、HUD 文字（M3-11）。

### 5.24 大场景基准、常驻显存账本与长稳（M3-10，已实现）

设计决策表见清单「M3-10 大场景基准设计」；本节记录落地的机制与代码位置，数字见 §10.11，资产普查与偏离见清单的「M3-10 资产侧实测普查与偏离」，与冻结设计的偏差登记在 §12 第 32 条。本项不新增渲染功能，代码增量只在统计、日志与基准采样侧。

- **规模资产**：`tools/generate_scale_assets.py` 复用 `generate_test_assets` 的 `GltfBuilder`/`box`/`ground_rect`/`add_lod_chain`，固定 seed、整数步长、不读外部文件，一次产出四个资产：`scale_block.glb`（1,202,284 B，主档）、`scale_block_lod0.glb`（剥掉 `MSFT_lod`/`extras` 的孪生）、`scale_block_small.glb`（868,164 B，低配档）与 `scale_block_small_lod0.glb`（854,576 B）。主档普查：4,208 节点、4,203 图元、13 材质、6 图、2 sampler、3,119 实例 + 3,023 阴影实例（合计 6,142）、LOD0 820,966 三角形（全级 917,990）、542 条链 × 3 级 = 1,626 级、上传 5.86 MiB；生成脚本重跑逐字节稳定（md5 已核）。孪生门延续 M3-09：`scale_block.glb --no-lod` 与 `scale_block_lod0.glb` 的截图与计数器都**逐字节/逐字段一致**。第三方场景协议：`assets/models/external/` 为放置目录（不参与生成与基线）；`out/m3-10-verify.sh`、`out/m3-10-regress.sh`、`out/m3-10-soak.sh` 以 `MODEL=`/`POSES=`/`SIZE=`（regress 另有 `EXE`/`OUT`/`BASE`）环境变量换模型、位姿数与分辨率，任何 `.glb` 都能用同一命令口径与同一预算表测量。
- **场景普查**：`Renderer::logSceneSummary`（`renderer.cpp:674`）在初始化（`:666`）与每次换入（`:4547`）打印一行 `Scene summary: nodes/primitives/materials/images/samplers/instances/shadow instances/triangles(LOD0)/chains/levels`，与逐帧 FPS 行分离。实例只数「静止时是实例」的图元（未打标 + 每条链的 LOD0 根，深层级别只存在于缓冲里）；阴影实例再排除 BLEND；`triangles(LOD0)` 是这些图元 `indexCount/3` 的和，与 `tris X of Y` 的 Y 同源，于是规模场景的「这场景有多大」不依赖某个机位。
- **常驻显存账本**：`Renderer::logResidentMemory`（`renderer.cpp:809`）只读汇总 12 类，在初始化（`:589`）、换入（`:788`）、`--benchmark` 尾部（`main.cpp:1424`）与心跳（`main.cpp:1142`）打印 `Resident GPU memory: X MiB (geometry …, index …, images+mips …, instances …, palette …, morph …, overlays …, shadow map …, sky …, IBL …, post …, targets xN …)`。口径：geometry/index 取上传字节；images+mips 按尺寸×级数，另计四张 1×1 默认图共 16 B；instances = `instanceCapacity × sizeof(SceneDrawVS) × 2`；palette = 调色板矩阵数×64 B×2；morph = state float4×2 + 常驻 deltas；overlays = 静态线框缓冲 + LOD overlay `512 × 24 × 32 B × 2`；shadow map = `size² × 4`；sky = `512² × 6 × 8 mip × 8 B = 16.00 MiB`；IBL = 32²×6 + 128²×6×8 mip 的 `RGBA16F` 加 256²×4 B，关闭时按 1×1 占位计；post = bloom 各级半分辨率 `×8 B×2` + LDR `×4 B×2`；targets = HDR/depth/OIT 目标按采样数与 2 帧在飞。交换链属于窗口、staging/transfer 属主机侧，均不计。只读汇总不改任何分配时机，因此对像素与帧时间天然中性。
- **多位姿遍历**：`--benchmark-poses N`（默认 1，`main.cpp:78/148/200`）。位姿来自纯函数 `render::benchmarkPoses(N)`（`camera.cpp:125`：yaw = `360°·i/N`，奇数位为街面 `pitch +27° / zoom 0.25`、偶数位为俯瞰 `pitch −32° / zoom 2.5`），单测 `testBenchmarkPoses`（`tests/test_render.cpp:105`）钉住序列、两族交替与 N=0/1/3 边界——基线只在纯函数下可复现。运行时每位姿先 `camera().frame()` 复位再 `setOrbitView`（同 M3-09 探针纪律，否则缩放会累积），各采 `frames/N` 帧、每档 warmup `min(120, max(1, perPoseFrames/5))`；逐位姿打印 `Benchmark pose i/N result`（CPU/record/GPU median+max/墙钟/draws/batches/instances/visible/culled/tris of LOD0），末尾汇总 GPU medians 的 median 与最差位姿、GPU max overall、墙钟 median/worst 与 FPS、街面（奇数位）cull 的 median/worst、tris drop 的 median/worst。`--camera-*` 与 `--benchmark-poses > 1` 同用时 warning 并忽略；`--benchmark-poses 1` 与旧单帧路径逐字节等价。
- **心跳与长稳**：`--heartbeat N`（`main.cpp:1123`）每 N 个已呈现帧打印 `Soak: frame … | wall … s (… FPS avg) | retired groups … | draws … | shadow draws … | batches … | instances … | shadow instances … | visible … | culled …`，随后打账本。`out/m3-10-soak.sh` 先以 4,000 帧标定帧率，再按 `SOAK_SECONDS`（默认 660）折算帧数（`SOAK_FRAMES` 可覆盖），Release 720p 4× `--novsync` 隐藏运行；每 15 s 用 `tasklist` 采一次进程 RSS，要求 ≥600 s、≥20 次心跳、每次 `retired groups 0`、账本总数恒定、RSS 相对第三个样本 ±5 %。`--frames` 的上限因此放宽到 10,000,000（其余整数选项仍为 100,000，`main.cpp:201`）。随后 Debug `--gpu-debug` 跑 960×540/1,500 帧的 `--lod-debug` 臂与 640×360/2,000 帧的三次 `--load-during` 换入臂（要求重试队列排空、0 验证错误），最后两种配置各跑一次 CTest。
- **规模剔除探针**：`--cull-probe` 把 `scale_block` 作为新臂（4,203 图元 / 542 链 / max level 3），沿用 M3-09 的 20 个确定性位姿；每拍仍是 GPU、CPU 参考与视图绘制列表三方对照，任一不符即退出码非 0。规模让「17,000 顶点级夹具看不到的」两类分支首次出现：贴地俯视把 4,185 个图元送进视锥外、街面把 738–959 个图元剔除，同时 LOD 丢弃在 1,002–1,614 之间。
- **门禁与协议**：`out/m3-10-verify.sh` 冻结 23 用例矩阵、六份历史 720p 基线、四位姿 × 两分辨率的八份 M3-10 像素基线（`out/m3-10-pixel-baseline`）、异步/同步与重复截图、孪生门、`--lod-debug` 的 512 框截断与着色器 78/78；`out/m3-10-regress.sh [--freeze]` 以主档 8 位姿 × 3 轮、低配档 3 轮、13 臂开关矩阵与账本/普查/首次就绪冻结 `out/m3-10-baseline.txt`（70 键），默认模式在同会话重测并逐键比对：计数器与账本（±0.05 MiB）精确、稳态时延取 3 轮中位并允许 ±10 % 加测量地板（CPU/record 2.0 ms、GPU/墙钟/FPS 1.0 ms、单样本矩阵的 GPU max 2.0 ms），首次就绪只保留 3.0 s 上限（解码抖动本身跨会话可达 30 %）。跨会话绝对值仍漂移约 20 %，基线只承诺同机同驱动同二进制；这是 M2-10 纪律在规模场景上的延续。

### 5.25 启动期调试可视化（M3-11，已实现）

设计决策表见清单「M3-11 调试可视化设计」；本节记录落地的机制与代码位置，验收数字见 §10.12，与冻结设计的偏差登记在 §12 第 33 条。

- **枚举、解析与 CLI**：`src/render/debug_view.h` 定义 `DebugView{None, Aabb, Frustum, Normals, Material}`、`parseDebugView`（16 字符小写缓冲，只接受五个精确名称）、`debugViewName`、`debugViewIsLines`、`debugShading`/`debugShadingCode`。`--debug-view` 在 `main.cpp:370` 解析：非法值打印 `Debug view must be one of none, aabb, frustum, normals, material.`、缺值打印 `Missing mode for --debug-view`，两者都退出 1。冲突在启动期一次解决（`main.cpp:557`）：`--shadow-map-debug` 优先，warning 后清空 debug view；`--shadow-debug` 与 `normals`/`material` 同开时保留 debug view 并 warning；线框模式可与 `--lod-debug`/`--shadow-frustum-debug` 叠加。运行期不提供热切换。
- **AABB 叠加**：`buildDebugOverlay`（`renderer.cpp:5683`）遍历本帧 `opaqueDraws_ + transparentDraws_`，用与剔除同源的 `primitive.boundsMin/Max`（动画图元每帧刷新）生成 12 条边的 24 个顶点；颜色按 `primitive.lodLevel` 分级（L0 绿 / L1 黄 / L2 青 / L3 品红，无链中性灰），分量 >1 让线穿过 HDR tonemap 后仍可辨。被视锥剔除或被 LOD 丢弃的图元不在绘制列表里，自然不画。容量 `kDebugOverlayMaxBoxes = 4096`，超限一次性 warning 并截断（`renderer.cpp:5734/5753`）；缓冲在 `createDebugOverlayBuffers`（`:5776`）按满容量分配、只在 `--debug-view aabb` 时创建，`uploadDebugOverlayData`（`:5822`）每帧只拷实际使用的字节，首建日志含可见框数、顶点数与容量（`:5764`）。
- **视锥模式**：`captureDebugFrustum`（`renderer.cpp:5644`）在首场景首次就绪（`:637`）与换入（`:4540`）时记录当时的 `viewProjection` 并求逆，日志打印 `Frozen debug frustum: … m to … m from the framing camera | scene bounds …`（`:5671`）；`Frustum::worldCorners(inverseViewProjection)` 取 NDC 8 角（x/y = ±1，z = 0 近 / 1 远）回世界，连 12 条边。视锥与场景 AABB 各 1 框、共 48 顶点；自动取景相机的近/远面是 `near = max(0.02, radius·0.005)`、`far = max(1000, radius·500)`（`camera.cpp:48–49`），因此 pbr 冻结为 0.04–3883.68 m、`scale_block` 为 0.23–22312.21 m。画的是「取景时」的相机，不是实时相机；resize 或 orbit 后不重冻。
- **法线/材质着色**：`scene_shade.slang` 在 alpha discard 与法线贴图/TBN 之后分支：`debugParams.x` 为 1 返回 `float4(shadingNormal * 0.5 + 0.5, 1)`，为 2 返回 `float4(baseColor.rgb, 1)`；alpha mask 的 discard 仍先生效。`debugParams` 是 `SceneFramePS` 尾部新增的 `float4`（偏移 208，结构 208→224 B，既有字段偏移不变，`shader_types.h` 的 `static_assert` 钉住）。`renderer.cpp:528–536` 在初始化期按视图禁用 OIT、Bloom 与 FXAA 并在创建目标之前生效，同时打印 `Debug view normals/material: OIT, Bloom and FXAA bypassed (由 --debug-view 绕过); MSAA stays enabled`；透明几何因此走对象级混合，OIT 与后处理目标不分配。
- **tonemap 绕过**：`TonemapPSUniforms` 复用尾部 padding 存 `debugView`（偏移 20，仍 32 B）；`tonemap.slang` 在可选 OIT resolve 之后若 `debugView != 0` 直接按目标格式做 sRGB 编码并返回，跳过曝光、Bloom 合成与 ACES。线框模式不走该分支，保留完整后处理。
- **绘制与账本**：调试叠加在场景与既有 overlay 之后、tonemap 之前用 `overlay_line` 管线绘制（`renderer.cpp:6835`），不做深度测试（与 `--lod-debug`/`--shadow-frustum-debug` 一致，线会透过几何）；`aabb`/`frustum` 各恰好多 1 个 draw。`logResidentMemory`（`:853`）把 debug 缓冲按 `debugOverlayBytes_ × kFramesInFlight` 计入 `overlays`；默认 `none` 不分配、不构建、不上传、不绘制。
- **默认零变化与单测**：`debugParams = 0` / `debugView = 0` 时着色器分支与 M3-10 等价，`out/m3-10-verify.sh` 全绿（23 用例 + 6 份历史 + 8 份规模 + 孪生门）；只有 `scene.frag`、`oit.frag`（共享 `scene_shade.slang` 被重编译）与 `tonemap.frag` 的 DXIL/SPIR-V 变化，入口/产物仍 37/74（构建目录另有 4 个 `ibl_env.*` 遗留产物，源已删除、不再由 `mr_shaders` 生成，M3-10 的按目录普查因此是 78）。`testDebugView`（`tests/test_render.cpp:632`）覆盖名称/解析/大小写/截断与超长拒绝/线框与着色谓词/编码；`Frustum::worldCorners` 的 NDC 往返回归在 `:702`。

### 5.26 资源账本、断言、上传/管线/计时与构建期 DXIL 验证（M0 收尾，已实现）

设计决策表见清单「M0 收尾」；本节记录落地的机制与代码位置，验收数字见清单「M0 收尾验收快照」与 §12 第 34 条。七项增量全部只在日志、统计、资源包装、构建工具与测试侧，不新增渲染功能。

- **资源账本（M0-22）**：`src/gpu/ledger.h` 定义八类 `ResourceKind`（buffer / texture / sampler / shader / graphics pipeline / compute pipeline / transfer buffer / fence）与 `ResourceLedgerSnapshot{live[8], liveTotal, created, released, peak}`；`ledger.cpp:57/73` 的 `registerResource`/`unregisterResource` 以 `SDL_GPUDevice*` 分桶（进程级表，设备销毁后 `forgetResourceLedger` 丢弃该桶，避免地址复用串档）。计数只挂在 `gpu::UniqueResource`（`resources.h:12`，模板参数带 `Kind`）上：构造登记、`reset()` 注销、移动只转移不重复计数；`release()`（`resources.h:62`）把裸句柄与释放义务交给调用方，账本随即停止计数（所有权已不在 RAII 包装里）。口径边界写在头文件注释里：错误路径上直接 `SDL_ReleaseGPU*` 的未包装临时句柄、SDL 内部命令缓冲与交换链贴图都不计入，因此账本衡量的是「本项目拥有的 GPU 对象」，不是驱动分配。`Device::destroy()`（`device.cpp:177`）在 `SDL_DestroyGPUDevice` 之前调 `logResourceLedger`（`ledger.cpp:118`）打印 `GPU resource ledger: N live (八类逐项) | created C, released R, peak P`，N≠0 时是 `WARNING:` 行；`Device::liveResourceCount()`（`device.cpp:195`）供 `main.cpp:1511` 在 `renderer.shutdown()` 之后判定：Debug 下 N≠0 打印 `GPU resource leak: … （Debug exits with failure）` 并退出 1，Release 只 warning 保持退出码。`--leak-probe`（`main.cpp:711`）故意放弃一个 4 KiB buffer 包装对象的所有权（`std::unique_ptr::release()`，`main.cpp:722`）来证明检测器有效，先打印 `Leak probe: dropped the owner of a 4 KiB buffer (1 live before shutdown).`。
- **断言与运行期信息（M0-07）**：`src/core/log.h:25–46` 提供 `MR_ASSERT(cond)`、`MR_ASSERT_MSG(cond, …)`、`MR_VERIFY(cond)`。Debug 下前两者条件失败即调 `assertionFailed`（`log.cpp:56`）打印 `ERROR: Assertion failed: <expr> at <file>:<line>[ | <message>]` 后 `std::abort()`（`log.cpp:83`，不调 `SDL_TriggerBreakpoint`，脚本因此能拿到退出码而不是挂在调试器上）；`abort()` 前把 `_CRT_ASSERT`/`_CRT_ERROR` 的报告目标改成 stderr（`log.cpp:74–82`，只在 MSVC + Debug 编译）——Debug CRT 默认会为 `abort()` 弹一个「Debug Error! / abort() has been called」模态框，被重定向且无控制台的门禁运行里没人点它，进程就永远不退出，`timeout` 只能给出 124；导向 stderr 后无头运行同样稳定拿到退出码 3。Release 下 `MR_ASSERT*` 不求值，`MR_VERIFY` 仍求值并以 `fatal()` 退出。启动横幅新增 `Runtime: Release | assertions off` / `Runtime: Debug | assertions on`（`main.cpp:650/652`）。自检入口在 `mr_tests --assert-fail`（`tests/test_math.cpp:121`）：Debug 期望非零退出（实测 3）并含断言文本，Release 打印 `assertions off: MR_ASSERT_MSG was not evaluated` 并退出 0。**现状**：`src/` 内的第一批调用点出在 M1-08（`renderer.cpp` 七处，见 §5.27 与 §12 第 35 条 ⑰），既有不变量仍由显式错误返回与 `shader_types.h` 的 `static_assert` 承担，宏本身在 M0-07 先落地、由 `mr_tests --assert-fail` 自检。
- **多资源上传（M0-17）**：`src/gpu/upload_probe.cpp` 的 `--upload-probe` 一次性提交 32 个 buffer（其中 8 个用两段非零目标偏移覆盖同一 buffer，含 96 KiB buffer 的 0 / 64 KiB 两段）与 8 张 64×64 `RGBA8` 四 mip 纹理（每张拆成 level 0 与 level 1–3 两个作业），合计 `kExpectedJobs = 40 + 8×2 = 56` 个 `PendingUpload`；全部提交完才第一次等待（`upload_probe.cpp:207` 打印 `Upload probe: 56 job(s) submitted without waiting, N complete before the first wait`，Release 实测 N=55、Debug 56），随后逐个 `uploadComplete`/`releaseUpload`，用 `downloadBufferRange`/`downloadTextureLevel` 与 CPU 参考（`bufferByte`/`textureByte` 的确定性伪随机）逐字节比对，并要求账本回到基线（`:244`）。判据行：`Upload probe: 32 buffer(s), 8 texture(s), 56 job(s), 479232 bytes matched`。
- **管线缓存（M0-18）**：`src/gpu/pipeline_cache.h` 的 `GraphicsPipelineKey`（`:27`，C++23 `operator==` + 默认成员）覆盖顶点/片元 `SDL_GPUShader*` 身份、`vertexLayout`（`Renderer::VertexVariant` 的 4 个值）、`PipelineKind{Opaque,Blend,Oit,Shadow}`、`doubleSided`、颜色目标数量与两种格式、深度格式/比较/测试/写、采样数；`GraphicsPipelineKeyHash`（`:46`）逐字段混合。`KeyedCache<Key, Value>`（`:74`）的 `acquire(key, factory)` 命中返回既有值并 `++hits_`、未命中调用工厂并 `++misses_`，`clear()` 交给 `gpu::GraphicsPipeline` 的 RAII 析构释放，计数只读且跨 `clear()` 保留。`Renderer::pipelineCache_`（`renderer.h:909`）是唯一所有者：`scenePipelines_`/`shadowPipelines_` 改为缓存持有的裸句柄（`renderer.cpp:2953/3143` 取用），`shutdown()` 在所有其它资源释放之后 `pipelineCache_.clear()`（`:1117`），初始化打印 `Pipeline cache: 7 miss(es), 0 hit(s), 7 live`（`:2762`）。单测 `tests/test_render.cpp:728` 起覆盖同键相等与哈希一致、逐字段变更不相等、同键第二次命中且工厂只调用一次、不同键不误命中。
- **材质→管线映射的唯一真源与 24 槽位单测（M1-08 收尾，2026-10-27）**：键本身早就可测，判定「一份材质该落到哪条管线、那条管线的 desc 长什么样」却散在 `createScenePipeline` 与两处变体分解里（同一份 `skinned/morphed` 拆解写了 6 遍）。现在 `renderer.h:342–430` 把这组纯映射收成一处的 `constexpr`：`BatchPipeline{Opaque,Blend,Oit}`、`variantFor`、`scenePipelineSlot`、`variantSuffix`、`variantBit`，加上 `batchBlends`/`batchUsesOitTargets`（`:406/:411`）、`pipelineKindFor`（`:416`，OIT 目标位压过 blend 位）、`variantSkinned`/`variantMorphed`（`:425/:430`），调用点收敛到 `renderer.cpp:2659/2661`（24 槽创建循环）、`:2778–2779`、`:2939`（键的 kind）、`:3024–3025`、`:7451–7452`（`InstanceKey` 的变体位），行为逐字节不变（由内嵌的六份 720p 冻结基线与 23 用例矩阵背书）。`tests/test_render.cpp:826` 的 `testMaterialVariants` 用 25 条判定钉住它：`variantFor` 四组合真值表、四个变体经 `variantSkinned`/`variantMorphed` 往返可复原、`variantBit` 一位热且互不相交（并集 == `(1<<kVertexVariants)-1`）、`variantSuffix` 四种拼写、`kScenePipelineSlots == kVertexVariants × kBatchPipelines × 2` 且 24 个槽位双面性落在最低位、无重复无遗漏、三档批管线的 blend/OIT 目标/kind 语义表，最后按 `createScenePipeline` 的字段逐个摆出 24 个真实形状的 `GraphicsPipelineKey`（每变体独立顶点着色器、OIT 档换片元着色器与两个颜色目标、`depthWrite = !blend`、`D32_FLOAT`/`LESS`、4× 采样）：24 个键两两不相等、24 个哈希两两不相等，喂给 `KeyedCache` 首轮 24 次未命中建 24 条，次轮 24 次命中且工厂一次都不调用——即「相同输入命中缓存，不同输入不误命中」。
- **CPU 分段计时与 GPU 计时接口（M0-21）**：`renderer.h:917–950` 定义 8 段 `PassTimingId`（`draw list`、`shadow`、`scene`、`OIT`、`bloom`、`tonemap`、`FXAA`、`shadow map debug`）与每段 `kPassTimingCapacity = 240` 的环形样本（`recordPassTiming`：`renderer.cpp:1153`），另有整帧 CPU 时间序列；只在 `--pass-timings` 时采样，退出前 `logPassTimings()`（`:1174`）打印 `Pass timings: N frame(s) sampled (ring 240)` 与 8 行 `Pass timing <name>: mean/median/max … ms (K sample(s))` + `Pass timing frame CPU: …`。`shadow map debug` 在未开该视图时恰为 `0 sample(s)`，这是「该段本帧不存在」的真实表达，不伪造数字。`src/render/gpu_timing.h` 预留 `GpuPassTiming` 与恒为 false 的 `gpuPassTimingAvailable()`（SDL 3.4.14 无 timestamp query API），启动打印 `GPU pass timing: unavailable (SDL_GPU has no timestamp query API; interface reserved)`（`renderer.cpp:531`）。默认不打印、像素不变：`--pass-timings` 与不开该开关的 720p 截图逐字节一致。
- **构建期 DXIL 验证（M0-05）**：`tools/dxil_validate.cpp` 以 `LoadLibrary` + `DxcCreateInstance(CLSID_DxcValidator)` 加载 `dxil.dll`（不产生链接期依赖），逐个容器调 `IDxcValidator::Validate`，任何拒绝或崩溃都打印 validator 错误并退出 1；每次调用都包在 SEH `__try` 里，因为畸形容器会让 `dxil.dll` 越界读。`--selftest` 把第一个容器截掉 1 字节再验证，必须被拒绝（只截 1 字节是因为更深的截断会让校验器读到 part 表之外）。`vcpkg.json:17` 显式登记 `directx-dxc`，CMake 经 `Microsoft::DXIL` 取 `dxil.dll` 路径（`CMakeLists.txt:43`），`mr_dxil_validate` 目标在 `:90`，`mr_shaders` 的 `shaders/dxil-validated.stamp` 自定义命令（`:199–209`）以 `--selftest` 校验全部 37 个 DXIL 产物，失败即中断构建，输出 `DXIL validated: 37/37 container(s)` 与 `DXIL selftest: truncated container rejected (…): validator rejected the container with 0x80AA000D: Validation failed.`。运行期加载仍依赖开发者模式/签名，实测不可得的证据登记在 §12 第 34 条。
- **窗口专项与门禁（M0-27）**：`--frames` 的下界放宽到 0（`main.cpp:217`，0 = 不限帧持续渲染，上界仍 10,000,000），用法行改为 `--frames N           render N frames, then exit (0 = unlimited)`（`:155`），这是焦点切换测试能持续渲染的前提。`out/m0-27-window.ps1` 用独立 STA runspace 里的 WinForms 辅助窗口做真实前台切换（`AttachThreadInput` + Alt 轻击 + `BringWindowToTop` + `SetForegroundWindow`；纯 `SetForegroundWindow` 被系统拒绝），鼠标捕获靠 `GetClientRect`/`ClientToScreen`/`SetCursorPos` + 真实 `mouse_event` 右键按下（投递 `WM_RBUTTONDOWN` 不会进入相对模式），退出码靠缓存进程句柄后 `GetExitCodeProcess` 读取。焦点丢失/获得由 `main.cpp:1056/1060` 记录，失焦时 `releaseMouse`（`:1057`）。门禁脚本 `out/m0-close-verify.sh` 串起：两种配置干净构建（含 37/37 + selftest）→ 按 ninja stamp 输入表逐文件复校 37 个产物 → 正常运行账本/普查/管线缓存 → `--leak-probe` → `--assert-fail` → `--upload-probe` → `--pass-timings` 与截图中性 → `out/m0-27-window.ps1` → 完整 `out/m3-11-verify.sh`（内嵌 `out/m3-10-verify.sh`）→ Debug/Release CTest，全部通过才打印 `M0 close verify: PASS`。**焦点判据只看脚本自己制造的 20 次切换**：mr 启动期间别的进程抢一次前台是常态（2026-10-27 实测：门禁里两轮都记到 `1 lost / 2 gained` 的启动抖动，桌面独占时才是干净的），所以脚本在进入第 1 轮前先把焦点日志读一遍做基线，随后要求**轮次窗口内**恰好 20 次 lost、20 次 gained、以 lost 开头严格交替，启动抖动单独打印不计入。20 与 21 的绝对值判据会把别的前台进程算成渲染器回归，故弃用。

### 5.27 按路径键控的资产注册表（M1-08，已实现）

设计决策表见清单「M1-08 资产注册表」；本节记录落地的机制与代码位置，验收数字见清单「M1-08 验收快照」与 §10.13，与冻结设计的偏离登记在 §12 第 35 条。目标是同一模型在进程内被第二次请求时**不再解码、不再上传**，不同模型引用同一张外部贴图时**共用同一份 GPU 纹理**；不新增渲染功能，默认像素不变。

- **路径外提与键（M1-08a）**：`normalizePath`/`isAbsolutePath`/`directoryOf`/`asciiLower`/`isUnderRoot` 从 `src/asset/gltf.cpp` 的匿名 namespace 外提到新 `src/asset/path.{h,cpp}`（`path.h:12/14/17/19/23`），gltf 导入器、`AssetLoader` 与注册表共用同一份实现，语义逐字节不变。`asset::AssetKey`（`registry.h:19`）= 规范化绝对路径 + `sceneIndex` + 文件字节数 + mtime + 解码选项位（ktx2/draco），Windows 下整串 ASCII 小写折叠；`makeAssetKey`（`registry.cpp:56`）用 `SDL_GetPathInfo` 取 stat，打不开文件也照样成键（stat 字段归零），把「模型不存在」的报告权留给导入器。`displayPath` 保留调用方拼写只用于日志，不参与比较——大小写不同的同一路径必然命中同一条目，而 `std::open` 仍用原串。`AssetKeyHash`（`registry.h:30`）。
- **元数据快照（M1-08c）**：`asset::SceneMetadata`（`registry.h:45`）是条目唯一保留的 CPU 侧数据，`makeSceneMetadata`（`registry.cpp:125`）在 `adoptLoadResult()` 里、任何派生状态写入之前深拷解码结果，并把拷贝的 `vertices`/`indices`/`images[i].rgba`/`images[i].mips`/`morphs[i].deltas` 清空——「快照取在派生状态之前」是命中路径可以安全地把 `scene_ = 快照拷贝` 后又照常跑 `initializeSkinning/Animation/Lod` 的前提。`estimateMetadataBytes`（`registry.cpp:81`）只统计留下的字段。渲染侧仍持有可变的工作副本，换入末尾照旧 `releaseSceneCpuCopies()`（`renderer.cpp:5432`），M3-04 归还的字节一字不减。
- **注册表纯逻辑**：`asset::AssetRegistry`（`registry.h:67`）主线程专用、由 `Renderer` 持有，**不拥有任何 GPU 对象**——它记账，句柄在渲染侧的 `RetainedScene` 里。`Entry`（`:92`）带 `pinned`/`lastUsed`/`geometryBytes`/`metadata`/`views`；`insert`（`registry.cpp:173`）返回空即「重复插入」，是 `MR_ASSERT` 的对象；`use`（`:201`）按单调递增的逻辑时钟刷新 LRU（不是帧号：换入可能发生在同一帧内多次请求之后）；`evict(displayed)`（`:226`）在「条目数超 capacity」或「geometry + 视图字节超 GPU 预算」时循环，跳过 `pinned` 与正在显示的键，选不出受害者就停（因此预算 0 不会空转，也不会淘汰正在显示的那条）；`retainView`/`releaseView`/`viewRefs`（`:265/:278/:292`）管图像视图的引用计数，`Eviction` 把被丢条目连同其视图令牌交给调用方释放。`Stats{hits,misses,insertions,evictions,decodedBytes,uploadedBytes,sharedViews}` 只读。采样器不在其中：`ensureSampler()` 的内容去重跨换入存活，本项只把它登记为「已有的全局共享」，不加计数。
- **GPU 归属与借用（M1-08d）**：`Renderer::RetainedScene` 拥有 vertex/index/morph-delta 三个 buffer 与每张图的两个视图令牌，全部是 `gpu::UniqueResource`（移动-only，天然单所有者）；`vertexBuffer_`/`indexBuffer_`/`morphDeltasBuffer_`/`imageTextures_` 降级为**借用者**，由 `installDisplay(id)`（`renderer.cpp:4152`）从条目取裸指针。逐帧 scratch（instance/skin palette/morph state/overlay/debug）与渲染目标不进注册表——每帧重写、尺寸由元数据推导。`residentVertexCount_/IndexCount_/GeometryBytes_/IndexBytes_/ImageBytes_` 由条目字段填充（`:4168–4172`），因此命中的换入不再把顶点数打印成 0。顺序约束：`scene_` 必须先就位再 `installDisplay`，因为后者按 `scene_.images.size()` 开视图表——这条曾在实现期把整屏打成默认白，写死在 `:5204` 的注释与断言里。
- **图像视图共享令牌**：`imageToken(scene, index, srgbChannel, normalMap, mipMode)`（`renderer.cpp:4081`）拼 `sourceKey|格式b/r|通道s/l|法线n/-|mip 模式g/c|宽x高|级数`。`sourceKey` 由导入器写入新字段 `asset::ImageData::sourceKey`：外部文件（含 `.ktx2`）= 规范化绝对路径（`gltf.cpp:3755` 的 `imageSourceKey`，取用点 `:3797/3819/3843`），内嵌（GLB chunk / data URI）= `<模型路径>#image/<下标>`，因此内嵌图天然只被同模型共享；无名回退用同一下标形式。`--no-ktx2` 与 KTX2 的 `sourceKey` 相同但格式位不同，`gpuMip` 与 CPU 链分别是 `g`/`c`（实测两条 mip 链不逐字节相同，跨模式共享会改像素），级数与尺寸也进键。`lookupView`（`:4123`）按令牌复用 `Texture`，`collectViews`（`:4177`）把条目持有的令牌与字节交给注册表（同名文件被多个图像索引引用时只记一次），`dropView`（`:4229`）在 `refs` 归 0 时把纹理交给退役队列。注册表关闭时令牌改为自增序号（`:4095`），保证任何两个视图不可能相撞——绕过臂因此与旧实现逐字节同路径。
- **命中换入**：`requestModelLoad()`（`renderer.cpp:4364`）先成键再 `registry_.find`，命中则**不向 worker 发请求**，取消在飞的旧请求（latest-wins）、记下 `pendingHit_` 并起表 `loadRequestAt_`；`pumpAsyncLoad()`（`:4392`）在下一帧优先安装命中并丢弃其槽。`activateRegistryHit()`（`:5370`）的序列是 `waitForAllFences()` → 快照拷回 `scene_` → `installDisplay` → `registry_.use/countHit` → `retireAfterSwap` → `installSceneTail`。命中仍然等 fence：它不上传任何字节，但它替换了显示场景的每一个句柄，与未命中共用「所有帧 fence 刚过」这一换入点不变式（偏离记录在 §12 第 35 条）。元数据与 GPU 两半同生同灭——`retained_` 里找不到句柄就报「不是命中」按 miss 重解码，因为没有 CPU 像素就不可能重传。
- **淘汰只在换入点**：`retireAfterSwap(displayed)`（`renderer.cpp:4246`）是唯一可能释放注册表资源的地方，开头 `MR_ASSERT(!pending_ || pending_->phase == Done)` 把「不许有槽在分帧上传时被淘汰」写进断言，逐条被丢的条目再 `MR_ASSERT_MSG(!(dropped.key == displayedKey_))`；纹理走既有 `retireTargets()` 队列按在飞 fence 计数回收，buffer 直接移交退役向量，全程不调用 `SDL_WaitForGPUIdle`。正在显示与正在上传的槽永不淘汰。
- **日志形状与统计**：命中必须打印与未命中同形的行，否则既有门禁的 `grep -c "Scene swap:"` 退化。`logRegistrySwap`（`renderer.cpp:4294`）在两条路径末尾各打一行：命中 `Asset registry: hit <label> | decode skipped X ms | upload skipped Y MiB | metadata copy Z ms | shared image view(s) N`，未命中 `Asset registry: insert <label> | metadata copy X ms / Y MiB | geometry Z MiB | N image view(s), M shared`；紧随其后是独立的 `Asset registry: N entry(s), X MiB retained beyond the displayed scene`。换入行的字段全部保持原样（命中 `0 upload job(s)`、`on the device` 报条目既有字节），另加 `Registry swap: staging 0.00 ms` 一行；`Swap split:`（`:5357`）尾部新增 `| request to ready <ms>`，从请求起算，因此未命中带解码与被摊开的每一个上传帧、命中只带安装本身。退出前 `logRegistryStats`（`:4342`）打总计行。`Resident GPU memory:` 的口径**不变**（仍是「当前显示场景 + 固定目标」，M3-10 的 1.5 GiB 预算门继续读它），注册表多留的字节只出现在 `retained beyond` 行——两行相加才是设备总量（§10.13 点名）。注册表关闭时既不打印命中/插入行也不打印总计行，以免污染基线日志。
- **开关、夹具与单测**：`--no-asset-registry`（`main.cpp:369`）完全绕过：不成键、不插条目、不共享视图、走旧的销毁-重建路径；`--registry-capacity N`（`:371`，1–64，默认 3，含正在显示的那条）与 `--registry-gpu-mib N`（`:380`，默认 256）直接喂 `AssetRegistry::Options`。新增 `--capture-at FRAME=FILE`（`:486`，可重复、按帧排序、与 `--screenshot` 互斥）等待 `sceneReady() && !pendingLoad()` 才拍，是命中像素门的工具。夹具 `tools/generate_registry_assets.py` 产出 `tests/fixtures/registry_shared_{a,b}.gltf`（35,044 / 4,012 B）与两张共享 PNG（`registry_shared_basecolor.png` 5,993 B、`registry_shared_orm.png` 882 B），两个 `.gltf` 引用同一路径的两张贴图、几何不同，重跑逐字节稳定。`tests/test_registry.cpp` 是第 5 个 CTest 目标 `mr_registry`（`CMakeLists.txt:297/303`），覆盖路径归一化、键的 sceneIndex/大小写/选项位/缺失文件、快照重数组为空且逐字段等值、LRU/`refs`/预算/`pinned` 纯逻辑。

### 5.28 第三方声明的生成与核对（M4-06，已实现）

设计决策表见清单「M4-06 第三方声明」，交付物是 `docs/third-party-licenses.md` 与仓库根的 `LICENSES/`，验收数字见清单「M4-06 第三方声明验收快照」；本项**零源码改动**，与冻结设计的偏离登记在 §12 第 36 条。这一节只记录「声明是怎么长出来的、靠什么保证它不过期」。

- **四条真源，文档一次都不自己写版本号或 SPDX**：`out/vcpkg_installed/vcpkg/status`（空行分隔的 Control 块，给安装闭包与已记录版本）、`out/vcpkg_installed/<三元组>/share/<端口>/vcpkg.spdx.json` 里 `SPDXRef-port` 的 `versionInfo` / `licenseConcluded` / `homepage`（注意字段是 `licenseConcluded`，不是 `licenseInformation.licenseExpression`——后者在这个 vcpkg 版本里不存在）、`share/<端口>/copyright`（vcpkg 随包安装的逐字许可文本，声明里每一份 `.txt` 的唯一来源）与 `out/build/x64-release/build.ninja` 的 `build bin\mr.exe:` 那一行（真正进 exe 的 `.lib` 列表，不靠记忆）。
- **生成器** `tools/collect_licenses.py`：定位端口时按两个三元组依次找「哪一个 `share/<端口>/` 下有 `copyright`」，因此 host 工具（`x64-windows`）与静态库（`x64-windows-static`）共用一套代码（vcpkg 还会为每个已装 feature 另写一个重复 `Package:` 的 Control 块，生成器只把不带 `Feature:` 的块当作端口；`sdl3` 打开 `vulkan` feature 后补上这条，见清单「M4-06 第三方声明验收快照」的后续修正行）；`ktx` 额外把 `share/ktx/LICENSES/` 的 16 份 REUSE 文本逐字镜像进 `LICENSES/ktx/`（该端口的 `licenseConcluded` 只有 `LicenseRef-vcpkg-null`，一句占位不足以支撑任何义务判断）。三种模式：默认写 `LICENSES/` 并打印 `<sha256>  LICENSES/<相对路径>` 普查，`--table` 打印依赖表原样行（文档 §1 的那 14 行由它生成），`--check` 只做核对不写入——逐字节相等 + `LICENSES/` 与派生集合**集合相等**（目录里不许有未列出的文件）。文件名由端口标识符机械推导（`LICENSES/<port>.txt`），所以漏项必然表现为门禁失败而不是「少了一段没人注意的文本」。
- **文档核对器** `tools/check_licenses.py`（不写任何文件，退出码非 0 即声明过期）把文档的五个面各钉一次：① §1 的 14 行与 `--table` 逐字段相等（三元组/版本/SPDX/主页），端口名集合也必须相等；② §1「去向」列打 ① 的端口集合 == ninja 链接行里的 `.lib` 反查端口 ∪ 表中标为「头文件」的端口，链接行里出现表外 `.lib` 直接失败；③ §4 的 sha256 普查块与 `--check` 输出逐行相等；④ §5 的资产表与 `assets/` + `tests/fixtures/` + `tests/outside.png` 集合相等且每行字节数与磁盘一致；⑤ 正文里的口径数字（端口数、`LICENSES/` 份数与字节、资产份数与字节）必须逐字出现，另加两条实测断言：`bin/` 下 0 个 `.dll`、安装树里 0 个 `NOTICE*`。
- **门禁** `out/m4-06-verify.sh` 按「Release 构建 → CTest 5/5 → 30 份文本与安装树 `cmp` → 文档核对器 → 78 份着色器产物与 `out/m3-11-shader-md5.txt` 逐字节 0 变化 → 内嵌完整 `out/m1-08-verify.sh`」六段串起来（各段落分别写 `out/m4-06-build-release.log`、`out/m4-06-ctest-release.log`、`out/m4-06-census.log`、`out/m4-06-m1-08-verify.log`），前五段证明声明仍然真，最后一段用整条历史像素链（→ `m0-close` → `m3-11` → `m3-10` → `m3-09`）证明「本项没改渲染」这句话；快照 `out/m4-06-shader-md5.txt` 只在第五段（产物比对）通过后才从 `out/m4-06-shader-md5.now.txt` 落盘，前四段失败时不写。单跑 `python tools/check_licenses.py` 不需要构建（链接闭包一节除外，它读 `build.ninja`），是日常最便宜的一次核对。
- **三层去向**是义务口径的分界：**①进 `mr.exe`**（六个静态 `.lib` + tinygltf/nlohmann-json/stb 三份头文件，只有 `src/asset/tinygltf_impl.cpp` 一个 TU 定义 `TINYGLTF_IMPLEMENTATION`）、**②只进随构建产出的离线工具 exe**（`mr_ktx2_encode`/`mr_draco_encode`/`mr_dxil_validate`，不随发布包交付）、**③只在构建期**（`slangc`、`dxc`、vcpkg 本体与两个 helper 端口、ktx 端口拖进来的 `opengl-registry`/`egl-registry` 头，本项目一个 `#include` 都没有）。构建期工具对其产物不构成义务，声明里仍登记它们是为了「这台机器上出现过哪些第三方代码」可追溯。
- **取支与聚合是两列，不是一列**：`licenseConcluded` 是端口内所有文件的并集表达式，我们的取支写在文档 §3 并点名未被采用的一支（`zstd` → BSD-3-Clause，不采用 GPL-2.0-only；`stb` → MIT；`glm` → MIT，不采用 Happy Bunny 附加条款）。Apache-2.0 的 NOTICE 义务按实测「安装树 0 份 NOTICE」落实，而不是按「大概没有」写；「没有修改上游源码」这句也在 §3，`draco 1.5.7#1` 带的补丁归属在 vcpkg 端口而不是本项目。
- **与 M4-04 的接口**：零 DLL（静态 CRT + 六个静态 `.lib`）是本声明覆盖范围成立的前提，`LICENSES/` 与 `docs/third-party-licenses.md` 是发布包必须携带的工件（不复制进构建目录，运行期不读取）。将来若改用 `x64-windows` 动态三元组，第三方 DLL 必须随包附各自的文本，本声明的覆盖范围要重跑门禁重定。未决项：`mr` **自有代码的许可证仍未选择**，属作者的法律决定而非工程任务（§12 第 36 条）。

### 5.29 失败分类、日志文件 sink、崩溃信息块与注入臂（M4-07，已实现）

设计决策表见清单「M4-07 稳定性（2026-10-28，实施前冻结）」，验收数字见清单「M4-07 稳定性验收快照」与 §10.16；与冻结设计的偏离登记在 §12 第 39 条。这一节只记录「一次失败或一次崩溃怎样留下可复现的信息，以及这些信息是怎么被门禁逼出来的」。

- **前提是实测出来的：SDL_gpu 3.4.14 没有设备丢失信号**。全仓 grep 不到 `DEVICE_LOST` 一类的 SDL 公开事件或返回值，设备丢失只以驱动/调试层文本出现（`device lost`、`device removed`、`DXGI_ERROR_DEVICE_*` 的名字与四个 `0x887A000x` 字面值）。所以 `src/core/failure.{h,cpp}` 是一个**纯文本分类器**而不是「检查某个标志位」：`classifyFailure()` 按有序表做大小写不敏感的字面包含匹配，最具体的族在前、兜底在后，兜底是**保守的** `TerminalInternal` 而不是「当作瞬态继续跑」；`detectStage()` 另用一张按调用名具体度排序的表判定阶段（`SDL_SubmitGPUCommandBufferAndAcquireFence` 同时含 submit/acquire/fence，所以 Submit 必须先于 FenceWait 与 SwapchainAcquire 测）。两类结果是 `Transient` / `TerminalDevice` / `TerminalInternal` / `Configuration` 四档，策略只有两种写法：`Transient` 记一笔继续，其余一律 `terminate`——这就是「不假装能恢复」的落地形状，**设备重建不在本里程碑内**。
- **判定行只有一条，且是可以 grep 的合同**：`formatFailureVerdict()` 打印 `Failure class: <Class> stage=<stage> policy=<policy>`，`sample/app/main.cpp` 的两个在环内失败点在终止前再调 `writeGpuFailureIncident()`（**2026-11-01 S3 就地标注**：本条写作时该文件在 `src/app/main.cpp`，M7-00 拆分 S3 把它逐字节迁到 `sample/app/`，语义与判定行一字未改）——信息块只在终态类写，`Transient`（含注入的 `nulltexture`）既不写判定行也不写块，只把该帧标记为跳过并**照常退出 0**。终止路径复用已有的 `shutdown()` 收敛顺序，但故意**不**等 fence（`teardown: waits ignored` 如实写进块里）：真丢设备时等待本身就可能挂死，这就是「收敛但不假装干净」。
- **日志文件 sink 是链式的，默认路径一个字节都不变**：`src/core/log.cpp` 把 `SDL_SetLogOutputFunction` 换成自己的 `logOutput`，格式化并写文件后再调用**保存下来的上一个输出函数**，所以 stderr 的行形状由 SDL 原样产生；`openLogFile()` 只在 `--log-file` 给出且打开成功时才安装，文件里每行是 `[YYYY-MM-DD HH:MM:SS.mmm][LEVEL] message`（SDL 自己的类别另加 `[c<tag>]`），会话首尾有 `=== mr session begin | <clock> ===`、逐参数一行 `[argv] …` 与 `=== mr session end exit=<n> ===`，**追加写**使多个进程可以落进同一个文件；worker 线程（`src/asset/loader.cpp`）与主线程共用一把锁。另一块是 **64 行 × 256 字节的固定环**：只在 sink 安装后填充，`snapshotRecentLog()` 把内容拷进调用方存储，崩溃处理器读它不分配；`appendLogFile()` 用的是 `try_lock`，拿不到就放弃而不是在写者可能已死的地方等。
- **崩溃信息块的全部约束来自「处理器可能跑在坏掉的堆上」**：`src/core/incident.cpp` 的缓冲全是文件作用域静态数组（块 32 KiB），格式化与发射只用 `memcpy`/`snprintf`/`fwrite`，不碰 SDL、不分配、不加锁；三条路径分别挂 `SetUnhandledExceptionFilter`（SEH，写 `exception: code=0x… address=…`）、`std::set_terminate`（`reason: std::terminate`）与既有的断言钩子（`reason: assert`）。字段按**冻结顺序**逐行打印：`reason / build / argv / frames / failure / gpu / ledger / exception / teardown / stack / last log`，前后各有 `=== mr incident begin/end ===` 与 `Incident written.`；栈用 `CaptureStackBackTrace` 取最多 24 帧，每帧只写「模块名+偏移」（`GetModuleHandleExW` + 模块基址，kernel32 就够），函数名离线用 Release 链接的 `/MAP`（`CMakeLists.txt:263`，产出 `bin/mr.map`）去查——**不引入 `dbghelp`，不写 minidump，不加载任何 DLL**，M4-06 的零 DLL 口径原样成立。块同时写 stderr 与日志文件各一次；处理器只由主程序在 `SDL_Init` 之后安装，测试二进制不装，历史门禁钉住的 stderr 字节因此不受影响。退出码归并：`0` 成功，`1` 被处理过的失败，Debug 崩溃返回 **3**（与既有 Debug 断言行同一个码），Release 的静态 CRT `abort()` 走 fastfail **0xC0000409**——两者都不是 0/1，门禁按「既非成功也非受控失败」判。
- **注入臂把「只在真出事时才走的路」变成每次门禁都走的路**：`--inject-failure acquire|submit|fence|swapchain|nulltexture` 在**已存在的检测点**把返回值替换成与真实失败同形的合成串（`kInjectedFailures` 表是公开的，分类器单测直接吃这张表的字节，不抄副本），每个臂只开一枪、且必须落在一帧真实渲染的窗口内（`renderFrameCount_ >= 2` 且 `injectFrameActive_` 只在 `renderFrame::renderFrame` 里为真）——于是每个终止类与 `Transient` 类都有真实出口可断言，四类失败不需要真的把显卡拔掉。崩溃臂 `--incident-arm terminate|access` 在 `shutdown()` 之前执行，device、账本与日志环都还活着，块里带的是「真崩时会有的东西」；`access` 用 `noinline` 的 volatile 空指针读保证不被优化掉。
- **门禁 `out/m4-07-verify.sh` 是九段串行**：① Release/Debug 两配置干净构建 + CTest 5/5（Debug 断言钩子与注入臂都得活着，所以两配置都编都测）；② 分类器与信息块格式化单测（放在既有 `mr_render` 目标里，不新增 CTest 目标，历史门禁的 `out of 5` 口径不动）；③ 日志 sink（标记行、`--log-file` 开关前后 stderr 行**形状**逐行相同、720p 截图与 M3-10 冻结基线逐字节相同）；④ 五个注入阶段 × 两配置（`nulltexture` 退出 0，其余退出 1、判定行与块各一行、账本回 0）；⑤ 两个崩溃种类 × 两配置 + 一个 `--gpu-debug` 臂（退出码、字段名与冻结顺序、stderr 与日志文件各恰好一块、栈不超过 24 帧，整段套 `timeout` 防止交互式对话框把门禁挂住）；⑥ 重启轮（12 次重启 + 1 次带 sink 的重启落进同一个追加文件，13 对 begin/end，每轮账本 0 live）；⑦ 带 sink 的 660 s 长稳（≥20 次心跳、驻留总量平直、提交字节 ±5 %、0 条校验错误、sink 里每秒普查行与心跳行数对得上）+ 同帧数的**无 sink A/B**（只记录墙钟与内存，不设新预算）；⑧ 78 份着色器产物对 M4-06 的 `.dxil` 快照与 M4-01 的 `.spv` 快照逐字节 0 变化（本里程碑不碰 `shaders/`）；⑨ 内嵌完整 `out/m1-08-verify.sh`，用整条历史像素链背书「默认画面没变」。
- **门禁的每个启动点都必须显式钉 `--driver direct3d12`，这一条是实测逼出来的**：M4-09 把不传驱动的默认顺序改成 Vulkan 之后，注入臂若沿用「不传驱动」，在 `--hidden` 下 Vulkan 拿不到交换链纹理（`renderer.cpp:7167-7171` 的 `lastFrameSkipped_`），`submit` 检测点根本到不了——被中止的 run3（日志保留为 `out/m4-07-verify-run3-injection-unpinned.log`）里 `release submit` 与 `debug submit` 两臂因此 `injected=0`、退出 0，而同一跑里 `acquire`/`fence`/`swapchain`（检测点在跳过分支之前）都正常触发。修法不是放宽判据，而是把注入循环与崩溃臂批处理里漏掉的 6 个启动点补成显式 D3D12；这也是「历史臂钉驱动」纪律唯一一次被脚本生成物绕过（`out/m4-07-verify.sh` 的 `"$exe"` 与内联 `.bat`），登记在清单的实施期发现与 §12 第 39 条。

### 5.30 SPIR-V 产物与 SDL_GPU 的 Vulkan 后端对齐（M4-01，已实现）

设计决策表见清单「M4-01 Vulkan 运行验证」，验收数字见清单「M4-01 Vulkan 运行验证验收快照」与 §10.14；与冻结设计的偏离登记在 §12 第 37 条。本节编号直接取冻结行写明的 **§5.30**，把 **§5.29 留给 M4-07**——后者已按该约定**插在本节之前**（M4-07e 的文档同步步骤已落地）。这一节只记录「SDL_gpu 的 Vulkan 后端到底要求什么，以及这套要求是怎么被机器盯住的」。

- **合同的第一句话是「计数即布局」**：SDL_gpu 的 Vulkan 后端**不做任何 SPIR-V 反射**，`SDL_gpu_vulkan.c:6895-6898` 把 create info 里的 `num_samplers/num_storage_textures/num_storage_buffers/num_uniform_buffers` 原样存进 `VulkanShader`，描述符布局完全由这四个数**和阶段**推导。图形管线固定 **4 个 descriptor set**（`:4021-4059`，`setLayoutCount = 4` 在 `:4081`）：set0 = VS 的 read 类、set1 = VS uniform、set2 = FS 的 read 类、set3 = FS uniform；compute 固定 **3 个 set**（`:4141-4161`，`setLayoutCount = 3` 在 `:4187`）：set0 = read、set1 = write、set2 = uniform。类别也是固定的：采样槽一律 `VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER`（`:3896`），只读 storage texture 声明成 `VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE`（`:3904`，源码注释原文「because shaders are stupid」），storage buffer 是 `STORAGE_BUFFER`（`:3912`），write 类是 `STORAGE_IMAGE`/`STORAGE_BUFFER`（`:3921/:3929`），uniform 是 `UNIFORM_BUFFER_DYNAMIC`（`:3938`），binding 号**同类内从 0 紧凑递增**（`:3893-3941`）。所以 `src/` 报上去的计数不是「提示」而是**唯一真源**：任何一个模块的 SPIR-V 里只要出现独立的 `OpTypeSampler`、集合号偏移或 binding 空洞，管线创建就失败。
- **缺陷 ①（入口名）用一条编译开关解决**：Slang 默认把 SPIR-V 的 `OpEntryPoint` 名字改成 `main`，而 `src/gpu/device.cpp` 把 `"VSMain"/"PSMain"/"CSMain"` 原样交给 `createInfo.entrypoint`，SDL 再原样填进 `VkPipelineShaderStageCreateInfo::pName`（`SDL_gpu_vulkan.c:6889-6893` 存名、`:6409/:6420` 填 `pStages`）。修法只加在 `CMakeLists.txt:121-149` 的 `spv` 分支：`-fvk-use-entrypoint-name`，同时补 `-DMR_VULKAN`——**`__HLSL__` 对两个目标都定义，不能用来分目标**（实测）。这条开关把「入口名」从没人管的细节变成硬约束，其中最尖的一处是 `src/render/mip.cpp` 给 `mip_copy.frag` 传的是 `"FSMain"` 而其余片元全是 `"PSMain"`：拼写不统一在 DXIL 侧从来无害，在 Vulkan 侧则是「产物的名字必须等于源码传进去的那个字符串」，普查门禁因此**逐模块**盯这一条而不是把它抹平（`out/m4-01-spv-expected.txt` 里 `mip_copy.frag.spv|Fragment|FSMain|…` 原样登记）。
- **缺陷 ②（`Capability DrawParameters`）不能靠扩展名打开**：`shaders/` 里带 `vertexID : SV_VertexID` 的源文件被 Slang 下调成 `gl_VertexIndex - gl_BaseVertex`，产物于是声明 `DrawParameters` 能力，校验层在设备没启用 `shaderDrawParameters` 时拒绝 `vkCreateShaderModule`。两条绕路已被实测排除：`-emit-spirv-via-glsl` 照样发这条能力（且额外改名字与接口），去掉 `SV_VertexID` 会拆掉 morph 的增量块寻址并动到已冻结的 DXIL 字节。关键实测是 **`SDL_GPUVulkanOptions.device_extension_names` 只是筛选器不是开关**：`CheckOptInDeviceExtensions`（`:11395-11416`）只在物理设备不支持时淘汰它，而 `vkCreateDevice` 的启用清单由 `GetDeviceExtensionCount`/`CreateDeviceExtensionArray`（`:11289-11297`）**硬编码 6 个**扩展，opt-in 的名字永不进 `ppEnabledExtensionNames`。能走的只有自定义 options 路线，落在 `src/gpu/device.cpp:36-77` 的 `createDevice()`：`vulkan_api_version = 0x401000`（= `VK_MAKE_API_VERSION(0,1,1,0)`，SDL 只在 minor < 2 时扫描 feature 链）、`feature_list` 指向手写的 `VkPhysicalDeviceShaderDrawParametersFeatures` 镜像（`device.cpp:16-21/44`，`sType = 1000063000`）、`vulkan_10_physical_device_features` 指向一份 **55 字节的 `VkPhysicalDeviceFeatures` 镜像**并把第 31/32 位（`storageImageRead/WriteWithoutFormat`）置 1。后面这半是**第四个能力**，冻结表里没有它：`mip_filter.compute` 的 `RWTexture2D` 目标格式跟随源 level（`R16G16B16A16_FLOAT` 或 `R8G8B8A8_UNORM`，`src/render/mip.cpp:403`），一张声明里的 image 盖不住两种格式，Slang 保持 `Unknown`，产物于是声明 `StorageImageRead/WriteWithoutFormat`。SDL 侧链条逐段实测过：`AddOptInVulkanOptions`（`:11896-11952`）置 `usesCustomVulkanOptions`，命中的 feature 结构把位并进 `desiredVulkan11DeviceFeatures`，`ValidateOptInFeatures`（`:11683-11740`）不支持则**淘汰该物理设备**（只在 `debugMode` 下打 Verbose 文本，非调试期静默），`:12578` 才把 legacy 1.1 结构链上、`:12580` 保证 1.0 的默认特性集不因为走自定义路线而丢。**props 必须手工补齐**：`SDL_GPU_FillProperties`（`SDL_gpu.c:641-665`）是 static 不可调，所以 `device.cpp:61-76` 逐条复刻 `SHADERS_DXIL/SPIRV`、`DEBUGMODE`（缺省 **true**）、`NAME_STRING`，一条漏掉就改变 D3D12 的默认行为；options 指针只在 `!driver || driver == "vulkan"` 时挂上（`device.cpp:73-76`），D3D12 那条路径拿到的 props 与 `SDL_CreateGPUDevice` 逐字节同值。
- **缺陷 ③（分离纹理/采样器 → 组合采样器）是本里程碑最大改动面**：39 个 `.spv` 里曾有 11 个模块各自声明独立的 `OpTypeImage` 与 `OpTypeSampler`（`scene.frag` 把 9 对纹理/采样器铺在 set2 的 binding 0..17，图偶数、采样器奇数），与 SDL「9 个 COMBINED 占 binding 0..8」**类型与编号双重不符**。改法是 `#if defined(MR_VULKAN)` 分支声明组合类型 `Sampler2D<T>`/`SamplerCube<T>`，DXIL 分支继续用分离声明，采样点写成宏：`shaders/include/mr_shared.slang:137-143` 的 `MR_SAMPLE(texture, sampler, coords)` 与 `MR_SAMPLE_LEVEL(..., lod)` 在 Vulkan 侧展开成 `(texture).Sample(coords)`、DXIL 侧展开成 `(texture).Sample(sampler, coords)`，于是**一份调用点喂两个目标**。实测规模：**12 个着色器文件、25 处组合声明（21 个 `Sampler2D` + 4 个 `SamplerCube`）、30 个采样点**（`MR_SAMPLE` 23 处 + `MR_SAMPLE_LEVEL` 7 处）。编号规则是机械的、取原「纹理」的槽位序号：`baseColor 0, metallicRoughness 1, normal 2, occlusion 3, emissive 4, shadowMap 5, irradianceCube 6, prefilteredCube 7, brdfLut 8`，这条顺序由 `src/render/renderer.cpp` 的基槽决定（`bindSceneResources` 把阴影绑在基槽 5、三张 IBL 绑在 6 起；`drawBatches` 把 5 个材质槽绑在基槽 0），所以**只改声明、不改绑定代码**，`scene.frag`/`oit.frag` 的期望布局就是 set2 的 `0..8` 九个 `combined` + set3 的三个 `uniform-buffer`。另两处类别错配各只改一行：`mip_filter.compute` 现在是 set0 一个 `combined`（读）+ set1 一个 `image`（写）+ set2 uniform，`mip_copy.frag` 是 set2 一个 `combined`。**`cull.compute` 本来就已对齐**（`num_samplers = 0`，2 只读 + 1 读写 storage buffer + 1 uniform），是现成的对照组，但它有**自己**的一处下调危险：`RWBuffer<uint>` 在 SPIR-V 侧是 `ImageBuffer` 形态（`buffer` 能力 + 单元素纹理），与 SDL 按 `num_storage_buffers` 造的 `STORAGE_BUFFER` 描述符类型不符（`VUID-VkComputePipelineCreateInfo-layout-07990`），`shaders/cull.slang:59-68` 因此在 Vulkan 分支换成 `RWStructuredBuffer<uint>`，DXIL 分支保留 `RWBuffer`（其 UAV 视图由 SDL 原样创建，字节又被门禁冻住）。
- **两处上传/目标尺寸的地雷不在冻结的三缺陷里，是 Vulkan 侧新暴露的**：① KTX2/BC 链的尾部 level（2 或 1 texel）不满足块尺寸的整除要求，显式 `pixels_per_row` 直接违反 `VUID-vkCmdCopyBufferToImage-bufferRowLength-09106`（`rows` 那条是 `-09107`），所以 `src/gpu/device.cpp:558-571` 与 `:813-821` 两处上传把 `pixels_per_row`/`rows_per_layer` 置 **0**（SDL 的语义是「紧凑排列」），这正是逐 level `memcpy` 背靠背的布局；D3D12 后端本来就用 region extent 自己算 pitch（`SDL_gpu_d3d12.c:6015-6021`），置 0 不改变它已经算出来的数。② `SDL_BlitGPUTexture` 在 1×N 的 mip level 上不可用：它的 render pass 用未钳制的 `size >> mip_level` 推默认 scissor，短轴一旦为 0 该 level 就静默留空，`src/render/mip.cpp:481-500` 改成显式 viewport + scissor 的拷贝，并用 `chainIsRenderable()`（`src/render/mip.h:89-92`）在建链前判定「是否有 level 的零尺寸帧缓冲」，该标志由 `mip.cpp:264-265` 按 `SDL_GetGPUDeviceDriver` 是否等于 `"vulkan"` 置位——D3D12 臂不受这条约束，`--mip-probe` 在 Vulkan 臂打印 `GPU case skipped: a level framebuffer would be zero-sized on Vulkan`。
- **布局的守卫不是「数个数」而是一张期望表**：`out/m4-01-spv-census.py` 从 `--emit` 变成 `--check`，逐模块产出规范串 `模块|阶段|入口名|set/binding/类别,…`（`out/m4-01-spv-expected.txt`，39 行），同时跑一组**与期望表无关**的结构判据：不许出现 `sampler` 类别、类别必须在合法集合内、每个 set 内 binding 从 0 紧凑、入口名唯一、**在用的模块不许叫 `main`**、入口名必须命中 `src/` 里传进去的字符串（按文件名命中 6 个，其余 31 个按阶段类命中——`src/` 的调用点是解析 `SDL_GPUShaderStage_*` 与 `createComputePipeline` 的实参得到的，不是手抄表）。退役的 `ibl_env.{frag,vert}.spv` 由 `shaders/` 是否还存在同名 `.slang` 判为 orphan 并豁免（构建目录里它们仍随 glob 出现，见 §12 第 34 条 ③）。表对不上要失败、规则对不上也要失败，两条各自被负例实验验证过。
- **41 个臂的编排长在 `out/m4-01-arms.sh` 上**：冻结行说「沿用 `out/m4-01-probe.sh` 那 25 个臂」，实测把功能面补到 39 个——`--debug-view` 四模式、`--shadow-frustum-debug`、`--lod-debug`/`lod0`、KTX2/Draco/`load_stress`/`scale_block`、`--no-ibl`/`--no-gpu-mip`/`--no-asset-registry`/`--no-async-load`/`--novsync` 与 6 个探针/基准臂。每臂一律 `--driver <驱动> --gpu-debug --hidden --width 1280 --height 720`，产物是「退出码 + `Validation Error` 计数 +（能出图的臂）一张 BMP」；`--gpu-debug` 恒定开着的理由是布局错了要**看得见**，而不是等一帧黑。截图取自离屏 LDR 目标（`src/render/renderer.cpp:7293` 用 `ldrColor`/`screenshotTarget_`），所以隐藏窗口下 Vulkan 照样出图；但 `--hidden` 的 Vulkan 拿不到交换链纹理（`renderer.cpp:7167-7171` 走 `lastFrameSkipped_`），以「已呈现帧」为口径的路径在隐藏窗口下不动：基准臂打印 `Benchmark produced no samples (all frames were skipped)` 并**仍退出 0**，`--load-during` 的换入也不发生。这两条是真覆盖面缺口，不是环境噪声，因此编排补了**第 40、41 个可见窗口臂**（`registryvis`、`benchmarkvis`，同样的 `--driver`/`--gpu-debug`/1280×720，只去掉 `--hidden`），并且判据不止退出码：`registryvis.log` 必须出现 `^Load queued at frame 8:` 与 `^Async decode ready: assets/models/scale_block_lod0.glb`、`benchmarkvis.log` 必须出现 `^Benchmark: frames `，否则脚本直接失败——「臂跑了」由它**该做的事**证明（第一版用的是 `^Scene swap:`，它在每臂的初始激活就有一行、因次没有区分力，见 §12 第 37 条 ⑪）。后端耗时对照同样只能在可见窗口测（§10.14）。`--leak-probe` 臂的唯一一条 `05137` 是夹具**故意**漏一个 `VkBuffer` 的产物，判据把它单独放行、其余臂必须为 0。
- **md5 快照的 supersession 是这节的工程重点之一**：`out/m4-01-shader-md5.txt`（78 行）是向前快照，门禁分两半判：`.dxil` 半 39 行必须等于 `out/m4-07-shader-md5.txt` 的 `.dxil` 行（**首次实测把 37 个在用 + 2 个退役产物全部对上、0 变化**），`.spv` 半 39 行首跑用 `--freeze` 录制、复跑必须自洽。同时把向后指的链补上 supersession 指针，一共**七个门禁**：`out/m4-06-verify.sh` 与 `out/m4-07-verify.sh` 的 `load()` 带后缀参数，`.spv` 行改读 `out/m4-01-shader-md5.txt`、`.dxil` 行仍读原快照；`out/m3-07-verify.sh`、`m3-08`、`m3-09`、`m3-10`、`m3-11` 五份历史普查段同一处理，其中 M3-09 用只覆盖同名 `.spv` 的**受限叠加**以保住「`cull.compute.spv` 是新增项」那条断言。历史快照文件一个字节没动，合并只在内存或 `mktemp` 临时基线里做，谓词仍是「changed 集合恰好等于期望集合」。三处偏离（supersession 早于 M4-07 结项就落地、`.spv` 半的「首跑录制」与「脚本不写冻结基线」的张力如何处置、冻结行只点名两个门禁而实际波及七个且那句链的最后一环 M3-09 并不嵌套）见 §12 第 37 条 ②⑩⑫。
- **跨后端比图的口径**：三段判据（Vulkan 同编排两跑逐字节 → 33 个截图臂全绿；逐臂对 D3D12 出 max/mean/差异像素占比；阈值由实测冻结在 `out/m4-01-cross-backend-thresholds.txt`，34 行、含 `street` 与冻结基线的那一行）。`out/bmp_diff.py` 只回答「差多少」，差值**在哪里**由 `out/m4-01-edge-diagnostic.py` 回答（以参考图为邻域、统计差异像素落在几何边缘上的比例），结论见 §10.14：两个后端的差异几乎全部落在边缘像素上，平坦着色区不扩散——这是「rasterization/coverage 规则不同」的形状，不是「着色数学不同」的形状。
- **默认后端顺序在 M4-09 被有意改掉，改的只有「不传驱动」这一条分支**：`src/gpu/device.cpp:148-156` 的 `#ifdef _WIN32` 分支先 `createDevice(requestedFormats, debug, "vulkan")`、失败才 `createDevice(..., "direct3d12")`，两条 `logWarn` 的文本形状一字未动（M4-07 的失败分类按这些串匹配，换顺序不许连带改分类表），外层 `for (attempt < 2)` 的「先带验证层、失败再去掉 debug 重试」结构也未动；`config.driver` 非空的那条分支（`:142-146`）**不做任何回退**，显式要 Vulkan 而拿不到就是 `Configuration stage=device_create` 退出码 1。`createDevice()` 挂自定义 options 的条件本来就是 `!driver || driver == "vulkan"`（`:74-76`），所以默认换后端没有引入第二条代码路径——这一点由门禁证明而不是声称：不传驱动的六张截图与显式 `--driver vulkan` 的六张**逐字节相同**。改默认的真实代价落在历史臂上：**39 个启动器文件、94 个运行点**（26 个 shell 脚本 71 处、12 个 `.bat` 21 处、`out/m0-27-window.ps1` 2 处，清单 `out/m4-09-pin.txt`；冻结行当时按「九个脚本 46 处」估算，实测更正见清单的实施期更正段）没有一处传 `--driver`，全部补成显式 `--driver direct3d12`，D3D12 的冻结像素基线因此一个字节都不用重录。判据不是「臂还退出 0」而是**后端可证**，两条互补：静态的 `out/m4-09-pin-check.py`（逐行按启动形状核对，并确认四个只「引用镜像名」的 `mr.exe` 文件——`gflags-enable/-disable.bat`、`check-release.bat`、`dump-deps.bat`——仍等于 `out/m4-09-pin-backup/`）与运行期的 `GPU driver: direct3d12` 逐目录计数（`out/m4-09-pin-runtime.txt`，由内嵌链自己的日志统计而来）。为什么不选「整套基线搬到 Vulkan」：`--hidden` 的 Vulkan 不呈现帧，注册表命中、`--load-during`、基准采样、心跳四类断言在隐藏窗口取不到数（上面第 657 行那三条实测），而两后端不逐字节相同——所以 M4-09 是**双口径**：老臂钉 D3D12 保住回归网，默认路径自己在可见窗口新录六份（`out/m4-09-pixel-baseline/`，与 `out/m3-10-pixel-baseline/` 同名的六臂口径），两套基线互不比较。偏离的正面登记见 §12 第 38 条，默认开销的实测见 §10.15。

### 5.31 发布包：版本单一真源、安装白名单与干净环境近似（M4-04，已实现）

设计决策表见清单「M4-04 发布打包」，验收数字见清单「M4-04 发布打包验收快照」，实施期发现与偏离登记在 §12 第 40 条。本节只记录「一个 134 文件的 zip 是怎么装配出来的，以及它凭什么被当成可以独立运行」。

- **版本只有一个真源**：`CMakeLists.txt` 的 `project(mr VERSION 0.1.0 LANGUAGES C CXX)`；`MR_VERSION_STRING` 只挂在 `mr` 目标上（`target_compile_definitions(mr PRIVATE …)`），`src/app/main.cpp:850` 的启动行从手拼字面量变成 `"mr " MR_VERSION_STRING " | SDL …"`，输出字节由门禁按原文 `mr 0.1.0 | SDL` 比对；资源脚本 `src/app/mr.rc.in` 经 `configure_file @ONLY` 生成到构建目录，`FILEVERSION @PROJECT_VERSION_MAJOR@,@PROJECT_VERSION_MINOR@,@PROJECT_VERSION_PATCH@,0` 与字符串版本同源，Debug 置 `MR_RC_FILEFLAGS=VS_FF_DEBUG`、Release `0x0L`。不加 `--version` CLI：新增 CLI 会动启动/帮助行形状，收益为零。仓库里没有第二处手写版本号。（**2026-11-01 S3 后就地标注**：两处路径现居 `sample/app/main.cpp` 与 `sample/app/mr.rc.in`——本条的 `:850` 是 M4-04 当时的行号，S3 逐字节搬迁没有推移行号，之后的里程碑改动才把它推到今天的 `:874`；`configure_file` 现在 `CMakeLists.txt:335`。启动行输出字节、`mr 0.1.0 | SDL` 原文比对与「没有第二处手写版本号」三条判据在迁移后复跑仍成立。）
- **图标是生成物，不是素材**：`tools/generate_icon.py`（纯标准库）用 4×4 超采样在 6 个尺寸上画同一枚等距立方体，输出 32 位 BGRA DIB + AND mask 的 ICO（16/32/48/64/128/256 全 DIB、不内嵌 PNG，370,070 B）。`packaging/` 是新目录、不进 `assets/`，M4-06 的 86 份资产普查因此一个字节不动；门禁把生成器重跑到 `out/m4-04-pixel/mr-regen.ico` 再 `cmp`，图标于是可复现且自产。
- **安装是白名单，不是目录拷贝**：六条 `install()`——`TARGETS mr RUNTIME DESTINATION .`、`FILES <bin>/mr.map … OPTIONAL`（只有 Release 链 `/MAP`，Debug 的安装不因此失败）、`FILES ${MR_SHADER_OUTPUTS} DESTINATION shaders`（**按配置期登记表**装 74 个产物，不 glob 目录）、`DIRECTORY assets/ PATTERN ".gitkeep" EXCLUDE`（27）、`DIRECTORY LICENSES/`（30）、`FILES docs/third-party-licenses.md DESTINATION .`（放包根，让文中 `LICENSES/…` 的路径语义在包内成立）。包内文件总数 134 = 1 exe + 1 map + 74 shader + 27 asset + 30 license + 1 声明。构建目录里 78 份产物中的 4 个无源 `ibl_env.*` 孤儿**既不进包也不删**（历史证据不动），74/78 与资产 27/28 的差在门禁里是硬断言（快照按名字取交集 + 4 条 absence），不是读者自己发现的脚注。
- **zip 的确定性只承诺「同一构建」**：`out/m4-04-zip.py` 手写条目表——绝对排序、固定 1980-01-01 时间戳、`create_system=3`、目录 0755/文件 0644、deflate 9，顶层目录 `mr-0.1.0-windows-x64/` 让解压不会把 134 个文件撒进当前目录。同一份构建两次打包逐字节相同（门禁段 ④）；跨构建不承诺，因为 PE 头带链接时间戳——实测同一份源码两次干净构建出同尺寸（8,989,220 B）不同 sha256 的 zip（`0e31a1c0…` 对 `345552fd…`）。
- **「干净机器」在本机只能近似，四条叠加**：静态 CRT + 零 DLL（包内唯一可执行文件是 `mr.exe`，导入表 11 个系统 DLL 钉成白名单）、解压到仓库之外（`%TEMP%\mr-m4-04-cleanroom\`）、工作目录换到包外、`SDL_*/VK_*/MR_*/VCPKG_*` 全清。臂的形状是**两对**：同一组参数（可见窗口、1280×720、40 帧、`--gpu-debug`、默认模型与默认后处理、`--screenshot` 绝对路径）先在构建树里跑一次、再在包里跑一次，截图逐字节相同；默认臂不传 `--driver`（断言 `GPU driver: vulkan` + `Shader format: SPIR-V`），显式臂 `--driver direct3d12`（断言 `DXIL`）。包内日志的 `Asset root:`/`Shader dir:` 全部指向解压目录，仓库路径按 Windows 与 POSIX 两种写法都 grep 不到。做不到的两件事登记在 §12 第 40 条：真正的无开发环境 Windows 机器（`vulkan-1.dll` 随显卡驱动提供，本机无法证伪）与关闭开发者模式下的 D3D12。
- **缺失输入的两条失败路径都是正面判据**：删 `shaders/` → import 阶段就 `SDL_LoadFile failed for …scene.vert.dxil` + `Failure class: TerminalInternal stage=import policy=terminate`、退出 1、账本 `0 live`（`created 0, released 0`）；删 `assets/` → 管线与天空/IBL 已建好后才在异步加载里失败（`Async load failed: …pbr_showcase.glb` + `Load failed: nothing to draw.`）、退出 1、`created 99, released 99` 后账本归零。两臂都在包的**副本**上做，解压原件不动。
- **DXIL 签名重估的产物是一条普查，不是签名**：`out/m4-04-dxil-census.py` 读包内 37 个容器，断言 `DXBC` 魔数、声明尺寸等于文件大小、有 `DXIL` part、无 `SIGN` part，并打印 part 直方图（实测 7 个：SFI0/ISG1/OSG1/PSV0/STAT/HASH/DXIL，37/37 同形）。结论与 M0-05 相同：**工具链里没有可用的签名路径**（`directx-dxc` 1.9 与 2026 的 `dxc.exe` 都不产 `SIGN` part；Authenticode 的 `signtool` 签 PE 不签 DXIL），D3D12 在关闭开发者模式的机器上仍未验证；默认路径是 Vulkan/SPIR-V，不受影响——这句必须进发布说明。
- **门禁 `out/m4-04-verify.sh` 是九段串行**：① 两配置干净构建（警告 0）+ CTest 5/5；② PE 身份 + 图标复现 + 两配置启动行；③ 打包两次（stage 树逐字节、134 的类别分解、零构建产物、74/27/30/1 与各自真源 `cmp`、孤儿缺席）；④ 两个 zip 逐字节 + 解压树等于 stage 树；⑤ 干净环境两后端各一对截图；⑥ 缺失输入两臂；⑦ DXIL 普查；⑧ 74 份产物对 M4-07 快照按名字取交集（0 变化、0 缺失、4 个孤儿无对应）；⑨ 内嵌完整 `out/m1-08-verify.sh` 链。**没有 freeze 通道**：门禁不录基线、不写快照，只在全部通过之后把验证过的 zip 复制到 `out/dist/`。
- **包内容与第三方声明的关系**：`docs/third-party-licenses.md` §6 要求「随二进制分发时附许可文本」，包内的 `LICENSES/` 30 份逐字镜像加包根那份声明恰好就是它要求的四项，M4-06 的门禁不需要改；包内资产 27 份比普查的 28 份少一份 `assets/models/external/.gitkeep`——那是占位文件不是资产。

### 5.32 CI 化：一个入口点、两份配置期派生文件、一个不是 YAML 解析器的检查器（M4-05，已实现）

设计决策表见清单「M4-05 CI 化」，验收数字见清单「M4-05 CI 化验收快照」，偏离登记在 §12 第 41 条。这一节只记录「托管 Windows runner 上每次提交都跑的那点事，凭什么与本机门禁是同一件事，以及它明确不管什么」。

- **一个入口点，两种调用者**：`tools/ci_windows.sh` 是唯一实现——workflow 调 `bash tools/ci_windows.sh`，本机门禁调 `bash tools/ci_windows.sh --config both --log-dir out/m4-05-ci-logs`，除日志目录外命令行相同。它只做四类无 GPU 判据：presets 两配置 configure/build（警告 0）、两配置 `ctest` 5/5、着色器普查 + 37 个 `.dxil` 容器用 `bin/mr_dxil_validate.exe --dxil <dxil.dll> --selftest` **当场复验**、`mr.exe --help` 冒烟（`src/app/main.cpp:824` 在 `SDL_Init` 之前返回，唯一不需要设备的运行期检查）。stdout 只打 `ci: <key>=<value>` 汇总行，细节在 `--log-dir` 下的逐步骤日志；末行 `ci: M4-05 CI: PASS|FAIL`，任一判据失败非零退出。（**2026-11-01 S3 后就地标注，本条记录不改写**：三点今天已经变了，且都不是 S3 造成的——① `ctest` 自 M7-00 S2 起是 **6/6**（第 6 项 `mr_capi`），`tools/ci_windows.sh:7` 的注释已是 6/6，只有本条的 prose 落后；② `.dxil` 容器自 M6-01 起是 **42** 份（84 产物的一半），本条的 37 是 M4-05 当时的数；③ `--help` 冒烟的早退点现居 `sample/app/main.cpp:848`（写作时的 `:824` 被后续里程碑推移，S3 的逐字节搬迁没有推移行号）。判据形状本身——四类无 GPU 判据、单一入口、`ci:` 前缀汇总行——不变。）
- **VS 环境靠 cmd 重入，不做变量回注**：发现顺序 `MR_VSDEVCMD` → `vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath` → `Program Files\Microsoft Visual Studio\*\*\Common7\Tools\VsDevCmd.bat` 取最新；生成一次性 `.bat`，在 `cmd` 里 `call VsDevCmd -arch=x64 -host_arch=x64`、置 `MR_VSDEV_READY=1`、再调回同一份脚本（`cmd //c`）。原因是 `ProgramFiles(x86)` 这类名字不是合法 bash 标识符，回注只能维护一份变量名白名单；让 cmd 直接继承没有这个洞。本机实测解析到 VS 18 Community。
- **产物清单与工具链路径由 CMake 派生，不由脚本猜**：配置期 `file(WRITE)` 两份纯派生物（`CMakeLists.txt:209-218`）——`<build>/shader-manifest.txt` 是 `MR_SHADER_OUTPUTS` 的 74 个文件名（`vertex→vert`/`fragment→frag` 的命名规则只在 CMake 里存在一份），`<build>/ci-info.txt` 是 `slangc=` 与 `dxil_dll=`（仅 WIN32）。普查器读清单而不是 glob 目录；`mr_dxil_validate` 的 `--dxil` 也取自 `ci-info.txt`，不猜 vcpkg 安装布局。两份文件不进包、不改任何编译/链接行。
- **普查器的失败面与「额外产物」口径**：`tools/ci_shader_census.py` 断言 74 行、37 `.dxil` + 37 `.spv`、每份存在且非空、stamp 不早于任何 `.dxil`（**只对 `.dxil`**：stamp 的依赖只有 DXIL 输出，同一 target 里的 `.spv` 可以晚于它），`--selftest` 在本进程内造夹具证明缺产物 / stamp 过期 / 清单行数不对 / 同变体缺一种格式都会被抓住；目录里未登记的 `.dxil`/`.spv` **只报告不失败**（本地 4 份退役 `ibl_env.*`），打印 `extra=<n>`。这条口径让同一个工具在全新 checkout（`extra=0`）与本机构建树（`extra=4`）上都能 PASS。
- **检查器不是 YAML 解析器**：`tools/check_ci_workflow.py`（纯标准库，不依赖 PyYAML）对 `ci.yml` 做 35 条文本不变量、对 `.gitattributes` 做 12 条行尾断言，并把 `--screenshot`/`m1-08-verify`/`ubuntu-`/`macos-`/`--driver` 列为禁止串。〔M4-02 起：60 条文本不变量，`ubuntu-` 移出禁止串、`macos-` 保留；Linux job 已接入，见 §5.34 与 §12 第 43 条。〕它证明的是「文件里该有的一样不少、不该有的一样没有」，不证明 YAML 语义或 GitHub 的解析结果——这是刻意的取舍：为它引入 PyYAML 等于给 CI 加一个第三方依赖，而真正的语义校验在 hosted 首跑里。
- **vcpkg 在 workflow 层，不在脚本里**：脚本不 clone、不联网，只要求 `VCPKG_ROOT` 下可执行；workflow 从 `vcpkg.json` 读 `builtin-baseline`、clone vcpkg 后 `git checkout <baseline>` 并 bootstrap（托管镜像自带的 vcpkg 不保证含该 commit），`VCPKG_BINARY_SOURCES=clear;filesystem,<workspace>/vcpkg-cache,readwrite` 指向 `actions/cache@v4` 缓存的文件系统二进制库（key 含 `hashFiles('vcpkg.json')`）。首次全量构建 Slang/DXC/SDL3/KTX/Draco 很慢（30–60 分钟量级，未在托管镜像实测），`timeout-minutes: 120` 是上限不是预期。
- **CI 合同里没有 GPU 臂**：像素、性能、长稳、打包、第三方声明全部留在本机 `out/*-verify.sh`——托管 runner 无 GPU，性能口径还要求「同机同驱动」（§12 第 39 条）。`--driver` 被检查器禁止出现在 workflow 里：CI 只跑默认驱动顺序，不钉后端。
- **门禁 `out/m4-05-verify.sh` 是六段串行**：① 静态（`bash -n` 逐文件、Python ast 解析、普查器 selftest、检查器、用法退出码 2）；② 端到端（`--config both`，逐配置 grep 六行汇总 + `ci: M4-05 CI: PASS`）；③ 普查器三负臂（临时夹具：缺产物 / stamp 过期 / 清单截短）；④ 检查器三负臂（篡改副本：删入口点 / 换 `ubuntu-latest` / 取消版本钉）；⑤ 74 份登记产物对 `out/m4-07-shader-md5.txt` 逐名 0 变化、未登记产物只许是那 4 份退役件；⑥ 内嵌完整 M1-08 链。**没有 freeze 通道**：本门禁不写任何基线。

### 5.33 发布说明与文档检查器：一份可机器核对的入口，以及它明确不验证的东西（M4-08，已实现）

设计决策表见清单「M4-08 文档与发布说明」，验收数字见清单「M4-08 文档与发布说明验收快照」，实施期更正与偏离登记在清单的「实施期实测更正」块与 §12 第 42 条。这一节只记录「发布说明是什么、检查器凭什么说它与磁盘一致，以及它不验证什么」。

- **发布说明是索引，不是副本**：`docs/release-notes.md` 只写可现场重算的数字与指向权威章节的指针——「发布物」表七个键（版本、包名、字节、sha256、文件、着色器、单元测试）全部由检查器从 `project(mr VERSION 0.1.0)`、`out/dist/*.zip` 的 `zipfile` 目录表与根 `CMakeLists.txt` 的 `add_test(` 计数重算后比对；正文里的性能数字**不重测**，只引用架构 §10 的实测值与日期并写明「不构成跨机器预算」。这样它的易腐面被压到最小：变旧时是那条 sha256 或那个文件数先失败，而不是某个悄悄漂移的毫秒。
- **检查器只证明「文档与磁盘一致」**：`tools/check_docs.py`（纯标准库，无第三方依赖）六条判据——相对链接解析、两份索引都链到发布说明、README 的 CLI 表逐 flag 出现在 `mr.exe --help`、发布物七键与现场一致、包内类别计数等于 M4-04 冻结、禁串与机器路径扫描。它**不渲染、不截图、不跑门禁**，也不校验锚点语义或帮助文本的反向覆盖（README 没写到的选项不算失败）：渲染正确性由 `out/m4-08-verify.sh` 段 ④ 的内嵌像素链背书，文档语义由人工评审。
- **机器路径的口径是「不新增」，不是「清零」**：文档里有 5 处有意的机器路径（构建文档的「本机环境」表与 §2 补充说明、清单里两条实测块与一条调查脚本路径），删掉等于改历史证据；检查器因此按「文件 → 字面路径 → 次数」钉住它们，多一处、换一个路径或在发布说明里出现即失败。扫描面是 `docs/` 的 6 份 Markdown 加根 README 共 7 份；未完成标记的规则行（一行同时含三个标记词）被当作规则陈述跳过。
- **负臂在副本上跑，仓库文件一个字节不动**：`--root` 覆盖让三个篡改臂（改错 sha256、插断链、插不存在的 flag）各在一份临时副本上失败，且断言「恰好 1 条 FAIL」——多于一条说明夹具复制不全、检查器在别处也红了，臂本身失去判据意义。`--selftest` 在进程内造临时夹具覆盖同一四类失败（断链、错 sha256、不存在的 flag、禁串），不需要仓库、不需要构建。
- **门禁 `out/m4-08-verify.sh` 是四段串行**：① 语法/静态（`bash -n`、Python ast 解析）+ 增量 Release 构建 + `--help` 冒烟（`options=70` 与发布说明的计数相等）；② 真实文件上的检查器与 `--selftest`；③ 三个外部负臂（干净副本 0 失败、三个篡改各恰好 1 失败）；④ 内嵌完整 `out/m1-08-verify.sh` 链。**没有 freeze 通道**：本门禁不写任何基线，也不改安装规则——发布说明不进 zip，那会改变 M4-04 冻结的 134 份与哈希，属作者决定。

### 5.34 Linux 支持：同一棵树、同一份 CI 脚本、只在本机冻结像素（M4-02，已实现）

设计决策表见清单「M4-02 Linux 支持（实施前冻结）」，验收数字见清单「M4-02 Linux 支持验收快照」，实施期发现与偏离登记在 §12 第 43 条。这一节只记录「Linux 上能编译、能运行、能被同一形状的门禁证明」由哪几块可验证的东西拼成，以及它明确不承诺什么。

- **七处可移植性修复 + 两处构建期发现**：`incident.cpp` 的 `__VERSION__` 分支（MSVC 之外的编译器也能过）、`CMakeLists.txt` 的 `/MAP` 只在 `if(MSVC)`、`format_targets` 先 `spv` 再按平台追加 `dxil`、`find_package(Ktx CONFIG)` 用真实包名、`AssetRegistry` 默认构造与带参构造拆分、`src/core/log.cpp` 的 `char clock[80]`、NDC 角点容差 `1.0e-3f`（`-O2` 下最差 1.09e-4）。两处构建期发现：Linux 上 `slangc -target dxil` 退出 0 但**不写文件**（所以 `CMakeLists.txt:129` 只在 Windows 追加 DXIL 目标，Linux 的普查是 `dxil=0 spv=37`），以及 `slangc` 必须按 **host 三元组**解析（`MR_HOST_TRIPLET`：WIN32→`x64-windows`，否则取 target triplet；原 HINTS 硬钉 `x64-windows` 在 Linux 上找不到工具）。
- **依赖闭包是 Windows 的子集**：`vcpkg.json` 拆成两条 platform 限定的 `sdl3` 条目、`directx-dxc` 只给 Windows、删掉 `"version>=": "3.4.2#1"` 钉；Linux 安装闭包 **13 包 = Windows 14 包减 `directx-dxc`**，版本逐个相同（清单快照列出）。`CMakePresets.json` 新增 `linux-base` 与 `x64-linux-{debug,release}`，构建目录落在 WSL 文件系统，不写回仓库工作树。
- **无头呈现用 lavapipe + Xvfb**：`tools/ci_linux.sh` 用 `xvfb-run -a -s "-screen 0 1280x720x24"` 起 `mr --driver vulkan --gpu-debug`，`VK_ICD_FILENAMES` 指向 lavapipe 的 `lvp_icd.x86_64.json`；判据是 `GPU driver: vulkan`、`Validation Error` 0 条、BMP 非空（3,686,538 B），随后 `--hidden --frames 60` 退出 0。像素只在 Linux 自己的冻结基线上比较（md5 `101ce95b37d1dc7d5b824375f79f121d`、1280×720、`llvmpipe (LLVM 17.0.6, 256 bits)`），**从不与 Windows 比**：DXIL 与 SPIR-V 是两条浮点管线（与 §10.14 的跨后端结论同向）。Mesa/LLVM 升级是重冻事件，不是放宽判据。
- **大小写语义钉文本、不钉退出码**：`CASE_KEY.GLTf` 在 Linux 上加载失败并打印 `ERROR: Async load failed: …: No such file or directory` 与 `ERROR: Load failed: nothing to draw.` 两行；冻结行写「`--screenshot` 即使失败也退出 0」，实测退出 1（M3-04 的失败分类生效），因此判据以文本为准、退出码按实测钉 1。小写对照 `case_key.gltf` 退出 0 且日志两行 registry 记录。夹具必须是 WSL 原生文件系统上的副本——DrvFs 折大小写，`/mnt/e` 上的 `.GLTf` 会绕过判据。
- **日志 sink 的两个边界先在 Linux 上露出来**：文件行被 `kRecentLogLineSize=256`（`src/core/log.h:53`）截断，WSL 的长路径会把 `No such file or directory` 切掉，所以大小写臂读 stdout 的完整 `ERROR:` 行；sink **跨会话追加**（M4-07 特性），每个臂跑前必须删 `.bmp/.log/.stdout`，否则计数类判据（registry 行、`[ERROR]` 行）会继承上一次会话。同一语义也咬了门禁自己：段 3 的 registry 行数每跑是 2（swap 提示 + 退出汇总），不是 1。
- **CI 是两个 job，不是「Windows 上假装支持 Linux」**：`.github/workflows/ci.yml` 的 `linux` job 钉 `ubuntu-24.04`（不跟 `latest` 漂），apt 装表 2 的包 → 从 `vcpkg.json` 取 baseline 并 clone/bootstrap → `actions/cache@v4`（key 带 `runner.os` 与 `hashFiles('vcpkg.json')`）→ `python tools/check_ci_workflow.py` → `bash tools/ci_linux.sh`。`tools/check_ci_workflow.py` 从 35 条升到 **60 条**文本不变量，**`ubuntu-` 不再是禁止串**（`macos-` 仍禁止，M4-03 未接）。普查器加 `--no-stamp`：Linux 没有 DXIL、没有验证器，`expect_dxil=0` 时跳过 stamp 的检查，74/37/37 的自检臂不变。
- **门禁 `out/m4-02-verify.sh` 是五段串行**：① 静态（14 条 grep/断言、4 个脚本 `bash -n`、Python ast、普查器 selftest、60 条检查器）；② Windows 干净重建 + 74 份登记产物对 M4-07 快照 `changed=0 missing=0`；③ Windows 大小写臂；④ `out/m4-02-linux-arm.sh`（13 包闭包、两配置 CI、SPIR-V 37/37、BMP 基线、同会话两跑确定性、大小写臂、`direct3d12`/`offscreen` 负臂）；⑤ 内嵌完整 M1-08 链。**没有 freeze 通道**：Linux 基线在冻结时已落盘，本门禁只比对、不重写；两个历史快照文件（M3-10/M3-11）一个字节未动。
- **明确不承诺**：与 Windows 逐字节相同的像素、Wayland 与真实桌面 compositor、Linux 性能/长稳预算（M3-10 口径是同机 Windows）、Linux 安装包、Linux 上的 DXIL、托管 CI 首跑（作者动作）。

### 5.35 macOS/Metal：设计冻结、Windows 半边实现、真机验证待 Apple 硬件（M4-03，未勾选）

设计冻结在清单「M4-03 macOS/Metal（实施前冻结）」，Windows 半边的验收证据是 `out/m4-03-verify-2026-10-31-pass.log`（末行 `M4-03 windows half: PASS`）。本机没有 Apple 硬件，真机日志 `M4-03 macos arm: PASS` 尚不存在，条目保持未勾选；这一节只记录「Windows 上能证明的那半边」由哪几块拼成，以及它明确不证明什么。

- **Apple 的产物口径只有 metallib**：`CMakeLists.txt:150-165` 的 `format_targets` 在 APPLE 上是 `metallib`（Windows 仍是 `dxil`+`spv`，其他平台只有 `spv`），`-fvk-use-entrypoint-name` 与 `-DMR_VULKAN` 只属于 SPIR-V 目标——Metal 的入口名由 metallib 自己保留，不需要 Vulkan 的改写。配置期两个 `FATAL_ERROR`（`CMakeLists.txt:90-104`）把 `xcrun` 缺失与「`xcrun --find metal` 找不到 Metal 编译器」从运行期黑屏提前到配置期，错误文本给 `xcode-select --install` 指引；没有 MSL-only 回退，缺工具链就是配置失败。
- **运行期只请求 METALLIB，BC7 探测决定 KTX2 开关**：`src/gpu/device.cpp:137-140` 的 `__APPLE__` 分支把 `requestedFormats` 钉成 `SDL_GPU_SHADERFORMAT_METALLIB`；`device.cpp:190-210` 的选择顺序里 METALLIB 先于 MSL（设备同时宣告两种格式时也必须选 metallib），Apple 分支的失败文本点名需要 metallib 产物。`device.cpp:220-226` 用 `SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER)` 探测 BC7，为 false 时打印 `KTX2: BC7 is not supported on this device; decoding to RGBA8.`；`sample/app/main.cpp:1028` 的 `rendererConfig.ktx2 = options.ktx2 && device.supportsBc7()`（本条写作时该语句在 `src/app/main.cpp:1015`；M7-00 S3 于 2026-11-01 把文件逐字节迁到 `sample/app/`、没有推移行号，今天的 `:1028` 是 M4-03 之后里程碑改动的结果）把「Apple Silicon 没有 BC 格式」变成加载期 RGBA8 回退而不是运行期采样失败。本机 GTX 1650 探测为 true，所以回退行在 Windows 上不可见——只有真机才能证明它。
- **Metal 前端代理是 34/38 直编 + 4 条行主序反证**：`out/m4-03-verify.sh` 段③ 用本机 `slangc -target metal` 逐源编译（只到 MSL，不调 Xcode 的下游编译器），38 个源里 34 个直编通过且 MSL 保留 `VSMain`/`PSMain`/`CSMain` 入口名、0 条 error 行；余下 4 个是蒙皮顶点变体 `scene_skin`/`scene_skin_morph`/`shadow_skin`/`shadow_skin_morph` 的 `vertex` 阶段，命中 Slang 2026.7.1 Metal 发射器的已知限制——`StructuredBuffer<float4x4>` 调色板 + `-matrix-layout-column-major` 抛 `error[E99997]: Slang compilation aborted due to an exception of class Slang::InternalError unexpected: Unknown addressspace encountered.`，同一份源改行主序即编译成功。门禁同时钉住一条三行最小复现（column-major 中止、row-major 通过），把责任归于发射器而不是本仓库；这 4 条是**允许清单**：Slang 修复后它们必须直编通过，届时这条检查会失败并要求删除豁免。没有为它改着色器——Windows/Linux 的 76 份产物必须逐字节不变。
- **Mac 臂与第三 job 都是从未执行的判据**：`out/m4-03-macos-arm.sh` 只接受 `uname -s` 为 Darwin 且 `uname -m` 为 arm64，跑 `arm64-macos-{debug,release}` 两预设的 configure/build（警告 0）、`ctest` 5/5 ×2、普查 `--expect-products 38 --expect-dxil 0 --expect-spv 0 --expect-metallib 38 --no-stamp`、`--driver metal` 截图只对 `out/m4-03-macos-baseline.txt`（首跑人工确认后 `--freeze`）、同会话两跑逐字节相同、`GPU driver: metal`/`Shader format: METALLIB` 断言、BC7 回退行、`--driver direct3d12` 负臂退出 1 与隐藏窗 60 帧，末行 `M4-03 macos arm: PASS`；`tools/ci_macos.sh` 是托管第三 job 的入口（两配置构建 + `ctest` + 38 份 metallib 普查 + `--help`，无渲染冒烟，末行 `ci: M4-03 macOS CI: PASS`）。两条都从未运行。
- **CI 检查器升到三 job**：`tools/check_ci_workflow.py` 从 60 条升到 **81 条**文本不变量 + 12 条行尾断言，job 表钉 `windows-latest`/`ubuntu-24.04`/`macos-14` 与三个入口脚本，`macos-` 移出禁止串（runner 版本由 job 表钉住，而不是靠禁止字符串）；每个 job 都要求数值 `timeout-minutes`。检查器只证明 workflow 的形状，不证明 macOS 镜像上的构建能过。
- **门禁 `out/m4-03-verify.sh` 是四段串行**：① 静态不变量（APPLE 分支与 metallib 目标、Xcode 探测、BC7 探测调用、`vcpkg.json` 的 osx `sdl3` 条目、`macos-base` 预设、两个 Mac 脚本 `bash -n`、普查器 selftest、三 job 检查器、钉驱动规则含 `metal`）；② Windows 回归（两配置干净构建警告 0、`ctest` 5/5 ×2、76 份产物对 `out/m5-04-shader-md5.txt` 0 变化、`--help` 冒烟）；③ Metal 前端代理；④ 内嵌完整 `out/m1-08-verify.sh` 链。末行 `M4-03 windows half: PASS`；**没有 `--freeze`**，不写任何像素基线。静态钉驱动检查的 `DRIVER_LITERAL` 加了 `metal`、可变驱动白名单由 `m4-01-*` 扩到 `{m4-01,m4-03}-*`，改后整跑 `out/m4-09-verify.sh` 复绿（`out/m4-09-verify-2026-10-31-run2-pass.log`，两臂长稳各 39,000 帧 / 650.81 s 与 667.99 s、链内 288 条 `GPU driver: direct3d12`、M3-09 直跑 `baselines: 16/16 identical`，盘存 39 行/94 站点不变，新脚本不计入历史行）。
- **计数漂移**：冻结设计写 37 源/37 份 metallib，M5-03 新增 `transmission.frag` 后现树是 38 个源、Windows 76 份产物（38 DXIL + 38 SPIR-V），Mac 目标是 38 份 metallib；普查与检查器都按 38 钉，按 37 写的地方会失败。
- **勾选规则**：`M4-03 windows half: PASS` **不足以**勾选条目——必须同时存在真机 `M4-03 macos arm: PASS` 日志（含 Mac 基线文件）与三 job 结构检查器绿。在那之前文档状态一律写「设计已冻结、Windows 半边已实现，真机验证待 Apple 硬件」，不得写「已支持」。
- **明确不承诺**：Intel Mac 与通用二进制、MoltenVK/Vulkan-on-Metal（macOS 不提供 `--driver vulkan`）、macOS 安装包/签名/公证/App bundle、macOS 性能与长稳预算、Metal 验证层的文本判据（SDL Metal 不产出 `Validation Error` 行）、MSL-only 回退构建、托管 macOS runner 首跑（作者动作）、与 Windows/Linux 逐像素相等。

### 5.36 材质着色扩展：unlit、IOR 与 specular（M5-01，已实现）

这一节记录「按 Khronos 公式把三种材质着色扩展接进同一条前向管线，同时让未启用扩展的资产保持逐字节不变」由哪几块拼成。

- **范围与新槽位**：只支持 `KHR_materials_unlit`、`KHR_materials_ior`、`KHR_materials_specular`，三者进入 `extensionsRequired` 白名单；clearcoat/sheen/anisotropy/iridescence/transmission/volume 等仍按「used=警告、required=失败」处理（clearcoat/sheen/anisotropy/iridescence 由 M5-02 的 §5.37 补齐，transmission/volume 由 M5-03 的 §5.38 补齐）。材质纹理槽从 5 增至 7：槽 5 = specular（线性，A 通道为强度）、槽 6 = specularColor（sRGB，RGB），`KHR_texture_transform` 对两者同样生效，因此 `SceneMaterialPS.uvTransformA/B` 从 `[5]` 扩到 `[7]`、结构从 224 B 增至 320 B，scene/OIT 片元从 9 个采样器槽增至 11（shadow 仍只绑 baseColor）。
- **导入**：`unlit` 按对象存在性判断；`ior` 缺省 1.5，必须有限且为 0 或 ≥1（0 是规范的 specular-glossiness 兼容值，`((0−1)/(0+1))² = 1`）；`specularFactor` 缺省 1、有限且 ∈ [0,1]；`specularColorFactor` 缺省 (1,1,1)、三个有限非负数（允许 >1，着色端先与纹理相乘再 clamp）；两张新纹理沿用核心 textureInfo 的 UV 变换、texCoord 与索引校验，越界索引与畸形变换让加载失败并点名材质。`unlit` 与 ior/specular 并存时按规范以 unlit 为准并 warning 一次。
- **着色**：`dielectricIor = ((ior−1)/(ior+1))²`；`dielectricF0 = min(dielectricIor · specularColor, 1) · specular`；`dielectricF90 = specular`；再与金属项合成 `f0 = lerp(dielectricF0, baseColor, metallic)`、`f90 = lerp(dielectricF90, 1, metallic)`，金属保持自己的 f0 与 f90 = 1。直接光与 punctual 循环用 `fresnelSchlickF90`，漫反射权重取 `(1 − maxComponent(fresnel)) · (1 − metallic)`（RGB 能量守恒按最大通道）；IBL 用 `fresnelSchlickRoughnessF90`，环境镜面为 `prefiltered · (f0·A + f90·B)`，环境漫反射沿用同一最大通道口径；无 IBL 的半球回退沿用已算出的 `diffuseWeight` 与新的 f0/f90。
- **unlit 顺序**：先做 alphaMask `discard`，再让 `--debug-view normals/material` 生效，最后返回 `baseColor.rgb/a`——无光照材质仍投射 MASK 阴影、仍被调试视图替换，但不采样 emissive、不参与任何光照。
- **默认路径不变**：三个开关放在 `extensionParams.z` 的浮点位域（bit0 unlit、bit1 ior、bit2 specular），着色端 `uint(x + 0.5)` 还原。关闭时不进入任何新分支，默认金属度-粗糙度路径的指令序列与 M4 相同；代价是结构变大让 `scene.frag`/`oit.frag`/`shadow.frag` 的 DXIL 与 SPIR-V 六份产物重编译（shadow 只读 baseColor，纯因 uniform 偏移）。新累积快照 `out/m5-01-shader-md5.txt`（78 行，含 4 份退役 `ibl_env.*`）与六份旧→新哈希 `out/m5-01-shader-delta.txt` 记录这次重钉，`out/m4-01`/`m4-07`/`m3-11` 等历史快照文件一个字节未动。
- **验收**：`material_shading_showcase.glb`（地面 + 8 个球：Plain、Unlit、Air 1.0、Water 1.33、Diamond 2.42、No specular、tinted ruby specular、Combined）在两后端截图正常；`material_shading_extensions.glb` 的 7 个材质在 `mr_gltf` 里逐字段核对（默认值、UV 变换、图像槽独立、required 清单），六个负向夹具逐一失败并给出材质/字段名。十二份历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节一致，证明扩展关闭时的默认画面没有移动；SPIR-V 的 39 行普查表 `--check` PASS。

坑点：`specularColor` 纹理是 sRGB、`specular` 纹理是线性且强度取 A 通道，两者不能互换；`f0` 的 clamp 必须发生在乘 `specularFactor` 之前，否则 `specularColorFactor > 1` 会反射超过入射能量；f90 只影响直接光与 IBL 的 Fresnel 尾部，漫反射权重必须用最大通道而不是逐通道相乘，否则 RGB f0 会破坏能量守恒；shadow 片元共享 `SceneMaterialPS`，每次扩结构都会连带重编译阴影产物，md5 段的预期变化是六份而不是四份。

### 5.37 材质层扩展：clearcoat、sheen、anisotropy 与 iridescence（M5-02，已实现）

这一节记录「把四个 Khronos 材质层扩展接进同一条前向管线、只加 5 张图恰好用满 16 个采样器、未启用扩展的资产逐字节不变」由哪几块拼成。完整决策表、验证矩阵与风险清单在清单「M5-02 材质层扩展（2026-10-30，实施前冻结）」，验收数字见清单「M5-02 材质层扩展验收快照」，实施期发现与偏离登记在 §12 第 46 条。

- **采样器预算先于一切**：SDL_gpu 每阶段最多 16 个采样器（`MAX_TEXTURE_SAMPLERS_PER_STAGE == 16`，编译期断言钉死，D3D12 的片元采样器句柄数组按它定长，边界判断为 `>`）。M5-02 把 scene/OIT 片元恰好用满：槽 0..11 材质、槽 12 阴影、槽 13..15 IBL。四个扩展完整需要 8 张新图（19 个）不可行，因此只加 5 张——`clearcoatTexture`、`clearcoatNormalTexture`、`sheenColorTexture`、`anisotropyTexture`、`iridescenceThicknessTexture`；`clearcoatRoughnessTexture`、`sheenRoughnessTexture`、`iridescenceTexture` 三张仍解析与校验（textureInfo/索引/texCoord/UV 变换，畸形输入点名材质失败），但不绑定、不上传，按规范「贴图缺席」的因子语义着色并 warning。这不是遗漏，而是把能力边界写死：再加任何材质贴图都必须改设计（变体、图集或让出现有槽）。
- **布局**：材质纹理槽 7→12；`SceneMaterialPS` 320→544 B，在 `extensionParams` 之后追加 `clearcoatParams`、`sheenParams`、`anisotropyParams`、`iridescenceParams` 四个 float4（偏移 96/112/128/144），`uvTransformA/B` 从 `[7]` 扩到 `[12]`（偏移 160/352）；开关位扩到 bit3..6（clearcoat/sheen/anisotropy/iridescence）。四组参数分别携带因子/粗糙度/法线缩放/法线 UV 变换标志、sheen 颜色与粗糙度、各向异性强度/旋转/是否有方向图/方向图 UV 变换标志、iridescence 因子/IOR/厚度上下限；C++ 与 Slang 两侧定义处都留大小与偏移断言。
- **导入**：四者进入 `extensionsRequired` 白名单；`clearcoatFactor`/`clearcoatRoughnessFactor` 缺省 0、∈[0,1]，`clearcoatNormalTexture.scale` 缺省 1；`sheenColorFactor` 缺省 (0,0,0)、三个有限非负数，`sheenRoughnessFactor` 缺省 0、∈[0,1]；`anisotropyStrength` 缺省 0、∈[0,1]，`anisotropyRotation` 缺省 0；`iridescenceFactor` 缺省 0、∈[0,1]，`iridescenceIor` 缺省 1.3 且 ≥1，厚度上下限缺省 100/400 nm、有限非负（不要求 min ≤ max）；五张受支持图沿用核心 textureInfo 的索引/texCoord/UV 变换校验。`unlit` 与四者并存按规范以 unlit 为准并 warning 一次。
- **着色与合成**：clearcoat 是独立的电介质 GGX 瓣（f0 = 0.04、自己的法线默认等于几何法线、自己的粗糙度 clamp 到 0.04）；基底与 sheen 先乘 `1 − coatFactor·F_c(NdotV)` 再叠加 coat 的环境与直接项。sheen 是加性的 Estevez–Kulla/Charlie 瓣，`F_s = color + (1−color)(1−LdotH)^5`，环境用同粗糙度的预过滤立方图与 BRDF LUT。anisotropy 用 `aspect = sqrt(1−0.9·strength)` 拉伸 GGX 的 `alphaT/alphaB`，`V` 取 Filament 的 height-correlated 形式（已含 `1/(4NdotV NdotL)`），只改直接光镜面，IBL 仍各向同性。iridescence 用 610/550/460 nm 三个波长的 Airy 薄膜反射在 `NdotV` 上 lerp 基底 Fresnel，厚度 `lerp(min,max,thicknessTexture.g)`；`nBase` 由 f0 反推并把 f0 clamp 到 0.99 避免除零，TIR 时取 `cosθ = 0` 近似；只影响基底，不影响 coat 与 sheen。合成顺序是「基底 direct（含 sheen）→ coat 衰减 → coat direct；基底 ambient（含 sheen env）→ coat 衰减 → coat ambient；最后乘 occlusion」，emissive 不受任何层影响。
- **默认路径不变靠拆分实现**：四个开关的激活判据是「开关位 && 因子/颜色/强度 > 0」，全 false 的材质与 plain 逐字节相同（单球 A/B 的 0 像素判据）。但**只把层语句内联进 `shadeScene` 不够**：D3D12 驱动对等价指令的调度敏感，M5-02 的层代码会让 `pbr` 冻结基线在 (645,342) 偏一个像素（蓝通道 +1 LSB）。最终结构是 `shadeSceneLayered(input, baseColor, extensionFlags)` 独占全部层着色（含自己的 debug-view/unlit 早退），`shadeScene` 保持 M5-01 的函数体原样，只在 `extensionFlags` 计算之后加一条路由分支——未置位材质不进入新函数，DXIL 指令序与 M5-01 相同。两种路由点（`extensionFlags` 之后 / unlit 之后）实测都是 0 像素差，取前者；`[noinline]` 与内联调用都不可行：前者让 Slang+DXIL 产出非法 DXIL（dxc 报「vector type `<2 x float>` is not allowed」），后者正是上述 1 像素回归的来源。
- **代价与重钉**：`SceneMaterialPS` 变大让 `scene`/`oit`/`shadow` 的 DXIL 与 SPIR-V 六份产物重编译（shadow 只读 baseColor，纯因 uniform 偏移）；新累积快照 `out/m5-02-shader-md5.txt`（78 行，含 4 份退役 `ibl_env.*`）与六份旧→新哈希 `out/m5-02-shader-delta.txt` 记录这次重钉，历史快照文件一个字节未动；`out/m4-01-spv-expected.txt` 的 `scene.frag.spv`/`oit.frag.spv` 两行就地改为 16 个 combined + 3 个 UBO。
- **验收**：`material_layers_showcase.glb`（地面 + 8 球：Plain、Clearcoat gloss、Clearcoat rough、Sheen、Anisotropy、Iridescence、Coated fabric、Full layered，9 材质 / 8 图）在两后端截图正常；`material_layers_extensions.glb` 的 8 材质在 `mr_gltf` 里逐字段核对，10 个 `material_bad_*` 负向夹具逐一失败并点名材质/字段。十二份历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节一致；单球 A/B 的 off/flat/textured 三臂对 plain 全部 0 像素，on 臂分别改变 307,542 / 309,439 / 64,084 / 298,124 像素（clearcoat / sheen / anisotropy / iridescence），「四扩展全开 + 全零因子 + 八张图」也 0 像素。

坑点：`clearcoatNormalTexture` 的切线帧必须取自基础法线 UV 变换之前的 raw 帧，否则两个 `KHR_texture_transform` 会叠加；`iridescence` 的 `nBase` 由 f0 反推，f0 = 1 会除零，必须 clamp 到 0.99，`sin²θ > 1` 的 TIR 分支只能取 `cosθ = 0` 作近似；sheen 的 Charlie 分布在 roughness → 0 时发散，粗糙度下限钉 0.07；各向异性的 `V` 是 Filament 的 height-correlated 形式（已含 `1/(4NdotV NdotL)`），不能再乘一次 `4NdotV NdotL`；四层着色必须留在独立函数里，任何内联都会让未启用扩展资产的 DXIL 指令序漂移。

### 5.38 透射材质：transmission 与 volume（M5-03，已实现）

这一节记录「把屏幕空间折射与体积衰减接进前向管线、又不让现有 74 份着色器产物变一个字节」由哪几块拼成。设计决策表见清单「M5-03 透射材质（2026-10-30，实施前冻结）」，验收数字见清单「M5-03 透射材质验收快照」，实施期发现与偏离登记在 §12 第 47 条。〔M5-04 起该通道扩到 16 个采样器、`TransmissionPS` 272 B，见 §5.39；本节保留 M5-03 时代的形态。〕

- **采样器预算再一次先于一切**：16 个片元采样器已被 scene/OIT 用满（12 材质 + shadow@12 + IBL@13..15），而透射着色还需要背景色、透射图与厚度图。因此没有扩现有 shader，而是新建只服务透射面的 `transmission.frag`：14 个采样器（材质 0..6 = 核心 5 张 + specular/specularColor，7 = transmission，8 = thickness，9 = sceneColor，10 = shadow，11..13 = IBL）与 4 个 UBO（frame、SceneMaterialPS、lights、TransmissionPS），SPIR-V 侧因此是 set2 的 14 个 combined + set3 的 4 个 uniform。clearcoat/sheen/anisotropy/iridescence 四层在透射通道里不采样，import 时对「透射 + 四层」的组合 warning 一次，登记为能力边界。
- **布局冻结是「默认不变」的核心**：`SceneMaterialPS` 保持 544 B、`mr_shared.slang` 与 `scene_shade.slang` 一字不改——透射/厚度两张图的 UV 变换放进新的 176 B `TransmissionPS`（`viewProjection` 64 B、`screenParams`、`transmissionParams`、`attenuationColor` 三个 float4，四组 UV 变换落在 64..160，8 个字段全部有 `static_assert` 钉住）。代价是本里程碑的产物变化只有新增 `transmission.frag.dxil/.spv` 两份；收益是现有 74 份产物的哈希逐字节不变（门禁段③：`delta rows: 2`、`M5-02 -> M5-03` 只多这两份、其余 78 行相同），D3D12 指令序没有漂移的入口（§5.37 的 1 像素教训）。
- **一次拷贝把「透射前的颜色」变成可采样输入**：MSAA 主通道用 `STOREOP_RESOLVE_AND_STORE` 把解析结果同时留在 `msaaColor` 与 `hdrColor` 上，深度按 OIT/透射的需要 `STORE`；`EndRenderPass` 之后、透射 pass 之前用 `SDL_BlitGPUTexture` 把 1× `hdrColor` 拷进每槽的 `sceneColorCopy`（RGBA16F、`COLOR_TARGET|SAMPLER`，`--no-transmission` 时不分配）。透射通道再渲染回 `msaaColor`（LOAD，结束时 `RESOLVE` 到 `hdrColor`）或 1× 的 `hdrColor`（LOAD/STORE），所以 bloom/tonemap/截图对 `hdrColor` 的取用完全不变。`mip.cpp` 的「blit 不可用」只针对 mip 级目标，全尺寸拷贝不受影响。
- **通道位置与桶**：透射在主通道之后、OIT 之前，单颜色目标、无混合（整像素替换）、深度测试 LESS 且**写深度**；透射桶按近→远排序且不合并实例，让「最近一层玻璃胜出」是确定的，代价是每像素只保留一层、并遮挡其后的 OIT 混合面。只有 `transmissionFactor × 贴图 > 0` 且非 unlit、非 BLEND 的材质进入透射桶（BLEND 仍由 OIT 处理并在 import 时 warning，unlit 按不透明处理）；`--no-transmission`、`--debug-view normals|material` 与 `--shadow-map-debug` 关闭整条通道并把透射面送回不透明桶。`BatchPipeline::Transmission` 追加在 `Oit` 之后，既有 24 个管线槽位索引不变、总数 24→32；只有场景里真的有透射材质时才创建那 8 条（4 变体 × 2 双面性）；`sceneColorCopy` 在通道启用时每帧槽各一张，`--no-transmission` 时不分配。
- **折射与体积是屏幕空间近似**：`eta = 1/max(ior,1)`、`refract(−V,N,eta)`，全反射时直通；`thickness = thicknessFactor × thicknessTexture.g`，命中点 `P + R·thickness` 投影后 `uv = (ndc.x,−ndc.y)·0.5+0.5`，出界或落在相机后方回退本像素；背景按 `roughness × 8 px` 做 5 tap 十字模糊（中心 0.4、四向各 0.15）。体积项只在厚度非零且 `attenuationDistance` 有限时把 `attenuationColor^(thickness/attenuationDistance)` 乘在背景上（底数先 clamp 到 1e-4）。着色沿用 M5-01 的 ior/specular f0/f90：漫反射乘 `(1−T)`，镜面不变，透射项为 `sceneColor·T·baseColor·(1−maxComponent(F))·attenuation` 且**不乘 occlusion**（它来自表面背后），最后加 emissive 并整像素替换；`--shadow-debug` 在该通道里同样输出阴影因子灰度。着色器头显式说明：数学辅助函数**故意复制**而不是 include `scene_shade.slang`，因为共享 include 会改 `scene.frag` 的预处理文本与 DXIL，而全部历史像素基线都是在那一份指令流下录的。
- **明确不承诺**：背面厚度预通道与真实薄壁封闭体、透射面之间的多层折射、焦散与彩色阴影、混合表面作为折射源/目标、四层扩展在透射面上的叠加、`KHR_materials_diffuse_transmission`/`dispersion`（由 M5-04 的 §5.39 接手）、UV1、Metal/macOS（M4-03 冻结）。验收结果：12 条历史像素臂逐字节不变（证明没有透射的资产没动）、单球 A/B 的 2 对 0 像素 + 5 对非 0 像素矩阵（证明路由与每个参数真的生效）、两后端 showcase 各 1280×720 与 SPIR-V 40 行普查 PASS（证明两套绑定布局都成立）、`--msaa 1` 臂 1280×720（证明不走多采样分支时通道仍成立）。

坑点：`sceneColorCopy` 与 `hdrColor` 不能在同一 pass 里既采样又解析，拷贝必须发生在两个 pass 之间；`RESOLVE_AND_STORE` 不是默认值，漏掉它会让透射通道读到已丢弃的 MSAA 内容或空颜色；blit 必须传 `LOADOP_DONT_CARE` 且 `cycle=false`，否则每帧多一次无谓的清屏或回卷；透射管线的 `pipelineKindFor` 必须区分 `Transmission` 与 `Opaque`，否则缓存键会把两个不同的片元着色器当成同一条管线；`ior = 0` 必须被 `max(ior,1)` 吃掉，否则 `refract` 的 `eta` 为无穷；`attenuationColor` 的幂运算要先 clamp 底数，纯黑玻璃否则 `log2(0)` 产 NaN。

### 5.39 扩散透射与色散：diffuse transmission 与 dispersion（M5-04，已实现）

这一节记录「把 `KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion` 接进 M5-03 的透射通道、把 16 个采样器恰好用满、只重钉 `transmission.frag` 两份产物」由哪几块拼成。设计决策表见清单「M5-04 材质扩散透射与色散（2026-10-30，实施前冻结）」，验收数字见清单「M5-04 材质扩散透射与色散验收快照」，实施期发现与偏离登记在 §12 第 48 条。

- **采样器预算的最后两个槽**：透射片元在 M5-03 是 14 个采样器（0..6 材质、7 transmission、8 thickness、9 sceneColor、10 shadow、11..13 IBL），本项把剩余两个给扩散透射：9 = `diffuseTransmissionTexture`（线性，读 A）、10 = `diffuseTransmissionColorTexture`（sRGB，读 RGB），sceneColor/shadow/IBL 顺移到 11/12/13..15。`kTransmissionFragmentSamplers` 14→16、`kMaterialBindingSlots` 14→16（14 = diffuseTransmission、15 = diffuseTransmissionColor），尾段仍是五槽但从槽 11 起，每批次绑定 9→11 槽。scene/OIT/shadow 的 16 槽布局不动，四层材质图仍不在透射通道参与；透射片元此后没有任何空余采样器。
- **扩散透射复用同一条通道**：`materialDiffuseTransmissive = hasDiffuseTransmission && diffuseTransmissionFactor > 0 && !unlit && alphaMode != Blend && !materialTransmissive`，与镜面透射图元同进 `BatchPipeline::Transmission` 桶（近→远、写深度、整像素替换）；CPU 把同一个谓词写进 `TransmissionPS.diffuseParams.z`，`diffuseParams.w` 则是「镜面透射 + volume + dispersion > 0」的色散开关。`TransmissionPS` 176→272 B，新增 `diffuseParams`、`diffuseColor` 与两组 UV 变换，C++/Slang 两侧都有大小与偏移断言。扩散模式不折射、不读 thickness/volume：`diffuseTransmission = factor × 纹理 A`、`diffuseColor = colorFactor × 纹理 RGB`，背景按本像素 uv 做与折射相同的 5 tap 十字（roughness 展宽），透射项 `= background × diffuseT × diffuseColor × (1−maxComponent(F)) × (1−metallic)`，**不乘 occlusion、不乘 attenuation**；直接/环境漫反射乘 `(1−diffuseT)`，镜面与 emissive 不变。M5-03 的 `(1−T)` 因此统一成 `diffuseScale`，两种模式只差这一个因子与背景来源。
- **色散只在镜面透射路径、只在 volume 生效时开**：`halfSpread = (max(ior,1)−1) × 0.025 × dispersion`，三个 IOR 为 `ior ∓ halfSpread`；逐通道 `refract`（全反射直通）、同一 thickness 命中点投影与出界回退，各自做 5 tap 十字后取 R 通道的 R、G 通道的 G、B 通道的 B 拼成背景，再乘与 M5-03 相同的 `T·(1−maxComponent(F))·baseColor·attenuation`。`dispersion = 0` 或标志未置位时逐句走 M5-03 的单次折射路径。IOR 取 `KHR_materials_ior`（缺省 1.5，`0` 的兼容值被 `max(ior,1)` 吃掉），体积衰减仍用中心厚度、不逐通道算光程。
- **覆盖规则与降级**：`KHR_materials_transmission` 的有效因子 >0 覆盖扩散透射（import warning 一次）；`dispersion` 需要 transmission 的有效因子与 volume，缺任一则 import warning 并忽略；unlit/BLEND 各自 warning 并让扩散/色散失效；`--no-transmission`、`--debug-view normals|material`、`--shadow-map-debug` 关闭整条通道时，扩散透射图元与镜面透射图元一样回落到不透明桶——因此「通道开 + factor 0 + 双图」与「通道关」都能作为 A/B 的 0 像素基线。
- **产物重钉与门禁演进**：没有新增入口，产物仍 76 份，但 `transmission.frag.{dxil,spv}` 两份必然重钉；新累积快照 `out/m5-04-shader-md5.txt`（80 行 = 76 现役 + 4 退役）与 `out/m5-04-shader-delta.txt`（2 行 old→new）记录。16 个历史门禁脚本改读 m5-04 快照；m5-03 的 delta 校验改读 m5-03 时代快照并新增「恰好这两份移动、其余 78 行相同」的反向断言（live 对最新快照、历史对时代记录）；m5-01/m5-02 钉的六份产物没动，不受影响；`out/m4-01-spv-expected.txt` 的 transmission 行就地改为 16 个 combined + 4 个 UBO，仍 40 行。
- **明确不承诺**：多次散射/能量补偿、逐通道体积光程、焦散与彩色阴影、背面厚度预通道、透射面之间的多层折射、OIT 表面参与、M5-02 四层在透射/扩散面上的叠加、UV1、per-instance 材质覆盖、Metal/macOS（M4-03 冻结）。验收结果：12 条历史像素臂逐字节不变（证明不含新扩展的资产没动）；单球 A/B 的 3 对 0 像素（factor 0、transmission 覆盖、通道关）与 4 对非 0 像素（on 309,632 px / 最大差 114、color 305,712 / 53、roughness 256,916 / 94、dispersion 64,633 / 1，证明路由与每个参数真的生效）；两后端 showcase 各 1280×720 与 SPIR-V 40 行普查 PASS；`--msaa 1` 臂 1280×720。门禁 `M5-04 verify: PASS`（exit 0），日志与截图归档在 `out/m5-04-gate/`。

坑点：16 个采样器一个不剩，任何新材质图都必须先改架构；扩散模式要替换**所有** `(1 − transmission)` 的位置（直接光、点光、IBL、半球环境光），漏一处就会给扩散项漏能量；扩散背景不能乘 occlusion/attenuation；`diffuseTransmissionColorTexture` 是 sRGB，默认纹理必须用白 sRGB 而不是白线性，`diffuseTransmissionTexture` 读 A 通道而不是 R；色散分支要保证 dispersion = 0 时逐句走旧路径；m5-03 门禁的 delta 段不改读时代快照会在本轮必红——因此 m5-03 的重钉断言改读 `out/m5-03-shader-md5.txt`，另加「恰好这两份移动、其余 78 行相同」的反向断言。

### 5.40 KHR_mesh_quantization 量化网格导入（M5-05，已实现）

这一节记录「按规范接受量化网格、同时把非 FLOAT 属性的合法性收敛成一张可核对的表，又不让 76 份着色器产物移动一个字节」由哪几块拼成。设计决策表见清单「M5-05 KHR_mesh_quantization 量化网格导入（2026-10-30，实施前冻结）」，验收数字见清单「M5-05 量化网格导入验收快照」，实施期发现与偏离登记在 §12 第 49 条。

- **纯导入项**：不改 `shaders/`、不改 `src/render/`，76 份现役产物逐字节不变（0 重钉，门禁对 `out/m5-04-shader-md5.txt` 0 变化），管线槽仍 32，无新 CLI。量化只影响 `asset::Scene` 的顶点字节与 `AccessorDecoder` 的调用方式，渲染侧看到的仍是同一种 `float` 规范顶点。
- **扩展接受与声明检测**：`KHR_mesh_quantization` 进入 `supportedRequiredExtension`（required 接受，other 扩展语义不变）。规范要求用量化属性的文件必须把扩展列进 `extensionsRequired`（原文「the extension is not optional」）；实现按 `declared = extensionsUsed ∪ extensionsRequired` 判定，只在 used 声明但确实用到量化 accessor 时**接受并 warning 一次**（宽松解释，登记为解释性偏离），完全未声明却在基属性上出现非核心类型组合时加载失败并点名缺失的扩展（morph 增量维持既有「丢目标/属性 + warning」回退）。未用到量化属性时没有任何新日志。导入完成后一行摘要：`KHR_mesh_quantization: N primitive(s) | POSITION a, NORMAL b, TANGENT c, TEXCOORD_0 d | morph deltas m`。
- **属性类型表是唯一真源**：现状的类型校验不一致（POSITION 只接受无符号整型或 FLOAT，NORMAL/TANGENT/TEXCOORD_0/COLOR_0 完全不校验，morph 增量强制 FLOAT），本项把它换成一张按（属性, componentType, normalized, declared）判真的辅助函数，五类基属性在**几何缓存命中之前**统一校验（同一 mesh 被多节点引用时不会因为缓存命中跳过校验），错误点名属性与缺失扩展。规范的类型表与核心类型的并集：

| 属性 | 核心允许（无扩展） | `KHR_mesh_quantization` 追加 |
| --- | --- | --- |
| `POSITION` VEC3 | FLOAT（非归一化） | BYTE / UBYTE / SHORT / USHORT，归一化与非归一化均可 |
| `NORMAL` VEC3 | FLOAT（非归一化） | BYTE / SHORT，必须归一化 |
| `TANGENT` VEC4 | FLOAT（非归一化） | BYTE / SHORT，必须归一化 |
| `TEXCOORD_0` VEC2 | FLOAT（非归一化）、UBYTE / USHORT（归一化） | BYTE / UBYTE / SHORT / USHORT 的全部八种整数组合 |
| `COLOR_0` | FLOAT（非归一化）、UBYTE / USHORT（归一化） | 不扩展（扩展不改变 COLOR/WEIGHTS/JOINTS） |
| `JOINTS_0` / `WEIGHTS_0` | 无符号整型 / 归一化无符号整型（M3-02 规则） | 不变 |
| morph `POSITION` VEC3 | FLOAT（非归一化） | BYTE / SHORT，归一化与非归一化均可 |
| morph `NORMAL` / `TANGENT` VEC3 | FLOAT（非归一化） | BYTE / SHORT，必须归一化 |

- **解码复用既有实现**：`AccessorDecoder::decode()` 的四条归一化公式（`max(c/127,−1)`、`c/255`、`max(c/32767,−1)`、`c/65535`）与规范逐字一致，本项不重写解码；非归一化整型按「原始整数即数值」返回（UV `2` → `2.0`，POSITION 由节点变换解量化）。morph 增量是唯一的行为改动：`appendMorphGeometry` 从读 `raw` 改为读 `decode(raw)`，既有 FLOAT 非归一化增量的 decode 是恒等，因此对现有资产逐字节中性。法线/切线解码后按既有逻辑重归一化（规范明确量化后不必是单位长），TANGENT 的 w 用解码后的符号。
- **解量化变换全部由资产表达**：非蒙皮 POSITION 用节点变换（可加叶子节点做缩放/平移），蒙皮 POSITION 用 `inverseBindMatrices`，TEXCOORD 用 `KHR_texture_transform` 的 offset/scale——导入器只按既有路径应用世界矩阵/调色板/逐槽 UV 变换，不新增任何变换代码。accessor 的 `min`/`max` 按规范也是量化值，本项目不读它们：局部 AABB 一直由解码后的 POSITION 计算（§6.2/§7 的旧措辞在本项更正），本项用测试钉住。
- **Draco 组合仍不支持**：`KHR_draco_mesh_compression` 映射到的 accessor 必须是 FLOAT 且非归一化，否则整份加载失败并说明「Draco 属性必须 FLOAT，量化 accessor 不与 Draco 组合」。这与 §13 的既有范围外声明一致；Draco 的属性重排本来就只承诺「三角形集合 + 属性值」等价，再叠加量化位宽会让误差来源不可分离。
- **明确不承诺**：UV1、`EXT_meshopt_compression`、量化 COLOR/WEIGHTS（规范未扩展）、自定义属性（`_CUSTOM`）的量化、编码端支持、非 4 字节对齐的紧凑布局校验、Draco 与量化 accessor 的组合，以及量化误差本身的可见程度——那是导出端位宽的函数，渲染器不补偿。
- **验收**：`quantized_showcase.glb`（59,520 B）与其浮点孪生 `quantized_showcase_float.glb`（90,908 B）在两后端 1280×720 下**逐字节相同**——孪生写的就是 `float32(decode(int))`，节点解量化缩放取 2 的幂因此浮点乘法精确，这一条同时证明解码、解量化路径与「量化不进入渲染侧」三件事；showcase 是 4 材质 / 4 网格 / 9 节点 / 1 skin / 4 图元 / 2,018 三角，导入摘要 `KHR_mesh_quantization: 4 primitive(s) | POSITION 4, NORMAL 4, TANGENT 1, TEXCOORD_0 0 | morph deltas 2`（TEXCOORD_0 为 0 是因为 USHORT 归一化 UV 本来就是核心合法类型，不构成扩展使用）。12 条历史像素臂（Vulkan 6 对 `out/m4-09-pixel-baseline`、D3D12 6 对 `out/m3-06-baseline`）逐字节不变，76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化（`M5-04 -> M5-05: 0 products moved, 76 live rows byte-identical`），管线槽仍 32、顶点变体仍 38；3 个正向夹具（综合属性表 / required / used-only）加载成功，9 个负向夹具逐一失败并点名属性与缺失扩展（CLI 臂退出码 1，例如 `mesh[0] primitive[0]: POSITION uses an unsupported componentType 5124 (not normalized).`），两个 morph 负向夹具按既有回退只丢目标并 warning；`--msaa 1` 臂 1280×720（3,686,538 B，不与 4× 比字节）。门禁 `M5-05 verify: PASS`（exit 0），日志与截图归档在 `out/m5-05-verify/`。

### 5.41 KHR_materials_variants 材质变体（M5-06）

这一节记录「把根级变体名称表与逐图元材质映射读进场景、用一个加载期选项选中一套材质，而不动着色器/管线/渲染路径」由哪几块拼成。设计决策表见清单「M5-06 KHR_materials_variants 材质变体（2026-10-30，实施前冻结）」；实现按冻结设计落地，验收数字与实施期发现见本节末段、§12 第 50 条与清单验收快照。

- **纯导入 + 选择项**：不改 `shaders/`、不改 `src/render/` 的着色与管线代码；渲染侧只多一个 `RendererConfig::variant` 字段并原样传进 `LoadOptions`。76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化，管线槽 32、顶点变体 38 不变。
- **数据来源**：tinygltf 把任意扩展键保存为 `Value`（`model.extensions` 与 `primitive.extensions` 均为 `ExtensionMap`），根级 `variants`（名称表）与逐图元 `mappings`（`material` + `variants` 索引数组）无需改依赖即可读取；当前二进制对这类资产只打印 `Ignoring unsupported glTF extension 'KHR_materials_variants'`，可行性尖刺已确认。
- **选择与重映射**：`--variant NAME|N` 先按名字精确匹配、失败再按全数字下标；未提供时保持核心 `material`。选中变体 V 后，覆盖 V 的 mapping 改写该图元在**遍历之前**的有效材质索引，其余图元保留核心材质；`scene.materials` 表本身不复制、不重排。由于 `drawable.material`/`doubleSided`/`alphaMode` 都在导入期从该索引派生（`gltf.cpp:2598–2634`），材质→管线映射自动跟随；`GeometryKey` 只有 `(mesh, primitive, skin, mirrored)`，几何缓存不受影响。
- **校验**：根级 `variants` 非空且每项 `name` 为非空字符串；每个 mapping 的 `material` 与 `variants` 索引都必须命中存在的对象，同一图元同一变体不得被覆盖两次。上述违规整份失败并点名 `mesh[i] primitive[j]` 或变体名——校验与选择解耦，坏映射在未选择时也失败（与 M5-05 的基属性硬失败同一取向）。名称重复只 warning，按名字选择取第一个。
- **缓存**：`AssetKey` 已把 `ktx2`/`draco` 折进 id，变体字符串同样折入（`LoadOptions` 的第三个成员），同一文件的不同选择是不同缓存项；注册表元数据里的 `drawable.material` 就是重映射后的值，命中路径与今天一致。
- **明确不承诺**：运行期切换（`--variant` 是加载期、进程级选项）、变体级纹理/采样器覆盖（规范只换材质索引）、`KHR_materials_pbrSpecularGlossiness`（已废弃）、编码端支持、把变体清单导出给脚本。
- **验收**：`material_variants_showcase.glb`（73,820 B：地面 + 两球 + 一立方体 + 一面无映射背板，6 材质 / 5 图元 / 4 图 / 6 节点 / 1,626 三角形 / 9 条 mapping / 3 变体）在两后端 1280×720、40 帧、`--no-bloom --no-fxaa --no-asset-registry` 下：不选择与 `--variant 0`（`Default` 映射回核心材质）**逐字节相同**；不选择 vs `--variant 1`（`Polished`）Vulkan max 203 / mean 0.3395 / 5,815 px（0.631%，17,034 通道 >2、15,518 >8）、D3D12 max 204 / mean 0.3412 / 5,815 px（17,039 / 15,527）；不选择 vs `--variant 2`（`Showcase`）Vulkan max 201 / mean 0.3711 / 5,815 px（17,050 / 16,067）、D3D12 max 202 / mean 0.3733 / 5,815 px（17,048 / 16,071）——两变体像素数相同是预期的（同一批三个图元换材质）；名字与下标选择、重跑均逐字节相同；选中臂日志 `KHR_materials_variants: 3 variant(s) | selected 1 "Polished" | 9 mapping(s), 3 primitive(s) remapped`，账本 `0 live`（Vulkan created 120/released 120、D3D12 created 123/released 123）、常驻 238.32 MiB、0 验证错误；`--msaa 1` 臂 1280×720（3,686,538 B，不与 4× 比字节）；`--variant Nope` 与 `--variant 9` 退出码 1 并列出 `'Default' (0), 'Polished' (1), 'Showcase' (2)`；12 条历史像素臂（Vulkan 6 对 `out/m4-09-pixel-baseline`、D3D12 6 对 `out/m3-06-baseline`）逐字节不变；76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化（`M5-04 -> M5-06: 0 products moved, 76 live rows byte-identical`），管线槽仍 32、`mr_add_shader_variant` 仍 38 处、SPIR-V 表仍 40 行；`testMaterialVariants` 与注册表键断言进 CTest（仍 5/5 ×2、两配置 0 警告）。门禁 `M5-06 verify: PASS`（exit 0），日志归档在 `out/m5-06-verify/console.log`，逐臂截图与日志在 `out/m5-06-verify/variant/`。

### 5.42 Forward+ 2D 分簇前向照明（M6-01，已完成，2026-10-31）

这一节记录「在不放弃 16 个片元采样器、不让既有 76 份产物移动一个字节的前提下，把每片元点光/聚光上限从全局 8 个扩到逐 tile 最多 64 个索引、总池 256 个」的冻结设计。**状态：设计已冻结，P0 可行性探针、P1 数据布局/Compute 探针与 P2 片元入口/管线家族/激活开关/每帧分簇 pass 均已实现；默认路径在未触发自动激活时逐字节不变。P3 已于 2026-10-31 全部完成：P3-0 文档冻结、P3-1 夹具资产、P3-2 探针相机/单测、P3-3 运行臂/性能/稳定性、P3-4 门禁与快照、P3-5 文档收口（四项验收判据修订见下；4 份 GLB 已生成并纳入普查；12 条历史像素臂 12/12 逐字节不变；8 灯孪生两后端逐字节相同；256 灯 showcase `clustered 256/256`、溢出臂 10/10/0；OIT/蒙皮/morph、透射、`--msaa 1`、两后端 120 帧与 resize 冒烟、1080p 4× 性能均通过；最终快照 88 行 = 84 现役 + 4 退役、delta 8 行，`out/m6-01-verify.sh` 六段全绿、末行 `M6-01 verify: PASS`；收口后补做的 P3-6 预热评估确认那 1–2 s 是驱动首次编译并缓存管线的一次性成本，热缓存复测 ≤22 ms，预热未实现、登记为启动期成本）**。设计决策表见清单「M6-01 Forward+ 2D 分簇照明（2026-10-31，实施前冻结）」；P1/P2 的实施记录与偏离见 §12 第 51 条，P3 的验收见本节 P3-1 至 P3-4 条，P3-6 预热评估见本节对应条目。

- **容量与选择**：关键方向光（第一个 directional，拥有唯一阴影）仍走 `SceneFramePS` 的方向光字段与 shadow map，**不进入任何池**。FP 开启时的全局池 ≤8：其余 directional 与 `range = 0`（无界）point/spot，按现有重要性 `intensity / max(distanceToAABB, 0.5)²` 稳定排序截断，继续经 `b2, space3` 的 `SceneLightsPS`（528 B）进入前向循环。分簇池 ≤256：`range > 0` 的 point/spot 用同一重要性函数稳定排序截断（300 个候选 → 保留 256、丢弃 44 并计数）。总点亮条目上限 = 1 关键 + 8 全局 + 256 分簇 = 265；`--light-scale` 不改选择口径。选择集合在加载时固定（与今天一致），每帧只更新位置/方向并重建 tile 列表。
- **为什么是 2D**：punctual 灯无阴影，保守多包含只会多算零贡献项，不会产生错误遮挡，因此屏幕空间 2D tile 的正确性不依赖深度排序。16×16 tile 在 1080p 是 120×68 = 8,160 个、4K 是 240×135 = 32,400 个；每 tile 最多 64 个索引，溢出时置 `counts` 的 bit31，片元改为遍历全部 256 个分簇灯（只损失性能，不损失正确性）。相机在灯球内或球体跨近平面时，该灯按整屏包含，宁多勿漏。3D 深度切片留待实测证明 2D 的逐片元循环确实是瓶颈后再做：24 切片 × K=32 在 1080p 约 23.9 MiB/帧、4K 约 94.9 MiB/帧，双缓冲约 47.8/189.8 MiB，相对 2D 的 2.04/8.05 MiB/帧贵一个量级。
- **数据布局与绑定**：`ClusterLightGPU` 80 B = `SceneLightPS` 64 B + `viewCenterRange`（视空间 xyz，w = range），片元对分簇灯与全局灯共用同一份字段解释。每帧槽四张缓冲：lights（256×80 = 20,480 B）、counts（tile 数 × uint32）、indices（tile 数 × 64 × uint32）、params（16 B：lightCount、tilesX、tilesY、tileSize）；1080p 合计 2,142,096 B/帧（2.04 MiB，双缓冲 4.09 MiB），4K 合计 8,444,496 B/帧（8.05 MiB，双缓冲 16.11 MiB）。片元侧四张只读 storage buffer 占 `t16..t19, space2`（Vulkan set2 binding 16..19），**不消耗任何采样器**，scene/OIT 的 12 材质 + shadow@12 + IBL@13..15 布局原样保留；透射片元已有 b0..b3 四个 UBO，cluster params 因此也做成只读 storage buffer 而不是第五个 UBO。compute 侧 lights/params 只读 `t0/t1, space0`、counts/indices 读写 `u0/u1, space1`；Vulkan 用 `RWStructuredBuffer`、DXIL 用 `RWBuffer<uint>`，与 `cull.slang` 的既有形态一致。P1 实施时补了一项冻结行没有的 compute 侧数据：**只读 UBO `ClusterView` 80 B（`mat4 projection` + `vec4 viewport` = 宽、高、近平面、保留）绑在 `b0, space2`**——冻结的 compute 绑定行只有 lights/params 与 counts/indices，没有任何投影数据，而 tangent-cone 的屏幕 AABB 必须知道投影矩阵与视口；片元侧 `t16..t19, space2` 的四张只读 storage buffer 布局不受影响，这是 P1 唯一的实现期增补。
- **每帧构建**：阴影通道之后、主 HDR 通道之前一个独立 compute pass，8×8 线程组、一个线程一个 tile，按灯序号升序扫描 0..N−1，无原子操作，同一输入逐位可复现。灯在视空间按球体投影成 tangent-cone 屏幕 AABB 后与 tile 相交测试；tile 列表写入 counts/indices，溢出置 bit31。tile 列表每帧重建，因为灯会随动画移动；灯集合本身不在帧内重排，保证选择与排序的确定性。
- **激活**：非关键候选 >8 且分簇池非空时自动启用 Forward+；`--forward-plus` 强制开、`--no-forward-plus` 强制关。强制打开但分簇池为空时仍走旧循环并打印原因（没有有限范围灯可分簇）。开关只切换片元变体与管线家族，顶点阶段、阴影、OIT、透射与后处理链路不变。`--cluster-probe` 是诊断入口：把 counts/indices 回读并在 CPU 上同时算「精确相交集合」与「保守上界集合」，逐 tile 断言回读集合 ⊇ 精确集合（不漏灯）且 ⊆ 保守上界（包含量有界）；溢出 tile 只要求 ⊇ 精确集合。该判据不要求 GPU 与 CPU 的浮点边界逐位一致，但保证正确性可证。
- **P1 实现（2026-10-31）**：`src/render/cluster.{h,cpp}` 与 `shaders/cluster_build.slang` 落地冻结的布局（`static_assert` 钉 `Params` 16 B、`Light` 80 B 与 `viewCenterRange@64`、`View` 80 B，shader 侧 5×float4 与 C++ 逐字段对应）；`--cluster-probe` 在场景就绪帧用 compute 构建 tile 列表并回读，CPU 侧同时算「精确集」（0 膨胀）与「保守上界」（整整一个 tile 的膨胀），断言 stored ⊆ 保守集、索引严格升序、非溢出 tile 的精确集 ⊆ stored；溢出 tile 要求 `count = bit31 | 64`，若精确集本身超过 64 则单独记为 `saturated` 而不判失败（64 槽物理上装不下，判据是否收紧留到 P3；P3-0 已收紧为 `overflow == saturated`，见下）。探针沿用当前离屏目标尺寸、把相机取景后钉在 `setOrbitView(35, −22, 1)` 并 `seekAnimation(0)`，排除第一个 directional 后对有限范围灯做与全局池相同的重要性排序；`selectClusteredLights`/`buildTileSets`/`buildTileLists`/`projectedPixelBounds` 是同一套 CPU 参考，`testClusterMath` 钉 tile 数（1080p 120×68、4K 240×135）、256 cap 截断、池分离、稳定排序、不可达灯、球投影三集嵌套、整屏/近平面/相机后方与 65 灯溢出。
- **P1 证据（2026-10-31）**：两配置零警告构建（`out/build-m6-01-p1-{release,debug}.log`）、CTest 5/5 ×2（`out/ctest-m6-01-p1-{release,debug}.log`）；`lights_showcase.glb`（1 directional + 2 point range 8 + 1 spot range 12）在 1920×1080 下 Vulkan Release、D3D12 Release 与 D3D12 Debug 三跑都打印 `Cluster probe: 4 imported, 3 candidate(s), 3 clustered (0 unreachable, 0 dropped over the 256 cap)`、`3 light(s), 120x68 tiles, tile 16, K=64, 0 overflow, 0 saturated`、`tiles 8160, overflow 0, mismatches 0` 并退出 0（`out/m6-01-p1-probe/`）；旧 76 份现役产物对 `out/m5-04-shader-md5.txt` 逐字节一致（4 条退役 `ibl_env` 行按惯例缺席），新增 `cluster_build.compute.{dxil,spv}` 两份，`ci_shader_census.py` 打印 `manifest=78 dxil=39 spv=39 ... stale=0 extra=0` 并 PASS。
- **产物与管线**：P1 新增 1 个 `cluster_build` compute（变体 38→39、产物 76→78），P2 再新增 3 个 FP 片元变体（`scene_fp`、`oit_fp`、`transmission_fp`），最终变体 42、现役产物 84（42 DXIL + 42 SPIR-V）。FP 代码全部在 `#if MR_FORWARD_PLUS` 内：三个入口各自只做 `#define MR_FORWARD_PLUS 1` 后包含 `scene.slang`/`oit.slang`/`transmission.slang`，分簇绑定与循环在 `include/cluster_shade.slang` 与 `scene_shade.slang` 的同一守卫内，旧 38 变体 / 76 份产物的预处理文本与字节码不变。管线槽 32→64：旧 32 个索引语义不变，FP 家族从 32 起，运行期只创建当前家族。`SceneFramePS`（224 B）/`SceneMaterialPS`（544 B）/`SceneLightsPS`（528 B）的大小与布局不变；SPIR-V 期望表 40→44 行（42 现役 + 2 条退役断言）。CLI 最终为 `--forward-plus`/`--no-forward-plus`/`--cluster-probe`，README「主要 CLI」表 74、`--help` 选项 75。最终累积快照 `out/m6-01-shader-md5.txt`（88 行 = 84 现役 + 4 退役）与 8 行 delta 已于 P3-4 重钉；P2 的证据是 `out/m6-01-p2-smoke/md5-check.log`（84 份产物中 76 份 unchanged、8 份 new）与 `new-products.txt`。
- **P2 实现（2026-10-31）**：`shaders/{scene_fp,oit_fp,transmission_fp}.slang` 与 `include/cluster_shade.slang` 落地；`scene_shade.slang` 在 FP 守卫内先循环 `SceneLightsPS` 的全局池，再按 `clusterTileIndex` 读 `t16..t19, space2` 的 counts/indices 并循环分簇灯，溢出 tile 遍历全部 256。`renderer.h` 的 `kForwardPlusPipelineBase = 32`、`kScenePipelineSlots = 64`、`scenePipelineSlot(variant, kind, forwardPlus)`，管线缓存键包含片元着色器指针，`pipelineFor*`/`pipelineForOit`/`pipelineForTransmission` 按 `forwardPlusActive_` 选家族；顶点阶段、阴影、后处理与透射的 UBO 布局不变。`prepareLights` 用 `cluster::decideForwardPlus`/`selectLightPools` 做全局池（≤8，候选在此前已乘 `lightScale_`）与分簇池（≤256）的稳定排序与互斥划分；`recordClusterBuild` 在阴影通道之后、主 HDR 通道之前上传四张缓冲并 dispatch compute，`PassTimingCluster` 计入 `--pass-timings`；每帧槽缓冲随离屏尺寸重建并在 shutdown 释放，常驻账本新增 `clusters` 分类（首帧分配，1280×720 为 0.91 MiB/帧、双缓冲 1.82 MiB）。**启动期偏差**：异步装配在灯尚未导入时就创建了旧家族管线，灯集合确定后切到 FP 家族并在下一次 draw 首次使用 6 条 FP 管线，驱动编译造成约 0.68–1.8 s 的首帧停顿；P2 不改异步引导顺序，登记为启动期开销，P3 再评估预热（P3 收口后补评见本节「P3 预热评估」：冷缓存一次性 1.0–1.8 s、热缓存 ≤22 ms，未实现预热）。
- **P2 证据（2026-10-31）**：两配置零警告构建（`out/m6-01-p2-build-{release,debug}.log`）、CTest 5/5 ×2（`out/ctest-m6-01-p2-{release,debug}.log`）；84 份产物的 DXIL 42/42 校验通过（`dxil-validate.log`）、普查 `manifest=84 dxil=42 spv=42 ... PASS`（`census.log`）、SPIR-V 布局 44 行表 PASS（`spv-census-check.log`）；旧 76 份产物对 `out/m5-04-shader-md5.txt` 逐字节不变、新增 8 份哈希见 `new-products.txt`。`lights_showcase.glb` 在 Vulkan 与 D3D12 打印 `Forward+: on (forced on) | clustered 3/256 (0 dropped) | global 0/8 | tiles 80x45, K=64`、`--no-forward-plus` 打印 `off (forced off) ... global 3/8`、默认路径 8 灯以内打印 `off (at most 8 non-key lights)`；FP 与 legacy 在 `--light-scale 1`/`0.5` 下的 1280×720 截图各自逐字节相同（`parity.log`、`fp*.bmp`/`legacy*.bmp`），证明簇内灯强度按 `lightScale_` 生效；`--cluster-probe` 在两后端仍 `tiles 3600, overflow 0, mismatches 0`（`cluster-probe-{vulkan,d3d12}.log`）；可见窗口 90 帧的 `--pass-timings` 给出 cluster pass CPU 提交均值 0.028 ms（Vulkan）/0.045 ms（D3D12）；`--gpu-debug` 两后端均 0 验证错误（该臂 `--hidden` 下窗口最小化、不呈现，只覆盖资源与命令缓冲）。12 条历史像素臂（Vulkan 6 对 `out/m4-09-pixel-baseline`、D3D12 6 对 `out/m3-06-baseline`）逐字节不变（`vulkan/`、`d3d12/` 子目录）。
- **P3 冻结增补（2026-10-31，P3-0 文档冻结）**：只改文档，`src/`、`shaders/`、`tests/`、`assets/` 与 `CMakeLists.txt` 一字未动；四项验收判据在动手前钉死。① **溢出臂的相机口径**：`runClusterProbe` 过去无条件把相机钉在 `setOrbitView(35, −22, 1)`，CLI 的 `--camera-*` 对探针无效，而默认取景下 41 灯 `lights_showcase` 的 `projectedFill` 只有约 0.27，达不到 >64 索引/tile。P3 给 `Renderer` 加只读 `cameraUserAdjusted()`（`markCameraUserAdjusted()` 已存在），探针据它二选一：用户显式给了 `--camera-*` 时保持用户位姿、不再 frame+setOrbitView；未给时仍钉 35/−22/1（历史 `tiles 8160`/`tiles 3600` 数字不动）。像素臂与溢出臂因此可以分开：像素用 41 灯 showcase 默认取景，溢出用 `--cluster-probe --camera-zoom 10` 逼近。② **溢出判据改正**：旧口径「溢出 tile 的精确集必须 ⊆ 回读集」在 64 槽下物理不可满足时被记为 `saturated` 而不判失败，等于没有判据；P3 收紧为 `overflow > 0 && overflow == saturated && mismatches == 0`，且每个溢出 tile 的回读集合仍是 `bit31 | 64` 的 64 个严格升序索引、`stored ⊆ conservative` 照旧。③ **8 灯孪生的作者顺序与容差**：4 个全局灯（`range = 0`）的导入重要性必须高于 3 个有限范围灯，使旧路径的「按重要性截断 8」与 FP 路径的「全局 → 分簇」循环序在数值上按同一顺序累加，才可能逐字节相同；判据先要求逐字节相同，若 FP 片元指令序导致差异，才回退到 `max ≤1 LSB` 且差异像素 ≤0.100%。④ **第 4 份夹具**：`material_transmission_showcase.glb` 只有 1 个 directional，强制 FP 会因分簇池为空回退旧循环，证明不了「FP 打开时透射通道仍正确」；P3 新增 `tests/fixtures/lights_transmission.glb`（1 关键 + 4 有限范围 point/spot + 透射球 + 地面/背板），强制 `--forward-plus` 时打印 `clustered 4/256 (0 dropped) | global 0/8` 而不是回退原因。资产与打包口径：P3 新增 4 份自产夹具（256 灯 showcase、300 灯截断、8 灯孪生、透射 FP），资产普查 152→156 份（20,892,084 B → 21,145,612 B，P3-1 已按磁盘派生落表），将来重新打包为 155 份 = 84 现役着色器 + 38 资产 + 30 许可 + 包根声明 + `mr.exe` + `mr.map`；M4-04 冻结的 134 份发布包不重打，只登记口径。
- **P0 证据（2026-10-31）**：独立探针（`out/m6-p0-probe/`，不属于产品代码）用 16 个采样纹理 + 16 个采样器 + 4 个片元 storage buffer + 1 个片元 UBO 的片元着色器渲染 1×1 RGBA32F 并回读：Vulkan `9.0 28.0 303000.0 58.0`、D3D12 同值，均 PASS（`probe-vulkan.log`、`probe-d3d12.log`）；DXIL 与 SPIR-V 的 VS/FS 编译退出码均 0、四份日志 0 警告（SPIR-V 按项目口径带 `-DMR_VULKAN` 与 `-fvk-use-entrypoint-name`）。`out/sdl-src/SDL_gpu_d3d12.c` 的根签名同时印证片元 storage buffer 的 SRV 基址是 `num_samplers + numStorageTextures`（本例 16）、space2，片元 UBO 是 space3 的 CBV；Vulkan 侧 set2 binding 16..19 原样工作；组合用途（`GRAPHICS_STORAGE_READ` + `COMPUTE_STORAGE_READ`/`WRITE`）在两后端被接受。Metal 只做到 `-target metal` 源码编译（退出码 0），Windows 无 Xcode/Metal 下游编译器，`-target metallib` 不可用，因此不构成 Metal 运行期证据（M4-03 的冻结不变）。
- **明确不承诺**：punctual 阴影/cookie/IES、CSM、3D 分簇与深度切片、每 tile 二分或位掩码压缩、GPU 驱动绘制、deferred/clustered deferred、按实例的灯掩码、灯颜色/强度动画之外的新导入能力、改变 16 采样器架构、Metal 运行期。2D 的保守包含在近平面大灯下可能让一个 tile 含很多灯，此时溢出回退保证正确但性能最低；这是已知代价而不是缺陷。
- **P3-1 夹具资产（2026-10-31）**：`tools/generate_test_assets.py` 新增 `build_lights_cluster_showcase`（1 directional + 4 无界 point + 4 无界 spot + 256 有限 point grid，265 灯、272 节点，91,620 B，写 `assets/models/lights_cluster_showcase.glb`）、`build_lights_cluster_300`（300 个等重要性有限 point、无 directional，88,392 B，写 `tests/fixtures/lights_cluster_300.glb`）、`build_lights_cluster_8`（1 key + 2 无界 point + 2 无界 spot + 3 有限 point，全局灯作者重要性 280/280/31.8/31.8 高于有限灯 12，29,988 B，写 `tests/fixtures/lights_cluster_8.glb`）、`build_lights_transmission`（1 key + 4 有限 point + 透射球/背板/红盒，43,528 B，写 `tests/fixtures/lights_transmission.glb`）。生成只调用这 4 个新函数，既有 152 份资产 md5 前后对照 0 changed / 0 removed（`out/m6-01-p3-1/asset-hash-check.log`）；`docs/third-party-licenses.md` 第 5 节增至 156 份 / 21,145,612 B，`check_licenses.py` 0 failure。相机 yaw/pitch/zoom 标定与探针分支见下条 P3-2。
- **P3-2 探针相机与单测（2026-10-31）**：`Renderer::cameraUserAdjusted()` 只读 getter 落地；`runClusterProbe` 在标志为真时跳过 `frame`/`setOrbitView` 并打印 `Cluster probe: keeping the user camera pose`，默认仍钉 35/−22/1（`lights_showcase` 1280×720 两后端仍 `tiles 3600, overflow 0, mismatches 0`，1920×1080 仍 `tiles 8160`）。`--camera-zoom 10`（yaw 35、pitch −22，距离 12.68→126.77）在 256 灯 showcase 上两后端 Release 与 Debug 均为 `256 light(s), 80x45 tiles, tile 16, K=64, 10 overflow, 10 saturated` 与 `tiles 3600, overflow 10, mismatches 0`，满足 `overflow > 0 && overflow == saturated && mismatches == 0`，该命令冻结为溢出臂。300 灯夹具默认位姿有 17 个浮点边界 mismatch，探针若跑必须加 `--camera-zoom 0.1`（3600 overflow / 3600 saturated / 0 mismatch，日志仍 `300 imported … 44 dropped`），截断臂本身以诊断行为准。8 灯孪生与透射夹具默认探针各 `3`/`4` clustered、0 overflow、0 mismatch。单测新增全局池 10 选 8（`droppedByLimit == 2`、保留前 8 亮、簇池为空）；两配置零警告构建与 CTest 5/5 ×2，日志 `out/m6-01-p3-2/`。
- **P3-3 运行臂、性能与稳定性（2026-10-31）**：12 条历史像素臂（6 用例 × 两后端，1280×720、40 帧、可见窗口、`--gpu-debug --no-bloom --no-fxaa [--no-oit]`）Vulkan 6/6 对 `out/m4-09-pixel-baseline`、D3D12 6/6 对 `out/m3-06-baseline` 逐字节相同，全部 exit 0、0 `Validation Error`、账本 0 live，pbr/transp 仍 `off (no imported lights)`、lights/probe 仍 `off (at most 8 non-key lights) | clustered 3/256 | global 3/8`（`out/m6-01-p3-3/{vulkan,d3d12}/`）。256 灯 showcase 强制 FP 在两后端均 `clustered 256/256 (0 dropped) | global 8/8 | tiles 80x45`，`--msaa 4`/`--msaa 1` 截图均 0 验证错误、账本 0 live，跨后端 max 1 / 0.178% 像素（`fp/showcase-*`）。8 灯孪生 `--forward-plus` vs `--no-forward-plus` 在两后端均**逐字节相同**（无需求 1 LSB 退路），诊断 `global 4/8` vs `7/8`、`clustered 3/256` 相同；透射夹具强制 FP 两后端 `clustered 4/256 (0 dropped) | global 0/8`，跨后端 max 1 / 0.187%；300 夹具运行臂 `clustered 256/256 (44 dropped)`，`--cluster-probe --camera-zoom 0.1` 仍 `300 candidate(s), 256 clustered (0 unreachable, 44 dropped over the 256 cap)` 与 `3600/3600/0`；溢出臂 `--camera-zoom 10` 复跑仍 `10/10/0`。`scale_block.glb --forward-plus`（街景位姿、MSAA 4×）在两后端均 0 验证错误、账本 0 live，日志同时含 OIT、1 个蒙皮图元与 48 个 morph target/24 次 morph draw；同后端 FP vs legacy 仅 381 px（0.041%）差、max 3 LSB（视图空间累加的浮点差），跨后端 34.356%/max 111 与历史 street 臂 34.832%/max 79 同形（边缘覆盖差，不做跨后端像素门禁）。Debug `--gpu-debug` 120 帧 256 灯 showcase 两后端 0 验证错误、账本 0 live；resize/最大化/最小化/恢复/F11 全屏冒烟两后端 exit 0、0 验证错误、9 次像素尺寸变化对应 9 次 `Forward+ cluster buffers` 重建（`stability/`）。1080p 4×、可见窗口、`--benchmark --novsync --pass-timings` 的 `benchmark_showcase.glb` GPU 提交跨度中位 2.51 ms（Vulkan）/2.01 ms（D3D12），低于 ≤4.0 ms 预算；256 灯 showcase 另记为 6.18/5.71 ms；cluster pass CPU 提交（240 帧稳态环）Vulkan mean 0.026/median 0.022/max 0.186 ms、D3D12 0.044/0.041/0.122 ms，全部低于 ≤0.3 ms 目标（`perf/`）。P3-3 未改 `src/`、`shaders/`、`tests/` 或 `assets/`，汇总与 28 张截图 md5 见 `out/m6-01-p3-3/summary.log`、`screenshot-md5.txt`。
- **P3-4 门禁与快照（2026-10-31）**：重钉 `out/m6-01-shader-md5.txt`（88 行 = 84 现役 + 4 退役 `ibl_env`）与 `out/m6-01-shader-delta.txt`（3 行注释 + 8 条新增），新增并跑通 `out/m6-01-verify.sh` 六段门禁。① 静态不变量：16 px tile、K=64、256 分簇池、80 B `Light`/`View`、池分离与 auto 激活条件、片元 `t16..t19, space2` 与 compute `t0/t1 + u0/u1 + b0, space2`、32+32 管线槽、42 变体、三份 FP 薄包装、4 份夹具字节数、88/8/44 行表全部按源码与磁盘断言。② Release/Debug 干净构建 0 警告、CTest 5/5 ×2、`mr_render_tests` 全绿。③ 84 份现役产物（42 DXIL + 42 SPIR-V）对快照逐字节（`md5sum -c` 84 OK、4 条退役按惯例缺席），其中 76 条旧行对 `out/m5-04-shader-md5.txt` 逐字节、8 条新行对 delta；SPIR-V 普查 42 模块 / 44 行 PASS。④ 12 条历史像素臂 12/12 逐字节相同，全部账本 0 live、0 `Validation Error`。⑤ FP 臂两后端：showcase `--msaa 4`/`--msaa 1`、8 灯孪生 `--forward-plus` vs `--no-forward-plus` 逐字节、透射夹具 4/256、300 夹具 256/256（44 dropped）、`scale_block` FP vs legacy 逐字节（max 0）、溢出臂 10/10/0、300 探针 3600/3600/0、Debug 120 帧 0 验证错误。⑥ 1080p 4× 性能：`benchmark_showcase` GPU 提交中位 2.68 ms（Vulkan）/2.15 ms（D3D12）≤4.0 ms；cluster pass CPU 240 样本 mean 0.074/0.054 ms、median 0.079/0.044 ms、max 0.525/0.190 ms（预算 mean/median ≤0.3 ms）。三个检查器 `check_docs` 0 failure、`check_licenses` 0 failure、`check_ci_workflow` PASS。**门禁第 1 跑失败**：两个 Vulkan 1080p 性能臂沿用 `--hidden`，本机 SDL/Vulkan 把隐藏窗口报为最小化并跳过全部帧（`Benchmark produced no samples`）；改为 P3-3 用过的可见 1080p 窗口后第 2 跑 PASS。失败与通过日志归档为 `out/m6-01-verify-2026-10-31-run1-fail.log` 与 `...-run2-pass.log`；脚本末行即判据（`.exit` 的 shell 码恒为 0，与 m5-06 相同）。证据目录 `out/m6-01-verify/`（`static.log`、`build-*.log`、`ctest-*.log`、`shader-md5.now.txt`、`shader-snapshot.log`、`census.log`、`vulkan/`、`d3d12/`、`fp/`、`perf/`、`check-*.log`）。本轮未改 `src/`、`shaders/`、`tests/`、`assets/` 与 `CMakeLists.txt`。
- **P3-6 预热评估（2026-10-31，收口后补做）**：P2 把「首次使用 FP 家族才编译管线、约 0.68–1.8 s 首帧停顿」留成「P3 再评估预热」，但 P3-3/P3-4 的收口没有给出结论；本轮用引擎自己的 `Swap split: … pipelines and bindings … ms` 行补评，只读证据、不改代码。① **P3-3 的首次遭遇值**（`out/m6-01-p3-3/`）：`scale_block --forward-plus` 的 `pipelines and bindings` 为 1,058.09 ms（D3D12）/1,781.93 ms（Vulkan），同会话 legacy 臂只有 23.45/18.78 ms；透射 FP 为 283.56/954.12 ms，静态 256 灯 showcase 为 13.59–31.34 ms，8 灯孪生 FP 比 legacy 多 8.45–10.86 ms（`fp/scaleblock-*`、`fp/transmission-fp-*`、`fp/showcase-*`、`fp/twin8-*`）。② **当前 Release 二进制复测**（`out/m6-01-prewarm-eval/`，同一臂形状 `--hidden --novsync --no-bloom --no-fxaa --no-asset-registry --width 1280 --height 720 --frames 40`，scale_block 3 轮、其余 2 轮）：scale_block FP 的 `pipelines and bindings` 中位 21.67 ms（D3D12）/12.51 ms（Vulkan）、legacy 15.81/7.61 ms；8 灯孪生 FP 8.16/5.23 ms、legacy 1.38/0.43 ms；256 灯 showcase 6.03/4.15 ms；进程墙钟没有 FP 差异（FP 2.81–3.31 s、legacy 2.90–3.30 s）。③ **结论**：1–2 s 是**驱动首次编译并缓存管线**的一次性成本，驱动缓存命中后只剩毫秒级，不是每次换入的成本；**预热未实现**，登记为启动期成本。不做预热的理由：SDL_gpu 3.4.14 只有同步 `SDL_CreateGPUGraphicsPipeline`，没有异步管线编译或管线缓存 API，任何预热只是把阻塞点提前或搬走；FP 激活只有在灯解码之后才知道，而异步引导发生在此之前；无条件预建 FP 家族会让 ≤8 灯的默认场景也付出编译代价，违反「默认路径不变」。若未来要处理，方向是在异步装载窗口内判定激活并重叠创建，或减少 FP 家族变体，且必须保持默认场景零额外成本与像素不变。
- **验收目标（P3，已完成；P3-4 门禁与快照已收口）**：4 份自产夹具（256 灯 showcase、300 灯截断、8 灯孪生、透射 FP）已生成并纳入普查（P3-1：156 份 / 21,145,612 B，`docs/third-party-licenses.md` 第 5 节与 `check_licenses.py` 通过）。256 灯 showcase 在两后端 `--forward-plus` 截图 + `--cluster-probe` 的「不漏灯 + 包含量有界 + `overflow == saturated`」断言；300 灯截断臂日志 `300 candidate(s), 256 clustered (0 unreachable, 44 dropped over the 256 cap)` 且「保留前 256」由 257 灯稳定排序单测与夹具重跑共同保证；8 灯孪生 `--forward-plus` vs `--no-forward-plus` 先要求逐字节相同，若不成立回退到 max ≤1 LSB 且差异像素 ≤0.100%（4 个全局灯的作者重要性必须高于 3 个有限范围灯）；溢出臂 `--cluster-probe --camera-zoom 10` 要求 `overflow > 0 && overflow == saturated && mismatches == 0`（P3-2 实测两后端与 Debug 均 `10/10/0`）；透射 FP 夹具强制开启时打印 `clustered 4/256 (0 dropped) | global 0/8` 且两后端截图一致。12 条历史像素臂逐字节不变；OIT/蒙皮/morph 各至少一臂（`scale_block.glb --forward-plus`）与透射、`--msaa 1`（256 灯 showcase）均 0 验证错误、账本 0 live；`--gpu-debug` 120 帧 + resize/最小化/全屏冒烟（resize 覆盖簇缓冲重建）。1080p 4× 的 GPU 提交跨度沿用标准 `benchmark_showcase.glb` 的 ≤4.0 ms 预算并另记 256 灯 showcase 的数字，cluster pass 的 CPU 提交跨度目标 ≤0.3 ms（可见窗口 `--pass-timings`）。P3-4 已重钉 `out/m6-01-shader-md5.txt`（88 行 = 84 现役 + 4 退役）与含 8 条新行的 `out/m6-01-shader-delta.txt`，README 74 flag / `--help` 75 选项不变，门禁 `out/m6-01-verify.sh` 六段全绿、末行 `M6-01 verify: PASS`；P3-3 的实测数字见上一条，门禁细节见 P3-4 条。

### 5.43 libmr C ABI 契约（M7-00，2026-11-01 设计已冻结；S1 门面与 spike 宿主、S2 符号普查与 C CTest、S3 `sample/app` 迁移同日落地，S4 未做）

这一节记录「在 `mr_core` 之上开一层纯 C 门面，让外部宿主只靠一个头文件驱动渲染器，同时给脚本与物理留一个不改 ABI 的扩展缝」的冻结设计。**状态：设计已冻结，M7-00 尚未实施（同日 2026-11-01 的 S1 拆分已落地，见本节末两条 S1 条目）；本轮（2026-11-01）只写文档，`include/`、`sample/`、`src/`、`shaders/`、`tests/`、`assets/` 与 `CMakeLists.txt` 一字未动。**九项参数的作者决定与逐条冻结内容见清单「M7-00 libmr C ABI 契约冻结与 spike」表 0 至表 5；本节只记机制，以及这些约束为什么把形状塑成这样。（**同日 S1 落地**：作者指令「按 S1 落 include/mr/mr.h + SHARED 目标」后，公开头、门面与 C spike 宿主已进构建，上面那句「本轮只写文档」只描述冻结那一轮，实现细节与偏差见下面的 S1 条与清单的「S1 实施快照」。口径变化：`include/mr/` 与 `sample/api/` 从此**参与构建**，S2–S4 与 `src/app` 迁移仍未开工。）（**同日 S2 落地**：作者「继续」指令后实施拆分之二——`tests/test_capi.c` 成为第 6 个 CTest 目标 `mr_capi`、`CMakeLists.txt` 配置期派生 `api-manifest.txt`、新 `tools/check_capi.py` 做符号普查，`add_test(` 由 5 抬到 6；上面括号里的「S2 未开工」是 S1 那一轮的实况、保留原样。S3 `src/app` → `sample/app` 与 S4 ctypes/像素臂仍未开工，机制见下面两条 S2 条目与清单「S2 实施快照」。）（**同日 S3 落地**：作者「继续推进 S3」指令后实施拆分之三——`src/app/`（`main.cpp` 85,298 B + `mr.rc.in` 1,226 B）逐字节迁成 `sample/app/` 并删除旧目录，`CMakeLists.txt` 只改 `:321` 的 `add_executable` 与 `:335` 的 `configure_file` 两行，6 份直读旧路径的门禁各改一行路径；上面括号里的「S3 …仍未开工」是 S2 那一轮的实况、保留原样。判据达成情况、行号位移原因与「重跑 1/6」这笔口径迁移债的实况见本节「迁移代价」条的 S3 注与清单「M7-00 S3 实施快照」；S4 的 ctypes 臂、像素等价臂与 `out/m7-00-verify.sh` 仍未开工。）

- **为什么公开面必须是另一棵树**：`SDL3::SDL3` 以 PUBLIC 链接进 `mr_core`（`CMakeLists.txt:317`），`target_include_directories(mr_core PUBLIC src)`（`:316`）把内部头目录传染给每个消费者，而 `src/gpu/device.h` 直接 `#include <SDL3/SDL_gpu.h>`。任何「转发 `src/` 里的头」的省事做法都会把 SDL 的 include 路径与版本耦合推给宿主。因此公开头落根 `include/mr/`（当前是空目录，2026-11-01 核实），`mr.h` 零 SDL、零 C++，SDL 对象只在单独的 `mr_interop.h` 里以 `void*` 出现，并钉「与 SDL 3.4.14 一起测试」。把 `SDL3::SDL3` 改成 PRIVATE 是更大的工程，v0 明确不动。
- **双形态与所有权规则**：SHARED 目标产 `mr.dll` + 导入库，STATIC `mr_core` 原样保留给 `mr.exe`、5 个测试目标与全部既有门禁（**2026-11-01 S2 注**：这 5 个静态库测试目标没变，S2 新增的第 6 个 `mr_capi_tests` 按设计只链导入库、不碰 `mr_core`，正好用来证明宿主侧的可见面就这么大）。DLL × 静态 CRT 的跨堆释放是第一风险，冻结的三条硬规则是「谁分配谁释放」（`Mr*Desc` 由宿主栈上构造，句柄只由配对的 `mr_xxx_destroy` 释放）、「版本化 POD」（每个传入结构体首字段是 `uint32_t size`，句柄不透明、禁止宿主对库内类型取 `sizeof`）与「字符串库拥有、宿主只读、回调内有效」。错误是 `MrResult` 枚举加 `mr_get_last_error(buf, len)`，跨边界不抛 C++ 异常，Debug 仍走 `MR_ASSERT`→`abort`。
- **版本口径**：`MR_ABI_VERSION` 配置期从 `project(mr VERSION 0.1.0 LANGUAGES C CXX)`（`CMakeLists.txt:14`，树内唯一手写版本号）派生，整个 0.x 恒为 0，语义是「只加函数、只加结构体尾部字段」，1.0 才冻结。符号表当冻结记录处理：配置期派生 `api-manifest.txt`（沿用 `shader-manifest.txt` 在 `CMakeLists.txt:261` 的单一真源做法），由新 `tools/check_capi.py` 核对符号数量、前缀、无 C++ 修饰名泄漏、无 SDL 符号跨界；`out/` 被 gitignore，所以 checker 只能落 `tools/`。（**S2 已落地**：清单派生在 `CMakeLists.txt:382-391`，实测两配置 `api-manifest.txt` 都是 4 行 58 B、md5 相同、行尾 CRLF——与既有的 `shader-manifest.txt` 字节形状一致，因为 `CMakeLists.txt` 本体就是 CRLF 而 `file(WRITE)` 不改行尾；普查器只用标准库自解 PE，因为 `dumpbin` 只在开发者提示符里存在，门禁不能假设那层环境。）
- **形状被装载期定型卡住的地方**：实例缓冲只在 init/swap 创建（`renderer.cpp:3641` 的定义，调用点 `:859` 与 `:5662`），`recomputeSceneBounds` 只在附近（`:1567`），阴影投影由整场景 AABB 拟合（`:6678`），运行期目前只支持整场景替换（`requestModelLoad` 在 `:4721`，最新请求胜出、没有 append/merge）。所以物理真正需要的写侧 API 必须等 M7-02/M7-03 的脏标记与 refit 契约；spike 只切 `mr_create`/`mr_begin_frame`/`mr_destroy`（加 `mr_get_last_error`），全表面留到 M8。
- **形状被管线编译卡住的地方**：场景管线槽是编译期常量 64（`renderer.h:423`），SDL_gpu 3.4.14 只有同步 `SDL_CreateGPUGraphicsPipeline`，FP 家族冷缓存首建实测 1,058.09 ms（D3D12）/1,781.93 ms（Vulkan）、驱动缓存命中后毫秒级（§5.42 的 P3-6 条）。ABI 因此把「管线变体集合只在装载窗口允许变化」写成硬规则，宿主不能在帧内触发新变体。同理，loader worker 只解码、绝不碰 GPU（§5.18），所以所有 `mr_*` 渲染调用单线程，`MrSystem` 回调按 `order` 在宿主线程串行执行，需要并行由宿主自己在 `begin_frame` 之前安排。
- **扩展缝**：`MrSystem{size, name, order, user, begin_frame, step, end_frame}` 与 `mr_register_system`/`mr_unregister_system` 是唯一扩展点，回调内传一份只读 `MrWorldView`（迭代实体、读变换；写变换随 M7-03 开）。物理是一条 `step` 系统：Jolt 与自研最小 AABB/球/胶囊窄相两套都做成可选构建参数、默认全 OFF，这样启用任一套都不改 ABI，也不动许可普查与包体（默认 OFF 是同时保住 `check_licenses.py` 与 M4-04 零 DLL 合同的前提）。**脚本没有内置 VM**：C ABI 本身就是脚本缝，语言由宿主决定，mr 侧承诺的是头是纯 C、符号是平 C 名、材质可按名字反射（`mr_material_param_count`/`mr_material_param_name` + `mr_material_set_float`，不暴露 UBO 偏移）、实体可枚举；证明臂是一段 Python `ctypes` 脚本驱动 `mr.dll` 跑 create → begin_frame → destroy（标准库、零新依赖）。
- **发布合同的边界**：M4-04 冻结的是静态 CRT + 零 DLL + 白名单 134 文件，`tools/check_docs.py:38` 的 `FROZEN` 表把包体七键与类别分解钉死。M7-00 的 `mr.dll` 只活在构建树、不进包；把 ABI 制品正式分发需要第二件制品与单独重钉，登记为清单开放项 11。
- **迁移代价**：`src/app/`（`main.cpp` + `mr.rc.in`）按「宿主拥有窗口与事件循环」的决定移到 `sample/app/` 作为示例宿主，`add_executable(mr ...)`（`CMakeLists.txt:319`）与 `configure_file`（`:333`）跟着改路径；exe 名、PE 资源、console 子系统与启动行字节不变。代价是 6 份门禁直接读 `src/app/main.cpp`（`out/m4-03-verify.sh:58`、`out/m5-03-verify.sh:81`、`out/m5-04-verify.sh:81`、`out/m5-05-verify.sh:68`、`out/m5-06-verify.sh:73`、`out/m6-01-verify.sh:69`）必须同批改路径并重跑内嵌链，文档另有 21 处 `src/app` 行级引用，按「就地标注、不重写历史记录」处理。新 CTest 目标 `mr_capi` 会把 `add_test(` 计数从 5 抬到 6，release-notes「单元测试」行随之重钉。（**S3 已执行，2026-11-01**：本条的搬迁已落地——`sample/app/main.cpp` 与 `sample/app/mr.rc.in` 逐字节等于迁移前的 `src/app/` 两份文件、`src/app/` 目录已删除；`add_executable` 现居 `CMakeLists.txt:321`、`configure_file` 现居 `:335`，`:333 → :335` 是本条之外唯一的行号位移，来源是 `add_executable` 上方新增的两行理由注释。exe 名、PE 资源、console 子系统与启动行字节不变这条判据达成；6 份门禁的路径 **6/6** 改完且脚本行号未动，**重跑实况 1/6**——其余 5 份自 M6-01 把变体从 38 抬到 42、SPIR-V 期望表从 40 抬到 44 起就卡在自己的结构断言上（即 M6-01 风险④ 登记的口径迁移债），路径改动本身改用每份门禁的第一段静态断言逐字回放来证明。「21 处文档引用」实测为 **39 行含 `src/app`、其中 17 行带 `src/app/<文件>:NNN` 行级引证**，全部按就地标注处理、历史记录未改写；就地标注后含旧路径的行增至 43 行（增量是日期注里点名旧路径），行级引证仍是 17 行、一条没新增。收口时把可跑的那份 `out/m6-01-verify.sh` 从仓库根整跑了一遍，六段全绿、末行 `M6-01 verify: PASS`、退出码 0（`out/m7-00-s3-m601-gate.log`）——它的第 3 段就是「84 份着色器产物 0 变化」的现役口径证明，第 4 段 12 条历史像素臂逐条 `baseline <arm>: identical`；内嵌链本身仍未整跑，终点照旧卡在 8 行新增 FP 名字。）
- **S1 实际落地的形态（2026-11-01）**：`include/mr/mr.h`（109 行，C11、纯 ASCII）是唯一的公开头，落 `MR_API`（Windows 只在 `MR_BUILD_SHARED` 下 `__declspec(dllexport)`、其他平台同宏下 `visibility("default")`、静态形态为空——导出是库自己的事，宿主拿到的永远是平名字）、`MrResult` 六值、不透明 `MrRenderer`、size-first 的 `MrDesc`（9 字段）与 `MR_DESC_INIT`，加表 4 冻结的 4 个函数。`MR_ABI_VERSION` 与 `MR_VERSION_STRING` 由 `include/mr/mr_version.h.in` 经 `configure_file` 生成到构建树，实现的就是上面「派生自 `project(mr VERSION 0.1.0)`、树内唯一手写版本号」那条：实测宿主打印 `ABI 0 | libmr 0.1.0`。门面 `src/api/capi.cpp` 只有一个 `Session{Window, Device, Renderer}`，由库 `new (std::nothrow)` 分配、只由 `mr_destroy` 释放，整批内部调用包在 `try/catch(const std::exception&)/catch(...)` 里把异常折成 `MR_ERR_INTERNAL` 文本；`mr_begin_frame` 的 dt 钳到 `[0, 0.1]`，跳过「场景还在路上」的帧仍算 `MR_OK`。错误文本走 `mr_get_last_error(buf, capacity)`：容量 0 或空指针是 `MR_ERR_INVALID_ARGUMENT`，缓冲不够时拷 `capacity-1` 字节补 NUL 并返回 `MR_ERR_OUT_OF_MEMORY`（`MrResult` 里这条注释就写在枚举值上）。构建侧是 `libmr` SHARED（`OUTPUT_NAME mr`）+ `mr_api_host`（`sample/api/host.c`，只 include 公开头、只链导入库），制品落 `${CMAKE_BINARY_DIR}/abi/`。
- **S1 暴露出来、之前没写进冻结的两条约束**：① **公开头必须纯 ASCII**。`/utf-8` 挂在 `mr_build_options` 的 PRIVATE 侧，`libmr` PRIVATE 链 `mr_core` 时不继承它，宿主更不会——S1 首轮就在 `sample/api/host.c` 的编译里吃了 `warning C4819`（系统代码页 936），因为注释里引了清单的中文表名。链接方向隔离（正是「公开面必须是另一棵树」想要的效果）顺带把编译选项也隔离了，所以公开头里的任何非 ASCII 都会变成警告、进而变成 CI 失败（`tools/ci_windows.sh` 的判据是 `warning lines=0`）。② **门面不 dequeue 窗口事件**，只 `SDL_PumpEvents()`，因此内建便利窗口不响应 resize/焦点/最小化——那属于 `mr_create_attached` + `mr_notify_*` + `mr_push_event`（M8）的表面。可观测后果是同一参数下 CLI 比 spike 宿主多 1–3 个资源（实测 CLI 204/205/204、宿主 202/202/202，peak 都在 116–120 抖动），恒定判据因此是「`0 live` 且 created==released」而不是绝对数；S4 的像素等价臂还必须显式对齐曝光（渲染器默认 `1.00`，CLI 的 `--exposure` 默认 `1.10`），否则基线对不上。
- **S2 实际落地的形态（2026-11-01）**：符号表这条冻结记录现在真的在被核对。`CMakeLists.txt:382-391` 用 `MR_CAPI_SYMBOLS` 四项在配置期写 `${CMAKE_BINARY_DIR}/api-manifest.txt`，`tools/check_capi.py`（601 行，纯标准库）拿它对三样东西：公开头里 `MR_API ... mr_xxx(` 形式的声明集（双向取差，改名与漏报都红）、名字形状（前缀 `^mr_[a-z0-9_]+$`、无重复、无 C++ 修饰名）、可选的 `--dll` 臂（自解 PE 导出表逐名核对，缺项/多项/纯序数项都红；导入表里出现 `SDL3.dll` 模块或 `SDL_*` 符号即红——这才是「SDL 不跨界」的可执行判据，光看头是不够的）。第 6 个 CTest 目标 `tests/test_capi.c`（169 行，C11）把 ABI 的形状钉成可运行的断言：`MR_DESC_INIT` 与 size-first 布局（`_Static_assert(offsetof(MrDesc, size) == 0)`）、六个枚举器的具体值、版本宏确实是配置期展开的（串里没有 `@`），以及 `mr_get_last_error` 的缓冲合同用金丝雀字节实测四种容量（0 / 4 / 文本长 / 文本长+1），越界写会立刻把 `@` 踩掉。这套判据全都不开设备，所以第 6 项在 Release/Debug 都只花 0.06/0.10 s，GPU-free 的 runner 也跑得动。实测：`abi/mr.dll` 导出恰 4 个、`abi/mr.exp` 的字符串独立交叉核对同一批名字、导入表 11 个模块 378 个符号全是系统 DLL，`bin/` 仍 0 份 DLL（测试 exe 落 `abi/`，因为它加载的模块就在隔壁）。
- **S2 暴露出来的两条新约定**：① MSVC 的 C11 模式下 `#include <assert.h>` 会毒化 `static_assert(offsetof(...))`（三条错：`C2275`/`C2065`/`C2057`），而 `<stddef.h>` + `static_assert` 与 `_Static_assert` 都绿——C 侧的布局断言因此统一写 `_Static_assert` + `<stddef.h>`。② **合成夹具只证明自洽，不证明格式正确**：普查器第一版把 `IMAGE_EXPORT_DIRECTORY` 的字段整体读高 4 字节（`NumberOfFunctions` +20、`NumberOfNames` +24、`AddressOfFunctions` +28、`AddressOfNames` +32、`AddressOfNameOrdinals` +36，目录 40 字节），`--selftest` 因读写同错而全绿，真模块一跑就 `rva 0x642e726d is not inside any section`。因此这条升格为维护规则：PE 解析的每一臂都要既对真制品跑、也拿链接器自己的制品（`.exp`）交叉核对，23 条 selftest 判据里每条失败模式都必须为自己的理由而红。另有一条**未验证**的边界记在清单「S2 实施快照」偏差①：ELF/Mach-O 上把 `mr_core` 的目标文件链进共享模块会连带发布整张内部符号表，导出面天然不等于清单，要收窄得加 version script 或 `-Wl,--exclude-libs`；没有真 runner 就没实测，所以 `--dll` 臂对非 PE 直接带理由拒绝，也没顺手加 `CXX_VISIBILITY_PRESET hidden`（MSVC 忽略它，加了只会重编一个 TU，是个假修复）。
- **明确不承诺**：C++ 虚接口/COM 式插件 ABI、把 SDL 改成 PRIVATE、把 `mr.dll` 打进发布包、ECS 存储/预制体/动画图/UI/音频、场景描述格式与 cooked 容器、任何脚本 VM、物理实现本身、把 CLI 改写成 C API 宿主（74 个 flag、94 处显式 `--driver direct3d12` 启动点与日志行形状是门禁契约，原样保留）、着色器热重载、Metal 运行期。

### 5.44 历史门禁口径迁移与 ABI 追加面（M6-02 与 M7-00 S4，2026-11-01 设计已冻结，尚未实施）

这一节记两件同日冻结的事：一笔是 M6-01 留下的**门禁口径债**（清单「M6-02 历史门禁口径迁移」），一笔是 S4 逼出来的 **ABI 追加面**（清单「M7-00」表 6）。两者机制上无关，但顺序上必须同一轮讲清楚：S4 要改 `include/`、`src/`、`CMakeLists.txt`，而口径迁移只改 `out/*.sh`——混在一批跑里，红了无法归因。

- **历史门禁为什么会过期**：`out/mNN-verify.sh` 的产物段是「当时现役树」的快照比对，脚本把分母硬编码在断言里（`[ "$now_dxil" = "38" ]`、`assert len(frozen) == 40`、`cmake.count("\nmr_add_shader_variant(") == 38`），快照文件本身按里程碑累积（`m4-07` → `m5-01` → `m5-04` → `m6-01` 88 行）。M6-01 用薄包装（三个 `*_fp.slang` 各 `#define` 后包含原入口）加一份 compute 把变体从 38 抬到 42，旧 76 份字节不变、新 8 份只存在于新快照，于是**旧门禁的分母成了假的**。这不是回归，是 add-only 演进的必然代价，M6-01 风险④ 当时就把它登记成一笔要单独偿还的债。
- **迁移只动「查找」和「分母」，不动「强度」**：重钉的对象是三样——读哪份累积快照（`out/m5-04-shader-md5.txt` → `out/m6-01-shader-md5.txt`）、半张表该有多少行（40/38 → 44/42）、变体计数（38 → 42）。逐字节判据一条都不删：`assert not new and not changed and not gone`、`md5sum -c`、像素臂的 `cmp`、以及「缺席只允许那四个 `ibl_env.*` 名字、新增名一律致命」的精确允许集。改判据的输出措辞（`echo` 段标题与 `print` 结论行里的 76/38/40）同样是必需的——脚本自己印出的数字如果还是旧的，那门禁就在对自己撒谎。惯例沿用 M4-02/M5-01/M5-04 已写进脚本的 `supersession:` 注释：**新代码就地注释，历史快照文件与已归档日志一个字节不改**。
- **「时代纯度」并没有丢，只是换了地方**：重钉后 `m5-0x` 那几份不再断言「那个时代只有 38 份产物」，但 76 份 pre-M6-01 行对 `out/m5-04-shader-md5.txt` 逐字节的交叉核对仍在 `out/m6-01-verify.sh` 第 3 段里，8 行新增记在 `out/m6-01-shader-delta.txt`。判据没有变松，只是不再由五份脚本重复表达。
- **S4 的两条合同缺口是「先做能做的」的顺序代价**：`mr_create` 把字节码目录钉成可执行文件目录的 `shaders/`，S1 靠 `mr_api_host` 的 POST_BUILD 整目录拷贝把它变成免费的（甚至特意写下「拷产物而不是给 ABI 一个 shader 路径」）；到 ctypes 臂，宿主进程是 `python.exe`，那个默认值直接失效——表 5「FFI 可达」在现 ABI 下只能证到「设备建成但读不到字节码」。同理，表 5 的像素等价臂需要一张 BMP，而 v0 冻结的 4 个函数里没有截图入口。两条都靠「0.x 只增不改」这条已冻结的规则合法化：`MrDesc` 尾部加字段 + 第 5 个导出，不改任何既有函数签名。**这次追加同时暴露 size-first 的第一处真实内存安全细节**：v0 宿主的 `sizeof` 是 56、新布局是 64，若只把 `desc->size < sizeof(MrDesc)` 放宽成 `< MR_DESC_V0_SIZE` 就照读尾部字段，会越界读宿主没提供的 8 字节——所以「按 size 判据接受 v0」与「按字段各自守卫可读性」必须同批写，这条是清单表 6 的硬判据。
- **像素等价臂需要一条反向对照**：三条宿主形态（C++ CLI / C 宿主 / Python FFI）产出逐字节相同的 BMP 才是「ABI 层没变成第二套渲染器」的证明；而三臂相同本身可能是假阳性（例如都退化成同一张无内容图），所以门禁还要证「把 CLI 的 `--exposure` 换回它自己的默认 1.1 时，那张图必须不同」。同类做法在 M6-01 的 8 灯孪生臂里已经用过（先要求逐字节，再给一条能失败的对照）。
- **本轮没有实测到的**：内嵌链 `m1-08` → `m0-close` → `m3-11` → `m3-10` 的整跑时长与像素结果、三份 BMP 是否真能逐字节对齐、`MR_DESC_V0_SIZE` 在 MSVC 的 C11 模式里能否作为常量表达式（退路是字面量 `52u` + `_Static_assert`）、ctypes 两跑的退出码。这些都归实施轮，冻结文本里只留了预跑过的算术与探针（`out/m6-02-proxy-probe/`）。

## 6. glTF 资产管线

### 6.1 数据流

```text
.glTF/.GLB
  → asset::AssetLoader worker 线程（默认路径，M3-04）：tinygltf 解析（JSON/二进制缓冲、URI 回调、图片回调；KTX2 在图片回调内用 libktx 读入/转码）
    —— 或主线程直接调用（首个模型阻塞式装载 / --no-async-load）
  → 导入器规范化（节点表/TRS/世界矩阵、网格 primitive、材质、图片、sampler、包围盒、动画通道、skin 与关节影响、morph 增量与权重切片；Draco primitive 在此按需解码并注入 accessor/索引）
  → asset::Scene（扁平顶点/索引 + 带世界/法线矩阵的 primitive + material/image/sampler + nodes/animations/skins/morphs）
  → 主线程 poll() 收到 Ready → Renderer 待上传槽（单槽 latest-wins）
  → 分块 GPU 上传（--load-budget 字节预算 + --load-slice 时间片）：顶点/索引、每图 sRGB/线性纹理（KTX2 按压缩链逐级直传，其余图片生成 mip）、morph 增量缓冲
  → 一帧内换入：等自有 fence → 旧纹理进延迟销毁队列 → scene_ 与派生 CPU 状态整体替换 → 补齐管线变体 → 重建 sampler/材质/实例/调色板/morph 缓冲 → 释放 CPU 副本
  → 每帧动画（可选）：采样 TRS 轨道与 morph weights → 按父先于子合成世界矩阵 → 更新图元 AABB/法线矩阵与附着灯 → 重算蒙皮调色板与 morph 状态块
  → 每帧绘制列表（视锥剔除 → 不透明/半透明/透射排序 → 按实例键合批 → 静态/morph/skin/skin+morph 四种顶点管线段）
  → HDR 通道（多采样时 resolve 到 1×；天空背景 → 不透明 → `--no-oit` 半透明）→ 透射通道（可选，M5-03 起；M5-04 起同一通道按 `diffuseParams.z` 混合镜面折射与扩散透射、按 `.w` 走逐通道色散：pass 之间把 1× HDR 拷进 `sceneColorCopy`，再以独立 `transmission.frag` 渲染回多采样或 1× HDR）→ OIT 累加（可选，同样 resolve）→ bloom 金字塔（可选：prefilter + 5 降采样 + 5 原地升采样，M3-08）→ tonemap（曝光 → bloom 合成 → ACES → sRGB 编码）→ FXAA（可选，M3-08）→ 交换链/截图
```

解码始终在 worker（除首帧与 `--no-async-load`），GPU 调用始终在主线程；两条路径产出的 `asset::Scene` 与上传字节逐字节一致（见 §5.18 与 §10.5）。KTX2 的 BasisU 转码与 Draco 几何解码也在同一 worker 内完成（§5.20、§5.21），因此首次 libktx 初始化与 Draco 解码延迟不会落到渲染线程。

### 6.2 导入规范

**网格**

- 规范顶点布局（96 B）：位置 `float3`、法线 `float3`、切线 `float4`、UV0 `float2`、顶点色 `float4`，以及蒙皮用的 `joints`（uvec4）与 `weights`（vec4）；缺省属性填默认值，未蒙皮顶点的 `weights` 为零。
- 索引统一转换为 `uint32`，简化管线；代价是显存增大，M3 再按需压缩。
- 只接受三角形列表（`TRIANGLES`）；strip/fan/其他 primitive mode 先拒绝并给出明确日志。
- `KHR_draco_mesh_compression`（M3-07）：primitive 必须有 indices、不得带 morph targets，扩展映射中的属性 accessor 不得 sparse、必须是 FLOAT 且非归一化（量化 accessor 不与 Draco 组合，M5-05 起显式报错，见 §5.40）；解码只针对选中场景实际遍历到的 primitive，按 mesh/primitive 惰性执行一次（共享 mesh 不重复解码）。属性值按 accessor 的 componentType 写出（normalized 整数保留原值，由 `AccessorDecoder` 归一化），索引统一 uint32；Draco 会重排点/面顺序并旋转角点，导入器不承诺索引流与未压缩孪生逐元素相同。详见 §5.21。
- 处理 accessor 的 `byteOffset`、`byteStride`、normalized、sparse；缺法线时按面积加权生成；缺切线时留空，由片元着色器用屏幕空间导数构造 TBN（与 glTF 规范 MikkTSpace 的偏差已记录，M2 评估引入 MikkTSpace）。
- 从解码后的 POSITION 计算局部 AABB（accessor 的 `min`/`max` 不读取——量化资产里它们也是量化值，M5-05 起用测试钉住，见 §5.40）。负 determinant 节点在导入时翻转每个 primitive 的三角形绕序，并记录警告；法线使用逆转置矩阵，双面材质在片元中按 `SV_IsFrontFace` 翻转。
- 图片在 CPU 侧按槽位生成 sRGB/线性两份 GPU 纹理；同一图片被多材质引用时共享，行对齐与 mip 见 §5.4。
- **几何复用（M2-05）**：解码以 `(mesh, primitive, 是否镜像)` 为键缓存 `GeometryRange`（索引区间 + 局部 AABB），命中就只追加一个 drawable、不再重复解码顶点/索引。不做复用则 N 个引用同一 mesh 的节点会产生 N 段不同的 `firstIndex`，实例合批的键永远不相等（见 §5.10）；镜像变换必须单独成段，因为绕序修正烧进了索引缓冲而不是运行期处理。

**节点与场景**

- 支持 `scene`/`scenes` 选择；默认使用 `scene` 或第一个场景。
- 节点保留 `matrix` 或 TRS；带 `matrix` 的节点保持原矩阵，不参与 TRS 动画，其子节点照常继承。导入期遇到剪切变换时警告（法线用逆转置），负缩放按 determinant 翻转绕序。M3-01 起 TRS 节点每帧按动画姿态合成世界矩阵（见 §5.15）。
- 世界矩阵按层级递归计算，深度上限 64；多 primitive 的 mesh 展开为多个绘制项，共享同一节点的世界变换与包围盒。

**动画（M3-01）**

- 只接受 `translation`/`rotation`/`scale` 三种 TRS path；`KHR_animation_pointer`、未知 path、matrix 节点与场景外节点的通道跳过并计数 warning。`weights` 通道自 M3-03 起支持，落在没有 morph 切片的节点上时跳过并 warning（见 §5.17）。
- 输入时间必须是未归一化 FLOAT SCALAR 且严格递增；输出 VEC3/VEC4 必须与 path 匹配，CUBICSPLINE 使用 3× 关键帧（入切线、值、出切线）；rotation 关键帧归一化。
- 缺失 sampler、重复 node+path、非法 accessor 等通道跳过并 warning；全部通道被跳过的 clip 丢弃。clip 时长为有效通道输入时间最大值，被跳过的通道不延长时长。

**蒙皮（M3-02）**

- `skins[].joints` 必须指向选中场景内的节点，`inverseBindMatrices` 为 MAT4 FLOAT 且计数等于关节数；缺失时一律补单位矩阵。skin 无关节、关节越界或数量超过 1024 时标记该 skin 无效并 warning，引用它的图元按不蒙皮绘制，不使整个资产失败。
- 只读取 `JOINTS_0`/`WEIGHTS_0`；JOINTS 接受 UNSIGNED_BYTE/UNSIGNED_SHORT，WEIGHTS 接受 FLOAT 或归一化 UNSIGNED_BYTE/UNSIGNED_SHORT。每顶点保留最多 4 个有效影响：越界 joint 与负/非有限权重丢弃，剩余权重重新归一化；全零时回退 joint 0。`JOINTS_1..n`/`WEIGHTS_1..n` 忽略并计数 warning。
- 蒙皮图元记录所属 skin 与逐关节影响 AABB；世界包围盒由调色板变换这些局部 AABB 得到，网格节点自身变换被忽略。非蒙皮或回退图元继续使用节点变换与普通局部 AABB。
- 渲染器为每个蒙皮节点分配连续调色板区间；单 skin 1024 关节、全局 65536 矩阵，超限回退绑定姿态。`--no-skinning` 关闭整条 GPU 蒙皮路径用于 A/B 与回归。

**变形目标（M3-03）**

- 只支持相对（additive）morph 增量的 `POSITION`/`NORMAL`/`TANGENT` 三类；`mesh.extras.targetAttributes`（或 primitive extras）声明为绝对的属性被丢弃并 warning，绝不与相对增量混用。未知属性忽略并计数。
- 每个目标的每类 accessor 必须是 VEC3 且计数等于顶点数；类型默认 FLOAT 非归一化，M5-05 起按 `KHR_mesh_quantization` 的类型表额外接受 POSITION 的 BYTE/SHORT（归一化与非归一化）与 NORMAL/TANGENT 的 BYTE/SHORT（必须归一化），增量经 `decode()` 解码（FLOAT 路径恒等，见 §5.40）。不合格只丢该目标（或该属性）并 warning；被丢目标保留自己的权重槽（增量为零），所以 `mesh.weights` 与动画切片的索引始终与 glTF 一一对应。每图元最多 16 个目标、全场景最多 2 Mi 个 float4 增量（32 MiB），超限分别截断或整块作废并 warning。非有限分量按零处理。
- `mesh.weights` 缺省补零，长度不足时按声明目标数补；每个节点得到 `nodeMorphWeights` 切片，多 primitive 的 mesh 各图元的窗口依次落在同一节点切片内。`weights` 动画通道按 STEP/LINEAR/CUBICSPLINE 采样进 `AnimationPose::weights` 的同一切片。
- 权重策略：单个权重钳到 `[0,1]`（负数与非有限记 0），只有**总和 > 1** 时才整片除以总和；先 morph 后 skin；包围盒用与权重无关的保守上界。`--no-morph` 关闭整条路径用于 A/B 与回归。

**KTX2 与 BasisU（M3-06）**

- 识别 KTX2 的三种入口：12 字节魔数、`mimeType == "image/ktx2"`、URI 以 `.ktx2` 结尾；三者任一命中就走 libktx，解码失败再按核心图片源回退。`KHR_texture_basisu.source` 优先，核心 `texture.source` 作为兼容回退；`--no-ktx2` 仍优先 basisu 源（转 RGBA8），不会自动改用核心 PNG。
- 只接受 2D、单层、非立方图、非数组；BasisU（UASTC/ETC1S）转 BC7，原生 RGBA8 取 level 0，原生 BC7 直传（要求完整链）；其它原生格式报出格式名。BasisU 缺级时转 RGBA8 level 0 并 warning，mip 由 M3-05 生成；原生 BC7 缺级或遇 `--no-ktx2` 无法降级，只能靠核心源兜底。
- 压缩纹理的 sRGB/线性视图按材质槽位建立；完整链直接上传、不重新过滤；同一图被两类槽位引用时两份视图各存一份块。KTX2 自带的 sRGB 标记不参与用途判断。
- 生产建议：baseColor/emissive 用 sRGB KTX2，normal/MR/AO 用线性 KTX2；导出时带上完整 mip 链，否则会退回 level 0 + 运行时生成；同时保留核心 PNG/JPEG 源，可覆盖坏文件、不支持格式与原生 BC7 的降级路径。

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
| `KHR_texture_transform` | 十二个贴图槽各自支持 offset/rotation/scale，`uv' = offset + R·diag(scale)·uv`；GPU 每槽 32 B（见 §5.13/§5.36/§5.37） |
| `KHR_materials_unlit` | 只输出 baseColor（仍做 alphaMask 裁切、仍投射 MASK 阴影）；emissive 与光照忽略（M5-01，见 §5.36） |
| `KHR_materials_ior` | `ior` 缺省 1.5，仅接受 0 或 ≥1；替换电介质 f0，金属不受影响（M5-01，见 §5.36） |
| `KHR_materials_specular` | `specularFactor` ∈ [0,1] 缩放 f0/f90，`specularColorFactor` 可 >1 且先乘纹理再 clamp；两槽都支持 UV 变换（M5-01，见 §5.36） |
| `KHR_materials_clearcoat` | `clearcoatFactor`/`clearcoatRoughnessFactor` 缺省 0、∈[0,1]；支持 `clearcoatTexture`（线性 R）与 `clearcoatNormalTexture`（线性法线 + `scale`），`clearcoatRoughnessTexture` 只解析校验、按因子回退并 warning（M5-02，见 §5.37） |
| `KHR_materials_sheen` | `sheenColorFactor` 缺省 (0,0,0)、`sheenRoughnessFactor` 缺省 0、∈[0,1]；`sheenColorTexture` 按 sRGB 采样，`sheenRoughnessTexture` 只解析校验、按因子回退并 warning（M5-02，见 §5.37） |
| `KHR_materials_anisotropy` | `anisotropyStrength` ∈[0,1]、`anisotropyRotation` 为弧度；`anisotropyTexture`（线性，RG = 方向、B = 强度）；只改直接光镜面，IBL 仍各向同性（M5-02，见 §5.37） |
| `KHR_materials_iridescence` | `iridescenceFactor` ∈[0,1]、`iridescenceIor` ≥1、厚度上下限有限非负；`iridescenceThicknessTexture`（线性 G），`iridescenceTexture` 只解析校验、按因子回退并 warning（M5-02，见 §5.37） |
| `KHR_materials_transmission` | `transmissionFactor` 缺省 0、∈[0,1]；`transmissionTexture`（线性 R）支持 UV 变换；`transmissionFactor > 0` 且非 unlit、非 BLEND 时进入独立 `transmission.frag` 通道（BLEND 交给 OIT 并 warning，unlit 按不透明处理；M5-03，见 §5.38） |
| `KHR_materials_volume` | `thicknessFactor` 缺省 0、有限非负；`thicknessTexture`（线性 G）支持 UV 变换；`attenuationDistance` 缺省 +∞、必须 >0，`attenuationColor` 缺省 (1,1,1)、∈[0,1]；没有 `KHR_materials_transmission` 时整段忽略并 warning（M5-03，见 §5.38） |
| `KHR_materials_diffuse_transmission` | `diffuseTransmissionFactor` 缺省 0、∈[0,1]；`diffuseTransmissionTexture`（线性 A）与 `diffuseTransmissionColorTexture`（sRGB RGB）各支持 UV 变换；有效因子 >0 且非 unlit、非 BLEND、未被镜面 transmission 覆盖时进入同一条 `transmission.frag` 通道（覆盖/降级各 warning 一次；M5-04，见 §5.39） |
| `KHR_materials_dispersion` | `dispersion` 缺省 0、有限且 ≥0；只在 `KHR_materials_transmission` 有效且 `KHR_materials_volume` 存在时生效，逐通道 IOR 折射（`halfSpread = (max(ior,1)−1)×0.025×dispersion`）；缺前置条件时 warning 并忽略（M5-04，见 §5.39） |
| `alphaMode` | 已实现 OPAQUE/MASK/BLEND；BLEND 使用混合管线、关闭深度写、按视深排序 |
| `doubleSided` | 关闭背面剔除；双面光照按 `SV_IsFrontFace` 翻转法线 |
| `sampler` | 过滤/wrap 映射为 SDL_GPU sampler 缓存键；缺省 repeat/linear；未引用的 sampler 回退默认 |
| `texCoord` | 仅支持 UV0；核心 `textureInfo.texCoord` 或扩展覆盖值非 0 时警告并回退到 UV0（M2-08） |

**纹理坐标与色彩空间**

- glTF 图片原点与 SDL_GPU 纹理坐标原点都在左上角，**不做 V 翻转**；用 checker/UV 网格资产验证。
- 颜色贴图（baseColor、emissive、specularColor）用 sRGB 纹理格式，数据贴图（normal、MR、AO、specular）用线性格式；不要同时做手动 gamma 与硬件 sRGB 转换，避免双重编码。
- mip 1..N 默认由 `mip_filter` compute 逐级 2×2 盒式平均写入 scratch，再由 `mip_copy` 逐 texel 拷进目标 mip（RTV 完成 sRGB 编码，线性目标在 compute 侧预量化以匹配 UNORM 舍入）；法线贴图每次平均后重归一化。`--no-gpu-mip` 退回 CPU 链（sRGB 先解码到线性再平均）。KTX2 的完整 BC7 链直接来自容器、不经过该生成器；缺级与 `--no-ktx2` 时只有 level 0 进入生成器（M3-06）。

**扩展策略**

- `extensionsRequired` 中出现不支持的扩展：加载失败并输出扩展名，不做静默降级。
- `extensionsUsed` 中不支持的扩展：警告后忽略。
- 已支持：`KHR_lights_punctual`（M2-07，见 §5.12）、`KHR_texture_transform` 与 `KHR_materials_emissive_strength`（M2-08，见 §5.13）、`KHR_materials_unlit`、`KHR_materials_ior` 与 `KHR_materials_specular`（M5-01，见 §5.36）、`KHR_materials_clearcoat`/`KHR_materials_sheen`/`KHR_materials_anisotropy`/`KHR_materials_iridescence`（M5-02，见 §5.37）、`KHR_materials_transmission` 与 `KHR_materials_volume`（M5-03，见 §5.38）、`KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion`（M5-04，见 §5.39）、`KHR_texture_basisu`（M3-06，见 §5.20）、`KHR_draco_mesh_compression`（M3-07，见 §5.21）、`KHR_mesh_quantization`（M5-05，见 §5.40）、`KHR_materials_variants`（M5-06，见 §5.41；变体只换图元材质索引，选择是加载期 `--variant NAME|N`，无运行期切换）、`MSFT_lod`（node 级，M3-09，见 §5.23；材质级不支持）、核心 glTF 节点 TRS 动画（M3-01，见 §5.15）、核心 glTF 蒙皮（M3-02，见 §5.16）与核心 glTF 变形目标 + `weights` 动画（M3-03，见 §5.17，非扩展）。`KHR_animation_pointer`、`JOINTS_1..n` 与声明为绝对的 morph 属性当前跳过并 warning；量化 accessor 与 Draco 的组合、`EXT_meshopt_compression` 明确不支持并报错。
- 上述列表未覆盖的扩展明确不支持；必需扩展缺失、Draco 被 `--no-draco` 关闭但资产仍依赖压缩几何，或 KTX2 无可用源时给出可执行的错误信息。

### 6.3 资产注册表与缓存

**已落地（M1-08，机制见 §5.27）**：渲染侧不再只有一份「待上传槽」。同一模型第二次被请求时 `requestModelLoad()` 用键直接查到条目，worker 不再解码、总线不再上传，命中在下一帧装完；两个不同模型引用同一张外部贴图时共用同一份 GPU 纹理。这条路径上的四半：

- **加载不再阻塞**：解码在 `asset::AssetLoader` 的 worker 线程，上传按预算分帧，换入在一帧内完成（§5.18）。首个模型与 `--no-async-load` 仍走阻塞路径，两条路径都有耗时日志。
- **CPU 副本已释放**：换入后 `releaseSceneCpuCopies()` 用 swap-with-empty 归还 `vertices`/`indices`/`images[i].rgba`/`morphs[i].deltas` 的**容量**（`clear()` 不缩容），`load_stress.glb` 实测归还 79.31 MiB；运行期仍需读的 `primitives`/`materials`/`nodes`/`skins`/`animations`/`lights`/morph 元数据/包围盒保留（§10.5）。注册表条目只额外保留这些**元数据**的深拷快照，重数组照样为空。
- **替换与销毁**：图片纹理进 `RetiredTargets` 队列按在飞 fence 计数回收，buffer 在 `waitForAllFences` 之后直接 reset；替换路径从不调用 `SDL_WaitForGPUIdle`。淘汰只可能在换入点发生（写成 `MR_ASSERT`），正在显示与正在分帧上传的条目永不淘汰。
- **共享的三个层次**：图像视图按 `sourceKey + 通道 + 法线 + mip 模式 + 格式 + 尺寸 + 级数` 跨条目共享并引用计数；sampler 全局按内容去重（跨换入存活，不计 refs）；管线是变体级缓存且跨换入复用（§5.26）。几何不共享——见下。

**仍缺（留给 M4）**：① **跨模型几何共享**——导入器把整个场景的顶点/索引拼成一对 buffer，要按 mesh/accessor 切键得先改造成 per-mesh 块，注册表只能整场景同生同灭；② mesh/材质级引用计数与 out-of-core 流式驻留（条目级 LRU 已有，但预算单位是整场景）；③ 运行期文件监听与显式失效 API——键含 size/mtime，编辑器存过一次盘就必然未命中，`--no-asset-registry` 或重启是唯一手段；④ 磁盘缓存/持久化注册表；⑤ 把注册表暴露给第二个消费者或做成线程安全。重复 `--load-during` 同一模型现在只花一次解码与一次上传，第二次是命中；GPU 峰值仍由「先退役旧槽」与 `--registry-gpu-mib` 共同约束。

## 7. 场景、光照与剔除

- **场景图（已实现）**：glTF 节点递归展开为多个绘制项；M3-01 起保留节点层级与父先于子遍历序，图元与 punctual 灯挂到节点，动画逐帧更新世界矩阵、AABB 与灯位姿；M3-02 起蒙皮图元另持 skin 引用，关节节点同时作为普通节点参与姿态合成。没有独立 ECS/组件系统，相机仍不在场景图中。
- **相机（已实现）**：单个透视相机，60° 垂直 FOV，轨道与飞行两种模式；轨道支持旋转/平移/滚轮缩放，飞行支持 WASD/QE、相对鼠标、Shift/Ctrl 调速与俯仰限制 ±89°；失焦释放鼠标。初始取景按场景 AABB 自动适配（有动画资产使用动画包围盒并集），正交投影留给阴影。
- **灯光（已实现）**：M2-07 起读取 `KHR_lights_punctual`——第一个 directional 取代内置太阳并拥有唯一阴影，point/spot 按重要性保留最多 8 个经前向循环着色（§5.12）；没有灯的资产保持内置太阳。M3-01 起灯节点随动画更新位置/方向，关键光方向变化会重算阴影矩阵，但选择集合固定。环境光默认走 GPU 预计算的 IBL（§5.8），`--no-ibl` 或预计算失败时回退半球天空/地面近似。`--no-gltf-lights` 完全退回内置太阳，`--light-scale` 校准导入强度。Forward+ 2D 分簇已于 M6-01 完成 P2（§5.42：非 key 候选 >8 且存在有限范围灯时自动启用，`--forward-plus`/`--no-forward-plus` 可强制；仅 `range > 0` 的 point/spot 进分簇池、上限 256，其余非 key 灯仍走 8 个全局槽），触发自动激活的场景不再按 8 个 punctual 截断；未启用时默认路径与旧输出逐字节相同，P3 的资产/像素/性能门禁与 88 行快照已于 2026-10-31 收口（门禁 `M6-01 verify: PASS`）；点光/聚光阴影仍在范围外。
- **绘制列表（已实现）**：每个可见 primitive 一条，含首个索引/索引数、当前世界矩阵、法线矩阵、材质/纹理/sampler、AABB、双面、alphaMode 与 `skinned` 标志。不透明项按双面 → 材质 → 静态/蒙皮排序，半透明项按世界 AABB 中心视深从远到近；容器复用，运行期不逐帧分配。阴影列表单独维护，按材质排序，只含非 BLEND primitive。M3-09 起每项还带 LOD 标签（`lod` 链号 + `lodLevel`，见 §5.23），无链资产的标签恒为 `-1` 且不触发任何新分支。
- **剔除（已实现）**：CPU 6 平面视锥剔除（世界 AABB 8 角点），统计 visible/culled；阴影通道复用同一逻辑换光源视锥，且与相机剔除独立；动画与蒙皮时使用逐帧更新的图元 AABB。M3-09 在其上再加两级（§5.23）：按 `MSFT_lod` 链的屏幕覆盖比例选级别、并在末阈值以下整链丢弃，同时用一份 compute 剔除评估复核 CPU 判定（`--cull-probe`，不驱动绘制）。遮挡剔除与 GPU 驱动绘制仍在范围外。
- **包围盒（已实现）**：从解码后的 POSITION 计算局部 AABB（accessor 的 `min`/`max` 不读取，量化资产里它们也是量化值），节点变换后取 8 角点包围；节点动画在初始化时把关键帧与相邻中点姿态的并集并入场景 AABB，逐图元 AABB 逐帧更新。蒙皮图元改用逐关节影响 AABB 经调色板变换后的并集（§5.16），网格节点变换不参与；变形图元用与权重无关的保守上界（基盒 ∪ 每个目标满权位移盒，§5.17），蒙皮 + 变形图元把增量盒并入逐关节影响盒。三者都是刻意取的上界：形变/摆姿中途不会因包围盒收缩而误剔除或抖动阴影拟合，代价是最小姿态下剔除偏保守。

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
- MSAA（M2-09）：默认 4× 在 `RGBA16F`/`D32_FLOAT` 多采样目标上光栅化，通道结束 resolve 到 1× HDR；tonemap 仍只采样 1× 结果，因此曝光/ACES/截图的链路与 `--msaa 1` 完全相同。MSAA 只做几何覆盖抗锯齿，不是后处理 AA——后者（FXAA）自 M3-08 起是 tonemap 之后的独立一档，两者可叠加。
- 色调映射：曝光（EV）→ bloom 合成（M3-08，可选）→ ACES 近似 → 输出；M1 即固定为「线性 HDR → 曝光 → ACES → sRGB」这条链路，避免后期再改所有材质的输出假设。Bloom 阈值作用于曝光之后的显示参考值，所以以「屏幕上的白」为单位、随 `--exposure` 平移（§5.22）。
- FXAA（M3-08）在 sRGB 编码后的 LDR 上运行，因此只在开启 FXAA 时分配一张 `R8G8B8A8_UNORM` 离屏目标，屏幕与截图共用同一个 shader 链；关闭时 tonemap 直接写最终目标，逐字节保持 M3-07 输出。
- 交换链可能是 sRGB，也可能是 UNORM。M0 实测 D3D12 交换链为 `B8G8R8A8_UNORM`，因此在 tonemap 末端做一次精确 sRGB 编码；若未来后端返回 sRGB 交换链，则输出线性值交由硬件编码。**二者只能选其一。**
- Alpha：OPAQUE/MASK/BLEND 均可用；BLEND 在 HDR 之后由独立的累加通道收集（`RGBA16F` + `R16G16_FLOAT`），在 tonemap 通道最前面、曝光与 ACES 之前合成，因此透明层与不透明层走完全相同的色调映射链路，混合始终在线性空间进行。
- 截图（已实现）：通过独立 command buffer 从离屏 RGBA8 目标回读并保存 **BMP**；处理行对齐与上下方向，不经过交换链，因此无头模式可用。

## 10. 性能策略

- **减少 CPU 开销**：视锥剔除、按管线/材质排序、实例化合批（M2-05 已实现，见 §5.10）、避免每帧堆分配（帧分配器）、避免逐 draw 管线创建。
- **减少 GPU 开销**：不透明前到后排序、mip/anisotropy、可选的深度预通道、阴影图尺寸与更新频率控制、Bloom 使用半分辨率六级金字塔并原地加性升采样（M3-08 已实现，11 个全屏 pass 全部在 1/2 分辨率及以下，FXAA 是唯一的全分辨率后处理 pass，§5.22）。
- **后处理的成本**：bloom 与 FXAA 的代价几乎全是带宽——bloom 每帧读写 6×(1/4 面积) 与 5× 升采样的 `RGBA16F`，FXAA 读写一张 1× RGBA8。1080p 4× 同会话四路 A/B 的中位数区间 0.67–1.74 ms，全部低于 4.0 ms 预算；两个开关可单独关闭并各自逐字节回退到上一状态（§10.9）。显存 720p 5.87 / 1080p 13.18 MiB 每帧槽，只在开启时分配。
- **透明的成本上限**：OIT 的额外开销是「透明覆盖像素 × 层数」的一次 MRT 写入加两张全屏目标的读写，与 draw 数无关；权重上界 1 让 fp16 累加不会溢出，也不需要为层数分配任何东西。产品化的 300 层全屏压力资产（`oit_layers_300.glb`）在 1080p 4× 下串行化 GPU 提交跨度中位数 49.67 ms，`--no-oit` 为 38.99 ms；实例化把 302 draw 合到 3，但覆盖层数带来的带宽成本仍在（§5.11、M2-10 快照）。这是最坏情况用例，不是默认场景成本。
- **MSAA 的成本与上限**：片元着色次数不随采样数增加（无 per-sample shading），主要成本是多采样附件的带宽与 resolve；4× 每帧约 116 B/px，是 1× 的 4.8 倍。M2-10 串行化基准（1080p 4×、3 次重复中位数）：720p 4× 墙钟 1.44 ms、1080p 4× 2.72 ms、1440p 4× 4.98 ms；GPU 提交跨度中位数从 1080p 1× 的 0.44 ms 升至 4× 的 0.45 ms、8× 的 0.90 ms（墙钟主要由 CPU/呈现主导）。4K 1×/2×/4×/8× 的 GPU 提交跨度中位数为 3.20/4.37/4.32/4.72 ms，4K 8× 目标约 3.35 GiB。默认 4× 是画质/显存折中，8× 在 4K 下需显式选择（§5.14）。
- **着色器变体最小化**：默认纹理代替分支；只保留 alphaMode、法线贴图等必要维度；管线 cache key 统一。
- **纹理与带宽**：M1 用 CPU mip，M3-05 起默认由 GPU 计算着色器生成（`--no-gpu-mip` 保留 CPU 链）；M3-06 起 KTX2 的完整 BC7 链直接来自容器、绕过生成器，`--no-ktx2` 与缺级 KTX2 仍走生成链；图片单边上限 8192、每模型最多 128 张。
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

### 10.2 M3-01 动画回归（2026-10-25）

Release、隐藏窗口、`--novsync`、1080p 4×，`animation_showcase.glb`（draws 8 / shadow 6 / batches 6 / instances 7）各 3×600 帧：

| 模式 | CPU 中位数 ms | record 中位数 ms | GPU 提交跨度中位数 ms | 墙钟 ms（FPS） |
| --- | --- | --- | --- | --- |
| `--no-animation` | 0.74–1.69 | 0.73–1.67 | 0.25–1.16 | 2.02–2.23（449–496） |
| `--animation-paused` | 0.95–1.01 | 0.93–0.98 | 0.88–0.97 | 2.14–2.46（406–468） |
| 播放 | 0.81–0.96 | 0.79–0.94 | 0.98–1.17 | 2.11–2.28（439–474） |

三组差异落在会话噪声内；动画只增加主线程矩阵/AABB 与灯位姿更新，GPU 路径与静态一致。同一会话重跑 M2-10 benchmark 场景 3×600 帧，GPU 提交跨度中位数 0.92–1.04 ms、墙钟 2.08–2.12 ms，4.0 ms 预算继续有效。绝对值仅同会话/同硬件可比。

### 10.3 M3-02 蒙皮回归（2026-10-25）

Release、隐藏窗口、`--novsync`、1080p 4×，`skinning_showcase.glb` 固定在 t=1.5 s（两根柱明显弯曲），各 3×600 帧：

| 模式 | CPU 中位数 ms | record 中位数 ms | GPU 提交跨度中位数 ms | 墙钟 ms（FPS） | draws / shadow / batches / instances |
| --- | --- | --- | --- | --- | --- |
| GPU LBS | 1.35–1.73（中位 1.41） | 1.33–1.68（中位 1.37） | 0.88–1.18（中位 1.15） | 2.61–2.79（377–384） | 7 / 5 / 5 / 5 |
| `--no-skinning` | 1.11–1.72（中位 1.28） | 1.08–1.69（中位 1.25） | 0.70–1.30（中位 1.11） | 2.46–2.55（405–407） | 7 / 5 / 5 / 5 |

蒙皮开销来自 8 个调色板矩阵的 CPU 计算与每帧上传，以及顶点着色器每顶点最多 4 次矩阵乘；当前场景的差值（墙钟约 +0.18 ms）在会话漂移内，GPU 提交中位数仍远低于 M2-10 的 4.0 ms 预算。实例/合批计数不变，蒙皮与静态图元使用同一实例流但按 `skinned` 标志分流管线。绝对值仅同会话/同硬件可比。

### 10.4 M3-03 变形目标：内存、带宽与回归（2026-10-25）

**内存**（以 `morph_showcase.glb` 为例，6 个几何块 / 15 个目标）：

| 项 | 计算 | 量 |
| --- | --- | --- |
| 增量（CPU `asset::Scene`） | `Σ vertexCount × targetCount × (layout+1) × 16 B` = `425×(2×16 + 2×32 + 4×48 + 4×32 + 2×32) + 257×1×32` | 212,224 B（0.20 MiB） |
| 增量（GPU `morphDeltas`） | 同一份，加载时一次上传、常驻 | 212,224 B |
| 每帧状态（GPU） | `12 float4 × 16 B × 2 帧在飞` | 384 B |
| 每帧状态（CPU 暂存 + transfer） | `12 float4 × 16 B` 两份 | 384 B |

即 morph 的常驻代价是**增量的一份 CPU 副本 + 一份 GPU 副本**，M3-03 不做「上传后释放 CPU 侧增量」；M3-04 已把这条兑现——换入后 `morphs[i].deltas` 与其他 CPU 副本一起归还容量（§5.18、§10.5），量化压缩仍未做。上限保护：每图元 16 个目标、全场景 2 Mi 个 float4 = 32 MiB，超限整块作废并 warning。

**带宽**：顶点着色的增量读取量 = `激活目标数 × vertexCount × stride`，零权重目标被 `w > 0` 分支跳过、不产生读取。本夹具单目标满权（425 顶点 × 32 B）≈ 13.6 KB/帧，全部 15 个目标同时非零的最坏情况 = 212,224 B/帧（约 0.2 MiB/帧、@60 FPS ≈ 12 MiB/s），加上每帧 192 B 的状态上传。真实面部 morph 的典型规模（几千顶点 × 几十个目标）落在同一量级，不是带宽瓶颈；瓶颈更可能出现在顶点 ALU 与延迟上，因此零权跳过与「权重不放大」的归一化策略是首要杠杆。

**性能回归**（Release、隐藏窗口、`--novsync`、1080p 4×，`morph_showcase.glb` 暂停定位，各 3×600 帧，同会话连续跑完九次）：

| 模式 | CPU 中位数 ms | record 中位数 ms | GPU 提交跨度中位数 ms | 墙钟 ms（FPS） | draws / shadow / batches / instances |
| --- | --- | --- | --- | --- | --- |
| `--no-morph`（t=2.25） | 0.79–0.91 | 0.77–0.88 | 1.12–1.24 | 2.03–2.16（462–493） | 10 / 8 / 8 / 9 |
| 单目标满权（t=1.5） | 0.80–0.98 | 0.79–0.96 | 1.15 | 2.04–2.20（454–490） | 10 / 8 / 8 / 9 |
| 多目标混合（t=2.25） | 0.83–0.86 | 0.82–0.85 | 1.11–1.48 | 2.05–2.48（403–487） | 10 / 8 / 8 / 9 |

三档的差值全部落在会话漂移内（本机跨会话漂移约 20%，本轮 CPU 就比 M3-02 那轮低 0.4–0.6 ms，只能同会话比较），GPU 提交跨度中位数 1.11–1.48 ms 远低于 4.0 ms 预算，且 `--benchmark` 的跨度含 `morphState` 上传。draws/shadow/batches/instances 在三档之间完全一致——morph 只切换顶点管线，不改变合批与剔除计数。

### 10.5 M3-04 异步加载与运行期替换（2026-10-25）

夹具 `assets/models/load_stress.glb`（9.13 MB，仓库内此前最大资产 308 KB）：205,380 顶点 / 1,181,958 索引 / 5 primitive / 5 张图（三张 2048² + 两张 1024²，其中三张同时占颜色与数据槽位 → 8 个 GPU 视图 = 5 条 2048² 链 + 3 条 1024² 链 = 93 个 mip 级）。GPU 上传 **145.98 MiB**（几何 23.31 + 纹理 122.67），97 个作业。

| 量 | 默认（8 MiB / 4 ms） | 去掉预算（`--load-budget 100000 --load-slice 500`） | 同步（`--no-async-load`） |
| --- | --- | --- | --- |
| worker 解码 | 250–450 ms（主循环照常出帧） | 同左 | 一整条阻塞链 211.67–416.70 ms，期间 0 帧 |
| 上传窗口 | 121–147 帧 | 2 帧 | 1 帧 |
| 最重单帧提交 | 16.00 MiB（2048² 的 level 0，原子） | 87.31 MiB | 145.98 MiB |
| 上传帧 CPU 成本 | mean 5.6–5.8 / median 4.8–5.0 / p95 9.1–9.3 / max **14.7–29.5 ms** | max **318.11–359.12 ms** | 全部落在导入那一帧 |
| 加载期墙钟 | 3.68–4.33 ms（231–270 FPS） | — | 无帧可测 |
| 换入（swap） | 17.92–22.53 ms：staging 1.2–1.7 / frame fences **0.00** / deferred release 0.00 / 派生状态 6.9–7.1 / 管线与绑定 1.5–1.9 / 记账 8.1–12.5 ms | 同左 | 无（初始化期一次性） |
| 换入后稳态（280 帧） | CPU median 0.99 / p95 1.49 ms，GPU 提交跨度 mean 0.58 / max 2.45 ms，墙钟 1.60 ms（623 FPS） | 同左 | 同左 |

三点解读：

- **本项要消掉的突增量化的就是它**：单帧最重成本从 ≈355 ms 降到 ≤29.5 ms，代价是把一次阻塞摊到 121–147 帧，而这段时间主循环仍在 231–270 FPS 出帧。`frame fences` 恒为 0.00 ms 是分帧上传的直接收益——激活时队列早已排空，所以不需要 `SDL_WaitForGPUIdle`。
- **瓶颈已从 GPU staging 移到 CPU 过滤**：121 帧里有 87 帧、147 帧里有 112 帧提交 0 MiB，只在做 mip 过滤带。这正是只有字节预算不够的原因，也是 `--load-slice` 存在的理由；`--load-slice` 单独调大不会增加 GPU 字节，单独调小 `--load-budget` 也只能约束 memcpy 那一半。
- **换入后的稳态不是异步的功劳**，它等于同步路径的稳态（M2-10 的 4.0 ms 预算继续有效，也说明分块上传没有改变资源布局）。异步改变的是「达成这个稳态的那 2 秒里画面是否在动」。

回归：23 个用例的异步与 `--no-async-load` 截图逐字节一致，六份冻结 720p 基线与 M3-01/02/03 夹具哈希不变，23 个既有 DXIL 不变（零着色器改动），八个资产的「GPU upload」报数在两条路径下完全相同且多次替换不漂移。跨会话绝对值漂移仍约 20%，以上均为同会话对照。

### 10.6 M3-05 GPU mip 生成（2026-10-26）

同一夹具 `load_stress.glb`，Release 隐藏窗口 1280×720 / MSAA 4× / `--novsync` / `--benchmark --frames 400`。三列分别是默认 GPU mip（三次）、`--no-gpu-mip`（默认 8 MiB / 4 ms，两次）与 `--no-gpu-mip` 再去掉预算（`--load-budget 100000 --load-slice 500`，两次）。

| 量 | GPU mip（默认） | `--no-gpu-mip` | CPU 无预算对照 |
| --- | --- | --- | --- |
| worker 解码 | 314.43–357.55 ms | 297.60–307.41 ms | 349.04–357.25 ms |
| 上传窗口 | **11 帧**（三次相同） | 96–105 帧 | 2 帧 |
| 图片/上传作业 | 20 个（8 个整链生成） | 97 个 | 95 个 |
| 最重单帧提交 | 21.33 MiB 链字节 = 16.00 MiB 暂存 + 5.33 MiB 生成 | 16.00 MiB | 87.31 MiB |
| 上传帧成本 | mean 5.30–5.54 / median 4.18–4.76 / p95 8.58–9.64 / max **8.58–9.64 ms** | mean 4.84–4.89 / p95 7.00–7.06 / max 9.19–9.59 ms | 上传帧 252.05–263.68 ms；加载期单帧 max **253.57–255.54 ms** |
| 加载期 sky-only 帧 | 137–167 帧，CPU mean 1.73–2.05 / p95 5.77–6.98 / max 24.24–26.07 ms，墙钟 2.08–2.35 ms（426–480 FPS） | 220–234 帧，CPU mean 3.28–3.40 / p95 7.45–7.56 / max 21.02–24.58 ms，墙钟 3.63–3.71 ms | 无（最大帧即加载帧） |
| 换入（swap） | 14.01–14.40 ms：staging 0.42–0.50 / frame fences 0.01–0.03 / deferred 0.00 / 派生 6.66–6.94 / 管线与绑定 1.43–1.80 / 记账 5.05–5.41 | 14.43–16.39 ms | 28.37–29.22 ms |
| 换入后稳态（280 帧） | CPU mean 0.59–0.78 / median 0.55–0.72 / p95 0.82–1.51 / max 1.19–3.82 ms；GPU 跨度 mean 0.85–1.03；墙钟 1.62–1.68 ms（595–617 FPS） | CPU mean 0.59/0.82；墙钟 1.63/1.65 ms | 同左 |
| 着色器（新增） | `mip_filter.compute` + `mip_copy.vert`/`frag`：3 入口 / 6 产物；既有 21 个入口的 DXIL 全部不变 | — | — |

解读：

- **窗口从 121–147 帧降到 11 帧**：默认路径不再有「提交 0 MiB、只做 CPU 过滤」的帧，11 帧里 3 帧发几何、8 帧每帧完成一个视图的 level 0 拷贝 + 整链生成。上传帧 max 从 M3-04 的 14.7–29.5 ms 降到 8.58–9.64 ms，p95 仍在 9 ms 量级——残余成本来自 16 MiB 的 level 0 原子拷贝（§10.5 的遗留），不是过滤。
- **整链生成的代价可忽略**：8 个视图 30.67 MiB 的 generate 与 level 0 拷贝同帧提交，`GPU mips` 日志确认 85 级全部生成；`--load-budget` 按链字节记账，21.33 MiB 的 2048² 视图按「本帧只发一个作业」准入。
- **CPU 回退没有被本项弄慢**：`--no-gpu-mip` 的窗口 96–105 帧、max 9.19–9.59 ms，比 M3-04 的 121–147 帧 / max 14.7–29.5 ms 还低——M3-05 把图片作业改成整链粒度后，过滤带的调度开销与作业数一起下降；去掉预算后仍是 252–256 ms 的单帧，证明这条退路仍是「GPU mip 要消掉的那条链」。
- **1080p 稳态无回退**：`benchmark_showcase.glb` 1920×1080 MSAA 4× 三次 GPU mip 的墙钟 2.58–2.71 ms（368–387 FPS），与 M2-10 冻结的 2.72 ms（368 FPS）持平；`--no-gpu-mip` 2.64 ms。GPU 提交跨度中位数 1.55–1.66 ms（M2-10 为 0.45），但墙钟相同且远低于 4.0 ms 预算，按同会话墙钟作回归判据。
- **质量**：`--mip-probe` 六用例 max ≤2、mean ≤0.10 全过；23 个截图用例的 GPU 与 CPU 链差异最大 mean 0.0109（`load_stress`，28149 px 超零、0 个通道 >2），其余要么逐字节相同、要么只有 158–3589 个像素差 1–60 LSB。

跨会话绝对值漂移仍约 20%，以上均为同会话对照。

### 10.7 M3-06 KTX2/BasisU（2026-10-26）

夹具 `ktx2_showcase.glb`（287.4 KiB；6,129 顶点 / 34,566 索引 / 6 primitive / 6 材质 / 10 张图 = 5 张 KTX2 + 5 张同像素 PNG 回退 / 5 个纹理）与只差第 4 个纹理源（RGBA8 KTX2 → PNG）的 `ktx2_showcase_png.glb`。五张 KTX2：albedo 64² UASTC sRGB 7 级 5,840 B、normal 64² UASTC 线性 7 级 5,840 B、ORM 32² ETC1S 线性 6 级 808 B、emissive 32² ETC1S sRGB 6 级 639 B、twin 16² 原生 RGBA8 5 级 1,712 B。夹具规模小，压缩收益以「格式正确、路径分流、字节记账」为主，不代表生产资产的驻留节省。

Release、1280×720、隐藏窗口、`--novsync`、`--screenshot`：

| 量 | KTX2（默认 BC7） | `--no-ktx2`（RGBA8 回退） |
| --- | --- | --- |
| worker 解码 | 43.00 ms（其中转码 36.99 ms） | 32.04 ms（含首次 libktx 初始化 25.05 ms） |
| 驻留纹理字节 | 0.01 MiB BC7（0.05 MiB RGBA8 等效） | 0.05 MiB RGBA8 |
| 上传作业 / 窗口 | 30 个 / 6 帧（最重单帧 0.70 MiB） | 12 个 / 4 帧（0.73 MiB） |
| 场景换入总驻留 | 0.71 MiB，swap 1.71–2.67 ms | 0.75 MiB，swap 2.44 ms |
| mip 生成 | 仅 twin 的 1 视图 4 级（0.00 MiB）；4 张 BC7 整链随容器直传 | 5 视图 26 级（0.01 MiB） |

**性能**（Release、1920×1080、MSAA 4×、隐藏、`--novsync`、480 帧 + 120 预热，同会话交替跑 3 轮）：

| 场景 / 模式 | 墙钟 ms（FPS） | GPU 提交跨度中位数 ms |
| --- | --- | --- |
| `benchmark_showcase`（回归对照） | 2.61–2.77（361–383） | 1.32–1.48 |
| `ktx2_showcase` KTX2 | 2.68–2.76（362–373） | 0.80–1.41 |
| `ktx2_showcase` `--no-ktx2` | 2.63–2.83（353–381） | 1.30–1.42 |

KTX2 与 RGBA8 的两组区间完全重叠，压缩上传没有可测回退；`benchmark_showcase` 与 M3-05 的 2.58–2.71 ms 持平，仍远低于 4.0 ms 预算。顺序执行的 A/B 曾出现 KTX2 2.65–2.75 ms vs `--no-ktx2` 1.99–2.26 ms 的整段漂移（与预热后 GPU 时钟状态一致），因此只采用交替会话的数字。首次 libktx/BasisU 转码是进程级初始化成本：Release 25.1–37.0 ms、Debug 107–131 ms，同进程第二次降到 0.91 ms（Debug 2.0–3.4 ms）。

**像素与回归**：KTX2 与 PNG 孪生场景、异步与 `--no-async-load` 均**逐字节一致**；KTX2 与 `--no-ktx2` 差 max 51 / mean 0.0056 / 5,191 px（0.563%），其中 1,380 个通道差 >2、28 个 >8，差异集中在法线/ORM 的 BC7 量化边缘。六份 720p Release 基线与 M3-05 快照逐字节一致；着色器仍为 28 入口 / 56 产物，与 `out/shader-baseline-m3-05` 的 56 份产物全部逐字节一致；Debug/Release CTest 4/4。Debug `--gpu-debug` 九套件（异步/同步/`--no-ktx2`/`--no-gpu-mip` 组合、7 次替换、突发、6 次 KTX2 换入、坏资产首场景与运行期、不支持格式）0 验证错误，每次换入的等待销毁组恒为 0，首场景坏资产与不支持格式按预期退出码 1。

跨会话绝对值漂移仍约 20%，以上均为同会话对照。

### 10.8 M3-07 Draco（2026-10-26）

夹具 `draco_showcase.glb`（612,100 B）与同数据未压缩孪生 `draco_showcase_raw.glb`（824,408 B，压缩版小 25.8%）：18,749 顶点 / 110,634 索引 / 4 primitive / 3 材质 / 0 图片，高模球（192×96）+ 共享球节点 + 立方体 + 地面；3 个 primitive 由 Draco 解码，共享球节点只增加 draw。无损编码（量化位宽 0）下解出的属性值逐位精确，三角形集合一致，但 Draco 重排点/面并旋转角点，索引流本身不同。

Release、1280×720、隐藏窗口、`--novsync`、`--screenshot`：

| 量 | `draco_showcase`（默认解码） | `draco_showcase_raw`（未压缩孪生） |
| --- | --- | --- |
| 文件大小 | 612,100 B | 824,408 B |
| 解码 | 595.24 KiB → 801.99 KiB，13.52 ms | — |
| 场景导入 | 31.34 ms（含解码） | 9.30 ms |
| 顶点 / 索引 / primitive / 材质 | 18,749 / 110,634 / 4 / 3 | 18,749 / 110,634 / 4 / 3 |
| GPU 上传 | 2.14 MiB，swap 2.16 ms | 2.14 MiB，swap 2.42 ms |
| 720p 截图 | 与未压缩孪生**逐字节一致**；异步与 `--no-async-load` 逐字节一致 | 同左 |

Debug 验证层下同一资产解码 346–583 ms（Debug 的 Draco 解码无优化，属预期）；小三角形夹具 0.15 KiB → 0.10 KiB / 0.34–0.48 ms。

**性能**（Release、1920×1080、MSAA 4×、隐藏、`--novsync`、480 帧 + 120 预热）：

| 场景 / 模式 | 墙钟 ms（FPS） | GPU 提交跨度中位数 ms |
| --- | --- | --- |
| `benchmark_showcase`（3 次回归对照） | 1.95–1.99（503–513） | 1.04–1.16 |
| `draco_showcase` | 1.94（516） | 1.17 |
| `draco_showcase_raw` | 2.02（494） | 1.16 |

本会话的 `benchmark_showcase` 比 M3-05/M3-06 记录的 2.58–2.77 ms 更快，属于 GPU 时钟/后台负载的跨会话漂移（本机约 20%），不作为代码改进或回退的判据；三条运行均远低于 4.0 ms 预算，Draco 与未压缩孪生的稳态差异在会话噪声内。导入期是一次性成本：解码 13.52 ms 换来 212,308 B 的资产缩小。

**像素与回归**：`out/m3-07-verify.sh` 验证 Draco 与 raw 孪生、异步与 `--no-async-load` 均**逐字节一致**；`--no-draco` 退出码 1，错误为 `mesh[0] primitive[0]: uses KHR_draco_mesh_compression but Draco is disabled by --no-draco; remove the flag or export an uncompressed glTF.`；六份 720p Release 基线与 M3-05 快照逐字节一致；着色器零改动，28 入口 / 56 产物与 `out/shader-baseline-m3-05` 全部逐字节一致（构建目录另有 4 个从不加载的 `ibl_env.*` 残留）。Debug/Release CTest 4/4。

Debug `--gpu-debug` 的 `out/m3-07-stability.sh` 八套件（异步/同步/未压缩查看、10 次替换覆盖 5 个坏夹具与缺文件、突发、6 次 Draco/raw 换入、坏资产首场景、`--no-draco` 拒绝）0 验证错误，每次换入的等待销毁组恒为 0；运行期坏位流/越界 bufferView/缺属性/非三角形/morph 均保留旧场景并报出可执行错误。窗口 resize/最大化/最小化/全屏/`WM_CLOSE` 脚本退出码 0、0 验证错误。Release exe 为 5,205,504 B（4.96 MiB，静态 CRT）；`draco.lib` 104,981,518 B（100.1 MiB）含编码器与工具符号，链接器只拉取解码所需对象，未保留 M3-06 的无 Draco exe，故不单列增量。

跨会话绝对值漂移仍约 20%，以上均为同会话对照。

### 10.9 M3-08 后处理（2026-10-26）

Release、1920×1080、MSAA 4×、隐藏窗口、`--novsync`、`--benchmark`（600 帧，预热 120 → 480 帧计入）、`benchmark_showcase.glb`；四路 A/B（关 / 仅 bloom / 仅 FXAA / 全开）各 3 次运行，同一次脚本内交替执行，因此数字按同会话比较。

| 模式 | GPU 提交跨度中位数 ms（3 次） | p95 ms | 墙钟均值 ms | draws |
| --- | --- | --- | --- | --- |
| `--no-bloom --no-fxaa` | 0.67 / 1.30 / 1.34 | 1.85–2.44 | 2.66–2.81 | 12 |
| 仅 bloom（`--no-fxaa`） | 1.12 / 1.36 / 1.43 | 2.14–2.72 | 2.85–3.23 | 23 |
| 仅 FXAA（`--no-bloom`） | 0.87 / 1.02 / 1.41 | 2.10–2.20 | 2.70–2.79 | 13 |
| 全开（默认） | 1.63 / 1.66 / 1.74 | 2.84–3.00 | 2.99–3.23 | 24 |

12 次运行的中位数全部低于 4.0 ms 的冻结预算；draws 增量恰好等于 pass 数（bloom +11、FXAA +1、两开 +12），与 `renderBloom`/`renderFxaa` 的 `++lastDrawCalls_` 计数一致。单次 p95/max 尾峰（如 both r3 的 12.22 ms max）来自系统后台活动，与 M2-10 以来的观测一致，中位数与墙钟未受影响。四档跨度中位数落在 0.67–1.74 ms 之间，但档位差与同档 3 次运行的漂移同量级（`--no-bloom --no-fxaa` 自己就有 0.67–1.34 ms），因此不给 bloom/FXAA 各自的确定毫秒数；能确定的是 11 + 1 个全屏 pass 的总代价把最贵的一次中位数推到 1.74 ms，仍为预算的 43%。

**显存**（每帧槽，2 帧在飞时加倍）：bloom 金字塔 720p 2.34 MiB / 1080p 5.27 MiB（`RGBA16F`，`Σ max(1, s>>(1+l))` 六级），FXAA 的 LDR 目标 720p 3.52 MiB / 1080p 7.91 MiB（`R8G8B8A8_UNORM`）。两者只在对应开关开启时分配；`--no-bloom --no-fxaa` 的 1×1 `RGBA16F` 占位可忽略。720p 4× 的 MSAA 目标仍是大头（203.9 MiB）。

**像素与回归**（`out/m3-08-verify.sh`，Release、1280×720、`--screenshot`）：

| 判据 | 结果 |
| --- | --- |
| `--no-bloom --no-fxaa` vs M3-07 状态（23 用例矩阵） | 23/23 **逐字节一致** |
| 六份冻结 720p 基线（同一开关） | 6/6 **逐字节一致** |
| 后处理开启：异步 vs `--no-async-load`（23 用例） | 23/23 **逐字节一致** |
| 后处理开启：同命令重复截图（pbr/transp/morph-t225/stress） | 4/4 **逐字节一致** |
| 着色器产物 vs `out/shader-baseline-m3-05` | 54/56 逐字节一致，仅 `tonemap.frag.dxil`/`tonemap.frag.spv` 变化（`8fd0af39…`→`bec61257…`、`90b4566d…`→`341be974…`）；36 入口 / 72 产物 |
| CTest | Debug 与 Release 均 4/4 |

**隔离效果量化**（`out/m3-08-postdiff.sh`，720p，`--no-fxaa` 单独开 bloom / `--no-bloom` 单独开 FXAA，各自对照都关闭的版本）：

| 用例 | 仅 bloom：max / mean / 差异像素 | 仅 FXAA：max / mean / 差异像素 |
| --- | --- | --- |
| `pbr_showcase` | 107 / 0.4045 / 254,307（27.59%） | 143 / 0.3042 / 29,135（3.16%，71,867 通道 >2） |
| `lights_showcase` | 218 / 0.4156 / 290,748（31.55%） | 207 / 0.0477 / 4,726（0.51%） |
| `material_extensions_showcase` | 11 / 0.0786 / 159,390（17.30%，仅 7 通道 >8） | 153 / 0.1305 / 11,133（1.21%） |
| `transparency_showcase` | 22 / 0.0884 / 179,661（19.49%，仅 26 通道 >8） | 120 / 0.2257 / 28,759（3.12%） |

bloom 的面积广（辉光抬高大量像素但幅度小）而强度集中在天空太阳盘、`KHR_materials_emissive_strength` 自发光与金属高光周围；FXAA 只改边缘（差异像素少但通道跨度大，`pbr` 3.16% 像素却有 30,668 个通道 >8）。两开的合并量化（`post-vs-nopost.txt`）在 23 用例上是 max 81–229 / mean 0.1331–0.6863 / 18.2–44.4% 像素参与，等于两项效果的叠加。

**FXAA 与 MSAA 的画质对照**（`pbr_showcase`，720p）：`--msaa 4` 全开 vs `--msaa 1` 全开差 max 101 / mean 0.0400 / 9,415 px（1.02%）——两者叠加时 FXAA 的边际改动很小；`--msaa 1` 下仅 FXAA vs 后处理全关差 28,935 px（3.14%，max 186），说明 FXAA 在 1× 下确实改了边缘，而 4× 的边缘主要由 MSAA 解决；`--msaa 1` 全开 vs 全关是 264,453 px（28.70%），即 bloom 主导面积、FXAA 主导边缘。对照图与截图保存在 `out/m3-08-regress/q-*.bmp`。

**稳定性**（`out/m3-08-stability.sh`，Debug `--gpu-debug`）：七套件（两开 / 仅 bloom / 仅 FXAA / 全关 / `--shadow-map-debug` 绕过 / 透明 / `--no-async-load`）与 7 次连续替换（覆盖不同开关与 `--bloom-threshold`/`--bloom-intensity` 组合）全部退出码 0、**0 验证错误**，每次换入的等待销毁组恒为 0；`Post: bloom` 汇总行每套件各出现一次（替换脚本 7 次）。窗口 resize/最大化/最小化/F11 全屏/`WM_CLOSE` 脚本（后处理默认开启，Debug 3000 帧）退出码 0、0 验证错误、10 次目标重建。Release exe 5,218,304 B（4.98 MiB，静态 CRT）。

跨会话绝对值漂移仍约 20%，以上均为同会话对照。

### 10.10 M3-09 多级 LOD 与剔除（2026-10-26）

夹具 `assets/models/lod_showcase.glb`：12 条 node 级链 × 3 级，每级 2304 / 576 / 144 三角形，36 个打标图元，全用 LOD0 是 27,650 三角形（含地面 2）。链 0 是 MASK、链 1 是 BLEND + doubleSided、链 2 双面、链 3 带转盘动画、链 4 不带 `extras`（用默认阶梯的前三档 `{0.5, 0.2, 0.01}`，末端下界 0.01）、链 5–11 不透明。其余八条与链 4 之外的三条用作者阈值 `(0.147, 0.12, 0.0985)`（`tools/generate_test_assets.py:2805`）。`lod a/b/c/d` 是**各级绘制的图元数**而非链数：默认机位 `3/2/4/0` 即 9 个图元入列、27 个（每链的未选中级别）记为 LOD 丢弃，两者相加恰为 36。

**逐级距离扫描**（`out/m3-09-verify.sh`，Release、1280×720、`--screenshot`，`lod a/b/c/d` 是各级实际绘制的图元数）：

| 位姿 / 开关 | 级别分布 | LOD 丢弃 | 三角形（本用例上界） | 占全 LOD0 |
| --- | --- | --- | --- | --- |
| `--no-lod` | 12/0/0/0 | 24 | 27650 of 27650 | 100 % |
| `--lod-max-level 0` | 3/0/0/0 | 33 | 6914 | 25.0 % |
| `--lod-max-level 1` | 3/2/0/0 | 31 | 8066 | 29.2 % |
| `--lod-max-level 2` | 3/2/4/0 | 27 | 8642 | 31.3 % |
| 默认取景（zoom 1.00） | 3/2/4/0 | 27 | 8642 of 27650 | 31.3 % |
| zoom 0.25 | 9/0/0/0 | 18 | 20738 of 20738 | 75.0 % |
| zoom 0.40 | 8/2/0/0 | 20 | 19586 of 23042 | 70.8 % |
| zoom 0.50 | 8/3/0/0 | 22 | 20162 of 25346 | 72.9 % |
| zoom 0.70 | 7/2/3/0 | 24 | 17714 | 64.1 % |
| zoom 1.25 | 0/2/4/0 | 30 | 1730 | 6.3 % |
| zoom 2.00 / 4.00 / 8.00 | 0/0/1/0 | 35 | 146 | 0.5 % |

三点值得记下。`--lod-max-level 2` 与默认的级别分布和像素**完全相同**（`d-lod` / `s-lod` / `d-lod-m2` / `s-lod-m2` 四份哈希同为 `d727232e…`），因为夹具只有三级，钳到 2 是空操作——这条用例的意义正是证明钳制不改变未触及的级别；同一份哈希表里 `d-lod-nolod` / `d-twin` / `s-lod-nolod` / `s-twin` 同为 `8749d844…`，那是孪生门。zoom 0.25 那一行「20738 of 20738」不是 bug：相机贴进去后所有链都选 LOD0，于是绘制数等于自身上界，而自身上界小于 27,650 是因为远处的链已先被相机视锥剔掉，`trianglesAtLod0` 只统计视锥接受的图元（§5.23 的判定顺序）。默认阶梯链（链 4）在 zoom 2.0/4.0/8.0 三档都是**唯一幸存者**（`survivors at level 2: 1`），这正是末端阈值 0.01 的语义——作者链的下界是 0.0985，先一步跌破。

**像素代价**（各档对照同一机位的 `--no-lod` 渲染，720p，max / mean / 差异像素占比）：

| 用例 | max | mean | 差异像素 |
| --- | --- | --- | --- |
| zoom 0.40 | 218 | 19.3140 | 333,381（36.174 %） |
| zoom 0.70 | 213 | 9.9259 | 192,477（20.885 %） |
| zoom 1.25 | 234 | 4.5518 | 90,808（9.853 %） |
| zoom 2.00 | 222 | 5.2682 | 94,563（10.261 %） |
| zoom 4.00 | 184 | 4.9251 | 106,528（11.559 %） |
| zoom 8.00 | 184 | 4.9100 | 111,718（12.122 %） |
| `--lod-max-level 1` | 191 | 0.9308 | 30,499（3.309 %） |
| `--lod-max-level 0` | 170 | 1.4242 | 33,024（3.583 %） |
| 动画 t=4.5 s | 150 | 0.4055 | 17,329（1.880 %） |
| 默认取景 | 146 | 0.3205 | 16,722（1.814 %） |

幅度最大的是贴近档（LOD1 与 LOD0 的球面在同一像素面积上换了 tessellation），默认机位反而最小，因为 12 条链里只有 6 条离机位足够远。这些差值只作为**量化记录**，不是门；门是下面这些逐字节判据。

**判定门**（同一次 `out/m3-09-verify.sh`，`verify exit=0`）：

| 判据 | 结果 |
| --- | --- |
| M3-08 的 23 用例矩阵（无链场景，LOD 默认开启后） | 23/23 **逐字节一致** |
| 16 用例 LOD 矩阵 × 三臂（默认 / `--no-async-load` / `--no-bloom --no-fxaa`） | 48 份截图全部退出码 0 |
| 异步 vs `--no-async-load` | 16/16 **逐字节一致** |
| 孪生门：`lod_showcase.glb --no-lod` vs 剥掉 `MSFT_lod` 的 `lod_showcase_lod0.glb` | **逐字节一致**（3,686,538 B） |
| 孪生可见性 | 两者 visible 均为 13、上界均为 27,650，孪生侧 `LOD: on \| 0 chain(s)` 且 `twin render: identical` |
| 16 份冻结 720p 基线 | 16/16 **逐字节一致** |
| 同命令重复截图（lod / z040 / debug / invalid） | 4/4 **逐字节一致** |
| 不变式「各级绘制 + LOD 丢弃 + 视锥剔除 == 打标图元数」 | 18 份带链日志全部成立 |
| 分辨率不变（16:9） | 720p 与 1080p 同为 `lod 3/2/4/0`、8642 of 27650 |
| 4:3（记录项，非门） | `lod 2/2/4/0`、6338 of 27650，与登记的窄视口值一致 |
| 着色器产物 | 78 份 vs `out/m3-08-shader-md5.txt` 的 76 份，**0 项变化**，仅新增 `cull.compute.dxil` / `.spv` |
| CTest | Debug 4/4（3.66 s）、Release 4/4（0.63 s） |

**GPU 剔除探针**（`out/m3-09-cull-probe.sh`，`probe exit=0`）：8 个臂——`cube`（1 图元 / 0 链）、`bench`（62 / 0）、`oit300`（300 / 0）、`lod`（37 / 12）、`lod-nolod`（37 / 12，LOD off）、`lod-max1`（37 / 12，max level 1）、`invalid`（16 / 2）、`twin`（13 / 0），每臂 20 个位姿，**全部 `20 pose(s) matched the CPU draw list`、errors=0**。链场景的逐位姿 CPU 参考（visible / frustum / lod / shadow / 三角形）：

| 位姿 | visible | frustum | lod | shadow | tris |
| --- | --- | --- | --- | --- | --- |
| yaw 0, zoom 0.40 | 11 | 6 | 20 | 12 | 19586 of 23042 |
| yaw 0, zoom 1.00 | 10 | 0 | 27 | 9 | 10370 of 27650 |
| yaw 0, zoom 2.50 / 6.00 | 2 | 0 | 35 | 2 | 146 of 27650 |
| yaw 90 / 270, zoom 0.40 | 12 | 3 | 22 | 12 | 23618 of 25346 |
| yaw 90 / 270, zoom 1.00 | 13 | 0 | 24 | 12 | 2594 of 27650 |
| yaw 180, zoom 0.40 | 10 | 9 | 18 | 12 | 17282 of 20738 |
| yaw 180, zoom 1.00 | 10 | 0 | 27 | 10 | 10802 of 27650 |
| yaw 33, pitch 89, zoom 0.10 | 5 | 24 | 8 | 12 | 9218 of 9218 |
| yaw −45, pitch 0, zoom 0.10 | 8 | 15 | 14 | 12 | 16130 of 16130 |
| yaw 200/135, zoom 10.00 | 2 | 0 | 35 | 2 | 146 of 27650 |

四个极端位姿里 `pitch 89`（几乎正下俯视）与 `pitch 0`（水平）分别把 24 与 15 个图元送进视锥外，覆盖率与视锥两条分支同时被走到；`zoom 0.10` 的两拍上界等于绘制数（`9218 of 9218`、`16130 of 16130`），即链全部留在 LOD0，与「相机进入链球内部必取最高级」的 `FLT_MAX` 分支一致。

**性能**（`out/m3-09-perf.sh`，Release、1920×1080、MSAA 4×、`--benchmark` 600 帧、每臂 3 次交替，`perf exit=0`）：

| 臂 | GPU 提交跨度中位数 ms（3 次） | 墙钟均值 ms | draws | shadow draws | batches | instances | 三角形 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `benchmark_showcase.glb`（无链）LOD on | 1.58 / 1.52 / 1.74 | 2.94–3.25 | — | — | — | — | — |
| 同上 `--no-lod` | 1.64 / 1.75 / 1.55 | 2.91–3.15 | — | — | — | — | — |
| `lod_showcase.glb` LOD on | 1.46 / 1.49 / 1.34 | 2.52–2.70 | 24 | 9 | 10 | 10 | 8642 of 27650 |
| 同上 `--no-lod` | 1.52 / 1.33 / 1.29 | 2.65–3.02 | 27 | 12 | 13 | 13 | 27650 of 27650 |
| 同上 `--lod-debug` | 1.36 / 1.31 / 1.50 | 2.55–2.84 | 25 | 9 | 10 | 10 | 8642 of 27650 |

无链场景两臂的三对差是 3.7 % / 13.1 % / 10.9 %，在 15 % 漂移容差内，15 次运行的中位数全部落在 4.0 ms 预算内——LOD 分支在无链场景只是每图元一次 `lod >= 0` 假判断。链场景能确定的是**绘制量**：`--no-lod` → LOD on 交出 draws 27→24、shadow draws 12→9、batches 13→10、instances 13→10、三角形 27,650→8,642（−68.7 %）；**帧时间没有可分辨的改善**（1.29–1.52 ms 三臂互相覆盖），因为 27,650 三角形在 1080p 4× 下根本不是瓶颈，这个夹具证明的是统计正确性与「不多花」，省下的是顶点与光栅化余量而非实测毫秒。`--lod-debug` 恰好多一个 draw（24→25），线框缓冲 384 KiB/槽、只在开关开启且场景有链时分配。

**稳定性**（`out/m3-09-stability.sh`，Debug + `--gpu-debug`，`stability exit=0`）：16 个用例覆盖链选级（含 `--no-lod`、`--lod-max-level 1`、`--no-async-load`）、四份 `--lod-debug` 组合（静止 / 动画 / 全钳制 / 与 `--shadow-map-debug` 同开）、链 × MASK/BLEND/`--no-oit`、两份畸形夹具（`lod_invalid.glb` 报 8 条作废、手写 `lod_invalid.gltf` 报 11 行含 voided）、`lod_chain.gltf`，**全部退出码 0、0 验证错误**；每帧重写的线框缓冲在 1,800 帧长跑里也没有排队积压。运行期替换抖动用例现在按 200 帧间隔提 10 次请求（Debug 下 12 链夹具解码 210–290 ms，间隔再密就会被 latest-wins 合法取代），**11/11 次换入完成、每次等待销毁组恒为 0**。Release exe 5,264,896 B（5.02 MiB，静态 CRT，较 M3-08 +46,592 B）、Debug 12,200,448 B。

### 10.11 M3-10 大场景基线与长稳（2026-10-27）

夹具由 `tools/generate_scale_assets.py` 自产（固定 seed、整数步长、不读外部文件、重跑逐字节稳定），普查与设计目标的逐条核对见清单「M3-10 资产侧实测普查与偏离」。设计目标里 ≥800,000 LOD0 三角形实际主要来自道具链（90 棵 `uv_sphere(64,40)` 树冠 450k + 400 只货箱 206k），12 栋建筑各 3,076 三角形、占比不到 9 %；磁盘目标是 ≤25 MiB，实测只有 1.15 MiB——两项都照实登记，没有为了凑数字放大资产。

| 指标 | `scale_block.glb` | `scale_block_small.glb` |
| --- | --- | --- |
| GLB 字节（孪生） | 1,202,284（`scale_block_lod0.glb` 1,150,532） | 868,164（`scale_block_small_lod0.glb` 854,576） |
| 节点 / 图元 / 材质 / 图 / sampler | 4,208 / 4,203 / 13 / 6 / 2 | 1,130 / 1,125 / 13 / 6 / 2 |
| 链 / 打标图元 | 542 / 1,626 | 144 / 432 |
| LOD0 三角形（全级合计） | 820,966（917,990） | 259,212（—） |
| 实例 + 阴影实例 | 3,119 + 3,023 = 6,142 | 837 + 813 = 1,650 |
| 几何 / GPU 上传 | 16,122 顶点 / 84,258 索引 / 5.86 MiB | — |

**主档 8 位姿遍历**（`out/m3-10-regress.sh` 主档臂：Release、1920×1080、MSAA 4×、隐藏窗口、`--novsync`、每臂 480 帧 = 每位姿 60 帧（warmup 12、48 样本）× 3 轮；下表 GPU/墙钟取 3 轮同位姿中位，位姿编号从 1 起、`yaw = 360°·(i−1)/8`）：

| 位姿 | 族 | draws / shadow | instances | culled | tris of LOD0 上界 | GPU 中位 ms | 墙钟中位 ms |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 俯瞰（pitch −32°, zoom 2.5） | 45 / 31 | 2,998 | 0（0.0 %） | 76,506 of 820,966 | 1.85 | 3.69 |
| 2 | 街面（pitch +27°, zoom 0.25） | 44 / 30 | 1,368 | 2,142（61.0 %） | 296,502 of 418,558 | 6.32 | 8.49 |
| 3 | 俯瞰 | 45 / 31 | 2,994 | 0（0.0 %） | 76,458 of 820,966 | 1.31 | 3.90 |
| 4 | 街面 | 44 / 30 | 1,446 | 2,041（58.5 %） | 297,038 of 444,990 | 4.85 | 7.45 |
| 5 | 俯瞰 | 45 / 31 | 2,989 | 0（0.0 %） | 76,398 of 820,966 | 1.15 | 4.13 |
| 6 | 街面 | 44 / 30 | 1,219 | 2,247（64.8 %） | 292,768 of 468,760 | 5.07 | 7.55 |
| 7 | 俯瞰 | 45 / 31 | 2,987 | 0（0.0 %） | 76,374 of 820,966 | 1.36 | 3.98 |
| 8 | 街面 | 44 / 30 | 1,107 | 2,400（68.4 %） | 307,152 of 416,656 | 7.50 | 9.88 |

三轮汇总行分别为 GPU median 3.28 / 3.30 / 3.19 ms（8 个位姿中位的中位）、最差位姿 7.50 / 7.33 / 7.80 ms、GPU max overall 8.29 / 8.40 / 8.77 ms、墙钟中位 6.02 / 5.90 / 6.04 ms（166.1 / 169.3 / 165.7 FPS）、墙钟最差 9.77 / 9.93 / 9.88 ms，全部落在预算内。俯瞰族把整块 60 m 街区纳入视野（`culled 0`），街面族按 yaw 依次剔掉 58.5–68.4 % 的实例；LOD 使三角形中位下降 64.1 %、最差 26.3 %（位姿 8，`307,152 of 416,656`）。低配档（720p、MSAA 2×、同 8 位姿 × 3 轮）GPU 中位 1.51 / 1.73 / 1.58 ms、墙钟 4.57 / 4.33 / 4.14 ms（218.9 / 231.2 / 241.5 FPS）。

| 判据 | 预算 | 冻结基线（三轮） | 本轮 `out/m3-10-regress.sh` 重测 | 结论 |
| --- | --- | --- | --- | --- |
| 主档 GPU median | ≤16.7 ms | 3.28 | 3.10 | 通过 |
| 主档最差位姿 GPU | ≤33.3 ms | 7.50 | 7.27 | 通过 |
| 主档墙钟 median | ≤33.3 ms | 6.02 | 5.90 | 通过 |
| 低配档 GPU median | ≤33.3 ms | 1.58 | 1.49 | 通过 |
| 常驻显存 | ≤1,536 MiB | 524.31 | 524.31 | 通过 |
| 首次就绪 | ≤3.0 s | 131.40 ms | 141.31 ms | 通过 |
| 街面剔除 worst | ≥40 % | 58.50 | 58.50 | 通过 |
| LOD 三角下降 median | ≥50 % | 64.10 | 64.10 | 通过 |

门禁是 `out/m3-10-baseline.txt` 的 70 键 × 31 条条件：计数器与账本（±0.05 MiB）精确、稳态时延取 3 轮中位并允许 ±10 % 加测量地板（CPU/record 2.0 ms、GPU/墙钟/FPS 1.0 ms、单样本矩阵的 GPU max 2.0 ms），首次就绪只保留 3.0 s 上限。**本轮 31/31 条全部在容差内、计数器精确相等**；跨会话绝对值仍会漂移约 20 %，所以基线只承诺同机、同驱动、同二进制。

**13 臂开关矩阵**（1080p 4×、默认位姿、480 帧、单样本；GPU/FPS 只作记录，计数器才是精确判据）：

| 臂 | draws | shadow | batches | tris of LOD0 | GPU 中位 ms | FPS |
| --- | --- | --- | --- | --- | --- | --- |
| 默认 | 49 | 34 | 35 | 166,854 of 820,966 | 2.57 | 159.1 |
| `--no-lod` | 45 | 30 | 31 | 820,966 of 820,966 | 4.90 | 138.5 |
| `--lod-max-level 1` | 46 | 31 | 32 | 161,794 of 820,966 | 2.92 | 176.4 |
| `--no-oit` | 144 | 34 | 130 | 166,854 of 820,966 | 2.40 | 183.3 |
| `--no-instancing` | 3,133 | 3,023 | 3,119 | 166,854 of 820,966 | 2.96 | 141.6 |
| `--no-shadows` | 49 | 0 | 35 | 166,854 of 820,966 | 2.74 | 210.9 |
| `--no-ibl` | 49 | 34 | 35 | 166,854 of 820,966 | 3.40 | 179.4 |
| `--no-bloom --no-fxaa` | 37 | 34 | 35 | 166,854 of 820,966 | 2.63 | 200.8 |
| `--no-async-load` | 49 | 34 | 35 | 166,854 of 820,966 | 3.37 | 174.5 |
| `--no-gpu-mip` | 49 | 34 | 35 | 166,854 of 820,966 | 3.42 | 174.0 |
| `--msaa 1` | 49 | 34 | 35 | 166,854 of 820,966 | 2.45 | 226.5 |
| `--msaa 2` | 49 | 34 | 35 | 166,854 of 820,966 | 2.92 | 185.3 |
| `--shadow-map-size 4096` | 49 | 34 | 35 | 166,854 of 820,966 | 3.91 | 154.0 |

计数器把几条代价钉死：`--no-instancing` 把 draws 从 49 推到 3,133、阴影 34→3,023、batches 35→3,119（实例数级爆炸，这是 M2-05 合批在规模下的第一手证据）；`--no-oit` 把透明段拆成逐绘制，draws 49→144、batches 35→130；`--no-bloom --no-fxaa` 少 12 个后处理 draw（49→37）；`--no-shadows` 去掉 34 个阴影 draw；`--no-lod` 的三角形从 166,854 回到 820,966（4.9×），单样本 GPU 中位 2.57→4.90 ms——这是本项目第一次在规模夹具上看到 LOD 的毫秒级收益，但单样本噪声与 20 % 跨会话漂移让它只作记录、不进门。`--lod-max-level 1` 的 161,794 三角形高于默认，因为钳制把部分本可降到 LOD2 的链留在了 LOD1。

**常驻账本**（1080p 4× 冻结行，M0-21 缺口的第一次落地）：`Resident GPU memory: 524.31 MiB`——geometry 1.48、index 0.32、images+mips 1.75、instances 2.31、palette 0.00、morph 0.01、overlays 0.00、shadow map 16.00、sky 16.00、IBL 1.30、post 26.36、targets ×2 458.79。720p 下同一场景为 254.79 MiB（post 11.72、targets ×2 203.91），长稳全程 34 条稳态账本行一字不变。账本只汇总 GPU 常驻，不含交换链、staging 与驱动内部开销（§5.24）。

**首次就绪**（导入 + 解码 + 上传窗口 + 换入）：冻结三轮为 85.33 ms 解码 + 13.64 ms 上传（3 帧）+ 32.43 ms 换入 = 131.40 ms；verify 的同一夹具为 100.46 + 14.14（4 帧）+ 40.01 = 154.61 ms；本轮门禁 141.31 ms，距 3.0 s 上限有一个数量级。

**像素与判定门**（`out/m3-10-verify.sh`，`verify exit=0`）：

| 判据 | 结果 |
| --- | --- |
| M3-08 的 23 用例矩阵（规模开关全部默认后） | 23/23 **逐字节一致** |
| 六份历史 720p 冻结基线 | 6/6 **逐字节一致** |
| 8 份 M3-10 基线（4 个代表位姿 × 720p/1080p） | 8/8 **逐字节一致** |
| 异步 vs `--no-async-load`（4 个规模用例） | 4/4 **逐字节一致** |
| 同命令重复截图 | 一致 |
| 孪生门 `scale_block --no-lod` vs `scale_block_lod0.glb` | **逐字节一致**（3,686,538 B），两侧计数器均为 (45, 30, 31, 3119, 3023, 3119, 0, 820966, 820966) |
| `--lod-debug` 的 512 框上限（542 条链） | 日志 `542 boxes -> 512 drawn, 30 dropped`，叠加像素有差异，截断不静默 |
| `--cull-probe` 规模臂（4,203 图元 / 20 位姿） | 20/20 `matched the CPU draw list`，逐图元打包字精确相等 |
| 着色器产物 | 78/78 对 M3-09 快照 **0 项变化**（本项未新增着色器） |
| CTest | Debug 4/4、Release 4/4 |

**M3-11 复测（2026-10-27）**：M3-11 为 `normals`/`material` 修改并重编译了 `scene.frag`、`oit.frag`、`tonemap.frag`，同一 `1080p-street` 截图在新二进制上出现 **1 个像素的 +1 LSB 漂移**——(1484,826) 的绿通道 106→107，落在一片噪声暗紫色纹理里而非几何边缘；其余 7 份基线、`720p-street` 与全部 23 用例矩阵仍逐字节一致。分别禁用 scene 调试分支、禁用 tonemap 调试分支、再同时禁用，三次重建都稳定产出同一新像素，证明与调试分支逻辑无关，而是着色器重编译后的驱动代码生成差异（FMA/舍入收缩）。处理方式：旧基线保留为 `out/m3-10-pixel-baseline/1080p-street.m3-10.bmp`（md5 `629ef04c965ad582754af766efbbb3ba`），以当前二进制重新冻结 `1080p-street.bmp`（md5 `723e063e13853f281e4ff3bc8d2bb333`），门禁恢复 8/8；该漂移登记在 §12 第 33 条偏差 ⑬。

规模剔除探针的缓冲为 201,744 B（图元 4,203×48）+ 26,016 B（链 542×48）+ 16,844 B（头 8 字 + 4,203 结果）＝ 244,604 B；导入 64.72 ms、换入 30.10 ms、上传 5.86 MiB、8 盏 punctual 全部选中（0 丢弃）。20 个位姿里两个分支首次在规模下被走到：贴地俯视把 4,185 个图元送进视锥外，街面把 738–959 个图元剔除，同时 LOD 丢弃在 1,002–1,614 之间（§5.24）。

**10 分钟长稳**（`out/m3-10-soak.sh`，Release、1280×720、MSAA 4×、隐藏窗口、`--novsync`）：先用 4,000 帧标定 251.5 FPS，折算 165,990 帧 ≈ 660 s；实际跑到最后一次心跳 **165,000 帧 / 634.10 s（260.2 FPS 均值）**，33 次心跳（≥20）、每 5,000 帧一行，每次都是 `retired groups 0`，draws 49 / shadow 34 / batches 35 / instances 3,119 / shadow instances 3,023 / visible 3,119 / culled 0。34 条稳态账本行恒为 254.79 MiB（初始化首行 248.92 MiB 且分类为零，属占位），RSS 每 15 s 采一次共 42 个样本：稳态 137.3 MiB、最小 133.7、最大 137.5、相对第三样本最差漂移 **−2.56 %**（门限 ±5 %），0 验证错误。Debug `--gpu-debug` 两臂：960×540 / 1,500 就绪帧的 `--lod-debug`（512 框线框每帧重写）0 验证错误；640×360 / 2,000 帧 + 三次 `--load-during` 换入的 4 条 `Scene swap`（首次 + 3 次替换）每条都 `0 retired group(s) waiting`、15 个上传作业 3.37–3.55 MiB、0 验证错误（心跳数包含加载期 sky-only 帧，所以 1,500 就绪帧会打到 frame 2,500）。CTest Debug/Release 4/4。这一项同时把 M0-27 的「10 分钟长稳」补齐；Alt-Tab 专项与重复退出重开不在本臂，改由 M0 收尾的 `out/m0-27-window.ps1` 在默认 `pbr_showcase` 上覆盖（§5.26）。Release exe 5,275,648 B（5.03 MiB，静态 CRT，较 M3-09 +10,752 B）、Debug 12,243,456 B。

### 10.12 M3-11 调试可视化（2026-10-27）

`out/m3-11-verify.sh` 先构建 Release/Debug，再以 720p 4× + `--animation-time 0 --animation-paused` 截取 `pbr_showcase.glb` 的五个视图（四模式各重复一次）、异步与 `--no-async-load` 对照、`scale_block.glb` 的 AABB 计数与冻结视锥外部观察，然后跑像素/日志断言、着色器 delta、完整 M3-10 门禁与两配置 CTest。下表是 pbr 720p 的实测。

| 视图 | 框 / 顶点 | 相对 `none` 的像素差 | draws | 常驻 MiB |
| --- | --- | --- | --- | --- |
| `none` | — | — | 24 | 251.10 |
| `aabb` | 10 / 240（pbr）；3,119 / 74,856（scale 自动机位）；1,368 / 32,832（scale 街面机位） | max 205 / mean 0.9216 / 47,126 px（5.113 %） | 25 | 257.10 |
| `frustum` | 2 / 48 | max 209 / mean 0.7184 / 89,258 px（9.685 %） | 25 | 251.10 |
| `normals` | — | max 244 / mean 27.1746 / 100 % | 12 | 133.91 |
| `material` | — | max 191 / mean 23.9381 / 100 % | 12 | 133.91 |

`normals` vs `material` 另差 max 255 / mean 13.8608 / 133,519 px（14.488 %）。账本差来自目标集合：`aabb` 只多 `overlays` 6.00 MiB（4,096 框 × 24 顶点 × 32 B × 2 帧在飞），`frustum` 的 1.5 KiB/槽落在 `overlays` 的舍入内、总数不变；`normals`/`material` 不分配 OIT 与后处理目标，`post 0.00`、`targets ×2 98.44`，比默认少 117.19 MiB。四模式重复截图逐字节一致；`pbr` 与 `scale_block` 的 AABB/视锥异步与 `--no-async-load` 也逐字节一致——异步首建时日志打的是自动机位的 3,119 框，同步路径打的是 CLI 街面机位的 1,368 框，像素不受影响。

**视锥冻结**：`pbr_showcase` 的日志是 `Frozen debug frustum: 0.04 m to 3883.68 m from the framing camera | scene bounds (-5.50 0.00 -5.50) - (5.50 2.15 5.50)`；`scale_block --camera-yaw 210 --camera-pitch 28 --camera-zoom 3` 是 0.23 m / 22312.21 m，场景盒 `(-30.74 0.00 -31.17) - (30.66 24.40 30.68)`。近/远面由自动取景公式 `near = max(0.02, radius·0.005)`、`far = max(1000, radius·500)` 得到，所以视锥跨度随场景半径变化；resize 与运行期 orbit 不重冻（§5.25）。

**默认零变化（含一处已登记的 1 LSB 漂移）**：默认 `none` 的渲染路径未改（`debugParams = 0`、`debugView = 0`，debug 缓冲不分配/不构建/不上传/不绘制），内嵌的完整 `out/m3-10-verify.sh` 退出码 0——23 用例矩阵 23/23、六份历史 720p 基线 6/6、异步/同步、LOD0 孪生门全部逐字节一致；八份规模基线对 M3-10 冻结版本是 **7/8**：`1080p-street` 在 (1484,826) 的绿通道 +1 LSB（详见 §10.11 复测段与 §12 第 33 条偏差 ⑬），旧基线保留为 `1080p-street.m3-10.bmp`、重冻后门禁 8/8。CTest Debug/Release 4/4。着色器 78 个文件不变，仅 `scene.frag`、`oit.frag`（共享 include 重编译）、`tonemap.frag` 的 DXIL+SPV 六份变化，无新增/删除产物。

**性能（`scale_block.glb` 街面位姿，720p 4×、600 帧、`--novsync`、三轮中位）**：

| 臂 | CPU ms | record ms | GPU 提交跨度 ms | 墙钟 ms | FPS | draws |
| --- | --- | --- | --- | --- | --- | --- |
| `none` | 1.99 | 1.97 | 3.19 | 5.31 | 188.2 | 44 |
| `aabb` | 2.22 | 2.20 | 3.40 | 5.84 | 171.1 | 45 |

AABB 的额外成本是每帧按可见图元重写 32,832 个顶点（1.05 MiB）并多 1 个 draw：CPU +0.23 ms、GPU +0.21 ms、墙钟 +0.53 ms（同一会话；上一会话的量级为 +1.06 / +0.13 / +1.11 ms，跨会话漂移内绝对值只作记录）；两臂的 shadow draws 33、batches 30、instances 1,368、shadow instances 3,023、visible 1,368、culled 2,142、链 542、`lod 222/125/0/0`、LOD 丢弃 693、三角形 296,502 of 418,558 完全相同。跨会话 GPU 绝对值只作记录，不设新预算。

**Debug 验证层**：`--gpu-debug` 640×360 / 20 帧的 `aabb`/`frustum`/`normals`/`material` 四模式均 0 验证错误。

### 10.13 M1-08 资产注册表（2026-10-27）

`out/m1-08-verify.sh` 八段（两配置构建 + CTest 5/5 → `A→B→A` 命中 → 跨模型共享 → 三臂像素 + 六份历史基线 → capacity 2 淘汰与泄漏 → Debug `--gpu-debug` 200 帧 → 命中/未命中墙钟 → M3-10 长稳换入段 + `out/m3-04-stability.sh` + 完整 M0 收尾门禁），末行 `M1-08 verify: PASS`、退出码 0。机制见 §5.27，逐条验收见清单「M1-08 资产注册表验收快照」，偏离见 §12 第 35 条。所有毫秒都是 640×360、隐藏窗口、`--novsync`、`--animation-time 0 --animation-paused` 钉位的 Release 同会话实测；跨会话只作记录。

**命中换入的解剖**（`pbr_showcase → lights_showcase → pbr_showcase`，默认 8 MiB 上传预算）：第三次换入是 `Swap split: staging 0.00 ms, frame fences 0.04 ms, deferred release 0.00 ms, derived state 9.03 ms, pipelines and bindings 1.83 ms, bookkeeping 0.29 ms | request to ready 11.26 ms`，加 `Scene swap: 11.19 ms | 0 upload job(s), 2.17 MiB on the device | 0 retired group(s) waiting` 与 `Upload window: 0 frame(s)`——零作业、零分帧、零解码，剩下的全是「安装」：派生状态（skin/animation/LOD/环境）、管线与绑定、记账。第一次 A 的换入是 `staging 0.00, frame fences 0.17, deferred release 0.03, derived state 0.04, pipelines and bindings 1.35, bookkeeping 0.50 | request to ready 175.83 ms`，那 175.83 ms 里 8.28 ms 是 worker 解码、4 个 `Upload frame` 是被摊开的上传。

| 编排（三轮中位） | 注册表开＝命中 | 注册表关＝未命中 | 总墙钟比 | 两臂同付的安装段 | 注册表负责的那段（解码 + 每一帧上传）开 / 关 | 该段比 |
| --- | --- | --- | --- | --- | --- | --- |
| `pbr ↔ lights ↔ pbr`，默认 8 MiB | 11.38 ms | 34.58 ms | 3.0× | 11.24 ms | 0.11 / 24.09 ms | **219×** |
| 同上，`--load-budget 64` | 9.93 ms | 53.59 ms | 5.4× | 9.82 ms | 0.11 / 43.42 ms | **395×** |
| `scale_block ↔ scale_block_small`，`--load-budget 64` | 13.44 ms | 165.72 ms | **12.3×** | 12.02 ms | 1.42 / 152.56 ms | **107×** |

冻结判据「命中换入的墙钟相对未命中至少低一个数量级」在**总墙钟**口径上不可达：安装段是契约明确留在注册表之外的固定成本（命中臂 11.24 ms 里 11.19 ms 就是它），两条路径逐毫秒同付。门禁因此把这一条拆成三段同时成立的硬判据——总墙钟严格更快、命中零作业/零分帧/第三次 `Async decode ready` 消失/`Registry swap: staging 0.00 ms`、注册表负责的那段 ≥10×（实测 107–395×），并把总比值与原因逐轮打印。上传预算从默认 8 MiB 压到 64 KiB 时，未命中侧 pbr 的分帧窗口从 4 帧涨到 13 帧（同一批纹理被切成更多作业，`14 upload job(s)` → `20 upload job(s)`）、`scale_block` 是 35 帧，而命中侧恒为 `Upload window: 0 frame(s)`——量级差随预算收紧而放大。

**元数据快照的成本**（冻结风险 ④ 的实测门槛）：`scale_block.glb`（4,208 节点 / 4,203 图元 / 13 材质 / 6 图）插入行 `metadata copy 2.59 ms / 2.11 MiB`、命中拷回行 `metadata copy 1.09 ms`，占该次命中总墙钟 13.44 ms 的 8.1 %，未触达「>10 % 就改 `shared_ptr<const Scene>`」的门槛，本项保持值拷贝。`pbr_showcase.glb` 是 1.15 ms / 0.01 MiB，`lights_showcase.glb` 0.02 ms / 0.01 MiB，`registry_shared_a.gltf` 0.27 ms / 0.00 MiB——快照字节只算保留字段，重数组已 swap 空，所以「MiB」列与 GPU 驻留不是一个量纲。

**跨模型共享**（`registry_shared_{a,b}.gltf`，`--registry-capacity 3 --registry-gpu-mib 512`）：第一条插入 `2 image view(s), 0 shared`、第二条 `2 image view(s), 2 shared`，注册表统计 `2 entry(s), 0 hit(s), 2 miss(s) | evictions 0 | retained 0.73 MiB`，账本 `created 221, released 221, peak 113`；同编排的 `--no-asset-registry` 臂是 `created 231, released 231, peak 123` 且不打印任何 `Asset registry:` 行。两臂截图逐字节一致——共享只减少对象，不改变采样；`Resident GPU memory:` 在两臂完全同值（`87.20 / 87.93 / 87.87 MiB`，它只汇总**当前显示**场景），共享的收益只体现在账本的 `created` 与 `Asset registry: … retained` 行上。

**淘汰与留不住的两臂**：`--registry-capacity 2` 连换 5 个模型再回到首个（6 次换入）打印 6 行 `Scene swap` 全部 `0 retired group(s) waiting`、总计 `2 entry(s), 0 hit(s), 6 miss(s) | evictions 4 | retained 3.46 MiB`（Debug 同臂 `evictions 4`、`retained 3.47 MiB`、账本 `created 573, released 573, peak 134`、`0 live`）。0 命中是这套编排的**预期**：capacity 2 下首个模型在返回前早已被挤出两次。`--registry-capacity 1` 与 `--registry-gpu-mib 0` 各跑 `A→B→A` 都是 `1 entry(s), 0 hit(s), 3 miss(s) | evictions 2`，且账本与 `--no-asset-registry` 臂完全同形 `created 397, released 397, peak 123`——两个「留不住」的设置在资源轨迹上与关闭注册表等价，这比单独的截图一致更强。预算为 0 不会空转：`evict` 选不出受害者就停，正在显示的条目由 `MR_ASSERT_MSG` 挡住。

**统计语义的一处修正**：退出总计的 `decoded D MiB skipped` 初版只计条目保留的元数据（pbr 命中会打 0.01 MiB，与同行 `uploaded 2.17 MiB skipped` 差两个数量级、读者会当成缺陷）。现按「worker 本会产出的全部 CPU 载荷」计，即 `metadata.bytes + metadata.releasedBytes`（保留元数据 + 快照丢掉的重数组），实测 `decoded 1.75 MiB skipped, uploaded 2.17 MiB skipped`。门禁钉住这个语义：`decoded` 必须严格大于同一 run 插入行的 `metadata copy` 字节，且总计的 `retained` 与插入行字段一致（`Asset registry: 2 entry(s), 1 hit(s), 2 miss(s) | decoded 1.75 MiB skipped, uploaded 2.17 MiB skipped | evictions 0 | retained 2.31 MiB`）。

**内存口径（读日志必须先理解的这一点）**：`Resident GPU memory:` 仍是「当前显示场景 + 固定目标」，M3-10 的 1.5 GiB 预算门继续只读这一行；注册表多缓存的字节走独立一行 `Asset registry: N entry(s), X MiB retained beyond the displayed scene`，**两行相加才是设备总量**。`A→B→A` 实例：命中后显示 `90.26 MiB` + `retained 0.12 MiB`（只剩 lights 的几何），退出时缓存 `retained 2.31 MiB`；`scale_block` 命中后 `93.07 MiB` + `retained 4.12 MiB`、退出 `9.79 MiB`；长跑换入段（M3-10 的 `scale_block` 2,000 帧 + 三次 `--load-during`）命中 2 次、`decoded 9.04 MiB skipped, uploaded 7.11 MiB skipped | evictions 0 | retained 9.91 MiB`、账本 `created 3451, released 3451, peak 155`、`0 live`、心跳 `retired groups 0`。默认 capacity 3 + 256 MiB 上限下，最多 2 条非显示条目能占的字节由 `--registry-gpu-mib` 直接约束，超预算按 LRU 丢整条（连带其独占视图，共享视图留到 `refs == 0`）。

**默认零变化与稳定性**：`--no-asset-registry` 的六份 720p 基线（`--no-bloom --no-fxaa` 口径）对 `out/m3-05-baseline` 6/6 逐字节一致；内嵌的完整 M0 收尾门禁继续跑 23 用例矩阵、八份规模基线、异步/同步与 LOD0 孪生门并打印 `M0 close verify: PASS`；零着色器改动，78 份产物与 M3-11 快照一致。Debug `--gpu-debug` 200 帧三次换入（`pbr → lights → transparency → pbr`）0 验证错误、`3 entry(s), 1 hit(s), 3 miss(s)`、每次 `0 retired group(s) waiting`、账本 `0 live`；`out/m3-04-stability.sh` 六套件整跑退出码 0。`tools/generate_registry_assets.py` 复用 `generate_test_assets` 的 `GltfBuilder`/`box`/`uv_sphere`/`make_albedo`/`make_orm` 与 `FIXTURE_DIR`，重跑逐字节稳定（md5 `0a5db970…` / `e02f8099…` / `2004b8c8…` / `53fea6ea…`）。

### 10.14 M4-01 Vulkan 跨后端差值与后端开销（2026-10-28）

机制见 §5.30，逐条验收见清单「M4-01 Vulkan 运行验证验收快照」，偏离见 §12 第 37 条。本节全部数字来自 `bash out/m4-01-verify.sh` 的**第三次**完整运行（`out/m4-01-gate-run-3.log`，十段全绿、末行 `M4-01 verify: PASS`；各臂日志与截图在 `out/m4-01-verify/arms-{vulkan,d3d12}/`）；首跑 `--freeze` 的产物整体保留在 `out/m4-01-verify-run1-driver-order-invalid/`（含 `gate-run-1.log`），它录下了本节引用的阈值与 `.spv` 快照，但其内嵌链因默认驱动顺序被动过而失败；第二跑（`out/m4-01-gate-run-2.log`，其链日志以 `-run2` 后缀另存）段 1～8 全绿、只在历史门禁的**着色器指针**上跌倒，那批指针随后扩到七个脚本并按 §12 第 37 条 ⑫ 重做。三跑的阈值与 `.spv`/`.dxil` 哈希互相复现，故本节的证据以第三跑为准（§12 第 37 条 ②⑨⑫）。跨会话只作记录。

**前提：两后端必须落在同一块 GPU 上**，否则「差值」里没有可比的东西。同一份二进制、同一台机器，门禁的校验层段原样打印两行 identify 证据（`out/m4-01-gate-run-2.log`，逐字）：

```text
vulkan      GPU: NVIDIA GeForce GTX 1650 (driver version 621.1.0.0)
            Shader format: SPIR-V (available mask 0x2)
direct3d12  GPU: NVIDIA GeForce GTX 1650 (driver version 32.0.16.2101)
            Shader format: DXIL (available mask 0xc)
```

裸 loader 侧记同一块卡的 `api 1.4.357 driver 621.4.0`、`deviceType` 被驱动报成 `INTEGRATED_GPU`（`out/m4-01-vk-probe.log`）；SDL 的驱动版本串与 loader 的不同是版本位数差异，属环境事实、不是缺陷。

**同后端确定性**：Vulkan 编排（41 臂：33 个截图臂 + 6 个探针/基准臂 + 2 个可见窗口臂）连跑两遍，33 个截图臂的 BMP **全部逐字节相同**（`vulkan run-to-run: 33/33 screenshot arm(s) byte-identical`），两遍的退出码与验证错误计数也逐项同值（`=== driver vulkan: arms=41 nonzero_exit=0 validation_total=1 ===` ×2，那 1 条是 `--leak-probe` 夹具故意漏一个 `VkBuffer` 的 `05137`）。所以「Vulkan 自己不稳定」这条解释在跨后端差异上被排除。

**跨后端逐臂差值**（`out/m4-01-cross-backend-thresholds.txt`，34 行 = 33 个截图臂 + `street` 对冻结基线那一行；口径是 `out/bmp_diff.py`，1280×720，「max」= 单通道最大绝对差，「mean」按通道求和摊到全帧）：

| 分布 | 实测 |
| --- | --- |
| 逐字节相同的臂 | **0 个**（DXIL/SPIR-V 两条浮点管线不假设相等，这是把「不等」作为观测记录下来） |
| max ≤ 1（1 LSB 内） | 7 个臂：`anim`、`draco`、`lights`、`morph`、`oitlayers`、`shadowmapdebug`、`skin`（`shadowmapdebug` 只 5 个像素有差、mean 0.0000） |
| mean ≤ 0.07 | 26 / 34 个臂 |
| 差异像素占比 ≤ 5 % | 27 / 34 个臂 |
| max 的最坏值 | `loddebug` **196**、`viewaabb` 186、`nobloom` 156、`frustumdebug`/`viewfrustum` 140 |
| 差异像素占比的最坏值 | `street` **34.832 %**（mean 0.8343、max 79、40,692 通道 >8）、`loadstress` 9.984 %、`viewfrustum` 8.693 %、`scaleblock` 7.237 % |

`street` 是 `scale_block.glb` 的冻结 720p 城市位姿（`--msaa 4`、`--camera-zoom 0.25`），它既是「差异像素最多」的臂，也是**唯一一个**门禁直接与历史冻结基线对拍的臂——D3D12 侧的 `street.bmp` 与 `out/m3-10-pixel-baseline/720p-street.bmp` **逐字节相同**（门禁硬断言），所以那 34.832 % 也就是 Vulkan 相对冻结基线的偏差；阈值文件里 `street` 与 `street-frozen` 两行数字逐字相同不是巧合。

**差值落在哪里**（`python out/m4-01-edge-diagnostic.py 参考.bmp 对照.bmp 8`，证据 `out/m4-01-edge-diagnostic.txt`；「边缘」= 参考图上该像素与四邻域任一通道差 ≥8）：

| 臂 | 差异像素 | 帧内边缘像素 | 差异像素落在边缘 | `>8` 的差落在边缘 |
| --- | --- | --- | --- | --- |
| `street` | 321,016（34.83 %） | 495,520（53.77 %） | **317,450 = 98.9 %** | 23,909 / 23,957 = **99.8 %** |
| `pbr` | 20,441（2.22 %） | 52,343（5.68 %） | 16,681 = 81.6 % | 1,874 / 1,875 = **99.9 %** |
| 自对照（同一张图对同一张图） | 0 | 495,520 | — | — |

差异像素上的平均差只有 3.44（`street`）/3.43（`pbr`），而 `>8` 的大差几乎全部落在边缘——这是**逐后端光栅化与覆盖规则不同**的形状（MSAA 边沿采样、半像素偏移、Y 翻转），不是着色数学分叉的形状：后者会在平坦面上成片亮起，而自对照臂证明判据本身不会凭空报差。`street` 的 98.9 % 比 `pbr` 的 81.6 % 更接近 100 %，是因为那座城市的帧本身有 53.77 % 的像素位于边缘（`pbr` 只有 5.68 %），基数就压在那里。

**后端开销对照（可见窗口，不是预算门）**：`--hidden` 下 Vulkan 拿不到交换链纹理（`src/render/renderer.cpp:7167-7171` 走 `lastFrameSkipped_`），以「已呈现帧」为口径的基准臂打印 `Benchmark produced no samples (all frames were skipped)` 且**仍退出 0**，所以耗时对照用可见窗口 + `--novsync`（present mode IMMEDIATE）单独跑一轮：同一 `scale_block.glb`、640×360、MSAA 4×、16 帧（4 帧预热），两份日志 `out/m4-01c-bench-{vulkan,d3d12}-visible.log`。

| 指标 | Vulkan | D3D12 |
| --- | --- | --- |
| CPU（record + submit）mean / median / p95 | **1.48 / 1.52 / 1.83 ms** | 2.30 / 2.22 / 2.98 ms |
| record（命令编码 + tonemap）mean / median | 1.44 / 1.48 ms | 2.26 / 2.19 ms |
| GPU 串行 submit→fence 跨度 mean / median | 1.41 / 1.40 ms | **0.93 / 0.95 ms** |
| 墙钟 mean | 2.88 ms（346.7 FPS） | 3.22 ms（310.2 FPS） |
| 加载帧数 / 其 CPU mean | 7 帧 / 2.09 ms | 3 帧 / 17.18 ms |
| `Swap split:` 管线与绑定段 | 5.57 ms | 37.46 ms |
| `request to ready` | 147.97 ms | 249.86 ms |
| `draws 49`、`shadow draws 34`、`batches 35`、`instances 3119`、`visible 3119`、`culled 0`、`chains 542`、`lod 9/129/404/0`、`lod culled 1084`、`tris 166854 of 820966` | 逐项相同 | 逐项相同 |

**最后一行是本节最有价值的一条**：两个后端在剔除与 LOD 记账上逐字段同值，说明上面所有耗时与像素差异都发生在「提交与着色」这一侧，CPU 侧的场景决策路径后端无关。Vulkan 侧 CPU 更便宜、GPU 跨度更长（1.41 vs 0.93 ms）——单次运行、640×360、只有 16 帧，**不构成结论也不设预算**；管线创建段差一个数量级（5.57 vs 37.46 ms）是首次换入的一次性成本，两后端在 `pipelines and bindings` 里做的活本来不同（D3D12 要 DXC 编译与 PSO 创建、Vulkan 只是 `vkCreateShaderModule` + `vkCreateGraphicsPipelines`），跨会话漂移大。真正的后端耗时对比要等 SDL 提供 timestamp query（§12 遗留项，本里程碑明确写在范围外）。

### 10.15 M4-09 默认驱动顺序与长稳对照（2026-10-29）

机制见 §5.30，验收见清单「M4-09 Windows 默认优先 Vulkan 验收快照」，偏离见 §12 第 38 条。本节全部数字来自 `bash out/m4-09-verify.sh --freeze` 的**第三次**完整运行（`out/m4-09-verify-run3-pass.log`，十段全绿、末行 `M4-09 verify: PASS`、退出码 0；六臂日志与截图在 `out/m4-09-pixel/`，冻结的六份默认基线在 `out/m4-09-pixel-baseline/`，长稳日志在 `out/m4-09-soak/`）。前两跑都在长稳段作废：默认窗口在跑满预算前被桌面上的人关掉，进程照常 exit 0、账本照常 `0 live`，只有事后补的预算自检能看见（首跑两臂末次心跳 10,000 帧 / 166.53 s 与 1,000 帧 / 16.63 s；第二跑 d3d12 臂 35,000 帧 / 582.95 s，同跑的内嵌链又因操作者中断构建而报 `Exit code 0xc0000142`）。两份日志各自保留为 `out/m4-09-verify-run1-soak-truncated.log` 与 `out/m4-09-verify-run2-soak-truncated.log`，其长稳数字不入本节；同一条命令行原样重放跑到 39,000 帧 / 649.71 s 的证据在 `out/m4-09-soak-probe/rerun.log`，它排除了 CLI 有隐藏上限。

**默认路径**（不传 `--driver`、不传 `--hidden`，1280×720，`--gpu-debug` 常开）：`out/m4-09-pixel/*.log` 逐臂打印 `GPU driver: vulkan`、`Shader format: SPIR-V (available mask 0x2)`、`GPU resource ledger: 0 live`（六臂 `created`/`released` 98–134，峰值 89–99），identify 行是 `GPU: NVIDIA GeForce GTX 1650 (driver version 621.1.0.0)`。同一编排再跑一遍，六张 BMP **6/6 逐字节相同**；同一组臂改显式 `--driver vulkan`，与不传驱动的六张**6/6 逐字节相同**——默认后端不是第二条代码路径。六份冻结基线（`pbr`、`pbr-nooit`、`transp`、`transp-nooit`、`lights`、`probe`，与 `out/m3-10-pixel-baseline/` 同名）本轮 **6/6 identical**。

**历史臂与钉驱动**：静态核对打印 `launcher files: 41, sites: 111, direct3d12 sites: 95` 与 `inventory rows: 39, sites: 94, per-file counts matched: yes`，四个只引用镜像名而不启动进程的 `.bat` 与 `out/m4-09-pin-backup/` 逐字节相同；运行期统计内嵌链自己的 11 个日志目录，`GPU driver: direct3d12` 合计 **288** 条、`vulkan` 0 条、其它 0 条，逐目录计数与 `out/m4-09-pin-runtime.txt` 逐行相同。同一跑里 `.dxil` 39/39 等于 `out/m4-07-shader-md5.txt`、`.spv` 39/39 等于 `out/m4-01-shader-md5.txt`，两半都是 `changed 0` 且没有 freeze 通道；内嵌 `M1-08 verify: PASS`，直接跑的 `out/m3-09-verify.sh` exit=0（末行是产物 md5 `ffde1f1d727b90d32f59f931f5b89eae`）。

**长稳对照**（可见窗口、`scale_block` 720p 4×、`SOAK_SECONDS=660`、心率 1000 帧、`--pass-timings`；校准段各 600 帧）：

| 指标 | 默认（`vulkan`） | `--driver direct3d12` | 差 |
| --- | --- | --- | --- |
| 校准帧率 / 计划 | 60.2 FPS / 39,732 帧（660.0 s） | 60.1 FPS / 39,666 帧（660.0 s） | — |
| 心跳 / 末次心跳 | 39 / 39,000 帧、651.37 s、59.9 FPS 均值 | 39 / 39,000 帧、651.13 s、59.9 FPS 均值 | +0 |
| 帧 CPU 均值 | 15.644 ms | 15.645 ms | −0.01 % |
| RSS 首 / 末 / 峰 | 34,720 / 183,336 / 199,716 KiB | 21,204 / 140,680 / 141,384 KiB | +63.74 % / +30.32 % / +41.26 % |
| 账本 | `created 39904, released 39904, peak 139`、0 live | `created 39838, released 39838, peak 139`、0 live | — |

两臂的场景记账逐项相同（`draws 49`、`shadow draws 34`、`batches 35`、`instances 3119`、`visible 3119`、`culled 0`、`retired groups 0`），CPU 均值那一列几乎重合不是巧合。**RSS 是这一段唯一的大数**：默认臂的起点与峰值都更高（首 +13,516 KiB、峰 +58,332 KiB，约 +57 MiB），末值仍高 42,656 KiB；两次运行都是 125 个样本、账本完全收敛，所以这里只记录、不设预算，也不下「Vulkan 泄漏」的结论——差落在校验层与驱动驻留侧，要定位得把两臂都换成 `--no-gpu-debug` 或等 SDL 提供内存统计，两者都在本里程碑范围外（§12 第 38 条风险栏）。快慢同样不是判据：60 FPS 是 vsync 上限，两臂 CPU 均值差别在千分之一量级，这个口径分辨不出后端开销的差异。

### 10.16 M4-07 稳定性：注入臂、崩溃块与长稳（2026-10-29）

机制见 §5.29，逐条验收见清单「M4-07 稳定性验收快照」，偏离见 §12 第 39 条。本节全部数字来自 `bash out/m4-07-verify.sh` 的**通过跑**（`out/m4-07-verify-run4-pass.log`，九段全绿、末行 `M4-07 verify: PASS`、退出码 0）；更早的四次尝试（`run-1` 在 2026-10-28 13:31 失败于内嵌链、`run-2` 13:56 是脚本语法错误、14:43 的一跑被外部中断且没有判定行、今日 `run3` 是诊断出注入臂漏钉驱动后的**有意中止**）的日志全部原样保留，清单「历史快照的处置」逐份点名。所有臂都在显式 `--driver direct3d12` 下跑——M4-09 之后不传驱动会落到 Vulkan，而隐藏窗口的 Vulkan 不呈现帧，`submit` 注入点因此不可达（§5.29 最后一条）。

**五阶段注入臂把四档失败各走了一遍**（每档一臂 × 两配置，共 10 臂；注入点在第一帧之后的第一个匹配点开一枪）：

| 阶段 | 合成错误串（前缀） | 分类 | 阶段判定 | 策略 | 退出码 |
| --- | --- | --- | --- | --- | --- |
| `acquire` | `SDL_AcquireGPUCommandBuffer failed: out of memory (injected)` | `TerminalInternal`（兜底） | `command_buffer` | `terminate` | 1 |
| `swapchain` | `SDL_AcquireGPUSwapchainTexture failed: the adapter does not support …` | `Configuration` | `swapchain_acquire` | `terminate` | 1 |
| `submit` | `SDL_SubmitGPUCommandBufferAndAcquireFence failed: DXGI_ERROR_DEVICE_REMOVED …` | `TerminalDevice` | `submit` | `terminate` | 1 |
| `fence` | `SDL_WaitForGPUFences failed: D3D12 device lost (injected)` | `TerminalDevice` | `fence_wait` | `terminate` | 1 |
| `nulltexture` | `SDL_AcquireGPUSwapchainTexture returned a null swapchain texture: …` | `Transient` | —（不写判定行） | `retry`（跳过该帧） | 0 |

十臂全部满足「`Injected failure:` 恰好 1 行、没有 SDL 内部断言、账本回 `0 live`」；四个终止臂还要求判定行与信息块各 1 行（`sdl-assert=0 class=1 block=1`），`nulltexture` 两配置都是 `exit=0 class=0 block=0`——**「瞬态就继续跑」不是纸面策略，而是有一条可执行的臂在证明它**。

**崩溃臂的五种出口都是「非 0 非 1」**（`--incident-arm`，device、账本与日志环都还活着时执行；整段套 `timeout 900`，批处理 `exit=0` 说明没有交互式对话框把进程挂住）：

| 臂 | 退出码 | 原因行 | 帧数 | 栈深 |
| --- | --- | --- | --- | --- |
| `release-access` | `0xC0000409`（静态 CRT fastfail） | `unhandled exception`（`0xC0000005` + 地址） | `7p/0s` | 14 |
| `release-terminate` | `0xC0000409` | `std::terminate` | `8p/0s` | 8 |
| `release-gpudebug-access` | `0xC0000409` | `unhandled exception` | `8p/0s` | 14 |
| `debug-access` | `3` | `unhandled exception` | `7p/0s` | 21 |
| `debug-terminate` | `3` | `std::terminate` | `8p/0s` | 15 |

判据不止退出码：字段名必须齐全且按冻结顺序出现、`exception:` 行在 SEH 臂带 `code=`/`address=` 而非 SEH 臂必须是 `-`、`frames:` 必须符合 `<n> presented, <m> skipped`、栈不超过 24 帧且每帧形如 `mr.exe+0x…`、块在 stderr 与日志文件里**各恰好一次**、末尾有 `Incident written.`。`release-gpudebug-access` 存在的意义是把 `--gpu-debug` 打开后的 SDL 输出也扫一遍：信息块仍在，5/5 臂全过。注意 `7p/0s` 与 `8p/0s` 只在 D3D12 隐藏窗口成立；同一命令在 Vulkan 隐藏窗口下是 `0p/8s`（第 5 帧后崩溃臂才执行），`frames:` 行不是常数。

**日志 sink 的判据是「开关不改变可见形状」**：同一条命令连跑两遍（无 sink）得到 62 种 stderr 行形状且逐行相同；带 `--log-file` 的一跑同样是 62 种、与无 sink 的逐行相同——文件 sink 只增加文件里的行，不改变 stderr。文件侧：96 行里 70 行带 `[YYYY-MM-DD HH:MM:SS.mmm][LEVEL]` 时间戳、23 行 `[argv]`、1 行 `=== mr session begin` 与 1 行 `=== mr session end exit=0 ===`；两张 720p 截图（无 sink 与有 sink）都与 `out/m3-10-pixel-baseline/720p-street.bmp` 逐字节相同，所以 sink 既不改变像素也不改变控制台合同。

**长稳：请求 660 s，实跑 809 s**。标定段先跑 8000 帧预热、再跑 8000 帧取 6000–8000 的边际率，得 `339.6 FPS`，于是预算 `ceil(339.6 × 660) = 224,136` 帧；实际稳态约 279 FPS，所以进程跑了 809 s 才完成，**比请求长 23 %**（下界判据是 0.9×660 = 594 s，上不设限，实跑值只记录）。同一台机器上被中止的 run3 标定是 `270.3 FPS`——两次相差 25.6 %，说明边际率仍有会话漂移，这是「预算按标定而不是按时钟」的代价，登记在 §12 第 39 条。

| 指标 | 带 sink 的长稳 | 无 sink 的 A/B |
| --- | --- | --- |
| 帧预算 / 最后一次心跳 | 224,136 / `frame 220000` | 同左 |
| 心跳数 | 44（`--heartbeat 5000`） | 未统计（只读最后一行） |
| 最后心跳的墙钟 / 平均 FPS | **788.3 s / 279.1** | 772.34 s / 284.8 |
| 进程墙钟（shell 计时） | **809 s** | **799 s** |
| 常驻 GPU 总量（45 条账本行） | **254.79 MiB，45 条全同值** | 未逐行统计 |
| 提交字节（PrivateMemorySize64） | 431.6 MiB（431.4–432.0），worst **+0.09 %** | 427.5 MiB（427.3–430.6），**+0.73 %** |
| 工作集（仅记录） | 140.5 MiB（139.0–140.7），**−1.06 %** | 137.5 MiB（135.0–138.9），**−1.82 %** |
| 校验错误 | **0** | 未断言 |
| sink 行数 | **980 = 803 秒级普查 + 44 对心跳 + 启动/收尾**，1 个会话横幅 | 无 sink |

「提交字节 ±5 %」是硬判据（+0.09 %），工作集只记录；A/B 的作用是证明「带 sink 的长稳数字不是 sink 自己造成的」——两跑的提交字节与工作集几乎同值（差 4.1 MiB / 3.0 MiB），墙钟差 10 s（1.3 %），落在会话噪声内。sink 的 803 条秒级普查行对 809 s 墙钟（≈99 % 覆盖率）与 44 对心跳行对 44 次心跳，证明追加文件没有丢行——64 行环只是崩溃上下文快照，不是文件缓冲。

**重启轮**是 13 个独立进程（12 次常规重启 + 1 次补 M0-27 的带 sink 重启）落进同一个追加文件：`13 begin / 13 end`，每轮的账本都是 `0 live`。它是「设备丢失不重建、靠进程重启恢复」这条策略的替代证明——真丢设备在门禁里造不出来，但「重启后回到干净状态」每次门禁都在验。



| 风险 | 影响 | 概率 | 缓解 |
| --- | --- | --- | --- |
| SDL_GPU API 限制（4 个 uniform 槽、无 bindless、无 render graph） | 中高 | 中 | M0 冻结绑定与 uniform 方案；按实际限制设计材质/光照；避免提前抽象 |
| Slang 生成的 DXIL 未签名，无开发者模式的机器可能拒绝加载 | 高 | 中 | 构建期已用运行期同一份 `dxil.dll` 校验器全量校验 37 个容器 + 截断自检（M0-05），格式问题在构建阶段就会暴露；但**签名不可得**（DXC 1.9/2026 都不写 `SIGN` part），所以未签名产物在无开发者模式机器上的加载仍未验证——这是发布前必须解决的真实风险，M4-04 在无开发者模式的干净机器上重估（换签名工具、随包带 `dxil.dll`，或接受发行限制），不能依赖开发者模式 |
| Slang 跨后端绑定布局差异（DXIL/SPIR-V） | 高 | 中 | D3D12 已实测；SPIR-V 只有编译校验，SDL Vulkan 的合并图像采样器适配留到 M4；升级 Slang 后重跑约定测试 |
| 静态 CRT 与 vcpkg 三元组不匹配 | 构建失败 | 高 | 统一 `x64-windows-static`；CI/本机配置检查；不混用 `/MD` 库 |
| glTF 复杂度（sparse、负缩放、材质扩展、骨骼） | 高 | 高 | 规范导入器 + 明确支持矩阵 + 测试资产；不支持的扩展显式失败 |
| 坐标/UV/矩阵/绕序错误 | 高 | 高 | 约定表 + 专用测试网格 + 截图回归；M0 就验证 |
| GPU 资源生命周期错误（在飞资源被释放/改写） | 高 | 低 | 2 帧在飞 + fence + 延迟释放（已实现）；Debug 验证层 |
| 色彩空间双重编码或漏编码 | 中高 | 中 | 固定 sRGB 纹理列表；M0 查询交换链格式；灰阶/彩条测试图 |
| 性能不达标（绘制数/材质变体/阴影） | 中 | 中 | 统计与预算；排序、实例化、变体合并；M3 再做 GPU 剔除 |
| 加权混合 OIT 是近似：异色多层、自发光高亮层的合成不等于真排序 | 中 | 中 | 覆盖度用 `ln(1-α)` 精确化，单层与等色多层两条代数性质进单测；异色多层以 `transparency_showcase.glb` 截图评估；`--no-oit` 保留逐像素对照 |
| MSAA 显存/带宽随采样数线性增长，4K 8× 可达 3.3 GiB | 中 | 中 | 采样数启动时可配、默认 4；能力查询逐级回退；1× 不分配多采样资源；4K 1×/4×/8× 性能已测，8× 仅在显存允许时手动开启 |
| 蒙皮调色板/GPU 顶点存储缓冲的容量与绑定错误 | 中 | 中 | 单 skin 1024 关节、全局 65536 矩阵上限并回退；2 帧在飞各一套 storage/transfer buffer；主/阴影通道都显式绑定 `t0, space0`；Debug 验证层与 `skinning_sampling.glb` 逐值测试 |
| morph 增量的顶点端读取带宽随「激活目标数 × 顶点数」增长；上传前 CPU 副本 + GPU 副本双倍常驻 | 中 | 中 | 每图元 16 目标、全场景 32 MiB 增量上限并在超限时整块作废 warning；零权重目标在着色器里 `w > 0` 跳过不读；`--no-morph` 完全退回静态/蒙皮管线且不分配 morph 缓冲；CPU 副本已由 M3-04 在换入后释放，量化/压缩未纳入 M3-10、留待 M4 |
| 异步加载：解码不可中断，取消只能丢结果 | 中 | 高 | tinygltf 没有检查点，杀线程会泄漏其分配并与 CRT/日志竞争；取消延迟上界 = 该任务剩余解码时间，已在 §5.18 与快照如实登记；`--no-async-load` 是退路 |
| 分块上传的两个预算正交，任一个单独调都不能压住 spike | 中高 | 中 | 默认 GPU mip 下过滤已不在 CPU（窗口 11 帧、max 8.58–9.64 ms），两个预算主要约束 level 0 拷贝与几何；`--no-gpu-mip` 时字节预算仍约束不了 CPU 过滤（过滤不产生 GPU 字节），时间片仍必需。实测默认 8 MiB/4 ms，`--load-slice` 与 `--load-budget` 同时可配并都有极端值用例；比预算大的一整级只在当帧尚未提交任何东西时准入 |
| 单槽 latest-wins：被取代的槽已提交字节白花，且没有优先级/可见性排序 | 中 | 中 | 队列无上限但渲染侧只保留一个待上传槽，取代时旧纹理进延迟销毁队列、其余立即释放，日志 `Pending slot superseded`；按路径键控的注册表与跨模型图像视图共享已由 M1-08 落地（§5.27），流式 LOD 与跨模型几何共享仍留 M4 |
| 注册表键含文件字节数与 mtime：资产被编辑器重新保存一次就必然未命中，且没有运行期文件监听与显式失效 API | 中高 | 高 | 这是「正确性优先于命中率」的有意取舍（不做内容哈希，避免大资产读盘）；`--no-asset-registry` 或重启是唯一的手动绕过手段；失效策略与文件监听登记为 M4 遗留（§6.3、§12 遗留项）。命中收益的度量口径写进 §10.13，回归门同时跑命中臂与绕过臂，不会因缓存而掩盖解码/上传路径的回归 |
| 注册表条目与 GPU 句柄同生同灭：命中路径替换显示场景的每一个句柄，若将来把淘汰挪出换入点就会读到在飞句柄 | 高 | 低 | 淘汰只可能发生在 `retireAfterSwap()`，那里「所有帧 fence 刚过」的 M3-04 不变式成立；这条由 `MR_ASSERT`/`MR_ASSERT_MSG` 写死（`renderer.cpp:4251/4280`）而不是注释，命中路径也照常 `waitForAllFences()`（实测 0.04–1.36 ms，登记在 §12 第 35 条 ①），全程不调用 `SDL_WaitForGPUIdle`；Debug `--gpu-debug` 的 200 帧三换入与 capacity 2 的六换入套件 0 验证错误、账本 `0 live` |
| `Resident GPU memory:` 不再等于设备总量（注册表多留的缓存在另一行） | 中 | 高 | 口径刻意保持不变，M3-10 的 1.5 GiB 预算门继续读这一行；缓存字节走独立的 `Asset registry: N entry(s), X MiB retained beyond the displayed scene` 行，两行相加才是总量（写进 §10.13、README 已知限制与 build-and-toolchain 的 FAQ） |
| 2048² 的 level 0 拷贝仍是 16 MiB 原子块（≈9–15 ms） | 中 | 中 | 默认 GPU mip 下它是上传窗口 11 帧里的重帧来源，实测上传帧 max 8.58–9.64 ms；保持原子是因为切开只会让单帧字节突破预算而不省时间，进一步打碎需要跨帧部分拷贝语义，登记为遗留 |
| SDL 3.4.14 的默认 scissor 在退化 mip 上为空（`texture.height >> mip_level == 0`），`SDL_BlitGPUTexture` 静默丢写 | 高 | 已发生（探针复现） | M3-05 起 mip 写出不再用 blit，改为自带 viewport/scissor 的拷贝 pass；`--mip-probe` 的 1×1024、1024×1、257×129 用例专门覆盖退化维；升级 SDL 后必须先重跑探针再看截图。Vulkan 后端有同样的原始移位，该 workaround 同时适用 |
| GPU mip 的 scratch/命令缓冲跨帧生命周期（scratch 必须活到生成 fence 过期，图片纹理必须等 level 0 与生成都完成才可采样或销毁） | 高 | 低 | scratch 挂在 `PendingUpload.retained` 上随同一 fence 释放，失败回退先等 level 0 拷贝；Debug `--gpu-debug` 的 `scratch-churn`（4 次 `load_stress` 替换 + 3 个小场景，16800 帧）0 验证错误、等待销毁组恒为 0、无 `GPU mip generation failed` |
| 替换路径的资源销毁次序（在飞帧仍可能引用旧句柄） | 高 | 低 | 纹理按在飞 fence 计数进 `RetiredTargets`，buffer 在 `waitForAllFences` 之后 reset，替换从不调用 `SDL_WaitForGPUIdle`；Debug `--gpu-debug` 连续替换的等待销毁组实测恒为 0 |
| storage buffer 按变体紧凑编号，切管线族时漏重绑会读到上一变体的缓冲 | 中高 | 低 | `bindVariantStorage` 集中三种绑定组合 + `kNoVariantBound` 哨兵；每变体 `num_storage_buffers` 由声明决定；`--gpu-debug` 与 `morph_showcase.glb`/`skinning_showcase.glb` 混合场景覆盖四种组合 |
| KTX2 首次转码含 libktx/BasisU 进程级初始化，Release 25.1–37.0 ms、Debug 107–131 ms | 中 | 已测 | 转码放在 worker（§5.20），只有首帧同步路径与 `--no-async-load` 会阻塞主线程；同进程第二次降到 0.91 ms（Debug 2.0–3.4 ms）；生产资产可预转码或接受首屏一次成本 |
| 压缩纹理只面向 BC7：原生 BC7 在 `--no-ktx2` 下无法解码，缺级原生 BC7 也无法重过滤；BC1/BC3/BC5/ASTC/ETC2 原生格式不支持 | 中 | 中 | 明确报出格式名；`--no-ktx2` 只对可转码 BasisU 生效；资产规范要求同时保留核心 PNG/JPEG 源作为回退。BC5 法线 Z 重建、运行期格式选择登记为后续优化 |
| 同一 KTX2 同时用于 sRGB 与线性槽时各上传一份块（SDL 3.4 无 texture view API），驻留字节按双份计 | 低 | 中 | 8 bpp 双份仍为 RGBA8 单份的一半；`sceneBytes_` 如实计两份；规范建议避免跨用途复用同图 |
| KTX2 只接受 2D、单层、非立方图、非数组容器；无压缩纹理的 GPU mip 生成、流式与运行期编码 | 中 | 高 | 导入时明确报错；完整链必须由导出器生成，缺级退回 RGBA8 + 生成链；立方图/数组/流式留待后续里程碑 |
| Draco 解码在 worker 内一次完成，复杂资产的解码延迟与内存峰值不可中断 | 中 | 中 | 解码只对选中场景实际遍历到的 primitive 执行、共享 mesh 只解一次；`.drc` 位流有 256 MiB 资产上限、点/面数与索引范围校验；解码失败整份加载失败并保留旧场景；`--no-draco` 与未压缩孪生是退路。300 万点级别的生产资产尚未压测，单次解码延迟登记为已知成本 |
| Draco 的属性重排与有损量化 | 中 | 中 | 本项目夹具用无损编码并只承诺「三角形集合 + 属性值」等价，不承诺索引流逐元素相同；生产导出器的量化位宽由资产方决定，量化误差不由渲染器补偿。索引重排意味着外部工具不能假设解码后索引与原始索引一致 |
| Draco 子集：只支持三角形网格、带 indices、无 morph targets；point cloud/线框/条带、Draco 与量化 accessor 的组合与 meshopt 未实现 | 中 | 高 | 导入时明确报错并带 `mesh[i] primitive[j]`；`extensionsRequired` 语义保留；量化几何本身自 M5-05 起支持（§5.40），但与 Draco 组合时映射属性必须是 FLOAT 非归一化，否则整份失败——有损压缩与量化位宽叠加会让误差来源不可分离 |
| Windows 非 ASCII 路径/打包资产根目录 | 中 | 中 | 使用 SDL IO 读取入口文件 + 自定义 tinygltf 文件回调；统一资产根；Linux 大小写敏感测试 |
| 无 GPU 的低配/远程环境 | 低 | 中 | 设备创建失败给出诊断；暂不承诺软件光栅/WARP 路径 |

## 12. M0/M1/M2/M3 验证结果与遗留问题

已验证（2026-10-24 起，最新 2026-10-27）：

1. `slangc` 的 target/profile/entry/include/depfile 参数与 CMake 集成可稳定生成 37 个着色器入口的 DXIL + SPIR-V（共 74 份产物，M3-03 后含四个顶点变体族、M3-05 起含 `mip_filter` compute 与 `mip_copy` vert/frag、M3-08 起含三张 bloom 与一张 FXAA 全屏入口、M3-09 起含第二份 compute `cull`）；DXIL 在开发者模式下被 D3D12 加载。SPIR-V 仅有编译校验。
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
23. 节点动画（M3-01）：新增 `animation_showcase.glb`（1090 顶点 / 5682 索引 / 7 primitive / 6 材质 / 2 灯；`showcase` 6 s / 5 通道、`idle` 3 s / 3 通道）与 `animation_sampling.glb`（STEP/LINEAR/CUBICSPLINE、层级、最短路径、matrix 节点与异常通道）。导入、采样、父先于子世界矩阵、首尾钳制、循环/非循环时间推进进入 `mr_gltf`/`mr_render`，受控夹具逐值核对 `t=0.5` 的平移 `(3,3,3)`、STEP 左键 0、Cubic Hermite x=2.5、缩放 1.75、四元数 `w=0.766044, y=-0.642788` 与子世界位置 `(3,4,3)`。`animation_showcase` 两个 clip 在 t=0 与 `--no-animation` 逐字节一致，两个动画包围盒都被静态地面/立柱支配为 `[-6,0,-6]..[6,3.04,6]`；t=0.75/1.5 相对 t=0 分别差 84,834/96,695 px，t=6 整周期与静态一致，loop 下 t=7 等于 t=1、非循环 t=6 等于 t=7。CLI 的名称/索引选择、缺失 clip/冲突/速度越界退出码、`--screenshot` 自动暂停与 Space/Left/Right/R/L 按键均验证。六份 720p Release 基线逐字节一致；Debug `--gpu-debug` 120 帧、resize/最小化/全屏脚本（9 次尺寸变化、动画推进到 4.29 s）均 0 验证错误。1080p 4× 静态/暂停/播放三组墙钟 2.02–2.46 ms、GPU 中位数 0.25–1.17 ms，差异在噪声内；M2-10 预算仍为 4.0 ms。对比图 `docs/images/m3-01-animation.png`。
24. GPU 蒙皮（M3-02）：新增 `skinning_showcase.glb`（899 顶点 / 4458 索引 / 5 primitive / 5 材质 / 2 skin / 8 调色板矩阵 / 6 通道 / 1 clip 3 s）与 `skinning_sampling.glb`（3 skin / 5 primitive / 15 顶点）。导入器支持 `skin`/`joints`/`inverseBindMatrices`、JOINTS_0/WEIGHTS_0 的四类数值格式与 4 影响裁剪，非法 joint、全零权重、越界 skin、场景外关节、缺 IBM/属性均按设计回退并 warning；`testSkinning` 逐值核对 IBM、调色板、LBS 顶点/法线、逐关节包围盒与回退。`scene_skin.slang`/`shadow_skin.slang` 通过 `MR_SKINNING` 复用基础着色器，新增 6 条蒙皮场景管线与 1 条蒙皮阴影管线；调色板走 vertex `t0, space0` 的 storage buffer（2 帧在飞），实例载荷扩展为 144 B 并新增 `skinOffset`。展示资产在 t=0 与 `--no-animation`、`--no-skinning` t=0 逐字节一致，t=1.5 相对 t=0 差 14,839 px（1.61%，最大 197），`--no-skinning` t=1.5 与蒙皮 t=1.5 差 14,398 px（1.56%，最大 197），两根柱向外弯曲且阴影/标记正确。六份 720p Release 基线逐字节一致；重复截图一致，组合开关（`--no-instancing --no-oit --no-shadows --msaa 1`）正常。Debug `--gpu-debug` 120 帧、resize/最小化/全屏脚本 9 次尺寸变化均 0 验证错误、退出码 0；Debug/Release CTest 3/3。1080p 4× 蒙皮/关闭的墙钟中位数 2.65/2.47 ms、GPU 提交跨度中位数 1.15/1.11 ms，均低于 4.0 ms 预算。对比图 `docs/images/m3-02-skinning.png`。
25. 变形目标（M3-03）：新增 `morph_showcase.glb`（2410 顶点 / 12810 索引 / 9 primitive / 8 材质 / 2 灯 / 1 skin / 6 个 morph 几何块 / 15 目标 / 212,224 B 增量 / `showcase` clip 3 s 8 通道）与 `morph_sampling.glb`（三档属性布局、截断、坏 accessor、绝对目标、未知属性、非有限值、法线/切线单独缺失、mesh 多 primitive 拆分与静态对照）。导入器实现相对增量打包（`stride = layout+1` 个 float4）、权重切片（`nodeMorphWeights`/`morphWeightDefaults`，被丢目标保留槽位）、16 目标与 32 MiB 上限、`weights` 动画通道采样与 CPU 参考 `applyMorph{Position,Normal,Tangent}`/保守包围盒，`testMorph`+`testMorphShowcase` 逐值核对；权重策略为先钳 `[0,1]` 再仅在总和 >1 时整片归一化。GPU 侧四个顶点变体（`scene`/`scene_morph`/`scene_skin`/`scene_skin_morph` 与 `shadow` 同族）由 `selectVertexVariants()` 惰性创建，`morphDeltas` 常驻 + `morphState` 每帧上传（2 帧在飞），实例载荷新增 `morphOffset`，morph 变体只追加一个 `TEXCOORD13`（UINT2）与 `SV_VertexID`，先 morph 后 skin。像素验收：t=0 ≡ `--no-morph` ≡ `--no-animation`，`--no-morph --no-skinning --no-animation` ≡ `--no-morph`；t=1.5 相对 t=0 变 6,602 px（0.72%，最大 178），t=2.25 变 21,523 px（2.34%，最大 182），`--no-morph` 对照仅 1,439 px（关节旋转），morph 净贡献 21,329 px 且局限在变形网格区域（x∈[522,804]、y∈[368,533]）；六份 720p Release 基线与 23 个既有 DXIL 逐字节一致，仅 4 个既有 SPIR-V（`scene`/`scene_skin`/`shadow`/`shadow_skin` 的 vert）差在调试名/装饰顺序与一处提前的 `OpLoad`。管线对照静态 6+1、蒙皮 12+2、含 morph 18+3、`--no-morph` 退回 12+2。Debug `--gpu-debug` 120 帧与 resize/最大化/最小化/F11/Space/Right 脚本（9 次尺寸变化）0 验证错误、退出码 0；Debug/Release CTest 3/3。1080p 4× 的 `--no-morph`/单目标/多目标三档墙钟 2.03–2.48 ms、GPU 提交跨度中位数 1.11–1.48 ms，差值在会话漂移内（§10.4）。对比图 `docs/images/m3-03-morph.png`。
26. 异步加载与运行期替换（M3-04）：新增 `src/asset/loader.{h,cpp}`（`AssetLoader`，单条懒启动 worker、六态状态机、`request/cancel/poll/pending/stop`）与第 4 个测试目标 `mr_loader`（10 项，含「异步结果与同步 `loadGltf` 逐字段等值」「异常转失败」「解码中取消丢弃」「并发入队不丢」「stop 语义」）。`gpu::Device` 新增分块、非阻塞上传 API（`createBuffer`/`uploadBufferRange`/`createTextureWithMipLevels`/`uploadTextureMipLevels(firstMip,count)`/`uploadComplete`/`releaseUpload`）。渲染器单槽五相位 `Vertices → Indices → MorphDeltas → Images → Done`，`--load-budget`（字节）+ 新增 `--load-slice`（CPU 时间片）双预算、latest-wins 取代、一帧内换入、CPU 副本 swap-with-empty 释放、天空-only 空场景帧、`--no-async-load`/`--load-during <frame=path>`/F3。新夹具 `load_stress.glb`（9.13 MB，205,380 顶点 / 1,181,958 索引 / 93 个 mip 级 / 145.98 MiB / 97 作业）。量化：解码 250–450 ms 期间 231–270 FPS 持续出帧，上传窗口 121–147 帧，最重单帧 16.00 MiB / ≤29.5 ms（对照去预算后 87.31 MiB / 318–359 ms），swap 17.92–22.53 ms 且其中 frame fences 恒为 0，换入后 280 帧 CPU 中位 0.99 ms、GPU 跨度均值 0.58 ms、墙钟 1.60 ms（623 FPS）（§10.5）。像素：23 个用例的异步与 `--no-async-load` 截图**逐字节一致**，六份冻结 720p 基线与 M3-01/02/03 夹具不变，23 个既有 DXIL 不变（零着色器改动）。修复：`beginPendingUpload` 在创建 buffer 时按尺寸计一次、逐块拷贝又按字节计一次，使异步比同步多报整整一份几何（23.31 MiB）；改为只统计提交的拷贝后八个资产报数完全相同、6 次替换后不漂移。本项对冻结设计有两处实测修订并已登记：mip 的 1..N 级过滤按 32 行带切开（level 0 拷贝仍原子，分带逐位精确因为每输出纹素只读同级 4 纹素），延迟销毁只接纹理不接 buffer。Debug/Release CTest 4/4；Debug `--gpu-debug` 六套替换/突发/极端预算/错误传播脚本 0 验证错误、退出码符合预期（首场景坏资产 1、运行期坏资产 0 且旧场景保留），3000 帧窗口脚本 0 错误、60.0–60.1 FPS。
27. GPU mip 生成（M3-05）：新增 `src/render/mip.{h,cpp}`（`MipGenerator`：1 条 `mip_filter` compute + 2 条 `mip_copy` 渲染管线 + 每作业一张 scratch）、`shaders/mip_filter.slang` 与 `shaders/mip_copy.slang`、`gpu::PendingUpload.retained` 与 `Device::downloadTextureLevel`（仅探针），图片纹理 usage 改为 `SAMPLER | COLOR_TARGET`。默认 GPU mip，`--no-gpu-mip` 回到 M3-04 CPU 链，`--mip-probe` 六用例逐级对照。实施期发现 SDL 3.4.14 的 `SDL_BlitGPUTexture` 在目标 mip 某一维为 1 时静默不写（默认 scissor 用原始移位 `1 >> level` 归零，D3D12/Vulkan 后端同病）；改为自带 viewport/scissor 的拷贝 pass（全屏三角形 + `Texture2D.Load`），探针 1×1024、1024×1、257×129 全部通过。质量：六用例 max 2/mean 0.0065、max 1/mean 0.0000、max 1/0.0764、max 1/0.0585、max 0/0.0000、max 0/0.0000，重复生成逐字节一致。像素：23 个用例 ×（GPU 异步 | GPU 同步 | CPU 回退）= 69 张截图，异步与 `--no-async-load` **23/23 逐字节一致**；GPU vs CPU 16 个用例完全一致，其余 max 1–60、mean ≤0.0109、差异 158–3589 px（`load_stress` 28149 px 但 max 2）。六份 720p 基线以 GPU mip 重新冻结（`out/m3-05-baseline`）：lights/probe 与 M3-04 逐字节一致，pbr 差 527 px max 50、transp 差 1138/1137 px max 1。性能：`load_stress` 上传窗口 121–147 → **11 帧**、上传帧 max 29.5 → **9.64 ms**，8 视图 85 级 30.67 MiB 生成 / 92.00 MiB 暂存 / 8 作业，`uploadedBytes` 仍 145.98 MiB；`--no-gpu-mip` 对照 96–105 帧、去预算后单帧 253–256 ms；1080p 4× 墙钟 2.58–2.71 ms（368–387 FPS）与 M2-10 的 2.72 ms 持平。着色器 25→28 入口 / 50→56 产物，21 个既有入口的 DXIL 逐字节不变，4 个既有 SPIR-V 仍是 M3-03 登记的差异；快照 `out/shader-baseline-m3-05`。Debug `--gpu-debug` 八套件（含 `scratch-churn` 4 次 `load_stress` 替换）0 验证错误、等待销毁组恒为 0；Debug/Release CTest 4/4。数字见 §10.6 与清单 M3-05 快照。
28. KTX2/BasisU 与压缩纹理（M3-06）：新增 `src/asset/ktx2.{h,cpp}`（libktx 4.4.2，内存创建 `ktxTexture2`，BasisU→BC7、原生 BC7、原生 RGBA8，其余格式报错）、`tools/ktx2_encode.cpp`（`mr_ktx2_encode` 离线编码器）与 `tools/generate_ktx2_assets.py`；`ImageData` 增加 `format`/`mips`/`valid()`/`byteSize()`，BC7 整链直传、`TextureMipData::byteSize` 支持压缩块，异步路径逐级作业并按压缩字节记账。`KHR_texture_basisu` 进入支持列表，扩展 `source` 优先、核心 `texture.source` 回退并 warning；`--no-ktx2` 强制可转码 KTX2 走 RGBA32 level 0 + 生成链，原生 BC7 与缺级原生 BC7 明确报错。夹具 `ktx2_showcase.glb`（6,129 顶点 / 6 primitive / 6 材质 / 10 图 = 5 KTX2 + 5 PNG / 5 纹理；64² UASTC 5,840 B×2、32² ETC1S 808/639 B、16² RGBA8 1,712 B）与只差 twin 源的 `ktx2_showcase_png.glb`；`tests/fixtures/ktx2_*` 覆盖 UASTC/ETC1S/RGBA8/缺级/坏 magic/不支持格式。像素：KTX2 ≡ PNG 孪生、异步 ≡ `--no-async-load` **逐字节一致**；KTX2 vs `--no-ktx2` max 51 / mean 0.0056 / 5,191 px（0.563%），1,380 通道 >2、28 >8。回归：六份 720p 基线与 56/56 着色器产物不变，28 入口/56 产物，Debug/Release CTest 4/4；Debug `--gpu-debug` 九套件 0 验证错误、等待销毁组恒为 0。上传：KTX2 30 作业 / 0.71 MiB / 6 帧窗口（0.70 MiB 最重帧），`--no-ktx2` 12 作业 / 0.75 MiB / 4 帧（0.73 MiB），swap 1.71–2.67 vs 2.44 ms；首次转码 Release 25.1–37.0 ms、Debug 107–131 ms，同进程第二次 0.91 ms（Debug 2.0–3.4 ms）。性能（1080p 4× 交替 3 轮）：KTX2 2.68–2.76 ms vs `--no-ktx2` 2.63–2.83 ms，区间重叠；同会话 `benchmark_showcase` 2.61–2.77 ms，与 M3-05 持平（§10.7）。对比图 `docs/images/m3-06-ktx2.png`。顺带修复 `src/asset/gltf.cpp` 一处错误信息重复句号。
29. Draco 几何压缩（M3-07）：新增 `src/asset/draco.{h,cpp}`（`draco::Decoder::DecodeMeshFromBuffer`、按 uniqueId 取属性、`ConvertValue` 写 accessor componentType、索引统一 uint32）与 `tools/draco_encode.cpp`（`mr_draco_encode`，无损量化位宽 0 的离线编码器）、`tools/generate_draco_assets.py`；导入器新增 `prepareDracoPrimitive` 惰性解码、合成 buffer/bufferView/accessor 注入、prepared 表与 `Scene::dracoPrimitives`、`--no-draco`、`LoadOptions.draco`。夹具 `draco_showcase.glb`（612,100 B / 18,749 顶点 / 110,634 索引 / 4 primitive / 3 材质，3 个 Draco primitive）与同数据 `draco_showcase_raw.glb`（824,408 B），`tests/fixtures/draco_{triangle,corrupt,bad_buffer_view,missing_attribute,non_triangle,morph}.glb`。`testDraco` 以「每三角形角点规范化后排序」的多重集比较几何，覆盖无损位置/法线/UV、bounds、共享 mesh 只解一次、required 语义与 `--no-draco`；畸形夹具走 `expectFailure`。像素：Draco ≡ raw 孪生、异步 ≡ `--no-async-load` **逐字节一致**；`--no-draco` 退出码 1 且错误可执行；六份 720p 基线与 56/56 着色器产物不变（零着色器改动）。成本：595.24 KiB → 801.99 KiB，Release 解码 13.52 ms、导入 31.34 ms（raw 9.30 ms），GPU 上传 2.14 MiB，swap 2.16 ms；Debug 解码 346–583 ms。性能（1080p 4×）：`benchmark_showcase` 1.95–1.99 ms / 503–513 FPS（本会话比 M3-05/06 的 2.58–2.77 ms 快，属跨会话漂移）；Draco 1.94 ms vs raw 2.02 ms，区间重叠（§10.8）。`out/m3-07-stability.sh` Debug `--gpu-debug` 八套件 0 验证错误、等待销毁组恒为 0，坏位流/越界 bufferView/缺属性/非三角形/morph 与缺文件均保留旧场景并报错；窗口 resize/最小化/全屏脚本退出码 0、0 验证错误；Debug/Release CTest 4/4。对比图 `docs/images/m3-07-draco.png`。

30. 后处理（M3-08）：`renderContent` 之后接入 6 级半分辨率 `RGBA16F` bloom 金字塔（`bloom_prefilter` 4 tap box + 软膝二次 ramp，阈值作用于曝光后的显示参考值；5 次 13-tap `bloom_downsample`；5 次 9-tap tent `bloom_upsample` 以 `ONE/ONE` 原地累加回上一级），合成折进 tonemap（`ACES((hdr + intensity · bloom) · exposure)`，`TonemapPSUniforms` 16→32 B、新增 `t3/s3`），tonemap 之后可选一档自写 FXAA（sRGB 编码亮度、边缘阈值 1/6 与 1/12、方向缩减 `max(corners/32, 1/128)`、跨度上限 8、4-tap 平均按亮度回退 2-tap），仅 FXAA 开启时分配 `R8G8B8A8_UNORM` LDR 离屏目标以保证屏幕与截图同链。OIT resolve 从 tonemap 内联抽成 `shaders/include/oit_resolve.slang` 纯函数，由 tonemap 与 prefilter 共用，M2-06 的代数性质与像素结果不变。新增 `src/render/post.h`（`kBloomLevelCount`/`kBloomKneeScale`/FXAA 三阈值 + `bloom::levelSize/kneeFor/contribution`、`fxaa::luma/direction/belowThreshold`）作为 `mr_render` 钉住的 CPU 参考。CLI：`--no-bloom`、`--no-fxaa`（默认都开）、`--bloom-threshold 1.0`（0–100）、`--bloom-intensity 0.10`（0–10），`[`/`]` 运行期调曝光 ÷/×1.1，启动日志一行 `Post: bloom … | FXAA … | exposure …`；`--shadow-map-debug` 绕过整条后处理。像素：`--no-bloom --no-fxaa` 与六份冻结 720p 基线及 23 用例矩阵的 M3-07 状态**逐字节一致**（23/23 + 6/6），后处理开启时 23 用例异步与 `--no-async-load` 逐字节一致、4 例重复截图逐字节一致；隔离量化 bloom pbr max 107 / mean 0.4045 / 27.59% px、lights 218 / 0.4156 / 31.55%、matext 11 / 0.0786 / 17.30%（仅 7 通道 >8）、transp 22 / 0.0884 / 19.49%（仅 26 通道 >8），FXAA pbr max 143 / 3.16% px 但 30,668 通道 >8（边缘）、lights 0.51%、matext 1.21%、transp 3.12%；画质对照 msaa4-post vs msaa1-post max 101 / mean 0.0400 / 1.02%、msaa1 仅 FXAA vs 全关 3.14%。着色器 28→36 入口 / 56→72 产物，既有 56 份只有 `tonemap.frag` 的 DXIL（`8fd0af39…`→`bec61257…`）与 SPIR-V（`90b4566d…`→`341be974…`）变化，其余 54/56 逐字节一致，快照 `out/m3-08-shader-md5.txt`。性能（1080p 4× 同会话四路 ×3 次，480 帧）：GPU 提交跨度中位数关 0.67–1.34、仅 bloom 1.12–1.43、仅 FXAA 0.87–1.41、全开 1.63–1.74 ms，墙钟均值 2.66–3.23 ms，12 次全部 ≤4.0 ms 预算；draws 12/23/13/24 与 +11/+1/+12 的 pass 数精确对应。显存每帧槽 720p 2.34（金字塔）+ 3.52（LDR）= 5.87 MiB、1080p 5.27 + 7.91 = 13.18 MiB，2 帧在飞翻倍。Debug `--gpu-debug` 七套件 + 7 次替换 + 窗口脚本（3000 帧、10 次目标重建）0 验证错误、等待销毁组恒为 0；Debug/Release CTest 4/4；Release exe 5,218,304 B。修复：bloom 占位图最初用 `createTextureWithPixels` 上传 1×1 `RGBA16F`，而 `gpu::mipByteSize` 对该格式回退按 4 B/px 计算，导致 `E_INVALIDARG`（"Failed to close command list!! 0x80070057"）——改为 `createTexture` 不上传，与 OIT 占位同套路（`bloomEnabled = 0` 时内容永不读取）。数字见 §10.9。

31. 多级 LOD 与剔除（M3-09）：glTF 侧按厂商扩展 **`MSFT_lod` 的 node 级用法**导入 LOD 链（`extensions.MSFT_lod.ids` 给后续级别、`extras.MSFT_screencoverage` 给逐级覆盖率**下界**、键名大小写不敏感、缺 `extras` 用默认阶梯 `{0.5, 0.2, 0.01, 0.0}`），`MSFT_lod` 进 `supportedRequiredExtension` 白名单，材质级 LOD 只 warning 一次；链解析插在场景遍历之后、`finalizeSkinning` 之前（`loadLodChains`，`gltf.cpp:4198`），合格后把成员改挂链根、置 `inScene`、追加到 `nodeOrder` 末尾，图元打 `lod`/`lodLevel` 标签，**任一合格条件不符整链作废并 warning 而资产仍算加载成功**（`lod_invalid.gltf` 的 11 条链里 10 条各因一种原因作废，含 skin 与 morph 两类禁制；`lod_invalid.glb` 报 8 条 + 一条 6 级链裁到 4 级）。选级是纯函数 `lod::selectLevel`（`lod.h:76`）配 `coverage = radius / (distance · tan(fovY/2))`，链球由级别 0 的世界 AABB 每帧求并（`Renderer::updateLodChoices`，`renderer.cpp:1021`），无匹配返回 −1 即整链不绘制，**不做时间迟滞**。新增 `shaders/cull.slang`（`CSMain`，64×1×1，一 primitive 一线程）把视锥/覆盖率/阴影候选复制成 compute 评估，`--cull-probe` 在 20 个确定性位姿上三方对照 GPU、CPU 参考与视图实际排队的绘制列表，逐 primitive 打包字精确相等；为此 `Device::createComputePipeline` 增 `numReadwriteStorageBuffers` 形参、新增阻塞的 `Device::downloadBufferRange`。`--lod-debug` 复用 `overlay_line` 画选中级别的世界 AABB（512 框上限、384 KiB/槽、**本项目第一份每帧重写的顶点缓冲**）。CLI：`--no-lod`、`--lod-max-level 0–3`（越界即报错退出）、`--cull-probe`、`--lod-debug`；FPS/Benchmark 行只在有链时追加 `lod a/b/c/d`、`lod culled`、`tris X of Y`。判定：`lod_showcase.glb --no-lod` 与剥掉扩展的 LOD0 孪生**逐字节一致**（3,686,538 B）、M3-08 的 23 用例矩阵 **23/23 逐字节一致**、16 用例 × 三臂 48 份截图全部退出码 0、异步与 `--no-async-load` **16/16 一致**、16 份冻结基线一致、4 例重复截图一致、探针 8 臂 × 20 位姿 0 分歧、不变式（各级绘制 + LOD 丢弃 + 视锥剔除 == 打标图元数）在 18 份日志上成立、78 份着色器产物相对 `out/m3-08-shader-md5.txt` **0 项变化**（仅多 `cull.compute` 两份）、CTest Debug/Release 4/4、Debug `--gpu-debug` 16 用例 0 验证错误且 11/11 次换入的等待销毁组恒为 0。量化：默认机位 `lod 3/2/4/0`、8,642 of 27,650 三角形（−68.7 %），`--no-lod` → LOD on 交出 draws 27→24 / shadow draws 12→9 / batches 13→10，但 1080p 4× 的 GPU 中位数三臂 1.29–1.52 ms 互相覆盖（夹具不是三角形瓶颈，省下的不是毫秒）；各档相对全 LOD0 的像素差 max 146–234 / mean 0.32–19.31 / 1.8–36.2 %。附带修掉一处被 LOD 暴露的旧缺陷：透明批次整帧为空时 tonemap/bloom 仍会合成上一机位留下的 OIT 累加图，现由 `Renderer::oitComposited(frame)` 按「本帧真的跑过 `renderOitPass`」把关，`resolveOitAccum(0,0,bg) == bg` 使这道门对既有矩阵逐字节中性；`renderShadowPass` 里同形状的「为空就跳过」需要整链投射者同时被丢才可达，登记不改。**与冻结清单的偏离**（逐条，均在 §5.23 按实现记录）：① 常量名 `asset::kLodMaxLevels`（清单写 `kMaxLodLevels`），`lod.h` 以 `lod::kMaxLevels` 别名复用；② `LodLevel` 是 `{coverage, primitives, triangles}`、`LodChain` 是 `{root, levels}`——清单里的 `firstPrimitive`/`primitiveCount`/`level0Triangles` 被「按标签过滤 + `trianglesDrawn`/`trianglesAtLod0` 计数器」取代；③ 裁级时阈值数组同步截断、统计按裁后级数计（清单说保留声明级数）；④ 探针网格的最近档用 zoom 0.40 而非 0.25——0.25 档实测所有链都选 LOD0（`lod 9/0/0/0`、`tris 20738 of 20738`），网格覆盖不到任何级别转换，0.25 仍留在像素矩阵里作记录；⑤ 探针极端位姿实测是 (33, 89, 0.1)、(200, −89, 10)、(−45, 0, 0.1)、(135, 45, 10)，不是清单写的 +60/−80/盒内/背面；⑥ 探针 8 个臂而非 4 个，且不打印「容差内样本数」——逐 primitive 打包字按精确定义比较，计数项才用 ±0.5 % 相对容差；⑦ uniform 传 **12 个平面**（相机 0–5 + 光 6–11）而非 6 个、240 B 尾补 `pad[3]`，8 个头字里用 6 个计数器；⑧ `CullPrimitive::flags` 只用位 0；⑨ `--lod-max-level` 越界从「钳制」改成报错退出；⑩ overlay 每槽是 **384 KiB** 而非清单算的 786 KiB（512 × 24 × 32 B 的算术笔误），且超 512 框静默截断、没有「只 warning 一次」；⑪ 统计字段是 `lodChoiceLevels_`/`lastLodPrimitives(level)`（图元数而非实例数），追加文本与清单示例串不同；⑫ 夹具另加手写 `lod_invalid.gltf`、`lod_chain.gltf`、`lod_levels.gltf` 三份给单测与 `--lod-max-level` 用；⑬ 像素矩阵是 9 档 zoom + 3 档 max-level + `--no-lod` + 动画 + debug + 孪生 + 畸形，比清单的「0.5/1/2/4/8 各一档」宽；⑭ 4:3 视口的分布差异（`lod 2/2/4/0`、6338）作为记录项登记，16:9 的分辨率不变性才是断言；⑮ 每拍探针先 `camera().frame()` 复位再 `setOrbitView` 并 `seekAnimation(0)`，否则缩放累积、位姿不可复现。数字见 §10.10。

32. 大场景基准与长稳（M3-10）：新增 `tools/generate_scale_assets.py`（固定 seed、复用 `GltfBuilder`/`box`/`ground_rect`/`add_lod_chain`，一次产出 `scale_block.glb` 1,202,284 B、`scale_block_lod0.glb` 1,150,532 B、`scale_block_small.glb` 868,164 B、`scale_block_small_lod0.glb` 854,576 B）、`Renderer::logSceneSummary`（`renderer.cpp:674`）与 `Renderer::logResidentMemory`（`:809`，12 类只读汇总）、`render::benchmarkPoses(N)`（`camera.cpp:125`）与 `--benchmark-poses N`、`--heartbeat N`，`--frames` 上限放宽到 10,000,000（`main.cpp:201`，其余整数选项仍 100,000）。主档 4,208 节点 / 4,203 图元 / 542 链 / 1,626 打标图元 / 820,966 LOD0 三角形 / 6,142 实例（含阴影）/ 13 材质 / 6 图 / 5.86 MiB 上传。`out/m3-10-verify.sh` 的 23 用例 + 六份历史基线 + 8 份规模基线 + 异步/同步 + 孪生门（3,686,538 B 逐字节）+ 512 框截断（542→512、30 丢弃）+ 78/78 着色器全部通过；`out/m3-10-regress.sh` 的 70 键 × 31 条件本轮全部在 ±10 %（带 1.0/2.0 ms 地板）内、计数器精确（主档 GPU 中位 3.10 ms、最差位姿 7.27、墙钟 5.90、低配 1.49、常驻 524.31 MiB、首次就绪 141.31 ms、街面剔除 58.50 %、三角下降 64.10 %）；`out/m3-10-soak.sh` 按 165,990 帧目标实跑 165,000 帧 / 634.10 s / 33 次心跳，每次 `retired groups 0`、常驻 254.79 MiB 恒定、RSS 漂移 −2.56 %、0 验证错误，Debug 两臂（512 框 `--lod-debug`、三次换入）0 错误且每次换入 0 个等待销毁组，CTest 4/4。**与冻结设计的偏离**：① 规模资产改为自产以保许可与可复现，第三方场景只交付 `assets/models/external/` + `MODEL=`/`POSES=`/`SIZE=` 的接入协议；② 磁盘 1.15 MiB 远低于 25 MiB 目标，≥800k LOD0 三角形由 90 棵树冠（450k）+ 400 只货箱（206k）承担，12 栋建筑各 3,076、合计不到 9 %；③ 帧位姿的自动取景把整块街区纳入视野（`culled 0`），≥40 % 剔除判据改由 `--benchmark-poses` 的街面位姿落实（58.5–68.4 %）；④ verify 的 8 位姿 sweep 是 720p 4× / 80 帧（10 样本、warmup 2），主门禁是 1080p 4× / 480 帧 × 3 轮（60 帧/位姿、48 样本），两者不可直接比较；⑤ 13 臂是单样本，GPU/墙钟只作记录，计数器与账本才是精确判据；⑥ 首次就绪拆成 decode/upload/swap 三段，门禁只保留 3.0 s 上限；⑦ `--heartbeat` 数所有呈现帧（含加载期 sky-only），与只数就绪帧的 `--frames` 口径不同；⑧ 货箱码成 160 堆 × 2–3 层（货场 481 m² 放不下 400 只平铺），每只仍是独立链；⑨ 孪生比主档少 1,084 个图元＝542×2 个深层级节点，剥掉扩展后不可达；⑩ 规模场景只有一张方向光 shadow map（无 CSM），阴影结论只适用于 60 m 街区；⑪ morph 量化压缩与按路径键控的资产注册表仍未实现——原计划的「M3-10 大场景基准或 M4」在本项明确排除，留 M4；⑫ 长稳证据分散在 `out/m3-10-soak/` 的 `soak.log`/`rss.txt`/`dbg-scale.log`/`dbg-swap.log`/`ctest-*.log`，汇总在 `out/m3-10-soak-result.log`（`out/m3-10-soak-run.log` 被一次被取代的写入者污染，不作为证据）。数字见 §10.11。

33. 调试可视化（M3-11）：新增 `src/render/debug_view.h`（枚举、`parseDebugView`、名称、线框/着色谓词与编码）、`Frustum::worldCorners`、`--debug-view` 启动参数与冲突裁决、`Renderer::captureDebugFrustum`/`buildDebugOverlay`/`createDebugOverlayBuffers`/`uploadDebugOverlayData`、`SceneFramePS::debugParams`（208→224 B）与 `TonemapPSUniforms::debugView`（偏移 20、仍 32 B），以及 `scene_shade.slang`/`tonemap.slang` 的无光照分支；默认 `none` 的渲染路径未改，完整 M3-10 门禁的 23 用例矩阵、六份历史基线、异步/同步与 LOD0 孪生门逐字节一致（八份规模基线 7/8，`1080p-street` 的 1 px +1 LSB 见偏差 ⑬），78 份着色器产物只有 `scene.frag`、`oit.frag`、`tonemap.frag` 的 DXIL+SPV 六份变化。验收数字见 §10.12。**与冻结设计的偏离**：① AABB 可见框数与冻结估算不同——清单估街面 3,244–3,465 / 俯瞰 18，实测街面 1,368、俯瞰（自动机位）3,119，原因是估算按「图元数 × 视锥接受率」外推而绘制列表只含当前选中级别的可见图元；4,096 上限因此从未触发，截断 warning 路径只做代码保护、未进门测；② 异步首建 AABB 日志打印自动机位的 3,119 框，`--no-async-load` 同步日志打印 CLI 街面机位的 1,368 框，两者截图逐字节一致——日志的框数取决于首建时的相机姿态，不能当像素判据；③ 法线/材质不是「只换着色」：按冻结设计禁用 OIT/Bloom/FXAA 后，OIT 与后处理目标、对应 pass 都不创建，draws 从 24 降到 12、常驻从 251.10 降到 133.91 MiB（`post 0.00`、`targets ×2 98.44`），比「仅绕过着色」的预期多出目标集合的变化；④ `oit.frag` 虽在着色模式下不走 OIT 分支，仍因 include `scene_shade.slang` 而重编译出新的 DXIL/SPV，md5 delta 因此含 6 份而非 4 份；⑤ 冻结视锥在首场景首次就绪与换入时记录，窗口 resize/宽高比变化与运行期 orbit/fly 都不重冻，`--camera-*` 只能在启动取景时影响它；⑥ `--shadow-debug` 与着色视图同开时按冻结设计保留 debug view 并 warning，`--shadow-map-debug` 则优先并清空 debug view（两者都在启动期一次裁决，运行期无 hot switch）；⑦ `aabb`/`frustum` 的线框不做深度测试，会透过几何显示（与 `--lod-debug`/`--shadow-frustum-debug` 一致）；⑧ AABB 每帧只上传实际使用的字节，缓冲仍按 4,096 框满容量分配（3.00 MiB/槽、两帧在飞 6.00 MiB），容量写进首建日志；⑨ verify 里的 `--benchmark` 臂保留 vsync，GPU/墙钟数字只用于 draws 与账本断言；街面 AABB 的毫秒增量来自另跑的 `--novsync` 三轮中位（§10.12），不把两种口径混在一起；⑩ Debug 稳定性只覆盖 `--gpu-debug` 四模式 640×360 / 20 帧，未另跑窗口 resize/最小化脚本（视锥冻结与叠加路径都不随窗口尺寸重建，正常窗口路径已由 M2/M3 的既有脚本覆盖）；⑪ `--debug-view` 非法值/缺值退出码 1，大小写不敏感，空串按缺值处理，这些都在 `testDebugView` 与 CLI 契约里钉住；⑫ 画廊为四联图 `docs/images/m3-11-debug.png`，由 `out/m3-11-gallery.py` 从 `out/m3-11-pixel` 的截图合成，不再单独维护第二套样张；⑬ 八份 M3-10 规模基线中 `1080p-street` 出现 1 个像素的 +1 LSB 漂移（(1484,826) 绿通道 106→107，位于噪声纹理区而非几何边缘）：分别禁用 scene 调试分支、禁用 tonemap 调试分支、再同时禁用，三次重建都稳定复现同一像素，属于着色器重编译后的驱动代码生成差异而非调试逻辑；旧基线保留为 `out/m3-10-pixel-baseline/1080p-street.m3-10.bmp`（md5 `629ef04c965ad582754af766efbbb3ba`），以当前二进制重冻 `1080p-street.bmp`（md5 `723e063e13853f281e4ff3bc8d2bb333`）后门禁 8/8，其余 7 份规模基线、六份历史基线、23 用例矩阵与孪生门仍逐字节一致。

34. M0 收尾（M0-22 / M0-07 / M0-17 / M0-18 / M0-21 / M0-05 / M0-27）：新增 `src/gpu/ledger.{h,cpp}` 与 `gpu::UniqueResource` 的登记/注销、`src/core/log.h` 的 `MR_ASSERT`/`MR_ASSERT_MSG`/`MR_VERIFY`、`src/gpu/upload_probe.{h,cpp}`（`--upload-probe`）、`src/gpu/pipeline_cache.h`（`GraphicsPipelineKey` + `KeyedCache`）、`src/render/gpu_timing.h` 与 `Renderer` 的 8 段 CPU 环形计时（`--pass-timings`）、`tools/dxil_validate.cpp` 与 `mr_shaders` 的 `dxil-validated.stamp`，以及 `out/m0-27-window.ps1`、`out/m0-close-verify.sh` 两个门禁；机制见 §5.26，验收数字见清单「M0 收尾验收快照」。**与冻结设计的偏离**：① **DXIL 签名不可得**——本机 `dxil.dll`（DXC 1.9，版本 1.9、flags 0）的 `IDxcValidator::Validate` 在默认与 `InPlaceEdit` 两种 flags 下都返回逐字节不变的容器、不写 `SIGN` part；DXC 2026 的 `dxc.exe` 自身产物同样没有 `SIGN`；用 DXC 1.8 的校验器验证 Slang 1.9 生成的 DXIL 直接以 `0x80aa0009` 拒绝。故 M0-05 按冻结方案以「构建期验证」结项，签名留给 M4-04 在发布包上重估；② `--selftest` 只截掉 1 字节，更深的截断会让 `dxil.dll` 读到 part 表之外，工具因此把每次校验调用包在 SEH 里（崩溃也算失败），拒绝码为 `0x80AA000D: Validation failed.`；③ 构建目录里另有 4 个 `ibl_env.*` 遗留产物——`shaders/ibl_env.slang` 已在 M3-08 前后被 `ibl_filter.slang` 取代，`mr_shaders` 只登记 37 个 DXIL，而 M3-10/M3-11 的按目录 glob 因此是 78 而非 74；M0 门禁改为读 `build.ninja` 里 stamp 的输入表逐文件复校，不再按目录计数；④ 账本口径是「本项目用 RAII 包装持有的 GPU 对象」：错误路径上直接 `SDL_ReleaseGPU*` 的未包装句柄、SDL 内部命令缓冲与交换链贴图都不计入，`UniqueResource::release()` 之后也停止计数，因此 `0 live` 不等于驱动层无泄漏；⑤ 断言宏只由 `mr_tests --assert-fail`（`tests/test_math.cpp:121`）自检，`src/` 内暂无调用点——既有不变量仍由显式错误返回与 `shader_types.h` 的 `static_assert` 承担，本次不改任何错误路径；Debug 交互式断点被排除（`std::abort()` 而非 `SDL_TriggerBreakpoint`），否则脚本拿不到退出码；⑥ GPU 计时只有接口：SDL 3.4.14 无 timestamp query API，`gpuPassTimingAvailable()` 恒 false 并在启动打印该事实，8 段计时是 CPU 侧记录点跨度，不是 GPU 占用，不伪造数字；⑦ 每段环形容量 240（`kPassTimingCapacity`），`--frames 240` 恰好填满整环、超过 240 帧时报告的是最后 240 帧的稳态；未开 `--shadow-map-debug` 时该段是 `0 sample(s)`，属真实「本帧无此 pass」；⑧ 管线缓存只覆盖 scene/shadow 两组共 7 条管线，天空/后处理/叠加管线仍各自持有，且启动即 `0 hit(s)`（同键重建路径尚未出现，命中能力只由单测证明）；⑨ 上传探针是启动期独立探针，不与场景资源混跑；「第一次等待前已完成的作业数」Release 实测 55、Debug 实测 56（验证层把提交变同步），因此该子计数只记录、不作判据，判据是 56 个作业、479,232 字节逐字节匹配与账本回到基线；⑩ M0-27 的焦点切换必须是真实前台切换：纯 `SetForegroundWindow` 被系统拒绝，需要 `AttachThreadInput` + Alt 轻击 + `BringWindowToTop`；合成 Alt+Tab 只作一次性探测并记录本机结论（accepted），20 轮判据仍走辅助窗口；鼠标进入相对模式需要真实 `mouse_event`（投递 `WM_RBUTTONDOWN` 无效），因此脚本把光标移进客户区中心；WinForms 辅助窗口必须跑在独立 STA runspace 的消息循环里，否则前台变更延迟约 11 s；⑪ `--frames` 的下界从 1 改为 0（0 = 不限帧，`main.cpp:155/217`），这是「焦点切换期间持续渲染」的前提，内部语义本就把 0 当不限帧，只有 `--benchmark` 会把 0 折成 600；⑫ 退出码读取不能用 `Start-Process -PassThru` 的 `.ExitCode`（`WaitForExit` 后仍为空），需缓存进程句柄后 `GetExitCodeProcess`；⑬ 干净构建（`--clean-first`）不会删除退役产物，只重登记 37 个 DXIL，退役文件因此长期留在构建目录，目录 glob 与构建登记数不一致是既有事实而非新问题。

35. 按路径键控的资产注册表（M1-08）：新增 `src/asset/path.{h,cpp}`（`normalizePath`/`isAbsolutePath`/`directoryOf`/`asciiLower`/`isUnderRoot` 从 `gltf.cpp` 匿名 namespace 外提，导入器与注册表共用）、`src/asset/registry.{h,cpp}`（`AssetKey`/`SceneMetadata`/`Entry`/`ViewRef`/`Stats` + `find`/`insert`/`use`/`evict`/`retainView`/`releaseView` 纯逻辑）、`ImageData::sourceKey`、`Renderer::RetainedScene` 与单槽借用者改造、`--no-asset-registry`/`--registry-capacity N`/`--registry-gpu-mib N`/`--capture-at FRAME=FILE`、`tools/generate_registry_assets.py` + `tests/fixtures/registry_shared_{a,b}.gltf` 与两张共享 PNG、第 5 个测试目标 `mr_registry`（7 项）与 `mr_gltf` 的 `escape_root.gltf`/`case_key.gltf` 夹具、`out/m1-08-verify.sh`。机制见 §5.27，数字见 §10.13，验收见清单「M1-08 资产注册表验收快照」。**与冻结设计的偏离**：① **命中路径仍调用 `waitForAllFences()`**（冻结风险 ② 写的是「命中路径绕过了 `waitForAllFences()`」）——命中不上传任何字节，但它替换了显示场景的每一个句柄，与未命中共用「所有帧 fence 刚过」这一换入点不变式，代价是实测 `frame fences 0.04–1.36 ms`，收益是淘汰与退役只需一条证明路径，不必再为维护「命中不等待」新增第二套生命周期推理；② 冻结的性能判据「命中换入的墙钟相对未命中至少低一个数量级」在**总墙钟**口径不可达（命中 11.38 ms 里 11.19 ms 是契约留在注册表之外的安装段，两臂逐毫秒同付），门禁改为三段同时成立：总墙钟严格更快（3.0×/5.4×/12.3×）、命中零作业零分帧且第三次 `Async decode ready` 消失且 `Registry swap: staging 0.00 ms`、注册表负责的那段（解码 + 每一个被摊开的上传帧）≥10×（107×/219×/395×），并把总比值与原因逐轮打印而不是隐藏；③ `Swap split:` 尾部新增 `| request to ready <ms>` 字段（冻结只要求命中另打一行 `Registry swap:`），这是上述第二段度量的唯一来源，既有门禁按前缀 grep 不受影响；④ 新增 `--capture-at FRAME=FILE`（不在冻结的三个开关里）——`--screenshot` 拍完即退出，无法在同一进程拍 `A→B→A` 的第三张，该开关可重复、按帧排序、与 `--screenshot` 互斥，并等到 `sceneReady() && !pendingLoad()` 才拍；⑤ 日志族比冻结多一行启动配置 `Asset registry: on | capacity N, GPU budget M MiB`，且注册表关闭时**完全不打印** `Asset registry:` 行（含启动行），以免污染绕过臂与基线的日志差；⑥ 路径模块落在 `src/asset/path.{h,cpp}`，冻结「文档同步」行误写成 `src/core/path.cpp`（同一冻结文本的「键与规范化」行写的是 `src/asset/path`），实现取后者——三个消费者（gltf/loader/registry）都在资产侧，`src/core` 不该知道资产语义；⑦ `Upload frame` 的行数不能作命中判据（`A→B→A` 臂实测 5 行 = 两次未命中的 4 + 1 帧），门禁读 `Upload window` 的帧数并要求 `Upload frame` 行数与之相等；⑧ capacity 2 连换 5 个模型的编排**必然 0 命中**（首个模型在返回前已被挤出两次），冻结的淘汰门只写了退出码/账本/退役队列，未预见这一点，实现把它作为断言写死（`evictions 4`、`0 hit(s)`）而不是当缺陷修；⑨ 退出总计的 `decoded D MiB skipped` 语义修正为 `metadata.bytes + metadata.releasedBytes`（worker 本会产出的全部 CPU 载荷），初版只计保留元数据会打出 0.01 MiB、与同行 `uploaded 2.17 MiB skipped` 差两个数量级，门禁新增「总计 decoded 严格大于插入行 metadata 字节」的钉定断言；⑩ 实测发现 `--registry-capacity 1` 与 `--registry-gpu-mib 0` 的账本与 `--no-asset-registry` **完全同形**（`created 397, released 397, peak 123`），冻结只要求三臂截图一致，据此新增这条更强的资源轨迹等价；⑪ **依赖方向修正**：冻结「GPU 归属」行说「几何由条目拥有」，实现是 `asset::AssetRegistry` 只记令牌与字节、GPU 句柄由渲染侧的 `Renderer::RetainedScene` 持有（`asset` 层不依赖 `gpu` 层），语义仍是「条目与资源同生同灭」，拥有关系写在渲染侧、淘汰决策留在注册表；⑫ 注册表关闭时视图令牌从内容令牌换成**自增序号**，保证任何两个视图不可能相撞，绕过臂因此与旧实现逐字节同路径（冻结未规定绕过时的令牌形态）；⑬ `Asset registry: hit … shared image view(s) N` 在三个命中夹具上恒为 0（`pbr`/`lights`/`scale_block` 全是内嵌图，跨模型不共享），冻结的「断言 `shared` ≥1」由 `registry_shared_*` 臂的 **insert 行** `2 image view(s), 2 shared` 与账本 `created 221` vs `231` 落实；⑭ 23 用例矩阵不在本门禁直接跑，由内嵌的完整 M0 收尾门禁（→ M3-11 → M3-10）承担，本门禁直接对六份历史 720p 基线沿用 M3-05 起的 `--no-bloom --no-fxaa` 口径；⑮ `tools/generate_registry_assets.py` 是独立入口，通过 `from generate_test_assets import GltfBuilder, box, uv_sphere, make_albedo, make_orm, FIXTURE_DIR, ROOT` 复用既有生成脚本的助手与输出目录，与 M3-06/M3-07/M3-10 三个生成器同形态——「并入既有生成脚本的调用点」按这一形态落实，`generate_test_assets.py` 的 main 不调用它；⑯ 本项是 M1 的原始 `P1` 条目，M3-09/M3-10 曾两次把它明确排除在范围外（§5.23/§5.24、§12 第 32 条 ⑪「留 M4」），提前落到 M1-08 的缘由是它本就属于资产管线，且 M3-04 已经把唯一安全的释放时机（换入点）建好，剩余成本集中在归属改写而非新机制；⑰ `src/` 内的第一批运行期断言出在本项：`renderer.cpp:4134/4144/4224/4251/4280/4989/5204` 七处 `MR_ASSERT`/`MR_ASSERT_MSG`，把「令牌不得重复预留」「条目不得重复插入」「淘汰只可能发生在换入点且此时无槽在分帧上传」「被丢条目不是正在显示的那条」「`scene_` 必须先就位再装句柄」写成 Debug 可执行、Release 不求值的契约（M0-07 只落了宏与自检、`src/` 内暂无调用点，§5.26 与 §12 遗留项的该句据此更新）。

36. 第三方声明（M4-06）：新增 `tools/collect_licenses.py`（从安装树逐字生成 `LICENSES/`，三模式：写入并打印普查 / `--table` 打印依赖表行 / `--check` 只核对不写入）、`LICENSES/` 的 30 份文本（14 个端口的 `copyright` + `ktx/LICENSES` 的 16 份 REUSE 捆绑）、`docs/third-party-licenses.md`（依赖表、代码三层去向、取支与义务清单、sha256 普查、86 份资产表、发布包交付要求）、`tools/check_licenses.py`（把文档的五个面从同一批真源重新派生并比对，不写文件）与门禁 `out/m4-06-verify.sh`。机制见 §5.28，验收见清单「M4-06 第三方声明验收快照」；本项**零源码改动、零着色器改动**（78 份产物相对 `out/m3-11-shader-md5.txt` 0 变化），「默认像素不变」由内嵌的完整 `out/m1-08-verify.sh` 链逐字节背书。**与冻结设计的偏离**：① KTX 的逐对象许可归属**没有判定**——冻结设计本身就写明不做这种判断，实现按整套镜像落地，因此 `LICENSES/` 里含 CC-BY、Kodak、PNGSuite、三份商标条款这些覆盖上游数据与工具文件、并非 `ktx.lib` 链接成员的文本，属明知冗余的保守而不是遗漏；② `LicenseRef-vcpkg-null`（`directx-dxc`/`shader-slang`/`ktx` 三个端口）不是许可标识，只是 vcpkg「解析不成 SPDX 表达式」的占位，处理方式是**不臆造表达式**：表里原样登记它，义务判断改由逐字镜像的 `copyright` 正文支撑（KTX 正文自述 Apache-2.0 加捆绑清单、Slang 是 Apache-2.0 WITH LLVM-exception、DXC 是 LLVM/NCSA 段组成的聚合），聚合口径与取支口径分列两栏；③ 链接闭包等式写成「`.lib` 反查端口 ∪ 表中标为头文件的端口 == 打 ① 的端口集合」，不是「`.lib` 集合 == ① 集合」——`glm` 既是 `glm.lib` 又是头文件，6 份 `.lib` 只对应 5 个端口而 ① 有 8 个；④ `vcpkg.spdx.json` 的字段名是 `licenseConcluded`：按 `licenseInformation.licenseExpression` 取值在这个 vcpkg 版本里全为空，第一版实现因此把依赖表的版本/SPDX/主页三列打印成空白，属于取源错误而非数据缺失；⑤ 冻结「验证脚本」行把四类普查直接写进 `out/m4-06-verify.sh`，实现把比对逻辑收进跟踪文件 `tools/check_licenses.py`、门禁只调用并透传退出码，另在 shell 层保留「30 份 `cmp` 逐字节」与「`LICENSES/` 内无非 `.txt` 残留」两条独立判据——一次核对因此在没跑门禁的机器上也能单独执行；⑥ 资产普查把 `tests/outside.png` 计入共 86 份（它**故意**落在资产根之外，是 escape-root 守卫用例的被引用图），`assets/models/external/.gitkeep` 按 0 字节登记；`assets/textures/checker.bmp` 既不由脚本生成也不是下载物——它随仓库初始提交 `e40db72` 就在，是「全部由生成脚本或手写夹具产出」这句话的唯一例外，已在文档 §5 的表里点名；⑦ `mr` **自有代码的许可证仍未选择**：冻结的范围外行就把这一条交给作者的法律决定，实现只登记未决与影响面（选定后文档 §3 与 README 能力节都要补一行），因此仓库仍没有根 `LICENSE`，运行期也不打印声明（`--licenses` 未做，保持零源码改动）、不产出 SPDX SBOM/CycloneDX。

37. Vulkan 运行验证（M4-01）：交付物是 `CMakeLists.txt:121-149` 的两目标分叉（只在 `spv` 分支加 `-fvk-use-entrypoint-name -DMR_VULKAN`）、12 份着色器的组合采样器声明分支与 `shaders/include/mr_shared.slang:137-143` 的两个采样宏、`src/gpu/device.cpp:36-77` 的 props/`SDL_GPUVulkanOptions` 手工镜像、`src/gpu/device.cpp:558-571/:813-821` 的紧凑上传、`src/render/mip.{h,cpp}` 的 mip 可渲染性分支、`shaders/cull.slang:59-68` 的 storage buffer 形态分支，加门禁 `out/m4-01-verify.sh`（10 段，第 10 段是直接跑的 M3-09，见下面 ⑫）、编排 `out/m4-01-arms.sh`（41 臂）、期望表 `out/m4-01-spv-census.py --check` + `out/m4-01-spv-expected.txt`（39 行）、阈值 `out/m4-01-cross-backend-thresholds.txt`（34 行）与诊断 `out/m4-01-edge-diagnostic.py`。机制见 §5.30，测量见 §10.14，验收见清单「M4-01 Vulkan 运行验证验收快照」。**与冻结设计的偏离**：① `.spv` 快照的 supersession **早于 M4-07 结项**就落地了——冻结行写明这条改动「必须排在 M4-07 结项之后」，而 M4-07 的门禁在实施中被中止、其脚本与数字至今未冻结（清单 M4-07 节仍是「实施前冻结」）；不改这两行的代价是每次复跑 M4-06/M4-07 都永久报「78 项里 39 项变化」，因此取舍是先落这两行（各一行、只改读取源，历史快照文件一个字节不动），并把「M4-07e 写 §5.29 必须插在 §5.30 之前」钉在 §5.30 开头；② 快照落盘时机与冻结行「脚本自身不写冻结基线、快照只在比对通过后落盘」有张力：段 7 的阈值与段 8 的 `.spv` 半排在段 9（内嵌链）之前，首跑 `--freeze` 因此在链路失败时也留下了两份快照。处置是**不删不覆盖**——首跑整体改名保留为 `out/m4-01-verify-run1-driver-order-invalid/`，第二跑不带 `--freeze`，改由 `diff` 复现同一份阈值与同一份 `.spv` 哈希；`.dxil` 半从头到尾没有 freeze 通道；③ **第四个能力**不在冻结的三缺陷表里：`mip_filter.compute` 的 `RWTexture2D` 目标格式跟随源 level（`src/render/mip.cpp:403`），Slang 只能保持 `Unknown`，产物遂声明 `StorageImageRead/WriteWithoutFormat`，靠同一份 55 字 feature 镜像的第 31/32 位打开；④ 两处上传/目标尺寸地雷（`VUID-vkCmdCopyBufferToImage-bufferRowLength-09106`/`-09107`、1×N mip 的零尺寸帧缓冲）同样不在冻结表里，且 `--mip-probe` 在 Vulkan 臂是**主动跳过**（打印 `GPU case skipped: …`）而不是跑通；⑤ 臂数从冻结的 25 补到 39，再加 2 个**可见窗口**臂（共 41），判据不止退出码：`registryvis.log` 必须出现 `^Scene swap:`、`benchmarkvis.log` 必须出现 `^Benchmark: frames `。原因是本里程碑新发现的后端不对称——`--hidden` 的 Vulkan 拿不到交换链纹理（`src/render/renderer.cpp:7167-7171` 取消命令缓冲并标记跳帧），凡以「已呈现帧」为口径的机器（帧索引换入、基准采样）在隐藏窗口下都不动，而 D3D12 的 `--hidden` 照常出帧；截图臂不受影响，因为它们取离屏 LDR 目标（`renderer.cpp:7293`）；⑥ `05137` 的归零判据换了形状：冻结行预期「前两缺陷修好后归零」，实测 `--leak-probe` 臂**设计上**就要留一个 `VkBuffer`，故门禁改成「leakprobe 之外 0 条」并硬断言那一条点名 `VkBuffer`、任何臂不许出现 `VkShaderModule` 的 `05137`。后者确实归零 ⇒ 冻结表里「若确认为 SDL 上游缺陷则登记」这一支**不成立**，不登记为上游缺陷；SDL 在 `vkCreateGraphicsPipelines` 失败路径不回收 shader（`SDL_gpu_vulkan.c:6643-6646`）这件事只作为判据守着，代修仍在范围外；⑦ 未决风险 ①（Debug + Vulkan 在设备创建就失败）**不可复现**：本轮干净 Debug 二进制在 `--gpu-debug` 与 `--no-gpu-debug` 两臂都 exit=0、`Validation Error` 0 条、账本 `0 live`（`created 140, released 140`）。探针期那条 `SDL_HINT_GPU_DRIVER vulkan unsupported!` 用的 exe 属于 2026-10-24 12:20 的旧 Debug 树（已改名 `out/build/x64-debug.stale/`，按现形态再跑它会停在 `SDL3.dll: cannot open shared object file`，见 `out/m4-01c-stale-debug-vulkan.log`），变量从未被隔离到 `VULKAN_PrepareDriver` 的四条早退（`SDL_gpu_vulkan.c:12730-12748`）里的哪一条，因此这里只登记「一次发生在旧构建树上的、不可复现的失败」，不把它写成缺陷，也不写成「补 props 就好了」；防它复活的手段是门禁每次都做**干净** Debug 两臂；⑧ 跨后端差异的形状需要一张**诊断**而不是一句「允许已知精度差异」：`street` 臂有 34.83 % 的像素不同，但其中 98.9 % 落在几何边缘上、逐通道差 >8 的那些 99.8 % 落在边缘上，同图自配对为 0（`out/m4-01-edge-diagnostic.txt`），这是 coverage/rasterization 规则不同的形状而非着色数学不同，记录方式因此在冻结的三段判据之外补了脚本与其输出；⑨ 一次**默认驱动顺序**的回归由内嵌链抓到并已回退：M4-01c 期间把 Windows 的默认顺序改成先试 `vulkan`（提交 `5fd7ad0`），后果是所有不传 `--driver` 的历史臂都在 Vulkan 上重画，`out/m1-08-verify.sh` 的 registry 断言以 `AssertionError: [('1.89', '14', '2.17', '0')]` 失败（链日志 `out/m4-01-run1-driver-order-invalid-m1-08-verify.log`，被改写的 `out/m1-08-stats/default.log` 已复制为 `out/m4-01-verify-run1-driver-order-invalid/default-stats-vulkan.log`，其首行就是 `GPU driver: vulkan`）。合同侧这条没有争议：架构「按平台选择驱动（Windows 优先 `direct3d12`）」，`src/gpu/device.cpp:148-156` 已回退到 direct3d12 优先、vulkan 兜底。教训登记为规矩：**Vulkan 实验必须一路显式 `--driver vulkan`**，改默认顺序是一次产品决定而不是实验副作用；这条也正是内嵌 D3D12 链存在的理由——段 1～8 全绿的情况下，只有段 9 能看见「默认画面」被动过；⑩ 门禁的**段序与冻结行不同**：`out/m4-01-verify.sh:37-38` 把「md5 两半」排在「内嵌完整 M1-08 链」之前（脚本里是段 8 与段 9 互换）。理由是内嵌链自己会重新构建并产出着色器产物，把哈希段放在后面等于拿最后一次构建的产物去比上一次构建的快照；代价是「md5 通过」发生在历史链失败之前，首跑因此先留下快照才在段 9 跌倒（与 ② 是同一件事的两面）。冻结行那句「快照只在比对通过后落盘」在两种段序下都不成立，除非把两份快照的写入推到全部门禁判定之后，本项目接受现状并把张力写在这里，不改脚本；⑪ **可见窗口臂的判据换了一次**（`out/m4-01-arms.sh` 末段）：冻结行对臂只要求「退出码 0」，而 ⑤ 那条不对称使得「臂确实跑了」必须由它该产出的日志行来证明。第一版用 `^Scene swap:`，实测**没有区分力**——每一臂在初始激活时就打一行 `Scene swap:`，12 帧的臂永远走不到第二次换入，于是 `--load-during` 在 Vulkan 下一个作业都不排队也能通过。现在三条硬 grep 是 `^Load queued at frame 8:` 与 `^Async decode ready: assets/models/scale_block_lod0.glb`（打在 `registryvis.log`）加 `^Benchmark: frames `（`benchmarkvis.log`），缺任一条脚本立即 `exit 1`；这三条在两个驱动的 run-2 日志里都成立（`out/m4-01-verify/arms-vulkan/`、`out/m4-01-verify/arms-d3d12/`），而同一批臂的 `--hidden` 版里 `Load queued at frame` 是 0 行——这条差异既是判据也正是不对称本身的证据。心跳口径同批改写为实测：`--hidden` 12 帧在 Vulkan 下 0 行 `Soak:`、在 D3D12 下 7 行，去掉 `--hidden` 的可见 Vulkan 窗口 6 行（`out/m4-01-heartbeat-probe/`），此前文档里那句「一行不打印」是断言不是测量；⑫ `.spv` supersession 的**波及面从 2 个门禁扩到 7 个**，且冻结行那句「内嵌完整 `out/m1-08-verify.sh` 链 → `m0-close` → `m3-11` → `m3-10` → `m3-09`」的**最后一环从来不成立**（`out/m3-10-verify.sh` 不嵌套任何脚本，M3-09 是独立门禁）。第二跑正是在这里跌倒：`out/m0-close/m3-11-verify.log` 的 `AssertionError: [...39 个 .spv + oit/scene/tonemap.frag.dxil...]` 与嵌套的 `out/m3-11-m310-verify.log` 里「39 行 changed `.spv`」——两处都是**指针过期而非画面回归**，同一跑里全部像素臂逐字节一致。处置四条：一，把 supersession 指针按后缀补进 `out/m3-07-verify.sh`/`m3-08`/`m3-09`/`m3-10`/`m3-11` 五个脚本的普查段（连同原有的 `m4-06`/`m4-07` 共 7 个门禁），`.spv` 行改读 `out/m4-01-shader-md5.txt`、`.dxil` 行仍读各自的原快照，**历史快照文件一个字节不动**，合并只在内存（`m3-07`/`m3-08`/`m3-11`）或 `mktemp` 临时基线（`m3-09`/`m3-10`）里做，谓词形状保持「changed 集合恰好等于期望集合」而不是「数量差不多」；二，`m3-09` 用**受限叠加**（`join` 只覆盖两个快照同名的 `.spv`），因为它的判据本来就是「`cull.compute.spv` 相对 M3-08 是新增项」，全量替换会让那条断言失去意义——临时基线仍恰好 76 行，其中 38 个 `.spv` 名字两边都有；`m3-07` 那句「50 未变 / 6 重钉」随之改写为 25 份 `.dxil` 未变 + 3 份 `.dxil` 命中 M3-11 重钉 + 28 份 `.spv` 命中 M4-01 快照；三，让冻结行的链**真的成立**而不是宣布它不可满足：`out/m4-01-verify.sh` 补第 10 段直接跑 `out/m3-09-verify.sh`；四，冻结行原本只点名 `m4-06`/`m4-07` 需要指针，是因为实施前只数了**向前**指的链，漏了五条**向后**指的历史快照——这条口径缺口是冻结行的缺陷，登记在此而不是回写冻结文本

38. 默认驱动顺序改为 Vulkan 优先（M4-09）：本条第一句是**正面登记**——**本里程碑有意改变默认画面**，「默认像素不变」这条从 M0 起成立的纪律在此被作者决定放弃，替代纪律是「D3D12 显式臂逐字节不变 + Vulkan 默认臂两跑逐字节自洽」。这与 M4-01 结项时那次被回退的实验（§12 第 37 条 ⑨，提交 `5fd7ad0`，`out/m1-08-verify.sh` 的 registry 断言以 `AssertionError: [('1.89', '14', '2.17', '0')]` 失败）**不是同一件事**：那次只交换了顺序、没钉历史臂，所有不传 `--driver` 的历史臂一起在 Vulkan 上重画；M4-09 的差别全在配套——① 历史启动点全部显式钉 `--driver direct3d12`（39 个文件 / 94 处，清单 `out/m4-09-pin.txt`，改前备份 `out/m4-09-pin-backup/`，冻结行写的「九个脚本 46 处」是实施前的估计、以实测为准），静态判据是 `out/m4-09-pin-check.py`（逐文件计数等于清单、四份只引用镜像名而不启动进程的文件等于备份），运行期判据是内嵌链 11 个日志目录里 288 条 `GPU driver: direct3d12`、`vulkan` 计数 0（表在 `out/m4-09-pin-runtime.txt`）；② 默认路径自己的六份基线落在新目录 `out/m4-09-pixel-baseline/`，跨后端只记录不互相比较（两后端不逐字节相同，见 §10.14）；③ 「默认 == 显式 `--driver vulkan`」六臂逐字节相同，证明默认不是另一条代码路径。源码改动只有 `src/gpu/device.cpp:148-156` 一处顺序交换，显式 `--driver` 分支（`:142-146`）一字未动、**不回落**：`vulkan` 建不出设备就按原样报 `Configuration stage=device_create` 并退出 1，「失败才用 direct3d12」只存在于不传驱动的分支——这是自动化与脚本里最容易误解的一条（`docs/build-and-toolchain.md` FAQ 已改写主语）。**近失登记**：批量补 `--driver direct3d12` 时，`.bat` 里「引用镜像名」与「启动进程」两类 `mr.exe` 必须靠形状区分——`gflags-enable.bat` 一类只把 `mr.exe` 当软件名/参数说明写，按关键字批量替换会把 `--driver` 直接粘成 `mr.exe--driver`（实际发生过，已恢复，并把那四份文件纳入 pin 检查的「不得改动」名单）；规矩是：批量编辑启动器时，凡不启动进程的 `mr.exe` 一律用形状识别，不靠关键字。**门禁脚本相对冻结行的四处偏离**（清单 M4-09 节的 ①②③④）：基线目录拆成工作/冻结两个、`--freeze` 推迟到末行之后且要求 `fail == 0`、钉驱动判据从「运行点数」改为逐目录日志计数、长稳段补预算自检。第四处是首跑逼出来的：首跑日志（已改名保留为 `out/m4-09-verify-run1-soak-truncated.log`）的长稳两臂分别在 10,000 帧 / 166.53 s 与 1,000 帧 / 16.63 s 就 **exit=0**、账本照样 `0 live`——关闭窗口、`SDL_EVENT_QUIT`、ESC 三条退出路径都不打日志（`src/app/main.cpp:1204-1303` 只置 `running=false`），于是一次 16 秒的运行被当成 11 分钟长稳记了下来；同一条命令行原样重放（`out/m4-09-soak-probe/rerun.log`：预算 39,864 帧，末次心跳 39,000 帧 / 649.71 s，`created 40035, released 40035`，exit 0）证明 CLI 没有隐藏上限，两份日志的收尾块前面都紧挨着一行 `Window focus gained`，形状指向窗口被外部关闭。判据因此升级为「末次心跳不早于 `frames - HEARTBEAT`，且末次心跳的 wall 不低于计划的 95 %」，首跑的门禁日志与 soak 产物整体保留为 `out/m4-09-verify-run1-soak-truncated.log` 与 `out/m4-09-soak-run1-soak-truncated/`，其长稳数字作废、不进 §10.15。**不设性能预算**：长稳对照只记录两臂的帧数、CPU 均值与 RSS 走势，Vulkan 比 D3D12 快或慢都不是本里程碑的判据。**新变量**：默认后端把 Vulkan 驱动版本与校验层行为变成现场用户的常态输入，Vulkan 侧错误文本进入 M4-07 分类表的比例会上升，兜底档 `TerminalInternal` 因此更重要，不许为 Vulkan 增开「可续」档。（**2026-11-01 S3 后就地标注，本条记录不改写**：本条引用的 `src/app/main.cpp:1204-1303` 现居 `sample/app/main.cpp`——S3 的搬迁逐字节不变，没有推移任何行号；三条退出路径的 `running = false` 今天落在 `:1235`～`:1430`，是 M4-09 之后里程碑改文件的结果，不是迁移的结果。）

遗留风险与未完成项：

- DXIL 运行期签名不可得（DXC 1.9/2026 的校验器都不写 `SIGN` part，见 §12 第 34 条 ①），M0-05 只能以构建期验证结项；无开发者模式机器的加载验证仍未完成（M4-04 已用发布包重估：包内 0/37 个容器带 `SIGN` part，结论仍是未解决，见 §12 第 40 条）。
- SPIR-V 与 SDL_gpu 的 Vulkan 后端已在 M4-01 对齐（Windows、Release + `--gpu-debug`；机制见 §5.30，测量见 §10.14），4/3-set 的「计数即布局」合同由 `out/m4-01-spv-expected.txt` 逐模块钉住。仍留下的边界：Linux/macOS 的运行（M4-02/03）、跨后端**像素逐字节相同**不可能（差值集中在几何边缘，见 §10.14 与 §12 第 37 条 ⑧）、`--hidden` 窗口下 Vulkan 拿不到交换链纹理这条后端不对称（以呈现帧为口径的路径改由两个可见窗口臂覆盖，见 §12 第 37 条 ⑤），以及 descriptor indexing/bindless、GPU timestamp 对照等仍在范围外项。〔M4-02（2026-10-29）已补上 Linux 一侧：同一棵源码在 WSL2 Ubuntu 24.04 上编译、用 lavapipe 无头渲染并只冻结自己的 BMP 基线，Windows 基线一个字节未动；macOS/Metal 仍留 M4-03。见 §5.34。〕
- 管线缓存（M0-18）只覆盖 `scenePipelines_`/`shadowPipelines_` 这 7 条，天空、OIT、后处理与叠加管线仍各自持有、未接入缓存；Debug 断言宏（M0-07）已落地并由 `mr_tests --assert-fail` 自检，`src/` 内的第一批调用点在 M1-08（`renderer.cpp:4134/4144/4224/4251/4280/4989/5204` 七处，钉「令牌不得重复预留」「条目不得重复插入」「淘汰只在换入点且无槽在分帧上传」「被丢条目不是正在显示的那条」「`scene_` 先于句柄就位」），其余既有不变量仍由显式错误返回与 `shader_types.h` 的 `static_assert` 承担；10 分钟长稳已由 M3-10 补齐（`out/m3-10-soak.sh`：165,000 帧 / 634.10 s / 33 次心跳、`retired groups 0`、常驻 254.79 MiB 恒定、RSS 漂移 −2.56 %、0 验证错误），Alt-Tab 与重复退出重开已由 `out/m0-27-window.ps1` 补齐（20 轮真实焦点切换 + 10 轮 Release/Debug 重开）；2 帧在飞、fence 回收与运行期目标延迟释放已补齐。
- 缺切线仍用导数 TBN（带切线的网格在 UV 变换下使用逆变换后的切线基）；M3-08 有 Bloom 与一档 FXAA，但没有 TAA/SMAA、没有按质量的 FXAA 预设与子像素混合。
- OIT 是加权混合近似：单层与等色多层精确，**异色多层**的颜色是权重平均而非真正的前到后合成，层数多时颜色会互相「抹平」；累加目标为 fp16，极亮自发光层堆叠理论上可损失精度（权重上界 1 已排除溢出）。不做逐三角形排序，也不处理透明物体之间的相对投射（BLEND 不写阴影）。
- IBL 环境来自解析天空而非外部 HDR 贴图，且只在启动时预计算一次，不支持运行期切换环境；辐照度/预过滤样本数与贴图尺寸为编译期常量。
- 天空同样是程序化解析模型（不支持外部 HDR 全景/立方图资产），立方图在启动时一次性生成、常驻 16.00 MiB，运行期改变光照需要重新生成。
- 阴影为单张关键方向光 shadow map，无 CSM/光锥裁剪；PCF 固定 3×3；低角度光可能需要按场景调 bias/normal offset。调试视图只覆盖当前关键光源与整张 shadow map，线框关闭深度测试（可透过几何看到），仅用于诊断。
- 点光/聚光：只有关键方向光投影，punctual 灯无阴影、无 cookie/IES；Forward+ 2D 分簇已完成（M6-01，2026-10-31，门禁 `M6-01 verify: PASS`，§5.42）：非 key 候选 >8 且存在有限范围 point/spot 时自动启用，`--forward-plus`/`--no-forward-plus` 可强制开关，有限范围灯进 256 分簇池、其余非 key 灯仍走 8 个全局槽，未启用时仍是全局 8 灯循环。2D tile 只做保守包含，没有逐光源视锥剔除，溢出 tile 回退遍历全部分簇灯（只损性能）；256/300 灯资产、像素门禁、性能与稳定性已于 2026-10-31 通过；FP 家族首次激活要驱动同步编译并缓存管线（冷缓存一次 1–2 s、热缓存毫秒级，未做预热、登记为启动期成本，见 release-notes「未做 / 下一步」）。directional 按 lux 沿用内置太阳标度而 point/spot 按 candela，单位不一致，需要 `--light-scale` 校准；range 窗是 UE4 平滑近似（glTF 只定义 cutoff），spot 半影为固定 `smoothstep`，无纹理调制。
- 实例化：合批按 key 首现顺序排布，会打乱不透明批次的全局前到后顺序（只影响 overdraw）；实例缓冲每帧全量重传，无脏区间/增量更新；未接间接绘制，GPU 剔除自 M3-09 起存在但只作为离线探针（见 §5.23），绘制列表仍由 CPU 决定；per-instance 颜色/材质覆盖仍留待后续。主相机视锥的部分剔除样本已由 M2-10 的 `--camera-zoom 0.3` 补齐（visible 46 / culled 16、draws 12→7、batches 10→5），阴影段也验证了剔除与重打包共存。
- LOD 与剔除：M3-09 已实现（机制见 §5.23），遗留的是它的边界。**popping 一定存在**——选级是无状态纯函数，任何时间迟滞都会让单帧 `--screenshot` 与长运行分叉，逐字节判定纪律优先于观感。覆盖率取投影半径比例而不是像素数，因此与分辨率无关，但**每链一个包围球**且球由级别 0 的世界 AABB 求并，盒角半径恒含几何，细长链（一根杆、一条轨道）会被球半径高估到精的一级。远处轮廓阴影随级别变粗、整链被丢时该链不再投影。视锥测试仍按逐 primitive AABB，不按链合并。GPU 剔除只做**离线探针**：`cull.slang` 在固定 20 个位姿上三方复核判定本身，运行期每帧不跑、结果不驱动绘制。冻结时明确排除在外的部分：GPU 驱动渲染（剔除结果生成 indirect draw list，需要重写合批与远到近排序，且与 `--no-oit` 的顺序语义冲突）、每帧 GPU 剔除与遮挡查询、材质级 `MSFT_lod`、meshlet 与 dither 过渡、LOD 运行期热切换与逐效果 UI、按路径键控的 LOD 资产注册表（§6.3；M1-08 补做的注册表按**整场景**成键，不含逐级驻留与流式上传，见 §5.27）、LOD 与蒙皮/变形的组合（链上任一级带 skin 或 morph 即整链作废）。`--lod-debug` 线框上限 512 框，超出静默截断、不 warning。另有一处同源暴露的旧缺陷已修：LOD 可以让透明批次整帧为空，而 tonemap/bloom 的 OIT resolve 原本只看累加缓冲存在与否，会合成**别的机位**留下的图像，现由 `Renderer::oitComposited(frame)` 按「本帧真的跑过 `renderOitPass`」把关；同一形状的「本帧为空就跳过、沿用上一帧结果」在 `renderShadowPass`（`renderer.cpp:6541`）里仍然存在，需要一条链的全部投射者同时被 LOD 丢掉才可能触发，当前任何门测位姿都到不了，作为潜在限制登记而不改。
- 大场景基准与长稳（M3-10）：常驻账本只汇总 GPU 常驻，不含交换链、staging 与驱动内部开销；`--benchmark-poses` 的位姿序列是编译期纯函数、不可配置，第三方场景的预算表需按同硬件重新标定；13 臂开关矩阵是单样本，GPU/墙钟只作记录，±10 % 门禁只承诺同机、同驱动、同二进制、同会话；`scale_block` 是自产的 60 m 街区块，单张方向光 shadow map（无 CSM）的阴影质量结论只在该尺寸成立；默认自动取景把整块街区纳入视野（`culled 0`），剔除判据由街面位姿承担；长稳覆盖稳态与三次运行期换入，不含 Alt-Tab 专项与重复退出重开（后者由 M0 收尾的 `out/m0-27-window.ps1` 在默认 `pbr_showcase` 上覆盖，未在 `scale_block` 上重复）；`--heartbeat` 数所有呈现帧（含加载期 sky-only），与 `--frames` 的就绪帧口径不同。
- 材质扩展：仍只支持 UV0，扩展 `texCoord` 非 0 或核心 `texCoord` 非 0 时警告并回退；非均匀缩放下切线基是近似，det <1e-8 时回退未变换帧；`KHR_texture_transform` 已覆盖现役 12 个材质槽与透射通道的四张图（transmission/thickness/diffuseTransmission/diffuseTransmissionColor；三张只解析校验的贴图不绑定），`KHR_materials_unlit`/`ior`/`specular`（M5-01，§5.36）、clearcoat/sheen/anisotropy/iridescence（M5-02，§5.37）、transmission/volume（M5-03，§5.38）与 diffuse transmission/dispersion（M5-04，§5.39）均已实现；**透射片元的 16 个采样器已全部占满，任何新材质图都必须先改架构**；多次散射补偿仍未实现；per-instance 材质覆盖仍不在范围内。
- MSAA：只有几何覆盖抗锯齿，无 alpha-to-coverage、sample shading、深度 resolve，也没有后处理 AA；MASK `discard` 轮廓不额外平滑，阴影贴图仍为 1×（边缘靠 PCF）；OIT 的 MSAA 合成是「权重平均 + 覆盖近似」而非解析正确；采样数启动时固定，运行期不能切换；显存随采样数线性增长，8× 4K 约 3.3 GiB；只在 D3D12 验证，Vulkan 运行路径留待 M4。
- 后处理：Bloom 为固定 6 级半分辨率金字塔、软膝系数 0.6 与 13/9 tap 权重都是编译期常量，只有阈值与强度可调（`--bloom-threshold`/`--bloom-intensity`）；无 firefly clamp，极亮的单 texel 高光（太阳盘）可能闪成星点，需要靠阈值或曝光压制；无 lens dirt、无时间抖动/累积，因此快速运动时辉光是逐帧独立算出的、没有残留；升采样原地累加意味着金字塔被就地改写，同一帧内不能复用中间级。FXAA 只有一档、在 sRGB 编码值上取亮度，MASK `discard` 的镂空边缘与 1× 自相交透明边缘仍会闪烁（不做 alpha-to-coverage）；FXAA 会软化细纹理与文字（当前没有文字渲染）。曝光之外没有自动曝光/直方图/眼适应，tonemap 曲线固定 ACES 近似；后处理开关启动时固定，运行期热切换（含逐效果 UI）不在 M3 范围。`--shadow-map-debug` 绕过整条后处理，因此调试视图看不到 bloom/FXAA 的影响，这是有意的。
- 节点动画：支持 TRS 与 morph `weights` 两类轨道，但没有动画混合/交叉淡入淡出、事件、时间轴 UI、倒放与固定步长采样；matrix 节点不参与 TRS 动画（可以挂 weights 通道）；`KHR_animation_pointer` 与材质/相机/灯光颜色、强度动画不在范围内；动画包围盒只采样关键帧与相邻中点（上限 256），CUBICSPLINE 过冲可能漏检；关键方向光的动画路径已实现但当前夹具未做像素级覆盖；`--shadow-frustum-debug` 停留在初始化姿态；动画改变绕序符号不自动修正。
- GPU 蒙皮：仅线性混合蒙皮（LBS），无对偶四元数；每顶点超过 4 个影响被忽略，`JOINTS_1..n` 不读取；法线/切线用混合矩阵线性部分变换（非逐关节逆转置），强非均匀关节缩放下有偏差；蒙皮行列式符号变化不自动翻转烘焙绕序；无 CPU 蒙皮回退、调色板压缩或蒙皮实例合批优化；调色板静止时也每帧上传快照；单 skin 1024 关节、全局 65536 矩阵，超限回退绑定姿态；蒙皮网格节点自身 TRS 按 glTF 规范忽略，matrix 节点仍不参与 TRS 动画。
- 变形目标：只实现相对（additive）morph，`mesh.extras.targetAttributes` 声明的绝对目标按属性丢弃；只有 POSITION/NORMAL/TANGENT 三类增量，UV/颜色/自定义属性与 `KHR_morph_targets_texture`（纹理式 morph）不在范围内；每图元最多 16 个目标、全场景 32 MiB 增量，超出截断或整块作废并 warning；没有目标名（当前 tinygltf 版本无 `targetAttributes`/`targetNames` 之外的元数据，只能按索引选择）、没有按权重的形态目标集（shape keys）与运行时目标增删。增量在上传后释放 CPU 副本（M3-04 已实现，换入后与几何/图片一起归还容量），但不做量化压缩（原计划的 M3-10 未纳入，留 M4），也不做增量上传；包围盒是与权重无关的保守上界，最小姿态下剔除偏保守。morph 图元按 `morphed` 标志单独成批，四种顶点组合共用一份实例流但互不合批。
- 性能度量：`--benchmark` 的 GPU 数字是逐帧串行化的提交→fence 跨度，包含驱动/队列开销，不是流水线稳态的纯 GPU 执行时间，也没有逐 pass 数据；4K 墙钟受 CPU 提交与隐藏窗口呈现影响，波动明显；基准夹具是合成场景，不能替代真实游戏负载；尚无自动 leak detection、CI 性能门禁与跨机器预算校准。
- 按路径键控的资产注册表已落地（M1-08，§5.27/§6.3）：同一模型第二次请求**不解码、不上传、不分帧**，不同模型引用同一张外部贴图共用同一份 GPU 纹理视图。遗留的是它的边界：**跨模型几何共享仍没有**——导入器把整个场景的顶点/索引拼成一对 buffer，条目只能整场景同生同灭，按 mesh/accessor 切键要先改造成 per-mesh 块；预算单位是整场景，无 mesh/材质级引用计数与 out-of-core 流式驻留；**键含 size/mtime，编辑器存过一次盘就必然未命中，且没有运行期文件监听与显式失效 API**（`--no-asset-registry` 或重启是唯一手段）；无磁盘缓存/持久化注册表、无 GPU 优先级与预算内主动降级；注册表只在渲染侧一个消费者手里、不做线程安全；`.glb` 内嵌图的键含模型路径 + 下标，跨文件的内容相同不共享（要内容哈希，本项只用路径键）。CPU 顶点/索引/图片/morph 增量副本仍在换入后释放（M3-04，§5.18），条目只保留元数据快照。
- 异步加载遗留：解码不可中断，取消只是丢结果，延迟上界为该任务剩余解码时间；无上传优先级与可见性驱动的作业排序，被 latest-wins 取代的槽已提交字节白花；单张 2048² 的 level 0 拷贝仍是 16 MiB 的原子块（≈9–15 ms），打碎它需要跨帧的部分拷贝语义；CPU 派生状态（skin/morph/animation 初始化）仍按设计留在主线程，构成 swap 里 6.9–7.1 ms 的主要部分；没有加载进度显示（无文字渲染，属 M3-11）。
- GPU mip 遗留：每个视图单独分配/释放一张 scratch，未跨作业复用；一个视图的整条链在一个命令缓冲里生成，既不参与字节预算切分也不能跨帧暂停；level 0 的 16 MiB 拷贝仍是上传窗口里最重的单帧；GPU 生成失败只退回该视图的 CPU 链，不降级全局；天空/IBL/默认 1×1 纹理不走该生成器，KTX2 完整 BC7 链自 M3-06 起直接来自容器、缺级与 `--no-ktx2` 仍回落到它；mip 级别可视化与纹理流式仍未做（M3-09 的 LOD 选级只改几何，贴图驻留不受它影响）。
- KTX2/BasisU：只接受 2D、单层、非立方图、非数组容器；转码目标固定 BC7，无 BC5 法线 Z 重建、无 BC6/ASTC/ETC2 运行期格式选择；原生 BC7 在 `--no-ktx2` 下无法解码，缺级原生 BC7 也无法重过滤，两者明确报错；同一图被 sRGB 与线性槽引用时各上传一份块；无纹理数组/立方图 KTX2、无压缩纹理的 GPU mip 生成、无流式与运行期编码；首次 libktx/BasisU 初始化 25.1–37.0 ms（Debug 107–131 ms）不可消除，只能靠 worker/预热摊掉；`KHR_texture_basisu` 的核心回退要求资产同时带 PNG/JPEG 源。夹具为自有合成资产，真实 Khronos KTX2 样例仍未纳入回归。
- 尚未用真实 Khronos 样例做回归，showcase 为自有生成资产；M2 引入阴影/IBL 时补外部样例与许可证记录。
- D3D12 clear-value 性能警告仍存在（执行警告，非验证错误；M2-08 及之前每 2 帧会话 2 条 color + 4 条 depth-stencil，来自 HDR 颜色目标与主/阴影深度目标；M2-09 默认 4× 后清屏目标集合改变，条数未单独统计，警告类别不变）。新增全屏 pass 若覆盖全部纹素，用 `LOADOP_DONT_CARE` 可避开。

39. 稳定性：失败分类、日志 sink、崩溃信息块与注入臂（M4-07）：「默认画面不变」纪律原样成立——本里程碑零着色器改动（78 份产物相对 M4-06/M4-01 快照逐字节 0 变化），内嵌整条 `out/m1-08-verify.sh` 仍 PASS。**不做设备重建**是冻结时就定的边界：`Transient` 只跳一帧继续，其余三档一律终态；SDL_gpu 3.4.14 实测**没有设备丢失信号**（全仓无 `DEVICE_LOST` 一类的公开事件或返回值），分类器因此是纯文本的有序表而不是标志位检查，兜底保守地取 `TerminalInternal`（机制见 §5.29）。**退出码 3 的细化**：冻结行只写「Debug 退出 3」，实测 Release 静态 CRT 的 `abort()` 走 fastfail `0xC0000409`（5 个崩溃臂里 3 个 Release 臂全是它），Debug 两臂都是 3；两类都不是 0/1，门禁按「非成功也非受控失败」判。**不引入 `dbghelp`、不写 minidump、不加载任何 DLL**：栈只取最多 24 帧「模块+偏移」，函数名离线用 Release 的 `/MAP`（`bin/mr.map`，`CMakeLists.txt:263`）查，M4-06 的零 DLL 口径原样成立。**6 个脚本生成的启动点补钉 `--driver direct3d12`**：M4-09 翻转默认后，注入循环与内联 `.bat` 里漏掉的 6 处沿用「不传驱动」，`--hidden` 下 Vulkan 不产交换链纹理使 `submit` 检测点不可达，被中止的 run3 里 `release submit`/`debug submit` 因此 `injected=0`、exit 0（日志保留为 `out/m4-07-verify-run3-injection-unpinned.log`）；修法是补钉 6 处而不是放宽判据，run4 十臂全绿。**长稳实跑 809 s**：标定 339.6 FPS → 预算 224,136 帧，稳态约 279 FPS 使墙钟比请求的 660 s 长 23 %（判据下界 0.9×660 = 594 s、上不设限，实跑值只记录）；同一台机器上 run3 标定 270.3 FPS，两次相差 25.6 %，这是「预算按标定而不按时钟」的已知代价。门禁 `out/m4-07-verify.sh` 九段全绿、末行 `M4-07 verify: PASS`（`out/m4-07-verify-run4-pass.log`，退出码 0）；机制见 §5.29、数字见 §10.16、逐项验收见清单「M4-07 稳定性验收快照」。

40. 发布打包（M4-04）：交付物是 `src/app/mr.rc.in` + `packaging/mr.ico`（`tools/generate_icon.py` 确定性生成）、`CMakeLists.txt` 的版本真源与六条安装规则、`src/app/main.cpp:850` 的 `MR_VERSION_STRING`、`out/m4-04-package.sh`（配 `out/m4-04-install.bat` 与 `out/m4-04-zip.py`）、`out/m4-04-pe-info.py`、`out/m4-04-dxil-census.py` 与门禁 `out/m4-04-verify.sh`；产物 `out/dist/mr-0.1.0-windows-x64.zip`（8,989,220 B、sha256 `345552fd255f6883c8fbfe0ffb91dd969eb3b603a48a9c866355300934d7b924`、134 个文件）。机制见 §5.31，逐项验收见清单「M4-04 发布打包验收快照」。**74/78 的差**：构建目录 78 份产物里有 4 份是无 `.slang` 源的退役 `ibl_env.{frag,vert}.{dxil,spv}`（§12 第 34 条 ③），安装按配置期登记表装 74 份，孤儿既不进包也不删；md5 段因此是「78 行快照 × 74 份包内产物按名字取交集」，交集的 74 条 0 变化、0 缺失，其余 4 条只断言「不在包里」。**27/28 的差**：`assets/` 28 份里的 `assets/models/external/.gitkeep` 是占位文件，安装规则 `PATTERN ".gitkeep" EXCLUDE` 排除，包内 27 份，M4-06 的资产普查口径不变。**map 随包**：Release 的 `/MAP`（`CMakeLists.txt:263`）产出 `bin/mr.map`（7,701,989 B，RC 资源让它比 M4-09 的 7,701,373 B 长 616 B），它不参与运行，但崩溃信息块的离线符号化与产物普查都靠它；随包放根目录并用 `OPTIONAL` 让 Debug 安装不失败。exe 因 `.rsrc` 从 5,686,272 B 长到 6,057,472 B，「exe 与上一里程碑逐字节相同」这条纪律到此作废，替代纪律是 74 份着色器逐字节不变 + 干净环境截图与构建树逐字节相同 + 内嵌 M1-08 链全绿。**无安装器**：范围外（MSI/Inno Setup、开始菜单、卸载、自动更新），包是「解压即用」，因此没有安装目录约定、没有 PATH 改动、没有卸载路径。**无签名**：Authenticode 与 SmartScreen 声誉都不做，DXIL 签名仍未解决（普查 0/37 带 `SIGN` part），D3D12 在关闭开发者模式的机器上可能拒绝加载未签名 DXIL——发布说明必须写「默认路径是 Vulkan」，并把显式切到 D3D12 当作可选项与已知限制。**干净机器不可得**：本机没有无开发环境的 Windows，也没有可用的干净 VM；能证明的是「不依赖开发环境的二进制」（零 DLL + 11 个系统 DLL 白名单）与「不依赖仓库」（仓库外解压 + 换工作目录 + 清 `SDL_*/VK_*/MR_*/VCPKG_*`），不能证明「只装 Windows 的机器上一切都齐」。**两处实施期细化**：图标复跑落在工作目录 `out/m4-04-pixel/mr-regen.ico`；缺失输入两臂补 `--frames 120`（冻结行没写帧数）。**同尺寸不同哈希**：同一源码两次干净构建得到两份 8,989,220 B 的 zip，sha256 分别 `0e31a1c0…`（手工验证期）与 `345552fd…`（门禁通过后复制进 `out/dist/` 的那份），差异来自 PE 链接时间戳——zip 的确定性只对同一构建承诺，门禁段 ④ 比的是同一次构建的两跑。（**2026-11-01 S3 后就地标注，本条记录不改写**：交付物里的 `src/app/mr.rc.in` 现居 `sample/app/mr.rc.in`、`src/app/main.cpp:850` 现居 `sample/app/main.cpp`（启动行 `logInfo` 今天 `:874`），`configure_file` 在 `CMakeLists.txt:335`；S3 逐字节搬迁没有推移行号。`out/m4-04-verify.sh` 不读源路径，因此不在 S3 的 6 份门禁清单里，包体白名单与重打包都不属于 S3 范围。）

41. CI 化（M4-05）：交付物是 `tools/ci_windows.sh`（唯一入口点，workflow 与本机门禁调同一条命令行）、`tools/ci_shader_census.py`（含 `--selftest`，stamp 只对 `.dxil` 比较）、`tools/check_ci_workflow.py`（35 条 workflow 文本不变量 + 12 条 `.gitattributes` 行尾断言，不依赖 PyYAML）、`.github/workflows/ci.yml`（`windows-latest` 单 job、`permissions: contents: read`、按分支取消旧跑、vcpkg 按 manifest baseline clone/bootstrap、`actions/cache@v4` 二进制缓存、失败上传 `out/ci-logs`）、`CMakeLists.txt:209-218` 的两份配置期派生文件、`.gitattributes` 的 6 条行尾规则与门禁 `out/m4-05-verify.sh`（六段、无 freeze 通道）。机制见 §5.32，逐项验收见清单「M4-05 CI 化验收快照」。**托管 runner 从未实测**：`.github/` 是本次新建、尚未推送，本里程碑只能证明「同一份脚本本机双配置全绿 + workflow 文件结构自检 + 六条负臂真的失败」，hosted 镜像的 VS 版本、vcpkg 全量构建耗时与二进制缓存命中都未验证；文档与 README 一律不写「CI 已通过」，首次推送后可能要做一次环境修补。**不是零构建改动**：冻结表允许的「两行 `file(WRITE)`」落在 `CMakeLists.txt:209-218`，产出 `<build>/shader-manifest.txt`（74 行）与 `<build>/ci-info.txt`（`slangc=`/`dxil_dll=`），纯派生物、不进包、不改任何编译/链接行；换来的是一条纪律——普查器与 `mr_dxil_validate` 都读登记表/真源，不重新实现 CMake 的命名规则、不 glob 目录、不猜 vcpkg 布局（§12 第 34 条 ③ 的教训）。**额外产物的口径是 0..4**：未登记的 `.dxil/.spv` 只报告不失败，本机 release 构建树有 4 份退役 `ibl_env.*`（`extra=4`）、本机 debug 构建树一份没有（`extra=0`）、全新 checkout 也是 0；门禁段 ⑤ 因此断言「unknown=0」而不是 `extra` 的定值。**检查器不是 YAML 解析器**：它证明的是「该有的一样不少、不该有的一样没有」，不证明 YAML 语义，也不保证 GitHub 的解析结果；`ubuntu-`/`macos-` 是禁止串，M4-02/03 接入时改的是这条断言本身。**两处实施期修正**：① 冻结行的「stamp 不早于任何产物」是笔误，stamp 的依赖只有 37 个 `.dxil`，`.spv` 可以晚于它生成（首跑实测 stamp 13:07:16、`.spv` 13:07:24，census 误报 `stale=1` 并退出 1），判据改为只对 `.dxil` 比较并在冻结行就地标注；② `bash -n a.sh b.sh` 只解析第一个文件，门禁最初的「一个命令查两个脚本」是判据空转，改为逐文件循环。**没做的**：Linux/macOS job（M4-02/03）、GitHub 分支保护与必需检查（仓库设置，作者动作）、CI 出包（M4-04 的 range-out）、CI 重跑声明门禁（M4-06 的 range-out）、任何 GPU 臂。〔M4-02（2026-10-29）supersede 第一条：Linux job 已接入（`ubuntu-24.04`），检查器 35→60 条且 `ubuntu-` 移出禁止串；macOS 仍留 M4-03。见 §5.34 与 §12 第 43 条。〕

42. 文档与发布说明（M4-08）：交付物是 `docs/release-notes.md`（「发布物」七键表、运行要求、构建与验证入口、能力清单、性能基线引用、资产规范、已知限制与许可去向）、`tools/check_docs.py`（纯标准库，六条判据 + `--selftest` 四类注入失败 + `--root`/`--mr` 覆盖）与门禁 `out/m4-08-verify.sh`（四段，无 freeze 通道）；根 README 的「文档」与 `docs/README.md` 的「文档索引」都链到发布说明。机制见 §5.33，逐项验收见清单「M4-08 文档与发布说明验收快照」。**与冻结设计的偏离**：① 冻结行 ⑤ 要求六份文档禁止绝对路径，但既有文档里**已经有 5 处有意的机器路径**（构建文档的「本机环境」表与 §2 补充说明、清单里 M4-09/M4-05 两条实测块与一条普查脚本路径），删掉等于改历史证据；实现改为**不新增**：`MACHINE_PATH_ALLOWED` 按「文件 → 字面路径 → 次数」钉住这 5 处，多一处、换路径或在发布说明里出现即失败（清单的实施期更正块记录了这场改写；更正块自身一度重复了三条路径、被检查器当场抓住，最后改成只描述位置不写字面值）。② 冻结行说「六份 Markdown」，实际扫描面是 `docs/` 6 份加根 README 共 7 份。③ CLI 真源是 `mr.exe --help` 的 **70** 个选项，README「主要 CLI」表是 **69** 个不同 flag（`--help` 自身不在表里），冻结行「每个 flag 都出现在帮助里」按表→帮助的单项蕴含落地，反向覆盖不做。④ 检查器默认读 `out/build/x64-release/bin/mr.exe`（冻结行没写路径，`out/build-release/` 并不存在），可 `--mr` 覆盖。⑤ 三个外部负臂用 `--root` 在临时副本上跑并断言「恰好 1 条 FAIL」——多于一条说明夹具复制不全、臂失去判据意义；`--selftest` 用同一套函数在进程内覆盖四类失败。⑥ 发布说明不装进 zip：那会改变 M4-04 冻结的 134 份与哈希，属作者决定，本里程碑不动安装规则。**没做的**：`--version` CLI、`mr` 自有许可证选择、Linux/macOS 文档（M4-02/03）、托管 CI 首跑。

43. Linux 支持（M4-02）：交付物是表 1 的 7 处可移植性修复、`vcpkg.json` 的两条 platform 限定 `sdl3`（无版本钉）、`CMakePresets.json` 的 `linux-base` + `x64-linux-{debug,release}`、`tools/ci_linux.sh`、`tools/ci_shader_census.py --no-stamp`、两 job 的 `.github/workflows/ci.yml` 与 60 条检查器、门禁 `out/m4-02-verify.sh`（五段）与 `out/m4-02-linux-arm.sh`，以及 Linux 像素基线 `out/m4-02-linux-baseline.txt`（md5 `101ce95b37d1dc7d5b824375f79f121d`、3,686,538 B、1280×720、`llvmpipe (LLVM 17.0.6, 256 bits)`）。机制见 §5.34，验收见清单「M4-02 Linux 支持验收快照」。**实施期发现与偏离**：① `slangc` 的 HINTS 改为随 `MR_HOST_TRIPLET`（WIN32→`x64-windows`，否则取 target triplet），WSL 臂另经 `VCPKG_HOST_TRIPLET`/`VCPKG_OVERLAY_TRIPLETS` 指本机 `x64-linux-mr`；`MR_CI_LOG_DIR`/`MR_CI_BUILD_ROOT`/`MR_CI_CMAKE_ARGS` 是 `tools/ci_linux.sh` 的注入口，只有本机门禁使用，workflow 不传。② **跨平台像素不逐字节比较**：Linux 只与自己的 lavapipe 基线比，Windows 基线（D3D12）一个字节没动；Mesa/LLVM 升级是重冻事件。③ **Wayland 未实测**：WSLg 与 Xvfb 只覆盖 X11 路径，真实桌面 compositor 与 Wayland 会话没有判据。④ **vcpkg 版本解析不对称**：Linux 闭包 13 包是 Windows 14 包减 `directx-dxc`，版本逐个相同；`directx-dxc` 的 platform 限定是冻结之后补的，Windows 闭包不变由门禁段②③⑤背书。⑤ **失败加载的退出码与冻结行相反**：冻结写 0，实测 1（M3-04 的失败分类生效），判据改为以两行 `ERROR:` 文本为准、退出码钉 1。⑥ **日志 sink 的两个边界**：文件行 255 字节截断（`kRecentLogLineSize=256`）使 WSL 长路径丢掉 `No such file or directory`，大小写臂改读 stdout 的完整行；sink 跨会话追加使计数类判据必须先删日志（门禁段 3 的 registry 行数也从 1 修正为 2，每跑两行：swap 提示 + 退出汇总）。⑦ **干净构建让 4 份退役 `ibl_env.*` 消失**：门禁段②的 `rm -rf out/build/x64-release out/build/x64-debug` 之后，M3-10/M3-11 的产物判据按「只允许这 4 个名字缺席」放行并打印 `retired_removed:4`，其他新增/缺失/变化仍致命；`out/m3-10-verify.sh` 与 `out/m3-11-verify.sh` 就地修谓词并写注释，两个历史快照不重写。同一放行谓词（只认 `ibl_env.frag/vert.{dxil,spv}` 这 4 个名字缺席，其余新增/缺失/变化仍致命，冻结快照一律不回写）随后补到所有读 76/78 行快照的产物段，五处门禁整跑复绿：`out/m3-09-verify-2026-10-29.log` 退出码 0、打印 `retired_removed:4`、末行 md5 与历史相同（`ffde1f1d727b90d32f59f931f5b89eae *out/m3-09-regress/n-lod-m0.bmp`）；`out/m4-07-verify-run5-pass.log` 末行 `M4-07 verify: PASS`、产物段打印 `retired : ibl_env.frag.dxil ibl_env.frag.spv ibl_env.vert.dxil ibl_env.vert.spv` 与 `snapshot not recorded`（「4/4 退休产物都在才回写快照」守卫仍在，78 行冻结快照未被 74 行树覆盖）；`out/m4-06-verify-2026-10-29.log` 末行 `M4-06 verify: PASS`、同样打印 `retired : …` 与 `snapshot not recorded: only 0/4 retired ibl_env.* products present`；`out/m4-01-verify-2026-10-29-run3-pass.log` 末行 `M4-01 verify: PASS`、SPIR-V 普查打印 `retired rows: 2 absent (ibl_env.frag.spv, ibl_env.vert.spv)`（`out/m4-01-spv-census.py` 只对这两行放行，39 行期望表不重写）、md5 两半均 `current 37 … 39, changed 0, retired 2`、内嵌 M1-08 与直跑 M3-09 均退出 0；`out/m4-09-verify-2026-10-29-run2-pass.log` 末行 `M4-09 verify: PASS`、md5 两半同上、内嵌 M1-08 与直跑 M3-09 均退出 0、`runtime pin table reproduced exactly`（链内 288 条 `GPU driver: direct3d12`、`vulkan` 0 条）。审计后确认**不需要**放行谓词的两处：`out/m4-05-verify.sh` 段⑤按 manifest 的 74 个注册产物去 78 行快照按名字比（`snapshot lines: 78, registered products: 74, changed: 0, missing: 0`），未注册产物只允许这 4 个名字且 `unknown=0`；`out/m3-08-verify.sh` 的 `out/shader-baseline-m3-05` 56 份里没有 `ibl_env`（4 条 `ibl*` 行全是现役 `ibl_filter`）。同一轮修复还含两处门禁加固：其一，静态钉表检查器的「启动」定义从「命令词必须是 exe」改为排除 `cmp/cp/echo/…` 的 `NON_LAUNCH` 规则（历史站点用的是 `try`/`timeout` 包装，旧定义会把它们当成非启动而漏检），并对三处确实不该钉的启动给出逐条一次性豁免（m4-04 两处 clean-room default 臂、m4-08 的 `--help` 冒烟；豁免用不满也失败），站点 115→114、盘存 39 文件 94 处不变，`out/m4-09-pin-check-2026-10-29-after.txt` 打印 `pin check: PASS` 与 `documented unpinned sites: 3 of 3 allowance(s) used`；其二，`out/m0-27-window.ps1` 的合成右键改为最多 3 次尝试（失败先释放右键，前台不在 mr 时重新聚焦再按下），判据不变、三次都失手仍致命——m4-01 run2 与 m4-09 run1 两次整门禁失败同是这个抖动：另一进程在聚焦与按下之间抢走前台，SDL 忽略该次按下、标题永远到不了 `(captured)`，单独复跑即过；硬化后单独复跑 `out/m0-27-window-2026-10-29-retry-verify.log` 0 次触发即 `M0-27 window verify: PASS`，m4-09 run2 链内触发 1 次（`capture attempt 1: foreground is not mr, refocusing`）后同样通过。⑧ WSL 的 `/mnt/e` 目录可能被重置，`slangc` 等下载物改为 SHA512 校验的缓存种子（`out/m4-02-spike/slang-fetch.log`），臂内不联网重下。**没做的**：托管 CI 首跑与首推后的环境修补（作者动作）、Wayland、Linux 性能/长稳预算、Linux 安装包、Linux 上的 DXIL。

44. macOS/Metal（M4-03）：交付物是 `CMakeLists.txt` 的 APPLE `metallib` 产物分支与配置期 `xcrun`/Metal 编译器探测（`:90-104`、`:150-165`）、`src/gpu/device.cpp` 的 `__APPLE__` METALLIB-only 请求与优先选择（`:137-140`、`:190-210`）、BC7 能力探测与回退 warning（`:220-226`）、`src/app/main.cpp:1015` 的 `ktx2 && supportsBc7()`、`CMakePresets.json` 的 `macos-base` + `arm64-macos-{debug,release}`、`vcpkg.json` 的 osx `sdl3` 条目、`tools/ci_macos.sh`、`out/m4-03-macos-arm.sh`、三 job 的 `.github/workflows/ci.yml` 与 81 条检查器、门禁 `out/m4-03-verify.sh`（四段）以及静态钉驱动规则里的 `metal`。**Windows 半边已实现**（`out/m4-03-verify-2026-10-31-pass.log` 末行 `M4-03 windows half: PASS`：两配置警告 0、`ctest` 5/5 ×2、76 份产物对 M5-04 快照 0 变化、Metal 前端 34/38 直编 + 4 条行主序反证、内嵌 M1-08 链 PASS），**真机未验证**：本机无 Apple 硬件，条目保持未勾选。机制见 §5.35，设计见清单「M4-03 macOS/Metal（实施前冻结）」，实施记录见清单「M4-03 Windows 半边实施记录」。**实施期发现与偏离**：① **Slang 2026.7.1 Metal 发射器限制**：`StructuredBuffer<float4x4>` + `-matrix-layout-column-major` 抛 E99997（`Unknown addressspace encountered`），恰好命中 `scene_skin`/`scene_skin_morph`/`shadow_skin`/`shadow_skin_morph` 四个顶点变体；4 条以行主序编译成功作反证，三行最小复现与「允许清单在 Slang 修复后必须失败」的断言钉在门禁段③；没有为它改着色器（Windows/Linux 76 份产物必须逐字节不变）。② **产物计数漂移**：冻结设计写 37 源/37 metallib，M5-03 新增 `transmission.frag` 后现树 38 源、Windows 76 份产物，Mac 目标 38 份 metallib，普查/检查器按 38 钉。③ **`--help` 冒烟的 argv 顺序**：`parseOptions()` 对 help 短路，`main()` 只在 `argv[1] == "--help"` 时返回 0（`src/app/main.cpp:836`），所以冒烟命令行是 `mr.exe --help --driver direct3d12`——`--driver` 字面量留在行上只为让 M4-09 的钉驱动检查计到一个钉住的启动点，不会被解析。④ **BC7 回退行在 Windows 上不可证**：本机 GTX 1650 探测 BC7 支持为 true，`KTX2: BC7 is not supported…` 只有 Apple Silicon 真机才看得到，Windows 侧只证明探测调用存在与 `ktx2 && supportsBc7()` 的合取。⑤ **钉驱动检查的 M5 期漂移**：`out/m4-09-pin-check.py` 的 `ANY_DRIVER_FILES` 由 `("m4-01",)` 扩到 `("m4-01","m4-03")`、新增 `POST_M4_09_FILES = ("m5-",)`；历史盘存保持 39 文件/94 站点（冻结设计行要求不变），活扫描 50 文件/145 站点/107 处 `direct3d12`、3/3 未钉允许量用满；改后整跑 `out/m4-09-verify.sh` 复绿（`out/m4-09-verify-2026-10-31-run2-pass.log`，末行 `M4-09 verify: PASS`）。⑥ **历史像素 1 LSB 漂移与 15 份基线重冻**：M4-03/M4-09 复跑暴露出 M5 期（着色器与管线变化 + 驱动）的 1 LSB 画面漂移，按 §12 第 33 条 ⑬ 先例保留旧字节并重冻——M3-09 4 份、M3-08 5 个不同 md5 共 6 行、M3-10 5 份，共 15 份文件；旧→新 md5 全表见清单「M4-03 Windows 半边实施记录」，旧字节分别保留为 `*.m3-09.bmp`、`out/m3-08-regress/preserved-m3-09/` 与 `*.m3-10.bmp`（1080p-street 另存 `.m3-11` 副本）；重冻后单独复跑 `out/m3-09-verify.sh` 打印 `baselines: 16/16 identical`、退出 0。⑦ **`out/m0-close-verify.sh` 的 6 处 37→38**：M5-03 把 DXIL 数从 37 变为 38 后，M0 收尾门禁里 6 处写死的 37 断言改成 38（历史日志不动）。⑧ **两半门禁不串联**：`out/m4-03-verify.sh` 不调用 Mac 臂，真机判据只在 `out/m4-03-macos-arm.sh`；Windows 半边不构成勾选依据。⑨ **没做的**：真机任何一行、Intel Mac/通用二进制、MoltenVK、安装包/签名/公证、macOS 性能与长稳、Metal 验证层文本判据、MSL-only 回退、托管 macOS runner 首跑（作者动作）。（**2026-11-01 S3 后就地标注，本条记录不改写**：本条引用的 `src/app/main.cpp:1015` 与 `:836` 现居 `sample/app/main.cpp`，对应语句今天是 BC7 门 `:1028` 与 `--help` 早退 `:848`——差值来自 M4-03 之后的里程碑编辑，S3 的逐字节搬迁推移行号为 0。`out/m4-03-verify.sh` 是 S3 改路径的 6 份门禁之一（`:58`），但真机臂判据与本条的未做清单不因迁移而减少一项：M4-03 仍未勾选。）
45. 材质着色扩展（M5-01）：交付物是 `src/asset/gltf.{h,cpp}` 的三个扩展解析与 required 白名单、`src/render/shader_types.h`/`shaders/include/mr_shared.slang` 的 320 B `SceneMaterialPS` 与 7 槽布局、`src/render/renderer.{h,cpp}` 的 specular/specularColor 默认纹理与 11 采样器绑定、`shaders/include/scene_shade.slang` 的 `fresnelSchlickF90`/`fresnelSchlickRoughnessF90`/`maxComponent`/`shadeDirectLightExtended`/unlit 早退与开关分支、`assets/models/material_shading_showcase.glb`、`tests/fixtures/material_shading_extensions.glb` 与六个 `material_bad_*` 负向夹具、`tests/test_gltf.cpp` 的 `testMaterialShadingExtensions`，以及新累积快照 `out/m5-01-shader-md5.txt` 与 `out/m5-01-shader-delta.txt`。机制见 §5.36，验收见清单「M5-01 材质着色扩展验收快照」。**与冻结设计的偏离**：① 原计划两条「扩展值不是对象」的负向夹具被删——tinygltf 在解析阶段就跳过非对象扩展值，夹具根本到不了导入器的类型校验分支，保留只会得到「加载成功」的假绿；六个负向夹具因此全部针对值域、数组形态、纹理索引与 UV 变换。② `shadow.frag` 的 DXIL 与 SPIR-V 也重编译：阴影片元只读 baseColor，逻辑没有任何变化，纯因共享的 `SceneMaterialPS` 从 224 B 涨到 320 B、字段偏移变化。md5 段的预期变化因此是六份（scene/oit/shadow × dxil/spv）而不是四份，六份旧→新哈希单独记录，任何第七份变化都算回归。③ 历史快门禁的 supersession 波及面从 M4-01 的 7 个扩到 13 个：`out/m3-07`/`m3-08`/`m3-09`/`m3-10`/`m3-11`/`m4-01`/`m4-02`/`m4-02-linux-arm`/`m4-04`/`m4-05`/`m4-06`/`m4-07`/`m4-09` 的产物查找改读 `out/m5-01-shader-md5.txt`（`m3-07` 的重钉名单同时从三份扩到四份，含 `tonemap`），历史快照文件一个字节不动；`out/m4-07-smoke.sh` 未改——它本来就断言 78 份现役产物、已被 M4-02 的干净树放行规则取代。④ `material_shading_extensions.glb` 把三种扩展同时写进 `extensionsRequired`，因此它既测着色字段也测白名单：去掉白名单这一行，夹具会按「必需扩展缺失」整份加载失败。⑤ 资产普查从 86 份增至 94 份（1 个 showcase + 7 个夹具）、18,860,736 B 增至 19,205,496 B，`docs/third-party-licenses.md` 与 `tools/check_licenses.py` 同批更新；M4-04 的 134 文件冻结包**不重打包**（作者决定），未来按新资产表出包时会变成 135 份。⑥ `unlit` 与 ior/specular 并存按规范以 unlit 为准并 warning，而不是加载失败——这与「required 不支持才失败」的政策一致。

46. 材质层扩展（M5-02）：交付物是 `src/asset/gltf.{h,cpp}` 的四扩展解析、值域校验与 required 白名单、`src/render/shader_types.h`/`shaders/include/mr_shared.slang` 的 544 B `SceneMaterialPS`/12 槽布局与 bit3..6、`src/render/renderer.{h,cpp}` 的五个新默认纹理槽（7..11）、shadow@12/IBL@13..15 与 16 采样器绑定、`shaders/include/scene_shade.slang` 的 `shadeSceneLayered` 与四个层瓣、`assets/models/material_layers_showcase.glb`、`tests/fixtures/material_layers_extensions.glb` 与 10 个 `material_bad_*` 负向夹具、`tests/test_gltf.cpp` 的 `testMaterialLayers`、`out/m4-01-spv-expected.txt` 的两行就地更新、新累积快照 `out/m5-02-shader-md5.txt` 与 `out/m5-02-shader-delta.txt`，以及门禁 `out/m5-02-verify.sh`（七段、无 freeze 通道）。机制见 §5.37，验收见清单「M5-02 材质层扩展验收快照」。**实施期发现与偏离**：① **D3D12 的 1 像素回归与拆分实现**：把四层语句内联进 `shadeScene` 后，`pbr` 的 D3D12 冻结基线在 (645,342) 差 1 个像素（蓝通道 +1 LSB），根因是驱动对等价 FMA/调度顺序敏感，而不是逻辑错误。最终把层着色整体搬进独立函数 `shadeSceneLayered`，`shadeScene` 保留 M5-01 原体、只在 `extensionFlags` 之后加路由分支；`[noinline]` 方案被 dxc 拒绝（`<2 x float>` 非法指令类型），内联调用仍会复现 1 像素差。两个路由点（`extensionFlags` 后 / unlit 后）实测均 0 像素，取前者。② **m5-01 门禁的静态不变量改成累积口径**：7 槽/320 B/11 采样器不再成立，改为断言 12/544/16 与 bit3..6；m5-01 的 delta 段改为「六行名字不变、旧哈希 ≠ 新哈希、其余 72 行相同」。③ **14 个读 m5-01 快照的门禁改读 m5-02 快照**（`m3-07`/`m3-08`/`m3-09`/`m3-10`/`m3-11`/`m4-01`/`m4-02`/`m4-02-linux-arm`/`m4-04`/`m4-05`/`m4-06`/`m4-07`/`m4-09`/`m5-01`），历史快照文件不动；m5-01 快照与 delta 保留为历史记录。④ **A/B 资产是门禁期生成的临时 GLB**：18 份在 `out/m5-02-verify/ab-assets`（plain + 4 扩展 × off/flat/textured/on + allzero），不进仓库、不进资产普查；资产普查从 94 份增至 106 份 / 19,205,496→19,745,336 B，只来自 1 个 showcase + 1 个正夹具 + 10 个负向夹具。A/B 相机固定 yaw 0 / pitch −10 / zoom 0.6，allzero 同时挂上全部八张图（五张受支持 + 三张省略）并四项因子全零。⑤ **只重本机 Vulkan/D3D12**：Linux（WSL2）未重跑，macOS/Metal 仍无硬件（M4-03 冻结）。**没做的**：三张省略贴图、各向异性 IBL、多次散射补偿、UV1、per-instance 材质覆盖、透射/体积系列。

47. 透射材质（M5-03）：交付物是 `shaders/transmission.slang`（仅片元，产物 `transmission.frag.{dxil,spv}`）、`src/render/shader_types.h` 的 176 B `TransmissionPS`/14 采样器常量与两槽 `MaterialBinding`（12 transmission、13 thickness）、`src/render/renderer.{h,cpp}` 的 `BatchPipeline::Transmission`（`kScenePipelineSlots` 24→32、8 条透射管线按需创建）、每帧槽 `sceneColorCopy` 与 pass 外 `SDL_BlitGPUTexture` 背景拷贝、`renderTransmissionPass`/`bindTransmissionResources` 与近→远不合并的透射桶、`src/asset/gltf.{h,cpp}` 的两扩展解析与四条 warning、`assets/models/material_transmission_showcase.glb`（9 材质，7 个带 transmission）、`tests/fixtures/material_transmission_extensions.glb`（8 材质）与 10 个 `material_bad_*` 负向夹具、`tests/test_gltf.cpp` 的 `testMaterialTransmission`、`out/m4-01-spv-expected.txt` 的 40 行（新增 transmission 行）、新累积快照 `out/m5-03-shader-md5.txt`（80 行）与 `out/m5-03-shader-delta.txt`（2 行），以及门禁 `out/m5-03-verify.sh`（七段、无 freeze 通道）。机制见 §5.38，验收见清单「M5-03 透射材质验收快照」。**与冻结设计的偏离/实施期发现**：① **独立片元着色器是唯一可行的形态**：16 采样器上限已被 scene.frag/oit.frag 用满（12 材质 + shadow@12 + IBL@13..15），透射还要背景色与两张扩展图，只能新建 14 采样器 + 4 UBO 的 `transmission.frag`；`transmission.slang` **有意复制** `scene_shade.slang` 的数学助手而不 include——共享头会改变 scene.frag 的预处理文本从而改变 DXIL，全部历史像素基线会作废。② **`SceneMaterialPS` 与所有既有 shader 一字节不动**：`uvTransformA/B[12]` 已满，透射/厚度两张图的 UV 变换因此放进 `TransmissionPS`；产物变化只有「新增 2 份」，门禁打印 `delta rows: 2` 与 `M5-02 -> M5-03: exactly transmission.frag.{dxil,spv} added, the other 78 rows identical`，这是「默认画面不变」在着色器层面的最强形式。③ **pass 组合的实测形态**：主通道在有透射批次时 MSAA 颜色用 `RESOLVE_AND_STORE`、深度 `STORE`；`EndRenderPass` 之后、透射 pass 之前做同尺寸 `hdrColor`→`sceneColorCopy` 的 blit（不在任何 pass 内）；透射 pass 回写 `msaaColor`（LOAD + `RESOLVE` 到 `hdrColor`）或 1× `hdrColor`（LOAD/STORE），深度 LOAD/LESS/写深度、`store_op` 按 OIT 开关取 STORE/DONT_CARE。`sceneColorCopy` 由 `transmissionEnabled_` 而非 `transmissionNeeded_` 决定是否分配——开启通道的空场景也要拷，`--no-transmission` 才不分配。④ **冻结行「单球 A/B（6 对）」是笔误**：那句话自己列了 7 对（`--no-transmission` 与「通道开 + factor 0 + 双图」各 0 像素，on/ior/thickness/volume/roughness 各 >0），实际按 7 对跑，结果 `2 zero-pixel pairs + 5 pixel-differing pairs`（on 309,630 px / maxd 114、ior 246,646 / 8、thickness 244,846 / 26、volume 308,633 / 37、roughness 149,338 / 66）；`--msaa 1` 臂单独跑、1280×720、3,686,538 B，不与 4× 比字节。⑤ **门禁段 ⑦ 从冻结的两项扩到三项**：同批跑 `check_ci_workflow`（workflow 文本不变量）——它守的是仓库形状而不是本里程碑机制，但本轮的文档与 CI 面同时变动，放进每次门禁比事后手工跑可靠。⑥ **历史门禁的指针与自相矛盾**：15 个脚本的产物查找改读 `out/m5-03-shader-md5.txt`（`m3-07`/`m3-08`/`m3-09`/`m3-10`/`m3-11`/`m4-01`/`m4-02`/`m4-02-linux-arm`/`m4-04`/`m4-05`/`m4-06`/`m4-07`/`m4-09`/`m5-01`/`m5-02`），历史快照文件不动；`m3-09` 的「新增产物」允许集从 2 个名字扩到 4 个（`cull.compute.*` 与 `transmission.frag.*`）；`m5-01`/`m5-02` 两门禁本轮本会**自相矛盾**——它们已改读 m5-03 快照，却仍把 transmission 两份当成「新增」，等于要求同一份快照里既有又没有；修法是「现役产物」段与 m5-03 快照精确相等（0 变化），「历史记录」段反向核对 m5-02 快照与 m5-03 快照恰好差 2 行。⑦ **资产与包**：普查 106→118 份（1 个 showcase + 1 个正夹具 + 10 个负向）、19,745,336→20,164,264 B，`docs/third-party-licenses.md` 与 `tools/check_licenses.py` 同批更新；A/B 的 12 份 GLB 是门禁期临时生成（`out/m5-03-verify/ab-assets`），不进仓库、不进普查；M4-04 的 134 文件冻结包**不重打包**（作者决定），未来按新资产表出包是 139 文件 / 30 份资产。⑧ **只重本机 Vulkan/D3D12**：12 条历史像素臂仍是两后端各六（Vulkan 对 `out/m4-09-pixel-baseline`、D3D12 对 `out/m3-06-baseline`）逐字节相同；Linux（WSL2）未重跑，macOS/Metal 仍无硬件（M4-03 冻结）。⑨ **能力边界按冻结的风险表落地**：BLEND 不进透射通道（OIT 处理 + import warning）、unlit 优先、volume 无 transmission 警告并忽略、四层扩展不参与透射着色（warning）；`--debug-view normals|material`、`--shadow-map-debug`、`--no-transmission` 任一成立时整条通道关闭、图元回落到不透明桶。**没做的**：`KHR_materials_diffuse_transmission`、`KHR_materials_dispersion`、多次散射/能量补偿、焦散与彩色阴影、背面厚度预通道、透射面之间的多层折射、OIT 表面参与折射、M5-02 四层在透射面上的叠加、UV1、per-instance 材质覆盖、Linux/macOS 运行。

48. 材质扩散透射与色散（M5-04）：交付物是 `shaders/transmission.slang` 的扩散/色散分支与 `TransmissionPS` 扩段、`src/render/shader_types.h` 的 272 B `TransmissionPS`（`diffuseParams@176`、`diffuseColor@192`、`diffuseUvA/B@208/224`、`diffuseColorUvA/B@240/256`）、16 采样器常量与两槽 `MaterialBinding`（14 diffuseTransmission、15 diffuseTransmissionColor）、`src/render/renderer.cpp` 的路由谓词与每批次 11+5 槽绑定、`src/asset/gltf.{h,cpp}` 的两扩展解析/值域校验/四条 warning、`assets/models/material_diffuse_transmission_showcase.glb`（9 材质）、`tests/fixtures/material_diffuse_transmission_extensions.glb`（8 材质）与 10 个 `material_bad_*` 负向夹具（8 个 diffuse + 2 个 dispersion）、`tests/test_gltf.cpp` 的 `testMaterialDiffuseTransmission`、`out/m4-01-spv-expected.txt` 的 transmission 行就地更新（16 个 combined + 4 个 UBO，仍 40 行）、新累积快照 `out/m5-04-shader-md5.txt`（80 行）与 `out/m5-04-shader-delta.txt`（2 行），以及门禁 `out/m5-04-verify.sh`（七段、无 freeze 通道）。机制见 §5.39，验收见清单「M5-04 材质扩散透射与色散验收快照」。**实施期发现与偏离**：① **采样器预算到此用尽**：`kTransmissionFragmentSamplers` 14→16、`kMaterialBindingSlots` 14→16，扩散两图占 9/10、背景色/阴影/IBL 顺移到 11/12/13..15；scene/OIT/shadow 的 16 槽布局一字节不动，因此透射片元此后**没有任何空余槽**，新增材质图必须先改架构（例如把 IBL 或在透射通道里不采样的四层拆走）。② **覆盖规则是解释性偏离**：规范没有规定 `KHR_materials_transmission` 与 `KHR_materials_diffuse_transmission` 并存时的优先级，实现取「有效镜面 transmission > 0 时整份材料走折射路径、扩散字段忽略并 warning 一次」——理由是同一条 `transmission.frag` 只有一组背景采样与一个整像素替换结果，两种透射同时生效需要两套能量分配模型，本轮不做；`unlit`/BLEND 同样 warning 并让扩散失效，`dispersion` 缺 transmission/volume 任一前置条件时 warning 并忽略。③ **产物只有两份移动**：产物流仍 76 份，相对 m5-03 快照只有 `transmission.frag.{dxil,spv}` 改变；`out/m5-04-shader-delta.txt` 记录两行旧→新哈希，门禁同时断言「移动集合 == 新增集合、其余 78 行逐字节相同」。④ **门禁演进防止自相矛盾**：16 个历史脚本的产物查找改读 `out/m5-04-shader-md5.txt`；`m5-03` 的 delta 段改读时代记录 `out/m5-03-shader-md5.txt`（用新哈希反向核对），静态断言改为累积口径（16 采样器 / 16 绑定槽 / 272 B / 13 个偏移）；`m5-01`/`m5-02` 把「现役产物」与「历史比较」拆开——现役段对 m5-04 快照 0 变化、历史段显式读 m5-03 快照（注释标「M5-04 supersession」）。⑤ **A/B 的 11 份 GLB 是门禁期临时生成**（`out/m5-04-verify/ab-assets`），不进仓库、不进普查；7 对比较是 3 对 0 像素（factor 0 + 双图、通道开但无 transmission 的扩散 vs plain、transmission 覆盖臂）+ 4 对非 0（diffuse-on 309,632 px / maxd 114、diffuse-color 305,712 / 53、diffuse-rough 256,916 / 94、dispersion-09 64,633 / 1），另跑 `--msaa 1` 臂（1280×720、3,686,538 B）。**色散的最大逐通道差只有 1 LSB**：64,633 个像素被移动说明分支真的生效，但 15 次采样 + 5 tap 十字把三通道的 IOR 差压到量化边缘，这是薄壁近似的真实观感而不是判据注水。⑥ **历史像素臂只重本机两后端**：12 条（Vulkan 6 对 `out/m4-09-pixel-baseline`、D3D12 6 对 `out/m3-06-baseline`）逐字节相同；showcase 两后端 1280×720；Linux（WSL2）未重跑、macOS/Metal 仍无硬件（M4-03 冻结）。⑦ **资产与包**：普查 118→130 份、20,164,264→20,628,036 B（+1 showcase、+1 正夹具、+10 负向夹具），`docs/third-party-licenses.md` 与 `tools/check_licenses.py` 同批更新；M4-04 的 134 文件冻结包**不重打包**（作者决定），未来按新资产表出包是 140 文件 / 31 份资产（76 份现役着色器 + 31 份资产）。**没做的**：多次散射/能量补偿、逐通道体积光程、焦散与彩色阴影、背面厚度预通道、透射面之间多层折射、OIT 表面参与、M5-02 四层在透射/扩散面上的叠加、UV1、per-instance 材质覆盖、Linux/macOS 运行。

49. 量化网格导入（M5-05）：交付物是 `src/asset/gltf.{h,cpp}` 的 `KHR_mesh_quantization` 白名单、`QuantizationContext`（`declared = extensionsUsed ∪ extensionsRequired`）、按（属性, componentType, normalized, declared）判真的类型表与 `validatePrimitiveAttributeTypes`（在几何缓存命中之前调用）、morph 增量的 `decode(raw)` 化与 `morphAccessorUsable` 的量化分支、Draco 的 FLOAT-only 守卫、导入摘要一行、`assets/models/quantized_showcase.glb` 与浮点孪生 `quantized_showcase_float.glb`、`tests/fixtures/quantized_{attributes,required,used_only}.glb` 三个正向夹具、`quantized_bad_{position_type,normal,tangent,texcoord,color,morph_position,morph_normal}.glb` + `quantized_missing_declaration.glb` + `quantized_draco.glb` 九个负向夹具、`tests/test_gltf.cpp` 的 `testMeshQuantization`，以及门禁 `out/m5-05-verify.sh`（六段、无 freeze 通道）。机制见 §5.40，验收见清单「M5-05 量化网格导入验收快照」。**实施期发现与偏离**：① **used-only 是解释性偏离**：规范原文要求用量化属性的文件必须把扩展列入 `extensionsRequired`（「the extension is not optional」），实现按 `declared = used ∪ required` 判定、只在 used 声明时接受并 warning 一次——与 required 白名单的严格失败并存；完全未声明却在基属性上出现量化类型仍加载失败并点名缺失扩展。② **一半是收紧**：NORMAL/TANGENT/TEXCOORD_0/COLOR_0 过去完全不校验、morph 增量强制 FLOAT，本项把五类基属性收敛成一张表，过去「碰巧能加载」的非法类型组合从此失败——错误点名属性与缺失扩展，属有意为之；校验放在 `geometry.find(key)` 之前，共享 mesh 被多节点引用时不会因为缓存命中跳过。③ **morph 负向夹具是「加载成功 + 丢目标」**：`quantized_bad_morph_position.glb`（USHORT 归一化）与 `quantized_bad_morph_normal.glb`（SHORT 非归一化）不触发加载失败，而是按 M3-03 既有回退只丢该目标/属性并保留权重槽，与基属性的硬失败形成对照，测试分别断言。④ **零着色器改动**：不改 `shaders/`、不改 `src/render/`、不改 `main.cpp`，76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化、SPIR-V 普查 40 行与 2 条退役行不变、管线槽 32、`mr_add_shader_variant` 仍 38 处、无新 CLI；门禁静态段用「`src/render`/`shaders` 不出现 quantization 字样」钉死这条边界。⑤ **资产与包**：普查 130→144 份、20,628,036→20,796,676 B（+2 showcase、+3 正向、+9 负向），`docs/third-party-licenses.md` 与 `tools/check_licenses.py` 同批更新；M4-04 的 134 文件冻结包**不重打包**（作者决定），未来按新资产表出包是 142 文件 / 33 份资产。⑥ **只重本机 Vulkan/D3D12**：12 条历史像素臂仍是两后端各六（Vulkan 对 `out/m4-09-pixel-baseline`、D3D12 对 `out/m3-06-baseline`）逐字节相同；Linux（WSL2）未重跑、macOS/Metal 仍无硬件（M4-03 冻结）。**没做的**：UV1、`EXT_meshopt_compression`、量化 COLOR/WEIGHTS（规范未扩展）、`_CUSTOM` 属性的量化、编码端、非 4 字节对齐校验、Draco 与量化 accessor 的组合、量化误差的可见性补偿。

50. KHR_materials_variants 材质变体（M5-06）：交付物是 `src/asset/gltf.{h,cpp}` 的 `VariantContext`/`parseVariantNames`/`resolveVariantSelection`/`applyVariantMappings`（在节点遍历之前改写解析模型的 `primitive.material`）、`Scene::variants`/`selectedVariant` 与 `LoadOptions.variant`、`AssetKey` 与元数据估算对变体名表的折叠、`RendererConfig::variant` 直传（三处）、`--variant NAME|N` CLI 与帮助行、`assets/models/material_variants_showcase.glb`（73,820 B）、`tests/fixtures/material_variants.glb`/`material_variants_duplicate.glb` 与 5 个 `material_bad_variants_*` 负向夹具、`tests/test_gltf.cpp` 的 `testMaterialVariants`、`tests/test_registry.cpp` 的键断言，以及门禁 `out/m5-06-verify.sh`（六段、无 freeze 通道）。机制见 §5.41，验收见清单「M5-06 KHR_materials_variants 材质变体验收快照」。**实施期发现与偏离**：① **重映射点是解析模型而非 Scene**：选中变体在 `traverseNode` 之前把 `model.meshes[*].primitives[*].material` 改写成映射材质，Draco/LOD/morph/蒙皮四条路径与几何缓存因此零改动地共用同一结果；`scene.materials` 表不复制不重排，`drawable.material/doubleSided/alphaMode` 全部按既有派生逻辑跟随（单测钉住 Green 变体下 MASK+双面材质同时生效）。② **校验与选择解耦是解释性取向**：5 个负向夹具在**未选择**任何变体时也整份失败并点名 `mesh[i] primitive[j]`，与 M5-05 的基属性硬失败一致——坏映射是资产缺陷而不是选择缺陷；名称重复只 warning 且按名字选择取第一个、mapping 内重复索引去重并 warning，这两条规范未规定、登记为解释性选择。③ **选择语法**：先按名字精确匹配（不 trim、大小写敏感）、失败再按全数字下标；`--variant 9` 的错误也走「名字未找到」同一条消息并列出全部 `'Name' (i)`，不做下标越界的专门措辞。`--variant` 用在无该扩展的资产上整份失败（`quantized_required.glb` + `--variant Default` 单测钉住）。④ **注册表键与元数据**：变体字符串折进 `AssetKey` 的 id，同时 `vectorBytes(scene.variants)` 计入元数据估算（变体名不是可选缓存内容而是条目身份的一部分）；同一文件的不同选择是不同条目，命中路径照旧。⑤ **一个静态不变量的收紧**：门禁断言 `src/render`/`shaders` 不出现 `khr_materials_variants` 字样，实施期该断言抓到 `RendererConfig::variant` 注释里的一行扩展名——注释改写为「Material variant selection by name or 0-based index」以保住「渲染层与着色器对扩展一无所知」这条边界，行为零变化；另有三处门禁 needle 与源码字符串形状不符（前导引号、尾随逗号），只改门禁不改产品。⑥ **像素差异的形态**：两变体在不选择基线上的差异像素数完全相同（各 5,815 px、0.631%）是预期——被映射的三个图元（两球 + 立方体）在两种变体下都换成另一个材质，地面与背板无映射故不变；`Default` 把这些图元映回核心材质，因此与不选择逐字节相同，这条「默认变体 = 无选择」是生成约定（与 M5-05 的孪生约定同类）。⑦ **资产与包**：普查 144→152 份、20,796,676→20,892,084 B（+1 showcase、+2 正向、+5 负向），`docs/third-party-licenses.md` 与 `tools/check_licenses.py` 同批更新；M4-04 的 134 文件冻结包**不重打包**（作者决定），未来按新资产表出包是 143 文件 / 34 份资产（76 份现役着色器 + 34 份资产）。⑧ **只重本机 Vulkan/D3D12**：12 条历史像素臂仍是两后端各六（Vulkan 对 `out/m4-09-pixel-baseline`、D3D12 对 `out/m3-06-baseline`）逐字节相同；Linux（WSL2）未重跑、macOS/Metal 仍无硬件（M4-03 冻结）。**没做的**：运行期热切换与变体 UI/热键、变体级纹理/采样器覆盖（规范只换材质索引）、把变体清单导出给脚本（无 JSON 输出）、`KHR_materials_variants` 编码端、变体与 `--no-lod`/`--no-draco` 之外加载选项的正交性证明。

51. Forward+ 2D 分簇 P1（M6-01）：交付物是 `src/render/cluster.{h,cpp}`（`Params` 16 B / `Light` 80 B / `View` 80 B 的 `static_assert`、`selectClusteredLights`、`packTileCount`、`projectedPixelBounds`、`buildTileSets`、`buildTileLists`、`runClusterProbe`）、`shaders/cluster_build.slang`、`--cluster-probe`、`tests/test_render.cpp` 的 `testClusterMath`，以及 `camera.h` 的 `nearPlane()` 与 `renderer.h` 的 `lightScale()` 两个只读访问器；`CMakeLists.txt` 注册 1 个 compute 变体，两配置零警告、CTest 5/5 ×2。**与冻结设计的偏离**：① 新增 compute-only `ClusterView` UBO 80 B（projection + viewport 宽/高/近平面/保留）绑 `b0, space2`——冻结的 compute 绑定行只有 lights/params 与 counts/indices，没有投影数据，而 tangent-cone 的屏幕 AABB 必须知道投影矩阵与视口；片元侧 `t16..t19, space2` 不动，这是 P1 唯一的布局增补。② 探针判据把「精确集本身超过 64」的溢出 tile 单独记为 `saturated` 而不失败：stored 只可能容纳前 64 个精确命中，要求精确集全部出现物理上不可满足；非溢出 tile 仍要求 exact ⊆ stored，且所有 stored ⊆ 保守集、严格升序。③ 产物计数是阶段值：P1 变体 38→39、产物 76→78（`cluster_build.compute` 两份），P2 才到 42/84；`out/m5-04-shader-md5.txt` 的 76 条现役行逐字节不变、4 条退役 `ibl_env` 行按惯例缺席，`ci_shader_census.py` 与 `ci_linux.sh`/`ci_macos.sh` 的期望同步为 78/39/39，管线槽、FP 片元变体、SPIR-V 期望表 40 行均未动。④ 探针沿用当前离屏目标尺寸，取景后钉 `setOrbitView(35, −22, 1)` 与 `seekAnimation(0)`；证据为 1920×1080、`lights_showcase.glb` 三跑 `tiles 8160, overflow 0, mismatches 0`。**P1 证据**：`out/build-m6-01-p1-{release,debug}.log` 0 警告、`out/ctest-m6-01-p1-{release,debug}.log` 5/5、`out/m6-01-p1-probe/{vulkan-release,d3d12-release,d3d12-debug}.log` 全绿、`census.log` PASS；`md5-check.log` 76 OK + 4 条退役缺失、`new-products.txt` 记录两份新哈希。P1 不改默认渲染路径、不接片元、不加激活开关。**P2 实施期发现与偏离（2026-10-31）**：① **三个 FP 入口是薄包装**：`scene_fp`/`oit_fp`/`transmission_fp` 各只 `#define MR_FORWARD_PLUS 1` 后包含原 `.slang`，分簇绑定、tile 索引与循环集中在 `include/cluster_shade.slang` 与 `scene_shade.slang` 的守卫内；旧 38 变体 / 76 份产物的预处理文本与字节码不变，新增 8 份产品后 42/84，CI 普查同步为 84/42/42（含 `ci_linux.sh`、`ci_macos.sh` 与三个 census 自检夹具），SPIR-V 期望表 40→44 行。② **管线家族是编译期等长数组**：`kForwardPlusPipelineBase = 32`、总槽 64，`scenePipelineSlot` 按 `forwardPlus` 加基址，缓存键含片元着色器指针，`createScenePipeline(..., forwardPlus, ...)` 只为当前家族创建；旧索引语义、顶点变体、阴影/OIT/透射绑定一字未动。③ **灯池拆分修掉了一处 `--light-scale` 遗漏**：全局池的候选在 `prepareLights` 里已预乘 `lightScale_`，而分簇缓冲直接读 `scene_.lights`，`recordClusterBuild` 必须再次乘 `lightScale_`；证据是 `--light-scale 0.5` 下 FP 与 legacy 截图仍逐字节相同、与 scale 1.0 不同。④ **异步引导会先建旧家族**：装配在灯尚未导入时先按 legacy 创建管线，灯集合确定后切到 FP 家族，首次 draw 才编译 6 条 FP 管线，造成约 0.68–1.8 s 的首帧停顿；P2 不改异步顺序，登记为启动期开销，P3 再评估预热。⑤ **激活理由与池口径**：`Forward+` 行固定前缀，auto 在“非 key 候选 >8 且分簇池非空”时开；强制开但分簇池为空时仍走旧循环并打印原因。`--pass-timings` 增至 9 段（新增 `cluster`，实际记录点在阴影通道之后）。常驻账本新增 `clusters` 分类，缓冲在首帧按离屏尺寸分配（1280×720 为 0.91 MiB/帧、双缓冲 1.82 MiB）。⑥ **P2 证据**：`out/m6-01-p2-build-{release,debug}.log` 0 警告、`out/ctest-m6-01-p2-{release,debug}.log` 5/5 ×2；`out/m6-01-p2-smoke/` 下 DXIL 42/42、census 84/42/42、SPIR-V 44 行 PASS、76 旧 + 8 新产物核对、两后端 `Forward+` 三态诊断、FP/legacy 双曝光截图逐字节、`--cluster-probe` 两后端 `tiles 3600, overflow 0, mismatches 0`、12 条历史像素臂逐字节、FP Debug 两后端 0 `Validation Error`；cluster pass CPU 提交均值 Vulkan 0.028 ms / D3D12 0.045 ms（可见窗口 90 帧）。**P3 收口与门禁（2026-10-31）**：P3-1 只新增 4 份 GLB、既有 152 份资产 md5 0 变化；P3-2 给探针加用户位姿分支并把溢出臂钉为 `--camera-zoom 10`；P3-4 重钉 88 行快照（84 现役 + 4 退役）与 8 行 delta 后跑通六段门禁，末行 `M6-01 verify: PASS`。**实施期发现**：本机 SDL/Vulkan 在 `--hidden` 下把窗口报为最小化并跳过全部帧（`Benchmark produced no samples`），1080p 性能臂必须用可见窗口；门禁第 1 跑沿用 `--hidden` 因此失败，改可见窗口后第 2 跑通过，两份日志归档为 `out/m6-01-verify-2026-10-31-run1-fail.log` 与 `...-run2-pass.log`。最终数字：benchmark GPU 提交中位 2.68 ms（Vulkan）/2.15 ms（D3D12）≤4.0 ms；cluster pass CPU mean 0.074/0.054 ms、median 0.079/0.044 ms、max 0.525/0.190 ms（预算 mean/median ≤0.3 ms）。**P3-6 预热评估（2026-10-31，收口后补做）**：兑现 P2 的「P3 再评估预热」。证据在 `out/m6-01-prewarm-eval/`（`run.sh` 与每臂日志/`wall.txt`），二进制为 P3-4 同一份 Release。冷缓存首遭遇（P3-3 记录）`scale_block --forward-plus` 的 `Swap split` 中 `pipelines and bindings` 为 1,058.09 ms（D3D12）/1,781.93 ms（Vulkan），legacy 仅 23.45/18.78 ms；透射 FP 283.56/954.12 ms；静态 256 灯 showcase 13.59–31.34 ms；8 灯孪生 FP 比 legacy 多 8.45–10.86 ms。驱动缓存命中后复测中位 `scale_block` FP 21.67/12.51 ms vs legacy 15.81/7.61 ms、twin8 FP 8.16/5.23 vs 1.38/0.43、showcase 6.03/4.15 ms；进程墙钟 FP 2.81–3.31 s、legacy 2.90–3.30 s，无 FP 惩罚。结论：那 1–2 s 是驱动首次编译并缓存 FP 家族的一次性成本，不是每次换场景的成本；**预热未实现**，登记为启动期成本。理由：SDL_gpu 3.4.14 只有同步 `SDL_CreateGPUGraphicsPipeline`、无异步管线编译或管线缓存 API；FP 激活只有在灯解码后才知道，而异步引导发生在此之前；无条件预建会让 ≤8 灯默认场景多建 16 条管线，违反「默认路径不变」。未来方向：在异步装载窗口内判定激活并按需重叠创建，或压缩 FP 家族变体数，任何方案都必须保持默认场景零额外成本与像素不变。

52. libmr C ABI 设计冻结（M7-00，2026-11-01）：本轮只写文档，`src/`、`shaders/`、`tests/`、`assets/`、`CMakeLists.txt` 与 `include/`、`sample/` 一字未动；九项参数由作者拍板并落进清单「M7-00」表 0，机制与约束见 §5.43。**冻结期实测到的约束（都是磁盘真源，不是推测）**：① `SDL3::SDL3` 以 PUBLIC 链接进 `mr_core`（`CMakeLists.txt:317`）且 `target_include_directories(mr_core PUBLIC src)`（`:316`），所以公开面必须是另一棵树；根 `include/` 与 `sample/` 现在都是空目录、可直接当落点（§3 那句「旧模板残留」已就地标注）。② M4-04 的发布合同（静态 CRT + 零 DLL + 白名单 134 文件）被 `tools/check_docs.py:38` 的 `FROZEN` 表钉死，因此 spike 的 `mr.dll` 只进构建树、不进包；「是否需要独立 SDK 制品」登记为清单开放项 11。③ 装载期定型（`renderer.cpp:3641`/`:859`/`:5662`/`:1567`/`:6678`，运行期只有 `requestModelLoad`（`:4721`）的整场景替换、没有 append/merge）意味着写侧世界 API 在 M7-02/M7-03 之前无法真实现，spike 因此只切 3 个函数、全表面随 M8。④ 64 个管线槽是编译期常量（`renderer.h:423`）加 SDL_gpu 只有同步创建、FP 家族冷缓存首建 1,058/1,782 ms（§5.42 的 P3-6 条），所以 ABI 把「变体集合只在装载窗口变化」写成硬规则。⑤ 移动 `src/app` 会打到 6 份门禁（`out/m4-03/m5-03/m5-04/m5-05/m5-06/m6-01-verify.sh` 里读 `src/app/main.cpp` 的那一行）与 21 处文档行级引用，是本轮识别出的唯一路径性回归面；新 `mr_capi` CTest 目标会把 `add_test(` 从 5 抬到 6，release-notes「单元测试」行需同批重钉。⑥ 决定不做的事已写进 §5.43 的「明确不承诺」：C++/COM 式插件 ABI、SDL 转 PRIVATE、脚本 VM、物理实现本身、把 CLI 改写成 C API 宿主（74 个 flag、94 处 `--driver direct3d12` 启动点、日志行形状是门禁契约）。**未决**：M7 组合形态 A/B/C（开放项 10）、ABI 制品分发（开放项 11）、物理开关命名与 Jolt 是否进 manifest（开放项 12）。（**同日 S1 落地追加，2026-11-01**：作者指令「按 S1 落 include/mr/mr.h + SHARED 目标」，实施的是拆分之一 S1，上面「本轮只写文档」那句仍是冻结那一轮的事实、保留原样。新增面只有 4 个文件加 `CMakeLists.txt` 一段：`include/mr/mr.h`、`include/mr/mr_version.h.in`、`src/api/capi.cpp`、`sample/api/host.c`，构建出 `out/build/x64-<cfg>/abi/{mr.dll,mr.lib,mr_api_host.exe,shaders/}`。偏离冻结文本的地方都有理由且写进清单「S1 实施快照」的 8 条：制品落 `abi/` 而非 `bin/`（保住 M4-06 零 DLL 与 M4-04 的 134 文件白名单）、`mr_interop.h` 与数学 POD 未创建（spike 表面用不到，「预留即空着」）、门面只 `SDL_PumpEvents()` 不做事件 dequeue（`mr_create_attached`/`mr_notify_*` 是 M8 表面）、ABI 路径不接 incident 块与 `--log-file`。实测判据：两配置 `warning lines=0`、CTest 5/5、census `84 = 42 .dxil + 42 .spv` 0 变化、dxil validator 42 容器、`mr.exe --help` 冒烟；可见窗口 D3D12 60 帧（Release/Debug）与默认 Vulkan 30 帧都退出码 0 且 `GPU resource ledger: 0 live`、`created == released`；失败臂证明错误模型：`--driver nomches` 让 `mr_create` 返回 NULL、`mr_get_last_error` 拿到既有形状的 `GPU initialization failed: Could not create a GPU device. …`，日志另有 `Failure class: Configuration stage=device_create policy=terminate`，宿主退出码 1；`--model assets/models/does_not_exist.glb` 在 `mr_begin_frame` 返回 `MR_ERR_ASSET` 并给出 `Load failed: nothing to draw.`（`mr_create` 只有句柄加文本两半，`MrResult` 是帧函数的返回形状）。踩到的新约束升格成公开头硬规则：`/utf-8` 不随 PRIVATE 链接传播，所以**公开头必须纯 ASCII**，否则宿主编译吃 `warning C4819`、CI 的零警告判据直接红。S2 符号普查、S3 `src/app` 迁移、S4 ctypes 与像素臂未开工；`add_test(` 仍 5、包体七键未动。）（**同日 S2 落地追加，2026-11-01**：作者「继续」指令实施拆分之二。新增面只有 2 个文件加 `CMakeLists.txt` 两段——`tests/test_capi.c`（169 行，C11，只 include 公开头、只链 `mr.lib`）、`tools/check_capi.py`（601 行，纯标准库、自解 PE）与配置期派生的 `api-manifest.txt`；第 6 个 CTest 目标 `mr_capi` 让 `add_test(` 实测 6，release-notes「单元测试」行与 4 份 CI 口径注释同批重钉，`check_docs.py` 第 4 条判据绿。判据实测：两配置 `M4-05 CI: PASS`、`warning lines=0`、CTest `out of 6` 全过（第 6 项 0.06/0.10 s，不开设备）、着色器 census 仍 `84 = 42 .dxil + 42 .spv` 0 变化、`bin/*.dll` 仍 0 份；普查两配置 `manifest=4 header=4 exported=4 missing=0 extra=0 ordinal-only=0 decorated=0 sdl=0 imports=11 non-ascii=0` PASS、`--selftest` 23 条判据 PASS，`.exp` 里的字符串独立核对到同一批 4 个名字，`mr.dll` 导入表 11 个模块 / 378 个符号全是系统 DLL。两条新踩到的经验升格为约定：MSVC 的 C 模式里 `<assert.h>` 会毒化 `static_assert(offsetof(...))`（改用 `_Static_assert` + `<stddef.h>`），合成夹具只证明自洽、不证明格式正确（第一版把 `IMAGE_EXPORT_DIRECTORY` 字段整体读高 4 字节，selftest 全绿而真模块报错，此后每个 PE 臂都必须对真制品跑并交叉核对）。未验证边界照登记：`--dll` 臂只认 PE，ELF/Mach-O 上静态目标文件链进共享模块会连带发布整张内部符号表、导出面不等于清单，要 version script 或 `-Wl,--exclude-libs` 才能收窄，本机无 runner 因此没实测也没加 `CXX_VISIBILITY_PRESET hidden`；`mr_capi_tests` 与 CI 的 Linux/Apple 分支从未执行过；3 份 gitignore 内的归档门禁仍 grep `out of 5`，按历史记录不回改；包体七键与 134 文件白名单仍未动。）（**同日 S3 落地追加，2026-11-01**：作者「继续推进 S3」指令后实施拆分之三——`src/app/` → `sample/app/` 逐字节搬迁（`main.cpp` 85,298 B / sha256 `9e69023e…`，`mr.rc.in` 1,226 B / sha256 `ac4bf19c…`，旧目录已删除），`CMakeLists.txt` 只改 `:321` 的 `add_executable(mr sample/app/main.cpp)` 与 `:335` 的 `configure_file` 两行（`:333 → :335` 的位移来自 `add_executable` 上方新增的两行理由注释），6 份门禁各改一行路径。上面「S2 符号普查、S3 `src/app` 迁移、S4 ctypes 与像素臂未开工」与 S2 段尾同类表述都是各自那一轮的实况、保留原样。**偏差照实登记**：冻结判据「6 份门禁全部重跑」只做到 1/6——`m4-03/m5-03/m5-04/m5-05/m5-06` 五份自 M6-01 把变体 38→42、SPIR-V 期望表 40→44 起就卡在自己的结构断言上（本条 ④ 与 M6-01 风险④ 同一笔口径迁移债），本轮用每份门禁的第一段静态断言逐字回放证明路径改动本身正确，历史 pin 一律不回改。「21 处文档行级引用」实测为 39 行含 `src/app`、其中 17 行带 `src/app/<文件>:NNN`，全部就地标注完（标注后含旧路径的行增至 43，行级引证未新增）。exe 名、PE 资源、console 子系统、启动行与 84 份着色器产物不变，两配置干净构建零警告、CTest `6/6`、`bin/` 仍零 DLL。收口时把可跑的那份 `out/m6-01-verify.sh` 整跑一遍，六段全绿、末行 `M6-01 verify: PASS`、退出码 0（`out/m7-00-s3-m601-gate.log`），第 3 段证「84 份产物 0 变化」、第 4 段 12 条历史像素臂逐条 `identical`；内嵌链仍未整跑，终点照旧卡在 8 行新增 FP 名字。S4 的 ctypes 臂、像素等价臂与 `out/m7-00-verify.sh` 仍未开工。）（**同日 S4 追加面冻结，2026-11-01**：作者指令「授权 M6-01 和 S4，刷新最终断言」，S4 的实现形态落进清单「M7-00」表 6 与本节 §5.44，机制是 `MrDesc` 尾部 `shader_dir` + v0 size 判据改造 + 第 5 个导出 `mr_capture` + `tools/abi_ctypes.py` + `out/m7-00-verify.sh` 七段；追加合法的依据是表 2 的「0.x 只增不改」，而 `mr_capture` 本身是表 4 v0 全表面里「诊断（counters/screenshot）」那一项的提前单项落地。冻结依据里两条是实测出来的内在矛盾：`src/api/capi.cpp:150-158` 把字节码目录钉成可执行文件目录，`CMakeLists.txt:424-428` 靠 POST_BUILD 拷贝把 `mr_api_host` 救活，而 ctypes 臂的宿主是 `python.exe`；v0 的 4 个函数里没有截图入口，表 5「不是第二套渲染器」在现 ABI 下无法执行。`sizeof(MrDesc)` 由实测的 56 变 64（v0 边界 52 = `offsetof(hidden)+sizeof(hidden)`），「按 size 接受 v0」与「按字段守卫可读性」必须同批，否则越界读宿主没提供的 8 字节。仍未开工。）

53. M6-02 与 M7-00 S4 设计冻结（2026-11-01，作者指令「授权 M6-01 和 S4，刷新最终断言」；**本轮只写文档**，`src/`、`shaders/`、`tests/`、`assets/`、`include/`、`sample/`、`CMakeLists.txt` 与 7 份 `out/*.sh` 一字未动，`out/*-shader-md5.txt` 与所有已归档日志同样未动）：清单新增「M6-02 历史门禁口径迁移」节（表 1 范围、表 2 判据、表 3 残留集、风险、拆分 M6-02-a/b/c）与「M7-00」表 6，机制与理由见 §5.44。**冻结前实测到的数字（都是磁盘真源）**：① 现役产物 `84 = 42 .dxil + 42 .spv`、`out/m6-01-shader-md5.txt` 88 行 = 44 + 44、`^mr_add_shader_variant(` 42 条、`add_test(` 6 条、`out/m4-01-spv-expected.txt` 44 行且 `python out/m4-01-spv-census.py --check` 现行 PASS（`checked modules: 42, orphans: 0`、`retired rows: 2 absent`）。② 把七份门禁重钉后的算术预先跑过：每半张表 `current 42 / frozen 44 / changed 0 / new 0 / gone 0 / retired 2`，即「0 份产物移动」这条强度不变判据在 88 行基线下照样成立。③ 内嵌链的街景臂不受 Forward+ 影响：`assets/models/scale_block.glb` 实测 9 灯（1 关键方向 + 8 point），默认位姿打印 `Forward+: off (at most 8 non-key lights) | clustered 8/256 (0 dropped) | global 8/8`，且 `out/m3-10-verify.sh:47` 的 `PIN="--animation-time 0 --animation-paused"` 早把动画钉死。④ Metal 前端代理不需要放宽允许集：四份新 FP 源以 `-target metal -profile sm_6_0 -matrix-layout-column-major` 单独编译（`out/m6-02-proxy-probe/`）全部 exit 0 且 MSL 非空（80,985 / 81,763 / 52,712 / 7,975 B），`KNOWN_LIMITATIONS` 仍是那 4 份蒙皮源、代理计数由「34 of 38」变「38 of 42」。⑤ 逐行范围由语义普查得出（53 条断言/措辞 + 每份一条 supersession 注释 = 60 行）；普查第一版把 `--frames 40`、`--camera-zoom 0.80`、`offsetof(TransmissionPS, transmissionParams) == 80` 这类同数不同义的 token 也算了进去，已废弃重算。**登记但本轮不动的残留集**：`m4-01`/`m4-02`/`m4-02-linux-arm`/`m4-03-macos-arm`/`m4-04`/`m4-05`/`m4-06`/`m4-07`（含 `m4-07-smoke`）/`m4-09`/`m5-01`/`m5-02` 与 `m3-07`/`m3-08`/`m3-09` 的同类数字（清单表 3 逐行），它们要么已被归档、要么判据按设计不随产物数变化、要么只能等真机。**未验证**：七份门禁整跑的结果与耗时、三份 BMP 能否逐字节对齐、`MR_DESC_V0_SIZE` 能否作 MSVC 的 C11 常量表达式。

## 13. 里程碑映射

- **M0**：工程基线、vcpkg/CMake 接入、窗口、设备、交换链、着色器构建、深度测试、带纹理的立方体、约定测试（已完成并在 2026-10-27 收尾：资源账本与泄漏报告、断言宏、多资源上传探针、按 key 的管线缓存、CPU 分段计时与 GPU 计时接口、构建期 DXIL 校验、Alt-Tab 与重复退出重开专项均已闭环，2 帧在飞/延迟释放与 10 分钟长稳分别在 M1/M3-10 补齐；唯一遗留是 DXIL 运行期签名，工具链不可得，见 §12 第 34 条）。
- **M1**：静态 glTF PBR 查看器（HDR + ACES + 方向光/环境光 + 贴图 + mip + alpha 模式 + 剔除 + 相机 + 截图）（已完成）。M1 的 `P1` 条目 **M1-08 资产注册表**在 2026-10-27 补做收尾（原计划留 M4，M3-09/M3-10 两次排除）：按路径键控的注册表 + 跨模型图像视图共享 + 命中零解码零上传，`--no-asset-registry` 与全部历史像素基线逐字节一致，机制见 §5.27/§6.3、数字见 §10.13、偏离见 §12 第 35 条；M1 至此无未完成项。
- **M2**：阴影（M2-01、M2-02）、IBL（M2-03）、天空盒（M2-04）、实例化（M2-05）、半透明增强（M2-06 逐像素 OIT）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）已完成，M2 收尾。
- **M3**：节点动画（M3-01）、GPU 蒙皮（M3-02）、变形目标（M3-03）、异步加载/运行期替换（M3-04）、GPU mip 生成（M3-05）、KTX2/BasisU 压缩纹理（M3-06）、Draco 几何压缩（M3-07）、后处理 Bloom/FXAA + 运行期曝光（M3-08）、多级 LOD 与剔除（M3-09）、大场景基准与长稳（M3-10）与调试可视化（M3-11）已完成，M3 收尾。
- **M4**：Vulkan/Linux、Metal/macOS、发布打包、CI 与回归。其中 M4-01「Vulkan 运行验证」已于 2026-10-28 完成：Windows 上 `--driver vulkan` 跑通 41 个功能臂（33 个截图臂两跑逐字节相同、`Validation Error` 总数 1 且是 `--leak-probe` 故意留下的 `VkBuffer`、`VkShaderModule` 的 `05137` 归零、干净 Debug 两臂也通过），三处资源布局缺陷按 `out/m4-01-spv-expected.txt` 的逐模块 `(set,binding,kind)` 期望表钉死，39 个 `.dxil` 相对 `out/m4-07-shader-md5.txt` **0 变化**、门禁 `out/m4-01-verify.sh` 十段全绿末行 `M4-01 verify: PASS`、内嵌的完整 `out/m1-08-verify.sh` 链（→ M0 收尾 → M3-11 → M3-10）加直接跑的 M3-09 继续逐字节背书全部 D3D12 基线；机制见 §5.30，跨后端差值与后端开销见 §10.14，偏离见 §12 第 37 条。仍未做的是 Linux/macOS 上的运行（M4-02/03）与 `--hidden` 窗口下 Vulkan 不出交换链纹理这条不对称的根治（现由可见窗口臂覆盖）。M4-06「许可证与第三方声明」已于 2026-10-28 完成：`LICENSES/`（30 份逐字镜像）+ `docs/third-party-licenses.md`（14 端口依赖表、三层去向、取支与义务、sha256 普查、86 份自产资产表）由 `tools/collect_licenses.py` 与 `tools/check_licenses.py` 从 `vcpkg status`、各端口 `vcpkg.spdx.json`、安装树 `copyright` 与 `build.ninja` 的链接行派生并核对，门禁 `out/m4-06-verify.sh` 末行 `M4-06 verify: PASS`；机制见 §5.28，偏离见 §12 第 36 条，零源码改动。未决的是 `mr` 自有代码的许可证选择（作者决定）与运行期声明打印/SBOM（随 M4-04 评估）。M4-09「Windows 默认优先 Vulkan」已于 2026-10-29 完成：不传 `--driver` 时 Windows 优先 `vulkan`、失败才回退 `direct3d12`（唯一源码改动是 `src/gpu/device.cpp:148-156` 的顺序交换，显式 `--driver` 分支一字未动、不回落），历史 39 个启动器文件 / 94 处启动点全部显式钉 `--driver direct3d12`（静态核对 PASS，内嵌链日志里 288 条 `GPU driver: direct3d12`、`vulkan` 0 条），默认路径在可见窗口新录六份 Vulkan 基线（两跑 6/6 逐字节、默认 == 显式 `--driver vulkan` 6/6），门禁 `out/m4-09-verify.sh --freeze` 十段全绿、末行 `M4-09 verify: PASS`，两臂长稳各跑满 39,000 帧 / 651 s；机制见 §5.30，数字见 §10.15，偏离见 §12 第 38 条，验收见清单「M4-09 Windows 默认优先 Vulkan 验收快照」。M4-07「稳定性」已于 2026-10-29 完成：`src/core/failure` 把 SDL_gpu 3.4.14 没有的设备丢失信号变成纯文本分类（`Transient`/`TerminalDevice`/`TerminalInternal`/`Configuration`，只 `Transient` 继续、其余终态且**不重建设备**），`src/core/log` 的链式文件 sink 让 62 种 stderr 行形状在开关前后逐行不变，`src/core/incident` 的三条崩溃路径（SEH / `std::terminate` / 断言钩子）在无 `dbghelp`、无 minidump、零 DLL 的前提下写出 10 字段冻结顺序的信息块，5 个注入臂 × 两配置与 5 个崩溃臂把「只有真出事才走的路」变成每次门禁都走的路（`nulltexture` 退出 0、终止臂退出 1、Debug 崩溃 3、Release fastfail `0xC0000409`）；门禁 `out/m4-07-verify.sh` 九段全绿、末行 `M4-07 verify: PASS`（`out/m4-07-verify-run4-pass.log`），请求 660 s 的长稳实跑 809 s / 224,136 帧 / 44 次心跳、提交字节 +0.09 %、0 校验错误，13 次重启落进同一追加文件（13 对 begin/end），78 份着色器产物 0 变化且内嵌 M1-08 链 PASS；机制见 §5.29，数字见 §10.16，偏离见 §12 第 39 条，验收见清单「M4-07 稳定性验收快照」。M4-04「发布打包」已于 2026-10-29 完成：`project(mr VERSION 0.1.0)` 成为唯一版本真源（`MR_VERSION_STRING` + `mr.rc.in` 同源派生，启动行字节不变），`packaging/mr.ico` 由纯标准库生成器产出 6 尺寸、370,070 B，安装规则是**白名单**（配置期登记的 74 个着色器产物、27 份资产、30 份许可、1 份声明、exe 与 map），包内恰好 134 个文件、零 DLL/PDB/源文件，`out/m4-04-package.sh` 的确定性 zip 在同一构建上两跑逐字节相同（8,989,220 B，门禁版 sha256 `345552fd…`）；门禁 `out/m4-04-verify.sh` 九段全绿、末行 `M4-04 verify: PASS`（`out/m4-04-verify-run1-pass.log`），在仓库外解压、换工作目录、清 `SDL_*/VK_*/MR_*/VCPKG_*` 的条件下两后端截图与构建树逐字节相同，缺失 shaders/assets 两臂退出 1 且报错行可读，DXIL 普查 0/37 签名（M0-05 的签名问题重估后仍**未解决**），74 份产物对 M4-07 快照 0 变化，内嵌 M1-08 链 PASS。仍未做的是安装器、Authenticode 与真正的干净机器验证（干净 VM 不可得），三项都登记为发布限制（§12 第 40 条）；机制见 §5.31。M4-05「CI 化」已于 2026-10-29 完成：`tools/ci_windows.sh` 是 workflow（`.github/workflows/ci.yml`，仓库首个 `.github/`）与本机门禁共用的唯一入口点——两配置 presets 构建（警告 0）+ `ctest` 5/5 + 74 份着色器产物普查 + 37 个 `.dxil` 容器 `dxil.dll` 当场复验 + `--help` 冒烟；`tools/check_ci_workflow.py` 以 35 条文本不变量 + 12 条 `.gitattributes` 行尾断言守住 workflow 形状，`CMakeLists.txt:209-218` 的配置期派生文件是产物清单与工具链路径的唯一真源；门禁 `out/m4-05-verify.sh` 六段全绿、末行 `M4-05 verify: PASS`（`out/m4-05-verify-run1-pass.log`），74 份登记产物对 M4-07 快照 0 变化、内嵌 M1-08 链 PASS；机制见 §5.32，偏离见 §12 第 41 条，验收见清单「M4-05 CI 化验收快照」。**托管 runner 首次运行尚未发生**（`.github/` 未推送，推送是作者动作），Linux/macOS job 仍留给 M4-02/03。M4-08「文档与发布说明」已于 2026-10-29 完成：`docs/release-notes.md` 收拢发布物七键表与运行要求/构建验证入口/能力清单/性能基线引用/资产规范/已知限制与许可去向，`tools/check_docs.py` 的六条判据（链接、两份索引、CLI 表、发布物七键、包内类别、禁串与机器路径）把文档钉在磁盘真源上，门禁 `out/m4-08-verify.sh` 四段全绿、末行 `M4-08 verify: PASS`（`out/m4-08-verify-run1-pass.log`），三个外部负臂各恰好 1 条失败、内嵌 M1-08 链 PASS；机制见 §5.33，偏离见 §12 第 42 条，验收见清单「M4-08 文档与发布说明验收快照」。M4-02「Linux 支持」已于 2026-10-29 完成：同一棵源码在 WSL2 Ubuntu 24.04 上两配置编译（警告 0）、`ctest` 5/5 ×2、37 份 `.spv` 与 Windows 逐字节相同、lavapipe 无头截图等于 Linux 自己冻结的基线，大小写文本判据、`direct3d12`/`offscreen` 负臂、13 包闭包与两 job CI 全部接上；门禁 `out/m4-02-verify.sh` 五段全绿、末行 `M4-02 verify: PASS`（`out/m4-02-verify-run3-pass.log`），内嵌完整 M1-08 链 PASS；机制见 §5.34，偏离见 §12 第 43 条，验收见清单「M4-02 Linux 支持验收快照」。**M4-03「macOS/Metal」的 Windows 半边已于 2026-10-31 实现**：APPLE 只产 `metallib` 的构建分支与配置期 `xcrun`/Metal 编译器探测、`__APPLE__` 的 METALLIB-only 请求与优先选择、BC7 能力探测 + KTX2 回退 RGBA8、`macos-base`/`arm64-macos-{debug,release}` 预设、`tools/ci_macos.sh` 与 `macos-14` 第三 job（检查器 81 条）、门禁 `out/m4-03-verify.sh` 四段全绿末行 `M4-03 windows half: PASS`（`out/m4-03-verify-2026-10-31-pass.log`），Metal 前端代理 34/38 直编 + 4 条 Slang 发射器已知限制按行主序反证；**真机验证（Mac 基线、`GPU driver: metal`、BC7 回退行）待 Apple 硬件**，清单条目保持未勾选，机制见 §5.35、偏离见 §12 第 44 条、实施记录见清单「M4-03 Windows 半边实施记录」。
- **M5**：材质扩展。M5-01「unlit / IOR / specular」已实现：`KHR_materials_unlit` 只输出 baseColor（仍做 alphaMask 与 MASK 阴影），`KHR_materials_ior` 按 Khronos 公式替换电介质 f0，`KHR_materials_specular` 缩放并染色 f0/f90；材质纹理槽从 5 增至 7、`SceneMaterialPS` 从 224 B 增至 320 B，三个开关以位域传递，未启用扩展的路径不进入任何新分支。六份着色器产物（scene/oit/shadow × DXIL/SPIR-V）因此重钉为 `out/m5-01-shader-md5.txt`，六份旧→新哈希在 `out/m5-01-shader-delta.txt`；`material_shading_showcase.glb`、7 材质夹具与 6 个负向夹具进入 GTest/CTest，12 份历史像素臂逐字节一致。机制见 §5.36，偏离见 §12 第 45 条。M5-02「clearcoat / sheen / anisotropy / iridescence」已实现：四者进入 required 白名单，材质槽 7→12（恰好用满 16 个片元采样器：12 材质 + shadow@12 + IBL@13..15）、`SceneMaterialPS` 320→544 B，五张受支持贴图接入、三张省略贴图只解析校验并按因子回退；四层着色放在 `shadeSceneLayered`，默认路径保持 M5-01 指令序，12 份历史像素臂逐字节一致；`material_layers_showcase.glb`、8 材质夹具与 10 个负向夹具进入 GTest/CTest，单球 A/B 的 off/flat/textured 全部 0 像素。机制见 §5.37，偏离见 §12 第 46 条。M5-03「transmission / volume」已实现：`KHR_materials_transmission` 提供逐像素透射覆盖与屏幕空间折射（`refract` + 全反射直通、5 tap 十字核随 roughness 展宽、屏幕外/相机后回退本像素），`KHR_materials_volume` 以薄壁近似给出厚度偏移与逐通道 `attenuationColor^(thickness/attenuationDistance)` 衰减；16 采样器上限使透射拥有独立的 `transmission.frag`（14 采样器 + 4 UBO，`TransmissionPS` 176 B），`SceneMaterialPS` 冻结在 544 B、现有 74 份着色器产物逐字节不变、只新增 2 份（共 76），pass 顺序为主通道 → 背景 blit → 透射 pass → OIT，`kScenePipelineSlots` 24→32、8 条透射管线仅在场景含透射材质时创建；`material_transmission_showcase.glb`（9 材质，7 个带 transmission）、8 材质夹具与 10 个负向夹具进入 GTest/CTest，12 条历史像素臂逐字节一致，单球 A/B 的 2 对 0 像素 + 5 对非 0 像素，两后端 showcase 各 1280×720，门禁 `out/m5-03-verify.sh` 七段全绿、末行 `M5-03 verify: PASS`（`out/m5-03-verify-2026-10-30.log`）。机制见 §5.38，偏离见 §12 第 47 条，验收见清单「M5-03 透射材质验收快照」。M5-04「diffuse transmission / dispersion」已实现：`KHR_materials_diffuse_transmission` 的扩散项复用同一条透射通道（`diffuseParams.z` 模式位）：`diffuseT = factor × 纹理 A`、`diffuseTint = colorFactor × 纹理 RGB`、背景按本像素 uv 做 5 tap 十字并乘 `(1−maxComponent(F)) × (1−metallic)`，不折射、不读 thickness/volume、不乘 occlusion/attenuation；`KHR_materials_dispersion` 只在镜面透射 + volume 时生效，三个 IOR 逐通道 `refract` 后合并；16 个片元采样器**恰好用满**（透射片元 14→16），`TransmissionPS` 176→272 B，产物仍 76 份且只有 `transmission.frag.{dxil,spv}` 重钉（2 行 delta、其余 78 行相同），`kScenePipelineSlots` 仍 32（同通道复用）；`material_diffuse_transmission_showcase.glb`（9 材质）、8 材质夹具与 10 个负向夹具进入 GTest/CTest，12 条历史像素臂逐字节一致，单球 A/B 的 3 对 0 像素 + 4 对非 0 像素，两后端 showcase 各 1280×720，门禁 `out/m5-04-verify.sh` 七段全绿、末行 `M5-04 verify: PASS`（`out/m5-04-gate/gate-console.log`）。机制见 §5.39，偏离见 §12 第 48 条，验收见清单「M5-04 材质扩散透射与色散验收快照」。M5-05「KHR_mesh_quantization」已实现（纯导入项）：POSITION/TEXCOORD_0 接受 BYTE/UBYTE/SHORT/USHORT（归一化与非归一化）、NORMAL/TANGENT 接受归一化的 BYTE/SHORT、morph 增量同表（POSITION 任意归一化、NORMAL/TANGENT 归一化），COLOR_0/WEIGHTS_0/JOINTS_0 不扩；`declared = extensionsUsed ∪ extensionsRequired`，used-only 接受并 warning 一次、完全未声明却在基属性出现量化类型时失败并点名扩展；解码复用 `AccessorDecoder` 的四条公式、morph 增量改走 `decode(raw)`，解量化全部交给节点变换/`inverseBindMatrices`/`KHR_texture_transform`，AABB 仍由解码后的 POSITION 计算（不读 accessor 的量化 min/max）。不改 `shaders/`、不改 `src/render/`、无新 CLI，76 份产物逐字节不变、管线槽仍 32；`quantized_showcase.glb`（59,520 B）与其浮点孪生（90,908 B）在两后端 1280×720 逐字节相同，12 条历史像素臂逐字节一致，3 个正向夹具加载成功、9 个负向夹具逐一失败并点名、2 个 morph 负向按既有回退丢目标，`testMeshQuantization` 进 `mr_gltf`（CTest 仍 5/5），门禁 `out/m5-05-verify.sh` 六段全绿、末行 `M5-05 verify: PASS`（`out/m5-05-verify/console.log`）。机制见 §5.40，偏离见 §12 第 49 条，验收见清单「M5-05 量化网格导入验收快照」。M5-06「KHR_materials_variants」已实现（纯导入 + 一个加载期选择项）：根级 `variants` 名称表与逐图元 `mappings` 全部校验（坏映射未选择时也整份失败），`--variant NAME|N` 先名字后下标、选中变体在遍历前改写解析模型的材质索引，未覆盖的图元保持核心材质、`scene.materials` 不复制不重排，变体字符串折进 `AssetKey`；不改 `shaders/`、不改渲染路径，76 份产物对 `out/m5-04-shader-md5.txt` 0 变化、管线槽仍 32、无新着色器入口。`material_variants_showcase.glb`（6 材质 / 5 图元 / 4 图 / 6 节点 / 1,626 三角形 / 9 条 mapping / 3 变体）两后端 1280×720 下 `Default` 与不选择逐字节相同，`Polished`/`Showcase` 各 5,815 px 差异（max 201–204），名字与下标、重跑逐字节相同；`material_variants.glb`、重复名夹具与 5 个负向夹具进 GTest/CTest（5/5 ×2），`--variant Nope`/`--variant 9` 退出码 1 并列出全部可用变体，12 条历史像素臂逐字节一致，门禁 `out/m5-06-verify.sh` 六段全绿、末行 `M5-06 verify: PASS`（`out/m5-06-verify/console.log`）。机制见 §5.41，偏离见 §12 第 50 条，验收见清单「M5-06 KHR_materials_variants 材质变体验收快照」。
- **M6**：Forward+ 2D 分簇照明（M6-01）已完成（2026-10-31）：片元 storage buffer 扩容不占 16 个采样器，16×16 tile、K=64、分簇池 256 + 全局 8，auto/强制开关，旧 76 份产物与 12 条历史像素臂逐字节不变；4 份自产夹具、8 灯孪生逐字节、溢出臂 10/10/0、120 帧稳定性、resize 簇缓冲重建与 1080p 4× 性能（benchmark 中位 2.68/2.15 ms、cluster CPU 中位 0.079/0.044 ms）全部通过；最终 88 行快照 + 8 行 delta，门禁 `out/m6-01-verify.sh` 末行 `M6-01 verify: PASS`（`out/m6-01-verify-2026-10-31-run2-pass.log`），机制见 §5.42、偏离见 §12 第 51 条、验收见清单「M6-01 Forward+ 2D 分簇照明」。
- **M7/M8+（2026-11-01 起的引擎化路线，仅 M7-00 完成设计冻结、其 S1、S2 与 S3 拆分同日落地，S4 与 M7 及以后全部未实施）**：M7-00 冻结 libmr C ABI 的契约与 3 函数 spike（纯 C11 单头 + 不透明句柄 + size-first POD，动静两态并存，`include/mr/mr.h` 与 `mr_interop.h`，宿主拥有窗口与事件循环、`src/app` 迁 `sample/app` 作示例——**该迁移已于同日 S3 执行完毕**，见 §5.43「迁移代价」条的 S3 注，`MrSystem`/`MrWorldView` 是脚本与物理的唯一扩展缝，不内置任何脚本 VM——C ABI 本身就是脚本缝，Jolt 与自研最小 AABB/球/胶囊两套都做成默认 OFF 的可选构建参数），机制见 §5.43、冻结期约束见 §12 第 52 条、九项拍板与验收判据见清单「M7-00 libmr C ABI 契约冻结与 spike」。M7 场景组合与运行期变更（形态 A/B/C 未拍板，是 `mr_world_*` 与写侧变换 API 的语义地基）、M8 ABI 全表面、M9 确定性、M10 物理、M12+ 内容管线只在清单「M7+ 路线登记」中占位；除 M7-00 的 S1 门面与 spike 宿主（`include/mr/mr.h` + `src/api/capi.cpp` + `sample/api/host.c` + `abi/mr.dll`）、S2 的符号普查面（`api-manifest.txt` 派生 + `tools/check_capi.py` + `tests/test_capi.c` 这第 6 个 C CTest）与 S3 的宿主迁移（`src/app/` → `sample/app/` 两文件逐字节搬迁 + `CMakeLists.txt:321`/`:335` 两行 + 6 份门禁各一行路径）之外，这些档都没有代码，也不改变 M0～M6 的任何已验收行为。

详细任务、优先级和验收标准见 [实施清单](implementation-checklist.md)。
