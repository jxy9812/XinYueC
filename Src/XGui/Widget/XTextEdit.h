/**
 * @file       XTextEdit.h
 * @brief      XTextEdit 富文本编辑控件（对标 Qt 6.8 QTextEdit 核心公共 API）。
 * @details    继承 XAbstractScrollArea，内嵌 XPlainTextEdit 承载纯文本
 *             编辑（所见即所存，标签不展开进缓冲）；富文本渲染子集以
 *             只读预览模式承载（setHtml/显式开关进入：隐藏编辑器、壳
 *             逐块绘制 b/i/u/s、font color/size、br、p align、a href，
 *             嵌套上限一层；编辑类接口自动退出预览）。另含逐块字符
 *             格式状态、toHtml 导出、anchor 悬停/点击信号（对标 QLabel
 *             链接模式）；信号 textChanged/selectionChanged。
 * @note       **表格（B3）**：预览态按文档表格容器（XTDTable）行列聚合绘制；
 *             编辑态下光标落在表格单元格内时，Tab/Shift+Tab 走格间导航
 *             （内嵌编辑器事件过滤器 → XTextCursor NextCell/PreviousCell，
 *             落点=目标格首、边界不动）。Qt 6.8 的 QTextEdit 本身未把 Tab
 *             接格间导航（qwidgettextcontrol.cpp:339-356 的
 *             gotoNextTableCell 是死代码，Tab 走 isAcceptableInput 插入
 *             '\t'）——本层按任务书要求接线，属**有意的行为偏差**；无表格/
 *             不在格内时维持编辑器原有 Tab 行为（空消费、不插入）。
 *             **限制**：格间导航要求内嵌编辑器全文与文档纯文本逐字节一致
 *             （编辑缓冲是纯文本镜像，普通键入不刷新文档）——用户自由编辑后
 *             结构可能过期，此时 Tab 不做导航（安全回落，不按过期文档跳错格）。
 *             tabChangesFocus=true 或只读时同样不导航。
 * @note       模块总开关 XTEXTEDIT_ON。依赖 XPLAINTEXTEDIT_ON。
 * @author     XinYueC 团队
 */
#ifndef XTEXTEDIT_H
#define XTEXTEDIT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include "XGuiConfig.h"
#if XPLAINTEXTEDIT_ON
#include "XPlainTextEdit.h"
#include "XTextDocument.h"
#endif
#if XMIMEDATA_ON
#include "XMimeData.h"
#endif

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON && XTEXTEDIT_ON

XCLASS_DEFINE_BEGING(XTextEdit)
/** @brief 资源加载虚槽（对标 QTextEdit::loadResource **virtual**，
 *         qtextedit.h:145；〔2026-11-21 开放〕）。
 *  @details Qt 里它是 `QTextDocument::loadResource` 的扩展点：文档解析
 *           遇到外部资源（图片/样式表等）时回调本函数取资源；Qt 缺省
 *           实现**返回无效 QVariant**（qtextedit.cpp:1481-1487），派生
 *           控件可重实现以提供自己的资源来源。
 *           本框架基类缺省同样恒返回 NULL（等价无效 QVariant：平铺模型
 *           未建资源缓存体系，资源不参与富文本布局）。
 *           〔2026-11-21 开放〕此前本入口是普通函数、不在虚表 ⇒ 派生控件
 *           无法覆写 ⇒ 矩阵 §2 登记的「能力面缺口」。现提为虚槽，派生类
 *           在 `XVTABLE_OVERLOAD_DEFAULT(EXTextEdit_LoadResource, …)` 挂
 *           自己的实现即可；槽内要回落基类口径用
 *           `XClass_Parent(XTextEdit, EXTextEdit_LoadResource,
 *           XVariant*(*)(XTextEdit*, int, const char*))`。
 *  @note    槽号追加在父类（XAbstractScrollArea）之后、既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XTextEdit, LoadResource) = XCLASS_VTABLE_GET_SIZE(XAbstractScrollArea),
XCLASS_DEFINE_END(XTextEdit)

/** @brief 平铺字符格式位集（对标 QTextCharFormat 可承载子集的扁平化，
 *         供 setCurrentCharFormat/mergeCurrentCharFormat 使用）。 */
typedef enum XTextEditCharFormatProp
{
    XTextEditCharFormat_None      = 0x00, /**< 无属性。 */
    XTextEditCharFormat_Bold      = 0x01, /**< 粗体（对标 QFont::Bold）。 */
    XTextEditCharFormat_Italic    = 0x02, /**< 斜体（对标 QFont::StyleItalic）。 */
    XTextEditCharFormat_Underline = 0x04  /**< 下划线。 */
} XTextEditCharFormatProp;

#ifndef XVARIANT_H
/** @brief XVariant 前向声明（XVariant.h 未被引入时保证本头文件自洽）。 */
typedef struct XVariant XVariant;
#endif

typedef struct XTextEdit
{
    XAbstractScrollArea m_base; /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    XPlainTextEdit* m_editor;   /**< 内嵌多行编辑器（拥有）。 */
    XString* m_fontFamily;  /**< 当前字体族（对象拥有）。 */
    XString* m_documentTitle; /**< 文档标题兜底字段（对象拥有）。有
                                  m_textDoc 时权威是文档元信息
                                  （XTDMetaInformation_DocumentTitle）；
                                  本字段仅在无文档承载路径使用。 */
    XString* m_markdown;    /**< Markdown 原文（对象拥有；setMarkdown
                                  写入、内容被替换接口清除）。 */
    XString* m_hoverAnchor; /**< 预览态悬停链接 URL（对象拥有；NULL=无；
                                  对标 QLabel 悬停按 href 去重）。 */
    XString* m_pressedAnchor; /**< 预览态按压链接 URL（对象拥有；NULL=无；
                                  对标 QLabel 按下记录、释放同链触发）。 */
#if XTEXTDOCUMENT_ON
    XTextDocument* m_textDoc;   /**< 富文本文档。 */
    bool m_textDocOwned;        /**< 文档所有权：true=内部创建并负责释放；
                                     false=外部 setDocument 接管不释放。 */
#endif
    double m_fontPointSize; /**< 当前字号（磅；默认 10）。 */
    double m_tabStopDistance; /**< 制表位距（默认 80）。 */
    uint32_t m_textColor;   /**< 当前文字颜色（ARGB）。 */
    uint32_t m_textBackgroundColor; /**< 文本背景色（ARGB；0=默认）。 */
    int m_alignment;        /**< 缺省/回退对齐（逐行数组未设时回落；恒 1 =
                                 AlignLeft，对标 Qt 缺省 QTextBlockFormat
                                 的 AlignLeft。Qt 无"整篇对齐"粘性状态 ⇒
                                 setAlignment 只写目标行范围，不再改写本值）。 */
    int m_autoFormatting;   /**< 自动格式化位集（默认 0；位组合保守保留 int）。 */
    /* [内存治理 2026-10-11] 标志位字（对标 XObject uint32_t 位域风格）：
       5 个 bool 位（含 m_docRichSource）+ 2 个小值域模式枚举（换行模式
       0..1、单词换行策略 0..4）原分散占 6B bool + 2×4B int（含对齐洞），
       合并后 1 字。粗体不再是独立位：P0-E2 已归一到 m_fontWeight
       （setBold/isBold 是 weight 的便捷入口，currentFont() 同源）。
       [P2-24/25 2026-11-13] 原 m_centerOnScroll 位已随
       XTextEdit_setCenterOnScroll/centerOnScroll 一并删除（X 独有死状态：
       全仓 0 消费，同概念由内嵌编辑器 XPlainTextEdit_setCenterOnScroll
       承载并由其 ensureCursorVisible 消费）。 */
    uint32_t m_italic : 1;  /**< 当前斜体格式。 */
    uint32_t m_underline : 1; /**< 当前下划线格式。 */
    uint32_t m_acceptRichText : 1; /**< 接受富文本（默认 true）。 */
    uint32_t m_richPreview : 1; /**< 只读富文本预览态：true=隐藏内嵌编辑器、
                                  壳按渲染子集逐块绘制 m_textDoc（对标
                                  QTextEdit::setHtml 进入富文本呈现；
                                  编辑缓冲保持纯文本语义——所见即所存）。 */
    uint32_t m_docRichSource : 1; /**< toHtml 真源位：true=富文本文档是
                                  setHtml/setDocument 写入后**未被编辑器改动**
                                  （toHtml 直接导出文档 ⇒ setHtml→toHtml
                                  保留格式，Qt 同语义）；编辑器一旦
                                  textChanged 即清位，toHtml 回落「以编辑器
                                  纯文本重建文档」的平铺模型口径。 */
    uint32_t m_lineWrapMode : 2; /**< 换行模式（XPlainTextEditMode 0..3；默认
                                   WidgetWidth；四值与 Qt QTextEdit::LineWrapMode
                                   对齐，见 XPlainTextEdit.h 枚举注释）。 */
    uint32_t m_wordWrapMode : 3; /**< 单词换行策略（XTextControlWrap 0..4；默认 WordBoundaryOrAnywhere）。 */
    uint32_t m_textEditFlagsUnused : 22; /**< 保留位（5+2+3+22 = 32 位整字）。 */
    /* [内存治理 2026-10-11] 短整型值：字重 0..65535（默认 400）、光标宽
       小 px 值、换行列宽/像素宽。
       [B21 2026-11-20] 换行列宽/像素宽由 int16 放宽为 int32：Qt 的
       lineWrapColumnOrWidth 是 int（qtextedit.h:124），读回值须与 Qt
       同口径（不能因 int16 截断而回读不等）。布局中性——本块三字段
       合计仍为 8B（2+2+4），其后指针字段偏移不变（32/64 位同）。 */
    uint16_t m_fontWeight;  /**< 当前字重（默认 400）。 */
    uint16_t m_cursorWidth; /**< 光标宽（像素；默认 1）。 */
    int32_t m_lineWrapColumnOrWidth; /**< 换行列宽/像素宽（默认 0；对标
                                      lineWrapColumnOrWidth 属性承载）。 */
    /* [B7 选区字符格式 2026-11-18 尾部追加] 选区格式操作的撤销/重做
       记录栈（元素 XTeFmtOp*，指针经 XVector 承载、元素载荷由实现自持；
       记录 = 变更前/后的「全文档格式快照」：逐片段字符格式 + 逐块对齐）。
       **为什么不走 XTextDocument 的快照制撤销**：文档快照只回放纯文本
       （XTextDocument.c xtd_restoreSnapshot「格式不回放」）——用它撤格式
       既撤不回格式，又会抹掉文档里无关的富格式（setHtml 的粗体等）；
       故格式操作在本层记双向快照，文本/选区/光标一律不动。记录在编辑
       缓冲文本变化或文档重建时整体失效（位置空间已变）。 */
    XVector* m_fmtUndo; /**< 格式操作撤销栈（对象拥有；NULL=未初始化）。 */
    XVector* m_fmtRedo; /**< 格式操作重做栈（对象拥有；NULL=未初始化）。 */
    /* [text-align 2026-11-29 尾部追加] 编辑态**逐行对齐数组**（元素 int，
       XTextControlAlignmentFlag 位组合；0=未设 ⇒ 回落 m_alignment=Left）。
       下标 = 内嵌编辑器逻辑行号（对标 QTextBlock 索引）。Qt 的块对齐是
       逐块属性（QTextEdit::setAlignment → QTextCursor::mergeBlockFormat，
       qtextedit.cpp:750-760）⇒ 编辑态渲染不再整篇下发控制器，改由本数组
       经 XTextControl 的逐行 provider 消费（绘制/光标/命中/选区同源）。
       文本变更按行粒度差量调和（键入拆行继承原行对齐，见
       xte_lineAlignsReconcile）；预览/导出平铺重建后回灌文档块
       （xte_lineAlignsToDoc）；格式快照恢复后从文档块刷新
       （xte_lineAlignsFromDoc）。 */
    XVector* m_lineAligns; /**< 逐行对齐数组（对象拥有；NULL=未初始化）。 */
    XString* m_lineAlignText; /**< 上次调和的编辑缓冲纯文本快照（对象拥有；
                                   行粒度差量求差的基线，textChanged 更新）。 */
    /* [B21 自动项目符号 2026-11-20] 尾部追加（结构体初值铁律：init 整块
       XMemset 清零，位置初始化器禁止使用本结构）。**增量镜像对齐位**：
       true = 富文本文档与内嵌编辑缓冲**同文**且文档富结构（列表项）为
       权威 ⇒ 编辑缓冲的文本变更可按差量搬进文档（拆块继承列表标志 ⇒
       列表结构在键入过程中不丢）。
       false = 二者不同文（setHtml 的「缓冲剥标签降级」、富文本 append 等
       口径）⇒ 不得搬运，文档回落「按编辑缓冲重建」口径（既有行为）。
       仅在 autoFormatting 含 AutoBulletList 时为 true。 */
    bool m_autoBulletDocSync; /**< 增量镜像对齐位（见上）。 */
    /* [SCROLLANCHOR 2026-12-10 尾部追加] 不可见期间挂起的锚点名（对标
       QTextEditPrivate::anchorToScrollToWhenVisible，qtextedit_p.h:99；
       行为 qtextedit.cpp:2379-2382 / :1895-1898）：scrollToAnchor 在
       isVisible()==false 时**只记名不滚动**——不可见时滚动范围未建，
       立即 setValue 会被钳成 0 且显示后无补滚，整次调用丢失。show
       路径首帧消费：调 scrollToAnchor（此刻已可见，走真实滚动）后清空。
       单槽位（后调盖前调）与 Qt 同口径；文档替换/预览态切换不清本槽
       （Qt 只有两个写点：新挂起与消费），仅析构释放。 */
    XString* m_pendingAnchor; /**< 挂起锚点名（对象拥有；NULL=无）。 */
} XTextEdit;

