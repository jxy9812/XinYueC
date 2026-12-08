/**
 * @file       XTextTableModelAlignTest.c
 * @brief      可编辑表格容器模型 × Qt 6.8 QTextTable/QTextTableCell 对齐契约
 *             测试（§B3 阶段 1）。
 * @details    对齐依据（Qt 6.8.3 原文行号 + 本机 Qt 6.8.0 offscreen 探针
 *             /tmp/tblprobe/probe.cpp、probe2.cpp、probe3.cpp、probe4.cpp）：
 *             - ①落盘形态（qtexttable.cpp:289-338 createTable +
 *               qtextcursor.cpp:2148-2158 insertTable）：空文档 insertTable(2,3)
 *               ⇒ blocks=8（前导空块 + 6 单元格块 + 尾随空块）、
 *               toPlainText=«\n\n\n\n\n\n\n»、单元格 firstPosition=1..6；
 *               在 "hello" 的 pos=p 处插入 ⇒ 前块 + 单元格块 + 尾块（探针
 *               at0/mid3/atEnd/insert-at-boundary）。
 *             - ②逐格文本：探针 2×3 填 r0c0…r1c2 后 toPlainText=
 *               «\nr0c0\nr0c1\nr0c2\nr1c0\nr1c1\nr1c2\n»（单元格之间是
 *               '\n' = U+2029 块分隔符的 toPlainText 形态）。
 *             - ③行列增删（qtexttable.cpp:638-703 insertRows /:704-804
 *               insertColumns）：探针 2×2 插 1 行于 pos=1 ⇒ 新行空块落在旧
 *               第 1 行前（plain «\nr0c0\nr0c1\n\n\nr1c0\nr1c1\n»）；
 *               插 1 列于 pos=1 ⇒ 每行在旧列 1 前插一格。
 *             - ④删行列/删表（:828-889 removeRows /:890-963 removeColumns）：
 *               删全部行/列 ⇒ 整帧删除，探针空文档删表后 blocks=1、plain «»；
 *               "hello" 中部删表后单块 «hello»（表前后块合并）；局部删行/列
 *               只删对应块（不合并）。
 *             - ⑤越界安全：无效表/行列一律安全值（Qt 返回无效
 *               QTextTableCell / 0 行 0 列；本层用 NULL/-1/0/false）。
 *             - ⑥一步撤销：每个改结构的调用恰好占一步撤销（快照制：文本 +
 *               表格载荷 xtd_tablesSerialize/xtd_tablesRestore 同步回放）；
 *               undo 后结构/文本同时复原，redo 对称。
 *             - ⑦Markdown 表格注册容器（qtextmarkdownimporter.cpp:292-296）：
 *               GFM 表解析后 tableCount=1/行列/单元格文本与 B2 探针逐字节，
 *               且**渲染像素与容器手工构建的同构表逐像素一致**（B3 渲染改为
 *               容器行列聚合的回归锁）；B2 的网格精确色/墨迹断言继续成立。
 *             - ⑧Tab 导航：XTextEdit 以事件过滤器把 Tab/Shift+Tab 接到
 *               XTextCursor::NextCell/PreviousCell（qtextcursor.cpp:558-597
 *               的落点语义：目标格 firstPosition；末格/首格边界不动）。
 *               Qt 6.8 的 QTextEdit 本身未接线（qwidgettextcontrol.cpp:
 *               339-356 的 gotoNextTableCell 是死代码），任务书明确要求
 *               格间 Tab 移动 ⇒ 本层接线并在头注释登记该偏差。
 *             - ⑨泄漏门：运行器 --leak-tolerance=0 零容忍；本用例另跑
 *               克隆/循环建删（清理路径全覆盖）。
 *             - ⑩既有套件全绿（XTextDocument/XTextEdit/XTextCursor/
 *               XMarkdown 系 / XPlainTextEdit 过滤跑，见交付说明）。
 *             - **第二轮复核回归锁**：holeRowRemovalKeepsTrailingText（①空槽
 *               行删除不得越界吞表后块）、holeColumnRemovalKeepsOtherCells
 *               （②空槽列删除不得越界）、cellSplitRefusedInsideEditBlock
 *               （③编辑块内（选区内回车/多行插入）也拒绝拆单元格块）、
 *               cursorRowMoveLanding（④PreviousRow 落上一行**末格**、NextRow
 *               落下一行首格，Qt 探针 (2,1)→(1,2)/(1,1)→(2,0)）、
 *               longMarkdownTableSurvivesUndo（⑤70 行 Markdown 表单表 +
 *               setTableFormat/undo 不丢表）、resizeFailsAtomicallyOverBudget
 *               （⑥块预算不足时 resize 整体拒绝且文档不变）、
 *               tabRequiresSyncedDocument（⑧编辑缓冲与文档全文不等时 Tab 安全
 *               回落，不按过期文档跳错格）。
 * @note       只依赖公共 API；C99；无独立 main（经 xq_align.h 自注册）。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "xq_align.h"
#include "XGuiConfig.h" /* 开关头先于门控包含：关断档也必须能干净编译。 */

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XTextDocument.h"
#include "XTextCursor.h"
#include "XTextEdit.h"
#include "XMarkdownParser.h"
#include "XWidget.h"
#include "XFont.h"
#include "XImage.h"
#include "XEvent.h"
#include "XCoreApplication.h"
#include "XStringUtils.h"
#include "XMemory.h"

/** @brief 断言纯文本与 Qt 探针逐字节一致（失败打印原文转义）。 */
static void xtm_expectPlain(XTextDocument* doc, const char* expect,
                            const char* what)
{
    char* got = doc ? XTextDocument_toPlainText(doc) : NULL;
    xq_check_impl(got != NULL && XStrcmp(got, expect) == 0, "toPlainText",
                  __FILE__, __LINE__, "%s：toPlainText=«%s» 期望 «%s»", what,
                  got ? got : "(null)", expect);
    if (got) XFree_System(got);
}

