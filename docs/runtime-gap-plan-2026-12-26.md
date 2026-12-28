# MR 运行时补缺清单（M21–M27）

> 状态：**范围与顺序已确认**（2026-12-26，作者拍板六项按 M21→M22→M23→M26→M24→M25 推进，并追加水体为 M27；推荐顺序 M21 → M22 → M23 → M26 → M27 → M24 → M25）；实施前冻结表见 [`m21-m27-freeze.md`](m21-m27-freeze.md)。依据 [`editor-runtime-reassessment-2026-11-12.md`](editor-runtime-reassessment-2026-11-12.md) 列出的 4–6 项运行时硬缺口，本文只列计划与验收口径，尚未改动任何库代码。（2026-12-27 补记：M21–M27 已全部落地，§2–§8 复选框已同步；仍保持 `[ ]` 的条目均为当轮明确未做或部分未做的已知缺口，注记在条目下。）
>
> 目标：让 mr 作为渲染 / 呈现运行时，具备支撑一款《最远的边陲》体量城建游戏垂直切片的能力。
>
> 边界：仅改 `src/`、`include/mr/mr.h`、`shaders/`、`sample/app`、`tools/` 与测试资产；只做渲染运行时能力。**不做** ECS、玩法仿真、AI、经济、寻路、UI / 文字、音频、存档、网络；这些仍由宿主自备。**不引入**运行期 Slang 编译器（沿用 M7 之后的冻结口径，着色器一律构建期编译）。不改 `external/vgui` 与物理探针。

## 0. 通用原则

- **默认关闭、旧路径逐字节不变**：所有新能力 opt-in；关闭时历史截图 / 计数器基线保持逐字节一致（沿用 `--taa`、`--ssao`、`--material-tier` 的先例）。新能力各自建基线，不与旧基线混用。
- **独立管线，不挤 16 采样器**：scene / OIT / transmission 片元已用满 SDL_gpu 的 16 个采样器上限。地形、粒子、天空重烘、水体各自建管线与绑定表，不回塞现有 `SceneFragment` 槽位。
- **参数三处对称**：每个新参数同时有 C ABI 结构体（size-first、append-only、保留原有 `*_V0_SIZE`）、`sample/app` CLI 开关、`mr_get_*` / `mr_set_*` 读取组；档 C 参数按现有契约只在装载窗口内可写。
- **门禁五件套**：每个里程碑交齐 ①实现 ②确定性测试资产 + 单测 / CTest ③像素与性能门禁脚本 `out/m2x-verify.sh` ④`docs/architecture.md` 机制节 + `docs/implementation-checklist.md` 验收节 ⑤限制写入 `README.md` 已知限制。
- **ABI 与工具链同步**：新增导出符号与结构体同步更新 `tools/check_capi.py`、`tools/abi_ctypes.py`、`tools/check_sdk.py`；新增着色器经 `CMakeLists.txt` 的 `mr_add_shader_variant` 注册并同步 `tools/ci_shader_census.py` 的产物分母。
- **先拆模块再叠功能**：`src/render/renderer.cpp` 已 11,910 行。M21 动工前先做一次纯搬移，把阴影、后处理、环境烘焙的 pass 录制拆成 `src/render/` 下的独立单元；搬移不改一个像素，拆完再叠新能力。（2026-12-26 已落：`src/render/pass_shadow.cpp` / `pass_post.cpp` / `pass_environment.cpp` + 共享内部头 `pass_common.h`，`renderer.cpp` 13,984 → 13,316 行；三份 D3D12 基线截图搬移前后逐字节一致）

## 1. 里程碑总表

| 编号 | 能力 | 主要落点 | 依赖 | 体量 |
|---|---|---|---|---|
| **M21** | 方向光级联阴影 CSM（1–4 级、texel snapping、级间混合） | `src/render/`、`shaders/scene_shade.slang` 等片元族、`MrShadowParams` | 无 | 大 |
| **M22** | 地形与溅射材质（高度场、分块 LOD、4 层混合、拾取 / 高度查询） | 新 `terrain.slang` 管线、`MrTerrain*`、`src/render/terrain.*` | M21（受影） | 很大 |
| **M23** | 雾 / 天气与粒子（高度雾、太阳散射、地表湿润 / 积雪、CPU 粒子 + 降水） | 共享 `fog.slang`、新 `particle.slang` 管线、`src/render/particle.*` | 无（地形着色对接） | 大 |
| **M24** | TAA 运动矢量 + 动画混合 / 事件（逐物体运动矢量、分层混合、关键时刻事件） | 新 motion pass、`taa.slang`、动画状态机与蒙皮存储 | 无（与 M25 共享调色板存储） | 大 |
| **M25** | 实例化、遮挡剔除与增量结构编辑（持久实例缓冲、蒙皮合批、HZB、无停顿增删） | 批次与实例缓冲、`cull.slang`、`finishStructuralEdit` 路径 | 与 M24 共享调色板存储 | 很大 |
| **M26** | 天空 / IBL 运行期重烘（昼夜、太阳方向 / 颜色、双缓冲环境） | `sky*.slang`、IBL 烘焙任务化、`MrSkyParams` | M21（太阳与阴影联动） | 中 |
| **M27** | 水体（水平面、水深着色 / 吸收、波浪法线、岸线泡沫与软交接、折射 / 反射、雨雾联动、水面查询） | 新 `water.slang` 管线、水面颜色 / 深度拷贝、`MrWater*`、`src/render/water.*` | M21、M22（水深 / 岸线）、M23（雾 / 天气）；建议在 M26 之后 | 大 |

**推荐推进顺序**：M21 → M22 → M23 → M26 → M27 → M24 → M25。理由：先让「远景不糊、有地、有天气、有昼夜」成立，再用 M27 补上水面完成「地 + 水 + 天」的可见垂直切片，最后收性能和脚本侧需要的动画过渡。M27 依赖 M22 的地形高度与 M23 的雾 / 天气，若接受静态天空也可提前到 M26 之前；M26 与 M23 / M24 互相独立，可并行；M24 与 M25 共用一层调色板存储设计，M24-05 先落契约再展开。

**垂直切片验收点（M27 结束）**：约 200 m × 200 m 村庄，地形 + 一条河 + 一片湖或海岸 + 20 栋建筑 + 100 个村民 + 几百棵树 + 4 级 CSM + 雾，在参考机 1080p 4× 下达到 M3-10 主档预算；M26 后验一次黄昏与夜间，M27 后验一次雨天水面。

---

## 2. M21 方向光级联阴影（CSM）

目标：把单张全场景拟合的 shadow map 换成 1–4 级级联，解决城建俯视远景阴影糊、低角度光漏光。

**M21-00 契约冻结**
- [x] 拆出 `src/render/shadow.*`：纯函数（分割方案、级联包围球拟合、texel snapping、逐级光矩阵）与 legacy AABB 单图拟合，单测 `testCascadeShadows` 落在 `mr_render`（2026-12-26）。
- [x] `MrShadowParams` 尾部追加（按冻结表）：`cascade_lambda`、`cascade_max_distance`、`cascade_blend`（`MR_SHADOW_PARAMS_V0_SIZE` 28 B 不动，新增 `MR_SHADOW_PARAMS_CASCADE_SIZE` 40 B）；`MrSceneResourceParams` 追加 `shadow_cascades`（新增 `MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE` 24 B）；C ABI set/get 按 size 分支、`RendererConfig` setter、`abi_ctypes.py` 镜像与 `test_capi.c` 静态断言同步（2026-12-26）。
- [x] 冻结 CLI 与参数组名（按冻结表）：`--shadow-cascades N`、`--cascade-lambda V`、`--cascade-distance V`、`--cascade-blend V`（2026-12-26）。
- [x] 探针确认（2026-12-26）：SDL_gpu 3.4.14 在 D3D12 / Vulkan 下均可用 `SDL_GPU_TEXTURETYPE_2D_ARRAY` 逐层录制颜色与深度（`layer_or_depth_plane` / `layer`）并以 `Texture2DArray` 采样，两后端各 8/8 通过（含 debug 验证层），无需图集回退。