/** @brief X文本Editclassinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XTextEdit_class_init(void);
/** @brief X文本Editinit（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 无返回值。
 */
void XTextEdit_init(XTextEdit* self, XWidget* parent, XWidgetFlags flags);
#define XTextEdit_create(parent, flags) XTextEdit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/** @brief X文本Editcreateex（对标 Qt 同名接口）。
 * @param memory XMemoryType 参数。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 返回对象指针；无效时返回 NULL。
 */
XTextEdit* XTextEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* 字符格式 */
/**
 * @brief      设置粗体格式（对标 QTextEdit::setFontWeight 的便捷入口）。
 * @details    P0-E2：粗体即字重——本函数等价 setFontWeight(bold ? 700 :
 *             400)，写 m_fontWeight；currentFont()/currentCharFormat()/
 *             isBold() 全部与 setFontWeight 同源（不再有独立的 m_bold
 *             字段）。
 *             **选区口径与 setFontWeight 同路**（B7）：有选区时只把字重
 *             合并进选区覆盖的字符（文档片段格式，Qt
 *             mergeCurrentCharFormat 选区语义），无选区时才把字重同步到
 *             内嵌编辑器字体（= 后续输入用粗体）。
 */
void XTextEdit_setBold(XTextEdit* self, bool bold);
/**
 * @brief      获取粗体格式（m_fontWeight > XFont_Medium 即粗体；
 *             与 currentFont().weight() 同源）。
 */
bool XTextEdit_isBold(const XTextEdit* self);
/**
 * @brief      设置斜体格式（宏别名 setFontItalic 走本函数）。
 * @details    B7 选区口径（Qt QTextEdit::setFontItalic →
 *             mergeCurrentCharFormat，qtextedit.cpp:917-926）：
 *             - **有选区**：斜体合并进选区覆盖的字符（文档片段格式，
 *               XTextCursor_mergeCharFormat），其余文本不变；
 *             - **无选区**：只改「当前格式」——写 m_italic 并下发内嵌
 *               编辑器字体（后续输入为斜体；整篇当前可见文本随单字体
 *               编辑器呈现，属纯文本镜像架构的既有近似）。
 */
void XTextEdit_setItalic(XTextEdit* self, bool italic);
/**
 * @brief      获取斜体格式。
 */
bool XTextEdit_isItalic(const XTextEdit* self);
/**
 * @brief      设置下划线格式（宏别名 setFontUnderline 走本函数）。
 * @details    B7 选区口径同 setItalic（Qt QTextEdit::setFontUnderline，
 *             qtextedit.cpp:904-915）：有选区只落选区字符，无选区只改
 *             当前格式并下发内嵌编辑器字体。
 */
void XTextEdit_setUnderline(XTextEdit* self, bool underline);
/**
 * @brief      获取下划线格式。
 */
bool XTextEdit_isUnderline(const XTextEdit* self);

/** @brief 查询斜体（对标 QTextEdit::fontItalic 属性 READ；宏别名复用
 *         XTextEdit_isItalic）。 */
#define XTextEdit_fontItalic(self) XTextEdit_isItalic((self))
/** @brief 设置斜体（对标 QTextEdit::setFontItalic；宏别名复用
 *         XTextEdit_setItalic——B7 起选区落选区字符、无选区落当前格式，
 *         见 setItalic 注释，P0-70）。 */
#define XTextEdit_setFontItalic(self, italic) \
    XTextEdit_setItalic((self), (italic))
/** @brief 查询下划线（对标 QTextEdit::fontUnderline 属性 READ；宏别名
 *         复用 XTextEdit_isUnderline）。 */
#define XTextEdit_fontUnderline(self) XTextEdit_isUnderline((self))
/** @brief 设置下划线（对标 QTextEdit::setFontUnderline；宏别名复用
 *         XTextEdit_setUnderline——B7 起选区落选区字符、无选区落当前
 *         格式，见 setUnderline 注释，P0-71）。 */
#define XTextEdit_setFontUnderline(self, underline) \
    XTextEdit_setUnderline((self), (underline))
/**
 * @brief      设置文字颜色（P0-24：真实下发控制器绘制；B7 选区落选区）。
 * @details    Qt 语义（qtextedit.cpp:929-953）：`setTextColor` 走
 *             mergeCurrentCharFormat(fmt.setForeground(...)) —— 有选区只
 *             改选区字符前景，无选区只改当前格式。
 *             本库两分支：
 *             - 有选区：前景合并进选区片段格式（富文本预览/导出按
 *               XTDFragment.fmt.fgColor 消费，Qt 同源可见）；
 *             - 无选区：写 m_textColor 并下发内嵌编辑器控制器的正文色覆盖
 *               （draw 的正文/组合下划线/光标取该色）；0 清除覆盖回落
 *               调色板 Text 角色。
 *             选区前景与超链接色是语义色（HighlightedText/Link），不随
 *             控制器覆盖；富文本预览的字色来自片段格式，与控制器的
 *             覆盖互不影响（P0-24 台账口径）。
 */
void XTextEdit_setTextColor(XTextEdit* self, uint32_t color);
/**
 * @brief      获取文字颜色。
 */
uint32_t XTextEdit_textColor(const XTextEdit* self);
/**
 * @brief      设置对齐方式（B7：块级属性，落选区覆盖的块/当前块）。
 * @details    数值口径同 Qt::Alignment（AlignLeft=1 / AlignRight=2 /
 *             AlignHCenter=4 / AlignJustify=8）。Qt 6.8 语义
 *             （qtextedit.cpp:750-760）：QTextEdit::setAlignment 构造
 *             QTextBlockFormat 后 `cursor.mergeBlockFormat(fmt)`——有选区
 *             时作用于**选区覆盖的全部块**、无选区只作用于光标所在块；
 *             **只改对齐、保留缩进/标题级**（merge 而非替换）。本机 Qt
 *             6.8.0 offscreen 探针：四块 "aa/bb/cc/dd" 选 pos 0..6 设
 *             AlignHCenter ⇒ 块 0/1/2 变 4、块 3 保持 1，一步撤销复原。
 *             - 选区块范围：按块号 [blocksFind(start), blocksFind(end)] 逐块
 *               `XTextDocument_setBlockFormatRange(对齐, 保留 indent/heading)`
 *               ——**块外不变**（旧实现写整篇全部块，B7 按 Qt 收窄）；
 *             - 无选区：当前块（Qt 光标块口径）；
 *             - **编辑态逐行兑现**（text-align，2026-11-29）：Qt 的块对齐
 *               在可见编辑面上逐段生效。本控件把目标行范围写入壳侧逐行
 *               对齐数组（`m_lineAligns`，下标=内嵌编辑器逻辑行号），经
 *               `XTextControl_setLineAlignmentProvider` 由控制器的绘制/
 *               光标/命中/选区几何按 row->line 消费——**不再整篇下发**
 *               `XTextControl_setAlignment`（整篇近似已删除），块外行保持
 *               原对齐（默认 Left=1）；
 *             - 预览态逐块按文档块对齐绘制（文档为 Qt 语义真值）；两者在
 *               `xte_syncDocFromEditor` 平铺重建时由逐行数组回灌文档块，
 *               保证导出/预览保留逐行对齐。
 *             选区覆盖块全部同值时不入撤销记录（沿用
 *             XTextDocument_setBlockFormatRange 的既有同值早退；Qt 6.8
 *             探针实测同值仍入一步撤销——本条按框架既有语义、登记为子集
 *             差异）。
 */
