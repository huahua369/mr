# M16-06 D3D12 设备创建修复：变更摘要

- 日期：2026-11-12
- 提交：`1125da3`（M16-06 D3D12 设备创建修复：d3d12 是 SDL 后端名 direct3d12 的别名，归一化后 CLI 与 C ABI 同修）
- 作者指令：「请修复 D3D12 设备创建失败的问题」

## 一句话结论

D3D12 设备本身没有坏。之前的复跑把驱动名写成了 `d3d12`，而 SDL_GPU 的后端名是 `direct3d12`；SDL 在创建设备之前就按名字逐字比较并拒绝。修复是在 `gpu::Device::create` 里把 `d3d12` 归一化为 `direct3d12`，CLI 与 C ABI 同时生效。

## 根因

1. `SDL_GPUSelectBackend` 读取请求的驱动名，与后端表里的名字逐字比较（`SDL_gpu.c`）。
2. D3D12 后端注册名是 `direct3d12`（`SDL_gpu_d3d12.c` 的 `D3D12Driver = { "direct3d12", ... }`）。
3. 请求 `d3d12` 不匹配任何后端，SDL 直接返回 `SDL_HINT_GPU_DRIVER d3d12 unsupported!`，`D3D12_PrepareDriver` 根本没有执行。
4. 因此现象看起来像「设备创建失败」，实际是驱动名不合法；同一二进制用 `--driver direct3d12` 一直正常。

M16-04 / M16-05 里「D3D12 被环境挡住」的结论是由这个错误参数得出的，已在实施清单与架构文档中更正。

## 代码变更

| 文件 | 变更 |
| --- | --- |
| `src/gpu/device.cpp` | 新增匿名命名空间辅助函数 `normalizedDriverName`：`d3d12`（大小写不敏感）→ `direct3d12`；`Device::create` 在请求驱动时先归一化，并在发生映射时打印 `Driver alias 'd3d12' mapped to 'direct3d12'`；失败日志改为打印归一化后的名字；补 `<SDL3/SDL_stdinc.h>`（`SDL_strcasecmp`）。 |
| `docs/implementation-checklist.md` | 新增「M16-06 D3D12 设备创建失败的根因与驱动名别名」一节；M16-04 / M16-05 的旧环境结论加更正。 |
| `docs/architecture.md` | §5.68 新增 M16-06 注；§12 新增第 106 条；M16-04 / M16-05 注加更正。 |
| `docs/release-notes.md` | SDK 表更新为重打后的字节数与 sha256。 |

导出符号、公开头布局、CLI 参数、着色器产物均未变化。

## 行为对照

| 输入 | 修复前 | 修复后 |
| --- | --- | --- |
| `--driver direct3d12` | 正常 | 正常（回归不变） |
| `--driver d3d12` | `SDL_HINT_GPU_DRIVER d3d12 unsupported!`，退出码 1 | 正常创建，日志多一行别名映射 |
| `MrDesc.driver = "d3d12"`（C ABI） | 同上，`mr_create` 失败 | 正常创建 |
| `--driver vulkan` / 未知名字 | 不变 | 不变 |

## 验证

| 臂 | 证据 |
| --- | --- |
| CLI：`--driver d3d12 --taa --msaa 1 --capture-at 16` 两跑 | 均成功，md5 同为 `7B7F16204E0AFFF6FC8F3672B916DFBC`（与 M16-03 的 D3D12 基线一致），日志含 `Driver alias 'd3d12' mapped to 'direct3d12'` 与 `GPU driver: direct3d12`，账本 `0 live`（`out/m16-06-alias-d3d-1/2.log`） |
| CLI：`--driver direct3d12` 回归两跑 | 同上 md5，账本 `0 live`（`out/m16-06-d3d-1/2.log`） |
| C ABI：ctypes 探针用 `d3d12` | msaa 1 开/关/再开、msaa 4 拒绝、v0 span 毒尾三臂全 PASS，三个生命周期账本 `0 live`（`out/m16-06-probe-d3d.log`） |
| Vulkan 回归 | 探针 PASS，账本 `0 live`（`out/m16-06-probe-vk.log`） |
| 单元测试 | CTest `6/6` |
| 门禁 | `out/m15-00-verify.sh` 末行 `M15-00 verify: PASS`，smoke 三臂 exit 0（`out/m16-06-m15-verify.log`） |

## 冻结面与制品

| 项 | 值 |
| --- | --- |
| `include/mr/mr.h` | 95,901 B（未变） |
| 导出符号 | 102（未变） |
| C ABI SDK | 237 文件 / 26,702,316 B / sha256 `443538f7…` |
| 运行包 | 134 文件 / `345552fd…`（未重打，未变） |
| 着色器产物 | 114 = 57 DXIL + 57 SPIR-V（未变） |

## 影响与兼容性

- CLI 与 C ABI 共用 `gpu::Device::create`，因此 `--driver d3d12` 与 `MrDesc.driver = "d3d12"` 同时修好。
- 只增加别名识别，不改任何已有合法名字的行为；`direct3d12` 仍是文档推荐写法。
- `MrDesc` / 结构体跨度 / 导出符号均未变化，无 ABI 影响。
- 真正未知的驱动名仍会以原有的通用错误文案失败（SDL 不提供可用后端枚举）。

## 未覆盖

- 没有为别名本身新增独立门禁臂；证据来自上述 CLI 两跑、ctypes 探针与 M15-00。
- M16-04 的 Vulkan TAA 捕获不可复现根因、M16-05 的窗口收敛画质与 resize/换场景组合仍保持原有未证明状态，与本次修复无关。
