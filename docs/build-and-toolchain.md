# 构建与工具链

本文记录已落地的构建方案、实际验证结果与已知坑点（2026-10-27）。M0 垂直切片、M1 静态 glTF PBR 查看器、M2 全部十项（阴影、阴影调试、IBL、天空、实例化、OIT、点光/聚光、材质扩展、MSAA 离屏解析、性能与回归）与 M3 全部十一项（节点动画、GPU 蒙皮、变形目标、异步加载、GPU mip、KTX2/BasisU、Draco、后处理、多级 LOD/剔除、大场景基准与长稳、调试可视化）均已可构建运行；M0 的七项工程基线收尾（资源账本与泄漏报告、Debug 断言、多资源上传、按 key 的管线缓存、分段计时、构建期 DXIL 验证、Alt-Tab/退出重开窗口门禁）已于 2026-10-27 由 `bash out/m0-close-verify.sh` 一次验绿（`M0 close verify: PASS`），M1 的补做收尾项 M1-08「按路径键控的资产注册表」同日由 `bash out/m1-08-verify.sh` 验绿（`M1-08 verify: PASS`，并内嵌重跑 M0 收尾门禁），唯一遗留是运行期 DXIL 签名（§5.3）；尚未实现的条目以[实施清单](implementation-checklist.md)为准。

## 1. 本机环境与实际状态

| 项目 | 现状 |
| --- | --- |
| 平台 | Windows 10.0.26220 x64；Visual Studio 18，MSVC 14.51.36231 |
| vcpkg | `VCPKG_ROOT=E:\sdk\vcpkg`；baseline `45f9f39362a4c52e2b1fbe57b7e649db7f3d96d4` |
| CMake / Ninja | 随 VS 安装；需在 VS Developer 终端中使用（`cl.exe`、`ninja` 在 PATH） |
| 依赖版本 | sdl3 3.4.14、glm 1.0.3、tinygltf 3.0.0、ktx 4.4.2、draco 1.5.7#1、shader-slang 2026.7.1#1（host）、directx-dxc 2025.03.25#3（host，由 shader-slang 传递安装） |
| 安装位置 | `out/vcpkg_installed/x64-windows-static/`；host `slangc` 在 `out/vcpkg_installed/x64-windows/tools/shader-slang/slangc.exe`；构建期 DXIL 校验用的 `dxil.dll` 在 `out/vcpkg_installed/x64-windows/bin/dxil.dll`（DXC 1.9） |
| 工程状态 | CMake 3.25、C++23、Ninja、`/W4 /permissive- /utf-8`、静态 CRT；目标 `mr_core` + `mr` + 五个测试可执行文件（`mr_tests`/`mr_asset_tests`/`mr_render_tests`/`mr_loader_tests`/`mr_registry_tests`）；**2026-11-01 M7-00 S1 追加** `libmr`（SHARED，`OUTPUT_NAME mr` → `abi/mr.dll` + 导入库 `abi/mr.lib`，PRIVATE 链 `mr_core`）与 `mr_api_host`（C11 可执行文件，源在 `sample/api/host.c`，只 include `include/mr/`、只链 `libmr`），另加一条 `configure_file` 生成 `out/build/<preset>/include/mr/mr_version.h`。警告口径不变：`/W4` 零警告仍是 CI 判据；`/utf-8` 来自 `mr_build_options` 的 PRIVATE 侧、不传给 `libmr`/宿主，所以公开头 `include/mr/*.h` 必须纯 ASCII（中文注释会让 C 宿主编译吃 `warning C4819`，S1 首轮实测踩过）；**同日 S2 追加** `mr_capi_tests`（第 6 个测试可执行文件，`C_STANDARD 11`，源 `tests/test_capi.c`，只 include `include/mr/`、只链 `libmr` 的导入库，落 `abi/`）与 `add_test(NAME mr_capi ...)`，`CMakeLists.txt:382-391` 另在配置期派生 `out/build/<preset>/api-manifest.txt`（4 行 58 B、CRLF，形状照 `:261` 的 `shader-manifest.txt`）；**同日 S3 追加** `mr` 可执行目标的源从 `src/app/main.cpp` 迁到 `sample/app/main.cpp`（`CMakeLists.txt:321`），资源脚本同批迁成 `sample/app/mr.rc.in`（`configure_file` 现 `:335`；`:333 → :335` 只是 `add_executable` 上方新增两行理由注释造成的位移），两份文件逐字节不变、`src/app/` 目录已不存在，目标名 `/W4` 口径与测试目标数量都不受迁移影响。 |
| 运行产物 | `out/build/x64-debug/bin/mr.exe`、`out/build/x64-release/bin/mr.exe`；`shaders/`、`assets/`（含 `models/`）复制到 exe 旁；Release 另产出 `bin/mr.map`（链接器 `/MAP`，M4-07 崩溃信息块的离线符号化用）；S1 起另有 `out/build/x64-<cfg>/abi/{mr.dll,mr.lib,mr_api_host.exe,shaders/}`（Release 实测 `mr.dll` 5,666,816 B / `mr.lib` 2,214 B / `mr_api_host.exe` 151,040 B / `abi/shaders` 950,346 B）——故意落在 `abi/` 而不是 `bin/`，`bin/*.dll` 保持 0 份，M4-06 的零 DLL 普查与 M4-04 的 134 文件包体白名单因此不受影响；`assets/`（19.3 MiB）不复制，由编译期宏 `MR_HOST_ASSET_ROOT` 指回 `bin/`；**S2 起 `abi/` 另含 `mr_capi_tests.exe`**（Release 实测 143,872 B、Debug 1,238,016 B，Debug 同集还带 `.ilk`/`.pdb`），配置期清单在 `out/build/x64-<cfg>/api-manifest.txt`（两配置 md5 相同），普查命令与判据见下面的 `tools/check_capi.py` 条目与清单「S2 实施快照」；**同日 S3** 的迁移只改 `mr` 目标的源目录（`src/app/` → `sample/app/`），`bin/mr.exe` 的路径、文件名、PE 资源、console 子系统与 `bin/mr.map` 的位置都不变 |
| 实测 GPU | NVIDIA GeForce GTX 1650 4 GiB，驱动 32.0.16.2101；D3D12 后端 |
| 参考 CPU / RAM | Intel Core i7-9750H（6C/12T）、23.9 GiB；M2-10 与 M3-10 的性能预算均以此组合冻结 |

## 2. vcpkg manifest 方案

根目录 `vcpkg.json` 固定 baseline，依赖声明：

| 依赖 | 声明方式 | 理由 |
| --- | --- | --- |
| `sdl3` | 目标依赖 | 窗口、输入、SDL_GPU、交换链 |
| `glm` | 目标依赖 | 数学；使用 `glm::glm` |
| `tinygltf` | 目标依赖 | glTF 2.0 解析与 stb 图片解码；传递引入 nlohmann-json、stb |
| `ktx` | 目标依赖 | KTX2 容器读取与 BasisU→BC7/RGBA8 转码（libktx，`KTX::ktx`）；夹具编码器另用其写能力，不进入运行期 |
| `draco` | 目标依赖 | `KHR_draco_mesh_compression` 位流解码（Google Draco，`draco::draco`）；运行期只拉取解码对象，离线编码器另用编码能力 |
| `shader-slang` | **host 依赖** | 构建期 Slang → DXIL/SPIR-V 编译；不链接、不随程序发布 |
| `directx-dxc` | **host 依赖**（由 shader-slang 传递安装，本项目的 `find_package` 直接取用） | 提供构建期 DXIL 校验用的 `dxil.dll` 与 `dxcapi.h`；只被 host 工具 `mr_dxil_validate` 在运行期 `LoadLibrary`，不进入 `mr.exe` |
| `joltphysics` | **可选 feature 依赖**（`features.jolt`，写在 `default-features: []` 之外） | M10 刚体物理后端候选（JoltPhysics `5.6.0#1`，MIT）。默认配置不安装它：只有 `-DVCPKG_MANIFEST_FEATURES=jolt` 才进闭包，因此直接依赖仍是 7 个、许可普查仍是 14 端口 / 30 份文本、包体合同不受影响 |

补充说明：

- **baseline 固定**：所有版本由 `builtin-baseline` 决定，升级 baseline 属于单独变更，必须重跑 M0 约定测试与 M1 回归。
- **manifest 模式**：preset 设置 `VCPKG_INSTALLED_DIR=${sourceDir}/out/vcpkg_installed`，依赖安装在项目内，不读取全局 `E:\sdk\vcpkg\installed` 的目标 triplet。早期曾因缓存中的 `SDL3_DIR` 指向全局动态包而引入 `SDL3.dll` 依赖，清理构建目录后修复；排查时先检查这一项。
- **shader-slang 只作为工具**：不链接 `slang::slang`，运行期不携带 Slang 工具链。该 port 的动态链接限制只作用于 host 工具，与目标程序的静态 CRT 不冲突。
- **host 包不在目标 triplet 路径上**：`directx-dxc` 与 `shader-slang` 都装在 `out/vcpkg_installed/x64-windows/`（host triplet），`find_package(directx-dxc CONFIG REQUIRED)` 必须显式 `HINTS` 到该目录，不能用 `x64-windows-static`。vcpkg 的 config 把 `Microsoft::DXIL` 的 `IMPORTED_LOCATION_RELEASE` 拼错了，因此 CMake 先读 `IMPORTED_LOCATION_DEBUG`（两者指向同一个 `dxil.dll`），读不到才回退 RELEASE，再读不到就 `FATAL_ERROR`。`mr_dxil_validate` 只取 `Microsoft::DirectXShaderCompiler` 的 `INTERFACE_INCLUDE_DIRECTORIES`（为了 `dxcapi.h`），`dxil.dll` 在运行期 `LoadLibrary` + `DxcCreateInstance(CLSID_DxcValidator)`，因此该工具对 DXC 没有链接期依赖，`mr.exe` 也不携带它。
- **二进制缓存**：使用 vcpkg 默认的用户级二进制缓存；未配置自定义缓存或 CI 缓存。清空 `out/` 后首次构建会重新安装/解包依赖。
- **不直接声明 stb/nlohmann-json**：由 tinygltf 传递引入；若后续写自定义图片解码器，再把 `stb` 提升为直接依赖。
- **可选 feature 不改默认闭包（2026-11-02）**：`joltphysics` 以非默认 feature 进 manifest（顶层加 `"default-features": []` 与 `features.jolt`），本机 vcpkg 检出正好等于 `builtin-baseline`，所以 baseline 不动。三条 dry-run 取证：`out/m10-00-dryrun-before.log`（改前）与 `out/m10-00-dryrun-after-off.log`（改后）逐字节相同，15 行计划里没有 jolt；`out/m10-00-dryrun-on.log` 用 `--x-feature=jolt` 才多出 `joltphysics:x64-windows-static@5.6.0#1` 一行、其余 15 行不变（`vcpkg-cmake`/`vcpkg-cmake-config` 两个 host helper 已在闭包里，不新增）。真开这个 feature 属 M10，届时 `tools/collect_licenses.py` → `LICENSES/` → `docs/third-party-licenses.md` → `tools/check_licenses.py` 要同批重钉（现在实测仍是 14 端口 / 30 份文本 / 0 DLL）。另一条副作用与本机无关但值得记：`.github/workflows/ci.yml` 三个 job 的缓存 key 含 `hashFiles('vcpkg.json')`，manifest 一改，托管首跑面对的就是空缓存全量重建。

## 3. 三元组与 C/C++ 运行库

已落地：

- `CMAKE_MSVC_RUNTIME_LIBRARY = MultiThreaded$<$<CONFIG:Debug>:Debug>`，即静态 CRT（`/MT`、`/MTd`）。
- 在 `project()` 之前设置 `CMAKE_CXX_FLAGS_INIT` 与 `CMAKE_MSVC_RUNTIME_LIBRARY`，避免 MSVC 默认 `/MD` 与本项目 `/MT` 产生 `D9025` 覆盖警告；同时启用 `CMP0141` 以使用新的 MSVC 调试信息策略。
- 目标属性统一 C++23、`/W4 /permissive- /utf-8`；第三方头文件通过 SYSTEM include 避免警告洪泛。

vcpkg 必须使用 **`x64-windows-static`**（静态库 + 静态 CRT）：

- 不要混用 `x64-windows`（`/MD`）与 `x64-windows-static`，否则会出现 `LNK2038`（RuntimeLibrary 不匹配）或进程内多份 CRT。
- SDL3 静态构建由 `SDL3::SDL3` 自动别名到静态目标；`mr.exe` 的 `dumpbin /dependents` 仅包含系统 DLL（KERNEL32/USER32/GDI32/ole32 等），不含 `MSVCP*.dll`/`VCRUNTIME*.dll`。
- tinygltf 没有导出的 CMake config；CMake 用 `find_path` 查找 `tiny_gltf.h` 并以 SYSTEM include 接入，`src/asset/tinygltf_impl.cpp` 是唯一定义 `TINYGLTF_IMPLEMENTATION` 的编译单元。

## 4. CMake 接入（已实现）

`CMakePresets.json` 提供 `x64-debug` / `x64-release`，均为 Ninja + `cl.exe`，并注入：

```json
"CMAKE_TOOLCHAIN_FILE": "$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake",
"VCPKG_TARGET_TRIPLET": "x64-windows-static",
"VCPKG_INSTALLED_DIR": "${sourceDir}/out/vcpkg_installed"
```

目标划分：

| 目标 | 职责 |
| --- | --- |
| `mr_build_options` | INTERFACE：C++23、GLM 宏、`/W4 /permissive- /utf-8` |
| `mr_shaders` | ALL：调用 `slangc` 生成 DXIL + SPIR-V；`-depfile` 跟踪共享模块 |
| `mr_core` | 静态库：日志、设备、窗口、glTF/纹理导入（含 KTX2 读入/转码与 Draco 解码/注入）、路径规范化与按路径键控的资产注册表、相机、渲染器 |
| `mr` | 可执行文件：CLI、主循环、事件、相机输入映射 |
| `mr_tests` | 数学/着色器布局/绕序测试；CTest 名称 `mr_math` |
| `mr_asset_tests` | glTF 夹具与导入测试；CTest 名称 `mr_gltf`（宏注入 `MR_ASSET_DIR`/`MR_FIXTURE_DIR`） |
| `mr_render_tests` | 相机取景/视锥/相机模式测试；CTest 名称 `mr_render` |
| `mr_loader_tests` | 异步解码队列/取消/失败传播测试；CTest 名称 `mr_loader`（宏注入 `MR_ASSET_DIR`） |
| `mr_registry_tests` | 路径规范化/资产根守卫/`AssetKey`/`SceneMetadata` 快照/LRU/预算/图片视图引用计数测试（M1-08，`tests/test_registry.cpp`）；CTest 名称 `mr_registry`（宏注入 `MR_ASSET_DIR`/`MR_FIXTURE_DIR`） |
| `mr_runtime_assets` | ALL：始终把构建出的 `shaders/` 与源 `assets/` 复制到 exe 旁 |
| `mr_ktx2_encode` | 离线 KTX2 编码工具（`tools/ktx2_encode.cpp`）：RGBA8/UASTC/ETC1S 输出 + 盒式 mip 链；只供资产生成，不随程序发布 |
| `mr_draco_encode` | 离线 Draco 编码工具（`tools/draco_encode.cpp`）：读 float32/uint32 原始数组，按 POSITION/NORMAL/TEXCOORD_0 的 uniqueId 建网格并以量化位宽 0 输出 `.drc`；只供资产生成与排障，不随程序发布 |
| `mr_dxil_validate` | 仅 Windows 的构建期工具（`tools/dxil_validate.cpp`）：运行期 `LoadLibrary` 指定路径的 `dxil.dll`，用 `CLSID_DxcValidator` 校验命令行给出的每个 DXIL 容器，`--selftest` 额外要求截断容器被拒绝；是 `dxil-validated.stamp` 的执行者，无链接期 DXC 依赖，不随程序发布 |

六个测试目标均不依赖第三方测试框架（第 6 个 `mr_capi` 由 2026-11-01 的 M7-00 S2 加入，此前是五个）；前五个直接从源树读取 `assets/` 与 `tests/fixtures/`，不依赖 exe 旁副本。`mr_loader_tests` 只测 CPU 侧的 `asset::AssetLoader`（不经 device、不开窗口），因此它能在无 GPU 的环境下运行，也不参与任何像素基线；它注入 `MR_ASSET_DIR` 以便对真实资产做「异步结果 == 同步 `loadGltf`」的逐字段等值用例。`mr_registry_tests`（M1-08）同样纯 CPU：它只对 `asset::normalizePath`/`isUnderRoot`/`makeAssetKey`/`makeSceneMetadata` 与 `AssetRegistry` 的 LRU、预算、视图引用计数做值检查，用临时构造的 `Scene`/夹具真实文件成键，不建 device、不分配任何 GPU 资源（注册表本身也不持有 GPU 句柄，见架构 §5.27）。`mr_capi_tests`（M7-00 S2）是第 6 个，也是唯一一个用 C 编译的：源 `tests/test_capi.c`（169 行，C11），可见面只有 `include/mr/mr.h` 与 `libmr` 的导入库 `mr.lib`，链不到 `mr_core`、也 include 不到 `src/`；它断言的全是 ABI 形状（版本宏派生、`MrResult` 六值、`MR_DESC_INIT` 与 size-first 布局、`mr_create` 的两条入参守卫、`mr_get_last_error` 的四种容量合同含越界金丝雀），不开设备、不建窗口，因此 GPU-free runner 也跑得动（Release 0.06 s / Debug 0.10 s）。它的可执行文件落 `out/build/x64-<cfg>/abi/` 而不是 `bin/`——它加载的正是同目录那颗 `mr.dll`，同时 `bin/` 对 M4-06 的零 DLL 普查保持原样。

为支持“只改 Slang 也更新运行时着色器”，`mr_runtime_assets` 是始终运行的 custom target，并依赖 `mr_shaders`；`mr` 依赖 `mr_runtime_assets`。`mr_shaders` 的输出只出现在构建目录，源树不保存产物。

着色器 Debug 信息使用配置期变量追加 `-g`（Ninja 单配置）；不要用未加保护的生成器表达式传空参数，否则 Release 会在命令行产生空字符串，`slangc` 报 `can't deduce language for input file ''`。

## 5. 着色器工具链

### 5.1 选择与入口

- 源语言：Slang（`.slang`；共享结构在 `shaders/include/mr_shared.slang`）。
- 编译：构建期调用 vcpkg host 工具 `slangc`，运行时无 shader 编译器。
- 入口：`VSMain`、`PSMain`、`CSMain`（compute）；每个入口显式指定 stage。
- 产物：`<name>.<stage>.dxil` 与 `<name>.<stage>.spv`，stage 后缀把 `vertex`/`fragment`/`compute` 映射为 `vert`/`frag`/`compute`；当前为 `scene`、`scene_morph`（只有 vertex）、`scene_skin`（只有 vertex）、`scene_skin_morph`（只有 vertex）、`oit`（只有 fragment）、`shadow`、`shadow_morph`（只有 vertex）、`shadow_skin`（只有 vertex）、`shadow_skin_morph`（只有 vertex）、`sky`、`sky_cube`、`tonemap`、`shadowmap_debug`、`overlay_line`、`ibl_filter`、`brdf_lut`、`mip_copy` 的 vert/frag、`mip_filter` 的 compute，以及 M3-08 的 `bloom_prefilter`、`bloom_downsample`、`bloom_upsample`、`fxaa` 的 vert/frag 与 M3-09 的 `cull` compute 与 M5-03 的 `transmission`（只有 fragment）与 M6-01 的 `cluster_build`（只有 compute，Forward+ 激活时每帧驱动分簇；`--cluster-probe` 只做回读诊断）与 `scene_fp`/`oit_fp`/`transmission_fp`（只有 fragment 的 Forward+ 变体），与 M6-04 的 `scene_mat0`/`scene_mat1`（只有 fragment 的窄档材质变体：各先 `#define MR_MAT_SLOTS 0|1` 再 include 原封不动的 `scene.slang`），与 M6-03 的 `prepass`（只有 fragment 的深度-法线 G-buffer，运行期复用 `scene` 的顶点入口，因此不产出顶点条目）、`ssao`/`ao_blur`（两条 compute）与 `scene_ao`/`scene_fp_ao`/`oit_ao`/`oit_fp_ao`/`transmission_ao`/`transmission_fp_ao`（六份 AO 片元孪生：各先 `#define MR_SCREEN_AO 1`、Forward+ 那三份再加 `#define MR_FORWARD_PLUS 1`，然后 include 原封不动的入口源码），共 53 个入口（53 个运行时文件，DXIL 与 SPIR-V 各一份共 106 个构建产物）。这句在 M6-03 之前是「44 个入口 / 88 个构建产物」（`out/m6-03-shader-delta.txt` 是那 9 份新产物的 18 行哈希 + 3 行注释），再往前是「42 个入口 / 84 个构建产物」，那两条包装入口就是 M6-04 的四份新产物（`out/m6-04-shader-delta.txt` 4 行）。`scene_morph`/`scene_skin`/`scene_skin_morph` 与 `shadow_*` 同族是薄包装：先 `#define MR_MORPH 1` 与/或 `#define MR_SKINNING 1` 再 include 基础 `scene.slang`/`shadow.slang`，按需启用增量属性、变形状态块与调色板绑定；因此四个顶点变体共享同一份基础源码与像素阶段。构建目录里可能残留早期 `scene.vertex.*`、`tonemap.fragment.*` 或 `ibl_env.*` 命名的旧产物，运行时不会加载。M3-11 只在 `scene_shade.slang` 与 `tonemap.slang` 各加一个 uniform 分支（`SceneFramePS` 208 → 224 B 的 `debugParams`、`TonemapPSUniforms` 复用尾部 padding 的 `debugView`），入口与产物数量不变（37/74）；78 份产物对 M3-10 快照恰好 6 份变化——`scene.frag`/`oit.frag`/`tonemap.frag` 的 DXIL 与 SPIR-V，`oit.frag` 因 include 共享 `scene_shade.slang` 一并重编。M5-01/M5-02 各把 scene/oit/shadow 三个片元的 DXIL 与 SPIR-V 重切（共 6 份），M5-03 在此之上新增 `transmission.frag.{dxil,spv}` 两份，M5-04 不新增入口、只原地重钉这两份（那一轮的累积快照 `out/m5-04-shader-md5.txt` 为 80 行 = 76 现役 + 4 退役；现役累积快照是 M6-03 的 `out/m6-03-shader-md5.txt`，110 行 = 106 现役 + 4 份退役 `ibl_env.*`（M6-04 那一轮的 92 行 = 88 现役 + 4 退役，其中 88 行一字未动））。

### 5.2 实际 CLI 参数

| 参数 | 用途 |
| --- | --- |
| `-target dxil` / `-target spirv` | 输出格式；两者都在构建期生成 |
| `-profile sm_6_0` | DXIL shader model |
| `-stage vertex / fragment / compute` | 着色器阶段 |
| `-entry VSMain / PSMain / CSMain` | 入口函数名 |
| `-matrix-layout-column-major` | 与 GLM 列主序一致 |
| `-I shaders/include` | 共享模块搜索路径 |
| `-depfile <output>.d` | 增量构建依赖 |
| `-g` | 仅 Debug 构建生成调试信息 |
| `-fvk-use-entrypoint-name` | **仅 `-target spirv`**：Slang 默认把 SPIR-V 的 `OpEntryPoint` 改名为 `main`，而 SDL 把 `createInfo.entrypoint` 原样填进 `VkPipelineShaderStageCreateInfo::pName`，产物必须保住源码里的 `VSMain`/`PSMain`/`CSMain`/`FSMain`（M4-01，见架构 §5.30） |
| `-DMR_VULKAN` | **仅 `-target spirv`**：组合采样器分支的宏。**不能用 `__HLSL__` 分目标**——实测两个目标都定义它，于是同一份 `.slang` 在 DXIL 下仍会拿到 Vulkan 的声明 |
| `-o` | 输出路径 |

`-reflection-json`、`-fvk-use-dx-layout` 尚未接入，后续做布局核对时再启用（SPIR-V 侧的布局核对不走反射，而是用 `out/m4-01-spv-census.py` 自己解析产物，见 §5.5 与架构 §5.30）。

示例（由 CMake 生成，同一份 `scene.slang` 的两个目标）：

```text
slangc.exe -target dxil -profile sm_6_0 -entry VSMain -stage vertex \
  -matrix-layout-column-major -I <src>/shaders/include \
  -depfile <build>/shaders/scene.vert.dxil.d -o <build>/shaders/scene.vert.dxil \
  <src>/shaders/scene.slang

slangc.exe -target spirv -profile sm_6_0 -entry VSMain -stage vertex \
  -matrix-layout-column-major -I <src>/shaders/include \
  -fvk-use-entrypoint-name -DMR_VULKAN \
  -depfile <build>/shaders/scene.vert.spv.d -o <build>/shaders/scene.vert.spv \
  <src>/shaders/scene.slang
```

`-profile sm_6_0` 对两个目标都传（`CMakeLists.txt:144` 在 `foreach(target_format IN ITEMS dxil spv)` 内是无条件的），Slang 在 `spirv` 下忽略它；只有 `-fvk-use-entrypoint-name -DMR_VULKAN` 两个开关是 `spv` 分支独有的（`CMakeLists.txt:135-138`）。

### 5.3 DXIL 验证与签名现状（重要）

构建期**验证**已落地（M0-05，2026-10-27）：

- `slangc` 产出的 53 个 DXIL 容器在每次构建后由 host 工具 `mr_dxil_validate`（`tools/dxil_validate.cpp`）送进 `dxil.dll` 的 `CLSID_DxcValidator`——与 D3D12 运行期加载器走的是同一个校验代码。实测两配置的干净构建都打印 `Validating 53 DXIL container(s)` → `DXIL validated: 53/53 container(s)`（出处 `out/m6-03-verify/build-release.log` 与 `out/m6-03-verify/build-debug.log`，2026-11-02 的 `--clean-first` 干净构建）。（**2026-11-02 M6-03 口径**：53 是给 AO 登记一份预渲染片元、六份 AO 片元孪生与两条 compute 之后的现役值。**同一天的 M6-04 口径**：那之前是 44，即 M6-04 给两条窄档材质入口登记四份产物之后；实测出处 `out/m6-04-verify/build-release.log`。**2026-11-01 口径**：再之前是 42，即 M6-01 给 Forward+ 登记八份产物之后；这一节原来写的 38 与那两条 `Validating 38`/`38/38` 是 M5-06 那一轮的实况，实测出处 `out/m5-03-verify/build-{release,debug}.log` 与 `out/m6-01-verify/build-release.log`（2026-11-01 复跑重生成），历史日志里的 38 按历史记录保留。另一条同批的口径变化：`.dxil` 的**逐字节**断言只在同一台机器、同一份 `dxcompiler.dll`、增量构建立得住——本机有 4 份 `dxcompiler.dll` 就会产 4 种字节流（M6-04 P0-a 实测 `0 of 42` 全部归因于探针自己解析到的那份），所以现役门禁对 106 份产物做的是「对累积快照 0 changed」的哈希比对，不是跨环境逐字节承诺；SPIR-V 一侧不受影响，两环境可复现。）
- 工具带 `--selftest`：把首个容器截掉 1 字节后必须被拒绝，实测报 `DXIL selftest: truncated container rejected (7196 -> 7195 bytes)`、校验器以 `0x80AA000D: Validation failed.` 拒绝。缺少这一条自检就无法区分「全部通过」与「校验器根本没生效」。只截 1 字节——更深的截断会让 `dxil.dll` 读到 DXIL part 表之外而崩溃，因此每次校验调用都包在 SEH 里，进程崩溃同样算失败。
- 校验挂在 `mr_shaders` 的 `dxil-validated.stamp` 上（见 §5.4），任何容器不合格即中断构建；`out/m0-close-verify.sh` 另从 `build.ninja` 里取 stamp 的输入表逐文件复校一次，不按目录 glob 计数（构建目录里可能有退役的 `ibl_env.*` 四份，目录 glob 因此大于登记数——M5 时代是 glob 80 / 登记 76，M6-01 起登记 84、M6-04 起 88、M6-03 起 106；2026-11-01 与 2026-11-02 的干净配置树里那四份退役产物都缺席，所以 glob 与登记数相等（84 / 106），M6-03 一侧的证据是 `out/m6-03-verify/census.log` 的 `checked modules: 53, orphans: 0`，见架构 §12 第 34 条 ③ 与第 52 条）。

运行期**签名**在当前工具链不可得，实测三条证据（架构 §12 第 34 条 ①）：

- 本机 `dxil.dll`（DXC 1.9，版本 1.9、flags 0）的 `IDxcValidator::Validate` 在默认与 `InPlaceEdit` 两种 flags 下都返回**逐字节不变**的容器，不写 `SIGN` part。
- DXC 2026 的 `dxc.exe` 自己编译的产物同样没有 `SIGN` part。
- 用 DXC 1.8 的校验器验证 Slang 1.9 生成的 DXIL 直接被 `0x80aa0009` 拒绝，即旧签名器与新编译器的容器格式不兼容。

因此：

- 在 Windows **开发者模式**下，D3D12/DXIL 加载器接受未签名产物；本机所有像素基线与门禁都在这一前提下取得，关闭开发者模式后的加载行为仍未验证——M4-04 已用发布包做了一次可复现的重估（包内 37 个容器 0/37 带 `SIGN` part），结论是签名问题未解决，也不能把开发者模式当作发布方案。
- 加载失败时 `Device::createShader` 会输出文件路径、stage/entry 与 SDL 错误，便于区分签名问题与绑定问题。

SPIR-V 状态（M4-01，2026-10-28 起）：

- 55 个 `.spv` 口径（53 个现役 + 2 个退役的 `ibl_env.*`）与 DXIL 在同一次构建里成对产出。构建期**没有** SPIR-V 校验步骤（没有接入与 `dxil.dll` 等价物），布局核对由 `out/m4-01-spv-census.py --check` 逐模块比对期望表 `out/m4-01-spv-expected.txt`（M6-01 就地重裁为 44 行，2026-11-02 M6-04 重裁为 46 行——两条窄档入口各加一行，**同日 M6-03 再重裁为 55 行**——一份预渲染片元、六份 AO 片元孪生与两条 compute 各加一行；现役实测 `checked modules: 53, orphans: 0`、`expected table rows: 55`、`retired rows: 2 absent` → PASS，出处 `out/m6-03-verify.log` 的「SPIR-V layout census」段与 `out/m6-03-verify/census.log`），并附一组与期望表无关的结构判据（binding 紧凑、类别合法、在用模块不许叫 `main`、入口名必须命中 `src/` 实际传入的字符串）。
- **`--driver vulkan` 在 Windows 上可用**，门禁是 `out/m4-01-verify.sh`（机制见架构 §5.30，数字见清单「M4-01 Vulkan 运行验证验收快照」）；自 M4-09 起它还是**不传 `--driver` 时的默认后端**（Windows 优先 `vulkan`、失败才回退 `direct3d12`，默认路径自己的门禁是 `out/m4-09-verify.sh`）。要点是 SDL_gpu 的 Vulkan 后端**不做反射**：描述符布局完全由 `src/` 报上去的四个计数推导，所以着色器必须按它的形状写——采样槽在 `MR_VULKAN` 分支声明成组合类型 `Sampler2D<T>`/`SamplerCube<T>`（DXIL 分支保持分离声明），入口名保住源码里的名字，`SV_VertexID` 下调产生的 `Capability DrawParameters` 与 `mip_filter` 的 `StorageImageRead/WriteWithoutFormat` 由 `src/gpu/device.cpp:36-77` 手工镜像的 `SDL_GPUVulkanOptions` 打开（不引入 `vulkan-headers`，因此 M4-06 的许可普查不受影响）。
- 原结论「不能直接运行」还剩两半是活的：两后端**不逐字节相同**（差值集中在几何边缘，架构 §10.14、诊断 `out/m4-01-edge-diagnostic.py`），且 `--hidden` 窗口下 Vulkan 拿不到交换链纹理（§8 与架构 §12 第 37 条 ⑤）。

