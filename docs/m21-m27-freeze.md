# M21–M27 实施前冻结表（2026-12-26）

> 状态：**作者已确认（2026-12-26）**——151 符号 / 17 新结构体 / 上限数值，以及 M27 的 pass 次序、同水位重叠、TAA 边界三点均接受。上游清单见 [`runtime-gap-plan-2026-12-26.md`](runtime-gap-plan-2026-12-26.md)；作者已确认六项按 **M21 → M22 → M23 → M26 → M24 → M25** 推进，并于同日追加**水体为 M27**（推荐顺序 M21 → M22 → M23 → M26 → M27 → M24 → M25），本表把公开面、布局、档位、上限与验收分母冻结。
>
> **实施状态（2026-12-26）**：M21-00 **已完成**——① `src/render/shadow.*` 纯函数（分段方案 / 切片包围球 / texel snap / 逐级光矩阵 / legacy AABB 单图拟合）与 `testCascadeShadows`；② `MrShadowParams` 追加 `cascade_lambda` / `cascade_max_distance` / `cascade_blend`（`MR_SHADOW_PARAMS_CASCADE_SIZE` 40 B）、`MrSceneResourceParams` 追加 `shadow_cascades`（`MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE` 24 B），C ABI set/get 按 size 分支、`abi_ctypes.py` 镜像、`test_capi.c` 静态断言同步；③ CLI 四个旗标 `--shadow-cascades` / `--cascade-lambda` / `--cascade-distance` / `--cascade-blend` 接入 `RendererConfig`；④ 级联存储探针：SDL_gpu 3.4.14 在 D3D12 / Vulkan 两后端均支持 `SDL_GPU_TEXTURETYPE_2D_ARRAY` 逐层录制颜色 / 深度并采样（各 8/8 PASS，含 debug 层），M21-01 定为纹理数组而非图集；⑤ pass 录制模块化纯搬移：`src/render/pass_shadow.cpp` / `pass_post.cpp` / `pass_environment.cpp` + `pass_common.h`（`renderer.cpp` 13,984 → 13,316 行），三份 D3D12 基线截图（默认 / shadow map debug / TAA）搬移前后逐字节一致。公开符号仍 115。**M21-01 / M21-02 已完成（2026-12-26 续）**：① 阴影图在 `shadow_cascades > 1` 时改为 `SDL_GPU_TEXTURETYPE_2D_ARRAY`（`D32_FLOAT`，层数 = 级联数，`depthTarget.layer` 逐层录制；4 级 2048² 记 64.00 MiB 入 `logResidentMemory`），`shadow_cascades == 1` 仍为单张旧路径；② `Renderer::updateShadowCascadeData` 每帧按相机视锥调用 `shadow::buildCascades` 计算级联并写 `SceneFramePS` 尾部级联块（224 → 688 B，旧字段偏移不变），逐级 `Frustum` 剔除、空级跳过、全空不录 pass；③ `pass_shadow.cpp` 逐层录制并复用 shadow 变体与 alphaMask；④ `scene_shade.slang` / `transmission.slang` 改为 `Texture2DArray` / `Sampler2DArray`（不新增采样器槽），片元按视空间深度选级、逐级 bias/normal offset/3×3 PCF、`cascade_blend` 过渡带双采样（空级返回 1.0）；⑤ `shadowmap_debug.slang` 在 >1 级时按 2×2 平铺各层；⑥ 验证：`shadow_cascades == 1` 默认 / shadow map debug / `--msaa 1 --taa` 三份 D3D12 基线逐字节不变，4 级 / 2 级 / `cascade-lambda 1` / `cascade-blend 0.2` 在 D3D12 与 Vulkan 均 exit 0 且日志与显存账本相符，Debug 与 Release 两配置 `mr_render_tests`（含新增逐级剔除视锥断言）/ `mr_capi_tests` 通过、`check_capi` PASS（manifest=115）。**M21-03 已完成（2026-12-26 续）**：① 夹具 `assets/models/csm_street.glb`（`tools/generate_csm_assets.py`，45,188 B，md5 `b0588136ca0d0436ff4b3bc0fedde107`，146 节点 / 145 图元 / 40 建筑 / 36 对 alphaMask 植被 / 1,474 三角形，建筑跨度 252 m、地面进深 280 m）进许可表（157 份 / 21,190,800 B）；② 宿主 `--csm` 臂与 ctypes `--arm csm` 臂（40 B / 24 B 镜像、10 条拒绝、夹取 0/0/0.5、V0 尾保护、单图 / 四图 / 混合关 / 恢复截图、120 帧 shadow-debug 平移）；③ `out/m21-verify.sh` 全绿（末行 `M21-03 verify: PASS`）：`check_capi` 115、Debug/Release 两配置测试、D3D12 两臂与 Vulkan API 臂、宿主与 ctypes 六张静帧逐字节一致、恢复后单图 == 初始单图、近景单/四 PSNR 29.81 dB（7.75 % 像素差）、混合开关 636 px（0.069 %）、120 帧平移阴影边缘闪烁 48,803 / 1,207,464（4.04 %，帧占比 0.045 %）、1080p 4× GPU 中位单图 1.27 ms / 四图 1.18 ms（≤16.7 ms）、shadow map 16.00 → 64.00 MiB（+48.00）。**M22-00..04 已完成（2026-12-26 续）**：① 公开面 115 → **121**（`mr_terrain_create` / `mr_terrain_destroy` / `mr_terrain_set_params` / `mr_terrain_get_params` / `mr_terrain_sample_height` / `mr_terrain_raycast`，追加在末尾）、`MrTerrainDesc`（152 B，`_V0` 覆全字段）与 `MrTerrainParams`（16 B），上限 `MR_TERRAIN_MAX_HEIGHT = 2048u` / `MR_TERRAIN_MAX_SPLAT = 1024u` / `MR_TERRAIN_MAX_LAYERS = 4u` / `MR_TERRAIN_MAX_COUNT = 1u`；② 独立地形管线：`shaders/include/terrain_common.slang` + `terrain.slang`（VS 高度纹理采样 + 5 级环形 clipmap 形变，PS 四层 splat 混合 + 逐层 PBR，片元 14 / 16 采样器）、`terrain_shadow.slang`、`terrain_ao.slang` / `terrain_fp.slang` / `terrain_fp_ao.slang` / `terrain_prepass.slang`，7 个新源、8 个新变体（变体 57 → **65**、产物 130 = **65 DXIL + 65 SPIR-V**）；③ `src/render/terrain.{h,cpp}` / `terrain_runtime.h` / `pass_terrain.cpp`：高度 CPU 副本双线性采样与射线求交、层纹理异步解码失败保留中性回退且 create 仍 `MR_OK`、成功 adopt 清空地形（G4）、create 需 `sceneReady && !pendingLoad()`（G5）、同时至多 1 个地形（第 2 个点名拒绝）、id 单调不复用；④ 接入 4 级 CSM（受影 + 投射）、Forward+ 点光 / 聚光、SSAO 预渲染与 AO 孪生、IBL、TAA 相机重投影；⑤ 夹具 `tools/generate_terrain_assets.py` 产出四份 `assets/terrain/terrain_{flat,steep,blended,mountain}.tbin`（201×201 高度 + 256×256 splat + 4 层参数，各 423,820 B）、8 张 `assets/textures/terrain_{grass,rock,sand,snow}_{albedo,normal}.png` 与 `assets/models/terrain_village.glb`（56,532 B，20 建筑 / 100 村民 / 120 树 / 13 灯 / 4,644 三角形），进许可表；⑥ CLI **0 新旗标**（84 不变），宿主臂 `sample/api/host.c --terrain`、ctypes 臂 `--arm terrain`（选项 24 → 25）；⑦ 门禁 `out/m22-verify.sh` 全绿（末行 `M22-03 verify: PASS`）：四夹具确定性、`check_capi` 121、`check_licenses` 0 失败（170 文件 / 22,986,980 B）、着色器普查 `manifest=130 dxil=65 spv=65 variants=65`、Debug / Release 两配置 `mr_render_tests` + `mr_capi_tests`、D3D12 宿主与 ctypes 9 张静帧逐字节一致、零权重 == 显式 layer0 且 != 四层混合（45.30 % 像素差）、flat != steep、地形阴影开关对照混合 50,748 px / 山地 12,151 px（1.32 %）、120 帧隐藏场景接缝扫掠裂缝像素 0（host / ctypes 均 0、最差 PSNR 76.87 dB）、1080p 4× 村庄基准无地形 GPU 中位 0.68 ms 且带地形开发期实测 2.99 ms（均 ≤16.7 ms）、地形账本 `terrain 0.89` MiB 进 `logResidentMemory`、无地形 0 `Terrain created` / 无 `terrain` 字段；⑧ 历史门禁 `out/m21-verify.sh` 重放全绿（只把被 M22 追加抬高的 C ABI 普查 115 重钉为 121，渲染 / 像素 / 基准断言原样）。 **M23 已完成（2026-12-26 续）**：① 公开符号 121 → **130**（9 个末尾追加），新增 `MrFogParams` 44 B / `MrWeatherParams` 28 B / `MrParticleEmitterDesc` 144 B / `MrParticleStats` 24 B，`_V0` 覆全字段；② `src/render/particle.{h,cpp}` CPU 确定性模拟（16384/emitter、65536 total、64 emitters、id 单调不复用、adopt 清空发射器并保留全局旋钮、固定步在已注册系统 step 之后与 `advanceAnimation` 之前推进、legacy 用钳制帧 dt）；③ `shaders/include/fog.slang` 与 `shaders/particle.slang`（变体 65 → **67**、产物 130 → **134 = 67 DXIL + 67 SPIR-V**），scene / OIT / transmission / terrain / sky / particle 统一雾求值、`wetness` / `snow_cover` 表面响应、公告板 / 速度拉伸 / 图集 / 软粒子深度淡出 / 加色 / Alpha / 受光与 Alpha 远到近排序，以及无状态相机空间 GPU 雨 / 雪降水；④ 粒子层在 OIT 合成之后、Bloom 之前以预乘方式合成，不写运动矢量、不入 TAA 历史，零发射器 / 零降水时零目标分配、零上传、零绘制；⑤ CLI **+13 旗标（84 → 97）**、`--debug-view fog` 仅 CLI、`tools/generate_m23_assets.py` 五张 128×128 RGBA8 粒子图集进许可表（175 文件 / 23,043,327 B）；⑥ 宿主 `--fog-particles`、ctypes `fog-particles`、`out/m23-verify.sh`、同 seed 捕捉逐字节一致、16k 与 0 粒子首帧对账、雾 / 雨雪截图、关闭时默认像素 `3c494bde0b94c811178b775e63641379` 不变。 **M26 已完成（2026-12-26 续）**：① 公开符号 130 → **134**（末尾追加 `mr_set_sky_params` / `mr_get_sky_params`、`mr_sky_bake`、`mr_sky_status`），新增 `MrSkyParams` 68 B 与 `MrSkyStatus` 20 B，`_V0` 覆全字段；② `EnvironmentSet` 双缓冲（天空立方图 + 辐照度 + 预过滤）与 `legacyEnv_` 回退，`releaseIblResources()` 只释放 IBL 半边、`--no-ibl` 场景重载不再断天空采样；③ 复用 `sky_cube.slang` / `sky_common.slang`，`makeSkyCubeUniforms()` 按 legacy / runtime 填 96 B uniform，产物仍 134 = 67 + 67、CLI 仍 97 个旗标；④ mode 1 运行时太阳接管关键方向光与 M21 CSM（`updateShadowMatrix(false)`），不受 `light_tuning.scale` 作用，mode 0 恢复 glTF 灯与启动环境；⑤ QUICK 66 pass / FULL 102 pass，固定 12 pass/帧按帧切片 + fence 延迟回收、帧边界原子换集，BRDF LUT 静态只算一次，`ibl = 0` 时 36 pass 天空专用且 `status.pending` 恒为 0；⑥ 宿主 `--sky`、ctypes `sky`、`out/m26-verify.sh`、`MR_GPU_DEBUG=1` 设备校验开关，legacy 返回逐字节一致、host 与 ctypes 同预设逐像素一致、4 级 CSM 随太阳方向变化、`--no-ibl` 回归与历史门禁重放全绿。

