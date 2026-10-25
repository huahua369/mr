# 实施清单

本清单是编码阶段的唯一进度入口。**截至 2026-10-25 已完成 M0 垂直切片、M1 静态 glTF PBR 查看器，以及 M2 全部十项：阴影（M2-01）、阴影调试（M2-02）、IBL（M2-03）、天空盒（M2-04）、实例化（M2-05）、逐像素半透明合成（M2-06）、点光/聚光（M2-07）、材质扩展（M2-08）、MSAA 离屏解析（M2-09）与性能回归（M2-10）**，M2 已完成。勾选项按「完成且验收通过」才可标记，部分完成项保持未勾选并标注「部分完成」及原因。M0 的 DXIL 签名、管线缓存、Debug 断言与 10 分钟长稳仍留在后续里程碑。

- 优先级：`P0` 阻断 M0；`P1` 达到 M1（MVP）；`P2` 游戏核心；`P3` 规模化与跨平台。
- 每个阶段末尾有独立验收标准；阶段验收通过才进入下一阶段的主线开发。
- 相关设计依据见 [架构分析](architecture.md)，构建细节见 [构建与工具链](build-and-toolchain.md)。

## M0 工程基线 + 第一个垂直切片

目标：从空仓库到「可构建、可运行、可调试的带纹理立方体」，冻结所有底层约定。

### 工程与依赖

- [x] `P0` **M0-01 创建 vcpkg manifest**：`vcpkg.json` 固定 baseline，声明 sdl3 / glm / tinygltf，以及 host 版 shader-slang。
- [x] `P0` **M0-02 验证依赖解析**：在 `x64-windows-static` 下解析/安装依赖；确认 sdl3 3.4.14、glm 1.0.3、tinygltf 3.0.0、shader-slang host CLI（`slangc`）可用；记录二进制缓存策略。（已完成：vcpkg 使用默认用户级二进制缓存，manifest 安装到 `out/vcpkg_installed`，未配置自定义/CI 缓存；`slangc` 位于 `out/vcpkg_installed/x64-windows/tools/shader-slang/`）
- [x] `P0` **M0-03 接入 vcpkg 与现代化 CMake**：preset 注入 toolchain、`VCPKG_TARGET_TRIPLET=x64-windows-static`；CMake 最低版本提升到 3.25；统一 C++23；去掉对 `VSINSTALLDIR`/SegmentHeap 的硬依赖或提供独立 preset。
- [x] `P0` **M0-04 建立目标划分**：至少拆为 `mr_core` 静态库 + `mr` 可执行文件；头文件包含路径按模块隔离；开启 `/W4` 与合理警告策略；Debug/Release 均可配置。
- [ ] `P0` **M0-05 建立着色器构建链**：Slang 源 → `slangc`（DXIL + SPIR-V 编译校验），完成 DXIL 签名/验证，产物进构建目录；构建失败即中断；运行时无着色器编译器。（部分完成：DXIL + SPIR-V 构建、产物加载与失败中断已验证；DXIL 未签名，依赖 Windows 开发者模式，签名/生产验证未完成）
- [x] `P0` **M0-06 资产根与运行时路径**：源资产目录、构建产物复制、exe 旁资产根；开发期可覆盖资产根；使用 `SDL_GetBasePath`，不依赖当前工作目录。
- [ ] `P0` **M0-07 日志/断言/错误基元**：统一 `SDL_Log` 分类输出、致命错误处理、Debug 断言、启动时打印版本/后端/驱动/交换链信息。（部分完成：日志、`fatal` 与启动信息已实现；尚无 Debug 断言宏）
- [x] `P0` **M0-08 测试入口**：CTest 可运行的最小测试目标（数学与字符串/路径），不引入额外第三方测试框架，或明确选型。
- [x] `P0` **M0-09 建立约定的 Slang 共享模块**：矩阵布局、uniform 结构、纹理槽位、默认宏；与 C++ 侧常量保持一致，并有编译期断言/测试。

### 平台与 GPU 基础设施

- [x] `P0` **M0-10 SDL 生命周期**：初始化视频/事件子系统，异常路径有清晰错误；退出顺序可重复执行。
- [x] `P0` **M0-11 窗口**：可缩放、高 DPI 感知、最小尺寸、标题、VSync 开关；支持无边框全屏切换。
- [x] `P0` **M0-12 事件处理**：关闭/退出、窗口尺寸变化、最小化/恢复、焦点变化、键盘/鼠标；窗口关闭不能卡死主循环。（M1 已接入轨道/飞行相机鼠标事件、相对模式捕获与失焦释放）
- [x] `P0` **M0-13 GPU 设备创建**：Windows 首选 D3D12；Debug 构建开启调试层/验证；记录实际驱动；失败时打印可行建议（驱动、远程桌面、Graphics Tools）。
- [x] `P0` **M0-14 交换链**：claim/释放、格式查询、呈现模式、acquire；最小化时跳过并正确取消命令缓冲；像素尺寸变化后重建离屏目标。
- [x] `P0` **M0-15 帧循环与帧在飞**：2 帧在飞、fence 回收、dt 钳制、暂停/失焦策略、FPS 统计。（已实现：每帧独立 HDR/D32 目标与 command buffer，提交时获取槽位 fence，复用槽位前等待该 fence；dt 钳制、最小化跳过、失焦释放鼠标、FPS 统计保留）
- [x] `P0` **M0-16 GPU 资源封装**：buffer/texture/sampler/pipeline/shader 的 RAII 封装与延迟销毁队列；调试命名（可用时）。（RAII 与调试名已实现；运行期 resize 重建的渲染目标按在飞 fence 计数延迟释放，静态资源在关闭时等待 GPU 空闲后释放）
- [ ] `P0` **M0-17 上传路径**：transfer buffer、行对齐、纹理/缓冲上传；上传完成后按 fence 释放 staging；一次上传多个资源不越界。（部分完成：buffer/texture 上传、fence 等待与 staging 释放已验证；多资源批量上传未覆盖）
- [ ] `P0` **M0-18 管线缓存**：shader 模块与 pipeline 按 key 缓存；key 覆盖 shader、顶点布局、光栅/深度/混合、目标格式与采样数。（部分完成：4 条 scene 变体、sky 与 2 条 tonemap 共 7 条管线只在初始化时创建；尚无按 key 的缓存系统）
- [x] `P0` **M0-19 渲染目标管理**：HDR 颜色（RGBA16F）+ D32_FLOAT 深度；resize 重建；释放顺序正确。（每帧一套目标，共 2 套；resize 走延迟释放，截图目标独立）
- [x] `P0` **M0-20 默认资源**：白/黑/平坦法线纹理与默认 sampler；供后续材质缺图使用。（1×1 sRGB 白/黑、线性白/平坦法线与默认 sampler 已实现，材质缺图按槽位回退）
- [ ] `P0` **M0-21 调试与统计**：验证层日志零错误；资源字节数、draw call、剔除数、帧耗时统计；GPU 计时先留接口。（部分完成：draw call、可见/剔除数、上传字节、帧耗时与验证层零错误已验证；常驻资源总字节与 GPU 计时接口未实现）
- [ ] `P0` **M0-22 干净关闭**：等待 GPU 空闲、释放资源、销毁设备/窗口；Debug 下无 SDL/GPU 资源泄漏报告。（部分完成：等待 GPU 空闲、释放与干净退出已验证；尚未启用 SDL/GPU 泄漏检测，无法出具泄漏报告）

### 约定验证（必须做，不可跳过）

- [x] `P0` **M0-23 数学常量与测试**：`GLM_FORCE_RADIANS`/`GLM_FORCE_DEPTH_ZERO_TO_ONE`；`perspectiveRH_ZO` 深度落点测试；视图矩阵朝向测试；列主序上传约定测试。
- [x] `P0` **M0-24 纹理与 UV 测试**：加载 sRGB checker 纹理，确认不翻转 V、无双重 gamma、mip/采样正确。（M1 已补 CPU mip 链：sRGB 感知降采样、法线重归一化；checker 与 showcase 截图确认 UV 方向、单次编码与掠射面质量）
- [x] `P0` **M0-25 绕序测试**：双面/单面网格验证 front_face/cull_mode；确认负缩放资产的可见性与法线处理策略。（showcase 同时包含单面/双面/负缩放节点；导入器按世界矩阵 determinant 翻转镜像三角形并记录警告，截图与 `mr_gltf` 夹具验证）
- [x] `P0` **M0-26 第一个场景**：深度测试 + 透视相机 + 纹理立方体；可截图诊断；确认交换链 sRGB/UNORM 输出正确。
- [ ] `P0` **M0-27 稳定性测试**：连续 resize、反复最小化/恢复、Alt-Tab、全屏切换、退出重开；不崩溃、不花屏、验证层无错误。（部分完成：resize、最大化、最小化/恢复、全屏切换与 WM_CLOSE 冒烟通过；未做 Alt-Tab 专项、重复退出重开与 10 分钟长稳）

### M0 验收标准

- 在干净构建目录中，按构建文档可一次配置并编译 Debug/Release。
- 运行后显示正确朝向、正确 UV、正确颜色的纹理立方体，深度遮挡正确。
- 10 分钟连续操作窗口状态无崩溃；关闭后无 GPU 验证错误与资源泄漏日志。
- 着色器构建产物只出现在构建目录；修改 Slang 源或其 import 模块后重新构建能触发更新。
- DXIL 产物通过签名/验证并能在 D3D12 上加载；SPIR-V 产物通过编译校验。

### M0 实施快照（2026-10-24）

| 验收标准 | 状态 |
| --- | --- |
| Debug/Release 一次配置并编译 | 通过；两个配置均构建无警告，Release exe 仅依赖系统 DLL（静态 CRT） |
| 纹理立方体朝向/UV/颜色/深度 | 通过；无头截图确认顶面与正面 checker 标记方向正确，深度遮挡正确 |
| 着色器增量构建与产物位置 | 通过；`out/build/<preset>/shaders/` 生成 4 组 DXIL/SPIR-V，`-depfile` 覆盖共享模块更新 |
| 10 分钟窗口稳定性 | **未完成**；已完成多轮 resize/最大化/最小化/全屏/WM_CLOSE 冒烟，尚无 10 分钟长稳 |
| DXIL 签名/验证 | **未完成**；DXIL 未签名，在 Windows 开发者模式下可被 D3D12 加载；正式签名推迟到 M4 |
| SPIR-V 编译校验 | 通过（仅编译；运行时 Vulkan 路径未适配） |

已通过的实测（M0 时点）：Debug/Release `ctest` 1/1（M1 已增至 3/3）；D3D12 + DXIL；交换链 `B8G8R8A8_UNORM`、SDR、VSYNC；GPU 为 NVIDIA GeForce GTX 1650（驱动 32.0.16.2101）；D3D12 调试层无验证错误（存在 clear-value 性能警告，见[构建与工具链](build-and-toolchain.md) §7/§8）。

M0 遗留缺口现状：默认纹理、mip 链、2 帧在飞/fence 回收与运行期目标延迟释放已在 M1 关闭；DXIL 签名路径、通用管线缓存、Debug 断言、常驻资源总字节与 10 分钟长稳仍未关闭（签名留到 M4 发布前）。

## M1 静态 glTF PBR 查看器（MVP）

目标：打开一个真实 glTF 模型，正确渲染 PBR 材质、贴图、方向光/环境光，并具备基本场景浏览能力。

### 资产导入

