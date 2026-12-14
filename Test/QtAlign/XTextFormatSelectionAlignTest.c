/**
 * @file       XTextFormatSelectionAlignTest.c
 * @brief      XTextEdit 选区字符格式 / 块对齐 × Qt 6.8 QTextEdit 对齐契约测试
 *             （B7 textfmt 域）。
 * @details    对齐依据（Qt 6.8.3 原文 + 本机 Qt 6.8.0 offscreen 探针
 *             /tmp/qtprobe_textfmt，输出逐条记在断言旁）：
 *             - Qt 九个格式 setter（setFontPointSize/setFontFamily/
 *               setFontWeight/setFontUnderline/setFontItalic/setTextColor/
 *               setTextBackgroundColor/setCurrentFont/setAlignment）都走
 *               QWidgetTextControl::mergeCurrentCharFormat
 *               （qwidgettextcontrol.cpp:3082-3087）/ QTextCursor::
 *               mergeBlockFormat（qtextedit.cpp:750-760）：
 *               **有选区只改选区覆盖的字符（块）**，无选区只改当前格式/
 *               光标所在块，不产生文本撤销步（探针：无选区 setter 后
 *               availableUndoSteps==0；选 "b" 设 24 磅后仅 b 的 fragment
 *               变、约一步撤销复原）。
 *             - 块对齐探针：四块 "aa/bb/cc/dd" 选 pos 0..6 设 AlignHCenter
 *               ⇒ 块 0/1/2 对齐=4、块 3 保持 1（选区终点所在块计入），
 *               一步撤销复原。
 * @note       本库承载：字符级格式落在 XTextEdit 的富文本文档片段
 *             （XTextCursor_mergeCharFormat），编辑态可见文本仍是内嵌
 *             纯文本编辑器（单字体近似）；故「无选区」路径以**当前插入
 *             格式状态**（fontFamily/fontPointSize/currentFont）与
 *             「既有片段/既有可见文本不变」断言，不伪造片段级格式——Qt
 *             空选区 setter 只写 currentCharFormat（qtextcursor.cpp:
 *             1917-1929），既有字符一字不动；本库单字体编辑器若把新族/
 *             新字号下发编辑器字体会整篇改既有文本，故只在空文档下发。
 *             格式撤销/重做走本控件自持的双向格式快照（文档快照制撤销只
 *             回放纯文本，见 XTextEdit.c 该节头注释）。
 *             C99；所有对象用完即释放（运行器 --leak-tolerance=0）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XGuiConfig.h"

#if XGUI_ON && XTEXTDOCUMENT_ON

#include "XTextEdit.h"
#include "XTextDocument.h"
#include "XTextCursor.h"
#include "XTextFormat.h"
#include "XTextControl.h"
#include "XPlainTextEdit.h"
#include "XWidget.h"
#include "XFont.h"
#include "XMemory.h"
#include "XStringUtils.h" /* XStrncpy：载荷槽的族名拷贝。 */
#include "XVarList.h"     /* currentCharFormatChanged 载荷解包（XVarList_arg）。 */
#include "XCoreApplication.h" /* Queued 连接：processEvents 泵事件。 */

#include <string.h>

/* ==================== 读取辅助 ==================== */

/** @brief 单个字符的格式视图（读回断言用；字段都已归一成可比较值）。 */
typedef struct XteFmtView
{
    double pointSize; /**< 片段字号（0=未设）。 */
    int weight;       /**< 400/700（字重 <500 归 400）。 */
    bool italic;
    bool underline;
    uint32_t fg;      /**< 前景色（0=未设）。 */
    uint32_t bg;      /**< 背景色（0=未设）。 */
    char family[64];  /**< 族名（未设空串）。 */
} XteFmtView;

/**
 * @brief      读取文档第 charIndex 个字符（0 起，含块内字节偏移）的格式。
 * @details    位置口径复刻 QTextCursor::charFormat 的派生规则：光标在字符
 *             i 之后（position=i+1）时读到的是字符 i 的片段格式
 *             （qtextcursor.cpp:1857-1889，本库 XTextDocument_charFormatAt
 *             同口径）。故读字符 i 一律定位 i+1。
 * @param doc 目标文档（借用）。
 * @param charIndex 字符下标（单块文本内为字节偏移）。
 * @return 格式视图值（越界返回全缺省）。
 */
static XteFmtView xtef_fmtAt(XTextDocument* doc, int charIndex)
{
    XteFmtView v;
    XTextCursor c;
    XTDCharFormat f;
    XMemset(&v, 0, sizeof(v));
    XMemset(&f, 0, sizeof(f)); /* 栈值先清零（字符串字段由读出方新建）。 */
    if (!doc) return v;
    XTextCursor_init(&c, doc);
    XTextCursor_setPosition(&c, charIndex + 1, XTextCursorMode_MoveAnchor);
    XTextCursor_charFormatInline(&c, &f);
    v.pointSize = f.fontPointSize;
    v.weight = f.bold ? 700 : 400;
    v.italic = (f.italic != 0u);
    v.underline = (f.underline != 0u);
    v.fg = f.fgColor;
    v.bg = f.bgColor;
    if (f.fontFamily) {
        const char* u8 = XString_toUtf8(f.fontFamily);
        if (u8) {
            size_t n = strlen(u8);
            if (n >= sizeof(v.family)) n = sizeof(v.family) - 1;
            XMemcpy(v.family, u8, n);
            v.family[n] = '\0';
        }
        XClassDelete((XClass*)f.fontFamily);
        f.fontFamily = NULL;
    }
    if (f.anchorHref) {
        XClassDelete((XClass*)f.anchorHref);
        f.anchorHref = NULL;
    }
    XTextCursor_deinit(&c);
    return v;
}

/** @brief 置内嵌编辑器的光标/锚点（位置=文档全局 UTF-8 字节偏移）。 */
static void xtef_select(XTextEdit* te, int position, int anchor)
{
    XQ_REQUIRE(te != NULL && te->m_editor != NULL);
    XTextControl_setTextCursor(te->m_editor->m_control, position, anchor,
                               false);
}

