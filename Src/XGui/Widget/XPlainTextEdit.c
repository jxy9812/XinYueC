/**
 * @file       XPlainTextEdit.c
 * @brief      多行纯文本编辑控件壳实现（对标 Qt 6.8 QPlainTextEdit 全部
 *             公共 API；编辑能力面迁入 XTextControl 私有文本控制器）。
 * @details    与同名头文件的公共 API 一一对应。壳化拆分（2026-09-19
 *             增量审计的第三章口径）：
 *             - 迁入控制器：行存储/文本读写/撤销重做/编辑原语/键盘分派/
 *               IME 提交/命中测试/光标矩形/查找/剪贴板/选区锚点模型/
 *               块数承载/块数字符统计/覆盖模式与交互标志语义/moveCursor
 *               分派/标准菜单数据源（16 项）；
 *             - 壳保留：滚动区机制与内容尺寸联动、视口背景/边框/占位
 *               绘制、光标绘制的调用入口、ensureCursorVisible 滚动条
 *               数学、焦点策略、行高度量口径回退、换行/字体/缩放属性、
 *               document 借用接口、updateRequest 信号、上下文菜单弹出、
 *               rich 子集扩展点、anchorAt 转发、documentTitle；
 *             - 事件入口统一换算视口→内容坐标后经
 *               XTextControl_processEvent 路由；坐标口径：内容 X = 视口
 *               X - 行左留白 2px + 水平滚动值，内容 Y = 视口 Y + 垂直
 *               滚动值（与绘制 translate(2, -scroll) 互逆）。
 *             实现细节见头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XPlainTextEdit.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XPainter.h"
#include "XVarList.h"
#include "XClipboard.h"
#include "XGuiApplication.h"
#include "XTextUtf8.h"
#include "XTextClipboard.h"
#include "XTextDocument.h"
#include "XVariant.h"
#include "XPrintf.h" /* appendHtml 文档快照分配失败的显式日志（P0-E1 禁静默）。 */
#include "XGuiConfig.h"

#if XMENU_ON
#include "XMenu.h"
#include "XAction.h"
#include "XTextMenu.h"
#endif /* XMENU_ON */

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XWindowEvent.h"
#include "XStyle.h" /* setCursorWidth(-1) 的 PM_TextCursorWidth 样式度量。 */
#include <stdint.h>

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON

/* ==================== 内部工具 ==================== */

/** @brief 行左留白（绘制与命中共用口径；与控制器 draw 原点平移量一致）。 */
#define XPE_TEXT_LEFT 2
/** @brief 字体度量失败时的回退行高（对标控制器 XTC_DEFAULT_LINE_HEIGHT）。 */
#define XPE_FALLBACK_LINE_HEIGHT 16
/** @brief 拖选边缘自动滚动启动间隔（对标 QTextEdit autoScrollTimer 100ms）。 */
#define XPE_AUTO_SCROLL_INTERVAL_MS 100
/** @brief 拖选边缘自动滚动的视口边缘判定带宽（px）。 */
#define XPE_AUTO_SCROLL_EDGE 16

static uint32_t xpe_color(const XPlainTextEdit* self, XPaletteColorRole role)
{
#if XPALETTE_ON
    XPalette palette = XWidget_palette((XWidget*)self);
    XColor c = XPalette_color(&palette, XPaletteColorGroup_Current, role);
    return XColor_rgba(&c);
#else
    (void)self; (void)role;
    return 0xFF000000u;
#endif /* XPALETTE_ON */
}

static void xpe_emitChanged(XPlainTextEdit* self)
{
    XVarList* args = XVarList_create(0);
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XPlainTextEdit_textChanged_signal, args,
                           NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/**
 * @brief      发射 selectionChanged 信号（对标 selectionChanged 真发射）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @return     无返回值。
 */
static void xpe_emitSelectionChanged(XPlainTextEdit* self)
{
    XVarList* args;
    if (!self) return;
    args = XVarList_create(0);
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XPlainTextEdit_selectionChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/**
 * @brief      发射 cursorPositionChanged 信号（真发射；发射源为控制器
 *             cursorPositionChanged 经壳转发）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @return     无返回值。
 */
static void xpe_emitCursorPositionChanged(XPlainTextEdit* self)
{
    XVarList* args;
    if (!self) return;
    args = XVarList_create(0);
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
                           (size_t)XPlainTextEdit_cursorPositionChanged_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/**
 * @brief      发射 bool 单参信号（撤销/重做/复制可用/修改标志族）。
 * @param      self 目标控件指针。
 * @param      signal 信号标识（壳公开信号函数地址）。
 * @param      value 载荷。
 * @return     无返回值。
 */
static void xpe_emitBool(XPlainTextEdit* self, size_t signal, bool value)
{
    XVarList* arguments = XVarList_Create(XVar(bool, value));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/**
 * @brief      发射 int 单参信号（blockCountChanged）。
 * @param      self 目标控件指针。
 * @param      signal 信号标识（壳公开信号函数地址）。
 * @param      value 载荷。
 * @return     无返回值。
 */
static void xpe_emitInt(XPlainTextEdit* self, size_t signal, int value)
{
    XVarList* arguments = XVarList_Create(XVar(int, value));
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/**
 * @brief      取控件视口矩形（局部坐标）。
 * @param      self 目标控件；NULL 时返回零矩形。
 * @return     视口矩形。
 */
static XRect xpe_viewportRect(const XPlainTextEdit* self)
{
    XRect r;

    if (!self) {
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    /* 对标 Qt：内容矩形=viewport 口径（滚动条显隐收缩后绘制/命中/
     * 折行三处共用同一宽高，防止行尾文字伸进滚动条下方）。 */
    if (self->m_base.m_viewport)
        XRect_init(&r, 0, 0, XWidget_width(self->m_base.m_viewport),
                   XWidget_height(self->m_base.m_viewport));
    else
        XRect_init(&r, 0, 0, XWidget_width((XWidget*)self),
                   XWidget_height((XWidget*)self));
    return r;
}

/* ==================== 控制器查询适配（公开 API 组合，缺口补偿） ==== */

/**
 * @brief      控制器行高（px）。
 * @details    控制器未公开行高查询：cursorRectAt(0).height 即行高（光标
 *             矩形高度恒为一行行高，软换行/NoWrap 同一口径），字体度量
 *             失败回退 16。
 * @param      ctl 目标控制器；可为 NULL。
 * @return     行高像素值。
 */
static int xpe_ctlLineHeight(const XTextControl* ctl)
{
    XRect r;
    if (!ctl) return XPE_FALLBACK_LINE_HEIGHT;
    r = XTextControl_cursorRectAt(ctl, 0);
    return r.height > 0 ? r.height : XPE_FALLBACK_LINE_HEIGHT;
}

/**
 * @brief      控制器逻辑块数（对标 blockCount；不含软换行拆分）。
 * @details    块数上限裁剪与 blockCount 查询的口径（Qt blockCount 为
 *             逻辑块，永不随折行变化）。
 * @param      ctl 目标控制器；可为 NULL。
 * @return     逻辑块数（恒 >= 1；控制器为空时返回 0）。
 */
static int xpe_ctlBlockCount(const XTextControl* ctl)
{
    return XTextControl_blockCount(ctl);
}

/**
 * @brief      控制器绝对位置 → (可视行, 可视行内字节列)。
 * @details    对标 QPlainTextEdit 可视行口径（lineCount 即可视行）：
 *             委托控制器 posToVisualLineCol（软换行行内含 preedit 视觉
 *             列换算）。
 * @param      ctl 目标控制器；可为 NULL。
 * @param      pos 文档绝对 UTF-8 字节位置（越界由控制器钳位）。
 * @param      line 输出可视行号；可为 NULL。
 * @param      col 输出可视行内字节列；可为 NULL。
 * @return     无返回值。
 */
static void xpe_ctlPosToLineCol(const XTextControl* ctl, int pos,
                                int* line, int* col)
{
    XTextControl_posToVisualLineCol(ctl, pos, line, col);
}

/**
 * @brief      控制器 (可视行, 行内字节列) → 绝对位置。
 * @details    可视行口径（与 xpe_ctlPosToLineCol 互逆）：委托控制器
 *             visualLineColToPos（行列越界由控制器钳位）。
 * @param      ctl 目标控制器；可为 NULL。
 * @param      line 目标可视行（0 起，越界钳位）。
 * @param      col 目标列（可视行内 UTF-8 字节偏移，越界钳位）。
 * @return     文档绝对字节位置。
 */
static int xpe_ctlLineColToPos(const XTextControl* ctl, int line, int col)
{
    return XTextControl_visualLineColToPos(ctl, line, col);
}

/**
 * @brief      文档是否为空（对标 QTextDocument::isEmpty 的壳级判定，
 *             占位文本显示条件）。
 * @param      self 目标控件；可为 NULL。
 * @return     单空行/零行文档返回 true。
 */
static bool xpe_documentEmpty(const XPlainTextEdit* self)
{
    XTextControl* ctl = self ? self->m_control : NULL;
    char* text;
    bool empty;
    if (!ctl) return true;
    if (xpe_ctlBlockCount(ctl) > 1) return false;
    text = XTextControl_toPlainText(ctl);
    empty = (!text || text[0] == '\0');
    if (text) XFree_System(text);
    return empty;
}

/**
 * @brief      视口局部坐标 → 控制器内容坐标（事件入口共用换算）。
 * @details    内容 X = 视口 X - 行左留白 + 水平滚动值；内容 Y = 视口 Y
 *             + 垂直滚动值。与 paintEvent 的 translate(2, -scroll) 互逆。
 * @param      self 目标控件；可为 NULL。
 * @param      viewportPos 视口局部坐标点；可为 NULL（返回 {0,0}）。
 * @return     内容坐标点。
 */
static XPoint xpe_toContentPos(const XPlainTextEdit* self,
                               const XPoint* viewportPos)
{
    XPoint content;
    XScrollBar* vsb;
    XScrollBar* hsb;
    int vs = 0;
    int hs = 0;
    content.x = viewportPos ? viewportPos->x - XPE_TEXT_LEFT : 0;
    content.y = viewportPos ? viewportPos->y : 0;
    if (!self) return content;
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (vsb) vs = XScrollBar_value(vsb);
    if (hsb) hs = XScrollBar_value(hsb);
    content.x += hs;
    content.y += vs;
    return content;
}

/**
 * @brief      按壳交互标志重算控制器交互标志。
 * @details    **交互标志是唯一事实源**（对标 Qt：QPlainTextEdit 把交互
 *             标志存在控制器上，`setReadOnly` 直接改写控制器的标志——
 *             qplaintextedit.cpp:2606-2618：只读 ⇒ TextSelectableByMouse，
 *             否则 ⇒ TextEditorInteraction）。此前本库另有两条「壳侧」
 *             逻辑：① 标志为 0 时回落 TextEditorInteraction ⇒ 显式
 *             设成 `Qt::NoTextInteraction`(0) **完全无效**（控件仍可编辑）；
 *             ② 非只读就补 TextEditable ⇒ 显式设成 TextSelectableByMouse
 *             的调用方会被悄悄改回可编辑。两条都删掉，标志按原值下发。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
static void xpe_syncInteractionFlags(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    XTextControl_setTextInteractionFlags(self->m_control,
                                         (int)self->m_textInteractionFlags);
}

/**
 * @brief      经控制器公开 API 删除文档绝对区间 [start, end)。
 * @details    控制器缺口补偿：无公开 removeSelectedText，借
 *             setTextCursor（选区间）+ cut（删除选区）组合实现；剪贴板
 *             先存后还，保证对外无剪贴板副作用。撤销栈获得一条精确
 *             remove 命令（与控制器编辑管线一致）。
 * @param      self 目标控件；不可为 NULL（m_control 非空）。
 * @param      start 起始绝对位置（含）。
 * @param      end 结束绝对位置（排他）。
 * @return     无返回值。
 */
static void xpe_ctlRemoveRange(XPlainTextEdit* self, int start, int end)
{
    XTextControl* ctl;
    char* saved = NULL;
    const char* clip;
    if (!self || !self->m_control || end <= start) return;
    ctl = self->m_control;
    clip = XTextClipboard_getText();
    if (clip && clip[0]) {
        size_t n = XStrlen(clip);
        saved = (char*)XMalloc_System(n + 1);
        if (saved) XMemcpy(saved, clip, n + 1);
    }
    XTextControl_setTextCursor(ctl, start, end, false);
    XTextControl_cut(ctl);
    /* 还原剪贴板（getText 借用指针在 cut 写剪贴板后失效，故先拷贝）。 */
    XTextClipboard_setText(saved ? saved : "");
    if (saved) XFree_System(saved);
}

/**
 * @brief      UTF-8 文本保留末尾 max 行的起点。
 * @param      utf8 文本；不为 NULL。
 * @param      max 保留行数；> 0。
 * @return     保留区起点指针；行数不足 max 时返回原文本起点。
 */
static const char* xpe_tailStart(const char* utf8, int max)
{
    size_t len = XStrlen(utf8);
    size_t i = len;
    int found = 0;
    while (i > 0 && found < max) {
        --i;
        if (utf8[i] == 0x0A) ++found;
    }
    if (found < max) return utf8; /* 换行不足：行数 <= max，无需裁剪。 */
    return utf8 + i + 1;          /* utf8[i] 为第 max 个换行。 */
}

/**
 * @brief      块数上限裁剪（控制器 maximumBlockCount 缺口的壳级补偿）。
 * @details    超限丢弃最旧行：可编辑时走 xpe_ctlRemoveRange（保留撤销）；
 *             只读时撤销栈本就被控制器禁用（init 语义），整文重置
 *             裁剪。m_inTrim 防止裁剪引发的 textChanged 重入。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
static void xpe_enforceMaxBlockCount(XPlainTextEdit* self)
{
    XTextControl* ctl;
    int max;
    int count;
    int cutLen = 0;
    int i;
    char* text;
    if (!self || self->m_inTrim || !self->m_control) return;
    max = self->m_maxBlockCount;
    if (max <= 0) return;
    ctl = self->m_control;
    count = xpe_ctlBlockCount(ctl);
    if (count <= max) return;
    text = XTextControl_toPlainText(ctl);
    if (!text) return;
    for (i = 0; i < count - max; ++i) {
        const char* nl = XStrchr(text + cutLen, 0x0A);
        if (!nl) break;
        cutLen = (int)(nl - text) + 1;
    }
    self->m_inTrim = true;
    if (self->m_readOnly) {
        const char* tail = xpe_tailStart(text, max);
        if (tail != text) XTextControl_setPlainText(ctl, tail);
    } else if (cutLen > 0) {
        xpe_ctlRemoveRange(self, 0, cutLen);
    }
    self->m_inTrim = false;
    XFree_System(text);
}

/**
 * @brief      无选区时按码点粒度删除前一/后一码点（控制器缺口补偿）。
 * @details    XTextControl 的无选区 Backspace/Delete 为字节粒度（中文会
 *             残留残缺 UTF-8 序列），本函数按码点边界换算删除区间后走
 *             xpe_ctlRemoveRange；跨行（行首退格/行尾 Delete）交控制器
 *             处理（'\' + 'n' 恰为单字节，控制器删除精确）。
 * @param      self 目标控件；可为 NULL。
 * @param      backspace true = 删前一码点（Backspace）；false = 删后一
 *             码点（Delete）。
 * @return     已在本函数完成删除返回 true（事件不再转发控制器）；交由
 *             控制器处理（有选区/跨行/边界）返回 false。
 */
static bool xpe_eraseCodepoint(XPlainTextEdit* self, bool backspace)
{
    XTextControl* ctl = self ? self->m_control : NULL;
    int pos = 0;
    int anchor = 0;
    int line = 0;
    int col = 0;
    int lineLen = 0;
    int start;
    int end;
    char* lineText = NULL;
    XTextControlImValue value;
    if (!ctl) return false;
    XTextControl_textCursor(ctl, &pos, &anchor);
    if (pos != anchor) return false; /* 有选区：控制器整段删除本就精确。 */
    xpe_ctlPosToLineCol(ctl, pos, &line, &col);
    XMemset(&value, 0, sizeof(value));
    if (XTextControl_inputMethodQuery(
            ctl, (int)XInputMethodQuery_ImSurroundingText, -1, &value) &&
        value.type == 3 && value.text)
        lineText = value.text;
    if (lineText) lineLen = (int)XStrlen(lineText);
    if (col < 0) col = 0;
    if (col > lineLen) col = lineLen;
    start = pos;
    end = pos;
    if (backspace) {
        if (pos > 0 && col > 0 && lineText) {
            /* 按码点边界回退（与原壳实现 XTextUtf8_prevBoundary 语义
               一致）：整码点移除，不留残缺 UTF-8 续字节。 */
            int prev = (int)XTextUtf8_prevBoundary(lineText, (size_t)col);
            start = pos - (col - prev);
            end = pos;
        }
    } else {
        if (lineText && col < lineLen) {
            /* 按码点边界前进删除：整码点移除（同原壳实现语义）。 */
            int seq = XTextUtf8_seqLen(lineText + col, lineLen - col);
            if (seq > 0) {
                start = pos;
                end = pos + seq;
            }
        }
    }
    if (lineText) XFree_System(lineText);
    if (end <= start) return false; /* 行首退格/行尾 Delete：交控制器。 */
    xpe_ctlRemoveRange(self, start, end);
    return true;
}

/* ==================== 兼容镜像（供不可修改消费方 XTextEdit） ========== */

/**
 * @brief      重建行文本镜像 m_lines（权威在控制器，单向派生）。
 * @details    仅供既有消费方 XTextEdit 只读借用（xte_editorLineAt）；
 *             控制器 textChanged 时整体重建（O(文档长)，与消费方逐行
 *             绘制同级开销）。行数组内容与控制器 toPlainText 按 '\n'
 *             拆分逐一对应，恒至少一行。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
static void xpe_rebuildLinesMirror(XPlainTextEdit* self)
{
    char* text = NULL;
    const char* src;
    size_t start = 0;
    int64_t i;
    int64_t n;
    if (!self || !self->m_lines) return;
    if (self->m_control) text = XTextControl_toPlainText(self->m_control);
    src = text ? text : "";
    n = XVector_size_base((const XContainer*)self->m_lines);
    for (i = 0; i < n; ++i) {
        char** item = (char**)XVector_at_base(self->m_lines, i);
        if (item && *item) XFree_System(*item);
    }
    XVector_clear_base(self->m_lines);
    while (start <= XStrlen(src)) {
        const char* nl = XStrchr(src + start, 0x0A);
        size_t end = nl ? (size_t)(nl - (src + start)) : XStrlen(src + start);
        char* line = (char*)XMalloc_System(end + 1);
        if (!line) break;
        XMemcpy(line, src + start, end);
        line[end] = 0;
        /* 入容器失败（扩容/分离分配失败）时容器未接管元素：就地释放。 */
        if (!XVector_push_back_1_base(self->m_lines, &line)) {
            XFree_System(line);
            break;
        }
        if (!nl) break;
        start += end + 1;
    }
    if (text) XFree_System(text);
}

/**
 * @brief      撤销/重做可用哨兵栈镜像（XTextEdit 仅查询空/非空）。
 * @param      self 目标控件；可为 NULL。
 * @param      available 控制器 undoAvailable/redoAvailable 态。
 * @param      stack 哨兵栈（m_undoStack/m_redoStack）。
 * @return     无返回值。
 */
static void xpe_mirrorUndoState(XPlainTextEdit* self, bool available,
                                XVector* stack)
{
    if (!self || !stack) return;
    if (available) {
        if (XVector_size_base((const XContainer*)stack) == 0) {
            char* marker = NULL; /* 哨兵占位：内容不被任何消费方解引用。 */
            XVector_push_back_1_base(stack, &marker);
        }
    } else if (XVector_size_base((const XContainer*)stack) > 0) {
        XVector_clear_base(stack);
    }
}

/* ==================== 控制器信号转发槽（发射点唯一原则） ========== */

/** @brief 转发槽：textChanged（块数上限补偿 → 行镜像重建 → 壳信号）。 */
static void xpe_ctlTextChangedSlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    (void)args;
    if (!self) return;
    /* 控制器文本任一变更都会经 xtc_syncDocumentMirror 把文档整体按纯
     * 文本重建（XTextControl.c:1891-1906）⇒ 文档层此前由 appendHtml
     * 建立的字符格式不再有效。标注改由下次 appendHtml 重新留底。 */
    self->m_docRichSource = 0;
    xpe_enforceMaxBlockCount(self);
    xpe_rebuildLinesMirror(self);
    xpe_emitChanged(self);
}

/** @brief 转发槽：selectionChanged。 */
static void xpe_ctlSelectionChangedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    xpe_emitSelectionChanged((XPlainTextEdit*)receiver);
}

/** @brief 转发槽：cursorPositionChanged。 */
static void xpe_ctlCursorPositionChangedSlot(XObject* receiver, XVarList* args)
{
    (void)args;
    xpe_emitCursorPositionChanged((XPlainTextEdit*)receiver);
}

/** @brief 转发槽：undoAvailable(bool)（哨兵栈镜像 + 壳信号转发）。 */
static void xpe_ctlUndoAvailableSlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    if (!args || !self) return;
    XVarList_args_1(args, bool, value);
    xpe_mirrorUndoState(self, value, self->m_undoStack);
    xpe_emitBool(self, (size_t)XPlainTextEdit_undoAvailable_signal, value);
}

/** @brief 转发槽：redoAvailable(bool)（哨兵栈镜像 + 壳信号转发）。 */
static void xpe_ctlRedoAvailableSlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    if (!args || !self) return;
    XVarList_args_1(args, bool, value);
    xpe_mirrorUndoState(self, value, self->m_redoStack);
    xpe_emitBool(self, (size_t)XPlainTextEdit_redoAvailable_signal, value);
}

