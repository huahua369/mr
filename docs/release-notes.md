# mr 0.1.0 发布说明

发布日期：2026-10-29。平台：0.1.0 发布包只有 Windows x64；同一棵源码自 M4-02（2026-10-29）起也支持 Linux x64 的编译、无头运行与 CI（机制见[架构](architecture.md) §5.34，验收见[实施清单](implementation-checklist.md)「M4-02 Linux 支持验收快照」），但 Linux 不产出发布包。本文件是 0.1.0 的**发布入口**：只放可核对的事实与指向权威章节的链接，不复制会随代码移动的细节。架构、构建与逐里程碑的验收数字仍是各自的权威来源。

## 发布物

| 项 | 值 |
| --- | --- |
| 版本 | `0.1.0` |
| 包 | `mr-0.1.0-windows-x64.zip` |
| 字节 | `8,989,220` |
| sha256 | `345552fd255f6883c8fbfe0ffb91dd969eb3b603a48a9c866355300934d7b924` |
| 文件 | `134`（1 exe + 1 map + 74 着色器 + 27 资产 + 30 许可文本 + 1 声明） |
| 着色器 | `74` = `37` `.dxil` + `37` `.spv` |
| 单元测试 | `6` |

包内布局（解压后顶层目录即 `mr-0.1.0-windows-x64/`）：

```text
mr-0.1.0-windows-x64/
  mr.exe                     静态 CRT，唯一可执行文件
  mr.map                     Release 链接映射，供 bin/mr.map 式离线符号化
  third-party-licenses.md    第三方许可与声明
  shaders/                   74 份着色器产物（37 DXIL + 37 SPIR-V）
  assets/                    27 份运行期资产（默认模型与样例）
  LICENSES/                  30 份逐字许可文本
```

包由 `out/m4-04-package.sh` 从一次 Release 构建经 `cmake --install` 白名单落盘，再用固定时间戳、条目排序的 `out/m4-04-zip.py` 压出；同一构建两次打包逐字节相同（M4-04 验收快照）。本包冻结于 2026-10-29，**不随 M5-01～M5-06 与 M6-01 重新打包**：M5 六个里程碑共 66 份新自产资产（7 个 showcase 加 59 个正/负向夹具）与 8 份着色器产物差异（M5-01/M5-02 重切 scene/oit/shadow × DXIL/SPIR-V 共 6 份，M5-03 新增 `transmission.frag` × DXIL/SPIR-V 共 2 份，M5-04 不新增产物、只重钉 `transmission.frag` 两份，M5-05/M5-06 不动任何着色器），M6-01 再新增 1 个 showcase、3 份夹具与 8 份着色器产物（`cluster_build.compute` 与 `scene_fp`/`oit_fp`/`transmission_fp` 各 DXIL/SPIR-V），这些只在源码树与门禁里，包内仍是旧字节；未来按新资产表出包会从 134 份变成 155 份（38 份资产、84 份着色器产物），并换掉 M5 重切的 6 份 + 新增 2 份 + M6 新增 8 份产物。

**2026-11-02 口径注**：M6-04 材质采样器按需分层又给源码树加了 4 份产物（`scene_mat0.frag`/`scene_mat1.frag` 各 DXIL + SPIR-V，见 `out/m6-04-shader-delta.txt`），因此同一算法的下一版包体是 **159 份**（1 exe + 1 map + **88** 份着色器产物 + 38 份资产 + 30 份许可文本 + 1 份声明），并另加 M6-04 的 4 份。**这句只是算术，不是重新打包**：本文件的「发布物」七键表（`0.1.0` / 134 份 / 74 份 / sha256 `345552fd…`）仍是 M4-04 冻结那一份，真出包必须重跑 `out/m4-04-package.sh`、`out/m4-04-zip.py` 与打包门禁并同批重冻七键与哈希。

**2026-11-02 口径注（M6-03）**：M6-03 SSAO 再加 **18** 份产物（9 个新变体 × 两后端：`prepass.frag`、`scene_ao.frag`、`scene_fp_ao.frag`、`oit_ao.frag`、`oit_fp_ao.frag`、`transmission_ao.frag`、`transmission_fp_ao.frag`、`ssao.compute`、`ao_blur.compute`，见 `out/m6-03-shader-delta.txt` 的 18 行哈希），它不新增任何资产、许可文本或声明，所以下一版包体的算术是 1 exe + 1 map + **106** 份着色器产物 + **35** 份资产 + 30 份许可文本 + 1 份声明 = **174 份**。**同批更正资产项**：上面那句 M6-04 口径注与本文「发布物」段末的「155 份（38 份资产）」都把资产数写成了 38，实测不是——`cmake --install` 的资产项只取仓库 `assets/` 目录并排除 `.gitkeep`（`CMakeLists.txt:462-463`），现测是 **35** 份 = 冻结包内的 27 份 + M5-01～M6-01 新增的 8 份 showcase（`material_shading`/`material_layers`/`material_transmission`/`material_diffuse_transmission`/`quantized`/`quantized_float`/`material_variants`/`lights_cluster`），因此 M6-01 那一轮的算式应是 152 份（84 产物 + 35 资产）、M6-04 那轮是 156 份（88 产物 + 35 资产），本轮 156 + 18 = **174**；原文按历史记录保留、只在此更正，两处都仍只是算术。资产项只能从活树测：`assets/**/*.glb` 在 `.gitignore:365` 里不入库，历史提交里查不到这一项。

## 运行要求

- Windows 10/11 x64，显卡驱动提供 Vulkan 1.x 或 D3D12。
- **无需安装 VC++ 运行库**：静态 CRT，包内 0 个 `.dll`，`mr.exe` 的导入表只有 11 个 Windows 系统 DLL。
- 不传 `--driver` 时优先 Vulkan（SPIR-V），失败才回退 D3D12（DXIL）。
- DXIL **未签名**：当前 DXC 工具链不产生 `SIGN` part（包内 0/37），D3D12 在未开发者模式的机器上可能拒绝加载；默认的 Vulkan 路径不受影响。需要强制后端时用 `--driver vulkan` / `--driver direct3d12`（显式指定不做回退）。

运行：

```bat
mr.exe                       :: 默认 assets/models/pbr_showcase.glb
mr.exe --help                :: 70 个选项，GPU-free
mr.exe --driver vulkan --width 1600 --height 900
mr.exe --hidden --screenshot shot.bmp --frames 40
mr.exe --model assets\models\scale_block.glb --benchmark --hidden --novsync
```

解压即安装，删除目录即卸载：不写注册表、不驻留服务、无自动更新。资产按**可执行文件所在目录**解析，`--asset-root DIR` 可指向别处的 `assets/`。

〔2026-11-02 更正：上面那条 `--help :: 70 个选项` 是把包内 `mr.exe` 重新解压后实测的行数（`^  --` 70 行、整段 79 行），此前写的 75 是**当时 README「主要 CLI」表的 flag 数**、不是包内帮助文本的选项数，两个基数不同源。源码树的 `--help` 现在实测 **80** 个选项行（M6-04 的 `--material-tier` +1 与 M6-03 的 `--ssao`/`--no-ssao`/`--ssao-intensity`/`--ssao-radius` +4），README 表现在 **79** 条 flag——`tools/check_docs.py` 的判据是「表里每一条都出现在 `--help`」，它打印的 `ok cli: 79 flag(s)` 才是文档口径要跟的数，`--help` 自身的行数从不作分母。包体仍是 M4-04 那一份，`--ssao` 只存在于源码树。〕

## 0.1.0 能力