/** @brief 块文本字节长（公开结构直读：XTDBlock/XTDFragment 在公共头平铺）。 */
static int xtm_blockTextLen(const XTDBlock* blk)
{
    int j;
    int total = 0;
    if (!blk) return 0;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const char* t = blk->fragments[j].text
                            ? XString_toUtf8(blk->fragments[j].text)
                            : NULL;
        total += (int)(t ? XStrlen(t) : 0);
    }
    return total;
}

/** @brief 块 bi 的文档起始位置（Σ_{i<bi}(块文本+1)，与文档内部同口径）。 */
static int xtm_blockStart(const XTextDocument* doc, int bi)
{
    int i;
    int pos = 0;
    if (!doc || !doc->m_blocks || bi <= 0) return 0;
    for (i = 0; i < bi && i < doc->m_blockCount; ++i)
        pos += xtm_blockTextLen(&doc->m_blocks[i]) + 1;
    return pos;
}

/** @brief 断言单元格文本。 */
static void xtm_expectCellText(const XTextDocument* doc, int tableIndex,
                               int row, int column, const char* expect,
                               const char* what)
{
    char* got = XTextDocument_tableCellText(doc, tableIndex, row, column);
    xq_check_impl(got != NULL && XStrcmp(got, expect) == 0, "tableCellText",
                  __FILE__, __LINE__, "%s：cell(%d,%d)=«%s» 期望 «%s»", what,
                  row, column, got ? got : "(null)", expect);
    if (got) XFree_System(got);
}

/** @brief 断言单元格承载块下标。 */
static void xtm_expectCellBlock(const XTextDocument* doc, int tableIndex,
                                int row, int column, int expect,
                                const char* what)
{
    int got = XTextDocument_tableCellBlockIndex(doc, tableIndex, row, column);
    xq_check_impl(got == expect, "tableCellBlockIndex", __FILE__, __LINE__,
                  "%s：cell(%d,%d) 块=%d 期望 %d", what, row, column, got,
                  expect);
}

/** @brief 建一张 2×2 表并逐格写 r{row}c{col}（文档位置 0 处插入）。 */
static XTextDocument* xtm_make2x2(void)
{
    XTextDocument* doc = XTextDocument_create();
    int r;
    int c;
    if (!doc) return NULL;
    XTextDocument_setCursorPosition(doc, 0);
    if (XTextDocument_insertTable(doc, 2, 2) != 0) {
        XClassDelete((XClass*)doc);
        return NULL;
    }
    for (r = 0; r < 2; ++r) {
        for (c = 0; c < 2; ++c) {
            char buf[32];
            int bi = XTextDocument_tableCellBlockIndex(doc, 0, r, c);
            XSnprintf(buf, sizeof(buf), "r%dc%d", r, c);
            XTextDocument_addFragment(doc, bi, buf, NULL);
        }
    }
    return doc;
}

/* ==================== ① 容器落盘形态（Qt 探针逐值） ==================== */

XQ_TEST(XTextTableModel, insertTableShape)
{
    XTextDocument* doc = XTextDocument_create();
    int r;
    int c;
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
    XTextDocument_setCursorPosition(doc, 0);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 3), 0);
    /* Qt 探针：blocks=8、chars=8、plain 7 个 '\n'、单元格块 1..6。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8);
    XQ_EQ_I64(XTextDocument_characterCount(doc), 8);
    xtm_expectPlain(doc, "\n\n\n\n\n\n\n", "insertTable(2,3)");
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    {
        int first = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
        int last = XTextDocument_tableCellBlockIndex(doc, 0, 1, 2);
        XQ_EQ_I64(first, 1);
        XQ_EQ_I64(last, 6);
        XQ_EQ_I64(XTextDocument_tableAtPosition(doc, 1), 0);
        XQ_EQ_I64(XTextDocument_tableAtPosition(doc, 0), -1);
    }
    for (r = 0; r < 2; ++r) {
        for (c = 0; c < 3; ++c) {
            int bi = 1 + r * 3 + c;
            xtm_expectCellBlock(doc, 0, r, c, bi, "insertTable");
            XQ_CHECK(XTextDocument_blockIsTableItem(doc, bi));
            XQ_EQ_I64(XTextDocument_blockTableRow(doc, bi), r);
            XQ_EQ_I64(XTextDocument_blockTableCol(doc, bi), c);
        }
    }
    XQ_CHECK(!XTextDocument_blockIsTableItem(doc, 0));
    XQ_CHECK(!XTextDocument_blockIsTableItem(doc, 7));
    {
        int row = -1;
        int col = -1;
        XQ_EQ_I64(XTextDocument_tableAtBlock(doc, 0, &row, &col), -1);
        XQ_EQ_I64(XTextDocument_tableAtBlock(doc, 4, &row, &col), 0);
        XQ_EQ_I64(row, 1);
        XQ_EQ_I64(col, 0);
        XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 1, 0) != NULL);
    }
    /* 光标按 Qt 语义落进首格（qtextcursor.cpp:2151 pos+1）。 */
    XQ_EQ_I64(XTextDocument_cursorPosition(doc), 1);
    XClassDelete((XClass*)doc);
}

/* ==================== ② 逐格文本 + toPlainText（Qt 探针） ==================== */

XQ_TEST(XTextTableModel, cellTextAndPlainText)
{
    XTextDocument* doc = XTextDocument_create();
    int r;
    int c;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setCursorPosition(doc, 0);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 3), 0);
    for (r = 0; r < 2; ++r) {
        for (c = 0; c < 3; ++c) {
            char buf[32];
            int bi = XTextDocument_tableCellBlockIndex(doc, 0, r, c);
            XSnprintf(buf, sizeof(buf), "r%dc%d", r, c);
            XQ_CHECK(XTextDocument_addFragment(doc, bi, buf, NULL) >= 0);
            xtm_expectCellText(doc, 0, r, c, buf, "写入后");
        }
    }
    /* Qt 探针 2×3：«\nr0c0\nr0c1\nr0c2\nr1c0\nr1c1\nr1c2\n» */
    xtm_expectPlain(doc, "\nr0c0\nr0c1\nr0c2\nr1c0\nr1c1\nr1c2\n",
                    "逐格写入");
    XQ_EQ_I64(XTextDocument_characterCount(doc), 32);
    XClassDelete((XClass*)doc);
}

