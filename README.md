# mr

面向游戏场景的轻量级 3D 渲染器。

技术栈：SDL3 GPU / Slang / GLM / tinygltf / libktx / Google Draco / vcpkg

当前状态（2026-10-31）：**M1 静态 glTF PBR 查看器、M2 全部十项，以及 M3 的节点动画（M3-01）、GPU 蒙皮（M3-02）、变形目标（M3-03）、异步加载（M3-04）、GPU mip 生成（M3-05）、KTX2/BasisU 压缩纹理（M3-06）、Draco 几何压缩（M3-07）、后处理（M3-08）、多级 LOD/剔除（M3-09）、大场景基准/长稳（M3-10）与调试可视化（M3-11）已完成并验证**——方向光阴影、阴影调试、IBL、天空盒、实例化合批、逐像素半透明合成（OIT）、点光/聚光、材质扩展、MSAA 离屏解析、性能回归，glTF 节点 TRS 动画（STEP/LINEAR/CUBICSPLINE、循环/暂停/seek、动画包围盒、动画附着灯），基于 `skins`/JOINTS_0/WEIGHTS_0 的 GPU 线性混合蒙皮（多 skin、逐关节调色板、逐关节影响包围盒、`--no-skinning`），`mesh.primitives[].targets`/`mesh.weights` 的 GPU 加法变形目标（位置/法线/切线增量、逐图元权重切片与 `weights` 动画通道、先 morph 后 skin、权重无关的保守包围盒、`--no-morph`），以及 worker 线程解码 + 按预算分帧的 GPU 上传 + 一帧内运行期替换（`--no-async-load`、`--load-budget`、`--load-slice`、`--load-during`、F3），和默认由计算着色器逐级生成 mip 链的纹路上传（`--no-gpu-mip` 回到 CPU 链、`--mip-probe` 质量探针），`KHR_texture_basisu`/KTX2 的 BasisU→BC7 转码与压缩链直传（`--no-ktx2` 回到 RGBA8 + 生成链），以及 `KHR_draco_mesh_compression` 位流在 worker 内的解码与 accessor 注入（`--no-draco`、无损 Draco 与未压缩孪生逐字节一致），以及线性 HDR 上的 Bloom 金字塔与 sRGB LDR 上的 FXAA 后处理链、运行期曝光（`--no-bloom`、`--no-fxaa`、`--bloom-threshold`、`--bloom-intensity`、`[`/`]`），以及 `MSFT_lod`（node 级）的 LOD 链导入与按屏幕覆盖误差的每帧选级、整链低于末端阈值不绘制、compute 剔除探针（`--no-lod`、`--lod-max-level 0–3`、`--lod-debug`、`--cull-probe`），以及自产街区级夹具（`scale_block.glb`：4,208 节点 / 4,203 图元 / 820,966 LOD0 三角形）上的分档预算、8 位姿遍历、13 臂开关矩阵、常驻显存账本与同机回退门禁（`--benchmark-poses N`、`--heartbeat N`、`out/m3-10-baseline.txt`），10 分钟长稳同期补齐（165,000 帧 / 634.1 s），以及启动期调试可视化（`--debug-view aabb/frustum/normals/material`：逐可见图元世界 AABB 线框、冻结的自动取景视锥、无光照法线/材质视图，默认 `none` 对既有输出逐字节中性）。在 Windows D3D12 + DXIL 上加载 `.glb/.gltf` 场景，渲染金属度-粗糙度 PBR、完整材质贴图组合、alphaMask/BLEND、双面材质、方向光、`KHR_lights_punctual` 点光/聚光、`KHR_texture_transform` UV 变换与 `KHR_materials_emissive_strength`，以及基于图像的环境光（split-sum IBL），经 Bloom、HDR + ACES 与 FXAA 输出；具备 2048² 方向光阴影（PCF、normal offset、texel snapping）、shadow map 深度与光源视锥调试视图、GPU 预计算的天空立方图（背景与 IBL 同源）、辐照度/镜面预过滤/BRDF LUT、同 mesh+材质的实例化合批、加权混合 OIT 半透明通道（`--no-oit` 可退回物体级排序）、默认 4× 的 MSAA 离屏解析（`--msaa 1/2/4/8`，关闭时输出与旧版逐字节一致）、节点动画播放（`--animation`、`--animation-time`、`--animation-speed`、暂停与循环控制）、轨道/飞行相机、视锥剔除、2 帧在飞、截图，以及 `--benchmark` 性能基准（参考硬件 1080p 4× 的 GPU 提交跨度中位数预算 4.0 ms，M3-08 后处理全开复测 1.63–1.74 ms，M3-09 的 LOD 开启后 M3-08 的 23 用例矩阵（含六份历史 720p 基线）逐字节不变）。M0 的七项遗留（资源账本与泄漏报告、Debug 断言宏、多资源上传探针、按 key 的管线缓存、CPU 分段计时与 GPU 计时接口、构建期 DXIL 校验、Alt-Tab 与重复退出重开专项）已在 2026-10-27 全部闭环，门禁 `out/m0-close-verify.sh` 末行 `M0 close verify: PASS`；DXIL 的**运行期签名**仍未关闭——当前工具链拿不到签名步骤，实测登记见[架构分析](docs/architecture.md) §12 第 34 条，详见[实施清单](docs/implementation-checklist.md)。M1 的补做收尾项 **M1-08「按路径键控的资产注册表」** 也在 2026-10-27 完成：同一模型再次请求时命中已保留的 GPU 句柄与元数据快照，不重新解码、不重新上传（`--no-asset-registry`、`--registry-capacity N`、`--registry-gpu-mib N`、`--capture-at FRAME=FILE`），门禁 `out/m1-08-verify.sh` 末行 `M1-08 verify: PASS`，机制见架构 §5.27/§6.3、数字见 §10.13。2026-10-29 起 M4 的发布侧全部收口：M4-06 第三方声明、M4-07 稳定性、M4-09 Windows 默认优先 Vulkan 与 **M4-04 发布打包**已完成——`out/dist/mr-0.1.0-windows-x64.zip`（134 份文件、8,989,220 B、sha256 `345552fd…`）解压即用，门禁 `out/m4-04-verify.sh` 末行 `M4-04 verify: PASS`；DXIL 的运行期签名经重新评估**仍未解决**（包内 0/37 个容器带 `SIGN` part），默认路径是 Vulkan/SPIR-V，详见下文「M4-04 发布打包」与文末「已知限制」。M4-08 文档与发布说明同日完成：[发布说明](docs/release-notes.md)收拢发布物七键表与运行/构建/能力/性能/资产/限制六块，`tools/check_docs.py` 的六条判据把文档钉在磁盘真源上（门禁 `out/m4-08-verify.sh` 四段全绿、末行 `M4-08 verify: PASS`）。M4-02 Linux 支持同日完成：同一棵源码在 WSL2 Ubuntu 24.04 上两配置编译（GCC 13 警告 0）、`ctest` 5/5 ×2、37 份 `.spv` 与 Windows 逐字节相同，lavapipe + Xvfb 无头渲染的 1280×720 BMP 等于 Linux 自己冻结的基线（md5 `101ce95b37d1dc7d5b824375f79f121d`，3,686,538 B，同会话两跑相同；不与 Windows 比像素），大小写判据钉两行 `ERROR:` 文本、`--driver direct3d12`/`offscreen` 负臂各退出 1，CI 接成 `windows` + `ubuntu-24.04` 两个 job（门禁 `out/m4-02-verify.sh` 五段全绿、末行 `M4-02 verify: PASS`）。2026-10-30 的 **M5-01「材质着色扩展」** 把 `KHR_materials_unlit`、`KHR_materials_ior` 与 `KHR_materials_specular` 接进同一条前向管线：材质纹理槽 5→7、`SceneMaterialPS` 224→320 B、scene/OIT 采样器 9→11，三个开关以 `extensionParams.z` 位域传递、关闭时不进入任何新分支；unlit 球对 `--light-scale 0` 逐字节不变（0/1,793），ior/specular 同位置 A/B 逐项可辨，12 份历史像素臂（Vulkan/D3D12 各六）逐字节不变，六份着色器产物（scene/oit/shadow × DXIL/SPIR-V）按新累积快照重钉，门禁 `out/m5-01-verify.sh` 末行 `M5-01 verify: PASS`；机制见架构 §5.36、偏离 §12 第 45 条、验收见清单「M5-01 材质着色扩展验收快照」。2026-10-30 的 **M5-02「材质层扩展」** 把 `KHR_materials_clearcoat`、`KHR_materials_sheen`、`KHR_materials_anisotropy` 与 `KHR_materials_iridescence` 接进同一条管线：材质纹理槽 7→12、`SceneMaterialPS` 320→544 B、scene/OIT 片元采样器 11→16（恰好用满 SDL_gpu 的硬上限，clearcoatRoughness/sheenRoughness/iridescence 三张贴图只解析校验、按因子回退并 warning），层着色搬进独立 `shadeSceneLayered` 以保住 D3D12 默认路径逐字节不变，九对单球 A/B 的 off/flat/textured/全零因子臂全部 0 像素、on 臂逐项可辨（clearcoat 307,542 / sheen 309,439 / anisotropy 64,084 / iridescence 298,124），12 份历史像素臂逐字节不变，六份着色器产物按新累积快照重钉，门禁 `out/m5-02-verify.sh` 末行 `M5-02 verify: PASS`；机制见架构 §5.37、偏离 §12 第 46 条、验收见清单「M5-02 材质层扩展验收快照」。2026-10-30 的 **M5-03「透射材质」** 把 `KHR_materials_transmission` 与 `KHR_materials_volume` 接进同一条前向管线：透射/体积需要背景色与两张扩展图，而 16 采样器已被 scene/OIT 用满，因此新建只含片元的 `transmission.frag`（14 采样器 + 4 UBO、`TransmissionPS` 176 B），`SceneMaterialPS` 冻结在 544 B、既有 74 份着色器产物一字节不动、只新增 2 份（共 76）；主通道在透射批次存在时用 `RESOLVE_AND_STORE`，pass 之间把 1× HDR 拷进每帧槽的 `sceneColorCopy`，再由独立通道渲染折射背景与体积衰减后写回；管线表 32 槽（4 变体 × 4 批 × 2 双面性）、8 条透射管线按需创建；12 条历史像素臂逐字节不变，单球 A/B 的 2 对 0 像素 + 5 对非 0 像素，`material_transmission_showcase.glb`（9 材质、7 个带 transmission）在两后端各出 1280×720 截图，门禁 `out/m5-03-verify.sh` 末行 `M5-03 verify: PASS`；机制见架构 §5.38、偏离 §12 第 47 条、验收见清单「M5-03 透射材质验收快照」。2026-10-30 的 **M5-04「材质扩散透射与色散」** 把 `KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion` 接进同一条透射通道：扩散项按 `diffuseTransmissionFactor × 纹理 A` 把背景色送回漫反射（不折射、不乘 occlusion/attenuation），色散只在镜面透射 + volume 时把折射按 RGB 三个 IOR 分裂；透射片元采样器 14→16（**恰好用满 SDL_gpu 的硬上限**）、`TransmissionPS` 176→272 B、`SceneMaterialPS` 仍 544 B，产物仍 76 份且只有 `transmission.frag.{dxil,spv}` 重钉（2 行 delta、其余 78 行相同）；12 条历史像素臂逐字节不变，单球 A/B 的 3 对 0 像素 + 4 对非 0 像素，`material_diffuse_transmission_showcase.glb`（9 材质）在两后端各出 1280×720 截图，门禁 `out/m5-04-verify.sh` 末行 `M5-04 verify: PASS`；机制见架构 §5.39、偏离 §12 第 48 条、验收见清单「M5-04 材质扩散透射与色散验收快照」。**M5-05「KHR_mesh_quantization 量化网格导入」已于 2026-10-30 完成**（纯导入项：POSITION/TEXCOORD_0 接受 BYTE/UBYTE/SHORT/USHORT 的归一化与非归一化组合、NORMAL/TANGENT 接受归一化 BYTE/SHORT、morph 增量同表，解量化交给节点变换/`inverseBindMatrices`/`KHR_texture_transform`，AABB 由解码后的 POSITION 计算；扩展进 `extensionsRequired` 白名单，used-only 接受并 warning 一次、完全未声明却出现量化基属性则失败并点名；不动 `shaders/` 与 `src/render/`，76 份着色器产物逐字节不变、管线槽仍 32、无新 CLI；`quantized_showcase.glb` 与其浮点孪生在两后端 1280×720 逐字节相同，12 条历史像素臂不变，门禁 `out/m5-05-verify.sh` 末行 `M5-05 verify: PASS`；机制见架构 §5.40、偏离 §12 第 49 条）；**M5-06「KHR_materials_variants 材质变体」已于 2026-10-30 完成**（纯导入 + 一个加载期选择项：根级 `variants` 名称表与逐图元 `mappings` 全部校验、坏映射未选择时也整份失败，`--variant NAME|N` 先名字后下标、在遍历前改写解析模型的材质索引，未覆盖的图元保持核心材质；不改 `shaders/` 与渲染路径，76 份产物对 m5-04 快照 0 变化、管线槽仍 32；`material_variants_showcase.glb` 的 `Default` 与不选择在两后端逐字节相同、`Polished`/`Showcase` 各 5,815 px 差异，名字/下标与重跑臂逐字节相同，12 条历史像素臂不变，门禁 `out/m5-06-verify.sh` 末行 `M5-06 verify: PASS`；机制见架构 §5.41、偏离 §12 第 50 条）。**M4-03「macOS/Metal」的 Windows 半边已于 2026-10-31 实现**：Apple 只产 metallib 的构建分支与 `xcrun`/Metal 编译器配置期探测、`__APPLE__` 的 METALLIB-only 请求与优先选择、BC7 能力探测 + KTX2 回退 RGBA8、`macos-base`/`arm64-macos-{debug,release}` 预设、`tools/ci_macos.sh` 与 `macos-14` 第三 job（检查器 81 条）全部落地，Metal 前端代理 34/38 直编 + 4 条 Slang 发射器已知限制按行主序反证，门禁 `out/m4-03-verify.sh` 四段全绿、末行 `M4-03 windows half: PASS`（`out/m4-03-verify-2026-10-31-pass.log`）；真机验证（Mac 基线、`GPU driver: metal`、BC7 回退行）待 Apple 硬件，清单条目保持未勾选，机制见架构 §5.35、偏离见 §12 第 44 条。**M6-01「Forward+ 2D 分簇」的 P1 数据布局与 compute 探针已于 2026-10-31 实现**：`cluster::Light`/`Params` 与 compute-only `View` 布局、四张每帧缓冲、`cluster_build.compute`（8×8 线程组、一线程一 tile、升序扫描、bit31 溢出位）与 CPU 精确/保守双参考、`--cluster-probe` 全部落地，三套探测（Vulkan Release、D3D12 Release、D3D12 Debug）均 `tiles 8160, overflow 0, mismatches 0`；**P2 片元入口与管线家族已于 2026-10-31 落地**：`scene_fp`/`oit_fp`/`transmission_fp` 三个片元变体（FP 代码全部在 `#if MR_FORWARD_PLUS` 内）、64 槽管线家族（旧 32 索引语义不变、FP 家族从 32 起、每次只创建当前家族）、`--forward-plus`/`--no-forward-plus` 与 auto 激活（非 key 灯超过 8 个且存在有限范围灯才自动开启）、`SceneLightsPS` 全局/簇池拆分与每帧 compute 分簇 pass 全部接入；强制开启时两端均打印 `Forward+: on (forced on) | clustered 3/256 (0 dropped) | global 0/8`，簇 pass CPU 提交均值 0.028 ms（Vulkan）/0.045 ms（D3D12），默认路径 76 份旧产物与 12 条历史像素臂逐字节不变，产物 84 份/42 变体、SPIR-V 期望表 44 行；机制见架构 §5.42、偏离见 §12 第 51 条；P3-0 文档冻结、P3-1 夹具资产、P3-2 探针相机/单测、P3-3 运行臂/性能/稳定性与 P3-4/P3-5 门禁/快照/收口已于 2026-10-31 完成（4 份 GLB 落地，资产普查 156 份 / 21,145,612 B；探针用户位姿分支落地，溢出臂 `--camera-zoom 10` 两后端均为 10 overflow / 10 saturated / 0 mismatch，全局池 8 截断单测通过；12 条历史像素臂 12/12 逐字节不变，8 灯孪生两后端逐字节相同，256 灯 showcase `clustered 256/256`，OIT/蒙皮/morph、透射、`--msaa 1` 与 resize 冒烟均通过，1080p 4× 的 benchmark GPU 中位 2.68/2.15 ms、cluster CPU 中位 0.079/0.044 ms），最终快照 88 行 + delta 8 行，门禁 `out/m6-01-verify.sh` 六段全绿、末行 `M6-01 verify: PASS`；收口后补做的 P3-6 预热评估确认 FP 家族首次激活的 1–2 s 是驱动编译并缓存管线的一次性成本（热缓存中位 21.67/12.51 ms、进程墙钟无 FP 惩罚），预热未实现、登记为启动期成本（`out/m6-01-prewarm-eval/`，见 release-notes「未做 / 下一步」）。**2026-11-01 追加**：libmr C ABI 的九项参数已由作者拍板，契约与 3 函数 spike 范围冻结为清单条目 M7-00，场景组合（M7）、ABI 全表面（M8）、确定性（M9）、物理（M10）与内容管线（M12+）只做路线登记；**这些都是设计冻结、未实施**，本轮零代码与零构建改动，机制见架构 §5.43、约束见 §12 第 52 条。（**同日 2026-11-01 S1 落地追加**：M7-00 的拆分 S1 已在同日被授权实施——公开头 `include/mr/mr.h` 与配置期生成的 `include/mr/mr_version.h`、门面 `src/api/capi.cpp`、C11 spike 宿主 `sample/api/host.c` 加 `CMakeLists.txt` 的 `libmr` SHARED 段构成新增面，产出 `out/build/x64-<cfg>/abi/mr.dll` + 导入库 + `mr_api_host.exe`；`mr.exe`、`mr_core`、5 个测试目标、着色器产物、包体与三个检查器口径都没变，`bin/` 仍是零 DLL。M7 场景组合及其后里程碑仍为零实施。）（**2026-11-01 M7-00 S2 追加**：`tests/test_capi.c`（C11，只 include 公开头、只链导入库）成为第 6 个 CTest 项 `mr_capi`，`CMakeLists.txt` 配置期派生 `api-manifest.txt`，新 `tools/check_capi.py` 只用标准库核对「清单 ↔ 公开头声明 ↔ 真 `mr.dll` 导出表」与前缀/修饰名/SDL 跨界/公开头纯 ASCII，两配置普查都 PASS；`add_test(` 由 5 抬到 6（release-notes「单元测试」行与 CI 注释同批重钉），CTest `6/6`、`bin/` 仍零 DLL、着色器 census 与包体白名单不变，`mr.exe` 仍是唯一交付入口。S3 的 `src/app` → `sample/app` 迁移、S4 的 ctypes 与像素等价臂仍未开工，M7 场景组合及其后里程碑仍为零实施。）（**2026-11-01 M7-00 S3 追加**：拆分 S3 已按作者指令「继续推进 S3」落地——CLI 从 `src/app/` 整体迁到 `sample/app/`，两份文件逐字节不变（`main.cpp` 85,298 B、sha256 `9e69023e…`；`mr.rc.in` 1,226 B、sha256 `ac4bf19c…`），`src/app/` 目录已不存在；`CMakeLists.txt` 只动两行（`:321` 的 `add_executable(mr sample/app/main.cpp)`、`:335` 的 `configure_file` 指到 `sample/app/mr.rc.in`），6 份直读旧路径的门禁各改一行（`out/m4-03-verify.sh:58`、`m5-03-verify.sh:81`、`m5-04-verify.sh:81`、`m5-05-verify.sh:68`、`m5-06-verify.sh:73`、`m6-01-verify.sh:69`），行号一条没动。exe 名、PE 资源、console 子系统与启动行 `mr 0.1.0 | SDL 3.4.14 (vcpkg)` 字节不变；两配置干净构建 exit 0、`warning lines=0`、CTest `6/6`、census `42 .dxil / 42 .spv / 84` 产物 0 变化、`bin/` 仍零 DLL、`abi/` 六条目不变，迁移前后 exe 只差 6（Release）/ 10（Debug）个字节且逐字节归因于每次链接的 TimeDateStamp 与 PDB Age；可跑的那份 `out/m6-01-verify.sh` 收口时整跑并 PASS（六段全绿、12 条历史像素臂逐条 `identical`、`out/m7-00-s3-m601-gate.log`），内嵌链仍未整跑。S4 的 ctypes 臂与像素等价臂仍未开工，M7 场景组合及其后里程碑仍为零实施。）（**2026-11-01 M6-02 与 M7-00 S4 落地追加**：同日作者指令「授权 M6-01 和 S4，刷新最终断言」把上面两句都翻篇了，本段从这句起是 S3 那一轮的实况。**M6-02 历史门禁口径迁移**：表 1 冻结的 7 份门禁（`m4-03`/`m5-03`/`m5-04`/`m5-05`/`m5-06`/`m3-11`/`m3-10`）重钉到现役累积快照 `out/m6-01-shader-md5.txt`——实测 55 条语义行改动（产物分母 38→42、SPIR-V 表 40→44、快照查找改指 m6-01、判据输出措辞跟随现役；即表 1 冻结的 53 条再加两条为守住 era 纯度而显式写死的 `newest = load(...)`）加 19 个「M6-02 supersession:」注释块，逐字节比对与 12 条像素臂的 `cmp` 一条没删、历史快照与归档日志一字节没动；**重跑达成 6/6**（`m5-03` 4m04.640s、`m5-04` 3m10.181s、`m5-05` 2m41.951s、`m5-06` 3m24.824s、`m4-03` 第 4 跑 13m04.777s、`m1-08` 第 2 跑 10m04.173s，每份末行 `MNN verify: PASS` 且 `.exit` = 0），内嵌链 `m3-04-stability` → `m0-close` → `m3-11` → `m3-10` 整跑通过、六条冻结 720p 基线逐条 `identical`、长稳臂 `soak-swap exit=0 validation-errors=0 swaps=4 hits=2`。三处为跑绿而纠正的门禁侧缺陷（`out/m0-close-verify.sh` 的 DXIL 分母 38→42、`out/m4-09-pin-check.py` 的豁免元组补 `m6-`/`m7-`、`out/m1-08-verify.sh` 的 scale 臂 `--frames 1000`→`1600` 以消除冷缓存丢行的竞态）与三次红跑逐条登记在 `out/m6-02-gate-summary.txt`，日志在 `out/m6-02-rerun/`。**M7-00 S4**：按清单表 6 的追加面落地——`MrDesc` 尾部新增 `const char* shader_dir`（`MR_DESC_V0_SIZE` 52、v0 `sizeof` 56、`MR_DESC_LATEST_SIZE` 64、`shader_dir` 在偏移 56），`src/api/capi.cpp` 的判据由 `sizeof` 换成 v0 跨度并单独守卫 `shader_dir` 的可读性；第 5 个导出 `mr_capture(renderer, path)` 只做一次 `captureScreenshot` 转发，`api-manifest.txt` 5 行、符号普查两配置 `manifest=5 header=5 exported=5 missing=0 extra=0 decorated=0 sdl=0` PASS；新 `tools/abi_ctypes.py`（纯标准库）跑 v0 与全字段两臂——51 字节的描述符被那句既有文案拒绝、56 字节的 v0 对象通过尺寸判据且 `0xDD` 毒尾从未被读、全字段臂 40 帧出图且 `GPU resource ledger: 0 live`；像素等价三臂（CLI 参考 `--exposure 1.00` / `sample/api` C 宿主 / ctypes 宿主）的 BMP 逐字节相同（`md5 1c64137abbcf4ceec2f123a71891f475`，每份 3,686,538 B），反向对照 `--exposure 1.10` 如期不同；新门禁 `out/m7-00-verify.sh` 七段末行 `M7-00 verify: PASS`、退出码 0（`out/m7-00-verify.log`）。发布包仍是 134 文件零导出 C 符号、`bin/` 仍零 DLL、`mr.exe` 仍是唯一交付入口；M7 场景组合及其后里程碑仍是零实施。）（**2026-11-02 M6-04 落地追加**：作者指令「同意分层走 M6-04，tier 键就用贴图数量」→「继续实施」把材质采样器按需分层落地。新增 `shaders/scene_mat0.slang` / `scene_mat1.slang` 两条窄档片元入口——每条只有 `#define MR_MAT_SLOTS 0|1` 加一句 `#include "scene.slang"`，`scene.slang` 一字未动；共享的 `shaders/include/scene_shade.slang` 用 12 级 `MR_HAS_<MAP>` 阶梯（24 行 `#define`）包住 18 处材质采样点，并把 shadow map 与三张 IBL 视图按档密集重编号（无贴图 → `t0..t3`、仅 baseColor → `t0..t4`、全档仍 `t12..t15`）——SDL_gpu 按最高声明槽收费，重编号才是真正腾出位置的那一步，`MAX_TEXTURE_SAMPLERS_PER_STAGE == 16` 这个硬上限一个字节没动。CPU 侧 `MaterialTier{Full=0,BaseColor=1,None=2}`、片元采样器 16/5/4、管线槽 32 核心 + 16 窄档不透明 + 32 Forward+ = **80**（旧 64、旧索引语义不变）；窄档只在 `--material-tier`（**默认 OFF**）下生效，且只对 legacy 家族的不透明绘制分层（Forward+ 家族、BLEND/OIT/透射不分层），tier 键取「已绑定材质贴图的**前缀**长度」，所以稀疏引用多张跳号贴图的 27 个材质仍走全 12 槽档；Forward+ 那条家族不分层却仍预建了 4 条用不到的窄档管线，`Pipelines created: 6 → 10`，如实登记。着色器变体 42→**44**、产物 84→**88**（44 `.dxil` + 44 `.spv`），累积快照 `out/m6-04-shader-md5.txt` 是 **92 行 = 88 份现役 + 4 行退役 `ibl_env`**，其中 pre-M6-04 的 84 行逐字节不变、只有 4 份新产物（`out/m6-04-shader-delta.txt` 4 行），SPIR-V 期望表 `out/m4-01-spv-expected.txt` 40→**46** 行，Metal 前端代理 **40 of 44** 份源直编。**像素判据**：12 条历史像素臂逐字节不变，开关对照 13 对 / 18 份 BMP 逐字节相同。新门禁 `out/m6-04-verify.sh` 十二段末行 `M6-04 verify: PASS`，另外 8 份历史门禁按新分母重钉后重跑 **8/8**（合计 46m20.069s；一次 `m1-08` 长稳臂红是既有编排竞态、判据未重钉，逐条在 `out/m6-04-gate-summary.txt`）；启动期跨度只记录不设预算（同会话中位 102.02→103.77 ms / 155.39→160.71 ms）。机制见架构 §5.45、偏离见 §12 第 54 条、验收见清单「M6-04 材质采样器按需分层」。）（**2026-11-02 M6-03 落地追加**：作者指令「开始实施代码」把设计冻结的屏幕空间环境光遮蔽落地。新增三份着色器源——`shaders/prepass.slang`（只含片元的深度-法线 G-buffer，复用场景顶点阶段，RGBA16F + 一张只写不采样的 D32）、`shaders/ssao.slang`（16 抽样的黄金角半球、用 `Load` 而非 `Sample`、8×8 线程组、smoothstep 距离判定与随距离放缩的 bias）与 `shaders/ao_blur.slang`（4×4 盒式、头部四个 float 占 0..3、把 intensity 折进 `lerp(1, mean, intensity)`），再加六份 AO 片元孪生（scene / OIT / 透射各一份 legacy 与一份 Forward+）；AO 交给片元的是**一份 storage buffer 而不是采样器**——legacy 在 `t16, space2`、Forward+ 在 `t20, space2`（SDL 片元 storage 槽 0 / 4），所以 16 采样器上限一分没花，scene/OIT/透射三族在 AO 开启后仍是 16/16。管线槽 80 → **144**（32 核心 + 16 窄档不透明 + 32 Forward+ + 32 AO legacy + 32 AO Forward+），启动期新增 `AO pipelines created: 2 prepass, 2 compute`，每帧新增两张全分辨率流式缓冲、合计 `17.58 MiB/frame`（2 帧 35.16 MiB）。CLI 新增 `--ssao`（**默认 OFF**）、`--no-ssao`、`--ssao-intensity V`（0–1，默认 1）、`--ssao-radius V`（0.01–10，默认 0.5）与 `--debug-view ao`；关闭时对既有输出逐字节不变，`--ssao` 与 `--material-tier` 互斥（AO 片元阶段只存在于全 12 图档：编译期 `#error`、CPU 侧把不透明批次钉回 Full、CLI 侧 warning 三处都拦）。着色器变体 44 → **53**（prepass 不产出顶点条目）、产物 88 → **106**、累积快照 `out/m6-03-shader-md5.txt` **110 行**（106 现役 + 4 行退役 `ibl_env`，其中 pre-M6-04 的 84 行仍逐字节不变、delta 18 行新产物 + 3 行注释）、SPIR-V 期望表 46 → **55** 行、Metal 前端代理 **49 of 53**。**像素判据**：12 条历史像素臂（Vulkan/D3D12 各六）逐字节不变，`--no-ssao` 逃逸臂在六条 Vulkan 臂上既等于冻结基线又与不带开关的运行逐字节相同；16 臂开关矩阵（两后端 × MSAA 4/1 × legacy/FP × 是否含透射）全部退出 0；四对 intensity 对照 `i0` 逐字节等于 AO 关闭、`i1` 必然不同，且两侧都报 `scene pipelines 6 → 12`；两个越界 CLI 臂各退出 1。默认参数下 AO 对画面的改动是 vk 1.86 %（17,184/921,600 px）/ D3D12 17,187 px、逐通道最大差 287，AO 调试视图均值 138.64、p05 71、p95 255、207 个灰阶。性能只记编码跨度、不设新预算（`--pass-timings` 是 CPU 侧分段，GPU 侧 SDL_gpu 无 timestamp query）：`pbr_showcase` 中位 prepass 0.000→0.318 ms、AO 0.000→0.169 ms，`scale_block` 中位 0.000→0.518 / 0.000→0.131 ms，M3-10 的 ≤4.0 ms 预算一条没动；Debug 120 帧长臂账本 `0 live … created 271, released 271, peak 132`，带 `--ssao` 的 resize/最大化/最小化/还原冒烟 9 次重建。新门禁 `out/m6-03-verify.sh` 十七段末行 `M6-03 verify: PASS`，9 份历史与链式门禁按新分母（53/106/110/55）重钉后重跑 **9/9** PASS（合计 53m37.708s，加新门禁 58m40.275s；四次红跑逐条登记在 `out/m6-03-gate-summary.txt`，日志在 `out/m6-03-rerun/`）。机制见架构 §5.46、偏离见 §12 第 55 条、验收见清单「M6-03 屏幕空间环境光遮蔽」。**M7 场景组合及其后里程碑仍是零实施。**）

![M1 showcase](docs/images/m1-showcase.png)

![M2 directional shadows](docs/images/m2-shadows.png)

| Shadow map depth view | Light frustum + scene bounds |
| --- | --- |
| ![Shadow map debug](docs/images/m2-shadow-map-debug.png) | ![Shadow frustum debug](docs/images/m2-shadow-frustum-debug.png) |

### M2-03 IBL 对比

| IBL（split-sum） | `--no-ibl`（半球环境光回退） |
| --- | --- |
| ![IBL](docs/images/m2-03-ibl.png) | ![No IBL](docs/images/m2-03-no-ibl.png) |

金属球与粗糙度梯度特写（1080p）：

![IBL spheres](docs/images/m2-03-ibl-spheres.png)

### M2-04 天空立方图

背景不再逐像素解析求值，而是采样启动时生成的天空立方图——与 IBL 辐照度/预过滤同源：

![Cubemap sky](docs/images/m2-04-sky.png)

镜面球反射中的地平线带与背景同高、随粗糙度变宽（1080p 裁切）：

![Cubemap sky spheres](docs/images/m2-04-sky-spheres.png)

### M2-05 实例化合批

`assets/models/instance_showcase.glb` 有 51 个绘制项但只有 7 段几何——同 mesh+材质的节点以实例流合并，实测 batches 12、draws 14（`--no-instancing` 下为 51/53），画面与逐绘制路径逐字节一致：

![Instanced showcase](docs/images/m2-05-instancing.png)

同一场景的 shadow map 深度视图（6 次 draw 覆盖 45 个投射实例），确认实例变换在光空间落位正确：

![Instanced shadow casters](docs/images/m2-05-shadow-instances.png)

### M2-06 逐像素半透明合成（OIT）

`assets/models/transparency_showcase.glb` 把「物体级排序修不了」的三种情形放进一个场景：两个球壳融进**同一个 primitive** 自相交、蓝/琥珀两球互相穿插、5 层玻璃面板堆叠。默认路径以加权混合 OIT 逐像素累加，`--no-oit` 为物体级远到近排序：

![OIT transparency showcase](docs/images/m2-06-oit.png)

左：OIT；右：`--no-oit`。同一 primitive 的自相交没有物体序可用，穿插对也没有全序，因此右图在重叠带仍保留绘制顺序造成的硬边：

![Self-intersection and interpenetration A/B](docs/images/m2-06-intersect.png)

透明与阴影通道兼容：BLEND 不投射阴影，但透明表面自身照常采样阴影图，地面阴影透过玻璃可读。左：阴影开；右：`--no-shadows`：

![Shadow visible through glass](docs/images/m2-06-shadow-through-glass.png)

### M2-07 点光/聚光

`assets/models/lights_showcase.glb` 在方向光之外加入 spot 与冷暖两盏点光，地面上的球列展示 `1/d²` 衰减。第一个 directional 取代内置太阳并拥有唯一阴影；`--no-gltf-lights` 完全退回内置太阳，`--light-scale` 用于校准导入强度：

![Punctual lights showcase](docs/images/m2-07-lights.png)

`light_probe.glb` 把「16 cd @2 m / 4 cd @1 m / 4 cd spot @1 m」摆在等照度位置，三个同材质平面的中心亮度应当一致（曝光 1.1 下同通道跨 pad 差 ≤2.1/255；下图为曝光 0.5）：

![Punctual light energy probe](docs/images/m2-07-probe.png)

### M2-08 材质扩展

`assets/models/material_extensions_showcase.glb` 在同一个场景里组合了带 UV 变换的贴图球（baseColor + normal）、水平放置的 MASK 板，以及 `emissiveFactor 0.25 × emissiveStrength 4` 的自发光球。五个材质贴图槽各自支持 `offset`/`rotation`/`scale`，阴影通道复用变换后的 baseColor UV，使 MASK 轮廓的投影与主通道一致：

![Material extensions showcase](docs/images/m2-08-material-extensions.png)

MASK 板的阴影图：镂空条纹随 UV 变换，而不是完整矩形：

![Transformed MASK shadow](docs/images/m2-08-shadow-mask.png)

### M2-09 MSAA 离屏解析

默认 4× MSAA：主 HDR 通道与 OIT 累加通道在 `RGBA16F`/`D32_FLOAT`/`R16G16_FLOAT` 多采样目标上光栅化，通道结束 resolve 到 1× 目标，tonemap 与截图链路不变。`--msaa 1` 关闭所有多采样资源，输出与 M2-08 基线逐字节一致：

![MSAA 1x vs 4x](docs/images/m2-09-msaa-compare.png)

2×2 对比：上排不透明球体/地面网格，下排 OIT 玻璃球边缘；左 1×、右 4×。差异只出现在高对比几何/透明边缘，画面内部不变；4K 填充受限场景从 1× 107.7 FPS 降到 4× 87.3 FPS（约 −19%）。

### M2-10 性能与回归

