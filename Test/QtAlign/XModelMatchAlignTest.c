/**
 * @file       XModelMatchAlignTest.c
 * @brief      XAbstractItemModel_match 正则/通配分支 × Qt 6.8 对齐契约测试。
 * @details    取证链：
 *             - Qt 6.8.3 原文 qabstractitemmodel.cpp:2515-2611（match 主体）、
 *               :2545-2553（MatchRegularExpression 以文本为 pattern，
 *               CaseSensitive 位映射 CaseInsensitiveOption）、:2555-2562
 *               （MatchWildcard 走 `wildcardToRegularExpression(value,
 *               NonPathWildcardConversion)`）、:2572-2577（两者统一走
 *               `t.contains(rx)`：正则为**部分匹配**，通配因转换结果自带
 *               `\A(?:...)\z` 而成为**整串匹配**）；
 *             - Qt 6.8.3 原文 qregularexpression.cpp:1930-2033
 *               （wildcardToRegularExpression：`*`→`[\d\D]*`、
 *               `?`→`[\d\D]`、`[...]`/`[!...]` **字符类**、正则元字符
 *               逐个转义、`\` 不是转义符而按字面反斜杠处理、末尾
 *               anchoredPattern）；
 *             - 本机 Qt 6.8.0 探针（g++ + Qt6Core，QT_QPA_PLATFORM=offscreen）：
 *               夹具 A {"abc","ac","axc","ABC","a\bc","a.c",""} —
 *               WC("a*c")=6、+CS=5；WC("a?c")=4、+CS=3；
 *               WC("a[bc]c")=2（**[] 是字符类**，命中 abc/ABC）；
 *               WC("a[!b]c")=2（axc/a.c）；WC("a\\*c")=1（仅含字面
 *               反斜杠的 "a\bc"）；WC("a.c")=1（点号被转义成字面点）；
 *               WC("[")=0；WC("")=1（仅空格）；WC("*")=7；
 *               RE("^a.*c$")=6；RE("[")=0；RE("")=7。
 *               夹具 B {"Alpha","alphabet","betaAlpha","abc"} —
 *               RE("^a.*")=3、+CS=2（alphabet/abc）；RE("^A.*")+CS=1；
 *               RE("[")=0；RE("")=4。
 *               夹具 C {"Alpha","alpha","ALPHA"} — RE("^Alpha$")=3、
 *               +CS=1；WC("Alpha")=3、+CS=1。
 *               夹具 D 2×2（Alpha/beta/alphabet/Gamma）— RE("Alph") 与
 *               Contains("Alph") 均 2 行 {(0,0),(1,0)}；start=(1,0)+wrap
 *               均 [1,0]；start=(1,1)("be") 不回绕 0、+wrap 1 条 (0,1)；
 *               WC("Alph*")+wrap 与 RE("^Alph")+wrap 均 [1,0]。
 *               hits=1 时 Qt 返回列表只含首条；本库沿用既有 maxHits
 *               契约（返回命中总数、只写前 maxHits 条）——故 parity
 *               用例与 MatchContains 分支逐位比对，不冒充 Qt 的截断返回。
 *               ——任务书括注「Qt 6.8 的通配不把 [] 当字符类」与原文
 *               :2000-2023 及探针均不符；按工程铁律「Qt 真语义优先/
 *               以原文为准」，本实现让字符类生效并在此留证。
 *
 *             覆盖：① 正则 `^a.*` 命中与无效 pattern 0 条；② 通配
 *             `a*c`/`a?c`/转义 `\*`/`[]` 字符类/空模式；③ 大小写敏感位
 *             两态；④ startRow/startCol/wrap/maxHits 与既有子串分支逐项
 *             一致（含输出截断不越写）；⑤ 反复 match 200 轮的堆计数回
 *             基线（配合运行器 --leak-tolerance=0）。
 * @note       C99；模型对象全显式释放。XRegularExpression_ON=0 的裁剪
 *             构建下正则/通配保持「不降级子串、0 条」旧口径，用例只断言
 *             该口径（不假装一致）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON

#include "XAbstractItemModel.h"
#include "XMemory.h"

/* ==================== 辅助 ==================== */

/** @brief 建 rows×1 文本模型；texts[r]==NULL 的行保持未设置（无效单元格，
 *         对齐 Qt 的无效 QVariant）。 */