/** @brief 转发槽：copyAvailable(bool)。 */
static void xpe_ctlCopyAvailableSlot(XObject* receiver, XVarList* args)
{
    if (!args || !receiver) return;
    XVarList_args_1(args, bool, value);
    xpe_emitBool((XPlainTextEdit*)receiver,
                 (size_t)XPlainTextEdit_copyAvailable_signal, value);
}

/** @brief 转发槽：modificationChanged(bool)。 */
static void xpe_ctlModificationChangedSlot(XObject* receiver, XVarList* args)
{
    if (!args || !receiver) return;
    XVarList_args_1(args, bool, value);
    xpe_emitBool((XPlainTextEdit*)receiver,
                 (size_t)XPlainTextEdit_modificationChanged_signal, value);
}

/** @brief 转发槽：blockCountChanged(int)。 */
static void xpe_ctlBlockCountChangedSlot(XObject* receiver, XVarList* args)
{
    if (!args || !receiver) return;
    XVarList_args_1(args, int, value);
    xpe_emitInt((XPlainTextEdit*)receiver,
                (size_t)XPlainTextEdit_blockCountChanged_signal, value);
}

/** @brief 转发槽：updateRequest(rect) → 按内容矩形精确标脏（对标 Qt 6.8
 *         QPlainTextEditPrivate::repaintContents，qplaintextedit.cpp：
 *         内容矩形 adjusted(-1,-1,1,1) → intersected(视口在内容坐标系下的
 *         矩形) → 空矩形直接丢弃 → 平移回控件局部坐标 → updateRect）。
 *         控制器的整体重画载荷在 xtc_emitRect 已折成全文档矩形
 *         （XTextControl.c:1062-1068），∩ 视口后退化为整视口矩形，
 *         与 Qt updateViewport 同效。坐标换算与 xpe_toContentPos /
 *         xpe_inputMethodQueryImpl 的内容→控件映射互逆（x + 行左留白
 *         − 水平滚动、y − 垂直滚动）。原先丢弃矩形载荷整控件 update，
 *         光标闪烁/选区微动全被放大成整控件脏区（[rprof3] 实测
 *         blink 每拍 600x440=264K px）。 */
static void xpe_ctlUpdateRequestSlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    XAbstractScrollArea* base;
    XScrollBar* vsb;
    XScrollBar* hsb;
    XRect visible;
    XRect r;
    if (!args || !self) return;
    XVarList_args_1(args, XRect, rect);
    base = (XAbstractScrollArea*)self;
    vsb = XAbstractScrollArea_verticalScrollBar(base);
    hsb = XAbstractScrollArea_horizontalScrollBar(base);
    /* 视口在内容坐标系下的矩形（Qt visibleRect=(xOffset,yOffset,w,h)）；
       宽高取 xpe_viewportRect（滚动条收缩后口径）。 */
    XRect_init(&visible, hsb ? XScrollBar_value(hsb) : 0,
               vsb ? XScrollBar_value(vsb) : 0,
               xpe_viewportRect(self).width, xpe_viewportRect(self).height);
    r = XRect_adjusted(&rect, -1, -1, 1, 1);
    r = XRect_intersected(&r, &visible);
    if (XRect_isEmpty(&r)) return; /* 完全在视口外：不标脏（Qt 同款）。 */
    /* 内容坐标 → 控件局部：扣滚动、加行左留白。 */
    XRect_translate(&r, XPE_TEXT_LEFT - (hsb ? XScrollBar_value(hsb) : 0),
                    -(vsb ? XScrollBar_value(vsb) : 0));
    XWidget_updateRect((XWidget*)self, &r);
}

/** @brief 转发槽：documentSizeChanged → 内容尺寸联动（滚动区机制）。 */
static void xpe_updateWrapWidth(XPlainTextEdit* self);

static void xpe_ctlDocumentSizeSlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    if (!args || !self) return;
    XVarList_args_1(args, XSize, size);
    /* 折行宽先按当前视口收紧再报内容尺寸：竖条显隐翻转改变视口宽后，
     * 首个 documentSize 即把 textWidth 对齐视口，假水平溢出随之消失
     * （对标 Qt resizeEvent → setTextWidth(viewport width) 的收敛）。 */
    xpe_updateWrapWidth(self);
    /* 与原 xpe_afterChange 口径一致：高度附加 4px 绘制余量。 */
    XAbstractScrollArea_setContentSize((XAbstractScrollArea*)self,
                                       size.width, size.height + 4);
    XWidget_update((XWidget*)self);
}

/**
 * @brief      转发槽：visibilityRequest → 滚动条联动（控制器
 *             ensureCursorVisible 语义的壳级执行，对标 Qt 视图层
 *             ensureVisible；最小滚动量使光标矩形可见）。
 */
static void xpe_ctlVisibilitySlot(XObject* receiver, XVarList* args)
{
    XPlainTextEdit* self = (XPlainTextEdit*)receiver;
    XScrollBar* vsb;
    XScrollBar* hsb;
    if (!args || !self) return;
    XVarList_args_1(args, XRect, area);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (vsb) {
        int v = XScrollBar_value(vsb);
        int h = XWidget_height((XWidget*)self);
        if (area.y < v)
            v = area.y;
        else if (area.y + area.height > v + h)
            v = area.y + area.height - h;
        XScrollBar_setValue(vsb, v);
    }
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (hsb) {
        int hv = XScrollBar_value(hsb);
        int w = XWidget_width((XWidget*)self);
        if (area.x < hv)
            hv = area.x;
        else if (area.x + area.width > hv + w)
            hv = area.x + area.width - w;
        XScrollBar_setValue(hsb, hv);
    }
}

/** @brief 连接控制器信号 → 壳信号转发（发射点唯一：控制器发射，壳转接）。 */
static void xpe_connectControl(XPlainTextEdit* self)
{
    XObject* ctl;
    XObject* receiver;
    if (!self || !self->m_control) return;
    ctl = (XObject*)self->m_control;
    receiver = (XObject*)self;
#define XPE_CONNECT(sig, slot) \
    XObject_connect(ctl, (size_t)(sig), receiver, (slot), \
                      XConnectionType_Direct)
    XPE_CONNECT(XTextControl_textChanged_signal, xpe_ctlTextChangedSlot);
    XPE_CONNECT(XTextControl_selectionChanged_signal,
                xpe_ctlSelectionChangedSlot);
    XPE_CONNECT(XTextControl_cursorPositionChanged_signal,
                xpe_ctlCursorPositionChangedSlot);
    XPE_CONNECT(XTextControl_undoAvailable_signal, xpe_ctlUndoAvailableSlot);
    XPE_CONNECT(XTextControl_redoAvailable_signal, xpe_ctlRedoAvailableSlot);
    XPE_CONNECT(XTextControl_copyAvailable_signal, xpe_ctlCopyAvailableSlot);
    XPE_CONNECT(XTextControl_modificationChanged_signal,
                xpe_ctlModificationChangedSlot);
    XPE_CONNECT(XTextControl_blockCountChanged_signal,
                xpe_ctlBlockCountChangedSlot);
    XPE_CONNECT(XTextControl_updateRequest_signal, xpe_ctlUpdateRequestSlot);
    XPE_CONNECT(XTextControl_documentSizeChanged_signal,
                xpe_ctlDocumentSizeSlot);
    XPE_CONNECT(XTextControl_visibilityRequest_signal,
                xpe_ctlVisibilitySlot);
#undef XPE_CONNECT
}

/* ==================== 拖选边缘自动滚动（壳保留，100ms 启动） ======== */

/** @brief 停止自动滚动定时器。 */
static void xpe_autoScrollStop(XPlainTextEdit* self)
{
    if (!self) return;
    if (self->m_autoScrollTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_autoScrollTimer);
        self->m_autoScrollTimer = XTIMER_INVALID_ID;
    }
    self->m_autoScrollDir = 0;
}

/**
 * @brief      按指针位置更新自动滚动状态（拖选进行中且进入视口上下
 *             边缘带宽时以 100ms 间隔启动，对标 QTextEdit 的
 *             autoScrollTimer 启动间隔）。
 * @param      self 目标控件；可为 NULL。
 * @param      viewportPos 视口局部坐标（控件局部口径）。
 * @return     无返回值。
 */
static void xpe_autoScrollUpdate(XPlainTextEdit* self, const XPoint* viewportPos)
{
    int h;
    int dir = 0;
    if (!self || !viewportPos) return;
    h = XWidget_height((XWidget*)self);
    if (viewportPos->y < XPE_AUTO_SCROLL_EDGE)
        dir = -1;
    else if (viewportPos->y > h - XPE_AUTO_SCROLL_EDGE)
        dir = 1;
    if (dir == 0) {
        xpe_autoScrollStop(self);
        return;
    }
    self->m_autoScrollDir = dir;
    if (self->m_autoScrollTimer == XTIMER_INVALID_ID)
        self->m_autoScrollTimer = XObject_startTimer(
            (XObject*)self, XPE_AUTO_SCROLL_INTERVAL_MS, XTimerType_CoarseTimer);
}

/** @brief 自动滚动步进：按当前方向滚动一行。 */
static void xpe_autoScrollTick(XPlainTextEdit* self)
{
    XScrollBar* vsb;
    int lh;
    if (!self) return;
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (!vsb) return;
    lh = xpe_ctlLineHeight(self->m_control);
    if (lh <= 0) lh = XPE_FALLBACK_LINE_HEIGHT;
    XScrollBar_setValue(vsb, XScrollBar_value(vsb) +
                                 (self->m_autoScrollDir >= 0 ? lh : -lh));
}

/* ==================== 事件入口（视口→内容坐标 → 控制器路由） ======== */

/**
 * @brief      鼠标事件转发：拷贝事件并换算为内容坐标后投递控制器，
 *             随后把 accept/ignore 结果同步回原始事件（对标 Qt 事件
 *             结果透传；坐标平移对标 QPlainTextEdit 私有类的
 *             mapToContents）。
 * @param      self 目标控件；不可为 NULL（m_control 非空）。
 * @param      event 原始鼠标事件。
 * @return     无返回值。
 */
static void xpe_syncControlFont(XPlainTextEdit* self)
{
    XFont font;
    if (!self || !self->m_control) return;
    font = XWidget_font((XWidget*)self);
    XTextControl_setFont(self->m_control, &font);
    XClassDeinit(&font);
}

