# 构建与工具链

本文记录 M0 需要落地的构建方案、当前环境事实与已知坑点。**除 `vcpkg.json` 外，构建文件尚未修改**；以下是实施时依据，不代表命令已经可用。

## 1. 本机环境（已核对）

| 项目 | 现状 |
| --- | --- |
| 平台 | Windows x64；已安装 Visual Studio 2022 与 18（vcpkg 当前检测到 VS 18 的 MSVC 14.51） |
| vcpkg | `VCPKG_ROOT=E:\sdk\vcpkg`；baseline `45f9f39362a4c52e2b1fbe57b7e649db7f3d96d4` |
| CMake / Ninja | 已随 VS 安装，但当前非 VS 开发终端中不在 PATH；构建需在 **Developer PowerShell/Command Prompt** 中执行 |
| vcpkg 端口版本 | sdl3 3.4.14、glm 1.0.3、tinygltf 3.0.0、shader-slang 2026.7.1#1 |
| 已安装静态包 | `x64-windows-static` 中已有 SDL3 3.4.14、GLM 1.0.3；tinygltf 旧版会在 manifest 安装时升级到 3.0.0 |
| shader-slang | manifest 解析已通过，实际尚未安装；首次安装会部署 host 工具 `slangc` 及其动态依赖 |
| 工程现状 | CMake 模板；最低版本 3.10；全局 C++23 但目标又覆盖为 C++20；强制静态 CRT；preset 依赖 `VSINSTALLDIR` 与 VS 专用 SegmentHeap 文件 |

## 2. vcpkg manifest 方案

根目录 `vcpkg.json` 已创建，核心决策：

| 依赖 | 声明方式 | 理由 |
| --- | --- | --- |
| `sdl3` | 目标依赖 | 窗口、输入、SDL_GPU、交换链 |
| `glm` | 目标依赖 | 数学；可用 `glm::glm` 或 header-only 目标 |
| `tinygltf` | 目标依赖 | glTF 2.0 解析；传递引入 nlohmann-json、stb |
| `shader-slang` | **host 依赖** | 只用于构建期 Slang → DXIL/SPIR-V 编译；不链接、不随程序发布 |

补充说明：

- **baseline 固定**：所有版本由 manifest 的 `builtin-baseline` 决定，避免不同机器解析到不同端口版本。升级 baseline 是单独变更，必须重新跑 M0/M1 验收。
- **不直接声明 stb/nlohmann-json**：当前方案由 tinygltf 的默认图片回调使用 stb，不直接 include；若后续写自定义图片解码器，再把 `stb` 提升为直接依赖。
- **shader-slang 只作为工具**：不链接 `slang::slang`，运行期不携带 Slang 工具链；该 port 不支持静态库 + 静态 CRT 的组合，因此仅作为 host 工具使用，与目标程序的静态 CRT 不冲突。
- **manifest 安装目录**：vcpkg 在构建目录生成 `vcpkg_installed/`；构建目录已被 `.gitignore` 中的 `out/` 覆盖。不要手工修改其中的文件。
- VS 的 Open Folder 模式可能自动识别 vcpkg；但为避免环境差异，M0 仍以 preset 显式传入 toolchain 为准。

## 3. 三元组与 C/C++ 运行库

当前 `CMakeLists.txt` 设置了：

- `CMAKE_MSVC_RUNTIME_LIBRARY = MultiThreaded$<$<CONFIG:Debug>:Debug>`，即静态 CRT（`/MT`、`/MTd`）。
- `CMAKE_CXX_STANDARD 23`，但目标又被设置为 C++20；M0 统一为 C++23，避免细微语义差异。

因此：