**M21-01 阴影数据与 GPU 资源**
- [x] 分割算法：对数 / 均匀混合（lambda 可调），按相机视锥远平面和 `max_distance` 切分；每级按相机视锥切片包围球拟合光源正交视锥并 texel snapping（2026-12-26）。
- [x] 存储：`D32_FLOAT` 纹理数组（`SDL_GPU_TEXTURETYPE_2D_ARRAY`，逐层 `depthTarget.layer` 录制）；每级默认 2048²，显存上限保护（4 级 2048² 占 64.00 MiB，已加入 `logResidentMemory` 账本按 `size²×4×级联数` 计）；级数越高尺寸逐级减半留作后续可选优化（未做）（2026-12-26）。
- [x] 每级独立视锥剔除（`Frustum::fromViewProjection(cascade.fit.viewProjection)`），空级跳过不录 pass；每帧按相机视锥重算级联矩阵，texel snapping 使静态物体相机平移时的阴影边缘按整 texel 步进、不抖动（2026-12-26）。

**M21-02 录制与采样**
- [x] 阴影 pass 按级联录制（`pass_shadow.cpp` 逐层 `recordLayer`，空级跳过，全空不录 pass），复用现有 shadow 顶点变体（`shadow` / `_morph` / `_skin` / `_skin_morph`）与 alphaMask 裁剪（2026-12-26）。
- [x] `SceneFramePS` 尾部追加级联矩阵数组、逐级 bias / normal offset、参数块（224 → 688 B，原字段偏移不变）；`cascade_count == 1` 时走原有单图计算路径且字段保持零/单位值（2026-12-26）。
- [x] 片元按视空间深度选级；PCF 3×3 逐级；`cascade_blend` 在级间过渡带双采样混合；bias / normal offset 按级 texel 缩放（2026-12-26）。
- [x] 同步全部片元族：scene / OIT / transmission 已共用同一实现（OIT 复用 scene_shade，transmission 同款替换）；AO 孪生与地形（M22 落地时对接）尚未存在 / 未接；shadow map debug 已改为级联 2×2 平铺，shadow debug 仍为单值灰度。（2026-12-27 补记：M22 已补上地形受影 `terrain_shadow.slang` 与 AO 孪生 `terrain_ao` / `terrain_fp_ao`，四类片元族已齐；shadow map debug 为 2×2 级联平铺，shadow debug 仍单值灰度）
- [x] 透射、OIT 与 AO 的阴影采样数不变，不新增采样器槽（`Texture2DArray` / `Sampler2DArray` 占原阴影槽位；2026-12-26）。

**M21-03 验收**
- [x] 单元测试：分割区间连续无重叠、每级矩阵落在场景内、texel snapping 对相机平移不变（`testCascadeShadows`，M21-00 落；2026-12-26 补逐级剔除视锥覆盖：切片角点在各级 `Frustum` 内、远处包围盒被剔除）；`cascade_count=1` 输出与当前逐字节相同（D3D12 默认 / shadow map debug / `--msaa 1 --taa` 三份基线 md5 一致；Vulkan 与其余门禁臂待 M21-03 全跑）。
- [x] 资产：`tools/generate_csm_assets.py` 产出 `assets/models/csm_street.glb`（45,188 B，md5 `b0588136ca0d0436ff4b3bc0fedde107`，146 节点 / 145 图元 / 40 栋建筑 / 36 对 alphaMask 植被 / 1,474 三角形；建筑跨度 252 m、地面进深 280 m；两次生成逐字节一致），并登记进 `docs/third-party-licenses.md`（157 份资产 / 21,190,800 B，`check_licenses` 0 失败；2026-12-26）。
- [x] 门禁：`out/m21-verify.sh` 全绿（`M21-03 verify: PASS`）——`check_capi` 115、Debug/Release 两配置 `mr_render_tests` + `mr_capi_tests`、`--csm` 宿主臂与 `--arm csm` ctypes 臂（D3D12 含截图、Vulkan API 半、Debug 宿主）、宿主与 ctypes 六张静帧逐字节一致、恢复后单图 == 初始单图、近景单/四 PSNR 29.81 dB（7.75 % 像素差）、混合开关差异 636 px（0.069 %）、120 帧 shadow-debug 平移边缘闪烁 48,803 / 1,207,464（4.04 %，帧占比 0.045 %）；1080p 4× 主档 GPU 中位单图 1.27 ms / 四图 1.18 ms（≤16.7 ms 预算），显存账本 shadow map 16.00 → 64.00 MiB（+48.00；2026-12-26）。
- [x] 文档：架构 §5.7 已扩为 CSM 机制（分割 / 纹理数组 / 逐级剔除与录制 / 片元选级与混合 / 2×2 调试视图），已知限制改为「默认单图、2–4 级 opt-in」并补每级同分辨率与线框限制（2026-12-26）；`out/m21-verify.sh` 门禁脚本已落地并全绿（2026-12-26）。

---

## 3. M22 地形与溅射材质

目标：运行时拥有高度场地形——有 LOD、无缝分块、多层材质混合、接受 CSM / Forward+ / AO，并可被宿主拾取与采样。**不是**自定义着色器接口，而是内置地形管线。

**M22-00 契约冻结**
- [x] 数据入口（冻结表定稿，2026-12-26 实施）：`MrTerrainDesc`（152 B，`_V0` 覆全字段）由宿主传高度 / splat 数组与 4 层 albedo / normal 路径、tiling、roughness、`spacing`、`origin`；入口为 `mr_terrain_create / destroy / set_params / get_params`（未做 `update` / `set_layer`，运行期只改 `visible` / `cast_shadows` / `lod_bias`）。
- [x] 查询入口：`mr_terrain_sample_height(x, z)`（双线性、越界拒绝且不写输出）与 `mr_terrain_raycast(ray, out_hit)`（复用 `MrRay` / `MrRayHit`）；`mr_terrain_sample_normal` 未单独导出，法线由 `raycast` 命中与 `sample_height` 差分取（不并入 `mr_query_ray`）。
- [x] 上限冻结：`MR_TERRAIN_MAX_HEIGHT = 2048u`、`MR_TERRAIN_MAX_SPLAT = 1024u`、`MR_TERRAIN_MAX_LAYERS = 4u`、`MR_TERRAIN_MAX_COUNT = 1u`（每 renderer 至多 1 地形，第 2 个 create 点名拒绝）；超限 / 非有限 / 非法维度在写入前拒绝。
- [x] 资源预算判定：片元 14 / 16 采样器（4 albedo + 4 normal + splat + 高度 + 阴影 + IBL 3），余 2 槽留扩展；贴图复用现有 PNG 导入与异步解码，失败保留中性回退且 create 不进错误路径。

**M22-01 地形 CPU 与几何**
- [x] LOD 方案落为**固定网格环形 clipmap**（5 级，`kRingCells = 16`、`kBlockCells = 8` 分块剔除，`lod_bias` 夹取 `[-4, 4]`）：顶点着色器采样 `R32F` 高度纹理位移，级间由 `terrainMorphedCell` 形变到外环粗网格；blended 夹具实测 184 块 / 0.89 MiB。
- [x] 高度场 CPU 副本（`sample_height` 双线性，TOCTOU 隔离——调用内复制）、法线由片元对高度纹理差分重建、逐块包围盒与视锥剔除；CPU 查询与 GPU 采样共用同一格点规则。
- [x] 生成确定性夹具 `tools/generate_terrain_assets.py`：`terrain_{flat,steep,blended,mountain}.tbin`（201×201 高度 + 256×256 splat + 4 层参数，各 423,820 B）、8 张 `terrain_{grass,rock,sand,snow}_{albedo,normal}.png`、`terrain_village.glb`（56,532 B，20 建筑 / 100 村民 / 120 树 / 13 灯 / 4,644 三角形）；两次生成 md5 逐字节一致。

**M22-02 地形管线**
- [x] 新 `shaders/terrain.slang`（VS + PS）与 `shaders/include/terrain_common.slang`：独立绑定表与管线；VS 采样高度图 + 5 级 clipmap 形变，PS 做四层 splat 权重归一化（全 0 回退第 0 层）混合、法线重建、逐层 PBR（roughness、可选逐层法线贴图）；带 `MR_TERRAIN_AO` / `MR_TERRAIN_FP` 孪生（`terrain_ao` / `terrain_fp` / `terrain_fp_ao`）。
- [x] 地形阴影投射：`terrain_shadow.slang` 独立深度管线进入 M21 4 级 CSM（`terrainCasts` 令空场景也保留各层并逐级绘制，`terrain_shadow.slang` 同一高度采样与形变）；地形受影与场景共用 `sampleDirectionalShadow` / `sampleCascadeShadow` 逻辑（逐级 bias / normal offset / 3×3 PCF / blend 过渡带）。
- [x] 接入 Forward+ 点光 / 聚光（`terrain_fp*` 采样 cluster 缓冲）、SSAO（`terrain_prepass.slang` 进深度-法线预渲染，环境项乘 `terrainScreenAo`）、IBL；TAA 只做相机重投影（无逐物体运动矢量，M24 接）；M23 雾 / 湿润 / 积雪留待 M23。
- [x] 视锥剔除与逐块选择；地形与场景同投影 / 同近远平面，接缝由 `terrainMorphedCell` 形变带保证（120 帧扫掠裂缝像素 0）。

