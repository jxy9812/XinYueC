/**
 * @file       XTextControl.h
 * @brief      XTextControl 私有文本控制器（对标 Qt 6.8 QWidgetTextControl
 *             的 API/功能/行为三层）。
 * @details    QWidgetTextControl 是 Qt 内部承载 QTextEdit/QTextBrowser/
 *             QLabel(富文本) 编辑行为的 QObject 私有控制器：文本/段落模型
 *             与编辑、光标与多选区、撤销/重做、拖选与双击/三击选段、
 *             IME（preedit 生命周期）、命中测试与链接（anchorAt/hitTest/
 *             linkActivated/linkHovered）、drawContents（选区高亮/光标/
 *             IME 下划线）、processEvent 键盘鼠标路由、滚动联动与完整
 *             信号族。本类以 XObject 为基类（对标 QObject 继承），完整
 *             映射其公共 API/槽/信号/保护虚函数面。
 *             内部承载采用平铺行模型：行数组（每行 char* 定容缓冲 +
 *             行长），对标 QTextDocument 的可见行为；位置一律使用文档
 *             绝对 UTF-8 字节偏移（行内容 + 行间 '\n' 各占 1 字节），
 *             对标 QTextCursor 的绝对位置。
 *             与 Qt 的已知差异（平铺行 vs 文档模型的边界）：
 *             - 无**逐字符**格式存储：QTextCharFormat 只在「当前插入格式」
 *               上以值对象承载（setCurrentCharFormatEx /
 *               mergeCurrentCharFormatEx，2026-11-27，逐属性 hasProperty
 *               合并）；旧 int 位集口保留为 Bold/Italic/Underline 便捷
 *               映射。HTML 走"剥标签 + 提取 <a href> 锚点"的子集；
 *             - Markdown（setMarkdown）经 XMarkdownParser 真解析落内部文档
 *               镜像、行模型取解析后的纯文本（= Qt 的 toPlainText 口径）；
 *               toMarkdown 无写出器，承载 setMarkdown 原文（内容变更后回退
 *               纯文本导出，与 XTextEdit 同口径）；
 *             - 软换行（2026-09-20 批次补齐，对标 QTextLayout 行内 wrap）：
 *               WidgetWidth 模式下逻辑行按 m_wordWrapMode（对标
 *               QTextOption::WrapMode）折为可视行，布局缓存数组
 *               {逻辑行, 起始字节, 字节长, 像素宽} 承载，字节位置与
 *               (可视行, 列) 双向映射覆盖光标/命中/选区/绘制；NoWrap
 *               保持整行不拆但绘制逐行裁剪到文本矩形；
 *             - 无表格/图片/对象（QTextTable/QTextFrame 路径整族裁剪）；
 *             - 撤销为命令差量栈 + 撤销组（beginEditBlock/endEditBlock
 *               + 连续键入合并），对标 QTextDocument 的 edit block 语义；
 *             - preedit 不入文档（与 Qt 一致），以 m_preedit 旁路承载并
 *               参与命中测试/绘制；无逐属性 IME 下划线（整段下划线）。
 * @note       模块总开关 XTEXTCONTROL_ON：取值唯一权威 = XGuiConfig.h
 *             （2026-10-31 重复宏合并，本头文件原 #ifndef 兜底已删除——
 *             其位于 XGuiConfig.h 之后、从未生效）；实现文件以同一开关裁剪。
 * @author     XinYueC 团队
 */
#ifndef XTEXTCONTROL_H
#define XTEXTCONTROL_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"

#if XTEXTCONTROL_ON

#include "XClass.h"
#include "XObject.h"
#include "XGeometry.h"
#include "XEvent.h"
#include "XWindowEvent.h"
#include "XPalette.h"
#include "XFont.h"
/* 当前插入字符格式的值承载（XTextCharFormat，对标 QTextCharFormat）：
   mergeCurrentCharFormat 的逐属性合并需要属性表载体（族名/字号/前景/
   背景/显式缺省值），int 位集表达不了。内容随 XTEXTDOCUMENT_ON 裁剪
   （XTextFormat.h 同开关）；裁剪档保留旧 int 位集口径（见 API 声明处
   的 #if XTEXTDOCUMENT_ON）。 */
#include "XTextFormat.h"

/* XVariant 前置声明（loadResource 返回载体；定义见 XData/XVariant）。 */
typedef struct XVariant XVariant;
/* XTextDocument 前置声明（文档镜像承载；定义见 Widget/XTextDocument）。 */
typedef struct XTextDocument XTextDocument;
/* XPainter/XMenu 前置声明。 */
typedef struct XPainter XPainter;
typedef struct XMenu XMenu;

/* ========================================================================== */
/*                    枚举族（数值与 Qt 6.8 逐一对应）                        */
/* ========================================================================== */

/**
 * @brief      文本交互标志（对标 Qt::TextInteractionFlag，数值一致，可位或）。
 */
typedef enum XTextControlInteractionFlag
{
    XTextControlInteraction_NoTextInteraction = 0x00000000, /**< 无交互。 */
    XTextControlInteraction_TextSelectableByMouse = 0x00000001, /**< 鼠标可选。 */
    XTextControlInteraction_TextSelectableByKeyboard = 0x00000002, /**< 键盘可选。 */
    XTextControlInteraction_LinksAccessibleByMouse = 0x00000004, /**< 鼠标可开链接。 */
    XTextControlInteraction_LinksAccessibleByKeyboard = 0x00000008, /**< 键盘可开链接。 */
    XTextControlInteraction_TextEditable = 0x00000010, /**< 可编辑。 */
    /**< 编辑器默认组合（Qt::TextEditorInteraction）。 */
    XTextControlInteraction_TextEditorInteraction =
        XTextControlInteraction_TextSelectableByMouse |
        XTextControlInteraction_TextSelectableByKeyboard |
        XTextControlInteraction_LinksAccessibleByKeyboard,
    /**< 浏览器默认组合（Qt::TextBrowserInteraction）。 */
    XTextControlInteraction_TextBrowserInteraction =
        XTextControlInteraction_TextSelectableByMouse |
        XTextControlInteraction_LinksAccessibleByMouse |
        XTextControlInteraction_LinksAccessibleByKeyboard
} XTextControlInteractionFlag;

/**
 * @brief      光标移动操作（对标 QTextCursor::MoveOperation，数值一致）。
 * @note       平铺模型下 Block 与 Line 同义（一个 '\n' 段落即一行）；
 *             表格单元操作（NextCell/PreviousCell/NextRow/PreviousRow）
 *             保留枚举位但无表格语义，行为退化为 NoMove。
 */
typedef enum XTextControlMoveOperation
{
    XTextControlMove_NoMove = 0,            /**< 不移动。 */
    XTextControlMove_Start = 1,             /**< 文档起始。 */
    XTextControlMove_Up = 2,                /**< 上一行（保持列目标）。 */
    XTextControlMove_StartOfLine = 3,       /**< 行首。 */
    XTextControlMove_StartOfBlock = 4,      /**< 段首（平铺：同 StartOfLine）。 */
    XTextControlMove_StartOfWord = 5,       /**< 词首。 */
    XTextControlMove_PreviousBlock = 6,     /**< 上一段首。 */
    XTextControlMove_PreviousCharacter = 7, /**< 前一码点。 */
    XTextControlMove_PreviousWord = 8,      /**< 前一词。 */
    XTextControlMove_Left = 9,              /**< 左一码点（可跨行）。 */
    XTextControlMove_WordLeft = 10,         /**< 左一词。 */
    XTextControlMove_End = 11,              /**< 文档末尾。 */
    XTextControlMove_Down = 12,             /**< 下一行（保持列目标）。 */
    XTextControlMove_EndOfLine = 13,        /**< 行尾。 */
    XTextControlMove_EndOfWord = 14,        /**< 词尾。 */
    XTextControlMove_EndOfBlock = 15,       /**< 段尾（平铺：同 EndOfLine）。 */
    XTextControlMove_NextBlock = 16,        /**< 下一段首。 */
    XTextControlMove_NextCharacter = 17,    /**< 后一码点。 */
    XTextControlMove_NextWord = 18,         /**< 后一词。 */
    XTextControlMove_Right = 19,            /**< 右一码点（可跨行）。 */
    XTextControlMove_WordRight = 20,        /**< 右一词。 */
    XTextControlMove_NextCell = 21,         /**< 下一表格单元（无表格语义）。 */
    XTextControlMove_PreviousCell = 22,     /**< 上一表格单元（无表格语义）。 */
    XTextControlMove_NextRow = 23,          /**< 下一表格行（无表格语义）。 */
    XTextControlMove_PreviousRow = 24       /**< 上一表格行（无表格语义）。 */
} XTextControlMoveOperation;

/**
 * @brief      光标移动模式（对标 QTextCursor::MoveMode，数值一致）。
 */
typedef enum XTextControlMoveMode
{
    XTextControlMoveMode_MoveAnchor = 0, /**< 移动光标并收起选区。 */
    XTextControlMoveMode_KeepAnchor = 1  /**< 保持锚点扩展选区。 */
} XTextControlMoveMode;

/**
 * @brief      查找标志（对标 QTextDocument::FindFlag，数值一致，可位或）。
 */
typedef enum XTextControlFindFlag
{
    XTextControlFindFlag_FindBackward = 0x00000001,      /**< 向后查找。 */
    XTextControlFindFlag_FindCaseSensitively = 0x00000002, /**< 区分大小写。 */
    XTextControlFindFlag_FindWholeWords = 0x00000004     /**< 全词匹配。 */
} XTextControlFindFlag;

/**
 * @brief      命中测试精度（对标 Qt::HitTestAccuracy，数值一致）。
 */
typedef enum XTextControlHitTestAccuracy
{
    XTextControlHitTestAccuracy_ExactHit = 0, /**< 精确命中（未落在字形上返回 -1）。 */
    XTextControlHitTestAccuracy_FuzzyHit = 1  /**< 模糊命中（钳位到最近边界）。 */
} XTextControlHitTestAccuracy;

/**
 * @brief      换行模式（四值，数值与 Qt 6.8 QTextEdit::LineWrapMode 一致）。
 * @details    Qt 6.8.3 原文：qtextedit.h:54-59
 *             `enum LineWrapMode { NoWrap, WidgetWidth, FixedPixelWidth,
 *             FixedColumnWidth };`
 *             - NoWrap(0)：不折行（长行水平滚动/裁剪）。
 *             - WidgetWidth(1)：按控件（页面）宽折行。
 *             - FixedPixelWidth(2)：按 lineWrapColumnOrWidth 给定的**像素**
 *               折行（对标 qtextedit.cpp:1539-1541：页面宽 =
 *               lineWrapColumnOrWidth）。
 *             - FixedColumnWidth(3)：按 lineWrapColumnOrWidth 给定的**字符
 *               列数**折行（对标 qtextdocumentlayout.cpp:3507-3508 →
 *               QTextLine::setNumColumns，qtextlayout.cpp:1652-1659：以
 *               **字形数**为界，**不是**像素折算——本框架按同一口径实现）。
 * @note       Qt 6.8 的 QPlainTextEdit::LineWrapMode 只有 NoWrap/WidgetWidth
 *             两值（qplaintextedit.h:51-55，纯文本控件不提供定宽换行）；
 *             本控制器是 XTextEdit（壳内嵌本控制器）的换行承载，故取
 *             QTextEdit 的四值超集。
 */
