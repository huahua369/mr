# 构建 Windows x64 Vulkan/Jolt 编辑器本地候选

编辑器是单独的便携 ZIP，既不是 SDK，也不替换已冻结的 `mr.exe` 运行包。仅供本地验收。最终待验收的 Windows/硬件范围、签名和 mr 自有代码分发条款不由本脚本决定。

## 构建与组包

从含此组包实现的干净检出开始，初始化 `.gitmodules` 声明的 vgui 及其递归子模块。若以 `4dd4c81` 为基线，先应用包含编辑器组件、字体配置探测修补、组包脚本、固定输入清单及随包 README 的完整补丁；该提交本身不含这些改动。打开 VS x64 Native Tools 命令行。在 Ninja 下，顶层 CMake 把 `/showIncludes` 的输出语言和依赖前缀都钉在英文（编译启动器为每次编译注入 `VSLANG=1033`），命令行里不需要另设 `VSLANG`。需要仓库 [vcpkg 清单](../vcpkg.json)的 baseline、可用的 vcpkg CLI、CMake、Ninja、Python。当前项目配置全部目标时也需要 `x64-windows` 的 SDL3 导入库（见顶层 CMake 的检查）；**编辑器只链接 `x64-windows-static`，不从 SDK 拼接 DLL**。

示例（`cmd`，将 `VCPKG_ROOT` 指到已 bootstrap 的钉定 vcpkg；新建未使用的构建和输出目录）：

```bat
set BUILD=out\build\editor-candidate
"%VCPKG_ROOT%\vcpkg.exe" install --classic sdl3:x64-windows
cmake -S . -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake" ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static -DVCPKG_HOST_TRIPLET=x64-windows ^
  -DVCPKG_MANIFEST_FEATURES=jolt -DMR_PHYSICS_JOLT=ON ^
  "-DPKG_CONFIG_EXECUTABLE=%CD%/%BUILD%/vcpkg_installed/x64-windows-static/tools/pkgconf/pkgconf.exe"
mkdir out\dist\editor-candidate
python tools/package_editor.py --build-dir "%BUILD%" ^
  --output out\dist\editor-candidate\mr-0.1.0-windows-x64-editor-candidate.zip
```

任何步骤失败即停止。明确指定 manifest 安装的 Windows `pkgconf.exe`，不让 CMake 从 Git Bash/MSYS 的 `PATH` 捡到另一个 `pkg-config`。`editor` 组件仅用在无诊断插桩开关的 Windows x64 单配置 Release 树，要求 Jolt vcpkg manifest feature，并检查静态 SDL3 及 Fontconfig 来自候选 triplet。`tools/package_editor.py` 先要求候选编辑器目标成功构建，才运行该组件，核对生成的 `editor-payload.txt` 中每个目标路径、源文件字节及 x64 PE；字体片段和共享第三方通知用固定清单。ZIP 输出已存在则拒绝覆盖。将同名 ZIP 输出到另一个新目录可比较同一构建的两次组包；这不保证跨次编译字节相同。

复验至少记录：EXE 的 x64 PE 与依赖、Fontconfig/着色器实际查找位置、包内默认场景、Vulkan 启动、Jolt Play/Stop 与 `--selftest-pack`、文件清单和 SHA-256。`--selftest-pack` 应实际产生包和 `PACK ROUND-TRIP OK`，不能只看编辑器退出码。用应用外工具核对资源包；工具和夹具不放进编辑器 ZIP。完整 CTest 如缺未入库的 glTF 夹具，可将同修订的 `tools/generate_test_assets.py` 复制至独立目录的 `tools/` 后运行（本次 Pillow 10.0.0）；生成器按脚本自身位置写文件，换工作目录无效。仅将缺失文件补入测试源码树，不覆盖已跟踪的候选样例，也不要用补过测试夹具的 `assets/` 安装冻结运行包。着色器普查用构建树的 `shaders/` 原始产物目录，不用复制后的 `bin/shaders/`。

Windows Release 的 `mr_editor.exe` 以 GUI 子系统链接（`WIN32_EXECUTABLE`，条件 `$<CONFIG:Release>`）：双击或从资源管理器启动时不再附带黑色控制台窗口。入口点不用改——SDL3 的 `SDL_main.h` 在包含它的 `main.cpp` 里内联提供 `WinMain`（`SDL_RunApp` → `SDL_main`），`/SUBSYSTEM:WINDOWS` 只是选中它。`--help`、`--selftest-*` 与 `mr::logInfo` 文本仍写 stdout/stderr，GUI 子系统下从终端直接启动看不到，需要重定向（如 `mr_editor.exe --selftest-pack > selftest.txt 2>&1`）或改用保留控制台子系统的 Debug 构建查看。

## 最小发行源码构建（默认关闭）

在上面的 Windows x64 Release 配置命令中加入 `-DMR_EDITOR_RELEASE_ONLY=ON`，使用新的构建目录，仍须启用 `MR_PHYSICS_JOLT` 和 vcpkg 的 `jolt` feature。配置会核对实际 x64 编译器目标和发行 triplet 的静态 Jolt。该选项在 CMake 配置期去掉 CLI、SDK、测试、诊断探针与辅助工具目标，以及编辑器不使用的 vgui 图表和子模块样例。它不再需要为 SDK 准备额外的 `sdl3:x64-windows`，仍需要静态 SDL3 和宿主 Slang、DXC 等依赖。Vulkan 编辑器仍走原 Windows 着色器构建和 DXIL 验证。不开此选项的开发构建保留原目标和安装组件。

用 `cmake --build "%BUILD%" --target mr_editor` 构建，再用 `cmake --install "%BUILD%" --config Release --component editor --prefix "%BUILD%-install"` 验证独立目录中的安装载荷。这一模式用于核验最小发行源码，不是 SDK 构建入口，也不把安装树判为可再分发或替换已验 ZIP；不要用它代替目标机验收。

依据：[CMake 3.25 安装组件规则](https://cmake.org/cmake/help/v3.25/command/install.html)、[vcpkg CMake 集成](https://learn.microsoft.com/en-us/vcpkg/users/buildsystems/cmake-integration)、[Python 3.10 `zipfile`](https://docs.python.org/3.10/library/zipfile.html)和[不覆盖重命名](https://docs.python.org/3.10/library/os.html#os.rename)。另核对了固定 baseline 的 SDL3 3.4.14 CMake 导入定义、Fontconfig 2.17.1 port/源码和 [Fontconfig 配置手册](https://fontconfig.pages.freedesktop.org/fontconfig/fontconfig-user.html)。检查日期：2026-11-29。