/**
 * @brief      按换行模式把折行宽度/列数下发控制器（对标 Qt
 *             QTextEditPrivate::relayoutDocument 的页面宽口径，
 *             qtextedit.cpp:1536-1544）。
 * @details    - WidgetWidth：折行宽 = 视口文本区宽（视口宽 - 行左留白）；
 *             - FixedPixelWidth：页面宽 = lineWrapColumnOrWidth（像素），
 *               折行宽同值（对标 qtextedit.cpp:1539-1541）；
 *             - FixedColumnWidth：页面宽**仍为视口宽**（列数只约束每行
 *               字符数，Qt 不把列数折算成像素，qtextedit.cpp:1542-1544
 *               的 else 分支 width = viewport->width()）；
 *             - NoWrap：清除定宽（-1），长行改由水平滚动/逐行裁剪承载。
 *             取值未变化时控制器 setTextWidth 幂等无操作。
 * @param      self 目标控件；可为 NULL。
 * @return     无返回值。
 */
static void xpe_updateWrapWidth(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    /* 列宽/像素宽先下发控制器（定宽两种模式的折行宽度来源；对标 Qt
       QTextEdit::setLineWrapColumnOrWidth → relayoutDocument）。 */
    XTextControl_setLineWrapColumnOrWidth(self->m_control,
                                          self->m_lineWrapColumnOrWidth);
    switch (self->m_wrapMode) {
    case (int)XPlainTextEditMode_FixedPixelWidth:
        /* 页面宽 = 给定像素宽（文本区宽口径；折行位置 = 行左留白 + 该值，
           对标 Qt「距文本框左边缘 w 像素处折行」，qtextedit.cpp:2535-2537
           ——Qt 侧另有文档边距 4px 的留白差）。 */
        XTextControl_setTextWidth(self->m_control,
                                  self->m_lineWrapColumnOrWidth > 0
                                      ? self->m_lineWrapColumnOrWidth
                                      : -1);
        break;
    case (int)XPlainTextEditMode_WidgetWidth:
    case (int)XPlainTextEditMode_FixedColumnWidth: {
        /* 对标 Qt：折行宽=viewport 宽（滚动条显隐收缩视口后随之收紧，
         * qplaintextedit.cpp 折行口径）。此前用控件全宽，竖条显示的
         * 16px 被计入折行宽，造成假水平溢出（水平条 max=14 常驻）。 */
        int w = self->m_base.m_viewport
                    ? XWidget_width(self->m_base.m_viewport) - XPE_TEXT_LEFT
                    : XWidget_width((XWidget*)self) - XPE_TEXT_LEFT;
        if (w < 1) w = 1;
        XTextControl_setTextWidth(self->m_control, w);
        break;
    }
    default:
        /* 对标 Qt textWidth = -1（无固定宽）：不软换行。 */
        XTextControl_setTextWidth(self->m_control, -1);
        break;
    }
}

static void xpe_forwardMouseEvent(XPlainTextEdit* self, XEvent* event)
{
    XMouseEvent translated;
    XMouseEvent* me = (XMouseEvent*)event;
    if (!self || !self->m_control) return;
    xpe_syncControlFont(self);
    translated = *me;
    translated.m_position = xpe_toContentPos(self, &me->m_position);
    XTextControl_processEvent(self->m_control, (XEvent*)&translated);
    if (XEvent_isAccepted((XEvent*)&translated))
        XEvent_accept(event);
    else
        XEvent_ignore(event);
}

/** @brief 鼠标按下：聚焦并把点击坐标换算后交控制器定位/选区。 */
static void VXPlainTextEdit_mousePressEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return;
    /* 焦点编排属壳（控制器无 widget 身份，对标 Qt 壳级取焦点）。 */
    XWidget_setFocus(self);
    if (edit->m_control) xpe_forwardMouseEvent(edit, event);
    XWidget_update(self);
}

/** @brief 鼠标移动：拖选扩展交控制器；按住拖选时维护边缘自动滚动。 */
static void VXPlainTextEdit_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XMouseEvent* me;
    if (!edit || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    me = (XMouseEvent*)event;
    if (edit->m_control) xpe_forwardMouseEvent(edit, event);
    if (me->m_buttons & (int)XMouseButton_LeftButton)
        xpe_autoScrollUpdate(edit, &me->m_position);
    else
        xpe_autoScrollStop(edit);
}

/** @brief 鼠标释放：停止边缘自动滚动并把收尾交控制器。 */
static void VXPlainTextEdit_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        return;
    xpe_autoScrollStop(edit);
    if (edit->m_control) xpe_forwardMouseEvent(edit, event);
}

/** @brief 鼠标双击：双击选词/三击判定起表交控制器。 */
static void VXPlainTextEdit_mouseDoubleClickEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK)
        return;
    if (edit->m_control) xpe_forwardMouseEvent(edit, event);
    XWidget_update(self);
}

/** @brief 焦点进出：转发控制器（光标可见性/闪烁/指示选区清理）并重绘。 */
static void VXPlainTextEdit_focusEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event) return;
    if (XEvent_type(event) == XEVENT_TYPE_FOCUS_IN ||
        XEvent_type(event) == XEVENT_TYPE_FOCUS_OUT) {
        if (edit->m_control) XTextControl_processEvent(edit->m_control, event);
        XWidget_update(self);
        XEvent_accept(event);
    }
}

/** @brief 输入法事件：提交/组合文本交控制器（只读壳级门禁保留）。 */
static void VXPlainTextEdit_inputMethodEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_INPUT_METHOD) return;
    /* 旧口径：只读不投递 IME（控制器对可选中文本的 IME 门禁更宽）。 */
    if (edit->m_readOnly || !edit->m_control) return;
    XTextControl_processEvent(edit->m_control, event);
    XEvent_accept(event);
}

#if XINPUTMETHOD_ON
/** @brief 基类默认查询复刻（对标 QWidget::inputMethodQuery 默认实现）。
 *  @note  基类实现为 XWidget.c 内部静态，虚槽重载后无法显式回调，按其
 *         文档契约逐项复刻：ImCursorRectangle=(w/2,0,1,h)、
 *         ImInputItemClipRectangle=控件矩形浮点副本、ImHints=hints、
 *         ImEnabled=isEnabled()&&!isReadOnly()（控制器缺席回退；
 *         init 已置 WA_InputMethodEnabled 位），其余查询项返回 NULL
 *         （等价无效 QVariant）。 */
static XVariant* xpe_inputMethodQueryBase(const XWidget* self,
                                          XInputMethodQuery query)
{
    if (!self) return NULL;
    switch (query) {
    case XInputMethodQuery_ImCursorRectangle: {
        XRectF rect;
        rect.x = (float)XWidget_width(self) / 2.0f;
        rect.y = 0.0f;
        rect.width = 1.0f;
        rect.height = (float)XWidget_height(self);
        return XVariant_create(&rect, sizeof(rect), XVariantType_User);
    }
    case XInputMethodQuery_ImInputItemClipRectangle: {
        XRect rect = XWidget_rect(self);
        XRectF rectF;
        rectF.x = (float)rect.x;
        rectF.y = (float)rect.y;
        rectF.width = (float)rect.width;
        rectF.height = (float)rect.height;
        return XVariant_create(&rectF, sizeof(rectF), XVariantType_User);
    }
    case XInputMethodQuery_ImHints: {
        int32_t value = (int32_t)XWidget_inputMethodHints(self);
        return XVariant_create(&value, sizeof(value), XVariantType_Int32);
    }
    case XInputMethodQuery_ImEnabled: {
        /* 控制器缺席时的壳回退：isEnabled()&&!isReadOnly()（Qt 净语义，
           同 XLineEdit 复刻口径）；控制器在场时 ImEnabled 由
           XTextControl_inputMethodQuery 按 TextEditable 旗标先行应答，
           不落本分支。 */
        bool enabled = XWidget_isEnabled(self) &&
                       !XPlainTextEdit_isReadOnly((const XPlainTextEdit*)self);
        return XVariant_create(&enabled, sizeof(enabled), XVariantType_Bool);
    }
    default:
        return NULL;
    }
}

/**
 * @brief      输入法查询实现（单参虚槽与两参重载共用；argument 透传给
 *             控制器）：委托控制器全枚举（对标 QPlainTextEdit::
 *             inputMethodQuery 转发 QTextDocument 控制层，使 IME 拿到
 *             真实光标矩形/环绕文本/选区态，而非基类兜底的居中假矩形）。
 * @details    控制器平铺结果转 XVariant（1 整数→Int32 / 2 布尔→Bool /
 *             3 文本→String / 4 矩形→User 的 XRectF）；矩形再按
 *             XPlainTextEdit_cursorRect 同口径做视口换算（+行左留白
 *             XPE_TEXT_LEFT、扣垂直/水平滚动取值），输出控件局部坐标
 *             （对标 Qt 平台输入法以焦点控件坐标系消费 ImCursorRectangle）。
 *             控制器缺席或无对应查询项时回落基类默认复刻；查询本身
 *             不修改控件状态。
 * @param      argument 控制器查询备用参数（文档绝对字节位置，<0=当前
 *             光标，见 XTextControl_inputMethodQuery）；单参虚槽传 -1。
 */
static XVariant* xpe_inputMethodQueryImpl(const XWidget* self,
                                          XInputMethodQuery query,
                                          int argument)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XTextControlImValue value;
    XVariant* var = NULL;
    if (!edit || !edit->m_control)
        return xpe_inputMethodQueryBase(self, query);
    XMemset(&value, 0, sizeof(value));
    if (!XTextControl_inputMethodQuery(edit->m_control, (int)query, argument,
                                       &value))
        return xpe_inputMethodQueryBase(self, query);
    switch (value.type) {
    case 1: {
        int32_t i = value.i;
        var = XVariant_create(&i, sizeof(i), XVariantType_Int32);
        break;
    }
    case 2: {
        bool b = value.b;
        var = XVariant_create(&b, sizeof(b), XVariantType_Bool);
        break;
    }
    case 3:
        /* 文本为堆拷贝（XString_toVariant_utf8 内部再拷，搬运后即释）。 */
        var = value.text ? XString_toVariant_utf8(value.text) : NULL;
        break;
    case 4: {
        /* 内容坐标 → 控件局部：行左留白与滚动扣除（与
           XPlainTextEdit_cursorRect 逐项同口径）。 */
        XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)edit);
        XScrollBar* hsb = XAbstractScrollArea_horizontalScrollBar(
            (XAbstractScrollArea*)edit);
        XRectF rectF;
        rectF.x = (float)(value.rect.x + XPE_TEXT_LEFT -
                          (hsb ? XScrollBar_value(hsb) : 0));
        rectF.y = (float)(value.rect.y -
                          (vsb ? XScrollBar_value(vsb) : 0));
        rectF.width = (float)value.rect.width;
        rectF.height = (float)value.rect.height;
        var = XVariant_create(&rectF, sizeof(rectF), XVariantType_User);
        break;
    }
    default:
        break;
    }
    /* 类别 3 的堆文本用后即释（XTextControlImValue 契约）。 */
    if (value.text) XFree_System(value.text);
    return var ? var : xpe_inputMethodQueryBase(self, query);
}

/** @brief 输入法查询虚槽（单参）：等价两参口径的「无备用参数」（arg=-1）。 */
static XVariant* VXPlainTextEdit_inputMethodQuery(const XWidget* self,
                                                  XInputMethodQuery query)
{
    return xpe_inputMethodQueryImpl(self, query, -1);
}
#endif /* XINPUTMETHOD_ON */

/** @brief 变体载荷是否可解释为「文档位置」：Int32 直接取值，User 的
 *         XPointF 按输入法点换算（与 XLineEdit_inputMethodQuery_2 同口径）。 */
#if XINPUTMETHOD_ON
static bool xpe_variantDocPos(const XPlainTextEdit* self,
                              const XVariant* argument, int* out)
{
    if (!self || !argument || !out) return false;
    if (XVariant_type((XVariant*)argument) == XVariantType_Int32 &&
        XVariant_dataSize((XVariant*)argument) == sizeof(int32_t)) {
        const void* data = XVariant_data((XVariant*)argument);
        if (!data) return false;
        XMemcpy(out, data, sizeof(int32_t));
        return true;
    }
    if (XVariant_type((XVariant*)argument) == XVariantType_User &&
        XVariant_dataSize((XVariant*)argument) == sizeof(XPointF)) {
        const void* data = XVariant_data((XVariant*)argument);
        XScrollBar* vsb;
        XScrollBar* hsb;
        XPoint content;
        XPointF pt;
        int hit;
        if (!data || !self->m_control) return false;
        XMemcpy(&pt, data, sizeof(pt));
        /* 控件局部点 → 控制器内容坐标（xpe_toContentPos 同款换算：
           扣行左留白、加滚动取值），再命中测试成文档绝对字节位置。 */
        vsb = XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)self);
        hsb = XAbstractScrollArea_horizontalScrollBar(
            (XAbstractScrollArea*)self);
        content.x = (int)pt.x - XPE_TEXT_LEFT +
                    (hsb ? XScrollBar_value(hsb) : 0);
        content.y = (int)pt.y + (vsb ? XScrollBar_value(vsb) : 0);
        /* 对标 QWidgetTextControl::cursorForPosition（qwidgettextcontrol.cpp:
           2398-2406）：点 → 文档位置用 **FuzzyHit**，落在文本区外时
           钳位到 0（Qt 的 `if (cursorPos == -1) cursorPos = 0;`）。 */
        hit = XTextControl_hitTest(self->m_control, &content,
                                   XTextControlHitTestAccuracy_FuzzyHit);
        *out = hit < 0 ? 0 : hit;
        return true;
    }
    return false;
}
#endif /* XINPUTMETHOD_ON */

XVariant* XPlainTextEdit_inputMethodQuery_2(const XPlainTextEdit* self,
                                            int property,
                                            const XVariant* argument)
{
#if XINPUTMETHOD_ON
    int argumentPos = -1;
    if (!xpe_variantDocPos(self, argument, &argumentPos))
        argumentPos = -1;
    /* XTextControl 只在位置族查询上把 argument 当「文档位置」消费；其余
       查询它把 argument 当长度上限，故非位置族一律按「无参数」（-1）
       转发——QWidgetTextControl::inputMethodQuery 同样只在
       ImCursorPosition/ImAbsolutePosition 上读 argument 的点
       （qwidgettextcontrol.cpp:2168-2205）。 */
    switch ((XInputMethodQuery)property) {
    case XInputMethodQuery_ImCursorPosition:
    case XInputMethodQuery_ImAbsolutePosition:
        break;
    default:
        argumentPos = -1;
        break;
    }
    return xpe_inputMethodQueryImpl((const XWidget*)self,
                                    (XInputMethodQuery)property, argumentPos);
#else
    (void)self;
    (void)property;
    (void)argument;
    return NULL;
#endif /* XINPUTMETHOD_ON */
}

#if XMENU_ON
/** @brief 右键菜单事件：弹出带位置的标准编辑菜单（位置敏感动作由点击点
 *         决定；弹出/DeleteOnClose 编排保留壳）。 */
static void VXPlainTextEdit_contextMenuEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XContextMenuEvent* ctx;
    XMenu* menu;
    XPoint global;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_CONTEXT_MENU) return;
    ctx = (XContextMenuEvent*)event;
    /* 带位置版（对标 Qt contextMenuEvent -> createStandardContextMenu(pos)）；
       壳入口做视口→内容平移，控制器据此灰化位置敏感动作。 */
    menu = XPlainTextEdit_createStandardContextMenu_2(
        edit, &ctx->m_position);
    if (!menu) return;
    global = XContextMenuEvent_globalPosition(ctx);
    XWidget_setAttribute((XWidget*)menu, XWidgetAttribute_DeleteOnClose,
                         true);
    XMenu_popup(menu, &global);
    XEvent_accept(event);
}
#endif /* XMENU_ON */

/**
 * @brief      键盘事件：交控制器路由（全选/复制快捷键、光标移动与
 *             Shift 扩展、Ctrl 编辑族、编辑原语）。无修饰 Backspace/
 *             Delete 先经壳级码点粒度补偿（控制器该两分支为字节粒度）。
 */
