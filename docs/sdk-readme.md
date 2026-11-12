# libmr C ABI SDK（0.1.0，Windows x64）

这是 libmr 0.1.0 的 C 接口分发包，含**动态与静态两种形态**：动态形态是 `bin/mr.dll` + 导入库，并带同一份 `bin/SDL3.dll`；静态形态是 `lib/static/` 下的一组静态库与 SDL3 头，供宿主把库直接链进自己的镜像。两种形态都能用 `MrDesc.interop` 交接宿主自建的 SDL 句柄，因为库里没有第二份 SDL。它不含 `mr.exe` 与样例资产。

## 目录

```text
bin/mr.dll                 C ABI 动态库（静态 CRT，102 个导出，动态导入 SDL3）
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
api-manifest.txt           102 个导出名的冻结清单
shaders/                   110 份着色器产物（55 DXIL + 55 SPIR-V）
LICENSES/                  30 份逐字许可文本
third-party-licenses.md    第三方许可与声明
README.md                  本文件
```

## 动态形态

1. 把 `include/mr` 加进 include 路径，链接 `lib/mr.lib`。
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

## 版本与许可

`MR_ABI_VERSION` 为 0，语义是只加函数、只加结构体尾部字段；`api-manifest.txt` 是导出面的冻结记录。`LICENSES/` 与 `third-party-licenses.md` 是本包所用第三方组件的逐字许可与声明。
