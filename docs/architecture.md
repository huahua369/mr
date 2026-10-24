# 架构分析：mr 3D Renderer

本文是渲染器的技术分析，回答「用什么、怎么分层、数据怎么流动、哪些约定必须先固定、风险在哪里」。具体任务与验收标准见 [实施清单](implementation-checklist.md)，构建细节见 [构建与工具链](build-and-toolchain.md)。

> 状态说明（2026-10-24）：M0 垂直切片已落地（窗口、D3D12、DXIL、HDR、纹理立方体、截图、窗口稳定性冒烟）。本文保留 M1+ 的目标设计；尚未实现的条目以清单勾选状态为准。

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
| SDL_GPU 设备/交换链/帧在飞 | ✓ |  |  |  |  |
| 着色器离线编译与加载 | DXIL + SPIR-V 校验 |  |  |  | MSL/Metal |
| 深度缓冲/相机 | ✓ | ✓ |  |  |  |
| 视锥剔除 |  | ✓ |  |  |  |
| glTF 静态网格/节点层级 |  | ✓ |  |  |  |
| PBR 金属度-粗糙度贴图 |  | ✓ |  |  |  |
| HDR 中间缓冲 + ACES |  | ✓ |  |  |  |
| 方向光 + 半球环境光 |  | ✓ |  |  |  |
| 方向光阴影/PCF |  |  | ✓ |  |  |
| 实例化/透明排序 |  |  | ✓ |  |  |
| IBL（辐照度 + 预过滤镜面 + BRDF LUT） |  |  | ✓ |  |  |
| KHR_lights_punctual / 点光聚光 |  |  | ✓ |  |  |
| MSAA 离屏解析 |  |  | ✓ |  |  |
| 骨骼动画/变形目标 |  |  |  | ✓ |  |
| Bloom/FXAA |  |  |  | ✓ |  |
| 异步加载/LOD/KTX2 |  |  |  | ✓ |  |
| Vulkan/Linux、Metal/macOS |  |  |  |  | ✓ |

M1 即「首个可用版本」；M2/M3 是「游戏渲染核心」。所有 ✓ 均需通过清单中的验收项，不以「能跑」代替。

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
- 单位：米；角度：弧度；FOV 默认 60°（垂直）。当前 M0 示例 near 0.1 m / far 100 m；M1 相机参数可配置。

### 3.4 glTF：tinygltf

- 固定使用成熟稳定的 **v2 API**（`tiny_gltf.h`）；tinygltf 3.0.0 同时提供 v3 头文件，但本方案不将其作为首期依赖，避免示例与生态不匹配。
- tinygltf 只负责语法解析与图片回调，不负责 GPU 资源。导入器必须把 glTF 的通用表示转换为渲染器自己的规范顶点布局、材质与场景结构。
- 图片解码使用 tinygltf 默认的 stb 回调（PNG/JPEG），满足首期需求；KTX2/BasisU、Draco 后续里程碑单独引入。
- 关键处理点：accessor 的 stride/offset/normalized/sparse、节点 TRS/矩阵、primitive 的索引类型、材质纹理的色彩空间、alphaMode、doubleSided、UV 集、POSITION min/max 包围盒。
- 安全边界：对文件大小、外部文件大小、accessor 越界、图片尺寸/通道做检查；glTF 的 URI 解析必须基于资产根目录，禁止逃逸到任意路径。

### 3.5 依赖与构建形态

- vcpkg manifest 模式，固定 baseline；`shader-slang` 作为 **host** 依赖，只提供构建期 `slangc`，不进入目标链接。该 port 的动态链接限制只作用于 host 工具，与目标程序的静态 CRT 不冲突。
- 项目当前 CMakeLists 强制静态 CRT（`MultiThreaded`），与 vcpkg 默认的 `x64-windows`（`/MD`）冲突。**结论：使用 `x64-windows-static` 三元组**，保持现有运行库策略；这也是游戏 exe 自包含发布的合理选择。
- tinygltf 在 vcpkg 中没有导出 CMake config，需要按头文件路径接入（详见构建文档）。

## 4. 总体架构

### 4.1 分层与依赖方向