新增 `benchmark_showcase.glb`：48 个实例立方体、5 种材质球、4 层 OIT 玻璃、MASK 卡、3 个遮挡块、6 盏灯（1 directional + 3 point + 2 spot）与方向光阴影，共 62 primitive / 10 材质，单帧 draws 12 / shadow draws 9 / batches 10：

![Benchmark showcase](docs/images/m2-10-benchmark.png)

`--benchmark` 在预热后输出单行摘要：CPU（`renderFrame` 全程，含 2 帧在飞槽位 fence 背压）、record（录制 + tonemap + 提交）、GPU 提交跨度（提交后等待该帧 fence，串行化；SDL 3.4.14 无 timestamp API，不是逐 pass 时间）与墙钟的 mean/median/p95/max，以及 draws/batches/instances/visible/culled。参考硬件（i7-9750H / 23.9 GiB / GTX 1650 4 GiB）上 1080p 4× 墙钟中位数 2.72 ms（368 FPS），GPU 提交跨度中位数 0.45 ms，低于 4.0 ms 预算；全部 M2-09 720p 像素基线与开关对照无回退。`--camera-yaw/pitch/zoom` 可脚本化取景，`--camera-zoom 0.3` 的剔除样本为 visible 46 / culled 16、draws 12→7。

### M3-01 节点动画

`assets/models/animation_showcase.glb` 用父节点绕 Y 轨道旋转带子立方体、CUBICSPLINE 抛跳球、STEP 缩放盒、倾斜旋转板和动画暖点光覆盖三类插值与节点层级。`--animation` 选择 clip、`--animation-time` 指定姿态；`--screenshot` 自动暂停在初始时间，因此 t=0 与 `--no-animation` 逐字节一致：

![Node animation at t=0, 0.75 and 1.5 s](docs/images/m3-01-animation.png)

左到右：t=0 默认姿态；t=0.75 s 轨道已转、球上升、STEP 盒仍保持左键缩放；t=1.5 s 抛跳到 2.3 m 峰值、点光随节点上移，地面光斑随之移动。完整周期 t=6 与静态姿态逐字节一致，loop 下 t=7 与 t=1 一致。

### M3-02 GPU 蒙皮

`assets/models/skinning_showcase.glb` 有两条各 4 关节的柱（青/铜，各自 skin 与 inverseBindMatrices）、静态地面与石柱，以及一个挂在青柱末端关节下的非蒙皮标记。GPU 线性混合蒙皮按 `world(joint) × inverseBind` 混合最多 4 个影响，逐关节影响包围盒随姿态更新用于剔除与阴影，非蒙皮标记仍随关节变换：

![GPU skinning at t=0, t=1.5 and --no-skinning](docs/images/m3-02-skinning.png)

左：t=0 绑定姿态；中：t=1.5 s 两根柱向外弯曲，法线、阴影与标记跟随；右：`--no-skinning` 下同一时间点保持直柱绑定姿态（标记仍跟随关节）。t=0 与 `--no-animation`、`--no-skinning` t=0 均逐字节一致；六份既有 720p 基线不变。

### M3-03 变形目标

`assets/models/morph_showcase.glb` 有 6 段带加法 morph 增量的几何（2+2+4+4+2+1 = 15 个声明目标，其中一段故意给第一个目标一个非法 accessor）、静态地面与石柱，以及一根既蒙皮又变形的柱；一个 3 s clip 用 6 条 `weights` 通道加 2 条关节旋转通道驱动它：

![Morph targets at t=0, t=1.5 and t=2.25](docs/images/m3-03-morph.png)

左：t=0 全部权重为 0，与 `--no-morph`、`--no-animation` 逐字节一致；中：t=1.5 s 单个目标满权，球被压扁/拉长；右：t=2.25 s 多目标混合（该切片权重和 > 1，整片归一化），同一批球各自凸起、压扁，蒙皮柱同时弯曲与鼓胀，法线随增量重归一化。地面与不带 morph 的基元在三帧中不变。

### M3-04 异步加载与运行期替换

解码搬到 worker 线程、GPU 上传按预算分帧，加载不再冻结画面。`assets/models/load_stress.glb`（9.13 MB，205,380 顶点 / 1,181,958 索引 / 5 张 1–2 K 贴图，145.98 MiB 上传、97 个作业）用来把这件事量出来——先加载一个小模型，再在第 2 帧入队它：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\minimal_cube.glb --frames 200 --novsync --load-during 2=assets/models/load_stress.glb
out\build\x64-release\bin\mr.exe --model assets\models\load_stress.glb --benchmark --frames 400 --novsync
```

默认（每帧 8 MiB / 4 ms）下解码 250–450 ms 期间主循环仍跑 231–270 FPS，上传摊到 121–147 帧、最重一帧提交 16.00 MiB / ≤29.5 ms；把两个预算都放到极大（`--load-budget 100000 --load-slice 500`）做对照，同一资产变成 2 帧窗口但单帧 87.31 MiB / 318–359 ms。换入本身 17.92–22.53 ms，其中「等待 fence」恒为 0.00 ms。23 个截图用例的异步与 `--no-async-load` 路径**逐字节一致**。

### M3-05 GPU mip

mip 链改由计算着色器生成：`mip_filter` 对上一级做 2×2 盒式平均（法线贴图重归一化）写入 scratch，`mip_copy` 再用全屏三角形逐 texel 拷进目标 mip，sRGB 编码由 RTV 完成。默认路径即 GPU mip，`--no-gpu-mip` 回到 M3-04 的 CPU 链用于逐字节对照与退路；`--mip-probe` 用六个合成用例逐级对比两条链（max ≤2、mean ≤0.10，重复生成逐字节一致）后退出：

```bat
out\build\x64-release\bin\mr.exe --mip-probe
out\build\x64-release\bin\mr.exe --model assets\models\minimal_cube.glb --frames 200 --novsync --load-during 2=assets/models/load_stress.glb
```

`load_stress.glb` 的上传窗口从 121–147 帧降到 **11 帧**：8 个视图从 92.00 MiB 暂存生成 30.67 MiB 的 85 个 mip 级，上传帧 CPU max 从 14.7–29.5 ms 降到 8.58–9.64 ms，残余成本是 level 0 的 16 MiB 原子拷贝。GPU mip 下 23 个截图用例的异步与 `--no-async-load` **逐字节一致**；GPU 与 `--no-gpu-mip` 的对照中 16 例逐字节相同，其余最大 mean 0.0109（`load_stress`，无通道差 >2）。1080p 4× 墙钟 2.58–2.71 ms，与 M2-10 冻结的 2.72 ms 持平。着色器新增 3 个入口/6 份产物（28 入口/56 文件），既有 21 个 DXIL 全部不变。

### M3-06 KTX2/BasisU

`KHR_texture_basisu` 的 KTX2 在 worker 线程直接读入：BasisU（UASTC/ETC1S）经 libktx 转码为 BC7，原生 RGBA8 KTX2 取 level 0，完整 mip 链随纹理一次上传、不再走 `mip_filter`；缺级 BasisU 退回 RGBA8 level 0 并 warning，由现有链重生成。坏文件与不支持的格式报出格式名，纹理按核心 `source` 回退。纹理颜色空间仍由材质槽位决定，不看 KTX2 自带的 sRGB 标记。`--no-ktx2` 强制所有可转码 KTX2 走 RGBA8 + 生成链，用于画质 A/B、排障与退路：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --no-ktx2
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase_png.glb
```

![KTX2 showcase](docs/images/m3-06-ktx2.png)

`ktx2_showcase.glb` 有 5 张 KTX2：UASTC sRGB albedo、UASTC 线性 normal、ETC1S 线性 ORM、ETC1S sRGB emissive，以及与 PNG 同像素的 16² RGBA8 孪生；每张 KTX2 旁都有同像素 PNG 回退，共 5 张纹理 / 6 primitive / 6 材质。换入日志 `KTX2: 5 image(s) | 0.01 MiB BC7 | 0.05 MiB RGBA8 equivalent | T ms transcode`；压缩链上传 30 个作业 / 0.71 MiB 驻留，`--no-ktx2` 为 12 作业 / 0.75 MiB。`ktx2_showcase_png.glb`（第 5 张纹理换回同像素 PNG）与全 KTX2 场景 **逐字节一致**，异步与 `--no-async-load` **逐字节一致**；KTX2 与 `--no-ktx2` 最大差 51、mean 0.0056、5191 px（0.563%，28 个通道 >8）。首次转码 Release 25.1–37.0 ms、Debug 107–131 ms，同进程第二次 0.91 ms（libktx/BasisU 一次性初始化）。六份 720p 基线与全部 28 个着色器入口/56 份产物不变；1080p 4× 基准墙钟 2.61–2.77 ms、GPU 提交跨度中位数 1.32–1.48 ms，与 M3-05 的 2.58–2.71 ms 持平。

### M3-07 Draco 几何压缩

`KHR_draco_mesh_compression` 由自有模块 `src/asset/draco.{h,cpp}` 在 worker 线程内解码：按扩展 `attributes` 的 uniqueId 取 Draco 属性，用 `ConvertValue` 写成 accessor 声明的 `componentType`，索引统一转 uint32，再追加为合成 bufferView 并改写原 accessor 的 `bufferView`/`byteOffset`/`count`——后续 `AccessorDecoder`、蒙皮/morph 与渲染路径完全不变。只接受带 indices 的 TRIANGLES、不得带 morph targets；坏位流、越界 bufferView、缺属性/索引或非三角形都使整份加载失败并带 `mesh[i] primitive[j]`。`--no-draco` 对任何压缩 primitive 直接失败，提示去掉开关或导出未压缩几何：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase_raw.glb
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb --no-draco
```

![Draco showcase](docs/images/m3-07-draco.png)

`draco_showcase.glb` 为 612,100 B（18,749 顶点 / 110,634 索引 / 4 primitive / 3 材质：高模球 192×96、共享球节点、立方体与地面，其中 3 个 primitive 使用 Draco），同数据未压缩孪生 `draco_showcase_raw.glb` 为 824,408 B（压缩版小 25.8%）。无损编码（量化位宽 0）下属性值逐位精确，但 Draco 会重排点/面并旋转三角形角点，索引流本身不同；测试以规范化三角形集合等价为判据。Draco 与 raw 孪生、异步与 `--no-async-load` 的 720p 截图均**逐字节一致**；换入日志 `Draco: 3 primitive(s) | 595.24 KiB compressed -> 801.99 KiB decoded | 13.52 ms decode`。Release 导入 31.34 ms（raw 9.30 ms），Debug 解码 346–583 ms；GPU 上传 2.14 MiB 与 raw 相同。六份 720p 基线与 56/56 着色器产物不变；1080p 4× 的 Draco 1.94 ms vs raw 2.02 ms，差异在会话噪声内。8 套 Debug `--gpu-debug` 稳定性用例（替换/突发/6 次 churn/坏资产/`--no-draco`）0 验证错误，每次换入的等待销毁组恒为 0。

### M3-08 后处理

默认开启的两段后处理夹在色调映射两侧：Bloom 在线性 HDR 上做软膝阈值 + 6 级半分辨率金字塔（半分辨率 prefilter → 5 次 13-tap 降采样 → 5 次 9-tap tent 升采样，加性原地写回上一级），合成不新增全屏 pass，折进 tonemap 变成 `ACES((hdr + intensity · bloom) · exposure)`；FXAA 在 tonemap 之后作用于 sRGB 编码的 LDR 离屏目标。阈值以「屏幕上的白」为单位、取曝光之后的亮度，所以与 `--exposure`/`--light-scale` 无关；透明几何的 OIT resolve 抽成 `shaders/include/oit_resolve.slang` 后由 prefilter 与 tonemap 共用，两处看到的是同一张合成画面：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --screenshot out\post.bmp
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --screenshot out\nopost.bmp --no-bloom --no-fxaa
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --screenshot out\bloom.bmp --no-fxaa
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --screenshot out\fxaa.bmp --no-bloom
```

![后处理 Bloom 与 FXAA](docs/images/m3-08-post.png)

默认阈值 1.0、软膝 `0.6 × threshold`、合成强度 0.10。`out/m3-08-postdiff.sh` 的单项量化：仅开 Bloom 时 `pbr_showcase` 有 254,307 px（27.594%）变化、单通道最大 107、mean 0.4045，`lights` 290,748 px（31.548%、最大 218）——差异铺在太阳盘、自发光与金属高光周围；仅开 FXAA 时 `pbr` 只变 29,135 px（3.161%）但 30,668 个通道 >8、最大 143，`transparency` 28,759 px（3.121%），差异集中在几何与透明卡片边缘。两者合并的 23 用例矩阵变化 18.2–44.4%、mean 0.1331–0.6863。判据侧：`--no-bloom --no-fxaa` 的 23 个用例与 M3-07 状态**逐字节一致**，六份冻结 720p 基线全部不变，后处理开启时同一命令重复截图逐字节一致，23 用例异步与 `--no-async-load` 亦逐字节一致。着色器 28 入口/56 产物 → 36/72，既有产物中只有 `tonemap.frag` 的 DXIL 与 SPIR-V 变化。1080p 4×、480 帧、同会话 4 档 × 3 轮：draws 12 → 24（Bloom 链 +11、FXAA +1），GPU 提交跨度中位数 0.67–1.74 ms、12 次运行全部在 4.0 ms 预算内，墙钟 2.66–3.23 ms；档位间差异落在同档跨轮漂移内。显存代价是每帧槽 720p 5.87 MiB、1080p 13.18 MiB（金字塔 + LDR 目标，两帧在飞翻倍）。Debug `--gpu-debug` 的 7 个后处理组合用例与 7 次换入 0 验证错误、等待销毁组恒为 0；`mr_render` 新增 CPU 参考函数覆盖金字塔尺寸、软膝权重与 FXAA 亮度/方向。逐值见架构 §5.22/§10.9 与清单 M3-08 快照。

### M3-09 多级 LOD 与剔除

`MSFT_lod` 的 node 级链（`extensions.MSFT_lod.ids` 挂在 LOD0 节点，阈值取 `extras.MSFT_screencoverage`）导入后，每个图元被打上所属链与级别；绘制列表每帧按屏幕覆盖误差选一级，整条链低于最远阈值时直接不画。误差用 `coverage = radius / (distance · tan(fovY/2))`，`radius` 是链的级别 0 世界 AABB 求并后的包围球半径，所以 16:9 下 720p 与 1080p 选到同一阶梯（4:3 不是）。选级无状态、不读上一帧，因此重复截图与异步/同步加载逐字节一致：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\lod_showcase.glb --screenshot out\lod.bmp
out\build\x64-release\bin\mr.exe --model assets\models\lod_showcase.glb --screenshot out\nolod.bmp --no-lod
out\build\x64-release\bin\mr.exe --model assets\models\lod_showcase.glb --screenshot out\debug.bmp --lod-debug
out\build\x64-release\bin\mr.exe --hidden --model assets\models\lod_showcase.glb --cull-probe
```

![多级 LOD 与剔除](docs/images/m3-09-lod.png)

`lod_showcase.glb` 有 12 条链 × 3 级（每级 2304/576/144 三角、合计 36 个打标图元、全 LOD0 为 27,650 三角），链 0/1/2 分别带 MASK、BLEND 双面与普通双面材质，链 3 挂在 6 s 转盘动画上，链 4 故意不写 `extras` 用默认阶梯，其余为不透明。默认机位日志 `lod 3/2/4/0 | lod culled 27 | tris 8642 of 27650`——画的是全 LOD0 的 31.3 %，draws 27→24、shadow draws 12→9、batches 与 instances 13→10。距离扫描 9 档 + `--lod-max-level` 3 档：贴近时 `lod 8/2/0/0` 画 19,586，`--camera-zoom 8` 只剩链 4 的 LOD2（144 三角 + 地面 2）——它的末端下界是默认阶梯的 0.01，比作者链的 0.0985 低一个量级，所以最后才消失。判据侧：`--no-lod` 与全 LOD0 孪生资产 `lod_showcase_lod0.glb` **逐字节一致**（3,686,538 B），16 用例异步与 `--no-async-load` 逐字节一致，M3-08 的 23 用例矩阵 23/23 不变，`各级绘制 + lod culled + 视锥剔除 == 打标图元数` 在 18 份带链日志成立。像素代价：默认选级 vs 全 LOD0 只差 16,722 px（1.814 %、单通道最大 146），贴近档 36.174 %。剔除探针 `--cull-probe` 在 8 个臂 × 20 个位姿上与 CPU 绘制列表逐图元打包字相等、errors=0。性能（1080p 4×、600 帧、15 次运行）GPU 提交跨度中位数 1.29–1.75 ms 全部在 4.0 ms 预算内，但链场景的三臂区间互相覆盖：**省下的是三角形统计量，不是这台机器上的毫秒**。着色器 37 入口/74 产物，只新增 `cull.compute`，`out/m3-09-shader-md5.txt` 的 78 项对 M3-08 的 76 项快照 0 项变化。逐值见架构 §5.23/§10.10 与清单 M3-09 快照。

### M3-10 大场景基准与长稳

`assets/models/scale_block.glb` 是自产的 60 m 街区块（1,202,284 B、13 材质、6 张图、8 盏 `KHR_lights_punctual` 点光），普查 **4,208 节点 / 4,203 图元 / 542 条 `MSFT_lod` 链 × 3 级 / 3,119 实例 + 3,023 阴影实例 / LOD0 820,966 三角形**。`--benchmark-poses 8` 在同一进程内遍历 8 个确定性位姿（yaw 均分 360°、偶数位俯瞰、奇数位街面近景），逐位姿打印一行并在末尾汇总中位/最差；`--heartbeat N` 每 N 帧打印帧数/墙钟/待销毁组/draw 普查与常驻显存账本：

```bat
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --screenshot out\scale.bmp
out\build\x64-release\bin\mr.exe --hidden --novsync --width 1920 --height 1080 --msaa 4 ^
  --model assets\models\scale_block.glb --benchmark --benchmark-poses 8 --frames 480 ^
  --animation-time 0 --animation-paused
out\build\x64-release\bin\mr.exe --hidden --novsync --width 1280 --height 720 --msaa 4 ^
  --model assets\models\scale_block.glb --frames 165990 --heartbeat 5000
```

![大场景基准](docs/images/m3-10-scale.png)

主档 1080p 4× 的 8 位姿中位 GPU 提交跨度 3.28 ms、最差位姿 7.50 ms、单次最大 8.40 ms、墙钟中位 6.02 ms（166.1 FPS）、最差 9.88 ms，全部低于 16.7/33.3 ms 预算；街面位姿剔除 58.5–68.4 %、LOD 使三角形中位下降 64.1 %。低配档 720p 2× 的 GPU 中位 1.58 ms、墙钟 4.33 ms（231.2 FPS）。常驻显存 **524.31 MiB**（两帧在飞的目标占 458.79），首次就绪 131–159 ms（≤3.0 s）。13 臂开关矩阵把规模下每档功能的真实代价钉住：`--no-instancing` draws 49→3,133、`--no-oit` 49→144、`--no-lod` 三角形 166,854→820,966，`--msaa 1/2`、`--shadow-map-size 4096`、`--no-ibl`、后处理与加载开关的差值都在同会话 ±10 % 门禁里登记。像素侧 23 用例矩阵、六份历史基线、8 份规模基线、孪生门（`scale_block --no-lod` == `scale_block_lod0.glb`，截图 3,686,538 B 逐字节一致）、异步/同步与重复截图全部不变，着色器 78/78 产物不变。长稳在 720p 4× 下跑 **165,000 帧（目标 165,990）/ 634.1 s / 33 次心跳**：`retired groups 0`、常驻 254.79 MiB 恒定、RSS 漂移 −2.56 %、0 验证错误；Debug `--gpu-debug` 的 LOD 叠加与三次换入两臂同样 0 错误，CTest 4/4。逐值见架构 §5.24/§10.11 与清单 M3-10 快照，与冻结设计的偏离登记在架构 §12 第 32 条。

### M3-11 调试可视化

`--debug-view` 只有五个值，启动期固定、不做运行期热切换。`aabb` 给当前绘制列表里的每个可见图元画世界 AABB（与剔除同一份 bounds），按 LOD 级别着色（L0 绿 / L1 黄 / L2 青 / L3 品红 / 无链灰），每框 12 条边、24 个顶点；缓冲按 4,096 框容量分配（3.00 MiB/槽、两帧在飞 6.00 MiB），每帧只上传实际字节，被视锥剔除或被 LOD 丢弃的图元不在列表里，所以不会画出来。`frustum` 画首次就绪/换入时冻结的自动取景相机视锥（橙）与场景 AABB（青），共 2 框——之后 orbit 或 `--camera-*` 移开就能从外面看它；窗口 resize 与运行期相机移动不会重冻。`normals` 与 `material` 在 alpha discard 与法线贴图之后输出无光照结果，并在初始化时禁用 OIT/Bloom/FXAA，tonemap 跳过曝光/合成/ACES、只按目标格式做 sRGB，MSAA 保留。

```bat
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --debug-view aabb --screenshot out\aabb.bmp
out\build\x64-release\bin\mr.exe --model assets\models\scale_block.glb --debug-view frustum ^
  --camera-yaw 210 --camera-pitch 28 --camera-zoom 3 --screenshot out\frustum.bmp
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --debug-view normals --screenshot out\normals.bmp
out\build\x64-release\bin\mr.exe --model assets\models\pbr_showcase.glb --debug-view material --screenshot out\material.bmp
```

![调试可视化](docs/images/m3-11-debug.png)

实测（720p 4×、pinned 时间）：`pbr` 的 AABB 是 10 框 / 240 顶点；`scale_block` 自动机位 3,119 框 / 74,856 顶点、街面机位 1,368 框 / 32,832 顶点——都低于 4,096 上限。线框模式各多 1 个 draw（24→25），账本只有 AABB 多 6.00 MiB（`overlays`）；着色模式把 draws 从 24 降到 12、常驻从 251.10 降到 133.91 MiB，因为 OIT 与后处理目标不再分配。像素差相对默认：aabb 5.113 %、frustum 9.685 %、normals/material 都是 100 %（全部像素重新着色），normals vs material 14.488 %。默认 `none` 下 M3-10 的 23 用例、六份历史基线、八份规模基线与 LOD0 孪生门全部逐字节不变；78 份着色器产物只有 `scene.frag`/`oit.frag`/`tonemap.frag` 的 DXIL+SPV 六份变化。街面 AABB 的代价（720p 4×、48 帧、`--novsync` 三轮中位）是 CPU 2.23→3.29 ms、墙钟 5.29→6.40 ms（188.9→156.1 FPS）、+1 draw。逐值见架构 §5.25/§10.12 与清单 M3-11 快照。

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
ctest --preset x64-release
out\build\x64-release\bin\mr.exe --hidden --screenshot out\m1-release.bmp
out\build\x64-release\bin\mr.exe --model assets\models\benchmark_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4
out\build\x64-release\bin\mr.exe --model assets\models\animation_showcase.glb --animation showcase
out\build\x64-release\bin\mr.exe --model assets\models\animation_showcase.glb --screenshot out\anim-1.5s.bmp --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\skinning_showcase.glb --screenshot out\skin-1.5s.bmp --animation-time 1.5
out\build\x64-release\bin\mr.exe --model assets\models\skinning_showcase.glb --animation-time 1.5 --no-skinning
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --screenshot out\morph-2.25s.bmp --animation-time 2.25
out\build\x64-release\bin\mr.exe --model assets\models\morph_showcase.glb --animation-time 2.25 --no-morph
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --screenshot out\ktx2.bmp
out\build\x64-release\bin\mr.exe --model assets\models\ktx2_showcase.glb --screenshot out\ktx2-no.bmp --no-ktx2
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase.glb --screenshot out\draco.bmp
out\build\x64-release\bin\mr.exe --model assets\models\draco_showcase_raw.glb --screenshot out\draco-raw.bmp
out\build\x64-release\bin\mr.exe --screenshot out\post-off.bmp --no-bloom --no-fxaa
```

打发布包（先有一次 Release 构建；产物解压即用，可放在仓库之外）：

```bat
bash out/m4-04-package.sh
```

得到 `out/dist/mr-0.1.0-windows-x64.zip`（8,989,220 B、134 份文件），解压后运行 `mr-0.1.0-windows-x64\mr.exe`；不传 `--driver` 时优先 Vulkan、失败才回退 D3D12。门禁 `bash out/m4-04-verify.sh` 会从干净构建一路验到包内截图与构建树逐字节相同（该脚本已按 M5-04 的 76 份着色器产物 / 140 份文件期望更新，重跑会重切并覆盖 `out/dist/` 里这份 0.1.0 冻结包；冻结数字见本节与[构建与工具链](docs/build-and-toolchain.md) §7）。

默认加载 `assets/models/pbr_showcase.glb`。也可以指定自己的模型：

```bat
out\build\x64-debug\bin\mr.exe --model assets\models\minimal_cube.glb
out\build\x64-debug\bin\mr.exe --model "assets\models\外部 资产\外部场景.gltf" --camera fly
```

### 相机与按键

- `Esc`：退出；飞行模式下先释放鼠标。`F11`：无边框全屏。`F12`：保存 `screenshot.bmp`。`C`：切换轨道/飞行相机。`F3`：异步重新加载当前模型（验证运行期替换与延迟销毁）。
- 动画：`Space` 暂停/继续，`Left`/`Right` 前后 0.5 s，`R` 回到 0，`L` 切换循环。
- 曝光：`[`/`]` 按 ÷/×1.1 调整并打日志，钳制 0.01–100；同时影响 Bloom 阈值的输入，因为阈值取曝光之后的亮度。
- 轨道：左键拖动旋转，右键/中键拖动平移，滚轮缩放。
- 飞行：右键拖动捕获鼠标，`WASD` 移动，`Q/E` 下降/上升，`Shift/Ctrl` 调速，滚轮调速。

### 主要 CLI

| 参数 | 说明 |
| --- | --- |
| `--model FILE` | 加载 `.glb`/`.gltf`，默认为内置 PBR showcase |
| `--scene N` | 选择 glTF 场景索引；缺省使用文件默认场景 |
| `--camera orbit\|fly` | 初始相机模式，默认 orbit |
| `--exposure VALUE` | ACES 曝光，默认 1.1，0.01–100；运行期用 `[`/`]` 调整，同时决定 Bloom 阈值输入 |
| `--no-shadows` | 关闭方向光阴影 |
| `--shadow-debug` | 以灰度输出阴影因子，便于检查漏光/acne |
| `--shadow-map-debug` | 用深度色带显示整张 shadow map（近暖远蓝，等比加边框） |
| `--shadow-frustum-debug` | 叠加光源正交视锥（黄）与场景 AABB（青）线框 |
| `--shadow-map-size N` | 阴影图分辨率，2 的幂 256–4096，默认 2048 |
| `--shadow-bias V` | 深度 bias，0–0.1，默认 0.0015 |
| `--shadow-normal-offset V` | normal offset，单位 shadow texel，0–16，默认 2.0 |
| `--shadow-pcf-radius V` | PCF 半径，单位 texel，0–3，默认 1.0 |
| `--no-ibl` | 关闭图像化环境光，回退到半球环境光近似 |
| `--no-instancing` | 关闭实例化合批，逐 primitive 发一次 draw（用于对比与回归） |
| `--no-oit` | 关闭逐像素半透明合成，退回 M1 的物体级远到近排序（用于对比与回归） |
| `--no-transmission` | 关闭透射通道（`KHR_materials_transmission`/`volume` 与 `KHR_materials_diffuse_transmission`），透射/扩散透射图元回落到不透明桶且不分配每帧槽的 `sceneColorCopy`（A/B、回归与退路） |
| `--msaa N` | 离屏 MSAA 采样数：1/2/4/8，默认 4；`--msaa 1` 关闭并保持旧版输出 |
| `--no-animation` | 忽略 glTF 动画，保持节点默认姿态 |
| `--animation NAME\|N` | 选择动画 clip：先精确匹配名称，再按数字索引；默认 clip 0 |
| `--animation-time S` | 初始动画时间（秒），默认 0 |
| `--animation-speed K` | 播放速度 0–10，默认 1；0 等价暂停 |
| `--animation-paused` | 在初始时间暂停启动（`--screenshot` 自动启用） |
| `--no-animation-loop` | 到达末尾后停在最后一帧，不循环 |
| `--no-skinning` | 关闭 GPU 线性混合蒙皮，蒙皮网格按节点变换绘制绑定姿态（用于 A/B 与回归） |
| `--no-morph` | 关闭 GPU 变形目标，morph 网格按基几何绘制并退回对应非变形管线（用于 A/B 与回归） |
| `--no-async-load` | 关闭异步加载，回到同步阻塞路径（A/B、回归与退路） |
| `--load-budget KiB` | 每帧上传的 GPU 字节预算，64–100000，默认 8192 |
| `--load-slice MS` | 每帧用于上传的 CPU 墙钟时间片，1–500，默认 4；与字节预算正交（`--no-gpu-mip` 时压住 CPU mip 过滤靠它） |
| `--load-during FRAME=MODEL` | 在第 N 帧入队一次运行期加载（可重复），用于脚本化测量；与 `--screenshot` 互斥，在 `--no-async-load` 下被忽略 |
| `--capture-at FRAME=FILE` | 在第 N 帧之后写一张 BMP 并继续运行（可重复）；等待换入结束才拍，用于给一次 A→B→A 的三个静止位姿各留一份证据；与 `--screenshot` 同时给出时本开关被忽略并 warning |
| `--no-asset-registry` | 关闭按路径键控的资产注册表：不建键、不插条目、不共享视图，每次请求都重新解码并重新上传（A/B、回归与退路） |
| `--registry-capacity N` | 注册表保留的场景条目数（含正在显示的那一条），1–64，默认 3；1 表示只留当前场景，等价于放弃跨场景命中 |
| `--registry-gpu-mib N` | 所有保留条目合计可占用的显存上限，默认 256 MiB；正在显示与正在分帧上传的条目永不淘汰，超预算按 LRU 淘汰 |
| `--no-gpu-mip` | 关闭 GPU mip 生成，图片改走 CPU mip 链（A/B、回归与退路） |
| `--mip-probe` | 六个合成用例逐级对比 GPU 与 CPU mip 链后退出，不加载场景 |
| `--leak-probe` | 故意丢弃一个 4 KiB buffer 的所有者来检验资源账本，然后退出：两配置都打印 `1 live`，Debug 退出码 1、Release 只告警仍退出 0 |
| `--upload-probe` | 一次性提交 32 个 buffer + 8 张四 mip 纹理共 56 个上传作业（不等待），逐个完成后回读并与 CPU 参考逐字节比对，然后退出 |
| `--no-ktx2` | 关闭 KTX2 BC7 转码，可转码 KTX2 一律转 RGBA8 并走 M3-05 的 mip 链（A/B、排障与退路；原生 BC7 无法转 RGBA8） |
| `--no-draco` | 关闭 Draco 几何解码，任何使用 `KHR_draco_mesh_compression` 的 primitive 都会使加载失败并提示原因（排障与错误路径验证） |
| `--variant NAME\|N` | 选择 `KHR_materials_variants` 变体：先精确匹配名称（不 trim、大小写敏感），失败再按 0-based 下标；缺省不选择、所有图元用核心材质；资产没有该扩展时加载失败并列出可用变体 |
| `--no-bloom` | 跳过整条 Bloom 金字塔链，tonemap 合成 1×1 黑占位（与 M3-07 输出逐字节一致的路径） |
| `--bloom-threshold V` | Bloom 软膝阈值，作用于曝光之后的亮度，0–100，默认 1.0；knee 固定为 `0.6 × threshold` |
| `--bloom-intensity V` | Bloom 在 tonemap 合成中的强度，0–10，默认 0.10 |
| `--no-fxaa` | 关闭 FXAA，tonemap 直接写交换链/截图目标，不分配 LDR 离屏目标 |
| `--no-lod` | 忽略 `MSFT_lod` 链，所有打标图元按级别 0 绘制（A/B、回归与退路） |
| `--lod-max-level N` | 运行期钳制可选的最高级别 0–3，默认 3；链仍按覆盖率选级，只是不超过该级。>3 在参数解析阶段报错退出 |
| `--lod-debug` | 叠加当前选中级别的世界 AABB 线框（L0 绿 / L1 黄 / L2 青 / L3 品红 / 整链丢弃标暗红），上限 512 框 |
| `--cull-probe` | 场景就绪的那一帧改跑 compute 剔除探针：在 20 个确定性位姿上逐图元复核 CPU 绘制列表，然后退出（验证用 `--hidden`）；它取代那一帧，不改变任何像素 |
| `--cluster-probe` | 场景就绪的那一帧改跑 Forward+ 分簇探针：按当前离屏尺寸建 16×16 tile，用 `cluster_build.compute` 回读每 tile 的计数与索引，与 CPU 的精确集合/保守上界逐 tile 对照，然后退出（验证用 `--hidden`）；探针本身不改变任何像素 |
| `--forward-plus` | 强制启用 Forward+ 2D 分簇：有限范围 point/spot 进 256 灯簇池，非 key directional 与 `range = 0` 的点/聚光留在全局 8 灯池；场景使用 `scene_fp`/`oit_fp`/`transmission_fp` 片元家族。默认 auto 只在非 key 灯超过 8 个且存在有限范围灯时启用 |
| `--no-forward-plus` | 强制关闭分簇，退回 8 灯全局循环与旧片元家族（M6-01 前的逐字节路径） |
| `--material-tier` | 材质采样器按需分层（M6-04）：无贴图与仅 baseColor 的材质改走窄档片元入口，片元采样器 16 → 4/5。**默认 OFF**——不加这个开关，管线号、绑定与像素与 M6-04 前逐字节相同；开启后只对 legacy 家族的不透明绘制生效（Forward+ 家族、BLEND/OIT/透射不分层），稀疏引用多张跳号贴图的材质仍走全 12 槽档 |
| `--ssao` | 屏幕空间环境光遮蔽（M6-03）：先用一份深度-法线预渲染（复用场景顶点阶段 + 只写不采样的 D32）填一张 RGBA16F gbuffer，再由两条 compute 出可见性——半球 16 采样带 range check，随后 4×4 box 模糊并把强度折进去。AO 因子以**片元 storage buffer**（不是采样器）在 `ambient *= occlusion` 那一点进图，所以 16 采样器上限一个格子都不花；**默认 OFF**，且开启后不透明批退回全 12 槽材质档（`--material-tier` 被忽略并 warning） |
| `--no-ssao` | 显式关闭 SSAO：预分配、两条 compute dispatch 与 AO 片元孪生全部不存在，与不带 `--ssao` 的运行逐字节相同（对照臂用） |
| `--ssao-intensity V` | 模糊后 AO 因子的插值权重，0–1，默认 1；写法是 `lerp(1.0, ao, V)` 且折在 blur 里，所以 `--ssao --ssao-intensity 0` 与 `--no-ssao` 逐字节相同 |
| `--ssao-radius V` | AO 遮蔽半径，视空间单位，0.01–10，默认 0.5；半径与投影/视口一起走 compute 阶段的 uniform，不新增片元 UBO 槽 |
| `--debug-view MODE` | 启动期调试可视化：`none`（默认）/`aabb`（逐可见图元世界 AABB 线框，按 LOD 级着色，上限 4,096 框）/`frustum`（冻结的自动取景视锥 + 场景 AABB）/`normals`/`material`（无光照法线/基色，绕过 OIT/Bloom/FXAA）/`ao`（直接输出本帧 AO 因子本身，只在 `--ssao` 下有意义，否则 warning 并复位为 `none`）；非法值退出码 1，`--shadow-map-debug` 优先 |
| `--no-gltf-lights` | 忽略 `KHR_lights_punctual`，完全退回内置太阳与无 punctual 灯（用于对比与回归） |
| `--light-scale K` | 缩放导入灯强度，0–1000，默认 1；不影响内置太阳 |
| `--width/--height N` | 初始像素尺寸，默认 1280×720 |
| `--hidden` / `--frames N` | 隐藏窗口 / 渲染 N 帧后退出，用于冒烟；`--frames 0` 表示不限帧持续渲染（窗口专项脚本用），上限 10,000,000（长稳用），其余整数选项仍为 100,000 |
| `--benchmark` | 预热后统计 CPU/record/GPU 提交跨度/墙钟与 draw 统计（默认 600 帧），与 `--screenshot` 互斥 |
| `--benchmark-poses N` | 在 `--benchmark` 内遍历 N 个确定性位姿（yaw 均分 360°，偶数位俯瞰 / 奇数位街面近景），每位姿先复位相机再取景，末尾汇总中位/最差；默认 1 与旧路径等价 |
| `--pass-timings` | 逐帧采样 9 段 CPU 计时（`draw list`/`cluster`/`shadow`/`scene`/`OIT`/`bloom`/`tonemap`/`FXAA`/`shadow map debug`）与帧 CPU，退出前打印 mean/median/max；环形缓冲 240 帧，默认不打印、不改像素。GPU 侧只有接口：启动行会说明 `GPU pass timing: unavailable`（SDL_GPU 无 timestamp query API） |
| `--heartbeat N` | 每 N 个已呈现帧打印 `Soak: frame …`（帧数 / 墙钟 / 待销毁组 / draw 普查）与常驻显存账本，用于长稳与泄漏观察 |
| `--log-file FILE` | 追加写会话日志：每行带 `[YYYY-MM-DD HH:MM:SS.mmm][LEVEL]`、会话首尾标记与逐参数 `[argv]`；stderr 的行形状与默认运行逐行相同（M4-07） |
| `--inject-failure STAGE` | 验证用：在第一帧真实渲染后向 `acquire`/`submit`/`fence`/`swapchain`/`nulltexture` 注入同形合成失败（只开一枪）；前四个退出 1 并写判定行与信息块，`nulltexture` 跳过该帧并退出 0 |
| `--incident-arm KIND` | 验证用：`terminate`/`access` 故意让进程崩溃以产出崩溃信息块（Debug 退出 3，Release fastfail `0xC0000409`）；默认 `none` 什么都不做 |
| `--camera-yaw DEG` / `--camera-pitch DEG` | 覆盖自动取景后的轨道朝向，默认 35 / −22 |
| `--camera-zoom K` | 缩放自动取景距离，0.1–10，用于脚本化取景与部分剔除样本 |
| `--screenshot FILE` | 离屏渲染一帧到 BMP 后退出 |
| `--asset-root DIR` | 资产根，默认 exe 所在目录 |
| `--driver NAME` | 指定 SDL_GPU 驱动，如 `direct3d12`、`vulkan`；不传时 Windows 优先 `vulkan`、失败才回退 `direct3d12`（M4-09），显式指定时不做任何回退 |
| `--gpu-debug` / `--no-gpu-debug` | 强制开启/关闭 GPU 验证层；Debug 默认开启 |
| `--novsync` | 关闭垂直同步 |

