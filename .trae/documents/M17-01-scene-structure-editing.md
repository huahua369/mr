# M17-01 运行期场景结构编辑 v1 — 实施计划

## Context

2026-11-12 的编辑器 / 运行时复评把「场景结构编辑」列为 P1 缺口：当前 C ABI 只能改已装载节点的姿态、可见性、材质因子与灯，不能增删节点、复制子树或重挂父子。本批把该缺口收敛为四项结构操作，不引入新的几何上传面。

作者已拍板的四条边界：

1. 范围 = 新增空节点（分组）、复制整棵子树、删除子树、重挂节点；不做新网格导入 / 新建图元。
2. 身份 = 追加 + 墓碑：节点索引永不迁移，删除置 `inScene=false` 并禁用其图元，新节点追加到表尾；`MrEntityId` 在同一装载代内保持有效。
3. 复制 = 深拷贝整棵子树，只复制静态图元；子树内任一图元 `skin >= 0` 或 `morph >= 0` 时整次调用拒绝，返回 `MR_ERR_UNAVAILABLE`。
4. 重挂 = 只改 `parent`，保留节点自己的局部 TRS，世界位姿随新父级变化。

目标：公开面 102 → 106，四个新符号，无公开结构体布局变化；同一老板本的宿主不受影响。

## 范围与非目标

**做**：节点表追加、子树墓碑、子树深拷贝（共享原顶点 / 索引区间）、重挂、图元禁用标志、拾取 / 包围盒 / 阴影 / 统计的禁用过滤、实例缓冲扩容、拾取几何与材质基线的同步扩展、灯所有权的最小处理、文档与门禁。

**不做**：新网格 / 新图元导入、紧凑节点表与稳定句柄换代、蒙皮 / morph 图元的复制、逐图元增删、节点改名、撤销 / 序列化 / UI（仍归宿主）、跨装载存活、多源 world 变更后的编辑保留。

## 数据模型

- `src/asset/gltf.h`：`Primitive` 末尾增加 `bool enabled = true;`。所有遍历图元的路径先判 `enabled`：
  - `src/render/renderer.cpp` 的 `buildDrawList`（含阴影投射者与 LOD 计数）、`applyPoseDerivedState` 的包围盒循环、`recomputeSceneBounds`、`logSceneSummary`、`nodeSnapshot` 的子树 AABB、`queryRay` / `queryBox`、`buildPickGeometry` 的统计。
  - `mr_scene_primitive_info` 的 `flags` 增加 bit3 `disabled`，头文件注释同步。
- 删除不改表长：目标子树的所有 `SceneNode.inScene = false`，其图元 `enabled = false`。`mr_entity_count` / `mr_scene_node_count` 仍报表大小（既有「上界」契约），墓碑节点 `in_scene = 0`，既有 `mr_entity_*` 写入因 `inScene` 检查自动拒绝。
- 新增节点：`SceneNode` 追加，`inScene=true`、`visible=true`、单位 TRS、空名字；`scene_.nodeMorphWeights` 追加空 `MorphWeightRange`，保持与节点表等长；`scene_.nodeOrder` 追加到末尾（父已在前）。
- 重挂：只改 `parent`；把被移动子树在 `nodeOrder` 中整体挪到末尾，保持子树内部父先子后，保证 `composeWorldPose` 先算新父级。
- 复制：前序收集 `inScene` 的子树节点；根副本沿用源根节点的父级；副本按父先子后追加到节点表与 `nodeOrder`；每个副本图元复制 `firstIndex / indexCount / baseVertex / vertexCount / material / localBounds / alphaMode / doubleSided / mirrored`，强制 `skin=-1, morph=-1, lod=-1, lodLevel=0, morphWeightBase=0, morphWeightCount=0, enabled=true`；只复制源图元中 `lod < 0 || lodLevel == 0` 的项，避免把整条 LOD 链都复制成常驻图元。
- 不新增 `SceneNode` 字段；`MrEntityId` 编码不变（运行时节点索引不在任何 source 范围内，`entityIdOf` 回退为低 32 位，索引唯一即无碰撞）。

## Renderer 变更

`src/render/renderer.h/.cpp` 新增四个入口（C ABI 只做转调与文案）：

```cpp
bool addEntityNode(uint32_t parent, uint32_t& out, std::string& error);
bool duplicateEntityNode(uint32_t source, uint32_t& out, std::string& error);
bool removeEntityNode(uint32_t node, std::string& error);
bool reparentEntityNode(uint32_t node, uint32_t newParent, std::string& error);
```