/* ==================== ③ 插行/插列：内容与块索引重映射 ==================== */

XQ_TEST(XTextTableModel, addRowsColumnsBlockRemap)
{
    XTextDocument* doc = xtm_make2x2();
    XQ_REQUIRE(doc != NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "2×2 基线");
    XQ_CHECK(XTextDocument_insertTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8);
    /* Qt 探针：新行空块落在旧第 1 行前。 */
    xtm_expectPlain(doc, "\nr0c0\nr0c1\n\n\nr1c0\nr1c1\n", "插行后");
    xtm_expectCellText(doc, 0, 0, 0, "r0c0", "插行后行0");
    xtm_expectCellText(doc, 0, 0, 1, "r0c1", "插行后行0");
    xtm_expectCellText(doc, 0, 1, 0, "", "插行后新行");
    xtm_expectCellText(doc, 0, 1, 1, "", "插行后新行");
    xtm_expectCellText(doc, 0, 2, 0, "r1c0", "插行后行2");
    xtm_expectCellText(doc, 0, 2, 1, "r1c1", "插行后行2");
    xtm_expectCellBlock(doc, 0, 0, 0, 1, "插行后");
    xtm_expectCellBlock(doc, 0, 0, 1, 2, "插行后");
    xtm_expectCellBlock(doc, 0, 1, 0, 3, "插行后");
    xtm_expectCellBlock(doc, 0, 1, 1, 4, "插行后");
    xtm_expectCellBlock(doc, 0, 2, 0, 5, "插行后");
    xtm_expectCellBlock(doc, 0, 2, 1, 6, "插行后");
    /* 插列：每行在旧列 1 前插一格（Qt 探针口径）。 */
    XQ_CHECK(XTextDocument_insertTableColumns(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 11);
    xtm_expectCellBlock(doc, 0, 0, 0, 1, "插列后");
    xtm_expectCellBlock(doc, 0, 0, 1, 2, "插列后");
    xtm_expectCellBlock(doc, 0, 0, 2, 3, "插列后");
    xtm_expectCellBlock(doc, 0, 1, 0, 4, "插列后");
    xtm_expectCellBlock(doc, 0, 1, 1, 5, "插列后");
    xtm_expectCellBlock(doc, 0, 1, 2, 6, "插列后");
    xtm_expectCellBlock(doc, 0, 2, 0, 7, "插列后");
    xtm_expectCellBlock(doc, 0, 2, 1, 8, "插列后");
    xtm_expectCellBlock(doc, 0, 2, 2, 9, "插列后");
    xtm_expectCellText(doc, 0, 0, 0, "r0c0", "插列后行0");
    xtm_expectCellText(doc, 0, 0, 1, "", "插列后行0");
    xtm_expectCellText(doc, 0, 0, 2, "r0c1", "插列后行0");
    xtm_expectCellText(doc, 0, 2, 0, "r1c0", "插列后行2");
    xtm_expectCellText(doc, 0, 2, 2, "r1c1", "插列后行2");
    /* 镜像位随容器同步（单源）。 */
    XQ_EQ_I64(XTextDocument_blockTableRow(doc, 3), 0);
    XQ_EQ_I64(XTextDocument_blockTableCol(doc, 3), 2);
    XQ_EQ_I64(XTextDocument_blockTableRow(doc, 5), 1);
    XQ_EQ_I64(XTextDocument_blockTableCol(doc, 5), 1);
    /* 删回：先列后行 ⇒ 回到 2×2 与原文。 */
    XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8);
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
    xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "删回 2×2");
    XClassDelete((XClass*)doc);
}

/* ==================== ④ 删行/删列/删表（整帧删除合块） ==================== */

XQ_TEST(XTextTableModel, removeRowsColumnsAndTable)
{
    /* 局部删行：只删对应块（Qt 探针不合并）。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 1, 1));
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\n", "删行1");
        xtm_expectCellText(doc, 0, 0, 0, "r0c0", "删行1");
        XClassDelete((XClass*)doc);
    }
    /* 局部删列。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 1, 1));
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
        xtm_expectPlain(doc, "\nr0c0\nr1c0\n", "删列1");
        xtm_expectCellText(doc, 0, 0, 0, "r0c0", "删列1");
        xtm_expectCellText(doc, 0, 1, 0, "r1c0", "删列1");
        XClassDelete((XClass*)doc);
    }
    /* 删全部行 ≡ 删表：空文档里 ⇒ blocks=1、plain «»（Qt 探针）。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_removeTable(doc, 0));
        XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
        xtm_expectPlain(doc, "", "删表（空文档）");
        XQ_CHECK(XTextDocument_cursorPosition(doc) <=
                 XTextDocument_characterCount(doc) - 1);
        XClassDelete((XClass*)doc);
    }
    /* 文本中部的表删除 ⇒ 表前后块合并（Qt 探针 "hello" 中部删表 ⇒ 单块）。 */
    {
        XTextDocument* doc = XTextDocument_create();
        XQ_REQUIRE(doc != NULL);
        XTextDocument_setPlainText(doc, "hello");
        XTextDocument_setCursorPosition(doc, 2);
        XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 2), 0);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
        {
            int bi = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
            XTextDocument_addFragment(doc, bi, "X", NULL);
        }
        xtm_expectPlain(doc, "he\nX\n\n\n\nllo", "中部表");
        XQ_CHECK(XTextDocument_removeTable(doc, 0));
        XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
        xtm_expectPlain(doc, "hello", "中部删表");
        XClassDelete((XClass*)doc);
    }
    /* removeTableRows(0, rows) 走整表删除（Qt qtexttable.cpp:858-864）。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 0, 2));
        XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
        XClassDelete((XClass*)doc);
    }
}

/* ==================== ⑤ 越界/非法入参安全 ==================== */