static void VXPlainTextEdit_keyPressEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XKeyEvent* ke;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    if (!edit->m_control) return;
    ke = (XKeyEvent*)event;
    if (!edit->m_readOnly &&
        (ke->m_key == (int)XKey_Backspace ||
         ke->m_key == (int)XKey_Delete) &&
        ((int)ke->m_modifiers &
         ~((int)XKeyboardModifier_ShiftModifier
           | (int)XKeyboardModifier_KeypadModifier)) == 0) {
        if (xpe_eraseCodepoint(edit, ke->m_key == (int)XKey_Backspace)) {
            XEvent_accept(event);
            XWidget_update(self);
            return;
        }
    }
    /* 对标 QPlainTextEdit::focusNextPrevChild（qplaintextedit.cpp:2095）：
       可编辑且 tabChangesFocus=false（默认）时 Tab 不作为输入也不作
       焦点遍历（Qt 侧 control 对 '\t' isAcceptableInput=false 忽略，
       focusNextPrevChild 恒返回 false，Tab 空消费）；置位时保持事件
       未接受，交 XWidget 默认 Tab 焦点遍历移焦（Qt 的
       QAbstractScrollArea::focusNextPrevChild 语义）。 */
    if (!edit->m_readOnly && !edit->m_tabChangesFocus &&
        (ke->m_key == (int)XKey_Tab || ke->m_key == (int)XKey_Backtab) &&
        ((int)ke->m_modifiers &
         ~((int)XKeyboardModifier_ShiftModifier
           | (int)XKeyboardModifier_KeypadModifier)) == 0) {
        XEvent_accept(event);
        return;
    }
    xpe_syncControlFont(edit);
    XTextControl_processEvent(edit->m_control, event);
}

/** @brief 变更事件（对标 QPlainTextEdit::event 的字体分支，
 *         qplaintextedit.cpp:2297-2299 `case QEvent::FontChange:
 *         d->control->document()->setDefaultFont(font())`——Qt 对
 *         FontChange/ApplicationFontChange **立即**下发文档缺省字体，
 *         不是等绘制/输入才补。本库控制器字体即文档缺省字体载体，故
 *         FontChange 同步 XTextControl_setFont（XLineEdit 的
 *         VXLineEdit_changeEvent 同款，qlineedit.cpp 口径）；缺此分支则
 *         改字体后 cursorRect 等度量 API 在无头查询下读旧字体行高
 *         （与 cursorForPosition 的查询入口同步口径断裂）。 */
static void VXPlainTextEdit_changeEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    if (!edit || !event) return;
    if (XEvent_type(event) == XEVENT_TYPE_FONT_CHANGE)
        xpe_syncControlFont(edit);
    XClass_Parent(XWidget, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 绘制：壳画背景/凹陷边框/占位文本，正文/选区/光标/IME 下划线
 *         由控制器 XTextControl_draw 在内容坐标绘制（translate 互逆）。 */
static void VXPlainTextEdit_paintEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XScrollBar* vsb;
    XRect clipRect; /* PAINT 脏区（控件局部、钳制后；正文行范围限幅复用）。 */
    int scroll = 0;
    uint32_t placeholder;
    if (!edit || !event) return;
    xpe_syncControlFont(edit);
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (vsb) scroll = XScrollBar_value(vsb);
    /* 占位文本色：调色板 PlaceholderText 角色（对标 Qt 占位色取自
       palette().placeholderText()；未设置时回落 Mid 灰）。 */
    placeholder = xpe_color(edit, XPaletteColorRole_PlaceholderText);
    if (placeholder == 0u)
        placeholder = xpe_color(edit, XPaletteColorRole_Mid);
    /* 绘制范围 = 事件脏区（非 PAINT 入口退化为整控件）：背景填充、
       边框、行绘制全部限幅在脏区内，避免小区域刷新（性能浮层/光标
       闪烁）触发整页文本重绘。 */
    {
        int pw = XWidget_width(self);
        int ph = XWidget_height(self);
        if (event && XEvent_type(event) == XEVENT_TYPE_PAINT)
            clipRect = XPaintEvent_rect((const XPaintEvent*)event);
        else
            XRect_init(&clipRect, 0, 0, pw, ph);
        if (clipRect.x < 0) { clipRect.width += clipRect.x; clipRect.x = 0; }
        if (clipRect.y < 0) { clipRect.height += clipRect.y; clipRect.y = 0; }
        if (clipRect.x + clipRect.width > pw) clipRect.width = pw - clipRect.x;
        if (clipRect.y + clipRect.height > ph)
            clipRect.height = ph - clipRect.y;
        if (clipRect.width > 0 && clipRect.height > 0)
        {
            XPainter_setClipRect(&painter, &clipRect,
                                 XPainterClipOperation_ReplaceClip);
            /* 背景：视口**恒填调色板 Base**（对标 Qt：视口由
             * QAbstractScrollAreaPrivate::init 置 backgroundRole=Base +
             * autoFillBackground=true，qabstractscrollarea.cpp:252-253，
             * QPlainTextEdit 构造再重申 viewport->setBackgroundRole(Base)，
             * qplaintextedit.cpp:788）⇒ backgroundVisible=false 就是
             * 「正常不透明纸面」，不是透出父控件。
             * 开关只管**文档末行以下**：true 时该区域补 palette window
             * 色，让「文档区（Base）」与「空区（Window）」可辨
             * （qplaintextedit.cpp:2014-2016：`if (backgroundVisible() &&
             * !block.isValid() && offset.y() <= er.bottom() ...)
             * painter.fillRect(QRect(QPoint(er.left(), offset.y()),
             * er.bottomRight()), palette().window())`；缺省 false，
             * qplaintextedit.cpp:730）。文档高于视口时末行以下无空区 ⇒
             * 自然不填。缺省值差异（Qt false / 本库 true）另行登记，
             * 本处只对齐两态绘制语义。 */
            {
                uint32_t base = xpe_color(edit, XPaletteColorRole_Base);
                if (base == 0u) base = 0xFFFFFFFFu;
                XPainter_fillRect(&painter, &clipRect, base);
                if (edit->m_backgroundVisible && edit->m_control) {
                    int endY = 0;
                    int blocks = XTextControl_blockCount(edit->m_control);
                    if (blocks > 0) {
                        XRect last = XTextControl_blockBoundingRect(
                            edit->m_control, blocks - 1);
                        /* 内容坐标末行下沿 → 视口坐标（与正文绘制
                           translate(…, -scroll) 互逆）。 */
                        endY = last.y + last.height;
                    }
                    endY -= scroll;
                    /* Qt 的第二条件（qplaintextedit.cpp:2015）：
                     * `centerOnScroll() || vbar->maximum() ==
                     * vbar->minimum()`——内容可滚动时（文档高于视口）末行
                     * 以下不补 window（滚动到底露出的文档余量保持 Base）；
                     * 仅内容不可滚动、或 centerOnScroll 放宽了滚动范围时
                     * 才补。 */
                    if (edit->m_centerOnScroll || !vsb ||
                        XScrollBar_maximum(vsb) ==
                            XScrollBar_minimum(vsb)) {
                        int top = endY > clipRect.y ? endY : clipRect.y;
                        int bottom = clipRect.y + clipRect.height;
                        if (top < bottom) {
                            uint32_t win = xpe_color(
                                edit, XPaletteColorRole_Window);
                            if (win == 0u) win = base;
                            XPainter_fillRect(&painter,
                                &(XRect){clipRect.x, top, clipRect.width,
                                         bottom - top}, win);
                        }
                    }
                }
            }
            /* 边框：上/左 dark、下/右 light 的凹陷框
               （对标 QAbstractScrollArea 默认 StyledPanel|Sunken，与
               XLineEdit 手绘回退同款）。 */
            {
                uint32_t dark = xpe_color(edit, XPaletteColorRole_Dark);
                uint32_t light = xpe_color(edit, XPaletteColorRole_Light);
                if (dark == 0u) dark = 0xFF808080u;
                if (light == 0u) light = 0xFFE0E0E0u;
                XPainter_fillRect(&painter, &(XRect){0, 0, pw, 1}, dark);
                XPainter_fillRect(&painter, &(XRect){0, 0, 1, ph}, dark);
                XPainter_fillRect(&painter,
                    &(XRect){0, ph - 1, pw, 1}, light);
                XPainter_fillRect(&painter,
                    &(XRect){pw - 1, 0, 1, ph}, light);
            }
        }
    }
    /* 占位文本：空内容灰显（空判定读控制器，绘制属壳）。
       注：旧自绘路径的"滚动视口∩事件脏区"行范围限幅已按画像取证的
       结论在下方正文绘制入口恢复（视口∩PAINT 矩形交给控制器的行
       范围折算），委托结构与该限幅并存，不再是待办。 */
    if (xpe_documentEmpty(edit) && edit->m_placeholder &&
        XString_toUtf8(edit->m_placeholder) &&
        XString_toUtf8(edit->m_placeholder)[0] != 0) {
        XFont font = XWidget_font(self);
        XPainter_setFont(&painter, &font);
        XClassDeinit(&font);
        XPainter_drawText(&painter, 4, 14,
                          XString_toUtf8(edit->m_placeholder), placeholder);
    }
    /* 正文绘制入口：平移行左留白与垂直/水平滚动后交控制器
       （选区高亮/额外选择集/锚点/IME 下划线/闪烁光标由控制器绘制）。
       平移量与 xpe_toContentPos/cursorRect 的映射互逆：内容 X = 视口 X
       - 行左留白 + 水平滚动（此前仅平移垂直滚动，NoWrap 长行水平
       滚动条不动正文，与 Qt 视口平移不符）。 */
    if (edit->m_control) {
        XRect content;
        XScrollBar* hsb;
        int hs = 0;
        hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
        if (hsb) hs = XScrollBar_value(hsb);
        XPainter_translate(&painter, (float)(XPE_TEXT_LEFT - hs),
                           (float)-scroll);
        XRect_init(&content, hs, scroll, XWidget_width(self),
                   XWidget_height(self));
        /* 行范围限幅（视口 ∩ PAINT 脏区，对标 Qt 6.8
           QPlainTextEdit::paintEvent 按 er 过滤可见 block——
           qplaintextedit.cpp:1940 `r.bottom() >= er.top() &&
           r.top() <= er.bottom()`；控制器 XTextControl_draw 用 rect
           的 y/height 折算行循环范围，XTextControl.c:4025-4032）。
           脏区映射到内容坐标与 xpe_toContentPos 同式（x − 行左留白
           + 水平滚动、y + 垂直滚动）；画布全幅的 grab/非 PAINT 入口
           （clipRect=全控件）相交后仍是全视口，行为不变。XTextControl_draw
           对 rect==NULL 保持全文档绘制（离屏/对齐测试路径，不动）。 */
        {
            XRect clipContent;
            XRect_init(&clipContent, clipRect.x - XPE_TEXT_LEFT + hs,
                       clipRect.y + scroll, clipRect.width,
                       clipRect.height);
            content = XRect_intersected(&content, &clipContent);
        }
        if (!XRect_isEmpty(&content))
            XTextControl_draw(edit->m_control, &painter, &content);
    }
    XPainter_deinit(&painter);
}

/** @brief 定时器：拖选边缘自动滚动步进（其余交父类链处理）。 */
static void VXPlainTextEdit_timerEvent(XObject* object, XTimerEvent* event)
{
    XPlainTextEdit* self = (XPlainTextEdit*)object;
    if (!self || !event) return;
    if (XTimerEvent_timerId(event) == self->m_autoScrollTimer) {
        xpe_autoScrollTick(self);
        XEvent_accept((XEvent*)event);
        return;
    }
    XClass_Parent(XAbstractScrollArea, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(object, event);
}

/** @brief 尺寸变化：父类完成视口/滚动条几何联动后重发折行宽度
 *         （对标 Qt WidgetWidth 模式 resize → 文档 textWidth 重设）。 */
static void VXPlainTextEdit_resizeEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XClass_Parent(XAbstractScrollArea, EXWidget_ResizeEvent,
                  XWidgetEventSlot)(self, event);
    if (edit) xpe_updateWrapWidth(edit);
}

/** @brief 滚轮 → 滚动条步进（同 XScrollArea.c:150 复扫 r2 #48 口径：
 *         主导轴选条、value −= steps*3*20（正角度=滚向内容开头减小值）。
 *         此前继承基类 VX_asa_wheelEvent 的 stepBy(steps*3)：符号与
 *         Qt scrollByDelta 相反且单步缺省 1px，下滚零位移。setValue
 *         内部钳位，valueChanged → scrollContentsBy → 重绘链既有。 */
static void VXPlainTextEdit_wheelEvent(XWidget* self, XEvent* event)
{
    XPlainTextEdit* edit = (XPlainTextEdit*)self;
    XAbstractScrollArea* base;
    XScrollBar* bar;
    XPoint delta;
    int steps;
    int value;
    if (!edit || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
#if XWINDOWEVENT_ON
    delta = XWheelEvent_angleDelta((XWheelEvent*)event);
#else
    delta.x = 0;
    delta.y = 0;
#endif
    {
        int ay = delta.y >= 0 ? delta.y : -delta.y;
        int ax = delta.x >= 0 ? delta.x : -delta.x;
        base = (XAbstractScrollArea*)edit;
        if (ax > ay) {
            steps = -(delta.x / 120); /* 横向取反（Qt scrollByDelta）。 */
            bar = XAbstractScrollArea_horizontalScrollBar(base);
        } else {
            steps = delta.y / 120;
            bar = XAbstractScrollArea_verticalScrollBar(base);
        }
    }
    if (steps == 0 || !bar) {
        XEvent_accept(event);
        return;
    }
    value = XScrollBar_value(bar) - steps * 3 * 20;
    XScrollBar_setValue(bar, value);
    XEvent_accept(event);
}

static void VXPlainTextEdit_scrollContentsBy(XAbstractScrollArea* self, int dx, int dy)
{
    XPlainTextEdit* edit;
    XRect r;

    (void)dx;
    XWidget_update((XWidget*)self);
    edit = (XPlainTextEdit*)self;
    if (edit) {
        r = xpe_viewportRect(edit);
        XPlainTextEdit_updateRequest_signal(edit, &r, dy);
    }
}

/* 资源加载虚槽的**基类缺省实现**（对标 QPlainTextEdit::loadResource 缺省
 * 行为，qplaintextedit.cpp:1832-1837）；挂表见 class_init，定义见本文件
 * 后段「XPlainTextEdit_loadResource」处。 */
static XVariant* VXPlainTextEdit_loadResource(XPlainTextEdit* self, int type,
                                               const char* name);

static void VXPlainTextEdit_deinit(XPlainTextEdit* self)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    xpe_autoScrollStop(self);
    if (self->m_control) {
        /* 行存储/撤销栈/文档镜像/锚点等所有权在控制器，随其销毁。 */
        XClassDelete((XClass*)self->m_control);
        self->m_control = NULL;
    }
    if (self->m_lines) {
        /* 兼容镜像行缓冲随壳释放（哨兵栈条目为 NULL，不需释放）。 */
        n = XVector_size_base((const XContainer*)self->m_lines);
        for (i = 0; i < n; ++i) {
            char** item = (char**)XVector_at_base(self->m_lines, i);
            if (item && *item) XFree_System(*item);
        }
        XClassDelete(self->m_lines);
        self->m_lines = NULL;
    }
    if (self->m_undoStack) {
        XClassDelete(self->m_undoStack);
        self->m_undoStack = NULL;
    }
    if (self->m_redoStack) {
        XClassDelete(self->m_redoStack);
        self->m_redoStack = NULL;
    }
    if (self->m_placeholder) {
        XClassDelete(self->m_placeholder);
        self->m_placeholder = NULL;
    }
    if (self->m_documentTitle) {
        XClassDelete(self->m_documentTitle);
        self->m_documentTitle = NULL;
    }
    if (self->m_extraSelCache) {
        /* 条目为纯值结构，无堆内成员，整体销毁即可。 */
        XClassDelete(self->m_extraSelCache);
        self->m_extraSelCache = NULL;
    }
    XClass_Deinit_Parent(XAbstractScrollArea, (XAbstractScrollArea*)self);
}

