# libmr C ABI SDK（0.1.0，Windows x64）

这是 libmr 0.1.0 的 C 接口分发包，含**动态与静态两种形态**：动态形态是 `bin/mr.dll` + 导入库，并带同一份 `bin/SDL3.dll`；静态形态是 `lib/static/` 下的一组静态库与 SDL3 头，供宿主把库直接链进自己的镜像。两种形态都能用 `MrDesc.interop` 交接宿主自建的 SDL 句柄，因为库里没有第二份 SDL。它不含 `mr.exe` 与样例资产。

## 目录

```text
bin/mr.dll                 C ABI 动态库（静态 CRT，115 个导出，动态导入 SDL3）
bin/SDL3.dll               动态形态共享的 SDL3 运行时
lib/mr.lib                 MSVC 导入库（动态形态，链接 mr.dll）
lib/SDL3.lib               MSVC 导入库（动态形态，链接 SDL3.dll）
lib/static/mr_static.lib   门面静态库（capi.cpp）
lib/static/mr_core.lib     渲染器静态库
lib/static/SDL3-static.lib 静态 SDL3，与 mr_static 共用同一份运行时
lib/static/glm.lib         其余静态依赖：glm / ktx / zstd / astcenc / draco
lib/static/ktx.lib
lib/static/zstd.lib
lib/static/astcenc-avx2-static.lib
lib/static/draco.lib
include/mr/mr.h            唯一的主公开头，纯 C11、纯 ASCII、零 SDL 类型
include/mr/mr_interop.h    SDL 句柄交接头（两种形态都可用）
include/mr/mr_version.h    配置期生成的版本与 ABI 宏
include/SDL3/              静态形态所需的 SDL3 头（75 份）
api-manifest.txt           115 个导出名的冻结清单
shaders/                   114 份着色器产物（57 DXIL + 57 SPIR-V）
LICENSES/                  47 份逐字许可文本
third-party-licenses.md    第三方许可与声明
README.md                  本文件
```

## 动态形态

1. 把 `include/` 加进 include 路径（使用 `#include <mr/mr.h>`），链接 `lib/mr.lib`。
2. 运行期把 `bin/mr.dll` 与 `bin/SDL3.dll` 放在宿主可加载的位置（同目录或 PATH）；两者必须成对出现，`mr.dll` 按名字加载 `SDL3.dll`。
3. 着色器默认从**宿主可执行文件目录下的 `shaders/`** 读取；不方便拷贝时用 `MrDesc.shader_dir` 指向本包的 `shaders/`。FFI 宿主必须显式给这一项。
4. 资产路径由宿主决定：`MrDesc.asset_root` 或 `MrDesc.model_path`。

需要 `MrDesc.interop` 句柄交接时，宿主自己链接 `lib/SDL3.lib`（与 `mr.dll` 加载的是同一个 `bin/SDL3.dll`），用该 SDL 创建 `SDL_Window*` / `SDL_GPUDevice*` 后交给 `MrInteropDesc`。宿主与库共处一个进程时只有一份 SDL 运行时，句柄因此有效；所有权仍归宿主，库只认领窗口用于呈现、绝不销毁宿主对象。`bin/SDL3.dll` 由 vcpkg 的 `x64-windows` 三元构建，目标机需要常规 VC++ 运行库（UCRT / `vcruntime140.dll`）。

## 静态形态

1. 编译器用 `/MT`（静态 CRT，与包内静态库一致），include `include/`（这样 `#include <mr/mr.h>` 与 `#include <SDL3/SDL.h>` 都能解析）。
2. 链接顺序：`mr_static.lib`、`mr_core.lib`、`SDL3-static.lib`、`glm.lib`、`ktx.lib`、`zstd.lib`、`astcenc-avx2-static.lib`、`draco.lib`，再补系统库：`kernel32 user32 gdi32 winmm imm32 ole32 oleaut32 version uuid advapi32 setupapi shell32 dinput8`。
3. 静态形态与库共用同一份 SDL3：`MrDesc.interop` 可以接收宿主创建的 `SDL_Window*` 与 `SDL_GPUDevice*`（`MrInteropDesc`），所有权仍归宿主，库只认领窗口用于呈现、绝不销毁宿主对象。
4. 事件与尺寸也由宿主负责：`mr_push_event`、`mr_notify_resize/focus/minimize`；若宿主自己呈现，在第一次成功的 `mr_begin_frame` 之前调用 `mr_set_present_mode(MR_PRESENT_HOST)`。

静态形态的示例是仓库里的 `sample/interop/host.c`；SDK 门禁会用本包的头与静态库原样编译并运行它。

## 加载编辑器导出的 `.mrpkg`

动态库和静态库使用同一组接口。宿主先用 `MrDesc.model_path` 装载启动场景并调用 `mr_begin_frame`，直到 `mr_is_scene_ready` 为真。之后：

1. `mr_pack_mount` 校验包头、目录区间和 UTF-8 条目名，返回本会话的包 ID，不改动当前世界。负载哈希仍在首次加入场景时校验。
2. 用 `mr_pack_entry_count` 和 `mr_pack_entry_info` 枚举条目。用 `MR_PACK_ENTRY_INFO_INIT` 初始化输出结构；编辑器导出的根场景标为 `type == 3`，把该条目的 `name` 传给 `mr_pack_source_add`。
3. `mr_pack_source_add` 首次调用会在调用线程校验所有负载并解包，然后把场景加入现有异步装载队列。包内条目选用自身 glTF 的默认场景（未声明则用场景 0），不继承 `MrDesc.scene_index`；世界里的其他源保留各自的选择。继续推进帧，直到 `mr_is_pending_load` 为零，再用 `mr_world_source_info` 确认返回的源 ID 已安装。等待结束本身不表示成功；如果替换或失败后旧世界仍可绘制，`mr_load_failed` 会保持为零。
4. `mr_pack_unmount` 立即使包 ID 失效，但不会移除已加入的场景。用 `mr_world_load_remove` 移除该源；临时文件保留到 `mr_destroy`，以便后续世界合并还能读取它们。

包接口失败时不改写输出参数；C++ 分配异常返回 `MR_ERR_OUT_OF_MEMORY`，其他 C++ 异常返回 `MR_ERR_INTERNAL`，可用 `mr_get_last_error` 读取原因。首次解包如果未能排队，不会发布源 ID 或把目录交给挂载，会逐项清理已写文件；系统拒绝删除时留到销毁再试。

包不是可直接传给 `MrDesc.model_path` 的模型，也不提供通用条目字节读取。FNV-1a 用于发现内容损坏，不验证发布者身份。`sample/interop/host.c --pack PATH --model BOOTSTRAP --capture PATH` 是可编译的完整宿主示例。

地形资产同样可以编入包：`mr_pack_mount` 后把 `MrTerrainDesc.size` 置为 `MR_TERRAIN_DESC_PACK_SIZE`（168），`pack_id` 填包 id、`pack_entry` 填包内 `MTR1` 数据条目（`.tbin` 原样，type `other`）名，`layer_albedo` / `layer_normal` 填同包图层 PNG 数据条目名，再调 `mr_terrain_create`；首次创建会把整包抽取到临时目录并走既有异步贴图解码，之后 `mr_pack_unmount` 不影响已建地形与在飞解码。`size` 仍为 152 的旧描述符忽略包字段、按宿主数组 / 路径解析。

## 版本与许可

`MR_ABI_VERSION` 为 0，语义是只加函数、只加结构体尾部字段；`api-manifest.txt` 是导出面的冻结记录。`LICENSES/` 与 `third-party-licenses.md` 是本包所用第三方组件的逐字许可与声明。
