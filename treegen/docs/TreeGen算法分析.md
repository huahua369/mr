# TreeGen.html 算法分析与 C++ 移植对照

分析对象：`docs/TreeGen/TreeGen.html`（50,162,994 字节，13,134 行，v2.24.0 单文件打包的 TreeGen Studio / ProcThreeTree）。

## 1. 文件结构与定位

| 内容 | 位置 | 说明 |
| --- | --- | --- |
| 入口与 importmap | 9674–9706 行 | 加载 `player.js`、`runtime.js`、`wind.js`、`zones.js`、`lighting.js`、`grass.js`、`mips.js` |
| 内嵌资源 | 6319 行等 | ~26 MB 的 `data:...;base64` 贴图/图标与多语言字典（5042 行 7.8 MB 为 i18n） |
| 物种/森林配方 | 第 19 行 `function St(`（字符偏移 37528） | 把 10 维数值数组映射为树木参数 |
| 生长模拟 | 第 4331 行 `Q3` / `$3`；第 4467 行 `t1e` | 逐年资源竞争 + 参数调变 + 习性修正 |
| 主干/枝条管状网格 | 第 4219 行 `Me` | 中心线生成、平滑、Catmull-Rom 重采样、锥度、根颈外扩、树皮起伏、法线/UV/颜色/风权重 |
| 主枝分配 | 第 4467 行 `r1e` 主循环 | 黄金角 2.39996 rad、树冠包络、层级分叉、枝径按幂律收缩 |
| 叶片卡片 | 第 19 行 `ei` / `gi` / `si`；第 4467 行 `Nr` / `ui` | 参数化叶形（裂片/锯齿/下垂）、枝梢喷叶、针叶喷簇 |
| 风动画 | 第 5374 行 `windShader` | `_WIND` RGBA8=(高度权重, 相位, 柔韧度, 跨度)，顶点着色器阵风+叶片颤动 |
| LOD | 第 5014 行 `fF` / `pF` | 几何密度系数链 + 带 8% 滞回的距离阈值 + 远景 impostor |
| 碰撞胶囊 | 第 5046 行 `Dz` | 从主干与粗枝生成胶囊碰撞体 |

> 注：原文件高度压缩，多处函数集中在少数超长行（如第 19、4467、5014 行），因此同时给出行号与字符偏移便于定位。

`St` 的 10 维物种向量顺序：
`[height, radius, start, spread, lift, branches, forks, bend, twist, droop]`，
另配 `shape/leafSize/density/leaf/tips` 与 `barkType/bark/ridges/barkScale/lichen`；
树冠轮廓 `H(stem, widths[5], arch, forkLift, spire, tiers)`。

## 2. 核心数学与公式

### 2.1 确定性随机与噪声
- `mulberry32`（JS `fr`）：`s += 0x6D2B79F5; t = imul(s^(s>>>15), s|1); t ^= t + imul(t^(t>>>7), t|61); u = ((t^(t>>>14))>>>0)/2^32`。
- 两条独立流：`_` = `Rng(seed)`、`v` = `Rng(seed+893)`；`y()=2*_-1`、`b()=2*v-1`、`radial(a)=(cos a, 0, sin a)`。
- 2D 值噪声 `g6`：`hash(x,y,z)=fract(sin(x*127.1+y*311.7+z*74.7)*43758.5453)`，双线性 + smoothstep 插值。

### 2.2 生长模拟（`Q3` → `$3`）
按年迭代 4 季（雨量/需求/活跃度表 `ale`）：水分 `C = water*capture*(0.76+0.48*rand)`，土壤蓄水 `w`，光照 `c^shade`，肥力 `sqrt(fertility*nutrients/100)`；
`height = H*(0.035 + 1.065*(1-exp(-2.7*growthYears)))`；
`radius` 随成熟度和累积生长量增长，输出 `mature/old/stress/vigour/drought/wind/leanX/leanZ`。
`$3` 把生长结果调变到配方：冠幅、枝条起始高度、上扬、扭曲、弯曲、根颈、密度、叶色（向枯黄/暗绿混合）、树皮地衣等。
`t1e` 处理习性：`sapling` 缩放、 `old` 增粗增扭曲、`windswept` 增加倾斜并压低上扬。

### 2.3 管状枝干生成（`Me`）
输入 `(start, dir, radius, segments, sides, mode, arch, collar)`，`mode`: 0=主干, 1=主枝, 2=分叉, 3=末梢。
1. **中心线**：`p_n = start + dir*(n/segments)`，叠加
   - 垂向拱形/下垂：`p.y += len * arch * sin(pi*t)`（或 `t*t`）
   - 扭转：`+ lateral * len * twist*0.075 * (sin(5t+phase)-sin(phase)) * 0.65`
   - 主干弯曲：`+ radial(phase+6t) * len * bend * 0.098 * t`
   - 高频扰动：`vec3(r(),0.6r(),r()) * len * twist*0.32 * (mode?1:bend)`
   - 低频噪声（可选 `trunkNoise`）。