- **M0 工程基线**：窗口/设备/交换链、深度、着色器构建、资源账本与泄漏报告、断言宏、上传探针、管线缓存、CPU 分段计时、构建期 DXIL 验证、Alt-Tab 与退出重开专项。
- **M1 静态 glTF PBR 查看器**：`.glb/.gltf` 导入、金属度-粗糙度 PBR、完整材质贴图、alphaMask/BLEND、双面与负缩放、阴影、HDR + ACES、截图、性能基线；补做项 M1-08 按路径键控的资产注册表（命中跳过解码与上传、跨模型共享图片视图、capacity/LRU 预算）。
- **M2 十项**：方向光阴影与调试、IBL、天空盒、实例化合批、逐像素半透明 OIT、点光/聚光、材质扩展（`KHR_texture_transform`/`KHR_materials_emissive_strength`）、MSAA 离屏解析、性能与回归。
- **M3 十一项**：节点动画、GPU 蒙皮、变形目标、异步加载与运行期替换、GPU mip 生成、KTX2/BasisU、Draco、Bloom + FXAA、多级 LOD/剔除、大场景基准/10 分钟长稳、调试可视化。
- **M4 已落地**：Windows 上的 Vulkan 运行验证（M4-01）、Windows 默认优先 Vulkan（M4-09）、Linux x64 编译/运行/CI（M4-02，只冻结 Linux 自己的基线）、发布打包（M4-04）、CI 化（M4-05）、第三方声明（M4-06）、稳定性（M4-07）、文档与发布说明（M4-08，即本文件与 `tools/check_docs.py`）。**macOS/Metal（M4-03）设计已冻结、Windows 半边已实现（2026-10-31），真机验证待 Apple 硬件**：Apple 只产 metallib 的构建分支、`xcrun`/Metal 配置期探测、`__APPLE__` 的 METALLIB-only 请求、BC7 探测 + KTX2 回退 RGBA8、Metal 前端代理 34/38 直编 + 4 条 Slang 发射器已知限制（行主序反证）均已落地，门禁 `M4-03 windows half: PASS`，机制见[架构](architecture.md) §5.35、偏离见 §12 第 44 条。
- **M5-01 材质着色扩展**（2026-10-30，源码后于本包）：`KHR_materials_unlit`、`KHR_materials_ior` 与 `KHR_materials_specular` 的导入校验与着色——材质贴图槽 5→7（新增 specular 与 specularColor，共 11 个片元采样器）、`SceneMaterialPS` 224→320 B，三个扩展以位域开关驱动，未使用扩展的资产走原路径并保持历史基线逐字节一致。机制见[架构](architecture.md) §5.36、偏离见 §12 第 45 条。
- **M5-02 材质层扩展**（2026-10-30，源码后于本包）：`KHR_materials_clearcoat`、`KHR_materials_sheen`、`KHR_materials_anisotropy` 与 `KHR_materials_iridescence` 的导入校验与分层着色——材质贴图槽 7→12（新增 clearcoat、clearcoatNormal、sheenColor、anisotropy 与 iridescenceThickness）、`SceneMaterialPS` 320→544 B、scene/OIT 片元用满 SDL_gpu 的 16 个采样器上限；clearcoatRoughness/sheenRoughness/iridescence 三张贴图只解析校验、按因子回退并 warning。四层着色在独立 `shadeSceneLayered` 里，未启用扩展的资产保持历史基线逐字节一致；transmission/volume 系列由 M5-03 补齐。机制见[架构](architecture.md) §5.37、偏离见 §12 第 46 条。
- **M5-03 透射材质扩展**（2026-10-30，源码后于本包）：`KHR_materials_transmission` 与 `KHR_materials_volume` 的导入校验与屏幕空间折射——`scene`/`oit` 的 16 个片元采样器已满，透射面因此走独立的仅 fragment `transmission.frag`（14 个采样器 + 4 个 UBO，`SceneMaterialPS` 保持 544 B，新增 176 B 的 `TransmissionPS`）；主通道改 `RESOLVE_AND_STORE` 后把 HDR 颜色拷进每帧槽的 `sceneColorCopy` 供折射采样，透射 pass 位于主通道与 OIT 之间、写深度、近→远不合并，`--no-transmission` 关闭整条通道且不分配拷贝。既有 74 份着色器产物逐字节不变、只新增 2 份，`material_transmission_showcase.glb`（9 材质、7 个透射）在两后端 1280×720 各出一份截图。机制见[架构](architecture.md) §5.38、偏离见 §12 第 47 条。
- **M5-04 材质扩散透射与色散**（2026-10-30，源码后于本包）：`KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion` 的导入校验与着色——扩散透射复用 M5-03 的 `transmission.frag` 与透射批次（`TransmissionPS.diffuseParams.z` 模式位），透射片元采样器 14→16（新增扩散透射图与颜色图，恰好用满 SDL_gpu 上限）、`TransmissionPS` 176→272 B，`SceneMaterialPS` 保持 544 B，产物仍是 76 份、只有 `transmission.frag.{dxil,spv}` 重钉；扩散项用自身 UV 的 5 tap 背景混合替换基底权重，色散在「transmission + volume + dispersion > 0」时把 IOR 按 `±0.025·dispersion·(ior−1)` 采成三通道各折射一次；`material_diffuse_transmission_showcase.glb`（9 材质）在两后端 1280×720 各出一份截图。机制见[架构](architecture.md) §5.39、偏离见 §12 第 48 条。

- **M5-05 KHR_mesh_quantization 量化网格导入**（2026-10-30，源码后于本包）：按规范接受量化属性——POSITION/TEXCOORD_0 的 BYTE/UBYTE/SHORT/USHORT（归一化与非归一化）、NORMAL/TANGENT 的归一化 BYTE/SHORT、量化 morph 增量——解码复用 `AccessorDecoder` 的四条规范公式，解量化交给节点变换/`inverseBindMatrices`/`KHR_texture_transform`，AABB 由解码后的 POSITION 计算。扩展进入 `extensionsRequired` 白名单；声明按 `extensionsUsed ∪ extensionsRequired` 判定，used-only 接受并 warning 一次（解释性偏离），完全未声明却出现量化基属性则失败并点名缺失扩展；非 FLOAT 属性的合法性收敛成一张表（COLOR_0/WEIGHTS_0/JOINTS_0 不扩），Draco 与量化 accessor 组合显式报错。纯导入项：不改 `shaders/`、不改 `src/render/`、无新 CLI，76 份着色器产物逐字节不变、管线槽仍 32；`quantized_showcase.glb`（59,520 B）与浮点孪生 `quantized_showcase_float.glb`（90,908 B）两后端 1280×720 逐字节相同，12 条历史像素臂逐字节一致，3 个正向夹具加载成功、9 个负向夹具逐一失败/回退。机制见[架构](architecture.md) §5.40、偏离见 §12 第 49 条、验收见[实施清单](implementation-checklist.md)「M5-05 量化网格导入验收快照」。

- **M5-06 KHR_materials_variants 材质变体**（2026-10-30，源码后于本包）：加载期按根 `variants[]` 表与逐图元 `mappings[]`（材质 → 变体下标）把图元材质换成所选变体，未映射图元保持核心材质；`--variant NAME|N` 先按名称精确匹配（大小写敏感、不 trim）再按 0-based 下标，未选择时全部走核心材质。全部映射无论是否选择都校验（对象形状、材质与变体下标范围），同一映射内重复下标 warning 后去重，同一图元由两条映射覆盖同一变体硬失败，重复变体名 warning 且名称选择取第一个；资产没有该扩展时 `--variant` 直接失败并列出候选。纯导入项：不改 `shaders/`、`src/render/` 的渲染逻辑（只多一个配置透传）、无 Shader 产物变化，76 份产物逐字节不变、管线槽仍 32；`material_variants_showcase.glb`（73,820 B、3 变体、9 映射、6 材质、1,626 三角形）两后端不选择与变体 0 逐字节相同、与其余两变体各 5,815 px 差异，`--variant` 名称与下标输出逐字节相同、重跑逐字节相同，12 条历史像素臂逐字节一致，2 个正向与 5 个负向夹具进 `testMaterialVariants`。机制见[架构](architecture.md) §5.41、偏离见 §12 第 50 条、验收见[实施清单](implementation-checklist.md)「M5-06 KHR_materials_variants 材质变体验收快照」。
- **M6-01 Forward+ 2D 分簇照明**（2026-10-31，源码后于本包）：16×16 tile、每 tile 最多 64 个索引、分簇池 256 + 全局 8，`range > 0` 的 point/spot 进簇池，非 key directional 与无界 point/spot 仍走全局 8；auto 在非 key 灯 >8 且存在有限范围灯时启用，`--forward-plus`/`--no-forward-plus` 可强制，诊断行 `Forward+: on|off (reason) | clustered N/256 (M dropped) | global G/8 | tiles WxH, K=64`。四张片元只读 storage buffer 占 `t16..t19, space2`、不占采样器；新增 `cluster_build.compute` 与 `scene_fp`/`oit_fp`/`transmission_fp` 三个 FP 片元变体（42 变体 / 84 产物），管线槽 32→64，旧 76 份产物与 12 条历史像素臂逐字节不变；溢出 tile 置 bit31 并回退遍历全部 256 灯。门禁 `out/m6-01-verify.sh` 末行 `M6-01 verify: PASS`（`out/m6-01-verify-2026-10-31-run2-pass.log`），机制见[架构](architecture.md) §5.42、偏离见 §12 第 51 条、验收见[实施清单](implementation-checklist.md)「M6-01 Forward+ 2D 分簇照明」。
- **M6-04 材质采样器按需分层**（2026-11-02，源码后于本包）：单个材质**不再必须声明十二张贴图**——`shaders/include/scene_shade.slang` 按 `MR_MAT_SLOTS ∈ {12, 1, 0}` 分档（12 条 `MR_HAS_<MAP>` 守卫 18 处采样点，阴影图与三张 IBL 视图密排到前缀之后），两份窄档入口 `scene_mat0.slang`（无贴图）/`scene_mat1.slang`（仅 baseColor）各只 `#define` 一个数字再 `#include "scene.slang"`；片元采样器 16 → 4/5，而 SDL_gpu 的 `MAX_TEXTURE_SAMPLERS_PER_STAGE == 16` 与全档十二槽声明一字未动。CPU 侧新增 `MaterialTier`/`kMaterialTierSlots`/`kSceneFragmentSamplers` 三张表与逐档 `static_assert`，管线槽 32 核心 + 16 窄档不透明 + 32 Forward+ = **80**（旧 64，窄档块加在核心之后所以旧索引语义不变）。新 CLI `--material-tier` **默认 OFF**：不加开关时管线号、绑定与像素与 M6-04 前逐字节相同；开启后只对 legacy 家族的不透明绘制降档（Forward+ 家族、BLEND/OIT 与透射通道不分层，引用非前缀贴图组合的材质回落全档）。语料（`assets/**/*.glb` + `tests/**/*.glb` 的 337 个材质）里 222 个无图 + 80 个仅 baseColor（累计 89.6 %）可降档。变体 42 → **44**、产物 84 → **88**，累积快照 `out/m6-04-shader-md5.txt` 92 行（88 现役 + 4 行退役 `ibl_env`）对 pre-M6-04 的 84 行逐字节不变、只新增 4 行，SPIR-V 期望表 46 行；12 条历史像素臂逐字节不变，窄档等价臂 18 份 BMP / 13 对在两后端都逐字节相同；Forward+ 家族不分层却仍预建 4 条用不到的窄档管线（`Pipelines created: 6 → 10`）与启动跨度只记录不判预算，都登记为偏离。门禁 `bash out/m6-04-verify.sh` 十二段末行 `M6-04 verify: PASS`（`out/m6-04-verify.log`），机制见[架构](architecture.md) §5.45、偏离见 §12 第 54 条、验收见[实施清单](implementation-checklist.md)「M6-04 材质采样器按需分层」。
- **M6-03 屏幕空间环境光遮蔽**（2026-11-02，源码后于本包）：`--ssao` 打开一条三段式 SSAO——`shaders/prepass.slang` 把可见几何的深度-法线写进一份 RGBA16F G-buffer（x 是相机前距离、yzw 是视图空间着色法线；它**只带片元半边**、复用四份现役场景顶点着色器，所以没有新顶点产物），`shaders/ssao.slang` 以 16 个黄金角半球抽样（`Load` 而非 `Sample`、逐像素整数哈希旋转、`bias = max(radius·0.02, distance·2e-3)`）产出可见性，`shaders/ao_blur.slang` 再做一次固定抽头顺序的 4×4 盒式模糊并把强度折进 `lerp(1, mean, intensity)`。交给片元的载体是**一张只读 storage buffer**（legacy 在 `t16, space2`、Forward+ 在 `t20, space2`，即 SDL 片元 storage 槽 0 / 4），所以 SDL_gpu 的 16 个片元采样器上限**一分没花**，scene/OIT/透射三族在 AO 开启后仍是 16/16；AO 片元孪生 6 份（scene/oit/transmission × legacy/Forward+）就是在未改动的函数体上多 `#define MR_SCREEN_AO 1`。管线槽 80 → **144**（AO 块只复制 32 个核心槽：80..111 legacy、112..143 Forward+）。CLI 是 `--ssao`/`--no-ssao`/`--ssao-intensity`（0–1，默认 1）/`--ssao-radius`（0.01–10，默认 0.5）四条加 `--debug-view ao` 一个取值，**默认全 OFF**；`--ssao` 与 `--material-tier` 互斥，编译期 `#error`、CPU 侧把不透明批次钉回 Full、CLI warning 三处都拦，所以孪生是 6 份而不是 6×3=18 份。每帧两张全分辨率流式缓冲合计 `17.58 MiB/frame`（2 帧在飞 35.16 MiB），不开 `--ssao` 时一条都不分配；resize 走离屏目标重建，Debug `--gpu-debug` 120 帧账本 `0 live`。变体 44 → **53**、产物 88 → **106**、累积快照 `out/m6-03-shader-md5.txt` **110 行**（106 现役 + 4 行退役 `ibl_env`）对 M6-04 的 92 行只新增 18 行、SPIR-V 期望表 46 → **55** 行、Metal 前端代理 **49 of 53**；12 条历史像素臂逐字节不变、16 臂开关矩阵（两驱动 × MSAA 4/1 × legacy/Forward+ × 普通/透射）全部退出 0、`--ssao-intensity 0` 的画面与 AO 关闭逐字节相同、默认参数下画面改动 vk 1.86 %（逐通道最大差 287）；预渲染与 AO 跨度只记录不判预算。门禁 `bash out/m6-03-verify.sh` 十七段末行 `M6-03 verify: PASS`（`out/m6-03-verify.log`），9 份历史与链式门禁按新分母重钉后重跑 **9/9** PASS（`out/m6-03-gate-summary.txt`、`out/m6-03-rerun/`），机制见[架构](architecture.md) §5.46、偏离见 §12 第 55 条、验收见[实施清单](implementation-checklist.md)「M6-03 屏幕空间环境光遮蔽 SSAO」。