typedef enum XTextControlLineWrapMode
{
    XTextControlLineWrap_NoWrap = 0,      /**< 不换行（长行水平滚动/裁剪）。 */
    XTextControlLineWrap_WidgetWidth = 1, /**< 按定宽（textWidth）软换行。 */
    XTextControlLineWrap_FixedPixelWidth = 2, /**< 按给定像素宽折行。 */
    XTextControlLineWrap_FixedColumnWidth = 3 /**< 按给定字符列数折行。 */
} XTextControlLineWrapMode;

/**
 * @brief      断行规则（对标 QTextOption::WrapMode，数值一致）。
 */
typedef enum XTextControlWrapMode
{
    XTextControlWrap_NoWrap = 0,            /**< 不换行。 */
    XTextControlWrap_WordWrap = 1,          /**< 词界断行（CJK 逐字可断，
                                                 Latin 按词边界，长词超宽硬断）。 */
    XTextControlWrap_ManualWrap = 2,        /**< 仅手动换行（等同 NoWrap）。 */
    XTextControlWrap_Anywhere = 3,          /**< 逐字断行（任意码点间可断）。 */
    XTextControlWrap_WordBoundaryOrAnywhere = 4 /**< 词界优先，超宽词内任意断。 */
} XTextControlWrapMode;

/**
 * @brief      行对齐标志（数值与 Qt::AlignmentFlag 的水平子集逐一对应，
 *             可位或）。
 * @details    m_alignment 是**整篇缺省**行对齐（XTextControl_setAlignment
 *             写入，XLineEdit 等直接使用）。Qt 的块对齐是逐块属性 ⇒
 *             XTextEdit 壳经 XTextControl_setLineAlignmentProvider 注入
 *             **逐行**对齐（壳侧数组，行号 = 逻辑行），几何读点按
 *             row->line 查询；provider 缺省（NULL）时回落 m_alignment。
 *             绘制按可视行 x 偏移（Right/HCenter），光标矩形/命中/
 *             选区矩形同源消费（对齐不是"只画不动"的观感层）。
 * @note       Justify 按词间距分摊兑现两端对齐（P0-26：非末行撑满、
 *             末行左对齐，Qt 6.8 QTextEngine::justify 同口径）；水平
 *             分摊仅在水平位**恰为** AlignJustify 时参与（Qt
 *             qtextengine.cpp:2443 以 AlignHorizontal_Mask 恰等比较，
 *             Right|Justify 等组合位按 Right 落位不拉伸）；见
 *             XTextControl_setAlignment 注释。
 */
typedef enum XTextControlAlignmentFlag
{
    XTextControlAlign_Left = 0x0001,    /**< 左对齐（默认）。 */
    XTextControlAlign_Right = 0x0002,   /**< 右对齐。 */
    XTextControlAlign_HCenter = 0x0004, /**< 水平居中。 */
    XTextControlAlign_Justify = 0x0008, /**< 两端对齐（非末行按词距分摊撑满）。 */
    XTextControlAlign_Horizontal_Mask = 0x000F /**< 水平位掩码（Qt
                                             ::AlignHorizontal_Mask 同名
                                             同义，本枚举水平子集四位）。 */
} XTextControlAlignmentFlag;

/**
 * @brief      逐行对齐 provider（可选；XTextEdit 编辑态逐行对齐的数据源）。
 * @details    Qt 的块对齐是**块（段落）级**属性（QTextEdit::setAlignment →
 *             QTextCursor::mergeBlockFormat，qtextedit.cpp:750-760），同一
 *             文档不同行可以不同对齐。本控制器承载 XTextEdit 的内嵌编辑
 *             面，单字体平铺模型没有逐块格式 ⇒ 由壳（XTextEdit）以本回调
 *             按**逻辑行号**提供对齐值（壳侧逐行数组，见 XTextEdit.c）。
 *             provider 为 NULL 时所有行走 m_alignment（XPlainTextEdit/
 *             XLineEdit 等既有调用方零感知，行为逐字节不变）。
 *             返回值为 XTextControlAlignmentFlag 位组合（Qt::Alignment 同值）。
 * @param      ud  注册时透传的用户数据（壳传自身指针）。
 * @param      line 逻辑行号（0 起，对标 QTextBlock 索引）。
 * @return     该行的对齐位组合（0 视同未设，按 m_alignment 落位）。
 */
typedef int (*XTextControlLineAlignmentFunc)(void* ud, int line);

/**
 * @brief      编辑态块视觉信息（左缩进 + 列表项标记；XTextEdit 提供）。
 * @details    [B2 2026-12-12] Qt 的 QTextEdit 编辑态由文档排版绘制：块左
 *             缩进 = blockFormat.indent() + listFormat.indent() 的
 *             单位数 × document->indentWidth()（QTextDocumentLayoutPrivate
 *             ::blockIndent，qtextdocumentlayout.cpp:842-858），排版左界
 *             计入 totalLeftMargin（:3448-3450）；列表项标记由
 *             drawListItem 画在首行正文左侧（:2098-2235，标记宽 =
 *             行距/3 的圆点/圆/方块 或 itemText 实测宽）。
 *             本框架编辑面是平铺纯文本控制器（无块格式），故由壳
 *             （XTextEdit）以本回调按逻辑行号提供「该块缩进多少像素 +
 *             是否列表项/标记形状/编号文本」；provider 为 NULL 时
 *             全部行按 0 缩进、无标记（XPlainTextEdit/XLineEdit 等既有
 *             调用方零感知，行为逐字节不变）。
 * @note       markerText 非空 ⇒ 按编号文本绘制（有序列表）；为空且
 *             bulletStyle 非 0 ⇒ 按几何标记绘制（无序列表：1=实心圆点、
 *             2=空心圆、3=实心方块，对应 Qt ListDisc/ListCircle/
 *             ListSquare，qtextdocumentlayout.cpp:2216-2234）。两者都空
 *             ⇒ 无标记。缩进作用于行起笔 x、对齐余量与光标/命中/选区
 *             的同一几何源；不写入文档、不改变纯文本。
 */
typedef struct XTextControlBlockVisual
{
    int indentPx;      /**< 块左缩进（像素，>=0；0=无缩进）。 */
    int bulletStyle;   /**< 无序标记形状（0=无/非无序；1=Disc/2=Circle/
                            3=Square，数值为本层私有口径）。 */
    char markerText[32]; /**< 有序标记文本（如 "1."）；空串=无文本标记。 */
} XTextControlBlockVisual;

/**
 * @brief      块视觉 provider（可选；XTextEdit 编辑态块缩进/列表标记源）。
 * @details    回调按**逻辑行号**（0 起，与 XTextControl 平铺行一一对应）
 *             填充 out；未识别的行必须 memset 为 0（无缩进/无标记）。
 *             几何读点在绘制/光标/命中/选区/折行处调用；provider 必须
 *             廉价且无分配（壳侧只查文档块）。
 * @param      ud   注册时透传的用户数据（壳传自身指针）。
 * @param      line 逻辑行号（0 起）。
 * @param      out  输出块视觉信息（调用方已清零；回调可整体覆盖）。
 * @return     无返回值。
 */
typedef void (*XTextControlBlockVisualFunc)(void* ud, int line,
                                           XTextControlBlockVisual* out);

/* ========================================================================== */
/*                          平铺行模型数据结构                                */
/* ========================================================================== */

/**
 * @brief      平铺行模型的单行承载（行数组元素）。
 * @details    定容缓冲 + 行长：data 容量 cap 字节（含 NUL 冗余位），有效
 *             内容 len 字节（不含 NUL）；len 增长时按 cap 倍增扩容。
 *             对标 QTextDocument 的一个文本块（block）。
 */
typedef struct XTextControlLine
{
    char* data; /**< 行缓冲（UTF-8，NUL 结尾冗余存储；可 NULL 当 len==cap==0）。 */
    int len;    /**< 行长（UTF-8 字节数，不含 NUL）。 */
    int cap;    /**< 缓冲容量（字节，含 NUL 位）。 */
} XTextControlLine;

/**
 * @brief      软换行可视行缓存条目（对标 QTextLayout 单行 Line）。
 * @details    一个逻辑行按断行规则折为 0..n 条可视行；start/len 为该
 *             可视行在逻辑行"视觉文本"（preedit splice 后）中的字节
 *             区间，width 为像素宽。全部可视行按 (逻辑行, 起始字节)
 *             单调排列，支撑字节位置 ↔ (可视行, 列) 的二分双向映射。
 */
typedef struct XTextControlVisualRow
{
    int line;   /**< 所属逻辑行（0 起，对标 QTextBlock 索引）。 */
    int start;  /**< 逻辑行视觉文本内起始字节（含）。 */
    int len;    /**< 可视行字节长（不含行间 '\n'/软断点占用）。 */
    int width;  /**< 可视行像素宽（与 XPainter_textWidthRange 同源度量）。 */
    /* [SP-02B 2026-12-05 尾部追加] 行盒度量（逐可视行；对标 QTextLine
       的 ascent/descent）：覆盖段字号大于基字体时行高按该行段内最大
       ascent/descent 增高（Qt 逐 item 取最大值，qtextlayout.cpp:
       1942-1965 的字体度量口径）。height/ascent 为 0 时回落 m_lineHeight/
       m_lineAscent（未设行保持旧口径）；y 为行顶内容坐标缓存（-1=未
       计算，重建/增量布局收尾统一赋值）。 */
    int height; /**< 行高（像素；0=未设回落 m_lineHeight）。 */
    int ascent; /**< 行内基线偏移（像素；0=未设回落 m_lineAscent）。 */
    int y;      /**< 行顶内容坐标 y（-1=未计算，按行高前缀和赋值）。 */
} XTextControlVisualRow;

#if XTEXTDOCUMENT_ON
struct XTextControlFormatSpan; /* 前向：撤销命令的段快照（定义见下）。 */
#endif

/**
 * @brief      撤销/重做命令（差量承载，对标 QTextDocument 的 undo 命令）。
 * @details    一条命令表达一次原位替换：在绝对位置 pos 处删除 removed
 *             再插入 inserted；同 group 的命令在撤销/重做时整体回滚
 *             （对标 QTextCursor 的 edit block）。group==0 表示自动分组
 *             （连续键入/连续删除按相邻位置合并，对标 Qt 的键入分组）。
 *             [SP-02B 2026-12-05] 另存被删/被插区间的覆盖段快照（相对
 *             区间起点），供撤销/重做重放插入时重建格式段——Qt 的 undo
 *             命令携带片段格式（qtextdocument_p.cpp 的 undo 项按 format
 *             重放 insert），本子集以段快照等价承载。
 */
