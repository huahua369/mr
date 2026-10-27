# mr 3D Renderer 文档

面向游戏场景的轻量级 3D 渲染器，技术栈为 **SDL3 GPU + Slang + GLM + tinygltf + libktx + Google Draco**，依赖由 vcpkg 管理。

> 当前状态（2026-10-27）：**M0 垂直切片、M1 静态 glTF PBR 查看器、M2 全部十项（方向光阴影、阴影调试、IBL、天空盒、实例化合批、逐像素半透明合成、点光/聚光、材质扩展、MSAA 离屏解析、性能与回归），以及 M3-01 节点动画、M3-02 GPU 蒙皮、M3-03 变形目标、M3-04 异步加载、M3-05 GPU mip、M3-06 KTX2/BasisU、M3-07 Draco、M3-08 后处理（Bloom + FXAA）、M3-09 多级 LOD/剔除与 M3-10 大场景基准/10 分钟长稳已完成**。Windows D3D12 + DXIL 下可加载 `.glb/.gltf`，渲染金属度-粗糙度 PBR、完整材质贴图、alphaMask/BLEND、双面与负缩放节点、`KHR_texture_transform` UV 变换与 `KHR_materials_emissive_strength`，经 Bloom、HDR + ACES 与 FXAA 输出；支持 2048² 方向光阴影（PCF、normal offset、texel snapping）、shadow map 深度/光源视锥调试视图、`KHR_lights_punctual` 点光/聚光（第一个 directional 接管关键光，最多 8 个 punctual）、GPU 生成的天空立方图（512²×6 面×8 mip）同时作为背景与图像化环境光源（漫反射辐照度、镜面预过滤、BRDF LUT，`--no-ibl` 或任一环节失败时回退半球环境光）；透明几何默认走加权混合 OIT（`--no-oit` 退回物体级远到近排序）；默认 4× MSAA 离屏解析（`--msaa 1/2/4/8`，`--msaa 1` 与旧版逐字节一致）；支持 glTF 节点 TRS 动画（STEP/LINEAR/CUBICSPLINE、循环与暂停、动画包围盒、动画附着灯）、GPU 线性混合蒙皮（多 skin、逐关节调色板、逐关节影响包围盒、`--no-skinning`）、GPU 相对变形目标（POSITION/NORMAL/TANGENT 增量、权重动画、多目标混合、`--no-morph`）与异步资产加载（worker 线程解码 + 按字节/时间双预算分帧上传 + 一帧内运行期替换，`--no-async-load`、`--load-budget`、`--load-slice`、`--load-during`），以及 GPU mip 生成（计算着色器逐级 2×2 盒式平均 + 拷贝 pass，`--no-gpu-mip` 回到 CPU 链、`--mip-probe` 质量探针）、KTX2/BasisU 压缩纹理（UASTC/ETC1S→BC7、原生 BC7/RGBA8、完整 BC7 链直传，`--no-ktx2` 回到 RGBA8 + 生成链）与 Draco 几何压缩（`KHR_draco_mesh_compression` 在 worker 内解码并注入 accessor，`--no-draco` 用于排障）与后处理（线性 HDR 上的 Bloom 软膝阈值 + 6 级半分辨率金字塔、tonemap 内合成，sRGB LDR 上的单档 FXAA，`--no-bloom`/`--no-fxaa`/`--bloom-threshold`/`--bloom-intensity` 与 `[`/`]` 运行期曝光）与多级 LOD/剔除（`MSFT_lod` 的 node 级链导入、按屏幕覆盖误差的每帧无状态选级、整链低于末端下界不绘制、compute 剔除探针，`--no-lod`/`--lod-max-level`/`--lod-debug`/`--cull-probe`）与规模场景基准/长稳（自产 `scale_block.glb` 1,202,284 B / 4,203 图元 / 542 条 LOD 链 / 820,966 三角，分档预算、`--benchmark-poses` 多位姿遍历、场景普查与常驻显存账本、`--heartbeat` 心跳、`out/m3-10-regress.sh` 同会话 ±10 % 回退门禁与 10 分钟长稳）；具备轨道/飞行相机、视锥剔除、2 帧在飞、截图与统计。M0 的 DXIL 签名与 Alt-Tab 专项等硬化项仍待完成，后续里程碑设计保留在文档中。

## 目标

- 以 glTF 2.0 为资产入口，可直接查看和渲染游戏模型。
- 基于 SDL3 GPU API，Windows 上优先走 D3D12，后续可扩展到 Vulkan / Metal。
- 先建立可验证的最小垂直切片（窗口 → 设备 → 着色器 → 模型 → PBR → 色调映射），再扩展功能。
- 保持模块边界清晰，渲染数据与 GPU 资源生命周期可追踪，避免一次性堆功能。

## 当前实现（M1/M2/M3-01～M3-10）

已落地并实测：