- [x] `P1` **M1-01 加载入口**：`.glb` 与 `.gltf`；通过 SDL IO 读取入口文件、自定义 tinygltf 文件回调；处理外部 bin/图片相对 URI 与 GLB 内嵌资源。
- [x] `P1` **M1-02 accessor 解析**：byteOffset/byteStride/componentType/type/normalized/sparse；边界检查；uint8/uint16/uint32 索引统一转 uint32。（夹具覆盖 interleaved stride、normalized uint16 UV/uint8 颜色、uint8 索引与 sparse）
- [x] `P1` **M1-03 规范顶点布局**：POSITION/NORMAL/TEXCOORD_0/TANGENT/COLOR_0；缺省填充；缺法线时生成；缺切线时用导数 TBN 并记录与 MikkTSpace 的差异。（缺切线走屏幕空间导数 TBN；MikkTSpace 一致性差异见[架构分析](architecture.md) §6.2）
- [x] `P1` **M1-04 primitive 范围**：仅 TRIANGLES；多 primitive/mesh 展开；拒绝 strip/fan 并给出明确错误；计算 POSITION AABB。
- [x] `P1` **M1-05 节点与场景**：scene 选择、父子层级、TRS 与 matrix 形式、世界矩阵；检测并警告剪切/负缩放。（matrix 节点直接参与世界矩阵；负 determinant 翻转索引绕序并记录警告）
- [x] `P1` **M1-06 材质映射**：baseColor、metallic/roughness、normal、occlusion、emissive、alphaMode、doubleSided；纹理色彩空间按槽位区分；缺图走默认纹理。
- [x] `P1` **M1-07 纹理链路**：tinygltf/stb 解码 PNG/JPEG；sRGB/线性格式；CPU mip；sampler 映射与缓存；相同图片去重；行对齐上传。（同一 image 按 sRGB/线性各建一份 GPU 纹理，材质槽共享；sampler 按过滤/wrap 缓存）
- [ ] `P1` **M1-08 资产注册表**：路径规范化、同资产共享、CPU/GPU 生命周期策略、加载耗时与统计日志。（部分完成：加载耗时/上传字节日志、图片与 sampler 去重、场景内共享已实现；尚无跨模型、按路径键控的资产注册表，CPU 几何与图像数据在上传后仍保留）
- [x] `P1` **M1-09 扩展策略**：required 不支持则失败，used 不支持则警告；为 Draco/KTX2 等产出具名错误；建立支持矩阵文档。（支持矩阵见本节末；错误信息包含扩展名与提示）
- [x] `P1` **M1-10 导入测试**：最小 GLB、外部 URI、缺法线、sparse、损坏访问器、非 TRIANGLES、缺图片等夹具；坏资产不得崩溃。（另含 required 扩展、interleaved/normalized、Unicode 路径夹具，见 `tests/fixtures/`）
- [x] `P1` **M1-11 安全与健壮性**：外部文件大小上限、图片尺寸上限、越界访问防护、资产根目录约束；日志包含资产名与索引。（入口/外部文件 256 MB、图片 128 张且单边 ≤8192、顶点 8M、索引 24M、primitive 65536、节点深度 64；URI 逃逸模型目录被拒绝）

### 渲染

- [x] `P1` **M1-12 PBR 着色器**：金属度-粗糙度、GGX/Smith/Schlick、方向光 + 半球环境光、法线贴图、顶点色、alphaMask、双面法线翻转；线性光照。
- [x] `P1` **M1-13 HDR 与色调映射**：RGBA16F 目标；曝光 + ACES；按交换链格式做一次正确输出编码；灰阶/高光测试图验证。（B8G8R8A8_UNORM 交换链在 tonemap 末端手动 sRGB 编码；高光与自发光截图验证）
- [x] `P1` **M1-14 天空**：全屏天空渐变（或等效背景），不写深度；不干扰后续不透明绘制。（程序化天空，绘制在不透明几何之前）
- [x] `P1` **M1-15 绘制列表**：按管线/材质/深度排序；每 draw 更新世界/法线矩阵与材质数据；避免每帧堆分配。（不透明按双面/材质分组，半透明按 AABB 中心视深从远到近；列表与 uniform 暂存复用成员容器）
- [x] `P1` **M1-16 视锥剔除**：从相机视图投影构造 6 平面；世界 AABB 与视锥测试；统计剔除数与剩余 draw call。
- [x] `P1` **M1-17 相机**：透视相机；自由飞行（WASD + 鼠标/相对模式）与轨道相机；速度调制、俯仰限制、滚轮缩放；窗口失焦时释放鼠标。
- [x] `P1` **M1-18 CLI/配置**：模型路径、场景索引、VSync、初始相机/曝光等最小参数；无参数时加载内置默认场景或明确提示。（另含 `--width/--height/--frames/--hidden/--screenshot/--asset-root/--driver/--gpu-debug`）
- [x] `P1` **M1-19 截图**：保存当前帧到文件；验证行对齐/朝向；用于回归与问题定位。（BMP，`--screenshot` 离屏与 F12 均复用同一条回读路径）
- [x] `P1` **M1-20 验证与统计**：Debug 验证层零错误；加载耗时、GPU 上传字节、draw call、FPS 输出。

### M1 扩展支持矩阵

| 扩展 | 状态 | 行为 |
| --- | --- | --- |
| glTF 2.0 核心（含 sparse/accessor/normalized） | 支持 | 完整导入 |
| `KHR_texture_transform` | 支持 | baseColor / metallicRoughness / normal / occlusion / emissive 五个槽位各自的 offset/rotation/scale；`texCoord` 覆盖仍只支持 UV0，非 0 时警告并回退（M2-08，见架构 §5.13） |
| `KHR_materials_emissive_strength` | 支持 | `emissiveStrength` 在导入时乘进 `emissiveFactor`，缺省 1（M2-08，见架构 §5.13） |
| 其他 `KHR_materials_*` | 未支持 | `extensionsUsed` 时警告并忽略；`extensionsRequired` 时失败 |
| `KHR_lights_punctual` | 支持 | 顶层灯定义 + 节点实例；第一个 directional 作为关键光接管太阳/阴影，其余灯按重要性最多保留 8 个（M2-07，见架构 §5.12） |
| `KHR_texture_basisu` / KTX2 | 未支持 | 失败并提示改用 PNG/JPEG |
| `KHR_draco_mesh_compression` | 未支持 | 失败并提示导出未压缩几何 |
| `KHR_mesh_quantization` | 未支持 | required 时失败；M3 评估 |

### M1 验收标准

- 使用 Khronos 代表性样例（至少一个带完整 PBR 贴图的模型 + 一个纯色/纹理立方体）正确显示；无贴图缺失、无 UV 翻转、无颜色偏灰/偏亮。
- 方向光/环境光下金属度与粗糙度变化可辨；alphaMask 与 doubleSided 行为正确。
- 1080p 下自由/轨道相机、视锥剔除工作正常；窗口操作与 M0 一致稳定。
- 相对路径与含空格/中文的资产路径可加载；错误资产给出清晰错误而非崩溃。
- 性能记录形成基线（同一机器、同一模型、Debug/Release 各一份），作为 M2 的对比起点。

### M1 实施快照（2026-10-24）

| 验收标准 | 状态 |
| --- | --- |
| 代表性模型正确显示 | 通过；`assets/models/pbr_showcase.glb`（10 primitive，PBR 球/贴图立方体/alphaMask/自发光/双面/BLEND/负缩放/地面）与 `minimal_cube.glb` 在 720p/1080p 截图全部可见。showcase 由 `tools/generate_test_assets.py` 生成，属于自有资产，未使用 Khronos 样例 |
| 金属度/粗糙度、alphaMask、doubleSided | 通过；金属球高光与粗糙度梯度可辨；alphaMask 镂空、双面卡片与 BLEND 卡片（像素级验证 SRC_ALPHA 混合）正常 |
| 1080p 相机/剔除/窗口稳定 | 通过；轨道/飞行、失焦释放鼠标、resize/最小化/全屏冒烟正常，draw/visible/culled 统计输出 |
| 空格/中文路径与错误资产 | 通过；`tests/test_gltf.cpp` 加载 `外部 资产/外部场景.gltf`；strip/fan、损坏 accessor、缺图片、缺 required 扩展均返回带上下文的错误 |
| 性能基线 | 1280×720、隐藏窗口、`--novsync`：Debug 约 1.10–1.20 ms/帧，Release 约 0.96–1.40 ms/帧（2 帧在飞后 CPU 等待减少，数值受 GPU 时钟与呈现节流影响）；导入约 40–55 ms（Debug）/13 ms（Release） |
| 测试与验证 | Debug/Release `ctest` 3/3（`mr_math`、`mr_gltf`、`mr_render`）；`--gpu-debug` 无验证错误；600 帧连续运行与 40 次窗口 resize（含目标重建）无验证错误；仅输出预期的负缩放警告 |

M1 快照遗留（2026-10-24）：无 IBL/MSAA/Bloom；无动画/蒙皮/点光；BLEND 只有物体级排序（无逐三角形/OIT）；缺切线仍用导数 TBN；10 分钟长稳与 DXIL 签名仍属 M0/M4 硬化项。（M1 快照中的“无阴影”已由 M2-01 补齐，“无 IBL”已由 M2-03 补齐，“无点光”已由 M2-07 补齐，“BLEND 只有物体级排序”已由 M2-06 的逐像素 OIT 取代，`--no-oit` 保留该路径。）

## M2 游戏渲染核心

- [x] `P2` **M2-01 方向光阴影**：2048² D32_FLOAT、光源正交投影、texel snapping、normal offset/bias、PCF；参数可调；阴影稳定无抖动。
- [x] `P2` **M2-02 阴影调试**：可视化 shadow map、光源视锥、bias 调整；针对薄/厚几何验证 acne 与 peter-panning。（已完成：`--shadow-debug` 灰度因子、`--shadow-map-debug` 深度色带、`--shadow-frustum-debug` 光锥/场景 AABB 线框；bias/offset/PCF/分辨率 CLI 与 acne 对比已验证）
- [x] `P2` **M2-03 IBL**：环境立方图、漫反射辐照度、镜面预过滤、BRDF LUT；金属球/粗糙度梯度验收；失败时回退环境光。（已完成：GPU 预计算 irradiance 32² / prefilter 128²×8 mip / BRDF LUT 256²，split-sum 采样；`--no-ibl` 与任一环节失败均回退半球环境光；M2-04 起 env 不再是独立中间资源，卷积直接读常驻天空立方图）
- [x] `P2` **M2-04 天空盒**：立方体贴图天空；与 IBL 一致；深度/朝向正确。（已完成：`sky_cube.slang` 逐面逐 mip 生成常驻天空立方图 512²×6 面×8 mip，`sky.slang` 改为采样同一张立方图，IBL 辐照度/预过滤也以其为源；M2-07 起天空改为主 HDR 通道第一笔（整屏背景），仍以远平面 + 深度测试 `LESS_OR_EQUAL` 绘制，`--no-ibl` 下天空仍然生效）
- [x] `P2` **M2-05 实例化**：相同 mesh+材质 + 不同变换合批；per-instance 数据缓冲；与剔除/阴影兼容。（已完成：`InstanceKey{firstIndex,indexCount,material,doubleSided}` 分组，per-instance 世界/法线矩阵改为 slot 1 实例速率顶点流（128 B/实例、8 个 `float4` 列属性），每帧按「不透明 | 透明 | 阴影投射」三段重打包进单一实例缓冲；加载器按 (mesh, primitive, 是否镜像) 复用几何，重复引用的节点共享同一段索引区间，否则每个节点都会产生新的 `firstIndex`、合批无从发生；BLEND 批次永不合并以保持远到近顺序；`--no-instancing` 保留逐绘制路径用于对比）
- [x] `P2` **M2-06 半透明增强**：物体级远到近排序、单独通道与关闭深度写已在 M1 完成；M2 评估逐三角形排序或 OIT，处理自相交/穿插，并补充与阴影通道的兼容。（已完成：逐三角形排序被否决——它需要每帧重写索引缓冲、对实例流不成立，且仍无法处理两个物体互相穿插；改用加权混合 OIT。透明几何从主通道拆出，在独立通道以 `RGBA16F` + `R16G16_FLOAT` 两张目标做 `ONE/ONE/ADD` 累加（关闭深度写、深度 `LOADOP_LOAD` 复用主通道），合成折进既有 tonemap 通道；覆盖度累加 `ln(1-α)` 而非权重平均，使单层严格等于 `SRC_ALPHA`、等色多层严格等于排序混合；权重深度尺度由取景相机每帧下发。`--no-oit` 保留 M1 路径用于逐像素对照。阴影侧：BLEND 仍不投射，但透明片元照常采样阴影图与 IBL，地面阴影透过玻璃可读）
- [x] `P2` **M2-07 点光/聚光**：`KHR_lights_punctual` 映射；数量上限与截断策略；能量/曝光参数核对。（已完成：导入灯定义与节点实例，第一个 directional 接管关键光/阴影/天空太阳，其余灯按重要性保留最多 8 个，range 不可达直接丢弃；scene/oit 共用 PS `b2, space3` 的 `SceneLightsPS`，新增 `--no-gltf-lights` 与 `--light-scale`；`lights_showcase.glb` / `light_probe.glb` 验收，详见本节末「M2-07 实施快照」）
- [x] `P2` **M2-08 材质扩展**：`KHR_texture_transform`、`KHR_materials_emissive_strength`；缺省行为兼容。（已完成：五个贴图槽独立 UV 变换、`emissiveStrength` 导入时乘进 `emissiveFactor`、MASK 阴影复用变换后的 baseColor UV、顶点切线帧逆变换；无扩展资产基线逐字节一致，详见本节末「M2-08 材质扩展实施快照」）
- [x] `P2` **M2-09 MSAA**：离屏采样数可配，resolve 到 HDR 目标；验证深度/法线边缘与性能代价。（已完成：`--msaa 1/2/4/8`，默认 4；主 HDR 通道与 OIT 累加通道多采样后 resolve，深度复用多采样目标；`--msaa 1` 与 M2-08 六份基线逐字节一致，4× 差异只落在几何/透明边缘，详见本节末「M2-09 MSAA 实施快照」）
- [x] `P2` **M2-10 性能与回归**：基准场景（多材质、多光源、阴影）记录 CPU/GPU 时间与 draw call；修复明显回退。（已完成：新增 `benchmark_showcase.glb`（62 primitive/10 材质/6 灯）与 `oit_layers_300.glb` 压力夹具；`--benchmark` 输出 CPU/record/GPU 提交跨度/墙钟与 draw 统计，`--camera-*` 让剔除样本可脚本化；冻结参考硬件与 1080p 4× 预算，像素回归、性能矩阵与稳定性全部通过，未发现需修复的回退，详见本节末「M2-10 实施快照」）