## 0. 基线读数（2026-12-26 实测）

| 项 | 现值 |
|---|---|
| 公开 C 符号（`MR_CAPI_SYMBOLS` / `include/mr/mr.h`） | **134**（M26 后；M23 为 130、M22 为 121、M21 冻结时为 115） |
| `include/mr/mr.h` | 124,897 B，2,619 行，纯 ASCII；M23 追加 4 结构体 + 9 入口，M26 追加 2 结构体 + 4 入口（size-first 不变） |
| 结构体 size-first 规则 | `MrDesc` 起逐代 `_V0_SIZE` 追加，字段只追加不改序 |
| 参数档位 | 现行三档：A 帧内安全 / B 受控重建 / C 禁帧内；**一个结构体不得混档** |
| 着色器 | 56 个 `.slang` 文件、67 次 `mr_add_shader_variant` 注册（134 产物 = 67 DXIL + 67 SPIR-V） |
| CTest 注册（`add_test(`） | 8 条 |
| `sample/app` 唯一 CLI 旗标 | **97** 个（README 表口径，不含 `--help`；M23 +13，M22 为 84） |
| `tests/test_capi.c` `_Static_assert` | 75 处（M23 72 + M26 3） |
| `tools/abi_ctypes.py` `--arm` 选项 | 27 个（含 `csm`、`terrain`、`fog-particles`、`sky`） |

本轮计划把它抬到：公开符号 **151**（M21–M26 的 31 个 + M27 的 5 个）、新增命名结构体 **17 个**、修改已有结构体 **3 个**（只追加字段与跨度宏）、新增着色器源文件 **5 个 + 1 个 include**、新增门禁脚本 `out/m21-verify.sh` … `out/m27-verify.sh` 共 **7 份**、`--arm` 23 → 30、CLI 81 → 106。

## 1. 全局冻结决定

| # | 事项 | 冻结答案 |
|---|---|---|
| G1 | 默认关闭与像素中立 | 六项全部 opt-in；关闭 / 默认值时历史门禁逐字节不变（沿用 `--taa`、`--ssao`、`--material-tier` 先例）。新能力各自建立新基线，不覆盖旧基线。 |
| G2 | 结构体写法 | 全部新结构体首字段 `uint32_t size`；提供 `*_V0_SIZE`（经 `MR_FIELD_SPAN` 派生）与 `*_INIT`；只追加、不改已有字段顺序与语义。已有结构体追加字段时保留旧 `_V0_SIZE`，新增独立跨度宏。 |
| G3 | 新对象身份 | 地形、水体、实例组、粒子发射器一律用 **`uint32_t` 会话内单调递增、永不复用的 id**（从 1 起；0 不接受），不用裸指针句柄。未知 / 已失效 id 返回 `MR_ERR_INVALID_ARGUMENT` 并写入原因。 |
| G4 | 场景装载生命周期 | 任一次**成功 adopt**（`mr_load_model` 完成、`mr_world_load_add/remove` 重合并完成）清空：全部地形、水体、实例组、粒子发射器、clip 事件表；实体动画层随实体表消失。**全局旋钮跨装载保留**：雾 / 天气 / TAA / 天空参数、阴影级联参数保持请求值。失败装载不改旧场景，也不清对象。 |
| G5 | 创建窗口 | 地形、水体、实例组、粒子发射器、clip 事件注册只在 `sceneReady && !pendingLoad()` 时接受，否则 `MR_ERR_UNAVAILABLE`；销毁与查询、参数旋钮不要求场景就绪（空句柄另拒）。 |
| G6 | 数值校验统一口径 | 新参数组：所有 float 必须有限，非有限整组拒绝 `MR_ERR_INVALID_ARGUMENT` 且不落任何字段；区间越界按各表「夹取 / 拒绝」列执行；未知枚举 / 未知 flag 位整组拒绝。整组要么全落、要么全不落。 |
| G7 | 对象上限 —— 超限拒绝 | 所有硬上限都必须在写入或创建前拒绝并点名；不得静默截断数组或悄悄少画实例。 |
| G8 | 运行期编译器 | **不引入**。六项全部使用构建期编译的内置着色器；不导出运行期 Slang 编辑接口。 |
| G9 | 新入口的错误通道 | 沿用 `capi.cpp` 的 `remember` / `logFailureVerdict` / `resultForFailure` 与逐入口 try/catch；新入口不新造 `MrResult` 码；「后端无此路径」（如 M25 遮挡探针失败）用 `MR_ERR_UNAVAILABLE`。 |
| G10 | 档位不混 | 已有 A 档 `MrShadowParams` 只追加纯 uniform 字段；改变显存 / 管线集合的级联数放进 B 档 `MrSceneResourceParams`；遮挡剔除开关进 B 档 `MrPassToggleParams`。新参数组按表标档。 |
| G11 | 线程与确定性 | 所有入口单线程（调用线程）；GPU 写入只在帧路径。确定性只承诺：同一二进制、同一机器、同一输入序列与同一参数 / seed 下可复现；跨平台 / 跨驱动逐位与异步装载完成时机不承诺。 |
| G12 | 文档与工具同步 | 每批提交必须同步 `docs/architecture.md` 机制节、`docs/implementation-checklist.md` 验收节、`README.md` 已知限制；新增 flag 进 README CLI 表；新增着色器进 `CMakeLists.txt` 与 `tools/ci_shader_census.py`；新增符号 / 结构体进 `MR_CAPI_SYMBOLS`、`tools/check_capi.py`、`tools/abi_ctypes.py`、`tests/test_capi.c`；验收前跑 `check_docs` / `check_capi` / `check_sdk`。 |

## 2. M21 方向光级联阴影

**符号增量：0。** 公开面变化只有两处已有结构体追加字段。

### 2.1 结构体改动

**`MrShadowParams`（档 A，`mr_set_shadow_params` / `mr_get_shadow_params` 沿用）**：旧 `MR_SHADOW_PARAMS_V0_SIZE` 28 B（止于 `pcf_radius`）不动；追加 3 个 uniform 字段，`sizeof == 40`，新增 `MR_SHADOW_PARAMS_CASCADE_SIZE`（止于 `cascade_blend`，40 B）。

| 字段 | 偏移 | 类型 | 默认 | 范围与语义 |
|---|---:|---|---|---|
| `cascade_lambda` | 28 | float | 0.5 | 夹取 `[0, 1]`；0 = 均匀切分，1 = 对数切分，中间为混合分割（对数 / 均匀线性插值）。仅级联数 > 1 生效 |
| `cascade_max_distance` | 32 | float | 0 | 夹取 `≥ 0`；0 = 采用相机远平面；>0 时以该世界距离为最远级联终点，并按 `max_distance / far` 截断后续分割 |
| `cascade_blend` | 36 | float | 0 | 夹取 `[0, 0.5]`；相邻级联重叠带占该级距的比例；0 = 硬切换（保旧行为）；混合带内按视深线性过渡 |

宿主以 `V0_SIZE` 调用时，三个新字段保持原值不变（set），get 只写旧字段；以 `CASCADE_SIZE` 调用时按上表整组生效。`MR_SHADOW_PARAMS_INIT` 的 `size` 随 `sizeof(MrShadowParams)` 变为 40 B、三个新字段填 0（lambda 0 = 均匀切分）；从未写过新字段时内部初始 lambda 取 0.5。

**`MrSceneResourceParams`（档 B-1，装载尾生效，`mr_set_scene_resource_params` / `mr_get_scene_resource_params` 沿用）**：旧 `MR_SCENE_RESOURCE_PARAMS_V0_SIZE` 20 B（止于 `shadow_map_size`）不动；追加 `uint32_t shadow_cascades`（偏移 20，`sizeof == 24`），新增 `MR_SCENE_RESOURCE_PARAMS_CASCADE_SIZE`。

| 字段 | 默认 | 范围与语义 |
|---|---|---|
| `shadow_cascades` | 1 | 存储原值，使用时夹取 `1..4`（0 / 越界按边界落地）；=1 时阴影采样与绘制走原单图路径，保证默认逐字节一致 |

### 2.2 行为冻结

- 级联数只决定阴影资源层数（纹理数组或图集探针在 M21-01 先测，二选一写入架构文档）；1..4 级上限 `MR_SHADOW_MAX_CASCADES = 4u`；默认每级 `shadow_map_size`，显存记账进 `logResidentMemory` 与资源账本。
- 每级按相机视锥切片拟合光源正交视锥并做 texel snapping；相机平移时静态场景阴影边缘不抖动。空级跳过录制。
- 采样在全部片元族（scene / OIT / transmission / AO 孪生 / 后续地形）共用：按视空间深度选级、逐级 bias 与 normal offset、3×3 PCF、`cascade_blend` 带内双采样；不新增采样器槽（级联数组 / 图集仍占原阴影采样器 1 个）。
- 阴影 debug / shadow map debug 视图扩展为逐级可视化；开启 `shadow_map_debug` 时仍按旧规则连带关闭透射。
- 只覆盖方向光；点光 / 聚光阴影不在本档。

### 2.3 验收口径