```mermaid
flowchart TB
    App[app<br/>入口/循环/输入/CLI] --> Render[render<br/>帧编排/通道/绘制列表]
    Render --> Scene[scene<br/>节点/相机/灯光/材质实例]
    Render --> Asset[asset<br/>glTF 导入/纹理/资产注册]
    Render --> GPU[gpu<br/>设备/资源/管线/上传]
    Scene --> Math[math<br/>变换/相机/视锥/AABB]
    Asset --> GPU
    Asset --> Math
    GPU --> Platform[platform<br/>SDL3 窗口/事件/计时/路径]
    App --> Platform
    Core[core<br/>日志/断言/哈希/内存] -.-> App
    Core -.-> Render
    Core -.-> Asset
    Core -.-> GPU
```

依赖规则：

1. 只允许自上向下依赖；`platform` 不得反向依赖渲染或资产模块。
2. 只有 `gpu` 模块可以直接包含 `SDL_gpu.h`；只有 `platform` 模块可以直接包含其余 SDL 平台头。
3. `asset` 不依赖 `scene`/`render`；`scene` 不依赖具体渲染通道。
4. 所有跨层数据使用值类型、句柄或只读视图，不用裸指针在层间传递生命周期。

### 4.2 模块职责

| 模块 | 职责 | 明确不负责 |
| --- | --- | --- |
| `core` | 日志、断言、错误类型、哈希、帧分配器、字符串/路径工具 | 任何渲染/窗口逻辑 |
| `platform` | SDL 初始化、窗口、事件、输入、高 DPI、计时、基础路径 | GPU 设备、渲染资源 |
| `gpu` | GPU 设备/交换链、buffer/texture/sampler/pipeline/shader 封装、帧上下文、上传、延迟销毁、GPU 能力查询 | glTF、材质语义、场景遍历 |
| `asset` | glTF 解析、规范网格/材质/节点、图片解码、资产缓存、GPU 上传策略 | 场景实例、光照、绘制排序 |
| `scene` | 节点层级、TRS/世界变换、相机、灯光、视锥剔除、包围盒 | 具体管线与通道 |
| `render` | 渲染目标、通道顺序、绘制列表、管线选择/缓存、uniform 组装、色调映射、统计 | 窗口创建、文件解析 |
| `app` | 主入口、CLI/配置、场景引导、相机控制、主循环、退出顺序 | 底层资源释放细节 |

### 4.3 当前目录与后续规划

2026-10-24 实际布局：

```text
mr/
├─ vcpkg.json
├─ CMakeLists.txt
├─ CMakePresets.json
├─ assets/
│  └─ textures/checker.bmp
├─ shaders/
│  ├─ scene.slang
│  ├─ tonemap.slang
│  └─ include/mr_shared.slang
├─ src/
│  ├─ app/main.cpp
│  ├─ core/            # log
│  ├─ platform/        # window
│  ├─ gpu/             # device、RAII resources
│  ├─ asset/           # BMP 纹理加载
│  └─ render/          # renderer、shader_types
├─ tests/test_math.cpp
└─ docs/
```

M1 计划新增 `src/scene/`、`src/math/`、`assets/models/` 与导入器测试。旧模板 `sample/` 与根 `include/` 不参与构建，后续清理；不纳入 M0 验收。

## 5. 运行时设计

### 5.1 初始化与关闭顺序

初始化：

1. 初始化 SDL 视频与事件子系统；读取配置/CLI。
2. 创建可缩放窗口（高 DPI 感知、最小尺寸、标题）。
3. 创建 GPU 设备：按平台选择驱动（Windows 优先 `direct3d12`），Debug 构建启用验证/调试层，日志记录实际后端、驱动、着色器格式。
4. 为窗口 claim 交换链，查询交换链格式，设置呈现模式（默认 VSYNC，可配置）。
5. 创建渲染器资源：着色器加载、管线、默认纹理（白/黑/平坦法线）、渲染目标。
6. 加载场景/资产，构建初始绘制列表。