## M1 能力

- **glTF 2.0**：GLB/GLTF、默认/指定 scene、父子节点、TRS 与 matrix、多 mesh/primitive；GLB 内嵌与外部 bin/图片；含空格与中文的路径。
- **顶点**：POSITION/NORMAL/TEXCOORD_0/TANGENT/COLOR_0；缺法线按面积加权生成；缺切线使用导数 TBN；支持 interleaved stride、normalized 属性、sparse accessor、uint8/16/32 索引；JOINTS_0/WEIGHTS_0 见 M3-02，morph 增量与权重见 M3-03；`KHR_mesh_quantization` 的量化 POSITION/TEXCOORD/NORMAL/TANGENT 与量化 morph 增量见 M5-05。
- **材质**：baseColor、metallic/roughness、normal、occlusion、emissive 贴图与因子；alphaMode OPAQUE/MASK/BLEND；doubleSided；缺图使用默认纹理；`KHR_texture_transform` 独立 UV 变换与 `KHR_materials_emissive_strength`（M2-08）；`KHR_materials_unlit`/`KHR_materials_ior`/`KHR_materials_specular`（M5-01：贴图槽 5→7，新增 specular/specularColor，`SceneMaterialPS` 扩到 320 B，扩展位关闭时走原路径）；`KHR_materials_clearcoat`/`sheen`/`anisotropy`/`iridescence`（M5-02：贴图槽 7→12，新增 clearcoat/clearcoatNormal/sheenColor/anisotropy/iridescenceThickness，`SceneMaterialPS` 扩到 544 B、scene/OIT 片元用满 16 个采样器，三层贴图按因子回退并 warning，四层着色在 `shadeSceneLayered` 里、关闭时走原路径）；`KHR_materials_transmission`/`KHR_materials_volume`（M5-03：独立的 `transmission.frag` 通道、14 采样器 + 4 UBO、屏幕空间折射 + 薄壁体积衰减，`--no-transmission` 关闭且不分配背景拷贝，`SceneMaterialPS` 冻结在 544 B）；`KHR_materials_diffuse_transmission`/`KHR_materials_dispersion`（M5-04：扩散项复用同一条透射通道、按 `diffuseParams.z` 切模式，色散只在镜面透射 + volume 时逐通道 IOR 折射；透射片元 14→16 采样器恰好用满、`TransmissionPS` 扩到 272 B，`transmission` 覆盖扩散时 warning）。
- **纹理**：PNG/JPEG 与 KTX2（`KHR_texture_basisu`，M3-06：UASTC/ETC1S 转 BC7、原生 RGBA8/BC7、完整链直传，`--no-ktx2` 回退）；颜色贴图 sRGB、数据贴图线性；非压缩纹理的 mip 链默认由 GPU 计算着色器生成（M3-05：sRGB 感知平均、法线重归一化，`--no-gpu-mip` 回退 CPU 链）；sampler 过滤/wrap 映射与缓存。
- **材质变体**：`KHR_materials_variants`（M5-06，纯导入项 + 加载期选择）：根级变体名称表与逐图元 `mappings` 全部校验（坏映射未选择时也整份失败），`--variant NAME|N` 先精确匹配名称、失败再按 0-based 下标，选中变体在节点遍历前改写图元有效材质索引，未覆盖的图元保持核心材质、`scene.materials` 不复制；不改着色器与渲染路径。
- **几何压缩**：`KHR_draco_mesh_compression`（M3-07）在 worker 内解码并按 accessor 声明的 componentType 注入，支持三角形网格的映射属性与无损/有损编码；要求 indices、禁止 morph targets 与 sparse 属性；`--no-draco` 只用于排障与错误路径验证。`KHR_mesh_quantization` 量化属性由 M5-05 支持（纯导入项），但与 Draco 映射的 accessor 组合会显式报错。
- **渲染**：GGX/Smith/Schlick 直接光 + 环境光（IBL 或半球近似）、法线贴图、顶点色、自发光；HDR RGBA16F、曝光 + ACES、交换链 sRGB 编码；天空立方图背景；不透明/半透明分通道。
- **场景**：世界 AABB 视锥剔除、不透明按材质/双面分组并合批实例化、透明按视深从远到近、材质 uniform 逐批次推送。
- **后处理**：线性 HDR 上的 Bloom（软膝阈值取曝光之后的亮度、半分辨率 6 级 `RGBA16F` 金字塔：prefilter → 5 次 13-tap 降采样 → 5 次 9-tap tent 加性升采样），合成折进 tonemap 成 `ACES((hdr + intensity · bloom) · exposure)`；tonemap 之后的自写 FXAA 作用于 sRGB 编码的 LDR 离屏目标（M3-08）。`--no-bloom`/`--no-fxaa` 互不依赖，`[`/`]` 运行期调曝光。
- **资产注册表**：按路径键控的常驻登记表（M1-08 补做收尾，`src/asset/registry.*`）——键 = 规范化绝对路径 + `sceneIndex` + 字节数 + mtime + ktx2/draco 选项位，条目保留元数据快照与 GPU 句柄；再次请求同一模型时命中，跳过解码与全部上传作业，跨模型按视图 token 共享同一路径贴图。`--no-asset-registry`/`--registry-capacity N`/`--registry-gpu-mib N`/`--capture-at FRAME=FILE`。
- **帧与资源**：2 帧在飞、每槽位独立 HDR/D32 目标与 fence；resize 后旧目标按在飞 fence 延迟释放。
- **诊断**：Debug 默认 GPU 验证层；加载耗时、上传字节、draw/可见/剔除数、FPS 与帧耗时日志；BMP 截图。

## M3-01 节点动画（已完成）

- **导入**：读取 glTF `translation`/`rotation`/`scale` 三种通道，支持 STEP、LINEAR、CUBICSPLINE；cubic 的入/出切线按段时长缩放，rotation 关键帧导入时归一化。`weights`（morph）、`KHR_animation_pointer`、未知 path、matrix 节点与场景外节点通道跳过并 warning；非法通道不延长 clip 时长，全部通道被跳过的 clip 丢弃。
- **采样**：STEP 取区间左键并在首尾钳制；LINEAR 平移/缩放 lerp、旋转最短路径 slerp；CUBICSPLINE 用 Hermite 基插值，旋转逐分量后重新归一化；时间早于首键/晚于末键钳制。`duration<=0` 视为静态。
- **层级**：导入期建立节点表与「父先于子」的 `nodeOrder`，每帧按基 TRS + 动画值合成局部/世界矩阵；带 `matrix` 的节点保留原矩阵、不参与 TRS 动画，但子节点仍继承。附着在节点上的 punctual 灯同步更新位置/方向。
- **播放与 CLI**：默认播放 clip 0；`--animation NAME|N`（名称优先、数字回退）、`--animation-time`、`--animation-speed 0–10`、`--animation-paused`、`--no-animation-loop`，`--no-animation` 保持静态姿态。运行期 Space/Left/Right/R/L 控制暂停、seek、复位与循环；FPS 行显示 clip、时间、暂停/循环与速度。
- **包围盒与阴影**：初始化时对全部关键帧与相邻中点（上限 256）求动画包围盒并集，供自动取景、阴影正交视锥、灯选择与 OIT 深度尺度使用；图元 AABB 仍逐帧更新用于相机/阴影剔除。关键光方向随动画变化时重算阴影矩阵；灯的选择集合固定，避免逐帧重排。
- **一致性**：`animation_showcase.glb` 两个 clip 的 t=0 均与 `--no-animation` 逐字节一致，t=6 整周期等于静态；六份既有 720p 基线不变。t=0.75/1.5 相对 t=0 分别有 84,834/96,695 个像素差异；loop 下 t=7 等于 t=1，非循环 t=6 等于 t=7。
- **成本**：1080p 4×、隐藏、`--novsync` 下静态/暂停/播放三组墙钟 2.02–2.46 ms，GPU 提交跨度中位数 0.25–1.17 ms，差异在会话噪声内；动画只增加主线程矩阵/AABB 与灯位姿更新，不新增 GPU 资源或着色器变体。
- **已知限制**：只有节点 TRS 动画与 morph 权重动画（蒙皮见 M3-02、变形目标见 M3-03），无动画混合/事件/时间轴 UI/倒放；matrix 节点不参与 TRS 动画；动画包围盒只采样关键帧+中点，cubic 过冲可能漏检；动画绕序符号变化不自动修正；`--shadow-frustum-debug` 停留在初始化姿态；关键方向光动画路径已实现但当前夹具未做像素级覆盖。

## M3-02 GPU 蒙皮（已完成）

- **导入**：读取 glTF `skins` 的关节节点与 `inverseBindMatrices`（缺省单位矩阵），图元通过节点 `skin` 引用；顶点读取 `JOINTS_0`/`WEIGHTS_0`（UINT8/UINT16/FLOAT，支持归一化整数权重），每顶点最多 4 个影响，`JOINTS_1..n` 忽略并 warning。非法 joint 影响丢弃后重新归一化有效权重，全零权重回退 joint 0（权重 1）。skin 索引越界、关节不在选中场景、accessor 无法解码或网格缺蒙皮属性时，该图元回退为节点变换下的静态网格并 warning，不使资产整体失败。
- **数学**：世界空间调色板 `M_j = world(joint_j) * inverseBind_j`，顶点位置 `Σ w_i·M_ji·p`；法线/切线用混合矩阵 3×3 部分变换后重新归一化，切线符号不变。按 glTF 规范蒙皮网格节点自身的 TRS 被忽略，关节仍由 M3-01 的父先于子层级驱动；CPU 参考实现在 `src/asset/skinning.cpp`，与 GPU 共用同一调色板定义。
- **GPU 与调色板**：`scene_skin.vert`/`shadow_skin.vert` 经 Slang 预处理复用基础源，创建 6 条蒙皮场景管线（opaque/blend × cull 两态 + OIT 两态）与 1 条蒙皮阴影管线；OIT 复用现有 `oit.frag`。调色板以 `StructuredBuffer` 绑定在顶点 `t0, space0`（`GRAPHICS_STORAGE_READ`），实例载荷新增 `skinOffset`（location 7），同一节点的图元共享一段连续调色板区间；2 帧在飞各一套 storage/transfer buffer，每帧上传当前姿态快照。单 skin 上限 1024 关节、全局 65536 矩阵，超限回退绑定姿态并 warning。
- **包围盒与阴影**：导入期为每个蒙皮图元累计「受某关节影响顶点」的局部 AABB，逐帧用对应调色板矩阵变换 8 个角点求并集，得到保守世界 AABB，用于相机剔除、阴影 caster 剔除与透明排序；动画取景同样以这些包围盒求并。展示资产的取景 bounds 由静态地面支配（`[-3.60 0.00 -3.60]..[3.60 3.04 3.60]`，阴影正交视锥 10.61×10.61），避免阴影拟合抖动。
- **CLI 与统计**：`--no-skinning` 关闭 LBS，蒙皮网格按节点变换绘制绑定姿态（非蒙皮子节点仍跟随关节动画）。日志输出 `Skinning: GPU LBS | 2 skin(s) | 2 skinned node(s) | 8 palette matrices (...) | 2 skinned primitive(s)`；关闭时显示 off 与 0 蒙皮节点。蒙皮与静态图元按 `skinned` 标志分管线，draw/batch/instance 统计语义不变。
- **一致性**：`skinning_showcase.glb` 的 t=0 与 `--no-animation`、t=0 与 `--no-skinning` t=0 均逐字节一致；t=1.5 相对 t=0 有 14,839 px 差异（1.61%，单通道最大 197），`--no-skinning` t=1.5 与蒙皮 t=1.5 有 14,398 px 差异（1.56%，最大 197），差异集中在两根柱的弯曲、法线/阴影与末端标记位置。无 skin 的六份 720p Release 基线保持逐字节一致。
- **成本**：1080p 4×、隐藏、`--novsync`、t=1.5 暂停、3 轮 × 600 帧（含 120 帧预热）下，取三轮中位数：蒙皮 / `--no-skinning` 的 CPU 1.41 / 1.28 ms、record 1.37 / 1.25 ms、GPU 提交跨度 1.15 / 1.11 ms、墙钟 2.65 / 2.47 ms（约 377 / 405 FPS），draws 7 / shadow draws 5 / batches 5 / instances 5；逐轮范围（蒙皮墙钟 2.61–2.79、关闭 2.46–2.55 ms）见架构 §10.3，差异在会话噪声内。蒙皮只增加调色板计算与每帧上传，仍远低于 M2-10 的 4.0 ms 预算。
- **已知限制**：仅线性混合蒙皮，不做对偶四元数；每顶点超过 4 个影响被忽略；法线/切线用混合矩阵线性部分变换（非逐关节逆转置），强非均匀关节缩放下有偏差；蒙皮行列式符号变化不自动翻转烘焙绕序；不做 CPU 蒙皮回退、调色板压缩或蒙皮实例合批优化（变形目标见 M3-03）；调色板静止时也每帧上传快照；蒙皮网格节点自身 TRS 按规范忽略；`--shadow-frustum-debug` 线框停留在初始化姿态。

## M3-03 变形目标（已完成）

- **导入**：读取 `mesh.primitives[].targets` 的相对（additive）增量与 `mesh.weights`，只支持 `POSITION`/`NORMAL`/`TANGENT` 三类；`mesh.extras.targetAttributes`（或 primitive extras）声明为绝对的目标按属性丢弃并 warning，绝不把绝对值当增量叠加。增量 accessor 必须是 FLOAT VEC3、非归一化且计数等于顶点数，否则 POSITION 不合格时整个目标作废、NORMAL/TANGENT 不合格只丢该属性并降一档布局；被丢目标仍保留权重槽（增量为零），所以权重索引与 glTF 一一对应。未知属性忽略并计数，非有限分量按零处理并计数。增量以「几何块」为单位共享（同 mesh 的多 primitive、复用该 mesh 的多个节点共用一份），打包为 `(localVertex × targetCount + target) × (layout+1)` 个 float4，布局值即步长信息，随头部传给 GPU。每图元最多 16 个目标（超出截断但保留权重槽）、全场景最多 2 Mi 个 float4（32 MiB，超限整块几何不建 morph）。
- **权重语义**：单个权重先钳到 `[0,1]`（负数与非有限记 0），只有**总和 > 1** 时才把整片除以总和——部分混合（和 < 1）不会被放大到满形变。归一化以图元自己声明的权重切片为单位，`weights` 动画通道（STEP/LINEAR/CUBICSPLINE）与 `mesh.weights` 默认值共用同一扁平向量与同一策略；通道落在无 morph 的节点上跳过并 warning，matrix 节点允许挂 weights 通道。
- **数学顺序**：先 morph 后 skin，与 glTF 规范一致。`p' = p + Σ wₜ·Δpₜ`、`n' = normalize(n + Σ wₜ·Δnₜ)`、`t' = normalize(t + Σ wₜ·Δtₜ)`，退化到零向量时回退基值；`w ≤ 0` 的目标直接跳过，不产生增量读取。CPU 参考实现 `asset::applyMorphPosition/Normal/Tangent` 与 GPU 共用同一约定，`mr_gltf` 逐值核对。
- **GPU 与绑定**：顶点变体按（是否蒙皮 × 是否变形）四个——`scene`/`scene_morph`/`scene_skin`/`scene_skin_morph` 与 `shadow` 同族，由 `selectVertexVariants()` 依场景实际需要惰性创建（每变体 6 条 scene + 1 条阴影，片元完全共用）。实例载荷在既有 padding 里追加 `morphOffset`，morph 变体用一个 `TEXCOORD13`（UINT2）一次读到 `skinOffset` 与 `morphOffset`，并要求 `SV_VertexID` 把全局顶点号折回几何块内索引。`morphDeltas` 加载时一次上传、常驻；`morphState` 每帧重建：每块 1 个头部 float4（整值以位模式存、着色器 `asuint` 还原）+ `ceil(targetCount/4)` 个权重 float4，2 帧在飞各一套 storage/transfer buffer。storage 序号按变体紧凑编号（SDL 的绑定序号就是该管线自己的声明序号）：morph = 增量 0/状态 1，蒙皮 = 调色板 0，蒙皮 + 变形 = 调色板 0/增量 1/状态 2。
- **包围盒与剔除**：图元 AABB 取与权重无关的保守上界（基盒 ∪ 每个目标满权时的位移盒），供相机剔除、阴影 caster 剔除、自动取景与阴影正交拟合使用，因此形变中途不会因包围盒收缩导致阴影抖动；蒙皮 + 变形图元另用增量盒扩展逐关节影响盒。`InstanceKey` 含 `skinned` 与 `morphed` 两个标志，四种顶点组合互不合批。
- **CLI 与统计**：`--no-morph` 让 morph 图元退回其变体对应的非变形管线（静态或蒙皮），不分配 `morphDeltas`/`morphState`，用于 A/B 与回归。加载日志 `Morph targets: 6 geometry block(s) | 15 target(s) imported (15 declared) | 6 morphed primitive(s) | 212224 B of deltas`，运行日志 `Morph: GPU additive | … | 13264 delta float4 (0.20 MiB) | 12 state float4 per frame`；`--no-morph` 下显示 off 与 0 目标。`morph_showcase.glb` 的 GPU 上传量 0.48 MiB（关闭时 0.27 MiB），管线 18 scene + 3 shadow（关闭退回 12 + 2，即静态 + 蒙皮两变体）。
- **一致性**：t=0 与 `--no-morph`、`--no-animation` 逐字节一致，`--no-morph --no-skinning --no-animation` 与 `--no-morph` 一致；t=1.5 相对 t=0 变 6,602 px（0.72%，单通道最大 178），t=2.25 多目标混合变 21,523 px（2.34%，最大 182），而同一时刻 `--no-morph` 对照仅变 1,439 px（关节旋转），morph 净贡献 21,329 px 且完全落在变形网格区域（x∈[522,804]、y∈[368,533]），区域内无纯黑/纯白像素；重复截图逐字节一致。无 morph 的六份 720p Release 基线与 M3-03 前的 23 个既有 DXIL 逐字节一致（4 个既有 SPIR-V 只差调试名/装饰顺序与一处提前的 `OpLoad`）。
- **成本**：1080p 4×、隐藏、`--novsync`、同会话连续跑完 3 档 × 3 轮 × 600 帧，`--no-morph`/单目标满权/多目标混合的 CPU 中位数逐轮 0.79–0.98 ms、GPU 提交跨度中位数 1.11–1.48 ms、墙钟 2.03–2.48 ms，draws/shadow/batches/instances 三档均为 10/8/8/9——morph 只切换顶点管线，不改变合批与剔除计数，差值落在会话漂移内，远低于 4.0 ms 预算。常驻代价是增量的一份 CPU 副本 + 一份 GPU 副本（本夹具各 212,224 B）加每帧 384 B 状态；最坏带宽（15 目标同时非零）约 0.2 MiB/帧、@60 FPS ≈ 12 MiB/s。逐档范围见架构 §10.4。
- **已知限制**：只支持相对增量与 POSITION/NORMAL/TANGENT 三类（无 UV/颜色/自定义属性、无纹理式 morph）；不解析 `extras.targetNames`，没有目标名与 shape-key 选择 UI；无增量量化压缩（M3-04 起 CPU 侧增量在换入后释放，所以「两侧各存一份」只在上传期间成立）；保守包围盒让最小姿态下的剔除偏大、`--shadow-frustum-debug` 线框看起来过大；morph 图元因 `morphed` 标志单独成批，与静态图元不共享批次；`--no-morph` 只关渲染路径，导入仍会构建增量。

## M3-04 异步加载与运行期替换（已完成）

- **线程切分**：`asset::AssetLoader`（`src/asset/loader.{h,cpp}`）只有一条懒启动的 worker 线程，它是 `asset::loadGltf` 的唯一调用者——tinygltf 与 stb 因此天然串行，不需要 `STBI_THREAD_LOCAL`；worker 绝不触碰任何 GPU API，所有 `SDL_*GPU*` 调用仍留在拥有 device 的主线程。结果用 `std::move` 交出 `asset::Scene`（不复制像素），主线程 `poll()` 非阻塞收取。`stop()` 固定为「停止接受新请求 → 让在跑的解码自然结束 → join」，绝不 `detach`；静态 CRT 下 `std::thread` 直接可用，CMake 没有新增 `find_package(Threads)`。
- **状态机与取消**：每个请求一个单调递增 id，状态 `Queued → Decoding → Ready/Failed`，外加 `Cancelled`（解码前取消，worker 直接跳过）与 `Discarded`（已在解码、结果只能丢弃）。**解码不可中断**：tinygltf 没有可插入的检查点，杀线程会同时泄漏其分配并与 CRT/日志竞争，所以取消的语义是「结果丢弃」，延迟上界是该任务剩余解码时间。
- **单槽 latest-wins**：队列不设上限，但渲染侧只保留一个待上传槽；后到的 `Ready` 取代正在分帧上传的旧槽（旧槽纹理进延迟销毁队列，日志 `Pending slot superseded: … | N job(s), X MiB submitted`），因为「最新请求才是调用者真正要的」，FIFO 会把整条队列的上传时间串进一次会话。已激活场景不受影响。
- **错误传播**：`Failed{message}` 由主线程 `logError` 后**保持当前场景不变、进程不退出**；只有首个场景失败才沿用 M1 起的退出码 1。worker 内抛出的异常也被收为失败。
- **分块上传**：`PendingScene` 按 `Vertices → Indices → MorphDeltas → Images → Done` 五个相位推进，作业粒度是「一个 buffer 的一段连续区间」或「一张纹理的若干 mip 级」，区间按元素大小向上对齐到 16 B、预算不足一个元素时也发一个（保证任何预算下都能推进）。`gpu::Device` 为此新增 `createBuffer`/`uploadBufferRange`/`createTextureWithMipLevels` + `uploadTextureMipLevels(firstMip,count)`/非阻塞 `uploadComplete`/`releaseUpload`。提交只 acquire fence、不 wait；staging 用 `SDL_QueryGPUFence` 逐帧回收。
- **两个预算，缺一不可**：`--load-budget`（默认 8 MiB）限一帧提交的 GPU 字节，`--load-slice`（默认 4 ms）限一帧花在上传上的 CPU 墙钟。实测证明只有字节预算不够：默认 8 MiB 下加载帧仍 p95 110.94 / max 214.88 ms，瓶颈帧 100% 是 CPU mip 过滤——过滤不产生 GPU 字节。加上时间片后 mean 5.6–5.8 / p95 9.1–9.3 / max ≤29.5 ms。（M3-05 起默认 GPU mip 已把过滤移出 CPU，时间片仍用于 `--no-gpu-mip` 与 level 0 拷贝。）
- **对冻结设计的实测修订**：保留 level 0 拷贝的原子性（2048² = 16 MiB，本项承认的最大单块），把 1..N 级的**过滤按 32 行一条带切开**（约 1.6 ms/带）。分带逐位精确：每个输出纹素只读同级 4 个纹素。配套把 sRGB 解码折成 256 项 LUT，同步路径与 `buildMipChain` 行为不变。延迟销毁只对**纹理**入队，buffer 的销毁点在 `waitForAllFences` 之后、本身已安全。
- **换入（swap）与 CPU 副本释放**：某帧发现槽 `Done` 就在一帧内激活——等自有 fence（实测恒 0.00 ms）→ 旧图片纹理进 `RetiredTargets`、旧 buffer reset → `scene_` 与派生 CPU 状态整体换入 → 补齐管线变体（变体级缓存跨槽复用）→ 重建 samplers/材质/实例/调色板/morph 缓冲。相机只在**用户尚未操作过**时重新取景。激活后 `releaseSceneCpuCopies()` 用 swap-with-empty 真正归还顶点/索引/图片/增量的**容量**（`clear()` 不缩容），`load_stress.glb` 实测归还 79.31 MiB。替换路径**从不调用 `SDL_WaitForGPUIdle`**。
- **空场景帧与计量**：首个槽就绪前只画天空 + tonemap，不绑定空句柄；`--frames`/`--benchmark` 只计「场景已就绪」的帧，sky-only 帧单独统计为 `Benchmark loading frames`，所以既有截图流程与像素基线语义不变。`--load-during` 与 `--screenshot` 互斥（warning 并忽略）。
- **量化结果**（`load_stress.glb`，Release、隐藏、`--novsync`、同会话）：解码 250–450 ms 期间 231–270 FPS 持续出帧；上传窗口 121–147 帧、最重单帧提交 16.00 MiB、上传帧 CPU max 14.7–29.5 ms；去掉两个预算的对照只有 2 帧窗口，但单帧 87.31 MiB / 318–359 ms。swap 17.92–22.53 ms（其中 frame fences 0.00），换入后 280 帧 CPU 中位 0.99 ms、GPU 提交跨度均值 0.58 ms、墙钟 1.60 ms（623 FPS）。详见架构 §10.5。
- **一致性**：23 个用例的异步与 `--no-async-load` 截图**逐字节一致**；六份冻结 720p 基线与 M3-01/02/03 夹具不变；23 个既有 DXIL 不变（本项零着色器改动）。八个资产的「GPU upload」字节数在两条路径下完全相同——修复了 `beginPendingUpload` 在 buffer 创建侧与拷贝侧重复计几何的 bug（此前异步多报 23.31 MiB），6 次替换后不漂移。Debug `--gpu-debug` 的替换/突发/极端预算/错误传播六套件 0 验证错误，每次替换的等待销毁组恒为 0。
- **已知限制**：解码不可中断，取消只是丢结果；只有一个待上传槽，无上传优先级与可见性驱动的作业排序，被取代的槽已提交字节白花；单张 2048² 的 level 0 拷贝仍是 16 MiB 的原子块（≈9–15 ms）；CPU 派生状态（skin/morph/animation 初始化）仍留在主线程，构成换入成本的主要部分；无加载进度显示。重复加载同一模型的解码与上传成本自 M1-08 起可由注册表跳过（命中时 `decode skipped` / `upload skipped` 逐次打印），但「安装段」仍在主线程：实测 `pbr_showcase` 的命中换入总墙钟 11.38 ms，其中 11.24 ms 就是这一段。`--no-async-load` 回到同步阻塞路径。

## M3-08 后处理（已完成）

- **链路与顺序**：`renderContent`（天空 + 不透明 + OIT 累加，多采样先 resolve 到 1× HDR）→ Bloom 金字塔 → tonemap（曝光 → bloom 合成 → ACES → 按目标格式手动 sRGB 编码）→ FXAA → 交换链或截图目标。Bloom 作用于线性 HDR、FXAA 作用于 sRGB 编码的 LDR，两个开关互不依赖；`--shadow-map-debug` 走独立分支，整条后处理（含 tonemap）都不参与。
- **Bloom 金字塔**：固定 6 级 `RGBA16F`，level 0 是 1× HDR 目标的半分辨率、其后逐级减半并钳到 1 texel（`bloom::levelSize`）。prefilter 在半分辨率上做 4 个 ±0.5 **源** texel 的盒式 tap + 软膝（`texelSize` 传 1/1× 源尺寸，四个 tap 正好合成精确 2×2 盒）；随后 5 次 13-tap 降采样（9 个外圈 tap@2 texel + 4 个内圈对角 tap 权重 ×2，`(outer + 2·inner)/3`）与 5 次 9-tap tent 升采样，升采样以 `ONE/ONE` 加性混合**原地**写回上一级，`bloom[0]` 即合成源。全链无 jitter、无时间累积，截图确定性可复现。
- **阈值与合成**：亮度取曝光之后 `c = hdr · exposure` 上的 `dot(c, (0.2126, 0.7152, 0.0722))`，所以阈值以「屏幕上的白」为单位、与 `--exposure`/`--light-scale` 无关；软膝 `knee = 0.6 × threshold`，膝内二次 ramp、膝顶之后线性尾巴，贡献按 `contribution / max(L, 1e-6)` 缩放整色因此保留色相。合并不新增全屏 pass，折进 tonemap：`ACES((hdr + intensity · bloom) · exposure)`。Bloom 关闭时绑定 1×1 黑色 `RGBA16F` 占位并置 `bloomEnabled = 0`，走与 M3-07 逐位相同的分支——占位用 `createTexture` 直接建，不能走 `createTextureWithPixels`（其 `mipByteSize` 在 `byteSize == 0` 时按 4 B/px 估算，16F 会少填一半）。
- **与 OIT 的一致性**：tonemap 里内联的 OIT resolve 抽成 `shaders/include/oit_resolve.slang` 的纯函数，prefilter 的 4 个 tap 各自 resolve 后再取阈值，因此 bloom 看到的是与 tonemap 相同的合成画面；`oit.slang` 本身不受影响，M2-06 的单层/多层代数性质与全部像素结果不变。
- **FXAA**：自写紧凑一档（不做质量预设与子像素混合）：3×3 邻域在 sRGB 编码值上取 `dot(rgb, (0.299, 0.587, 0.114))` 亮度，边缘阈值 1/6（最小 1/12）、方向缩减 `max(corners/32, 1/128)`、方向跨度上限 8，沿方向 4-tap 平均并按亮度回退到 2-tap 结果。输入是 tonemap 写出的 LDR 离屏目标（`R8G8B8A8_UNORM`，与截图同格式），目标为 sRGB 时先反编码再写；本机交换链与截图目标都是 UNORM，因此永远是「tonemap 手动编码、FXAA 直传」。
- **目标与显存**：LDR 目标只在 FXAA 开启时分配，每帧槽一张 1×，保证屏幕与截图走同一条着色器链（截图路径复用 `frames_[0]` 的目标）。金字塔 + LDR 每帧槽 720p 5.87 MiB（2.34 + 3.52）、1080p 13.18 MiB（5.27 + 7.91），两帧在飞翻倍；与 HDR/OIT 目标同样走 `ensureTargets` 重建与 `retireTargets` 延迟销毁。
- **CLI 与统计**：`--no-bloom`、`--no-fxaa`（默认都开）、`--bloom-threshold` 0–100（默认 1.0）、`--bloom-intensity` 0–10（默认 0.10）；knee 系数、金字塔级数与采样模式为编译期常量。启动日志 `Post: bloom on | threshold 1.00 | intensity 0.10 | 6 half-res pyramid levels | FXAA on (sRGB-space luma) | exposure 1.10`，管线日志新增 `3 bloom, 2 fxaa`（始终创建）。FPS 行的 draw 数包含后处理全屏 pass：1080p 4× 基准场景 12 → 24（bloom 11 + FXAA 1）。`[`/`]` 运行期按 ÷/×1.1 调曝光（钳制 0.01–100）并打日志。
- **着色器与产物**：新增 `bloom_prefilter`/`bloom_downsample`/`bloom_upsample`/`fxaa` 四个文件、8 个入口，28 入口/56 产物 → 36/72；uniform 布局 `TonemapPSUniforms` 16 → 32 B（新增 `bloomEnabled`/`bloomIntensity`，采样槽 +1 到 `t3/s3`）、`BloomPSUniforms` 32 B（三个 bloom pass 共用）、`FxaaPSUniforms` 16 B。既有 56 份产物中只有 `tonemap.frag` 的 DXIL 与 SPIR-V 变化，其余 54 份与 M3-05 基线逐字节一致。CPU 侧参考常量与函数在 `src/render/post.h`，由 `mr_render` 的 `testPostPipeline` 钉住金字塔尺寸、软膝权重与 FXAA 亮度/方向。
- **一致性**：`--no-bloom --no-fxaa` 的 23 个用例与 M3-07 状态**逐字节一致**、六份冻结 720p 基线不变；后处理开启时同一命令重复截图逐字节一致，异步与 `--no-async-load` 逐字节一致。单项差异量化：仅 Bloom 时 `pbr` 254,307 px（27.594%，单通道最大 107、mean 0.4045）、`lights` 290,748 px（31.548%，最大 218）；仅 FXAA 时 `pbr` 29,135 px（3.161%、30,668 个通道 >8）。Debug `--gpu-debug` 的 7 个后处理组合用例与 7 次换入 0 验证错误、等待销毁组恒为 0。
- **成本**：1080p 4×、480 帧、4 档 × 3 轮同会话：GPU 提交跨度中位数 0.67–1.74 ms，12 次运行全部在 4.0 ms 预算内（最差中位 1.74 ms ≈ 预算 43%），墙钟 2.66–3.23 ms。档位之间的差值小于同档跨轮的漂移，因此不单独归因给 bloom 或 FXAA。逐值见架构 §10.9。
- **已知限制**：无 firefly clamp（13-tap 已足够，太阳盘等极亮源靠 `--bloom-intensity` 校准）；无时间抖动、lens dirt 与跨帧累积；升采样原地写回，金字塔不能作为其他用途的中间纹理；FXAA 只有一档，对 MASK `discard` 轮廓与 1× 下的透明边缘改善有限，边缘质量主力仍是 4× MSAA；无自动曝光/直方图/眼适应，也无色差/暗角/景深/运动模糊；开关启动时固定、运行期只有曝光可调；`--shadow-map-debug` 绕过整条后处理。

## M3-09 多级 LOD 与剔除（已完成）