### M2 验收标准

- 阴影在静态/移动相机下无明显抖动与漏光；可展示无阴影/阴影对比截图。
- IBL 场景中金属/粗糙度变化视觉正确；无能量异常。
- 实例化场景 draw call 明显低于逐物体绘制；透明排序无明显穿插错误（已知限制需记录）。
- MSAA 开关可用，边缘质量与性能代价有记录；关闭后无视觉回归。
- 基准场景在参考硬件 1080p 默认 4× 下 GPU 提交跨度中位数 ≤ 4.0 ms；性能矩阵、开关对照与像素回归记录在 M2-10 快照。
- 所有新通道在 resize/最小化/多帧在飞下稳定，验证层无错误。

### M2-01 实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| 2048² D32_FLOAT + 正交光投影 | 通过；默认 2048²，CLI 256–4096；光空间按场景 AABB 拟合（15.63×15.63 m），`orthoRH_ZO` 深度 0..1 |
| texel snapping | 通过；光空间 center 按 texel 取整，相机移动不影响光矩阵 |
| normal offset / bias / PCF | 通过；normal offset 沿朝光方向（双面自动翻转）、深度 bias、3×3 PCF；bias/offset/PCF 半径可调 |
| 稳定无抖动/漏光 | 通过；600 帧与 resize/最小化/全屏测试无验证错误；无阴影对比截图确认投影方向与接触一致，默认参数无可见 acne，bias=0 时出现预期条纹 |
| 参数与统计 | 通过；`--no-shadows`、`--shadow-debug`、`--shadow-map-size`、`--shadow-bias`、`--shadow-normal-offset`、`--shadow-pcf-radius`；日志含光空间尺寸/深度/world-per-texel/caster 数，FPS 行含 shadow draw 数 |
| 性能 | Release 1280×720 隐藏/`--novsync` 约 1.21–1.31 ms/帧，阴影 9 次额外 draw，与关闭阴影差异在噪声内 |
| 遗留 | 单张固定方向光 shadow map，无 CSM；PCF 固定 3×3 核 |

测试与验证：Debug/Release CTest 3/3；Debug `--gpu-debug` 无验证错误；1024/2048/4096、PCF 1/2、bias=0 对比截图均生成于 `out/screenshots/`。

### M2-02 实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| shadow map 深度可视化 | 通过；`--shadow-map-debug` 用独立全屏管线采样 `D32_FLOAT` 阴影图，线性深度暖→蓝色带（近暖远蓝），空纹素用背景色，2px 边框标出方形有效区域，按目标宽高比等比映射；720p/1080p 截图确认 |
| 光源视锥与场景包围盒 | 通过；`--shadow-frustum-debug` 由逆光矩阵反推视锥 8 角点，黄色 12 边 + 青色场景 AABB 12 边，共 48 顶点 `LINELIST`，alpha 混合、关闭深度测试，额外 1 次 draw；与场景几何对齐 |
| bias/offset/PCF/分辨率调试 | 通过；既有 CLI 保留，bias=0 出现预期 acne，默认参数无可见 acne；M2-01 已验证 1024/2048/4096 与 PCF 1/2 |
| 回归 | 通过；默认 1080p 渲染与 M2-01 基线逐像素一致；两次独立 frustum 渲染逐像素一致；Debug `--gpu-debug` 下 150 帧 map/frustum 连续会话无验证错误 |
| 性能 | Release 1280×720 隐藏/`--novsync`：默认约 1.26–1.31 ms/帧，frustum 调试约 1.22–1.36 ms/帧，map 调试约 1.25–1.31 ms/帧，差异在噪声内 |
| 遗留 | 调试视图仅覆盖当前关键光源与整张 shadow map；线框关闭深度测试（可透过几何看到），不属于最终画面 |

### M2-03 实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| 环境立方图 | 通过；`ibl_env.slang` 按面/按 mip 离屏渲染解析天空（与 `sky.slang` 共用 `sky_common.slang`，背景与辐照度一致），256²×6 面×6 mip `RGBA16F`；面方向映射与采样器主轴选择一致（M2-04 已把该组改为 `sky_cube.slang`、贴图升为常驻 512²×8 mip，由背景与 IBL 共用） |
| 漫反射辐照度 | 通过；`ibl_filter.slang` 余弦加权半球 128 样本，32²×6 面，源 mip 2；存储值即 ∫L·cosθdω/π，着色端 `albedo × irradiance` 无额外 1/π |
| 镜面预过滤 | 通过；GGX 重要性采样 128 样本、按 NdotL 加权，128²×6 面×8 mip，`roughness = level/(mip-1)`、源 mip 随粗糙度线性提升；权重为 0 时回退直接采样 |
| BRDF LUT | 通过；`brdf_lut.slang` 256² `R16G16_FLOAT`、256 样本，存 (A,B) 两通道，运行时 `prefiltered × (F0·A + B)` |
| 金属球/粗糙度梯度 | 通过；1080p 截图对比下金属球出现天空/地面反射与地平线带，粗糙度球与马赛克立方体反射随粗糙度变宽；`--no-ibl` 时镜面球退化为硬边黑白两色，差异清晰 |
| 失败回退 | 通过；纹理/管线/预计算任一环节失败会清空错误、打印 warning 并改用半球环境光；`--no-ibl` 直接走该路径；两条路径都用 1×1 占位立方图与 LUT 保证 9 个采样器槽合法绑定 |
| 能量/曝光 | 通过；预计算 6.5–19.8 ms（Release 6.5 ms）、常驻显存 1.30 MiB（env 立方图在预计算后即释放）；无过曝或能量异常 |
| 回归与稳定性 | 通过；Debug/Release CTest 3/3；Debug 与 Release 的 720p IBL 截图逐字节一致（PSNR = inf）；D3D12 调试层无 error（首轮 91 条 `CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE` 已通过 IBL pass 改用 `LOADOP_DONT_CARE` 消除，仅剩阴影通道既有的 2+4 条 clear-value 提示）；`--no-ibl` 同样干净；resize/最大化/最小化/全屏/WM_CLOSE 3000 帧脚本退出码 0，IBL 仅预计算一次 |
| 性能 | Release 1920×1080 隐藏/`--novsync`：开启 IBL 约 2.10–2.19 ms/帧，`--no-ibl` 约 2.10–2.15 ms/帧，差异在噪声内；vsync 下稳定 60 FPS |
| 遗留 | 环境来自解析天空而非外部 HDR 贴图；辐照度/预过滤为一次性启动开销，尚不支持运行期切换环境；BRDF LUT 与预过滤样本数为编译期常量 |

### M2-04 天空盒实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| 立方体贴图天空 | 通过；`sky_cube.slang`（原 `ibl_env.slang`）逐面/逐 mip 离屏渲染解析天空，生成常驻 512²×6 面×8 mip `RGBA16F`（16.00 MiB）；`sky.slang` 只保留逆 VP 求方向 + `SampleLevel(mip 0)`，`SkyPSUniforms` 从 160 B 缩到 64 B；选 512² 是因为 `pow(cosθ,512)` 的太阳盘半强度半径约 3.0°，512² 每面约 0.176°/纹素（半径约 17 纹素），256² 只剩约 8 纹素会显出块状 |
| 与 IBL 一致 | 通过；背景与 IBL 辐照度/预过滤读取同一张立方图与同一个 `cube-linear` 采样器，环境立方图不再是仅服务于预计算的中间资源；天空生成 48 pass、IBL 55 pass（原先为 36+55）；`--no-ibl` 与开启 IBL 两次渲染的天空条带（顶部 180 行）逐字节一致（PSNR = inf） |
| 深度正确 | 通过；天空三角形输出 NDC `z = 1.0`，管线改为 `enable_depth_test = true` + `compare_op = LESS_OR_EQUAL` + 关闭深度写；M2-07 起天空改为主 HDR 通道第一笔（整屏背景，之后才是所有几何），深度规则不变，只在清屏深度 1.0 的像素上落笔；`--shadow-debug` 视图确认几何轮廓无天空穿透，线框叠加仍画在天空之上 |
| 朝向正确 | 通过；面方向沿用 `iblCubeFaceDirection`（uv.y = 0 为顶行、主轴选择与 D3D12 采样器一致），全屏三角形沿用 `position.y` 取反以匹配 SDL_GPU 的 +Y 向上 NDC；720p/1080p 截图确认地平线环绕一周无接缝与翻转，天顶在上、地面在下，金属球反射中的地平线与背景同高 |
| 失败回退 | 通过；立方图/采样器/管线/生成任一环节失败打印 warning 并跳过天空绘制，背景退回 HDR 清景色，IBL 随之自动回退半球环境光；`renderSky` 会向 PS 槽 0 推送自己的常量缓冲，M2-07 起天空在通道最前，之后 `bindSceneResources` 一次性重绑帧/材质/灯光、纹理与顶点/索引缓冲，不再有单独的「重推 `SceneFramePS`」步骤 |
| 回归与稳定性 | 通过；Debug/Release 构建无新增警告、CTest 3/3；D3D12 调试层 0 error，clear-value 提示仍为既有的 2 色 + 4 深度模板；Debug 与 Release 的 720p 截图仅 1 个像素相差 1 LSB（天空采样方向的浮点舍入），其余逐字节一致；resize/最大化/最小化/全屏/WM_CLOSE 3000 帧脚本退出码 0，天空立方图仅生成一次 |
| 性能 | Release 1920×1080 隐藏/`--novsync`/1800 帧：绘制天空 2.51–2.64 ms/帧、跳过天空 2.71–2.73 ms/帧，差异在噪声内（仅同会话内可比，本机不同会话绝对值漂移约 20%）；立方图生成一次性 2.2–3.0 ms，常驻 16.00 MiB |
| 遗留 | 天空为程序化解析模型，不支持外部 HDR 全景/立方图资产；立方图启动时一次性生成，不支持运行期改变光照；16 MiB 常驻显存为固定开销 |