逐项机制与数字见架构 §5 与 §10；里程碑状态见[实施清单](implementation-checklist.md)。

## 构建

前置：Windows x64、Visual Studio（含 C++ x64 工具链与 CMake/Ninja）、设置 `VCPKG_ROOT`，首次构建需要网络供 vcpkg 取端口。

```bat
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release

cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug
```

发布包：先有一次 Release 构建，再执行 `bash out/m4-04-package.sh`，产物落在 `out/dist/mr-0.1.0-windows-x64.zip`。

CI（M4-05）：入口点 `tools/ci_windows.sh` 被 `.github/workflows/ci.yml` 与本机门禁以同一条命令行调用，判据只有 GPU-free 四项（两配置零警告构建、CTest 5/5、76 份着色器产物普查与 38 个 DXIL 容器当场复验、`mr.exe --help` 冒烟）。托管 runner 的首次运行尚未发生。〔M4-02（2026-10-29）起 workflow 多了 `linux` job（钉 `ubuntu-24.04`，入口 `tools/ci_linux.sh`，普查 `--no-stamp`），Windows job 的命令行不变，见架构 §5.34。〕〔2026-11-01 复测：普查已是 `manifest=84 dxil=42 spv=42`，此处 76/38 是 M4-05 冻结时的历史数字，保留原样。〕〔2026-11-01 M7-00 S2 复测：CTest 判据已是 **6/6**（第 6 项 `mr_capi` 不开设备，Release 0.06 s / Debug 0.10 s），此处 5/5 同上保留；同一批把 `add_test(` 计数抬到 6，本文件「单元测试」行与 4 份 CI 口径注释同批重钉。〕〔2026-11-02 M6-03 复测：`tools/ci_shader_census.py` 现打印 `manifest=106 dxil=53 spv=53`，`tools/ci_{windows,linux,macos}.sh` 与 `.github/workflows/ci.yml` 的分母同批重钉（44 → 53 变体、88 → 106 产物、92 → 110 快照行、46 → 55 SPIR-V 行），CTest 判据仍是 **6/6**（本轮没有新增测试项，AO 的槽代数并进了既有 `testMaterialVariants`）；本段 76/38 与 84/42 两句都是历史实况、按原样留档。托管 runner 首跑仍未发生。〕

libmr C ABI（清单 M7-00 S1，2026-11-01）：同一条 `cmake --build --preset x64-release` 会多出两个目标——SHARED `libmr`（`OUTPUT_NAME mr`）与 C11 spike 宿主 `mr_api_host`，制品落在 `out/build/<preset>/abi/` 而不是 `bin/`，所以 `bin/*.dll` 仍是 0 份、M4-04 的包体与白名单不受影响，出包命令与包体七键都不变。跑 spike 宿主：`out\build\x64-release\abi\mr_api_host.exe --driver direct3d12 --frames 60`（可见窗口，资产由编译期宏指回 `bin/assets`，着色器从 `abi/shaders` 读）；`--selftest` 臂只验参数与截断契约、不建设备。

libmr C ABI 符号普查（清单 M7-00 S2，2026-11-01）：`cmake --preset x64-release` 配置期还会写出 `out/build/<preset>/api-manifest.txt`（4 行，与 `shader-manifest.txt` 同一形状）。核对不需要 Visual Studio 环境（`dumpbin` 只在开发者提示符里存在，普查器因此自带 PE 解析）：`python tools/check_capi.py --manifest out/build/x64-release/api-manifest.txt --dll out/build/x64-release/abi/mr.dll`，判据行 `capi census: manifest=4 header=4 exported=4 missing=0 extra=0 ordinal-only=0 decorated=0 sdl=0 imports=11 non-ascii=0`、末行 `capi census: PASS`；`python tools/check_capi.py --selftest` 是 23 条判据的离线自检、不读构建树。第 6 个测试项随 `ctest --preset x64-release` 一起跑（`Test #6: mr_capi`，不开设备、不建窗口），也可直跑 `out\build\x64-release\abi\mr_capi_tests.exe`（退出码 0，末行 `all capi checks passed`）。这些都不进发布包：包体仍是「静态 CRT + 零 DLL + 134 份文件」。（**同日 S4 追加，2026-11-01**：清单里加了第 5 个名字 `mr_capture`，所以 `api-manifest.txt` 现在是 **5 行**、两配置普查都是 `capi census: manifest=5 header=5 exported=5 missing=0 extra=0 ordinal-only=0 decorated=0 sdl=0 imports=11 non-ascii=0` + `capi census: PASS`，链接器自己的 `abi/mr.exp` 字符串也恰是那 5 个名字；上面那句「4 行」与那条 `manifest=4` 判据行是 S2 那一轮的实况、按历史记录保留。命令行本身不变。）

示例宿主的源目录（清单 M7-00 S3，2026-11-01）：CLI 的源现在在 `sample/app/`（`main.cpp` + `mr.rc.in`），但**面向使用者的命令一字没改**——仍是 `cmake --build --preset x64-release` 产出 `out/build/x64-release/bin/mr.exe`、仍是 `bash out/m4-04-package.sh` 出同一个形状的包；改的只有 `CMakeLists.txt:321`/`:335` 两行与 6 份门禁各一行源路径。迁移的 exe 判据不是 sha256 相同（每次链接都会写入 TimeDateStamp 与 PDB Age，跨链接要求逐字节相同在 PE 上物理不可能），而是「同尺寸 + 差集只落在这些每链接字段」：Release 差 6 B、Debug 差 10 B，其余逐字节相同，`.rsrc` 资源、导入表、子系统、`--help` 输出与启动行 `mr 0.1.0 | SDL 3.4.14 (vcpkg)` 都相同。历史门禁的重跑实况在 S3 那轮是 1/6，同日由 M6-02 还掉这笔 M6-01 口径迁移债后达成 **6/6**（六份独立门禁逐份整跑、内嵌链整跑，汇总 `out/m6-02-gate-summary.txt`、日志 `out/m6-02-rerun/`；债的来历见清单「M7-00 S3 实施快照」偏差①，还债过程见清单「M6-02」节）；可跑的那份 `out/m6-01-verify.sh` 在迁移后从仓库根整跑过一遍，末行 `M6-01 verify: PASS`、退出码 0，其中第 3 段复核 84 份产物 0 变化、第 4 段 12 条历史像素臂逐条 `identical`（`out/m7-00-s3-m601-gate.log`），M6-02 收口时又整跑一遍仍是 PASS（4m25.306s）。