- 单测：分割连续无重叠、级联矩阵落在视锥切片内、texel snapping 对相机平移不变；`shadow_cascades = 1` 与现基线逐字节相同。
- 新夹具：≥200 m 进深街区 + alphaMask 植被；门禁 `out/m21-verify.sh`，宿主臂 `--csm`，ctypes 臂 `csm`。
- 像素：近景与旧单图一致；级联边界带无可见接缝；120 帧相机平移阴影边缘闪烁像素低于阈值。
- 性能：1080p 4× 参考机主档 GPU 中位仍在 M3-10 的 16.7 ms 预算内；4 级默认显存增量进账本。

> 验收状态（2026-12-26）：以上四项由 `out/m21-verify.sh` 全绿背书（末行 `M21-03 verify: PASS`，读数见顶部实施状态与 `docs/implementation-checklist.md` M21-03 节）。近景一致性按 7.75 % 像素改动 / PSNR 29.81 dB、闪烁按 edge-ratio 4.04 % 与 frame-ratio 0.045 % 记录；级联边界带无可见接缝由 `far-four` 对照图与混合开关 636 px（0.069 %）窄带差值背书。

## 3. M22 地形与溅射材质

**符号增量：6。** 公开符号 115 → 121（追加在末尾）。

| 符号 | 签名 | 说明 |
|---|---|---|
| `mr_terrain_create` | `(MrRenderer*, const MrTerrainDesc*, uint32_t* out_terrain)` | 复制高度、splat 与图层路径；同步校验；返回 id；纹理异步解码 |
| `mr_terrain_destroy` | `(MrRenderer*, uint32_t terrain)` | 失效 id 拒绝；销毁不等待在飞帧 |
| `mr_terrain_set_params` | `(MrRenderer*, uint32_t terrain, const MrTerrainParams*)` | 档 A，下一帧生效 |
| `mr_terrain_get_params` | `(MrRenderer*, uint32_t terrain, MrTerrainParams*)` | 按声明 size 回写 |
| `mr_terrain_sample_height` | `(MrRenderer*, uint32_t terrain, float x, float z, float* out_height)` | 双线性地表高度；越界 `MR_ERR_INVALID_ARGUMENT` 且不写输出 |
| `mr_terrain_raycast` | `(MrRenderer*, uint32_t terrain, const MrRay* ray, MrRayHit* out_hit)` | 地形射线求交；复用 `MrRay` / `MrRayHit` |

### 3.1 结构体

**`MrTerrainDesc`（152 B，`_V0` 覆盖全字段）**：

| 字段 | 偏移 | 类型 | 约束 |
|---|---:|---|---|
| `size` | 0 | uint32 | `≥ MR_TERRAIN_DESC_V0_SIZE` |
| `height_width` / `height_height` | 4 / 8 | uint32 | 各 `2..2048`，乘积 `≤ 2048×2048`；行主序，X 最快 |
| `splat_width` / `splat_height` | 12 / 16 | uint32 | 各 `1..1024`；RGBA8 权重，X 最快；和 ≤ 0 时回退第 0 层 |
| `layer_count` | 20 | uint32 | `1..4` |
| `reserved` | 24 | uint32 | 必须 0，非 0 拒绝 |
| `spacing` | 28 | float | 有限且 `> 0`（米）；世界范围 = `(width-1)*spacing` × `(height-1)*spacing` |
| `origin_x` / `origin_z` | 32 / 36 | float | 有限；样本 (0,0) 的世界 XZ |
| `heights` | 40 | `const float*` | 必填；`height_width*height_height` 个有限值，世界单位米（+Y）；调用内复制 |
| `splat_rgba` | 48 | `const uint8_t*` | 必填；`splat_width*splat_height*4` 字节；调用内复制 |
| `layer_albedo[4]` | 56 | `const char*[4]` | 前 `layer_count` 项必填非空；既有资产 / 包路径解析规则 |
| `layer_normal[4]` | 88 | `const char*[4]` | 可为 NULL（无切线空间法线贴图）；非空则按切线空间法线解码 |
| `layer_tiling[4]` | 120 | `float[4]` | 有限且 `> 0`；按世界 XZ / tiling 重复采样 |
| `layer_roughness[4]` | 136 | `float[4]` | 夹取 `[0, 1]`；无粗糙度贴图时逐层标量粗糙度 |

`MR_TERRAIN_MAX_HEIGHT = 2048u`、`MR_TERRAIN_MAX_SPLAT = 1024u`、`MR_TERRAIN_MAX_LAYERS = 4u`、`MR_TERRAIN_MAX_COUNT = 1u`（v1 每 renderer 同时至多 1 个地形，第二次 create 拒绝）。高度 CPU 副本保留用于采样与射线；GPU 高度纹理 R32F、splat RGBA8。

> M22-04 落地注（2026-12-28）：冻结表以 152 B `_V0` 为基线；`MrTerrainDesc` 在不移动 v0 字段的前提下于尾部追加 `pack_id` / `pack_reserved` / `pack_entry`（`MR_TERRAIN_DESC_PACK_SIZE = 168`）作为可选 `.mrpkg` 包源（`pack_entry` 指向包内 `MTR1` 数据条目，`layer_albedo` / `layer_normal` 给同包数据条目名）。符号仍 6 个（总计 151 不变），不新增 CLI 旗标，结构体仍 17 个。详见架构 §5.70 与清单 M22 节。

**`MrTerrainParams`（16 B，档 A）**：`size` 0、`visible` 4（非 0 真，创建默认 1）、`cast_shadows` 8（非 0 真，创建默认 1）、`lod_bias` 12（float，有限，夹取 `[-4, 4]`，正值偏细）。`MR_TERRAIN_PARAMS_V0_SIZE = 16`。

### 3.2 行为与资源冻结

- 地形独立管线 `terrain.slang`（VS 从高度纹理采样 + 环形 clipmap LOD 形变，PS 做 splat 混合与逐层 PBR），以及深度 `terrain_shadow.slang`；不占用 scene / OIT / transmission 的 16 采样器槽。
- 地形片元采样器固定预算：4 层 albedo + 4 层 normal（最多 8）+ splat 1 + 高度 1 + 阴影 1 + IBL 3 = **14 / 16**，余 2 槽留扩展；不得超 16。
- LOD：推荐并冻结为**固定网格环形 clipmap + 顶点高度采样 + 级间形变**；每块包围盒视锥剔除；地形与场景同投影 / 同近远平面，接缝由形变带保证无裂缝。
- 接入：4 级 CSM（受影 + 投射）、Forward+ 点光 / 聚光、SSAO（地形进 prepass）、TAA（相机重投影，无逐物体运动）、M23 雾与湿润 / 积雪。
- 纹理异步：create 返回后先以中性回退绘制，解码完成自动替换；解码失败按既有无资产警告语义记录并保留回退（不使 create 失败）；层法线为 NULL 时按几何法线。
- 射线：与 `mr_query_ray` 相同的方向与 `t` 约定（方向先归一化）；命中写 `hit=1`、`t`、`position`、地形法线、`uv` 为 splat 归一化 UV、`barycentric={0,0}`，`entity_id=MR_ENTITY_ID_NONE`、`entity_index/primitive/triangle=UINT32_MAX`；未命中按 `MrRayHit` 既有清零 + 哨兵口径。
- 宿主物理：库内不建碰撞体；宿主持有高度数组或经 `sample_height` 生成 Jolt 高度场。

**M22 验收**：新夹具四种地形（平 / 陡 / 混合 / 山地）；门禁 `out/m22-verify.sh`，宿主臂 `--terrain`，ctypes 臂 `terrain`；接缝 120 帧扫掠裂缝像素 0；四层混合对照图；glTF 建筑落地贴合；200 m 村庄主档 ≤16.7 ms；关闭（无地形）时历史门禁逐字节不变。

> 验收状态（2026-12-26）：以上各项由 `out/m22-verify.sh` 全绿背书（末行 `M22-03 verify: PASS`，读数见顶部实施状态与 `docs/implementation-checklist.md` M22 节）。接缝按隐藏全部场景实体后 120 帧扫掠裂缝像素 0（sky 分类器 upper sky 27,648,000 px 反证分类有效）；建筑落地贴合按 `terrain_village.glb` 建筑底高取 `terrain_corner_min(x, z, w, d) - 0.15`（多角点最小值 −0.15 m，混合夹具）经四夹具对照图与地形高度采样单测确认；四层混合按 45.30 % 像素差与 zero == layer0 对照背书。

## 4. M23 雾 / 天气与粒子

**符号增量：9。** 公开符号 121 → 130。

| 符号 | 签名 | 档 / 说明 |
|---|---|---|
| `mr_set_fog_params` / `mr_get_fog_params` | `(MrRenderer*, const MrFogParams*)` / `(..., MrFogParams*)` | A，下一帧生效 |
| `mr_set_weather_params` / `mr_get_weather_params` | `(MrRenderer*, const MrWeatherParams*)` / `(..., MrWeatherParams*)` | A，下一帧生效 |
| `mr_particle_emitter_create` | `(MrRenderer*, const MrParticleEmitterDesc*, uint32_t* out_emitter)` | 创建发射器，返回 id |
| `mr_particle_emitter_set_params` | `(MrRenderer*, uint32_t emitter, const MrParticleEmitterDesc*)` | 更新发射器；`max_particles` 创建后不可改，改动则整组拒绝 |
| `mr_particle_emitter_destroy` | `(MrRenderer*, uint32_t emitter)` | 释放发射器与在飞粒子 |
| `mr_particle_emit` | `(MrRenderer*, uint32_t emitter, uint32_t count)` | 立即追加一次爆发（受池上限约束） |
| `mr_particle_stats` | `(MrRenderer*, MrParticleStats*)` | 只读统计，按声明 size 回写 |

### 4.1 结构体

**`MrFogParams`（44 B，`_V0` 全字段，档 A）**

| 字段 | 偏移 | 类型 | 默认 | 规则 |
|---|---:|---|---|---|
| `mode` | 4 | uint32 | 0 | `0=off`、`1=exp`、`2=exp2`、`3=height`；其它值拒绝；0 时整组公式恒等为零 |
| `density` | 8 | float | 0 | 夹取 `≥ 0`；exp / exp2 消光系数，height 为基准高度密度 |
| `height_falloff` | 12 | float | 0 | 夹取 `≥ 0`（1/m）；仅 height 模式 |
| `base_height` | 16 | float | 0 | 世界 Y 基准高度 |
| `start_distance` | 20 | float | 0 | 夹取 `≥ 0`；此前无雾 |
| `max_opacity` | 24 | float | 0 | 夹取 `[0, 1]`；雾浓度上限 |
| `color` | 28 | float[3] | 0 | 线性 RGB；负值夹为 0 |
| `sun_scatter` | 40 | float | 0 | 夹取 `[0, 1]`；前向太阳散射强度 |