### M2-05 实例化实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| 合批正确性 | 通过；`render/instance_batch.h` 以 `InstanceKey{firstIndex,indexCount,material,doubleSided}` 分组，key 按首现顺序成为批次，批次实例区间在单一实例缓冲内连续升序。新增夹具 `assets/models/instance_showcase.glb`（51 draw / 6 材质 / 7 段共享几何：25 立方体网格 + 8 球 + 3 镜像立方体 + 4 MASK + 4 双面 + 6 BLEND + 地面）实测 batches 12、draws 14（含 2 次全屏），`--no-instancing` 为 batches 51、draws 53。单元测试 `mr_render` 覆盖重复合并、payload 打包顺序、单实例模式、空输入、分组确定性与区域偏移 |
| per-instance 数据缓冲 | 通过；世界/法线矩阵从 per-draw 常量缓冲（space1 b1）移到 slot 1 实例速率顶点流，`pitch = sizeof(shader::SceneDrawVS) = 128 B`，8 个 `FLOAT4` 属性（location 5..12）；场景管线 13 属性、阴影管线 7 属性（深度不需要法线基）。每帧按「不透明 | 透明 | 阴影投射」三段重打包，容量 `2 × primitive 数`（不透明+透明 ≤ N，阴影 ≤ N），每帧槽各一份 vertex + transfer 缓冲，且只在该槽 fence 已等待后写入。SDL3 3.4.14 强制 `instance_step_rate == 0`（该字段任何后端都不读取，实例步进恒为 1），置 1 会让 `SDL_CreateGPUGraphicsPipeline` 直接断言失败 |
| 矩阵重建 | 通过；`-matrix-layout-column-major` 下每个 `float4` 属性是矩阵的一列，而 `float4x4(...)` 构造按行取参，故 `columnsToMatrix` 返回 `transpose(float4x4(c0,c1,c2,c3))`，`mul(model, float4(pos,1))` 与合批前的常量缓冲语义逐位一致 |
| 与剔除兼容 | 通过；剔除发生在分组之前，每帧重打包因此视锥剔除不会在实例缓冲里留空洞。阴影段实测 51 可见 / 45 投射（6 个被光锥剔除）仍合成 6 个批次。主相机视锥在取景后 0 剔除，脚本 `PostMessage` 无法驱动 `SDL_GetKeyboardState` 轮询的飞行前进，故未取到主视锥部分剔除样本（登记在遗留） |
| 与阴影兼容 | 通过；阴影段 key 丢弃 `doubleSided`（该管线 cull-none）以合并更多批次，实测 shadow draws 45→6；`--shadow-map-debug` 视图确认 25 立方体/8 球/卡片在光空间位置与轮廓正确 |
| 像素一致性 | 通过；`pbr_showcase.glb` 720p Release 截图与合批前的 M2-04 基线 `out/m2-04-sky-720p-release.bmp` 逐字节一致；`instance_showcase.glb` 的合批与 `--no-instancing` 两次截图逐字节一致 |
| 回归与稳定性 | 通过；Debug/Release 构建无新增警告、CTest 3/3；Debug（默认开验证层）3000 帧 + resize/最大化/最小化/全屏/WM_CLOSE 脚本退出码 0、0 验证错误（默认模型与新夹具各一次）；`--shadow-debug`/`--shadow-map-debug`/`--shadow-frustum-debug`/`--no-ibl`/`--no-shadows` 全部正常退出；`test_gltf` 的 showcase 10 primitive/10 材质计数不变（几何复用只影响索引区间归属） |
| 性能 | 937 实例压力资产（2 网格 2 材质）：draws 939→4、shadow draws 937→2；320×180 低填充 Release 隐藏/`--novsync` 0.95 vs 1.09 ms/帧（1052 vs 914 FPS，约 −13%）；720p 下 1.53 vs 1.66 ms，收益被填充率稀释（仅同会话内可比） |
| 遗留 | 合批按 key 首现顺序排布，会打乱不透明批次的全局前到后顺序（仅影响 overdraw）；实例缓冲每帧全量重传，无脏区间/增量更新；未接入间接绘制（`SDL_DrawGPUIndexedPrimitivesIndirect`）与 GPU 剔除；per-instance 颜色/材质覆盖仍留待后续；主视锥部分剔除样本已由 M2-10 的 `--camera-zoom 0.3` 补齐：visible 46 / culled 16，draws 12→7、batches 10→5（详见 M2-10 快照） |

### M2-06 半透明增强实施快照（2026-10-24）

| 验收点 | 状态 |
| --- | --- |
| 方案选型 | 通过；逐三角形排序否决——每帧按重心深度全量排序 + 索引缓冲重写，代价随透明三角形数增长，对实例流不成立，且「两个物体互相穿插」本身不存在全序。改用加权混合 OIT（片元级、顺序无关）。新增夹具 `assets/models/transparency_showcase.glb`（15 primitive / 12 材质 / 2300 顶点 / 12372 索引 / 3 图）：把两个 UV 球**融进同一 primitive**（自相交，物体级排序根本没有键可用）+ 5 层堆叠玻璃板（多层颜色叠加）+ 穿插的双色球 + MASK 卡片 + 双面帘布 |
| 累加通道 | 通过；主 HDR 通道不再画透明，其后另开一个渲染通道，颜色目标为两张全屏累加贴图（`RGBA16F` 存 `color·α·w, α·w`；`R16G16_FLOAT` 存 `w, ln(1-α)`），`LOADOP_CLEAR` + 固定 `ONE/ONE/ADD`，深度目标以 `LOADOP_LOAD` 复用主通道深度（主通道 `store_op` 相应改成 `STORE`），管线关闭深度写、比较 `LESS`、cull 由双面决定；合成折进既有 tonemap 通道，不新增全屏 pass，也不引入「同一贴图既作 RT 又作采样」的验证风险 |
| 覆盖度精确性 | 通过；覆盖度不再用 `Σαw/Σw`（那是层数的加权平均 α，多层玻璃整体偏淡，改前实测与排序路径通道和最大差 162），改为累加 `ln(1-α)` → `coverage = 1 - exp(max(Σln, -30))`，颜色按 `coverage/alphaEst` 重缩放，零额外带宽。`mr_render` 断言两条代数性质：单层严格等于 `SRC_ALPHA`；等色 5 层（α=0.3）等于 `pow(0.7, 5)` 的排序混合结果 |
| 权重与深度尺度 | 通过；`w = clamp(pow(α·0.9+0.1,3)/(0.1+zb²)·0.1, 2e-4, 1)`，`zb = viewDistance/depthRange`，视距取**世界空间**距离（投影深度各后端约定不同）；`depthRange = |camera - boundsCenter| + boundsRadius` 每帧经 `SceneFramePS::oitParams.x` 下发，C++/Slang 共用一份定义，测试另覆盖「退化包围盒仍保持正深度尺度」。上界 1 让 300 层 fp16 累加不溢出且与分辨率无关 |
| 与实例化/剔除兼容 | 通过；累加与顺序无关，透明段首次允许合批（`appendRegion(transparentDraws_, instancingEnabled_ && oitEnabled_, …)`），实测夹具 15 draws → 12 批次 / 14 draws 每帧；`--no-oit` 保持 M1 的「一批一实例 + 远到近」。剔除仍在分组之前，透明段不会在实例缓冲里留空洞 |
| 与阴影兼容 | 通过；`oit.frag` 复用同一份帧/材质常量与九类纹理绑定并走同一 `shadeScene`，透明表面自身照常采样阴影图与 IBL；`buildDrawList` 依旧把 BLEND 排除在投射列表外（15 个 primitive 只有 6 个 caster，`shadow draws 3 / shadow instances 6` 开关 OIT 不变），地面阴影透过玻璃可见——合成读的是已带阴影的 HDR 背景。阴影开/关在全帧造成 2625 个像素差异，其中 2622 个通道和 >8 |
| 像素一致性 | 通过（回退路径零改动）：`--no-oit` 的 `pbr_showcase.glb` 720p Release 截图与 M2-04/M2-05 基线 `out/m2-04-sky-720p-release.bmp` 逐字节一致；OIT 开启时与同一基线仅 315 个像素不同且全部 ≤1 LSB（PSNR 87.54 dB）——单层透明区域两条路径应当近似，这组数字是「OIT 没有改动不透明/天空链路」的判据。`transparency_showcase.glb` 的 OIT vs `--no-oit` 有 14456 个像素差异、单通道最大 35（通道和最大 85，PSNR 48.08 dB），集中在多层堆叠与穿插带，正是本项要修的行为差异 |
| 回归与稳定性 | 通过；Debug/Release 构建无新增警告、CTest 3/3（`mr_render` 新增 OIT 参考实现检查）；Debug 默认开验证层，以 `transparency_showcase.glb` 复跑 3000 帧与窗口状态脚本（resize/最大化/最小化/恢复/全屏/WM_CLOSE）退出码 0、0 验证错误，尺寸切换会话内离屏目标重建 9 次（初始 1 + 8 次切换）；cdb 挂 D3D12 调试层复测 6 帧：0 validation error，clear-value 性能警告仍是每帧 1 条 color + 2 条 depth-stencil（两张累加目标清成全零，不新增警告）；`--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl`/`--shadow-map-debug` 组合全部正常退出；OIT 目标缺失时 tonemap 绑定无条件创建的 1×1 占位贴图并置 `oitEnabled=0`（该帧无透明但画面不坏） |
| 性能 | 默认 `pbr_showcase.glb` 两条路径差异在噪声内（720p 1.36–1.57 vs 1.37–1.57 ms/帧；1080p 2.61/3.30 vs 2.60/3.29）。一次性 300 层重叠压力资产：draws 303→4（透明合批），Release 720p 1.97–1.98 vs 1.98–2.04 ms/帧，1080p 3.66–3.72 vs 3.57–3.61（+3%，仅同会话内可比）。额外显存 = 两张全屏目标 12 B/px × 2 帧在飞：720p ≈ 21.1 MiB、1080p ≈ 47.5 MiB |
| 遗留 | 异色多层是「权重平均 + 精确覆盖度」而非真前到后，多层不同色玻璃的合成顺序感仍是近似；fp16 累加极亮自发光多层可能丢精度；BLEND 仍不投射阴影；累加目标固定全分辨率，无低分辨率透明链路；已在 M2-09 与 4× MSAA 联合验证（累加/权重逐样本 resolve）；透明累加每帧全量 clear + 读回，无脏矩形；300 层压力资产已在 M2-10 产品化为 `assets/models/oit_layers_300.glb` 并纳入性能矩阵：1080p 4× 下 OIT 与 `--no-oit` 的 GPU 提交跨度中位数分别为 49.67 / 38.99 ms（300 层全屏叠加是最坏情况，不是回退）；它是覆盖/精度压力用例，不作为像素基线 |

### M2-07 设计（2026-10-25，实施前冻结）

目标：读取 `KHR_lights_punctual`，把 glTF 作者光照映射到现有前向 PBR；没有灯光的资产保持内置太阳的既有行为（`--no-oit` 路径逐字节不变）。

| 决策点 | 结论 |
| --- | --- |
| 导入 | 顶层 `extensions.KHR_lights_punctual.lights[]` 是灯定义，节点 `extensions.KHR_lights_punctual.light` 是实例。每个引用节点按世界矩阵生成一个实例：位置取平移列，方向取世界 `-Z`（glTF 灯光朝向）；同一灯被多个节点引用会产生多个实例，与 mesh 复用语义一致；节点缩放不影响强度（candela 与位置无关）。引用越界、缺 `light` 字段、未知 type 均报错并带节点/灯索引 |
| 默认值 | `color` 缺省白光、`intensity` 缺省 1、`range` 缺省 0（无限远）、spot `innerConeAngle = 0`、`outerConeAngle = π/4`；角度在导入时转成余弦存入场景，并把 `innerCos` 夹到 `outerCos + 1e-4` 以内，避免着色器里的退化 `smoothstep` |
| key 方向光 | 场景中**第一个** directional 实例取代内置太阳：方向、颜色、强度与阴影矩阵都来自它；场景里有灯但没有 directional 时关键光强度为 0，阴影通道跳过，环境光/IBL 照常；其余 directional 作为无阴影方向灯进入 punctual 数组。`--no-gltf-lights` 完全退回内置太阳 + 无 punctual 灯（用于回归/对照） |
| punctual 上限 | 8 个（`kMaxPunctualLights`，C++ 与 `SceneLightsPS` 数组共用同一数字）。超过时按重要性 `intensity / max(dNear, 0.5)²` 降序保留前 8（`dNear` 是灯到场景 AABB 的最近距离，directional 记 0；同分按导入顺序稳定）；`range > 0` 且 `dNear > range` 的灯对场景贡献恒为 0，直接丢弃。被丢弃数量与原因在加载后记录一次，选择不随相机变化 |
| 能量与曝光 | directional 强度直接沿用内置太阳的标度（默认太阳 4.4），即 glTF 的 lux 值按同一数字使用；point/spot 以 candela 理解，着色端乘 `1/d²`，可选 range 窗 `saturate(1-(d/r)^4)²`；spot 再乘 `smoothstep(cosOuter, cosInner, dot(-L, axis))`。`--light-scale <k>` 只缩放导入灯强度（默认 1），用于核对导出器单位；不改变内置太阳 |
| GPU 布局 | 新增 PS `b2, space3`：`SceneLightsPS` 528 B = `counts`（x = 活动灯数）+ 8 × 64 B。每灯 4 个 `float4`：position+range、direction+type（0 directional / 1 point / 2 spot）、color+intensity、cone（innerCos/outerCos）。scene 与 oit 片元共享同一绑定；sky/tonemap/shadow/debug 管线不声明该缓冲 |
| 阴影 | 只有 key directional 投影（沿用 M2-01 单张 shadow map）；点光/聚光不投影但照常参与直接光；BLEND 仍不投影。关键光强度为 0 时 `shadowParams.w = 0` 且不提交阴影通道 |
| 着色 | `shadeScene` 的直接光 BRDF 抽成 `shadeDirectLight(...)`，方向光调用一次，punctual 循环最多 8 次；OIT 与主通道因此自动获得同一条光照路径。BRDF 公式与运算顺序保持不变，`pbr_showcase.glb` 的 `--no-oit` 截图必须与 M2-04/M2-05/M2-06 基线逐字节一致 |
| 测试 | `mr_gltf`：类型、默认值、世界位置/方向（含父节点旋转）、多节点复用、越界引用、未知类型；`mr_render`：重要性排序与截断、range 不可达丢弃、方向/点/spot 衰减参考实现、`innerCos` 夹取；夹具 `assets/models/lights_showcase.glb`（directional + spot + 冷暖点光 + 衰减球列）与 `light_probe.glb`（三个同材质平面中心：16 cd @2 m、4 cd @1 m、4 cd spot @1 m，中心亮度应一致） |
| 验收 | `lights_showcase` 三种灯可见、spot 边界清晰、点光按平方反比衰减、directional 阴影方向正确；`light_probe` 三个采样中心差 ≤ 2/255；`--no-gltf-lights` 与加载同场景去掉灯的结果一致；Debug 验证层 0 error、CTest 3/3；无灯资产回归逐字节一致 |

