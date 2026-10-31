# 第三方许可与声明

本文声明 mr 发布物里究竟有哪些第三方代码、各自按什么许可、我们以什么方式履行义务。M4-06 的交付物，2026-10-28 起生效。

声明不是抄来的清单，而是**可机器核对**的清单。四条真源，逐项由 `out/m4-06-verify.sh` 比对：

| 真源 | 提供什么 |
| --- | --- |
| `out/vcpkg_installed/vcpkg/status` | 安装闭包：哪些端口、什么版本 |
| `out/vcpkg_installed/<三元组>/share/<端口>/vcpkg.spdx.json` | `licenseConcluded` 聚合 SPDX 表达式、端口版本与上游 fetch 地址 |
| `out/vcpkg_installed/<三元组>/share/<端口>/copyright` | 随包安装的**逐字**许可文本 |
| `out/vcpkg_installed/<三元组>/share/ktx/LICENSES/` | 补充：上面第三条在 KTX 这一个端口上还带着一整目录捆绑文本（16 份 REUSE 文件），其余端口没有 |
| `out/build/x64-release/build.ninja` 的 `bin\mr.exe` 链接行 | 真正进入可执行文件的 `.lib` 列表 |

`LICENSES/` 由 `tools/collect_licenses.py` 从安装树逐字复制生成；`--check` 模式只核对不写入。本文的每个表格与每个数字由 `tools/check_licenses.py` 从同一批真源重新派生并比对，脚本本身不读本文之外的假设。vcpkg baseline 一变、三元组一换、端口一加，这份声明就会与磁盘不符，**门禁会红**——这是有意的摩擦：失败模式应该是文档过期，而不是发布物带着过期声明出去。

## 1. 安装闭包

14 个端口（`vcpkg.json` 的 7 个直接依赖 + 传递依赖 + 两个 host 工具 + 两个 vcpkg helper）。表的版本与 SPDX 两列取自 `--table` 模式的原样输出，不是手写。

| 端口 | 三元组 | 版本 | vcpkg 聚合 SPDX | 去向 | 进入方式 | 主页 | 声明文本 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `directx-dxc` | `x64-windows` | 2026-05-27 | `LicenseRef-vcpkg-null` | ②③ | mr_dxil_validate 的头文件 + 运行期加载 dxcompiler.dll/dxil.dll；构建期 DXIL 验证 | https://github.com/microsoft/DirectXShaderCompiler | `LICENSES/directx-dxc.txt` |
| `draco` | `x64-windows-static` | 1.5.7#1 | `Apache-2.0` | ①② | draco.lib；编码侧另进 mr_draco_encode | https://github.com/google/draco | `LICENSES/draco.txt` |
| `egl-registry` | `x64-windows-static` | 2025-05-27 | `Apache-2.0` | ③ | opengl-registry 的依赖，本项目未 include | https://github.com/KhronosGroup/EGL-Registry | `LICENSES/egl-registry.txt` |
| `glm` | `x64-windows-static` | 1.0.3 | `MIT` | ① | glm.lib + 头文件 | https://glm.g-truc.net | `LICENSES/glm.txt` |
| `ktx` | `x64-windows-static` | 4.4.2 | `LicenseRef-vcpkg-null` | ①② | ktx.lib（内含 Basis Universal 转码/编码、ETC、miniz）与 astcenc-avx2-static.lib；编码侧另进 mr_ktx2_encode | https://github.com/KhronosGroup/KTX-Software | `LICENSES/ktx.txt + LICENSES/ktx/*.txt` |
| `nlohmann-json` | `x64-windows-static` | 3.12.0#2 | `MIT` | ① | 头文件，tinygltf 携带的 json.hpp | https://github.com/nlohmann/json | `LICENSES/nlohmann-json.txt` |
| `opengl-registry` | `x64-windows-static` | 2026-08-03 | `NOASSERTION` | ③ | ktx 端口拖入的头，本项目未 include | https://github.com/KhronosGroup/OpenGL-Registry | `LICENSES/opengl-registry.txt` |
| `sdl3` | `x64-windows-static` | 3.4.14 | `Apache-2.0 AND BSD-3-Clause AND MIT AND Zlib` | ① | SDL3-static.lib 静态链接进 exe | https://www.libsdl.org | `LICENSES/sdl3.txt` |
| `shader-slang` | `x64-windows` | 2026.7.1#1 | `LicenseRef-vcpkg-null` | ③ | slangc 只在构建期编译着色器 | https://github.com/shader-slang/slang | `LICENSES/shader-slang.txt` |
| `stb` | `x64-windows-static` | 2024-07-29#1 | `(MIT OR CC-PDDC)` | ① | 头文件，tinygltf 携带的 stb_image* | https://github.com/nothings/stb | `LICENSES/stb.txt` |
| `tinygltf` | `x64-windows-static` | 3.0.0#1 | `BSL-1.0 AND MIT AND Zlib` | ① | 头文件，仅 src/asset/tinygltf_impl.cpp 定义实现 | https://github.com/syoyo/tinygltf | `LICENSES/tinygltf.txt` |
| `vcpkg-cmake` | `x64-windows` | 2025-08-07 | `MIT` | ③ | vcpkg 构建 helper 端口 | — | `LICENSES/vcpkg-cmake.txt` |
| `vcpkg-cmake-config` | `x64-windows` | 2026-07-21 | `MIT` | ③ | vcpkg 构建 helper 端口 | — | `LICENSES/vcpkg-cmake-config.txt` |
| `zstd` | `x64-windows-static` | 1.5.7 | `(BSD-3-Clause OR GPL-2.0-only)` | ① | zstd.lib | https://facebook.github.io/zstd/ | `LICENSES/zstd.txt` |