- vcpkg 使用 **`x64-windows-static`**（静态库 + 静态 CRT）；不要使用默认 `x64-windows`（`/MD` 动态 CRT），否则会出现 `LNK2038`（RuntimeLibrary 不匹配）或进程内多份 CRT。
- Debug/Release 必须使用同一三元组；不要混用 `x64-windows` 与 `x64-windows-static` 的二进制包。
- SDL3 静态构建对应 `SDL3::SDL3-static`，vcpkg 的 `SDL3::SDL3` 会自动别名到静态目标；链接仍统一使用 `SDL3::SDL3`，减少 CMake 分支。
- GLM 默认目标是 `glm::glm`；如确认只用头文件，可选 `glm::glm-header-only`，但 M0 先与 vcpkg usage 保持一致。
- tinygltf 没有导出的 CMake config/usage；需要查找 `tiny_gltf.h` 所在 include 目录，并把实现宏放在单一编译单元。使用 v2 头文件（`tiny_gltf.h`），不启用 v3 API。

## 4. CMake 接入（M0-03 任务）

需要在 M0 完成的改动（当前尚未实施）：

1. 将 `cmake_minimum_required` 提升至 **3.25**，与现有 CMakePresets 及现代 target 写法匹配。
2. 在 `CMakePresets.json` 中注入：
   - `CMAKE_TOOLCHAIN_FILE = $env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake`
   - `VCPKG_TARGET_TRIPLET = x64-windows-static`
   - 保持 manifest 模式，确保构建目录内安装依赖。
3. 消除 preset 对 `%VSINSTALLDIR%` 与 `SegmentHeap.cmake` 的硬依赖；保留 VS 开发环境用法，同时提供可独立复现的 Ninja preset。
4. 统一 C++23，移除目标级 C++20 覆盖；保留 `/utf-8`，增加 `/W4`，并为第三方头文件标记 SYSTEM。
5. 拆分 `mr_core`（静态库）与 `mr`（可执行文件）；源文件目录按架构文档组织。
6. 配置资产复制与运行目录：
   - 构建后把 `assets/` 复制/链接到可执行文件旁；
   - 开发期允许通过启动参数覆盖资产根；
   - 不依赖调用者的当前工作目录。
7. 接入着色器构建目标，使其成为 `mr` 的依赖（见 §5）。
8. 加入 CTest 目标；M0 至少运行数学与路径测试。
9. Debug/Release 双配置通过；Debug 保留验证层，Release 关闭调试层但保留错误日志。

**不引入的构建复杂度**：M0 不引入预编译头、模块、代码生成式反射、自动资产扫描或跨平台 CI；这些在有明确收益后再评估。

## 5. 着色器工具链

### 5.1 选择

- 源语言：Slang（`.slang`；共享模块与结构体放 `shaders/include`）。
- 编译：构建期调用 vcpkg host 工具 `slangc`，离线生成产物。
- 产物：DXIL（D3D12 运行）、SPIR-V（先做编译校验，Vulkan 里程碑直接使用）；Metal 里程碑再生成 MSL/metallib。
- 入口点：`vsMain`、`fsMain`、`csMain`（只约定命名，不在文档阶段写实现）。

### 5.2 CLI 能力（已核对 Slang 官方 CLI 文档）

| 参数 | 用途 |
| --- | --- |
| `-target dxil` / `-target spirv` | 输出格式；本项目首期同时生成 DXIL 与 SPIR-V |
| `-profile sm_6_0` | DXIL 的 shader model；起步 6.0，需要 half/wave 特性时再提高 |
| `-stage vertex / fragment / compute` | 着色器阶段 |
| `-entry vsMain` | 入口函数名；每个入口显式指定 |
| `-I shaders/include` | 解析 `#include` 与 `import` 的搜索路径 |
| `-matrix-layout-column-major` | 与 GLM 列主序一致；共享模块内仍显式标注 `column_major` |
| `-g` | Debug 构建生成调试信息 |
| `-reflection-json` | 输出反射信息，用于核对资源槽位与常量大小 |
| `-depfile` | 生成 Makefile 依赖，覆盖 `import` 的模块，保证增量构建正确 |
| `-o` | 输出文件路径 |

跨后端布局：SPIR-V 侧评估 `-fvk-use-dx-layout`，使常量缓冲打包尽量接近 DXIL；最终以反射 JSON、C++ `static_assert` 与 D3D12/Vulkan 两端实测共同冻结，不凭默认行为假设。

