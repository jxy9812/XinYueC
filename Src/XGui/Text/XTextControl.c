/**
 * @file       XTextControl.c
 * @brief      XTextControl 私有文本控制器实现（对标 Qt 6.8
 *             QWidgetTextControl 的 API/功能/行为三层）。
 * @details    与同名头文件的公共 API 一一对应；平铺行模型（XTextControlLine
 *             定容缓冲行数组）承载 QTextDocument 的可见行为，实现细节见
 *             函数级 Doxygen 与头文件 @note（已知差异清单）。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XTextControl.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XPainter.h"
#include "XVarList.h"
#include "XTextUtf8.h"
#include "XTextClipboard.h"
#include "XRegularExpression.h" /* findRegex：正则版 find 复用框架正则引擎
                                  * （与 XTableWidget.c:42 的 findItems 同款；
                                  * 头文件自带 XRegularExpression_ON 守卫）。 */
/* 链接外开（openExternalLinks=true）的平台服务。对标 Qt 6.8
   qwidgettextcontrol.cpp:2956-2962：开关为真时只调外开、**无论成败都不
   发 linkActivated**（Qt 忽略 openUrl 的返回值）；无平台集成
   （XPLATFORMINTEGRATION_ON == 0 ⇔ QT_NO_DESKTOPSERVICES）时整段裁掉、
   恒发 linkActivated。 */
#include "XPlatformServices.h"

#if XINPUTMETHOD_ON
#include "XInputMethod.h"
#endif

#if XTEXTDOCUMENT_ON
#include "XTextDocument.h"
/* setMarkdown 真解析落文档镜像（对标 QWidgetTextControl::setMarkdown →
   QTextDocument::setMarkdown；解析器随 XTEXTDOCUMENT_ON 裁剪）。 */
#include "XMarkdownParser.h"
#endif

#if XMENU_ON
#include "XWidget.h"
#include "XMenu.h"
#include "XGuiApplication.h"
#include "XClipboard.h"
#include "XTextMenu.h"
#endif

/* ==================== 裁剪兜底（XGUI_ON=0 巡检，XPainter.c 先例） ======= */
/* 被裁剪子系统遗留使用点的纯值常量兜底：值口径与对应头文件枚举一致
   （XClipboardMode：Clipboard=0/Selection=1；XFocusReason：
   ActiveWindow=3/Popup=4——Mouse0/Tab1/Backtab2 之后）。类型与函数
   不做兜底，使用点按各自 X*_ON 分流。 */
#if !XCLIPBOARD_ON
#define XClipboardMode_Clipboard 0
#define XClipboardMode_Selection 1
#endif /* !XCLIPBOARD_ON */
#if !XWINDOWEVENT_ON
#define XFocusReason_ActiveWindow 3
#define XFocusReason_Popup 4
#endif /* !XWINDOWEVENT_ON */

#if XTEXTCONTROL_ON

/* ==================== 常量（对标 QApplication 缺省交互参数） ==================== */

#define XTC_CURSOR_FLASH_MS 1060        /**< 光标闪烁周期（对标默认 cursorFlashTime）。 */
#define XTC_TRIPLE_CLICK_MS 400         /**< 三击判定窗口（对标默认 doubleClickInterval）。 */
#define XTC_START_DRAG_DISTANCE 10      /**< 起拖距离（对标默认 startDragDistance）。 */
#define XTC_DEFAULT_LINE_HEIGHT 16      /**< 字体度量失败时的回退行高。 */
#define XTC_DEFAULT_BASELINE 13         /**< 字体度量失败时的回退基线偏移。 */
#define XTC_CAP_GROW 8                  /**< 数组容量步进。 */
#define XTC_MAX_DRAW_BOUNDS 64          /**< 行绘制分段边界上限（超出合并，绘制近似）。 */
/** @brief 撤销栈深度上限（命令条数）。
 *  @note  有界性约定：键入驱动的 m_undoStack 原本只扩不缩且无深度上限
 *         （仅文本重置/析构清空，现场常驻增长泄漏源），此处封顶；达到
 *         上限后逐出最旧命令并释放其堆串、数组容量保留不回缩。常驻上
 *         界 = XTC_UNDO_DEPTH_MAX 条命令及其堆串（每条串长 ≤ 单次编辑
 *         串长；键入场景每条 1~4 字节，约 1000 x (32B + 串) ≈ 数十
 *         KB 量级）。 */
#define XTC_UNDO_DEPTH_MAX 1000

/* ==================== 小工具 ==================== */

/** @brief 取行承载；越界返回 NULL。 */
static XTextControlLine* xtc_lineAt(const XTextControl* self, int index)
{
    if (!self || !self->m_lines || index < 0 || index >= self->m_lineCount)
        return NULL;
    return &self->m_lines[index];
}

/** @brief 行文本借用指针；越界返回 ""。 */
static const char* xtc_lineText(const XTextControl* self, int index)
{
    XTextControlLine* line = xtc_lineAt(self, index);
    return (line && line->data) ? line->data : "";
}

/** @brief 行长；越界返回 0。 */
static int xtc_lineLen(const XTextControl* self, int index)
{
    XTextControlLine* line = xtc_lineAt(self, index);
    return line ? line->len : 0;
}

/** @brief 文档长度（行内容 + 行间 '\n' 各 1 字节；对标 characterCount）。 */
static int xtc_documentLength(const XTextControl* self)
{
    int total = 0;
    int i;
    if (!self) return 0;
    for (i = 0; i < self->m_lineCount; ++i)
        total += self->m_lines[i].len;
    if (self->m_lineCount > 1)
        total += self->m_lineCount - 1;
    return total;
}

/** @brief 文档是否为空（对标 QTextDocument::isEmpty：单空行/零行）。 */
static bool xtc_isEmpty(const XTextControl* self)
{
    return !self || self->m_lineCount == 0 ||
           (self->m_lineCount == 1 && self->m_lines[0].len == 0);
}

/** @brief 绝对位置 → (行, 行内字节列)；位置钳位到文档末尾。 */
static void xtc_posToLineCol(const XTextControl* self, int pos, int* line, int* col)
{
    int i;
    int start = 0;
    if (line) *line = 0;
    if (col) *col = 0;
    if (!self || self->m_lineCount <= 0) return;
    if (pos < 0) pos = 0;
    for (i = 0; i < self->m_lineCount; ++i) {
        int len = self->m_lines[i].len;
        if (pos <= start + len || i == self->m_lineCount - 1) {
            if (line) *line = i;
            if (col) *col = pos - start > len ? len : pos - start;
            return;
        }
        start += len + 1;
    }
}

/** @brief (行, 列) → 绝对位置；行/列钳位。 */
static int xtc_lineColToPos(const XTextControl* self, int line, int col)
{
    int i;
    int start = 0;
    if (!self || self->m_lineCount <= 0) return 0;
    if (line < 0) line = 0;
    if (line >= self->m_lineCount) line = self->m_lineCount - 1;
    for (i = 0; i < line; ++i)
        start += self->m_lines[i].len + 1;
    {
        int len = self->m_lines[line].len;
        if (col < 0) col = 0;
        if (col > len) col = len;
        return start + col;
    }
}

/** @brief 是否正在 preedit 组合。 */
static bool xtc_isPreediting(const XTextControl* self)
{
    return self && self->m_preedit && self->m_preedit[0] != '\0';
}

/* ==================== preedit 视觉映射 ==================== */

/** @brief preedit 所在 (行, 列)；非组合态返回 false。 */
static bool xtc_preeditLineCol(const XTextControl* self, int* line, int* col)
{
    if (!xtc_isPreediting(self)) return false;
    xtc_posToLineCol(self, self->m_preeditPos, line, col);
    return true;
}

/** @brief preedit 字节长。 */
static int xtc_preeditLen(const XTextControl* self)
{
    return xtc_isPreediting(self) ? (int)XStrlen(self->m_preedit) : 0;
}

/** @brief 文档列 → 视觉列（组合行上考虑 preedit 占位）。 */
static int xtc_docColToVisualCol(const XTextControl* self, int line, int col)
{
    int pLine;
    int pCol;
    if (!xtc_preeditLineCol(self, &pLine, &pCol)) return col;
    if (line != pLine) return col;
    if (col >= pCol) return col + xtc_preeditLen(self);
    return col;
}

/** @brief 视觉列 → 文档列（命中测试逆映射；preedit 区间归并到插入点）。 */
static int xtc_visualColToDocCol(const XTextControl* self, int line, int col)
{
    int pLine;
    int pCol;
    int preLen;
    if (!xtc_preeditLineCol(self, &pLine, &pCol)) return col;
    if (line != pLine) return col;
    preLen = xtc_preeditLen(self);
    if (col <= pCol) return col;
    if (col <= pCol + preLen) return pCol;
    return col - preLen;
}

/* ==================== 软换行布局缓存（对标 QTextLayout 行内 wrap） ==== */

/** @brief 布局缓存失效（惰性重建；编辑/字体/宽度/模式变更时调用）。 */
static void xtc_invalidateLayout(XTextControl* self)
{
    if (self) self->m_layoutValid = false;
}

/**
 * @brief      取逻辑行的块视觉信息（缩进/列表标记；无 provider 时全 0）。
 * @details    [B2 2026-12-12] provider 由 XTextEdit 壳注册（对标 Qt
 *             QTextBlockFormat/QTextListFormat 的绘制消费面）：
 *             - 缩进 = blockIndent()（qtextdocumentlayout.cpp:842-858），
 *               排版左界计入 totalLeftMargin（:3448-3450）；
 *             - 标记由 drawListItem 绘制（:2098-2235）。
 *             provider 缺省 NULL ⇒ out 保持全 0（既有 XPlainTextEdit/
 *             XLineEdit 调用方逐像素不变）。out 恒被整块清零，provider
 *             可以只填关心的字段。
 * @param      self 目标控件；NULL 时 out 清零。
 * @param      line 逻辑行号（0 起）。
 * @param      out 输出块视觉信息（不得为 NULL）。
 * @return     无返回值。
 */
static void xtc_blockVisualOf(const XTextControl* self, int line,
                              XTextControlBlockVisual* out)
{
    if (!out) return;
    XMemset(out, 0, sizeof(*out));
    if (!self || !self->m_blockVisualFn || line < 0 ||
        line >= self->m_lineCount)
        return;
    self->m_blockVisualFn(self->m_blockVisualUd, line, out);
    if (out->indentPx < 0) out->indentPx = 0;
}

/** @brief 该逻辑行的块左缩进（px；provider 缺省/无缩进为 0）。 */
static int xtc_blockIndentOf(const XTextControl* self, int line)
{
    XTextControlBlockVisual v;
    if (!self || !self->m_blockVisualFn) return 0; /* 热路径零开销。 */
    xtc_blockVisualOf(self, line, &v);
    return v.indentPx;
}

/**
 * @brief      折行宽度（px）：按换行模式给出口径；0 = 不折。
 * @details    对标 Qt 6.8 QTextEditPrivate::relayoutDocument
 *             （qtextedit.cpp:1536-1544）：
 *             - NoWrap：不折行（0）；
 *             - WidgetWidth：页面宽 = 视口宽（框架侧即 m_textWidth）；
 *             - FixedPixelWidth：页面宽 = lineWrapColumnOrWidth（像素）；
 *             - FixedColumnWidth：页面宽**仍为视口宽**（列数只约束每行
 *               字符数，不折算成像素）。
 *             断行规则 NoWrap/ManualWrap 时一律不折（对标
 *             QTextOption::NoWrap 关闭折行）。
 */
static int xtc_wrapWidthOf(const XTextControl* self)
{
    if (!self) return 0;
    if (self->m_wordWrapMode == (int)XTextControlWrap_NoWrap ||
        self->m_wordWrapMode == (int)XTextControlWrap_ManualWrap)
        return 0;
    switch (self->m_lineWrapMode) {
    case (int)XTextControlLineWrap_NoWrap:
        /* 不折行（长行水平滚动/逐行裁剪承载）。 */
        return 0;
    case (int)XTextControlLineWrap_FixedPixelWidth:
        /* 定宽像素：折行宽 = 给定像素（页面宽同值）。 */
        return self->m_lineWrapColumnOrWidth > 0
                   ? self->m_lineWrapColumnOrWidth
                   : 0;
    case (int)XTextControlLineWrap_WidgetWidth:
    case (int)XTextControlLineWrap_FixedColumnWidth:
    default:
        /* 页面宽 = 视口宽（FixedColumnWidth 下页面宽不变，列数另行约束）。 */
        return self->m_textWidth > 0 ? self->m_textWidth : 0;
    }
}

/**
 * @brief      每行字符列数上限：仅 FixedColumnWidth 模式生效。
 * @details    对标 Qt 6.8：QTextDocumentLayout::setFixedColumnWidth
 *             （qtextdocumentlayout.cpp:3507-3508）→ QTextLine::
 *             setNumColumns（qtextlayout.cpp:1652-1659）——以**字形数**
 *             为界，**不做**平均字符宽的像素折算（本机 Qt 6.8.0 探针：
 *             FixedColumnWidth(10) 每行恰好 10 字，行像素宽 ≈ 95px > 80px
 *             定宽，说明列数与像素两套口径互不折算）。
 *             返回值：>=0 为列数上限（0 = 每行 1 字，对标 Qt
 *             setNumColumns(0) 的探针真值）；-1 = 不限（其余模式）。
 */
static int xtc_wrapColumnsOf(const XTextControl* self)
{
    if (!self) return -1;
    if (self->m_lineWrapMode != (int)XTextControlLineWrap_FixedColumnWidth)
        return -1;
    if (self->m_wordWrapMode == (int)XTextControlWrap_NoWrap ||
        self->m_wordWrapMode == (int)XTextControlWrap_ManualWrap)
        return -1;
    return self->m_lineWrapColumnOrWidth >= 0
               ? self->m_lineWrapColumnOrWidth
               : -1;
}

/**
 * @brief      第 line 行的有效对齐（provider 优先，回落 m_alignment）。
 * @details    Qt 的块对齐是逐块属性（QTextEdit::setAlignment →
 *             QTextCursor::mergeBlockFormat，qtextedit.cpp:750-760）⇒
 *             本控制器的几何读点一律按**逻辑行号**取对齐：壳（XTextEdit）
 *             经 XTextControl_setLineAlignmentProvider 注入逐行数组；
 *             无 provider（XPlainTextEdit/XLineEdit 等既有调用方）时回落
 *             整篇 m_alignment，行为与改前逐字节一致。provider 返回 0
 *             视同"未设"（回落 m_alignment），与壳侧数组 0=未设同义。
 * @param      self 目标控件；NULL 返回 AlignLeft。
 * @param      line 逻辑行号（0 起，对标 QTextBlock 索引）。
 * @return     该行对齐位组合（恒非 0，至少 Left）。
 */
static int xtc_lineAlignmentOf(const XTextControl* self, int line)
{
    int fallback;
    int v;
    if (!self) return (int)XTextControlAlign_Left;
    fallback = self->m_alignment;
    if (fallback == 0) fallback = (int)XTextControlAlign_Left;
    if (!self->m_lineAlignFn) return fallback;
    v = self->m_lineAlignFn(self->m_lineAlignUd, line);
    return v != 0 ? v : fallback;
}

#if XTEXTDOCUMENT_ON
/* 前向声明：编辑态格式覆盖段的度量/维护入口（定义见「编辑态格式覆盖段」
   节，该节依赖 xtc_strdupN 等更晚的定义；低层内容变更与几何读点先经
   这些声明调用）。 */
static void xtc_formatSpansShiftInsert(XTextControl* self, int pos, int n);
static void xtc_formatSpansTrimRemove(XTextControl* self, int pos, int len);
static int xtc_formatWidthRange(const XTextControl* self, int line,
                                const XFont* base, const char* text,
                                int from, int to);
static int xtc_formatGlyphAdvance(const XTextControl* self, int line,
                                  const XFont* base, const char* text,
                                  int off, int end);
static int xtc_formatDocGlyphAdvance(const XTextControl* self, int docPos,
                                     const XFont* base, const char* text,
                                     int off, int end);
/* [SP-02B 2026-12-05] 可视行 [from,to) 内各覆盖段字体的最大
   ascent/descent（行盒增高；定义见「编辑态格式覆盖段」节）。 */
static void xtc_formatRowMetrics(const XTextControl* self, int line,
                                 const char* text, int from, int to,
                                 int* ioAscent, int* ioDescent);
/* 视觉字节 ↔ 文档绝对位置（定义在覆盖段节内；行盒度量先用）。 */
static int xtc_formatDocPosForVisualByte(const XTextControl* self, int line,
                                         int vcol);
#endif
/* 文档整体重置（定义见 setPlainText/setHtml 之前的装载节）。 */
static void xtc_resetDocument(XTextControl* self, const char* text,
                              bool syncMirror);

/**
 * @brief      可视行 [from,to) 的行盒度量（基字体 + 覆盖段最大字号）。
 * @details    SP-02B：行盒按该行各段字体的 ascent/descent 取最大值
 *             （跟随段内最大字号；基行盒保留下限）。对标 Qt QTextLine 的
 *             行高口径：逐 item 取字体 ascent/descent 后行盒为
 *             max(ascent)+max(descent)（qtextlayout.cpp:1942-1965 的
 *             字体度量链与 :2747-2748 的 ascent+descent 口径；B5 订正：
 *             6.8.3 实码 merge 点在 :1886-1898 的逐 item qMax）。
 *             裁剪档（XTEXTDOCUMENT_ON=0）无覆盖段 ⇒ 恒基字体度量。
 *             [B6 2026-12-07] 行盒构造逐段消费格式段（xtc_formatRowMetrics
 *             按段 xtc_formatFontFromSpan 取 ascent/descent）；段级前景/
 *             背景色、删除线/上划线按 Qt 口径都不改行盒（装饰线画在
 *             ascent/descent 带内：删除线 baseline-ascent/2、上划线
 *             baseline-ascent，恰为行顶——见 xtc_drawRun），故行高与无
 *             这些属性时逐值相同。
 * @param      self 控制器；NULL 时全部走缺省度量。
 * @param      line 逻辑行号（覆盖段文档位置↔视觉字节换算用）。
 * @param      text 该逻辑行视觉文本（preedit splice 后）。
 * @param      from,to 可视行视觉字节区间。
 * @param      outHeight 输出行高（像素，>=基行盒）。
 * @param      outAscent 输出基线偏移（像素）。
 */
static void xtc_rowFontMetrics(const XTextControl* self, int line,
                               const char* text, int from, int to,
                               int* outHeight, int* outAscent)
{
    int ascent;
    int descent;
    if (self) {
        ascent = XPainter_textAscent(&self->m_font);
        descent = XPainter_textDescent(&self->m_font);
        if (ascent <= 0) ascent = self->m_lineAscent;
        if (descent <= 0)
            descent = self->m_lineHeight - self->m_lineAscent;
    } else {
        ascent = XTC_DEFAULT_BASELINE;
        descent = XTC_DEFAULT_LINE_HEIGHT - XTC_DEFAULT_BASELINE;
    }
    if (ascent < 0) ascent = 0;
    if (descent < 0) descent = 0;
#if XTEXTDOCUMENT_ON
    if (self && text && to > from)
        xtc_formatRowMetrics(self, line, text, from, to, &ascent, &descent);
#else
    (void)self;
    (void)line;
    (void)text;
    (void)from;
    (void)to;
#endif
    /* [B5 2026-12-08 口径订正] 行盒 = max(基行盒, 段内最大字号行盒)：
       行高**跟随段内最大字号**（段字体 ascent/descent 已在
       xtc_formatRowMetrics 分别并入 max——Qt 6.8 qtextlayout.cpp:1886-1898
       的 layout_helper 逐 item `qMax` 同构），同时基行盒是下限（有界子集，
       避免行内全为小字号段时行高压缩到基行盒之下——Qt 的行盒纯由行内
       item 决定、无此下限；本层光标/滚动以基行高为基准，登记为有界差异，
       台账 SP-02 残差「无 Qt leading 精确行高」同源）。 */
    if (self) {
        if (ascent < self->m_lineAscent) ascent = self->m_lineAscent;
        if (ascent + descent < self->m_lineHeight)
            descent = self->m_lineHeight - ascent;
    }
    if (outAscent) *outAscent = ascent;
    if (outHeight) *outHeight = ascent + descent;
}

/**
 * @brief      可视文本区间 [from,to) 的像素宽（格式覆盖段感知）。
 * @details    SP-02：编辑态若存在按字节区间的族/号覆盖段，段内按段字体
 *             测宽（与绘制推进同源）；无覆盖/裁剪档回落单字体度量（行为
 *             与改前逐字节一致）。
 */
static int xtc_rowMeasureRange(const XTextControl* self, int line,
                               const XFont* font, const char* text,
                               int from, int to)
{
#if XTEXTDOCUMENT_ON
    return xtc_formatWidthRange(self, line, font, text, from, to);
#else
    (void)self;
    (void)line;
    return XPainter_textWidthRange(font, text, from, to);
#endif
}

/** @brief 单码点 advance（格式覆盖段感知；裁剪档回落单字体）。 */
static int xtc_rowMeasureGlyph(const XTextControl* self, int line,
                               const XFont* font, const char* text,
                               int off, int end)
{
#if XTEXTDOCUMENT_ON
    return xtc_formatGlyphAdvance(self, line, font, text, off, end);
#else
    int seq = XTextUtf8_seqLen(text + off, end - off);
    int w;
    (void)self;
    (void)line;
    w = XPainter_textWidthRange(font, text, off, off + seq);
    return w > 0 ? w : 0;
#endif
}

/** @brief 单码点 advance（按文档绝对位置取覆盖段；覆盖模式度量用）。 */
static int xtc_rowMeasureDocGlyph(const XTextControl* self, int line, int col,
                                  const XFont* font, const char* text)
{
#if XTEXTDOCUMENT_ON
    int end = xtc_lineLen(self, line);
    int seq = XTextUtf8_seqLen(text + col, end - col);
    return xtc_formatDocGlyphAdvance(self, xtc_lineColToPos(self, line, col),
                                     font, text, col, col + seq);
#else
    int end = xtc_lineLen(self, line);
    int seq = XTextUtf8_seqLen(text + col, end - col);
    int w;
    (void)self;
    (void)line;
    w = XPainter_textWidthRange(font, text, col, col + seq);
    return w > 0 ? w : 0;
#endif
}

/**
 * @brief      可视行对齐 x 偏移（内容坐标；P0-26）。
 * @details    余量 = textWidth - 行宽：Right 右缘对齐、HCenter 居中；
 *             Left/Justify 落 0（Justify 行起笔恒左，词距分摊在行内
 *             x 上兑现——见 xtc_rowJustifyOf/xtc_justifyExtraAtCol）。
 *             对齐按**所属逻辑行**取（provider 优先，见
 *             xtc_lineAlignmentOf）⇒ 同一文档不同行可不同对齐（Qt 块级
 *             语义）。绘制/光标矩形/命中/选区矩形共用本函数，保证
 *             "画在哪就点在哪"。
 * @param      self 目标控件；NULL 返回 0。
 * @param      row 可视行；NULL 返回 0。
 * @return     行起笔 x 偏移（>= 0）。
 */
static int xtc_rowAlignOffset(const XTextControl* self,
                              const XTextControlVisualRow* row)
{
    int avail;
    int indent;
    int slack;
    int alignment;
    if (!self || !row) return 0;
    /* [B2 2026-12-12] 块左缩进先行：Qt 排版左界 = x_left + totalLeftMargin
       （blockFormat.leftMargin + blockIndent，qtextdocumentlayout.cpp:
       3448-3450），对齐余量在扣掉缩进后的内容盒内计算。无 provider/
       非列表行 indent=0 ⇒ 与改前逐像素相同。 */
    indent = xtc_blockIndentOf(self, row->line);
    avail = self->m_textWidth;
    if (avail <= 0) return indent;
    avail -= indent;
    if (avail < 0) avail = 0;
    if (row->width >= avail) return indent;
    slack = avail - row->width;
    alignment = xtc_lineAlignmentOf(self, row->line);
    if (alignment & (int)XTextControlAlign_Right) return indent + slack;
    if (alignment & (int)XTextControlAlign_HCenter) return indent + slack / 2;
    return indent;
}

/* ==================== 两端对齐（P0-26，对标 QTextEngine::justify） ==== */

/**
 * @brief      可视行 justify 分摊上下文（绘制/光标/命中/选区同源口径）。
 * @details    对标 Qt 6.8 qtextengine.cpp:2432 QTextEngine::justify：
 *             水平位恰为 AlignJustify 才参与（:2443 以 AlignHorizontal_
 *             Mask 恰等比较，Right|Justify 等组合位不分摊）；段落末行
 *             不拉伸（:2450-2453 "no justification at end of paragraph"
 *             与显式分隔符行两条 return——本模型可视行末行即段落末行）；
 *             行溢出不分摊（:2563-2566 need<0 早退）；可分摊空隙为词间
 *             空白（:2592-2616 Space 类分摊点吃满全部 need；QChar::
 *             isSpace 含 tab——:1239+spaceAs=Justification_Space:1276，
 *             故本实现空隙判定含 ' '/'\t'/\v/\f 与 xtc_isSpaceByte 同
 *             集），行尾空白不计空隙（:2459-2466 去尾随空白）；每空隙
 *             加分 = need/空隙数、余数归末尾空隙（:2605-2612 add=need/n
 *             逐点收口；Qt 的 need/n 是 QFixed 1/64px 定点除＝亚像素
 *             均分，本实现整像素 floor+余数归尾为其整像素等价式，差异
 *             亚像素级）。CJK 字间/无空格长词的 Justification_Character
 *             字间距分摊（:2509-2537）不在本子集内，已在此注释留痕。
 */
typedef struct XtcRowJustify
{
    bool active;     /**< 本行参与分摊。 */
    int  gapTotal;   /**< 可分摊空隙数（行尾空白除外）。 */
    int  bonus;      /**< 每空隙固定加分（px）。 */
    int  rem;        /**< 末 rem 个空隙各再 +1（余数）。 */
    int  justifyEnd; /**< 分摊止点（视觉文本字节位：去尾随空白后）。 */
} XtcRowJustify;

/** @brief 空白字节判定（UTF-8 多字节序列不含 0x09/0x0B/0x0C/0x20 字节，
 *         逐字节扫描安全；类集与 xtc_cpClass 的空白类一致）。 */
static bool xtc_isSpaceByte(char c)
{
    return c == ' ' || c == '\t' || c == 0x0B || c == 0x0C;
}

/**
 * @brief      计算可视行的 justify 分摊上下文（无分摊时 active=false）。
 * @param      self 目标控件；NULL 直接不活跃。
 * @param      row 可视行（m_visualRows 内条目）。
 * @param      rowIndex 该可视行在 m_visualRows 内的下标（判末行用）。
 * @param      vtext 该逻辑行的视觉文本（preedit splice 后，与 row 的
 *             start/len 同一坐标系；绘制/命中/光标各调用点已备好）。
 * @return     按值返回上下文。
 */
static XtcRowJustify xtc_rowJustifyOf(const XTextControl* self,
                                      const XTextControlVisualRow* row,
                                      int rowIndex, const char* vtext)
{
    XtcRowJustify jc;
    int rowEnd;
    int avail;
    int p;
    int extra;
    XMemset(&jc, 0, sizeof(jc));
    if (!self || !row || !vtext || rowIndex < 0 ||
        rowIndex >= self->m_visualCount)
        return jc;
    /* 对齐按所属逻辑行取（provider 优先，Qt 块级语义；无 provider 时
       即 m_alignment，行为同改前）。 */
    if ((xtc_lineAlignmentOf(self, row->line) &
         (int)XTextControlAlign_Horizontal_Mask) !=
        (int)XTextControlAlign_Justify)
        return jc; /* 水平位恰等才分摊（Qt :2443，组合位按其它位落）。 */
    /* 末行不拉伸：下一可视行不存在或属于别的逻辑行 = 段落末行。 */
    if (rowIndex + 1 >= self->m_visualCount ||
        self->m_visualRows[rowIndex + 1].line != row->line)
        return jc;
    rowEnd = row->start + row->len;
    /* 行溢出/无可用宽：不分摊（Qt need<0 早退同口径）。块左缩进从可用宽
       扣减（[B2 2026-12-12]：Qt justify 的 line width = right−left，
       left 含 totalLeftMargin，qtextdocumentlayout.cpp:3448-3450）。 */
    avail = self->m_textWidth - xtc_blockIndentOf(self, row->line);
    if (avail <= 0 || row->width >= avail) return jc;
    /* 行尾空白不参与分摊（Qt :2459-2466 去尾随空白）。 */
    while (rowEnd > row->start && xtc_isSpaceByte(vtext[rowEnd - 1]))
        --rowEnd;
    jc.justifyEnd = rowEnd;
    for (p = row->start; p < rowEnd; ++p)
        if (xtc_isSpaceByte(vtext[p])) ++jc.gapTotal;
    if (jc.gapTotal <= 0) return jc; /* 无词间空隙：无处分摊，保持原宽。 */
    extra = avail - row->width;
    jc.bonus = extra / jc.gapTotal;
    jc.rem = extra % jc.gapTotal;
    jc.active = true;
    return jc;
}

/**
 * @brief      第 gapIdx 个空隙的分摊量（0 起；余数归末 rem 个空隙）。
 * @details    Qt :2605-2612 逐点 add=need/n 收口的整数等价式：
 *             bonus = extra/gaps，末 (extra%gaps) 个空隙各再 +1。
 */
static int xtc_justifyGapAmount(const XtcRowJustify* jc, int gapIdx)
{
    if (!jc || !jc->active || gapIdx < 0 || gapIdx >= jc->gapTotal) return 0;
    return jc->bonus + (gapIdx >= jc->gapTotal - jc->rem ? 1 : 0);
}

/**
 * @brief      行内 [rowStart, col) 已越过的可分摊空隙数。
 * @details    绘制分段跨段累计与命中逆推共用同一判定：空白字胞且在
 *             分摊止点之前（行尾空白不是空隙；空白集与 xtc_isSpaceByte
 *             同集，Qt 把 QChar::isSpace 全归 Space 分摊点）。
 */
static int xtc_justifyGapsBefore(const XtcRowJustify* jc, const char* vtext,
                                 int rowStart, int col)
{
    int p;
    int k = 0;
    if (!jc || !jc->active) return 0;
    if (col > jc->justifyEnd) col = jc->justifyEnd;
    for (p = rowStart; p < col; ++p)
        if (xtc_isSpaceByte(vtext[p])) ++k;
    return k;
}

/**
 * @brief      可视列 col 的 justify 附加 x（前序空隙分摊量之和）。
 * @details    与绘制推进同源：空隙加分发生在该空格字胞之后（Qt 把
 *             justification 加进空格字形 advance，qtextlayout.cpp
 *             :2511-2519 pos.rx() += advances[i] + justification）。
 */
static int xtc_justifyExtraAtCol(const XtcRowJustify* jc, const char* vtext,
                                 int rowStart, int col)
{
    int k;
    int tail;
    if (!jc || !jc->active) return 0;
    k = xtc_justifyGapsBefore(jc, vtext, rowStart, col);
    tail = k - (jc->gapTotal - jc->rem);
    if (tail < 0) tail = 0;
    if (tail > jc->rem) tail = jc->rem;
    return jc->bonus * k + tail;
}

/**
 * @brief      可视行内列 → 内容 x（对齐偏移 + justify 分摊 + 自然宽）。
 * @details    绘制（底色/选区高亮/文字）、光标矩形、命中逆推、选区
 *             条带共用本函数（P0-26：justify 行只有一套 x 坐标）。
 * @param      self 目标控件；NULL 返回 0。
 * @param      row 可视行；NULL 返回 0。
 * @param      rowIndex 行下标（xtc_rowJustifyOf 判末行用）。
 * @param      font 度量字体（调用方浅拷贝件）。
 * @param      vtext 逻辑行视觉文本（与 row->start/len 同坐标系）。
 * @param      col 可视列（视觉文本字节位；低于行首按行首钳制）。
 * @return     内容坐标 x（>= 0）。
 * @note       [B6 2026-12-07] 度量逐段消费格式段（xtc_rowMeasureRange →
 *             xtc_formatWidthRange 按段取字体）；新属性（前景/背景/删除线/
 *             上划线）按 Qt 口径不参与 advance ⇒ 度量值与无这些属性时
 *             逐值相同，回归用例锁该等价性。
 */
static int xtc_rowColX(const XTextControl* self,
                       const XTextControlVisualRow* row, int rowIndex,
                       const XFont* font, const char* vtext, int col)
{
    XtcRowJustify jc;
    if (!self || !row) return 0;
    jc = xtc_rowJustifyOf(self, row, rowIndex, vtext);
    if (col < row->start) col = row->start;
    return xtc_rowAlignOffset(self, row) +
           xtc_justifyExtraAtCol(&jc, vtext, row->start, col) +
           xtc_rowMeasureRange(self, row->line, font, vtext, row->start, col);
}

/**
 * @brief      逻辑行"视觉文本"：preedit 组合行把组合串 splice 进文档行
 *             （IME 预编辑串计入布局，对标 Qt preeditArea 参与折行）。
 * @param      heap 输出堆缓冲（非组合行为 NULL，无需释放）。
 * @return     视觉文本借用/堆指针；长度 = 行长 + preedit 字节长。
 */
static const char* xtc_visualLineText(const XTextControl* self, int line,
                                      char** heap)
{
    int pLine;
    int pCol;
    *heap = NULL;
    const char* docText = xtc_lineText(self, line);
    int docLen = xtc_lineLen(self, line);
    if (!xtc_preeditLineCol(self, &pLine, &pCol) || pLine != line)
        return docText;
    {
        int preLen = xtc_preeditLen(self);
        if (pCol > docLen) pCol = docLen;
        *heap = (char*)XMalloc_System((size_t)docLen + (size_t)preLen + 1);
        if (!*heap) return docText;
        XMemcpy(*heap, docText, (size_t)pCol);
        XMemcpy(*heap + pCol, self->m_preedit, (size_t)preLen);
        XMemcpy(*heap + pCol + preLen, docText + pCol,
                (size_t)(docLen - pCol) + 1);
    }
    return *heap;
}

/** @brief 逻辑行视觉文本字节长（行长 + 组合行 preedit 占位）。 */
static int xtc_visualLineLen(const XTextControl* self, int line)
{
    int pLine;
    int pCol;
    int len = xtc_lineLen(self, line);
    if (xtc_preeditLineCol(self, &pLine, &pCol) && pLine == line)
        len += xtc_preeditLen(self);
    return len;
}

/** @brief 解码 s 处一个 UTF-8 码点；seq 输出字节长（与 XTextUtf8 同口径）。 */
static uint32_t xtc_decodeCp(const char* s, int remain, int* seq)
{
    unsigned char c0 = (unsigned char)s[0];
    int n = XTextUtf8_seqLen(s, remain);
    *seq = n > 0 ? n : 1;
    if (*seq >= 2 && (c0 & 0xE0) == 0xC0)
        return ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
    if (*seq >= 3 && (c0 & 0xF0) == 0xE0)
        return ((uint32_t)(c0 & 0x0F) << 12) |
               ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
    if (*seq >= 4 && (c0 & 0xF8) == 0xF0)
        return ((uint32_t)(c0 & 0x07) << 18) |
               ((uint32_t)(s[1] & 0x3F) << 12) |
               ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
    return c0;
}

/** @brief CJK 码点判定（断行"逐字可断"类的简化 UAX#14 承载）。 */
static bool xtc_isCjkCp(uint32_t cp)
{
    return (cp >= 0x1100 && cp <= 0x11FF) ||   /* Hangul Jamo */
           (cp >= 0x2E80 && cp <= 0x9FFF) ||   /* CJK 部首/假名/统一表意 */
           (cp >= 0xAC00 && cp <= 0xD7A3) ||   /* Hangul 音节 */
           (cp >= 0xF900 && cp <= 0xFAFF) ||   /* 兼容表意 */
           (cp >= 0xFE30 && cp <= 0xFE4F) ||   /* CJK 兼容形式 */
           (cp >= 0xFF00 && cp <= 0xFF60) ||   /* 全角形式 */
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x20000 && cp <= 0x3FFFD);   /* 扩展表意平面 */
}

/** @brief 码点断行类（对标 UAX#14 简化：空白/CJK/词/标点）。 */
typedef enum XtcCpClass
{
    XTC_CP_SPACE = 0, /**< ASCII 空白。 */
    XTC_CP_CJK,       /**< CJK/全角（逐字可断）。 */
    XTC_CP_WORD,      /**< 词字符（字母数字下划线/其它非 CJK 文字）。 */
    XTC_CP_PUNCT      /**< 标点/符号。 */
} XtcCpClass;

/** @brief 码点断行类判定。 */
static int xtc_cpClass(uint32_t cp)
{
    if (cp == ' ' || cp == '\t' || cp == 0x0B || cp == 0x0C)
        return XTC_CP_SPACE;
    if (xtc_isCjkCp(cp)) return XTC_CP_CJK;
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
        (cp >= '0' && cp <= '9') || cp == '_' || cp >= 0x80)
        return XTC_CP_WORD;
    return XTC_CP_PUNCT;
}

/** 行禁首字符（kinsoku：这些标点不落行首，对标中文排版禁则）。 */
static const uint32_t xtc_kinsokuBefore[] = {
    0x3001, 0x3002, 0x3009, 0x300B, 0x300D, 0x300F, 0x3011, 0x3015,
    0x3017, 0x3019, 0x301B, 0xFF01, 0xFF09, 0xFF0C, 0xFF1A, 0xFF1B,
    0xFF1F, 0xFF5D, 0x2019, 0x201D, 0x2026, 0x2014
};
/** 行禁尾字符（开括号/引号不落行尾）。 */
static const uint32_t xtc_kinsokuAfter[] = {
    0x3008, 0x300A, 0x300C, 0x300E, 0x3010, 0x3014, 0xFF08, 0xFF5B,
    0x2018, 0x201C
};

/** @brief 禁则查表。 */
static bool xtc_inCpTable(const uint32_t* table, int count, uint32_t cp)
{
    int i;
    for (i = 0; i < count; ++i)
        if (table[i] == cp) return true;
    return false;
}

/**
 * @brief      prev 与 cur 之间是否可断行（cur 落行首的断点判定）。
 * @details    对标 QTextOption::WrapMode：WordWrap 下 CJK 逐字可断、
 *             Latin 按词边界（空白后断）、长词由扫描兜底硬断；
 *             WrapAnywhere 逐字断；行首不留空白；CJK 禁则成对约束。
 */
static bool xtc_canBreakBefore(int mode, uint32_t prevCp, int prevClass,
                               uint32_t curCp, int curClass)
{
    if (curClass == XTC_CP_SPACE) return false; /* 行首不留空白（空格悬挂行尾）。 */
    if (mode == (int)XTextControlWrap_Anywhere) return true;
    if (xtc_inCpTable(xtc_kinsokuBefore,
                      (int)(sizeof(xtc_kinsokuBefore) / sizeof(uint32_t)),
                      curCp))
        return false;
    if (xtc_inCpTable(xtc_kinsokuAfter,
                      (int)(sizeof(xtc_kinsokuAfter) / sizeof(uint32_t)),
                      prevCp))
        return false;
    if (prevClass == XTC_CP_SPACE) return true;  /* 词界（空白之后）。 */
    if (curClass == XTC_CP_CJK) return true;     /* CJK 逐字可断。 */
    if (prevClass == XTC_CP_CJK) return true;    /* CJK 后接西文/标点可断。 */
    if (prevClass == XTC_CP_PUNCT) return true;  /* 逗号/分号等后可断。 */
    return false;                                /* 词内（WORD|WORD/标点粘前）。 */
}

/**
 * @brief      可视行入数组（容量不足倍增扩容）。
 * @details    全量重建与增量更新共用：arr/count/cap 既可以指向缓存本体
 *             （m_visualRows/m_visualCount/m_visualCap），也可以指向增量
 *             路径的暂存数组，保证两条路径产物逐条一致。
 */
static bool xtc_layoutPushRow(XTextControlVisualRow** arr, int* count,
                              int* cap, int line, int start, int len,
                              int width, int height, int ascent)
{
    if (*count >= *cap) {
        int newCap = *cap > 0 ? *cap * 2 : XTC_CAP_GROW;
        XTextControlVisualRow* grown = (XTextControlVisualRow*)XRealloc_System(
            *arr, (size_t)newCap * sizeof(XTextControlVisualRow));
        if (!grown) return false;
        *arr = grown;
        *cap = newCap;
    }
    (*arr)[*count].line = line;
    (*arr)[*count].start = start;
    (*arr)[*count].len = len;
    (*arr)[*count].width = width;
    /* [SP-02B] 行盒度量随行段写入；y 由重建/增量收尾按前缀和统一赋值
       （-1=未计算，几何读点据此回退扫描）。 */
    (*arr)[*count].height = height;
    (*arr)[*count].ascent = ascent;
    (*arr)[*count].y = -1;
    ++*count;
    return true;
}

/**
 * @brief      可视行入数组（带行盒度量；行段文本用于覆盖段最大字体度量）。
 * @details    SP-02B：行高/基线按该可视行 [start,start+len) 内覆盖段的
 *             最大字体度量增高（xtc_rowFontMetrics 与布局同一字体源），
 *             再经 xtc_layoutPushRow 落数组。
 */
static bool xtc_layoutPushRowMF(const XTextControl* self, int line,
                                const char* text,
                                XTextControlVisualRow** arr, int* count,
                                int* cap, int start, int len, int width)
{
    int height = 0;
    int ascent = 0;
    xtc_rowFontMetrics(self, line, text, start, start + len, &height,
                       &ascent);
    return xtc_layoutPushRow(arr, count, cap, line, start, len, width,
                             height, ascent);
}

/**
 * @brief      单逻辑行断行扫描（宽度优先贪心，对标 QTextLayout 断行）。
 * @details    逐码点累宽；越界时优先回退到最近断点（词界/CJK 码点间），
 *             行内无断点则当前码点前硬断（长词超行宽，对标 Qt 长词
 *             hard-break）；行首码点恒被接纳（避免死循环）。行段写入
 *             arr/count/cap 指向的数组（全量/增量共用，见
 *             xtc_layoutPushRow）；任一段入队失败返回 false。
 * @param      wrapW 折行像素宽（<=0 = 不按像素折行；仅列宽约束生效）。
 * @param      maxCols 每行字符列数上限（>=0 生效；-1 = 不限）。列宽口径
 *             对标 Qt 6.8 FixedColumnWidth → QTextLine::setNumColumns
 *             （qtextlayout.cpp:1652-1659）：以**字形数**为界，不做平均
 *             字符宽的像素折算。
 * @note       【已知偏差·列上限的边界归属】Qt 的列上限判定发生在**提交点**
 *             （词界提交 / 逐字提交），判定用的字形数**不含**末词的行尾
 *             空格（qtextlayout.cpp:1772：提交点处 glyphCount > maxGlyphs
 *             才拒收本次提交 ⇒ 该行可含「上限字形数 + 行尾空格」）。
 *             本实现按**可视行已收字符数**（含行尾空格）判定 ⇒ ①词界口径
 *             下行尾空格计入上限，上限 = 词长×k−1 时比 Qt 早折一个词；
 *             ②逐字口径下本实现不溢出上限，而 Qt 可溢出上限（上限+1）。
 *             本机 Qt 6.8.0 offscreen 探针同文本同视口对拍（2026-11-20，
 *             文本 "aaa aaa …"×10、1200px 视口）：词界 cap7 → Qt
 *             [8,8,8,8,7] / 框架 [4,4,4,4,4,4,4,4,7]；词界 cap11 → Qt
 *             [12,12,12,3] / 框架 [8,8,8,8,7]；词界 cap15 → Qt [16,16,7] /
 *             框架 [12,12,15]；逐字 cap9 → Qt [9,9,10,9,2] / 框架
 *             [9,9,9,9,3]；逐字 cap5 → Qt [5,5,6,5,5,6,5,2] / 框架
 *             [5,5,5,5,5,5,5,4]。差值恒为「一个词尾空格的归属」，
 *             与定宽**像素**模式无关（FixedPixelWidth 的折行宽即给定像素）。
 */
static bool xtc_layoutLine(const XTextControl* self, int wrapMode,
                           const XFont* fontSrc,
                           XTextControlVisualRow** arr, int* count, int* cap,
                           int line, const char* text, int len, int wrapW,
                           int maxCols)
{
    XFont font;
    int rowStart = 0;
    int x = 0;
    int off = 0;
    int lastBreak = -1;   /* 最近断点（视觉文本字节偏移，断在其前）。 */
    int lastBreakW = 0;   /* 断点前累计像素宽。 */
    int lastBreakCol = 0; /* 断点前累计字符数（列宽模式软断后新行计数基准）。 */
    int colCount = 0;     /* 当前可视行已收字符数（列宽模式计数）。 */
    uint32_t prevCp = 0;
    int prevClass = -1;
    int mode = wrapMode;
    /* 「任意处可断」规则（QTextOption::WrapAnywhere /
     * WrapAtWordBoundaryOrAnywhere）：列宽到即断，不等词界。对标 Qt 6.8
     * qtextlayout.cpp:2152-2157——WrapAtWordBoundaryOrAnywhere 遇
     * glyphCount > maxGlyphs 即以 WrapAnywhere 重排 ⇒ 每行恰好
     * maxGlyphs 字（本机 Qt 6.8.0 探针：FixedColumnWidth(10) 每行 10 字）。 */
    int anywhereBreak =
        (mode == (int)XTextControlWrap_Anywhere ||
         mode == (int)XTextControlWrap_WordBoundaryOrAnywhere);
    /* 只读浅拷贝（与源字体共享字符串指针，禁止 deinit）。 */
    XMemcpy(&font, fontSrc, sizeof(XFont));
    while (off < len) {
        uint32_t cp;
        int seq;
        int cls;
        int w;
        cp = xtc_decodeCp(text + off, len - off, &seq);
        cls = xtc_cpClass(cp);
        /* [SP-02B] 逐码点宽按覆盖段字体（与绘制/命中/选区同一度量源
           xtc_rowMeasureGlyph ⇒ row->width 随段字号变，折行位置随之）。 */
        w = xtc_rowMeasureGlyph(self, line, &font, text, off, off + seq);
        if (w < 0) w = 0;
        /* 先记录本码点前的断点机会，再判断溢出：溢出发生时优先断在
           当前码点前（贪心最满行，对标 Qt 断行取最后可行断点）。 */
        if (prevClass >= 0 &&
            xtc_canBreakBefore(mode, prevCp, prevClass, cp, cls)) {
            lastBreak = off;
            lastBreakW = x;
            lastBreakCol = colCount;
        }
        if (off > rowStart) {
            bool overWidth = (wrapW > 0 && x + w > wrapW);
            bool overCap = (maxCols >= 0 && colCount >= maxCols);
            /* 词界口径下列宽到而行内无断点 ⇒ 不折（对标 Qt：长词在列宽
               下溢出不断行，qtextlayout.cpp:1767-1772 的
               glyphCount > maxGlyphs 只在断点机会处生效）。 */
            bool capHold = overCap && !anywhereBreak && lastBreak <= rowStart;
            if (overWidth) {
                /* 越界：优先词界/码点断点，否则硬断当前码点前。 */
                int soft = lastBreak > rowStart;
                int cut = soft ? lastBreak : off;
                int cutW = soft ? lastBreakW : x;
                int cutCol = soft ? lastBreakCol : 0;
                if (!xtc_layoutPushRowMF(self, line, text, arr, count, cap,
                                         rowStart, cut - rowStart, cutW))
                    return false;
                rowStart = cut;
                /* 软断时 [cut, off) 已属新行：其像素宽结转入新行累计值
                   （否则新行宽度漏计导致越界残留）；prevCp/prevClass 亦
                   保持（off 的前码点未变）。硬断则新行自 off 重计。 */
                x = soft ? (x - lastBreakW) : 0;
                colCount = soft ? (colCount - cutCol) : 0;
                lastBreak = -1;
                lastBreakW = 0;
                lastBreakCol = 0;
                if (!soft) prevClass = -1; /* 硬断新行首无前字符。 */
                continue;
            }
            if (overCap && !capHold) {
                int cut;
                int cutW;
                int cutCol;
                int hardBreak;
                if (anywhereBreak) {
                    /* 列宽到即断（可断在词中）：每行恰好 maxCols 字。 */
                    cut = off;
                    cutW = x;
                    cutCol = colCount;
                    hardBreak = 1;
                } else {
                    /* 词界口径：断在行内最后一个断点（Qt：提交点在空白
                       处，字形数超限即拒收本次提交 ⇒ 该行止于上一空白）。 */
                    cut = lastBreak;
                    cutW = lastBreakW;
                    cutCol = lastBreakCol;
                    hardBreak = 0;
                }
                if (!xtc_layoutPushRowMF(self, line, text, arr, count, cap,
                                         rowStart, cut - rowStart, cutW))
                    return false;
                rowStart = cut;
                x = x - cutW;
                colCount = colCount - cutCol;
                lastBreak = -1;
                lastBreakW = 0;
                lastBreakCol = 0;
                /* 硬断（列宽到即断）新行首无前字符；软断与像素折行同口径
                   ——保留 prevCp/prevClass（[cut, off) 属新行，前码点未变）。 */
                if (hardBreak) prevClass = -1;
                continue;
            }
            /* capHold：列宽到但行内无断点 ⇒ 本字符照常并入本行。 */
        }
        x += w;
        off += seq;
        colCount++;
        prevCp = cp;
        prevClass = cls;
    }
    return xtc_layoutPushRowMF(self, line, text, arr, count, cap, rowStart,
                               len - rowStart, x);
}

/** @brief 行高（逐可视行；0=未设回落基行高，>=1）。 */
static int xtc_rowHeightOf(const XTextControl* self, int row)
{
    if (self && self->m_visualRows && row >= 0 &&
        row < self->m_visualCount && self->m_visualRows[row].height > 0)
        return self->m_visualRows[row].height;
    return (self && self->m_lineHeight > 0) ? self->m_lineHeight : 1;
}

/** @brief 行内基线偏移（逐可视行；0=未设回落基基线，钳在行高内）。 */
static int xtc_rowAscentOf(const XTextControl* self, int row)
{
    int height = xtc_rowHeightOf(self, row);
    int ascent;
    if (self && self->m_visualRows && row >= 0 &&
        row < self->m_visualCount && self->m_visualRows[row].ascent > 0)
        ascent = self->m_visualRows[row].ascent;
    else
        ascent = self ? self->m_lineAscent : 0;
    if (ascent < 0) ascent = 0;
    if (ascent > height) ascent = height;
    return ascent;
}

/** @brief 行顶 y（逐行行高前缀和；缓存缺失时现场扫描回退）。 */
static int xtc_rowYOf(const XTextControl* self, int row)
{
    int i;
    int y = 0;
    if (!self || row <= 0 || self->m_visualCount <= 0) return 0;
    if (row >= self->m_visualCount) row = self->m_visualCount - 1;
    if (self->m_visualRows && self->m_visualRows[row].y >= 0)
        return self->m_visualRows[row].y;
    for (i = 0; i < row; ++i) y += xtc_rowHeightOf(self, i);
    return y;
}

/** @brief 按 y 反查可视行（行顶 y 单调，二分；越界钳首/末行）。 */
static int xtc_rowAtY(const XTextControl* self, int y)
{
    int lo;
    int hi;
    if (!self || self->m_visualCount <= 0) return 0;
    if (y <= 0) return 0;
    lo = 0;
    hi = self->m_visualCount - 1;
    while (lo < hi) {
        int mid = lo + (hi - lo + 1) / 2;
        if (xtc_rowYOf(self, mid) <= y)
            lo = mid;
        else
            hi = mid - 1;
    }
    return lo;
}

/** @brief 从 from 行起重算行顶 y 缓存（行高前缀和；增量布局收尾用）。 */
static void xtc_layoutAssignY(XTextControl* self, int from)
{
    int i;
    int y;
    if (!self || !self->m_visualRows) return;
    if (from < 0) from = 0;
    if (from > self->m_visualCount) from = self->m_visualCount;
    y = from > 0 ? xtc_rowYOf(self, from - 1) +
                       xtc_rowHeightOf(self, from - 1)
                 : 0;
    for (i = from; i < self->m_visualCount; ++i) {
        self->m_visualRows[i].y = y;
        y += xtc_rowHeightOf(self, i);
    }
}

/** @brief 重建布局缓存（逻辑行 → 可视行平铺；编辑/度量变更后惰性调用）。 */
static void xtc_rebuildLayout(XTextControl* self)
{
    int i;
    int wrapW = xtc_wrapWidthOf(self);
    int maxCols = xtc_wrapColumnsOf(self);
    self->m_visualCount = 0;
    for (i = 0; i < self->m_lineCount; ++i) {
        char* heap = NULL;
        const char* text = xtc_visualLineText(self, i, &heap);
        int len = xtc_visualLineLen(self, i);
        bool ok;
        /* [B2 2026-12-12] 块左缩进从折行宽扣减：Qt 排版每行可用宽 =
           right − left，left 含 totalLeftMargin（blockIndent），
           qtextdocumentlayout.cpp:3448-3461。无缩进行逐值不变。 */
        int lineWrapW = wrapW;
        if (lineWrapW > 0) {
            lineWrapW -= xtc_blockIndentOf(self, i);
            if (lineWrapW < 0) lineWrapW = 0;
        }
        if (lineWrapW <= 0 && maxCols < 0) {
            /* 不折行：可视行与逻辑行 1:1（对标 NoWrap）。 */
            XFont font;
            int w;
            XMemcpy(&font, &self->m_font, sizeof(XFont));
            w = xtc_rowMeasureRange(self, i, &font, text, 0, len);
            ok = xtc_layoutPushRowMF(self, i, text, &self->m_visualRows,
                                     &self->m_visualCount,
                                     &self->m_visualCap, 0, len,
                                     w > 0 ? w : 0);
        } else {
            ok = xtc_layoutLine(self, self->m_wordWrapMode, &self->m_font,
                                &self->m_visualRows, &self->m_visualCount,
                                &self->m_visualCap, i, text, len,
                                lineWrapW, maxCols);
        }
        /* 释放先行于失败收口：组合行堆缓冲不能随 break 逃逸
           （对照增量路径 xtc_incrementalLayoutLine 的统一收尾）。 */
        if (heap) XFree_System(heap);
        if (!ok) break;
    }
    /* 行顶 y 统一按行高前缀和赋值（逐行行盒可不同高；滚动/命中/绘制
       同源读点见 xtc_rowYOf/xtc_rowAtY）。 */
    xtc_layoutAssignY(self, 0);
    self->m_layoutValid = true;
}

/** @brief 确保布局缓存有效（全部几何/绘制查询的统一入口）。 */
static void xtc_ensureLayout(XTextControl* self)
{
    if (!self || self->m_layoutValid) return;
    xtc_rebuildLayout(self);
}

/** @brief 可视行数（确保布局后读取；0 逻辑行时为 0）。 */
static int xtc_visualCountOf(XTextControl* self)
{
    if (!self || self->m_lineCount <= 0) return 0;
    xtc_ensureLayout(self);
    return self->m_visualCount > 0 ? self->m_visualCount : 0;
}

/** @brief 内容高度（逐可视行行高之和；滚动范围/文档尺寸同源口径）。
 *  @details SP-02B：行盒可随覆盖段字号增高 ⇒ 高度=末行 y+末行高
 *           （不再是「可视行数 × 单一 m_lineHeight」）；无覆盖段时与旧
 *           口径逐值相等。 */
static int xtc_contentHeight(XTextControl* self)
{
    int n = xtc_visualCountOf(self);
    if (n <= 0) return 0;
    return xtc_rowYOf(self, n - 1) + xtc_rowHeightOf(self, n - 1);
}

/** @brief 首个 line >= L 的可视行下标（行序单调，二分）。 */
static int xtc_rowLowerBound(const XTextControl* self, int line)
{
    int lo = 0;
    int hi = self->m_visualCount;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (self->m_visualRows[mid].line < line)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/**
 * @brief      增量布局：单个逻辑行内容变化时仅重算该行的可视行段。
 * @details    前置：编辑前缓存有效（由调用方在整体失效前捕获），且变更
 *             仅落在单个逻辑行（编辑串不含 '\n'，逻辑行数不变）。做法：
 *             按当前内容（含 preedit 视觉串，
 *             与全量重建同一套 xtc_visualLineText/xtc_layoutLine 度量）
 *             重算该行新可视行段，整体替换旧可视行区间 [first,last)
 *             （相当于"保留前缀 + 变更行段 + 保留后缀"三段中的前/后缀
 *             原样保留、变更段重算）。start 为逻辑行内相对字节
 *             （XTextControlVisualRow 的承载口径），其它逻辑行的
 *             (line,start,len,width) 不受单行编辑影响，无需平移；本次
 *             编辑造成的字节差体现在替换段自身的 len/width 重算里。
 *             护栏：核对缓存覆盖行与当前文档行数一致（0 与 lineCount-1），
 *             setText 等绕过 rawInsert/rawRemove 直改行模型的场景回退
 *             全量重建。任一步失败保持缓存失效（惰性全量，正确性优先）。
 * @return     true = 缓存已增量更新并置有效；false = 保持失效。
 */
static bool xtc_incrementalLayoutLine(XTextControl* self, int line)
{
    XTextControlVisualRow* rows = NULL; /* 新行段暂存（独立扩容数组）。 */
    int count = 0;
    int cap = 0;
    int wrapW;
    int maxCols;
    int first;
    int last;
    int diff;
    char* heap = NULL;
    const char* text;
    int len;
    bool ok = false;

    if (!self) return false;
    /* 注意：进入本函数时 m_layoutValid 恒为 false（调用方 rawInsert/
       rawRemove 已先整体失效）；"编辑前缓存有效"由调用方以局部快照
       捕获并自行判定，此处不再重复检查。 */
    if (line < 0 || line >= self->m_lineCount) return false;
    if (self->m_visualCount <= 0 || !self->m_visualRows) return false;
    /* 护栏：缓存须恰好覆盖 0..lineCount-1 行（行序单调 + 首尾行号核对）。 */
    if (self->m_visualRows[0].line != 0 ||
        self->m_visualRows[self->m_visualCount - 1].line !=
            self->m_lineCount - 1)
        return false;
    wrapW = xtc_wrapWidthOf(self);
    maxCols = xtc_wrapColumnsOf(self);
    /* [B2 2026-12-12] 与全量重建同口径：块左缩进从该行折行宽扣减。 */
    if (wrapW > 0) {
        wrapW -= xtc_blockIndentOf(self, line);
        if (wrapW < 0) wrapW = 0;
    }
    text = xtc_visualLineText(self, line, &heap);
    len = xtc_visualLineLen(self, line);
    if (wrapW <= 0 && maxCols < 0) {
        /* 不折行：该行可视行恒 1 条（与全量重建同口径）。 */
        XFont font;
        int w;
        XMemcpy(&font, &self->m_font, sizeof(XFont));
        w = xtc_rowMeasureRange(self, line, &font, text, 0, len);
        if (!xtc_layoutPushRowMF(self, line, text, &rows, &count, &cap, 0,
                                 len, w > 0 ? w : 0))
            goto done;
    } else {
        if (!xtc_layoutLine(self, self->m_wordWrapMode, &self->m_font,
                            &rows, &count, &cap, line, text, len, wrapW,
                            maxCols))
            goto done;
    }
    /* 定位旧可视行区间 [first, last) 并原位拼接。 */
    first = xtc_rowLowerBound(self, line);
    last = first;
    while (last < self->m_visualCount &&
           self->m_visualRows[last].line == line)
        ++last;
    diff = count - (last - first);
    if (diff > 0) {
        /* 行段变多：先一次性扩容再搬移（新行段变宽，尾部让位）。 */
        if (self->m_visualCount + diff > self->m_visualCap) {
            int newCap = self->m_visualCap > 0 ? self->m_visualCap
                                               : XTC_CAP_GROW;
            XTextControlVisualRow* grown;
            while (newCap < self->m_visualCount + diff) newCap *= 2;
            grown = (XTextControlVisualRow*)XRealloc_System(
                self->m_visualRows,
                (size_t)newCap * sizeof(XTextControlVisualRow));
            if (!grown) goto done;
            self->m_visualRows = grown;
            self->m_visualCap = newCap;
        }
    }
    if (diff != 0) {
        /* 尾段 [last, visualCount) 搬到新行段之后：目的地 = first + count
           （新行段宽度），增减两向通用；memmove 容忍区间重叠。 */
        XMemmove(&self->m_visualRows[first + count], &self->m_visualRows[last],
                 (size_t)(self->m_visualCount - last) *
                     sizeof(XTextControlVisualRow));
    }
    XMemcpy(&self->m_visualRows[first], rows,
            (size_t)count * sizeof(XTextControlVisualRow));
    self->m_visualCount += diff;
    /* [SP-02B] 变更行行盒可能增高/降低 ⇒ 从该行首重算后续行顶 y
       （前缀和只影响后缀；绘制/命中/文档高度同源）。 */
    xtc_layoutAssignY(self, first);
    self->m_layoutValid = true;
    ok = true;
done:
    if (heap) XFree_System(heap);
    if (rows) XFree_System(rows);
    return ok;
}

/**
 * @brief      绝对位置 → (可视行, 可视行内字节列)。
 * @details    位置 → 逻辑 (行,列) → preedit 视觉列 → 该逻辑行可视行段内
 *             查找归属行（软断点处光标归属前行行尾，对标 Qt）。
 */
static void xtc_posToVisualRowCol(XTextControl* self, int pos, int* outRow,
                                  int* outCol)
{
    int line;
    int col;
    int vcol;
    int row;
    if (outRow) *outRow = 0;
    if (outCol) *outCol = 0;
    if (!self || self->m_visualCount <= 0) return;
    xtc_posToLineCol(self, pos, &line, &col);
    vcol = xtc_docColToVisualCol(self, line, col);
    row = xtc_rowLowerBound(self, line);
    if (row >= self->m_visualCount) row = self->m_visualCount - 1;
    while (row + 1 < self->m_visualCount &&
           self->m_visualRows[row].line == line &&
           vcol > self->m_visualRows[row].start + self->m_visualRows[row].len)
        ++row;
    if (self->m_visualRows[row].line != line) {
        /* 位置钳到行外（越界入参兜底）：取该行首可视行。 */
        row = xtc_rowLowerBound(self, line);
        if (row >= self->m_visualCount) row = self->m_visualCount - 1;
        vcol = self->m_visualRows[row].start;
    }
    /* 软断点字节归属歧义：Home 触发的光标边沿把行首字节解析到下一
       可视行行首（对标 Qt 光标边沿跟踪）。 */
    if (pos == self->m_cursorPosition && self->m_cursorAtRowStart &&
        vcol == self->m_visualRows[row].start + self->m_visualRows[row].len &&
        vcol < xtc_visualLineLen(self, line) &&
        row + 1 < self->m_visualCount)
        ++row;
    if (outRow) *outRow = row;
    if (outCol) *outCol = vcol - self->m_visualRows[row].start;
}

/**
 * @brief      可视行 + X 像素 → 行内字节列（对标 hitTest 列扫描，行内钳位）。
 * @note       [B6 2026-12-07] 命中逐段消费格式段：逐字胞步进走
 *             xtc_rowMeasureGlyph（内部 xtc_formatGlyphAdvance 按段取字体）。
 *             前景/背景色与删除线/上划线**不改变 glyph advance**（Qt：
 *             QTextCharFormat 的颜色/装饰只影响绘制，qtextlayout.cpp 的
 *             度量链只问字体引擎）⇒ 本函数对新属性维度的正确行为就是
 *             「结果与无段时逐值相同」，由回归用例锁住。
 */
static int xtc_rowXToCol(XTextControl* self, int row, int x)
{
    XFont font;
    const char* text;
    char* heap = NULL;
    int line;
    int from;
    int to;
    int off;
    if (!self || row < 0 || row >= self->m_visualCount) return 0;
    line = self->m_visualRows[row].line;
    from = self->m_visualRows[row].start;
    to = from + self->m_visualRows[row].len;
    text = xtc_visualLineText(self, line, &heap);
    /* 只读浅拷贝（与 self->m_font 共享字符串指针，禁止 deinit）。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    off = from;
    if (x > 0) {
        while (off < to) {
            int w = xtc_rowMeasureGlyph(self, line, &font, text, off, to);
            if (x < w) break;
            x -= w;
            off += XTextUtf8_seqLen(text + off, to - off);
        }
    }
    if (heap) XFree_System(heap);
    return off - self->m_visualRows[row].start;
}

/**
 * @brief      (可视行, 行内字节列) → 绝对位置（经视觉列→文档列逆映射）。
 */
static int xtc_visualRowColToPos(XTextControl* self, int row, int col)
{
    int line;
    int vcol;
    int docCol;
    int len;
    if (!self || row < 0 || row >= self->m_visualCount) return 0;
    line = self->m_visualRows[row].line;
    len = self->m_visualRows[row].len;
    if (col < 0) col = 0;
    if (col > len) col = len;
    vcol = self->m_visualRows[row].start + col;
    docCol = xtc_visualColToDocCol(self, line, vcol);
    return xtc_lineColToPos(self, line, docCol);
}

/** @brief 是否有选区。 */
static bool xtc_hasSelection(const XTextControl* self)
{
    return self && self->m_cursorPosition != self->m_cursorAnchor;
}

/** @brief 选区起点。 */
static int xtc_selectionStart(const XTextControl* self)
{
    return self->m_cursorPosition < self->m_cursorAnchor
               ? self->m_cursorPosition : self->m_cursorAnchor;
}

/** @brief 选区终点。 */
static int xtc_selectionEnd(const XTextControl* self)
{
    return self->m_cursorPosition < self->m_cursorAnchor
               ? self->m_cursorAnchor : self->m_cursorPosition;
}

/** @brief 矩形并集。 */
static void xtc_rectUnion(XRect* r, const XRect* other)
{
    int x1 = r->x + r->width < other->x + other->width
                 ? other->x + other->width : r->x + r->width;
    int y1 = r->y + r->height < other->y + other->height
                 ? other->y + other->height : r->y + r->height;
    if (other->x < r->x) r->x = other->x;
    if (other->y < r->y) r->y = other->y;
    r->width = x1 - r->x;
    r->height = y1 - r->y;
}

/** @brief 调色板取色（ARGB32；调色板模块裁剪时回退黑色）。 */
static uint32_t xtc_paletteColor(const XTextControl* self, int role)
{
#if XPALETTE_ON
    XColor c = XPalette_color((XPalette*)&self->m_palette,
                              XPaletteColorGroup_Active,
                              (XPaletteColorRole)role);
    return XColor_rgba(&c);
#else
    (void)self; (void)role;
    return 0xFF000000u;
#endif
}

/** @brief 堆分配拷贝（失败返回 NULL）。 */
static char* xtc_strdupN(const char* src, int len)
{
    char* out;
    if (len < 0) len = src ? (int)XStrlen(src) : 0;
    out = (char*)XMalloc_System((size_t)len + 1);
    if (!out) return NULL;
    if (len > 0 && src) XMemcpy(out, src, (size_t)len);
    out[len] = '\0';
    return out;
}

/** @brief ASCII 小写（查找大小写折叠的平铺近似）。 */
static char xtc_lowerChar(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/** @brief 词字符判定：ASCII 字母数字/下划线或任意非 ASCII 字节。 */
static bool xtc_isWordByte(unsigned char c)
{
    if (c >= 0x80) return true;
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == '_')
        return true;
    return false;
}

/* ==================== 信号发射（XObject_emitSignal，真发射） ==================== */

/** @brief 无参信号发射。 */
static void xtc_emitVoid(XTextControl* self, void* (*signal)(XTextControl*))
{
    XVarList* args;
    if (!self) return;
    args = XVarList_create(0);
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief bool 单参信号发射。 */
static void xtc_emitBool(XTextControl* self, void* (*signal)(XTextControl*, bool),
                         bool value)
{
    XVarList* args;
    if (!self) return;
    args = XVarList_Create(XVar(bool, value));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief int 单参信号发射。 */
static void xtc_emitInt(XTextControl* self, void* (*signal)(XTextControl*, int),
                        int value)
{
    XVarList* args;
    if (!self) return;
    args = XVarList_Create(XVar(int, value));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 字符串单参信号载荷删除器（释放发射时的堆拷贝）。 */
static void xtc_emitString_signal_del(struct XVarList* list)
{
    XVarList_args_1(list, char*, copy);
    if (copy)
        XFree_System((void*)copy);
}

/** @brief 字符串单参信号发射（拷贝进 XVarList，随槽调用后释放）。 */
static void xtc_emitString(XTextControl* self,
                           void* (*signal)(XTextControl*, const char*),
                           const char* value)
{
    XVarList* args;
    char* copy;
    if (!self) return;
    copy = xtc_strdupN(value, -1);
    if (!copy) return;
    args = XVarList_Create(XVar(char*, copy));
    if (!args) {
        XFree_System(copy);
        return;
    }
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args,
                           xtc_emitString_signal_del, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
        XFree_System(copy);
    }
}

/** @brief 矩形单参信号发射（NULL 视为全文档矩形）。 */
static void xtc_emitRect(XTextControl* self,
                         void* (*signal)(XTextControl*, const XRect*),
                         const XRect* rect)
{
    XVarList* args;
    XRect area;
    if (!self) return;
    if (rect) {
        area = *rect;
    } else {
        int width = self->m_textWidth > 0 ? self->m_textWidth : 0;
        /* 全文档矩形高度按可视行数（软换行计入）。 */
        XRect_init(&area, 0, 0, width, xtc_contentHeight(self));
    }
    args = XVarList_Create(XVar(XRect, area));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/** @brief 尺寸单参信号发射（NULL 视为当前文档尺寸）。 */
static void xtc_emitSize(XTextControl* self,
                         void* (*signal)(XTextControl*, const XSize*),
                         const XSize* size)
{
    XVarList* args;
    XSize value;
    if (!self) return;
    if (size) {
        value = *size;
    } else {
        value = XTextControl_size(self);
    }
    args = XVarList_Create(XVar(XSize, value));
    if (!args) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, (size_t)signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== 通知辅助（对标 Private 通知路径） ==================== */

/** @brief 光标矩形 ±4 扩展（对标 cursorRectPlusUnicodeDirectionMarkers）。 */
static XRect xtc_cursorRepaintRect(const XTextControl* self)
{
    XRect r = XTextControl_cursorRect(self);
    r.x -= 4;
    r.width += 8;
    return r;
}

/** @brief 光标重绘请求（对标 repaintCursor）。 */
static void xtc_repaintCursor(XTextControl* self)
{
    XRect r = xtc_cursorRepaintRect(self);
    xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
}

/**
 * @brief      选区变化通知（对标 QWidgetTextControlPrivate::selectionChanged）。
 * @details    force 时无条件发射 selectionChanged；否则按位置/锚点去重，
 *             选区有无翻转时发射 copyAvailable；收尾发射 microFocusChanged
 *             并记录 lastSelection。
 */
static void xtc_notifySelection(XTextControl* self, bool force)
{
    bool hadSelection;
    bool stateChange;
    if (!self) return;
    if (force)
        xtc_emitVoid(self, XTextControl_selectionChanged_signal);
    if (self->m_cursorPosition == self->m_lastSelPosition &&
        self->m_cursorAnchor == self->m_lastSelAnchor)
        return;
    hadSelection = (self->m_lastSelPosition != self->m_lastSelAnchor);
    stateChange = xtc_hasSelection(self) != hadSelection;
    if (stateChange)
        xtc_emitBool(self, XTextControl_copyAvailable_signal,
                     xtc_hasSelection(self));
    if (!force && (stateChange ||
                   (xtc_hasSelection(self) &&
                    (self->m_cursorPosition != self->m_lastSelPosition ||
                     self->m_cursorAnchor != self->m_lastSelAnchor))))
        xtc_emitVoid(self, XTextControl_selectionChanged_signal);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
    self->m_lastSelPosition = self->m_cursorPosition;
    self->m_lastSelAnchor = self->m_cursorAnchor;
}

/**
 * @brief      旧/新选区重绘请求（对标 repaintOldAndNewSelection 的平铺并集）。
 */
static void xtc_repaintOldAndNewSelection(XTextControl* self, int oldPos,
                                          int oldAnchor)
{
    XRect r;
    if (!self) return;
    r = XTextControl_cursorRect(self);
    if (oldPos != oldAnchor) {
        XRect oldSel = XTextControl_selectionRectAt(self, oldPos, oldAnchor);
        xtc_rectUnion(&r, &oldSel);
    }
    if (xtc_hasSelection(self)) {
        XRect sel = XTextControl_selectionRect(self);
        xtc_rectUnion(&r, &sel);
    }
    xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
}

/**
 * @brief      当前字符格式通知（对标 updateCurrentCharFormat；位值去重）。
 */
static void xtc_notifyCharFormat(XTextControl* self)
{
    if (!self || self->m_charFormat == self->m_lastCharFormat) return;
    self->m_lastCharFormat = self->m_charFormat;
    xtc_emitInt(self, XTextControl_currentCharFormatChanged_signal,
                self->m_charFormat);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

/**
 * @brief      由文档光标位派生当前字符格式位集（对标
 *             QWidgetTextControlPrivate::updateCurrentCharFormat，
 *             qwidgettextcontrol.cpp:289-298：取 `cursor.charFormat()`，
 *             与 lastCharFormat 同值早退后才发 currentCharFormatChanged）。
 * @details    光标移动/键盘/鼠标/内容变化后调用：读
 *             `XTextDocument_charFormatAt(m_textDoc, m_cursorPosition)` 的
 *             片段格式（QTextCursor::charFormat 派生规则，见
 *             XTextDocument.h 该函数注释）映射为平铺位集
 *             （Bold=1 / Italic=2 / Underline=4，位值与
 *             XTextEditCharFormatProp 同源）。
 *             控制器格式承载是 int 位集（本头文件头注登记的既有边界）⇒
 *             族名/字号/前景/背景不在本位集内；XTextEdit 壳另按其富文本文档
 *             把这些属性派生进 `XTextCharFormat` 信号载荷（见
 *             XTextEdit.c 的 xte_deriveCurrentCharFormat）。
 *             无文档（纯行模型路径）时保持 setter 写入的位集不变（既有
 *             行为），只走同值去重的通知。
 * @param self 目标控制器；NULL 忽略。
 * @return 无返回值。
 */
static void xtc_updateCurrentCharFormat(XTextControl* self)
{
#if XTEXTDOCUMENT_ON
    if (self && self->m_textDoc) {
        XTDCharFormat f;
        XMemset(&f, 0, sizeof(f)); /* 栈上格式先清零（MSVC /RTC1）。 */
        XTextDocument_charFormatAt(self->m_textDoc, self->m_cursorPosition,
                                   &f);
        self->m_charFormat = (f.bold ? 0x01 : 0) | (f.italic ? 0x02 : 0) |
                             (f.underline ? 0x04 : 0);
        if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
        if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    }
#endif
    xtc_notifyCharFormat(self);
}

/** @brief 光标位置变化通知（对标 _q_emitCursorPosChanged）。 */
static void xtc_notifyCursorPosition(XTextControl* self, int oldPos)
{
    if (!self || self->m_cursorPosition == oldPos) return;
    xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

/** @brief 设置光标可见开关（对标 setCursorVisible；联动闪烁定时器）。 */
static void xtc_setCursorVisible(XTextControl* self, bool visible)
{
    if (!self || self->m_cursorVisible == visible) return;
    self->m_cursorVisible = visible;
    if (self->m_cursorBlinkTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_cursorBlinkTimer);
        self->m_cursorBlinkTimer = XTIMER_INVALID_ID;
    }
    if (visible) {
        self->m_cursorBlinkTimer = XObject_startTimer(
            (XObject*)self, XTC_CURSOR_FLASH_MS / 2, XTimerType_CoarseTimer);
    }
    self->m_cursorOn = visible;
    xtc_repaintCursor(self);
}

/** @brief 当前选区矩形（内容坐标；跨可视行逐行条带并集，含行内部分选中）。 */
static XRect xtc_selectionRectImpl(const XTextControl* self, int position,
                                   int anchor)
{
    XRect r;
    XFont font;
    int start;
    int end;
    int startRow;
    int startCol;
    int endRow;
    int endCol;
    int i;
    char* heap = NULL;
    int builtLine = -1;
    const char* builtText = NULL;
    if (!self) {
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    if (position == anchor)
        return XTextControl_cursorRectAt(self, position);
    start = position < anchor ? position : anchor;
    end = position < anchor ? anchor : position;
    xtc_ensureLayout((XTextControl*)self);
    xtc_posToVisualRowCol((XTextControl*)self, start, &startRow, &startCol);
    xtc_posToVisualRowCol((XTextControl*)self, end, &endRow, &endCol);
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    XRect_init(&r, 0, 0, 0, 0);
    for (i = startRow; i <= endRow && i < self->m_visualCount; ++i) {
        const XTextControlVisualRow* row = &self->m_visualRows[i];
        const char* text;
        int from = (i == startRow) ? startCol : 0;
        int to = (i == endRow) ? endCol : row->len;
        XRect lineRect;
        if (row->line != builtLine) {
            if (heap) {
                XFree_System(heap);
                heap = NULL;
            }
            builtText = xtc_visualLineText(self, row->line, &heap);
            builtLine = row->line;
        }
        text = builtText;
        if (to > row->len) to = row->len;
        /* 行 x 随对齐 + justify 词距分摊（P0-26）：与 draw/cursorRectAt/
           hitTest 同一几何源（xtc_rowColX），起笔与条带宽都是撑宽后的
           坐标——两端对齐下选区高亮不得落后于文字。 */
        {
            int xs = xtc_rowColX(self, row, i, &font, text,
                                 row->start + from);
            int xe = xtc_rowColX(self, row, i, &font, text,
                                 row->start + to);
            XRect_init(&lineRect, xs, xtc_rowYOf(self, i), xe - xs,
                       xtc_rowHeightOf(self, i));
        }
        if (i == startRow)
            r = lineRect;
        else
            xtc_rectUnion(&r, &lineRect);
    }
    if (heap) XFree_System(heap);
    /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
    /* 对标 Qt：有效选区矩形 ±1 外扩。 */
    r.x -= 1;
    r.y -= 1;
    r.width += 2;
    r.height += 2;
    return r;
}

/* ==================== 撤销/重做（命令差量栈 + 组） ==================== */

/** @brief 释放单条命令的堆内文本。 */
#if XTEXTDOCUMENT_ON
/* 前向：段快照释放（定义见「编辑态格式覆盖段」节）。 */
static void xtc_commandSpansFree(XTextControlFormatSpan* spans, int count);
#endif

static void xtc_commandClear(XTextControlUndoCommand* cmd)
{
    if (cmd->removed) {
        XFree_System(cmd->removed);
        cmd->removed = NULL;
    }
    if (cmd->inserted) {
        XFree_System(cmd->inserted);
        cmd->inserted = NULL;
    }
#if XTEXTDOCUMENT_ON
    /* [SP-02B] 命令携带的覆盖段快照（被删/被插区间）一并释放。 */
    if (cmd->removedSpans) {
        xtc_commandSpansFree(cmd->removedSpans, cmd->removedSpanCount);
        cmd->removedSpans = NULL;
        cmd->removedSpanCount = 0;
    }
    if (cmd->insertedSpans) {
        xtc_commandSpansFree(cmd->insertedSpans, cmd->insertedSpanCount);
        cmd->insertedSpans = NULL;
        cmd->insertedSpanCount = 0;
    }
#endif
}

/** @brief 清空并释放命令栈。 */
static void xtc_commandStackClear(XTextControlUndoCommand** stack, int* count,
                                  int* cap)
{
    int i;
    if (*stack) {
        for (i = 0; i < *count; ++i)
            xtc_commandClear(&(*stack)[i]);
        XFree_System(*stack);
    }
    *stack = NULL;
    *count = 0;
    *cap = 0;
}

/** @brief 命令入栈（容量不足按步进扩容；失败返回 false）。 */
static bool xtc_commandPush(XTextControlUndoCommand** stack, int* count,
                            int* cap, const XTextControlUndoCommand* cmd)
{
    if (*count >= *cap) {
        int newCap = *cap + XTC_CAP_GROW;
        XTextControlUndoCommand* grown = (XTextControlUndoCommand*)XRealloc_System(
            *stack, (size_t)newCap * sizeof(XTextControlUndoCommand));
        if (!grown) return false;
        *stack = grown;
        *cap = newCap;
    }
    (*stack)[*count] = *cmd;
    ++(*count);
    return true;
}

/** @brief 通知 undo/redo 可用态（翻转时发射，对标 forward 信号）。 */
static void xtc_notifyUndoRedo(XTextControl* self)
{
    bool canUndo;
    bool canRedo;
    if (!self) return;
    canUndo = self->m_undoEnabled && self->m_undoCount > 0;
    canRedo = self->m_undoEnabled && self->m_redoCount > 0;
    if (canUndo != self->m_undoAvailable) {
        self->m_undoAvailable = canUndo;
        xtc_emitBool(self, XTextControl_undoAvailable_signal, canUndo);
    }
    if (canRedo != self->m_redoAvailable) {
        self->m_redoAvailable = canRedo;
        xtc_emitBool(self, XTextControl_redoAvailable_signal, canRedo);
    }
}

/** @brief 修改标志置位（翻转时发射 modificationChanged）。 */
static void xtc_setModifiedNotify(XTextControl* self, bool modified)
{
    if (!self || self->m_modified == modified) return;
    self->m_modified = modified;
    xtc_emitBool(self, XTextControl_modificationChanged_signal, modified);
}

/**
 * @brief      新编辑前截断重做栈（对标 Qt QUndoStack::push 的截断语义：
 *             undo 后产生的新命令使既有 redo 段全部过期——redo 段的
 *             pos/文本基于旧文档状态，重放会按过期位置错位修改，直接
 *             损坏文档）。
 * @details    逐条 xtc_commandClear 释放 removed/inserted 堆串防泄漏；
 *             仅清零计数、保留数组容量（undo→键入→undo 高频交替场景
 *             避免反复释放/重分配）；计数翻转后经 xtc_notifyUndoRedo
 *             发 redoAvailable(false)。
 */
static void xtc_truncateRedo(XTextControl* self)
{
    int i;
    if (!self || self->m_redoCount <= 0) return;
    for (i = 0; i < self->m_redoCount; ++i)
        xtc_commandClear(&self->m_redoStack[i]);
    self->m_redoCount = 0;
    xtc_notifyUndoRedo(self);
}

/**
 * @brief      撤销栈深度封顶：丢最旧 drop 条并释放其堆串。
 * @details    与 xtc_truncateRedo 同型：逐条 xtc_commandClear 释放
 *             removed/inserted 堆串后 memmove 前移存活命令；仅清条
 *             目、保留数组容量。仅限 xtc_recordCommand 新命令压栈前
 *             调用（此时 undo 栈独占持有 [0, m_undoCount) 全部命令
 *             的所有权，redo 栈串不受影响）；undo/redo 搬移只在两栈
 *             间转移所有权、不新增条目，无需封顶。键入驱动的 undo
 *             栈原本只增不减，封顶后条数恒 ≤ XTC_UNDO_DEPTH_MAX。
 */
static void xtc_undoEvictOldest(XTextControl* self, int incoming)
{
    int drop;
    int i;
    if (!self || !self->m_undoStack) return;
    drop = self->m_undoCount + incoming - XTC_UNDO_DEPTH_MAX;
    if (drop <= 0) return;
    if (drop > self->m_undoCount) drop = self->m_undoCount;
    for (i = 0; i < drop; ++i)
        xtc_commandClear(&self->m_undoStack[i]);
    XMemmove(&self->m_undoStack[0], &self->m_undoStack[drop],
             (size_t)(self->m_undoCount - drop)
                 * sizeof(XTextControlUndoCommand));
    self->m_undoCount -= drop;
}

/**
 * @brief      记录一条撤销命令（自动分组时与栈顶相邻命令合并，对标
 *             QTextDocument 的键入/删除分组）。
 * @details    合并规则：同为纯插入且位置相接（pos == 上条 pos + 插入长）
 *             → 追加文本；同为纯删除且位置相接（向前/向后两个方向）
 *             → 合并删除串。显式组命令（group != 0）不与任何命令合并。
 *             P0 根因修复：所有新命令记录路径（含合并路径——合并等同
 *             一次新编辑）先截断重做栈；旧实现只压 undo 栈不清 redo
 *             栈，undo→输入→redo 时 redo() 按旧位置重放过期命令损坏
 *             文档。undo 栈唯一写点即本函数（undo/redo 搬移除外），
 *             editInsert/editRemove 及其上游（键入/粘贴/预编辑提交）
 *             全部经此收口。新命令压栈前按 XTC_UNDO_DEPTH_MAX 封顶
 *             逐出最旧命令并释放其堆串（有界撤销深度，见
 *             xtc_undoEvictOldest）。
 */
static int xtc_recordCommand(XTextControl* self, int pos, const char* removed,
                             const char* inserted, int group)
{
    XTextControlUndoCommand cmd;
    if (!self || !self->m_undoEnabled) return -1;
    XMemset(&cmd, 0, sizeof(cmd)); /* [SP-02B] 段快照字段必须零初始化。 */
    xtc_truncateRedo(self);
    if (self->m_undoCount > 0 && group == 0) {
        XTextControlUndoCommand* last = &self->m_undoStack[self->m_undoCount - 1];
        if (last->group == 0 && last->inserted && !last->removed &&
            inserted && !removed) {
            int lastLen = (int)XStrlen(last->inserted);
            int addLen = (int)XStrlen(inserted);
            if (pos == last->pos + lastLen) {
                /* 分配与拷贝分离：strdupN(len=合并长) 会从旧串越界读
                   （ASan 基线扫查抓到的堆越界）。 */
                char* merged = (char*)XMalloc_System(
                    (size_t)lastLen + (size_t)addLen + 1);
                if (merged) {
                    XMemcpy(merged, last->inserted, (size_t)lastLen);
                    XMemcpy(merged + lastLen, inserted, (size_t)addLen);
                    merged[lastLen + addLen] = '\0';
                    XFree_System(last->inserted);
                    last->inserted = merged;
                }
                return self->m_undoCount - 1;
            }
        }
        if (last->group == 0 && last->removed && !last->inserted &&
            removed && !inserted) {
            int lastLen = (int)XStrlen(last->removed);
            int remLen = (int)XStrlen(removed);
            /* 向后连续删除（退格）：新命令在旧命令左侧。 */
            if (pos + remLen == last->pos) {
                char* merged = (char*)XMalloc_System(
                    (size_t)remLen + (size_t)lastLen + 1);
                if (merged) {
                    XMemcpy(merged, removed, (size_t)remLen);
                    XMemcpy(merged + remLen, last->removed, (size_t)lastLen);
                    merged[remLen + lastLen] = '\0';
                    XFree_System(last->removed);
                    last->removed = merged;
                    last->pos = pos;
                }
                return self->m_undoCount - 1;
            }
            /* 向前连续删除（Delete）：新命令在旧命令右侧。 */
            if (last->pos + lastLen == pos) {
                char* merged = (char*)XMalloc_System(
                    (size_t)remLen + (size_t)lastLen + 1);
                if (merged) {
                    XMemcpy(merged, last->removed, (size_t)lastLen);
                    XMemcpy(merged + lastLen, removed, (size_t)remLen);
                    merged[lastLen + remLen] = '\0';
                    XFree_System(last->removed);
                    last->removed = merged;
                }
                return self->m_undoCount - 1;
            }
        }
    }
    cmd.pos = pos;
    cmd.removed = removed ? xtc_strdupN(removed, -1) : NULL;
    cmd.inserted = inserted ? xtc_strdupN(inserted, -1) : NULL;
    cmd.group = group;
    if ((removed && !cmd.removed) || (inserted && !cmd.inserted)) {
        xtc_commandClear(&cmd);
        return -1;
    }
    xtc_undoEvictOldest(self, 1);
    if (!xtc_commandPush(&self->m_undoStack, &self->m_undoCount,
                         &self->m_undoCap, &cmd)) {
        xtc_commandClear(&cmd);
        return -1;
    }
    /* 压栈即刷新撤销/重做可用态：纯 API 编辑（无编辑块包裹，group=0）
       不经过 groupEnd，缺失本通知会让 canUndo 哨兵永不翻转。 */
    xtc_notifyUndoRedo(self);
    return self->m_undoCount - 1;
}

/** @brief 起始一层编辑块；返回组号（嵌套时沿用最外层组号）。 */
static int xtc_groupBegin(XTextControl* self)
{
    if (!self) return 0;
    if (self->m_editBlockDepth == 0)
        self->m_groupCounter = self->m_groupCounter < 0x7FFFFFF0
                                   ? self->m_groupCounter + 1 : 1;
    ++self->m_editBlockDepth;
    return self->m_groupCounter;
}

/** @brief 结束一层编辑块（最外层收尾时刷新撤销/重做可用通知）。 */
static void xtc_groupEnd(XTextControl* self)
{
    if (!self || self->m_editBlockDepth <= 0) return;
    --self->m_editBlockDepth;
    xtc_notifyUndoRedo(self);
}

/* ==================== 文档裸变更（无撤销/无信号） ==================== */

/**
 * @brief      在绝对位置 pos 插入 UTF-8 文本（可含 '\n'，按需拆行/建行）。
 * @details    布局失效策略：编辑前缓存有效且插入串不含 '\n'（单逻辑行
 *             编辑，绝大多数键入场景）时，增量重算该逻辑行的可视行段；
 *             含 '\n'（跨行/建行）或缓存本已失效时仅整体失效，惰性全量
 *             重建（正确性优先）。中途分配失败经早退跳过增量收尾，同样
 *             落入全量重建。
 */
static void xtc_rawInsert(XTextControl* self, int pos, const char* utf8)
{
    int line;
    int col;
    bool layoutWasValid;
    bool multiline = false;
    const char* src;
    XTextControlLine* target;
    if (!self || !utf8 || !utf8[0]) return;
    layoutWasValid = self->m_layoutValid; /* 增量前提：编辑前缓存有效。 */
    xtc_invalidateLayout(self); /* 文档变更 → 可视行缓存失效。 */
#if XTEXTDOCUMENT_ON
    /* [SP-02] 覆盖段随文本平移/切分：撤销/重做也经本函数重放，故在这里
       维护（本函数是全部内容变更的唯一低层入口）。插入长度按 UTF-8
       字节数；pos 按既有文档长度钳位（同 xtc_posToLineCol 的钳位口径）。 */
    {
        int shiftPos = pos;
        int total = xtc_documentLength(self);
        if (shiftPos < 0) shiftPos = 0;
        if (shiftPos > total) shiftPos = total;
        xtc_formatSpansShiftInsert(self, shiftPos, (int)XStrlen(utf8));
    }
#endif
    if (self->m_lineCount <= 0) {
        /* 空文档兜底：保证至少一行。 */
        if (self->m_lineCap <= 0) {
            self->m_lineCap = XTC_CAP_GROW;
            self->m_lines = (XTextControlLine*)XMalloc_System(
                (size_t)self->m_lineCap * sizeof(XTextControlLine));
            if (!self->m_lines) {
                self->m_lineCap = 0;
                return;
            }
        }
        XMemset(&self->m_lines[0], 0, sizeof(XTextControlLine));
        self->m_lineCount = 1;
    }
    xtc_posToLineCol(self, pos, &line, &col);
    src = utf8;
    target = &self->m_lines[line];
    if (col > target->len) col = target->len;
    for (;;) {
        const char* nl = XStrchr(src, 0x0A);
        int segLen = nl ? (int)(nl - src) : (int)XStrlen(src);
        if (segLen > 0) {
            int need = target->len + segLen + 1;
            if (need > target->cap) {
                int newCap = target->cap > 0 ? target->cap : 16;
                char* grown;
                while (newCap < need) newCap *= 2;
                grown = (char*)XRealloc_System(target->data, (size_t)newCap);
                if (!grown) return;
                target->data = grown;
                target->cap = newCap;
                if (target->len == 0) target->data[0] = '\0';
            }
            XMemmove(target->data + col + segLen, target->data + col,
                     (size_t)(target->len - col) + 1);
            XMemcpy(target->data + col, src, (size_t)segLen);
            target->len += segLen;
            col += segLen;
        }
        if (!nl) break;
        /* '\n'：当前行 [col, len) 下移到新行，并在 col 处断开。 */
        multiline = true; /* 跨行编辑 → 增量不适用，回退全量。 */
        {
            int tailLen = target->len - col;
            char* tail = NULL;
            if (tailLen > 0) {
                tail = xtc_strdupN(target->data + col, tailLen);
                if (!tail) return;
                target->len = col;
                target->data[col] = '\0';
            }
            if (self->m_lineCount >= self->m_lineCap) {
                int newCap = self->m_lineCap + XTC_CAP_GROW;
                XTextControlLine* grown = (XTextControlLine*)XRealloc_System(
                    self->m_lines,
                    (size_t)newCap * sizeof(XTextControlLine));
                if (!grown) {
                    if (tail) XFree_System(tail);
                    return;
                }
                self->m_lines = grown;
                self->m_lineCap = newCap;
            }
            XMemmove(&self->m_lines[line + 2], &self->m_lines[line + 1],
                     (size_t)(self->m_lineCount - line - 1) *
                         sizeof(XTextControlLine));
            XMemset(&self->m_lines[line + 1], 0, sizeof(XTextControlLine));
            if (tail) {
                self->m_lines[line + 1].data = tail;
                self->m_lines[line + 1].len = tailLen;
                self->m_lines[line + 1].cap = tailLen + 1;
            }
            ++self->m_lineCount;
            ++line;
            col = 0;
            target = &self->m_lines[line];
        }
        src = nl + 1;
    }
    /* 单逻辑行插入：只重算该逻辑行的可视行段（失败保持失效 → 全量）。 */
    if (layoutWasValid && !multiline)
        xtc_incrementalLayoutLine(self, line);
}

/**
 * @brief      删除绝对区间 [pos, pos+len)（跨 '\n' 时合并/删除行）。
 * @details    布局失效策略与 xtc_rawInsert 对偶：编辑前缓存有效且删除
 *             未跨行（未触及行间 '\n'，逻辑行数不变）时，增量重算该
 *             逻辑行的可视行段；跨行合并或缓存本已失效时仅整体失效，
 *             惰性全量重建。区间钳位后实际未删除任何字节（pos 越界等）
 *             且缓存此前有效时，文档未变，缓存仍与文档一致，恢复有效
 *             标记避免无谓重建。
 */
static void xtc_rawRemove(XTextControl* self, int pos, int len)
{
    int total;
    int removedBytes = 0;   /* 实际删除的行内容字节（含被删的行间 '\n'）。 */
    int firstLine = -1;     /* 删除起点所在逻辑行（未跨行时即受影响行）。 */
    bool layoutWasValid;
    bool crossedLine = false;
    if (!self || len <= 0) return;
    layoutWasValid = self->m_layoutValid; /* 增量前提：编辑前缓存有效。 */
    xtc_invalidateLayout(self); /* 文档变更 → 可视行缓存失效。 */
    total = xtc_documentLength(self);
    if (pos < 0) {
        len += pos;
        pos = 0;
    }
    if (pos >= total) len = 0; /* 越界：无实际删除，走收尾恢复有效标记。 */
    if (pos + len > total) len = total - pos;
#if XTEXTDOCUMENT_ON
    /* [SP-02] 覆盖段随删除裁剪/左移：撤销/重做（rawInsert/rawRemove 重放）
       经同一处收口 ⇒ 撤销键入后该段格式随之回退。 */
    xtc_formatSpansTrimRemove(self, pos, len);
#endif
    while (len > 0) {
        int line;
        int col;
        XTextControlLine* target;
        xtc_posToLineCol(self, pos, &line, &col);
        if (firstLine < 0) firstLine = line;
        target = &self->m_lines[line];
        if (col < target->len) {
            int avail = target->len - col;
            int take = len < avail ? len : avail;
            XMemmove(target->data + col, target->data + col + take,
                     (size_t)(target->len - col - take) + 1);
            target->len -= take;
            removedBytes += take;
            len -= take;
            continue;
        }
        /* 列在行尾：删除行间 '\n'，与下一行合并。 */
        if (line + 1 >= self->m_lineCount) break;
        crossedLine = true; /* 跨行删除 → 增量不适用，回退全量。 */
        ++removedBytes;
        {
            XTextControlLine* next = &self->m_lines[line + 1];
            int need = target->len + next->len + 1;
            if (need > target->cap) {
                int newCap = target->cap > 0 ? target->cap : 16;
                char* grown;
                while (newCap < need) newCap *= 2;
                grown = (char*)XRealloc_System(target->data, (size_t)newCap);
                if (!grown) return;
                target->data = grown;
                target->cap = newCap;
            }
            if (next->len > 0 && next->data) {
                XMemcpy(target->data + target->len, next->data,
                        (size_t)next->len);
                target->len += next->len;
            }
            if (target->data) target->data[target->len] = '\0';
            if (next->data) {
                XFree_System(next->data);
                next->data = NULL;
            }
            next->len = 0;
            next->cap = 0;
            XMemmove(&self->m_lines[line + 1], &self->m_lines[line + 2],
                     (size_t)(self->m_lineCount - line - 2) *
                         sizeof(XTextControlLine));
            XMemset(&self->m_lines[self->m_lineCount - 1], 0,
                    sizeof(XTextControlLine));
            --self->m_lineCount;
            --len;
        }
    }
    /* 收尾：未跨行的实际删除增量重算受影响行；未删除且缓存此前有效则
       文档未变，恢复有效标记；其余保持失效（惰性全量重建）。 */
    if (layoutWasValid && !crossedLine) {
        if (removedBytes > 0 && firstLine >= 0)
            xtc_incrementalLayoutLine(self, firstLine);
        else if (removedBytes == 0)
            self->m_layoutValid = true;
    }
}

/** @brief 取文档绝对区间 [pos, pos+len) 的堆拷贝。 */
static char* xtc_getRange(const XTextControl* self, int pos, int len)
{
    int line;
    int col;
    char* out;
    int filled = 0;
    if (!self) return xtc_strdupN("", 0);
    if (len <= 0) return xtc_strdupN("", 0);
    if (pos < 0) {
        len += pos;
        pos = 0;
    }
    if (pos + len > xtc_documentLength(self))
        len = xtc_documentLength(self) - pos;
    if (len <= 0) return xtc_strdupN("", 0);
    out = xtc_strdupN("", 0);
    if (!out) return NULL;
    xtc_posToLineCol(self, pos, &line, &col);
    while (len > 0 && line < self->m_lineCount) {
        const char* text = xtc_lineText(self, line);
        int lineLen = xtc_lineLen(self, line);
        int take = lineLen - col;
        if (take > len) take = len;
        if (take > 0) {
            char* grown = (char*)XRealloc_System(out,
                                                 (size_t)filled + (size_t)take + 1);
            if (!grown) {
                XFree_System(out);
                return NULL;
            }
            out = grown;
            XMemcpy(out + filled, text + col, (size_t)take);
            filled += take;
            out[filled] = '\0';
            len -= take;
        }
        if (len > 0 && line + 1 < self->m_lineCount) {
            char* grown = (char*)XRealloc_System(out, (size_t)filled + 2);
            if (!grown) {
                XFree_System(out);
                return NULL;
            }
            out = grown;
            out[filled++] = '\n';
            out[filled] = '\0';
            --len;
        }
        ++line;
        col = 0;
    }
    return out;
}

/** @brief 平铺行 → 内部文档镜像（对标文档内容同步）。 */
static void xtc_syncDocumentMirror(XTextControl* self)
{
#if XTEXTDOCUMENT_ON
    char* text;
    if (!self) return;
    if (!self->m_textDoc) return;
    text = XTextControl_toPlainText(self);
    if (!text) return;
    XTextDocument_setPlainText(self->m_textDoc, text);
    XFree_System(text);
#else
    if (!self) return;
#endif
    /* 文档变更后字节位置整体位移：光标软行首边沿失效。 */
    self->m_cursorAtRowStart = false;
}

/**
 * @brief      内容变化收尾：镜像文档、发 textChanged/blockCountChanged/
 *             documentSizeChanged/modificationChanged/updateRequest、
 *             刷新字符格式与选区通知（对标 contentsChanged 汇聚路径）。
 */
static void xtc_afterContentsChanged(XTextControl* self, int oldLineCount,
                                     int oldHeight)
{
    XSize size;
    int newHeight;
    if (!self) return;
    xtc_syncDocumentMirror(self);
    xtc_emitVoid(self, XTextControl_textChanged_signal);
    if (self->m_lineCount != oldLineCount)
        xtc_emitInt(self, XTextControl_blockCountChanged_signal,
                    self->m_lineCount);
    /* 对标 Qt documentSize：高度按可视行数（软换行计入）。 */
    newHeight = xtc_contentHeight(self);
    size = XTextControl_size(self);
    if (newHeight != oldHeight)
        xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    xtc_setModifiedNotify(self, true);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_updateCurrentCharFormat(self);
    xtc_notifySelection(self, false);
}

/* ==== 编辑态格式覆盖段（族/号/字重/斜体/下划线/前景/背景色/删除线/
 *      上划线；SP-02/SP-02B/B6） ==
 *
 * 背景（对标 Qt）：QTextCursor::insertText 全量取 cursor.charFormat()
 * （qtextcursor.cpp:1385-1390）⇒ 键入字符携带**插入格式**；无选区
 * mergeCharFormat 只写 cursor 的插入格式（qtextcursor.cpp:1916-1929），
 * 既有字符不动。本控制器平铺行模型只有纯 UTF-8 字节、无逐字符格式 ⇒
 * 用「按文档绝对字节区间的覆盖表」承载该可见子集：
 *   - 键入记录点 = xtc_editInsert（当前插入格式取 m_charFormatSpec）；
 *   - setHtml/setDocument/setMarkdown 从镜像文档 fragment 派生既有段
 *     （xtc_formatSpansFromDocument）；
 *   - 平移/裁剪在 xtc_rawInsert/xtc_rawRemove；撤销命令保存被删/被插
 *     区间的段快照（xtc_formatSpansSnapshotRange），撤销/重做重放插入时
 *     恢复段（Qt 撤销项携带片段格式）；
 *   - 绘制/度量/命中按段切分字体（xtc_formatWidthRange /
 *     xtc_formatGlyphAdvance）；**行高/折行/布局重建同样按段**（SP-02B）：
 *     xtc_layoutLine 逐码点用覆盖段字体度量，xtc_rowFontMetrics 取该行
 *     各段字体的最大 ascent/descent 增高行盒，几何/滚动/文档尺寸同源。
 *   - [B6 2026-12-07] 前景/背景色（has 位 + ARGB）与删除线/上划线
 *     （三态）进入段结构；绘制端 xtc_drawRun 按段改字色并补画两条装饰
 *     线，行首 1b 段按段铺字符背景；平移/切分/快照/合并均已逐字段携带。
 * 覆盖段按 start 升序、互不重叠；相邻同格式段合并；数组有界
 * （XTC_FORMAT_SPAN_MAX，超出不再记录）。
 */
#if XTEXTDOCUMENT_ON
#define XTC_FORMAT_SPAN_MAX 512

/* [B5 2026-12-08] 段派生 fail-closed 触发计数（进程级累计，诊断观测用；
 * 正常输入恒 0——片段字节累计与 toPlainText 归一长度完全同源，只有
 * 未来口径漂移/分配异常才会递增。公开查询口
 * XTextControl_formatSpanDeriveFailedCount 供回归观测（负断言），
 * 对齐 Qt 无此口径（Qt 的 fragment 模型不存在本层覆盖段派生这一步）。 */
static int s_formatSpanDeriveFailCount = 0;

/** @brief 清空覆盖段（释放族名堆串；保留数组容量）。 */
static void xtc_formatSpansClear(XTextControl* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        if (self->m_formatSpans[i].family)
            XFree_System(self->m_formatSpans[i].family);
        self->m_formatSpans[i].family = NULL;
        self->m_formatSpans[i].len = 0;
    }
    self->m_formatSpanCount = 0;
}

/**
 * @brief      取 position 所在覆盖段（文档绝对字节位置；无覆盖返回 NULL）。
 * @details    段数组按 start 升序；一旦 position < 段起点即可早退。
 */
static const XTextControlFormatSpan* xtc_formatSpanAt(
    const XTextControl* self, int position)
{
    int i;
    if (!self || self->m_formatSpanCount <= 0 || position < 0) return NULL;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        const XTextControlFormatSpan* s = &self->m_formatSpans[i];
        if (position < s->start) return NULL;
        if (position < s->start + s->len) return s;
    }
    return NULL;
}

/** @brief 段格式相等（族名按内容；空串与 NULL 同义；字号/字重/斜体/
 *         下划线逐值相等；SP-02B 起属性面扩到后三项）。
 *         [B6 2026-12-07] 属性面再扩前景/背景色（has 位 + ARGB）与
 *         删除线/上划线三态——**合并判据必须逐字段含新属性**，否则相邻
 *         不同颜色的段会被 normalize 并成一段（前一段的颜色被后一段吞掉）。
 */
static bool xtc_formatSpanSame(const XTextControlFormatSpan* a,
                               const XTextControlFormatSpan* b)
{
    const char* fa;
    const char* fb;
    if (!a || !b) return false;
    fa = a->family ? a->family : "";
    fb = b->family ? b->family : "";
    if (a->foregroundSet != b->foregroundSet ||
        a->backgroundSet != b->backgroundSet)
        return false;
    /* has 位相等时颜色才参与比较（未设段的颜色字段无意义）。 */
    if (a->foregroundSet && a->foreground != b->foreground) return false;
    if (a->backgroundSet && a->background != b->background) return false;
    return a->pointSize == b->pointSize && a->weight == b->weight &&
           a->italic == b->italic && a->underline == b->underline &&
           a->strikeOut == b->strikeOut && a->overline == b->overline &&
           XStrcmp(fa, fb) == 0;
}

/**
 * @brief      覆盖段数组归一：去零长、相邻同格式合并（有序数组原地压缩）。
 * @details    合并口径对齐 Qt：同一 QTextCharFormat 的相邻片段在文档里可
 *             合并且渲染无差；此处仅在「段相接 + 族/号逐值相等」时合并。
 */
static void xtc_formatSpanNormalize(XTextControl* self)
{
    int i;
    int w = 0;
    if (!self) return;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        XTextControlFormatSpan cur = self->m_formatSpans[i];
        if (cur.len <= 0) {
            if (cur.family) XFree_System(cur.family);
            continue;
        }
        if (w > 0 &&
            xtc_formatSpanSame(&self->m_formatSpans[w - 1], &cur) &&
            self->m_formatSpans[w - 1].start +
                    self->m_formatSpans[w - 1].len ==
                cur.start) {
            self->m_formatSpans[w - 1].len += cur.len;
            if (cur.family) XFree_System(cur.family);
            continue;
        }
        self->m_formatSpans[w++] = cur;
    }
    self->m_formatSpanCount = w;
}

/**
 * @brief      插入前平移/切分覆盖段（pos 处将插入 n 字节）。
 * @details    pos 之后（含恰在段起点）的段整体后移 n；pos 落在段内时切成
 *             [start,pos) 与 [pos+n,end-pos) 两段（同一格式），使新插入
 *             区不继承旧段格式——新区的格式由 xtc_formatSpansAddInsert
 *             按当前插入格式另记（Qt：insertText 取 cursor.charFormat）。
 *             数组满时丢弃右半（有界，不崩）。
 */
static void xtc_formatSpansShiftInsert(XTextControl* self, int pos, int n)
{
    int i;
    if (!self || n <= 0 || self->m_formatSpanCount <= 0) return;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        XTextControlFormatSpan* s = &self->m_formatSpans[i];
        int end = s->start + s->len;
        if (end <= pos) continue;
        if (s->start >= pos) {
            s->start += n;
            continue;
        }
        /* pos 落在段内：切两段。 */
        if (self->m_formatSpanCount >= XTC_FORMAT_SPAN_MAX) {
            s->len = pos - s->start; /* 上限：右半丢弃（有界）。 */
            continue;
        }
        {
            XTextControlFormatSpan right;
            right.start = pos + n;
            right.len = end - pos;
            right.pointSize = s->pointSize;
            right.weight = s->weight;
            right.italic = s->italic;
            right.underline = s->underline;
            /* [B6 2026-12-07] 切分右半必须逐字段复制新属性（颜色 has 位 +
               ARGB / 删除线 / 上划线）——只拷旧字段会让右半丢掉颜色与
               两线，段内插入把后半段格式吞掉。 */
            right.foregroundSet = s->foregroundSet;
            right.foreground = s->foreground;
            right.backgroundSet = s->backgroundSet;
            right.background = s->background;
            right.strikeOut = s->strikeOut;
            right.overline = s->overline;
            right.family = s->family ? xtc_strdupN(s->family, -1) : NULL;
            if (s->family && !right.family) {
                s->len = pos - s->start;
                continue;
            }
            s->len = pos - s->start;
            if (self->m_formatSpanCount >= self->m_formatSpanCap) {
                int newCap = self->m_formatSpanCap > 0
                                 ? self->m_formatSpanCap * 2
                                 : 8;
                XTextControlFormatSpan* grown =
                    (XTextControlFormatSpan*)XRealloc_System(
                        self->m_formatSpans,
                        (size_t)newCap * sizeof(XTextControlFormatSpan));
                if (!grown) {
                    if (right.family) XFree_System(right.family);
                    continue;
                }
                self->m_formatSpans = grown;
                self->m_formatSpanCap = newCap;
            }
            XMemmove(&self->m_formatSpans[i + 2],
                     &self->m_formatSpans[i + 1],
                     (size_t)(self->m_formatSpanCount - i - 1) *
                         sizeof(XTextControlFormatSpan));
            self->m_formatSpans[i + 1] = right;
            ++self->m_formatSpanCount;
            ++i; /* 跳过新段（其右侧已随原段检查）。 */
        }
    }
}

/**
 * @brief      删除区间 [pos,pos+len) 的覆盖段裁剪/平移。
 * @details    完全落在删除区内的段丢弃；删除区右侧的段左移 len；与删除区
 *             相交的段保留左右幸存部分（同格式 ⇒ 合并为一段，区间
 *             [start, end-len)）。被删区旧格式由撤销命令的段快照恢复
 *             （xtc_commandCaptureRemovedSpans/xtc_formatSpansRestore，
 *             SP-02B；本函数只做裁剪）。
 */
static void xtc_formatSpansTrimRemove(XTextControl* self, int pos, int len)
{
    int i;
    int w = 0;
    int end;
    if (!self || len <= 0 || self->m_formatSpanCount <= 0) return;
    end = pos + len;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        XTextControlFormatSpan cur = self->m_formatSpans[i];
        int sEnd = cur.start + cur.len;
        if (sEnd <= pos) {
            self->m_formatSpans[w++] = cur;
            continue;
        }
        if (cur.start >= end) {
            cur.start -= len;
            self->m_formatSpans[w++] = cur;
            continue;
        }
        {
            int newStart = cur.start < pos ? cur.start : pos;
            int newEnd = sEnd > end ? sEnd - len : pos;
            if (newEnd > newStart) {
                cur.start = newStart;
                cur.len = newEnd - newStart;
                self->m_formatSpans[w++] = cur;
            } else if (cur.family) {
                XFree_System(cur.family);
            }
        }
    }
    self->m_formatSpanCount = w;
}

/**
 * @brief      原始插入一段覆盖段（有序插入；不归一）。
 * @details    段的所有权（family 堆串）随值转入数组；容量不足倍增；达到
 *             段表上限/分配失败时释放 family 并返回 false（有界，不崩）。
 *             调用方批量插入后统一 xtc_formatSpanNormalize。
 */
static bool xtc_formatSpansPushRaw(XTextControl* self,
                                   XTextControlFormatSpan span)
{
    int i;
    if (!self || span.len <= 0) {
        if (span.family) XFree_System(span.family);
        return false;
    }
    if (self->m_formatSpanCount >= XTC_FORMAT_SPAN_MAX) {
        if (span.family) XFree_System(span.family);
        return false;
    }
    if (self->m_formatSpanCount >= self->m_formatSpanCap) {
        int newCap = self->m_formatSpanCap > 0 ? self->m_formatSpanCap * 2 : 8;
        XTextControlFormatSpan* grown = (XTextControlFormatSpan*)XRealloc_System(
            self->m_formatSpans,
            (size_t)newCap * sizeof(XTextControlFormatSpan));
        if (!grown) {
            if (span.family) XFree_System(span.family);
            return false;
        }
        self->m_formatSpans = grown;
        self->m_formatSpanCap = newCap;
    }
    i = self->m_formatSpanCount;
    while (i > 0 && self->m_formatSpans[i - 1].start > span.start) {
        self->m_formatSpans[i] = self->m_formatSpans[i - 1];
        --i;
    }
    self->m_formatSpans[i] = span;
    ++self->m_formatSpanCount;
    return true;
}

/**
 * @brief      记录一段新插入文本的当前插入格式（族/号/字重/斜体/下划线/
 *             前景/背景色/删除线/上划线）。
 * @details    当前插入格式取 m_charFormatSpec（Qt cursor.charFormat() 的
 *             本库承载）；所有属性都未设时**不记**（缺省格式 = 无覆盖，
 *             避免为普通键入堆段）。字重/斜体/下划线/删除线/上划线按属性
 *             「已设」记录：四线类三态（0=未设/1=显式关/2=显式开）——
 *             Qt mergeCharFormat 只并已设键（qtextformat.cpp:942-965）；
 *             前景/背景色同按 hasProperty 记录（Qt ForegroundBrush/
 *             BackgroundBrush 属性，qtextformat.cpp:811-841）。
 *             段按 start 有序插入后归一。
 * @return     true = 新段已记录**且与基字体/正文色有可见差异**（调用方
 *             需失效布局：行盒/行宽可能变）；仅记录但视觉同基字体/正文色
 *             时返回 false（键入走 rawInsert 的增量布局即可，不整篇重排）。
 */
static bool xtc_formatSpansAddInsert(XTextControl* self, int pos, int len)
{
    const char* family;
    const char* baseFamily;
    double ps;
    bool hasWeight;
    bool hasItalic;
    bool hasUnderline;
    bool hasStrikeOut;
    bool hasOverline;
    bool hasForeground;
    bool hasBackground;
    bool visual = false;
    int baseWeight;
    int basePixel;
    int basePoint;
    bool baseItalic;
    bool baseUnderline;
    bool baseStrikeOut;
    bool baseOverline;
    XTextControlFormatSpan span;
    if (!self || len <= 0) return false;
    if (pos < 0) pos = 0;
    family = XTextCharFormat_fontFamily(&self->m_charFormatSpec);
    ps = XTextCharFormat_fontPointSize(&self->m_charFormatSpec);
    hasWeight = XTextFormat_hasProperty(&self->m_charFormatSpec,
                                        XTextFormatProperty_FontWeight);
    hasItalic = XTextFormat_hasProperty(&self->m_charFormatSpec,
                                        XTextFormatProperty_FontItalic);
    hasUnderline =
        XTextFormat_hasProperty(&self->m_charFormatSpec,
                                XTextFormatProperty_TextUnderlineStyle) ||
        XTextFormat_hasProperty(&self->m_charFormatSpec,
                                XTextFormatProperty_FontUnderline);
    /* [B6 2026-12-07] 删除线/上划线按 Qt 属性键 FontStrikeOut(0x2007)/
       FontOverline(0x2006) 的「已设」记录（qtextformat.cpp:1655-1695 的
       setFontStrikeOut/setFontOverline 即 setProperty(bool)）。 */
    hasStrikeOut = XTextFormat_hasProperty(&self->m_charFormatSpec,
                                           XTextFormatProperty_FontStrikeOut);
    hasOverline = XTextFormat_hasProperty(&self->m_charFormatSpec,
                                          XTextFormatProperty_FontOverline);
    /* [B6] 前景/背景色按 ForegroundBrush/BackgroundBrush 属性「已设」
       记录；颜色本身可为 0（透明黑）——has 位是唯一「设没设」判据。 */
    hasForeground = XTextFormat_hasProperty(
        &self->m_charFormatSpec, XTextFormatProperty_ForegroundBrush);
    hasBackground = XTextFormat_hasProperty(
        &self->m_charFormatSpec, XTextFormatProperty_BackgroundBrush);
    /* 缺省值（Normal/关）且基字体同为缺省 ⇒ 不记段（避免 setPlainText 后
       的「显式 Normal/关」把每个普通键入都堆成段）；非缺省值即使与基
       字体相同也记（壳 setFontWeight/setItalic 会同步改编辑器基字体，
       只有记段才能让键入字符在基字体回退后仍保持格式——Qt 片段格式的
       独立承载）。显式关（false/400）只在基字体为开/粗时记（用于覆盖）。 */
    baseWeight = XFont_weight(&self->m_font);
    baseItalic = XFont_italic(&self->m_font);
    baseUnderline = XFont_underline(&self->m_font);
    baseStrikeOut = XFont_strikeOut(&self->m_font);
    baseOverline = XFont_overline(&self->m_font);
    baseFamily = XFont_family(&self->m_font);
    basePixel = XFont_pixelSize(&self->m_font);
    basePoint = XFont_pointSize(&self->m_font);
    XMemset(&span, 0, sizeof(span));
    span.start = pos;
    span.len = len;
    span.pointSize = ps;
    if (hasWeight) {
        int w = XTextCharFormat_fontWeight(&self->m_charFormatSpec);
        if (w != (int)XFont_Normal || baseWeight != (int)XFont_Normal)
            span.weight = w;
        if (span.weight > 0 && span.weight != baseWeight) visual = true;
    }
    if (hasItalic) {
        bool v = XTextCharFormat_fontItalic(&self->m_charFormatSpec);
        if (v || baseItalic) span.italic = v ? 2 : 1;
        if (span.italic && (span.italic == 2) != baseItalic) visual = true;
    }
    if (hasUnderline) {
        bool v = XTextCharFormat_fontUnderline(&self->m_charFormatSpec);
        if (v || baseUnderline) span.underline = v ? 2 : 1;
        if (span.underline && (span.underline == 2) != baseUnderline)
            visual = true;
    }
    /* [B6] 删除线/上划线：三态口径与斜体/下划线相同（基字体为开时的
       显式关也要记，用于覆盖）。 */
    if (hasStrikeOut) {
        bool v = XTextCharFormat_fontStrikeOut(&self->m_charFormatSpec);
        if (v || baseStrikeOut) span.strikeOut = v ? 2 : 1;
        if (span.strikeOut && (span.strikeOut == 2) != baseStrikeOut)
            visual = true;
    }
    if (hasOverline) {
        bool v = XTextCharFormat_fontOverline(&self->m_charFormatSpec);
        if (v || baseOverline) span.overline = v ? 2 : 1;
        if (span.overline && (span.overline == 2) != baseOverline)
            visual = true;
    }
    /* [B6] 前景/背景色：设了就记（颜色与正文色相同时不标 visual——
       墨迹像素与改前一致时不必整篇重排，段仍记录以承载「已设」语义）。 */
    if (hasForeground) {
        span.foregroundSet = 1;
        span.foreground = XTextCharFormat_foreground(&self->m_charFormatSpec);
        /* 正文绘制色：文本色覆盖（m_textColorOverride）优先，回落调色板
           Text（与 xtc_drawRun 的 color 入参同源）。裁剪调色板档
           （XPALETTE_ON=0）时调色板无角色枚举 ⇒ 直接取黑色回退值
           （与 xtc_paletteColor 的裁剪回退同值）。 */
        {
            uint32_t baseFg = self->m_textColorOverride;
#if XPALETTE_ON
            if (!baseFg)
                baseFg = xtc_paletteColor(self, XPaletteColorRole_Text);
#endif
            if (!baseFg) baseFg = 0xFF000000u;
            if (span.foreground != baseFg) visual = true;
        }
    }
    if (hasBackground) {
        span.backgroundSet = 1;
        span.background = XTextCharFormat_background(&self->m_charFormatSpec);
        /* 背景色只要「已设」就是新像素（改前该区无段级底色）；透明。
           色（alpha=0）同样参与判定——有段即走段级铺底。 */
        visual = true;
    }
    if ((!family || !family[0]) && span.pointSize <= 0.0 &&
        span.weight == 0 && span.italic == 0 && span.underline == 0 &&
        span.strikeOut == 0 && span.overline == 0 && !span.foregroundSet &&
        !span.backgroundSet)
        return false; /* 缺省格式/与基字体无差异：不覆盖。 */
    if (family && family[0]) {
        span.family = xtc_strdupN(family, -1);
        if (!span.family) return false;
        if (!baseFamily || XStrcmp(baseFamily, family) != 0) visual = true;
    }
    if (span.pointSize > 0.0) {
        int psInt = (int)(span.pointSize + 0.5);
        bool sameSize;
        if (psInt < 1) psInt = 1;
        sameSize = basePixel > 0
                       ? (basePixel == XPainter_fontPixelSize(psInt))
                       : (basePoint == psInt);
        if (!sameSize) visual = true;
    }
    if (!xtc_formatSpansPushRaw(self, span)) return false;
    xtc_formatSpanNormalize(self);
    return visual;
}

/**
 * @brief      截取 [pos,pos+len) 区间内的覆盖段快照（相对区间起点）。
 * @details    与区间相交的段只保留交集 [max(start,pos), min(end,pos+len))
 *             并平移到相对坐标；族名堆拷贝（调用方 xtc_commandSpansFree
 *             释放）。用于撤销命令保存被删/被插区间的格式段——Qt 撤销项
 *             携带片段格式（qtextdocument_p.cpp 的 undo 命令按 format 重放
 *             insert），本子集以段快照等价承载。
 * @return     快照数组（拥有；无段或失败 NULL）；*outCount 为段数。
 */
static XTextControlFormatSpan* xtc_formatSpansSnapshotRange(
    const XTextControl* self, int pos, int len, int* outCount)
{
    XTextControlFormatSpan* arr;
    int i;
    int n = 0;
    int end;
    if (outCount) *outCount = 0;
    if (!self || len <= 0 || self->m_formatSpanCount <= 0) return NULL;
    end = pos + len;
    arr = (XTextControlFormatSpan*)XMalloc_System(
        (size_t)self->m_formatSpanCount * sizeof(XTextControlFormatSpan));
    if (!arr) return NULL;
    for (i = 0; i < self->m_formatSpanCount; ++i) {
        const XTextControlFormatSpan* s = &self->m_formatSpans[i];
        int sEnd = s->start + s->len;
        int from = s->start > pos ? s->start : pos;
        int to = sEnd < end ? sEnd : end;
        if (to <= from) continue;
        XMemset(&arr[n], 0, sizeof(arr[n]));
        arr[n].start = from - pos;
        arr[n].len = to - from;
        arr[n].pointSize = s->pointSize;
        arr[n].weight = s->weight;
        arr[n].italic = s->italic;
        arr[n].underline = s->underline;
        /* [B6 2026-12-07] 快照逐字段含新属性：撤销/重做按快照重建段，
           漏拷会让「撤销后段回退」丢颜色与删除线/上划线。 */
        arr[n].foregroundSet = s->foregroundSet;
        arr[n].foreground = s->foreground;
        arr[n].backgroundSet = s->backgroundSet;
        arr[n].background = s->background;
        arr[n].strikeOut = s->strikeOut;
        arr[n].overline = s->overline;
        if (s->family) {
            arr[n].family = xtc_strdupN(s->family, -1);
            if (!arr[n].family) continue;
        }
        ++n;
    }
    if (n == 0) {
        XFree_System(arr);
        return NULL;
    }
    if (outCount) *outCount = n;
    return arr;
}

/** @brief 把相对区间快照按 pos 平移回文档并合入段表（重放插入后调用）。 */
static void xtc_formatSpansRestore(XTextControl* self, int pos,
                                   const XTextControlFormatSpan* spans,
                                   int count)
{
    int i;
    if (!self || !spans || count <= 0) return;
    for (i = 0; i < count; ++i) {
        XTextControlFormatSpan span = spans[i];
        span.start = pos + spans[i].start;
        span.family = spans[i].family ? xtc_strdupN(spans[i].family, -1) : NULL;
        if (spans[i].family && !span.family) continue;
        if (!xtc_formatSpansPushRaw(self, span)) break;
    }
    xtc_formatSpanNormalize(self);
}

/** @brief 释放一段快照数组（命令清理/替换用）。 */
static void xtc_commandSpansFree(XTextControlFormatSpan* spans, int count)
{
    int i;
    if (!spans) return;
    for (i = 0; i < count; ++i) {
        if (spans[i].family) XFree_System(spans[i].family);
    }
    XFree_System(spans);
}

/**
 * @brief      把刚记录的插入命令的覆盖段快照存进命令（插入完成后调用）。
 * @details    命令的插入区间 = [pos, pos+strlen(inserted))；快照取该区间
 *             当前段（含键入时新增的段）。重做重放插入时据此重建段（Qt
 *             撤销项携带片段格式，qtextdocument_p.cpp 的 undo 命令重放
 *             insert 时按 format 恢复）。
 */
static void xtc_commandCaptureInsertedSpans(XTextControl* self, int cmdIndex)
{
    XTextControlUndoCommand* cmd;
    int count = 0;
    int len;
    if (!self || cmdIndex < 0 || cmdIndex >= self->m_undoCount) return;
    cmd = &self->m_undoStack[cmdIndex];
    if (!cmd->inserted) return;
    len = (int)XStrlen(cmd->inserted);
    if (len <= 0) return;
    if (cmd->insertedSpans) {
        xtc_commandSpansFree(cmd->insertedSpans, cmd->insertedSpanCount);
        cmd->insertedSpans = NULL;
        cmd->insertedSpanCount = 0;
    }
    cmd->insertedSpans =
        xtc_formatSpansSnapshotRange(self, cmd->pos, len, &count);
    cmd->insertedSpanCount = count;
}

/**
 * @brief      从镜像文档片段生成编辑区覆盖段（setHtml/setDocument/
 *             setMarkdown 的既有文档片段路径）。
 * @details    Qt 的字符格式存在文档片段上（QTextCharFormat 随
 *             QTextFragment 承载，qtextdocument.cpp 的 fragment 模型）；
 *             setHtml/文档既有的粗体/斜体/下划线/字号/族在编辑区同样按
 *             片段渲染。本控制器以镜像文档 m_textDoc 为格式事实源：逐块
 *             逐片段按「UTF-8 字节 + 块间 '\n'」累计绝对位置，把片段的
 *             族/号/粗体/斜体/下划线落到段表（粗体落 QFont 权重
 *             XFont_Bold；斜体/下划线按显式开落三态 2）。图片片段在
 *             toPlainText 中占 U+FFFC（3 字节，qtextdocument.cpp:1204-1219
 *             的口径），位置推进同宽。所有段插入后统一归一、布局失效。
 * @param      self 控制器；无镜像文档时清空段表后返回。
 */
/**
 * @brief      片段 UTF-8 文本在 toPlainText 归一后的字节长。
 * @details    编辑行模型取自 XTextDocument_toPlainText，后者按 Qt 口径
 *             归一（qtextdocument.cpp:1230-1257 / xtd_plainTextNormalize，
 *             XTextDocument.c:1409-1437）：NBSP(U+00A0, 2B)→空格(1B)、
 *             U+2028/U+2029(3B)→'\n'(1B)、U+FDD0/FDD1(3B)→'\n'(1B)。
 *             段位置必须按归一后的字节累计，否则 NBSP/U+2028 会让后续段
 *             整体右移落到错误字符（setHtml 的纯文本门槛比较的是归一后
 *             文本，恰好会放行这类输入）。非法/截断序列按原字节长计。
 */
static int xtc_plainByteLenOf(const char* u8)
{
    const unsigned char* p = (const unsigned char*)u8;
    int remain = u8 ? (int)XStrlen(u8) : 0;
    int n = 0;
    while (remain > 0) {
        if (remain >= 2 && p[0] == 0xC2 && p[1] == 0xA0) {
            n += 1;
            p += 2;
            remain -= 2;
        } else if (remain >= 3 && p[0] == 0xE2 && p[1] == 0x80 &&
                   (p[2] == 0xA8 || p[2] == 0xA9)) {
            n += 1;
            p += 3;
            remain -= 3;
        } else if (remain >= 3 && p[0] == 0xEF && p[1] == 0xB7 &&
                   (p[2] == 0x90 || p[2] == 0x91)) {
            n += 1;
            p += 3;
            remain -= 3;
        } else {
            int seq = XTextUtf8_seqLen((const char*)p, remain);
            if (seq <= 0) seq = 1;
            n += seq;
            p += seq;
            remain -= seq;
        }
    }
    return n;
}

static void xtc_formatSpansFromDocument(XTextControl* self)
{
    int blockCount;
    int bi;
    int pos = 0;
    if (!self) return;
    xtc_formatSpansClear(self);
    if (!self->m_textDoc) return;
    blockCount = XTextDocument_blockCount(self->m_textDoc);
    for (bi = 0; bi < blockCount; ++bi) {
        int fragCount = XTextDocument_fragmentCount(self->m_textDoc, bi);
        int fi;
        for (fi = 0; fi < fragCount; ++fi) {
            const XTDFragment* frag =
                XTextDocument_fragment(self->m_textDoc, bi, fi);
            const XTDCharFormat* fmt;
            const char* u8 = NULL;
            const char* family = NULL;
            int flen;
            int weight = 0;
            int italic = 0;
            int underline = 0;
            int strikeOut = 0;
            int overline = 0;
            int foregroundSet = 0;
            uint32_t foreground = 0u;
            int backgroundSet = 0;
            uint32_t background = 0u;
            double ps;
            if (!frag) continue;
            fmt = &frag->fmt;
            if (frag->image) {
                flen = 3; /* U+FFFC（EF BF BC）：toPlainText 图片占位。 */
            } else if (frag->text) {
                u8 = XString_toUtf8(frag->text);
                /* 按 toPlainText 归一后的字节长累计（NBSP/U+2028 等会缩短，
                   直接数原始 fragment 字节会把后续段整体右移）。 */
                flen = u8 ? xtc_plainByteLenOf(u8) : 0;
            } else {
                flen = 0;
            }
            if (flen <= 0) continue;
            if (fmt->fontFamily) {
                const char* f = XString_toUtf8(fmt->fontFamily);
                if (f && f[0]) family = f;
            }
            ps = (double)fmt->fontPointSize;
            if (fmt->bold) weight = (int)XFont_Bold; /* QFont::Bold=700。 */
            if (fmt->italic) italic = 2;
            if (fmt->underline) underline = 2;
            /* [B6 2026-12-07] HTML 片段的删除线/上划线/前景/背景同样派生
               （<s>/<del> 落 strikeOut、CSS color 落 fgColor、
               background-color 落 bgColor；解析点在 XTextDocument.c:
               2160-2201 的 xtd_applyCssDeclarations/xtd_applyCssTextDecoration）。
               fgColor/bgColor 的 0 = 「未设」口径与 XTDFragment 一致
               （XTextDocument.h:161-162）。 */
            if (fmt->strikeOut) strikeOut = 2;
            if (fmt->overline) overline = 2;
            if (fmt->fgColor) {
                foregroundSet = 1;
                foreground = fmt->fgColor;
            }
            if (fmt->bgColor) {
                backgroundSet = 1;
                background = fmt->bgColor;
            }
            if (family || ps > 0.0 || weight > 0 || italic || underline ||
                strikeOut || overline || foregroundSet || backgroundSet) {
                XTextControlFormatSpan span;
                XMemset(&span, 0, sizeof(span));
                span.start = pos;
                span.len = flen;
                span.pointSize = ps;
                span.weight = weight;
                span.italic = italic;
                span.underline = underline;
                span.strikeOut = strikeOut;
                span.overline = overline;
                span.foregroundSet = foregroundSet;
                span.foreground = foreground;
                span.backgroundSet = backgroundSet;
                span.background = background;
                if (family) {
                    span.family = xtc_strdupN(family, -1);
                    if (!span.family) {
                        pos += flen;
                        continue;
                    }
                }
                if (!xtc_formatSpansPushRaw(self, span)) {
                    pos += flen;
                    continue;
                }
            }
            pos += flen;
        }
        if (bi + 1 < blockCount) pos += 1; /* 块间 '\n'（toPlainText 同口径）。 */
    }
    /* fail-closed：累计位置必须等于编辑行模型纯文本长度（toPlainText 与
       片段字节在归一/图片占位上完全对齐）；不等则清空段，宁可无格式也
       不把段贴到错误字符。
       [B5 2026-12-08] 触发不再静默：进程级计数 +1 并打一条诊断日志
       （XPrintf 同款，XTextDocument.c:5828 的 <style> 上限日志先例）——
       正常输入永不触发，触发即「派生算法与归一口径失配」，无日志时
       表现只是「格式悄悄消失」无从排查。回归经
       XTextControl_formatSpanDeriveFailedCount 锁**负断言**（正常装载
       不递增）：触发路径需两条链归一口径漂移才可达（片段经
       XString_create_utf8 存内码缓冲，派生与 toPlainText 同源），
       届时日志与计数同时可观测。 */
    {
        char* lineText = XTextControl_toPlainText(self);
        if (lineText) {
            int expect = (int)XStrlen(lineText);
            XFree_System(lineText);
            if (pos != expect) {
                XPrintf("[XTextControl] 段派生 fail-closed：片段累计字节 %d"
                        " != 纯文本字节 %d，清空 %d 个覆盖段（宁可无格式"
                        "也不贴错字符）\n", pos, expect,
                        self->m_formatSpanCount);
                ++s_formatSpanDeriveFailCount;
                xtc_formatSpansClear(self);
                xtc_invalidateLayout(self);
                return;
            }
        }
    }
    xtc_formatSpanNormalize(self);
    xtc_invalidateLayout(self);
    /* 段字号可增高行盒：resetDocument 已在派生段之前发过一次基行高尺寸，
       这里补发派生后的真实文档尺寸（竖向滚动范围/内容高度消费端，
       XPlainTextEdit.c:656-676 直接采用信号里的 size）。 */
    {
        XSize size = XTextControl_size(self);
        xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    }
}

/**
 * @brief      把刚记录的删除命令的覆盖段快照存进命令（删除前调用）。
 * @details    必须在 xtc_rawRemove 之前取**本次**删除区 [newPos,newPos+
 *             newLen) 的快照（删除后段已被裁剪）；若 xtc_recordCommand
 *             已把本次删除并入上一条（连续退格/Delete），不能按合并区间
 *             在当前文档重取（上一次删除已使文本左移 ⇒ 会取到幸存后文），
 *             改为按合并方向拼接「旧快照 + 本次快照」。撤销重放插入时
 *             据此恢复被删区旧格式。
 */
static void xtc_commandCaptureRemovedSpans(XTextControl* self, int cmdIndex,
                                           int newPos, int newLen)
{
    XTextControlUndoCommand* cmd;
    XTextControlFormatSpan* fresh = NULL;
    int freshCount = 0;
    int cmdLen;
    int prevLen;
    if (!self || cmdIndex < 0 || cmdIndex >= self->m_undoCount ||
        newLen <= 0)
        return;
    cmd = &self->m_undoStack[cmdIndex];
    if (!cmd->removed) return;
    /* 本次删除区（尚未执行 rawRemove，当前文档仍含被删字节）先取快照。 */
    fresh = xtc_formatSpansSnapshotRange(self, newPos, newLen, &freshCount);
    cmdLen = (int)XStrlen(cmd->removed);
    if (cmdLen <= newLen) {
        /* 新命令（未合并）：直接替换。 */
        if (cmd->removedSpans)
            xtc_commandSpansFree(cmd->removedSpans, cmd->removedSpanCount);
        cmd->removedSpans = fresh;
        cmd->removedSpanCount = freshCount;
        return;
    }
    /* 合并命令（xtc_recordCommand 把连续删除并进上一条）：上一次删除已
       执行、其文本已左移，不能再按合并区间在当前文档重取（会取到幸存
       后文 ⇒ 格式搬错）。按合并方向拼接两段快照：
       - 退格（新删在左）：cmd->pos == newPos，旧快照右移 newLen；
       - Delete（新删在右）：cmd->pos + prevLen == newPos，新快照右移
         prevLen。 */
    prevLen = cmdLen - newLen;
    {
        XTextControlFormatSpan* old = cmd->removedSpans;
        int oldCount = cmd->removedSpanCount;
        int total;
        int shiftOld = -1;
        int shiftNew = -1;
        XTextControlFormatSpan* merged = NULL;
        if (!old) oldCount = 0; /* 防御：计数与指针不一致时不越界。 */
        if (!fresh) freshCount = 0;
        total = oldCount + freshCount;
        if (cmd->pos == newPos) {
            shiftNew = 0;
            shiftOld = newLen;
        } else if (cmd->pos + prevLen == newPos) {
            shiftOld = 0;
            shiftNew = prevLen;
        }
        if (shiftOld >= 0 && total > 0)
            merged = (XTextControlFormatSpan*)XMalloc_System(
                (size_t)total * sizeof(XTextControlFormatSpan));
        if (merged) {
            int w = 0;
            int i;
            for (i = 0; i < oldCount; ++i) {
                merged[w] = old[i];
                merged[w].start = old[i].start + shiftOld;
                ++w;
            }
            for (i = 0; i < freshCount; ++i) {
                merged[w] = fresh[i];
                merged[w].start = fresh[i].start + shiftNew;
                ++w;
            }
            /* 族名指针已随值搬进 merged：只释放数组壳，不释放字符串。 */
            if (old) XFree_System(old);
            if (fresh) XFree_System(fresh);
            cmd->removedSpans = merged;
            cmd->removedSpanCount = w;
            return;
        }
        /* 回退（OOM/方向异常）：按合并区间当前文档重取（旧行为）。 */
        if (old) xtc_commandSpansFree(old, oldCount);
        if (fresh) xtc_commandSpansFree(fresh, freshCount);
        {
            int count = 0;
            cmd->removedSpans = xtc_formatSpansSnapshotRange(
                self, cmd->pos, cmdLen, &count);
            cmd->removedSpanCount = count;
        }
    }
}

/**
 * @brief      以覆盖段族/号覆盖基字体，构造段内绘制/度量字体（调用方
 *             XClassDeinit 释放）。
 * @details    族名走 XFont_setFamily；字号同时置点值与像素值——像素值经
 *             框架唯一 pt→px 换算 XPainter_fontPixelSize（与 painter 的
 *             兜底同源，XPainter.c:12256-12274），保证点阵/轮廓两条渲染
 *             链都按新字号缩放。SP-02B：字重/斜体/下划线按 Qt
 *             QTextCharFormat::fontWeight/fontItalic/fontUnderline 的语义
 *             落 XFont（权重 0=未设不覆盖；斜体/下划线三态 1=显式关、
 *             2=显式开；对齐 qtextformat.cpp:942-965 只并已设键）。
 *             [B6 2026-12-07] 删除线/上划线同三态落 XFont 标志
 *             （XFont_setStrikeOut/XFont_setOverline）；前景/背景色不落
 *             XFont（颜色不是字体属性），由 xtc_drawRun 按段消费。
 */
static void xtc_formatFontFromSpan(const XTextControl* self,
                                   const XTextControlFormatSpan* span,
                                   XFont* out)
{
    XFont_init(out);
    if (!self) return;
    XClassCopy(out, &self->m_font);
    if (span->family && span->family[0])
        XFont_setFamily(out, span->family);
    if (span->pointSize > 0.0) {
        int ps = (int)(span->pointSize + 0.5);
        if (ps < 1) ps = 1;
        XFont_setPointSize(out, ps);
        XFont_setPixelSize(out, XPainter_fontPixelSize(ps));
    }
    if (span->weight > 0) XFont_setWeight(out, span->weight);
    if (span->italic) XFont_setItalic(out, span->italic == 2);
    if (span->underline) XFont_setUnderline(out, span->underline == 2);
    /* [B6] 删除线/上划线三态落字体标志（1=显式关、2=显式开）。 */
    if (span->strikeOut) XFont_setStrikeOut(out, span->strikeOut == 2);
    if (span->overline) XFont_setOverline(out, span->overline == 2);
}

/**
 * @brief      可视行 [from,to) 内覆盖段字体的最大 ascent/descent。
 * @details    SP-02B 行盒增高：逐码点取覆盖段字体（与绘制/度量同一
 *             xtc_formatSpanAt 定位），把段字体的 ascent/descent 并入
 *             输出最大值。Qt 的 QTextLine 行高由行内各 item 字体度量取
 *             最大值（qtextlayout.cpp:1942-1965 的 ascent/descent 链），
 *             本函数是该口径的整行扫描等价式。
 * @param      ioAscent/ioDescent 入=基字体度量，出=并入段字体后的最大值。
 */
static void xtc_formatRowMetrics(const XTextControl* self, int line,
                                 const char* text, int from, int to,
                                 int* ioAscent, int* ioDescent)
{
    const XTextControlFormatSpan* cur = NULL;
    XFont segFont;
    bool segOwned = false;
    int off = from;
    if (!self || !text || !ioAscent || !ioDescent || to <= from) return;
    while (off < to) {
        int seq = XTextUtf8_seqLen(text + off, to - off);
        const XTextControlFormatSpan* s = xtc_formatSpanAt(
            self, xtc_formatDocPosForVisualByte(self, line, off));
        if (s != cur) {
            if (segOwned) {
                XClassDeinit((XClass*)&segFont);
                segOwned = false;
            }
            if (s) {
                int a;
                int d;
                xtc_formatFontFromSpan(self, s, &segFont);
                segOwned = true;
                a = XPainter_textAscent(&segFont);
                d = XPainter_textDescent(&segFont);
                if (a > *ioAscent) *ioAscent = a;
                if (d > *ioDescent) *ioDescent = d;
            }
            cur = s;
        }
        off += seq > 0 ? seq : 1;
    }
    if (segOwned) XClassDeinit((XClass*)&segFont);
}

/** @brief 逻辑行视觉字节 → 文档绝对位置（preedit 区间归并到插入点）。 */
static int xtc_formatDocPosForVisualByte(const XTextControl* self, int line,
                                         int vcol)
{
    int docCol = xtc_visualColToDocCol(self, line, vcol);
    return xtc_lineColToPos(self, line, docCol);
}

/** @brief 文档绝对位置 → 逻辑行视觉字节（preedit 之后的文档列后移）。 */
static int xtc_formatVisualByteForDocPos(const XTextControl* self, int line,
                                         int docPos)
{
    int lineStart = xtc_lineColToPos(self, line, 0);
    int docCol = docPos - lineStart;
    int lineLen = xtc_lineLen(self, line);
    if (docCol < 0) docCol = 0;
    if (docCol > lineLen) docCol = lineLen;
    return xtc_docColToVisualCol(self, line, docCol);
}

/**
 * @brief      视觉文本区间 [from,to) 的像素宽（按覆盖段切分字体）。
 * @details    与绘制推进同源：段内用段字体整段测宽（XPainter_textWidthRange
 *             对同字体逐码点累加），无覆盖区沿用调用方基字体。被段边界
 *             切开的区间在下一轮继续，保证 x/xEnd 同一度量源。
 */
static int xtc_formatWidthRange(const XTextControl* self, int line,
                                const XFont* base, const char* text,
                                int from, int to)
{
    int x = 0;
    int off = from;
    if (!self || !text || to <= from) return 0;
    while (off < to) {
        const XTextControlFormatSpan* s =
            xtc_formatSpanAt(self, xtc_formatDocPosForVisualByte(self, line, off));
        if (!s) {
            int seq = XTextUtf8_seqLen(text + off, to - off);
            int w = XPainter_textWidthRange(base, text, off, off + seq);
            x += w > 0 ? w : 0;
            off += seq > 0 ? seq : 1;
            continue;
        }
        {
            int segEnd = xtc_formatVisualByteForDocPos(
                self, line, s->start + s->len);
            XFont f;
            if (segEnd <= off || segEnd > to) segEnd = to;
            xtc_formatFontFromSpan(self, s, &f);
            {
                int w = XPainter_textWidthRange(&f, text, off, segEnd);
                x += w > 0 ? w : 0;
            }
            XClassDeinit((XClass*)&f);
            off = segEnd;
        }
    }
    return x;
}

/** @brief 单码点 advance（按覆盖段切分字体；off 处开始）。 */
static int xtc_formatGlyphAdvance(const XTextControl* self, int line,
                                  const XFont* base, const char* text,
                                  int off, int end)
{
    const XTextControlFormatSpan* s;
    int seq;
    int w;
    if (!self || !text || off < 0 || off >= end) return 0;
    seq = XTextUtf8_seqLen(text + off, end - off);
    s = xtc_formatSpanAt(self, xtc_formatDocPosForVisualByte(self, line, off));
    if (s) {
        XFont f;
        xtc_formatFontFromSpan(self, s, &f);
        w = XPainter_textWidthRange(&f, text, off, off + seq);
        XClassDeinit((XClass*)&f);
    } else {
        w = XPainter_textWidthRange(base, text, off, off + seq);
    }
    return w > 0 ? w : 0;
}

/** @brief 单码点 advance（按**文档绝对位置**取覆盖段；覆盖模式度量用）。 */
static int xtc_formatDocGlyphAdvance(const XTextControl* self, int docPos,
                                     const XFont* base, const char* text,
                                     int off, int end)
{
    const XTextControlFormatSpan* s;
    int seq;
    int w;
    if (!self || !text || off < 0 || off >= end) return 0;
    seq = XTextUtf8_seqLen(text + off, end - off);
    s = xtc_formatSpanAt(self, docPos);
    if (s) {
        XFont f;
        xtc_formatFontFromSpan(self, s, &f);
        w = XPainter_textWidthRange(&f, text, off, off + seq);
        XClassDeinit((XClass*)&f);
    } else {
        w = XPainter_textWidthRange(base, text, off, off + seq);
    }
    return w > 0 ? w : 0;
}

#endif /* XTEXTDOCUMENT_ON */

/* ==================== 编辑管线（带撤销跟踪） ==================== */

/**
 * @brief      插入文本（撤销跟踪 + 内容收尾；group<0 时自动并入当前组）。
 */
static void xtc_editInsert(XTextControl* self, int pos, const char* utf8,
                           int group)
{
    int oldLineCount;
    int oldHeight;
    int useGroup;
    int cmdIndex;
    if (!self || !utf8 || !utf8[0]) return;
    oldLineCount = self->m_lineCount;
    oldHeight = xtc_contentHeight(self); /* 对标 Qt：高度按可视行数。 */
    useGroup = group >= 0 ? group
                          : (self->m_editBlockDepth > 0 ? self->m_groupCounter : 0);
    cmdIndex = xtc_recordCommand(self, pos, NULL, utf8, useGroup);
    xtc_rawInsert(self, pos, utf8);
#if XTEXTDOCUMENT_ON
    /* [SP-02] 记录本次插入的当前插入格式（Qt insertText 取
       cursor.charFormat，qtextcursor.cpp:1385-1390）：在插入成功后按
       插入前文档长度钳位实际起点（插入长度 = UTF-8 字节数）。 */
    {
        int n = (int)XStrlen(utf8);
        int oldTotal = xtc_documentLength(self) - n;
        int addPos = pos;
        if (addPos < 0) addPos = 0;
        if (addPos > oldTotal) addPos = oldTotal;
        /* [SP-02B] 段新增会改变行宽/行盒（字号/字重可影响折行与行高）
           ⇒ 增量布局在 rawInsert 时尚未看到新段，须失效重排。 */
        if (xtc_formatSpansAddInsert(self, addPos, n))
            xtc_invalidateLayout(self);
        /* [SP-02B] 把插入区间（含刚新增的段）快照进撤销命令：重做重放
           插入时据此重建段（撤销时文本被删、段随裁剪消失）。 */
        if (cmdIndex >= 0)
            xtc_commandCaptureInsertedSpans(self, cmdIndex);
    }
#endif
    /* 编辑重置垂直列目标（对标 Qt：仅水平移动/点击/编辑重置）。 */
    self->m_goalCol = -1;
    xtc_afterContentsChanged(self, oldLineCount, oldHeight);
}

/**
 * @brief      删除文本（撤销跟踪 + 内容收尾；group<0 时自动并入当前组）。
 */
static void xtc_editRemove(XTextControl* self, int pos, int len, int group)
{
    int oldLineCount;
    int oldHeight;
    char* removed;
    int useGroup;
    int cmdIndex;
    if (!self || len <= 0) return;
    if (pos + len > xtc_documentLength(self))
        len = xtc_documentLength(self) - pos;
    if (len <= 0) return;
    oldLineCount = self->m_lineCount;
    oldHeight = xtc_contentHeight(self); /* 对标 Qt：高度按可视行数。 */
    removed = xtc_getRange(self, pos, len);
    useGroup = group >= 0 ? group
                          : (self->m_editBlockDepth > 0 ? self->m_groupCounter : 0);
    cmdIndex = xtc_recordCommand(self, pos, removed, NULL, useGroup);
#if XTEXTDOCUMENT_ON
    /* [SP-02B] 删除前保存被删区覆盖段快照：撤销重放插入时恢复旧格式
       （Qt 撤销项携带片段格式；删除后段已被裁剪无法再取）。 */
    if (cmdIndex >= 0)
        xtc_commandCaptureRemovedSpans(self, cmdIndex, pos, len);
#endif
    if (removed) XFree_System(removed);
    xtc_rawRemove(self, pos, len);
    /* 编辑重置垂直列目标（对标 Qt：仅水平移动/点击/编辑重置）。 */
    self->m_goalCol = -1;
    xtc_afterContentsChanged(self, oldLineCount, oldHeight);
}

/**
 * @brief      删除选中文本（对标 QTextCursor::removeSelectedText）。
 */
static void xtc_removeSelectedText(XTextControl* self, int group)
{
    int start;
    int len;
    if (!self || !xtc_hasSelection(self)) return;
    start = xtc_selectionStart(self);
    len = xtc_selectionEnd(self) - start;
    xtc_editRemove(self, start, len, group);
    self->m_cursorAnchor = self->m_cursorPosition = start;
}

/** @brief 清空撤销/重做栈并通知（对标 setUndoRedoEnabled(false) 语义）。 */
static void xtc_clearUndoHistory(XTextControl* self)
{
    if (!self) return;
    xtc_commandStackClear(&self->m_undoStack, &self->m_undoCount, &self->m_undoCap);
    xtc_commandStackClear(&self->m_redoStack, &self->m_redoCount, &self->m_redoCap);
    xtc_notifyUndoRedo(self);
}

/** @brief 清空锚点注册表。 */
static void xtc_clearAnchors(XTextControl* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_anchorCount; ++i) {
        if (self->m_anchors[i].href) XFree_System(self->m_anchors[i].href);
    }
    self->m_anchorCount = 0;
}

/** @brief 登记锚点（容量不足扩容；href 堆拷贝）。 */
static void xtc_addAnchor(XTextControl* self, int start, int end, const char* href)
{
    if (!self || !href || !href[0] || end <= start) return;
    if (self->m_anchorCount >= self->m_anchorCap) {
        int newCap = self->m_anchorCap + XTC_CAP_GROW;
        XTextControlAnchor* grown = (XTextControlAnchor*)XRealloc_System(
            self->m_anchors, (size_t)newCap * sizeof(XTextControlAnchor));
        if (!grown) return;
        self->m_anchors = grown;
        self->m_anchorCap = newCap;
    }
    self->m_anchors[self->m_anchorCount].start = start;
    self->m_anchors[self->m_anchorCount].end = end;
    self->m_anchors[self->m_anchorCount].href = xtc_strdupN(href, -1);
    if (self->m_anchors[self->m_anchorCount].href)
        ++self->m_anchorCount;
}

/** @brief 清空 preedit 状态（文档与通知由调用方负责）。 */
static void xtc_clearPreeditState(XTextControl* self)
{
    if (!self) return;
    if (self->m_preedit) {
        XFree_System(self->m_preedit);
        self->m_preedit = NULL;
        /* 组合串参与视觉文本（计入折行布局）：清空即失效缓存。 */
        xtc_invalidateLayout(self);
    }
    self->m_preeditPos = 0;
    self->m_preeditCursor = 0;
    self->m_hideCursor = false;
}

/* ==================== 词边界（对标 QTextCursor 词移动的平铺近似） ==== */

/** @brief pos 处码点是否为词字符（pos 越界返回 false）。 */
static bool xtc_classAt(const XTextControl* self, int pos)
{
    int line;
    int col;
    int seq;
    const char* text;
    if (!self || pos < 0 || pos >= xtc_documentLength(self)) return false;
    xtc_posToLineCol(self, pos, &line, &col);
    text = xtc_lineText(self, line);
    seq = XTextUtf8_seqLen(text + col, xtc_lineLen(self, line) - col);
    {
        int i;
        bool word = false;
        for (i = 0; i < seq; ++i) {
            if (xtc_isWordByte((unsigned char)text[col + i])) {
                word = true;
                break;
            }
        }
        return word;
    }
}

/**
 * @brief      词移动定位（对标 WordLeft/WordRight 的平铺近似）。
 * @details    backward：光标在词内（含词尾）→ 词首；在分隔区 → 跳过分隔
 *             再越过前一个词。forward 对称。
 */
static int xtc_wordBoundary(const XTextControl* self, int pos, bool backward)
{
    int total = xtc_documentLength(self);
    int p;
    if (!self) return pos;
    if (backward) {
        p = pos;
        if (p > total) p = total;
        if (p > 0 && xtc_classAt(self, p - 1)) {
            while (p > 0 && xtc_classAt(self, p - 1))
                --p;
        } else {
            while (p > 0 && !xtc_classAt(self, p - 1))
                --p;
            while (p > 0 && xtc_classAt(self, p - 1))
                --p;
        }
        return p;
    }
    p = pos;
    if (p < 0) p = 0;
    if (p < total && xtc_classAt(self, p)) {
        while (p < total && xtc_classAt(self, p))
            ++p;
    } else {
        while (p < total && !xtc_classAt(self, p))
            ++p;
    }
    return p;
}

/**
 * @brief      光标所在词区间（双击选词；分隔符串成对选，对标
 *             QTextCursor::WordUnderCursor 的平铺近似）。
 */
static void xtc_wordRangeUnder(const XTextControl* self, int pos, int* start,
                               int* end)
{
    int total = xtc_documentLength(self);
    bool inWord;
    int s;
    int e;
    if (!self || total <= 0) {
        if (start) *start = 0;
        if (end) *end = 0;
        return;
    }
    if (pos > total) pos = total;
    if (pos < 0) pos = 0;
    inWord = (pos < total) ? xtc_classAt(self, pos)
                           : xtc_classAt(self, pos - 1);
    s = pos;
    while (s > 0 && xtc_classAt(self, s - 1) == inWord)
        --s;
    e = pos;
    if (pos < total && xtc_classAt(self, pos) == inWord) {
        while (e < total && xtc_classAt(self, e) == inWord)
            ++e;
    } else if (e < total) {
        /* pos 恰在词尾边界：向前纳入同类别串。 */
        while (e < total && xtc_classAt(self, e) == inWord)
            ++e;
    }
    if (start) *start = s;
    if (end) *end = e;
}

/* ==================== 光标定位/移动（对标 QTextCursor::movePosition） ==== */

/**
 * @brief      设置光标位置（对标 Private::setCursorPosition(pos, mode)）；
 *             MoveAnchor 时失效双击/三击记忆与垂直列目标（Up/Down 于
 *             xtc_movePosition 内随移动回写目标，连续垂直序列不丢列）。
 */
static void xtc_setCursorPos(XTextControl* self, int pos, int mode)
{
    if (!self) return;
    if (pos < 0) pos = 0;
    if (pos > xtc_documentLength(self)) pos = xtc_documentLength(self);
    self->m_cursorAtRowStart = false; /* 常规移动清边沿（仅 Home 置位）。 */
    if (mode == (int)XTextControlMoveMode_KeepAnchor) {
        self->m_cursorPosition = pos;
    } else {
        self->m_cursorPosition = pos;
        self->m_cursorAnchor = pos;
        self->m_wordSelStart = -1;
        self->m_wordSelEnd = -1;
        self->m_blockSelStart = -1;
        self->m_blockSelEnd = -1;
        self->m_goalCol = -1;
    }
}

/**
 * @brief      词选扩展（对标 extendWordwiseSelection）。
 * @param      suggestedPos 指针反查得到的目标位置。
 * @param      mouseX 指针 X（内容坐标；词外钳制判定用）。
 */
static void xtc_extendWordwise(XTextControl* self, int suggestedPos, int mouseX)
{
    int wordStart;
    int wordEnd;
    XFont font;
    int wordStartX;
    int wordEndX;
    bool selectable = (self->m_interactionFlags &
                       (int)XTextControlInteraction_TextSelectableByMouse) != 0;
    if (!self || self->m_wordSelStart < 0) return;
    /* 落在初始词内：保持原词选（对标 setTextCursor(selectedWordOnDoubleClick)）。 */
    if (suggestedPos >= self->m_wordSelStart && suggestedPos <= self->m_wordSelEnd) {
        self->m_cursorAnchor = self->m_wordSelStart;
        self->m_cursorPosition = self->m_wordSelEnd;
        if (selectable) xtc_notifySelection(self, true);
        return;
    }
    xtc_wordRangeUnder(self, suggestedPos, &wordStart, &wordEnd);
    if (wordEnd <= wordStart) return;
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    /* 词界像素 X 按可视行内坐标度量（软换行后每行 X 归零，对标 Qt
       行内坐标比较）。 */
    {
        char* heap = NULL;
        int row;
        const char* text;
        int rowBase;
        int wsV;
        int weV;
        int line;
        int lineStart;
        xtc_ensureLayout(self);
        xtc_posToVisualRowCol(self, suggestedPos, &row, NULL);
        line = self->m_visualRows[row].line;
        rowBase = self->m_visualRows[row].start;
        text = xtc_visualLineText(self, line, &heap);
        xtc_posToLineCol(self, suggestedPos, &line, NULL);
        lineStart = xtc_lineColToPos(self, line, 0);
        wsV = xtc_docColToVisualCol(self, line, wordStart - lineStart);
        weV = xtc_docColToVisualCol(self, line, wordEnd - lineStart);
        if (wsV < rowBase) wsV = rowBase;
        if (weV > rowBase + self->m_visualRows[row].len)
            weV = rowBase + self->m_visualRows[row].len;
        wordStartX = xtc_rowMeasureRange(self, line, &font, text, rowBase, wsV);
        wordEndX = xtc_rowMeasureRange(self, line, &font, text, rowBase, weV);
        if (heap) XFree_System(heap);
    }
    /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
    if (!self->m_wordSelectionEnabled &&
        (mouseX < wordStartX || mouseX > wordEndX))
        return;
    if (suggestedPos < self->m_wordSelStart) {
        self->m_cursorPosition = self->m_wordSelEnd;
        self->m_cursorAnchor = wordStart;
    } else {
        self->m_cursorPosition = self->m_wordSelStart;
        self->m_cursorAnchor = wordEnd;
    }
    if (selectable) xtc_notifySelection(self, true);
}

/**
 * @brief      段选扩展（对标 extendBlockwiseSelection；含段尾分隔符）。
 */
static void xtc_extendBlockwise(XTextControl* self, int suggestedPos)
{
    bool selectable = (self->m_interactionFlags &
                       (int)XTextControlInteraction_TextSelectableByMouse) != 0;
    if (!self || self->m_blockSelStart < 0) return;
    /* 落在初始段内：保持原段选。 */
    if (suggestedPos >= self->m_blockSelStart && suggestedPos <= self->m_blockSelEnd) {
        self->m_cursorAnchor = self->m_blockSelStart;
        self->m_cursorPosition = self->m_blockSelEnd;
        if (selectable) xtc_notifySelection(self, true);
        return;
    }
    if (suggestedPos < self->m_blockSelStart) {
        int line;
        xtc_posToLineCol(self, suggestedPos, &line, NULL);
        self->m_cursorPosition = self->m_blockSelEnd;
        self->m_cursorAnchor = xtc_lineColToPos(self, line, 0);
    } else {
        int line;
        int blockEnd;
        xtc_posToLineCol(self, self->m_blockSelStart, &line, NULL);
        blockEnd = xtc_lineColToPos(self, line, xtc_lineLen(self, line));
        if (blockEnd < xtc_documentLength(self)) ++blockEnd;
        self->m_cursorPosition = self->m_blockSelStart;
        self->m_cursorAnchor = blockEnd;
    }
    if (selectable) xtc_notifySelection(self, true);
}

/**
 * @brief      光标移动操作（对标 cursorMoveKeyEvent 的 op/mode 分解）。
 * @details    Left/Right/Up/Down/Home/End 经"字节位置 ↔ (可视行, 列)"
 *             双向映射（软换行后可视行即光标移动单位，对标 Qt 在
 *             QTextLayout 行间移动）；StartOfBlock/EndOfBlock/Previous-
 *             Block/NextBlock 保持段（逻辑行）语义；Up/Down 以像素 X
 *             为列目标（对标 cursor x 保持）。
 * @return     操作被接受返回 true（位置变化或保持锚点的扩展）。
 */
static bool xtc_movePosition(XTextControl* self, int op, int mode)
{
    int total;
    int line;
    int col;
    bool keep = mode == (int)XTextControlMoveMode_KeepAnchor;
    int oldPos;
    if (!self) return false;
    total = xtc_documentLength(self);
    oldPos = self->m_cursorPosition;
    xtc_posToLineCol(self, self->m_cursorPosition, &line, &col);
    switch (op) {
    case (int)XTextControlMove_NoMove:
        return false;
    case (int)XTextControlMove_Left:
    case (int)XTextControlMove_PreviousCharacter: {
        /* 视觉列口径左移：软断点处自动落到上一可视行行尾。 */
        int row;
        int rowCol;
        xtc_ensureLayout(self);
        xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, &rowCol);
        if (rowCol > 0) {
            char* heap = NULL;
            const char* text =
                xtc_visualLineText(self, self->m_visualRows[row].line, &heap);
            int base = self->m_visualRows[row].start + rowCol;
            int prev = (int)XTextUtf8_prevBoundary(text, (size_t)base);
            int pos = xtc_visualRowColToPos(self, row,
                                            prev - self->m_visualRows[row].start);
            if (heap) XFree_System(heap);
            xtc_setCursorPos(self, pos, mode);
        } else if (self->m_visualRows[row].start == 0 && line > 0) {
            /* 段首：跨 '\n' 到上一段尾（分隔符单字节）。 */
            xtc_setCursorPos(self, self->m_cursorPosition - 1, mode);
        }
        /* 软断点（rowCol==0 且 start>0）：绝对位置即上一行行尾，无移动。 */
        break;
    }
    case (int)XTextControlMove_Right:
    case (int)XTextControlMove_NextCharacter: {
        int row;
        int rowCol;
        xtc_ensureLayout(self);
        xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, &rowCol);
        if (rowCol < self->m_visualRows[row].len) {
            char* heap = NULL;
            const char* text =
                xtc_visualLineText(self, self->m_visualRows[row].line, &heap);
            int base = self->m_visualRows[row].start + rowCol;
            int vlen = xtc_visualLineLen(self, self->m_visualRows[row].line);
            int seq = base < vlen
                          ? XTextUtf8_seqLen(text + base, vlen - base) : 0;
            int pos;
            if (heap) XFree_System(heap);
            pos = xtc_visualRowColToPos(self, row,
                                        rowCol + (seq > 0 ? seq : 1));
            xtc_setCursorPos(self, pos, mode);
        } else if (line + 1 < self->m_lineCount) {
            /* 段尾：跨 '\n' 到下一段首。 */
            xtc_setCursorPos(self, self->m_cursorPosition + 1, mode);
        }
        break;
    }
    case (int)XTextControlMove_Up:
    case (int)XTextControlMove_PreviousBlock: {
        int row;
        xtc_ensureLayout(self);
        xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, NULL);
        if (op == (int)XTextControlMove_PreviousBlock) {
            /* 段移动保持逻辑行语义（对标 PreviousBlock）。 */
            if (line > 0) {
                int goal = self->m_goalCol >= 0 ? self->m_goalCol : col;
                xtc_setCursorPos(self, xtc_lineColToPos(self, line - 1, goal),
                                 mode);
                if (keep) self->m_goalCol = goal;
            } else if (keep) {
                xtc_setCursorPos(self, 0, mode);
            }
            break;
        }
        if (row > 0) {
            /* 上一可视行，像素 X 目标（对标 cursor x 保持）。 */
            int goal = self->m_goalCol >= 0
                           ? self->m_goalCol
                           : XTextControl_cursorRect(self).x;
            int goalCol = xtc_rowXToCol(self, row - 1, goal);
            xtc_setCursorPos(self, xtc_visualRowColToPos(self, row - 1,
                                                         goalCol),
                             mode);
            /* 垂直序列保持最初像素 X 目标：MoveAnchor 亦回写（钳制到
               短行行尾时保留目标不覆盖，对标 QTextCursor 垂直移动
               语义——连续 Up/Down 穿越短行不丢列，仅水平移动/点击/
               编辑重置）；与 KeepAnchor 扩选共用同一目标（同一起点
               列）。 */
            self->m_goalCol = goal;
            /* X 目标落在软行首（像素 0）：边沿归属上一行行首。 */
            self->m_cursorAtRowStart = goalCol == 0;
        } else if (keep && op == (int)XTextControlMove_Up) {
            /* 对标 SelectPreviousLine 在首行退化为选到文档头。 */
            xtc_setCursorPos(self, 0, mode);
        }
        break;
    }
    case (int)XTextControlMove_Down:
    case (int)XTextControlMove_NextBlock: {
        int row;
        xtc_ensureLayout(self);
        xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, NULL);
        if (op == (int)XTextControlMove_NextBlock) {
            /* 段移动保持逻辑行语义（对标 NextBlock）。 */
            if (line + 1 < self->m_lineCount) {
                int goal = self->m_goalCol >= 0 ? self->m_goalCol : col;
                xtc_setCursorPos(self, xtc_lineColToPos(self, line + 1, goal),
                                 mode);
                if (keep) self->m_goalCol = goal;
            } else if (keep) {
                xtc_setCursorPos(self, total, mode);
            }
            break;
        }
        if (row + 1 < self->m_visualCount) {
            /* 下一可视行，像素 X 目标（对标 cursor x 保持）。 */
            int goal = self->m_goalCol >= 0
                           ? self->m_goalCol
                           : XTextControl_cursorRect(self).x;
            int goalCol = xtc_rowXToCol(self, row + 1, goal);
            xtc_setCursorPos(self, xtc_visualRowColToPos(self, row + 1,
                                                         goalCol),
                             mode);
            /* 同 Up：MoveAnchor 亦回写，保持最初像素 X 目标。 */
            self->m_goalCol = goal;
            /* X 目标落在软行首（像素 0）：边沿归属下一行行首。 */
            self->m_cursorAtRowStart = goalCol == 0;
        } else if (keep && op == (int)XTextControlMove_Down) {
            /* 对标 SelectNextLine 在末行退化为选到文档尾。 */
            xtc_setCursorPos(self, total, mode);
        }
        break;
    }
    case (int)XTextControlMove_Start:
        xtc_setCursorPos(self, 0, mode);
        break;
    case (int)XTextControlMove_End:
        xtc_setCursorPos(self, total, mode);
        break;
    case (int)XTextControlMove_StartOfLine:
    case (int)XTextControlMove_StartOfBlock: {
        if (op == (int)XTextControlMove_StartOfLine) {
            /* 对标 StartOfLine：可视行行首（软换行行首）。 */
            int row;
            xtc_ensureLayout(self);
            xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, NULL);
            xtc_setCursorPos(self, xtc_visualRowColToPos(self, row, 0), mode);
            /* 行首字节可能是软断点：置边沿让视觉/后续操作归属本行行首。 */
            self->m_cursorAtRowStart = true;
        } else {
            xtc_setCursorPos(self, xtc_lineColToPos(self, line, 0), mode);
        }
        break;
    }
    case (int)XTextControlMove_EndOfLine:
    case (int)XTextControlMove_EndOfBlock: {
        if (op == (int)XTextControlMove_EndOfLine) {
            /* 对标 EndOfLine：可视行行尾（软换行行尾）。 */
            int row;
            xtc_ensureLayout(self);
            xtc_posToVisualRowCol(self, self->m_cursorPosition, &row, NULL);
            xtc_setCursorPos(self,
                             xtc_visualRowColToPos(self, row,
                                                   self->m_visualRows[row].len),
                             mode);
        } else {
            xtc_setCursorPos(self, xtc_lineColToPos(self, line,
                                                    xtc_lineLen(self, line)),
                             mode);
        }
        break;
    }
    case (int)XTextControlMove_WordLeft:
    case (int)XTextControlMove_PreviousWord:
    case (int)XTextControlMove_StartOfWord:
        xtc_setCursorPos(self, xtc_wordBoundary(self, self->m_cursorPosition,
                                                true),
                         mode);
        break;
    case (int)XTextControlMove_WordRight:
    case (int)XTextControlMove_NextWord:
    case (int)XTextControlMove_EndOfWord:
        xtc_setCursorPos(self, xtc_wordBoundary(self, self->m_cursorPosition,
                                                false),
                         mode);
        break;
    case (int)XTextControlMove_NextCell:
    case (int)XTextControlMove_PreviousCell:
    case (int)XTextControlMove_NextRow:
    case (int)XTextControlMove_PreviousRow:
        /* 平铺模型无表格语义（对标差异）。 */
        return false;
    default:
        return false;
    }
    return self->m_cursorPosition != oldPos || keep;
}

/* ==================== 键盘事件（对标 keyPressEvent） ==================== */

/**
 * @brief      是否编辑器通用快捷键（对标 isCommonTextEditShortcut）。
 */
static bool xtc_isCommonShortcut(int key, int mods)
{
    if (!(mods & (int)XKeyboardModifier_ControlModifier)) return false;
    switch (key) {
    case (int)XKey_Left:
    case (int)XKey_Right:
    case (int)XKey_Up:
    case (int)XKey_Down:
    case (int)XKey_Home:
    case (int)XKey_End:
    case (int)XKey_PageUp:
    case (int)XKey_PageDown:
    case (int)XKey_Insert:
    case (int)XKey_Delete:
    case (int)XKey_Backspace:
    case 'A':
    case 'C':
    case 'V':
    case 'X':
    case 'Z':
    case 'Y':
        return true;
    default:
        return false;
    }
}

/** @brief 修饰键剥离 Shift 后是否干净（对标 Backspace 无修饰判定）。 */
static bool xtc_plainMods(int mods)
{
    /* 容忍 KeypadModifier（Qt 同款口径）：部分平台 NumLock 会给主键区
     * 按键补小键盘位，不忽略则 Backspace/Delete 的"无修饰"分支失效。 */
    return (mods & ~((int)XKeyboardModifier_ShiftModifier
                     | (int)XKeyboardModifier_KeypadModifier)) == 0;
}

/** @brief 修饰键是否恰为 Shift（对标 modifiers == Qt::ShiftModifier）。 */
static bool xtc_isShiftOnly(int mods)
{
    return mods == (int)XKeyboardModifier_ShiftModifier;
}

/**
 * @brief 美式布局 Shift 层字符表（键值=未移位基础字形 → Shift 字形）。
 * @details 平台契约：Posix 列 0 keysym、Win32 VK 基础字形（不随 Shift
 *          变化，按键身份与 Qt::Key 一致）恒交未移位码位，Shift 只走
 *          修饰位。字母大小写此前已按 Shift 派生（问题 #32），数字行
 *          与标点同族缺失——Shift+1 落 '1'、Shift+. 落 '.'，用户无法
 *          键入 !@#$%^&*() 及 < > : " 等。对标 Qt：QKeyEvent::text()
 *          由 keysym+modifier 经键盘布局表得出，此表即布局表的 Shift
 *          层（与单行 XLineControl.c xlc_shiftedChar 同表，两控件
 *          派发口径一致）。表外键值返回 '\0'，调用方原样交付码位。
 */
static char xtc_shiftedChar(int key)
{
    switch (key) {
    case '1': return '!';
    case '2': return '@';
    case '3': return '#';
    case '4': return '$';
    case '5': return '%';
    case '6': return '^';
    case '7': return '&';
    case '8': return '*';
    case '9': return '(';
    case '0': return ')';
    case '`': return '~';
    case '-': return '_';
    case '=': return '+';
    case '[': return '{';
    case ']': return '}';
    case '\\': return '|';
    case ';': return ':';
    case '\'': return '"';
    case ',': return '<';
    case '.': return '>';
    case '/': return '?';
    default: return '\0';
    }
}

/**
 * @brief      键盘路由（对标 QWidgetTextControlPrivate::keyPressEvent 的
 *             分支顺序：全选/复制快捷键 → 键盘选区移动 → 键盘链接激活 →
 *             只读拒绝 → Backspace/回车/Delete → 撤销/重做/剪贴板/删词 →
 *             可接受输入插入（覆盖模式先行删除））。
 */
static void xtc_keyPressEvent(XTextControl* self, XKeyEvent* e)
{
    int key;
    int mods;
    int flags;
    if (!self || !e) return;
    key = e->m_key;
    mods = (int)e->m_modifiers;
    flags = self->m_interactionFlags;
    {
        bool ctrl = (mods & (int)XKeyboardModifier_ControlModifier) != 0;
        bool shift = (mods & (int)XKeyboardModifier_ShiftModifier) != 0;

        /* Ctrl+A 全选（对标 SelectAll 快捷键分支）。 */
        if (ctrl && !shift && (key == 'A' || key == 'a')) {
            XTextControl_selectAll(self);
            XEvent_accept((XEvent*)e);
            return;
        }
        /* Ctrl+C 复制（对标 Copy 快捷键分支）。 */
        if (ctrl && !shift && (key == 'C' || key == 'c')) {
            XTextControl_copy(self);
            XEvent_accept((XEvent*)e);
            return;
        }

        /* 键盘选区移动族（对标 cursorMoveKeyEvent）。 */
        if (flags & (int)XTextControlInteraction_TextSelectableByKeyboard) {
            int op = (int)XTextControlMove_NoMove;
            int mode = shift ? (int)XTextControlMoveMode_KeepAnchor
                             : (int)XTextControlMoveMode_MoveAnchor;
            switch (key) {
            case (int)XKey_Left:
                op = ctrl ? (int)XTextControlMove_WordLeft
                          : (int)XTextControlMove_Left;
                break;
            case (int)XKey_Right:
                op = ctrl ? (int)XTextControlMove_WordRight
                          : (int)XTextControlMove_Right;
                break;
            case (int)XKey_Up: op = (int)XTextControlMove_Up; break;
            case (int)XKey_Down: op = (int)XTextControlMove_Down; break;
            case (int)XKey_Home:
                op = ctrl ? (int)XTextControlMove_Start
                          : (int)XTextControlMove_StartOfLine;
                break;
            case (int)XKey_End:
                op = ctrl ? (int)XTextControlMove_End
                          : (int)XTextControlMove_EndOfLine;
                break;
            default: break;
            }
            if (op != (int)XTextControlMove_NoMove) {
                int oldPos = self->m_cursorPosition;
                int oldAnchor = self->m_cursorAnchor;
                XRect cr = xtc_cursorRepaintRect(self);
                xtc_emitRect(self, XTextControl_updateRequest_signal, &cr);
                xtc_movePosition(self, op, mode);
                XTextControl_ensureCursorVisible(self);
                xtc_notifySelection(self,
                                    mode == (int)XTextControlMoveMode_KeepAnchor);
                xtc_notifyCursorPosition(self, oldPos);
                xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
                goto accepted;
            }
            /* Ctrl 编辑族（撤销/重做/剪切/粘贴/删词）。 */
            if (ctrl && !shift) {
                switch (key) {
                case 'Z': case 'z':
                    XTextControl_undo(self);
                    goto accepted;
                case 'Y': case 'y':
                    XTextControl_redo(self);
                    goto accepted;
                case 'X': case 'x':
                    XTextControl_cut(self);
                    goto accepted;
                case 'V': case 'v':
                    XTextControl_paste(self);
                    goto accepted;
                default:
                    break;
                }
            }
            if (ctrl) {
                if (key == (int)XKey_Backspace) {
                    /* 对标 DeleteStartOfWord。 */
                    if (!xtc_hasSelection(self))
                        xtc_movePosition(self, (int)XTextControlMove_WordLeft,
                                         (int)XTextControlMoveMode_KeepAnchor);
                    xtc_removeSelectedText(self, -1);
                    goto accepted;
                }
                if (key == (int)XKey_Delete) {
                    /* 对标 DeleteEndOfWord。 */
                    if (!xtc_hasSelection(self))
                        xtc_movePosition(self, (int)XTextControlMove_WordRight,
                                         (int)XTextControlMoveMode_KeepAnchor);
                    xtc_removeSelectedText(self, -1);
                    goto accepted;
                }
            }
        }

        /* 键盘链接激活（Return/Enter + 选区，对标 LinksAccessibleByKeyboard）。 */
        if ((flags & (int)XTextControlInteraction_LinksAccessibleByKeyboard) &&
            (key == (int)XKey_Return || key == (int)XKey_Enter) &&
            xtc_hasSelection(self)) {
            XString* href = XTextControl_anchorAtCursor(self);
            const char* utf8 = href ? XString_toUtf8(href) : NULL;
            if (utf8 && utf8[0]) {
                self->m_cursorIsFocusIndicator = self->m_hasFocus;
                xtc_emitString(self, XTextControl_linkActivated_signal, utf8);
            }
            if (href) XClassDelete((XClass*)href);
            XEvent_accept((XEvent*)e);
            return;
        }

        /* 不可编辑：忽略（对标 e->ignore()）。 */
        if (!(flags & (int)XTextControlInteraction_TextEditable)) {
            XEvent_ignore((XEvent*)e);
            return;
        }

        /* 无修饰 Backspace：删前一码点（对标 Backspace 分支；块缩进/列表
           特例为富文本路径，平铺模型不适用）。行首退删段落分隔符。 */
        if (key == (int)XKey_Backspace && xtc_plainMods(mods)) {
            if (xtc_hasSelection(self)) {
                xtc_removeSelectedText(self, -1);
            } else if (self->m_cursorPosition > 0) {
                int pos = self->m_cursorPosition;
                int line;
                int col;
                int back;
                xtc_posToLineCol(self, pos, &line, &col);
                if (col > 0) {
                    const char* text = xtc_lineText(self, line);
                    back = col - (int)XTextUtf8_prevBoundary(text, (size_t)col);
                } else {
                    back = 1; /* '\n' 单字节。 */
                }
                xtc_editRemove(self, pos - back, back, -1);
                self->m_cursorAnchor = self->m_cursorPosition = pos - back;
                xtc_notifyCursorPosition(self, pos);
                xtc_notifySelection(self, false);
            }
            goto accepted;
        }

        /* 回车：插入段落分隔符（独立撤销组，对标
           InsertParagraphSeparator 的分隔符命令不并入键入组）。 */
        if (key == (int)XKey_Return || key == (int)XKey_Enter) {
            int pos;
            int group = xtc_groupBegin(self);
            xtc_removeSelectedText(self, group);
            pos = self->m_cursorPosition;
            xtc_editInsert(self, pos, "\n", group);
            self->m_cursorAnchor = self->m_cursorPosition = pos + 1;
            xtc_groupEnd(self);
            xtc_notifyCursorPosition(self, pos);
            xtc_notifySelection(self, false);
            goto accepted;
        }

        /* 无修饰 Delete：删后一码点（对标 Delete 快捷键）。行尾删段落
           分隔符。 */
        if (key == (int)XKey_Delete && xtc_plainMods(mods)) {
            if (xtc_hasSelection(self)) {
                xtc_removeSelectedText(self, -1);
            } else if (self->m_cursorPosition < xtc_documentLength(self)) {
                int pos = self->m_cursorPosition;
                int line;
                int col;
                int fwd;
                xtc_posToLineCol(self, pos, &line, &col);
                if (col < xtc_lineLen(self, line)) {
                    const char* text = xtc_lineText(self, line);
                    fwd = XTextUtf8_seqLen(text + col,
                                           xtc_lineLen(self, line) - col);
                } else {
                    fwd = 1; /* '\n' 单字节。 */
                }
                xtc_editRemove(self, pos, fwd, -1);
                xtc_notifySelection(self, false);
            }
            goto accepted;
        }

        /* 可接受输入：可打印 ASCII + 无 Ctrl/Meta/Alt（对标
           isAcceptableInput；覆盖模式先行删除未选中的下一码点）。
           拉丁字母大小写按 Shift 派生（问题 #32 收官，对标 Qt
           qxcbkeyboard.cpp handleKeyEvent:865-866 键值与文本并行、
           字母键值恒 Key_T 大写口径，qwidgettextcontrol.cpp:1357
           cursor.insertText(e->text())；平台字母键值经大写归一恒
           [0x41,0x5A]，
           兼容小写键值；CapsLock 无修饰位承载，平台层 LockMask 守卫
           留 IME 提交通道，不入本分支）。 */
        if (key >= 0x20 && key <= 0x7E &&
            (mods & ((int)XKeyboardModifier_ControlModifier |
                     (int)XKeyboardModifier_MetaModifier |
                     (int)XKeyboardModifier_AltModifier)) == 0) {
            char ch[2];
            int pos;
            int letter = key;
            char shifted = xtc_shiftedChar(key);
            if (letter >= 'a' && letter <= 'z') letter -= 'a' - 'A';
            if (letter >= 'A' && letter <= 'Z') {
                ch[0] = (char)((mods & (int)XKeyboardModifier_ShiftModifier)
                                   ? letter
                                   : letter + ('a' - 'A'));
            } else if (shifted != '\0'
                       && (mods & (int)XKeyboardModifier_ShiftModifier) != 0
                       && (mods & ((int)XKeyboardModifier_ControlModifier
                                   | (int)XKeyboardModifier_AltModifier
                                   | (int)XKeyboardModifier_MetaModifier
                                   | (int)XKeyboardModifier_KeypadModifier))
                              == 0) {
                /* Shift+数字/标点经布局表派生（数字行 !@#$%^&*()、
                   Stop 位 '>' 与逗号 '<' 同族）；Ctrl/Alt/Meta 组合与
                   小键盘键不走表，码位原样（外层分支已排除 Ctrl/Meta/
                   Alt，此守卫为表派生的独立口径）。 */
                ch[0] = shifted;
            } else {
                ch[0] = (char)key;
            }
            ch[1] = '\0';
            if (self->m_overwriteMode && !xtc_hasSelection(self) &&
                self->m_cursorPosition < xtc_documentLength(self)) {
                int line;
                int col;
                xtc_posToLineCol(self, self->m_cursorPosition, &line, &col);
                if (col < xtc_lineLen(self, line)) {
                    /* 覆盖删除整码点（对标 overwrite 替换一字符）。 */
                    const char* text = xtc_lineText(self, line);
                    int lineLen = xtc_lineLen(self, line);
                    int fwd = XTextUtf8_seqLen(text + col, lineLen - col);
                    xtc_editRemove(self, self->m_cursorPosition, fwd, -1);
                }
            }
            xtc_removeSelectedText(self, -1);
            pos = self->m_cursorPosition;
            xtc_editInsert(self, pos, ch, -1);
            self->m_cursorAnchor = self->m_cursorPosition = pos + 1;
            xtc_notifyCursorPosition(self, pos);
            xtc_notifySelection(self, false);
            goto accepted;
        }
    }

    XEvent_ignore((XEvent*)e);
    return;

accepted:
    XEvent_accept((XEvent*)e);
    self->m_cursorOn = true;
    XTextControl_ensureCursorVisible(self);
    xtc_updateCurrentCharFormat(self);
}

/* ==================== 链接（anchorAt / 激活） ==================== */

/** @brief 命中锚点查询；命中输出 href 堆拷贝（未命中 NULL）。 */
static char* xtc_anchorHit(const XTextControl* self, int pos)
{
    int i;
    if (!self) return NULL;
    for (i = 0; i < self->m_anchorCount; ++i) {
        if (pos >= self->m_anchors[i].start && pos < self->m_anchors[i].end)
            return xtc_strdupN(self->m_anchors[i].href, -1);
    }
    return NULL;
}

/** @brief 激活光标下链接（对标 activateLinkUnderCursor）。 */
static void xtc_activateLinkUnderCursor(XTextControl* self)
{
    char* href = xtc_anchorHit(self, xtc_selectionStart(self));
    if (!href) return;
    if (self->m_hasFocus) {
        self->m_cursorIsFocusIndicator = true;
    } else {
        self->m_cursorIsFocusIndicator = false;
        self->m_cursorAnchor = self->m_cursorPosition;
    }
    xtc_repaintOldAndNewSelection(self, self->m_cursorPosition,
                                  self->m_cursorPosition);
    /* openExternalLinks（P0-12，对标 QLabel/QTextBrowser 的同名开关；
       Qt 原文 qwidgettextcontrol.cpp:2956-2962）：
       ```
       #ifndef QT_NO_DESKTOPSERVICES
           if (openExternalLinks)
               QDesktopServices::openUrl(href);   // 返回值被忽略
           else
       #endif
               emit linkActivated(href);
       ```
       即开关为真时只交平台服务外开，**无论成功与否都不发 linkActivated**
       （Qt 不看 openUrl 的 bool 结果，与 XLabel::label_activateLink 同口径）；
       为假才发信号。编译期无平台集成（XPLATFORMINTEGRATION_ON == 0 ⇔ Qt 的
       QT_NO_DESKTOPSERVICES）时整段外开被裁掉 ⇒ 恒发信号。
       旧实现的「外开失败兜底发 linkActivated」与外链开关契约相反，已订正。 */
#if XPLATFORMINTEGRATION_ON
    if (self->m_openExternalLinks) {
        XPlatformServices_openUrlOnce(href);
        XFree_System(href);
        return;
    }
#else
    /* 无平台集成（⇔ QT_NO_DESKTOPSERVICES）：外开整段裁掉，落下去发信号。 */
#endif /* XPLATFORMINTEGRATION_ON */
    xtc_emitString(self, XTextControl_linkActivated_signal, href);
    XFree_System(href);
}

/* ==================== 鼠标事件（对标 mousePress/Move/Release/DblClick） ==== */

/** @brief 曼哈顿距离。 */
static int xtc_manhattan(const XPoint* a, const XPoint* b)
{
    int dx = a->x - b->x;
    int dy = a->y - b->y;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    return dx + dy;
}

/**
 * @brief      起拖（对标 startDrag 的平铺承载；真实拖拽环由宿主执行，
 *             自发起移动放置由 m_dragInProgress 标记）。
 */
static void xtc_startDrag(XTextControl* self)
{
    if (!self) return;
    self->m_mousePressed = false;
    self->m_dragInProgress = true;
}

/** @brief preedit 提交（对标 commitPreedit 的平铺回退：组合文本文档化）。 */
static void xtc_commitPreedit(XTextControl* self)
{
    int oldHeight;
    int oldLineCount;
    if (!xtc_isPreediting(self)) return;
    oldLineCount = self->m_lineCount;
    oldHeight = xtc_contentHeight(self); /* 对标 Qt：高度按可视行数。 */
    xtc_editInsert(self, self->m_preeditPos, self->m_preedit, -1);
    self->m_cursorAnchor = self->m_cursorPosition =
        self->m_preeditPos + xtc_preeditLen(self);
    xtc_clearPreeditState(self);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
    xtc_afterContentsChanged(self, oldLineCount, oldHeight);
}

/**
 * @brief      按指定剪贴板模式粘贴（xtc_mousePressEvent 中键分支前置声明；
 *             实现见 XTextControl_paste 处，对标 QWidgetTextControl::paste
 *             (QClipboard::Mode) 的模式参数化通道）。
 */
static void xtc_pasteFromMode(XTextControl* self, int mode);

/**
 * @brief      中键按下：光标落到点击处后从 Selection 选择缓冲（X11
 *             PRIMARY）粘贴。对标 Qt QWidgetTextControlPrivate::
 *             mousePressEvent 中键分支（TextEditable 且剪贴板
 *             supportsSelection 时 setCursorPosition(点击处) +
 *             paste(QClipboard::Selection)）。
 * @return     true 已处理（事件接收）；false 未处理（平台不支持选择区/
 *             不可编辑/未命中，保持既有 ignore 行为零回归）。
 * @note       粘贴复用 XTextControl_paste 既有通道（xtc_pasteFromMode），
 *             只读不写剪贴板，CLIPBOARD 内容不受影响（对标 Qt 中键粘贴
 *             语义）。
 */
static bool xtc_middleClickPaste(XTextControl* self, const XMouseEvent* e)
{
#if XCLIPBOARD_ON && XGUIAPPLICATION_ON
    XClipboard* clipObj;
#endif
    XPoint pos;
    int cursorPos;
    int oldPos;
    int oldAnchor;
    if (!self || !e ||
        !(self->m_interactionFlags &
          (int)XTextControlInteraction_TextEditable))
        return false;
#if XCLIPBOARD_ON && XGUIAPPLICATION_ON
    /* 对标 Qt：中键 Selection 粘贴仅当平台后端声明支持选择区
       （QGuiApplication::clipboard()->supportsSelection() 门禁）。 */
    clipObj = XGuiApplication_clipboard();
    if (!clipObj || !XClipboard_supportsSelection(clipObj))
        return false;
#else
    /* 剪贴板子系统裁剪：无系统门禁可查，直通共享层回退（与
       xtc_pasteFromMode 的 systemOnly=false 路径同语义）。 */
#endif
    pos = e->m_position;
    /* 对标 Qt cursorForPosition(点击处)：FuzzyHit 未命中（<0）不动作。 */
    cursorPos = XTextControl_hitTest(
        self, &pos, (int)XTextControlHitTestAccuracy_FuzzyHit);
    if (cursorPos < 0) return false;
    oldPos = self->m_cursorPosition;
    oldAnchor = self->m_cursorAnchor;
    if (xtc_isPreediting(self)) xtc_commitPreedit(self);
    /* 对标 Qt setCursorPosition(pos)：收起选区并把光标锚到点击处。 */
    xtc_setCursorPos(self, cursorPos, (int)XTextControlMoveMode_MoveAnchor);
    xtc_notifyCursorPosition(self, oldPos);
    xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    xtc_pasteFromMode(self, (int)XClipboardMode_Selection);
    return true;
}

/**
 * @brief      鼠标按下（对标 mousePressEvent 全分支：链接锚点记录、
 *             焦点指示清理、三击判定、Shift 扩展、起拖判定、preedit 提交）。
 */
static void xtc_mousePressEvent(XTextControl* self, XMouseEvent* e)
{
    int flags = self->m_interactionFlags;
    XPoint pos;
    int oldPos;
    int oldAnchor;
    int button;
    if (!self || !e) return;
    pos = e->m_position;
    button = (int)e->m_button;

    self->m_mousePressPos = pos;
    self->m_mightStartDrag = false;

    if (flags & (int)XTextControlInteraction_LinksAccessibleByMouse) {
        XString* anchor = XTextControl_anchorAt(self, &pos);
        const char* utf8 = anchor ? XString_toUtf8(anchor) : NULL;
        if (self->m_anchorOnMousePress) {
            XFree_System(self->m_anchorOnMousePress);
            self->m_anchorOnMousePress = NULL;
        }
        if (utf8 && utf8[0])
            self->m_anchorOnMousePress = xtc_strdupN(utf8, -1);
        if (anchor) XClassDelete((XClass*)anchor);
        if (self->m_cursorIsFocusIndicator) {
            self->m_cursorIsFocusIndicator = false;
            self->m_cursorAnchor = self->m_cursorPosition;
        }
    }

    if (!(button & (int)XMouseButton_LeftButton) ||
        !((flags & (int)XTextControlInteraction_TextSelectableByMouse) ||
          (flags & (int)XTextControlInteraction_TextEditable))) {
        /* 对标 Qt mousePressEvent 中键分支：中键 Selection 粘贴见
           xtc_middleClickPaste；其余非左键/未处理场景保持既有 ignore。 */
        if ((button & (int)XMouseButton_MiddleButton) &&
            xtc_middleClickPaste(self, e))
            XEvent_accept((XEvent*)e);
        else
            XEvent_ignore((XEvent*)e);
        return;
    }

    self->m_cursorIsFocusIndicator = false;
    oldPos = self->m_cursorPosition;
    oldAnchor = self->m_cursorAnchor;
    self->m_mousePressed =
        (flags & (int)XTextControlInteraction_TextSelectableByMouse) ? true : false;

    xtc_commitPreedit(self);

    if (self->m_tripleClickTimer != XTIMER_INVALID_ID &&
        xtc_manhattan(&pos, &self->m_tripleClickPoint) < XTC_START_DRAG_DISTANCE) {
        /* 三击：整段选择（含段尾分隔符），不重设光标位置（对标）。 */
        int line;
        int blockStart;
        int blockEnd;
        xtc_posToLineCol(self, self->m_cursorPosition, &line, NULL);
        blockStart = xtc_lineColToPos(self, line, 0);
        blockEnd = xtc_lineColToPos(self, line, xtc_lineLen(self, line));
        if (blockEnd < xtc_documentLength(self)) ++blockEnd;
        self->m_cursorPosition = blockEnd;
        self->m_cursorAnchor = blockStart;
        self->m_blockSelStart = blockStart;
        self->m_blockSelEnd = blockEnd;
        if (self->m_anchorOnMousePress) {
            XFree_System(self->m_anchorOnMousePress);
            self->m_anchorOnMousePress = NULL;
        }
        XObject_killTimer((XObject*)self, self->m_tripleClickTimer);
        self->m_tripleClickTimer = XTIMER_INVALID_ID;
    } else {
        int cursorPos = XTextControl_hitTest(
            self, &pos, (int)XTextControlHitTestAccuracy_FuzzyHit);
        if (cursorPos < 0) {
            XEvent_ignore((XEvent*)e);
            return;
        }
        if (xtc_isShiftOnly((int)e->m_modifiers) &&
            (flags & (int)XTextControlInteraction_TextSelectableByMouse)) {
            if (self->m_wordSelectionEnabled && self->m_wordSelStart < 0) {
                xtc_setCursorPos(self, cursorPos,
                                 (int)XTextControlMoveMode_MoveAnchor);
                xtc_wordRangeUnder(self, cursorPos, &self->m_wordSelStart,
                                   &self->m_wordSelEnd);
                self->m_cursorPosition = self->m_wordSelEnd;
                self->m_cursorAnchor = self->m_wordSelStart;
            }
            if (self->m_blockSelStart >= 0)
                xtc_extendBlockwise(self, cursorPos);
            else if (self->m_wordSelStart >= 0)
                xtc_extendWordwise(self, cursorPos, pos.x);
            else if (!self->m_wordSelectionEnabled)
                xtc_setCursorPos(self, cursorPos,
                                 (int)XTextControlMoveMode_KeepAnchor);
        } else {
            if (self->m_dragEnabled && xtc_hasSelection(self) &&
                !self->m_cursorIsFocusIndicator &&
                cursorPos >= xtc_selectionStart(self) &&
                cursorPos <= xtc_selectionEnd(self) &&
                XTextControl_hitTest(self, &pos,
                                     (int)XTextControlHitTestAccuracy_ExactHit) >= 0) {
                self->m_mightStartDrag = true;
                return;
            }
            xtc_setCursorPos(self, cursorPos, (int)XTextControlMoveMode_MoveAnchor);
        }
    }

    if (flags & (int)XTextControlInteraction_TextEditable) {
        XTextControl_ensureCursorVisible(self);
        xtc_notifyCursorPosition(self, oldPos);
        xtc_updateCurrentCharFormat(self);
        xtc_notifySelection(self, false);
    } else {
        xtc_notifyCursorPosition(self, oldPos);
        /* Qt 的 updateCurrentCharFormatAndSelection 不看可编辑位（只读/可选
           文本的光标同样派生当前格式）⇒ 非编辑分支也派生一次。 */
        xtc_updateCurrentCharFormat(self);
        xtc_notifySelection(self, false);
    }
    xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    self->m_hadSelectionOnMousePress = xtc_hasSelection(self);
}

/**
 * @brief      鼠标移动（对标 mouseMoveEvent：linkHovered 去重发射、
 *             拖选扩展、起拖判定、preedit 起点变更提交）。
 */
static void xtc_mouseMoveEvent(XTextControl* self, XMouseEvent* e)
{
    int flags = self->m_interactionFlags;
    XPoint mousePos;
    if (!self || !e) return;
    mousePos = e->m_position;

    if (flags & (int)XTextControlInteraction_LinksAccessibleByMouse) {
        XString* anchor = XTextControl_anchorAt(self, &mousePos);
        const char* utf8 = anchor ? XString_toUtf8(anchor) : NULL;
        const char* current = self->m_highlightedAnchor;
        bool hadCurrent = current && current[0];
        bool hasNew = utf8 && utf8[0];
        bool same = (hadCurrent && hasNew) ? XStrcmp(utf8, current) == 0
                                           : (hadCurrent == hasNew);
        if (!same) {
            if (self->m_highlightedAnchor) {
                XFree_System(self->m_highlightedAnchor);
                self->m_highlightedAnchor = NULL;
            }
            if (hasNew)
                self->m_highlightedAnchor = xtc_strdupN(utf8, -1);
            xtc_emitString(self, XTextControl_linkHovered_signal,
                           hasNew ? utf8 : "");
        }
        if (anchor) XClassDelete((XClass*)anchor);
    }

    if (e->m_buttons & (int)XMouseButton_LeftButton) {
        bool editable = (flags & (int)XTextControlInteraction_TextEditable) != 0;
        int oldPos;
        int oldAnchor;
        int newCursorPos;
        if (!(self->m_mousePressed || editable || self->m_mightStartDrag ||
              self->m_wordSelStart >= 0 || self->m_blockSelStart >= 0))
            return;
        oldPos = self->m_cursorPosition;
        oldAnchor = self->m_cursorAnchor;
        if (self->m_mightStartDrag) {
            if (xtc_manhattan(&mousePos, &self->m_mousePressPos) >
                XTC_START_DRAG_DISTANCE)
                xtc_startDrag(self);
            return;
        }
        newCursorPos = XTextControl_hitTest(
            self, &mousePos, (int)XTextControlHitTestAccuracy_FuzzyHit);
        if (xtc_isPreediting(self)) {
            XPoint pressPos = self->m_mousePressPos;
            int selectionStartPos = XTextControl_hitTest(
                self, &pressPos, (int)XTextControlHitTestAccuracy_FuzzyHit);
            if (newCursorPos != selectionStartPos) {
                xtc_commitPreedit(self);
                newCursorPos = XTextControl_hitTest(
                    self, &mousePos, (int)XTextControlHitTestAccuracy_FuzzyHit);
            }
        }
        if (newCursorPos < 0) return;
        if (self->m_mousePressed && self->m_wordSelectionEnabled &&
            self->m_wordSelStart < 0) {
            xtc_wordRangeUnder(self, self->m_cursorPosition,
                               &self->m_wordSelStart, &self->m_wordSelEnd);
        }
        if (self->m_blockSelStart >= 0)
            xtc_extendBlockwise(self, newCursorPos);
        else if (self->m_wordSelStart >= 0)
            xtc_extendWordwise(self, newCursorPos, mousePos.x);
        else if (self->m_mousePressed && !xtc_isPreediting(self))
            xtc_setCursorPos(self, newCursorPos,
                             (int)XTextControlMoveMode_KeepAnchor);

        xtc_notifyCursorPosition(self, oldPos);
        xtc_notifySelection(self, true);
        xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    }
}

/**
 * @brief      鼠标释放（对标 mouseReleaseEvent：起拖取消、拖选收尾、
 *             链接激活；中键粘贴不在 release 侧——见函数体内 R-33 注释，
 *             单点在 press 侧 xtc_middleClickPaste）。
 */
static void xtc_mouseReleaseEvent(XTextControl* self, XMouseEvent* e)
{
    int flags = self->m_interactionFlags;
    XPoint pos;
    int button;
    int oldPos;
    int oldAnchor;
    if (!self || !e) return;
    pos = e->m_position;
    button = (int)e->m_button;
    oldPos = self->m_cursorPosition;
    oldAnchor = self->m_cursorAnchor;

    if (self->m_mightStartDrag && (button & (int)XMouseButton_LeftButton)) {
        self->m_mousePressed = false;
        xtc_setCursorPos(self, XTextControl_hitTest(
                                   self, &pos,
                                   (int)XTextControlHitTestAccuracy_FuzzyHit),
                         (int)XTextControlMoveMode_MoveAnchor);
        self->m_cursorAnchor = self->m_cursorPosition;
        xtc_notifySelection(self, false);
    }
    if (self->m_mousePressed) {
        self->m_mousePressed = false;
        xtc_notifySelection(self, true);
    }
    /* 根因修复（R-33）：此处旧有中键遗留粘贴分支（共享剪贴板文本再插
     * 一次），与 press 侧 xtc_middleClickPaste 的 PRIMARY 单点粘贴对同
     * 一次中键各插一次，两份文本叠加入文档。对标 Qt 6.8.3
     * QWidgetTextControlPrivate::mouseReleaseEvent——中键粘贴仅存在于
     * mousePressEvent（Selection 模式 + supportsSelection 门禁），
     * release 侧无中键分支；故删除遗留路径，保留 press 侧单路径。 */

    xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    xtc_notifyCursorPosition(self, oldPos);

    if (flags & (int)XTextControlInteraction_LinksAccessibleByMouse) {
        XString* anchor;
        const char* utf8;
        if (!(button & (int)XMouseButton_LeftButton)) {
            XEvent_ignore((XEvent*)e);
            return;
        }
        anchor = XTextControl_anchorAt(self, &pos);
        utf8 = anchor ? XString_toUtf8(anchor) : NULL;
        if (!utf8 || !utf8[0]) {
            if (anchor) XClassDelete((XClass*)anchor);
            XEvent_ignore((XEvent*)e);
            return;
        }
        if (!xtc_hasSelection(self) ||
            (self->m_anchorOnMousePress &&
             XStrcmp(utf8, self->m_anchorOnMousePress) == 0 &&
             self->m_hadSelectionOnMousePress)) {
            int anchorPos = XTextControl_hitTest(
                self, &pos, (int)XTextControlHitTestAccuracy_ExactHit);
            if (anchorPos < 0) {
                if (anchor) XClassDelete((XClass*)anchor);
                XEvent_ignore((XEvent*)e);
                return;
            }
            xtc_setCursorPos(self, anchorPos,
                             (int)XTextControlMoveMode_MoveAnchor);
            if (self->m_anchorOnMousePress) {
                XFree_System(self->m_anchorOnMousePress);
                self->m_anchorOnMousePress = NULL;
            }
            xtc_activateLinkUnderCursor(self);
        }
        if (anchor) XClassDelete((XClass*)anchor);
    }
}

/**
 * @brief      鼠标双击（对标 mouseDoubleClickEvent：词选 + 三击判定起表）。
 */
static void xtc_mouseDoubleClickEvent(XTextControl* self, XMouseEvent* e)
{
    int flags = self->m_interactionFlags;
    XPoint pos;
    int button;
    if (!self || !e) return;
    pos = e->m_position;
    button = (int)e->m_button;
    if (button == (int)XMouseButton_LeftButton &&
        (flags & (int)XTextControlInteraction_TextSelectableByMouse)) {
        int oldPos = self->m_cursorPosition;
        int oldAnchor = self->m_cursorAnchor;
        bool doEmit = false;
        self->m_mightStartDrag = false;
        xtc_commitPreedit(self);
        xtc_setCursorPos(self, XTextControl_hitTest(
                                   self, &pos,
                                   (int)XTextControlHitTestAccuracy_FuzzyHit),
                         (int)XTextControlMoveMode_MoveAnchor);
        {
            int line;
            xtc_posToLineCol(self, self->m_cursorPosition, &line, NULL);
            if (xtc_lineLen(self, line) > 0) {
                int ws = 0;
                int we = 0;
                xtc_wordRangeUnder(self, self->m_cursorPosition, &ws, &we);
                if (we > ws) {
                    self->m_cursorPosition = we;
                    self->m_cursorAnchor = ws;
                    doEmit = true;
                }
            }
        }
        xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
        self->m_cursorIsFocusIndicator = false;
        if (xtc_hasSelection(self)) {
            self->m_wordSelStart = xtc_selectionStart(self);
            self->m_wordSelEnd = xtc_selectionEnd(self);
        } else {
            self->m_wordSelStart = -1;
            self->m_wordSelEnd = -1;
        }
        self->m_tripleClickPoint = pos;
        if (self->m_tripleClickTimer != XTIMER_INVALID_ID)
            XObject_killTimer((XObject*)self, self->m_tripleClickTimer);
        self->m_tripleClickTimer = XObject_startTimer(
            (XObject*)self, XTC_TRIPLE_CLICK_MS, XTimerType_CoarseTimer);
        if (doEmit) {
            xtc_notifySelection(self, false);
            xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
        }
    } else {
        XEvent_ignore((XEvent*)e);
    }
}

/* ==================== IME（对标 inputMethodEvent / commitPreedit） ==== */

/**
 * @brief      输入法事件（对标 inputMethodEvent：提交串插入、替换区间、
 *             preedit 生命周期、组合光标与 microFocus 通知）。
 * @details    preedit 不入文档（与 Qt 一致）：组合串旁路挂载在光标处，
 *             参与命中测试/绘制；提交串经撤销跟踪写入文档。
 */
#if XINPUTMETHOD_ON
static void xtc_inputMethodEvent(XTextControl* self, XInputMethodEvent* e)
{
    int flags;
    const char* commit = NULL;
    const char* preedit = NULL;
    bool preeditChanged;
    bool isGettingInput;
    int oldCursorPos;
    int oldPreeditCursor;
    if (!self || !e) return;
    flags = self->m_interactionFlags;
    if (!((flags & (int)XTextControlInteraction_TextEditable) ||
          (flags & (int)XTextControlInteraction_TextSelectableByMouse))) {
        XEvent_ignore((XEvent*)e);
        return;
    }
    if (e->m_commitString)
        commit = XString_toUtf8(e->m_commitString);
    if (e->m_preeditString)
        preedit = XString_toUtf8(e->m_preeditString);
    {
        const char* current = self->m_preedit;
        bool hadCurrent = current && current[0];
        bool hasNew = preedit && preedit[0];
        preeditChanged = (hadCurrent && hasNew) ? XStrcmp(preedit, current) != 0
                                                : (hadCurrent != hasNew);
    }
    isGettingInput = (commit && commit[0]) || preeditChanged ||
                     e->m_replacementLength > 0;
    if (!isGettingInput && !preeditChanged) {
        XEvent_ignore((XEvent*)e);
        return;
    }

    oldCursorPos = self->m_cursorPosition;
    oldPreeditCursor = self->m_preeditCursor;

    if (isGettingInput) {
        int group = xtc_groupBegin(self);
        xtc_removeSelectedText(self, group);
        if ((commit && commit[0]) || e->m_replacementLength != 0) {
            int base = self->m_cursorPosition;
            int start = base + e->m_replacementStart;
            int len = e->m_replacementLength;
            if (start < 0) {
                len += start;
                start = 0;
            }
            if (start > xtc_documentLength(self))
                start = xtc_documentLength(self);
            if (len > 0) {
                if (start + len > xtc_documentLength(self))
                    len = xtc_documentLength(self) - start;
                if (len > 0)
                    xtc_editRemove(self, start, len, group);
            }
            if (commit && commit[0]) {
                xtc_editInsert(self, start, commit, group);
                self->m_cursorPosition = self->m_cursorAnchor =
                    start + (int)XStrlen(commit);
            }
        }
        xtc_groupEnd(self);
    }

    /* preedit 生命周期：有组合串则挂到光标处，否则收尾。 */
    if (preedit && preedit[0]) {
        if (self->m_preedit) XFree_System(self->m_preedit);
        self->m_preedit = xtc_strdupN(preedit, -1);
        self->m_preeditPos = self->m_cursorPosition;
        self->m_preeditCursor = (e->m_cursorPosition >= 0)
                                    ? e->m_cursorPosition
                                    : (int)XStrlen(preedit);
        self->m_hideCursor = false;
        /* 组合串计入布局（IME 预编辑参与折行）：失效缓存并同步内容
           高度（组合串可能增减可视行数，对标 Qt preeditArea 布局）。 */
        {
            int oldHeight = xtc_contentHeight(self);
            xtc_invalidateLayout(self);
            {
                int newHeight = xtc_contentHeight(self);
                if (newHeight != oldHeight) {
                    XSize size = XTextControl_size(self);
                    xtc_emitSize(self,
                                 XTextControl_documentSizeChanged_signal,
                                 &size);
                }
            }
        }
    } else {
        xtc_clearPreeditState(self);
    }

    xtc_repaintCursor(self);
    xtc_notifyCursorPosition(self, oldCursorPos);
    if (oldPreeditCursor != self->m_preeditCursor)
        xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
    XEvent_accept((XEvent*)e);
}
#endif /* XINPUTMETHOD_ON */

/* ==================== 拖放（对标 dragEnter/Move/Leave/Drop） ==== */

#if XWINDOWEVENT_ON
/**
 * @brief      拖放事件路由（对标 Private::dragEnterEvent / dragMoveEvent /
 *             dragLeaveEvent / dropEvent 的平铺承载）。
 */
static void xtc_dropEventRoute(XTextControl* self, XDropEvent* e)
{
    int type;
    const char* data = NULL;
    if (!self || !e) return;
    type = XEvent_type((XEvent*)e);
    if (e->m_data)
        data = XString_toUtf8(e->m_data);
    if (!(self->m_interactionFlags &
          (int)XTextControlInteraction_TextEditable) ||
        !XTextControl_canInsertFromMimeData(self, data)) {
        XEvent_ignore((XEvent*)e);
        return;
    }
    switch (type) {
    case XEVENT_TYPE_DRAG_ENTER:
        self->m_dndFeedbackPos = -1;
        XEvent_accept((XEvent*)e);
        break;
    case XEVENT_TYPE_DRAG_MOVE: {
        XPoint pos = XDropEvent_position(e);
        int cursorPos = XTextControl_hitTest(
            self, &pos, (int)XTextControlHitTestAccuracy_FuzzyHit);
        if (cursorPos >= 0) {
            XRect r;
            if (self->m_dndFeedbackPos >= 0) {
                r = XTextControl_cursorRectAt(self, self->m_dndFeedbackPos);
                xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
            }
            self->m_dndFeedbackPos = cursorPos;
            r = XTextControl_cursorRectAt(self, cursorPos);
            xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
        }
        XEvent_accept((XEvent*)e);
        break;
    }
    case XEVENT_TYPE_DRAG_LEAVE: {
        XRect r;
        if (self->m_dndFeedbackPos >= 0) {
            r = XTextControl_cursorRectAt(self, self->m_dndFeedbackPos);
            xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
        }
        self->m_dndFeedbackPos = -1;
        break;
    }
    case XEVENT_TYPE_DROP: {
        XPoint pos = XDropEvent_position(e);
        int dropPos = XTextControl_cursorForPosition(self, &pos);
        int group;
        self->m_dndFeedbackPos = -1;
        group = xtc_groupBegin(self);
        /* 自发起移动放置：先删源选区（对标 MoveAction && source == self）。 */
        if ((e->m_dropAction == (int)XDropAction_MoveAction) &&
            self->m_dragInProgress)
            xtc_removeSelectedText(self, group);
        self->m_dragInProgress = false;
        xtc_setCursorPos(self, dropPos, (int)XTextControlMoveMode_MoveAnchor);
        XTextControl_insertFromMimeData(self, data);
        xtc_groupEnd(self);
        XTextControl_ensureCursorVisible(self);
        XEvent_accept((XEvent*)e);
        break;
    }
    default:
        break;
    }
}
#endif /* XWINDOWEVENT_ON */

/* ==================== 焦点 / 定时器（对标 focusEvent / timerEvent） ==== */

#if XWINDOWEVENT_ON
/**
 * @brief      焦点事件（对标 focusEvent：光标可见性、焦点指示选区清理）。
 */
static void xtc_focusEvent(XTextControl* self, XFocusEvent* e)
{
    XRect selRect;
    if (!self || !e) return;
    selRect = XTextControl_selectionRect(self);
    xtc_emitRect(self, XTextControl_updateRequest_signal, &selRect);
    if (XFocusEvent_gotFocus(e)) {
        self->m_cursorOn =
            (self->m_interactionFlags &
             ((int)XTextControlInteraction_TextSelectableByKeyboard |
              (int)XTextControlInteraction_TextEditable)) != 0;
        if (self->m_interactionFlags &
            (int)XTextControlInteraction_TextEditable)
            xtc_setCursorVisible(self, true);
    } else {
        xtc_setCursorVisible(self, false);
        self->m_cursorOn = false;
        if (self->m_cursorIsFocusIndicator &&
            XFocusEvent_reason(e) != XFocusReason_ActiveWindow &&
            XFocusEvent_reason(e) != XFocusReason_Popup &&
            xtc_hasSelection(self)) {
            self->m_cursorAnchor = self->m_cursorPosition;
        }
    }
    self->m_hasFocus = XFocusEvent_gotFocus(e);
}
#endif /* XWINDOWEVENT_ON */

/**
 * @brief      定时器事件（对标 timerEvent：光标闪烁 + 三击判定截止）。
 */
static void VXTextControl_timerEvent(XObject* object, XTimerEvent* event)
{
    XTextControl* self = (XTextControl*)object;
    if (!self || !event) return;
    if (XTimerEvent_timerId(event) == self->m_cursorBlinkTimer) {
        self->m_cursorOn = !self->m_cursorOn;
        xtc_repaintCursor(self);
        XEvent_accept((XEvent*)event);
        return;
    }
    if (XTimerEvent_timerId(event) == self->m_tripleClickTimer) {
        XObject_killTimer((XObject*)self, self->m_tripleClickTimer);
        self->m_tripleClickTimer = XTIMER_INVALID_ID;
        XEvent_accept((XEvent*)event);
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))(object, event);
}

/** @brief QObject::event 透传（对标 QWidgetTextControl::event）。
 * @details 必须经 XClass_Parent 调父类（XObject）实现——XObject_event_base
 *          会重新取最派生类虚槽（即本函数），构成无限递归栈溢出
 *          （进入编辑启动光标闪烁定时器，首个定时器事件即引爆，
 *          2026-09-19 多行编辑页实机复现）。 */
static bool VXTextControl_objectEvent(XObject* object, XEvent* event)
{
    return XClass_Parent(XObject, EXObject_Event,
                         bool (*)(XObject*, XEvent*))(object, event);
}

/* ==================== HTML 子集解析（对标 mightBeRichText / HTML 承载） ==== */

/** @brief Qt mightBeRichText 的平铺近似：首个非空白字符为 '<'。 */
static bool xtc_mightBeRichText(const char* text)
{
    int i = 0;
    if (!text) return false;
    while (text[i] == ' ' || text[i] == '\t' || text[i] == '\r' || text[i] == '\n')
        ++i;
    return text[i] == '<';
}

/** @brief HTML 转义（toHtml 承载）。 */
static char* xtc_escapeHtml(const char* src, int len)
{
    char* out = (char*)XMalloc_System((size_t)len * 6 + 1);
    int i = 0;
    int o = 0;
    if (!out) return NULL;
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '&') {
            XMemcpy(out + o, "&amp;", 5);
            o += 5;
        } else if (c == '<') {
            XMemcpy(out + o, "&lt;", 4);
            o += 4;
        } else if (c == '>') {
            XMemcpy(out + o, "&gt;", 4);
            o += 4;
        } else if (c == '"') {
            XMemcpy(out + o, "&quot;", 6);
            o += 6;
        } else {
            out[o++] = (char)c;
        }
        ++i;
    }
    out[o] = '\0';
    return out;
}

/** @brief 实体解码：输出一个字节，返回消耗的输入字节数（0 = 未识别）。 */
static int xtc_decodeEntity(const char* src, char* out)
{
    if (src[0] != '&') return 0;
    if (XStrncmp(src, "&amp;", 5) == 0) { out[0] = '&'; return 5; }
    if (XStrncmp(src, "&lt;", 4) == 0) { out[0] = '<'; return 4; }
    if (XStrncmp(src, "&gt;", 4) == 0) { out[0] = '>'; return 4; }
    if (XStrncmp(src, "&quot;", 6) == 0) { out[0] = '"'; return 6; }
    if (XStrncmp(src, "&apos;", 6) == 0) { out[0] = '\''; return 6; }
    if (XStrncmp(src, "&nbsp;", 6) == 0) { out[0] = ' '; return 6; }
    return 0;
}

/** @brief HTML 解析锚点登记回调上下文（区间随 base 平移登记）。 */
typedef struct XtcAnchorCollect
{
    XTextControl* self;
    int base;
} XtcAnchorCollect;

/** @brief 锚点登记回调。 */
static void xtc_anchorCollectToControl(void* ud, int start, int end,
                                       const char* href)
{
    XtcAnchorCollect* ctx = (XtcAnchorCollect*)ud;
    xtc_addAnchor(ctx->self, ctx->base + start, ctx->base + end, href);
}

/**
 * @brief      HTML 子集解析为纯文本并回收锚点（对标 QTextDocumentFragment::
 *             fromHtml 的平铺近似）。
 * @details    支持：<br>（换行）、<p>/</p>/<div>/</div>/<li>/</li>（段落
 *             边界换行）、<a href="...">...</a>（经 collect 回调登记相对
 *             区间）、常用实体；其余标签剥离、注释整体跳过。
 * @param      collect 锚点回收回调；NULL 时忽略锚点。
 */
static char* xtc_parseHtmlSubset(const char* html,
                                 void (*collect)(void* ud, int start, int end,
                                                 const char* href),
                                 void* ud)
{
    size_t cap;
    char* out;
    int o = 0;
    int i = 0;
    int anchorStart = -1;
    char* pendingHref = NULL;
    cap = (XStrlen(html) + 1) * 2 + 16;
    out = (char*)XMalloc_System(cap);
    if (!out) return NULL;
    if (!html) {
        out[0] = '\0';
        return out;
    }
#define XTC_HTML_GROW()                                              \
    do {                                                             \
        char* grown_ = (char*)XRealloc_System(out, cap * 2);         \
        if (!grown_) {                                               \
            out[o] = '\0';                                           \
            if (pendingHref) XFree_System(pendingHref);              \
            return out;                                              \
        }                                                            \
        out = grown_;                                                \
        cap *= 2;                                                    \
    } while (0)
    while (html[i] != '\0') {
        if (html[i] == '<') {
            const char* close = XStrchr(html + i, '>');
            int tagLen;
            if (!close) break;
            tagLen = (int)(close - (html + i)) + 1;
            /* 注释整体跳过。 */
            if (XStrncmp(html + i, "<!--", 4) == 0) {
                const char* commentEnd = XStrstr(html + i, "-->");
                if (!commentEnd) break;
                i = (int)(commentEnd - html) + 3;
                continue;
            }
            if (XStrncmp(html + i, "<a ", 3) == 0 ||
                XStrncmp(html + i, "<a>", 3) == 0) {
                const char* href = XStrstr(html + i, "href");
                anchorStart = o;
                if (pendingHref) {
                    XFree_System(pendingHref);
                    pendingHref = NULL;
                }
                if (href) {
                    const char* eq = XStrchr(href, '=');
                    if (eq) {
                        char quote = eq[1];
                        const char* vstart = NULL;
                        const char* vend = NULL;
                        if (quote == '"' || quote == '\'') {
                            vstart = eq + 2;
                            vend = XStrchr(vstart, quote);
                        } else {
                            vstart = eq + 1;
                            vend = vstart;
                            while (*vend && *vend != ' ' && *vend != '>')
                                ++vend;
                        }
                        if (vstart && vend && vend > vstart)
                            pendingHref =
                                xtc_strdupN(vstart, (int)(vend - vstart));
                    }
                }
            } else if (XStrncmp(html + i, "</a", 3) == 0) {
                if (anchorStart >= 0 && o > anchorStart && collect)
                    collect(ud, anchorStart, o, pendingHref);
                anchorStart = -1;
                if (pendingHref) {
                    XFree_System(pendingHref);
                    pendingHref = NULL;
                }
            } else if (XStrncmp(html + i, "<br", 3) == 0) {
                if (o + 8 >= (int)cap) XTC_HTML_GROW();
                out[o++] = '\n';
            } else if (XStrncmp(html + i, "<p", 2) == 0 ||
                       XStrncmp(html + i, "</p", 3) == 0 ||
                       XStrncmp(html + i, "<div", 4) == 0 ||
                       XStrncmp(html + i, "</div", 5) == 0 ||
                       XStrncmp(html + i, "<li", 3) == 0 ||
                       XStrncmp(html + i, "</li", 4) == 0) {
                if (o > 0 && out[o - 1] != '\n') {
                    if (o + 8 >= (int)cap) XTC_HTML_GROW();
                    out[o++] = '\n';
                }
            }
            i += tagLen;
            continue;
        }
        if (html[i] == '&') {
            char decoded = 0;
            int used = xtc_decodeEntity(html + i, &decoded);
            if (used > 0) {
                if (o + 8 >= (int)cap) XTC_HTML_GROW();
                out[o++] = decoded;
                i += used;
                continue;
            }
        }
        if (o + 8 >= (int)cap) XTC_HTML_GROW();
        out[o++] = html[i];
        ++i;
    }
    out[o] = '\0';
    if (pendingHref) XFree_System(pendingHref);
    return out;
#undef XTC_HTML_GROW
}

/* ==================== 公共 API：命中测试 / 几何 ==================== */

int XTextControl_hitTest(const XTextControl* self, const XPoint* point,
                         int accuracy)
{
    XFont font;
    int row;
    int line;
    char* heap = NULL;
    const char* text;
    int base;
    int to;
    int off;
    int x;
    int rowNatural;
    const XTextControlVisualRow* vr;
    if (!self || !point || self->m_lineCount <= 0) return -1;
    xtc_ensureLayout((XTextControl*)self);
    if (self->m_visualCount <= 0) return -1;
    /* 对标 Qt hitTest：y 反查可视行（软换行行；SP-02B 逐行行盒可不同高，
       按行顶 y 二分而非固定行高整除），x 反查行内列。 */
    row = xtc_rowAtY(self, point->y);
    if (row < 0) row = 0;
    if (row >= self->m_visualCount) row = self->m_visualCount - 1;
    vr = &self->m_visualRows[row];
    line = vr->line;
    base = vr->start;
    to = vr->start + vr->len;
    text = xtc_visualLineText(self, line, &heap);
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    /* justify 分摊上下文（P0-26）：与 draw/cursorRectAt 同一 ctx。 */
    {
        XtcRowJustify jc = xtc_rowJustifyOf(self, vr, row, text);
        int gapIdx = 0;
        /* 对齐：把点击 x 换到行文本坐标（与 draw 的行起笔偏移互逆）。 */
        x = point->x - xtc_rowAlignOffset(self, vr);
        off = base;
        if (x > 0 && to > base) {
            while (off < to) {
                int seq = XTextUtf8_seqLen(text + off, to - off);
                int w = xtc_rowMeasureGlyph(self, line, &font, text, off, to);
                int gap = 0;
                /* 词距分摊：空白字胞吃进该空隙加分（justification 并入
                   空白字形 advance，与绘制推进同一口径）。 */
                if (jc.active && off < jc.justifyEnd &&
                    xtc_isSpaceByte(text[off])) {
                    gap = xtc_justifyGapAmount(&jc, gapIdx);
                    ++gapIdx;
                }
                if (x < w + gap) break;
                x -= w + gap;
                off += seq;
            }
        }
        /* SP-02：行自然宽按格式覆盖段重算（与上面逐码点 advance 同源），
           供精确命中的右边界使用；必须在释放 preedit 视觉缓冲之前取。 */
        rowNatural = xtc_rowMeasureRange(self, line, &font, text, vr->start,
                                          vr->start + vr->len);
        if (heap) XFree_System(heap);
        /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
        if (accuracy == (int)XTextControlHitTestAccuracy_ExactHit) {
            /* 精确命中：须落在文本区（[0, 行渲染宽]），空行仅 x<=0。
               justify 行渲染宽 = 自然行宽 + 分摊总量（Qt 命中同样接受
               撑宽后的 x：qtextlayout.cpp:3116 line.justified && x <
               line.width）。 */
            int rowSpan = rowNatural;
            if (jc.active)
                rowSpan += xtc_justifyExtraAtCol(&jc, text, vr->start,
                                                 vr->start + vr->len);
            if (vr->len > 0) {
                if (x < 0 || x > rowSpan) return -1;
            } else if (x > 0) {
                return -1;
            }
        }
    }
    {
        int vcol = off;
        int docCol = xtc_visualColToDocCol(self, line, vcol);
        return xtc_lineColToPos(self, line, docCol);
    }
}

XRect XTextControl_blockBoundingRect(const XTextControl* self, int line)
{
    XRect r;
    int width;
    int row;
    int rowEnd;
    int rowsInBlock;
    if (!self || line < 0 || line >= self->m_lineCount) {
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    xtc_ensureLayout((XTextControl*)self);
    /* 对标 Qt blockBoundingRect：条带覆盖该块全部可视行（软换行计入）。 */
    row = xtc_rowLowerBound(self, line);
    rowEnd = row;
    while (rowEnd < self->m_visualCount &&
           self->m_visualRows[rowEnd].line == line)
        ++rowEnd;
    rowsInBlock = rowEnd - row;
    if (rowsInBlock < 1) rowsInBlock = 1;
    width = self->m_textWidth;
    /* [SP-02B] 条带高度 = 块内逐可视行行高之和（行盒随段字号增高）。 */
    {
        int y0 = xtc_rowYOf(self, row);
        int y1 = rowEnd > row
                     ? xtc_rowYOf(self, rowEnd - 1) +
                           xtc_rowHeightOf(self, rowEnd - 1)
                     : y0 + xtc_rowHeightOf(self, row);
        XRect_init(&r, 0, y0, width > 0 ? width : 0x7FFFFFF0, y1 - y0);
    }
    return r;
}

XRect XTextControl_cursorRectAt(const XTextControl* self, int position)
{
    XRect r;
    XFont font;
    int line;
    int col;
    const char* text;
    int lineLen;
    int visualCol;
    int x;
    int row;
    char* heap = NULL;
    const char* vtext;
    const XTextControlVisualRow* vr;
    if (!self) {
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    if (position < 0) position = 0;
    if (position > xtc_documentLength(self))
        position = xtc_documentLength(self);
    xtc_posToLineCol(self, position, &line, &col);
    text = xtc_lineText(self, line);
    lineLen = xtc_lineLen(self, line);
    /* rectForPosition 的 preedit 调整：插入点光标映射进组合区
       （relativePos == preeditPos → += preeditCursor）。 */
    {
        int pLine;
        int pCol;
        if (xtc_preeditLineCol(self, &pLine, &pCol) && pLine == line &&
            position == self->m_preeditPos)
            visualCol = pCol + self->m_preeditCursor;
        else
            visualCol = xtc_docColToVisualCol(self, line, col);
    }
    xtc_ensureLayout((XTextControl*)self);
    if (self->m_visualCount <= 0 || !self->m_visualRows) {
        /* 布局兜底（重建失败等）：退回逻辑行条带。 */
        XRect_init(&r, 0, line * self->m_lineHeight,
                   self->m_cursorWidth > 0 ? self->m_cursorWidth : 1,
                   self->m_lineHeight);
        return r;
    }
    row = xtc_rowLowerBound(self, line);
    while (row + 1 < self->m_visualCount &&
           self->m_visualRows[row].line == line &&
           visualCol > self->m_visualRows[row].start +
                           self->m_visualRows[row].len)
        ++row;
    if (row >= self->m_visualCount) row = self->m_visualCount > 0
                                              ? self->m_visualCount - 1 : 0;
    /* 软断点歧义：Home 边沿把行首字节渲染到下一可视行行首
       （与 posToVisualRowCol 同一归属规则）。 */
    if (position == self->m_cursorPosition && self->m_cursorAtRowStart &&
        row + 1 < self->m_visualCount &&
        visualCol == self->m_visualRows[row].start +
                         self->m_visualRows[row].len &&
        visualCol < xtc_visualLineLen(self, line))
        ++row;
    vr = &self->m_visualRows[row];
    vtext = xtc_visualLineText(self, line, &heap);
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    /* X 按可视行内偏移度量（软换行行 X 归零，对标 Qt 行内光标 X）；
       行起笔对齐偏移 + justify 词距分摊走 xtc_rowColX（P0-26，与
       draw/hitTest/选区同一几何源）。 */
    x = xtc_rowColX(self, vr, row, &font, vtext,
                    visualCol < vr->start ? vr->start : visualCol);
    if (self->m_overwriteMode && col < lineLen) {
        int adv = xtc_rowMeasureDocGlyph(self, line, col, &font, text);
        /* justify 行：覆盖字胞为分摊空白时吃进该空隙分摊量（撑宽后的
           空白 advance，与绘制推进同源；经可视列定位，preedit splice
           行同一几何）。对齐按所属逻辑行取（provider 优先）。 */
        if (xtc_lineAlignmentOf(self, line) &
            (int)XTextControlAlign_Justify) {
            XtcRowJustify jc = xtc_rowJustifyOf(self, vr, row, vtext);
            if (jc.active) {
                int vcol = xtc_docColToVisualCol(self, line, col);
                if (vcol >= vr->start && vcol < jc.justifyEnd &&
                    xtc_isSpaceByte(vtext[vcol]))
                    adv += xtc_justifyGapAmount(
                        &jc, xtc_justifyGapsBefore(&jc, vtext, vr->start,
                                                   vcol));
            }
        }
        x += adv;
    }
    if (heap) XFree_System(heap);
    /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
    /* [SP-02B] 光标条带取所在可视行行盒（大字号段行高更大，光标随之）。 */
    XRect_init(&r, x, xtc_rowYOf(self, row),
               self->m_cursorWidth > 0 ? self->m_cursorWidth : 1,
               xtc_rowHeightOf(self, row));
    return r;
}

XRect XTextControl_cursorRect(const XTextControl* self)
{
    XRect r;
    if (!self) {
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    return XTextControl_cursorRectAt(self, self->m_cursorPosition);
}

XRect XTextControl_selectionRect(const XTextControl* self)
{
    if (!self) {
        XRect r;
        XRect_init(&r, 0, 0, 0, 0);
        return r;
    }
    return xtc_selectionRectImpl(self, self->m_cursorPosition,
                                 self->m_cursorAnchor);
}

XRect XTextControl_selectionRectAt(const XTextControl* self, int position,
                                   int anchor)
{
    return xtc_selectionRectImpl(self, position, anchor);
}

int XTextControl_cursorForPosition(const XTextControl* self, const XPoint* pos)
{
    return XTextControl_hitTest(self, pos,
                                (int)XTextControlHitTestAccuracy_FuzzyHit);
}

/* ==================== 公共 API：绘制（对标 drawContents） ==================== */

/** @brief 递增有序边界数组插入（去重；容量满时忽略）。 */
static void xtc_boundsAdd(int* bounds, int* count, int value)
{
    int i;
    int j;
    if (*count >= XTC_MAX_DRAW_BOUNDS) return;
    for (i = 0; i < *count; ++i) {
        if (bounds[i] == value) return;
        if (bounds[i] > value) break;
    }
    for (j = *count; j > i; --j)
        bounds[j] = bounds[j - 1];
    bounds[i] = value;
    ++(*count);
}

/** @brief 绘制一段文本（逐码点输出；返回结束 X）。
 *  @param self  控制器（取格式覆盖段；NULL 时等效无覆盖）。
 *  @param line  该段所属逻辑行（覆盖段的文档位置↔视觉字节换算用）。
 *  @param suppressFg true=本段颜色由上层语义色决定（选区前景/链接色），
 *         段前景色不覆盖——对齐 Qt prepareFormat 里 selection.format
 *         在片段格式**之后** merge（qtextlayout.cpp:2723-2730）
 *         ⇒ 选区前景优先于字符格式前景。
 *  @param jc  justify 分摊上下文（P0-26；inactive 时无加分）。
 *  @param gapBase 进段前已越过的可分摊空隙数（跨段累计，由调用方传入
 *         并在段后用 xtc_justifyGapsBefore 续算——分段边界不重置分摊）。
 *  @details  SP-02/SP-02B：段内按编辑态格式覆盖段切换绘制字体（族/号/
 *           字重/斜体/下划线/删除线/上划线）与段级前景色——切换点
 *           只在覆盖段边界发生一次（同段逐码点复用同一字体，避免逐字构造
 *           字体）；度量与绘制都用当前字体（x/xEnd 同源）。无覆盖时与改前
 *           逐字节一致（新属性全未设 ⇒ 走原单字体/原色/原下划线路径）。
 *           [B6 2026-12-07] 删除线/上划线按段字体标志补画 1px 线，y 位置
 *           与框架 drawText 的装饰线同源（XPainter.c 的
 *           painterDrawStrikeOverline：删除线 baseline-ascent/2、上划线
 *           baseline-ascent），Qt 同口径为 ascent/3 与 ascent+1
 *           （qtextlayout.cpp:2848-2854）——本库取自身既有公式保持一致。
 *           段背景色在行首铺底（1b 段）完成，不在此逐字派发。 */
static int xtc_drawRun(XTextControl* self, XPainter* painter, int line,
                       const XFont* font, const char* text,
                       int from, int to, int x, int baseline, uint32_t color,
                       bool suppressFg, const XtcRowJustify* jc, int gapBase)
{
    int off = from;
    int cx = x;
    int len = (int)XStrlen(text);
    int gapIdx = gapBase;
    const XFont* useFont = font;
#if XTEXTDOCUMENT_ON
    const XTextControlFormatSpan* curSpan = NULL;
    XFont segFont;
    bool segOwned = false;
    bool haveCur = false;
    bool useUnderline = false;
    bool useStrikeOut = false;
    bool useOverline = false;
    uint32_t useColor = color;
    int segAscent = 0;
#else
    (void)self;
    (void)line;
    (void)suppressFg;
#endif
    if (from < 0) from = 0;
    if (to > len) to = len;
    while (off < to) {
        int seq;
        int w;
#if XTEXTDOCUMENT_ON
        const XTextControlFormatSpan* s = xtc_formatSpanAt(
            self, xtc_formatDocPosForVisualByte(self, line, off));
        if (!haveCur || s != curSpan) {
            if (segOwned) {
                XClassDeinit((XClass*)&segFont);
                segOwned = false;
            }
            if (s) {
                xtc_formatFontFromSpan(self, s, &segFont);
                segOwned = true;
                useFont = &segFont;
            } else {
                useFont = font;
            }
            /* [SP-02B] 下划线按段字体标志画（XFont_underline 含显式开；
               drawGlyph 不渲染装饰线，故与文字推进同源补画 1px 线）。
               [B6] 删除线/上划线同源按字体标志补画。 */
            useUnderline = XFont_underline(useFont);
            useStrikeOut = XFont_strikeOut(useFont);
            useOverline = XFont_overline(useFont);
            /* [B6] 段前景色：未设 / 上层语义色接管时沿用入参 color。 */
            useColor = (s && s->foregroundSet && !suppressFg) ? s->foreground
                                                              : color;
            segAscent = XPainter_textAscent(useFont);
            XPainter_setFont(painter, useFont);
            curSpan = s;
            haveCur = true;
        }
#endif
        seq = XTextUtf8_seqLen(text + off, to - off);
        w = XPainter_textWidthRange(useFont, text, off, off + seq);
        if (w < 0) w = 0;
#if XTEXTDOCUMENT_ON
        {
            int gx = cx;
            XPainter_drawGlyph(painter, cx, baseline, text + off, useColor);
            if (useUnderline && w > 0) {
                XRect ul;
                XRect_init(&ul, gx, baseline + 2, w, 1);
                XPainter_fillRect(painter, &ul, useColor);
            }
            /* [B6] 删除线（baseline-ascent/2）与上划线（baseline-ascent）：
               y 公式与 XPainter.c painterDrawStrikeOverline 同源（框架
               drawText 的装饰线口径），线宽=本字胞步进。 */
            if (useStrikeOut && w > 0) {
                XRect sl;
                XRect_init(&sl, gx, baseline - segAscent / 2, w, 1);
                XPainter_fillRect(painter, &sl, useColor);
            }
            if (useOverline && w > 0) {
                XRect ol;
                XRect_init(&ol, gx, baseline - segAscent, w, 1);
                XPainter_fillRect(painter, &ol, useColor);
            }
        }
#else
        XPainter_drawGlyph(painter, cx, baseline, text + off, color);
#endif
        cx += w;
        /* 词距分摊（P0-26）：空白字胞吃进该空隙加分——justification
           并入空白字形 advance（Qt 6.8 qtextlayout.cpp:2511-2519
           pos.rx() += advances[i] + justification，与光标/命中同源）；
           空白集=xtc_isSpaceByte（Qt QChar::isSpace 归 Space 分摊点）。 */
        if (jc && jc->active && off < jc->justifyEnd &&
            xtc_isSpaceByte(text[off]))
            cx += xtc_justifyGapAmount(jc, gapIdx++);
        off += seq > 0 ? seq : 1;
    }
#if XTEXTDOCUMENT_ON
    if (segOwned) XClassDeinit((XClass*)&segFont);
    /* 恢复基字体：行 save/restore 与后续段（光标/下划线等）按基字体口径。 */
    if (haveCur) XPainter_setFont(painter, font);
#endif
    return cx;
}

/**
 * @brief      绘制列表项标记（编辑态块缩进的可见面；对标 Qt drawListItem）。
 * @details    [B2 2026-12-12] Qt 的 QTextEdit 编辑态按文档排版绘制：
 *             drawList 在首行正文左侧画标记（qtextdocumentlayout.cpp:
 *             2059 调 drawListItem、:2098-2234 实现）——无序标记尺寸 =
 *             行距/3（:2147-2148），右缘贴「正文左缘 − 一个空格宽 −
 *             标记宽」（:2158-2162 xoff），垂直在行内居中；有序标记 =
 *             QTextList::itemText 实测宽（:2139-2142）按首行基线绘制
 *             （:2210-2214）。
 *             本函数只在**首可视行**绘制一次（Qt 取 layout lineAt(0)），
 *             纯文本/无标记行 provider 返回全 0 ⇒ 不落任何像素。
 * @param      self 目标控件；NULL 无操作。
 * @param      painter 活动画刷；NULL 无操作。
 * @param      row 当前可视行；NULL 无操作。
 * @param      rowIndex 可视行下标（判是否首可视行）。
 * @param      rowTop 行顶 y（内容坐标）。
 * @param      rowH 行高。
 * @param      alignX 行起笔 x（已含块缩进与对齐余量）。
 * @param      textColor 正文色（标记同色，Qt 用块字符格式前景/调色板
 *             Text）。
 * @return     无返回值。
 */
static void xtc_drawBlockMarker(const XTextControl* self, XPainter* painter,
                                const XTextControlVisualRow* row,
                                int rowIndex, int rowTop, int rowH,
                                int alignX, uint32_t textColor)
{
    XTextControlBlockVisual v;
    XFont font;
    int mkW;
    int x;
    if (!self || !painter || !row || rowIndex < 0) return;
    /* 同一逻辑行只在首可视行画一次（Qt drawListItem 只取 lineAt(0)）。 */
    if (rowIndex > 0 && self->m_visualRows &&
        self->m_visualRows[rowIndex - 1].line == row->line)
        return;
    xtc_blockVisualOf(self, row->line, &v);
    if (!v.markerText[0] && v.bulletStyle == 0) return;
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    if (v.markerText[0]) {
        mkW = XPainter_textWidthRange(&font, v.markerText, 0,
                                      (int)XStrlen(v.markerText));
    } else {
        mkW = self->m_lineHeight / 3; /* Qt：lineSpacing()/3（:2147-2148）。 */
        if (mkW < 3) mkW = 3;
    }
    /* 右缘贴正文左缘前一个空格（Qt xoff ", -spaceW,-markerW"，:2158-2162）；
       空格实测宽为 0 的位图档退化为紧贴。 */
    x = alignX - XPainter_textWidthRange(&font, " ", 0, 1) - mkW;
    if (x < 0) x = 0;
    XPainter_save(painter);
    if (v.markerText[0]) {
        /* 有序标记：按首行基线绘制（Qt :2210-2214 用 QTextLayout 画
           itemText，基线即正文行基线）。 */
        XPainter_setFont(painter, &font);
        XPainter_drawText(painter, x, rowTop + xtc_rowAscentOf(self, rowIndex),
                          v.markerText, textColor);
        XPainter_restore(painter);
        return;
    }
    {
        XRect b;
        int by = rowTop + (rowH - mkW) / 2; /* 行内垂直居中（Qt :2161）。 */
        XRect_init(&b, x, by, mkW, mkW);
        if (v.bulletStyle == 3) {
            /* ListSquare：实心方块（Qt :2217-2219 fillRect）。 */
            XPainter_fillRect(painter, &b, textColor);
        } else {
#if XPAINTER_BRUSH_ON
            /* Disc 填充、Circle 只描边（QBrush::NoBrush 语义）。 */
            if (v.bulletStyle == 1)
                XPainter_setBrush(painter, textColor);
            else
                XPainter_setBrush_2(painter, XPainterBrushStyle_NoBrush);
#endif /* XPAINTER_BRUSH_ON */
            XPainter_setPen(painter, textColor);
            XPainter_drawEllipse(painter, &b);
#if XPAINTER_BRUSH_ON
            XPainter_setBrush_2(painter, XPainterBrushStyle_NoBrush);
#endif /* XPAINTER_BRUSH_ON */
        }
    }
    XPainter_restore(painter);
}

/**
 * @brief      绘制入口（对标 drawContents → layout draw + PaintContext）。
 * @details    逐可视行渲染（软换行后一行逻辑行折为多可视行，对标
 *             QTextLayout 逐 Line 绘制）：组合行先把 preedit splice 进
 *             视觉缓冲；随后收集分段边界（选区边缘/锚点边缘/preedit
 *             边缘/行端），逐段两色文本 + 选区高亮 + 锚点下划线
 *             （Link 色）+ IME 组合下划线；每行裁剪到"文本区 ∩ 行带"
 *             （任何模式下文本绝不越出边框，视觉兜底）；末尾按 blink
 *             态绘制光标与拖放反馈光标。
 */
void XTextControl_draw(XTextControl* self, XPainter* painter, const XRect* rect)
{
    XFont font;
    uint32_t textColor;
    uint32_t highlight;
    uint32_t highlightedText;
    uint32_t linkColor;
    int firstRow;
    int lastRow;
    int selStart;
    int selEnd;
    int r;
    char* heap = NULL;
    int builtLine = -1;
    const char* builtText = NULL;
    if (!self || !painter || !XPainter_isActive(painter)) return;
    XPainter_save(painter);
#if XPAINTER_CLIP_ON
    if (rect && rect->width > 0 && rect->height > 0)
        XPainter_setClipRect(painter, rect, XPainterClipOperation_IntersectClip);
#endif /* XPAINTER_CLIP_ON */
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    XPainter_setFont(painter, &font);
#if XPALETTE_ON
    textColor = xtc_paletteColor(self, XPaletteColorRole_Text);
    if (!textColor) textColor = 0xFF000000u;
    highlight = xtc_paletteColor(self, XPaletteColorRole_Highlight);
    if (!highlight) highlight = 0xFF308CC6u;
    highlightedText = xtc_paletteColor(self, XPaletteColorRole_HighlightedText);
    if (!highlightedText) highlightedText = 0xFFFFFFFFu;
    linkColor = xtc_paletteColor(self, XPaletteColorRole_Link);
    if (!linkColor) linkColor = 0xFF0000FFu;
#else
    /* 调色板子系统裁剪：直接取活动路径的常量回退值（与上方 if(!x)
       兜底同口径）。 */
    textColor = 0xFF000000u;
    highlight = 0xFF308CC6u;
    highlightedText = 0xFFFFFFFFu;
    linkColor = 0xFF0000FFu;
#endif /* XPALETTE_ON */
    /* 文本色覆盖（XTextEdit::setTextColor 下发，P0-24）：只改「正文色」，
       组合下划线与光标同源跟随；选区前景（HighlightedText）与链接
       （Link）是语义色，保持调色板口径（Qt 同）。 */
    if (self->m_textColorOverride) textColor = self->m_textColorOverride;

    selStart = 0;
    selEnd = 0;
    if (xtc_hasSelection(self)) {
        selStart = xtc_selectionStart(self);
        selEnd = xtc_selectionEnd(self);
    }

    firstRow = 0;
    lastRow = xtc_visualCountOf(self) - 1;
    if (rect) {
        /* [SP-02B] 行盒逐行不同高 ⇒ 可见行区间按行顶 y 二分反查。 */
        firstRow = xtc_rowAtY(self, rect->y);
        lastRow = xtc_rowAtY(self, rect->y + rect->height);
        if (firstRow < 0) firstRow = 0;
        if (firstRow > lastRow) firstRow = lastRow;
        if (lastRow >= self->m_visualCount) lastRow = self->m_visualCount - 1;
    }

    for (r = firstRow; r <= lastRow && r >= 0 && r < self->m_visualCount; ++r) {
        const XTextControlVisualRow* row = &self->m_visualRows[r];
        int i = row->line;
        int rowStart = row->start;
        int rowEnd = row->start + row->len;
        int rowTop = xtc_rowYOf(self, r);
        int rowH = xtc_rowHeightOf(self, r);
        int baseline = rowTop + xtc_rowAscentOf(self, r);
        int pLine = -1;
        int pCol = -1;
        bool isPreeditLine = xtc_preeditLineCol(self, &pLine, &pCol) &&
                             pLine == i;
        int preLen = isPreeditLine ? xtc_preeditLen(self) : 0;
        const char* text;
        int lineStart = xtc_lineColToPos(self, i, 0);
        int lineEnd = lineStart + xtc_lineLen(self, i);
        int selVs = -1;
        int selVe = -1;
        /* 行起笔 x 偏移（对齐，P0-26）：选区/底色/文字/下划线共用。 */
        int alignX = xtc_rowAlignOffset(self, row);
        /* justify 词距分摊上下文（P0-26）：ctx 在视觉文本备好后计算；
           rowDrawW = 自然行宽 + 分摊总量（底色/裁剪兜底与文字同宽）。 */
        XtcRowJustify jc;
        int rowDrawW;

        /* 视觉文本（组合行 splice preedit；同行可视行复用缓冲）。 */
        if (i != builtLine) {
            if (heap) {
                XFree_System(heap);
                heap = NULL;
            }
            builtText = xtc_visualLineText(self, i, &heap);
            builtLine = i;
        }
        text = builtText;
        jc = xtc_rowJustifyOf(self, row, r, text);
        rowDrawW = row->width;
        if (jc.active)
            rowDrawW += xtc_justifyExtraAtCol(&jc, text, row->start,
                                              row->start + row->len);

        /* 0) 行带裁剪兜底：任何模式下文本绝不越出文本矩形（rect 为
           文本区内容坐标；NoWrap 长行在此被硬裁）。save/restore 防止
           行带裁剪跨行累积（IntersectClip 逐行收缩会清空后续行）。
           rect==NULL（离屏绘制/对齐测试）时行带宽取「文本区宽」，未设
           textWidth 时取本行内容宽（alignX+row->width）——**不可用
           0x7FFFFFF0 巨宽哨兵**：clip 矩形经 float 变换映射
           （painterMapClipRect 以 float 承载角点），2147483632 浮点化
           后 ≥ 2^31 ⇒ int 转换饱和成空裁剪 ⇒ 行带内全部绘制（文本
           底色/选区/文字/下划线）静默消失（实测 fillRect 全被裁掉）。 */
        {
            XRect rowClip;
            int rowClipW = xtc_wrapWidthOf(self);
            XPainter_save(painter);
#if XPAINTER_CLIP_ON
            if (rect)
                XRect_init(&rowClip, rect->x, rowTop, rect->width, rowH);
            else
                XRect_init(&rowClip, 0, rowTop,
                           rowClipW > 0 ? rowClipW : alignX + row->width,
                           rowH);
            XPainter_setClipRect(painter, &rowClip,
                                 XPainterClipOperation_IntersectClip);
#else
            (void)rowClip;
            (void)rowClipW; /* 裁剪子系统裁剪：行带裁剪退化无操作。 */
#endif /* XPAINTER_CLIP_ON */
        }

        /* 文档选区 → 本行视觉区间（再钳到本可视行）。 */
        if (selEnd > selStart && lineEnd > lineStart) {
            int rs = selStart < lineStart ? lineStart : selStart;
            int re = selEnd > lineEnd ? lineEnd : selEnd;
            if (re > rs) {
                selVs = xtc_docColToVisualCol(self, i, rs - lineStart);
                selVe = xtc_docColToVisualCol(self, i, re - lineStart);
                if (selVs < rowStart) selVs = rowStart;
                if (selVe > rowEnd) selVe = rowEnd;
                if (selVe < rowStart) selVe = rowStart;
                if (selVs > rowEnd) selVs = rowEnd;
            }
        }

        /* 0.5) 列表项标记（[B2 2026-12-12] 编辑态块缩进的可见面）：与
           Qt drawListItem 同拍——在首可视行正文左侧、行带裁剪内绘制
           （qtextdocumentlayout.cpp:2059/:2098-2235）；无 provider/无标记
           行零操作（XPlainTextEdit/XLineEdit 逐字节不变）。 */
        if (self->m_blockVisualFn)
            xtc_drawBlockMarker(self, painter, row, r, rowTop, rowH, alignX,
                                textColor);
        /* 1) 文本底色覆盖（XTextEdit::setTextBackgroundColor 下发，P0-25）：
           叠加顺序 = 壳控件背景 → 文本底色 → 选区/额外选择集 → 文字。
           justify 行底色与撑宽后的文字同宽（rowDrawW）。 */
        if (self->m_textBackgroundColorOverride && row->width > 0) {
            XRect bg;
            XRect_init(&bg, alignX, rowTop, rowDrawW, rowH);
            XPainter_fillRect(painter, &bg, self->m_textBackgroundColorOverride);
        }
        /* 1b) [B6 2026-12-07] 段级字符背景（QTextCharFormat::background）。
           位置口径对齐 Qt：drawBackground 在选区之前、按 item 的整行高
           铺底（qtextlayout.cpp:2719-2740 的 prepareFormat/drawBackground
           先于选区 merge，:2723-2730 selection.format 后并 ⇒ 选区底色
           与选区前景都优先于字符格式颜色）；x 走向走 xtc_rowColX（与
           文字推进/justify 同源）。相邻同底色字胞合并为一个矩形（减少
           fillRect 派发）；选区/额外选择集随后绘制、天然覆盖其上
           （与 Qt「合并后的背景 = 选区色」的最终像素一致）。
           快速门：整表无 backgroundSet 段时整段跳过（不复用逐字查段）。 */
#if XTEXTDOCUMENT_ON
        if (row->width > 0) {
            int anyBg = 0;
            int si;
            for (si = 0; si < self->m_formatSpanCount; ++si) {
                if (self->m_formatSpans[si].backgroundSet) {
                    anyBg = 1;
                    break;
                }
            }
            if (anyBg) {
                int offB = rowStart;
                int runStart = -1;
                uint32_t runColor = 0;
                while (offB <= rowEnd) {
                    uint32_t bgc = 0;
                    if (offB < rowEnd) {
                        const XTextControlFormatSpan* sp = xtc_formatSpanAt(
                            self, xtc_formatDocPosForVisualByte(self, i, offB));
                        if (sp && sp->backgroundSet) bgc = sp->background;
                    }
                    if (bgc != runColor) {
                        if (runStart >= 0 && runColor != 0 && offB > runStart) {
                            XFont f = font;
                            int bx0 = xtc_rowColX(self, row, r, &f, text,
                                                  runStart);
                            int bx1 = xtc_rowColX(self, row, r, &f, text,
                                                  offB);
                            if (bx1 > bx0) {
                                XRect bg;
                                XRect_init(&bg, bx0, rowTop, bx1 - bx0, rowH);
                                XPainter_fillRect(painter, &bg, runColor);
                            }
                        }
                        runStart = bgc != 0 ? offB : -1;
                        runColor = bgc;
                    }
                    if (offB >= rowEnd) break;
                    offB += XTextUtf8_seqLen(text + offB, rowEnd - offB);
                    if (offB > rowEnd) offB = rowEnd;
                }
            }
        }
#endif /* XTEXTDOCUMENT_ON */
        /* 2) 选区背景（可视行内 X 自行首度量；justify 行走 xtc_rowColX
           撑宽坐标，条带宽 = 两端 x 差，与绘制文字同源）。 */
        if (selVe > selVs && selVs >= 0) {
            XFont f = font;
            XRect bg;
            int selXs = xtc_rowColX(self, row, r, &f, text, selVs);
            int selXe = xtc_rowColX(self, row, r, &f, text, selVe);
            XRect_init(&bg, selXs, rowTop, selXe - selXs, rowH);
            XPainter_fillRect(painter, &bg, highlight);
        }
        /* 3) 额外选择集背景。 */
        {
            int k;
            for (k = 0; k < self->m_extraSelectionCount; ++k) {
                const XTextControlExtraSelection* es =
                    &self->m_extraSelections[k];
                int vs;
                int ve;
                if (es->end <= es->start) continue;
                if (es->end <= lineStart || es->start >= lineEnd) continue;
                {
                    int rs = es->start < lineStart ? lineStart : es->start;
                    int re = es->end > lineEnd ? lineEnd : es->end;
                    vs = xtc_docColToVisualCol(self, i, rs - lineStart);
                    ve = xtc_docColToVisualCol(self, i, re - lineStart);
                }
                if (vs < rowStart) vs = rowStart;
                if (ve > rowEnd) ve = rowEnd;
                if (ve < rowStart) ve = rowStart;
                if (vs > rowEnd) vs = rowEnd;
                if (ve > vs) {
                    XFont f = font;
                    XRect bg;
                    int esXs = xtc_rowColX(self, row, r, &f, text, vs);
                    int esXe = xtc_rowColX(self, row, r, &f, text, ve);
                    XRect_init(&bg, esXs, rowTop, esXe - esXs, rowH);
                    XPainter_fillRect(painter, &bg, es->color);
                }
            }
        }

        /* 4) 文本分段着色 + 锚点/组合下划线（边界为行内字节坐标）。
           justify 行（P0-26）：跨段累计已越过空隙数，段内推进由
           xtc_drawRun 按同 ctx 加分——分段边界（选区/锚点/preedit）
           不重置分摊累计，保证与光标/命中同一 x。 */
        {
            int bounds[XTC_MAX_DRAW_BOUNDS];
            int boundCount = 0;
            int k;
            int x = alignX; /* 行起笔含对齐偏移（P0-26）。 */
            int b;
            int gapsPassed = xtc_justifyGapsBefore(&jc, text, rowStart,
                                                   rowStart);
            xtc_boundsAdd(bounds, &boundCount, rowStart);
            xtc_boundsAdd(bounds, &boundCount, rowEnd);
            if (selVs > rowStart) xtc_boundsAdd(bounds, &boundCount, selVs);
            if (selVe > rowStart && selVe < rowEnd)
                xtc_boundsAdd(bounds, &boundCount, selVe);
            if (isPreeditLine) {
                if (pCol > rowStart && pCol < rowEnd)
                    xtc_boundsAdd(bounds, &boundCount, pCol);
                if (pCol + preLen > rowStart && pCol + preLen < rowEnd)
                    xtc_boundsAdd(bounds, &boundCount, pCol + preLen);
            }
            for (k = 0; k < self->m_anchorCount; ++k) {
                if (self->m_anchors[k].end <= lineStart ||
                    self->m_anchors[k].start >= lineEnd)
                    continue;
                {
                    int as = self->m_anchors[k].start > lineStart
                                 ? self->m_anchors[k].start : lineStart;
                    int ae = self->m_anchors[k].end < lineEnd
                                 ? self->m_anchors[k].end : lineEnd;
                    int vsA = xtc_docColToVisualCol(self, i, as - lineStart);
                    int veA = xtc_docColToVisualCol(self, i, ae - lineStart);
                    if (vsA > rowStart && vsA < rowEnd)
                        xtc_boundsAdd(bounds, &boundCount, vsA);
                    if (veA > rowStart && veA < rowEnd)
                        xtc_boundsAdd(bounds, &boundCount, veA);
                }
            }
            for (b = 0; b + 1 < boundCount; ++b) {
                int from = bounds[b];
                int to = bounds[b + 1];
                int docCol;
                int docPos;
                uint32_t color = textColor;
                bool inAnchor = false;
                bool inPreedit = isPreeditLine && from >= pCol &&
                                 to <= pCol + preLen;
                int xEnd;
                if (to <= from) continue;
                docCol = xtc_visualColToDocCol(self, i, from);
                docPos = xtc_lineColToPos(self, i, docCol);
                if (selVs >= 0 && from >= selVs && to <= selVe)
                    color = highlightedText;
                {
                    int a;
                    for (a = 0; a < self->m_anchorCount; ++a) {
                        if (docPos >= self->m_anchors[a].start &&
                            docPos < self->m_anchors[a].end) {
                            inAnchor = true;
                            color = linkColor;
                            break;
                        }
                    }
                }
                /* [B6 2026-12-07] 选区覆盖的区段：段前景色不覆盖（Qt
                   prepareFormat 里 selection.format 在片段格式之后 merge，
                   qtextlayout.cpp:2723-2730 ⇒ 选区前景/底色都优先）；
                   链接（锚点）同上，链接色是语义色。 */
                xEnd = xtc_drawRun(self, painter, i, &font, text, from, to, x,
                                   baseline, color,
                                   inAnchor || (selVs >= 0 && from >= selVs &&
                                                to <= selVe),
                                   &jc, gapsPassed);
                gapsPassed = xtc_justifyGapsBefore(&jc, text, rowStart, to);
                if (inAnchor) {
                    XRect underline;
                    XRect_init(&underline, x, baseline + 2, xEnd - x, 1);
                    XPainter_fillRect(painter, &underline, linkColor);
                }
                if (inPreedit) {
                    XRect underline;
                    XRect_init(&underline, x, rowTop + rowH - 2,
                               xEnd - x, 1);
                    XPainter_fillRect(painter, &underline, textColor);
                }
                x = xEnd;
            }
        }
        XPainter_restore(painter); /* 恢复行带裁剪（对标逐行绘制隔离）。 */
    }
    if (heap) XFree_System(heap);

    /* 5) 光标（组合态按 preedit 内偏移；对标 ctx.cursorPosition 语义）。
       矩形取自 cursorRect（内含对齐偏移）。 */
    if (self->m_cursorOn && self->m_isEnabled && !self->m_hideCursor) {
        XRect cr = XTextControl_cursorRect(self);
        XPainter_fillRect(painter, &cr, textColor);
    }
    /* 6) 拖放反馈光标（对标 dndFeedbackCursor）。 */
    if (self->m_dndFeedbackPos >= 0) {
        XRect cr = XTextControl_cursorRectAt(self, self->m_dndFeedbackPos);
        XPainter_fillRect(painter, &cr, textColor);
    }
    /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
    XPainter_restore(painter);
}

/* ==================== 公共 API：文档与光标 ==================== */

#if XTEXTDOCUMENT_ON
void XTextControl_setDocument(XTextControl* self, XTextDocument* doc)
{
    char* text;
    if (!self || self->m_textDoc == doc) return;
    /* 旧文档只在**归控制器所有**时释放（init 创建的内部镜像文档）；
       外部 setDocument 换入的文档所有权仍归调用方（P0-28；对标 Qt
       QWidgetTextControl 不接管外部 QTextDocument）。此前无 owned 位，
       外部文档会被 deleteLater/析构释放 ⇒ 按 Qt 用法传栈/外部文档会
       双重释放。控制器未连接文档信号（无"发射帧内析构"风险），内部
       文档同步 delete 以免无事件循环环境（对齐测试/一次性工具进程）
       的延迟删除永不投递。 */
    if (self->m_textDoc && self->m_textDocOwned) {
        XClassDelete((XClass*)self->m_textDoc);
    }
    if (doc) {
        self->m_textDoc = doc;       /* 外部换入：不拥有。 */
        self->m_textDocOwned = false;
        text = XTextDocument_toPlainText(doc);
    } else {
        /* 对标 setDocument(nullptr)：重置为内部默认文档（控制器拥有）。 */
        self->m_textDoc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_textDocOwned = true;
        text = NULL;
    }
    /* [SP-02B] 既有文档片段在编辑区按段渲染：不按纯文本回铺外部文档
       （syncMirror=false，否则会擦掉调用方文档的片段格式——旧路径经
       setPlainText 正是如此），改从镜像文档 fragment 派生覆盖段。 */
    xtc_clearAnchors(self);
    xtc_resetDocument(self, text ? text : "", false);
    if (doc) xtc_formatSpansFromDocument(self);
    if (text) XFree_System(text);
}

XTextDocument* XTextControl_document(const XTextControl* self)
{
    return self ? self->m_textDoc : NULL;
}
#endif

void XTextControl_setTextCursor(XTextControl* self, int position, int anchor,
                                bool selectionClipboard)
{
    int oldPos;
    int total;
    if (!self) return;
    (void)selectionClipboard; /* 对标差异：XGui 无 selection 剪贴板。 */
    total = xtc_documentLength(self);
    self->m_cursorIsFocusIndicator = false;
    self->m_cursorAtRowStart = false;
    oldPos = self->m_cursorPosition;
    if (position < 0) position = 0;
    if (position > total) position = total;
    if (anchor < 0) anchor = position;
    if (anchor > total) anchor = total;
    self->m_cursorPosition = position;
    self->m_cursorAnchor = anchor;
    self->m_cursorOn = self->m_hasFocus &&
                       (self->m_interactionFlags &
                        ((int)XTextControlInteraction_TextSelectableByKeyboard |
                         (int)XTextControlInteraction_TextEditable)) != 0;
    xtc_updateCurrentCharFormat(self);
    xtc_notifySelection(self, false);
    XTextControl_ensureCursorVisible(self);
    xtc_repaintOldAndNewSelection(self, oldPos, oldPos);
    xtc_notifyCursorPosition(self, oldPos);
}

void XTextControl_textCursor(const XTextControl* self, int* position, int* anchor)
{
    if (position) *position = self ? self->m_cursorPosition : 0;
    if (anchor) *anchor = self ? self->m_cursorAnchor : 0;
}

void XTextControl_setTextInteractionFlags(XTextControl* self, int flags)
{
    if (!self || flags == self->m_interactionFlags) return;
    self->m_interactionFlags = flags;
    if (self->m_hasFocus)
        xtc_setCursorVisible(self,
                             (flags & (int)XTextControlInteraction_TextEditable) != 0);
}

int XTextControl_textInteractionFlags(const XTextControl* self)
{
    return self ? self->m_interactionFlags : 0;
}

#if XTEXTDOCUMENT_ON
/* 旧 int 位集投影（Bold/Italic/Underline）：位值与 XTextEditCharFormatProp
   同源（0x01/0x02/0x04），但 Text 层不反向依赖 Widget 层，故本地定值。 */
#define XTC_CHARFORMAT_BOLD      0x01
#define XTC_CHARFORMAT_ITALIC    0x02
#define XTC_CHARFORMAT_UNDERLINE 0x04

/**
 * @brief      当前插入格式 → 旧 int 位集（Bold/Italic/Underline 投影）。
 * @details    Bold 判据与 XTextEdit 同口径（fontWeight > XFont_Medium=500；
 *             XTextEdit.h 的 isBold 注释同式）。属性缺失时各 getter 回落
 *             Qt 缺省（weight=Normal、italic/underline=false）。
 */
static int xtc_charFormatBits(const XTextCharFormat* f)
{
    int bits = 0;
    if (!f) return 0;
    if (XTextCharFormat_fontWeight(f) > (int)XFont_Medium)
        bits |= XTC_CHARFORMAT_BOLD;
    if (XTextCharFormat_fontItalic(f)) bits |= XTC_CHARFORMAT_ITALIC;
    if (XTextCharFormat_fontUnderline(f)) bits |= XTC_CHARFORMAT_UNDERLINE;
    return bits;
}

/**
 * @brief      merge 后的位集投影：**只覆盖格式里真正出现过的键**，其余位
 *             沿用合并前的位集。
 * @details    Qt 的 cursor.mergeCharFormat 合并进的是 cursor.charFormat()
 *             ——它由当前文档位置派生；本控制器把「文档派生的旧位集」放在
 *             m_charFormat，把「显式 set/merge 的状态」放在
 *             m_charFormatSpec。逐属性合并不该把没被 modifier 触及的位
 *             一起清掉（例如光标位于文档的粗体片段、只 merge 前景色时
 *             粗体位必须保留）。某键一旦在格式中出现，就按该键投影覆盖
 *             旧位（含显式 Normal 覆盖粗体）。
 * @param f 合并后的当前格式；可为 NULL（只用 prev）。
 * @param prev 合并前的位集（文档派生/旧口写入）。
 */
static int xtc_charFormatBitsMerged(const XTextCharFormat* f, int prev)
{
    int bits = prev;
    if (!f) return bits;
    if (XTextFormat_hasProperty(f, XTextFormatProperty_FontWeight)) {
        bits &= ~XTC_CHARFORMAT_BOLD;
        if (XTextCharFormat_fontWeight(f) > (int)XFont_Medium)
            bits |= XTC_CHARFORMAT_BOLD;
    }
    if (XTextFormat_hasProperty(f, XTextFormatProperty_FontItalic)) {
        bits &= ~XTC_CHARFORMAT_ITALIC;
        if (XTextCharFormat_fontItalic(f)) bits |= XTC_CHARFORMAT_ITALIC;
    }
    if (XTextFormat_hasProperty(f, XTextFormatProperty_TextUnderlineStyle) ||
        XTextFormat_hasProperty(f, XTextFormatProperty_FontUnderline)) {
        bits &= ~XTC_CHARFORMAT_UNDERLINE;
        if (XTextCharFormat_fontUnderline(f)) bits |= XTC_CHARFORMAT_UNDERLINE;
    }
    return bits;
}

/**
 * @brief      旧 int 位集 → 三分属性**整体**写入格式（set 替换语义：
 *             未置位 = 显式假；显式假也是「已置属性」，后续按 hasProperty
 *             合并时同样参与覆盖——Qt 同口径）。
 */
static void xtc_charFormatApplyBits(XTextCharFormat* f, int bits)
{
    if (!f) return;
    XTextCharFormat_setFontWeight(
        f, ((bits & XTC_CHARFORMAT_BOLD) ? (int)XFont_Bold
                                         : (int)XFont_Normal));
    XTextCharFormat_setFontItalic(f, (bits & XTC_CHARFORMAT_ITALIC) != 0);
    XTextCharFormat_setFontUnderline(f, (bits & XTC_CHARFORMAT_UNDERLINE) != 0);
}
#endif /* XTEXTDOCUMENT_ON */

void XTextControl_mergeCurrentCharFormat(XTextControl* self, int modifier)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    /* Bold/Italic/Underline 便捷映射：置位位翻译成显式属性并入当前格式
       （三位按合并后的位集重写，保证 int 投影与状态一致；族名/字号/
       前景等既有属性不动）。modifier 为 0 时保持旧「空合并」的无操作。 */
    if (modifier) {
        int bits = self->m_charFormat | modifier;
        xtc_charFormatApplyBits(&self->m_charFormatSpec, bits);
        self->m_charFormat = bits;
        xtc_notifyCharFormat(self);
        return;
    }
#endif
    self->m_charFormat |= modifier;
    xtc_notifyCharFormat(self);
}

void XTextControl_setCurrentCharFormat(XTextControl* self, int format)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    /* 替换语义：旧格式（含族名/字号/前景等富属性）全部丢弃，只留三位
       显式值——与 Ex 入口的「整体替换」同口径；位集原样保存（旧行为）。 */
    {
        XTextCharFormat fresh = XTextCharFormat_make();
        xtc_charFormatApplyBits(&fresh, format);
        XTextFormat_copy(&self->m_charFormatSpec, &fresh);
        XTextFormat_deinit(&fresh);
    }
#endif
    self->m_charFormat = format;
    xtc_notifyCharFormat(self);
}

int XTextControl_currentCharFormat(const XTextControl* self)
{
    return self ? self->m_charFormat : 0;
}

#if XTEXTDOCUMENT_ON
void XTextControl_mergeCurrentCharFormatEx(XTextControl* self,
                                           const XTextCharFormat* modifier)
{
    if (!self || !modifier) return;
    /* Qt QTextFormat::merge（qtextformat.cpp:942-943 类型不同直接返回；
       950-951 other 无属性表也直接返回）⇒ 空格式 merge 不改状态。 */
    if (XTextFormat_type(modifier) != XTextFormatType_CharFormat) return;
    if (XTextFormat_propertyCount(modifier) == 0) return;
    /* [SP-05 2026-12-05] **有选区路径**：Qt QWidgetTextControl::
       mergeCurrentCharFormat → QTextCursor::mergeCharFormat，有选区时走
       QTextDocumentPrivate::setCharFormat(MergeFormat) 把 modifier 合并进
       选区覆盖的片段（qtextcursor.cpp:1917-1932 → qtextdocument_p.cpp:
       659-729），随后 updateCurrentCharFormat 按光标处格式发通知。
       本库平铺行模型无逐字符格式，镜像文档（m_textDoc）是字符格式的
       唯一载体 ⇒ 选区分支落在镜像文档上；**有界差异**：内容变更时
       xtc_syncDocumentMirror 按纯文本重建镜像，格式随之丢失（无逐字符
       格式的平铺视图也不显示该格式）。 */
    if (self->m_textDoc &&
        self->m_cursorPosition != self->m_cursorAnchor) {
        int start = self->m_cursorPosition < self->m_cursorAnchor
                        ? self->m_cursorPosition
                        : self->m_cursorAnchor;
        int end = self->m_cursorPosition < self->m_cursorAnchor
                      ? self->m_cursorAnchor
                      : self->m_cursorPosition;
        if (XTextDocument_setCharFormatRange(self->m_textDoc, start,
                                             end - start, modifier, true) >
            0) {
            /* Qt updateCurrentCharFormat（qwidgettextcontrol.cpp:289-300 /
               3082-3087）：选区分支不改 cursor 的插入格式，只按光标处
               文档格式派生位集并通知。 */
            xtc_updateCurrentCharFormat(self);
            return;
        }
    }
    /* 逐属性合并：XTextFormat_merge 遍历的正是 modifier 属性表里的键
       （＝hasProperty 为真的键），冲突 modifier 优先、无效值清键
       （qtextformat.cpp:953-963）。未置键一律不碰。 */
    XTextFormat_merge(&self->m_charFormatSpec, modifier);
    self->m_charFormat =
        xtc_charFormatBitsMerged(&self->m_charFormatSpec, self->m_charFormat);
    xtc_notifyCharFormat(self);
}

void XTextControl_setCurrentCharFormatEx(XTextControl* self,
                                         const XTextCharFormat* format)
{
    if (!self || !format) return;
    /* 整体替换（qwidgettextcontrol.cpp:3088-3092 → cursor.setCharFormat）：
       旧属性键全部丢弃；类型位归一到 CharFormat（Qt 的形参恒
       QTextCharFormat）。 */
    XTextCharFormat_convert(&self->m_charFormatSpec, format);
    self->m_charFormat = xtc_charFormatBits(&self->m_charFormatSpec);
    xtc_notifyCharFormat(self);
}

void XTextControl_mergeInsertCharFormatEx(XTextControl* self,
                                          const XTextCharFormat* modifier)
{
    if (!self || !modifier) return;
    if (XTextFormat_type(modifier) != XTextFormatType_CharFormat) return;
    if (XTextFormat_propertyCount(modifier) == 0) return;
    /* [SP-02 2026-12-05] 只并入**插入格式**（恒无选区分支）：Qt 无选区
       mergeCharFormat 只写 cursor.charFormat（qtextcursor.cpp:1916-1929），
       既有字符不动；本入口供壳在无选区 setFontFamily/setFontPointSize 后
       把族/号写进插入格式，进而由 xtc_editInsert 记入格式覆盖段。 */
    XTextFormat_merge(&self->m_charFormatSpec, modifier);
    self->m_charFormat =
        xtc_charFormatBitsMerged(&self->m_charFormatSpec, self->m_charFormat);
    xtc_notifyCharFormat(self);
}

bool XTextControl_formatSpanAt(const XTextControl* self, int position,
                               XTextControlFormatSpanInfo* out)
{
    const XTextControlFormatSpan* s = xtc_formatSpanAt(self, position);
    if (!s) return false;
    if (out) {
        size_t n;
        XMemset(out, 0, sizeof(*out));
        out->start = s->start;
        out->end = s->start + s->len;
        out->pointSize = s->pointSize;
        out->weight = s->weight;
        out->italic = s->italic;
        out->underline = s->underline;
        /* [B6 2026-12-07] 新属性面随查询结果外带（回归观测点）。 */
        out->foregroundSet = s->foregroundSet;
        out->foreground = s->foreground;
        out->backgroundSet = s->backgroundSet;
        out->background = s->background;
        out->strikeOut = s->strikeOut;
        out->overline = s->overline;
        if (s->family) {
            n = XStrlen(s->family);
            if (n >= sizeof(out->family)) n = sizeof(out->family) - 1;
            XMemcpy(out->family, s->family, n);
            out->family[n] = '\0';
        }
    }
    return true;
}

int XTextControl_formatSpanCount(const XTextControl* self)
{
    return self ? self->m_formatSpanCount : 0;
}

int XTextControl_formatSpanDeriveFailedCount(void)
{
    /* [B5 2026-12-08] 段派生 fail-closed 触发计数（进程级累计）。 */
#if XTEXTDOCUMENT_ON
    return s_formatSpanDeriveFailCount;
#else
    return 0; /* 裁剪档无覆盖段 ⇒ 派生入口不存在，恒不触发。 */
#endif
}

void XTextControl_currentCharFormatEx(const XTextControl* self,
                                      XTextCharFormat* out)
{
    if (!out) return;
    if (!self) {
        XTextCharFormat_init(out);
        return;
    }
    /* 返回副本（对标 currentCharFormat() 返回值语义）：out 的旧载荷由
       XTextFormat_copy 内的 deinit 回收。 */
    XTextCharFormat_convert(out, &self->m_charFormatSpec);
}
#endif /* XTEXTDOCUMENT_ON */

/** @brief 文档串内区间匹配（大小写/全词标志；平铺承载 find 的判定核）。 */
static bool xtc_rangeMatches(const char* doc, int total, int p,
                             const char* exp, int expLen,
                             bool caseSensitive, bool wholeWords)
{
    int i;
    if (p < 0 || p + expLen > total) return false;
    if (wholeWords) {
        if (p > 0 && xtc_isWordByte((unsigned char)doc[p - 1])) return false;
        if (p + expLen < total && xtc_isWordByte((unsigned char)doc[p + expLen]))
            return false;
    }
    for (i = 0; i < expLen; ++i) {
        char a = doc[p + i];
        char b = exp[i];
        if (!caseSensitive) {
            a = xtc_lowerChar(a);
            b = xtc_lowerChar(b);
        }
        if (a != b) return false;
    }
    return true;
}

bool XTextControl_find(XTextControl* self, const char* exp, int options)
{
    int total;
    int expLen;
    char* doc;
    bool backward;
    bool caseSensitive;
    bool wholeWords;
    int from;
    int found = -1;
    if (!self || !exp || !exp[0]) return false;
    total = xtc_documentLength(self);
    doc = xtc_getRange(self, 0, total);
    if (!doc) return false;
    expLen = (int)XStrlen(exp);
    backward = (options & (int)XTextControlFindFlag_FindBackward) != 0;
    caseSensitive =
        (options & (int)XTextControlFindFlag_FindCaseSensitively) != 0;
    wholeWords = (options & (int)XTextControlFindFlag_FindWholeWords) != 0;
    /* 起点对标 QTextDocument::find：向前自选区尾、向后自选区头。 */
    from = backward ? xtc_selectionStart(self) - expLen
                    : xtc_selectionEnd(self);
    if (from < 0) from = 0;
    if (from > total) from = total;
    if (backward) {
        int p = from;
        while (p >= 0) {
            if (xtc_rangeMatches(doc, total, p, exp, expLen, caseSensitive,
                                 wholeWords)) {
                found = p;
                break;
            }
            --p;
        }
    } else {
        int p = from;
        while (p + expLen <= total) {
            if (xtc_rangeMatches(doc, total, p, exp, expLen, caseSensitive,
                                 wholeWords)) {
                found = p;
                break;
            }
            ++p;
        }
    }
    XFree_System(doc);
    if (found < 0) return false;
    {
        int oldPos = self->m_cursorPosition;
        int oldAnchor = self->m_cursorAnchor;
        self->m_cursorAnchor = found;
        self->m_cursorPosition = found + expLen;
        xtc_updateCurrentCharFormat(self);
        xtc_notifySelection(self, false);
        XTextControl_ensureCursorVisible(self);
        xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
        xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    }
    return true;
}

/* ---- 正则版 find（对标 QTextDocument::find(const QRegularExpression&)） ---- */

#if XRegularExpression_ON
/** @brief UTF-8 字节偏移 → UTF-16 码元偏移（正则引擎的偏移空间）。
 *  @details QRegularExpression 的 subject 偏移按 UTF-16 code unit 计
 *           （XRegularExpression_match_utf8 的 @param offset），而控制器
 *           的位置空间是 UTF-8 字节；匹配前后各换算一次（BMP 1 码元、
 *           补充平面 2 码元，与 Qt 的 QString 下标同单位）。 */
static int xtc_findRegexByteToU16(const char* doc, int total, int bytePos)
{
    int p = 0;
    int u = 0;
    if (!doc || total <= 0) return 0;
    if (bytePos < 0) bytePos = 0;
    if (bytePos > total) bytePos = total;
    while (p < bytePos && p < total) {
        int seq = 0;
        uint32_t cp = xtc_decodeCp(doc + p, total - p, &seq);
        if (seq <= 0) seq = 1;
        p += seq;
        u += (cp >= 0x10000u) ? 2 : 1;
    }
    return u;
}

/** @brief UTF-16 码元偏移 → UTF-8 字节偏移（越界钳文档尾）。 */
static int xtc_findRegexU16ToByte(const char* doc, int total, int u16)
{
    int p = 0;
    int u = 0;
    if (!doc || total <= 0) return 0;
    while (p < total && u < u16) {
        int seq = 0;
        uint32_t cp = xtc_decodeCp(doc + p, total - p, &seq);
        if (seq <= 0) seq = 1;
        p += seq;
        u += (cp >= 0x10000u) ? 2 : 1;
    }
    if (p > total) p = total;
    return p;
}

/** @brief 自 UTF-8 字节偏移 byteFrom 起取首个正则命中（字节区间输出）。
 *  @return 命中 true；非法 pattern/无后续命中 false。 */
static bool xtc_findRegexMatchFrom(const XRegularExpression* rx,
                                   const char* doc, int total, int byteFrom,
                                   int* outStart, int* outLen)
{
    XRegularExpressionMatch* match;
    int64_t cs;
    int64_t cl;
    int bs;
    int be;
    if (outStart) *outStart = -1;
    if (outLen) *outLen = 0;
    if (!rx || !doc) return false;
    match = XRegularExpression_match_utf8(
        rx, doc, xtc_findRegexByteToU16(doc, total, byteFrom),
        XRegularExpression_NormalMatch, XRegularExpression_NoMatchOption);
    if (!match) return false;
    if (!XRegularExpressionMatch_isValid(match) ||
        !XRegularExpressionMatch_hasMatch(match)) {
        XClassDelete((XClass*)match);
        return false;
    }
    cs = XRegularExpressionMatch_capturedStart(match, 0);
    cl = XRegularExpressionMatch_capturedLength(match, 0);
    if (cs < 0) {
        cs = 0;
        cl = 0;
    }
    bs = xtc_findRegexU16ToByte(doc, total, (int)cs);
    be = xtc_findRegexU16ToByte(doc, total, (int)(cs + cl));
    if (outStart) *outStart = bs;
    if (outLen) *outLen = be - bs;
    XClassDelete((XClass*)match);
    return true;
}
#endif /* XRegularExpression_ON */

bool XTextControl_findRegex(XTextControl* self, const char* pattern, int options)
{
#if XRegularExpression_ON
    XRegularExpression* rx;
    char* doc;
    int total;
    bool backward;
    bool caseSensitive;
    bool wholeWords;
    int from;
    int found = -1;
    int foundLen = 0;
    if (!self || !pattern || !pattern[0]) return false;
    total = xtc_documentLength(self);
    doc = xtc_getRange(self, 0, total);
    if (!doc) return false;
    backward = (options & (int)XTextControlFindFlag_FindBackward) != 0;
    caseSensitive =
        (options & (int)XTextControlFindFlag_FindCaseSensitively) != 0;
    wholeWords = (options & (int)XTextControlFindFlag_FindWholeWords) != 0;
    /* 对标 Qt 6.8.3 QTextDocument::find(const QRegularExpression&)
     * （qtextdocument.cpp:1517-1545）：**flags 覆盖 pattern 自带的大小写
     * 选项**——未置 FindCaseSensitively 时并上 CaseInsensitiveOption，
     * 置位时剥掉它（Qt 源码逐字）。 */
    rx = XRegularExpression_create_utf8(
        pattern, caseSensitive ? XRegularExpression_NoPatternOption
                               : XRegularExpression_CaseInsensitiveOption);
    if (!rx || !XRegularExpression_isValid(rx)) {
        if (rx) XClassDelete((XClass*)rx);
        XFree_System(doc);
        return false;
    }
    /* 起点对标 QTextDocument::find：向前自选区尾、向后自选区头。 */
    from = backward ? xtc_selectionStart(self) : xtc_selectionEnd(self);
    if (from < 0) from = 0;
    if (from > total) from = total;
    /* 全篇逐个命中：正向取「起点 >= from 的第一个」，反向取「起点 < from
     * 的最后一个」（Qt 反向入口先 --pos 再 lastIndexOf，等价该口径）。 */
    {
        int p = 0;
        while (p <= total) {
            int ms = -1;
            int ml = 0;
            int next;
            if (!xtc_findRegexMatchFrom(rx, doc, total, p, &ms, &ml)) break;
            if (ms < 0) break;
            if (wholeWords) {
                bool ok = true;
                if (ms > 0 && xtc_isWordByte((unsigned char)doc[ms - 1]))
                    ok = false;
                if (ms + ml < total &&
                    xtc_isWordByte((unsigned char)doc[ms + ml]))
                    ok = false;
                if (!ok) {
                    /* 非整词：继续找下一个候选（Qt findInBlock 的
                     * offset=end+1 / idx-1 同义）。 */
                } else if (backward) {
                    if (ms >= from) break;
                    found = ms;
                    foundLen = ml;
                } else if (ms >= from) {
                    found = ms;
                    foundLen = ml;
                    break;
                }
            } else if (backward) {
                if (ms >= from) break;
                found = ms;
                foundLen = ml;
            } else if (ms >= from) {
                found = ms;
                foundLen = ml;
                break;
            }
            /* 前进一个命中；空匹配推进一个码点，避免死循环。 */
            next = ms + ml;
            if (next <= ms) {
                int seq = 0;
                if (ms < total)
                    (void)xtc_decodeCp(doc + ms, total - ms, &seq);
                next = ms + (seq > 0 ? seq : 1);
            }
            if (next <= p) next = p + 1;
            p = next;
        }
    }
    XClassDelete((XClass*)rx);
    XFree_System(doc);
    if (found < 0) return false;
    {
        int oldPos = self->m_cursorPosition;
        int oldAnchor = self->m_cursorAnchor;
        self->m_cursorAnchor = found;
        self->m_cursorPosition = found + foundLen;
        xtc_updateCurrentCharFormat(self);
        xtc_notifySelection(self, false);
        XTextControl_ensureCursorVisible(self);
        xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
        xtc_repaintOldAndNewSelection(self, oldPos, oldAnchor);
    }
    return true;
#else
    (void)self;
    (void)pattern;
    (void)options;
    return false; /* 正则子系统裁剪：无降级子串口径（同 findItems）。 */
#endif
}

/* ==================== 公共 API：文本导出/编辑槽 ==================== */

char* XTextControl_toPlainText(const XTextControl* self)
{
    return self ? xtc_getRange(self, 0, xtc_documentLength(self))
                : xtc_strdupN("", 0);
}

char* XTextControl_toHtml(const XTextControl* self)
{
    char* out;
    size_t cap;
    int lineCount;
    int i;
    int o;
    if (!self) return xtc_strdupN("", 0);
    lineCount = self->m_lineCount;
    cap = 64;
    for (i = 0; i < lineCount; ++i)
        cap += (size_t)self->m_lines[i].len * 6 + 16;
    out = (char*)XMalloc_System(cap);
    if (!out) return NULL;
    XMemcpy(out, "<html><body>", 12);
    o = 12;
    for (i = 0; i < lineCount; ++i) {
        const char* line = xtc_lineText(self, i);
        char* escaped = xtc_escapeHtml(line, xtc_lineLen(self, i));
        int n;
        if (!escaped) break;
        n = (int)XStrlen(escaped);
        XMemcpy(out + o, "<p>", 3);
        o += 3;
        XMemcpy(out + o, escaped, (size_t)n);
        o += n;
        XMemcpy(out + o, "</p>", 4);
        o += 4;
        XFree_System(escaped);
    }
    XMemcpy(out + o, "</body></html>", 14);
    o += 14;
    out[o] = '\0';
    return out;
}

char* XTextControl_toMarkdown(const XTextControl* self)
{
    /* 对标 QWidgetTextControl::toMarkdown（qwidgettextcontrol.cpp:3188-3190
       → document()->toMarkdown(features)，qtextdocument.cpp:3683-3692 缺省
       GitHub 档）：**恒由文档重生成**标记语法（QTextMarkdownWriter 语义，
       不存在原文直出路径）——委托 XTextDocument_toMarkdown（真序列化，
       已与本机 Qt 6.8.0 探针逐字节对拍）。setMarkdown 后文档承载解析
       结果（标题/列表/行内格式）⇒ 序列化带标记；内容经编辑/重置后
       xtc_syncDocumentMirror 按纯文本重建文档 ⇒ 序列化退化为纯文本口径
       （与 Qt「文档即真源」同构）。 */
    if (self && self->m_textDoc)
        return XTextDocument_toMarkdown(
            self->m_textDoc, (int)XTextDocumentMarkdownFeature_DialectGitHub);
    return XTextControl_toPlainText(self);
}

/**
 * @brief      文档整体重置（对标 setContent 的平铺承载）。
 * @details    清撤销/重做历史（装载期禁撤销语义）、清 preedit；行数组
 *             重置为 text 内容、光标归零、modified 复位；随后发射
 *             textChanged/blockCountChanged/documentSizeChanged/
 *             cursorPositionChanged/updateRequest。锚点由调用方决定
 *             （setPlainText 清、setHtml 重登记）。
 * @param      syncMirror true=按新行内容回铺文档镜像（setPlainText/setHtml）；
 *             false=文档镜像由调用方另行承载、此处不动（setMarkdown 已把
 *             Markdown 解析结果落进文档，行模型只取其中纯文本）。
 */
static void xtc_resetDocument(XTextControl* self, const char* text,
                              bool syncMirror)
{
    int oldLineCount;
    int i;
    if (!self) return;
    oldLineCount = self->m_lineCount;
    xtc_clearUndoHistory(self);
    xtc_clearPreeditState(self);
    for (i = 0; i < self->m_lineCount; ++i) {
        if (self->m_lines[i].data) XFree_System(self->m_lines[i].data);
        XMemset(&self->m_lines[i], 0, sizeof(XTextControlLine));
    }
    self->m_lineCount = 1;
    /* 行模型已直改（绕过 rawInsert/rawRemove）：可视行缓存整体失效。
       （空文本时下方 rawInsert 早退，不会代为失效。） */
    xtc_invalidateLayout(self);
    self->m_cursorPosition = 0;
    self->m_cursorAnchor = 0;
    self->m_goalCol = -1;
    self->m_wordSelStart = -1;
    self->m_wordSelEnd = -1;
    self->m_blockSelStart = -1;
    self->m_blockSelEnd = -1;
#if XTEXTDOCUMENT_ON
    /* [SP-02] 整体重置（setPlainText/setHtml/setMarkdown/setDocument）：
       旧内容的覆盖段全部作废（不随新文本平移）。 */
    xtc_formatSpansClear(self);
#endif
    xtc_rawInsert(self, 0, text ? text : "");
    xtc_setModifiedNotify(self, false);
    xtc_notifyUndoRedo(self);
    if (syncMirror) {
        xtc_syncDocumentMirror(self);
    } else {
        /* 不镜像但保持 xtc_syncDocumentMirror 的副作用：光标归零后软行首
           边沿失效。 */
        self->m_cursorAtRowStart = false;
    }
    xtc_emitVoid(self, XTextControl_textChanged_signal);
    if (self->m_lineCount != oldLineCount)
        xtc_emitInt(self, XTextControl_blockCountChanged_signal,
                    self->m_lineCount);
    {
        XSize size = XTextControl_size(self);
        xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    }
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_updateCurrentCharFormat(self);
    xtc_notifySelection(self, false);
    XTextControl_ensureCursorVisible(self);
    xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
}

void XTextControl_setPlainText(XTextControl* self, const char* text)
{
    if (!self) return;
    xtc_clearAnchors(self);
    xtc_resetDocument(self, text, true);
}

void XTextControl_setHtml(XTextControl* self, const char* text)
{
    char* plain;
    char* docPlain = NULL;
    bool adopted = false;
    XtcAnchorCollect ctx;
    if (!self) return;
    /* 先解析（回收相对锚点），再重置文档，最后以 base 0 登记。 */
    ctx.self = NULL;
    ctx.base = 0;
    plain = xtc_parseHtmlSubset(text, NULL, &ctx);
    if (!plain) return;
#if XTEXTDOCUMENT_ON
    /* [SP-02B] setHtml 的既有文档片段在编辑区按段渲染：HTML 先落镜像文档
       （片段带 QTextCharFormat 等价格式），从 fragment 生成覆盖段。
       文本口径 fail-closed：镜像 toPlainText 必须与既有剥标签文本逐字节
       一致才采用（否则保持旧行为——重置为纯文本镜像、无段），避免
       解析器差异悄悄改变编辑缓冲内容。 */
    if (self->m_textDoc) {
        XTextDocument_setHtml(self->m_textDoc, text);
        docPlain = XTextDocument_toPlainText(self->m_textDoc);
        if (docPlain && XStrcmp(docPlain, plain) == 0) adopted = true;
    }
#endif
    xtc_clearAnchors(self);
    if (adopted) {
        /* 镜像已是带格式文档：不按纯文本回铺（syncMirror=false），再从
           fragment 派生段。 */
        xtc_resetDocument(self, plain, false);
#if XTEXTDOCUMENT_ON
        xtc_formatSpansFromDocument(self);
#endif
    } else {
        xtc_resetDocument(self, plain, true);
    }
    XFree_System(plain);
    if (docPlain) XFree_System(docPlain);
    ctx.self = self;
    ctx.base = 0;
    plain = xtc_parseHtmlSubset(text, xtc_anchorCollectToControl, &ctx);
    if (plain) XFree_System(plain);
}

void XTextControl_setMarkdown(XTextControl* self, const char* text)
{
    const char* md = text ? text : "";
    if (!self) return;
    xtc_clearAnchors(self);
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        char* plain;
        bool prevUndoRedo;
        int prevCharFormat;
        XTextCharFormat prevCharFormatSpec;
        /* 对标 QWidgetTextControl::setMarkdown（qwidgettextcontrol.cpp:
           1193-1196 → setContent(Qt::MarkdownText) :471-473 →
           doc->setMarkdown(text)）。setContent 的装载口径（:404-500）：
           - 装载期禁用文档 undo/redo、末尾恢复（:452-453 / :492-493）——
             setMarkdown 走 setContent 缺省第三参 ⇒ `document == nullptr`，
             该分支恒进 ⇒ 装载不产生可撤销步；
           - 插入字符格式**保持调用前值**（`charFormatForInsertion =
             cursor.charFormat()` :410 → 末尾 `cursor.setCharFormat(...)`
             :488；Qt 无「复位缺省」分支）；
           - 末尾 `if (!document) doc->setModified(false)`（:494-495）同样
             恒真（`document` 为 setContent 的可选第三参，公开槽恒不传）。
           解析器内部先 doc->clear()，与 Qt importer 的 doc->clear() 同序。
           【2026-11-17 返工】`xtc_resetDocument` 会把插入字符格式复位为缺省
           ⇒ 先存后还（Qt 保持调用前值）；且装载后显式清撤销/重做栈
           （Qt setMarkdown 与 setPlainText 同为「The undo/redo history is
           reset」），否则恢复 undoRedoEnabled 后旧内容的撤销步仍可达。 */
        prevCharFormat = self->m_charFormat;
        /* 插入格式的**显式状态**（族名/字号/前景…）也一并保持：Qt 保持
           cursor.charFormat() 全量，不是只回三位。 */
        XTextCharFormat_init(&prevCharFormatSpec);
        XTextFormat_copy(&prevCharFormatSpec, &self->m_charFormatSpec);
        prevUndoRedo = XTextDocument_isUndoRedoEnabled(self->m_textDoc);
        XTextDocument_setUndoRedoEnabled(self->m_textDoc, false);
        XMarkdownParser_parse_utf8(md, self->m_textDoc,
                                   (int)XMarkdownDialect_GitHub);
        plain = XTextDocument_toPlainText(self->m_textDoc);
        xtc_resetDocument(self, plain ? plain : "", false);
        if (plain) XFree_System(plain);
        /* [SP-02B] Markdown 解析结果已在镜像文档里（粗体/斜体/标题等
           fragment 格式）⇒ 从片段派生覆盖段，编辑区按段渲染（与
           setHtml/setDocument 同一事实源）。 */
        xtc_formatSpansFromDocument(self);
        /* 恢复顺序同 Qt：textChanged 之后恢复 undo/redo，再复位 modified。 */
        XTextDocument_setUndoRedoEnabled(self->m_textDoc, prevUndoRedo);
        XTextDocument_clearUndoRedoStacks(self->m_textDoc, 0); /* 0=两栈全清 */
        XTextDocument_setModified(self->m_textDoc, false);
        /* 位集与显式格式状态同还（不走 legacy set：它会按三位重建格式，
           把族名/字号等富属性丢掉）。 */
        self->m_charFormat = prevCharFormat;
        XTextFormat_copy(&self->m_charFormatSpec, &prevCharFormatSpec);
        XTextFormat_deinit(&prevCharFormatSpec);
        xtc_notifyCharFormat(self);
    } else
#endif
    {
        /* 无文档镜像（XTEXTDOCUMENT_ON=0 或创建失败）：平铺降级按原文装载。 */
        XTextControl_setPlainText(self, md);
    }
}

void XTextControl_cut(XTextControl* self)
{
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_TextEditable) ||
        !xtc_hasSelection(self))
        return;
    XTextControl_copy(self);
    xtc_removeSelectedText(self, -1);
}

void XTextControl_copy(XTextControl* self)
{
    char* text;
    if (!self || !xtc_hasSelection(self)) return;
    text = xtc_getRange(self, xtc_selectionStart(self),
                        xtc_selectionEnd(self) - xtc_selectionStart(self));
    if (!text) return;
    /* 对标 Qt：写 QGuiApplication::clipboard()（统一剪贴板抽象），
     * 跨控件/跨类复制粘贴共享同一数据源；XTextClipboard 镜像一份
     * 供未接 XGuiApplication 的环境回退。 */
#if XCLIPBOARD_ON && XGUIAPPLICATION_ON
    {
        XClipboard* clip = XGuiApplication_clipboard();
        if (clip) {
            XString* st = XString_create_utf8(text);
            if (st) {
                XClipboard_setText(clip, st, (int)XClipboardMode_Clipboard);
                XClassDelete((XClass*)st);
            }
        }
    }
#endif /* XCLIPBOARD_ON && XGUIAPPLICATION_ON */
    XTextClipboard_setText(text);
    XFree_System(text);
}

/**
 * @brief      按指定剪贴板模式粘贴（对标 QWidgetTextControl::paste
 *             (QClipboard::Mode mode) 的模式参数化通道；插入复用
 *             insertFromMimeData 既有路径，UTF-8 字节口径不变）。
 * @note       只读不写剪贴板：中键 Selection 粘贴不影响 CLIPBOARD 内容
 *             （对标 Qt）。
 */
static void xtc_pasteFromMode(XTextControl* self, int mode)
{
    const char* clip = NULL;
    char* owned = NULL;
    bool systemOnly = false;
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_TextEditable))
        return;
    /* 对标 Qt：优先统一剪贴板（QGuiApplication::clipboard()），
     * 无平台/应用剪贴板时回退 XTextClipboard 兼容层。 */
#if XCLIPBOARD_ON && XGUIAPPLICATION_ON
    {
        XClipboard* clipObj = XGuiApplication_clipboard();
        /* 对标 Qt 中键语义（QWidgetTextControl::paste(Selection) 与
           QWidgetLineControl::paste(Selection) 同护栏）：Selection 模式
           且系统后端可用并声明支持选择区（supportsSelection）时仅取
           系统 PRIMARY，读回为空则整段不动作——不回退共享层，避免 X11
           下中键在 PRIMARY 为空时粘出 CLIPBOARD 旧内容（串台，Qt 明确
           避免）。Clipboard 模式维持「系统剪贴板→共享层」回退链零回归；
           无系统后端（嵌入式裁剪）时 systemOnly 恒 false，Selection 仍
           走共享层回退（同 XLineControl_paste 的 systemOnly 护栏）。 */
        systemOnly = (clipObj != NULL &&
                      mode == (int)XClipboardMode_Selection &&
                      XClipboard_supportsSelection(clipObj));
        if (clipObj) {
            XString* st = XClipboard_text(clipObj, (XClipboardMode)mode);
            if (st) {
                const char* utf8 = XString_toUtf8(st);
                if (utf8 && utf8[0]) owned = xtc_strdupN(utf8, -1);
                XClassDelete((XClass*)st);
            }
        }
    }
#endif /* XCLIPBOARD_ON && XGUIAPPLICATION_ON */
    clip = owned;
    if (!clip && !systemOnly) clip = XTextClipboard_getText();
    if (clip && clip[0])
        XTextControl_insertFromMimeData(self, clip);
    if (owned) XFree_System(owned);
}

void XTextControl_paste(XTextControl* self)
{
    /* 对标 Qt paste() 无参重载：默认 CLIPBOARD 模式。 */
    xtc_pasteFromMode(self, (int)XClipboardMode_Clipboard);
}

void XTextControl_undo(XTextControl* self)
{
    int end;
    int start;
    int group;
    int i;
    int oldPos;
    if (!self || !self->m_undoEnabled || self->m_undoCount <= 0) return;
    oldPos = self->m_cursorPosition;
    end = self->m_undoCount;
    start = end - 1;
    group = self->m_undoStack[start].group;
    while (start > 0 && group != 0 &&
           self->m_undoStack[start - 1].group == group)
        --start;
    /* 逆序回滚同组命令。 */
    for (i = end - 1; i >= start; --i) {
        XTextControlUndoCommand* cmd = &self->m_undoStack[i];
        if (cmd->inserted)
            xtc_rawRemove(self, cmd->pos, (int)XStrlen(cmd->inserted));
        if (cmd->removed) {
            xtc_rawInsert(self, cmd->pos, cmd->removed);
#if XTEXTDOCUMENT_ON
            /* [SP-02B] 撤销删除 = 重放插入：按命令快照恢复被删区段
               （Qt 撤销项携带片段格式；无快照则维持纯文本回退）。 */
            xtc_formatSpansRestore(self, cmd->pos, cmd->removedSpans,
                                   cmd->removedSpanCount);
            xtc_invalidateLayout(self);
#endif
        }
        self->m_cursorPosition = self->m_cursorAnchor = cmd->pos;
    }
    /* 命令移入重做栈（保持顺序）。 */
    for (i = start; i < end; ++i) {
        if (!xtc_commandPush(&self->m_redoStack, &self->m_redoCount,
                             &self->m_redoCap, &self->m_undoStack[i]))
            xtc_commandClear(&self->m_undoStack[i]);
    }
    self->m_undoCount = start;
    /* 撤销属编辑操作：重置垂直列目标（raw 路径不经 editInsert/
       editRemove，须单独重置）。 */
    self->m_goalCol = -1;
    xtc_syncDocumentMirror(self);
    xtc_emitVoid(self, XTextControl_textChanged_signal);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, NULL);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_notifyUndoRedo(self);
    xtc_notifyCursorPosition(self, oldPos);
    XTextControl_ensureCursorVisible(self);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

void XTextControl_redo(XTextControl* self)
{
    int end;
    int start;
    int group;
    int i;
    int oldPos;
    if (!self || !self->m_undoEnabled || self->m_redoCount <= 0) return;
    oldPos = self->m_cursorPosition;
    end = self->m_redoCount;
    start = end - 1;
    group = self->m_redoStack[start].group;
    while (start > 0 && group != 0 &&
           self->m_redoStack[start - 1].group == group)
        --start;
    /* 正序重放同组命令。 */
    for (i = start; i < end; ++i) {
        XTextControlUndoCommand* cmd = &self->m_redoStack[i];
        if (cmd->removed)
            xtc_rawRemove(self, cmd->pos, (int)XStrlen(cmd->removed));
        if (cmd->inserted) {
            xtc_rawInsert(self, cmd->pos, cmd->inserted);
#if XTEXTDOCUMENT_ON
            /* [SP-02B] 重做重放插入：按命令快照重建被撤销删除的段
               （撤销时 rawRemove 已把段裁剪掉；快照在插入时保存）。 */
            xtc_formatSpansRestore(self, cmd->pos, cmd->insertedSpans,
                                   cmd->insertedSpanCount);
            xtc_invalidateLayout(self);
#endif
        }
        self->m_cursorPosition = self->m_cursorAnchor =
            cmd->pos + (cmd->inserted ? (int)XStrlen(cmd->inserted) : 0);
    }
    for (i = start; i < end; ++i) {
        if (!xtc_commandPush(&self->m_undoStack, &self->m_undoCount,
                             &self->m_undoCap, &self->m_redoStack[i]))
            xtc_commandClear(&self->m_redoStack[i]);
    }
    self->m_redoCount = start;
    /* 重做属编辑操作：重置垂直列目标（同 undo 的 raw 路径）。 */
    self->m_goalCol = -1;
    xtc_syncDocumentMirror(self);
    xtc_emitVoid(self, XTextControl_textChanged_signal);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, NULL);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_notifyUndoRedo(self);
    xtc_notifyCursorPosition(self, oldPos);
    XTextControl_ensureCursorVisible(self);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

void XTextControl_clear(XTextControl* self)
{
    /* 对标 QWidgetTextControl::clear（qwidgettextcontrol.cpp:957-963）：
     * 清额外选择集并重置为空内容（setContent() 空文本 → 公开
     * QTextDocument::clear ⇒ **连 addResource 登记表一起清**，
     * qtextdocument.cpp:371-376）。C10 起 X 同口径：先走内容重置
     * （保住控件态与信号节奏），再补清文档资源登记表。 */
    if (!self) return;
    self->m_extraSelectionCount = 0;
    XTextControl_setPlainText(self, "");
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc)
        XTextDocument_clearResources(self->m_textDoc);
#endif /* XTEXTDOCUMENT_ON */
}

void XTextControl_selectAll(XTextControl* self)
{
    int length;
    int oldPos;
    int oldLen;
    int newLen;
    if (!self) return;
    length = xtc_documentLength(self);
    oldPos = self->m_cursorPosition;
    oldLen = xtc_hasSelection(self)
                 ? xtc_selectionEnd(self) - xtc_selectionStart(self) : 0;
    self->m_cursorAnchor = 0;
    self->m_cursorPosition = length;
    newLen = length;
    /* 对标：选区长度变化时强制发射 selectionChanged。 */
    xtc_notifySelection(self, newLen != oldLen);
    self->m_cursorIsFocusIndicator = false;
    xtc_notifyCursorPosition(self, oldPos);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

void XTextControl_insertPlainText(XTextControl* self, const char* text)
{
    int pos;
    if (!self || !text || !text[0]) return;
    xtc_removeSelectedText(self, -1);
    pos = self->m_cursorPosition;
    xtc_editInsert(self, pos, text, -1);
    self->m_cursorAnchor = self->m_cursorPosition = pos + (int)XStrlen(text);
}

void XTextControl_insertHtml(XTextControl* self, const char* text)
{
    char* plain;
    XtcAnchorCollect ctx;
    if (!self || !text || !text[0]) return;
    xtc_removeSelectedText(self, -1);
    ctx.self = self;
    ctx.base = self->m_cursorPosition;
    plain = xtc_parseHtmlSubset(text, xtc_anchorCollectToControl, &ctx);
    if (!plain) return;
    if (plain[0]) {
        int pos = self->m_cursorPosition;
        xtc_editInsert(self, pos, plain, -1);
        self->m_cursorAnchor = self->m_cursorPosition =
            pos + (int)XStrlen(plain);
    }
    XFree_System(plain);
}

void XTextControl_append(XTextControl* self, const char* text)
{
    if (!self || !text) return;
    if (self->m_acceptRichText && xtc_mightBeRichText(text))
        XTextControl_appendHtml(self, text);
    else
        XTextControl_appendPlainText(self, text);
}

void XTextControl_appendHtml(XTextControl* self, const char* html)
{
    char* plain;
    XtcAnchorCollect ctx;
    if (!self || !html) return;
    ctx.self = self;
    ctx.base = xtc_documentLength(self) + 1; /* 预留待插入的段分隔符。 */
    plain = xtc_parseHtmlSubset(html, xtc_anchorCollectToControl, &ctx);
    if (!plain) return;
    /* 首个段边界换行由 appendPlainText 统一插入，剥离解析器补的首换行。 */
    if (plain[0] == '\n')
        XMemmove(plain, plain + 1, XStrlen(plain));
    XTextControl_appendPlainText(self, plain);
    XFree_System(plain);
}

void XTextControl_appendPlainText(XTextControl* self, const char* text)
{
    int end;
    if (!self || !text) return;
    /* 对标 Private::append：文末新起一段插入；光标不动。 */
    end = xtc_documentLength(self);
    if (!xtc_isEmpty(self)) {
        xtc_editInsert(self, end, "\n", -1);
        end += 1;
    }
    if (text[0])
        xtc_editInsert(self, end, text, -1);
}

void XTextControl_adjustSize(XTextControl* self)
{
    XSize size;
    if (!self) return;
    size = XTextControl_size(self);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
}

bool XTextControl_isModified(const XTextControl* self)
{
    return self ? self->m_modified : false;
}

void XTextControl_setModified(XTextControl* self, bool modified)
{
    xtc_setModifiedNotify(self, modified);
}

bool XTextControl_isUndoRedoEnabled(const XTextControl* self)
{
    return self ? self->m_undoEnabled : false;
}

void XTextControl_setUndoRedoEnabled(XTextControl* self, bool enable)
{
    if (!self || self->m_undoEnabled == enable) return;
    self->m_undoEnabled = enable;
    if (!enable)
        xtc_clearUndoHistory(self);
    else
        xtc_notifyUndoRedo(self);
}

/* ==================== 公共 API：属性族 ==================== */

bool XTextControl_overwriteMode(const XTextControl* self)
{
    return self ? self->m_overwriteMode : false;
}

void XTextControl_setOverwriteMode(XTextControl* self, bool overwrite)
{
    if (self) self->m_overwriteMode = overwrite;
}

int XTextControl_cursorWidth(const XTextControl* self)
{
    return self ? self->m_cursorWidth : 1;
}

void XTextControl_setCursorWidth(XTextControl* self, int width)
{
    if (!self) return;
    if (width < 0) width = 1; /* 对标 -1 → 风格缺省的平铺解析。 */
    self->m_cursorWidth = width;
    xtc_repaintCursor(self);
}

bool XTextControl_acceptRichText(const XTextControl* self)
{
    return self ? self->m_acceptRichText : false;
}

void XTextControl_setAcceptRichText(XTextControl* self, bool accept)
{
    if (self) self->m_acceptRichText = accept;
}

void XTextControl_setExtraSelections(XTextControl* self,
                                     const XTextControlExtraSelection* selections,
                                     int count)
{
    int i;
    if (!self) return;
    if (count < 0) count = 0;
    self->m_extraSelectionCount = 0;
    for (i = 0; selections && i < count; ++i) {
        if (self->m_extraSelectionCount >= self->m_extraSelectionCap) {
            int newCap = self->m_extraSelectionCap + XTC_CAP_GROW;
            XTextControlExtraSelection* grown =
                (XTextControlExtraSelection*)XRealloc_System(
                    self->m_extraSelections,
                    (size_t)newCap * sizeof(XTextControlExtraSelection));
            if (!grown) break;
            self->m_extraSelections = grown;
            self->m_extraSelectionCap = newCap;
        }
        self->m_extraSelections[self->m_extraSelectionCount++] = selections[i];
        {
            XRect r = xtc_selectionRectImpl(self, selections[i].start,
                                            selections[i].end);
            xtc_emitRect(self, XTextControl_updateRequest_signal, &r);
        }
    }
}

int XTextControl_extraSelections(const XTextControl* self,
                                 const XTextControlExtraSelection** selections)
{
    int count;
    if (selections) *selections = NULL;
    if (!self) return 0;
    count = self->m_extraSelectionCount;
    if (count > 0 && selections)
        *selections = self->m_extraSelections;
    return count;
}

void XTextControl_setTextWidth(XTextControl* self, int width)
{
    XSize size;
    if (!self || self->m_textWidth == width) return;
    self->m_textWidth = width;
    /* 宽度即 WidgetWidth 折行宽度来源：失效缓存后经 size() 重建。 */
    xtc_invalidateLayout(self);
    size = XTextControl_size(self);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

int XTextControl_textWidth(const XTextControl* self)
{
    return self ? self->m_textWidth : 0;
}

XSize XTextControl_size(const XTextControl* self)
{
    XSize size;
    XFont font;
    int i;
    int contentWidth = 0;
    if (!self) {
        size.width = 0;
        size.height = 0;
        return size;
    }
    /* 只读浅拷贝:与 self->m_font 共享 m_family/m_styleName,使用后禁止
       deinit(会释放控制器自有字符串,下一读点即踩悬垂指针)。 */
    XMemcpy(&font, &self->m_font, sizeof(XFont));
    for (i = 0; i < self->m_lineCount; ++i) {
        /* [SP-02B 复核修复] 内容宽也按覆盖段字体度量：NoWrap 下
           XPlainTextEdit 下发 textWidth=-1，size.width 即横向内容宽，
           基字体度量会让大字号段的可达宽度偏小（横向滚动不可达）。 */
        int w = xtc_rowMeasureRange(self, i, &font, xtc_lineText(self, i), 0,
                                    xtc_lineLen(self, i));
        /* [B2 2026-12-12] 块左缩进计入可见内容宽（NoWrap 下缩进 + 正文
           决定横向滚动范围；纯文本 indent=0 ⇒ 逐值不变）。 */
        w += xtc_blockIndentOf(self, i);
        if (w > contentWidth) contentWidth = w;
    }
    /* 浅拷贝不拥有堆串:无需释放(所有权在 self->m_font)。 */
    size.width = self->m_textWidth > 0 ? self->m_textWidth : contentWidth;
    /* FixedColumnWidth：页面宽仍是视口宽，但列宽约束下**可视行**可能
       比页面宽更宽（列数多、行内字宽大）——对标 Qt：文档宽 =
       max(页面宽, 最宽可视行)（qtextdocumentlayout.cpp 文档尺寸按行宽
       汇总），故此处按可视行宽修正内容宽（其余模式口径不变）。 */
    if (self->m_lineWrapMode == (int)XTextControlLineWrap_FixedColumnWidth &&
        self->m_textWidth > 0) {
        int rowW = 0;
        xtc_ensureLayout((XTextControl*)self);
        for (i = 0; i < self->m_visualCount; ++i) {
            if (self->m_visualRows[i].width > rowW)
                rowW = self->m_visualRows[i].width;
        }
        if (rowW > size.width) size.width = rowW;
    }
    /* 高度按可视行数（软换行计入，对标 Qt documentSize）。 */
    size.height = xtc_contentHeight((XTextControl*)self);
    return size;
}

/* ==================== 公共 API：换行模式（对标 QPlainTextEdit） ==== */

int XTextControl_lineWrapMode(const XTextControl* self)
{
    return self ? self->m_lineWrapMode : (int)XTextControlLineWrap_WidgetWidth;
}

void XTextControl_setLineWrapMode(XTextControl* self, int mode)
{
    XSize size;
    if (!self || self->m_lineWrapMode == mode) return;
    self->m_lineWrapMode = mode;
    xtc_invalidateLayout(self);
    size = XTextControl_size(self); /* 触发重布局并取新文档尺寸。 */
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

void XTextControl_setLineWrapColumnOrWidth(XTextControl* self, int w)
{
    XSize size;
    if (!self || self->m_lineWrapColumnOrWidth == w) return;
    self->m_lineWrapColumnOrWidth = w;
    /* 对标 QTextEdit::setLineWrapColumnOrWidth（qtextedit.cpp:2551-2557）：
       值落文档后立即 relayoutDocument ⇒ 折行宽度/列数立即生效。 */
    xtc_invalidateLayout(self);
    size = XTextControl_size(self);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

int XTextControl_lineWrapColumnOrWidth(const XTextControl* self)
{
    return self ? self->m_lineWrapColumnOrWidth : 0;
}

int XTextControl_wordWrapMode(const XTextControl* self)
{
    return self ? self->m_wordWrapMode : (int)XTextControlWrap_WordWrap;
}

void XTextControl_setWordWrapMode(XTextControl* self, int mode)
{
    XSize size;
    if (!self || self->m_wordWrapMode == mode) return;
    self->m_wordWrapMode = mode;
    xtc_invalidateLayout(self);
    size = XTextControl_size(self);
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, &size);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

int XTextControl_lineCount(const XTextControl* self)
{
    if (!self || self->m_lineCount <= 0) return 0;
    return xtc_visualCountOf((XTextControl*)self);
}

int XTextControl_blockCount(const XTextControl* self)
{
    return self ? self->m_lineCount : 0;
}

void XTextControl_posToVisualLineCol(const XTextControl* self, int pos,
                                     int* line, int* col)
{
    int row = 0;
    int rowCol = 0;
    if (line) *line = 0;
    if (col) *col = 0;
    if (!self || self->m_lineCount <= 0) return;
    xtc_ensureLayout((XTextControl*)self);
    xtc_posToVisualRowCol((XTextControl*)self, pos, &row, &rowCol);
    if (line) *line = row;
    if (col) *col = rowCol;
}

int XTextControl_visualLineColToPos(const XTextControl* self, int line, int col)
{
    XTextControl* s = (XTextControl*)self;
    int rows;
    if (!s || s->m_lineCount <= 0) return 0;
    xtc_ensureLayout(s);
    rows = s->m_visualCount;
    if (rows <= 0) return 0;
    if (line < 0) line = 0;
    if (line >= rows) line = rows - 1;
    return xtc_visualRowColToPos(s, line, col);
}

void XTextControl_setOpenExternalLinks(XTextControl* self, bool open)
{
    if (self) self->m_openExternalLinks = open;
}

bool XTextControl_openExternalLinks(const XTextControl* self)
{
    return self ? self->m_openExternalLinks : false;
}

void XTextControl_setIgnoreUnusedNavigationEvents(XTextControl* self, bool ignore)
{
    if (self) self->m_ignoreUnusedNavigationEvents = ignore;
}

bool XTextControl_ignoreUnusedNavigationEvents(const XTextControl* self)
{
    return self ? self->m_ignoreUnusedNavigationEvents : false;
}

void XTextControl_moveCursor(XTextControl* self, int operation, int mode)
{
    int oldAnchor;
    bool moved;
    if (!self) return;
    oldAnchor = self->m_cursorAnchor;
    moved = xtc_movePosition(self, operation, mode);
    xtc_updateCurrentCharFormat(self);
    xtc_notifySelection(self, false);
    XTextControl_ensureCursorVisible(self);
    xtc_repaintOldAndNewSelection(self, oldAnchor, oldAnchor);
    if (moved)
        xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
}

bool XTextControl_canPaste(const XTextControl* self)
{
    const char* clip;
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_TextEditable))
        return false;
    clip = XTextClipboard_getText();
    return clip && clip[0] != '\0';
}

void XTextControl_setCursorIsFocusIndicator(XTextControl* self, bool b)
{
    if (!self) return;
    self->m_cursorIsFocusIndicator = b;
    xtc_repaintCursor(self);
}

bool XTextControl_cursorIsFocusIndicator(const XTextControl* self)
{
    return self ? self->m_cursorIsFocusIndicator : false;
}

void XTextControl_setDragEnabled(XTextControl* self, bool enabled)
{
    if (self) self->m_dragEnabled = enabled;
}

bool XTextControl_isDragEnabled(const XTextControl* self)
{
    return self ? self->m_dragEnabled : false;
}

void XTextControl_setWordSelectionEnabled(XTextControl* self, bool enabled)
{
    if (self) self->m_wordSelectionEnabled = enabled;
}

bool XTextControl_isWordSelectionEnabled(const XTextControl* self)
{
    return self ? self->m_wordSelectionEnabled : false;
}

bool XTextControl_isPreediting(XTextControl* self)
{
    return xtc_isPreediting(self);
}

void XTextControl_ensureCursorVisible(XTextControl* self)
{
    XRect crect;
    if (!self) return;
    crect = XTextControl_cursorRectAt(self, self->m_cursorPosition);
    crect.x -= 5;
    crect.width += 10;
    xtc_emitRect(self, XTextControl_visibilityRequest_signal, &crect);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

XVariant* XTextControl_loadResource(XTextControl* self, int type, const char* name)
{
    /* 对标 Qt 默认实现：找不到资源返回无效 QVariant。 */
    (void)self;
    (void)type;
    (void)name;
    return NULL;
}

/* ==================== 公共 API：链接查询 ==================== */

XString* XTextControl_anchorAt(const XTextControl* self, const XPoint* pos)
{
    char* href;
    XString* out;
    int posHit;
    if (!self || !pos) return XString_create_utf8("");
    posHit = XTextControl_hitTest(self, pos,
                                  (int)XTextControlHitTestAccuracy_FuzzyHit);
    href = xtc_anchorHit(self, posHit);
    out = XString_create_utf8(href ? href : "");
    if (href) XFree_System(href);
    return out;
}

XString* XTextControl_anchorAtExact(const XTextControl* self, const XPoint* pos)
{
    char* href;
    XString* out;
    int posHit;
    if (!self || !pos) return XString_create_utf8("");
    posHit = XTextControl_hitTest(self, pos,
                                  (int)XTextControlHitTestAccuracy_ExactHit);
    /* Qt anchorAt：hitTest(ExactHit) 未命中返回 -1 ⇒ 空串
       （qplaintextedit.cpp:1380-1384），不把行尾/字形间隙钳位到锚点。 */
    if (posHit < 0) return XString_create_utf8("");
    href = xtc_anchorHit(self, posHit);
    out = XString_create_utf8(href ? href : "");
    if (href) XFree_System(href);
    return out;
}

XPoint XTextControl_anchorPosition(const XTextControl* self, const char* name)
{
    XPoint result;
    int i;
    result.x = 0;
    result.y = 0;
    /* 平铺承载：命名锚点以注册表 href 同名近似（对标 anchorNames 命中，
       返回 (0, 行顶)）。 */
    if (!self || !name || !name[0]) return result;
    for (i = 0; i < self->m_anchorCount; ++i) {
        if (self->m_anchors[i].href &&
            XStrcmp(self->m_anchors[i].href, name) == 0) {
            int line;
            int row;
            xtc_posToLineCol(self, self->m_anchors[i].start, &line, NULL);
            /* [SP-02B] 行顶 y 取该逻辑行首可视行（行盒可不同高）。 */
            xtc_ensureLayout((XTextControl*)self);
            row = xtc_rowLowerBound(self, line);
            result.y = xtc_rowYOf(self, row);
            return result;
        }
    }
    return result;
}

XString* XTextControl_anchorAtCursor(const XTextControl* self)
{
    char* href;
    XString* out;
    if (!self || !xtc_hasSelection(self)) return XString_create_utf8("");
    href = xtc_anchorHit(self, xtc_selectionStart(self));
    out = XString_create_utf8(href ? href : "");
    if (href) XFree_System(href);
    return out;
}

int XTextControl_blockWithMarkerAt(const XTextControl* self, const XPoint* pos)
{
    /* 平铺模型无块标记（QTextBlockFormat::Marker），恒未命中。 */
    (void)self;
    (void)pos;
    return -1;
}

bool XTextControl_setFocusToAnchor(XTextControl* self, int position)
{
    int i;
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_LinksAccessibleByKeyboard))
        return false;
    if (!xtc_anchorHit(self, position)) return false;
    for (i = 0; i < self->m_anchorCount; ++i) {
        if (position >= self->m_anchors[i].start &&
            position < self->m_anchors[i].end) {
            XRect crect = xtc_selectionRectImpl(self, self->m_cursorPosition,
                                                self->m_cursorAnchor);
            xtc_emitRect(self, XTextControl_updateRequest_signal, &crect);
            self->m_cursorPosition = self->m_anchors[i].end;
            self->m_cursorAnchor = self->m_anchors[i].start;
            self->m_cursorIsFocusIndicator = true;
            crect = xtc_selectionRectImpl(self, self->m_cursorPosition,
                                          self->m_cursorAnchor);
            xtc_emitRect(self, XTextControl_updateRequest_signal, &crect);
            xtc_emitRect(self, XTextControl_visibilityRequest_signal, &crect);
            return true;
        }
    }
    return false;
}

bool XTextControl_setFocusToNextOrPreviousAnchor(XTextControl* self, bool next)
{
    int newStart;
    int newEnd;
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_LinksAccessibleByKeyboard))
        return false;
    {
        XRect crect = xtc_selectionRectImpl(self, self->m_cursorPosition,
                                            self->m_cursorAnchor);
        xtc_emitRect(self, XTextControl_updateRequest_signal, &crect);
    }
    if (!xtc_hasSelection(self)) {
        /* 无当前锚点：从头/尾起步（对标）。 */
        self->m_cursorAnchor = self->m_cursorPosition =
            next ? 0 : xtc_documentLength(self);
    }
    if (XTextControl_findNextPrevAnchor(self, self->m_cursorPosition, next,
                                        &newStart, &newEnd)) {
        self->m_cursorPosition = newEnd;
        self->m_cursorAnchor = newStart;
        self->m_cursorIsFocusIndicator = true;
    } else {
        self->m_cursorAnchor = self->m_cursorPosition;
    }
    if (xtc_hasSelection(self)) {
        XRect crect = xtc_selectionRectImpl(self, self->m_cursorPosition,
                                            self->m_cursorAnchor);
        xtc_emitRect(self, XTextControl_updateRequest_signal, &crect);
        xtc_emitRect(self, XTextControl_visibilityRequest_signal, &crect);
        return true;
    }
    return false;
}

bool XTextControl_findNextPrevAnchor(const XTextControl* self, int fromPos,
                                     bool next, int* newStart, int* newEnd)
{
    int i;
    if (newStart) *newStart = -1;
    if (newEnd) *newEnd = -1;
    if (!self) return false;
    if (next) {
        for (i = 0; i < self->m_anchorCount; ++i) {
            if (self->m_anchors[i].start >= fromPos &&
                self->m_anchors[i].end > self->m_anchors[i].start) {
                if (newStart) *newStart = self->m_anchors[i].start;
                if (newEnd) *newEnd = self->m_anchors[i].end;
                return true;
            }
        }
    } else {
        for (i = self->m_anchorCount - 1; i >= 0; --i) {
            if (self->m_anchors[i].end <= fromPos &&
                self->m_anchors[i].end > self->m_anchors[i].start) {
                if (newStart) *newStart = self->m_anchors[i].start;
                if (newEnd) *newEnd = self->m_anchors[i].end;
                return true;
            }
        }
    }
    return false;
}

/* ==================== 公共 API：MIME 虚入口 ==================== */

char* XTextControl_createMimeDataFromSelection(const XTextControl* self)
{
    if (!self || !xtc_hasSelection(self)) return xtc_strdupN("", 0);
    return xtc_getRange(self, xtc_selectionStart(self),
                        xtc_selectionEnd(self) - xtc_selectionStart(self));
}

bool XTextControl_canInsertFromMimeData(const XTextControl* self, const char* source)
{
    /* 平铺模型承载 text/plain：非空即可插入（富文本路径见
       insertFromMimeData 的 HTML 子集判定）。 */
    (void)self;
    return source && source[0] != '\0';
}

void XTextControl_insertFromMimeData(XTextControl* self, const char* source)
{
    if (!self || !(self->m_interactionFlags &
                   (int)XTextControlInteraction_TextEditable) ||
        !source || !source[0])
        return;
    if (self->m_acceptRichText && xtc_mightBeRichText(source))
        XTextControl_insertHtml(self, source);
    else
        XTextControl_insertPlainText(self, source);
    XTextControl_ensureCursorVisible(self);
}

/* ==================== 公共 API：控制方法 ==================== */

void XTextControl_processEvent(XTextControl* control, XEvent* event)
{
    int type;
    if (!control || !event) return;
    if (control->m_interactionFlags ==
        (int)XTextControlInteraction_NoTextInteraction) {
        XEvent_ignore(event);
        return;
    }
    type = XEvent_type(event);
    switch (type) {
    case XEVENT_TYPE_KEY_PRESS:
        xtc_keyPressEvent(control, (XKeyEvent*)event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_PRESS:
        xtc_mousePressEvent(control, (XMouseEvent*)event);
        break;
    case XEVENT_TYPE_MOUSE_MOVE:
        xtc_mouseMoveEvent(control, (XMouseEvent*)event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_RELEASE:
        xtc_mouseReleaseEvent(control, (XMouseEvent*)event);
        break;
    case XEVENT_TYPE_MOUSE_BUTTON_DBL_CLICK:
        xtc_mouseDoubleClickEvent(control, (XMouseEvent*)event);
        break;
#if XINPUTMETHOD_ON
    case XEVENT_TYPE_INPUT_METHOD:
        xtc_inputMethodEvent(control, (XInputMethodEvent*)event);
        break;
#endif /* XINPUTMETHOD_ON */
    case XEVENT_TYPE_CONTEXT_MENU: {
#if XMENU_ON
        XContextMenuEvent* ctx = (XContextMenuEvent*)event;
        XMenu* menu = XTextControl_createStandardContextMenu(control);
        if (menu) {
            XPoint global = XContextMenuEvent_globalPosition(ctx);
            XWidget_setAttribute((XWidget*)menu,
                                 XWidgetAttribute_DeleteOnClose, true);
            XMenu_popup(menu, &global);
        }
        XEvent_accept(event);
#else
        XEvent_ignore(event);
#endif
        break;
    }
#if XWINDOWEVENT_ON
    case XEVENT_TYPE_FOCUS_IN:
    case XEVENT_TYPE_FOCUS_OUT:
        xtc_focusEvent(control, (XFocusEvent*)event);
        break;
#endif /* XWINDOWEVENT_ON */
    case XEVENT_TYPE_ENABLED_CHANGE:
        control->m_isEnabled = XEvent_isAccepted(event);
        break;
    case XEVENT_TYPE_SHORTCUT_OVERRIDE:
        if (control->m_interactionFlags &
            (int)XTextControlInteraction_TextEditable) {
            XKeyEvent* ke = (XKeyEvent*)event;
            if (xtc_isCommonShortcut(ke->m_key, (int)ke->m_modifiers))
                XEvent_accept(event);
        }
        break;
#if XWINDOWEVENT_ON
    case XEVENT_TYPE_DRAG_ENTER:
    case XEVENT_TYPE_DRAG_MOVE:
    case XEVENT_TYPE_DRAG_LEAVE:
    case XEVENT_TYPE_DROP:
        xtc_dropEventRoute(control, (XDropEvent*)event);
        break;
#endif /* XWINDOWEVENT_ON */
    default:
        break;
    }
}

#if XWINDOWEVENT_ON
void XTextControl_setFocus(XTextControl* self, bool focus, XFocusReason reason)
{
    XFocusEvent ev;
    if (!self) return;
    XFocusEvent_init(&ev,
                     focus ? XEVENT_TYPE_FOCUS_IN : XEVENT_TYPE_FOCUS_OUT,
                     reason);
    XTextControl_processEvent(self, (XEvent*)&ev);
}
#endif /* XWINDOWEVENT_ON */

bool XTextControl_inputMethodQuery(const XTextControl* self, int property,
                                   int argument, XTextControlImValue* out)
{
    if (!out) return false;
    XMemset(out, 0, sizeof(*out));
    out->type = 0;
    if (!self) return false;
#if XINPUTMETHOD_ON
    switch (property) {
    case (int)XInputMethodQuery_ImEnabled:
        out->type = 2;
        out->b = (self->m_interactionFlags &
                  (int)XTextControlInteraction_TextEditable) != 0;
        return true;
    case (int)XInputMethodQuery_ImCursorRectangle:
        out->type = 4;
        out->rect = XTextControl_cursorRect(self);
        return true;
    case (int)XInputMethodQuery_ImAnchorRectangle:
        out->type = 4;
        out->rect = XTextControl_cursorRectAt(self, self->m_cursorAnchor);
        return true;
    case (int)XInputMethodQuery_ImCursorPosition: {
        int line;
        int col;
        int pos = argument >= 0 ? argument : self->m_cursorPosition;
        xtc_posToLineCol(self, pos, &line, &col);
        out->type = 1;
        out->i = col;
        return true;
    }
    case (int)XInputMethodQuery_ImAnchorPosition: {
        int line;
        int col;
        xtc_posToLineCol(self, self->m_cursorAnchor, &line, &col);
        out->type = 1;
        out->i = col;
        return true;
    }
    case (int)XInputMethodQuery_ImAbsolutePosition:
        out->type = 1;
        out->i = argument >= 0 ? argument : self->m_cursorPosition;
        return true;
    case (int)XInputMethodQuery_ImSurroundingText: {
        int line;
        int col;
        xtc_posToLineCol(self, self->m_cursorPosition, &line, &col);
        out->type = 3;
        out->text = xtc_strdupN(xtc_lineText(self, line), -1);
        return out->text != NULL;
    }
    case (int)XInputMethodQuery_ImCurrentSelection: {
        char* text = NULL;
        if (xtc_hasSelection(self))
            text = xtc_getRange(self, xtc_selectionStart(self),
                                xtc_selectionEnd(self) -
                                    xtc_selectionStart(self));
        out->type = 3;
        out->text = text ? text : xtc_strdupN("", 0);
        return out->text != NULL;
    }
    case (int)XInputMethodQuery_ImTextBeforeCursor: {
        int limit = argument > 0 ? argument : 1024;
        int from = self->m_cursorPosition - limit;
        if (from < 0) from = 0;
        out->type = 3;
        out->text = xtc_getRange(self, from, self->m_cursorPosition - from);
        return out->text != NULL;
    }
    case (int)XInputMethodQuery_ImTextAfterCursor: {
        int limit = argument > 0 ? argument : 1024;
        int total = xtc_documentLength(self);
        int to = self->m_cursorPosition + limit;
        if (to > total) to = total;
        out->type = 3;
        out->text = xtc_getRange(self, self->m_cursorPosition,
                                 to - self->m_cursorPosition);
        return out->text != NULL;
    }
    case (int)XInputMethodQuery_ImMaximumTextLength:
        /* 对标 Qt：无上限 → 无效返回。 */
        return false;
    default:
        /* ImFont/ImHints/ImPreferredLanguage/ImEnterKeyType 等富承载查询
           无平铺对应（对标差异）。 */
        return false;
    }
#else
    /* 输入法子系统裁剪：无 IM 承载，一切查询按不支持退化。 */
    (void)property;
    (void)argument;
    return false;
#endif /* XINPUTMETHOD_ON */
}

/* ==================== 公共 API：调色板 / 字体 ==================== */

void XTextControl_palette(const XTextControl* self, XPalette* out)
{
    if (!out) return;
    if (self)
        XPalette_copy(out, (XPalette*)&self->m_palette);
    else
        XPalette_init_default(out);
}

void XTextControl_setPalette(XTextControl* self, const XPalette* pal)
{
    if (!self) return;
    if (pal)
        XPalette_copy((XPalette*)&self->m_palette, pal);
    else
        XPalette_init_default((XPalette*)&self->m_palette);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

void XTextControl_setFont(XTextControl* self, const XFont* font)
{
    XFont f;
    int ascent;
    int descent;
    int oldAscent;
    int oldDescent;
    const char* oldFamily;
    const char* newFamily;
    bool familyChanged;
    if (!self) return;
    if (font) {
        XMemcpy(&f, font, sizeof(XFont));
    } else {
        XFont_init(&f);
    }
    oldAscent = self->m_lineAscent;
    oldDescent = self->m_lineHeight - self->m_lineAscent;
    oldFamily = XFont_family(&self->m_font);
    newFamily = XFont_family(&f);
    /* 家族比较必须在释放旧字体之前完成：oldFamily 指向旧字体家族串的
       toUtf8 缓存，deinit 连缓存一起释放，事后 strcmp 是 use-after-free
       （ASan 基线扫查发现）。 */
    familyChanged = (oldFamily != newFamily) &&
                    (oldFamily == NULL || newFamily == NULL ||
                     XStrcmp(oldFamily, newFamily) != 0);
    XClassDeinit((XClass*)&self->m_font);
    /* 深拷贝（对标 XWidget_font 的 Phase 3.2 裁定）：XFont 值拷贝共享
       XString 指针，浅拷贝会在任一持有方 deinit 后留下悬空指针。 */
    XFont_init(&self->m_font);
    XClassCopy(&self->m_font, &f);
    /* 注意：f.m_family/f.m_styleName 归调用方字体对象所有（setFont
       无权释放）；XClassCopy 已为 self 深拷贝出新串，调用方稍后自行
       deinit 其副本。 */
    ascent = XPainter_textAscent(&self->m_font);
    descent = XPainter_textDescent(&self->m_font);
    if (ascent <= 0) ascent = XTC_DEFAULT_BASELINE;
    if (descent <= 0) descent = XTC_DEFAULT_LINE_HEIGHT - XTC_DEFAULT_BASELINE;
    self->m_lineAscent = ascent;
    self->m_lineHeight = (ascent + descent) > 0 ? ascent + descent
                                                : XTC_DEFAULT_LINE_HEIGHT;
    /* 度量或家族真变化才失效布局并请求重绘：壳在绘制/度量入口做无差别
       字体同步，无条件失效会使每次事件整篇重布局（含 paint→update
       重绘回路风险）。 */
    if (ascent != oldAscent || descent != oldDescent || familyChanged) {
        /* 字体度量变化 → 可视行像素宽/折行全部失效（重布局）。 */
        xtc_invalidateLayout(self);
        xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    }
}

void XTextControl_font(const XTextControl* self, XFont* out)
{
    if (!out) return;
    XFont_init(out);
    if (self) {
        /* 文档契约：深拷贝（调用方配合 XClassDeinit 释放）。 */
        XClassCopy(out, &self->m_font);
    }
}

/* ==================== 公共 API：文本外观覆盖（XTextEdit 下发） ========== */

void XTextControl_setTextColor(XTextControl* self, uint32_t color)
{
    if (!self || self->m_textColorOverride == color) return;
    self->m_textColorOverride = color;
    /* 仅正文取色变化：整篇重绘（光标/组合下划线同源跟随）。 */
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

uint32_t XTextControl_textColor(const XTextControl* self)
{
    return self ? self->m_textColorOverride : 0u;
}

void XTextControl_setTextBackgroundColor(XTextControl* self, uint32_t color)
{
    if (!self || self->m_textBackgroundColorOverride == color) return;
    self->m_textBackgroundColorOverride = color;
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
}

uint32_t XTextControl_textBackgroundColor(const XTextControl* self)
{
    return self ? self->m_textBackgroundColorOverride : 0u;
}

void XTextControl_setAlignment(XTextControl* self, int alignment)
{
    if (!self || self->m_alignment == alignment) return;
    self->m_alignment = alignment;
    /* 对齐只改行起笔 x（行宽/折行不变）⇒ 布局缓存无需失效，重绘即可；
       光标/选区矩形是从绘制同源函数实时算的，无需另行更新。逐行 provider
       存在时本值是 provider 返回 0 的行的回退缺省（见
       xtc_lineAlignmentOf）。 */
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

int XTextControl_alignment(const XTextControl* self)
{
    return self ? self->m_alignment : (int)XTextControlAlign_Left;
}

void XTextControl_setLineAlignmentProvider(XTextControl* self,
                                           XTextControlLineAlignmentFunc fn,
                                           void* ud)
{
    if (!self) return;
    if (self->m_lineAlignFn == fn && self->m_lineAlignUd == ud) return;
    self->m_lineAlignFn = fn;
    self->m_lineAlignUd = ud;
    /* 与 setAlignment 同拍：逐行对齐只改行起笔 x（绘制/光标/命中/选区
       实时同源计算），布局缓存不失效，重绘 + microFocusChanged 即可。 */
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

int XTextControl_lineAlignment(const XTextControl* self, int line)
{
    if (!self) return (int)XTextControlAlign_Left;
    return xtc_lineAlignmentOf(self, line);
}

void XTextControl_setBlockVisualProvider(XTextControl* self,
                                         XTextControlBlockVisualFunc fn,
                                         void* ud)
{
    if (!self) return;
    if (self->m_blockVisualFn == fn && self->m_blockVisualUd == ud) return;
    self->m_blockVisualFn = fn;
    self->m_blockVisualUd = ud;
    /* [B2 2026-12-12] 块缩进参与折行宽（行起笔 x 与对齐余量在绘制/查询
       时按 provider 实时算，但折行结果是缓存）⇒ 与逐行对齐 provider 的
       「只重绘」不同，这里必须失效布局缓存并触发整树重排。 */
    xtc_invalidateLayout(self);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

void XTextControl_blockVisualChanged(XTextControl* self)
{
    if (!self) return;
    xtc_invalidateLayout(self);
    xtc_emitRect(self, XTextControl_updateRequest_signal, NULL);
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
}

/* ==================== 公共 API：标准右键菜单 ==================== */

#if XMENU_ON

/** @brief 菜单适配槽族（对标 createStandardContextMenu 的动作集合）。 */
static void xtc_menuUndo(void* ud) { XTextControl_undo((XTextControl*)ud); }
static bool xtc_menuCanUndo(void* ud)
{ return ((XTextControl*)ud)->m_undoCount > 0; }
static void xtc_menuRedo(void* ud) { XTextControl_redo((XTextControl*)ud); }
static bool xtc_menuCanRedo(void* ud)
{ return ((XTextControl*)ud)->m_redoCount > 0; }
static void xtc_menuCut(void* ud) { XTextControl_cut((XTextControl*)ud); }
static bool xtc_menuCanCut(void* ud)
{ return xtc_hasSelection((XTextControl*)ud); }
static void xtc_menuCopy(void* ud) { XTextControl_copy((XTextControl*)ud); }
static bool xtc_menuCanCopy(void* ud)
{ return xtc_hasSelection((XTextControl*)ud); }
static void xtc_menuPaste(void* ud) { XTextControl_paste((XTextControl*)ud); }
static bool xtc_menuCanPaste(void* ud)
{ return XTextControl_canPaste((XTextControl*)ud); }
static void xtc_menuDelete(void* ud)
{ xtc_removeSelectedText((XTextControl*)ud, -1); }
static bool xtc_menuCanDelete(void* ud)
{ return xtc_hasSelection((XTextControl*)ud); }
static void xtc_menuSelectAll(void* ud)
{ XTextControl_selectAll((XTextControl*)ud); }
static bool xtc_menuCanSelectAll(void* ud)
{ return xtc_documentLength((XTextControl*)ud) > 0; }

XMenu* XTextControl_createStandardContextMenu(XTextControl* self)
{
    XTextMenuOps ops;
    bool editable;
    if (!self) return NULL;
    editable = (self->m_interactionFlags &
                (int)XTextControlInteraction_TextEditable) != 0;
    XMemset(&ops, 0, sizeof(ops));
    ops.ud = self;
    if (editable) {
        ops.undo = xtc_menuUndo;
        ops.canUndo = xtc_menuCanUndo;
        ops.redo = xtc_menuRedo;
        ops.canRedo = xtc_menuCanRedo;
        ops.cut = xtc_menuCut;
        ops.canCut = xtc_menuCanCut;
        ops.paste = xtc_menuPaste;
        ops.canPaste = xtc_menuCanPaste;
        ops.del = xtc_menuDelete;
        ops.canDel = xtc_menuCanDelete;
    }
    ops.copy = xtc_menuCopy;
    ops.canCopy = xtc_menuCanCopy;
    ops.selectAll = xtc_menuSelectAll;
    ops.canSelectAll = xtc_menuCanSelectAll;
    return XTextMenu_createStandard(&ops);
}

/**
 * @brief 带位置菜单的动作判定上下文（XObject 派生，随菜单析构级联释放）。
 * @details m_base 必须是第一个成员；判定回调在 XTextMenu_createStandard 内
 *          同步调用，动作回调在菜单触发时才调，故 ud 需要活到菜单析构。
 */
typedef struct XtcMenuAtCtx
{
    XObject m_base;        /**< 基类成员；必须是第一个。 */
    XTextControl* ctl;     /**< 控件 self（动作回调透传）。 */
    bool selAtPos;         /**< 点击处落在当前选区内。 */
    bool linkAtPos;        /**< 点击处命中锚点（映射 Qt 的链接复制动作）。 */
} XtcMenuAtCtx;

/* 撤销/重做/粘贴/全选沿用无参版判定，仅把 ud 从控件换成上下文。 */
static bool xtc_menuAtCanUndo(void* ud)
{ return xtc_menuCanUndo(((XtcMenuAtCtx*)ud)->ctl); }
static bool xtc_menuAtCanRedo(void* ud)
{ return xtc_menuCanRedo(((XtcMenuAtCtx*)ud)->ctl); }
static bool xtc_menuAtCanPaste(void* ud)
{ return xtc_menuCanPaste(((XtcMenuAtCtx*)ud)->ctl); }
static bool xtc_menuAtCanSelectAll(void* ud)
{ return xtc_menuCanSelectAll(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtUndo(void* ud) { xtc_menuUndo(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtRedo(void* ud) { xtc_menuRedo(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtPaste(void* ud) { xtc_menuPaste(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtSelectAll(void* ud)
{ xtc_menuSelectAll(((XtcMenuAtCtx*)ud)->ctl); }

/** @brief 点击处有选区或锚点才允许复制/剪切/删除（位置敏感）。 */
static bool xtc_menuAtCanCopy(void* ud)
{
    XtcMenuAtCtx* c = (XtcMenuAtCtx*)ud;
    return c->selAtPos || c->linkAtPos;
}
static bool xtc_menuAtCanCut(void* ud)
{ return ((XtcMenuAtCtx*)ud)->selAtPos; }
static bool xtc_menuAtCanDelete(void* ud)
{ return ((XtcMenuAtCtx*)ud)->selAtPos; }
static void xtc_menuAtCopy(void* ud) { xtc_menuCopy(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtCut(void* ud) { xtc_menuCut(((XtcMenuAtCtx*)ud)->ctl); }
static void xtc_menuAtDelete(void* ud)
{ xtc_menuDelete(((XtcMenuAtCtx*)ud)->ctl); }

XMenu* XTextControl_createStandardContextMenuAt(XTextControl* self,
                                                const XPoint* contentPos)
{
    XMenu* menu;
    XtcMenuAtCtx* ctx;
    XTextMenuOps ops;
    bool editable;
    int hit;
    int exact;
    int lo;
    int hi;
    char* href;
    if (!self || !contentPos)
        return XTextControl_createStandardContextMenu(self);
    editable = (self->m_interactionFlags &
                (int)XTextControlInteraction_TextEditable) != 0;
    ctx = (XtcMenuAtCtx*)XMalloc_System(sizeof(*ctx));
    if (!ctx) return NULL;
    XObject_init(&ctx->m_base);
    Set_Class_Memory(&ctx->m_base, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(&ctx->m_base, true);
    ctx->ctl = self;
    ctx->selAtPos = false;
    ctx->linkAtPos = false;
    /* 选区判定走 FuzzyHit（与 cursorForPosition 同口径），锚点判定走
       ExactHit（与 QPlainTextEdit::anchorAt 同口径）。 */
    hit = XTextControl_hitTest(self, contentPos,
                               (int)XTextControlHitTestAccuracy_FuzzyHit);
    if (hit >= 0) {
        lo = self->m_cursorPosition < self->m_cursorAnchor
                 ? self->m_cursorPosition : self->m_cursorAnchor;
        hi = self->m_cursorPosition < self->m_cursorAnchor
                 ? self->m_cursorAnchor : self->m_cursorPosition;
        ctx->selAtPos = (hi > lo) && (hit >= lo) && (hit < hi);
    }
    exact = XTextControl_hitTest(self, contentPos,
                                 (int)XTextControlHitTestAccuracy_ExactHit);
    if (exact >= 0) {
        href = xtc_anchorHit(self, exact);
        ctx->linkAtPos = (href && href[0] != '\0');
        if (href) XFree_System(href);
    }
    XMemset(&ops, 0, sizeof(ops));
    ops.ud = ctx;
    if (editable) {
        ops.undo = xtc_menuAtUndo;
        ops.canUndo = xtc_menuAtCanUndo;
        ops.redo = xtc_menuAtRedo;
        ops.canRedo = xtc_menuAtCanRedo;
        ops.cut = xtc_menuAtCut;
        ops.canCut = xtc_menuAtCanCut;
        ops.paste = xtc_menuAtPaste;
        ops.canPaste = xtc_menuAtCanPaste;
        ops.del = xtc_menuAtDelete;
        ops.canDel = xtc_menuAtCanDelete;
    }
    ops.copy = xtc_menuAtCopy;
    ops.canCopy = xtc_menuAtCanCopy;
    ops.selectAll = xtc_menuAtSelectAll;
    ops.canSelectAll = xtc_menuAtCanSelectAll;
    menu = XTextMenu_createStandard(&ops);
    if (menu)
        XObject_setParent(&ctx->m_base, (XObject*)menu);
    else
        XClassDelete((XClass*)ctx);
    return menu;
}

#endif /* XMENU_ON */

/* ==================== 信号函数（真发射门面） ==================== */

void* XTextControl_textChanged_signal(XTextControl* self)
{
    (void)self;
    return (void*)(size_t)XTextControl_textChanged_signal;
}

void* XTextControl_undoAvailable_signal(XTextControl* self, bool b)
{
    xtc_emitBool(self, XTextControl_undoAvailable_signal, b);
    return (void*)(size_t)XTextControl_undoAvailable_signal;
}

void* XTextControl_redoAvailable_signal(XTextControl* self, bool b)
{
    xtc_emitBool(self, XTextControl_redoAvailable_signal, b);
    return (void*)(size_t)XTextControl_redoAvailable_signal;
}

void* XTextControl_currentCharFormatChanged_signal(XTextControl* self, int format)
{
    xtc_emitInt(self, XTextControl_currentCharFormatChanged_signal, format);
    return (void*)(size_t)XTextControl_currentCharFormatChanged_signal;
}

void* XTextControl_copyAvailable_signal(XTextControl* self, bool b)
{
    xtc_emitBool(self, XTextControl_copyAvailable_signal, b);
    return (void*)(size_t)XTextControl_copyAvailable_signal;
}

void* XTextControl_selectionChanged_signal(XTextControl* self)
{
    xtc_emitVoid(self, XTextControl_selectionChanged_signal);
    return (void*)(size_t)XTextControl_selectionChanged_signal;
}

void* XTextControl_cursorPositionChanged_signal(XTextControl* self)
{
    xtc_emitVoid(self, XTextControl_cursorPositionChanged_signal);
    return (void*)(size_t)XTextControl_cursorPositionChanged_signal;
}

void* XTextControl_updateRequest_signal(XTextControl* self, const XRect* rect)
{
    xtc_emitRect(self, XTextControl_updateRequest_signal, rect);
    return (void*)(size_t)XTextControl_updateRequest_signal;
}

void* XTextControl_documentSizeChanged_signal(XTextControl* self, const XSize* size)
{
    xtc_emitSize(self, XTextControl_documentSizeChanged_signal, size);
    return (void*)(size_t)XTextControl_documentSizeChanged_signal;
}

void* XTextControl_blockCountChanged_signal(XTextControl* self, int newBlockCount)
{
    xtc_emitInt(self, XTextControl_blockCountChanged_signal, newBlockCount);
    return (void*)(size_t)XTextControl_blockCountChanged_signal;
}

void* XTextControl_visibilityRequest_signal(XTextControl* self, const XRect* rect)
{
    xtc_emitRect(self, XTextControl_visibilityRequest_signal, rect);
    return (void*)(size_t)XTextControl_visibilityRequest_signal;
}

void* XTextControl_microFocusChanged_signal(XTextControl* self)
{
    xtc_emitVoid(self, XTextControl_microFocusChanged_signal);
    return (void*)(size_t)XTextControl_microFocusChanged_signal;
}

void* XTextControl_linkActivated_signal(XTextControl* self, const char* link)
{
    xtc_emitString(self, XTextControl_linkActivated_signal, link);
    return (void*)(size_t)XTextControl_linkActivated_signal;
}

void* XTextControl_linkHovered_signal(XTextControl* self, const char* link)
{
    xtc_emitString(self, XTextControl_linkHovered_signal, link);
    return (void*)(size_t)XTextControl_linkHovered_signal;
}

void* XTextControl_blockMarkerHovered_signal(XTextControl* self, int block)
{
    xtc_emitInt(self, XTextControl_blockMarkerHovered_signal, block);
    return (void*)(size_t)XTextControl_blockMarkerHovered_signal;
}

void* XTextControl_modificationChanged_signal(XTextControl* self, bool m)
{
    xtc_emitBool(self, XTextControl_modificationChanged_signal, m);
    return (void*)(size_t)XTextControl_modificationChanged_signal;
}

/* ==================== 生命周期 ==================== */

/**
 * @brief      释放控件资源（行数组/撤销栈/锚点/字符串/字体/文档镜像/
 *             定时器），随后委托父类 Deinit。
 */
static void VXTextControl_deinit(XTextControl* self)
{
    int i;
    if (!self) return;
    if (self->m_cursorBlinkTimer != XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)self, self->m_cursorBlinkTimer);
    if (self->m_tripleClickTimer != XTIMER_INVALID_ID)
        XObject_killTimer((XObject*)self, self->m_tripleClickTimer);
    for (i = 0; i < self->m_lineCount; ++i) {
        if (self->m_lines[i].data) XFree_System(self->m_lines[i].data);
    }
    if (self->m_lines) XFree_System(self->m_lines);
    self->m_lines = NULL;
    self->m_lineCount = 0;
    self->m_lineCap = 0;
    if (self->m_visualRows) XFree_System(self->m_visualRows);
    self->m_visualRows = NULL;
    self->m_visualCount = 0;
    self->m_visualCap = 0;
    self->m_layoutValid = false;
    xtc_commandStackClear(&self->m_undoStack, &self->m_undoCount,
                          &self->m_undoCap);
    xtc_commandStackClear(&self->m_redoStack, &self->m_redoCount,
                          &self->m_redoCap);
    xtc_clearAnchors(self);
    if (self->m_anchors) XFree_System(self->m_anchors);
    self->m_anchors = NULL;
    self->m_anchorCap = 0;
    if (self->m_extraSelections) XFree_System(self->m_extraSelections);
    self->m_extraSelections = NULL;
    self->m_extraSelectionCount = 0;
    self->m_extraSelectionCap = 0;
    if (self->m_anchorOnMousePress) XFree_System(self->m_anchorOnMousePress);
    if (self->m_highlightedAnchor) XFree_System(self->m_highlightedAnchor);
    if (self->m_linkToCopy) XFree_System(self->m_linkToCopy);
    self->m_anchorOnMousePress = NULL;
    self->m_highlightedAnchor = NULL;
    self->m_linkToCopy = NULL;
    xtc_clearPreeditState(self);
    XClassDeinit((XClass*)&self->m_font);
#if XTEXTDOCUMENT_ON
    /* 当前插入字符格式（属性表堆载荷）：与 m_font 同层释放。 */
    XTextFormat_deinit(&self->m_charFormatSpec);
    /* [SP-02] 编辑态格式覆盖段表（族名堆串 + 数组）。 */
    xtc_formatSpansClear(self);
    if (self->m_formatSpans) XFree_System(self->m_formatSpans);
    self->m_formatSpans = NULL;
    self->m_formatSpanCap = 0;
#endif
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        /* 只释放内部文档；外部 setDocument 换入的文档归调用方
           （P0-28：与 Qt 相同的非接管语义）。 */
        if (self->m_textDocOwned)
            XClassDelete((XClass*)self->m_textDoc);
        self->m_textDoc = NULL;
    }
#endif
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XTextControl_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTextControl)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXTextControl_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXTextControl_objectEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTextControl_deinit);
    return XVTABLE_DEFAULT;
}

void XTextControl_init(XTextControl* self)
{
    XPalette palette;
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XTextControl);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    /* 行数组：初始单空行（对标空 QTextDocument 的单空块）。 */
    self->m_lineCap = XTC_CAP_GROW;
    self->m_lines = (XTextControlLine*)XMalloc_System(
        (size_t)self->m_lineCap * sizeof(XTextControlLine));
    if (self->m_lines)
        XMemset(self->m_lines, 0,
                (size_t)self->m_lineCap * sizeof(XTextControlLine));
    self->m_lineCount = 1;
    /* 属性缺省（对标 QWidgetTextControlPrivate::init）。 */
    self->m_interactionFlags =
        (int)XTextControlInteraction_TextEditorInteraction;
    self->m_acceptRichText = true;
    self->m_dragEnabled = true;
    self->m_cursorWidth = 1;
    self->m_isEnabled = true;
    self->m_undoEnabled = true; /* 对标 init：undoRedoEnabled = 可编辑。 */
    self->m_cursorBlinkTimer = XTIMER_INVALID_ID;
    self->m_tripleClickTimer = XTIMER_INVALID_ID;
    self->m_wordSelStart = -1;
    self->m_wordSelEnd = -1;
    self->m_blockSelStart = -1;
    self->m_blockSelEnd = -1;
    self->m_dndFeedbackPos = -1;
    self->m_lineHeight = XTC_DEFAULT_LINE_HEIGHT;
    self->m_lineAscent = XTC_DEFAULT_BASELINE;
    /* 软换行缺省（对标 QPlainTextEdit 默认：WidgetWidth +
       QTextOption::WordWrap；textWidth 未设置（<=0）时不折行）。 */
    self->m_lineWrapMode = (int)XTextControlLineWrap_WidgetWidth;
    self->m_wordWrapMode = (int)XTextControlWrap_WordWrap;
    /* 定宽换行宽度/列数缺省 0（对标 QTextEdit::lineWrapColumnOrWidth
       缺省值 0，qtextedit.cpp:90）。 */
    self->m_lineWrapColumnOrWidth = 0;
    self->m_layoutValid = false;
    /* 外观覆盖缺省（0=未覆盖：正文用调色板 Text、无文本底色）；
       对齐缺省左（对标 Qt 默认 AlignLeft）。 */
    self->m_textColorOverride = 0u;
    self->m_textBackgroundColorOverride = 0u;
    self->m_alignment = (int)XTextControlAlign_Left;
    XFont_init(&self->m_font);
#if XTEXTDOCUMENT_ON
    /* 当前插入字符格式：空字符格式起步（对标 QTextCursor 缺省
       QTextCharFormat：无任何属性），属性表随 set/merge 增长。 */
    XTextCharFormat_init(&self->m_charFormatSpec);
#endif
    /* 行度量跟随缺省字体实测值（与 setFont 末尾同式）。init 直填
       m_font 不走 setFont，若沿用上面两行编译期缺省 16/13，缺省轮廓
       字体实测行高 ≠ 16 ⇒ 绘制行带/行带裁剪/光标矩形全按 16px 走，
       文字与取样点（按实测行高-1 取）落在带外 ⇒ 文本底色/光标像素
       断言全空。setFont 的「度量或家族真变化才失效」闸此处不适用
       （初建时布局本就无效），直接赋值即可。 */
    {
        int ascent = XPainter_textAscent(&self->m_font);
        int descent = XPainter_textDescent(&self->m_font);
        if (ascent <= 0) ascent = XTC_DEFAULT_BASELINE;
        if (descent <= 0)
            descent = XTC_DEFAULT_LINE_HEIGHT - XTC_DEFAULT_BASELINE;
        self->m_lineAscent = ascent;
        self->m_lineHeight = (ascent + descent) > 0 ? ascent + descent
                                                    : XTC_DEFAULT_LINE_HEIGHT;
    }
    XPalette_init_default(&palette);
    XPalette_copy((XPalette*)&self->m_palette, &palette);
#if XTEXTDOCUMENT_ON
    self->m_textDoc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    self->m_textDocOwned = true; /* 内部默认文档：拥有并负责释放。 */
#endif
    xtc_notifyUndoRedo(self);
}

void XTextControl_init_2(XTextControl* self, const char* text)
{
    if (!self) return;
    XTextControl_init(self);
    XTextControl_setPlainText(self, text);
}

#if XTEXTDOCUMENT_ON
void XTextControl_init_3(XTextControl* self, XTextDocument* doc)
{
    if (!self) return;
    XTextControl_init(self);
    if (doc)
        XTextControl_setDocument(self, doc);
}
#endif

XTextControl* XTextControl_create_ex(XMemoryType memory)
{
    XTextControl* self = (XTextControl*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTextControl_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

#endif /* XTEXTCONTROL_ON */

#endif /* XGUI_ON */
