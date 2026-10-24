# mr 3D Renderer 文档

面向游戏场景的轻量级 3D 渲染器，技术栈为 **SDL3 GPU + Slang + GLM + tinygltf**，依赖由 vcpkg 管理。

> 当前状态（2026-10-24）：**M0 垂直切片已实现并验证**，可在 Windows D3D12 上渲染带纹理、深度测试与 ACES 色调映射的立方体。M0 硬化项和 M1「静态 glTF PBR 场景」仍在进行，本文档其余部分保留后续里程碑的设计。

## 目标

- 以 glTF 2.0 为资产入口，可直接查看和渲染游戏模型。
- 基于 SDL3 GPU API，Windows 上优先走 D3D12，后续可扩展到 Vulkan / Metal。
- 先建立可验证的最小垂直切片（窗口 → 设备 → 着色器 → 模型 → PBR → 色调映射），再扩展功能。
- 保持模块边界清晰，渲染数据与 GPU 资源生命周期可追踪，避免一次性堆功能。

## 当前实现（M0 垂直切片）

已落地并实测：

- vcpkg manifest + `x64-windows-static` 静态 CRT；CMake preset 构建 `mr_core`、`mr`、`mr_tests`。
- 构建期 Slang → DXIL + SPIR-V；DXIL 由 D3D12 加载，SPIR-V 目前仅编译校验。
- SDL3 窗口（可缩放、高 DPI、最小尺寸、F11 无边框全屏）、D3D12 设备、VSYNC 交换链。
- HDR `R16G16B16A16_FLOAT` + 深度 `D32_FLOAT` 离屏目标，resize 时重建；ACES 色调映射后输出。
- sRGB 棋盘纹理立方体，24 顶点 / 36 索引、背面剔除、深度测试；`--screenshot` 可无头出图。
- 窗口 resize、最大化、最小化/恢复、全屏切换与干净退出已做冒烟验证。

已知限制：无 mip 链（掠射角摩尔纹）、DXIL 未签名（依赖 Windows 开发者模式）、SPIR-V 运行路径未适配 SDL Vulkan 的合并图像采样器、尚未加载 glTF。具体进度见[实施清单](implementation-checklist.md)。

## 首个可用版本（M1）

打开窗口，加载 `.glb/.gltf` 静态场景，使用金属度/粗糙度 PBR、贴图、方向光与半球环境光渲染；支持自由/轨道相机、视锥剔除、HDR 中间缓冲、ACES 色调映射与截图。无阴影、无动画。

## 默认技术决策

| 决策点 | 结论 | 说明 |
| --- | --- | --- |
| 图形后端 | SDL3 GPU API | Windows 首选 D3D12；Vulkan / Metal 留到后续里程碑 |
| 着色器 | Slang，构建期离线编译 | 用 vcpkg host 工具 `slangc` 生成 DXIL（D3D12）与 SPIR-V（校验/后续 Vulkan） |
| 资产格式 | glTF 2.0，GLB 优先 | 图片解码走 tinygltf 内置的 stb 回调，PNG/JPEG 先行 |
| 数学约定 | 右手系、+Y 向上、深度 `[0,1]` | GLM 使用 RH + ZO 投影；与 glTF 原生坐标一致 |
| 颜色管线 | 线性光照 + HDR 中间缓冲 | RGBA16F → ACES → 交换链；M0 实测 D3D12 交换链为 `B8G8R8A8_UNORM`，在 tonemap 中手动 sRGB 编码 |
| 渲染架构 | 前向 PBR（Forward） | 起步简单、易调试；多光源场景再评估 Forward+ |
| 构建 | C++23、MSVC、Ninja、静态 CRT | vcpkg 使用 `x64-windows-static` 三元组 |
| 平台范围 | Windows x64 优先 | 代码避免 Win32 泄漏，为 Linux/macOS 保留空间 |
| 依赖入口 | vcpkg manifest | 固定 baseline，见根目录 `vcpkg.json` |

## 文档索引

- [架构分析](architecture.md)：目标与范围、技术选型、模块划分、渲染管线、glTF 数据流、坐标与颜色约定、风险。
- [实施清单](implementation-checklist.md)：按里程碑拆分的可勾选任务、依赖关系与验收标准。
- [构建与工具链](build-and-toolchain.md)：vcpkg manifest、三元组/CRT、CMake 接入、着色器编译、资产与运行目录约定。

## 依赖版本（以 manifest 固定 baseline 为准）

| 依赖 | baseline 版本 | 用途 | 关系 |
| --- | --- | --- | --- |
| SDL3 | 3.4.14 | 窗口、输入、事件、GPU 设备与呈现 | 直接 |
| shader-slang | 2026.7.1#1 | Slang → DXIL / SPIR-V / Metal 离线编译工具链 | 直接，仅 host 构建期 |
| GLM | 1.0.3 | 向量/矩阵/四元数/投影/视锥数学 | 直接 |
| tinygltf | 3.0.0 | glTF 2.0 解析 | 直接 |
| nlohmann-json | 随 baseline | tinygltf 的 JSON 解析依赖 | 传递 |
| stb | 随 baseline | tinygltf 默认图片解码（PNG/JPEG） | 传递 |

baseline：`45f9f39362a4c52e2b1fbe57b7e649db7f3d96d4`（本机 vcpkg 检出版本，见 `vcpkg.json`）。

## 不在初期范围内

- 延迟渲染、光线追踪、全局光照、体积云等高级渲染。
- 场景编辑器、ECS 框架、物理、音频、脚本系统。
- 移动端、Web、主机平台。
- glTF 全部扩展（Draco、KTX2/BasisU、材质扩展按里程碑逐步加入）。

## 术语

- **M0–M4**：里程碑编号，定义见实施清单。
- **Frame in flight**：CPU 已提交、GPU 可能仍在执行的帧。
- **HDR 中间缓冲**：线性浮点颜色目标，用于在色调映射前保留高动态范围。
- **cascade/CSM**：方向光级联阴影贴图。