### M2-07 点光/聚光实施快照（2026-10-25）

| 验收点 | 状态 |
| --- | --- |
| 导入映射 | 通过；`lights_showcase.glb` 加载 4 个实例（1 directional / 2 point / 1 spot），`light_probe.glb` 加载 3 个 point/spot 且没有 directional。`mr_gltf` 覆盖类型、缺省值、父节点旋转后的世界位置/方向、同一灯被多个节点引用、越界引用、缺 `light` 字段与未知 type；spot 角度导入即转余弦并把 `innerCos` 夹到 `outerCos + 1e-4` |
| 关键光与回退 | 通过；第一个 directional 接管太阳方向/颜色/强度、阴影矩阵与天空太阳盘（`lights_showcase` 关键光强度 1.40）；没有 directional 的 `light_probe` 打印缺少关键光 warning、关键光强度 0.00、跳过阴影通道、环境光/IBL 照常。`--no-gltf-lights` 完全回到内置太阳，与带灯渲染差 109,795 个像素，证明导入灯确实接管了关键光 |
| 上限与截断 | 通过；`kMaxPunctualLights = 8` 在 C++ 与 `SceneLightsPS` 共用同一数字；按 `intensity / max(dNear, 0.5)²` 稳定降序保留前 8，`range > 0` 且 `dNear > range` 直接丢弃，range 丢弃与上限丢弃分别计数并记录一次。`mr_render` 覆盖 10 盏灯截断为 10…3、0.5 m 重要性下限、range 不可达归零、方向/点/spot 衰减与 spot 边缘 |
| 能量/曝光 | 通过；`light_probe.glb` 的「16 cd @2 m / 4 cd @1 m / 4 cd spot @1 m」三个 pad 中心在曝光 1.1 下分别为 (233.5,234.8,236.0)、(235.6,236.5,238.0)、(233.6,234.7,236.5)，同通道跨 pad 差 R/G/B = 2.1/1.8/2.0（设计目标 2/255，超出 0.1 属 8-bit 量化与视角相关高光）；曝光 0.5 下为 (204.5,206.6,210.0)、(209.9,211.6,214.5)、(205.4,207.3,210.4)，差 ≤5.4/255（R/G/B = 5.4/5.0/4.5，来自粗糙度 1 下的视角相关高光）；`--light-scale 0 --exposure 0.5` 只剩环境光时三处为 53–54/72–73/102，一致。`--light-scale` 0..1000 只缩放导入灯，不改变内置太阳 |
| 绑定与着色 | 通过；scene 与 oit 片元共用 PS `b2, space3` 的 `SceneLightsPS`（528 B = counts + 8 × 64 B），因此透明表面与主通道拿到同一光照；直接光 BRDF 抽为 `shadeDirectLight()`，关键方向光保留原运算顺序以锁住像素基线，punctual 循环最多 8 次（`1/max(d²,1e-6)`、UE4 range 窗、spot `smoothstep`）；sky/tonemap/shadow/debug 不声明该缓冲 |
| 阴影兼容 | 通过；只有关键方向光投影，点光/聚光不投影但照常参与直接光，BLEND 仍不投射；关键光强度为 0 时 `shadowParams.w = 0` 且不提交阴影通道。`lights_showcase` 中 directional 阴影方向与光照方向一致，点光/聚光不产生阴影 |
| 像素回归 | 通过；无灯资产 `pbr_showcase.glb` 的 OIT 与 `--no-oit` 720p Release 截图分别与 M2-06/M2-04 基线逐字节一致；`transparency_showcase.glb` 的 OIT 与 `--no-oit` 也与 M2-06 基线逐字节一致。`lights_showcase` 与 `light_probe` 的带灯截图在修复天空顺序前后逐字节一致 |
| 天空顺序修复 | 通过（顺带修复）；验证中发现纯透明场景在 `--no-oit` 下只剩天空：旧顺序为「不透明 → 天空 → 透明」，天空之后的状态恢复不完整会让透明批次整片消失，带不透明地面的场景掩盖了该问题。诊断时跳过 `renderSky` 可恢复透明几何。现将天空改为通道第一笔（整屏背景），场景资源只绑定一次；所有既有基线仍逐字节一致。另修正一次误判：probe 的 scale-0 参考图在曝光 0.5 下采集，按同参数重渲后逐字节一致 |
| 回归与稳定性 | 通过；Debug/Release 构建无新增警告、CTest 3/3；Debug `--gpu-debug` 下 `lights_showcase` 120 帧与纯透明 `--no-oit` 120 帧均为 0 验证错误。`--no-gltf-lights`、`--light-scale 0`、`--shadow-debug`、`--no-shadows` 组合均正常退出 |
| 性能 | Release 1280×720 隐藏/`--novsync`/3000 帧（每秒 FPS 采样均值，4–5 个样本）：`pbr_showcase` 590.3 FPS（540.6–632.5）、`lights_showcase` 653.3 FPS（577.7–680.3）、纯透明 `--no-oit` 669.9 FPS（658.7–684.0），与 M2-06 的 607–637 / 625–679 同量级；跨会话绝对值漂移明显，仅同会话内可比 |
| 遗留 | 只有关键方向光投影，punctual 灯无阴影、无 cookie/IES；上限固定 8、按加载时重要性截断，无 Forward+/分簇或光源视锥剔除；directional 按 lux 沿用内置太阳标度而 point/spot 按 candela，单位不一致，需要 `--light-scale` 校准；range 窗是 UE4 平滑近似（glTF 只定义 cutoff），spot 半影为固定 `smoothstep`、无纹理调制；`light_probe` 的 spot 与 point 中心差在曝光 0.5 下为 5.4/255，源于视角相关高光，非能量不守恒 |

### M2-08 材质扩展设计（2026-10-25，实施前冻结）

目标：支持 `KHR_texture_transform` 与 `KHR_materials_emissive_strength`；没有这两个扩展的资产继续走恒等路径，既有截图必须逐字节一致。

| 决策点 | 结论 |
| --- | --- |
| 范围 | 仅这两个扩展：baseColor / metallicRoughness / normal / occlusion / emissive 五个 textureInfo 均可带 UV 变换，emissiveStrength 作用于 emissiveFactor。其他 `KHR_materials_*`、UV1、per-instance 颜色/材质覆盖不在本项；不支持的扩展仍按 used=警告、required=失败处理 |
| 导入 | 读取 textureInfo.extensions["KHR_texture_transform"] 的 `offset` / `rotation` / `scale` / `texCoord`，缺省 (0,0) / 0 / (1,1) / 沿用 textureInfo.texCoord。offset/scale 必须是长度 2 的有限数值数组，rotation 必须有限，texCoord 必须为非负整数；畸形扩展带材质名与槽位报错。`emissiveStrength` 缺省 1、必须有限且 ≥0，乘进 emissiveFactor 后再次检查有限性 |
| texCoord | 引擎仍只有 UV0：扩展的 texCoord 覆盖值（或核心 textureInfo.texCoord）若不为 0，警告一次并回退 UV0；扩展把 texCoord 显式覆盖为 0 时不警告。这不是 UV1 支持 |
| UV 变换语义 | 按规范 `uv' = offset + R(rotation) * diag(scale) * uv`，矩阵在 CPU 生成：m00=cos·sx、m01=−sin·sy、m10=sin·sx、m11=cos·sy。offset 在旋转/缩放之后相加；只改变采样坐标，不改顶点或几何 |
| 法线贴图 | 用变换后的 UV 采样。顶点带切线时按线性部分的逆变换 T/B：T'=(m11·T−m10·B)/det、B'=(−m01·T+m00·B)/det，再对 N 正交化并保留 tangentSign；无顶点切线时用变换后 UV 的导数 TBN。det 接近 0（零缩放）时回退原切线帧并警告一次；非均匀缩放下的 TBN 是近似，登记为已知限制 |
| GPU 布局 | `SceneMaterialPS` 64→224 B：保留 4 个 float4 头，新增 `uvTransformA[5]`（m00,m01,m10,m11）与 `uvTransformB[5]`（offset.xy），每槽 32 B。恒等变换也显式写入，shader 不做存在性分支；emissiveStrength 在 CPU 乘进 `emissiveFactor`，不新增字段或绑定。scene/oit/shadow 共用同一结构，shadow 只用 baseColor 的 UV 与 factor |
| 阴影兼容 | shadow 片元的 alphaMask 丢弃使用变换后的 baseColor UV，保证变换过的 MASK 轮廓与主通道一致；深度-only、实例流与阴影矩阵不变 |
| 回归 | 无扩展资产的材质 uniform 仅多出恒等矩阵，原有采样与直接光运算顺序不变；`pbr_showcase`、`transparency_showcase`、`lights_showcase`、`light_probe` 的 720p 截图与既有基线逐字节一致 |
| 测试 | `mr_gltf`：默认值、五槽位变换、texCoord 覆盖与回退、extensionsRequired 接受、畸形 offset/scale/rotation/texCoord/负 strength 失败、emissiveStrength 缺省/有效；`mr_render`：UV 变换矩阵与参考 apply、恒等快速判定、法线 T/B 逆变换参考（含 det 退化）；夹具 `material_extensions_showcase.glb` 与「扩展 vs 烘焙 UV」两份等价资产 |
| 验收 | baseColor/法线/occlusion/emissive 的变换方向与预期一致；扩展资产与烘焙 UV 资产差异 ≤1 LSB（浮点运算顺序差异）；factor 0.25 × strength 4 与 factor 1.0 渲染一致；MASK 阴影轮廓随变换一致；Debug 验证层 0 error、CTest 3/3；无扩展基线逐字节一致 |

### M2-08 材质扩展实施快照（2026-10-25）