**`MrWeatherParams`（28 B，`_V0` 全字段，档 A）**：`size` 0、`wind_x` 4、`wind_z` 8（有限，m/s，无上限）、`wetness` 12、`snow_cover` 16、`rain` 20、`snow` 24（四者夹取 `[0, 1]`；默认全 0）。`weather` 的 `rain` / `snow` 驱动内置降水渲染；`wind` 同时作为 emitter 粒子拖曳参考风速。

**`MrParticleEmitterDesc`（144 B，`_V0` 全字段）**：偏移 132 的 4 B 为显式 `reserved`（必须 0）；`texture_path` 在 136（8 B 指针）。

| 字段 | 偏移 | 类型 | 规则 |
|---|---:|---|---|
| `flags` | 4 | uint32 | 仅接受 `ADDITIVE=1<<0`、`LIT=1<<1`、`STRETCH=1<<2`、`SOFT=1<<3`、`DISABLED=1<<4`；未知位拒绝 |
| `max_particles` | 8 | uint32 | 创建必填 `1..16384`；set 时不同值整组拒绝 |
| `atlas_columns` / `atlas_rows` | 12 / 16 | uint32 | 各 `1..16`；图集网格，帧按粒子 id 哈希选格 |
| `position` | 20 | float[3] | 世界空间发射点；有限 |
| `direction` | 32 | float[3] | 发射主方向；有限且长度 `> 1e-4`，内部归一化 |
| `spread` | 44 | float | 半锥角弧度，夹取 `[0, π]` |
| `rate` | 48 | float | 持续发射率（个/秒），夹取 `≥ 0` |
| `lifetime_min` / `lifetime_max` | 52 / 56 | float | 秒；均 `> 0` 且 `min ≤ max`，否则拒绝 |
| `size_start` / `size_end` | 60 / 64 | float | 世界单位边长，`≥ 0`；按寿命线性插值 |
| `velocity_min` / `velocity_max` | 68 / 72 | float | m/s；`≥ 0` 且 `min ≤ max`，否则拒绝 |
| `gravity` | 76 | float[3] | 世界加速度（m/s²，+Y 向上） |
| `drag` | 88 | float | `≥ 0`（1/s）；速度相对风场按 `-drag*(v - wind)` 衰减 |
| `rotation_min` / `rotation_max` | 92 / 96 | float | 弧度；`min ≤ max`，否则拒绝 |
| `color_start` / `color_end` | 100 / 116 | float[4] | 线性 RGBA，按寿命线性插值；负值夹 0 |
| `reserved` | 132 | uint32 | 必须 0 |
| `texture_path` | 136 | `const char*` | 必填非空；路径解析与异步失败语义同精灵贴图（失败保留回退，不使 create 失败） |

上限：`MR_PARTICLE_MAX_PER_EMITTER = 16384u`、`MR_PARTICLE_MAX_TOTAL = 65536u`（所有存活发射器的 `max_particles` 预留之和 ≤ 65536，超限 create / set 拒绝）、`MR_PARTICLE_MAX_EMITTERS = 64u`。

**`MrParticleStats`（24 B，只读）**：`size` 0、`emitters` 4、`active_particles` 8、`max_particles` 12（当前全局预留上限，= 各发射器 `max_particles` 之和）、`dropped_spawns` 16（`uint64_t`，自 create 起累计，跨装载重置为 0）。

### 4.2 粒子与天气行为冻结

- 模拟：库内 CPU 确定性模拟，池容量 = 各发射器预留之和；发射器 id 从 1 单调、永不复用；成功 adopt 清空全部发射器并重置统计。
- 时间步：`fixed_dt > 0` 时每 tick **在已注册系统 step 之后、`advanceAnimation(fixed_dt)` 之前**推进一次粒子；`fixed_dt == 0`（legacy）时每 `mr_begin_frame` 以钳制后的帧 dt 推进一次。发射器发射与 `mr_particle_emit` 在本步开始时按调用顺序入池；掉落计入 `dropped_spawns`。
- 每粒子：出生时按种子（来自 `MrTickParams.seed` 经 tick 序号与发射器 id 派生）确定寿命、初速、初始旋转；每步积分重力 + 拖曳 + 风；无宿主回调、无随机系统时钟。
- 渲染：独立 `particle.slang` 管线（实例化公告板 / 速度拉伸；软粒子深度淡出；加色 / Alpha / 受光模式）；Alpha 模式按相机距离从远到近排序；绘制时机在 OIT 合成之后、Bloom 之前；不写运动矢量、不入 TAA 历史（与透明同规则）。
- 降水：雨 / 雪是**无状态相机空间 GPU 粒子**（不占发射器池、不计入 `MrParticleStats`），按 `rain` / `snow` 强度与风斜角循环生成；模拟时间由固定步长时钟累计（legacy 用钳制帧 dt），不使用墙钟；强度 0 时零绘制、零上传。
- 雾：共享 `shaders/include/fog.slang` 在 scene / OIT / transmission / terrain / sky / particle 统一求值；`mode=0` 恒等返回 0 混合；公式写入架构文档。
- 天气表面响应：`wetness` 降低粗糙度并压暗 albedo；`snow_cover` 对法线朝上表面混合积雪颜色 / 粗糙度；默认 0 时不改任何像素。

**M23 验收**：新夹具烟 / 火 / 尘 / 雨 / 雪；门禁 `out/m23-verify.sh`，宿主臂 `--fog-particles`，ctypes 臂 `fog-particles`；同 seed 同步数粒子状态哈希一致；16k 粒子与 0 粒子开关的首帧对账；雾 / 雨雪截图；关闭时历史门禁逐字节不变。

> **实施与验收（2026-12-26）**：上述九项符号、四结构体、五夹具、13 CLI 旗标、两臂与门禁全部落地。`tools/generate_m23_assets.py` 两次生成 md5 一致；`check_capi` 130/130/130、`ci_shader_census` 134 = 67 + 67、`check_licenses` 175 文件 / 23,043,327 B、`check_docs` 97 CLI 旗标；`tests/test_render.cpp` 的 `testParticleSimulation` 验证同 seed 状态哈希一致、不同 seed 分歧、容量溢出 `dropped_spawns`、寿命过期、adopt 清空与 id 不复用；ctypes 臂另以两轮固定 seed 捕捉的逐字节一致证明端到端确定性，并完成 16k 与 0 粒子首帧对账（123,399 px 差）；宿主与 ctypes 的雨 / 雪 / 发射器 / 关闭四态各自互异；`--gpu-debug` 0 验证错误、0 泄漏；关闭时默认 720p 像素 `3c494bde0b94c811178b775e63641379` 与历史门禁逐字节不变。逐项读数见 `docs/implementation-checklist.md` 的 M23 节。

## 5. M24 TAA 运动矢量 + 动画混合 / 事件

**符号增量：7。** 公开符号 130 → 137。

| 符号 | 签名 | 档 / 说明 |
|---|---|---|
| `mr_set_taa_params` / `mr_get_taa_params` | `(MrRenderer*, const MrTaaParams*)` / `(..., MrTaaParams*)` | A，下一帧生效；仅 `taa` 开启时可见 |
| `mr_entity_clip_layer_set` | `(MrRenderer*, uint32_t entity, const MrEntityClipLayerParams*)` | 设置一层动画；首次成功调用清掉该实体的 legacy 单 clip 绑定 |
| `mr_entity_clip_layer_clear` | `(MrRenderer*, uint32_t entity, uint32_t layer)` | 清除一层；`MR_ENTITY_CLIP_LAYER_ALL = UINT32_MAX` 清全部层 |
| `mr_entity_clip_crossfade` | `(MrRenderer*, uint32_t entity, uint32_t clip_index, const MrPlaybackParams* playback, float duration_seconds)` | 从当前姿态交叉淡入到目标 clip；目标参数使用 `playback` |
| `mr_clip_event_add` | `(MrRenderer*, const MrClipEventDesc*, uint32_t* out_event)` | 在 clip 时间轴上注册事件；返回事件槽号 |
| `mr_entity_clip_poll_events` | `(MrRenderer*, uint32_t entity, MrClipEventTrigger* out_events, uint32_t capacity, uint32_t* out_count)` | 按 FIFO 取回该实体已触发事件；`out_count` 为本次写入条数 |

### 5.1 结构体

**`MrTaaParams`（12 B，`_V0` 全字段，档 A）**：`size` 0、`history_weight` 4（float，夹取 `[0, 0.98]`，默认 0.9；0 = 不累积历史）、`sharpening` 8（float，夹取 `[0, 1]`，默认 0）。`MR_TAA_PARAMS_INIT` 给出 `{sizeof, 0.9f, 0.0f}`。`--taa` 保持 opt-in 且继续要求 `MrDesc.msaa == 1`；开启后升级为运动矢量版本并建立新基线。

**`MrEntityClipLayerParams`（28 B）**：`size` 0、`layer` 4（`0..3`，上限 `MR_ENTITY_CLIP_MAX_LAYERS = 4u`）、`clip_index` 8（`< mr_entity_clip_info` 报告的 clip 数）、`flags` 12（`LOOP=1<<0`、`PAUSED=1<<1`、`ADDITIVE=1<<2`；未知位拒绝；第 0 层禁止 `ADDITIVE`）、`time` 16（float，`≥ 0`，按 clip 时长环绕）、`speed` 20（夹取 `[0, 10]`）、`weight` 24（夹取 `[0, 1]`）。

**`MrClipEventDesc`（16 B）**：`size` 0、`clip_index` 4、`event_id` 8（宿主自定义 u32，库不解释）、`time_seconds` 12（float；必须落在 `[0, clip_duration)`，否则拒绝）。每 clip 最多 `MR_CLIP_EVENT_MAX_PER_CLIP = 64u`，全会话最多 `MR_CLIP_EVENT_MAX_TOTAL = 1024u`；超限拒绝。事件表在成功 adopt 清空。

**`MrClipEventTrigger`（20 B）**：`size` 0、`clip_index` 4、`event_id` 8、`layer` 12（触发层 `0..3`；legacy 单 clip 绑定报 0）、`clip_time` 16（触发时该 clip 时间，秒）。

### 5.2 行为冻结