2. **平滑与重采样**：对 mode<3 做拉普拉斯平滑 `0.48*p_i + 0.26*p_{i-1} + 0.26*p_{i+1}`；主干用 centripetal Catmull-Rom 加密到 `curveRes*segments` 段。
3. **半径锥度**：`tip = clamp(tipRadius, 0.01..0.5)`，`r(n) = baseRadius * (1+0.28*exp(-15n)) * (tip + (1-tip)*(1-n)^0.76)`；主干叠加根颈外扩 `flare * exp(-20n)`，部分物种有板根/膨大。
4. **横截面起伏**（沿环角 `s=2πj/sides`）：
   `N = 1 + 0.029*sin(13s+5n+phase) + 0.019*sin(9s-6n+phase) + ridges*noise(s,n)*0.16 + flare*cos(9s+2n)*exp(-20n)`。
5. **顶点属性**：位置 `p + radial*N*r`，法线沿径向扰动，UV `(j/sides*loops, arcLen/tileHeight + phase)`，顶点色为树皮基色 × 风化/苔藓/幼枝混合；`_WIND = (clamp(y/height,0,1), phase, flexibility, height)`。

### 2.4 主枝与分叉布局
- 主干方向 `E = (H*lean, H*stemFraction, H*leanZ)`，`stemFraction ≈ 0.97`（阔叶）或 `1.0`（针叶尖塔）。
- 表面根：`jn=9`，方位 `2πe/jn`，自 `t=0.015..0.041` 处向外下方伸展。
- 主枝循环 `e=0..branches-1`：
  - `i=(e+0.5+0.32*y())/branches`（沿树干高度归一化）
  - 方位角 `a = e*2.39996 + phase + 0.44*y()`（黄金角叶序）
  - 层化 `tiers`：把 `i` 量化到 `tiers` 层再抖动
  - 附着点 `F = pointOnTrunk(start + (0.986-start)*f)`
  - 冠幅包络 `I = (1-i)^0.47 * (0.84+0.27*sin(π i))`（尖塔针叶为 `(1-i)^0.82`）
  - 水平伸展 `L = H*spread*I*(0.87 + (0.11+0.28*irregularity)*y())`
  - 垂直抬升 `R = (H-F.y)*(lift*(0.71+0.27*i) + 0.15*i + 0.115*y())`
  - 枝径 `r_b = radius*sqrt(z)*(0.48-0.405*i)`，枝拱 `arch = crown.arch*(1-0.55*i)+0.027*y()`
  - `primary = Me(F, radial(a)*L*0.77 + up*R*0.83, r_b, 12, 16, mode=1, arch)`
- 每根主枝 `forks` 个分叉：
  - 附着比例 `S = forkStart + (1-forkStart)*l`，`l=(n+0.6+0.31y())/forks`，`forkStart ≈ 0.36`
  - 左右交替方位 `D = a + (n%2?-1:1)*(0.52 + (1-l)*0.9 + 0.37*y())`
  - 分叉长度 `k ≈ clamp(H*spread*0.009+0.047*(1-i), B*(0.21+0.17*(1-l)))`，`B = hypot(L,R)`
  - 分叉半径 `P = min(r_b*(0.46-0.26*l), radiusAt(primary,S))`，`Me(C, radial(D)*k*0.87 + up*k*(0.47+lift*0.55+0.52y()), P, 6, 7, mode=2)`

### 2.5 叶片卡片（`ei` / `Nr`）
- 叶形由 `shape`（oval/oak/maple/needle/scale/lance/round…）决定宽度系数 `gr[shape]`（oval 0.33、maple 0.54、needle 0.42、oak 0.345…）。
- 参数曲面：`u∈[0,1]` 叶基到叶尖，`p∈[-1.52,1.52]` 横向；半宽 `w(u,p) = (0.024 + 0.18*sin²(p))*sin(π*(fingers*u + phase))`，叶脉起伏 `+0.18*sin(p)^2`，叶尖下垂 `y -= len*(u²*(0.16+droop*0.28) + split*...)`；沿主脉折叠形成立体感。
- 分叉上按 `gn ≈ density*(10..14)` 簇生叶喷：附着比例 `s=(a+0.88+0.115y())/gn`，左右交替方向 `D ± (1.2+0.95y())`，长度 `A = (0.029*H*spread + 0.28*k)*(1+0.42y())*(0.18+0.69*(1-i))`。
- 针叶/鳞叶走专用喷簇（金角 2.39996 排布、较窄叶片）。