## 2. 三层去向

声明义务跟着「代码进到哪」走。

- **① 进入 `mr.exe`**：静态链接六个库——`SDL3-static.lib`、`glm.lib`、`ktx.lib`、`zstd.lib`、`astcenc-avx2-static.lib`、`draco.lib`（由 ninja 的 `bin\mr.exe` 链接行读出，门禁每次现场解析，不靠记忆）；外加三份以头文件形式编进 `mr_core.lib` 的库：`tinygltf`、它携带的 `json.hpp`（nlohmann-json）与 `stb_image*`——只有 `src/asset/tinygltf_impl.cpp` 一个翻译单元定义 `TINYGLTF_IMPLEMENTATION`，其余 TU 只见声明。
- **② 只进入随构建产出的工具 exe**：`mr_ktx2_encode`（KTX 编码侧）、`mr_draco_encode`（Draco 编码侧）、`mr_dxil_validate`（DXC 头文件 + 运行期加载 `dxcompiler.dll`/`dxil.dll`）。这三份是离线夹具与构建期验证工具，不属于发布包。
- **③ 只在构建期**：`shader-slang`（`slangc`）、`directx-dxc`、`vcpkg` 本体与 `vcpkg-cmake`/`vcpkg-cmake-config`、`opengl-registry`/`egl-registry`（KTX 端口拖进来的 Khronos 头，本项目一个都没有 `#include`）。构建期工具对其产物不构成义务：`slangc` 编出的 DXIL/SPIR-V 不是被链接的 Slang 代码，`dxc` 的验证结果同理。

实测 `out/build/x64-release/bin` 下 **0 个 `.dll`**：静态 CRT（`CMAKE_MSVC_RUNTIME_LIBRARY = MultiThreaded`）+ 六个静态 `.lib`，运行期不加载任何第三方二进制，因此声明范围只覆盖被链接进 exe 的库。`dxcompiler.dll`/`dxil.dll` 只在构建期由 `mr_dxil_validate` 装载，不随包交付。

## 3. 许可取支与义务

聚合 SPDX 是「该端口安装树里所有文件」的并集，不等于我们的取支；两种口径都列出来，避免读成「我们改动了许可」。「端口配方」与「上游库」是两层：`tinygltf` 的 `BSL-1.0` 属于 vcpkg 配方文件，上游本体是 MIT。