### 5.4 构建集成

- `mr_add_shader_variant(name stage entry)` 为每个阶段/目标组合创建 `add_custom_command`，输出到 `${CMAKE_BINARY_DIR}/shaders`。两个目标共用同一条命令模板，差别只在 `format_flags`（`CMakeLists.txt:135-138`：`spv` 追加 `-fvk-use-entrypoint-name -DMR_VULKAN`，`dxil` 为空串），因此**任何一次构建都同时产出两份产物**，与运行期选哪个驱动无关；反过来说，只在 Vulkan 分支写的声明也会在每个 DXIL 构建里被编译一次，条件编译写错不会「等切了驱动才发现」。
- `DEPFILE` + `DEPENDS` 覆盖 Slang 源与 `shaders/include/*.slang`；任一着色器编译失败会中断构建，并显示源文件、stage、entry、target。
- **DXIL 验证是构建图的一条边**（仅 WIN32）：函数把每个 `.dxil` 输出累积到 `MR_SHADER_DXIL_OUTPUTS`，随后为 `${MR_SHADER_OUTPUT_DIR}/dxil-validated.stamp` 创建 `add_custom_command`，命令为 `mr_dxil_validate --dxil ${MR_DXIL_DLL} --selftest <全部 dxil>` + `cmake -E touch`，`DEPENDS mr_dxil_validate` 与全部 DXIL 输出；`mr_shaders` 的 ALL 目标同时依赖着色器产物与该 stamp（`CMakeLists.txt:196-213`）。非 Windows 只依赖产物，不建校验目标。
- `VALIDATING` 的评论字段打印 `Validating ${MR_DXIL_COUNT} DXIL container(s)`，计数直接来自登记条数，因此「53」是构建图的值而非脚本里的常量（M5 时代同一句话里的数字是 38，M6-01 那一轮是 42，M6-04 那一轮是 44）。
- **注意**：`--clean-first` 不会删除退役产物，只重新登记当前的 53 个 DXIL；按目录 glob 的旧脚本在留有退役产物残留的树里会因此看到比登记多的文件（M5 时代是 glob 80 对登记 76）。2026-11-02 M6-03 的干净 Release 树里 4 份退役 `ibl_env.*` 已不在 `out/build/x64-release/shaders`（实测 `.dxil` 53 + `.spv` 53、`ibl_env` 0 份），退役只作为累积快照 `out/m6-03-shader-md5.txt` 110 行里的 4 行与 SPIR-V 期望表 55 行里的 2 行存在。M0 门禁改为读 `build.ninja` 中 stamp 行的输入表逐文件复校。
- 运行时按 `SDL_GetGPUShaderFormats` 选择扩展名（D3D12 → `.dxil`，Vulkan → `.spv`，Metal 后续）；加载路径为 exe 旁 `shaders/`，缺文件时明确报错，不静默回退。
- Debug 产物带 `-g`；Release 不带调试信息。

### 5.5 着色器布局与绑定约定

已固化并验证（详细设计见[架构分析](architecture.md) §5.6）：

- 矩阵列主序；C++ 侧 `shader_types.h` 与 Slang 结构体逐字段对应，并用 `static_assert` 校验可平凡拷贝与大小/偏移：`SceneFrameVS` 64 B、`SceneDrawVS` 144 B（128 B 矩阵列 + 4 B `skinOffset` + 4 B `morphOffset` + 8 B padding）、`SceneFramePS` 208 B、`SceneMaterialPS` 224 B（4×float4 头 + `uvTransformA[5]` + `uvTransformB[5]`）、`SceneLightPS` 64 B、`SceneLightsPS` 528 B、`SkyPSUniforms` 64 B、`TonemapPSUniforms` 16 B、`ShadowDebugPSUniforms` 16 B、`SkyCubePSUniforms` 96 B、`IblFilterPSUniforms` 32 B。这些断言只写在头文件里（结构的唯一定义处），测试不再用运行期数值复述——重复的一份期望值会在字段变化后失效并漂移（见 §8）。
- D3D12 binding space：顶点 `b0, space1`（帧）；蒙皮顶点调色板 `t0, space0`（`StructuredBuffer<float4x4>`，`SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ`，管线 `num_storage_buffers = 1`，`SDL_BindGPUVertexStorageBuffers` 绑定原始 `SDL_GPUBuffer*` 数组）；像素 UBO `b0/b1/b2, space3`（帧/材质/灯光）；像素纹理 `t0..t4, space2` 与 `s0..s4, space2`（baseColor、MR、normal、occlusion、emissive 各一对）；阴影图 `t5/s5, space2`（scene 采样、shadow 通道只绑定 baseColor）；IBL 三张贴图 `t6..t8/s6..s8, space2`。灯光缓冲 `SceneLightsPS`（`counts` + 8 × 64 B）由 scene 与 OIT 片元共享，sky/tonemap/shadow/debug 不声明。OIT 片元与 scene 片元用**完全相同**的常量与九类纹理绑定（`oit.frag` 只把 `shadeScene` 的结果写进两张累加目标），因此复用同一份 `bindSceneResources`。sky 与 tonemap 使用 `b0, space3`；tonemap 另采 HDR 纹理 `t0/s0, space2` 与两张 OIT 累加纹理 `t1/s1`（`RGBA16F`）、`t2/s2`（`R16G16_FLOAT`），`--no-oit` 或该帧累加目标缺失时后两槽指向 1×1 占位贴图并把 `oitEnabled` 置 0。shadow-map debug 片元用 `b0, space3` + 阴影图 `t0/s0, space2`；overlay line 顶点用 `b0, space1`，无片元资源。M2-05 起 per-draw 变换不再是 `b1, space1` 的 UBO，而是 vertex slot 1 的实例流，两个顶点阶段的 `num_uniform_buffers` 都是 1；scene/OIT 片元的 uniform 数由 2 增至 3（帧/材质/灯光）。蒙皮变体额外在顶点阶段绑定调色板 storage buffer，静态变体不声明该槽。M3-03 起顶点阶段的 storage buffer **按变体各自紧凑编号**（不是全局统一编号），由 `Renderer::bindVariantStorage` 在切管线时重绑：静态 0 个；`scene_morph`/`shadow_morph` 2 个 = 增量 `morphDeltas`（`t0, space0`）+ 状态 `morphState`（`t1, space0`）；`scene_skin`/`shadow_skin` 1 个 = 调色板（`t0, space0`）；`scene_skin_morph`/`shadow_skin_morph` 3 个 = 调色板（`t0`）+ 增量（`t1`）+ 状态（`t2`），因此每个变体的 `num_storage_buffers` 必须与其实参声明一致。`morphState` 是每帧重建的 `StructuredBuffer<float4>`：每个几何块 1 个头部 float4（`asuint` 还原出 `deltaBase, vertexBase, targetCount | layout<<16, 0`）加 `ceil(targetCount/4)` 个权重 float4，2 帧在飞各一份，与调色板同样经 transfer buffer 每帧全量上传；`--no-morph` 或场景无 morph 几何时两者都不分配。
- SPIR-V 侧的集合号不是「约定」而是 **SDL 的推导结果**：SDL_gpu 的 Vulkan 后端不反射，图形管线固定 4 个 set（set0 = 顶点 read 类、set1 = 顶点 uniform、set2 = 片元 read 类、set3 = 片元 uniform），compute 固定 3 个（set0 = read、set1 = write、set2 = uniform），同类内 binding 从 0 紧凑递增，采样一律 `COMBINED_IMAGE_SAMPLER`、只读 storage texture 一律 `SAMPLED_IMAGE`、uniform 一律 `UNIFORM_BUFFER_DYNAMIC`（逐行出处见架构 §5.30）。源码写法因此是：`[[vk::binding]]` 显式给号（顶点 UBO set 1、片元 read 类 set 2、片元 uniform set 3），采样资源在 `MR_VULKAN` 分支合并成一个组合声明（`scene.frag`/`oit.frag` 的 set2 是 `0..8` 九个 `combined`，顺序 `baseColor, metallicRoughness, normal, occlusion, emissive, shadowMap, irradianceCube, prefilteredCube, brdfLut`，与 `renderer.cpp` 的基槽一致——**转换只改声明、不改绑定代码**）。这张表由 `out/m4-01-spv-expected.txt`（`模块|阶段|入口名|set/binding/类别,…`；**2026-11-02 M6-03 起 55 行**，39 是 M4-01 落笔时的口径，历代链条见上面 §5.3 的「55 个 `.spv` 口径」那条，`expected table rows: 55` 的实测出处是 `out/m6-03-verify/census.log`）在每次构建后被 `out/m4-01-spv-census.py --check` 逐模块核对，`--emit` 用于在改动布局后重生成期望表。
- 顶点属性使用 `TEXCOORDn` 语义并映射到 SDL `location n`：slot 0 的 `TEXCOORD0..4` 是 position、normal、uv、tangent、color；slot 1（实例速率，pitch 144 B）的 `TEXCOORD5..12` 是 `SceneDrawVS` 的 model/normalMatrix 列，深度-only 的 shadow 顶点输入只声明 `TEXCOORD5..8`。蒙皮管线在槽 0 追加 `TEXCOORD5/6`（JOINTS_0/WEIGHTS_0），实例槽只读 `TEXCOORD7`（`skinOffset`，UINT），共 8 个属性；静态管线仍是 13 个属性。M3-03 的 morph 变体只在实例槽追加一个 `TEXCOORD13`（UINT2 = `skinOffset` + `morphOffset`，两者在 `SceneDrawVS` 中相邻，所以一个属性喂饱两个消费者；非蒙皮的 `scene_morph` 因此是 14 个属性，蒙皮的 `scene_skin_morph` 用这个 uint2 取代原 `TEXCOORD7`，仍是 8 个），并要求 `SV_VertexID`——它是系统值，不占输入槽，只有 morph 变体声明它。`morphOffset` 缺省 `0xffffffff` 表示该实例的几何没有 morph 块，着色器据此完全跳过采样。布局不靠手写偏移：属性 offset 由 `offsetof` 生成。overlay line 顶点布局独立：position float4 + color float4，stride 32，location 0/1 对应 `TEXCOORD0/1`。SDL_GPU 的 D3D12 后端统一以 `TEXCOORDn` 生成输入布局，自定义语义（如 POSITION/COLOR）会导致管线创建 `E_INVALIDARG`。
- **`instance_step_rate` 必须为 0**：SDL 3.4.14 的 `SDL_CreateGPUGraphicsPipeline` 对每个 vertex buffer description 做 release 断言 `instance_step_rate == 0`，且没有任何后端读取该字段——实例步进恒为 1，只能靠 `SDL_GPU_VERTEXINPUTRATE_INSTANCE` 表达分频需求。置 1 会让管线创建直接失败（实测报 `SDL_CreateGPUGraphicsPipeline failed for scene-opaque-cull-back`）。
- **列主序与实例矩阵**：`-matrix-layout-column-major` 下每个 `float4` 属性是矩阵的一**列**，而 Slang 的 `float4x4(a,b,c,d)` 按**行**取参，因此 `mr_shared.slang` 的 `columnsToMatrix` 必须 `transpose` 才能还原合批前 UBO 携带的值。判据是像素级对比：`pbr_showcase.glb` 的 720p 截图与合批前基线逐字节一致。
- M3-05 的 mip 着色器：`mip_filter` compute 用 `Texture2D t0, space0`（整条链 SRV，`Load` 由硬件解码 sRGB）+ 占位 `SamplerState s0, space0`（SDL 要求每个采样槽都有 sampler，即使 `Load` 不参与过滤）+ `RWTexture2D u0, space1`（scratch UAV）+ `ConstantBuffer<MipFilterParams> b0, space2`（32 B：目标/源宽高、`sourceLevel`、`normalMap`、`linearTarget`、padding）。`mip_copy` 顶点无资源，片元用 `t0/s0, space2`；目标格式 `R8G8B8A8_UNORM_SRGB`/`UNORM` 各一条管线，sRGB 编码由 RTV 完成。拷贝 pass 的 viewport/scissor 必须显式设置（见 §8 的 SDL 退化 mip 行）。
- 颜色空间：颜色贴图（baseColor、emissive、M5-01 的 specularColor、M5-02 的 sheenColor）用 `R8G8B8A8_UNORM_SRGB`，数据贴图（MR、normal、occlusion、specular、clearcoat、clearcoatNormal、anisotropy、iridescenceThickness）用 `UNORM`；HDR 目标线性；交换链为 UNORM 时在 tonemap 里手动做一次精确 sRGB 编码，并由 `outputSrgb` 选择 2 条 tonemap 管线之一。
- 默认纹理已实现：sRGB 白/黑、线性白/平坦法线各 1×1，材质缺图按槽位回退，shader 不做缺图分支。
- scene 管线共 4 条：不透明/混合 × 背面剔除/双面；alphaMask 在片元 `discard`，不单独建管线。另有 2 条 OIT 管线（背面剔除/双面，与 scene 共用顶点输入与实例流，两张 `FLOAT` 目标混合为 `ONE/ONE/ADD`、颜色写掩码全开、深度写入关闭、比较 `LESS`）、1 条 depth-only 阴影管线（D32、CULL_NONE、alphaMask discard）、sky、2 条 tonemap、2 条 shadow-map debug 全屏管线（交换链/截图格式，无深度附件）、1 条线框叠加管线（HDR + 深度附件、`LINELIST`、alpha 混合、关闭深度测试/写入）、1 条天空立方图生成管线（`RGBA16F` 立方图颜色目标）与 2 条 IBL 预计算管线（滤波、BRDF LUT）。**M3-03 起管线按顶点变体惰性创建**：`selectVertexVariants()` 先按每个图元所需的变体（静态 / morph / skin / skin+morph，静态恒含）汇成位集，再只为集合内的变体建管线，每个变体 6 条 scene（不透明/混合 × 两剔除态 + OIT 两态，顶点文件按变体选 `scene`/`scene_morph`/`scene_skin`/`scene_skin_morph`）+ 1 条同族阴影管线，片元阶段四个变体完全共用，因此纯静态场景仍只建 6 条 scene + 1 条阴影（实测 `pbr_showcase.glb`），`skinning_showcase.glb` 为 12 + 2，含 morph 的 `morph_showcase.glb` 为 18 + 3（Static/Morph/SkinMorph），`--no-morph` 让它退回 12 + 2。OIT 打开时透明几何只用 OIT 管线，`--no-oit` 时只用 scene 的混合管线，两条路径各 2 条变体但同一帧不会同时提交。

**2026-11-02 M6-04 追加（同一句「每个变体 6 条 scene」只描述默认路径）**：`--material-tier`（默认关闭）给同一顶点变体的**不透明**批次按材质前缀长度再编两条窄档片元入口，窄档槽位在 `renderer.h` 里独立成块（`kScenePipelineCoreSlots` 32 + `kNarrowOpaquePipelineSlots` = (3−1)×4×2 = 16 + Forward+ 32 = `kScenePipelineSlots` 80），Forward+ 的 32 条从索引 48 起、旧 32 条的索引一分不动；窄档只覆盖 `BatchPipeline::Opaque`，混合/OIT/透射批次与 Forward+ 家族都不分层，且只在建场景时按 `tierCount` 惰性创建。可观测判据是启动行 `Pipelines created: %u scene`——`pbr_showcase.glb` 与 `scale_block.glb` 实测 6 → 10（`out/m6-04-verify.log` 的 startup A/B 段），门禁对每个窄档臂硬断言 `Pipelines created: 10 scene`（`out/m6-04-verify.sh:438`），不成立就报 `the narrow fragment stages were not bound`。残留一条已登记不藏：Forward+ 家族自己不用窄档，但分层开关是在场景装载期决定块、在每帧决定家族，所以强制 FP 的那一臂仍把 4 条用不到的窄档预建出来、启动行照样是 10（`out/m6-04-verify.log` 的 `vk-cluster-fp: untiered family, scene pipelines 10`），见架构 §12 第 54 条 ①。

**2026-11-02 M6-03 追加（上一条的 80 槽是 AO 之前的口径）**：`--ssao`（默认关闭）在 80 槽之上再挂两块各 32 槽的 AO 孪生家族，`kScenePipelineSlots` 因此是 **144** = 32 核心 + 16 窄档不透明 + 32 Forward+ + 32 AO legacy（`kScenePipelineAoBase` = 80）+ 32 AO Forward+（`kScenePipelineAoForwardPlusBase` = 112）；AO 块重复的是**核心 32 槽而不是核心 + 窄档的 48 槽**，因为 `MR_SCREEN_AO` 要求十二图档入口，窄档不透明绘制没有 AO 管线、退回 Full 片元（CPU 侧的 `opaqueTier(..., screenAo)` 与编译期 `#error` 一起守这条，见架构 §12 第 55 条），既有 80 个索引一分不重排。AO 另加两条独立管线：`createPrepassPipeline`（`src/render/renderer.cpp:3735`）出的深度-法线预渲染按（顶点变体 × 双面性）建，上限 `kVertexVariants * 2` = 8、纯静态场景实测 2 条（`SAMPLECOUNT_1`、RGBA16F 颜色 + D32 只写），加两条 compute（`ssao`、`ao_blur`，8×8 线程组、按目标尺寸向上取整），日志行是 `AO pipelines created: 2 prepass, 2 compute`（`renderer.cpp:3286`，证据 `out/m6-03-verify/ctl/*.log`）；AO 数据交给片元的是 read-only storage buffer，legacy 在 `t16, space2`、Forward+ 在 `t20, space2`（SDL 片元 storage 槽 0 / 4，四份簇数据占 `t16..t19` 之后），所以片元采样器计数在三族六个入口里都恒为 16，`MAX_TEXTURE_SAMPLERS_PER_STAGE == 16` 未被 AO 触碰。可观测判据是同一句启动行的 scene 管线数：AO 开启的臂一律 **6 → 12**（`out/m6-03-verify.log` 的 AO pixel controls 段对四对 intensity 对照逐条硬断言 `scene pipelines 6 -> 12`），产物口径 53 入口 / 106 份、SPIR-V 期望表 55 行、累积快照 `out/m6-03-shader-md5.txt` 110 行，见架构 §5.46。

## 6. 资产目录与运行约定

当前布局：

```text
assets/
├─ models/
│  ├─ minimal_cube.glb
│  ├─ pbr_showcase.glb
│  ├─ instance_showcase.glb     # 51 draw / 7 段共享几何，验证合批与镜像绕序
│  ├─ transparency_showcase.glb # 自相交/穿插/多层堆叠，验证 OIT
│  ├─ lights_showcase.glb      # directional + point + spot，验证导入与衰减
│  ├─ light_probe.glb          # 等照度点位，核对能量/曝光
│  ├─ material_extensions_showcase.glb # 五槽位 UV 变换 + strength 4 自发光 + MASK 阴影
│  ├─ material_shading_showcase.glb # M5-01：unlit / IOR 阶梯 / specular 因子与贴图 + 组合材质
│  ├─ material_layers_showcase.glb # M5-02：clearcoat / sheen / anisotropy / iridescence 八球阶梯（显式切线）
│  ├─ benchmark_showcase.glb   # M2-10 性能与回归基准
│  ├─ oit_layers_300.glb       # 300 层 OIT 压力用例
│  ├─ animation_showcase.glb   # 节点 TRS 动画（showcase / idle）
│  ├─ skinning_showcase.glb    # 双 skin 关节柱 + 非蒙皮标记
│  ├─ morph_showcase.glb       # 6 个 morph 几何块 / 15 目标 + 权重动画
│  ├─ load_stress.glb          # M3-04 异步加载压力资产：20.5 万顶点 + 5 张 1–2 K 图，145.98 MiB 上传
│  ├─ ktx2_showcase.glb        # M3-06：UASTC/ETC1S/原生 RGBA8 KTX2 + 同像素 PNG 回退
│  ├─ ktx2_showcase_png.glb    # 同上，仅 twin 纹理改用 PNG（BC7 vs RGBA8 的像素孪生）
│  ├─ draco_showcase.glb       # M3-07：高模球 + 共享球节点 + 立方体 + 地面，3 个 Draco primitive
│  ├─ draco_showcase_raw.glb   # 同数据未压缩孪生（824,408 B vs 612,100 B）
│  ├─ lod_showcase.glb         # M3-09：12 条 3 级 `MSFT_lod` 链，全 LOD0 27,650 三角
│  ├─ lod_showcase_lod0.glb    # 剥掉 LOD 的孪生（孪生门：`--no-lod` 必须与其逐字节一致）
│  ├─ scale_block.glb          # M3-10 主档 1,202,284 B：4,208 节点 / 4,203 图元 / 542 链 / 820,966 三角
│  ├─ scale_block_lod0.glb     # 主档去掉 LOD 的孪生（1,150,532 B）
│  ├─ scale_block_small.glb    # M3-10 低配档 868,164 B（1,130 节点 / 144 链 / 259,212 三角）
│  ├─ scale_block_small_lod0.glb # 低配档孪生（854,576 B）
│  ├─ external/                # 第三方场景放置目录（不参与生成与基线）
│  └─ 外部 资产/外部场景.gltf
└─ textures/checker.bmp        # 256x256，四角带方向标记
shaders/
├─ scene.slang                 # 静态/蒙皮/变形共用；MR_SKINNING、MR_MORPH 切换顶点路径
├─ scene_morph.slang           # #define MR_MORPH 后包含 scene.slang（仅顶点）
├─ scene_skin.slang            # #define MR_SKINNING 1 后包含 scene.slang（仅顶点）
├─ scene_skin_morph.slang      # 蒙皮 + 变形顶点变体（仅顶点）
├─ oit.slang                   # 写入两张累加目标的透明片元
├─ shadow.slang
├─ shadow_morph.slang          # 变形阴影顶点变体（仅顶点）
├─ shadow_skin.slang           # 蒙皮阴影顶点变体（仅顶点）
├─ shadow_skin_morph.slang     # 蒙皮 + 变形阴影顶点变体（仅顶点）
├─ sky.slang                   # 采样天空立方图的全屏背景
├─ sky_cube.slang              # 逐面逐 mip 渲染解析天空，生成常驻立方图
├─ tonemap.slang               # 兼作 OIT 合成：读两张累加目标后再 ACES
├─ shadowmap_debug.slang
├─ overlay_line.slang
├─ ibl_filter.slang
├─ brdf_lut.slang
├─ mip_filter.slang           # M3-05：逐级 2×2 盒式平均（compute，写 scratch）
├─ mip_copy.slang             # M3-05：全屏三角形逐 texel 拷进目标 mip
├─ bloom_prefilter.slang      # M3-08：半分辨率 2×2 box tap + 软膝阈值
├─ bloom_downsample.slang     # M3-08：13-tap 逐级降采样
├─ bloom_upsample.slang       # M3-08：9-tap tent + ONE/ONE 原地累加
├─ fxaa.slang                 # M3-08：sRGB 亮度上一档紧凑 FXAA
├─ cull.slang                 # M3-09：compute 剔除探针（仅 --cull-probe 加载）
├─ transmission.slang         # M5-03：仅片元的透射通道（自带 16 采样器 + 4 UBO，不分层）
├─ cluster_build.slang        # M6-01：Forward+ 每帧分簇（compute，`--cluster-probe` 回读诊断）
├─ scene_fp.slang             # M6-01：#define MR_FORWARD_PLUS 后包含 scene.slang（仅片元的簇循环变体）
├─ oit_fp.slang               # M6-01：#define MR_FORWARD_PLUS 后包含 oit.slang（仅片元）
├─ transmission_fp.slang      # M6-01：#define MR_FORWARD_PLUS 后包含 transmission.slang（仅片元，簇数据走 t16..t19 storage）
├─ scene_mat0.slang           # M6-04：#define MR_MAT_SLOTS 0 后包含 scene.slang（仅片元，4 采样器）
├─ scene_mat1.slang           # M6-04：#define MR_MAT_SLOTS 1 后包含 scene.slang（仅片元，5 采样器）
├─ prepass.slang              # M6-03：仅片元的深度-法线 G-buffer（RGBA16F + 只写不采样的 D32，运行期复用 scene 的顶点入口）
├─ ssao.slang                 # M6-03：compute，16 抽样的黄金角半球遮蔽，用 `Load` 取 gbuffer texel
├─ ao_blur.slang              # M6-03：compute，4×4 盒式模糊，头部四个 float 占 0..3 并折进 intensity
├─ scene_ao.slang             # M6-03：#define MR_SCREEN_AO 后包含 scene.slang（仅片元，AO 走 t16 storage）
├─ scene_fp_ao.slang          # M6-03：MR_FORWARD_PLUS + MR_SCREEN_AO 后包含 scene.slang（AO 跟在四份簇数据之后走 t20）
├─ oit_ao.slang               # M6-03：#define MR_SCREEN_AO 后包含 oit.slang（仅片元）
├─ oit_fp_ao.slang            # M6-03：两个宏后包含 oit.slang（仅片元，t20）
├─ transmission_ao.slang      # M6-03：#define MR_SCREEN_AO 后包含 transmission.slang（仅片元）
├─ transmission_fp_ao.slang   # M6-03：两个宏后包含 transmission.slang（仅片元，t20）
└─ include/{mr_shared,sky_common,ibl_common,scene_shade,oit_resolve,cluster_shade}.slang
LICENSES/                        # M4-06：14 个端口的 `copyright` 逐字镜像 + ktx/ 子目录
LICENSES/ktx/                    # KTX-Software 随包提供的 16 份 REUSE 捆绑文本，整套镜像
tests/fixtures/                # sparse、interleaved、坏资产、lights_punctual、animation_sampling、skinning_sampling、morph_sampling、ktx2_*、draco_*、registry_shared_* 等
tools/generate_test_assets.py  # 生成 showcase / 夹具
tools/generate_ktx2_assets.py  # 调用 mr_ktx2_encode 生成 KTX2 夹具与 ktx2_showcase
tools/ktx2_encode.cpp          # mr_ktx2_encode：RGBA8/UASTC/ETC1S KTX2 离线编码器
tools/generate_draco_assets.py # 调用 mr_draco_encode 生成 draco_showcase/raw 与 draco_* 夹具
tools/draco_encode.cpp         # mr_draco_encode：量化位宽 0 的离线 Draco 编码器
tools/generate_scale_assets.py # M3-10：固定 seed 生成 scale_block / _small 及其 _lod0 孪生
tools/generate_registry_assets.py # M1-08：生成 registry_shared_{a,b}.gltf 与两张共享 PNG
tools/dxil_validate.cpp        # mr_dxil_validate：构建期 DXIL 容器校验 + 截断自检（§5.3/§5.4）
tools/collect_licenses.py      # M4-06：从安装树逐字复制生成 LICENSES/；--check 只核对不写入，--table 打印依赖表原样行
tools/check_licenses.py        # M4-06：把 docs/third-party-licenses.md 的每张表与每个数字从同一批真源重新派生并比对
tools/check_docs.py            # M4-08：发布说明与文档体检（相对链接、两份索引、CLI 表对 --help、发布物七键、包内类别、禁串），--selftest 自带四类注入失败
```

产物仍只写构建目录。构建期把整个 `assets/` 与 `shaders/` 复制到 exe 旁；`--asset-root` 可覆盖资产根，缺省为 exe 所在目录，默认模型按 `<asset-root>/assets/models/pbr_showcase.glb` 解析。`--model` 的相对路径按**当前工作目录**解析（以便直接查看任意模型）；着色器目录固定为 exe 旁 `shaders/`。`LICENSES/` 与 `docs/third-party-licenses.md` 是**源树里的声明工件**，不复制进构建目录、不被运行期读取——它们按 M4-04 的发布包要求随包交付（该文档 §6）。

已实现的 glTF 路径规则：

- 入口文件、外部 `.bin` 与图片 URI 都经 SDL IO 读取，路径以 UTF-8 传递；入口 URI 相对模型文件所在目录解析。
- 外部文件必须位于模型目录内（`..` 逃逸会被拒绝），入口/外部文件上限 256 MB。
- GLB 内嵌缓冲/图片优先按二进制块读取；缺文件、坏 accessor、非 TRIANGLES、缺 required 扩展均返回带文件与索引的错误。
- Windows 路径大小写不敏感；Linux 大小写敏感行为留到 M4 验证。

运行根由 `SDL_GetBasePath` 得到，不依赖当前工作目录。注意：**`SDL_GetBasePath` 返回 SDL 内部缓存的字符串，不能 `SDL_free`**；本项目早期释放它导致 `SDL_Quit` 阶段 double free，现已修正。

### 发布包布局（M4-04）

`bash out/m4-04-package.sh` 出包（不构建），默认 stage 到 `out/m4-04-package/`、zip 落 `out/dist/mr-0.1.0-windows-x64.zip`：

```text
mr-0.1.0-windows-x64/
├─ mr.exe                    # 静态 CRT，VERSIONINFO 0.1.0.0 + 6 尺寸图标，控制台子系统
├─ mr.map                    # Release /MAP，崩溃信息块离线符号化用，不参与运行
├─ third-party-licenses.md   # 放包根，文中 LICENSES/… 的路径在包内成立
├─ LICENSES/                 # 30 份逐字许可文本（源树镜像，含 ktx/ 16 份）
├─ assets/                   # 27 份（源树 28 份减 .gitkeep）
└─ shaders/                  # 74 份产物 = 37 .dxil + 37 .spv
```