XQ_TEST(XTextTableModel, boundsSafety)
{
    XTextDocument* doc = XTextDocument_create();
    char* text;
    XTDTableFormat fmt;
    XQ_REQUIRE(doc != NULL);
    /* 空文档：所有查询安全值。 */
    XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
    XQ_CHECK(XTextDocument_tableAt(doc, 0) == NULL);
    XQ_CHECK(XTextDocument_tableAt_const(doc, -1) == NULL);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 0);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 99), 0);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 0, 0) == NULL);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 0, 0), -1);
    text = XTextDocument_tableCellText(doc, 0, 0, 0);
    XQ_CHECK(text != NULL && text[0] == '\0');
    if (text) XFree_System(text);
    XQ_EQ_I64(XTextDocument_tableAtPosition(doc, 0), -1);
    XQ_EQ_I64(XTextDocument_tableAtBlock(doc, 0, NULL, NULL), -1);
    XQ_CHECK(!XTextDocument_tableFormat(doc, 0, &fmt));
    XQ_CHECK(!XTextDocument_setTableFormat(doc, 0, &fmt));
    /* 非法建表：不改文档。 */
    XQ_EQ_I64(XTextDocument_insertTable(doc, 0, 3), -1);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 3, 0), -1);
    XQ_EQ_I64(XTextDocument_insertTable(doc, -1, 3), -1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 64, 64), -1); /* 块预算 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
    XQ_REQUIRE(XTextDocument_insertTable(doc, 2, 2) == 0);
    /* 结构操作非法入参。 */
    XQ_CHECK(!XTextDocument_insertTableRows(doc, 0, 0, 0));
    XQ_CHECK(!XTextDocument_insertTableRows(doc, 5, 0, 1));
    XQ_CHECK(!XTextDocument_insertTableRows(doc, 0, 0, -1));
    XQ_CHECK(!XTextDocument_insertTableColumns(doc, 0, 0, 0));
    XQ_CHECK(!XTextDocument_insertTableColumns(doc, 9, 0, 1));
    XQ_CHECK(!XTextDocument_removeTableRows(doc, 0, 99, 1));
    XQ_CHECK(!XTextDocument_removeTableRows(doc, 0, -1, 1));
    XQ_CHECK(!XTextDocument_removeTableColumns(doc, 0, 99, 1));
    XQ_CHECK(!XTextDocument_removeTableColumns(doc, 0, 0, 0));
    XQ_CHECK(!XTextDocument_removeTable(doc, 3));
    XQ_CHECK(!XTextDocument_resizeTable(doc, 0, 0, 2));
    XQ_CHECK(!XTextDocument_setTableFormat(doc, 0, NULL));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    /* 表格嵌套拒绝：插入点落在单元格块内。 */
    {
        int cellPos = 1;
        XQ_EQ_I64(XTextDocument_insertTableAt(doc, cellPos, 1, 1), -1);
        XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    }
    /* 越界单元格查询。 */
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, -1, 0) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 2, 0) == NULL);
    XQ_CHECK(XTextDocument_tableCellAt(doc, 0, 0, 2) == NULL);
    XClassDelete((XClass*)doc);
}

/* ==================== ⑥ 每个结构操作恰好一步撤销（结构+文本复原） ====== */

/** @brief 清空撤销/重做栈，使下一个操作从「一步」起算。 */
static void xtm_resetUndo(XTextDocument* doc)
{
    XTextDocument_clearUndoRedoStacks(doc, (int)XTDStacks_UndoAndRedoStacks);
    XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 0);
    XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
}

XQ_TEST(XTextTableModel, oneStepUndoPerStructureOp)
{
    /* 插表：一步撤销回空文档，redo 复原结构与文本。 */
    {
        XTextDocument* doc = XTextDocument_create();
        XQ_REQUIRE(doc != NULL);
        XTextDocument_setCursorPosition(doc, 0);
        XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 2), 0);
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        {
            int bi = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
            XTextDocument_addFragment(doc, bi, "zz", NULL);
        }
        xtm_resetUndo(doc);
        XQ_EQ_I64(XTextDocument_insertTableRows(doc, 0, 1, 1), 1);
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
        xtm_expectCellText(doc, 0, 1, 1, "zz", "插行 undo");
        /* Qt 保守口径：undo 一步后 qMax(size-undoState-1,0)==0
         * （qtextdocument_p.h:186；isRedoAvailable() 仍 true）。 */
        XQ_EQ_I64(XTextDocument_availableRedoSteps(doc), 0);
        XTextDocument_redo(doc);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XClassDelete((XClass*)doc);
    }
    /* 插列。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_insertTableColumns(doc, 0, 0, 1));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 6);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "插列 undo");
        XTextDocument_redo(doc);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
        XClassDelete((XClass*)doc);
    }
    /* 删行 / 删列。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 0, 1));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "删行 undo");
        XClassDelete((XClass*)doc);
    }
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 0, 1));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "删列 undo");
        XClassDelete((XClass*)doc);
    }
    /* 删表。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_removeTable(doc, 0));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
        XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "删表 undo");
        XTextDocument_redo(doc);
        XQ_EQ_I64(XTextDocument_tableCount(doc), 0);
        XClassDelete((XClass*)doc);
    }
    /* 表格格式：一步撤销，undo 回缺省。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XTDTableFormat fmt;
        XQ_REQUIRE(doc != NULL);
        XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
        XQ_EQ_I64(fmt.border, 1);
        XQ_EQ_I64(fmt.cellSpacing, 0);
        XQ_EQ_I64(fmt.cellPadding, 4);
        XQ_EQ_I64(fmt.alignment, (int)XTDAlignment_Left);
        fmt.border = 3;
        fmt.cellPadding = 8;
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
        XQ_EQ_I64(fmt.border, 3);
        XTextDocument_undo(doc);
        XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
        XQ_EQ_I64(fmt.border, 1);
        XQ_EQ_I64(fmt.cellPadding, 4);
        XClassDelete((XClass*)doc);
    }
    /* resize：整体一步撤销（Qt resize 先列后行并包编辑块）。 */
    {
        XTextDocument* doc = xtm_make2x2();
        XQ_REQUIRE(doc != NULL);
        xtm_resetUndo(doc);
        XQ_CHECK(XTextDocument_resizeTable(doc, 0, 3, 4));
        XQ_EQ_I64(XTextDocument_availableUndoSteps(doc), 1);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 3);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 4);
        XTextDocument_undo(doc);
        XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
        XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
        xtm_expectPlain(doc, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "resize undo");
        XClassDelete((XClass*)doc);
    }
}