typedef struct XTextControlUndoCommand
{
    char* removed;  /**< 被删除文本（堆拷贝；无删除为 NULL）。 */
    char* inserted; /**< 插入文本（堆拷贝；无插入为 NULL）。 */
    int pos;        /**< 作用起点（文档绝对 UTF-8 字节位置）。 */
    int group;      /**< 撤销组号；0 = 自动分组。 */
#if XTEXTDOCUMENT_ON
    struct XTextControlFormatSpan* removedSpans; /**< 被删区段快照（拥有）。 */
    int removedSpanCount;                        /**< 被删区段数。 */
    struct XTextControlFormatSpan* insertedSpans; /**< 插入区段快照（拥有）。 */
    int insertedSpanCount;                        /**< 插入区段数。 */
#endif
} XTextControlUndoCommand;

/**
 * @brief      超链接锚点登记项（对标 QTextCharFormat::anchorHref 承载）。
 * @details    平铺模型无逐字符格式，锚点以独立注册表承载：文档绝对
 *             字节区间 [start, end) 与 href。由 insertHtml/setHtml/
 *             insertFromMimeData 的 HTML 子集解析登记，文本重置时清空。
 */
typedef struct XTextControlAnchor
{
    char* href;  /**< 链接目标（堆拷贝，对标 anchorHref）。 */
    int start;   /**< 起始文档绝对字节位置（含）。 */
    int end;     /**< 结束文档绝对字节位置（排他）。 */
} XTextControlAnchor;

/**
 * @brief      额外选择集条目（对标 QTextEdit::ExtraSelection 的平铺承载）。
 * @note       对标差异：Qt 条目携带 QTextCursor + QTextCharFormat（含
 *             FullWidthSelection 属性），此处简化为绝对字节区间 + 单一
 *             ARGB32 高亮色；FullWidthSelection 语义由绘制端按行整行
 *             高亮近似。
 */
typedef struct XTextControlExtraSelection
{
    int start;      /**< 起始文档绝对字节位置（含）。 */
    int end;        /**< 结束文档绝对字节位置（排他）。 */
    uint32_t color; /**< 高亮颜色（ARGB32）。 */
} XTextControlExtraSelection;

/**
 * @brief      输入法查询结果承载（对标 QVariant 返回的 C 形态）。
 * @details    inputMethodQuery 按查询项写入对应成员：type 指明有效类别
 *             （0 无效 / 1 整数 / 2 布尔 / 3 文本 / 4 矩形）；文本为堆
 *             拷贝，调用方以 XFree_System 释放。
 */
typedef struct XTextControlImValue
{
    int type;       /**< 结果类别（0 无效 / 1 整数 / 2 布尔 / 3 文本 / 4 矩形）。 */
    int i;          /**< 类别 1 时的整数值。 */
    bool b;         /**< 类别 2 时的布尔值。 */
    char* text;     /**< 类别 3 时的 UTF-8 文本（堆拷贝，调用方释放）。 */
    XRect rect;     /**< 类别 4 时的矩形（内容坐标）。 */
} XTextControlImValue;

#if XTEXTDOCUMENT_ON
/**
 * @brief      编辑态字符格式覆盖段（族/号；SP-02 2026-12-05）。
 * @details    Qt 的字符格式是**逐片段**承载（QTextCharFormat 存在文档
 *             片段上）；QTextCursor::insertText 全量取 cursor.charFormat()
 *             （qtextcursor.cpp:1385-1390），无选区 mergeCharFormat 只改
 *             cursor 的插入格式（qtextcursor.cpp:1916-1929）⇒ 之后键入的
 *             字符带该格式、既有字符一字不动。本控制器平铺行模型只有
 *             纯 UTF-8 字节、无逐字符格式 ⇒ 以按**文档绝对字节区间**的
 *             覆盖表承载「键入时携带的插入格式」的可见子集：
 *             - 键入时在 xtc_editInsert 记录（当前插入格式取
 *               m_charFormatSpec，即 Qt cursor.charFormat() 的承载）；
 *             - setHtml/setDocument/setMarkdown 从镜像文档 fragment 派生
 *               段（既有文档片段同样按段渲染）；
 *             - 删除/撤销/重做在 xtc_rawRemove/xtc_rawInsert 同步平移/
 *               裁剪；撤销命令保存段快照，重放插入时重建被撤销删除的段；
 *             - 绘制/度量/命中按段切分字体；行高按该行段内最大字号增高
 *               （SP-02B）。
 *             区间 [start, start+len) 互不重叠、按 start 升序；相邻同
 *             格式段合并。family 为堆拷贝（NULL/空 = 不覆盖）；
 *             pointSize <= 0 = 不覆盖；weight <= 0 = 不覆盖；
 *             italic/underline/strikeOut/overline 采用三态：0=不覆盖、
 *             1=显式关、2=显式开（对齐 Qt QTextCharFormat 的属性
 *             「已设/未设」，qtextformat.cpp:942-965 的 merge 只并已设键）；
 *             前景/背景色用「has 位 + ARGB」承载（颜色 0 = 无效色 =
 *             Qt 的 NoBrush 口径，故须独立 has 位区分「未设」与透明黑；
 *             对齐 QTextCharFormat::setForeground/setBackground 的
 *             ForegroundBrush/BackgroundBrush 属性，qtextformat.h:351-361、
 *             qtextformat.cpp:811-841）。
 */
typedef struct XTextControlFormatSpan
{
    int start;        /**< 起始文档绝对 UTF-8 字节位置（含）。 */
    int len;          /**< 区间字节长（>0）。 */
    char* family;     /**< 字体族（堆拷贝；NULL/空 = 不覆盖）。 */
    double pointSize; /**< 字号（磅；<=0 = 不覆盖）。 */
    int weight;       /**< 字重（0 = 不覆盖；400/700 等 Qt QFont 权重）。 */
    int italic;       /**< 斜体三态（0=不覆盖/1=显式关/2=显式开）。 */
    int underline;    /**< 下划线三态（0=不覆盖/1=显式关/2=显式开）。 */
    /* [B6 2026-12-07 尾部追加] 颜色/删除线/上划线属性面：尾部追加，
       既有字段偏移不变（结构体布局纯尾部扩展）。 */
    int foregroundSet;   /**< 前景色已设位（0=不覆盖 / 1=已设）。 */
    uint32_t foreground; /**< 前景色（ARGB32；仅 foregroundSet=1 有效）。 */
    int backgroundSet;   /**< 背景色已设位（0=不覆盖 / 1=已设）。 */
    uint32_t background; /**< 背景色（ARGB32；仅 backgroundSet=1 有效）。 */
    int strikeOut;       /**< 删除线三态（0=不覆盖/1=显式关/2=显式开）。 */
    int overline;        /**< 上划线三态（0=不覆盖/1=显式关/2=显式开）。 */
} XTextControlFormatSpan;

/**
 * @brief      格式覆盖段查询结果（回归观测/内部消费）。
 */
typedef struct XTextControlFormatSpanInfo
{
    int start;        /**< 段起始（文档绝对字节位置，含）。 */
    int end;          /**< 段结束（排他）。 */
    char family[64];  /**< 族名（空串 = 不覆盖）。 */
    double pointSize; /**< 字号（<=0 = 不覆盖）。 */
    int weight;       /**< 字重（0 = 不覆盖）。 */
    int italic;       /**< 斜体三态（0=不覆盖/1=显式关/2=显式开）。 */
    int underline;    /**< 下划线三态（0=不覆盖/1=显式关/2=显式开）。 */
    /* [B6 2026-12-07] 颜色/删除线/上划线观测面（与段结构同口径）。 */
    int foregroundSet;   /**< 前景色已设位（0=不覆盖 / 1=已设）。 */
    uint32_t foreground; /**< 前景色 ARGB32（仅 foregroundSet=1 有效）。 */
    int backgroundSet;   /**< 背景色已设位（0=不覆盖 / 1=已设）。 */
    uint32_t background; /**< 背景色 ARGB32（仅 backgroundSet=1 有效）。 */
    int strikeOut;       /**< 删除线三态（0=不覆盖/1=显式关/2=显式开）。 */
    int overline;        /**< 上划线三态（0=不覆盖/1=显式关/2=显式开）。 */
} XTextControlFormatSpanInfo;
#endif /* XTEXTDOCUMENT_ON */

/** @brief 声明 XTextControl 类虚函数枚举：继承 XObject（无新增虚槽）。 */
XCLASS_DEFINE_BEGING(XTextControl)
XCLASS_DEFINE_EXTEND_END(XTextControl, XObject)

/**
 * @brief      XTextControl 类结构体（对标 QWidgetTextControl + Private）。
 * @note       成员即 Qt Private 的平铺承载；位置字段均为文档绝对 UTF-8
 *             字节偏移。m_lines 行数组由实现内部维护（容量 m_lineCap）。
 */