- 运动矢量：新 motion 通道（prepass 家族）输出逐像素屏幕 UV 速度；输入 = 当前变换 / 相机 + 上一帧刚体变换、蒙皮调色板与 morph 权重双缓冲；相机抖动与 TAA 抖动在 TAA 解析内扣除；上一帧历史随 resize / 切场景 / 相机会话跳变清空。仅不透明几何写运动矢量；透明、粒子、降水、天空不写。
- TAA 解析：**运动矢量开启后所有既有 `--taa` 场景按新算法出图**（新基线），样品 / 历史按运动矢量 + 深度 / 法线不连续拒收；`MrTaaParams` 只影响解析 uniform，不触发资源重建。
- 动画层：实体有层表时按层混合；层权重之和为 0 时输出绑定姿态（不是回退 legacy）；加法层叠在基础混合姿态上；无层表时沿用 legacy 单 clip / 全局 clip。`mr_entity_clip_bind` 清空该实体的层与进行中的淡入；`mr_entity_clip_set_playback` 在层表激活时返回 `MR_ERR_UNAVAILABLE`（改层请重调 `mr_entity_clip_layer_set`）；`mr_entity_clip_unbind` 同时清层与淡入。
- 交叉淡入：`duration ≤ 0` 立即切到目标（等价单层设置）；`duration` 夹取 `[0, 60]` 秒；淡入中途再次调用以**当前混合姿态**为源重新起淡入，不跳变；源 clip 权重线性降到 0，目标升到 1；目标层占用第 0 层，`ADDITIVE` 层保留不受影响；淡入期间源层事件继续按其权重 > 0 触发。
- 事件触发：只在**前向时间推进**跨过事件时间时触发一次（含循环回绕；回退 / 跳转 / 绑定 / 调时间不补发）；`paused` 或 `speed == 0` 不触发；层权重为 0 不触发；legacy 绑定事件计入 `layer = 0`。实体待取队列容量 `MR_ENTITY_CLIP_EVENT_QUEUE = 64u`，满时丢最新并写入一次限频 warning；`poll` 按 FIFO 取走已写条数，`capacity = 0` 合法且只返回 `out_count = 0`（不消费）。
- 每实体每 tick 最多推进一次（固定步长累加器口径沿用 M9-00）；同一 tick 多层同时触发按层号升序、同层按事件时间升序入队。

**M24 验收**：新夹具行走 / 奔跑循环、带命名事件关键帧的 clip；门禁 `out/m24-verify.sh`，宿主臂 `--taa-layers`，ctypes 臂 `taa-layers`；粒子与透明不入运动矢量的像素断言；角色横穿镜头的残影指标；混合姿态与离线参考在容差内；同 dt / seed 序列事件序逐行一致；单 clip 旧路径逐字节不变。

> **实施与验收（2026-12-27）**：上述 7 符号、4 结构体、2 CLI 旗标、夹具 `assets/models/animation_layers.glb`（26,264 B）与门禁全部落地；累计 C ABI 达到规划表的 **151**（含 M26 / M27），`ci_shader_census` **164 = 82 + 82**、`check_docs` **105 README 表旗标（加 `--help` 共 106）**、`check_licenses` 180 份资产 / 23,520,683 B（M25-02 后 `instance_stress.glb` 77,468 B）。motion prepass 采用与 `scene.slang` 一致的顶点输入 + `StructuredBuffer<MotionDrawVS>` 按 `SV_InstanceID` 索引以规避 D3D12 根签名失配；`createSkinPaletteBuffers()` 在 `taaEnabled_` 时补齐 `prevSkinPaletteBuffer` 双缓冲。TAA 仍要求 `msaa == 1`，开启后基线更新为新基线 `e9fae8b5085ad71f550f3dd3dabe3f4e`，默认关闭时历史 720p 像素 `3c494bde0b94c811178b775e63641379` 不变。逐项读数见 `docs/implementation-checklist.md` 的 M24 节与架构 §5.74。

## 6. M25 实例化、遮挡剔除与增量结构编辑

**符号增量：5。** 公开符号 137 → 142；另在 `MrPassToggleParams` 追加 1 个 B 档字段。**结构编辑本身不新增符号**（沿用 `mr_entity_add/duplicate/remove/reparent`），只移除同步 fence 等待，CPU 可见结果与调用返回语义保持旧契约，GPU 资源回收延迟到引用帧完成。

### 6.1 结构体与改动

**`MrInstanceGroupDesc`（16 B）**：`size` 0、`prototype_entity` 4（当前场景合法节点索引；该节点的自有静态图元快照，不含子树；蒙皮 / morph 图元拒绝）、`max_instances` 8（`1..65536`）、`flags` 12（v1 只接受 0）。原型的图元与材质覆盖状态在 create 时快照，之后改原型不影响已创建组。

**`MrInstanceTransform`（56 B，数组元素，无 size 前缀）**：`translation[3]` 0、`rotation[4]` 12（四元数 xyzw，有限且模长 `> 1e-6`，内部归一化）、`scale[3]` 28（有限，允许负值）、`color[4]` 40（线性 RGBA 乘色，有限；负值夹 0）。`MR_INSTANCE_TRANSFORM_STRIDE = 56u`。

**`MrPassToggleParams`（档 B-1）**：旧 `V0_SIZE`（止于 `transmission`，20 B）与 `_TAA_SIZE`（止于 `taa`，24 B）均不动；追加 `uint32_t occlusion_culling`（偏移 24，`sizeof == 28`），新跨度 `MR_PASS_TOGGLE_PARAMS_OCCLUSION_SIZE`。默认 0。该字段受 M25-00 探针结果约束：后端没有可用间接绘制 / 遮挡路径时，写非 0 返回 `MR_ERR_UNAVAILABLE` 并保持原值，写 0 始终合法。2026-12-27 续：尾部追加 `uint32_t occlusion_culling_cpu`（偏移 28，`sizeof == 32`，新跨度 `MR_PASS_TOGGLE_PARAMS_OCCLUSION_CPU_SIZE`），默认 0 —— 显式 opt-in 的无间接绘制 CPU 粗粒度回退，不改变 `occlusion_culling` 语义（其为 0 时旧行为不变），同样仅 `msaa == 1` 可用，不满足时写非 0 返回 `MR_ERR_UNAVAILABLE` 并保持原值。

| 符号 | 签名 |
|---|---|
| `mr_instance_group_create` | `(MrRenderer*, const MrInstanceGroupDesc*, uint32_t* out_group)` |
| `mr_instance_group_destroy` | `(MrRenderer*, uint32_t group)` |
| `mr_instance_group_set_transforms` | `(MrRenderer*, uint32_t group, const MrInstanceTransform* instances, uint32_t count)` |
| `mr_instance_group_update_transforms` | `(MrRenderer*, uint32_t group, uint32_t first, const MrInstanceTransform* instances, uint32_t count)` |
| `mr_instance_group_set_visible` | `(MrRenderer*, uint32_t group, uint32_t visible)` |

### 6.2 行为冻结

- 上限：`MR_INSTANCE_GROUP_MAX_INSTANCES = 65536u`（单组）、`MR_INSTANCE_GROUP_MAX_GROUPS = 64u`、`MR_INSTANCE_GROUP_TOTAL_MAX = 262144u`（所有组 `max_instances` 之和）。`set_transforms` 以新数组替换当前实例数（`count 0` 合法，`instances` 可 NULL，清空绘制）；`update_transforms` 要求 `first + count ≤ 当前实例数`，只重传脏区间。组创建时实例数 0；设置后下一帧生效。
- 渲染：实例组走内置的实例化 / 持久实例缓冲路径，只支持静态原型；实例逐帧变换与整组可见性由库处理；参与 CSM 投影 / 受影、Forward+、雾、天气表面响应、遮挡剔除（若开启）、TAA 相机重投影（不离开相机运动，不写逐物体运动矢量）。不进拾取 / CPU 包围盒查询（`mr_query_ray` / `mr_query_box` 只认节点）。
- 蒙皮实例合批（M25-02）**不新增公开符号**：村民等继续用 `mr_entity_*` + 动画层，渲染器内部把同原型蒙皮实体合入统一调色板 storage buffer 与单次 draw；`MrSceneStats` 的既有计数语义保持（`draw_calls` 下降、`instances` 按实际实例计），不新增字段。
- 实例缓冲：静态数据一次上传，动态数据只上传脏区间；两帧在飞槽位只对动态部分成环。所有新实例路径默认关闭时（不创建实例组、不开启 `occlusion_culling`）旧绘制路径不动。
- 遮挡剔除：只有 `occlusion_culling != 0` 才建 HZB 并做遮挡测试；失败不误剔可见组（宁少剔不错剔），漏剔不影响正确性；计数器只写日志与统计，不新增 ABI 结构。`occlusion_culling_cpu != 0` 是显式选择的 CPU 粗粒度回退（不依赖 indirect draw）：仍构建 HZB 快照，但按间隔帧回读后在 CPU 侧按组保守判定并整组跳过；状态变更立即失效并回退全量绘制，漏剔写日志（`M25 HZB CPU:`，含 `stale-frames` / `missed-groups` / `inconclusive`），不新增 ABI 结构。
- 结构编辑：`mr_entity_add/duplicate/remove/reparent` 的索引 / id / 返回码 / CPU 可见结果不变；GPU 侧改为帧内延迟提交与 fence 延迟回收（删除路径不再 `waitForAllFences`），运行期写回（变换、可见性、材质覆盖、动画绑定）在增删后保留。
- 场景 adopt 时实例组与原型快照全部清空；失败装载不清。

**M25 验收**：新夹具 10k 静态实例 + 1,000 蒙皮实体；门禁 `out/m25-verify.sh`，宿主臂 `--instances`，ctypes 臂 `instances`；1080p 4× 主档预算；60 FPS 下每秒 100 次结构编辑 p99 帧时达标、`--gpu-debug` 0 验证错误、账本 0 泄漏；遮挡关闭时与 M24 基线像素一致；蒙皮合批前后画面一致（同姿态参考）。