关闭顺序必须镜像初始化：等待 GPU 空闲 → 释放场景/资产引用 → 释放渲染目标与管线 → 释放交换链 → 释放设备 → 销毁窗口 → 退出 SDL。**任何可能仍被在飞命令缓冲引用的资源，都必须走延迟销毁队列。**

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
    App->>App: 更新相机/场景/世界变换/剔除/绘制列表
    R->>G: copy pass（本帧动态上传，如有）
    R->>G: 阴影通道（M2）
    R->>G: 主 HDR 通道（不透明 + 天空）
    R->>G: 半透明通道（M2）
    R->>G: 后处理（Bloom/FXAA，M3）+ ACES → 交换链
    R->>G: submit + present
    R->>G: 等待第 N-2 帧 fence，回收资源
```

固定约定：

- **帧在飞 = 2**（自 M0），每帧独占 command buffer、帧 uniform 区与上传区；M3 再评估 3 帧以换取吞吐。
- 窗口最小化时交换链纹理可能不可用，必须跳过渲染并正确取消/提交空命令，不得解引用空纹理。
- 窗口尺寸变化使用像素尺寸（非逻辑尺寸）重建 HDR/深度目标；交换链由 SDL 管理，不手工重建。
- 帧间隔使用高精度计时器并做上限钳制（例如 100 ms），避免断点/挂起后物理式跳变；失焦时可暂停更新。
- VSync 默认开启；提供 `--novsync` 之类的诊断选项（具体 CLI 在 M0 冻结）。

当前实现状态：最小化时跳过并取消命令缓冲，dt 钳制与 FPS 统计已实现；普通帧为单 command buffer 提交，**2 帧在飞与 fence 回收尚未实现**（M0-15 未完成）。截图路径使用独立 command buffer，并通过 fence 同步等待回读完成。

### 5.3 GPU 资源生命周期

- **RAII 封装 + 延迟销毁**：所有 SDL_GPU 资源由句柄/独占包装持有；释放请求进入延迟队列，在该资源的最后使用帧 fence 完成后真正销毁。
- **管线缓存**：管线创建昂贵，按固定 key 缓存并复用；绝不逐 draw/逐帧创建。
- **采样器缓存**：按「过滤 + wrap + 比较模式 + 各向异性」键值缓存。
- **默认资源**：1×1 白色、1×1 黑色、1×1 平坦法线、默认 sampler，用于消除材质缺图时的着色器分支。
- **资源统计**：Debug 构建记录 buffer/texture 字节数、管线数量、每帧绘制数与剔除数，作为性能回归基线。

### 5.4 上传策略

- 静态资产：在加载阶段通过 transfer buffer 一次性上传顶点/索引/纹理；上传完成 fence 后释放 staging 资源。
- 动态数据：优先 SDL_GPU 的 push uniform；较大的逐帧数据使用帧 uniform buffer，按设备对齐要求分区，避免每 draw 单独分配。
- 纹理：上传时处理行对齐；M1 在 CPU 端生成完整 mip 链（box filter），M3 评估计算着色器生成 mip。
- 所有拷贝/上传必须发生在明确的 copy pass 中，不与采样同一纹理的渲染通道冲突（使用独立离屏目标规避读写冲突）。

### 5.5 渲染通道

M1（静态 PBR）：

1. **天空/清屏**：先绘制全屏渐变/天空（不写深度），或清屏后绘制；HDR 目标为 RGBA16F，深度 D32_FLOAT。
2. **不透明通道**：按管线/材质/深度排序，深度测试+写入；PBR 直接光照（方向光 + 半球环境光）、贴图、法线贴图、alphaMask、可选双面。
3. **色调映射**：全屏 pass，曝光 → ACES → 输出到交换链；根据交换链格式决定是否需要手动 sRGB 编码。

M2 增量：

- 阴影通道（方向光深度图，PCF + normal offset/bias）。
- 不透明通道采样阴影与 IBL；天空盒/环境贴图。
- 半透明通道（按视深从远到近、关闭深度写）。
- MSAA 离屏解析（Bloom/FXAA 留到 M3）。

M3 增量：

- 可选深度预通道（减少过度绘制，需实测收益）。
- 骨骼动画/变形目标、多光源与 Forward+ 评估、GPU 剔除与 LOD、KTX2 压缩纹理。

**渲染通道拒绝「万能 RenderGraph」**：M1/M2 用显式阶段与显式资源依赖，等通道数量与重排需求真正出现后再抽象。

### 5.6 着色器、绑定与管线约定

M0 已固化的规则：

- 入口点命名：`VSMain`、`PSMain`（计算阶段预留 `CSMain`）；`slangc` 用 `-entry` 显式指定，按入口与阶段分别生成产物。
- 编译产物：DXIL `<name>.<stage>.dxil`、SPIR-V `<name>.<stage>.spv`；构建目录生成，不进版本库；Debug 构建附带调试信息。
- 运行时按 `SDL_GetGPUShaderFormats` 选择格式：D3D12 加载 DXIL，Vulkan 加载 SPIR-V。当前 SPIR-V 仅编译校验。
- **DXIL 可加载性**：实测 `slangc` 产物未签名，开发者模式下 D3D12 可加载；签名与生产验证仍未完成（M4）。加载失败必须在管线创建阶段立即报错。
- 绑定映射（已实测）：D3D12 顶点 uniform `b0, space1`、像素纹理 `t0, space2`、像素采样器 `s0, space2`、像素 uniform `b0, space3`；对应 SPIR-V set 1（顶点 UBO）、set 2（纹理/采样器）、set 3（像素 UBO）。顶点属性用 `TEXCOORDn` 语义，index 对应 SDL location。
- **SPIR-V 兼容性限制**：SDL_GPU Vulkan 使用合并图像采样器，Slang 当前输出分离的 texture/sampler binding，因此 SPIR-V 运行路径留到 M4 适配，不能把“编译通过”当作 Vulkan 可运行。
- 资源槽位冻结一次：帧常量、绘制常量、材质常量、光源数据、材质纹理、阴影图/环境图、采样器；确认 SDL_GPU pipeline 的 uniform/sampler/storage 数量与 Slang 声明完全一致。
- **矩阵布局**：GLM 列主序；Slang 统一 `column_major` 并采用与之一致的乘法顺序；用一个纯色渐变/单位矩阵测试资产验证，不靠试错。
- **切片策略**：材质缺图使用默认纹理，而不是给 shader 增加分支；仅对 alphaMode、法线贴图开关等必要维度用 Slang 的编译期参数/generics 做特化，并缓存管线。
- 绑定失败或 shader 布局不匹配时，Debug 构建必须在启动阶段报错，不进入渲染。
- 着色器共享结构体与常量集中在 `shaders/include` 的 Slang 模块中，C++ 侧用 `static_assert` 校验大小/对齐；禁止各 shader 重复定义。
- 首期不做运行时编译或热重载，正式渲染链不链接任何 shader 编译器。

## 6. glTF 资产管线

### 6.1 数据流

```text
.glTF/.GLB
  → tinygltf 解析（JSON/二进制缓冲、URI 回调、图片回调）
  → 导入器规范化（节点、网格 primitive、材质、纹理、包围盒）
  → 资产注册表（按规范化路径缓存 CPU 数据与 GPU 资源）
  → 场景实例（节点层级 + 资产句柄 + 灯光/相机）
  → 绘制列表（可见网格 primitive + 材质 + 管线键）
  → 各渲染通道