/** @brief 读内嵌编辑器光标（位置/锚点）。 */
static void xtef_cursor(const XTextEdit* te, int* position, int* anchor)
{
    *position = 0;
    *anchor = 0;
    if (te && te->m_editor && te->m_editor->m_control)
        XTextControl_textCursor(te->m_editor->m_control, position, anchor);
}

/** @brief 内嵌编辑器字体（值返回；调用方 XClassDeinit）。 */
static XFont xtef_editorFont(const XTextEdit* te)
{
    return XWidget_font((const XWidget*)te->m_editor);
}

/** @brief 取文档纯文本的堆拷贝（调用方 XFree_System）。 */
static char* xtef_plain(const XTextEdit* te)
{
    XString* s = XTextEdit_toPlainText(te);
    const char* u8;
    char* out;
    size_t n;
    if (!s) return NULL;
    u8 = XString_toUtf8(s);
    if (!u8) u8 = "";
    n = strlen(u8);
    out = (char*)XMalloc_System(n + 1);
    if (out) {
        if (n) XMemcpy(out, u8, n);
        out[n] = '\0';
    }
    XClassDelete((XClass*)s);
    return out;
}

/** @brief currentCharFormatChanged 计数槽（void f(XObject*, XVarList*) 定式）。 */
static int g_xtefFmtChanged;

static void xtef_slotFmtChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++g_xtefFmtChanged;
}

/* ==================== ① 选区字号隔离 + 一步撤销/重做 ==================== */

XQ_TEST(XTextEdit, selectionFontPointSizeIsolated)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XteFmtView a;
    XteFmtView b;
    XteFmtView c;
    XteFmtView d;
    XFont before;
    XFont after;
    int pos = 0;
    int anchor = 0;
    int editPsBefore;
    char* plain;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "abcd");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);

    /* 无选区基线：文档无任何字号属性（探针：a/c/d 的 fragment ps=0.0）。 */
    a = xtef_fmtAt(doc, 0);
    XQ_CHECK(a.pointSize == 0.0);

    before = xtef_editorFont(te);
    editPsBefore = XFont_pointSize(&before);
    XClassDeinit((XClass*)&before);

    g_xtefFmtChanged = 0;
    XObject_connect((XObject*)te,
                    (size_t)XTextEdit_currentCharFormatChanged_signal(NULL),
                    (XObject*)te, xtef_slotFmtChanged,
                    XConnectionType_Direct);

    /* 选中 "bc"（position=3 / anchor=1）→ setFontPointSize(24)：
       Qt 探针 ⇔ 仅 b/c 的 fragment 变 24.0，a/d 仍 0.0。 */
    xtef_select(te, 3, 1);
    XTextEdit_setFontPointSize(te, 24.0);

    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 1);
    c = xtef_fmtAt(doc, 2);
    d = xtef_fmtAt(doc, 3);
    XQ_CHECK_MSG(a.pointSize == 0.0, "a 字号应保持缺省：%f", a.pointSize);
    XQ_CHECK_MSG(b.pointSize == 24.0, "b 字号应为 24：%f", b.pointSize);
    XQ_CHECK_MSG(c.pointSize == 24.0, "c 字号应为 24：%f", c.pointSize);
    XQ_CHECK_MSG(d.pointSize == 0.0, "d 字号应保持缺省：%f", d.pointSize);
    /* 块级属性不受影响（只改被选字符；文档块对齐 0=未设/渲染按左）。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0), 0);
    /* 无选区/选区都不改内嵌编辑器整篇字体（Qt 只改被选字符）。 */
    after = xtef_editorFont(te);
    XQ_EQ_I64(XFont_pointSize(&after), editPsBefore);
    XClassDeinit((XClass*)&after);
    /* 当前格式状态随光标处字符格式（Qt currentFont 探针 curPF=24）。 */
    XQ_CHECK(XTextEdit_fontPointSize(te) == 24.0);
    /* 选区/光标不变（Qt mergeCharFormat 不动光标）。 */
    xtef_cursor(te, &pos, &anchor);
    XQ_EQ_I64(pos, 3);
    XQ_EQ_I64(anchor, 1);
    plain = xtef_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcd");
    XFree_System(plain);
    /* currentCharFormatChanged：一次（探针 spy=1）。 */
    XQ_EQ_I64(g_xtefFmtChanged, 1);

    /* 一步撤销复原（文本不变、格式回缺省、选区不变）。 */
    XQ_CHECK(XTextEdit_canUndo(te));
    XTextEdit_undo(te);
    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 1);
    c = xtef_fmtAt(doc, 2);
    d = xtef_fmtAt(doc, 3);
    XQ_CHECK_MSG(a.pointSize == 0.0 && b.pointSize == 0.0 &&
                     c.pointSize == 0.0 && d.pointSize == 0.0,
                 "撤销后字号应全部回缺省：%f/%f/%f/%f", a.pointSize,
                 b.pointSize, c.pointSize, d.pointSize);
    plain = xtef_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcd");
    XFree_System(plain);
    xtef_cursor(te, &pos, &anchor);
    XQ_EQ_I64(pos, 3);
    XQ_EQ_I64(anchor, 1);
    XQ_CHECK(XTextEdit_canRedo(te));

    /* 重做重新落格式（探针 redo 后 curPF=24）。 */
    XTextEdit_redo(te);
    b = xtef_fmtAt(doc, 1);
    c = xtef_fmtAt(doc, 2);
    a = xtef_fmtAt(doc, 0);
    d = xtef_fmtAt(doc, 3);
    XQ_CHECK(b.pointSize == 24.0 && c.pointSize == 24.0);
    XQ_CHECK(a.pointSize == 0.0 && d.pointSize == 0.0);

    XClassDelete((XClass*)te);
}

/* ==================== ② 粗/斜/下划线/前景/背景同款选区隔离 ========== */

