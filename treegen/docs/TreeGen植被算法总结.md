# TreeGen 原版植被算法一比一还原总结

依据：对 `docs/TreeGen/TreeGen.html`（v2.24.0）逐行反混淆提取的源码。所有公式均为原版原文（变量名已还原），标注了出处函数。
数学缩写：`eM=max`、`tM=min`、`$j=pow`、`Xj=sin`、`Zj=cos`、`Qj=π`、`nM(a)=(cos a,0,sin a)`、`Ik(a,b)=smoothstep(1-|a-round(a)|/b)`（三角衰减）、`Pk=clamp01`、`Dk=abs`、`Ak=round`。随机流：`_`（主）、`v`（叶）；`y()`、`b()`、`v()`、`_()` 为各自 `2*rand-1` 或 `rand`；`vp(seed)` 派生确定性 RNG；`M.noise(x,y,fx,fy)` 为 2D 值噪声。

---

## 1. 数据编码体系

### 1.1 St()（物种 10 维向量 → 配方）
```js
function St(e,[h,r0,start,spread,lift,branches,forks,bend,twist,droop],
               [leafShape,leafSize,density,leafColor,tipsColor],
               [barkType,barkColor,ridges,barkScale,lichen]) {
  return {seed:e,height:h,radius:r0,start,spread,lift,branches,forks,bend,twist,droop,
          shape:leafShape,leafSize,density,leaf:leafColor,tips:tipsColor,
          barkType,bark:barkColor,ridges,barkScale,lichen}
}
```

### 1.2 H()（冠形）、U()（叶片 profile）
```js
H(stem, widths[5], arch, forkLift, spire, tiers) → {stem,widths,arch,forkLift,spire,tiers?}
U(width, form, ribs, teeth, bend) → {width,form,ribs,teeth,bend}   // 用于 Nr 参数巨叶
```

### 1.3 G()/W()/cn()（物种条目）
```js
G(type, St数组, leafCfg, barkCfg, crown, profile, extras={})
  → {type, recipe:{...St(0,...),...extras}, crown, profile}
W(id, name, latin, region, habitat, traits, note, s)
  → {...s, id, name, latin, ..., recipe:{...s.recipe, seed: 420000 + id*193}}
cn(id,...) = {...W(...), source}    // 2000+ 物种资产
```

### 1.4 资产库内置 30 种（含垂柳，`Ev` 配置字典，行 4331 @403671）
```js
"Weeping Willow": { seed:137, height:11, radius:.44, spread:.58, lift:.62, start:.21,
                    branches:19, forks:8, droop:.92, shape:`lance`,
                    leaf:`#658438`, tips:`#c7d46d`, leafSize:.21, bark:`#735741`, density:1.12 }
```
（与原版截图检查器一致：种子 137、树木 11 m、树枝 19-8、枝叶密度 1.12。垂柳**无 H() 冠形**与 U() profile——`w=null`。）

内置 30 种外观参数（`Vy` 字典，叶片/树皮细节）：
```js
"Weeping Willow": By(
    Dy(1.08, 1.05, .92, -.1),                    // 冠形 Dy(lower,upper,fork,tip)
    Iy(`#70604b`, .88, 1.32, .16, .37),          // 树皮 Iy(bark色,grooveScale,grooveDepth,lichen,scars)
    Ly(.084, {bend:.128}),                       // 叶柄 Ly(petiole,{...})
    { margin:`serrate`, toothDepth:.031, leafTwist:.29, spots:.082,
      ...zy(`#c3ce98`, .5) })                    // 叶背 zy(underside色, mix)
```

### 1.5 叶片宽度系数（`gr`，行 4467）
```js
{lance:.153, maple:.54, frond:.045, compound:.41, bloom:.51, oak:.345, needle:.42,
 pine:.4, oval:.33, fan:.59, palmate:.59, sword:.078, scale:.35, flame:.49,
 round:.42, redbud:.48, raceme:…}