XVtable* XPlainTextEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XPlainTextEdit)
    XVTABLE_INHERIT_XCLASS(XAbstractScrollArea);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXPlainTextEdit_keyPressEvent);
    /* 变更事件虚槽：FontChange 立即同步控制器字体（qplaintextedit.cpp:
       2297-2299 口径，XLineEdit 同款；见 VXPlainTextEdit_changeEvent）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXPlainTextEdit_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXPlainTextEdit_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXPlainTextEdit_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VXPlainTextEdit_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseDoubleClickEvent, VXPlainTextEdit_mouseDoubleClickEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXPlainTextEdit_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent, VXPlainTextEdit_focusEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent, VXPlainTextEdit_focusEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodEvent, VXPlainTextEdit_inputMethodEvent);
#if XINPUTMETHOD_ON
    /* 输入法查询虚槽：委托控制器真实状态（对标 QPlainTextEdit::
       inputMethodQuery 转发文档控制层；基类兜底只回居中假矩形）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery, VXPlainTextEdit_inputMethodQuery);
#endif /* XINPUTMETHOD_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ContextMenuEvent, VXPlainTextEdit_contextMenuEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXPlainTextEdit_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VXPlainTextEdit_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VXPlainTextEdit_wheelEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ScrollContentsBy, VXPlainTextEdit_scrollContentsBy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXPlainTextEdit_deinit);
    /* 〔2026-11-21 开放〕loadResource 由普通函数提为**虚槽**（Qt 侧即
     * virtual，qplaintextedit.h:121）⇒ 派生控件可提供自己的资源来源。
     * 此前普通函数 ⇒ 派生类无法覆写 ⇒ 矩阵 §2 登记的「能力面缺口」。
     * 缺省行为逐条不变（恒 NULL，等价 Qt 的无效 QVariant，
     * qplaintextedit.cpp:1832-1837）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXPlainTextEdit_LoadResource,
                             VXPlainTextEdit_loadResource);
    return XVTABLE_DEFAULT;
}

void XPlainTextEdit_init(XPlainTextEdit* self, XWidget* parent, XWidgetFlags flags)
{
    XSize hint;
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractScrollArea_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XPlainTextEdit);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_wrapMode = (int)XPlainTextEditMode_WidgetWidth;
    /* 定宽换行宽度/列数缺省 0（对标 QTextEdit::lineWrapColumnOrWidth
       缺省值 0，qtextedit.cpp:90）。 */
    self->m_lineWrapColumnOrWidth = 0;
    self->m_undoEnabled = true;
    self->m_backgroundVisible = true;
    /* 交互标志缺省 = 「可编辑的编辑器组合」= XTextControlInteraction 的
       TextEditorInteraction（Mouse|Keyboard|LinksByKeyboard）**加**
       TextEditable 位 ⇒ 0x1B。**注意本库的 TextEditorInteraction 与 Qt 的
       同名常量位组合不同**（Qt 的 TextEditorInteraction = Mouse|Keyboard|
       Editable = 0x13，Qt 不含 Links 位；qnamespace.h 的
       TextEditorInteraction 定义）⇒ Qt 侧缺省 19、X 侧 27（多一个
       「键盘可开链接」位——X 的扩展）。控制器侧的键入/剪贴板路径以
       TextEditable 位为准（XTextControl.c 的 keyPress/paste 分支）⇒
       缺省必须带该位。此前本库缺省留 0 ⇒ getter 回读 0（与 Qt 的 19 不符），
       且靠「0 ⇒ 回落默认组合 + 非只读补 TextEditable」兜底 ⇒ 显式
       NoTextInteraction(0) 完全无效。 */
    self->m_textInteractionFlags = (uint8_t)
        (XTextControlInteraction_TextEditorInteraction |
         XTextControlInteraction_TextEditable);
    self->m_tabStopDistance = 80.0; /* 对标 QPlainTextEdit 默认（探针 80.0）。 */
    /* 断行规则缺省 WordWrap（对标 QPlainTextEdit 默认
       QTextOption::WordWrap：CJK 逐字可断、Latin 按词边界）。 */
    self->m_wordWrapMode = (int)XTextControlWrap_WordWrap;
    self->m_documentTitle = XString_create();
    self->m_extraSelCache = XVector_Create(XPlainTextEditExtraSelection);
    self->m_autoScrollTimer = XTIMER_INVALID_ID;
    /* 兼容镜像：行文本数组 + 撤销/重做哨兵栈（仅供既有消费方
       XTextEdit 只读查询；权威状态在控制器）。 */
    self->m_lines = XVector_Create(char*);
    self->m_undoStack = XVector_Create(char*);
    self->m_redoStack = XVector_Create(char*);
    /* 单空行初始文档（与控制器初始文档一致）。 */
    if (self->m_lines) {
        char* empty = (char*)XMalloc_System(1);
        if (empty) {
            empty[0] = '\0';
            /* 入容器失败时容器未接管元素：就地释放防泄漏。 */
            if (!XVector_push_back_1_base(self->m_lines, &empty))
                XFree_System(empty);
        }
    }
    /* 私有文本控制器：init 创建（deinit 销毁），承载行模型/光标选区/
       撤销重做/IME/命中测试/菜单数据源（对标 Qt control 私有指针）。 */
    self->m_control = XTextControl_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (self->m_control) {
        XPalette palette;
        XFont font;
        xpe_syncInteractionFlags(self);
        /* 调色板/字体下发控制器（绘制取色与行高/基线度量随字体刷新）。 */
        palette = XWidget_palette((XWidget*)self);
        XTextControl_setPalette(self->m_control, &palette);
        font = XWidget_font((XWidget*)self);
        /* setFont 深拷贝字体（含 m_family/m_styleName），壳的深拷贝副本
           用完即释放。 */
        XTextControl_setFont(self->m_control, &font);
        XClassDeinit((XClass*)&font);
        /* 换行开关/断行规则下发控制器（折行行为由控制器承载）。 */
        XTextControl_setLineWrapMode(self->m_control, self->m_wrapMode);
        XTextControl_setWordWrapMode(self->m_control, self->m_wordWrapMode);
        xpe_connectControl(self);
    }
    /* 对标 QPlainTextEditPrivate::init 的 StrongFocus（qplaintextedit.cpp:790）：
       无焦点策略时键盘事件永远到不了控件，编辑功能名存实亡。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_StrongFocus);
    /* 输入法接入自标注（对标 QPlainTextEditPrivate::init 的
       qplaintextedit.cpp:792-793）：置 WA_InputMethodEnabled 位（虚拟
       键盘守护接受判据之一；opt-out=setAttribute(14,false)）并自标注
       ImhMultiLine 软提示（多行布局/回车换行判据；用户
       setInputMethodHints 可整体覆盖）。只读态由 ImEnabled 查询实时判
       ——控制器在场时按 TextEditable 旗标（XTextControl_inputMethodQuery），
       控制器缺席按壳回退 isEnabled()&&!isReadOnly()。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_InputMethodEnabled,
                         true);
    XWidget_setInputMethodHints((XWidget*)self, XInputMethodHint_MultiLine);
    XWidget_resize(self, 240, 180);
    hint.width = 240;
    hint.height = 180;
    XWidget_setSizeHint((XWidget*)self, &hint);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] Qt QPlainTextEdit/
     * QTextEdit 不自设 sizeHint（继承 QAbstractScrollArea 的
     * viewport+滚动条口径，qabstractscrollarea.cpp:1426-1442），
     * minimumSizeHint 亦继承同族（:1405-1419）——本类基类
     * XAbstractScrollArea 已按该口径补齐；此处把本类显式尺寸同步为
     * 最小下界（此前 min=0，竖排收缩时可被压塌至不可见）。 */
    XWidget_setMinimumSizeHint((XWidget*)self, &hint);
    /* 初始几何就绪后下发折行宽度（WidgetWidth = 视口文本区宽）。 */
    xpe_updateWrapWidth(self);
}

XPlainTextEdit* XPlainTextEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags)
{
    XPlainTextEdit* self = (XPlainTextEdit*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XPlainTextEdit_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 公共 API ==================== */

void XPlainTextEdit_setPlainText(XPlainTextEdit* self, const char* utf8)
{
    const char* tail = utf8;
    char* heapCopy = NULL;
    if (!self || !self->m_control) return;
    /* 块数上限：装载前裁剪保留末尾 max 行（与原 xpe_afterChange 超限
       丢弃最旧行口径一致，避免控制器装载后再裁）。 */
    if (utf8 && self->m_maxBlockCount > 0) {
        const char* start = xpe_tailStart(utf8, self->m_maxBlockCount);
        if (start != utf8) {
            size_t n = XStrlen(start);
            heapCopy = (char*)XMalloc_System(n + 1);
            if (heapCopy) {
                XMemcpy(heapCopy, start, n + 1);
                tail = heapCopy;
            }
        }
    }
    XTextControl_setPlainText(self->m_control, tail);
    if (heapCopy) XFree_System(heapCopy);
}

char* XPlainTextEdit_toPlainText(const XPlainTextEdit* self)
{
    if (!self || !self->m_control) {
        char* out = (char*)XMalloc_System(1);
        if (out) out[0] = '\0';
        return out;
    }
    return XTextControl_toPlainText(self->m_control);
}

/** @brief 垂直滚动是否已在底部（Qt atBottom 口径：滚动值 == 最大值）。 */
static bool xpe_isAtBottom(XPlainTextEdit* self)
{
    XScrollBar* vsb;
    if (!self) return true;
    vsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)self);
    if (!vsb) return true;
    return XScrollBar_value(vsb) >= XScrollBar_maximum(vsb);
}

/** @brief 滚到底（Qt：`d->vbar->setValue(d->vbar->maximum())`）。 */
static void xpe_scrollToBottom(XPlainTextEdit* self)
{
    XScrollBar* vsb;
    if (!self) return;
    vsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)self);
    if (!vsb) return;
    XScrollBar_setValue(vsb, XScrollBar_maximum(vsb));
}

void XPlainTextEdit_appendPlainText(XPlainTextEdit* self, const char* utf8)
{
    bool atBottom;
    if (!self || !self->m_control || !utf8) return;
    /* 对标控制器 append 语义：文末新起一段插入，光标不动（Qt 一致）。 */
    atBottom = xpe_isAtBottom(self);
    XTextControl_appendPlainText(self->m_control, utf8);
    xpe_enforceMaxBlockCount(self);
    /* 对标 Qt QPlainTextEdit::appendPlainText（qplaintextedit.cpp:2985-3045
     * → QPlainTextEditPrivate::append）：**追加前若已在底部则追加后滚到底**
     * （Qt 的 atBottom ⇒ `d->vbar->setValue(d->vbar->maximum())`；Qt 文档
     * 明说这是「日志窗口」的用法，:1073-1076）⇒ 新追加的行始终可见。
     * 此前本库只插入不滚动 ⇒ 追加的内容落在视口外看不见。 */
    if (atBottom) xpe_scrollToBottom(self);
}

void XPlainTextEdit_insertPlainText(XPlainTextEdit* self, const char* utf8)
{
    if (!self || !self->m_control || !utf8) return;
    XTextControl_insertPlainText(self->m_control, utf8);
    /* 对标 Qt：插入后光标保持可见（QPlainTextEdit 键入/插入路径的
     * ensureCursorVisible 语义）。此前视口滞留顶部：插入多行后光标在
     * 末尾而视口不跟随，滚轮上滚在 value=0 端点钳位呈零位移。 */
    XTextControl_ensureCursorVisible(self->m_control);
}

void XPlainTextEdit_clear(XPlainTextEdit* self)
{
    /* 对标 QPlainTextEdit::clear（qplaintextedit.cpp clear → control->clear
     * → 公开 QTextDocument::clear）：C10 起走 XTextControl_clear，额外选择集
     * 清空 + 内容重置 + **资源登记表一并清**（qtextdocument.cpp:371-376）。 */
    if (!self || !self->m_control) return;
    XTextControl_clear(self->m_control);
}

bool XPlainTextEdit_isReadOnly(const XPlainTextEdit* self)
{
    /* 对标 Qt QPlainTextEdit::isReadOnly（qplaintextedit.cpp:2600-2604）：
     *   `return !(d->control->textInteractionFlags() & Qt::TextEditable);`
     *   ⇒ **只读没有独立开关**，由交互标志派生 ⇒ 显式把标志设成
     *   NoTextInteraction / TextSelectableByMouse 时 isReadOnly() 变 true。
     * 本库的 m_readOnly 退化为**镜像**（供复制/剪切/粘贴等路径判用），
     * 由 setReadOnly / setTextInteractionFlags 两处同步。 */
    if (!self) return false;
    return !(self->m_textInteractionFlags
             & (int)XTextControlInteraction_TextEditable);
}

void XPlainTextEdit_setReadOnly(XPlainTextEdit* self, bool readOnly)
{
    uint8_t want;
    if (!self) return;
    want = readOnly
        ? (uint8_t)XTextControlInteraction_TextSelectableByMouse
        : (uint8_t)(XTextControlInteraction_TextEditorInteraction |
                    XTextControlInteraction_TextEditable);
    /* 判据用**标志**（唯一事实源）而不是 m_readOnly 镜像：显式
     * setTextInteractionFlags(0) 已把镜像置成只读，此时 setReadOnly(true)
     * 若按镜像早退，标志就不会被改写成 Qt 的 TextSelectableByMouse
     * （qplaintextedit.cpp:2606-2618 要求 setReadOnly **总是**改写标志）。 */
    if (self->m_textInteractionFlags == want && self->m_readOnly == readOnly)
        return;
    self->m_readOnly = readOnly;
    /* 对标 Qt：setReadOnly **改写交互标志**（只读 ⇒ TextSelectableByMouse；
     * 否则 ⇒ 可编辑的编辑器组合，qplaintextedit.cpp:2606-2618）⇒
     * ① textInteractionFlags() 回读得到的是改写后的值（Qt 同款）；
     * ② 只读真正生效（可编辑组合自带 TextEditable 位，此前「只读剥掉
     *    TextEditable」的注释与实现不符 ⇒ 只读映射形同虚设）。 */
    self->m_textInteractionFlags = want;
    xpe_syncInteractionFlags(self);
}

int XPlainTextEdit_lineWrapMode(const XPlainTextEdit* self)
{
    return self ? self->m_wrapMode : 0;
}

void XPlainTextEdit_setLineWrapMode(XPlainTextEdit* self, int mode)
{
    if (!self || self->m_wrapMode == mode) return;
    self->m_wrapMode = mode;
    /* 对标 QPlainTextEdit::setLineWrapMode：开关下发控制器（重布局 +
       documentSize/updateRequest 通知），并同步折行宽度
       （WidgetWidth=视口文本区宽 / FixedPixelWidth=给定像素宽 /
       FixedColumnWidth=视口宽+列数约束 / NoWrap=清除定宽）。 */
    if (self->m_control) XTextControl_setLineWrapMode(self->m_control, mode);
    xpe_updateWrapWidth(self);
    XWidget_update((XWidget*)self);
}

int XPlainTextEdit_lineWrapColumnOrWidth(const XPlainTextEdit* self)
{
    return self ? self->m_lineWrapColumnOrWidth : 0;
}

void XPlainTextEdit_setLineWrapColumnOrWidth(XPlainTextEdit* self, int w)
{
    if (!self || self->m_lineWrapColumnOrWidth == w) return;
    self->m_lineWrapColumnOrWidth = w;
    /* 对标 QTextEdit::setLineWrapColumnOrWidth（qtextedit.cpp:2551-2557）：
       值落文档后立即重排——下发控制器（列宽/像素宽）并按模式同步页面宽
       （FixedPixelWidth 的页面宽即该像素值）。 */
    if (self->m_control)
        XTextControl_setLineWrapColumnOrWidth(self->m_control, w);
    xpe_updateWrapWidth(self);
    XWidget_update((XWidget*)self);
}