static XAbstractItemModel* xqMm_makeColumn(const char* const* texts, int rows)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    int r;
    if (!m) return NULL;
    XAbstractItemModel_setDimension(m, rows, 1);
    for (r = 0; r < rows; ++r) {
        if (texts[r]) XAbstractItemModel_setData_2(m, r, 0, texts[r]);
    }
    return m;
}

/** @brief 建 Qt 探针同款 2×2 夹具：
 *         (0,0)="Alpha" (0,1)="beta" (1,0)="alphabet" (1,1)="Gamma"。 */
static XAbstractItemModel* xqMm_makeGrid2x2(void)
{
    XAbstractItemModel* m = XAbstractItemModel_create();
    if (!m) return NULL;
    XAbstractItemModel_setDimension(m, 2, 2);
    XAbstractItemModel_setData_2(m, 0, 0, "Alpha");
    XAbstractItemModel_setData_2(m, 0, 1, "beta");
    XAbstractItemModel_setData_2(m, 1, 0, "alphabet");
    XAbstractItemModel_setData_2(m, 1, 1, "Gamma");
    return m;
}

/** @brief 当前框架分配器在用字节（系统堆 + 多级池 + 可变池）。 */
static size_t xqMm_memNow(void)
{
    XMemoryStatistics sys = XMemory_statistics_2(XMEMORY_TYPE_SYSTEM);
    XMemoryStatistics mp = XMemory_statistics_2(XMEMORY_TYPE_MULTIPOOL);
    XMemoryStatistics vp = XMemory_statistics_2(XMEMORY_TYPE_VARIABLEPOOL);
    return sys.systemBytes + mp.poolUsedBytes + vp.poolUsedBytes;
}

/** @brief 向 (row,0) 写一条逐角色数据（经 setItemData ⇒ m_roleCells 深拷贝
 *         落盘；临时 map 与字符串副本在此就地释放）。 */
static void xqMm_writeRole(XAbstractItemModel* m, int row, int role,
                           const char* text)
{
    XMap* roles;
    const XString* v;
    XString* s;
    roles = XMap_create(sizeof(int), sizeof(const XString*), Xint_compare);
    s = roles ? XString_create_utf8(text) : NULL;
    if (!roles || !s) {
        if (s) XClassDelete(s);
        if (roles) XClassDelete((XClass*)roles);
        return;
    }
    v = s; /* 借用入表；setItemData 对其余角色深拷贝，返回后释放本副本。 */
    XMap_insert_base((XMapBase*)roles, &role, &v);
    XAbstractItemModel_setItemData(m, row, 0, roles);
    XClassDelete((XClass*)roles);
    XClassDelete(s);
}

/* ==================== ① 正则分支 ==================== */