- **资产约定**：用厂商扩展 `MSFT_lod` 的 **node 级**用法，不自造字段。LOD0 节点上的 `extensions.MSFT_lod.ids` 按质量递减给出后续级别的节点下标，`extras.MSFT_screencoverage` 给逐级覆盖率的**下界**（长度必须等于级数，键名大小写不敏感，缺 `extras` 用 `{0.5, 0.2, 0.01}`）；`MSFT_lod` 进 `supportedRequiredExtension` 白名单，材质级 LOD 只 warning 一次。级别上限 4，声明更多只裁前 4 级并同步截断阈值。**任一合格条件不符整链作废并 warning，资产仍算加载成功**（`lod_invalid.glb` 命中 8 种命名原因；单测夹具 `lod_invalid.gltf` 让 11 条链里 10 条各因一种原因作废，含 skin 与 morph 两类禁制）。
- **误差与选级**：`coverage = radius / (distance · tan(fovY/2))`，`radius` 取链的**级别 0 世界 AABB** 求并后的包围球半径，`distance` 是相机到球心距离，视场由 `kCameraFovYDegrees = 60` 固定。选级是纯函数 `lod::selectLevel`：第一个满足 `coverage >= threshold[i]` 的级别获胜（压界留在精的一级），无匹配返回 −1 即整链不绘制。**不做时间迟滞**——任何依赖上一帧的方案都会让单帧截图与长运行分叉，破坏逐字节判定，popping 作为已知限制登记。16:9 下这套度量与视口尺寸无关，720p 与 1080p 选到同一阶梯。
- **`--lod-max-level`** 的语义是**截短候选区间**（`limit = min(levelCount, N + 1)`）而不是裁掉高级别再补下界，因此整链的丢弃下界会自动上移：`--lod-max-level 0` 仍会在远处丢链。这样就能把「选级别」和「末端丢弃」两件事分开验证。
- **与既有机制的关系**：`buildDrawList` 里唯一的入口条件是 `primitive.lod >= 0`，未打标的图元一个分支都不多走，所以无链场景与 `--no-lod` 逐字节一致。判定顺序刻意：阴影候选在相机视锥测试**之前**，LOD 丢弃只统计视锥接受者，冻结校验式 `各级绘制数 + lod culled + 视锥剔除 == 打标图元数`。`InstanceKey` 含 `firstIndex/indexCount`，不同级别天然不跨级合批；透明链成员的排序与 OIT 语义不变。
- **GPU 剔除评估**：`shaders/cull.slang` 的 `CSMain`（`[numthreads(64,1,1)]`、一 primitive 一线程）把视锥/覆盖率/阴影候选复制成 compute：只读 `CullPrimitive`/`CullChain` 各 48 B，uniform 240 B 传 **12 个平面**（相机 0–5 + 光 6–11），三处以 `static_assert` 钉死偏移；输出头 8 字里用 6 个计数器，其后每图元一个打包 uint（`visible | shadow | chosenLevel | reason`）。`--cull-probe` 在 20 个确定性位姿上三方对照 GPU、CPU 参考与视图真正排队的绘制列表：计数走 ±0.5 % 相对容差，**打包字要求精确相等**。链球由 CPU 上传，探针复核的是判定本身——结果不驱动绘制，运行期每帧不跑。
- **可视化**：`--lod-debug` 复用 `overlay_line` 管线（不新增着色器、不改其 uniform），每帧按当前选择重建世界 AABB 线框，L0 绿 / L1 黄 / L2 青 / L3 品红，整链被丢时退回级别 0 并标暗红；上限 512 框 = 384 KiB/槽，只在开关开启且场景有链时分配。这是本项目第一份**每帧重写**的顶点缓冲，走「自己 fence 过了才重写」的纪律。
- **CLI 与统计**：`--no-lod`、`--lod-max-level 0–3`（越界报错退出而非静默钳制）、`--cull-probe`、`--lod-debug`；启动/换入日志一行 `LOD: on | 12 chain(s), 36 level(s) | max level 3, thresholds from MSFT_lod extras`。FPS 行追加 `lod a/b/c/d cull N | tris X of Y`、Benchmark 行追加 `chains N | lod a/b/c/d | lod culled N | tris X of Y`，且**只在场景有链时拼接**——无链时这些行一字不改。`lod a/b/c/d` 是各级绘制的**图元数**：默认机位 `3/2/4/0` + `cull 27` 正好等于 36 个打标图元。
- **一致性**：`lod_showcase.glb --no-lod` 与剥掉扩展的 LOD0 孪生资产**逐字节一致**（3,686,538 B）；16 用例 × 三臂（默认 / `--no-async-load` / `--no-bloom --no-fxaa`）48 份截图全部退出码 0，异步与同步 16/16 一致；M3-08 的 23 用例矩阵（含六份历史 720p 基线）23/23 **逐字节不变**；4 例重复截图一致；探针 8 臂 × 20 位姿 0 分歧。Debug `--gpu-debug` 16 用例 0 验证错误、11/11 次运行期换入的等待销毁组恒为 0；CTest Debug/Release 4/4。
- **成本**：默认机位把 27,650 三角形降到 8,642（−68.7 %），交出 draws 27→24、shadow draws 12→9、batches 与 instances 13→10；像素代价是相对全 LOD0 差 16,722 px（1.814 %、单通道最大 146）。但 1080p 4× 的 GPU 提交跨度中位数三臂 1.29–1.52 ms 互相覆盖、15 次运行全部 ≤4.0 ms 预算——**这个夹具不是三角形瓶颈，省下的是统计量而不是毫秒**。着色器 37 入口/74 产物，只新增 `cull.compute` 的 DXIL 与 SPIR-V；`out/m3-09-shader-md5.txt`（78 项，含 4 份从不加载的 `ibl_env.*` 残留）对 M3-08 的 76 项快照 **0 项变化**。
- **已知限制**：每链一个包围球且由级别 0 的 AABB 求并，细长链会被高估到精的一级；远处轮廓阴影随级别变粗、整链被丢时不再投影；视锥测试仍逐 primitive 不按链合并；`--lod-debug` 超 512 框静默截断；GPU 剔除不驱动绘制；材质级 `MSFT_lod`、LOD × 蒙皮/变形、运行期热切换与 UI、GPU 驱动渲染（indirect）、meshlet/dither 均在范围外。线框画在 `renderContent` 内，因此与场景一起进 bloom/FXAA（亮线会发光）；`--shadow-map-debug` 直接改写目标、绕过整条后处理，同开时线框被 shadow map 视图盖掉。逐值见架构 §5.23/§10.10。

## M3-10 大场景基准与长稳（已完成）

- **自产规模资产**：`tools/generate_scale_assets.py` 复用既有 `GltfBuilder`/`add_lod_chain`/几何与贴图助手，固定 seed、整数坐标步长、不读外部文件，一次产出 `scale_block.glb`（1,202,284 B）、剥掉 LOD 扩展的孪生 `scale_block_lod0.glb`、低配档 `scale_block_small.glb`（868,164 B）与其孪生。主档是 60 m 街区块：4,208 节点、4,203 图元（542 条 `MSFT_lod` 链 × 3 级 = 1,626 级）、13 材质、6 张图、8 盏点光、3,119 实例 + 3,023 阴影实例、LOD0 820,966 三角形（全级 917,990）、GPU 上传 5.86 MiB。第三方场景走同一套脚本：`assets/models/external/` 为放置目录，`MODEL=`/`POSES=`/`SIZE=` 环境变量换模型、位姿数与分辨率。
- **新仪器**：`Scene summary` 一行（节点/图元/材质/图/sampler/实例/阴影实例/LOD0 三角/链/级）与逐帧统计分离；`Resident GPU memory` 只读账本把 12 类常驻显存摊开（geometry/index/images+mips/instances/palette/morph/overlays/shadow map/sky/IBL/post/targets×N），初始化、换入、`--benchmark` 尾部与心跳都会打印；`--benchmark-poses N` 是纯函数位姿遍历（`benchmarkPoses` 有单测钉住序列），每位姿先 `camera().frame()` 复位；`--heartbeat N` 为长稳输出帧数/墙钟/待销毁组/draw 普查与账本。`--frames` 上限放宽到 10,000,000 只服务于长稳。
- **分档预算与实测**：主档 1080p 4× 的 8 位姿遍历（3 轮取中位）——GPU 提交跨度中位 **3.28 ms**（预算 16.7）、最差位姿 **7.50 ms**（33.3）、单次最大 8.40 ms、墙钟中位 6.02 ms / 最差 9.88 ms（预算 33.3，166.1 FPS）；低配档 720p 2× 的 GPU 中位 **1.58 ms**、墙钟 4.33 ms（231.2 FPS）；常驻显存 **524.31 MiB**（上限 1.5 GiB，其中两帧在飞的目标 458.79）；首次就绪 **131.40 ms**（上限 3.0 s）；街面位姿剔除 58.5–68.4 %（门 ≥40 %）、LOD 三角形下降中位 64.1 %（门 ≥50 %）。13 臂开关矩阵（1080p 4×、默认位姿）第一次给出规模下每档功能的代价：`--no-instancing` draws 49→3,133、shadow draws 34→3,023，`--no-oit` 49→144（OIT 让透明段也能合批），`--no-lod` 三角形 166,854→820,966，`--msaa 1` GPU 中位 2.45 ms、`--shadow-map-size 4096` 3.91 ms、`--no-shadows` 2.74 ms、`--no-ibl` 3.40 ms、`nopost` 2.63 ms（draws 37）。
- **判定与回归**：`out/m3-10-verify.sh` 退出码 0——M3-08 的 23 用例矩阵与六份历史 720p 基线**逐字节不变**、8 份规模基线（4 位姿 × 720p/1080p）冻结、异步 vs `--no-async-load` 4/4 逐字节一致、重复截图一致、孪生门 `scale_block --no-lod` == `scale_block_lod0.glb` **逐字节一致**（截图 3,686,538 B，计数器 45/30/31/3119/3023/3119/0/820966/820966）、`--lod-debug` 的 512 框截断记录为 542→512/30 丢、规模 `--cull-probe` 在 4,203 图元 × 20 位姿上逐图元打包字相等、着色器 78/78 产物不变。`out/m3-10-regress.sh [--freeze]` 以 3 轮主档 + 3 轮低配档 + 13 臂冻结 70 键基线（`out/m3-10-baseline.txt`），默认模式同会话重测：计数器与账本精确、稳态时延 ±10 % 加测量地板、首次就绪只留 3.0 s 上限，31 条判据全部通过。
- **10 分钟长稳（补 M0-27）**：`out/m3-10-soak.sh` 先标定帧率再折算帧数，Release 720p 4× 隐藏 `--novsync` 跑 **165,000 帧（目标 165,990）/ 634.1 s / 33 次心跳**：每次 `retired groups 0`、draws 49 / instances 3,119 恒定、常驻 **254.79 MiB** 不变、RSS 42 个样本漂移 **−2.56 %**（±5 % 内）、0 验证错误；随后 Debug `--gpu-debug` 的 `--lod-debug` 叠加臂（960×540 / 1,500 帧）与三次 `--load-during` 换入臂（640×360 / 2,000 帧，4 次 `Scene swap` 均「0 retired group(s) waiting」）0 错误，CTest Debug/Release 4/4。
- **已知限制**：规模夹具仍是单张方向光 shadow map（无 CSM），结论只适用于 60 m 街区块；LOD 选级无迟滞、整链丢弃时不再投影；常驻账本只管 GPU 常驻、不含交换链与 staging；`--benchmark-poses` 的位姿序列是编译期纯函数，第三方场景的预算表要按同一硬件重新标定；长稳只覆盖「不换场景」的稳态与三次换入，不含 Alt-Tab/重复退出重开（这两项由 `out/m0-27-window.ps1` 在默认 `pbr_showcase` 上覆盖，未在 `scale_block` 上重复）；跨会话绝对值漂移约 20 %，基线只承诺同机同驱动同二进制。逐值见架构 §5.24/§10.11 与清单 M3-10 快照。

## M3-11 调试可视化（已完成）

- **开关与优先级**：`--debug-view none|aabb|frustum|normals|material`（默认 `none`，大小写不敏感），只在启动时生效、没有运行期热切换，非法值退出码 1。`--shadow-map-debug` 优先于 debug view（忽略并 warning）；`normals`/`material` 与 `--shadow-debug` 冲突时 debug view 优先并 warning。线框模式可与 `--lod-debug`/`--shadow-frustum-debug` 叠加。
- **AABB 视图**：画当前不透明 + 透明绘制列表里每个可见图元的世界 AABB（与剔除同一份 bounds），不画被视锥剔除或被 LOD 丢弃者；按级别着色 L0 绿 / L1 黄 / L2 青 / L3 品红，未打标中性灰，颜色分量 >1 让线穿过 HDR tonemap 仍可辨。复用 `overlay_line` 管线与 `SceneFrameVS`，零新增着色器；容量 `kDebugOverlayMaxBoxes = 4096`（3.00 MiB/槽、两帧在飞 6.00 MiB），每次只上传实际用到的字节，超限 warning 一次并截断。`scale_block` 自动取景 3,119 框 / 74,856 顶点、街面 1,368 框 / 32,832 顶点，均未触及上限；`pbr_showcase` 10 框 / 240 顶点。
- **视锥视图**：场景首次就绪（与每次换入）时冻结当时的自动取景 `viewProjection` 并求逆，画 8 个 NDC 角经逆矩阵回世界的 12 条边（橙）+ 场景 AABB（青），共 2 框 / 48 顶点 / 1.5 KiB/槽。之后相机可以 orbit/fly 移开或 `--camera-*` 从外部观察——这是「冻结视锥」而不是实时视锥，resize 也不重新冻结。
- **法线/材质视图**：`shadeScene` 在 alpha discard 与法线贴图 TBN 之后返回 `n*0.5+0.5` 或 `baseColor.rgb`（alpha 强制 1），无光照/阴影/IBL/自发光；alpha-mask discard 保留、MSAA 几何覆盖保留。两者在初始化阶段就关掉 OIT、Bloom 与 FXAA，并在 tonemap 里跳过曝光/OIT resolve/ACES，只做 sRGB 编码，日志显式标注「由 --debug-view 绕过」。
- **uniform 与着色器**：`SceneFramePS` 尾部新增 `debugParams`（208 → 224 B，既有字段偏移不变），`TonemapPSUniforms` 复用尾部 padding 存 `debugView`（仍 32 B）；37 入口 / 74 产物不变，78 份产物里恰好 6 份变化（`scene.frag`/`oit.frag`/`tonemap.frag` 的 DXIL 与 SPIR-V，`oit.frag` 因 include 共享 `scene_shade.slang`），0 新增/删除。
- **默认零变化**：`none` 时 debug 缓冲不分配、不构建、不上传、不绘制，`debugParams = 0`、`debugView = 0`；M3-10 的 23 用例矩阵 23/23、六份历史基线 6/6、异步/同步与 LOD0 孪生门全部逐字节一致，计数器与账本不变。八份规模基线对 M3-10 冻结版本为 **7/8**：`1080p-street` 在 (1484,826) 的绿通道 +1 LSB——分别禁用 scene/tonemap 调试分支（单独与同时）三次重建仍复现同一像素，属重编译后的驱动代码生成差异而非调试逻辑；旧基线保留为 `out/m3-10-pixel-baseline/1080p-street.m3-10.bmp`（md5 `629ef04c…`），以当前二进制重冻 `1080p-street.bmp`（md5 `723e063e…`）后门禁 8/8。
- **账面与代价**：AABB 多 1 个 draw、overlays 0 → 6.00 MiB（总账 251.10 → 257.10 MiB）；frustum 多 1 个 draw、账本不变；`normals`/`material` 因为关 OIT/Bloom/FXAA 反而少 draw（24 → 12）且总账降到 133.91 MiB。`scale_block` 街面 A/B（`--novsync`、600 帧、3 轮中位）：CPU/record/GPU/墙钟 1.99/1.97/3.19/5.31 → 2.22/2.20/3.40/5.84 ms、FPS 188.2 → 171.1（CPU +0.23 ms、墙钟 +0.53 ms；上一会话量级为 +1.06/+1.11 ms），代价如实登记为调试工具开销、不设新预算。像素：`aabb` 5.113 % / `frustum` 9.685 % / `normals` 100 % / `material` 100 % 相对默认变化，`normals` 与 `material` 彼此差 14.488 %。
- **验证**：`out/m3-11-verify.sh` 退出码 0（四模式各两次截图逐字节一致、`normals`/`material` 与默认及彼此差异超阈值、`aabb`/`frustum` draws +1 与日志框数/顶点数匹配、78 份着色器产物对 M3-10 快照恰好 6 份变化、完整 `out/m3-10-verify.sh` 退出码 0）；Debug `--gpu-debug` 四模式 640×360 / 20 帧 0 验证错误；CTest Debug/Release 4/4。截图见 `docs/images/m3-11-debug.png`。

## M2 逐像素半透明 OIT（已完成）

- **为什么不是逐三角形排序**：物体级排序的失败模式是「同一 mesh 自己穿过自己」（没有物体序可用）与「两个物体互相穿插」（不存在全序）；逐三角形排序要每帧按重心深度排全部三角形并重写索引缓冲，对实例流不成立。故选加权混合 OIT：片元级、顺序无关、与实例化天然兼容。
- **通道结构**：主 HDR 通道先画天空背景、再画不透明，透明几何移到其后的独立通道，颜色目标为两张全屏累加贴图（`RGBA16F` 存 `color·α·w, α·w`；`R16G16_FLOAT` 存 `w, ln(1-α)`），混合固定 `ONE/ONE/ADD`、关闭深度写、深度以 `LOADOP_LOAD` 复用主通道结果（主通道深度 `store_op` 因此改为 `STORE`）。合成不新增全屏 pass，折进既有 tonemap 通道。
- **覆盖度用 `ln(1-α)` 而不是权重平均**：`Σαw/Σw` 是「层数的加权平均 α」，多层玻璃会整体偏淡；真实覆盖 `prod(1-αᵢ)` 取对数变成可加和，于是 `coverage = 1 - exp(max(Σln(1-α), -30))`，颜色按 `coverage/alphaEst` 重缩放。换来两条可单测的代数性质：单层严格等于 `SRC_ALPHA` 混合、等色多层严格等于排序混合。
- **权重**：`w = clamp(pow(α·0.9+0.1,3)/(0.1+zb²)·0.1, 2e-4, 1)`，`zb = 世界空间视距 / depthRange`，`depthRange = |camera - boundsCenter| + boundsRadius` 每帧经 `SceneFramePS::oitParams.x` 下发（不把常数写进着色器，避免 C++/Slang 各持一份真相）；上界 1 让 300 层 fp16 累加不溢出且与分辨率无关。
- **与实例化/阴影的关系**：累加与顺序无关，所以透明段第一次可以合批（`--no-oit` 下仍保持「一批一实例 + 远到近」）；`oit.frag` 复用同一份帧/材质常量与九类纹理绑定并走同一 `shadeScene`，透明表面自身照样采样阴影与 IBL，而 `buildDrawList` 依旧把 BLEND 排除在投射列表外。
- **回退与占位**：`--no-oit` 完全走 M1 路径（`pbr_showcase.glb` 的 720p 截图与 M2-04/M2-05 基线逐字节一致即为判据）；OIT 打开但该帧累加目标缺失时，tonemap 绑定 1×1 占位贴图并置 `oitEnabled = 0`，该帧无透明但画面不坏。
- **统计**：启动日志 `Transparency:` 一行标明当前是 OIT 还是 `--no-oit` 排序路径。

## M2 MSAA 离屏解析（已完成）

- **目标结构**：默认 4×，每帧新增多采样 `RGBA16F` 颜色与 `D32_FLOAT` 深度；OIT 开启时再加多采样 `RGBA16F` 累加与 `R16G16_FLOAT` 权重目标。主 HDR 通道与 OIT 通道在 `SDL_EndGPURenderPass` 时以 `STOREOP_RESOLVE` 写入既有的 1× `hdrColor`/`oitAccum`/`oitWeights`，tonemap 仍只采样 1× 结果，因此曝光、ACES、截图路径与 `--msaa 1` 完全相同。
- **深度不 resolve**：SDL_GPU/D3D12 不支持解析深度，OIT 通道直接绑定多采样深度做逐样本深度测试；多采样纹理也不能带 `SAMPLER`，任何后处理只能读 resolve 后的 1× 目标。
- **配置与回退**：`--msaa 1/2/4/8`（默认 4），非法值（如 3）在参数解析阶段失败；启动时用 `SDL_GPUTextureSupportsSampleCount` 查询 HDR/深度（及 OIT 权重）格式，按 8→4→2→1 逐级回退并 warning。采样数启动时固定，resize 不改变。`--msaa 1` 不分配任何多采样目标，仍走 `STOREOP_STORE` 旧路径。
- **管线一致性**：scene 4 变体、OIT 2 变体、sky 与 overlay line 的 `multisample_state.sample_count` 跟随配置；shadow、tonemap、shadow-map debug 固定 1×。
- **质量与边界**：只有几何覆盖抗锯齿（球体轮廓、地面网格、透明玻璃边界），没有 alpha-to-coverage、sample shading 或深度 resolve；MASK 的 `discard` 轮廓不额外平滑，阴影贴图仍为 1×（边缘由 PCF 处理）；OIT 在多采样深度上逐样本测试，累加/权重 resolve 取平均，但合成仍是近似。
- **成本**：4× 每帧约 116 B/px；两帧在飞 1080p 约 458.8 MiB（较 1× +363.9）、1440p 约 815.6、4K 约 1835.2；8× 4K 约 3353.9 MiB。Release 720p/1080p/1440p 各档差异在会话噪声内，填充受限的 4K 从 1× 107.7 FPS 降到 4× 87.3 FPS（约 −19%），8× 88.3 FPS（带宽受限）。

## M2 点光/聚光（已完成）

- **导入**：读取顶层 `KHR_lights_punctual.lights[]` 与节点引用，每个引用节点按世界矩阵生成一个实例（位置 = 平移列，方向 = 世界 `-Z`）；同一盏灯被多个节点引用会产生多个实例。缺省白/强度 1/range 0，spot 内 0、外 π/4；角度导入即转余弦并把 `innerCos` 夹到 `outerCos + 1e-4`，越界引用、缺字段与未知 type 明确报错。
- **关键光**：场景中第一个 directional 取代内置太阳，方向/颜色/强度、阴影矩阵与天空太阳盘都来自它；没有 directional 时有灯但关键光强度为 0、跳过阴影通道并打印 warning；其余 directional 作为无阴影方向灯进入 punctual 数组。
- **上限与选择**：`light::kMaxPunctualLights = 8`，C++ 与 `SceneLightsPS` 共用同一数字；按 `intensity / max(dNear, 0.5)²` 稳定降序保留前 8（directional 的 dNear 记 0），`range > 0` 且 `dNear > range` 的灯直接丢弃；range 丢弃与上限丢弃分别计数，选择不随相机变化。
- **绑定与着色**：PS `b2, space3` 的 `SceneLightsPS`（528 B = counts + 8 × 64 B），scene 与 oit 片元共用同一绑定；直接光 BRDF 抽为 `shadeDirectLight()`，关键方向光保留原运算顺序，punctual 循环最多 8 次——point/spot 乘 `1/max(d²,1e-6)`，`range > 0` 时乘 UE4 距离窗让边界平滑归零，spot 再乘 `smoothstep(cosOuter, cosInner, dot(-L, axis))`。
- **阴影与单位**：仍只有关键方向光投影，点光/聚光不投影但照常参与直接光，BLEND 不投射；directional 按 lux 沿用内置太阳标度，point/spot 按 candela，`--light-scale` 只缩放导入灯（默认 1，0–1000）。
- **能量核对**：`light_probe.glb` 的三个等照度 pad（16 cd @2 m / 4 cd @1 m / 4 cd spot @1 m）中心在曝光 1.1 下同通道跨 pad 差 ≤2.1/255，曝光 0.5 下 ≤5.4/255（视角相关高光）；`--light-scale 0` 时只剩环境光且三处一致。
- **回退**：`--no-gltf-lights` 完全退回内置太阳与无 punctual 灯；无灯资产的所有既有基线保持逐字节一致。

## M2 实例化合批（已完成）

- **分组键**：`render/instance_batch.h` 是纯函数、可单测；剔除后的绘制列表按 `InstanceKey{firstIndex, indexCount, material, doubleSided}` 归组，key 按首现顺序成为一个批次。阴影管线恒为 cull-none，其键丢弃 `doubleSided` 以换更多合并。
- **实例数据缓冲**：世界矩阵与法线矩阵不再是 per-draw 常量缓冲，而是 vertex slot 1 的实例速率顶点流（`sizeof(shader::SceneDrawVS) == 144`，8 个 `float4` 矩阵列属性 + 4 B `skinOffset`，location 5..12；蒙皮管线改从顶点槽 0 读取 JOINTS/WEIGHTS，实例只读 location 7 的 `skinOffset`）；深度-only 的 shadow 顶点输入只声明 5..8。两个顶点阶段的 `num_uniform_buffers` 由 2 降为 1，绘制改用 `SDL_DrawGPUIndexedPrimitives(..., instanceCount, firstIndex, 0, firstInstance)`。
- **加载器复用几何**：合批的前提是「同一段索引区间」，所以解码以 `(mesh, primitive, 是否镜像)` 缓存几何区间，重复引用同一 mesh 的节点只追加 drawable、不再重复解码顶点/索引；镜像单独成段（绕序修正烧进索引缓冲）。日志 `Shared geometry: N mesh ranges back M draws` 直接给出复用率。
- **每帧重打包**：剔除先于分组，「不透明 | 透明 | 阴影投射」三段依次写入同一个 scratch 缓冲并把 `firstInstance` 偏移到当前写入位置，因此视锥剔除不会在缓冲里留空洞；容量 `2 × primitive 数`，每个帧槽一份 vertex + transfer 缓冲，只在该槽 fence 已等待后写入。
- **透明段是否合批取决于半透明路径**：`--no-oit` 走物体级远到近排序，透明段保持一批一实例（排序即绘制顺序）；OIT 打开后累加与顺序无关，透明段才允许合并（见上一节）。不透明段允许合并，代价是同键批次按首现顺序排布、全局前到后顺序被打乱（只影响 overdraw）。
- **对比与回退**：`--no-instancing` 让所有段都不合并，用于逐像素回归；实例缓冲/传输缓冲/管线创建失败按初始化错误报错。日志新增 `instances`/`batches`，两者之比即合批率。

## M2 天空立方图（已完成）

- **生成**：启动时用图形管线逐面逐 mip 离屏渲染解析天空（`sky_cube.slang`，与 IBL 共用 `sky_common.slang`），得到常驻的 512²×6 面×8 mip `RGBA16F` 立方图，48 个 pass、Release 约 2.2–3.0 ms、常驻 16.00 MiB。选 512² 是因为 `pow(cosθ,512)` 的太阳盘半强度半径约 3.0°，256² 每面只有约 8 纹素半径会显出块状。
- **采样**：`sky.slang` 不再逐像素求值，只保留逆 VP 求视线方向 + `SampleLevel(mip 0)`，`SkyPSUniforms` 由 160 B 缩到 64 B（只剩 `inverseViewProjection`）。
- **与 IBL 同源**：辐照度与镜面预过滤直接以这张天空立方图为源（`cube-linear` 采样器，linear/linear + CLAMP_TO_EDGE、`min_lod = 0`、`max_lod = 1000`），背景与反射不可能不一致；IBL 侧 55 个 pass。
- **深度与顺序**：天空是主 HDR 通道的第一笔，全屏三角形输出 NDC `z = 1.0`，管线 `enable_depth_test = true` + `compare_op = LESS_OR_EQUAL` + 关闭深度写，因此只命中仍为清屏深度 1.0 的像素；天空之后由 `bindSceneResources` 一次性绑定帧/材质/灯光、纹理与顶点/索引缓冲，不透明与 `--no-oit` 半透明随后绘制。M2-07 前天空画在不透明之后，需要手动恢复整套场景状态；改为通道第一笔后该状态恢复步骤已删除（纯透明场景在 `--no-oit` 下曾因此整片消失）。
- **回退**：立方图/采样器/管线/生成任一环节失败时打印 warning 并跳过天空绘制，背景退回 HDR 清景色，IBL 也随之回退半球环境光；`--no-ibl` 不影响天空。

## M2 图像化环境光 IBL（已完成）

- **预计算**：启动时用图形管线（无计算着色器）离屏渲染 3 组资源——漫反射辐照度立方图 32²（余弦加权半球 128 样本、源 mip 2）、镜面预过滤立方图 128²×8 mip（GGX 重要性采样 128 样本、按 NdotL 加权）、BRDF LUT 256²（`R16G16_FLOAT`，256 样本积分 (A,B)），全部以上一节的天空立方图为源。共 55 个 pass，Release 约 8.4–9.1 ms。
- **采样**：`iblParams.x` 开启开关、`.y` 为预过滤最大 mip；漫反射用 `albedo × irradiance`（存储值已含 1/π），镜面用 Karis split-sum `prefiltered × (F0·A + B)`，环境 Fresnel 用粗糙度近似避免全黑边缘。
- **绑定**：scene 片元新增槽位 `t6/s6`（辐照度立方图）、`t7/s7`（预过滤立方图）、`t8/s8`（BRDF LUT），三者与天空通道共用一个 `cube-linear` 采样器；scene 片元采样器数从 6 增至 9。
- **回退**：`--no-ibl`，或天空立方图/纹理/管线/预计算任一环节失败时，打印 warning 并退回半球环境光近似；两条路径都会绑定 1×1 占位立方图与 LUT，保证 9 个采样器槽始终合法。
- **统计**：日志输出各贴图尺寸/mip 数、pass 数、预计算耗时与常驻显存（约 1.30 MiB，不含天空立方图的 16.00 MiB）。

## M2 方向光阴影与调试（已完成）
- **阴影通道**：2048² `D32_FLOAT` 深度图（可调 256–4096）、方向光正交投影、按场景 AABB 拟合光空间范围、texel snapping 避免抖动；alphaMask 参与投射，BLEND 不投射。
- **接收**：世界空间 normal offset（默认 2 texel，沿朝光方向，兼容双面）、深度 bias（默认 0.0015）、3×3 PCF（半径可调）、光源视锥外直接视为可见；阴影只作用于直接光，环境光保留。
- **绑定**：scene 片元槽位 `t5/s5` 绑定阴影图与 nearest/clamp sampler；光矩阵与阴影参数经 `SceneFramePS` 推送，阴影通道复用 `SceneFrameVS`/`SceneDrawVS`/`SceneMaterialPS`。
- **统计**：日志输出光空间尺寸、深度范围、world/texel、caster 数；FPS 行含 shadow draw 数；bias/offset/PCF/分辨率均可通过 CLI 调整。
- **调试视图**：`--shadow-debug` 输出灰度阴影因子；`--shadow-map-debug` 用全屏 debug 管线直接采样 D32 阴影图，按线性深度做暖→蓝色带（近暖远蓝），空纹素用背景色并以 2px 边框标出方形有效区域，自动等比避免拉伸；`--shadow-frustum-debug` 在主 HDR 通道末尾以 `LINELIST` 叠加 48 个顶点（光源正交视锥 12 边 + 场景 AABB 12 边），alpha 混合、关闭深度测试，额外 1 次 draw。三个调试开关都会强制启用阴影通道；同时指定 map 与 frustum 时以 map 视图为准。

## M0 工程基线收尾（已完成，2026-10-27）

- **资源账本与泄漏报告（M0-22）**：`src/gpu/ledger.{h,cpp}` 是进程级、按 `SDL_GPUDevice*` 分桶的只读账本，八类 `ResourceKind`（buffer / texture / sampler / shader / graphics pipeline / compute pipeline / transfer buffer / fence）；`gpu::UniqueResource` 构造登记、`reset()` 注销、`release()` 停止计数，移动只转移不重复计数。关闭设备前打印 `GPU resource ledger: N live (…) | created C, released R, peak P`，正常运行两配置都是 `0 live`（本门禁 262/262/117）；N≠0 时 Debug 退出码 1、Release 只 warning。`--leak-probe` 故意泄漏一个 4 KiB buffer 来证明检测器有效：两配置都打印 `1 live (buffer 1, …)`，Debug 退出 1、Release 退出 0。口径不含 SDL 内部命令缓冲、交换链与驱动资源。
- **Debug 断言与运行期信息（M0-07）**：`src/core/log.h` 的 `MR_ASSERT` / `MR_ASSERT_MSG` / `MR_VERIFY`——Debug 失败打印 `Assertion failed: <expr> at <file>:<line>` 后 `std::abort()`，Release 下 `MR_ASSERT*` 不求值、`MR_VERIFY` 仍求值并在失败时 `fatal`；不触发交互式断点，脚本可按退出码判定。启动行 `Runtime: Debug | assertions on` / `Runtime: Release | assertions off`。自检：`mr_tests --assert-fail` 在 Debug 退出码 3 并打印断言文本，Release 退出码 0 并打印「未求值」。
- **多资源批量上传（M0-17）**：`--upload-probe` 一次提交 32 个 buffer（含一个 96 KiB buffer 的两段非零目标偏移）+ 8 张 64×64 RGBA8 四 mip 纹理（每张拆成 level 0 与 level 1–3 两个作业）= 56 个作业全部不等待即返回，再逐个 `uploadComplete`/`releaseUpload` 并回读与 CPU 参考逐字节比对（`479232 bytes matched`），账本回到基线。本轮 Release 在首个等待前完成 55 个、Debug 56 个（跨运行有 1 个作业的时机抖动），Debug `--gpu-debug` 0 验证错误。
- **按 key 的管线缓存（M0-18）**：`src/gpu/pipeline_cache.h` 的 `GraphicsPipelineKey`（shader 对象身份 + 顶点布局 + 管线种类 + 双面/剔除 + 颜色目标数量与格式 + 深度格式与比较/写 + 采样数）与模板 `KeyedCache::acquire(key, factory)`（命中 ++hits、未命中调工厂 ++misses，`clear()` 释放所有权）。`createScenePipeline`/`createShadowPipeline` 走缓存并由缓存独占生命周期，天空/全屏/叠加管线仍直接创建；初始化打印 `Pipeline cache: 7 miss(es), 0 hit(s), 7 live`。
- **CPU 分段计时与 GPU 计时接口（M0-21）**：`--pass-timings` 采样 8 段（`draw list`/`shadow`/`scene`/`OIT`/`bloom`/`tonemap`/`FXAA`/`shadow map debug`）与帧 CPU，环形 240 帧，退出前打印 mean/median/max。720p 240 帧实测：八段合计 mean 0.290 ms，帧 CPU 16.287/16.632/21.519 ms（vsync 60 Hz 主导），`shadow map debug` 未启用时 0 sample。GPU 侧只留接口：`src/render/gpu_timing.h` 的 `GpuPassTiming` 与恒 false 的 `gpuPassTimingAvailable()`，启动明确打印 `GPU pass timing: unavailable (SDL_GPU has no timestamp query API; interface reserved)`，不伪造数字。默认不打印，开与不开该开关的截图逐字节一致。
- **构建期 DXIL 验证（M0-05）**：host 工具 `tools/dxil_validate.cpp` 运行期 `LoadLibrary(dxil.dll)` 取 `CLSID_DxcValidator`，对构建图里的 37 个 DXIL 容器逐个 `Validate`，`--selftest` 还要求把容器截短 1 字节后必须被拒（本轮 `7196 -> 7195 bytes`，validator `0x80AA000D`）；校验挂在 `mr_shaders` 的 `dxil-validated.stamp` 上，失败即中断构建。`vcpkg.json` 显式登记 host 侧 `directx-dxc`，CMake 用其 `Microsoft::DXIL` 目标定位 `dxil.dll`。**签名不可得**：DXC 1.9 的 `dxil.dll` flags 0，`Validate` 默认与 `InPlaceEdit` 两种 flags 都返回逐字节不变、无 `SIGN` part 的容器，DXC 2026 的 `dxc.exe` 自身产物同样无 `SIGN`，DXC 1.8 validator 又以 `0x80aa0009` 拒绝 Slang 1.9 的 DXIL；因此本项以「构建期验证」结项，无开发者模式机器的运行验证留到 M4-04 发布包测试（M4-04 已重估：包内 0/37 个容器带 `SIGN` part，仍未解决）。
- **窗口专项（M0-27）**：`out/m0-27-window.ps1` 做 20 轮真实焦点切换（先探测一次合成 Alt+Tab，被系统接受但不计入 20 对），日志必须成对出现 20 次 `Window focus lost`/`gained` 且顺序正确，标题栏确认飞行模式保持、失焦释放鼠标相对模式且无残留捕获；`WM_CLOSE` 退出码 0 且日志以干净账本收尾；随后 Release/Debug 各 5 轮 `--hidden --frames 120` 退出重开，每轮退出码 0、无残留进程、含 `Scene summary` 与 `Resident GPU memory`、账本 `0 live`。10 分钟长稳仍由 `out/m3-10-soak.sh` 承担，resize/最小化/全屏由 `out/m3-08-window-stability.ps1` 承担。
- **门禁与默认零变化**：`out/m0-close-verify.sh` 按 preflight（无残留 `mr.exe`，否则 clean 构建会 `LNK1104`）→ clean Release/Debug 构建 → DXIL 验证 → 正常运行 → 泄漏/断言/上传探针 → 分段计时与截图中性 → `m0-27-window.ps1` → 内嵌完整 `out/m3-11-verify.sh`（其内部再内嵌完整 `out/m3-10-verify.sh`）→ CTest Debug/Release 的顺序执行，末行 `M0 close verify: PASS`。M3-11/M3-10 的全部像素基线、23 用例矩阵、异步/同步与 LOD0 孪生门继续逐字节一致，着色器普查 `baseline 78, current 78` 且相对 M3-10 快照仍只有 M3-11 改动的 6 份、0 新增/0 删除；CTest Debug/Release 4/4。机制见[架构分析](docs/architecture.md) §5.26，偏离登记见 §12 第 34 条。