/* ==================== ⑦ Markdown 表格注册容器 + 渲染像素锁 ============== */

/** @brief 离屏渲染并统计精确网格色/墨迹像素数。 */
static void xtm_countPixels(XTextEdit* te, int* gray, int* ink)
{
    XImage* img = XWidget_grab((XWidget*)te);
    int iw;
    int ih;
    int x;
    int y;
    *gray = 0;
    *ink = 0;
    if (!img) return;
    iw = XImage_width(img);
    ih = XImage_height(img);
    for (y = 0; y < ih; ++y) {
        for (x = 0; x < iw; ++x) {
            uint32_t p = XImage_pixel(img, x, y);
            if (p == 0xFFFFFFFFu) continue;
            ++(*ink);
            if (p == 0xFFB0B0B0u) ++(*gray);
        }
    }
    XClassDelete((XClass*)img);
}

/** @brief 建一个与 Markdown 2×3 探针同构的手工容器表（容器聚合对照）。 */
static XTextEdit* xtm_makeManualTableEdit(void)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    static const char* body[3] = { "a", "b", "c" };
    static const char* row2[3] = { "1", "22", "333" };
    int align[3];
    int c;
    if (!te) return NULL;
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit(&f);
    }
    XWidget_resize((XWidget*)te, 420, 160);
    doc = XTextEdit_document(te);
    if (!doc) {
        XClassDelete((XClass*)te);
        return NULL;
    }
    XTextDocument_setCursorPosition(doc, 0);
    if (XTextDocument_insertTable(doc, 2, 3) != 0) {
        XClassDelete((XClass*)te);
        return NULL;
    }
    align[0] = (int)XTDAlignment_Left;
    align[1] = (int)XTDAlignment_HCenter;
    align[2] = (int)XTDAlignment_Right;
    for (c = 0; c < 3; ++c) {
        int header = XTextDocument_tableCellBlockIndex(doc, 0, 0, c);
        int body1 = XTextDocument_tableCellBlockIndex(doc, 0, 1, c);
        XTextDocument_addFragment(doc, header, body[c], NULL);
        XTextDocument_addFragment(doc, body1, row2[c], NULL);
        XTextDocument_setBlockBold(doc, header, true);
        XTextDocument_setBlockAlignment(doc, header, (int)XTDAlignment_Left);
        XTextDocument_setBlockAlignment(doc, body1, align[c]);
    }
    XTextEdit_setRichPreview(te, true);
    return te;
}

XQ_TEST(XTextTableModel, markdownRegistersContainerAndRender)
{
    static const char* md =
        "| a | b | c |\n"
        "|:--|:-:|--:|\n"
        "| 1 | 22 | 333 |\n";
    XTextDocument* doc = XTextDocument_create();
    XTextEdit* te;
    XTextEdit* te2;
    XImage* img;
    XImage* img2;
    int gray = 0;
    int ink = 0;
    int iw;
    int ih;
    int x;
    int y;
    int same = 1;
    XQ_REQUIRE(doc != NULL);
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    /* 落盘形态不变（B2 探针）：blocks=8、plain 单元间 '\n'。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8);
    xtm_expectPlain(doc, "\na\nb\nc\n1\n22\n333\n", "Markdown 2×3");
    /* 容器已注册：行列/单元格文本/块索引。 */
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    xtm_expectCellBlock(doc, 0, 0, 0, 1, "md");
    xtm_expectCellBlock(doc, 0, 1, 2, 6, "md");
    xtm_expectCellText(doc, 0, 0, 0, "a", "md");
    xtm_expectCellText(doc, 0, 0, 1, "b", "md");
    xtm_expectCellText(doc, 0, 0, 2, "c", "md");
    xtm_expectCellText(doc, 0, 1, 0, "1", "md");
    xtm_expectCellText(doc, 0, 1, 1, "22", "md");
    xtm_expectCellText(doc, 0, 1, 2, "333", "md");
    XQ_EQ_I64(XTextDocument_tableAtPosition(doc, 1), 0);
    XClassDelete((XClass*)doc);

    /* B2 渲染锁：网格精确色 #B0B0B0 与墨迹仍真实绘制。 */
    te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    {
        XFont f = XWidget_font((XWidget*)te);
        XFont_setPixelSize(&f, 20);
        XWidget_setFont((XWidget*)te, &f);
        XClassDeinit(&f);
    }
    XWidget_resize((XWidget*)te, 420, 160);
    XTextEdit_setMarkdown(te, md);
    XTextEdit_setRichPreview(te, true);
    xtm_countPixels(te, &gray, &ink);
    xq_check_impl(gray > 20, "tableGridPixels", __FILE__, __LINE__,
                  "网格精确色像素=%d（期望 >20）", gray);
    xq_check_impl(ink > 60, "tableTextPixels", __FILE__, __LINE__,
                  "非白像素=%d（期望 >60）", ink);

    /* 像素锁：解析器建表 vs 容器手工建同构表 ⇒ 逐像素一致。 */
    te2 = xtm_makeManualTableEdit();
    XQ_REQUIRE(te2 != NULL);
    img = XWidget_grab((XWidget*)te);
    img2 = XWidget_grab((XWidget*)te2);
    XQ_REQUIRE(img != NULL && img2 != NULL);
    iw = XImage_width(img);
    ih = XImage_height(img);
    if (iw != XImage_width(img2) || ih != XImage_height(img2)) {
        same = 0;
    } else {
        for (y = 0; y < ih && same; ++y) {
            for (x = 0; x < iw; ++x) {
                if (XImage_pixel(img, x, y) != XImage_pixel(img2, x, y)) {
                    same = 0;
                    break;
                }
            }
        }
    }
    xq_check_impl(same, "containerRenderPixels", __FILE__, __LINE__,
                  "Markdown 表与容器手工表渲染像素不一致（%dx%d）", iw, ih);
    XClassDelete((XClass*)img);
    XClassDelete((XClass*)img2);
    XClassDelete((XClass*)te);
    XClassDelete((XClass*)te2);
}

/* ==================== ⑧ XTextEdit Tab / Shift+Tab 单元格导航 ============= */