XQ_TEST(XTextEdit, selectionBoldItalicUnderlineColorIsolated)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XteFmtView a;
    XteFmtView b;
    XteFmtView d;
    XFont font;
    int i;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "abcd");
    xtef_select(te, 3, 1); /* 选 "bc" */

    XTextEdit_setBold(te, true);
    /* 选区路径不改整篇编辑器字体（Qt 只改被选字符）。 */
    font = xtef_editorFont(te);
    XQ_EQ_I64(XFont_weight(&font), (int)XFont_Normal);
    XClassDeinit((XClass*)&font);
    XTextEdit_setFontItalic(te, true);
    XTextEdit_setFontUnderline(te, true);
    XTextEdit_setTextColor(te, 0xFFFF0000u);
    XTextEdit_setTextBackgroundColor(te, 0xFF00FF00u);

    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 1);
    d = xtef_fmtAt(doc, 3);
    /* 选区内：五项属性齐备。 */
    XQ_EQ_I64(b.weight, 700);
    XQ_CHECK(b.italic);
    XQ_CHECK(b.underline);
    XQ_EQ_I64((long long)b.fg, (long long)0xFFFF0000u);
    XQ_EQ_I64((long long)b.bg, (long long)0xFF00FF00u);
    {
        XteFmtView c = xtef_fmtAt(doc, 2);
        XQ_EQ_I64(c.weight, 700);
        XQ_CHECK(c.italic && c.underline);
        XQ_EQ_I64((long long)c.fg, (long long)0xFFFF0000u);
        XQ_EQ_I64((long long)c.bg, (long long)0xFF00FF00u);
    }
    /* 选区外：全缺省（探针 a/d 的 fragment 保持 400/0/0/#000000）。 */
    XQ_EQ_I64(a.weight, 400);
    XQ_CHECK(!a.italic && !a.underline);
    XQ_EQ_I64((long long)a.fg, 0);
    XQ_EQ_I64((long long)a.bg, 0);
    XQ_EQ_I64(d.weight, 400);
    XQ_CHECK(!d.italic && !d.underline);
    /* 当前格式状态 = 选区合并结果（Qt currentCharFormat 同光标处口径）。 */
    XQ_CHECK(XTextEdit_isBold(te));
    XQ_CHECK(XTextEdit_isItalic(te));
    XQ_CHECK(XTextEdit_isUnderline(te));
    XQ_EQ_I64((long long)XTextEdit_textColor(te), (long long)0xFFFF0000u);
    XQ_EQ_I64((long long)XTextEdit_textBackgroundColor(te),
              (long long)0xFF00FF00u);

    /* 五次操作 = 五步撤销（Qt 探针 availableUndoSteps=5），逐步回到缺省。 */
    for (i = 0; i < 5; ++i) {
        XQ_CHECK(XTextEdit_canUndo(te));
        XTextEdit_undo(te);
    }
    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 1);
    d = xtef_fmtAt(doc, 3);
    XQ_EQ_I64(b.weight, 400);
    XQ_CHECK(!b.italic && !b.underline);
    XQ_EQ_I64((long long)b.fg, 0);
    XQ_EQ_I64((long long)b.bg, 0);
    XQ_EQ_I64(a.weight, 400);
    XQ_EQ_I64(d.weight, 400);

    XClassDelete((XClass*)te);
}

/* ==================== ③ 无选区：只改当前格式（后续输入），不动既有文本 */

XQ_TEST(XTextEdit, noSelectionFontFamilyForSubsequentInput)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XteFmtView a;
    XteFmtView b;
    XFont font;
    XFont base;
    char baseFamily[64];
    char* plain;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "abcd"); /* 光标复位到 0（无选区）。 */
    XQ_CHECK(!XTextEdit_canUndo(te));
    /* 既有可见文本的渲染字体族基线（内嵌编辑器整篇单字体）。 */
    base = xtef_editorFont(te);
    XStrncpy(baseFamily, XFont_family(&base), sizeof(baseFamily) - 1);
    baseFamily[sizeof(baseFamily) - 1] = '\0';
    XClassDeinit((XClass*)&base);

    /* 无选区 setFontFamily：Qt 只改插入格式（探针：无选区 setter 后
       availableUndoSteps 仍 0、既有 fragment 不变）。本库单字体编辑器
       不得被下发新族（否则既有可见文本整篇变族）；既有文本已有 ⇒ 编辑器
       字体保持基线。 */
    XTextEdit_setFontFamily(te, "SimSun");
    font = xtef_editorFont(te);
    XQ_CHECK_MSG(XStrcmp(XFont_family(&font), baseFamily) == 0,
                 "既有文本的编辑器字体族不得整篇变：实得 %s（基线 %s）",
                 XFont_family(&font), baseFamily);
    XClassDeinit((XClass*)&font);
    /* 插入格式已更新（后续输入用新族；currentFont 是 Qt 的格式视图）。 */
    XQ_EQ_STR(XTextEdit_fontFamily(te), "SimSun");
    {
        XFont ins = XTextEdit_currentFont(te);
        XQ_EQ_STR(XFont_family(&ins), "SimSun");
        XClassDeinit((XClass*)&ins);
    }
    XQ_CHECK(!XTextEdit_canUndo(te)); /* 不占文档/文本撤销步。 */

    /* 既有文本字号/族等格式不变（文档片段仍缺省）。 */
    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 3);
    XQ_EQ_STR(a.family, "");
    XQ_EQ_STR(b.family, "");
    XQ_CHECK(a.pointSize == 0.0 && b.pointSize == 0.0);
    plain = xtef_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "abcd");
    XFree_System(plain);

    /* 模拟键入一个字符（光标处插入）：既有文本仍是原渲染字体族，插入
       格式仍是新族（Qt：既有文本不动、后续输入用新格式）。 */
    XTextEdit_insertPlainText(te, "X");
    plain = xtef_plain(te);
    XQ_REQUIRE(plain != NULL);
    XQ_EQ_STR(plain, "Xabcd");
    XFree_System(plain);
    font = xtef_editorFont(te);
    XQ_CHECK_MSG(XStrcmp(XFont_family(&font), baseFamily) == 0,
                 "插入后既有文本的编辑器字体族仍不得变：实得 %s（基线 %s）",
                 XFont_family(&font), baseFamily);
    XClassDeinit((XClass*)&font);
    XQ_EQ_STR(XTextEdit_fontFamily(te), "SimSun");
    /* 后续输入必须把族带进片段（Qt：空选区 merge 进 cursor.charFormat，
       insertText 全量取用；旧实现只更新 getter，片段族为空）。 */
    {
        XteFmtView v = xtef_fmtAt(XTextEdit_document(te), 0);
        XQ_CHECK_MSG(strcmp(v.family, "SimSun") == 0,
                     "键入字符的片段族应为 SimSun（实得 \"%s\"）", v.family);
    }

    XClassDelete((XClass*)te);
}