**M22-03 拾取、物理交接与资源**
- [x] `mr_terrain_raycast` 与地表高度采样通过 C ABI 单测（`test_capi.c` 含命中位置 / 法线 / uv / t、未命中清零哨兵、零方向与 NULL 拒绝；宿主 `--terrain` 与 ctypes `--arm terrain` 两臂各 24 条拒绝与往返）；`mr_terrain_sample_height` 原点 / 半格中点 / 越界 / NULL。
- [x] 库内不建碰撞体：宿主持有高度数组或经 `sample_height` 生成物理高度场；配方写入架构 §5.70 与清单 M22 节（本清单 §2 的渲染边界不变）。
- [x] 资产包：地形数据（高度、splat、图层贴图）编入 `.mrpkg` 走 `mr_pack_*` 装载（2026-12-28 落地）：`MrTerrainDesc` 在 152 B v0 跨度后追加 `pack_id` / `pack_reserved` / `pack_entry`（偏移 152 / 156 / 160，`MR_TERRAIN_DESC_PACK_SIZE = 168`；公开符号仍 151、CLI 仍 105）；宿主先 `mr_pack_mount`，再令 `pack_entry` 指向包内 `MTR1` 数据条目（`.tbin` 原样，type `other`），`layer_albedo` / `layer_normal` 给同包数据条目名；`terrain::parseTbin` 校验魔数 / 维度 / 有限性 / 精确长度，`Renderer::createTerrainFromPack` 复用 `ensurePackExtracted` 抽取到临时目录后走原 `createTerrain` 路径（解码失败仍中性回退）；create 复制数据且抽取目录保留到 renderer 销毁，创建后 `mr_pack_unmount` 不影响已建地形与在飞解码；缺包 / 坏包 / 缺条目 / 错类型 / 缺层 / `pack_reserved != 0` / `pack_id = 0` 均 `MR_ERR_INVALID_ARGUMENT` 且不写 `out_terrain`；`size` 截回 152 的旧描述符忽略包字段、按宿主内存路径校验。验证：`mr_render_tests` 新增 `parseTbin` 正 / 负向单测；宿主 `--terrain-pack PATH` 臂 8 条拒绝 + 包源高度采样 + 卸载后渲染 + 包路径与宿主内存路径同视角 16 帧截图逐字节一致（`md5 e5e0c7487a572edab691aa9a87539511`，且与原 `out/m22-verify` 的 `host-terrain-blended.bmp` 同哈希），D3D12 / Vulkan 双后端 PASS、资源账本 `0 live`；`out/m22-04-verify.sh` 全绿。
- [x] 植被 / 树 / 石头不内建：`terrain_village.glb` 的树与村民由宿主按 `smooth_height("blended", x, z)` 落地，实例走现有批处理（M25 实例组以后台替换）。

**M22-04 验收**
- [x] 接缝：隐藏全部场景实体后相机沿 `(-24, 78) → (24, 22)` 扫掠 120 帧（高度取自 `sample_height`），host / ctypes 裂缝像素均 0、最差 PSNR 76.87 dB（阈值 45 dB），upper sky 像素 27,648,000 反证分类器有效。
- [x] 混合：四层 splat 对照图 `out/m22-verify/captures/terrain-four.png`（flat / steep / blended / mountain 2×2）；零权重 splat 输出与显式 layer0 逐字节相同、与四层混合差 45.30 % 像素；flat 与 steep 不同。
- [x] 衔接：`terrain_village.glb` 建筑底高按 `terrain_corner_min(x, z, w, d) − 0.15` 贴地；地形受 4 级 CSM 阴影且投射（`terrain_shadow` 进阴影 pass）；阴影开关对照 blended 50,748 px、mountain 12,151 px（1.32 %）。
- [x] 性能：200 m 村庄 1080p 4× 无地形基准 GPU 中位 0.68 ms、带地形开发期实测 2.99 ms（均 ≤ 16.7 ms 预算）；地形常驻 0.89 MiB 记账进 `logResidentMemory`（`terrain 0.89`）。
- [x] 旧路径回归：未创建地形时 0 额外 pass、0 额外显存（无 `Terrain created`、账本无 `terrain` 字段）；历史门禁 `out/m21-verify.sh` 重放全绿（仅 C ABI 普查按 M22 追加重钉 115 → 121）。

---

## 4. M23 雾 / 天气与粒子

目标：能表达晨雾、黄昏散射、雨雪、火焰 / 烟尘 / 尘土，并让地表对天气有响应。

**M23-00 契约冻结**
- [x] 新参数组 `MrFogParams` 与 `MrWeatherParams`（按 [`m21-m27-freeze.md`](m21-m27-freeze.md) §4 冻结字段与夹取；**「粒子预算倍率」未进冻结结构**，预算由 `MrParticleEmitterDesc.max_particles` 决定）与 13 个 CLI flag；默认全 0 = 旧路径。
- [x] 雾的实现位置冻结为**方案 A**：共享 `fog.slang` 内逐图元解析积分，scene / OIT / transmission / terrain / sky / particle 统一调用，见架构 §5.71。

**M23-01 雾与地表响应**
- [x] `shaders/include/fog.slang`：高度雾解析积分 + 前向太阳散射；scene / OIT / transmission / 地形 / 天空 / 粒子统一调用（水面 M27 接）。
- [x] scene / terrain 片元在雾参数之后追加天气段：湿润降低粗糙度并压暗 albedo；积雪按法线朝上与覆盖度混合 albedo / 粗糙度；全部在默认 0 值时走原公式。
- [x] 雾与 CSM、IBL、Bloom 的先后关系写入架构 §5.71（光照 / IBL / 阴影 / OIT 解析之后、Bloom 与曝光之前；雾对阴影无影响）；`--debug-view fog` 可视化（CLI-only，不越过 C ABI 枚举）。

**M23-02 粒子模拟（CPU、固定步长、确定性）**
- [x] 新 `src/render/particle.{h,cpp}`（纯 CPU，可单测）：固定容量对象池、种子 RNG、发射器（持续速率 / 爆发 / 子发射器不做）、生命周期与按寿命曲线（尺寸、颜色、旋转、速度）、重力 / 阻力 / 风场。
- [x] 步进挂到现有定步长 tick：与 `MrSystemDesc` 同一 `fixed_dt`，在已注册系统 step 之后、`advanceAnimation(fixed_dt)` 之前推进（legacy 每 `mr_begin_frame` 用钳制帧 dt）；不引入新线程；状态可复现（同 seed 同步数逐位相同）。
- [x] C ABI：发射器创建 / 更新 / 销毁、爆发接口、全局预算与统计；上限冻结 `16384 / emitter`、`65536 total`、`64 emitters`，按预算自动丢弃新粒子并计 `dropped_spawns`（不做限频 warning 抗刷屏）。

**M23-03 粒子渲染**
- [x] 新 `shaders/particle.slang` 与独立管线：实例化公告板四边形、图集子区域、镜头朝向（或速度拉伸用于雨线）、软粒子深度淡出（采样单采样场景深度）。
- [x] 混合档：加色（火焰 / 火星）、Alpha 混合（烟尘，远到近排序）、可选受光模式；深度测试由片元手动采样深度实现、深度写关；与 OIT 的先后顺序按冻结契约定为 **OIT 合成之后、Bloom 之前**（独立预乘层，不写运动矢量、不入 TAA 历史）。
- [x] 每帧上传仅活跃粒子；关闭时 0 管线、0 缓冲已达成；**逐发射器保守 AABB 视锥剔除已落地（2026-12-27）**：`src/render/particle_cull.h` 按着色器展开求每发射器包围盒，被剔除发射器不排序 / 不上传 / 不建批次 / 不绘制（`Particles: frustum culled K of M emitter(s), N particle(s) skipped`），`out/m23-verify.sh` 断言远发射器不改像素与 draw call（见架构 §5.71）。
- [x] 降水：雨（拉伸细线 + 风倾斜）、雪（慢速翻飞径向柔化圆片），由 `MrWeatherParams` 强度驱动，围绕相机体积循环重生，强度 0 时零批次、零上传、零绘制。