void XTextEdit_setAlignment(XTextEdit* self, int alignment);
/**
 * @brief      获取对齐方式（对标 QTextEdit::alignment，qtextedit.cpp:766-770
 *             = `textCursor().blockFormat().alignment()`）。
 * @details    **光标所在行（块）口径**：取内嵌编辑器光标所在逻辑行的对齐
 *             （壳侧逐行数组；文档已同步/预览态时回落文档块对齐），空文档
 *             或该行未设时回落 m_alignment（缺省 1 = AlignLeft，与 Qt 缺省
 *             QTextBlockFormat 的 AlignLeft 同值）。不再返回"最后一次
 *             setAlignment 的整篇值"。
 */
int XTextEdit_alignment(const XTextEdit* self);

/* 撤销 / 重做 */
/** @brief 撤销上一次编辑（对标 QTextEdit::undo）。
 * @details 两栈按时间序：**选区格式操作**（B7 起）记在本控件的格式
 *          撤销栈——有记录时先撤销格式（一步一条、文本/选区/光标不动）；
 *          无格式记录时委托内嵌编辑器的文本快照栈。
 *          编辑缓冲文本一变，格式记录即失效（位置空间已变）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_undo(XTextEdit* self);
/** @brief 重做上一次被撤销的编辑（对标 QTextEdit::redo）。
 * @details 与 undo 对称：先重做格式操作，再委托内嵌编辑器文本栈。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_redo(XTextEdit* self);
/** @brief 查询当前是否可撤销（对标 QTextEdit::canUndo；与
 *         undoAvailable 信号同源的直接查询接口）。
 * @param self 目标控件指针。
 * @return 格式撤销栈或文本快照栈非空返回 true，否则返回 false。
 */
bool XTextEdit_canUndo(const XTextEdit* self);
/** @brief 查询当前是否可重做（对标 QTextEdit::canRedo；与
 *         redoAvailable 信号同源的直接查询接口）。
 * @param self 目标控件指针。
 * @return 格式重做栈或文本快照栈非空返回 true，否则返回 false。
 */
bool XTextEdit_canRedo(const XTextEdit* self);

/* HTML */
/**
 * @brief      设置 HTML 内容（渲染子集解析；编辑缓冲同步剥离文本）。
 * @details    渲染子集（b/i/u/s、font color/size、br、p align、a href，
 *             嵌套上限一层）解析写入富文本文档（toHtml 导出与只读预览
 *             的真源）；编辑缓冲同步剥离标签后的纯文本（标签不展开进
 *             缓冲——所见即所存，对标 QPlainTextEdit 无 setHtml 的纯
 *             文本语义）。剥离缓冲按 strlen(html) 动态分配，超长 HTML
 *             不再静默截断（P0-E1）；分配失败显式记日志且不动编辑缓冲。
 *             富文本视觉呈现不在此切换：经
 *             XTextEdit_setRichPreview(true) 显式进入只读预览（保持
 *             编辑态下 toHtml 以编辑器为文本源的既有语义）。
 */
void XTextEdit_setHtml(XTextEdit* self, const char* html);
/**
 * @brief      导出 HTML 文本（含实体转义；对标 toHtml）。
 */
char* XTextEdit_toHtml(const XTextEdit* self);

/** @brief 设置只读富文本预览开关（渲染子集的显式呈现入口）。
 * @details on=true：隐藏内嵌编辑器，壳按渲染子集逐块绘制当前富文本文
 *          档（锚点悬停高亮、手型光标、点击发射链接信号）；on=false：
 *          回到纯文本编辑态（编辑器恢复显示）。编辑类接口（输入/粘贴/
 *          撤销等）与 setPlainText/setText 纯文本分支自动退出预览。
 * @param self 目标控件指针；NULL 无操作。
 * @param on true 进入预览；false 退出预览。
 * @return 无返回值。
 */
void XTextEdit_setRichPreview(XTextEdit* self, bool on);

/** @brief 查询只读富文本预览态。
 * @param self 目标控件指针；NULL 返回 false。
 * @return 预览态返回 true。
 */
bool XTextEdit_isRichPreview(const XTextEdit* self);

/* 纯文本 / setText */
/** @brief 导出纯文本（对标 QTextEdit::toPlainText；去除全部标记）。
 * @param self 目标控件指针。
 * @return 返回新建 XString*（UTF-8 内容；self 无效时为空串对象）；
 *         内存分配失败返回 NULL。调用方负责用 XClassDelete 释放。
 */
XString* XTextEdit_toPlainText(const XTextEdit* self);
/** @brief 设置文本内容（对标 QTextEdit::setText；HTML/纯文本自动探测）。
 * @details 采用 Qt::mightBeRichText 子集启发式：跳过前导空白后，若首个
 *          '<'（且位于首个换行之前）到其匹配 '>' 之间构成标签状构造
 *          （'!'/'?' 开头，或可选 '/' 后跟至少一个字母/数字），判定为
 *          富文本并走 XTextEdit_setHtml 语义；否则按纯文本写入内嵌
 *          编辑器并同步富文本文档，同时复位粗体/斜体/下划线为默认
 *          （与 setHtml 解析后无开放标签的语义一致）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；可为 HTML 片段；NULL 忽略。
 * @return 无返回值。
 */
void XTextEdit_setText(XTextEdit* self, const char* text);

/* ==================== 信号 ==================== */

/**
 * @brief      文本变化信号（真发射）。
 */
void* XTextEdit_textChanged_signal(XTextEdit* self);

/** @brief currentCharFormatChanged(const XTextCharFormat&) 信号
 *         （对标 QTextEdit::currentCharFormatChanged；光标格式变化时触发）。
 * @details 载荷 = 壳的当前格式（字体族/字号/字重/斜体/下划线/前景/背景
 *          构造的栈上 XTextCharFormat），以**借用指针**进参数表
 *          （`XVar(const XTextCharFormat*, …)`，同 XScreen* / XWidget*
 *          指针载荷先例）；直接连接槽在发射返回前读取，Qt 侧同为 const
 *          引用借出。零参数连接的既有接线不受影响（XVarList 多出的参数
 *          槽不读即可）。 */
void* XTextEdit_currentCharFormatChanged_signal(XTextEdit* self);

/** @brief linkHovered(const char*) 信号（对标 QLabel::linkHovered）。
 * @details 载荷：悬停链接 URL（XString* 堆拷贝随参数表释放；离开链接
 *          时为空串）。真实发射点：只读富文本预览态下鼠标移入/切换/
 *          离开链接（URL 去重变化）时，由壳鼠标移动处理发射，同时驱动
 *          悬停高亮重绘与手型光标（对标 QLabel 悬停链路）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      url 悬停链接 URL（UTF-8）；可为 NULL，视为空串。
 * @return     不透明的 linkHovered 信号标识；不得解引用/释放。
 */
void* XTextEdit_linkHovered_signal(XTextEdit* self, const char* url);

/** @brief linkActivated(const char*) 信号（对标 QLabel::linkActivated）。
 * @details 载荷：激活链接 URL（XString* 堆拷贝随参数表释放）。真实发射
 *          点：只读富文本预览态下鼠标按下与释放命中同一链接时发射
 *          （对标 QLabel 按下记录+释放同链激活模式）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      url 激活链接 URL（UTF-8）；可为 NULL，视为空串。
 * @return     不透明的 linkActivated 信号标识；不得解引用/释放。
 */
void* XTextEdit_linkActivated_signal(XTextEdit* self, const char* url);

#ifdef __cplusplus
}
#endif

/** @brief X文本EditcopyAvailable 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_copyAvailable_signal(XTextEdit* self);
/** @brief X文本Editcursor位置变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_cursorPositionChanged_signal(XTextEdit* self);
/** @brief X文本Editmodification变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_modificationChanged_signal(XTextEdit* self);
/** @brief X文本EditredoAvailable 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_redoAvailable_signal(XTextEdit* self);
/** @brief X文本Editselection变更 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_selectionChanged_signal(XTextEdit* self);
/** @brief X文本EditundoAvailable 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTextEdit_undoAvailable_signal(XTextEdit* self);
/** @brief X文本Editappend（对标 Qt 同名接口）。
 * @details Qt::AutoText 探测（与 setText 同一公共启发式
 *          XTextDocument_mightBeRichText，P0-E3）：富文本分支把内容**追加
 *          到文档尾**（XTextDocument_appendHtml，不清空既有块），编辑缓冲
 *          同步追加剥离标签后的纯文本，随后置 m_docRichSource（与 setHtml
 *          口径一致）；纯文本分支走 appendPlainText（文末新起一段）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；可为 HTML 片段。
 * @return 无返回值。
 */
void XTextEdit_append(XTextEdit* self, const char* text);
/** @brief X文本Editcopy（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_copy(XTextEdit* self);
/** @brief X文本Editcut（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_cut(XTextEdit* self);
/** @brief 粘贴（对标 QTextEdit::paste；qtextedit.cpp:1038-1042 →
 *         QWidgetTextControl::paste，qwidgettextcontrol.cpp:949-954）。
 * @details 取 XGuiApplication_clipboard() 的 mimeData 后走
 *          insertFromMimeData（HTML 视图落富文本）；无 MIME（剪贴板/
 *          应用子系统裁剪或应用未创建）回落内嵌编辑器纯文本通道。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_paste(XTextEdit* self);
/** @brief X文本Editclear（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_clear(XTextEdit* self);
/** @brief X文本EditselectAll（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_selectAll(XTextEdit* self);
/** @brief X文本Editcan粘贴（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_canPaste(XTextEdit* self);
/** @brief X文本EditsetAcceptRich文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param accept bool 参数。
 * @return 无返回值。
 */