/* ==================== ④ 块对齐：选区覆盖块 / 当前块，块外不变 ======== */

XQ_TEST(XTextEdit, alignmentSelectionBlocksOnly)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    int pos = 0;
    int anchor = 0;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "aa\nbb\ncc\ndd");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 4);
    /* 文档块对齐缺省 0 = 未设（渲染按左对齐；Qt 的 blockFormat()
       alignment() 回落 AlignLeft=1，属两库承载差异，本库 getter 返回
       原始字段）。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0), 0);

    /* Qt 探针：选 pos 0..6（覆盖块 0/1/2）设 AlignHCenter ⇒ 0/1/2=4、3=1。 */
    xtef_select(te, 6, 0);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3), 0);
    XQ_EQ_I64(XTextEdit_alignment(te), (int)XTextControlAlign_HCenter);
    /* 一步撤销：三块一起复原（Qt 探针 undo 后全部回 1 = 本库未设 0）。 */
    XQ_CHECK(XTextEdit_canUndo(te));
    XTextEdit_undo(te);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0), 0);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1), 0);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2), 0);
    XTextEdit_redo(te);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2),
              (int)XTextControlAlign_HCenter);

    /* 无选区：只改光标所在块（Qt 探针：pos 4 在块 1 ⇒ 仅块 1 变 2）。 */
    xtef_select(te, 4, 4);
    XTextEdit_setAlignment(te, (int)XTextControlAlign_Right);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 0),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 1),
              (int)XTextControlAlign_Right);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 2),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3), 0);
    /* 选区/光标不变（对齐不动光标）。 */
    xtef_cursor(te, &pos, &anchor);
    XQ_EQ_I64(pos, 4);
    XQ_EQ_I64(anchor, 4);

    /* mergeBlockFormat 口径：标题级/缩进不被对齐抹掉。 */
    XTextDocument_setBlockHeadingLevel(doc, 3, 2);
    xtef_select(te, 9, 9); /* 块 3 内，无选区 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3),
              (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(doc->m_blocks[3].headingLevel, 2);

    /* 同值对齐：Qt 口径**同值仍入一步撤销**（qtextedit.cpp:749-757
       setAlignment 无条件 mergeBlockFormat→setTextCursor→relayout；
       qtextdocument_p.cpp:751-797 setBlockFormat 逐块循环无 changed 比较、
       :778-786 无条件 BlockFormatChanged appendUndoItem；endEditBlock
       :1157-1171 undoState>0 ⇒ 命令留栈）⇒ 壳层同值压一步「同态空步」：
       第一步 undo 撤掉空步（块 3 仍居中、文本/光标不动），第二步才回到
       上一步「块 3 未设→居中」的前态（块 3 归 0）。 */
    XTextEdit_setAlignment(te, (int)XTextControlAlign_HCenter);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3),
              (int)XTextControlAlign_HCenter);
    XQ_CHECK(XTextEdit_canUndo(te));
    XTextEdit_undo(te); /* 空步：同态复原。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3),
              (int)XTextControlAlign_HCenter);
    xtef_cursor(te, &pos, &anchor);
    XQ_EQ_I64(pos, 9);
    XQ_EQ_I64(anchor, 9);
    XTextEdit_undo(te); /* 上一步：块 3 未设→居中 的前态。 */
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3), 0);
    XTextEdit_redo(te);
    XQ_EQ_I64(XTextDocument_blockAlignment(doc, 3),
              (int)XTextControlAlign_HCenter);

    XClassDelete((XClass*)te);
}

/* ==================== ⑤ 无选区格式 setter：文档不动、无撤销步 ======== */