- vcpkg manifest + `x64-windows-static` 静态 CRT；CMake preset 构建 `mr_core`、`mr` 与四个测试目标（`mr_math`、`mr_gltf`、`mr_render`、`mr_loader`）。
- 构建期 Slang → DXIL + SPIR-V；DXIL 由 D3D12 加载，SPIR-V 目前仅编译校验。运行时着色器为 `scene`、`scene_morph`（仅 vertex）、`scene_skin`（仅 vertex）、`scene_skin_morph`（仅 vertex）、`oit`（仅 fragment）、`shadow`、`shadow_morph`/`shadow_skin`/`shadow_skin_morph`（仅 vertex）、`sky`、`sky_cube`、`tonemap`、`shadowmap_debug`、`overlay_line`、`ibl_filter`、`brdf_lut` 的 vert/frag 与 `mip_filter`（compute）、`mip_copy` 的 vert/frag 与 M3-08 的 `bloom_prefilter`、`bloom_downsample`、`bloom_upsample`、`fxaa` 的 vert/frag 与 M3-09 的 `cull`（compute），共 37 个入口 / 74 份产物（构建目录另有 4 个从不加载的 `ibl_env.*` 残留）；六个顶点变体通过 `MR_MORPH`/`MR_SKINNING` 预处理器复用基础着色器，片元完全共用，OIT 合成与 bloom prefilter 共用 `shaders/include/oit_resolve.slang`。
- SDL3 窗口（可缩放、高 DPI、最小尺寸、F11 无边框全屏）、D3D12 设备、VSYNC 交换链；2 帧在飞、槽位 fence 回收、resize 目标延迟释放。
- glTF 2.0 导入：GLB/GLTF、节点层级、TRS/matrix、多 primitive、interleaved/normalized/sparse accessor、uint8/16/32 索引、缺法线生成、负缩放绕序修正、Unicode 路径与资产根约束；M3-01/M3-02 起导入节点动画与 `skins`（joints、inverseBindMatrices、JOINTS_0/WEIGHTS_0，最多 4 影响）；M3-03 起导入 `mesh.primitives[].targets` 与 `mesh.weights`（相对 POSITION/NORMAL/TANGENT 增量、逐节点权重切片）；M3-06 起纹理可来自 `KHR_texture_basisu` 的 KTX2，M3-07 起 `KHR_draco_mesh_compression` 在 worker 内解码并按 accessor 声明注入几何。
- PBR 材质：baseColor、metallic/roughness、normal、occlusion、emissive；OPAQUE/MASK/BLEND、双面；缺图使用默认纹理。纹理按槽位区分 sRGB/线性，mip 链默认由 GPU 计算着色器生成（M3-05；`--no-gpu-mip` 回退 CPU 链），sampler 缓存。M2-08 起支持 `KHR_texture_transform`（五槽位独立 offset/rotation/scale，MASK 阴影复用变换后的 baseColor UV）与 `KHR_materials_emissive_strength`（导入时乘进 emissiveFactor）。
- 渲染：GGX/Smith/Schlick 方向光 + 点光/聚光 + 环境光（IBL split-sum 或半球近似）、法线贴图、顶点色、自发光；HDR `R16G16B16A16_FLOAT` + `D32_FLOAT`，天空立方图背景，线性 HDR 上先做 Bloom 合成再走 ACES（M3-08），交换链 UNORM 时手动做一次 sRGB 编码、其后 FXAA。
- 天空盒：启动时逐面逐 mip 离屏渲染解析天空（`sky_cube.slang`）得到常驻 512²×6 面×8 mip `RGBA16F` 立方图（48 个 pass、Release 约 2.2–3.0 ms、16.00 MiB）；`sky.slang` 用逆 VP 求视线方向后采样该立方图，因此背景与 IBL 同源。天空是主 HDR 通道的第一笔（M2-07 起），以远平面（NDC `z = 1.0`）+ 深度测试 `LESS_OR_EQUAL`、关闭深度写铺满背景，随后才开始不透明/半透明批次；`--no-ibl` 不影响天空，生成失败则跳过天空绘制并退回清景色。
- IBL：以天空立方图为源，离屏预计算余弦加权辐照度立方图（32²、源 mip 2）、GGX 重要性采样镜面预过滤立方图（128²×8 mip）与 BRDF LUT（256² `R16G16_FLOAT`），55 个 pass、Release 约 8.4–9.1 ms、常驻 1.30 MiB；`--no-ibl` 或任一环节失败回退半球环境光，并用 1×1 占位贴图保证采样器绑定合法。
- 阴影：光空间 AABB 拟合的正交投影、texel snapping、世界空间 normal offset、深度 bias、3×3 PCF；`D32_FLOAT` shadow map（256–4096 可调），alphaMask 投射；参数经 CLI 调整。调试视图含灰度阴影因子、阴影图深度色带（等比、边框）与光源视锥/场景 AABB 线框叠加。
- 点光/聚光（M2-07）：读取 `KHR_lights_punctual`，按节点世界矩阵生成实例；第一个 directional 取代内置太阳并拥有唯一阴影，其余灯按 `intensity/max(dNear,0.5)²` 保留最多 8 个，range 不可达直接丢弃。scene/oit 共用 PS `b2, space3` 的 `SceneLightsPS`（528 B），point/spot 按 `1/d²` + UE4 range 窗 + spot `smoothstep` 着色；`--no-gltf-lights` 完全退回内置太阳，`--light-scale` 校准导入强度。
- 半透明：默认加权混合 OIT——主 HDR 通道之后另开一个通道，透明几何以 `RGBA16F`（`color·α·w, α·w`）+ `R16G16_FLOAT`（`w, ln(1-α)`）两张全屏目标做 `ONE/ONE/ADD` 累加，关闭深度写、深度 `LOADOP_LOAD` 复用主通道结果，合成折进 tonemap 通道；覆盖度取 `1 - exp(Σln(1-α))` 因此多层叠加不会变淡，权重上界 1 保证 fp16 不溢出。`--no-oit` 退回 M1 的物体级远到近排序；BLEND 不投射阴影但透明表面自身照常采样阴影与 IBL。
- MSAA（M2-09）：`--msaa 1/2/4/8`（默认 4），主 HDR 与 OIT 累加通道在 N× `RGBA16F`/`D32_FLOAT`/`R16G16_FLOAT` 目标上光栅化后 `STOREOP_RESOLVE` 到 1× HDR/累加/权重目标；深度复用多采样目标且不 resolve，tonemap 只采样 1× 结果。启动时用 `SDL_GPUTextureSupportsSampleCount` 查询并按 8→4→2→1 回退；scene/OIT/sky/overlay 管线采样数跟随配置，shadow/tonemap/debug 固定 1×。`--msaa 1` 不分配多采样资源，输出与旧版逐字节一致。
- 性能基准（M2-10）：`benchmark_showcase.glb`（62 primitive / 10 材质 / 6 灯）与 `oit_layers_300.glb` 压力资产；`--benchmark` 输出 CPU/record/GPU 提交跨度/墙钟统计与 draw 数，`--camera-yaw/pitch/zoom` 可脚本化取景。参考硬件 1080p 4× 的 GPU 提交跨度中位数 0.45 ms（预算 4.0 ms），墙钟 2.72 ms / 368 FPS；全部 M2-09 像素基线与开关对照无回退。GPU 数字是串行化 submit→fence 跨度，非逐 pass 时间。
- 节点动画（M3-01）：glTF `translation`/`rotation`/`scale` 通道，STEP/LINEAR/CUBICSPLINE 采样（旋转最短路径、cubic 后归一化、首尾钳制）；节点表按父先于子合成世界矩阵，带 `matrix` 的节点跳过但子节点继承。`animation_showcase.glb` 有 `showcase`（6 s）与 `idle`（3 s）两个 clip，t=0 与 `--no-animation` 逐字节一致。播放支持 `--animation NAME|N`、`--animation-time`、`--animation-speed`、`--animation-paused`、`--no-animation-loop`，运行期 Space/Left/Right/R/L；`--screenshot` 自动暂停。初始化以关键帧+相邻中点（上限 256）求动画包围盒，逐帧更新图元 AABB 与附着灯；关键光方向变化时重算阴影矩阵，灯选择固定。
- GPU 蒙皮（M3-02）：导入 glTF `skins` 的 joints/inverseBindMatrices 与 JOINTS_0/WEIGHTS_0（每顶点最多 4 影响、权重归一化、非法影响剔除与 joint 0 回退）；顶点布局扩展到 96 B。调色板 `M_j = world(joint) * inverseBind` 按蒙皮节点分配连续区间，实例载荷新增 `skinOffset`（144 B），2 帧在飞各一套 storage/transfer buffer，经 vertex `t0, space0` 绑定。蒙皮 scene 管线与蒙皮阴影管线按变体创建，OIT 复用蒙皮顶点着色器；逐关节影响 AABB 经调色板变换后用于剔除/取景。`skinning_showcase.glb` 的两根柱在动画下平滑弯曲，t=0 与 `--no-animation`、`--no-skinning` t=0 逐字节一致；`--no-skinning` 关闭蒙皮用于 A/B。
- 变形目标（M3-03）：导入 glTF `mesh.primitives[].targets` 的相对（additive）POSITION/NORMAL/TANGENT 增量与 `mesh.weights`，按「几何块」共享增量（同 mesh 的多 primitive 与复用该 mesh 的节点共用一份），每节点得到一段扁平权重切片；权重策略是先钳到 `[0,1]`、只在总和 >1 时整片归一化，`weights` 动画通道采样进同一切片。GPU 侧按（是否蒙皮 × 是否变形）生成四个顶点变体（`scene`/`scene_morph`/`scene_skin`/`scene_skin_morph`，`shadow` 同族），由 `selectVertexVariants()` 依场景惰性创建（每变体 6 条 scene + 1 条阴影），增量常驻一个 storage buffer、状态块（头部 float4 + `ceil(target/4)` 个权重 float4）每帧上传；顶点里先 morph 后 skin，法线/切线取增量叠加后归一化。包围盒用与权重无关的保守上界（基盒 ∪ 各目标满权盒）供剔除与阴影拟合。`--no-morph` 退回非变形管线且不分配 morph 缓冲；绝对目标、非法 accessor 与超过 16 目标/32 MiB 的部分按设计丢弃并 warning，被丢目标保留权重槽。`morph_showcase.glb`（6 个几何块 / 15 目标 / 0.20 MiB 增量 / 3 s 权重 clip）在 t=0 与 `--no-morph`、`--no-animation` 逐字节一致，t=1.5/2.25 的形变像素差异局限于变形网格。
- 异步加载与运行期替换（M3-04）：`asset::AssetLoader`（`src/asset/loader.*`，单条懒启动 worker 线程，是 `asset::loadGltf` 的唯一调用者，绝不触碰 GPU API）负责解码，`request/cancel/poll/pending/stop` 五个入口配六态状态机 `Queued/Decoding/Ready/Failed/Cancelled/Discarded`；**解码不可中断**，取消的语义是丢弃结果。渲染侧只有一个「待上传槽」，后到的 `Ready` 取代正在分帧上传的旧槽（latest-wins），失败只 `logError` 并保持当前场景。`PendingScene` 按 `Vertices → Indices → MorphDeltas → Images → Done` 五个相位推进，`gpu::Device` 为此新增分块、非阻塞上传 API（`uploadBufferRange`、`uploadTextureMipLevels(firstMip,count)`、`uploadComplete`、`releaseUpload`），提交只 acquire fence 不 wait。两个正交预算缺一不可：`--load-budget KiB`（默认 8192）限一帧的 GPU 字节，`--load-slice MS`（默认 4）限一帧的 CPU 墙钟——实测只有字节预算时加载帧仍 p95 110.94 / max 214.88 ms，因为瓶颈是 CPU mip 过滤；为此把 1..N 级的过滤按 32 行一条带切开（level 0 的拷贝仍原子，分带逐位精确）。换入在一帧内完成：等自有 fence（实测恒 0.00 ms）→ 旧图片纹理进 `RetiredTargets` 延迟销毁队列（替换路径从不调用 `SDL_WaitForGPUIdle`）→ 场景与派生 CPU 状态整体替换 → 补齐管线变体 → `releaseSceneCpuCopies()` 归还顶点/索引/图片/增量的容量（`load_stress.glb` 实测 79.31 MiB）。首个槽就绪前只画天空 + tonemap，`--frames`/`--benchmark` 只计已就绪的帧。`load_stress.glb`（9.13 MB、145.98 MiB 上传、97 作业）下解码 250–450 ms 期间主循环 231–270 FPS 持续出帧，上传窗口 121–147 帧、最重单帧 16.00 MiB / ≤29.5 ms（对照去预算后 87.31 MiB / 318–359 ms），换入后稳态墙钟 1.60 ms（623 FPS）。23 个截图用例的异步与 `--no-async-load` 逐字节一致，六份基线与 23 个既有 DXIL 不变。`--no-async-load`、`--load-during <frame=path>` 与 F3 为验证/退路入口。
- GPU mip（M3-05）：`render::MipGenerator`（`src/render/mip.*`）默认接管图片 mip 链——对每级派发 `mip_filter` compute（2×2 盒式平均、法线贴图重归一化、sRGB 由源 SRV 硬件解码、线性目标按 CPU 规则预量化）写 scratch，再以 `mip_copy` 全屏三角形逐 texel 渲染进目标 mip（RTV 完成 sRGB 编码）。level 0 的传输拷贝与整链生成在同队列背靠背提交，一个视图一条命令缓冲、一个 fence；异步路径把整链作为一个作业（`PendingUpload.retained` 持住 scratch 到同一 fence 过期），`--load-budget` 按链字节记账。`--no-gpu-mip` 回到 M3-04 的 CPU 链，`--mip-probe` 六个合成用例逐级对比两条链。`load_stress.glb` 的上传窗口 121–147 → **11 帧**，上传帧 CPU max 14.7–29.5 → 8.58–9.64 ms；8 个视图 / 85 级共生成 30.67 MiB（暂存 92.00 MiB，8 个作业）。23 个截图用例的 GPU mip 异步与 `--no-async-load` 输出逐字节一致。
- KTX2/BasisU（M3-06）：`src/asset/ktx2.*` 用 libktx 在 worker 线程读入 KTX2，UASTC/ETC1S 转 BC7、原生 BC7 直传、原生 RGBA8 取 level 0；`KHR_texture_basisu.source` 优先并回退核心 `texture.source`。完整 BC7 链随纹理一次上传、不走 `mip_filter`；缺级与 `--no-ktx2` 转 RGBA8 level 0 交给现有链。坏文件/不支持格式报出格式名。`ktx2_showcase.glb` 的 KTX2 与同像素 PNG 孪生、异步与 `--no-async-load` 截图均逐字节一致；KTX2 与 `--no-ktx2` 最大差 51 / mean 0.0056 / 5,191 px（0.563%）。首次 libktx 初始化 Release 25.1–37.0 ms，同进程第二次 0.91 ms。
- Draco（M3-07）：`src/asset/draco.*` 在 worker 线程解码 `KHR_draco_mesh_compression`，按扩展 uniqueId 取属性、用 `ConvertValue` 写成 accessor 声明的 componentType、索引统一 uint32，再追加为合成 bufferView 并改写 accessor 偏移/计数；后续 `AccessorDecoder`、上传、蒙皮/morph 与渲染路径零改动。只接受带 indices 的 TRIANGLES 且禁止 morph targets，坏位流/越界/缺属性/非三角形整份失败并带 `mesh[i] primitive[j]`。`draco_showcase.glb`（612,100 B）与未压缩孪生（824,408 B）的 720p 截图、异步与 `--no-async-load` 均逐字节一致；Release 解码 13.52 ms、导入 31.34 ms（raw 9.30 ms），1080p 4× 1.94 vs 2.02 ms；`--no-draco` 退出码 1 并提示原因。六份基线与 56/56 着色器产物不变，Debug 八套件 0 验证错误。
- 后处理（M3-08）：`renderContent` 之后在线性 HDR 上做 Bloom——半分辨率 prefilter 以软膝阈值（`knee = 0.6 × threshold`，亮度取曝光之后的值，故阈值以「屏幕上的白」为单位）筛出亮部，5 次 13-tap 降采样与 5 次 9-tap tent 升采样在 6 级 `RGBA16F` 金字塔上原地累加，合成折进 tonemap 成 `ACES((hdr + intensity · bloom) · exposure)`；tonemap 写出 sRGB 编码的 LDR 离屏目标后再过一档自写 FXAA（3×3 邻域亮度、阈值 1/6、方向跨度上限 8）才到交换链或截图目标。OIT resolve 抽成 `oit_resolve.slang` 纯函数后由 prefilter 与 tonemap 共用，透明画面在两条路径上一致。`--no-bloom`/`--no-fxaa` 互不依赖（两者都关与 M3-07 逐字节一致），`--bloom-threshold`/`--bloom-intensity` 与运行期 `[`/`]` 曝光；`--shadow-map-debug` 绕过整条后处理。CPU 参考常量与函数在 `src/render/post.h`。1080p 4× 下 draws 12 → 24、GPU 提交跨度中位数 0.67–1.74 ms（预算 4.0 ms），每帧槽显存 720p 5.87 MiB、1080p 13.18 MiB。
- 多级 LOD 与剔除（M3-09）：按厂商扩展 `MSFT_lod` 的 **node 级**用法导入链（LOD0 节点的 `extensions.MSFT_lod.ids` 给后续级别、`extras.MSFT_screencoverage` 给逐级覆盖率**下界**、键名大小写不敏感、缺 `extras` 用 `{0.5, 0.2, 0.01}`、级别上限 4 且裁前 4 级时同步截断阈值），任一合格条件不符整链作废并 warning 而资产仍算加载成功（含 skin/morph 禁制、ids 越界、嵌套与重复认领）。选级是纯函数：`coverage = radius / (distance · tan(fovY/2))`，`radius` 取链的级别 0 世界 AABB 求并后的包围球半径，第一个 `coverage >= threshold[i]` 的级别获胜，无匹配则整链不绘制；**不做时间迟滞**，因此 16:9 下选级与视口尺寸无关、截图确定性可复现。`buildDrawList` 的唯一入口条件是 `primitive.lod >= 0`，判定顺序为「阴影候选 → 相机视锥 → LOD 丢弃计数」，冻结式 `各级绘制 + lod culled + 视锥剔除 == 打标图元数`。`shaders/cull.slang` 的 compute 探针把视锥/覆盖率/阴影候选复制成 GPU 判定（12 个平面、48/48/240 B 结构以 `static_assert` 钉死、逐图元打包字），`--cull-probe` 在 20 个确定性位姿上三方对照 GPU、CPU 参考与真正的绘制列表；结果不驱动绘制。`--lod-debug` 复用 `overlay_line` 画选中级别的世界 AABB（512 框上限，是本项目第一份每帧重写的顶点缓冲）。`lod_showcase.glb`（12 链 × 3 级、全 LOD0 27,650 三角）默认机位 `lod 3/2/4/0`、画 8,642 三角（−68.7 %）、相对全 LOD0 只差 1.814 % 像素；`--no-lod` 与 LOD0 孪生资产逐字节一致，M3-08 的 23 用例矩阵 23/23 不变。1080p 4× 的 GPU 提交跨度中位数三臂 1.29–1.52 ms 互相覆盖——省下的是统计量而非毫秒。
- 规模场景基准与长稳（M3-10）：`tools/generate_scale_assets.py` 用固定 seed 与整数步长自产四个资产——`scale_block.glb`（1,202,284 B，4,208 节点 / 4,203 图元 / 13 材质 / 6 图 / 2 sampler / 3,119 常驻实例 + 3,023 阴影实例 / 542 条 `MSFT_lod` 链共 1,626 级 / LOD0 820,966 三角（全级 917,990）/ 上传 5.86 MiB）、剥掉 LOD 的孪生 `scale_block_lod0.glb`，以及低配档 `scale_block_small.glb` 与 `scale_block_small_lod0.glb`；重跑逐字节稳定，孪生门 `--no-lod` 与 LOD0 资产的截图和计数器逐字节/逐字段一致。新增三件只读仪器：`logSceneSummary`（初始化与每次换入打印场景普查）、`logResidentMemory`（12 类常驻显存账本，初始化/换入/`--benchmark` 尾部/心跳各一次）与 `--heartbeat N`（每 N 个已呈现帧一行 Soak 统计 + 账本）；`--benchmark-poses N` 由纯函数 `render::benchmarkPoses` 生成 N 个等分位姿（奇数位街面、偶数位俯瞰），每位姿复位相机后各自 warmup/采样并打印 `Benchmark pose i/N result`，末尾给 GPU 中位数的中位数、最差位姿、GPU max、墙钟与街面剔除/三角形降幅。分档预算：主档 1080p 4× 8 位姿中位 GPU ≤16.7 ms、最差位姿与墙钟 ≤33.3 ms，低配档 720p 2× 中位 ≤33.3 ms，常驻 ≤1.5 GiB，首次就绪 ≤3.0 s；实测主档 GPU 中位数 3.10–3.30 ms、最差位姿 7.27–7.80 ms、墙钟 5.90–6.04 ms（166–169 FPS）、常驻 524.31 MiB、首次就绪 141.31–154.61 ms，低配档中位 1.49–1.73 ms、218–241 FPS，街面剔除最差 58.50 %、三角形降幅中位 64.10 %。`out/m3-10-regress.sh [--freeze]` 冻结 `out/m3-10-baseline.txt` 的 70 个键（主档 8 位姿 × 3 轮、低配档 3 轮、13 臂开关矩阵、账本/普查/首次就绪），默认模式在同会话重测并逐键比对：计数器与账本（±0.05 MiB）精确、稳态时延允许 ±10 % 加测量地板，31 条判据全过。`--cull-probe` 新增 4,203 图元 / 542 链的规模臂，贴地俯视把 4,185 个图元送进视锥外、街面剔除 738–959 个、LOD 丢弃 1,002–1,614 个，20 位姿三方对照全过。`out/m3-10-soak.sh` 以 Release 720p 4× `--novsync` 隐藏运行 165,000 帧 / 634.10 s（260.2 FPS 均值、33 次心跳），`retired groups` 恒 0、账本 254.79 MiB 34 次采样不变、RSS 137.3 MiB 相对第三个样本漂移 −2.56 %，补上 M0 遗留的 10 分钟长稳；随后 Debug `--gpu-debug` 跑 `--lod-debug` 与三次 `--load-during` 换入（每次等待销毁组 0）0 验证错误，CTest Debug/Release 4/4。第三方场景用 `MODEL=`/`POSES=`/`SIZE=` 换资产与口径，`assets/models/external/` 为放置目录。
- 场景：世界 AABB 视锥剔除；不透明按双面/材质分组并把同段几何 + 同材质的节点合成实例流（OIT 路径下透明段同样合批，`--no-oit` 保持逐对象远到近）；轨道/飞行相机，失焦释放鼠标。
- 诊断：Debug 默认 GPU 验证层；加载耗时、上传字节、draw/visible/culled、阴影 draw 数、FPS 与帧耗时日志；M3-04 起另有 `Async load queued`/`Async decode ready`/逐帧 `Upload frame N`/`Scene swap`/`Upload window`/`Swap split`/`CPU copies released`。BMP 截图。