void XTextEdit_setAcceptRichText(XTextEdit* self, bool accept);
/** @brief X文本EditacceptRich文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_acceptRichText(const XTextEdit* self);

#if XMIMEDATA_ON
/**
 * @brief      由当前选区构造剪贴板 MIME 数据（对标 QTextEdit::
 *             createMimeDataFromSelection；qtextedit.cpp:2181-2185）。
 * @details    Qt 经 QWidgetTextControl::createMimeDataFromSelection 生成
 *             QTextEditMimeData（纯文本 + HTML 两个视图）；本库平铺模型
 *             只取选区纯文本，写入 XMimeData 的 text/plain 视图。
 *             无选区时返回**空** XMimeData（Qt 的空 fragment 同形）。
 * @param      self 目标控件；NULL 返回 NULL。
 * @return     新建 XMimeData（调用方以 XClassDelete 释放）；失败 NULL。
 */
XMimeData* XTextEdit_createMimeDataFromSelection(const XTextEdit* self);
/**
 * @brief      判断 MIME 数据可否插入（对标 QTextEdit::canInsertFromMimeData；
 *             qwidgettextcontrol.cpp:2700-2710）。
 * @details    acceptRichText=true：(hasText 且文本非空) || hasHtml ||
 *             application/x-qrichtext || application/x-qt-richtext；
 *             acceptRichText=false：仅 hasText 且文本非空。
 *             **只读不参与判定**（Qt 同：canInsert 不看交互标志，
 *             insertFromMimeData 才拦只读）。
 * @param      self 目标控件；NULL 返回 false。
 * @param      source 待插入数据；NULL 返回 false。
 * @return     可插入返回 true。
 */
bool XTextEdit_canInsertFromMimeData(const XTextEdit* self,
                                     const XMimeData* source);
/**
 * @brief      把 MIME 数据插入当前光标处（对标 QTextEdit::insertFromMimeData；
 *             qwidgettextcontrol.cpp:2712-2751）。
 * @details    只读或无数据时无操作；acceptRichText 且带 HTML 时按 HTML
 *             片段插入（XTextEdit_insertHtml 同语义：解析为富文本片段
 *             在光标位落格式），否则插入纯文本。
 *             Qt 还优先 text/markdown —— 本库 XMimeData 无 markdown 视图
 *             （Markdown 解析器已建于 Text/XMarkdownParser，缺的是 MIME
 *             侧 markdown 视图；该分支仍 absent，按纯文本回落）。
 * @param      self 目标控件；NULL 无操作。
 * @param      source 待插入数据；NULL 无操作。
 * @return     无返回值。
 */
void XTextEdit_insertFromMimeData(XTextEdit* self, const XMimeData* source);
#endif /* XMIMEDATA_ON */
/** @brief X文本Editset文本背景颜色（对标 Qt 同名接口；P0-25 真实下发，
 *         B7 选区落选区）。
 * @details Qt 语义（qtextedit.cpp:943-953）：setTextBackgroundColor 走
 *          mergeCurrentCharFormat(fmt.setBackground(...))。本库：
 *          - **有选区**：底色合并进选区片段格式（富文本预览/导出按片段
 *            bgColor 铺底）；
 *          - **无选区**：非 0 色下发控制器作为整篇文本底色覆盖——每可视
 *            行文字带（行宽 × 行高）铺底后再画选区/文字。叠加顺序 =
 *            控件背景（壳负责）→ 文本底色 → 选区/额外选择集高亮 → 文字；
 *            与 setBackgroundVisible（编辑器底色开关，壳负责）互不覆盖。
 *            0 = 无文本底色（选区路径写显式 0 色 = 清除该段底色）。
 * @param self 目标控件指针。
 * @param color ARGB 颜色值。
 * @return 无返回值。
 */
void XTextEdit_setTextBackgroundColor(XTextEdit* self, uint32_t color);
/** @brief X文本Edittext背景颜色（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应值。
 */
uint32_t XTextEdit_textBackgroundColor(const XTextEdit* self);
/** @brief X文本Editset字体Family（对标 Qt 同名接口；P0-22 真实下发，
 *         B7 选区落选区）。
 * @details Qt 语义（qtextedit.cpp:860-873）：setFontFamily 走
 *          mergeCurrentCharFormat(fmt.setFontFamily(...))；空选区分支只写
 *          光标 currentCharFormat（qtextcursor.cpp:1917-1929）＝后续输入
 *          格式，**既有字符一字不动**。本库：
 *          - **有选区**：族名合并进选区覆盖字符的片段格式，其余文本不变
 *            （Qt 只改被选字符；本库编辑态可见文本由内嵌编辑器单字体
 *            呈现，选区格式在富文本预览/导出兑现）；
 *          - **无选区**：族名只写入 m_fontFamily（currentFont()/
 *            currentCharFormat()/currentCharFormatChanged 载荷同源）＝
 *            后续输入用新族；**不下发内嵌编辑器字体** ⇒ 既有可见文本的
 *            字族不变（已在文本上的整篇改族是 Qt 不做的事）。空文档例外：
 *            没有既有可见文本可破坏，族名同拍下发编辑器字体，兑现「后续
 *            键入即按新族渲染」（单字体编辑器的近似）。
 *          - 族名 NULL/空串按「回落当前字体」处理（两分支都不改；Qt 传空
 *            QString 会落空族名，本库按既有口径显式登记为子集边界）。
 * @param self 目标控件指针。
 * @param family 字体族。
 * @return 无返回值。
 */
void XTextEdit_setFontFamily(XTextEdit* self, const char* family);
/** @brief X文本EditfontFamily（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回 UTF-8 文本；无效时返回空串。
 */
const char* XTextEdit_fontFamily(const XTextEdit* self);
/** @brief X文本Editset字体Weight（对标 Qt 同名接口；P0-23/P0-E2 真实下发，
 *         B7 选区落选区）。
 * @details Qt 语义（qtextedit.cpp:891-902）：setFontWeight 走
 *          mergeCurrentCharFormat(fmt.setFontWeight(w))。本库：有选区只把
 *          字重合并进选区字符片段格式；无选区写 m_fontWeight（>0 才生效）
 *          并下发内嵌编辑器字体。setBold/isBold/currentFont()/
 *          currentCharFormat() 与本接口同源。
 * @param self 目标控件指针。
 * @param weight 字重（QFont::Weight 数值，如 400 Normal / 700 Bold）。
 * @return 无返回值。
 */
void XTextEdit_setFontWeight(XTextEdit* self, int weight);
/** @brief X文本EditfontWeight（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_fontWeight(const XTextEdit* self);
/** @brief X文本Editset字体Point尺寸（对标 QTextEdit::setFontPointSize；
 *         B7 选区落选区）。
 * @details Qt 语义（qtextedit.cpp:875-881）：走
 *          mergeCurrentCharFormat(fmt.setFontPointSize(s))；空选区分支只写
 *          光标 currentCharFormat（qtextcursor.cpp:1917-1929）＝后续输入
 *          格式，**既有字符的字号不动**。本库：
 *          - **有选区**：字号合并进选区字符片段格式（预览渲染按片段
 *            像素字号重算行高，导出同源），其余文本字号不变；
 *          - **无选区**：只改当前插入格式 m_fontPointSize（currentFont()/
 *            currentCharFormat()/信号载荷同源）＝后续输入用新字号；
 *            **不下发内嵌编辑器字体** ⇒ 既有文本的片段字号与可见字号不变
 *            （单字体镜像编辑器会把整篇改字号，Qt 不做）。空文档例外同
 *            setFontFamily（没有既有文本，下发编辑字体兑现后续键入渲染）。
 *            zoomIn/zoomOut 是 Qt zoomInF 的整篇基础字号缩放，仍按绝对
 *            磅值同步编辑器字体。
 *          - size <= 0 忽略（Qt 文档注：非正值行为未定义）。
 * @param self 目标控件指针。
 * @param size 字号（磅）。
 * @return 无返回值。
 */
void XTextEdit_setFontPointSize(XTextEdit* self, double size);
/** @brief X文本EditfontPoint尺寸（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应值。
 */
double XTextEdit_fontPointSize(const XTextEdit* self);
/** @brief X文本Editset当前字体（对标 QTextEdit::setCurrentFont 的族名子集）。
 * @details Qt 的 setCurrentFont(const QFont&) 会整体设置族/字号/字重/斜体/
 *          下划线（qtextedit.cpp:955-961）；本库签名只承载族名 ⇒ 等价
 *          setFontFamily（有选区落选区；无选区只改当前插入格式，既有
 *          可见文本不变，见 setFontFamily）。字号/字重等仍走各自 setter。
 * @param self 目标控件指针。
 * @param family 字体族。
 * @return 无返回值。
 */
void XTextEdit_setCurrentFont(XTextEdit* self, const char* family);
/** @brief 查询当前字体（对标 QTextEdit::currentFont 属性 READ）。
 * @param self 目标控件指针。
 * @return 以值返回当前字体属性（族/字重/字号/斜体/下划线）组合的
 *         XFont；self 为空返回默认构造字体。
 * @note Qt 返回光标处字符格式的字体；本库为整篇单格式（纯文本模型），
 *       即当前字体属性的组合值。字重即 m_fontWeight（setBold 归一到
 *       weight，P0-E2）；返回对象所有权归调用方，使用完毕必须
 *       XClassDeinit。
 */
XFont XTextEdit_currentFont(const XTextEdit* self);
/** @brief X文本EditzoomIn（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param range 范围值。
 * @return 无返回值。
 */
void XTextEdit_zoomIn(XTextEdit* self, int range);
/** @brief X文本EditzoomOut（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param range 范围值。
 * @return 无返回值。
 */
void XTextEdit_zoomOut(XTextEdit* self, int range);
/** @brief X文本Editset页签StopDistance（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param distance double 参数。
 * @return 无返回值。
 */
void XTextEdit_setTabStopDistance(XTextEdit* self, double distance);
/** @brief X文本EdittabStopDistance（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应值。
 */
double XTextEdit_tabStopDistance(const XTextEdit* self);
/** @brief 自动格式化位集（对标 QTextEdit::AutoFormatting，qtextedit.h:62-67）。
 * @details Qt 6.8 的 AutoFormattingFlag **只有三项**（qtextedit.h:62-67）：
 *          AutoNone = 0、AutoBulletList = 0x00000001、AutoAll = 0xffffffff
 *          （AutoTextReplacement / AutoBlockReplacement 在 Qt 6 已删）。
 *          本枚举与 Qt **逐项 1:1**（含 AutoNone = 0）：缺省 0 即 AutoNone。 */