**可选物理构建参数（清单 M10-00，2026-11-02）**：`vcpkg.json` 的 `features.jolt`（`joltphysics` 5.6.0#1，MIT）现在有了消费者——CMake 开关 `MR_PHYSICS_JOLT`（默认 `OFF`，本项目第一个 `option(`）。两个变量**成对但不联动**，默认构建一字不改：`cmake --build --preset x64-release` 仍是 158 个 ninja 目标、`bin/` 仍是 0 份 DLL、CTest 仍是 **6/6**（探针不是第 7 个 CTest 项，它由门禁当一条臂跑，先例是 `mr_api_host --selftest`），包体七键与 `--help` 的 flag 表都不变。按 manifest 的正式开法是在同一条配置命令上给两个变量（`-DMR_PHYSICS_JOLT=ON -DVCPKG_MANIFEST_FEATURES=jolt`；`vcpkg.cmake` 只从这个 CMake 变量读 feature，同名环境变量不起作用）——**这条路径本轮未跑**，因为真启用会把许可普查从 14 端口推到 15、`LICENSES/` 从 30 份推到 31，那一笔登记在清单 M10-00 表 3 且未还。本轮的 ON 臂走的是不碰普查的隔离根：`vcpkg install --classic joltphysics:x64-windows-static` 装进 `out/vcpkg_installed_jolt`，配置时 `VCPKG_INSTALLED_DIR` 仍指项目自己的 `out/vcpkg_installed`、只用 `-DCMAKE_PREFIX_PATH` 把隔离根递进去（现场脚本 `out/m10-00-on.bat`；包名的坑是端口叫 `joltphysics`、CMake 包却叫 `Jolt`，`find_package(joltphysics)` 找不到东西）。ON 臂产物是 `out\build\x64-release-jolt\bin\mr_jolt_probe.exe`：静态地面 + 一个盒子、固定步长 1/60，三条断言实测 `free fall 60 steps y = 15.013252`（速度先行的闭式 15.013249、连续 `½gt²` 15.095000；`BodyCreationSettings::mLinearDamping` 默认 0.05 会少落 8.5 cm，把它归零这条判据才可断言）、`landing after 240 steps y = 0.480000`（Jolt 的接触求解把盒子留在表面内约 2 cm）、`determinism over 240 steps bit-identical`，末行 `jolt probe: PASS`。像素中立：同一条钉死的 `--driver direct3d12 --hidden --width 1280 --height 720 --no-bloom --no-fxaa --no-asset-registry --model assets/models/pbr_showcase.glb` 命令，参考 Release 的 `mr.exe` 与链了 Jolt 的 `mr.exe` 出图逐字节相同、且都等于 `out/m3-06-baseline/pbr.bmp`（`md5 359091f00954bd0ab1184af73d8c1f4b`，3,686,538 B）。红臂现场（`out/m10-00-red.bat`）：只给 `-DMR_PHYSICS_JOLT=ON` 而不给前缀时配置期 `CMake Error at CMakeLists.txt:464 (message)`，文案点名 `-DVCPKG_MANIFEST_FEATURES=jolt`。门禁 `bash out/m10-00-verify.sh` 十四段，末行 `M10-00 verify: PASS`、`.exit` 0、墙钟 `2m42s`（文档收口后在同一棵树上又跑两次，十四段数字逐条相同：中间那次 `2m37.743s` 归档为 `out/m10-00-verify-run2-docs.log`，最终那次 `2m35.563s` 就是 `out/m10-00-verify.log` 与 `out/m10-00-verify.exit` = 0；改前那次保留为 `out/m10-00-verify-run1-preclosure.log`）。**这一轮没有把物理接进渲染器**：探针不链 `mr_core`（只链 `Jolt::Jolt` 与 `mr_build_options`），所以「两者同一次静态链接共存」仍未测；ON 臂只有 Release；端口硬写 `CROSS_PLATFORM_DETERMINISTIC=OFF`，第三条断言只到「同二进制同配置同初值可复现」；step 系统仍等 M8 的 `MrSystem`。

**第二条可选物理构建参数（清单 M10-01，2026-11-02）**：决策 6 要的另一套后端也落地了——CMake 开关 `MR_PHYSICS_NARROW`（默认 `OFF`，本项目第二个 `option(`，`CMakeLists.txt:482`）守卫 `sample/physics/narrow_probe.cpp` → `mr_narrow_probe`：本仓库自己写的最小窄相（静态 AABB × 动态球 / 动态胶囊，胶囊轴固定世界 Y；速度先行半隐式欧拉、`h = 1/60`、`g = 9.81`、无阻尼；一次位置修正到零穿透、法向速度清零，无摩擦 / 无休眠 / 无皮肤深度）。它与 Jolt 档的用法差别就一句：**零第三方依赖**，所以 ON 臂不需要 `-DCMAKE_PREFIX_PATH`、不需要隔离安装根、不开任何 vcpkg feature，`vcpkg.json` 一字未动，默认安装根的 `joltphysics` 行在这条 ON 臂前后实测都是 0。两开关不联动也不互斥：`-DMR_PHYSICS_NARROW=ON -DMR_PHYSICS_JOLT=ON` 而不给前缀，配置期仍停在 `CMakeLists.txt:464` 那句点名 `-DVCPKG_MANIFEST_FEATURES=jolt` 的 `FATAL_ERROR`（红臂）。数值上两条臂共用积分约定所以落体可对表——60 步后都打印 `15.013252`；接触模型则刻意不同，自研档停在逐位精确的几何接触值（球 `0.500000`、胶囊 `1.000000`），Jolt 档停在 `0.480000` 的接触皮深。探针九条断言（自由落体 / 落地 + 60 步保持 / 面穿透一步修正 / 球心在盒内的退化逃逸 / 胶囊轴在盒内的退化逃逸 / 角接触法线 / 胶囊落地 / 胶囊对墙 / 240 步重建逐位复现）在 Release 与 Debug 两份独立构建里打印**逐字节相同**，这条是自研档能给的、Jolt 档没跑的证据。门禁 `bash out/m10-01-verify.sh` 十四段，末行 `M10-01 verify: PASS`、`.exit` 0、墙钟 `2m42.147s`（首跑 `out/m10-01-verify-run1.log` 红在静态段的行号判据、3m31.040s，留档；文档收口后在同一棵树上再跑第三次 `2m53.530s`，十四段与那次逐字节相同）；`out/m10-00-verify.sh` 的「恰好一个 `option(`」口径同批重钉成「两个、Jolt 在前」后在同一棵树上重跑 `2m36.431s`、末行仍 `M10-00 verify: PASS`。默认构建一字未改：两配置零警告、CTest 仍 `6/6` ×2（探针是门禁臂、不是第 7 个 CTest 项）、着色器仍 `106 = 53 + 53` 对 110 行快照 0 变化、`bin/` 仍 0 份 DLL、`abi/` 仍 6 项、许可普查仍 14 端口 / 30 份文本。**这一轮同样没有把物理接进渲染器**：探针不链 `mr_core`，没有宽相、没有迭代求解器、没有摩擦 / 休眠 / 关节 / 旋转惯量，胶囊只平行世界 Y；step 系统仍等 M8 的 `MrSystem`/`MrWorldView`，其语义地基仍卡清单开放项 10。

vcpkg baseline、三元组、着色器 CLI 与构建目录约定见[构建与工具链](build-and-toolchain.md) §2–§7。

## 验证证据

发布的判定不是「能跑起来」，而是下面这些门禁的末行：

| 门禁 | 覆盖 | 末行 |
| --- | --- | --- |
| `out/m0-close-verify.sh` | M0 收尾七项 | `M0 close verify: PASS` |
| `out/m1-08-verify.sh` | M1-08 注册表与历史像素链（M3-04 → M0 → M3-11 → M3-10） | `M1-08 verify: PASS` |
| `out/m3-10-regress.sh` | 规模基准预算与同会话回退 | 31 条判据全过 |
| `out/m4-01-verify.sh` | Vulkan 41 臂与两跑截图 | `M4-01 verify: PASS` |
| `out/m4-02-verify.sh` | Linux 支持五段：静态不变量、Windows 干净重建、大小写臂、Linux 臂（WSL2 + lavapipe）、内嵌 M1-08 链 | `M4-02 verify: PASS` |
| `out/m4-04-verify.sh` | PE 身份、打包两次、zip 确定性、干净环境、缺失输入、DXIL 普查 | `M4-04 verify: PASS` |
| `out/m4-05-verify.sh` | CI 入口点、普查器/检查器负臂、着色器字节、内嵌链 | `M4-05 verify: PASS` |
| `out/m4-06-verify.sh` | 许可文本逐字、依赖表、资产普查 | `M4-06 verify: PASS` |
| `out/m4-07-verify.sh` | 失败分类、日志 sink、崩溃块、注入与重启长稳 | `M4-07 verify: PASS` |
| `out/m4-09-verify.sh` | 默认 Vulkan 顺序、历史启动点钉 D3D12、默认基线 | `M4-09 verify: PASS` |
| `out/m4-08-verify.sh` | 本文件与文档一致性（链接/索引/CLI/发布物/包内类别）、三个负臂、内嵌链 | `M4-08 verify: PASS` |
| `out/m5-04-verify.sh` | 扩散透射与色散（源码树，后于本包）：静态不变量、两配置构建 + CTest 5/5、76 份产物、SPIR-V 40 行普查、12 条历史像素臂、两后端 showcase + 七对单球 A/B、三个文档/许可/CI 检查器 | `M5-04 verify: PASS` |
| `out/m5-05-verify.sh` | 量化网格导入（源码树，后于本包）：静态不变量、两配置构建 + CTest 5/5、76 份产物 0 变化、SPIR-V 40 行普查、12 条历史像素臂、量化 showcase 与浮点孪生两后端逐字节 + `--msaa 1` + 负向 CLI + `--help`、三个文档/许可/CI 检查器 | `M5-05 verify: PASS` |
| `out/m5-06-verify.sh` | 材质变体（源码树，后于本包）：静态不变量、两配置构建 + CTest 5/5、76 份产物 0 变化、SPIR-V 40 行普查、12 条历史像素臂、两后端变体 showcase 六臂 + `--msaa 1` + 负向 CLI + `--help`、三个文档/许可/CI 检查器 | `M5-06 verify: PASS` |
| `out/m6-01-verify.sh` | Forward+ 2D 分簇（源码树，后于本包）：静态不变量、两配置构建 + CTest 5/5、84 份产物（88 行快照 + 8 行 delta）、SPIR-V 44 行普查、12 条历史像素臂、FP showcase/孪生/透射/300/scale_block/探针/Debug 120 帧、1080p 4× 性能、三个文档/许可/CI 检查器 | `M6-01 verify: PASS` |
| `out/m6-04-verify.sh` | 材质采样器按需分层（源码树，后于本包）：静态不变量（阶梯 12/1/0 → 采样器 16/5/4、管线槽 32+16+32=80）、两配置干净构建 + CTest 6/6、88 份产物对 92 行快照零 changed（+ 4 行 delta）、SPIR-V 46 行普查 0 orphan、12 条历史像素臂逐字节、窄档等价臂两后端 13 对 / 18 份 BMP 逐字节、启动 A/B 同轮三轮中位（只记录不判预算）、三个文档/许可/CI 检查器 | `M6-04 verify: PASS` |
| `out/m6-03-verify.sh` | 屏幕空间环境光遮蔽（源码树，后于本包）十七段：静态不变量（管线槽 32+16+32+32+32=**144**、AO 在 SDL 片元 storage 槽 0/`t16` 与槽 4/`t20`、「no sampler spent」、53 变体 / 九份 AO 体 / 共享 include 七处守卫、四条 CLI、110 行快照 + 18 行 delta + 55 行 SPIR-V 表）、两配置干净构建零警告 + CTest 6/6 ×2、`mr_render_tests`（含 AO 槽代数）、106 份产物对 110 行快照（106 现役 + 4 行退役 `ibl_env`）、其中 pre-M6-03 的 88 行与 pre-M6-04 的 84 行逐字节不变、新增 18 行对上 `out/m6-03-shader-delta.txt`、SPIR-V 55 行普查 0 orphan、六条 Vulkan 臂对 `out/m4-09-pixel-baseline` + 六条 D3D12 臂对 `out/m3-06-baseline`、`--no-ssao` 退路臂、16 臂开关矩阵（两驱动 × MSAA 4/1 × legacy/Forward+ × 普通/透射）、AO 像素对照（`--ssao-intensity 0` 逐字节等于 AO 关闭、`1` 必不同）、`--debug-view ao` 与两条 CLI 交互（`--ssao-intensity 1.5`、`--ssao-radius 0.001` 各退出 1）、预渲染与 AO 跨度同轮 A/B（只记录不判预算）、Debug `--gpu-debug` 120 帧账本 `0 live`、带 `--ssao` 的 resize/最大化/最小化/恢复冒烟、四个文档/许可/CI/C ABI 检查器 | `M6-03 verify: PASS` |