/** @brief MatchRegularExpression：部分匹配、大小写位、无效 pattern。 */
XQ_TEST(XModelMatch, regexBranch)
{
    static const char* const texts[] = { "Alpha", "alphabet", "betaAlpha",
                                         "abc" };
    XAbstractItemModel* m = xqMm_makeColumn(texts, 4);
    int rowsOut[8];
    int colsOut[8];
    int n;
    XQ_REQUIRE(m != NULL);
#if XRegularExpression_ON
    /* Qt 探针：RE("^a.*") 缺省不区分大小写 ⇒ Alpha/alphabet/abc 三行
       （betaAlpha 以 b 开头不命中）；+CS ⇒ 小写开头的 alphabet 与 abc 两行。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "^a.*",
                                 XMatchFlag_MatchRegularExpression,
                                 rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 3);
    XQ_EQ_I64(rowsOut[0], 0);
    XQ_EQ_I64(rowsOut[1], 1);
    XQ_EQ_I64(rowsOut[2], 3);
    XQ_EQ_I64(colsOut[0], 0);
    XQ_EQ_I64(colsOut[2], 0);

    n = XAbstractItemModel_match(
        m, 0, 0, 0, "^a.*",
        XMatchFlag_MatchRegularExpression | XMatchFlag_MatchCaseSensitive,
        rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 2);
    XQ_EQ_I64(rowsOut[0], 1);
    XQ_EQ_I64(rowsOut[1], 3);

    /* RE("^A.*") + CS ⇒ 仅 Alpha（大小写敏感位映射到 PatternOption）。 */
    n = XAbstractItemModel_match(
        m, 0, 0, 0, "^A.*",
        XMatchFlag_MatchRegularExpression | XMatchFlag_MatchCaseSensitive,
        rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 0);

    /* 无效 pattern ⇒ 0 条（Qt：contains 对无效 QRegularExpression 恒 false；
       不得退化成子串匹配）。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "[", XMatchFlag_MatchRegularExpression,
                  rowsOut, colsOut, 8), 0);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "[",
                  XMatchFlag_MatchRegularExpression |
                      XMatchFlag_MatchCaseSensitive,
                  rowsOut, colsOut, 8), 0);

    /* 空 pattern ⇒ 部分匹配空串 ⇒ 全部 4 个非空单元格命中。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "", XMatchFlag_MatchRegularExpression,
                  rowsOut, colsOut, 8), 4);
#else
    /* 裁剪构建：保持「不降级子串」旧口径。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "^a.*", XMatchFlag_MatchRegularExpression,
                  rowsOut, colsOut, 8), 0);
#endif
    XClassDelete(m);
}

/* ==================== ② 通配分支 ==================== */

/** @brief MatchWildcard：`*`/`?`、`\*` 字面反斜杠、`[]` 字符类、
 *         正则元字符转义、空模式与无效模式。 */
XQ_TEST(XModelMatch, wildcardBranch)
{
    /* 第 6 行不设置 ⇒ 无效单元格（Qt 的无效 QVariant → 空串）。 */
    static const char* const texts[] = { "abc", "ac", "axc", "ABC",
                                         "a\\bc", "a.c", NULL };
    XAbstractItemModel* m = xqMm_makeColumn(texts, 7);
    int rowsOut[8];
    int colsOut[8];
    int n;
    XQ_REQUIRE(m != NULL);
#if XRegularExpression_ON
    /* WC("a*c")：完整锚定（a 开头 c 结尾）。"a\bc"/"a.c" 中间任意字符
       亦命中；"ABC" 缺省不区分大小写命中。空单元格不命中。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "a*c",
                                 XMatchFlag_MatchWildcard,
                                 rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 6);
    XQ_EQ_I64(rowsOut[0], 0);
    XQ_EQ_I64(rowsOut[5], 5);

    /* +CS ⇒ 排除 "ABC"。 */
    n = XAbstractItemModel_match(
        m, 0, 0, 0, "a*c",
        XMatchFlag_MatchWildcard | XMatchFlag_MatchCaseSensitive,
        rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 5);

    /* WC("a?c")：`?` 恰好一个字符 ⇒ abc/axc/ABC/a.c（a\bc 有 4 字符）。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "a?c", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 4);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "a?c",
                  XMatchFlag_MatchWildcard | XMatchFlag_MatchCaseSensitive,
                  rowsOut, colsOut, 8), 3);

    /* [] 是字符类（Qt 6.8 qregularexpression.cpp:2000-2023 原文；
       若按字面方括号处理则此处应为 0，实测 2——abc 与大小写不敏感的 ABC）。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "a[bc]c",
                                 XMatchFlag_MatchWildcard,
                                 rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 2);
    XQ_EQ_I64(rowsOut[0], 0);
    XQ_EQ_I64(rowsOut[1], 3);
    /* [!...] 取反字符类：axc、a.c 命中；ABC 的 B(=b) 被排除。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "a[!b]c", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 2);

    /* 转义：Qt 的通配里 `\` 不是转义符（字面反斜杠 + `*` 仍是通配）。
       WC("a\*c") 仅命中 "a\bc"，不命中 "abc"。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "a\\*c",
                                 XMatchFlag_MatchWildcard,
                                 rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 4);
    /* 正则元字符 `.` 在转换时被转义 ⇒ 只命中字面 "a.c"。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "a.c",
                                 XMatchFlag_MatchWildcard,
                                 rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 5);

    /* 无效 pattern（转换后 `\A(?:[)\z`）⇒ 0 条。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "[", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 0);
    /* 空模式全锚定 ⇒ 只命中空串（唯一无效单元格）。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 1);
    XQ_EQ_I64(rowsOut[0], 6);
    /* WC("*") ⇒ 一律命中（含空串）。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "*", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 7);
#else
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "a*c", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 0);
#endif
    XClassDelete(m);
}

/* ==================== ③ 大小写敏感位两态 ==================== */

/** @brief 同一 pattern：缺省不区分 vs MatchCaseSensitive 区分（正则+通配）。 */
XQ_TEST(XModelMatch, caseSensitiveBit)
{
    static const char* const texts[] = { "Alpha", "alpha", "ALPHA" };
    XAbstractItemModel* m = xqMm_makeColumn(texts, 3);
    int rowsOut[8];
    int colsOut[8];
    XQ_REQUIRE(m != NULL);
#if XRegularExpression_ON
    /* RE("^Alpha$")：缺省 3 条；+CS 仅 "Alpha"。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "^Alpha$", XMatchFlag_MatchRegularExpression,
                  rowsOut, colsOut, 8), 3);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "^Alpha$",
                  XMatchFlag_MatchRegularExpression |
                      XMatchFlag_MatchCaseSensitive,
                  rowsOut, colsOut, 8), 1);
    XQ_EQ_I64(rowsOut[0], 0);

    /* WC("Alpha")：缺省 3 条；+CS 仅 "Alpha"（通配同样受该位控制）。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "Alpha", XMatchFlag_MatchWildcard,
                  rowsOut, colsOut, 8), 3);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "Alpha",
                  XMatchFlag_MatchWildcard | XMatchFlag_MatchCaseSensitive,
                  rowsOut, colsOut, 8), 1);
    XQ_EQ_I64(rowsOut[0], 0);
#else
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "^Alpha$", XMatchFlag_MatchRegularExpression,
                  rowsOut, colsOut, 8), 0);
#endif
    XClassDelete(m);
}

/* ==================== ④ startRow/startCol/wrap/maxHits 与子串分支一致 ==================== */

/** @brief 正则/通配与既有 MatchContains 分支逐项同口径（同 fixtures、
 *         同 flags 组合下命中数/行号/列号完全相同）。 */
XQ_TEST(XModelMatch, traversalParity)
{
    XAbstractItemModel* m = xqMm_makeGrid2x2();
    int reRows[8];
    int reCols[8];
    int subRows[8];
    int subCols[8];
    int nRe;
    int nSub;
    int i;
    XQ_REQUIRE(m != NULL);
#if XRegularExpression_ON
    /* (a) 起点 (0,0)：RE("Alph") = Contains("Alph") = 2（Alpha/alphabet）。 */
    nRe = XAbstractItemModel_match(m, 0, 0, 0, "Alph",
                                   XMatchFlag_MatchRegularExpression,
                                   reRows, reCols, 8);
    nSub = XAbstractItemModel_match(m, 0, 0, 0, "Alph",
                                    XMatchFlag_MatchContains,
                                    subRows, subCols, 8);
    XQ_EQ_I64(nRe, 2);
    XQ_EQ_I64(nRe, nSub);
    for (i = 0; i < nRe; ++i) {
        XQ_EQ_I64(reRows[i], subRows[i]);
        XQ_EQ_I64(reCols[i], subCols[i]);
    }

    /* (b) startRow=1 不回绕：只剩 alphabet。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 1, 0, 0, "Alph", XMatchFlag_MatchRegularExpression,
                  reRows, reCols, 8), 1);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 1, 0, 0, "Alph", XMatchFlag_MatchContains,
                  subRows, subCols, 8), 1);

    /* (c) startRow=1 + MatchWrap：顺序 [1,0]（先尾后头），与子串分支同序。 */
    nRe = XAbstractItemModel_match(
        m, 1, 0, 0, "Alph",
        XMatchFlag_MatchRegularExpression | XMatchFlag_MatchWrap,
        reRows, reCols, 8);
    nSub = XAbstractItemModel_match(
        m, 1, 0, 0, "Alph", XMatchFlag_MatchContains | XMatchFlag_MatchWrap,
        subRows, subCols, 8);
    XQ_EQ_I64(nRe, 2);
    XQ_EQ_I64(nRe, nSub);
    XQ_EQ_I64(reRows[0], 1);
    XQ_EQ_I64(reRows[1], 0);
    XQ_EQ_I64(reRows[0], subRows[0]);
    XQ_EQ_I64(reRows[1], subRows[1]);

    /* (d) startCol=1：只扫列 1（beta 命中 "be"、Gamma 不命中）。 */
    nRe = XAbstractItemModel_match(m, 0, 1, 0, "be",
                                   XMatchFlag_MatchRegularExpression,
                                   reRows, reCols, 8);
    nSub = XAbstractItemModel_match(m, 0, 1, 0, "be",
                                    XMatchFlag_MatchContains,
                                    subRows, subCols, 8);
    XQ_EQ_I64(nRe, 1);
    XQ_EQ_I64(nRe, nSub);
    XQ_EQ_I64(reRows[0], 0);
    XQ_EQ_I64(reCols[0], 1);
    /* 列 1 从行 1 起不回绕 ⇒ 0 条；带 MatchWrap 回到行 0。 */
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 1, 1, 0, "be", XMatchFlag_MatchRegularExpression,
                  reRows, reCols, 8), 0);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 1, 1, 0, "be", XMatchFlag_MatchContains,
                  subRows, subCols, 8), 0);

    /* (e) 通配 + wrap：WC("Alph*") 与 RE("^Alph") 同口径（顺序 [1,0]）。 */
    nRe = XAbstractItemModel_match(
        m, 1, 0, 0, "^Alph",
        XMatchFlag_MatchRegularExpression | XMatchFlag_MatchWrap,
        reRows, reCols, 8);
    nSub = XAbstractItemModel_match(
        m, 1, 0, 0, "Alph*", XMatchFlag_MatchWildcard | XMatchFlag_MatchWrap,
        subRows, subCols, 8);
    XQ_EQ_I64(nRe, 2);
    XQ_EQ_I64(nRe, nSub);
    XQ_EQ_I64(reRows[0], 1);
    XQ_EQ_I64(reRows[1], 0);
    XQ_EQ_I64(reRows[0], subRows[0]);
    XQ_EQ_I64(reRows[1], subRows[1]);

    /* (f) maxHits=1：返回命中总数（可能大于容量），只写首条，
       不越写调用方数组——与子串分支逐位一致。 */
    {
        int r1[2] = { -7, -7 };
        int c1[2] = { -7, -7 };
        int r2[2] = { -7, -7 };
        int c2[2] = { -7, -7 };
        nRe = XAbstractItemModel_match(
            m, 0, 0, 0, "a", XMatchFlag_MatchRegularExpression,
            r1, c1, 1);
        nSub = XAbstractItemModel_match(
            m, 0, 0, 0, "a", XMatchFlag_MatchContains, r2, c2, 1);
        XQ_EQ_I64(nRe, 2);
        XQ_EQ_I64(nRe, nSub);
        XQ_EQ_I64(r1[0], 0);
        XQ_EQ_I64(c1[0], 0);
        XQ_EQ_I64(r1[0], r2[0]);
        XQ_EQ_I64(c1[0], c2[0]);
        XQ_EQ_I64(r1[1], -7); /* 容量外未写。 */
        XQ_EQ_I64(c1[1], -7);
    }

    /* (g) maxHits=0 + 输出 NULL：只统计，与子串分支同样返回总数。 */
    nRe = XAbstractItemModel_match(m, 0, 0, 0, "a",
                                   XMatchFlag_MatchRegularExpression,
                                   NULL, NULL, 0);
    nSub = XAbstractItemModel_match(m, 0, 0, 0, "a",
                                    XMatchFlag_MatchContains, NULL, NULL, 0);
    XQ_EQ_I64(nRe, 2);
    XQ_EQ_I64(nRe, nSub);