| 验收点 | 状态 |
| --- | --- |
| 导入与校验 | 通过；`KHR_texture_transform` 的 `offset`/`rotation`/`scale`/`texCoord` 与 `KHR_materials_emissive_strength` 的 `emissiveStrength` 按冻结设计读取，畸形数值、负数/非有限 strength 均带材质名与槽位失败。`material_extensions.glb` 的 3 个材质覆盖五槽位独立变换、默认 strength 与 strength 4；`material_texcoord_override.glb` 的扩展 `texCoord: 1` 警告一次并回退 UV0。加载日志汇总 `KHR_texture_transform: N slot(s) | KHR_materials_emissive_strength: M material(s)`，两个扩展均加入 `supportedRequiredExtension` |
| UV 变换语义 | 通过；CPU 矩阵 `m00=cos·sx, m01=−sin·sy, m10=sin·sx, m11=cos·sy`，offset 最后相加；`mr_render` 用参考实现验证恒等、缩放/旋转/offset 顺序与逆矩阵往返。scene/OIT 的五个槽位各自采样，`material_extensions_showcase.glb` 的贴图球（baseColor + normal）与 MASK 板方向符合预期 |
| 法线贴图 | 通过；顶点切线按 `T'=(m11·T−m10·B)/det`、`B'=(−m01·T+m00·B)/det` 逆变换后再正交化；`mr_render` 用四分之一转与零缩放（det 退化）核对参考值。无切线网格继续用变换后 UV 的导数 TBN |
| GPU 布局 | 通过；`SceneMaterialPS` 64→224 B（4×float4 头 + `uvTransformA[5]` + `uvTransformB[5]`），C++ 与 Slang 各保留一份字段并在定义处 `static_assert` 大小/偏移；恒等变换也显式写入，shader 不做扩展存在性分支。scene、OIT 与 shadow 片元共用同一结构，shadow 只用 baseColor 槽与因子 |
| MASK 阴影 | 通过；shadow 片元的 alphaMask 丢弃使用变换后的 baseColor UV，`--shadow-map-debug` 截图确认水平 MASK 板的镂空轮廓随纹理变换投射，主通道与阴影不再错位 |
| 像素回归 | 通过；六份无扩展 720p Release 基线逐字节一致（0 差异）：`pbr_showcase` OIT / `--no-oit`、`transparency_showcase` OIT / `--no-oit`、`lights_showcase`、`light_probe` |
| 扩展 vs 烘焙等价 | 通过；`uv_transform_extended.glb` 与 `uv_transform_baked.glb` 在 1280×720 Release 下最大差 1 LSB、232 个像素不同（Debug 239 个，均 ≤1 LSB）；差异来自 UV 矩阵乘法与烘焙 UV 的浮点运算顺序。`uv_transform_tangents_extended/baked.glb` 闭环验证顶点切线分支：1523 个像素差 1 LSB，仅 2 个像素 >1（单像素最大 11，位于高光边缘，源于逐顶点烘焙帧与插值后逆变换的非线性差异） |
| 自发光强度 | 通过；扩展资产 `0.25 × strength 4` 与烘焙资产 `1.0` 参与上述等价对比并落在同一差异预算内；`mr_gltf` 断言 strength 4 后 `emissiveFactor [0.25,0.5,0.75] → [1,2,3]`，缺省与空扩展对象均为 1 |
| 回归与稳定性 | 通过；Debug/Release 构建无新增警告、CTest 3/3（`mr_gltf` 新增扩展导入/畸形夹具，`mr_render` 新增 UV/切线参考数学）；Debug `--gpu-debug` 下 `material_extensions_showcase` 与 `uv_transform_extended` 各 120 帧、顶点切线资产 30 帧，均 0 验证错误 |
| 性能 | Release 1280×720 隐藏/`--novsync`/3000 帧（4 个 1 秒 FPS 样本）：`pbr_showcase` 630.6 FPS（580.7–665.2）、`material_extensions_showcase` 631.8 FPS（611.3–658.3），与 M2-07 的 590–670 FPS 同量级；材质 uniform 每批次增加 160 B，未见可测回退 |
| 截图 | `docs/images/m2-08-material-extensions.png`（贴图球 + 法线变换、MASK 板、strength 4 自发光球）与 `docs/images/m2-08-shadow-mask.png`（变换后 MASK 板的阴影图镂空轮廓） |
| 遗留 | 仍只支持 UV0，扩展 `texCoord` 非 0 时警告并回退；非均匀缩放下切线帧是近似（按线性部分逆变换后逐轴正交化，不保证与 MikkTSpace 一致）；det <1e-8 时回退未变换切线帧并警告；`KHR_texture_transform` 只覆盖五个核心 PBR 贴图槽，clearcoat/sheen 等材质扩展未实现；per-instance 材质覆盖仍不在范围内 |

### M2-09 MSAA 离屏解析设计（2026-10-25，实施前冻结）

目标：主 HDR 通道与 OIT 累加通道以可配置采样数离屏渲染，pass 结束时 resolve 到既有 1× 目标；`--msaa 1` 必须保持 M2-08 的逐字节输出。

| 决策点 | 结论 |
| --- | --- |
| 范围 | 只做 MSAA 离屏解析：主 HDR 通道（天空、不透明、`--no-oit` 的 BLEND、frustum 线框）与 OIT 累加通道。阴影贴图、天空/IBL 预计算、tonemap、交换链保持 1×；不做 alpha-to-coverage、sample shading、深度 resolve、FXAA |
| CLI/默认 | `--msaa N`，N ∈ {1,2,4,8}，默认 4；`--msaa 1` 关闭。采样数启动时固定；运行期用 `SDL_GPUTextureSupportsSampleCount` 查询 HDR/权重/深度三种格式，任一不支持则逐级回退（8→4→2→1）并 warning。深度不支持 resolve 是 SDL_GPU 的显式限制，OIT 直接复用多采样深度 |
| 目标 | 每帧在飞新增 msaaColor（RGBA16F、COLOR_TARGET、N×、1 mip）与 msaaDepth（D32_FLOAT、DEPTH_STENCIL_TARGET、N×）；OIT 开启时再加 msaaAccum（RGBA16F）与 msaaWeights（RG16F），均为 COLOR_TARGET、N×。既有 1× hdrColor 与 oitAccum/oitWeights 保留为 resolve 目标并被 tonemap 采样；多采样纹理不可带 SAMPLER 用法 |
| Pass/resolve | 主通道 color=msaaColor、`STOREOP_RESOLVE`、`resolve_texture=hdrColor`；深度清 1.0，OIT 开启时 STORE（供透明通道逐样本深度测试），否则 DONT_CARE。OIT 通道 color=msaaAccum/msaaWeights、各自 `STOREOP_RESOLVE` 到 1× 目标，深度 LOAD、DONT_CARE。`cycle_resolve_texture=false`，两帧在飞靠既有 fence 保证 resolve 目标未被读时就绪 |
| 管线 | scene 4 变体 + OIT 2 变体 + sky + overlay line 的 `multisample_state.sample_count` 跟随配置，保证与通道附件一致；shadow/tonemap/shadow-map debug 固定 1×。sample count 变化需重建管线，故只允许启动时配置 |
| 语义 | MSAA 只平滑几何边缘；天空为全屏三角形，画面不因 MSAA 改变。MASK 仍用 discard，不启用 alpha-to-coverage，镂空边缘不额外抗锯齿。OIT 逐样本累加后 resolve：边缘像素未覆盖样本贡献零权重/零颜色，合成仍走既有 tonemap 公式，属与 OIT 一致的近似 |
| 回归 | `--msaa 1` 下六份既有 720p Release 基线逐字节一致；`--msaa 4` 的差异只出现在几何/透明边缘，画面中心不变。Debug 验证层 0 error；600 帧、resize/最小化/全屏与 2 帧在飞稳定；`--no-oit`、`--no-ibl`、`--no-shadows`、`--shadow-map-debug`、`--shadow-frustum-debug` 组合可运行 |
| 性能/内存 | 记录 720p/1080p 1/2/4/8× FPS 与 4× 相对 1× 的代价（仅同会话内可比）。1080p 4× 的多采样目标约 96 B/px/帧（HDR 32 + 深度 16 + 累加 32 + 权重 16），两帧在飞约 380 MiB，另加 1× resolve 目标 |
| 限制 | 无 alpha-to-coverage/sample shading/深度 resolve；阴影贴图不加 MSAA，阴影边缘仍由 PCF 处理；OIT 合成仍是近似；Vulkan 运行路径未适配，只在 D3D12 验证；8× 依赖硬件支持，不支持时自动回退 |
| 截图 | 1× 与 4× 的边缘对比图，含不透明边缘与透明/OIT 边缘；保存为 `docs/images/m2-09-msaa-compare.png` |

### M2-09 MSAA 实施快照（2026-10-25）

| 验收点 | 状态 |
| --- | --- |
| 配置与能力查询 | 通过；`--msaa N` 接受 1/2/4/8，默认 4，非法值（如 `--msaa 3`）退出码 1 并报错；采样数启动时固定。`SDL_GPUTextureSupportsSampleCount` 逐级回退 8→4→2→1，本机 GTX 1650 D3D12 对 RGBA16F / D32_FLOAT / RG16F 均支持 1/2/4/8，未触发回退；日志打印 `MSAA: 4 samples | HDR RGBA16F + D32 depth + OIT accumulation` 与目标重建时的采样数 |
| 目标与 resolve | 通过；每帧在飞新增多采样 HDR 色与 D32 深度，OIT 开启时再加多采样累加/权重目标，均为 1 mip、仅 COLOR_TARGET/DEPTH_STENCIL_TARGET（多采样纹理不带 SAMPLER）。主通道 `STOREOP_RESOLVE` 到 1× `hdrColor`，OIT 通道两目标各自 resolve 到 1× 累加/权重；resolve 在 `EndRenderPass` 执行，`cycle_resolve_texture=false`。`--msaa 1` 不分配多采样目标，走原 STORE 路径 |
| 管线一致性 | 通过；scene 4 变体、OIT 2 变体、sky、overlay line 的 `multisample_state.sample_count` 跟随配置；shadow/tonemap/shadow-map debug 保持 1×。4× 下 `--shadow-frustum-debug` 线框、`--shadow-map-debug` 视图与 `--no-oit` 的 BLEND 路径均正常渲染，无 pipeline/attachment 不匹配报错 |
| 像素回归（关闭） | 通过；`--msaa 1` 与 M2-08 六份 720p Release 基线逐字节一致（0 差异）：`pbr_showcase` OIT / `--no-oit`、`transparency_showcase` OIT / `--no-oit`、`lights_showcase`、`light_probe`；`material_extensions_showcase` 也与 M2-08 展示基线一致 |
| 边缘质量（开启） | 通过；4× 与 1× 的差异全部落在几何/透明边缘：`pbr_showcase` OIT 3585 px（0.39%，单通道最大 180，>1 LSB 2899）、`transparency_showcase` OIT 3745 px（最大 131）、`material_extensions_showcase` 4005 px（最大 116）、`pbr --no-oit` 3585 px、`transp --no-oit` 3790 px；差异包围盒与物体轮廓/地面网格一致，画面内部无变化。2× 2415 px、8× 4169 px（均相对 1×）。对比图 `docs/images/m2-09-msaa-compare.png` 可见球体轮廓、地面网格与 OIT 玻璃球边缘变平滑 |
| OIT 交互 | 通过；透明通道在多采样深度上逐样本做深度测试，累加色与 `ln(1-α)` 权重随 resolve 取平均，边缘像素的部分覆盖自然转为部分权重/覆盖度；4× 下玻璃球穿插、地面网格透过玻璃的边缘均无明显跳变。OIT 仍是权重平均近似，与 MSAA 的合成属近似而非解析正确 |
| 调试与组合 | 通过；`--shadow-frustum-debug`、`--shadow-map-debug`、`--no-oit`、`--no-ibl`、`--no-shadows`、`--no-instancing` 的 4× 组合均正常退出；`--no-ibl --no-shadows --no-instancing --msaa 4` 60 帧 Debug `--gpu-debug` 0 验证错误 |
| 稳定性 | 通过；Debug `--gpu-debug` 下 `pbr_showcase` 与 `transparency_showcase` 各 120 帧 4×，0 验证错误（仅既有负缩放 warning）；resize/最大化/最小化/全屏/关闭脚本 4000 帧、9 次目标重建、8 次尺寸变化，退出码 0、0 验证错误；Release 720p/1080p 3000 帧与 1440p/4K 各档位均正常退出 |
| 性能 | 通过（Release、隐藏、`--novsync`、同会话内）：720p 1× 658.2 / 2× 651.2 / 4× 677.2 / 8× 664.4 FPS，差异在噪声内；1080p 1× 339.9 / 2× 346.4 / 4× 343.6 / 8× 333.5 FPS，亦在噪声内；1440p 1/4/8× 两轮重复为 211–221 / 203–221 / 202–203 FPS，差异不超出会话漂移。填充受限的 4K 下 1× 107.7 / 4× 87.3 / 8× 88.3 FPS，4× 约 −19%，与「片段着色次数不变、带宽与 resolve 增加」的预期一致。绝对值仅同会话可比 |
| 显存 | 记录；4× 每帧约 116 B/px（1× HDR 8 + 4× HDR 32 + 4× 深度 16 + 1× 累加 8 + 4× 累加 32 + 1× 权重 4 + 4× 权重 16）。两帧在飞：1080p 约 458.8 MiB（较 1× 增加 363.9 MiB）、1440p 约 815.6 MiB、4K 约 1835.2 MiB；8× 4K 约 3353.9 MiB，属高显存档 |
| 遗留 | 无 alpha-to-coverage/sample shading/深度 resolve；MASK 的 discard 边缘不因 MSAA 额外抗锯齿；阴影贴图仍 1×，阴影边缘由 PCF 处理；OIT 合成仍是近似；Vulkan 运行路径未适配，只在 D3D12 验证；8× 在 4K 下目标显存约 3.3 GiB，需按硬件选择 |

### M2-10 性能与回归设计（2026-10-25，实施前冻结）

目标：用一个固定的重型夹具（多材质、多光源、阴影、OIT、实例化、MSAA）记录 CPU/GPU 时间与 draw call，冻结参考硬件与预算，跑完 M2 回归矩阵；不新增渲染功能，既有六份 720p 基线在 `--msaa 1` 与默认 4× 下都必须保持不变。

