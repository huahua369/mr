# mr

面向游戏场景的轻量级 3D 渲染器。

技术栈：SDL3 GPU / Slang / GLM / tinygltf / vcpkg

当前状态（2026-10-24）：**M1 静态 glTF PBR 查看器已实现并验证，M2 方向光阴影、阴影调试、IBL 与天空盒已完成**。在 Windows D3D12 + DXIL 上加载 `.glb/.gltf` 场景，渲染金属度-粗糙度 PBR、完整材质贴图组合、alphaMask/BLEND、双面材质、方向光与基于图像的环境光（split-sum IBL），经 HDR + ACES 输出；具备 2048² 方向光阴影（PCF、normal offset、texel snapping）、shadow map 深度与光源视锥调试视图、GPU 预计算的天空立方图（背景与 IBL 同源）、辐照度/镜面预过滤/BRDF LUT、轨道/飞行相机、视锥剔除、2 帧在飞、截图和统计。M0 的若干硬化项（DXIL 签名、10 分钟长稳）仍待完成，详见[实施清单](docs/implementation-checklist.md)。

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
| `--width/--height N` | 初始像素尺寸，默认 1280×720 |
| `--hidden` / `--frames N` | 隐藏窗口 / 渲染 N 帧后退出，用于冒烟 |
| `--screenshot FILE` | 离屏渲染一帧到 BMP 后退出 |
| `--asset-root DIR` | 资产根，默认 exe 所在目录 |
| `--driver NAME` | 指定 SDL_GPU 驱动，如 `direct3d12`、`vulkan` |
| `--gpu-debug` / `--no-gpu-debug` | 强制开启/关闭 GPU 验证层；Debug 默认开启 |
| `--novsync` | 关闭垂直同步 |

## M1 能力

- **glTF 2.0**：GLB/GLTF、默认/指定 scene、父子节点、TRS 与 matrix、多 mesh/primitive；GLB 内嵌与外部 bin/图片；含空格与中文的路径。
- **顶点**：POSITION/NORMAL/TEXCOORD_0/TANGENT/COLOR_0；缺法线按面积加权生成；缺切线使用导数 TBN；支持 interleaved stride、normalized 属性、sparse accessor、uint8/16/32 索引。
- **材质**：baseColor、metallic/roughness、normal、occlusion、emissive 贴图与因子；alphaMode OPAQUE/MASK/BLEND；doubleSided；缺图使用默认纹理。
- **纹理**：PNG/JPEG；颜色贴图 sRGB、数据贴图线性；CPU mip 链（sRGB 感知平均、法线重归一化）；sampler 过滤/wrap 映射与缓存。
- **渲染**：GGX/Smith/Schlick 直接光 + 环境光（IBL 或半球近似）、法线贴图、顶点色、自发光；HDR RGBA16F、曝光 + ACES、交换链 sRGB 编码；天空立方图背景；不透明/半透明分通道。
- **场景**：世界 AABB 视锥剔除、不透明按材质/双面分组、透明按视深从远到近、每 draw 推送世界/法线/材质 uniform。
- **帧与资源**：2 帧在飞、每槽位独立 HDR/D32 目标与 fence；resize 后旧目标按在飞 fence 延迟释放。
- **诊断**：Debug 默认 GPU 验证层；加载耗时、上传字节、draw/可见/剔除数、FPS 与帧耗时日志；BMP 截图。

## M2 天空立方图（已完成）

- **生成**：启动时用图形管线逐面逐 mip 离屏渲染解析天空（`sky_cube.slang`，与 IBL 共用 `sky_common.slang`），得到常驻的 512²×6 面×8 mip `RGBA16F` 立方图，48 个 pass、Release 约 2.2–3.0 ms、常驻 16.00 MiB。选 512² 是因为 `pow(cosθ,512)` 的太阳盘半强度半径约 3.0°，256² 每面只有约 8 纹素半径会显出块状。
- **采样**：`sky.slang` 不再逐像素求值，只保留逆 VP 求视线方向 + `SampleLevel(mip 0)`，`SkyPSUniforms` 由 160 B 缩到 64 B（只剩 `inverseViewProjection`）。
- **与 IBL 同源**：辐照度与镜面预过滤直接以这张天空立方图为源（`cube-linear` 采样器，linear/linear + CLAMP_TO_EDGE、`min_lod = 0`、`max_lod = 1000`），背景与反射不可能不一致；IBL 侧 55 个 pass。
- **深度与顺序**：天空在不透明批次之后、透明批次之前绘制，全屏三角形输出 NDC `z = 1.0`，管线 `enable_depth_test = true` + `compare_op = LESS_OR_EQUAL` + 关闭深度写，因此只命中仍为清屏深度 1.0 的像素；绘制后重新向 PS 槽 0 推送 `SceneFramePS`，避免天空自己的常量缓冲污染透明批次。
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

## 验证现状（2026-10-24）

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
- M2-03 性能基线（1920×1080、隐藏窗口、1800 帧、`--novsync`、Release）：开启 IBL 约 2.10–2.19 ms/帧，`--no-ibl` 约 2.10–2.15 ms/帧，差异在噪声内；vsync 下稳定 60 FPS。IBL 为一次性启动开销（当时 91 pass、约 6.5 ms；M2-04 后剩 55 pass、约 8.4–9.1 ms）。
- M2-04 性能基线（同配置，同会话内对比）：绘制天空约 2.51–2.64 ms/帧、临时跳过天空绘制约 2.71–2.73 ms/帧，天空开销在测量噪声内（深度测试已剔除被几何覆盖的像素）；vsync 下 3000 帧稳定 60 FPS。绝对值与 M2-03 记录的 2.10–2.19 ms 不可直接比较——本机 GPU 时钟在不同会话间漂移约 20%，只有同会话内的开关对比可信。

## 已知限制

- 阴影为单张固定方向光 shadow map，无级联/CSM；PCF 固定 3×3 采样；低角度光下仍可能出现轻微 acne，需要按场景调 bias/normal offset。
- 阴影调试视图只覆盖当前固定光源与整张 shadow map；frustum 线框关闭深度测试（可透过几何看到），仅用于诊断，不属于最终画面。
- 天空为启动时生成的程序化立方图（512²×6 面×8 mip，常驻 16 MiB），不支持外部 HDR 全景/立方图资产，也不支持运行期改变光照。
- IBL 环境来自上述天空立方图而非外部 HDR 贴图；辐照度/预过滤只在启动时算一次，不支持运行期切换环境；样本数与贴图尺寸为编译期常量。
- 无 MSAA、Bloom/FXAA。
- 无动画/蒙皮/morph、点光/聚光、KTX2/BasisU、Draco。
- BLEND 已提前实现：按包围盒中心视深排序并关闭深度写，逐三角形排序/OIT 未做；BLEND 不参与阴影投射。
- 缺切线时使用屏幕空间导数 TBN，尚未接入 MikkTSpace。
- 10 分钟长稳、通用管线缓存与 Debug 断言仍为 M0 硬化缺口；运行期目标已使用 fence 延迟释放。
- DXIL 未签名，依赖 Windows 开发者模式加载；SPIR-V 仅做编译校验，Vulkan 运行路径未适配。
- 截图格式为 BMP；10/16 位 HDR 显示与色彩管理未做。

## 文档

- [文档索引与目标](docs/README.md)
- [架构分析](docs/architecture.md)
- [实施清单](docs/implementation-checklist.md)
- [构建与工具链](docs/build-and-toolchain.md)