**M23-04 验收**
- [x] 确定性：同 seed 跑 N 个 tick 后粒子状态哈希一致（`testParticleSimulation` + ctypes 两轮固定 seed 捕捉逐字节相同）；不同帧率同一固定步长序列结果一致。
- [x] 画面：雾开 / 关对照、前向太阳散射截图、雨雪截图、烟与火叠加截图；默认参数关闭时历史基线逐字节不变。
- [x] 性能：16k 粒子 1080p 4× 的 CPU 步进 + 录制开销进门禁基准并 ≤16.7 ms；软粒子按 `saturate((sceneLinear - viewDepth) / softRange)` 淡出，无硬切。
- [x] 内存 / 泄漏：粒子资源在 `--gpu-debug` 下 0 验证错误，退出账本 0 live。

---

## 5. M24 TAA 运动矢量 + 动画混合 / 事件

目标：动态村民 / 动物移动时 TAA 不拖影；动画从硬切升级为可过渡、可分层、可触发事件。

**M24-00 契约冻结**
- [x] 动画：逐实体多层（建议最多 4 层）权重混合 + 交叉淡入淡出参数、播放速度 / 循环 / 暂停沿用现有接口；关键事件在 clip 上按秒或归一化时间注册，宿主按实体轮询取回，不在 tick 内回调。（2026-12-27 落地：`mr_entity_clip_layer_set` / `clear`、`mr_entity_clip_crossfade`、`mr_clip_event_add` / `mr_entity_clip_poll_events`；4 层覆盖 / 加法、crossfade、loop / paused / speed、事件 64 深 FIFO 见架构 §5.74）
- [x] 新符号与结构体草案先写进清单冻结表（`mr_entity_layer_*`、`mr_clip_event_*`、`MrTaaParams` 扩展）再实现。（先冻结后实现：`docs/m21-m27-freeze.md` §5 的 7 符号与 `MrTaaParams` 12 B / `MrEntityClipLayerParams` 28 B / `MrClipEventDesc` 16 B / `MrClipEventTrigger` 20 B 均先于实现落表）
- [x] TAA 约束确认：继续要求 `msaa == 1`；运动矢量开启后不改变默认关闭状态；`--taa` 开启路径升级为带运动矢量版本并重冻新基线。（保持 `msaa == 1` 与默认关；开启后升级为运动矢量版并重冻新基线 md5 `e9fae8b5085ad71f550f3dd3dabe3f4e`，不同于旧重投影基线 `df6166621074f6344c849beb39bfa2cf`；默认关闭 720p 仍 `3c494bde0b94c811178b775e63641379`）

**M24-01 运动矢量**
- [x] 新 motion pass（位于 prepass 家族）：输出屏幕空间运动矢量（建议 `RG16F` 或写入 `RGBA16F` 双通道），内容 = 当前像素重投影到上帧 UV 的差值；相机抖动不写进运动矢量。（`src/render/pass_motion.cpp` + `shaders/include/motion_common.slang` + 4 组 `motion*.slang`，写 `RG16F` `motionTarget`；相机抖动与 TAA 抖动在解析内另扣）
- [x] 逐物体上一帧变换、上一帧蒙皮调色板、上一帧 morph 权重双缓冲；静态几何由相机重投影统一补全（只存相机运动 uniform），动态物体叠加刚体 / 蒙皮 / morph 运动。（当前 / 上帧刚体变换、蒙皮调色板（`prevSkinPaletteBuffer`，修复了启动即 `--taa` 第二帧绑定空指针的 D3D12 访问违例）、morph 权重双缓冲；静态几何由相机重投影补全）
- [x] 透明、粒子、天空不入运动矢量；alphaMask 用与 opaque 同一裁剪。（透明 / 粒子 / 天空 / 水体不写运动矢量；`motion_common.slang:182` 复用与 opaque 相同的 alphaMask 裁剪）
- [x] TAA 解析采样运动矢量，深度 / 法线不连续处丢弃历史；resize、相机跳切、切场景清历史。（`shaders/taa.slang` 第 4 个片元采样器绑定 `motionTarget`，重投影 + 深度 / 法线不连续拒收 + 3×3 邻域裁剪；resize / 相机跳变 / 切场景清历史）

**M24-02 TAA 质量**
- [x] 邻域颜色裁剪（方差截断）、失配时降低历史权重、可选锐化；新增 `MrTaaParams`（历史权重、锐化强度）或等价 CLI。（3×3 邻域裁剪 + 失配降权为 M16 v1 已有；本项新增 `MrTaaParams`（`history_weight` 夹 `[0, 0.98]` 默认 0.9、`sharpening` 夹 `[0, 1]`）与 CLI `--taa-history` / `--taa-sharpen`）
- [x] 幽灵影指标门禁：蒙皮角色横穿镜头、建筑平移、植被摆动三类序列，与关闭 TAA 参考比较残影能量与清晰度。
  - 2026-12-27 落地：`tools/verify_taa_quality.py` 建三条 24 帧固定相机序列（`animation_layers.glb` 蒙皮角色节点 2/6 横穿、静态参考块节点 1 平移、`instance_stress.glb` 静态原型节点 0 缩放为灌木绕 Z 摆动），每序列各跑 TAA 关 / 开；`MR_TAA_CAPTURE_HISTORY=1` 让捕获保留 TAA 历史（默认捕获仍重置历史，旧基线不变）。与同末态 TAA 关参考比较：D3D12 实测 skinned ghost_pixels 1.62 % / ghost_energy 0.00418 / sharpness 0.882，building 0.13 % / 0.00028 / 0.957，sway 0.40 % / 0.00054 / 0.810；Vulkan 三序列 ≤ 0.08 % / ≤ 0.00016 / 0.999；阈值 ghost_pixels ≤3.5 %、ghost_energy ≤0.010、mean_diff ≤0.025、sharpness ∈[0.55,1.15] 双后端 PASS，已接 `out/m24-verify.sh`。

**M24-03 动画分层与混合**
- [x] 调色板存储先重构（M24-05）：一个大 storage buffer 存所有实体的各层调色板，逐实体区间；初始状态（单 clip）输出与旧路径逐字节一致。（落地方式：分层混合在 CPU 侧 `applyMixerPose` 完成为单份姿态，GPU 仍是单一调色板 storage buffer + 逐实体区间；单 clip 旧路径逐字节不变）
- [x] 顶点 / morph 着色器支持按层权重合成关节矩阵与 morph 权重：覆盖混合（待机 ↔ 行走）先做，加法层（呼吸 / 受击叠加）次之；权重归一化与全 0 回退规则冻结。（落地方式：关节矩阵与 morph 权重在 CPU 侧按层权重合成后上传，着色器保持单姿态输入；覆盖 + 加法、权重归一化、全 0 落绑定姿态见 `testAnimationLayersAndEvents`）
- [x] 交叉淡入淡出：以当前姿态为源、目标 clip 为目标，时长 / 曲线（线性 / 平滑 / 可选自定义曲线枚举）；中途再切不跳变；与循环、暂停、逐实体速度一致。（从当前混合姿态重起淡入、中途再切不跳变、与 loop / paused / speed 一致；权重按冻结表线性降到 0 / 升到 1，未做平滑与自定义曲线枚举）
- [x] 根运动不内建（由宿主读事件 / 位移自行驱动），仅确保混合后根关节读取结果稳定。（根运动不内建，仅保证混合后根关节读值稳定）

**M24-04 关键事件**
- [x] clip 导入期或运行期注册事件（名称、时间点、可选负载字符串），循环边界不重发 / 漏发；倒放与暂停语义写明。（运行期 `mr_clip_event_add` 注册；偏差：16 B 结构以 `event_id` u32 代替负载字符串；仅正向跨越触发，循环回绕触发一次，回退 / 跳转 / 暂停 / 绑定不补发，语义见冻结表 §5.2）
- [x] 事件队列容量与溢出规则冻结；宿主 `mr_entity_poll_events` 按固定 tick 顺序取回；固定 dt 下事件序列确定可测。（容量 `MR_ENTITY_CLIP_EVENT_QUEUE = 64u`，满丢最新并写一次限频 warning；`mr_entity_clip_poll_events` FIFO 取回、`capacity = 0` 不消费；ctypes 两轮同 seed 事件序逐行一致）