typedef enum XTextEditAutoFormatting
{
    XTextEditAutoFormatting_AutoNone       = 0x00000000, /**< 无自动格式化（Qt AutoNone = 0）。 */
    XTextEditAutoFormatting_AutoBulletList = 0x00000001, /**< 自动项目符号列表。 */
    XTextEditAutoFormatting_AutoAll       = 0xffffffff  /**< 全部（Qt 6.8 仅 AutoBulletList 一项可实现）。 */
} XTextEditAutoFormatting;
/** @brief X文本Editset自动Formatting（对标 Qt 同名接口）。
 * @details **消费点**（B21）：开启 AutoBulletList 后，回车/键入按 Qt 6.8
 *          规则在**富文本文档**里维护列表结构：
 *          ① 块首键入 '-' 或 '*' ⇒ 建列表项（qtextedit.cpp:1390-1405
 *             `createAutoBulletList`：ListDisc、列表缩进=块缩进+1、块自身
 *             缩进归零；键入的字符被吞掉不进正文）；
 *          ② 列表项内回车 ⇒ 续行（下一块继承列表格式）；
 *          ③ **空**列表项回车 ⇒ 结束列表（该块退回普通段落，且**不插入
 *             新块**——qwidgettextcontrol.cpp:3194-3241 insertParagraphSeparator
 *             「空块复位块格式，格式变化则不插新块」）。
 *          列表状态落在富文本文档的块列表属性（XTextDocument 的
 *          isListItem/listStyle/indentLevel），由既有渲染层画标记、
 *          toHtml 导出 `<ul>/<ol>/<li>`——**不新造列表体系**。
 * @note  **本 setter 是纯位写，不改写富文本文档**（对齐 Qt 6.8
 *          qtextedit.cpp:2326-2331 `d->autoFormatting = features;`）：
 *          开关本身既不重建文档也不清 m_docRichSource。
 * @note  **生效前提**：自动项目符号的列表状态落在**富文本文档**的块属性
 *          上，而编辑缓冲是纯文本子控件 ⇒ 只有「文档与编辑缓冲同文」
 *          时编辑缓冲的块坐标才与文档块坐标一一对应，特性才生效。
 *          不同文时（如 setHtml 的「剥标签降级」缓冲与文档正文不同文）
 *          本特性**整体停用**（键入的 '-' 照常进正文，不被吞掉），
 *          文档富结构原样保留；待文档按既有口径与缓冲对齐后特性自动恢复。
 * @param self 目标控件指针。
 * @param features int 参数（XTextEditAutoFormatting 位集）。
 * @return 无返回值。
 */
void XTextEdit_setAutoFormatting(XTextEdit* self, int features);
/** @brief X文本EditautoFormatting（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_autoFormatting(const XTextEdit* self);
/** @brief X文本Editset页签Changes焦点（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param b bool 参数。
 * @return 无返回值。
 */
void XTextEdit_setTabChangesFocus(XTextEdit* self, bool b);
/** @brief X文本EdittabChanges焦点（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_tabChangesFocus(const XTextEdit* self);
/** @brief 设置文档标题（对标 QTextEdit::setDocumentTitle；qtextedit.h:111-112
 *         inline 写 document()->setMetaInformation(DocumentTitle, title)）。
 * @details 标题是**文档元信息**：本接口写 m_textDoc 的
 *          XTDMetaInformation_DocumentTitle（XTextDocument.h:951）。
 *          无文档承载（XTEXTDOCUMENT_ON=0）时写壳字段兜底。
 * @param self 目标控件指针。
 * @param title 标题文本（UTF-8；NULL 等同空串）。
 * @return 无返回值。
 */
void XTextEdit_setDocumentTitle(XTextEdit* self, const char* title);
/** @brief 读取文档标题（对标 QTextEdit::documentTitle；qtextedit.h:113-114
 *         inline 读 document()->metaInformation(DocumentTitle)）。
 * @details setHtml 的 `<title>` 解析结果因此对该 API 可见。
 * @param self 目标控件指针。
 * @return 借用 UTF-8 文本；永不 NULL（无标题/无效时返回空串）。
 */
const char* XTextEdit_documentTitle(const XTextEdit* self);
/** @brief 启用/禁用撤销重做（对标 QTextEdit::setUndoRedoEnabled；
 *         qtextedit.h:118-119 inline 委托 document()->setUndoRedoEnabled）。
 * @details 文档为权威；maximumBlockCount>0 期间 set(true) 被文档拒绝
 *          （XTextDocument.c:3007-3015），内嵌编辑器镜像生效值。
 * @param self 目标控件指针。
 * @param enable bool 开关：true 启用。
 * @return 无返回值。
 */
void XTextEdit_setUndoRedoEnabled(XTextEdit* self, bool enable);
/** @brief 查询撤销重做是否启用（对标 QTextEdit::isUndoRedoEnabled；
 *         qtextedit.h:116-117 inline 读 document()->isUndoRedoEnabled()）。
 * @param self 目标控件指针。
 * @return 文档启用撤销重做返回 true。
 */
bool XTextEdit_isUndoRedoEnabled(const XTextEdit* self);
/** @brief X文本Editset行换行模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param mode bool 模式开关。
 * @return 无返回值。
 */
void XTextEdit_setLineWrapMode(XTextEdit* self, int mode);
/** @brief X文本Editline换行模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_lineWrapMode(const XTextEdit* self);
/** @brief X文本Editset单词换行模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param policy 策略枚举。
 * @return 无返回值。
 */
void XTextEdit_setWordWrapMode(XTextEdit* self, int policy);
/** @brief X文本Editword换行模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_wordWrapMode(const XTextEdit* self);
/** @brief X文本EditsetReadOnly（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param ro bool 参数。
 * @return 无返回值。
 */
void XTextEdit_setReadOnly(XTextEdit* self, bool ro);
/** @brief X文本EditisReadOnly（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_isReadOnly(const XTextEdit* self);
/** @brief X文本Editset占位文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本。
 * @return 无返回值。
 */
void XTextEdit_setPlaceholderText(XTextEdit* self, const char* text);
/** @brief X文本Editplaceholder文本（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回 UTF-8 文本；无效时返回空串。
 */
const char* XTextEdit_placeholderText(const XTextEdit* self);
/** @brief X文本Editensure光标可见（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XTextEdit_ensureCursorVisible(XTextEdit* self);
/* 【P2-24/25 删除 2026-11-13】原 XTextEdit_setCenterOnScroll /
 * XTextEdit_centerOnScroll 已删除：两者只读写壳上 m_centerOnScroll 位，
 * 全仓 0 消费（死状态）；Qt 的 centerOnScroll 概念由内嵌编辑器
 * XPlainTextEdit_setCenterOnScroll 承载（其 ensureCursorVisible 分支
 * 消费），调用点已迁内嵌编辑器同名口。 */

/**
 * @brief      设置额外选择集（对标 QTextEdit::setExtraSelections 的平铺承载）。
 * @details    与 XPlainTextEdit_setExtraSelections 同一套 (行, 列, 长度,
 *             颜色) 承载，委托内嵌编辑器换算为文档绝对区间写入（拷贝
 *             语义）并请求重绘；高亮由控制器 XTextControl_draw 渲染。
 * @param      self 目标控件指针；NULL 无操作。
 * @param      selections 条目数组；NULL 视为清空。
 * @param      count 条目数；负值按 0 处理。
 * @return     无返回值。
 */
void XTextEdit_setExtraSelections(XTextEdit* self,
                                  const XPlainTextEditExtraSelection* selections,
                                  int count);

/**
 * @brief      读取额外选择集（对标 QTextEdit::extraSelections 的平铺承载）。
 * @details    读内嵌编辑器额外选择集并换算为 (行, 列, 长度) 承载输出。
 * @param      self 目标控件指针；NULL 时返回 0 且 *selections 置 NULL。
 * @param      selections 输出借用数组首地址；可为 NULL（只要条目数）。
 * @return     条目数（无额外选择时为 0）。
 */
int XTextEdit_extraSelections(const XTextEdit* self,
                              const XPlainTextEditExtraSelection** selections);
/** @brief X文本Editset背景可见（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param visible bool：true 可见。
 * @return 无返回值。
 */
void XTextEdit_setBackgroundVisible(XTextEdit* self, bool visible);
/** @brief X文本Editbackground可见（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_backgroundVisible(const XTextEdit* self);
/**
 * @brief      返回文本光标（对标 QTextEdit::textCursor 的平铺行列承载）。
 * @details    内嵌编辑器光标绝对位置换算为 XPoint 承载：x = 行号（0 起），
 *             y = 列（行内 UTF-8 字节偏移）；与 setTextCursor(line, col)
 *             同源，是光标行列的唯一查询入口（Qt 6.8 的 QTextEdit 也无
 *             textCursorLine/textCursorColumn）。
 * @param      self 目标控件指针；NULL 时返回 {0,0}。
 * @return     光标位置承载（x = 行，y = 列）。
 */
XPoint XTextEdit_textCursor(const XTextEdit* self);
/** @brief X文本Editset光标宽（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param width 宽（像素）。
 * @return 无返回值。
 */
void XTextEdit_setCursorWidth(XTextEdit* self, int width);
/** @brief X文本Editcursor宽（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_cursorWidth(const XTextEdit* self);
/** @brief 从当前光标处查找文本（对标 QTextEdit::find）。
 * @details 委托内嵌编辑器 XPlainTextEdit_find：按 UTF-8 字节偏移逐行
 *          匹配；flags 数值与 QTextDocument::FindFlag 逐位一致，控制器
 *          三种标志（FindBackward=1 / FindCaseSensitively=2 /
 *          FindWholeWords=4）都消费。
 *          命中后将内嵌编辑器光标置于命中处并请求重绘（向前查找光标
 *          落在命中结束处，向后查找落在命中起始处，便于连续查找），
 *          同时刷新外层控件；未命中保持原位。
 * @param self 目标控件指针；NULL 或内嵌编辑器缺失时返回 false。
 * @param exp UTF-8 查找串；NULL 或空串返回 false。
 * @param flags XTextDocument::FindFlag 位组合（默认 0 = 向前、
 *        不区分大小写、非整词）。
 * @return 命中返回 true；未命中返回 false。
 */
bool XTextEdit_find(XTextEdit* self, const char* exp, int flags);

/** @brief 从当前光标处按正则查找（对标 QTextEdit::find(
 *        const QRegularExpression&, FindFlags)，qtextedit.h:132）。
 * @details 委托内嵌编辑器 XPlainTextEdit_findRegex → 控制器
 *          XTextControl_findRegex：pattern 为 UTF-8 正则；flags 三标志
 *          同布尔 find；大小写由 flags 覆盖 pattern 自带选项（Qt 6.8.3
 *          qtextdocument.cpp:1521-1525）。命中后选区即命中串并刷新
 *          外层控件；非法 pattern 恒不命中。
 * @param self 目标控件指针；NULL 或内嵌编辑器缺失时返回 false。
 * @param pattern UTF-8 正则；NULL/空串返回 false。
 * @param flags XTextDocument::FindFlag 位组合。
 * @return 命中返回 true；未命中返回 false。
 */