```
叶卡/叶曲面宽度 = leafSize × 系数。**垂柳 lance=0.153**（细长披针形）。

---

## 2. 尺寸缩放系统 rge()（关键！）

原版树高与冠幅不是绝对量，而是**相对物种最大高 `p3(species)` 的比例**：
```js
function rge(e, {palm,bush,shoots}) {
  i = (heightMode==='natural') ? height / p3(species) : 1;   // 高度比
  if (i===1) return {lateral:1, blade:1, spacing:1, buds:0};
  lateral = min(1.65, i^(scale-1));      // scale: palm=.18, bush=.75, 树=.51
  blade   = min(1/i, palm?2.5:5);        // 叶尺寸放大（矮树→大叶）
  if (palm) return {lateral, blade, spacing:clamp(i*lateral,.5,1.6), buds:0};
  s = branches * forks * shoots;
  c = clamp(3600/s, 1, 3.4);             // 叶片预算
  spacing = min(sqrt(c), 1.8, max(.18, i^.78));
  buds = clamp(c/spacing - 1, i^.6 - 1, 0..1);
  return {lateral, blade, spacing, buds};
}
t.spread *= lateral;  t.leafSize *= blade;
```
另：**叶尺寸乘数 `O = height/10`**（主 IIFE 开头）。叶尺寸基准 = `leafSize * O`（si() 内为 `O*leafSize`，ui() 内 `er ?? leafSize*O`）。
> C++ 旧版缺失该系统 → 同参数下原版矮树冠幅更大、叶子更大更稀，形态差异的根源之一。

---

## 3. 主干与表面根

- 主干方向 `E = (x*lean, x*Tn, x*leanZ)`，`Tn = w?.stem ?? .97`（垂柳 w=null → **0.97**）；pollarded→.51。
- 主干：`On = Me(原点, E, radius, 36, 32, 0, 0, pollarded?.62:0)`。
- 表面根 `jn = palm?5 : 9` 条：
  `Me(Ee(On,.015+.026*_()), nM((e+.16y())*2π/9)*radius*(1.72+flare+.48y()) …)`（根向外下方伸展）。

---

## 4. 管状网格 Me(start,dir,r0,segs,sides,mode,arch,collar)

### 4.1 分辨率
- mode 0/1（主干/主枝）：`segs *= LOD3?4:2`，`sides = max(3, round(64*ringRes))`（LOD3 → 104）；
- mode 2（分叉）：sides=round(h*ringRes)；mode 3/'terminal'（末梢）：保持 segs。
- mode0/1 中心线做拉普拉斯平滑（0.48/0.26/0.26，trunkSmooth 控制）后 **Catmull-Rom 重采样**（trunkSmooth>=1 用 `CatmullRomCurve3.getPoints`，否则弧长参数化）到新 segs。

### 4.2 中心线位移（每段 i=1..m，t=i/m）
```js
a = start + dir*t
a.y += len*arch*sin(πt)                          // 拱形
a += side * len*twist*.075*(sin(5t+me)-sin(me))*.65   // 扭转（me=y()*π 相位）
mode<3: a += nM(me+6t) * len*bend*.098*t          // 主干弯曲
mode<3: a.x += len*(sin(8t+me)-sin(me))*.022*bend
随机扰动: a += (y(), .6y(), y()) * len * (mode?1:bend)*twist*.075*.32
mode3 && qt: a.x += sin(10t+me)*len*.015          // 垂柳末梢轻微摆动
```

### 4.3 半径锥度
```js
tip = mode ? max(.01,min(.5,tipRadius??.027)) : .027
r(t) = r0 * (mode&&mode<3 ? 1+.28*exp(-15t) : 1)
       * (tip + (1-tip) * pow(1-t, mode?.86 : (oak?.89:.76)))   // 指数锥度
flare: g = mode?0 : flare*exp(-t*20)                            // 根颈外扩
横截面叠加：r *= 截面起伏 N（下式）
```

### 4.4 横截面起伏 N（树皮沟槽几何）
```js
O = .029*sin(13s+5t+me) + .019*sin(9s-6t+me)
K = .012*sin(23s+2sin(9t+me)+sin(41t)) + .007*sin(29s+25t+me) + .003*cos(44s+12t)
N = (mode===0 && 特定树皮 ? 额外项 : 0)
  + (A&&!mode ? .31 : 1) * (K+O)          // A=幼枝平滑 → 末梢截面更平滑
  + 1 + .056*sin(5s+3t) + .035*cos(3s-2t)
  + (g ? g*(1+ot*cos(9s+2t)) : 0)         // 根颈沟槽 ot=(lace?.17: f?.35:.56)*max(0,1-3*plank)
