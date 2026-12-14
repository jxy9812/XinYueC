/**
 * @file       XTextDocument.h
 * @brief      XTextDocument 富文本文档模型（对标 Qt 6.8 QTextDocument）。
 * @details    块（block）+ 片段（fragment）二级结构：
 *             - 每个 block = 一段文本 + 段落格式（对齐/缩进/**列表级别与
 *               列表三属性**：style/start/numberSuffix——对标 QTextListFormat，
 *               见 XTDListStyle 与块内 listStyleCode/listStart/listSuffixParen）；
 *             - 每个 fragment = 字符范围内联格式（粗/斜/下划线/删除线/
 *               字色/背景色/字体族/字号/上标/下标）；
 *             - setHtml 解析 HTML 渲染子集（内联嵌套上限两层：栈深 3，
 *               三层格式如 <b><i><u> 同时生效）：b/strong、i/em、u、
 *               s/strike/del、
 *               font(color/size)、br（继承对齐）、p/div(align)、
 *               h1-h6、ul/ol/li、a(href)；实体 &amp;/&lt;/&gt;/&quot;/
 *               &apos;/&#39;/&nbsp;/&#NN;；appendHtml 尾部追加同口径；
 *             - toHtml 生成对应 HTML；
 *             - toPlainText/toRawText 导出纯文本（raw 保留块分隔符 U+2029
 *               与 NBSP；plain 按 Qt 归一回 '\n'/空格）；
 *             - 对标 QTextDocument 核心公共 API 全部方法（Qt 6.8）：
 *               modified/revision、metaInformation（含 CssMedia/
 *               FrontMatter 四类）、find（from+FindFlags）、块查询
 *               （firstBlock/lastBlock/findBlock 族）、
 *               maximumBlockCount、clearUndoRedoStacks、
 *               availableUndo/RedoSteps、baseUrl、clone、资源表
 *               （resource/addResource，对标 ResourceType）、
 *               mightBeRichText/convertFromPlainText 命名空间函数
 *               子集，信号含 contentsChange(from,removed,added)。
 *             - **[B4 2026-11-18] 文档级入口补齐**（本文件尾部
 *               「文档级入口补齐」节）：文档**持有布局器**
 *               （setDocumentLayout_ref/_borrow + documentLayout，
 *               块/片段变更经统一出口通知布局器 documentChanged）、
 *               **分页**（pageSize/pageCount 转发布局器）、**打印**
 *               （print：逐页分页绘制 + 纸内页码）、**文档几何**
 *               （size/idealWidth/adjustSize/drawContents）、
 *               **文档级 Markdown**（MarkdownFeature 枚举 + setMarkdown
 *               真解析 + toMarkdown 真序列化）、**帧与对象**
 *               （rootFrame/frameAt/object/objectForFormat）。
 *               逐项的 Qt 6.8 原文出处与本机 Qt 6.8.0 offscreen 探针
 *               锚点见各入口的 @details；**单一撤销命令栈**（2026-11-29
 *               收口：命令式 XAbstractUndoItem 与文本快照同栈同槽位，见
 *               XTextDocument_appendUndoItem 的 @details）、XTextFrame/
 *               XTextObject 的值投影形态）见对应条目的登记。
 * @note       模块总开关 XTEXTDOCUMENT_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XTEXTDOCUMENT_H
#define XTEXTDOCUMENT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XObject.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XString.h"
#include "XImage.h"
#include "XTextOption.h"
#include "XTextFormat.h"

#if XTEXTDOCUMENT_ON

/* [GAP 未实现 2026-11-23] 命令式撤销项前向声明（定义见 XAbstractUndoItem.h）。
 * XAbstractUndoItem.h 不反向包含本头 ⇒ 无重复 typedef 冲突。 */
typedef struct XAbstractUndoItem XAbstractUndoItem;


/**
 * @brief      XTextDocumentLayout 前向声明（文档级布局器；定义见
 *             Src/XGui/Text/XTextDocumentLayout.h）。
 * @details    **本 typedef 是 XTextDocumentLayout 类型的唯一定义处**
 *             （XTextDocumentLayout.h 只定义 `struct XTextDocumentLayout`
 *             本体，不再重复 typedef——避免 C99 下同名 typedef 二次
 *             定义的可移植性隐患）。依赖方向：XTextDocument.h 不含
 *             XTextDocumentLayout.h（后者已含本头 ⇒ 若反向包含即成环），
 *             故文档侧只用指针 + 前向声明，实现文件
 *             （XTextDocument.c）再包含布局器头。
 */
typedef struct XTextDocumentLayout XTextDocumentLayout;

/* XPainter 前置声明（drawContents 形参；定义见 Graphics/XPainter.h；
   同 XTextDocumentLayout.h:117 的同款前置声明口径）。 */
typedef struct XPainter XPainter;

#define XTD_MAX_FRAGMENTS_PER_BLOCK 64
#define XTD_MAX_BLOCKS 256
#define XTD_MAX_RESOURCES 16     /**< 历史常量（旧按名资源表的定长容量；
                                      addResource 自 2026-11-26 起无上限，
                                      仅作兼容引用保留）。 */
/* 〔2026-12-01 AC27〕撤销/重做栈深**无上限**（对标 Qt 6.8 undoStack：
 * qtextdocument_p.h:313 的 `QList<QTextUndoCommand> undoStack` 只增不设限
 * （Qt 6.8.3 实文是 QList；AC27 批曾误写 QVector，2026-12-02 措辞订正），
 * Custom 条目永不因栈深被提前释放）。旧 `XTD_MAX_UNDO_STEPS 50` 定长宏
 * 随定长槽表一并移除：槽表改堆上动态列（m_undoStack 等 20 列指针 +
 * m_undoCapacity/m_redoCapacity 容量），栈满不再丢最老槽。
 * 〔2026-12-02 AC30〕无界是**步数**维度（Qt 等价缺省）；**字节维度**另有
 * 可选预算（setUndoBudgetBytes，X 独有扩展，缺省 0=不限=Qt 无界逐位
 * 等价）：非 0 时超预算丢**最老**步（历史淘汰，不是拒绝新步；至少保
 * 1 步可撤销；Custom 条目被淘汰时析构恰一次）。见
 * XTextDocument_setUndoBudgetBytes 的 @details。 */

/**
 * @brief 撤销栈槽类型（对标 Qt 单一 undoStack 里命令的 kind）。
 * @details `QTextUndoCommand::command` 里与本节相关的两档：文本命令族
 *          （Inserted/Removed/Block…/CharFormatChanged/…）在 X 侧压缩成
 *          **一步整文档快照**；`Custom` 则是 appendUndoItem 挂进来的
 *          QAbstractUndoItem（qtextdocument_p.cpp:1014-1024）。
 *          值序即存储序（m_undoKind 以 uint8_t 承载）。
 */
typedef enum XTDUndoKind
{
    XTDUndoKind_Snapshot = 0, /**< 文本快照槽（m_undoStack 非空）。 */
    XTDUndoKind_Custom = 1    /**< 命令条目槽（m_undoItem 非空）。 */
} XTDUndoKind;

/**
 * @brief 文档层消费的文本格式属性键（**数值逐一对齐 Qt 6.8
 *        qtextformat.h 的 QTextFormat::Property**）。
 * @details 这些键在 `XTextFormat.h` 的 `XTextFormatPropertyId` 里**尚未
 *          枚举**（该枚举只列本子集入口真正落过表的键，且文件头已声明
 *          「未列出的键经 setProperty_value 仍可存取」——表/框架族与图片
 *          扩展族即属此类），故本层给出具名常量，避免实现里散落魔数：
 *          - `FrameMargin` = 0x4001（qtextformat.h:195）：根帧边距，
 *            `QTextDocument::documentMargin` 的**实际载体**
 *            （qtextdocument.cpp:776-790 `format.setMargin(margin)` →
 *            QTextFrameFormat::setMargin 写 FrameMargin）；
 *          - `BlockTrailingHorizontalRulerWidth` = 0x1060
 *            （qtextformat.h:129）：水平线块标记（Markdown 导入
 *            qtextmarkdownimporter.cpp:300 / 导出
 *            qtextmarkdownwriter.cpp:491-493）；
 *          - `ImageTitle` = 0x5001 / `ImageAltText` = 0x5002
 *            （qtextformat.h:239-240）：图片 title/alt（导出
 *            qtextmarkdownwriter.cpp:566-573）。
 * @note 数值以 Qt 6.8.3 原文为准：`0x5000` 是 **ImageName**（资源名，
 *       已由 `XTextFormatProperty_ImageName` 承载），`ImageAltText` 是
 *       **0x5002**（qtextformat.h:240）——两者不可混用。
 */
typedef enum XTextDocumentFormatProperty
{
    /**< 根帧边距（double；Qt FrameMargin，qtextformat.h:195）。 */
    XTextDocumentFormatProperty_FrameMargin = 0x4001,
    /**< 水平线块标记（QTextLength；Qt BlockTrailingHorizontalRulerWidth，
         qtextformat.h:129）。 */
    XTextDocumentFormatProperty_BlockTrailingHorizontalRulerWidth = 0x1060,
    /**< 图片 title（String；Qt ImageTitle，qtextformat.h:239）。 */
    XTextDocumentFormatProperty_ImageTitle = 0x5001,
    /**< 图片 alt（String；Qt ImageAltText，qtextformat.h:240）。 */
    XTextDocumentFormatProperty_ImageAltText = 0x5002
} XTextDocumentFormatProperty;

/** @brief 内联字符格式（对标 QTextCharFormat）。 */
typedef struct XTDCharFormat
{
    XString* fontFamily;     /**< 字体族（对象拥有；空=默认）。 */
    XString* anchorHref;   /**< 超链接（对象拥有；空=无链接）。 */
    uint32_t fgColor;      /**< ARGB。 */
    uint32_t bgColor;      /**< ARGB；0=无背景。 */
    /* [内存治理 2026-10-11] 标志位字：6 个 bool 原分散占 6B（含对齐洞），
       合并后 1 字；字号经 xtd_parseFontSize 钳制 ≤96，uint16_t 足够。 */
    uint32_t bold : 1;
    uint32_t italic : 1;
    uint32_t underline : 1;
    uint32_t strikeOut : 1;
    uint32_t superScript : 1;
    uint32_t subScript : 1;
    /* [基线六行簇 2026-11-30] 三基线 % 字段的「属性已设」位（对标
       QTextCharFormat 的 hasProperty：qtextformat.h:548/:553/:558 的
       getter 只在属性已设时读值，未设回落 50.0 / 100.0/6.0 / 0.0）。
       Qt 逐片段解析链：绘制期 format = defaultTextFormat() 再
       merge(片段格式)（qtextlayout.cpp:2733-2735 + :2690 prepareFormat）
       ⇒ 片段已设 > 文档缺省 > getter 内建回落。本结构以显式位承载
       「已设」，未设位 = 回落文档级标量
       （XTextDocument_superScriptBaseline/...），三值随位携带。 */
    uint32_t superScriptBaselineSet : 1;
    uint32_t subScriptBaselineSet : 1;
    uint32_t baselineOffsetSet : 1;
    /* [SP-05 2026-12-05] 上划线 + 字距/词距「已设」位（Qt 属性键
       FontOverline=0x2006、FontLetterSpacing=0x1FE1、
       FontLetterSpacingType=0x1FE9、FontWordSpacing=0x1FE2，
       qtextformat.h:104-137）。未设位 = 属性未设（字距不参与转换/绘制，
       回落字体缺省 100%/0px）；上划线无「已设」语义（false=无）。
       字距值/类型与词距值见尾部 float 字段。 */
    uint32_t overline : 1;
    uint32_t letterSpacingSet : 1;
    uint32_t letterSpacingAbsolute : 1; /**< 1=绝对 px；0=百分比（100=原样）。 */
    uint32_t wordSpacingSet : 1;
    /* [SP-05b 2026-12-06] capitalization/stretch 属性面（Qt 键
       FontCapitalization=0x1FE0、FontStretch=0x1FEA，qtextformat.h:138/:148）。
       两「已设」位对标 QTextCharFormat::hasProperty：未设 ⇒ 回落文档缺省
       （XFont 缺省 MixedCase/Unstretched），与显式设值可辨。占用保留位 2 位，
       无结构对齐膨胀。 */
    uint32_t capitalizationSet : 1;  /**< 1=片段显式设了大小写模式。 */
    uint32_t stretchSet : 1;         /**< 1=片段显式设了字体拉伸百分比。 */
    uint32_t charFormatFlagsUnused : 17; /**< 保留位。 */
    uint16_t fontPointSize;     /**< 字号（磅），0=默认；解析钳制 ≤96。 */
    /* [基线六行簇 2026-11-30 尾部追加] 三基线百分数（% 字高；仅对应
       *Set 位为 1 时有意义，否则回落文档级标量）。属性键同 Qt：
       TextSuperScriptBaseline=0x2025 / TextSubScriptBaseline=0x2026 /
       TextBaselineOffset=0x2027（qtextformat.h:169-171）。 */
    double superScriptBaseline;  /**< 上标基线%（正=抬高）。 */
    double subScriptBaseline;    /**< 下标基线%（正=下沉）。 */
    double baselineOffset;       /**< 基线偏移%（正上负下，Qt 文档口径）。 */
    /* [SP-05 2026-12-05 尾部追加] 字距/词距值（仅对应 *Set 位为 1 时
       有意义）：letterSpacingValue 百分比档 100=原样 / 绝对档=像素；
       wordSpacingValue 像素。QFont 侧消费：XPainter 逐字形附加
       （XPainter.c painterFontExtraAdvance）、上划线由
       painterDrawStrikeOverline 画（XFont.m_overline）。 */
    float letterSpacingValue;    /**< 字距值（百分比 100=原样 / 绝对 px）。 */
    float wordSpacingValue;      /**< 词距值（px；仅空格字形后附加）。 */
    /* [SP-05b 2026-12-06 尾部追加] 大小写/拉伸值（仅 *Set 位为 1 时有效）。
       capitalization 取 XFont_Capitalization（0..4，同 QFont::Capitalization：
       MixedCase/AllUppercase/AllLowercase/SmallCaps/Capitalize，qfont.h:98-104）；
       stretchValue 为百分比（100=原样，XFont_Stretch 同值域，qfont.h stretch）。
       **可落地子集**：capitalization 的 AllUppercase/AllLowercase 有绘制取字
       消费（xtdl_fragFont → 绘制文本大小写变换）；stretch 只在属性面/桥/
       拷贝/比较往返，X 无字体选面层（qtextengine.cpp 消费点）⇒ 登记 leftover，
       不硬造字形拉伸。 */
    uint32_t capitalization;     /**< XFont_Capitalization；缺省 0=MixedCase。 */
    int      stretchValue;       /**< 字体拉伸百分比；缺省 100=Unstretched。 */
} XTDCharFormat;

/* ===== [基线六行簇 2026-11-30] 片段级三基线访问器（对标
   QTextCharFormat 的 setSuperScriptBaseline/superScriptBaseline/
   setSubScriptBaseline/subScriptBaseline/setBaselineOffset/
   baselineOffset + hasProperty，qtextformat.h:545-558）===== */

/**
 * @brief      设片段级上标基线%（对标 setSuperScriptBaseline→0x2025）。
 * @param      self 目标内联格式；NULL 忽略。
 */
void XTDCharFormat_setSuperScriptBaseline(XTDCharFormat* self, double baseline);

/**
 * @brief      取片段级上标基线%。
 * @details    「属性未设」回落 50.0（qtextformat.h:548 同款内建回落）；
 *             布局绘制期的生效值另按「片段已设 > 文档缺省」合并
 *             （qtextlayout.cpp:2733-2735），见
 *             XTDCharFormat_hasSuperScriptBaseline。
 * @param      self 目标内联格式；NULL 返回 50.0。
 */
double XTDCharFormat_superScriptBaseline(const XTDCharFormat* self);

/**
 * @brief      上标基线是否已设（对标 hasProperty(TextSuperScriptBaseline)）。
 * @param      self 目标内联格式；NULL 返回 false。
 */
bool XTDCharFormat_hasSuperScriptBaseline(const XTDCharFormat* self);

/** @brief 设片段级下标基线%（对标 setSubScriptBaseline→0x2026）。 */
void XTDCharFormat_setSubScriptBaseline(XTDCharFormat* self, double baseline);

/**
 * @brief      取片段级下标基线%。
 * @details    「属性未设」回落 100.0/6.0（qtextformat.h:553 同款）。
 * @param      self 目标内联格式；NULL 返回 100.0/6.0。
 */
double XTDCharFormat_subScriptBaseline(const XTDCharFormat* self);

/** @brief 下标基线是否已设（对标 hasProperty(TextSubScriptBaseline)）。 */
bool XTDCharFormat_hasSubScriptBaseline(const XTDCharFormat* self);

/** @brief 设片段级基线偏移%（对标 setBaselineOffset→0x2027）。 */
void XTDCharFormat_setBaselineOffset(XTDCharFormat* self, double offset);

/**
 * @brief      取片段级基线偏移%。
 * @details    「属性未设」回落 0.0（qtextformat.h:558 同款）；正上负下。
 * @param      self 目标内联格式；NULL 返回 0.0。
 */
double XTDCharFormat_baselineOffset(const XTDCharFormat* self);

/** @brief 基线偏移是否已设（对标 hasProperty(TextBaselineOffset)）。 */
bool XTDCharFormat_hasBaselineOffset(const XTDCharFormat* self);

/** @brief 文本片段（连续相同格式的字符范围）。 */
typedef struct XTDFragment
{
    XString* text;        /**< UTF-8 文本（对象拥有）；图片片段为空串。 */
    XTDCharFormat fmt;
    XImage* image;        /**< 行内图片（对象拥有深拷贝；NULL=文本片段）：
                               经 insertImage/insertImageName 写入；Markdown
                               图片的资源名见下方 imageName（按名资源表
                               查像素，见 XTextDocument_insertImageName）。 */
    /* [§B16 文本格式池 2026-11-16 尾部追加] 片段格式在文档级格式池中的
     * 索引（影子层，渲染路径仍读上方内联 fmt 字段，逐字等价）；
     * -1=未入池（片段新建后由 xtd_fragPoolSync 登记或 clone 重建）。 */
    int32_t m_fmtPoolIndex;
    /* [B2 Markdown 图片 2026-11-17 尾部追加] 图片资源名（对象拥有；
     * NULL/空=编程接口 insertImage 写入的无名图片）。对应 Qt
     * QTextImageFormat::name（qtextformat.cpp 的 ImageName 属性）——
     * Markdown `![alt](url)` 把 url 原样记在这里（qtextmarkdownimporter.cpp:
     * 409-413 `m_imageFormat.setName(detail->src...)`）；`toHtml` 据此
     * 写 `<img src>`，渲染层仍用 image（已解析像素）绘制。 */
    XString* imageName;
    /* [textdoc 2026-11-26 尾部追加] 图片 alt/title（对象拥有；NULL/空=未设）。
     * 对应 Qt QTextImageFormat 的 ImageAltText / ImageTitle 属性
     * （qtextformat.h:239-240，数值见 XTextDocumentFormatProperty）：
     * Markdown 导入 `![alt](url "title")` 的 alt/title 记在这里
     * （title qtextmarkdownimporter.cpp:413、alt :539、insertImage :543），
     * 导出按 qtextmarkdownwriter.cpp:566-572 写
     * `![alt](url "title")`（alt 为空时回落 "image"）。 */
    XString* imageAltText; /**< 图片 alt 文本（Qt ImageAltText=0x5002）。 */
    XString* imageTitle;   /**< 图片 title 文本（Qt ImageTitle=0x5001）。 */
} XTDFragment;

/** @brief 段落对齐（对标 Qt::Alignment）。 */
typedef enum XTDAlignment
{
    XTDAlignment_Left    = 0x01,
    XTDAlignment_Right   = 0x02,
    XTDAlignment_HCenter = 0x04,
    XTDAlignment_Justify = 0x08,
    XTDAlignment_Top     = 0x20,
    XTDAlignment_VCenter = 0x40,
    XTDAlignment_Bottom  = 0x80
} XTDAlignment;

/**
 * @brief 列表样式（对标 QTextListFormat::Style，**数值逐值一致**）。
 * @details 只承载 QTextListFormat 的 Style 枚举（qtextformat.h:730-740：
 *          ListDisc=-1 … ListUpperRoman=-8、ListStyleUndefined=0）。渲染层
 *          按 Qt QTextDocumentLayout::drawList 的同一套分支消费
 *          （qtextdocumentlayout.cpp:2130-2235）：Disc/Circle/Square 画几何
 *          标记（尺寸=行距/3），其余五种画序号文本（QTextList::itemText）。
 * @note    本框架列表按**块**承载（无 QTextList 对象），故 list style 与
 *          「有序位」isOrdered 是两个槽：isOrdered 决定「画序号还是画标记」，
 *          style 决定「序号用哪种进制/标记用哪种形状」。导入器（Markdown /
 *          HTML）两侧恒成对写入，语义与 Qt 的单一 style 等价。
 */
typedef enum XTDListStyle
{
    XTDListStyle_Disc       = -1, /**< 实心圆点（Qt ListDisc）。 */
    XTDListStyle_Circle     = -2, /**< 空心圆圈（Qt ListCircle）。 */
    XTDListStyle_Square     = -3, /**< 实心方块（Qt ListSquare）。 */
    XTDListStyle_Decimal    = -4, /**< 阿拉伯数字（Qt ListDecimal）。 */
    XTDListStyle_LowerAlpha = -5, /**< 小写字母（Qt ListLowerAlpha）。 */
    XTDListStyle_UpperAlpha = -6, /**< 大写字母（Qt ListUpperAlpha）。 */
    XTDListStyle_LowerRoman = -7, /**< 小写罗马数字（Qt ListLowerRoman）。 */
    XTDListStyle_UpperRoman = -8, /**< 大写罗马数字（Qt ListUpperRoman）。 */
    XTDListStyle_Undefined  = 0   /**< 未设（Qt ListStyleUndefined）。 */
} XTDListStyle;

/** @brief XTDBlock::listStyleCode 的两个特殊码（其余 1..8 = |Style|）。 */
#define XTD_LIST_STYLE_CODE_UNSET     0u /**< 未设：渲染层按 isOrdered 回落。 */
#define XTD_LIST_STYLE_CODE_UNDEFINED 9u /**< 显式 ListStyleUndefined：
                                              Qt 语义「该列表无标记」
                                              （qtextdocumentlayout.cpp:
                                              2152-2154 直接 return）。 */

/* ---- [B9/SP-04 2026-12-08] CSS 盒面三属性（margin/padding/line-height）
 * 的承载枚举 ----
 * Qt 口径：CSS margin/padding 经 ValueExtractor::extractBox 落
 * QTextBlockFormat 的 BlockTopMargin 等属性（qcssparser.cpp:528-557），
 * line-height 落 BlockLineHeight（qtexthtmlparser.cpp:1284-1311）。本层
 * 在 XTDBlock 尾部以纯值字段承载（getter 见 XTextDocument_blockMargin
 * 族）；**布局/绘制端不消费**（行距与段距的布局实现属布局 lane），
 * 解析落值先行可查（台账 SP-04 leftover 登记）。 */

/** @brief 盒面边序号（margin/padding 四边；CSS/Qt 展开顺序
 *         top/right/bottom/left，qcssparser.cpp:448-470）。 */
typedef enum XTDBoxSide
{
    XTDBoxSide_Top = 0,
    XTDBoxSide_Right = 1,
    XTDBoxSide_Bottom = 2,
    XTDBoxSide_Left = 3
} XTDBoxSide;

/** @brief 行高类型（Qt QTextBlockFormat::LineHeightTypes 的本层子集：
 *         未设/比例/固定；Qt 的 Minimum/LineDistance 两档本层无消费面，
 *         px 固定值统一落 FixedPx 档）。 */
typedef enum XTDLineHeightType
{
    XTDLineHeightType_Unset = 0,       /**< 未设（回落布局缺省行距）。 */
    XTDLineHeightType_Proportional = 1,/**< 比例：值为百分数（100=单倍）。 */
    XTDLineHeightType_FixedPx = 2      /**< 固定：值为像素。 */
} XTDLineHeightType;

/** @brief 段落（对标 QTextBlock）。 */
typedef struct XTDBlock
{
    XTDFragment fragments[XTD_MAX_FRAGMENTS_PER_BLOCK];
    XString* blockFormat;  /**< 附加块级格式（对象拥有；CSS 类名等）。 */
    int alignment;         /**< XTDAlignment 位组合（位集至 0x80；setter
                                往返任意组合，保留 int）。 */
    /* [内存治理 2026-10-11] 窄整型：片段数 ≤XTD_MAX_FRAGMENTS_PER_BLOCK=64、
       标题级 0..6（h1-h6）——均 ≤255 收 uint8_t；列表缩进级别按 HTML
       嵌套深度，保守保留 int16_t。 */
    int16_t indentLevel;       /**< 列表缩进级别（0=非列表，1 起）。 */
    uint8_t fragmentCount;
    uint8_t headingLevel;      /**< h1-h6，0=普通段落。 */
    /* [内存治理 2026-10-11] 标志位字：列表归属/有序位/新列表位与
       [B5] 列表样式编码/start 有效位/后缀位合并 1 字（9 位已用、23 位保留）。 */
    uint32_t isListItem : 1;       /**< 是否为列表项。 */
    uint32_t isOrdered : 1;        /**< 有序列表（<ol>）。 */
    uint32_t listFresh : 1;        /**< 本层列表的首个列表项（§8.0g5：同层新列表
                                序号重起标记——</ul><ul> 相邻两列表靠它
                                区别于同列表兄弟项；Qt 对应「新 QTextList
                                对象」，渲染层据此把该层序号拉回 start）。 */
    /* [B5 列表属性 2026-11-17] QTextListFormat 的 Style/Start/NumberSuffix
       落进既有保留位（不新增大字段）：Style 取**绝对值**编码
       （|ListDisc|=1 … |ListUpperRoman|=8，0=未设）——Qt 的枚举是 -1..-8
       连续 8 档，**3 bit 装不下「8 档 + 未设」共 9 态**，故收 4 bit；
       Start 的有效位单列 1 bit，因为 0 是合法起始序号（Qt 6.8.0 探针
       `0. a` ⇒ ListStart=0、首项 itemText「0.」），不能用 0 当「未设」。 */
    uint32_t listStyleCode : 4;    /**< XTD_LIST_STYLE_CODE_*：0=未设、
                                        9=显式 Undefined（无标记）、
                                        1=Disc 2=Circle 3=Square 4=Decimal
                                        5=LowerAlpha 6=UpperAlpha
                                        7=LowerRoman 8=UpperRoman。 */
    uint32_t listStartSet : 1;     /**< listStart 有效位（0=未设 ⇒ 取 1）。 */
    uint32_t listSuffixParen : 1;  /**< 有序序号后缀：0='.'（Qt 缺省），
                                        1=')'（Markdown `1)`）。 */
    /* [B2 Markdown 表格 2026-11-17 / B3 容器化] 表格成员位与行列号（复用
       保留位，**不改块结构大小**）：单元格仍按 Qt QTextMarkdownImporter 的
       落盘形态承载——**一个单元格一个块**（qtmi.cpp:292-296
       insertTable(1,1) 后每个 TD/TH 进独立 cell 块，本机 Qt 6.8.0 探针：
       3×2 表 ⇒ blocks=8 = 前导空块 + 6 单元格 + 尾随空块；toPlainText
       单元格之间是 '\n'）。**B3 起行列号/结构的唯一事实源是文档表格容器
       XTDTable（见本结构后段落），这三个块位是容器写出的派生镜像**（只读
       消费：既有 getter 与 toHtml）。8 位槽：行/列 ≤255（XTD_MAX_BLOCKS=256
       自然钳位）。 */
    uint32_t isTable : 1;          /**< 1=本块是表格单元格（容器镜像位）。 */
    uint32_t tableRow : 8;         /**< 单元格行号（0 起；表头行=0；镜像位）。 */
    uint32_t tableCol : 8;         /**< 单元格列号（0 起；镜像位）。 */
    /* [textdoc 2026-11-26] 水平线块（Qt：块格式里
       BlockTrailingHorizontalRulerWidth 属性已设置，qtextformat.h:129；
       导入 qtextmarkdownimporter.cpp:300 建空块后 setBlockFormat；
       导出 qtextmarkdownwriter.cpp:491-493 写 "- - -"）。 */
    uint32_t isHorizontalRule : 1; /**< 1=本块承载一条水平线（导出为
                                        `- - -`；块文本恒空）。 */
    uint32_t blockFlagsUnused : 5; /**< 保留位（1+1+1+4+1+1+1+8+8+1=27 位已用）。 */
    /* [B5 列表属性 2026-11-17] 尾部追加（结构体初值铁律）：列表起始序号
       （对标 QTextListFormat::Start，Qt 6.6+）。listStartSet=0 时无意义。 */
    int16_t listStart;         /**< 列表起始序号（listStartSet 有效时）。 */
    /* [B9/SP-04 2026-12-08 尾部追加（结构体初值铁律：块一律 XMemset 清零
       ⇒ 全 0 = 全未设）] CSS 盒面三属性解析落点（Qt 落 QTextBlockFormat
       的 Block*Margin/LineHeight 属性，qcssparser.cpp:528-557 +
       qtexthtmlparser.cpp:1284-1311）。HTML 导入按块级标签（p/div/h1-h6/
       td/th）与样式表级联两条路写入（xtd_applyCssBoxDeclarations）；
       布局/绘制端不消费（行距段距的布局实现属布局 lane，leftover 登记）。
       margin/padding 单位 px（可负）；line-height 值按类型解释
       （比例档=百分数 100=单倍 / 固定档=px）。 */
    uint16_t marginSetMask;    /**< 位 XTDBoxSide：margin 各边已设。 */
    uint16_t paddingSetMask;   /**< 位 XTDBoxSide：padding 各边已设。 */
    uint8_t lineHeightType;    /**< XTDLineHeightType（0=未设）。 */
    uint8_t blockBoxUnused;    /**< 保留（对齐与后续盒面扩展）。 */
    double lineHeightValue;    /**< 比例档=百分数 / 固定档=px。 */
    double margin[4];          /**< [XTDBoxSide] px（已设边才有效）。 */
    double padding[4];         /**< [XTDBoxSide] px（已设边才有效）。 */
} XTDBlock;

