/**
 * @file       XTextDocumentLayout.c
 * @brief      XTextDocumentLayout 文档打印分页布局器实现（对标 Qt 6.8
 *             QAbstractTextDocumentLayout + QTextDocument::print 分页
 *             子集；行为对齐依据见同名头文件 @details，探针报告
 *             /tmp/w3b_probe/report2.txt）。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XTextDocumentLayout.h"

#if XTEXTDOCUMENT_ON

#include "XMemory.h"
#include "XString.h"
#include "XStringUtils.h"
#include "XPainter.h"
#include "XTextUtf8.h"

#include <string.h>

/* ==================== 常量 ==================== */

/* 水平对齐掩码（XTDAlignment 水平子集 = Qt::AlignHorizontal_Mask 0x000F；
 * XTextLayout.c 同值常量本地承载——该文件归 Text 域静态符号不外引）。 */
#define XTDL_ALIGN_HORIZONTAL_MASK 0x000F
/* 片段绘制文本的栈缓冲（超出降级堆；XTextEdit.c xte_paintFrag 同款）。 */
#define XTDL_SEG_STACK_BUF 512
/* 页眉/页脚占位展开输出上限（超出截断——页眉页脚是单行装饰文本）。 */
#define XTDL_HF_MAX 256
/* 缺省前景（黑；XTextEdit 片段缺省 fg 同款）。 */
#define XTDL_DEFAULT_FG 0xFF000000u

/** @brief 四舍五入到整数（对齐 Qt qRound：`int(d ± 0.5)`，qglobal.h）。
 * @details 基线位移是 double（百分比 × 字体高），绘制面是整数基线；
 *          本文件不引 math.h，手写两分支与 Qt qRound 同式。 */
static int xtdl_round(double v)
{
    return v >= 0.0 ? (int)(v + 0.5) : (int)(v - 0.5);
}

/**
 * @brief      ［T1］文档内容内边距（对标 Qt 6.8 `documentMargin` 的排版消费）。
 * @details    Qt 的 `QTextDocument::setDocumentMargin`（qtextdocument.cpp:
 *             776-790）**不是**纯存值属性：它把值写进文档**根 frame 的
 *             margin**（`format.setMargin(margin); root->setFrameFormat(format)`）
 *             并触发整篇重排。QTextDocumentLayout 随后在排版时读该根 frame
 *             margin 作为内容区四向内缩：
 *             - 内容起点 `layoutStruct.y = fd->topMargin + border + padding`
 *               （qtextdocumentlayout.cpp:3005）⇒ 首行顶 = documentMargin；
 *             - 可用宽 `newContentsWidth = frameWidth - 2*(border+padding)
 *               - leftMargin - rightMargin`（:2967-2968）⇒ 每侧内缩一次；
 *             - 换页界 `pageBottom = (page+1)*pageHeight - pageBottomMargin`
 *               （:3023，pageBottomMargin = fd->effectiveBottomMargin）
 *               ⇒ 页内容底界也内缩；
 *             - 文档尺寸 `fd->size.width = actualWidth + marginWidth`
 *               （:3057，marginWidth = 2*(border+padding)+left+right）、
 *               `fd->size.height = ... + bottomMargin`（:3053）
 *               ⇒ 尺寸含两侧 margin。
 *             **本类口径**：布局器没有 frame 概念，documentMargin 作为
 *             「内容区四向内缩」独立承载（**不动页边距 m_margin\***——那是
 *             打印边距，与 Qt 的 QPageLayout 边距同层；两者叠加，与 Qt
 *             print 的「纸张边距外再叠文档内边距」同构）。无文档（借用档
 *             布局器）或负值按 Qt 原样消费（负 margin 会扩内容区，
 *             探针 setDocumentMargin(-3) 原样返回）。整型化按 qRound。
 */
static int xtdl_documentMargin(const XTextDocumentLayout* self)
{
    if (!self || !self->m_document) return 0;
    return xtdl_round(XTextDocument_documentMargin(self->m_document));
}

/** @brief 反初始化虚槽前置声明（class_init 槽位引用；XTextLayout 同款）。 */
static void VXTextDocumentLayout_deinit(XTextDocumentLayout* self);

/* ==================== 块布局上下文 ==================== */

/**
 * @brief      单块的布局上下文（常驻至下次重建；头文件以 opaque 前置
 *             声明承载公开字段 m_blockLayouts）。
 * @details    m_text = 块各文本片段 toUtf8 顺序拼接（图片片段无文本、
 *             不占字节）；m_fragOff[i] = 片段 i 首字节（末片段尾 = 文本
 *             长）——绘制时把行字节区间映射回片段的依据。
 */
typedef struct XtdlBlockCtx
{
    XTextLayout* m_lay;   /**< 块布局器（create_ex 堆实例，拥有）。 */
    char* m_text;         /**< 块拼接文本 UTF-8（拥有）。 */
    int* m_fragOff;       /**< 片段起始字节表（拥有；条目 = 片段数）。 */
    int m_fragCount;      /**< 片段数（= m_fragOff 条目）。 */
    int m_textLen;        /**< 块拼接文本字节长（不含 NUL）。 */
    int m_indentPx;       /**< 块列表缩进 px（= indentLevel ×
                               XTextDocument_indentWidth，>=0；断行宽
                               扣减与行表 x/宽平移的单一来源）。 */
} XtdlBlockCtx;

/* ==================== 片段字体（XTextEdit 同口径） ==================== */

/**
 * @brief      片段生效字体：基础字体 + 内联字号/斜体/上下标缩放。
 * @details    fontPointSize > 0 时按框架唯一换算点转像素字号（对标
 *             QTextCharFormat 字号；XTextEdit.c xte_fragPixelSize 同款）。
 *             上下标字号缩至 **2/3**（Qt 6.8 原文
 *             qtextengine.cpp:2249-2256：`font.setPointSize((font.pointSize()
 *             * 2) / 3)` / `font.setPixelSize((font.pixelSize() * 2) / 3)`
 *             ——整数除法，本函数逐字对齐；框架字号载体像素优先、点尺寸
 *             回落，与 painterBitmapScaleForTable 的取用序一致）。
 *             **缩字号同时是基线偏移的字高来源**：Qt 的基线位移用
 *             `fe->ascent()+fe->descent()`（qtextlayout.cpp:2747-2748，
 *             fe 取自 `eng->font(si)` 即本函数同款已缩放字体），故绘制
 *             字体与位移量必须同一字体——不能拿正文字体高去抬小字。
 *             粗体是**伪粗体**（绘制段 +1px 双描边，位图/轮廓字库无
 *             粗体字形时的加粗近似，XTextEdit 同款），不落字体。
 * @param      out 输出字体（可为未 init 栈壳——本函数先 XFont_init 给
 *             生命周期再 XClassCopy（XTextLayout_font 同款配对）；**不
 *             init 直拷会炸**：未初始化栈壳的 vtable 是随机垃圾，
 *             VXFont_copy 判「已有生命周期」走释放旧串路径（2026-11-16
 *             XTextPrint.drawContinuousAndFragments 段错误实锅，
 *             XClass_delete_base 释放野指针 0x3d0910）。
 */