#else
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "Alph", XMatchFlag_MatchRegularExpression,
                  reRows, reCols, 8), 0);
    XQ_EQ_I64(XAbstractItemModel_match(
                  m, 0, 0, 0, "Alph*", XMatchFlag_MatchWildcard,
                  reRows, reCols, 8), 0);
#endif
    XClassDelete(m);
}

/* ==================== ④b 逐角色匹配（GAP-05 收尾批 2026-11-24） ==================== */

/** @brief match 任意角色经 dataRole 取数：写过的角色可匹配、未写角色
 *         等价无效值（空单元格口径）；Display/Edit 主通道行为不变。
 *         （终审低危②的回归锁：XAbstractItemModel_match 不再对非
 *         Display/Edit 角色硬性返回 0 条。） */
XQ_TEST(XModelMatch, perRoleData)
{
    static const char* const texts[] = { "Alpha", "beta", "alphabet",
                                         "Gamma" };
    XAbstractItemModel* m = xqMm_makeColumn(texts, 4);
    int rowsOut[8];
    int colsOut[8];
    int n;
    XQ_REQUIRE(m != NULL);

    /* (a) Display/Edit 回归：dataRole 对 0/2 走同一 m_cells 主通道，
       旧硬门口径的行为保持不变（选夹具内唯一的 "Gamma" 避开
       "alphabet" 含 "alpha" 的大小写不敏感子串）。 */
    n = XAbstractItemModel_match(m, 0, 0, 0, "Gamma",
                                 XMatchFlag_MatchContains, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 3);
    n = XAbstractItemModel_match(m, 0, 0, 2, "beta",
                                 XMatchFlag_MatchExactly, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 1);

    /* (b) 写 role=5 到 (0,0)="Zeta"、(2,0)="zeta!"：Contains 只命中写入
       格（缺省不区分大小写）；Exactly 区分大小写；Display 文本不串味
       进 role=5 通道。 */
    xqMm_writeRole(m, 0, 5, "Zeta");
    xqMm_writeRole(m, 2, 5, "zeta!");
    n = XAbstractItemModel_match(m, 0, 0, 5, "zeta",
                                 XMatchFlag_MatchContains, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 2);
    XQ_EQ_I64(rowsOut[0], 0);
    XQ_EQ_I64(rowsOut[1], 2);
    n = XAbstractItemModel_match(m, 0, 0, 5, "Zeta",
                                 XMatchFlag_MatchExactly, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 1);
    XQ_EQ_I64(rowsOut[0], 0);
    n = XAbstractItemModel_match(m, 0, 0, 5, "Alpha",
                                 XMatchFlag_MatchContains, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 0);

    /* (c) 未写角色（role=6 全空）＝无效值口径：Exactly 空 needle 不命中
       （无效 QVariant ≠ 空串）；非 Exactly 空 needle 全命中（Qt 无效值
       toString()==""，contains("") 为真——与 NULL 单元格既有分支同款）。 */
    n = XAbstractItemModel_match(m, 0, 0, 6, "",
                                 XMatchFlag_MatchExactly, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 0);
    n = XAbstractItemModel_match(m, 0, 0, 6, "",
                                 XMatchFlag_MatchContains, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 4);

    /* (d) start=(2,0) + wrap：role=5 通道同序扫（先尾后头 [2,0]）。 */
    n = XAbstractItemModel_match(
        m, 2, 0, 5, "zeta",
        XMatchFlag_MatchContains | XMatchFlag_MatchWrap, rowsOut, colsOut, 8);
    XQ_EQ_I64(n, 2);
    XQ_EQ_I64(rowsOut[0], 2);
    XQ_EQ_I64(rowsOut[1], 0);

    XClassDelete(m);
}