/* ---- [B3 可编辑表格容器 2026-11-17] 对标 QTextTable / QTextTableCell ----
 * B2 只有「块级 isTable 位 + 一单元格一块」的平铺承载，没有容器：
 * 行列号散落在块位里、无单元格定位/结构操作/表格级格式。B3 在文档上补
 * 一张**表格表**（QTextTable 的私有片段索引 → 本层「单元格→块下标」映射）：
 *   - 表格条目：rows/columns、表格级最小格式（border/cellSpacing/
 *     cellPadding/alignment）与 cells 数组（行优先，cells[r*cols+c]）；
 *   - 单元格→块下标：单元格仍由**一个块**承载（保持 B2 探针口径
 *     「一单元格一块」：Qt 6.8.0 offscreen insertTable(2,3) ⇒ blocks=8）；
 *     块下标为 -1 表示该格的承载块已被文本编辑删除（空槽，渲染成空格）；
 *   - **单源纪律**：行列号的唯一事实源是容器；XTDBlock 的 isTable/
 *     tableRow/tableCol 位降为**派生镜像**（只由本层表格代码写），
 *     既有 B2 getter（XTextDocument_blockTableRow 等）与 toHtml 读镜像。
 *   - **块下标重映射**：文档块数组插入/删除（xtd_blockSplitAt、
 *     xtd_removeRangeOp、xtd_enforceMaximumBlockCount）后必须经
 *     xtd_tablesRemapInsert/Remove 同步（对标 Qt QTextTablePrivate::
 *     fragmentAdded/fragmentRemoved 的 dirty 重映射，qtexttable.cpp:361-401）。
 *   - **相邻块不变量**：一张表的单元格块在文档块数组中**行优先连续**；
 *     单元格块上**一律禁止拆块**（不论是否在编辑块内——XTD 无「一格多块」
 *     承载；Qt 允许一格内多段，本层为有界模型边界，见 insertBlockAt 注释）。
 *     Markdown 导入用 XTextDocument_insertBlockAtEnd 在文档尾建格，不走拆块。
 *   - **容量口径（创建/恢复/结构操作同口径）**：行/列 ≤255（镜像位 8 位），
 *     rows*cols ≤ XTD_MAX_BLOCKS=256 的块预算；表尾恒有一个非单元格块
 *     （insertTable / Markdown 导入保证），removeTable 用它做整帧合并。
 *   - **空槽**：跨格文本删除会把被删块的单元格置 -1；删行/删列只删「被删
 *     区间内的活块」，绝不按 num*cols 连续删（否则越过空槽吞邻块/表后段）。
 */
/** @brief 表格单元格（对标 QTextTableCell 的最小承载：指向承载块 + 格格式）。 */
typedef struct XTDTableCell
{
    int blockIndex; /**< 承载块下标；-1=空槽（块已被删除，渲染为空单元格）。 */
    /* [B9 2026-11-18 尾部追加，结构体初值铁律] 单元格字符格式（对标
     * QTextTableCell::format()/setFormat() 返回的 QTextCharFormat，
     * qtexttable.cpp:87/106；复用 XTDCharFormat，不新建格式系统）。
     * **所有权子集契约**：cell 级格式只用 XTDCharFormat 的**纯值字段**
     * （fgColor/bgColor/bold/italic/underline/strikeOut/fontPointSize/
     * superScript/subScript）；fontFamily/anchorHref 两个 XString* 指针
     * 在 API 边界恒被剥成 NULL（见 XTextDocument_setTableCellFormat），
     * 故 cells 数组可安全用 XMemcpy/XMemset 重排、随 XFree_System 整体
     * 释放而不产生字符串泄漏；渲染层直接读这些字段呈现单元格文本。 */
    XTDCharFormat fmt;
    /* [B11 2026-11-19 尾部追加，结构体初值铁律] 合并跨度（对标 Qt 把
     * tableCellRowSpan/tableCellColumnSpan 存在格的 charFormat 上——
     * qtexttable.cpp:168/178 rowSpan()/columnSpan() 读 format()）。
     * **语义**（满格网格模型，Qt grid 是 dirty 重建的稀疏承载，本层每个
     * [r,c] 都有条目）：
     *   - 主格（mergeTableCells 的锚点格）：rowSpan/columnSpan 记跨度
     *     （≥1）；0 = 未设，按 1 读（全部 cells 分配点 XMemset 后天然 0）。
     *   - 被覆盖格（continued）：continued=1、blockIndex=-1（无自己的
     *     承载块）、rowSpan/columnSpan 恒 0；渲染不画边框/内容/底色，
     *     tableCellAt 对其位置返回主格（Qt cellAt 走 grid 直接命中主格，
     *     qtexttable.cpp:548-563）。
     * 纯 int 字段：可安全随 cells 数组 XMemcpy/XMemset 整块搬移。 */
    int rowSpan;     /**< 主格跨行数（0=未设按 1 读）；continued 格恒 0。 */
    int columnSpan;  /**< 主格跨列数（0=未设按 1 读）；continued 格恒 0。 */
    int continued;   /**< 1=被合并覆盖的格（见上）；缺省 0。 */
} XTDTableCell;

/** @brief 表格级最小格式（对标 QTextTableFormat 的像素整数子集）。 */
typedef struct XTDTableFormat
{
    int border;      /**< 边框宽（像素；Qt QTextTableFormat 缺省 1）。 */
    int cellSpacing; /**< 单元格间距（像素；Qt 缺省 0）。 */
    int cellPadding; /**< 单元格内边距（像素；Qt 缺省 4）。 */
    int alignment;   /**< 表格对齐（XTDAlignment 位组合；Qt 缺省 AlignLeft）。 */
    /* [B9 2026-11-18 尾部追加] 表头行数（对标 QTextTableFormat::
     * HeaderRowCount，qtextformat.cpp:3273/3282；Qt 缺省 0）。表头行跨页
     * 时重复呈现，并以分隔线区别于数据行（qtextdocumentlayout.cpp:1111/
     * 1705/2299）。 */
    int headerRowCount;
    /* [B9 2026-11-18 尾部追加] 边框合并（对标 QTextTableFormat::
     * BorderCollapse，qtextformat.cpp:3291/3322；**Qt 6.8 缺省 true**，
     * 6.8 前为 false）。true=相邻单元格共享一条边框（不双线）、cellSpacing
     * 被忽略；false=每格独立描边。 */
    bool borderCollapse;
} XTDTableFormat;

/** @brief 表格容器（对标 QTextTable；cells 行优先，对象拥有）。 */
typedef struct XTDTable
{
    XTDTableCell* cells; /**< rows*columns 个单元格（堆分配，对象拥有）。 */
    int rows;            /**< 行数（≥1）。 */
    int columns;         /**< 列数（≥1）。 */
    int border;          /**< 边框宽（像素）。 */
    int cellSpacing;     /**< 单元格间距（像素）。 */
    int cellPadding;     /**< 单元格内边距（像素）。 */
    int alignment;       /**< 表格对齐（XTDAlignment 位组合）。 */
    /* [B9 2026-11-18 尾部追加] 与 XTDTableFormat 同名的两个字段（持久化的
     * 唯一事实源；格式 getter/setter 与快照序列化都读写这里）。 */
    int headerRowCount;  /**< 表头行数（缺省 0）。 */
    bool borderCollapse; /**< 边框合并（Qt 6.8 缺省 true）。 */
} XTDTable;

/* [B9 编译期布局断言] C99 下 MSVC 不认 _Static_assert，用负数组 typedef：
 * cell 格式必须能整块按值 memcpy（fontFamily/anchorHref 恒 NULL），
 * 且 XTDCharFormat 参与 cells 数组布局——此处仅断言 XTDTableCell 非空且
 * 含 fmt 字段，字段错位/漏加会在两编译器下报 C2118/C2148。 */
typedef char xtd_b9_tablecell_layout_assert[
    (sizeof(XTDTableCell) >= sizeof(int) + sizeof(XTDCharFormat)) ? 1 : -1];
/* [B11 编译期布局断言] 跨度三字段尾部追加：sizeof 必须容纳
 * blockIndex(4) + fmt + rowSpan/columnSpan/continued(12)。字段插位/
 * 漏加会在两编译器下报 C2118/C2148（MSVC C 模式不认 _Static_assert，
 * 负数组 typedef 同效，B9 同款）。 */
typedef char xtd_b11_tablecell_span_assert[
    (sizeof(XTDTableCell) >= sizeof(int) + sizeof(XTDCharFormat) +
     3 * sizeof(int)) ? 1 : -1];

/** @brief 元信息类别（对标 QTextDocument::MetaInformation，数值一致）。 */
typedef enum XTDMetaInformation
{
    XTDMetaInformation_DocumentTitle = 0, /**< 文档标题。 */
    XTDMetaInformation_DocumentUrl   = 1, /**< 文档源 URL。 */
    XTDMetaInformation_CssMedia      = 2, /**< CSS '@media' 选择（Qt 6.3+）。 */
    XTDMetaInformation_FrontMatter   = 3  /**< 前置元材料（Qt 6.8+）。 */
} XTDMetaInformation;

/** @brief 查找选项（对标 QTextDocument::FindFlag，数值一致）。 */
typedef enum XTDFindFlag
{
    XTDFindFlag_Backward         = 0x00001, /**< 反向查找。 */
    XTDFindFlag_CaseSensitively  = 0x00002, /**< 区分大小写（默认不区分）。 */
    XTDFindFlag_WholeWords       = 0x00004  /**< 仅整词匹配。 */
} XTDFindFlag;

/** @brief 撤销/重做栈选择（对标 QTextDocument::Stacks，数值一致）。 */
typedef enum XTDStacks
{
    XTDStacks_UndoStack         = 0x01, /**< 撤销栈。 */
    XTDStacks_RedoStack         = 0x02, /**< 重做栈。 */
    XTDStacks_UndoAndRedoStacks = 0x03  /**< 双栈（默认）。 */
} XTDStacks;

/** @brief 资源类别（对标 QTextDocument::ResourceType，数值一致）。 */
typedef enum XTDResourceType
{
    XTDResourceType_UnknownResource  = 0,
    XTDResourceType_HtmlResource     = 1,
    XTDResourceType_ImageResource    = 2,
    XTDResourceType_StyleSheetResource = 3,
    XTDResourceType_MarkdownResource = 4,
    XTDResourceType_UserResource     = 100
} XTDResourceType;

/** @brief 纯文本转 HTML 的空白模式（对标 Qt::WhiteSpaceMode，数值一致）。 */
typedef enum XTDWhiteSpaceMode
{
    XTDWhiteSpaceMode_Normal = 0, /**< 对标 Qt::WhiteSpaceNormal。 */
    XTDWhiteSpaceMode_Pre    = 1  /**< 对标 Qt::WhiteSpacePre
                                       （convertFromPlainText 默认）。 */
} XTDWhiteSpaceMode;

/** @brief 按名资源条目（resource/addResource 的存储子集）。
 * @details 表键 = **addResource 的 name 原值（未解析）**（对齐 Qt
 *          `resources` 的 `QMap<QUrl, QVariant>` 键：`d->resources.insert
 *          (name, resource)` 存的就是传入的 QUrl 原值，qtextdocument.cpp:
 *          2189-2194 / qtextdocument_p.h:336）；查询侧 `resource()` 才做
 *          `d->baseUrl.resolved(name)` 解析（qtextdocument.cpp:2154）⇒
 *          带 baseUrl 时登记相对名是「登记了查不到」（解析后的 URL 与登记
 *          键不同），清 baseUrl 后同一相对名可查到。同名不同 type 是
 *          **同一条目**（后写覆盖），条目占用只看 name 非 NULL，判断不
 *          依赖 type。Qt 用 QVariant 承载载荷、resource() 原样返回（与
 *          查询 type 无关）；本层载荷只有图像/文本两种形态，故命中形态
 *          由载荷字段决定。
 */
typedef struct XTDResource
{
    int type;        /**< 登记时的 XTDResourceType（**仅记录**：不参与键与
                          查询——Qt 侧 addResource 的 type 是 Q_UNUSED；
                          0 也照常可登记，占用判定看 name）。 */
    XString* name;   /**< 资源键（**addResource 的 name 原值 UTF-8**，未按
                          baseUrl 解析；对象拥有）。 */
    XString* text;   /**< 文本型资源内容（对象拥有；图片资源为 NULL）。 */
    XImage* image;   /**< 图片资源（对象拥有深拷贝；文本资源为 NULL）。 */
} XTDResource;

/**
 * @brief      加载缓存条目（loadResource 的**独立缓存表**；对标 Qt
 *             QTextDocumentPrivate::cachedResources——`QMap<QUrl, QVariant>`，
 *             与 addResource 写入的 `resources`（同为 `QMap<QUrl, QVariant>`）
 *             是**两张分立的表**，qtextdocument_p.h:336-337）。
 * @details    loadResource 的读盘/抓取/解码结果落**本表**（框架 XVector
 *             值容器、无上限，Qt 的 cachedResources 同样无上限），不再占用
 *             按名资源表——按名资源表（m_resources，同为 XVector）自
 *             2026-11-26 起也**无上限**（对齐 Qt `resources` 的 QMap 语义），
 *             只承载 addResource 的用户登记项，但**不再**兼任加载缓存
 *             （B5 根修：B3 批两表合一，装满后 addResource 静默丢弃、同
 *             URL 反复重读）。
 *             **缓存键是解析后的 URL**（对齐 Qt：`QTextDocument::resource`
 *             先用 `d->baseUrl.resolved(name)` 求键再查
 *             resources/cachedResources，qtextdocument.cpp:2154）：相对名在
 *             入口处按本文档 baseUrl 解析（目录型 base 直接拼、文件型 base
 *             去末段，等价 QUrl::resolved 的 `file:///tmp/a/ + x.png` =
 *             `file:///tmp/a/x.png`、`/tmp/a + x.png` = `/tmp/x.png`，
 *             本机 Qt 6.8.0 探针逐条实测）；无 scheme 的绝对路径按原样
 *             作键（Qt 会继承 base 的 scheme 前缀，本层不继承——同一文件
 *             以 `/x.png` 与 `file:///x.png` 两种写法引用会产生两个缓存
 *             条目，只多占一条、不会错误命中，差异已登记）。因此
 *             setBaseUrl 无需清缓存：换 base 后求出的键不同，旧条目不会被
 *             错误命中（Qt 同样不在 setBaseUrl 里清 cachedResources）。
 *             **type 不参与 resource() 的缓存查询**（Qt 的缓存键只有 URL，
 *             一个 URL 一条；本层条目仍带 type 字段并以 (type,url) 做
 *             loadResource 的二次加载去重——B5 登记差异——而 resource()
 *             的缓存步经 XTextDocument.c 的 xtd_loadCacheFindUrl **只按
 *             URL** 命中，命中形态看载荷字段，对齐 Qt 回 QVariant 不看
 *             查询 type）。
 *             条目三态：
 *             - image 非 NULL ⇒ 图像命中（loadResource 返回借用）；
 *             - text 非 NULL ⇒ 文本命中（loadResource 返回借用 UTF-8）；
 *             - image/text 皆 NULL 且 rawBytes 非空 ⇒ 「已尝试但解码失败」
 *               备忘录（Qt qtextdocument.cpp:2334-2352：loadFromData 失败后
 *               `r` 仍是那份非空 QByteArray，随后**照样**
 *               `d->cachedResources.insert(name, r)` ⇒ 同一 URL 的
 *               loader/fetcher 只被调一次；本机 Qt 6.8.0 探针计数=1）——
 *               查询仍判未命中（占位），但不再重抓/重读。
 *             生命周期（对齐 Qt）：
 *             - **clear() 清本表**（Qt d->clear()：qtextdocument_p.cpp:239
 *               `cachedResources.clear()`）；addResource 登记的 resources
 *               表**不动**（clear 后用户登记仍可查）；
 *             - **clone() 不拷贝本表**（Qt clone：qtextdocument.cpp:348
 *               `priv->cachedResources.clear()`——副本缓存为空、按需重建）；
 *             - 析构成对释放（结构体初值铁律：init 整块 XMemset 清零、
 *               deinit 逐条释放 + 容器释放）。元素析构由 XVector 的
 *               DataDeinit 回调承担（与 m_formatPool 同款）。查找为线性
 *               扫描（缓存条目量级小；Qt 的 cachedResources 是 QMap 树查找，
 *               命中语义一致、复杂度不同，已登记）。
 */
typedef struct XTDLoadCacheEntry
{
    XString* url;      /**< 缓存键（URL 原文 UTF-8；对象拥有）。 */
    int type;          /**< XTDResourceType（0=空槽）。 */
    XImage* image;     /**< 解码成功的图像（对象拥有；NULL=无）。 */
    XString* text;     /**< 文本型载荷（对象拥有；NULL=无）。 */
    uint8_t* rawBytes; /**< 原始字节备忘录（对象拥有；仅「已尝试」条目非空）。 */
    int rawSize;       /**< rawBytes 字节数（备忘录条目 >0）。 */
} XTDLoadCacheEntry;

/**
 * @brief      资源提供者回调（对标 QTextDocument::resourceProvider() 承载的
 *             QAbstractTextDocumentLayout::ResourceProvider 函数对象；Qt 以
 *             QVariant 携带，C 侧收成普通函数指针 + userData）。
 *
 * @param userData 注册时携带的用户数据（原样回传；本层不拥有、不释放）。
 * @param type XTDResourceType（与 XTextDocument_resource 的 type 同值）。
 * @param url 请求的资源名（UTF-8；非 NULL 且非空串）。
 * @return ImageResource 返回 const XImage*（**借用**：即用即取，不转交
 *         所有权、**不写入文档资源表**，随提供者自己的生命周期失效）；
 *         文本型资源返回 const char*（借用，UTF-8）；无法提供返回 NULL。
 */
typedef const void* (*XTDResourceProviderFunc)(void* userData, int type,
                                               const char* url);

/**
 * @brief      资源抓取回调（远程/自定义 scheme 的字节级 hook；对标
 *             QTextDocument::loadResource 的「父对象可 override」能力，
 *             qtextdocument.cpp:2275-2305——Qt 允许外部载荷提供者把 URL
 *             解析成字节，本框架**不含 HTTP 栈**，故把「远程抓取」收成
 *             一个可注册回调：字节由调用方（应用层）自备网络栈取得）。
 *
 * @param userData 注册时携带的用户数据（原样回传；本层不拥有、不释放）。
 * @param type XTDResourceType（ImageResource 时字节按图像解码）。
 * @param url 请求的资源名（UTF-8；非 NULL 且非空串）。
 * @param outData 输出字节指针（**借用**：回调拥有该缓冲，返回 false 时
 *                本层不解引用；本层当拍解码/拷贝完毕后即视为归还，
 *                回调可在下一次调用时复用/释放）。
 * @param outSize 输出字节数（>0 才算取到）。
 * @return 取到字节返回 true；无法提供返回 false（此后按「缺资源」处理）。
 */
typedef bool (*XTDResourceFetcherFunc)(void* userData, int type,
                                       const char* url,
                                       const uint8_t** outData,
                                       int* outSize);

/**
 * @brief Markdown 特性位（对标 QTextDocument::MarkdownFeature，
 *        **数值逐值对齐 Qt 6.8.3 原文** qtextdocument.h:116-120）。
 * @details Qt 6.8 的枚举只有三项（本框架同）：
 *        - MarkdownNoHTML = 0x0020 | 0x0040 = **0x60**（禁 HTML 块/行内）；
 *        - MarkdownDialectCommonMark = **0**（纯 CommonMark）；
 *        - MarkdownDialectGitHub = 0x0004|0x0008|0x0400|0x0100|0x0200|
 *          0x0800|0x4000|0x100000 = **0x104F0C**（GitHub 档：宽容自动
 *          链接/表格/删除线/任务列表/www 自动链接/下划线/前置元材料）。
 *        **与任务书给定值的差异（以 Qt 原文为准）**：任务书列出的
 *        MarkdownDialectMarkdown=1 / GitHub=2 / GitHubWeb=4 /
 *        CommonMark=8 / RST=16 / Text=32 / MarkdownFormatDefault=8191
 *        在 Qt 6.8.3 原文（qtextdocument.h:116-120）与本机 Qt 6.8.0
 *        二进制中**均不存在**（全树 grep 无 RST/Text 档）；Qt 6.8 只有
 *        CommonMark / GitHub 两档 + NoHTML 一位。故本枚举按 Qt 原文取
 *        值，不臆造不存在的档位（凭空造枚举＝半成品）。
 * @note    数值与 `XMarkdownFeature`（XMarkdownParser.h）同源：GitHub 档
 *          含 Tables 位（0x0100），本框架解析器据此解析 GFM 管道表格。
 */
typedef enum XTextDocumentMarkdownFeature
{
    /**< 禁 HTML（Qt MarkdownNoHTML = 0x0020|0x0040）。 */
    XTextDocumentMarkdownFeature_NoHTML = 0x0020 | 0x0040,
    /**< 纯 CommonMark 档（Qt MarkdownDialectCommonMark = 0）。 */
    XTextDocumentMarkdownFeature_DialectCommonMark = 0,
    /**< GitHub 档（Qt MarkdownDialectGitHub = 0x104F0C）。 */
    XTextDocumentMarkdownFeature_DialectGitHub =
        0x0004u | 0x0008u | 0x0400u | 0x0100u | 0x0200u | 0x0800u |
        0x4000u | 0x100000u
} XTextDocumentMarkdownFeature;

/**
 * @brief 文本帧（对标 QTextFrame 的**最小值投影**）。
 * @details Qt 的 QTextFrame 是 QObject 子类（带 frameFormat/childFrames/
 *          迭代器/父帧链）；本框架的文档模型**无帧树**（块为唯一层级），
 *          故本类型是**纯值投影**：只承载「帧覆盖的文档区间 + 归属表格」。
 *          - 根帧（rootFrame）：覆盖全文（position=0、length=全文长）；
 *          - 表格帧：覆盖该表格的全部单元格块（position=表首格起点、
 *            length=表内字符长）。
 * @note    形态差异（已登记）：本类型**不可变值**、无虚表、无子帧迭代器、
 *         无 frameFormat 读写；frameAt 只返回根帧或表格帧两种。
 */
typedef struct XTextFrame
{
    int m_position;   /**< 帧起点（文档字符位置）。 */
    int m_length;     /**< 帧长度（UTF-8 字节数；含块分隔符口径同
                            characterCountBytes）。 */
    int m_tableIndex; /**< 表格索引（文档表格容器）；-1 = 根帧。 */
} XTextFrame;

/**
 * @brief 文本对象（对标 QTextObject 的**最小值投影**）。
 * @details Qt 的 QTextObject 是 QObject 子类（带 format()/objectType()/
 *          绘制处理器注册）；本框架无对象处理器体系，故本类型是**纯值
 *          投影**：描述「文档里的一段对象化内容」——
 *          - 图片片段（XTDFragment.image 非空）→ m_type = 1（Qt
 *            QTextFormat::ObjectType 的 ImageObject，qtextformat.h:330）；
 *          - 表格单元格（XTDBlock.isTable）→ m_type = 3（Qt 的
 *            TableCell 由 QTextTableCell 承载，本框架以「单元格块」
 *            近似，见 m_tableIndex/m_row/m_col）。
 * @note    形态差异（已登记）：本类型不可变值、无虚表、无 format() 读回
 *         （格式信息由 m_type + 表格三元组承载）。
 */
typedef struct XTextObject
{
    int m_objectIndex; /**< 对象索引（文档内自 0 起连续编号）。 */
    int m_type;        /**< 对象类型（1=ImageObject；3=TableCell 近似）。 */
    int m_position;    /**< 对象所在字符位置（UTF-8 字节位置空间）。 */
    int m_length;      /**< 对象长度（UTF-8 字节数）。 */
    int m_tableIndex;  /**< 归属表格索引；-1 = 非表格对象。 */
    int m_row;         /**< 表格对象行号；-1 = 非表格对象。 */
    int m_col;         /**< 表格对象列号；-1 = 非表格对象。 */
} XTextObject;

XCLASS_DEFINE_BEGING(XTextDocument)
XCLASS_DEFINE_EXTEND_END(XTextDocument, XObject)