| 上游 | 版本 | 我们的取支 | 义务 | 履行方式 |
| --- | --- | --- | --- | --- |
| SDL（SDL3） | 3.4.14 | Zlib 许可（`LICENSE.txt` 主体）；聚合式里的 Apache-2.0/BSD-3-Clause/MIT 来自其捆绑代码 | 不得虚假署名；改动版本须标注；声明不得移除或改动 | 不修改 SDL 源码；`LICENSES/sdl3.txt` 全文（9,050 行）随包 |
| GLM | 1.0.3 | **MIT**，不采用带军事限制句子的 Happy Bunny 支 | 拷贝或实质部分须保留声明 | `LICENSES/glm.txt`（两份文本都逐字保留，取支写在本文） |
| tinygltf | 3.0.0#1 | MIT（上游本体）；端口配方文件 BSL-1.0 | 同上 | `LICENSES/tinygltf.txt` |
| nlohmann-json | 3.12.0#2 | MIT | 同上 | `LICENSES/nlohmann-json.txt` |
| stb | 2024-07-29#1 | **MIT**（其文本自有的 Public Domain 支仅作记录） | 同上 | `LICENSES/stb.txt` |
| KTX-Software（libktx） | 4.4.2 | Apache-2.0（本仓库自有文件）+ 捆绑集：Basis Universal（MIT）、astc-encoder（Apache-2.0）、miniz（MIT）、ETC 解码、zstd 等 | 附许可证副本、保留声明、转递 `NOTICE`、说明修改 | `LICENSES/ktx.txt` + `LICENSES/ktx/` 的 16 份捆绑文本整套镜像；安装树里实测**没有 NOTICE 文件**（`find -iname NOTICE*` 为空），因此无 `NOTICE` 可转递 |
| zstd | 1.5.7 | **BSD-3-Clause**，明确**不采用** GPL-2.0-only 支 | 二进制制品须重现声明 | `LICENSES/zstd.txt`（两份文本都在，取支写在本文） |
| Draco | 1.5.7#1 | Apache-2.0 | 同上 | `LICENSES/draco.txt`；`1.5.7#1` 带的补丁来自 vcpkg 端口（上游 commit `b283ba36…`，端口自身 MIT），「声明修改」的义务落在 vcpkg 而不是我们 |
| DirectXShaderCompiler | 2026-05-27 | 构建期工具，无产物义务（文本为 LLVM/NCSA 段等组成的聚合） | — | `LICENSES/directx-dxc.txt` 仅供审计 |
| Slang | 2026.7.1#1 | 构建期工具，Apache-2.0 WITH LLVM-exception；编译产物不被其许可主张 | — | `LICENSES/shader-slang.txt` 仅供审计 |
| OpenGL / EGL Registry | 2026-08-03 / 2025-05-27 | Khronos 逐文件声明（端口聚合为 `NOASSERTION`），构建期头文件且本项目未 include | — | 两份 `LICENSES/*.txt` 仅供审计 |
| vcpkg-cmake / vcpkg-cmake-config | 2025-08-07 / 2026-07-21 | MIT，构建期 helper 端口 | — | 两份 `LICENSES/*.txt` 仅供审计 |

我们**不修改任何上游源码**，因此 Apache-2.0 的「说明修改」义务没有实际触发项；如果将来打补丁，必须在补丁处登记并同时改这张表。

## 4. LICENSES/ 普查

30 份文件、493,986 字节，每份与安装树的来源**逐字节相同**（门禁做 `cmp`），sha256 钉在这里，改一个字都要同时改本文：