## M1-08 资产注册表（已完成，2026-10-27）

- **它是什么**：`src/asset/registry.{h,cpp}` 的 `asset::AssetRegistry` 是主线程持有、由 `Renderer` 拥有的**纯 CPU 侧**登记表——它不创建也不持有任何 GPU 对象，只记账 token 与字节。条目的键 `AssetKey` = 规范化绝对路径 + `sceneIndex` + 文件字节数 + mtime + ktx2/draco 选项位（Windows 下整串 ASCII 小写折叠），路径规范化从资产根守卫里外提成 `src/asset/path.{h,cpp}`，被导入器与注册表共用。命中即把该条目保留的 `SceneMetadata` 快照拷回、把它持有的 GPU 句柄 move 进显示位，跳过 worker 解码与全部上传作业。
- **GPU 归属**：真正持有顶点/索引/morph 增量 buffer 与图片纹理的是 `Renderer::RetainedScene`（move-only 的 `gpu::UniqueResource`），注册表条目只是把它 move 进来/搬出去；`vertexBuffer_`/`indexBuffer_`/`morphDeltasBuffer_`/`imageTextures_` 仍是「借来显示」的引用。因此不存在「注册表和渲染器各持一份句柄」的双释放风险，句柄生命周期只有一条路径。
- **跨模型共享图片视图**：视图 token 是 `源路径键|格式b/r·通道s/l·法线n/-·mip模式k/c/g|宽x高|级数`（`Renderer::imageToken`；k = BC7 链直传、c = CPU 链、g = GPU 生成），不同模型引用同一张贴图时第二个条目直接复用已驻留的纹理（`2 image view(s), 2 shared`），共享视图引用计数归零才随条目释放；关闭注册表时 token 改用单调序号，保证任何两次视图都不会相撞。SDL 3.4.14 没有 texture view API，所以「共享」是共享整张纹理对象，不是共享显存块。
- **淘汰**：LRU，只在**换入点**触发（`retireAfterSwap`，由 `MR_ASSERT` 钉住这是唯一淘汰时机）；正在显示与正在分帧上传的条目 `pinned` 永不淘汰，选不出受害者就停——`--registry-gpu-mib 0` 因此不会空转。默认 `--registry-capacity 3`（含正在显示那条）与 256 MiB 合计上限，超预算按 LRU 丢整条。
- **实测**（640×360、隐藏、`--novsync`、`--animation-time 0 --animation-paused` 钉位，同会话三轮中位）：`pbr_showcase → lights → pbr` 的命中换入是 `Asset registry: hit pbr_showcase.glb | decode skipped 8.28 ms | upload skipped 2.17 MiB`，配合 `Scene swap: 11.19 ms | 0 upload job(s), 2.17 MiB on the device`、`Upload window: 0 frame(s)`；总墙钟 11.38 vs 未命中 34.58 ms，其中两条路径同付的「安装段」（派生状态 + 管线与绑定 + 记账）就占 11.24 ms，注册表真正负责的那段（解码 + 每一帧上传）是 0.11 vs 24.09 ms（**219×**，`scale_block` 档 107×、总墙钟 12.3×）。
- **一致性**：`--no-asset-registry` 与当前默认逐字节一致（六份冻结 720p 基线 6/6，`--no-bloom --no-fxaa` 口径）；`A→B→A` 的第二次 A、首次 A 与单独直接加载 A **三份截图逐字节一致**；`--registry-capacity 1`/`--registry-gpu-mib 0`/`--no-asset-registry` 三臂 9 份截图与默认臂对应帧逐字节一致，且前两个臂的账本与绕过路径完全同形（`created 397, released 397, peak 123`）——「留不住」在资源轨迹上就等于关闭。进程退出 `GPU resource ledger: 0 live`。零着色器改动，78 份产物与 M3-11 快照一致；内嵌完整 `out/m0-close-verify.sh`、`out/m3-04-stability.sh` 与 M3-10 长稳换入段全部通过。
- **统计口径**：`Asset registry: N entry(s), H hit(s), M miss(s) | decoded D MiB skipped, uploaded U MiB skipped | evictions E | retained R MiB` 里 `decoded skipped` 按「worker 本会产出的全部 CPU 载荷」计（保留元数据 + 快照丢掉的重数组），不是只算保留字段；缓存多留的字节走独立的 `Asset registry: N entry(s), X MiB retained beyond the displayed scene` 行，与 `Resident GPU memory:`（仍只算当前显示场景 + 固定目标）**相加**才是设备总量，M3-10 的 1.5 GiB 预算门继续只读后一行。
- **已知限制**：键含字节数与 mtime，但**不做文件监听**——同一文件被原地改写后能否命中取决于 mtime/大小是否变化，没有主动失效、TTL 与磁盘校验；跨模型只共享图片视图，几何仍各存一份（无顶点级去重）；`--no-async-load` 的同步路径同样成键、插条目，但那条路径没有运行期二次加载，所以只有插入与 miss、不会命中；注册表不做流式 LOD 与按需释放，条目只能整条淘汰。逐条见架构 §12 第 35 条与清单 M1-08 快照。

## M4-06 第三方声明（已完成，2026-10-28）

- **它是什么**：一份**可机器核对**的第三方声明，不是抄来的清单。交付物是仓库根的 `LICENSES/`（30 份逐字许可文本、493,986 字节）与[第三方许可与声明](docs/third-party-licenses.md)（14 端口依赖表、代码三层去向、双许可取支、义务清单、sha256 普查、86 份资产逐名登记（M4-06 结项时；M5-06 起 152 份，M6-01 起 156 份）、发布包交付要求）。零源码改动、零新增 CLI、零着色器改动。
- **四条真源**：`out/vcpkg_installed/vcpkg/status`（安装闭包与版本）、各端口 `share/<端口>/vcpkg.spdx.json` 里 `SPDXRef-port` 的 `versionInfo`/`licenseConcluded`/`homepage`、`share/<端口>/copyright`（vcpkg 随包安装的逐字文本，`LICENSES/` 每一份的唯一来源）、`out/build/x64-release/build.ninja` 的 `build bin\mr.exe:` 链接行（真正进 exe 的 `.lib`）。文档一次都不自己写版本号或 SPDX 表达式。
- **取支是写出来的，不是猜出来的**：`zstd` 取 **BSD-3-Clause**、明确不采用 GPL-2.0-only 支（本项目作为闭源发布物时的关键选择）；`stb` 取 MIT、`glm` 取 MIT 而不采用带军事限制句子的 Happy Bunny 支；`tinygltf` 的 `BSL-1.0` 归属 vcpkg 配方文件而非上游。vcpkg 的聚合表达式与我们的取支分列两栏，避免读成「改动了许可」。
- **实测而非默认**：`bin/` 下 **0 个 `.dll`**（静态 CRT + 六份静态 `.lib`，运行期不加载任何第三方二进制）；Apache-2.0 的 `NOTICE` 转递义务按安装树里 **0 份 `NOTICE*`** 落实；86 份资产全部自产（M4-06 结项时；M5-06 起 152 份，M6-01 起 156 份），唯一非脚本产物是随初始提交就在的 `assets/textures/checker.bmp`。
- **门禁**：`bash out/m4-06-verify.sh` 六段——Release 构建 → Release CTest 5/5 → 30 份文本与安装树 `cmp` 逐字节 → `tools/check_licenses.py` 把文档五个面重派生比对（`0 failure(s)`）→ 78 份着色器产物对 M3-11 快照 0 变化 → 内嵌完整 `out/m1-08-verify.sh`（→ M0 收尾 → M3-11 → M3-10 → M3-09）——末行 `M4-06 verify: PASS`、退出码 0（`out/m4-06-verify-2026-10-28.log`）。日常最便宜的一次核对是 `python tools/check_licenses.py`，不需要构建。
- **已知限制**：声明钉在安装树快照上，换 baseline、换三元组、加端口或往 `assets/` 放文件都必须重跑门禁，失败模式是「文档过期」；KTX 的 16 份捆绑文本整套镜像，不做逐对象归属；`mr` 自有代码的许可证仍未选择，运行期不打印声明、不产出 SBOM。机制见架构 §5.28，偏离登记见 §12 第 36 条，验收数字见清单「M4-06 第三方声明验收快照」。

## M4-07 稳定性（已完成，2026-10-29）

- **它是什么**：设备丢失与崩溃不再「静默退出」。[`src/core/failure.h`](src/core/failure.h) 把 SDL_gpu 3.4.14 里不存在的设备丢失信号变成**纯文本分类**（有序字面匹配：`Transient` / `TerminalDevice` / `TerminalInternal` / `Configuration`），只有瞬态跳帧继续，其余写一行 `Failure class: <Class> stage=<stage> policy=terminate` 并终止；**不重建设备**，恢复靠进程重启。
- **留下什么**：`--log-file` 的链式 sink 让 stderr 行形状在开关前后逐行不变（62 种）；文件里每行带时间戳/等级、会话首尾标记与逐参数 `[argv]`。崩溃时 stderr 与日志文件各写一块 10 字段冻结顺序的信息块（`reason / build / argv / frames / failure / gpu / ledger / exception / teardown / stack / last log`），栈最多 24 帧、函数名离线用 `bin/mr.map` 查，**不引入 `dbghelp`、不写 minidump、不加载任何 DLL**。
- **怎么验的**：`--inject-failure` 在已存在的检测点注入同形失败（一枪、且必须落在真实渲染帧内），`--incident-arm` 在设备、账本与日志环都活着时真崩；5 个注入阶段 × 两配置 + 5 个崩溃臂全部按退出码与块形状断言（`nulltexture` 退出 0、终止臂退出 1、Debug 崩溃 3、Release fastfail `0xC0000409`）。
- **门禁**：`bash out/m4-07-verify.sh` 九段——两配置构建 + CTest 5/5 → 分类器与格式化单测 → 日志 sink → 注入臂 → 崩溃臂 → 13 次重启落进同一追加文件 → 请求 660 s 的长稳（实跑 809 s / 224,136 帧 / 44 次心跳、提交字节 +0.09 %、0 校验错误）+ 无 sink A/B → 78 份着色器产物 0 变化 → 内嵌完整 M1-08 门禁——末行 `M4-07 verify: PASS`、退出码 0（`out/m4-07-verify-run4-pass.log`）。所有启动点显式钉 `--driver direct3d12`（M4-09 默认翻转后的纪律）。机制见架构 §5.29，数字见 §10.16，偏离见 §12 第 39 条，验收数字见清单「M4-07 稳定性验收快照」。
- **已知限制**：不做设备重建；分类依赖错误文本（SDL 无丢失信号），兜底是保守的 `TerminalInternal`；长稳不设性能预算，墙钟会随标定漂移超过请求值（809 s vs 660 s）；信息块不含 minidump/完整符号，函数名要拿 `bin/mr.map` 离线查。

## M4-04 发布打包（已完成，2026-10-29）

- **它是什么**：把「在构建树里能跑」变成「一个解压即用的包能跑」。交付 `out/dist/mr-0.1.0-windows-x64.zip`（8,989,220 B，sha256 `345552fd255f6883c8fbfe0ffb91dd969eb3b603a48a9c866355300934d7b924`）：134 份文件 = 1 个 `mr.exe`（6,057,472 B，静态 CRT、零 DLL）+ 1 个 `mr.map` + 74 份着色器产物（37 `.dxil` + 37 `.spv`）+ 27 份资产 + 30 份许可文本 + 包根一份 `third-party-licenses.md`。`bash out/m4-04-package.sh` 调 `cmake --install` 落白名单 stage，再用 `out/m4-04-zip.py` 压成条目排序、固定 1980-01-01 时间戳的确定性 zip；同一份构建产物两次打包逐字节相同，跨构建不承诺（PE 自带链接时间戳，同尺寸不同 sha256 是正常的）。
- **版本单一真源**：`project(mr VERSION 0.1.0)`，`MR_VERSION_STRING` 只挂在 `mr` 目标上，`src/app/main.cpp:850` 的启动行改成 `"mr " MR_VERSION_STRING " | SDL …"` 且输出字节不变（门禁仍 grep 原文 `mr 0.1.0 | SDL`）。PE 资源由 `src/app/mr.rc.in` 经 `configure_file @ONLY` 生成：FILEVERSION/PRODUCTVERSION `0,1,0,0`、八个冻结字符串、语言 0x0409、代码页 1200；图标 `packaging/mr.ico` 由 `tools/generate_icon.py` 确定性生成（纯标准库、无外部素材，6 个尺寸 16/32/48/64/128/256，32 位 BGRA DIB + AND mask，370,070 B），门禁把生成器重跑到临时文件再 `cmp`，证明图标可复现且自产。RC 让 exe 从 5,686,272 涨到 6,057,472 B、map 从 7,701,373 涨到 7,701,989 B；导入表仍恰好是 11 个 Windows 系统 DLL。（**2026-11-01 S3 后就地标注，本条记录不改写**：写作时这两处路径在 `src/app/`；M7-00 拆分 S3 已把 CLI 迁到 `sample/app/`，现居 `sample/app/main.cpp` 与 `sample/app/mr.rc.in`，`configure_file` 现居 `CMakeLists.txt:335`。搬迁逐字节不变，因此 S3 没有推移过任何行号——本条引用的 `:850` 之所以不等于今天的行号，是 M4-04 之后的里程碑继续改过 `main.cpp` 的结果（启动 `logInfo` 现居 `:874`），与 S3 无关；`mr.map`/`mr.exe` 的字节数同样只反映 M4-04 当时那次构建，重新打包不在 S3 范围内。）
- **安装是白名单不是目录拷贝**：`install(FILES ${MR_SHADER_OUTPUTS} DESTINATION shaders)` 按配置期登记表装 74 个产物，构建目录里 4 个已退役、没有 `.slang` 源的 `ibl_env.*` 孤儿既不进包也不删（`out/m4-07-shader-md5.txt` 的 78 行对包内 74 份按名字取交集比对，0 变化、0 缺失）；`assets/` 排除 `.gitkeep` 装 27 份（比 M4-06 普查的 28 份少一份占位文件）；`LICENSES/` 30 份、`docs/third-party-licenses.md` 放包根，使文中 `LICENSES/…` 的路径语义在包内成立。包里零 `.dll`/`.pdb`/`.d`/`.slang`/`.lib`/`.exp`/`.ilk`、零测试 exe、零构建工具。
- **干净环境近似**：本机没有「只装 Windows 的干净机器」。可证明的是四条叠加——静态 CRT + 零 DLL（包内唯一可执行文件是 `mr.exe`）、导入表只有系统 DLL（钉成白名单，多一个即失败）、解压到仓库之外、清掉 `SDL_*`/`VK_*`/`MR_*`/`VCPKG_*` 并把工作目录换到包外。同一个 exe、同一组参数（1280×720、40 帧、`--gpu-debug`、默认后处理、可见窗口、`--screenshot` 绝对路径）在构建树与包内各跑一对：默认臂（不传 `--driver`，断言 `GPU driver: vulkan`、`Shader format: SPIR-V`）与显式 `--driver direct3d12` 臂的截图都**逐字节相同**（3,686,538 B），两臂退出码 0、账本 `0 live`、0 验证错误，包内日志不含任何仓库路径。
- **缺输入的报错**：在包的**副本**上做，原件不动——删 `shaders/` 退出 1，日志含 `SDL_LoadFile failed for …shaders/scene.vert.dxil` 与 `Failure class: TerminalInternal stage=import policy=terminate`；删 `assets/` 退出 1，日志含 `Async load failed … pbr_showcase.glb` 与 `Load failed: nothing to draw.`。两臂都用 `--hidden --driver direct3d12`（视口无关、可重复）。
- **DXIL 签名重估（仍未解决）**：不引入新签名器——本机没有可用的 DXIL 签名路径（`directx-dxc` 1.9 与 2026 的 `dxc.exe` 都不产 `SIGN` part；Authenticode 的 `signtool` 签 PE 不签 DXIL）。重估的产物是一条可复现的普查 `out/m4-04-dxil-census.py`：包内 37 个 DXIL 容器全部 `DXBC` 魔数、含 `DXIL` part、**0/37 带 `SIGN` part**（part 直方图 SFI0/ISG1/OSG1/PSV0/STAT/HASH/DXIL 各 37）。结论照旧：关闭开发者模式的机器上 D3D12 路径仍未验证，发布说明必须写明默认路径（Vulkan/SPIR-V）不受此影响。
- **门禁**：`bash out/m4-04-verify.sh` 九段——两配置干净构建（警告 0）+ CTest 5/5 → PE 身份（版本字段、图标组/图数、导入白名单、启动行）两配置各一次 → 打包两次（两棵 stage 树逐字节相同、恰 134 份且类别数量冻结、零禁用产物、每份与真源 `cmp`）→ 两个 zip 逐字节相同 + 解压树与 stage 树相同 → 干净环境两后端各一对截图 + 包内日志无仓库路径 → 缺输入两臂 → DXIL 普查（0/37）→ 74 份包内着色器对冻结快照 0 变化 → 内嵌完整 `out/m1-08-verify.sh` 链（内含 M3-04 稳定性 → M0 收尾 → M3-11 → M3-10 → M3-09）。实跑 `M4-04 verify: PASS`、退出码 0（`out/m4-04-verify-run1.log`）。**没有 freeze 通道**：不录新基线、不写历史快照；全部段通过后才把验证过的 zip 复制到 `out/dist/`。

## M4-05 CI 化（已完成，2026-10-29）

- **它是什么**：一条**在托管 Windows runner 上每次 push/PR 都跑**的无 GPU 检查，以及证明「CI 与本机门禁是同一件事」的入口点。`tools/ci_windows.sh` 是唯一实现，workflow 与本机门禁除日志目录外调用同一条命令行：两配置 presets 配置与编译（警告 0）、两配置 `ctest` 5/5、74 份着色器产物普查（37 `.dxil` + 37 `.spv` 存在且非空、`dxil-validated.stamp` 不早于任何 `.dxil`）、37 个容器用 `dxil.dll` **当场复验**、`mr.exe --help` 冒烟（在 `SDL_Init` 之前返回，不需要设备）。末行 `ci: M4-05 CI: PASS`。
- **workflow 与它不做什么**：`.github/workflows/ci.yml`（仓库首个 `.github/`）是 `windows-latest` 单 job：checkout → 按 `vcpkg.json` 的 `builtin-baseline` clone/bootstrap vcpkg → `actions/cache@v4` 缓存二进制包 → workflow 自检 → 入口点 → 失败时上传 `out/ci-logs`。**CI 不跑任何像素/性能/长稳臂**（托管 runner 无 GPU），也不出包、不重跑第三方声明——那些继续由本机 `out/*-verify.sh` 承担。
- **结构由机器守住**：`tools/check_ci_workflow.py`（纯标准库，不依赖 PyYAML）对 workflow 做 35 条文本不变量（唯一 `windows` job、`runs-on: windows-latest`、超时、`permissions`/并发、checkout/cache/upload 的版本与形状、入口点恰好调用一次、所有 `uses:` 必须带版本 tag），对 `.gitattributes` 做 12 条行尾断言（脚本 LF、`.bat` CRLF），并把 `--screenshot`/`m1-08-verify`/`ubuntu-`/`macos-`/`--driver` 列为禁止串。〔M4-02 起两个 job、60 条；M4-03 起三个 job（`windows-latest`/`ubuntu-24.04`/`macos-14`）、81 条文本不变量 + 12 条行尾断言，`ubuntu-` 与 `macos-` 都移出禁止串、runner 版本由 job 表钉住。〕它证明「该有的一样不少、不该有的一样没有」，不证明 YAML 语义。
- **产物清单不由脚本猜**：配置期 CMake 写出 `<build>/shader-manifest.txt`（74 个登记产物名）与 `<build>/ci-info.txt`（`slangc=`/`dxil_dll=`），普查器与验证器都读它们，不 glob 目录、不猜 vcpkg 布局——本机构建树里那 4 份退役 `ibl_env.*` 因此只报告（`extra=4`）、不误判。
- **门禁**：`bash out/m4-05-verify.sh` 六段——静态/自检 → 入口点端到端（both 配置，逐条 grep `ci:` 汇总）→ 普查器三负臂（缺产物/stamp 过期/清单截短都必须 exit 1）→ 检查器三负臂（删入口点/换 `ubuntu-latest`/取消版本钉都必须 exit 1）→ 74 份产物对 `out/m4-07-shader-md5.txt` 0 变化（未登记产物只许是 4 份退役件）→ 内嵌完整 `out/m1-08-verify.sh`——末行 `M4-05 verify: PASS`、退出码 0（`out/m4-05-verify-run1-pass.log`）。**没有 freeze 通道**。
- **已知限制**：**托管 runner 上的首次运行还没发生**——`.github/` 是本次新建、尚未推送，本里程碑只能证明同一份脚本在本机全绿与 workflow 结构自检，hosted 镜像的 VS 版本、vcpkg 全量构建耗时与缓存命中未验证；Linux job 已于 M4-02 接入（`ubuntu-24.04`；M4-02 起检查器是 60 条、`ubuntu-` 不再是禁止串），macOS job 自 M4-03 起接线（`macos-14`、检查器 81 条、`macos-` 移出禁止串）但其托管首跑同样未发生；分支保护与必需检查是仓库设置，属作者动作。机制见架构 §5.32，偏离见 §12 第 41 条，验收见清单「M4-05 CI 化验收快照」。

## M4-08 文档与发布说明（已完成，2026-10-29）

- **它是什么**：0.1.0 的[发布说明](docs/release-notes.md)——「发布物」七键表（版本、包名、字节、sha256、文件、着色器、单元测试）、运行要求（Windows x64、Vulkan 或 D3D12、静态 CRT 零 DLL、DXIL 未签名对 D3D12 的影响、默认后端）、构建与验证入口、能力清单、性能基线引用、资产规范、已知限制与许可去向。不重测任何数字：性能一节只引用架构 §10 的实测值与日期，并写明「不构成跨机器预算」。
- **检查器只核对「文档与磁盘一致」**：`tools/check_docs.py`（纯标准库）六条判据——7 份 Markdown 的相对链接全部解析（0 断链）、根 README 与 `docs/README.md` 都链到发布说明、README「主要 CLI」表 79 个 flag 全部出现在 `mr.exe --help`（该文本实测 80 个 `^  --` 选项行；M4-08 结项时为 69/70，M6-04 的 `--material-tier` 抬到 75/76，M6-03 的四条 `--ssao`/`--no-ssao`/`--ssao-intensity`/`--ssao-radius` 抬到 **79/80**。分母取检查器打印的那条 `ok cli: 79 flag(s)`，`--help` 的行数只作旁证，两个基数不同源——`--help` 自己那一行不在表里）、发布物七键与 zip 真源一致、包内 134 份的类别分解等于 M4-04 冻结、禁串（未完成标记）与机器路径（5 处既有记录按名单钉住、只许不新增）。它不渲染、不截图、不跑门禁。
- **门禁**：`bash out/m4-08-verify.sh` 四段——静态 + 增量 Release 构建 + `--help` 冒烟 → 检查器真跑（`0 failure(s)`）+ `--selftest`（4/4 注入失败被抓住）→ 三个外部负臂（改错 sha256 / 插断链 / 插不存在的 flag，各恰好 1 条失败）→ 内嵌完整 `out/m1-08-verify.sh` 链——末行 `M4-08 verify: PASS`、退出码 0（`out/m4-08-verify-run1-pass.log`）。**没有 freeze 通道**，零源码改动、零安装规则改动（zip 仍是 134 份 / 8,989,220 B）。
- **已知限制**：发布说明不装进 zip（会改变 M4-04 冻结的 134 份与哈希，属作者决定）；链接检查只看文件存在、不校验锚点与语义；CLI 核对只证明「README 提到的选项都存在」，不证明帮助文本的每个选项都被文档覆盖；扫描面是 `docs/` 6 份加根 README 共 7 份。机制见架构 §5.33，偏离见 §12 第 42 条，验收见清单「M4-08 文档与发布说明验收快照」。

## M5-01 材质着色扩展（已完成，2026-10-30）

![Material shading extensions](docs/images/m5-01-material-shading.png)

- **它是什么**：把 Khronos 的三个材质着色扩展接进同一条前向管线——`KHR_materials_unlit`（只输出 baseColor）、`KHR_materials_ior`（替换电介质 f0）、`KHR_materials_specular`（缩放并染色 f0/f90）——并保持**未启用扩展的资产逐字节不变**。材质纹理槽 5→7（槽 5 = specular 线性取 A，槽 6 = specularColor sRGB 取 RGB），`SceneMaterialPS` 224→320 B，scene/OIT 片元的采样器槽 9→11（shadow 仍只绑 baseColor）；三个开关以 `extensionParams.z` 的位域传递（bit0 unlit、bit1 ior、bit2 specular），关闭时不进入任何新分支。源码是 `src/asset/gltf.{h,cpp}` 的解析/校验、`src/render/shader_types.h` + `shaders/include/mr_shared.slang` 的布局、`src/render/renderer.{h,cpp}` 的两张默认纹理与绑定、`shaders/include/scene_shade.slang` 的 `fresnelSchlickF90`/`fresnelSchlickRoughnessF90`/unlit 早退。机制见架构 §5.36。
- **着色公式**：`dielectricIor = ((ior−1)/(ior+1))²`；`dielectricF0 = min(dielectricIor·specularColor, 1)·specular`、`dielectricF90 = specular`；再与金属项合成 `f0 = lerp(F0, baseColor, metallic)`、`f90 = lerp(F90, 1, metallic)`。直接光/punctual 用 `fresnelSchlickF90`，漫反射权重 `(1−maxComponent(F))·(1−metallic)`；IBL 用 `fresnelSchlickRoughnessF90`，环境镜面 `prefiltered·(f0·A+f90·B)`。`ior=0` 按规范取 F0=1（legacy specular-glossiness），`ior=1.5` 与旧的 F0=0.04 精确等价——实测同位置单球 A/B 为 **0/921,600 像素不同**。unlit 在 alphaMask discard 与调试视图之后返回 baseColor，不采样 emissive、不参与光照，但仍投射 MASK 阴影。
- **导入与夹具**：三者进入 `extensionsRequired` 白名单；`ior` 缺省 1.5、只接受 0 或 ≥1，`specularFactor ∈ [0,1]`，`specularColorFactor` 可 >1 且先乘纹理再 clamp；两张新纹理沿用核心 textureInfo 的 `texCoord`/`KHR_texture_transform`/索引校验，畸形输入点名材质失败。`assets/models/material_shading_showcase.glb`（6,892 顶点 / 38,406 索引 / 9 图元 / 9 材质 / 2 图 / 1 方向光）展示地面 + 8 球：Plain、Unlit、Air 1.0、Water 1.33、Diamond 2.42、No specular、tinted ruby specular、Combined；`tests/fixtures/material_shading_extensions.glb`（7 材质、三扩展同写 required）与六个 `material_bad_*` 负向夹具进 `mr_gltf`/CTest。
- **怎么验的**：同位置单球 A/B 在 D3D12 上逐臂对 `plain` 比像素——`ior10` 2,124 px（max 51）、`ior242` 2,216（22）、`spec0` 2,183（55）、`spec08` 2,151（30）、带 specularColor 纹理的 `speccheck` 2,077（32）、`unlit` 2,235（190），全部落在球体包围盒 (613,330)–(666,383)；`spec08` 与 `speccheck` 的差异只要纹理接通就出现（2,169 px、max 27），证明 specularColorTexture 真的被采样。unlit 的光照无关性用 `--no-bloom --no-fxaa` 的 lit vs `--light-scale 0` 证明：unlit 球 **0/1,793 像素不同**，左右两个 PBR 邻球分别 1,680（max 162）与 995（max 114）。12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变，证明扩展关闭时的默认画面没有移动。
- **门禁**：`bash out/m5-01-verify.sh` 七段——静态不变量 → 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests` → 74 份现役产物对 `out/m5-01-shader-md5.txt`（78 行，只许 4 份退役 `ibl_env.*` 缺席）+ 六份 delta 复核 → SPIR-V 普查 `--check` → 12 条像素臂 → 两后端 showcase 截图 + unlit 光照无关 A/B → `check_docs.py` + `check_licenses.py`——末行 `M5-01 verify: PASS`、退出码 0（`out/m5-01-verify-run3-pass.log`；两次失败尝试保留为 `out/m5-01-verify-run1-fail.log` 与 `out/m5-01-verify-run2-fail.log`，都是静态段里写错的 renderer 字段名，运行时各段当场已全绿）。**没有 freeze 通道**：不录新基线、不写历史快照。
- **已知限制**：只实现 unlit/ior/specular（clearcoat/sheen/anisotropy/iridescence 已由 M5-02 补上）；transmission/volume 系列在本里程碑仍按「used=警告、required=失败」（M5-03 起已实现，见下文「M5-03 透射材质扩展」；diffuse transmission 与 dispersion 见「M5-04 材质扩散透射与色散」）；`unlit` 与 ior/specular 并存按规范以 unlit 为准并 warning；只有 UV0；`specularColor` 是 sRGB、`specular` 是线性且强度取 A 通道，两者不能互换；`f0` 的 clamp 必须先于乘 `specularFactor`；扩结构让 scene/oit/shadow 的六份着色器产物重编译（shadow 纯因 uniform 偏移），新累积快照是 `out/m5-01-shader-md5.txt`、六份旧→新哈希在 `out/m5-01-shader-delta.txt`；M4-04 的 134 文件冻结包不重打包，未来按新资产表出包会变成 135 份（资产普查 86→94 份、18,860,736→19,205,496 B）；M5-02（2026-10-30）起再增 12 份普查资产（1 个 showcase 进包），未来出包因此是 136 份 / 29 份资产、普查 106 份 / 19,745,336 B；M5-03（2026-10-30）起再增 12 份普查资产（1 个 showcase 进包），未来出包为 139 份 / 30 份资产、普查 118 份 / 20,164,264 B（冻结包本身仍是 134 份，不重打包）。偏离见架构 §12 第 45 条，验收数字见清单「M5-01 材质着色扩展验收快照」。

## M5-02 材质层扩展（已完成，2026-10-30）

![Material layers](docs/images/m5-02-material-layers.png)

- **它是什么**：把 Khronos 的四个材质层扩展接进同一条前向管线——`KHR_materials_clearcoat`（独立清漆层，带自己的法线与粗糙度）、`KHR_materials_sheen`（布料式掠射瓣）、`KHR_materials_anisotropy`（各向异性直接光镜面）、`KHR_materials_iridescence`（薄膜干涉 Fresnel）——并保持**未启用扩展的资产逐字节不变**。材质纹理槽 7→12，`SceneMaterialPS` 320→544 B（新增 `clearcoatParams@96`、`sheenParams@112`、`anisotropyParams@128`、`iridescenceParams@144`，UV 变换表扩到 12 槽：`uvTransformA[12]@160` / `uvTransformB[12]@352`），scene/OIT 片元采样器 11→16——恰好用满 SDL_gpu 的 `MAX_TEXTURE_SAMPLERS_PER_STAGE == 16`（槽 0..11 材质、12 阴影、13..15 IBL）。四个开关是 `extensionParams.z` 的 bit3..6，关闭时不进入任何新分支。源码是 `src/asset/gltf.{h,cpp}` 的解析/校验、`src/render/shader_types.h` + `shaders/include/mr_shared.slang` 的布局、`src/render/renderer.{h,cpp}` 的五个新默认纹理槽与绑定、`shaders/include/scene_shade.slang` 的 `shadeSceneLayered`。机制见架构 §5.37。
- **采样预算的取舍**：四个扩展完整需要 8 张新图，合计 19 > 16，因此只加 5 张——`clearcoatTexture`（线性，R = 强度）、`clearcoatNormalTexture`、`sheenColorTexture`（sRGB）、`anisotropyTexture`（RG = 方向、B = 强度）、`iridescenceThicknessTexture`（G = 厚度）；`clearcoatRoughnessTexture`、`sheenRoughnessTexture` 与 `iridescenceTexture` 仍完整解析与校验（索引/texCoord/`KHR_texture_transform`），但不绑定、不上传，按规范「贴图缺席」的因子语义着色并 warning。
- **着色与合成**：clearcoat 是基底之上的独立镜面层（`F_c = 0.04 + 0.96·(1−VdotH_c)^5`，GGX + Smith，`rough_c = clamp(factor, 0.04, 1)`），基底 direct/ambient 按 `1 − coatFactor·F_c,view` 衰减后再加 coat 自己的 direct/ambient，occlusion 最后统一乘；sheen 是加性 Charlie 瓣（`D_s`、`V_s`、`F_s = color + (1−color)(1−LdotH)^5`），归入基底、被 coat 衰减；anisotropy 只改基底直接光镜面（`alphaT/alphaB` 与拉伸 GGX/Smith），IBL 仍各向同性；iridescence 用 Airy 薄膜反射（λ = 610/550/460 nm，`nBase` 由 f0 反推并 clamp 到 0.99）替换基底 Fresnel。四个 `*Active` 判据都是「开关 && 因子×贴图 > 0」，全 false 时指令走原路径。
- **导入与夹具**：四者进入 `extensionsRequired` 白名单；`clearcoatFactor`/`clearcoatRoughnessFactor` ∈ [0,1]、`sheenColorFactor` 非负、`sheenRoughnessFactor` ∈ [0,1]、`anisotropyStrength` ∈ [0,1]、`iridescenceIor ≥ 1`、厚度缺省 100/400 nm 非负；五张支持图沿用 textureInfo 的索引/texCoord/UV 变换校验，畸形输入点名材质失败。`assets/models/material_layers_showcase.glb`（10 节点 / 9 图元 / 9 材质 / 8 图 / 9 实例 / 9 阴影实例 / 12,802 三角形 / 1 方向光）展示地面 + 8 球：Plain、Clearcoat gloss、Clearcoat rough、Sheen、Anisotropy、Iridescence、Coated fabric、Full layered；`tests/fixtures/material_layers_extensions.glb`（8 材质、四扩展同写 required、支持图与省略图都带合法纹理与 UV 变换）与 10 个 `material_bad_*` 负向夹具进 `mr_gltf`/CTest（`testMaterialLayers`）。
- **怎么验的**：单球 A/B（D3D12、1280×720、40 帧、`--no-asset-registry --camera-yaw 0 --camera-pitch -10 --camera-zoom 0.6`，门禁期临时生成 18 份 GLB）逐臂对 `plain` 比像素：on 臂 clearcoat 307,542 px（max 94）、sheen 309,439（156）、anisotropy 64,084（52）、iridescence 298,124（54）；其余 12 臂（四个扩展各 off/flat/textured + 全部 8 张贴图但因子为零的 `allzero`）全部 **0 像素**——「开关位 + 贴图」本身不改变结果。12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变，证明扩展关闭时的默认画面没有移动。
- **默认路径不变靠拆分实现**：把层语句内联进 `shadeScene` 会让 `pbr` 的 D3D12 冻结基线在 (645,342) 差 1 个像素（蓝 +1 LSB，驱动对等价 FMA/调度顺序敏感）；最终把层着色整体搬进独立函数 `shadeSceneLayered`（含自己的 debug-view/unlit 早退），`shadeScene` 保留 M5-01 原体、只在 `extensionFlags` 之后加一行路由。`[noinline]` 被 dxc 拒绝（`<2 x float>` 非法类型），内联调用仍复现该像素。
- **门禁**：`bash out/m5-02-verify.sh` 七段——静态不变量（12 槽 / 544 B / 偏移 96/112/128/144/160/352 / bit3..6 / 16 采样器 / shadow@12 / IBL@13..15 / 四扩展白名单 / showcase、8 材质夹具与 10 个负向清单 / m4-01 表 16 combined + 3 UBO 行）→ 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests` → 74 份现役产物对 `out/m5-02-shader-md5.txt`（78 行，只许 4 份退役 `ibl_env.*` 缺席）+ 六份 delta + M5-01→M5-02 恰六行变化 → SPIR-V 39 行普查 `--check` → 12 条历史像素臂 → 两后端 showcase + 九对单球 A/B → `check_docs.py` + `check_licenses.py`——末行 `M5-02 verify: PASS`、退出码 0（`out/m5-02-gate/gate-console.log` 与 `gate.exit`，逐段日志同目录）。**没有 freeze 通道**。
- **已知限制**：16 采样器是硬上限，再加任何材质贴图都要改设计（管线变体、纹理图集或牺牲现有槽）；三张省略贴图只 warning、不采样；各向异性只作用于直接光（IBL 镜面仍各向同性），切线帧在 UV 接缝与极点附近是近似；薄膜的 TIR 与 `nBase` 是近似、sheen 的 Charlie 瓣不守恒；只有 UV0；`shadow.frag` 也因共享 `SceneMaterialPS` 偏移变化而重编译（逻辑未变），任何第七份产物变化都算回归；M4-04 的 134 文件冻结包不重打包，未来按新资产表出包会变成 136 份 / 29 份资产（资产普查 94→106 份、19,205,496→19,745,336 B）；M5-03（2026-10-30）起再增 12 份普查资产（1 个 showcase 进包），未来出包为 139 份 / 30 份资产、普查 118 份 / 20,164,264 B。偏离见架构 §12 第 46 条，验收数字见清单「M5-02 材质层扩展验收快照」。