typedef struct XTextDocument
{
    XObject m_base;        /**< 基类成员；必须是第一个。 */

    /* ---- 8 字节对齐组：指针 / 快照栈 / 值类型（对齐分组前移，消除原
     *      布局 0x81/0x21c/0x3b4/0x3e7/0x3f4 空洞；成员访问一律按名，
     *      无位置初始化/offsetof 依赖） ---- */
    XTDBlock* m_blocks;    /**< 块数组（堆分配）。 */
    /* 撤销/重做栈槽表（实例持有；此前为全局静态，多文档互相污染）。
     * 〔2026-12-01 AC27〕定长数组改**堆上动态列**（无界栈深，对标 Qt 无界
     * undoStack）：每列 m_undoCapacity/m_redoCapacity 个槽，随压栈倍增扩容；
     * 指针为 NULL、容量 0 = 尚未使用（撤销被禁用/一次都没编辑过 ⇒ 零常驻
     * 开销；旧定长表无论用不用都占 ~4.3KB 结构体空间）。 */
    char** m_undoStack;    /**< 撤销侧文本快照列（快照串堆指针；Custom 槽恒 NULL）。 */
    char** m_redoStack;    /**< 重做侧文本快照列。 */
    XString* m_title;      /**< 文档标题（对象拥有；metaInformation 0）。 */
    XString* m_url;        /**< 文档源 URL（对象拥有；metaInformation 1）。 */
    XString* m_cssMedia;   /**< CSS '@media' 选择（对象拥有；metaInformation 2）。 */
    XString* m_frontMatter;/**< 前置元材料（对象拥有；metaInformation 3）。 */
    XString* m_baseUrl;    /**< baseUrl 属性（对象拥有；独立于 DocumentUrl
                                元信息，对标 Qt d->baseUrl 分立存储）。 */
    XString* m_defaultStyleSheet; /**< defaultStyleSheet 属性（对象拥有；
                                       缺省空串；对标 setDefaultStyleSheet）。 */
    XTDCharFormat m_defaultFormat; /**< 每文档默认字符格式（对标 defaultFont
                                        属性的字符格式子集；此前为全局静态，
                                        多文档互相污染）。 */
    XVector* m_resources;      /**< 按名资源表（对标 addResource/resource；
                                   元素 = XTDResource 值，惰性创建，**无上限**
                                   ——Qt 的 resources 是 `QMap<QUrl, QVariant>`，
                                   qtextdocument_p.h:336。容器用
                                   框架 XVector，元素析构走 DataDeinit 回调，
                                   不手写动态数组；2026-11-26 起取代旧的
                                   16 条定长数组 + 表满丢弃语义）。 */
    XTDResourceProviderFunc m_resourceProvider; /**< 每文档资源提供者（借用
                                                     回调；查表未命中时回落；
                                                     NULL=不回落本层）。 */
    void* m_resourceProviderUserData; /**< 资源提供者用户数据（原样回传；
                                           本层不拥有、不释放）。 */

    /* ---- 4 字节对齐组：计数与游标 ---- */
    int m_blockCount;      /**< 块数。 */
    int m_capacity;        /**< 块数组容量。 */
    int   m_undoTop;
    int   m_redoTop;
    int m_undoCapacity;    /**< 撤销侧槽表容量（各列槽数；0=未建立）。
                                〔2026-12-01 AC27〕无界栈深：随压栈倍增
                                （16→32→…），只在扩容失败（OOM）时降级丢
                                最老槽（xtd_dropOldestUndoSlot）。 */
    int m_redoCapacity;    /**< 重做侧槽表容量（同上）。 */
    int m_modified;        /**< 修订计数（对标 revision()；每次内容变化递增）。 */
    int m_maximumBlockCount;   /**< 块数上限（0=不限，对标 maximumBlockCount 默认 0）。 */
    int m_emittedBlockCount;   /**< blockCountChanged 去重发射的上次块数。 */
    int m_emittedCharCount;    /**< contentsChange removed/added 计算基准。 */
    /* ---- 本次变更的精确 contentsChange 区间（对标 Qt finishEdit 的
       documentChange）——由知道确切区间的入口在「模型已改、发射前」登记
       （appendBlock/addFragment/clear/setPlainText/块数上限裁剪）；未登记
       的入口（HTML 解析、撤销快照恢复、格式变更）退回全量汇总口径。 ---- */
    int m_changeFrom;          /**< 精确变更起点（文档字符位置）。 */
    int m_changeRemoved;       /**< 精确移除字符数。 */
    int m_changeAdded;         /**< 精确新增字符数。 */
    int m_cursorPosition;  /**< 光标位置（字符索引；默认 0）。 */
    int m_defaultCursorMoveStyle; /**< defaultCursorMoveStyle（0=LogicalMoveStyle
                                       缺省 / 1=VisualMoveStyle；对标 Qt 枚举值）。 */
    double m_documentMargin;   /**< documentMargin（默认 4.0；负值原样保存，
                                    本机 Qt 探针 -3 往返成立）。 */
    double m_indentWidth;      /**< indentWidth（默认 40.0；负值原样保存）。 */
    double m_textWidth;        /**< pageSize().width() 存储（Qt：textWidth() ==
                                    pageSize().width()，见 qtextdocument.cpp 的
                                    textWidth/setTextWidth；默认 -1.0 = 未设置）。 */

    /* ---- 1 字节标志组（尾部填充）[内存治理 2026-10-11] 4 个 bool 并入
       1 个 uint32_t 字（对标 XObject 位域风格） ---- */
    uint32_t m_undoRedoEnabled : 1;
    uint32_t m_modifiedFlag : 1;   /**< modified 属性（对标 isModified；默认 false）。 */
    uint32_t m_wasUndoAvailable : 1;   /**< undoAvailable 边沿检测（Qt wasUndoAvailable）。 */
    uint32_t m_wasRedoAvailable : 1;   /**< redoAvailable 边沿检测（Qt wasRedoAvailable）。 */
    uint32_t m_layoutEnabled : 1;      /**< layoutEnabled（默认 true；对标
                                            QTextDocument::isLayoutEnabled 缺省）。 */
    uint32_t m_changeValid : 1;        /**< 本次变更是否登记了精确 contentsChange 区间。 */
    /* useDesignMetrics 位已并入 m_textOption.m_useDesignMetrics（Qt 的
       useDesignMetrics 就是 defaultTextOption 的 design 位，单源化，
       qtextdocument.cpp useDesignMetrics/setUseDesignMetrics）。 */
    /* [B4 2026-11-18] 布局器所有权位（复用既有保留位，**不新增字段**）：
       1 = 文档拥有 m_layout（析构时释放；setDocumentLayout_ref 接管语义
       同 Qt setDocumentLayout「旧布局器被删除」）；0 = 借用（外部持有，
       文档不释放、也不置空）。 */
    uint32_t m_layoutOwned : 1;
    uint32_t m_textDocFlagsUnused : 25; /**< 保留位。 */

    /* ---- §B16 有界子集（2026-11-15，尾部追加；本结构无位置初始化器依赖） ---- */
    XTextOption m_textOption;   /**< defaultTextOption（对标 Qt d->defaultTextOption；
                                     缺省 = QTextOption() 后按 QTextDocumentPrivate
                                     构造改设 tabStopDistance=80、wrapMode=
                                     WrapAtWordBoundaryOrAnywhere）。 */
    double m_pageHeight;        /**< pageSize().height()（Qt 缺省 QSizeF(-1,-1)）。 */
    double m_superScriptBaseline; /**< superScriptBaseline（% 字高；缺省 50.0）。 */
    double m_subScriptBaseline;   /**< subScriptBaseline（缺省 100.0/6.0）。 */
    double m_baselineOffset;      /**< baselineOffset（缺省 0.0）。 */
    /* ---- §B16 文本格式池与内容脏标记（2026-11-16，尾部追加） ---- */
    XVector* m_formatPool;      /**< 片段格式池（惰性创建；元素 XTextFormat
                                     值对象，等价 Qt QTextFormatCollection 的
                                     去重格式集合——片段按 m_fmtPoolIndex
                                     复用同一条目；池条目一旦分配不复回收，
                                     对齐 Qt formats[] 的「空洞保留」口径）。 */
    int m_dirtyFrom;            /**< 内容脏区起点（对标 Qt docChangeFrom；
                                     -1=无脏区）。 */
    int m_dirtyOldLength;       /**< 脏区旧长度（对标 docChangeOldLength）。 */
    int m_dirtyLength;          /**< 脏区长度（对标 docChangeLength）。 */

    /* ---- W2-a 光标编辑与撤销元数据（2026-11-16，尾部追加；本结构无位置
     *      初始化器依赖，init 的整块 XMemset 已显式清零——MSVC /RTC1 铁律） ---- */
    int m_editBlockDepth;       /**< 编辑块嵌套深度（对标 Qt
                                     QTextDocumentPrivate::editBlock 层级）。 */
    int m_editBlockFrom;        /**< 块内挂起变更合并区间起点（块内多次编辑按
                                     Qt documentChange 公式合并；endEditBlock
                                     时作为一次 contentsChange 发出）。 */
    int m_editBlockOldLen;      /**< 块内挂起变更旧长（对标 docChangeOldLength）。 */
    int m_editBlockLen;         /**< 块内挂起变更新长（对标 docChangeLength）。 */
    int m_editBlockPending;     /**< 挂起区间有效标志（0=块内尚无编辑）。 */
    int m_editBlockEdits;       /**< 本编辑块内的编辑次数（0=空块——endEditBlock
                                     不发信号、不占撤销步，Qt 同口径）。 */
    int m_editBlockOpIns;       /**< 本编辑块的插入侧光标口径（XTDUndoOp；
                                     首个插入编辑的口径；纯删除块不用）。 */
    int m_editBlockOpRem;       /**< 本编辑块的删除侧光标口径（首个删除编辑
                                     的口径；纯插入块不用）。 */
    int m_editBlockSnapshot;    /**< 块开始时是否压了占位快照（0=没压——
                                     撤销禁用或压栈失败（OOM 降级））。 */
    /* 撤销/重做元数据：每步快照的变更区间与光标口径（快照本身只有文本，
     * 光标映射需要「这步改了哪、方向、光标归属」——Qt 由命令自带，快照制
     * 在此补挂平行数组）。一步编辑在 Qt 是至多两条命令（Removed+Inserted，
     * 各带自己的 Operation），undo/redo 按命令序做**两次**光标调整
     * （undo：先摘除新增（opIns）、再回填删除（opRem）；redo 对称）——
     * 本机 Qt 6.8.0 探针 R1/R2（替换选区两方向）实测一致。op = None(0xFF)
     * 的槽位（既有入口的纯文本快照）不动光标——旧行为不变。 */
    /* 〔2026-12-01 AC27〕各列改堆上动态数组（槽数 = 对应侧 Capacity；与
     * 快照列同扩容同寿命——xtd_clearUndoRedoArrays 整列释放）。 */
    int* m_undoMetaFrom;
    int* m_undoMetaRemoved;
    int* m_undoMetaAdded;
    uint8_t* m_undoMetaOpIns;
    uint8_t* m_undoMetaOpRem;
    int* m_redoMetaFrom;
    int* m_redoMetaRemoved;
    int* m_redoMetaAdded;
    uint8_t* m_redoMetaOpIns;
    uint8_t* m_redoMetaOpRem;

    /* ---- [B3 表格容器 2026-11-17，尾部追加]（结构体初值铁律：init 整块
     *      XMemset 清零，deinit 成对释放。位置初始化器禁止使用本结构） ---- */
    XTDTable* m_tables;       /**< 表格表（堆分配，逐条 cells 亦为本对象拥有）。 */
    int m_tableCount;         /**< 已用表格数。 */
    int m_tableCapacity;      /**< 表格表容量（扩容失败即操作失败，不半途）。 */
    /* 撤销/重做快照的表格载荷（与 m_undoStack/m_redoStack 同槽位平行：
     * 文本快照只承载块文本，结构/行列/表格格式由这两列回放；NULL=该步
     * 没有表格状态——undo 后表格表清空。载荷为 xtd_tablesSerialize 产出的
     * 堆字节块，布局见 XTextDocument.c）。 */
    char** m_undoTables;
    char** m_redoTables;

    /* ---- [B3 阶段 2 资源抓取 hook 2026-11-17，尾部追加]（结构体初值铁律：
     *      init 整块 XMemset 清零；回调/userData 均为借用，本层不拥有） ---- */
    XTDResourceFetcherFunc m_resourceFetcher; /**< 远程/自定义 scheme 的
                                                   字节抓取回调（NULL=未注册，
                                                   远程 URL 维持原文占位）。 */
    void* m_resourceFetcherUserData; /**< 抓取回调用户数据（原样回传）。 */

    /* ---- [B4 文档级入口 2026-11-18，尾部追加]（结构体初值铁律：init 整块
     *      XMemset 清零，deinit 成对释放。位置初始化器禁止使用本结构） ---- */
    XTextDocumentLayout* m_layout;  /**< 文档级布局器（对标 Qt
                                          QTextDocument::documentLayout；
                                          **默认自建**（init 时创建并绑定本
                                          文档）；NULL = 尚未创建/已被置空）。
                                          所有权见 m_layoutOwned。 */

    /* ---- [B5 mdres 加载缓存 2026-11-18，尾部追加]（结构体初值铁律：init
     *      整块 XMemset 清零，deinit 成对释放。位置初始化器禁止使用本结构） ---- */
    XVector* m_loadCache;             /**< 加载缓存（元素 XTDLoadCacheEntry 值；
                                           惰性创建；对标 Qt d->cachedResources，
                                           与 addResource 的 m_resources
                                           **分立**、无上限；clear 时清空、
                                           析构时整体释放。容器用框架 XVector
                                           （元素析构走 DataDeinit 回调），
                                           不手写动态数组）。 */

    /* ---- [B6 文档锚点表 2026-11-18，尾部追加]（结构体初值铁律：init 整块
     *      XMemset 清零，deinit 成对释放。位置初始化器禁止使用本结构） ---- */
    XVector* m_anchors;               /**< 文档锚点表（元素 XTDAnchorEntry 值，
                                           XTextDocument.c 内定义：名称 XString +
                                           文档字符位置；惰性创建）。HTML 解析
                                           （setHtml/appendHtml）在 `<a name>`
                                           与任意起始标签的 `id` 处登记——口径
                                           对齐 Qt 6.8 qtexthtmlparser.cpp:
                                           1759-1761（Html_a 的 name）与
                                           :1907-1910（通用 id 设 AnchorName）；
                                           重复名取**首个**（Qt
                                           QWidgetTextControl::anchorPosition
                                           按文档顺序扫描、先命中先返回，
                                           qwidgettextcontrol.cpp:3116-3141）。
                                           XTextDocument_clear / 整篇重装
                                           （xtd_clearBlocksOnly）清空、析构
                                           整体释放。容器用框架 XVector（元素
                                           析构走 DataDeinit 回调），不手写
                                           动态数组。 */
    /* ---- [text-document 2026-11-29 单栈收口] 命令式撤销项**并入快照栈**
     *      （对标 QTextDocumentPrivate 的单一 undoStack：
     *      appendUndoItem 压入 `QTextUndoCommand::Custom`，
     *      qtextdocument_p.cpp:1009-1024；与文本命令同栈、同 undoState
     *      游标）。`m_undoKind[i]/m_undoItem[i]` 与
     *      `m_undoStack[i]/m_undoTables[i]/m_undoMeta*[i]` **同槽位平行、
     *      同一寿命**：压栈、栈满移位、弹栈、清栈四路必须成对搬运——
     *      漏搬一条 = 条目指针悬垂/重复释放。
     *      〔2026-12-01 AC27〕各槽列改堆上动态数组（槽数 = 对应侧
     *      Capacity，倍增扩容、清栈整列释放）：栈深无上限（Qt undoStack
     *      无界同款），「栈满移位」只在扩容失败（OOM）兜底时可达。
     *      kind=0（XTD_UNDO_KIND_SNAPSHOT）= 文本快照槽（m_undoItem 恒
     *      NULL）；kind=1（XTD_UNDO_KIND_CUSTOM）= 命令条目槽
     *      （m_undoStack 恒 NULL，条目由文档拥有）。
     *      m_undoGroup/m_redoGroup 是**编辑块归步**
     *      （对标 `QTextUndoCommand::block_part`，qtextdocument_p.cpp:1018）：
     *      同一 beginEditBlock 内压的槽共享一个组号（>0），undo/redo
     *      一次消费整组（Qt undoRedo 的 inBlock 循环，:980-990）；
     *      0 = 独立一步。组号由 m_undoGroupSeq 单调发号。
     *      结构体初值铁律：init 整块 XMemset 清零 ⇒ 各列指针 NULL、容量 0、
     *      kind 无从谈起即「无命令条目」的干净初态（列随首次压栈建立）。
     *      ---- */
    uint8_t* m_undoKind;   /**< 撤销侧槽类型列（XTD_UNDO_KIND_*）。 */
    uint8_t* m_redoKind;   /**< 重做侧槽类型列。 */
    XAbstractUndoItem** m_undoItem; /**< kind=Custom 的条目列（文档拥有）。 */
    XAbstractUndoItem** m_redoItem; /**< 重做侧条目列。 */
    int* m_undoGroup;      /**< 撤销侧编辑块组号列（0=独立一步）。 */
    int* m_redoGroup;      /**< 重做侧编辑块组号列。 */
    int m_undoGroupSeq;      /**< 组号发号器（单调递增；0 保留给「独立一步」）。 */
    int m_editBlockGroup;    /**< 当前编辑块的组号（beginEditBlock 发号；
                                  0 = 当前不在可归步的编辑块内）。 */
    int m_editBlockCustom;   /**< 本编辑块内入栈的 Custom 条目数（endEditBlock
                                  据此补发一次 undoCommandAdded——Qt
                                  qtextdocument_p.cpp:1164-1168 的
                                  `wasBlocking && block_part` 口径）。 */
    int m_editBlockSnapshotSlot; /**< 本编辑块压下的文本快照槽下标（-1=没压）。
                                      **必须记槽位而非用栈顶**：块内
                                      appendUndoItem 会在快照之上再压条目，
                                      栈顶不再属于文本快照。 */

    /* ---- [textdoc 2026-11-26 尾部追加] 根帧格式（对标 Qt 的
     *      QTextDocumentPrivate::rtFrame->frameFormat()；
     *      qtextdocument_p.cpp:1416-1421 根帧惰性创建时
     *      `defaultRootFrameFormat.setMargin(documentMargin)`）。
     *      **documentMargin 的实际载体**：documentMargin 标量是读数事实源，
     *      setDocumentMargin 同拍把 FrameMargin 写进本格式（Qt
     *      qtextdocument.cpp:776-790 `format.setMargin(margin);
     *      root->setFrameFormat(format)`）。类型恒 FrameFormat（Qt 探针
     *      frameType=5），缺省 FrameMargin=4.0。
     *      结构体初值铁律：init 整块 XMemset 后 XTextFormat_init + 设
     *      FrameMargin；deinit/XTextDocument_clear 成对复位。 */
    XTextFormat m_rootFrameFormat; /**< 根帧格式（type=FrameFormat；
                                        FrameMargin=documentMargin）。 */

    /* ---- [2026-12-02 AC30] 撤销栈字节预算（X 独有扩展；Qt 无对应 API，
     *      尾部追加，init 的整块 XMemset 清零即合法初态：0=不限=Qt 无界）----
     *      字节口径 = 每槽快照串 strlen+1 +（表格载荷非 NULL 时 strlen+1）
     *      （即 xtd_saveSnapshot 生成物；不含槽表列固定开销 ~48B/槽/侧）。
     *      Custom 槽条目对象大小不可测（XAbstractUndoItem 派生不透明）
     *      ⇒ 计 0（病态主体是快照载荷：50KB 文档 × 万步 ≈ 500MB+）。 */
    int64_t m_undoBudgetBytes;  /**< 撤销栈字节预算阈值（0=不限，缺省）。 */
    int64_t m_undoBytes;        /**< 撤销+重做两侧快照载荷字节和（不含
                                     Custom 条目与槽表固定开销）。 */

    /* ---- [T1 2026-12-03] 对象索引缓存（Qt6.8 对齐最小子集；对标 Qt
     *      QTextDocumentPrivate 的对象注册表）：把 object()/objectForFormat()
     *      每次 O(n) 重建的枚举结果缓存在文档级，变更时统一失效。
     *      init 整块 XMemset 清零 ⇒ m_objCache=NULL（未建/失效）为合法初态；
     *      deinit 成对释放。位置初始化器禁止使用本结构。 ---- */
    XVector* m_objCache;   /**< 对象索引缓存（元素 XTDCachedObject 值；
                                NULL=未建/已失效，非 NULL=有效）。 */
    int m_objCacheGen;     /**< 失效代数：每次「有效⇒失效」+1，回归锁据此
                                判缓存命中（不变）与失效（递增）。 */
} XTextDocument;

/**
 * @brief 撤销/重做元数据的光标操作口径（**内部口径**；语义对标
 *        QTextUndoCommand::Operation——Qt 6.8.3 原文在
 *        qtextdocument_p.h:105-108：`KeepCursor = 0, MoveCursor = 1`，
 *        **值序与本枚举相反**。本枚举的值只与本文件自己的常量比较
 *        （None=0xFF 独立哨兵），不与 Qt 数值互通，故维持可读值序）。
 */
typedef enum XTDUndoOp
{
    XTDUndoOp_MoveCursor = 0, /**< 光标在变更尾时随变更走（选区删除、
                                   退格、普通插入；语义同 Qt MoveCursor）。 */
    XTDUndoOp_KeepCursor  = 1, /**< 光标在变更起点时保持（前向删除
                                    deleteChar；语义同 Qt KeepCursor）。 */
    XTDUndoOp_None        = 0xFF /**< 无元数据（既有入口的纯文本快照）：
                                      undo/redo 不动光标。 */
} XTDUndoOp;

XVtable* XTextDocument_class_init(void);
void XTextDocument_init(XTextDocument* self);
#define XTextDocument_create() XTextDocument_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)
XTextDocument* XTextDocument_create_ex(XMemoryType memory);

/* ===== 块操作 ===== */
/**
 * @brief 清空文档（对标 QTextDocument::clear）。
 * @details 2026-11-23 C10 起对齐 Qt 公开语义：块内容/锚点/加载缓存/标题/
 *          撤销栈/modified 复位 **+ 按名资源登记表一并清空**
 *          （qtextdocument.cpp:371-376 = `d->clear(); d->resources.clear();`）。
 *          内部装载路径（setPlainText/setHtml/Markdown 解析）走私有
 *          `d->clear()` 口径（只清 cachedResources、登记表不动），见
 *          XTextDocument_clearContent 的说明。
 * @param self 目标文档；可为 NULL。
 */
void XTextDocument_clear(XTextDocument* self);
/**
 * @brief 清空按名资源登记表（X 独有内部支撑 API）。
 * @details Qt 把 `d->resources.clear()` 含在公开 clear() 内；本库另需
 *          「内容清空后只补清登记表」的入口——XTextControl::clear 对齐
 *          QWidgetTextControl::clear（内容重置 + 公开 clear 的资源清空语义）
 *          时先走内容重置（保住控件态/信号节奏），再调本函数清登记表。
 *          Markdown 导入等内部路径仍保留登记表（X 的图片解析在解析期按
 *          登记表取像素；该内部差异单独登记）。
 * @param self 目标文档；可为 NULL。
 */
void XTextDocument_clearResources(XTextDocument* self);
/**
 * @brief 只清文档内容、保留按名资源登记表（X 独有内部支撑 API）。
 * @details 等价 Qt 私有 `QTextDocumentPrivate::clear()`（qtextdocument_p.cpp:
 *          239：清 cachedResources、**不清** m_resources 登记表）。供
 *          XPlainTextEdit 的块数裁剪回滚等内部重建路径使用；公开 clear 与
 *          XTextEdit/XPlainTextEdit 的用户清空动作**不**走此入口。
 * @param self 目标文档；可为 NULL。
 */
void XTextDocument_clearContent(XTextDocument* self);
bool XTextDocument_isEmpty(const XTextDocument* self);
int XTextDocument_blockCount(const XTextDocument* self);

/* ===== 文档锚点表（B6；HTML `<a name>` / 任意标签 `id` 登记） ===== */
/**
 * @brief      文档锚点表条目数（内部支撑 API；XTextAnchorAlignTest 与
 *             XTextEdit::scrollToAnchor 的消费面）。
 * @details    HTML 导入（setHtml/appendHtml）在 `<a name="x">` 与起始标签
 *             的 `id="x"` 处登记「名称 → 文档字符位置」；同名锚点只保留
 *             首个（Qt QWidgetTextControl::anchorPosition 按文档顺序扫描、
 *             先命中先返回，qwidgettextcontrol.cpp:3116-3141）。
 *             `XTextDocument_clear`/整篇重装/析构清空本表。
 * @note       Qt 无此公开计数 API（锚点是 charFormat 的 AnchorName 属性）；
 *             本层以文档级侧表承载锚点，故补此只读查询供滚动入口与对齐
 *             测试消费。**不进入 charFormat**：toHtml 不重写 `<a name>`，
 *             属已登记的承载差异（见交付说明）。
 * @param      self 目标文档；NULL 返回 0。
 * @return     当前锚点条目数。
 */
int XTextDocument_anchorCount(const XTextDocument* self);
/**
 * @brief      按名称查锚点的文档字符位置（本库
 *             `XTextDocument_characterCountBytes` 同口径：UTF-8 字节 +
 *             每块 1 个块分隔符；与光标/`XTextCursor` 的绝对位置空间一致）。
 * @details    线性扫描锚点表（锚点量级小；Qt 的 anchorPosition 亦为按块
 *             顺序全文档扫描，qwidgettextcontrol.cpp:3116-3141）。同名锚点
 *             返回**首个**登记位置。
 * @param      self 目标文档；可为 NULL。
 * @param      name 锚点名（UTF-8）；NULL/空串视为未命中。
 * @return     命中返回 >=0 的文档位置；未命中或无效输入返回 -1。
 */
int XTextDocument_anchorPosition(const XTextDocument* self, const char* name);
/**
 * @brief      文档字符数（对标 QTextDocument::characterCount，**UTF-16
 *             码元**口径）。
 * @details    Qt 语义：`QTextDocument::characterCount()` 返回
 *             `QTextDocumentPrivate::length()`（qtextdocument.cpp:925-930、
 *             qtextdocument_p.h:190），即各块 `QTextBlock::length()` 之和，
 *             每块 = 文本 UTF-16 码元数 + 1（块分隔符 U+2029）。
 *             - BMP 字符（含中文）= 1 码元，补充平面字符（emoji 等）= 2
 *               码元（代理对）；
 *             - 图片片段 = 1（Qt 文档里是 ObjectReplacementCharacter
 *               U+FFFC；本机探针 `a`+image+`b` ⇒ 4）；
 *             - 空文档 = 1。
 *             本机 Qt 6.8.0 offscreen 探针逐值：`"abc"` 4、`"a\nb"` 4、
 *             `"a\n"` 3、`"a\n\nb"` 5、`"中文"` 3、`"a中文b"` 5、`"😀"` 3、
 *             `"a😀b"` 5、`"中文\n中文"` 6。
 * @note       本库的**位置空间**（光标/区间 API/contentsChange 区间）仍是
 *             UTF-8 字节 + 每块分隔符（历史承载），对应入口为
 *             `XTextDocument_characterCountBytes`——两套口径**不可混用**：
 *             `characterCount()` 是 Qt 公开量（缓冲区/计数语义），
 *             `characterCountBytes()` 是本库位置坐标量。
 *             **唯一例外**：`XTextDocument_characterAt` 自 2026-11-26 起
 *             与 Qt 同口径地按**本函数**的码元空间索引（返回值 XChar、
 *             位置 ∈ [0, characterCount-1]），不再走字节空间。
 * @param      self 目标文档；NULL 返回 0。
 * @return     字符数（UTF-16 码元 + 块分隔符）。
 */