XQ_TEST(XTextEdit, noSelectionSettersKeepDocument)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XteFmtView a;
    XteFmtView d;
    XFont font;
    int ps;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    XTextEdit_setPlainText(te, "abcd");
    xtef_select(te, 2, 2); /* 光标在块中，无选区 */

    font = xtef_editorFont(te);
    ps = XFont_pointSize(&font);
    XClassDeinit((XClass*)&font);

    XTextEdit_setFontPointSize(te, 24.0);
    XTextEdit_setFontWeight(te, 700);
    XTextEdit_setFontItalic(te, true);
    XTextEdit_setFontUnderline(te, true);
    XTextEdit_setTextColor(te, 0xFF00FF00u);
    XTextEdit_setTextBackgroundColor(te, 0xFF102030u);

    /* 既有文本的片段格式一律不动（Qt 探针：无选区 setter 后 fragment 全
       缺省、availableUndoSteps=0）。 */
    a = xtef_fmtAt(doc, 0);
    d = xtef_fmtAt(doc, 3);
    XQ_CHECK(a.pointSize == 0.0 && d.pointSize == 0.0);
    XQ_EQ_I64(a.weight, 400);
    XQ_EQ_I64(d.weight, 400);
    XQ_CHECK(!a.italic && !d.italic);
    XQ_CHECK(!a.underline && !d.underline);
    XQ_EQ_I64((long long)a.fg, 0);
    XQ_EQ_I64((long long)d.bg, 0);
    XQ_CHECK(!XTextEdit_canUndo(te));

    /* 后续输入格式（当前插入格式状态）+ 既有可见文本不变。 */
    font = xtef_editorFont(te);
    XQ_EQ_I64(XFont_pointSize(&font), ps); /* 既有文本渲染字号不被整篇改。 */
    XQ_EQ_I64(XFont_weight(&font), 700);
    XQ_CHECK(XFont_italic(&font));
    XQ_CHECK(XFont_underline(&font));
    XClassDeinit((XClass*)&font);
    XQ_CHECK(XTextEdit_fontPointSize(te) == 24.0); /* 插入格式已更新。 */
    {
        XFont ins = XTextEdit_currentFont(te);
        XQ_EQ_I64(XFont_pointSize(&ins), 24); /* 后续输入按 24 磅。 */
        XClassDeinit((XClass*)&ins);
    }
    XQ_CHECK(XTextEdit_isBold(te) && XTextEdit_isItalic(te) &&
             XTextEdit_isUnderline(te));
    XQ_EQ_I64((long long)XTextEdit_textColor(te), (long long)0xFF00FF00u);
    XQ_EQ_I64((long long)XTextEdit_textBackgroundColor(te),
              (long long)0xFF102030u);
    XQ_CHECK(!XTextEdit_canUndo(te)); /* 六次 setter 都不占撤销步。 */

    XClassDelete((XClass*)te);
}

/* ============ ⑥ 无选区字号：既有 HTML 片段不变、插入格式=24 ==========
 *
 * 任务书锁点：setHtml 后无选区 setFontPointSize(24)
 *   ⇒ 既有片段字号不变（读回文档 charFormat 与基线一致）
 *   ⇒ 当前插入格式 = 24（后续输入按新字号；currentFont/currentCharFormat
 *      与 currentCharFormatChanged 载荷同源）。
 * Qt 依据：QTextEdit::setFontPointSize（qtextedit.cpp:875-881）→
 * QWidgetTextControl::mergeCurrentCharFormat（qwidgettextcontrol.cpp:
 * 3082-3087）→ QTextCursor::mergeCharFormat 空选区分支只写
 * currentCharFormat（qtextcursor.cpp:1917-1929），既有字符格式一字不动。
 */

XQ_TEST(XTextEdit, noSelectionFontPointSizeKeepsHtmlFragments)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XTextDocument* doc;
    XteFmtView a;
    XteFmtView b;
    XFont font;
    XFont ins;
    int psBefore;
    int endPos;
    XQ_REQUIRE(te != NULL);
    doc = XTextEdit_document(te);
    XQ_REQUIRE(doc != NULL);

    /* 既有文档带显式片段字号 14 磅（首段 AA），第二段 BB 未设字号。 */
    XTextEdit_setHtml(te, "<span style=\"font-size:14pt\">AA</span>BB");
    XQ_EQ_I64(XTextDocument_blockCount(doc), 1);
    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 3);
    XQ_CHECK_MSG(a.pointSize == 14.0, "既有片段基线字号应为 14：%f",
                 a.pointSize);
    XQ_CHECK_MSG(b.pointSize == 0.0, "第二段基线字号应未设：%f", b.pointSize);
    /* 既有可见文本的渲染字号基线（内嵌编辑器单字体整篇近似）。 */
    font = xtef_editorFont(te);
    psBefore = XFont_pointSize(&font);
    XClassDeinit((XClass*)&font);

    /* 光标移到文末（无选区）后设 24 磅。 */
    endPos = XTextDocument_characterCountBytes(doc) - 1;
    xtef_select(te, endPos, endPos);
    XTextEdit_setFontPointSize(te, 24.0);

    /* 既有片段字号逐字同基线（读回文档 charFormat 不变）。 */
    a = xtef_fmtAt(doc, 0);
    b = xtef_fmtAt(doc, 3);
    XQ_CHECK_MSG(a.pointSize == 14.0,
                 "无选区 setter 不得改既有片段字号：%f", a.pointSize);
    XQ_CHECK_MSG(b.pointSize == 0.0,
                 "无选区 setter 不得给既有片段补字号：%f", b.pointSize);
    /* 既有可见文本的渲染字号不变（单字体编辑器不得整篇改）。 */
    font = xtef_editorFont(te);
    XQ_EQ_I64(XFont_pointSize(&font), psBefore);
    XClassDeinit((XClass*)&font);
    /* 当前插入格式 = 24（后续输入按新字号）。 */
    XQ_CHECK(XTextEdit_fontPointSize(te) == 24.0);
    ins = XTextEdit_currentFont(te);
    XQ_EQ_I64(XFont_pointSize(&ins), 24);
    XClassDeinit((XClass*)&ins);
    XQ_CHECK(!XTextEdit_canUndo(te)); /* 不占文档撤销步。 */

    XClassDelete((XClass*)te);
}

/* ==================== currentCharFormatChanged 的 QTextCharFormat 载荷 ==================== */

/* 槽侧观测：借用指针载荷（XVarList 里存 const XTextCharFormat*），在发射
 * 返回前把字段拷成可回读的值（指针随发射返回失效）。 */
static int g_xtefPayloadCalls;
static double g_xtefPayloadPointSize;
static int g_xtefPayloadWeight;
static bool g_xtefPayloadItalic;
static bool g_xtefPayloadUnderline;
static uint32_t g_xtefPayloadFg;
static uint32_t g_xtefPayloadBg;
static char g_xtefPayloadFamily[64];