着色器字节由 `out/m4-07-shader-md5.txt`（78 行历史快照）与包内 74 份产物逐名核对，0 变化；默认画面由 M4-09 的六份 Vulkan 基线两跑 6/6 逐字节相同背书。M4-04 的干净环境近似是「解压到仓库之外 + 清掉 `SDL_*`/`VK_*`/`MR_*`/`VCPKG_*` + 换工作目录」，并与构建树截图逐字节比对；**没有在只装 Windows 的干净机器上验证过**。〔2026-11-02 口径：源码树的累积字节快照现在是 `out/m6-03-shader-md5.txt`（**110 行** = 106 现役 + 4 行退役 `ibl_env`），它由 `out/m6-03-verify.sh` 第六段核对，并断言 pre-M6-03 的 88 行对 `out/m6-04-shader-md5.txt`、pre-M6-04 的 84 行对 `out/m6-01-shader-md5.txt` 逐字节不变、新增 18 行对上 `out/m6-03-shader-delta.txt`；上面那句 78 行对 74 份是包内冻结那一轮的实况，保留原样。〕

## 性能基线（引用，不重测）

参考硬件为开发机单机测量；数字是提交跨度或墙钟，**不构成跨机器预算**。

| 场景 | 口径 | 实测 | 日期 / 章节 |
| --- | --- | --- | --- |
| `benchmark_showcase.glb` | 1080p 4×，GPU 提交跨度中位数 | 0.45 ms（预算 4.0 ms），墙钟 2.72 ms / 368 FPS | 2026-10-25 / §10.1 |
| 后处理 | 1080p 4×，draws 12 → 24 | GPU 提交跨度中位数 0.67–1.74 ms | 2026-10-26 / §10.9 |
| 多级 LOD | 1080p 4×，三臂 | 1.29–1.52 ms 互相覆盖 | 2026-10-26 / §10.10 |
| `scale_block.glb` 主档 | 1080p 4×，8 位姿 | GPU 中位数 3.10–3.30 ms、最差位姿 7.27–7.80 ms、墙钟 5.90–6.04 ms（166–169 FPS）、常驻 524.31 MiB、首次就绪 141–154 ms | 2026-10-27 / §10.11 |
| `scale_block_small.glb` 低配档 | 720p 2× | 中位 1.49–1.73 ms，218–241 FPS | 2026-10-27 / §10.11 |
| 长稳 | 720p 4× 隐藏 `--novsync` | M3-10 165,000 帧 / 634.10 s；M4-07 请求 660 s 实跑 809 s / 224,136 帧 | 2026-10-27 / §10.11、§10.16 |
| Vulkan 跨后端 | 41 臂容差 | 最坏逐通道 196（集中在几何边缘），不承诺逐字节相同 | 2026-10-28 / §10.14 |
| M6-03 SSAO 两段跨度 | 1280×720、默认驱动、`--no-bloom --no-fxaa --pass-timings`、同轮三跑中位；数值是 **CPU 编码跨度**（SDL_gpu 没有 timestamp query） | `pbr_showcase` prepass 0.318 ms + ao 0.169 ms（off 0.000/0.000，scene 0.666 → 0.675）；`scale_block` prepass 0.518 + ao 0.131（scene 0.966 → 0.909）；管线数 6 → 12 是确定值。**只记录、不判预算**，M3-10 的 ≤4.0 ms 预算不变。文档收口后的复跑（`out/m6-03-verify/timing/span.tsv`）是 `pbr` 0.274 + 0.156、`scale_block` 0.563 + 0.138，三条结构判据同样全过——毫秒跨轮就这么漂，正是「只记录」的理由 | 2026-11-02 / §5.46 |

完整表格、预算表与逐臂数字见架构 §10；重测方法见[构建与工具链](build-and-toolchain.md) §7 的脚本清单。

## 资产规范

- 入口格式：glTF 2.0，`.glb` 优先，`.gltf` + 外部 buffer 同样支持；图片走 PNG/JPEG，KTX2 见下。
- 放置：包内 `assets/` 与可执行文件同级；默认模型 `assets/models/pbr_showcase.glb`。第三方场景放 `assets/models/external/`（仓库内为放置目录，不参与基线）。
- 坐标与颜色：右手系、+Y 向上、深度 `[0,1]`、线性 HDR 中间缓冲；采样与绕序约定见架构 §8、§9。
- 导入规范（accessor、sparse、interleaved、normalized、索引、缺法线生成、负缩放）见架构 §6.2；目录与资产根约定见[构建与工具链](build-and-toolchain.md) §6。

支持的 glTF 扩展（其余 `KHR_materials_*` 按「used 警告、required 失败」处理）：

| 扩展 | 用途 | 权威章节 |
| --- | --- | --- |
| `KHR_lights_punctual` | 点光/聚光，第一个 directional 接管关键光，最多 8 个 punctual | 架构 §5.12 |
| `KHR_texture_transform` | 十四类贴图槽各自 UV offset/rotation/scale（M2-08 为五槽，M5-01 起含 specular/specularColor，M5-02 起含四个材质层的新槽，M5-03 起 transmission/thickness 的 UV 变换放进独立 `TransmissionPS`） | 架构 §5.13、§5.36、§5.37、§5.38 |
| `KHR_materials_emissive_strength` | 导入时乘进 emissiveFactor | 架构 §5.13 |
| `KHR_materials_unlit` | 不参与光照，直接输出 baseColor；alphaMask 与 OIT 仍生效 | 架构 §5.36 |
| `KHR_materials_ior` | 电介质 F0 由 `((ior−1)/(ior+1))²` 派生，金属不变 | 架构 §5.36 |
| `KHR_materials_specular` | 缩放并着色电介质 F0、把 F90 设为 factor；两张贴图按 UV 变换采样 | 架构 §5.36 |
| `KHR_materials_clearcoat` | 独立清漆层（强度/粗糙度/法线），基底按视角 Fresnel 衰减 | 架构 §5.37 |
| `KHR_materials_sheen` | Charlie 掠射瓣，颜色贴图 + 粗糙度因子（粗糙度贴图按因子回退） | 架构 §5.37 |
| `KHR_materials_anisotropy` | 直接光各向异性 GGX，方向/强度贴图 + rotation | 架构 §5.37 |
| `KHR_materials_iridescence` | Airy 薄膜 Fresnel 替换基底 Fresnel，厚度图 + IOR/厚度范围 | 架构 §5.37 |
| `KHR_materials_transmission` | 透射因子与透射贴图；非 unlit、非 BLEND 时进入独立透射通道，屏幕空间折射背景 | 架构 §5.38 |
| `KHR_materials_volume` | 厚度（薄壁近似）与体积衰减；没有 transmission 时整段忽略并警告 | 架构 §5.38 |
| `KHR_texture_basisu` | KTX2/BasisU → BC7；`--no-ktx2` 转 RGBA8 | 架构 §5.20 |
| `KHR_draco_mesh_compression` | worker 内解码并注入 accessor；`--no-draco` 拒绝 | 架构 §5.21 |
| `KHR_mesh_quantization` | 量化 POSITION/NORMAL/TANGENT/TEXCOORD_0 与量化 morph 增量（纯导入，8/16 位整型）；used-only 接受并 warning，未声明的量化基属性失败；Draco 组合不支持 | 架构 §5.40 |
| `KHR_materials_variants` | 加载期按 `--variant NAME\|N` 把图元材质换成所选变体；根 variants 表与逐图元 mappings 全量校验，未映射图元保持核心材质，无运行期切换 | 架构 §5.41 |
| `MSFT_lod` | node 级 LOD 链，最高 4 级；`--no-lod` 全画 LOD0 | 架构 §6.2 与 M3-09 节 |

关键上限（超出即告警/丢弃或整链作废）：每顶点 4 个蒙皮影响、每图元 16 个 morph 目标与全场景 32 MiB 增量、每 skin 1024 关节、LOD 4 级、非 key punctual 灯未启用 Forward+ 时 8 个、启用时分簇池 256（逐 tile 最多 64 个索引）+ 全局 8；透射片元 16 个采样器已在 M5-04 用满（新材质贴图必须先改通道设计）。完整清单见 README「已知限制」。〔2026-11-02 M6-03 补：SSAO 的 `--ssao-intensity` 限 0–1、`--ssao-radius` 限 0.01–10，越界是**退出码 1 的硬失败**（门禁的两条负向臂各钉一条）；半球抽样 16 个、去噪盒 4×4 都写死在 `ssao.slang`/`ao_blur.slang` 里，不是可调参数，也不占任何采样器。〕