int XTextDocument_characterCount(const XTextDocument* self);
/**
 * @brief      文档位置空间长度（本库扩展；Qt 无对应 API）。
 * @details    返回 Σ(块文本 UTF-8 **字节数** + 1 块分隔符)，即
 *             `XTextCursor`/`XTextDocument_insertTextAt`/`removeRange`/
 *             `contentsChange` 等位置类 API 的合法区间上界
 *             （`[0, characterCountBytes-1]`）。图片片段 text 为空串 ⇒
 *             计 0（位置空间里图片不占字节位）。
 *             内部实现（裁剪/撤销/信号汇总/光标映射）一律用本入口，**不得**
 *             改用公开 `characterCount`（UTF-16 口径会让非 ASCII 文档的
 *             字节位置整体错位）。
 * @param      self 目标文档；NULL 返回 0。
 * @return     字节位置空间的文档长度。
 */
int XTextDocument_characterCountBytes(const XTextDocument* self);

/* ===== 文本导出 ===== */
/** @brief 导出纯文本（对标 QTextDocument::toPlainText）。
 * @details 在 toRawText 的基础上做 ASCII 归一（Qt 6.8
 *          qtextdocument.cpp:1230-1257）：NBSP(U+00A0)→空格、
 *          U+2028/U+2029→'\n'（0xFDD0/0xFDD1→'\n' 一并替换）。
 *          块间分隔符输出为 '\n' ⇒ 原有「块间 '\n'」口径不变；
 *          与 toRawText 的差异仅 NBSP/字面分隔符两处。
 *          图片片段输出 U+FFFC（Qt 的 ObjectReplacementCharacter 占一位，
 *          qtextdocument.cpp:1204-1219；与 characterCount 的图片计 1 同源）。
 * @param self 目标文档。
 * @return 堆分配的 UTF-8 文本（调用方 XFree_System 释放）；失败 NULL。
 */
char* XTextDocument_toPlainText(const XTextDocument* self);
/** @brief 设置纯文本（对标 QTextDocument::setPlainText）。
 * @details 先按 `clear()` 清空（发射一条 (0, 旧 characterCountBytes, 0) 的
 *          contentsChange），再装入新文本并以 **(0, 0, 新 characterCountBytes)**
 *          的精确区间发射第二条——与 Qt 6.8 的发射口径逐值一致（本机探针
 *          setPlainText("q") 覆盖 "xy\nzw" ⇒ contentsChange(0,6,0) +
 *          contentsChange(0,0,2)）。空串时只有 clear 那一条。
 */
void XTextDocument_setPlainText(XTextDocument* self, const char* utf8);
char* XTextDocument_toHtml(const XTextDocument* self);
/** @brief 设置 HTML 内容（渲染子集；内联嵌套上限两层：栈深 3）。
 * @param self 目标文档。
 * @param html UTF-8 HTML 文本；NULL 忽略。
 * @return 无返回值（解析完成发射 contentsChanged）。
 */
void XTextDocument_setHtml(XTextDocument* self, const char* html);
/** @brief 导出原始纯文本（对标 QTextDocument::toRawText）。
 * @details Qt 6.8（qtextdocument.cpp:1204-1219）即
 *          `QTextDocumentPrivate::plainText()`：块间分隔符为 **U+2029**
 *          （UTF-8 E2 80 A9），内容原样保留——NBSP 不折叠、U+2028/
 *          U+2029 不做 ASCII 归一（本机 Qt 6.8.3 探针：raw 含 U+2029、
 *          toPlainText 变 U+000A）。末块之后不插分隔符（Qt `chop(1)`）。
 *          图片片段输出 U+FFFC（Qt 的 ObjectReplacementCharacter：
 *          insertImage 写该字符，`plainText()` 原样带出，
 *          qtextcursor.cpp:2301-2310）。
 * @param self 目标文档。
 * @return 堆分配的 UTF-8 文本（调用方 XFree_System 释放）；失败 NULL。
 */
char* XTextDocument_toRawText(const XTextDocument* self);
/** @brief 深拷贝文档（对标 QTextDocument::clone）。
 * @details 拷贝块/片段（含图片深拷贝）、块级格式、title/url/cssMedia
 *          元信息、默认格式与资源表；不拷贝撤销/重做历史与 baseUrl
 *          （与 Qt clone 同口径——Qt 6.8 clone 亦不拷贝这两者）。
 * @param self 源文档；NULL 返回 NULL。
 * @return 新文档（堆分配，调用方释放）；失败 NULL。
 */
XTextDocument* XTextDocument_clone(const XTextDocument* self);

/* ===== 块级格式 ===== */
void XTextDocument_setBlockAlignment(XTextDocument* self, int blockIndex, int alignment);
int XTextDocument_blockAlignment(const XTextDocument* self, int blockIndex);
void XTextDocument_setBlockHeadingLevel(XTextDocument* self, int blockIndex, int level);

/* ===== 片段操作 ===== */
/** @brief 在指定块尾部追加一个片段（对标 QTextCursor::insertText 于块尾）。
 * @details contentsChange 登记精确区间 `(块文本尾, 0, 片段字节长)`（Qt 探针
 *          尾部 insertText("cd") ⇒ contentsChange(3,0,2)）。
 * @return 新片段下标；失败 -1。
 */
int XTextDocument_addFragment(XTextDocument* self, int blockIndex,
                              const char* text, const XTDCharFormat* fmt);
int XTextDocument_fragmentCount(const XTextDocument* self, int blockIndex);
const XTDFragment* XTextDocument_fragment(const XTextDocument* self, int blockIndex, int fragIndex);

/* ===== 文本插入 ===== */
/* 【冗余 API 清理 2026-11-11】原 XTextDocument_insertText 已删除：实现仅
 * 转调 XTextDocument_addFragment，且 fragIndex/charOffset 两个形参被
 * (void) 弃用（从未生效）；Qt 6.8 的 QTextDocument 也没有 insertText
 * （该名属 QTextCursor::insertText，qtextcursor.h）。全仓库零调用，需要
 * 按块追加请直接走主 API XTextDocument_addFragment。 */
/** @brief 追加一个空块（对标文档尾插入块分隔符）。
 * @details contentsChange 登记精确区间 `(旧 characterCountBytes - 1, 0, 1)`
 *          （Qt 探针 "ab" 后 insertBlock ⇒ contentsChange(2,0,1)）。
 */
void XTextDocument_appendBlock(XTextDocument* self, const XTDCharFormat* fmt);
/**
 * @brief      在文档尾追加空块，**编辑块内合并快照**（不拆任何块）。
 * @details    与 appendBlock 的区别：本入口经 xtd_editBeforeChange 压栈
 *             （编辑块内只占一步撤销），且不经过「光标处拆块」——表格导入
 *             逐格建块用（单元格块不可拆；见 insertBlockAt 的表格约束）。
 *             contentsChange 登记精确区间 `(旧 characterCountBytes - 1, 0, 1)`；
 *             新块块首位置 = 调用前的 characterCountBytes。
 * @param      self 目标文档；NULL/块预算满返回 0。
 * @return     1=已追加；0=未追加（文档不变）。
 */
int XTextDocument_insertBlockAtEnd(XTextDocument* self);
void XTextDocument_appendText(XTextDocument* self, const char* text,
                              const XTDCharFormat* fmt);
/** @brief 尾部追加 HTML（渲染子集；末块非空时另起新段）。
 * @param self 目标文档。
 * @param html UTF-8 HTML 片段；NULL 忽略。
 * @return 无返回值（解析完成发射 contentsChanged）。
 */
void XTextDocument_appendHtml(XTextDocument* self, const char* html);
/** @brief 末块尾部插入行内图片（图片片段最小子集）。
 * @details 所有权：文档对 image 做 XImage_copyRect 深拷贝并持有，调用方
 *          传入后自行管理原对象生命周期；图片按原尺寸承载（width/height
 *          缩放属性不做——子集边界）。渲染侧（XTextEdit 预览）按图片
 *          原尺寸占一个不可断行的原子片段，底边贴基线绘制。
 * @param self 目标文档。
 * @param image 源图片；NULL 或空图忽略。
 * @return 新片段在末块内的索引；失败返回 -1。
 */
int XTextDocument_insertImage(XTextDocument* self, const XImage* image);
/** @brief 末块尾部插入带资源名的行内图片（Markdown `![alt](url)` 落盘入口）。
 * @details 与 XTextDocument_insertImage 同语义，额外把 url 原样记进
 *          `XTDFragment.imageName`（对标 QTextImageFormat::name，
 *          qtextmarkdownimporter.cpp:409-413）。资源名只作**元数据**：
 *          本接口不查资源表、不做加载（加载归文档级入口
 *          XTextDocument_loadResource，Markdown 导入器即走该入口）——
 *          调用方负责先把像素取到手再交进来。
 * @param self 目标文档。
 * @param name 资源名（UTF-8；NULL/空串等同无名图片）。
 * @param image 源图片（深拷贝持有；NULL/空图忽略）。
 * @return 新片段在末块内的索引；失败返回 -1。
 */
int XTextDocument_insertImageName(XTextDocument* self, const char* name,
                                  const XImage* image);
/** @brief 在指定文档位置的片段边界插入行内图片（insertHtml 片段合并用）。
 * @details 与 XTextDocument_insertImageName 同语义（深拷贝持有、text 为空串、
 *          公开导出按 U+FFFC 占一位），差别只在**落点**——本入口把图片
 *          插在 pos 所在块的块内偏移处（先把该偏移劈成片段边界），对标
 *          `QTextCursor::insertImage(fmt)` 于光标处写
 *          ObjectReplacementCharacter（qtextcursor.cpp:2301-2310）。
 *          **须在编辑块内调用**（beginEditBlock/endEditBlock 归一步撤销）。
 * @param self 目标文档；NULL/无块/空图返回 false。
 * @param pos 文档字符位置（越界按内部钳位口径 = 末块块尾）。
 * @param name 资源名（UTF-8；NULL/空串 = 无名图片）。
 * @param image 源图片（深拷贝持有；NULL/空图返回 false）。
 * @param alt alt 文本（NULL/空串 = 未设）。
 * @param title title 文本（NULL/空串 = 未设）。
 * @return true=已插入；false=参数非法/片段槽满/分配失败（文档不变）。
 */
bool XTextDocument_insertImageAt(XTextDocument* self, int pos,
                                 const char* name, const XImage* image,
                                 const char* alt, const char* title);
/** @brief 读取图片片段的资源名（借用；非图片片段/NULL 返回 ""）。
 * @param self 目标文档（借用）。
 * @param blockIndex 块序号。
 * @param fragIndex 片段序号。
 * @return 片段 imageName 的 UTF-8 视图（随片段失效；永不 NULL）。
 */
const char* XTextDocument_fragmentImageName(const XTextDocument* self,
                                            int blockIndex, int fragIndex);
/** @brief 读取图片片段的 alt 文本（借用；非图片片段/NULL/未设返回 ""）。
 * @details 对应 Qt QTextImageFormat 的 `ImageAltText` 属性
 *          （qtextformat.h:240）；Markdown 导出 alt 为空时回落 "image"
 *          （qtextmarkdownwriter.cpp:566-568）。
 * @param self 目标文档（借用）。
 * @param blockIndex 块序号。
 * @param fragIndex 片段序号。
 * @return 片段 imageAltText 的 UTF-8 视图（随片段失效；永不 NULL）。
 */
const char* XTextDocument_fragmentImageAltText(const XTextDocument* self,
                                               int blockIndex, int fragIndex);
/** @brief 读取图片片段的 title（借用；非图片片段/NULL/未设返回 ""）。
 * @details 对应 Qt `ImageTitle` 属性（qtextformat.h:239）；导出写
 *          `![alt](url "title")`（qtextmarkdownwriter.cpp:570-572）。
 * @param self 目标文档（借用）。
 * @param blockIndex 块序号。
 * @param fragIndex 片段序号。
 * @return 片段 imageTitle 的 UTF-8 视图（随片段失效；永不 NULL）。
 */
const char* XTextDocument_fragmentImageTitle(const XTextDocument* self,
                                             int blockIndex, int fragIndex);
/** @brief 设置图片片段的 alt/title（对标 QTextImageFormat::setProperty(
 *         ImageAltText/ImageTitle, …)；NULL/空串 = 清除该键）。
 * @details 只接受**图片片段**（`XTDFragment.image != NULL`）；非图片片段
 *          或下标越界返回 false 且不改动。两个参数独立：任一为 NULL 即
 *          清除对应键，另一键按实参写入。文本深拷贝（文档拥有）。
 * @param self 目标文档。
 * @param blockIndex 块序号。
 * @param fragIndex 片段序号。
 * @param alt alt 文本（UTF-8；NULL=清除）。
 * @param title title 文本（UTF-8；NULL=清除）。
 * @return 命中图片片段并写入返回 true；否则 false。
 */
bool XTextDocument_setFragmentImageText(XTextDocument* self, int blockIndex,
                                        int fragIndex, const char* alt,
                                        const char* title);

/* ===== 元信息 ===== */
void XTextDocument_setMetaInformation(XTextDocument* self, int info, const char* value);
const char* XTextDocument_metaInformation(const XTextDocument* self, int info);

/* ===== 修改状态（对标 modified 属性族） ===== */
/** @brief 查询修改状态（对标 isModified；默认 false）。
 * @param self 目标文档。
 * @return 自上次 setModified(false)/clear 后内容有变化返回 true。
 */
bool XTextDocument_isModified(const XTextDocument* self);
/** @brief 设置修改状态（对标 setModified 槽；状态翻转发射 modificationChanged）。
 * @param self 目标文档。
 * @param m true=标记已修改；false=复位（保存后调用）。
 */
void XTextDocument_setModified(XTextDocument* self, bool m);
/** @brief 查询修订计数（对标 revision()；每次内容变化递增）。
 * @details Qt 语义（qtextdocument_p.cpp:1256 adjustDocumentChangesAndCursors
 *          的 `++revision`）：按内容编辑次数递增，setModified 不影响；
 *          clear() 经 init 复位到 0（qtextdocument_p.cpp:162）。Qt 文档
 *          另注明仅在撤销启用时保证递增；本库快照制撤销恒递增——简化。
 * @param self 目标文档。
 * @return 修订计数；clear 后归 0。
 */
int XTextDocument_revision(const XTextDocument* self);
/** @brief 查询行数（对标 lineCount）。
 * @details 子集无换行布局（无折行），每块即一行：lineCount == blockCount。
 * @param self 目标文档。
 * @return 行数。
 */
int XTextDocument_lineCount(const XTextDocument* self);

/* ===== 块查询（对标 findBlock 族） ===== */
/** @brief 定位包含字符位置 position 的块（对标 findBlock）。
 * @param self 目标文档。
 * @param position 字符索引；负值取首块，越过文档尾取末块（光标钳位语义）。
 * @return 块指针（指向内部数组，随文档修改可能失效）；失败 NULL。
 */
const XTDBlock* XTextDocument_findBlock(const XTextDocument* self, int position);
/** @brief 按块号取块（对标 findBlockByNumber）。越界返回 NULL。 */
const XTDBlock* XTextDocument_findBlockByNumber(const XTextDocument* self, int blockNumber);
/**
 * @brief 按**视觉行号**取块（对标 QTextDocument::findBlockByLineNumber）。
 * @details Qt 6.8 qtextdocument.cpp:1687-1691 按 `findNode(lineNumber, 2)`
 *          找覆盖该视觉行的块（field 2 = 每块视觉行数，
 *          qtextobject.cpp:1393-1410）⇒ **软折行时多行同属一块**（不是把
 *          行号当块号）；越界/负行号返回 NULL。
 *          X 走文档级布局器的全局行表映射（每行一条、带 m_blockIndex）。
 *          **有界差异**：无布局器（创建失败/解绑）或无行表
 *          （layoutEnabled=false 未排版/内存失败）时回落旧块号口径
 *          （每块一行），此时软折行场景不精确。
 */
const XTDBlock* XTextDocument_findBlockByLineNumber(const XTextDocument* self, int lineNumber);
/** @brief 首块（对标 firstBlock）。 */
const XTDBlock* XTextDocument_firstBlock(const XTextDocument* self);
/** @brief 末块（对标 lastBlock）。 */
const XTDBlock* XTextDocument_lastBlock(const XTextDocument* self);
/**
 * @brief 首块（对标 QTextDocument::begin()，qtextdocument.h）。
 * @details Qt 的 begin() 返回指向首块的 QTextBlock 迭代器起点（与
 *          firstBlock() 同值）；本库块模型是平铺数组、无迭代器对象，
 *          QTextBlock 以借用指针 `const XTDBlock*` 承载 ⇒ 本入口就是
 *          firstBlock 的同义转发（命名对齐 Qt 的 begin/end 迭代协议）。
 * @param self 目标文档；可为 NULL（返回 NULL，等价无效 QTextBlock）。
 * @return 首块借用指针；文档恒有至少 1 块（空文档也是 1 空块），故正常
 *         情况下非 NULL。指针随文档修改可能失效（不得跨修改缓存）。
 */
const XTDBlock* XTextDocument_begin(const XTextDocument* self);
/**
 * @brief 过尾哨兵（对标 QTextDocument::end()，qtextdocument.h）。
 * @details Qt 的 end() 返回 `isValid() == false` 的 QTextBlock（迭代
 *          终止条件）。本库以块借用指针承载 QTextBlock，"无效块" 的
 *          自然表达是 **NULL**：本函数恒返回 NULL，头注释即契约
 *          「NULL = 过尾哨兵」。调用方按 `block != XTextDocument_end(doc)`
 *          结束遍历（lastBlock 是最后一个**有效**块，不是过尾）。
 * @param self 目标文档；形参保留以对齐 Qt 的成员函数形态（本实现不读取）。
 * @return 恒 NULL（过尾哨兵，不可解引用）。
 */
const XTDBlock* XTextDocument_end(const XTextDocument* self);

/* ===== 块数上限（对标 maximumBlockCount 属性族） ===== */
/** @brief 查询块数上限（0=不限；对标 maximumBlockCount 默认 0）。 */
int XTextDocument_maximumBlockCount(const XTextDocument* self);
/** @brief 设置块数上限（对标 setMaximumBlockCount）。
 * @details 上限立即生效：超出部分从文档开头移除（Qt 同语义），并以
 *          **精确区间 (0, 被裁块字符数, 0)** 发射一条 contentsChange
 *          （被裁块字符数 = Σ(块文本字节 + 1 个块分隔符)；Qt 探针
 *          maximumBlockCount=2 裁掉 "1"/"2" ⇒ contentsChange(0,4,0)）。
 *          设置同时禁用撤销/重做历史（Qt 同语义）。负值原样保存但按
 *          「不限」处理（不裁剪）。
 * @note   **未发生裁剪时不发射任何内容信号**（Qt 同口径：本机探针在块数
 *          未超限时 setMaximumBlockCount 不产生 contentsChange/
 *          contentsChanged/blockCountChanged）。
 * @param self 目标文档。
 * @param maximum 块数上限；<=0 取消限制。
 */
void XTextDocument_setMaximumBlockCount(XTextDocument* self, int maximum);

/* ===== baseUrl 属性 ===== */
/** @brief 查询 baseUrl（相对资源 URL 的解析基准；对标 baseUrl 属性）。 */
const char* XTextDocument_baseUrl(const XTextDocument* self);
/** @brief 设置 baseUrl（变化时发射 baseUrlChanged；对标 setBaseUrl）。 */
void XTextDocument_setBaseUrl(XTextDocument* self, const char* url);

/* ===== 文档级标量属性（对标 qtextdocument.h:231-268 的轻量公有面） ===== */
/** @brief 查询文档内边距（对标 documentMargin；默认 4.0，负值原样保存）。
 * @note  [T1 2026-11-24] **排版真消费**：XTextDocumentLayout 的排版内容
 *        矩形与文档尺寸测算读取该值（Qt 语义等价物 = 文档根 frame 的
 *        margin；见 XTextDocumentLayout.c 的 xtdl_documentMargin）。
 * @note  [textdoc 2026-11-26] 读数取**根帧格式的 FrameMargin**（
 *        `XTextDocumentFormatProperty_FrameMargin`，Qt 的实际载体）；
 *        文档标量作缺省回落（属性缺失＝根帧未建）。两者由
 *        setDocumentMargin 同拍双写，恒同值。 */
double XTextDocument_documentMargin(const XTextDocument* self);
/** @brief 设置文档内边距（对标 setDocumentMargin；原样保存，含负值——
 *         本机 Qt 6.8 探针 setDocumentMargin(-3) 后返回 -3）。
 * @note  [T1 2026-11-24] 对标 Qt qtextdocument.cpp:776-790：**同值早退**；
 *        变值时写入并通知布局器整篇重排（Qt：根 frame margin +
 *        `d->lout->documentChanged(0,0,d->length())`）。
 * @note  [textdoc 2026-11-26] 对标 Qt 同段原文：**同拍写根帧格式**
 *        `format.setMargin(margin); root->setFrameFormat(format)` ——
 *        即把 `XTextDocumentFormatProperty_FrameMargin`（0x4001）写进
 *        `XTextDocument_rootFrameFormat` 的返回值（Qt 探针：
 *        setDocumentMargin(7.5) ⇒ rootFrame()->frameFormat().hasProperty(
 *        FrameMargin)=true、margin()=7.5）。 */
void XTextDocument_setDocumentMargin(XTextDocument* self, double margin);
/**
 * @brief      取根帧格式（对标 `rootFrame()->frameFormat()`，值拷贝）。
 * @details    Qt 的根帧由文档私有数据惰性创建，格式 =
 *             `QTextFrameFormat` 且 `setMargin(documentMargin)`
 *             （qtextdocument_p.cpp:1416-1421）。本框架无帧树 ⇒ 根帧格式
 *             是**文档级单份**值：type 恒 FrameFormat（Qt 探针 = 5），
 *             属性表含 `FrameMargin`（初始值 = documentMargin，缺省 4.0；
 *             setDocumentMargin 同拍更新）。
 * @param      self 目标文档；NULL 返回 false。
 * @param      out 输出（深拷贝；调用方用 XTextFormat_deinit 释放属性表）；
 *             可为 NULL（只做存在性判定）。
 * @return     文档有效返回 true 并写 out（非 NULL）。
 */
bool XTextDocument_rootFrameFormat(const XTextDocument* self, XTextFormat* out);
/** @brief 查询缩进宽度（对标 indentWidth；默认 40.0，负值原样保存）。 */
double XTextDocument_indentWidth(const XTextDocument* self);
/** @brief 设置缩进宽度（对标 setIndentWidth；探针 setIndentWidth(-1) 返回 -1）。
 * @details Qt 6.8 qtextdocument.cpp:819-827：**同值早退**；变值时写入并
 *          通知布局器 `documentChanged(0, 0, length())` 触发重排。
 *          本库布局器不消费 indentWidth（列表缩进在 XTextEdit 绘制层读取）
 *          ⇒ 通知只置布局脏、布局器几何不变；绘制层下次重绘读到新值
 *          （有界差异已登记）。
 */
void XTextDocument_setIndentWidth(XTextDocument* self, double width);
/** @brief 查询 textWidth（对标 textWidth；默认 -1 = 未设置）。 */
double XTextDocument_textWidth(const XTextDocument* self);
/** @brief 设置 textWidth（对标 setTextWidth；原样保存；布局计算未建，见 gaps）。 */
void XTextDocument_setTextWidth(XTextDocument* self, double width);
/** @brief 查询 useDesignMetrics（默认 false）。 */
bool XTextDocument_useDesignMetrics(const XTextDocument* self);
/** @brief 设置 useDesignMetrics（布局度量开关；本库无排版引擎，仅属性承载）。 */
void XTextDocument_setUseDesignMetrics(XTextDocument* self, bool enable);
/** @brief 查询 layoutEnabled（对标 isLayoutEnabled；默认 true）。 */
bool XTextDocument_isLayoutEnabled(const XTextDocument* self);
/** @brief 设置 layoutEnabled（对标 setLayoutEnabled；仅属性承载）。 */
void XTextDocument_setLayoutEnabled(XTextDocument* self, bool enable);
/** @brief 查询 defaultStyleSheet（对标 defaultStyleSheet；默认空串）。 */
const char* XTextDocument_defaultStyleSheet(const XTextDocument* self);
/** @brief 设置 defaultStyleSheet（对标 setDefaultStyleSheet；深拷贝保存）。
 * @note  [T2 2026-11-24] **导入期真消费**：Qt 6.8 把它解析成 UserAgent
 *        origin 样式表（qtextdocument.cpp:960-983），HTML 导入时逐节点
 *        匹配且先于 HTML 属性/内联 style（qtexthtmlparser.cpp:676→678）。
 *        本库在 setHtml/appendHtml 入口按规则匹配：简单选择器 + 组合与逗号；
 *        **后代（空格）/子（`>`）组合器**、**`[href]`/`:link`**、**`@media`
 *        按文档 CssMedia 过滤**、**逐命中分句特异性**均已支持；
 *        **仍不支持**兄弟 `+`/`~`、其余属性名/伪类；32 规则/16 层/10 声明上限；改样式表不影响既有内容（Qt 文档原话）⇒ 只在导入期生效。 */
void XTextDocument_setDefaultStyleSheet(XTextDocument* self, const char* sheet);
/** @brief 查询 defaultCursorMoveStyle（0=LogicalMoveStyle 缺省 / 1=VisualMoveStyle）。 */
int XTextDocument_defaultCursorMoveStyle(const XTextDocument* self);
/** @brief 设置 defaultCursorMoveStyle（原样保存）。 */
void XTextDocument_setDefaultCursorMoveStyle(XTextDocument* self, int style);

/* ===== §B16 有界子集：页面尺寸 / 默认文本选项 / 基线偏移（对标
 *      qtextdocument.h 的 pageSize/defaultTextOption 与三个基线偏移属性；
 *      纯状态承载——布局引擎属 §B16 长期项，本组入口不消费布局） ===== */

/**
 * @brief      查询页面尺寸（对标 QTextDocument::pageSize）。
 * @details    Qt 缺省 QSizeF(-1,-1)（QSizeF 默认构造；本机 Qt 6.8.0 探针
 *             pageSize=-1,-1、isValid=false、isNull=false）。宽度与
 *             XTextDocument_textWidth 同源（Qt：textWidth() ==
 *             pageSize().width()）。返回类型 XSizeF 为 float（对标 QSizeF
 *             的框架既有映射，内部以 double 存储，边界处有精度映射）。
 * @param      self 目标文档；NULL 返回 (-1,-1)。
 * @return     页面尺寸值。
 */
XSizeF XTextDocument_pageSize(const XTextDocument* self);

/**
 * @brief      设置页面尺寸（对标 QTextDocument::setPageSize）。
 * @details    Qt 语义：只改 d->pageSize（宽度同时是 textWidth 的读数——
 *             本机 Qt 6.8.0 探针：setPageSize(300,400) 后 textWidth()==300）；
 *             无信号、无 contentsChange（Qt 仅在有布局时通知 relayout）。
 * @param      self 目标文档；NULL 忽略。
 * @param      size 页面尺寸（宽度/高度原样保存，含负值与 0——Qt 探针
 *             pageSize(0,0) 后 textWidth()==0、isNull==true）。
 * @return     无返回值。
 */