位置 = 中心 + 径向 * (N-.42*re) * r + barkRelief
// barkRelief = min(.019*barkScale, r*.065) * I(u,v).relief * barkDevelopment
//  I = Gk(barkType, noise, scars, recipe)，见 §9；u/v 为树皮 UV
```
地面处理：非根类 `y = max(0, y)`（贴地截平）。

### 4.5 树皮 UV 与顶点色
```js
loops Le = max(1, round(2π*r0 / (.91*barkScale)))        // 环向重复
tile Re  = barkType==='ringed' ? 2.8*bs : min(1.14*bs, max(.15, 2π*r0*1.6))
UV.u = j/sides*Le + me + .12*noise + .14*sin(9t+me) + (scribbly? .27*弧长/Re+…)
UV.v = 弧长/Re + me + (j?.055:.78*min(1,1.35*r0/Re))*(.16*noise+.073*cos(3s+4t))
色基 se = (.6+.4*min(1,7t)) * (.68+.32*min(1,离地/(0.06*x))) * (1+B*.49)  // B=noise(-.5..0.5)
风化 oe = weathering*max(0,1-离地/(0.21x))*(.6+.4*sin(4s+me+15t))
col = ( se*(1-.52oe), se*(1+.09oe), se*(1-.45oe) )        // 风化发黄
幼枝混合 ne = max(barkTransition项, min(1,(mode+t)*.44)*twigSmooth)
col = lerp(col, col*youngBarkRatio, ne)                   // youngBark = L/ee 逐通道比
法线 = 径向扰动(.12sin(5s+3t)+.1cos(13s+5t+me)) 后 + up*(主干.065+flare*.38 / 枝.05)
```

---

## 5. 主枝循环（`for e in 0..branches-1`）

```js
i = (e+.5+.32*y())/branches                        // 归一化高度
a = e*2.39996 + y()*2π初相 + y()*.44               // 黄金角方位
层化 l = w?.tiers ? (floor(i*tiers)+.45+.17y())/tiers : i
P  = start + (.986-start)*f                        // 附着比例（f≈l）
```

### 5.1 冠幅包络 I 与抬升 R
```js
默认: I = (1-i)^.47 * (.84+.27*sin(πi))
垂柳 qt: I = 1 - .58*i                              // 线性收窄（宽冠）
L = x*spread*I*(.87+(.11+.28*irregularity)*y())     // 水平伸展
R = (x-F.y)*(lift*(.71+.27i)+.15i+.115y())          // 垂直抬升
ee = dr(F.y)   // 地面函数：pointed/pine 才生效，垂柳=1
主枝方向 ne = nM(a)*L*.77 + up*R*.83
枝拱 ie = w ? w.arch*(1-.55i)+.027y()
          : qt ? +.24                               // 垂柳主枝下垂拱
          : (oak? .094-.123i : 0) - .012 + .087y()
主枝 = Me(F, ne, re, 12, LOD3?24:16, 1, ie)
枝径 re = radius*sqrt(z)*(.48-.405i)
```

### 5.2 分叉（forks 个）
```js
l = (n+.6+.31y())/forks
forkStart: 垂柳 qt → .5（默认 .17，oak .43）
S = forkStart + (1-forkStart)*l             // 沿主枝附着
D = a ± (.32+(1-l)*1.19+.35y())             // 左右交替
k = clamp(te, B*(.21+.17(1-l)))*(.98+.28y())  // te = vn*.046, vn=x*lateral
M = nM(D)*k*.87 + up*(k*(.47+lift*.55+.52y()))
垂柳: M.y = k*(.33+.54y())                   // 分叉几乎水平→随后下垂
分叉拱: 垂柳 qt → +.23（下垂）；默认 -.047+.13y()
分叉径 = min(re*(.46-.26l), aM(iM(re,S,1,tipRadius)))
分叉 = Me(C, M, P, 6, 7, 2, arch)
```

### 5.3 末梢小枝（shoots，`gn`）
```js
gn = oak?9 : larch?4 : sequoia/redwood?6 : qt?5 : 6    // 垂柳 5
每分叉末梢 gn 个：s=(a+.88+.115y())/gn
C = D ± (1.2+.95y())
A = (.029*vn + .28*k)*(1+.42y())*ee                    // 小枝长度
j = nM(C)*A
j.y = A*(.48+.8y() - droop*1.8)                        // droop 压低
—— 垂枝（curtain）核心公式（垂柳）:
qt: j.y = -min(S.y*.91, x*droop*(.17+.4y())*(.5+.52f)) // 强制向下
    j.x *= .48;  j.z *= .48                            // 垂直化