共同规则：

- 先 `sceneReady()` 且 `!pendingLoad()`；失败留给门面报 `MR_ERR_UNAVAILABLE`。
- 真正改表前 `waitForAllFences(error)`（复用既有 `renderer.cpp` 的等待路径），失败即返回、零写入。
- 节点上限 `kMaxRuntimeNodes = 65536`；图元上限沿用 `asset::kMaxPrimitives`。
- 成功收尾统一 `finishStructuralEdit()`：`++visibilityStamp_`、`visibilityCache_.clear()`、`lightsDirty_ = true`、`resetTaaHistory()`；**不递增 `worldGeneration_`**（结构编辑不是装载，`MrEntityId` 保持有效）。

各操作：

- `addEntityNode`：校验父索引（`MR_ENTITY_INDEX_NONE` 为根）与 `inScene`；追加节点。
- `duplicateEntityNode`：先整树预检静态图元与容量，再复制；新增图元后：
  - `scene_.primitives.size() * 2 > instanceCapacity_` 时，在已等待 fence 的前提下调用 `createInstanceBuffers(error)` 重建每帧 `instanceBuffer / instanceTransfer`，并 `instanceScratch_.reserve(instanceCapacity_)`；
  - `primitiveLoadMaterial_.push_back(副本材质)`；`primitivePaletteOffsets_.push_back(kNoSkinPalette)`；`morphBlockRanges_.push_back({})`；
  - `config_.retainGeometry` 时对每个新图元 `pickGeometry_.emplace_back().build(...)`，索引与图元表等长；
  - `primitiveWindingSigns_` 由下一帧的既有 resize 补齐。
- `removeEntityNode`：前序收集子树；节点 `inScene=false`、图元 `enabled=false`；不缩表、不移灯表项。
- `reparentEntityNode`：拒绝越界、非 `inScene`、自指、把节点挂到自己的后代；改 `parent` 后把子树挪到 `nodeOrder` 末尾。
- 灯：`resolveLights` 与 `applyPoseDerivedState` 的灯循环跳过「runtime 灯且所有者节点已不在场景」的项；导入灯不删除、不改表，key 灯行为保持。宿主可用 `mr_light_remove` 清运行时灯。
- 删除 / 复制后 `scene_.boundsMin/Max` 与阴影拟合由下一帧的既有 `applyPoseDerivedState` 重算，不在 ABI 调用里额外跑一遍。

## C ABI

`include/mr/mr.h` 末尾（`mr_tick_count` 之后）追加：

```c
#define MR_ENTITY_INDEX_NONE UINT32_MAX

MR_API MrResult mr_entity_add(MrRenderer* renderer, uint32_t parent,
                              uint32_t* out_entity);
MR_API MrResult mr_entity_duplicate(MrRenderer* renderer, uint32_t source,
                                    uint32_t* out_entity);
MR_API MrResult mr_entity_remove(MrRenderer* renderer, uint32_t entity);
MR_API MrResult mr_entity_reparent(MrRenderer* renderer, uint32_t entity,
                                   uint32_t new_parent);
```

`src/api/capi.cpp`：

- `add/duplicate` 用 `beginQuery`（句柄 + `out_entity`），`remove/reparent` 用 `beginHandle`；渲染器返回 false 时用 `resultForFailure(error)`。
- 拒绝顺序与固定文案（每条都先 `remember` 再 `logError`）：
  - `renderer is null.` / `out_entity is null.`
  - `there is no imported scene.`（`MR_ERR_UNAVAILABLE`）
  - `a load is pending.`（`MR_ERR_UNAVAILABLE`）
  - `entity/source/parent is at or past the node table size.`
  - `entity/source/parent is not part of the scene.`
  - `mr_entity_duplicate: source subtree has a skinned or morphed primitive.`（`MR_ERR_UNAVAILABLE`）
  - `mr_entity_reparent: new_parent is inside the moved subtree.`
  - `the node table is full (65536 entries).` / `the primitive table is full (65536 entries).`（`MR_ERR_UNAVAILABLE`）
- 头文件注释写明：删除是墓碑、索引代内稳定、复制仅静态且为 LOD0、编辑不跨装载存活、`MrEntityId` 不因结构编辑失效。

`CMakeLists.txt` 的 `MR_CAPI_SYMBOLS` 末尾追加四个名字，102 → 106；`api-manifest.txt` 由配置期派生，不手改。