**2026-11-02 口径注（M6-04）**：SDL_gpu 的每片元 16 个采样器**一分未动**，代码里的两个 16（`kSceneFragmentSamplersFull` 与 `kTransmissionFragmentSamplers`）和 `MaterialBinding::slots` 的 16（`kMaterialTextureSlots + kEnvironmentSamplers`）都保持原值；变的是一次绘制**必须声明**多少个——scene/OIT 的全档仍是 16 个，M6-04 的窄档（`--material-tier`，默认关闭）把无贴图材质降到 4 个、只有 baseColor 贴图的降到 5 个（`kSceneFragmentSamplers{16,5,4}`）。透射通道自己那 16 个仍是满的、不分层（`transmission.frag` 自带 16 个采样器 + 4 个 UBO），Forward+ 家族也不分层。故「必须先改通道设计」这句对**全档与透射通道**依旧成立；窄档腾出的采样器是同一份 `scene_shade.slang` 按前缀截断声明、把阴影图与三张 IBL 视图紧贴前缀重排换来的，不是上限被抬高。

**2026-11-02 口径注（M6-03）**：SSAO **没有动用这 16 个采样器中的任何一个**——可见性张量交给片元的方式是一张只读 storage buffer，legacy 家族落在 SDL 片元 storage 槽 0（D3D12 的 `t16, space2`），Forward+ 家族落在槽 4（`t20, space2`，因为 `clusterLights`/`Counts`/`Indices`/`Params` 已占 `t16..t19`）。判据行是门禁打印的 `AO storage declarations: 3 legacy at bind 16, 3 Forward+ at bind 20, 6 in all` 与静态段的 `storage: AO at SDL fragment slot 0 (t16) legacy, slot 4 (t20) Forward+; no sampler spent`；因此 AO 开启后 scene/OIT/透射三族仍是 16/16，上面那句「必须先改通道设计」对 AO 而言**根本没有触发**——它走的不是采样器通道。两条 compute（`ssao`、`ao_blur`）各自也不声明片元采样器，`ao_blur` 甚至把自己的输出缓冲当 `StructuredBuffer<float>` 读回。变的是管线槽：80 → **144**（AO 块只复制 32 个核心槽，`renderer.h` 的 `kScenePipelineAoBase`/`kScenePipelineAoForwardPlusBase`），以及 AO 与 M6-04 窄档互斥——AO 片元体只存在于全 12 图档，所以 `--ssao` 会把不透明批次钉回 Full 档（机制见[架构](architecture.md) §5.46、偏离见 §12 第 55 条）。

## 已知限制（发布相关）

- DXIL 运行期签名不可得（0/37 带 `SIGN` part）：D3D12 可能需要开发者模式；默认 Vulkan 不受影响。
- 没有安装器、Authenticode 签名与 SmartScreen 声誉；首次运行可能被拦截。`mr.exe` 是 console 子系统，双击会先出现控制台窗口。
- **干净机器未验证**：只有「静态 CRT + 零 DLL + 系统 DLL 导入白名单 + 仓库外解压 + 清环境变量」的近似证据。
- macOS 未支持、没有可用的 Metal 后端（M4-03 设计已冻结、Windows 半边已实现，真机验证待 Apple 硬件）。Linux x64 自 M4-02 起可编译、无头运行并经 CI 构建，但没有发布包，也不与 Windows 比像素：Linux 只冻结自己的 1280×720 基线（`out/m4-02-linux-baseline.txt`，lavapipe）。
- `--hidden` 下 Vulkan 取不到交换链图像，只数已呈现帧的机器会停摆（截图仍走离屏目标）；`--mip-probe` 有 3/6 合成用例在 Vulkan 侧自跳过。
- 没有 `--version`：版本只在启动行与 PE 资源里。
- `mr` 自有代码的许可证尚未选择，仓库没有根 `LICENSE`；第三方文本见包内 `LICENSES/` 与 `third-party-licenses.md`。
- CI 的三个 job（Windows、M4-02 起的 Linux `ubuntu-24.04` 与 M4-03 起的 macOS `macos-14`）都还没有在托管 runner 上首次运行过；Linux 一侧只有本机 WSL2 证据，macOS 连本机证据都还没有。
- 渲染能力边界（无 TAA/CSM/间接绘制/材质级 LOD 等）与各子系统限制的全文见 README「已知限制」。
- 材质变体（`KHR_materials_variants`）只在加载期由 `--variant NAME|N` 选一份：无运行期切换、无 UI 与逐图元覆盖；名称精确匹配且大小写敏感，重复名字取第一个，同一图元被两条映射覆盖同一变体属硬失败；映射只换材质索引、不换几何或 LOD 链。
- Forward+（M6-01）只扩 punctual 数量：灯仍无阴影/cookie/IES，2D tile 是保守包含（近平面大灯可能覆盖整屏，溢出 tile 回退遍历全部 256 灯，只损性能），3D 分簇/深度切片、每 tile 压缩与按实例灯掩码不在范围内；未启用时保持全局 8 灯路径。
- SSAO（M6-03）**默认关闭、只在源码树、不在 0.1.0 包内**：它是单层屏幕空间可见性，没有 SSGI/多次弹射/粗糙度感知、没有半分辨率 AO、没有逐实例掩码、没有运行期热切换（家族变体在启动期一次判定），半径与强度只有数值参数、没有场景预设。**透射面与 OIT 混合面不进预渲染**（预渲染只画相机可见的不透明与 masked-alpha 批次），所以它们既不给别处提供遮蔽、自身也不被这类面遮挡——登记为近似。AO 片元体只存在于全 12 图档，因此 `--ssao` 与 `--material-tier` 互斥、开启 AO 会把不透明批次钉回 Full 档。预渲染只交付片元半边、复用四份现役场景顶点着色器，代价是 D3D12 侧要用一个不可能命中的守卫把用不到的切线插值保持存活。G-buffer 是 RGBA16F，旁边那张 D32 只写不采样（SDL_gpu 不提供可采样的深度格式）。

## 未做 / 下一步