void XTextDocument_setPageSize(XTextDocument* self, XSizeF size);

/**
 * @brief      查询默认文本选项（对标 QTextDocument::defaultTextOption）。
 * @details    文档缺省 = QTextOption() 后按 QTextDocumentPrivate 构造改设
 *             tabStopDistance=80、wrapMode=WrapAtWordBoundaryOrAnywhere(4)
 *             （qtextdocument_p.cpp 构造；本机 Qt 6.8.0 探针：align=1、
 *             wrap=4、tab=80、design=0、flags=0、dir=2/Auto）。
 * @param      self 目标文档；NULL 返回 XTextOption_create()（缺省构造值）。
 * @return     选项值拷贝（纯值，无所有权）。
 */
XTextOption XTextDocument_defaultTextOption(const XTextDocument* self);

/**
 * @brief      设置默认文本选项（对标 QTextDocument::setDefaultTextOption）。
 * @details    Qt 语义：整值替换 d->defaultTextOption（本机探针：设入
 *             tab=-1 的裸 QTextOption 后文档选项 tab 变 -1，无字段合并）；
 *             无信号（Qt 仅在有布局时 relayout）。**useDesignMetrics 单源**：
 *             文档的 useDesignMetrics 就是本选项的 design 位
 *             （qtextdocument.cpp useDesignMetrics/setUseDesignMetrics；
 *             本机探针：setDefaultTextOption(design=1) 后 useDesignMetrics()
 *             ==true；setUseDesignMetrics(true) 后选项 design==true）。
 * @param      self 目标文档；NULL 忽略。
 * @param      option 选项值（借用，整值拷贝存储；NULL 忽略）。
 * @return     无返回值。
 */
void XTextDocument_setDefaultTextOption(XTextDocument* self,
                                        const XTextOption* option);

/**
 * @brief      查询默认上标基线（% 字高；对标 QTextDocument::
 *             superScriptBaseline）。
 * @details    Qt 缺省 50.0（QTextCharFormat::superScriptBaseline 的
 *             「属性未设」分支，qtextformat.h；探针同值）。文档级标量
 *             承载；XTextDocumentLayout 绘制段已消费（B20：上标基线
 *             上移 height*pct/100，qtextlayout.cpp:2753-2754；行高不变）。
 * @param      self 目标文档；NULL 返回 50.0。
 * @return     基线百分数。
 */
double XTextDocument_superScriptBaseline(const XTextDocument* self);

/** @brief 设置默认上标基线（对标 setSuperScriptBaseline；原样保存，无信号）。 */
void XTextDocument_setSuperScriptBaseline(XTextDocument* self, double baseline);

/**
 * @brief      查询默认下标基线（% 字高；对标 QTextDocument::
 *             subScriptBaseline）。
 * @details    Qt 缺省 100.0/6.0 ≈ 16.6667（QTextCharFormat::
 *             subScriptBaseline 的「属性未设」分支；探针 16.6667 同值）。
 * @param      self 目标文档；NULL 返回 100.0/6.0。
 * @return     基线百分数。
 */
double XTextDocument_subScriptBaseline(const XTextDocument* self);

/** @brief 设置默认下标基线（对标 setSubScriptBaseline；原样保存，无信号）。 */
void XTextDocument_setSubScriptBaseline(XTextDocument* self, double baseline);

/**
 * @brief      查询基线偏移（% 字高；对标 QTextDocument::baselineOffset）。
 * @details    Qt 缺省 0.0；正值上移、负值下移（qtextformat.h 文档口径）。
 * @param      self 目标文档；NULL 返回 0.0。
 * @return     基线偏移百分数。
 */
double XTextDocument_baselineOffset(const XTextDocument* self);

/** @brief 设置基线偏移（对标 setBaselineOffset；原样保存，无信号）。 */
void XTextDocument_setBaselineOffset(XTextDocument* self, double offset);

/* ===== 按名资源表（对标 resource/addResource/ResourceType） ===== */
/** @brief 注册按名资源（对标 addResource）。
 * @details ImageResource：resource 为 const XImage*（深拷贝持有）；
 *          Html/StyleSheet/Markdown/UserResource：resource 为 const char*
 *          （深拷贝持有）。**键 = name 原值（未解析）、没有 type**（对齐
 *          Qt `d->resources.insert(name, resource)`，qtextdocument.cpp:
 *          2189-2194：QMap 键是传入的 QUrl 原值，且原文 `Q_UNUSED(type)`）⇒
 *          同名不同 type 是**同一条目，后写覆盖**（type 形参保留但**不参与
 *          键**，只决定这一次载荷按图像还是文本深拷贝）。**相对名按原样
 *          登记**——Qt 的 `resource()` 查询时才做 `baseUrl.resolved(name)`
 *          解析（qtextdocument.cpp:2154）⇒ 带 baseUrl 时登记相对名是
 *          「登记了查不到」、清 baseUrl 后同一相对名可查到（Qt 实测语义）。
 *          resource 为 NULL 时移除同键条目。**无条数上限**（对标 Qt
 *          `resources` 的 QMap：qtextdocument_p.h:336；X 用框架 XVector
 *          承载 XTDResource 值）。loadResource 的加载结果**不写本表**
 *          （B5 根修：只写独立的加载缓存 m_loadCache，对标 Qt
 *          resources/cachedResources 两表分立）。
 *          **NULL 载荷不清加载缓存**（2026-11-26 对齐）：Qt 的 addResource
 *          只是 `resources.insert(name, QVariant())`——无效变体在
 *          `resources.value(url)` 判无效后**继续查 cachedResources**
 *          （qtextdocument.cpp:2155-2157）⇒ 缓存里的旧载荷照旧能查到；本层
 *          同口径（登记项移除、m_loadCache 不动）。旧「移除联动清缓存」是
 *          X 自加扩展，无 Qt 原文，已删除（需要失效缓存时走
 *          XTextDocument_clear / 换 URL / 重新 loadResource 覆盖）。
 * @param self 目标文档。
 * @param type XTDResourceType；**仅决定载荷深拷贝方式**，不参与键/匹配
 *        （Qt 的 type 是 Q_UNUSED；连 UnknownResource 也不拒）。
 * @param name 资源名（UTF-8；**原样作键，不按 baseUrl 解析**）；NULL/空串忽略。
 * @param resource 资源载荷（语义按 type，见 @details）。
 */
void XTextDocument_addResource(XTextDocument* self, int type,
                               const char* name, const void* resource);
/** @brief 查询按名资源（对标 resource）。
 * @details 查询键先按 baseUrl 解析（`QTextDocument::resource` 的
 *          `d->baseUrl.resolved(name)`，qtextdocument.cpp:2154），
 *          **两张表都用这个解析键查**。
 *          查表顺序（对齐 Qt 6.8 qtextdocument.cpp:2151-2168）：
 *          ① 按名资源表（addResource 登记项，键为**登记时的 name 原值**；
 *            解析键与原值不同 ⇒ 登记项查不到，Qt 同）→
 *          ② **加载缓存**（loadResource 的读盘/抓取/解码结果，B5 起与资源表
 *          分立；「已尝试但解码失败」的备忘录条目在此判未命中）→
 *          ③ 文档级 resourceProvider → ④ 进程级 defaultResourceProvider
 *          （后两级择一：设了文档级就不再问默认级）。
 *          **①②两步都只按 URL 匹配、`type` 不参与**（Qt 的 resources /
 *          cachedResources 键都是 URL，qtextdocument.cpp:2155-2157）；命中
 *          形态由**载荷本身**决定（Qt 原样返回 QVariant，C 无变体 ⇒ 图像
 *          载荷回图像、否则回文本）。`type` 只透传给 ③④ 的回调（对齐 Qt
 *          把 type 交给 loadResource）。
 *          **纯查询、无副作用**：本接口不读文件、不调抓取回调、不写表
 *          （Qt 的 resource() 会在查表未命中时调用 loadResource——本框架
 *          把「加载」单独收口在 XTextDocument_loadResource；需要加载语义
 *          的调用方走那个入口）。
 * @param self 目标文档。
 * @param type XTDResourceType（不参与表/缓存匹配，只传给提供者回调）。
 * @param name 资源名（UTF-8 URL；相对名按 baseUrl 解析后查）。
 * @return 图像载荷返回 const XImage*（借用，勿释放）；文本载荷返回
 *         const char*（借用）；未命中 NULL。经提供者取得的载荷同样只是
 *         借用、不入表（见 XTDResourceProviderFunc）。
 */
const void* XTextDocument_resource(const XTextDocument* self, int type,
                                   const char* name);

/* ---- 资源提供者（对标 resourceProvider/setResourceProvider 与
 *      静态 defaultResourceProvider/setDefaultResourceProvider，
 *      qtextdocument.h。Qt 用 QVariant 携带函数对象；C 侧以
 *      「函数指针 + userData 双出/双入」表达同一对值） ---- */

/** @brief 查询本文档的资源提供者（对标 QTextDocument::resourceProvider()）。
 * @param self 目标文档；可为 NULL（返回 NULL）。
 * @param outUserData 输出注册时携带的用户数据（可空）。
 * @return 提供者回调；未设置返回 NULL。
 */
XTDResourceProviderFunc XTextDocument_resourceProvider(
    const XTextDocument* self, void** outUserData);
/** @brief 设置本文档的资源提供者（对标 setResourceProvider）。
 * @details 只影响本文档：`XTextDocument_resource` 查表未命中时先问它；
 *          **设了它就不再问**进程级默认提供者（Qt 同：
 *          qtextdocument.cpp:2156-2165 的 `else if (defaultProvider)`；
 *          即使本回调回 NULL 也不落默认提供者）。回调是**借用**，本层不
 *          拥有、不释放 userData；提供者返回的镜像/文本同样只是借用，
 *          **不写入**本文档资源表。
 * @param self 目标文档；可为 NULL（无操作）。
 * @param provider 提供者回调；NULL 表示清除（此时回落默认提供者）。
 * @param userData 用户数据（原样回传，可为 NULL）。
 */
void XTextDocument_setResourceProvider(XTextDocument* self,
                                       XTDResourceProviderFunc provider,
                                       void* userData);
/** @brief 查询进程级默认资源提供者（对标 static defaultResourceProvider）。
 * @param outUserData 输出注册时携带的用户数据（可空）。
 * @return 默认提供者回调；未设置返回 NULL。
 */
XTDResourceProviderFunc XTextDocument_defaultResourceProvider(
    void** outUserData);
/** @brief 设置进程级默认资源提供者（对标 static setDefaultResourceProvider）。
 * @details 进程级单例（对齐 QStyle_defaultStyle 一类的「静态默认」先例）；
 *          只被**未设**文档级提供者的文档消费。回调与 userData 均为借用，
 *          本层不拥有；传 NULL 清除。
 * @param provider 提供者回调；NULL 清除。
 * @param userData 用户数据（原样回传，可为 NULL）。
 */
void XTextDocument_setDefaultResourceProvider(XTDResourceProviderFunc provider,
                                              void* userData);

/* ---- 文档级资源加载入口（对标 QTextDocument::loadResource，
 *      qtextdocument.cpp:2275-2352；加载结果写入**独立的加载缓存**
 *      m_loadCache（对标 Qt 的 d->cachedResources，与 addResource 的
 *      resources 表分立）——同一 URL 只读一次） ---- */

/**
 * @brief      加载并缓存资源（文档级统一入口；对标 QTextDocument::loadResource）。
 * @details    **缓存键 = 按 baseUrl 解析后的 URL**（对齐 Qt
 *             `QTextDocument::resource` 的 `d->baseUrl.resolved(name)`，
 *             qtextdocument.cpp:2154：Qt 先求键再查 resources/cachedResources，
 *             并把该键交给 loadResource）。本入口对表/缓存/提供者/抓取回调/
 *             data:/文件一律用解析键——换 baseUrl 后同一相对名求出的键不同，
 *             旧缓存不会被错误命中（setBaseUrl 因此无需清缓存，Qt 同）。
 *             查找链（顺序为王）：
 *             ① 按名资源表（addResource 登记项，键为**登记时的 name 原值**）
 *                ——命中直接返回（Qt 的 resource() 同样先查 resources 再问
 *                缓存；本入口/查询都用**解析键**匹配，故相对名登记项在带
 *                baseUrl 时查不到，与 Qt 的「登记原值 / 查询解析」同口径）；
 *             ①b 加载缓存 m_loadCache（对标 d->cachedResources）——载荷
 *                命中直接返回，**不再触发**任何抓取/读文件（同 URL 只读
 *                一次；B5 起与资源表分立，无上限，表满不影响加载）；
 *             ①c 加载缓存「已尝试但解码失败」备忘录条目——判缺资源返回
 *                NULL，且**不再触发**重抓/重读（qtextdocument.cpp:2334-2352
 *                的 insert 在解码失败后照样执行）；
 *             ② 本文档 resourceProvider → ③ 进程级 defaultResourceProvider
 *                （择一，Qt 同：设了文档级就不再问默认级；提供者载荷
 *                **不入缓存**，对标 Qt「provider 结果不自动进缓存」）；
 *             ④ 注册的资源抓取回调 m_resourceFetcher（远程/自定义 scheme
 *                的唯一通道：本框架无 HTTP 栈，见 XTDResourceFetcherFunc）；
 *             ④b `data:` URL 解码（新增，B5；对标 Qt 的 data: 分支
 *                qtextdocument.cpp:2291-2299 + qdataurl.cpp 的
 *                qDecodeDataUrl）：支持
 *                `data:[<mime>][;base64],<payload>`——scheme 大小写不敏感、
 *                **host 非空**的 `data://host/…` 不接受（空 host 的
 *                `data:///x` 受理，同 qdataurl.cpp:20 的
 *                `!uri.host().isEmpty()`）、首个逗号前为 mime 头（按字节
 *                长度查找，percent 解码出的内嵌 NUL 不截断；缺省
 *                text/plain;charset=US-ASCII）、头尾 `;base64`（大小写
 *                不敏感）时载荷按 Base64 解码（框架 XBase64_decode；空白
 *                预剥离、缺省填充补齐；**与 Qt 有意差异**：Qt 缺省
 *                IgnoreBase64DecodingErrors 尽力解码，本层按框架解码器的
 *                严格语义整块判失败——非法 base64 同样得到「缺资源」占位，
 *                不崩），其余按 percent 解码后的原始字节作为载荷；
 *             ⑤ 内置本地文件加载：`file://` URL、绝对路径、相对路径
 *                （相对路径先按 baseUrl 解析——**QUrl::resolved 口径**：
 *                base 以 '/' 结尾当目录、否则去最后一段当文件（`/tmp` +
 *                `x.png` = `/x.png`、`file:///tmp/doc.md` + `x.png` =
 *                `/tmp/x.png`，本机 Qt 6.8.0 探针实测）；再回落当前工作
 *                目录。Qt 的文件分支见 qtextdocument.cpp:2310-2332；
 *                Qt 分支次序 = 父 loader → data: → 本地文件，本入口的
 *                data: 同样置于文件分支之前）。
 *             **与 Qt 的有意差异**：Qt 的 `resource()` 先 loadResource（含
 *             本地文件读取）再问 provider／defaultResourceProvider
 *             （qtextdocument.cpp:2153-2166）；本入口按任务书口径把 provider
 *             置于内置文件加载之前——应用层显式注册的 provider 即视为对该
 *             URL 的权威覆盖（同一 URL 既可读文件也可由 provider 合成时
 *             以 provider 为准）。
 *             字节解码与缓存（对标 qtextdocument.cpp:2334-2352）：
 *             - ImageResource：字节按 XImage_loadFromData 解码（格式自动
 *               探测；解码路径按 **type 参数**取——Qt 原文即按 type 判
 *               ImageResource 后解码，data: 的 mime 只用于剥离头段与识别
 *               `;base64`，不改变解码路径）；解码失败 ⇒ 查询判「缺资源」
 *               返回 NULL，但**原始字节照 Qt 口径写入加载缓存**作「已尝试」
 *               备忘录（Qt 在 `!r.isNull()` 时无条件
 *               `cachedResources.insert`，解码失败时 r 仍是那份非空
 *               QByteArray ⇒ 同一 URL 的 loader 只被调一次；本机 Qt 6.8.0
 *               探针 loader 计数=1）——因此坏 URL 也只抓取/读文件一次；
 *             - 文本型：字节按 UTF-8 转文本入缓存（按长度口径转换；
 *               借用视图经 C 串返回 ⇒ 含内嵌 NUL 的文本按首个 NUL 截断，
 *               与既有 XTextBrowser 读文件口径一致）。
 *             缓存写入只落加载缓存（XTDLoadCacheEntry，深拷贝持有），返回
 *             缓存内载荷的借用指针；**不再写按名资源表**（B5 根修）。
 *             缓存失效：文档 clear() 清加载缓存（qtextdocument_p.cpp:239），
 *             addResource 登记项不受影响；**addResource 传 NULL 移除资源
 *             不清缓存**（2026-11-26 对齐 Qt：无效登记项在 resources.value
 *             判无效后继续查 cachedResources，qtextdocument.cpp:2155-2157
 *             ⇒ 旧载荷照旧可见；见 XTextDocument_addResource）。
 * @note        安全边界：空 URL/NULL 一律返回 NULL 不崩；`file://` 之外
 *             的 scheme（http/https 等）只经抓取回调或 data: 解码，绝不
 *             尝试当本地路径读（Qt 同样不在此函数里做网络）。
 * @param       self 目标文档；NULL 返回 NULL。
 * @param       type XTDResourceType（UnknownResource 返回 NULL）。
 * @param       url 资源名（UTF-8；空串/NULL 返回 NULL）。
 * @return      ImageResource 返回 `const XImage*`（借用，随加载缓存修改/
 *             文档析构失效）；文本型返回 `const char*`（UTF-8 借用）；
 *             未命中/解码失败返回 NULL。
 */
const void* XTextDocument_loadResource(XTextDocument* self, int type,
                                       const char* url);

/** @brief 查询本文档的资源抓取回调（对标 loadResource 可 override 的
 *         父对象能力；C 侧以显式 hook 表达）。
 * @param self 目标文档；可为 NULL（返回 NULL）。
 * @param outUserData 输出注册时携带的用户数据（可空）。
 * @return 抓取回调；未注册返回 NULL。
 */
XTDResourceFetcherFunc XTextDocument_resourceFetcher(
    const XTextDocument* self, void** outUserData);
/** @brief 设置本文档的资源抓取回调（远程/自定义 scheme 的字节来源）。
 * @details 回调是**借用**，本层不拥有、不释放 userData；传 NULL 卸载
 *          （此后远程 URL 按缺资源处理，Markdown 侧维持 URL 原文占位）。
 *          同值不重设（对齐 setResourceProvider 的口径）。
 * @param self 目标文档；可为 NULL（无操作）。
 * @param fetcher 抓取回调；NULL 卸载。
 * @param userData 用户数据（原样回传，可为 NULL）。
 */
void XTextDocument_setResourceFetcher(XTextDocument* self,
                                      XTDResourceFetcherFunc fetcher,
                                      void* userData);

/** @brief 加载缓存条目数（B5 新增统计口；对标 Qt cachedResources.size()）。
 * @details 加载缓存无上限（Qt cachedResources 同样无上限），本计数供
 *          观测/测试断言：clear() 清空后归零；同 URL 重复加载**替换**同一条
 *          （不增长）；按名资源表的登记量不影响本表（两表分立）。
 * @param self 目标文档；NULL 返回 0。
 * @return 当前缓存条目数（含「已尝试」备忘录条目）。
 */
int XTextDocument_loadCacheCount(const XTextDocument* self);

/* ===== 撤销/重做 ===== */

/**
 * @brief      追加一条撤销项（对标 QTextDocument::appendUndoItem，
 *             qtextdocument.cpp:466 / QAbstractUndoItem 体系）。
 * @details    **单一命令栈**（2026-11-29 收口；对标
 *             `QTextDocumentPrivate::undoStack` 的 `Custom` 命令）：
 *             - 文本编辑由**整文档快照**承载（每次编辑压文本快照 + 表格
 *               载荷 + 光标元数据），命令条目与快照**同栈同槽位**：
 *               栈里每个槽要么是文本快照（XTD_UNDO_KIND_SNAPSHOT），要么是
 *               一条外部条目（XTD_UNDO_KIND_CUSTOM）——见 m_undoKind/
 *               m_undoItem 的字段注释；
 *             - 因此交错序**就是 Qt 的逆序**：appendUndoItem(A) → 文本编辑
 *               → appendUndoItem(B) 的撤销序为 B → 文本 → A
 *               （qtextdocument_p.cpp:1030-1070 的 undoStack 严格逆序）；
 *             - 新命令使重做历史失效（:1034-1035）：本函数先清**两通道的
 *               重做侧**（快照槽 + 条目槽），再压栈；
 *             - **编辑块归步**（:1018 `block_part = editBlock != 0`）：块内压
 *               的槽带同一组号，`beginEditBlock`…`endEditBlock` 之间追加的
 *               条目与同块文本并入**同一步**，且不在追加时发
 *               `undoCommandAdded`——该信号由 endEditBlock 补发一次
 *               （:1164-1168）。
 *             **条目随栈往返**（undo 只前移 undoState、命令保留，redo 反向
 *             重放，qtextdocument_p.cpp:959-965/977-978）：undo 把条目移到
 *             重做侧（不释放）、redo 再移回撤销侧；只有文档析构/clear/
 *             clearUndoRedoStacks 才真正释放。条目由**文档拥有**。
 *             **undo 禁用时直接 delete item**（Qt qtextdocument_p.cpp:
 *             1009-1014），文档不接管。
 *             抽象态条目（undo/redo 两槽未注册）仍可挂入，`isAbstract` 可查
 *             ——撤销时它安全空转，不会假执行（见 XAbstractUndoItem_undo）。
 * @param self 目标文档；可为 NULL（空操作）。
 * @param item 撤销条目（转移所有权给文档；undo 禁用时由本函数释放）；NULL 忽略。
 * @note 〔2026-12-01 AC27〕栈深与 Qt 同为**无界**（槽表动态增长）；仅在
 *       扩容失败（OOM）时降级丢最老槽——若它是命令条目则由本层释放
 *       （不泄漏、不悬垂）。回归锁
 *       `XTextDocumentApi.appendUndoItemInterleaveQtOrder` /
 *       `.appendUndoItemClearsRedo` / `.appendUndoItemInEditBlock` /
 *       `.appendUndoItemUnboundedStackKeepsCustom`（无界不提前释放）。
 */
void XTextDocument_appendUndoItem(XTextDocument* self, XAbstractUndoItem* item);
/** @brief 撤销侧待撤销的**命令条目**数（X 扩展观测口；对标无直接对应）。
 * @details 数的是撤销侧（[0, m_undoTop)）里 kind==Custom 的槽——文本快照
 *          槽不计（它们由 availableUndoSteps 反映）。
 * @param self 目标文档；NULL 返回 0。
 */
int XTextDocument_undoItemCount(const XTextDocument* self);
void XTextDocument_setUndoRedoEnabled(XTextDocument* self, bool enable);
bool XTextDocument_isUndoRedoEnabled(const XTextDocument* self);
bool XTextDocument_isUndoAvailable(const XTextDocument* self);
bool XTextDocument_isRedoAvailable(const XTextDocument* self);
/** @brief 清空指定撤销/重做栈（对标 clearUndoRedoStacks）。
 * @details 清空导致可用性变化时发射 undoAvailable(false)/redoAvailable(false)
 *          （Qt 同语义）。
 * @param self 目标文档。
 * @param stacks XTDStacks 位组合（默认双栈）。
 */
void XTextDocument_clearUndoRedoStacks(XTextDocument* self, int stacks);
/** @brief 撤销步数（对标 availableUndoSteps；禁用时 0）。 */
int XTextDocument_availableUndoSteps(const XTextDocument* self);
/** @brief 重做步数（对标 availableRedoSteps 的 Qt 保守口径：qMax(undoStack.size()-undoState-1, 0)，qtextdocument_p.h:186；undo 一步后恰 0 而 isRedoAvailable()==true——Qt 同款；禁用时 0）。 */
int XTextDocument_availableRedoSteps(const XTextDocument* self);

/* ===== [2026-12-02 AC30] 撤销栈字节预算（X 独有扩展；Qt 无对应 API） ===== */
/**
 * @brief      设置撤销栈**字节预算**（病态缓解；缺省 0=不限）。
 * @details    Qt 6.8 的 undoStack 无界（qtextdocument_p.h:313 QList 只增），
 *             快照制撤销在逐键块外编辑下每步压一份**整文档快照**，万步 ×
 *             50KB 文档 ≈ 500MB+ 病态驻留——本预算按**字节**封顶缓解：
 *             - **缺省 0=不限**：文档层缺省行为与 Qt 无界栈逐位等价
 *               （availableUndoSteps 无上限、Custom 条目永不因栈深提前
 *               释放）——矩阵「栈深无界=Qt 一致」判定不变；
 *             - **非 0 时**：预算总额同时涵盖 undo 与 redo 两侧，压栈后两侧
 *               载荷字节和 > 预算即循环丢弃**最老**一步（历史淘汰，非拒新步）
 *               直至 ≤ 预算或撤销侧只剩 1 步保底——中途收紧预算时正是 redo 侧
 *               字节把 undo 侧压到这至少 1 步；单步超预算放行=软上限，不丢光栈；
 *             - **不是步数硬上限**：预算按字节估算，大量小步不触顶照常
 *               累积（与 AC27 拆掉的旧 50 步定长闸本质不同）；
 *             - **Custom 条目**：预算不计条目对象大小（不可测），但淘汰
 *               到 Custom 槽时条目析构**恰一次**（单侧持有守恒：条目要么
 *               在撤销侧要么在重做侧，淘汰只作用于撤销侧、此刻重做侧无
 *               同一条目）；
 *             - 计量点在六路搬移点旁配对增减（压栈 +、丢最老 −、弹槽 −、
 *               清栈 −、undo/redo 搬运两侧同函数配对），漏记一侧即单调
 *               漂移 ⇒ 淘汰误触发/永不触发。
 *             病态缓解由装配层（XTextEdit 富文本文档镜像装配处）显式开启；
 *             建议装配缺省 64 MiB（67108864 字节，≈8× 压缩万步×50KB 病态，
 *             正常会话永不触顶）。
 * @param      self 目标文档；NULL 忽略。负值按 0（不限）处理。
 * @note       锁：`XTextDocumentApi.undoBudgetEvictsOldest` /
 *             `.undoBudgetKeepsCustomDestructOnce` /
 *             `.undoBudgetZeroKeepsQtUnbounded`。
 */
void XTextDocument_setUndoBudgetBytes(XTextDocument* self, int64_t budgetBytes);
/** @brief 查询撤销栈字节预算（缺省 0=不限；NULL 返回 0）。 */
int64_t XTextDocument_undoBudgetBytes(const XTextDocument* self);

/* ===== 默认格式 ===== */
/** @brief 设置本文档默认字符格式（对标 defaultFont 属性的格式子集）。
 * @details 每文档独立存储（对标 Qt defaultFont 属性）；深拷贝字符串字段。
 */
void XTextDocument_setDefaultFormat(XTextDocument* self, const XTDCharFormat* fmt);
/** @brief 查询本文档默认字符格式（借用指针；self 为 NULL 返回 NULL）。 */
const XTDCharFormat* XTextDocument_defaultFormat(const XTextDocument* self);