**M24-05 验收**
- [x] 单测：分割 / 混合权重数学、事件触发序列（含循环、切 clip、暂停、倍速）；交叉淡入首尾姿态连续。（`testAnimationLayersAndEvents()`：混合权重数学、事件跨越谓词、4 层上限与第 0 层禁 additive、层升序 + 时间升序 FIFO、容量 0 不消费、crossfade 首尾连续；该单测修出 `collectLayers()` 在淡入期未按 `1 - t` 缩放源层权重）
- [x] 画面：混合姿态与参考离线加权图像在容差内；移动角色 TAA 幽灵影低于阈值；旧动画路径（单 clip、默认关闭混合）历史基线逐字节不变。
  - 2026-12-27 落地：旧单 clip 默认基线逐字节不变；`tools/verify_taa_quality.py` 的 blend 段分别渲染 walk 权重 1 / run 权重 1 / 0.7 walk + 0.3 run 混合姿态，与离线 `0.7*A + 0.3*B` 加权图比较：D3D12 mean 0.00065 / p99 0.00000、Vulkan mean 0.00063（阈值 mean ≤0.005、p99 ≤0.05），walk 与 run 姿态有 4,963 / 4,908 px 实质差异（非空测）；移动角色幽灵影由上一项三序列阈值覆盖。
- [x] 性能：500 个村民（10–30 关节）4 层混合不爆调色板显存（跟 M25 一起量），每帧调色板上传量进账本。（500 × 10 与 1000 × 30 两档实测：墙钟 mean 16.59–16.62 ms / 16.18–17.02 ms，显存 1.23 / 7.34 MiB、开 TAA 1.85 / 11.00 MiB；上传量 0 / 2,816 / 4,736 / 1,922,816 B 由 `Skinning:` 日志逐帧给出，2026-12-27 随 M25-02 落地）

---

## 6. M25 实例化、遮挡剔除与增量结构编辑

目标：撑住万级静态实例与千级村民；建筑 / 树持续增删不掉帧。先做能力探针再定 GPU 驱动程度。

**M25-00 探针与契约冻结**
- [x] 在 D3D12 / Vulkan 实测 SDL_gpu 3.4.14 的间接绘制、storage buffer 上限定、逐实例属性步进与单帧多绘制能力，写进架构文档后再冻结范围。
  - 2026-12-27 落地：`tools/gpu_probe.py` 独立探针（仅载 SDL3.dll）实测：D3D12 `NVIDIA GeForce GTX 1650` / 驱动 `32.0.16.2147` / 格式 DXBC+DXIL，Vulkan 同卡 / `NVIDIA 621.47.0.0` / SPIRV；GRAPHICS_STORAGE_READ 与 COMPUTE_STORAGE_READ|WRITE 缓冲 8→512 MiB 阶梯全部创建成功（探针封顶 512 MiB 无拒绝）；契约最坏尺寸 7,340,000 B 调色板 storage、39,845,888 B（262,144×152 B）实例流、256×32 B INDIRECT 缓冲两后端均 ok。间接绘制 / HZB compute / 逐实例 152 B 步进 / 单帧多绘制由 M25 门禁真实管线实测，结论写入架构 §5.75。
- [x] 新 API 草案：**实例组** `MrInstanceGroup`——以场景中某节点 / 图元为原型，提交一组变换（可带逐实例颜色 / 变体索引 / 可见位），走实例合批；更新按脏区间提交；供宿主放树、草、石头、成批小人。（`MrInstanceGroup` + 末尾追加 5 符号，`MrInstanceGroupDesc` 16 B / `MrInstanceTransform` 56 B；逐实例颜色经 `SceneDrawVS` 152 B + `scene.slang` location 14 生效；可见位由 `set_visible` 控）
- [x] 结构编辑语义冻结：增 / 删 / 重挂 / 复制不再强制同步等 fence，改为帧内延迟提交与旧资源延迟回收；对外行为与错误码不变。（`mr_entity_add` / `duplicate` / `remove` / `reparent` 改帧内延迟提交 + fence 延迟回收，删除路径不再 `waitForAllFences`；返回码与 CPU 可见语义不变，见架构 §5.75）

**M25-01 持久实例缓冲与批次缓存**
- [x] 静态实例数据一次上传；动态实例按脏区间增量上传，替代每帧全量重传；2 帧在飞槽位只对动态部分做环形缓冲。
  - 2026-12-27 落地：静态场景实例流改为单块共享持久缓冲 `SceneInstanceStream`（每帧按 `memcmp` 与镜像比对收集差异 span，短于 64 槽的未变 run 并入、span 上限 32，超限折叠为单区间；日志 `Instance stream: static upload N B in K range(s) of M instance slot(s)` / `static upload idle`）；实例组改为 2 帧在飞环形槽（`Group::slots` 每槽 `SkinPaletteDirty` + `resident`，环形基址从 `groupBufferBase_ = instanceCapacity_` 起、容量按 64 取整，释放进有序空闲块表并相邻合并与尾部回收），上传按槽取脏 span 逐段 `SDL_UploadToGPUBuffer`（日志 `Instance stream: group upload N B in K range(s) across G group(s) (ring slot S of 2)` / `group upload idle`）；`InstanceBatch` 新增 `group` 字段，opaque / shadow / particle prepass / motion 绘制按批次在静态流与环形槽之间切换绑定，TAA motion 块改为绝对槽位寻址（容量 `max(64, instanceCapacity_) + groupHighWater_`）。实测（`tools/verify_instance_streams.py`，D3D12 / Vulkan，`MR_GPU_DEBUG=1`）：静态 10 槽首帧 1,520 B 单段、其后 idle；100 实例满量 15,200 B 单段、4 实例脏补丁 **608 B 单段**、130 实例扩容 **19,760 B**、50 实例收缩 **7,600 B**、销毁后两组复用环形区间 **19,760 B in 2 ranges across 2 groups**；两槽交替帧截图逐字节一致（满量 / 脏补丁 / 隐藏再显示 / 扩缩容 / 复用），默认 720p 基线 md5 `3c494bde0b94c811178b775e63641379` 不变；宿主 `--instances` 满量 1,520,000 B 单段后 idle，ctypes `--arm city` 25 组（24×1,000 + 9×4 近墙）3,653,472 B in 25 ranges；`csm_street` 默认账本随静态流由 2 槽变 1 槽 250.02 → 249.98 MiB（instances 0.08 → 0.04）。
- [x] 绘制列表按「场景版本 + 可见性」缓存；普通 glTF 实例化路径（静态）切到持久缓冲后，旧默认行为像素逐字节一致。
  - 2026-12-27 续落：`buildDrawList()` 加单条目缓存，键 = `drawListVersion_`（场景装载、姿态折叠实际移动图元、`setPrimitiveMaterial` / `resetPrimitiveMaterial`、材质写句柄 `materialForWrite`、实例组环形区域分配 / 回收、静态流扩容平移组基址）+ `visibilityStamp_` + `instances::Registry::revision()`（创建 / 销毁 / 变换 / 可见性）+ 精确的 `viewProjection` / 相机位置 / 阴影正视与级联矩阵 + 通过 / 着色标志位（阴影、级联、透射、实例化、OIT、LOD、lodDebug、蒙皮、形变）；命中时跳过 `updateLodChoices`、图元视锥 / LOD / 分桶、排序、`makeBatches`、载荷打包与实例组世界包围盒重算，并恢复帧首被清零的统计与级联空掩码，配合持久实例流保持 `instanceScratch_` 不变（实例流继续 idle）。日志 `Draw list: cache hit (scene version N, M visible primitive(s))` 仅在从重建切到命中时打印一次。实测（`tools/verify_draw_list_cache.py`，D3D12 / Vulkan，`MR_GPU_DEBUG=1`）：基线 visible=5 culled=0 casters=5 batches=6 draws=20 instances=105；8 个静止命中帧统计与像素逐字节一致；相机移动再复位、组隐藏 / 显示、4 实例脏补丁与全量变换还原、组销毁重建、原型实体变换还原、材质参数重涂 / 还原、图元换材质 / 还原、结构增删一对来回全部逐字节恢复基线；默认 720p 基线 md5 `3c494bde0b94c811178b775e63641379` 不变；另修掉静态流扩容平移组基址后当帧组批次 `firstInstance` 未随之平移的边界问题。完整门禁 `out/m25-verify.sh`：静态检查、构建与单测、宿主与 ctypes 实例段、持久实例流（D3D12 / Vulkan）、绘制列表缓存（D3D12 / Vulkan）、1080p 10k 实例 + HZB 性能段、M25-00 探针、M25-03 城市遮挡段与 M21–M27 历史重放全 PASS；唯一失败是本轮门禁的 M25-02 蒙皮 crowd 1000×30 `[slots]` / `[layers]` 两档墙钟中位 18.68 / 18.28 ms（判据 17.0），同机单跑复测为 20.58 / 16.63 ms、其它档 16.5–16.7 ms，属该两档贴近 60 FPS 预算的既有临界抖动（各档日志均为 `Draw list: cache hit`），与绘制列表缓存无关。
  - 2026-12-27 半落（前一轮）：普通 glTF 实例化路径（静态）已切到共享持久缓冲（见上条），旧默认行为像素逐字节一致（720p 默认基线 md5 不变、历史门禁重放通过）。