static void xtef_slotFmtPayload(XObject* receiver, XVarList* args)
{
    const XTextCharFormat* fmt;
    const char* fam;
    (void)receiver;
    if (!args) return;
    XVarList_start(args);
    fmt = XVarList_arg(args, const XTextCharFormat*);
    if (!fmt) return;
    ++g_xtefPayloadCalls;
    g_xtefPayloadPointSize = XTextCharFormat_fontPointSize(fmt);
    g_xtefPayloadWeight = XTextCharFormat_fontWeight(fmt);
    g_xtefPayloadItalic = XTextCharFormat_fontItalic(fmt);
    g_xtefPayloadUnderline = XTextCharFormat_fontUnderline(fmt);
    g_xtefPayloadFg = XTextCharFormat_foreground(fmt);
    g_xtefPayloadBg = XTextCharFormat_background(fmt);
    fam = XTextCharFormat_fontFamily(fmt);
    if (!fam) fam = "";
    XStrncpy(g_xtefPayloadFamily, fam, sizeof(g_xtefPayloadFamily) - 1);
    g_xtefPayloadFamily[sizeof(g_xtefPayloadFamily) - 1] = '\0';
}

/**
 * @brief currentCharFormatChanged 发射带 QTextCharFormat 载荷（对标
 *        QTextEdit::currentCharFormatChanged(const QTextCharFormat&)，
 *        qtextedit.h:234；qtextedit.cpp:2282-2286 在 mergeCurrentCharFormat
 *        后发射）。
 * @details X 侧载荷 = 壳的当前格式成员构造的 XTextCharFormat，以借用
 *          指针随参数表发出（XTextCharFormat 含 XVector 属性表，不能按值
 *          进变参）。零参数连接的既有接线不受影响（不读参数即可）。
 */
XQ_TEST(XTextEdit, currentCharFormatChangedCarriesFormat)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    g_xtefPayloadCalls = 0;
    g_xtefPayloadPointSize = 0.0;
    g_xtefPayloadWeight = 0;
    g_xtefPayloadItalic = false;
    g_xtefPayloadUnderline = false;
    g_xtefPayloadFg = 0;
    g_xtefPayloadBg = 0;
    g_xtefPayloadFamily[0] = '\0';

    XObject_connect((XObject*)te,
                    (size_t)XTextEdit_currentCharFormatChanged_signal(NULL),
                    (XObject*)te, xtef_slotFmtPayload,
                    XConnectionType_Direct);

    /* 无选区七连 setter：每次入口发射，载荷反映**发射时**的当前格式。 */
    XTextEdit_setFontFamily(te, "MonoProbe");
    XTextEdit_setFontPointSize(te, 23.0);
    XTextEdit_setFontWeight(te, 700);
    XTextEdit_setFontItalic(te, true);
    XTextEdit_setFontUnderline(te, true);
    XTextEdit_setTextColor(te, 0xFF112233u);
    XTextEdit_setTextBackgroundColor(te, 0xFF445566u);
    XQ_EQ_I64(g_xtefPayloadCalls, 7);
    XQ_CHECK_MSG(strcmp(g_xtefPayloadFamily, "MonoProbe") == 0,
                 "载荷字体族应=%s（实得 %s）", "MonoProbe",
                 g_xtefPayloadFamily);
    XQ_CHECK_MSG(g_xtefPayloadPointSize == 23.0,
                 "载荷字号应=23.0（实得 %f）", g_xtefPayloadPointSize);
    XQ_EQ_I64(g_xtefPayloadWeight, 700);
    XQ_CHECK(g_xtefPayloadItalic);
    XQ_CHECK(g_xtefPayloadUnderline);
    XQ_EQ_I64((long long)g_xtefPayloadFg, (long long)0xFF112233u);
    XQ_EQ_I64((long long)g_xtefPayloadBg, (long long)0xFF445566u);

    XClassDelete((XClass*)te);
}

/* ==================== Queued 连接的载荷生命周期（堆拷贝 + argsDel） ==================== */

static int g_xtefQueuedCalls;
static bool g_xtefQueuedValid;
static double g_xtefQueuedPointSize;

static void xtef_slotFmtQueued(XObject* receiver, XVarList* args)
{
    const XTextCharFormat* fmt;
    (void)receiver;
    ++g_xtefQueuedCalls;
    if (!args) return;
    XVarList_start(args);
    fmt = XVarList_arg(args, const XTextCharFormat*);
    if (!fmt) return;
    /* 队列投递时发射函数栈帧已销毁：旧实现（栈对象借用指针）在此处
       ASan 报 stack-use-after-return；堆拷贝 + argsDel 后此处有效。 */
    g_xtefQueuedValid = XTextFormat_isValid(fmt);
    g_xtefQueuedPointSize = XTextCharFormat_fontPointSize(fmt);
}

/**
 * @brief Queued 连接必须拿到**有效**的格式载荷（Qt 跨线程按元类型拷贝）。
 * @details 2026-11-26 R 批终审实测：旧实现以栈上 XTextCharFormat 的借用
 *          指针入参，Queued 事件在发射返回后才执行 ⇒ ASan
 *          stack-use-after-return（XTextFormat_isValid 读已出栈对象）。
 *          修法＝堆拷贝 + XObject_emitSignal 的 argsDel（同 link 信号定式）。
 *          本用例用 Queued 连接锁生命周期；ASan 构建下可直接暴露回归。
 */
XQ_TEST(XTextEdit, currentCharFormatChangedQueuedPayloadSurvivesEmit)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    XQ_REQUIRE(te != NULL);
    g_xtefQueuedCalls = 0;
    g_xtefQueuedValid = false;
    g_xtefQueuedPointSize = 0.0;

    XObject_connect((XObject*)te,
                    (size_t)XTextEdit_currentCharFormatChanged_signal(NULL),
                    (XObject*)te, xtef_slotFmtQueued,
                    XConnectionType_Queued);
    XTextEdit_setFontPointSize(te, 23.0);
    /* Queued：发射返回时槽尚未执行。 */
    XQ_EQ_I64(g_xtefQueuedCalls, 0);
    (void)XCoreApplication_processEvents(XEventLoop_AllEvents);
    XQ_EQ_I64(g_xtefQueuedCalls, 1);
    XQ_CHECK_MSG(g_xtefQueuedValid,
                 "Queued 槽拿到的格式载荷必须有效（悬垂指针会在此崩/ASan 报错）");
    XQ_CHECK_MSG(g_xtefQueuedPointSize == 23.0,
                 "Queued 载荷字号应=23.0（实得 %f）", g_xtefQueuedPointSize);

    XClassDelete((XClass*)te);
}