> **实施与验收（2026-12-27）**：上述 5 符号、2 结构体、1 CLI 旗标、夹具 `assets/models/instance_stress.glb`（M25-02 后 77,468 B）与门禁全部落地；实例组进入 opaque / shadow draw list、逐实例颜色经 `SceneDrawVS`（152 B）与 `scene.slang` location 14 生效；真实 GPU HZB 采用上一帧单样本深度 4×4 max reduction + compute 保守剔除 + indirect indexed draw，MSAA ≠ 1 时 `occlusion_culling` 请求返回 `MR_ERR_UNAVAILABLE`。开启 HZB 时深度纹理追加 `SAMPLER` usage 引发目标重建，off/on 之间实测 18 px 边缘差且 `occlusion-culled=0`，未误剔可见大批量。1000 级同原型蒙皮实体统一调色板合批（M25-02）同日续落：不新增公开符号，`mr_entity_duplicate` 接受 skinned 子树（仅 morph 仍拒 `MR_ERR_UNAVAILABLE`），副本在共享调色板 storage buffer 分配自己的 range 并经 `duplicateNodeMaps_` / `AnimationLayer::nodeRemap` 解析原型 clip（M24 4 层混合在副本上可用），上传统一为脏区间（静止 0 B / 仅原型 2,816 B / 全量 1,922,816 B）；1000 × 30 关节副本 30,044 矩阵（7.34 MiB，开 TAA 11.00 MiB）、500 × 10 关节 5,044 矩阵（1.23 MiB / 1.85 MiB），1000 × 30 与 500 × 10 两档 1080p 墙钟 mean 16.20–16.64 ms 与 16.61 ms，`draw_calls 19 -> 19`、`instances 5 -> 1005`、`shadow_instances 5 -> 1005`，四臂（宿主 / ctypes × D3D12 / Vulkan 与 Debug / `MR_GPU_DEBUG=1`）PASS、0 验证错误、账本 0 live。逐项读数见 `docs/implementation-checklist.md` 的 M25 节与架构 §5.75。M25-01 持久实例缓冲同日续落：静态实例流单块共享缓冲（10 槽首帧 1,520 B 后 idle），实例组 2 槽环形脏 span 增量（100 实例 15,200 B / 4 实例脏补丁 608 B / 扩容 19,760 B / 收缩 7,600 B / 复用 2 ranges across 2 groups），两槽交替帧逐字节一致，默认 720p 基线 md5 `3c494bde0b94c811178b775e63641379` 不变，`tools/verify_instance_streams.py` D3D12 / Vulkan PASS；绘制列表缓存同日续落：`buildDrawList()` 单条目键 = `drawListVersion_` + `visibilityStamp_` + `instances::Registry::revision()` + 精确 `viewProjection` / 相机位置 / 阴影与级联矩阵 + 通过标志位，命中跳过 LOD 选择 / 图元分桶 / 排序 / 合批 / 载荷与组包围盒重算并恢复帧首统计与级联空掩码；`tools/verify_draw_list_cache.py`（D3D12 / Vulkan，`MR_GPU_DEBUG=1`）8 个命中帧与相机 / 可见性 / 变换 / 组销毁重建 / 实体变换 / 材质 / 图元换材质 / 结构增删来回全部逐字节恢复基线（visible=5 culled=0 casters=5 batches=6 draws=20 instances=105），默认 720p 基线 md5 不变，实例流在命中帧保持 idle（见缺口清单 §6 M25-01 第二条与架构 §5.75）。2026-12-27 补：M25-00 独立探针 `tools/gpu_probe.py` 两后端通过（D3D12 DXBC+DXIL / Vulkan SPIRV；storage buffer 8→512 MiB 全通过；7.34 MB 调色板 storage、39.85 MB 实例流、256×32 B 间接缓冲创建 ok）；M25-03 城市遮挡验收 `--arm city` 24 组 ×1,000 实例（24,000 实例 / 288,000 三角）实测 `occlusion-culled=24 skipped-instances=24000 skipped-triangles=288000`、off/on 逐字节一致、中位帧时 16.51→16.46 ms（D3D12）/ 16.67→16.61 ms（Vulkan）；M24-02/05 幽灵影三序列与离线加权混合由 `tools/verify_taa_quality.py` 灰度门禁覆盖。

## 7. M26 天空 / IBL 运行期重烘

**符号增量：4。** 公开符号 142 → 146。

| 符号 | 签名 | 说明 |
|---|---|---|
| `mr_set_sky_params` / `mr_get_sky_params` | `(MrRenderer*, const MrSkyParams*)` / `(..., MrSkyParams*)` | 档 A，下一帧生效；变化时按规则排重烘 |
| `mr_sky_bake` | `(MrRenderer*, uint32_t mode)` | 显式请求重烘：`MR_SKY_BAKE_QUICK = 0`、`MR_SKY_BAKE_FULL = 1` |
| `mr_sky_status` | `(MrRenderer*, MrSkyStatus*)` | 只读状态，按声明 size 回写 |

**`MrSkyParams`（68 B，`_V0` 全字段，档 A）**：

| 字段 | 偏移 | 类型 | 默认 | 规则 |
|---|---:|---|---|---|
| `mode` | 4 | uint32 | 0 | `MR_SKY_MODE_LEGACY = 0`、`MR_SKY_MODE_RUNTIME = 1`；其它拒绝；0 时恢复 glTF 关键光与启动环境，其余字段只存储不参与 |
| `sun_direction` | 8 | float[3] | (0,1,0) | 世界空间、由地面指向太阳；有限且模长 `> 1e-4`，内部归一化；mode 1 驱动太阳与 CSM 方向 |
| `sun_color` | 20 | float[3] | 1,1,1 | 线性 RGB 太阳辐亮度乘数（HDR 允许）；负值夹 0 |
| `zenith_color` | 32 | float[3] | 0.05,0.12,0.35 | 线性 RGB 天顶色；有限、负值夹 0 |
| `horizon_color` | 44 | float[3] | 0.55,0.68,0.85 | 线性 RGB 地平线色 |
| `ground_color` | 56 | float[3] | 0.10,0.09,0.08 | 线性 RGB 地面环境色 |

**`MrSkyStatus`（20 B，只读）**：`size` 0、`pending` 4（1 = 运行时环境正等待新代）、`generation` 8（当前参数代，变化或显式重烘时递增）、`baked_generation` 12（最近一次已完成并可用的环境代；legacy 模式恒等于 `generation`）、`last_bake_ms` 16（最近一次完成重烘的墙钟耗时，毫秒；未完成过为 0；不进入确定性口径）。

### 7.1 行为冻结

- 模式：`MR_SKY_MODE_LEGACY` 时天空、环境光、IBL 与关键方向光完全走启动烘焙和 glTF 关键光路径（旧像素基线）；`MR_SKY_MODE_RUNTIME` 时太阳方向 / 颜色接管关键方向光与 M21 级联，天空立方图、漫反射辐照度与镜面预过滤由该组参数生成。`ibl` 关闭时（B 档现有开关）不重烘 IBL，仅天空渐变 / 太阳 / CSM 走运行时参数，`pending` 保持 0。
- 双缓冲：环境资源（天空立方图 + 辐照度 + 预过滤）在装载尾按现有 `ibl` 开关分配运行时第二套；重烘写入第二套，完整后于帧边界原子切换，旧套延迟回收；`mode = 0` 立即切回 legacy 套并放弃未完成作业（在飞作业后续切片停止，不切回）。
- 调度：任何使 `generation` 递增的 `mr_set_sky_params` 在 mode 1 下自动排一次 QUICK；`mr_sky_bake` 在 mode 1 下排指定档并递增 `generation`；mode 0 下调用 `mr_sky_bake` 返回 `MR_ERR_UNAVAILABLE`。QUICK 与 FULL 都生成三代同属的完整三件套，QUICK 用较低分辨率 / 采样、FULL 用与启动烘焙同规格；重烘按帧切片推进（单片 GPU 预算内部固定并写入日志），主线程不在调用里等待完成；作业期间继续用旧环境渲染。
- 状态：`pending` 在 mode 1 且 `baked_generation != generation` 时为 1；切换完成或切回 legacy 后为 0。`generation`、`baked_generation` 为 `uint32_t`，回绕按自然无符号差处理（测试不触回绕）。
- 灯光：mode 1 下 glTF 关键方向光的运行时写入保留但被太阳覆盖，切回 mode 0 后恢复其存储值；非关键点光 / 聚光不受影响；`mr_set_light_tuning_params.scale` 仍作用于全部灯（含太阳？**冻结：不作用于 mode 1 的运行时太阳**，仅作用于导入灯表；避免天空参数与旧灯缩放双重乘）。
- 不引入：体积云、大气散射物理级联、逐帧实时全局光照重算；重烘只在参数变化 / 显式调用时发生。

**M26 验收**：新夹具正午 / 黄昏 / 夜景；门禁 `out/m26-verify.sh`，宿主臂 `--sky`，ctypes 臂 `sky`；legacy 模式与现基线逐字节相同；mode 1 连续切换 20 次环境不卡顿（帧时切片预算内）、`--gpu-debug` 0 错误、旧环境套 0 泄漏；太阳方向变化驱动 CSM 方向；QUICK / FULL 截图对照；`ibl` 关闭路径回归。

> **实施与验收（2026-12-26）**：上述 4 符号、2 结构体、两臂与门禁全部落地。`check_capi` 134/134/134、`ci_shader_census` 134 = 67 + 67、`check_docs` 97 CLI 旗标；两臂拒绝 9 / 13 条；legacy / legacy-return 逐字节一致（md5 `272d4f6fb85d`），host 与 ctypes 六态逐像素一致，noon / dusk / night 三态互异，dusk QUICK vs FULL 改 76,348 px（mean 0.05、max 41）；QUICK 66 pass / FULL 102 pass、切片预算 12 pass/帧；20 次连续切换后 `pending == 0` 且 `baked_generation == generation`；4 级 CSM 固定天空色下太阳翻转改 296,928 px；`ibl = 0` 场景重载及运行期天空 `pending` 恒 0、账本 `0 live`；`MR_GPU_DEBUG=1` 0 验证错误；关闭时默认 720p 像素 `3c494bde0b94c811178b775e63641379` 不变。逐项读数见 `docs/implementation-checklist.md` 的 M26 节。

## 8. M27 水体（河流 / 湖泊 / 海岸）

**符号增量：5。** 公开符号 146 → 151。**不追加**任何旧结构体字段；无水体时旧路径零资源、零像素变化。地表 / 天空之外的水面是独立管线，不复用 scene / OIT / transmission 的片元族。

| 符号 | 签名 | 说明 |
|---|---|---|
| `mr_water_create` | `(MrRenderer*, const MrWaterDesc*, uint32_t* out_water)` | 创建水体；校验、按夹取规则落地并复制标量；返回会话 id |
| `mr_water_destroy` | `(MrRenderer*, uint32_t water)` | 失效 id 拒绝；不等待在飞帧，资源延迟回收 |
| `mr_water_set_params` | `(MrRenderer*, uint32_t water, const MrWaterParams*)` | 档 A，下一帧生效；整组校验、整组落地 |
| `mr_water_get_params` | `(MrRenderer*, uint32_t water, MrWaterParams*)` | 按声明 size 回写 |
| `mr_water_sample` | `(MrRenderer*, uint32_t water, float x, float z, MrWaterSample*)` | CPU 同步查询：是否水面、水面高度、水深、法线 |

### 8.1 结构体

**`MrWaterDesc`（100 B，`_V0` 全字段）**

