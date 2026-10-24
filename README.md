# mr

面向游戏场景的轻量级 3D 渲染器（开发中）。

技术栈：SDL3 GPU / Slang / GLM / tinygltf / vcpkg

当前状态（2026-10-24）：**M0 垂直切片已实现并验证**。在 Windows D3D12 上渲染带 sRGB 棋盘纹理、深度测试和 ACES 色调映射的立方体，支持 resize、最小化、全屏切换与截图。M0 硬化项（DXIL 签名、2 帧在飞等）和 M1 glTF PBR 尚未完成，详见[实施清单](docs/implementation-checklist.md)。

## 快速开始

前置：Windows x64、已安装 Visual Studio（含 CMake/Ninja），并设置 `VCPKG_ROOT`。在 VS Developer 终端中执行：

```bat
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug
out\build\x64-debug\bin\mr.exe
```

Release 与无头截图：

```bat
cmake --preset x64-release
cmake --build --preset x64-release
out\build\x64-release\bin\mr.exe --hidden --screenshot out\smoke.bmp
```

按键：Esc 退出，F11 切换全屏，F12 保存 `screenshot.bmp`。

## 已知限制

- 纹理只有 1 级 mip，掠射角存在明显摩尔纹；mip 链按计划在 M1 实现。
- DXIL 产物未签名，当前依赖 Windows 开发者模式加载；正式签名在 M4 处理。
- SPIR-V 仅做编译校验；SDL_GPU Vulkan 需要合并图像采样器，运行时适配在 M4。
- 尚未加载 glTF；立方体为内置几何。

## 文档

- [文档索引与目标](docs/README.md)
- [架构分析](docs/architecture.md)
- [实施清单](docs/implementation-checklist.md)
- [构建与工具链](docs/build-and-toolchain.md)