末梢管 = Me(S, j, 半径, qt?8:3, 3, 'terminal', qt?.024:.16, 0)
```

---

## 6. 叶喷 ui(e,n,i,a,s,c,l)（叶簇生成）

```js
数量 u = round(density/leafSpacing * spacing * 17 * a * dense * (1+.25b()))
  a = 调用系数：垂柳 qt → 1.86（最大），普通 1
  ee 因子：a 参数=(qt?1.86:1)*(.4+.6*ee)
沿枝分布：a_r = h + (1-h)*r/u，h = max(s,.045)
排列方位角 c：
  alternate 或 (native && qt) → r*π（互生）          // 垂柳互生
  否则 → r*2.39996 + 相位 + .072b()
叶方向 Zn = (cos c, b()*.74+.39-droop, sin c)
         + 枝方向 li * (qt ? 1.15 : .47)             // 垂柳更贴枝
         → normalize
叶侧向 Qn = (-sin c, 0, cos c) 绕 Zn 旋转 b()*.97
叶尺寸 g = leafSize * O * lengthScale * oi * (1+.31b())
ei(点, Zn, Qn, g, 附着点, i*(1+b()*.21))
```

---

## 7. 叶卡 ei() 与 ti()

### 7.1 ei（叶卡入口）
```js
Xn = e + n*i*.58
f = normalize(Xn - 附着点) + up*.65 + n*.32 → normalize   // 朝向：外+上
颜色 g = variation*(0.06..0.69)；Yn = lerp(leaf色, tips色, g)
亮度 h = (.945 ± .22) * s
图集象限 b = De%4（叶片）/2+De%2（花果）
he.add(e,n,r, i*c*2, i, 'leaf')          // impostor：宽 i*c*2 长 i
ti(e,n,r,i,c,b,…)                        // 生成卡片网格
```

### 7.2 ti（叶卡网格 kr×(Ar+1)，kr=17、Ar=2）
```js
p = u/(kr-1)  // 0..1 沿叶长
m = 2f/Ar-1   // -1..1 横向
位置 = e + n*(i*p) + r*(i*c*m)
形变（普通叶卡）: 沿法向 d += i*( c*(leafFold*|m| + leafCup*m²*(.5+p) + leafTwist*m*p) - leafCurl*p² )
下垂: y += i*( |m|*c*(.21+.1p) - p*l + sin(π p)*(.087+.22l) ),  l=(2rand-1)*.12+.085
UV = (b%2+.5+m*.495)*.5, (floor(b/2)+.005+p*.99)*.5    // 4 象限图集
```
垂柳细节：leafTwist=.29（扭转）、leafFold 默认、margin=serrate + toothDepth=.031（贴图/几何锯齿）。

### 7.3 si()（枝条整体卡片化——卡片模式 o=true）
```js
卡片长 p = (枝长 + f*(1+.4*min(s,3)))*(1+cardVariation*(2c-1))
宽比 m = min(.42, (qt ? .04 : .11) + 1.45*f/p)     // 垂柳 .04 → 极细长叶帘卡片
```

---

## 8. 参数巨叶曲面 Nr(e,n,r,i,a,o)（特写/棕榈/frond）

```js
Mr=6 段 × (jr+1)=48 列（LOD3: 9×96）
p = 3.04*(f/jr - .5)                          // 横向角 -1.52..1.52
m=sin(p), h=cos(p)
g = sin(p*(fingers+De%4))                     // fingers 默认 21
半宽 _ = .024*g² + .18*m²
split y = max(0,(d-1+split)/split)²           // 叶尖分叉
位置 = e + n*(i*d*(.11+.76h)) + r*(i*d*m*.76) + s*(i*d*_)
下垂 y -= i*(d²*(.16+droop*.28) + y*.073*(1+sin(19p+c)))
法线 = s + up*.46d + r*(.33m+.36sin(2p(fingers+c)))
颜色 = a*(1+.22b()*variation)*(.67+.46d)
UV = (c%2+.5+.495dm)*.5, (floor(c/2)+.18+.758dh)*.5
```

---

## 9. 树皮系统

### 9.1 结构
```
Gk(barkType, {noise,cells}, scars, recipe)
  = t_e(样式表, noise, recipe)      ← 主系统（furrowed/reticulate/diamond/plate/block/cork/shaggy…）
 ?? _oe / Qge                       ← ringed/rainbow/scribbly 等
 ?? Uge(样式, noise, recipe)        ← scroll/peeling（纸皮）
 ?? qge / Yge                       ← 特殊（fibrous 棕榈等）