### 5.3 DXIL 签名与验证

- D3D12 运行时通常只接受已签名且通过验证的 DXIL（开发者模式例外）。Slang 官方文档说明 SDK 提供 `dxil.dll` 验证器，可对通过验证的二进制签名。
- M0 必须走通 `slangc → DXIL → 签名/验证 → D3D12 加载` 全链路，并确认 vcpkg 安装的 `slangc` 是否自动完成该步骤；若未自动完成，需在构建目标中补充显式签名步骤。
- 开发者模式只能作为本机诊断手段，不能作为发布路径。构建日志必须记录签名工具版本与产物校验结果。
- 产物加载失败时输出文件名、stage、target、SDL 错误信息，便于区分“签名问题”与“绑定/格式问题”。

### 5.4 构建集成要求

- 一个 Slang 源按 entry/stage/target 编译出多个产物；每个产物通过 `-depfile` 或显式依赖覆盖 `import` 的模块，保证增量构建正确。
- 产物输出到构建目录（如 `out/.../shaders/`），不提交到版本库。
- 任一着色器编译或 DXIL 签名失败应使构建失败，并在日志中包含文件名、stage、entry、目标格式。
- 运行时按 `SDL_GetGPUShaderFormats` 选择格式：D3D12 加载 DXIL，Vulkan 加载 SPIR-V；找不到对应产物时给出明确错误。
- 构建期 `slangc` 通过 `find_program` 或 vcpkg 安装目录发现，不写死用户路径；host 工具位于 `tools/shader-slang/` 下（按安装模式可能在 vcpkg 根 `installed/x64-windows/` 或项目 `vcpkg_installed/` 中）。
- DXIL 与 SPIR-V 均设为必需，以便尽早发现 Slang 在跨后端语义下的问题；不支持的特性应修复并登记，不能静默跳过。

### 5.5 着色器约定（与架构文档一致）

- 矩阵：GLM 列主序；Slang `column_major`；固定乘法顺序；共享模块集中声明，禁止各 shader 自定义。
- 资源槽位：帧常量、绘制常量、材质常量、光源、材质纹理、阴影/环境、采样器一次冻结；SDL_GPU pipeline 的 uniform/sampler/storage 数量必须与 Slang 声明一致。
- 默认纹理：白/黑/平坦法线由 C++ 侧提供，shader 不为缺图增加分支。
- 色彩空间：baseColor/emissive 纹理按 sRGB 采样；normal/MR/AO 线性采样；HDR 目标线性；tonemap 后只做一次输出编码。
- 首期不做运行时着色器编译/热重载；正式渲染链不链接 Slang 工具链，热重载仅作为开放项评审。

## 6. 资产目录与运行约定

建议布局：

```text
assets/
├─ models/        # .glb/.gltf、.bin、引用图片
├─ textures/      # 独立测试/环境纹理
├─ environments/  # 环境立方图/IBL 源（M2）
└─ shaders/       # Slang 源（产物在构建目录）
shaders/include/  # Slang 共享模块/结构体
```

运行约定：

- 入口模型 URI 相对模型文件解析；外部 bin/图片必须在资产根内；GLB 优先，减少路径与打包问题。
- 入口 GLB/GLTF 通过 SDL IO 读取，再交给 tinygltf 内存解析；外部 URI 通过自定义文件回调，避免 Windows 非 ASCII 路径的编码问题。
- 运行根目录由 `SDL_GetBasePath` 得到；开发期可覆盖到源码 `assets/`。**不要依赖 shell 当前目录。**
- Linux 文件系统大小写敏感；资产 URI 与磁盘文件名必须严格一致，Windows 开发时也要按此规范保存。
- 大模型/图片是否入库需在 M1 决定：推荐使用独立下载/构建步骤 + 许可证清单，避免仓库膨胀；测试用小型资产可入库。
- 样例资产许可证逐项记录；不引入来源不明的模型。