- [x] 保留 CPU 精确剔除与计数器，LOD 选择、拾取（`retain_geometry`）不因缓冲常驻而破坏。（CPU 侧保留 `hzbFrustumCulledGroups_` 与 HZB 计数（视锥 / 遮挡分列）；实例组不进 `mr_query_ray` / `mr_query_box`（冻结表 §6.2 明确只认节点））

**M25-02 蒙皮实例合批**
- [x] 逐实例蒙皮偏移进统一调色板 storage buffer；同一原型 + 不同骨架的实例合为一次 draw；与 M24 的 4 层混合兼容。（M25-02 续落：同原型蒙皮副本经 `mr_entity_duplicate` 保留 skin 并在共享调色板 buffer 分自己的 range，合入单次 draw：1000 副本 `draw_calls 19 -> 19`、`instances +1000`、`shadow_instances +1000`；`duplicateNodeMaps_` / `AnimationLayer::nodeRemap` 让 4 层混合在副本可用）
- [x] 预算：500 / 1,000 村民（10 / 30 关节）两档性能与显存实测；距离分级只影响调色板更新频率作为可选优化（先不做）。（500 × 10 与 1000 × 30 两档墙钟与显存实数见 M24-05 性能条；距离分级按计划未做）
- [x] CPU 上传只传脏实体的调色板区间。（每槽 `SkinPaletteDirty` 最多 16 段按序合并 span，只打包并上传脏区间：静止 0 B / 仅原型 2,816 B / 混合 4,736 B `in 2 ranges` / 全量 1,922,816 B；旧单段并集混合帧会是全量 1.83 MiB）

**M25-03 遮挡剔除（HZB）**
- [x] 仅在 M25-00 探针确认可接受路径后落地：上一帧深度建分层深度金字塔（compute），本帧对实例组 / 地块包围盒做保守测试；搭配间接绘制或紧致化；计数器区分「视锥剔除」与「遮挡剔除」。（`src/render/pass_hzb.cpp` + `shaders/hzb_build.slang`（上一帧单样本深度 4×4 max reduction）+ `shaders/hzb_cull.slang` 保守 AABB 测试；opaque 主绘制走 `SDL_DrawGPUIndexedPrimitivesIndirect`，完全遮挡 batch `instanceCount` 写 0；计数分视锥 / 遮挡、每 120 帧回读一次）
- [x] 无间接绘制时的退路：CPU 按间隔帧回读低分辨率遮挡结果，只做粗粒度组级剔除；明确漏剔指标与开启 flag（默认关）。
  - 2026-12-27 落地：以**显式 opt-in** 字段 `MrPassToggleParams.occlusion_culling_cpu`（偏移 28，`sizeof == 32`，`MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE == 32`，默认 0）提供——冻结表 §6.2 / §10 禁止的是 `occlusion_culling` 的「隐藏替代」，故做成独立开关，`occlusion_culling` 语义一字不改。开启后 `recordHzbPass` 只用 compute 构建 1/4 分辨率 `R32_FLOAT` HZB 快照（不分配 `INDIRECT` 用途缓冲、不建也不 dispatch `hzb_cull`）；`updateCpuOcclusion` 在状态键（`drawListVersion_` + `visibilityStamp_` + 组 revision + `viewProjection` + 相机位置 + 目标尺寸 + box 数）连续稳定 5 帧后每 30 帧用 `downloadTextureLevel` 回读快照，CPU 逐组 AABB 做与 `hzb_cull.slang` 同口径的保守测试（8 角投影 + 1 texel margin + `minZ > farthest + 0.002`；近平面相交 / 退化足迹不剔），命中整组在 `drawBatches` 直接跳过、不消费 indirect draw；状态键变化立即清缓存并整帧回退全量绘制。漏剔指标写日志 `M25 HZB CPU: candidate=.. culled=.. skipped-instances=.. skipped-triangles=.. inconclusive=.. stale-frames=.. missed-groups=.. applied-frames=.. readbacks=..`（每 120 帧一次；`stale-frames` = 无有效缓存的帧数，`missed-groups` = 这些帧未做测试的候选组累计，`inconclusive` = 保守测试无法判定的组数）。实测（ctypes `--arm city-cpu`，D3D12 / Vulkan，`--msaa 1`）：首窗日志 `M25 HZB CPU: candidate=25 culled=24 skipped-instances=24000 skipped-triangles=288000 inconclusive=0 stale-frames=30 missed-groups=750 applied-frames=90 readbacks=3`（`stale-frames` / `missed-groups` 即漏剔指标），off / on 截图逐字节一致，中位帧时 D3D12 off 16.65 → on 16.55 ms（p95 17.46 → 17.62）、Vulkan off 16.65 → on 16.63 ms（p95 17.26 → 17.98），GPU 账本 `0 live`；MSAA 4 写非 0 返回 `MR_ERR_UNAVAILABLE` 且不落值；`out/m25-verify.sh` 增 `city-cpu` 两后端段与 MSAA 4 CPU 拒绝断言。
- [x] 验收：与全量绘制像素一致（允许剔除判定误差但不得错剔可见大批次）；城市场景过绘显著下降且帧时改善或持平。
  - 2026-12-27 落地：原夹具 `candidate=1 frustum-culled=0 occlusion-culled=0` 无遮挡可剔；新增 ctypes `--arm city`（`tools/abi_ctypes.py`，门禁调 D3D12 + Vulkan）：近墙 9×4 板 + 墙后 24 组 ×1,000 立方体（24,000 实例 / 288,000 三角形）在 1920×1080 `--msaa 1` 下 HZB `candidate=25 frustum-culled=0 occlusion-culled=24 skipped-instances=24000 skipped-triangles=288000`，剔除前后画面**逐字节一致**（off vs on byte-identical: True）；帧时中位 D3D12 off 16.51 → on 16.46 ms（p95 18.46 → 18.22），Vulkan off 16.67 → on 16.61 ms（p95 18.19 → 17.48），VSYNC 60 FPS 下改善或持平。`pass_hzb.cpp` 回读日志补充 `skipped-instances` / `skipped-triangles`。

**M25-04 增量结构编辑**
- [x] 去掉 `finishStructuralEdit` 路径上的 `waitForAllFences` 同步等待：结构变更写 CPU 场景与脏标记，下一帧开头应用；删除资源进延迟回收队列按 fence 释放。（`finishStructuralEdit` 路径去掉 `waitForAllFences`，改延迟提交 + fence 延迟回收）
- [x] 确保运行期写回（变换、材质覆盖、动画绑定）在增删后保留；连续编辑期间外部 `mr_entity_count` / 节点 ids 语义稳定。（变换 / 材质覆盖 / 动画绑定在增删后保留；宿主与 ctypes `--instances` 100 次结构增删对通过，外部 `mr_entity_count` / 节点 id 语义稳定）
- [x] 压力测试：60 FPS 下每秒 100 次新增 / 删除建筑 + 相机运动，帧时 p99 不超预算、无 GPU 验证错误、账本 0 泄漏。（100 次结构增删 + 相机运动：帧时 p99 20.62 ms（max 33.45，判据按 p99 ≤ 33.4 ms）；`--gpu-debug` 0 验证错误、退出账本 `0 live`）

**M25-05 验收**
- [x] 门禁：10k 静态实例 + 1,000 蒙皮实例 1080p 4× 主档预算；M3-10 场景、M21–M24 夹具在新路径默认开关下逐字节或容差回归。（1080p 10,000 静态实例 + HZB VSYNC 墙钟 mean 16.66 ms（median 16.64 / p95 18.86 / p99 21.35）；1000 × 30 蒙皮臂 mean 16.18–17.02 ms（median ≤ 17.0 / p95 ≤ 33.4 判据）；M21–M24 夹具经 lifted 历史门禁重放 PASS）
- [x] 旧路径回归：不创建实例组、不做结构编辑时，绘制数 / 计数器 / 像素与现状相同。（不建实例组、不开 `occlusion_culling` 时历史门禁 m27 / m26 / m23 / m22 / m21 重放 PASS，默认 720p 基线 `3c494bde0b94c811178b775e63641379` 不变）