## M5-03 透射材质扩展（已完成，2026-10-30）

![Screen-space transmission and volume](docs/images/m5-03-transmission.png)

- **它是什么**：把 `KHR_materials_transmission`（逐像素透射覆盖与屏幕空间折射）与 `KHR_materials_volume`（薄壁厚度与体积衰减）接进同一条前向管线，并保持**不用透射的资产逐字节不变**。16 采样器已被 scene/OIT 用满（12 材质 + shadow + 3 IBL），透射还要背景色、透射图与厚度图，因此新建**只含片元**的 `shaders/transmission.slang`（产物 `transmission.frag.dxil/.spv`）：14 个采样器（0..6 材质、7 transmission 线性取 R、8 thickness 线性取 G、9 sceneColor、10 shadow、11..13 IBL）+ 4 个 UBO（`b0` 帧、`b1` `SceneMaterialPS`、`b2` 灯光、`b3` `TransmissionPS` 176 B）；透射/厚度两张图的 UV 变换放进 `TransmissionPS`，`SceneMaterialPS` 因此冻结在 544 B，`mr_shared.slang`/`scene_shade.slang` 一字未改——现有 74 份产物逐字节不变，本项只新增 2 份（共 76）。源码是 `src/asset/gltf.{h,cpp}` 的解析/校验、`src/render/shader_types.h` 的布局、`src/render/renderer.{h,cpp}` 的通道/管线/桶。机制见架构 §5.38。
- **通道与顺序**：shadow → 主通道 → **透射通道** → OIT → bloom → tonemap → FXAA。有透射批次时主通道的颜色用 `RESOLVE_AND_STORE`（解析后的 1× 颜色留在 `hdrColor`）、深度 `STORE`；`EndRenderPass` 之后、任何 pass 之外用 `SDL_BlitGPUTexture` 把 `hdrColor` 拷进每帧槽的 `sceneColorCopy`（`--no-transmission` 时不分配）；透射 pass 把折射结果写回多采样目标（LOAD + `RESOLVE` 到 `hdrColor`）或 1× 目标（LOAD/STORE），深度 LOAD/LESS/写深度，`store_op` 按 OIT 开关取 STORE/DONT_CARE。`BatchPipeline::Transmission` 追加在 `Oit` 之后，`kScenePipelineSlots` 24→32（4 变体 × 4 批 × 2 双面性），只有场景含透射材质时才创建那 8 条管线；透射桶近→远排序、不合并实例（深度写 + LESS 让最近一层胜出），阴影桶照旧包含透射图元。
- **折射与体积**：`eta = 1/max(ior,1)`、`R = refract(−V, N, eta)`，全反射时取入射方向直通；`T = transmissionFactor × transmissionTexture.r`、`thickness = thicknessFactor × thicknessTexture.g`；`hit = P + R·thickness` 投影回屏幕取 `sceneColorCopy`，出界、`w ≤ 0` 或全反射时回退本像素；背景用 5 tap 十字核、半径 `roughness × 8 px` 模拟磨砂。体积只在 `hasVolume && attenuationDistance 有限 && thickness > 0` 时生效，逐通道 `exp2(log2(max(attenuationColor,1e-4)) · thickness / attenuationDistance)` 乘在背景上（薄壁近似：同一 thickness 既做偏移又做衰减，没有背面厚度预通道）。合成 `direct + ambient + transmitted + emissive`：漫反射乘 `(1−T)`、镜面与 ior/specular 扩展不变，`transmitted = background·T·(1−maxComponent(F_view))·baseColor·attenuation`，且**不乘 occlusion**（透过表面看到的背景不应被表面 AO 压暗）；MASK 先 discard，BLEND 不进本通道。
- **导入与路由**：两者进入 `extensionsRequired` 白名单；`transmissionFactor` 缺省 0、∈ [0,1]，`thicknessFactor` 缺省 0、非负，`attenuationDistance` 缺省 +∞、出现时必须有限且 >0，`attenuationColor` 缺省 (1,1,1)、∈ [0,1]，两张图沿用 textureInfo 的索引/texCoord/UV 变换校验。`transmissionFactor × 贴图 > 0` 且非 unlit、非 BLEND 的材质才进透射桶：BLEND 仍由 OIT 处理并在导入时 warning，unlit 按规范优先，volume 无 transmission 时 warning 并忽略，transmission 与 clearcoat/sheen/anisotropy/iridescence 并存时四层不参与透射着色（warning）；`--debug-view normals|material`、`--shadow-map-debug`、`--no-transmission` 任一成立时整条通道关闭、图元回落到不透明桶。
- **导入与夹具**：`assets/models/material_transmission_showcase.glb`（6,055 顶点 / 33,642 索引 / 9 图元 / 9 材质，其中 7 个带 transmission / 3 图 / 10 节点 / 9 实例 / 9 阴影实例 / 11,214 三角形 / 1 方向光）展示地面 + 8 个球/盒：Clear glass、Frosted glass、Tinted volume、Thick slab、Water 1.33、Diamond 2.42、Textured transmission 与 Transmission-off control；`tests/fixtures/material_transmission_extensions.glb`（8 材质、两扩展同写 required、两张图都带 `KHR_texture_transform`）与 10 个 `material_bad_*` 负向夹具进 `mr_gltf`/CTest（`testMaterialTransmission`）。
- **怎么验的**：单球 A/B（D3D12、1280×720、40 帧、`--no-transmission` 的 `plain2` 与「通道开 + factor 0 + 双图」的 `zero` 对 `plain` 均 **0 像素**；on 309,630 px / max 114、ior 1.33 vs 1.5 246,646 / 8、thickness 0 vs 0.5 244,846 / 26、volume off/on 308,633 / 37、roughness 0 vs 0.2 149,338 / 66；`--msaa 1` 臂单独跑 1280×720、3,686,538 B，不与 4× 比字节）；12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变，证明不用透射的资产没有移动；showcase 在两后端各出 1280×720、账本 `0 live`、0 验证错误（Vulkan 常驻 238.39 MiB、`created 118/released 118`；D3D12 `created 120/released 120`）。
- **门禁**：`bash out/m5-03-verify.sh` 七段——静态不变量（32 槽 / 14 采样器 + 4 UBO / `SceneMaterialPS` 544 B / `TransmissionPS` 176 B 与 8 个偏移 / 两扩展白名单 / showcase、8 材质夹具与 10 个负向清单 / SPIR-V 表 40 行）→ 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests` → 76 份现役产物对 `out/m5-03-shader-md5.txt`（80 行，只许 4 份退役 `ibl_env.*` 缺席）+ 2 行 delta + M5-02→M5-03 其余 78 行逐字节相同 → SPIR-V 40 行普查 `--check` → 12 条历史像素臂 → 两后端 showcase + 七对单球 A/B + `--msaa 1` 臂 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`——末行 `M5-03 verify: PASS`、退出码 0（`out/m5-03-gate/gate-console.log` 与 `gate.exit`，逐段日志同目录）。**没有 freeze 通道**。
- **已知限制**：屏幕空间折射是单层近似——背景取自本帧透射前的 1× 颜色，透射面之间不互相折射、全反射与屏幕外回退本像素、没有背面厚度/焦散，厚度只影响偏移量与体积衰减；深度写让透射面遮挡其后的 OIT 混合面，同一像素多层玻璃只保留最近一层；16 采样器上限决定透射面只能带 7 张材质图，四层扩展在透射面上不参与（warning）；每槽多一张全尺寸 `sceneColorCopy`（720p 约 +7 MiB/槽、4K 约 +63 MiB/槽，`--no-transmission` 不分配）；`transmission.slang` 有意复制 `scene_shade.slang` 的数学助手（共享 include 会改 scene.frag 的 DXIL）；`KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion`、多次散射仍未实现；只有 UV0；M4-04 的 134 文件冻结包不重打包，未来按新资产表出包会变成 139 份 / 30 份资产（资产普查 106→118 份、19,745,336→20,164,264 B）；Linux（WSL2）未重跑、macOS/Metal 仍冻结。偏离见架构 §12 第 47 条，验收数字见清单「M5-03 透射材质验收快照」。

## M5-04 材质扩散透射与色散（已完成，2026-10-30）

![Diffuse transmission and dispersion](docs/images/m5-04-diffuse-transmission.png)

- **它是什么**：把 `KHR_materials_diffuse_transmission`（漫反射能量按透射色送到背景）与 `KHR_materials_dispersion`（折射按 RGB 三个 IOR 分裂）接进 M5-03 的透射通道，并保持不用这两个扩展的资产逐字节不变。扩散透射没有新增 pass 或管线——它与镜面透射共用 `transmission.frag` 与 `BatchPipeline::Transmission`，由 `TransmissionPS.diffuseParams.z` 切模式，管线槽仍 32、着色器入口仍 38、产物仍 76。透射片元在 M5-03 用了 14 个采样器，本项把剩余两个给扩散图：槽 9 `diffuseTransmissionTexture`（线性，读 A）、槽 10 `diffuseTransmissionColorTexture`（sRGB，读 RGB），sceneColor/shadow/IBL 顺移到 11/12/13..15——**16 个采样器恰好用满，此后任何新材质图都必须先改架构**。`TransmissionPS` 176→272 B（`diffuseParams@176`、`diffuseColor@192`、两组 UV 变换 208..256），`SceneMaterialPS` 仍 544 B。源码是 `src/asset/gltf.{h,cpp}` 的解析/校验、`src/render/shader_types.h` 的布局、`src/render/renderer.{h,cpp}` 的谓词与绑定、`shaders/transmission.slang` 的两个分支。机制见架构 §5.39。
- **扩散着色**：`diffuseTransmission = saturate(factor × 纹理 A)`、`diffuseTint = colorFactor × 色纹理 RGB`；背景按本像素 uv 做与折射相同的 5 tap 十字（半径 `roughness × 8 px`），透射项 `= background × diffuseT × diffuseTint × (1−maxComponent(F)) × (1−metallic)`，**不乘 occlusion、不乘 attenuation**（背景来自表面背后）；直接/环境漫反射乘 `(1−diffuseT)`，镜面与 emissive 不变。M5-03 的 `(1−T)` 因此统一成 `diffuseScale`，两种模式只差这一个因子与背景来源。扩散模式不折射、不读 thickness/volume，是薄壁正后方近似。
- **色散**：只在镜面透射 + `KHR_materials_volume` 时生效，`halfSpread = (max(ior,1)−1) × 0.025 × dispersion`，三个 IOR 为 `ior + (−spread, 0, +spread)`；逐通道 `refract`（全反射直通）、同一 thickness 命中点投影与出界回退，各自 5 tap 后取 R 通道的 R、G 通道的 G、B 通道的 B 拼成背景，再乘与 M5-03 相同的 `T·(1−maxComponent(F))·baseColor·attenuation`。`dispersion = 0` 或标志未置位时逐句走 M5-03 的单次折射路径，体积衰减仍用中心厚度、不逐通道算光程。
- **导入与路由**：两者进入 `extensionsRequired` 白名单；`diffuseTransmissionFactor` 缺省 0、∈ [0,1]，`diffuseTransmissionColorFactor` 缺省 (1,1,1)、∈ [0,1]，`dispersion` 缺省 0、有限且 ≥0（不截断上限），两张扩散图沿用 textureInfo 的索引/texCoord/UV 变换校验。`hasDiffuseTransmission && factor > 0 && !unlit && alphaMode != Blend && !materialTransmissive` 且通道开启的图元进透射桶；**镜面 transmission 的有效因子 > 0 时覆盖扩散透射**（规范未规定优先级，这是解释性偏离，import warning 一次）；unlit/BLEND 各自 warning，缺 transmission/volume 前置条件的 dispersion warning 并忽略；`--no-transmission`、`--debug-view normals|material`、`--shadow-map-debug` 任一成立时整条通道关闭。`assets/models/material_diffuse_transmission_showcase.glb`（6,892 顶点 / 38,406 索引 / 9 图元 / 9 材质 / 2 图 / 10 节点 / 9 实例 / 9 阴影实例 / 12,802 三角形 / 1 方向光）展示地面 + 8 球：Opaque control、Frosted panel、Tinted panel、Textured diffuse、Rough diffuse、Dispersion glass、Dispersion off、Transmission override；`tests/fixtures/material_diffuse_transmission_extensions.glb`（8 材质、两新扩展同写 required、两张图都带 `KHR_texture_transform`）与 10 个负向夹具（8 个 diffuse + 2 个 dispersion）进 `mr_gltf`/CTest（`testMaterialDiffuseTransmission`）。
- **怎么验的**：单球 A/B（D3D12、1280×720、40 帧、`--no-asset-registry --camera-yaw 0 --camera-pitch -10 --camera-zoom 0.6`，门禁期临时生成 11 份 GLB）：`diffuse-0`（factor 0 + 双图）、`diffuse-on-noT`（`--no-transmission`）与 `override-diffuse` 对各自基线均 **0 像素**；`diffuse-on` 309,632 px（max 114）、`diffuse-color` 305,712（53）、`diffuse-rough` 256,916（94）、`dispersion-09` 64,633（1，色散把三通道 IOR 差压到量化边缘，像素数证明分支生效）。12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变，证明不用新扩展的资产没有移动；showcase 两后端各出 1280×720、账本 `0 live`（Vulkan `created 113/released 113`、D3D12 `created 115/released 115`）、0 验证错误；`--msaa 1` 臂 1280×720、3,686,538 B，不与 4× 比字节。
- **门禁**：`bash out/m5-04-verify.sh` 七段——静态不变量（32 槽 / 16 采样器=硬上限 / 16 绑定槽 / `SceneMaterialPS` 544 B / `TransmissionPS` 272 B 与 14 字段、偏移 64..256 / 两扩展白名单 / showcase、8 材质夹具与 10 个负向清单 / SPIR-V 表 40 行 16 combined + 4 UBO）→ 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests` → 76 份现役产物对 `out/m5-04-shader-md5.txt`（80 行，只许 4 份退役 `ibl_env.*` 缺席）+ 2 行 delta + M5-03→M5-04 其余 78 行逐字节相同 + M5-02→M5-03 历史比较仍成立 → SPIR-V 40 行普查 `--check` → 12 条历史像素臂 → 两后端 showcase + 七对单球 A/B + `--msaa 1` 臂 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`——末行 `M5-04 verify: PASS`、退出码 0（`out/m5-04-gate/gate-console.log` 与 `gate.exit`，逐段日志与两后端各臂日志同目录）。**没有 freeze 通道**。
- **已知限制**：16 个透射采样器一个不剩，任何新材质图都必须先改架构（管线变体、图集或让出槽位）；扩散透射继承单层屏幕空间近似——背景取本帧透射前颜色、没有背面厚度/焦散/多次散射，扩散模式不折射；色散只作用于镜面透射路径且体积衰减仍用中心厚度；M5-02 四层在透射/扩散面上不参与（warning）；「transmission 覆盖扩散」按有效因子判定而非「声明了扩展」；`transmission.frag.{dxil,spv}` 两份重钉，证明降级为「其余 74 份现役产物逐字节不变 + 12 条历史像素臂不变 + 单球 3 对 0 像素」；只有 UV0；M4-04 的 134 文件冻结包不重打包，未来按新资产表出包是 140 份 / 31 份资产（资产普查 118→130 份、20,164,264→20,628,036 B）；Linux（WSL2）未重跑、macOS/Metal 仍冻结。偏离见架构 §12 第 48 条，验收数字见清单「M5-04 材质扩散透射与色散验收快照」。

## M5-05 KHR_mesh_quantization 量化网格导入（已完成，2026-10-30）

![Quantized showcase](docs/images/m5-05-quantized.png)

- **它是什么**：按规范接受量化网格——POSITION/TEXCOORD_0 的 BYTE/UBYTE/SHORT/USHORT（归一化与非归一化）、NORMAL/TANGENT 的归一化 BYTE/SHORT、以及 quantized morph 增量——让导入器把 8/16 位整型属性解成与 FLOAT 相同的规范顶点。纯导入项：不改 `shaders/`、不改 `src/render/`、无新 CLI，76 份现役着色器产物逐字节不变、管线槽仍 32、38 个顶点变体不变。另一半是收紧校验：非 FLOAT 属性的合法性从「各行其是」收敛成一张按（属性, componentType, normalized, 是否声明）判真的表，过去「碰巧能加载」的非法组合从此失败并点名属性与缺失扩展。源码是 `src/asset/gltf.{h,cpp}` 的 `QuantizationContext`、`validatePrimitiveAttributeTypes` 与 `morphAccessorUsable`；解码仍走 `AccessorDecoder::decode()` 的四条规范公式（`max(c/127,−1)`、`c/255`、`max(c/32767,−1)`、`c/65535`），不新增实现。机制见架构 §5.40。
- **接受与拒绝**：`KHR_mesh_quantization` 进入 `supportedRequiredExtension`；声明按 `declared = extensionsUsed ∪ extensionsRequired` 判定——只在 `extensionsUsed` 里也接受（宽松解释，warning 一次；规范原文要求必须进 `extensionsRequired`），完全未声明的量化基属性则加载失败并点名缺失扩展。COLOR_0/WEIGHTS_0/JOINTS_0 不扩（规范未扩展）；`KHR_draco_mesh_compression` 映射到的 accessor 必须 FLOAT 且非归一化，量化 accessor 与 Draco 组合显式报错。morph 增量维持 M3-03 的既有回退：不合格只丢该目标/属性并 warning、保留权重槽，不整份失败。校验放在几何缓存命中**之前**，同一 mesh 被多节点引用时不会跳过。
- **解量化由资产表达**：非蒙皮 POSITION 用节点变换（可加叶子节点缩放/平移）、蒙皮 POSITION 用 `inverseBindMatrices`、TEXCOORD 用 `KHR_texture_transform` 的 offset/scale——导入器只按既有路径应用世界矩阵/调色板/逐槽 UV 变换，不新增任何变换代码；法线/切线解码后按既有逻辑重归一化；局部 AABB 由解码后的 POSITION 计算，不读 accessor 的量化 `min`/`max`。导入后一行摘要：`KHR_mesh_quantization: 4 primitive(s) | POSITION 4, NORMAL 4, TANGENT 1, TEXCOORD_0 0 | morph deltas 2`（TEXCOORD_0 为 0 是因为 USHORT 归一化 UV 本来就属核心合法类型）。`assets/models/quantized_showcase.glb`（59,520 B：地面 + 法线贴图球 + 蒙皮柱 + 变形网格，POSITION SHORT 归一化并带 0.5 的 2 的幂解量化缩放、NORMAL/TANGENT BYTE 归一化、UV USHORT 归一化、COLOR/WEIGHTS UBYTE 归一化）与浮点孪生 `quantized_showcase_float.glb`（90,908 B，写入解码后的 FLOAT 值）配对。
- **怎么验的**：孪生在两后端 1280×720、40 帧、`--no-bloom --no-fxaa --no-asset-registry` 下**逐字节相同**（各 3,686,538 B）——2 的幂缩放保证浮点乘法精确，这条同时证明解码、解量化路径与「量化不进入渲染侧」；12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变。3 个正向夹具（综合属性表 / required / used-only）加载成功，9 个负向夹具逐一失败并点名（CLI 臂退出码 1，如 `mesh[0] primitive[0]: POSITION uses an unsupported componentType 5124 (not normalized).`），2 个 morph 负向夹具按既有回退只丢目标；`--msaa 1` 臂 1280×720。
- **门禁**：`bash out/m5-05-verify.sh` 六段——静态不变量（白名单 / 类型表 / 五处基属性校验点位于几何缓存之前 / morph 规则 / Draco FLOAT 守卫 / showcase 组成 / 32 槽且 `src/render`、`shaders`、CLI 无 quantization 字样 / SPIR-V 表 40 行）→ 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests`（含 `testMeshQuantization`）→ 76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化 + SPIR-V 普查 `--check` → 12 条历史像素臂 → 两后端 showcase 与孪生逐字节 + `--msaa 1` + 负向 CLI + `--help` 冒烟 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`——末行 `M5-05 verify: PASS`、退出码 0（`out/m5-05-verify/console.log` 与 `console.exit`，逐段日志与 `twin/` 各臂日志同目录）。**没有 freeze 通道**。
- **已知限制**：UV1 不在范围；`EXT_meshopt_compression` 与自定义属性（`_CUSTOM`）的量化不支持；编码端不做（渲染器只读）；非 4 字节对齐的紧凑布局不额外校验；Draco 与量化 accessor 不组合；量化误差的可见性由导出端位宽决定、渲染器不补偿；morph 负向只丢目标而不报错（继承 M3-03 的回退）。资产普查 130→144 份（20,628,036→20,796,676 B）；M4-04 的 134 文件冻结包不重打包，未来按新资产表出包是 142 份 / 33 份资产；Linux（WSL2）未重跑、macOS/Metal 仍冻结。偏离见架构 §12 第 49 条，验收数字见清单「M5-05 量化网格导入验收快照」。

## M5-06 KHR_materials_variants 材质变体（已完成，2026-10-30）

![Material variants](docs/images/m5-06-variants.png)

- **它是什么**：按 `KHR_materials_variants` 在加载期把图元的材质索引换成所选变体的材质——根 `extensions.KHR_materials_variants.variants[]` 给变体名表，图元的 `mappings[]` 给「材质 → 变体下标列表」，选中变体覆盖核心 `material`、未映射的图元保持核心材质、不选择时全部走核心材质。纯导入项：不改 `shaders/`、不改 `src/render/` 的渲染逻辑，76 份现役着色器产物逐字节不变、管线槽仍 32、38 个顶点变体不变；渲染层只多一个配置透传，`src/render` 与 `shaders/` 里不出现扩展名。源码是 `src/asset/gltf.{h,cpp}` 的解析、校验与重映射，`src/asset/loader.h` 的 `LoadOptions.variant`，`src/asset/registry.*` 的键与元数据，`src/render/renderer.{h,cpp}` 的透传。机制见架构 §5.41。
- **校验与选择**：无论是否选择都校验**全部**映射——`mappings[]` 必须是对象、`material` 必须是范围内的整数、`variants[]` 必须是范围内的整数；同一映射里重复的下标 warning 后去重，同一图元由两条映射覆盖同一变体**硬失败**（歧义不可解），重复变体名 warning 且按名称选择时取第一个。扩展进 `extensionsRequired` 白名单；`--variant NAME|N` 先按名称精确匹配（大小写敏感、不 trim），名字不是纯数字时失败并一次列出全部候选 ``'Default' (0), 'Polished' (1), 'Showcase' (2)``，全数字按 0-based 下标；资产没有该扩展时 `--variant` 直接失败而不是静默忽略。重映射发生在 `traverseNode` 之前的**解析后模型**上，因此节点/图元/包围盒遍历全部看到新材质；`GeometryKey` 不含材质，几何缓存不受影响；`AssetKey` 折入变体串，同名资产的两种变体是两条注册表条目。
- **导入与夹具**：`assets/models/material_variants_showcase.glb`（73,820 B / 938 顶点 / 4,878 索引 / 5 图元 / 6 材质 / 4 图 / 6 节点 / 5 实例 / 5 阴影实例 / 1,626 三角形 / 3 变体 `Default`、`Polished`、`Showcase` / 9 条映射；地面与背板故意不映射）——三变体各让三个图元换材质，`--variant 0`（Default）与不选择逐字节一致。`tests/fixtures/material_variants.glb`（2 变体 / 3 映射，核心材质与变体材质各不相同）与 `material_variants_duplicate.glb`（重复名字与重复下标）两个正向夹具，加 5 个负向 `material_bad_variants_{root,empty_mappings,mapping_index,mapping_material,name}.glb`（根节点形状/bool、空映射数组、越界下标、越界材质、重复名字），进 `mr_gltf`/CTest（`testMaterialVariants`）。
- **怎么验的**：showcase 在两后端各跑六臂（none / `--variant 0` / `1` / `1` 按名 / `2` / `1` 重跑）1280×720、40 帧、`--no-asset-registry`：none vs 0、`1` vs `Polished`、`1` vs 重跑均**逐字节相同**；none vs 1（Polished）Vulkan max 203 / mean 0.3395 / 5,815 px（0.631%，17,034 通道 >2、15,518 >8），D3D12 max 204 / 0.3412 / 5,815 px（17,039/15,527）；none vs 2（Showcase）Vulkan max 201 / 0.3711 / 5,815 px（17,050/16,067），D3D12 max 202 / 0.3733 / 5,815 px（17,048/16,071）。两变体的差异像素数相同是预期——同一组三个图元在换材质。日志行 `KHR_materials_variants: 3 variant(s) | selected 1 "Polished" | 9 mapping(s), 3 primitive(s) remapped`；账本 `0 live`（Vulkan `created 120/released 120`、D3D12 `created 123/released 123`），常驻 238.32 MiB；`--msaa 1` 臂 1280×720、3,686,538 B，不与 4× 比字节。12 条历史像素臂（Vulkan 六臂 vs `out/m4-09-pixel-baseline`、D3D12 六臂 vs `out/m3-06-baseline`）逐字节不变。
- **门禁**：`bash out/m5-06-verify.sh` 六段——静态不变量（白名单 / 根表与映射解析 / 名称优先再下标的选择与候选列表 / 重映射在遍历之前 / `LoadOptions.variant` 进键与元数据 / `src/render`、`shaders` 无扩展名 / showcase 组成 / 2 正向 + 5 负向夹具 / 32 槽 38 变体 / SPIR-V 表 40 行）→ 两配置干净构建（警告 0）+ CTest 5/5 ×2 + `mr_asset_tests`（含 `testMaterialVariants`）→ 76 份现役产物对 `out/m5-04-shader-md5.txt` 0 变化 + SPIR-V 普查 `--check` → 12 条历史像素臂 → 两后端 showcase 六臂 + `--msaa 1` + 两个负向 CLI 臂（未知名字、越界下标均退出 1）+ `--help` 冒烟 → `check_docs.py` + `check_licenses.py` + `check_ci_workflow.py`——末行 `M5-06 verify: PASS`、退出码 0（`out/m5-06-verify/console.log` 与 `console.exit`，逐段日志与 `variant/` 各臂日志同目录）。**没有 freeze 通道**。
- **已知限制**：变体只在**加载期**选择、`--variant` 一次一份，无运行期切换、无 UI 与逐图元覆盖；同一图元两条映射覆盖同一变体按硬失败处理（规范未规定优先级，这是解释性偏离）；名称匹配精确且大小写敏感、不做 trim 与模糊匹配，重复名字只 warning 并取第一个；映射只换材质索引，不改图元几何、不切换 mesh/LOD 链；变体串进注册表键，因此同资产的多个变体是各自独立的驻留条目（共享图片视图但不共享条目淘汰）；资产普查 144→152 份（20,796,676→20,892,084 B），M4-04 的 134 文件冻结包不重打包，未来按新资产表出包是 143 份 / 34 份资产（M6-01 后出包口径为 155 份 / 38 份资产 / 84 份着色器产物；**2026-11-02 M6-04 起这条算式是 159 份 / 38 份资产 / 88 份着色器产物**，只加 4 份窄档产物，冻结包仍未重打）；Linux（WSL2）未重跑、macOS/Metal 仍冻结。偏离见架构 §12 第 50 条，验收数字见清单「M5-06 KHR_materials_variants 材质变体验收快照」。

## 验证现状（2026-10-27）