/** @brief 向控件直发一次按键（经 XCoreApplication_sendEvent ⇒ 事件过滤器生效）。 */
static void xtm_key(XWidget* target, int key, int mods)
{
    XKeyEvent ke;
    if (!target) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    (void)XCoreApplication_sendEvent((XObject*)target, (XEvent*)&ke);
}

XQ_TEST(XTextTableModel, tabNavigatesCells)
{
    static const char* md =
        "| a | b |\n"
        "|---|---|\n"
        "| 1 | 2 |\n";
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XPoint cur;
    XQ_REQUIRE(te != NULL);
    XTextEdit_setMarkdown(te, md);
    /* 2×2 表：块 0 前导空块、1..4 单元格、5 尾块（编辑器行号同块号）。 */
    XQ_EQ_I64(XTextDocument_blockCount(XTextEdit_document(te)), 6);
    XTextEdit_setTextCursor(te, 1, 0); /* 首格 */
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 1);
    XQ_EQ_I64(cur.y, 0);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 2); /* (0,1) 格首 */
    XQ_EQ_I64(cur.y, 0);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 3); /* 行尾折下一行首格 (1,0) */
    xtm_key((XWidget*)te->m_editor, XKey_Backtab,
            (int)XKeyboardModifier_ShiftModifier);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 2); /* Shift+Tab 回 (0,1) */
    xtm_key((XWidget*)te->m_editor, XKey_Backtab,
            (int)XKeyboardModifier_ShiftModifier);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 1); /* 回 (0,0) */
    xtm_key((XWidget*)te->m_editor, XKey_Backtab,
            (int)XKeyboardModifier_ShiftModifier);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 1); /* 首格 Shift+Tab：不动（Qt PreviousCell 边界） */
    XTextEdit_setTextCursor(te, 4, 0); /* 末格 (1,1) */
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 4); /* 末格 Tab：不动（Qt NextCell 边界） */
    /* tabChangesFocus=true ⇒ Tab 归焦点遍历，不做格间导航
       （Qt QTextEdit::focusNextPrevChild，qtextedit.cpp:1708-1712）。 */
    XTextEdit_setTabChangesFocus(te, true);
    XTextEdit_setTextCursor(te, 1, 0);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 1);
    XTextEdit_setTabChangesFocus(te, false);
    /* 无表格 ⇒ 维持原 Tab 行为（编辑器空消费，不插入 '\t'、光标不动）。 */
    XTextEdit_setPlainText(te, "abc");
    XTextEdit_setTextCursor(te, 0, 1);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 0);
    XQ_EQ_I64(cur.y, 1);
    {
        XString* plain = XTextEdit_toPlainText(te);
        const char* utf8 = plain ? XString_toUtf8(plain) : NULL;
        XQ_CHECK(utf8 != NULL && XStrcmp(utf8, "abc") == 0);
        if (plain) XClassDelete((XClass*)plain);
    }
    XClassDelete((XClass*)te);
}

/* ==================== ⑨ 克隆/清空/析构（泄漏门 + 深拷贝） ==================== */

XQ_TEST(XTextTableModel, cloneAndDestroyNoLeak)
{
    XTextDocument* doc = xtm_make2x2();
    XTextDocument* copy;
    int i;
    XQ_REQUIRE(doc != NULL);
    copy = XTextDocument_clone(doc);
    XQ_REQUIRE(copy != NULL);
    XQ_EQ_I64(XTextDocument_tableCount(copy), 1);
    XQ_EQ_I64(XTextDocument_tableRows(copy, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(copy, 0), 2);
    xtm_expectCellText(copy, 0, 1, 1, "r1c1", "clone");
    xtm_expectPlain(copy, "\nr0c0\nr0c1\nr1c0\nr1c1\n", "clone");
    /* 深拷贝隔离：改副本不动原文档。 */
    XQ_CHECK(XTextDocument_insertTableRows(copy, 0, 0, 1));
    XQ_EQ_I64(XTextDocument_tableRows(copy, 0), 3);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XClassDelete((XClass*)copy);
    XClassDelete((XClass*)doc);
    /* 循环建删：容器 cells/表格表/撤销表格载荷的清理通道全覆盖。 */
    for (i = 0; i < 40; ++i) {
        XTextDocument* d = xtm_make2x2();
        if (!d) {
            xq_fail_at(__FILE__, __LINE__, "循环建表失败 i=%d", i);
            break;
        }
        XTextDocument_insertTableRows(d, 0, 1, 1);
        XTextDocument_insertTableColumns(d, 0, 1, 1);
        XTextDocument_undo(d);
        XTextDocument_redo(d);
        XTextDocument_undo(d);
        XTextDocument_removeTableColumns(d, 0, 1, 1);
        XTextDocument_clearUndoRedoStacks(d, (int)XTDStacks_UndoAndRedoStacks);
        XTextDocument_setPlainText(d, "after");
        XQ_EQ_I64(XTextDocument_tableCount(d), 0);
        XTextDocument_clear(d);
        XClassDelete((XClass*)d);
    }
}

/* ==================== 复习 ① 空槽行删除不越界（不吞表后段落） ============ */

XQ_TEST(XTextTableModel, holeRowRemovalKeepsTrailingText)
{
    XTextDocument* doc = XTextDocument_create();
    int b10;
    int b11;
    int b10Len;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "hello");
    XTextDocument_setCursorPosition(doc, 2);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 2), 0);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 6); /* he | 4 格 | llo */
    b10 = XTextDocument_tableCellBlockIndex(doc, 0, 1, 0);
    b11 = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
    XQ_EQ_I64(b10, 3);
    XQ_EQ_I64(b11, 4);
    XTextDocument_addFragment(doc, b10, "A", NULL);
    XTextDocument_addFragment(doc, b11, "B", NULL);
    b10Len = xtm_blockTextLen(XTextDocument_findBlockByNumber(doc, b10));
    /* 跨格删文本使 cell(1,1) 成空槽（cell(1,0) 仍活）：删区间 = 块(1,0)
     * 文本尾起 1 个分隔符 + 块(1,1) 文本；终点落在块(1,1) 内 ⇒ 它作终点
     * 块并入块(1,0) 后删槽。 */
    XQ_CHECK(XTextDocument_removeRange(doc,
                                       xtm_blockStart(doc, b10) + b10Len,
                                       1 + 1) > 0);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 1), -1);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 0), 3);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 5);
    /* 复习 ①：旧实现按 num*cols=2 个连续块删 ⇒ 越过本行吞掉表后 \"llo\"。 */
    XQ_CHECK(XTextDocument_removeTableRows(doc, 0, 1, 1));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    xtm_expectPlain(doc, "he\n\n\nllo", "空槽行删除");
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ② 空槽列删除不越界（不吞他格/表后段落） ======== */