static void xtdl_fragFont(const XFont* base, const XTDFragment* f,
                          XFont* out)
{
    if (!out) return;
    XFont_init(out);
    if (!base) return;
    XClassCopy(out, (const XClass*)base);
    if (f && f->fmt.fontPointSize > 0) {
        int px = XPainter_fontPixelSize(f->fmt.fontPointSize);
        if (px > 0) XFont_setPixelSize(out, px);
    }
    if (f && f->fmt.italic) XFont_setItalic(out, true);
    /* [SP-05 2026-12-05] 片段格式的上划线/字距/词距落到绘制字体：
     * XPainter_drawText 的软件路径按 XFont 标志补画上划线
     * （painterDrawStrikeOverline，XPainter.c:21092-21109）并在逐字形
     * 步进上附加字距/词距（painterFontExtraAdvance，XPainter.c:15663-
     * 15692；GPU 快路径遇装饰/字距自动降级软件光栅，:16394-16401）。
     * 未设位不落字体（回落 XFont 缺省，与 Qt hasProperty 语义一致）。 */
    if (f && f->fmt.overline) XFont_setOverline(out, true);
    if (f && f->fmt.letterSpacingSet) {
        XFont_setLetterSpacingType(
            out, f->fmt.letterSpacingAbsolute ? XFont_AbsoluteSpacing
                                              : XFont_PercentageSpacing);
        XFont_setLetterSpacing(out, f->fmt.letterSpacingValue);
    }
    if (f && f->fmt.wordSpacingSet)
        XFont_setWordSpacing(out, f->fmt.wordSpacingValue);
    /* 上下标 2/3 字号（qtextengine.cpp:2249-2256 整数除法原文）。 */
    if (f && (f->fmt.superScript || f->fmt.subScript)) {
        int px = XFont_pixelSize(out);
        if (px > 0) {
            int scaled = (px * 2) / 3;
            XFont_setPixelSize(out, scaled > 0 ? scaled : 1);
        } else {
            int pt = XFont_pointSize(out);
            if (pt > 0) {
                int scaled = (pt * 2) / 3;
                XFont_setPointSize(out, scaled > 0 ? scaled : 1);
            }
        }
    }
}

/* ==================== 页眉页脚占位展开 ==================== */

/**
 * @brief      展开页眉/页脚文本占位（%p=当前页号 1 起、%P=总页数）。
 * @param      dst 输出缓冲（容量 XTDL_HF_MAX+1；NULL 忽略）。
 * @param      src 模板文本（借用；NULL 按空串）。
 * @param      page 当前页号（0 起；展开为 page+1）。
 * @param      pageCount 总页数（>=1）。
 * @return     dst（方便链式取 strlen；dst NULL 返回 NULL）。
 */
static char* xtdl_expandPlaceholders(char* dst, const char* src, int page,
                                     int pageCount)
{
    int out = 0;
    if (!dst) return NULL;
    if (!src) src = "";
    for (; *src && out < XTDL_HF_MAX; ++src) {
        if (src[0] == '%' && (src[1] == 'p' || src[1] == 'P')) {
            int v = src[1] == 'p' ? page + 1 : pageCount;
            /* 整数十进制展开（上限内截断由循环条件兜住）。 */
            int digits = 1;
            int t = v / 10;
            while (t > 0) { ++digits; t /= 10; }
            t = v;
            {
                char num[16];
                int i;
                for (i = digits - 1; i >= 0; --i) {
                    num[i] = (char)('0' + (t % 10));
                    t /= 10;
                }
                num[digits] = '\0';
                for (i = 0; num[i] && out < XTDL_HF_MAX; ++i)
                    dst[out++] = num[i];
            }
            ++src; /* 吃掉占位第二字符。 */
        } else {
            dst[out++] = src[0];
        }
    }
    dst[out] = '\0';
    return dst;
}

/* ==================== 行表登记 ==================== */

/** @brief 全局行表条目入表（容量倍增；失败 false 保持脏）。 */
static bool xtdl_pushRow(XTextDocumentLayout* self, int blockIndex,
                         int rowInBlock, int yAbs, int pageIndex,
                         const XTextLayoutLine* line)
{
    if (self->m_rowCount >= self->m_rowCap) {
        int newCap = self->m_rowCap > 0 ? self->m_rowCap * 2 : 32;
        XTextDocLayoutRow* grown = (XTextDocLayoutRow*)XRealloc_System(
            self->m_rows, (size_t)newCap * sizeof(XTextDocLayoutRow));
        if (!grown) return false;
        self->m_rows = grown;
        self->m_rowCap = newCap;
    }
    {
        XTextDocLayoutRow* r = &self->m_rows[self->m_rowCount];
        r->m_blockIndex = blockIndex;
        r->m_rowInBlock = rowInBlock;
        r->m_yAbs = yAbs;
        r->m_pageIndex = pageIndex;
        r->m_line = *line;
        ++self->m_rowCount;
    }
    return true;
}

/* ==================== 块上下文管理 ==================== */

/** @brief 释放一个块上下文载荷（实例与文本；数组壳由调用方管）。 */
static void xtdl_freeBlockCtx(XtdlBlockCtx* ctx)
{
    if (!ctx) return;
    if (ctx->m_lay) XClassDelete((XClass*)ctx->m_lay);
    ctx->m_lay = NULL;
    if (ctx->m_text) XFree_System(ctx->m_text);
    ctx->m_text = NULL;
    if (ctx->m_fragOff) XFree_System(ctx->m_fragOff);
    ctx->m_fragOff = NULL;
    ctx->m_fragCount = 0;
    ctx->m_textLen = 0;
    ctx->m_indentPx = 0;
}

/**
 * @brief      重建全部块上下文（块文本拼接 + 每块 XTextLayout 装配）。
 * @details    装配口径（任务书「逐块用 W1 的 XTextLayout」）：块文本
 *             setText_utf8、setFont 基础字体、setTextOption **块级对齐
 *             覆盖**（XTDBlock.alignment 水平位非 0 时替换选项水平位，
 *             垂直位不消费）、setLineWidth 可用宽（页宽-左右边距-两侧
 *             documentMargin，<=0 = 不软换行，XTextLayout 同语义）。断行/
 *             制表/对齐/justify 全由 XTextLayout 兑现（任务书第 5 条）。
 *             **列表缩进真消费**（对齐 Qt 6.8 `QTextDocumentLayout`）：
 *             每块可用宽再扣 `indentLevel × XTextDocument_indentWidth`
 *             （qtextdocumentlayout.cpp:842-859 blockIndent()；
 *             :3448-3450 的排版左界 = x_left + indent、右界 =
 *             x_right - indent），缩进值存进块上下文供行表登记平移。
 * @return     成功 true；分配失败 false（保持脏）。
 */