typedef struct XTextControl
{
    XObject m_base;              /**< 继承 XObject（对标 QObject 基类）。 */

    /* ---- 8 字节对齐组：指针 / 定时器 / 值类型大对象（对齐分组前移，
     *      消除原布局 0xa1/0x141/0x71c 等对齐空洞；成员访问一律按名，
     *      无位置初始化/offsetof 依赖） ---- */
    XTextControlLine* m_lines;   /**< 行数组（定容缓冲 + 行长，拥有）。 */
    XTextControlVisualRow* m_visualRows; /**< 可视行数组（拥有；按 (逻辑行,
                                              起始字节) 单调）。 */
    XTextControlUndoCommand* m_undoStack; /**< 撤销栈（拥有，堆数组）。 */
    XTextControlUndoCommand* m_redoStack; /**< 重做栈（拥有，堆数组）。 */
    XTextControlExtraSelection* m_extraSelections; /**< 额外选择集数组（拥有）。 */
    XTextControlAnchor* m_anchors; /**< 锚点注册表（拥有）。 */
    char* m_anchorOnMousePress;  /**< 按下点锚点 href（堆拷贝；激活判定）。 */
    char* m_highlightedAnchor;   /**< 当前悬停锚点 href（linkHovered 去重）。 */
    char* m_linkToCopy;          /**< 右键菜单"复制链接"目标。 */
    char* m_preedit;             /**< 组中文本（堆拷贝；空/NULL = 非 preediting）。 */
    XTimerId m_cursorBlinkTimer; /**< 光标闪烁定时器（XTIMER_INVALID_ID = 未启动）。 */
    XTimerId m_tripleClickTimer; /**< 三击判定定时器（XTIMER_INVALID_ID = 未启动）。 */
    XPalette m_palette;          /**< 调色板（对标 QWidgetTextControl::palette）。 */
    XFont m_font;                /**< 绘制字体（Qt 由文档默认字体承载）。 */
#if XTEXTDOCUMENT_ON
    XTextDocument* m_textDoc;    /**< 内部文档镜像（document()/setDocument 承载）。 */
    bool m_textDocOwned;         /**< 文档所有权：true=内部创建并负责释放；
                                      false=外部 setDocument 换入，不释放
                                      （对标 Qt QWidgetTextControl 不接管
                                      QTextDocument，P0-28）。 */
#endif

    /* ---- 平铺行模型（对标 QTextDocument 内容） ---- */
    int m_lineCount;             /**< 当前行数（对标 blockCount）。 */
    int m_lineCap;               /**< 行数组容量。 */

    /* ---- 光标与选区（对标 QTextCursor anchor/position） ---- */
    int m_cursorPosition;        /**< 光标位置（绝对字节偏移）。 */
    int m_cursorAnchor;          /**< 选区锚点（绝对字节偏移；== 位置即无选区）。 */
    int m_lastSelPosition;       /**< 上次通知选区的位置（信号去重）。 */
    int m_lastSelAnchor;         /**< 上次通知选区的锚点（信号去重）。 */
    int m_goalCol;               /**< 垂直移动 X 目标（像素；<0 未设；对标
                                      QTextCursor 垂直移动保持的 x 坐标）。 */

    /* ---- 格式（对标 QTextCharFormat 位值承载） ---- */
    int m_charFormat;            /**< 当前插入字符格式（位值）。 */
    int m_lastCharFormat;        /**< 上次通知的字符格式（currentCharFormatChanged 去重）。 */

    /* ---- 定时器/三击配套点 ---- */
    XPoint m_tripleClickPoint;   /**< 三击判定基准点。 */

    /* ---- 属性族（对标同名 Q_PROPERTY） ---- */
    int m_interactionFlags;      /**< 文本交互标志集（默认 TextEditorInteraction）。 */
    int m_cursorWidth;           /**< 光标宽度（px，-1 已解析为风格默认 1）。 */
    int m_textWidth;             /**< 首选文本宽度（<= 0 = 未设置；WidgetWidth
                                      换行模式下的折行宽度来源，对标
                                      QTextDocument::textWidth）。 */

    /* ---- 软换行布局缓存（对标 QTextDocumentLayout 的可视行布局） ---- */
    int m_visualCount;           /**< 可视行数（NoWrap 时 == m_lineCount）。 */
    int m_visualCap;             /**< 可视行数组容量。 */
    int m_lineWrapMode;          /**< 换行模式（XTextControlLineWrapMode 0..3；
                                      默认 WidgetWidth，对标 Qt 6.8
                                      QTextEdit::LineWrapMode 四值
                                      qtextedit.h:54-59——注意事实源是
                                      QTextEdit 而非 QPlainTextEdit（后者
                                      仅 NoWrap/WidgetWidth 两值，
                                      qplaintextedit.h:51-55）；本控制器是
                                      XTextEdit 壳内嵌的换行承载，故取
                                      QTextEdit 四值超集）。 */
    int m_wordWrapMode;          /**< 断行规则（XTextControlWrapMode；默认
                                      WordWrap，对标 QTextOption::WrapMode）。 */

    /* ---- 鼠标状态机 ---- */
    XPoint m_mousePressPos;      /**< 按下点（起拖距离判定）。 */
    int m_wordSelStart;          /**< 双击词选区起点（-1 = 无）。 */
    int m_wordSelEnd;            /**< 双击词选区终点（-1 = 无）。 */
    int m_blockSelStart;         /**< 三击段选区起点（-1 = 无）。 */
    int m_blockSelEnd;           /**< 三击段选区终点（-1 = 无）。 */

    /* ---- IME preedit（不入文档，对标 layout preeditArea） ---- */
    int m_preeditPos;            /**< preedit 插入点（文档绝对位置）。 */
    int m_preeditCursor;         /**< preedit 内光标偏移（码点内字节）。 */

    /* ---- 撤销/重做（命令差量栈 + 组） ---- */
    int m_undoCount;             /**< 撤销栈深度。 */
    int m_undoCap;               /**< 撤销栈容量。 */
    int m_redoCount;             /**< 重做栈深度。 */
    int m_redoCap;               /**< 重做栈容量。 */
    int m_editBlockDepth;        /**< 编辑块嵌套深度（begin/endEditBlock）。 */
    int m_groupCounter;          /**< 组号发生器（自 1 递增）。 */

    /* ---- 额外选择集 / 锚点注册表 ---- */
    int m_extraSelectionCount;   /**< 额外选择集条目数。 */
    int m_extraSelectionCap;     /**< 额外选择集容量。 */
    int m_anchorCount;           /**< 锚点条目数。 */
    int m_anchorCap;             /**< 锚点容量。 */

    /* ---- 绘制上下文 ---- */
    int m_dndFeedbackPos;        /**< 拖放反馈光标位置（-1 = 无）。 */
    int m_lineHeight;            /**< 行高（像素，setFont 时刷新；默认 16）。 */
    int m_lineAscent;            /**< 行内基线偏移（像素；默认 13）。 */

    /* ---- 文本外观覆盖（XTextEdit 属性下发；0 = 未覆盖） ---- */
    uint32_t m_textColorOverride;   /**< 正文色覆盖（ARGB32；0=用调色板 Text
                                         角色。选区前景/链接色是语义色，不随
                                         此覆盖，对标 Qt 的 HighlightedText/
                                         Link 角色）。 */
    uint32_t m_textBackgroundColorOverride; /**< 文本底色覆盖（ARGB32；0=无。
                                         叠加顺序：控件背景 → 文本底色 →
                                         选区/额外选择集高亮 → 文字）。 */
    int m_alignment;             /**< 整篇缺省行对齐（XTextControlAlignmentFlag
                                      位组合；默认 Left）；逐行 provider 返回
                                      0 的行按本值落位。 */

    /* ---- 标志位域组：原 22 个散布 bool 合并为 1 位位域（全库逐名扫描
     *      确认均无 & 取址使用，符合"位域不可取址"红线；仅 0/1 赋值与
     *      布尔判断，语义不变） ---- */
    uint8_t m_cursorOn : 1;             /**< 光标闪灯当前态。 */
    uint8_t m_cursorVisible : 1;        /**< 光标可见开关（setCursorVisible 承载）。 */
    uint8_t m_cursorIsFocusIndicator : 1; /**< 光标仅为焦点指示（键盘链接导航）。 */
    uint8_t m_hasFocus : 1;             /**< 焦点态（FocusIn/FocusOut 事件维护）。 */
    uint8_t m_isEnabled : 1;            /**< 启用态（EnabledChange 事件维护）。 */
    uint8_t m_overwriteMode : 1;        /**< 覆盖模式。 */
    uint8_t m_acceptRichText : 1;       /**< 接受富文本粘贴（默认 true）。 */
    uint8_t m_dragEnabled : 1;          /**< 选区可拖拽（默认 true）。 */
    uint8_t m_wordSelectionEnabled : 1; /**< 拖选按词选（默认 false）。 */
    uint8_t m_openExternalLinks : 1;    /**< 链接交由外部打开（默认 false）。 */
    uint8_t m_ignoreUnusedNavigationEvents : 1; /**< 未消费的导航事件是否忽略。 */
    uint8_t m_layoutValid : 1;          /**< 布局缓存有效（编辑/字体/宽度/模式变更
                                              后失效，惰性重建）。 */
    uint8_t m_cursorAtRowStart : 1;     /**< 光标视觉边沿：软断点字节归属下一可视
                                              行行首（Home 触达，对标 Qt 光标边沿
                                              跟踪；其余移动恒 false）。 */
    uint8_t m_mousePressed : 1;         /**< 按下拖选中（TextSelectableByMouse）。 */
    uint8_t m_mightStartDrag : 1;       /**< 按在选区内、可能起拖。 */
    uint8_t m_hadSelectionOnMousePress : 1; /**< 按下时已有选区（链接激活判定）。 */
    uint8_t m_dragInProgress : 1;       /**< 自发起拖拽进行中（Move 放置删源）。 */
    uint8_t m_hideCursor : 1;           /**< IME 要求隐藏光标。 */
    uint8_t m_undoEnabled : 1;          /**< 撤销开关（默认 = 可编辑，对标 init）。 */
    uint8_t m_undoAvailable : 1;        /**< 上次通知的 undoAvailable 态。 */
    uint8_t m_redoAvailable : 1;        /**< 上次通知的 redoAvailable 态。 */
    uint8_t m_modified : 1;             /**< 修改标志（对标 QTextDocument::modified）。 */
    /* [B21 定宽换行 2026-11-20 尾部追加] 换行宽度/列数（对标
       QTextEdit::lineWrapColumnOrWidth，缺省 0）：FixedPixelWidth 模式下
       为折行像素宽、FixedColumnWidth 模式下为每行字符列数。尾部追加，
       不影响既有字段偏移。 */
    int m_lineWrapColumnOrWidth;
#if XTEXTDOCUMENT_ON
    /* [merge-charformat 2026-11-27 尾部追加] 当前插入字符格式（对标
       QWidgetTextControlPrivate::cursor.charFormat() 的显式状态承载）：
       set/merge 逐属性写入（**仅状态**，不落文档/选区）。`m_charFormat`
       仍是旧 int 口与 currentCharFormatChanged 的位集载荷：set/merge 后
       按本字段投影更新（merge 只覆盖本次触及的键），光标移动/内容变化
       时由文档片段派生（xtc_updateCurrentCharFormat 旧口径）。
       持有属性表堆载荷 ⇒ init 时 XTextCharFormat_init、deinit 时
       XTextFormat_deinit。 */
    XTextCharFormat m_charFormatSpec;
#endif
    /* [text-align 2026-11-29 尾部追加] 逐行对齐 provider（可选）：非 NULL
       时几何读点按 row->line 取该行对齐，NULL 时回落 m_alignment（既有
       XPlainTextEdit/XLineEdit 行为零变化）。字段尾部追加，不影响既有
       字段偏移；init 的 XMemset 已清零（缺省无 provider）。 */
    XTextControlLineAlignmentFunc m_lineAlignFn; /**< 逐行对齐回调。 */
    void* m_lineAlignUd; /**< provider 透传用户数据（壳指针）。 */

#if XTEXTDOCUMENT_ON
    /* [SP-02 2026-12-05 尾部追加 / SP-02B 扩面] 编辑态字符格式覆盖段表
       （族/号/字重/斜体/下划线/前景/背景色/删除线/上划线；见
       XTextControlFormatSpan）。内容变更与
       撤销/重做路径维护平移/裁剪（撤销命令保存段快照，重放插入恢复）；
       setHtml/setDocument/setMarkdown 从镜像文档 fragment 派生既有段。
       绘制/度量/命中按段切分字体，行高按段内最大字号增高（逐行行盒）。 */
    XTextControlFormatSpan* m_formatSpans; /**< 覆盖段数组（拥有）。 */
    int m_formatSpanCount;                 /**< 段数。 */
    int m_formatSpanCap;                   /**< 段数组容量。 */
#endif
    /* [B2 2026-12-12 尾部追加] 块视觉 provider（编辑态块缩进/列表标记）：
       NULL = 无 provider（全部行零缩进、无标记，既有调用方零感知）。
       字段尾部追加，不影响既有字段偏移；init 的 XMemset 已清零。 */
    XTextControlBlockVisualFunc m_blockVisualFn; /**< 块视觉回调。 */
    void* m_blockVisualUd; /**< 块视觉回调透传数据。 */
} XTextControl;