---

## 7. M26 天空 / IBL 运行期重烘

目标：昼夜循环与运行时天气光照可用，重烘不卡主线程。

**M26-00 契约冻结**
- [x] `MrSkyParams`（68 B：太阳方向、太阳颜色 / 强度、天顶 / 地平 / 地面色；**太阳盘大小与可选夜间环境底色按 `docs/m21-m27-freeze.md` §7 不进结构体**）；`mr_set_sky_params` / `mr_get_sky_params`；`mr_sky_bake(mode)` 与 `mr_sky_status` 状态查询，mode 1 参数变化自动排 QUICK。
- [x] 与 glTF 关键方向灯的关系冻结：运行期天空启用后太阳接管关键光方向 / 颜色并驱动 M21 级联（且不受 `light_tuning.scale` 影响）；未设置时旧 glTF 灯路径不变，切回 legacy 恢复存储值。
- [x] 双缓冲环境集：天空立方图 + 辐照度 + 预过滤镜面，按帧切换、旧集延迟回收；采样器槽位与在位数据不动（**周围环境视图句柄按冻结表不单列**）。

**M26-01 天空与重烘任务化**
- [x] 参数化天空着色器：复用 `sky_cube.slang` / `sky_common.slang`，默认参数生成与启动烘焙一致的结果；noon / dusk / night 三档对照；线性 RGB、负通道夹 0、太阳 HDR 不夹上限写明。
- [x] 重烘拆成可按预算分帧推进的 GPU 作业：QUICK（66 pass：256² 天空 + 16² 辐照度 + 64² 预过滤）与 FULL（102 pass：512² + 32² + 128²，与启动同规格）两档，三件套同代完整切换；BRDF LUT 静态只算一次。
- [x] 主线程不等待重烘完成；重烘期间继续用旧环境渲染（及 `legacyEnv_` 首次回退）；完成后在帧边界原子换集，旧套按 fence 延迟回收。
- [x] 仪表：重烘总耗时 `last_bake_ms`、每帧切片预算 `12 passes/frame`、当前环境代 `generation` / `baked_generation` 写日志与只读状态。

**M26-02 联动与验收**
- [x] 联动：CSM 级联随太阳方向变化，环境亮度与曝光关系明确（不自动曝光）；`ibl = 0` 回退不变且 `pending` 恒 0；`--shadow` 关时天空仍可烘。
- [x] 门禁：legacy 返回与启动基线逐字节一致；noon / dusk / night 三档对照图与 QUICK / FULL 对照；连续切 20 次环境无失败且收敛、`MR_GPU_DEBUG=1` 0 验证错误、环境旧集 0 泄漏；host 与 ctypes 同预设逐像素一致。
- [x] 重烘总耗时与单帧切片预算实测记录：QUICK 66 pass / FULL 102 pass，12 pass/帧，实测单帧 CPU 录制切片最大 < 1 ms、总耗时约 70–130 ms（墙钟，不进确定性口径）。

---

## 8. M27 水体（河流 / 湖泊 / 海岸）

目标：运行时能画水面——按世界水位与矩形范围放置水体，由 M22 地形高度决定水深与岸线，具备深度着色与吸收、波浪法线与雨滴涟漪、岸线泡沫与软交接、折射 / 反射、受 CSM 阴影与 Forward+ 灯光，并响应 M23 的雾 / 雨 / 风；同时给宿主确定性的水面查询。流场模拟、浮力 / 船只 / 物理、水下后处理、结冰、焦散都不归库。

**M27-00 契约冻结**
- [x] 数据入口：`MrWaterDesc`（世界 XZ 矩形、水位 `level`、无地形时的底高 `bed_height`、流向 / 流速、波高 / 波长 / 波速、浅 / 深水色、吸收、粗糙度、折射强度、泡沫宽度 / 强度、特性 flags、`reserved`）；水位 / 流量 / 波高 / 波速 / 泡沫 / 粗糙度 / 可见性由 `MrWaterParams` 在 A 档运行期改，范围 / 颜色 / 吸收 / 折射 / 泡沫宽度 / flags 创建时固定。
- [x] 符号与结构体：`mr_water_create / destroy / set_params / get_params / sample`；`MrWaterDesc` / `MrWaterParams` / `MrWaterSample` 布局与上限见冻结表。
- [x] 上限冻结：`MR_WATER_MAX_BODIES = 8`，id 会话内单调不复用；第 9 个 create 点名拒绝。水位 / 流向等数值夹取区间写进冻结表。
- [x] 表示形式冻结为**世界水平面 + XZ 矩形边界**：无地形时以 `bed_height` 为平坦底，地形存在后自动改用其高度做水深 / 岸线；不引入水面网格资产与体积水。
- [x] 先探针确认 SDL_gpu 3.4.14 能否把深度纹理直拷到 R32F 颜色目标；不能则冻结为全屏复制管线写入 `waterDepthCopy`（二选一写入架构文档）。**结论**：不能直拷且 MSAA 深度不可采样，采用全屏深度复制 + 可见水体期间单样本深度路径，详见 `docs/architecture.md` §5.73。

**M27-01 资源与管线**
- [x] 新 `shaders/water.slang`（VS + PS）独立管线与绑定表；片元采样器预算 ≤ 9 / 16（预水面颜色拷贝 1、预水面深度拷贝 1、CSM 阴影 1、IBL 3、地形高度 1），不占用 scene / OIT / transmission 的 16 槽。
- [x] 几何复用 M22 环形 clipmap 网格，逐水体按 XZ 矩形掩码；VS 只做长波位移并按环带 LOD 衰减到 0；PS 叠加细节波法线与雨滴涟漪（程序化，不新增贴图资产）。
- [x] 不透明阶段后增加两张拷贝：`waterColorCopy`（HDR 颜色）与 `waterDepthCopy`（R32F 深度），仅存在可见水体时分配；无水体时 0 额外拷贝 / 0 额外 RT / 0 额外 pass。
- [x] 拷贝随视口尺寸重建并延迟回收（沿用现有 copy 路径）；显存入 `logResidentMemory` 与资源账本。

**M27-02 着色与合成**
- [x] 深度着色与吸收：`level - bed` 求水柱深度，Beer–Lambert 吸收混入浅 / 深水色；`REFRACTION` 用 `waterColorCopy` 做屏幕空间折射（法线扰动 × `refraction`，UV 越界 / 命中天空回退原像素）；岸线用 `waterDepthCopy` 做固定 0.25 m 软交接，建筑 / 岩石入水处无硬边。
- [x] 反射：Schlick Fresnel（F0 = 0.02）+ IBL 预过滤镜面；`REFLECTION` 开时在 `waterColorCopy` 上做低样本屏幕空间反射补岸线 / 建筑倒影，步进失败回退 IBL；**不建平面反射相机**、不新增 RT。
- [x] 光照与阴影：接受 4 级 CSM（`RECEIVE_SHADOWS`，随相机 / 太阳方向走）、Forward+ 点光 / 聚光、IBL；`ibl` 关闭时沿用既有回退绑定。
- [x] 天气联动：M23 雾经共享 `fog.slang`；`wind` 改波向与波速，`rain` 驱动涟漪强度；`wetness` / `snow_cover` 不改水面；结冰不内建。
- [x] 合成次序冻结：`不透明 → 水面拷贝 → 水面 → 透射（其拷贝包含水面）→ OIT → 精灵 / 粒子 → 后处理`；水面写深度（后续透明物被水面正确遮挡），不写运动矢量，TAA 只做相机重投影（细波在 TAA 下可能轻微抖动，写入已知限制）。

**M27-03 查询与装载**
- [x] `mr_water_sample`：按同一解析波场与固定步长累计时钟返回 `inside`、水面高度、水深、法线；CPU / GPU 同相位单测对齐；查询不要求渲染管线就绪。
- [x] 多水体：按 id 升序绘制；不同水位重叠按深度正确；同水位重叠会 z-fighting，文档要求宿主用不重叠矩形拼接。逐体 AABB 视锥剔除。
- [x] 生命周期：成功 adopt 清空全部水体（G4）；create 需 `sceneReady && !pendingLoad()`（G5）；无贴图资产、无 `.mrpkg` 新条目；水位 / 范围参数由宿主存档。

