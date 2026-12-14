/**
 * @file       XTextEdit.c
 * @brief      富文本编辑控件实现（对标 Qt 6.8 QTextEdit 核心公共 API）。
 * @details    与同名头文件的公共 API 一一对应；富文本渲染子集经
 *             xte_walkRich 逐块几何遍历（绘制/命中/滚动范围共用），
 *             只读预览态由壳 paintEvent 承载；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XTextEdit.h"
#include "XStringUtils.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XPainter.h"
#include "XImage.h"
#include "XTextDocument.h"
#include "XTextCursor.h" /* [B3] Tab 单元格导航：NextCell/PreviousCell 移动原语。 */
#include "XMarkdownParser.h" /* W3-a：setMarkdown 真解析落文档（对标
                                 QTextEdit::setMarkdown 的 Markdown 导入半程）。 */
#include "XGuiConfig.h"
#include "XCursor.h"
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
#include "XClipboard.h"      /* paste：QClipboard::mimeData 通道（Qt
                                QWidgetTextControl::paste 同源）。 */
#include "XGuiApplication.h" /* XGuiApplication_clipboard 单例访问器。 */
#endif
#if XINPUTMETHOD_ON
#include "XVariant.h"
#endif /* XINPUTMETHOD_ON */

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
#include "XStyle.h" /* setCursorWidth(-1) 的 PM_TextCursorWidth 样式度量。 */
#include "XPrintf.h" /* P0-E1：HTML 降级缓冲异常的显式日志（禁静默截断）。 */
#include "XTextControl.h" /* P0-24/25/26：外观覆盖/对齐下发内嵌编辑器控制器。 */

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTEDIT_ON

/* [B3] 内嵌编辑器事件过滤器：Tab/Shift+Tab 表格单元格导航（定义在文件
 * 后段，vtable 注册处需要前置声明）。 */
static bool VX_textEdit_eventFilter(XObject* self, XObject* watched,
                                    XEvent* event);
/* [B7] 以内嵌编辑器纯文本重建富文本文档（定义在「文档/插入/资源」节；
 * 选区格式落定的位置映射守卫与 toHtml/print 共用）。 */
static void xte_syncDocFromEditor(XTextEdit* self);
/* [B21 自动项目符号] 编辑缓冲 → 富文本文档的增量镜像（定义在文件后段
 * 「自动项目符号」节；textChanged 转发处需要前置声明）。 */
static void xte_mirrorEditorToDoc(XTextEdit* self);
/* [B21] 文档与编辑缓冲是否同文（增量镜像的对齐判定）。 */
static bool xte_autoBulletAligned(XTextEdit* self);
/* [B21] 自动项目符号模式判定（autoFormatting 含 AutoBulletList）。 */
static bool xte_autoBulletOn(const XTextEdit* self);
/* [B21] 自动格式化位集是否含 AutoBulletList（Qt 位 0x00000001）。 */
static bool xte_autoBulletFlag(int features);
/* [B2 2026-12-12] 编辑态块视觉 provider（缩进/列表标记；定义在「自动
 * 项目符号」节，init 装配处需要前置声明）。 */
static void xte_editBlockVisual(void* ud, int line,
                                XTextControlBlockVisual* out);
/* 光标处文档字符格式 → 壳层当前格式（moveCursor/键盘/鼠标改光标后派生，
 * 定义在「字符格式存取」节；编辑器信号转发与 setHtml 收尾需要前置声明）。 */
static bool xte_deriveCurrentCharFormat(XTextEdit* self);
/* [text-align 2026-11-29] 编辑态逐行对齐数组：文本变更后按行粒度差量调和
 * （定义在「逐行对齐」节；textChanged 转发处需要前置声明）。 */
static void xte_lineAlignsReconcile(XTextEdit* self);
/* [text-align] 平铺重建后把逐行数组回灌文档块（xte_syncDocFromEditor /
 * toHtml 的导出重建共用；定义在「逐行对齐」节）。 */
static void xte_lineAlignsToDoc(XTextEdit* self);
#if XTEXTDOCUMENT_ON
/* [text-align] 格式快照恢复（撤销/重做）后从文档块刷新逐行数组。 */
static void xte_lineAlignsFromDoc(XTextEdit* self);
#endif

/* ==================== 富文本渲染子集（只读预览，逐块格式切换绘制） ==== */

/** @brief 预览渲染左留白（与内嵌编辑器 XPE_TEXT_LEFT 同口径）。 */
#define XTE_RICH_LEFT 2

/** @brief 链接文字颜色（对标 Qt palette Link 链接蓝的常量近似；预览
 *         渲染无调色板注入通道）。 */
#define XTE_LINK_COLOR 0xFF0563C1u

/** @brief 悬停链接高亮底色（不透明浅蓝；对标 QLabel 悬停反馈的常量
 *         近似，避免依赖位图后端的半透明混合语义）。 */
#define XTE_LINK_HOVER_BG 0xFFD6E9FFu

/** @brief 链接下划线相对基线的偏移（像素）。 */
#define XTE_LINK_UNDERLINE_OFFSET 2

/* [B25-④ 2026-11-21] 原 `#define XTE_LIST_INDENT 24`（列表项每级缩进的
 * 写死常量）已删除：列表缩进改由**文档的 indentWidth** 决定
 * （层级 × indentWidth，对标 Qt QTextDocumentLayoutPrivate::blockIndent，
 * qtextdocumentlayout.cpp:842-858），取值见 xte_listIndentPx。 */

/** @brief 上下标字号千分比（对标 QTextCharFormat verticalAlignment
 *         SubScript/SuperScript 的缩小呈现，约 2/3 字号）。 */
#define XTE_SUPSUB_PERMILLE 620

/** @brief 读取字体生效像素字号（pixelSize 未设时由点尺寸推导）。
 *         推导走 XPainter_fontPixelSize（DPI 定版唯一换算入口，含
 *         F3 桌面守卫）——本文件此前私有拷贝 xte_pointToPixel（写死
 *         96/72）已删除，dpr=1 桌面逐位等值，dpr>1 平台随主屏口径。 */
static int xte_fontPixelSize(const XFont* font)
{
    int px = font ? XFont_pixelSize(font) : 0;
    if (px <= 0 && font) px = XPainter_fontPixelSize(XFont_pointSizeF(font));
    return px > 0 ? px : 16;
}

/** @brief 标题字号千分比（对标 Qt 默认标题字号梯度 h1 最大逐级递减）。 */
static int xte_headingPermille(int level)
{
    switch (level) {
    case 1: return 2000;
    case 2: return 1500;
    case 3: return 1300;
    case 4: return 1000;
    case 5: return 900;
    case 6: return 800;
    default: return 1000;
    }
}

/** @brief 构造片段绘制字体（控件字体基础上套用像素字号；粗/斜/下划
 *         线为格式属性承载，位图字库无合成字形，视觉粗体由绘制层双
 *         描边近似、下划线/删除线由绘制层划线近似——子集边界）。 */
static XFont xte_makeFragFont(const XTextEdit* self, int pixelSize)
{
    XFont font = XWidget_font((const XWidget*)self);
    if (pixelSize > 0 && pixelSize != xte_fontPixelSize(&font))
        XFont_setPixelSize(&font, pixelSize);
    return font;
}

#if XTEXTDOCUMENT_ON
/** @brief 片段字体（族/字重/斜体接通）：片段字符格式的族/粗/斜映射到
 *         XFont——B7 起选区字符格式（setFontFamily/setFontWeight/
 *         setFontItalic）要在此真正兑现字号以外的度量差异；位图字库无
 *         真斜体字形，painter 侧按 shear 合成（对齐 Qt 无斜体字形时的
 *         行为）。族名/字重只在本片段**显式设定**时覆盖（片段格式由
 *         XTextDocument_charFormatToTextFormat 恒落 FontWeight，故粗/普
 *         与 Qt 同口径；族缺省继承控件字体）。 */
static XFont xte_makeFragFontStyled(const XTextEdit* self,
                                    const XTDFragment* f, int pixelSize)
{
    XFont font = xte_makeFragFont(self, pixelSize);
    if (!f) return font;
    if (f->fmt.fontFamily) {
        const char* fam = XString_toUtf8(f->fmt.fontFamily);
        if (fam && fam[0]) {
            const char* cur = XFont_family(&font);
            if (!cur || XStrcmp(cur, fam) != 0) XFont_setFamily(&font, fam);
        }
    }
    if (f->fmt.bold) {
        if (XFont_weight(&font) < (int)XFont_Bold)
            XFont_setWeight(&font, (int)XFont_Bold);
    } else if (XFont_weight(&font) >= (int)XFont_Bold) {
        XFont_setWeight(&font, (int)XFont_Normal);
    }
    if (f->fmt.italic) XFont_setItalic(&font, true);
    /* [SP-05 2026-12-05] 上划线/字距/词距落到片段绘制字体（度量与绘制
     * 共用本函数 ⇒ 字距在 XPainter_textWidthRange 与 drawText 同口径；
     * 上划线由 XPainter 软件路径按 XFont.m_overline 补画）。未设位不落
     * 字体（回落缺省）。 */
    if (f->fmt.overline) XFont_setOverline(&font, true);
    if (f->fmt.letterSpacingSet) {
        XFont_setLetterSpacingType(
            &font, f->fmt.letterSpacingAbsolute ? XFont_AbsoluteSpacing
                                                : XFont_PercentageSpacing);
        XFont_setLetterSpacing(&font, f->fmt.letterSpacingValue);
    }
    if (f->fmt.wordSpacingSet)
        XFont_setWordSpacing(&font, f->fmt.wordSpacingValue);
    return font;
}
/** @brief 片段生效像素字号（度量/绘制共用同一口径）：fontPointSize
 *         优先、缺省用块字号；上下标缩至 XTE_SUPSUB_PERMILLE（对标
 *         QTextCharFormat verticalAlignment 的缩小呈现），下限 4px。 */
static int xte_fragPixelSize(const XTextEdit* self, const XTDFragment* f,
                             int blockPx)
{
    int px = f->fmt.fontPointSize > 0
                 ? XPainter_fontPixelSize(f->fmt.fontPointSize)
                 : blockPx;
    (void)self;
    if (f->fmt.superScript || f->fmt.subScript)
        px = (px * XTE_SUPSUB_PERMILLE) / 1000;
    return px >= 4 ? px : 4;
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/** @brief 片段文本安全读取（空串 XString 的 toUtf8 可能为 NULL，本库
 *         惯例统一兜底为 ""，见 XTextDocument xtd_fragText 同款）。 */
static const char* xte_fragTextSafe(const XTDFragment* f)
{
    const char* t;
    if (!f || !f->text) return "";
    t = XString_toUtf8(f->text);
    return t ? t : "";
}

/** @brief 按 UTF-8 首字节返回该码点的字节长度（非法首字节按 1 步进）。
 * @param lead 首字节。
 * @return 1-4 字节长度。
 */
static int xte_utf8CharLen(unsigned char lead)
{
    if ((lead & 0x80u) == 0) return 1;
    if ((lead & 0xE0u) == 0xC0u) return 2;
    if ((lead & 0xF0u) == 0xE0u) return 3;
    if ((lead & 0xF8u) == 0xF0u) return 4;
    return 1;
}

/** @brief 解码 UTF-8 码点（配合 xte_utf8CharLen 使用；非法序列兜底
 *         返回首字节，不越界读——len 由首字节推导且调用方保证缓冲内）。 */
static uint32_t xte_utf8Decode(const char* s)
{
    unsigned char c0 = (unsigned char)s[0];
    int n = xte_utf8CharLen(c0);
    if (n == 1) return c0;
    if (n == 2)
        return ((uint32_t)(c0 & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
    if (n == 3)
        return ((uint32_t)(c0 & 0x0Fu) << 12) |
               ((uint32_t)(s[1] & 0x3Fu) << 6) | (uint32_t)(s[2] & 0x3Fu);
    return ((uint32_t)(c0 & 0x07u) << 18) |
           ((uint32_t)(s[1] & 0x3Fu) << 12) |
           ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu);
}

/** @brief CJK 码点判定（断行"逐字可断"类的简化 UAX#14 承载，区间与
 *         XTextControl xtc_isCjkCp 同口径）。 */
static bool xte_isCjkCp(uint32_t cp)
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

/** @brief 空白码点判定（断行词分隔；\n 不经此路径——文档按块切分）。 */
static bool xte_isSpaceCp(uint32_t cp)
{
    return cp == ' ' || cp == '\t' || cp == 0x0B || cp == 0x0C;
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/** @brief 预览渲染右留白（与左留白对称，构成视口软换行可用宽度）。 */
#define XTE_RICH_RIGHT 2
/** @brief Markdown 表格单元格左右/上下内边距（像素）。
 * @deprecated 2026-11-18 B4：改由**表格格式**承载（XTDTableFormat 的
 *             cellPadding，Qt QTextTableFormat::cellPadding 同款：四边
 *             同一个值）——本宏仅作缺省兜底（表格容器缺失时的渲染回落）。 */
#define XTE_TABLE_PAD 4
#define XTE_TABLE_PAD_V 4
/** @brief 表格列最小宽（空列也留出可点区域）。 */
#define XTE_TABLE_MIN_COL 24
/** @brief 表格网格线颜色（浅灰，与正文黑字区分）。 */
#define XTE_TABLE_BORDER 0xFFB0B0B0u

/** @brief 片段几何（与绘制/命中共用同一套逐可视行度量）。 */
typedef struct XTERichGeom
{
    int x;                  /**< 片段左缘（内容坐标，未含滚动）。 */
    int baselineY;          /**< 基线 Y（内容坐标）。 */
    int top;                /**< 所在可视行顶 Y（内容坐标）。 */
    int lineH;              /**< 所在可视行行高。 */
    int width;              /**< 片段实测宽度。 */
    int fragOff;            /**< 本段在片段文本内的字节偏移（软换行把
                                 片段拆到多个可视行时非 0）。 */
    int fragLen;            /**< 本段字节长（图片片段为 0）。 */
    int blockIndex;
    int fragIndex;
    const XTDFragment* frag; /**< 所属片段；标记单元为 NULL。 */
    const XFont* font;      /**< 片段字体（访问期间有效，调用方释放）。 */
    const char* markerText; /**< 列表项标记文本（§8.0g4）：非 NULL 为标记
                                 绘制单元——frag==NULL、fragLen=0，宽度为
                                 标记实测宽；命中回调按 frag==NULL 忽略。 */
    int markerBullet;      /**< 无序列表标记形状（XTDListStyle：Disc=-1/
                                 Circle=-2/Square=-3；0=非标记）：位图字库无
                                 "•" 字形，无序标记与 Qt 一样画几何形
                                 （边长=行距/3）；与 markerText 互斥。 */
    /* [B2 Markdown 表格 2026-11-17 尾部追加] 表格单元格框绘制单元：
       frag==NULL、width=0，绘制层按 tableRect 描网格线（表头行不铺底色
       ——Qt 探针 cell format bg=0，只有粗体）。 */
    int tableCell;         /**< 1=表格单元格框单元。 */
    XRect tableRect;       /**< 单元格矩形（内容坐标）。 */
    /* [B4 2026-11-18 尾部追加] 表格网格线宽（px；对标 QTextTableFormat::
       border，B3 遗留的常量网格已改为读表格格式）。1 = 单像素描边。 */
    int tableBorder;
    /* [B9 2026-11-18 尾部追加] 表格渲染语义（对标 Qt 6.8
     * QTextTableFormat::headerRowCount/borderCollapse 与
     * QTextTableCell::format；qtextformat.cpp:3273/3291、qtexttable.cpp:87）：
     * - cellFg/cellBg/cellBold：单元格字符格式的纯值投影，仅 cell 文本片段
     *   生效；0=不覆盖片段自身格式；
     * - tableCollapse：1=边框合并（相邻格共享一条边，不双线）；
     * - tableHeader：0=普通行、1=表头行、2=表头末行（底边加重，对标 Qt
     *   重复表头的 bottom border 恒渲染，qtextdocumentlayout.cpp:2299）；
     * - tableEdges：四边位（bit0=顶 bit1=左 bit2=底 bit3=右；1=绘制），
     *   borderCollapse 时按共享关系裁剪，避免相邻格双线。 */
    uint32_t cellFg;
    uint32_t cellBg;
    int cellBold;
    int tableCollapse;
    int tableHeader;
    int tableEdges;
} XTERichGeom;

/** @brief 片段访问回调（walkRich 逐块逐可视行逐片段调用；NULL 跳过
 *         访问仅量高）。 */
typedef void (*XTEFragFn)(XTextEdit* self, const XTERichGeom* geom, void* ud);

/** @brief 断行词元（块内布局中间产物）。 */
typedef struct XTEWord
{
    int fragIdx;  /**< 所属片段索引。 */
    int start;    /**< 词起（片段内 UTF-8 字节偏移）。 */
    int len;      /**< 词长（字节数；图片片段为 0 的原子承载）。 */
    int width;    /**< 词实测宽（图片片段为图宽）。 */
} XTEWord;

/** @brief 可视行内片段段（绘制/命中的最小几何单元）。 */
typedef struct XTESeg
{
    int fragIdx;  /**< 所属片段索引。 */
    int start;    /**< 段起（片段内 UTF-8 字节偏移）。 */
    int len;      /**< 段长（字节数）。 */
    int xOff;     /**< 行内相对 X（含词间空格宽累计）。 */
    int width;    /**< 段实测宽。 */
} XTESeg;

/** @brief 可视行（按视口宽软换行后的一行）。 */
typedef struct XTEVisLine
{
    int segFirst; /**< 段池起始索引。 */
    int segCount; /**< 段数（0=空行占位）。 */
    int width;    /**< 行宽（含词间空格）。 */
    int lineH;    /**< 行高（行内片段字体高最大值）。 */
    int ascent;   /**< 基线上升（行内最大值）。 */
} XTEVisLine;

/** @brief 布局池（单次 walkRich 调用内共享，XMemory 堆承载、用毕即
 *         释放；锚点几何不落盘的既有边界保持不变）。 */
typedef struct XTELayout
{
    XTEWord* words;    /**< 词元池（逐块复用）。 */
    int wordCount;
    int wordCap;
    XTESeg* segs;      /**< 段池（跨块累计）。 */
    int segCount;
    int segCap;
    XTEVisLine* lines; /**< 可视行池（跨块累计）。 */
    int lineCount;
    int lineCap;
    bool oom;          /**< 任一池扩容失败（降级为部分布局，不崩溃）。 */
} XTELayout;

/** @brief 词元池压入（容量不足倍增；失败置 oom 并丢弃该词元——降级
 *         为缺词布局，不崩溃）。 */
static bool xte_pushWord(XTELayout* lay, int fragIdx, int start, int end,
                         int width)
{
    XTEWord* arr;
    int cap = lay->wordCap;
    XTEWord* p;
    if (lay->wordCount >= cap) {
        int newCap = cap > 0 ? cap * 2 : 32;
        arr = (XTEWord*)XRealloc_System(lay->words,
            sizeof(XTEWord) * (size_t)newCap);
        if (!arr) {
            lay->oom = true;
            return false;
        }
        lay->words = arr;
        lay->wordCap = newCap;
    }
    p = &lay->words[lay->wordCount];
    p->fragIdx = fragIdx;
    p->start = start;
    p->len = end - start;
    p->width = width;
    lay->wordCount++;
    return true;
}

/** @brief 段池压入（同词元池的失败降级语义）。 */
static bool xte_pushSeg(XTELayout* lay, int fragIdx, int start, int len,
                        int xOff, int width)
{
    XTESeg* arr;
    XTESeg* p;
    if (lay->segCount >= lay->segCap) {
        int newCap = lay->segCap > 0 ? lay->segCap * 2 : 32;
        arr = (XTESeg*)XRealloc_System(lay->segs,
            sizeof(XTESeg) * (size_t)newCap);
        if (!arr) {
            lay->oom = true;
            return false;
        }
        lay->segs = arr;
        lay->segCap = newCap;
    }
    p = &lay->segs[lay->segCount];
    p->fragIdx = fragIdx;
    p->start = start;
    p->len = len;
    p->xOff = xOff;
    p->width = width;
    lay->segCount++;
    return true;
}

/** @brief 可视行池压入（同词元池的失败降级语义）。 */
static bool xte_pushLine(XTELayout* lay, int segFirst, int width,
                         int lineH, int ascent)
{
    XTEVisLine* arr;
    XTEVisLine* p;
    if (lay->lineCount >= lay->lineCap) {
        int newCap = lay->lineCap > 0 ? lay->lineCap * 2 : 32;
        arr = (XTEVisLine*)XRealloc_System(lay->lines,
            sizeof(XTEVisLine) * (size_t)newCap);
        if (!arr) {
            lay->oom = true;
            return false;
        }
        lay->lines = arr;
        lay->lineCap = newCap;
    }
    p = &lay->lines[lay->lineCount];
    p->segFirst = segFirst;
    p->segCount = lay->segCount - segFirst;
    p->width = width;
    p->lineH = lineH;
    p->ascent = ascent;
    lay->lineCount++;
    return true;
}

/** @brief 视口软换行可用宽度（左右留白各一；视口过窄返回 0=不换行，
 *         退化为旧行为的整块单行）。 */
static int xte_wrapAvailWidth(const XTextEdit* self, int widgetW)
{
    int avail = widgetW - XTE_RICH_LEFT - XTE_RICH_RIGHT;
    /* 预览态纵向滚动条按需显示：显示时折行宽须扣条带（视口宽口径，
     * 与 resizeEvent/xte_editorDocSizeSlot 的「折行宽=视口宽」注释同
     * 源）——此前按整控件宽排文，行尾字钻进条带下被竖切半字
     * （2026-10-03 demo 高级页目验实证）。 */
    if (self && self->m_richPreview) {
        const XScrollBar* vsb = XAbstractScrollArea_verticalScrollBar(
            (const XAbstractScrollArea*)self);
        if (vsb && XWidget_isVisible((const XWidget*)vsb))
            avail -= XWidget_width((const XWidget*)vsb);
    }
    (void)self;
    return avail > 0 ? avail : 0;
}

/** @brief 块内词元化（断行分类：空白分隔词 + CJK 逐字成词，分类思想
 *         与 XTextControl xtc_cpClass 同源、按预览子集简化：词内不再
 *         细分标点）。逐片段单字实测累宽；图片片段承载为不可断原子词。
 *         行高/基线上升/词间空格宽按片段缓存（fragH/fragA/fragSpaceW，
 *         调用方以 XTD_MAX_FRAGMENTS_PER_BLOCK 长度分配）。 */
static void xte_buildWords(const XTextEdit* self, const XTDBlock* blk,
                           int blockPx, XTELayout* lay,
                           int* fragH, int* fragA, int* fragSpaceW)
{
    int j;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const XTDFragment* f = &blk->fragments[j];
        const char* txt;
        int len;
        int off;
        int wordStart = -1;
        int wordW = 0;
        XFont font;
        fragH[j] = 0;
        fragA[j] = 0;
        fragSpaceW[j] = 0;
        if (f->image) {
            /* 图片片段：原尺寸原子词（底边贴基线），不可断。 */
            fragH[j] = XImage_height(f->image);
            fragA[j] = fragH[j];
            if (!xte_pushWord(lay, j, 0, 0, XImage_width(f->image))) return;
            continue;
        }
        txt = xte_fragTextSafe(f);
        len = (int)XStrlen(txt);
        if (len <= 0) continue;
        font = xte_makeFragFontStyled(self, f,
                                      xte_fragPixelSize(self, f, blockPx));
        fragH[j] = XPainter_textHeight(&font);
        fragA[j] = XPainter_textAscent(&font);
        fragSpaceW[j] = XPainter_textWidthRange(&font, " ", 0, 1);
        off = 0;
        while (off < len) {
            int n = xte_utf8CharLen((unsigned char)txt[off]);
            uint32_t cp = xte_utf8Decode(txt + off);
            if (xte_isSpaceCp(cp)) {
                /* 词分隔：收口未完词（行首不留空白的语义在填行侧）。 */
                if (wordStart >= 0) {
                    if (!xte_pushWord(lay, j, wordStart, off, wordW)) {
                        XClassDeinit(&font);
                        return;
                    }
                    wordStart = -1;
                    wordW = 0;
                }
            } else {
                int w = XPainter_textWidthRange(&font, txt, off, off + n);
                if (xte_isCjkCp(cp)) {
                    /* CJK 逐字可断：收口前词、单字成词。 */
                    if (wordStart >= 0) {
                        if (!xte_pushWord(lay, j, wordStart, off, wordW)) {
                            XClassDeinit(&font);
                            return;
                        }
                        wordStart = -1;
                        wordW = 0;
                    }
                    if (!xte_pushWord(lay, j, off, off + n, w)) {
                        XClassDeinit(&font);
                        return;
                    }
                } else if (wordStart < 0) {
                    wordStart = off;
                    wordW = w;
                } else {
                    wordW += w;
                }
            }
            off += n;
        }
        if (wordStart >= 0)
            xte_pushWord(lay, j, wordStart, len, wordW);
        XClassDeinit(&font);
    }
}

/** @brief 词元贪心填行（宽度优先：词元不可再断，超宽词元单独成行硬
 *         溢出由绘制裁剪——简化子集，不做词内硬断）。词间空格宽取后词
 *         所属片段字体；行首不留空白（行首词不计前导空格宽）。行高/
 *         上升取行内片段最大者。@param blockH/blockA 空行兜底度量。 */
static void xte_fillLines(const XTDBlock* blk, XTELayout* lay, int availW,
                          const int* fragH, const int* fragA,
                          const int* fragSpaceW, int blockH, int blockA)
{
    int w;
    int segFirst = lay->segCount;
    int curW = 0;
    int maxH = 0;
    int maxA = 0;
    bool started = false;
    for (w = 0; w < lay->wordCount; ++w) {
        const XTEWord* wd = &lay->words[w];
        int gap = started ? fragSpaceW[wd->fragIdx] : 0;
        int fh = fragH[wd->fragIdx];
        int fa = fragA[wd->fragIdx];
        if (started && availW > 0 && curW + gap + wd->width > availW) {
            /* 换行：当前可视行落池，本词起行首（前导空格不计）。 */
            if (!xte_pushLine(lay, segFirst, curW, maxH, maxA)) return;
            segFirst = lay->segCount;
            curW = 0;
            maxH = 0;
            maxA = 0;
            started = false;
            gap = 0;
        }
        if (!xte_pushSeg(lay, wd->fragIdx, wd->start, wd->len,
                         curW + gap, wd->width))
            return;
        curW += gap + wd->width;
        if (fh > maxH) maxH = fh;
        if (fa > maxA) maxA = fa;
        started = true;
    }
    if (started) {
        xte_pushLine(lay, segFirst, curW, maxH, maxA);
    } else if (lay->wordCount == 0) {
        /* 空块/纯空白块（trailing <br>/<p>）按块度量占一行。 */
        xte_pushLine(lay, segFirst, 0, blockH, blockA);
    }
    (void)blk;
}

/** @brief 表格单元格文本宽（片段字体实测累加；图片按图宽）。
 * @details 列宽 = 该列各单元格文本宽最大值 + 左右内边距（「按各列最大
 *          文本宽等宽列」）。不写死像素：字号缩放后列宽随实测字体变。 */
static int xte_cellTextWidth(const XTextEdit* self, const XTDBlock* blk,
                             int blockPx)
{
    int j;
    int w = 0;
    if (!blk) return 0;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const XTDFragment* f = &blk->fragments[j];
        if (f->image) {
            w += XImage_width(f->image);
        } else {
            const char* txt = xte_fragTextSafe(f);
            int len = (int)XStrlen(txt);
            if (len > 0) {
                XFont font = xte_makeFragFontStyled(
                    self, f, xte_fragPixelSize(self, f, blockPx));
                w += XPainter_textWidthRange(&font, txt, 0, len);
                XClassDeinit(&font);
            }
        }
    }
    return w;
}

/** @brief 表格单元格文本行高（片段字体最大值；图片按图高）。 */
static int xte_cellHeight(const XTextEdit* self, const XTDBlock* blk,
                          int blockPx, int baseH)
{
    int j;
    int h = 0;
    if (!blk) return baseH;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const XTDFragment* f = &blk->fragments[j];
        if (f->image) {
            int ih = XImage_height(f->image);
            if (ih > h) h = ih;
        } else {
            const char* txt = xte_fragTextSafe(f);
            if (txt[0]) {
                XFont font = xte_makeFragFontStyled(
                    self, f, xte_fragPixelSize(self, f, blockPx));
                int fh = XPainter_textHeight(&font);
                XClassDeinit(&font);
                if (fh > h) h = fh;
            }
        }
    }
    return h > baseH ? h : baseH;
}

/**
 * @brief 列表项左缩进像素（层级 × 文档 indentWidth）。
 * @details [B25-④ 2026-11-21] 对标 Qt 6.8
 *          `QTextDocumentLayoutPrivate::blockIndent`
 *          （qtextdocumentlayout.cpp:842-858）：
 *              `qreal indent = blockFormat.indent();`
 *              `if (object) indent += object->format().toListFormat().indent();`
 *              `if (qIsNull(indent)) return 0;`
 *              `return QFixed::fromReal(indent * scale * document->indentWidth());`
 *          即「缩进单位数 × 文档 indentWidth」。Qt 的 HTML 导入器把
 *          **列表层级**写进 listFormat.indent（qtextdocumentfragment.cpp:
 *          705-709 `++indent; listFmt.setIndent(indent);`）⇒ 列表项的
 *          单位数就是层级；本框架的块 `indentLevel` 承载同一语义
 *          （XTextDocument.h:183「列表缩进级别（0=非列表，1 起）」）。
 *          ⇒ 缩进像素 = 层级 × `XTextDocument_indentWidth(doc)`。
 *
 *          `scale` 是 Qt 的绘制设备 DPI 比例（logicalDpiY / 96）；本框架
 *          走像素绘制、无设备 DPI 概念 ⇒ 取 scale = 1（与 Qt 默认 96dpi
 *          设备同值）。Qt 用 QFixed（1/64 像素）定点，本层取整到整数
 *          像素（四舍五入；负值向零，与 Qt qRound 同式）。
 */
static int xte_listIndentPx(const XTextDocument* doc, int level)
{
    double width;
    double px;
    if (!doc || level <= 0) return 0;
    width = XTextDocument_indentWidth(doc); /* Qt 缺省 40.0。 */
    px = (double)level * width;
    return (int)(px >= 0.0 ? px + 0.5 : px - 0.5);
}

/** @brief 富文本逐块遍历（渲染子集核心：逐块格式切换绘制，不做整篇
 *         富文本布局引擎）。
 * @details 每块两阶段：先词元化（空白分隔词 + CJK 逐字成词 + 图片原
 *          子词，逐片段缓存行高/上升/空格宽），再按视口可用宽贪心填
 *          可视行；逐可视行按块对齐定位起笔 X 逐段访问。绘制、anchorAt
 *          命中、滚动范围三者共用本遍历同一几何源（行数=换行后可视行
 *          数）。对齐（Left/Right/HCenter）按可视行宽计算；justify 非
 *          末可视行按词间空隙分摊撑满内容盒（P0-26，末行不拉伸，Qt
 *          QTextEngine::justify 同口径）。简化边界：词内不做硬断（超宽
 *          词元整词溢出裁剪）、不做行内基线混排（同行片段共享行基线）。
 * @param blockTops 可选输出：每块起始 y（内容坐标，数组至少
 *          XTD_MAX_BLOCKS 项；NULL=不输出）。B6 锚点定位用它覆盖
 *          「块内无任何片段发射（空块）」时拿不到片段几何的缺口；
 *          表格格块记录的是整表起始 y（锚点只可能来自 HTML 解析，
 *          而本层 HTML 子集不解析表格，不影响锚点口径）。
 * @return 文档内容总高度（像素）。
 */
static int xte_walkRich(const XTextEdit* self, XTEFragFn fn, void* ud,
                        int* blockTops)
{
    const XTextDocument* doc;
    XFont base;
    int basePx;
    int baseLineH;
    int baseAscent;
    int widgetW;
    int availW;
    XTELayout lay;
    int y = 0;
    int i;
    int listCount[8];       /* 各缩进层有序序号（1-8 层 → 下标 0-7）。 */
    int k;
    for (k = 0; k < 8; ++k) listCount[k] = 0;
    if (!self) return 0;
    doc = self->m_textDoc;
    if (!doc || !doc->m_blocks || doc->m_blockCount <= 0) return 0;
    widgetW = XWidget_width((const XWidget*)self);
    availW = xte_wrapAvailWidth(self, widgetW);
    base = XWidget_font((const XWidget*)self);
    basePx = xte_fontPixelSize(&base);
    baseLineH = XPainter_textHeight(&base);
    baseAscent = XPainter_textAscent(&base);
    if (baseLineH < 4) baseLineH = 4;
    if (baseAscent <= 0 || baseAscent > baseLineH) baseAscent = baseLineH;
    XMemset(&lay, 0, sizeof(lay));
    for (i = 0; i < doc->m_blockCount; ++i) {
        const XTDBlock* blk = &doc->m_blocks[i];
        int blockPx = (basePx * xte_headingPermille(blk->headingLevel)) / 1000;
        /* [B6] 块起始 y（空块没有片段几何发射，锚点定位靠它兜底）。 */
        if (blockTops && i < XTD_MAX_BLOCKS) blockTops[i] = y;
        int blockH = 0;
        int blockA = 0;
        int blockLineFirst;
        int lineLast;
        int j;
        int fragH[XTD_MAX_FRAGMENTS_PER_BLOCK];
        int fragA[XTD_MAX_FRAGMENTS_PER_BLOCK];
        int fragSpaceW[XTD_MAX_FRAGMENTS_PER_BLOCK];
        /* ---- 表格（B3：按文档表格容器行列聚合，替换 B2 的连续块扫描）----
         * 单元格块的唯一事实源是 XTDTable（XTextDocument.h），块位
         * isTable/tableRow/tableCol 只是镜像。遍历遇到**表首格块**时整表
         * 消费（按容器 rows/columns 行优先取格），其余格块由 i 跳跃越过。
         * 像素口径与 B2 完全一致：列宽 = 各列单元格实测最大文本宽 + 左右
         * 内边距（等宽列对齐）；行高 = 行内单元格文本高最大值 + 上下内边距；
         * 单元格按 XTDBlock.alignment 在列内左/中/右定位；网格线由
         * tableCell 绘制单元描边（表头行不铺底色——Qt 探针 bg=0，表头粗体
         * 由片段 bold 绘制）。渲染列上限 16（B2 同口径）。 */
        if (blk->isTable) {
            int tIndex;
            int cellRow = -1;
            int cellCol = -1;
            const XTDTable* tbl;
            int rows;
            int cols;
            int firstCellBlock = -1;
            int lastCellBlock = -1;
            int r;
            int c;
            int colW[16];
            tIndex = XTextDocument_tableAtBlock(doc, i, &cellRow, &cellCol);
            tbl = (tIndex >= 0) ? XTextDocument_tableAt_const(doc, tIndex)
                                : NULL;
            if (!tbl) {
                /* 镜像位残留但容器无此格（结构损坏）：按普通块回落渲染，
                 * 不吞内容。 */
            } else {
                for (r = 0; r < tbl->rows; ++r) {
                    for (c = 0; c < tbl->columns; ++c) {
                        int bi2 = XTextDocument_tableCellBlockIndex(
                            doc, tIndex, r, c);
                        if (bi2 < 0 || bi2 >= doc->m_blockCount) continue;
                        if (firstCellBlock < 0 || bi2 < firstCellBlock)
                            firstCellBlock = bi2;
                        if (bi2 > lastCellBlock) lastCellBlock = bi2;
                    }
                }
                if (firstCellBlock != i) {
                    /* 非表首格块：整表已/将由首格迭代消费，跳过本格块。 */
                    continue;
                }
                rows = tbl->rows;
                cols = tbl->columns;
                if (cols > 16) cols = 16;
                /* [B4] 表格格式接线（B3 遗留修复）：内边距/间距/网格线宽
                 * 改由**表格级格式**承载（Qt QTextTableFormat 同款：
                 * cellPadding 四边同值、cellSpacing 为格间距、border 为
                 * 网格线宽）——此前恒用 B2 硬编码常量（PAD 6/4）。 */
                {
                    int padX = tbl->cellPadding >= 0 ? tbl->cellPadding
                                                    : XTE_TABLE_PAD;
                    int padY = tbl->cellPadding >= 0 ? tbl->cellPadding
                                                    : XTE_TABLE_PAD_V;
                    int spacing = tbl->cellSpacing;
                    int borderW = tbl->border;
                    /* [B9] 表头行数（钳到 [0,rows)，对标 Qt qMin(header, rows-1)）
                     * 与边框合并（Qt 6.8 缺省 true）。headerRowCount 行按表头
                     * 样式绘制（末行底边加重）；borderCollapse=true ⇒ cellSpacing
                     * 被忽略（Qt qtextformat.cpp:3291 原文：cellSpacing ignored）。 */
                    int headerRows = tbl->headerRowCount;
                    int collapse = tbl->borderCollapse ? 1 : 0;
                    if (headerRows < 0) headerRows = 0;
                    if (headerRows > rows) headerRows = rows;
                    if (collapse) spacing = 0;
                    if (padX < 0) padX = 0;
                    if (padY < 0) padY = 0;
                    if (spacing < 0) spacing = 0;
                    if (borderW < 1) borderW = 1;
                    for (c = 0; c < cols; ++c) colW[c] = XTE_TABLE_MIN_COL;
                    for (r = 0; r < rows; ++r) {
                        for (c = 0; c < cols; ++c) {
                            int bi2;
                            int w;
                            /* [B11] continued 格无块且 cellAt 重定向主格
                             * ⇒ 只在主格起点行/列计量（主格内容宽计入
                             * 起点列 colW[c0]，Qt 同款不摊入被覆盖列；
                             * 漏跳会让主格宽度被每个被覆盖列各算一遍、
                             * 跨度几何 spanW=ΣcolW 再求和 ⇒ 表宽成倍）。 */
                            if (XTextDocument_tableCellContinued(
                                    doc, tIndex, r, c))
                                continue;
                            bi2 = XTextDocument_tableCellBlockIndex(
                                doc, tIndex, r, c);
                            if (bi2 < 0 || bi2 >= doc->m_blockCount) continue;
                            w = xte_cellTextWidth(self, &doc->m_blocks[bi2],
                                                  basePx) +
                                2 * padX;
                            if (w > colW[c]) colW[c] = w;
                        }
                    }
                    /* [B11] 全表行高预扫（合并格跨度几何需要**后续行**的
                     * 行高）。主格内容高计入**起点行**——Qt 把 spanning
                     * cell 的富余高度摊给末行（qtextdocumentlayout.cpp:
                     * 2668「spanning cells are only allowed to grow the
                     * last row」），本层摊首行：跨度总高 ≥ 内容高、不裁
                     * 内容，富余分布差异登记。continued 格不参与（无块，
                     * 主格高度已计入起点行）。 */
                    {
                        int rowHArr[XTD_MAX_BLOCKS]; /* rows ≤ 255 < 256。 */
                        for (r = 0; r < rows; ++r) {
                            int hh0 = baseLineH;
                            for (c = 0; c < tbl->columns; ++c) {
                                int bi2;
                                int hh;
                                if (XTextDocument_tableCellContinued(
                                        doc, tIndex, r, c))
                                    continue;
                                bi2 = XTextDocument_tableCellBlockIndex(
                                    doc, tIndex, r, c);
                                if (bi2 < 0 || bi2 >= doc->m_blockCount)
                                    continue;
                                hh = xte_cellHeight(self, &doc->m_blocks[bi2],
                                                    basePx, baseLineH);
                                if (hh > hh0) hh0 = hh;
                            }
                            rowHArr[r] = hh0 + 2 * padY;
                        }
                    for (r = 0; r < rows; ++r) {
                        int rowY = y;
                        int xCol = XTE_RICH_LEFT;
                        int innerH = rowHArr[r] - 2 * padY;
                        for (c = 0; c < cols; ++c) {
                            const XTDTableCell* cellRef;
                            int rs;
                            int cs;
                            int spanW;
                            int spanH;
                            int k;
                            int bi2;
                            const XTDBlock* cellBlk;
                            /* [B11] continued 格：不发射格子几何、不画
                             * 边框/内容/底色（Qt drawTableCell 对
                             * (cell.row(),cell.column())!=(r,c) 直接
                             * return，qtextdocumentlayout.cpp:1798-1807）；
                             * 列推进照常（几何占位）。 */
                            if (XTextDocument_tableCellContinued(
                                    doc, tIndex, r, c)) {
                                xCol += colW[c] + spacing;
                                continue;
                            }
                            cellRef = XTextDocument_tableCellAt(
                                doc, tIndex, r, c);
                            rs = cellRef ? cellRef->rowSpan : 0;
                            if (rs < 1) rs = 1;
                            cs = cellRef ? cellRef->columnSpan : 0;
                            if (cs < 1) cs = 1;
                            if (rs > rows - r) rs = rows - r; /* 钳渲染区 */
                            if (cs > cols - c) cs = cols - c;
                            spanW = 0;
                            for (k = 0; k < cs; ++k) spanW += colW[c + k];
                            spanW += spacing * (cs - 1);
                            spanH = 0;
                            for (k = 0; k < rs; ++k) spanH += rowHArr[r + k];
                            bi2 = cellRef ? cellRef->blockIndex : -1;
                            cellBlk =
                                (bi2 >= 0 && bi2 < doc->m_blockCount)
                                    ? &doc->m_blocks[bi2]
                                    : NULL;
                            if (fn) {
                                XTERichGeom grid;
                                XMemset(&grid, 0, sizeof(grid));
                                grid.tableCell = 1;
                                /* [B11] 主格占**跨度几何**（Qt
                                 * QTextTableData::cellRect：
                                 * rowPositions[row+rowSpan-1]+heights[...]-
                                 * rowPositions[row]，qtextdocumentlayout.cpp:
                                 * 330-339）。 */
                                grid.tableRect.x = xCol;
                                grid.tableRect.y = rowY;
                                grid.tableRect.width = spanW;
                                grid.tableRect.height = spanH;
                                grid.tableBorder = borderW;
                                grid.top = rowY;
                                grid.lineH = rowHArr[r];
                                /* [B9] 表头标记 / 边框合并 / 共享边：
                                 * tableHeader 1=表头行、2=表头末行（底边恒
                                 * 画，表头分隔线）；主格跨表头时按**跨度
                                 * 末行**判分隔线归属（末行正好 headerRows-1
                                 * ⇒ 加重；跨进数据区 ⇒ 分隔线在格内部，
                                 * 不画不加重）。
                                 * collapse 下相邻格共享边只画一次：顶/左恒
                                 * 画（上/左邻清同一条边），底/右按**跨度
                                 * 边界**让位（泛化原 r<rows-1/c<cols-1；
                                 * continued 不发射 ⇒ 它「负责」的边由跨度
                                 * 主格的顶/左边覆盖，无缺线）。 */
                                grid.tableHeader =
                                    (r < headerRows)
                                        ? ((r + rs - 1 == headerRows - 1) ? 2
                                                                          : 1)
                                        : 0;
                                grid.tableCollapse = collapse;
                                grid.tableEdges = 0x0F;
                                if (collapse) {
                                    if (r + rs < tbl->rows)
                                        grid.tableEdges &= ~4;
                                    if (c + cs < tbl->columns)
                                        grid.tableEdges &= ~8;
                                }
                                /* [B9] 单元格字符格式纯值投影（0=不覆盖片段格式，
                                 * bg!=0 时在格矩形铺底色——Qt 的 cell background
                                 * 以 QTextTableCellFormat 的 background 为准）。 */
                                if (cellRef) {
                                    grid.cellFg = cellRef->fmt.fgColor;
                                    grid.cellBg = cellRef->fmt.bgColor;
                                    grid.cellBold = cellRef->fmt.bold ? 1 : 0;
                                }
                                fn((XTextEdit*)self, &grid, ud);
                            }
                            if (cellBlk) {
                                int innerW = spanW - 2 * padX;
                                int align = cellBlk->alignment & 0x0F;
                                int lineFirst = lay.lineCount;
                                int l2;
                                xte_buildWords(self, cellBlk, blockPx, &lay, fragH,
                                               fragA, fragSpaceW);
                                xte_fillLines(cellBlk, &lay,
                                              innerW > 0 ? innerW : 1,
                                              fragH, fragA, fragSpaceW, innerH,
                                              innerH / 2);
                                for (l2 = lineFirst; l2 < lay.lineCount; ++l2) {
                                    const XTEVisLine* line = &lay.lines[l2];
                                    int x0 = xCol + padX;
                                    int s2;
                                    if (align & 0x04)
                                        x0 += (innerW - line->width) / 2;
                                    else if (align & 0x02)
                                        x0 += innerW - line->width;
                                    if (x0 < xCol + padX)
                                        x0 = xCol + padX;
                                    for (s2 = 0; s2 < line->segCount; ++s2) {
                                        const XTESeg* seg =
                                            &lay.segs[line->segFirst + s2];
                                        const XTDFragment* f =
                                            &cellBlk->fragments[seg->fragIdx];
                                        XTERichGeom geom;
                                        XFont font = xte_makeFragFontStyled(
                                            self, f,
                                            xte_fragPixelSize(self, f, blockPx));
                                        XMemset(&geom, 0, sizeof(geom));
                                        geom.x = x0 + seg->xOff;
                                        geom.baselineY =
                                            rowY + padY +
                                            (innerH - line->lineH) / 2 +
                                            line->ascent;
                                        geom.top = rowY;
                                        geom.lineH = rowHArr[r];
                                        geom.width = seg->width;
                                        geom.fragOff = seg->start;
                                        geom.fragLen = seg->len;
                                        geom.blockIndex = bi2;
                                        geom.fragIndex = seg->fragIdx;
                                        geom.frag = f;
                                        geom.font = &font;
                                        /* [B9] 单元格字符格式覆盖片段自身（Qt
                                         * QTextTableCell::format 作用于格内文本）：
                                         * 前景/背景/粗体从 cell 格式投影。
                                         * [B11] cellRef 已是主格语义（上方
                                         * 取一次），消掉逐片段重复查询。 */
                                        if (cellRef) {
                                            geom.cellFg = cellRef->fmt.fgColor;
                                            geom.cellBg = cellRef->fmt.bgColor;
                                            geom.cellBold =
                                                cellRef->fmt.bold ? 1 : 0;
                                        }
                                        if (fn) fn((XTextEdit*)self, &geom, ud);
                                        XClassDeinit(&font);
                                    }
                                }
                                lay.wordCount = 0; /* 单元格间复用词元池。 */
                            }
                            xCol += spanW + spacing;
                        }
                        y += rowHArr[r];
                    }
                    }
                }
                i = lastCellBlock; /* 整表消费完（外层 for 再 ++i）。 */
                continue;
            }
        }
        /* 列表项呈现（§8.0g4/g5 + §B5）：内容盒按缩进级别左移；序号按层
         * 独立计数——li 所在层计数 +1 并清更深层（更深层的子列表已结束）；
         * **同层新列表首项**（blk->listFresh，由解析器按 Qt 口径判定）把该
         * 层计数拉回 start 起点。
         * 注意**不在非列表块清计数**：列表项内部的续段（缩进到内容列的
         * 段落）在 Qt 里不属于任何 QTextList，但列表并未结束——
         * `1. a\n\n   para\n1. b` 的第二项仍是同一列表的「2.」
         * （探针 /tmp/b5rev_probe2.cpp G）；只有真正的新列表才由 listFresh
         * 重起。 */
        /* [B25-④ 2026-11-21] 列表缩进改读**文档的 indentWidth**
         * （Qt blockIndent：层级 × indentWidth，
         * qtextdocumentlayout.cpp:842-858；取值见 xte_listIndentPx）——
         * 此前写死常量 XTE_LIST_INDENT(24)，导致文档的
         * `XTextDocument_indentWidth` 生产零消费、可见缩进与 Qt 不符
         * （Qt 缺省 indentWidth=40，本机 Qt 6.8.0 探针实测）。 */
        int indent = (blk->isListItem && blk->indentLevel > 0)
                         ? xte_listIndentPx(doc, blk->indentLevel)
                         : 0;
        int blkAvailW = availW > indent ? availW - indent : 0;
        if (blk->isListItem) {
            int lvl = blk->indentLevel;
            if (lvl < 1) lvl = 1;
            if (lvl > 8) lvl = 8;
            for (k = lvl; k < 8; ++k) listCount[k] = 0;
            if (blk->listFresh) listCount[lvl - 1] = 0;
            ++listCount[lvl - 1];
        }
        if (blockPx < 4) blockPx = 4;
        /* 空行兜底度量：块字号量一行（无片段时），或片段字体最大值
           （纯空白片段时保持旧口径的高度不塌陷）。 */
        if (blk->fragmentCount == 0) {
            XFont font = xte_makeFragFont(self, blockPx);
            blockH = XPainter_textHeight(&font);
            blockA = XPainter_textAscent(&font);
            XClassDeinit(&font);
        } else {
            for (j = 0; j < blk->fragmentCount; ++j) {
                const XTDFragment* f = &blk->fragments[j];
                if (f->image) {
                    int ih = XImage_height(f->image);
                    if (ih > blockH) blockH = ih;
                    if (ih > blockA) blockA = ih;
                } else {
                    const char* txt = xte_fragTextSafe(f);
                    if (txt[0]) {
                        XFont font = xte_makeFragFontStyled(
                            self, f, xte_fragPixelSize(self, f, blockPx));
                        int h = XPainter_textHeight(&font);
                        int a = XPainter_textAscent(&font);
                        XClassDeinit(&font);
                        if (h > blockH) blockH = h;
                        if (a > blockA) blockA = a;
                    }
                }
            }
        }
        if (blockH <= 0) blockH = baseLineH;
        if (blockA <= 0 || blockA > blockH) blockA = baseAscent;
        /* 阶段一：词元化（失败即用已收词元降级布局）。 */
        xte_buildWords(self, blk, blockPx, &lay, fragH, fragA, fragSpaceW);
        /* 阶段二：贪心填可视行（列表项内容盒扣减缩进）。 */
        blockLineFirst = lay.lineCount;
        xte_fillLines(blk, &lay, blkAvailW, fragH, fragA, fragSpaceW,
                      blockH, blockA);
        if (lay.oom) break; /* 池扩容失败：保留已布局部分。 */
        /* 阶段三：逐可视行对齐定位并逐段访问。 */
        lineLast = lay.lineCount;
        for (j = blockLineFirst; j < lineLast; ++j) {
            const XTEVisLine* line = &lay.lines[j];
            int xLeft = XTE_RICH_LEFT + indent;
            int xStart = xLeft;
            int s;
            /* 两端对齐分摊（P0-26，对标 Qt 6.8 qtextengine.cpp:2432
               QTextEngine::justify）：块级对齐水平位恰为 Justify=0x08
               的非末可视行把 (内容盒宽-行宽) 按词间空隙数分摊到段间
               空隙——末行不拉伸（:2450-2453 no justification at end of
               paragraph 与分隔符行两条 return）、行宽溢出不分摊
               （:2563-2566）、每空隙加分=need/空隙数且余数归末尾空隙
               （:2605-2612 add=need/n；Qt 为 QFixed 1/64px 定点除＝
               亚像素均分，本实现整像素 floor+余数归尾为整像素等价式）。
               恰等口径与控制器链同源（:2443 以 AlignHorizontal_Mask
               比较，Right|Justify 组合位不拉伸）。段 xOff 已含词间
               空格宽 ⇒ 发射时逐段累加分摊量即得撑宽后起笔 x；绘制/
               命中/滚动共用本遍历同一几何源（同源同参，无第二套坐标）。 */
            int jcGaps = 0;    /* 本行词间空隙数（段数-1，与行宽累计同源）。 */
            int jcBonus = 0;   /* 每空隙固定加分（px）。 */
            int jcRem = 0;     /* 余数：末 rem 个空隙各再 +1。 */
            bool jcActive = false;
            int jcAcc = 0;     /* 已越空隙分摊累计（段发射逐段累加）。 */
            int jcGapIdx = 0;  /* 已累加的空隙计数。 */
            if ((blk->alignment & 0x0F) == 0x08 && j + 1 < lineLast &&
                blkAvailW > 0 && line->width < blkAvailW &&
                line->segCount > 1) {
                jcGaps = line->segCount - 1;
                jcBonus = (blkAvailW - line->width) / jcGaps;
                jcRem = (blkAvailW - line->width) % jcGaps;
                jcActive = true;
            }
            /* 块对齐按可视行宽：Left=0x01 / Right=0x02 / HCenter=0x04
               （数值与 Qt::Alignment 一致）；Justify 行起笔恒左，分摊在
               段间兑现（见上）。右对齐沿视口右缘（列表缩进只影响左缘
               ——简化子集）；居中在块内容盒（扣缩进后）内居中。 */
            if (blk->alignment & 0x02)
                xStart = widgetW - XTE_RICH_RIGHT - line->width;
            else if (blk->alignment & 0x04)
                xStart = xLeft + (blkAvailW - line->width) / 2;
            if (xStart < 0) xStart = 0;
            if (fn) {
                if (blk->isListItem && j == blockLineFirst &&
                    blk->listStyleCode != XTD_LIST_STYLE_CODE_UNDEFINED) {
                    /* 列表项标记（块首行发射一次）。对标 Qt
                     * QTextDocumentLayout::drawList（qtextdocumentlayout.cpp:
                     * 2099-2235）的两条分支：
                     *  - 有序：itemText = QTextList::itemText（本框架
                     *    XTextDocument_listItemText：Decimal/Alpha/Roman +
                     *    start 偏移 + '.'/')' 后缀），标记宽=文本实测宽；
                     *  - 无序：Disc/Circle/Square 三种几何标记（位图字库无
                     *    "•" 字形）；尺寸 = 行距/3、行内垂直居中
                     *    （Qt：size=lineSpacing()/3、y 偏移 height/2-size/2）。
                     * 两者右缘都贴「内容盒左缘 − 一个空格宽」（Qt：
                     * xoff = -fontMetrics.horizontalAdvance(' ') - size）。
                     * 命中回调按 frag==NULL 忽略。 */
                    char numBuf[32];
                    const char* mk = NULL;
                    XFont font;
                    int mkW;
                    int lvl = blk->indentLevel;
                    int style;
                    XTERichGeom geom;
                    if (lvl < 1) lvl = 1;
                    if (lvl > 8) lvl = 8;
                    /* 样式按 isOrdered 分派（模型把 Qt 的单一 Style 拆成
                       「有序位 + style」两槽：导入器恒成对写入；手工只写
                       style 时按有序位回落各自缺省）。 */
                    style = XTextDocument_blockListStyle(doc, i);
                    if (blk->isOrdered) {
                        /* 有序只认 Decimal..UpperRoman（-4..-8）。 */
                        if (style > (int)XTDListStyle_Decimal ||
                            style < (int)XTDListStyle_UpperRoman)
                            style = (int)XTDListStyle_Decimal;
                        XTextDocument_listItemText(doc, i, listCount[lvl - 1],
                                                   numBuf, (int)sizeof(numBuf));
                        mk = numBuf;
                    } else if (style != (int)XTDListStyle_Disc &&
                               style != (int)XTDListStyle_Circle &&
                               style != (int)XTDListStyle_Square) {
                        /* 无序只认 Disc/Circle/Square（-1..-3）。 */
                        style = (int)XTDListStyle_Disc;
                    }
                    font = xte_makeFragFont(self, blockPx);
                    if (mk) {
                        mkW = XPainter_textWidthRange(&font, mk, 0,
                                                      (int)XStrlen(mk));
                    } else {
                        mkW = line->lineH / 3; /* Qt：lineSpacing()/3。 */
                        if (mkW < 3) mkW = 3;
                    }
                    XMemset(&geom, 0, sizeof(geom));
                    if (!mk) geom.markerBullet = style;
                    geom.markerText = mk;
                    geom.font = &font;
                    geom.blockIndex = i;
                    /* 右缘贴内容盒左缘前一个空格（Qt xoff 同口径）；空格
                       实测宽为 0 的位图档退化为紧贴（不写死像素）。 */
                    geom.x = xLeft - XPainter_textWidthRange(&font, " ", 0, 1) -
                             mkW;
                    if (geom.x < XTE_RICH_LEFT) geom.x = XTE_RICH_LEFT;
                    geom.baselineY = y + line->ascent;
                    geom.top = y;
                    geom.lineH = line->lineH;
                    geom.width = mkW;
                    fn((XTextEdit*)self, &geom, ud);
                    XClassDeinit(&font);
                }
                jcAcc = 0;
                jcGapIdx = 0;
                for (s = 0; s < line->segCount; ++s) {
                    const XTESeg* seg = &lay.segs[line->segFirst + s];
                    const XTDFragment* f = &blk->fragments[seg->fragIdx];
                    XTERichGeom geom;
                    XFont font = xte_makeFragFontStyled(
                        self, f, xte_fragPixelSize(self, f, blockPx));
                    /* 段前空隙吃进分摊量（段 0 无前空隙）；justification
                       并入空格 advance 的 Qt 口径在本模型落在"段间 xOff
                       变宽"，段内字形推进不变。 */
                    XMemset(&geom, 0, sizeof(geom)); /* 表格单元位清零 */
                    if (jcActive && s > 0) {
                        jcAcc += jcBonus +
                                 (jcGapIdx >= jcGaps - jcRem ? 1 : 0);
                        ++jcGapIdx;
                    }
                    geom.x = xStart + seg->xOff + jcAcc;
                    geom.baselineY = y + line->ascent;
                    geom.top = y;
                    geom.lineH = line->lineH;
                    geom.width = seg->width;
                    geom.fragOff = seg->start;
                    geom.fragLen = seg->len;
                    geom.blockIndex = i;
                    geom.fragIndex = seg->fragIdx;
                    geom.frag = f;
                    geom.font = &font;
                    geom.markerText = NULL;
                    geom.markerBullet = 0;
                    fn((XTextEdit*)self, &geom, ud);
                    XClassDeinit(&font);
                }
            }
            y += line->lineH > 0 ? line->lineH : 1;
        }
        lay.wordCount = 0; /* 词元池逐块复用（容量保留）。 */
    }
    /* 布局池用毕即释放（锚点几何不落盘边界不变）。 */
    if (lay.words) XFree_System(lay.words);
    if (lay.segs) XFree_System(lay.segs);
    if (lay.lines) XFree_System(lay.lines);
    XClassDeinit(&base);
    return y;
}

/* ==================== 锚点定位（B6） ==================== */

/** @brief 锚点行扫描上下文（与 xte_walkRich 同一套几何源）。 */
typedef struct XTEAnchorScan
{
    int blockIndex; /**< 目标块下标。 */
    int byteOffset; /**< 目标块内 UTF-8 字节偏移（绝对位置经 xte_docLocate）。 */
    int blockTop;   /**< 目标块首行顶 y（内容坐标）。 */
    int lineTop;    /**< 命中行顶 y（内容坐标）。 */
    int lastTop;    /**< 目标块最后发射几何的行顶（偏移越界兜底）。 */
    bool sawBlock;  /**< 是否见到目标块几何。 */
    bool lineSet;   /**< lineTop 是否已按偏移命中。 */
} XTEAnchorScan;

/** @brief 片段在块内的字节起点（块内偏移 = 前序片段文本长之和）。
 *  @details **坐标口径**：XTERichGeom 的 fragOff/fragLen 是**片段内**
 *           偏移（xte_buildWords 的 seg->start/len → xte_fillLines 的
 *           XTESeg.start/len，XTextEdit.c 的段发射 geom.fragOff =
 *           seg->start）；而锚点扫描拿到的 byteOffset 是**块内**偏移
 *           （xte_docLocate 按块文本累加）。两者必须相加换算到同一
 *           口径，否则块内第 2 个及以后片段的锚点永远匹配不上（Review
 *           2026-11-18 实锅：`<p><b>…</b><a name>` 的锚点全部落到块末行）。
 *  @param blk 目标块；可为 NULL（返回 0）。
 *  @param fragIndex 片段下标（越界钳到 [0, fragmentCount]）。
 *  @return 该片段首字节在块内的偏移。 */
static int xte_anchorFragStart(const XTDBlock* blk, int fragIndex)
{
    int j;
    int acc = 0;
    if (!blk) return 0;
    if (fragIndex < 0) fragIndex = 0;
    if (fragIndex > blk->fragmentCount) fragIndex = blk->fragmentCount;
    for (j = 0; j < fragIndex; ++j)
        acc += (int)XStrlen(xte_fragTextSafe(&blk->fragments[j]));
    return acc;
}

/** @brief 逐片段扫描：定位目标块内包含 byteOffset 的可视行行顶。
 *  @details 偏移落在词间空格上时取后一词所在行（Qt
 *           QTextLayout::lineForTextPosition 对行边界位置的归属近似）；
 *           列表标记单元按块首偏移 0 处理；表格网格单元（tableCell）
 *           不是文本行，跳过。段偏移经 xte_anchorFragStart 由「片段内」
 *           换算成「块内」再与 byteOffset 比较（多片段块必须换算）。
 *           Qt 对照：QWidgetTextControl::anchorPosition 取锚点所在
 *           **片段**的 rectForPosition（qwidgettextcontrol.cpp:3128-3137
 *           的 fragment.position()），不是整块末尾。 */
static void xte_anchorScanFrag(XTextEdit* self, const XTERichGeom* geom,
                               void* ud)
{
    const XTDBlock* blk = NULL;
    XTEAnchorScan* scan = (XTEAnchorScan*)ud;
    int segStart;
    int segEnd;
    if (!scan || !geom || geom->blockIndex != scan->blockIndex) return;
    if (geom->tableCell) return;
    if (!scan->sawBlock) {
        scan->sawBlock = true;
        scan->blockTop = geom->top;
        scan->lineTop = geom->top;
    }
    scan->lastTop = geom->top;
    if (scan->lineSet) return;
    if (!geom->frag) {
        /* 列表标记：代表块首。 */
        if (scan->byteOffset <= 0) {
            scan->lineTop = geom->top;
            scan->lineSet = true;
        }
        return;
    }
    if (self && self->m_textDoc && geom->blockIndex >= 0 &&
        geom->blockIndex < self->m_textDoc->m_blockCount)
        blk = &self->m_textDoc->m_blocks[geom->blockIndex];
    segStart = xte_anchorFragStart(blk, geom->fragIndex) + geom->fragOff;
    segEnd = segStart + geom->fragLen;
    if (segEnd > scan->byteOffset ||
        (segStart == 0 && scan->byteOffset == 0)) {
        scan->lineTop = geom->top;
        scan->lineSet = true;
    }
}

/** @brief 计算文档块内偏移的锚点行顶 y（内容坐标，未扣滚动）。
 *  @details 用 xte_walkRich 的**同一套**逐可视行几何（绘制/命中/滚动
 *           同源，不复制第二套布局）：命中块的首个片段几何给出块首行
 *           top，逐段按 fragOff/fragLen 找到包含目标偏移的可视行；空块
 *           （无任何片段几何发射）回落 blockTops 的块起始 y。
 *  @return 行顶 y（>=0）；目标块超出文档时返回 0。 */
static int xte_anchorY(const XTextEdit* self, int blockIndex, int byteOffset)
{
    XTEAnchorScan scan;
    int blockTops[XTD_MAX_BLOCKS];
    int i;
    if (!self) return 0;
    for (i = 0; i < XTD_MAX_BLOCKS; ++i) blockTops[i] = -1;
    XMemset(&scan, 0, sizeof(scan));
    scan.blockIndex = blockIndex;
    scan.byteOffset = byteOffset;
    xte_walkRich(self, xte_anchorScanFrag, &scan, blockTops);
    if (scan.sawBlock)
        return scan.lineSet ? scan.lineTop : scan.lastTop;
    if (blockIndex >= 0 && blockIndex < XTD_MAX_BLOCKS &&
        blockTops[blockIndex] >= 0)
        return blockTops[blockIndex];
    return 0;
}

/** @brief 预览绘制上下文。 */
typedef struct XTEPaintCtx
{
    XPainter* painter;
    const char* hover; /**< 悬停链接 URL（NULL=无；用于高亮）。 */
} XTEPaintCtx;

/** @brief 单片段绘制：图片原尺寸/字色/伪粗体/链接下划线/删除线/悬停
 *         高亮。软换行下片段可能拆到多个可视行，只绘制 geom 标注的字
 *         节子区间（fragOff/fragLen），其余行由对应段的回调绘制。 */
static void xte_paintFrag(XTextEdit* self, const XTERichGeom* geom, void* ud)
{
    XTEPaintCtx* ctx = (XTEPaintCtx*)ud;
    const XTDFragment* f = geom->frag;
    const char* full = "";
    const char* href = NULL;
    char buf[512];
    char* heap = NULL;
    char* txt;
    bool isLink;
    bool hovered = false;
    uint32_t fg;
    int baseline = geom->baselineY;
    (void)self;
    if (geom->tableCell) {
        /* 表格单元格网格线（B2）：浅灰描边，不铺底色——Qt 6.8.0 探针
           Markdown 表头 cell format 只有 FontWeight=700、BackgroundBrush
           无值（table2x3：bg=0），故名「表头加粗」而不加底。表头粗体由
           解析层写片段 bold 走既有的双描边绘制路径。
           [B4] 网格线宽读**表格格式**（XTDTableFormat::border，Qt
           QTextTableFormat::border 同款）：线宽 n ⇒ 画 n 层内缩描边
           （1 = 原单像素描边，缺省表格格式 border=1 ⇒ 像素不变）。 */
        int bw = geom->tableBorder > 0 ? geom->tableBorder : 1;
        int i;
        if (!ctx || !ctx->painter) return;
        /* [B9] 单元格背景（QTextTableCellFormat background）：非 0 时铺满
         * 格矩形（含表头行——Qt 探针 markdown 表头 bg=0 不铺，这里由 API
         * setTableCellFormat 显式设色才出现，缺省不铺）。 */
        if (geom->cellBg != 0u) {
            XRect bg = geom->tableRect;
            XPainter_fillRect(ctx->painter, &bg, geom->cellBg);
        }
#if XPAINTER_BRUSH_ON
        XPainter_setBrush_2(ctx->painter, XPainterBrushStyle_NoBrush);
#endif
        XPainter_setPen(ctx->painter, XTE_TABLE_BORDER);
        if (geom->tableCollapse && geom->tableEdges != 0x0F) {
            /* [B9] 边框合并：相邻格共享边只画一次（Qt borderCollapse=true，
             * qtextformat.cpp:3291「相邻边框合并为一条」）。逐边按 tableEdges
             * 位绘制，重用 rect 四边；表头末行底边恒画（tableHeader==2）。 */
            for (i = 0; i < bw; ++i) {
                XRect r = geom->tableRect;
                r.x += i;
                r.y += i;
                r.width -= 2 * i;
                r.height -= 2 * i;
                if (r.width <= 0 || r.height <= 0) break;
                if (geom->tableEdges & 1)
                    XPainter_drawLine(ctx->painter, r.x, r.y + i,
                                      r.x + r.width, r.y + i);
                if (geom->tableEdges & 2)
                    XPainter_drawLine(ctx->painter, r.x + i, r.y,
                                      r.x + i, r.y + r.height);
                if ((geom->tableEdges & 4) || geom->tableHeader == 2)
                    XPainter_drawLine(ctx->painter, r.x,
                                      r.y + r.height - 1 - i,
                                      r.x + r.width, r.y + r.height - 1 - i);
                if (geom->tableEdges & 8)
                    XPainter_drawLine(ctx->painter, r.x + r.width - 1 - i,
                                      r.y, r.x + r.width - 1 - i, r.y + r.height);
            }
        } else {
            /* 非合并（或四边齐全）：整框描边（B4 原口径）。 */
            for (i = 0; i < bw; ++i) {
                XRect r = geom->tableRect;
                r.x += i;
                r.y += i;
                r.width -= 2 * i;
                r.height -= 2 * i;
                if (r.width <= 0 || r.height <= 0) break;
                XPainter_drawRect(ctx->painter, &r);
            }
        }
        return;
    }
    if (!ctx || !ctx->painter || geom->width <= 0) return;
    if (geom->markerBullet) {
        /* 无序列表标记（对标 Qt QTextDocumentLayout::drawList 的三个分支，
         * qtextdocumentlayout.cpp:2217-2231）：尺寸 = 行距/3 的正方形外接
         * 框、行内垂直居中；ListDisc = 实心圆（填 + 描边）、ListCircle =
         * 空心圆（只描边）、ListSquare = 实心方块（整块填充）。位图字库无
         * "•" 字形，故与 Qt 一样画几何形而非字符。 */
        XRect b;
        int size = geom->lineH / 3;
        if (size < 3) size = 3;
        b.x = geom->x;
        b.y = geom->top + (geom->lineH - size) / 2;
        b.width = size;
        b.height = size;
        if (geom->markerBullet == (int)XTDListStyle_Square) {
            XPainter_fillRect(ctx->painter, &b, 0xFF000000u);
            return;
        }
#if XPAINTER_BRUSH_ON
        /* Disc 填充；Circle 只留环（NoBrush 关闭填充，painterBrushShouldFill
           同 Qt QBrush::NoBrush 语义）。 */
        if (geom->markerBullet == (int)XTDListStyle_Disc)
            XPainter_setBrush(ctx->painter, 0xFF000000u);
        else
            XPainter_setBrush_2(ctx->painter, XPainterBrushStyle_NoBrush);
#endif /* XPAINTER_BRUSH_ON */
        XPainter_setPen(ctx->painter, 0xFF000000u);
        XPainter_drawEllipse(ctx->painter, &b);
#if XPAINTER_BRUSH_ON
        XPainter_setBrush_2(ctx->painter, XPainterBrushStyle_NoBrush); /* 复原。 */
#endif /* XPAINTER_BRUSH_ON */
        return;
    }
    if (geom->markerText) {
        /* 列表项标记单元（frag==NULL）：块基字体、正文前景色绘制
         * （对标 Qt 列表项标记呈现）。 */
        XPainter_setFont(ctx->painter, geom->font);
        XPainter_drawText(ctx->painter, geom->x, geom->baselineY,
                          geom->markerText, 0xFF000000u);
        return;
    }
    full = xte_fragTextSafe(f);
    href = (f->fmt.anchorHref) ? XString_toUtf8(f->fmt.anchorHref) : NULL;
    if (f->image) {
        /* 图片片段：原尺寸绘制，底边贴基线（Qt 行内图片基线语义）。
         * width/height 缩放属性不做——子集边界，见 insertImage 注释。 */
        XPainter_drawImage(ctx->painter, f->image, geom->x,
                           geom->baselineY - XImage_height(f->image));
        return;
    }
    /* 取本段字节子区间为 NUL 串（栈缓冲优先，超长降级堆分配）。 */
    if (geom->fragLen < (int)sizeof(buf)) {
        XMemcpy(buf, full + geom->fragOff, (size_t)geom->fragLen);
        buf[geom->fragLen] = '\0';
        txt = buf;
    } else {
        heap = (char*)XMalloc_System((size_t)geom->fragLen + 1);
        if (!heap) return;
        XMemcpy(heap, full + geom->fragOff, (size_t)geom->fragLen);
        heap[geom->fragLen] = '\0';
        txt = heap;
    }
    isLink = (href && href[0] && txt[0]);
    if (!txt[0]) {
        if (heap) XFree_System(heap);
        return;
    }
    hovered = isLink && ctx->hover && XStrcmp(href, ctx->hover) == 0;
    /* 片段背景色（§8.0g5，span style background-color）：文本前铺行带
     * 背景矩形（建议不透明色——位图后端半透明混合语义子集边界，
     * 与悬停高亮同实现）。 */
    if (f->fmt.bgColor != 0u) {
        XRect bg;
        bg.x = geom->x;
        bg.y = geom->top;
        bg.width = geom->width;
        bg.height = geom->lineH;
        XPainter_fillRect(ctx->painter, &bg, f->fmt.bgColor);
    }
    /* 悬停高亮：链接片段带底色（对标 QLabel 悬停反馈）。 */
    if (hovered) {
        XRect bg;
        bg.x = geom->x;
        bg.y = geom->top;
        bg.width = geom->width;
        bg.height = geom->lineH;
        XPainter_fillRect(ctx->painter, &bg, XTE_LINK_HOVER_BG);
    }
    fg = (geom->cellFg != 0u) ? geom->cellFg
                              : (f->fmt.fgColor != 0 ? f->fmt.fgColor
                                                     : 0xFF000000u);
    if (isLink) fg = XTE_LINK_COLOR;
    /* 上下标基线偏移（对标 QTextCharFormat verticalAlignment：上标抬升
     * 约行高 2/5、下标下沉约行高 1/5 并钳在行盒内；字号缩放已在布局
     * 侧 xte_fragPixelSize 统一）。 */
    if (f->fmt.superScript) {
        baseline -= geom->lineH * 2 / 5;
    } else if (f->fmt.subScript) {
        baseline += geom->lineH / 5;
        if (baseline > geom->top + geom->lineH - 1)
            baseline = geom->top + geom->lineH - 1;
    }
    XPainter_setFont(ctx->painter, geom->font);
    XPainter_setPen(ctx->painter, fg);
    XPainter_drawText(ctx->painter, geom->x, baseline, txt, fg);
    if (geom->cellBold || f->fmt.bold) {
        /* 伪粗体：同基线 +1px 双描边（位图字库无粗体字形，对标 Qt
           无合成字体时的加粗近似）。cell 格式 bold 也走此路径。 */
        XPainter_drawText(ctx->painter, geom->x + 1, baseline, txt, fg);
    }
    if (f->fmt.underline || isLink) {
        /* 链接恒下划线（对标 Qt 富文本链接呈现）；下划线钳在行盒内。 */
        int uy = geom->baselineY + XTE_LINK_UNDERLINE_OFFSET;
        if (uy > geom->top + geom->lineH - 1)
            uy = geom->top + geom->lineH - 1;
        XPainter_drawLine(ctx->painter, geom->x, uy,
                          geom->x + geom->width, uy);
    }
    if (f->fmt.strikeOut) {
        int sy = geom->top + geom->lineH / 2;
        XPainter_drawLine(ctx->painter, geom->x, sy,
                          geom->x + geom->width, sy);
    }
    if (heap) XFree_System(heap);
}
#endif /* XTEXTDOCUMENT_ON */

/** @brief 预览态垂直滚动范围刷新（内容高度实测；视口=控件高度）。 */
static void xte_updatePreviewScroll(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    int contentH;
    if (!self || !self->m_richPreview) return;
    contentH = xte_walkRich(self, NULL, NULL, NULL);
    /* 统一走基类内容尺寸口径：AsNeeded 显隐/范围/几何排布/翻页步进
       均由基类 updateScrollBars 维护（此前直设滚动条 range 绕过基类，
       m_contentHeight 恒 0，resize/显隐联动脱节，条滞留默认几何）。 */
    XAbstractScrollArea_setContentSize((XAbstractScrollArea*)self,
                                       0, contentH);
#endif
}

/** @brief 清理预览态锚点交互残留（悬停/按压/手型光标）。 */
static void xte_resetAnchorState(XTextEdit* self)
{
    if (!self) return;
    if (self->m_hoverAnchor) {
        XClassDelete(self->m_hoverAnchor);
        self->m_hoverAnchor = NULL;
    }
    if (self->m_pressedAnchor) {
        XClassDelete(self->m_pressedAnchor);
        self->m_pressedAnchor = NULL;
    }
    XWidget_unsetCursor((XWidget*)self);
}

/** @brief 进入只读富文本预览（隐藏内嵌编辑器，壳逐块绘制文档）。 */
static bool xte_enterPreview(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    if (!self || !self->m_textDoc) return false;
    if (!self->m_richPreview) {
        self->m_richPreview = true;
        xte_resetAnchorState(self);
        if (self->m_editor) XWidget_hide((XWidget*)self->m_editor);
        xte_updatePreviewScroll(self);
        XWidget_update((XWidget*)self);
    }
    return true;
#else
    (void)self;
    return false;
#endif
}

/** @brief 退出预览回到纯文本编辑态（编辑类接口统一入口：编辑保持纯
 *         文本语义，所见即所存）。 */
static void xte_exitPreview(XTextEdit* self)
{
    if (!self || !self->m_richPreview) return;
    self->m_richPreview = false;
    xte_resetAnchorState(self);
    if (self->m_editor) XWidget_show((XWidget*)self->m_editor);
    /* 清预览态内容尺寸：编辑态壳滚动条按 AsNeeded 回归隐藏，
       内嵌编辑器重新占满视口（防与壳滚动条几何重叠）。 */
    XAbstractScrollArea_setContentSize((XAbstractScrollArea*)self, 0, 0);
    XWidget_update((XWidget*)self);
}

/* ============ 预览态链接交互（对标 QLabel 既有链接实现模式） ============ */

XString* XTextEdit_anchorAt(const XTextEdit* self, const XPoint* pos);

/** @brief 链接信号参数释放回调：释放列表内拷贝的 XString（对标
 *         XLabel 链接信号的所有权惯例）。 */
static void xte_linkSignal_del(XVarList* list)
{
    XVarList_args_1(list, XString*, link);
    if (link) XClassDelete((XClass*)link);
}

/** @brief 发射携带 XString* 堆拷贝的链接信号；无接收者时释放参数。 */
static void xte_emitLinkSignal(XTextEdit* self, size_t signal, const char* url)
{
    XString* copy;
    XVarList* args;
    if (!self || !((XObject*)self)->m_signalSlot) return;
    copy = XString_create_utf8(url ? url : "");
    if (!copy) return;
    args = XVarList_Create(XVar(XString*, copy));
    if (!args) {
        XClassDelete((XClass*)copy);
        return;
    }
    XObject_emitSignal((XObject*)self, signal, args, xte_linkSignal_del,
                       NULL, XEVENT_PRIORITY_NORMAL);
}

/** @brief 鼠标按下：记录按压链接（对标 QLabel 按下记录 m_pressedLink）。 */
static void VX_textEdit_mousePressEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XMouseEvent* me;
    XString* anchor;
    const char* url;
    if (!te || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS)
        return;
    if (!te->m_richPreview) return; /* 编辑态：子控件编辑器命中处理。 */
    me = (XMouseEvent*)event;
    anchor = XTextEdit_anchorAt(te, &me->m_position);
    url = (anchor && XString_toUtf8(anchor)) ? XString_toUtf8(anchor) : "";
    if (te->m_pressedAnchor) {
        XClassDelete(te->m_pressedAnchor);
        te->m_pressedAnchor = NULL;
    }
    if (url[0]) {
        te->m_pressedAnchor = XString_create_utf8(url);
        XEvent_accept(event);
    }
    if (anchor) XClassDelete(anchor);
}

/** @brief 鼠标释放：按下与释放命中同一链接时发 linkActivated（对标
 *         QLabel 释放同链激活）。 */
static void VX_textEdit_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XMouseEvent* me;
    XString* pressed;
    XString* anchor;
    if (!te || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE)
        return;
    if (!te->m_richPreview) return;
    pressed = te->m_pressedAnchor;
    te->m_pressedAnchor = NULL;
    if (!pressed) return;
    me = (XMouseEvent*)event;
    anchor = XTextEdit_anchorAt(te, &me->m_position);
    {
        const char* pUrl = XString_toUtf8(pressed);
        const char* aUrl = (anchor && XString_toUtf8(anchor))
                               ? XString_toUtf8(anchor)
                               : "";
        if (pUrl && pUrl[0] && aUrl[0] && XStrcmp(pUrl, aUrl) == 0) {
            xte_emitLinkSignal(te,
                               (size_t)XTextEdit_linkActivated_signal,
                               pUrl);
            XEvent_accept(event);
        }
    }
    XClassDelete(pressed);
    if (anchor) XClassDelete(anchor);
}

/** @brief 鼠标移动：进出/切换链接（URL 去重）时发射 linkHovered、
 *         切换手型光标并请求高亮重绘（对标 QLabel 悬停链路；离开链接
 *         载荷为空串）。 */
static void VX_textEdit_mouseMoveEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XMouseEvent* me;
    XString* anchor;
    const char* url;
    const char* hover;
    bool hasUrl;
    bool hasHover;
    bool changed;
    if (!te || !event || XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE)
        return;
    if (!te->m_richPreview) return;
    me = (XMouseEvent*)event;
    anchor = XTextEdit_anchorAt(te, &me->m_position);
    url = (anchor && XString_toUtf8(anchor)) ? XString_toUtf8(anchor) : "";
    hover = (te->m_hoverAnchor && XString_toUtf8(te->m_hoverAnchor))
                ? XString_toUtf8(te->m_hoverAnchor)
                : "";
    hasUrl = (url[0] != '\0');
    hasHover = (hover[0] != '\0');
    changed = (hasUrl != hasHover) ||
              (hasUrl && hasHover && XStrcmp(url, hover) != 0);
    if (changed) {
        XCursor cursor;
        if (te->m_hoverAnchor) {
            XClassDelete(te->m_hoverAnchor);
            te->m_hoverAnchor = NULL;
        }
        if (hasUrl) te->m_hoverAnchor = XString_create_utf8(url);
        xte_emitLinkSignal(te,
                           (size_t)XTextEdit_linkHovered_signal,
                           hasUrl ? url : "");
        /* 手型光标进出链接（对标 QLabel 悬停手型）。 */
        XCursor_init(&cursor);
        XCursor_setShape(&cursor, XCursor_PointingHand);
        XWidget_setCursor((XWidget*)te, &cursor);
        if (!hasUrl) XWidget_unsetCursor((XWidget*)te);
        XWidget_update((XWidget*)te);
    }
    if (anchor) XClassDelete(anchor);
}

static void VX_textEdit_resizeEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XWidget* vp;
    if (!te || !te->m_editor) return;
    /* 先回调基类：视口/滚动条/corner 几何排布（对标 QAbstractScrollArea::
       resizeEvent 的 updateScrollBars+updateWidgetPosition 链；此前缺失
       导致滚动条滞留默认几何、AsNeeded 显隐永不联动）。 */
    XClass_Parent(XAbstractScrollArea, EXWidget_ResizeEvent,
                  XWidgetEventSlot)(self, event);
    /* 内嵌编辑器=内容视图：铺基类视口（滚动条显示时右缘让位，对标
       Qt QTextEdit 的 viewport 扣除条宽；编辑态壳条隐藏时视口=整窗，
       几何与既有行为一致）。 */
    vp = XAbstractScrollArea_viewport((const XAbstractScrollArea*)te);
    if (vp) {
        XWidget_setGeometry((XWidget*)te->m_editor, 0, 0,
                            XWidget_width(vp), XWidget_height(vp));
    } else {
        XWidget_setGeometry((XWidget*)te->m_editor, 0, 0,
                            XWidget_width(self), XWidget_height(self));
    }
    /* 预览态视口高度变化：滚动范围随之刷新。 */
    xte_updatePreviewScroll(te);
}

/** @brief 预览态滚动平移重绘：内容随滚动条取值平移后整体重绘
 *         （paintEvent 内按条值 translate；对标 QTextEdit::
 *         scrollContentsBy 末尾 viewport()->update()）。 */
static void VX_textEdit_scrollContentsBy(XAbstractScrollArea* self,
                                         int dx, int dy)
{
    (void)dx;
    (void)dy;
    if (self) XWidget_update((XWidget*)self);
}

/** @brief 滚轮 → 滚动条步进（同 XScrollArea.c:150 复扫 r2 #48 口径：
 *         主导轴选条、value −= steps*3*20（正角度=滚向内容开头减小值）。
 *         此前继承基类 VX_asa_wheelEvent 的 stepBy(steps*3)：符号与
 *         Qt scrollByDelta 相反且单步缺省 1px，预览态下滚零位移。
 *         编辑态事件由内嵌 XPlainTextEdit 同款虚槽承接。 */
static void VX_textEdit_wheelEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XAbstractScrollArea* base;
    XScrollBar* bar;
    XPoint delta;
    int steps;
    int value;
    if (!te || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
#if XWINDOWEVENT_ON
    delta = XWheelEvent_angleDelta((XWheelEvent*)event);
#else
    delta.x = 0;
    delta.y = 0;
#endif
    {
        int ay = delta.y >= 0 ? delta.y : -delta.y;
        int ax = delta.x >= 0 ? delta.x : -delta.x;
        base = (XAbstractScrollArea*)te;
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

static void VX_textEdit_paintEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect r;
#if XTEXTDOCUMENT_ON
    XScrollBar* vsb;
    int scroll = 0;
    XTEPaintCtx ctx;
    if (!te || !event) return;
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
    r.x = 0; r.y = 0;
    r.width = XWidget_width(self);
    r.height = XWidget_height(self);
    /* 白色背景 */
    XPainter_fillRect(&painter, &r, 0xFFFFFFFFu);
    /* 视口边框：上/左 dark、下/右 light 的凹陷框（对标 QAbstractScrollArea
       默认 StyledPanel|Sunken，与 XPlainTextEdit/XLineEdit 手绘回退同款
       ——QTextBrowser 即带框滚动视口，无框时浏览器页只剩白底裸文，观感
       退化成输入框）。编辑态与内嵌编辑器边框同位重绘（幂等）；预览态
       编辑器隐藏，本框为唯一框源。 */
    {
        uint32_t dark = 0xFF808080u;
        uint32_t light = 0xFFE0E0E0u;
#if XPALETTE_ON
        XPalette palette = XWidget_palette(self);
        XColor c;
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Dark);
        if (XColor_rgba(&c) != 0u) dark = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Light);
        if (XColor_rgba(&c) != 0u) light = XColor_rgba(&c);
#endif /* XPALETTE_ON */
        XPainter_fillRect(&painter, &(XRect){0, 0, r.width, 1}, dark);
        XPainter_fillRect(&painter, &(XRect){0, 0, 1, r.height}, dark);
        XPainter_fillRect(&painter,
                          &(XRect){0, r.height - 1, r.width, 1}, light);
        XPainter_fillRect(&painter,
                          &(XRect){r.width - 1, 0, 1, r.height}, light);
    }
    if (!te->m_richPreview) {
        /* 编辑态：正文由内嵌编辑器子控件绘制，壳只铺底。 */
        XPainter_deinit(&painter);
        return;
    }
    /* 预览态：垂直滚动取值参与平移（与 xte_updatePreviewScroll 的
       范围口径一致）。 */
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)te);
    if (vsb) scroll = XScrollBar_value(vsb);
    if (scroll != 0)
        XPainter_translate(&painter, 0.0f, (float)-scroll);
    /* 裁剪到控件视口：富文本行按文档布局宽渲染，无裁剪时超出控件
       矩形的部分直接落进后备缓冲（全局图像系）压到邻居控件上
       （2026-10-03 demo 高级页目验实证：窄控件宽行溢出叠印）。滚动
       平移在裁剪之前完成，裁剪矩形即视口。 */
    {
        XRect clip;
        XRect_init(&clip, 1, 1, r.width - 2 > 0 ? r.width - 2 : 0,
                   r.height - 2 > 0 ? r.height - 2 : 0); /* 让开 1px 边框。 */
        XPainter_setClipRect(&painter, &clip, XPainterClipOperation_IntersectClip);
    }
    /* 渲染子集：逐块格式切换绘制（b/i/u/s、色/号、对齐、链接）。 */
    ctx.painter = &painter;
    ctx.hover = (te->m_hoverAnchor && XString_toUtf8(te->m_hoverAnchor))
                    ? XString_toUtf8(te->m_hoverAnchor)
                    : NULL;
    xte_walkRich(te, xte_paintFrag, &ctx, NULL);
    XPainter_deinit(&painter);
#else
    if (!te || !event) return;
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) return;
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
    XRect_init(&r, 0, 0, XWidget_width(self), XWidget_height(self));
    XPainter_fillRect(&painter, &r, 0xFFFFFFFFu);
    XPainter_deinit(&painter);
#endif
}

/* ==================== 选区格式落地与格式撤销记录 ====================
 * Qt 6.8 语义取证（qtextedit.cpp / qwidgettextcontrol.cpp 原文 + 本机
 * Qt 6.8.0 offscreen 探针 /tmp/qtprobe_textfmt）：
 * - 九个 setter（setFontPointSize/setFontFamily/setFontWeight/
 *   setFontUnderline/setFontItalic/setTextColor/setTextBackgroundColor/
 *   setCurrentFont/setAlignment）在 Qt 侧都经
 *   QWidgetTextControl::mergeCurrentCharFormat（qwidgettextcontrol.cpp:
 *   3082-3087 → QTextCursor::mergeCharFormat，qtextcursor.cpp:1917-1932）
 *   或 QTextCursor::mergeBlockFormat（qtextedit.cpp:750-760）：
 *   **有选区时只改选区覆盖的字符（块）**；无选区时只改「当前格式
 *   （插入格式）」/ 光标所在块，不动其余文档。
 *   探针实测：选中 "b" 调 setFontPointSize(24) ⇒ 仅 b 的 fragment 变
 *   24.0，a/c/d 仍缺省 0.0，一步撤销复原、currentCharFormatChanged 一次；
 *   无选区调用后键入 "X" ⇒ 只有 X 的 fragment 带 24.0，既有文本不变、
 *   不占撤销步（文档 availableUndoSteps 仍 0）。
 * - 本库承载：内嵌纯文本编辑器负责可见编辑/光标，字符级格式的唯一持久
 *   载体是 m_textDoc 的片段格式（富文本预览绘制 xte_walkRich 与 toHtml
 *   消费）。故：
 *   * 选区路径 → XTextCursor_mergeCharFormat 把属性合并进选区片段
 *     （Qt 同属性合并语义，只改被选字符、不动块级属性）；
 *   * 无选区路径 → 只改当前格式状态（「后续输入」格式）；字重/斜体/
 *     下划线/前景/底色同步内嵌编辑器（编辑态单字体渲染的整篇近似，见
 *     头文件各 setter 注），**族名/字号不下发编辑器字体**——已有文本时
 *     下发会把整篇既有可见文本改族/改字号（Qt 空选区不动既有字符，
 *     qtextcursor.cpp:1917-1929）；仅空文档下发兑现后续键入的渲染。
 * - 撤销：XTextDocument 的快照制撤销只回放**纯文本**
 *   （XTextDocument.c xtd_restoreSnapshot 注「格式不回放」）——若用它
 *   撤销格式变更，既撤不回格式，又会把文档里无关的富格式（setHtml 的
 *   粗体等）一并抹掉。故格式操作在本层自持「全文档格式快照」
 *   （逐片段字符格式 + 逐块对齐）的撤销/重做记录：一步一条、文本/选区/
 *   光标一律不动；编辑缓冲文本变化或文档按编辑器重建时记录整体失效
 *   （位置空间已变）。
 */

/** @brief 内嵌编辑器当前选区 → 文档位置区间（半开 [start, end)）。 */
static bool xte_editorSelection(const XTextEdit* self, int* start, int* end)
{
    XTextControl* ctl;
    int pos = 0;
    int anchor = 0;
    if (start) *start = 0;
    if (end) *end = 0;
    if (!self || !self->m_editor) return false;
    ctl = self->m_editor->m_control;
    if (!ctl) return false;
    XTextControl_textCursor(ctl, &pos, &anchor);
    if (pos == anchor) return false;
    if (pos > anchor) {
        if (start) *start = anchor;
        if (end) *end = pos;
    } else {
        if (start) *start = pos;
        if (end) *end = anchor;
    }
    return true;
}

#if XTEXTDOCUMENT_ON
/** @brief 块文本字节长（文档位置口径：每块文本字节 + 1 分隔符）。 */
static int xte_blockTextLen(const XTDBlock* blk);

/** @brief 一次格式操作里单个片段的字符格式（起始位置 + 字节长 + 格式）。 */
typedef struct XTeFmtRun
{
    int start;       /**< 片段起点（文档位置，含）。 */
    int len;         /**< 片段字节长（>0）。 */
    XTextFormat fmt; /**< 该片段的字符格式（属性空间，自持载荷）。 */
} XTeFmtRun;

/** @brief 全文档格式快照（撤销/重做记录的一侧）。 */
typedef struct XTeDocFmtSnap
{
    XTeFmtRun* runs; /**< 逐片段字符格式（堆数组，拥有；载荷自持）。 */
    int runCount;    /**< 片段数。 */
    int* aligns;     /**< 逐块对齐（堆数组，拥有；下标 = 块号）。 */
    int alignCount;  /**< 块数。 */
} XTeDocFmtSnap;

/** @brief 一次格式操作的双向记录（before=撤销目标，after=重做目标）。 */
typedef struct XTeFmtOp
{
    int kind;             /**< 0=字符格式 1=块对齐（撤销信号口径）。 */
    XTeDocFmtSnap before; /**< 变更前快照。 */
    XTeDocFmtSnap after;  /**< 变更后快照。 */
} XTeFmtOp;

/** @brief 格式撤销/重做栈深上限（超出丢最旧一条）。 */
#define XTE_FMT_UNDO_MAX 32

/** @brief 块文本起点（文档位置 = Σ(前序块文本字节 + 1)）。 */
static int xte_blockStartPos(const XTextDocument* doc, int bi)
{
    int i;
    int acc = 0;
    if (!doc || bi <= 0) return 0;
    if (bi > doc->m_blockCount) bi = doc->m_blockCount;
    for (i = 0; i < bi; ++i)
        acc += xte_blockTextLen(&doc->m_blocks[i]) + 1;
    return acc;
}

/** @brief 文档位置所在块号（越界钳末块；口径同 XTextDocument_findBlock）。 */
static int xte_blockIndexAt(const XTextDocument* doc, int pos)
{
    int i;
    int acc = 0;
    if (!doc || !doc->m_blocks || doc->m_blockCount <= 0) return 0;
    if (pos < 0) pos = 0;
    for (i = 0; i < doc->m_blockCount; ++i) {
        int n = xte_blockTextLen(&doc->m_blocks[i]);
        if (pos < acc + n + 1) return i;
        acc += n + 1;
    }
    return doc->m_blockCount - 1;
}

/** @brief 释放格式快照载荷（幂等）。 */
static void xte_docFmtSnapClear(XTeDocFmtSnap* snap)
{
    int i;
    if (!snap) return;
    if (snap->runs) {
        for (i = 0; i < snap->runCount; ++i)
            XTextFormat_deinit(&snap->runs[i].fmt);
        XFree_System(snap->runs);
        snap->runs = NULL;
    }
    snap->runCount = 0;
    if (snap->aligns) {
        XFree_System(snap->aligns);
        snap->aligns = NULL;
    }
    snap->alignCount = 0;
}

/** @brief 抓取全文档格式快照（字符格式逐片段 + 块对齐逐块）。
 * @param out 输出快照（旧载荷先释放；捕获失败置空）。
 * @param doc 目标文档（借用）。
 * @return 成功返回 true；无文档/无块/分配失败返回 false。
 */
static bool xte_docFmtSnapCapture(XTeDocFmtSnap* out, const XTextDocument* doc)
{
    int bi;
    int fi;
    int cap = 0;
    int n = 0;
    if (!out) return false;
    XMemset(out, 0, sizeof(*out));
    if (!doc || !doc->m_blocks || doc->m_blockCount <= 0) return false;
    for (bi = 0; bi < doc->m_blockCount; ++bi)
        cap += doc->m_blocks[bi].fragmentCount;
    if (cap > 0) {
        out->runs = (XTeFmtRun*)XMalloc_System(sizeof(XTeFmtRun) * (size_t)cap);
        if (!out->runs) return false;
    }
    out->aligns = (int*)XMalloc_System(sizeof(int) * (size_t)doc->m_blockCount);
    if (!out->aligns) {
        if (out->runs) XFree_System(out->runs);
        out->runs = NULL;
        return false;
    }
    out->alignCount = doc->m_blockCount;
    for (bi = 0; bi < doc->m_blockCount; ++bi) {
        const XTDBlock* blk = &doc->m_blocks[bi];
        int fragOff = 0;
        int biStart = xte_blockStartPos(doc, bi);
        out->aligns[bi] = blk->alignment;
        for (fi = 0; fi < blk->fragmentCount; ++fi) {
            int flen = (int)XStrlen(xte_fragTextSafe(&blk->fragments[fi]));
            if (flen > 0) {
                XTeFmtRun* r = &out->runs[n];
                XMemset(r, 0, sizeof(*r)); /* 堆值先清零（转换入口防呆）。 */
                r->start = biStart + fragOff;
                r->len = flen;
                XTextDocument_charFormatToTextFormat(&r->fmt,
                                                     &blk->fragments[fi].fmt);
                ++n;
            }
            fragOff += flen;
        }
    }
    out->runCount = n;
    return true;
}

/** @brief 把快照回写文档（逐片段 SetFormat 替换 + 逐块对齐）。
 * @details 只改格式、不动文本 ⇒ 文档位置空间稳定，按快照位置逐段回放。
 */
static void xte_docFmtSnapRestore(const XTeDocFmtSnap* snap, XTextDocument* doc)
{
    int i;
    int limit;
    if (!snap || !doc) return;
    for (i = 0; i < snap->runCount; ++i) {
        if (snap->runs[i].len > 0)
            XTextDocument_setCharFormatRange(doc, snap->runs[i].start,
                                             snap->runs[i].len,
                                             &snap->runs[i].fmt, false);
    }
    limit = snap->alignCount;
    if (doc->m_blockCount < limit) limit = doc->m_blockCount;
    for (i = 0; i < limit; ++i) {
        if (doc->m_blocks[i].alignment != snap->aligns[i])
            XTextDocument_setBlockAlignment(doc, i, snap->aligns[i]);
    }
}

/** @brief 释放一条格式操作记录。 */
static void xte_fmtOpFree(XTeFmtOp* op)
{
    if (!op) return;
    xte_docFmtSnapClear(&op->before);
    xte_docFmtSnapClear(&op->after);
    XFree_System(op);
}

/** @brief 清空一个格式栈（逐条释放后清容器）。 */
static void xte_fmtStackClear(XVector* stack)
{
    int i;
    int n;
    if (!stack) return;
    n = (int)XVector_size_base((const XContainer*)stack);
    for (i = 0; i < n; ++i) {
        XTeFmtOp* op = *(XTeFmtOp**)XVector_at_base(stack, i);
        xte_fmtOpFree(op);
    }
    XVector_clear_base((XContainer*)stack);
}
#endif /* XTEXTDOCUMENT_ON */

/** @brief 清空格式撤销/重做记录（文本变化/文档重建/析构时调用）。 */
static void xte_fmtStacksClearAll(XTextEdit* self)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    xte_fmtStackClear(self->m_fmtUndo);
    xte_fmtStackClear(self->m_fmtRedo);
#endif
}

/* ==================== 编辑态逐行对齐（text-align 2026-11-29） ==========
 * Qt 的块对齐是**逐块（段落）属性**：QTextEdit::setAlignment 走
 * QTextCursor::mergeBlockFormat（qtextedit.cpp:750-760），alignment() 读
 * textCursor().blockFormat().alignment()（qtextedit.cpp:766-770）。编辑态
 * 可见文本由内嵌单字体 XPlainTextEdit 呈现，平铺行模型没有逐块格式 ⇒ 壳
 * 以「逻辑行号 → 对齐」数组（m_lineAligns）承载，经
 * XTextControl_setLineAlignmentProvider 注入控制器；绘制/光标/命中/选区
 * 四个几何读点按 row->line 同源消费（XTextControl.c 的
 * xtc_lineAlignmentOf）。文档块对齐另由 XTextDocument 承载（预览/导出
 * 真值），两者在平铺重建（xte_lineAlignsToDoc）与格式快照恢复
 * （xte_lineAlignsFromDoc）时互相同步。
 */

/** @brief 逐行对齐数组当前长度（0 = 未初始化/空）。 */
static int xte_lineAlignCount(const XTextEdit* self)
{
    if (!self || !self->m_lineAligns) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_lineAligns);
}

/** @brief 第 line 行的**原始**数组值（0 = 未设；越界/无数组返回 0）。 */
static int xte_lineAlignRaw(const XTextEdit* self, int line)
{
    const int* v;
    if (!self || !self->m_lineAligns || line < 0 ||
        line >= xte_lineAlignCount(self))
        return 0;
    v = (const int*)XVector_at_base(self->m_lineAligns, line);
    return v ? *v : 0;
}

/** @brief 写第 line 行原始值（越界/无数组忽略；0 = 清除该行显式值）。 */
static void xte_lineAlignSet(XTextEdit* self, int line, int alignment)
{
    int* v;
    if (!self || !self->m_lineAligns || line < 0 ||
        line >= xte_lineAlignCount(self))
        return;
    v = (int*)XVector_at_base(self->m_lineAligns, line);
    if (v) *v = alignment;
}

/** @brief 确保数组长度 = count（增长补 fill、收缩截尾；无数组时创建）。
 * @return true=长度已就位；false=容器创建/扩容失败。 */
static bool xte_lineAlignsResize(XTextEdit* self, int count, int fill)
{
    int n;
    if (!self) return false;
    if (!self->m_lineAligns)
        self->m_lineAligns = XVector_create(sizeof(int));
    if (!self->m_lineAligns) return false;
    if (count < 0) count = 0;
    n = xte_lineAlignCount(self);
    while (n < count) {
        if (!XVector_push_back_1_base(self->m_lineAligns, &fill)) return false;
        ++n;
    }
    if (n > count)
        XVector_remove_base(self->m_lineAligns, count, n - count);
    return true;
}

/** @brief 逐行对齐 provider 回调（ud = XTextEdit*）。
 * @details 返回该行有效对齐：数组原始值非 0 用数组值，否则回落
 *          m_alignment（缺省 1=AlignLeft）。XTextControl 的
 *          xtc_lineAlignmentOf 对 0 返回值还有一层回落，双保险。 */
static int xte_lineAlignProvider(void* ud, int line)
{
    XTextEdit* self = (XTextEdit*)ud;
    int fallback;
    int v;
    if (!self) return (int)XTextControlAlign_Left;
    fallback = self->m_alignment != 0 ? self->m_alignment
                                      : (int)XTextControlAlign_Left;
    v = xte_lineAlignRaw(self, line);
    return v != 0 ? v : fallback;
}

/** @brief 文本行数（'\n' 计数 + 1；NULL 视为单空行 ⇒ 1）。 */
static int xte_textLineCount(const char* s)
{
    int n = 1;
    if (!s) return 1;
    while (*s) {
        if (*s == '\n') ++n;
        ++s;
    }
    return n;
}

/** @brief 位置 pos 所在逻辑行号（'\n' 计数；pos 钳到 [0, 文本长]）。 */
static int xte_textLineOfPos(const char* s, int pos)
{
    int line = 0;
    int i = 0;
    if (!s) return 0;
    if (pos < 0) pos = 0;
    while (s[i] && i < pos) {
        if (s[i] == '\n') ++line;
        ++i;
    }
    return line;
}

/** @brief 控制器位置 → 逻辑行号（与 xtc_posToLineCol 同口径；无控制器 0）。
 * @details 直接读控制器的行模型（位置空间与 XTextEdit 的选区/光标同源），
 *          不额外分配纯文本。 */
static int xte_ctlLineOfPos(const XTextControl* ctl, int pos)
{
    int i;
    int start = 0;
    if (!ctl || ctl->m_lineCount <= 0) return 0;
    if (pos < 0) pos = 0;
    for (i = 0; i < ctl->m_lineCount; ++i) {
        int len = ctl->m_lines[i].len;
        if (pos <= start + len || i == ctl->m_lineCount - 1) return i;
        start += len + 1;
    }
    return ctl->m_lineCount - 1;
}

/** @brief 把编辑缓冲当前纯文本记为差量基线（m_lineAlignText）。
 * @details 空文档时 toPlainText 返回堆上 ""（仍按 "" 记基线，不视为
 *          "无数据"而保留旧基线——否则下一次键入按旧行号差量）；分配失败
 *          （NULL）同样按 "" 记，宁可让一次差量退化为整篇替换。 */
static void xte_lineAlignsSyncText(XTextEdit* self)
{
    char* plain;
    if (!self || !self->m_lineAlignText || !self->m_editor) return;
    plain = XPlainTextEdit_toPlainText(self->m_editor);
    XString_assign_utf8(self->m_lineAlignText, plain ? plain : "");
    if (plain) XFree_System(plain);
}

/** @brief 内容整体替换：清空逐行对齐并刷新基线。
 * @details Qt 的 setPlainText/setHtml 会重置块格式（QTextDocument 的
 *          clear+装入语义，qtextdocument.cpp setPlainText "undo/redo
 *          history is reset" 同拍）⇒ 逐行对齐一并清零（0=未设 ⇒ 回落
 *          m_alignment=Left），不让旧行的对齐搬到新文本上。 */
static void xte_lineAlignsReset(XTextEdit* self)
{
    if (!self) return;
    xte_lineAlignsResize(self, 0, 0);
    xte_lineAlignsSyncText(self);
}

#if XTEXTDOCUMENT_ON
/** @brief 从文档块对齐刷新逐行数组（setDocument/setHtml/setMarkdown 与
 *         格式快照恢复后调用；块号=行号口径，按编辑器行数上限截断）。 */
static void xte_lineAlignsFromDoc(XTextEdit* self)
{
    int i;
    int n;
    if (!self) return;
    if (!self->m_textDoc) {
        xte_lineAlignsReset(self);
        return;
    }
    n = XTextDocument_blockCount(self->m_textDoc);
    if (self->m_editor && self->m_editor->m_control &&
        self->m_editor->m_control->m_lineCount > 0 &&
        n > self->m_editor->m_control->m_lineCount)
        n = self->m_editor->m_control->m_lineCount;
    xte_lineAlignsResize(self, n, 0);
    for (i = 0; i < n; ++i)
        xte_lineAlignSet(self, i,
                         XTextDocument_blockAlignment(self->m_textDoc, i));
    xte_lineAlignsSyncText(self);
}
#endif /* XTEXTDOCUMENT_ON */

/** @brief 平铺重建后把逐行数组回灌文档块（预览/导出保留逐行对齐）。
 * @details 文档按编辑器纯文本重建会把块对齐复位（XTextDocument_setPlainText
 *          = clear + 装入）⇒ 重建后按数组回写非 0 对齐（0=未设保持文档
 *          缺省，不把"未设"伪造成显式 Left）。 */
static void xte_lineAlignsToDoc(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    int i;
    int n;
    if (!self || !self->m_textDoc) return;
    n = xte_lineAlignCount(self);
    if (n > XTextDocument_blockCount(self->m_textDoc))
        n = XTextDocument_blockCount(self->m_textDoc);
    for (i = 0; i < n; ++i) {
        int v = xte_lineAlignRaw(self, i);
        if (v != 0 &&
            XTextDocument_blockAlignment(self->m_textDoc, i) != v)
            XTextDocument_setBlockAlignment(self->m_textDoc, i, v);
    }
#else
    (void)self;
#endif
}

#if XTEXTDOCUMENT_ON
/** @brief 压入一条格式操作记录（before 载荷转移；after 现场抓取）。
 * @details 新操作使重做历史失效（Qt 同语义）；栈深超上限丢最旧一条。
 * @param before 变更前快照（本函数接管载荷，失败时也已释放）。
 * @param kind 0=字符格式 1=块对齐。
 * @return 成功返回 true。
 */
static bool xte_fmtOpPush(XTextEdit* self, XTeDocFmtSnap* before, int kind)
{
    XTeFmtOp* op;
    int n;
    if (!self || !before || !self->m_textDoc || !self->m_fmtUndo ||
        !self->m_fmtRedo) {
        xte_docFmtSnapClear(before);
        return false;
    }
    op = (XTeFmtOp*)XMalloc_System(sizeof(*op));
    if (!op) {
        xte_docFmtSnapClear(before);
        return false;
    }
    XMemset(op, 0, sizeof(*op)); /* 堆值显式清零（MSVC /RTC1 防呆）。 */
    op->kind = kind;
    op->before = *before; /* 载荷转移。 */
    XMemset(before, 0, sizeof(*before));
    if (!xte_docFmtSnapCapture(&op->after, self->m_textDoc)) {
        xte_fmtOpFree(op);
        return false;
    }
    xte_fmtStackClear(self->m_fmtRedo);
    n = (int)XVector_size_base((const XContainer*)self->m_fmtUndo);
    if (n >= XTE_FMT_UNDO_MAX) {
        XTeFmtOp* oldest = *(XTeFmtOp**)XVector_at_base(self->m_fmtUndo, 0);
        xte_fmtOpFree(oldest);
        XVector_remove_base(self->m_fmtUndo, 0, 1);
    }
    if (!XVector_push_back_1_base(self->m_fmtUndo, &op)) {
        xte_fmtOpFree(op);
        return false;
    }
    return true;
}

/** @brief 格式操作落定后的收尾：真源位、清文档自带撤销栈、重绘。 */
static void xte_docFormatCommitted(XTextEdit* self)
{
    if (!self || !self->m_textDoc) return;
    self->m_docRichSource = 1;
    /* 格式操作的文档位置快照不入文档撤销栈（该栈只回放纯文本，见本节
       头注释）；清掉以免误导 isUndoAvailable 并白占内存。 */
    XTextDocument_clearUndoRedoStacks(self->m_textDoc,
                                      (int)XTDStacks_UndoAndRedoStacks);
    XWidget_update((XWidget*)self);
}

/** @brief 保证富文本文档文本 == 内嵌编辑缓冲文本（选区位置映射守卫）。
 * @details 文档落后于编辑器（编辑缓冲键入会清 m_docRichSource）或两者
 *          文本不等时按编辑器纯文本重建——与 toHtml/print 的「文档真源/
 *          回落」口径同源。重建丢弃既有富格式（平铺纯文本镜像架构的既有
 *          边界，见头文件）。
 * @return 文档可用返回 true。
 */
static bool xte_ensureDocText(XTextEdit* self)
{
    char* ed;
    char* dc;
    bool same;
    if (!self || !self->m_textDoc || !self->m_editor) return false;
    if (self->m_richPreview) return true; /* 预览态：文档即可见真源，不重建。 */
    if (!self->m_docRichSource) {
        xte_syncDocFromEditor(self);
        self->m_docRichSource = 1;
        return true;
    }
    ed = XPlainTextEdit_toPlainText(self->m_editor);
    dc = XTextDocument_toPlainText(self->m_textDoc);
    same = (ed != NULL && dc != NULL && XStrcmp(ed, dc) == 0);
    if (ed) XFree_System(ed);
    if (dc) XFree_System(dc);
    if (!same) {
        xte_syncDocFromEditor(self);
        self->m_docRichSource = 1;
    }
    return true;
}

/** @brief 把字符格式修饰合并进当前选区（Qt 选区路径）。
 * @details Qt QTextEdit 九个 setter → QWidgetTextControl::mergeCurrentCharFormat
 *          （qwidgettextcontrol.cpp:3082-3087）：有选区 ⇒ 属性合并进选区
 *          覆盖的全部字符；无选区 ⇒ 只改插入格式。本函数承载前者。
 * @param modifier 修饰格式（仅携带本次要设的属性）。
 * @return true=有选区且已落文档；false=无选区/预览态/文档不可用。
 */
static bool xte_mergeSelectionCharFormat(XTextEdit* self,
                                         const XTextCharFormat* modifier)
{
    XTextCursor cur;
    XTeDocFmtSnap before;
    int start = 0;
    int end = 0;
    bool merged = false;
    if (!self || !modifier || !self->m_textDoc) return false;
    /* 预览态：内嵌编辑器已隐藏且文档结构可能来自 HTML/表格（与编辑缓冲
       字节偏移不同口径）⇒ 不落选区（Qt 预览只读，无编辑选区）。 */
    if (self->m_richPreview) return false;
    if (!xte_editorSelection(self, &start, &end)) return false;
    if (!xte_ensureDocText(self)) return false;
    if (!xte_editorSelection(self, &start, &end)) return false;
    if (!xte_docFmtSnapCapture(&before, self->m_textDoc)) return false;
    XTextCursor_init(&cur, self->m_textDoc);
    XTextCursor_setPosition(&cur, start, (int)XTextCursorMode_MoveAnchor);
    XTextCursor_setPosition(&cur, end, (int)XTextCursorMode_KeepAnchor);
    if (XTextCursor_hasSelection(&cur)) {
        /* 只改被选字符的片段格式：块级属性（对齐/缩进）不受影响，与 Qt
           mergeCharFormat → QTextDocumentPrivate::setCharFormat
           （qtextcursor.cpp:786-830，MergeFormat）同口径。 */
        XTextCursor_mergeCharFormat(&cur, modifier);
        merged = true;
    }
    XTextCursor_deinit(&cur);
    if (!merged) {
        xte_docFmtSnapClear(&before);
        return false;
    }
    xte_fmtOpPush(self, &before, 0);
    xte_docFormatCommitted(self);
    XTextEdit_currentCharFormatChanged_signal(self);
    return true;
}

/** @brief 把格式并入内嵌控制器的**插入格式**（无选区 setter 路径；SP-02）。
 * @details 对标 Qt：QTextEdit::setFontFamily/setFontPointSize（qtextedit.cpp:
 *          860-881）→ QWidgetTextControl::mergeCurrentCharFormat
 *          （qwidgettextcontrol.cpp:3082-3087）→ QTextCursor::mergeCharFormat
 *          的空选区分支只写 cursor.charFormat（qtextcursor.cpp:1916-1929）
 *          ⇒ 既有字符不动、后续键入携带新格式。本库编辑态可见文本由内嵌
 *          单字体编辑器整篇渲染，不能把族/号下发编辑器（会整篇改既有文本）
 *          ⇒ 只把族/号写进控制器的插入格式（m_charFormatSpec），由控制器
 *          的编辑态格式覆盖段在**键入字符**上兑现可见渲染（SP-02）。
 * @param self 目标控件；无内嵌编辑器/控制器时无操作。
 * @param modifier 待并入的格式（借用；NULL 无操作）。
 */
static void xte_mergeInsertCharFormat(XTextEdit* self,
                                      const XTextCharFormat* modifier)
{
    if (!self || !self->m_editor || !self->m_editor->m_control) return;
    XTextControl_mergeInsertCharFormatEx(self->m_editor->m_control, modifier);
}

/** @brief 把对齐落进块范围（Qt QTextCursor::mergeBlockFormat 的块口径）。
 * @details 目标块 = [blocksFind(start), blocksFind(end)]（选区终点所在块
 *          计入；探针 P12：pos 0..6 覆盖块 0/1/2）；只改 alignment，
 *          indent/heading 原样保留（merge 而非替换）。
 * @param start,end 文档位置区间（无选区时 start==end ⇒ 当前块）。
 * @return 实际改变的块数（0 = 全部同值 ⇒ 文档不动；同值早退沿用
 *         XTextDocument_setBlockFormatRange。同值空撤销步由调用方
 *         XTextEdit_setAlignment 在壳层压入——Qt 6.8 实测同值仍入一步
 *         撤销（qtextdocument_p.cpp:778-786 无条件 appendUndoItem），
 *         见 :3343 落点）。
 */
static int xte_applyBlockAlignment(XTextEdit* self, int start, int end,
                                   int alignment)
{
    XTextDocument* doc;
    int bi1;
    int bi2;
    int bi;
    int changed = 0;
    if (!self || !self->m_textDoc) return 0;
    doc = self->m_textDoc;
    bi1 = xte_blockIndexAt(doc, start);
    bi2 = xte_blockIndexAt(doc, end);
    if (bi2 < bi1) bi2 = bi1;
    for (bi = bi1; bi <= bi2; ++bi)
        if (doc->m_blocks[bi].alignment != alignment) {
            changed = 1;
            break;
        }
    if (!changed) return 0;
    XTextDocument_beginEditBlock(doc);
    for (bi = bi1; bi <= bi2; ++bi) {
        const XTDBlock* blk = &doc->m_blocks[bi];
        if (blk->alignment == alignment) continue;
        /* 只并对齐、保留缩进/标题级（Qt mergeBlockFormat 语义）。 */
        XTextDocument_setBlockFormatRange(doc, xte_blockStartPos(doc, bi),
                                          xte_blockTextLen(blk), alignment,
                                          (int)blk->indentLevel,
                                          (int)blk->headingLevel);
    }
    XTextDocument_endEditBlock(doc);
    return changed;
}

/** @brief 撤销一步格式操作（true = 已消费本次 undo）。
 * @details 恢复 before 快照（文本/选区/光标不动）；记录转入重做栈。
 */
static bool xte_fmtUndoStep(XTextEdit* self)
{
    XTeFmtOp* op;
    int n;
    if (!self || !self->m_textDoc || !self->m_fmtUndo || !self->m_fmtRedo)
        return false;
    n = (int)XVector_size_base((const XContainer*)self->m_fmtUndo);
    if (n <= 0) return false;
    op = *(XTeFmtOp**)XVector_at_base(self->m_fmtUndo, n - 1);
    XVector_remove_base(self->m_fmtUndo, n - 1, 1); /* 取出（不释放）。 */
    if (!op) return false;
    xte_docFmtSnapRestore(&op->before, self->m_textDoc);
    /* [text-align] 快照恢复逐块对齐 ⇒ 逐行数组随后从文档块刷新
       （编辑态 provider 与撤销/重做同源；否则编辑面仍按撤销前的数组画）。 */
    xte_lineAlignsFromDoc(self);
    xte_docFormatCommitted(self);
    if (op->kind == 0)
        XTextEdit_currentCharFormatChanged_signal(self);
    XVector_push_back_1_base(self->m_fmtRedo, &op);
    return true;
}

/** @brief 重做一步格式操作（与 xte_fmtUndoStep 对称，恢复 after 快照）。 */
static bool xte_fmtRedoStep(XTextEdit* self)
{
    XTeFmtOp* op;
    int n;
    if (!self || !self->m_textDoc || !self->m_fmtUndo || !self->m_fmtRedo)
        return false;
    n = (int)XVector_size_base((const XContainer*)self->m_fmtRedo);
    if (n <= 0) return false;
    op = *(XTeFmtOp**)XVector_at_base(self->m_fmtRedo, n - 1);
    XVector_remove_base(self->m_fmtRedo, n - 1, 1); /* 取出（不释放）。 */
    if (!op) return false;
    xte_docFmtSnapRestore(&op->after, self->m_textDoc);
    /* [text-align] 与撤销对称：重做后的块对齐刷新回逐行数组。 */
    xte_lineAlignsFromDoc(self);
    xte_docFormatCommitted(self);
    if (op->kind == 0)
        XTextEdit_currentCharFormatChanged_signal(self);
    XVector_push_back_1_base(self->m_fmtUndo, &op);
    return true;
}
#endif /* XTEXTDOCUMENT_ON */

/* ==================== 生命周期与虚表 ==================== */

#if XINPUTMETHOD_ON
/**
 * @brief      ImEnabled 的壳级 enabled 闸（对标 QTextEdit::inputMethodQuery
 *             两参 qtextedit.cpp:1824 `ImEnabled: isEnabled() && !isReadOnly()`）。
 * @details    内嵌编辑器/控制器的 ImEnabled 只反映只读态
 *             （XTextControlInteraction_TextEditable，XTextControl.c:5529-5533），
 *             不认识壳的 WA_Disabled；QTextEdit 本体禁用时 Qt 回 false。故在
 *             IME 入口补一道 XWidget_isEnabled 闸：壳禁用时直接产出 Bool(false)，
 *             不落控制器（本机 Qt 6.8.0 offscreen 探针 setEnabled(false)→false）。
 *             其余查询/可用态返回 false 表示「不拦截，照常转发内嵌编辑器」。
 * @param te   目标控件（借用）；NULL 不拦截。
 * @param query 查询项。
 * @param out  命中所需的输出变体（Bool false，调用方负责 XClassDelete）。
 * @return true=已产出 *out 供调用方直接返回；false=照常转发。
 */
static bool xte_imeEnabledGate(const XTextEdit* te, XInputMethodQuery query,
                               XVariant** out)
{
    bool enabled = false;
    if (!te || query != XInputMethodQuery_ImEnabled) return false;
    if (XWidget_isEnabled((const XWidget*)te)) return false;
    *out = XVariant_create(&enabled, sizeof(enabled), XVariantType_Bool);
    return true;
}

/**
 * @brief      输入法查询虚槽：转发内嵌编辑器（对标 QTextEdit::
 *             inputMethodQuery 委托内建 QTextDocument/QTextControl）。
 * @details    本控件以内嵌 XPlainTextEdit 承载编辑能力（编辑器几何铺满
 *             壳、原点重合，局部坐标无需换算），经其虚表分派到已重载的
 *             查询槽（内部再委托 XTextControl 全枚举），使 ImCursorRectangle
 *             返回真实光标矩形、ImSurroundingText/ImCursorPosition/
 *             ImCurrentSelection 返回真实文本态；无内嵌编辑器返回 NULL
 *             （等价无效 QVariant）。ImEnabled 先过 xte_imeEnabledGate 壳级
 *             enabled 闸（禁用态翻 false）。
 */
static XVariant* VX_textEdit_inputMethodQuery(const XWidget* self,
                                              XInputMethodQuery query)
{
    XTextEdit* te = (XTextEdit*)self;
    XVariant* gated = NULL;
    if (!te || !te->m_editor) return NULL;
    if (xte_imeEnabledGate(te, query, &gated)) return gated;
    return XWidget_inputMethodQuery_base((const XWidget*)te->m_editor, query);
}
#endif /* XINPUTMETHOD_ON */

/* 资源加载虚槽的**基类缺省实现**（对标 QTextEdit::loadResource 缺省行为，
 * qtextedit.cpp:1481-1487）；挂表见 class_init，定义见本文件后段
 * 「XTextEdit_loadResource」处。 */
static XVariant* VXTextEdit_loadResource(XTextEdit* self, int type,
                                         const char* name);

#if XTEXTDOCUMENT_ON
/* [SCROLLANCHOR 2026-12-10] Show 事件槽：消费挂起锚点（对标
 * QTextEdit::showEvent，qtextedit.cpp:1892-1903）。定义见
 * XTextEdit_scrollToAnchor 之后（需调用其可见路径与挂起槽清理）；
 * 与定义/挂表同挂 XTEXTDOCUMENT_ON（裁剪构建 scrollToAnchor 为无操作）。 */
static void VX_textEdit_showEvent(XWidget* self, XEvent* event);
#endif /* XTEXTDOCUMENT_ON */

static void VXTextEdit_deinit(XTextEdit* self)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    /* 仅释放内部默认文档；setDocument 接管的外部文档所有权归调用方。 */
    if (self->m_textDoc && self->m_textDocOwned) {
        XClassDelete((XClass*)self->m_textDoc);
    }
    self->m_textDoc = NULL;
#endif
    /* 预览态锚点交互承载（对象拥有）。 */
    xte_resetAnchorState(self);
    /* [B7] 选区格式操作的撤销/重做记录（XTextFormat 载荷 + 容器）。 */
    xte_fmtStacksClearAll(self);
    if (self->m_fmtUndo) {
        XClassDelete((XClass*)self->m_fmtUndo);
        self->m_fmtUndo = NULL;
    }
    if (self->m_fmtRedo) {
        XClassDelete((XClass*)self->m_fmtRedo);
        self->m_fmtRedo = NULL;
    }
    /* [text-align] 逐行对齐数组与差量基线文本（对象拥有）。放在内嵌编辑器
       销毁之后释放：编辑器析构若引发任何信号回调，provider/数组仍可用。 */
    if (self->m_editor) {
        XClassDelete((XClass*)self->m_editor);
        self->m_editor = NULL;
    }
    if (self->m_lineAligns) {
        XClassDelete((XClass*)self->m_lineAligns);
        self->m_lineAligns = NULL;
    }
    if (self->m_lineAlignText) {
        XClassDelete((XClass*)self->m_lineAlignText);
        self->m_lineAlignText = NULL;
    }
    if (self->m_fontFamily) {
        XClassDelete(self->m_fontFamily);
        self->m_fontFamily = NULL;
    }
    if (self->m_documentTitle) {
        XClassDelete(self->m_documentTitle);
        self->m_documentTitle = NULL;
    }
    if (self->m_markdown) {
        XClassDelete(self->m_markdown);
        self->m_markdown = NULL;
    }
    /* [SCROLLANCHOR] 不可见期挂起的锚点名（对象拥有；有消费即清，
       未消费的残留在此释放）。 */
    if (self->m_pendingAnchor) {
        XClassDelete((XClass*)self->m_pendingAnchor);
        self->m_pendingAnchor = NULL;
    }
    XClass_Deinit_Parent(XAbstractScrollArea, (XAbstractScrollArea*)self);
}

XVtable* XTextEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XTextEdit)
    XVTABLE_INHERIT_XCLASS(XAbstractScrollArea);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VX_textEdit_resizeEvent);
#if XTEXTDOCUMENT_ON
    /* [SCROLLANCHOR 2026-12-10] Show 事件槽：消费挂起锚点（对标
       QTextEdit::showEvent，qtextedit.cpp:1892-1903）。与定义/前置声明
       同挂 XTEXTDOCUMENT_ON（裁剪构建 scrollToAnchor 为无操作、挂起槽
       恒空，无消费可做）。基类链（经 XAbstractScrollArea 上溯到
       XWidget_noopEvent_default）为无操作，与 Qt QTextEdit::showEvent
       不调 QWidget 版（空实现）同口径。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VX_textEdit_showEvent);
#endif /* XTEXTDOCUMENT_ON */
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractScrollArea_ScrollContentsBy,
                             VX_textEdit_scrollContentsBy);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VX_textEdit_wheelEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VX_textEdit_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VX_textEdit_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent, VX_textEdit_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VX_textEdit_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXTextEdit_deinit);
    /* 〔2026-11-21 开放〕loadResource 由普通函数提为**虚槽**（Qt 侧即
     * virtual，qtextedit.h:145）⇒ 派生控件可提供自己的资源来源（图片/
     * 样式表等）。此前普通函数 ⇒ 派生类无法覆写 ⇒ 矩阵 §2 登记的
     * 「能力面缺口」。缺省行为逐条不变（恒 NULL，等价 Qt 的无效
     * QVariant，qtextedit.cpp:1481-1487）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXTextEdit_LoadResource, VXTextEdit_loadResource);
    /* [B3] 内嵌编辑器事件过滤器（Tab/Shift+Tab 表格单元格导航）**不受
     * 输入法开关门控**：XINPUTMETHOD_ON=0 时也必须注册（复习 ⑦：旧位置在
     * `#if XINPUTMETHOD_ON` 内 ⇒ 该档过滤器静默失效）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter, VX_textEdit_eventFilter);
#if XINPUTMETHOD_ON
    /* 输入法查询虚槽：转发内嵌编辑器（对标 QTextEdit::inputMethodQuery
       委托内建文档控制层；基类兜底只回居中假矩形）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery, VX_textEdit_inputMethodQuery);
#endif /* XINPUTMETHOD_ON */
    return XVTABLE_DEFAULT;
}

/* ==================== 内嵌编辑器信号桥（壳转接，真发射） ====================
 * 对标 Qt：QTextEdit 的 textChanged 等信号由内建设施发出。XTextEdit 以
 * 内嵌 XPlainTextEdit 承载编辑能力，此处把其信号转接为壳的同名信号。
 * 此前 8 个信号函数仅返回标识、无任何发射点（死信号）。 */

static void xte_fwdVoid(XObject* receiver, XVarList* args, size_t signal)
{
    XTextEdit* self = (XTextEdit*)receiver;
    if (!self) {
        if (args) XVarList_delete(args);
        return;
    }
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xte_fwdTextChanged(XObject* receiver, XVarList* args)
{
    /* 编辑器文本一变，富文本文档不再是 toHtml 的可信真源（setHtml 写入的
     * 格式与编辑器纯文本已不同步），清 m_docRichSource ⇒ toHtml 回落
     * 「以编辑器纯文本重建文档」口径（见 XTextEdit_toHtml）。
     * 同时格式撤销/重做记录失效：记录里的文档位置/片段边界对应旧文本
     * （B7，见「选区格式落地与格式撤销记录」节）。
     * [B21 自动项目符号] 自动项目符号模式下改为**增量镜像**：把本次
     * 文本变更按差量搬进文档（拆块继承列表标志 ⇒ 列表结构在键入/回车
     * 续行中不丢），文档继续作为富结构真源（m_docRichSource 保持 1）。 */
    XTextEdit* te = (XTextEdit*)receiver;
    if (te) {
        if (xte_autoBulletOn(te) && te->m_autoBulletDocSync) {
            xte_mirrorEditorToDoc(te);
            te->m_docRichSource = 1;
        } else {
            te->m_docRichSource = 0;
        }
        xte_fmtStacksClearAll(te);
        /* [text-align] 逐行对齐数组按行粒度调和：键入拆行继承原行对齐、
           删行移除对应项（Qt 块级对齐在编辑态的兑现数据源）。 */
        xte_lineAlignsReconcile(te);
    }
    xte_fwdVoid(receiver, args, (size_t)XTextEdit_textChanged_signal);
}

static void xte_fwdCursorPositionChanged(XObject* receiver, XVarList* args)
{
    XTextEdit* te = (XTextEdit*)receiver;
    /* 对标 QWidgetTextControl::moveCursor（qwidgettextcontrol.cpp:2599-2613）：
       先 _q_updateCurrentCharFormatAndSelection（格式变化先发
       currentCharFormatChanged），后发 cursorPositionChanged。
       光标移动是本壳派生「光标处字符格式」的主触发点（键盘/鼠标/API
       三条路径都经控制器 cursorPositionChanged 汇聚到此）。 */
    if (te) (void)xte_deriveCurrentCharFormat(te);
    xte_fwdVoid(receiver, args, (size_t)XTextEdit_cursorPositionChanged_signal);
}

static void xte_fwdSelectionChanged(XObject* receiver, XVarList* args)
{ xte_fwdVoid(receiver, args, (size_t)XTextEdit_selectionChanged_signal); }

static void xte_fwdCopyAvailable(XObject* receiver, XVarList* args)
{ xte_fwdVoid(receiver, args, (size_t)XTextEdit_copyAvailable_signal); }

static void xte_fwdModificationChanged(XObject* receiver, XVarList* args)
{ xte_fwdVoid(receiver, args, (size_t)XTextEdit_modificationChanged_signal); }

static void xte_fwdUndoAvailable(XObject* receiver, XVarList* args)
{ xte_fwdVoid(receiver, args, (size_t)XTextEdit_undoAvailable_signal); }

static void xte_fwdRedoAvailable(XObject* receiver, XVarList* args)
{ xte_fwdVoid(receiver, args, (size_t)XTextEdit_redoAvailable_signal); }

/** @brief 控制器当前字符格式位集变化的接点（对标 QTextEditPrivate 直连
 *         QWidgetTextControl::currentCharFormatChanged，qtextedit.cpp:144-145）。
 * @details 两条来源要区分：① 本壳 setter（xte_applyFontAttrs）把位集推给
 *          控制器 —— 此刻控制器位集与壳层状态相等，壳已在 setter 路径自行
 *          发射，**不得重复**；② 控制器按光标处文档派生出了新位集（moveCursor/
 *          键盘/鼠标路径）—— 与壳层状态不等，由壳按自身富文本文档派生完整
 *          XTextCharFormat（族名/字号/前景/背景）并转发壳信号。 */
static void xte_fwdCurrentCharFormatChanged(XObject* receiver, XVarList* args)
{
    XTextEdit* te = (XTextEdit*)receiver;
    (void)args;
    if (!te || !te->m_editor || !te->m_editor->m_control) return;
    if (XTextControl_currentCharFormat(te->m_editor->m_control) ==
        XTextEdit_currentCharFormat(te))
        return;
    (void)xte_deriveCurrentCharFormat(te);
}

/** @brief 内嵌编辑器文档尺寸变化：重铺编辑器=基类视口几何。
 *  对标 Qt：滚动条显隐收缩视口后内容视图必须跟随（折行宽=视口宽，
 *  qplaintextedit.cpp 折行宽取 viewport）。此前编辑器滞留旧几何
 *  （300 宽盖住竖条区），折行宽虚增 16px 假水平溢出，且其水平条
 *  显隐恒真不再翻转、几何永久滞留旧值挂在中部。 */
static void xte_editorDocSizeSlot(XObject* receiver, XVarList* args)
{
    XTextEdit* te = (XTextEdit*)receiver;
    XWidget* vp;
    (void)args;
    if (!te || !te->m_editor || te->m_richPreview) return;
    vp = XAbstractScrollArea_viewport((const XAbstractScrollArea*)te);
    if (vp && (XWidget_width((XWidget*)te->m_editor) != XWidget_width(vp) ||
               XWidget_height((XWidget*)te->m_editor) !=
                   XWidget_height(vp))) {
        XWidget_setGeometry((XWidget*)te->m_editor, 0, 0,
                            XWidget_width(vp), XWidget_height(vp));
    }
}

static void xte_connectEditorSignals(XTextEdit* self)
{
    XObject* ed;
    if (!self || !self->m_editor) return;
    ed = (XObject*)self->m_editor;
#define XTE_CONNECT(sig, slot) \
    XObject_connect(ed, (size_t)(sig), (XObject*)self, (slot), \
                      XConnectionType_Direct)
    XTE_CONNECT(XPlainTextEdit_textChanged_signal(self->m_editor),
                xte_fwdTextChanged);
    /* documentSize 由编辑器内部控制器发射：sender 必须是 m_control
     * （与 XPlainTextEdit_init 的 XPE_CONNECT 同一 sender/id 口径）。 */
    XObject_connect((XObject*)self->m_editor->m_control,
                      (size_t)XTextControl_documentSizeChanged_signal,
                      (XObject*)self, xte_editorDocSizeSlot,
                      XConnectionType_Direct);
    /* 控制器当前字符格式位集变化（对标 QTextEditPrivate 直连
     * QWidgetTextControl::currentCharFormatChanged，qtextedit.cpp:144-145）。
     * 控制器位集的两种来源与去重口径见 xte_fwdCurrentCharFormatChanged。 */
    XObject_connect((XObject*)self->m_editor->m_control,
                      XSignal(XTextControl_currentCharFormatChanged_signal),
                      (XObject*)self, xte_fwdCurrentCharFormatChanged,
                      XConnectionType_Direct);
    XTE_CONNECT(XPlainTextEdit_cursorPositionChanged_signal(self->m_editor),
                xte_fwdCursorPositionChanged);
    XTE_CONNECT(XPlainTextEdit_selectionChanged_signal(self->m_editor),
                xte_fwdSelectionChanged);
    XTE_CONNECT(XPlainTextEdit_copyAvailable_signal(self->m_editor, true),
                xte_fwdCopyAvailable);
    XTE_CONNECT(XPlainTextEdit_modificationChanged_signal(self->m_editor,
                                                          false),
                xte_fwdModificationChanged);
    XTE_CONNECT(XPlainTextEdit_undoAvailable_signal(self->m_editor, false),
                xte_fwdUndoAvailable);
    XTE_CONNECT(XPlainTextEdit_redoAvailable_signal(self->m_editor, false),
                xte_fwdRedoAvailable);
#undef XTE_CONNECT
}

void XTextEdit_init(XTextEdit* self, XWidget* parent,
                           XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XAbstractScrollArea_init(&self->m_base, parent, flags);
    self->m_editor = XPlainTextEdit_create_ex(
        XCLASS_DEFAULT_MEMORY_TYPE, (XWidget*)self, 0);
    XWidget_resize((XWidget*)self->m_editor, 200, 100);
    /* [B3] 以事件过滤器接管内嵌编辑器的 Tab/Shift+Tab：光标在表格单元格
     * 内 ⇒ 格间导航（Qt QTextCursor::NextCell 语义，编辑器自身对 Tab 是
     * 空消费）；无表格/不在格内 ⇒ 放行，行为与改前一致。 */
    XObject_installEventFilter((XObject*)self->m_editor, (XObject*)self);
    /* 输入法接入自标注（对标 QTextEditPrivate::init 的
       qtextedit.cpp:181-182）：壳置 WA_InputMethodEnabled + ImhMultiLine。
       运行期 IME 消费走内嵌 XPlainTextEdit（其 init 已同款自标注，
       ImHints/ImEnabled 查询经 VX_textEdit_inputMethodQuery 全枚举委托
       内嵌编辑器），壳位为属性面对等镜像——与 Qt 把两类旗标都落在
       QTextEdit 本体对齐；opt-out 需内外两处同置或经内嵌编辑器查询。 */
    XWidget_setAttribute((XWidget*)self, XWidgetAttribute_InputMethodEnabled,
                         true);
    XWidget_setInputMethodHints((XWidget*)self, XInputMethodHint_MultiLine);
    xte_connectEditorSignals(self);
#if XTEXTDOCUMENT_ON
    self->m_textDoc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    self->m_textDocOwned = true; /* 内部默认文档：拥有并负责释放。 */
    /* 〔2026-12-02 AC30〕装配层显式开启撤销栈字节预算（设计 budgetBytes
     * 建议缺省 64 MiB；文档层 API 缺省仍 0=不限=Qt 无界逐位等价——矩阵
     * appendUndoItem 行「栈深无界=Qt 一致」判定不受影响）。64MiB 远大于
     * 正常编辑会话（几十~几百步）永不触顶；只在块外逐键快照的病态驻留
     * （50KB 文档 × 万步 ≈ 500MB+，AC30 内存量化实测）逼近时丢最老步、
     * 至少保 1 步、Custom 条目析构恰一次。 */
    XTextDocument_setUndoBudgetBytes(self->m_textDoc, 67108864LL);
#endif
    XClassSetVtable(self, XTextEdit);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_textColor = 0xFF000000u;
    self->m_alignment = 1; /* AlignLeft */

    self->m_fontFamily = XString_create();
    self->m_documentTitle = XString_create();
    self->m_markdown = XString_create();
    /* [B7] 选区格式操作的撤销/重做记录栈（元素 XTeFmtOp*；载荷由实现
     * 自持，见「选区格式落地与格式撤销记录」节）。 */
    self->m_fmtUndo = XVector_create(sizeof(XTeFmtOp*));
    self->m_fmtRedo = XVector_create(sizeof(XTeFmtOp*));
    /* [text-align] 编辑态逐行对齐数组（元素 int；0=未设回落 m_alignment）
     * 与差量基线文本。 */
    self->m_lineAligns = XVector_create(sizeof(int));
    self->m_lineAlignText = XString_create();
    self->m_fontWeight = 400;
    self->m_fontPointSize = 10.0;
    self->m_tabStopDistance = 80.0;
    self->m_cursorWidth = 1;
    /* 对标 QTextEditPrivate 构造默认（qtextedit.cpp:87）：
       lineWrap = WidgetWidth(1)、wordWrap = WrapAtWordBoundaryOrAnywhere
       （XTextControlWrap_WordBoundaryOrAnywhere = 4，数值与
       QTextOption 一致）。 */
    self->m_lineWrapMode = (int)XPlainTextEditMode_WidgetWidth;
    self->m_lineWrapColumnOrWidth = 0; /* 对标 Qt 默认值 0。 */
    self->m_wordWrapMode = (int)XTextControlWrap_WordBoundaryOrAnywhere;
    self->m_acceptRichText = true;
    self->m_autoFormatting = 0;
    /* 【P2-24/25】原 m_centerOnScroll 位已删（X 独有死状态，见头文件）。 */
    self->m_textBackgroundColor = 0;
    self->m_richPreview = false;   /* 默认纯文本编辑态。 */
    self->m_docRichSource = 0;     /* 尚未 setHtml/setDocument：文档非真源。 */
    self->m_hoverAnchor = NULL;
    self->m_pressedAnchor = NULL;
    /* [SCROLLANCHOR 2026-12-10] 挂起锚点槽（可见性闸承载，见
       XTextEdit_scrollToAnchor / VX_textEdit_showEvent）；init 前面
       XMemset 已整块清零，此处显式置 NULL 仅为与相邻锚点槽同款式。 */
    self->m_pendingAnchor = NULL;
    /* 默认值下发内嵌编辑器（换行/断行/光标宽/制表位随壳状态渲染，
     * 对标 Qt 属性写入文档缺省选项）。 */
    if (self->m_editor) {
        XPlainTextEdit_setLineWrapMode(self->m_editor, self->m_lineWrapMode);
        XPlainTextEdit_setWordWrapMode(self->m_editor, self->m_wordWrapMode);
        XPlainTextEdit_setCursorWidth(self->m_editor, self->m_cursorWidth);
        XPlainTextEdit_setTabStopDistance(
            self->m_editor, self->m_tabStopDistance);
        /* [text-align] 注入逐行对齐 provider：控制器几何读点按
         * row->line 查询本控件数组（无显式值时回落 m_alignment=Left，
         * 与改前整篇缺省一致）。 */
        if (self->m_editor->m_control) {
            XTextControl_setLineAlignmentProvider(
                self->m_editor->m_control, xte_lineAlignProvider, self);
            /* [B2 2026-12-12] 编辑态块视觉 provider：富文本文档的列表项
               缩进/标记按文档块经本回调进入平铺编辑面的绘制几何（Qt
               QTextEdit 编辑态即按文档排版显示，qtextdocumentlayout.cpp:
               2059/:2098-2235/:3448-3450）。纯文本/无列表行回调返回全 0
               ⇒ 既有纯文本编辑像素零漂移。 */
            XTextControl_setBlockVisualProvider(
                self->m_editor->m_control, xte_editBlockVisual, self);
        }
    }
}

XTextEdit* XTextEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags)
{
    XTextEdit* self = (XTextEdit*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XTextEdit_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 字符格式存取 ==================== */

/**
 * @brief      把壳的字符格式属性（字重/斜体/下划线，可选族名）下发内嵌
 *             编辑器。
 * @details    P0-23/70/71：无选区的字重/斜体/下划线必须落编辑器字体
 *             （XWidget_setFont 同拍触发 updateGeometry/update，行高/光标
 *             度量随 XTextControl_setFont 刷新），否则「选了不兑现」。
 *             点大小不在此路径（由 xte_applyFontPointSize 按绝对磅值维护）。
 *             **族名默认不下发**（applyFamily=false）：Qt 空选区 setter 只
 *             改当前插入格式（qtextcursor.cpp:1917-1929），不动既有字符；
 *             本库单字体编辑器一旦整篇换族就把既有可见文本改了 ⇒ 只有
 *             setFontFamily 在**空文档**上才以 applyFamily=true 下发（没有
 *             既有文本可破坏，兑现后续键入的渲染）。
 *             [B7] 同时把当前格式同步到内嵌控制器的 currentCharFormat 位集
 *             （对标 QWidgetTextControlPrivate::updateCurrentCharFormat，
 *             qwidgettextcontrol.cpp:290-302：光标格式变化即发
 *             currentCharFormatChanged 并 microFocusChanged）。
 * @param self 目标控件；可为 NULL。
 * @param applyFamily true=族名也落编辑器字体（仅空文档路径）；false=只落
 *        字重/斜体/下划线。
 */
static void xte_applyFontAttrsEx(XTextEdit* self, bool applyFamily)
{
    XFont font;
    const char* family;
    bool changed = false;
    if (!self || !self->m_editor) return;
    font = XWidget_font((XWidget*)self->m_editor);
    family = self->m_fontFamily ? XString_toUtf8(self->m_fontFamily) : NULL;
    if (applyFamily && family && family[0]) {
        const char* cur = XFont_family(&font);
        if (!cur || XStrcmp(cur, family) != 0) {
            XFont_setFamily(&font, family);
            changed = true;
        }
    }
    if (XFont_weight(&font) != (int)self->m_fontWeight) {
        XFont_setWeight(&font, (int)self->m_fontWeight);
        changed = true;
    }
    if (XFont_italic(&font) != (self->m_italic != 0u)) {
        XFont_setItalic(&font, self->m_italic != 0u);
        changed = true;
    }
    if (XFont_underline(&font) != (self->m_underline != 0u)) {
        XFont_setUnderline(&font, self->m_underline != 0u);
        changed = true;
    }
    if (changed) {
        XWidget_setFont((XWidget*)self->m_editor, &font);
        XWidget_update((XWidget*)self);
    }
    XClassDeinit((XClass*)&font);
    /* [B7] 当前格式位集 → 内嵌控制器（其内部同值去重，不会重复发射）。
       [SP-02] 改为**只并三位、保留族/号**：无选区 setFontFamily/
       setFontPointSize 已把族/号写进控制器插入格式（xte_mergeInsertCharFormat），
       此后 setBold/setItalic/setUnderline（本函数）不得把它们整体覆盖掉
       （Qt mergeCharFormat 只并 modifier 里出现过的键，
       qtextformat.cpp:942-965）。 */
    if (self->m_editor->m_control) {
#if XTEXTDOCUMENT_ON
        XTextCharFormat mod;
        XMemset(&mod, 0, sizeof(mod));
        XTextFormat_init(&mod, XTextFormatType_CharFormat);
        XTextCharFormat_setFontWeight(&mod, (int)self->m_fontWeight);
        XTextCharFormat_setFontItalic(&mod, self->m_italic != 0u);
        XTextCharFormat_setFontUnderline(&mod, self->m_underline != 0u);
        XTextControl_mergeInsertCharFormatEx(self->m_editor->m_control, &mod);
        XTextFormat_deinit(&mod);
#else
        {
            int bits = (int)XTextEditCharFormat_None;
            if (self->m_fontWeight > (uint16_t)XFont_Medium)
                bits |= (int)XTextEditCharFormat_Bold;
            if (self->m_italic) bits |= (int)XTextEditCharFormat_Italic;
            if (self->m_underline) bits |= (int)XTextEditCharFormat_Underline;
            XTextControl_setCurrentCharFormat(self->m_editor->m_control, bits);
        }
#endif
    }
}

/** @brief 只下发字重/斜体/下划线（族名/字号不得动既有可见文本）。 */
static void xte_applyFontAttrs(XTextEdit* self)
{
    xte_applyFontAttrsEx(self, false);
}

/**
 * @brief      内嵌编辑器是否为空文档（无既有可见文本）。
 * @details    无选区字体属性（族名/字号）在 Qt 只改**后续输入格式**：
 *             QTextEdit::setFontFamily/setFontPointSize（qtextedit.cpp:
 *             860-881）→ QWidgetTextControl::mergeCurrentCharFormat
 *             （qwidgettextcontrol.cpp:3082-3087）→ QTextCursor::
 *             mergeCharFormat 的空选区分支只写 currentCharFormat
 *             （qtextcursor.cpp:1917-1929），既有字符一字不动。
 *             本库编辑态可见文本由内嵌**单字体**编辑器整篇渲染 ⇒ 已有
 *             文本时下发编辑器字体会把整篇既有文本改字号/字族（Qt 不
 *             做）⇒ 只在空文档上下发（没有既有可见文本可破坏，下发仅
 *             兑现「后续键入按新格式渲染」）。富文本文档裁剪档
 *             （XTEXTDOCUMENT_ON=0）无判据，沿用旧口径（恒下发）。
 * @param self 目标控件；可为 NULL。
 * @return true=编辑器无文本（可安全下发字体）；false=已有文本。
 */
static bool xte_editorEmpty(const XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    if (!self || !self->m_editor) return true;
    doc = XPlainTextEdit_document(self->m_editor);
    return doc != NULL ? XTextDocument_isEmpty(doc) : true;
#else
    (void)self;
    return true;
#endif
}

#if XTEXTDOCUMENT_ON
/**
 * @brief      富文本文档与内嵌编辑缓冲是否同文（光标位置可直接当文档位置）。
 * @details    HTML 导入会展开实体（`&amp;` → `&`）而编辑缓冲按原样保留
 *             （xte_htmlStripToPlain「实体不展开」），两者字节位置可能错位；
 *             位置不可信时派生必须 fail-closed——宁可不发信号，也不能按
 *             错位位置读到另一段文字的格式。
 * @param self 目标控件；可为 NULL。
 * @return true=同文（位置口径一致）；false=不可用/不同文。
 */
static bool xte_docEditorAligned(const XTextEdit* self)
{
    XTextDocument* edDoc;
    char* ed;
    char* dc;
    bool same;
    if (!self || !self->m_textDoc || !self->m_editor) return false;
    edDoc = XPlainTextEdit_document(self->m_editor);
    /* 先比长度（亚毫秒）：不同长直接判错位，免去两次整篇分配。 */
    if (edDoc && XTextDocument_characterCountBytes(self->m_textDoc) !=
                    XTextDocument_characterCountBytes(edDoc))
        return false;
    ed = XPlainTextEdit_toPlainText(self->m_editor);
    dc = XTextDocument_toPlainText(self->m_textDoc);
    same = (ed != NULL && dc != NULL && XStrcmp(ed, dc) == 0);
    if (ed) XFree_System(ed);
    if (dc) XFree_System(dc);
    return same;
}

/**
 * @brief      由文档光标位派生壳层当前字符格式（对标
 *             QWidgetTextControlPrivate::updateCurrentCharFormat，
 *             qwidgettextcontrol.cpp:289-298 / 617-621 / 2603：光标移动后取
 *             `cursor.charFormat()`，与旧值不同才发 currentCharFormatChanged）。
 * @details    派生属性（对标 QTextCharFormat 的可承载子集）：字重（粗体
 *             ⇒700/否则 400）、斜体、下划线、字号、字体族、前景、背景。
 *             取值规则同 QTextCursor::charFormat 的继承链：光标处片段格式
 *             的显式属性优先，缺省回落**文档缺省字符格式**，再回落壳构造
 *             缺省（10 磅 / 空族名 / 不透明黑前景 / 无背景）。
 *             位置不可信（文档不是格式真源 / 文档与编辑缓冲不同文）时
 *             不派生（返回 false，不发信号）。
 *             **只更新壳层当前格式字段，不改编辑器字体/控制器绘制色**——
 *             编辑态可见文本是纯文本子控件的单字体近似，逐片段着色/字形
 *             仍由富文本预览渲染链承担。
 * @param self 目标控件；可为 NULL。
 * @return true=文档可作格式真源（无论是否发生变化）；false=不派生。
 */
static bool xte_deriveCurrentCharFormat(XTextEdit* self)
{
    XTDCharFormat f;
    const XTDCharFormat* def;
    const char* fam;
    const char* defFam;
    double ps;
    uint16_t weight;
    bool italic;
    bool underline;
    uint32_t fg;
    uint32_t bg;
    bool changed;
    int pos = 0;
    int anchor = 0;
    if (!self || !self->m_textDoc || !self->m_editor ||
        !self->m_editor->m_control)
        return false;
    /* 文档不是格式真源（编辑缓冲改过 / 未导入）⇒ 光标位与文档位不再一一
       对应，不派生（Qt 是单文档，无此错位面）。 */
    if (!self->m_docRichSource) return false;
    if (!xte_docEditorAligned(self)) return false;
    XTextControl_textCursor(self->m_editor->m_control, &pos, &anchor);
    XMemset(&f, 0, sizeof(f)); /* 栈上格式先清零（MSVC /RTC1）。 */
    XTextDocument_charFormatAt(self->m_textDoc, pos, &f);
    def = XTextDocument_defaultFormat(self->m_textDoc);
    weight = f.bold ? (uint16_t)XFont_Bold : (uint16_t)XFont_Normal;
    italic = f.italic != 0;
    underline = f.underline != 0;
    if (f.fontPointSize > 0)
        ps = (double)f.fontPointSize;
    else if (def && def->fontPointSize > 0)
        ps = (double)def->fontPointSize;
    else
        ps = 10.0;
    fam = f.fontFamily ? XString_toUtf8(f.fontFamily) : NULL;
    defFam = (def && def->fontFamily) ? XString_toUtf8(def->fontFamily) : NULL;
    if (!fam || !fam[0]) fam = (defFam && defFam[0]) ? defFam : "";
    fg = f.fgColor ? f.fgColor
                   : ((def && def->fgColor) ? def->fgColor : 0xFF000000u);
    bg = f.bgColor ? f.bgColor : (def ? def->bgColor : 0u);
    changed = (weight != self->m_fontWeight) ||
              (italic != (self->m_italic != 0u)) ||
              (underline != (self->m_underline != 0u)) ||
              (ps != self->m_fontPointSize) ||
              (fg != self->m_textColor) ||
              (bg != self->m_textBackgroundColor) ||
              (XStrcmp(XTextEdit_fontFamily(self), fam) != 0);
    if (changed) {
        self->m_fontWeight = weight;
        self->m_italic = italic ? 1u : 0u;
        self->m_underline = underline ? 1u : 0u;
        self->m_fontPointSize = ps;
        self->m_textColor = fg;
        self->m_textBackgroundColor = bg;
        if (!self->m_fontFamily) self->m_fontFamily = XString_create();
        if (self->m_fontFamily) XString_assign_utf8(self->m_fontFamily, fam);
    }
    if (f.fontFamily) XClassDelete((XClass*)f.fontFamily);
    if (f.anchorHref) XClassDelete((XClass*)f.anchorHref);
    if (!changed) return true;
    /* 控制器位集同步到派生结果（XPlainTextEdit_currentCharFormat 与壳同源；
       其内部同值去重 ⇒ setter 接点判定为「壳推送」不会回环发射）。 */
    XTextControl_setCurrentCharFormat(self->m_editor->m_control,
                                      XTextEdit_currentCharFormat(self));
    /* 对标 updateCurrentCharFormat：格式变化发 currentCharFormatChanged
       （Qt 同时发 microFocusChanged；壳层无该信号，省略）。 */
    XTextEdit_currentCharFormatChanged_signal(self);
    return true;
}
#else
static bool xte_deriveCurrentCharFormat(XTextEdit* self)
{
    (void)self;
    return false;
}
#endif /* XTEXTDOCUMENT_ON */

/** @brief 字体度量失败时的回退行高（与 XTE_LINE_HEIGHT 同口径）。 */
#define XTE_FALLBACK_LINE_HEIGHT 16

/** @brief 以**绝对磅值**同步内嵌编辑器字体（空文档 setFontPointSize /
 *         zoomIn/zoomOut 路径：后续输入用新字号或整篇基础字号缩放）。
 * @details 与旧 xte_applyFontDelta 的增量口径差异：选区路径只改文档、不动
 *          编辑器字体 ⇒ 当前格式状态与编辑器字体可能不相等，增量口径会把
 *          差值算错（如选区设 24 后无选区再设 24 应为「不变」）。此处按
 *          m_fontPointSize 的绝对值下发，点/像素字号同步平移原差值。
 *          **已有文本时不得调用**（整篇既有文本会跟着变字号，见
 *          xte_editorEmpty）；zoomIn/zoomOut 是 Qt zoomInF 的整篇基础字号
 *          缩放，照旧调用。
 */
static void xte_applyFontPointSize(XTextEdit* self)
{
    XFont font;
    int oldPs;
    int oldPx;
    int ps;
    int px;
    if (!self || !self->m_editor) return;
    font = XWidget_font((XWidget*)self->m_editor);
    oldPs = XFont_pointSize(&font);
    if (oldPs <= 0) oldPs = (int)XFONT_DEFAULT_POINT_SIZE;
    ps = (int)(self->m_fontPointSize + 0.5);
    if (ps < 1) ps = 1;
    if (ps == oldPs) {
        XClassDeinit((XClass*)&font);
        return;
    }
    oldPx = XFont_bitmapPixelSize(&font, XTE_FALLBACK_LINE_HEIGHT);
    px = oldPx + (ps - oldPs);
    if (px < 1) px = 1;
    XFont_setPointSize(&font, ps);
    XFont_setPixelSize(&font, px);
    XWidget_setFont((XWidget*)self->m_editor, &font);
    XClassDeinit((XClass*)&font);
    XWidget_update((XWidget*)self->m_editor);
}

void XTextEdit_setBold(XTextEdit* self, bool bold)
{
    if (!self) return;
    /* P0-E2：粗体即字重——setBold 降为 setFontWeight 便捷入口
       （XFont_bold 的判定权重 > Medium），m_bold 位字段已删除，
       currentFont()/currentCharFormat() 与本接口同源。 */
    XTextEdit_setFontWeight(self, bold ? (int)XFont_Bold : (int)XFont_Normal);
}

bool XTextEdit_isBold(const XTextEdit* self)
{
    return self ? self->m_fontWeight > (uint16_t)XFont_Medium : false;
}

void XTextEdit_setItalic(XTextEdit* self, bool italic)
{
    bool changed;
    bool merged = false;
    if (!self) return;
    changed = ((self->m_italic != 0u) != italic);
    self->m_italic = italic ? 1u : 0u;
    /* Qt QTextEdit::setFontItalic（qtextedit.cpp:917-926）→
       mergeCurrentCharFormat：有选区只落选区字符（状态同值也必须落）；
       无选区才走「当前格式 + 编辑器字体」路径。 */
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier)); /* 栈值先清零（属性入口防呆）。 */
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setFontItalic(&modifier, italic);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* 无选区：只改当前格式（后续输入用斜体）；编辑器字体同拍下发。
           不按状态早退——选区路径只改文档时状态会先于编辑器字体变化，
           这里必须让两者收敛。 */
        xte_applyFontAttrs(self);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}

bool XTextEdit_isItalic(const XTextEdit* self) { return self ? self->m_italic != 0u : false; }

void XTextEdit_setUnderline(XTextEdit* self, bool underline)
{
    bool changed;
    bool merged = false;
    if (!self) return;
    changed = ((self->m_underline != 0u) != underline);
    self->m_underline = underline ? 1u : 0u;
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setFontUnderline(&modifier, underline);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        xte_applyFontAttrs(self);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}

bool XTextEdit_isUnderline(const XTextEdit* self) { return self ? self->m_underline != 0u : false; }

void XTextEdit_setTextColor(XTextEdit* self, uint32_t color)
{
    bool changed;
    bool merged = false;
    if (!self) return;
    changed = (self->m_textColor != color);
    self->m_textColor = color;
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setForeground(&modifier, color);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* 无选区：正文色下发控制器覆盖（draw 的正文/组合下划线/光标取该
           色；0 = 清除覆盖回落调色板 Text）。选区前景/链接色是语义色不受
           影响；富文本预览字色来自 XTDFragment.fgColor，两者互不混。 */
        if (self->m_editor && self->m_editor->m_control)
            XTextControl_setTextColor(self->m_editor->m_control, color);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}

uint32_t XTextEdit_textColor(const XTextEdit* self) { return self ? self->m_textColor : 0; }

void XTextEdit_setAlignment(XTextEdit* self, int alignment)
{
    XTextControl* ctl;
    int start = 0;
    int end = 0;
    bool hasSel;
    if (!self) return;
    ctl = self->m_editor ? self->m_editor->m_control : NULL;
    /* B7：Qt QTextEdit::setAlignment（qtextedit.cpp:750-760）是**块级
       属性**——有选区作用于选区覆盖的全部块、无选区只作用于光标所在块
       （旧实现写整篇全部块，按 Qt 收窄）。先取目标区间：文档块口径与
       编辑行口径共用同一区间（编辑器位置空间）。 */
    hasSel = xte_editorSelection(self, &start, &end);
    if (!hasSel) {
        int pos = 0;
        int anchor = 0;
        if (ctl) XTextControl_textCursor(ctl, &pos, &anchor);
        start = pos;
        end = pos;
    }
#if XTEXTDOCUMENT_ON
    /* 文档块对齐（预览/导出真值）：只并对齐、保留缩进/标题级；落定经本层
       格式记录撤销（一步一撤）；同值也入一步（Qt 同值仍入一步撤销——
       qtextedit.cpp:749-757 无条件 mergeBlockFormat→setTextCursor→
       relayout、qtextdocument_p.cpp:778-786 无条件 BlockFormatChanged
       appendUndoItem ⇒ 壳层压一步「同态空步」）。 */
    if (self->m_textDoc) {
        XTeDocFmtSnap before;
        bool captured;
        if (!self->m_richPreview) xte_ensureDocText(self);
        captured = xte_docFmtSnapCapture(&before, self->m_textDoc);
        if (xte_applyBlockAlignment(self, start, end, alignment) > 0) {
            if (captured) xte_fmtOpPush(self, &before, 1);
            xte_docFormatCommitted(self);
        } else if (captured) {
            /* Qt 同值仍入一步撤销：qtextedit.cpp:749-757 setAlignment
               无条件 mergeBlockFormat→setTextCursor→relayout；
               qtextdocument_p.cpp:751-797 setBlockFormat 逐块循环无
               changed 比较、:778-786 无条件 BlockFormatChanged
               appendUndoItem；endEditBlock :1157-1171 undoState>0 ⇒
               命令留栈 ⇒ 同值压一步「同态空步」（undo 一步后文本/对齐/
               选区不变，再一步才回到上一操作）。快照载荷由 push 转移。 */
            xte_fmtOpPush(self, &before, 1);
        }
    }
#endif
    /* [text-align] 编辑态逐行兑现：写壳侧逐行对齐数组（下标=逻辑行号），
       控制器四个几何读点经 provider 按 row->line 消费。**不再整篇下发**
       XTextControl_setAlignment（整篇近似已删除）⇒ 块外行保持原对齐
       （Qt 块级语义；旧实现在此把整篇控制器对齐改掉）。数组更新放在
       文档路径之后：xte_ensureDocText 的平铺重建会先按旧数组回灌文档块，
       若先改数组会把本次变更提前写进文档 ⇒ captured 快照把新对齐误记为
       旧态（同值也会被判成「无变化」、undo 变成真空步）。 */
    if (ctl && ctl->m_lineCount > 0) {
        int l1 = xte_ctlLineOfPos(ctl, start);
        int l2 = xte_ctlLineOfPos(ctl, end);
        int i;
        if (l2 < l1) l2 = l1;
        xte_lineAlignsResize(self, ctl->m_lineCount, 0);
        for (i = l1; i <= l2; ++i)
            xte_lineAlignSet(self, i, alignment);
    }
    /* 失效重绘：对齐只改行起笔 x（折行宽/行高不变，布局缓存无需失效）；
       编辑面在内嵌编辑器、预览面在壳自身，两处都标脏。 */
    if (self->m_editor) XWidget_update((XWidget*)self->m_editor);
    XWidget_update((XWidget*)self);
}

int XTextEdit_alignment(const XTextEdit* self)
{
    XTextControl* ctl;
    int pos = 0;
    int anchor = 0;
    int line = 0;
    int v;
    if (!self) return 0;
    ctl = self->m_editor ? self->m_editor->m_control : NULL;
    if (!ctl) return self->m_alignment;
    /* Qt 语义（qtextedit.cpp:766-770）：textCursor().blockFormat().alignment()
       —— 光标所在块（行）口径。 */
    XTextControl_textCursor(ctl, &pos, &anchor);
    line = xte_ctlLineOfPos(ctl, pos);
#if XTEXTDOCUMENT_ON
    /* 预览态：文档即可见真源（QTextEdit 预览同样读文档块格式）⇒ 直接按
       文档块返回（块 0=未设 ⇒ 回落缺省 Left）。 */
    if (self->m_richPreview && self->m_textDoc &&
        line < XTextDocument_blockCount(self->m_textDoc)) {
        v = XTextDocument_blockAlignment(self->m_textDoc, line);
        return v != 0 ? v
                      : (self->m_alignment != 0
                             ? self->m_alignment
                             : (int)XTextControlAlign_Left);
    }
#endif
    v = xte_lineAlignRaw(self, line);
    if (v != 0) return v;
    /* 文档真源档：文档块对齐是同源真值（平铺重建/快照恢复后与数组同步；
       文档未同步的编辑态不回读，避免读到过期块号）。 */
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc && self->m_docRichSource &&
        line < XTextDocument_blockCount(self->m_textDoc)) {
        v = XTextDocument_blockAlignment(self->m_textDoc, line);
        if (v != 0) return v;
    }
#endif
    /* 空文档/该行未设：回落 m_alignment（缺省 1 = AlignLeft，Qt 缺省块
       格式同值）。 */
    return self->m_alignment != 0 ? self->m_alignment : (int)XTextControlAlign_Left;
}

/* ==================== HTML 解析（基础子集） ==================== */

static void xte_skipTag(const char** p) { while (**p && **p != '>') ++(*p); if (**p) ++(*p); }

/** @brief 清除 setMarkdown 承载的原文（内容被替换类接口重置后调用）。
 * @param self 目标控件指针；可为 NULL。
 * @return 无返回值。
 */
static void xte_resetMarkdown(XTextEdit* self)
{
    if (!self || !self->m_markdown) return;
    XString_assign_utf8(self->m_markdown, "");
}

/** @brief 以内嵌编辑器当前文本刷新富文本文档（纯文本口径同步）。
 * @details 与 toHtml 导出前的刷新同源：编辑器是文本写入源，文档按
 *          纯文本口径重建，保证文档渲染/导出反映显示内容。
 * @param self 目标控件指针；NULL、文档或内嵌编辑器缺失时无操作。
 * @return 无返回值。
 */
#if XTEXTDOCUMENT_ON
/** @brief 文档按编辑缓冲纯文本平铺重建，并回灌逐行对齐 + 清文档撤销历史。
 * @details 内容真源口径与 toHtml/print 的"以编辑器纯文本重建文档"同源
 *          （xte_syncDocFromEditor / XTextEdit_toHtml 共用）：
 *          ① setPlainText 会重置全部块格式（QTextDocument 的 clear+装入
 *             语义）⇒ [text-align] 随后把壳侧逐行对齐数组回灌块对齐，
 *             保证预览/导出保留逐行对齐；
 *          ② 回灌经 XTextDocument_setBlockAlignment 会压文档撤销命令
 *             ⇒ 重建语义要求"重建后无撤销历史"，统一清掉（setPlainText
 *             本身已清过一次）。
 * @param self 目标控件；NULL/文档缺失/编辑器缺失返回 false。
 * @return true=已重建；false=条件不满足（调用方不继续后续收尾）。
 */
static bool xte_docFlattenFromEditor(XTextEdit* self)
{
    char* plain;
    if (!self || !self->m_textDoc || !self->m_editor) return false;
    plain = XPlainTextEdit_toPlainText(self->m_editor);
    if (!plain) return false;
    XTextDocument_setPlainText(self->m_textDoc, plain);
    XFree_System(plain);
    xte_lineAlignsToDoc(self);
    XTextDocument_clearUndoRedoStacks(self->m_textDoc,
                                      (int)XTDStacks_UndoAndRedoStacks);
    return true;
}
#endif /* XTEXTDOCUMENT_ON */

static void xte_syncDocFromEditor(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    if (!self) return;
    if (!xte_docFlattenFromEditor(self)) return;
    /* [B21] 文档按编辑缓冲重建 ⇒ 两者同文 ⇒ 增量镜像可安全搬运后续变更
     * （对齐位随重建复位为真）。 */
    self->m_autoBulletDocSync = true;
    /* [B7] 文档按编辑器重建 ⇒ 格式撤销/重做记录里的片段边界/格式全部
       失效（文档位置空间可能变），整体清空。 */
    xte_fmtStacksClearAll(self);
#else
    (void)self;
#endif
}

/** @brief 剥离 HTML 标签得到纯文本（b/i/u/br/p 子集；[B17] 消费点 =
 *         setHtml/append 的编辑缓冲降级与 insertHtml 的
 *         XTEXTDOCUMENT_ON=0 平铺降级分支（#else，4282-4292）——
 *         XTEXTDOCUMENT_ON=1 的富文本主路径 insertHtml 已改走片段解析
 *         插入（XTextEdit_insertHtml，临时片段文档 + xtd_parseHtml 同源
 *         解析），不再经本函数）。
 * @details 识别 b/i/u 开闭标签跟踪行内格式终态；br/p 视为换行；其余
 *          标签整体丢弃；实体（&amp; 等）不展开原样拷贝；输出截断到
 *          cap-1 字节。
 * @param html 输入 HTML；不为 NULL。
 * @param plain 输出缓冲；不为 NULL。
 * @param cap 输出缓冲容量（含 NUL）。
 * @param bold 粗体终态输出；可为 NULL 忽略。
 * @param italic 斜体终态输出；可为 NULL 忽略。
 * @param underline 下划线终态输出；可为 NULL 忽略。
 * @return 无返回值。
 */
static void xte_htmlStripToPlain(const char* html, char* plain, size_t cap,
                                 bool* bold, bool* italic, bool* underline)
{
    const char* p = html;
    size_t o = 0;
    bool b = false, i = false, u = false;
    /* 「行内格式终态」= **最后一个已输出字符**的格式（对标 Qt setHtml
     * 后光标 currentCharFormat 取末段文本格式），不是闭标签后的标签态
     * ——"<b>ab</b>" 的 </b> 会把标签态复位为 false，按旧口径整段粗体
     * 文档被判成非粗体（setHtmlLongInputNotTruncated 实测）。 */
    bool lb = false, li = false, lu = false;
    if (!html || !plain || cap == 0) return;
    while (*p && o < cap - 1) {
        if (*p == '<') {
            ++p;
            if (XStrncmp(p, "b>", 2) == 0) { b = true; xte_skipTag(&p); }
            else if (XStrncmp(p, "/b>", 3) == 0) { b = false; xte_skipTag(&p); }
            else if (XStrncmp(p, "i>", 2) == 0) { i = true; xte_skipTag(&p); }
            else if (XStrncmp(p, "/i>", 3) == 0) { i = false; xte_skipTag(&p); }
            else if (XStrncmp(p, "u>", 2) == 0) { u = true; xte_skipTag(&p); }
            else if (XStrncmp(p, "/u>", 3) == 0) { u = false; xte_skipTag(&p); }
            else if (XStrncmp(p, "br", 2) == 0 || XStrncmp(p, "p", 1) == 0) { plain[o++] = '\n'; xte_skipTag(&p); }
            else xte_skipTag(&p);
        } else {
            plain[o++] = *p++;
            lb = b; li = i; lu = u;
        }
    }
    plain[o] = '\0';
    if (bold) *bold = lb;
    if (italic) *italic = li;
    if (underline) *underline = lu;
}

/** @brief HTML → 纯文本堆分配版（P0-E1：禁静默截断）。
 * @details 容量按输入串长取足（剥离只会缩短，cap = len + 1 必够），超长
 *          HTML 不再被 4096 栈缓冲截断；分配失败显式记日志返回 NULL，
 *          调用方不静默吞掉。
 * @param html 输入 HTML；NULL 返回 NULL。
 * @param bold 粗体终态输出；可为 NULL。
 * @param italic 斜体终态输出；可为 NULL。
 * @param underline 下划线终态输出；可为 NULL。
 * @return 堆上 NUL 结尾纯文本（调用方 XFree_System 释放）；失败 NULL。
 */
static char* xte_htmlToPlainAlloc(const char* html, bool* bold, bool* italic,
                                  bool* underline)
{
    size_t len;
    char* plain;
    if (!html) return NULL;
    len = XStrlen(html);
    plain = (char*)XMalloc_System(len + 1);
    if (!plain) {
        /* 显式记日志：分配失败不得退化成"看起来内容变短了"。 */
        XPrintf("[XTextEdit] HTML 降级纯文本缓冲分配失败（%d 字节），"
                "本次调用不更新编辑缓冲\n", (int)len);
        return NULL;
    }
    xte_htmlStripToPlain(html, plain, len + 1, bold, italic, underline);
    return plain;
}

void XTextEdit_setHtml(XTextEdit* self, const char* html)
{
    char* plain;
#if XTEXTDOCUMENT_ON
    XTextCharFormat savedSpec;
#endif
    if (!self || !html) return;
    xte_resetMarkdown(self);
#if XTEXTDOCUMENT_ON
    /* 富文本真源：渲染子集解析写入富文本文档（供 toHtml/预览/锚点）。 */
    if (self->m_textDoc) XTextDocument_setHtml(self->m_textDoc, html);
#endif
    /* 编辑缓冲降级：剥离标签的纯文本（标签不展开进缓冲——所见即所
     * 存，对标 QPlainTextEdit 无 setHtml 的纯文本语义）。不自动进入
     * 预览：富文本呈现经 setRichPreview(true) 显式进入。
     * P0-E1：缓冲按 strlen(html) 动态分配，超长 HTML 不再静默截断。
     * [B2C/FIX-SETHTML 2026-12-08] 不再把 HTML「行内格式终态」（最后一个
     * 已输出字符的 <b>/<i>/<u> 状态）写进壳层当前格式——Qt 的 setHtml
     * 根本不触碰 cursor.charFormat()（见下方快照/恢复段的 Qt 取证）。 */
    plain = xte_htmlToPlainAlloc(html, NULL, NULL, NULL);
    if (!plain) return; /* 已记日志；不动编辑缓冲与格式态。 */
#if XTEXTDOCUMENT_ON
    /* [B2C/FIX-SETHTML 2026-12-08] 快照调用方的**当前插入格式**
     * （控制器 m_charFormatSpec，Qt cursor.charFormat() 的显式承载）。
     * Qt 依据：QWidgetTextControlPrivate::setContent
     * （qwidgettextcontrol.cpp:404-500）在替换文档**之前**抓
     * `const QTextCharFormat charFormatForInsertion = cursor.charFormat()`
     * （:410），装载完 `cursor.setCharFormat(charFormatForInsertion)`
     * （:488）；QTextCursor::setCharFormat 空选区分支直写 cursor 的
     * currentCharFormat（qtextcursor.cpp:1898-1907）⇒ 末尾
     * updateCurrentCharFormat（qwidgettextcontrol.cpp:289-298）读回的就是
     * **调用前格式**，不按新文档位置派生 ⇒ setHtml 只换内容。
     * 旧实现两处覆盖（B2C 登记的 product-bug）：① 行内格式终态写壳字段
     * 并经 xte_applyFontAttrs 下发（本函数旧 :3637-3649）；② 末尾
     * xte_deriveCurrentCharFormat 按文档光标位（setPlainText 归 0）派生，
     * 且 changed 时经 XTextControl_setCurrentCharFormat（int 版，替换语义）
     * 把 m_charFormatSpec 整体重建成三位 ⇒ 斜体/前景色等富属性跨 setHtml
     * 丢失。壳层格式字段（m_fontWeight/m_italic/m_underline/m_textColor/
     * m_textBackgroundColor/m_fontPointSize/m_fontFamily）在本函数内除上述
     * 两处外无写入点，两处移除后自然保持调用前值，无需额外快照。 */
    XTextCharFormat_init(&savedSpec);
    if (self->m_editor && self->m_editor->m_control)
        XTextControl_currentCharFormatEx(self->m_editor->m_control,
                                         &savedSpec);
#endif
    /* [B21] 写编辑缓冲期间关掉增量镜像：setHtml 的缓冲是「剥标签降级」
     * 文本，与文档正文未必同文 ⇒ 镜像不得在此时搬运变更。 */
    self->m_autoBulletDocSync = false;
    if (self->m_editor) XPlainTextEdit_setPlainText(self->m_editor, plain);
    XFree_System(plain);
    /* [B21] 写后按「是否同文」复位对齐位（HTML 剥标签后与文档同文时
     * 才允许镜像；否则回落按编辑缓冲重建口径）。 */
    self->m_autoBulletDocSync = xte_autoBulletAligned(self);
#if XTEXTDOCUMENT_ON
    /* [B2C/FIX-SETHTML] 把调用前的插入格式原样还回控制器（Qt :488 的
     * cursor.setCharFormat(charFormatForInsertion) 等价动作）。此刻
     * m_docRichSource 仍为 0（编辑器写入的 textChanged 转发已清位）⇒
     * 恢复触发的控制器 currentCharFormatChanged 转发即使与壳层位集不一致
     * 也不会走文档派生（xte_deriveCurrentCharFormat 对 !m_docRichSource
     * 早退）——即任务书要求的「setHtml 期间抑制派生」由既有单一写入口
     * 闸承担，无需新增抑制位；恢复完成后才置回文档真源位。 */
    if (self->m_editor && self->m_editor->m_control)
        XTextControl_setCurrentCharFormatEx(self->m_editor->m_control,
                                            &savedSpec);
    XTextFormat_deinit(&savedSpec);
#endif
    /* 编辑器字体按**保留后的**当前格式同拍下发（与 setBold/setItalic 的
       无选区路径同口径；族/号仍不走本路径——单字体镜像不得整篇改）。 */
    xte_applyFontAttrs(self);
    /* 文档真源位：setHtml 后未发生编辑器改动 ⇒ toHtml 直接导出文档，
     * setHtml→toHtml 保留格式（Qt：文档即真源，qtextedit.cpp
     * QTextEdit::toHtml 取 document()->toHtml()）。写在编辑器写入之后：
     * setPlainText 的 textChanged 转发会清此位。 */
    self->m_docRichSource = 1;
    /* [text-align] 内容整体替换 ⇒ 逐行对齐按新文档块刷新（HTML 的
       <p align>/<hN> 块对齐是 Qt 真值；数组归零则编辑面回落左对齐，
       与 Blank Qt 缺省一致）。 */
#if XTEXTDOCUMENT_ON
    xte_lineAlignsFromDoc(self);
#else
    xte_lineAlignsReset(self);
#endif
    /* [B2C/FIX-SETHTML] 旧实现在此按文档光标位派生当前格式并发射
     * currentCharFormatChanged——该口径已被 Qt 原文证伪（setContent 恢复
     * charFormatForInsertion，格式未变 ⇒ updateCurrentCharFormat 的
     * `fmt == lastCharFormat` 早退，qwidgettextcontrol.cpp:289-298，
     * 不发射）。故删除：setHtml 结束时当前格式 == 调用前格式，无变化
     * 可发；随后的光标移动仍会经 xte_fwdCursorPositionChanged 正常按
     * 文档派生（Qt moveCursor 路径，qwidgettextcontrol.cpp:2599-2613）。 */
}

void XTextEdit_setRichPreview(XTextEdit* self, bool on)
{
    if (!self) return;
    if (on)
        xte_enterPreview(self);
    else
        xte_exitPreview(self);
}

bool XTextEdit_isRichPreview(const XTextEdit* self)
{
    return self ? self->m_richPreview : false;
}

char* XTextEdit_toHtml(const XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    if (self && self->m_textDoc) {
        /* Qt 语义（qtextedit.cpp QTextEdit::toHtml -> document()->toHtml()）：
         * 文档即真源 ⇒ setHtml 后 toHtml 往返保留格式。仅当编辑器在本
         * 次 setHtml 之后被改动过（m_docRichSource 被 textChanged 清位）
         * 才回落平铺模型口径：以编辑器纯文本重建文档再导出。 */
        if (!self->m_richPreview && !self->m_docRichSource && self->m_editor) {
            /* [text-align] 平铺重建共用 xte_docFlattenFromEditor：重建后
             * 按逐行对齐数组回灌块对齐 ⇒ 导出（toHtml 的 align 属性）与
             * 随后进入的预览都保留逐行对齐（Qt 块格式导出同口径）。 */
            (void)xte_docFlattenFromEditor((XTextEdit*)self);
        }
        return XTextDocument_toHtml(self->m_textDoc);
    }
#endif
    {
        char* plain;
        size_t cap;
        char* html;
        size_t o = 0;
        int i;
        if (!self) return NULL;
        plain = XPlainTextEdit_toPlainText(self->m_editor);
        if (!plain) return NULL;
        cap = XStrlen(plain) * 8 + 128;
        html = (char*)XMalloc_System(cap);
        if (!html) { XFree_System(plain); return NULL; }
        o = (size_t)XSnprintf(html, cap, "<html><body>");
        for (i = 0; plain[i]; ++i) {
            if (plain[i] == '\n') o += (size_t)XSnprintf(html + o, cap - o, "<br>");
            else if (plain[i] == '<') o += (size_t)XSnprintf(html + o, cap - o, "&lt;");
            else if (plain[i] == '>') o += (size_t)XSnprintf(html + o, cap - o, "&gt;");
            else if (plain[i] == '&') o += (size_t)XSnprintf(html + o, cap - o, "&amp;");
            else o += (size_t)XSnprintf(html + o, cap - o, "%c", plain[i]);
        }
        o += (size_t)XSnprintf(html + o, cap - o, "</body></html>");
        XFree_System(plain);
        return html;
    }
}

/* ==================== 纯文本 / setText 自动探测 ==================== */

/** @brief Qt::mightBeRichText 子集启发式：判定文本是否"像"富文本。
 * @details P0-E3：唯一实现是公共口 XTextDocument_mightBeRichText
 *          （跳过行首空白与 <?xml?> 前缀、"<!doc" 判真、'<'..'>' 之间
 *          纯字母数字且命中元素名表、"&lt;" 实体判真）——本文件原有
 *          私有副本与之重复，违反「框架有的绝不手搓」，改为转调；
 *          setText/append 的 AutoText 探测随之一处实现两处用。
 *          仅当文档子系统被裁剪（无公共口可调）才落本地最小回退。
 * @param text 待判定 UTF-8 文本；可为 NULL。
 * @return 判定为富文本返回 true，否则返回 false。
 */
static bool xte_mightBeRichText(const char* text)
{
#if XTEXTDOCUMENT_ON
    return XTextDocument_mightBeRichText(text);
#else
    /* 文档子系统裁剪：公共口缺席时的最小回退（首个 '<' 到 '>' 之间
       为标签状构造）。与公共口同思路、覆盖子集边界（探测失败只是
       多走一次纯文本分支，行为安全）。 */
    const char* open;
    const char* close;
    const char* q;
    bool sawName = false;
    if (!text) return false;
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
        ++text;
    open = text;
    while (*open && *open != '<' && *open != '\n') ++open;
    if (*open != '<') return false;
    close = open + 1;
    while (*close && *close != '>') ++close;
    if (*close != '>') return false;
    q = open + 1;
    if (*q == '!' || *q == '?') return true;
    if (*q == '/') ++q;
    while (*q && *q != '>' && *q != ' ' && *q != '\t'
           && *q != '\r' && *q != '\n' && *q != '/') {
        if (((*q >= 'a') && (*q <= 'z')) || ((*q >= 'A') && (*q <= 'Z'))
            || (*q >= '0' && *q <= '9')) {
            sawName = true;
            ++q;
        } else {
            return false;
        }
    }
    return sawName;
#endif
}

XString* XTextEdit_toPlainText(const XTextEdit* self)
{
    XString* out = XString_create();
    char* plain;
    if (!out) return NULL;
    if (!self || !self->m_editor) return out;
    plain = XPlainTextEdit_toPlainText(self->m_editor);
    if (plain) {
        XString_assign_utf8(out, plain);
        XFree_System(plain);
    }
    return out;
}

void XTextEdit_setText(XTextEdit* self, const char* text)
{
    if (!self || !text) return;
    if (xte_mightBeRichText(text)) {
        XTextEdit_setHtml(self, text);
        return;
    }
    /* 纯文本分支：统一走 setPlainText（复位字符格式/清除 Markdown
     * 原文/富文本文档同步，语义与原实现一致）。 */
    XTextEdit_setPlainText(self, text);
}

/* ==================== 撤销 / 重做 ==================== */

void XTextEdit_undo(XTextEdit* self)
{
    if (!self) return;
    /* [B7] 格式操作优先：格式记录只在最近一次文本变化之后产生（文本一变
       即整体清空）⇒ 有记录时它们就是最新的操作，按时间倒序先撤。 */
    if (xte_fmtUndoStep(self)) return;
    if (!self->m_editor) return;
    /* 编辑缓冲变化：预览态退出回编辑态。 */
    xte_exitPreview(self);
    XPlainTextEdit_undo(self->m_editor);
}

void XTextEdit_redo(XTextEdit* self)
{
    if (!self) return;
    if (xte_fmtRedoStep(self)) return;
    if (!self->m_editor) return;
    xte_exitPreview(self);
    XPlainTextEdit_redo(self->m_editor);
}

bool XTextEdit_canUndo(const XTextEdit* self)
{
    if (!self) return false;
#if XTEXTDOCUMENT_ON
    if (self->m_fmtUndo &&
        XVector_size_base((const XContainer*)self->m_fmtUndo) > 0)
        return true;
#endif
    if (!self->m_editor || !self->m_editor->m_undoStack) return false;
    return XVector_size_base((const XContainer*)self->m_editor->m_undoStack) > 0;
}

bool XTextEdit_canRedo(const XTextEdit* self)
{
    if (!self) return false;
#if XTEXTDOCUMENT_ON
    if (self->m_fmtRedo &&
        XVector_size_base((const XContainer*)self->m_fmtRedo) > 0)
        return true;
#endif
    if (!self->m_editor || !self->m_editor->m_redoStack) return false;
    return XVector_size_base((const XContainer*)self->m_editor->m_redoStack) > 0;
}

/* ==================== 信号 ==================== */

void* XTextEdit_textChanged_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_textChanged_signal;
}


void* XTextEdit_copyAvailable_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_copyAvailable_signal;
}
void* XTextEdit_cursorPositionChanged_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_cursorPositionChanged_signal;
}
void* XTextEdit_modificationChanged_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_modificationChanged_signal;
}
void* XTextEdit_redoAvailable_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_redoAvailable_signal;
}
void* XTextEdit_selectionChanged_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_selectionChanged_signal;
}
void* XTextEdit_undoAvailable_signal(XTextEdit* self)
{
    (void)self;
    return (void*)(size_t)XTextEdit_undoAvailable_signal;
}

void XTextEdit_append(XTextEdit* self, const char* text)
{
    char* plain;
    if (!self || !self->m_editor || !text) return;
    /* 编辑缓冲变化：预览态退出回编辑态。 */
    xte_exitPreview(self);
    if (!xte_mightBeRichText(text)) {
        /* 纯文本分支：文末新起一段（AutoText 判定为非富文本）。 */
        XPlainTextEdit_appendPlainText(self->m_editor, text);
        return;
    }
    /* P0-27：Qt::AutoText 富文本分支——内容追加到富文本文档**尾部**
       （XTextDocument_appendHtml，不清空既有块；旧实现 appendPlainText
       直接显示 "<b>x</b>" 原标签），编辑缓冲同步追加剥离文本；随后置
       m_docRichSource（与 setHtml 的写后置位口径一致）。当前字符格式态
       不改（Qt append 用文档缺省字符格式落新段，不动 currentCharFormat）。 */
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        /* 文档已被编辑器改过（非真源）时先按编辑器纯文本重建，避免
           追加到过期内容上。 */
        if (!self->m_docRichSource) {
            xte_syncDocFromEditor(self);
            self->m_docRichSource = 1;
        }
        XTextDocument_appendHtml(self->m_textDoc, text);
    }
#endif
    plain = xte_htmlToPlainAlloc(text, NULL, NULL, NULL);
    if (!plain) return; /* 已记日志（P0-E1）；文档已追加，缓冲保留旧态。 */
    /* [B21] 写编辑缓冲期间关掉增量镜像（富文本追加后文档正文与缓冲
     * 剥标签文本未必同文 ⇒ 不得在此搬运变更）。 */
    self->m_autoBulletDocSync = false;
    XPlainTextEdit_appendPlainText(self->m_editor, plain);
    XFree_System(plain);
    self->m_autoBulletDocSync = xte_autoBulletAligned(self);
#if XTEXTDOCUMENT_ON
    /* appendPlainText 的 textChanged 转发清了真源位：文档此时含新块，
       重新置位（否则 toHtml 回落编辑器纯文本，丢失本次追加的格式）。 */
    self->m_docRichSource = 1;
#endif
}
void XTextEdit_copy(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    XPlainTextEdit_copy(&self->m_editor->m_base);
}
void XTextEdit_cut(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    xte_exitPreview(self);
    XPlainTextEdit_cut(&self->m_editor->m_base);
}
void XTextEdit_paste(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    xte_exitPreview(self);
    /* 对标 Qt 6.8 QTextEdit::paste()（qtextedit.cpp:1038-1042）→
     * QWidgetTextControl::paste()（qwidgettextcontrol.cpp:949-954）：
     * `const QMimeData *md = QGuiApplication::clipboard()->mimeData(mode);
     *  if (md) insertFromMimeData(md);`——**先取 MIME 再走
     * insertFromMimeData**，HTML 视图因此可落富文本（本层
     * XTextEdit_insertFromMimeData 已有 HTML 分支）。
     * MIME/剪贴板/应用子系统可用时，**md == NULL 一律不动作**（Qt 同款，
     * qwidgettextcontrol.cpp:949-954）——不得再回落 legacy XTextClipboard
     * 文本链，否则「Qt 里空剪贴板粘贴是 no-op」在 X 侧变成贴入共享缓冲
     * 的旧内容。子系统裁剪构建才保留纯文本回退通道。 */
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
    {
        XClipboard* clip = XGuiApplication_clipboard();
        const XMimeData* mime =
            clip ? XClipboard_mimeData(clip, XClipboardMode_Clipboard) : NULL;
        if (mime)
            XTextEdit_insertFromMimeData(self, mime); /* 借用，不释放。 */
        return;
    }
#else
    XPlainTextEdit_paste(&self->m_editor->m_base);
#endif
}
void XTextEdit_clear(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    /* 清空即内容整体替换：退出预览并同步清空富文本文档。 */
    xte_exitPreview(self);
    /* [B21] 内容整体替换期间关掉增量镜像（文档随后被整体清空）。 */
    self->m_autoBulletDocSync = false;
    XPlainTextEdit_clear(&self->m_editor->m_base);
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) XTextDocument_clear(self->m_textDoc);
    self->m_autoBulletDocSync = true; /* 清空后两者同文（皆空）。 */
#endif
    /* [text-align] 清空即内容整体替换 ⇒ 逐行对齐清零 + 刷新基线。 */
    xte_lineAlignsReset(self);
    XWidget_update((XWidget*)self);
}
void XTextEdit_selectAll(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    XPlainTextEdit_selectAll(&self->m_editor->m_base);
}
bool XTextEdit_canPaste(XTextEdit* self)
{
    /* 对标 QWidgetTextControl::canPaste（qwidgettextcontrol.cpp:2610-2619）：
     * `if (interactionFlags & Qt::TextEditable) {
     *      const QMimeData *md = QGuiApplication::clipboard()->mimeData();
     *      return md && canInsertFromMimeData(md);
     *  } return false;`
     * ——**判据是 MIME 能否被本控件接受**（仅 HTML 视图也算可粘贴），
     * 不是「剪贴板有没有纯文本」。改前只问控制器纯文本链 ⇒ 带 HTML 的
     * 剪贴板 canPaste 返回 false（Qt true）。MIME 子系统裁剪或无应用
     * （XGuiApplication 缺席、clipboard 不可用）时维持纯文本链回退。 */
#if XMIMEDATA_ON && XCLIPBOARD_ON && XGUIAPPLICATION_ON
    {
        XClipboard* clip = XGuiApplication_clipboard();
        const XMimeData* mime =
            clip ? XClipboard_mimeData(clip, XClipboardMode_Clipboard) : NULL;
        if (mime) {
            bool editable;
            if (!self || !self->m_editor) return false;
            editable =
                (XTextEdit_textInteractionFlags(self) &
                 (int)XTextControlInteraction_TextEditable) != 0;
            return editable && XTextEdit_canInsertFromMimeData(self, mime);
        }
    }
#endif
    return self ? XPlainTextEdit_canPaste(self->m_editor) : false;
}
void XTextEdit_setAcceptRichText(XTextEdit* self, bool accept) { if (self) self->m_acceptRichText = accept; }
bool XTextEdit_acceptRichText(const XTextEdit* self) { return self ? self->m_acceptRichText : true; }

#if XMIMEDATA_ON
XMimeData* XTextEdit_createMimeDataFromSelection(const XTextEdit* self)
{
    XMimeData* mime;
    char* selected;
    XString* text;
    if (!self || !self->m_editor) return NULL;
    /* 对标 QTextEdit::createMimeDataFromSelection（qtextedit.cpp:2181-2185）
       -> QWidgetTextControl（qwidgettextcontrol.cpp:2693-2698）：返回携带
       选区内容的 MIME 对象。平铺模型只有纯文本选区 ⇒ 写 text/plain 视图
       （Qt 的 QTextEditMimeData 还带 text/html；本库无选区格式导出）。 */
    mime = XMimeData_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!mime) return NULL;
    selected = XPlainTextEdit_selectedText(self->m_editor);
    if (selected && selected[0]) {
        text = XString_create_utf8(selected);
        if (text) {
            XMimeData_setText(mime, text);
            XClassDelete((XClass*)text);
        }
    }
    if (selected) XFree_System(selected);
    return mime;
}

bool XTextEdit_canInsertFromMimeData(const XTextEdit* self,
                                     const XMimeData* source)
{
    if (!self || !source) return false;
    /* 对标 qwidgettextcontrol.cpp:2700-2710：acceptRichText 时接受
       非空纯文本 / HTML / x-qrichtext / x-qt-richtext；否则只接受非空
       纯文本。本库无富文本片段解析，HTML 按渲染子集处理（见 insert）。 */
    if (self->m_acceptRichText) {
        if (XMimeData_hasText(source)) {
            XString* text = XMimeData_text(source);
            bool has = text && XString_size_base((const XContainer*)text) > 0;
            if (text) XClassDelete((XClass*)text);
            if (has) return true;
        }
        if (XMimeData_hasHtml(source)) return true;
        if (XMimeData_hasFormat(source, "application/x-qrichtext"))
            return true;
        if (XMimeData_hasFormat(source, "application/x-qt-richtext"))
            return true;
        return false;
    }
    if (XMimeData_hasText(source)) {
        XString* text = XMimeData_text(source);
        bool has = text && XString_size_base((const XContainer*)text) > 0;
        if (text) XClassDelete((XClass*)text);
        return has;
    }
    return false;
}

void XTextEdit_insertFromMimeData(XTextEdit* self, const XMimeData* source)
{
    if (!self || !self->m_editor || !source) return;
    /* 对标 qwidgettextcontrol.cpp:2715：只读（交互标志无 TextEditable）
       直接返回，不做任何插入。 */
    if (XTextEdit_isReadOnly(self)) return;
    if (self->m_acceptRichText && XMimeData_hasHtml(source)) {
        XString* html = XMimeData_html(source);
        if (html) {
            XTextEdit_insertHtml(self, XString_toUtf8(html));
            XClassDelete((XClass*)html);
            return;
        }
    }
    if (XMimeData_hasText(source)) {
        XString* text = XMimeData_text(source);
        if (text) {
            XTextEdit_insertPlainText(self, XString_toUtf8(text));
            XClassDelete((XClass*)text);
        }
    }
}
#endif /* XMIMEDATA_ON */
void XTextEdit_setTextBackgroundColor(XTextEdit* self, uint32_t color)
{
    bool changed;
    bool merged = false;
    if (!self) return;
    changed = (self->m_textBackgroundColor != color);
    self->m_textBackgroundColor = color;
    /* Qt QTextEdit::setTextBackgroundColor（qtextedit.cpp:943-953）走
       mergeCurrentCharFormat ⇒ 有选区只落选区字符底色。 */
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setBackground(&modifier, color);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* P0-25：无选区时文本底色下发控制器覆盖（每可视行文字带铺底；
           0=无底色）。与 setBackgroundVisible（编辑器底色开关，壳负责）
           叠加顺序已在控制器 draw 注释定义：控件背景 → 文本底色 →
           选区/额外选择集 → 文字。 */
        if (self->m_editor && self->m_editor->m_control)
            XTextControl_setTextBackgroundColor(self->m_editor->m_control,
                                                color);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}
uint32_t XTextEdit_textBackgroundColor(const XTextEdit* self) { return self ? self->m_textBackgroundColor : 0; }
void XTextEdit_setFontFamily(XTextEdit* self, const char* family)
{
    const char* value = family ? family : "";
    bool changed;
    bool merged = false;
    if (!self) return;
    changed = (XStrcmp(XTextEdit_fontFamily(self), value) != 0);
    if (!self->m_fontFamily) self->m_fontFamily = XString_create();
    if (self->m_fontFamily)
        XString_assign_utf8(self->m_fontFamily, value);
    /* Qt QTextEdit::setFontFamily（qtextedit.cpp:860-873）走
       mergeCurrentCharFormat。有选区：族名只落选区字符。NULL/空串按
       「回落当前字体」整体不改（本库既有口径，见头文件）。 */
    if (value[0] == '\0') return;
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setFontFamily(&modifier, value);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        /* [SP-02] 无选区：族名写进控制器插入格式（后续键入带新族；既有
           文本不动——Qt 空选区 mergeCharFormat 只写 cursor.charFormat，
           qtextcursor.cpp:1916-1929）。 */
        if (!merged) xte_mergeInsertCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* Qt 空选区只改插入格式（qtextcursor.cpp:1917-1929）：既有可见
           文本不得变字族。本库编辑态由单字体内嵌编辑器整篇呈现 ⇒ 已有
           文本时不下发编辑器字体（否则整篇既有文本跟着变族）；空文档才
           下发以兑现「后续键入用新族」的渲染。m_fontFamily 已更新
           （currentFont/currentCharFormat/信号载荷同源）。 */
        if (xte_editorEmpty(self)) xte_applyFontAttrsEx(self, true);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}
const char* XTextEdit_fontFamily(const XTextEdit* self)
{
    if (!self || !self->m_fontFamily) return "";
    /* 空族名归一为 ""（对标 Qt QString 永不为 null；XString_toUtf8 对
       空串返回 NULL，与 XTreeWidget.c textAt 的空串归一同口径）。 */
    {
        const char* utf8 = XString_toUtf8(self->m_fontFamily);
        return utf8 ? utf8 : "";
    }
}
void XTextEdit_setFontWeight(XTextEdit* self, int weight)
{
    int clamped;
    bool changed;
    bool merged = false;
    if (!self || weight <= 0) return;
    clamped = weight > 0xFFFF ? 0xFFFF : weight;
    changed = ((int)self->m_fontWeight != clamped);
    self->m_fontWeight = (uint16_t)clamped;
    /* Qt QTextEdit::setFontWeight（qtextedit.cpp:891-902）走
       mergeCurrentCharFormat ⇒ 有选区只落选区字符。 */
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setFontWeight(&modifier, clamped);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* P0-23：无选区时字重下发内嵌编辑器字体；setBold/isBold/
           currentFont/currentCharFormat 与本字段同源（P0-E2）。 */
        xte_applyFontAttrs(self);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}
int XTextEdit_fontWeight(const XTextEdit* self) { return self ? self->m_fontWeight : 400; }

void XTextEdit_setFontPointSize(XTextEdit* self, double size)
{
    bool changed;
    bool merged = false;
    if (!self || size <= 0) return;
    changed = (self->m_fontPointSize != size);
    self->m_fontPointSize = size;
    /* Qt QTextEdit::setFontPointSize（qtextedit.cpp:875-881）走
       mergeCurrentCharFormat ⇒ 有选区只落选区字符字号；无选区只改当前
       插入格式（后续输入），既有文本不动（见下方空/非空分支）。 */
#if XTEXTDOCUMENT_ON
    {
        XTextCharFormat modifier;
        XMemset(&modifier, 0, sizeof(modifier));
        XTextFormat_init(&modifier, XTextFormatType_CharFormat);
        XTextCharFormat_setFontPointSize(&modifier, size);
        merged = xte_mergeSelectionCharFormat(self, &modifier);
        /* [SP-02] 无选区：字号写进控制器插入格式（后续键入按新字号渲染；
           既有文本不动——qtextcursor.cpp:1916-1929）。 */
        if (!merged) xte_mergeInsertCharFormat(self, &modifier);
        XTextFormat_deinit(&modifier);
    }
#endif
    if (!merged) {
        /* Qt 空选区只改插入格式（同 setFontFamily）：既有可见文本不得整篇
           变字号。已有文本时不下发编辑器字体（单字体镜像会把整篇改字号）；
           空文档才下发以兑现后续键入按新字号渲染。当前插入格式
           m_fontPointSize 已更新（currentFont/currentCharFormat/信号载荷
           同源）。基础字体缩放走 zoomIn/zoomOut（Qt zoomInF 改 widget
           字体），那条路径仍按绝对磅值同步编辑器。 */
        if (xte_editorEmpty(self)) xte_applyFontPointSize(self);
        if (changed) XTextEdit_currentCharFormatChanged_signal(self);
    }
}
double XTextEdit_fontPointSize(const XTextEdit* self) { return self ? self->m_fontPointSize : 10.0; }
void XTextEdit_setCurrentFont(XTextEdit* self, const char* family) { XTextEdit_setFontFamily(self, family); }

XFont XTextEdit_currentFont(const XTextEdit* self)
{
    XFont font;
    if (!self) {
        XFont_init(&font);
        return font;
    }
    /* 对标 QTextEdit::currentFont：Qt 返回光标处字符格式字体；本库为
       整篇单格式，即当前字体属性组合。字号按四舍五入收敛为整型点值
       （XFont_init_ex 口径）。 */
    XFont_init_ex(&font, XTextEdit_fontFamily(self),
                  (int)(self->m_fontPointSize > 0.0
                            ? self->m_fontPointSize + 0.5
                            : 10),
                  self->m_fontWeight, XTextEdit_isItalic(self));
    XFont_setUnderline(&font, XTextEdit_isUnderline(self));
    return font;
}
void XTextEdit_zoomIn(XTextEdit* self, int range)
{
    double ns;
    if (!self) return;
    /* 对标 Qt QTextEdit::zoomInF（qtextedit.cpp:2418-2428）：
     *   if (range == 0) return;  const float newSize = pointSizeF + range;
     *   if (newSize <= 0) return;  f.setPointSizeF(newSize); setFont(f);
     * ⇒ **range=0 不动**、**负值照加（缩小）**、加到 ≤0 则**整体不动**、
     *   **上沿无钳**（Qt 全函数只有这两个 return，newSize 直落 setFont）。
     *   此前本库把 range≤0 一律当 1 ⇒ zoomIn(0) 反而放大 1pt、zoomIn(-5)
     *   也放大（与 Qt 相反）；后又挂了「>100 钳 100」上沿——同样与 Qt
     *   不符且未登记（同文件 setFontPointSize 只拒非正、不钳上沿），
     *   〔2026-12-10 审计订正〕一并按 Qt 删除，极大值交调用方自管。 */
    if (range == 0) return;
    ns = self->m_fontPointSize + (double)range;
    if (ns <= 0) return;
    self->m_fontPointSize = ns;
    /* 改的是基础字体（整篇缩放），不是 notifyCurrentCharFormat 的格式路径
       ⇒ 仍按绝对磅值同步内嵌编辑器字体。 */
    xte_applyFontPointSize(self);
}
void XTextEdit_zoomOut(XTextEdit* self, int range)
{
    double ns;
    if (!self) return;
    /* 对标 Qt QTextEdit::zoomOut（qtextedit.cpp:2410-2413 → zoomInF(-range)）
       * ⇒ newSize = pointSizeF - range；range=0 不动；减到 ≤0 不动（Qt 是
       * 「保持原字体」，本库此前是「钳到 1pt」）；上沿无钳（Qt zoomInF
       * 只有 range==0 / newSize<=0 两个 return，见 qtextedit.cpp:2418-2428；
       * 〔2026-12-10 审计订正〕删「>100 钳 100」：setFontPointSize(150) 后
       * zoomOut(1) 必须得 149pt，旧行为钳成 100pt）。 */
    if (range == 0) return;
    ns = self->m_fontPointSize - (double)range;
    if (ns <= 0) return;
    self->m_fontPointSize = ns;
    xte_applyFontPointSize(self);
}
void XTextEdit_setTabStopDistance(XTextEdit* self, double distance)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XTextOption option;
#endif
    if (!self || distance < 0) return;
    self->m_tabStopDistance = distance;
    /* 〔state-only 2026-11-21 根修〕Qt QTextEdit::setTabStopDistance
       （widgets/qtextedit.cpp:2073-2081）写**本控件文档**的 defaultTextOption
       ——本机探针：`te.setTabStopDistance(40)` 后
       `te.document()->defaultTextOption().tabStopDistance()==40`，且
       `setPlainText` 不复位该选项；制表位展开由 QTextLayout 读该选项兑现。
       X 此前只写壳字段 + 转发内嵌编辑器（而编辑器旧版也只存不落地）
       ⇒ 端到端无消费端、改了没反应。现：① 写本控件文档（document() 即
       m_textDoc，print/drawContents/documentLayout 的 XTextLayout.c:291
       据此展开）；② 转发内嵌编辑器（其 setter 已同款写它自己的文档）。
       同值早退避免无谓重排。 */
#if XTEXTDOCUMENT_ON
    doc = XTextEdit_document(self);
    if (doc) {
        option = XTextDocument_defaultTextOption(doc);
        if (option.m_tabStopDistance != distance) {
            XTextOption_setTabStopDistance(&option, distance);
            XTextDocument_setDefaultTextOption(doc, &option);
        }
    }
#endif /* XTEXTDOCUMENT_ON */
    if (self->m_editor)
        XPlainTextEdit_setTabStopDistance(self->m_editor, distance);
}
double XTextEdit_tabStopDistance(const XTextEdit* self) { return self ? self->m_tabStopDistance : 80.0; }
void XTextEdit_setAutoFormatting(XTextEdit* self, int features)
{
    if (!self) return;
    /* [B21] **纯位写**——与 Qt 6.8 同口径（qtextedit.cpp:2326-2331
     *   `d->autoFormatting = features;`）：开关本身**不改写富文本文档**
     *   （既不重建文档、也不清 m_docRichSource）。
     *   【2026-11-20 复核 P1 根修】改前此处调 xte_ensureDocText → 文档
     *   与编辑缓冲不同文时（如 setHtml 的剥标签降级缓冲）触发
     *   xte_syncDocFromEditor 全量重建 ⇒ **列表/标题/粗体等富结构被抹掉**
     *   （Qt 无此副作用）。现只重算「文档与编辑缓冲同文」对齐位：
     *   同文 ⇒ 增量镜像与自动项目符号可用；不同文 ⇒ 特性整体停用
     *   （缓冲坐标与文档坐标不可映射，见 xte_autoBulletReady），文档
     *   富结构原样保留。 */
    self->m_autoFormatting = features;
    self->m_autoBulletDocSync = xte_autoBulletAligned(self);
}
int XTextEdit_autoFormatting(const XTextEdit* self) { return self ? self->m_autoFormatting : 0; }
void XTextEdit_setTabChangesFocus(XTextEdit* self, bool b)
{
    if (!self) return;
    /* 对标 QTextEdit::setTabChangesFocus：状态在文本承载层生效
     * （内嵌编辑器 keyPressEvent 依此决定 Tab 吞掉/交焦点遍历）。 */
    if (self->m_editor) XPlainTextEdit_setTabChangesFocus(self->m_editor, b);
}
bool XTextEdit_tabChangesFocus(const XTextEdit* self)
{ return self ? XPlainTextEdit_tabChangesFocus(self->m_editor) : false; }
/**
 * @brief      设置文档标题（对标 QTextEdit::setDocumentTitle）。
 * @details    Qt 6.8.3 `qtextedit.h:111-112` 原文：
 *             `inline void setDocumentTitle(const QString &title)
 *              { document()->setMetaInformation(
 *                    QTextDocument::DocumentTitle, title); }`
 *             ——标题是**文档元信息**，不是控件字段。改前本层只写壳字段
 *             m_documentTitle，`document()->metaInformation(DocumentTitle)`
 *             看不到；XTextBrowser 反向同步 workaround（XTextBrowser.c:
 *             802-816）因此存在。现直接落 m_textDoc（Qt 同源单点）。
 *             无富文本文档（XTEXTDOCUMENT_ON=0/文档缺失）时保留壳字段
 *             兜底，维持旧契约。
 * @param      self 目标控件；NULL 无操作。
 * @param      title UTF-8 标题；NULL 等同空串（QString() 语义）。
 * @return     无返回值。
 */
void XTextEdit_setDocumentTitle(XTextEdit* self, const char* title)
{
    if (!self) return;
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        /* 同值早退兼**自别名守卫**：XTextBrowser 的既反向同步
         * workaround（XTextBrowser.c:802-816）把
         * document()->metaInformation(DocumentTitle) 的借用指针原样
         * 传给本 setter；XString_assign_utf8 先 clear 自身再从该指针
         * 读取 ⇒ 直接回写会自别名。比较借用视图与入参即可拦下。 */
        const char* cur = XTextDocument_metaInformation(
            self->m_textDoc, (int)XTDMetaInformation_DocumentTitle);
        const char* next = title ? title : "";
        if (XStrcmp(cur, next) != 0)
            XTextDocument_setMetaInformation(
                self->m_textDoc, (int)XTDMetaInformation_DocumentTitle, next);
        return;
    }
#endif
    /* 无文档承载：壳字段兜底（旧行为；同值早退兼自别名守卫，与文档
       分支同口径）。 */
    if (!self->m_documentTitle) self->m_documentTitle = XString_create();
    if (self->m_documentTitle) {
        const char* cur = XString_toUtf8(self->m_documentTitle);
        const char* next = title ? title : "";
        if (!cur) cur = "";
        if (XStrcmp(cur, next) != 0)
            XString_assign_utf8(self->m_documentTitle, next);
    }
}
/**
 * @brief      读取文档标题（对标 QTextEdit::documentTitle）。
 * @details    Qt 6.8.3 `qtextedit.h:113-114` 原文：
 *             `inline QString documentTitle() const
 *              { return document()->metaInformation(
 *                    QTextDocument::DocumentTitle); }`
 *             ⇒ 读文档元信息（setHtml 的 `<title>` 解析结果也经此可见，
 *             XTextDocument.c:2330-2414）。无文档承载时回落壳字段。
 * @param      self 目标控件。
 * @return     借用 UTF-8 指针；永不 NULL（空标题返回 ""）。
 */
const char* XTextEdit_documentTitle(const XTextEdit* self)
{
    if (!self) return "";
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc)
        return XTextDocument_metaInformation(
            self->m_textDoc, (int)XTDMetaInformation_DocumentTitle);
#endif
    {
        const char* text;
        if (!self->m_documentTitle) return "";
        text = XString_toUtf8(self->m_documentTitle);
        /* 契约「无效时返回空串」：XString_toUtf8 对**空串**返回 NULL
         * （XString.c 的 isEmpty 快路）⇒ 此处必须兜底，否则空标题调用方
         * 直接 strcmp/下标即崩（B7 historyTitle 取 documentTitle 时暴露）。 */
        return text ? text : "";
    }
}
/**
 * @brief      启用/禁用撤销重做（对标 QTextEdit::setUndoRedoEnabled）。
 * @details    Qt 6.8.3 `qtextedit.h:118-119` 原文：
 *             `inline void setUndoRedoEnabled(bool enable)
 *              { document()->setUndoRedoEnabled(enable); }`
 *             ——状态属**文档**；QTextDocumentPrivate::enableUndoRedo
 *             （qtextdocument_p.cpp:1132-1147）在 maximumBlockCount>0 时
 *             拒绝重新启用。改前只写内嵌编辑器控制位 ⇒ 文档侧状态与
 *             getter 脱钩。现文档为权威，内嵌编辑器镜像**生效值**
 *             （块上限拒开时也不得开，避免"文档说关、实际能撤"）。
 *             xte_fmtStacksClearAll 仍按既有 B7 口径清格式操作撤销栈。
 * @param      self 目标控件；NULL 无操作。
 * @param      enable true 启用；false 禁用并清历史。
 * @return     无返回值。
 */
void XTextEdit_setUndoRedoEnabled(XTextEdit* self, bool enable)
{
    if (!self) return;
    /* 对标 QTextDocument::setUndoRedoEnabled：关闭即清历史（本库
       XTextControl 关闭时清撤销/重做栈，重新开启亦清）。格式操作的
       撤销/重做记录同口径一并清掉，避免关闭撤销后还能撤格式（B7）。 */
    xte_fmtStacksClearAll(self);
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        /* 文档先落（含「块上限期间拒开」闸，XTextDocument.c:3007-3015）。 */
        XTextDocument_setUndoRedoEnabled(self->m_textDoc, enable);
        /* 内嵌编辑器镜像文档的**生效值**：文档拒绝启用时编辑器也不得
         * 开启（否则 isUndoRedoEnabled() 报 false 却能真撤销）。 */
        if (self->m_editor)
            XPlainTextEdit_setUndoRedoEnabled(
                &self->m_editor->m_base,
                XTextDocument_isUndoRedoEnabled(self->m_textDoc));
        return;
    }
#endif
    if (self->m_editor)
        XPlainTextEdit_setUndoRedoEnabled(&self->m_editor->m_base, enable);
}
/**
 * @brief      查询撤销重做是否启用（对标 QTextEdit::isUndoRedoEnabled）。
 * @details    Qt 6.8.3 `qtextedit.h:116-117` 原文：
 *             `inline bool isUndoRedoEnabled() const
 *              { return document()->isUndoRedoEnabled(); }`
 *             ⇒ 读文档状态（XTextDocument.c:3017-3018）。无文档承载时
 *             回落内嵌编辑器控制位。
 * @param      self 目标控件。
 * @return     文档启用撤销重做返回 true。
 */
bool XTextEdit_isUndoRedoEnabled(const XTextEdit* self)
{
    if (!self) return false;
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc)
        return XTextDocument_isUndoRedoEnabled(self->m_textDoc);
#endif
    if (!self->m_editor) return false;
    return XPlainTextEdit_isUndoRedoEnabled(&self->m_editor->m_base);
}
void XTextEdit_setLineWrapMode(XTextEdit* self, int mode)
{
    if (!self || self->m_lineWrapMode == mode) return;
    self->m_lineWrapMode = mode;
    /* 对标 QTextEdit::setLineWrapMode（qtextedit.cpp:2519-2526）：换行开关
     * 触发重排（下发内嵌编辑器，重布局/重绘随其联动）；定宽两模式
     * （FixedPixelWidth/FixedColumnWidth）另需把换行宽度/列数同步给
     * 编辑器，页面宽/列宽口径随之生效。 */
    if (self->m_editor) {
        XPlainTextEdit_setLineWrapMode(self->m_editor, mode);
        XPlainTextEdit_setLineWrapColumnOrWidth(
            self->m_editor, self->m_lineWrapColumnOrWidth);
    }
    XWidget_update((XWidget*)self);
}
int XTextEdit_lineWrapMode(const XTextEdit* self) { return self ? self->m_lineWrapMode : 1; }
void XTextEdit_setWordWrapMode(XTextEdit* self, int policy)
{
    if (!self || self->m_wordWrapMode == policy) return;
    self->m_wordWrapMode = policy;
    /* 对标 QTextOption::setWrapMode：断行规则下发内嵌编辑器承载。 */
    if (self->m_editor) XPlainTextEdit_setWordWrapMode(self->m_editor, policy);
    XWidget_update((XWidget*)self);
}
int XTextEdit_wordWrapMode(const XTextEdit* self)
{ return self ? self->m_wordWrapMode
              : (int)XTextControlWrap_WordBoundaryOrAnywhere; }
void XTextEdit_setReadOnly(XTextEdit* self, bool ro)
{
    if (!self || !self->m_editor) return;
    XPlainTextEdit_setReadOnly(&self->m_editor->m_base, ro);
}
bool XTextEdit_isReadOnly(const XTextEdit* self)
{
    if (!self || !self->m_editor) return false;
    return XPlainTextEdit_isReadOnly(&self->m_editor->m_base);
}
void XTextEdit_setPlaceholderText(XTextEdit* self, const char* text)
{
    if (!self || !self->m_editor) return;
    XPlainTextEdit_setPlaceholderText(&self->m_editor->m_base, text);
}
const char* XTextEdit_placeholderText(const XTextEdit* self)
{
    if (!self || !self->m_editor) return "";
    return XPlainTextEdit_placeholderText(&self->m_editor->m_base);
}
void XTextEdit_ensureCursorVisible(XTextEdit* self)
{
    if (!self || !self->m_editor) return;
    XPlainTextEdit_ensureCursorVisible(&self->m_editor->m_base);
}
/* 【P2-24/25 删除 2026-11-13】原 XTextEdit_setCenterOnScroll /
 * XTextEdit_centerOnScroll（一行读写壳上 m_centerOnScroll 位，全仓 0
 * 消费）已删，调用点迁内嵌编辑器 XPlainTextEdit_setCenterOnScroll /
 * centerOnScroll；位槽见 XTextEdit.h 标志位字注释。 */
void XTextEdit_setExtraSelections(XTextEdit* self,
                                  const XPlainTextEditExtraSelection* selections,
                                  int count)
{
    if (!self) return;
    /* 委托内嵌编辑器（换算/写入/重绘一体；承载与 XPlainTextEdit 同款）。 */
    XPlainTextEdit_setExtraSelections(self->m_editor, selections, count);
}

int XTextEdit_extraSelections(const XTextEdit* self,
                              const XPlainTextEditExtraSelection** selections)
{
    if (selections) *selections = NULL;
    if (!self) return 0;
    return XPlainTextEdit_extraSelections(self->m_editor, selections);
}
void XTextEdit_setBackgroundVisible(XTextEdit* self, bool visible)
{
    if (!self) return;
    /* 对标 QPlainTextEdit 同名属性（viewport 边框外背景可见性）；委托
     * 内嵌编辑器承载（其默认 true，与 Qt 一致）。 */
    XPlainTextEdit_setBackgroundVisible(self->m_editor, visible);
}
bool XTextEdit_backgroundVisible(const XTextEdit* self)
{ return self ? XPlainTextEdit_backgroundVisible(self->m_editor) : true; }
void XTextEdit_setCursorWidth(XTextEdit* self, int width)
{
    int effective;
    if (!self || width < -1) return;
    /* 对标 QWidgetTextControl::setCursorWidth（qwidgettextcontrol.cpp:
     * 2469-2476）：-1 = 样式度量 PM_TextCursorWidth——壳先解析为有效值
     * 再存储/下发，getter 反映生效宽度而非 -1 哨兵。 */
    effective = width;
    if (effective == -1) {
#if XSTYLE_ON
        effective = XStyle_pixelMetric_base(XWidget_style((const XWidget*)self),
                                            (int)XStylePM_TextCursorWidth, NULL);
#endif
        if (effective <= 0) effective = 1;
    }
    self->m_cursorWidth = effective;
    /* 对标 Qt：光标宽度随属性即时生效（下发内嵌编辑器渲染）。 */
    XPlainTextEdit_setCursorWidth(self->m_editor, effective);
}
int XTextEdit_cursorWidth(const XTextEdit* self) { return self ? self->m_cursorWidth : 1; }
/* ==================== 光标几何与查找（对标 QPlainTextEdit 同组 API） ==== */

bool XTextEdit_find(XTextEdit* self, const char* exp, int flags)
{
    bool hit;
    if (!self || !self->m_editor) return false;
    /* 委托内嵌编辑器：命中置光标并请求编辑器重绘（XPlainTextEdit_find
     * 内部已 update）；外层控件富文本文档渲染同步刷新一次。 */
    hit = XPlainTextEdit_find(self->m_editor, exp, flags);
    if (hit) XWidget_update((XWidget*)self);
    return hit;
}

bool XTextEdit_findRegex(XTextEdit* self, const char* pattern, int flags)
{
    bool hit;
    if (!self || !self->m_editor) return false;
    /* 对标 QTextEdit::find(const QRegularExpression&, FindFlags)
     * （qtextedit.h:132）→ QWidgetTextControl 的正则查找：委托内嵌
     * 编辑器（命中后选区即命中串），外层富文本预览渲染同步刷新一次。 */
    hit = XPlainTextEdit_findRegex(self->m_editor, pattern, flags);
    if (hit) XWidget_update((XWidget*)self);
    return hit;
}

XRect XTextEdit_cursorRect(const XTextEdit* self)
{
    /* 与内嵌编辑器 paintEvent 同口径：编辑器常驻 (0,0) 铺满本控件，
     * 其局部坐标即本控件局部坐标；NULL 逐层兜底返回零矩形。 */
    return XPlainTextEdit_cursorRect(self ? self->m_editor : NULL);
}

XRect XTextEdit_cursorRectAt(const XTextEdit* self, int line, int col)
{
    /* 指定行列版直接委托内嵌编辑器：QTextCursor 在本库窄化为 (可视行,
     * 行内 UTF-8 字节列)，字体同步/位置换算/视口平移全在编辑器内完成，
     * 本层不重造坐标换算。编辑器常驻 (0,0) 铺满本控件 ⇒ 其局部坐标即
     * 本控件局部坐标；NULL/越界由编辑器逐层兜底返回零矩形。 */
    return XPlainTextEdit_cursorRectAt(self ? self->m_editor : NULL,
                                       line, col);
}

#if XTEXTDOCUMENT_ON
/** @brief 命中测试上下文（与预览绘制共用 xte_walkRich 同一口径几何）。 */
typedef struct XTEHitCtx
{
    XPoint pos;          /**< 控件局部坐标。 */
    int scroll;          /**< 预览垂直滚动取值（命中随内容平移）。 */
    XString* result;     /**< 命中 href 拷贝（NULL=未命中）。 */
} XTEHitCtx;

/** @brief 片段命中访问：pos 落在带 href 的片段矩形内即记录并截断。
 *  @note    justify 行撑宽出的段间空隙不属于任何段（本子集词间空白
 *           不承载片段/格式，见 xte_fillLines 词元模型），命中框保持
 *           自然宽 ⇒ 点在撑宽空隙 anchorAt 返回空串。这是与 Qt 的
 *           自洽口径而非缺陷：Qt 里撑宽量并入空格字形 advance
 *           （qtextlayout.cpp:2511-2519），空隙命中语义属空格字符的
 *           char format；本子集空隙无字符/格式承载，落空=「空白处无
 *           链接」（anchorAt 契约：未命中返回空串对象）。控制器链
 *           （XTextControl）空格是字符可被 hitTest 命中，两链各自对齐
 *           Qt 的对应模型（2026-11-14 复核 ⑦ 登记）。 */
static void xte_hitFrag(XTextEdit* self, const XTERichGeom* geom, void* ud)
{
    XTEHitCtx* ctx = (XTEHitCtx*)ud;
    const XTDFragment* f = geom->frag;
    const char* href;
    int py;
    (void)self;
    if (!ctx || ctx->result || !f) return;
    href = f->fmt.anchorHref ? XString_toUtf8(f->fmt.anchorHref) : NULL;
    if (!href || !href[0]) return;    py = ctx->pos.y + ctx->scroll;
    if (py >= geom->top && py < geom->top + geom->lineH &&
        ctx->pos.x >= geom->x && ctx->pos.x < geom->x + geom->width) {
        ctx->result = XString_create_copy(f->fmt.anchorHref);
    }
}
#endif /* XTEXTDOCUMENT_ON */

XString* XTextEdit_anchorAt(const XTextEdit* self, const XPoint* pos)
{
#if XTEXTDOCUMENT_ON
    XTEHitCtx ctx;
    XScrollBar* vsb;
    if (!self || !pos) return XString_create_utf8("");
    ctx.pos = *pos;
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)self);
    ctx.scroll = vsb ? XScrollBar_value(vsb) : 0;
    ctx.result = NULL;
    /* 与预览绘制同一遍历（逐块格式切换几何，无落盘布局）：保证命中
       与所见一致。未命中返回空串对象（对标 anchorAt 契约）。 */
    xte_walkRich(self, xte_hitFrag, &ctx, NULL);
    if (ctx.result) return ctx.result;
    return XString_create_utf8("");
#else
    (void)self;
    (void)pos;
    return XString_create_utf8("");
#endif
}

void XTextEdit_setTextCursor(XTextEdit* self, int line, int col)
{
    if (!self || !self->m_editor) return;
    /* 委托内嵌编辑器钳位并置光标（内部已 update）；外层同步刷新。 */
    XPlainTextEdit_setTextCursor(self->m_editor, line, col);
    XWidget_update((XWidget*)self);
}

/* 【冗余 API 清理 2026-11-11】textCursorLine/textCursorColumn 已删除，
 * 光标行列统一由 XTextEdit_textCursor 返回（见头文件说明）。 */

XPoint XTextEdit_textCursor(const XTextEdit* self)
{
    XPoint result;
    result.x = 0;
    result.y = 0;
    if (!self || !self->m_editor) return result;
    /* 平铺行列承载与 XPlainTextEdit_textCursor 同源（x=行，y=列）。 */
    return XPlainTextEdit_textCursor(self->m_editor);
}

/* ==================== 文档/插入/资源/Markdown 补齐组（对标 QTextEdit） ==== */

/** @brief 内嵌编辑器行高（与 XPlainTextEdit.c 的 XPE_LINE_HEIGHT 同口径）。 */
#define XTE_LINE_HEIGHT 16
/** @brief 行左留白（与 XPlainTextEdit 绘制/cursorRect 口径一致）。 */
#define XTE_LEFT_MARGIN 2

/** @brief 读取内嵌编辑器第 index 行文本（只读借用，不转移所有权）。
 * @param editor 内嵌编辑器指针；可为 NULL。
 * @param index 行号（0 起；越界返回空串）。
 * @return 行文本借用指针（编辑器行数组元素）；无效输入返回 ""。
 */
static const char* xte_editorLineAt(const XPlainTextEdit* editor, int index)
{
    char** item;
    if (!editor || !editor->m_lines || index < 0 ||
        index >= (int)XVector_size_base((const XContainer*)editor->m_lines))
        return "";
    item = (char**)XVector_at_base(editor->m_lines, index);
    return (item && *item) ? *item : "";
}

/* ==================== [B3] Tab 单元格导航（内嵌编辑器过滤器） ============ */

/** @brief 块文本字节长（与 XTextDocument 的「块 = 文本 + 1 分隔符」口径配套）。 */
static int xte_blockTextLen(const XTDBlock* blk)
{
    int j;
    int total = 0;
    if (!blk) return 0;
    for (j = 0; j < blk->fragmentCount; ++j)
        total += (int)XStrlen(xte_fragTextSafe(&blk->fragments[j]));
    return total;
}

/** @brief 文档绝对位置 → (块下标, 块内字节偏移)；口径同文档内部 posLocate。 */
static void xte_docLocate(const XTextDocument* doc, int pos, int* bi,
                          int* off)
{
    int i;
    int acc = 0;
    if (bi) *bi = 0;
    if (off) *off = 0;
    if (!doc || !doc->m_blocks || doc->m_blockCount <= 0) return;
    if (pos < 0) pos = 0;
    for (i = 0; i < doc->m_blockCount; ++i) {
        int n = xte_blockTextLen(&doc->m_blocks[i]);
        if (pos < acc + n + 1) {
            if (bi) *bi = i;
            if (off) *off = pos - acc;
            return;
        }
        acc += n + 1;
    }
    i = doc->m_blockCount - 1;
    if (bi) *bi = i;
    if (off) *off = xte_blockTextLen(&doc->m_blocks[i]);
}

/** @brief 块文本与编辑器某行文本逐字节相等（表格结构新鲜度守卫）。 */
static bool xte_blockTextMatchesLine(const XTDBlock* blk, const char* line)
{
    size_t len = line ? XStrlen(line) : 0;
    size_t acc = 0;
    int j;
    if (!blk) return false;
    for (j = 0; j < blk->fragmentCount; ++j) {
        const char* t = xte_fragTextSafe(&blk->fragments[j]);
        size_t n = XStrlen(t);
        if (acc + n > len) return false;
        if (n > 0 && XMemcmp(line + acc, t, n) != 0) return false;
        acc += n;
    }
    return acc == len;
}

/* ==================== [B21] 自动项目符号（AutoBulletList） ====================
 *
 * Qt 6.8 原文依据（/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/widgets/widgets）：
 * ① qtextedit.h:62-68 —— AutoFormattingFlag 只有两项：
 *    AutoBulletList = 0x00000001、AutoAll = 0xffffffff（Qt 6 已删
 *    AutoTextReplacement/AutoBlockReplacement）。
 * ② qtextedit.cpp:1390-1405 —— **触发点是键入 '-'/'*'，不是回车**：
 *        if (cursor.atBlockStart()
 *            && (d->autoFormatting & AutoBulletList)
 *            && (text.size() == 1)
 *            && (text.at(0) == u'-' || text.at(0) == u'*')
 *            && (!cursor.currentList())) {
 *            d->createAutoBulletList();
 *            e->accept();
 *            return;
 *        }
 *    ⇒ 键入的 '-'/'*' **被吞掉不进正文**；本机 Qt 6.8.0 offscreen 探针
 *      （/tmp/qtprobe/probe2.cpp）实测：键入 '-' 后 toPlainText()==""、
 *      toHtml() 含 `<ul style="... -qt-list-indent: 1;"><li …>`。
 * ③ qtextedit.cpp:105-119 —— createAutoBulletList()：
 *        listFmt.setStyle(QTextListFormat::ListDisc);
 *        listFmt.setIndent(blockFmt.indent() + 1);
 *        blockFmt.setIndent(0);
 *        cursor.setBlockFormat(blockFmt);
 *        cursor.createList(listFmt);
 *    ⇒ 列表样式 = 实心圆点、列表缩进 = 块缩进 + 1、块自身缩进归零。
 * ④ qwidgettextcontrol.cpp:3194-3241 —— insertParagraphSeparator()：
 *        「空块复位块格式 ⇒ 可以连按两次回车结束列表/引用」；且
 *        「若块格式因此变化，则**不插入新块**」（探针实测：空列表项上回车
 *        ⇒ 块数不变、该块退出列表；再回车一次才插入新块）。
 * ⑤ qwidgettextcontrol.cpp:1280-1282 —— 回车键走
 *        `else if (e == QKeySequence::InsertParagraphSeparator) {
 *             insertParagraphSeparator(); … }`
 *        ⇒ 列表项内回车 ⇒ 新块继承块格式 ⇒ 续行（探针实测：列表项数
 *        1→2→3 递增）。**注意**：同文件 :1264-1280 是 **Backspace 分支**
 *        （列表项首格回删移除列表项），不是回车路径，勿混引。
 *
 * 本框架的落点与取舍：
 * - **落点在 XTextEdit + XTextDocument，不在 XTextControl**：本框架的
 *   XTextControl 是**平铺纯文本**模型（无块格式、无列表概念），而
 *   列表状态在本框架的既有事实源是 **XTextDocument 的块列表属性**
 *   （isListItem/isOrdered/listStyleCode/indentLevel —— 由 HTML/Markdown
 *   导入写入、由既有富文本渲染层画标记、toHtml 导出 <ul>/<ol>/<li>）。
 *   故按「框架有的绝不手搓」，本特性复用该族，不新造列表体系。
 * - **列表标记不进正文**：Qt 的项目符号由布局层画（toPlainText 无标记），
 *   本框架的富文本文档同口径（XTextEdit_setMarkdown 已把「解析后纯文本」
 *   放进编辑缓冲，标记由渲染层/导出层给）。
 * - **编辑缓冲是纯文本子控件**：编辑态正文由内嵌 XPlainTextEdit 绘制。
 *   [B2 2026-12-12] 编辑态可见性已补：XTextEdit 经
 *   XTextControl_setBlockVisualProvider 把文档块视觉（缩进/标记/编号）
 *   按逻辑行投影给控制器绘制（`xte_editBlockVisual`，见下），
 *   **限「文档是富结构真源且与编辑缓冲同文」**（m_docRichSource + 行数
 *   == 块数 + 行文本 == 块文本）；不同文时 fail-closed（HTML 剥标签
 *   降级缓冲等分层限制仍在，openNotes 登记）。预览/打印/toHtml 仍走
 *   原富文本链，不受影响。
 * - **列表状态要在键入中存活**：编辑缓冲一改，文档原路径是「按编辑缓冲
 *   重建」（丢富结构）。故 AutoBulletList 开启时启用**增量镜像**：把
 *   编辑缓冲的文本变更按差量搬进文档（拆块继承列表标志 ⇒ 列表项随回车
 *   续行、随键入不丢）。镜像只在「文档与编辑缓冲同文」时生效
 *   （m_autoBulletDocSync），否则回落既有重建口径。
 */

/** @brief 自动格式化位集是否含 AutoBulletList（Qt 位 0x00000001）。 */
static bool xte_autoBulletFlag(int features)
{
    return (features & (int)XTextEditAutoFormatting_AutoBulletList) != 0;
}

/** @brief 本控件是否处于自动项目符号模式。 */
static bool xte_autoBulletOn(const XTextEdit* self)
{
    return self ? xte_autoBulletFlag(self->m_autoFormatting) : false;
}

/** @brief 文档纯文本与编辑缓冲纯文本是否同文（增量镜像的对齐判定）。 */
static bool xte_autoBulletAligned(XTextEdit* self)
{
    char* ed = NULL;
    char* dc = NULL;
    bool same;
    if (!self || !self->m_editor || !self->m_textDoc) return false;
    ed = XPlainTextEdit_toPlainText(self->m_editor);
    dc = XTextDocument_toPlainText(self->m_textDoc);
    /* 空文本按 "" 口径比较：XTextControl_toPlainText 对空文档返回 NULL
     * （xtc_getRange 空区间），XString_toUtf8 对空串也返回 NULL——不归一
     * 化会把「空文档 vs 空缓冲」误判成不同文 ⇒ 自动项目符号在空文档上
     * 整体停用（复核 P1 根修后的实测回归）。 */
    same = (XStrcmp(ed ? ed : "", dc ? dc : "") == 0);
    if (ed) XFree_System(ed);
    if (dc) XFree_System(dc);
    return same;
}

/**
 * @brief      编辑态块视觉 provider：文档块缩进 + 列表项标记 → 平铺编辑器。
 * @details    [B2 2026-12-12] Qt QTextEdit 的编辑态由文档排版绘制：
 *             - 块左缩进 = 块/列表 indent 单位数 × document->indentWidth()
 *               （QTextDocumentLayoutPrivate::blockIndent，
 *               qtextdocumentlayout.cpp:842-858），排版左界计入
 *               totalLeftMargin（:3448-3450）；
 *             - 列表标记由 drawListItem 画在首行正文左侧（:2098-2235）。
 *             本框架编辑面是平铺纯文本控制器（无块格式），故按**逻辑行
 *             号**把文档块信息投影给 XTextControl：行号 == 块号只在
 *             「文档是富结构真源且与编辑缓冲同文」时成立，否则 fail-
 *             closed 返回全 0（不把过期块/错位块号画到别的行）。
 *             有序列表序号按 Qt 列表语义**向后数同层列表项**（遇
 *             listFresh 的新列表首项即停），文本由
 *             XTextDocument_listItemText 生成（QTextList::itemText 同源）；
 *             无序列表映射 Disc/Circle/Square 三种几何标记。
 *             纯文本/非列表行返回全 0 ⇒ 既有编辑像素零漂移。
 * @param      ud 壳指针（XTextEdit*；借用）。
 * @param      line 逻辑行号（0 起，与文档块号同口径）。
 * @param      out 输出块视觉信息（调用方已清零）。
 * @return     无返回值。
 */
static void xte_editBlockVisual(void* ud, int line,
                                XTextControlBlockVisual* out)
{
#if XTEXTDOCUMENT_ON
    XTextEdit* self = (XTextEdit*)ud;
    const XTDBlock* blk;
    const XTDBlock* b;
    int lvl;
    int style;
    int ordinal;
    int j;
    if (!out) return;
    XMemset(out, 0, sizeof(*out)); /* MSVC /RTC1：出参整体预置。 */
    if (!self || !self->m_textDoc || !self->m_editor) return;
    /* 文档不是富结构真源（编辑缓冲已改动/未导入）⇒ 块号不可信，停用。 */
    if (!self->m_docRichSource) return;
    if (line < 0 || line >= self->m_textDoc->m_blockCount) return;
    blk = &self->m_textDoc->m_blocks[line];
    /* 表格块占多块、编辑缓冲无表格排版 ⇒ 不投影（预览/导出仍走原链）。 */
    if (!blk->isListItem || blk->isTable) return;
    /* 同文守卫（廉价版）：行数 == 块数 + 该行文本 == 该块文本 ⇒ 行号 ==
       块号成立（块/行均无内部分隔符，逐块相等即整篇相等）。HTML 剥标签
       /实体展开造成错位（"<li>a</li><li>b</li>" 的缓冲 "ab" 一行）时
       宁可不画；Qt 单文档无此错位面。 */
    if (XPlainTextEdit_blockCount(self->m_editor) !=
        self->m_textDoc->m_blockCount)
        return;
    if (!xte_blockTextMatchesLine(blk, xte_editorLineAt(self->m_editor,
                                                        line)))
        return;
    lvl = (int)blk->indentLevel;
    if (lvl < 1) lvl = 1; /* 列表项层级 1 起（Qt listFmt.indent≥1）。 */
    if (lvl > 8) lvl = 8; /* 与渲染层 listCount[8] 同界。 */
    out->indentPx = xte_listIndentPx(self->m_textDoc, lvl);
    /* 显式 ListStyleUndefined ⇒ 该列表**无标记**但仍缩进（Qt
       drawListItem 的 ListStyleUndefined 分支直接 return，
       qtextdocumentlayout.cpp:2151-2152；blockListStyle 读回 0 无法区分
       「未设/显式无标记」⇒ 读块字段 listStyleCode，与 xte_walkRich 同）。 */
    if (blk->listStyleCode == XTD_LIST_STYLE_CODE_UNDEFINED) return;
    if (!blk->isOrdered) {
        /* 无序：Qt drawListItem 的三种几何标记（:2216-2234）。 */
        style = XTextDocument_blockListStyle(self->m_textDoc, line);
        if (style != (int)XTDListStyle_Disc &&
            style != (int)XTDListStyle_Circle &&
            style != (int)XTDListStyle_Square)
            style = (int)XTDListStyle_Disc; /* 与 xte_walkRich 同回落。 */
        out->bulletStyle = style == (int)XTDListStyle_Disc
                               ? 1
                               : (style == (int)XTDListStyle_Circle ? 2 : 3);
        return;
    }
    /* 有序：列表内序号 = 当前项 + 向后同层项数，遇新列表首项（listFresh）
       即停；更深层列表项归属前一列表项、跳过；回到更外层即本层列表已
       开始/结束，停止（与 xte_walkRich 的逐层计数同口径）。 */
    ordinal = 1;
    /* 当前块自身是新列表首项 ⇒ 序号从 1 起（与 xte_walkRich 的
       `if (blk->listFresh) listCount[lvl-1]=0; ++listCount[lvl-1]` 同）。 */
    if (!blk->listFresh) {
        for (j = line - 1; j >= 0; --j) {
            int l2;
            b = &self->m_textDoc->m_blocks[j];
            if (!b->isListItem) continue; /* 续段/普通段不打断列表计数。 */
            l2 = (int)b->indentLevel;
            if (l2 < 1) l2 = 1;
            if (l2 > 8) l2 = 8;
            if (l2 > lvl) continue; /* 更深层列表项：归属前一项，跳过。 */
            if (l2 < lvl) break;    /* 回到外层：本层列表边界。 */
            ++ordinal;
            if (b->listFresh) break; /* 新列表首项：当前项序号已数完。 */
        }
    }
    XTextDocument_listItemText(self->m_textDoc, line, ordinal,
                               out->markerText, (int)sizeof(out->markerText));
#else
    (void)ud;
    (void)line;
    (void)out;
#endif /* XTEXTDOCUMENT_ON */
}

/** @brief 差量边界是否落在 UTF-8 字符起点（续字节判定）。 */
static bool xte_isUtf8Continuation(unsigned char b)
{
    return (b & 0xC0u) == 0x80u;
}

/** @brief 共同前缀/后缀求差（字节/行两用；边界对齐到 UTF-8 字符起点）。
 * @details 文本变更差量的**单一定义点**：编辑缓冲 → 富文本文档的增量镜像
 *          （xte_mirrorEditorToDoc）与逐行对齐调和
 *          （xte_lineAlignsReconcile）共用同一前缀/后缀口径。后缀不与
 *          前缀重叠；前缀回退到字符 lead byte、后缀前移到 lead byte（避免
 *          把多字节字符劈成两半）。
 * @param oldText 旧文本（NULL 视同 ""）。
 * @param oldLen 旧文本字节长。
 * @param newText 新文本（NULL 视同 ""）。
 * @param newLen 新文本字节长。
 * @param pre 输出共同前缀字节数；可为 NULL。
 * @param suf 输出共同后缀字节数（不与前缀重叠）；可为 NULL。
 * @return 无返回值。
 */
static void xte_diffCommonBounds(const char* oldText, size_t oldLen,
                                 const char* newText, size_t newLen,
                                 size_t* pre, size_t* suf)
{
    size_t p = 0;
    size_t s = 0;
    if (!oldText) oldText = "";
    if (!newText) newText = "";
    /* 共同前缀。 */
    while (p < oldLen && p < newLen && newText[p] == oldText[p]) ++p;
    /* 共同后缀（不与前缀重叠）。 */
    while (s < oldLen - p && s < newLen - p &&
           newText[newLen - 1 - s] == oldText[oldLen - 1 - s])
        ++s;
    /* 边界对齐字符起点：前缀回退到 lead byte；后缀前移到 lead byte。 */
    while (p > 0 && xte_isUtf8Continuation((unsigned char)newText[p])) --p;
    while (s < oldLen - p && s < newLen - p &&
           xte_isUtf8Continuation((unsigned char)newText[newLen - s]))
        ++s;
    if (pre) *pre = p;
    if (suf) *suf = s;
}

/** @brief 文本里的块分隔符个数（'\n' / '\r' / U+2029；口径同
 *         XTextDocument_insertTextAtFmt 的拆块判定）。 */
static int xte_countSeparators(const char* s, size_t len)
{
    int n = 0;
    size_t i = 0;
    if (!s) return 0;
    while (i < len) {
        if (s[i] == '\n' || s[i] == '\r') {
            ++n;
            if (s[i] == '\r' && i + 1 < len && s[i + 1] == '\n') ++i;
        } else if ((unsigned char)s[i] == 0xE2u && i + 2 < len &&
                   (unsigned char)s[i + 1] == 0x80u &&
                   (unsigned char)s[i + 2] == 0xA9u) {
            ++n;
            i += 2;
        }
        ++i;
    }
    return n;
}

/** @brief 编辑缓冲文本变更后的逐行对齐调和（行粒度差量）。
 * @details 求前后文本的共同前缀/后缀（与 xte_mirrorEditorToDoc 同款差量
 *          口径），再把字节差量折算成"行"：
 *          - 行数增加（键入回车/粘贴多行）：新行**继承原行对齐**（Qt 块
 *            拆分深拷贝块格式，XTextDocument.c xtd_blockSplitAt 同口径）。
 *            插入点行号优先用光标位置反推（afterPos - added）：文本差量对
 *            "行尾回车"与"行首回车"是同一种结果，只有光标落点能区分二者
 *            ⇒ 前者继承上一行、后者继承被拆行；
 *          - 行数减少（退格并行/删除选区）：被删行从数组移除，幸存行保留
 *            自身对齐（Qt 并块保留删除起点块的格式）；
 *          - 行数不变（行内编辑）：数组不动。
 *          最后把数组长度对齐到新文本行数（增长补 0=未设）并记新基线。
 * @param self 目标控件；不得为 NULL。
 * @return 无返回值。
 */
static void xte_lineAlignsReconcile(XTextEdit* self)
{
    char* now;
    const char* nowText;
    const char* prev;
    size_t oldLen;
    size_t newLen;
    size_t pre = 0;
    size_t suf = 0;
    int oldCount;
    int newCount;
    int delta;
    int i;
    if (!self || !self->m_editor) return;
    prev = self->m_lineAlignText ? XString_toUtf8(self->m_lineAlignText)
                                 : NULL;
    if (!prev) prev = "";
    now = XPlainTextEdit_toPlainText(self->m_editor);
    /* now 理论上恒非 NULL（空文档返回堆上 ""）；仍按 "" 兜底——分配失败
       时不能提前返回：否则"清空"这一步不更新基线，下一次键入的行号会按
       旧文本算错。 */
    nowText = now ? now : "";
    oldLen = XStrlen(prev);
    newLen = XStrlen(nowText);
    /* 共同前缀 / 后缀（与 xte_mirrorEditorToDoc 同一求差点
       xte_diffCommonBounds；UTF-8 续字节 0x80..0xBF 不可能是 '\n'，行号
       统计不受边界回退影响）。 */
    xte_diffCommonBounds(prev, oldLen, nowText, newLen, &pre, &suf);
    oldCount = xte_textLineCount(prev);
    newCount = xte_textLineCount(nowText);
    delta = newCount - oldCount;
    if (!xte_lineAlignsResize(self, oldCount, 0)) {
        if (now) XFree_System(now);
        return;
    }
    if (delta > 0) {
        size_t removed = oldLen - pre - suf;
        size_t added = newLen - pre - suf;
        int src;
        int value;
        if (removed == 0 && self->m_editor->m_control &&
            added >= (size_t)delta) {
            int after = 0;
            int anchor = 0;
            int p;
            XTextControl_textCursor(self->m_editor->m_control, &after,
                                    &anchor);
            p = after - (int)added;
            if (p < 0) p = 0;
            if ((size_t)p > oldLen) p = (int)oldLen;
            src = xte_textLineOfPos(prev, p);
        } else {
            src = xte_textLineOfPos(prev, (int)pre);
        }
        if (src < 0) src = 0;
        if (src > oldCount - 1) src = oldCount - 1;
        value = xte_lineAlignRaw(self, src);
        for (i = 0; i < delta; ++i)
            XVector_insert_2(self->m_lineAligns, src + 1 + i, &value);
    } else if (delta < 0) {
        int at = xte_textLineOfPos(prev, (int)pre);
        int start;
        int removeN = -delta;
        if (at < 0) at = 0;
        if (at > oldCount - 1) at = oldCount - 1;
        start = at + 1;
        if (start > oldCount) start = oldCount;
        if (removeN > oldCount - start) removeN = oldCount - start;
        if (removeN > 0)
            XVector_remove_base(self->m_lineAligns, start, removeN);
    }
    xte_lineAlignsResize(self, newCount, 0);
    if (self->m_lineAlignText)
        XString_assign_utf8(self->m_lineAlignText, nowText);
    if (now) XFree_System(now);
}

/** @brief 编辑缓冲 → 富文本文档的增量镜像（自动项目符号模式的同步通道）。
 * @details 以「共同前缀 + 共同后缀」求差量区间（removed/added），
 *          再对文档做 removeRange + insertTextAtFmt。文档侧的拆块会
 *          **继承原块的列表标志**（XTextDocument.c xtd_blockSplitAt：
 *          isListItem/isOrdered/listFresh/列表三属性逐项深拷）⇒ 列表项
 *          在键入与回车续行中不丢。
 *          差量边界对齐到 UTF-8 字符起点（避免把一个字符劈成两半）。
 * @param self 目标控件；不得为 NULL。
 * @return 无返回值。
 */
static void xte_mirrorEditorToDoc(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    char* ed = NULL;
    char* dc = NULL;
    char* buf = NULL;
    size_t edLen = 0;
    size_t dcLen = 0;
    size_t pre = 0;
    size_t suf = 0;
    int from = 0;
    int removed = 0;
    int added = 0;
    int biBefore = 0;
    XTDCharFormat fmt;
    if (!self || !self->m_editor || !self->m_textDoc) return;
    doc = self->m_textDoc;
    ed = XPlainTextEdit_toPlainText(self->m_editor);
    dc = XTextDocument_toPlainText(doc);
    if (!ed || !dc) {
        if (ed) XFree_System(ed);
        if (dc) XFree_System(dc);
        return;
    }
    edLen = XStrlen(ed);
    dcLen = XStrlen(dc);
    /* 共同前缀/后缀 + 字符边界回退（旧文本 = 文档、新文本 = 编辑缓冲；
       与逐行对齐调和共用 xte_diffCommonBounds 单一定义点）。 */
    xte_diffCommonBounds(dc, dcLen, ed, edLen, &pre, &suf);
    from = (int)pre;
    removed = (int)(dcLen - pre - suf);
    added = (int)(edLen - pre - suf);
    /* 变更前的块号（续行块的新建位置锚点）。 */
    biBefore = xte_blockIndexAt(doc, from);
    if (removed > 0) XTextDocument_removeRange(doc, from, removed);
    if (added > 0) {
        buf = (char*)XMalloc_System((size_t)added + 1);
        if (buf) {
            XMemcpy(buf, ed + pre, (size_t)added);
            buf[added] = '\0';
            /* 插入文本携带当前字符格式（与 XTextEdit_insertPlainText 同款：
             * 壳层「当前字符格式」= 粗体/斜体/下划线三位）。 */
            XMemset(&fmt, 0, sizeof(fmt)); /* 栈上格式先清零（属性入口防呆）。 */
            if (self->m_fontWeight > (uint16_t)XFont_Medium) fmt.bold = 1;
            if (self->m_italic) fmt.italic = 1;
            if (self->m_underline) fmt.underline = 1;
            XTextDocument_insertTextAtFmt(doc, from, buf, &fmt);
            XFree_System(buf);
        }
    }
    /* [B21] 续行块的 listFresh 清零：拆块继承「本层新列表首项」标记
     *       （XTextDocument.c xtd_blockSplitAt 深拷 listFresh），而续行
     *       **不是**新列表——不 清则渲染层每续一行都把序号拉回起点
     *       （xte_walkRich：blk->listFresh ⇒ listCount[lvl-1]=0），
     *       列表项序号不递增（Qt 6.8 探针：列表项数 1→2→3 递增）。
     *       只处理本次变更新建的块（新建块数 = 插入文本里的分隔符数，
     *       XTextDocument_insertTextAtFmt 每遇一个分隔符拆一次块）。 */
    if (added > 0 && xte_autoBulletOn(self)) {
        int sep = xte_countSeparators(ed + pre, (size_t)added);
        int style = XTextDocument_blockListStyle(doc, biBefore);
        int start = XTextDocument_blockListStart(doc, biBefore);
        char suffix = XTextDocument_blockListSuffix(doc, biBefore);
        int i;
        if (sep > 0 && doc->m_blocks[biBefore].listStyleCode != 0) {
            for (i = 1; i <= sep; ++i) {
                int bi2 = biBefore + i;
                if (bi2 >= doc->m_blockCount) break;
                if (!doc->m_blocks[bi2].isListItem) break;
                XTextDocument_setBlockListFormat(doc, bi2, style, start,
                                                 suffix, false);
            }
        }
    }
    XFree_System(ed);
    XFree_System(dc);
#else
    (void)self;
#endif
}

/** @brief 自动项目符号：特性是否可用（坐标可映射 + 模式开启）。
 * @details 自动项目符号的列表状态落在**富文本文档**的块属性上，而编辑
 *          缓冲是纯文本子控件 ⇒ 只有「文档与编辑缓冲同文」时，编辑缓冲
 *          的光标位置才能直接当作文档位置用（复核 P2：不同文时把缓冲
 *          光标位当文档绝对位置换算，会把列表标记落到用户光标之外的块，
 *          且被吞掉的按键在两边都不留 ⇒ 净效果为零）。
 *          同文判定与「增量镜像」共用 m_autoBulletDocSync 位。
 *          若文档**只是编辑缓冲的过期镜像**（m_docRichSource==0，即它
 *          已是既有懒重建的对象），此处按既有口径重建一次（与
 *          xte_ensureDocText 的懒重建同款：导出/预览的可观察结果逐字节
 *          相同），使其与缓冲同文 ⇒ 特性可用；**文档是富真源**（m_docRichSource
 *          ==1，如 setHtml/setMarkdown 写入）时**绝不重建** ⇒ 富结构保留，
 *          特性停用（键入的字符照常进正文，不被吞掉）。
 * @param self 目标控件；不得为 NULL。
 * @return true=特性可用（坐标可映射）；false=停用（交默认路径）。
 */
static bool xte_autoBulletReady(XTextEdit* self)
{
    if (!self) return false;
    if (!xte_autoBulletOn(self)) return false;
    if (self->m_autoBulletDocSync) {
        /* 文档与缓冲同文 ⇒ 文档是内容真源（富结构在文档侧、缓冲侧是纯
         * 文本降级）⇒ 置富源位，避免 toHtml/toMarkdown 走「按缓冲重建」
         * 口径把列表项等富结构抹掉（XTextEdit_toHtml:3030 的重建闸）。 */
        self->m_docRichSource = 1;
        return true;
    }
#if XTEXTDOCUMENT_ON
    if (!self->m_docRichSource && self->m_textDoc && self->m_editor) {
        /* 过期镜像 ⇒ 按既有口径重建（不伤富结构：此时文档本就是缓冲的
         * 过期副本，既有懒重建会在下一次 toHtml/toMarkdown 时做同样的事）。 */
        xte_syncDocFromEditor(self);
        self->m_docRichSource = 1;
        return self->m_autoBulletDocSync;
    }
#endif
    return false;
}

/** @brief 自动项目符号：块首键入 '-'/'*' ⇒ 建列表项（Qt 6.8 触发点）。
 * @details 对标 qtextedit.cpp:1390-1405 的四个前置条件：
 *          ① 光标在块首（本层取「块内偏移 == 0」）；
 *          ② autoFormatting 含 AutoBulletList；
 *          ③ 本次键入是单个 '-' 或 '*'（本框架键模型：可打印 ASCII 的
 *             键值即字符码位，见 XTextControl 的 isAcceptableInput 分支）；
 *          ④ 当前块不在列表里。
 *          命中后：键入字符被吞掉（不进正文），当前块转为**无序实心圆点**
 *          列表项，列表缩进 = 1（Qt：列表缩进 = 块缩进 + 1、块缩进归零；
 *          本框架块缩进由 indentLevel 承载，列表项层级 1 起）。
 * @param self 目标控件；不得为 NULL。
 * @param ke 键盘事件；不得为 NULL。
 * @return true=已建列表项（调用方吃掉事件）；false=不处理。
 */
static bool xte_autoBulletTrigger(XTextEdit* self, XKeyEvent* ke)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XTextControl* ctl;
    int key;
    int mods;
    int pos = 0;
    int anchor = 0;
    int bi = -1;
    int off = 0;
    if (!self || !ke) return false;
    doc = self->m_textDoc;
    if (!doc || !self->m_editor || !self->m_editor->m_control) return false;
    /* 坐标守卫（复核 P2）：编辑缓冲光标位只有在「文档与缓冲同文」时才是
     * 文档绝对位置；不同文时不得换算（否则列表标记落到别的块）。 */
    if (!self->m_autoBulletDocSync) return false;
    key = (int)ke->m_key;
    mods = (int)ke->m_modifiers;
    /* ③ 单字符 '-'/'*'（Qt：text.size()==1 && (text[0]=='-'||text[0]=='*')）。 */
    if (key != '-' && key != '*') return false;
    /* 带 Ctrl/Meta/Alt 的组合键不是正文输入（Qt 的 isAcceptableInput 口径）。 */
    if (mods & ((int)XKeyboardModifier_ControlModifier |
                (int)XKeyboardModifier_MetaModifier |
                (int)XKeyboardModifier_AltModifier)) {
        return false;
    }
    ctl = self->m_editor->m_control;
    XTextControl_textCursor(ctl, &pos, &anchor);
    xte_docLocate(doc, pos, &bi, &off);
    if (bi < 0 || bi >= doc->m_blockCount) return false;
    /* ① 光标在块首。 */
    if (off != 0) return false;
    /* ④ 当前块不在列表里（Qt：!cursor.currentList()）。 */
    if (doc->m_blocks[bi].isListItem) return false;
    /* 建列表项：ListDisc + 起始序号 1 + '.' 后缀 + 本层新列表首项。
     * 列表缩进层级 = 1（Qt：listFmt.setIndent(blockFmt.indent() + 1)）。 */
    XTextDocument_setBlockListFormat(doc, bi, (int)XTDListStyle_Disc, 1, '.',
                                     true);
    XTextDocument_setBlockListItem(doc, bi, true, false);
    XTextDocument_setBlockIndentLevel(doc, bi, 1);
    /* [B2 2026-12-12] 只改块格式、未改编辑缓冲文本 ⇒ 控制器的折行宽/
       缩进缓存须按新块状态重排（编辑态项目符号标记与正文左缩进同拍
       可见；Qt QTextEdit 编辑态即按文档排版显示）。 */
    if (self->m_editor && self->m_editor->m_control)
        XTextControl_blockVisualChanged(self->m_editor->m_control);
    return true;
#else
    (void)self;
    (void)ke;
    return false;
#endif
}

/** @brief 自动项目符号：回车 —— 列表项续行 / 空列表项结束列表。
 * @details 对标 qwidgettextcontrol.cpp:3194-3241 insertParagraphSeparator：
 *          - 列表项且**非空** ⇒ 续行：交默认路径（编辑缓冲插入 '\n'，
 *            增量镜像拆块 ⇒ 新块继承列表格式 ⇒ 同一列表的新项）。
 *          - 列表项且**为空** ⇒ 结束列表：块格式复位（清列表位），
 *            且**不插入新块**（Qt：空块复位块格式，格式变化则不插新块）。
 * @param self 目标控件；不得为 NULL。
 * @return true=已处理且事件应被吃掉（空列表项结束列表）；false=交默认路径。
 */
static bool xte_autoBulletEnter(XTextEdit* self)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XTextControl* ctl;
    int pos = 0;
    int anchor = 0;
    int bi = -1;
    int off = 0;
    if (!self) return false;
    doc = self->m_textDoc;
    if (!doc || !self->m_editor || !self->m_editor->m_control) return false;
    /* 坐标守卫（复核 P2）：同文才可把缓冲光标位当文档位置用。 */
    if (!self->m_autoBulletDocSync) return false;
    ctl = self->m_editor->m_control;
    XTextControl_textCursor(ctl, &pos, &anchor);
    xte_docLocate(doc, pos, &bi, &off);
    if (bi < 0 || bi >= doc->m_blockCount) return false;
    if (!doc->m_blocks[bi].isListItem) return false; /* 非列表项：默认路径。 */
    if (xte_blockTextLen(&doc->m_blocks[bi]) > 0) return false; /* 非空：续行。 */
    /* 空列表项 ⇒ 结束列表：清列表位（setBlockListItem 内部连带清空
     * 列表格式三属性），该块退回普通段落；不插入新块（Qt 同口径）。 */
    XTextDocument_setBlockListItem(doc, bi, false, false);
    XTextDocument_setBlockIndentLevel(doc, bi, 0);
    /* [B2 2026-12-12] 结束列表只改块格式（不插块）⇒ 编辑态缩进/标记
       缓存同步失效（标记消失、缩进归零与 Qt 排版同拍）。 */
    if (self->m_editor && self->m_editor->m_control)
        XTextControl_blockVisualChanged(self->m_editor->m_control);
    return true;
#else
    (void)self;
    return false;
#endif
}

/**
 * @brief 光标本在表格单元格内时按 Qt QTextCursor::NextCell/PreviousCell
 *        移动一格（qtextcursor.cpp:558-597 的 Tab 接线）。
 * @details Qt 6.8 的 QTextEdit 并未把 Tab 接格间导航（qwidgettextcontrol.cpp
 *          的 gotoNextTableCell 是死代码 :339-356；Tab 走 isAcceptableInput
 *          ⇒ 插入 '\t'）。本层按任务书「单元格间 Tab/Shift+Tab 移动」接线，
 *          移动原语与 Qt 的 QTextCursor::NextCell 逐条同口径：落点=目标格
 *          firstPosition，行尾折下一行首格、行首折上一行末格，边界不动。
 * @return true=已导航（调用方吃掉事件）；false=不处理（维持原 Tab 行为）。
 */
static bool xte_tableTabNavigate(XTextEdit* self, bool backward)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XTextControl* ctl;
    XTextCursor cur;
    int pos = 0;
    int anchor = 0;
    int bi = 0;
    int off = 0;
    int tIndex;
    int row = -1;
    int col = -1;
    int newPos;
    const char* lineText;
    if (!self || !self->m_editor || !self->m_textDoc) return false;
    if (self->m_richPreview) return false; /* 预览态无编辑光标。 */
    /* tabChangesFocus=true 时 Tab 归焦点遍历（Qt QTextEdit::focusNextPrevChild
     * 口径，qtextedit.cpp:1708-1712），不做格间导航；只读编辑器同理。 */
    if (self->m_editor->m_readOnly || self->m_editor->m_tabChangesFocus)
        return false;
    doc = self->m_textDoc;
    /* [复习 ⑧] 新鲜度总闸：编辑缓冲是纯文本镜像，普通键入不刷新 m_textDoc
     * （xte_fwdTextChanged 只清 m_docRichSource）——两边全文必须逐字节相等
     * 才能用同一坐标算格位；否则宁可 no-op（维持编辑器原 Tab 行为），不得
     * 按过期文档把光标跳到错误格。 */
    {
        char* docPlain = XTextDocument_toPlainText(doc);
        char* edPlain = XPlainTextEdit_toPlainText(self->m_editor);
        bool same = (docPlain != NULL && edPlain != NULL &&
                     XStrcmp(docPlain, edPlain) == 0);
        if (docPlain) XFree_System(docPlain);
        if (edPlain) XFree_System(edPlain);
        if (!same) return false;
    }
    ctl = self->m_editor->m_control;
    if (!ctl) return false;
    XTextControl_textCursor(ctl, &pos, &anchor);
    if (pos < 0) return false;
    xte_docLocate(doc, pos, &bi, &off);
    if (bi < 0 || bi >= doc->m_blockCount) return false;
    if (!doc->m_blocks[bi].isTable) return false;
    tIndex = XTextDocument_tableAtBlock(doc, bi, &row, &col);
    if (tIndex < 0) return false;
    /* 行文本一致性（全文相等时恒真；保留为廉价防御）。 */
    lineText = xte_editorLineAt(self->m_editor, bi);
    if (!xte_blockTextMatchesLine(&doc->m_blocks[bi], lineText)) return false;
    if (off > xte_blockTextLen(&doc->m_blocks[bi])) return false;
    cur = XTextCursor_make(doc);
    if (XTextCursor_isNull(&cur)) return false;
    XTextCursor_setPosition(&cur, pos, (int)XTextCursorMode_MoveAnchor);
    if (!XTextCursor_movePosition(
            &cur,
            backward ? (int)XTextCursorMove_PreviousCell
                     : (int)XTextCursorMove_NextCell,
            (int)XTextCursorMode_MoveAnchor, 1)) {
        XTextCursor_deinit(&cur);
        return false;
    }
    newPos = XTextCursor_position(&cur);
    XTextCursor_deinit(&cur);
    if (newPos == pos) return false;
    /* 编辑器光标与文档活动光标同步落目标格首（Qt 只有一个光标）。 */
    XTextControl_setTextCursor(ctl, newPos, newPos, false);
    XTextDocument_setCursorPosition(doc, newPos);
    return true;
#else
    (void)self;
    (void)backward;
    return false;
#endif
}

/** @brief [B3/B21] 内嵌编辑器事件过滤器：Tab/Shift+Tab ⇒ 单元格导航；
 *         AutoBulletList ⇒ 块首 '-'/'*' 建列表项、空列表项回车结束列表。
 *  @note [B21] 自动项目符号分支只在 autoFormatting 含 AutoBulletList
 *         时生效；未开启时逐字节沿用改前路径（其余事件一律放行）。 */
static bool VX_textEdit_eventFilter(XObject* self, XObject* watched,
                                    XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    XKeyEvent* ke;
    int mods;
    bool backward;
    if (!te || !watched || !event) return false;
    if (XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return false;
    ke = (XKeyEvent*)event;
    /* [B21] 自动项目符号（Qt 6.8 qtextedit.cpp:1390-1405 建列表；
     *       qwidgettextcontrol.cpp:1280-1282 → insertParagraphSeparator
     *       :3194-3241 空块复位块格式⇒结束列表）。
     * 【2026-11-20 复核 P2 根修】分支闸由 xte_autoBulletOn 改为
     *   xte_autoBulletReady（额外要求「文档与编辑缓冲同文」）：不同文时
     *   键入的 '-' 照常进正文（不被吞掉 ⇒ 按键不净丢失），文档块也不被
     *   误标（缓冲坐标与文档坐标不一一对应）。 */
    if (xte_autoBulletReady(te)) {
        if (xte_autoBulletTrigger(te, ke)) {
            XEvent_accept(event);
            if (te->m_editor) XWidget_update((XWidget*)te->m_editor);
            return true;
        }
        if ((ke->m_key == (int)XKey_Return || ke->m_key == (int)XKey_Enter) &&
            xte_autoBulletEnter(te)) {
            XEvent_accept(event);
            if (te->m_editor) XWidget_update((XWidget*)te->m_editor);
            return true;
        }
    }
    if (ke->m_key != (int)XKey_Tab && ke->m_key != (int)XKey_Backtab)
        return false;
    mods = (int)ke->m_modifiers &
           ~((int)XKeyboardModifier_ShiftModifier |
             (int)XKeyboardModifier_KeypadModifier);
    if (mods != 0) return false;
    backward = (ke->m_key == (int)XKey_Backtab) ||
               (((int)ke->m_modifiers &
                 (int)XKeyboardModifier_ShiftModifier) != 0);
    if (!xte_tableTabNavigate(te, backward)) return false;
    XEvent_accept(event);
    if (te->m_editor) XWidget_update((XWidget*)te->m_editor);
    return true;
}

/** @brief 读取内嵌编辑器垂直滚动条取值（像素口径，同 cursorRect）。
 * @param editor 内嵌编辑器指针；可为 NULL。
 * @return 垂直滚动取值；滚动条缺失返回 0。
 */
static int xte_editorScrollY(const XPlainTextEdit* editor)
{
    XScrollBar* vsb;
    if (!editor) return 0;
    vsb = XAbstractScrollArea_verticalScrollBar(
        (const XAbstractScrollArea*)editor);
    return vsb ? XScrollBar_value(vsb) : 0;
}

XPoint XTextEdit_cursorForPosition(const XTextEdit* self, const XPoint* pos)
{
    XPoint pt;
    const XPlainTextEdit* editor;
    const char* line;
    XFont font;
    int scroll;
    int lineCount;
    int lineIdx;
    int relX;
    int off;
    pt.x = 0;
    pt.y = 0;
    if (!self || !pos) return pt;
    editor = self->m_editor;
    if (!editor) return pt;
    lineCount = XPlainTextEdit_blockCount(editor);
    if (lineCount <= 0) return pt;
    /* Y 反查：与 cursorRect 的 y = 行号*行高 - 滚动取值 同口径求逆。 */
    scroll = xte_editorScrollY(editor);
    lineIdx = (pos->y + scroll) / XTE_LINE_HEIGHT;
    if (lineIdx < 0) lineIdx = 0;
    if (lineIdx > lineCount - 1) lineIdx = lineCount - 1;
    line = xte_editorLineAt(editor, lineIdx);
    /* X 反查：减去行左留白后逐字符累加宽度（字节偏移口径），定位
     * 光标列；与 setTextCursor 的钳位规则一致可往返配合。 */
    font = XWidget_fontMetrics((const XWidget*)editor);
    relX = pos->x - XTE_LEFT_MARGIN;
    off = 0;
    while (line[off] != '\0' && relX > 0) {
        int adv = xte_utf8CharLen((unsigned char)line[off]);
        int w = XPainter_textWidthRange(&font, line, off, off + adv);
        if (relX < w) break;
        relX -= w;
        off += adv;
    }
    pt.x = lineIdx; /* x 分量承载行号（0 起）。 */
    pt.y = off;     /* y 分量承载列（行内 UTF-8 字节偏移）。 */
    return pt;
}

void XTextEdit_insertPlainText(XTextEdit* self, const char* text)
{
    if (!self || !self->m_editor || !text) return;
    /* 编辑缓冲变化：预览态退出回编辑态（编辑保持纯文本语义）。 */
    xte_exitPreview(self);
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        XTDCharFormat fmt;
        int start = 0;
        int end = 0;
        int insertPos = 0;
        int pos = 0;
        int anchor = 0;
        bool hasSel;
        /* 对标 Qt（qtextedit.cpp:2341-2345 → qwidgettextcontrol.cpp:
         * 3102-3105 → QTextCursor::insertText(text) 无格式重载，
         * qtextcursor.cpp:1385-1390 取 cursor.charFormat() 全量）：插入
         * 文本携带**当前字符格式**。X 壳层「当前字符格式」承载 =
         * 粗体/斜体/下划线三位（xte_applyFontAttrs 下发内嵌控制器的
         * 同一位集）；不解析标记（纯文本入口）。 */
        XMemset(&fmt, 0, sizeof(fmt)); /* 栈上格式先清零（属性入口防呆）。 */
        if (self->m_fontWeight > (uint16_t)XFont_Medium) fmt.bold = 1;
        if (self->m_italic) fmt.italic = 1;
        if (self->m_underline) fmt.underline = 1;
        /* 族/字号也属 currentCharFormat（Qt qtextedit.cpp:860-881 无选区
           setFontFamily/setFontPointSize merge 进 cursor.charFormat，
           insertText 取全量，qtextcursor.cpp:1385-1390/1916-1929）：
           插入片段必须带上，否则导出/预览/Markdown 丢族与字号。
           fmt 由 insertTextAtFmt 深拷贝，这里借壳字段即可。 */
        if (self->m_fontFamily) fmt.fontFamily = self->m_fontFamily;
        if (self->m_fontPointSize > 0.0)
            fmt.fontPointSize = (uint16_t)(self->m_fontPointSize + 0.5);
        /* 文档镜像新鲜化：编辑缓冲键入只清 m_docRichSource，位置映射前
         * 保证文档 == 编辑器文本（xte_mergeSelectionCharFormat 同款）。 */
        if (!xte_ensureDocText(self)) {
            /* 文档不可用的极端兜底：按旧纯文本口径（重建丢格式）。 */
            XPlainTextEdit_insertPlainText(self->m_editor, text);
            xte_syncDocFromEditor(self);
            XWidget_update((XWidget*)self);
            return;
        }
        /* 插入点（文档位置口径 = 编辑器字节偏移口径）：有选区时 Qt 的
         * cursor.insertText 先删选区、插入点在选区头；无选区取光标位。 */
        hasSel = xte_editorSelection(self, &start, &end);
        if (hasSel) {
            insertPos = start;
        } else {
            XTextControl_textCursor(self->m_editor->m_control, &pos, &anchor);
            insertPos = pos;
        }
        /* 编辑器侧插入（自带删选区 + 光标推进 + textChanged 转发——
           转发清 m_docRichSource 与格式撤销栈，见 xte_fwdTextChanged）。
           [B21] 插入期间关掉增量镜像：本函数下方显式把同一处变更写进
           文档，若镜像也搬一次会重复插入。 */
        {
            bool sync = self->m_autoBulletDocSync;
            self->m_autoBulletDocSync = false;
            XPlainTextEdit_insertPlainText(self->m_editor, text);
            self->m_autoBulletDocSync = sync;
        }
        /* 文档镜像同账：删选区区间 + 带格式插入。beginEditBlock 包裹成
         * 单撤销步（Qt cursor.insertText 删选区+插入一步的文档侧等价）；
         * fmt 是借用（XTextDocument_insertTextAtFmt 内部深拷贝）。落定后
         * 恢复文档真源位（带格式片段不再按纯文本重建）。 */
        XTextDocument_beginEditBlock(self->m_textDoc);
        if (hasSel)
            XTextDocument_removeRange(self->m_textDoc, start, end - start);
        XTextDocument_insertTextAtFmt(self->m_textDoc, insertPos, text, &fmt);
        XTextDocument_endEditBlock(self->m_textDoc);
        self->m_docRichSource = 1;
        XWidget_update((XWidget*)self);
        return;
    }
#endif
    /* 无富文本文档（XTEXTDOCUMENT_ON 关）平铺降级：编辑器插入（支持
     * \n 跨行）后文档纯文本口径同步并请求重绘（既有口径）。 */
    XPlainTextEdit_insertPlainText(self->m_editor, text);
    xte_syncDocFromEditor(self);
    XWidget_update((XWidget*)self);
}

#if XTEXTDOCUMENT_ON
/** @brief [B17] 段属性整值拷贝（片段块 → 目标文档块；对标 Qt
 *         QTextCopyHelper 的块格式随分隔符携带，qtextdocumentfragment.cpp
 *         :97-104 的 `blockIdx = convertFormatIndex(nextBlock.blockFormat())`）。
 * @details 直写 m_blocks 字段而不走 setBlock* setter：那些 setter 各自
 *          压撤销快照（XTextDocument.c:2769-2788 setBlockAlignment 的
 *          xtd_editBeforeChange / setBlockHeadingLevel 的 xtd_saveSnapshot），
 *          会破坏合并编辑块「一步撤销」的账；文档撤销本就只回放纯文本
 *          （xtd_restoreSnapshot 注「格式不回放」），段属性不进快照。
 * @param doc 目标文档；不为 NULL。
 * @param dstIdx 目标块下标（越界忽略）。
 * @param src 源块（借用，只读）。
 * @return 无返回值。
 */
static void xte_copyBlockProps(XTextDocument* doc, int dstIdx,
                               const XTDBlock* src)
{
    XTDBlock* db;
    if (!doc || !doc->m_blocks || !src) return;
    if (dstIdx < 0 || dstIdx >= doc->m_blockCount) return;
    db = &doc->m_blocks[dstIdx];
    db->alignment = src->alignment;
    db->indentLevel = src->indentLevel;
    db->headingLevel = src->headingLevel;
    db->isListItem = src->isListItem;
    db->isOrdered = src->isOrdered;
    db->listFresh = src->listFresh;
    db->listStyleCode = src->listStyleCode;
    db->listStartSet = src->listStartSet;
    db->listSuffixParen = src->listSuffixParen;
    db->listStart = src->listStart;
}

/** @brief [B17] 片段文档某块所属的表格下标（非单元格块返回 -1）。
 *  @details 片段文档的表格容器与块镜像位同源（xtd_parseHtml 写入），
 *           本函数遍历容器找 `cells[c].blockIndex == blockIndex` 命中者
 *           （片段表 ≤ XTD_MAX_BLOCKS 格，代价可忽略）。 */
static int xte_fragTableAtBlock(const XTextDocument* tmp, int blockIndex,
                                int* rowOut, int* colOut)
{
    int t;
    if (rowOut) *rowOut = -1;
    if (colOut) *colOut = -1;
    if (!tmp || !tmp->m_tables || blockIndex < 0) return -1;
    for (t = 0; t < tmp->m_tableCount; ++t) {
        const XTDTable* tb = &tmp->m_tables[t];
        int n;
        int c;
        if (!tb->cells) continue;
        n = tb->rows * tb->columns;
        for (c = 0; c < n; ++c) {
            if (tb->cells[c].blockIndex == blockIndex) {
                if (rowOut) *rowOut = c / tb->columns;
                if (colOut) *colOut = c % tb->columns;
                return t;
            }
        }
    }
    return -1;
}

/** @brief [SP-04b] 片段文档的资源提供者：委托给目标文档的 resource（对齐
 *         Qt `QTextDocumentFragment::fromHtml(html, resourceProvider)`）。
 *  @details Qt 的 fromHtml 第二参是 **resourceProvider**
 *           （qtextdocumentfragment.cpp:1284-1292：`QTextHtmlImporter(…,
 *           resourceProvider)`，解析期的 `doc->resource(ImageResource, src)`
 *           实际查的是 provider），而 `QTextEdit::insertHtml` 传的正是
 *           `document()`（qtextwidget 控制器的 cursor.document()）⇒
 *           **片段里的 `<img src>` 从目标文档的资源表取像素**。本层同构：
 *           临时片段文档装一个转发到目标文档的回调，图片片段解析期就能
 *           拿到像素（否则 `<img>` 退化成 alt 文本，复现实测）。
 *  @param userData 目标文档（XTextDocument*，借用）。
 *  @param type XTDResourceType。
 *  @param url 资源名。
 *  @return 目标文档资源（借用）；NULL=未命中。 */
static const void* xte_fragResourceFromTarget(void* userData, int type,
                                              const char* url)
{
    return XTextDocument_resource((const XTextDocument*)userData, type, url);
}

/** @brief [SP-04b] 把一个片段表格容器复制进目标文档（insertHtml 表格段）。
 *  @details Qt `QTextCopyHelper::copy` 的表格分支（qtextdocumentfragment.cpp:
 *           129-186）：`cursor.insertTable(rows, cols, fmt)` 建目标表 →
 *           逐格 `cell.firstPosition()` / `appendFragments(cellPos,
 *           cell.lastPosition())`。Qt 的 insertTable 在插入位先落
 *           QTextBeginningOfFrame 分隔符（qtexttable.cpp:300-330 的
 *           `createTable`：逐格 insertBlock + 末尾 EndOfFrame）⇒
 *           **每格各占一个块、插入位所在块被劈开、余文落在表尾块**
 *           （探针 probe5「T1x2 only @1 of AB」⇒ A / A / B / B）。
 *           本层直接复用既有 `XTextDocument_insertTableAt`（同一落盘
 *           形态：拆块 + count 个单元格块 + 尾随块；已被 setHtml/Markdown
 *           的表格用例锁住），再：
 *           ① 表格式：XTextDocument_setTableFormat（源容器真实值）；
 *           ② 单元格格式：XTextDocument_setTableCellFormat（纯值字段）；
 *           ③ 合并跨度：主格 rowSpan/colSpan>1 时 XTextDocument_mergeTableCells
 *              （Qt mergeCells，qtextdocumentfragment.cpp:1046-1049）；
 *           ④ 逐主格写片段内容（文本 insertTextAtFmt / 图片 insertImageAt），
 *              起点 = 该格承载块的文本起点（一格一块、格块初始为空）；
 *           ⑤ 表尾：`*insertPos` 指到表尾尾随块的文本起点——Qt 的
 *              EndOfFrame 后位置（探针「T+tail @1」⇒ 尾块 "tailB"：
 *              表后文本写在余文**之前**，本层同口径）。
 *  @param doc 目标文档。
 *  @param tmp 片段文档。
 *  @param tableIndex 源表格下标。
 *  @param insertPos 插入位（按引用推进；返回时为表尾尾随块文本起点；
 *         false 时保持原值——三条失败路径全部发生在任何写入之前）。
 *  @return true=表格已建并落内容；false=预算/位置不允许（调用方经
 *          xte_mergeFragmentTableAsText 降级为纯文本搬运，正文不丢）。
 */
static bool xte_mergeFragmentTable(XTextDocument* doc,
                                   const XTextDocument* tmp,
                                   int tableIndex, int* insertPos)
{
    const XTDTable* st;
    XTDTableFormat tf;
    int rows;
    int columns;
    int n;
    int r;
    int c;
    int ti;
    int lastCellBlock = -1;
    if (!doc || !tmp || !insertPos) return false;
    if (tableIndex < 0 || tableIndex >= tmp->m_tableCount) return false;
    st = &tmp->m_tables[tableIndex];
    if (!st->cells || st->rows <= 0 || st->columns <= 0) return false;
    rows = st->rows;
    columns = st->columns;
    n = rows * columns;
    if (n > XTD_MAX_BLOCKS) return false;
    ti = XTextDocument_insertTableAt(doc, *insertPos, rows, columns);
    if (ti < 0) return false; /* 块预算/位置非法（含目标位于表格内）。 */
    tf.border = st->border;
    tf.cellSpacing = st->cellSpacing;
    tf.cellPadding = st->cellPadding;
    tf.alignment = st->alignment;
    tf.headerRowCount = st->headerRowCount;
    tf.borderCollapse = st->borderCollapse;
    (void)XTextDocument_setTableFormat(doc, ti, &tf);
    /* 单元格格式（纯值字段；continued 槽由 mergeTableCells 归并时清掉）。 */
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < columns; ++c) {
            const XTDTableCell* sc = &st->cells[r * columns + c];
            if (sc->continued || sc->blockIndex < 0) continue;
            (void)XTextDocument_setTableCellFormat(doc, ti, r, c, &sc->fmt);
        }
    }
    /* 跨度归并（Qt mergeCells；row-major，覆盖格此时全空）。 */
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < columns; ++c) {
            const XTDTableCell* sc = &st->cells[r * columns + c];
            int rs;
            int cs;
            if (sc->continued || sc->blockIndex < 0) continue;
            rs = sc->rowSpan > 1 ? sc->rowSpan : 1;
            cs = sc->columnSpan > 1 ? sc->columnSpan : 1;
            if (rs > 1 || cs > 1)
                (void)XTextDocument_mergeTableCells(doc, ti, r, c, rs, cs);
        }
    }
    /* 逐主格写内容：格的承载块初始为空 ⇒ 起点 = 该块文本起点。 */
    for (r = 0; r < rows; ++r) {
        for (c = 0; c < columns; ++c) {
            const XTDTableCell* sc = &st->cells[r * columns + c];
            const XTDBlock* sblk;
            int fi;
            int bi;
            int base;
            int pos;
            if (sc->continued || sc->blockIndex < 0) continue;
            bi = XTextDocument_tableCellBlockIndex(doc, ti, r, c);
            if (bi < 0 || bi >= doc->m_blockCount) continue;
            if (bi > lastCellBlock) lastCellBlock = bi;
            base = 0;
            {
                int k;
                for (k = 0; k < bi; ++k)
                    base += xte_blockTextLen(&doc->m_blocks[k]) + 1;
            }
            pos = base;
            sblk = &tmp->m_blocks[sc->blockIndex];
            for (fi = 0; fi < sblk->fragmentCount; ++fi) {
                const XTDFragment* fg = &sblk->fragments[fi];
                const char* t = xte_fragTextSafe(fg);
                int len = (int)XStrlen(t);
                if (fg->image) {
                    const char* in = fg->imageName
                                         ? XString_toUtf8(fg->imageName) : NULL;
                    const char* alt = fg->imageAltText
                                          ? XString_toUtf8(fg->imageAltText)
                                          : NULL;
                    const char* title = fg->imageTitle
                                            ? XString_toUtf8(fg->imageTitle)
                                            : NULL;
                    (void)XTextDocument_insertImageAt(doc, pos, in, fg->image,
                                                      alt, title);
                    continue;
                }
                if (len <= 0) continue;
                XTextDocument_insertTextAtFmt(doc, pos, t, &fg->fmt);
                pos += len;
            }
        }
    }
    /* 表尾：指向尾随块文本起点（Qt EndOfFrame 之后的位置）。 */
    if (lastCellBlock >= 0 && lastCellBlock + 1 < doc->m_blockCount) {
        int k;
        int tailStart = 0;
        for (k = 0; k < lastCellBlock + 1; ++k)
            tailStart += xte_blockTextLen(&doc->m_blocks[k]) + 1;
        *insertPos = tailStart;
    }
    return true;
}

/** @brief [复核 2026-12-06] xte_mergeFragmentTable 失败路径的降级搬运：
 *         把片段表格各主格文本按纯文本写进目标文档（契约「正文不丢」）。
 *  @details xte_mergeFragmentTable 的 false 路径（源表超块预算防御闸 /
 *           目标块预算不足 / 插入位在目标表格内＝嵌套，本层一格一块不支持）
 *           全部发生在任何写入之前 ⇒ 文档原样。这里逐主格把格文本按位置
 *           写入（insertTextAtFmt，「纯文本」指不再落表结构；字符格式随
 *           片段照带，与既有合并路径同一写入口）。格间分界：优先落块分隔符
 *           （与片段纯文本的格间 '\n' 同账——插入位不在表格内时格各占一行，
 *           只在仍有后继主格时落，幽灵/空行不凭空多行）；模型拒绝拆块时
 *           （xtd_blockSplitAt 的 isTable 闸＝格内嵌套 / 块预算满）改落
 *           一个空格占位——同样占 1 个文档位置，与编辑器侧已落的格间
 *           '\n' 保持逐位对齐。图片片段照 insertImageAt 落盘（文档位置
 *           空间不占字节，同既有合并口径，insertPos 不推进）。
 *  @param doc 目标文档。
 *  @param tmp 片段文档。
 *  @param tableIndex 源表格下标。
 *  @param insertPos 插入位（按引用推进；返回时为已写内容之后）。
 *  @return true=至少处理过一个主格；false=容器非法（无可搬运内容）。
 */
static bool xte_mergeFragmentTableAsText(XTextDocument* doc,
                                         const XTextDocument* tmp,
                                         int tableIndex, int* insertPos)
{
    const XTDTable* st;
    int mainTotal = 0;
    int mainIdx = 0;
    int r;
    int c;
    if (!doc || !tmp || !insertPos) return false;
    if (tableIndex < 0 || tableIndex >= tmp->m_tableCount) return false;
    st = &tmp->m_tables[tableIndex];
    if (!st->cells || st->rows <= 0 || st->columns <= 0) return false;
    /* 主格计数（续格/空槽不占行——tmp 侧同账，片段纯文本无其行）。 */
    {
        int n = st->rows * st->columns;
        int i;
        for (i = 0; i < n; ++i) {
            const XTDTableCell* sc = &st->cells[i];
            if (!sc->continued && sc->blockIndex >= 0) ++mainTotal;
        }
    }
    for (r = 0; r < st->rows; ++r) {
        for (c = 0; c < st->columns; ++c) {
            const XTDTableCell* sc = &st->cells[r * st->columns + c];
            const XTDBlock* sblk;
            int fi;
            if (sc->continued || sc->blockIndex < 0) continue;
            sblk = &tmp->m_blocks[sc->blockIndex];
            for (fi = 0; fi < sblk->fragmentCount; ++fi) {
                const XTDFragment* fg = &sblk->fragments[fi];
                const char* t = xte_fragTextSafe(fg);
                int len = (int)XStrlen(t);
                if (fg->image) {
                    const char* in = fg->imageName
                                         ? XString_toUtf8(fg->imageName) : NULL;
                    const char* alt = fg->imageAltText
                                          ? XString_toUtf8(fg->imageAltText)
                                          : NULL;
                    const char* title = fg->imageTitle
                                            ? XString_toUtf8(fg->imageTitle)
                                            : NULL;
                    (void)XTextDocument_insertImageAt(doc, *insertPos, in,
                                                      fg->image, alt, title);
                    continue; /* 图片不占文档位置（同既有合并口径）。 */
                }
                if (len <= 0) continue;
                XTextDocument_insertTextAtFmt(doc, *insertPos, t, &fg->fmt);
                *insertPos += len;
            }
            ++mainIdx;
            /* 格间分界：仍有后继主格才落（最后一个主格后不落——行尾
             * '\n' 由片段纯文本自身的下一行/尾随补齐口径负责）。 */
            if (mainIdx < mainTotal) {
                if (XTextDocument_insertBlockAt(doc, *insertPos) > 0) {
                    *insertPos += 1;
                } else {
                    /* 拆块被拒（格内嵌套 / 块预算满）：空格占位，位置
                     * 空间仍与编辑器侧的格间 '\n' 逐位对齐。 */
                    XTextDocument_insertTextAtFmt(doc, *insertPos, " ", NULL);
                    *insertPos += 1;
                }
            }
        }
    }
    return mainTotal > 0;
}

/** @brief [B17/SP-04b] 片段文档块序列合并进目标文档插入位（insertHtml 的
 *         文档侧承载；对标 Qt QTextDocumentFragmentPrivate::insert →
 *         QTextCopyHelper::copy 的块边界插入，qtextdocumentfragment.cpp
 *         :25-115。本机 Qt 6.8.0 offscreen 探针 /tmp/probe_inserthtml.cpp
 *         与 /tmp/probe_h.cpp 同构取证；[SP-04b] 表格容器与图片片段另由
 *         /tmp/sp04b/probe*.cpp 取证）。
 * @details 语义（探针实测）：
 *          - 片段**首块文本并入插入点所在块**（只落行内格式，当前块的
 *            段属性不动——探针 B："Hello" 选 "el" 插 "<b>W</b>" ⇒
 *            "HWlo" 单块；探针 I："AB|光标" 插两段 ⇒ "Ax1"/"x2B"，
 *            后段文本与被劈出的余文同块）；
 *          - 片段块间边界在插入位落块分隔符（XTextDocument_insertBlockAt
 *            拆块），分隔符后的目标块整值携带源侧**下一块**的段属性
 *            （标题级/对齐/缩进/列表归属，xte_copyBlockProps）；
 *          - 插入位为文档 0 的特例（qtextdocumentfragment.cpp:81-90
 *            `pos == 0 && insertPos == 0`）：目标首块整值继承源首块段
 *            属性（探针 G/J：空文档插 "<h1>头</h1>"/列表 ⇒ 首块
 *            heading/list 生效）；
 *          - 分隔符插入失败（块数达 XTD_MAX_BLOCKS）时后续文本并入
 *            当前块（insertTextAt 的有界子集同口径）。
 *          **[SP-04b 2026-12-05] 表格与图片**：表格段交给
 *          xte_mergeFragmentTable（片段表容器 → 目标容器，含 continued/跨度
 *          重建）；图片片段走 XTextDocument_insertImageAt（Qt
 *          `cursor.insertImage` 写 ObjectReplacementCharacter，探针
 *          「x<img>y」⇒ "x\uFFFCy" 单块）。表格段**之前**若还有非表格
 *          块，块分隔符照常插（探针「AB|光标」插 p+table ⇒
 *          "Ax" / 表 / 尾块 "B"）。
 * @param doc 目标文档；不为 NULL（须有 m_blocks）。
 * @param tmp 片段文档（setHtml 解析产物；借用，只读）。
 * @param insertPos 插入起点（选区已删后的文档位置；越尾按文档内部
 *        钳位口径）。
 * @return 插入完成后的文档位置（片段尾，光标落点）。
 */
static int xte_mergeFragmentBlocks(XTextDocument* doc,
                                   const XTextDocument* tmp, int insertPos)
{
    int tmpCount;
    int bi;
    int fi;
    if (!doc || !doc->m_blocks || !tmp || !tmp->m_blocks) return insertPos;
    tmpCount = tmp->m_blockCount;
    if (tmpCount <= 0) return insertPos;
    /* [复核 2026-12-06] 段属性目标块号不再由 baseIdx + bi + 1 推导（该
     * 不变式要求「每个源块恰产出一个目标块」；稠密路径短行表的幽灵格让
     * 目标比 tmp 多块——insertTableAt 逐格建块、tmp 无该格块——表格段
     * 之后推导必错位），改为每次落分隔符后按插入后的**实际文档**反查
     * （拆出的右半块；见分隔符分支内的注）。 */
    if (insertPos == 0) {
        /* Qt 特例：目标首块整值继承源首块段属性（探针 G/J）。 */
        xte_copyBlockProps(doc, 0, &tmp->m_blocks[0]);
    }
    for (bi = 0; bi < tmpCount; ++bi) {
        const XTDBlock* sb = &tmp->m_blocks[bi];
        bool isTable = (sb->isTable != 0);
        bool tableIsNew = false;
        int tableIndex = -1;
        if (isTable) {
            int row = -1;
            int col = -1;
            tableIndex = xte_fragTableAtBlock(tmp, bi, &row, &col);
            if (tableIndex < 0) isTable = false; /* 容器查不到：按普通块搬。 */
            else if (bi == 0 || !tmp->m_blocks[bi - 1].isTable ||
                     xte_fragTableAtBlock(tmp, bi - 1, NULL, NULL) !=
                         tableIndex) {
                tableIsNew = true;
            }
        }
        if (isTable && tableIsNew) {
            /* 表格段起点：helper 逐格先落 BeginningOfFrame 等价分隔符
             * （XTextDocument_insertBlockAt）再写格内容 ⇒ 表格恒从自己的块
             * 开始（probe5「T1x2 only @1 of AB」⇒ A / A / B / B）。 */
            if (!xte_mergeFragmentTable(doc, tmp, tableIndex, &insertPos)) {
                /* [复核 2026-12-06] 兑现 helper 契约：false＝预算/位置不
                 * 允许（目标块预算不足 / 插入位在目标表格内＝嵌套；三条
                 * 路径全部发生在任何写入之前，文档原样）⇒ 调用方降级为
                 * 纯文本搬运，正文不丢。旧实现此处只留注释不搬运，同表
                 * 单元格块被下方 while 跳过 ⇒ 整表内容静默消失（光标在
                 * 表格内粘贴含表 HTML 即复现）。降级也可能无可搬内容
                 * （容器非法），同样继续搬后续块。 */
                (void)xte_mergeFragmentTableAsText(doc, tmp, tableIndex,
                                                   &insertPos);
            }
            /* 跳过本表余下的单元格块（同表块连续）。 */
            while (bi + 1 < tmpCount && tmp->m_blocks[bi + 1].isTable &&
                   xte_fragTableAtBlock(tmp, bi + 1, NULL, NULL) ==
                       tableIndex) {
                ++bi;
            }
            /* 表段收尾：`insertPos` 已由 helper 指到「表尾尾随块文本起
             * 点」——等价 Qt EndOfFrame 之后的位置（qtexttable.cpp:321）。
             * **不再**补分隔符（insertTableAt 已建尾随块；再补会多一个
             * 游离空块，probe 实测 blocks 多 1）。 */
            continue;
        }
        if (isTable) {
            /* 同表非首块不该独立处理（helper 已整表复制）；防御：跳过。 */
            continue;
        }
        for (fi = 0; fi < sb->fragmentCount; ++fi) {
            const XTDFragment* fg = &sb->fragments[fi];
            const char* t = xte_fragTextSafe(fg);
            int len = (int)XStrlen(t);
            if (fg->image) {
                /* [SP-04b] 图片片段：按位置插入（Qt insertImage）。 */
                const char* in = fg->imageName ? XString_toUtf8(fg->imageName)
                                               : NULL;
                const char* alt = fg->imageAltText
                                      ? XString_toUtf8(fg->imageAltText) : NULL;
                const char* title = fg->imageTitle
                                        ? XString_toUtf8(fg->imageTitle) : NULL;
                (void)XTextDocument_insertImageAt(doc, insertPos, in,
                                                  fg->image, alt, title);
                continue;
            }
            if (len <= 0) continue;
            /* fmt 为借用：insertTextAtFmt 内部深拷贝（片段壳层字符串
             * 归 tmp 文档，随其析构释放）。 */
            XTextDocument_insertTextAtFmt(doc, insertPos, t, &fg->fmt);
            insertPos += len;
        }
        if (bi + 1 < tmpCount) {
            int nb;
            /* [SP-04b] 下一源块是表格首格时不插段落分隔符：Qt 的表格
             * 分隔符是 QTextBeginningOfFrame 本身（qtextcopyhelper 的
             * appendFragment 对该字符调 insertBlock），由表格 helper 的
             * insertTableAt 在插入位拆块承担（probe5「T1x2 only @1 of
             * AB」⇒ A/A/B/B，无游离空块）。多插会得到 A/空/A/B/B 五块。 */
            if (tmp->m_blocks[bi + 1].isTable) continue;
            if (XTextDocument_insertBlockAt(doc, insertPos) <= 0) {
                /* 块数达上限：分隔符丢弃，后续文本并入当前块。 */
                continue;
            }
            insertPos += 1; /* 分隔符占 1 个文档位置。 */
            /* [复核 2026-12-06] 段属性落「下一源块内容实际落进的块」＝
             * 拆分后的右半块，按插入后的实际文档反查（insertPos 恒指向
             * 右半块内：空右半取分隔位也命中该块，见 xte_blockIndexAt 的
             * pos < acc + n + 1 口径）。旧推导 nb = baseIdx + bi + 1 隐含
             * 「每个源块恰产出一个目标块」，稠密路径短行表的幽灵格（目标
             * 逐格建块、tmp 无该格块）与表格段（目标多出拆块+格块）之后
             * 必错位——段属性写进幽灵/错位块。 */
            nb = xte_blockIndexAt(doc, insertPos);
            xte_copyBlockProps(doc, nb, &tmp->m_blocks[bi + 1]);
        }
    }
    return insertPos;
}
#endif /* XTEXTDOCUMENT_ON */

void XTextEdit_insertHtml(XTextEdit* self, const char* html)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* tmp;
    char* fragPlain;
    int start = 0;
    int end = 0;
    int insertPos = 0;
    int tailPos = 0;
    bool hasSel;
    if (!self || !html || !self->m_editor) return;
    /* 编辑缓冲变化：预览态退出回编辑态（与 insertPlainText 同编排）。 */
    xte_exitPreview(self);
    /* Qt：insertHtml = QTextDocumentFragment::fromHtml(html, doc) 后
     * cursor.insertFragment（qtextcursor.cpp:2245-2251）。复用文档层
     * 既有 HTML 渲染子集解析（xtd_parseHtml，setHtml 同源单一定义点）
     * 把片段解析进临时文档，再按块边界合并进光标位——不手搓第二份
     * HTML 解析器。 */
    tmp = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (!tmp) {
        /* 显式记日志：解析承载缺失不得退化成"看起来只插了半截"（P0-E1
         * 纪律同款——失败要可见且带输入字节数，可被故障注入断言）。 */
        XPrintf("[XTextEdit] insertHtml 片段文档分配失败（%d 字节 HTML），"
                "本次调用不更新编辑缓冲\n", (int)XStrlen(html));
        return;
    }
    /* [SP-04b] 片段解析期的资源查找转发到目标文档（Qt fromHtml 的
     * resourceProvider = 目标文档，见 shim 注释）。目标文档缺失时保持
     * 片段文档自身资源表（既有口径）。 */
    if (self->m_textDoc)
        XTextDocument_setResourceProvider(tmp, xte_fragResourceFromTarget,
                                          self->m_textDoc);
    XTextDocument_setHtml(tmp, html);
    fragPlain = XTextDocument_toPlainText(tmp);
    /* [SP-04b 2026-12-05] 片段以**表格格**结尾时，Qt 的片段文档恒有一个
     * EndOfFrame 之后的尾随空块（qtexttable.cpp:321 `fragment_end =
     * insertBlock(QTextEndOfFrame, pos…)`）⇒ `QTextDocumentFragment::
     * toPlainText()` 末尾带一个 '\n'（probe17「table only」⇒
     * "\nA\nB\n"）。本层 setHtml 为保住 toHtml 往返幂等不建该空块
     * （见 xtd_parseHtml 的 tableTailPending 注释），这里按同一口径补上
     * 尾随分隔符——编辑器缓冲与文档合并（xte_mergeFragmentBlocks 的表格
     * 段不另插分隔符 ⇒ 余文落表尾块）才与 Qt 同文。 */
    if (fragPlain && fragPlain[0] &&
        tmp->m_blockCount > 0 &&
        tmp->m_blocks[tmp->m_blockCount - 1].isTable) {
        size_t flen = XStrlen(fragPlain);
        char* ext = (char*)XMalloc_System(flen + 2);
        if (ext) {
            XMemcpy(ext, fragPlain, flen);
            ext[flen] = '\n';
            ext[flen + 1] = '\0';
            XFree_System(fragPlain);
            fragPlain = ext;
        }
    }
    if (!fragPlain || fragPlain[0] == '\0') {
        /* Qt fragment.isEmpty()：空片段/纯标签无文本时无操作（探针
         * K/L：insertHtml("")/insertHtml("<b></b>") 文本与光标位均
         * 不动）。 */
        if (fragPlain) XFree_System(fragPlain);
        XClassDelete((XClass*)tmp);
        return;
    }
    if (!self->m_textDoc) {
        /* 无富文本文档兜底：编辑器按纯文本插入后文档镜像按编辑器重建
         * （与 insertPlainText 的文档缺失口径同款——重建丢格式）。 */
        XPlainTextEdit_insertPlainText(self->m_editor, fragPlain);
        xte_syncDocFromEditor(self);
        XWidget_update((XWidget*)self);
        XFree_System(fragPlain);
        XClassDelete((XClass*)tmp);
        return;
    }
    /* 文档镜像新鲜化：编辑缓冲键入只清 m_docRichSource，位置映射前
     * 保证文档 == 编辑器文本（xte_ensureDocText 同款，insertPlainText
     * 同编排）。 */
    if (!xte_ensureDocText(self)) {
        /* 文档不可用的极端兜底：按纯文本口径（重建丢格式）。 */
        XPlainTextEdit_insertPlainText(self->m_editor, fragPlain);
        xte_syncDocFromEditor(self);
        XWidget_update((XWidget*)self);
        XFree_System(fragPlain);
        XClassDelete((XClass*)tmp);
        return;
    }
    /* 插入点（文档位置口径 = 编辑器字节偏移口径）：有选区时 Qt 的
     * insertFragment 先删选区、插入点在选区头（qtextcursor.cpp:2220
     * 的 d->remove()）；无选区取光标位。 */
    hasSel = xte_editorSelection(self, &start, &end);
    if (hasSel) {
        insertPos = start;
    } else {
        int pos = 0;
        int anchor = 0;
        XTextControl_textCursor(self->m_editor->m_control, &pos, &anchor);
        insertPos = pos;
    }
    /* 编辑器侧插入：自带删选区 + 光标推进 + textChanged 转发——转发清
     * m_docRichSource 与格式撤销栈（xte_fwdTextChanged），末尾恢复真源
     * 位。片段纯文本 = 临时文档 toPlainText（块间 '\n'，1 字节分隔符，
     * 与文档位置空间同口径）。
     * [B21] 插入期间关掉增量镜像：下方显式把片段块序列合并进文档，
     * 若镜像也搬一次会重复插入。 */
    {
        bool sync = self->m_autoBulletDocSync;
        self->m_autoBulletDocSync = false;
        XPlainTextEdit_insertPlainText(self->m_editor, fragPlain);
        self->m_autoBulletDocSync = sync;
    }
    /* 文档镜像同账：删选区区间 + 片段块序列合并。beginEditBlock 包裹成
     * 单撤销步（Qt insertFragment 的 beginEditBlock/remove/insert/
     * endEditBlock 文档侧等价，qtextcursor.cpp:2217-2227）。 */
    XTextDocument_beginEditBlock(self->m_textDoc);
    if (hasSel)
        XTextDocument_removeRange(self->m_textDoc, start, end - start);
    tailPos = xte_mergeFragmentBlocks(self->m_textDoc, tmp, insertPos);
    XTextDocument_endEditBlock(self->m_textDoc);
    /* 当前字符格式状态随片段尾字符格式走（探针 A/B/D：insertFragment 后
     * cursor.charFormat() = 光标前一个字符 = 片段尾字符格式——
     * "<b>X</b>普通" 后粗体位复位、"…<b>W</b>" 后粗体位置位）。
     * 壳层「当前字符格式」承载 = 粗体/斜体/下划线三位（B16 同款有界
     * 口径：族名/字号不随插入改写）。 */
    {
        XTDCharFormat tail;
        XMemset(&tail, 0, sizeof(tail)); /* 栈上格式先清零（MSVC /RTC1）。 */
        XTextDocument_charFormatAt(self->m_textDoc, tailPos, &tail);
        self->m_fontWeight = tail.bold ? (uint16_t)XFont_Bold
                                       : (uint16_t)XFont_Normal;
        self->m_italic = tail.italic != 0;
        self->m_underline = tail.underline != 0;
        if (tail.fontFamily) XClassDelete((XClass*)tail.fontFamily);
        if (tail.anchorHref) XClassDelete((XClass*)tail.anchorHref);
    }
    /* 行内格式终态随字体下发（setHtml/insertPlainText 同路）。 */
    xte_applyFontAttrs(self);
    /* 文档真源位：带格式片段不再按纯文本重建（insertPlainText 同款）。 */
    self->m_docRichSource = 1;
    XWidget_update((XWidget*)self);
    XFree_System(fragPlain);
    XClassDelete((XClass*)tmp);
#else
    /* 无富文本文档支持（XTEXTDOCUMENT_ON 关）平铺降级：与 setHtml 同
       口径剥离标签（P0-E1：动态容量，禁静默截断）后按纯文本插入
       （既有口径）。 */
    char* plain;
    if (!self || !html) return;
    plain = xte_htmlToPlainAlloc(html, NULL, NULL, NULL);
    if (!plain) return; /* 已记日志。 */
    XTextEdit_insertPlainText(self, plain);
    XFree_System(plain);
#endif
}

int XTextEdit_lineWrapColumnOrWidth(const XTextEdit* self)
{
    return self ? self->m_lineWrapColumnOrWidth : 0;
}

void XTextEdit_setLineWrapColumnOrWidth(XTextEdit* self, int w)
{
    if (!self || self->m_lineWrapColumnOrWidth == w) return;
    self->m_lineWrapColumnOrWidth = w;
    /* 对标 QTextEdit::setLineWrapColumnOrWidth（qtextedit.cpp:2551-2557）：
       值落文档并立即 relayoutDocument ⇒ 折行宽度/列数真实生效。
       承载链路：壳 → 内嵌编辑器（XPlainTextEdit）→ 控制器
       （XTextControl_setLineWrapColumnOrWidth：布局缓存失效 + 重排 +
       documentSizeChanged/updateRequest 通知）。 */
    if (self->m_editor)
        XPlainTextEdit_setLineWrapColumnOrWidth(self->m_editor, w);
    XWidget_update((XWidget*)self);
}

/** @brief 资源加载虚槽的**基类缺省实现**（对标 QTextEdit::loadResource
 *         缺省行为，qtextedit.cpp:1481-1487：恒返回无效 QVariant）。
 *  @details 本框架以 NULL 承载「无效 XVariant」；资源体系未建，type/name
 *           仅保持签名一致、不被使用。〔2026-11-21 开放〕本函数此前是公开
 *           入口 `XTextEdit_loadResource` 的唯一实现；现拆成「static 缺省
 *           实现（挂表）+ 公开分派入口」，**行为逐条不变**。 */
static XVariant* VXTextEdit_loadResource(XTextEdit* self, int type,
                                         const char* name)
{
    /* 资源体系未建：对标 Qt 默认实现返回无效 QVariant 的语义，以 NULL
     * 承载；type/name 仅保持签名一致。 */
    (void)self;
    (void)type;
    (void)name;
    return NULL;
}

/** @brief 资源加载的**对外入口**：按虚表槽分派（对标 virtual loadResource，
 *         qtextedit.h:145）。
 *  @details 派生控件在 `XVTABLE_OVERLOAD_DEFAULT(EXTextEdit_LoadResource, …)`
 *           挂自己的实现即可接管本入口；未挂表时走基类缺省
 *           （VXTextEdit_loadResource，行为与改造前逐条一致）。派生槽内要
 *           回落基类口径用 `XClass_Parent(XTextEdit, EXTextEdit_LoadResource,
 *           XVariant*(*)(XTextEdit*, int, const char*))`。
 *  @param self 目标控件；可为 NULL。
 *  @param type 资源类型（QTextDocument::ResourceType 数值承载）。
 *  @param name 资源名称（QUrl 的 UTF-8 字符串承载）；可为 NULL。
 *  @return 资源变体（调用方 XClassDelete 释放）；基类缺省恒为 NULL
 *         （等价 Qt 的无效 QVariant）。 */
XVariant* XTextEdit_loadResource(XTextEdit* self, int type, const char* name)
{
    if (ISNULL(self, "")) return NULL;
    if (ISNULL(XClassGetVtable(self), "")) return NULL;
    if (!XClassGetVirtualFunc(self, EXTextEdit_LoadResource, XVariant*))
        return VXTextEdit_loadResource(self, type, name);
    return XClassGetVirtualFunc(self, EXTextEdit_LoadResource,
                                XVariant* (*)(XTextEdit*, int, const char*))(
                                    self, type, name);
}

void XTextEdit_mergeCurrentCharFormat(XTextEdit* self, int format)
{
    if (!self) return;
    /* 位集合并：仅置位方向的属性生效，未置位属性保持不变。
       Bold 位随 P0-E2 归一到 m_fontWeight（XFont_bold 的 >Medium 判定）。 */
    if (format & XTextEditCharFormat_Bold)
        self->m_fontWeight = (uint16_t)XFont_Bold;
    if (format & XTextEditCharFormat_Italic) self->m_italic = true;
    if (format & XTextEditCharFormat_Underline) self->m_underline = true;
    xte_applyFontAttrs(self);
    /* 对标 Qt mergeCurrentCharFormat：格式入口发射 currentCharFormatChanged
     * （真发射；平铺模型无变化探测，入口恒发射为已声明简化）。 */
    XTextEdit_currentCharFormatChanged_signal(self);
}

void XTextEdit_setCurrentCharFormat(XTextEdit* self, int format)
{
    if (!self) return;
    /* 整体替换：置位属性开、未置位属性关（对标 setCharFormat）。 */
    self->m_fontWeight = (format & XTextEditCharFormat_Bold)
                             ? (uint16_t)XFont_Bold : (uint16_t)XFont_Normal;
    self->m_italic = (format & XTextEditCharFormat_Italic) ? true : false;
    self->m_underline = (format & XTextEditCharFormat_Underline) ? true : false;
    xte_applyFontAttrs(self);
    /* 对标 Qt setCurrentCharFormat：格式入口发射 currentCharFormatChanged
     * （真发射，见 currentCharFormatChanged_signal 发射点注释）。 */
    XTextEdit_currentCharFormatChanged_signal(self);
}

int XTextEdit_currentCharFormat(const XTextEdit* self)
{
    int format = (int)XTextEditCharFormat_None;
    if (!self) return format;
    /* 与 setCurrentCharFormat/mergeCurrentCharFormat 同一组字段同源；
       对标 QTextEdit::currentCharFormat（qtextedit.h:122）的属性 READ。
       Bold 位由字重派生（P0-E2）。 */
    if (XTextEdit_isBold(self)) format |= (int)XTextEditCharFormat_Bold;
    if (self->m_italic) format |= (int)XTextEditCharFormat_Italic;
    if (self->m_underline) format |= (int)XTextEditCharFormat_Underline;
    return format;
}

#if XTEXTDOCUMENT_ON
/** @brief 当前可视模式的垂直滚动条：预览态=壳（富文本逐块绘制），
 *         编辑态=内嵌编辑器（纯文本镜像）。
 *  @details 两种形态各自维护滚动范围（预览态由 xte_updatePreviewScroll
 *           写壳的 contentSize，编辑态由 XPlainTextEdit 自身维护），
 *           滚动入口必须按当前形态取条，不能混用。 */
static XScrollBar* xte_scrollAnchorBar(XTextEdit* self)
{
    if (!self) return NULL;
    if (self->m_richPreview)
        return XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)self);
    if (self->m_editor)
        return XAbstractScrollArea_verticalScrollBar(
            (XAbstractScrollArea*)self->m_editor);
    return NULL;
}
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/* ==================== 挂起锚点（对标 anchorToScrollToWhenVisible） ====================
 * Qt 6.8 取证：QTextEdit::scrollToAnchor 在 isVisible()==false 时只把
 * 名字存进 QTextEditPrivate::anchorToScrollToWhenVisible（单槽，后调盖
 * 前调）就返回（qtextedit.cpp:2379-2382，字段声明 qtextedit_p.h:99）；
 * showEvent 里已可见才真正滚动并清空（qtextedit.cpp:1892-1903）。
 * 动机：不可见时滚动范围未建，立即 setValue 会被钳成 0 且显示后无补滚，
 * 整次调用丢失。 */

/** @brief 记下挂起锚点名（单槽覆盖写；空名不记，与空串早退同口径）。 */
static void xte_pendingAnchorSet(XTextEdit* self, const char* name)
{
    if (!self || !name || !name[0]) return;
    if (self->m_pendingAnchor) {
        XClassDelete((XClass*)self->m_pendingAnchor);
        self->m_pendingAnchor = NULL;
    }
    self->m_pendingAnchor = XString_create_utf8(name);
}

/** @brief 清挂起槽（消费后或析构时；无槽为无操作）。 */
static void xte_pendingAnchorClear(XTextEdit* self)
{
    if (!self || !self->m_pendingAnchor) return;
    XClassDelete((XClass*)self->m_pendingAnchor);
    self->m_pendingAnchor = NULL;
}

/** @brief Show 事件槽：消费挂起锚点（对标 QTextEdit::showEvent）。
 *  @details qtextedit.cpp:1892-1903：挂起槽非空 ⇒ scrollToAnchor（此刻
 *           isVisible 已为真——XWidget_setExplicitVisibleRecursive 先置
 *           m_visible 再投 SHOW 事件，XWidget.c:1257/1260，子件传播路径
 *           XWidget.c:1326/1333 同序）⇒ 清槽 ⇒ 压制首显滚光标；槽空且
 *           showCursorOnInitialShow ⇒ 首显 ensureCursorVisible。承载差异：
 *           本壳首显本就不滚光标（无 showCursorOnInitialShow 对应状态，
 *           全文件无首显滚动点），故只有「消费 + 清槽」半边，无可压制项。
 *           基类 show 槽（XWidget_noopEvent_default）无操作，不透传与
 *           Qt QTextEdit::showEvent 不调 QWidget 空实现同口径。 */
static void VX_textEdit_showEvent(XWidget* self, XEvent* event)
{
    XTextEdit* te = (XTextEdit*)self;
    (void)event;
    if (!te || !te->m_pendingAnchor) return;
    /* 先按可见路径消费再清槽：scrollToAnchor 可见路径不写挂起槽，
       toUtf8 借用指针在消费期间保持有效。 */
    {
        const char* name = XString_toUtf8(te->m_pendingAnchor);
        XTextEdit_scrollToAnchor(te, name);
    }
    xte_pendingAnchorClear(te);
}
#endif /* XTEXTDOCUMENT_ON */

void XTextEdit_scrollToAnchor(XTextEdit* self, const char* anchor)
{
#if XTEXTDOCUMENT_ON
    XTextDocument* doc;
    XScrollBar* vsb;
    int pos;
    int bi = 0;
    int off = 0;
    if (!self || !anchor || !anchor[0]) return;
    doc = self->m_textDoc;
    if (!doc) return;
    /* [SCROLLANCHOR 2026-12-10] 不可见 ⇒ 挂起不滚（对标 qtextedit.cpp:
     * 2379-2382 `if (!isVisible()) { d->anchorToScrollToWhenVisible =
     * name; return; }`）。Qt 把挂起放在锚点解析之前——不可见时连表都
     * 不查，显示后再查（文档此刻的口径）。单槽后调盖前调。 */
    if (!XWidget_isVisible((const XWidget*)self)) {
        xte_pendingAnchorSet(self, anchor);
        return;
    }
    vsb = xte_scrollAnchorBar(self);
    if (!vsb) return;
    /* 锚点表查询（B6）：HTML 解析期登记的「名称 → 文档字符位置」。
     * Qt 侧等价物是逐块/逐片段扫描 charFormat 的 AnchorName 并取
     * rectForPosition 的行顶（QWidgetTextControl::anchorPosition，
     * qwidgettextcontrol.cpp:3116-3141；QTextEdit::scrollToAnchor 取
     * 其 y 设垂直滚动条，qtextedit.cpp:2373-2389）。 */
    pos = XTextDocument_anchorPosition(doc, anchor);
    if (pos < 0) {
        /* Qt 6.8 实文取证：anchorPosition 未命中返回 QPointF()（0,0）⇒
         * `d->vbar->setValue(qRound(0.0))` 即**滚回文档顶**，并非 Qt 文档
         * 注释（qtextedit.cpp:2368-2372 "does nothing if ... isn't found"）
         * 所说的「不动」。本机 Qt 6.8.0 offscreen 探针
         * （/tmp/qtprobe_anchor/probe3.cpp case2）实测：滚动值 100 时
         * scrollToAnchor("no-such-anchor") ⇒ 0。按工程铁律「Qt 6.8 真
         * 语义优先」照实文实现（与任务书 ②「未知锚点不动」的冲突已在
         * 交付说明登记）。 */
        XScrollBar_setValue(vsb, 0);
        return;
    }
    /* 绝对位置 → (块下标, 块内字节偏移)，与光标/characterCountBytes 的
     * 「文本字节 + 每块 1 分隔符」位置空间同口径（B7：公开 characterCount
     * 是 Qt 的 UTF-16 码元口径，位置空间取 characterCountBytes）。 */
    xte_docLocate(doc, pos, &bi, &off);
    if (self->m_richPreview) {
        /* 预览态：与绘制/命中同一套逐可视行几何（xte_walkRich）求行顶
         * y，先刷新滚动范围再设值（对标 Qt 的 adjustScrollbars + setValue
         * 两步；此处复用既有内容尺寸入口，不手搓范围公式）。 */
        xte_updatePreviewScroll(self);
        XScrollBar_setValue(vsb, xte_anchorY(self, bi, off));
    } else {
        /* 编辑态：显示缓冲是 HTML 剥离后的纯文本镜像（与文档块同序但
         * 换行口径不严格逐块相等），按块号折行号滚动，目标行落在视口
         * 顶部；越界折到编辑器末行。行高取**内嵌编辑器实测行高**
         * （XPlainTextEdit_cursorRect 的 height——光标矩形高度恒为一行
         * 行高，XPlainTextEdit.c:1675-1701 / xpe_ctlLineHeight），不用
         * 编译期常量 XTE_LINE_HEIGHT：实测行高由字体 ascent+descent 决定
         * （本机默认字体 24px，常量 16 会每行少滚 8px；Review
         * 2026-11-18 实锅）。取不到有效值时回落 XTE_LINE_HEIGHT。
         * 不移动光标、不抢焦点、不发控件信号。 */
        int lineCount = XPlainTextEdit_blockCount(self->m_editor);
        int line = bi;
        int lineH = 0;
        XRect cr;
        if (line < 0) line = 0;
        if (lineCount > 0 && line >= lineCount) line = lineCount - 1;
        cr = XPlainTextEdit_cursorRect(self->m_editor);
        lineH = cr.height;
        if (lineH <= 0) lineH = XTE_LINE_HEIGHT;
        XScrollBar_setValue(vsb, line * lineH);
    }
#else
    /* 富文本文档模块裁剪：无锚点表可查，保持无操作（Qt 接口存在性）。 */
    (void)self;
    (void)anchor;
#endif
}

#if XTEXTDOCUMENT_ON
void XTextEdit_setDocument(XTextEdit* self, XTextDocument* doc)
{
    if (!self || doc == self->m_textDoc) return;
    /* 释放原内部默认文档；外部接管文档所有权归调用方。
     * 对标 Qt QWidgetTextControl::setDocument（qwidgettextcontrol.cpp，
     * v6.8.0）：旧文档归控件时 `if (d->doc->parent() == this) delete d->doc;`
     * ——**同步 delete**，不是 deleteLater。本控件从未连接 m_textDoc 的
     * 信号（contentsChange 等），无「发射帧内析构」风险；而 deleteLater
     * 要求有事件循环投递延迟删除事件——无事件循环（对齐测试、一次性的
     * 工具进程）里旧文档永不释放，XTextEdit.documentOwnership 实测每轮
     * 泄漏 +103224 字节且复核遍继续增长。 */
    if (self->m_textDoc && self->m_textDocOwned) {
        XClassDelete((XClass*)self->m_textDoc);
    }
    self->m_textDoc = NULL;
    if (doc) {
        self->m_textDoc = doc;      /* 外部接管：不拥有。 */
        self->m_textDocOwned = false;
    } else {
        /* 对标 setDocument(nullptr)：重置为内部默认文档。 */
        self->m_textDoc = XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        self->m_textDocOwned = true;
        /* 〔2026-12-02 AC30〕内部默认文档同装配缺省（64 MiB，见 init 同
         * 注）；外部接管文档（上方 doc!=NULL 分支）归调用方定预算。 */
        XTextDocument_setUndoBudgetBytes(self->m_textDoc, 67108864LL);
    }
    /* 显示以新文档为准：编辑器内容同步为新文档纯文本。
     * [B21] 写编辑缓冲期间关掉增量镜像（写后按同文判定复位：外部文档
     * 正文与缓冲纯文本同文 ⇒ 镜像可用）。 */
    self->m_autoBulletDocSync = false;
    if (self->m_textDoc && self->m_editor) {
        char* plain = XTextDocument_toPlainText(self->m_textDoc);
        if (plain) {
            XPlainTextEdit_setPlainText(self->m_editor, plain);
            XFree_System(plain);
        }
    }
    self->m_autoBulletDocSync = xte_autoBulletAligned(self);
    /* 外部/新文档是内容真源（Qt setDocument 后 toHtml 取文档原文）；
     * 编辑器同步纯文本会清位，故在同步之后重新置位——否则格式化文档
     * 的 toHtml 会被编辑器纯文本覆盖。 */
    self->m_docRichSource = 1;
    /* [text-align] 换文档 = 内容整体替换：逐行对齐按新文档块刷新（编辑面
       与预览/导出同源；文档块对齐即 Qt 的块格式真值）。 */
    xte_lineAlignsFromDoc(self);
    /* 预览态锚点交互承载随文档切换失效；滚动范围按新文档重算。 */
    xte_resetAnchorState(self);
    xte_updatePreviewScroll(self);
    XWidget_update((XWidget*)self);
}

XTextDocument* XTextEdit_document(const XTextEdit* self)
{
    return self ? self->m_textDoc : NULL;
}
#endif /* XTEXTDOCUMENT_ON */

void XTextEdit_setMarkdown(XTextEdit* self, const char* md)
{
    const char* text = (md != NULL) ? md : "";
    if (!self) return;
    /* 预览态退出回编辑态（内容替换类接口同口径）。 */
    xte_exitPreview(self);
    /* 原文承载：markdown() 返回该原文（任务书定案保留）；toMarkdown 已
     * 改 Qt 真语义——恒由文档重生成序列化（XTextEdit_toMarkdown_2），
     * 不消费本原文。 */
    if (!self->m_markdown) self->m_markdown = XString_create();
    if (self->m_markdown) XString_assign_utf8(self->m_markdown, text);
    self->m_fontWeight = (uint16_t)XFont_Normal;
    self->m_italic = false;
    self->m_underline = false;
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        /* 真解析落文档（W3-a，对标 QTextEdit::setMarkdown：文档承载解析
         * 结果——标题/列表/引用/行内格式经 XMarkdownParser 落富文本文档，
         * 档位取 Qt 缺省 MarkdownDialectGitHub）。 */
        XMarkdownParser_parse_utf8(text, self->m_textDoc,
                                   (int)XMarkdownDialect_GitHub);
        /* 编辑缓冲降级 = 解析后纯文本（Qt QTextEdit::toPlainText 委托
           document()->toPlainText，qtextedit.cpp；本机 Qt 6.8.0 offscreen
           探针 /tmp/qtprobe_w3a2.cpp：setMarkdown("# Title\n\n**b** para")
           ⇒ toPlainText "Title\nb para"）。与 setHtml 的「文档真源 +
           缓冲纯文本降级」编排一致。 */
        /* [B21] 写编辑缓冲期间关掉增量镜像（写后按同文判定复位）。 */
        self->m_autoBulletDocSync = false;
        if (self->m_editor) {
            char* plain = XTextDocument_toPlainText(self->m_textDoc);
            XPlainTextEdit_setPlainText(self->m_editor, plain ? plain : "");
            if (plain) XFree_System(plain);
        }
        /* [B21] Markdown 解析后文档正文与缓冲纯文本同文 ⇒ 镜像可用
         * （列表项结构在后续键入/回车续行中存活）。 */
        self->m_autoBulletDocSync = xte_autoBulletAligned(self);
        /* 文档真源位：解析后 toHtml 直出文档（写在编辑器写入之后——
           setPlainText 的 textChanged 转发会清此位，setHtml 同款编排）。 */
        self->m_docRichSource = 1;
        /* [text-align] 内容整体替换：逐行对齐按解析后的文档块刷新
           （Markdown 无对齐语法时全 0 ⇒ 回落 Left，与 Qt 同口径）。 */
        xte_lineAlignsFromDoc(self);
    } else
#endif
    {
        /* 无富文本文档（XTEXTDOCUMENT_ON 关）：平铺降级按原文写入。 */
        if (self->m_editor) XPlainTextEdit_setPlainText(self->m_editor, text);
        xte_lineAlignsReset(self);
    }
    xte_applyFontAttrs(self);
    XWidget_update((XWidget*)self);
}

char* XTextEdit_toMarkdown(const XTextEdit* self)
{
    /* Qt 缺省档 = MarkdownDialectGitHub（qtextedit.h:140 缺省参数：
     * toMarkdown(features = MarkdownDialectGitHub)）。 */
    return XTextEdit_toMarkdown_2(
        self, (int)XTextDocumentMarkdownFeature_DialectGitHub);
}

char* XTextEdit_toMarkdown_2(const XTextEdit* self, int features)
{
    /* Qt 语义（qtextedit.cpp:1278-1284 → qwidgettextcontrol.cpp:3188-3190
     * → qtextdocument.cpp:3683-3692）：toMarkdown 恒由文档重生成
     * （QTextMarkdownWriter），不存在「原文直出」路径。 */
#if XTEXTDOCUMENT_ON
    if (self && self->m_textDoc) {
        /* 编辑态：编辑缓冲键入只清 m_docRichSource（xte_fwdTextChanged），
         * 消费点先把文档镜像按编辑器纯文本新鲜化（xte_ensureDocText，
         * 与选区格式/对齐路径同款）；预览态（m_richPreview）文档即可见
         * 真源，直通序列化。 */
        if (!self->m_richPreview)
            xte_ensureDocText((XTextEdit*)self);
        return XTextDocument_toMarkdown(self->m_textDoc, features);
    }
#endif
    /* 无富文本文档（XTEXTDOCUMENT_ON 关 / 文档创建失败）平铺降级：内嵌
     * 编辑器纯文本本身是合法 Markdown（与 toPlainText 同源）。 */
    return XPlainTextEdit_toPlainText(self ? self->m_editor : NULL);
}

const char* XTextEdit_markdown(const XTextEdit* self)
{
    if (!self || !self->m_markdown) return "";
    return XString_toUtf8(self->m_markdown);
}

void XTextEdit_setPlainText(XTextEdit* self, const char* text)
{
    const char* body = (text != NULL) ? text : "";
    if (!self) return;
    /* 纯文本写入：预览态退出回编辑态（编辑保持纯文本语义）。 */
    xte_exitPreview(self);
    /* 与 setText 纯文本分支同口径：复位字符格式、清除 Markdown 原文、
       富文本文档同步。粗体复位即字重复位（P0-E2）。 */
    self->m_fontWeight = (uint16_t)XFont_Normal;
    self->m_italic = false;
    self->m_underline = false;
    xte_resetMarkdown(self);
    /* [B21] 写编辑缓冲期间关掉增量镜像（内容整体替换：文档随后被整体
     * 写入，镜像搬运无意义且会多压一次文档撤销快照）。 */
    self->m_autoBulletDocSync = false;
    if (self->m_editor) XPlainTextEdit_setPlainText(self->m_editor, body);
    xte_applyFontAttrs(self);
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) XTextDocument_setPlainText(self->m_textDoc, body);
    /* [B21] 文档与缓冲同文 ⇒ 增量镜像对齐位复位为真。 */
    self->m_autoBulletDocSync = true;
#endif
    /* [text-align] 内容整体替换 ⇒ 逐行对齐清零（Qt setPlainText 重置块
       格式；不让旧行的对齐粘到新文本上）并刷新差量基线。 */
    xte_lineAlignsReset(self);
    XWidget_update((XWidget*)self);
}

void XTextEdit_print(XTextEdit* self, void* printer)
{
    /* 对标 QTextEdit::print（qtextedit.h:158）：打印本控件的文档。
     * 2026-11-18 B4：由「空承载」改为**真打印**——经文档级
     * XTextDocument_print（分页 + 页码）落到绘制设备。
     * **文档真源口径与 toHtml 同源**（XTextEdit.c:2078-2100）：文档是
     * 真源 ⇒ 富文本预览档（m_richPreview）与「文档未被编辑器改动过」
     * （m_docRichSource）直接打印 m_textDoc；否则（纯文本编辑档且用户
     * 已键入 ⇒ m_docRichSource 被 textChanged 清位）**先用编辑器纯
     * 文本重建文档**（xte_syncDocFromEditor）再打印——否则打印出的是
     * 过期镜像（与 toHtml 在同一控件上给出不同内容）。 */
    if (!self || !printer) return;
#if XTEXTDOCUMENT_ON
    if (self->m_textDoc) {
        if (!self->m_richPreview && !self->m_docRichSource && self->m_editor)
            xte_syncDocFromEditor(self);
        XTextDocument_print(self->m_textDoc, printer);
        return;
    }
    if (self->m_editor) {
        XTextDocument* doc = XPlainTextEdit_document(self->m_editor);
        if (doc) {
            XTextDocument_print(doc, printer);
            return;
        }
    }
#else
    (void)printer;
#endif
}
#if XMENU_ON
XMenu* XTextEdit_createStandardContextMenu(XTextEdit* self)
{
    if (!self) return NULL;
    /* 菜单数据源在内嵌编辑器控制器（撤销/重做/剪切/复制/粘贴/删除/
     * 全选，灰化读控制器状态；只读时仅复制/全选）。 */
    return XPlainTextEdit_createStandardContextMenu(self->m_editor);
}

XMenu* XTextEdit_createStandardContextMenu_2(XTextEdit* self,
                                             const XPoint* pos)
{
    if (!self) return NULL;
    /* 带位置版委托内嵌编辑器：控件局部点由编辑器按 xpe_toContentPos 换成
     * 内容坐标，控制器据此灰化选区/锚点等位置敏感动作；编辑器常驻 (0,0)
     * 铺满本控件，控件点即编辑器视口点，本层不做坐标换算。NULL 位置由
     * 编辑器退回无参版语义，NULL 控件/编辑器逐层兜底返回 NULL。 */
    return XPlainTextEdit_createStandardContextMenu_2(self->m_editor, pos);
}
#endif /* XMENU_ON */
void XTextEdit_setTextInteractionFlags(XTextEdit* self, int flags)
{
    if (!self) return;
    /* 对标 QTextEdit::setTextInteractionFlags：交互标志在文本承载层
     * 生效（下发内嵌编辑器，只读映射随其统一）。 */
    XPlainTextEdit_setTextInteractionFlags(self->m_editor, flags);
}
int XTextEdit_textInteractionFlags(const XTextEdit* self)
{ return self ? XPlainTextEdit_textInteractionFlags(self->m_editor) : 0; }
void XTextEdit_setOverwriteMode(XTextEdit* self, bool overwrite)
{
    if (!self) return;
    /* 对标 QTextEdit::setOverwriteMode：覆盖开关由控制器承载（插入时
     * 先删除光标后字符，对标 qwidgettextcontrol.cpp:1350）。 */
    XPlainTextEdit_setOverwriteMode(self->m_editor, overwrite);
}
bool XTextEdit_overwriteMode(const XTextEdit* self)
{ return self ? XPlainTextEdit_overwriteMode(self->m_editor) : false; }
void XTextEdit_moveCursor(XTextEdit* self, int operation, int mode)
{
    if (!self) return;
    /* 对标 QTextEdit::moveCursor：委托内嵌编辑器在控制器内移动。 */
    XPlainTextEdit_moveCursor(self->m_editor, operation, mode);
}

#if XINPUTMETHOD_ON
XVariant* XTextEdit_inputMethodQuery_2(const XTextEdit* self, int property,
                                       const XVariant* argument)
{
    XTextEdit* te = (XTextEdit*)self;
    XVariant* gated = NULL;
    if (!te || !te->m_editor) return NULL;
    /* ImEnabled 先过壳级 enabled 闸：QTextEdit 两参 ImEnabled =
       isEnabled() && !isReadOnly()（qtextedit.cpp:1824），内嵌编辑器只认
       只读态、不认识壳 WA_Disabled；禁用态须翻 false（Qt 6.8.0 探针）。 */
    if (xte_imeEnabledGate(te, (XInputMethodQuery)property, &gated))
        return gated;
    /* 对标 QTextEdit::inputMethodQuery(query, argument)（qtextedit.cpp:
       1820-1868）：Qt 把 argument 平移滚动偏移后交控制层、结果平移回来；
       本库编辑器常驻 (0,0) 铺满壳 ⇒ 偏移平移退化为恒等，直接转发内嵌
       编辑器的双参查询（P3-05）。argument 透传：Int32 = 文档绝对字节
       位置 / User XPointF = 控件局部点，仅 ImCursorPosition/
       ImAbsolutePosition 消费（口径同 XPlainTextEdit_inputMethodQuery_2）。 */
    return XPlainTextEdit_inputMethodQuery_2(te->m_editor, property,
                                             argument);
}
#else
XVariant* XTextEdit_inputMethodQuery_2(const XTextEdit* self, int property,
                                       const XVariant* argument)
{
    /* 输入法子系统裁剪：无 IM 承载，恒返回 NULL（等价无效 QVariant）。 */
    (void)self;
    (void)property;
    (void)argument;
    return NULL;
}
#endif /* XINPUTMETHOD_ON */
/** @brief currentCharFormatChanged 载荷的释放器（堆拷贝，队列投递安全）。
 *  @details 参数表里存的是 `XTextCharFormat*`（堆对象，含 XVector 属性表）；
 *           连接为 Queued/跨线程 Auto 时参数表随事件延迟投递，必须等所有
 *           接收者处理完才释放 ⇒ 由 XObject_emitSignal 的 del 回调统一收口。
 *           旧实现用栈对象借用指针：Direct 槽在发射返回前读到，Queued 槽
 *           在事件循环里读到已出栈的帧（ASan: stack-use-after-return，
 *           2026-11-26 R 批终审实测）。 */
static void xte_charFormatSignal_del(XVarList* list)
{
    XVarList_args_1(list, XTextCharFormat*, fmt);
    if (fmt) {
        XTextFormat_deinit(fmt);
        XFree_System(fmt);
    }
}

void* XTextEdit_currentCharFormatChanged_signal(XTextEdit* self)
{
    XTextCharFormat* fmt;
    XVarList* args;
    if (!self || !((XObject*)self)->m_signalSlot)
        return (void*)(size_t)XTextEdit_currentCharFormatChanged_signal;
    /* 真发射点：setCurrentCharFormat/mergeCurrentCharFormat/字体属性入口
       显式调用触发（对标 Qt 信号函数即发射点，同 linkHovered/
       linkActivated 定式）。**载荷**对标 Qt `void currentCharFormatChanged(
       const QTextCharFormat &f)`（qtextedit.h:234）：Qt 的参数是 const 引用，
       跨线程时由元类型系统**拷贝**；本仓等价做法＝堆拷贝 + argsDel
       （同 xte_emitLinkSignal）。XTextCharFormat 内含 XVector 属性表，
       不能按值进变参。 */
    fmt = (XTextCharFormat*)XMalloc_System(sizeof(XTextCharFormat));
    if (!fmt)
        return (void*)(size_t)XTextEdit_currentCharFormatChanged_signal;
    XTextCharFormat_init(fmt);
    XTextCharFormat_setFontFamily(fmt, XTextEdit_fontFamily(self));
    XTextCharFormat_setFontPointSize(fmt, XTextEdit_fontPointSize(self));
    XTextCharFormat_setFontWeight(fmt, XTextEdit_fontWeight(self));
    XTextCharFormat_setFontItalic(fmt, XTextEdit_isItalic(self));
    XTextCharFormat_setFontUnderline(fmt, XTextEdit_isUnderline(self));
    XTextCharFormat_setForeground(fmt, XTextEdit_textColor(self));
    XTextCharFormat_setBackground(fmt, XTextEdit_textBackgroundColor(self));
    args = XVarList_Create(XVar(XTextCharFormat*, fmt));
    if (!args) {
        XTextFormat_deinit(fmt);
        XFree_System(fmt);
        return (void*)(size_t)XTextEdit_currentCharFormatChanged_signal;
    }
    XObject_emitSignal((XObject*)self,
                       (size_t)XTextEdit_currentCharFormatChanged_signal,
                       args, xte_charFormatSignal_del, NULL,
                       XEVENT_PRIORITY_NORMAL);
    return (void*)(size_t)XTextEdit_currentCharFormatChanged_signal;
}

void* XTextEdit_linkHovered_signal(XTextEdit* self, const char* url)
{
    if (!self || !((XObject*)self)->m_signalSlot)
        return (void*)(size_t)XTextEdit_linkHovered_signal;
    /* 真实发射点在预览态鼠标移动处理（VX_textEdit_mouseMoveEvent）；
       本入口同样可被上层显式调用触发（对标 Qt 信号函数即发射点）。 */
    xte_emitLinkSignal(self,
                       (size_t)XTextEdit_linkHovered_signal,
                       url);
    return (void*)(size_t)XTextEdit_linkHovered_signal;
}

void* XTextEdit_linkActivated_signal(XTextEdit* self, const char* url)
{
    if (!self || !((XObject*)self)->m_signalSlot)
        return (void*)(size_t)XTextEdit_linkActivated_signal;
    /* 真实发射点在预览态鼠标释放处理（VX_textEdit_mouseReleaseEvent）。 */
    xte_emitLinkSignal(self,
                       (size_t)XTextEdit_linkActivated_signal,
                       url);
    return (void*)(size_t)XTextEdit_linkActivated_signal;
}

#endif /* XTEXTEDIT_ON */

#endif /* XGUI_ON */