/* ==================== ⑤ 反复 match 堆计数（配合 --leak-tolerance=0） ==================== */

/** @brief 200 轮正则/通配/无效 pattern 反复匹配：堆在用字节零增长。
 *  @details 每轮都新建并销毁 XRegularExpression（含 PCRE2 编译产物）与
 *           每个单元格的匹配对象；任何一处漏删都会线性累积。先跑 3 轮
 *           预热（让引擎惰性分配/代码缓存落定），再取基线。 */
XQ_TEST(XModelMatch, repeatedMatchNoLeak)
{
#if XRegularExpression_ON
    static const char* const texts[] = { "abc", "ac", "axc", "ABC",
                                         "a\\bc", "a.c", NULL };
    XAbstractItemModel* m = xqMm_makeColumn(texts, 7);
    int rowsOut[8];
    int colsOut[8];
    size_t before;
    size_t after;
    int i;
    XQ_REQUIRE(m != NULL);

    for (i = 0; i < 3; ++i) {
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "^a.*c$", XMatchFlag_MatchRegularExpression,
                      rowsOut, colsOut, 8), 6);
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "a*c", XMatchFlag_MatchWildcard,
                      rowsOut, colsOut, 8), 6);
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "[", XMatchFlag_MatchRegularExpression,
                      rowsOut, colsOut, 8), 0);
    }

    before = xqMm_memNow();
    for (i = 0; i < 200; ++i) {
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "^a.*c$", XMatchFlag_MatchRegularExpression,
                      rowsOut, colsOut, 8), 6);
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "a*c", XMatchFlag_MatchWildcard,
                      rowsOut, colsOut, 8), 6);
        XQ_EQ_I64(XAbstractItemModel_match(
                      m, 0, 0, 0, "[", XMatchFlag_MatchWildcard,
                      rowsOut, colsOut, 8), 0);
    }
    after = xqMm_memNow();
    XQ_EQ_SIZE(after, before);
    XClassDelete(m);
#endif
}

#endif /* XGUI_ON && XWIDGET_ON && XTABLEWIDGET_ON */