- Debug/Release 干净构建通过；CTest 5/5（`mr_math`、`mr_gltf`、`mr_render`、`mr_loader`、`mr_registry`——最后一个是 M1-08 新增的）。测试入口 `out/test-*.bat` 现在先构建再 ctest，构建失败即退出，避免残留的旧测试二进制被当成「通过」；uniform 布局期望值只保留在 `src/render/shader_types.h` 的 `static_assert` 中。
- M0 收尾门禁 `out/m0-close-verify.sh` 实跑 `M0 close verify: PASS`（退出码 0，逐项日志在 `out/m0-close/`）：构建期 DXIL `37/37` + 截断容器自检、账本 `0 live`、`--leak-probe` Debug 1/Release 0、`--assert-fail` Debug 3/Release 0、`--upload-probe` 56 作业 479,232 B 回读一致、`--pass-timings` 240 帧八段齐全且与不开该开关的截图逐字节一致、`out/m0-27-window.ps1` 的 20 轮焦点 + 10 轮退出重开、内嵌的完整 M3-11/M3-10 像素门与 Debug/Release CTest（M0 结项时 4/4，M1-08 新增 `mr_registry` 后为 5/5）。
- 质量门禁收尾（2026-10-27 起、2026-10-28 完成）：「材质→管线」映射收拢成 `src/render/renderer.h:342–430` 一份 `constexpr` 真源，`mr_render` 的 `testMaterialVariants`（`tests/test_render.cpp:826`，25 条判定）与既有 `testPipelineCache`（`:728`）一起把清单里最后一条单元测试门禁（管线键/材质变体：相同输入命中缓存、不同输入不误命中）钉住；两配置干净构建 0 编译警告（`draco.cpp:48` 的 C4244 以显式 `static_cast<std::int8_t>` 消除）。行为等价由 `out/m1-08-verify.sh` 复跑背书：六份冻结 720p 基线与全部像素臂逐字节一致、`M1-08 verify: PASS`（`out/m1-08-verify-2026-10-27-close.log`）；同二进制上 `out/m3-10-regress.sh` 的八条硬预算全 `ok`、计数器逐字段精确，只有对 M3-10 冻结基线的 ±10 % 双边带在尾部时延列越界且方向全是变快、另有一条上传窗口帧数跟随解码抖动（同机跨会话抖动，构建文档 §8 已登记，基线未重冻）。六份独立历史像素门禁（`out/m3-04` 到 `out/m3-09-verify.sh`）也全部修成可在当前二进制复跑、退出码 0（2026-10-27 两份、2026-10-28 四份，汇总 `out/quality-gate-exits-2026-10-28.txt`）：修的是口径与判据形状——按记录产生时的配置测量、把被后续里程碑有意取代的记录降级成量化诊断、谓词锚定到具体日志片段而不是裸词，并把 `out/m3-05-verify.sh` 默认重写 `out/m3-05-baseline/` 冻结记录的行为改成显式 `--freeze`；判据强度一条没降，细节登记在构建文档 §8。
- D3D12 + DXIL、GTX 1650（驱动 32.0.16.2101）；`--gpu-debug` 运行无验证错误。
- 1280×720 与 1920×1080 截图确认 10 个 showcase primitive 全部可见，alphaMask、BLEND、双面、自发光、负缩放与 mip 正常。
- 方向光阴影：9 个 caster、光空间 15.63×15.63 m；所有物体的投影方向/接触一致；bias=0 时出现预期 acne，默认参数下地面与曲面均无可见 acne、无明显 peter-panning；1024/2048/4096 图与 PCF 1/2 可切换。
- 阴影调试：map 视图在 720p/1080p 下正视整张 2048² 深度图（等比、边框、空纹素背景色），frustum 视图的黄色光源视锥与青色场景 AABB 与场景几何对齐；两次独立 frustum 渲染逐像素一致；默认渲染与 M2-01 基线 1080p 逐像素一致；连续 150 帧 map/frustum 会话与 `--gpu-debug` 无验证错误；调试视图不改变 draw 统计的阴影部分（9 次），frustum 额外 1 次 draw。
- 2 帧在飞验证：600 帧连续运行、40 次连续 resize（目标重建 41 次）、最小化/全屏与截图路径均无验证错误。
- IBL：`pbr_showcase` 金属球出现天空/地面反射与地平线带，粗糙度球与马赛克立方体反射随粗糙度变宽；`--no-ibl` 下镜面球退化为硬边两色，差异清晰。预计算 Release 约 8.4–9.1 ms、55 pass、常驻 1.30 MiB。D3D12 调试层在 IBL 与 `--no-ibl` 两条路径下均无 error（IBL pass 改用 `LOADOP_DONT_CARE` 后消除了 91 条 clear-value 提示）。resize/最大化/最小化/全屏/关闭 3000 帧脚本退出码 0，IBL 仅预计算一次。
- 天空立方图：720p/1080p 截图确认地平线环绕一周无接缝、天顶在上地面在下，镜面球反射中的地平线与背景同高；`--shadow-debug` 视图确认几何轮廓无天空穿透、线框叠加仍画在天空之上；`--no-ibl` 与开启 IBL 两次渲染的天空条带（顶部 180 行）逐字节一致（PSNR = inf），天空生成 48 pass、Release 约 2.2–3.0 ms、常驻 16.00 MiB、仅启动时生成一次；D3D12 调试层 0 error，clear-value 提示仍为既有的 2 色 + 4 深度模板；Debug 与 Release 的 720p 默认截图仅 1 个像素相差 1 LSB（天空采样方向的浮点舍入），其余逐字节一致。
- glTF 夹具覆盖 sparse、interleaved/normalized、uint8 索引、缺法线、缺图片、损坏 accessor、非三角形、必需扩展缺失与 Unicode 路径。
- 性能基线（1280×720、隐藏窗口、`--novsync`）：M2-01 3000 帧 Debug 约 1.23–1.29 ms/帧、Release 约 1.21–1.31 ms/帧；M2-02 2500 帧 Release 默认约 1.26–1.31 ms/帧、frustum 调试约 1.22–1.36 ms/帧、map 调试约 1.25–1.31 ms/帧，调试开销在测量噪声内。阴影通道 9 次额外 draw，与 `--no-shadows` 差异 <0.06 ms；场景导入约 40–55 ms（Debug）与 6–13 ms（Release）。
- 实例化合批：新夹具 `assets/models/instance_showcase.glb`（51 draw / 6 材质 / 7 段共享几何：25 立方体网格 + 8 球 + 3 镜像立方体 + 4 MASK + 4 双面 + 6 BLEND + 地面）实测 batches 12、draws 14，`--no-instancing` 为 batches 51、draws 53，阴影段 45 投射 → 6 draw；`pbr_showcase.glb` 的 720p Release 截图与合批前的 M2-04 基线**逐字节一致**（证明实例流的矩阵还原等价于原常量缓冲），新夹具的合批与逐绘制两张截图亦逐字节一致；`--shadow-map-debug` 视图确认实例在光空间位置正确；Debug 开验证层 3000 帧 + resize/最大化/最小化/全屏/关闭脚本对默认模型与新夹具各一次，退出码 0、0 验证错误；`--shadow-debug`/`--shadow-map-debug`/`--shadow-frustum-debug`/`--no-ibl`/`--no-shadows` 全部正常退出；CTest 3/3（`mr_render` 新增分组、payload 顺序、单实例模式、确定性与区域偏移检查）。
- M2-03 性能基线（1920×1080、隐藏窗口、1800 帧、`--novsync`、Release）：开启 IBL 约 2.10–2.19 ms/帧，`--no-ibl` 约 2.10–2.15 ms/帧，差异在噪声内；vsync 下稳定 60 FPS。IBL 为一次性启动开销（当时 91 pass、约 6.5 ms；M2-04 后剩 55 pass、约 8.4–9.1 ms）。
- M2-04 性能基线（同配置，同会话内对比）：绘制天空约 2.51–2.64 ms/帧、临时跳过天空绘制约 2.71–2.73 ms/帧，天空开销在测量噪声内（深度测试已剔除被几何覆盖的像素）；vsync 下 3000 帧稳定 60 FPS。绝对值与 M2-03 记录的 2.10–2.19 ms 不可直接比较——本机 GPU 时钟在不同会话间漂移约 20%，只有同会话内的开关对比可信。
- M2-05 合批效果（Release、隐藏窗口、`--novsync`）：51 draw 的 `instance_showcase` 在 720p 下约 1.53 ms/帧 vs `--no-instancing` 约 1.66 ms/帧；937 实例压力资产（2 网格 2 材质）draws 939→4、shadow draws 937→2，720p 约 1.40–1.42 vs 1.50–1.60 ms/帧，320×180 低填充约 0.95 vs 1.09 ms/帧（1052 vs 914 FPS，约 −13%）——收益主要在 draw 数与 CPU 提交上，填充率主导时帧时间差异被稀释。
- 逐像素半透明 OIT：新夹具 `assets/models/transparency_showcase.glb`（15 primitive / 12 材质 / 12 段共享几何：单 primitive 内自相交的双球壳、互相穿插的蓝/琥珀球、5 层面板堆、遮住阴影的帘、MASK 卡片、不透明投射体）实测 batches 12、draws 14、shadow draws 3（6 个 caster，BLEND 不投射）。720p 下 OIT 与 `--no-oit` 有 14456 个像素不同（单通道最大 35、通道和最大 85，PSNR 48.08 dB），差异集中在穿插与多层堆叠带；开关阴影全帧 2625 个像素不同（2622 个通道和 >8），落在玻璃覆盖的地面阴影带上。回归判据：`pbr_showcase.glb` 的 `--no-oit` Release 720p 截图与 M2-04/M2-05 基线**逐字节一致**，OIT 与同一基线仅 315 个像素、单通道 ≤1 LSB（PSNR 87.54 dB）。`mr_render` 新增参考实现检查：单层 == `SRC_ALPHA`、等色 5 层 == 排序混合、权重随距离/α 单调且界内、累加顺序无关、退化包围盒的深度尺度下界。Debug 开验证层 3000 帧与窗口状态脚本（8 次尺寸切换、目标重建 9 次）退出码 0、0 验证错误；cdb 挂 D3D12 调试层复测 6 帧：0 validation error，clear-value 警告仍为每帧 1 条 color + 2 条 depth-stencil（两张累加目标清成全零，不新增）；`--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl`/`--shadow-map-debug` 组合全部正常退出。
- M2-06 性能（Release、隐藏窗口、`--novsync`）：默认 `pbr_showcase.glb` 两条路径差异在噪声内（720p 1.36–1.57 vs 1.37–1.57 ms/帧；1080p 2.61/3.30 vs 2.60/3.29 ms/帧）；一次性 300 层重叠压力资产 draws 303→4，720p 1.97–1.98 vs 1.98–2.04 ms/帧，1080p 3.66–3.72 vs 3.57–3.61 ms/帧（+3%，仅同会话内可比）。额外显存为两张全屏目标（12 B/px）× 2 帧在飞：720p 约 21.1 MiB、1080p 约 47.5 MiB。
- 点光/聚光（M2-07）：`lights_showcase.glb` 加载 4 个实例（1 directional + 2 point + 1 spot），关键光强度 1.40；`light_probe.glb` 加载 3 个无 directional 灯，打印关键光缺失 warning、阴影通道跳过。`mr_gltf` 覆盖导入，`mr_render` 覆盖重要性截断、range 不可达与三种衰减。`light_probe.glb` 三个 pad 中心在曝光 1.1 下同通道跨 pad 差 ≤2.1/255、曝光 0.5 下 ≤5.4/255；`--light-scale 0` 时只剩环境光且三处一致。无灯资产 `pbr_showcase.glb` 的 OIT/`--no-oit` 720p 截图分别与 M2-06/M2-04 基线逐字节一致，`transparency_showcase.glb` 两条路径与 M2-06 基线逐字节一致。Debug/Release CTest 3/3；Debug `--gpu-debug` 下 lights 与纯透明 `--no-oit` 各 120 帧 0 验证错误。Release 720p 3000 帧 `--novsync` 每秒 FPS 采样均值（4–5 个样本）：pbr 590.3 FPS（540.6–632.5）、lights 653.3（577.7–680.3）、纯透明 `--no-oit` 669.9（658.7–684.0），与 M2-06 的 607–637/625–679 同量级（仅同会话内可比）。验证中顺带修复纯透明场景在 `--no-oit` 下只剩天空的问题——天空改为主 HDR 通道第一笔，所有既有基线仍逐字节一致。

- 材质扩展（M2-08）：`KHR_texture_transform` 的五槽位 UV 变换与 `KHR_materials_emissive_strength` 已接入 scene/OIT 与 shadow alphaMask。`material_extensions_showcase.glb` 的贴图球、MASK 板与 strength 4 自发光球显示正确，`--shadow-map-debug` 确认 MASK 镂空轮廓随变换投射。等价性：`uv_transform_extended` vs `uv_transform_baked` 720p Release 最大差 1 LSB、232 个像素不同（Debug 239 个均 ≤1 LSB）；带顶点切线的对照资产 1523 个像素差 1 LSB、仅 2 个超过 1（单像素最大 11）。六份无扩展 720p Release 基线逐字节一致。Debug/Release CTest 3/3；Debug `--gpu-debug` 下 showcase/uv extended 各 120 帧、切线资产 30 帧均 0 验证错误。Release 720p 3000 帧采样均值 pbr 630.6 FPS、showcase 631.8 FPS，与 M2-07 同量级。〔M5-01 起材质纹理槽扩到 7（新增 specular/specularColor），本段记录的 5 槽位 UV 变换语义不变，见「M5-01 材质着色扩展」。〕
- MSAA 离屏解析（M2-09）：`--msaa 1/2/4/8`（默认 4，`--msaa 3` 退出码 1），启动用 `SDL_GPUTextureSupportsSampleCount` 查询并按 8→4→2→1 回退（本机全档支持）。主 HDR 与 OIT 通道 resolve 到 1×，深度复用多采样目标且不 resolve。`--msaa 1` 与 M2-08 六份 720p Release 基线逐字节一致（pbr OIT/`--no-oit`、transparency OIT/`--no-oit`、lights、probe），`material_extensions_showcase` 也与 M2-08 展示基线一致。4× 相对 1× 的差异只在几何/透明边缘：pbr OIT 3585 px（单通道最大 180）、transp OIT 3745（131）、material ext 4005（116）、pbr/transp `--no-oit` 3585/3790；2× 2415（204）、8× 4169（180），画面内部无变化。对比图 `docs/images/m2-09-msaa-compare.png` 可见球体轮廓、地面网格与 OIT 玻璃边界变平滑。Debug `--gpu-debug` 下 pbr/transparency 各 120 帧 4× 0 验证错误；resize/最小化/全屏 4000 帧脚本 9 次目标重建、8 次尺寸变化、0 验证错误、退出码 0。Release 4K 1×/4×/8× = 107.7/87.3/88.3 FPS（4× 约 −19%），720p/1080p/1440p 各档差异在会话噪声内；4× 两帧在飞显存 1080p 约 458.8 MiB、4K 约 1835.2 MiB，8× 4K 约 3353.9 MiB。
- 性能与回归（M2-10）：`benchmark_showcase.glb`（62 primitive / 10 材质 / 6 灯）单帧 draws 12、shadow draws 9、batches 10；1080p 4× 三次重复的墙钟中位数 2.72 ms / 368 FPS，CPU 1.96 ms、record 1.93 ms、GPU 提交跨度中位数 0.45 ms（预算 4.0 ms）。720p/1080p 1/2/4/8× 墙钟中位数 1.35/1.33/1.44/1.54 与 2.44/2.84/2.72/2.89 ms；1440p 4× 4.98 ms；4K 1/2/4/8× GPU 提交跨度中位数 3.20/4.37/4.32/4.72 ms（4K 受 CPU/呈现主导）。1080p 4× 开关对照 2.84–2.92 ms（`--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl`，均 <10%）；`--camera-zoom 0.3` 得到 visible 46 / culled 16、draws 12→7。产品化 `oit_layers_300.glb`：1080p 4× OIT / `--no-oit` GPU 中位数 49.67 / 38.99 ms，OIT 与排序路径中心最大差 3/255、无 NaN。全部 720p Release 像素基线与 M2-09 逐字节一致；Debug `--gpu-debug` 基准场景 120 帧、300 层 60 帧 0 验证错误；resize/最小化/全屏 4000 帧退出码 0、9 次目标重建、0 验证错误。MSAA 显存估算 4K 4× 1835.2 MiB、4K 8× 3353.9 MiB 并触发 warning。
- 节点动画（M3-01）：`animation_showcase.glb`（1090 顶点 / 7 primitive / 6 材质 / 2 灯）含 `showcase` 6 s / 5 通道与 `idle` 3 s / 3 通道；两个 clip 的 t=0 均与 `--no-animation` 逐字节一致，t=0.75/1.5 相对 t=0 差 84,834/96,695 px，t=6 整周期与静态一致，loop 下 t=7 等于 t=1、非循环 t=6 等于 t=7。`animation_sampling.glb` 覆盖 STEP/LINEAR/CUBICSPLINE、最短路径 slerp、父子世界矩阵、首尾钳制与异常通道跳过；缺失 clip/`--animation`+`--no-animation`/速度越界均退出码 1，`--screenshot` 自动暂停，Space/Left/Right/R/L 经注入按键验证。六份 720p Release 基线逐字节一致；Debug `--gpu-debug` 120 帧、resize/最小化/全屏脚本（9 次尺寸变化、动画推进到 4.29 s）0 验证错误。1080p 4× 静态/暂停/播放墙钟 2.02–2.46 ms，差异在噪声内；M2-10 预算 4.0 ms 继续有效。
- GPU 蒙皮（M3-02）：`skinning_showcase.glb`（899 顶点 / 5 primitive / 2 skin / 8 调色板矩阵 / 6 通道 / 3 s clip）与 `skinning_sampling.glb`（3 skin / 5 primitive / 15 顶点）覆盖 IBM、UINT8 JOINTS、归一化 UINT8 WEIGHTS、非法 joint/全零权重/额外 JOINTS_1 处理、无 IBM 与越界回退；`mr_gltf` 逐值核对调色板、LBS 顶点/法线与逐关节包围盒。六份 720p Release 基线逐字节一致；t=0 与 `--no-animation`/`--no-skinning` t=0 零差异，弯曲姿态差 14,839 px（`--no-skinning` 对照 14,398 px，单通道最大 197）；重复截图逐字节一致，`--no-instancing --no-oit --no-shadows --msaa 1` 组合正常。Debug `--gpu-debug` 120 帧 0 验证错误，resize/最小化/全屏脚本 9 次尺寸变化、0 验证错误、退出码 0；Debug/Release CTest 3/3。1080p 4× 蒙皮/关闭的 CPU 中位数 1.41/1.28 ms、GPU 提交跨度 1.15/1.11 ms、墙钟 2.65/2.47 ms，低于 4.0 ms 预算。截图见 `docs/images/m3-02-skinning.png`。
- 变形目标（M3-03）：`morph_showcase.glb`（2410 顶点 / 9 primitive / 6 个 morph 几何块 / 15 目标 / 13,264 delta float4 = 212,224 B / `showcase` clip 3 s 8 通道，含一根既蒙皮又变形的柱）与 `morph_sampling.glb`（三档属性布局、16 目标截断、坏 accessor、绝对目标、未知属性、非有限值、法线/切线单独缺失、mesh 多 primitive 权重拆分与静态对照）覆盖导入与回退；`mr_gltf` 的 `testMorph`/`testMorphShowcase` 逐值核对增量打包、权重归一化、CPU 参考形变与保守包围盒。像素验收：t=0 ≡ `--no-morph` ≡ `--no-animation`，`--no-morph --no-skinning --no-animation` ≡ `--no-morph`；t=1.5 相对 t=0 变 6,602 px（0.72%，最大 178）、t=2.25 变 21,523 px（2.34%，最大 182），`--no-morph` 对照仅 1,439 px，morph 净贡献 21,329 px 且局限在变形网格区域；重复截图逐字节一致。六份 720p Release MSAA4 基线与 23 个既有 DXIL 逐字节一致（4 个既有 SPIR-V 仅调试名/装饰顺序与一处提前的 `OpLoad` 差异）。管线惰性创建对照：静态 6+1、蒙皮 12+2、含 morph 18+3、`--no-morph` 退回 12+2。Debug `--gpu-debug` 120 帧与 resize/最大化/最小化/F11/Space/Right 稳定性脚本（9 次尺寸变化）0 验证错误、退出码 0；Debug/Release CTest 3/3。1080p 4× 三档（同会话 3×600 帧）CPU 中位数 0.79–0.98 ms、GPU 提交跨度中位数 1.11–1.48 ms、墙钟 2.03–2.48 ms，draws/shadow/batches/instances 恒为 10/8/8/9。截图见 `docs/images/m3-03-morph.png`。
- 异步加载与运行期替换（M3-04）：`asset::AssetLoader`（单条懒启动 worker，六态状态机）+ `gpu::Device` 的分块非阻塞上传 API + 渲染器单槽五相位待上传槽。新夹具 `load_stress.glb`（9.13 MB / 205,380 顶点 / 1,181,958 索引 / 93 个 mip 级 / 145.98 MiB 上传 / 97 作业）实测：解码 250–450 ms 期间主循环 231–270 FPS 持续出帧；默认 8 MiB / 4 ms 预算下上传窗口 121–147 帧、最重单帧提交 16.00 MiB、上传帧 CPU max 14.7–29.5 ms，去掉预算的对照是 87.31 MiB / 318–359 ms 的单帧；swap 17.92–22.53 ms（其中等待 fence 恒 0.00 ms），换入后 280 帧 CPU 中位 0.99 ms、GPU 提交跨度均值 0.58 ms、墙钟 1.60 ms（623 FPS）。像素：`out/m3-04-verify.sh` 的 23 个用例异步与 `--no-async-load` **逐字节一致**，六份冻结 720p 基线与 23 个既有 DXIL 不变。八个资产的「GPU upload」报数两条路径完全相同（修复了 buffer 创建侧重复计数，此前异步多报 23.31 MiB），6 次替换后不漂移。新测试目标 `mr_loader` 10 项覆盖 FIFO、解码前/中取消、失败与异常传播、异步结果与同步 `loadGltf` 逐字段等值、并发入队与 `stop()` 语义。Debug `--gpu-debug` 的 `out/m3-04-stability.sh` 六套件（替换/突发/极端预算/错误传播）0 验证错误，每次替换的等待销毁组恒为 0；Debug 3000 帧窗口脚本退出码 0、60.0–60.1 FPS。逐值见架构 §10.5 与清单 M3-04 快照。
- GPU mip（M3-05）：`render::MipGenerator`（`src/render/mip.*`）默认接管图片 mip：`mip_filter` compute 逐级 2×2 盒式平均写 scratch，`mip_copy` 全屏三角形按显式 viewport/scissor 拷进目标 mip（绕开 SDL 3.4.14 在退化 mip 上 `w >> level` 得出空 scissor 的 blit 缺陷），同步与异步路径共用同一生成器。`--mip-probe` 六用例（含 1024×1 锯齿、非 2 幂、法线贴图、重复生成）在 Release 全过，逐级 max ≤2、mean ≤0.10，重复生成逐字节一致；Debug 开验证层 0 错误。`load_stress.glb` 上传窗口 121–147 → **11 帧**（8 视图 / 85 级 / 30.67 MiB 生成 / 92.00 MiB 暂存 / 8 作业），上传帧 CPU max 14.7–29.5 → 8.58–9.64 ms，解码 314–358 ms，加载期 sky-only 帧 137–167（墙钟 2.08–2.35 ms），swap 14.01–14.40 ms（派生 6.66–6.94），换入后稳态墙钟 1.62–1.68 ms；`--no-gpu-mip` 的 CPU 退路窗口 96–105 帧、max 9.19–9.59 ms，去掉预算仍为 252–256 ms 单帧。像素：23 个用例的异步与 `--no-async-load` **逐字节一致**；GPU 与 CPU 链对照 16 例逐字节相同，其余最大 mean 0.0109（`load_stress`，28149 px 超零、0 通道差 >2）；pbr/instance 为 527/3589 px、单通道最大 50/60，transp 与 transp-nooit 为 1138/1137 px、matext 158 px，均只差 1 LSB。六份 720p Release 基线以 GPU mip 重新冻结（lights/probe 与 M3-04 逐字节一致，pbr 527 px、transp 1138/1137 px 差 ≤1），1080p 4× 墙钟 2.58–2.71 ms 与 M2-10 的 2.72 ms 持平。着色器 28 入口/56 产物（新增 `mip_filter` compute 与 `mip_copy` vert/frag），既有 21 个 DXIL 逐字节不变、4 个既有 SPIR-V 为已知调试名差异。Debug `--gpu-debug` 八场景（替换/突发/极端预算/错误传播/scratch churn 等）退出码符合预期、0 验证错误、无 `GPU mip generation failed`；CTest 4/4（Debug 与 Release）。逐值见架构 §10.6 与清单 M3-05 快照。
- KTX2/BasisU（M3-06）：`asset::ktx2` 用 libktx 在 worker 线程读 KTX2，BasisU（UASTC/ETC1S）统一转 BC7、原生 RGBA8 取 level 0、缺级与 `--no-ktx2` 转 RGBA8 交给现有 mip 链；`KHR_texture_basisu` 源优先、核心 `source` 回退。`ktx2_showcase.glb`（5 KTX2 + 5 张同像素 PNG 回退，6 primitive / 6 材质）的异步与 `--no-async-load` **逐字节一致**，全 KTX2 与同像素 PNG 孪生场景 `ktx2_showcase_png.glb` 也**逐字节一致**；KTX2 与 `--no-ktx2` 最大差 51 / mean 0.0056 / 5191 px（0.563%，28 通道 >8）。六份 720p 基线与 28 入口/56 产物不变；`out/m3-06-stability.sh` Debug 九套件（KTX2 视口/同步/关 KTX2/CPU mip/替换/突发/churn/首场景坏文件/不支持格式）0 验证错误、每次换入等待销毁组 0，运行期坏 KTX2 保留旧场景并 warning；CTest 4/4（Debug 与 Release）。1080p 4× 基准墙钟 2.61–2.77 ms、GPU 提交跨度中位数 1.32–1.48 ms，与 M3-05 的 2.58–2.71 ms 持平；KTX2 场景与 `--no-ktx2` 交错墙钟 2.63–2.83 ms。首次转码 Release 25.1–37.0 ms、同进程第二次 0.91 ms（libktx/BasisU 一次性初始化）。截图见 `docs/images/m3-06-ktx2.png`。
- Draco（M3-07）：`asset::draco` 在 worker 线程解码 `KHR_draco_mesh_compression`，按 uniqueId 取属性并写成 accessor componentType，索引统一 uint32，注入合成 bufferView 后完全复用既有 `AccessorDecoder`/上传/渲染路径；`--no-draco` 对压缩 primitive 直接失败并提示去掉开关或导出未压缩几何。`draco_showcase.glb`（612,100 B / 18,749 顶点 / 110,634 索引 / 4 primitive，3 个 Draco）对未压缩孪生（824,408 B，小 25.8%）：Draco 与 raw、异步与 `--no-async-load` 的 720p 截图均**逐字节一致**；`--no-draco` 退出码 1 且错误包含 `KHR_draco_mesh_compression`。Release 解码 13.52 ms、导入 31.34 ms（raw 9.30 ms），Debug 解码 346–583 ms，上传 2.14 MiB 与 raw 相同；1080p 4× Draco 1.94 ms vs raw 2.02 ms。六份 720p 基线与 56/56 着色器产物不变；`mr_gltf` 的 `testDraco` 覆盖无损三角形等价、共享 mesh 只解一次、`--no-draco`、坏位流/越界 bufferView/缺属性/非三角形/morph 拒绝；`out/m3-07-stability.sh` Debug 八套件 0 验证错误、等待销毁组恒为 0；CTest 4/4（Debug 与 Release）。截图见 `docs/images/m3-07-draco.png`。

- 后处理（M3-08）：Bloom（软膝阈值 + 6 级半分辨率 `RGBA16F` 金字塔）与 FXAA 默认开启，链路是线性 HDR → bloom → 曝光/合成/ACES/sRGB → FXAA → 交换链或截图目标。`out/m3-08-verify.sh`：`--no-bloom --no-fxaa` 的 23 个用例与 M3-07 状态**逐字节一致**、六份冻结 720p 基线 6/6 不变、后处理开启时 4 例重复截图逐字节一致、23 用例异步与 `--no-async-load` **逐字节一致**；着色器 36 入口/72 产物，既有 56 份中 54 份逐字节不变、只 `tonemap.frag` 的 DXIL 与 SPIR-V 变化。`out/m3-08-postdiff.sh`：合并矩阵 23 用例变化 18.2–44.4%、mean 0.1331–0.6863；仅 Bloom `pbr` 254,307 px（27.594%、最大 107）、`lights` 290,748 px（31.548%、最大 218）；仅 FXAA `pbr` 29,135 px（3.161%、30,668 通道 >8）、`transp` 28,759 px（3.121%）。`out/m3-08-perf.sh` 1080p 4× 4 档 × 3 轮：draws 12/23/13/24（bloom +11、FXAA +1、合并 +12），GPU 提交跨度中位数 0.67–1.74 ms、12 次运行全部 ≤4.0 ms，墙钟 2.66–3.23 ms。`out/m3-08-stability.sh`：Debug `--gpu-debug` 的 7 个后处理组合用例 + 7 次换入 0 验证错误、等待销毁组恒为 0，窗口脚本 10 次目标重建、退出码 0。`mr_render` 的 `testPostPipeline` 覆盖金字塔尺寸、软膝权重与 FXAA 亮度/方向；CTest 4/4（Debug 与 Release）。截图见 `docs/images/m3-08-post.png`。
- 多级 LOD 与剔除（M3-09）：`MSFT_lod`（node 级）链导入 + 屏幕覆盖误差选级 + compute 剔除探针，默认开启。`out/m3-09-verify.sh` 退出码 0：M3-08 的 23 用例矩阵（含六份历史 720p 基线）**23/23 逐字节不变**；16 用例 × 三臂 48 份截图全部退出码 0，异步与 `--no-async-load` **16/16 逐字节一致**；孪生门 `lod_showcase.glb --no-lod` == `lod_showcase_lod0.glb` **逐字节一致**（3,686,538 B）；16 份新冻结 720p 基线与 4 例重复截图一致；`各级绘制 + lod culled + 视锥剔除 == 打标图元数` 在 18 份带链日志成立；16:9 下 720p 与 1080p 同分布（`lod 3/2/4/0`、8,642 of 27,650），4:3 记录为 `lod 2/2/4/0`、6,338；78 份着色器产物对 M3-08 快照 **0 项变化**（仅多 `cull.compute` 两份）。量化：默认机位 −68.7 % 三角形、相对全 LOD0 只差 1.814 % 像素，距离扫描各档 1.8–36.2 %（`out/m3-09-verify.sh` 的 `vs-nolod.txt`）。`out/m3-09-cull-probe.sh` 8 臂 × 20 位姿全部 `errors=0` 且逐图元打包字精确相等。`out/m3-09-perf.sh` 1080p 4× 两场景 15 次运行：GPU 提交跨度中位数 1.29–1.75 ms 全部 ≤4.0 ms 预算，无链两臂差 3.7 %/13.1 %/10.9 %（15 % 容差内），链场景三臂区间互相覆盖。`out/m3-09-stability.sh`：Debug `--gpu-debug` 16 用例 0 验证错误、11/11 次运行期换入的等待销毁组恒为 0；CTest Debug/Release 4/4。发布 exe 5,264,896 B。截图见 `docs/images/m3-09-lod.png`。
- 大场景基准与长稳（M3-10）：自产 `scale_block.glb`（1,202,284 B；4,208 节点 / 4,203 图元 / 13 材质 / 6 图 / 542 条 3 级链 = 1,626 打标图元 / 820,966 LOD0 三角形 / 8 盏点光，另有蒙皮、morph 与节点动画道具各一）与孪生 `scale_block_lod0.glb`、低配 `scale_block_small.glb`。`out/m3-10-verify.sh` 退出码 0：M3-08 的 23 用例矩阵 **23/23 逐字节不变**、六份历史 720p 基线 6/6 不变、8 份规模基线冻结、异步与 `--no-async-load` 4/4 逐字节一致、孪生门 `scale_block --no-lod` == `scale_block_lod0.glb` **逐字节一致**（3,686,538 B，计数 45/30/31/3119/3023/3119/0/820966 完全相同）、重复截图一致、4,203 图元的 `--cull-probe` 20 位姿全部匹配、78/78 着色器产物不变。`out/m3-10-baseline.txt` 的 70 个键由 `out/m3-10-regress.sh` 复核：31 条条件全部在 ±10 %（带 1.0/2.0 ms 地板）内、计数器精确相等，主档 GPU 中位 3.10 ms / 最差位姿 7.27 ms / 墙钟 5.90 ms、低配 1.49 ms、常驻 524.31 MiB、首次就绪 141.31 ms、街面最差剔除 58.50 %、三角形中位下降 64.10 %。`out/m3-10-soak.sh`：720p 4× Release 跑 **165,000 帧 / 634.1 s**（目标 165,990，33 次心跳），每次心跳 `retired groups 0`、常驻 254.79 MiB 恒定、RSS 漂移 −2.56 %、0 验证错误；Debug `--gpu-debug` 的 512 框 LOD 叠加与三次换入两臂同样 0 验证错误（每次换入 0 个等待销毁组）。CTest Debug/Release 4/4。截图见 `docs/images/m3-10-scale.png`。
- 调试可视化（M3-11）：`--debug-view none|aabb|frustum|normals|material` 仅启动时生效。`out/m3-11-verify.sh` 退出码 0：四模式各两次截图逐字节一致；`aabb`/`frustum` 相对默认各多 1 个 draw 且日志框数/顶点数匹配（pbr 10 框 / 240 顶点、scale 自动取景 3,119 / 74,856、街面 1,368 / 32,832，均在 4,096 上限内）；`normals`/`material` 因关 OIT/Bloom/FXAA 为 12 draw，像素与默认差 100 %、彼此差 14.488 %，`aabb`/`frustum` 分别差 5.113 % / 9.685 %；常驻账本 none/frustum 251.10、aabb 257.10（overlays 6.00）、normals/material 133.91 MiB。78 份着色器产物对 M3-10 快照恰好 6 份变化（`scene.frag`/`oit.frag`/`tonemap.frag` 的 DXIL 与 SPIR-V）、0 新增/删除；完整 `out/m3-10-verify.sh` 退出码 0——23 用例矩阵、六份历史基线、异步/同步、LOD0 孪生门逐字节一致，八份规模基线 7/8（`1080p-street` 1 px +1 LSB：禁用两条调试分支仍复现，旧基线存证后重冻，门禁 8/8）。Debug `--gpu-debug` 四模式 640×360 / 20 帧 0 验证错误；CTest Debug/Release 4/4。`scale_block` 街面 `--novsync` 600 帧 3 轮 A/B：CPU 1.99 → 2.22 ms、墙钟 5.31 → 5.84 ms（188.2 → 171.1 FPS），如实登记为调试开销。截图见 `docs/images/m3-11-debug.png`。

- 资产注册表（M1-08）：`out/m1-08-verify.sh` 八段全绿，末行 **`M1-08 verify: PASS`**、退出码 0（逐项日志在 `out/m1-08-stats/` 与 `out/m1-08-pixel/`）：Release/Debug 干净构建 + CTest **5/5**（新目标 `mr_registry` 的 7 个用例覆盖规范化、成键、快照、LRU、预算、视图引用）；`A→B→A` 的第二次 A、首次 A 与单独直接加载 A 三份截图**逐字节一致**，命中行 `Asset registry: hit pbr_showcase.glb | decode skipped 8.28 ms | upload skipped 2.17 MiB` 配 `Upload window: 0 frame(s)`、`Registry swap: staging 0.00 ms` 且不产生自己的 `Upload frame` 行；`registry_shared_{a,b}.gltf` 的第二条插入是 `2 image view(s), 2 shared`，账本 `created 221, released 221, peak 113` 对绕过臂 `231/231, peak 123`，两臂截图逐字节一致；`--registry-capacity 1`/`--registry-gpu-mib 0`/`--no-asset-registry` 三臂 9 份截图与默认臂对应帧逐字节一致，前两者账本与绕过路径完全同形；`--registry-capacity 2` 连换 5 模型 6 次换入 `evictions 4`、全部 `0 retired group(s) waiting`、Debug 账本 `0 live`（`created 573, released 573, peak 134`）；`--no-asset-registry --no-bloom --no-fxaa` 重拍六份 720p 基线对 `out/m3-05-baseline` **6/6** 一致；命中/未命中同会话三轮中位 11.38/34.58 ms（`--load-budget 64` 9.93/53.59）、`scale_block ↔ scale_block_small` 13.44/165.72 ms，注册表负责的那段 219×/395×/107×；快照深拷成本 `scale_block` 2.59 ms + 命中拷回 1.09 ms，占该次命中 8.1 %（未触达改 `shared_ptr` 的 10 % 门槛）；Debug `--gpu-debug` 200 帧三次换入 0 验证错误；M3-10 长稳换入段重跑 `swaps=4 hits=2`、账本 `0 live`（`created 3451, released 3451, peak 155`）；内嵌完整 `out/m0-close-verify.sh`（→ M3-11 → M3-10 → M3-09 像素门）与 `out/m3-04-stability.sh` 全部退出码 0；零着色器改动，78 份产物与 M3-11 快照一致。逐值见架构 §10.13 与清单 M1-08 快照。
- 材质采样器按需分层（M6-04，2026-11-02）：`shaders/include/scene_shade.slang` 用 `MR_MAT_SLOTS ∈ {12, 1, 0}` 阶梯（12 条 `MR_HAS_<MAP>`、24 行 `#define`）包住 18 处材质采样点，兜底 `#if !defined(...)` 必须在阶梯之前（Slang 把未定义标识符按 0 参与比较），阴影图与三张 IBL 视图密排到前缀之后（无图 → `t0..t3`、仅 baseColor → `t0..t4`、全档仍 `t12..t15`），Vulkan 与 D3D12 两条声明分支各带一条 `#error`，寄存器号逐档写死不由宏算——片元采样器 16 → 5 → 4，而 `MAX_TEXTURE_SAMPLERS_PER_STAGE == 16` 一字未动，腾出位置的是密排而不是新语法。窄档入口是 `shaders/scene_mat0.slang` / `scene_mat1.slang` 两份薄包装（各只 `#define MR_MAT_SLOTS 0|1` 再 `#include "scene.slang"`），配 `CMakeLists.txt:224-225` 两条变体；无图材质在窄档读 `MR_FLAT_NORMAL_TEXEL`（`{128,128,255,255}/255`）复现 CPU 那张 1×1 R8G8B8A8 占位贴图，这是逐字节等价的前提。CPU 侧是 `MaterialTier{Full=0,BaseColor=1,None=2}`、`kMaterialTierSlots{12,1,0}`、`kSceneFragmentSamplers{16,5,4}` 与逐档 `static_assert`；管线槽 32 核心 + 16 窄档不透明 + 32 Forward+ = **80**（旧 64，窄档块排在核心之后所以原索引语义不变，Forward+ 基址 32 → 48），`GraphicsPipelineKey` 里没有 tier 字段——分档只靠片元着色器指针进缓存。`--material-tier` **默认 OFF**，开启后只对 legacy 家族的不透明绘制生效；语料 `assets/**/*.glb` + `tests/**/*.glb` 的 337 个材质里 222 个无图（65.9 %）加 80 个仅 baseColor（累计 89.6 %）可降档，27 个非前缀稀疏掩码（8.0 %）留在全 12 槽档。门禁 `out/m6-04-verify.sh` 十二段全绿、末行 **`M6-04 verify: PASS`**：两配置干净构建警告 0、CTest 6/6、`mr_render` 二进制含档位槽代数、**88 份现役产物（44 `.dxil` + 44 `.spv`）对 92 行累积快照**（92 = 88 现役 + 4 行退役 `ibl_env`；pre-M6-04 的 84 行逐字节不变、4 份新产物对 delta 相符）、SPIR-V 普查 44 模块 0 orphan / 46 行期望表 / 2 行退役项确认缺席；12 条历史像素臂（6 条 Vulkan 对 `out/m4-09-pixel-baseline` + 6 条 D3D12 对 `out/m3-06-baseline`）逐条 `identical`，窄档等价臂 18 份 BMP / 13 对两后端全部 `byte-identical to the twelve-slot path`，Forward+ 臂如实打印 `untiered family, scene pipelines 10`（家族不分层却仍预建 4 条用不到的窄档管线）；启动 A/B 三轮中位 `pbr_showcase` 102.02 → 103.77 ms、`scale_block` 155.39 → 160.71 ms，脚本自己声明管线数确定（6 vs 10）而跨度不判预算。口径重钉 68 处 / 16 份文件后八份历史门禁 **8/8 PASS**、墙钟合计 **46m20.069s**（唯一红跑是 `m1-08` 长稳臂的既有编排竞态，零改动重跑即绿、判据未回改），Metal 前端代理 **40 of 44**。机制见架构 §5.45、偏离见 §12 第 54 条、汇总 `out/m6-04-gate-summary.txt`、验收见清单「M6-04 材质采样器按需分层」。
- 屏幕空间环境光遮蔽（M6-03，2026-11-02）：`--ssao` 在阴影 pass 之后、cluster build 与场景着色之前插入三段——`shaders/prepass.slang` 的深度-法线预渲染（**复用场景顶点阶段**、自带一份片元体，把视空间距离与顶点法线打包进一张 RGBA16F gbuffer，旁边一份 `SAMPLECOUNT_1` 的只写 D32），`shaders/ssao.slang` 的半球 16 采样（golden-angle、8×8 线程组、`Load` 而非 `Sample`、带 `smoothstep` range check 与随距离增大的 bias），`shaders/ao_blur.slang` 的 4×4 box 模糊（固定 tap 序、边缘 clamp、就地折进 `lerp(1.0, mean, intensity)`，并在下标 0..3 写 width/height 头）。AO 因子交给片元的是一份 **storage buffer 而不是采样器**：SDL 片元 storage 槽 0（D3D12 `t16, space2`）在 legacy 家族、槽 4（`t20`）在 Forward+ 家族跟在四张 cluster 缓冲之后，**16 采样器上限一个格子都没花**，透射那半边同样 16/16 也不受挤压；落点是既有的 `ambient *= occlusion`，所以 AO 天然只衰减间接光、不动任何直接光项，透射背景保持不乘。六份 AO 片元孪生（`scene_ao`/`scene_fp_ao`/`oit_ao`/`oit_fp_ao`/`transmission_ao`/`transmission_fp_ao`）都是 `#define MR_SCREEN_AO 1` + `#include` 的薄包装，AO 代码全部在共享 `scene_shade.slang` 的守卫内。管线槽 80 → **144**（`32 core + 16 narrow opaque + 32 Forward+ + 32 AO legacy + 32 AO Forward+`），现场证据是 `Pipelines created` 的 scene 计数 6 → 12 与 `AO pipelines created: 2 prepass, 2 compute`；AO 孪生只对全 12 槽材质档存在（`#error "MR_SCREEN_AO requires the twelve-map tier"`），所以开关开启时不透明批退回 Full、`--material-tier` 被忽略并 warning。默认 **OFF**，off 路径字节不变（`--no-ssao` 与不带 flag 逐字节相同）。资源 1280×720 实测 `17.58 MiB/frame, 35.16 MiB for 2 frame(s)`，Debug 120 帧账本 `0 live … created 271, released 271, peak 132`，resize/最小化/还原冒烟 9 次目标重建、0 验证错误。门禁 `out/m6-03-verify.sh` 十七段全绿、末行 **`M6-03 verify: PASS`**（墙钟 5m2.567s）：**106 份现役产物（53 `.dxil` + 53 `.spv`）对 110 行累积快照**（110 = 106 现役 + 4 行退役 `ibl_env`；pre-M6-03 的 88 行逐字节不变、新增 18 行对 `out/m6-03-shader-delta.txt` 相符，且同轮再复现 `pre-M6-04: 84 rows byte-identical`）、SPIR-V 普查 53 模块 0 orphan / 55 行期望表 / 2 行退役确认缺席、`AO storage declarations: 3 legacy at bind 16, 3 Forward+ at bind 20, 6 in all`；12 条历史像素臂逐条 `identical`；正向对照四对（两后端 × legacy/FP）全部 `i0: byte-identical to the AO-off frame` + `i1: differs`；16 条开关矩阵臂（两后端 × MSAA 4/1 × legacy/FP × 含透射）全 exit=0；两条越界 CLI 臂 `--ssao-intensity 1.5`、`--ssao-radius 0.001` 各退出 1。像素影响量化：`--ssao --ssao-intensity 1` 对 `--no-ssao` 改 **1.86 %** 像素（Vulkan 17184/921600、D3D12 17187，最大通道和 287），AO 视图全帧均值 138.64、p05 71、p95 255、207 个圆整台阶——遮蔽集中在接触带而不是全画面压暗。代价按同轮 A/B 记录不判预算：CPU 编码跨度三轮中位 `pbr_showcase` prepass 0.318 / ao 0.169 ms、`scale_block` 0.518 / 0.131 ms，而 `scene` 与 `frame CPU` 两臂互相覆盖。九份历史门禁按新分母（44→53 变体 / 88→106 产物 / 92→110 行 / 46→55 表行 / 80→144 槽）重钉后重跑 **9/9 PASS**、墙钟合计 **53m37.708s**（四次红跑逐条归因，含 `m1-08` 那条既有编排竞态），Metal 前端代理 **49 of 53**。机制见架构 §5.46、偏离见 §12 第 55 条、汇总 `out/m6-03-gate-summary.txt`、验收见清单「M6-03 屏幕空间环境光遮蔽 SSAO」。