/* ===== §B16 文本格式池（对标 Qt QTextFormatCollection 的去重格式集合） ===== */

/**
 * @brief      枚举文档用到的格式（对标 Qt formatCollection() 的格式集合；
 *         去重枚举：同格式的多个片段共享池中同一条目）。
 * @details    池条目按「XTextFormat_equal 逐属性相等」去重；条目一旦分配
 *         不复回收（Qt formats[] 的空洞保留同口径——片段格式被改后旧条目
 *         仍留在池中，只是不再有片段指向它）。返回值为池条目数。
 * @param      self 目标文档；NULL 返回 0。
 * @param      out 输出数组（借用指针填入；可为 NULL=只取数量）。池条目
 *         为文档内部存储借用，随文档修改/释放失效，禁止释放。
 * @param      cap out 数组容量；out 为 NULL 时忽略。
 * @return     池条目数（去重格式总数）。
 */
int XTextDocument_allFormats(const XTextDocument* self,
                             const XTextFormat** out, int cap);

/**
 * @brief      查询池条目数（allFormats 的数量口径便捷版）。
 */
int XTextDocument_formatPoolCount(const XTextDocument* self);

/**
 * @brief      查询片段格式在池中的索引（未入池/越界返回 -1）。
 * @param      self 目标文档。
 * @param      blockIndex、fragIndex 片段定位。
 * @return     池索引（0 起）；片段不存在或未入池 -1。
 */
int XTextDocument_fragmentPoolIndex(const XTextDocument* self,
                                    int blockIndex, int fragIndex);

/* ===== §B16 内联字符格式 ⇄ 属性格式转换桥 ===== */

/**
 * @brief      内联字符格式 → 属性格式（XTDCharFormat 字段逐项落表）。
 * @details    字段映射（XTextFormatPropertyId 键）：fontFamily→FontFamilies
 *         （Qt 6.8 setFontFamily 同款落表键）、anchorHref→AnchorHref、
 *         bold→FontWeight(400/700)、italic→FontItalic、underline→
 *         FontUnderline（兼容键，fontUnderline() 读路径的回落分支消费）、
 *         strikeOut→FontStrikeOut、superScript/subScript→
 *         TextVerticalAlignment、**已设位的三基线→TextSuperScriptBaseline
 *         (0x2025)/TextSubScriptBaseline(0x2026)/TextBaselineOffset(0x2027)
 *         （基线六行簇 2026-11-30；未设位不落表——「属性未设」语义）**、
 *         **overline→FontOverline(0x2006)（仅 true 落表；false 不落键，
 *         反向桥缺省 false 等价）；已设位字距→FontLetterSpacing
 *         (0x1FE1)+FontLetterSpacingType(0x1FE9)；已设位词距→
 *         FontWordSpacing(0x1FE2)（SP-05 2026-12-05；未设位不落表）**、
 *         fgColor→ForegroundBrush、bgColor→
 *         BackgroundBrush、fontPointSize(>0)→FontPointSize。字段「零值」
 *         的落表规则是确定性的（bool=false 也落表、色 0=未落），同一内联
 *         格式恒映射同一属性格式——池去重依赖该确定性。
 * @param      dst 目标属性格式；先释放旧载荷再接收。
 * @param      src 内联格式；NULL 视为空格式（dst 清空为 Invalid）。
 */
void XTextDocument_charFormatToTextFormat(XTextFormat* dst,
                                          const XTDCharFormat* src);

/**
 * @brief      属性格式 → 内联字符格式（转换桥反向；渲染等价性验证用）。
 * @details    只认 CharFormat 关心的键：FontFamilies（String 单族）、
 *         AnchorHref、FontWeight(≥500 视为 bold)、FontItalic、
 *         FontUnderline（兼容键；TextUnderlineStyle 优先，对齐
 *         QTextCharFormat::fontUnderline 的读序）、FontStrikeOut、
 *         TextVerticalAlignment（SuperScript/SubScript）、
 *         **TextSuperScriptBaseline(0x2025)/TextSubScriptBaseline(0x2026)/
 *         TextBaselineOffset(0x2027)（键在线性表即落值+已设位；基线六行簇
 *         2026-11-30）**、**FontOverline(0x2006)→overline；
 *         FontLetterSpacing(0x1FE1)/FontLetterSpacingType(0x1FE9) 存在→
 *         字距已设位+值+类型（类型 1=绝对 px，其余=百分比）；
 *         FontWordSpacing(0x1FE2) 存在→词距已设位+值（SP-05 2026-12-05）**、
 *         ForegroundBrush、BackgroundBrush、FontPointSize（>0 落 uint16，
 *         越界钳制 ≤96——xtd_parseFontSize 同口径）。
 * @param      dst 输出内联格式；**字符串字段（fontFamily/anchorHref）由本
 *         函数新建**，调用方对旧实例须先 xtd 同款清理（或提供空壳）；
 *         dst 为 NULL 忽略。
 * @param      src 属性格式；NULL 视为空格式。
 */
void XTextDocument_textFormatToCharFormat(XTDCharFormat* dst,
                                          const XTextFormat* src);

/* ===== 内容脏标记（对标 QTextDocument::markContentsDirty） ===== */

/**
 * @brief      标记内容脏（对标 markContentsDirty(from, length)，
 *         qtextdocument.cpp:615-625：登记 documentChange 区间并通知布局
 *         重排）。
 * @details    区间合并逐字对齐 QTextDocumentPrivate::documentChange
 *         （qtextdocument_p.cpp:1229-1244）：首次直接登记；后续
 *         start=min(from, dirtyFrom)、end=max(from+length, dirtyFrom+
 *         dirtyLength)、diff=max(0, end-start-dirtyLength)，From=start、
 *         两长度 += diff。
 *         合并后按 Qt 收口：**有布局器**（documentLayout() 非 NULL）时以
 *         合并后的 (From, OldLength, Length) 调
 *         XTextDocumentLayout_documentChanged 并复位脏区（Qt
 *         `if (d->lout) { lout->documentChanged(docChangeFrom,
 *         docChangeOldLength, docChangeLength); docChangeFrom = -1; }`）；
 *         **无布局器**时保留脏区供 isContentsDirty/contentsDirty* 查询
 *         （Qt 的 `if (d->lout)` 同款）。
 * @param      self 目标文档；NULL 忽略。
 * @param      from 变更起点（负值原样登记，Qt 不钳）。
 * @param      length 变更长度。
 */
void XTextDocument_markContentsDirty(XTextDocument* self, int from,
                                     int length);

/** @brief 是否有未收口的内容脏区（对标 docChangeFrom >= 0 的判定）。 */
bool XTextDocument_isContentsDirty(const XTextDocument* self);

/** @brief 查询脏区起点（无脏区返回 -1）。 */
int XTextDocument_contentsDirtyFrom(const XTextDocument* self);

/** @brief 查询脏区长度（无脏区返回 0）。 */
int XTextDocument_contentsDirtyLength(const XTextDocument* self);

/**
 * @brief      复位内容脏区（布局消费方收口动作；对标 Qt 布局器在
 *         documentChanged 回调后 `docChangeFrom = -1` 的复位，
 *         qtextdocument.cpp:621-623）。markContentsDirty 在有布局器时
 *         自动调用本函数；外部布局器接管脏区时也可显式调用。
 */
void XTextDocument_resetContentsDirty(XTextDocument* self);

/* ==================== W2-a 文档级编辑 API（对标 QTextCursor 的
 *    文档侧承载；XTextCursor 与 W3 Markdown/打印消费） ==================== */

/**
 * @brief      在文档位置 pos 插入 UTF-8 文本（对标 QTextCursor::insertText
 *             的无格式重载）。
 * @details    - 位置口径与光标一致：pos ∈ [0, characterCountBytes-1]，越界钳位；
 *               pos 落在块分隔符上（= 块文本尾）视为块尾插入位。
 *             - **格式继承**（qtextcursor.cpp:1857-1889 charFormat 规则）：
 *               块中间/尾部继承**前一个字符**的片段格式；块首且块非空继承
 *               **块首字符**的格式；空块继承**前一块最后一个字符**的格式
 *               （Qt 的分隔符片段格式口径）；文档首空块继承文档缺省格式。
 *             - 文本中的 '\n'、U+2029（UTF-8 E2 80 A9）、'\r'（'\r\n' 合并
 *               一个）按块分隔符处理——拆块插入（qtextcursor.cpp:1441-1457）；
 *               块数达 XTD_MAX_BLOCKS 时多余分隔符丢弃、文本并入当前块
 *               （有界子集，同解析器口径）。
 *             - 与其它编辑入口同账：撤销快照（带元数据）、m_formatPool 影子、
 *               markContentsDirty 区间、精确 contentsChange 区间
 *               (插入起点, 0, 新增字节数)——编辑块内挂起合并（见
 *               beginEditBlock）。
 * @param      self 目标文档；NULL 或 utf8 为 NULL/空串时无操作（返回 0）。
 * @param      pos 文档字符位置（字节口径；越界钳位）。
 * @param      utf8 UTF-8 文本。
 * @return     实际新增的文档字符数（含新块分隔符）；无操作返回 0。
 */
int XTextDocument_insertTextAt(XTextDocument* self, int pos,
                               const char* utf8);

/**
 * @brief      在文档位置 pos 插入带显式内联格式的 UTF-8 文本
 *             （insertTextAt 的格式重载，对标 insertText(text, format)）。
 * @param      self 目标文档。
 * @param      pos 文档字符位置。
 * @param      utf8 UTF-8 文本；NULL/空串无操作（仅按 insertTextAt 口径
 *             返回 0，不额外删选区——选区语义属光标层）。
 * @param      fmt 显式内联格式；NULL 等价 insertTextAt（继承格式）。
 * @return     实际新增的文档字符数；无操作返回 0。
 */
int XTextDocument_insertTextAtFmt(XTextDocument* self, int pos,
                                  const char* utf8, const XTDCharFormat* fmt);

/**
 * @brief      删除文档区间 [from, from+len)（对标 QTextCursorPrivate::remove
 *             的文档承载；removeSelectedText/deleteChar 消费）。
 * @details    - 跨块删除按 Qt 口径合并：**被删区间起点所在块保留**（其块
 *               属性与剩余文本不变），中间整块删除，终点块剩余文本并入
 *               保留块尾部，后续块前移（本机 Qt 6.8.0 探针 N1/N1c：跨块
 *               删除后单块、保留起点块对齐）。
 *             - 区间含文档末尾分隔符时文档收拢为一块（Qt select(Document)+
 *               removeSelectedText 探针口径：删空后恒剩 1 空块）。
 *             - 同账事项同 insertTextAt：撤销快照（带元数据）、池影子、
 *               markContentsDirty、精确 contentsChange (from, len, 0)。
 * @param      self 目标文档。
 * @param      from 删除起点（负值按 0）。
 * @param      len 删除字符数（越尾钳位；<=0 无操作）。
 * @return     实际删除的文档字符数；无操作返回 0。
 */
int XTextDocument_removeRange(XTextDocument* self, int from, int len);

/**
 * @brief      removeRange 的光标操作口径版（XTextCursor 消费）。
 * @param      op XTDUndoOp：KeepCursor=删除起点光标保持（deleteChar 族，
 *             undo 后光标原位，Qt 探针 N2c）；MoveCursor=删除尾随变更
 *             （选区删除时 position 在选区尾/回格，undo 后光标落删除起点，
 *             Qt 探针 N1/N2d）。
 */
int XTextDocument_removeRangeOp(XTextDocument* self, int from, int len,
                                int op);

/**
 * @brief      读取文档位置 pos 的字符格式（内联口径；对标
 *             QTextCursor::charFormat() 的派生规则，qtextcursor.cpp
 *             :1857-1889）：块中/尾继承前一字符的片段格式；块首且块非空
 *             继承块首字符；空块继承前块末字符（Qt 分隔符片段格式口径）；
 *             文档首空块继承文档缺省格式。XTextCursor 的格式读取与插入
 *             继承、W3 直取均走本入口（单一定义点）。
 * @param      self 目标文档。
 * @param      pos 文档字符位置（越界钳位）。
 * @param      out 输出内联格式（先清旧字符串字段再接收；NULL 忽略）。
 */
void XTextDocument_charFormatAt(const XTextDocument* self, int pos,
                                XTDCharFormat* out);

/**
 * @brief      对选区内所有块整值替换段落格式标量（对标
 *             QTextCursor::setBlockFormat 的块遍历，qtextcursor.cpp
 *             :743-784 + 探针 P12；XTextCursor_setBlockFormat 消费）。
 * @details    [from, from+len) 覆盖的每块：alignment/indentLevel/
 *             headingLevel 逐块替换；列表归属与 CSS 类串不在属性承载内
 *             原样保留。同账：撤销快照（op=KeepCursor）、
 *             markContentsDirty、精确 contentsChange (首块起点, 跨块长,
 *             跨块长)（Qt BlockFormatChanged 的 documentChange 口径）。
 * @param      self 目标文档。
 * @param      from 区间起点；len 区间长度（纯定位块范围）。
 * @param      alignment XTDAlignment 位组合（直接落块）。
 * @param      indent 段缩进级（int16_t 范围钳位）。
 * @param      heading 标题级（0-6 之外按 0）。
 * @return     被改写的块数（无变化返回 0）。
 */
int XTextDocument_setBlockFormatRange(XTextDocument* self, int from,
                                      int len, int alignment, int indent,
                                      int heading);

/**
 * @brief      查询块是否为水平线（对标块格式含
 *             `QTextFormat::BlockTrailingHorizontalRulerWidth`，
 *             qtextformat.h:129）。
 * @details    Qt 的水平线是**块格式属性**（值 QTextLength）；本框架无块级
 *             属性表 ⇒ 以 `XTDBlock::isHorizontalRule` 位承载同一事实
 *             （Markdown 导入 qtextmarkdownimporter.cpp:300 置位，
 *             `XTextDocument_toMarkdown` 按 qtextmarkdownwriter.cpp:491-493
 *             写 `- - -`）。**Markdown 导入产生的水平线块文本为空**；
 *             程序化置位不清文本（导出按属性优先丢弃块文本，见 setter）。
 * @param      self 目标文档；NULL 返回 false。
 * @param      blockIndex 块序号（越界返回 false）。
 * @return     是水平线块返回 true。
 */
bool XTextDocument_blockIsHorizontalRule(const XTextDocument* self,
                                         int blockIndex);
/**
 * @brief      设置/清除块的水平线标记（对标 QTextBlockFormat 的
 *             BlockTrailingHorizontalRulerWidth 属性开关）。
 * @details    与 QTextCursor::setBlockFormat 同口径：变更前压撤销快照，
 *             按 BlockFormatChanged 的区间口径发 contentsChange（区间 =
 *             该块文本范围，from/removed/added 同长；见
 *             XTextDocument_setBlockFormatRange）。同值早退。
 *             置位时**不清块文本**（Qt 允许空块之外的块带该属性，导出时
 *             按属性优先、写 `- - -` 并丢弃块文本，qtextmarkdownwriter.cpp:
 *             491-493 在片段循环之前 return 0）。
 * @param      self 目标文档；NULL 忽略。
 * @param      blockIndex 块序号（越界忽略）。
 * @param      on true=置位；false=清除。
 */
void XTextDocument_setBlockHorizontalRule(XTextDocument* self,
                                          int blockIndex, bool on);

/**
 * @brief      对文档区间 [from, from+len) 应用字符格式（对标
 *             QTextDocumentPrivate::setCharFormat 的 SetFormat/MergeFormat
 *             两档；XTextCursor_setCharFormat/mergeCharFormat 消费）。
 * @details    区间端点先按字节位拆片段（片段边界外的半覆盖片段劈开），
 *             区间内片段整段替换（SetFormat）或在属性空间合并（MergeFormat
 *             ——XTextFormat_merge，冲突 modifier 优先）；逐片段经格式池
 *             upsert 同步影子；快照 + 精确 contentsChange (from, len, len)
 *             （Qt CharFormatChanged 的 documentChange 口径；undo 元数据
 *             delta=0 不动光标）。
 * @param      self 目标文档。
 * @param      from 区间起点（负值按 0）。
 * @param      len 区间长度（越尾钳位；<=0 无操作返回 0）。
 * @param      fmt 字符格式（属性格式口径）；NULL 忽略。
 * @param      merge true=MergeFormat（合并）；false=SetFormat（整段替换）。
 * @return     被应用的片段数；无操作返回 0。
 */
int XTextDocument_setCharFormatRange(XTextDocument* self, int from, int len,
                                     const XTextCharFormat* fmt, bool merge);

/**
 * @brief      在文档位置 pos 插入一个块分隔符（对标 QTextCursor::insertBlock
 *             的文档承载）：pos 所在块按 pos 拆成两块，**两块均继承原块的
 *             段属性**（对齐/缩进/标题级——本机 Qt 6.8.0 探针 N3b：中缝
 *             insertBlock 后两块对齐一致）。
 * @details    同账事项同 insertTextAt：精确 contentsChange (pos, 0, 1)、
 *             撤销快照（带元数据）、池影子（片段拆分后重登记）。
 *             **[B3] 表格约束**：pos 落在表格单元格块内时**一律拒绝**返回 0
 *             （不论是否在编辑块内）——本层一格只承载一个块，拆格会产生不
 *             属于任何格的游离块（渲染被整表消费跳过 ⇒ 不可见文本）。
 *             Markdown 导入改用「文档尾追加」建格（不入此路径）。
 * @param      self 目标文档。
 * @param      pos 文档字符位置（块首插入=在 pos 前另起新块语义；块尾插入
 *             =原块保持、新空块跟随；越界钳位）。
 * @return     新增字符数（成功 1；块数达 XTD_MAX_BLOCKS 或无效参数返回 0）。
 */
int XTextDocument_insertBlockAt(XTextDocument* self, int pos);

/**
 * @brief      开启编辑块（对标 QTextCursor::beginEditBlock →
 *             QTextDocumentPrivate::beginEditBlock）：块内多次编辑合并为
 *             **一步撤销**——撤销快照只在块开始压一次，信号在 endEditBlock
 *             按合并区间发一次（Qt finishEdit 的编辑块口径；本机探针 N8）。
 *             嵌套调用按深度计数（Qt 同：内层 begin/end 不关块）。
 * @param      self 目标文档；NULL 忽略。
 */
void XTextDocument_beginEditBlock(XTextDocument* self);

/**
 * @brief      关闭编辑块（对标 endEditBlock）：顶层块关闭时——
 *             - 块内有过编辑：按合并区间发一条 contentsChange + 一次
 *               contentsChanged / blockCountChanged（去重），撤销栈里该步
 *               的元数据回填为合并区间；
 *             - 块内零编辑：撤销占位快照弹回（Qt：无命令不占撤销步），
 *               不发任何内容信号。
 * @param      self 目标文档；NULL 忽略。
 */
void XTextDocument_endEditBlock(XTextDocument* self);

/** @brief 当前是否处于编辑块内（对标 isInEditBlock；嵌套期间恒真）。 */
bool XTextDocument_isInEditBlock(const XTextDocument* self);

/* ==================== 信号 ==================== */

void* XTextDocument_contentsChanged_signal(XTextDocument* self);
/** @brief contentsChange(from, charsRemoved, charsAdded) 信号。
 * @details 先于 contentsChanged 与 blockCountChanged 发射（对标 Qt
 *          `QTextDocumentPrivate::finishEdit` 的发射顺序，qtextdocument_p.cpp
 *          :1180-1223：contentsChange → contentsChanged → blockCountChanged）。
 *
 *          **精确区间**（本轮对齐）：知道确切区间的入口登记 from/removed/
 *          added 后按 Qt 口径发射——
 *          - `appendBlock`：(末块文本尾, 0, 1)（新增块的块分隔符；本机 Qt
 *            6.8 探针 "ab" 后 insertBlock ⇒ contentsChange(2,0,1)）；
 *          - `addFragment`：(该块文本尾, 0, 文本字节长)（探针尾部 insertText
 *            ("cd") ⇒ contentsChange(3,0,2)）；
 *          - `clear`：(0, 旧 characterCountBytes, 0)（qtextdocument_p.cpp:245-248
 *            的 `emit q->contentsChange(0, len, 0)`；探针 clear 后
 *            contentsChange(0,6,0)）；
 *          - `setPlainText`：先 clear 一条，再 (0, 0, 新 characterCountBytes)
 *            （探针 setPlainText("q") 覆盖旧内容 ⇒ (0,6,0) + (0,0,2)）；
 *          - **块数上限裁剪**：独立补一条 (0, 被裁块字符数, 0)，被裁块字符
 *            数 = Σ(块文本字节 + 1 个块分隔符)（探针 maximumBlockCount=2
 *            裁掉 "1"/"2" 两块 ⇒ contentsChange(0,4,0)；再裁 "3" ⇒ (0,2,0)）。
 *
 * @note       未登记精确区间的入口（HTML 解析、撤销/重做恢复、格式类变更）
 *             退回**全量汇总**口径：(0, 上次发射后的字符数, 本次裁剪前字符数)。
 *             也即 from 恒 0，removed/added 是整文档字符数口径，不是 Qt 的
 *             字符级差异定位——这是快照制文档的已知偏差，见对齐台账。
 * @note       裁剪与产生它的变更在同一漏斗里连续发两条 contentsChange（Qt 是
 *             两个独立编辑块：中途还各有一条 contentsChanged/blockCountChanged）。
 *             本库收尾只发**一次** contentsChanged/blockCountChanged（最终态）；
 *             需要逐编辑块时序的消费方见对齐台账「deferred」。
 */
void* XTextDocument_contentsChange_signal(XTextDocument* self, int from,
                                          int charsRemoved, int charsAdded);
void* XTextDocument_blockCountChanged_signal(XTextDocument* self, int newCount);
void* XTextDocument_modificationChanged_signal(XTextDocument* self, bool modified);

void XTextDocument_setBlockIndentLevel(XTextDocument* self, int blockIndex, int level);
int XTextDocument_blockIndentLevel(const XTextDocument* self, int blockIndex);
void XTextDocument_setBlockListItem(XTextDocument* self, int blockIndex, bool isItem, bool ordered);

/* ---- [B9/SP-04 2026-12-08] CSS 盒面三属性读取（margin/padding/
 * line-height；写入面在 HTML/CSS 导入路径，本组只读）----
 * 「已设」与「未设」可辨：margin/padding 按边位（setMask），line-height
 * 按类型档。未设边的取值 getter 恒返 0（不要拿 0 当"已设 0"——先查
 * Set）。当前消费面是解析后可查（台账锁定项）；布局/绘制端消费属布局
 * lane（leftover 登记）。 */
/** @brief 块的 margin 某边是否已设（CSS 声明命中过）。 */
bool XTextDocument_blockMarginSet(const XTextDocument* self, int blockIndex,
                                  int side);
/** @brief 块的 margin 某边值（px；未设返回 0，可用 Set 辨别）。 */
double XTextDocument_blockMargin(const XTextDocument* self, int blockIndex,
                                 int side);
/** @brief 块的 padding 某边是否已设。 */
bool XTextDocument_blockPaddingSet(const XTextDocument* self, int blockIndex,
                                   int side);
/** @brief 块的 padding 某边值（px；未设返回 0）。 */
double XTextDocument_blockPadding(const XTextDocument* self, int blockIndex,
                                  int side);
/** @brief 块的行高类型（XTDLineHeightType；未设=0）。 */
int XTextDocument_blockLineHeightType(const XTextDocument* self,
                                      int blockIndex);
/** @brief 块的行高值（比例档=百分数 100=单倍 / 固定档=px；未设返回 0）。 */
double XTextDocument_blockLineHeight(const XTextDocument* self,
                                     int blockIndex);

/* ---- 列表格式三属性（对标 QTextListFormat::Style/Start/NumberSuffix）----
 * 与 setBlockListItem 同族：块级标量、非列表块也可写（渲染层只在
 * isListItem 时消费）；三个 setter 各自压一步撤销快照并发一次变更。 */
/**
 * @brief 设置块的列表样式（对标 QTextListFormat::setStyle）。
 * @param self 目标文档。
 * @param blockIndex 块序号（越界忽略）。
 * @param style XTDListStyle（-1..-8 为具体样式；0 = 显式 ListStyleUndefined
 *        —— Qt 语义「该列表无标记」，HTML `<ul type="none">` 走这里）；
 *        其它非法值按「未设」清零（渲染层按 isOrdered 回落 Disc/Decimal）。
 */
void XTextDocument_setBlockListStyle(XTextDocument* self, int blockIndex, int style);
/** @brief 读取块的列表样式（对标 QTextListFormat::style）。 @return
 *         XTDListStyle；未设返回 XTDListStyle_Undefined(0)。 */
int XTextDocument_blockListStyle(const XTextDocument* self, int blockIndex);
/**
 * @brief 设置列表起始序号（对标 QTextListFormat::setStart，Qt 6.6+）。
 * @details 显式记「已设」位——0 是合法起始序号（Qt 6.8.0 探针 `0. a`
 *          ⇒ start=0、首项「0.」），不能与「未设」共用 0。
 * @param start 起始序号（钳到 int16 范围）。
 */
void XTextDocument_setBlockListStart(XTextDocument* self, int blockIndex, int start);
/** @brief 读取列表起始序号（对标 QTextListFormat::start）。 @return
 *         已设则返回设置值；未设返回 1（Qt QTextListFormat 构造即 setStart(1)）。 */
int XTextDocument_blockListStart(const XTextDocument* self, int blockIndex);
/**
 * @brief 设置有序序号后缀字符（对标 QTextListFormat::setNumberSuffix）。
 * @details 本框架只承载 Markdown/HTML 会产生的两档：'.'（Qt 缺省）与
 *          ')'（Markdown `1)`）；其它字符按 '.' 落。
 * @param suffix 后缀字符（'.' 或 ')'）。
 */
void XTextDocument_setBlockListSuffix(XTextDocument* self, int blockIndex, int suffix);
/** @brief 读取有序序号后缀字符。 @return '.'（缺省）或 ')'。 */
char XTextDocument_blockListSuffix(const XTextDocument* self, int blockIndex);
/**
 * @brief 一次写入列表格式（style/start/suffix/listFresh）的原子入口。
 * @details 与逐属性 setter 语义相同，但只压一步快照、只发一次变更——
 *          Markdown 导入逐项调用逐属性 setter 会为同一块产生 4 次全文
 *          快照与 4 条 contentsChanged。HTML 导入共用同一**写层**但不经
 *          本入口（setHtml 是批量路径：不逐块压快照/发信号，末尾统一
 *          xtd_changed，同 Qt 单编辑块收口）。
 * @param style/suffix 同逐属性 setter。
 * @param start 起始序号（恒为「已设」）。
 * @param fresh 该块是否为所在层新列表的首项（序号重起标记）。
 */
void XTextDocument_setBlockListFormat(XTextDocument* self, int blockIndex,
                                      int style, int start, int suffix,
                                      bool fresh);