已知限制：天空与 IBL 环境都来自启动时生成的程序化天空立方图，不支持外部 HDR 全景/立方图资产，也不支持运行期切换环境（样本数/尺寸为编译期常量，天空立方图常驻 16 MiB）；后处理只有固定 6 级的 Bloom 与单档 FXAA（M3-08：无 firefly clamp、无 lens dirt/时间抖动/跨帧累积、无自动曝光与眼适应、开关启动时固定只有曝光可运行期调、FXAA 对 MASK 镂空与 1× 透明边缘改善有限、金字塔被原地改写不能复用），无 TAA/SMAA/CMAA；MSAA 只做几何覆盖抗锯齿（无 alpha-to-coverage/sample shading/深度 resolve），MASK 与阴影贴图不额外平滑，OIT 的 MSAA 合成是近似，采样数启动时固定，8× 4K 目标约 3.3 GiB；无动画混合/事件/时间轴 UI/倒放，动画仅支持节点 TRS 与 morph 权重两类轨道且 matrix 节点不参与 TRS，`KHR_animation_pointer` 跳过，动画包围盒采样上限 256 个关键帧+中点（cubic 过冲可能漏检），动画绕序符号变化不自动修正，关键方向光动画路径尚未被夹具做像素级覆盖；蒙皮仅线性混合（无对偶四元数），每顶点超过 4 个影响与 `JOINTS_1..n` 被忽略，法线/切线用混合矩阵线性部分（非逐关节逆转置）变换，强非均匀关节缩放下有偏差，不做 CPU 蒙皮回退、调色板压缩或蒙皮实例合批，调色板静止时也每帧上传，单 skin 1024 关节/全局 65536 矩阵超限回退，蒙皮网格节点自身 TRS 按规范忽略；morph 只支持相对增量（`targetAttributes` 绝对目标按属性丢弃），只有 POSITION/NORMAL/TANGENT 三类（无 UV/颜色/自定义属性与纹理式 morph），每图元 16 目标/全场景 32 MiB 增量上限，无目标名与 shape-key 选择，无量化压缩（M3-04 起 CPU 侧增量在换入后释放，双侧并存只持续到上传完成），包围盒取与权重无关的保守上界（最小姿态下剔除偏保守），morph 图元按 `morphed` 标志单独成批；异步加载的解码不可中断（取消只是丢结果，延迟上界为该任务剩余解码时间），只有一个待上传槽、无优先级与可见性排序，被 latest-wins 取代的槽已提交字节白花，2048² 的 level 0 拷贝仍是 16 MiB 原子块，CPU 派生状态仍在主线程，无按路径键控的注册表与跨模型去重、无加载进度显示；GPU mip 以整条视图链为原子作业（最重的 2048² 视图仍是 16 MiB level 0 拷贝 + 5.33 MiB 生成同帧提交），scratch 每视图临时分配（最大约 8 MiB）且不跨作业复用，过滤固定 2×2 盒式、无法线贴图之外的特化，无 KTX2/BC 预生成 mip，生成失败时整条视图回退 CPU 链；KTX2 只接受 2D/单层/非立方图/非数组，BasisU 固定转 BC7（不按 GPU 选格式），原生 BC7 在 `--no-ktx2`/缺级时无法降级，同一图跨 sRGB/线性槽各存一份块，无 KTX2 立方图/数组/流式/运行期编码，首次转码有一次初始化延迟；Draco 只支持带 indices 的三角形、无 morph targets 与 sparse 属性，point cloud/线框/条带、`KHR_mesh_quantization` 组合与 meshopt 未实现，解码在 worker 内一次完成且不可中断，只承诺属性值逐位 + 三角形集合等价、不承诺索引流逐元素相同，有损量化误差不由渲染器补偿；阴影为单张关键方向光 shadow map、无 CSM，PCF 固定 3×3，低角度光下可能需按场景调 bias；点光/聚光只有关键方向光投影，punctual 灯无阴影/cookie/IES，上限固定 8 个且按加载时重要性截断、无 Forward+/分簇，directional 按 lux 与 point/spot 按 candela 的单位不一致、需 `--light-scale` 校准；半透明 OIT 是近似——异色多层按「权重平均 + 精确覆盖度」合成而非真前到后，fp16 累加极亮自发光多层可能丢精度，累加目标固定全分辨率（720p 约 21.1 MiB、1080p 约 47.5 MiB 额外显存），已与 4× MSAA 联合验证但合成仍非解析排序，BLEND 仍不参与阴影投射；实例化每帧全量重传实例缓冲（无脏区间/增量更新），未接间接绘制，GPU 剔除自 M3-09 起存在但只作为离线探针（`--cull-probe` 逐位姿复核判定，不驱动绘制、运行期每帧不跑），per-instance 颜色/材质覆盖仍留待后续；LOD（M3-09）无时间迟滞因此跨越阈值时可见 popping，每链一个包围球且由级别 0 的 AABB 求并（细长链被高估到精的一级），远处轮廓阴影随级别变粗、整链被丢时不再投影，视锥测试仍逐 primitive 不按链合并，`--lod-debug` 超 512 框静默截断，开关启动时固定、无运行期热切换与逐链 UI，材质级 `MSFT_lod`、LOD × 蒙皮/变形、meshlet/dither、遮挡查询与 `EXT_meshopt_compression`/`KHR_mesh_quantization` 未实现；材质扩展只支持 UV0（扩展 `texCoord` 非 0 时警告并回退），非均匀缩放下切线基是近似，clearcoat/sheen 等材质扩展未实现；缺切线使用导数 TBN；DXIL 未签名（依赖 Windows 开发者模式）；SPIR-V 运行路径未适配 SDL Vulkan 的合并图像采样器；性能基准的 GPU 数字是串行化 submit→fence 跨度、无逐 pass 计时，4K 墙钟波动大，尚无 CI 性能门禁与自动泄漏检测；规模基准（M3-10）用脚本合成场景而非真实游戏内容，绝对值跨会话漂移约 20 %，`out/m3-10-baseline.txt` 只承诺同机同驱动同二进制且默认模式下同会话重测比对，不构成跨机器预算；场景普查与常驻显存账本都是只读汇总，账本按尺寸×级数估算、不含 staging/交换链与 GPU 驱动自身开销；`--heartbeat` 计所有已呈现帧（含加载期天空帧）而 `--frames`/`--benchmark` 只计已就绪帧，两者不可直接换算；长稳只覆盖隐藏窗口 `--novsync` 的 634 s 单次运行，不含 Alt-Tab、反复退出重开与多显示器拔插；`--benchmark-poses > 1` 与 `--camera-*` 互斥（warning 后忽略相机参数），`--lod-debug` 的 512 框上限在 542 链的规模场景会静默丢框；第三方协议只换模型/位姿数/分辨率，不改判据表；10 分钟长稳已由 M3-10 补齐，通用管线缓存、Alt-Tab 专项与反复退出重开仍属 M0/M4 硬化缺口。具体进度见[实施清单](implementation-checklist.md)。