bool XTextEdit_findRegex(XTextEdit* self, const char* pattern, int flags);

/* ==================== 光标几何与查找（对标 QPlainTextEdit 同组 API） ==== */

/** @brief 查询当前光标竖线矩形（对标 QTextEdit::cursorRect 的行列简化）。
 * @details 委托内嵌编辑器 XPlainTextEdit_cursorRect，与其 paintEvent
 *          自绘同一套度量口径：行高 16px、行左留白 2px；X 方向按控件
 *          字体测量光标前列宽（XPainter_textWidthRange，UTF-8 字节偏移
 *          口径），Y 方向随内嵌编辑器垂直滚动条取值偏移。内嵌编辑器
 *          常驻 (0,0) 并铺满本控件，故返回矩形可直接作为本控件局部
 *          坐标使用。
 * @param self 目标控件指针；NULL 或内嵌编辑器缺失时返回零矩形。
 * @return 光标矩形（宽度取内嵌编辑器 cursorWidth 设定值，高度为一行
 *         行高）。
 */
XRect XTextEdit_cursorRect(const XTextEdit* self);

/** @brief 指定 (行, 列) 的光标矩形（对标 QTextEdit::cursorRect(const QTextCursor&)）。
 * @details 委托内嵌编辑器 XPlainTextEdit_cursorRectAt：QTextCursor 在本库
 *          窄化为 (可视行, 行内 UTF-8 字节列)，由编辑器做字体同步、
 *          (行,列)->绝对位置换算与视口平移（行左留白 2px、扣水平/垂直
 *          滚动），与本层 XTextEdit_cursorRect 同一套度量口径。不取当前
 *          光标位置，NULL/越界返回零矩形；内嵌编辑器常驻 (0,0) 铺满本
 *          控件，返回矩形直接作为本控件局部坐标使用。
 * @param self 目标控件指针；NULL 或内嵌编辑器缺失时返回零矩形。
 * @param line 可视行号（0 起）；负数或超出可视行数返回零矩形。
 * @param col 行内 UTF-8 字节列（越界由编辑器/控制器钳位）；负数返回零矩形。
 * @return 控件局部坐标的光标矩形。
 */
XRect XTextEdit_cursorRectAt(const XTextEdit* self, int line, int col);

/** @brief 返回坐标 pos 处的超链接锚点（对标 QTextEdit::anchorAt）。
 * @details 以富文本文档片段的 anchorHref 为承载，与只读预览绘制路径
 *          （VX_textEdit_paintEvent 经 xte_walkRich）同一套逐块几何
 *          命中：块高随片段字体度量、块宽实测、按块对齐定位起笔 X；
 *          命中返回片段 href 拷贝，未命中返回 0 长度字符串对象。
 * @note       非预览态文档按纯文本口径承载（无锚点片段），同样返回
 *             0 长度字符串。
 * @param self 目标控件指针；可为 NULL。
 * @param pos 控件局部坐标点；可为 NULL。
 * @return 堆上新建的 XString*（锚点 href 或空串），调用方以
 *         XClassDelete 释放；内存分配失败返回 NULL。
 */
XString* XTextEdit_anchorAt(const XTextEdit* self, const XPoint* pos);

/** @brief 设置光标位置（对标 QTextEdit::setTextCursor 的平铺行列简化）。
 * @details 委托内嵌编辑器 XPlainTextEdit_setTextCursor：行列越界时
 *          钳位到有效范围（行 [0, 行数-1]、列 [0, 该行字节数]），并
 *          请求重绘。textCursor()/textCursorLine/textCursorColumn 为
 *          同源查询接口；本组平铺行列接口与 XPlainTextEdit 同名接口
 *          语义一致。
 * @param self 目标控件指针；NULL 或内嵌编辑器缺失时无操作。
 * @param line 目标行（0 起）。
 * @param col 目标列（行内 UTF-8 字节偏移）。
 * @return 无返回值。
 */
void XTextEdit_setTextCursor(XTextEdit* self, int line, int col);

/* 【冗余 API 清理 2026-11-11】原 XTextEdit_textCursorLine /
 * XTextEdit_textCursorColumn 已删除：两者仅转调内嵌编辑器的
 * cursorLine/cursorColumn，且与 XTextEdit_textCursor 同源；Qt 6.8 的
 * QTextEdit 没有同名入口（textCursor 返回 QTextCursor）。调用方请用
 * XTextEdit_textCursor(self).x / .y 或直接查询内嵌编辑器。 */

/* ==================== 文档/插入/资源/Markdown 补齐组（对标 QTextEdit） ==== */

/** @brief 返回坐标 pos 处的文本光标位置（对标 QTextEdit::cursorForPosition
 *         的平铺行列反查）。
 * @details 与 XTextEdit_cursorRect/XPlainTextEdit_cursorRect 同一套度量
 *          口径做逆映射：行高 16px、行左留白 2px。Y 方向先加回内嵌
 *          编辑器垂直滚动条取值再除以行高得行号；X 方向减去左留白后，
 *          按控件字体逐字符累加宽度（XPainter_textWidthRange，UTF-8
 *          字节偏移口径）定位列。行列均钳位到有效范围（行
 *          [0, 行数-1]、列 [0, 该行字节数]），与
 *          XTextEdit_setTextCursor 的钳位规则一致，可与 cursorRect/
 *          setTextCursor 往返配合。
 * @param self 目标控件指针；NULL、内嵌编辑器缺失、无有效内容或 pos 为
 *             NULL 时返回 {0,0}。
 * @param pos 控件局部坐标点（与 cursorRect 返回矩形同坐标系）。
 * @return 反查结果：x 分量 = 行号（0 起），y 分量 = 列（行内 UTF-8
 *         字节偏移）。
 */
XPoint XTextEdit_cursorForPosition(const XTextEdit* self, const XPoint* pos);

/** @brief 在当前光标处插入纯文本（对标 QTextEdit::insertPlainText）。
 * @details 委托内嵌编辑器 XPlainTextEdit_insertPlainText（支持 \n 跨行
 *          插入，插入后光标落在插入文本之后）；文档镜像同步插入同一段
 *          文本并请求重绘。
 * @note       携带当前字符格式（Qt 真语义：qwidgettextcontrol.cpp:3102-3105
 *             → QTextCursor::insertText(text) 无格式重载，
 *             qtextcursor.cpp:1385-1390 取 cursor.charFormat()——新文本
 *             套用壳层粗体/斜体/下划线三位状态，与 XTextEdit_setBold/
 *             setItalic/setUnderline 的无选区路径同源）；有选区时先删
 *             选区再插入（插入点在选区头）。**纯文本入口**：不解析
 *             Markdown/HTML 标记，标记原样落入文本（富文本入口是
 *             setHtml/insertHtml；XTextEdit_toMarkdown 才做序列化）。
 * @param self 目标控件指针；NULL、内嵌编辑器缺失或 text 为 NULL 时无操作。
 * @param text UTF-8 文本（可含 \n）；空串无效果。
 * @return 无返回值。
 */
void XTextEdit_insertPlainText(XTextEdit* self, const char* text);

/** @brief 在当前光标处插入 HTML（对标 QTextEdit::insertHtml 的片段解析插入）。
 * @details Qt 语义（qtextedit.cpp:2361-2366 → qwidgettextcontrol.cpp
 *          :3109-3113 → QTextCursor::insertHtml = QTextDocumentFragment::
 *          fromHtml(html, doc) 后 insertFragment，qtextcursor.cpp:2245-2251
 *          与 2217-2227）：解析 HTML 为富文本片段（**内联格式** b/i/u/
 *          strong/em/span 样式、**块结构** p/br/h1-h6/ul/ol/li）在光标位
 *          插入；有选区先替换选区（插入点在选区头）；不改变光标位之后的
 *          内容格式。
 * @note       实现口径：复用 XTextDocument 既有 HTML 渲染子集解析
 *             （xtd_parseHtml，setHtml 同源单一定义点）把片段解析进临时
 *             文档，再按块边界合并进当前文档光标位（对标 Qt QTextCopyHelper
 *             的块边界插入 qtextdocumentfragment.cpp:25-115；本机 Qt 6.8.0
 *             offscreen 探针同构取证）：
 *             - 片段**首块并入插入点所在块**（只落行内格式，当前块的段
 *               属性不动）；插入位为文档 0 时目标首块整值继承源首块段
 *               属性（Qt `pos == 0 && insertPos == 0` 特例，
 *               qtextdocumentfragment.cpp:81-90）；片段后续块经块分隔符
 *               携带各自段属性（标题级/对齐/缩进/列表归属）。
 *             - 内联格式逐片段落 XTDCharFormat（xtd_parseHtml 渲染子集：
 *               b/i/u/strong/em、s/strike/del、sup/sub、font(color/size)、
 *               span(style background-color)、a(href)）。
 *             - 当前字符格式状态**随片段尾字符格式走**（探针 A/B/D：
 *               insertFragment 后 cursor.charFormat() = 光标前一个字符 =
 *               片段尾字符格式——"<b>X</b>普通" 后粗体位复位）；纯文本
 *               片段不继承壳层当前格式（探针 C：bold 当前态下
 *               insertHtml("abc") 片段不带粗体——与 insertPlainText 相反，
 *               HTML 导入走文档缺省格式基线）。
 *             - 编辑态/预览态双路径与 insertPlainText 同编排
 *               （xte_exitPreview、xte_ensureDocText 新鲜化、
 *               beginEditBlock 单撤销步、m_docRichSource 置位）。
 * @note       有界子集（与 Qt QTextHtmlParser 全量的差距，逐条登记）：
 *             - 解析面 = xtd_parseHtml 渲染子集（见 XTextDocument.c 解析
 *               核心注）：表格/图片/CSS 全量（margin/padding 等）/内联
 *               嵌套超两层/span 背景色以外样式不做——相应标签按子集口径
 *               丢弃或部分承载（setHtml 同边界，解析层单一定义点）；
 *             - br 是块界（平铺模型无块内软换行 U+2028 承载；Qt br 是块内
 *               行分隔符）——合并后纯文本同形，块数与 Qt 不同（setHtml
 *               同边界）；
 *             - 片段按零格式基线解析（Qt fromHtml 的第二参只是
 *               resourceProvider——仅用于 CSS 声明解析与背景/图片资源
 *               查找，qtexthtmlparser.cpp:676/:1523；片段文档是独立
 *               `new QTextDocument`（qtextdocumentfragment.cpp:191-193
 *               唯一构造、:1287 调用），基线是解析器内置缺省格式，
 *               **不继承目标文档 defaultFormat**——本库零格式基线与该
 *               内置缺省的差距同此登记，setHtml 同边界）。
 * @param self 目标控件指针；NULL、html 为 NULL 或内嵌编辑器缺失时无操作。
 * @param html UTF-8 HTML 片段；空串/纯标签无文本时无操作（Qt
 *             fragment.isEmpty() 同口径）。
 * @return 无返回值。
 */