```
物种 → 类型映射 `i_e`（节选）：
```js
"Weeping Willow":`reticulate`, "English Oak":`reticulate`(Lk 里 Northern Red Oak), 
"Silver Birch":`paper`, "Downy Birch":`paper`, "Giant Sequoia":`fibrous`,
"Aleppo Pine":`plate`, "Sitka Spruce":`scaly`, "Golden Ash":`diamond`, …
```

### 9.2 样式参数表 Lk
```js
furrowed:  {across:18, along:5,  forks:32, width:.235, checks:.24, rough:.83}
reticulate:{across:16, along:6,  forks:23, width:.245, checks:.28, rough:.93}   // 垂柳
diamond:   {across:13, along:5,  forks:16, width:.29,  checks:.24, rough:.83}
plate:     {across:14, along:7,  forks:32, width:.235, checks:.88, rough:1.22}
block:     {across:10, along:7,  forks:23, width:.235, checks:.91, rough:1.22}
cork:      {across:13, along:5,  forks:32, width:.29,  checks:.64, rough:1.8}
shaggy:    {across:17, along:3,  forks:34, width:.19,  checks:.24, rough:.83}
// 实际 across/along/forks 除以 recipe.grooveScale（垂柳 .88）
```

### 9.3 主纹理函数 o_e（每 (u,v) 采样 → {edge,groove,relief,stain,fleck}）
```js
m = round(across/grooveScale); h = round(forks/grooveScale); _ = round(along/grooveScale)
w = noise(u,v,83,14)-.5
T = rough*(.15chip + .078grit + .16w)
E = noise(u,v,m,_)-.5
D = reticulate ? 2*v : 0                       // 网状：纵向偏移
O = u*m + .94E + T + D + .33grain
k = |O - round(O)|                              // 到最近环沟距离
A = width*(1.13+.78grain+.52chip+.6w)
j = clamp(.78+1.55*(face-.5)+.75chip)
M = Ik(k, A)*j ; N = Ik(k-A, A)*j               // 主沟+次沟
P = Ik(frac(u*h - D + 1.54grain - .83E + T), .41)
    * clamp(.8 - 1.23*(face-.5) + .62chip)      // 纵向网状交叉（reticulate/diamond）