/* ==================== 光标移入不同格式文本 ⇒ currentCharFormatChanged ==================== */

/** @brief 复位 currentCharFormatChanged 载荷观测（借用槽为文件级共用）。 */
static void xtef_resetPayload(void)
{
    g_xtefPayloadCalls = 0;
    g_xtefPayloadPointSize = 0.0;
    g_xtefPayloadWeight = 0;
    g_xtefPayloadItalic = false;
    g_xtefPayloadUnderline = false;
    g_xtefPayloadFg = 0;
    g_xtefPayloadBg = 0;
    g_xtefPayloadFamily[0] = '\0';
}

/** @brief 内嵌控制器光标位置（文档/编辑缓冲同文时即文档字符位置）。 */
static int xtef_ctlPos(const XTextEdit* te)
{
    int pos = 0;
    int anchor = 0;
    if (!te || !te->m_editor || !te->m_editor->m_control) return -1;
    XTextControl_textCursor(te->m_editor->m_control, &pos, &anchor);
    return pos;
}

/**
 * @brief 光标移入不同格式文本发 currentCharFormatChanged，载荷取文档格式
 *        （对标 Qt 6.8 qwidgettextcontrol.cpp:289-298 的
 *        updateCurrentCharFormat：`cursor.charFormat()` 与 lastCharFormat
 *        不同即发；qtextedit.cpp:144-145 的 QTextEdit 直连转发；
 *        moveCursor 路径见 qwidgettextcontrol.cpp:2599-2613——先
 *        updateCurrentCharFormat 再 cursorPositionChanged；setContent
 *        （setHtml）后光标归 0 亦按段首字符格式发一次，qwidgettextcontrol
 *        .cpp:617-621）。
 * @details 场景 `<b>AAA</b>BBB`：光标在粗体段（含段首/段中）载荷
 *          weight=700；跨过前 3 个字符进入 BBB 载荷 weight=400；同格式内
 *          移动**不重复发**（Qt fmt == lastCharFormat 早退）。段首/段中
 *          取格式的口径同 QTextCursor::charFormat（qtextcursor.cpp:
 *          1857-1889）：position 处取前一字符格式，段首且非空段取后一
 *          字符格式。
 */
XQ_TEST(XTextEdit, currentCharFormatFollowsCursorMove)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    int base;
    int i;
    XQ_REQUIRE(te != NULL);
    xtef_resetPayload();
    XObject_connect((XObject*)te,
                    (size_t)XTextEdit_currentCharFormatChanged_signal(NULL),
                    (XObject*)te, xtef_slotFmtPayload,
                    XConnectionType_Direct);

    /* 〔B2C/FIX-SETHTML 2026-12-08 订正〕setHtml 只换内容：Qt setContent
       在替换文档前抓 charFormatForInsertion = cursor.charFormat()（:410），
       装载完 cursor.setCharFormat(charFormatForInsertion)（:488）⇒ 当前
       格式保持调用前值（新控件=缺省非粗体），**不**按段首字符派生、
       不发 currentCharFormatChanged（格式未变 ⇒ updateCurrentCharFormat
       的 fmt == lastCharFormat 早退，qwidgettextcontrol.cpp:289-298）。
       旧断言「setHtml 后按段首发一次 700」是按文档派生旧口径的锁，随
       产品翻正改锁「setHtml 不派生、首次移动才按文档派生」。 */
    XTextEdit_setHtml(te, "<b>AAA</b>BBB");
    base = g_xtefPayloadCalls;
    XQ_EQ_I64(base, 0);
    XQ_CHECK_MSG(!XTextEdit_isBold(te),
                 "setHtml 后当前格式应保持调用前缺省（非粗体）");
    XQ_EQ_I64(xtef_ctlPos(te), 0);

    /* 粗体段内移动（pos 1/2/3）：首次移入粗体段按文档派生发一次 700，
       之后同格式内不重复发。
       pos 3 取前一字符 'A' 的格式（qtextcursor.cpp:1868-1876）⇒ 仍粗体。 */
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 1);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 1);
    XQ_EQ_I64(g_xtefPayloadWeight, 700);
    for (i = 0; i < 2; ++i)
        XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                             (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 3);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 1);

    /* 跨到 BBB：pos 4 取前一字符 'B' ⇒ 恰一次、载荷 400。 */
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 4);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 2);
    XQ_EQ_I64(g_xtefPayloadWeight, 400);

    /* 非粗体段内移动（pos 5/6）：不重复发。 */
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 6);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 2);

    /* 反向跨回粗体段（pos 6→5→4→3，pos 3 取前一字符 'A'）⇒ 再恰一次 700。 */
    for (i = 0; i < 3; ++i)
        XTextEdit_moveCursor(te, (int)XTextControlMove_Left,
                             (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 3);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 3);
    XQ_EQ_I64(g_xtefPayloadWeight, 700);

    XClassDelete((XClass*)te);
}

/**
 * @brief 光标处字符格式的族名/字号/前景同经文档派生进信号载荷（对标
 *        QTextCursor::charFormat 的片段格式继承，qtextcursor.cpp:1857-1889；
 *        离开带格式片段后回落文档缺省格式——本库壳构造缺省：10 磅 / 空
 *        族名 / 不透明黑前景）。
 * @details `<span style="font-family:MonoProbe; font-size:20pt;
 *          color:#00ff00">GG</span>BB`：段首（GG）载荷三项齐备；跨到
 *          BB（pos 3 取前一字符 'B'）回落缺省。
 */