/**
 * @brief 列表项标记文本（对标 QTextList::itemText，qtextlist.cpp:134-235）。
 * @details 按块自身的 style/start/suffix 生成序号文本：itemNumber =
 *          itemIndex + start - 1；Decimal 十进制、Alpha 26 进制（越界回落
 *          十进制，同 Qt）、Roman 罗马数字（<5000；≥5000 与 Qt 一样返回
 *          "?"，itemNumber<1 回落十进制）。无序三态（Disc/Circle/Square）
 *          返回空串——Qt 渲染层对无序列表画几何标记、从不调用 itemText
 *          （qtextdocumentlayout.cpp:2144-2146/2217-2225）；Qt 的
 *          QTextList::itemText 对无序列表返回裸后缀 "." 是该 switch 的
 *          不可达 default 分支，不作为契约。
 * @param self 目标文档（借用）。
 * @param blockIndex 块序号（越界返回 0）。
 * @param itemIndex 列表内从 **1 起**的序号（渲染层逐层计数同口径）。
 * @param out 输出缓冲；NULL 或 cap<=0 时不做度量、直接返回 0。
 * @param cap 缓冲容量（含 NUL）。
 * @return **实际写入**的字节数（不含 NUL；缓冲不足时按截断后的实际长度
 *         返回，恒 NUL 结尾；无序列表/参数非法返回 0）。
 */
int XTextDocument_listItemText(const XTextDocument* self, int blockIndex,
                               int itemIndex, char* out, int cap);
/** @brief 一次设置整块粗体（Markdown 表头 cell 级粗体入口）。
 * @details 表头粗体在 Qt 是 **cell format**（qtmi.cpp:280-282
 *          `fmt.setFontWeight(QFont::Bold); cell.setFormat(fmt)`），覆盖
 *          整格所有片段（含行内强调/代码）。逐片段 setFragmentBold 会在
 *          导入编辑块内各压一步快照；本入口对整块片段一次落位、只压一步。
 */
void XTextDocument_setBlockBold(XTextDocument* self, int blockIndex, bool bold);

/* ---- Markdown 表格单元格（QTextTable 单元格块承载的回落入口）----
 * 表格按 Qt QTextMarkdownImporter 的落盘形态承载为**一单元格一块**
 * （qtmi.cpp:292-296 + 本机 Qt 6.8.0 探针）。自 B3 起行列号/结构的唯一
 * 事实源是文档表格容器（XTDTable，见下方 table 族 API）；本入口在标记
 * 块位的同时**把块注册进容器**（相邻单元格自动并入当前表、否则新开表），
 * 块的 isTable/tableRow/tableCol 位是容器写出的派生镜像。
 * 渲染层（XTextEdit 预览）按容器行列聚合；toHtml 把连续同组块序列化成
 * `<table><tr><td>`（读镜像，与容器同步）。 */
/**
 * @brief 标记块为表格单元格、写入行列号并注册进表格容器（原子入口）。
 * @details Markdown 导入的落盘入口：单元格块行优先连续时自动并入上一
 *          单元格所在表（行 0 首格新建表）；已在表内且行列同值则早退。
 * @param self 目标文档。
 * @param blockIndex 块序号（越界忽略）。
 * @param row 行号（0 起；钳到 0..255；0=表头行）。
 * @param col 列号（0 起；钳到 0..255）。
 */
void XTextDocument_setBlockTableItem(XTextDocument* self, int blockIndex,
                                     int row, int col);
/** @brief 块是否表格单元格（对标 Qt 块是否在某 QTextTable 内；读容器镜像位）。
 * @return 1=表格单元格；0=普通块/越界。 */
bool XTextDocument_blockIsTableItem(const XTextDocument* self, int blockIndex);
/** @brief 单元格行号（越界/非表格返回 -1）。 */
int XTextDocument_blockTableRow(const XTextDocument* self, int blockIndex);
/** @brief 单元格列号（越界/非表格返回 -1）。 */
int XTextDocument_blockTableCol(const XTextDocument* self, int blockIndex);

/* ---- [B3] 可编辑表格容器（对标 QTextTable / QTextTableCell）----
 * 设计口径见文件前段 XTDTable 注释：容器是行列/结构的**唯一事实源**，
 * 块的 isTable/tableRow/tableCol 位是它写出的派生镜像。
 * 结构操作的撤销口径：每个改结构的调用**恰好一步撤销**（快照制：文本 +
 * 表格载荷一起压栈；undo 后结构与文本同时复原——见 XTextDocument.c
 * xtd_saveSnapshot/xtd_tablesSerialize）。
 * 越界/非法入参一律安全返回（-1/0/NULL），不崩、不改文档。 */

/**
 * @brief      在当前光标位置插入 rows×cols 表格（对标 QTextCursor::insertTable）。
 * @details    落盘形态对齐 Qt 6.8.0 offscreen 探针：`insertTable(2,2)` 于空文档
 *             ⇒ blocks=6（前导空块 + 4 单元格块 + 尾随空块）、
 *             toPlainText=«\n\n\n\n\n»；在 "hello" 的 pos=p 处插入 ⇒ 前块
 *             "hel"、单元格块、尾块 "lo"（qtextcursor.cpp:2148-2158 的位置
 *             语义：光标落进表格首格前，报告 position=pos+1）。
 *             单元格承载块为空块；文档块预算不足（XTD_MAX_BLOCKS）或已有
 *             表格容量分配失败时整操作失败（**不留半张表**）。
 * @param      self 目标文档；NULL 返回 -1。
 * @param      rows 行数（≥1；0/负值返回 -1）。
 * @param      columns 列数（≥1；0/负值返回 -1）。
 * @return     新表格下标；失败 -1。
 */
int XTextDocument_insertTable(XTextDocument* self, int rows, int columns);
/**
 * @brief      在指定文档位置插入 rows×cols 表格（对标 QTextCursor::insertTable
 *             于显式 position；insertTable 的定位重载）。
 * @details    位置落在既有表格的单元格块内时拒绝（返回 -1）——本层不支持
 *             表格嵌套，且「单元格块连续」不变量不允许外来块插入表内。
 * @param      self 目标文档。
 * @param      pos 文档字符位置（越界钳位到 [0, characterCountBytes-1]）。
 * @param      rows 行数（≥1）。
 * @param      columns 列数（≥1）。
 * @return     新表格下标；失败 -1。
 */
int XTextDocument_insertTableAt(XTextDocument* self, int pos, int rows,
                                int columns);
/** @brief 表格数（对标文档内 QTextTable 对象数）。 */
int XTextDocument_tableCount(const XTextDocument* self);
/** @brief 按下标取表格（**借用**，随文档修改/析构失效；越界 NULL）。 */
XTDTable* XTextDocument_tableAt(XTextDocument* self, int tableIndex);
/** @brief 按下标取表格（const 借用；越界 NULL）。 */
const XTDTable* XTextDocument_tableAt_const(const XTextDocument* self,
                                            int tableIndex);
/**
 * @brief      定位文档位置所在的表格（对标 QTextTable::cellAt(position)
 *             之上的 QTextCursor::currentTable 语义）。
 * @return     表格下标；不在任何表格内/越界返回 -1。
 */
int XTextDocument_tableAtPosition(const XTextDocument* self, int position);
/**
 * @brief      定位块所在的表格与单元格行列（渲染/命中用的单次查询）。
 * @param      self 目标文档。
 * @param      blockIndex 块下标。
 * @param      row 输出行号（可为 NULL）。
 * @param      column 输出列号（可为 NULL）。
 * @return     表格下标；该块不是表格单元格/越界返回 -1。
 */
int XTextDocument_tableAtBlock(const XTextDocument* self, int blockIndex,
                               int* row, int* column);
/** @brief 表格行数（越界返回 0）。 */
int XTextDocument_tableRows(const XTextDocument* self, int tableIndex);
/** @brief 表格列数（越界返回 0）。 */
int XTextDocument_tableColumns(const XTextDocument* self, int tableIndex);
/**
 * @brief      单元格（对标 QTextTable::cellAt(row,col) 的句柄）。
 * @details    [B11] 合并态语义对齐 Qt：被覆盖（continued）位置返回其
 *             **主格**（Qt grid 存主格 fragment，qtexttable.cpp:548-563
 *             直接命中；探针 P0/P7 实测 continued 位置返回主格句柄）。
 * @return     借用单元格指针；越界/空表返回 NULL（Qt 返回 isValid()==false
 *             的 QTextTableCell——本层用 NULL 表达同一「无效格」语义）。
 */
const XTDTableCell* XTextDocument_tableCellAt(const XTextDocument* self,
                                              int tableIndex, int row,
                                              int column);
/** @brief 单元格承载块下标（越界/空槽返回 -1）。 */
int XTextDocument_tableCellBlockIndex(const XTextDocument* self,
                                      int tableIndex, int row, int column);
/**
 * @brief      单元格纯文本（承载块各片段文本拼接；空槽返回空串）。
 * @return     堆分配 UTF-8 串（调用方 XFree_System 释放）；失败 NULL。
 */
char* XTextDocument_tableCellText(const XTextDocument* self, int tableIndex,
                                  int row, int column);
/** @brief 读取表格级格式（越界返回 false 且不改 *fmt）。 */
bool XTextDocument_tableFormat(const XTextDocument* self, int tableIndex,
                               XTDTableFormat* fmt);
/**
 * @brief      写表格级格式（一步撤销；同值早退不压栈）。
 * @return     成功 true；越界/fmt NULL 返回 false。
 */
bool XTextDocument_setTableFormat(XTextDocument* self, int tableIndex,
                                  const XTDTableFormat* fmt);

/* ---- [B9 2026-11-18] 表头行 / 边框合并 / 单元格字符格式（纯字段级，
 * 对标 Qt 6.8 QTextTableFormat::headerRowCount/borderCollapse 与
 * QTextTableCell::format/setFormat；qtextformat.cpp:3273/3282/3291/3322、
 * qtexttable.cpp:87/106）----
 * 字段往返 + 一步撤销 + 绘制消费。B11 起补齐合并/跨度（见下一节）；
 * QTextLength/columnWidths（缺类型系统）与一格多段（一格一块模型边界，
 * XTextDocument.h:243-245）仍明确不做。 */

/* ---- [B11 2026-11-19] 表格合并/跨度（对标 Qt 6.8 QTextTable::
 * mergeCells/splitCell 与 QTextTableCell::rowSpan/columnSpan；
 * qtexttable.cpp:964/1145/168/178、cellAt 主格语义 :548-563）----
 * 取证：本机 Qt 6.8.0 offscreen 探针（merge 锚点必须主格起点/越界钳位/
 * 小于当前跨度 no-op/边缘切割他格跨度拒绝/内容搬入主格；insertRows 穿过
 * 跨度 ⇒ 主格 span+=num 且不插新块；removeColumns 交叠主格 span-=交叠
 * 列数；removeRows 交叠主格 span-=1——qtexttable.cpp:856-868 无条件去重，
 * 本层满格网格取几何自洽口径 span-=交叠行数，见实现注释；合并格绘制
 * 主格铺跨度几何、内部无格线）。 */

/** @brief 表头行数（对标 QTextTableFormat::headerRowCount；越界返回 0）。
 *         缺省 0；语义见 XTextTableFormat 注释（跨页重复 + 分隔线）。 */
int XTextDocument_tableHeaderRowCount(const XTextDocument* self, int tableIndex);
/**
 * @brief 设表头行数（对标 QTextTableFormat::setHeaderRowCount）；一步撤销。
 * @param count 表头行数，钳到 [0, rows)；负数按 0；≥rows 钳到 rows（Qt
 *              qtextdocumentlayout.cpp:1111 `qMin(headerRowCount, rows-1)`）。
 * @return 成功 true；越界表格 false；同值早退不压栈。
 */
bool XTextDocument_setTableHeaderRowCount(XTextDocument* self, int tableIndex,
                                          int count);
/** @brief 边框合并（对标 QTextTableFormat::borderCollapse；越界返回 false）。
 *         缺省 true（Qt 6.8 同值）。 */
bool XTextDocument_tableBorderCollapse(const XTextDocument* self,
                                       int tableIndex);
/** @brief 设边框合并（对标 QTextTableFormat::setBorderCollapse）；一步撤销，
 *         同值早退不压栈。 */
bool XTextDocument_setTableBorderCollapse(XTextDocument* self, int tableIndex,
                                          bool collapse);
/**
 * @brief 读取单元格字符格式（对标 QTextTableCell::format()）。
 * @details 返回**纯值**格式：fgColor/bgColor/bold/italic/underline/
 *          strikeOut/fontPointSize/superScript/subScript 有效；
 *          fontFamily/anchorHref 恒 NULL（子集边界，见 XTDTableCell.fmt）。
 * @return true=格有效并写出 *fmt；越界/空表/格式 NULL 返回 false 且不改 *fmt。
 */
bool XTextDocument_tableCellFormat(const XTextDocument* self, int tableIndex,
                                   int row, int column, XTDCharFormat* fmt);
/**
 * @brief 设单元格字符格式（对标 QTextTableCell::setFormat）；一步撤销。
 * @details 只吸纳纯值字段，fontFamily/anchorHref 两个 XString* 指针一律
 *          忽略（不入栈、不接管所有权），调用方仍拥有入参里的字符串。
 * @return 成功 true；越界/空表/格式 NULL false；同值早退不压栈。
 */
bool XTextDocument_setTableCellFormat(XTextDocument* self, int tableIndex,
                                      int row, int column,
                                      const XTDCharFormat* fmt);

/* ---- [B11] 合并/跨度 API ---- */

/**
 * @brief      合并单元格（对标 QTextTable::mergeCells(row, column,
 *             numRows, numCols)，qtexttable.cpp:964）。
 * @details    以 (row,column) 为锚点把 numRows×numCols 矩形并成一格：
 *             锚点格记 rowSpan/colSpan，矩形内其余格变 continued（块删除、
 *             内容以空格分隔搬入锚点格——Qt 搬入主格，跨行用段落分隔，
 *             本层一格一块统一空格，登记差异）；被覆盖格的承载块删除。
 *             Qt 口径（探针取证）：
 *             - 锚点必须主格起点（continued 位置 no-op，P9a）；
 *             - numRows/numCols 钳到 [1, rows-row]/[1, cols-col]（P9b
 *               merge(0,0,99,99) 钳全表，qtexttable.cpp:981-982 qMin）；
 *             - 小于当前跨度（numRows<rowSpan 或 numCols<colSpan）no-op
 *               （P9c，qtexttable.cpp:985-986）；
 *             - 矩形边缘切割他格跨度 ⇒ 拒绝（P10，qtexttable.cpp:989-999
 *               四组邻接主格比较）。
 * @return     成功 true；越界表格/锚点非主格/小于当前跨度/边缘切割 false
 *             （后两者对齐 Qt no-op：文档不变）。
 */
bool XTextDocument_mergeTableCells(XTextDocument* self, int tableIndex,
                                   int row, int column, int numRows,
                                   int numCols);
/**
 * @brief      拆分单元格（对标 QTextTable::splitCell(row, column,
 *             numRows, numCols)，qtexttable.cpp:1145）。
 * @details    (row,column) 允许 continued 位置（重定向主格，Qt :1158-1159
 *             `row = cell.row(); column = cell.column();`，探针 P5c）。
 *             主格跨度变为 numRows×numCols，按 Qt 公式补新空格块：
 *             numRows*(colSpan-numCols) + (rowSpan-numRows)*colSpan 个
 *             （新格空内容、继承主格字符格式；Qt :1177-1191 同款公式）。
 * @return     成功 true；越界/numRows>rowSpan 或 numCols>colSpan（Qt
 *             :1166 no-op）false。
 */
bool XTextDocument_splitTableCell(XTextDocument* self, int tableIndex,
                                  int row, int column, int numRows,
                                  int numCols);
/** @brief 在「已建好行优先单元格块」的表位上登记一个表格容器条目
 *         （insertHtml 片段表格合并的落盘入口）。
 * @details 对标 Qt QTextCopyHelper::copy 在目标文档建 QTextTable
 *          （qtextdocumentfragment.cpp:129-186），本层把「建块」交给调用方
 *          （片段合并层按目标位置产块），本入口只落**容器事实**：行列 /
 *          表级格式 / 单元格格式 / 主格跨度 / continued 重建。
 *          契约：targetBlocks[r*cols+c] 给出该格在目标文档里的承载块下标；
 *          continued 格与空槽传 -1。本函数**不建块、不写文本**。
 * @param self 目标文档；NULL 返回 -1。
 * @param src 源表格容器（片段文档的 XTDTable；借用，只读；NULL 返回 -1）。
 * @param targetBlocks 逐格目标块下标（长度 src->rows*src->columns；
 *         -1 = 该格无块（continued/空槽））。
 * @return 新表格下标；失败 -1（调用方按「不登记」降级，文档不变）。
 */
int XTextDocument_insertTableCellGrid(XTextDocument* self,
                                      const XTDTable* src,
                                      const int* targetBlocks);
/** @brief 主格跨行数（对标 QTextTableCell::rowSpan，qtexttable.cpp:168；
 *         (row,column) 为 continued 位置时返回其主格的值（cellAt 同语义）；
 *         缺省/未设 1；越界返回 0）。 */
int XTextDocument_tableCellRowSpan(const XTextDocument* self, int tableIndex,
                                   int row, int column);
/** @brief 主格跨列数（对标 QTextTableCell::columnSpan，qtexttable.cpp:178；
 *         语义同 tableCellRowSpan）。 */
int XTextDocument_tableCellColumnSpan(const XTextDocument* self,
                                      int tableIndex, int row, int column);
/** @brief (row,column) 是否被合并覆盖的 continued 格（绘制判据；越界
 *         false）。主格/普通格/空槽返回 false。 */
bool XTextDocument_tableCellContinued(const XTextDocument* self,
                                      int tableIndex, int row, int column);
/**
 * @brief      插入 num 行（对标 QTextTable::insertRows(pos, num)）。
 * @details    pos 为**插入点行号**（0..rows；>rows 或负数按追加处理——
 *             Qt `if (pos > nRows || pos < 0) pos = nRows;`，
 *             qtexttable.cpp:648-651）；新行为空单元格，落在 pos 行之前——
 *             Qt 探针：2×2 表插 1 行于 pos=1 ⇒ 块序 r0c0,r0c1,«»,«»,r1c0,
 *             r1c1（空行块在旧 1 行前）。
 * @return     成功 true；越界表格/num≤0/块预算不足 false（文档不变）。
 */
bool XTextDocument_insertTableRows(XTextDocument* self, int tableIndex, int pos,
                                   int num);
/** @brief 插入 num 列（对标 QTextTable::insertColumns；每行在 pos 列前插格；
 *         负数 pos 追加到行尾，Qt qtexttable.cpp:714-717）。 */
bool XTextDocument_insertTableColumns(XTextDocument* self, int tableIndex,
                                      int pos, int num);
/**
 * @brief      删除 num 行（对标 QTextTable::removeRows(pos, num)）。
 * @details    删**整张表全部行**时等价 removeTable（Qt qtexttable.cpp:858-864
 *             走整帧删除：前导/尾随块合并——本层同口径，removeTable 注释）。
 *             负数 pos 是 no-op（Qt `if (num <= 0 || pos < 0) return;`）。
 * @return     成功 true；无效入参 false。
 */
bool XTextDocument_removeTableRows(XTextDocument* self, int tableIndex, int pos,
                                   int num);
/** @brief 删除 num 列（删全部列 ⇒ removeTable 语义；负数 pos no-op）。 */
bool XTextDocument_removeTableColumns(XTextDocument* self, int tableIndex,
                                      int pos, int num);
/**
 * @brief      删除整张表（对标 QTextTable::removeRows(0, rows) 的整帧删除）。
 * @details    单元格块全部删除，并把表后块并入表前块（Qt 探针：空文档里
 *             2×2 表删除后 blocks=1、toPlainText=«»；"hello" 中部的表删除后
 *             单块文本 «hello»——前块与尾块合并）。表格数减一，一步撤销。
 * @return     成功 true；越界 false。
 */
bool XTextDocument_removeTable(XTextDocument* self, int tableIndex);
/**
 * @brief      重设表格行列（对标 QTextTable::resize；整体一步撤销）。
 * @details    先列后行（Qt resize 顺序，qtexttable.cpp:617-631）：多列
 *             ⇒insertColumns、少列⇒removeColumns，再按行同理。
 */
bool XTextDocument_resizeTable(XTextDocument* self, int tableIndex, int rows,
                               int columns);

void XTextDocument_setFragmentBold(XTextDocument* self, int bi, int fi, bool bold);
void XTextDocument_setFragmentItalic(XTextDocument* self, int bi, int fi, bool italic);
void XTextDocument_setFragmentUnderline(XTextDocument* self, int bi, int fi, bool underline);
void XTextDocument_setFragmentStrikeOut(XTextDocument* self, int bi, int fi, bool strikeOut);
void XTextDocument_setFragmentFgColor(XTextDocument* self, int bi, int fi, uint32_t color);
void XTextDocument_setFragmentBgColor(XTextDocument* self, int bi, int fi, uint32_t color);
void XTextDocument_setFragmentFontFamily(XTextDocument* self, int bi, int fi, const char* family);
void XTextDocument_setFragmentFontSize(XTextDocument* self, int bi, int fi, int size);
/** @brief 设置光标位置（QTextCursor 语义简化）。
 * @param self 目标文档。
 * @param position 字符索引（>=0；越界钳位）。
 * @return 无返回值（变化时发射 cursorPositionChanged）。
 */
void XTextDocument_setCursorPosition(XTextDocument* self, int position);
/** @brief 查询光标位置。 @param self 目标文档。 @return 字符索引。 */
int XTextDocument_cursorPosition(const XTextDocument* self);
/** @brief 查找结果（QTextCursor 的 C 承载子集：匹配区间 + 命中标志）。
 * @details 对标 QTextDocument::find 返回的 QTextCursor（本机 Qt 6.8 探针：
 *          find("hello") 命中 "Hello World hello" 的首个匹配 ⇒
 *          position=5（匹配末尾，不含）、anchor=0（匹配起点）、
 *          selectedText="Hello"；反向查找同样 position=末尾、anchor=起点）。
 *          Qt 用 QTextCursor 承载选区与字符格式，本库无光标子系统，故只
 *          复制 find 消费得到的区间信息。
 */
typedef struct XTDTextCursor
{
    int position;      /**< 光标位置 = 匹配末尾（字符索引，不含）；未命中 -1。 */
    int anchor;        /**< 锚点 = 匹配起点（字符索引）；未命中 -1。 */
    bool hasSelection; /**< 命中（等价 Qt cursor.hasSelection()）；未命中 false。 */
} XTDTextCursor;

/** @brief 定位查找文本（对标 QTextDocument::find(subString, 0)）。
 * @details 对齐 Qt 语义：默认大小写不敏感（与旧实现的 XStrstr 直配不同，
 *          见 find_ex）。等价于 find_ex(text, 0, 0)。
 * @note  返回值是本库的「匹配起点」便利口径（不是 Qt 的 cursor.position()）；
 *        需要 Qt 的 QTextCursor 语义（末尾位置 + 选区）请用
 *        XTextDocument_findCursor。
 * @param self 目标文档。
 * @param text UTF-8 查找串；NULL/空串返回 -1。
 * @return 首个匹配的起始字符位置；未命中 -1。
 */
int XTextDocument_find(const XTextDocument* self, const char* text);
/** @brief 带选项查找（对标 QTextDocument::find(subString, from, options)）。
 * @details Qt 返回 QTextCursor；本库 find/find_ex 返回匹配**起始**字符位置
 *          （-1=未命中）的便利口径，QTextCursor 语义见 findCursor。
 *          CaseSensitively 未置时按 ASCII 大小写折叠比较（非 ASCII 字节按
 *          原样比较）；WholeWords 的词边界判定为 ASCII 字母数字（UTF-8
 *          多字节序列视为词内字符）。
 *          反向查找按 Qt 口径取「起点严格小于 from 的最后一个匹配」
 *          （本机 Qt 6.8 探针：aXbXc 反向 from=3 命中 1..2、from=4 命中
 *          3..4；Hello World hello 反向 from=12 命中 0..5、from=13 命中
 *          12..17）。
 * @param self 目标文档。
 * @param text UTF-8 查找串；NULL/空串返回 -1。
 * @param from 起始字符位置；负值按 0，越界按文档尾。
 * @param flags XTDFindFlag 位组合（Backward 时自 from 向前搜索）。
 * @return 匹配起始位置；未命中 -1。
 */
int XTextDocument_find_ex(const XTextDocument* self, const char* text,
                          int from, int flags);
/** @brief 查找并返回 QTextCursor 语义的匹配区间（对标 QTextDocument::find 的
 *         QTextCursor 返回）。
 * @details 正向：自 from 起首个命中；反向：起点严格小于 from 的最后一个
 *          命中（Qt 口径，见 find_ex）。命中时 position=匹配末尾、
 *          anchor=匹配起点、hasSelection=true；未命中三者分别为 -1/-1/false
 *          （等价 Qt 返回 null QTextCursor）。Qt 在跨块（含 '\n'）文本上的
 *          find 不命中（块内查找）；本库按整篇纯文本查找，属既有平铺模型
 *          简化，见 gaps。
 * @param self 目标文档；NULL 视为未命中。
 * @param text UTF-8 查找串；NULL/空串视为未命中。
 * @param from 起始字符位置（负值按 0，越界按文档尾）。
 * @param flags XTDFindFlag 位组合。
 * @return 匹配区间结构（按值返回）。
 */
XTDTextCursor XTextDocument_findCursor(const XTextDocument* self,
                                       const char* text, int from, int flags);
/** @brief 正则查找并返回匹配区间（对标 QTextDocument::find(
 *         const QRegularExpression&, int, FindFlags)，qtextdocument.cpp:
 *         1522-1565）。
 * @details **逐块查找**（Qt `findInBlock`，qtextdocument.cpp:1468-1500）：
 *          正则**不跨块/段落**匹配（块分隔符不属于块文本 ⇒ 跨块恒不命中，
 *          本版与 Qt 同口径；与上面字符串 findCursor 的整篇简化不同）。
 *          正向：自 from 起首个命中；反向：起点严格小于 from 的最后一个
 *          命中（Qt 反向入口先 `--pos` 再 `lastIndexOf`，等价口径；Qt
 *          `--pos` 后为负 ⇒ 返回 null 游标，:1532-1536）。
 *          大小写口径逐字对齐 Qt 6.8.3（qtextdocument.cpp:1542-1546
 *          的 setPatternOptions 两分支；文档警示见 :1518-1520）：
 *          **flags 覆盖 pattern 自带选项**——未置 FindCaseSensitively 时
 *          并上 CaseInsensitiveOption，置位时剥掉该选项（Qt 文档明确
 *          「historically, the case sensitivity option set on expr is
 *          ignored」）。WholeWords 按命中两侧字符判词边界。非法 pattern
 *          恒不命中（Qt `if (!expr.isValid()) return QTextCursor();`，
 *          :1526-1527）。
 *          位置空间仍是本库 UTF-8 字节（正则引擎的 UTF-16 偏移在块内
 *          换算；块前缀 = xtd_blockTextStart），命中时 position=匹配末尾、
 *          anchor=匹配起点、hasSelection=true。
 * @param self 目标文档；NULL 视为未命中。
 * @param pattern UTF-8 正则；NULL/空串/非法 pattern 视为未命中。
 * @param from 起始字符位置（负值按 0，越界按文档尾）。
 * @param flags XTDFindFlag 位组合。
 * @return 匹配区间结构（按值返回；未命中 -1/-1/false）。
 */
XTDTextCursor XTextDocument_findCursorRegex(const XTextDocument* self,
                                            const char* pattern, int from,
                                            int flags);