134 个文件来自六条**白名单**安装规则：exe、map、`${MR_SHADER_OUTPUTS}` 登记的 74 个着色器产物、`assets/`（排除 `.gitkeep`）、`LICENSES/`、包根声明。构建目录里 78 份产物中的 4 份退役 `ibl_env.*` 不进包（门禁同时断言它们不在包里；78 是 M4-04 冻结时的目录口径，M5-03 起为 80 份 = 76 现役 + 4 退役，M6-01 P1 起为 82 份 = 78 现役 + 4 退役）；zip 的条目排序、固定 1980-01-01 时间戳与固定压缩级别让**同一构建**两次打包逐字节相同，跨构建因 PE 链接时间戳不承诺。包内路径按 exe 所在目录（`SDL_GetBasePath`）解析，所以解压到哪、从哪个目录启动都成立。〔M5-01/M5-02/M5-03/M5-04 起源树 `assets/` 是 32 份（M5-01 新增 `material_shading_showcase.glb`、M5-02 新增 `material_layers_showcase.glb`、M5-03 新增 `material_transmission_showcase.glb`、M5-04 新增 `material_diffuse_transmission_showcase.glb`），`out/dist/` 里仍是 M4-04 冻结的 134 份包；重新出包会得到 31 份资产、140 个文件（76 份着色器产物），并换掉 M5-01/M5-02 重切的 6 份着色器产物、新增 M5-03 的 `transmission.frag` 两份产物、M5-04 再原地重钉这两份。`out/m4-04-verify.sh` 的打包期望已按当前树更新为 140 文件 / 76 产物 / 31 资产，重跑该门禁会用当前树重出包并覆盖 `out/dist/`。〕M6-01 P2 起构建目录为 88 份 = 84 现役 + 4 退役；未来重新出包口径为 155 文件 / 84 着色器产物 / 38 资产（见清单 M6-01 表 4；M4-04 冻结包不重打）。**2026-11-02 M6-04 更新这一档算术**：那一轮的现役产物 88 份 = 44 `.dxil` + 44 `.spv`（M6-01 那 84 份逐字节不变，四份新增见 `out/m6-04-shader-delta.txt`；4 份退役 `ibl_env.*` 在 `--clean-first` 后的构建目录里已不存在，只留在 92 行累积快照中），资产数不变，所以同一条白名单算法的下一次出包是 **159 文件 / 88 份着色器产物 / 38 份资产**（1 exe + 1 map + 88 + 38 + 30 许可文本 + 1 声明）。这是算术、不是实测：本轮没有重新打包，`out/dist/` 里仍是 M4-04 的 134 份，真要出包必须重跑 `out/m4-04-package.sh` + `out/m4-04-zip.py` + `out/m4-04-verify.sh` 并同批重冻发布说明的七键表与 sha256。**2026-11-02 同日 M6-03 再更新一次产物项**：AO 让现役产物到 **106 份 = 53 `.dxil` + 53 `.spv`**（M6-04 那 88 份逐字节不变，18 份新增见 `out/m6-03-shader-delta.txt`），而 `find assets -type f` 排除 `.gitkeep` 的现场计数仍是 **35** 份——M6-03 不新增资产，那 35 份里照旧有 12 份是生成器产物、被 `.gitignore:365` 的 `*.glb` 留在仓库外，`git ls-files assets` 仍是 24 条——所以与上面 2026-11-01 那条注同一口径（`152 = 1 + 1 + 84 + 35 + 30 + 1`）的下一次出包算术是 **174 = 1 exe + 1 map + 106 产物 + 35 资产 + 30 许可文本 + 1 声明**。上面 M6-04 那句里的 38 份资产与本条的 35 份是两套口径（前者抄 清单 M6-01 表 4 的登记数，后者是现场 `find`），三档口径只有真正重打包时才合拢，仍记在清单开放项 11；`out/m4-04-verify.sh:174` 今天仍钉 M5-03 时的 140 / 76 产物 / 31 资产，那份门禁既不在本轮两轮重钉的名单里、也不在可跑集里。

## 7. 实际构建与验证

在 VS Developer 终端中：

```bat
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug

cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release

out\build\x64-debug\bin\mr.exe
out\build\x64-debug\bin\mr.exe --model assets\models\minimal_cube.glb --hidden --screenshot out\cube.bmp
out\build\x64-release\bin\mr.exe --hidden --screenshot out\showcase-release.bmp
out\build\x64-release\bin\mr.exe --model assets\models\benchmark_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4
out\build\x64-release\bin\mr.exe --model assets\models\benchmark_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4 --camera-zoom 0.3
out\build\x64-release\bin\mr.exe --model assets\models\animation_showcase.glb --screenshot out\anim-t0.bmp --animation-time 0
out\build\x64-release\bin\mr.exe --model assets\models\animation_showcase.glb --animation idle --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\animation_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --animation-paused
out\build\x64-release\bin\mr.exe --model assets\models\skinning_showcase.glb --screenshot out\skin-t15.bmp --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\skinning_showcase.glb --screenshot out\skin-off-t15.bmp --animation-time 1.5 --no-skinning
out\build\x64-release\bin\mr.exe --model assets\models\skinning_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --animation-paused --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --screenshot out\morph-t0.bmp --animation-time 0
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --screenshot out\morph-t15.bmp --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --screenshot out\morph-t225.bmp --animation-time 2.25
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --screenshot out\morph-off-t225.bmp --animation-time 2.25 --no-morph
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --animation-paused --animation-time 2.25
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --benchmark --frames 400 --novsync
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --no-async-load --frames 3 --novsync
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --benchmark --frames 400 --novsync --load-budget 100000 --load-slice 500
out\build\x64-release\bin\mr.exe --model assets\models\minimal_cube.glb --frames 200 --novsync --load-during 2=assets/models/load_stress.glb
out\build\x64-release\bin\mr.exe --mip-probe
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --benchmark --frames 400 --novsync --no-gpu-mip
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --benchmark --frames 400 --novsync --no-gpu-mip --load-budget 100000 --load-slice 500
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --screenshot out\ktx2.bmp
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --screenshot out\ktx2-no.bmp --no-ktx2
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase_png.glb --screenshot out\ktx2-png.bmp
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb --screenshot out\draco.bmp
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase_raw.glb --screenshot out\draco-raw.bmp
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb --screenshot out\draco-sync.bmp --no-async-load
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --benchmark --benchmark-poses 8 --hidden --novsync --width 1920 --height 1080 --msaa 4 --frames 480
out\build\x64-release\bin\mr.exe --model assets\models\scale_block_small.glb --benchmark --benchmark-poses 3 --hidden --novsync --width 1280 --height 720 --msaa 2 --frames 480
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --benchmark --hidden --novsync --width 1920 --height 1080 --no-lod
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --cull-probe
out\build\x64-release\bin\mr.exe --screenshot out\dbg-aabb.bmp --debug-view aabb
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --screenshot out\dbg-aabb-scale.bmp --debug-view aabb
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --screenshot out\dbg-frustum.bmp --debug-view frustum --camera-yaw 210 --camera-pitch 28 --camera-zoom 3
out\build\x64-release\bin\mr.exe --screenshot out\dbg-normals.bmp --debug-view normals
out\build\x64-release\bin\mr.exe --screenshot out\dbg-material.bmp --debug-view material
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --hidden --novsync --width 640 --height 360 --frames 200 --animation-time 0 --animation-paused --load-during 40=assets/models/lights_showcase.glb --load-during 120=assets/models/pbr_showcase.glb --capture-at 30=out\aba-a1.bmp --capture-at 110=out\aba-b.bmp --capture-at 160=out\aba-a2.bmp
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --hidden --novsync --width 640 --height 360 --frames 200 --animation-time 0 --animation-paused --no-asset-registry --load-during 40=assets/models/lights_showcase.glb --load-during 120=assets/models/pbr_showcase.glb --capture-at 30=out\aba-off-a1.bmp --capture-at 110=out\aba-off-b.bmp --capture-at 160=out\aba-off-a2.bmp
out\build\x64-release\bin\mr.exe --model tests\fixtures\registry_shared_a.gltf --hidden --novsync --width 640 --height 360 --frames 90 --animation-time 0 --animation-paused --registry-capacity 3 --registry-gpu-mib 512 --load-during 40=tests/fixtures/registry_shared_b.gltf --capture-at 70=out\share-on.bmp
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --hidden --novsync --width 640 --height 360 --frames 300 --animation-time 0 --animation-paused --registry-capacity 2 --load-during 40=assets/models/lights_showcase.glb --load-during 80=assets/models/transparency_showcase.glb --load-during 120=assets/models/instance_showcase.glb --load-during 160=assets/models/material_extensions_showcase.glb --load-during 200=assets/models/pbr_showcase.glb
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --hidden --novsync --width 640 --height 360 --frames 1600 --animation-time 0 --animation-paused --load-budget 64 --load-during 300=assets/models/scale_block_small.glb --load-during 800=assets/models/scale_block.glb
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --frames 165000 --heartbeat 5000 --hidden --novsync --width 1280 --height 720 --msaa 4
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --benchmark --heartbeat 60 --hidden --novsync --width 1920 --height 1080 --msaa 4
out\build\x64-release\bin\mr.exe --hidden --leak-probe
out\build\x64-debug\bin\mr.exe --hidden --leak-probe
out\build\x64-release\bin\mr.exe --hidden --upload-probe
out\build\x64-debug\bin\mr.exe --hidden --gpu-debug --upload-probe
out\build\x64-release\bin\mr.exe --hidden --width 1280 --height 720 --frames 240 --pass-timings
out\build\x64-debug\bin\mr_tests.exe --assert-fail
out\build\x64-release\abi\mr_api_host.exe --selftest
out\build\x64-release\abi\mr_api_host.exe --driver direct3d12 --frames 60
out\build\x64-release\abi\mr_capi_tests.exe
out\build\x64-release\bin\mr_dxil_validate.exe --dxil out\vcpkg_installed\x64-windows\bin\dxil.dll --selftest out\build\x64-release\shaders\scene.vert.dxil out\build\x64-release\shaders\scene.frag.dxil
```

> **2026-11-01 的这条命令改了一个数字：`--frames 1000` → `--frames 1600`。** 它镜像的是 `out/m1-08-verify.sh` 的 `perf-scale-on/-off` 两臂，第三次换入在第 800 帧排队、`Swap split` 行要到场景 ready 才打印，1000 帧只给旁路臂留下 200 帧（640×360 `--novsync` 实测约 590 FPS ≈ 340 ms）；热缓存那一次这条换入是 178.76 ms，勉强放得下，2026-11-01 的 `out/m4-03-verify.sh` 复跑撞上冷缓存没跑完，整跑以 `AssertionError: [...两行...]`（`last_split()` 的 `len(rows) == 3`）收场，而同一份二进制的 `out/m1-08-verify.sh` 独立整跑 40 分钟前刚通过。加载点、`--load-budget 64`、`pair()` 里每一条阈值与中位数口径都不动，改的只是「行有没有机会打印出来」；1600 帧把最后一次排队的余量从 200 帧抬到 800 帧（≈1.4 s，最坏实测需求的 4 倍），复跑两臂各 3 行 `Swap split`（`out/m6-02-rerun/scale-window-probe/scale-{on,off}-1600.log`，registry 臂第三行仍是 `staging 0.00 ms` + `Upload window: 0 frame(s)` 的命中形状）。两种 1000 帧结局都留了档：`out/m6-02-rerun/m1-08-verify.log`（独立整跑 PASS）与 `out/m6-02-rerun/m4-03-verify-rerun3.log`（内嵌链 FAIL，只到判据行 `M1-08 chain: exit=1`——那份 traceback 写在门禁自己的证据目录 `out/m4-03-verify/m1-08.log` 里，被第四跑按设计覆盖，缺档记录见 `out/m6-02-gate-summary.txt` 的 EVIDENCE GAP 段）。

最后一行只是 `mr_dxil_validate` 的调用形态示例：cmd 不展开通配符，真实复校要把构建登记的 42 个 `.dxil` 逐个列出（`out/m0-close-verify.sh` 从 `out/build/x64-release/build.ninja` 的 `build shaders\dxil-validated.stamp` 行读取输入表，因此文件清单来自构建图而不是目录 glob；那六条分母断言在 2026-11-01 的 M6-02-b 从 38 重钉到 42，机制见清单「M6-02-b 复跑实施快照」）。

M0 收尾门禁、M1-08 资产注册表门禁、M4-06 第三方声明门禁与 M3 各里程碑的验收脚本（在 Git-Bash、仓库根目录下执行，画廊脚本用 `python`）把上面这些调用串成回归：