int XPlainTextEdit_maximumBlockCount(const XPlainTextEdit* self)
{
    return self ? self->m_maxBlockCount : 0;
}

void XPlainTextEdit_setMaximumBlockCount(XPlainTextEdit* self, int maximum)
{
    if (!self) return;
    /* Qt 6.8：值原样保存（负值不忽略；本机探针 setMaximumBlockCount(-4)
       后 maximumBlockCount()==-4），并**无条件**关闭撤销/重做——包括 0 与
       负值（探针 max=0 / max=-4 后 document()->isUndoRedoEnabled()==0；
       qtextdocument.cpp:518-524）。 */
    self->m_maxBlockCount = maximum;
    /* 上限立即裁剪（maximum>0 才裁掉最旧的块；0/负值表示不限）。 */
    xpe_enforceMaxBlockCount(self);
    XPlainTextEdit_setUndoRedoEnabled(self, false);
}

void XPlainTextEdit_setPlaceholderText(XPlainTextEdit* self, const char* utf8)
{
    if (!self) return;
    if (!self->m_placeholder) self->m_placeholder = XString_create();
    if (self->m_placeholder)
        XString_assign_utf8(self->m_placeholder, utf8 ? utf8 : "");
    XWidget_update((XWidget*)self);
}

const char* XPlainTextEdit_placeholderText(const XPlainTextEdit* self)
{
    {
        const char* text;
        if (!self || !self->m_placeholder) return "";
        text = XString_toUtf8(self->m_placeholder);
        return text ? text : "";
    }
}

bool XPlainTextEdit_isUndoRedoEnabled(const XPlainTextEdit* self)
{
    return self ? self->m_undoEnabled : false;
}

void XPlainTextEdit_setUndoRedoEnabled(XPlainTextEdit* self, bool enable)
{
    if (!self) return;
    self->m_undoEnabled = enable;
    /* 对标控制器语义：关闭时清空撤销/重做历史（Qt 一致）。 */
    if (self->m_control)
        XTextControl_setUndoRedoEnabled(self->m_control, enable);
}

/* 【P2-26/27 删除 2026-11-13】原 XPlainTextEdit_cursorLine /
 * XPlainTextEdit_cursorColumn（分别投影 textCursor 的 x / y 分量）已删；
 * 查询统一走 XPlainTextEdit_textCursor（行=x / 列=y）。头文件留同名过渡
 * 别名给域外调用点，主线程终轮删除。 */

/* ==================== 光标几何与查找（对标 QPlainTextEdit public API） ==== */

XRect XPlainTextEdit_cursorRect(const XPlainTextEdit* self)
{
    XRect rect;
    XScrollBar* vsb;
    XScrollBar* hsb;
    int vs = 0;
    int hs = 0;
    if (!self || !self->m_control) {
        XRect_init(&rect, 0, 0, 0, 0);
        return rect;
    }
    /* 查询入口同步控制器字体（与 cursorForPosition 同款守卫）：行高取
       当前控件字体的度量，改字体后未走绘制/输入路径（无头查询）不得
       读旧字体行高。Qt 的立即同步语义见 VXPlainTextEdit_changeEvent
       的 FontChange 分支（qplaintextedit.cpp:2297-2299）。 */
    xpe_syncControlFont((XPlainTextEdit*)self);
    /* 矩形取自控制器（内容坐标），壳做视口换算：行左留白 2px、
       扣除垂直/水平滚动取值；输出为控件局部坐标。 */
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (vsb) vs = XScrollBar_value(vsb);
    if (hsb) hs = XScrollBar_value(hsb);
    rect = XTextControl_cursorRect(self->m_control);
    rect.x += XPE_TEXT_LEFT - hs;
    rect.y -= vs;
    return rect;
}

XRect XPlainTextEdit_cursorRectAt(const XPlainTextEdit* self, int line, int col)
{
    XRect rect;
    XScrollBar* vsb;
    XScrollBar* hsb;
    int vs = 0;
    int hs = 0;
    int pos;
    XRect_init(&rect, 0, 0, 0, 0);
    if (!self || !self->m_control) return rect;
    xpe_syncControlFont((XPlainTextEdit*)self);
    /* (行,列) 是 textCursor 的可视行列承载（与 cursorForPosition 同口径），
       越界返回零矩形：不把"没这行"伪装成文首光标。 */
    if (line < 0 || col < 0 ||
        line >= XTextControl_lineCount(self->m_control))
        return rect;
    pos = xpe_ctlLineColToPos(self->m_control, line, col);
    rect = XTextControl_cursorRectAt(self->m_control, pos);
    /* 与 XPlainTextEdit_cursorRect 同一视口平移。 */
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    hsb = XAbstractScrollArea_horizontalScrollBar((XAbstractScrollArea*)self);
    if (vsb) vs = XScrollBar_value(vsb);
    if (hsb) hs = XScrollBar_value(hsb);
    rect.x += XPE_TEXT_LEFT - hs;
    rect.y -= vs;
    return rect;
}

XString* XPlainTextEdit_anchorAt(const XPlainTextEdit* self,
                                 const XPoint* pos)
{
    XPoint content;
    if (!self || !self->m_control || !pos) return XString_create_utf8("");
    /* Qt anchorAt：hitTest(pos + offsets, ExactHit)（qplaintextedit.cpp:
       1380-1384）；滚动后必须按 cursorForPosition 同一 xpe_toContentPos
       换算，未命中（<0）由控制器 ExactHit 口返回空串。 */
    xpe_syncControlFont((XPlainTextEdit*)self);
    content = xpe_toContentPos(self, pos);
    return XTextControl_anchorAtExact(self->m_control, &content);
}

bool XPlainTextEdit_find(XPlainTextEdit* self, const char* text, int flags)
{
    if (!self || !self->m_control) return false;
    /* 委托控制器 find：命中后选区即命中串（Qt 语义）。 */
    return XTextControl_find(self->m_control, text, flags);
}

bool XPlainTextEdit_findRegex(XPlainTextEdit* self, const char* pattern,
                              int flags)
{
    bool hit;
    if (!self || !self->m_control) return false;
    /* 委托控制器 findRegex（对标 QPlainTextEdit 继承的
     * QTextEdit::find(const QRegularExpression&) 重载）。 */
    hit = XTextControl_findRegex(self->m_control, pattern, flags);
    if (hit) XWidget_update((XWidget*)self);
    return hit;
}

void XPlainTextEdit_setTextCursor(XPlainTextEdit* self, int line, int col)
{
    XTextControl* ctl;
    int pos;
    if (!self || !self->m_control) return;
    ctl = self->m_control;
    if (XTextControl_lineCount(ctl) <= 0) return;
    pos = xpe_ctlLineColToPos(ctl, line, col);
    /* 无选区收拢（旧口径无选区语义）。 */
    XTextControl_setTextCursor(ctl, pos, pos, false);
}

/* 【冗余 API 清理 2026-11-11】textCursorLine/textCursorColumn 纯别名已删除，
 * 调用方改走 cursorLine/cursorColumn（见头文件说明）。 */

void XPlainTextEdit_undo(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    XTextControl_undo(self->m_control);
}

void XPlainTextEdit_redo(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    XTextControl_redo(self->m_control);
}

void XPlainTextEdit_copy(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    /* 对标控制器 copy：仅有选区时执行（原全文复制口径由选区模型取代）。 */
    XTextControl_copy(self->m_control);
}

void XPlainTextEdit_cut(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    /* 对标控制器 cut：删除选区（原"剪切即清空全文"由选区模型取代）。 */
    XTextControl_cut(self->m_control);
}

void XPlainTextEdit_paste(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    XTextControl_paste(self->m_control);
}

void XPlainTextEdit_selectAll(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return;
    /* 对标控制器 selectAll：锚点 0 / 位置文档尾（原复位光标 (0,0) 的
       单布尔口径由锚点模型取代）。 */
    XTextControl_selectAll(self->m_control);
}

void XPlainTextEdit_ensureCursorVisible(XPlainTextEdit* self)
{
    XScrollBar* vsb;
    XScrollBar* hsb;
    XRect cr;
    int vh;
    int vw;
    int v;
    int hv;
    if (!self) return;
    vsb = XAbstractScrollArea_verticalScrollBar(
        (XAbstractScrollArea*)self);
    hsb = XAbstractScrollArea_horizontalScrollBar(
        (XAbstractScrollArea*)self);
    if (!vsb && !hsb) return;
    /* 光标矩形（控件局部坐标，已扣滚动取值；与 paintEvent 同一口径）。 */
    cr = XPlainTextEdit_cursorRect(self);
    vh = XWidget_height((XWidget*)self);
    vw = XWidget_width((XWidget*)self);
    /* 对标 QPlainTextEditPrivate::ensureCursorVisible（qplaintextedit.cpp:
       3074）：仅在光标矩形越出可视范围时以最小滚动量使其可见；
       centerOnScroll 开启时竖向滚动改为居中放置（ensureVisible 的
       center 语义）。此前"行顶对齐"口径在光标本已可见时也会滚动，
       与 Qt 不符。 */
    if (vsb && (cr.y < 0 || cr.y + cr.height > vh)) {
        v = XScrollBar_value(vsb);
        if (self->m_centerOnScroll)
            v += cr.y + cr.height / 2 - vh / 2;
        else if (cr.y < 0)
            v += cr.y;
        else
            v += cr.y + cr.height - vh;
        XScrollBar_setValue(vsb, v);
    }
    if (hsb && (cr.x < 0 || cr.x + cr.width > vw)) {
        hv = XScrollBar_value(hsb);
        if (cr.x < 0)
            hv += cr.x;
        else
            hv += cr.x + cr.width - vw;
        XScrollBar_setValue(hsb, hv);
    }
}

void* XPlainTextEdit_textChanged_signal(XPlainTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XPlainTextEdit_textChanged_signal;
}

void* XPlainTextEdit_updateRequest_signal(XPlainTextEdit* self,
                                          const XRect* rect, int dy)
{
    XRect area;
    XVarList* args;

    if (!self)
        return (void*)(size_t)XPlainTextEdit_updateRequest_signal;
    if (rect)
        area = *rect;
    else
        area = xpe_viewportRect(self);
    if (((XObject*)self)->m_signalSlot) {
        args = XVarList_Create(XVar(XRect, area), XVar(int, dy));
        if (!args)
            return (void*)(size_t)XPlainTextEdit_updateRequest_signal;
        XObject_emitSignal((XObject*)self,
                           (size_t)XPlainTextEdit_updateRequest_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XPlainTextEdit_updateRequest_signal;
}

void* XPlainTextEdit_cursorPositionChanged_signal(XPlainTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XPlainTextEdit_cursorPositionChanged_signal;
}

/* ==================== 状态族与信号（2026-09-18 批次） ==================== */

int XPlainTextEdit_blockCount(const XPlainTextEdit* self)
{
    /* 对标 QPlainTextEdit::blockCount：逻辑块口径（不含软换行拆分）。 */
    return (self && self->m_control) ? xpe_ctlBlockCount(self->m_control) : 0;
}

int XPlainTextEdit_lineCount(const XPlainTextEdit* self)
{
    /* 对标 QPlainTextEdit::lineCount：可视行口径（折行后总行数）。 */
    return (self && self->m_control) ? XTextControl_lineCount(self->m_control)
                                     : 0;
}

bool XPlainTextEdit_canPaste(const XPlainTextEdit* self)
{
    /* 对标控制器 canPaste：可编辑且剪贴板有非空文本（原 !readOnly 口径
       由控制器统一承载）。 */
    return (self && self->m_control) ? XTextControl_canPaste(self->m_control)
                                     : false;
}

void XPlainTextEdit_setCursorWidth(XPlainTextEdit* self, int width)
{
    if (!self) return;
    if (width == -1) {
        /* 对标 QWidgetTextControl::setCursorWidth（qwidgettextcontrol.cpp:
         * 2469-2476）：-1 = 样式度量 PM_TextCursorWidth。 */
#if XSTYLE_ON
        width = XStyle_pixelMetric_base(XWidget_style((const XWidget*)self),
                                        (int)XStylePM_TextCursorWidth, NULL);
#endif
        if (width <= 0) width = 1; /* 样式不可用时回退缺省 1（绘制口径）。 */
    } else if (width < -1) {
        /* 其余负值拒绝（Qt 原样存储但绘制侧无意义；控制器渲染侧本就有
         * `m_cursorWidth > 0 ? : 1` 的下限守卫）。 */
        return;
    }
    if (self->m_control) XTextControl_setCursorWidth(self->m_control, width);
    XWidget_update((XWidget*)self);
}

int XPlainTextEdit_cursorWidth(const XPlainTextEdit* self)
{
    return (self && self->m_control) ? XTextControl_cursorWidth(self->m_control)
                                     : 1;
}

void XPlainTextEdit_centerCursor(XPlainTextEdit* self)
{
    XScrollBar* vsb;
    XRect cursorRect;
    int viewportH;
    int value;
    if (!self) return;
    vsb = XAbstractScrollArea_verticalScrollBar((XAbstractScrollArea*)self);
    if (!vsb) return;
    /* 对标 QPlainTextEdit::centerCursor（qplaintextedit.cpp:3107-3111）：
       `d->ensureVisible(textCursor().position(), center=true,
       forceCenter=true)`——竖向把光标行放到视口高度中央（Qt 的
       ensureVisible 只调 verticalOffset，水平方向不动）；forceCenter
       表示「光标已可见也照居中」，与 ensureCursorVisible 的「仅越界才
       按最小量滚动」是两条不同入口。 */
    cursorRect = XPlainTextEdit_cursorRect(self); /* 已扣垂直滚动取值。 */
    viewportH = XWidget_height((XWidget*)self);
    value = XScrollBar_value(vsb);
    value += cursorRect.y + cursorRect.height / 2 - viewportH / 2;
    /* 滚动条按 [minimum, maximum] 钳位；范围未建立（max=0）时无副作用。 */
    XScrollBar_setValue(vsb, value);
}

void XPlainTextEdit_setCenterOnScroll(XPlainTextEdit* self, bool on)
{ if (self) self->m_centerOnScroll = on; }

bool XPlainTextEdit_centerOnScroll(const XPlainTextEdit* self)
{ return self ? self->m_centerOnScroll : false; }

void XPlainTextEdit_setBackgroundVisible(XPlainTextEdit* self, bool visible)
{ if (self) { self->m_backgroundVisible = visible; XWidget_update((XWidget*)self); } }

bool XPlainTextEdit_backgroundVisible(const XPlainTextEdit* self)
{ return self ? self->m_backgroundVisible : true; }

void XPlainTextEdit_setTabChangesFocus(XPlainTextEdit* self, bool change)
{ if (self) self->m_tabChangesFocus = change; }

bool XPlainTextEdit_tabChangesFocus(const XPlainTextEdit* self)
{ return self ? self->m_tabChangesFocus : false; }

void XPlainTextEdit_setTabStopDistance(XPlainTextEdit* self, double distance)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XTextOption option;
#endif
    /* Qt 6.8：qreal 参数；QTextOption 只拒负值——本机探针
       setTabStopDistance(0) 后读取 0.0，setTabStopDistance(-5) 保持原值；
       默认 80（探针 QPlainTextEdit/QTextEdit 均 80.0）。 */
    if (!self || distance < 0) return;
    self->m_tabStopDistance = distance;
    /* 〔state-only 2026-11-21 根修〕Qt 的真消费端是**文档缺省文本选项**
       （QPlainTextEdit::setTabStopDistance，widgets/qplaintextedit.cpp:
       2494-2501：`opt = document()->defaultTextOption();
       opt.setTabStopDistance(distance); document()->setDefaultTextOption(opt)`），
       行的制表位展开由 QTextLayout 读该选项兑现（qtextengine.cpp:3293-3298）。
       X 此前只写壳字段 m_tabStopDistance、从不落地 ⇒ 改了没反应。现同款把
       值写进控制器文档的 defaultTextOption（XTextDocument_setDefaultTextOption
       已转推布局器 + 整篇重排，XTextLayout.c:291 据此展开制表位）。edit 态
       控制器仍按空白断行（QPlainTextEdit 的行式近似），但文档选项已是权威，
       setDocument/预览/打印路径均能读到新值。 */
#if XTEXTDOCUMENT_ON
    doc = XPlainTextEdit_document(self);
    if (doc) {
        option = XTextDocument_defaultTextOption(doc);
        if (option.m_tabStopDistance != distance) {
            XTextOption_setTabStopDistance(&option, distance);
            XTextDocument_setDefaultTextOption(doc, &option);
        }
    }
#endif /* XTEXTDOCUMENT_ON */
}

double XPlainTextEdit_tabStopDistance(const XPlainTextEdit* self)
{ return self ? self->m_tabStopDistance : 80.0; }

void XPlainTextEdit_setOverwriteMode(XPlainTextEdit* self, bool overwrite)
{
    if (self && self->m_control)
        XTextControl_setOverwriteMode(self->m_control, overwrite);
}

bool XPlainTextEdit_overwriteMode(const XPlainTextEdit* self)
{
    return (self && self->m_control)
               ? XTextControl_overwriteMode(self->m_control) : false;
}

void XPlainTextEdit_setWordWrapMode(XPlainTextEdit* self, int mode)
{
    if (!self || self->m_wordWrapMode == mode) return;
    self->m_wordWrapMode = mode;
    /* 对标 QTextOption::setWrapMode：断行规则下发控制器并触发重布局
       （documentSize/updateRequest 由控制器发射，随重绘生效）。 */
    if (self->m_control) XTextControl_setWordWrapMode(self->m_control, mode);
    XWidget_update((XWidget*)self);
}

int XPlainTextEdit_wordWrapMode(const XPlainTextEdit* self)
{ return self ? self->m_wordWrapMode : (int)XTextControlWrap_WordWrap; }

void XPlainTextEdit_setTextInteractionFlags(XPlainTextEdit* self, int flags)
{
    if (!self || self->m_textInteractionFlags == (uint8_t)flags) return;
    self->m_textInteractionFlags = (uint8_t)flags;
    /* 只读镜像随标志走（Qt：isReadOnly 由标志派生，qplaintextedit.cpp:
     * 2600-2604）⇒ 显式设成 NoTextInteraction/TextSelectableByMouse
     * 时，复制/剪切/粘贴等按只读门禁的路径也随之关闭。 */
    self->m_readOnly =
        (flags & (int)XTextControlInteraction_TextEditable) ? 0u : 1u;
    xpe_syncInteractionFlags(self);
}

int XPlainTextEdit_textInteractionFlags(const XPlainTextEdit* self)
{ return self ? (int)self->m_textInteractionFlags : 0; }

void XPlainTextEdit_setDocumentTitle(XPlainTextEdit* self, const XString* title)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    {
        /* 对标 QPlainTextEdit::setDocumentTitle（qplaintextedit.h:83-84 是
           inline `document()->setMetaInformation(DocumentTitle, title)`）⇒
           **文档 meta 是唯一事实源**；壳字段 m_documentTitle 只作镜像
           （无文档裁剪档 XTEXTDOCUMENT_ON=0 / 文档不可用时回落，见
           XPlainTextEdit_documentTitle）。 */
        XTextDocument* doc = XPlainTextEdit_document(self);
        if (doc) {
            const char* utf8 = title ? XString_toUtf8(title) : NULL;
            XTextDocument_setMetaInformation(
                doc, (int)XTDMetaInformation_DocumentTitle, utf8 ? utf8 : "");
        }
    }
#endif /* XTEXTDOCUMENT_ON */
    if (!self->m_documentTitle) self->m_documentTitle = XString_create();
    if (!self->m_documentTitle) return;
    if (title) XString_assign(self->m_documentTitle, title);
    else XString_assign_utf8(self->m_documentTitle, "");
}