/** @brief 正则查找的起始位置便利口径（= findCursorRegex(...).anchor）。
 * @param self 目标文档。
 * @param pattern UTF-8 正则；NULL/空串返回 -1。
 * @param from 起始字符位置（负值按 0，越界按文档尾）。
 * @param flags XTDFindFlag 位组合。
 * @return 匹配起始位置；未命中 -1。
 */
int XTextDocument_findRegex(const XTextDocument* self, const char* pattern,
                            int from, int flags);
/** @brief 以光标区间为起点查找（对标 QTextDocument::find(subString,
 *         const QTextCursor&, FindFlags)，qtextdocument.cpp:1454-1465）。
 * @details `from = FindBackward ? cursor.selectionStart() :
 *          cursor.selectionEnd()`——即 position/anchor 的较小/较大者
 *          （无选区时两者同值，无「仅有选区才生效」的附加条件）；cursor
 *          为 NULL 时按 from=0（Qt 的 null QTextCursor 分支）。查找本体
 *          委托 XTextDocument_findCursor（字符串版同一有界模型）。
 * @param self 目标文档；NULL 视为未命中。
 * @param text UTF-8 查找串；NULL/空串视为未命中。
 * @param cursor 起点游标（借用；可为 NULL）。
 * @param flags XTDFindFlag 位组合。
 * @return 匹配区间结构（按值返回）。
 */
XTDTextCursor XTextDocument_findFromCursor(const XTextDocument* self,
                                           const char* text,
                                           const XTDTextCursor* cursor,
                                           int flags);
/** @brief 以光标区间为起点做**正则**查找（对标 QTextDocument::find(
 *         const QRegularExpression&, const QTextCursor&, FindFlags)，
 *         qtextdocument.cpp:1586-1596）。
 * @details Qt 的第四入口与字符串版同形：先由游标求起点
 *          `pos = cursor.isNull() ? 0 : (FindBackward ?
 *          cursor.selectionStart() : cursor.selectionEnd())`（:1588-1594），
 *          再**原样委托** `find(expr, pos, options)`（:1595）——不额外
 *          跳过块、不改 flags、不因「有选区」而在结果上做别的裁切。定位/
 *          大小写/整词语义全部与 XTextDocument_findCursorRegex 同一实现
 *          （flags 覆盖 pattern 自带大小写选项，qtextdocument.cpp:
 *          1542-1546）。
 *          「逐处迭代」的用法与 Qt 相同：把上一次返回的游标原样传回
 *          （其 position=命中末尾 ⇒ 下一次从命中之后起找）。
 * @param self 目标文档；NULL 视为未命中。
 * @param pattern UTF-8 正则；NULL/空串/非法 pattern 视为未命中。
 * @param cursor 起点游标（借用；可为 NULL ⇒ 按 from=0，Qt null 游标分支）。
 * @param flags XTDFindFlag 位组合。
 * @return 匹配区间结构（按值返回；未命中 -1/-1/false）。
 */
XTDTextCursor XTextDocument_findRegexFromCursor(const XTextDocument* self,
                                                const char* pattern,
                                                const XTDTextCursor* cursor,
                                                int flags);
/** @brief 读取指定位置的 UTF-16 码元（对标 QTextDocument::characterAt）。
 * @details 返回类型对齐 Qt 的 `QChar`（16 位 UTF-16 码元）：本库用
 *          `XChar`（uint16_t，与 XString 内码同型）。**位置空间与
 *          XTextDocument_characterCount 完全同一**（Qt：`pos < d->length()`
 *          的同一 length 空间，qtextdocument.cpp:939-947）：
 *          - 文本按 **UTF-16 码元**计（BMP 1、代理对 2；"中文" 的 0/1 位
 *            分别是 U+4E2D/U+6587，😀 的 0/1 位是 0xD83D/0xDE00）；
 *          - 每块末尾 1 个**块分隔符 U+2029**（含末块；Qt
 *            QChar::ParagraphSeparator，d->length() 的 +1）；
 *          - 图片片段 1 位 **U+FFFC**（Qt insertImage 写
 *            QChar::ObjectReplacementCharacter ⇒ 探针 insertText("a")+
 *            insertImage+insertText("b") 的 characterAt(1)=U+FFFC）。
 *          改前按**字节**位置返回 UTF-8 首字节（多字节只给首字节），与
 *          characterCount 的空间不同族；2026-11-26 起按 Qt 统一。
 * @param self 目标文档；NULL 返回 0。
 * @param position 字符（UTF-16 码元）索引，从 0 起。
 * @return 该位置的 UTF-16 码元；越界（负值或 ≥ characterCount）返回 0
 *         （Qt 的 `QChar()`）。
 */
XChar XTextDocument_characterAt(const XTextDocument* self, int position);
void XTextDocument_undo(XTextDocument* self);
void XTextDocument_redo(XTextDocument* self);
/** @brief 富文本可能性判定（对标 Qt::mightBeRichText 启发式子集）。
 * @details 跳过行首空白与 &lt;?xml ...?&gt; 前缀；"&lt;!doc" 直接判定；
 *          首个换行前查找 '&lt<'，'<' 到 '>' 之间为纯字母数字且命中已知
 *          HTML 元素名表（本库解析子集 + 常用块/表格元素）则判定富文本；
 *          "&lt;" 实体亦判定。
 * @param text UTF-8 文本；NULL/空串返回 false。
 * @return 可能为富文本返回 true。
 */
bool XTextDocument_mightBeRichText(const char* text);
/** @brief 纯文本转 HTML 段落（对标 Qt::convertFromPlainText 子集）。
 * @details 逐字符移植 Qt 实现：'&lt;' '&gt;' '&' 转义；单个 '\n' 转
 *          "&lt;br&gt;\n"、连续 '\n' 折叠为段落分隔（"&lt;/p&gt;"+br*+
 *          "&lt;p&gt;"）；Pre 模式空白以 &amp;nbsp; 承载、制表符展开到
 *          8 列（与 Qt 同口径的列计数）；非 ASCII UTF-8 序列原样透传。
 * @param plain UTF-8 纯文本；NULL 返回 NULL。
 * @param mode XTDWhiteSpaceMode（Pre 为 Qt 默认参数值）。
 * @return 堆分配 HTML（调用方 XFree_System 释放）；失败 NULL。
 */
char* XTextDocument_convertFromPlainText(const char* plain, int mode);
/** @brief baseUrlChanged() 信号（文档源 URL 变化时发射）。 */
void* XTextDocument_baseUrlChanged_signal(XTextDocument* self);
/** @brief cursorPositionChanged() 信号（光标移动时发射）。 */
void* XTextDocument_cursorPositionChanged_signal(XTextDocument* self);
/** @brief documentLayoutChanged() 信号（文档结构变化时发射）。 */
void* XTextDocument_documentLayoutChanged_signal(XTextDocument* self);
/** @brief redoAvailable(bool) 信号（重做可用性变化时发射）。 */
void* XTextDocument_redoAvailable_signal(XTextDocument* self, bool available);
/** @brief undoAvailable(bool) 信号（撤销可用性变化时发射）。 */
void* XTextDocument_undoAvailable_signal(XTextDocument* self, bool available);
/** @brief undoCommandAdded() 信号（新增撤销命令时发射）。 */
void* XTextDocument_undoCommandAdded_signal(XTextDocument* self);

/* ========================================================================== */
/*        [B4 2026-11-18] 文档级入口补齐（布局器/分页/打印/几何/Markdown/      */
/*                          帧与对象）——对标 Qt 6.8 QTextDocument              */
/* ========================================================================== */

/**
 * @brief      设置文档布局器（**接管**语义；对标 QTextDocument::
 *             setDocumentLayout，qtextdocument.cpp:1129-1136）。
 * @details    Qt：文档取得新布局器的所有权、**旧布局器被删除**、随后发
 *             射 documentLayoutChanged。本函数同款：
 *             - 旧布局器若为文档所有（m_layoutOwned=1）⇒ 立即释放；
 *               若是**借用档**⇒ **解绑**（文档指针清空）后不释放，
 *               以免旧布局器继续持有本文档（文档换布局器后它已不该
 *               再绑定本文档）；
 *             - 新布局器**绑定本文档**（XTextDocumentLayout_setDocument）
 *               并立即生效（页面尺寸沿用文档当前 pageSize）；
 *             - 发射 documentLayoutChanged 信号；随后按 Qt setLayout 的
 *               收尾两步（qtextdocument_p.cpp:280-286）补发
 *               **contentsChange(0, 0, characterCount)** 并对新布局器调
 *               **documentChanged(0, 0, characterCount)**（订阅
 *               contentsChange 的调用方按「整篇换血」收到通知；新布局器
 *               为 NULL 时无 documentChanged 可调）；
 *             - NULL 入参**不接管**任何对象：仅清空当前布局器（释放自建
 *               布局器）并置 m_layout = NULL（此后文档级几何/分页入口
 *               返回缺省值）。
 * @warning    接管语义 ⇒ 调用后**不得**再自行释放 layout（会二次释放）。
 *             另有借用版 `XTextDocument_setDocumentLayout_borrow`（不接管、
 *             文档不释放外部布局器）。
 * @param      self 目标文档；NULL 无操作。
 * @param      layout 新布局器（接管）；NULL 清空。
 */
void XTextDocument_setDocumentLayout_ref(XTextDocument* self,
                                         XTextDocumentLayout* layout);

/**
 * @brief      设置文档布局器（**借用**语义；文档**不**取得所有权）。
 * @details    与 `_ref` 版同款接线（绑定文档/继承页面尺寸/发
 *             documentLayoutChanged + contentsChange(0,0,characterCount) +
 *             新布局器 documentChanged，见 `_ref` 的 @details），但**不
 *             接管**所有权：文档析构时
 *             不释放该布局器 ⇒ 调用方必须保证其存活期覆盖文档，且
 *             **不得**在文档存活期内自行释放（会留下悬垂指针）。
 *             适用场景：多个文档共享同一布局器，或布局器由外部容器
 *             统一管理（对标 Qt 的 `setDocumentLayout` 不适用——Qt 恒
 *             接管，故本入口是 X 侧的**扩展**）。
 * @warning    借用 ⇒ **文档不接管、不释放**该布局器；文档**释放该布局器
 *             或换用其它布局器**时会把布局器的文档指针**解绑**（置
 *             NULL）——之后该布局器仍可安全使用（无文档 ⇒ 行表为空、
 *             页数 1），但**不再含本文档的内容**。布局器本体须由调用方
 *             自行释放，且其存活期须覆盖文档存活期（文档持有其指针）。
 * @param      self 目标文档；NULL 无操作。
 * @param      layout 新布局器（借用）；NULL 清空当前布局器。
 */
void XTextDocument_setDocumentLayout_borrow(XTextDocument* self,
                                            XTextDocumentLayout* layout);

/**
 * @brief      读取文档布局器（对标 QTextDocument::documentLayout，
 *             qtextdocument.cpp:1138-1145）。
 * @details    **借用**指针（调用方**禁止释放**——文档可能随时替换/
 *             释放它：拥有档由文档释放，借用档由调用方释放但调用方也
 *             不得经本指针释放）。文档在构造时即自建布局器（init 内
 *             创建并绑定），故正常路径恒非 NULL；仅当调用方显式清空
 *             （setDocumentLayout*_ref(NULL)）时为 NULL。
 * @param      self 目标文档；NULL 返回 NULL。
 * @return     布局器借用指针；NULL 表示当前无布局器。
 */
XTextDocumentLayout* XTextDocument_documentLayout(const XTextDocument* self);

/**
 * @brief      文档页数（对标 QTextDocument::pageCount，
 *             qtextdocument.cpp:1773-1776）。
 * @details    = 布局器页数（XTextDocumentLayout_pageCount：ceil(文档高/
 *             页高)，页高 <=0 恒 1）。随**内容与页尺寸**变化：文档块
 *             变更或 setPageSize 后立即反映（布局器惰性重建）。
 * @param      self 目标文档；NULL 返回 0。
 * @return     页数（≥1）。
 */
int XTextDocument_pageCount(const XTextDocument* self);

/**
 * @brief      文档实际尺寸（对标 QTextDocument::size，
 *             qtextdocument.cpp:878-882：= documentLayout()->documentSize()）。
 * @param      self 目标文档；NULL 返回 (0,0)。
 * @return     文档尺寸（宽/高 px）。
 */
XSizeF XTextDocument_size(const XTextDocument* self);

/**
 * @brief      理想宽（对标 QTextDocument::idealWidth，
 *             qtextdocument.cpp:757-762 → QTextDocumentLayout::idealWidth）。
 * @details    恒 <= size().width（Qt qtextdocument.h:230 同款契约）。
 * @param      self 目标文档；NULL 返回 0。
 * @return     理想宽 px。
 */
double XTextDocument_idealWidth(const XTextDocument* self);

/**
 * @brief      把文档调整到合理尺寸（对标 QTextDocument::adjustSize，
 *             qtextdocument.cpp:839-861）。
 * @details    Qt 算法逐条移植：先用「x 字符宽 × 80」作初始文本宽，
 *             再按文档高宽比例收敛（sqrt(5*h*w/3)，必要时
 *             sqrt(2*h*w)），最后 setTextWidth(idealWidth()) 收口。
 *             **副作用**：会改写文档的 textWidth（并把页高置 -1，
 *             Qt 同款——setTextWidth 内 setPageSize(sz.setHeight(-1))）。
 * @param      self 目标文档；NULL 无操作。
 */
void XTextDocument_adjustSize(XTextDocument* self);

/**
 * @brief      绘制文档内容（对标 QTextDocument::drawContents，
 *             qtextdocument.cpp:699-711）。
 * @details    Qt：save() → 可选 setClipRect(rect) → documentLayout()->draw
 *             → restore()。本函数同款：裁剪矩形在**文档坐标系**
 *             （与布局器行表同源），绘制经布局器逐行逐片段完成
 *             （**不复制第二套排版**）。
 * @param      self 目标文档；NULL 或 painter 为 NULL 无操作。
 * @param      painter 画笔（须已绑定设备）。
 * @param      rect 裁剪矩形（文档坐标）；NULL = 不裁剪（画全篇）。
 */
void XTextDocument_drawContents(XTextDocument* self, XPainter* painter,
                                const XRect* rect);

/**
 * @brief      打印文档（对标 QTextDocument::print，
 *             qtextdocument.cpp:1973-2070）。
 * @details    **与 Qt QPagedPaintDevice 的差异（框架无分页打印设备
 *             抽象——已 grep 全树：只有 XPaintDevice 通用绘制设备）**：
 *             - 设备参数取 `XPaintDevice*`（通用绘制设备），页尺寸由
 *               「文档 pageSize 有效（高 > 0）⇒ 用文档页尺寸；否则 ⇒ 用
 *               设备像素尺寸（PdmWidth/PdmHeight）」决定（Qt 同款：
 *               已分页文档按 pageSize 原样打印，未分页文档按设备纸张
 *               分页——Qt 用纸张 rect + 2cm 边距，本子集用设备像素
 *               尺寸 + 2cm@96dpi 边距）；
 *             - 无 DPI 缩放（Qt 按 logicalDpi 比例缩放）、无页范围
 *               选择（QPagedPaintDevice::pageRanges）、无物理单位换算；
 *             - 页码：由**打印侧直接画**在纸内右下角（纯数字，1 起；
 *               Qt 恒在 print 里画页码，位置在纸张的下边距区内——
 *               qtextdocument.cpp:1935-1944 + :2055-2059；本框架的
 *               布局器页脚通道画在「正文底边之下」（下边距区），下边距
 *               为 0 时会溢出纸张，故页码不借用页脚通道，恒画在纸内）。
 *             打印内容：逐页 drawPage（页内坐标），页 k 平移到设备
 *             y = k*页高（连续页面流，Qt printPage 的 translate+clip
 *             等价形）。
 * @warning    设备参数是 `void*`，实为 `XPaintDevice*`——**调用方必须
 *             传入真实设备**（如 `XImage_paintDevice(img)`）。本层有
 *             一道**尽力而为**的设备守卫（读设备字段逐项校验）：不放行
 *             ⇒ 跳过打印、**不调用设备的绘制入口**；但守卫**不是类型
 *             安全的**（非设备指针可能被误放行），故不可依赖它来挡
 *             野指针（详见实现处 xtd_printDeviceUsable 的局限登记）。
 * @param      self 目标文档；NULL 无操作。
 * @param      pagedDevice 打印设备指针（XPaintDevice*，借用）；NULL 无操作。
 */
void XTextDocument_print(XTextDocument* self, void* pagedDevice);

/**
 * @brief      设置 Markdown 内容（对标 QTextDocument::setMarkdown，
 *             qtextdocument.cpp:3725-3729 → QTextMarkdownImporter::import）。
 * @details    走框架既有解析器 `XMarkdownParser_parse_utf8`（真解析落
 *             文档：先清空文档、再单编辑块内逐块写入 ⇒ 整次导入恰好
 *             一步撤销，Qt 同口径）。**features 位透传**（[NoHTML 位消费
 *             2026-11-30]）：Qt 的 features 原样传给导入器
 *             （qtextdocument.cpp:3725-3727，位组合不折叠）——GitHub/CommonMark
 *             两档位照旧择档，档外位（NoHTML、NoIndentedCodeBlocks、
 *             PermissiveATXHeaders 等导入器位）直达解析器消费。
 * @param      self 目标文档；NULL 无操作。
 * @param      markdown UTF-8 Markdown 源文；NULL 按空串。
 * @param      features XTextDocumentMarkdownFeature 位组合（Qt 同名
 *             features 参数）。**缺省用 GitHub 档**（Qt 同款）。
 * @note       [textdoc 2026-11-26] 模型侧承载补齐（导入端）：
 *             - **水平线**：主题分隔行（`- - -` / `***` / `___` / `----`
 *               等，可带引用前缀）⇒ 落 `XTDBlock::isHorizontalRule`（对标
 *               Qt qtextmarkdownimporter.cpp:300 设
 *               BlockTrailingHorizontalRulerWidth）。判据与 Qt 6.8.0 探针
 *               同形：空白行/文首/另一条分隔行之后均成立；`***`/`___`
 *               紧贴段落也成立（Setext 只用 `=`/`-`）；紧贴段落的 `---`
 *               按 Setext h2（探针 "para\n---\nafter" ⇒ "## para"）；
 *               围栏代码内/前置元材料内的分隔行不判。**子集边界**：
 *               文首水平线少一个 Qt 的前导空块（输出字节相同）；列表项内
 *               缩进代码里的分隔行按保守判据跳过（不误判）。
 *             - **图片 alt/title**：`![alt](url "title")` 的 alt/title 在
 *               解析后按 URL 回填片段的 `imageAltText`/`imageTitle`
 *               （对标 qtextmarkdownimporter.cpp:413 title / :539-543 alt；Qt 用
 *               QTextImageFormat 属性承载同一对值）。
 */
void XTextDocument_setMarkdown(XTextDocument* self, const char* markdown,
                                int features);

/**
 * @brief      导出 Markdown 文本（对标 QTextDocument::toMarkdown，
 *             qtextdocument.cpp:3683-3692 → QTextMarkdownWriter::writeAll）。
 * @details    **真序列化**（不是回读原文）：逐块把文档内容序列化成
 *             Markdown 标记——标题（#×级）、列表（无序减号/星号/加号、有序
 *             N. / N) 按块级列表属性）、引用（> ）、行内格式
 *             （粗双星、斜单星、下划线、删除线双波浪）、链接 [text](href)、
 *             行内代码 `code`（等宽字族片段）、图片 ![alt](name "title")、
 *             GFM 管道表格（|a|b| / |-| / |1|2|）。
 *             序列化口径与本机 Qt 6.8.0 offscreen 探针逐字节对拍
 *             （探针源码与输出见 Test/QtAlign/XTextDocumentApiAlignTest.c
 *             头注）。
 *             **80 列折行**（Qt QTextMarkdownWriter 的 ColumnLimit=80，
 *             qtextmarkdownwriter.cpp:412/525-700 逐行移植）：行内标记 + 文本
 *             超过 80 列时按**最近空白**折行、续行写 `wrapIndent` 前缀
 *             （引用块续行带 "> "，列表续行带对齐缩进）；折行处的那一个
 *             空格被丢弃（Qt 原文 `i = j + 1`）；整段无空白可折时先换行
 *             再整段输出（Qt 的 wi<0 分支，§探针 91 列无空格文本）；
 *             图片/链接按其整串长度参与同一判定。列宽单位 = **UTF-8
 *             码点**（Qt 按 UTF-16 码元计数；BMP 内一致，增补平面字符
 *             Qt 计 2 本层计 1——登记差异）。
 *             **水平线**：块带 `isHorizontalRule`（Qt 的
 *             BlockTrailingHorizontalRulerWidth）⇒ 写 `- - -\n` 并跳过该块
 *             的文本（qtextmarkdownwriter.cpp:491-493）；引用前缀照写
 *             （" > - - -" 形态；Qt 同）。**末块水平线不输出**（Qt 的
 *             ignoreEmpty 分支把末尾空块整块跳过；探针 hr-only ⇒ ""）。
 *             **图片 alt/title**：alt 取片段 `imageAltText`（空 ⇒ "image"，
 *             qtextmarkdownwriter.cpp:566-568），title 取 `imageTitle`，
 *             非空时写 ` "title"`（:570-572；不转义，Qt 同）。
 *             **登记的子集边界**（模型无对应槽位，非遗漏）：
 *             ④ **围栏代码块靠「整块等宽字族」判定**（Qt 用显式的
 *                BlockCodeFence 属性；本框架无该槽位 ⇒ 以片段字族判定，
 *                整块皆等宽才成围栏）；
 *             ⑤ **引用深度取块缩进**（Qt 用 BlockQuoteLevel 属性；
 *                本框架以块 indentLevel 承载，列表项的缩进含引用深度
 *                ⇒ 引用内的列表项嵌套级数偏大）；
 *             ⑥ **features 消费 FrontMatter 位**〔L4310 2026-12-01 翻正，
 *                旧「features 参数不改变输出形态」过时〕：GitHub 位
 *                （含 FrontMatter 0x100000）且 metaInformation(FrontMatter)
 *                非空 ⇒ 正文前输出 `---\n` + fm（缺尾换行补）+ `---\n`
 *                （形态照 qtextmarkdownwriter.cpp:82-92 writeFrontMatter；
 *                writeAll :37-44 先 FrontMatter 后正文）；CommonMark（0）
 *                不输出。features 对 writer 仅此一位有输出效应（Qt
 *                m_features 全文件仅 ctor 存储 + 该 testFlag :84-85；
 *                NoHTML 0x20|0x40 是读取端位，writer 不消费——Qt 同）。
 * @param      self 目标文档；NULL 返回 NULL。
 * @param      features XTextDocumentMarkdownFeature 位组合（Qt 同名
 *             features 参数）。
 * @return     堆分配 UTF-8 Markdown（调用方 XFree_System 释放）；失败 NULL。
 */
char* XTextDocument_toMarkdown(const XTextDocument* self, int features);

/**
 * @brief      根帧（对标 QTextDocument::rootFrame，
 *             qtextdocument.cpp:1635-1639）。
 * @details    本框架无帧树 ⇒ 根帧是**文档级单帧**：覆盖全文
 *             （position=0、length=全文字符数）。
 * @param      self 目标文档；NULL 返回 false。
 * @param      out 输出（值拷贝）；可为 NULL（只做存在性判定）。
 * @return     命中返回 true 并写 out（非 NULL）。
 */
bool XTextDocument_rootFrame(const XTextDocument* self, XTextFrame* out);

/**
 * @brief      取位置所属帧（对标 QTextDocument::frameAt，
 *             qtextdocument.cpp:1626-1631）。
 * @details    按块位映射：**表格单元格块 ⇒ 该表格的表格帧**；其余块
 *             ⇒ 根帧。
 * @param      self 目标文档；NULL 返回 false。
 * @param      pos 字符位置（越界钳位到文档范围）。
 * @param      out 输出（值拷贝）；可为 NULL。
 * @return     命中返回 true 并写 out（非 NULL）。
 */
bool XTextDocument_frameAt(const XTextDocument* self, int pos,
                           XTextFrame* out);

/**
 * @brief      取对象（对标 QTextDocument::object，
 *             qtextdocument.cpp:1644-1649）。
 * @details    对象索引 = 文档内「对象化内容」的自 0 起连续编号：
 *            **图片片段**（XTDFragment.image 非空）与**表格单元格块**
 *            （XTDBlock.isTable）按文档顺序编号。
 * @param      self 目标文档；NULL 返回 false。
 * @param      objectIndex 对象索引（0 起）。
 * @param      out 输出（值拷贝）；可为 NULL。
 * @return     命中返回 true 并写 out（非 NULL）。
 */
bool XTextDocument_object(const XTextDocument* self, int objectIndex,
                          XTextObject* out);

/**
 * @brief      按格式取对象（对标 QTextDocument::objectForFormat，
 *             qtextdocument.cpp:1653-1658）。
 * @details    **唯一判据 = ObjectIndex**（Qt 6.8 严格语义）：
 *             objectForFormat(f) ≡ objectForIndex(f.objectIndex())
 *             （qtextdocument_p.cpp:1600-1603）。格式含
 *             `XTextFormatProperty_ObjectIndex` 且索引 >= 0 ⇒ 按该索引取
 *             对象（索引越界/无对象 ⇒ 未命中）；无该属性或索引为负 ⇒
 *             未命中（Qt 的 objectIndex() 缺属性返回 -1，
 *             qtextformat.cpp:1277-1285；objectForIndex(-1) 返回 nullptr，
 *             qtextdocument_p.cpp:1580-1583）。
 *             **[Q68 对齐 2026-12-11]** 删除旧实现的 ObjectType→首个图片/
 *             单元格、ImageName→同名/首个图片两条回落——Qt 不按这两类
 *             属性定位对象，回落会让同一入参得到与 Qt 不同的对象。
 * @param      self 目标文档；NULL 返回 false。
 * @param      fmt 判定格式（XTextFormat 值）；NULL 返回 false。
 * @param      out 输出（值拷贝）；可为 NULL。
 * @return     命中返回 true 并写 out（非 NULL）。
 */
bool XTextDocument_objectForFormat(const XTextDocument* self,
                                   const XTextFormat* fmt, XTextObject* out);

/**
 * @brief      [T1 2026-12-03] 对象索引缓存诊断口（回归锁专用，X 独有）。
 * @details    对齐 Qt6.8 的「对象注册表 + 变更即失效」真实机制：本库把
 *             `object()`/`objectForFormat()` 的 O(n) 枚举结果缓存至文档级，
 *             所有文本/格式变更路径经 `xtd_invalidateObjectCache` 统一失效。
 *             本入口供回归锁断言「缓存命中（代数不变）」与
 *             「失效重建（代数递增、条目数随内容变化）」，产品代码零消费。
 * @param      self 目标文档；NULL 返回 -1。
 * @return     当前缓存代数（每次有效⇒失效 +1，初值 0）。
 */
int XTextDocument_objectCacheGeneration(const XTextDocument* self);
/**
 * @brief      [T1 2026-12-03] 对象索引缓存条目数诊断口（X 独有）。
 * @details    返回当前缓存中的对象条目数（未建缓存时**不惰性重建**，
 *             返回 0；先调用 `object()`/`objectForFormat()` 命中后再读）。
 * @param      self 目标文档；NULL 返回 0。
 * @return     缓存条目数。
 */
int XTextDocument_objectCacheCount(const XTextDocument* self);

#endif /* XTEXTDOCUMENT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XTEXTDOCUMENT_H */