## 里程碑

- **M0**：工程基线、窗口、设备、交换链、着色器构建、深度测试、纹理立方体、约定测试（已完成；DXIL 签名、Alt-Tab 专项与反复退出重开等硬化项遗留）。
- **M1**：静态 glTF PBR 查看器，含相机、剔除、HDR/ACES、贴图、mip、截图与性能基线（已完成）。
- **M2**：阴影与 IBL、天空盒、实例化、逐像素半透明 OIT（M2-01～M2-06）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）已完成，M2 收尾。
- **M3**：节点动画（M3-01）、GPU 蒙皮（M3-02）、变形目标（M3-03）、异步加载/运行期替换（M3-04）、GPU mip 生成（M3-05）、KTX2/BasisU（M3-06）、Draco 几何压缩（M3-07）、后处理 Bloom + FXAA（M3-08）、多级 LOD/剔除（M3-09）与大场景基准/长稳（M3-10）已完成，M3 收尾；调试可视化（M3-11）待做。
- **M4**：Vulkan/Linux、Metal/macOS、DXIL 签名、发布打包与 CI。

## 默认技术决策

| 决策点 | 结论 | 说明 |
| --- | --- | --- |
| 图形后端 | SDL3 GPU API | Windows 首选 D3D12；Vulkan / Metal 留到后续里程碑 |
| 着色器 | Slang，构建期离线编译 | 用 vcpkg host 工具 `slangc` 生成 DXIL（D3D12）与 SPIR-V（校验/后续 Vulkan） |
| 资产格式 | glTF 2.0，GLB 优先 | 图片解码走 tinygltf 内置的 stb 回调，PNG/JPEG 先行 |
| 数学约定 | 右手系、+Y 向上、深度 `[0,1]` | GLM 使用 RH + ZO 投影；与 glTF 原生坐标一致 |
| 颜色管线 | 线性光照 + HDR 中间缓冲 | RGBA16F → ACES → 交换链；实测 D3D12 交换链为 `B8G8R8A8_UNORM`，在 tonemap 中手动 sRGB 编码 |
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
| libktx | 4.4.2 | KTX2 读取与 BasisU→BC7/RGBA8 转码 | 直接 |
| Google Draco | 1.5.7#1 | `KHR_draco_mesh_compression` 位流解码；离线编码工具另用编码能力 | 直接 |
| nlohmann-json | 随 baseline | tinygltf 的 JSON 解析依赖 | 传递 |
| stb | 随 baseline | tinygltf 默认图片解码（PNG/JPEG） | 传递 |

baseline：`45f9f39362a4c52e2b1fbe57b7e649db7f3d96d4`（本机 vcpkg 检出版本，见 `vcpkg.json`）。

## 不在初期范围内

- 延迟渲染、光线追踪、全局光照、体积云等高级渲染。
- 场景编辑器、ECS 框架、物理、音频、脚本系统。
- 移动端、Web、主机平台。
- glTF 的全部扩展（Draco、KTX2/BasisU 与已列材质扩展已按里程碑加入；其余扩展按需求逐步评估）。

## 术语

- **M0–M4**：里程碑编号，定义见实施清单。
- **Frame in flight**：CPU 已提交、GPU 可能仍在执行的帧。
- **HDR 中间缓冲**：线性浮点颜色目标，用于在色调映射前保留高动态范围。
- **cascade/CSM**：方向光级联阴影贴图。