```
27a49e35d1da96eba18fba54bc882667ff0ff8c0254f16f2b6e165d605ba7df8  LICENSES/directx-dxc.txt
d3709b0fb4b8a94bbb1d02b8a2e484f258b0d9c5c5a01f940391f3fe662cd1a4  LICENSES/draco.txt
5d77554ffc974ce346430a01a30be8176ca5c46fb1b53a7233291195ded592d3  LICENSES/egl-registry.txt
62d2d642c7d054d4fb4c9b42faad617d6c88fcd91e317f8035aa9f277cc159c3  LICENSES/glm.txt
0f92b4ce771585dfebc963ede074a30b4431b9e327911db44097d83ccf372128  LICENSES/ktx.txt
44b0a56e80b41a1b0a6bd1292515e806539fd97b30be54c2719e6c763190ab57  LICENSES/ktx/Apache-2.0.txt
9f213b0e6f1b624e6b16c379486a77368a911f8cec17d9ebe4b859487adc79a4  LICENSES/ktx/BSD-1-Clause.txt
b992a2e547b7ec8f02dc5d67fe3887d441f5749d31865ce2d6d835e52f0c4292  LICENSES/ktx/BSD-2-Clause.txt
f2acfc9738e37a0a49bc376ebac221a847867b367ee9a49fa198b4389dcd9cc9  LICENSES/ktx/BSD-3-Clause.txt
c9bff75738922193e67fa726fa225535870d2aa1059f91452c411736284ad566  LICENSES/ktx/BSL-1.0.txt
2ce14c211adf07f0caa772c22c7e89d49bd4c117463bfba30c22ccfa2fc88491  LICENSES/ktx/CC-BY-3.0.txt
767b617e6eaed886c24153a5edb2e48367cf761aac6757ea46ca99d0b931722a  LICENSES/ktx/CC-BY-4.0.txt
40b7eb1e9ca7bd79c4cc334a3cac6258d936c5b4461484dfed40293b9d5b61c2  LICENSES/ktx/CC0-1.0.txt
21d6bec6d5c9a4a52429f4c59489abbe9093703d4abfd5ea5ffd2e9cf5934448  LICENSES/ktx/LicenseRef-Cesium-Trademark-Terms.txt
8981db93abcb592e59b519efca75a3573af98a6390e93aa45cc0c4c8edb1c819  LICENSES/ktx/LicenseRef-ETCSLA.txt
4f937797a70963a7d03dc55960770dccb04726816cd2e440e5135448f20be03a  LICENSES/ktx/LicenseRef-HI-Trademark.txt
1dd8d9721d8f047dc1e4c6fe261a5bd70df7262289c44b1cdd962c1d9b54f984  LICENSES/ktx/LicenseRef-Kodak.txt
612c7319dd68c7b9f9522fcee166191745ee8244b0e1801b6fd658f788839f86  LICENSES/ktx/LicenseRef-PNGSuite.txt
07580f2a3b35709ce703d523f447b242f6dfec7582a8c0df102c7fa2849375f8  LICENSES/ktx/LicenseRef-fmt.txt
8f25018489d6fe0dec34a352314c38dc146247b7de65735790f4398a92afa84b  LICENSES/ktx/MIT.txt
2259b985e96b3fec86eae5afc92e05691d9540073b3fb91cc06c120c507be9a0  LICENSES/ktx/Zlib.txt
46a65cffd1ea955132d95a8dd921640714a8d6b537d2e4e482d31145ae95b603  LICENSES/nlohmann-json.txt
c56ffb0cc40bd972c1b2d4759828b89f7860471f5ba52eedde7a4ddb4664cef5  LICENSES/opengl-registry.txt
a07a67f78bbeea16b26fae318f516dc381723c714d8a3bf1329b18250477617f  LICENSES/sdl3.txt
365130e19ce9e030124a02319023ba8a79f740b216fdd7ab8bdef293ffeca607  LICENSES/shader-slang.txt
bebfe904b14301657e4e5d655c811d51fd31b97c455b9cc2d8600d6bac6cff63  LICENSES/stb.txt
2ae461f8c8b78ed77c14e9c3b7e353ba277e44cb3dbfb5a6d380f76f2ae081a2  LICENSES/tinygltf.txt
04b60f99a43bfd7fefdc8364b24aac704a2160cef969b75ba6a38b62dc4c4b70  LICENSES/vcpkg-cmake-config.txt
1ee376fc340e0aa6ad6a3581c94126e741468705096ac92263048a21daa86460  LICENSES/vcpkg-cmake.txt
434dca949c6da7c500413aef694539fe37f867dd1a94d83d4ed1d260194e2660  LICENSES/zstd.txt
```

