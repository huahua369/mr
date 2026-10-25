# mr

面向游戏场景的轻量级 3D 渲染器。

技术栈：SDL3 GPU / Slang / GLM / tinygltf / vcpkg

当前状态（2026-10-25）：**M1 静态 glTF PBR 查看器与 M2 全部十项已完成并验证**——方向光阴影、阴影调试、IBL、天空盒、实例化合批、逐像素半透明合成（OIT）、点光/聚光、材质扩展、MSAA 离屏解析与性能回归。在 Windows D3D12 + DXIL 上加载 `.glb/.gltf` 场景，渲染金属度-粗糙度 PBR、完整材质贴图组合、alphaMask/BLEND、双面材质、方向光、`KHR_lights_punctual` 点光/聚光、`KHR_texture_transform` UV 变换与 `KHR_materials_emissive_strength`，以及基于图像的环境光（split-sum IBL），经 HDR + ACES 输出；具备 2048² 方向光阴影（PCF、normal offset、texel snapping）、shadow map 深度与光源视锥调试视图、GPU 预计算的天空立方图（背景与 IBL 同源）、辐照度/镜面预过滤/BRDF LUT、同 mesh+材质的实例化合批、加权混合 OIT 半透明通道（`--no-oit` 可退回物体级排序）、默认 4× 的 MSAA 离屏解析（`--msaa 1/2/4/8`，关闭时输出与旧版逐字节一致）、轨道/飞行相机、视锥剔除、2 帧在飞、截图，以及 `--benchmark` 性能基准（参考硬件 1080p 4× 的 GPU 提交跨度中位数预算 4.0 ms，实测 0.45 ms）。M0 的若干硬化项（DXIL 签名、10 分钟长稳）仍待完成，详见[实施清单](docs/implementation-checklist.md)。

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
```

默认加载 `assets/models/pbr_showcase.glb`。也可以指定自己的模型：

```bat
out\build\x64-debug\bin\mr.exe --model assets\models\minimal_cube.glb
out\build\x64-debug\bin\mr.exe --model "assets\models\外部 资产\外部场景.gltf" --camera fly
```

### 相机与按键

- `Esc`：退出；飞行模式下先释放鼠标。`F11`：无边框全屏。`F12`：保存 `screenshot.bmp`。`C`：切换轨道/飞行相机。
- 轨道：左键拖动旋转，右键/中键拖动平移，滚轮缩放。
- 飞行：右键拖动捕获鼠标，`WASD` 移动，`Q/E` 下降/上升，`Shift/Ctrl` 调速，滚轮调速。

### 主要 CLI

| 参数 | 说明 |
| --- | --- |
| `--model FILE` | 加载 `.glb`/`.gltf`，默认为内置 PBR showcase |
| `--scene N` | 选择 glTF 场景索引；缺省使用文件默认场景 |
| `--camera orbit\|fly` | 初始相机模式，默认 orbit |
| `--exposure VALUE` | ACES 曝光，默认 1.1 |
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
| `--msaa N` | 离屏 MSAA 采样数：1/2/4/8，默认 4；`--msaa 1` 关闭并保持旧版输出 |
| `--no-gltf-lights` | 忽略 `KHR_lights_punctual`，完全退回内置太阳与无 punctual 灯（用于对比与回归） |
| `--light-scale K` | 缩放导入灯强度，0–1000，默认 1；不影响内置太阳 |
| `--width/--height N` | 初始像素尺寸，默认 1280×720 |
| `--hidden` / `--frames N` | 隐藏窗口 / 渲染 N 帧后退出，用于冒烟 |
| `--benchmark` | 预热后统计 CPU/record/GPU 提交跨度/墙钟与 draw 统计（默认 600 帧），与 `--screenshot` 互斥 |
| `--camera-yaw DEG` / `--camera-pitch DEG` | 覆盖自动取景后的轨道朝向，默认 35 / −22 |
| `--camera-zoom K` | 缩放自动取景距离，0.1–10，用于脚本化取景与部分剔除样本 |
| `--screenshot FILE` | 离屏渲染一帧到 BMP 后退出 |
| `--asset-root DIR` | 资产根，默认 exe 所在目录 |
| `--driver NAME` | 指定 SDL_GPU 驱动，如 `direct3d12`、`vulkan` |
| `--gpu-debug` / `--no-gpu-debug` | 强制开启/关闭 GPU 验证层；Debug 默认开启 |
| `--novsync` | 关闭垂直同步 |

## M1 能力

- **glTF 2.0**：GLB/GLTF、默认/指定 scene、父子节点、TRS 与 matrix、多 mesh/primitive；GLB 内嵌与外部 bin/图片；含空格与中文的路径。
- **顶点**：POSITION/NORMAL/TEXCOORD_0/TANGENT/COLOR_0；缺法线按面积加权生成；缺切线使用导数 TBN；支持 interleaved stride、normalized 属性、sparse accessor、uint8/16/32 索引。
- **材质**：baseColor、metallic/roughness、normal、occlusion、emissive 贴图与因子；alphaMode OPAQUE/MASK/BLEND；doubleSided；缺图使用默认纹理；`KHR_texture_transform` 五槽位独立 UV 变换与 `KHR_materials_emissive_strength`（M2-08）。
- **纹理**：PNG/JPEG；颜色贴图 sRGB、数据贴图线性；CPU mip 链（sRGB 感知平均、法线重归一化）；sampler 过滤/wrap 映射与缓存。
- **渲染**：GGX/Smith/Schlick 直接光 + 环境光（IBL 或半球近似）、法线贴图、顶点色、自发光；HDR RGBA16F、曝光 + ACES、交换链 sRGB 编码；天空立方图背景；不透明/半透明分通道。
- **场景**：世界 AABB 视锥剔除、不透明按材质/双面分组并合批实例化、透明按视深从远到近、材质 uniform 逐批次推送。
- **帧与资源**：2 帧在飞、每槽位独立 HDR/D32 目标与 fence；resize 后旧目标按在飞 fence 延迟释放。
- **诊断**：Debug 默认 GPU 验证层；加载耗时、上传字节、draw/可见/剔除数、FPS 与帧耗时日志；BMP 截图。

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
- **实例数据缓冲**：世界矩阵与法线矩阵不再是 per-draw 常量缓冲，而是 vertex slot 1 的实例速率顶点流（`sizeof(shader::SceneDrawVS) == 128`，8 个 `float4` 列属性，location 5..12）；深度-only 的 shadow 顶点输入只声明 5..8。两个顶点阶段的 `num_uniform_buffers` 由 2 降为 1，绘制改用 `SDL_DrawGPUIndexedPrimitives(..., instanceCount, firstIndex, 0, firstInstance)`。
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

## 验证现状（2026-10-25）

- Debug/Release 干净构建通过；CTest 3/3（`mr_math`、`mr_gltf`、`mr_render`）。测试入口 `out/test-*.bat` 现在先构建再 ctest，构建失败即退出，避免残留的旧测试二进制被当成「通过」；uniform 布局期望值只保留在 `src/render/shader_types.h` 的 `static_assert` 中。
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

- 材质扩展（M2-08）：`KHR_texture_transform` 的五槽位 UV 变换与 `KHR_materials_emissive_strength` 已接入 scene/OIT 与 shadow alphaMask。`material_extensions_showcase.glb` 的贴图球、MASK 板与 strength 4 自发光球显示正确，`--shadow-map-debug` 确认 MASK 镂空轮廓随变换投射。等价性：`uv_transform_extended` vs `uv_transform_baked` 720p Release 最大差 1 LSB、232 个像素不同（Debug 239 个均 ≤1 LSB）；带顶点切线的对照资产 1523 个像素差 1 LSB、仅 2 个超过 1（单像素最大 11）。六份无扩展 720p Release 基线逐字节一致。Debug/Release CTest 3/3；Debug `--gpu-debug` 下 showcase/uv extended 各 120 帧、切线资产 30 帧均 0 验证错误。Release 720p 3000 帧采样均值 pbr 630.6 FPS、showcase 631.8 FPS，与 M2-07 同量级。
- MSAA 离屏解析（M2-09）：`--msaa 1/2/4/8`（默认 4，`--msaa 3` 退出码 1），启动用 `SDL_GPUTextureSupportsSampleCount` 查询并按 8→4→2→1 回退（本机全档支持）。主 HDR 与 OIT 通道 resolve 到 1×，深度复用多采样目标且不 resolve。`--msaa 1` 与 M2-08 六份 720p Release 基线逐字节一致（pbr OIT/`--no-oit`、transparency OIT/`--no-oit`、lights、probe），`material_extensions_showcase` 也与 M2-08 展示基线一致。4× 相对 1× 的差异只在几何/透明边缘：pbr OIT 3585 px（单通道最大 180）、transp OIT 3745（131）、material ext 4005（116）、pbr/transp `--no-oit` 3585/3790；2× 2415（204）、8× 4169（180），画面内部无变化。对比图 `docs/images/m2-09-msaa-compare.png` 可见球体轮廓、地面网格与 OIT 玻璃边界变平滑。Debug `--gpu-debug` 下 pbr/transparency 各 120 帧 4× 0 验证错误；resize/最小化/全屏 4000 帧脚本 9 次目标重建、8 次尺寸变化、0 验证错误、退出码 0。Release 4K 1×/4×/8× = 107.7/87.3/88.3 FPS（4× 约 −19%），720p/1080p/1440p 各档差异在会话噪声内；4× 两帧在飞显存 1080p 约 458.8 MiB、4K 约 1835.2 MiB，8× 4K 约 3353.9 MiB。
- 性能与回归（M2-10）：`benchmark_showcase.glb`（62 primitive / 10 材质 / 6 灯）单帧 draws 12、shadow draws 9、batches 10；1080p 4× 三次重复的墙钟中位数 2.72 ms / 368 FPS，CPU 1.96 ms、record 1.93 ms、GPU 提交跨度中位数 0.45 ms（预算 4.0 ms）。720p/1080p 1/2/4/8× 墙钟中位数 1.35/1.33/1.44/1.54 与 2.44/2.84/2.72/2.89 ms；1440p 4× 4.98 ms；4K 1/2/4/8× GPU 提交跨度中位数 3.20/4.37/4.32/4.72 ms（4K 受 CPU/呈现主导）。1080p 4× 开关对照 2.84–2.92 ms（`--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl`，均 <10%）；`--camera-zoom 0.3` 得到 visible 46 / culled 16、draws 12→7。产品化 `oit_layers_300.glb`：1080p 4× OIT / `--no-oit` GPU 中位数 49.67 / 38.99 ms，OIT 与排序路径中心最大差 3/255、无 NaN。全部 720p Release 像素基线与 M2-09 逐字节一致；Debug `--gpu-debug` 基准场景 120 帧、300 层 60 帧 0 验证错误；resize/最小化/全屏 4000 帧退出码 0、9 次目标重建、0 验证错误。MSAA 显存估算 4K 4× 1835.2 MiB、4K 8× 3353.9 MiB 并触发 warning。

## 已知限制

- 阴影为单张关键方向光 shadow map（默认内置太阳，导入 directional 时由第一个接管），无级联/CSM；PCF 固定 3×3 采样；低角度光下仍可能出现轻微 acne，需要按场景调 bias/normal offset。
- 阴影调试视图只覆盖当前关键光源与整张 shadow map；frustum 线框关闭深度测试（可透过几何看到），仅用于诊断，不属于最终画面。
- 天空为启动时生成的程序化立方图（512²×6 面×8 mip，常驻 16 MiB），不支持外部 HDR 全景/立方图资产，也不支持运行期改变光照。
- IBL 环境来自上述天空立方图而非外部 HDR 贴图；辐照度/预过滤只在启动时算一次，不支持运行期切换环境；样本数与贴图尺寸为编译期常量。
- MSAA：只有几何覆盖抗锯齿，无 alpha-to-coverage、sample shading、深度 resolve，也没有后处理 AA（Bloom/FXAA/TAA 均未实现）；MASK `discard` 轮廓与阴影贴图不额外平滑（后者仍靠 PCF）；OIT 的 MSAA 合成是近似；采样数启动时固定，运行期不能切换；显存随采样数线性增长（8× 4K 约 3.3 GiB）。
- 点光/聚光：只有关键方向光投影，punctual 灯无阴影、无 cookie/IES；上限固定 8 个、按加载时重要性截断，无 Forward+/分簇或光源视锥剔除；directional 按 lux、point/spot 按 candela，单位不一致，需 `--light-scale` 校准；range 窗为 UE4 平滑近似，spot 半影为固定 `smoothstep`、无纹理调制。
- 无动画/蒙皮/morph、KTX2/BasisU、Draco。
- 半透明：默认加权混合 OIT（不做逐三角形排序）。它是近似——异色多层按「权重平均 + 精确覆盖度」合成，不等于真前到后；fp16 累加极亮自发光的多层可能丢精度；累加目标固定全分辨率，无低分辨率透明链路；已与 4× MSAA 联合验证（累加/权重逐样本 resolve），但合成仍不等于解析排序；BLEND 仍不参与阴影投射。`--no-oit` 退回 M1 的物体级远到近排序。
- 实例化：合批按 key 首现顺序排布，会打乱不透明批次的全局前到后顺序（只影响 overdraw，不影响画面结果）；实例缓冲每帧全量重传，无脏区间/增量更新；未接间接绘制与 GPU 剔除；per-instance 颜色/材质覆盖仍留待后续。
- 材质扩展：仍只支持 UV0，`KHR_texture_transform.texCoord` 或核心 `texCoord` 非 0 时警告并回退；非均匀缩放下切线基为近似，零面积变换回退原帧并警告；只覆盖五个核心 PBR 贴图槽，clearcoat/sheen 等扩展未实现。
- 缺切线时使用屏幕空间导数 TBN（带切线网格在 UV 变换下会逆变换切线基），尚未接入 MikkTSpace。
- 性能：`--benchmark` 的 GPU 数字是逐帧串行化的提交→fence 跨度，包含驱动/队列开销，不是流水线稳态的纯 GPU 时间，也没有逐 pass 数据；4K 墙钟受 CPU 提交与呈现影响、波动明显；基准夹具是合成场景；尚无 CI 性能门禁与自动资源泄漏检测。
- 10 分钟长稳、通用管线缓存与 Debug 断言仍为 M0 硬化缺口；运行期目标已使用 fence 延迟释放。
- DXIL 未签名，依赖 Windows 开发者模式加载；SPIR-V 仅做编译校验，Vulkan 运行路径未适配。
- 截图格式为 BMP；10/16 位 HDR 显示与色彩管理未做。

## 文档

- [文档索引与目标](docs/README.md)
- [架构分析](docs/architecture.md)
- [实施清单](docs/implementation-checklist.md)
- [构建与工具链](docs/build-and-toolchain.md)