### 2.6 风（`windShader`）
顶点属性 `_WIND = (weight, phase, flexibility, span)`：
```
gust   = sin(1.72*t + offset + dot(xz, vec2(0.35,0.22)))
weight = clamp(y / height, 0, 1)
sway   = force * weight² * min(1, height*0.55)
xz    += breeze * sway * (0.084 + 0.112*gust + 0.047*sin(2.45*t + y + offset))
// 叶片颤动
phase  = 2π*_WIND.y + offset;  rate = 8 + 7*_WIND.z
tip    = _WIND.x² * _WIND.w * force * flutter * (0.055 + 0.13*_WIND.z)
pos   += tip * (0.78+0.27*gust) * (normal*(sin(t*rate+phase)+0.34*sin(1.71*t*rate+2.71*phase))
        + vec3(breeze.x, 0.35, breeze.y)*0.48*cos(t*rate+phase))
```

### 2.7 LOD 与碰撞
`fF` 生成多级几何密度系数 `factor` 与距离阈值（基准随三角形数 `(tri/1e5)^0.22` 缩放），`pF` 以 8% 滞回切换级别，最远级为 impostor 交叉面片；`Dz` 从主干与粗枝生成胶囊碰撞体。

## 3. C++ 移植范围与取舍

本目录 `treegen/` 实现与上述公式一一对应的通用阔叶/针叶/灌木程序化生成核心：
- 完整保留：mulberry32 双随机流、值噪声、逐年生长模拟与习性调变、中心线/锥度/根颈/树皮起伏管状网格、黄金角分枝与树冠包络、分叉幂律、参数化叶卡片、风权重属性、3 级几何 LOD + impostor、胶囊碰撞、GLB/OBJ/JSON 导出。
- 收敛简化：TreeGen.html 为 2000+ 物种包含大量逐物种特例（棕榈、红树、板根、食虫植物、季节物候、着色器图、场景编辑器）。C++ 核心以**参数化通用模型 + 9 个代表性物种预设**覆盖主干算法，所有特例通过 `Recipe` 参数与 `CrownProfile` 表达。

核心文件：`include/treegen/TreeGen.h`、`src/TreeGen.cpp`、`src/TreeExport.cpp`；
编辑器与游戏预览：`src/main.cpp`。

## 4. 单文件可执行文件与系统字体

`CMakeLists.txt` 将三个源文件与完整自检逻辑静态链接成单一 `dist/TreeGenStudio.exe`（不内嵌字体资源）：
- 使用 MSVC 静态 CRT（`/MT`），仅依赖 Windows 系统 DLL，不含 MSVCP140 / VCRUNTIME140 / UCRT 运行库依赖；
- 界面字体按名称从系统加载（与 vgui 的字体族列表用法一致）：扫描 `C:\Windows\Fonts` 与用户字体目录中 TTF/TTC 的 `name` 表，按字体名（英文名、中文名或文件名）定位字体文件；
- 默认字体名列表 `Microsoft YaHei,SimHei,SimSun,Consolas`，可用 `--font "微软雅黑,黑体,宋体"` 指定逗号分隔的字体名，按顺序逐字回退；缺字时惰性加载系统兜底字体，仍缺失则绘制缺字占位框；顶栏按钮或 `F2` 切换主字体；
- 直接运行进入编辑器与游戏预览；带 `--selftest` 参数运行完整算法自检（确定性、包围盒、LOD、impostor、GLB/OBJ/JSON、生长模拟、字体名加载与中文码点覆盖）。

## 5. 编辑器界面与交互（对齐原版 Studio）

按原版 TreeGen Studio 的版式重写 `src/main.cpp` 的 CPU 立即模式 UI 覆盖层（布局常量 `kHeaderH=46 / kStatusH=26 / kLeftW=304 / kRightW=336`）：顶部 header（物种信息、字体切换、面板与预览开关）、左侧资产库、中间视口（浮动工具条 + 方位罗盘 + 底部状态条）、右侧 Inspector、底部状态栏。

- **资产库**：9 个物种预设（夏栎、西加云杉、毛桦、欧亚槭、阿勒颇松、日本柳杉、垂柳、欧榛、巨杉），搜索框按中文名/英文名/拉丁学名模糊匹配，阔叶/针叶/灌木三分类筛选，卡片显示缩略图（离线由配方缩略参数绘制）、中文名、拉丁学名与习性标签；`preset()` 直接采用原版 `St(...)` 的 10 维向量与 `H(...)` 冠形数据。
- **Inspector 四页**：
  - 形状：随机种子、树高/基部半径/冠层起点/冠幅/主枝上扬/主枝数量/每枝分叉/主干弯曲/扭转/枝梢下垂/不规则度/倾斜/根颈外扩、习性 chip。
  - 材质：树形/叶形 chip、叶片密度/尺寸/冠层拱度/分叉上扬/枝层数量/主干比例/树皮尺度/沟壑强度/地衣覆盖/色彩变化/枝梢半径/风柔韧度、色板、复选框。
  - 场景：逐年资源竞争开关 + 树龄/光照/水分/肥力/风力/太阳角度，风力强度/风向/时间，游戏预览按钮、自由飞行、显示碰撞体、森林树数量（1~20 棵，黄金角散布 + 随机朝向/缩放）。
  - LOD：地面网格/叶片/风动画/线框/自动 LOD 开关、LOD 0/1/2/Impostor 强制切换、GLB/OBJ 导出、配方保存/加载/重置。
