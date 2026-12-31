// 垂柳 preset 参数逐条对照表：原版（TreeGen.html 内置资产）vs C++ 还原
// 锚点 Sheet1「参数对照」：第1行标题、第2行表头、第3行起数据、末尾汇总区
// 锚点 Sheet2「算法分支对照」：第1行标题、第2行表头、第3行起数据、末尾汇总区

const now = "2026-12-29";

// ---------- Sheet1 数据 ----------
// [分类, 参数, 原版值, C++值, 来源/说明]
const params = [
  // 形态参数（St 配方 → Recipe）
  ["形态", "seed", 137, 137, "原版资产字典 l3.seed；C++ r.seed"],
  ["形态", "height (m)", 11, 11, "原版 11 m；C++ r.height"],
  ["形态", "radius (m)", 0.44, 0.44, "主干基部半径"],
  ["形态", "start", 0.21, 0.21, "冠层起始高度比例"],
  ["形态", "spread", 0.58, 0.58, "冠幅/树高"],
  ["形态", "lift", 0.62, 0.62, "主枝上扬"],
  ["形态", "branches", 19, 19, "主枝数"],
  ["形态", "forks", 8, 8, "每主枝分叉数"],
  ["形态", "droop", 0.92, 0.92, "垂枝压低系数（垂枝核心）"],
  ["形态", "bend", "未显式（引擎默认）", 0.25, "原版 St 不含此项，用引擎默认；C++ 用 Recipe 默认，近似"],
  ["形态", "twist", "未显式（引擎默认）", 0.55, "同上，近似"],
  ["形态", "flare", "未显式（引擎默认）", 0.38, "根颈外扩，近似"],
  ["形态", "irregularity", "未显式（引擎默认）", 0.35, "不规则度，近似"],
  // 叶片参数
  ["叶片", "leafShape", "lance", "Lance", "披针形叶"],
  ["叶片", "leafSize (m)", 0.21, 0.21, "叶片基准长度"],
  ["叶片", "leaf 颜色", "#658438", "#658438", "C++ hexColor 转线性 RGB"],
  ["叶片", "tips 颜色", "#c7d46d", "#c7d46d", "叶尖色"],
  ["叶片", "density", 1.12, 1.12, "叶密度"],
  ["叶片", "叶宽系数 gr", 0.153, 0.153, "原版 lance 精确值；C++ leafWidthFactor"],
  ["叶片", "leafTwist", 0.29, 0.29, "ti() 叶片扭转（Vy 细节）"],
  ["叶片", "variation", "未显式（引擎默认）", 0.22, "颜色随机变化，近似"],
  // 树皮参数（Iy 构造器 → BarkStyle/groove*）
  ["树皮", "bark 颜色", "#735741", "#735741", "St 配方 bark"],
  ["树皮", "树皮类型", "reticulate", "Reticulate", "原版 i_e 映射；C++ BarkStyle 枚举"],
  ["树皮", "grooveScale", 0.88, 0.88, "Iy 第 2 参：沟壑密度除数"],
  ["树皮", "grooveDepth", 1.32, 1.32, "Iy 第 3 参：沟壑深度"],
  ["树皮", "lichen", 0.16, 0.16, "Iy 第 4 参：地衣覆盖"],
  ["树皮", "scars", 0.37, 0.37, "Iy 第 5 参：机械损伤"],
  ["树皮", "youngBark", "未显式（树皮系统推导）", "#8a715a", "原版按 youngRatio 逐通道推导；C++ 取近似色"],
  // 垂枝形态（qt 分支 / Dy 冠形）
  ["垂枝", "curtain", "true", "true", "原版按物种名 Weeping Willow 触发 qt 分支；C++ 显式 curtain=true"],
  ["垂枝", "crownLower (Dy)", 1.08, 1.08, "冠形修正：包络下段"],
  ["垂枝", "crownUpper (Dy)", 1.05, 1.05, "冠形修正：包络上段"],
  ["垂枝", "crownFork (Dy)", 0.92, 0.92, "冠形修正：分叉抬升"],
  ["垂枝", "crownTip (Dy)", -0.1, -0.1, "冠形修正：末梢压低"],
  // Vy 其余外观项（已还原）
  ["外观", "叶背色 zy", "#c3ce98 ×0.5", "#c3ce98 ×0.5", "背面层 under=underColour*pow(luma,.5-.24mix²)，mix(col,under,mix)"],
  ["外观", "叶缘 margin", "serrate（齿深 .031）", "serrate（齿深 .031）", "PD 锯齿函数逐字还原，齿数 12"],
  ["外观", "spots", 0.082, 0.082, "smoothstep01(12*(.47n1+.38n2+.15n3-.69))*spots，向暗红棕混合"],
  // 缩放系统
  ["缩放", "heightMode / rge", "natural（11/11=1 不缩放）", "未实现（等效）", "垂柳缩放系数为 1，C++ 不实现该路径结果等效"],
];

