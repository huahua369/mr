# libmr C ABI SDK（0.1.0，Windows x64）

这是 libmr 0.1.0 的 C 接口分发包，**只含动态形态**：`bin/mr.dll` + 导入库 + 公开头 + 符号清单 + 运行时着色器 + 许可文本。它不含 `mr.exe`、样例资产，也不含自研静态形态 `mr_static.lib` 及其依赖。

## 目录

```text
bin/mr.dll                 C ABI 动态库（静态 CRT，102 个导出）
lib/mr.lib                 MSVC 导入库
include/mr/mr.h            唯一的主公开头，纯 C11、纯 ASCII、零 SDL 类型
include/mr/mr_interop.h    可选的 SDL 句柄交接头（只在本包之外有意义，见下）
include/mr/mr_version.h    配置期生成的版本与 ABI 宏
api-manifest.txt           102 个导出名的冻结清单
shaders/                   110 份着色器产物（55 DXIL + 55 SPIR-V）
LICENSES/                  30 份逐字许可文本
third-party-licenses.md    第三方许可与声明
README.md                  本文件
```

## 使用

1. 把 `include/mr` 加进编译器的 include 路径，链接 `lib/mr.lib`。
2. 运行期把 `bin/mr.dll` 放在宿主可加载的位置（同目录或 PATH）。
3. 着色器默认从**宿主可执行文件目录下的 `shaders/`** 读取；如果不方便拷贝，就在 `MrDesc.shader_dir` 指向本包的 `shaders/`。FFI 宿主（Python / C# 等）必须显式给这一项，因为可执行文件目录属于宿主。
4. 资产路径由宿主决定：`MrDesc.asset_root` 或 `MrDesc.model_path`；本包不附带样例模型。
5. `api-manifest.txt` 是导出面的冻结记录；`MR_ABI_VERSION` 为 0，语义是只加函数、只加结构体尾部字段。

最小调用顺序：`mr_create` → 每帧 `mr_begin_frame` → 退出 `mr_destroy`；错误文本用 `mr_get_last_error` 取。

## 重要限制

- **动态形态不能接管宿主自建的 SDL 句柄**。`mr.dll` 静态链接了自己的 SDL 副本，宿主另链一份 SDL 创建的 `SDL_Window*` / `SDL_GPUDevice*` 不属于库内那份运行时；`mr/mr_interop.h` 描述的 `MrDesc.interop` 交接只适用于“库与宿主共用同一份 SDL”的静态形态。本 SDK 不包含静态形态。
- 渲染功能面（相机、材质、灯、视口、精灵、固定步 tick 等）都在 `mr.h` 里；物理不是 C API，物理世界由宿主自建并经 `mr_system_register` + `mr_entity_set_transform` 接回。
- 本包不含 GPU 调试层、资产编码器或着色器编译器；只有运行期字节码。

## 许可

`LICENSES/` 与 `third-party-licenses.md` 是本包所用第三方组件的逐字许可与声明。