## 7. 构建验证顺序（M0）

1. 在 VS Developer 终端中让 vcpkg 解析 manifest；确认版本与 host 工具路径。
2. 用静态三元组完成一次干净 CMake 配置。
3. 编译 Debug，确认静态 CRT 无冲突、tinygltf 实现只编译一次、SDL3 链接成功。
4. 编译着色器，确认 DXIL 与 SPIR-V 产物生成，DXIL 通过签名/验证并能被 D3D12 加载。
5. 运行最小程序：窗口 + 交换链 + 纹理立方体。
6. 开启 GPU 验证/调试层运行 10 分钟，覆盖 resize/最小化/全屏/退出。
7. 编译 Release，记录基线 FPS 与资源占用；与 Debug 行为对比。
8. 重复一次从空 `out/` 开始的构建，确认可复现。

## 8. 常见问题与预防

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `LNK2038` / `RuntimeLibrary` 不匹配 | `/MT` 工程链接了 `/MD` 的 vcpkg 包 | 统一使用 `x64-windows-static`；清理旧构建目录 |
| 找不到 `cl.exe`/`ninja` | 未进入 VS 开发终端 | 用 Developer PowerShell，或让 preset 使用 VS generator |
| CMake 找不到 vcpkg 包 | 未注入 toolchain 或 triplet 不一致 | 检查 preset 的 toolchain/triplet；删除旧缓存重配 |
| 找不到 `slangc` | host 依赖尚未安装或路径写死 | 先完成 manifest 安装；用 `find_program` 查找 `tools/shader-slang` 目录 |
| DXIL 编译成功但 D3D12 加载失败 | DXIL 未签名/验证失败，或 shader model 不受支持 | 检查签名步骤与 `dxil.dll` 版本；降低 `-profile`；对照 SDL 错误日志 |
| shader 编译成功但运行黑屏 | 绑定布局/入口/矩阵/深度约定不一致 | 用 M0 约定测试逐一排查；先跑纯色立方体 |
| 纹理上下颠倒 | 对 SDL_GPU 做了多余的 V 翻转 | SDL_GPU UV 左上原点；加载路径保持不翻转 |
| 颜色发灰/过曝 | 双重 sRGB 或缺少输出编码 | 确认纹理 sRGB 标记与交换链格式，只编码一次 |
| 模型正面看不见/法线黑 | 绕序或法线矩阵错误 | 用双面网格确认 cull/front_face；检查逆转置法线矩阵 |
| 阴影漏光/痤疮 | bias/normal offset/阴影图分辨率不匹配 | 调 normal offset 优先于大 bias；增加调试视图 |
| 设备创建失败 | 驱动/远程桌面/缺少 D3D12 组件 | 更新驱动；安装 Graphics Tools（可选功能）；记录 SDL 错误 |
| 非 ASCII 路径加载失败 | 标准流路径编码 | 用 SDL IO + tinygltf 文件回调；资产根统一 UTF-8 |
| 构建极慢/依赖重装 | 每次改 manifest 或使用不同 triplet | 固定 triplet、启用 vcpkg 二进制缓存；manifest 变更单独提交 |

## 9. 版本与升级策略

- vcpkg baseline 升级必须单独评审：记录 sdl3 / shader-slang / tinygltf / glm 版本变化，重跑 M0 约定测试与 M1 样例回归。
- `shader-slang` 为 `2026.7.1#1`：仅作构建工具，若 CLI/输出或 DXIL 签名行为变化，更新构建集成并重新生成全部着色器；不把其库链接进运行时。
- 不使用系统的 SDL/GLM 头文件；避免与 vcpkg 版本混用。
- CMake 最低版本与 preset 版本保持一致；修改 presets 时同步更新本文档。

## 10. 与文档其他部分的关系

- 功能与验收：见 [实施清单](implementation-checklist.md)。
- 模块边界、坐标/颜色约定、风险：见 [架构分析](architecture.md)。
- 依赖清单的最终事实来源：根目录 [vcpkg.json](../vcpkg.json)。