void XTextEdit_insertHtml(XTextEdit* self, const char* html);

/** @brief 查询换行列宽/像素宽（对标 QTextEdit::lineWrapColumnOrWidth
 *         属性 READ）。
 * @details 状态承载：返回 setLineWrapColumnOrWidth 存储值，默认 0
 *          （与 Qt 默认一致）。语义对齐 Qt：仅当 lineWrapMode 为定宽
 *          模式时该值参与布局（FixedPixelWidth 为像素、FixedColumnWidth
 *          为列数）；平铺模型第一版不换行绘制，该值仅存储。
 * @param self 目标控件指针；NULL 返回 0。
 * @return 存储的换行列宽/像素宽。
 */
int XTextEdit_lineWrapColumnOrWidth(const XTextEdit* self);

/** @brief 设置换行列宽/像素宽（对标 QTextEdit::lineWrapColumnOrWidth
 *         属性 WRITE）。
 * @details 状态承载：原样存储 w（Qt 亦不钳位）；平铺模型第一版不换行
 *          绘制，不触发重排。
 * @param self 目标控件指针；NULL 无操作。
 * @param w 像素宽或列宽（含义随 lineWrapMode）。
 * @return 无返回值。
 */
void XTextEdit_setLineWrapColumnOrWidth(XTextEdit* self, int w);

/** @brief 加载指定类型与名称的资源（对标 QTextEdit::loadResource
 *         **virtual**，qtextedit.h:145）。
 * @details Qt 中该函数是 QTextDocument::loadResource 的扩展，默认实现
 *          返回无效 QVariant；平铺模型未建立资源缓存体系（图片等资源
 *          不参与富文本布局），故恒返回 NULL 承载"无效 QVariant"语义。
 *          〔2026-11-21 开放〕本入口现为**虚槽分派入口**：派生控件在
 *          `XVTABLE_OVERLOAD_DEFAULT(EXTextEdit_LoadResource, …)` 挂自己
 *          的实现即可接管；未挂表时走基类缺省（VXTextEdit_loadResource，
 *          行为与改造前逐条一致）。派生槽内要回落基类口径用
 *          `XClass_Parent(XTextEdit, EXTextEdit_LoadResource,
 *          XVariant*(*)(XTextEdit*, int, const char*))`。
 * @note       资源体系未建：type/name 仅保持签名一致，不被使用；资源
 *             加载请在上层自行缓存实现。
 * @param self 目标控件指针；可为 NULL。
 * @param type 资源类型（QTextDocument::ResourceType 数值承载）。
 * @param name 资源名称（QUrl 的 UTF-8 字符串承载）；可为 NULL。
 * @return 基类缺省恒返回 NULL（资源未建立，调用方无需释放）；派生实现
 *         可返回自有资源变体（调用方 XClassDelete 释放）。
 */
XVariant* XTextEdit_loadResource(XTextEdit* self, int type, const char* name);

/** @brief 合并当前字符格式（对标 QTextEdit::mergeCurrentCharFormat 的
 *         平铺位集承载）。
 * @details format 中置位的属性（XTextEditCharFormatProp 位组合）逐一
 *          应用到当前字符格式状态，未置位属性保持不变；随后触发
 *          currentCharFormatChanged 信号桩。
 * @note       三态局限：int 位集无法表达"显式取消某属性"，合并仅支持
 *             置位方向（对标 QTextCharFormat 仅携带已置属性再合并的
 *             语义）；颜色/字体族等富格式不在位集承载范围，经
 *             setTextColor/setFontFamily 等独立属性接口承载。
 *             **选区口径（B7 登记）**：本 X 独有位集入口只改当前格式
 *             状态，**不落选区**；Qt 同名 QTextCharFormat 版有选区时改
 *             选区。需要「选区落格式」请用 setFontWeight/setFontItalic/
 *             setFontUnderline（同屏 Qt 逐 setter 口径）。
 * @param self 目标控件指针；NULL 无操作。
 * @param format XTextEditCharFormatProp 位组合。
 * @return 无返回值。
 */
void XTextEdit_mergeCurrentCharFormat(XTextEdit* self, int format);

/** @brief 设置当前字符格式（对标 QTextEdit::setCurrentCharFormat 的
 *         平铺位集承载）。
 * @details 整体替换当前字符格式状态：format 置位属性开、未置位属性关
 *          （对标 QTextCursor::setCharFormat 的整体替换语义）；随后触发
 *          currentCharFormatChanged 信号桩。
 * @note       承载差异：Qt 的 QTextCharFormat 还含颜色/字号/字体族等，
 *             平铺模型以位集承载粗体/斜体/下划线三属性，其余经
 *             setTextColor/setFontFamily/setFontPointSize 等接口承载。
 *             与 mergeCurrentCharFormat 同为位集状态入口，**不落选区**
 *             （B7 登记）。
 * @param self 目标控件指针；NULL 无操作。
 * @param format XTextEditCharFormatProp 位组合。
 * @return 无返回值。
 */
void XTextEdit_setCurrentCharFormat(XTextEdit* self, int format);

/**
 * @brief      查询当前字符格式（对标 QTextEdit::currentCharFormat 属性
 *             READ，qtextedit.h:122）。
 * @details    返回当前字符格式状态：XTextEditCharFormatProp 位组合
 *             （Bold/Italic/Underline）。与 setCurrentCharFormat/
 *             mergeCurrentCharFormat 写入同一组字段，与 isBold/isItalic/
 *             isUnderline 三个单项查询同源。
 * @note       承载差异：Qt 的 QTextCharFormat 还携带颜色/字号/字体族/
 *             删除线等，本库子集以位集承载三属性；其余属性经
 *             textColor/textBackgroundColor/fontFamily/fontWeight/
 *             fontPointSize/currentFont 独立属性接口读出。
 * @param      self 目标控件指针；NULL 返回 XTextEditCharFormat_None。
 * @return     当前字符格式位组合（XTextEditCharFormatProp）。
 */
int XTextEdit_currentCharFormat(const XTextEdit* self);

/** @brief 滚动到指定锚点（对标 QTextEdit::scrollToAnchor，
 *         qtextedit.cpp:2368-2389）。
 * @details B6 起为**真实现**：锚点来自 XTextDocument 的文档锚点表——HTML
 *          导入（setHtml/appendHtml）在 `<a name="x">` 与任意起始标签的
 *          `id="x"` 处登记「名称 → 文档字符位置」（Qt 口径：
 *          qtexthtmlparser.cpp:1759-1761 的 Html_a 的 name、
 *          :1907-1910 的通用 id；同名取首个，对齐
 *          QWidgetTextControl::anchorPosition 的文档顺序扫描）。命中后用
 *          **与预览绘制/命中共用**的逐可视行几何（xte_walkRich）求目标行
 *          顶 y 并设垂直滚动条：预览态写壳的滚动条、编辑态写内嵌编辑器
 *          滚动条。滚动范围为既有入口（xte_updatePreviewScroll /
 *          XPlainTextEdit 自身），不手搓范围公式。
 *          行为对齐 Qt：不改变光标、不聚焦、不发控件信号（textChanged/
 *          selectionChanged/cursorPositionChanged 均不发射）。
 * @note       ① 未命中行为按 Qt 6.8 **实文**：QTextEdit::scrollToAnchor
 *             在 anchorPosition 返回 QPointF() 后无条件 setValue(0)，即
 *             滚回文档顶（Qt 自身 doc 注释称 "does nothing" 与实文不符；
 *             本机 Qt 6.8.0 offscreen 探针实测 100 → 0）。**不是**无操作。
 *             ② 空 anchor 串按 Qt 早退（无操作）。
 *             ③ 承载差异：锚点存在文档侧表而非 QTextCharFormat，故
 *             toHtml 不重写 `<a name>`；Markdown 标题不自动建锚点（Qt
 *             6.8.0 探针：setMarkdown("# Title") 的 toHtml 无 `<a name`，
 *             scrollToAnchor("Title") 按未命中处理）。
 *             ④ 控件不可见时挂起锚点、show 首帧再滚（Qt
 *             qtextedit.cpp:2379-2382 + showEvent :1892-1903）：isVisible()
 *             为假时不碰滚动条（不可见时滚动范围未建，立即 setValue 会被
 *             钳成 0 且显示后无补滚），只把锚点名存入 m_pendingAnchor
 *             （后调盖前调）；Show 事件里已可见则走真实滚动并清空挂起槽。
 *             承载差异：Qt 另有 showCursorOnInitialShow（首显滚到光标，
 *             挂起锚点存在时抑制）——本壳首显本就不滚光标，无对应状态
 *             可抑制，见 VX_textEdit_showEvent 注释。
 * @param self 目标控件指针；可为 NULL。
 * @param anchor 锚点名称（UTF-8）；NULL/空串无操作。
 * @return 无返回值。
 */
void XTextEdit_scrollToAnchor(XTextEdit* self, const char* anchor);

#if XTEXTDOCUMENT_ON
/** @brief 外接富文本文档（对标 QTextEdit::setDocument）。
 * @details doc 非 NULL 时接管为显示文档（不获得所有权，与 Qt 一致，
 *          调用方保证其生命周期覆盖本控件）；doc 为 NULL 时新建内部
 *          默认文档（对标 setDocument(nullptr) 语义）。切换后以新文档
 *          纯文本刷新内嵌编辑器显示内容（编辑器文本以文档为准），并
 *          请求重绘。原内部默认文档将被释放。
 * @note       承载差异：文档变更信号（contentsChanged 等）未接线到本
 *             控件；插入类接口仍按"编辑器为文本源"以纯文本口径回写
 *             外接文档，外接文档的片段格式可能被重建。
 * @param self 目标控件指针；NULL 无操作。
 * @param doc 富文本文档指针；NULL 表示重置为内部默认文档。
 * @return 无返回值。
 */