`LICENSES/<端口>.txt` 的文件名就是 vcpkg 端口标识符，可机械推导，因此漏项会被门禁发现；`LICENSES/` 里也不允许出现未列出的文件。KTX 的 16 份捆绑文本按 REUSE 原名保留在 `LICENSES/ktx/`，其中若干份（CC-BY、Kodak、PNGSuite、商标条款）覆盖的是上游仓库里的数据与工具文件、并非 `ktx.lib` 的链接成员——本项目**不做逐对象归属判断**，整套交付，属明知冗余的保守做法，登记在架构 §12。

## 5. 样例资产逐项记录

`assets/`（36 份）、`tests/fixtures/`（119 份）与 `tests/outside.png`（1 份，escape-root 守卫用例的被引用图，**故意**落在资产根之外）共 156 份、21,145,612 字节，全部由本项目的生成脚本、手写 JSON 夹具产出，唯一例外是 `assets/textures/checker.bmp`——它在仓库初始提交里就存在、由本项目绘制，**没有任何模型或贴图来自外部下载**，因此第三方义务只来自代码。`out/make_transparency_stress.py` 写的是 `out/transparency_stress.glb`，一次性实验产物、不随包交付，不在普查里。

| 文件 | 字节 | 来源 | 权利归属 |
| --- | --- | --- | --- |
| `assets/models/animation_showcase.glb` | 56396 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/benchmark_showcase.glb` | 162232 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/draco_showcase.glb` | 612100 | `tools/generate_draco_assets.py` | 本项目 |
| `assets/models/draco_showcase_raw.glb` | 824408 | `tools/generate_draco_assets.py` | 本项目 |
| `assets/models/external/.gitkeep` | 0 | 空目录占位文件 | 本项目 |
| `assets/models/instance_showcase.glb` | 37440 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/ktx2_showcase.glb` | 294328 | `tools/generate_ktx2_assets.py` | 本项目 |
| `assets/models/ktx2_showcase_png.glb` | 294280 | `tools/generate_ktx2_assets.py` | 本项目 |
| `assets/models/light_probe.glb` | 2060 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/lights_cluster_showcase.glb` | 91620 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/lights_showcase.glb` | 49800 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/load_stress.glb` | 9129388 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/lod_showcase.glb` | 891056 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/lod_showcase_lod0.glb` | 889924 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_diffuse_transmission_showcase.glb` | 420964 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_extensions_showcase.glb` | 95568 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_layers_showcase.glb` | 460636 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_shading_showcase.glb` | 313544 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_transmission_showcase.glb` | 376708 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/material_variants_showcase.glb` | 73820 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/minimal_cube.glb` | 2004 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/morph_showcase.glb` | 312144 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/oit_layers_300.glb` | 23096 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/pbr_showcase.glb` | 190504 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/quantized_showcase.glb` | 59520 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/quantized_showcase_float.glb` | 90908 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/scale_block.glb` | 1202284 | `tools/generate_scale_assets.py` | 本项目 |
| `assets/models/scale_block_lod0.glb` | 1150532 | `tools/generate_scale_assets.py` | 本项目 |
| `assets/models/scale_block_small.glb` | 868164 | `tools/generate_scale_assets.py` | 本项目 |
| `assets/models/scale_block_small_lod0.glb` | 854576 | `tools/generate_scale_assets.py` | 本项目 |
| `assets/models/skinning_showcase.glb` | 53756 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/transparency_showcase.glb` | 121120 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/外部 资产/外部场景.gltf` | 2508 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/外部 资产/纹理 图像.png` | 5993 | `tools/generate_test_assets.py` | 本项目 |
| `assets/models/外部 资产/网格 数据.bin` | 6836 | `tools/generate_test_assets.py` | 本项目 |
| `assets/textures/checker.bmp` | 196662 | 仓库初始提交 `e40db72` 即存在，仓库内无生成脚本、无外部下载记录 | 本项目 |
| `tests/fixtures/animation_sampling.glb` | 6948 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/bad_accessor.gltf` | 1029 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/case_key.gltf` | 1686 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/case_key_image.png` | 190 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/draco_bad_buffer_view.glb` | 1124 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/draco_corrupt.glb` | 1120 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/draco_missing_attribute.glb` | 1108 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/draco_morph.glb` | 1308 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/draco_non_triangle.glb` | 1120 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/draco_triangle.glb` | 1172 | `tools/generate_draco_assets.py` | 本项目 |
| `tests/fixtures/escape_root.gltf` | 1685 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/interleaved_normalized.gltf` | 1915 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/ktx2_bad_magic.gltf` | 3557 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_bad_magic.ktx2` | 63 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_core_fallback.gltf` | 11040 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_core_fallback.ktx2` | 1228 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_etc1s.gltf` | 4515 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_etc1s.ktx2` | 808 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_missing_mips.gltf` | 3575 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_missing_mips.ktx2` | 4304 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_rgba8.gltf` | 3555 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_rgba8.ktx2` | 1712 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_uastc.gltf` | 11043 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_uastc.ktx2` | 5840 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_unsupported.gltf` | 3560 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/ktx2_unsupported.ktx2` | 1228 | `tools/generate_ktx2_assets.py` | 本项目 |
| `tests/fixtures/light_bad_cone.gltf` | 566 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/light_bad_index.gltf` | 490 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/light_bad_type.gltf` | 460 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lights_cluster_300.glb` | 88392 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lights_cluster_8.glb` | 29988 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lights_punctual.gltf` | 2860 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lights_transmission.glb` | 43528 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lod_chain.gltf` | 2016 | 手写 JSON 夹具 | 本项目 |
| `tests/fixtures/lod_invalid.glb` | 24264 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/lod_invalid.gltf` | 3184 | 手写 JSON 夹具 | 本项目 |
| `tests/fixtures/lod_levels.gltf` | 2268 | 手写 JSON 夹具 | 本项目 |
| `tests/fixtures/material_bad_anisotropy_rotation.glb` | 2460 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_anisotropy_strength.glb` | 2456 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_attenuation_color_range.glb` | 2516 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_attenuation_color_shape.glb` | 2512 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_attenuation_distance.glb` | 2508 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_attenuation_distance_type.glb` | 2512 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_clearcoat_factor.glb` | 2452 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_clearcoat_normal_scale.glb` | 2484 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_clearcoat_normal_transform.glb` | 2548 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_clearcoat_roughness.glb` | 2464 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_color_factor_range.glb` | 2564 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_color_factor_shape.glb` | 2560 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_color_texture.glb` | 2564 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_color_transform.glb` | 2624 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_transmission_factor.glb` | 2548 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_transmission_factor_type.glb` | 2556 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_transmission_texture.glb` | 2560 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_diffuse_transmission_transform.glb` | 2616 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_dispersion_negative.glb` | 2524 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_dispersion_type.glb` | 2532 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_emissive_strength.glb` | 2512 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_ior_type.glb` | 2432 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_ior_value.glb` | 2428 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_iridescence_ior.glb` | 2456 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_iridescence_thickness.glb` | 2472 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_sheen_color.glb` | 2452 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_sheen_roughness.glb` | 2448 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_specular_color.glb` | 2460 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_specular_factor.glb` | 2452 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_specular_texture.glb` | 2460 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_specular_transform.glb` | 2540 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_thickness_factor.glb` | 2508 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_thickness_transform.glb` | 2576 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transform_offset.glb` | 2464 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transform_rotation.glb` | 2468 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transform_scale.glb` | 2468 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transform_texcoord.glb` | 2464 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transmission_factor.glb` | 2516 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transmission_factor_type.glb` | 2520 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transmission_texture.glb` | 2524 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_transmission_transform.glb` | 2580 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_variants_empty_mappings.glb` | 2180 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_variants_mapping_index.glb` | 2208 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_variants_mapping_material.glb` | 2212 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_variants_name.glb` | 2136 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_bad_variants_root.glb` | 2112 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_diffuse_transmission_extensions.glb` | 17160 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_extensions.glb` | 6736 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_layers_extensions.glb` | 54512 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_shading_extensions.glb` | 16444 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_texcoord_override.glb` | 2492 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_transmission_extensions.glb` | 16948 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_variants_duplicate.glb` | 2504 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/material_variants.glb` | 8236 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/minimal_cube.glb` | 1944 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/missing_image.gltf` | 1692 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/missing_normals.gltf` | 1199 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/morph_sampling.glb` | 28872 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_attributes.glb` | 5692 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_color.glb` | 1156 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_morph_normal.glb` | 1564 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_morph_position.glb` | 1376 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_normal.glb` | 1164 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_position_type.glb` | 956 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_tangent.glb` | 1168 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_bad_texcoord.glb` | 1152 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_draco.glb` | 1188 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_missing_declaration.glb` | 888 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_required.glb` | 976 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/quantized_used_only.glb` | 932 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/registry_shared_a.gltf` | 35044 | `tools/generate_registry_assets.py` | 本项目 |
| `tests/fixtures/registry_shared_b.gltf` | 4012 | `tools/generate_registry_assets.py` | 本项目 |
| `tests/fixtures/registry_shared_basecolor.png` | 5993 | `tools/generate_registry_assets.py` | 本项目 |
| `tests/fixtures/registry_shared_orm.png` | 882 | `tools/generate_registry_assets.py` | 本项目 |
| `tests/fixtures/required_extension.gltf` | 291 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/skinning_sampling.glb` | 3844 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/sparse.gltf` | 1491 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/triangles_strip.gltf` | 1218 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/uv_transform_baked.glb` | 67588 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/uv_transform_extended.glb` | 68032 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/uv_transform_tangents_baked.glb` | 87348 | `tools/generate_test_assets.py` | 本项目 |
| `tests/fixtures/uv_transform_tangents_extended.glb` | 87792 | `tools/generate_test_assets.py` | 本项目 |
| `tests/outside.png` | 190 | `tools/generate_test_assets.py` | 本项目 |