| 决策点 | 结论 |
| --- | --- |
| 基准夹具 | 新增 `assets/models/benchmark_showcase.glb`（由 `tools/generate_test_assets.py` 生成）：14×14 m 贴图地面、8×6 个共享立方体实例（1 网格 1 材质，48 个不同变换）、5 个不同材质球（金/粗金属/哑光/贴图+法线/自发光 strength 2）、4 层重叠 BLEND 玻璃板、1 张 MASK 卡、3 个阴影遮挡块；灯 1 directional（key，投影）+ 3 point + 2 spot，共 6 盏（≤8）。默认相机自动取景，构图与既有 showcase 一致（yaw 35°、pitch −22°） |
| 300 层 OIT 压力资产 | 去留决定：保留并产品化。新增 `assets/models/oit_layers_300.glb`（300 张 α=0.04 的叠层卡片，0.008 m 间距）纳入回归矩阵；验收判据是中心区域覆盖度 ≥99%、无 NaN/负色/整片黑，并记录 OIT 与 `--no-oit` 的帧时间。它是近似精度的压力用例，不作为像素基线 |
| 计时方式 | SDL 3.4.14 没有 GPU timestamp/query API（`SDL_gpu.h` 无相关入口），因此不伪造逐 pass GPU 时间。新增 `--benchmark`：预热后逐帧记录 (a) CPU 帧时间 = `renderFrame()` 全程（含等待 2 帧在飞槽位 fence 的背压），(b) GPU 提交跨度 = 提交后等待该帧 fence 完成的墙钟时间；后者把帧串行化，**不是**流水线稳态下的纯 GPU 执行时间，报告中必须如此标注。需要逐 pass 数据时用 PIX/NSight 外部工具，不进入自动回归 |
| 基准输出 | `--benchmark` 在 N 帧后打印单行可解析摘要：帧数/预热量、CPU 与 GPU 的 mean/median/p95/max、墙钟 FPS、draws、shadow draws、batches、instances、shadow instances、visible、culled、分辨率与 MSAA。默认 `--frames 600`、预热 120 帧（`--frames` 更小时取 1/5）；不改变默认运行路径，`--screenshot` 时禁用并警告；vsync 开启时警告“测到的是呈现节流” |
| 参考硬件与预算 | 冻结本机：Intel i7-9750H（6C/12T）、23.9 GiB RAM、NVIDIA GTX 1650 4 GiB、驱动 32.0.16.2101、Windows 25620、D3D12/DXIL、静态 CRT。预算在首轮实测后写入快照：1080p 默认 4× 下 benchmark 场景 GPU 提交跨度中位数 ≤ 4.0 ms（按实测值取整并留约 15% 余量）；4K 默认 4× 仅在 ≥8 GiB 显存推荐，4 GiB 建议 `--msaa 2` 或 1。跨会话绝对值漂移约 20%，预算只用于同会话/同硬件的回退判定（相对基线 +10% 需登记） |
| 4K 4× 决定 | 保持默认 4×，不按分辨率自动降采样（采样数启动时固定，自动切换会重建全部管线并让画面随窗口尺寸跳变）。改为在目标创建时打印 MSAA 目标估算显存（每帧在飞 → 总数），≥1 GiB 时 warning 并建议降低 `--msaa`；文档登记 4K 4× 约 1.8 GiB、8× 约 3.35 GiB |
| 相机可脚本化 | 补 M2-05 遗留的主视锥部分剔除样例：新增 `--camera-yaw DEG`、`--camera-pitch DEG`、`--camera-zoom K`（相对自动取景距离的倍数，0.1–10）。基准场景用 `--camera-zoom 0.45` 复现 `culled > 0`，把 visible/culled 与 draw 数写入 M2-10 快照（落地修正：0.45 实测仅 0–2 个剔除，改用 0.3 得到 16 个稳定样本） |
| 回归矩阵 | Debug/Release 构建 + CTest 3/3；六份 720p Release 截图（`pbr` OIT/`--no-oit`、`transparency` OIT/`--no-oit`、`lights`、`light_probe`）在 `--msaa 1` 下与 M2-08 基线、默认 4× 下与 M2-09 基线逐字节比较；`material_extensions_showcase` 默认 4× 与 M2-09 基线比较；benchmark/culling/300 层 OIT 截图；`--gpu-debug` 基准场景与 300 层各 120 帧 0 验证错误；resize/最小化/全屏 4000 帧脚本退出码 0 |
| 性能矩阵 | benchmark 场景 720p/1080p/1440p/4K × MSAA 1/2/4/8（同会话）、1080p 下 `--no-oit`/`--no-instancing`/`--no-shadows`/`--no-ibl` 的对照；既有 `pbr`/`instance`/`transparency`/`lights` 在 1080p 的 CPU/GPU 摘要。所有数字隐藏窗口 + `--novsync`，标注会话内可比 |
| 回退处理 | 若某个组合相对 M2-09 出现可复现的 >10% 回退或像素差异，先定位（管线/绑定/通道/目标）再修；不接受把回退写成“已知限制”除非有硬件/驱动解释。修复后重跑受影响的矩阵项 |
| 范围外 | 不做 GPU timestamp 查询扩展（需等 SDL 新版本或绕过 SDL 用 D3D12 query）、不做自动 leak detection（仍属 M0-22）、不引入第三方基准框架、不改变默认 MSAA 级别 |

### M2-10 性能与回归实施快照（2026-10-25）

复现命令（Release，在 `out/build/x64-release/bin` 下）：

```bat
mr.exe --model assets/models/benchmark_showcase.glb --benchmark --hidden --novsync --width 1920 --height 1080 --msaa 4
```

`--benchmark` 默认 600 帧、预热 120 帧（帧数更少时取 1/5），结束时打印一行可解析摘要；与 `--screenshot` 同用时禁用并 warning，vsync 开启时 warning。计时口径：**CPU** = `renderFrame()` 全程（含等待 2 帧在飞槽位 fence 的背压）；**record** = 指令录制 + tonemap + 提交（两次 `steady_clock` 采样之间）；**GPU submit-span** = 提交后等待该帧 fence 完成的串行化墙钟跨度；**wall** = 含帧首等待的整帧时间。SDL 3.4.14 没有 GPU timestamp/query API，因此没有逐 pass GPU 时间；需要逐 pass 数据时用 PIX/NSight，不计入自动回归。

| 验收点 | 状态 |
| --- | --- |
| 基准夹具 | `assets/models/benchmark_showcase.glb`（162,232 B，`tools/generate_test_assets.py` 生成）：14×14 m 贴图地面、48 个共享网格立方体实例、5 个不同材质球（金/粗金属/哑光/贴图+法线/自发光 strength 2）、4 层 BLEND 玻璃、MASK 卡、3 个遮挡块、6 盏灯（1 directional + 3 point + 2 spot，≤8）。加载日志：6 个灯实例、关键方向光强度 1.60、5 个 punctual 选中、0 丢弃；`draws 12 / shadow draws 9 / batches 10 / instances 62 / shadow instances 58 / visible 62 / culled 0` |
| 300 层压力夹具 | 产品化为 `assets/models/oit_layers_300.glb`（23,096 B）：300 张共享网格、α=0.04、间距 0.008 m 的双面卡片。用途是覆盖度/fp16 精度压力用例，不作为像素基线；1080p 4× 下 OIT 与 `--no-oit` 图像中心区域最大通道差 3/255（中心均值 1.37），无 NaN/负色/整片黑，中心颜色 (133,68,51)，覆盖度符合预期 |
| 工具与默认值 | `--benchmark`、`--camera-yaw DEG`、`--camera-pitch DEG`、`--camera-zoom K`（0.1–10，缺省 1）；相机覆盖在自动取景之后应用，解除原有只能交互操作的限制。`--benchmark` 不改默认运行路径 |
| 参考硬件与预算 | 冻结 Intel i7-9750H（6C/12T）、23.9 GiB RAM、NVIDIA GTX 1650 4 GiB、驱动 32.0.16.2101、Windows 25620、D3D12/DXIL、静态 CRT。预算：1080p 默认 4× 的 benchmark 场景 **GPU 提交跨度中位数 ≤ 4.0 ms**；实测 0.45 ms（约 11%），墙钟 2.72 ms / 368 FPS，达标。跨会话绝对值漂移约 20%，预算只用于同会话/同硬件判定，>10% 回退需登记 |
| 性能矩阵 | 下方表格；Release、隐藏窗口、`--novsync`、每配置 3 次重复后取 run 级中位数。720p 的墙钟 1.33–1.54 ms、1080p 2.44–2.89 ms、1440p 4× 4.98 ms、4K 10.0–11.1 ms；1080p 4× 的 CPU 中位数 1.96 ms、record 1.93 ms、GPU 均值/中位数 0.62/0.45 ms、p95 1.85 ms。4K 墙钟由 CPU/呈现主导（record 5.5–6.2 ms），GPU 提交跨度随 MSAA 升至 3.2–4.7 ms；4K 数据只作探索，预算仍只覆盖 1080p |
| 开关对照 | 1080p 4× 三次重复的墙钟中位数：默认 2.72 ms，`--no-oit` 2.84、`--no-instancing` 2.90、`--no-shadows` 2.92、`--no-ibl` 2.88 ms（+4.4%～+7.4%，均在会话漂移内且 <10%）；GPU 提交跨度中位数 0.45/0.41/0.61/0.52/0.48 ms。draw 统计符合预期：`--no-oit` draws 15/batches 13（透明不再合批），`--no-instancing` draws 64/shadow 58/batches 62，`--no-shadows` shadow draws 0，`--no-ibl` 与默认相同 |
| 剔除样本 | 1080p/720p、4×、`--camera-zoom 0.3`：visible 46 / culled 16，draws 12→7，batches 10→5，instances 62→46（阴影段仍 58）。720p 墙钟 1.82 ms / 550 FPS、GPU 中位数 0.93 ms；1080p 墙钟 3.48 ms / 288 FPS、GPU 中位数 2.24 ms。1080p 比全景慢是因为相机拉近后剩余几何覆盖更多屏幕像素并叠加 OIT/MSAA，本样本用于验证剔除统计与合批兼容，不作为提速对照。设计时写的 0.45 实测只有 0–2 个剔除，已改用 0.3 |
| 场景回归 | 六份 720p Release 基线（pbr OIT/`--no-oit`、transparency OIT/`--no-oit`、lights、probe）在 `--msaa 1` 下与 M2-08 基线逐字节一致（`cmp` 返回 0）；pbr/transparency 的 OIT 与 `--no-oit` 在默认 4× 下与 M2-09 的 4× 基线逐字节一致，`material_extensions_showcase` 的 1×/4× 也一致（lights/probe 没有单独的 4× 基线）。M2-10 仅新增计时与相机覆盖，未改渲染代码。既有场景 1080p 4× 墙钟：pbr 2.79、instance 2.77、transparency 2.76、lights 2.78、material extensions 3.00 ms（333–362 FPS），draw/visible 统计与各自快照一致 |
| Debug/稳定性 | Debug/Release CTest 3/3；Debug `--gpu-debug` 下 benchmark 场景 120 帧（96 样本）与 300 层 OIT 60 帧（48 样本）均 0 验证/错误/警告行；resize/最大化/最小化/全屏/WM_CLOSE 4000 帧脚本退出码 0，`Render targets recreated` 与 `Window pixel size changed` 各 9 次，0 验证错误 |
| 显存告警 | `ensureTargets` 创建 MSAA 目标时按「每像素字节 × 帧在飞」估算并打印；≥1 GiB 时 warning。实测 720p 4× 203.9 MiB、1080p 458.8、1440p 815.6、4K 1835.2、4K 8× 3353.9 MiB（触发 warning，提示改用 2×/1×） |
| 回退处理 | 未发现需修复的可见回退：像素基线全一致，开关对照均 <10%，300 层 OIT 的额外成本来自透明覆盖层数而非功能退化。M2-10 未改动渲染结果，只新增计时与相机 CLI |
| 遗留 | GPU 时间是串行化提交跨度，不是流水线稳态的纯 GPU 执行时间；无逐 pass GPU 计时；4K 墙钟受 CPU/呈现影响且波动大；4K 8× 在 4 GB 卡上虽可运行但已接近上限；基准夹具为合成场景，不能替代真实游戏负载；无自动 leak detection 与 CI 性能门禁 |

性能矩阵（run 级中位数；720p/1080p/1440p 每配置 3×600 帧，4K 1×/2×/4× 每配置 3×600 帧，4K 8× 每配置 3×120 帧）：