/* ========================================================================== */
/*                       生命周期（对标构造/析构）                            */
/* ========================================================================== */

XVtable* XTextControl_class_init(void);

/**
 * @brief      初始化控件（对标 QWidgetTextControl(QObject *parent)）。
 * @details    默认交互标志 TextEditorInteraction、可编辑、拖选开启、
 *             光标宽 1、单空行文档；undoRedoEnabled = 可编辑（对标
 *             QWidgetTextControlPrivate::init）。
 * @param      self 调用方提供的未初始化存储；不可为 NULL。
 */
void XTextControl_init(XTextControl* self);

/**
 * @brief      带文本初始化（对标 QWidgetTextControl(const QString&, parent)；
 *             富文本解析退化为 HTML 子集剥标签）。
 * @param      self 未初始化存储；不可为 NULL。
 * @param      text 初始文本（UTF-8；NULL 视为空）。
 */
void XTextControl_init_2(XTextControl* self, const char* text);

#if XTEXTDOCUMENT_ON
/**
 * @brief      带文档初始化（对标 QWidgetTextControl(QTextDocument*, parent)；
 *             文档纯文本被镜像进平铺行模型）。
 * @param      self 未初始化存储；不可为 NULL。
 * @param      doc 初始文档；NULL 时回退空文档（对标 Qt 行为）。
 */
void XTextControl_init_3(XTextControl* self, XTextDocument* doc);
#endif

#define XTextControl_create() XTextControl_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)
XTextControl* XTextControl_create_ex(XMemoryType memory);

/* ========================================================================== */
/*                     文档与光标（对标 public API）                          */
/* ========================================================================== */

#if XTEXTDOCUMENT_ON
/**
 * @brief      设置文档（对标 setDocument）：**不接管所有权**（P0-28）。
 * @details    doc 非 NULL 时把其纯文本镜像进平铺行模型，文档所有权仍归
 *             调用方（Qt QWidgetTextControl 同样不接管外部 QTextDocument）；
 *             传 NULL 回退新建空内部文档（内部文档由控制器拥有并在析构
 *             释放）。旧文档仅在「归控制器所有」时释放——外部换入的文档
 *             不会被 delete（按 Qt 用法传栈/外部文档不会双重释放）。
 * @note       镜像口径：后续编辑按纯文本回写文档（平铺模型无逐字符格式
 *             携带，见头文件 @note 的已知差异）。
 * @param      self 目标控件；NULL 无操作。
 * @param      doc 外部文档（借用，调用方保证生命周期覆盖使用期）；NULL
 *             表示重置为内部默认文档。
 */
void XTextControl_setDocument(XTextControl* self, XTextDocument* doc);
/**
 * @brief      返回当前文档（借用指针；所有权见 setDocument 的 owned 口径）。
 */
XTextDocument* XTextControl_document(const XTextControl* self);
#endif

/**
 * @brief      设置文本光标（对标 setTextCursor(cursor, selectionClipboard)）。
 * @param      self 目标控件；NULL 时无操作。
 * @param      position 光标位置（钳位到 [0, 文档长]）。
 * @param      anchor 选区锚点（钳位同上；== position 即无选区）。
 * @param      selectionClipboard true 时同步 selection 剪贴板
 *             （XGui 无主选择区，退化为不复制，见差异清单）。
 */
void XTextControl_setTextCursor(XTextControl* self, int position, int anchor,
                                bool selectionClipboard);
/**
 * @brief      读取文本光标（对标 textCursor()）。
 * @param      self 目标控件；可为 NULL。
 * @param      position 输出光标位置；可为 NULL。
 * @param      anchor 输出锚点；可为 NULL。
 */
void XTextControl_textCursor(const XTextControl* self, int* position, int* anchor);

void XTextControl_setTextInteractionFlags(XTextControl* self, int flags);
int XTextControl_textInteractionFlags(const XTextControl* self);
/**
 * @brief      旧 int 位集口（**Bold/Italic/Underline 便捷映射**，
 *             位值 0x01/0x02/0x04）。
 * @details    历史入口：位集不是 Qt 的原生承载（Qt 收 QTextCharFormat）。
 *             现由带 XTextCharFormat 的 Ex 三入口承载真格式合并，本组
 *             保留为兼容映射——merge 把置位位翻译成「显式该属性为真」
 *             并入当前格式（未置位位不动，保持原按位或语义）；set 整体
 *             替换并把三位翻译成显式真/假；current 返回当前格式三位的
 *             投影。族名/字号/前景背景等富属性请用 Ex 入口。
 */
void XTextControl_mergeCurrentCharFormat(XTextControl* self, int modifier);
void XTextControl_setCurrentCharFormat(XTextControl* self, int format);
int XTextControl_currentCharFormat(const XTextControl* self);

#if XTEXTDOCUMENT_ON
/**
 * @brief      合并字符格式（对标 QWidgetTextControl::mergeCurrentCharFormat
 *             的 QTextCharFormat 重载，qwidgettextcontrol.cpp:3082-3086
 *             → QTextCursor::mergeCharFormat）。
 * @details    只把 modifier 中 **hasProperty 为真**的键并入当前插入格式
 *             （XTextFormat_merge，qtextformat.cpp:940-965：冲突 modifier
 *             优先、无效值清键），未置键保持不变；空格式 merge 恒不改
 *             状态。显式写入缺省值（如 fontWeight=Normal=400）也算「已
 *             置」⇒ 可覆盖此前的粗体（Qt 同口径：属性表存在该键即已设）。
 * @note       **选区口径（SP-05 2026-12-05 起）**：有选区时按 Qt 走
 *             「选区落格式」——modifier 合并进选区覆盖的镜像文档片段
 *             （XTextDocument_setCharFormatRange merge；对标
 *             QTextCursor::mergeCharFormat 的 setCharFormat(MergeFormat)，
 *             qtextcursor.cpp:1917-1932），随后按光标处文档格式派生位集并
 *             通知（updateCurrentCharFormat 口径）。**有界差异**：本控制器
 *             的平铺行模型无逐字符格式，镜像文档在内容变更时会按纯文本
 *             重建（xtc_syncDocumentMirror）⇒ 落下的格式只在下一次内容
 *             变更前可查，且平铺视图不渲染它；无选区仍只改当前插入格式。
 *             modifier 的类型位不是 CharFormat 时按 Qt QTextFormat::merge
 *             的「type 不同直接返回」处理（qtextformat.cpp:942-943：
 *             不改状态）。
 * @param      self 目标控件；NULL 无操作。
 * @param      modifier 待合并格式（借用；NULL 无操作）。
 */
void XTextControl_mergeCurrentCharFormatEx(XTextControl* self,
                                           const XTextCharFormat* modifier);

/**
 * @brief      设置当前插入字符格式（对标 setCurrentCharFormat(
 *             const QTextCharFormat&)，qwidgettextcontrol.cpp:3089-3093）。
 * @details    整体替换状态（非逐属性合并）：旧格式的全部属性键被丢弃；
 *             `m_charFormat` 位集随之按新格式重算。
 * @param      self 目标控件；NULL 无操作。
 * @param      format 新格式（借用；NULL 无操作）。
 */
void XTextControl_setCurrentCharFormatEx(XTextControl* self,
                                         const XTextCharFormat* format);

/**
 * @brief      取当前插入字符格式（对标 currentCharFormat()：
 *             `cursor.charFormat()` 的副本，qwidgettextcontrol.cpp:
 *             3096-3100）。
 * @warning    out 必须是**已初始化**的格式（XTextCharFormat_make /
 *             XTextCharFormat_init）；返回值拷贝进 out 后由调用方
 *             XTextFormat_deinit 释放。out 为 NULL 时无操作。
 * @param      self 目标控件；NULL 时把 out 置为空字符格式。
 * @param      out 输出格式。
 */
void XTextControl_currentCharFormatEx(const XTextControl* self,
                                      XTextCharFormat* out);

/**
 * @brief      只合并**插入格式**（不落选区；SP-02 2026-12-05）。
 * @details    QWidgetTextControl::mergeCurrentCharFormat 在**无选区**时走
 *             QTextCursor::mergeCharFormat 的空选区分支，只写 cursor 的
 *             currentCharFormat（qtextcursor.cpp:1916-1929）——它决定**后续
 *             键入**携带的格式。本入口是 mergeCurrentCharFormatEx 的
 *             「恒无选区」版本：无论当前有无选区都只并入 m_charFormatSpec，
 *             供壳在无选区 setFontFamily/setFontPointSize 时把族/号写进
 *             插入格式（XTextEdit 的编辑态单字体镜像不得整篇改既有文本）。
 * @param      self 目标控件；NULL 无操作。
 * @param      modifier 待合并格式（借用；NULL/非 CharFormat/空属性无操作）。
 */
void XTextControl_mergeInsertCharFormatEx(XTextControl* self,
                                          const XTextCharFormat* modifier);

/**
 * @brief      查询 position 所在编辑态格式覆盖段（族/号/字重/斜体/
 *             下划线；回归观测）。
 * @details    position 为文档绝对 UTF-8 字节偏移；仅当该字节落在某覆盖段
 *             的 [start, end) 内返回 true，并（out 非 NULL 时）填出段区间
 *             与格式属性（族/号/字重 0=未覆盖、斜体/下划线三态 0/1/2）。
 *             用于验证「无选区 setFontFamily/setFontPointSize/setFontWeight
 *             后键入字符按新格式渲染」与「setHtml/setDocument 的既有文档
 *             片段按段渲染」的内部格式段（离屏像素之外的观测点）。
 * @param      self 目标控件；NULL 返回 false。
 * @param      position 文档绝对字节位置。
 * @param      out 输出（借用，调用方提供栈存储；NULL 允许）。
 * @return     true=position 在覆盖段内。
 */
bool XTextControl_formatSpanAt(const XTextControl* self, int position,
                               XTextControlFormatSpanInfo* out);

/**
 * @brief      当前编辑态格式覆盖段条数（回归观测）。
 * @param      self 目标控件；NULL 返回 0。
 */
int XTextControl_formatSpanCount(const XTextControl* self);