F = noise(u, v+.016E, m, 32) + .097grit + .09w
I = Ik(F-.48, .105)*clamp(.64+1.08chip-.63grain)   // checks 龟裂
L = max(M, .97P, checks*I)
groove = clamp(L + .2*ee)，ee = Ik(w+.19grit,.127)*clamp(.5+grain+chip)
relief = scar + grooveDepth*( z' + .18*(face-.5) - .64*groove )
  其中 z' = .18*N + .23w + .19E + .17*rough*chip   （shaggy 前置系数 .43）
stain = .17grain + .12drift + .12w + .23*(F-.5)
```
微扰参数 {drift,grain,chip,grit,scar,face} 来自噪声/随机（scar 用于机械损伤）。

### 9.4 Me 中的几何应用
- 顶点径向位移 `min(.019*barkScale, r*.065) * relief * barkDevelopment`；
- 其余通过顶点色 stain 风化/幼枝混合 + GPU 着色器（行 4331 bark shader）呈现沟槽明暗。

---

## 10. 植被类型与形态分支一览（主循环特判）

| 类型/标志 | 判定 | 关键形态 |
| --- | --- | --- |
| 阔叶（默认） | — | 黄金角主枝 + (1-i)^.47 包络 |
| Oak（tn） | English/Northern Red Oak | I=(1-i)^.43*(.99+.195sinπi)， shoots=9，forkStart=.43 |
| 垂枝（qt） | Weeping Willow / w.curtain / Ghaf | I=1-.58i、分叉 M.y=k*(.33+.54y())、末梢强制下垂（§5.3）、叶喷 1.86、互生叶、shoot 卡宽 .04 |
| 针叶尖塔（hn） | G0[species]（云杉/冷杉类） | 层化 tiers、专用 F_e 枝叶系统 |
| 松（ir=$n.pine） | pine 形叶 | 轮生层、针叶喷簇 |
| 落叶松（Bt） | Larch 类 | shoots=4、spray 下垂 |
| 棕榈（Kt） | palm/frond/bole | 冠幅 lateral 缩放、叶冠专用 ei 环排 |
| 山毛榉/鹅耳枥（mn） | — | 波状包络 I=.58+.49sin(π(i+.05))-.39i |
| 伞盖（G） | Flat-top Acacia | I=1-.47i、R=lift*1.85 |
| 板根（bole/plank） | Y_.bole / Moreton Bay Fig 等 | 半径 bole(n) 函数 + 截面 plank 波 |
| 灌木（hn=G0） | caudex 灌木 | Tn=.028、多干 |
| windswept（rn） | habit | 方向 x 偏移 .64、叶 x+=.64A |
| pollarded/pruned/uprooted/charred | habit | 各自专用分支 |

垂柳完整参数链（资产库内置）：
```
seed 137, H=11m, R0=.44, spread=.58, lift=.62, start=.21, branches=19, forks=8,
droop=.92, shape=lance, leaf=#658438, tips=#c7d46d, leafSize=.21, bark=#735741, density=1.12
rge: i=11/p3(垂柳) → lateral=…, blade=…, spacing=…（p3 表待导出后精确化）
O=1.1; 叶宽系数 .153; 树皮 reticulate{16,6,23,.245,.28,.93}/grooveScale .88/grooveDepth 1.32
Iy: bark #70604b, lichen .16, scars .37; 叶背 #c3ce98 mix .5; leafTwist .29; serrate 齿 .031
```

---

## 11. C++ 还原对照清单

| 项 | 原版 | 现状 | 动作 |
| --- | --- | --- | --- |
| rge 尺寸缩放 | §2 | 无 | 新增（lateral/blade/spacing/O=h/10） |
| 主枝包络 qt | I=1-.58i | (1-i)^.47 | 分支 |
| 分叉 qt | M.y=k*(.33+.54y()), forkStart=.5, arch=+.23 | 通用 | 分支 |
| 末梢垂枝 | j.y=-min(S.y*.91, H*droop*(…)); x/z*.48; 8 段/.024 | 通用 droop | **重写** |
| 叶喷 ui | 互生 r*π、Zn+li*1.15、系数 1.86 | 黄金角 | 分支 |
| 叶卡 ti | leafTwist/leafCup/leafCurl/sin 下垂、4 象限 UV | 近似 | 对齐公式 |
| 叶宽 | lance=.153 等精确表 | gr 近似 | 用原表 |
| shoot 卡宽 | min(.42, qt?.04:.11+…) | 无 | 新增 |
| Nr 巨叶 | Mr=6×jr=48 精确曲面 | 近似 | 对齐 |
| 树皮 | Lk+o_e（reticulate 网状）、UV loops/tile、顶点色、relief 位移 | 简化沟槽 | 重写 §4.4-4.5、§9 |
| Me 分辨率 | 主枝 segs×2、64 段重采样、Catmull-Rom | 16 段 | 对齐 |
| 幼枝平滑 | twigSmooth + youngBark 逐通道比 | 无 | 新增 |
| 叶色 | lerp(leaf,tips,variation)+亮度 | 近似 | 对齐 |

> 注：`p3()` 物种最大高表与 `_oe/Qge/qge/Yge` 等次要分支可在还原时按需继续导出（提取脚本在 `E:/tmp/tg_single/extract_*.py`，格式化源码在 `E:/tmp/tg_extract/`）。