| 字段 | 偏移 | 类型 | 默认 / 约束 |
|---|---:|---|---|
| `size` | 0 | uint32 | `≥ MR_WATER_DESC_V0_SIZE` |
| `flags` | 4 | uint32 | 位集，见下；未知位拒绝；0 合法 |
| `min_x` / `min_z` | 8 / 12 | float | 有限，世界 XZ 边界，`min < max`，各值夹取 `[-1e5, 1e5]` |
| `max_x` / `max_z` | 16 / 20 | float | 同上；`max_x > min_x` 且 `max_z > min_z`，否则整组拒绝 |
| `level` | 24 | float | 世界 Y 水位；有限，夹取 `[-1e5, 1e5]` |
| `bed_height` | 28 | float | 无地形时的平坦底高（世界 Y）；有限，夹取 `[-1e5, 1e5]`；地形存在时忽略，始终用地形高度 |
| `flow_x` / `flow_z` | 32 / 36 | float | 世界 XZ 流速向量（m/s）；有限；长度夹取 `[0, 50]`，内部保留方向并缩放到上限 |
| `wave_height` | 40 | float | 长波振幅（m）；夹取 `[0, 4]`（`WAVES` 关时忽略，按 0 处理） |
| `wave_length` | 44 | float | 主波长（m）；夹取 `[0.5, 1000]` |
| `wave_speed` | 48 | float | 波相位推进速度（m/s）；夹取 `[0, 50]` |
| `shallow_color[3]` | 52 | float[3] | 线性 RGB；负值夹 0；无上限（HDR 允许） |
| `deep_color[3]` | 64 | float[3] | 线性 RGB；负值夹 0 |
| `absorption` | 76 | float | 1/m；夹取 `[0, 20]`；按水柱深度做 Beer–Lambert 吸收 |
| `roughness` | 80 | float | 夹取 `[0, 1]`；反射 / 高光粗糙度（IBL 预过滤层与 SSR 模糊依据） |
| `refraction` | 84 | float | 夹取 `[0, 1]`；屏幕空间折射 UV 偏移强度（`REFRACTION` 关时忽略） |
| `foam_width` | 88 | float | 岸线泡沫带宽度（m）；夹取 `[0, 20]`（`FOAM` 关时忽略） |
| `foam_intensity` | 92 | float | 夹取 `[0, 1]`（`FOAM` 关时忽略） |
| `reserved` | 96 | uint32 | 必须 0，非 0 拒绝 |

**`flags` 位**（`MR_WATER_FLAG_*`）：`WAVES = 1u << 0`（解析长波位移 + 细节法线）、`FLOW = 1u << 1`（`flow_*` 平流波相位与泡沫 / 涟漪图样）、`FOAM = 1u << 2`（岸线泡沫）、`REFRACTION = 1u << 3`（屏幕空间折射）、`REFLECTION = 1u << 4`（屏幕空间反射，否则只取 IBL）、`RECEIVE_SHADOWS = 1u << 5`（CSM 压暗水面直射）。未知位整组拒绝。

上限与常量：`MR_WATER_MAX_BODIES = 8u`（每 renderer 同时存在上限，第 9 个 create 拒绝）、`MR_WATER_MAX_WAVE_HEIGHT = 4.0f`、`MR_WATER_MAX_FLOW = 50.0f`、`MR_WATER_MAX_ABSORPTION = 20.0f`。

**`MrWaterParams`（36 B，`_V0` 全字段，档 A）**

| 字段 | 偏移 | 类型 | 创建初值 | set 规则 |
|---|---|---:|---|---|
| `size` | 0 | uint32 | `MR_WATER_PARAMS_V0_SIZE` | `≥ MR_WATER_PARAMS_V0_SIZE` |
| `visible` | 4 | uint32 | 1 | 非 0 真 |
| `level` | 8 | float | `desc.level` | 有限，夹取 `[-1e5, 1e5]` |
| `flow_x` / `flow_z` | 12 / 16 | float | `desc.flow_*` | 有限，向量长度夹取 `[0, 50]` |
| `wave_height` | 20 | float | `desc.wave_height` | 夹取 `[0, 4]` |
| `wave_speed` | 24 | float | `desc.wave_speed` | 夹取 `[0, 50]` |
| `foam_intensity` | 28 | float | `desc.foam_intensity` | 夹取 `[0, 1]` |
| `roughness` | 32 | float | `desc.roughness` | 夹取 `[0, 1]` |

非有限浮点整组拒绝（G6，不落任何字段）。**创建后固定、要改需 destroy + recreate**：`flags`、XZ 边界、`bed_height`、`wave_length`、颜色、`absorption`、`refraction`、`foam_width`。`set_params` 按 G6 整组落地；`get_params` 返回当前生效值（夹取后）。

**`MrWaterSample`（28 B，只读输出）**

| 字段 | 偏移 | 类型 | 语义 |
|---|---:|---|---|
| `size` | 0 | uint32 | 调用前须置 `MR_WATER_SAMPLE_V0_SIZE`（回显结构大小） |
| `inside` | 4 | uint32 | 1 = `(x,z)` 在边界内、`visible != 0` 且水面高于水底（即该点确有水面）；否则 0 |
| `surface_y` | 8 | float | 世界 Y 水面高度，含长波位移（`WAVES` 关或振幅 0 时 = `level`）；`inside = 0` 时为 0 |
| `depth` | 12 | float | `max(surface_y - bed, 0)`，`bed` 取地形高度或 `bed_height`；`inside = 0` 时为 0 |
| `normal[3]` | 16 | float[3] | 世界空间朝上法线（与水面着色同一解析波场，`WAVES` 关时为 `(0,1,0)`）；`inside = 0` 时为 `(0,0,0)` |

`x` / `z` 非有限返回 `MR_ERR_INVALID_ARGUMENT` 且不写输出；未知 id 同拒。查询不要求渲染管线就绪，只要求 `sceneReady` 以来的有效对象。

### 8.2 行为与资源冻结

- **管线**：独立 `shaders/water.slang`（VS + PS）与绑定表；片元采样器预算 7 / 16：预水面颜色拷贝 1、预水面深度拷贝 1、CSM 阴影 1、IBL 3（辐照度 / 预过滤 / BRDF LUT）、地形高度 1（无地形时绑 1×1 回退）；**不改** scene / OIT / transmission 片元族（三族仍占满 16 槽），不追加 `SceneFramePS` / `SceneMaterialPS` 字段。雾经共享 `shaders/include/fog.slang` 求值。不新增贴图资产（波场、泡沫、涟漪全程序化），无异步解码。
- **几何**：复用 M22 的环形 clipmap 网格，VS 只做长波位移并按环带 LOD 衰减到 0；PS 叠加细节波法线与雨滴涟漪。无 `WAVES` 时水面为平面。每个 `water` 实体逐帧 AABB 视锥剔除；同一帧所有可见水体共用一次拷贝与一次 pass。
- **拷贝与次序**：存在可见水体时，在不透明阶段后新增两张全屏拷贝：`waterColorCopy`（HDR 颜色，同现有 blit 路径）与 `waterDepthCopy`（R32F 场景深度；优先直接深拷，M27-00 探针若后端不支持则走全屏复制管线，结论写入架构文档）。随后录水面 pass：写 HDR 颜色并写场景深度（与不透明共享深度附件），PS 只读两张拷贝，不采样正在写入的深度附件。既有透射颜色拷贝在**水面之后**重拍（因此包含水面）。全帧次序冻结为：**不透明 → 水面拷贝 → 水面 → 透射 → OIT → 精灵 / 粒子 → 后处理**。无可见水体时 0 拷贝 / 0 额外 RT / 0 水面管线 / 0 额外 pass，历史 12 臂逐字节不变；拷贝随视口尺寸重建并延迟回收（沿用现有 copy 路径），水面管线按需惰性创建（沿用 `transmissionNeeded_` 模式）。
- **着色**：水柱深度 = `level - bed`（地形高度或 `bed_height`）；`Beer–Lambert` 吸收混合 `shallow_color` / `deep_color`；`REFRACTION` 用 `waterColorCopy` 做屏幕空间折射（法线扰动 × `refraction`，UV 越界或命中的拷贝像素为天空时回退原屏幕像素）；岸线软交接始终使用 `waterDepthCopy`，固定 0.25 m 过渡带（与 flag 无关），建筑 / 岩石入水处不露硬边。反射：Schlick Fresnel（F0 = 0.02）+ IBL 预过滤镜面（粗糙度由 `roughness` 映射）；`REFLECTION` 开时在 `waterColorCopy` 上做低样本屏幕空间反射（步进上限与最小步长内部固定），失败 / 离开屏幕回退 IBL；**不建平面反射相机、不新增 RT**。受光：`RECEIVE_SHADOWS` 时按视空间深度选 CSM 级联采样（`shadow_cascades == 1` 走单图）；Forward+ 点光 / 聚光按簇光照亮水面；`ibl` 关闭时沿用既有回退绑定（不得读空纹理）。
- **天气 / 天空耦合**：M23 `wind` 改变波向与相位速度、`rain` 驱动雨滴涟漪强度（`rain == 0` 零涟漪）；`wetness` / `snow_cover` 不改水面；`fog` 经 `fog.slang` 统一求值；M26 `mode = 1` 时水面 IBL / 太阳方向取自当前运行时环境集（不额外排重烘）。
- **排序 / 重叠**：同帧按创建 id 升序绘制；不同水位重叠由深度测试决定；**同水位重叠会 z-fighting**，文档要求宿主用相邻不重叠矩形拼接。非 `visible` 或整块被视锥剔除时不画；`visible = 0` 且最后一块隐藏时该帧不分配拷贝。水面不入 `mr_query_ray` / `mr_query_box`（查询走 `mr_water_sample`）。
- **合成交互**：水面写深度，后续透射 / OIT / 精灵 / 粒子深度测试按水面遮挡；水面**不写运动矢量**，TAA 仅按相机重投影（细波在 TAA 下可能轻微抖动，写入 README 已知限制）；debug view 增加 `water`（水面掩码 / 深浅着色 / 泡沫 / 法线四选一或单独视图，冻结为 `--debug-view water`）。
- **时间基**：波相位与涟漪时间 = 固定步长 tick 累计时钟（与 M23 粒子同源；`fixed_dt == 0` 用钳制后的帧 dt）；`wave_speed = 0` 冻结相位；不提供暂停开关（宿主置 `wave_speed = 0`）。CPU `mr_water_sample` 与 GPU 使用同一累计时间、同一解析波场（同公式、同相位），同 dt 序列下可单测对齐；跨后端逐位不承诺。
- **地形耦合**：地形存在时 `bed` 取 M22 地形高度（同一 `origin_x / origin_z / spacing` 映射，越界等比夹到边缘）；无地形取 `bed_height`。`inside` 判据与水面裁剪都以「水面严格高于水底」为准；地形高于水面的区域被深度测试遮挡。
- **生命周期**：id 从 1 单调、永不复用（G3）；create 需 `sceneReady && !pendingLoad()`（G5），否则 `MR_ERR_UNAVAILABLE`；第 9 个水体或非法 desc 返回 `MR_ERR_INVALID_ARGUMENT`；任一次成功 adopt 清空全部水体并回收水面拷贝与管线引用（G4）；失败装载不清。`get_params` / `sample` / `destroy` 不要求场景就绪；销毁后被飞帧引用由延迟回收兜底。无 `.mrpkg` 新条目，水位 / 范围由宿主自行存档。