static bool xtdl_rebuildBlockCtxs(XTextDocumentLayout* self)
{
    XTextDocument* doc = self->m_document;
    int n = doc ? XTextDocument_blockCount(doc) : 0;
    int i;
    int dm = xtdl_documentMargin(self);
    int availW = (int)(self->m_pageWidth - self->m_marginLeft -
                       self->m_marginRight) - 2 * dm;

    /* 释放多余上下文（块数变少 / 文档切换）。 */
    for (i = n; i < self->m_blockLayoutCount; ++i)
        xtdl_freeBlockCtx(&self->m_blockLayouts[i]);
    self->m_blockLayoutCount = n > 0 ? n : 0;

    for (i = 0; i < n; ++i) {
        XtdlBlockCtx* ctx = &self->m_blockLayouts[i];
        const XTDBlock* blk = XTextDocument_findBlockByNumber(doc, i);
        const XTDFragment* frags = blk ? blk->fragments : NULL;
        int fragCount = blk ? (int)blk->fragmentCount : 0;
        int len = 0;
        int j;

        /* 列表缩进（Qt 6.8 qtextdocumentlayout.cpp:842-859 blockIndent()
         * = indent × document->indentWidth()；:3448-3450 行左界 =
         * layoutStruct->x_left + indent、右界 = x_right - indent）。
         * 这里的 indentPx 同时是「断行宽扣减」与「行表 x/宽平移」的
         * 单一来源（后者在 xtdl_rebuild 登记行时消费）。负 indentLevel
         * 或负 indentWidth 一律按 0——左缩进不得越过内容左缘。 */
        ctx->m_indentPx = 0;
        if (blk && doc && blk->indentLevel > 0) {
            double indentPx = (double)blk->indentLevel *
                              XTextDocument_indentWidth(doc);
            if (indentPx > 0.0) ctx->m_indentPx = xtdl_round(indentPx);
        }

        if (!ctx->m_lay) {
            ctx->m_lay = XTextLayout_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
            if (!ctx->m_lay) return false;
        }
        /* 块文本拼接 + 片段起始表（先量后拷，两遍成零 realloc 抖动）。 */
        for (j = 0; j < fragCount; ++j) {
            const char* t = XString_toUtf8(frags[j].text);
            len += t ? (int)XStrlen(t) : 0;
        }
        if (!ctx->m_text || len + 1 > ctx->m_textLen + 1) {
            char* grown = (char*)XRealloc_System(
                ctx->m_text, (size_t)(len + 1 > 64 ? len + 1 : 64));
            if (!grown) return false;
            ctx->m_text = grown;
        }
        if (fragCount != ctx->m_fragCount) {
            int* grown = (int*)XRealloc_System(
                ctx->m_fragOff,
                (size_t)(fragCount > 0 ? (size_t)fragCount : 1) *
                    sizeof(int));
            if (!grown) return false;
            ctx->m_fragOff = grown;
            ctx->m_fragCount = fragCount;
        }
        {
            int off = 0;
            for (j = 0; j < fragCount; ++j) {
                const char* t = XString_toUtf8(frags[j].text);
                int tl = t ? (int)XStrlen(t) : 0;
                ctx->m_fragOff[j] = off;
                if (tl > 0 && !frags[j].image) {
                    XMemcpy(ctx->m_text + off, t, (size_t)tl);
                    off += tl;
                }
            }
            ctx->m_text[off] = '\0';
            ctx->m_textLen = off;
        }
        /* 装配块布局器（块级对齐覆盖水平位）。 */
        XTextLayout_setText_utf8(ctx->m_lay, ctx->m_text, ctx->m_textLen);
        XTextLayout_setFont(ctx->m_lay, &self->m_font);
        {
            XTextOption opt = self->m_option;
            int blkAlign = blk ? blk->alignment : 0;
            blkAlign &= XTDL_ALIGN_HORIZONTAL_MASK;
            if (blkAlign != 0) {
                opt.m_alignment &= ~XTDL_ALIGN_HORIZONTAL_MASK;
                opt.m_alignment |= blkAlign;
            }
            XTextLayout_setTextOption(ctx->m_lay, &opt);
        }
        {
            /* 断行宽 = 可用宽 - 缩进（Qt :3448-3450 的 right-left）；
             * 扣到 0 即「不软换行」下限（XTextLayout <=0 同语义）。 */
            int blkAvailW = availW - ctx->m_indentPx;
            if (blkAvailW < 0) blkAvailW = 0;
            XTextLayout_setLineWidth(ctx->m_lay, blkAvailW);
        }
    }
    return true;
}

/** @brief 块上下文存储扩容（容量倍增；新增槽位清零，/RTC1 铁律）。 */
static bool xtdl_ensureBlockCtxCap(XTextDocumentLayout* self, int n)
{
    int oldCap;
    int newCap;
    XtdlBlockCtx* grown;
    if (n <= self->m_blockLayoutCap) return true;
    oldCap = self->m_blockLayoutCap;
    newCap = oldCap > 0 ? oldCap : 16;
    while (newCap < n) newCap *= 2;
    grown = (XtdlBlockCtx*)XRealloc_System(
        self->m_blockLayouts, (size_t)newCap * sizeof(XtdlBlockCtx));
    if (!grown) return false;
    self->m_blockLayouts = grown;
    self->m_blockLayoutCap = newCap;
    XMemset(self->m_blockLayouts + oldCap, 0,
            sizeof(XtdlBlockCtx) * (size_t)(newCap - oldCap));
    return true;
}

/* ==================== 行表重建（分页主循环） ==================== */

/**
 * @brief      本布局器当前**能否排版**（对标 Qt 6.8
 *             `QTextDocumentPrivate::canLayout()`）。
 * @details    Qt 原文（qtextdocument_p.h:298）：
 *                  `bool canLayout() const { return layoutEnabled &&
 *                                          !pageSize.isNull(); }`
 *             两项条件：
 *             ① `layoutEnabled` ⇒ 文档的 `XTextDocument_isLayoutEnabled`
 *                （Qt `QTextDocument::isLayoutEnabled`，qtextdocument.cpp:
 *                688-691）；
 *             ② `!pageSize.isNull()` ⇒ 页面尺寸**非空**。Qt 的
 *                `QSizeF::isNull()` ⇔ 宽与高**同时**为 0
 *                （qsize.h：`isNull() { return w == 0 && h == 0; }`）；
 *                Qt 的 pageSize 缺省是 `QSizeF(-1,-1)` ⇒ 非 null
 *                ⇒ 缺省可排版。本框架 pageSize 由文档转发
 *                `XTextDocument_pageSize`（= (textWidth, pageHeight)，
 *                缺省 (-1,-1)，XTextDocument.c:7392-7399）⇒ 语义与
 *                Qt 同构，缺省同样「非 null」。
 *
 *             **Qt 消费点**（本闸的落点依据）：
 *             - `QTextDocumentLayout::documentChanged`
 *               （qtextdocumentlayout.cpp:3768-3771）：`canLayout()`
 *               为假 ⇒ **提前返回**，文档变更**不重排**（先清块布局，
 *               再 return）；
 *             - `blockBoundingRect`（:4115）/ `frameBoundingRect`
 *               （:4086）/ `tableBoundingRect`（:4059）：canLayout 为假
 *               ⇒ 返回**空矩形**。
 *             ⇒ 「关掉布局 ⇒ 文档不再重排」是 Qt 的既定语义；本框架
 *             此前 `m_layoutEnabled` 只有 getter/clone 读，排版路径
 *             一律不查 ⇒ 关掉后照排照画（审计缺口）。
 *
 *             本机 Qt 6.8.0 offscreen 探针实测（/tmp/qtprobe）：
 *             - 排过版后 `setLayoutEnabled(false)`：`documentSize()`
 *               **保留上次值**（71.4375×62 不变）、`blockBoundingRect`
 *               变 (0,0,0,0)；
 *             - `setPageSize(QSizeF(0,0))`（pageSize 为 null）：从未排过
 *               版 ⇒ `documentSize()` 为 (0,0)。
 */
static bool xtdl_canLayout(const XTextDocumentLayout* self)
{
    const XTextDocument* doc;
    XSizeF page;
    if (!self) return false;
    doc = self->m_document;
    /* **无文档**（借用档布局器在文档析构后被解绑——框架扩展态，Qt 侧
     * QAbstractTextDocumentLayout 恒有文档，无对应语义）：无从判
     * canLayout ⇒ **放行**，保持改前口径「行表空、页数 1、尺寸 0」
     * （Test/QtAlign/XTextPrintAlignTest.c 的「NULL 文档」段与
     * Test/QtAlign/XTextDocumentApiAlignTest.c 的借用档用例都锁这条）。 */
    if (!doc) return true;
    if (!XTextDocument_isLayoutEnabled(doc)) return false;
    page = XTextDocument_pageSize(doc);
    if (page.width == 0.0f && page.height == 0.0f) return false; /* isNull */
    return true;
}