## 测试与验证

1. `tests/test_capi.c`：`_Static_assert(MR_ENTITY_INDEX_NONE == UINT32_MAX, ...)`；新增 `testEntityStructureGuards()`（四个 `renderer is null`、两个 `out_entity is null`），注册进 `main`。
2. `tools/abi_ctypes.py`：`_PLAIN_FUNCTIONS` 追加四个签名；新增 `--arm structure` 与 `run_structure_arm`：
   - `minimal_cube.glb`：count 1 → add 2 → duplicate 3；reparent 后 `mr_scene_node_info.parent` 指向新分组；remove 后 `in_scene=0`、count 仍 3、`mr_scene_stats.visible_primitives` 回到基线；
   - 像素：`duplicate != baseline`、`removed == baseline`；
   - `morph_showcase.glb` / `skinning_showcase.glb` 上 duplicate 报 `MR_ERR_UNAVAILABLE` 且零写入。
3. `sample/api/host.c`：新增 `--structure` 臂，四张 640×360 BMP 与上述判据；断言 `mr_world_generation` 不变、账本 `0 live`；usage 行同步。
4. 构建：临时改名 `E:\sdk\vcpkg\installed\x64-windows-static\include\ktx.h`，跑 `out/m10-04-build-release.bat`，恢复；要求零警告。
5. CTest `6/6`。
6. 新门禁 `out/m17-01-verify.sh`（八段，照 M11/M12 风格）：静态 106 / 头字节 / ctypes 顺序；两配置干净构建；CTest；census `106/106/106`；着色器 `114 = 57 + 57` 与 12 条历史像素臂；两后端 `--structure` 像素判据；两后端 ctypes `--arm structure`；三检查器 + SDK 重打核对。末行 `M17-01 verify: PASS`，日志与 `.exit` 落 `out/m17-01-verify/`。
7. 冻结面：`include/mr/mr.h` 字节数重钉；`out/m15-00-verify.sh` 的 102 → 106、`mr.h` 字节断言与注释；`tools/check_sdk.py:181-185` 的 `exported=102` 改为 106（或从 manifest 派生）；`docs/release-notes.md` SDK 表的导出数、字节与 sha256；SDK 重打为新的 237 文件包。

## 文档

- `docs/implementation-checklist.md` 末尾新增「M17-01 运行期场景结构编辑 v1」：四条拍板、编辑器操作表、实施快照、读数与没证明项。
- `docs/architecture.md`：§5.69 新增机制说明（append-only / 墓碑 / `nodeOrder` / fence 边界 / 静态复制限制），§12 新增第 107 条。
- `docs/release-notes.md`：M17-01 条目与 SDK 表重钉。
- `docs/editor-runtime-reassessment-2026-11-12.md` 的 P1 行加落地注（可选，保持复评与现状一致）。

## 风险与已知限制

- 实例缓冲扩容必须在 `waitForAllFences` 之后；否则在飞帧会读到被重建的句柄。
- 复制 LOD 链只保留 level 0，副本一律 `lod=-1`；复制后的 LOD 行为与源不一致，必须写进头文件。
- 图元索引数组（`pickGeometry_` / `primitiveLoadMaterial_` / `primitivePaletteOffsets_` / `morphBlockRanges_`）必须与图元表等长，否则拾取 / 材质还原越界或错位。
- 重挂只保局部 TRS，世界位姿会变；这是拍板语义，不是缺陷。
- 删除节点不删灯：运行时灯被跳过但不移出表，宿主需自行 `mr_light_remove`；导入灯不可删。
- 多源 `mr_world_load_add/remove` 会触发重新装载，结构编辑不跨装载存活；`worldGeneration` 不因结构编辑递增，宿主以调用返回与计数变化判断。
- 历史门禁仍钉 102 / `mr.h` 旧字节；本批只重钉现役 M15-00 与新门禁，其余按既有欠账登记。

## 关键文件

- `src/asset/gltf.h`
- `src/render/renderer.h` / `src/render/renderer.cpp`
- `src/api/capi.cpp`
- `include/mr/mr.h`
- `CMakeLists.txt`
- `tests/test_capi.c`
- `tools/abi_ctypes.py`
- `sample/api/host.c`
- `docs/implementation-checklist.md` / `docs/architecture.md` / `docs/release-notes.md`
- `out/m15-00-verify.sh`、`out/m17-01-verify.sh`（out/ 不入库）