XQ_TEST(XTextEdit, currentCharFormatFollowsDocumentFamilySizeColor)
{
    XTextEdit* te = XTextEdit_create(NULL, 0);
    int base;
    XQ_REQUIRE(te != NULL);
    xtef_resetPayload();
    XObject_connect((XObject*)te,
                    (size_t)XTextEdit_currentCharFormatChanged_signal(NULL),
                    (XObject*)te, xtef_slotFmtPayload,
                    XConnectionType_Direct);

    XTextEdit_setHtml(te,
                      "<span style=\"font-family:MonoProbe; font-size:20pt; "
                      "color:#00ff00\">GG</span>BB");
    /* 〔B2C/FIX-SETHTML 2026-12-08 订正〕setHtml 不派生当前格式（Qt
       setContent 恢复 charFormatForInsertion，qwidgettextcontrol.cpp:410/
       :488）⇒ 装载后不发信号；片段族/号/色改为**首次移入**时派生进载荷。 */
    base = g_xtefPayloadCalls;
    XQ_EQ_I64(base, 0);

    /* 跨出带格式片段（pos 0→1→2→3，pos 3 取前一字符 'B'）⇒ 回落缺省。
       pos 1 取前一字符 'G' ⇒ 首次移入带格式片段，载荷三项齐备。 */
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 1);
    XQ_CHECK_MSG(strcmp(g_xtefPayloadFamily, "MonoProbe") == 0,
                 "载荷字体族应取片段族名 MonoProbe（实得 %s）",
                 g_xtefPayloadFamily);
    XQ_CHECK_MSG(g_xtefPayloadPointSize == 20.0,
                 "载荷字号应取片段 20 磅（实得 %f）", g_xtefPayloadPointSize);
    XQ_EQ_I64((long long)g_xtefPayloadFg, (long long)0xFF00FF00u);
    XQ_EQ_I64(g_xtefPayloadWeight, 400);
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 1); /* GG 内移动不发。 */
    XTextEdit_moveCursor(te, (int)XTextControlMove_Right,
                         (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(xtef_ctlPos(te), 3);
    XQ_EQ_I64(g_xtefPayloadCalls, base + 2);
    XQ_CHECK_MSG(g_xtefPayloadFamily[0] == '\0',
                 "离开带格式片段后族名应回落空串（实得 %s）",
                 g_xtefPayloadFamily);
    XQ_CHECK_MSG(g_xtefPayloadPointSize == 10.0,
                 "离开带格式片段后字号应回落壳缺省 10 磅（实得 %f）",
                 g_xtefPayloadPointSize);
    XQ_EQ_I64((long long)g_xtefPayloadFg, (long long)0xFF000000u);

    XClassDelete((XClass*)te);
}

/* ==================== 控制器层：光标移动派生格式位集 ==================== */

/** @brief 控制器 currentCharFormatChanged(int) 载荷观测。 */
static int g_xtefCtlCalls;
static int g_xtefCtlLast;

static void xtef_slotCtlFmt(XObject* receiver, XVarList* args)
{
    (void)receiver;
    if (!args) return;
    XVarList_start(args);
    g_xtefCtlLast = XVarList_arg(args, int);
    ++g_xtefCtlCalls;
}

/**
 * @brief 控制器光标移动按文档片段格式派生当前字符格式位集并发自身
 *        currentCharFormatChanged（对标 QWidgetTextControl::moveCursor →
 *        _q_updateCurrentCharFormatAndSelection，qwidgettextcontrol.cpp:
 *        2599-2613；updateCurrentCharFormat 的 `cursor.charFormat()` 派生与
 *        lastCharFormat 同值早退见同文件 :289-298）。
 * @details 位集承载：Bold=1 / Italic=2 / Underline=4（与
 *          XTextEditCharFormatProp 同源）。文档位与行模型同文时控制器光标
 *          位可直接当文档字符位。段首/段中取格式规则同 QTextCursor::
 *          charFormat（qtextcursor.cpp:1857-1889）。
 */
XQ_TEST(XTextControl, currentCharFormatDerivedFromDocumentOnMove)
{
    XTextControl* ctl = XTextControl_create();
    XTextDocument* doc = XTextDocument_create();
    int i;
    XQ_REQUIRE(ctl != NULL && doc != NULL);
    XTextDocument_setPlainText(doc, "AAABBB");
    XTextControl_setDocument(ctl, doc); /* 行模型/镜像同文（文本不变）。 */
    XTextDocument_setHtml(doc, "<b>AAA</b>BBB"); /* 片段格式落在同文文档上。 */
    g_xtefCtlCalls = 0;
    g_xtefCtlLast = -1;
    XObject_connect(
        (XObject*)ctl,
        (size_t)XTextControl_currentCharFormatChanged_signal(NULL, 0),
        (XObject*)ctl, xtef_slotCtlFmt, XConnectionType_Direct);

    /* 段首（粗体）：1 */
    XTextControl_setTextCursor(ctl, 0, 0, false);
    XQ_EQ_I64(g_xtefCtlCalls, 1);
    XQ_EQ_I64(g_xtefCtlLast, 0x01);

    /* 粗体段内（pos 1/2/3）：同值早退，不发。 */
    for (i = 0; i < 3; ++i)
        XTextControl_moveCursor(ctl, (int)XTextControlMove_Right,
                                (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(g_xtefCtlCalls, 1);

    /* 跨到 BBB（pos 4）：0（无属性）。 */
    XTextControl_moveCursor(ctl, (int)XTextControlMove_Right,
                            (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(g_xtefCtlCalls, 2);
    XQ_EQ_I64(g_xtefCtlLast, 0x00);

    /* 反向回粗体段（pos 3）：1。 */
    XTextControl_moveCursor(ctl, (int)XTextControlMove_Left,
                            (int)XTextControlMoveMode_MoveAnchor);
    XQ_EQ_I64(g_xtefCtlCalls, 3);
    XQ_EQ_I64(g_xtefCtlLast, 0x01);

    XClassDelete((XClass*)ctl);
    XClassDelete((XClass*)doc);
}

#endif /* XGUI_ON && XTEXTDOCUMENT_ON */