/**
 * @brief      重建全局行表 + 页数/尺寸（脏标记置位时的唯一入口）。
 * @details    分页主循环（Qt qtextdocumentlayout.cpp:3604-3605 非懒路径
 *             断页判定 + newPage :121-123 的逐值复刻，探针 report2.txt
 *             逐行配对）：
 *             - 首行顶 = 上边距；块间距 0（块格式无 margins 字段，
 *               layoutBlock 的合并式 :2905-2912 在本子集恒 0）；
 *             - 换页判定：`y + 行高 > pageBottom 且 页内容高 >= 行高`
 *               ⇒ 行挪新页顶（**行永不劈开**——行级断页）；页内容高
 *               不足一行高时**不换页**（:3557-3558 contentHeight >=
 *               lineBreakHeight 守卫，探针 tiny 实测行留页 0）；
 *             - newPage 的 y **只进不退**（Qt :122 `y = qMax(y, …)`）：
 *               守卫挡下后 y 可能已越过 pageBottom 深入后页，后续短行
 *               换页时 max 保证不回退到新页顶（子集边界登记：「行放不
 *               下一页高」的文档里，被挡行之后的短行的落点与 Qt 同式
 *               ——探针 tiny 单行无后续行，docH=28 两侧一致）；
 *             - 页数与布局解耦（Qt dynamicPageCount :3963-3969）：
 *               ceil(文档高 / 页高)，页高 <=0 恒 1——「行放不下一页
 *               高」时布局不换页而页数仍按除法（探针 tiny：docH=28、
 *               页高 12 ⇒ 3 页，行只在页 0）；
 *             - 文档高 = 末行底 + 下边距（含页跳空隙）；文档宽 =
 *               max(可用宽, 最宽行右缘) + 左右边距（Qt fd->size.width =
 *               qMax(newContentsWidth, contentsWidth) + marginWidth，
 *               :3044/:3057；页宽 <=0 取后者）。
 * @return     成功 true；分配失败 false（保持脏）。
 */
static bool xtdl_rebuild(XTextDocumentLayout* self)
{
    XTextDocument* doc = self->m_document;
    double pageH = self->m_pageHeight;
    bool paginated = pageH > 0.0;
    int dm = xtdl_documentMargin(self); /* [T1] 文档内边距（无文档 0）。 */
    int mtI = (int)self->m_marginTop + dm;
    int mbI = (int)self->m_marginBottom + dm;
    int mlI = (int)self->m_marginLeft + dm;
    int mrI = (int)self->m_marginRight + dm;
    int availW = (int)(self->m_pageWidth - self->m_marginLeft -
                       self->m_marginRight) - 2 * dm; /* 与 rebuildBlockCtxs 同式。 */
    int pageHI = (int)pageH;
    int contentHPage = paginated ? pageHI - mtI - mbI : 0;
    int pageBottom = paginated ? pageHI - mbI : 0;
    int page = 0;
    int y = mtI;
    int maxRightInner = 0; /* 最宽行右缘（frame 内容区坐标，不含左右边距
                              ——Qt contentsWidth 口径 :3597）。 */
    int n;
    int b;
    int i;
    /* [B25-③ 2026-11-21] canLayout 闸（对标 Qt 6.8
     * QTextDocumentLayout::documentChanged 的提前返回，
     * qtextdocumentlayout.cpp:3768-3771：`if (!d->docPrivate->canLayout())
     * return;` —— canLayout 为假时**文档变更不重排**）。
     * 本层等价口径：**不重建行表、保留上次几何**（Qt 探针实测：关闭
     * layoutEnabled 后 documentSize 保留上次值）。
     * 这里是「重建实现」自身的兜底闸（正常路径由惰性入口
     * `XTextDocumentLayout_ensureLayout` 先挡——那里还要保证
     * **不阻断绘制路径**：Qt 的 QTextDocumentLayout::draw 不看
     * canLayout，闸住时仍画既有布局）。 */
    if (!xtdl_canLayout(self)) return false;
    if (!xtdl_ensureBlockCtxCap(self, doc ? XTextDocument_blockCount(doc)
                                          : 0))
        return false;
    if (!xtdl_rebuildBlockCtxs(self)) return false;

    self->m_rowCount = 0;
    n = self->m_blockLayoutCount;
    maxRightInner = 0;
    for (b = 0; b < n; ++b) {
        XtdlBlockCtx* ctx = &self->m_blockLayouts[b];
        int lines;
        if (!XTextLayout_ensureLayout(ctx->m_lay)) return false;
        lines = XTextLayout_lineCount(ctx->m_lay);
        for (i = 0; i < lines; ++i) {
            XTextLayoutLine line;
            int rowH;
            if (!XTextLayout_lineAt(ctx->m_lay, i, &line)) return false;
            /* 列表缩进叠加到行表（Qt 6.8 :3575 `line.setPosition(
             * left - layoutStruct->x_left, …)`，left 已含 blockIndent，
             * 即行起笔相对内容左缘右移 indent）：m_x 右移、m_width
             * 扣减缩进（>=0）。行右缘 = (x+indent) + (w-indent) = x+w
             * 不变 ⇒ 右对齐/居中在缩进后的可用区内落点与 Qt 同式。 */
            if (ctx->m_indentPx > 0) {
                line.m_x += ctx->m_indentPx;
                line.m_width -= ctx->m_indentPx;
                if (line.m_width < 0) line.m_width = 0;
            }
            rowH = line.m_height > 0 ? line.m_height : 1;
            /* 换页判定（行级断页 :3604-3605；行高超过页内容高时不换页
             * 守卫 :3557-3558）。newPage 的 y **只进不退**（qMax，
             * qtextdocumentlayout.cpp:122）：守卫挡下后 y 可能已越过
             * pageBottom 深入后页，后续短行换页时不得回退到新页顶。 */
            while (paginated && y + rowH > pageBottom &&
                   contentHPage >= rowH) {
                int newTop;
                ++page;
                newTop = page * pageHI + mtI;
                if (newTop > y) y = newTop;
                pageBottom = (page + 1) * pageHI - mbI;
            }
            if (!xtdl_pushRow(self, b, i, y, paginated ? page : 0, &line))
                return false;
            {
                int right = line.m_x + line.m_width;
                if (right > maxRightInner) maxRightInner = right;
            }
            y += rowH;
        }
    }
    /* 尺寸（Qt documentSize 口径，探针逐值吻合）。 */
    self->m_contentHeight = y + (self->m_marginBottom > 0.0
                                 ? (int)self->m_marginBottom
                                 : 0) + dm; /* [T1] 底侧含 documentMargin。 */
    self->m_maxRightInner = maxRightInner;
    if (self->m_pageWidth > 0.0) {
        /* 宽 = max(可用宽, 最宽行右缘) + 左右边距（Qt
         * fd->size.width = qMax(newContentsWidth, contentsWidth) +
         * marginWidth，qtextdocumentlayout.cpp:3044/:3057——**真 max**：
         * 病态组合「页宽>0 且左右边距之和 >= 页宽」（availW<=0 ⇒ 不软
         * 换行 ⇒ 行可越页宽）下宽度随内容走，与 Qt 同口径。
         * [T1] mlI/mrI 已含 documentMargin ⇒ 尺寸两侧各含一次。 */
        int contentW = availW > 0 ? availW : 0;
        int inner = maxRightInner > contentW ? maxRightInner : contentW;
        self->m_contentWidth = inner + mlI + mrI;
    } else {
        /* [T1] 无页宽（nowrap）：行 x 相对内容左缘，尺寸须容纳
         * 「左内缩 + 最宽行 + 右内缩」（Qt 同式 size.width =
         * actualWidth + marginWidth，:3057）。 */
        self->m_contentWidth = maxRightInner + mlI + mrI;
    }
    /* 页数 = ceil(文档高 / 页高)，页高 <=0 恒 1。 */
    if (paginated) {
        double q = (double)self->m_contentHeight / pageH;
        self->m_pageCount = (int)(q + 0.999999);
        if (self->m_pageCount < 1) self->m_pageCount = 1;
    } else {
        self->m_pageCount = 1;
    }
    self->m_lastRevision =
        doc ? XTextDocument_revision(doc) : 0;
    return true;
}