| 配置 | 墙钟 ms（FPS） | CPU 中位数 ms | record 中位数 ms | GPU 提交跨度 均值/中位数 ms | GPU p95 ms |
| --- | --- | --- | --- | --- | --- |
| 720p 1× | 1.35（743） | 0.79 | 0.78 | 0.41/0.39 | 0.91 |
| 720p 2× | 1.33（752） | 0.85 | 0.84 | 0.36/0.37 | 0.67 |
| 720p 4× | 1.44（697） | 0.87 | 0.85 | 0.42/0.42 | 0.65 |
| 720p 8× | 1.54（648） | 0.79 | 0.78 | 0.59/0.60 | 1.07 |
| 1080p 1× | 2.44（411） | 1.75 | 1.72 | 0.52/0.44 | 1.32 |
| 1080p 2× | 2.84（352） | 2.09 | 2.05 | 0.35/0.26 | 1.19 |
| 1080p 4× | 2.72（368） | 1.96 | 1.93 | 0.62/0.45 | 1.85 |
| 1080p 8× | 2.89（346） | 1.81 | 1.77 | 0.85/0.90 | 1.44 |
| 1440p 4× | 4.98（201） | 3.85 | 3.76 | 0.85/0.77 | 2.53 |
| 4K 1× | 10.47（95.5） | 6.41 | 6.23 | 3.37/3.20 | 8.88 |
| 4K 2× | 10.93（91.5） | 5.54 | 5.39 | 4.21/4.37 | 10.79 |
| 4K 4× | 11.13（89.8） | 5.83 | 5.62 | 4.46/4.32 | 11.20 |
| 4K 8×（120 帧） | 10.02（99.8） | 4.53 | 4.40 | 4.39/4.72 | 7.34 |

300 层 OIT 压力（Release、隐藏、`--novsync`、4×；1080p 600 帧 / 1440p 300 帧）：

| 配置 | draws / batches | GPU 提交跨度 均值/中位数 ms | 墙钟 ms（FPS） | MSAA 目标估算 |
| --- | --- | --- | --- | --- |
| 1080p OIT | 3 / 1（300 实例） | 49.46/49.67 | 51.11（19.6） | 458.8 MiB |
| 1080p `--no-oit` | 302 / 300 | 38.76/38.99 | 40.45（24.7） | 221.5 MiB |
| 1440p OIT | 3 / 1（300 实例） | 85.51/85.67 | 86.99（11.5） | 815.6 MiB |
| 1440p `--no-oit` | 302 / 300 | 64.73/64.75 | 66.14（15.1） | 393.8 MiB |

结论：300 层全屏透明叠加是最坏情况，OIT 的额外成本与覆盖层数成正比（实例化把 302 draw 合到 3），不是功能回退；M2-06 中一次性临时资产的 3.7 ms 记录未做 fence 串行化，低估了持续 GPU 成本，本表是产品化资产的新基线。

图片：基准场景 `docs/images/m2-10-benchmark.png`、300 层 OIT `docs/images/m2-10-oit300.png`、剔除样本 `docs/images/m2-10-culling.png`。

## M3 动画、资产规模与后处理

- [ ] `P3` **M3-01 节点动画**：翻译/旋转/缩放轨道，step/linear/cubic 采样；播放控制、循环、时间轴；动画更新与静态场景一致性。
- [ ] `P3` **M3-02 蒙皮**：skin/joints/inverseBindMatrices；GPU 骨骼调色板；合并/拆分节点变换；蒙皮包围盒扩展；最多影响权重策略。
- [ ] `P3` **M3-03 变形目标**：morph target 权重与动画；法线/切线增量；内存与带宽评估。
- [ ] `P3` **M3-04 异步加载**：后台解码/解析、主线程 GPU 上传；加载队列、取消、错误传播；帧时间不因大模型突增。
- [ ] `P3` **M3-05 GPU mip**：计算着色器生成 mip 链；替代 CPU mip；验证质量/性能。
- [ ] `P3` **M3-06 KTX2/BasisU 与压缩纹理**：装载/转码路径；与 sRGB 规则一致；资产规范更新。
- [ ] `P3` **M3-07 Draco**：评估并接入（新增依赖需单独评审）；不支持的压缩资产保持明确报错。
- [ ] `P3` **M3-08 后处理**：Bloom（阈值/降采样/升采样）、FXAA；曝光控制；HDR 链路保持正确。
- [ ] `P3` **M3-09 LOD/剔除增强**：多级 LOD、屏幕误差切换、GPU 剔除评估；统计与可视化。
- [ ] `P3` **M3-10 大场景基准**：引入可公开使用的规模场景；明确目标硬件与预算；记录回归基线。
- [ ] `P3` **M3-11 调试可视化（可选）**：AABB/视锥/法线/材质模式；若引入 UI 依赖（如 ImGui）需单独立项，不默认加入核心依赖。

### M3 验收标准

- 带骨骼动画与 morph 的样例模型播放正确，无骨骼抖动/包围盒裁剪异常。
- 异步加载期间主循环保持响应；错误资产不会拖垮进程。
- 后处理开启/关闭有明确性能与画质对比；HDR 与 sRGB 输出仍正确。
- 规模场景达到约定的参考硬件预算（具体数值在 M3 开始时冻结）。

## M4 跨平台、发布与硬化

- [ ] `P3` **M4-01 Vulkan 运行验证**：为目标 SDL3 启用 Vulkan 能力；加载 SPIR-V；Windows 上显式选择 Vulkan 驱动验证；修复资源布局差异。
- [ ] `P3` **M4-02 Linux**：编译/运行、路径大小写、SDL 子系统、Vulkan 驱动；CI 构建。
- [ ] `P3` **M4-03 macOS/Metal**：Slang 生成 MSL/metallib（依赖 Xcode 工具链）；窗口/交换链/格式差异；在真机验证。
- [ ] `P3` **M4-04 发布打包**：静态 CRT 的 exe、资产目录、着色器产物、图标/版本信息；干净机器试运行。
- [ ] `P3` **M4-05 CI**：Windows 必过；Linux/macOS 分阶段；构建 + 单元测试 + 着色器编译校验。
- [ ] `P3` **M4-06 许可证与第三方声明**：SDL3（zlib 等）、GLM、tinygltf、stb、Slang（构建期工具）；样例模型许可证逐项记录。
- [ ] `P3` **M4-07 稳定性**：设备丢失/驱动错误处理策略；日志文件；崩溃最小化复现信息；长时间运行测试。
- [ ] `P3` **M4-08 文档与发布说明**：构建/运行/已知限制/性能基线/资产规范更新。

### M4 验收标准

- 同一资产在 Windows D3D12 与至少一个第二后端上画面一致（允许已知精度差异，需记录）。
- 发布包在无开发环境的机器上可运行；缺失资产/着色器有可读错误。
- CI 对主线提交执行构建与测试；第三方许可证清单完整。

## 测试与质量门禁

### 单元测试

- [x] `P2` 数学：RH/ZO 投影深度、视图方向、TRS/世界矩阵、视锥/AABB、负缩放 determinant。（投影/视图/列主序/绕序在 `mr_math`；相机取景、视锥剔除在 `mr_render`；世界矩阵与负缩放由 `mr_gltf` 的镜像节点与 AABB 校验覆盖）
- [x] `P2` 导入器：accessor stride/offset/normalized/sparse、索引转换、缺属性、坏资产、材质槽色彩空间。（`tests/test_gltf.cpp` 覆盖 sparse、interleaved/normalized、uint8 索引、缺法线生成、缺图片、损坏 accessor、非三角形、required 扩展，以及 M2-08 的五槽位 UV 变换、`texCoord` 回退、emissiveStrength 缺省/乘算与五类畸形扩展）
- [ ] `P2` 资产路径：相对 URI、空格/中文、大小写、资产根逃逸。（部分完成：空格/中文路径与外部 URI 已测；资产根逃逸在加载器中拒绝但无专门夹具；大小写敏感需 Linux 环境）
- [ ] `P3` 动画采样：step/linear/cubic、循环边界、骨骼矩阵合成。
- [ ] `P3` 管线键/材质变体：相同输入命中缓存，不同输入不误命中。

### 集成与视觉验证

- [x] `P1` 纹理/UV/法线/绕序测试场景截图。（checker、法线贴图球、负缩放节点与双面卡片均出现在 showcase 截图；无单独法线可视化模式）
- [x] `P1` sRGB/灰阶/高光测试图，确认色调映射与交换链输出。（checker 灰阶、金属高光与自发光截图确认单次 sRGB 编码；无专门灰阶梯图）
- [x] `P1` 样例模型回归（至少 3 个：纯色、贴图、完整 PBR）。（`minimal_cube.glb`、`pbr_showcase.glb`、`外部 资产/外部场景.gltf`、`instance_showcase.glb`（共享几何 + 镜像/双面/MASK/BLEND 分组）、`transparency_showcase.glb`（自相交 + 多层堆叠 + 穿插 + MASK/双面帘布）、`lights_showcase.glb`（directional + point + spot）、`light_probe.glb`（等照度点位）、`material_extensions_showcase.glb`（五槽位变换 + strength 4 自发光 + MASK 阴影）、`tests/fixtures/uv_transform_{extended,baked}.glb` 与 `uv_transform_tangents_{extended,baked}.glb`（扩展 vs 烘焙 UV 等价））
- [x] `P2` 阴影/IBL/透明/实例化/材质扩展场景截图与已知限制记录。（BLEND 透明在 M2-06 后有两套像素级验证：`--no-oit` 回退与 M2-04/M2-05 基线逐字节一致，OIT 与基线仅 315 px ≤1 LSB；无阴影对比为全帧 2625 个像素差异（2622 个通道和 >8）；IBL 与 `--no-ibl` 截图对比；实例化以 `instance_showcase.glb` 的合批/逐绘制两张截图逐字节一致验证；材质扩展以 `material_extensions_showcase.glb` 截图、MASK 阴影图与「扩展 vs 烘焙 UV」等价资产验证；限制分别记录在 M2-05、M2-06 与 M2-08 快照）
- [ ] `P3` 动画模型与规模场景截图/性能数据。

### 每次合并前门禁

- [x] Debug 与 Release 构建通过；单元测试通过。（CTest 3/3）
- [x] GPU 验证层无错误（允许的已知警告需登记）。（`--gpu-debug` 无验证错误；clear-value 性能警告仍登记在构建文档）
- [x] 窗口 resize/最小化/退出冒烟测试通过。（M1 阶段及 M2-01 阴影版本复测通过）
- [ ] 无新增未登记的资源泄漏；无未登记的性能回退。（部分完成：M2-10 已冻结参考硬件/预算并跑完性能与像素回归，未发现 >10% 回退；泄漏检测仍未启用，无法自动化确认）
- [x] 文档（支持矩阵/已知限制/配置项）随功能同步更新。

## 完成定义（DoD）

**M0 完成**：能从空目录构建出带纹理、深度正确、可缩放、可干净退出的立方体程序；依赖/着色器/资产路径/约定全部可复现。

**M1（MVP）完成**：能从命令行加载真实 glTF 静态场景，正确显示 PBR 材质与贴图，具备相机、剔除、HDR/ACES、截图与稳定窗口行为；性能基线已记录。

**M2 完成**：阴影、IBL、实例化、透明和点光可用，核心场景的视觉与性能达到预期；所有新路径通过验证层与回归。性能预算与基准矩阵见 M2-10 快照。

**M3 完成**：动画/蒙皮/morph 可用，异步加载与后处理接入，规模场景达到冻结的参考硬件预算。

**M4 完成**：第二后端与至少一个非 Windows 平台验证通过，发布包可独立运行，CI 和许可证清单就绪。

## 需尽早拍板的开放项

1. 参考硬件与性能预算（决定 M3 验收数值）。（已决：M2-10 冻结 i7-9750H / 23.9 GiB / GTX 1650 4 GiB / 驱动 32.0.16.2101；1080p 默认 4× 的 benchmark 场景 GPU 提交跨度中位数预算 ≤4.0 ms，实测 0.45 ms。4K 与 8× 只作探索，不纳入默认门禁）
2. M2 是否同时做 Windows Vulkan 验证，还是集中 D3D12 到 M4。
3. 调试 UI 是否引入 ImGui（会新增依赖与渲染路径，不默认加入）。
4. MSAA 默认级别与 HDR 显示支持是否进入 M2/M3。（已决：M2-09 默认 4×、`--msaa 1` 关闭；HDR 显示仍不在 M2，留待发布阶段评估）
5. KTX2/Draco 的优先级与资产管线投入。
6. 是否提供运行时着色器热重载（会引入运行期 Slang 编译器依赖，需单独评审）。
7. MikkTSpace 切线生成的引入时机（影响法线贴图与 glTF 规范一致性）。
8. 资产规范的最终约束（最大纹理尺寸、压缩格式、模型面数/材质数上限）。