/**
 * @brief      段派生 fail-closed 触发计数（B5 2026-12-08，诊断观测）。
 * @details    xtc_formatSpansFromDocument 的文本口径 fail-closed（片段累计
 *             字节 != toPlainText 归一长度 ⇒ 清空全部覆盖段）触发时 +1。
 *             **进程级累计**（非实例字段，避免动公共结构体布局）：正常
 *             输入恒 0，递增即「片段派生与归一口径失配」——配套诊断日志
 *             同时落 stdout。裁剪档（XTEXTDOCUMENT_ON=0）无派生入口，
 *             恒 0。对齐差异：Qt 的 fragment 模型格式随文档承载，无本层
 *             「覆盖段派生」步骤，无对应口径（qtextdocument.cpp fragment）。
 */
int XTextControl_formatSpanDeriveFailedCount(void);
#endif /* XTEXTDOCUMENT_ON */

/**
 * @brief      从光标处查找（对标 find(exp, options)）。
 * @details    支持 FindBackward/FindCaseSensitively/FindWholeWords；命中后
 *             选区即命中串并移动光标（Qt 语义）。正则版见
 *             XTextControl_findRegex（对应 QTextDocument::find 的
 *             QRegularExpression 重载）。
 * @return     命中返回 true（选区已置为命中串）。
 */
bool XTextControl_find(XTextControl* self, const char* exp, int options);

/**
 * @brief      从光标处按正则查找（对标 QTextDocument::find(
 *             const QRegularExpression&, int, FindFlags) 的控制器层承载）。
 * @details    pattern 为 UTF-8 正则（PCRE2 语法，框架 XRegularExpression）；
 *             flags 与 XTextControl_find 同义。大小写口径逐字对齐 Qt 6.8.3
 *             qtextdocument.cpp:1521-1525：**flags 覆盖 pattern 自带选项**
 *             ——未置 FindCaseSensitively 时并上 CaseInsensitiveOption，
 *             置位时剥掉该选项（Qt 源码 `expression.setPatternOptions(
 *             expr.patternOptions() |/-~ CaseInsensitiveOption)`）。
 *             FindWholeWords 按命中两侧字符判词边界；FindBackward 取
 *             「起点严格小于 from 的最后一个匹配」（Qt 反向入口先 --pos
 *             再 lastIndexOf，等价口径）。
 *             内部位置空间是控制器 UTF-8 字节（正则匹配偏移按 UTF-16
 *             码元换算，BMP 1/补充平面 2，与 Qt 的 QString 下标同单位）；
 *             命中后与 XTextControl_find 同款落选区 + ensureCursorVisible
 *             + 旧/新选区重绘。非法 pattern 恒不命中（Qt
 *             `if (!expr.isValid()) return QTextCursor();`）
 * @param      self 目标控件；NULL 返回 false。
 * @param      pattern UTF-8 正则；NULL/空串返回 false。
 * @param      options XTextControlFindFlag 位组合。
 * @return     命中返回 true（选区已置为命中串）；未命中/正则子系统裁剪
 *             （XRegularExpression_ON=0）返回 false。
 */
bool XTextControl_findRegex(XTextControl* self, const char* pattern,
                            int options);

char* XTextControl_toPlainText(const XTextControl* self);
char* XTextControl_toHtml(const XTextControl* self);
/**
 * @brief      导出 Markdown（对标 QWidgetTextControl::toMarkdown）。
 * @details    Qt 侧为 `document()->toMarkdown(features)`，缺省档
 *             MarkdownDialectGitHub（`qwidgettextcontrol.cpp:3188-3190`、
 *             声明 `qwidgettextcontrol_p.h:95`）——按文档结构**重生成**标记。
 *             本实现同口径：委托 `XTextDocument_toMarkdown`（真序列化，
 *             GitHub 档输出形态，已与本机 Qt 6.8.0 探针逐字节对拍，见
 *             XTextDocumentApiAlignTest.c markdownRoundTrip）。setMarkdown
 *             后文档承载解析结果 ⇒ 序列化带标记；内容经编辑/重置后
 *             xtc_syncDocumentMirror 按纯文本重建文档 ⇒ 序列化退化为
 *             纯文本块形态（块间/尾部双换行，与 Qt「文档即真源」同构）。
 * @param      self 目标控件；可为 NULL。
 * @return     堆分配 UTF-8；调用方 `XFree_System` 释放（self 为 NULL 时空串）。
 */
char* XTextControl_toMarkdown(const XTextControl* self);

/* ========================================================================== */
/*                     命中测试 / 几何 / 链接（public）                       */
/* ========================================================================== */

void XTextControl_ensureCursorVisible(XTextControl* self);
XVariant* XTextControl_loadResource(XTextControl* self, int type, const char* name);
#if XMENU_ON
/**
 * @brief      创建标准右键菜单（对标 createStandardContextMenu）。
 * @return     新建 XMenu*，调用方拥有（DeleteOnClose + popup 用法参照
 *             XPlainTextEdit）；无可菜单化内容时返回 NULL。
 */
XMenu* XTextControl_createStandardContextMenu(XTextControl* self);
/**
 * @brief      带点击位置的标准右键菜单（对标
 *             createStandardContextMenu(const QPoint&)）。
 * @details    pos 为控制器内容坐标（壳层先做视口→内容平移）。Qt 的带位置
 *             版本以 anchorAt(pos) 决定位置敏感的「复制链接地址」动作
 *             （qwidgettextcontrol.cpp:2320-2322）；本库菜单无独立链接项，
 *             故映射到「复制」动作。另按 hitTest 判点击处是否属于当前选区，
 *             复制/剪切/删除据此灰化；撤销/重做/粘贴/全选沿用无参版口径。
 *             contentPos 为 NULL 时退回无参版语义。
 * @param      self 目标控件；可为 NULL。
 * @param      contentPos 内容坐标点击点；NULL = 无参版。
 * @return     新建 XMenu*，调用方拥有；创建失败返回 NULL。
 */
XMenu* XTextControl_createStandardContextMenuAt(XTextControl* self,
                                                const XPoint* contentPos);
#endif
int XTextControl_cursorForPosition(const XTextControl* self, const XPoint* pos);
/**
 * @brief      命中测试（对标 hitTest 虚函数）。
 * @details    行 = y / 行高（钳位），列按字形宽逐码点累加定位到落点前
 *             码点边界（UTF-8 字节偏移），返回文档绝对字节位置；组合行
 *             考虑 preedit 占位（组合区间归并到插入点）。ExactHit 时落
 *             点须在文本区 [0, 行宽] 内（空行仅 x<=0），否则返回 -1。
 * @param      self 目标控件；NULL 或 point 为 NULL 时返回 -1。
 * @param      point 内容坐标点。
 * @param      accuracy 命中精度（XTextControlHitTestAccuracy）。
 * @return     命中的文档绝对字节位置；未命中返回 -1。
 */
int XTextControl_hitTest(const XTextControl* self, const XPoint* point,
                         int accuracy);
/**
 * @brief      指定位置光标矩形（对标 cursorRect(const QTextCursor&)；内容坐标）。
 */
XRect XTextControl_cursorRectAt(const XTextControl* self, int position);
/**
 * @brief      当前光标矩形（对标 cursorRect()；内容坐标）。
 */
XRect XTextControl_cursorRect(const XTextControl* self);
/**
 * @brief      可视行数（对标 QPlainTextEdit::lineCount 的控制器承载；
 *              QPlainTextEdit::lineCount 即可视行口径）。
 * @details    WidgetWidth 软换行时 = sum(逻辑行折行数)；NoWrap 时等于
 *             blockCount。惰性重建布局缓存。
 */
int XTextControl_lineCount(const XTextControl* self);
/**
 * @brief      逻辑块数（对标 QTextDocument::blockCount；不含软换行拆分）。
 */
int XTextControl_blockCount(const XTextControl* self);
/**
 * @brief      绝对字节位置 → (可视行, 可视行内字节列)。
 * @details    先经逻辑行/列，再经 preedit 视觉列映射与可视行查找；
 *             位置钳位到文档范围。
 */
void XTextControl_posToVisualLineCol(const XTextControl* self, int pos,
                                     int* line, int* col);
/**
 * @brief      (可视行, 可视行内字节列) → 绝对字节位置（行列钳位）。
 */
int XTextControl_visualLineColToPos(const XTextControl* self, int line, int col);
/**
 * @brief      指定选区矩形（对标 selectionRect(const QTextCursor&)；内容坐标）。
 */
XRect XTextControl_selectionRectAt(const XTextControl* self, int position, int anchor);
/**
 * @brief      当前选区矩形（对标 selectionRect()；内容坐标）。
 */
XRect XTextControl_selectionRect(const XTextControl* self);
/**
 * @brief      返回坐标 pos 处锚点 href（对标 anchorAt；空串 = 无链接）。
 * @return     堆上新建 XString*，调用方 XClassDelete 释放。
 */
XString* XTextControl_anchorAt(const XTextControl* self, const XPoint* pos);
/**
 * @brief      精确命中版 anchorAt（对标 QPlainTextEdit::anchorAt 的 ExactHit）。
 * @details    与 XTextControl_anchorAt（FuzzyHit，保留给悬浮等既有调用点）
 *             同形，但命中测试传 XTextControlHitTestAccuracy_ExactHit：
 *             落点在文本行外（行尾右侧/文本左侧）时 hitTest 返回 -1，
 *             按 Qt anchorAt 口径返回空串，不钳位误命中锚点
 *             （qplaintextedit.cpp:1380-1384）。
 * @return     堆上新建 XString*，调用方 XClassDelete 释放。
 */
XString* XTextControl_anchorAtExact(const XTextControl* self,
                                    const XPoint* pos);
/**
 * @brief      按名称查找命名锚点位置（对标 anchorPosition；返回 (0, y)）。
 */
XPoint XTextControl_anchorPosition(const XTextControl* self, const char* name);
/**
 * @brief      当前光标处锚点 href（对标 anchorAtCursor；空串 = 无）。
 * @return     堆上新建 XString*，调用方释放。
 */
XString* XTextControl_anchorAtCursor(const XTextControl* self);
/**
 * @brief      块标记命中（对标 blockWithMarkerAt；平铺模型无块标记，恒 -1）。
 */
int XTextControl_blockWithMarkerAt(const XTextControl* self, const XPoint* pos);

/* ========================================================================== */
/*                        属性族（对标 Q_PROPERTY）                           */
/* ========================================================================== */

bool XTextControl_overwriteMode(const XTextControl* self);
void XTextControl_setOverwriteMode(XTextControl* self, bool overwrite);
int XTextControl_cursorWidth(const XTextControl* self);
void XTextControl_setCursorWidth(XTextControl* self, int width);
bool XTextControl_acceptRichText(const XTextControl* self);
void XTextControl_setAcceptRichText(XTextControl* self, bool accept);
/**
 * @brief      设置额外选择集（对标 setExtraSelections；整体替换）。
 */
void XTextControl_setExtraSelections(XTextControl* self,
                                     const XTextControlExtraSelection* selections,
                                     int count);
/**
 * @brief      读取额外选择集（对标 extraSelections；返回条目数并输出借用数组）。
 */
int XTextControl_extraSelections(const XTextControl* self,
                                 const XTextControlExtraSelection** selections);