void XTextEdit_setDocument(XTextEdit* self, XTextDocument* doc);

/** @brief 返回当前富文本文档（对标 QTextEdit::document）。
 * @details 返回内部默认文档或经 setDocument 接管的外部文档；不转移
 *          所有权，调用方不得释放。
 * @param self 目标控件指针；NULL 返回 NULL。
 * @return 当前文档指针（可能为空内容文档）。
 */
XTextDocument* XTextEdit_document(const XTextEdit* self);
#endif /* XTEXTDOCUMENT_ON */

/** @brief 设置 Markdown 内容（对标 QTextEdit::setMarkdown）。
 * @details 原文承载：完整保存 md 原文（markdown() 返回的即该原文，
 *          任务书定案；toMarkdown 已改 Qt 真语义——由文档重生成序列化，
 *          见 XTextEdit_toMarkdown）。真解析落文档（W3-a）：XMarkdownParser 按 GitHub 档
 *          解析写入富文本文档（标题/列表/引用/代码块/行内格式，语义契约
 *          见 XMarkdownParser.h）；内嵌编辑器写入解析后的纯文本（Qt
 *          QTextEdit::toPlainText 委托 document()->toPlainText——
 *          qtextedit.cpp；本机 Qt 6.8.0 offscreen 探针 /tmp/qtprobe_w3a2.cpp
 *          实测 setMarkdown("# Title\n\n**b** para") ⇒ toPlainText
 *          "Title\nb para"）。同时复位
 *          粗体/斜体/下划线并请求重绘。文档真源位置位（此后 toHtml 直出
 *          解析文档，编辑器再改动后回落平铺口径——setHtml 同编排）。
 * @note       撤销口径：解析前清文档（撤销/重做历史复位，Qt doc->clear()
 *             同款），整次导入为一步撤销。
 * @param self 目标控件指针；NULL 无操作。
 * @param md UTF-8 Markdown 文本；NULL 按空串处理。
 * @return 无返回值。
 */
void XTextEdit_setMarkdown(XTextEdit* self, const char* md);

/** @brief 导出 Markdown 文本（对标 QTextEdit::toMarkdown，GitHub 缺省档）。
 * @details Qt 真语义（qtextedit.h:140 缺省参数 MarkdownDialectGitHub →
 *          qwidgettextcontrol.cpp:3188-3190 → qtextdocument.cpp:3683-3692
 *          QTextMarkdownWriter）：**恒由文档重生成**标记语法——标题
 *          （#×级）、列表、引用、行内粗体/斜体等按文档结构序列化
 *          （委托 XTextDocument_toMarkdown，已与本机 Qt 6.8.0 探针
 *          逐字节对拍，见 XTextDocumentApiAlignTest.c）。编辑态先把
 *          文档镜像按编辑器纯文本新鲜化；预览态文档即真源直通。
 *          markdown() 读 setMarkdown 原文（任务书定案保留）与本导出
 *          口径独立。
 * @param self 目标控件指针；NULL 返回空串（堆分配）。
 * @return 堆上新建的 UTF-8 Markdown（调用方以 XFree_System 释放）；内存
 *         分配失败返回 NULL。
 */
char* XTextEdit_toMarkdown(const XTextEdit* self);

/** @brief 导出 Markdown 文本（toMarkdown 的档位重载，对标
 *         QTextEdit::toMarkdown(MarkdownFeatures features)）。
 * @param self 目标控件指针；NULL 返回空串（堆分配）。
 * @param features XTextDocumentMarkdownFeature 位组合（数值 = Qt
 *         QTextDocument::MarkdownFeatures 枚举值：GitHub 档 0x104F0C /
 *         CommonMark 档 0；当前文档级序列化恒按 GitHub 档输出，档位
 *         差异由 XTextDocument_toMarkdown 登记的子集边界承载）。
 * @return 同 XTextEdit_toMarkdown。
 */
char* XTextEdit_toMarkdown_2(const XTextEdit* self, int features);

/** @brief 查询 Markdown 原文（markdown 属性 READ 承载）。
 * @param self 目标控件指针；NULL 或未经 setMarkdown 写入时返回空串。
 * @return setMarkdown 存储的原文（内部只读指针，调用方勿释放）。
 */
const char* XTextEdit_markdown(const XTextEdit* self);

/** @brief 设置纯文本内容（对标 QTextEdit::setPlainText）。
 * @details 与 setText 纯文本分支同口径：替换内嵌编辑器内容并复位
 *          粗体/斜体/下划线，富文本文档同步为同内容，同时清除
 *          setMarkdown 存储的原文（此后 toMarkdown 回退为纯文本导出）
 *          并请求重绘。与 setText 的差异：不做富文本探测，一律按纯
 *          文本处理。
 * @param self 目标控件指针；NULL 无操作。
 * @param text UTF-8 文本（\n 分段）；NULL 按空串处理。
 * @return 无返回值。
 */
void XTextEdit_setPlainText(XTextEdit* self, const char* text);

/**
 * @brief      打印文档（对标 Qt QTextEdit::print，qtextedit.h:158）。
 * @details    2026-11-18 B4：由「空承载」改为**真打印**——把本控件的
 *             文档（富文本预览档用富文本文档；纯文本档用内嵌编辑器的
 *             文档）经文档级 `XTextDocument_print` 排版输出到打印设备：
 *             逐页分页绘制 + 页码（纸内右下角）。
 * @note       **设备类型差异**：框架无 QPagedPaintDevice ⇒ 设备参数是
 *             通用 `XPaintDevice*`（如 `XImage_paintDevice(img)`）。
 *             本层有一道**尽力而为**的设备守卫：它**读取**设备字段做
 *             判别，**不是类型安全的**（非设备指针可能被误放行）——不
 *             放行时**不调用设备的绘制入口**，但不可依赖它挡野指针；
 *             调用方必须传入真实 XPaintDevice*。
 * @param      self 目标控件指针；NULL 无操作。
 * @param      printer 打印设备指针（XPaintDevice*，借用）；NULL 无操作。
 * @return     无返回值。
 */
void XTextEdit_print(XTextEdit* self, void* printer);

#if XMENU_ON
/**
 * @brief      创建标准右键菜单（对标 QTextEdit::createStandardContextMenu）。
 * @details    委托内嵌编辑器（动作集合与灰化条件读取编辑器控制器状态；
 *             只读时仅提供复制/全选）。弹出（popup）与 DeleteOnClose 由
 *             调用方负责（参照 contextMenuEvent 用法）。
 * @param      self 目标控件指针；可为 NULL（返回 NULL）。
 * @return     新建的 XMenu*；所有权转移给调用方（用 XClassDelete
 *             释放）；创建失败返回 NULL。
 */
XMenu* XTextEdit_createStandardContextMenu(XTextEdit* self);

/**
 * @brief      带右键位置的标准菜单（对标
 *             QTextEdit::createStandardContextMenu(const QPoint&)）。
 * @details    委托内嵌编辑器 XPlainTextEdit_createStandardContextMenu_2：
 *             控件局部点由编辑器按 xpe_toContentPos 换成内容坐标，控制器
 *             据此灰化位置敏感动作（选区/锚点）；本层不重做坐标换算。
 *             无参版保持旧行为（不读位置）。
 * @param      self 目标控件指针；可为 NULL（返回 NULL）。
 * @param      pos 控件局部坐标点（与内嵌编辑器视口同坐标，编辑器常驻
 *             (0,0) 铺满本控件）；NULL 时退回无参版语义。
 * @return     新建的 XMenu*；所有权转移给调用方（用 XClassDelete
 *             释放）；创建失败返回 NULL。
 */
XMenu* XTextEdit_createStandardContextMenu_2(XTextEdit* self,
                                             const XPoint* pos);
#endif /* XMENU_ON */
/**
 * @brief      X文本Editset文本交互Flags（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param flags 窗口标志位组合。
 * @return 无返回值。
 */
void XTextEdit_setTextInteractionFlags(XTextEdit* self, int flags);
/** @brief X文本Edittext交互Flags（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTextEdit_textInteractionFlags(const XTextEdit* self);
/** @brief X文本Editset覆盖模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param overwrite bool 参数。
 * @return 无返回值。
 */
void XTextEdit_setOverwriteMode(XTextEdit* self, bool overwrite);
/** @brief X文本Editoverwrite模式（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTextEdit_overwriteMode(const XTextEdit* self);
/**
 * @brief      移动光标（对标 QTextEdit::moveCursor）。
 * @details    operation 对标 QTextCursor::MoveOperation 数值
 *             （XTextControlMoveOperation），mode 对标 MoveMode；委托
 *             内嵌编辑器在控制器内完成移动与选区扩展。
 * @param      self 目标控件指针；NULL 无操作。
 * @param      operation 移动操作（XTextControlMoveOperation）。
 * @param      mode 移动模式（XTextControlMoveMode）。
 * @return     无返回值。
 */
void XTextEdit_moveCursor(XTextEdit* self, int operation, int mode);

/** @brief 输入法查询（带备用参数重载，对标 QTextEdit::inputMethodQuery
 *         (Qt::InputMethodQuery, QVariant) const；qtextedit.h 两参声明，
 *         实现见 qtextedit.cpp:1820-1868）。
 * @details 转发内嵌编辑器的输入法查询：编辑器常驻 (0,0) 铺满本控件，
 *          Qt 两参重载里的滚动偏移平移在本库退化为恒等，故结果与内嵌
 *          编辑器双参查询逐项一致（argument 透传：Int32 = 文档绝对
 *          字节位置、User 的 XPointF = 控件局部点，仅 ImCursorPosition/
 *          ImAbsolutePosition 消费，其余查询按无参数处理——口径见
 *          XPlainTextEdit_inputMethodQuery_2 的实现注释）。不支持返回
 *          NULL（等价无效 QVariant）。
 * @param self 目标控件；可为 NULL（返回 NULL）。
 * @param property 查询项（XInputMethodQuery 数值）。
 * @param argument 备用参数；可为 NULL（按无参数处理）。
 * @return 新建 XVariant（调用方以 XClassDelete 释放）；不支持返回 NULL。
 */
XVariant* XTextEdit_inputMethodQuery_2(const XTextEdit* self, int property,
                                       const XVariant* argument);
#endif /* XTEXTEDIT_H */

#endif /* XGUI_ON */

#endif /* XTEXTEDIT_ON */