## 已知限制

- 阴影为单张关键方向光 shadow map（默认内置太阳，导入 directional 时由第一个接管），无级联/CSM；PCF 固定 3×3 采样；低角度光下仍可能出现轻微 acne，需要按场景调 bias/normal offset。
- 阴影调试视图只覆盖当前关键光源与整张 shadow map；frustum 线框关闭深度测试（可透过几何看到），仅用于诊断，不属于最终画面。
- 天空为启动时生成的程序化立方图（512²×6 面×8 mip，常驻 16 MiB），不支持外部 HDR 全景/立方图资产，也不支持运行期改变光照。
- IBL 环境来自上述天空立方图而非外部 HDR 贴图；辐照度/预过滤只在启动时算一次，不支持运行期切换环境；样本数与贴图尺寸为编译期常量。
- MSAA：只有几何覆盖抗锯齿，无 alpha-to-coverage、sample shading、深度 resolve；后处理 AA 只有 M3-08 的单档 FXAA，无 TAA/SMAA/CMAA；MASK `discard` 轮廓与阴影贴图不额外平滑（后者仍靠 PCF）；OIT 的 MSAA 合成是近似；采样数启动时固定，运行期不能切换；显存随采样数线性增长（8× 4K 约 3.3 GiB）。
- 点光/聚光：只有关键方向光投影，punctual 灯无阴影、无 cookie/IES；Forward+ 2D 分簇已完成（M6-01，见 §5.42，门禁 `M6-01 verify: PASS`）：非 key 灯超过 8 个且存在有限范围 point/spot 时自动启用，`--forward-plus`/`--no-forward-plus` 可强制开关；有限范围灯进 256 分簇池、其余非 key 灯仍走 8 个全局槽，未启用时仍是全局 8 灯循环。2D tile 只做保守包含，没有逐光源视锥剔除，溢出 tile 回退遍历全部分簇灯（只损性能）；directional 按 lux、point/spot 按 candela，单位不一致，需 `--light-scale` 校准；range 窗为 UE4 平滑近似，spot 半影为固定 `smoothstep`、无纹理调制。FP 家族首次激活要同步编译并缓存管线：冷缓存一次约 1–2 s（`scale_block --forward-plus` 首交换 1,058 ms D3D12 / 1,782 ms Vulkan），驱动缓存命中后为毫秒级，未做预热、登记为启动期成本（见 release-notes「未做 / 下一步」）。
- 节点动画只支持 TRS 与 morph 权重轨道（蒙皮见下文、变形目标见再下文），无动画混合/事件/时间轴 UI/倒放；matrix 节点不参与 TRS 动画；动画包围盒采样上限 256 个关键帧+中点，cubic 过冲可能漏检；动画绕序符号变化不自动修正；`--shadow-frustum-debug` 停留在初始化姿态；关键方向光动画路径已实现但当前夹具未做像素级覆盖。
- 异步加载（M3-04）：解码不可中断，「取消」只是丢弃结果，延迟上界为该任务剩余解码时间；只有一个待上传槽，无上传优先级与可见性驱动的作业排序，被 latest-wins 取代的槽已提交字节白花；单张 2048² 的 level 0 拷贝仍是 16 MiB 的原子块（≈9–15 ms）；CPU 派生状态（skin/morph/animation 初始化）仍在主线程，构成换入成本的主要部分；无加载进度显示。`--no-async-load` 回到同步阻塞路径。
- 资产注册表（M1-08）：键里的文件指纹是**字节数 + mtime**，没有文件监听、TTL 或内容校验，因此原地改写一个大小与时间戳都可能保持不变的副本时无法察觉；命中后只跳过解码与上传，`Scene swap` 里的安装段（派生状态 + 管线与绑定 + 记账，实测 11.24 ms）照付，所以总墙钟不会比未命中低一个数量级（注册表负责的那一段是 107–395×）。跨模型只共享**图片视图**，同一 mesh 的几何仍各存一份；`--no-async-load` 的同步路径会成键插条目但没有运行期二次加载，只有插入与 miss。淘汰只在换入点发生、只能整条丢，不做流式 LOD、按需释放或优先级驻留；缓存多留的字节单独一行报告，`Resident GPU memory:` 不含它。`--registry-capacity`/`--registry-gpu-mib` 在启动时固定，运行期不可改。
- GPU mip（M3-05）：生成以「图片视图整条链」为原子作业（一条命令缓冲、一个 fence），无法跨帧拆分，最重的 2048² 视图仍有一个 16 MiB 的 level 0 拷贝加 5.33 MiB 生成落在同一提交；scratch 每个视图临时分配并在 fence 后释放（最大 1024² `RGBA16F`，约 8 MiB），不跨作业复用；过滤固定为 2×2 盒式平均（法线贴图只多做一次重归一化），无 Kaiser/各向异性/自定义滤镜；运行时生成只针对 RGBA8 图片，KTX2 携带完整 BC7 链时直接上传、不走此路径（M3-06）；生成失败时整条视图退回 CPU 链并 warning，`--no-gpu-mip` 可整体关闭。
- KTX2/BasisU（M3-06）：只接受 2D、单层、非立方图、非数组的 KTX2；BasisU 统一转 BC7，不按 GPU 选 BC1/BC3/BC5/ASTC/ETC2；原生 RGBA8 只取 level 0、原生 BC7 直接使用，其它原生格式报出格式名并回退核心图片（不隐式降级）。原生 BC7 无法在 `--no-ktx2` 下转成 RGBA8，缺级原生 BC7 也无法重过滤，二者在没有核心回退图时会使场景加载失败。BasisU 缺级时退回 RGBA8 level 0 + 生成链。同一 KTX2 同时被 sRGB 与线性槽引用时两份视图各存一份 BC7 块（SDL 3.4.14 无 texture view API），但仍只有 RGBA8 单份的一半；不支持 KTX2 立方图/纹理数组/mip 流式/运行时编码，压缩纹理不参与 GPU mip 生成；首次 libktx/BasisU 转码有一次性初始化延迟（Release 25–37 ms、Debug 107–131 ms），同进程后续约 1–3 ms。
- Draco（M3-07）：只支持三角形网格、必须带 indices、不得带 morph targets，扩展映射中的属性不得 sparse；point cloud/线框/条带、`KHR_mesh_quantization` 量化 accessor 组合（M5-05 显式报错）、meshopt 与运行期编码均未实现。解码在 worker 内一次完成、不可中断，复杂资产的解码延迟与内存峰值仍是已知成本（300 万点级生产资产未压测）。Draco 会重排点/面顺序并旋转角点，本项目只承诺「属性值逐位 + 三角形集合」等价，不承诺索引流逐元素相同；有损量化的误差由资产方导出时决定，渲染器不补偿。`--no-draco` 不是回退路径，压缩位流绝不会被当作几何读取。
- 多级 LOD 与剔除（M3-09）：选级无时间迟滞，跨越阈值时可见 popping——有状态方案会让单帧截图与长运行分叉，破坏逐字节判定纪律，因此刻意不做。每链只有一个包围球且由**级别 0** 的世界 AABB 求并，细长或各级差异大的链被高估到精的一级；远处轮廓阴影随级别变粗，整链被丢时不再投射阴影。视锥测试仍逐 primitive，不按链合并。`--lod-max-level` 越界（如 9）是报错退出而非钳制；LOD 开关在启动时固定，运行期热切换与逐链 UI 不在本项。`--lod-debug` 超过 512 框静默截断、不 warning。GPU 剔除只作为离线探针存在（`--cull-probe` 逐位姿复核判定），不驱动绘制、运行期每帧不跑，绘制列表仍由 CPU 决定。材质级 `MSFT_lod`、LOD × 蒙皮/变形、按级别驻留的 LOD 流式注册表（M1-08 的按路径键控注册表只做整场景复用，不含逐级淘汰与流式上传）、GPU 驱动渲染（indirect）、每帧剔除与遮挡查询、meshlet/dither、`EXT_meshopt_compression` 未实现。
- 大场景基准与长稳（M3-10）：`scale_block` 是自产的 60 m 街区块，单张方向光 shadow map（无 CSM）的质量结论只在该尺寸成立；默认自动取景会把整块纳入视野，帧位姿 `culled 0`，剔除判据只能靠 `--benchmark-poses` 的街面近景位姿落实。`--benchmark-poses` 的位姿序列是编译期纯函数、不可配置；13 臂开关矩阵是单样本（只做时间中位比较），±10 % 门禁也只承诺同机、同驱动、同二进制、同会话。常驻账本只汇总 GPU 常驻（几何/索引/图片 mip/实例/调色板/morph/叠加/shadow map/天空/IBL/后处理/目标×2），不含交换链、staging 与驱动内部开销。第三方规模场景不随仓发布，只用 `assets/models/external/` + `MODEL=`/`POSES=`/`SIZE=` 的环境变量协议接入，预算表需按同硬件重新标定。`--heartbeat` 统计所有呈现帧（含加载期 sky-only），与只数就绪帧的 `--frames` 口径不同。长稳臂覆盖稳态与三次运行期换入；Alt-Tab 焦点切换与重复退出重开不在 `scale_block` 上重复，改由 `out/m0-27-window.ps1` 在默认 `pbr_showcase` 上覆盖。
- 调试可视化（M3-11）：四个视图只在启动时选择、运行期不能切换，非法值直接退出；`frustum` 画的是首次就绪/换入时冻结的自动取景视锥，此后 orbit/fly/resize 都不会更新，只能从外部观察；`aabb` 与既有线框一样**不做深度测试**（可透过几何看到），上限 4,096 框、超过则 warning 并截断（现测最大 3,119 框未触发），AABB 来自剔除用的保守 bounds 因此可能比网格略大；每帧重写最多约 75k 顶点（~2.4 MB）且只在开启时发生；`normals`/`material` 完全绕过 OIT/Bloom/FXAA 与曝光/ACES，只保留 MSAA 覆盖，不能与普通画面做同观感比较；不替代 `--shadow-map-debug`/`--shadow-frustum-debug`/`--lod-debug`，也没有对象拾取/高亮/文字 HUD/第二视口。
- 后处理（M3-08）：Bloom 无 firefly clamp（13-tap 已足够，极亮源靠强度校准）、无时间抖动/lens dirt/跨帧累积，升采样原地写回上一级使金字塔不能复用为其他中间纹理；可调的只有阈值与强度两个启动旋钮，knee 系数、级数与采样模式是编译期常量。FXAA 只有一档，无子像素混合与质量预设，对 MASK `discard` 轮廓与 1× 下的透明边缘改善有限，边缘质量主力仍是 4× MSAA。无自动曝光/直方图/眼适应，也没有色差/暗角/景深/运动模糊；开关启动时固定，运行期只有曝光可调（`[`/`]`）；`--shadow-map-debug` 绕过整条后处理。常驻显存为每帧槽 720p 5.87 MiB、1080p 13.18 MiB（金字塔 + LDR 目标，两帧在飞翻倍）。
- 蒙皮：仅线性混合蒙皮（LBS），不做对偶四元数；每顶点最多 4 个影响，`JOINTS_1..n` 被忽略；法线/切线用混合矩阵线性部分变换而非逐关节逆转置，强非均匀关节缩放下有偏差；蒙皮行列式符号变化不自动翻转烘焙绕序；无 CPU 蒙皮回退、调色板压缩或蒙皮实例合批优化，调色板静止时仍每帧上传；单 skin 1024 关节、全局 65536 矩阵上限，超限回退绑定姿态；蒙皮网格节点自身 TRS 按 glTF 规范忽略；`--shadow-frustum-debug` 线框不随蒙皮姿态更新。
- 变形目标：只支持相对（additive）增量，绝对目标（`mesh.extras.targetAttributes`）按属性丢弃并 warning；只有 POSITION/NORMAL/TANGENT 三类，无 UV/颜色/自定义属性、无纹理式 morph；每图元 16 个目标、全场景 32 MiB 增量上限，超限分别截断或整块作废；不解析 `extras.targetNames`，没有目标名与 shape-key 选择；无量化压缩（M3-04 起 CPU 侧增量在换入后释放，双侧并存只持续到上传完成），`--no-morph` 也只关渲染路径不省导入；包围盒取与权重无关的保守上界，最小姿态下剔除偏保守；morph 图元按 `morphed` 标志单独成批，与静态图元不共享批次。
- 半透明：默认加权混合 OIT（不做逐三角形排序）。它是近似——异色多层按「权重平均 + 精确覆盖度」合成，不等于真前到后；fp16 累加极亮自发光的多层可能丢精度；累加目标固定全分辨率，无低分辨率透明链路；已与 4× MSAA 联合验证（累加/权重逐样本 resolve），但合成仍不等于解析排序；BLEND 仍不参与阴影投射。`--no-oit` 退回 M1 的物体级远到近排序。
- 实例化：合批按 key 首现顺序排布，会打乱不透明批次的全局前到后顺序（只影响 overdraw，不影响画面结果）；实例缓冲每帧全量重传，无脏区间/增量更新；未接间接绘制与 GPU 剔除；per-instance 颜色/材质覆盖仍留待后续。
- 材质扩展：仍只支持 UV0，`KHR_texture_transform.texCoord` 或核心 `texCoord` 非 0 时警告并回退；非均匀缩放下切线基为近似，零面积变换回退原帧并警告；贴图槽覆盖 baseColor、metallicRoughness、normal、occlusion、emissive、specular、specularColor、clearcoat、clearcoatNormal、sheenColor、anisotropy、iridescenceThickness 十二个（M5-02），scene/OIT 片元 16 个采样器仍是 SDL_gpu 的硬上限（`MAX_TEXTURE_SAMPLERS_PER_STAGE == 16`）；「再加材质贴图需要改设计」这句自 M6-04 起要拆成两半读——**上限一个字节没动**，full 档仍把 12 材质 + shadow + IBL 用满，变的是一个材质**不再必须声明十二张**：`--material-tier`（默认 OFF）让无图与仅 baseColor 的材质改走 4/5 采样的窄档片元入口（机制见架构 §5.45、偏离见 §12 第 54 条、门禁 `out/m6-04-verify.sh` 十二段），腾出来的槽只在这两档里可用，不是全场景的免费预算；透射通道另有自己那一套 16/16、不分层；M6-03 的屏幕空间 AO **一个采样格子都不花**——它交给片元的是一份 storage buffer（legacy 在 `t16, space2`、Forward+ 在 `t20, space2`，SDL 片元 storage 槽 0 / 4），所以 AO 开启后 scene/OIT/透射三族仍是 16/16，这条上限自 M5-02 起没有被任何新特性改动过；`clearcoatRoughnessTexture`、`sheenRoughnessTexture` 与 `iridescenceTexture` 三张图只解析校验、按因子回退并 warning；各向异性只作用于直接光（IBL 镜面仍各向同性），切线帧在 UV 接缝与极点附近是近似；薄膜 iridescence 的 `nBase` 反推 clamp 到 0.99、TIR 用 `cosθ = 0` 近似，sheen 的 Charlie 瓣没有多次散射补偿；除 unlit/ior/specular 与这四层外，透射与体积（`KHR_materials_transmission`/`KHR_materials_volume`）已由 M5-03 用独立的 `transmission.frag` 通道补上（单层屏幕空间近似，限制见该节），扩散透射与色散（`KHR_materials_diffuse_transmission`/`KHR_materials_dispersion`）由 M5-04 复用同一条通道补上（限制见该节）；`KHR_materials_unlit` 直出 baseColor，emissive/occlusion/法线与阴影调试视图都不再参与；`KHR_materials_ior` 的 `ior=0` 按规范取 F0 = 1（legacy specular-glossiness），ior 与 specular 只改电介质，金属仍用 baseColor 作 F0、F90 = 1。
- 屏幕空间环境光遮蔽（M6-03）：AO 是**间接光遮蔽**而不是 GI——只乘在既有的 `ambient *= occlusion` 上，不做 SSGI、多次弹射、粗糙度或距离感知，也不替代资产里的 baked `occlusionTexture`（两者叠乘会双重压暗，需要按资产调 `--ssao-intensity`）。深度-法线预渲染**只有顶点法线**，不采样 normal map、不建切线基，所以凹凸贴图表面的 AO 边缘与着色边缘会错开（标准 SSAO 限制，`--debug-view ao` 就是用来观察它的）。gbuffer 只收**相机可见的 opaque + MASK 批**：BLEND/OIT 与透射面不写深度，它们采到的是自己背后那份不透明几何 → 玻璃与半透明面的 AO 偏浅（透射背景本身不乘 AO，这是设计口径不是疏漏）。gbuffer 与其自带的 D32 恒为**单采样**（`SAMPLECOUNT_1`，MSAA 4× 下也一样，因为 compute 按下标取 texel、那份深度只用于同批背面剔除），所以斜边缘的 AO 不受 MSAA 覆盖；AO 缓冲本身走**全分辨率**，无半分辨率档。半球 16 采样与 4×4 模糊都是**源内常量**（`kAoSampleCount`/`kAoBlurTaps`），不暴露为 CLI；噪声图案由像素坐标哈希旋转而来、**逐帧确定**，因此既不闪烁也没有时域累积（无 TAA）。四档参数只在启动期生效（AO 片元孪生与管线按 `--ssao` 在装配期创建，运行期不能热切换），且 `--ssao` 与 `--material-tier` **互斥**——AO 孪生只对全 12 槽材质档存在，开启后不透明批退回 Full 并打一条 warning。代价登记为同轮 A/B 的 CPU 编码跨度（预渲染 0.318–0.518 ms + AO 0.131–0.169 ms，`scene`/`frame CPU` 两臂互相覆盖），**没有新的性能预算**，也没做逐 pass 的 GPU 时间（SDL_GPU 无 timestamp query）。机制见架构 §5.46、偏离见 §12 第 55 条。
- 缺切线时使用屏幕空间导数 TBN（带切线网格在 UV 变换下会逆变换切线基），尚未接入 MikkTSpace。
- 材质变体（M5-06）：只在加载期由 `--variant NAME|N` 选一份，无运行期切换/UI 与逐图元覆盖；名称精确匹配且大小写敏感、重复名字取第一个，同一图元被两条映射覆盖同一变体属硬失败；映射只换材质索引、不换几何或 LOD 链；变体串进注册表键，同一资产的多个变体各占一条驻留条目。
- 性能：`--benchmark` 的 GPU 数字是逐帧串行化的提交→fence 跨度，包含驱动/队列开销，不是流水线稳态的纯 GPU 时间，也没有逐 pass 数据（`--pass-timings` 只有 CPU 分段，GPU 侧因 SDL_GPU 无 timestamp query API 只留接口）；4K 墙钟受 CPU 提交与呈现影响、波动明显；基准夹具是合成场景；自动资源泄漏检测已由 GPU 资源账本提供并进了本机门禁，但 CI 性能门禁与 CI 化脚本仍未接（M4-05）。
- 管线缓存只覆盖 `createScenePipeline`/`createShadowPipeline` 这两条创建路径（7 条命中缓存），天空、全屏与叠加管线仍各自直接创建。设备丢失与驱动错误策略、日志文件与崩溃信息块自 M4-07 起已落地（见上节与架构 §5.29），但仍不重建设备。
- DXIL 只做构建期验证（M5-03 起进入构建期、那一轮是 38/38；M6-01 给 Forward+ 加了八份产物，那一轮是 **42/42**；M6-04 的两条窄档入口再加四份，现役树是 **44/44** 容器过 `dxil.dll` 验证器 + 截断容器自检，见 `out/m6-04-verify/build-release.log:679-681`；M4-04 冻结包内为 37 个），**运行期签名在当前工具链不可得**（DXC 1.9/2026 的产物均无 `SIGN` part，见架构 §12 第 34 条），加载仍依赖 Windows 开发者模式。M4-04 的发布包普查把这个结论重新核对了一遍：包内 37 个容器仍是 0/37 带 `SIGN` part，签名问题**登记为未解决**而不是被绕过——关闭开发者模式的机器上 D3D12 路径仍可能拒绝加载；默认路径（M4-09 起的 Vulkan/SPIR-V）不受影响，发布说明必须写明这一点。
- Vulkan 后端（M4-01）已在本机实测可用，不再是「未适配」：`--driver vulkan` 下 41 个臂全部退出码 0、`--gpu-debug` 校验层在 `leakprobe` 之外 0 条错误，同一编排连跑两次 33/33 张截图逐字节相同，对 D3D12 基线的跨后端差值已按实测冻结（`out/m4-01-cross-backend-thresholds.txt`，34 行，逐通道最大 196）。代价是 SDL_gpu 的 Vulkan 后端**不做 SPIR-V 反射**，布局完全由 `src/` 上报的资源计数推导（「计数即布局」），因此着色器必须用组合采样器 `Sampler2D<T>`/`SamplerCube<T>`，且这份计数错不了还能跑通；跨后端画面**不承诺逐字节相同**（DXIL 与 SPIR-V 是两条浮点管线），只由容差报告背书。默认驱动顺序已被 M4-09 **有意改掉**：Windows 现在优先 `vulkan`、失败才回退 `direct3d12`（`src/gpu/device.cpp:148-156`），代价是「默认画面不变」这条从 M0 起成立的纪律在默认路径上不再成立；替代纪律是历史门禁的每一个启动点显式钉 `--driver direct3d12`（实测 `out/m4-09-pin.txt`：39 个文件 94 处），所以 D3D12 侧的逐字节回归网一分不丢，而 Vulkan 默认路径自己在可见窗口新录一份基线（`out/m4-09-pixel-baseline/`）。已知限制：`--hidden` 下 Vulkan 拿不到交换链图像（呈现帧机器停摆，见构建文档 §8）、`--mip-probe` 有 3/6 个合成用例在 Vulkan 侧自跳过（某一级 framebuffer 尺寸为 0）、Linux 上的 Vulkan 已由 M4-02 实测（lavapipe + 无头 Xvfb，只冻结自己的基线），macOS/Metal（M4-03）的 Windows 半边已实现、真机待 Apple 硬件（架构 §5.35、§12 第 44 条），机制见架构 §5.30、数字见 §10.14、偏离见 §12 第 37 条；M4-09 的数字见架构 §10.15、偏离见 §12 第 38 条，验收见清单「M4-09 Windows 默认优先 Vulkan 验收快照」。
- 第三方声明（M4-06）覆盖 vcpkg 安装闭包（14 端口）、静态链接闭包与 156 份自产资产，逐字许可文本在 `LICENSES/`、说明在[第三方许可与声明](docs/third-party-licenses.md)；它钉在安装树快照上，换 baseline、换三元组、加端口或往 `assets/` 放文件都必须重跑 `bash out/m4-06-verify.sh`。**`mr` 自有代码的许可证仍未选择**（选不选开源、加不加 SPDX 文件头是作者的决定），仓库因此没有根 `LICENSE`；运行期不打印声明（无 `--licenses`，保持零源码改动），也不产出 SPDX SBOM/CycloneDX。
- 发布包（M4-04）：`out/dist/mr-0.1.0-windows-x64.zip` 是**目录包**而不是安装器——没有 MSI/Inno Setup/卸载项/开始菜单快捷方式/文件关联，也没有单文件自解压；**没有 Authenticode 签名**，首次运行可能触发 SmartScreen 提示，声誉只能由发布方自行积累（没有 `--version` CLI，版本只出现在启动行 `mr 0.1.0 | SDL …` 与 PE 资源里）。`mr.exe` 保持 console 子系统（门禁要抓 stdout），交互式双击会先出现一个控制台窗口。zip 的逐字节确定性只承诺「同一份构建产物两次打包相同」，跨构建因 PE 链接时间戳而变。包只用「静态 CRT + 零 DLL + 11 个系统 DLL 的导入白名单」证明**不依赖开发环境**，但**没有在只装 Windows 的干净机器上验证过**（需要用户提供机器）；`vulkan-1.dll` 由 Windows 与显卡驱动提供，本机无法证伪其缺失时的行为。默认后端是 Vulkan（M4-09），包内同样不传 `--driver` 即 `vulkan`、失败才回退 `direct3d12`。
- CI（M4-05）最初只在 Windows 上接线（M4-02 起加了 Linux job），且**托管 runner 尚未跑过**（`.github/` 已创建但未推送，首跑是作者动作）；CI 不含任何 GPU/像素/性能/长稳臂（托管 runner 无 GPU），也不出包、不重跑声明门禁；macOS job 自 M4-03 起接线（`macos-14`，托管首跑未发生）；分支保护与必需检查属仓库设置，不在仓库文件里。
- 文档与发布说明（M4-08）：[发布说明](docs/release-notes.md)是 0.1.0 的机器可核对入口而不是完整手册——性能数字只引用架构 §10 的测量值、不重测，链接检查只证明目标文件存在（不校验锚点与语义），CLI 核对只证明 README 表里的 flag 都在 `mr.exe --help` 里（反向覆盖不做）——这一计数随 README 表走，M6-04 加 `--material-tier` 一行后 `tools/check_docs.py` 实跑打印的是 `ok cli: 75 flag(s) in the README table`（M4-08 冻结那天是 74，改的是行数不是判据），M6-03 的四条 AO flag（`--ssao`/`--no-ssao`/`--ssao-intensity`/`--ssao-radius`）进表后现役是 **79**；仍不拿 `mr.exe --help` 的行数当分母（那半实测 80 行，含 `--help` 自己那一行）。扫描面是 `docs/` 6 份加根 README 共 7 份，文档不进发布包（包内仍只有 `third-party-licenses.md`，改这一条要重跑打包门禁并重冻 134/哈希）。
- 引擎化能力（**2026-11-01 设计冻结；同日 S1 门面与 spike 宿主、S2 符号普查与第 6 个 C CTest、S3 `src/app` → `sample/app` 迁移、S4 的 ABI 追加面与 `out/m7-00-verify.sh` 七段门禁已落地，M7 之后未实施**）：现在仍是「单场景 glTF 查看器 + CLI」——没有对外 C ABI 的正式发布面、没有运行期增删或合并模型（运行期只有整场景替换），材质变体、灯池选择与 LOD 层级都在装载期定型。（**S1 之后的事实**：`include/mr/mr.h` 已导出 `mr_create`/`mr_begin_frame`/`mr_destroy`/`mr_get_last_error` 四个函数，`src/api/capi.cpp` 是门面，`sample/api/host.c` 是纯 C11 spike 宿主，构建树 `out/build/x64-<cfg>/abi/` 有 `mr.dll` + 导入库 + `mr_api_host.exe`；发布包仍不含任何导出 C 符号、`bin/` 仍零 DLL，`mr.exe` 仍是唯一交付入口。S2 的符号普查、S3 的 `src/app` → `sample/app` 迁移、S4 的 ctypes 与像素等价臂都还没做。）（**S2 之后的事实**：符号表从此是被核对的冻结记录——`CMakeLists.txt` 配置期派生 `api-manifest.txt`（4 行），`tools/check_capi.py` 只用标准库核「清单 ↔ 公开头声明 ↔ 真 `mr.dll` 导出表」并查前缀、C++ 修饰名泄漏、SDL 跨界与公开头纯 ASCII，两配置实测 `manifest=4 header=4 exported=4 missing=0 extra=0 decorated=0 sdl=0` PASS；新增第 6 个 CTest 项 `mr_capi`（源 `tests/test_capi.c`，C11，只 include 公开头、只链导入库，不开设备，0.06 s），`add_test(` 计数由 5 抬到 6。仍未做：S3 的 `src/app` → `sample/app` 迁移、S4 的 ctypes 臂与像素等价臂。）（**S3 之后的事实**：CLI 现在住在 `sample/app/`——`main.cpp` + `mr.rc.in` 逐字节搬迁、`src/app/` 已不存在，它是「宿主拥有窗口与事件循环」这条决定落地的第一个示例宿主；CMake 侧只有两行改动（`CMakeLists.txt:321` 的 `add_executable(mr sample/app/main.cpp)`、`:335` 的 `configure_file` 指向 `sample/app/mr.rc.in`），另有 6 份直读旧路径的门禁各改一行路径。exe 名、PE 资源、console 子系统、启动行与 84 份着色器产物都没变（可跑的那份 `out/m6-01-verify.sh` 迁移后整跑 PASS，六段全绿、12 条历史像素臂逐条 `identical`，见 `out/m7-00-s3-m601-gate.log`；其余五份门禁与内嵌链因 M6-01 的口径迁移债未整跑）。仍未做：S4 的 ctypes FFI 臂与像素等价臂，以及 `out/m7-00-verify.sh`。）（**S4 之后的事实**：上面三段里的「仍未做」与「manifest=4」「四个函数」都是各自那一轮的实况、保留原样；同日全部兑现。公开表现在是**五个函数**——`mr_create`/`mr_begin_frame`/`mr_destroy`/`mr_get_last_error` 加 `mr_capture(renderer, path)`，`api-manifest.txt` 5 行、两配置普查 `manifest=5 header=5 exported=5 missing=0 extra=0 decorated=0 sdl=0` PASS、`abi/mr.exp` 的字符串恰是那 5 个名字；`MrDesc` 尾部多了 `const char* shader_dir`（v0 跨度 52 B、v0 宿主实际会传 56 B、现役 `MR_DESC_LATEST_SIZE` 64 B、字段在偏移 56），`mr_create` 因此按 v0 跨度接受老宿主、并在读尾部字段前单独守卫，`sample/api/host.c` 新增 `--shader-dir` 与 `--capture`。「C ABI 即脚本缝」由 `tools/abi_ctypes.py`（纯标准库）证明：Python 自己镜像布局传 `size = ctypes.sizeof(...)`，51 字节的描述符被既有那句文案拒绝、56 字节且尾部 8 字节填 `0xDD` 的 v0 对象通过尺寸判据且毒尾从未被读，全字段臂 40 帧后 `mr_capture` 出图、`GPU resource ledger: 0 live`。ABI 层不是第二套渲染器由像素等价三臂证明：CLI 参考（显式 `--exposure 1.00` 对齐渲染器默认）、C 宿主与 ctypes 宿主的 1280×720 BMP 逐字节相同（`md5 1c64137abbcf4ceec2f123a71891f475`），反向对照 `--exposure 1.10` 确实不同；`bash out/m7-00-verify.sh` 七段末行 `M7-00 verify: PASS`、退出码 0。包体不受影响：`bin/` 仍零 DLL、发布包仍 134 文件且不含任何导出 C 符号、`mr.exe` 仍是唯一交付入口；仍未做的只剩 M7 及以后。）libmr C ABI 的九项参数已由作者拍板并冻结成 M7-00（纯 C11 单头 + 不透明句柄 + 动静两态并存、宿主拥有窗口与事件循环、公开头落 `include/mr/`、`MrSystem` 是脚本与物理的唯一扩展缝、不内置脚本 VM、Jolt 与自研最小窄相都做成默认 OFF 的可选构建参数），场景组合（M7）、ABI 全表面（M8）、固定步长确定性（M9）、物理（M10）与内容管线（M12+）只做路线登记。机制与约束见架构 §5.43 与 §12 第 52 条，九项决定与验收判据见清单「M7-00 libmr C ABI 契约冻结与 spike」「M7+ 路线登记」。
- 截图格式为 BMP；10/16 位 HDR 显示与色彩管理未做。

## 文档

- [文档索引与目标](docs/README.md)
- [架构分析](docs/architecture.md)
- [实施清单](docs/implementation-checklist.md)
- [构建与工具链](docs/build-and-toolchain.md)
- [第三方许可与声明](docs/third-party-licenses.md)
- [发布说明](docs/release-notes.md)