void XTextControl_setTextWidth(XTextControl* self, int width);
int XTextControl_textWidth(const XTextControl* self);
/**
 * @brief      设置换行开关（对标 QPlainTextEdit::setLineWrapMode）。
 * @details    NoWrap 保持整行不拆（绘制逐行裁剪兜底）；WidgetWidth 按
 *             textWidth 折行。变更后失效布局缓存并发射
 *             documentSizeChanged/updateRequest。
 */
void XTextControl_setLineWrapMode(XTextControl* self, int mode);
/**
 * @brief      读取换行开关（对标 lineWrapMode）。
 */
int XTextControl_lineWrapMode(const XTextControl* self);
/**
 * @brief      设置换行宽度/列数（对标 QTextEdit::setLineWrapColumnOrWidth）。
 * @details    语义随换行模式：FixedPixelWidth 下为折行像素宽、
 *             FixedColumnWidth 下为每行字符列数；其余模式仅存储不参与
 *             折行计算（对标 Qt：值只被 relayoutDocument 消费）。
 *             变更后失效布局缓存并发射 documentSizeChanged/updateRequest
 *             （对标 qtextedit.cpp:2551-2557 的 relayoutDocument）。
 * @param      self 目标控制器；NULL 直接返回。
 * @param      w    像素宽或列数（可为负，Qt 原样保存）。
 */
void XTextControl_setLineWrapColumnOrWidth(XTextControl* self, int w);
/**
 * @brief      读取换行宽度/列数（对标 QTextEdit::lineWrapColumnOrWidth）。
 * @return     存储值（缺省 0）。
 */
int XTextControl_lineWrapColumnOrWidth(const XTextControl* self);
/**
 * @brief      设置断行规则（对标 QTextOption::setWrapMode）。
 * @details    WordWrap（默认）/Anywhere/WordBoundaryOrAnywhere 生效；
 *             NoWrap/ManualWrap 等同关闭软换行。通知路径同 setLineWrapMode。
 */
void XTextControl_setWordWrapMode(XTextControl* self, int mode);
/**
 * @brief      读取断行规则（对标 QTextOption::wrapMode）。
 */
int XTextControl_wordWrapMode(const XTextControl* self);
/**
 * @brief      文档尺寸（对标 size()）：宽 = textWidth（未设置为内容宽），
 *             高 = 行数 x 行高。
 */
XSize XTextControl_size(const XTextControl* self);
/**
 * @brief      设置链接外开开关（对标 QWidgetTextControl::openExternalLinks；
 *             QLabel/QTextBrowser 的同名属性下发到控制器）。
 * @details    true 时链接激活经 XPlatformServices_openUrlOnce 交平台外开，
 *             **无论打开成功与否都不发 linkActivated**（对标 Qt 6.8
 *             qwidgettextcontrol.cpp:2956-2962：openUrl 的返回值被忽略；
 *             与 XLabel 同口径，P0-12）。编译期无平台集成
 *             （XPLATFORMINTEGRATION_ON == 0 ⇔ QT_NO_DESKTOPSERVICES）时
 *             外开整段裁掉、恒发 linkActivated。false 时直接发
 *             linkActivated 交应用层决定。
 * @param      self 目标控件；NULL 无操作。
 * @param      open true = 交平台外开。
 */
void XTextControl_setOpenExternalLinks(XTextControl* self, bool open);
bool XTextControl_openExternalLinks(const XTextControl* self);
void XTextControl_setIgnoreUnusedNavigationEvents(XTextControl* self, bool ignore);
bool XTextControl_ignoreUnusedNavigationEvents(const XTextControl* self);
void XTextControl_moveCursor(XTextControl* self, int operation, int mode);
bool XTextControl_canPaste(const XTextControl* self);
void XTextControl_setCursorIsFocusIndicator(XTextControl* self, bool b);
bool XTextControl_cursorIsFocusIndicator(const XTextControl* self);
void XTextControl_setDragEnabled(XTextControl* self, bool enabled);
bool XTextControl_isDragEnabled(const XTextControl* self);
void XTextControl_setWordSelectionEnabled(XTextControl* self, bool enabled);
bool XTextControl_isWordSelectionEnabled(const XTextControl* self);
/**
 * @brief      是否正在输入法组合（对标 isPreediting()）。
 */
bool XTextControl_isPreediting(XTextControl* self);
/**
 * @brief      平铺块矩形（对标 blockBoundingRect 虚函数；内容坐标块条带）。
 * @details    line 为逻辑行（block）索引；条带高度含该块全部可视行
 *             （软换行时 = 折行数 x 行高，对标 Qt 块包围盒语义）。
 */
XRect XTextControl_blockBoundingRect(const XTextControl* self, int line);

/**
 * @brief      读取调色板（对标 palette()）。
 */
void XTextControl_palette(const XTextControl* self, XPalette* out);
/**
 * @brief      设置调色板（对标 setPalette()）。
 */
void XTextControl_setPalette(XTextControl* self, const XPalette* pal);
/**
 * @brief      设置绘制字体（平铺承载扩展：Qt 由文档默认字体承担；
 *             刷新行高/基线度量并请求重绘）。
 */
void XTextControl_setFont(XTextControl* self, const XFont* font);
/**
 * @brief      读取绘制字体（深拷贝到 *out；配合 XClassDeinit 释放）。
 */
void XTextControl_font(const XTextControl* self, XFont* out);

/* ---- 文本外观覆盖（XTextEdit::setTextColor/setTextBackgroundColor/
 *      setAlignment 的下发承载；Qt 侧这些属性落在当前字符格式/段落格式，
 *      平铺模型整篇单格式 ⇒ 以控制器级覆盖承载） ---- */

/**
 * @brief      设置正文文本色覆盖（XTextEdit::setTextColor 下发）。
 * @details    color 非 0 时 draw 的正文/组合下划线/光标取该色；0 清除
 *             覆盖回落调色板 Text 角色。选区前景（HighlightedText）与
 *             链接色（Link）是语义色，不随此覆盖（对标 Qt：选区/链接
 *             各自用调色板角色）。
 * @param      self 目标控件；NULL 无操作。
 * @param      color ARGB32；0 = 清除覆盖。
 * @return     无返回值。
 */
void XTextControl_setTextColor(XTextControl* self, uint32_t color);
/** @brief 读取正文文本色覆盖（0 = 未覆盖）。 */
uint32_t XTextControl_textColor(const XTextControl* self);
/**
 * @brief      设置文本底色覆盖（XTextEdit::setTextBackgroundColor 下发）。
 * @details    非 0 时在每可视行文字带（行宽 × 行高）铺底色后再画选区/
 *             文字；0 清除覆盖。与宿主控件的背景绘制（壳负责）叠加：
 *             控件背景 → 文本底色 → 选区/额外选择集 → 文字。
 * @param      self 目标控件；NULL 无操作。
 * @param      color ARGB32；0 = 无底色。
 * @return     无返回值。
 */
void XTextControl_setTextBackgroundColor(XTextControl* self, uint32_t color);
/** @brief 读取文本底色覆盖（0 = 无）。 */
uint32_t XTextControl_textBackgroundColor(const XTextControl* self);
/**
 * @brief      设置行对齐（数值同 Qt::Alignment；整篇缺省对齐）。
 * @details    仅水平子集参与绘制：Left（默认）/Right/HCenter 按可视行宽与
 *             textWidth 的余量做 x 偏移；光标矩形、命中测试、选区矩形
 *             同源消费（对齐后点击/光标位置仍与所见一致）。
 *             Justify 按词距分摊兑现两端对齐（P0-26）：行宽-自然宽均摊
 *             到词间空白字胞（余数归末尾空隙），末行不拉伸——Qt 6.8
 *             qtextengine.cpp:2450-2453 "no justification at end of
 *             paragraph"；且仅在水平位恰为 AlignJustify 时分摊
 *             （:2443 恰等比较，Right|Justify 等组合位按其它位落位）；
 *             绘制/光标/命中/选区同源消费。
 *             **逐行 provider 存在时本值为回退缺省**（provider 返回 0 的
 *             行按本值落位），逐行值优先（Qt 的块级对齐在 XTextEdit 壳
 *             侧由逐行数组承载，见 XTextEdit_setAlignment）。
 * @param      self 目标控件；NULL 无操作。
 * @param      alignment XTextControlAlignmentFlag 位组合（Qt::Alignment 同值）。
 * @return     无返回值。
 */
void XTextControl_setAlignment(XTextControl* self, int alignment);
/** @brief 读取整篇缺省行对齐（默认 XTextControlAlign_Left）。 */
int XTextControl_alignment(const XTextControl* self);

/**
 * @brief      注册/注销逐行对齐 provider（XTextEdit 编辑态逐行对齐）。
 * @details    回调按**逻辑行号**返回该行对齐（XTextControlLineAlignmentFunc）。
 *             provider 非 NULL 时 4 个几何读点（行起笔偏移 / justify 行
 *             判定 / 覆盖模式光标字胞 / 上述读点的全部几何消费方：绘制
 *             推进、光标矩形、命中、选区矩形）一律按 row->line 查询；返回
 *             0 或行号越界时回落 m_alignment。fn 为 NULL 即注销（回落
 *             m_alignment，行为与注册前逐字节一致）。
 *             注册/注销只影响行起笔 x，布局缓存（折行宽/行高）不失效，
 *             发一次重绘请求 + microFocusChanged（与 setAlignment 同拍）。
 * @param      self 目标控件；NULL 无操作。
 * @param      fn   逐行对齐回调；NULL = 注销。
 * @param      ud   回调透传用户数据（借用，生命周期由注册方保证）。
 * @return     无返回值。
 */
void XTextControl_setLineAlignmentProvider(XTextControl* self,
                                           XTextControlLineAlignmentFunc fn,
                                           void* ud);

/**
 * @brief      读取第 line 行的**有效**对齐（provider 优先，回落 m_alignment）。
 * @details    与几何读点同一判定（xtc_lineAlignmentOf），供测试/调用方
 *             核对逐行对齐而不反推像素。越界行按 m_alignment 返回。
 * @param      self 目标控件；NULL 返回 AlignLeft。
 * @param      line 逻辑行号（0 起）。
 * @return     该行对齐位组合（恒非 0，至少 Left）。
 */
int XTextControl_lineAlignment(const XTextControl* self, int line);

/**
 * @brief      注册/注销块视觉 provider（XTextEdit 编辑态缩进/列表标记）。
 * @details    回调按逻辑行返回 XTextControlBlockVisual（缩进像素 + 列表
 *             标记）。provider 非 NULL 时：行起笔 x = 缩进 + 对齐余量
 *             （对齐余量按「页面宽 − 缩进」计，Qt 排版左/右界含
 *             totalLeftMargin，qtextdocumentlayout.cpp:3448-3450）；折行
 *             宽按「页面宽 − 缩进」扣减；绘制在首可视行正文左侧画列表
 *             标记（Qt drawListItem，:2098-2235 的尺寸/位置口径）。纯
 *             文本/无标记行 provider 返回全 0 ⇒ 与注册前逐像素相同。
 *             注册/注销会失效布局缓存（折行宽随缩进变）并发重绘请求 +
 *             microFocusChanged。
 * @param      self 目标控件；NULL 无操作。
 * @param      fn   块视觉回调；NULL = 注销。
 * @param      ud   回调透传用户数据（借用，生命周期由注册方保证）。
 * @return     无返回值。
 */