void XPlainTextEdit_setDocumentTitle_2(XPlainTextEdit* self, const char* utf8)
{
    if (!self) return;
    if (!utf8) utf8 = "";
#if XTEXTDOCUMENT_ON
    {
        /* 同 setDocumentTitle：写文档 DocumentTitle 元信息（Qt inline
           口径，qplaintextedit.h:83-84）。 */
        XTextDocument* doc = XPlainTextEdit_document(self);
        if (doc)
            XTextDocument_setMetaInformation(
                doc, (int)XTDMetaInformation_DocumentTitle, utf8);
    }
#endif /* XTEXTDOCUMENT_ON */
    if (!self->m_documentTitle) self->m_documentTitle = XString_create();
    if (!self->m_documentTitle) return;
    XString_assign_utf8(self->m_documentTitle, utf8);
}

XString* XPlainTextEdit_documentTitle(const XPlainTextEdit* self)
{
    XString* out = XString_create();
    if (!out) return NULL;
#if XTEXTDOCUMENT_ON
    if (self) {
        /* 对标 QPlainTextEdit::documentTitle（qplaintextedit.h:85-86 是
           inline `document()->metaInformation(DocumentTitle)`）⇒ **有文档
           就只读文档 meta**（空就是空串；Qt 无「文档标题空则回看镜像」
           的规则：setPlainText/clear 清掉文档标题后 getter 必须随之为
           空）；只有文档缺席（XTEXTDOCUMENT_ON=0 裁剪档 / create 失败 /
           setDocument 传 NULL 且内部文档不可用）才回落壳字段镜像。 */
        XTextDocument* doc = XPlainTextEdit_document(self);
        if (doc) {
            const char* meta = XTextDocument_metaInformation(
                doc, (int)XTDMetaInformation_DocumentTitle);
            XString_assign_utf8(out, meta ? meta : "");
            return out;
        }
    }
#endif /* XTEXTDOCUMENT_ON */
    if (self && self->m_documentTitle) XString_assign(out, self->m_documentTitle);
    return out;
}

void XPlainTextEdit_moveCursor(XPlainTextEdit* self, int operation, int mode)
{
    if (!self || !self->m_control) return;
    /* operation 对标 QTextCursor::MoveOperation 数值（XTextControlMove-
       Operation），mode 对标 MoveMode；控制器内完成移动与选区扩展。 */
    XTextControl_moveCursor(self->m_control, operation, mode);
}

#if XTEXTDOCUMENT_ON
/** @brief 文档标题元信息的堆拷贝（文档重铺会清空标题，需先留底）。
 *  @param doc 目标文档（借用）。
 *  @return 堆上的标题副本；无标题/分配失败返回 NULL（调用方 XFree_System）。
 */
static char* xpe_docTitleCopy(const XTextDocument* doc)
{
    const char* title;
    size_t len;
    char* out;
    if (!doc) return NULL;
    title = XTextDocument_metaInformation(
        doc, (int)XTDMetaInformation_DocumentTitle);
    if (!title || !title[0]) return NULL;
    len = XStrlen(title);
    out = (char*)XMalloc_System(len + 1);
    if (out) XMemcpy(out, title, len + 1);
    return out;
}

/** @brief 丢掉文档最前面的 blockCount 个块（块起点按纯文本 '\n' 换算）。
 *  @details 仅用于 maximumBlockCount 裁剪后让**文档块序列**与控制器行
 *           序列对齐：重建出的文档 = 未裁序列，裁掉同样的首块即得最终
 *           序列（格式随块走，不清零）。块数不足时退化为整体清空。
 *  @param doc 目标文档。
 *  @param blockCount 要丢弃的首块数（<=0 无操作）。
 */
static void xpe_docDropLeadingBlocks(XTextDocument* doc, int blockCount)
{
    char* plain;
    int blocks;
    int offset = 0;
    int i;
    if (!doc || blockCount <= 0) return;
    blocks = XTextDocument_blockCount(doc);
    if (blockCount >= blocks) {
        /* 内部块裁剪回滚：内容清空但**保留** addResource 登记表
         * （C10：Qt 私有 d->clear 口径；公开 clear 会连资源表清）。 */
        XTextDocument_clearContent(doc);
        return;
    }
    plain = XTextDocument_toPlainText(doc);
    if (!plain) return;
    for (i = 0; i < blockCount; ++i) {
        const char* nl = XStrchr(plain + offset, '\n');
        if (!nl) {
            offset = (int)XStrlen(plain);
            break;
        }
        offset = (int)(nl - plain) + 1;
    }
    XTextDocument_removeRange(doc, 0, offset);
    XFree_System(plain);
}

/**
 * @brief      追加前补齐 Qt 的「非空文档先 insertBlock」口径。
 * @details    XTextDocument_appendHtml 只在**末块非空**时另起新段
 *             （XTextDocument.c:1829-1832）；Qt QWidgetTextControlPrivate::
 *             append 的判据是 `!doc->isEmpty()`（qtextdocument.cpp:360-366：
 *             length<=1 才算空，qtextdocumentfragment 的 append 路径
 *             qwidgettextcontrol.cpp:3240-3243）⇒ 文档以空段结尾时（例如
 *             `setPlainText("a\n")` 得到 ["a",""]）Qt 仍会先 insertBlock。
 *             此处预置一个空段，让 XTextDocument_appendHtml 把片段写进
 *             该段，保住「append 一个新段落」的 Qt 语义（不手搓解析器，
 *             只补块边界）。
 * @param doc 目标文档（借用）。
 */
static void xpe_docPrepareAppendBlock(XTextDocument* doc)
{
    int blocks;
    if (!doc) return;
    blocks = XTextDocument_blockCount(doc);
    if (blocks <= 0) return;
    /* 空文档（单空块）：Qt 的 append 不 insertBlock（doc->isEmpty()）。 */
    if (blocks == 1 && XTextDocument_fragmentCount(doc, 0) <= 0) return;
    /* 末块非空：XTextDocument_appendHtml 自己会另起新段。 */
    if (XTextDocument_fragmentCount(doc, blocks - 1) > 0) return;
    XTextDocument_appendBlock(doc, NULL);
}

/**
 * @brief      appendHtml 的文档层承载（文档即真源：字符格式落文档）。
 * @details    对标 Qt QWidgetTextControlPrivate::append（qwidgettextcontrol
 *             .cpp:3237-3265）：文末 beginEditBlock → 非空文档先 insertBlock
 *             → `insertHtml` 解析进**文档**（rich 片段保留字符格式）。
 *             本框架的显示路径是独立的行模型（XTextControl），且控制器在
 *             每次文本编辑后都会 `xtc_syncDocumentMirror` 按纯文本重建
 *             文档（XTextControl.c:1891-1906）⇒ 直接对文档 append 会被随后
 *             的纯文本投影覆盖。故顺序为：
 *             ① 旧文档内容留底（富文本态走 toHtml、纯文本态走 toPlainText）；
 *             ② 控制器纯文本投影（既有 XTextControl_appendHtml，保持显示
 *                与锚点提取逐字不变）；
 *             ③ 文档恢复旧内容后（末块为空时先补一个空段，见
 *                xpe_docPrepareAppendBlock）由**既有真解析器**
 *                XTextDocument_appendHtml（xtd_parseHtml，setHtml/
 *                XTextEdit_insertHtml 同源单一定义点）追加格式片段——
 *                不手搓第二份 HTML 解析器；
 *             ④ maximumBlockCount 裁剪后按控制器最终块数对齐文档块序列。
 *             Qt 的「临时关上限 → 追加 → 裁首块」口径同款（QPlainTextEdit
 *             Private::append :2990-3000 / :3020-3040）。
 * @note       HTML 往返是**框架现状下的最小实现**：若 XTextControl 将来提供
 *             `syncMirror=false` 的富文本追加口（与 setMarkdown 内部
 *             `xtc_resetDocument(..., false)` 同款），本层可直接改调它，
 *             省掉 toHtml→setHtml 的整篇往返；本轮不改框架文件。
 * @param      self 目标控件（m_control 非空）。
 * @param      doc 控制器文档（借用）。
 * @param      html UTF-8 HTML 源。
 * @return     true=文档层已承载（调用方不得再走纯文本兜底）；
 *             false=文档层不可用/快照分配失败（调用方回落纯文本口径）。
 */
static bool xpe_appendHtmlToDocument(XPlainTextEdit* self, XTextDocument* doc,
                                     const char* html)
{
    char* oldHtml = NULL;
    char* oldPlain = NULL;
    char* oldTitle;
    uint32_t prevTrim;
    int untrimmedBlocks;
    int finalBlocks;
    int trimDropped;
    if (!self || !self->m_control || !doc || !html) return false;
    /* 标题元信息不属于 HTML 正文：setHtml/setPlainText 重铺都会清空
     * DocumentTitle（XTextDocument_clear），Qt 的 appendHtml 亦不改标题
     * （qtextdocumentfragment 导入路径不碰 DocumentTitle）⇒ 先留底。 */
    oldTitle = xpe_docTitleCopy(doc);
    /* ① 旧内容留底。富文本态必须序列化成 HTML 才能跨「文档被纯文本重建」
     *    保留既有格式；纯文本态只需纯文本副本（省一次 HTML 往返）。 */
    if (self->m_docRichSource) {
        oldHtml = XTextDocument_toHtml(doc);
        if (!oldHtml) {
            /* P0-E1 纪律：失败可见且带输入字节数，不静默半截。 */
            XPrintf("[XPlainTextEdit] appendHtml 文档快照分配失败"
                    "（%d 字节 HTML），本次仅更新纯文本显示\n",
                    (int)XStrlen(html));
            if (oldTitle) XFree_System(oldTitle);
            return false;
        }
    } else {
        oldPlain = XTextDocument_toPlainText(doc);
        if (!oldPlain) {
            XPrintf("[XPlainTextEdit] appendHtml 文档纯文本快照分配失败"
                    "（%d 字节 HTML），本次仅更新纯文本显示\n",
                    (int)XStrlen(html));
            if (oldTitle) XFree_System(oldTitle);
            return false;
        }
    }
    /* ② 纯文本投影：既有控制器路径（剥标签 + 锚点登记 + 行模型），显示
     *    行为与改动前逐字一致。追加期临时关掉块数裁剪，追加完成后统一
     *    裁一次（Qt 的「临时关上限」同款，避免裁剪夹在两次插入之间）。 */
    prevTrim = self->m_inTrim;
    self->m_inTrim = 1u;
    XTextControl_appendHtml(self->m_control, html);
    self->m_inTrim = prevTrim;
    untrimmedBlocks = XPlainTextEdit_blockCount(self);
    xpe_enforceMaxBlockCount(self);
    finalBlocks = XPlainTextEdit_blockCount(self);
    trimDropped = untrimmedBlocks - finalBlocks;
    if (trimDropped < 0) trimDropped = 0;
    /* ③ 文档层：恢复追加前内容（既有格式随之回来）→ 真解析器追加新片段。
     *    块间分隔符由 XTextDocument_appendHtml 自行处理（末块非空另起新段，
     *    对标 QTextDocument::appendHtml）。 */
    if (oldHtml) {
        XTextDocument_setHtml(doc, oldHtml);
    } else {
        XTextDocument_setPlainText(doc, oldPlain);
    }
    if (oldTitle)
        XTextDocument_setMetaInformation(
            doc, (int)XTDMetaInformation_DocumentTitle, oldTitle);
    /* 块边界同 Qt：非空文档（含以空段结尾者）先新起一段。 */
    xpe_docPrepareAppendBlock(doc);
    XTextDocument_appendHtml(doc, html);
    /* ④ 块数上限裁剪可能丢掉最旧块：重建文档 = 未裁序列，按控制器实际
     *    裁掉的块数丢掉同样多的首块即对齐（字符格式随块保留）。只有
     *    **确实发生裁剪**时才动文档——两个解析器的块数口径差异不得误删
     *    旧内容。 */
    if (trimDropped > 0)
        xpe_docDropLeadingBlocks(doc, trimDropped);
    self->m_docRichSource = 1;
    if (oldHtml) XFree_System(oldHtml);
    if (oldPlain) XFree_System(oldPlain);
    if (oldTitle) XFree_System(oldTitle);
    return true;
}
#endif /* XTEXTDOCUMENT_ON */