- M4-03 macOS/Metal 的真机半边（metallib 产物、Mac 基线、`GPU driver: metal` 验证）：设计已冻结、Windows 半边已于 2026-10-31 实现（`M4-03 windows half: PASS`），剩余动作全部在 Apple 硬件上执行。M4-02 Linux 已于 2026-10-29 完成，剩余动作只是托管 runner 首跑。
- clearcoat/sheen/anisotropy/iridescence 已于 M5-02 实现，但 scene/OIT 的 16 个片元采样器已是 SDL_gpu 上限（clearcoatRoughness/sheenRoughness/iridescence 三张贴图按因子回退并 warning，各向异性只作用于直接光）——**2026-11-02 M6-04 注**：这「用满」现在只对**全档**成立，`--material-tier`（默认关闭）为无贴图与仅 baseColor 的材质另编两条窄档片元入口，把该次绘制的片元采样器降到 4 / 5 个；上限本身与三张未绑定贴图（`clearcoatRoughness`/`sheenRoughness`/`iridescence`，语料里 0 处引用）都没因此解锁——分层键是**贴图前缀长度**而不是任意掩码，而那三张贴图在 `MaterialBinding::slots` 的十六槽表里根本没有槽位（scene/OIT 用 0..11，透射通道用 12..15），要让它们可绑定必须先给表加槽；加槽就是改通道设计，分层键不替换这一步（机制见[架构](architecture.md) §5.45、偏离见 §12 第 54 条）。transmission/volume 已于 M5-03 实现为独立的单层屏幕空间折射通道（透射面之间不互相折射、被先画透射面遮挡的 OIT 混合面不再参与合成、没有背面厚度/焦散/多次散射，四层扩展不在透射面叠加）；`KHR_materials_diffuse_transmission` 与 `KHR_materials_dispersion` 已于 M5-04 实现，扩散透射只是自身 UV 上的屏幕空间背景混合（不折射、不乘 occlusion/体积衰减、被有效 transmission 覆盖时后者优先），色散是三通道 IOR 各折射一次而非光谱采样，且透射片元的 16 个采样器已用满——再加任何材质贴图都必须先改通道设计。`KHR_mesh_quantization` 已于 M5-05 支持（纯导入项：量化 POSITION/NORMAL/TANGENT/TEXCOORD_0 与量化 morph 增量，解量化由资产用节点变换/`inverseBindMatrices`/`KHR_texture_transform` 表达，AABB 由解码后的 POSITION 计算），但 Draco 与量化 accessor 不组合、UV1 与 `EXT_meshopt_compression` 仍不支持、量化误差不补偿。`KHR_materials_variants` 已于 M5-06 支持（加载期按 `--variant NAME|N` 把图元材质换成所选变体，根 variants 表与逐图元 mappings 全量校验，未映射图元保持核心材质），但只在加载时选一份、无运行期切换/UI，映射不换几何或 LOD 链，同图元被两条映射覆盖同一变体属硬失败。但 M5-01～M5-06 与 M6-01 都在 0.1.0 冻结包之外，包内仍是 M4-04 的旧字节（未来按新资产表出包是 155 份 / 38 份资产 / 84 份着色器产物——这一行是 M6-01 那一轮的实况；M6-04 又加了 4 份产物，现口径是 159 份 / 38 份资产 / **88** 份着色器产物，见上文「发布物」的 2026-11-02 口径注）。（**2026-11-02 M6-03 更正并刷新**：这一串的两个基数都要改。资产项实测是 **35** 份而不是 38 份（`cmake --install` 只取 `assets/` 并排除 `.gitkeep`，`CMakeLists.txt:462-463`），所以 M6-01 那轮应是 152 份、M6-04 那轮是 156 份；M6-03 再加 18 份产物、不动任何资产，现口径是 **174 份 / 35 份资产 / 106 份着色器产物**。原文按历史记录保留，更正见上文「发布物」的 M6-03 口径注。）
- Forward+（M6-01）的管线预热未实现：FP 家族只有在灯解码后才知道是否激活，异步引导发生在此之前，首次遭遇要同步编译并缓存管线。实测 `scale_block --forward-plus` 冷缓存首交换 `pipelines and bindings` 1,058.09 ms（D3D12）/1,781.93 ms（Vulkan），同期 legacy 23.45/18.78 ms；驱动缓存命中后中位 21.67/12.51 ms，进程墙钟无 FP 惩罚（`out/m6-01-prewarm-eval/`）。根因是 SDL_gpu 3.4.14 只有同步管线创建、无异步编译或管线缓存 API；无条件预建会替 ≤8 灯的默认场景多建 16 条管线，因此登记为启动期一次性成本。未来方向是在异步装载窗口内判定激活并重叠创建，或压缩 FP 家族变体数。
- SSAO（M6-03）的后续项未做：AO 只在启动期的 `--ssao` 判定里存在，没有运行期开关或热切换、没有半分辨率 AO、去噪只有固定抽头顺序的一趟 4×4 盒式（`ao_blur`），没有 SSGI/多次弹射/粗糙度感知，`--ssao-radius` 没有场景预设；透射面与 OIT 混合面不在预渲染里，因此也不参与相互遮蔽。AO 与 M6-04 的窄档互斥是 `scene_shade.slang` 里那条 `MR_SCREEN_AO requires the twelve-map tier` 的 `#error` 挡住的组合——要把 AO 带进窄档，得让 AO 取值在按前缀截断的声明下也成立，而不是删掉这条 `#error`。G-buffer 旁边那张 D32 只写不采样、RGBA16F 每帧两张 `(4 + w·h)` 浮点缓冲合计 `17.58 MiB/frame`，这一成本只记录、没有做内存档切换。冻结表 0 的 P0-c（预渲染 viewZ 与直采 D32 的数值对照）**未跑**，理由是它只为一条已被否决的退路留证据，登记见 `out/m6-03-p0/p0-summary.txt` 与清单「M6-03 P0 + a/b/c 实施快照」。重新打包（M4-04 那一条链）不在本轮范围，包体七键一字未动。
- libmr C ABI（清单 M7-00）：**设计已冻结，S1 门面与 spike 宿主、S2 符号普查与第 6 个 C CTest、S3 `src/app` → `sample/app` 迁移、S4 的 ABI 追加面与 `out/m7-00-verify.sh` 七段门禁已于同日全部落地**（2026-11-01 九项参数由作者拍板）。冻结的是契约形状——纯 C11 单头 + 不透明句柄、size-first POD、`MrResult` + `mr_get_last_error`、静态库与动态库双形态、窗口与事件归宿主、公开头落 `include/mr/`、`void*` interop 单独头、扩展点只有 `MrSystem`/`MrWorldView`、物理（Jolt 与自研 AABB-球-胶囊）是默认关闭的可选构建参数、不内置脚本 VM。**已实现的部分是 spike 的五个函数**（S1 的四个加 S4 追加的 `mr_capture`）：`include/mr/mr.h`（`mr_create`/`mr_begin_frame`/`mr_destroy`/`mr_get_last_error` + `MrDesc` + `MR_ABI_VERSION`，版本号由配置期从 `project(mr VERSION 0.1.0)` 派生）、门面 `src/api/capi.cpp`、C11 宿主 `sample/api/host.c` 与构建树里的 `abi/mr.dll`；两配置零警告、CTest 仍 5/5（**S1 时的实况**）、census 仍 84 产物 0 变化，可见窗口 D3D12/Vulkan 都 `GPU resource ledger: 0 live`。**S2 加的是核对这一半**：`CMakeLists.txt` 配置期派生 `api-manifest.txt`（4 行），`tools/check_capi.py`（601 行，纯标准库、自解 PE，不依赖 `dumpbin`）核「清单 ↔ 公开头声明 ↔ 真模块导出表」与 `mr_*` 前缀、C++ 修饰名泄漏、SDL 跨界、公开头纯 ASCII，两配置实测 `manifest=4 header=4 exported=4 missing=0 extra=0 ordinal-only=0 decorated=0 sdl=0 imports=11 non-ascii=0` PASS、`--selftest` 23 条判据 PASS；第 6 个 CTest 项 `mr_capi`（`tests/test_capi.c`，169 行，C11，只 include 公开头、只链导入库、不开设备）让两配置 CTest 变成 **6/6**，`add_test(` 由 5 抬到 6。**仍未实现**：`mr_interop.h`、`MrVec3`/`MrQuat`/`MrMat4`、`mr_create_attached` 与帧/事件通知、`MrSystem` 扩展缝、资产与材质反射表、`src/app` → `sample/app` 迁移（S3）、ctypes FFI 臂与像素等价臂（S4）。（**同日 S3 落地追加**：本行里的 S3 那一项已兑现——CLI 的 `src/app/`（`main.cpp` 85,298 B、sha256 `9e69023e…`；`mr.rc.in` 1,226 B、sha256 `ac4bf19c…`）逐字节迁成 `sample/app/` 并删除旧目录，`CMakeLists.txt` 只改两行（`:321` 的 `add_executable(mr sample/app/main.cpp)`、`:335` 的 `configure_file`），6 份直读旧路径的门禁各改一行（`out/m4-03-verify.sh:58`、`m5-03-verify.sh:81`、`m5-04-verify.sh:81`、`m5-05-verify.sh:68`、`m5-06-verify.sh:73`、`m6-01-verify.sh:69`）。exe 名、PE 资源、console 子系统、启动行 `mr 0.1.0 | SDL 3.4.14 (vcpkg)` 与 84 份着色器产物都不变：两配置 `--clean-first` 干净构建 exit 0、`warning lines=0`、CTest `6/6`、普查 `42 .dxil / 42 .spv` 对 88 行快照 0 变化、`bin/` 仍零 DLL、`abi/` 六条目不变；迁移前后 exe 的字节差只有每次链接的 TimeDateStamp 与 PDB Age（Release 6 B、Debug 10 B），其余逐字节相同。本行其余各项仍未实现，S4 的 ctypes 臂与像素等价臂仍未开工。）**偏差照实登记**：冻结判据「6 份门禁全部重跑」实况是 **1/6**——除 `out/m6-01-verify.sh` 之外的 5 份自 M6-01（变体 38→42、SPIR-V 期望表 40→44）起就结构性跑不动，那是 M6-01 风险④ 登记的口径迁移债、不在 S3 范围内回改；本轮改用每份门禁自己的第一段静态断言逐字回放来证明路径改动正确；收口补跑把可跑的那份 `out/m6-01-verify.sh` 从仓库根整跑一遍，六段全绿、末行 `M6-01 verify: PASS`、退出码 0，第 3 段是 84 份产物 0 变化的现役口径证明、第 4 段 12 条历史像素臂逐条 `identical`（`out/m7-00-s3-m601-gate.log`），内嵌链仍未整跑（详见清单「M7-00 S3 实施快照」）。（**同日 S4 与 M6-02 落地追加，2026-11-01**：上面「S4 的 ctypes 臂与像素等价臂仍未开工」与「重跑实况 1/6」都是 S3 那一轮的实况、保留原样，两项同日兑现。**S4 的 ABI 追加面**是 add-only，行使「只加尾部字段、只加函数」：`MrDesc` 尾部新增 `const char* shader_dir`（NULL 或空串维持「可执行文件目录 + shaders」的既有解析合同），`MR_DESC_V0_SIZE` 52、v0 形状 `sizeof` 56、`MR_DESC_LATEST_SIZE` 64、`shader_dir` 落在偏移 56；`mr_create` 的入参判据从 `sizeof(MrDesc)` 换成 v0 跨度，并在读尾部字段前单独守卫，公开头因此有第 5 个导出 `mr_capture(renderer, path)`——一次 `captureScreenshot` 转发，门面不加等待、不做策略。`sample/api/host.c` 新增 `--shader-dir` 与 `--capture`；新 `tools/abi_ctypes.py` 只用标准库自己镜像布局并传 `size = ctypes.sizeof(...)`，v0 臂证明 size-first 真的在守（51 字节被那句既有文案拒绝、56 字节的 v0 对象通过判据且 `0xDD` 毒尾从未被读），全字段臂 40 帧出图且 `GPU resource ledger: 0 live`。像素等价三臂——CLI 参考（显式 `--exposure 1.00` 对齐渲染器默认）、`sample/api` C 宿主、ctypes 宿主——的 1280×720 BMP 逐字节相同（`md5 1c64137abbcf4ceec2f123a71891f475`，每份 3,686,538 B），反向对照 `--exposure 1.10` 如期不同，三臂都在可见窗口。新门禁 `bash out/m7-00-verify.sh` 七段末行 `M7-00 verify: PASS`、退出码 0（`out/m7-00-verify.log`）。**M6-02 历史门禁口径迁移**把 1/6 变成 **6/6**：表 1 的 7 份门禁重钉到 `out/m6-01-shader-md5.txt`（实测 55 条语义行 + 19 个「M6-02 supersession:」注释块，逐条对账见 `out/m6-02-docs/repin-scope.txt`；逐字节判据、`md5sum -c` 与像素臂 `cmp` 全部保留，历史快照与归档日志一字节未动），`m5-03` 4m04.640s / `m5-04` 3m10.181s / `m5-05` 2m41.951s / `m5-06` 3m24.824s / `m4-03` 13m04.777s / `m1-08` 10m04.173s 逐份整跑 PASS 且 `.exit` = 0，内嵌链 `m3-04-stability` → `m0-close` → `m3-11` → `m3-10` 通过、六条冻结 720p 基线逐条 `identical`；过程中另纠正三处门禁侧口径缺陷（`out/m0-close-verify.sh` 的 DXIL 分母 38→42、`out/m4-09-pin-check.py` 的豁免元组补 `m6-`/`m7-`、`out/m1-08-verify.sh` 的 scale 臂 `--frames 1000`→`1600` 消除冷缓存丢行竞态），逐条见清单「M6-02」节、`out/m6-02-gate-summary.txt` 与 `out/m6-02-rerun/`。）当前 0.1.0 发布包**不含任何导出 C 符号**，`mr.exe` 的 CLI 仍是唯一入口且不改写为 C API 宿主；spike 期的 `mr.dll` 只留在构建树，包体仍是「静态 CRT + 零 DLL + 134 份文件」。路线：M7 场景组合 → M8 ABI v0 全表面 → M9 固定步长确定性 → M10 物理 → M12+ 内容管线。见[实施清单](implementation-checklist.md)的 M7-00 节与「S1 实施快照」「S2 实施快照」「M7-00 S3 实施快照」、架构 §5.43 与 §12 第 52 条。
- 物理（M10-00，2026-11-02 落地开关）：`MR_PHYSICS_JOLT` + `vcpkg.json` 的 `features.jolt` 这条「默认关闭的可选构建参数」第一次有了可证伪的消费者（ON 臂产出 `mr_jolt_probe` 并跑通三条 CPU 断言，红臂产出配置期 `FATAL_ERROR`），但**物理仍不在渲染器里**：探针不链 `mr_core`，所以「Jolt 与渲染器同一次静态链接共存」这件事仍未测；step 系统要等 M8 的 `MrSystem`/`MrWorldView`，而 M8 的语义地基仍卡在清单开放项 10 的形态三选一；自研窄相只留下预留名 `MR_PHYSICS_NARROW`（**同日的 M10-01 已把它建成第二条开关**，见下一条；这句保留 M10-00 收口当时的实况）；真启用 feature 所欠的许可与包体那一笔（14→15 端口、`LICENSES/` 30→31 份、`tools/check_docs.py` 里 FROZEN 的包体计数与 `out/m4-04-verify.sh` 判据同批复核）一字未还；端口硬写的 `CROSS_PLATFORM_DETERMINISTIC=OFF` 也未 patch，所以 M9 的跨平台逐位确定还没有着落。机制见[架构](architecture.md) §5.47，冻结与实测见[实施清单](implementation-checklist.md)「M10-00 物理构建开关」及其实施快照。
- 物理（M10-01，2026-11-02 落地第二条开关）：`MR_PHYSICS_NARROW` + 本仓库自写的 `sample/physics/narrow_probe.cpp`（AABB / 球 / 胶囊，胶囊轴固定世界 Y，九条 CPU 断言，Debug 与 Release 两份二进制 stdout 逐字节相同）把决策 6 那两半都补齐了，但**它仍然不是可用的物理引擎**：没有宽相、没有迭代约束求解、没有摩擦 / 休眠 / 关节 / 堆叠 / 旋转惯量，胶囊只平行世界 Y（任意朝向要 segment–AABB 最近点对，本轮不写也不假装写了）；探针不链 `mr_core`，所以「后端与渲染器同进程共存」这件事在两条臂上都没测过；「两套后端如何共用一条 `step` 系统」这一半本轮**没资格回答**，因为注册点是 M8 的 `MrSystem`/`MrWorldView`、其语义地基仍卡清单开放项 10（**该开放项已于 2026-11-03 拍板 A**，这句是 M10-01 那一轮的实况、保留原样；拍板没有把 `MrSystem` 注册点提前，它仍是 M8 表面）。跨配置逐位这条是自研档独有的（Jolt 档的 ON 臂只冻 Release），但它同样不是跨平台承诺——端口的 `CROSS_PLATFORM_DETERMINISTIC=OFF` 依旧未 patch，M9 拍板前不升级。零依赖是这一档的账本形状：`vcpkg.json`、`LICENSES/`、`docs/third-party-licenses.md`、FROZEN 包表与 CI 缓存键一条没碰，而 Jolt 那笔 14→15 端口 / 30→31 份文本仍按 M10-00 登记**未偿还**（被绕开而不是被还掉）。托管 CI 的三个 job 都不带这两个开关，两条 ON 臂永远是本机证据。机制见[架构](architecture.md) §5.48，冻结与实测见[实施清单](implementation-checklist.md)「M10-01 自研最小窄相开关」表 0-3 及其实施快照。
- 场景组合（清单 M7-01，2026-11-03 **只交付评估稿、未拍板**）（**同日最后一轮已拍板 A，见下一条**；这条标签写的是评估稿那一轮的实况、原样保留）：三形态 A（多源合并进单个 `mr::asset::Scene`）/ B（Entity/SceneGraph 层持多份 `Scene`）/ C（CPU 侧多源 + 提交前扁平化）的代价已摊成可核的表——19 处「只支持单源」的现场钉点（逐条 `file:line`，实测日期 2026-11-03）、三形态各自的改动面、九条不变量的「保住 / 需扩大 / 打破」矩阵、七个现役门禁分母、五个 P0 探针与八个必须由作者回答的问题；**评估稿那一轮没有构建、没有跑渲染器、没有跑门禁，五个探针一条未跑**，所以表内结论起初都是读码论证。（**同日作者指令「继续」之后补跑了两条**，选择标准是「不碰产品源码、不碰 GPU 绑定路径」：P0-c 与 P0-b 跑完并归档 `out/m7-01-eval/`，P0-a / P0-d / P0-e 仍未跑——它们分别要新增 `sample/` 目标并改 `CMakeLists.txt`、动主 pass 的绑定、或结论属于 M7-03。仍未构建产品树、仍未跑任何 `*-verify.sh`，106 份着色器产物、`add_test(` 计数 6、符号与许可普查、FROZEN 包表 134 文件一条未牵动。）补跑带来的三条新读数：其一，**出路 ①「保留各源 CPU 几何」已定价**——现役 Release `mr.exe` 对 `assets/models/` 全部 31 份 `.glb` 各跑一臂（`--driver direct3d12 --hidden --frames 2`）实测 CPU 几何共 **45.22 MiB**（顶点+索引 44.97 + 形变增量 0.25），八源演示集 **3.83 MiB**，最贵单源 `load_stress.glb` **23.31 MiB**，中位 **0.47 MiB**；算术 `verts×96 + idx×4 + deltas×16` 被二进制自己的 `Geometry uploaded:` 行在 4 份 `--no-async-load` 臂上 **8/8 逐项复核**（`renderer.cpp:76` 的 `static_assert(sizeof(asset::Vertex) == 96)`）。同时那批 `CPU copies released` 读数合计 118.10 MiB、其中 ≈72.88 MiB 是 CPU 图像字节，所以这行日志不能直接当几何价。结论是 ① **不因内存被淘汰**，表 7 第 8 问的真问题变成「按什么资产画像保留、这笔 CPU 账要不要进 `registry.h:78` 那个只算设备字节的预算」。其二，**「每次装载尾」精确化为一个调用点**：`releaseSceneCpuCopies`（`src/render/renderer.cpp:6150-6171`）全树只有 `:6043` 一处调用（异步 `installSceneTail`），同步引导链 `:900-911` 从不经过它（四份同步臂日志里 `Scene swap:` 与 `CPU copies released:` 两行 `grep -cE` 都是 0），所以「C 缺输入」应读作「运行期换场景之后缺输入」——三条出路的形状一条没变。其三，**合批键冲突从论证升级为实测**：一个只 include `instance_batch.h`、不链产品库、不碰 GPU 的 header-only CPU 探针八条断言全 PASS（末行 `instance batch probe: PASS (failures 0)`）——同键 `(0,36,1)` 的两段不同几何合成 **1 批 × 2 实例**且幸存索引区间是第一份的（第二份的变换画第一份的三角形，不报错），重编号即恢复；顺带测出两句此前没写的：**`InstanceKey` 里没有「源」这一维**，`mergeSameKey=true` 会**重排绘制顺序**（`payloads=1,3,2`，这就是 BLEND 与透射必须走 `false` 那一臂的原因）。相对此前记录的读数有两条不变：「C 比 A 便宜」不成立（A 与 C 的 GPU 面都是 0 改动，那张重编号映射表两者都得写，差别只在什么时候付、付几次）；C 的「提交前」这个时机缺可读的输入。`M7-02`…`M7-07` 的范围、「拍板前 `mr_world_*` 与 `mr_entity_set_transform` 不进 ABI」那半句、以及「单模型臂逐字节不变」这条硬约束一字未动，**形态仍未拍板**。机制见[架构](architecture.md) §5.49 与 §12 第 58 条，评估稿全文与两张取证表（表 8 / 表 9）见[实施清单](implementation-checklist.md)末「M7-01 场景形态三选一评估」。
- 场景形态拍板（清单开放项 10，2026-11-03 同日最后一轮，作者答复表 7 的第 1、2 两问）：**形态选 A**——多源在装载窗口合并进单个 `mr::asset::Scene`，重编号一次；**去重口径 = 只合并材质与纹理、几何不去重**。上面那条 M7-01 里每一句「未拍板」和开放项 10 原文那句「C 是推荐项」都是评估稿与取证两轮的实况、原样保留；C 的推荐地位被同日两条实测撤掉——A 与 C 的 GPU 改动面都是 0，而 C 的「提交前」依赖一笔在运行期 swap 之后不存在的数据，出路 ① 定价（31 源 45.22 MiB、八源 3.83 MiB）之后连「贵」也不成立。**拍板没有换来一行代码**：产品树与全部历史快照一字未动，`M7-02`…`M7-07` 的范围未改，`mr_world_*` 与 `mr_entity_set_transform` 仍未进 ABI（导出符号 5 个、着色器 census 106 份对 110 行快照 0 changed、`add_test(` 6、许可普查 14 端口 / 30 份文本、FROZEN 包表 134 文件全部原样）。`M7-02` 冻结设计之前必须先答三件判据：① **「同一材质 / 同一纹理」怎么算相同**——现役 sampler 按 `SamplerDesc` 的值去重、纹理按 `imageToken` 的键去重且注册表一关就完全不去重，而合并后的资产表留一份还是 N 份现役代码根本不涉及；② **LOD 链可否跨源**；③ **跨源蒙皮 / 动画要不要**。机制见[架构](architecture.md) §5.49 末条与 §12 第 59 条，答复登记与它锁死 / 未锁死的每一条见[实施清单](implementation-checklist.md)「表 7 答复登记（2026-11-03 作者拍板）」。
- DXIL 签名若工具链提供可用路径再评估；干净 Windows 机器实跑需要作者提供机器。
- 安装器、代码签名、自动更新、SBOM 仍属范围外。
- 托管 CI 首次推送与分支保护设置是作者动作。

## 许可与声明

第三方依赖的逐字许可文本在包内 `LICENSES/`（30 份，其中 16 份是 KTX 的 REUSE 捆绑文本），依赖表、代码去向、取支与义务清单在包内 `third-party-licenses.md`（仓库内同源文件为 [third-party-licenses.md](third-party-licenses.md)）。样例资产全部由本项目脚本自产。`mr` 自有代码的许可证仍未选择。