将来往 `assets/` 或 `tests/fixtures/` 放任何第三方资产，必须先在表里登记来源与许可，否则门禁的集合相等检查直接失败。

## 6. 发布包交付要求

发布包（M4-04）必须同时交付：`LICENSES/` 全部 30 份文本、本文档、以及 `mr.exe` 与其旁的 `assets/`/`shaders/`。理由：Zlib 与 MIT 要求声明不得移除、BSD-3-Clause 要求在随制品分发的文档中重现、Apache-2.0 要求附许可证副本。若将来改用 `x64-windows` 动态三元组，第三方 DLL 本身也是分发物，声明覆盖范围要连同本文重跑门禁重定。

## 7. 未决与范围外

- **`mr` 自有代码的许可证未声明**：选哪套许可（或不开源）、是否加 SPDX 文件头，是作者的法律决定而不是工程任务，本项目不做假设；仓库因此没有根 `LICENSE` 文件。影响面：一旦选定，本文与 README 的能力节都要补「本项目自有代码按 X 许可」一行。
- 运行期打印声明（例如 `--licenses` 开关）未做——本里程碑保持零源码改动；若要做，与 M4-04 的打包一起评估。
- 机器可读格式（SPDX SBOM、CycloneDX）未产出；本声明的可核对性由 `out/m4-06-verify.sh` 承担。
- 非 vcpkg 渠道的第三方代码目前为 0：`src/`、`include/`、`shaders/`、`tools/` 无 vendored 上游代码（`tools/` 里是本项目的夹具生成器与 DXC/KTX/Draco 的调用代码）。
- DXIL 代码签名（M4-04）、CI 自动重跑本门禁（M4-05）、字体与音频等尚不存在的资产类别。