XQ_TEST(XTextTableModel, holeColumnRemovalKeepsOtherCells)
{
    XTextDocument* doc = XTextDocument_create();
    int b11;
    int b12;
    int b11Len;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setPlainText(doc, "hello");
    XTextDocument_setCursorPosition(doc, 2);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 3), 0);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 8); /* he | 6 格 | llo */
    XTextDocument_addFragment(doc, XTextDocument_tableCellBlockIndex(
                                       doc, 0, 1, 0),
                              "10", NULL);
    XTextDocument_addFragment(doc, XTextDocument_tableCellBlockIndex(
                                       doc, 0, 1, 1),
                              "11", NULL);
    b11 = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
    b12 = XTextDocument_tableCellBlockIndex(doc, 0, 1, 2);
    XTextDocument_addFragment(doc, b12, "12", NULL);
    b11Len = xtm_blockTextLen(XTextDocument_findBlockByNumber(doc, b11));
    /* 使 (1,2) 成空槽（保留 (1,1)）：删区间从块(1,1) 文本尾起 1 分隔符 +
     * 块(1,2) 文本，终点落块(1,2) 内 ⇒ 它作终点块删槽。 */
    XQ_CHECK(XTextDocument_removeRange(doc,
                                       xtm_blockStart(doc, b11) + b11Len,
                                       1 + 2) > 0);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 2), -1);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 1, 1), b11);
    /* 删第 1、2 列（(1,1) 活、(1,2) 空槽）：旧实现每行按 num 连续删 ⇒
     * 行1 的删除区间越过表后块 \"llo\"。 */
    XQ_CHECK(XTextDocument_removeTableColumns(doc, 0, 1, 2));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
    xtm_expectCellText(doc, 0, 0, 0, "", "空槽列删除行0");
    xtm_expectCellText(doc, 0, 1, 0, "10", "空槽列删除行1");
    {
        char* plain = XTextDocument_toPlainText(doc);
        XQ_CHECK(plain != NULL && XStrstr(plain, "llo") != NULL);
        if (plain) XFree_System(plain);
    }
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ③ 编辑块内也拒绝拆单元格块 ==================== */

XQ_TEST(XTextTableModel, cellSplitRefusedInsideEditBlock)
{
    XTextDocument* doc = XTextDocument_create();
    XTextCursor cur;
    int bi;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setCursorPosition(doc, 0);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 1, 1), 0);
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 0, 0);
    XQ_EQ_I64(bi, 1);
    XTextDocument_addFragment(doc, bi, "abcdef", NULL);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    /* 选区内 insertBlock：XTextCursor 会先 beginEditBlock（旧放行条件挡不住）。 */
    cur = XTextCursor_make(doc);
    XQ_REQUIRE(!XTextCursor_isNull(&cur));
    XTextCursor_setPosition(&cur, xtm_blockStart(doc, bi) + 2,
                            (int)XTextCursorMode_MoveAnchor);
    XTextCursor_setPosition(&cur, xtm_blockStart(doc, bi) + 4,
                            (int)XTextCursorMode_KeepAnchor);
    XTextCursor_insertBlock(&cur);
    XTextCursor_deinit(&cur);
    /* 拆块被拒 ⇒ 块数不变、无表内游离块；选区删除照常（Qt 的 remove 先执行）。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 0, 0), 1);
    xtm_expectCellText(doc, 0, 0, 0, "abef", "编辑块内拆格被拒");
    xtm_expectPlain(doc, "\nabef\n", "编辑块内拆格被拒");
    /* 多行插入（含 '\\n'）在单元格内不拆块（分隔符丢弃，文本合并）。 */
    XQ_CHECK(XTextDocument_insertTextAt(doc, xtm_blockStart(doc, bi) + 4,
                                        "\nZ") >= 0);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 3);
    XQ_EQ_I64(XTextDocument_tableCellBlockIndex(doc, 0, 0, 0), 1);
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ④ 行移动落点（Qt 探针） ==================== */