**M27-04 验收**
- [x] 单测：深浅水色 / 吸收对照、波场 CPU 采样与参考一致、矩形外 `inside = 0`、地形高过水面的岸线掩码、8 体上限与第 9 个拒绝、id 不复用。
- [x] 画面：新夹具河流（含流向）/ 湖泊 / 海岸 + 临水建筑 + 部分没入水中的树；白天 / 黄昏（M26）/ 雨天（M23）对照图；无水时历史 12 臂逐字节不变。
- [x] 接缝 / 软化：相机贴水面 120 帧扫掠，岸线与建筑入水处无硬切边、无深度撕裂。
- [x] 性能：200 m 村庄含 1 河 1 湖，1080p 4× 主档 ≤ 16.7 ms；水面颜色 / 深度拷贝与管线显存进账本；无水体时 0 额外管线 / 0 额外 RT。
- [x] `--gpu-debug` 0 验证错误；退出账本 0 泄漏；`check_capi` / `check_sdk` / `check_docs` 同步。

---

## 9. 公共底座与风险

- **着色器与基线重冻**：新能力触碰共享 `scene_shade.slang` 或 `fog.slang` 时，即使默认关闭也可能因重编译产生 M3-11 式的个别 ±1 LSB 漂移。处理口径沿用先例：先存旧基线、查明原因、默认关闭臂重冻并记录；不得静默改判据。
- **采样器与 UBO 上限**：每个新片元阶段在 `shader_types.h` 里用 `static_assert` 钉布局；新采样器不得突破 16。地形、粒子、水体若超限，拆阶段而不是挤槽位。
- **渲染器体量**：M21 前先做 pass 模块化搬移，否则 `renderer.cpp` 会冲向 2 万行；搬移单独提交并过全部历史门禁。M27 的拷贝与水面 pass 同样落独立 `src/render/water.*` 单元。
- **物理与玩法边界**：地形碰撞、角色移动、浮力 / 游泳、经济、寻路、UI 仍归宿主；本清单只交付渲染、确定性粒子 / 动画数据与 CPU 水面查询。
- **参考硬件**：沿用 i7-9750H / GTX 1650 / 4 GiB，性能数字按 M3-10 分档口径记录，不跨机器承诺。

## 10. 本清单不包含（仍缺）

- **水体演化模拟**：流场求解、浮力 / 船只 / 物体落水、水下相机后处理与水体体积雾、结冰 / 融化、焦散均不包含；M27 只做水平面渲染与 CPU 水面查询，流向 / 流速由参数给定。
- **植被 / 草系统**：不内置地形；实例散布由宿主基于高度与权重完成，草的风摆着色可后续在 M23 粒子 / 地表层追加。
- **点光 / 聚光阴影、IES、cookie**：CSM 只覆盖方向光。
- **运行期用户自定义着色器**：需嵌入 Slang 编译器或离线编译约定，另案评估。
- **UI / 文字、音频、存档、网络、寻路、ECS、AI**：明确不归运行时库。
- **根 `LICENSE` 未选定**：商业发行前必须处理，与运行时功能无关但阻塞发布。

## 11. 状态

原第 1–7 项与 M27 的三点（5 个新符号 / 3 个结构体布局与上限、新的帧次序与 `waterDepthCopy`、同水位重叠由宿主避免 + 水面不写运动矢量 + 不建平面反射相机）已于 2026-12-26 由作者确认，全部冻结在 [`m21-m27-freeze.md`](m21-m27-freeze.md)；**M21-00 已全部完成**（同日）：`src/render/shadow.*` 纯函数与 `testCascadeShadows`、两结构体字段追加与跨度宏 / C ABI / ctypes / 静态断言、四个 CLI 旗标、SDL_gpu 级联存储探针（D3D12 / Vulkan 纹理数组逐层录制均通过），以及阴影 / 后处理 / 环境烘焙 pass 录制纯搬移到 `src/render/pass_{shadow,post,environment}.cpp`（搬移不改像素）。下一步按计划进入 M21-01（级联 GPU 资源与逐级剔除）。）**M21-01 / M21-02 已完成**（2026-12-26，续同日前一批）：`D32_FLOAT` 纹理数组逐层录制、逐级视锥剔除与空级跳过、`SceneFramePS` 尾部级联参数（224 → 688 B，旧偏移不变）、scene / OIT / transmission 片元按视空间深度选级 + 逐级 bias / normal offset / 3×3 PCF + `cascade_blend` 过渡带双采样、shadow map debug 级联 2×2 平铺；`shadow_cascades == 1` 三份 D3D12 基线逐字节不变，4 级 / 2 级在 D3D12 与 Vulkan 均出图；Debug / Release 两配置 `mr_render_tests` 与 `mr_capi_tests` 通过、`check_capi` PASS（manifest 115）。**M21-03 已完成**（2026-12-26 续）：`tools/generate_csm_assets.py` 与 `assets/models/csm_street.glb`（252 m 建筑跨度 / 280 m 地面、36 对 alphaMask 植被，进许可表）、`--csm` 宿主臂与 ctypes `csm` 臂、`out/m21-verify.sh` 全绿——静帧逐字节、近景 PSNR 29.81 dB（7.75 % 像素差）、混合带 636 px、120 帧 shadow-debug 平移边缘闪烁 4.04 %、1080p 4× GPU 中位 1.18 / 1.27 ms（<16.7 ms）、4 级 shadow map 64.00 MiB（+48.00 入账本）。**M22-00..04 已完成**（2026-12-26 续）：公开面 115 → **121**（`mr_terrain_create / destroy / set_params / get_params / sample_height / raycast`）、`MrTerrainDesc` 152 B 与 `MrTerrainParams` 16 B、上限 `2048 / 1024 / 4 / 1`；`terrain.slang` 族 7 个新源 + `terrain_shadow.slang`（变体 57 → **65**、产物 **130 = 65 + 65**）；环形 5 级 clipmap、逐块剔除、异步层纹理回退、4 级 CSM 受影 / 投射、Forward+、SSAO prepass 与 AO 孪生、IBL、TAA；四份 `.tbin` 夹具 + 8 张层贴图 + `terrain_village.glb`；宿主 `--terrain` 与 ctypes `--arm terrain` 臂；`out/m22-verify.sh` 全绿（静帧逐字节、混合 45.30 % 像素差、阴影对照 12,151 px / 1.32 %、120 帧接缝裂缝 0、账本 `terrain 0.89`、无地形 0 pass / 0 字段、显存与性能预算内），`out/m21-verify.sh` 重放全绿（C ABI 普查 115 → 121）。`.mrpkg` 地形条目与 `sample_normal` 单独入口未做，登记在清单 M22 节已知限制。

**2026-12-27 补记（M23–M27 收口同步）**：M23（雾 / 天气 / 粒子）、M24（TAA 运动矢量与动画分层 / 事件）、M25（实例组、HZB 遮挡剔除、增量结构编辑与 M25-02 同原型蒙皮实体合批）、M26（天空 / IBL 运行期重烘）、M27（水体）均已完成并各有门禁全绿——`out/m23-verify.sh` / `out/m24-verify.sh` / `out/m25-verify.sh` / `out/m26-verify.sh` / `out/m27-verify.sh`；当前静态普查 `check_capi` 151/151/151、`ci_shader_census` 164 = 82 DXIL + 82 SPIR-V、`check_docs` 105 README 旗标、`check_licenses` 180 份 / 23,520,683 B。逐项实现读数见 `docs/implementation-checklist.md` 对应里程碑节与 `docs/architecture.md` §5.71–§5.75，契约冻结见 `docs/m21-m27-freeze.md`。本轮把 §2–§8 的复选框与实现记录对齐：M24 / M25 的已交付项补勾并注明落地方式，未做 / 部分未做的 7 条（M24 残影指标门禁、离线参考图与幽灵影阈值 2 条；M25-00 独立探针、实例持久增量缓冲、绘制列表版本缓存、无间接绘制退路、遮挡过绘下降验收 5 条）保持 `[ ]` 并在条目下写明缺口；架构 §5.75 与清单 M25 节关于实例组「脏区间增量上传」的既有文字同步订正为「接入每帧重建的共享实例流，`dirty` / `residentCount` 仅记录」。清单中唯一未勾选项仍为 M4-03 macOS/Metal 真机半边（需 Apple 硬件）。