**M27 验收**：新夹具河流（含流向 + 弯曲岸线）/ 湖泊（高山水位）/ 海岸（大平面 + 沙滩）+ 临水建筑 + 半没入水中的树；门禁 `out/m27-verify.sh`，宿主臂 `--water`，ctypes 臂 `water`；无水体时历史 12 臂逐字节不变；白天 / 黄昏（M26）/ 雨天（M23）对照图；岸线与入水建筑 120 帧贴水面扫掠无硬边、无深度撕裂；`mr_water_sample` 与参考解析波场误差在容差、越界 `inside = 0`、隐藏体 `inside = 0`；8 体上限与第 9 个拒绝、id 不复用；`--debug-view water` 截图；1080p 4× 200 m 村庄含 1 河 1 湖 ≤ 16.7 ms（M3-10 主档预算）；`--gpu-debug` 0 验证错误、账本 0 泄漏；水面颜色 / 深度拷贝与水面管线显存进 `logResidentMemory`。

> **实施与验收（2026-12-26）**：上述 5 符号、3 结构体、两臂、5 个 CLI 旗标与门禁全部落地。`check_capi` **139/139/139**（M24 / M25 未实施，故未达规划表的 151）、`ci_shader_census` **144 = 72 + 72**、`check_docs` **102 CLI 旗标**、`check_licenses` 178 份资产 / 23,416,951 B；M27-00 探针结论为 SDL_GPU 3.4.14 无 depth multisample resolve 且 MSAA 深度不可采样，故采用全屏深度复制 + **可见水体期间单样本深度路径**（MSAA 4 → 1，隐藏 / 销毁后恢复配置值），该偏差与 1080p 4× 预算口径见 `docs/architecture.md` §5.73。逐项读数见 `docs/implementation-checklist.md` 的 M27 节。（**2026-12-27 订正**：M24 与 M25 随后落地（含 M25-02 蒙皮实体合批），当前静态普查为 `check_capi` **151/151/151**、`ci_shader_census` **164 = 82 DXIL + 82 SPIR-V**、`check_docs` **105 README CLI 旗标**、`check_licenses` **180 份 / 23,520,683 B**；逐项读数见清单 M24 / M25 节。）

## 9. 分母与门禁计划

| 批次 | 门禁脚本 | 新 C 符号 | 累计符号 | 新结构体 | 追加字段的旧结构体 | `--arm` 新臂 | CLI 新旗标 |
|---|---|---:|---:|---:|---|---|---:|
| 冻结前 | — | — | 115 | — | — | — | 81 |
| M21 | `out/m21-verify.sh` | 0 | 115 | 0 | `MrShadowParams`、`MrSceneResourceParams` | `csm` | 4 |
| M22 | `out/m22-verify.sh` | 6 | 121 | 2 | — | `terrain` | 0 |
| M23 | `out/m23-verify.sh` | 9 | 130 | 4 | — | `fog-particles` | 13 |
| M24 | `out/m24-verify.sh` | 7 | 137 | 4 | — | `taa-layers` | 2 |
| M25 | `out/m25-verify.sh` | 5 | 142 | 2 | `MrPassToggleParams` | `instances` | 1 |
| M26 | `out/m26-verify.sh` | 4 | 146 | 2 | — | `sky` | 0 |
| M27 | `out/m27-verify.sh` | 5 | 151 | 3 | — | `water` | 5 |
| 合计 | 7 份 | **36** | **151** | **17** | **3** | 23 → 30 | 81 → 106 |

> **CLI 分母口径（2026-12-27 实测）**：`README.md`「主要 CLI」表列出 **105** 个旗标（冻结前 80 + 新增 25），`mr.exe --help` 另含 `--help` 共 **106** 个；冻结表的 81 → 106 以 `--help` 计入基数 81，因此 `check_docs.py` 的 `cli: 105 flag(s)` 与冻结 106 一致，无缺项。

- **M21 CLI 4 个**：`--shadow-cascades`、`--cascade-lambda`、`--cascade-distance`、`--cascade-blend`。
- **M23 CLI 13 个**：`--fog`、`--fog-density`、`--fog-height-falloff`、`--fog-base-height`、`--fog-start`、`--fog-max-opacity`、`--fog-sun-scatter`、`--weather-wind-x`、`--weather-wind-z`、`--weather-wetness`、`--weather-snow-cover`、`--weather-rain`、`--weather-snow`。
- **M24 CLI 2 个**：`--taa-history`、`--taa-sharpen`。**M25 CLI 1 个**：`--occlusion-culling`。
- **M27 CLI 5 个**：`--water`、`--water-level`、`--water-flow-x`、`--water-flow-z`、`--water-wave-height`。
- **结构体清单（17 个）**：M22 `MrTerrainDesc` / `MrTerrainParams`；M23 `MrFogParams` / `MrWeatherParams` / `MrParticleEmitterDesc` / `MrParticleStats`；M24 `MrTaaParams` / `MrEntityClipLayerParams` / `MrClipEventDesc` / `MrClipEventTrigger`；M25 `MrInstanceGroupDesc` / `MrInstanceTransform`；M26 `MrSkyParams` / `MrSkyStatus`；M27 `MrWaterDesc` / `MrWaterParams` / `MrWaterSample`。
- **每个新结构体**：在 `tests/test_capi.c` 追加 size 与逐字段偏移的 `_Static_assert`（当前 62 条，实施时按实测总数重钉）；在 `tools/abi_ctypes.py` 增加对应 ctypes 镜像与 7 个新臂；`tools/check_capi.py` 的符号普查分母从 `MR_CAPI_SYMBOLS` 派生到 151。
- **着色器**：新增源文件 `shaders/terrain.slang`、`shaders/terrain_shadow.slang`、`shaders/particle.slang`、`shaders/motion.slang`、`shaders/water.slang` 与 include `shaders/include/fog.slang`；`mr_add_shader_variant` 从 57 次抬到实施后实测值并同步 `tools/ci_shader_census.py` 与打包 FROZEN 表（134 文件按新产物数重钉）。
- **旧门禁纪律**：每批实施前先跑一遍现行历史门禁存快照；关闭新能力时 12 条历史像素臂保持逐字节；新能力臂用独立基线文件；`add_test(` 保持 8 条（新单测并入现有 `mr_render_tests` / `mr_capi_tests` 目标，或由门禁脚本触发，不新增 CTest 条目）。
- **文档同步**：`docs/architecture.md` 机制节、`docs/implementation-checklist.md` 验收快照、`README.md` 已知限制与 CLI 表、`docs/release-notes.md` 发布说明；`check_docs` / `check_capi` / `check_sdk` 三检查器验收。

## 10. 风险、未承诺与待确认

1. **M21 级联存储探针**：先确认 SDL_gpu 3.4.14 在 D3D12 / Vulkan 下按层渲染纹理数组或图集填充的可行路径；探针结论写入架构文档后再定实现细节。级联数 4 时默认显存约 64 MiB 起，若参考机预算吃紧，可按级别降分辨率（不影响冻结 API）。
2. **M25 遮挡剔除**：字段与符号按上表冻结，但实际 GPU 路径以 M25-00 探针为准；无路径的后端写非 0 返回 `MR_ERR_UNAVAILABLE`，不提供 CPU 粗回读的隐藏替代语义（2026-12-27：CPU 粗回读以独立显式字段 `occlusion_culling_cpu` 落地，`occlusion_culling` 语义一字不变，故不属于「隐藏替代」）。
3. **粒子与 tick 顺序**：M23 把粒子推进插在「系统 step 之后、动画推进之前」；这是对 M9-00 四步次序的增量扩展，无发射器时零行为变化，但会写进架构文档与 M9 回归说明。
4. **对象随 adopt 清空**：新对象（地形 / 水体 / 实例组 / 发射器 / clip 事件）在每次成功 adopt 全部失效，id 不复用；宿主需要按 `mr_world_generation` 重建。全局参数旋钮跨装载保留。
5. **TAA 行为切换**：`--taa` 开启后的旧 TAA 基线被运动矢量新版替代（opt-in 功能，默认关闭仍保持旧像素）；新基线存入独立文件，不覆盖历史 12 臂。
6. **M27 深度拷贝探针（已定论）**：D3D12 / Vulkan 下 SDL_GPU 3.4.14 均无深度直拷进 R32F 的路径，且多重采样深度不可采样，故已冻结为全屏复制管线写 `waterDepthCopy` 并在可见水体期间把场景切到单样本深度（见架构 §5.73）；4× MSAA 仅对无可见水体的帧成立，含可见水体的主档性能按单样本路径验收。拷贝与水面管线仅在有可见水体时分配，显存增量随 1080p 约 2 张全屏 RGBA16F / R32F 进账本。
7. **M27 视觉边界**：同水位重叠 z-fighting 由宿主避免；水面不写运动矢量，TAA 下细波可能轻微抖动；不建平面反射相机（反射只来自 IBL + 屏幕空间）；无流场 / 浮力 / 水下后处理 / 结冰 / 焦散；船、桥墩、游泳等交互全归宿主。
8. **本表未包含**：水体演化模拟（流场 / 浮力 / 船只 / 水下后处理）、植被 / 草系统、点光 / 聚光阴影、运行期自定义着色器、UI / 文字 / 音频 / 存档 / ECS / 寻路 / 物理；根 `LICENSE` 仍未选定，商业发布前必须处理。

**作者确认记录（2026-12-26）**：上表 151 符号与 36 个新入口的命名、17 个新结构体布局与上限数值；对象随成功 adopt 清空（id 不复用）；M23 粒子 tick 次序扩展；M27 的 pass 次序（不透明 → 水面拷贝 → 水面 → 透射 → OIT → 精灵 / 粒子 → 后处理）与 `waterDepthCopy` 拷贝路径、同水位重叠交由宿主避免、水面不写运动矢量且不建平面反射相机——**均已确认**。按 M21-00 起逐批实施，第一批只落地阴影模块拆分与 CSM 数据 / 算法单测，再叠 GPU 资源与门禁；M27 排在 M26 之后。