void XTextControl_setBlockVisualProvider(XTextControl* self,
                                         XTextControlBlockVisualFunc fn,
                                         void* ud);

/**
 * @brief      通知块视觉数据已变（provider 输出变化但文本未变时调用）。
 * @details    [B2 2026-12-12] 自动项目符号的「块首键入 '-' ⇒ 建列表项」
 *             与「空列表项回车 ⇒ 结束列表」只改文档块格式、不改编辑
 *             缓冲文本（XTextControl 的行模型不变）⇒ 折行宽/缩进需按新
 *             provider 输出重排。本入口失效布局缓存并发重绘请求 +
 *             microFocusChanged；既有纯文本路径无调用点，零行为影响。
 * @param      self 目标控件；NULL 无操作。
 * @return     无返回值。
 */
void XTextControl_blockVisualChanged(XTextControl* self);

/* ========================================================================== */
/*                          编辑槽（对标 public slots）                       */
/* ========================================================================== */

void XTextControl_setPlainText(XTextControl* self, const char* text);
void XTextControl_setHtml(XTextControl* self, const char* text);
/**
 * @brief      装载 Markdown（对标 QWidgetTextControl::setMarkdown）。
 * @details    Qt 侧实现为 `setContent(Qt::MarkdownText, text)` →
 *             `doc->setMarkdown(text)`（`qwidgettextcontrol.cpp:1193-1196`、
 *             `:471-473`；声明 `qwidgettextcontrol_p.h:166`）。
 *             本类走 `XMarkdownParser` 真解析进内部文档镜像（GitHub 档，
 *             同 Qt 缺省），再以文档纯文本平铺进行模型（Qt 的 toPlainText
 *             即委托 `document()->toPlainText()`）；装载期禁用文档
 *             undo/redo 后恢复（`qwidgettextcontrol.cpp:452-453/:492-493`，
 *             装载不产生可撤销步）、末尾复位文档 modified 位（`:494-495`，
 *             公开槽 `document` 第三参恒不传 ⇒ 恒复位）、插入字符格式
 *             **保持调用前值**（`:410/:488`，Qt 无「复位缺省」分支）。
 *             本类无逐字符格式存储 ⇒ 后续编辑把文档镜像回铺为纯文本（头
 *             注释登记的模型边界）；`XTEXTDOCUMENT_ON=0` 时退化为纯文本装载。
 *             已知边界：Markdown 链接（anchorHref）**未登记**进控制器锚点
 *             表（setHtml 会登记）⇒ anchorAt/悬停/激活不识别 Markdown 链接；
 *             行模型无 UTF-16 位置映射，登记属后续项。
 * @param      self 目标控件；NULL 无操作。
 * @param      text Markdown 原文（UTF-8；NULL 视为空串）。
 */
void XTextControl_setMarkdown(XTextControl* self, const char* text);
void XTextControl_cut(XTextControl* self);
void XTextControl_copy(XTextControl* self);
void XTextControl_paste(XTextControl* self);
void XTextControl_undo(XTextControl* self);
void XTextControl_redo(XTextControl* self);
void XTextControl_clear(XTextControl* self);
void XTextControl_selectAll(XTextControl* self);
void XTextControl_insertPlainText(XTextControl* self, const char* text);
void XTextControl_insertHtml(XTextControl* self, const char* text);
void XTextControl_append(XTextControl* self, const char* text);
void XTextControl_appendHtml(XTextControl* self, const char* html);
void XTextControl_appendPlainText(XTextControl* self, const char* text);
/**
 * @brief      调整尺寸（对标 adjustSize()；平铺尺寸派生自行数，行为为
 *             发射 documentSizeChanged，无布局可请求）。
 */
void XTextControl_adjustSize(XTextControl* self);

/**
 * @brief      修改标志查询（对标 QTextDocument::isModified 承载）。
 */
bool XTextControl_isModified(const XTextControl* self);
/**
 * @brief      复位修改标志（对标 QTextDocument::setModified(false) 承载；
 *             状态翻转时发射 modificationChanged）。
 */
void XTextControl_setModified(XTextControl* self, bool modified);
bool XTextControl_isUndoRedoEnabled(const XTextControl* self);
void XTextControl_setUndoRedoEnabled(XTextControl* self, bool enable);

/* ========================================================================== */
/*                        控制方法（对标 public 控制面）                      */
/* ========================================================================== */

/**
 * @brief      键盘/鼠标/IME/拖放事件路由入口（对标 processEvent）。
 * @details    分派 KeyPress/MouseButtonPress/MouseMove/MouseButtonRelease/
 *             MouseButtonDblClick/InputMethod/ContextMenu/FocusIn/
 *             FocusOut/EnabledChange/ShortcutOverride/DragEnter/DragMove/
 *             DragLeave/Drop；交互标志为 NoTextInteraction 时忽略事件。
 *             事件坐标为内容坐标（宿主控件负责滚动偏移，对标 Qt 的
 *             QTransform 平移）。
 * @param      control 目标控件；NULL 时直接返回。
 * @param      event 事件；NULL 时直接返回。
 */
void XTextControl_processEvent(XTextControl* control, XEvent* event);

/**
 * @brief      绘制入口（对标 drawContents(painter, rect, widget)）。
 * @details    按内容坐标绘制：文本底色覆盖（m_textBackgroundColorOverride）
 *             → 选区高亮（Highlight 背景 + HighlightedText 前景两段式文本）
 *             → 额外选择集 → 正文（m_textColorOverride 优先，锚点 Link 色
 *             与选区 HighlightedText 仍按语义色）→ 锚点下划线 / IME preedit
 *             下划线 / 闪烁光标。行 x 偏移按**所属逻辑行**的对齐决定
 *             （逐行 provider 优先，NULL 时回落 m_alignment；Left/Right/
 *             HCenter；Justify 非末行按词距分摊撑满）。rect 非 NULL 时先做交集裁剪。
 * @param      self 目标控件；NULL 时无操作。
 * @param      painter 绘制器（XGui XPainter 体系）；NULL 时无操作。
 * @param      rect 裁剪/绘制区域（内容坐标）；NULL 绘制全部。
 */
void XTextControl_draw(XTextControl* self, XPainter* painter, const XRect* rect);

#if XWINDOWEVENT_ON
/**
 * @brief      合成焦点事件（对标 setFocus(focus, reason)）：经
 *             processEvent 投递 FocusIn/FocusOut。
 */
void XTextControl_setFocus(XTextControl* self, bool focus, XFocusReason reason);
#endif /* XWINDOWEVENT_ON */

/**
 * @brief      输入法查询（对标 inputMethodQuery(property, argument)）。
 * @param      self 目标控件；NULL 或 out 为 NULL 时返回 false。
 * @param      property 查询项（XInputMethodQuery 位值，取单项）。
 * @param      argument 备用参数：Qt 传入 QPointF 的
 *             ImCursorPosition/ImAbsolutePosition 此处传文档绝对字节
 *             位置（<0 表示用当前光标）；其余查询忽略。
 * @param      out 结果承载；成功时写入（文本成员由调用方释放）。
 * @return     支持该查询返回 true；不支持的查询返回 false（对标无效
 *             QVariant）。
 */
bool XTextControl_inputMethodQuery(const XTextControl* self, int property,
                                   int argument, XTextControlImValue* out);

/**
 * @brief      从选区创建 MIME 数据（虚入口，对标 createMimeDataFromSelection；
 *             平铺承载为选中文本 UTF-8 堆拷贝，调用方 XFree_System）。
 */
char* XTextControl_createMimeDataFromSelection(const XTextControl* self);
/**
 * @brief      能否从 MIME 数据插入（虚入口，对标 canInsertFromMimeData；
 *             平铺模型只认非空 text/plain）。
 */
bool XTextControl_canInsertFromMimeData(const XTextControl* self, const char* source);
/**
 * @brief      从 MIME 数据插入（虚入口，对标 insertFromMimeData；富文本
 *             acceptRichText 开启时尝试 HTML 子集，否则按纯文本插入）。
 */
void XTextControl_insertFromMimeData(XTextControl* self, const char* source);

/**
 * @brief      键盘焦点置入指定锚点（对标 setFocusToAnchor(cursor)）。
 * @param      position 锚点所在文档绝对位置；非锚点返回 false。
 * @return     置入成功返回 true（光标选区 = 锚点区间，焦点指示态）。
 */
bool XTextControl_setFocusToAnchor(XTextControl* self, int position);
/**
 * @brief      焦点移到下/上一个锚点（对标 setFocusToNextOrPreviousAnchor）。
 */
bool XTextControl_setFocusToNextOrPreviousAnchor(XTextControl* self, bool next);
/**
 * @brief      从 fromPos 起查找下/上一个锚点（对标 findNextPrevAnchor）。
 * @param      newStart 输出命中锚点区间起点；可为 NULL。
 * @param      newEnd 输出命中锚点区间终点；可为 NULL。
 * @return     命中返回 true。
 */
bool XTextControl_findNextPrevAnchor(const XTextControl* self, int fromPos,
                                     bool next, int* newStart, int* newEnd);

/* ========================================================================== */
/*                        信号族（对标 Q_SIGNALS，真发射）                    */
/* ========================================================================== */

void* XTextControl_textChanged_signal(XTextControl* self);
void* XTextControl_undoAvailable_signal(XTextControl* self, bool b);
void* XTextControl_redoAvailable_signal(XTextControl* self, bool b);
void* XTextControl_currentCharFormatChanged_signal(XTextControl* self, int format);
void* XTextControl_copyAvailable_signal(XTextControl* self, bool b);
void* XTextControl_selectionChanged_signal(XTextControl* self);
void* XTextControl_cursorPositionChanged_signal(XTextControl* self);
void* XTextControl_updateRequest_signal(XTextControl* self, const XRect* rect);
void* XTextControl_documentSizeChanged_signal(XTextControl* self, const XSize* size);
void* XTextControl_blockCountChanged_signal(XTextControl* self, int newBlockCount);
void* XTextControl_visibilityRequest_signal(XTextControl* self, const XRect* rect);
void* XTextControl_microFocusChanged_signal(XTextControl* self);
void* XTextControl_linkActivated_signal(XTextControl* self, const char* link);
void* XTextControl_linkHovered_signal(XTextControl* self, const char* link);
void* XTextControl_blockMarkerHovered_signal(XTextControl* self, int block);
void* XTextControl_modificationChanged_signal(XTextControl* self, bool m);

#endif /* XTEXTCONTROL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XTEXTCONTROL_H */