- **视口工具条**：适应视图、网格、线框、风、叶片、碰撞、游戏预览；左键轨道拖拽、滚轮缩放。
- **快捷键**：Tab 进出游戏预览、F1 面板显隐、F2 切换主字体、F 适应视图、R 随机种子、0~3 强制 LOD、WASD 移动、Shift 冲刺、空格跳跃、F 自由飞行、ESC 取消输入。
- **游戏预览**：第一人称相机（`playerPos/playerYaw/playerPitch/playerVy`）、重力与跳跃、按 `Dz` 胶囊碰撞体做推开约束、自由飞行、左上操作提示、相对鼠标模式。
- **渲染管线**：树木着色器（顶点风动画 + 半球光 + 雾 + 顶点色）、地面/网格着色器、impostor billboard 着色器、UI 覆盖层着色器；OpenGL 3.3 Core 函数经 `TG_GL_FUNCS` + `SDL_GL_GetProcAddress` 动态加载。

## 6. 稳定性与渲染修复记录

本轮按原版截图对齐功能时定位并修复的问题，均已通过 `--selftest` 与自动化点击回归验证：

- **按钮点击崩溃**：命中回调原以 `[&]` 捕获 `drawUi` 局部变量，函数返回即悬空；改为只捕获 `app`（`cyclePreset(AppState&, int)` 封装），`slider` 的 `apply` 改捕获 `app` 引用；`UiDraw::button` 统一包裹 `kButtonDebounceMs=150` 冷却（`AppState::lastButtonMs`），显示型按钮传 `nullptr` 不占冷却。
- **全树顶点 NaN（视口无树）**：`tube()` 中主干垂直时 `glm::normalize(cross(dir, up))` 产生零向量，而 `glm::length(sideRef) < 1e-4f` 对 NaN 判定为 false 不会回退。新增 `safeNormalize(v, fallback)`（长度平方 `> 1e-12` 才归一化）替换 `tube()` 的 `sideRef/prevU/U/V`、法线，以及 `leafCard()`、`leafSpray()`、冠顶叶的全部归一化点；`--selftest` 增加 `allFinite` 校验（pos/normal/color/uv 全部 `std::isfinite`）。
- **风动画把粗枝拉成巨大灰色面片**：原版 `sway = force*weight²*min(1, height*0.55)` 与 `tip = weight²*span*force*...` 中的 `span` 是归一化跨度，C++ 里 `_WIND.w` 直接填了树高（米）。改为米制标定：`sway = uWindStrength*weight²*uHeight*0.035`、`tip = weight²*min(span,1.2)*uWindStrength*(0.055+0.13*flex)`。
- **Impostor 烘焙/显示异常**：`bakeImpostor()` 由顶点散点 splat 改为三角形光栅化（木 opacity 1.0、叶 0.82，含法线光照），用 LOD0 模型烘焙 256×256；billboard 顶点着色器新增 `uHalfW`（`max(height*spread*1.15, radius*4)`）并翻转 V；修正 `initStaticGeometry()` 的 quad 顶点数组——原来每顶点只写 4 float 而 stride 按 5 float（pos3+uv2），补齐为 30 float。
- **线框模式无效**：`GL_FILL` 在 foliage 绘制前就恢复，导致只有木材进入线框；调整多边形模式作用域使其同时覆盖 wood 与 foliage。
- **游戏模式提示缺失**：UI 覆盖层原仅在 `app.showUi` 时绘制，而进入游戏模式会置 `showUi=false`；改为 `if (app.showUi || app.gameMode)`，隐藏面板时补 `"面板已隐藏 · 按 F1 恢复面板 / Tab 游戏预览"` 提示。
- **自检包围盒误报**：根系略低于地面使 `bounds.min.y > -radius` 过紧，放宽为 `max.y ∈ (height*0.5, height*1.35)`、`min.y > -height*0.15`、`max.x > radius`，并要求全部顶点有限；失败时打印 min/max/r/h/finite 调试行。
- 另清理全部 `/W4` 警告（未用函数 `cyclePreset` 的旧副本、未用变量、`px`/`last` 变量遮蔽），移除排查期临时调试输出与 `glGetError` 等额外 GL 函数项。

`ctest -R treegen_selftest` 通过；`dist/` 仅保留 `TreeGenStudio.exe`（3.47 MB），`docs/` 下为本文档。
