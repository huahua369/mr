# mr 场景编辑器 — Windows x64 本地候选（Vulkan / Jolt）

**仅供本地验收，未签名，未经发布授权。** 这是独立的便携候选，不需要安装 libmr SDK，也不替换原运行包。包内不含 SDK、`mr.exe`、`mr_pack.exe` 或测试工具。

将 ZIP 解压至普通可访问目录，从 `bin/mr_editor.exe` 启动；不要把 EXE 单独移走。包内 `bin/shaders/` 提供 SPIR-V，`bin/assets/models/` 含默认场景 `pbr_showcase.glb` 以及动画、最小立方体示例。`etc/fonts/` 取自构建使用的 Fontconfig 安装，引用目标机字体，不附带系统字体。编辑器使用用户配置目录保存布局。

该编辑器配置要求能满足后端功能和扩展要求的 Vulkan 1.2 驱动，启用 Jolt 刚体 Play。编辑器不提供 SDK 的 D3D12 路径。链接的 KTX 依赖包含 AVX2 版 ASTC 库；先用支持 AVX2 的机器验收，非 AVX2 机器和最低 Windows/GPU 范围尚未验证。若包内字体配置找不到，先确认完整解压、未设置 `FONTCONFIG_FILE` / `FONTCONFIG_PATH`；跨代码页验收前可在本地候选测试时使用 ASCII 解包路径。

场景加载后可用 **File → Export Package...** 保存 `.mrpkg`。配套的独立 SDK 可挂载并加载其 glTF 场景。普通保存的 `.mrscene` 是编辑器文档，不是 `.mrpkg`。

## 随包声明

- `third-party-licenses.md` 是共享依赖、样例来历和历史发行范围的记录；其中“编辑器不随运行包交付”指旧运行包，不适用于这份独立候选。
- `LICENSES/` 保留共享的依赖声明，并额外携带本编辑器链接的 vgui、OVG、OVG 中的 tess2 和 Jolt Physics 通知。Fontconfig 配置随其 `fontconfig.txt` 声明交付。
- mr 自有代码及随发行资产的正式分发条款待作者确认；第三方声明不替代该决定。