void XPlainTextEdit_appendHtml(XPlainTextEdit* self, const char* html)
{
    if (!self || !self->m_control || !html) return;
#if XTEXTDOCUMENT_ON
    {
        XTextDocument* doc = XPlainTextEdit_document(self);
        if (doc && xpe_appendHtmlToDocument(self, doc, html)) return;
    }
#endif /* XTEXTDOCUMENT_ON */
    /* 无文档承载（XTEXTDOCUMENT_ON=0 / 文档创建失败 / 快照分配失败）：
     * 保持旧有纯文本口径（剥标签 + 锚点提取）。 */
    XTextControl_appendHtml(self->m_control, html);
}

void XPlainTextEdit_print(XPlainTextEdit* self, void* printer)
{
    /* 对标 QPlainTextEdit::print（qplaintextedit.h:148）：打印本控件的
     * 文档。2026-11-18 B4：由「空承载」改为**真打印**——经文档级
     * XTextDocument_print（分页 + 页码）落到绘制设备（框架无
     * QPagedPaintDevice ⇒ 设备参数为通用 XPaintDevice，差异见
     * XTextDocument_print 的头注）。 */
    if (!self || !printer) return;
#if XTEXTDOCUMENT_ON
    {
        XTextDocument* doc = XPlainTextEdit_document(self);
        if (doc) XTextDocument_print(doc, printer);
    }
#else
    (void)printer;
#endif
}

void* XPlainTextEdit_undoAvailable_signal(XPlainTextEdit* self, bool available)
{ (void)self; (void)available; return (void*)(size_t)XPlainTextEdit_undoAvailable_signal; }

void* XPlainTextEdit_redoAvailable_signal(XPlainTextEdit* self, bool available)
{ (void)self; (void)available; return (void*)(size_t)XPlainTextEdit_redoAvailable_signal; }

void* XPlainTextEdit_copyAvailable_signal(XPlainTextEdit* self, bool available)
{ (void)self; (void)available; return (void*)(size_t)XPlainTextEdit_copyAvailable_signal; }

void* XPlainTextEdit_modificationChanged_signal(XPlainTextEdit* self, bool changed)
{ (void)self; (void)changed; return (void*)(size_t)XPlainTextEdit_modificationChanged_signal; }

void* XPlainTextEdit_blockCountChanged_signal(XPlainTextEdit* self, int newCount)
{ (void)self; (void)newCount; return (void*)(size_t)XPlainTextEdit_blockCountChanged_signal; }

/* ==================== 光标/格式/文档/额外选区/缩放（2026-09-17 批次） ==== */

XPoint XPlainTextEdit_cursorForPosition(const XPlainTextEdit* self,
                                        const XPoint* pos)
{
    XPoint result;
    XTextControl* ctl;
    XPoint content;
    int hit;
    int line = 0;
    int col = 0;
    result.x = 0;
    result.y = 0;
    if (!self || !pos || !self->m_control) return result;
    ctl = self->m_control;
    xpe_syncControlFont(self);
    /* 壳做 contents 平移后委托控制器命中测试（Qt 同构）。 */
    content = xpe_toContentPos(self, pos);
    hit = XTextControl_cursorForPosition(ctl, &content);
    if (hit < 0) return result;
    xpe_ctlPosToLineCol(ctl, hit, &line, &col);
    result.x = line;
    result.y = col;
    return result;
}

#if XMENU_ON
XMenu* XPlainTextEdit_createStandardContextMenu(XPlainTextEdit* self)
{
    if (!self || !self->m_control) return NULL;
    /* 菜单数据源（动作集合与灰化条件）迁控制器：撤销/重做/剪切/复制/
       粘贴/删除/全选，灰化读控制器状态；只读时控制器仅提供复制/全选。 */
    return XTextControl_createStandardContextMenu(self->m_control);
}

XMenu* XPlainTextEdit_createStandardContextMenu_2(XPlainTextEdit* self,
                                                  const XPoint* pos)
{
    XPoint content;
    if (!self || !self->m_control) return NULL;
    if (!pos) return XPlainTextEdit_createStandardContextMenu(self);
    xpe_syncControlFont(self);
    /* 视口点 → 控制器内容坐标（与 cursorForPosition / anchorAt 同源），
       带位置版据此处算选区/锚点状态决定动作灰化。 */
    content = xpe_toContentPos(self, pos);
    return XTextControl_createStandardContextMenuAt(self->m_control, &content);
}
#endif /* XMENU_ON */

int XPlainTextEdit_currentCharFormat(const XPlainTextEdit* self)
{
    return (self && self->m_control)
               ? XTextControl_currentCharFormat(self->m_control) : 0;
}

void XPlainTextEdit_setCurrentCharFormat(XPlainTextEdit* self, int format)
{
    if (self && self->m_control)
        XTextControl_setCurrentCharFormat(self->m_control, format);
}

void XPlainTextEdit_mergeCurrentCharFormat(XPlainTextEdit* self, int format)
{
    /* @note 旧 int 简化口＝Bold/Italic/Underline 便捷映射（置位方向并入
       当前格式）；Qt 的真语义（QTextCharFormat 逐 hasProperty 合并）在
       XPlainTextEdit_mergeCurrentCharFormatEx。 */
    if (self && self->m_control)
        XTextControl_mergeCurrentCharFormat(self->m_control, format);
}

#if XTEXTDOCUMENT_ON
void XPlainTextEdit_mergeCurrentCharFormatEx(XPlainTextEdit* self,
                                             const XTextCharFormat* modifier)
{
    /* 对标 QPlainTextEdit::mergeCurrentCharFormat（qplaintextedit.cpp:
       2653-2657）→ QWidgetTextControl::mergeCurrentCharFormat
       （qwidgettextcontrol.cpp:3082-3086）：逐属性合并由控制器承载。 */
    if (self && self->m_control)
        XTextControl_mergeCurrentCharFormatEx(self->m_control, modifier);
}

void XPlainTextEdit_setCurrentCharFormatEx(XPlainTextEdit* self,
                                           const XTextCharFormat* format)
{
    /* 对标 QPlainTextEdit::setCurrentCharFormat（qplaintextedit.cpp:
       2665-2669）→ QWidgetTextControl::setCurrentCharFormat
       （qwidgettextcontrol.cpp:3089-3093）：整体替换。 */
    if (self && self->m_control)
        XTextControl_setCurrentCharFormatEx(self->m_control, format);
}

void XPlainTextEdit_currentCharFormatEx(const XPlainTextEdit* self,
                                        XTextCharFormat* out)
{
    /* 对标 QPlainTextEdit::currentCharFormat（qplaintextedit.cpp:
       2674-2678）→ QWidgetTextControl::currentCharFormat（
       qwidgettextcontrol.cpp:3096-3100）。无控制器（模块裁剪）时回空格式。 */
    if (self && self->m_control)
        XTextControl_currentCharFormatEx(self->m_control, out);
    else if (out)
        XTextCharFormat_init(out);
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
XTextDocument* XPlainTextEdit_document(const XPlainTextEdit* self)
{
    /* 借用语义：文档镜像所有权归控制器（析构统一释放）。 */
    return (self && self->m_control) ? XTextControl_document(self->m_control)
                                     : NULL;
}

void XPlainTextEdit_setDocument(XPlainTextEdit* self, XTextDocument* doc)
{
    if (!self || !self->m_control) return;
    /* 桥接控制器 setDocument：**不接管所有权**（P0-28，与 Qt 同）——
       外部文档仍归调用方，控制器只把它的纯文本镜像进行模型；传 NULL
       回退新建空内部文档（内部文档由控制器拥有并负责释放）。旧文档
       仅在「归控制器所有」时被释放（见 XTextControl_setDocument 的
       owned 位口径）。 */
    XTextControl_setDocument(self->m_control, doc);
}
#endif /* XTEXTDOCUMENT_ON */

int XPlainTextEdit_extraSelections(const XPlainTextEdit* self,
                                   const XPlainTextEditExtraSelection** selections)
{
    const XTextControlExtraSelection* items = NULL;
    int count;
    int i;
    int64_t n;
    if (selections) *selections = NULL;
    if (!self || !self->m_control || !self->m_extraSelCache) return 0;
    /* 控制器绝对区间 → (行, 列, 长度) 承载换算（借用缓存视图）。 */
    XVector_clear_base((XContainer*)self->m_extraSelCache);
    count = XTextControl_extraSelections(self->m_control, &items);
    for (i = 0; items && i < count; ++i) {
        XPlainTextEditExtraSelection entry;
        int line = 0;
        int col = 0;
        xpe_ctlPosToLineCol(self->m_control, items[i].start, &line, &col);
        entry.line = line;
        entry.col = col;
        entry.length = items[i].end > items[i].start
                           ? items[i].end - items[i].start : 0;
        entry.color = items[i].color;
        XVector_push_back_1_base(self->m_extraSelCache, &entry);
    }
    n = XVector_size_base((const XContainer*)self->m_extraSelCache);
    if (n > 0 && selections)
        *selections = (const XPlainTextEditExtraSelection*)XVector_at_base(
            self->m_extraSelCache, 0);
    return (int)n;
}

void XPlainTextEdit_setExtraSelections(XPlainTextEdit* self,
                                       const XPlainTextEditExtraSelection* selections,
                                       int count)
{
    XTextControlExtraSelection* converted = NULL;
    int i;
    if (!self || !self->m_control) return;
    if (count < 0) count = 0;
    if (count > 0)
        converted = (XTextControlExtraSelection*)XMalloc_System(
            (size_t)count * sizeof(XTextControlExtraSelection));
    for (i = 0; converted && selections && i < count; ++i) {
        int start = xpe_ctlLineColToPos(self->m_control, selections[i].line,
                                        selections[i].col);
        converted[i].start = start;
        converted[i].end = start +
                           (selections[i].length > 0 ? selections[i].length : 0);
        converted[i].color = selections[i].color;
    }
    /* 承载迁控制器（高亮由 XTextControl_draw 渲染）。 */
    XTextControl_setExtraSelections(self->m_control, converted,
                                    converted ? count : 0);
    if (converted) XFree_System(converted);
    XWidget_update((XWidget*)self);
}

/** @brief 资源加载虚槽的**基类缺省实现**（对标 QPlainTextEdit::loadResource
 *         缺省行为，qplaintextedit.cpp:1832-1837：恒返回无效 QVariant）。
 *  @details 委托控制器 loadResource：平铺模型无资源存储，恒返回 NULL
 *           （等价 Qt 的无效 QVariant）。〔2026-11-21 开放〕本函数此前是
 *           公开入口 `XPlainTextEdit_loadResource` 的唯一实现；现拆成
 *           「static 缺省实现（挂表）+ 公开分派入口」，**行为逐条不变**。 */
static XVariant* VXPlainTextEdit_loadResource(XPlainTextEdit* self, int type,
                                               const char* name)
{
    /* 委托控制器：平铺模型无资源存储，恒返回 NULL（对标 Qt 默认实现）。 */
    if (!self || !self->m_control) return NULL;
    return XTextControl_loadResource(self->m_control, type, name);
}

/** @brief 资源加载的**对外入口**：按虚表槽分派（对标 virtual loadResource，
 *         qplaintextedit.h:121）。
 *  @details 派生控件在
 *           `XVTABLE_OVERLOAD_DEFAULT(EXPlainTextEdit_LoadResource, …)` 挂
 *           自己的实现即可接管本入口；未挂表时走基类缺省
 *           （VXPlainTextEdit_loadResource，行为与改造前逐条一致）。派生
 *           槽内要回落基类口径用 `XClass_Parent(XPlainTextEdit,
 *           EXPlainTextEdit_LoadResource,
 *           XVariant*(*)(XPlainTextEdit*, int, const char*))`。
 *  @param self 目标控件；可为 NULL。
 *  @param type 资源类型（QTextDocument::ResourceType 数值承载）。
 *  @param name 资源名称（QUrl 的 UTF-8 字符串承载）；可为 NULL。
 *  @return 基类缺省恒返回 NULL（未找到，等价 Qt 的无效 QVariant）；派生
 *         实现可返回自有资源变体（调用方 XClassDelete 释放）。 */
XVariant* XPlainTextEdit_loadResource(XPlainTextEdit* self, int type,
                                      const char* name)
{
    if (ISNULL(self, "")) return NULL;
    if (ISNULL(XClassGetVtable(self), "")) return NULL;
    if (!XClassGetVirtualFunc(self, EXPlainTextEdit_LoadResource, XVariant*))
        return VXPlainTextEdit_loadResource(self, type, name);
    return XClassGetVirtualFunc(
        self, EXPlainTextEdit_LoadResource,
        XVariant* (*)(XPlainTextEdit*, int, const char*))(self, type, name);
}

XPoint XPlainTextEdit_textCursor(const XPlainTextEdit* self)
{
    XPoint result;
    int pos = 0;
    int anchor = 0;
    int line = 0;
    int col = 0;
    result.x = 0;
    result.y = 0;
    if (!self || !self->m_control) return result;
    XTextControl_textCursor(self->m_control, &pos, &anchor);
    xpe_ctlPosToLineCol(self->m_control, pos, &line, &col);
    result.x = line;
    result.y = col;
    return result;
}

/**
 * @brief      zoomIn/zoomOut 公共实现：按带符号增量调整字体大小。
 * @details    点大小与像素字号同步增减：点阵渲染路径按像素字号整倍
 *             缩放，仅改点大小不产生视觉变化，故两者同步钳位下限 1；
 *             字体变更同步下发控制器（行高/基线度量随字体刷新）。
 * @param      self 目标控件指针；NULL 或 delta 为 0 时无操作。
 * @param      delta 带符号增量（点数/像素数）。
 * @return     无返回值。
 */
static void xpe_zoomApply(XPlainTextEdit* self, int delta)
{
    XFont font;
    int ps;
    int px;
    if (!self || delta == 0) return;
    font = XWidget_font((XWidget*)self);
    ps = XFont_pointSize(&font);
    if (ps <= 0) ps = (int)XFONT_DEFAULT_POINT_SIZE;
    ps += delta;
    /* 对标 Qt QPlainTextEdit::zoomInF（qplaintextedit.cpp:2366-2376）：
     *   const float newSize = pointSizeF + range; if (newSize <= 0) return;
     *   ⇒ 减到**非正就整体不动**（保持原字体）。此前本库是「钳到 1pt」
     *   ⇒ 与 Qt 不同（Qt 拒绝这次缩放，而不是把字缩成 1pt）。 */
    if (ps <= 0) return;
    XFont_setPointSize(&font, ps);
    px = XFont_bitmapPixelSize(&font, XPE_FALLBACK_LINE_HEIGHT);
    px += delta;
    if (px < 1) px = 1;
    XFont_setPixelSize(&font, px);
    XWidget_setFont((XWidget*)self, &font);
    XTextControl_setFont(self->m_control, &font);
    XClassDeinit((XClass*)&font);
}

void XPlainTextEdit_zoomIn(XPlainTextEdit* self, int range)
{
    /* 对标 Qt：range 可为负（zoomIn 负值即缩小），仅钳位避免无操作。 */
    xpe_zoomApply(self, range);
}

void XPlainTextEdit_zoomOut(XPlainTextEdit* self, int range)
{
    xpe_zoomApply(self, -range);
}

/* ==================== 选区查询（2026-09-17 补齐批次） ==================== */

bool XPlainTextEdit_hasSelectedText(const XPlainTextEdit* self)
{
    int pos = 0;
    int anchor = 0;
    if (!self || !self->m_control) return false;
    XTextControl_textCursor(self->m_control, &pos, &anchor);
    /* 锚点/位置模型：位置与锚点不等即存在选区（可跨行）。 */
    return pos != anchor;
}

char* XPlainTextEdit_selectedText(const XPlainTextEdit* self)
{
    char* text;
    if (!self || !self->m_control) return NULL;
    text = XTextControl_createMimeDataFromSelection(self->m_control);
    if (!text) return NULL;
    if (text[0] == '\0') {
        /* 无选区时控制器返回空串：按既有契约导出 NULL。 */
        XFree_System(text);
        return NULL;
    }
    return text;
}

void* XPlainTextEdit_selectionChanged_signal(XPlainTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XPlainTextEdit_selectionChanged_signal;
}

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON */

#endif /* XGUI_ON */