```bash
bash out/m0-close-verify.sh   # M0 收尾门禁：干净 Release/Debug 构建（含 42/42 DXIL 校验与截断自检）→ 账本/场景摘要/管线缓存 → 泄漏探针 → Debug 断言 → 上传探针 → 分段计时 → 内嵌完整 M3-11 门禁 → M0-27 窗口脚本 → 两配置 CTest
powershell -NoProfile -File out/m0-27-window.ps1  # 20 轮真实焦点切换（Alt-Tab 语义）+ 10 轮 Release/Debug 退出重开，独立复跑用这条
bash out/m1-08-verify.sh      # 资产注册表门禁：两配置构建 + CTest 6/6 → A→B→A 命中量化与三份截图逐字节一致 → 跨模型共享视图与账本对照 → capacity 1 / gpu-mib 0 / --no-asset-registry 三臂像素一致 + 六份历史基线 → capacity 2 连换五模型的淘汰与 0 live → Debug --gpu-debug 换入 0 验证错误 → 命中/未命中墙钟 → 内嵌 M3-10 长稳换入段 + 完整 M3-04 稳定性 + 完整 M0 收尾门禁
bash out/m3-04-verify.sh      # 23 个用例各截异步与 --no-async-load 两张并逐字节互为门禁 + 与 M3-03 的 CPU 过滤记录做量化差异（那份记录已被 M3-05 的 GPU mip 有意取代，不再断言逐字节）+ md5 汇总
bash out/m3-04-stability.sh   # Debug --gpu-debug 的替换/突发/极端预算/错误传播六套件
bash out/m3-05-verify.sh      # 23 个用例的 GPU/CPU mip 对照（异步与 --no-async-load 逐字节一致、GPU 与 CPU 过滤量化）+ 六份 `out/m3-05-baseline/` 基线按 `--no-bloom --no-fxaa --no-asset-registry` 口径逐字节复验（默认只读不写这份冻结记录，确要重冻须显式传 `--freeze`）+ 同一口径下与 `out/m3-03-regress/` 的 mip 漂移量化 + 截图 md5 汇总
bash out/m3-05-stability.sh   # Debug --gpu-debug 的替换/scratch churn/错误传播八场景
bash out/m3-06-verify.sh      # KTX2 异步/同步/--no-ktx2/PNG 孪生四组（当前默认口径）+ 六份 720p 基线（带 `--no-bloom --no-fxaa --no-asset-registry`，按 M3-05 记录产生时的口径）+ md5 汇总
bash out/m3-06-stability.sh   # Debug --gpu-debug 的 KTX2 替换/组合开关/坏资产/不支持格式九套件
bash out/m3-07-verify.sh      # Draco/raw/同步三组 + --no-draco 错误 + 六份 720p 基线（带 --no-bloom --no-fxaa --no-asset-registry，按 M3-05 记录产生时的口径）+ 50 份产物仍等于 M3-05 且 6 份匹配 M3-11 重钉值
bash out/m3-07-stability.sh   # Debug --gpu-debug 的 Draco 替换/突发/churn/坏资产/--no-draco 八套件
bash out/m3-08-verify.sh      # 23 用例三向截图（后处理开 / --no-async-load / --no-bloom --no-fxaa）+ 与 M3-07 状态逐字节一致 + 4 例确定性 + 六份基线 + FXAA vs MSAA 画质对照 + 56 份既有产物 50 份不变、恰好 scene/oit/tonemap 三个片元的 .dxil/.spv 六份变（M3-11 的 debug-view uniform）
bash out/m3-08-postdiff.sh    # 仅 Bloom / 仅 FXAA 相对无后处理的单项像素差异量化（诊断，非门禁）
bash out/m3-08-perf.sh        # 1080p 4× 四档（关/bloom/fxaa/全开）× 3 轮的 GPU 提交跨度与 draws 预算检查
bash out/m3-08-stability.sh   # Debug --gpu-debug 的后处理组合、7 次换入与窗口状态脚本
bash out/m3-09-verify.sh      # 23 用例矩阵逐字节不变 + 16 用例 LOD 矩阵三向截图 + 异步/同步与重复确定性 + LOD0 孪生逐字节一致 + 16 份冻结基线 + 级别分布/丢弃数/三角数断言 + 剔除记账不变量 + 分辨率不变项 + 8 种作废原因 + 孪生节只按 benchmark 行的 `chains N | lod …` 段判违规（M3-10 的 `Scene summary:` 也打印 `0 chains, 0 levels`，那是证据不是冲突）+ 76 份既有产物 md5 只增 cull、且仅 M3-11 重钉的六份片元产物变化
bash out/m3-09-cull-probe.sh  # --cull-probe 在 8 个臂（无链/62 图元/300 透明/12 链/LOD 关/限级/拒绝夹具/孪生）× 20 位姿上三方对照，要求每臂 20 行匹配且 0 分歧
bash out/m3-09-perf.sh        # 1080p 4× 三臂（无链 LOD 开 vs --no-lod 漂移门、链场景开/关收益、--lod-debug 代价）× 3 轮 + 4.0 ms 预算与 draws +1 检查
bash out/m3-09-stability.sh   # Debug --gpu-debug 的 LOD/overlay/换入抖动/1800 帧长跑 + 两配置 CTest
bash out/m3-09-gallery.py     # 由 out/m3-09-regress 的截图合成 docs/images/m3-09-lod.png
bash out/m3-10-verify.sh      # 23 用例矩阵 + 六份历史 720p 基线 + 四位姿×两分辨率八份 M3-10 基线 + 异步/同步与重复截图 + 孪生门 + 512 框截断 + 着色器产物普查（2026-11-01 内嵌链实测 `products 84 (baseline 88)`、`new:`/`removed:`/`changed:` 全空、`retired_removed:4`；pin 已由 M6-02 从 `out/m5-04-shader-md5.txt` 重钉到 `out/m6-01-shader-md5.txt`，那一轮这一句写的是「78 份着色器产物」）
bash out/m3-10-regress.sh [--freeze] # 主档 8 位姿×3 轮 + 低配档 3 轮 + 13 臂矩阵，冻结/比对 out/m3-10-baseline.txt 的 70 个键
bash out/m3-10-soak.sh        # 10 分钟长稳（RSS/心跳/账本）+ Debug --lod-debug 与三次换入 + 两配置 CTest
bash out/m3-10-gallery.py     # 由 out/m3-10-regress 的截图合成 docs/images/m3-10-scale.png
bash out/m3-11-verify.sh      # 四模式各两次截图逐字节一致 + 与默认/彼此的像素差 + draws/账本/框数断言 + 整表产物比对（88 行 pin 对 84 份现役：0 变化、0 新增、0 意外移除、4 份退役缺席；那一轮写的是「78 份产物恰好 6 份变化」）+ 完整 M3-10 门禁 + 两配置 CTest
bash out/m3-11-gallery.py     # 由 out/m3-11-pixel 的截图合成 docs/images/m3-11-debug.png
bash out/m4-06-verify.sh      # 第三方声明门禁：Release 构建 + CTest 6/6 → LICENSES/ 与安装树 copyright 逐字节 cmp（30 份，且目录内无非 .txt 残留）→ tools/check_licenses.py 把 docs/third-party-licenses.md 的依赖表/链接闭包/sha256 普查/资产表/正文数字全部从真源重派生 → 着色器产物普查（`out/m4-06-verify.sh:132` 的基线是 `out/m5-04-shader-md5.txt` 的 80 行，配 `assert not new_files`；M4-06 落笔那句写的是「78 份对 M3-11 快照 0 变化」，`out/m3-11-shader-md5.txt` 自己仍是 78 行、按历史冻结没被重钉。M6-01 的 8 个新增名让这条判据今天整跑会红，属 表 3 残留集，本轮未重钉也没跑）→ 内嵌完整 M1-08 门禁（→ M0 收尾 → M3-11 → M3-10 → M3-09）
python tools/collect_licenses.py [--table|--check]  # 重生成 LICENSES/ / 打印依赖表 / 只核对不写入（单跑声明核对不必构建，比完整门禁快）
python tools/check_licenses.py # 只核对文档与真源是否一致，不写任何文件；退出码非 0 即声明过期
bash out/m4-01-verify.sh [--freeze] # Vulkan 门禁：两配置干净构建（警告 0）+ 两配置 CTest 6/6 → `out/m4-01-spv-census.py --check` 逐模块核对期望表里现役 `.spv` 的 `(set,binding,kind)` 与入口名（`out/m4-01-spv-expected.txt` 现场 55 行 = 53 现役 + 2 个退役 `ibl_env.*` 允许缺席，那张表在 M6-01 被重切过、M6-04 切到 46 行、**2026-11-02 M6-03 切到 55 行**；`out/m4-01-verify.sh:18` 的头部两句仍写 40 行/38 现役，那是 M4-02 时代的文本。普查这一段本身不受影响——`out/m4-01-spv-census.py` 的计数全部从期望表与磁盘产物推导、没有硬编码分母；这份门禁**不在本轮两轮重钉的 17+6 份名单里**，它红在后面的 md5 两半仍对 `out/m5-04-shader-md5.txt` 比对，债登记见上面 M6-03 口径注的第 ② 条） → `out/m4-01-arms.sh vulkan` 的 41 个臂（`--gpu-debug` 恒定，逐臂退出码 + 验证错误计数 + 33 张 BMP）→ 两后端 identify 与校验层计数（leakprobe 之外 0 条，且不许出现 `VkShaderModule` 的 `05137`）→ 干净 Debug + Vulkan 两臂 → 同编排两跑逐字节确定性 → `out/m4-01-arms.sh direct3d12` 与逐臂跨后端差值报告（阈值比对 `out/m4-01-cross-backend-thresholds.txt`，另把 `street` 对冻结基线）→ md5 两半（`.dxil` 与 `.spv` 各 40 行对 `out/m5-04-shader-md5.txt` 相等、允许缺 2 个退役 `ibl_env.*` 且**没有 freeze 通道**）→ 内嵌完整 M1-08 门禁（→ M0 收尾 → M3-11 → M3-10）→ 第 10 段直接跑 M3-09 门禁（`out/m3-10-verify.sh` 不嵌套任何脚本，冻结行那句「…→ M3-10 → M3-09」的最后一环由这一段补齐，见架构 §12 第 37 条 ⑫）
python out/m4-01-spv-census.py --check out/m4-01-spv-expected.txt # 布局核对（不构建、不改文件）；--emit 打印当前产物的规范表用于重生成期望表
python out/m4-01-edge-diagnostic.py A.bmp B.bmp [阈值] # 诊断，不是门禁：把两张 BMP 的差异按「参考图邻域梯度」分成边缘/平坦两桶，回答「差在哪里」；退出码恒 0
bash out/m4-01-arms.sh <driver> <out-dir> [额外 mr 参数] # 只跑 41 个臂的编排（被 m4-01-verify.sh 调三次：vulkan、vulkan 复跑、direct3d12）；任何臂非零即整体非零
bash out/m4-09-verify.sh [--freeze] # 默认驱动门禁：两配置干净构建（警告 0）+ CTest 6/6 → 六臂可见窗口不传 `--driver`（逐臂硬断言 `GPU driver: vulkan` / `Shader format: SPIR-V` / 账本 `0 live` / 验证错误 0）→ 同编排两跑逐字节 + 与显式 `--driver vulkan` 逐字节相同 → `out/m4-09-pixel-baseline/` 六份默认基线比对（只在 `--freeze` 且**全部门禁通过之后**落盘）→ 静态钉驱动核对 → 长稳对照（可见窗口两臂 `不传驱动` vs `--driver direct3d12`，`SOAK_SECONDS` 默认 660，只出数不设预算）→ md5 两半（`.dxil` 与 `.spv` 各 40 行对 `out/m5-04-shader-md5.txt`，允许缺 2 个退役 `ibl_env.*`，两半都没有 freeze 通道）→ 内嵌完整 M1-08 门禁（→ M3-04 稳定性 → M0 收尾 → M3-11 → M3-10）+ 直接跑的 M3-09 门禁 → 末段运行期钉驱动证明：统计内嵌链自己日志里每个 `GPU driver:` 行必须是 `direct3d12`，逐目录计数等于 `out/m4-09-pin-runtime.txt`
python out/m4-09-pin-check.py # 不必构建的静态核对（只读）：`out/` 下每个启动器的每个运行点是否显式 `--driver direct3d12`、逐文件计数是否等于 `out/m4-09-pin.txt`、四个只「引用镜像名」的文件是否仍等于 `out/m4-09-pin-backup/`
bash out/m4-07-verify.sh  # 稳定性门禁（九段）：两配置干净构建（警告 0）+ CTest 6/6 → 分类器与信息块格式化单测 → 日志 sink（62 种 stderr 行形状开关前后逐行相同 + 720p 截图对 M3-10 基线逐字节不变）→ 5 个注入阶段 × 两配置（`nulltexture` 退出 0，其余退出 1、判定行与信息块各一行、账本 0 live）→ 5 个崩溃臂（Debug 3 / Release `0xC0000409`，字段冻结顺序、栈深 ≤24、stderr 与日志文件各恰好一块）→ 13 个进程落进同一追加日志（13 begin / 13 end）→ 带 sink 的 660 s 长稳（心跳/驻留平直/提交字节 ±5 %/0 校验错误）+ 同帧数无 sink A/B → 80 行快照（76 现役 + 4 退役）0 变化 → 内嵌完整 M1-08 门禁；所有启动点显式 `--driver direct3d12`（M4-09 默认翻转后的纪律）
bash out/m4-04-verify.sh  # 发布包门禁（九段，**没有 freeze 通道**）：两配置干净构建（警告 0）+ CTest 6/6 → PE 身份（`out/m4-04-pe-info.py`：版本 0.1.0.0、八个字符串、6 图图标组、11 个系统 DLL 导入、控制台子系统不变）+ 图标复跑 `cmp` + 两配置启动行 → 打包两次（stage 树逐字节、文件数与类别分解按 `out/m4-04-verify.sh:20-21` 的 140 = 1 exe + 1 map + 76 shaders + 31 assets + 30 license texts + 1 declaration、零 DLL/PDB/源、76/30/30/1 与各自真源 `cmp`、4 个退役产物缺席）→ 两个 zip 逐字节 + 解压树等于 stage 树 → 干净环境两后端各一对截图（仓库外解压、换工作目录、清 `SDL_*/VK_*/MR_*/VCPKG_*`；默认臂 vulkan/SPIR-V、显式臂 direct3d12/DXIL）→ 缺失 shaders/assets 两臂退出 1 → DXIL 普查（0/38 签名 + part 直方图）→ 76 份产物对 `out/m5-04-shader-md5.txt` 按名字取交集 0 变化 → 内嵌完整 M1-08 门禁；全部通过后才把验证过的 zip 复制进 `out/dist/`
bash out/m4-04-package.sh [--stage DIR] [--out DIR]  # 出包（不构建）：`out/m4-04-install.bat` 调 VS 自带 `cmake --install` 落 stage，再用 `out/m4-04-zip.py` 压确定性 zip（排序条目、固定 1980-01-01 时间戳、顶层目录 `mr-0.1.0-windows-x64/`）；默认 `--stage out/m4-04-package --out out/dist`，打印文件数与 exe/map/zip 三个 sha256
python out/m4-04-pe-info.py mr.exe --ico packaging/mr.ico  # 独立 PE 解析（不用 dumpbin/PowerShell）：版本资源八个字段、图标组/图数对 ICO、导入白名单、子系统，末行 `pe-info: PASS`
python out/m4-04-dxil-census.py out/m4-04-package/stage-a/mr-0.1.0-windows-x64/shaders --expect 38  # DXIL 普查：DXBC 魔数、声明尺寸等于文件大小、DXIL part 存在、SIGN 缺席、part 直方图
python tools/generate_icon.py [输出.ico]  # 确定性生成 packaging/mr.ico（6 尺寸、32 位 BGRA DIB + AND mask、纯标准库），门禁重跑后 `cmp`
bash tools/ci_windows.sh [--config release|debug|both] [--log-dir DIR]  # CI 入口点（workflow 与本机门禁共用）：两配置 presets 配置编译（警告 0）+ CTest 6/6 + 106 份产物普查 + 53 个 `.dxil` 当场复验 + `--help` 冒烟；stdout 只有 `ci: key=value` 汇总行，末行 `ci: M4-05 CI: PASS|FAIL`；不联网、不装依赖（CTest 6/6 是 2026-11-01 M7-00 S2 起的实况，本行其余数字随 M5/M6 演进：产品 106 = 53 `.dxil` + 53 `.spv`（**2026-11-02 M6-03 口径重钉**，M6-04 那一轮是 88 = 44 + 44），M4-05 落笔时是 78/39）
bash tools/ci_linux.sh [--config release|debug|both] [--log-dir DIR]  # Linux CI 入口点（workflow 与本机门禁共用）：不联网、不装依赖，只断言 cmake/ctest/ninja/python3/pkg-config/slangc 可用并打印版本；两配置构建（警告 0）+ CTest（脚本只转印 `ctest` 的汇总行，项数跟随 `add_test(`）+ 普查 `--no-stamp` + `--help` 冒烟 + Xvfb/lavapipe 无头渲染冒烟；stdout 只有 `ci: key=value`，末行 `ci: M4-02 Linux CI: PASS|FAIL`。（**这一行的数字按两种口径写清楚**：`tools/ci_linux.sh:198` 今天钉的是 `--expect-products 53 --expect-dxil 0 --expect-spv 53`（M4-02 落笔时 37、M5-03 加透射片元到 38、M6-01 P1 到 39、P2 到 42、M6-04 的 2026-11-02 口径重钉到 44、同一天 M6-03 的重钉抬到 53，`git log -p -- tools/ci_linux.sh` 里每一步各有改动行；`tools/ci_macos.sh:165` 同批从 42 抬到 44、M6-03 再到 `--expect-products 53 … --expect-metallib 53`），脚本头注释自 M7-00 S2 起写「ctest 6/6 in both」——但这两个分支自 S2 以后没有 runner 复跑过，所以文档只报脚本里的期望值，不替它声称实测。）
python tools/ci_shader_census.py --manifest <build>/shader-manifest.txt --shaders <build>/shaders  # 产物普查：84 行、42 `.dxil` + 42 `.spv`（2026-11-01 复跑实测 `manifest=84 dxil=42 spv=42`；M5 时代这一句是 76 行、38 + 38）、存在且非空、stamp 不早于任何 `.dxil`；未登记产物只报告（`extra=<n>`）；`--selftest` 自带夹具；`--no-stamp` 给 Linux（没有 DXIL 与验证器，`expect_dxil=0` 跳过 stamp）
python tools/check_ci_workflow.py  # workflow 结构自检（M4-05 时 35 条、M4-02 双 job 后 60 条、M4-03 三 job 后现场 81 条文本不变量；2026-11-01 复跑打印 `workflow=ci.yml gitattributes=.gitattributes checks=81/81 eol_rules=12/12` 并 `workflow: PASS`）+ `.gitattributes` 的 12 条行尾断言；不依赖 PyYAML，`--workflow` 可指向篡改副本做负臂
python tools/check_capi.py --manifest <build>/api-manifest.txt [--header include/mr/mr.h] [--dll <build>/abi/mr.dll] [--selftest]  # libmr C ABI 符号普查（M7-00 S2）：清单 ↔ 公开头声明集双向取差、`mr_*` 前缀、无重复、无 C++ 修饰名、无 SDL（清单条目、头 `#include` 行、模块导入表三处都查）、公开头纯 ASCII；`--dll` 用标准库自解 PE 导出表逐名核对并拒绝纯序数导出（`dumpbin` 只在开发者提示符里存在，门禁不依赖它），对 ELF/Mach-O 带理由拒绝（静态目标文件链进共享模块会连带发布内部符号表，需 version script 才能收窄，非 Windows 无 runner 未实测）；`--selftest` 是 23 条判据、每条失败模式都要为自己的理由而红；末行 `capi census: PASS|FAIL`
bash out/m4-05-verify.sh  # CI 门禁（六段，**没有 freeze 通道**）：静态/自检 → 入口点端到端（both 配置，普查 `manifest=76 dxil=38 spv=38`）→ 普查器三负臂 → 检查器三负臂 → 76 份产物对 `out/m5-04-shader-md5.txt` 0 变化 → 内嵌完整 M1-08 链
bash out/m4-02-verify.sh  # Linux 支持门禁（五段，**没有 freeze 通道**）：静态（7 处修复、两条 platform 限定 `sdl3`、60 条检查器、普查器 selftest）→ Windows 干净重建 + 76 份产物对 `out/m5-04-shader-md5.txt` 0 变化 → Windows 大小写臂 → WSL Linux 臂（13 包闭包、两配置 CI、SPV 38/38、BMP 基线、两跑确定性、大小写文本判据、d3d12/offscreen 负臂）→ 内嵌完整 M1-08 链
python tools/check_docs.py [--mr EXE] [--root DIR]  # 文档体检（不构建、不写文件）：7 份 Markdown 的相对链接、两份索引、README CLI 表对 mr.exe --help、发布物七键与 zip 真源、包内类别、禁串与机器路径；--selftest 四类注入失败；--root 指向副本做负臂
bash out/m4-08-verify.sh  # 文档与发布说明门禁（四段，**没有 freeze 通道**）：静态 + 增量 Release 构建 + --help 冒烟 → 检查器真跑 + selftest → 三个外部负臂（改错 sha256 / 插断链 / 插不存在的 flag，各恰好 1 条失败）→ 内嵌完整 M1-08 链
bash out/m5-01-verify.sh  # 材质着色扩展门禁（七段，**没有 freeze 通道**）：静态不变量（7 槽 / 320 B / 11 采样器 / bit0..2 / 三扩展白名单 / 夹具清单）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests` → 76 份现役产物对 `out/m5-04-shader-md5.txt` 精确相等（80 行 = 76 现役 + 4 退役，两半各 `retired 2`）、历史对 M5-01→M5-03 只新增 transmission 两行、六份 delta 与 M5-01→M5-02 记录一致 → SPIR-V 40 行普查 → 12 条历史像素臂 → 两后端 showcase + unlit 光照无关 A/B → `check_docs.py` + `check_licenses.py`（**2026-11-02 M6-03 标注**：这份门禁不在本轮两轮重钉的 17+6 份名单里，它仍对 `out/m5-04-shader-md5.txt` 的 80 行做 76 份比对、SPIR-V 段仍按 40 行期望表读，所以今天整跑会红在分母而不是红在产品——登记在债 ②，见本节末 M6-03 口径注。）
bash out/m5-02-verify.sh  # 材质层扩展门禁（七段，**没有 freeze 通道**）：静态不变量（12 槽 / 544 B / 偏移 96/112/128/144/160/352 / bit3..6 / 16 采样器 / shadow@12 / IBL@13..15 / 四扩展白名单 / showcase、8 材质夹具与 10 个负向 / m4-01 表 16 行）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests` → 76 份现役产物对 `out/m5-04-shader-md5.txt` 精确相等、历史对 M5-02→M5-03 的 74 条现役 + 4 条退役全同、只新增 transmission 两行、六份 delta 与 M5-01→M5-02 记录一致 → SPIR-V 40 行普查 → 12 条历史像素臂 → 两后端 showcase + 九对单球 A/B → `check_docs.py` + `check_licenses.py`（**2026-11-02 M6-03 标注**：同 m5-01，本轮没有重钉这份；它的 76 份 / 80 行与 40 行期望表仍按 M5 时代写，今天整跑会红在分母——债 ②。）
bash out/m5-03-verify.sh  # 透射材质门禁（七段，**没有 freeze 通道**）：静态不变量（32 个 legacy 家族管线槽 = 4 变体 × 4 批次 × 2 双面性（Forward+ 家族后共 64）且 Transmission 在 Oit 之后、14 采样器 + 4 UBO、TransmissionPS 176 B / 8 字段 / 偏移 64..160、SceneMaterialPS 544 B 不变、showcase 9 材质与 8 材质夹具 + 10 个负向）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests` → 84 份现役产物对 `out/m6-01-shader-md5.txt` 0 变化（88 行 = 84 现役 + 4 退役；**2026-11-01 M6-02 重钉**，那一轮写的是 76 份对 `out/m5-04-shader-md5.txt`）、M5-03→M5-04 恰好 `transmission.frag.{dxil,spv}` 两行移动、delta 2 行与 M5-03 era 记录一致、M5-02→M5-03 只多 transmission 两行（这两条 era 比对没动）→ SPIR-V 44 行普查 → 12 条历史像素臂（Vulkan/D3D12 各六）→ 两后端 showcase + 七对单球 A/B → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`（**2026-11-02 M6-03 重钉**：那一段现在读 `out/m6-03-shader-md5.txt` 的 110 行（两半各 55），两半各 `assert len(current) == 53`，SPIR-V 普查对 55 行期望表；三条 era 比对与历史快照一字未动。本轮还把这份里 `register(t` 的针脚从 16 抬到 18——多出的是 AO 的两条 `StructuredBuffer`，`register(s)` 仍是 16，采样器预算的原意没变。）
bash out/m5-04-verify.sh  # 扩散透射与色散门禁（七段，**没有 freeze 通道**）：静态不变量（32 个 legacy 家族管线槽不变（Forward+ 家族后共 64）、透射片元 16 采样器 + 4 UBO（槽 9/10 是扩散透射图与颜色图）、`TransmissionPS` 272 B / 12 个 vec4 偏移 64..256、`SceneMaterialPS` 544 B 不变、扩散与色散着色（模式位、tint、背景十字核、三 IOR 循环）、两扩展 required 白名单与 warning、9 材质 showcase + 8 材质夹具 + 10 个负向、m4-01 表 44 行）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests` → 84 份现役产物对 `out/m6-01-shader-md5.txt` 0 变化（**2026-11-01 M6-02 重钉**，那一轮写的是 76 份对 `out/m5-04-shader-md5.txt`）、delta 恰 `transmission.frag.{dxil,spv}` 两行（新哈希等于磁盘产物、旧哈希等于 m5-03 era 记录）、m5-03→m5-04 其余 78 行相同（era 比对没动）→ SPIR-V 44 行普查 → 12 条历史像素臂（Vulkan/D3D12 各六）→ 两后端 showcase + 七对单球 A/B（3 对 0 像素、4 对非 0）+ `--msaa 1` 臂 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`（**2026-11-02 M6-03 重钉**：84 份比对改成 106 份对 `out/m6-03-shader-md5.txt` 的 110 行、SPIR-V 期望表 46 → 55 行，`register(t` 针脚与 m5-03 同批改到 18；delta 与两条 era 比对没动。）
bash out/m5-05-verify.sh  # 量化网格导入门禁（六段，**没有 freeze 通道**）：静态不变量（`KHR_mesh_quantization` 进 required 白名单、按（属性, componentType, normalized, declared）判真的类型表、五处基属性校验点位于几何缓存查找之前、morph 增量走 `decode` 且保留丢目标/丢属性回退、Draco FLOAT 守卫、4 材质 showcase 与浮点孪生、9 个负向夹具、32 个 legacy 家族管线槽（Forward+ 家族后共 64）/ 42 变体 / `src/render`、`shaders` 与 CLI 无 quantization 字样、m4-01 表 44 行）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests`（含 `testMeshQuantization`）→ 84 份现役产物对 `out/m6-01-shader-md5.txt` 0 变化（88 行 = 84 现役 + 4 退役；**2026-11-01 M6-02 重钉**，那一轮是 76 份对 `out/m5-04-shader-md5.txt`、80 行 = 76 + 4）+ SPIR-V 44 行普查 → 12 条历史像素臂（Vulkan/D3D12 各六）→ 量化 showcase 与浮点孪生两后端逐字节 + `--msaa 1` 臂 + 负向 CLI 退出 1 + `--help` 冒烟 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`（**2026-11-02 M6-03 重钉**：快照换成 `out/m6-03-shader-md5.txt`（110 行 = 两半各 55、每半 53 现役），SPIR-V 期望表断言 46 → 55 行并打印 `spir-v table: 55 rows (53 live + 2 retired) after the M6-03 re-cut`；尾巴补 `exit "$fail"`（变严，不计进重钉数）。）
bash out/m5-06-verify.sh  # 材质变体门禁（六段，**没有 freeze 通道**）：静态不变量（`KHR_materials_variants` 进 required 白名单、根 variants 表与逐图元 mappings 的解析、名称优先再 0-based 下标且未知名字列出全部候选、重映射发生在 `traverseNode` 之前的解析后模型上、`LoadOptions.variant` 进 `AssetKey` 与元数据、`src/render` 与 `shaders` 不出现扩展名、6 材质 / 5 图元 / 3 变体 / 9 映射 showcase、2 正向 + 5 负向夹具、32 个 legacy 家族管线槽（Forward+ 家族后共 64）/ 42 变体、m4-01 表 44 行）→ 两配置干净构建 + CTest 6/6 ×2 + `mr_asset_tests`（含 `testMaterialVariants`）→ 84 份现役产物对 `out/m6-01-shader-md5.txt` 0 变化（**2026-11-01 M6-02 重钉**，那一轮是 76 份对 `out/m5-04-shader-md5.txt`）+ SPIR-V 44 行普查 → 12 条历史像素臂（Vulkan/D3D12 各六）→ 两后端 showcase 六臂（none / `--variant 0/1/1 按名/2/1 重跑`，none vs 0、按名 vs 下标、重跑均逐字节相同，另两变体各 5,815 px 差异）+ `--msaa 1` 臂 + 两个负向 CLI 臂（未知名字 / 越界下标均退出 1）+ `--help` 冒烟 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`（**2026-11-02 M6-03 重钉**：同 m5-05——快照 106 份 / 110 行、期望表 55 行、`mr_add_shader_variant(` 计数 42 → 53；尾巴同样补 `exit "$fail"`。）
bash out/m6-04-verify.sh  # 材质采样器按需分层门禁（十二段，**没有 freeze 通道**）：静态不变量（阶梯 `{12, 1, 0}` 材质槽 → `{16, 5, 4}` 片元采样器、管线槽 32 core + 16 narrow opaque + 32 Forward+ = 80 且 FP 基座在 48、窄档只路由 legacy 家族的不透明绘制且惰性创建、44 变体——两条包装只 `#define MR_MAT_SLOTS` 后 include 未改动的 `scene.slang`、四张表 92 行快照 / 4 行 delta / 88 行 M6-01 快照 / 46 行 SPIR-V 期望表）→ 两配置干净构建（警告 0，`Validating 44 DXIL container(s)` → `DXIL validated: 44/44 container(s)`）+ CTest 6/6 ×2 + `mr_render_tests`（阶梯槽代数在内，末行 `all render checks passed`）→ 88 份现役产物对 `out/m6-04-shader-md5.txt` 0 changed（92 行 = 88 现役 + 4 退役；M6-01 那 84 行逐字节不变、4 份新增等于 delta 表）+ SPIR-V 44 模块对 46 行期望表 0 orphan → 12 条历史像素臂（Vulkan 对 `out/m4-09-pixel-baseline`、D3D12 对 `out/m3-06-baseline`，各六条 `identical`）→ 窄档等价臂两后端 13 对 / 18 份 BMP **逐字节相同**（含 `--no-ibl`、`--no-shadows`、`scale_block` 与透射/OIT/Forward+ 内容，每臂硬断言 `Pipelines created: 10 scene`；Forward+ 臂按设计不分层，只登记 `untiered family, scene pipelines 10`）→ 启动 A/B 同轮三轮中位（`pbr_showcase` 102.02 → 103.77 ms、`scale_block` 155.39 → 160.71 ms，**只记录不判预算**）→ `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`，末行 `M6-04 verify: PASS`（总日志 `out/m6-04-verify.log`、逐臂日志在 `out/m6-04-verify/`，八份历史门禁复跑汇总在 `out/m6-04-gate-summary.txt`）（**2026-11-02 M6-03 就地标注**：本轮的静态段随后被重钉到 53 变体 / 106 产物 / 110 行 / 55 行口径，`renderer.h` 的 `scenePipelineSlot` 签名 needle 与 `#error` 计数 2 → 3 也在 stage-2 改正；末行了句 `echo` 改成 `exit "$fail"`，见本节末 M6-03 口径注）
bash out/m6-03-verify.sh  # 屏幕空间环境光遮蔽门禁（十七段，**没有 freeze 通道**）：静态不变量（`shader_types.h` 的 AO storage 槽常量与三条 `static_assert`、槽代数 `32 core + 16 narrow opaque + 32 Forward+ + 32 AO legacy + 32 AO Forward+ = 144`、`renderer.h/.cpp` 的 AO 接线 needle 与 `SDL_BindGPUFragmentStorageBuffers` ≥ 4、`debug_view.h` 的 `Ao = 5` 与 mode 编码 3、四条 CLI 帮助行 + 两条 warn-and-reset 互作文案 + `0–1`/`0.01–10` 两条范围、`scene_shade.slang` 的七处 `#if defined(MR_SCREEN_AO)` 与 `#error "MR_SCREEN_AO requires the twelve-map tier"` 与 `t16`/`t20` 双声明、`transmission.slang` 自己那两处守卫、九份新着色器体（prepass 恰好 1 个 fragment 入口、六份孪生的 `#define` 计数与 include 目标、两条 compute 的 `CSMain`）、既有五个入口里不许出现 `MR_SCREEN_AO`、`mr_add_shader_variant(` 恰 53 条、单测里的 `kScenePipelineAoBase == 80u` / `…ForwardPlusBase == 112u` / `…Slots == 144u`、四张表 110 行快照 / 18 行 delta / 92 行 M6-04 快照 / 55 行 SPIR-V 期望表（其中六行 `_ao.`、三行 prepass/ssao/ao_blur））→ 两配置干净构建（警告 0，`Validating 53 DXIL container(s)` → `DXIL validated: 53/53 container(s)`）+ CTest 6/6 ×2 + `mr_render_tests` 末行 `all render checks passed` → 106 份现役产物对 `out/m6-03-shader-md5.txt` 0 changed（110 行 = 106 现役 + 4 退役；pre-M6-03 的 88 行与 pre-M6-04 的 84 行各自逐字节不变、18 行新增等于 delta 表）→ SPIR-V 53 模块对 55 行期望表 0 orphan，并另断言 AO 声明普查 `3 legacy at bind 16, 3 Forward+ at bind 20, 6 in all` → 六条 Vulkan 历史像素臂（对 `out/m4-09-pixel-baseline`）→ 六条 D3D12 臂（对 `out/m3-06-baseline`），各六条 `identical` → `--no-ssao` 逃逸臂在六条 Vulkan 臂上既等于冻结基线又与不带开关的运行逐字节相同 → AO 开关矩阵 16 臂（两后端 × MSAA 4/1 × legacy/FP × 是否含透射）全部退出 0 → 四对 intensity 对照（`i0` 逐字节等于 AO 关闭、`i1` 必然不同，每臂硬断言 `scene pipelines 6 -> 12`）→ `--debug-view ao` 与两条 CLI 互作臂 + 两个越界参数各退出 1 → 预渲染与 AO 编码跨度同轮三轮中位（**只记录不判预算**，判据只有三条结构性断言）→ Debug `--gpu-debug` 120 帧长臂（账本 `0 live … created 271, released 271, peak 132`）→ 带 `--ssao` 的 resize/最大化/最小化/还原冒烟（9 次目标重建、0 验证错误）→ `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py` + `check_capi.py`（两配置），末行 `M6-03 verify: PASS`（总日志 `out/m6-03-verify.log`、逐臂日志在 `out/m6-03-verify/`，九份历史门禁重钉与复跑汇总在 `out/m6-03-gate-summary.txt`）
```

这份独立门禁清单列到 M6-03；`out/m6-01-verify.sh`、M6-02 与 M6-04 的口径迁移与 `out/m7-00-verify.sh` 的分段和判据写在[实施清单](implementation-checklist.md)对应里程碑节里，本节不重复。

> **2026-11-01 的口径注**（上面这份清单里 `CTest 6/6` 与产物数字的出处）：第 6 项 `mr_capi` 由 M7-00 S2 注册进 CTest（`CMakeLists.txt` 里 `add_test(` 实测 6 条），两配置干净构建后 `ctest` 打印 `100% tests passed, 0 tests failed out of 6`（`out/m6-02-rerun/m5-03-verify.log`、`out/m6-01-verify/ctest-release.log`）；`tools/ci_linux.sh:8` 与 `tools/ci_macos.sh:8` 的头部注释自 S2 起也写 6/6，两个脚本本身只转印 `ctest` 的汇总行、不钉项数，所以 CI 那侧没有「还写 5/5」的残留（那两条分支没有 runner 实测，这里只报脚本里的文本，不替它们声称跑过）。真正还钉着 `out of 5` 的是残留集里两份门禁：`out/m4-02-verify.sh:146` 与 `out/m4-05-verify.sh:102` 拿字面量 `ci: ctest $cfg exit=0 100% tests passed, 0 tests failed out of 5` 比对 CI 汇总行，今天整跑会红在这一句——Windows 侧的 6/6 是实测，Linux/macOS 侧一个 runner 都没碰过。产物口径是 84 份 = 42 `.dxil` + 42 `.spv`、`mr_add_shader_variant(` 42 条、SPIR-V 期望表 44 行、累积快照 `out/m6-01-shader-md5.txt` 88 行（84 现役 + 4 份退役 `ibl_env.*`）。**M6-02 重钉的是「可跑集」七份**——`out/m4-03-verify.sh`、`out/m5-03-verify.sh`、`out/m5-04-verify.sh`、`out/m5-05-verify.sh`、`out/m5-06-verify.sh` 与内嵌链里的 `out/m3-11-verify.sh`/`out/m3-10-verify.sh`（链上的 `out/m0-close-verify.sh` 与静态核对 `out/m4-09-pin-check.py` 另有三处门禁侧修正），五份独立门禁加一次整链复跑全部 PASS。**清单 表 3 的残留集没有重钉**：`out/m4-01-verify.sh`、`out/m4-02-verify.sh`、`out/m4-04-verify.sh`、`out/m4-05-verify.sh`、`out/m4-06-verify.sh`、`out/m4-07-verify.sh`、`out/m4-09-verify.sh`、`out/m5-01-verify.sh`、`out/m5-02-verify.sh` 与 `m3-07`/`m3-08`/`m3-09` 的 delta 段仍按 76/38/40 计数，所以那些条目上面的产物数字按脚本实况保留、今天整跑它们会红——这一句是按脚本里的分母推的，不是实测。同理，残留集那些行里写的 `CTest 6/6` 是**同一份 CTest 目标集**的数字（6/6 本身在 `out/m5-03-verify.sh` 与 `out/m6-01-verify.sh` 里实测过），不是那几份门禁各自跑出来的——`out/m4-06-verify.sh:9` 之类的头部注释还留着「CTest 5/5」，那是落笔时代的文本，本表按今天的目标集写、不跟着注释回退。包体那三个数同样分三档，本轮一条没动：`tools/check_docs.py:38` 的 `FROZEN` 表钉 M4-04 冻结时的 134 文件（它核对的是磁盘上那份已验证的 stage 树，作者决定不重打包，所以这条今天照旧 PASS），`out/m4-04-verify.sh:174` 的整跑判据钉 M5-03 时的 140（1 exe + 1 map + 76 产物 + 31 资产 + 30 许可文本 + 1 声明），而按现役树直接相加会是 152 = 1 + 1 + 84 + 35 + 30 + 1（2026-11-01 现场计数：`out/build/x64-release/shaders` 42 `.dxil` + 42 `.spv`、`find assets -type f` 排除 `.gitkeep` 得 35、`find LICENSES -type f` 得 30）——这一档只是本机现树的算术，本轮没有真出包，所以不写成实测；而且它随会话漂移：那 35 份资产里有 **12 份是生成器的产物、被 `.gitignore:365` 的 `*.glb` 规则留在仓库外**（`git status --porcelain -uall --ignored assets` 列 12 条 `!!`：`lights_cluster_showcase`、四份 `material_*_showcase`、两份 `quantized_showcase*`、四份 `scale_block*`；`git ls-files assets` 只有 24 条），全新 checkout 不跑生成器就凑不出这个数。三档只有在真正重打包时才需要合拢，登记在清单开放项 11。债登记在清单「M6-02」节 表 3，机制与逐份耗时见该节与 `out/m6-02-gate-summary.txt`。

> **2026-11-02 的口径注**（M6-04 把上面这一档整体抬了一格，出处 `out/m6-04-gate-summary.txt`）：现役产物口径是 **88 份 = 44 `.dxil` + 44 `.spv`**、`mr_add_shader_variant(` 实测 44 条、配置期清单 `out/build/x64-release/shader-manifest.txt` 88 行、SPIR-V 期望表 **46 行**、累积快照改指 `out/m6-04-shader-md5.txt` **92 行**（88 现役 + 4 份退役 `ibl_env.*`）；CTest 仍是 **6/6**——M6-04 不新增 CTest 项，阶梯槽代数并进 `tests/test_render.cpp` 已有的 `testMaterialVariants`。b-3 的重钉全部是**门禁侧口径**、判据强度不变：`out/m6-04-a/repin.py` 带着 68 条登记替换（逐文件搜索块出现次数与断言次数不符就中止，改前字节数与 md5 记在 `out/m6-04-a/prepin-m604/inventory.txt`）覆盖 16 份文件——7 份历史门禁（`m4-03`、`m5-03`、`m5-04`、`m5-05`、`m5-06` 与链上的 `m3-11`、`m3-10`）加链首 `m0-close`、两份最新门禁（`m6-01`、`m7-00`）、三份 CI 入口脚本与 `tools/ci_shader_census.py`、`.github/workflows/ci.yml`、`out/m4-03-macos-arm.sh`；改的只有「读哪份快照」与分母（84→88 产物、42→44 变体、88→92 行快照、每半表 44→46、`m4-09-pin-check.py` 的豁免元组不动），`assert not new and not changed and not gone`、`md5sum -c` 与像素 `cmp` 一条没删，允许缺席的文件仍只有那四个 `ibl_env` 名字；`tools/ci_shader_census.py` 保持 CRLF，因为 `ci_windows.sh` 要比对它的文本。复跑实况 **8/8 PASS**、八份 PASS 墙钟合计 2,780.069 s = **46m20.069s**（逐份 `m5-03` 3m15.281s / `m5-04` 3m47.907s / `m5-05` 3m13.025s / `m5-06` 4m43.835s / `m6-01` 3m51.790s / `m7-00` 2m23.185s / `m1-08` 10m0.121s / `m4-03` 15m4.925s，每份的 `.log`/`.exit`/`.time` 以 `-m604` 后缀留在 `out/`）；`m1-08` 与 `m4-03` 各自内嵌同一条链，所以链这一轮跑了两遍，`m3-04-stability` → `m0-close` → `m3-11` → `m3-10` 两遍都通过、六条冻结 720p 基线逐条 `identical`。中间有**一次红跑**：`out/m1-08-verify.sh` 第一跑 9m58.682s 退红在长稳臂的 `swaps >= 3 且 hits >= 2`（实测 `swaps=3 hits=1`），读它自己的日志是启动换入 1,936.06 ms + Debug 冷缓存解码 1,713.85 ms、`--hidden --novsync` 约 785 FPS 下第 200 帧的请求还没落地就被第 800 帧的 latest-wins 顶掉；同一份二进制、零改动的第二跑打印 `swaps=4 hits=2` 并 PASS。判为既有的编排竞态（同类见架构 §5.44 ③），红日志保留不删、该臂的帧预算**没有**在本轮改（改了就得整链再跑一遍），登记成后续债。同样**不在本轮重钉范围**的还有仍按 M6-01 口径断言的 `out/m4-01-verify.sh`、`out/m4-02-verify.sh`、`out/m4-05-verify.sh`、`out/m4-09-verify.sh`、`out/m5-01-verify.sh`、`out/m5-02-verify.sh` 与 `out/m4-02-linux-arm.sh`——今天整跑它们会红，这一句同样是从脚本里的分母推的、不是实测；债登记在清单 M6-04 表 2 与架构 §12 第 54 条 ⑧。`out/m4-03-verify.sh` 的 Metal 前端代理这一轮报 **40 of 44**（分母随 44 个入口抬，缺的四条还是 `scene_skin`/`scene_skin_morph`/`shadow_skin`/`shadow_skin_morph` 顶点那四条已知 Slang 发射器限制）。

> **2026-11-02 的 M6-03 口径注**（屏幕空间 AO 把上面那一档从 M6-04 的 44/88/92/46 抬到 **53/106/110/55**，出处 `out/m6-03-gate-summary.txt`）：现役产物 **106 份 = 53 `.dxil` + 53 `.spv`**、`mr_add_shader_variant(` 实测 **53** 条（`prepass.frag` 只出片元产物，运行时复用 `scene` 的顶点入口，所以那一族只加一行）、配置期清单 `out/build/x64-release/shader-manifest.txt` **106 行**、SPIR-V 期望表 **55 行**（实测 `checked modules: 53, orphans: 0`、`expected table rows: 55`、`retired rows: 2 absent`，`out/m6-03-verify/census.log`）、累积快照改指 `out/m6-03-shader-md5.txt` **110 行**（106 现役 + 4 份退役 `ibl_env.*`），delta `out/m6-03-shader-delta.txt` 21 行 = 3 行注释 + **18 行哈希**；场景管线槽 80 → **144**（五段代数写在 §5.5）；**CTest 仍是 6/6**——AO 的槽代数并进 `tests/test_render.cpp` 已有的 `testMaterialVariants`，没有新增 CTest 项；DXIL 容器复验 **53/53**（两份干净构建日志 `out/m6-03-verify/build-{release,debug}.log` 的 `Validating 53 DXIL container(s)` → `DXIL validated: 53/53 container(s)`）。b-3 的重钉分**两个阶段**：阶段一 `out/m6-03-b/repin.py` 登记 **95** 条替换、覆盖 **17** 份文件（逐文件字节数与改前 md5 在 `out/m6-03-b/prepin-m603/inventory.txt`；某个搜索块出现次数与登记不符就中止该文件；`tools/ci_shader_census.py` 保持 CRLF，因为 `ci_windows.sh` 要比对它的文本），阶段二 `repin2.py` **9** 条覆盖 **6** 份（`out/m6-03-b/prepin-m603-stage2/inventory.txt`）。阶段一有 **4 次红跑**（`m5-03` 3m38.304s、`m5-04` 3m39.982s、`m6-04` 4m11.662s、`m1-08` 10m31.999s，合计 22m1.947s），其中前三次的根因是同一条机制：一份门禁的 python 块死在它的**第一条** assert 上，下面的针脚从没被求值，所以阶段一改到了四条阶段一够不着的口径——`out/m5-03-verify.sh:173` 与 `out/m5-04-verify.sh:164` 的 `register(t` 断言 16 → **18**（多出的两个是 AO 的 `StructuredBuffer` 声明，`register(s)` 仍 16、同一半边的 20 条 `[[vk::binding(` 也没动，所以这条断言原本要守的采样器预算结论依然成立）、`out/m6-04-verify.sh:130-131` 的 `scenePipelineSlot` 签名与调用点针脚（签名尾部多了 `bool screenAo = false`）、`out/m6-04-verify.sh:186` 的 `#error` 2 → **3**（第三条就是 `MR_SCREEN_AO requires the twelve-map tier`）。**唯一一处强度变化不是重钉**：`out/m5-05-verify.sh:618`、`out/m5-06-verify.sh:597`、`out/m6-01-verify.sh:711`、`out/m6-04-verify.sh:627` 四份尾巴补上 `exit "$fail"`——它们此前打印 `FAIL` 仍退出 0（阶段一的驱动行就是这么抓到的），这一处按变严登记、不计进上面 95/9 的重钉数。复跑实况 **10/10 PASS**：九份历史/链 PASS 墙钟合计 3,217.708 s = **53m37.708s**，加新门禁 `out/m6-03-verify.sh` 的 5m2.567s = **58m40.275s**，把四次红跑算进去本轮门禁总墙钟 4,842.222 s = **80m42.222s**（逐份 `.log`/`.exit`/`.time` 以 `-m603`/`-m603b` 后缀留在 `out/`；`m7-00` 与 `m4-03` 保留阶段一记录，因为阶段二没碰这两份脚本）。**2026-11-02 文档收口后同一份脚本又完整复跑了一次**：十七段全绿、末行 `M6-03 verify: PASS`、`.exit` 0、墙钟 `367.998s = 6m7.998s`（`out/m6-03-verify-closure.{log,exit,time}`），首跑那次的日志与分段目录分别归档在 `out/m6-03-verify-pass-b.log` 与 `out/m6-03-verify-snapshot-b/`；这一笔**不并入**上面 58m40.275s / 80m42.222s 的轮次台账（台账按首跑记账），两轮日志逐行只差第 14 段的 16 行毫秒、第 16 段那行 `Window pixel size changed`（9 → 8）与尾部 5 行计时，剩下 162 行逐字节相同。`out/m4-09-pin-check.py` 这一轮打印 `launcher files: 54, sites: 170, direct3d12 sites: 112`，而冻结清单 39 行 / 94 处一字未动、`per-file counts matched: yes`。`out/m4-03-verify.sh` 的 Metal 前端代理报 **49 of 53**（分母随 53 个入口抬，缺的四条还是 `scene_skin`/`scene_skin_morph`/`shadow_skin`/`shadow_skin_morph` 顶点那四条已知 Slang 发射器限制）。**三条没修的债**（原文见 `out/m6-03-gate-summary.txt` 末节）：① `out/m1-08-verify.sh:445-464` 长稳臂的 `--frames`/`--load-during` 帧预算竞态——本轮第一跑红在 `swaps=3 hits=1`，读它自己的子日志是启动换入 1,936.06 ms 加 Debug 冷缓存解码 1,713.85 ms，`--hidden --novsync` 约 785 FPS 下第 200 帧的请求还没落到注册表就被第 800 帧的 latest-wins 顶掉；同一份脚本、零改动的第二跑打印 `swaps=4 hits=2` 并 PASS。判为既有的编排竞态（同类见架构 §5.44 ③），**没有**把判据放宽成 `hits >= 1`，红日志保留；② 仍按 M6-01 口径断言、两轮重钉都没覆盖的 `out/m4-01-verify.sh`、`out/m4-02-verify.sh`、`out/m4-05-verify.sh`、`out/m4-09-verify.sh`、`out/m5-01-verify.sh`、`out/m5-02-verify.sh` 与 `out/m4-02-linux-arm.sh`——今天整跑它们会红在分母而不是红在产品，这一句同样是从脚本里的分母推的、不是实测；③ 门禁打印的中文落进日志时用的是控制台代码页而非 UTF-8（`out/m6-03-verify.log` 因此不是合法 UTF-8），纯信息性、没有判据读它，但今后任何 grep 中文字符串的检查器要按 cp936 读日志，或脚本改印 ASCII。

**CI（M4-05）里跑什么、不跑什么**：`.github/workflows/ci.yml` 在 M4-05 时只有一个 `windows-latest` job，步骤是 checkout → 从 `vcpkg.json` 取 `builtin-baseline` 并 clone/bootstrap vcpkg（托管镜像自带的 vcpkg 不保证含该 commit）→ `actions/cache@v4`（key 含 `hashFiles('vcpkg.json')`）恢复/保存 `vcpkg-cache` → `python tools/check_ci_workflow.py` → `bash tools/ci_windows.sh`（`VCPKG_ROOT` 经 job `env`）→ 失败时 `actions/upload-artifact@v4` 上传 `out/ci-logs`。CI 只跑**无 GPU** 的四类判据（两配置构建、CTest 6/6（**2026-11-01 S2 起**，第 6 项 `mr_capi` 不开设备；M4-05 落这笔描述时是 5/5）、着色器产物普查 + 53 个容器 `dxil.dll` 复验（M4-05 落笔时是 39、M6-01 起 42、2026-11-02 M6-04 起 44、同日 M6-03 起 **53**，`tools/ci_windows.sh:9-10` 的头注释同批改写为「106 = 53 .dxil + 53 .spv, stamp fresh」与「a fresh dxil.dll validation of all 53 containers」；本轮同样没有重跑 `tools/ci_windows.sh` 这条入口、改的是它的期望值；53 份容器复验的实测出处是两份干净构建日志 `out/m6-03-verify/build-{release,debug}.log` 里的 `Validating 53 DXIL container(s)` → `DXIL validated: 53/53 container(s)`。托管 runner 仍未跑过，见下）、`--help` 冒烟）；像素/性能/长稳/打包/声明门禁全部留在本机——托管 runner 没有 GPU，性能口径还要求同机同驱动。`tools/ci_windows.sh` 不联网、不装依赖，只要求 `VCPKG_ROOT` 与 `cmake/ctest/ninja/python` 在 PATH 上（VS 环境由 `MR_VSDEVCMD`/`vswhere`/Program Files 三种方式发现后用 `cmd` 重入）；首次全量构建（Slang/DXC/SDL3/KTX/Draco）在托管镜像上的耗时未实测，`timeout-minutes: 120` 是上限不是预期。**首次推送后的第一跑是作者动作**：`.github/` 在本里程碑才新建，仓库此前从未跑过托管 CI，文档只写「已接线、待首跑」。〔M4-02（2026-10-29）起是两个 job：`windows`（不变）+ `linux`（钉 `ubuntu-24.04`，apt 装依赖后跑 `bash tools/ci_linux.sh`，无 GPU 判据 + Xvfb/lavapipe 渲染冒烟），检查器升到 60 条且 `ubuntu-` 移出禁止串；macOS 仍留 M4-03。见 §11 与架构 §5.34。〕

`out/m3-10-verify.sh`、`out/m3-10-regress.sh`、`out/m3-10-soak.sh` 支持 `MODEL=`/`POSES=`/`SIZE=`（regress 另有 `EXE`/`OUT`/`BASE`）换模型与口径，任何第三方 `.glb` 放进 `assets/models/external/` 后都用同一命令与同一预算表测量；默认资产与基线仍指向上表的 `scale_block*.glb`。

`--driver` 的取值就是 SDL 的后端名（`direct3d12`、`vulkan`；不识别的名字在 `SDL_gpu.c:625` 报 `SDL_HINT_GPU_DRIVER <名字> unsupported!` 并由本项目归类为 `Configuration stage=device_create`，退出码 1）。**不传 `--driver` 时 Windows 优先 `vulkan`、失败才回退 `direct3d12`**（`src/gpu/device.cpp:148-156`，作者 2026-10-28 的决定，里程碑 M4-09；原句「优先 `direct3d12`、失败才回退 `vulkan`，这条顺序是产品合同」自 M0 起成立、到 M4-01 结项时仍是合同，此处按该决定有意 supersede，历史与代价见架构 §12 第 38 条）。这条顺序换过来的连带成本是：所有历史冻结像素基线都在 D3D12 上取的，每一个不传驱动的臂都会悄悄换后端重画——M4-01 首跑就被内嵌链这么抓到过（§12 第 37 条 ⑨）。所以 M4-09 不给历史臂重录基线，而是把每个启动点**显式钉** `--driver direct3d12`（实测清单 `out/m4-09-pin.txt`：39 个文件 94 处，26 个 shell 脚本 71 处 + 12 个 `.bat` 21 处 + `out/m0-27-window.ps1` 2 处），判据不是「臂还退出 0」而是**后端可证**：每个历史日志里 `GPU driver: direct3d12` 的出现次数等于该脚本的运行点数（静态核对 `python out/m4-09-pin-check.py`，运行期核对见 `out/m4-09-verify.sh` 末两段；2026-11-01 的整跑实况是 `launcher files: 52, sites: 154, direct3d12 sites: 110`，2026-11-02 M6-03 复跑是 `launcher files: 54, sites: 170, direct3d12 sites: 112`——比 11-01 多的两份正是 `out/m6-04-verify.sh`（total 5：1 处显式 `direct3d12` + 4 处不钉）与 `out/m6-03-verify.sh`（total 11：1 处显式 + 10 处不钉），那新增的 14 处不钉落在 M6-02-b 放宽的 `POST_M4_09_FILES = ("m5-", "m6-", "m7-")` 豁免前缀里（这些门禁的默认驱动臂按设计不传 `--driver`）；冻结清单仍是 39 行 / 94 处 `per-file counts matched: yes`——M6-02-b 把 `POST_M4_09_FILES` 豁免元组从只有 `m5-` 扩成 `("m5-", "m6-", "m7-")`，因为 `out/m6-01-verify.sh` 的 Vulkan 臂按设计不传 `--driver`，见 `out/m6-02-rerun/pin-check-after-fix.log`）。Vulkan 默认路径自己的基线在新目录 `out/m4-09-pixel-baseline/`（可见窗口、不传 `--driver`、不传 `--hidden`），它只与自己的两跑复现比较，不与 D3D12 基线互比（两后端不逐字节相同）。要比较两个后端只能显式传：`mr.exe --driver vulkan --gpu-debug --frames 3 --screenshot vk.bmp` 对 `--driver direct3d12`，同一台机器上两行 `GPU:`/`Shader format:` 证据（NVIDIA 卡、`621.1.0.0` / SPIR-V mask `0x2` 与 `32.0.16.2101` / DXIL mask `0xc`）是比对的前提。两个运行期注意点：① **`--hidden` 下 Vulkan 不出交换链纹理**（`SDL_AcquireGPUSwapchainTexture` 返回空 → 本帧记为 skipped），所以以「已呈现帧」为口径的东西不动，三条都是实测：`--benchmark` 打印 `Benchmark produced no samples (all frames were skipped)` 并仍退出 0（`out/m4-01-verify/arms-vulkan/benchmark.log`，D3D12 同臂打印完整的 `Benchmark: frames 24 …`）、`--load-during` 连排队都不发生（`arms-vulkan/registry.log` 0 行 `Load queued at frame` vs `arms-d3d12/registry.log` 1 行）、`--heartbeat` 一行 `Soak:` 也不打印（`--hidden` 12 帧 0 行，同一命令换 `--driver direct3d12` 是 7 行，去掉 `--hidden` 的可见窗口是 6 行，见 `out/m4-01-heartbeat-probe/`），截图仍可用（取离屏 LDR 目标）；后端耗时与这两条路径必须在**可见窗口**测（`out/m4-01-arms.sh` 的 `registryvis`/`benchmarkvis` 就是为此，判据见架构 §12 第 37 条 ⑤ 与其后的 ⑪）。默认改成 Vulkan-first 之后这条不对称的**落点**变了：任何「不传驱动且带 `--hidden`」的运行现在直接命中 Vulkan，所以以已呈现帧为口径的历史臂一律显式钉 `--driver direct3d12`（见上），而默认路径自己的长稳对照放在**可见窗口**跑（`out/m4-09-verify.sh` 的长稳对照段，两臂 `不传驱动` 对 `--driver direct3d12`，数字见清单 M4-09 快照）；② `--mip-probe` 在 Vulkan 上会打印 `GPU case skipped: a level framebuffer would be zero-sized on Vulkan` 并正常退出，那是零尺寸帧缓冲守卫（`src/render/mip.h:89-92`）在起作用，不是失败。

`--load-during <frame=path>` 的分隔符是 `=`（不是 `:`），`--load-budget` 单位是 KiB（CLI 接受 64–100000，运行期再 clamp 到 64–262144），`--load-slice` 单位是 ms（1–500）。`--load-during` 与 `--screenshot` 互斥、在 `--no-async-load` 下被 warning 忽略，所以截图矩阵一律用默认异步路径。**夹具不在 exe 旁**：`tests/fixtures/` 不会被复制，坏资产用例必须传绝对 Windows 路径。`--frames N` 只统计「场景已就绪」的帧，纯天空加载帧单独计为 `Benchmark loading frames`；M3-10 起 `--frames` 的上限放宽到 10,000,000（长稳需要十余万帧），其余整数选项仍限 100,000。`--benchmark-poses N` 默认 1，`N > 1` 时每位姿先复位相机再取景、各采 `frames/N` 帧，`--camera-*` 会 warning 并被忽略。`--heartbeat N` 每 N 个**已呈现**帧（含加载期天空帧）打印一行 `Soak:` 统计与常驻显存账本，与 `--frames` 的 ready-frame 计数不可直接换算。

`out/configure-*.bat`、`out/build-*.bat`、`out/test-*.bat` 是同一套命令的封装（内部先 `VsDevCmd.bat` 再执行 preset）。`out/build-clean-release.bat` / `out/build-clean-debug.bat` 是同一命令加 `--clean-first`，M0 门禁用它证明校验不是增量残留。`--clean-first` **不会删除退役产物**，且构建前必须没有任何 `mr.exe` 在跑——残留进程会锁住 `bin\mr.exe`（`LNK1104: cannot open file 'bin\mr.exe'`）并让 M0-27 的重开预检失败，所以 `out/m0-close-verify.sh` 第一步用 `powershell (Get-Process mr).Count` 硬性拒绝（Git Bash 的 `ps` 看不到这类孤儿进程，别用它代替）。`test-*.bat` **先构建再 ctest，构建失败即以非零码退出且不跑测试**：单独调用 `ctest` 会在上一次构建中断时继续执行残留的旧测试二进制，从而报告「全部通过」。同理，把构建输出直接管道给 `grep`/`tail` 会让 shell 只看到过滤命令的退出码，验证时必须 `> log 2>&1` 后读 `$?`。

实测结果（2026-10-27）：

| 项目 | 结果 |
| --- | --- |
| manifest 解析/安装 | 通过；版本与 baseline 一致 |
| Debug 配置/构建 | 通过，无 MSVC 警告 |
| Release 配置/构建 | 通过，无 MSVC 警告 |
| CTest | Debug 4/4、Release 4/4（`mr_math`、`mr_gltf`、`mr_render`、M3-04 起另有 `mr_loader`）；M2-06 后 `mr_render` 另覆盖 OIT 合成的两条代数性质（单层 == `SRC_ALPHA`、等色 5 层 == 排序混合）、权重随距离/α 单调与界内、累加顺序无关、退化包围盒的深度尺度下界；M2-07 后 `mr_gltf` 覆盖 punctual 灯导入（类型/默认值/父节点旋转/多节点复用/坏引用），`mr_render` 覆盖重要性截断、0.5 m 重要性下限、range 不可达丢弃与方向/点/spot 衰减参考实现；M2-08 后 `mr_gltf` 覆盖 UV 变换五槽位、`texCoord` 回退、emissiveStrength 默认/乘算与五类畸形扩展，`mr_render` 覆盖 UV 矩阵/逆矩阵与切线基参考值；M2-09 只改 GPU 资源与管线状态，未新增 CPU 单测，以 `--msaa 1` 基线逐字节回归、4× 边缘像素对比与 Debug 验证层为准；M2-10 新增计时与 `--camera-*` 覆盖，同样不改变 CPU 数学，以基准矩阵、像素回归与稳定性脚本为准；M3-01 在 `mr_gltf` 新增动画导入/STEP-LINEAR-CUBICSPLINE 采样/父子世界矩阵参考值，在 `mr_render` 新增循环/非循环时间推进，并以 t=0 与 `--no-animation` 逐字节一致、动画差异与稳定性脚本为验收；M3-02 在 `mr_gltf` 新增 skin 导入/调色板/LBS 顶点与法线/逐关节包围盒/回退链路（`testSkinning`，夹具 `skinning_sampling.glb`），以蒙皮 A/B 像素差异、六份静态基线逐字节一致、Debug 验证层与 1080p 4× 性能对照为验收；M3-03 在 `mr_gltf` 新增 morph 目标/权重导入、三类属性布局、非法 accessor 丢弃与 CPU 相对增量形状参考（`testMorph`，夹具 `morph_sampling.glb`）和 showcase 的逐时刻权重切片与归一化（`testMorphShowcase`，夹具 `morph_showcase.glb`）；M3-04 新增第 4 个测试目标 `mr_loader`（`tests/test_loader.cpp`，10 项：FIFO 顺序与载荷、解码前取消、解码中取消的结果丢弃、未知/已收集 id 的取消、失败传播、worker 内异常转失败、真实资产与同步 `loadGltf` 逐字段等值、并发入队不丢任务、`stop()` 等完当前解码后拒绝新请求、析构停止空闲 worker）。它不开窗口、不建 device，因此不需要 GPU；M3-05 未新增 CPU 单测，验收以 `--mip-probe` 六用例、23 用例像素矩阵与性能/稳定性脚本为准；M3-06 在 `mr_gltf` 新增 `testKtx2Textures`（UASTC→BC7 完整链/5,488 B 块字节、ETC1S→BC7 线性槽、原生 RGBA8 逐像素、缺级回退 RGBA8 level 0、核心 PNG fallback、坏 magic 与不支持格式拒绝，另验 `--no-ktx2` 仍优先 basisu 源），并以 KTX2/PNG 孪生与异步/同步逐字节一致、四组截图与稳定性脚本为验收；M3-07 在 `mr_gltf` 新增 `testDraco`（无损解码逐三角形属性等价、bounds/布局一致、共享 mesh 只解一次、`--no-draco` 与坏位流/越界 bufferView/缺属性/非三角形/morph 拒绝），以 Draco/raw 孪生与异步/同步逐字节一致、六份基线与 56 份着色器产物不变、稳定性脚本为验收；M3-08 在 `mr_render` 新增 `testPostPipeline`（金字塔逐级尺寸与 1 texel 钳制、软膝贡献的零段/膝内二次段/`threshold + knee` 处衔接线性段/单调性/零阈值退化，FXAA 的 sRGB 亮度权重、平坦邻域无方向、水平与垂直边缘达到跨度上限、对角十字抵消、对比阈值下界与绝对下限），CPU 参考与 GPU 共用 `src/render/post.h` 的同一组常量；M3-09 在 `mr_gltf` 新增 `testLodChains`（4 条链的根/级数、声明阈值与 `MSFT_screencoverage` 键名大小写不敏感、缺 `extras` 用默认阶梯、嵌套链取自身级数的默认阶梯、成员改挂链根并计入 `nodeOrder`（先场景节点后按链序）、成员子树世界矩阵、`lod`/`lodLevel` 标签沿最近打标祖先继承、逐级 primitive/triangle 统计与越界级返回 0、场景包围盒含导入的级别）、`testLodLevelCap`（5 级链裁到 `kLodMaxLevels == 4`、阈值保序、默认阶梯覆盖裁后级数、超级节点不入场景也不遍历）、`testLodValidation`（`lod_invalid.gltf` 的 11 条链里 10 条各因一种合格条件作废——含 `skin` 与 `morph` 两类禁制、资产仍算加载成功、只有合格链被插入与打标、被作废链的图元 `lod == -1` 按普通 LOD0 几何绘制）；在 `mr_render` 新增 `testLodSelection`（`sphereFromBounds` 的盒心/盒角半径/退化盒零半径、`tanHalfFovY` 等于 60° 竖直视场半角且与相机常量同源、覆盖率 = 投影半径比、距离减半覆盖率加倍、相机入球与退化切线返回 `FLT_MAX`、零半径链覆盖为 0、`selectLevel` 的压界留精/下界切细/末界以下整链丢弃、4 级 0 下界恒绘制、`--lod-max-level` 是把候选区间截短因而**丢弃下界自动上移**、非单调阈值首个匹配获胜）；M3-10 在 `mr_render` 新增 `testBenchmarkPoses`（8 位姿的 yaw 等分与街面/俯瞰两族交替、N=0/1/3 边界），其余为只读仪器与脚本判据，不新增 CPU 单测；M3-11 在 `mr_render` 新增 `testDebugView`（五模式名称、大小写不敏感解析、空/截断/超长/未知拒绝、`debugViewIsLines`/`debugShading`/`debugShadingCode` 编码）与 `Frustum::worldCorners`（8 角经原 viewProjection 回到 NDC 边界，线框 8 角 / 12 边 / 24 顶点计数），CTest 仍为 4/4（`mr_render` 单可执行内新增用例）；**M1-08 新增第 5 个测试目标 `mr_registry`**（`tests/test_registry.cpp` 的 7 个用例：`testNormalizePath`、`testUnderRoot`、`testAssetKey`、`testSceneMetadata`、`testRegistryLru`、`testRegistryBudget`、`testRegistryViews`——覆盖大小写折叠与规范化、资产根守卫、同路径不同 `sceneIndex` 不等、选项位不同则不等、文件缺失仍可成键、快照在派生前取值且重数组 swap 空、LRU 顺序与 `pinned`/displayed 保护、预算收紧时 LRU 淘汰而超尺寸的显示条目不能被淘汰（预算直接落空）、0 预算只留显示条目、共享视图按尺寸计一次而引用计两次），`mr_gltf` 另加 `escape_root.gltf`（引用 `../outside.png` 必须因根守卫失败）与 `case_key.gltf` + `case_key_image.png`（两种拼写折叠成同一键、打开仍用原始路径），CTest Debug 5/5、Release 5/5 |
| D3D12 + DXIL | 通过（Windows 开发者模式加载未签名 DXIL）；GPU GTX 1650，驱动 32.0.16.2101 |
| 构建期 DXIL 验证（M0-05） | 通过；`out/build-clean-release.bat` 与 `out/build-clean-debug.bat` 各打印 `Validating 37 DXIL container(s)` → `DXIL validated: 37/37 container(s)` + `DXIL selftest: truncated container rejected`（拒绝码 `0x80AA000D`）；门禁另从 `build.ninja` 取 37 个产物用 `mr_dxil_validate --selftest` 独立复校一次，退出码 0。签名不可得，见 §5.3 |
| M0 收尾门禁（2026-10-27） | `bash out/m0-close-verify.sh` → `M0 close verify: PASS`，退出码 0；日志 `out/m0-close-console.log`、分项 `out/m0-close/*.log`。内含干净两配置构建、账本 `0 live`（两配置都报 created 262 / released 262 / peak 117；常驻 Release 720p 120 帧 248.92 → 251.10 MiB、Debug 640×360 87.20 → 89.38 MiB）、泄漏探针（Release 退出码 0、Debug 预期 1，两者都报 `1 live (buffer 1)`）、断言自检（Debug `mr_tests --assert-fail` 崩溃退出码 3、Release 退出码 0）、上传探针（56 作业不等待提交、479,232 字节逐字节匹配、账本回到 0）、8 段 CPU 计时 + 240 帧环形（截图开关逐字节一致）、`Pipeline cache: 7 miss(es), 0 hit(s), 7 live`、内嵌完整 `out/m3-11-verify.sh`（→ `M3-11 verify: PASS`）、`out/m0-27-window.ps1`（→ `M0-27 window verify: PASS`：20 轮焦点切换 + 10 轮退出重开）与两配置 CTest 4/4 |
| 交换链 | `B8G8R8A8_UNORM`、SDR、VSYNC |
| glTF 导入 | 通过；GLB/GLTF、sparse、interleaved/normalized、缺法线、负缩放、Unicode/空格路径；坏资产返回明确错误 |
| 无头截图 | 通过；720p/1080p 下 10 个 showcase primitive 全部可见，alphaMask/BLEND/双面/自发光/负缩放正常 |
| 方向光阴影 | 通过；2048² D32、9 个 caster、光空间 15.63×15.63 m；1024/2048/4096 与 PCF 1/2、bias/normal offset 可调；默认参数无可见 acne，bias=0 出现预期条纹；`--shadow-debug` 灰度因子正常 |
| 阴影调试视图 | 通过；`--shadow-map-debug` 720p/1080p 等比显示 2048² 深度色带（2px 边框、空纹素背景），`--shadow-frustum-debug` 黄色光锥/青色 AABB 线框对齐，两次独立渲染逐像素一致；默认 1080p 输出与 M2-01 基线逐像素一致；Debug `--gpu-debug` 无验证错误；frustum 额外 1 次 draw，帧耗时差异在噪声内 |
| IBL | 通过；启动时 55 个离屏 pass 从天空立方图生成辐照度 32² / 预过滤 128²×8 mip / BRDF LUT 256²，Release 约 8.4–9.1 ms、常驻 1.30 MiB；金属球与粗糙度梯度反射正确，`--no-ibl` 回退半球环境光；两条路径 D3D12 调试层均无 error |
| 天空立方图 | 通过；`sky_cube` 启动时 48 个 pass（8 mip × 6 面）生成常驻 512²×6 面×8 mip `RGBA16F`（16.00 MiB），Release 约 2.2–3.0 ms；背景与 IBL 共用同一张贴图，`--no-ibl` 与开启 IBL 的天空条带逐字节一致（PSNR = inf）；地平线环绕无接缝、天顶在上；`--shadow-debug` 轮廓无天空穿透，线框叠加仍在天空之上；Debug 与 Release 的 720p 截图有 1 个像素相差 1 LSB（天空采样方向的浮点舍入）。M2-07 起天空是主 HDR 通道第一笔，所有既有基线仍逐字节一致 |
| 实例化合批 | 通过；`instance_showcase.glb`（51 draw / 7 段共享几何）合批为 batches 12、draws 14，`--no-instancing` 为 51/53；阴影段 45 投射 → 6 draw。`pbr_showcase.glb` 720p 截图与合批前的 M2-04 基线逐字节一致，新夹具的合批/逐绘制两张截图亦逐字节一致；937 实例压力资产 draws 939→4、shadow 937→2 |
| 逐像素半透明 OIT | 通过；`transparency_showcase.glb`（15 primitive / 12 材质 / 12 段共享几何）在 720p 下 OIT 与 `--no-oit` 有 14456 个像素不同（单通道最大 35、通道和最大 85，PSNR 48.08 dB），差异集中在穿插与多层堆叠带；回归判据是 `pbr_showcase.glb` 的 `--no-oit` Release 720p 截图与 M2-04/M2-05 基线**逐字节一致**，OIT 与同一基线仅 315 个像素、单通道 ≤1 LSB（PSNR 87.54 dB）。透明合批实测 batches 12、draws 14、shadow draws 3（6 caster，BLEND 不投射）。累加目标 2 张全屏（`RGBA16F` + `R16G16_FLOAT`），720p 约 21.1 MiB、1080p 约 47.5 MiB 额外显存（含 2 帧在飞） |
| 点光/聚光 | 通过；`lights_showcase.glb` 加载 4 个实例（1 directional + 2 point + 1 spot）、关键光强度 1.40；`light_probe.glb` 加载 3 个无 directional 灯并打印关键光缺失 warning。`light_probe` 三个 pad 中心在曝光 1.1 下同通道跨 pad 差 ≤2.1/255、曝光 0.5 下 ≤5.4/255，`--light-scale 0` 只剩环境光且三处一致；`--no-gltf-lights` 与带灯渲染差 109,795 个像素。无灯资产 `pbr_showcase.glb` 与 `transparency_showcase.glb` 的 OIT/`--no-oit` 基线全部逐字节一致 |
| 材质扩展（M2-08） | 通过；`material_extensions_showcase.glb` 的贴图球/MASK 板/strength 4 自发光球方向正确，`--shadow-map-debug` 确认 MASK 镂空轮廓随 UV 变换投射。`uv_transform_extended` vs `uv_transform_baked` 720p Release 最大差 1 LSB、232 个像素（Debug 239 个均 ≤1 LSB）；顶点切线对照资产 1523 个像素差 1 LSB、仅 2 个超过 1（单像素最大 11）。六份无扩展 720p Release 基线逐字节一致 |
| MSAA 离屏解析（M2-09） | 通过；`--msaa 1/2/4/8`（默认 4，`--msaa 3` 退出码 1），启动用 `SDL_GPUTextureSupportsSampleCount` 查询并按 8→4→2→1 回退；本机 GTX 1650 对 `RGBA16F`/`D32_FLOAT`/`R16G16_FLOAT` 全档支持。主 HDR 与 OIT 累加通道在 N× 目标光栅化后 `STOREOP_RESOLVE` 到 1×，深度复用多采样目标且不 resolve。`--msaa 1` 与 M2-08 六份 720p Release 基线逐字节一致；4× 相对 1× 的差异只在边缘：pbr OIT 3585 px（单通道最大 180）、transp OIT 3745（131）、material ext 4005（116）、pbr/transp `--no-oit` 3585/3790；2× 2415（204）、8× 4169（180）。对比图 `docs/images/m2-09-msaa-compare.png` |
| 性能基准与回归（M2-10） | 通过；`benchmark_showcase.glb`（62 primitive/10 材质/6 灯，draws 12 / shadow 9 / batches 10）与 `oit_layers_300.glb` 压力资产；`--benchmark` 输出 CPU/record/GPU 提交跨度/墙钟的 mean/median/p95/max 与 draw 统计（GPU 为串行化 submit→fence 跨度，非逐 pass）。参考硬件 i7-9750H / 23.9 GiB / GTX 1650 4 GiB / 驱动 32.0.16.2101；1080p 4× GPU 提交跨度中位数 0.45 ms（预算 4.0 ms），墙钟 2.72 ms / 368 FPS。720p/1080p/1440p/4K 的 1/2/4/8× 矩阵、1080p 开关对照（2.84–2.92 ms，均 <10%）与 300 层 OIT（1080p 4× OIT/`--no-oit` GPU 中位数 49.67/38.99 ms）见清单 M2-10 快照。`--camera-zoom 0.3` 得到 visible 46 / culled 16、draws 12→7。全部 720p Release 像素基线与 M2-09 逐字节一致；Debug `--gpu-debug` 基准场景 120 帧与 300 层 60 帧 0 验证错误；resize 4000 帧退出码 0、9 次目标重建、0 验证错误；MSAA 显存估算 4K 4× 1835.2 MiB、4K 8× 3353.9 MiB 并触发 warning |
| 节点动画（M3-01） | 通过；`--no-animation`、`--animation NAME\|INDEX`（缺失 clip 退出码 1 并列出可用项）、`--animation-time`、`--animation-speed 0–10`、`--animation-paused`、`--no-animation-loop` 均生效；Space/Left/Right/R/L 经注入按键验证。`animation_showcase.glb`（1090 顶点 / 7 primitive / 6 材质 / 2 灯；`showcase` 6 s、`idle` 3 s）两个 clip 在 t=0 与 `--no-animation` 逐字节一致；t=0.75/1.5 相对 t=0 差 84,834/96,695 px，t=6 整周期与静态一致，loop 下 t=7 等于 t=1、非循环 t=6 等于 t=7。`animation_sampling.glb` 覆盖 STEP/LINEAR/CUBICSPLINE、四元数最短路径、父子世界矩阵、首尾钳制与异常通道跳过。六份 720p Release 基线逐字节一致；Debug `--gpu-debug` 120 帧 0 验证错误；resize/最小化/全屏脚本 9 次尺寸变化、0 验证错误、动画推进到 4.29 s；对比图 `docs/images/m3-01-animation.png` |
| GPU 蒙皮（M3-02） | 通过；`skinning_showcase.glb`（899 顶点 / 5 primitive / 2 skin / 8 调色板矩阵 / 6 通道 / 3 s clip）与 `skinning_sampling.glb`（3 skin / 5 primitive / 15 顶点）覆盖 IBM、UINT8 JOINTS、归一化 WEIGHTS、非法 joint/全零权重/额外 JOINTS_1、越界与缺属性回退。`skinning_sampling` 逐值核对调色板、绑定姿态与摆姿后的 LBS 位置/法线、逐关节包围盒；`--no-skinning` 生效且标记仍随关节。六份 720p Release 基线逐字节一致；t=0 与 `--no-animation`/`--no-skinning` t=0 零差异，t=1.5 弯曲姿态差 14,839 px（`--no-skinning` 对照 14,398 px，单通道最大 197）；重复截图逐字节一致，`--no-instancing --no-oit --no-shadows --msaa 1` 组合正常。Debug `--gpu-debug` 120 帧 0 验证错误；resize/最小化/全屏 9 次尺寸变化、0 验证错误、退出码 0。1080p 4× 蒙皮/关闭的 CPU 中位数 1.41/1.28 ms、GPU 提交跨度 1.15/1.11 ms、墙钟 2.65/2.47 ms；对比图 `docs/images/m3-02-skinning.png` |
| 变形目标（M3-03） | 通过；`morph_showcase.glb`（2410 顶点 / 9 primitive / 8 材质 / 2 灯 / 6 个 morph 几何块 / 15 目标 / 13264 delta float4 = 212,224 B / 8 通道 3 s clip）与 `morph_sampling.glb` 覆盖 POSITION、POSITION+NORMAL、POSITION+NORMAL+TANGENT 三种布局、相对增量与绝对/越界/畸形 accessor 目标丢弃、mesh 多 primitive 共享目标、权重范围（`morphWeightBase/Count`）与归一化。统计打印 `Morph: GPU additive | 6 geometry block(s) | 15 target(s) | 6 morph draw(s) | 13264 delta float4 (0.20 MiB) | 12 state float4 per frame`，被丢弃目标只 warning 一次并保留权重槽（增量为 0，权重不再有影响）。t=0 与 `--no-morph`、`--no-animation` 逐字节一致，三开关组合 `--no-morph --no-skinning --no-animation` 与 `--no-morph` 一致；t=1.5 相对 t=0 差 6,602 px（0.72%，单通道最大 178），t=2.25 差 21,523 px（2.34%，最大 182），`--no-morph` 对照仅变 1,439 px（关节旋转），morph 净贡献 21,329 px 且完全局限在变形网格区域（x∈[522,804]、y∈[368,533]），区域内无纯黑/纯白像素，重复截图逐字节一致。六份 720p Release MSAA4 基线与 `out/shader-baseline-m3-03` 的 23 个既有 DXIL 逐字节一致，4 个既有 SPIR-V（`scene`/`scene_skin`/`shadow`/`shadow_skin` 的 vert）只差调试名/装饰顺序与一处提前的 `OpLoad`。管线惰性创建对照：静态 6 scene + 1 shadow、`skinning_showcase` 12 + 2、含 morph 18 + 3、`--no-morph` 退回 12 + 2 且不分配 morph 缓冲。Debug `--gpu-debug` 120 帧 0 验证错误；resize/最大化/最小化/F11/Space/Right 稳定性脚本 9 次尺寸变化、退出码 0、0 验证错误。1080p 4× 的 `--no-morph`/单目标/多目标混合三档（同会话连续 3×600 帧）CPU 中位数逐轮 0.79–0.98 ms、GPU 提交跨度中位数 1.11–1.48 ms（预算 4.0 ms）、墙钟 2.03–2.48 ms，三档的 draws/shadow/batches/instances 均为 10/8/8/9；逐档范围见架构 §10.4，本轮 CPU 比 M3-02 那轮低 0.4–0.6 ms，绝对值只在同会话内比较；对比图 `docs/images/m3-03-morph.png` |
| 异步加载与运行期替换（M3-04） | 通过；`asset::AssetLoader`（`src/asset/loader.{h,cpp}`，进 `mr_core`）单条懒启动 worker + 六态状态机，`gpu::Device` 新增分块非阻塞上传 API，渲染器单槽五相位 + `--load-budget`/`--load-slice` 双预算 + latest-wins 取代 + 一帧内换入 + CPU 副本释放。`load_stress.glb`（9.13 MB / 205,380 顶点 / 1,181,958 索引 / 93 个 mip 级 / 145.98 MiB / 97 作业）实测：解码 250–450 ms 期间 231–270 FPS 持续出帧，上传窗口 121–147 帧，最重单帧提交 16.00 MiB、上传帧 CPU max ≤29.5 ms，去掉预算的对照为 87.31 MiB / 318–359 ms 单帧；swap 17.92–22.53 ms 且 `frame fences` 恒为 0.00 ms；换入后 280 帧 CPU 中位 0.99 ms、GPU 提交跨度均值 0.58 ms、墙钟 1.60 ms（623 FPS）。像素：`out/m3-04-verify.sh` 的 23 个用例异步与 `--no-async-load` **逐字节一致**，六份冻结 720p 基线与 M3-01/02/03 夹具哈希不变，`out/shader-baseline-m3-03` 的 23 个既有 DXIL 不变（本项零着色器改动）。八个资产的「GPU upload」报数在两条路径下完全相同（修复了 buffer 创建侧的重复计数，此前异步多报 23.31 MiB），6 次替换后不漂移。`out/m3-04-stability.sh` 六套件在 Debug `--gpu-debug` 下 0 验证错误、退出码符合预期（首场景坏资产 1、运行期坏资产 0 且旧场景保留），每次替换的等待销毁组恒为 0；Debug 3000 帧窗口脚本 0 错误、60.0–60.1 FPS。数字详见架构 §10.5 与清单 M3-04 快照 |
| GPU mip（M3-05） | 通过；`render::MipGenerator` 默认接管图片 mip：`mip_filter` compute（2×2 盒式平均、法线重归一化、线性目标按 CPU 规则预量化）写 scratch，`mip_copy` 全屏三角形以显式 viewport/scissor 拷进目标 mip（绕开 `SDL_BlitGPUTexture` 在退化 mip 上的空 scissor），同步与异步路径共用。`--mip-probe` 六用例（含 1024×1、非 2 幂、法线贴图、重复生成）Release 全过（逐级 max ≤2、mean ≤0.10，重复逐字节一致），Debug 验证层 0 错误。`load_stress.glb` 上传窗口 121–147 → **11 帧**（8 视图 / 85 级 / 30.67 MiB 生成 / 92.00 MiB 暂存 / 8 作业），上传帧 CPU max 14.7–29.5 → 8.58–9.64 ms，解码 314–358 ms，换入 14.01–14.40 ms，换入后墙钟 1.62–1.68 ms；`--no-gpu-mip` 窗口 96–105 帧 / max 9.19–9.59 ms，去预算仍为 252–256 ms 单帧。23 个用例异步与 `--no-async-load` 逐字节一致；GPU 与 CPU 链 16 例相同、其余最大 mean 0.0109（`load_stress`，0 通道差 >2）。六份 720p 基线以 GPU mip 重新冻结；1080p 4× 墙钟 2.58–2.71 ms。着色器 28 入口 / 56 产物，21 个既有 DXIL 不变。`out/m3-05-stability.sh` 八场景 0 验证错误、无 `GPU mip generation failed`；CTest 4/4（Debug 与 Release）。逐值见架构 §10.6 与清单 M3-05 快照 |
| KTX2/BasisU（M3-06） | 通过；`src/asset/ktx2.{h,cpp}` 用 libktx 4.4.2 读入，UASTC/ETC1S 转 BC7、原生 BC7 直传、原生 RGBA8 取 level 0，其它格式报格式名；`KHR_texture_basisu.source` 优先、核心 `texture.source` 回退；`--no-ktx2` 转 RGBA8 并走 M3-05 mip 链。`ktx2_showcase.glb`（6,129 顶点 / 6 primitive / 6 材质 / 10 图 = 5 KTX2 + 5 PNG / 5 纹理）；KTX2 与 PNG 孪生、异步与 `--no-async-load` **逐字节一致**；KTX2 vs `--no-ktx2` max 51 / mean 0.0056 / 5,191 px（0.563%），1,380 通道 >2、28 >8。上传：KTX2 30 作业 / 0.71 MiB / 6 帧窗口（0.70 MiB 最重帧），`--no-ktx2` 12 / 0.75 MiB / 4 帧（0.73 MiB），Release swap 1.71–2.67 ms。首次转码 Release 25.1–37.0 ms、Debug 107–131 ms，同进程第二次 0.91 ms（Debug 2.0–3.4 ms）。1080p 4× 交替 3 轮：KTX2 2.68–2.76 ms vs `--no-ktx2` 2.63–2.83 ms（区间重叠），同会话 `benchmark_showcase` 2.61–2.77 ms 与 M3-05 持平。六份 720p 基线与 56/56 着色器产物不变；Debug/Release CTest 4/4；`out/m3-06-stability.sh` 九套件 0 验证错误、等待销毁组恒为 0。详见架构 §10.7 与清单 M3-06 快照 |
| Draco（M3-07） | 通过；`src/asset/draco.{h,cpp}` 用 vcpkg `draco` 1.5.7#1 解码，按扩展 uniqueId 取属性、`ConvertValue` 按 accessor componentType 写出、索引统一 uint32，属性/索引追加为合成 bufferView 后注入 accessor，渲染路径零改动；`--no-draco` 对压缩 primitive 直接失败。`draco_showcase.glb` 612,100 B（18,749 顶点 / 110,634 索引 / 4 primitive，3 个 Draco）vs 未压缩孪生 824,408 B（小 25.8%）：Draco/raw 与异步/`--no-async-load` **逐字节一致**，`--no-draco` 退出码 1 并提示 `KHR_draco_mesh_compression`。Release 解码 13.52 ms、导入 31.34 ms（raw 9.30 ms），Debug 解码 346–583 ms，上传 2.14 MiB 与 raw 相同；1080p 4× Draco 1.94 ms vs raw 2.02 ms。六份 720p 基线与 56/56 着色器产物不变；Debug/Release CTest 4/4；`out/m3-07-stability.sh` 八套件 0 验证错误、等待销毁组恒为 0。发布 exe 5,205,504 B，`draco.lib` 104,981,518 B（未保留无 Draco exe，不单列增量）。详见架构 §10.8 与清单 M3-07 快照 |
| 后处理（M3-08） | 通过；`shaders/bloom_{prefilter,downsample,upsample}.slang` + `shaders/fxaa.slang` + `shaders/include/oit_resolve.slang` 与 CPU 参考 `src/render/post.h`，链路 `renderContent → bloom → tonemap（曝光 → 合成 → ACES → sRGB）→ FXAA → 交换链/截图`。6 级半分辨率 `RGBA16F` 金字塔（prefilter 4-tap 盒 + 5 次 13-tap 降采样 + 5 次 9-tap tent 原地加性升采样），阈值取曝光后的亮度、`knee = 0.6 × threshold`，默认 1.0 / 强度 0.10。`--no-bloom --no-fxaa` 的 23 用例与 M3-07 状态、六份 720p 基线**逐字节一致**；后处理开启时 23 用例异步与 `--no-async-load`、4 例重复截图均**逐字节一致**。着色器 36 入口 / 72 产物，既有 56 份中 54 份不变、只 `tonemap.frag` 的 DXIL 与 SPIR-V 变化。1080p 4× 四档 × 3 轮：draws 12/23/13/24（+11/+1/+12），GPU 提交跨度中位数 0.67–1.74 ms（12 次全部 ≤4.0 ms 预算），墙钟 2.66–3.23 ms；每帧槽显存 720p 5.87 MiB、1080p 13.18 MiB。Debug/Release CTest 4/4；`out/m3-08-stability.sh` 七套件 + 7 次换入 0 验证错误、等待销毁组恒为 0，窗口脚本 10 次目标重建、退出码 0。发布 exe 5,218,304 B。详见架构 §5.22/§10.9 与清单 M3-08 快照 |
| 多级 LOD 与剔除（M3-09） | 通过；`MSFT_lod` 的 node 级用法导入（`kLodMaxLevels = 4`、`extras.MSFT_screencoverage` 阈值缺省 `{0.5, 0.2, 0.01, 0.0}`，8 类合格条件逐条命名作废）+ 屏幕覆盖误差 `coverage = radius / (distance · tan(fovY/2))` 选级 + 阈值下界整链丢弃 + compute 剔除探针 `shaders/cull.slang`（12 平面 / 240 B uniform，仅离线复核，不驱动绘制）。`lod_showcase.glb`（12 链 × 3 级 / 36 打标图元 / 全 LOD0 27,650 三角）默认机位 `lod 3/2/4/0`、画 8,642 三角（**−68.7 %**）、draws 27→24、shadow draws 12→9、batches 与 instances 13→10；9 档 zoom + 3 档 max-level + `--no-lod` 全部门通过，`各级绘制 + lod culled + 视锥剔除 == 打标图元数` 在 18 份带链日志成立。像素：孪生门 `lod_showcase.glb --no-lod` == `lod_showcase_lod0.glb` **逐字节一致**（3,686,538 B）、默认选级 vs 全 LOD0 差 146 / mean 0.3205 / 1.814 %、16 用例异步与 `--no-async-load` 逐字节一致、M3-08 的 23 用例矩阵 23/23 不变、16 份新冻结 720p 基线与 4 例重复截图一致、16:9 下 720p 与 1080p 同分布（4:3 为 `lod 2/2/4/0`）。探针 8 臂 × 20 位姿 `errors=0` 且逐图元打包字精确相等。性能（1080p 4×、600 帧、两场景 × 2–3 臂 × 3 轮 = 15 次运行）GPU 提交跨度中位数 1.29–1.75 ms 全部 ≤4.0 ms 预算，无链两臂差 3.7 %/13.1 %/10.9 %（15 % 容差内），链场景三臂区间互相覆盖。着色器 37 入口 / 74 产物，78 份对 M3-08 快照 **0 项变化**、只新增 cull 两份。Debug `--gpu-debug` 16 用例 0 验证错误、11/11 次运行期换入且等待销毁组恒为 0；Debug/Release CTest 4/4（3.66 s / 0.63 s）；发布 exe 5,264,896 B。实施期修复 OIT 陈旧累加（`Renderer::oitComposited`）。详见架构 §5.23/§10.10 与清单 M3-09 快照 |
| 大场景基准与长稳（M3-10） | 通过；`tools/generate_scale_assets.py` 以固定 seed/整数步长自产四个资产（主档 `scale_block.glb` 1,202,284 B：4,208 节点 / 4,203 图元 / 13 材质 / 6 图 / 2 sampler / 3,119 常驻 + 3,023 阴影实例 / 542 条链 1,626 级 / LOD0 820,966 三角（全级 917,990）/ 上传 5.86 MiB；孪生 `scale_block_lod0.glb` 1,150,532 B；低配档 868,164 / 854,576 B），重跑 md5 稳定。仪器：`logSceneSummary`、12 类只读常驻显存账本、`--heartbeat`、`--benchmark-poses`（纯函数 `render::benchmarkPoses`，`mr_render` 的 `testBenchmarkPoses` 钉住序列与 N=0/1/3 边界）。`out/m3-10-verify.sh` 退出码 0：23 用例矩阵 + 六份历史 720p 基线 + 四位姿×两分辨率的八份新基线 + 异步/同步与重复截图 + 孪生门（`--no-lod` vs LOD0 资产截图逐字节、计数器逐字段一致）+ `--lod-debug` 512 框截断 + 78/78 着色器产物不变；720p 4× 8 位姿 GPU 中位数 1.76 ms / 最差位姿 3.88 / GPU max 4.98 / 墙钟 4.19 ms（238.8 FPS）/ 街面剔除 62.9 %、最差 58.5 % / 三角降幅中位 64.1 %；首次就绪 154.61 ms（100.46 解码 + 14.14 四帧上传 + 40.01 派生）。`out/m3-10-regress.sh` 冻结并复核 `out/m3-10-baseline.txt` 的 70 个键（主档 8 位姿×3 轮、低配档 3 轮、13 臂开关矩阵、账本/普查/首次就绪），本次 31 条判据全过：主档 1080p 4× GPU 中位数 3.10–3.30 ms（预算 16.7）、最差位姿 7.27–7.80（≤33.3）、墙钟 5.90–6.04 ms（166–169 FPS）、常驻 524.31 MiB（≤1.5 GiB）、首次就绪 141.31 ms（≤3.0 s），低配档 720p 2× 1.49–1.73 ms（≤33.3）、218–241 FPS，街面剔除最差 58.50 %（≥40 %）、三角降幅中位 64.10 %（≥50 %）；计数器精确、账本 ±0.05 MiB。`--cull-probe` 新增规模臂（4,203 图元 / 542 链 / max level 3），20 位姿全部 `errors=0`：贴地俯视剔除 4,185 个图元、街面 738–959、LOD 丢弃 1,002–1,614。`out/m3-10-soak.sh`：Release 720p 4× `--novsync` 隐藏运行 165,000 帧 / 634.10 s（260.2 FPS 均值、33 次心跳），`retired groups` 恒 0、账本 254.79 MiB 34 次采样恒定、RSS 137.3 MiB 相对第三个样本 −2.56 %，补齐 M0 遗留的 10 分钟长稳；随后 Debug `--gpu-debug` 的 `--lod-debug` 与三次 `--load-during` 换入（等待销毁组恒 0）0 验证错误，CTest Debug/Release 4/4。发布 exe 5,275,648 B、Debug exe 12,243,456 B。详见架构 §10.11 与 §12 第 32 条、清单 M3-10 快照 |
| 调试可视化（M3-11） | 通过；`--debug-view none\|aabb\|frustum\|normals\|material` 启动期固定（默认 `none`、大小写不敏感、非法/缺值退出码 1），`--shadow-map-debug` 优先并 warning 清除 debug view，`--shadow-debug` 与着色视图冲突时 debug view 优先；线框可与 `--lod-debug`/`--shadow-frustum-debug` 叠加。AABB 画当前绘制列表的每图元世界盒（与剔除同一 bounds）并按 L0 绿/L1 黄/L2 青/L3 品红着色，实测 `pbr` 10 框 / 240 顶点、`scale_block` 自动机位 3,119 / 74,856、街面 1,368 / 32,832，容量 4,096 框（3.00 MiB/槽、两帧在飞 6.00 MiB）未触顶；视锥画首次就绪/换入时冻结的自动取景视锥 + 场景 AABB（2 框 / 48 顶点），日志 `0.04 m to 3883.68 m`（pbr）与 `0.23 m / 22312.21 m`（scale）。像素（720p 4×、pinned）：`aabb` max 205 / mean 0.9216 / 47,126 px（5.113 %）、`frustum` 209 / 0.7184 / 89,258（9.685 %）、`normals` 244 / 27.1746 / 100 %、`material` 191 / 23.9381 / 100 %，`normals` vs `material` 14.488 %；四模式各两次截图逐字节一致。draws 24/25/25/12/12，账本 251.10/257.10/251.10/133.91/133.91 MiB（AABB 的 overlays +6.00；着色模式不建 OIT/后处理目标）。78 份着色器产物恰好 6 份变化（`scene.frag`/`oit.frag`/`tonemap.frag` 的 DXIL 与 SPIR-V），37 入口/74 产物不变。默认门：23 用例矩阵 23/23、六份历史基线 6/6、异步/同步与 LOD0 孪生门逐字节，八份规模基线 7/8——`1080p-street` 1 px +1 LSB（禁用两条调试分支仍复现；旧基线存为 `1080p-street.m3-10.bmp`，重冻后 8/8）。Debug `--gpu-debug` 四模式 640×360 / 20 帧 0 验证错误；CTest 4/4。街面 `--novsync` 600 帧 3 轮 A/B：`none` CPU/record/GPU/墙钟 1.99/1.97/3.19/5.31 ms（188.2 FPS、draws 44），`aabb` 2.22/2.20/3.40/5.84（171.1 FPS、45）。画廊 `docs/images/m3-11-debug.png`（`out/m3-11-gallery.py`）。详见架构 §5.25/§10.12 与 §12 第 33 条、清单 M3-11 快照 |
| 资产注册表（M1-08） | 通过；`src/asset/path.{h,cpp}`（规范化/资产根守卫外提）+ `src/asset/registry.{h,cpp}`（`AssetKey`、`SceneMetadata` 快照、LRU 与预算、视图引用计数）+ `Renderer::RetainedScene`（GPU 句柄唯一所有者）。`AssetKey` = 规范化绝对路径 + `sceneIndex` + 字节数 + mtime + ktx2/draco 选项位，Windows 下整串 ASCII 小写折叠；视图 token = `sourceKey + 通道 + 法线 + mip 模式 k/c/g + 格式 + 尺寸 + 级数`；淘汰只在 `retireAfterSwap` 按 LRU，正在显示/正在上传的条目 `pinned`。`out/m1-08-verify.sh` 八段 → **`M1-08 verify: PASS`**、退出码 0：Release/Debug 干净构建 + CTest **5/5**（新目标 `mr_registry` 的 7 个用例）；`A→B→A` 三份 `--capture-at` 截图与单独直接加载**逐字节一致**，命中行 `decode skipped 8.28 ms | upload skipped 2.17 MiB` 配 `Upload window: 0 frame(s)`、`Registry swap: staging 0.00 ms`、无自己的 `Upload frame` 行；`registry_shared_{a,b}.gltf` 第二条插入 `2 image view(s), 2 shared`，账本 `created 221, released 221, peak 113` vs 绕过臂 `231/231, peak 123`（绕过时不打印任何 `Asset registry:` 行），两臂截图逐字节一致；三臂（`--registry-capacity 1`/`--registry-gpu-mib 0`/`--no-asset-registry`）9 份截图与默认臂对应帧逐字节一致，前两者账本与绕过路径完全同形 `397/397, peak 123`；`--registry-capacity 2` 连换 5 模型 6 次换入 `evictions 4`、全部 `0 retired group(s) waiting`、Debug 账本 `0 live`（`573/573, peak 134`）；`--no-asset-registry --no-bloom --no-fxaa` 的六份 720p 基线对 `out/m3-05-baseline` 6/6 一致；墙钟（同会话三轮中位）命中/未命中 11.38/34.58 ms（默认预算）、9.93/53.59 ms（`--load-budget 64`）、13.44/165.72 ms（`scale_block ↔ scale_block_small`），注册表负责的那段 219×/395×/107×；快照深拷 `scale_block` 2.59 ms 插入 + 1.09 ms 命中拷回 = 该次命中的 8.1 %；Debug `--gpu-debug` 200 帧三次换入 0 验证错误；M3-10 长稳换入段重跑 `swaps=4 hits=2`、`0 live`（`created 3451, released 3451, peak 155`）；内嵌完整 `out/m0-close-verify.sh` 与 `out/m3-04-stability.sh` 退出码 0。零着色器改动，78 份产物与 M3-11 快照一致；夹具由 `tools/generate_registry_assets.py` 生成、重跑逐字节稳定。详见架构 §5.27/§6.3/§10.13 与 §12 第 35 条、清单 M1-08 快照 |
| resize/最大化/最小化/全屏/WM_CLOSE | 通过；恢复后继续渲染，退出码 0；3000 帧脚本中天空立方图与 IBL 各只生成一次，离屏目标重建 10 次；M2-05 后对默认模型与 `instance_showcase.glb` 各复测一次，M2-06 后对 `transparency_showcase.glb` 复测一次（6 次尺寸切换、目标重建 9 次），Debug 开验证层退出码 0、0 验证错误；M2-09 的 4000 帧脚本（含 4× 多采样目标）9 次重建、8 次尺寸变化，同样 0 验证错误 |
| 帧在飞与延迟释放 | 通过；2 槽位独立 HDR/D32 + fence，600 帧连续运行与 40 次连续 resize（41 次目标重建）无验证错误 |
| 静态 CRT | `mr.exe` 不依赖 MSVC 运行库 DLL |
| 测试入口自洽性 | 通过；`out/test-*.bat` 现为「构建 + ctest」串联。反向验证：把 `SceneFramePS` 的布局断言临时改回旧值 176，Debug 构建退出码 2 且 `mr_core`、`mr_tests` 两个目标同时 `FAILED`，`test-debug.bat` 在进入 ctest 前退出码 1（日志中无 `Test project` 行）；改回 192（当时的实际值，加入 `oitParams` 后现为 208 B，见 §5.5）后 Debug/Release 构建退出码 0、各自 `3/3 tests passed`（两套配置的 `test_math.cpp.obj` 与 `mr_tests.exe` 均确认重新编译/链接） |
| GPU 验证 | `--gpu-debug` 未见验证错误；仅剩阴影/HDR 通道的 D3D12 clear-value 性能警告（天空立方图与 IBL 的全屏 pass 一律用 `LOADOP_DONT_CARE`，早期 91 条提示已消除）。M2-06 的 OIT 通道在 cdb 下复测 6 帧：0 条 validation error，clear-value 警告仍为每帧 1 条 color + 2 条 depth-stencil（与 OIT 之前同速），两张累加目标清成全零、与资源创建默认值一致，因此不新增警告。M2-07 的 `lights_showcase` 与纯透明 `--no-oit` 各 120 帧 0 验证错误；M2-08 的 `material_extensions_showcase`、`uv_transform_extended` 各 120 帧与顶点切线资产 30 帧均 0 验证错误；M2-09 的 `pbr_showcase`、`transparency_showcase` 各 120 帧 4× 0 验证错误（仅既有负缩放 warning），resize 脚本 4000 帧 0 验证错误；M3-01 的 `animation_showcase` 120 帧动画 0 验证错误，resize/最小化/全屏脚本 9 次尺寸变化、0 验证错误；M3-02/M3-03 的蒙皮/变形场景与 M3-04 的稳定性脚本均 0 验证错误；M3-05 的 `--mip-probe`（Debug 验证层）与 `out/m3-05-stability.sh` 八场景 0 验证错误、无 `GPU mip generation failed`、每次换入的等待销毁组恒为 0；M3-06 的 `out/m3-06-stability.sh` 九套件（KTX2 异步/同步/`--no-ktx2`/`--no-gpu-mip`、7 次替换、突发、6 次 KTX2 换入、坏资产首场景与运行期、不支持格式）0 验证错误、等待销毁组恒为 0，坏资产/不支持格式按预期退出码 1；M3-07 的 `out/m3-07-stability.sh` 八套件（Draco 异步/同步/未压缩查看、10 次替换覆盖 5 个坏夹具与缺文件、突发、6 次 Draco/raw 换入、坏资产首场景、`--no-draco` 拒绝）0 验证错误、等待销毁组恒为 0，坏位流/越界 bufferView/缺属性/非三角形/morph 均在运行期保留旧场景，首场景失败与 `--no-draco` 按预期退出码 1；M3-08 的 `out/m3-08-stability.sh`（7 个后处理组合 + 7 次换入）、M3-09 的 `out/m3-09-stability.sh`（16 用例 + 11 次换入）、M3-10 的长稳后台 `--lod-debug`/三次换入臂与 M3-11 的 `--gpu-debug` 四模式（`aabb`/`frustum`/`normals`/`material`，640×360 / 20 帧）均 0 验证错误、等待销毁组恒为 0；resize/最大化/最小化/全屏/`WM_CLOSE` 脚本退出码 0、0 验证错误 |
| 性能基线（1280×720、隐藏、`--novsync`） | Debug 约 1.23–1.29 ms/帧，Release 约 1.21–1.31 ms/帧（2 帧在飞后 CPU 等待减少，仍受 GPU 时钟影响）；阴影 9 次额外 draw，关闭阴影差异在噪声内；导入约 40–55 ms（Debug）/6–13 ms（Release） |
| M2-07 性能（1280×720、隐藏、3000 帧、`--novsync`、Release） | 每秒 FPS 采样均值（4–5 个样本）：`pbr_showcase` 590.3 FPS（540.6–632.5）、`lights_showcase` 653.3 FPS（577.7–680.3）、纯透明 `--no-oit` 669.9 FPS（658.7–684.0），与 M2-06 的 607–637/625–679 同量级；跨会话绝对值漂移明显，仅同会话内可比 |
| M2-08 性能（1280×720、隐藏、3000 帧、`--novsync`、Release） | 每秒 1 个采样、共 4 个样本：`pbr_showcase` 580.7/639.0/637.4/665.2（均值 630.6 FPS），`material_extensions_showcase` 629.9/658.3/611.3/627.8（均值 631.8 FPS），与 M2-07 同量级；材质 UBO 每批次增加 160 B，未见可测回退 |
| M2-09 MSAA 性能（隐藏、`--novsync`、Release） | 每配置 3000 帧、同会话内比较：720p 1×/2×/4×/8× = 658.2/651.2/677.2/664.4 FPS；1080p = 339.9/346.4/343.6/333.5 FPS；1440p 两轮 1×/4×/8× = 211–221/203–221/202–203 FPS，差异均在会话漂移内。填充受限的 4K：1× 107.7、4× 87.3、8× 88.3 FPS，4× 约 −19%，符合「片元着色次数不变、带宽与 resolve 增加」的预期。显存 4× 约 116 B/px，两帧在飞 1080p 约 458.8 MiB（较 1× +363.9）、1440p 约 815.6、4K 约 1835.2；8× 4K 约 3353.9 MiB |
| M3-01 动画性能（1080p、4×、隐藏、`--novsync`、Release） | `animation_showcase.glb`（draws 8 / shadow 6 / batches 6 / instances 7）3×600 帧：`--no-animation` / `--animation-paused` / 播放的 CPU 中位数 0.74–1.69 / 0.95–1.01 / 0.81–0.96 ms，GPU 提交跨度中位数 0.25–1.16 / 0.88–0.97 / 0.98–1.17 ms，墙钟 2.02–2.23 / 2.14–2.46 / 2.11–2.28 ms（449–496 / 406–468 / 439–474 FPS），差异在会话噪声内。同会话 benchmark 场景 3×600 帧 GPU 中位数 0.92–1.04 ms、墙钟 2.08–2.12 ms，4.0 ms 预算仍有效 |
| 性能基线（1920×1080、隐藏、1800 帧、`--novsync`、Release） | M2-03 会话：开启 IBL 约 2.10–2.19 ms/帧，`--no-ibl` 约 2.10–2.15 ms/帧；M2-04 会话：绘制天空 2.51–2.64 ms/帧，临时跳过天空 2.71–2.73 ms/帧。两次会话内差异均在噪声内，跨会话绝对值漂移约 20%（GPU 时钟），只可同会话比较；vsync 下稳定 60 FPS |

已知警告：D3D12 调试层会报告 `CLEARRENDERTARGETVIEW`/`CLEARDEPTHSTENCILVIEW` 的 clear 值与资源创建默认值不一致，这是执行警告而非验证错误，当前不影响正确性，暂登记为已知项（M2-08 及之前每 2 帧会话为 2 条 color + 4 条 depth-stencil：HDR 颜色目标与主/阴影深度目标各一次；M2-09 默认 4× 后清屏目标集合改变，条数未单独统计，警告类别不变）。新增全屏 pass 若覆盖全部纹素，使用 `LOADOP_DONT_CARE` 即可避开该警告并保留快速 clear 路径。

M1 的 CPU mip 链已消除 checker/showcase 的掠射面摩尔纹；M3-05 起默认由计算着色器生成（`--no-gpu-mip` 保留 CPU 链作为对照与退路）；M3-06 起 KTX2 的完整 BC7 链由容器直传、不经过该链，缺级与 `--no-ktx2` 仍回到它。渲染循环为 2 帧在飞：每帧提交时获取 fence，复用槽位前等待该 fence；resize 旧目标按存活 fence 计数延迟释放，避免 `SDL_WaitForGPUIdle` 卡顿。性能数字受 GPU 时钟与呈现节流影响明显，测量时统一使用隐藏窗口 + `--novsync` + 固定帧数。M2-10 的 `--benchmark` 会在预热后输出单行摘要；GPU 数是提交→fence 的串行化跨度（SDL 3.4.14 无 timestamp API），跨运行取中位数、只做同会话比较。参考硬件与 1080p 4× 的 4.0 ms 预算已冻结在清单 M2-10 快照。M3-10 的规模预算另立一张表（主档 1080p 4× 中位 GPU ≤16.7 ms、最差位姿与墙钟 ≤33.3 ms、常驻 ≤1.5 GiB、首次就绪 ≤3.0 s；低配档 720p 2× 中位 ≤33.3 ms），实测与 70 键回退基线见 `out/m3-10-baseline.txt` 与架构 §10.11；该基线只承诺同机同驱动同二进制，默认模式要求同会话重测比对，跨会话绝对值仍会漂移约 20 %。

## 8. 常见问题与预防

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| `mr.exe` 依赖 `SDL3.dll` 或退出码 `0xC0000135` | 构建缓存指向全局 `x64-windows` 动态包 | 清理构建目录；确认 `VCPKG_INSTALLED_DIR` 与 `SDL3_DIR` 指向项目内静态包 |
| `LNK2038` / `RuntimeLibrary` 不匹配 | `/MT` 工程链接了 `/MD` 的 vcpkg 包 | 统一 `x64-windows-static`；清理旧构建目录 |
| 找不到 `cl.exe`/`ninja` | 未进入 VS 开发终端 | 使用 Developer PowerShell/Command Prompt |
| 找不到 `slangc` | host 依赖未安装或路径写死 | 完成 manifest 安装；在 `out/vcpkg_installed/*/tools/shader-slang/` 查找 |
| Release 报 `can't deduce language for input file ''` | 空的生成器表达式被当作输入文件 | 用配置期条件追加 `-g`，不要产生空参数 |
| 着色器改了但运行仍旧 | 运行时副本未更新 | 保持 always-run 的 `mr_runtime_assets` 复制目标，并依赖 `mr_shaders` |
| 配置期报 `dxil.dll was not exposed by directx-dxc's Microsoft::DXIL target` | host 包装在 `x64-windows` 而非目标 triplet；或 vcpkg 的 config 拼错了 `IMPORTED_LOCATION_RELEASE` | 确认 `find_package` 的 `HINTS` 指向 `out/vcpkg_installed/x64-windows/share/directx-dxc`；本项目先读 `IMPORTED_LOCATION_DEBUG` 再回退 RELEASE（同一文件），不要改成只读 RELEASE |
| 构建报 `Validating 38 DXIL container(s)` 后失败、或 `DXIL selftest` 未通过 | 某个容器真过不了运行期同一校验器；或 `dxil.dll` 版本与 `slangc` 的 DXIL 版本不匹配（实测 DXC 1.8 校验器对 Slang 1.9 产物报 `0x80aa0009`） | 单独跑 `mr_dxil_validate --dxil <path> --selftest <files>` 定位是哪个文件；升级 baseline 时一并核对 DXC 版本；校验工具把每次调用包在 SEH 里，崩溃也算失败 |
| 用脚本按目录数 DXIL 得到 80 而构建说 38 | `--clean-first` 不删退役产物，构建目录里留着 4 个 `ibl_env.*` | 以 `build.ninja` 中 `build shaders\dxil-validated.stamp` 行的输入表为准（`out/m0-close-verify.sh` 就是这么取清单的），不要 glob 目录计数 |
| 传给校验器的路径全部 `cannot open file`，但文件确实存在 | 在 Windows 上用 Python `print()` 写路径清单会输出 CRLF，每行尾部带 `\r` | 写文件时显式 `newline="\n"`；用 `cat -A` 一眼能看出 `^M` |
| `LINK : fatal error LNK1104: cannot open file 'bin\mr.exe'` | 上一次被杀死的后台 `mr.exe` 仍在运行并锁住二进制（Git Bash 的 `ps` 看不到它） | 构建前用 `powershell (Get-Process mr -ErrorAction SilentlyContinue).Count` 检查并关闭；`out/m0-close-verify.sh` 已把这一步做成拒绝启动的预检 |
| DXIL 编译成功但 D3D12 加载失败 | 未签名且无开发者模式（本机 DXC 1.9/2026 都写不出 `SIGN` part，见 §5.3），或 shader model 不受支持 | 诊断时开启开发者模式；M4-04 重估后**工具链仍无 DXIL 签名路径**（`out/m4-04-dxil-census.py` 普查包内 37 个容器 0 个带 `SIGN`），发布包已把默认路径定为 Vulkan/SPIR-V，不能把开发者模式当发布方案；对照 `Device::createShader` 打印的路径/stage/entry 与 SDL 错误 |
| 管线创建 `E_INVALIDARG`（如 overlay 线框） | 顶点输入语义与 SDL_GPU 的 D3D12 布局不匹配 | Slang `VSInput` 使用 `TEXCOORDn` 语义并对应 SDL location；不要用 POSITION/COLOR 等自定义语义 |
| 打开 MSAA 后管线创建或渲染通道绑定失败 | 管线的 `multisample_state.sample_count` 与颜色/深度附件的采样数不一致 | 每个顶点变体的 scene 4 条 + OIT 2 条、shadow 变体、sky、overlay line 都跟随 `sampleCount_`（M3-03 后变体数按场景惰性创建，1/2/4 个变体都会各自建一遍 scene 管线）；shadow/tonemap/shadow-map debug 固定 1×；附件由 `ensureTargets` 按同一配置创建 |
| `--msaa 4`/`8` 启动日志显示回退到更低档 | 当前 GPU/格式不支持该采样数（如某些虚拟化或旧驱动对 `RGBA16F`/`D32_FLOAT` 的 MSAA 限制） | 启动期已用 `SDL_GPUTextureSupportsSampleCount` 逐级 8→4→2→1 回退并 warning；确认目标格式，必要时显式 `--msaa 2`；本机 GTX 1650 全档支持，未触发回退 |
| 给多采样纹理创建 sampler 或 resolve 深度时报错 | SDL_GPU/D3D12 限制：多采样纹理不能带 `SAMPLER`/`STORAGE`、必须 1 mip，深度附件不支持 resolve | 多采样纹理只做颜色/深度附件；后处理只采样 1× resolve 目标；OIT 的深度测试直接绑定多采样深度，不尝试读 1× 深度 |
| `--msaa 1` 的输出与旧基线有差异 | 1× 路径仍写入了额外目标、用了错误的 sample count，或把多采样 target 当成了默认路径 | 1× 时 `msaaEnabled()` 为 false，不创建 `msaa*` 目标，颜色/累加目标走 `STOREOP_STORE`；用 M2-08 六份基线做逐字节判据 |
| 管线创建触发 `instance_step_rate must be 0` 断言 | SDL 3.4.14 强制该字段为 0（任何后端都不读取，实例步进恒为 1） | 只设 `input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE`，`instance_step_rate` 保持 0 |
| 合批后画面位置正确但矩阵像是转置 | `-matrix-layout-column-major` 下每个 `float4` 属性是一**列**，而 Slang `float4x4(...)` 按**行**取参 | 用 `transpose(float4x4(c0,c1,c2,c3))` 还原（`columnsToMatrix`），并以逐像素对比为判据 |
| 蒙皮网格全部塌到原点/静止不动 | 调色板未绑定、storage buffer 缺少 `GRAPHICS_STORAGE_READ`，或 `skinOffset` 指向错误区间 | 确认 `scene_skin`/`shadow_skin` 管线创建时 `num_storage_buffers = 1`，绘制前 `SDL_BindGPUVertexStorageBuffers` 传入原始 `SDL_GPUBuffer*`（不是 binding 结构，否则 MSVC 报 C2664）；核对实例流 `skinOffset` 与逐节点连续调色板区间一致 |
| 蒙皮顶点有变换但法线/阴影错误 | 顶点布局里 JOINTS/WEIGHTS 与实例 location 冲突，或法线矩阵仍用了节点变换 | 蒙皮管线槽 0 为 `TEXCOORD0..6`、实例槽只读 `TEXCOORD7`；蒙皮顶点按混合矩阵 3×3 变换法线/切线后归一化，不读取实例 model/normalMatrix |
| 变形网格整体塌到原点、或权重改了却没反应 | `morphState`/`morphDeltas` 绑定序号错乱——storage 是**按变体紧凑编号**的，不是全局槽号；或实例流的 `morphBlock.y`（`morphOffset`）仍为哨兵 `0xffffffff` | 核对 `bindVariantStorage`：morph = deltas+state 绑到 0/1，skin = 调色板绑到 0，skin+morph = 调色板/增量/状态绑到 0/1/2，且管线 `num_storage_buffers` 与之一致；`0xffffffff` 是「该几何无 morph 块」的设计哨兵，不是 bug |
| 位置形变正确但形变后光照/法线贴图不对 | 资产只给 POSITION 增量（`MorphLayout::Position`），按 glTF 规范法线/切线保持基值，着色器不会自己推导 | 需要法线随形变时导出 NORMAL/TANGENT 增量（`PositionNormal`/`PositionNormalTangent`）；stride 由头部 `layout<<16` 恢复，改布局不会改变缓冲语义 |
| morph 权重动画切片错位 | 通道写入的是 `AnimationPose::weights[range.offset + index]`，而 `weightTotal = Σ declaredTargets`（含被丢弃目标的槽位） | 被丢弃目标保留权重槽、增量为 0，因此切片索引与 glTF `weights` 数组一一对应；改导入器时保持这一保留语义，否则后续 mesh 的槽位会整体前移 |
| morph 变体管线创建失败或属性被忽略 | morph 只在实例槽追加一个 `TEXCOORD13`（UINT2）并要求 `SV_VertexID`；把 vertexId 当普通属性声明、或给 skin+morph 重复声明 `TEXCOORD7` 都会冲突 | 四个变体共用同一份 `VSInput` 条件编译，按 §5.5 的属性计数对照（静态 13、morph 14、skin 8、skin+morph 8）检查 `num_vertex_attributes` |
| 明明是同 mesh+材质却完全没合批 | 加载器对每个节点重复解码几何，`firstIndex` 各不相同 | 确认 `(mesh, primitive, 是否镜像)` 几何缓存生效，看 `Shared geometry: N ranges back M draws` 日志 |
| Vulkan 启动失败或黑屏（SPIR-V） | Slang 分离纹理/采样器，SDL Vulkan 需 combined image sampler | M0/M1 只做编译校验；运行时适配留到 M4 |
| shader 编译成功但画面错误 | 绑定 space/location/矩阵/深度约定不一致 | 按 §5.5 与约定测试逐项排查 |
| 纹理上下颠倒 | 对 SDL_GPU 做了多余的 V 翻转 | SDL_GPU UV 左上原点；加载路径保持不翻转 |
| 颜色发灰/过曝 | 双重 sRGB 或缺少输出编码 | 确认纹理 sRGB 标记与交换链格式，只编码一次 |
| 模型正面看不见/法线黑 | 绕序或法线矩阵错误 | 使用 `SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE` + 背面剔除；检查逆转置法线矩阵 |
| `SDL_Quit` 时 `free` 崩溃 | `SDL_GetBasePath` 返回值被误释放 | 不要 `SDL_free`；只复制字符串 |
| 设备创建失败 | 驱动/远程桌面/缺少 D3D12 组件 | 更新驱动；安装 Graphics Tools；日志包含 SDL 错误与建议 |
| 多 primitive 模型只有第一块几何正确/其余错位 | 合并顶点缓冲时索引未加 `baseVertex` | 确认每个 primitive 的索引已加上自身顶点基址；`mr_gltf` 会校验各 primitive 的索引范围 |
| 透明物体整片消失/覆盖度恒为 0 | `R16G16_FLOAT` 的 **G 通道**承载 `ln(1-α)` 累加，若目标退回单通道（`R16_FLOAT`）或被写掩码屏蔽，`sums.y` 恒 0 → `coverage` 归零，而着色器不会报任何错 | 权重目标必须是两通道；改动目标格式/写掩码后先看透明物体是否还在，再跑 `mr_render` 的等色多层性质（它能在 CPU 侧先抓住这类错误） |
| 多层玻璃整体偏淡，层数看不出差别 | 覆盖度写成权重平均 `Σαw/Σw` 等于「层数的加权平均 α」，两层就只有单层浓度；单层性质照样成立，单测抓不到 | 覆盖度走 `1 - exp(Σln(1-α))`，并断言「等色多层 == 排序混合」；改前实测与排序路径通道和最大差 162，改后同一夹具的 OIT vs `--no-oit` 通道和最大差 85 |
| 打开 OIT 后透明物体该出现却不出现，但画面没坏 | 该帧累加目标缺失（resize 竞态）时 tonemap 走 `oitEnabled=0` + 1×1 占位贴图的回退分支 | 查 `Render targets recreated` 日志与占位贴图是否无条件创建；回退是设计行为，不要改成崩溃 |
| 透明物体互相穿插或遮挡顺序错误 | 旧版本只有物体级排序；默认路径已改为逐像素加权混合 OIT（架构 §5.11） | 确认没有误带 `--no-oit`（看启动日志 `Transparency:` 一行）；仍存在的偏差属于异色多层的已知近似，登记在 M2-06 快照遗留 |
| 自相交网格在物体级排序下花屏 | 同一 mesh 自己穿过自己根本没有物体序可用 | 走 OIT 路径；`transparency_showcase.glb` 把两个球壳融进一个 primitive 专测这一情形 |
| 纯透明场景在 `--no-oit` 下只剩天空 | 旧顺序「不透明 → 天空 → 透明」在天空之后需要手动恢复帧常量与顶点/索引绑定，漏项时透明批次整片消失 | M2-07 起天空是主 HDR 通道第一笔，随后 `bindSceneResources` 统一绑定；透明路径不再依赖中间状态恢复 |
| 场景有 `KHR_lights_punctual` 但整体很暗、没有阴影 | 资产没有 directional，按设计关键光强度为 0、阴影通道跳过，只剩环境光/IBL 与 punctual 灯 | 加一盏 directional，或 `--no-gltf-lights` 退回内置太阳；用 `--light-scale` 核对导出器单位 |
| `KHR_texture_transform` 后贴图方向反了或 offset 出现在旋转之前 | 矩阵构造把 `R·diag(scale)` 写成了 `diag(scale)·R`，或 `uvTransformA/B` 的槽位/分量顺序与 Slang 不一致 | CPU 用 `m00=cos·sx, m01=−sin·sy, m10=sin·sx, m11=cos·sy`，offset 最后相加；每槽 32 B 用两个 float4，不要用 `float2x2`；用 `mr_render` 的参考 apply 与等价资产核对 |
| MASK 主通道镂空正确，但投射的阴影是完整矩形 | shadow 片元的 alphaMask 丢弃仍用未变换的 baseColor UV | `shadow.slang` 必须复用 `uvTransformA[0]/uvTransformB[0]`；用 `--shadow-map-debug` 看镂空轮廓 |
| UV 变换后法线贴图光照方向不对 | 顶点切线基没有按 UV 矩阵的线性部分逆变换，或 det 退化时仍强行归一化 | 按 `T'=(m11·T−m10·B)/det`、`B'=(−m01·T+m00·B)/det` 再正交化；det <1e-8 回退原帧并警告；无切线网格用变换后 UV 的导数 TBN |
| Slang 编译内部错误 `Unhandled local inst in spirv-emit: castToVoid` / `unexpected IR opcode` | 用 `(void)uniforms;` 这类空转换来「消除未使用警告」 | 不需要的 uniform 缓冲直接不要声明，并把 C++ 侧 `num_uniform_buffers` 设为 0（如 `brdf_lut`） |
| IBL/全屏离屏 pass 大量 `CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE` | 清屏值与 SDL 为该贴图记录的资源创建默认值不一致，退到慢速 clear | 覆盖全部纹素的全屏 pass 用 `LOADOP_DONT_CARE`；需要 clear 时让 `clear_color` 与资源默认值一致 |
| 模型贴图发紫/全黑/缺失 | 外部图片未找到或通道解码失败 | 检查 glTF URI 相对模型目录且未逃逸；看警告日志中的 image 索引与路径 |
| 模型发灰或过暗 | 颜色贴图误标为线性，或数据贴图误标 sRGB | 只对 baseColor/emissive 使用 sRGB；normal/MR/AO 保持线性；避免手动 gamma |
| 截图扩展名写 `.png` 但文件打不开 | 截图始终写 BMP，扩展名不参与格式选择 | 使用 `.bmp`，或用图像工具转换 |
| 非 ASCII 路径加载失败 | 标准流路径编码或资产复制缺失 | 已改用 SDL IO + tinygltf 文件回调；确认 `assets/` 已复制到 exe 旁，或用 `--model`/`--asset-root` 指定 UTF-8 路径 |
| 改了公共头文件后只有一个配置的行为异常（如 M3-03 期间 Debug 单测失败、Release 全过） | Debug 树里 ninja 的 `.ninja_deps` 被截断，部分 TU 丢掉了头文件依赖，`gltf.h` 变更后旧 `.obj` 仍被链接，跨 TU 的结构体布局不一致（表现为大小/字段全对但函数读到错位数据并返回失败） | 用 `ls -l --time-style=full-iso` 对比 `src/**/*.h` 与 `out/build/x64-*/CMakeFiles/*/*.obj` 时间戳定位；删除该树的 `.ninja_deps` 强制一次全量重建（`rm out/build/x64-debug/.ninja_deps && out\build-debug.bat`），不要只 `touch` 源文件 |
| `mr_math` 断言漂移（报 `sizeof(SceneFramePS) == 80`，头文件实际 176/192） | 同一组期望值在 `src/render/shader_types.h` 与 `tests/test_math.cpp` 各写一份，M2-01 加阴影字段时只同步了头文件 | 布局断言只保留在结构定义处的头文件里（编译期，任何包含它的 TU 都会校验），测试不再用运行期数值复述；实测把断言改回旧值会让 `mr_core` 与 `mr_tests` 同时 `FAILED`（构建退出码 2），不依赖测试是否被执行 |
| 测试「全部通过」但跑的是旧二进制 | 上一次 `cmake --build` 失败或中途中断（如 `ninja: build stopped`），测试目标没有重新编译/链接，而 `ctest` 单独执行仍用残留产物 | `out/test-*.bat` 改为先构建再 ctest，构建失败直接以非零码退出、不跑测试 |
| 构建失败却拿到退出码 0 | `cmake --build ... \| grep/tail` 之后 shell 只看到过滤命令的退出码 | 构建输出重定向到日志（`> out/xxx.log 2>&1`）后读 `$?`/`errorlevel`，再用 grep 查日志内容 |
| `--benchmark` 的 GPU 数字与 FPS 对不上 | GPU 是每帧提交后等待该帧 fence 的串行化跨度，含驱动/队列开销，不是流水线稳态执行时间；墙钟还包含等待 2 帧在飞槽位 | 用墙钟/中位数判断预算，GPU 跨度只看相对趋势；需要逐 pass 数据用 PIX/NSight |
| 同一配置两次 benchmark 差 10% 以上 | 隐藏窗口呈现节流、GPU 时钟漂移（本机跨会话约 20%）、后台负载 | 固定隐藏 + `--novsync` + 固定帧数；每配置重复 3 次取中位数；只做同会话/同硬件比较 |
| `--benchmark-poses 8` 后取景不是 `--camera-*` 指定角度 | 多位姿模式每位姿由 `benchmarkPoses()` 重新取景并复位相机，`--camera-*` 被 warning 忽略 | 预期行为；要固定机位就用 `--benchmark-poses 1` 加 `--camera-*`，多机位覆盖交给位数遍历 |
| `--heartbeat` 打印的帧号超过 `--frames`，或长稳帧数与目标不符 | 心跳计**所有已呈现帧**（含加载期天空帧），`--frames`/`--benchmark` 只计场景就绪帧；`out/m3-10-soak.sh` 的帧数由 4,000 帧标定 × `SOAK_SECONDS` 折算 | 两套计数不可直接换算；长稳看最后一个心跳的时间戳（≥600 s）与心跳次数（≥20），不要用 `--frames` 反推墙钟 |
| `out/m3-10-baseline.txt` 跨会话大批键超出 ±10 % | 基线只承诺同机同驱动同二进制；GPU 时钟跨会话漂移约 20 %，性能键自然越界 | 默认模式要求同会话重测（脚本自己先跑冻结再比对）；换驱动/换 exe/换会话后用 `--freeze` 重建基线，并保留旧文件备查 |
| 规模场景 `--lod-debug` 画出的框比链数少 | overlay 上限 512 框，`scale_block` 的 542 条链会被静默截断（M3-09 遗留限制，未 warning） | 预期行为；调试时用低配档（144 链）或 `--lod-max-level` 缩小规模，不要据此判断链是否被选级 |
| `--debug-view` 与 `--shadow-map-debug`/`--shadow-debug` 同开时只有一种生效 | 启动期一次裁决：`--shadow-map-debug` 优先并清空 debug view（warning）；`--shadow-debug` 与 `normals`/`material` 冲突时 debug view 优先（warning） | 预期行为，没有运行期热切换；要同时看两种结果就分两次启动 |
| `--debug-view aabb` 的框数与 `--lod-debug` 对不上 | 两者语义不同：AABB 画当前绘制列表里**选中级别**的可见图元（被视锥剔除或 LOD 丢弃的不画），`--lod-debug` 画每条链选中级别的世界盒 | 用 AABB 核对实际绘制，用 `--lod-debug` 核对选级；`scale_block` 街面分别为 1,368 框与 542 链 |
| `--debug-view frustum` 画的不是当前相机视锥，orbit 后也不动 | 视锥在首场景首次就绪与每次换入时冻结自动取景相机，之后 resize/orbit/fly 都不重冻 | 冻结是有意的「可从外部观察」语义；用 `--camera-*` 站到视锥外观察，或换入场景触发重冻 |
| `--debug-view normals/material` 没有 Bloom/FXAA、透明不走 OIT、账本明显变小 | 这两个视图按设计在初始化时关闭 OIT/Bloom/FXAA，tonemap 跳过曝光/OIT resolve/ACES——目标与 pass 根本不创建（24 → 12 draws、总账 251.10 → 133.91 MiB） | 预期行为；日志会标注「由 --debug-view 绕过」，不要拿它的耗时/账本与默认画面比较 |
| 重编译着色器后个别冻结基线出现 1 像素 ±1 LSB | Slang/D3D12 驱动对重编译产物的 FMA/舍入收缩可能不同；M3-11 的 `1080p-street` 在 (1484,826) 绿通道 +1，禁用调试分支仍复现 | 逐像素核对其余基线；把旧基线另存（如 `1080p-street.m3-10.bmp`）后按当前二进制重冻，并在架构/清单登记漂移；不要改采样或加容差来「修」单像素 |
| `--benchmark` 没有输出摘要，或日志提示被忽略 | 同时传了 `--screenshot`（基准被禁用），或帧数不足、全部帧被最小化跳过 | 基准与截图分开运行；用 `--frames ≥ 120`（默认 600）并保持窗口非最小化 |
| 4K 8× 启动出现 MSAA 目标显存 warning | 目标估算 ≥1 GiB（4K 4× 约 1.8 GiB、8× 约 3.35 GiB，两帧在飞） | 4 GiB 卡上改用 `--msaa 2`/`1`；warning 只提示，不会自动降级采样数 |
| `--animation NAME` 退出码 1，日志列出可用 clip | 名称拼写/大小写不匹配，且不是有效数字索引；空名称的 clip 导入为 `animation[N]` | 用日志中的名称或索引；`--no-animation` 与 `--animation` 互斥 |
| `--screenshot` 截到默认姿态，而不是运行到一半的姿态 | 截图路径强制在初始时间暂停，保证重复运行像素一致 | 用 `--animation-time S` 指定姿态；F12 运行期截图才取当前时间 |
| 动画警告 “targets a matrix node” | matrix 节点不允许 TRS 动画（TRS 与 `matrix` 互斥，无法只改一部分） | 预期行为；matrix 节点的子节点仍随其他通道正常合成；`weights` 路径不受这条限制，因为它不触碰节点变换 |
| 动画警告 “animates morph weights on node N which has no morph targets” | `path = "weights"` 的通道指向一个没有 morph 切片的节点（`nodeMorphWeights` 无效） | 检查该节点是否真的挂了带 `targets` 的 mesh；`KHR_animation_pointer` 仍不在范围内，指针通道会被直接跳过 |
| 动画 t=0 与 `--no-animation` 不一致 | clip 的 t=0 关键帧不一定是节点默认 TRS，或动画包围盒扩大了取景/阴影拟合 | 仅 `animation_showcase.glb` 承诺逐字节一致；检查该 clip 的首键与静态默认姿态、以及包围盒日志中的 framed bounds |
| STEP 轨道在关键帧附近看起来“跳变” | STEP 取区间左键，值保持到下一个关键帧，这是 glTF 规范语义 | 需要连续运动时改用 LINEAR/CUBICSPLINE；不要按视觉平滑度改采样代码 |
| `--no-skinning` 下柱子仍然弯曲（或蒙皮后仍是直柱） | 该开关只切换管线/调色板路径，关节动画照常播放，非蒙皮的标记节点两种路径都跟随关节 | 判据是网格形状：`--no-skinning` 用节点变换画绑定姿态；对照 `skinning_showcase.glb` 的两根柱与末端标记 |
| 蒙皮图元位置对但包围盒/剔除异常 | 蒙皮用逐关节影响 AABB 经调色板变换后的并集，不是节点变换包围盒；网格节点自身 TRS 按规范被忽略 | 看初始化日志的 framed bounds；展示资产的取景由 7.2×7.2 m 静态地面支配（`[-3.60 0.00 -3.60]..[3.60 3.04 3.60]`），若只剩蒙皮柱则会抖动 |
| 加载报 skinning warning 后模型静止 | 越界 skin、场景外关节、JOINTS/WEIGHTS 数量不匹配或 accessor 解码失败时按设计回退为静态网格 | 属于回退而非崩溃；检查关节是否都在选中场景内、`inverseBindMatrices` 是否为 MAT4/FLOAT 且计数等于 joint 数（缺失时按单位矩阵处理） |
| `--load-during` 报 `Expected FRAME=MODEL` 或被忽略 | 分隔符写成 `:`；或与 `--screenshot` 同时传；或带了 `--no-async-load` | 用 `--load-during 2=assets/models/x.glb`；截图与运行期替换互斥，改用 `--frames`/`--benchmark` 观察 |
| 调小 `--load-budget` 后加载帧仍然几十毫秒（`--no-gpu-mip` 或 M3-04 及之前） | 帧成本来自 CPU mip 过滤而不是 GPU 提交，字节预算表达不了过滤（`Upload frame N: 0.00 MiB in 25 ms` 就是这个形态） | 默认 GPU mip 路径已消除过滤帧；走 CPU 退路时同时收紧 `--load-slice`（默认 4 ms），两者正交，缺一不可 |
| GPU mip 只生成了前几级，1×N 之后的小级别是黑的/未定义 | 误用 `SDL_BlitGPUTexture`：SDL 3.4.14 用 `width >> mip_level` 算默认 scissor，某一维为 1 后移位得 0 → 空 scissor，而 blit 只设 viewport，于是静默不写 | 用 `mip_copy` 的自定义拷贝 pass，显式 `SDL_SetGPUViewport` + `SDL_SetGPUScissor(0,0,dw,dh)`；判据是 `--mip-probe` 的非 2 幂与 1024×1 用例 |
| GPU mip 与 CPU 链在线性贴图上差 1 LSB 且逐级放大 | D3D12 的 UNORM store 对 0.5 平局取偶，CPU `floor(v*255+0.5)` 取上；scratch 为 8 位时差异进入下一级 | 线性目标在 compute 里先量化为 `floor(v*255+0.5)/255` 再写 scratch；sRGB 目标交给 RTV 编码、不量化 |
| compute 不能直接写 sRGB mip | D3D12 的 sRGB 格式没有 `UAV_TYPED_STORE`，`RWTexture2D` 绑 sRGB 会失败 | compute 只写 scratch（sRGB 视图用 `RGBA16F` 保精度），再由 `mip_copy` 以 RTV 写回并完成 sRGB 编码 |
| 多次运行期替换后显存持续增长 / `GPU mip generation failed` | scratch 在提交生成命令缓冲后被提前释放，或整链作业跨帧拆分导致 fence 覆盖不全 | scratch 由 `PendingUpload.retained` 持到同一 fence 过期；每个视图一条命令缓冲、一个 fence；用 `out/m3-05-stability.sh` 的 scratch churn 套件看换入后是否有泄漏或生成失败 |
| 异步路径报的「GPU upload」字节比 `--no-async-load` 多一整份几何 | 在 buffer **创建**时按尺寸计了一次、逐块**拷贝**时又按字节计一次；只有提交侧计数才与设备占用一致，也才能与同步路径对齐 | 计数只放在拷贝处（M3-04 已修复）；回归判据是八个资产两条路径报数完全相同、多次替换不漂移 |
| 带预算切片时单帧提交量突破 `--load-budget` | 比预算还大的一整级（2048² 的 level 0 = 16 MiB）被塞进当帧已提交过别的东西的帧里 | 这类大块只在 `frameDidWork` 为假的帧准入，宁可让它等一个空帧；最重帧回到 16.00 MiB |
| 运行期替换后 `GPU upload` 不回落 / 显存持续增长 | `uploadedBytes_` 与 `sceneBytes_` 的换入换出记账不闭合，或退队的纹理仍被在飞帧引用 | 先看 `Scene swap`/`Upload window` 日志，再用 Debug `--gpu-debug` 跑 `out/m3-04-stability.sh`；「等待中的销毁组」应恒为 0 |
| 取消一个正在解码的加载后画面仍卡了一下 | 解码不可中断，取消只是丢弃结果 | 预期语义，延迟上界 = 该任务剩余解码时间；要完全避免卡顿用 `--no-async-load` 之外的旧同步路径不可行，应减少单次解码体量。Draco 解码（M3-07）同样在 worker 内一次完成、不可中断 |
| 首次加载 KTX2 比同像素 PNG 慢几十毫秒 | libktx/BasisU 的进程级初始化（Release 25–37 ms、Debug 107–131 ms），不是每张图的转码成本 | 预期行为，转码在 worker 内；同进程第二次降到 0.91 ms。生产资产可预转码或把首屏 KTX2 放在加载页 |
| KTX2 纹理整张缺失或退回核心 PNG | `KHR_texture_basisu.source` 损坏/格式不支持，导入器按设计回退 `texture.source` 并 warning | 看 `KTX2:` 与 fallback warning；若两者都不可用则整个资产报错。资产规范要求保留 PNG/JPEG 源 |
| `--no-ktx2` 下报 “native BC7 KTX2 cannot be decoded” | 原生 BC7 容器没有 RGBA8 解码器；缺级原生 BC7 也无法重新过滤 | 该开关只保证可转码 BasisU 的退路；原生 BC7 资产要保留核心 PNG，或去掉 `--no-ktx2` |
| KTX2 颜色发灰/法线方向不对 | 用途由材质槽位决定而非 KTX2 的 sRGB 标记；把线性数据导成 sRGB 视图（或反之）会双重/漏编码 | baseColor/emissive 用 sRGB KTX2，normal/MR/AO 用线性 KTX2；不要靠容器标记“猜”用途 |
| KTX2 纹理只用到一半显存收益 | 同一张图同时被 sRGB 与线性槽引用时，SDL 3.4 没有 texture view API，两份视图各传一份 BC7 块 | 预期行为；8 bpp 双份仍是 RGBA8 单份的一半，`sceneBytes_` 如实计两份；规范建议避免跨用途复用同图 |
| `--no-draco` 报 `uses KHR_draco_mesh_compression but Draco is disabled by --no-draco` | 默认 `draco = true`；该开关只用于排障与错误路径验证，关闭后任何依赖压缩几何的 primitive 都会使整份加载失败 | 去掉 `--no-draco`，或改用 `draco_showcase_raw.glb` 这类未压缩孪生；这不是回退，压缩位流不会被当作几何读取 |
| Draco 解码后的索引流与源文件逐元素不同 | Draco 会重排 point/face 顺序并循环旋转三角形角点；无损编码只保证属性值逐位精确 | 用「三角形集合按角点规范化后排序」比较几何，不要比较原始索引数组；本项目夹具以此判据 + 720p 截图逐字节一致验收 |
| Draco 资产加载失败并提示 non-triangle / morph targets / missing indices / sparse | 支持子集只含带 indices 的 TRIANGLES 且无 morph targets，扩展映射中的属性不得 sparse | 由导出器去掉 morph、把条带/线框三角化、补 indices 并避免 sparse；本渲染器不提供这些组合的运行期回退 |
| Debug 下 Draco 解码要几百毫秒 | Debug 的 Draco 解码无优化（346–583 ms），Release 为 13.52 ms | 预期行为；性能与延迟只以 Release 为准，加载仍在 worker 内不阻塞出帧 |
| 开启 `--camera-zoom` 后看不到预期剔除 | 该参数在自动取景之后应用；0.45 仅剔除 0–2 个，取决于宽高比 | 用 0.3（本机基准场景 visible 46 / culled 16）；参数只对 orbit 生效，fly 模式会 warning |
| 构建极慢/依赖重装 | manifest 变更或 triplet 不一致 | 固定 triplet；使用默认二进制缓存；manifest 变更单独提交 |
| 第二次加载同一模型没有 `Asset registry: hit`，仍打 `Async decode ready` | 键含规范化绝对路径 + `sceneIndex` + 文件字节数 + mtime + ktx2/draco 位，任何一项不同就是另一条条目：编辑器存过一次盘（size/mtime 变了）、`--scene` 不同、或两次跑的 `--no-ktx2`/`--no-draco` 组合不同。大小写与相对/绝对拼写不会造成 miss——Windows 下整串会 ASCII 小写折叠并规范化成绝对路径 | 看启动行 `Asset registry: on \| capacity N, GPU budget M MiB` 确认没带 `--no-asset-registry`；比对两次 `Asset registry: insert <label>` 的标签；`--registry-capacity 1` 只保正在显示那条，`--registry-gpu-mib 0` 的预算容不下第二条，其余非 `pinned` 条目会在换入点按 LRU 淘汰光——两者都会让第二次加载变成 miss |
| `Resident GPU memory:` 与任务管理器/`Asset registry: … retained beyond` 对不上 | 前者口径仍是「当前显示场景 + 固定目标」（M3-10 的 1.5 GiB 预算门读这一行），注册表多留的缓存不计入；后者只报**除正在显示之外**保留的字节 | 两行相加才是本进程注册表 + 显示场景的设备总量；退出前的 `GPU resource ledger: 0 live \| created C, released R, peak P` 才是全生命周期真值（架构 §10.13） |
| Debug 断言自检不退出，门禁里 `assert-debug exit=124` | Debug CRT 的 `abort()` 会为「Debug Error! / abort() has been called」弹模态框；后台运行（stderr 重定向、无可交互前台）没人点它，`timeout 60` 只能等到超时 | `assertionFailed` 已在 `abort()` 前把 `_CRT_ASSERT`/`_CRT_ERROR` 的报告目标改为 stderr（架构 §5.26），无头运行稳定拿到退出码 3；门禁判据就是「非 0 且非 124 并含断言文本」 |
| 窗口门禁报 `expected 20 focus losses from 20 rounds, got N` | 脚本先对启动期的焦点抖动做基线（`focus events before the rounds: …` 那行），只对 20 轮切换计数，所以 N≠20 意味着确实有一轮没产生成对的 lost/gained——焦点切换、鼠标捕获释放或窗口激活出了问题 | 单独复跑 `powershell -NoProfile -File out/m0-27-window.ps1` 定位是第几轮；期间不要并发构建或手动切窗口，别把外部干扰算成回归 |
| `out/m3-10-regress.sh` 报 `M3-10 regress: FAIL`，但时延越界项全是「比基线更快」 | 基线是 M3-10 那次会话冻结的 `out/m3-10-baseline.txt`，判据是 ±10 % 配 1.0/2.0 ms 下限的**双边**带（脚本头部就写了跨会话 ~20 % 抖动），尾部列（每位姿 GPU max / wall、summary 的 wall_worst、matrix 的 FPS 折算）最容易整带越界。2026-10-27 收尾当天：10:44 一轮 31/31 全过，20:27 与 20:33 两轮分别越界 3 条与 6 条——五类时延项方向全为变快（p8 wall 中位 9.88 → 8.84、matrix default 的 FPS 折算 6.29 → 5.24 ms、p8 GPU max 8.40 → 7.23 ms），第六条是 20:33 那轮的 `upload window frames 7 vs 3`，而脚本自己就注明该窗口跟随解码时序、可移动一帧，那一轮首次就绪也从 109.71 ms 涨到 237.95 ms；两轮之间同一 `matrix.default` 臂的 CPU 中位自己就从 1.91 跳到 3.70 ms | 先看「budgets」八行是否全 `ok` 与计数器是否逐字段精确——回退看这两处，不看双边带；越界幅度若只有 1 ms 量级且方向有利，按跨会话抖动登记即可，**不要**为了让门禁变绿而 `--freeze` 重写 M3-10 的基线（那份记录属于 M3-10）；需要同会话 A/B 时把两臂跑在同一轮脚本里 |
| `out/m3-07-verify.sh` / `out/m3-08-verify.sh` 这类里程碑门禁的尾节报 `DIFFERS` | 这两节比的是**更早**里程碑冻结的记录：六份 720p 基线冻结于 M3-05（M3-08 之后 bloom+FXAA 默认开、M1-08 之后资产注册表默认开），`out/shader-baseline-m3-05` 的 56 份产物快照早于 M3-11 给 scene/oit/tonemap 三个片元着色器加 debug-view uniform | 按记录产生时的配置测量而不是按今天的默认值：`out/m3-07-verify.sh` 的六份基线已改为带 `--no-bloom --no-fxaa --no-asset-registry` 截图，产物节拆成「50 份仍等于 M3-05 字节 + 6 份比对 `out/m3-11-shader-md5.txt` 的重钉值」，2026-10-27 复跑退出码 0；`out/m3-08-verify.sh` 的产物节把期望改成「50 不变 + 恰好这六份变化」。两脚本都在 2026-10-27 的当前二进制上复跑退出码 0（`out/m3-07-verify-2026-10-27.log`、`out/m3-08-verify-2026-10-27.log`）。里程碑当时的数字仍留在各自快照行里不回写，当前权威门禁是 `out/m3-11-verify.sh` → `out/m0-close-verify.sh` → `out/m1-08-verify.sh` |
| 历史像素门禁的其它尾节在当前二进制上退红，而内嵌链 `out/m3-11-verify.sh` → `out/m0-close-verify.sh` → `out/m1-08-verify.sh` 全绿 | 三类成因，都不是渲染回归：**(a) 口径漂移**——冻结记录是用当时的默认值截的（见上一行）；**(b) 记录被有意取代**——`out/m3-03-regress/` 是 CPU 盒式过滤时代的产物，M3-05 的 GPU mip 本来就改了这些像素，而 `out/m3-04-regress/` 每次复跑都会被 `out/m3-04-verify.sh` 重写，不能当历史参照；**(c) 日志形状冲突**——M3-10 新增的 `Scene summary: … 0 chains, 0 levels` 让 `out/m3-09-verify.sh` 里裸 `grep "chains"` 的「孪生没有链」判据把证据读成违规 | 按类别修，不改判据强度：(a) 交给产生记录的那套开关；(b) 把被取代的记录降级成量化诊断（`out/m3-04-verify.sh` 的第三节只打印 `out/bmp_diff.py` 的差异，不再 `cmp`；`out/m3-05-verify.sh` 改在**同一份无后处理口径**下比对 `out/m3-03-regress/`，把 mip 与后处理两笔账分开）；(c) 谓词锚定到具体片段形状而不是裸词（`out/m3-09-verify.sh` 现在匹配 `chains [0-9]+ \| lod [0-9/]+ \| lod culled`，并新增一条正面判据 `Scene summary:.*0 chains, 0 levels`）。另一条硬规矩：**门禁不许写冻结记录**——`out/m3-05-verify.sh` 过去会把自己的截图 `cp` 进 `out/m3-05-baseline/`（m3-06/m3-07/m1-08 都读它），现在默认只读、确要重冻必须显式传 `--freeze`。2026-10-28 这四份脚本在当前二进制上复跑退出码全 0（`out/m3-04-verify-2026-10-28.log`、`out/m3-05-verify-2026-10-28.log`、`out/m3-06-verify-2026-10-28.log`、`out/m3-09-verify-2026-10-28.log`；m3-09 退红那一轮完整留在 `out/m3-09-verify-2026-10-27-before-fix.log` 作为证据，汇总见 `out/quality-gate-exits-2026-10-28.txt`）|

| 升级 vcpkg baseline 或端口后，第三方声明还能信吗 | `LICENSES/` 与 `docs/third-party-licenses.md` 的每一行都是从**当前安装树**派生的快照（`status`、各端口 `vcpkg.spdx.json` 的 `licenseConcluded`、`share/<端口>/copyright`、`build.ninja` 的 `bin\mr.exe` 链接行），端口一变就会与磁盘不符 | 三步：`python tools/collect_licenses.py --check` 先判是否过期（只读）；过期就 `python tools/collect_licenses.py` 重生成 `LICENSES/`（逐字复制，**不许手工编辑文本或只改文档里的数字**——两边都必须来自安装树），再 `python tools/check_licenses.py` 读它点名哪几行需要跟着改，最后 `bash out/m4-06-verify.sh` 复跑。新增端口/新增资产同理：先登记再跑门禁，否则失败模式是「门禁红」而不是「发布物带过期声明出去」 |
| `zstd` 声明成 BSD-3-Clause，可 vcpkg 的 `licenseConcluded` 写的是 `(BSD-3-Clause OR GPL-2.0-only)` | 端口的聚合表达式是「端口内所有文件」的并集，且把上游的双许可原样留在 `or` 里；它不等于我们的取支。本项目作为闭源发布物取 BSD-3-Clause 支，GPL-2.0-only 支不采用（`stb` 的 `(MIT OR CC-PDDC)`、`glm` 文本里的 Happy Bunny 附加条款同理） | 两种口径都要出现在文档里（§1 按端口列聚合、§3 按上游列取支），否则会读成有人改过许可。取支一旦写进声明就是对外承诺，改取支需要重新评审而不是改一个字 |
| `--driver vulkan` 下管线创建失败，校验层报描述符类型或 binding 不符 | SDL_gpu 的 Vulkan 后端**不反射**：布局完全由 `src/` 报上去的四个计数与阶段推导（图形 4 个 set = VS read / VS uniform / FS read / FS uniform，compute 3 个 = read / write / uniform），采样一律 `COMBINED_IMAGE_SAMPLER`，binding 在同类内从 0 紧凑递增 | 先跑不必构建的 `python out/m4-01-spv-census.py --check out/m4-01-spv-expected.txt`；改布局必须**同时**改 `src/` 的计数与 `MR_VULKAN` 分支的声明，再用 `--emit` 重生成期望表并逐行人工确认它仍是 SDL 的形状（机制见架构 §5.30） |
| `pName "VSMain" entry point not found ... (The only entry point found was "main")` | Slang 默认把 SPIR-V 的 `OpEntryPoint` 改名成 `main`，而 SDL 把 `createInfo.entrypoint` 原样填进 `VkPipelineShaderStageCreateInfo::pName` | `spv` 分支的 `-fvk-use-entrypoint-name`（`CMakeLists.txt:135-138`）；普查门禁逐模块断言入口名等于 `src/` 传入的字符串——`mip_copy.frag` 的 `FSMain` 与其余片元的 `PSMain` 拼写差异**原样保留**，不抹平 |
| `vkCreateShaderModule(): SPIR-V Capability DrawParameters was declared, but ...` 或 `StorageImageRead/WriteWithoutFormat` 同类拒绝 | 前者是 Slang 把 `SV_VertexID` 下调成 `gl_VertexIndex - gl_BaseVertex`；后者是 `mip_filter` 的 `RWTexture2D` 目标格式跟随源 level（两种格式盖不住一张声明），image 保持 `Unknown` | 由 `src/gpu/device.cpp:36-77` 手工镜像的 `SDL_GPUVulkanOptions` 打开（`vulkan_api_version = 0x401000`、`sType = 1000063000`、55 字 `VkPhysicalDeviceFeatures` 镜像的第 31/32 位）。**别去请求扩展名**：`device_extension_names` 只是筛选器（`SDL_gpu_vulkan.c:11395-11416`），名字永不进 `ppEnabledExtensionNames`，写了也打不开能力 |
| 不传 `--driver`，日志却是 `GPU driver: direct3d12`，而且没有报错 | 自定义 options 请求的特性在该驱动上不支持时，`ValidateOptInFeatures`（`:11683-11740`）会**淘汰该物理设备**，且只在 `debugMode` 下打文本；Vulkan 设备创建返回空后，本项目 `#ifdef _WIN32` 分支（`src/gpu/device.cpp:148-156`）按 M4-09 的默认顺序回退到 `direct3d12` | 这是设计好的回退路径，不是静默失败。判据永远看首行 `GPU driver:` / `Shader format:` 两行，别用「有没有报错文本」判定后端；`--gpu-debug` 会让淘汰原因以 Verbose 文本现身。**显式 `--driver vulkan` 不走这条回退**（`config.driver` 非空时两次尝试都用同一个名字，不做兜底），失败即 `Configuration stage=device_create` 退出码 1——所以「要 Vulkan 就必须显式传」，「日志与默认预期不符」只在钉后端的门禁里才是缺陷 |
| `VUID-vkCmdCopyBufferToImage-bufferRowLength-09106`（`-09107` 是同族的高度条） | KTX2/BC7 链尾部的 level 是 2 或 1 texel，显式 `pixels_per_row` 不再是块尺寸的整数倍 | 两处上传把 `pixels_per_row`/`rows_per_layer` 置 **0**（SDL 语义即「紧凑排列」，正是逐 level `memcpy` 背靠背的布局）；D3D12 本来就用 region extent 自己算 pitch（`SDL_gpu_d3d12.c:6015-6021`），置 0 不改变它已算出的数，故 DXIL 侧像素不动 |
| Vulkan 下 `--benchmark` 打印 `Benchmark produced no samples (all frames were skipped)`、`--load-during` 连 `Load queued at frame` 都不打印、`--heartbeat` 一行不打印，可退出码仍是 0 | `--hidden` 窗口在 Vulkan 拿不到交换链纹理（`src/render/renderer.cpp:7167-7171` 取消命令缓冲并标记本帧 skipped），凡以**已呈现帧**为口径的计数与状态机都不动；D3D12 的 `--hidden` 照常出帧（实测同一 12 帧命令：Vulkan 隐藏 0 行心跳 / D3D12 隐藏 7 行 / Vulkan 可见 6 行，`out/m4-01-heartbeat-probe/`） | 这两个口径要在**可见窗口**测（去掉 `--hidden`）：`out/m4-01-arms.sh` 的 `registryvis`/`benchmarkvis` 就是为此，且脚本硬断言 `^Load queued at frame 8:`、`^Async decode ready: …` 与 `^Benchmark: frames ` 必须出现——「臂跑了」由它该做的事证明，不由退出码（`^Scene swap:` 不行：每臂的初始激活就有一行，见架构 §12 第 37 条 ⑪）。截图臂不受影响，它们取离屏 LDR 目标（`renderer.cpp:7293`）。M4-09 起 Vulkan 是 Windows 的默认后端，所以这条不对称的落点变成「任何不传 `--driver` 又带 `--hidden` 的运行」——历史门禁的 94 个启动点因此一律显式钉 `--driver direct3d12`（清单 `out/m4-09-pin.txt`），默认路径自己的长稳改在可见窗口测 |
| `--mip-probe` 在 Vulkan 打印 `GPU case skipped: a level framebuffer would be zero-sized on Vulkan` | 1×N 的 level 会让 `SDL_BlitGPUTexture` 推出的默认 scissor 有一维为 0，而 Vulkan 不允许零尺寸帧缓冲；`--mip-probe` 的某些用例（1024×1）必然命中 | 建链前由 `chainIsRenderable()`（`src/render/mip.h:89-92`）判定并走显式 viewport/scissor 的拷贝 pass。这条打印是守卫在起作用、不是失败；该标志只在 `SDL_GetGPUDeviceDriver` 等于 `"vulkan"` 时置位，D3D12 臂不受这条约束 |
| 跨后端截图不逐字节相同 | 两条浮点管线与光栅化/coverage 规则本就不同；实测形状是差值**集中在几何边缘**——`street` 臂 34.83 % 的像素有差，其中 98.9 % 落在边缘上、逐通道差 >8 的那些 99.8 % 落在边缘上，同图自配对为 0（`out/m4-01-edge-diagnostic.txt`） | 判据是逐臂实测阈值 `out/m4-01-cross-backend-thresholds.txt`（34 行）+ 上面那张诊断的形状；「差多少」由 `out/bmp_diff.py` 出数。不允许靠调后处理抹平，也不允许动 `.dxil` 字节（门禁的 `.dxil` 半没有 freeze 通道） |
| 冻结的 0.1.0 包里只有 74 个着色器产物，当前构建目录却有 106 个（这一行落笔时写的是 80） | 4 个 `ibl_env.{frag,vert}.{dxil,spv}` 是无 `.slang` 源的退役遗留（架构 §12 第 34 条 ③）；M5-01/M5-02 重切 6 份、M5-03 新增 `transmission.frag` 两份、M5-04 原地重钉 `transmission.frag` 两份，而冻结包没有跟着重打 | 有意如此：历史证据留在构建目录，发布物只装登记过的产物。当前树的 `out/m4-04-verify.sh` 段 ③ 断言 76 份与构建产物逐字节相同 + 4 个孤儿不在包里，段 ⑧ 再对 `out/m5-04-shader-md5.txt` 的 80 行快照按名字取交集——那是 `out/m4-04-verify.sh` 脚本里的期望值，本轮没有重钉它；现役树是 106 份产物、累积快照是 `out/m6-03-shader-md5.txt` 的 110 行。；冻结包当时的 74 份重估见 M4-04 记录 |
| 包里为什么要带 `mr.map` | Release 的 `/MAP` 产出，崩溃信息块的离线符号化（模块名+偏移 → 函数名）靠它，没有它只剩地址 | 它不参与运行、不被程序读取；`install(FILES … OPTIONAL)` 让 Debug 安装不因此失败，门禁断言 Release 包里有它且与构建树逐字节相同 |
| 为什么没有安装器 / MSI / 卸载 / 自动更新 | 都是范围外（清单 M4-04 的范围外行）；交付形态就是「解压即用」的 zip，顶层目录带版本与平台（`mr-0.1.0-windows-x64/`） | 需要系统集成时另立里程碑；当前升级方式就是换目录（注册表、开始菜单、PATH 一概不碰，卸载=删目录） |
| 两个 zip 文件名、大小都一样，sha256 却不同 | zip 的确定性只对**同一构建**承诺：PE 头带链接时间戳，重编一次就是另一份字节 | 门禁段 ④ 比的是同一次构建的两跑；要复现某个哈希就保留那份构建产物，不要指望重编后同哈希（实测两份都是 8,989,220 B，`0e31a1c0…` 对 `345552fd…`） |
| 双击 `mr.exe` 窗口一闪而过，或快捷方式没有窗口 | 子系统是**控制台**（PE subsystem 3）而不是 GUI——门禁要抓 stdout，改子系统会动全部历史门禁的输出捕获方式 | 从终端启动，或给快捷方式保留控制台窗口；PE 身份门禁钉的就是「子系统不变」而不是钉 GUI |
| 干净机器上提示缺 `vulkan-1.dll` | Vulkan loader 由显卡驱动/Windows 提供，静态 CRT 不覆盖它；包只保证不依赖**开发环境**里的二进制（零 DLL + 11 个系统 DLL 白名单） | 目标机装显卡驱动；没有 Vulkan 时应用按默认顺序回退 `direct3d12`（首行 `GPU driver:` 可证），显式 `--driver vulkan` 则报 `Configuration stage=device_create` 退出 1 |

## 9. 版本与升级策略

- vcpkg baseline 升级必须单独评审：记录 sdl3 / glm / tinygltf / ktx / draco / shader-slang / directx-dxc 版本变化，重跑 M0 约定测试与 M1 样例回归；升级 ktx/libktx 后还要重跑 `mr_gltf` 的 KTX2 用例与 `out/m3-06-verify.sh`（转码结果可能随 BasisU 版本变化）；升级 draco 后重跑 `mr_gltf` 的 `testDraco` 与 `out/m3-07-verify.sh`（解码顺序/位流兼容性可能随版本变化）。任何端口或三元组变化都必须再跑 `bash out/m4-06-verify.sh`：第三方声明的版本、SPDX 表达式、许可文本 sha256 与链接闭包全部钉在安装树快照上（M4-06）。
- `shader-slang` 与 `directx-dxc` 都只作构建工具；CLI 或 DXIL 行为变化时更新构建集成并重新生成全部着色器。**两者的版本必须一起看**：实测用更旧的 DXC 1.8 校验器去验证 Slang 1.9 生成的 DXIL 会以 `0x80aa0009` 拒绝，即校验器版本低于编译器支持的 DXIL 版本时构建会被卡住；此时要么提升 DXC，要么降低 Slang，不能靠关闭校验绕过（关掉就等于放弃「运行期同一份代码」这条保证）。签名器一旦可得（M4-04 评估），其版本同样进入版本清单。
- 不使用系统 SDL/GLM 头文件，避免与 vcpkg 版本混用。
- CMake 最低版本与 preset 版本保持一致；修改 presets 时同步更新本文档。

## 10. 与文档其他部分的关系

- 功能与验收：见[实施清单](implementation-checklist.md)。
- 模块边界、坐标/颜色约定、风险：见[架构分析](architecture.md)。
- 依赖清单的最终事实来源：根目录 [vcpkg.json](../vcpkg.json)。

## 11. Linux 构建、运行与 CI（M4-02）

**前置**（本机实测环境：WSL2 Ubuntu 24.04，无 root）：GCC 13 的 C++23、CMake ≥ 3.31、Ninja、Python 3、pkg-config；无头渲染另需 Xvfb 与 Mesa lavapipe（ICD `/usr/share/vulkan/icd.d/lvp_icd.x86_64.json`）。依赖仍由 vcpkg 提供，baseline 与 Windows 同为 `45f9f393…`，Linux 安装闭包 13 包（Windows 14 包减 `directx-dxc`，版本逐个相同）。

**构建**：`CMakePresets.json` 的 `linux-base` 派生 `x64-linux-debug` / `x64-linux-release`，toolchain 仍取 `$env{VCPKG_ROOT}` 下的 `vcpkg.cmake`；native 构建的主机/目标三元组相同（本机 WSL 臂用 `VCPKG_HOST_TRIPLET`/`VCPKG_OVERLAY_TRIPLETS` 指 `x64-linux-mr` overlay）。Linux **不生成 DXIL**：`slangc -target dxil` 在非 Windows 上退出 0 但不写文件，所以构建图只有 38 份 `.spv`，普查口径是 `manifest=38 dxil=0 spv=38`。（**2026-11-02 口径注（M6-04）**：这两个 38 是 M4-02 落笔时的登记数，就地保留不重写；现役 `CMakeLists.txt` 的 `mr_add_shader_variant(` 是 44 条，`tools/ci_linux.sh:198` 的期望已随 M6-04 改成 `--expect-products 44 --expect-dxil 0 --expect-spv 44`。Linux 侧仍**没有 runner 实测**——44 是改后的期望值，不是真机读数，见下面 CI 段那条 2026-11-01 注的同一理由。**同日 M6-03 又抬一格（本轮 b-3 阶段一重钉覆盖的三份 CI 入口脚本之一，`out/m6-03-b/prepin-m603/inventory.txt` 存着它改前的字节数与 md5）**：现役登记是 `mr_add_shader_variant(` **53** 条，`tools/ci_linux.sh:198` 的期望今天是 `--expect-products 53 --expect-dxil 0 --expect-spv 53`；Linux 侧的处境一个字没变，那 53 仍然只是期望值、不是真机读数。）

**运行**：默认驱动顺序与 Windows 一致（先 `vulkan`，失败才回退 `direct3d12`；Linux 上后者必然失败），所以 Linux 一律显式 `--driver vulkan`。无头一行：

```
xvfb-run -a -s "-screen 0 1280x720x24" out/build/x64-linux-release/bin/mr \
    --driver vulkan --gpu-debug --screenshot shot.bmp --log-file mr.log
```

判据：`GPU driver: vulkan`、`Validation Error` 0 条、BMP 3,686,538 B 且 md5 `101ce95b37d1dc7d5b824375f79f121d`——只与 `out/m4-02-linux-baseline.txt` 自己比（同会话两跑也要逐字节相同），**不与 Windows 基线比**：DXIL 与 SPIR-V 是两条浮点管线。Mesa/LLVM 升级属重冻事件。

**CI**：`.github/workflows/ci.yml` 三个 job（`windows-latest` + `ubuntu-24.04` + M4-03 起的 `macos-14`；macOS 只做无 GPU 构建/普查/`--help`，判据见 §12），Linux job 只做无 GPU 判据（两配置构建警告 0、`ctest`、普查 `--no-stamp`、`--help` 冒烟）加一条无头渲染冒烟（**2026-11-01 注**：这里 `ctest` 的项数跟随 `CMakeLists.txt` 里的 `add_test(`，M4-02 落笔时 5、M7-00 S2 起 6，普查期望现值 42；Linux 分支自 S2 以后没有 runner 复跑过，所以文档不替它报实测数字）（**2026-11-02 补**：那句里的「现值 42」又被 M6-04 抬成 **44**、同日 M6-03 的阶段一重钉再抬到 **53**（`tools/ci_linux.sh:198` 今天是 `--expect-products 53 --expect-dxil 0 --expect-spv 53`），同一处 `tools/ci_linux.sh:198`；不重跑 Linux 臂的理由不变——没有 runner，就只有期望值，没有实测。）；`tools/ci_linux.sh` 与 workflow 调同一条命令行、不联网不装依赖，stdout 只有 `ci: key=value`，末行 `ci: M4-02 Linux CI: PASS`。本机门禁 `bash out/m4-02-verify.sh` 五段（静态 → Windows 干净重建 + 76 份产物 → Windows 大小写臂 → WSL Linux 臂 → 内嵌完整 M1-08 链），末行 `M4-02 verify: PASS`。

**两个跨平台的坑**：① DrvFs（`/mnt/e`）折大小写，大小写夹具必须用 WSL 原生文件系统上的副本；② 日志文件行被 `kRecentLogLineSize=256`（`src/core/log.h:53`）截断、且 sink 跨会话追加——读数判据要读 stdout 的完整 `ERROR:` 行，并在每次跑前删日志，否则长 WSL 路径会切掉错误文本、计数会继承上一次会话。

## 12. macOS 构建、运行与 CI（M4-03，设计已冻结、Windows 半边已实现）

本节是**未执行判据**的说明书：本机没有 Apple 硬件，`out/m4-03-macos-arm.sh` 与托管 `macos-14` job 都从未运行，下面每条命令都按冻结设计写好、一条都没有在真机验证过。真机日志 `M4-03 macos arm: PASS` 出现前，M4-03 条目保持未勾选、文档不得写「已支持」；机制见[架构分析](architecture.md) §5.35，实施期发现见其 §12 第 44 条。

**前置**：Apple Silicon Mac（arm64）、macOS 14+；Xcode 或 Command Line Tools（`xcode-select --install`）——`slangc -target metallib` 要调 Xcode 的 Metal 下游编译器，配置期 `xcrun --find metal` 找不到就 `FATAL_ERROR`，没有 MSL-only 回退；vcpkg 按 `vcpkg.json` 的 `builtin-baseline` 拉取，预期闭包是 Windows 14 包减 `directx-dxc` 的 13 包同版本子集（`vcpkg.json` 的 osx `sdl3` 条目与 platform 限定，三元组 `arm64-osx`）。真机首跑时把安装树与 dry-run 结果登记进验收快照，`tools/check_licenses.py` 必须继续绿。

**构建**：`cmake --preset arm64-macos-release`（或 `arm64-macos-debug`；`macos-base` 是两者的隐藏基座，构建目录 `out/build/<preset>`）→ `cmake --build --preset arm64-macos-release`。APPLE 的产物口径只有 `metallib`——`MR_SHADER_OUTPUTS` 登记 42 份 `.metallib`（与现役 Windows 树同一条登记：M6-01 之前是 38 份）（**2026-11-02 口径注（M6-04）**：同一条登记在 M6-04 那轮是 **44**——M6-04 新增的 `scene_mat0`/`scene_mat1` 两个入口也走这条登记，所以 Windows 侧实测 44 `.dxil` + 44 `.spv`，Apple 侧的 44 与下面普查命令里的 44 一样只是期望值，本机没有 Apple 硬件跑过；**同日 M6-03 把同一条登记抬到 53**——AO 新增的九份入口也走这条登记，Windows 侧实测 53 `.dxil` + 53 `.spv`，Apple 侧那个 53 与下面命令里的 53 一样仍只是期望值（阶段一重钉覆盖的 Apple 侧命令行只有 `out/m4-03-macos-arm.sh:103` 与 `tools/ci_macos.sh:165` 两处）），不产 `.dxil` 也不产 `.spv`；`-fvk-use-entrypoint-name` 与 `-DMR_VULKAN` 只属 SPIR-V 目标。预期两配置警告 0、`ctest` 全绿（项数跟随 `CMakeLists.txt` 里的 `add_test(`，2026-11-01 M7-00 S2 起是 6 项；这一句原来写 5/5，是 M4-03 落笔时的口径）；普查命令（**2026-11-02 起期望 53**——M4-03 落笔时的 42 与 M6-04 那轮的 44 都被同一次重钉推过去，同一条命令行在 `out/m4-03-macos-arm.sh:103` 与 `tools/ci_macos.sh:165` 同步改过，仍无 Apple 硬件实测）：

```bash
python tools/ci_shader_census.py --build-dir out/build/arm64-macos-release \
    --expect-products 53 --expect-dxil 0 --expect-spv 0 --expect-metallib 53 --no-stamp
```

**运行**：构建树的可执行文件是 `bin/mr`（非 Windows 不生成 `.exe`），图形后端只支持 Metal：启动行应打印 `GPU driver: metal` 与 `Shader format: METALLIB`；不传 `--driver` 时在 macOS 上直接走 Metal（`--driver vulkan` 不成立，MoltenVK 不在范围），`--driver direct3d12` 是负臂、必须退出 1。Apple Silicon 没有 BC 格式，`SDL_GPUTextureSupportsFormat` 探测为 false 时会打印 `KTX2: BC7 is not supported on this device; decoding to RGBA8.`，KTX2 资产回退 RGBA8（显存约 8 倍、加载更慢，只保证正确性）。截图是离屏渲染：

```bash
./out/build/arm64-macos-release/bin/mr --driver metal --model assets/models/pbr_showcase.glb \
    --frames 120 --screenshot out/m4-03-macos.bmp --gpu-debug
```

1280×720 BMP 只与 Mac 自己的 `out/m4-03-macos-baseline.txt` 比较（首跑人工确认后 `--freeze`），同会话两跑必须逐字节相同；**从不与 Windows/Linux 比像素**。

**CI**：`.github/workflows/ci.yml` 的第三 job `macos` 钉 `macos-14`，入口 `bash tools/ci_macos.sh`，只做两配置构建（警告 0）、`ctest` ×2（项数跟随 `CMakeLists.txt` 的 `add_test(`：M4-03 落笔时 5，2026-11-01 M7-00 S2 起 6）、42 份 metallib 普查（**2026-11-02 M6-04 那轮现值 44、同日 M6-03 的阶段一重钉起 53**，改的是 `tools/ci_macos.sh:165` 那条期望，Apple 侧依旧没有 runner 读数）与 `--help` 冒烟，**不做渲染与像素**（托管 runner 无 GPU，也避免镜像里的 Xcode/CMake/Ninja 漂移把像素变成红叉）；末行 `ci: M4-03 macOS CI: PASS` 从未打印——首跑是作者动作，`tools/check_ci_workflow.py` 只证明 workflow 形状（81 条 + 12 条行尾断言）。

**未验证声明**：本节所有命令行、镜像版本、Xcode 工具链行为与 BC7 回退文本都只是设计；真机可能暴露 SDL Metal 的 argument buffer 绑定差异（MSL 的 `[[buffer]]`/`[[texture]]`/`[[sampler]]` 槽位与 SDL Metal 资源声明是否一一对应），那将是真机实施期决定，不是本节能预先承诺的东西。