/* ==================== 生命周期 ==================== */

XVtable* XTextDocumentLayout_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTextDocumentLayout)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTextDocumentLayout_deinit);
    return XVTABLE_DEFAULT;
}

void XTextDocumentLayout_init(XTextDocumentLayout* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XTextDocumentLayout);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    XFont_init(&self->m_font);
    XTextOption_init(&self->m_option);
    self->m_pageWidth = -1.0;  /* Qt QTextDocument 缺省 pageSize (-1,-1)。 */
    self->m_pageHeight = -1.0;
    self->m_dirty = true;
}

XTextDocumentLayout* XTextDocumentLayout_create_ex(XMemoryType memory)
{
    XTextDocumentLayout* self =
        (XTextDocumentLayout*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTextDocumentLayout_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

static void VXTextDocumentLayout_deinit(XTextDocumentLayout* self)
{
    int i;
    if (!self) return;
    for (i = 0; i < self->m_blockLayoutCount; ++i)
        xtdl_freeBlockCtx(&self->m_blockLayouts[i]);
    self->m_blockLayoutCount = 0;
    if (self->m_blockLayouts) XFree_System(self->m_blockLayouts);
    self->m_blockLayouts = NULL;
    self->m_blockLayoutCap = 0;
    if (self->m_rows) XFree_System(self->m_rows);
    self->m_rows = NULL;
    self->m_rowCount = 0;
    self->m_rowCap = 0;
    if (self->m_headerText) XFree_System(self->m_headerText);
    self->m_headerText = NULL;
    if (self->m_footerText) XFree_System(self->m_footerText);
    self->m_footerText = NULL;
    self->m_document = NULL;
    self->m_dirty = false;
    XClassDeinit((XClass*)&self->m_font);
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

/* ==================== 输入面 ==================== */

void XTextDocumentLayout_setDocument(XTextDocumentLayout* self,
                                     XTextDocument* doc)
{
    if (!self) return;
    if (self->m_document == doc) return;
    self->m_document = doc;
    self->m_dirty = true; /* 文档切换：块上下文全量重建。 */
}

XTextDocument* XTextDocumentLayout_document(const XTextDocumentLayout* self)
{
    return self ? self->m_document : NULL;
}

void XTextDocumentLayout_setPageSize(XTextDocumentLayout* self, XSizeF size)
{
    if (!self) return;
    self->m_pageWidth = (double)size.width;
    self->m_pageHeight = (double)size.height;
    self->m_dirty = true;
}

XSizeF XTextDocumentLayout_pageSize(const XTextDocumentLayout* self)
{
    XSizeF s;
    s.width = self ? (float)self->m_pageWidth : -1.0f;
    s.height = self ? (float)self->m_pageHeight : -1.0f;
    return s;
}

void XTextDocumentLayout_setPageMargins(XTextDocumentLayout* self,
                                        double left, double top,
                                        double right, double bottom)
{
    if (!self) return;
    self->m_marginLeft = left;
    self->m_marginTop = top;
    self->m_marginRight = right;
    self->m_marginBottom = bottom;
    self->m_dirty = true;
}

void XTextDocumentLayout_pageMargins(const XTextDocumentLayout* self,
                                     double* left, double* top,
                                     double* right, double* bottom)
{
    if (left) *left = self ? self->m_marginLeft : 0.0;
    if (top) *top = self ? self->m_marginTop : 0.0;
    if (right) *right = self ? self->m_marginRight : 0.0;
    if (bottom) *bottom = self ? self->m_marginBottom : 0.0;
}

void XTextDocumentLayout_setFont(XTextDocumentLayout* self, const XFont* font)
{
    XFont f;
    if (!self) return;
    if (font) {
        XMemcpy(&f, font, sizeof(XFont));
    } else {
        XFont_init(&f);
    }
    /* 深拷贝（XTextLayout_setFont 同款：XClassCopy 为 self 深拷贝新串）。 */
    XClassDeinit((XClass*)&self->m_font);
    XFont_init(&self->m_font);
    XClassCopy(&self->m_font, &f);
    self->m_dirty = true;
}

void XTextDocumentLayout_font(const XTextDocumentLayout* self, XFont* out)
{
    if (!out) return;
    if (!self) {
        XFont_init(out);
        return;
    }
    XFont_init(out);
    XClassCopy(out, (XClass*)&self->m_font);
}

void XTextDocumentLayout_setTextOption(XTextDocumentLayout* self,
                                       const XTextOption* option)
{
    if (!self) return;
    if (option) {
        self->m_option = *option;
    } else {
        XTextOption_init(&self->m_option);
    }
    self->m_dirty = true;
}

void XTextDocumentLayout_textOption(const XTextDocumentLayout* self,
                                    XTextOption* out)
{
    if (!out) return;
    if (!self) {
        XTextOption_init(out);
        return;
    }
    *out = self->m_option;
}

/** @brief 页眉/页脚文本公共落盘入口（拷贝 + 失效绘制；不改行表分页）。 */
static void xtdl_setHfText(char** slot, const char* utf8)
{
    int len;
    char* grown;
    if (!slot) return;
    len = utf8 ? (int)XStrlen(utf8) : 0;
    if (len <= 0) {
        if (*slot) XFree_System(*slot);
        *slot = NULL;
        return;
    }
    grown = (char*)XRealloc_System(*slot, (size_t)len + 1);
    if (!grown) return; /* 分配失败保持旧文本。 */
    XMemcpy(grown, utf8, (size_t)len);
    grown[len] = '\0';
    *slot = grown;
}

void XTextDocumentLayout_setHeaderText_utf8(XTextDocumentLayout* self,
                                            const char* utf8)
{
    if (!self) return;
    xtdl_setHfText(&self->m_headerText, utf8);
}

const char* XTextDocumentLayout_headerText_const(
    const XTextDocumentLayout* self)
{
    return self ? self->m_headerText : NULL;
}

void XTextDocumentLayout_setFooterText_utf8(XTextDocumentLayout* self,
                                            const char* utf8)
{
    if (!self) return;
    xtdl_setHfText(&self->m_footerText, utf8);
}

const char* XTextDocumentLayout_footerText_const(
    const XTextDocumentLayout* self)
{
    return self ? self->m_footerText : NULL;
}

/* ==================== 布局结果 ==================== */

bool XTextDocumentLayout_ensureLayout(XTextDocumentLayout* self)
{
    if (!self) return false;
    /* 文档修订号前进 ⇒ 行表失效（Qt documentChanged 通知的收敛版）。 */
    if (!self->m_dirty && self->m_document &&
        XTextDocument_revision(self->m_document) != self->m_lastRevision)
        self->m_dirty = true;
    if (!self->m_dirty) return true;
    /* [B25-③ 2026-11-21] canLayout 闸（见 xtdl_canLayout 的 Qt 依据）：
     * 闸住时**不重建、保留上次几何**，且**保持脏**（下方 rebuild 返回
     * false ⇒ m_dirty 不清）⇒ 闸重新打开（文档 setLayoutEnabled(true)
     * 会通知 documentChanged，见 XTextDocument.c 的 setLayoutEnabled）
     * 时仍会补排。Qt 对应：documentChanged 在 canLayout 为假时提前
     * 返回（qtextdocumentlayout.cpp:3768-3771），布局保留既有状态。 */
    if (!xtdl_canLayout(self)) return true;
    if (!xtdl_rebuild(self)) return false; /* 失败保持脏（惰性重试）。 */
    self->m_dirty = false;
    return true;
}

void XTextDocumentLayout_documentChanged(XTextDocumentLayout* self, int from,
                                         int charsRemoved, int charsAdded)
{
    if (!self) return;
    /* Qt：QAbstractTextDocumentLayout::documentChanged 后布局必须作废旧
     * 行表（qabstracttextdocumentlayout.h:80 纯虚；QTextDocumentLayout
     * 的实现直接标脏并重排，qtextdocumentlayout.cpp 的
     * QTextDocumentLayout::documentChanged）。本类为惰性布局 ⇒ 置脏即可，
     * 下次查询（ensureLayout）重建。 */
    (void)from;
    (void)charsRemoved;
    (void)charsAdded;
    self->m_dirty = 1;
}

double XTextDocumentLayout_idealWidth(XTextDocumentLayout* self)
{
    int ml;
    int mr;
    int dm;
    if (!self) return 0.0;
    (void)XTextDocumentLayout_ensureLayout(self);
    /* [T1] documentMargin 两侧计入（Qt idealWidth += marginWidth，
     * qtextdocumentlayout.cpp:3041-3043）。 */
    dm = xtdl_documentMargin(self);
    ml = (int)self->m_marginLeft + dm;
    mr = (int)self->m_marginRight + dm;
    /* 与 documentSize 同式（Qt idealWidth 同样含两侧 marginWidth）：
     * 无页宽档不再漏掉左内缩。 */
    return (double)(self->m_maxRightInner + ml + mr);
}

int XTextDocumentLayout_pageCount(XTextDocumentLayout* self)
{
    if (!self) return 0;
    (void)XTextDocumentLayout_ensureLayout(self);
    return self->m_pageCount;
}

XSizeF XTextDocumentLayout_documentSize(XTextDocumentLayout* self)
{
    XSizeF s;
    s.width = 0.0f;
    s.height = 0.0f;
    if (!self) return s;
    /* [B25-③ 2026-11-21] **不在此清零**：Qt 6.8 的
     * `QTextDocumentLayout::documentSize()`（qtextdocumentlayout.cpp:
     * 3984-3989）**不看 canLayout** —— 它报的是「当前布局的几何」。
     * 本机 Qt 6.8.0 offscreen 探针实测：
     * - 排过版后 `setLayoutEnabled(false)` ⇒ documentSize **保留上次值**
     *   （71.4375×62 不变），只有 `blockBoundingRect` 变 (0,0,0,0)；
     * - `setPageSize(QSizeF(0,0))`（pageSize 为 null）⇒ 从未排过版 ⇒
     *   documentSize 为 (0,0)。
     * 本层与之一致：canLayout 为假时**不重建、保留上次几何**
     * （m_contentWidth/m_contentHeight 不动）⇒ 排过版的报上次值、
     * 从未排过版的报 0×0。若在此清零会把「排过版后关闭」的口径改成
     * Qt 没有的行为（探针证据见 xtdl_canLayout 头注）。 */
    (void)XTextDocumentLayout_ensureLayout(self);
    s.width = (float)self->m_contentWidth;
    s.height = (float)self->m_contentHeight;
    return s;
}

int XTextDocumentLayout_rowCount(XTextDocumentLayout* self)
{
    if (!self) return 0;
    (void)XTextDocumentLayout_ensureLayout(self);
    return self->m_rowCount;
}

bool XTextDocumentLayout_rowAt(XTextDocumentLayout* self, int index,
                               XTextDocLayoutRow* out)
{
    if (!self) return false;
    (void)XTextDocumentLayout_ensureLayout(self);
    if (index < 0 || index >= self->m_rowCount) return false;
    if (out) *out = self->m_rows[index];
    return true;
}

/* ==================== 绘制 ==================== */

/**
 * @brief [SP-05b 2026-12-06] 片段绘制文本的大小写变换（就地，ASCII 子集）。
 * @details Qt 在 QTextEngine::Itemizer::generate（qtextengine.cpp:42-54）按
 *          QFont::Capitalization 改字形：AllUppercase/AllLowercase 标记整段，
 *          Capitalize 逐词首标记，SmallCaps 单独处理。X 无 QTextEngine，
 *          在**绘制取字**这一层落地可验证子集：AllUppercase/AllLowercase
 *          对 ASCII 字母就地转换；Capitalize 逐词首大写（词界=非字母，同
 *          QTextBoundaryFinder::Word 的 ASCII 近似）；SmallCaps 无小号大写
 *          字形 ⇒ 不硬造（登记 leftover）。非 ASCII（多字节 UTF-8）字节原样
 *          保留（避免破坏序列；中文大小写无关）。调用点 buf/heap 是可写副本，
 *          不触碰文档原文。
 * @return true=做了转换（调用点无需其它动作）。
 */
static bool xtdl_applyCapitalization(char* txt, uint32_t caps)
{
    int i;
    bool wordStart;
    if (!txt) return false;
    if (caps == 1u || caps == 2u) { /* AllUppercase / AllLowercase */
        for (i = 0; txt[i]; ++i) {
            char c = txt[i];
            if (caps == 1u && c >= 'a' && c <= 'z') txt[i] = (char)(c - 'a' + 'A');
            else if (caps == 2u && c >= 'A' && c <= 'Z') txt[i] = (char)(c - 'A' + 'a');
        }
        return true;
    }
    if (caps == 4u) { /* Capitalize：每个 ASCII 词首字母大写 */
        wordStart = true;
        for (i = 0; txt[i]; ++i) {
            char c = txt[i];
            if (c >= 'A' && c <= 'Z') { wordStart = false; continue; }
            if (c >= 'a' && c <= 'z') {
                if (wordStart) txt[i] = (char)(c - 'a' + 'A');
                wordStart = false;
            } else {
                wordStart = true; /* 非字母视为词界（ASCII 近似） */
            }
        }
        return true;
    }
    return false; /* MixedCase/SmallCaps：不改字形文本 */
}

/**
 * @brief      绘制一个片段段（行字节区间 × 片段区间的交集）。
 * @details    片段行内 x 经块布局器 colToX（对齐/justify/制表分摊已
 *             含——W1 行引擎单源）；格式应用：背景色铺行带、字色、
 *             伪粗体（+1px 双描边）、下划线（基线下 1px）、删除线
 *             （行高中线，XTextEdit.c xte_paintFrag 同款口径）。图片
 *             片段按 0 宽占位跳绘（子集边界，见头注）。
 *
 *             **上下标/基线偏移消费**（Qt 6.8 原文 qtextlayout.cpp:
 *             2731-2755 逐式对齐）：`itemBaseLine = 行基线`；
 *             `baseLineOffset = baselineOffset()/100` 先上移
 *             `height*baseLineOffset`（正上负下）；再对
 *             AlignSubScript 下移 `height*subScriptBaseline()/100`、
 *             AlignSuperScript 上移 `height*superScriptBaseline()/100`。
 *             `height = ascent+descent`（:2747-2748），字体取片段自身
 *             生效字体（上下标已按 qtextengine.cpp:2249-2256 缩 2/3）；
 *             本框架绘制面是整数基线，位移按 qRound 取整。
 *             **行高不参与**：位移只在绘制段做，行表/行 y 累计不受
 *             影响（Qt 同——探针 /tmp/b20_probe：super=0/100 的
 *             blockBoundingRect 高恒 24.000）。下划线/删除线随同一
 *             位移量平移（Qt 装饰画在位移后的基线上）；背景色仍铺
 *             行带（qtextlayout.cpp:2712 背景用未位移的行矩形）。
 */
static void xtdl_drawSeg(XTextDocumentLayout* self, XPainter* painter,
                         const XtdlBlockCtx* ctx, const XTDFragment* f,
                         int rowInBlock, const XTextLayoutLine* line,
                         int segStartByte, int segEndByte, int drawX,
                         int baselineY, int topY, double superPct,
                         double subPct, double baseOffPct)
{
    const XTextLayout* lay = ctx->m_lay;
    int colStart = segStartByte - line->m_start;
    int colEnd = segEndByte - line->m_start;
    int x0;
    int x1;
    int w;
    int lineH = line->m_height > 0 ? line->m_height : 1;
    char buf[XTDL_SEG_STACK_BUF];
    char* heap = NULL;
    char* txt;
    int segLen;
    uint32_t fg;
    XFont font;
    int drawBase;   /**< 位移后的绘制基线（上下标/基线偏移）。 */
    int baseShift;  /**< 位移量（装饰线随动；正文恒 0）。 */

    if (!f || colEnd <= colStart) return;
    if (f->image) return; /* 图片片段：0 宽占位（子集边界）。 */
    x0 = XTextLayout_colToX((XTextLayout*)lay, rowInBlock, colStart);
    x1 = XTextLayout_colToX((XTextLayout*)lay, rowInBlock, colEnd);
    w = x1 - x0;
    if (w <= 0) return;
    drawX += x0;
    segLen = segEndByte - segStartByte;
    if (segLen < (int)sizeof(buf)) {
        XMemcpy(buf, ctx->m_text + segStartByte, (size_t)segLen);
        buf[segLen] = '\0';
        txt = buf;
    } else {
        heap = (char*)XMalloc_System((size_t)segLen + 1);
        if (!heap) return;
        XMemcpy(heap, ctx->m_text + segStartByte, (size_t)segLen);
        heap[segLen] = '\0';
        txt = heap;
    }
    /* [SP-05b 2026-12-06] capitalization 绘制消费：在取字副本上做大小写
       变换（对齐 Qt qtextengine.cpp:2026-2062 按片段 capital 取字形；X 无
       QTextEngine，故直接变换绘制文本而非字形项）。SmallCaps/未设不改文本，
       不硬造小号大写字形。 */
    if (f && f->fmt.capitalizationSet)
        xtdl_applyCapitalization(txt, f->fmt.capitalization);
    if (f->fmt.bgColor != 0u) {
        XRect bg;
        bg.x = drawX;
        bg.y = topY;
        bg.width = w;
        bg.height = lineH;
        XPainter_fillRect(painter, &bg, f->fmt.bgColor);
    }
    fg = f->fmt.fgColor != 0 ? f->fmt.fgColor : XTDL_DEFAULT_FG;
    xtdl_fragFont(&self->m_font, f, &font);
    /* 上下标/基线偏移（qtextlayout.cpp:2741-2755 逐式：先 baselineOffset
     * 上移、再 sub 下移 / super 上移；height 取**片段生效字体**的
     * ascent+descent——正文字体与上下标 2/3 字体各用各的字高）。 */
    drawBase = baselineY;
    if (f->fmt.superScript || f->fmt.subScript || baseOffPct != 0.0) {
        int fh = XPainter_textAscent(&font) + XPainter_textDescent(&font);
        double delta;
        if (fh < 0) fh = 0;
        delta = -(double)fh * (baseOffPct / 100.0);
        if (f->fmt.subScript)
            delta += (double)fh * (subPct / 100.0);
        else if (f->fmt.superScript)
            delta -= (double)fh * (superPct / 100.0);
        drawBase = baselineY + xtdl_round(delta);
    }
    baseShift = drawBase - baselineY;
    XPainter_setFont(painter, &font);
    XPainter_drawText(painter, drawX, drawBase, txt, fg);
    if (f->fmt.bold) {
        /* 伪粗体：同基线 +1px 双描边（XTextEdit 同款近似）。 */
        XPainter_drawText(painter, drawX + 1, drawBase, txt, fg);
    }
    if (f->fmt.underline) {
        int uy = drawBase + 1;
        if (uy > topY + lineH - 1) uy = topY + lineH - 1;
        XPainter_drawLine(painter, drawX, uy, drawX + w, uy);
    }
    if (f->fmt.strikeOut) {
        int sy = topY + lineH / 2 + baseShift;
        XPainter_drawLine(painter, drawX, sy, drawX + w, sy);
    }
    XClassDeinit((XClass*)&font);
    if (heap) XFree_System(heap);
}

/**
 * @brief      绘制一行（遍历块片段取与行字节区间的交集逐段画）。
 * @param      dy 文档绝对 y → 目标坐标的平移量（drawPage = -页顶；
 *             draw = 0）。x 无平移（页面坐标与文档坐标同 x）。
 * @details    文档级三基线（XTextDocument_superScriptBaseline /
 *             subScriptBaseline / baselineOffset）在**绘制时**读取，
 *             对标 Qt `formatCollection->defaultTextFormat()` 合并进每个
 *             片段的缺省值（qtextlayout.cpp:2708-2711/:2733-2738）——
 *             这些标量只影响绘制基线、不影响行高，故 setter 改值后无需
 *             重建行表，下一次 draw 即生效（Qt 同：基线不参与
 *             itemization/line height）。
 *             **[基线六行簇 2026-11-30] 逐片段显式基线已接线**：Qt 解析
 *             链 `format = defaultTextFormat()` → `format.merge(片段格式)`
 *             （qtextlayout.cpp:2733-2735 + :2690 prepareFormat）⇒ 片段
 *             **已设**的基线属性覆盖文档缺省、未设则沿用文档缺省。本库
 *             XTDCharFormat 现以三已设位+值承载片段级基线
 *             （XTDCharFormat_setSuperScriptBaseline/...），绘制段逐片段
 *             按「片段已设 ? 片段值 : 文档缺省」取数（与 Qt merge 优先级
 *             同构；片段未设+文档未设时 Qt 的 getter 内建回落
 *             50.0/100÷6/0.0 由文档级标量的同名缺省值承载）。
 */
static void xtdl_drawRow(XTextDocumentLayout* self, XPainter* painter,
                         const XTextDocLayoutRow* row, int dy)
{
    XTextDocument* doc = self->m_document;
    XtdlBlockCtx* ctx;
    const XTDBlock* blk;
    int fragCount;
    int j;
    int drawX = (int)self->m_marginLeft + xtdl_documentMargin(self) +
                row->m_line.m_x; /* [T1] 内容左缘 = 页左边距 + documentMargin。 */
    int baselineY = row->m_yAbs + row->m_line.m_baseline + dy;
    int topY = row->m_yAbs + dy;
    double superPct;
    double subPct;
    double baseOffPct;

    if (!doc || row->m_blockIndex < 0 ||
        row->m_blockIndex >= self->m_blockLayoutCount)
        return;
    superPct = XTextDocument_superScriptBaseline(doc);
    subPct = XTextDocument_subScriptBaseline(doc);
    baseOffPct = XTextDocument_baselineOffset(doc);
    ctx = &self->m_blockLayouts[row->m_blockIndex];
    blk = XTextDocument_findBlockByNumber(doc, row->m_blockIndex);
    if (!blk || !ctx->m_lay) return;
    fragCount = (int)blk->fragmentCount;
    for (j = 0; j < fragCount; ++j) {
        const XTDFragment* frg = &blk->fragments[j];
        /* [基线六行簇 2026-11-30] 逐片段解析（Qt format.merge 优先级同构
         * ——qtextlayout.cpp:2733-2735：defaultTextFormat 打底、片段格式
         * 合并覆盖；未设位回落行级文档缺省，不再回落 getter 内建值）。 */
        double fragSuper = XTDCharFormat_hasSuperScriptBaseline(&frg->fmt)
                               ? XTDCharFormat_superScriptBaseline(&frg->fmt)
                               : superPct;
        double fragSub = XTDCharFormat_hasSubScriptBaseline(&frg->fmt)
                             ? XTDCharFormat_subScriptBaseline(&frg->fmt)
                             : subPct;
        double fragBaseOff = XTDCharFormat_hasBaselineOffset(&frg->fmt)
                                 ? XTDCharFormat_baselineOffset(&frg->fmt)
                                 : baseOffPct;
        int fragStart = ctx->m_fragOff[j];
        int fragEnd = j + 1 < fragCount ? ctx->m_fragOff[j + 1]
                                        : ctx->m_textLen;
        int segStart = fragStart > row->m_line.m_start ? fragStart
                                                       : row->m_line.m_start;
        int segEnd = fragEnd < row->m_line.m_end ? fragEnd
                                                 : row->m_line.m_end;
        if (segEnd > segStart)
            xtdl_drawSeg(self, painter, ctx, frg,
                         row->m_rowInBlock, &row->m_line, segStart, segEnd,
                         drawX, baselineY, topY, fragSuper, fragSub,
                         fragBaseOff);
    }
}

/**
 * @brief      绘制页眉/页脚（页顶/页底界边距区；占位 %p/%P 展开）。
 * @details    页眉：上边距区、左对齐页左边距、基线 = 页顶 + ascent；
 *             页脚：下边距区、右对齐页右缘（Qt print 页码右对齐同款
 *             qtextdocument.cpp:1941-1943）、基线 = 页底界 + ascent。
 *             **坐标系 = 页内坐标（原点 = 页左上）**：drawPage 以页面
 *             坐标绘制该页内容（正文行 dy = -页号*页高 ⇒ 落在
 *             [0,页高)），页眉页脚同坐标系（页眉基线 = ascent、页脚
 *             基线 = 页高 - 下边距 + ascent）——页号 >0 时页眉页脚仍
 *             落在**本页**的边距区（此前按绝对页顶 y = 页号*页高 落笔，
 *             页号>0 时画到了本页之外，drawToImage/打印均看不到页眉
 *             页脚——2026-11-18 B4 修正）。
 *             页矩形域：页宽/页高 <=0 时取内容尺寸（不分页 = 整文档
 *             一页）。行高超过边距区时侵入正文区（子集边界，见头注）。
 */
static void xtdl_drawHeaderFooter(XTextDocumentLayout* self,
                                  XPainter* painter, int pageIndex)
{
    /* 页宽/页高整型化与 xtdl_rebuild 同一口径（截断）——行表页归属与
     * 绘制平移必须同源，否则页内容整体错位 1px。 */
    int pageW = self->m_pageWidth > 0.0 ? (int)self->m_pageWidth
                                        : self->m_contentWidth;
    int pageH = self->m_pageHeight > 0.0 ? (int)self->m_pageHeight
                                         : self->m_contentHeight;
    int ml = (int)self->m_marginLeft;
    int mr = (int)self->m_marginRight;
    int mb = (int)self->m_marginBottom;
    int ascent = XPainter_textAscent(&self->m_font);
    char expanded[XTDL_HF_MAX + 1];
    const char* text;

    if (self->m_headerText) {
        text = xtdl_expandPlaceholders(
            expanded, self->m_headerText, pageIndex, self->m_pageCount);
        if (text && text[0])
            XPainter_drawText(painter, ml, ascent, text, XTDL_DEFAULT_FG);
    }
    if (self->m_footerText) {
        int w;
        text = xtdl_expandPlaceholders(
            expanded, self->m_footerText, pageIndex, self->m_pageCount);
        if (text && text[0]) {
            w = XPainter_textWidth(&self->m_font, text);
            XPainter_drawText(painter, pageW - mr - w,
                              pageH - mb + ascent, text, XTDL_DEFAULT_FG);
        }
    }
}

void XTextDocumentLayout_drawPage(XTextDocumentLayout* self,
                                  int pageIndex, XPainter* painter)
{
    int i;
    if (!self || !painter) return;
    if (!XTextDocumentLayout_ensureLayout(self)) return;
    if (pageIndex < 0 || pageIndex >= self->m_pageCount) return;
    for (i = 0; i < self->m_rowCount; ++i) {
        const XTextDocLayoutRow* row = &self->m_rows[i];
        if (row->m_pageIndex != pageIndex) continue;
        xtdl_drawRow(self, painter, row,
                     self->m_pageHeight > 0.0
                         ? -pageIndex * (int)self->m_pageHeight
                         : 0);
    }
    xtdl_drawHeaderFooter(self, painter, pageIndex);
}

void XTextDocumentLayout_draw(XTextDocumentLayout* self,
                              XPainter* painter, const XRect* clipRect)
{
    int i;
    if (!self || !painter) return;
    if (!XTextDocumentLayout_ensureLayout(self)) return;
    for (i = 0; i < self->m_rowCount; ++i) {
        const XTextDocLayoutRow* row = &self->m_rows[i];
        if (clipRect) {
            int rowH = row->m_line.m_height > 0 ? row->m_line.m_height : 1;
            if (row->m_yAbs + rowH <= clipRect->y) continue;
            if (row->m_yAbs >= clipRect->y + clipRect->height) continue;
        }
        xtdl_drawRow(self, painter, row, 0);
    }
}

bool XTextDocumentLayout_drawToImage(XTextDocumentLayout* self,
                                     int pageIndex, XImage* image)
{
    XPainter painter;
    if (!self || !image) return false;
    if (pageIndex < 0 || pageIndex >= XTextDocumentLayout_pageCount(self))
        return false;
    if (XImage_width(image) <= 0 || XImage_height(image) <= 0) return false;
    XImage_fill(image, 0xFFFFFFFFu);
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return false;
    }
    XTextDocumentLayout_drawPage(self, pageIndex, &painter);
    XPainter_end(&painter);
    XPainter_deinit(&painter);
    return true;
}

#endif /* XTEXTDOCUMENT_ON */

#endif /* XGUI_ON */