const header1 = ["序号", "分类", "参数", "原版值", "C++ 还原值", "一致性", "来源 / 说明"];
// 锚点：第1行标题、第2行表头、第3行起数据
const rows1 = [
  ["垂柳 preset 参数逐条对照表（原版 vs C++ 还原）"],
  header1,
  ...params.map((p, i) => {
    const r = 3 + i;
    return [
      i + 1, p[0], p[1], p[2], p[3],
      { f: `=IF(OR(D${r}="",E${r}=""),"待核",IF(EXACT(LOWER(D${r}&""),LOWER(E${r}&"")),"一致","差异"))` },
      p[4],
    ];
  }),
];
// 汇总区锚点：数据 3..(2+n)，汇总紧随其后
const d1end = 2 + params.length;
rows1.push([
  "", "", { v: "汇总", style: "sumLbl" },
  { v: `共 ${params.length} 项`, style: "sumLbl" },
  { f: `="一致 "&COUNTIF(F3:F${d1end},"一致")&" 项"`, style: "sumLbl" },
  { f: `="差异 "&COUNTIF(F3:F${d1end},"差异")&" 项"`, style: "sumLbl" },
  { v: "差异项多为引擎默认近似或未还原的外观细节，详见说明列", style: "sumLbl" },
]);

// ---------- Sheet2 数据 ----------
// [环节, 原版公式, C++ 实现, 状态, 说明]
const algos = [
  ["冠幅包络", "I = 1 - 0.58i（线性收窄）", "I = 1 - 0.58f * i", "一致", "qt 分支替代默认 (1-i)^.47 包络"],
  ["主枝拱形", "arch = +0.24（下垂拱）", "arch = 0.24f + 0.027f*y()", "一致", "替代 crown.arch*(1-.55i)"],
  ["分叉起点", "forkStart = 0.5", "forkStart = 0.5f", "一致", "替代默认 0.17"],
  ["分叉方向", "M.y = k*(0.33 + 0.54y())", "my = k*(0.33f + 0.54f*y())*dyFork", "一致", "分叉近水平，随后被垂枝公式压下"],
  ["分叉拱形", "arch = +0.23", "fArch = 0.23f", "一致", "垂枝分叉下垂拱"],
  ["末梢垂枝", "j.y = -min(S.y*0.91, H*droop*(0.17+0.4y())*(0.5+0.52f)); j.x,j.z *= 0.48", "jdir.y = -min(Sp.y*0.91f, h*droop*(0.17f+0.4f*y())*(0.5f+0.52f*fr)); x/z *= 0.48f", "一致", "垂枝核心公式：末梢强制向下+垂直化"],
  ["末梢管段数", "8 段 / arch +0.024", "8 段 / arch 0.024f", "一致", "替代默认 3 段 / 0.16"],
  ["末梢摆动", "x += sin(10t+me)*len*0.015", "p.x += sin(10i+phase)*len*0.015f", "一致", "mode3 && qt 中心线摆动"],
  ["末梢小枝数 gn", "5", "twigCount = 5", "一致", "替代默认 6"],
  ["叶喷系数", "a = 1.86", "sprayFactor = 1.86f", "一致", "叶量放大"],
  ["叶排列", "互生 c = r*π", "ang = i*kPi", "一致", "替代黄金角 r*2.39996"],
  ["叶贴枝", "Zn + li*1.15", "li * 1.15f", "一致", "默认 0.47 → 垂柳 1.15"],
  ["叶卡下垂", "l = (2rand-1)*0.12 + 0.085（每叶随机）", "l = 0.085f + 0.12f*b()", "一致", "原版下垂与 droop 无关"],
  ["叶卡形变", "leafFold*|m| + leafCup*m²(.5+p) + leafTwist*m*p - leafCurl*p²", "同公式（float 实现）", "一致", "垂柳仅 leafTwist=0.29 非零"],
  ["叶卡颜色", "lerp(leaf,tips,(v*0.63+0.06)*variation)，亮度 0.945±0.22", "同公式", "一致", "rng2 驱动"],
  ["树皮纹理", "o_e：主沟 Ik(k,A)+次沟+纵向网状交叉+checks 龟裂", "barkSample() 同构实现（Ik=triFall）", "近似", "chip/grit/drift 微扰参数以噪声近似"],
  ["树皮位移", "min(0.019*barkScale, r*0.065) * relief", "min(0.019f*bs, o*0.065f)*relief", "一致", "relief 径向位移"],
  ["树皮顶点色", "se 亮度 × 风化 oe + youngRatio 逐通道", "同公式实现", "一致", "含地衣覆盖"],
  ["树皮法线", "ce = 0.12sin(5s+3t) + 0.1cos(13s+5t+me) + 上倾", "同公式实现", "一致", "主干 0.065+flare*0.38 / 枝 0.05"],
  ["树皮 UV", "u 带 0.12 噪声 + 0.14sin(9t+me) 微扰", "同公式实现", "一致", "loops/tile 公式一致"],
  ["叶卡行数", "kr = 2（依赖贴图图集）", "3~4 行（无贴图，保留剪影）", "近似", "原版靠 4 象限贴图呈现叶形，C++ 程序化剪影需多一行"],
  ["叶缘锯齿", "PD: serrate n*(frac(t)-.72)，s += PD(margin, p*teeth+.19r, toothDepth)", "leafMarginTooth() 同公式（serrate/double/scalloped/spiny/wavy 全实现），齿相位 p*12+.19*b()", "一致", "锯齿行加密至 6 行呈现齿形轮廓"],
  ["叶背色", "着色器: under=underColour*pow(luma,.5-.24*mix²), mix(col,under,mix)（背面片元）", "背面层同公式顶点色（沿 -n 偏移分离双面，wind 同步）", "一致", "glDisable(GL_CULL_FACE) 双面渲染等效"],
  ["叶面斑点", "we=smoothstep01(12*(.47te+.38re+.15ne-.69))*spots; 色向(0.47,.25,.106) mix*.84, 亮度-.25we", "同公式实现（3 通道 smoothNoise + smoothstep01）", "一致", "贴图层斑点以逐顶点噪声等效"],
  ["尺寸缩放 rge", "heightMode=natural → 缩放系数 1", "未实现（等效）", "近似", "垂柳 11m/基准 11m = 1，结果等效"],
];