```

### 6.2 导入规范

**网格**

- 规范顶点布局（首期）：位置 `float3`、法线 `float3`、切线 `float4`、UV0 `float2`、顶点色 `float4`；缺省属性填默认值。
- 索引统一转换为 `uint32`，简化管线；代价是显存增大，M3 再按需压缩。
- 只接受三角形列表（`TRIANGLES`）；strip/fan/其他 primitive mode 先拒绝并给出明确日志。
- 处理 accessor 的 `byteOffset`、`byteStride`、normalized、sparse；缺法线时按面积加权生成；缺切线时首期用屏幕空间导数构造 TBN 并记录与 glTF 规范 MikkTSpace 的偏差，M2 评估引入 MikkTSpace。
- 从 POSITION accessor 的 min/max 得局部 AABB；缺失时遍历计算。负缩放节点需按 glTF 的 determinant 规则处理绕序/法线，M1 至少检测并记录警告。
- 图片上传前按材质槽决定 sRGB 与线性；同一图片被多材质引用时去重。

**节点与场景**

- 支持 `scene`/`scenes` 选择；默认使用 `scene` 或第一个场景。
- 节点变换统一存 TRS（对 `matrix` 形式在导入时分解；遇到剪切/非均匀负缩放时明确警告）。
- 世界矩阵按层级更新；M3 动画直接在 TRS 上插值。
- 多 primitive 的 mesh 展开为多个绘制项，共享同一节点的世界变换与包围盒。

**材质与纹理**

| glTF | 引擎处理 |
| --- | --- |
| `baseColorFactor` / `baseColorTexture` | 因子为线性；纹理按 sRGB 采样；alpha 参与透明/裁切 |
| `metallicFactor` / `roughnessFactor` / `metallicRoughnessTexture` | 因子为线性；纹理 G=粗糙度、B=金属度，线性采样 |
| `normalTexture` / `scale` | 线性；TBN 与 Y 方向约定须与 SDL_GPU 纹理坐标一致 |
| `occlusionTexture` / `strength` | 线性，取 R 通道；与 MR 常打包为同一图 |
| `emissiveFactor` / `emissiveTexture` | 因子线性；纹理 sRGB；M2 支持 emissive strength 扩展 |
| `alphaMode` | M1：OPAQUE/MASK；BLEND 放 M2 并做排序 |
| `doubleSided` | 关闭背面剔除；双面光照按 gl_FrontFacing 翻转法线 |
| `sampler` | 过滤/wrap 映射为 SDL_GPU sampler 缓存键；缺省 repeat/linear |

**纹理坐标与色彩空间**

- glTF 图片原点与 SDL_GPU 纹理坐标原点都在左上角，**不做 V 翻转**；用 checker/UV 网格资产验证。
- 颜色贴图（baseColor、emissive）用 sRGB 纹理格式，数据贴图（normal、MR、AO）用线性格式；不要同时做手动 gamma 与硬件 sRGB 转换，避免双重编码。
- 首期仅支持 UV0；材质引用 UV1 时警告并回退，M2 评估支持。

**扩展策略**

- `extensionsRequired` 中出现不支持的扩展：加载失败并输出扩展名，不做静默降级。
- `extensionsUsed` 中不支持的扩展：警告后忽略。
- 计划：M2 支持 `KHR_lights_punctual`、`KHR_texture_transform`、`KHR_materials_emissive_strength`；M3 支持 `KHR_mesh_quantization`、`KHR_draco_mesh_compression`、`KHR_texture_basisu` 及常见材质扩展。
- 首期明确不支持 Draco、KTX2、basisu、GPU instancing 扩展；遇到时给出可执行的错误信息。

### 6.3 资产注册表与缓存

- key 为「规范化绝对路径 + 资产类型」；同一资产多次引用共享一份 GPU 资源。
- 每种资产明确 CPU 数据保留策略：网格的包围盒/拓扑元数据保留，顶点/索引 CPU 副本上传后可释放；动画数据保留；图片解码数据上传后释放。
- GPU 资源由注册表拥有；场景只持有句柄；销毁顺序在设备空闲后执行。
- 异步加载（M3）之前，加载阶段允许阻塞，但必须有进度/耗时日志。

## 7. 场景、光照与剔除

- **场景图**：节点父子关系 + 世界矩阵；相机与灯光是节点上的组件式数据（但不需要引入完整 ECS）。
- **相机**：主相机 + 可切换的编辑器相机；支持透视投影，正交投影留给阴影/后续。
- **灯光**：M1 单方向光 + 半球环境光；M2 支持 glTF 点光/聚光（限制数量，超出时按重要性截断并警告）；M3 评估 Forward+。
- **绘制列表**：每个可见 mesh primitive 一条；包含世界矩阵、法线矩阵、材质句柄、AABB、管线键、实例数据。不透明项按管线 → 深度排序；半透明项按视深从远到近。
- **剔除**：CPU 视锥剔除（世界 AABB 的 8 角点）；阴影通道可复用同一套剔除逻辑但换光源视锥；M3 再加入 GPU 剔除/遮挡剔除。
- **包围盒**：从 POSITION min/max 得到局部 AABB，节点变换后取 8 角点包围；蒙皮/变形目标的包围盒在 M3 另行扩展。

## 8. 坐标、绕序与矩阵契约

这是最容易产生「模型上下颠倒/法线反了/阴影抖动」的区域，必须在 M0 用测试资产固定：

| 项目 | 约定 |
| --- | --- |
| glTF 世界 | 右手系，+Y 向上，+Z 为资产正面，-Z 为相机观察方向，单位米 |
| SDL_GPU NDC | x/y ∈ [-1,1]，+Y 向上；深度 z ∈ [0,1] |
| SDL_GPU 视口/纹理 UV | 左上原点，+Y 向下 |
| 投影 | `glm::perspectiveRH_ZO`；深度 0..1；近平面 0.1 m，远平面 1000 m |
| 视图 | `glm::lookAtRH`；不启用 `GLM_FORCE_LEFT_HANDED` |
| 纹理 V | 不翻转；glTF 与 SDL_GPU 都是左上原点 |
| 顶点绕序 | glTF 正 determinant 为逆时针正面。实测在 GLM RH + `perspectiveRH_ZO` + CCW 外向几何下使用 `SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE` + `SDL_GPU_CULLMODE_BACK`；NDC 的 CCW 经视口变换后在渲染目标上仍为 CCW |
| 矩阵存储 | GLM 列主序；Slang `column_major` 声明；统一乘法顺序 |
| 法线 | 模型空间 → 世界空间使用逆转置法线矩阵；双面材质在片元中翻转 |
| 半透明 | M2 按视深排序，关闭深度写；不做 OIT |

**反 Z（reversed-Z）暂不采用**：标准 0..1 深度更直接，M1 先保证正确性；若大场景深度精度不足，M2 在相机/投影/深度比较/清屏值四处统一评估切换，避免零散修改。

## 9. 颜色与后处理

- 渲染全程在线性空间；纹理采样由 sRGB 格式完成解码，光照计算与混合在线性空间进行。
- 主颜色目标使用 RGBA16F HDR，保留高光与自发光超出 1.0 的值。
- 色调映射：曝光（EV）→ ACES 近似 → 输出；M1 即固定为这条链路，避免后期再改所有材质的输出假设。
- 交换链可能是 sRGB，也可能是 UNORM。M0 实测 D3D12 交换链为 `B8G8R8A8_UNORM`，因此在 tonemap 末端做一次精确 sRGB 编码；若未来后端返回 sRGB 交换链，则输出线性值交由硬件编码。**二者只能选其一。**
- Alpha：M1 只支持 OPAQUE/MASK；M2 的 BLEND 需要单独排序并注意 HDR 混合。
- 截图（M1 可做诊断）：从交换链/离屏目标下载并保存 PNG；注意行对齐与垂直方向。

## 10. 性能策略

- **减少 CPU 开销**：视锥剔除、按管线/材质排序、实例化（M2）、避免每帧堆分配（帧分配器）、避免逐 draw 管线创建。
- **减少 GPU 开销**：不透明前到后排序、mip/anisotropy、可选的深度预通道、阴影图尺寸与更新频率控制、Bloom 使用低分辨率链路。
- **着色器变体最小化**：默认纹理代替分支；只保留 alphaMode、法线贴图等必要维度；管线 cache key 统一。
- **纹理与带宽**：M1 CPU mip；M3 GPU mip/KTX2；大纹理由资产规范约束（最大尺寸、sRGB/线性标注）。
- **度量**：CPU 帧耗时、提交耗时、绘制/剔除计数、GPU 计时（在 SDL_GPU 支持的前提下使用时间戳查询）；Debug 构建启用验证层。性能目标在选定参考硬件后补齐，当前记为待定。

## 11. 风险登记

| 风险 | 影响 | 概率 | 缓解 |
| --- | --- | --- | --- |
| SDL_GPU API 限制（4 个 uniform 槽、无 bindless、无 render graph） | 中高 | 中 | M0 冻结绑定与 uniform 方案；按实际限制设计材质/光照；避免提前抽象 |
| Slang 生成的 DXIL 未签名或被驱动拒绝 | 高 | 中 | M0 实测开发者模式下可加载；正式签名/校验与 CI 加载测试必须在发布前补齐，不能依赖开发者模式 |
| Slang 跨后端绑定布局差异（DXIL/SPIR-V） | 高 | 中 | D3D12 已实测；SPIR-V 只有编译校验，SDL Vulkan 的合并图像采样器适配留到 M4；升级 Slang 后重跑约定测试 |
| 静态 CRT 与 vcpkg 三元组不匹配 | 构建失败 | 高 | 统一 `x64-windows-static`；CI/本机配置检查；不混用 `/MD` 库 |
| glTF 复杂度（sparse、负缩放、材质扩展、骨骼） | 高 | 高 | 规范导入器 + 明确支持矩阵 + 测试资产；不支持的扩展显式失败 |
| 坐标/UV/矩阵/绕序错误 | 高 | 高 | 约定表 + 专用测试网格 + 截图回归；M0 就验证 |
| GPU 资源生命周期错误（在飞资源被释放/改写） | 高 | 中 | 2 帧在飞 + fence + 延迟销毁；Debug 验证层 |
| 色彩空间双重编码或漏编码 | 中高 | 中 | 固定 sRGB 纹理列表；M0 查询交换链格式；灰阶/彩条测试图 |
| 性能不达标（绘制数/材质变体/阴影） | 中 | 中 | 统计与预算；排序、实例化、变体合并；M3 再做 GPU 剔除 |
| tinygltf 图片链路只支持 PNG/JPEG | 中 | 高 | 首期接受；KTX2/Draco 列入 M3；不支持的资产明确报错 |
| Windows 非 ASCII 路径/打包资产根目录 | 中 | 中 | 使用 SDL IO 读取入口文件 + 自定义 tinygltf 文件回调；统一资产根；Linux 大小写敏感测试 |
| 无 GPU 的低配/远程环境 | 低 | 中 | 设备创建失败给出诊断；暂不承诺软件光栅/WARP 路径 |

## 12. M0 验证结果与遗留问题

已验证（2026-10-24）：

1. `slangc` 的 target/profile/entry/include/depfile 参数与 CMake 集成可稳定生成 DXIL + SPIR-V；DXIL 在开发者模式下被 D3D12 加载。SPIR-V 仅有编译校验。
2. Windows 上 SDL_GPU 实际选择 D3D12；交换链为 `B8G8R8A8_UNORM`、SDR 合成、VSYNC。
3. 绕序对应关系：CCW 正面 + `SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE` + 背面剔除，纹理方向与深度均正确。
4. GLM 列主序与 Slang `column_major` 直接匹配；uniform 大小/偏移有 `static_assert`，渲染结果正确，无额外 padding 问题。
5. resize、最大化、最小化/恢复、全屏切换可重建离屏目标并恢复渲染；切换瞬间可能跳帧，稳定后正常。
6. `x64-windows-static` 链接一致，exe 无 MSVC 运行库 DLL 依赖；`slangc` 位于项目内 host tools。
7. RGBA16F 颜色目标、D32_FLOAT 深度、sRGB 纹理与 BMP 截图链路已验证。
8. glTF 导入、图片回调与 UTF-8 路径尚未接入（M1）。

遗留风险与未完成项：

- DXIL 签名与无开发者模式加载未验证，发布路径缺失。
- SPIR-V 与 SDL Vulkan 的合并图像采样器不兼容，Vulkan 运行留到 M4。
- 2 帧在飞/fence 回收、延迟销毁、管线缓存、默认纹理尚未实现。
- 无 mip 链导致掠射角摩尔纹；mip 计划在 M1。
- 尚未完成 10 分钟长稳；D3D12 clear-value 性能警告仍存在。

## 13. 里程碑映射

- **M0**：工程基线、vcpkg/CMake 接入、窗口、设备、交换链、着色器构建、深度测试、带纹理的立方体、约定测试。
- **M1**：静态 glTF PBR 查看器（HDR + ACES + 方向光/环境光 + 贴图 + 剔除 + 相机 + 截图）。
- **M2**：阴影、IBL/天空盒、实例化、半透明、点光/聚光、MSAA。
- **M3**：骨骼动画/变形、异步加载、LOD、GPU mip、Bloom/FXAA、KTX2、调试可视化。
- **M4**：Vulkan/Linux、Metal/macOS、发布打包、CI 与回归。

详细任务、优先级和验收标准见 [实施清单](implementation-checklist.md)。