XQ_TEST(XTextTableModel, cursorRowMoveLanding)
{
    XTextDocument* doc = XTextDocument_create();
    XTextCursor cur;
    int bi;
    int r;
    int c;
    XQ_REQUIRE(doc != NULL);
    XTextDocument_setCursorPosition(doc, 0);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 3, 3), 0);
    /* PreviousRow 从 (2,1) ⇒ (1,2)（Qt 6.8.0 探针 qtextcursor.cpp:584-597）。 */
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 2, 1);
    cur = XTextCursor_make(doc);
    XQ_REQUIRE(!XTextCursor_isNull(&cur));
    XTextCursor_setPosition(&cur, xtm_blockStart(doc, bi),
                            (int)XTextCursorMode_MoveAnchor);
    XQ_CHECK(XTextCursor_movePosition(&cur, (int)XTextCursorMove_PreviousRow,
                                      (int)XTextCursorMode_MoveAnchor, 1));
    XQ_EQ_I64(XTextDocument_tableAtBlock(doc, XTextCursor_blockNumber(&cur),
                                         &r, &c),
              0);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 2);
    XTextCursor_deinit(&cur);
    /* NextRow 从 (1,1) ⇒ (2,0)。 */
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 1, 1);
    cur = XTextCursor_make(doc);
    XQ_REQUIRE(!XTextCursor_isNull(&cur));
    XTextCursor_setPosition(&cur, xtm_blockStart(doc, bi),
                            (int)XTextCursorMode_MoveAnchor);
    XQ_CHECK(XTextCursor_movePosition(&cur, (int)XTextCursorMove_NextRow,
                                      (int)XTextCursorMode_MoveAnchor, 1));
    XQ_EQ_I64(XTextDocument_tableAtBlock(doc, XTextCursor_blockNumber(&cur),
                                         &r, &c),
              0);
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 0);
    XTextCursor_deinit(&cur);
    /* NextCell/PreviousCell 往返（(1,2) → (2,0) → (1,2)）。 */
    bi = XTextDocument_tableCellBlockIndex(doc, 0, 1, 2);
    cur = XTextCursor_make(doc);
    XQ_REQUIRE(!XTextCursor_isNull(&cur));
    XTextCursor_setPosition(&cur, xtm_blockStart(doc, bi),
                            (int)XTextCursorMode_MoveAnchor);
    XQ_CHECK(XTextCursor_movePosition(&cur, (int)XTextCursorMove_NextCell,
                                      (int)XTextCursorMode_MoveAnchor, 1));
    XQ_EQ_I64(XTextDocument_tableAtBlock(doc, XTextCursor_blockNumber(&cur),
                                         &r, &c),
              0);
    XQ_EQ_I64(r, 2);
    XQ_EQ_I64(c, 0);
    XQ_CHECK(XTextCursor_movePosition(&cur, (int)XTextCursorMove_PreviousCell,
                                      (int)XTextCursorMode_MoveAnchor, 1));
    XQ_EQ_I64(XTextDocument_tableAtBlock(doc, XTextCursor_blockNumber(&cur),
                                         &r, &c),
              0);
    XQ_EQ_I64(r, 1);
    XQ_EQ_I64(c, 2);
    XTextCursor_deinit(&cur);
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ⑤ 长 Markdown 表单表 + undo 不丢表 ============ */

XQ_TEST(XTextTableModel, longMarkdownTableSurvivesUndo)
{
    char md[4096];
    size_t o = 0;
    int i;
    XTextDocument* doc = XTextDocument_create();
    XTDTableFormat fmt;
    XQ_REQUIRE(doc != NULL);
    o += (size_t)XSnprintf(md + o, sizeof(md) - o, "| h |\n|---|\n");
    for (i = 0; i < 100; ++i)
        o += (size_t)XSnprintf(md + o, sizeof(md) - o, "| v |\n");
    XMarkdownParser_parse_utf8(md, doc, (int)XMarkdownDialect_GitHub);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 101);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 1);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 103); /* 前导 + 101 格 + 尾随 */
    xtm_expectCellText(doc, 0, 0, 0, "h", "长表首格");
    xtm_expectCellText(doc, 0, 100, 0, "v", "长表末格");
    /* 复习 ⑤：旧恢复侧拒绝 rows>64 ⇒ 一次 setTableFormat + undo 后表全丢。 */
    XQ_CHECK(XTextDocument_tableFormat(doc, 0, &fmt));
    fmt.border = 2;
    fmt.cellPadding = 6;
    XQ_CHECK(XTextDocument_setTableFormat(doc, 0, &fmt));
    XTextDocument_undo(doc);
    XQ_EQ_I64(XTextDocument_tableCount(doc), 1);
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 101);
    xtm_expectCellText(doc, 0, 100, 0, "v", "undo 后长表末格");
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ⑥ resize 预算不足整操作失败 ==================== */

XQ_TEST(XTextTableModel, resizeFailsAtomicallyOverBudget)
{
    XTextDocument* doc = XTextDocument_create();
    char big[1200];
    size_t o = 0;
    int i;
    XQ_REQUIRE(doc != NULL);
    /* 先造 ~200 个段落块占满预算（XTD_MAX_BLOCKS=256）。 */
    for (i = 0; i < 200; ++i)
        o += (size_t)XSnprintf(big + o, sizeof(big) - o, "%s\n",
                               i == 199 ? "x" : "p");
    XTextDocument_setPlainText(doc, big);
    XTextDocument_setCursorPosition(doc, 0);
    /* 末尾 '\n' ⇒ 尾随空块（Qt 口径 setPlainText("a\n") ⇒ 2 块）。 */
    XQ_EQ_I64(XTextDocument_blockCount(doc), 201);
    XQ_EQ_I64(XTextDocument_insertTable(doc, 2, 2), 0);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 206);
    /* 目标 10×10 需 +96 块 ⇒ 超 256：整操作拒绝，文档不变。 */
    XQ_CHECK(!XTextDocument_resizeTable(doc, 0, 10, 10));
    XQ_EQ_I64(XTextDocument_tableRows(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 2);
    XQ_EQ_I64(XTextDocument_blockCount(doc), 206);
    /* 预算内的 resize 仍成功。 */
    XQ_CHECK(XTextDocument_resizeTable(doc, 0, 2, 3));
    XQ_EQ_I64(XTextDocument_tableColumns(doc, 0), 3);
    XClassDelete((XClass*)doc);
}

/* ==================== 复习 ⑧ Tab 新鲜度总闸（文档过期 ⇒ 不跳错格） ======== */

XQ_TEST(XTextTableModel, tabRequiresSyncedDocument)
{
    static const char* md =
        "| a | b |\n"
        "|---|---|\n"
        "| 1 | 2 |\n";
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XPoint cur;
    XQ_REQUIRE(te != NULL);
    XTextEdit_setMarkdown(te, md);
    /* 直接把编辑器文本改成同块数不同内容（不刷新文档）⇒ 两边全文不等。 */
    XPlainTextEdit_setPlainText(te->m_editor, "\nX\nY\nZ\nW\n\n");
    XTextEdit_setTextCursor(te, 1, 0);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 1); /* 安全回落：不按过期文档跳格 */
    XQ_EQ_I64(cur.y, 0);
    /* 重新同步后导航恢复（setMarkdown 重建文档与编辑器）。 */
    XTextEdit_setMarkdown(te, md);
    XTextEdit_setTextCursor(te, 1, 0);
    xtm_key((XWidget*)te->m_editor, XKey_Tab, 0);
    cur = XTextEdit_textCursor(te);
    XQ_EQ_I64(cur.x, 2);
    XClassDelete((XClass*)te);
}

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