const header2 = ["序号", "环节", "原版公式", "C++ 实现", "状态", "说明"];
const rows2 = [
  ["垂柳算法分支逐条对照表（行为/公式级）"],
  header2,
  ...algos.map((a, i) => {
    const r = 3 + i;
    return [i + 1, a[0], a[1], a[2], a[3], a[4]];
  }),
];
const d2end = 2 + algos.length;
rows2.push([
  "", { v: "汇总", style: "sumLbl" },
  { f: `="一致 "&COUNTIF(E3:E${d2end},"一致")&" 项"`, style: "sumLbl" },
  { f: `="近似 "&COUNTIF(E3:E${d2end},"近似")&" 项"`, style: "sumLbl" },
  { f: `="未还原 "&COUNTIF(E3:E${d2end},"未还原")&" 项"`, style: "sumLbl" },
  { v: `导出于 ${now}，依据 treegen/docs/TreeGen植被算法总结.md`, style: "sumLbl" },
]);

export default {
  sheets: [
    {
      name: "参数对照",
      rows: rows1,
      styles: {
        title: { bold: true, size: 14, fill: "#4472C4", color: "#FFFFFF", align: "left", valign: "center" },
        th: { bold: true, fill: "#4472C4", color: "#FFFFFF", align: "center", valign: "center", border: "thin" },
        td: { valign: "center", border: "thin" },
        num: { valign: "center", align: "right", border: "thin", format: "0.00" },
        int: { valign: "center", align: "center", border: "thin", format: "0" },
        ctr: { valign: "center", align: "center", border: "thin" },
        note: { valign: "center", wrap: true, border: "thin" },
        sumLbl: { bold: true, fill: "#D9E2F3", border: "thin" },
      },
      styleRanges: [
        { range: `A1:G1`, style: "title" },
        { range: `A2:G2`, style: "th" },
        { range: `A3:A${d1end}`, style: "int" },
        { range: `B3:B${d1end}`, style: "ctr" },
        { range: `C3:C${d1end}`, style: "td" },
        { range: `D3:E${d1end}`, style: "td" },
        { range: `F3:F${d1end}`, style: "ctr" },
        { range: `G3:G${d1end}`, style: "note" },
        { range: `A${d1end + 1}:G${d1end + 1}`, style: "sumLbl" },
      ],
      merges: ["A1:G1"],
      freeze: { rows: 2, cols: 0 },
      filter: `A2:G${d1end}`,
      columns: { "A": 6, "B": 8, "C": 18, "D": 24, "E": 24, "F": 10, "G": 44 },
      conditionalFormats: [
        { range: `F3:F${d1end}`, op: "==", value: "一致", style: { fill: "#C6EFCE", color: "#006100" } },
        { range: `F3:F${d1end}`, op: "==", value: "差异", style: { fill: "#FFC7CE", color: "#9C0006" } },
        { range: `F3:F${d1end}`, op: "==", value: "待核", style: { fill: "#FFEB9C", color: "#9C6500" } },
      ],
    },
    {
      name: "算法分支对照",
      rows: rows2,
      styles: {
        title: { bold: true, size: 14, fill: "#4472C4", color: "#FFFFFF", align: "left", valign: "center" },
        th: { bold: true, fill: "#4472C4", color: "#FFFFFF", align: "center", valign: "center", border: "thin" },
        td: { valign: "center", wrap: true, border: "thin" },
        ctr: { valign: "center", align: "center", border: "thin" },
        note: { valign: "center", wrap: true, border: "thin" },
        sumLbl: { bold: true, fill: "#D9E2F3", border: "thin" },
      },
      styleRanges: [
        { range: `A1:F1`, style: "title" },
        { range: `A2:F2`, style: "th" },
        { range: `A3:A${d2end}`, style: "ctr" },
        { range: `B3:B${d2end}`, style: "ctr" },
        { range: `C3:D${d2end}`, style: "td" },
        { range: `E3:E${d2end}`, style: "ctr" },
        { range: `F3:F${d2end}`, style: "note" },
        { range: `A${d2end + 1}:F${d2end + 1}`, style: "sumLbl" },
      ],
      merges: ["A1:F1"],
      freeze: { rows: 2, cols: 0 },
      filter: `A2:F${d2end}`,
      columns: { "A": 6, "B": 12, "C": 44, "D": 44, "E": 10, "F": 36 },
      validations: [{ range: `E3:E${d2end}`, list: ["一致", "近似", "未还原"] }],
      conditionalFormats: [
        { range: `E3:E${d2end}`, op: "==", value: "一致", style: { fill: "#C6EFCE", color: "#006100" } },
        { range: `E3:E${d2end}`, op: "==", value: "近似", style: { fill: "#FFEB9C", color: "#9C6500" } },
        { range: `E3:E${d2end}`, op: "==", value: "未还原", style: { fill: "#FFC7CE", color: "#9C0006" } },
      ],
    },
  ],
};
