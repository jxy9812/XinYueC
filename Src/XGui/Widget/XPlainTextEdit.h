/**
 * @file       XPlainTextEdit.h
 * @brief      XPlainTextEdit 多行纯文本编辑控件壳（对标 Qt 6.8
 *             QPlainTextEdit 核心公共 API）。
 * @details    功能范围：
 *             - 继承 XAbstractScrollArea：视口 + 双滚动条 + 内容尺寸
 *               联动（行数 x 行高，随控制器字体度量刷新）；
 *             - 编辑能力面整体迁入私有文本控制器 XTextControl（对标
 *               Qt QWidgetTextControl）：行模型/光标与选区锚点/
 *               撤销重做/IME/命中测试/标准菜单数据源；壳仅保留
 *               滚动联动、视口绘制、占位文本、frame/面板与信号转发；
 *             - 事件入口（键盘/鼠标/IME/焦点）换算视口→内容坐标后
 *               经 XTextControl_processEvent 统一路由；
 *             - 绘制正文/选区高亮/光标/IME 下划线由控制器
 *               XTextControl_draw 承担，壳画背景/边框/占位；
 *             - 文本：setPlainText/toPlainText、appendPlainText、
 *               insertPlainText、clear（控制器文档承载）；
 *             - 光标：行/列查询（控制器绝对位置换算），Left/Right/
 *               Up/Down/Home/End、Shift 扩展选区、拖选与双击选词、
 *               ensureCursorVisible；
 *             - 剪贴板：copy/cut/paste（XTextClipboard，选区语义）；
 *             - selectAll（锚点/位置模型）；undo/redo（命令差量栈）；
 *             - 只读 setReadOnly/isReadOnly（映射控制器可编辑标志）；
 *             - LineWrapMode 枚举（NoWrap/WidgetWidth，数值对齐）；
 *               WidgetWidth 软换行由控制器 XTextControl 承载（对标
 *               QTextLayout 行内 wrap）：视口宽经 setTextWidth 下发作
 *               折行宽度，滚动范围/光标/选区/命中按可视行口径；
 *             - maximumBlockCount（块数上限，超限丢弃最旧块）；
 *             - placeholderText 占位文本（空内容灰显）；
 *             - 信号 textChanged/selectionChanged/cursorPositionChanged/
 *               undoAvailable/redoAvailable/copyAvailable 等（发射点
 *               为控制器信号，经壳转发）。
 *             与 Qt 差异：富文本/QTextDocument/HTML 子集由控制器
 *             HTML 子集承载（剥标签 + 锚点提取）。
 * @note       模块总开关 XPLAINTEXTEDIT_ON 定义于 XGuiConfig.h；文本
 *             控制器总开关 XTEXTCONTROL_ON 定义于 XTextControl.h。
 * @author     XinYueC 团队
 */
#ifndef XPLAINTEXTEDIT_H
#define XPLAINTEXTEDIT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#if XABSTRACTSCROLLAREA_ON
#include "XAbstractScrollArea.h"
#endif
#include "XTextControl.h"
#if !XTEXTCONTROL_ON
/* 控制器模块裁剪时的占位前向声明：壳退化为仅滚动/绘制职责，
   控制器指针恒空，全部编辑 API 无操作。 */
typedef struct XTextControl XTextControl;
#endif
#if XTEXTDOCUMENT_ON
/* XTextCharFormat（merge/set/current 的 Ex 重载载体；内容随
   XTEXTDOCUMENT_ON 裁剪，与上方 XTextControl.h 的引入同源）。 */
#include "XTextFormat.h"
#endif

#if XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON

/* XVariant 前置声明（loadResource 返回载体；定义见 XData/XVariant）。 */
typedef struct XVariant XVariant;

/**
 * @brief      换行模式（四值，数值与 Qt 6.8 QTextEdit::LineWrapMode 一致）。
 * @details    Qt 6.8.3 原文：qtextedit.h:54-59
 *             `enum LineWrapMode { NoWrap, WidgetWidth, FixedPixelWidth,
 *             FixedColumnWidth };`
 *             - NoWrap(0)：不换行。
 *             - WidgetWidth(1)：按控件（页面）宽度换行。
 *             - FixedPixelWidth(2)：按 lineWrapColumnOrWidth 给定的**像素**
 *               换行（对标 qtextedit.cpp:1539-1541：页面宽 =
 *               lineWrapColumnOrWidth）。
 *             - FixedColumnWidth(3)：按 lineWrapColumnOrWidth 给定的**字符
 *               列数**换行（对标 qtextdocumentlayout.cpp:3507-3508 →
 *               QTextLine::setNumColumns，qtextlayout.cpp:1652-1659：以
 *               字形数为界，**不做**平均字符宽的像素折算）。
 * @note       Qt 6.8 的 QPlainTextEdit::LineWrapMode 只有 NoWrap/
 *             WidgetWidth 两值（qplaintextedit.h:51-55，纯文本控件不提供
 *             定宽换行）；本枚举是 XTextEdit（壳内嵌本控件）与
 *             XPlainTextEdit 共用的换行承载，故取 QTextEdit 的四值超集
 *             ——多出的两值在纯文本场景同样可用（Qt 无对应项）。
 */
typedef enum XPlainTextEditMode
{
    XPlainTextEditMode_NoWrap = 0,      /**< 不换行。 */
    XPlainTextEditMode_WidgetWidth = 1, /**< 按控件宽度换行。 */
    XPlainTextEditMode_FixedPixelWidth = 2, /**< 按给定像素宽换行。 */
    XPlainTextEditMode_FixedColumnWidth = 3 /**< 按给定字符列数换行。 */
} XPlainTextEditMode;

/**
 * @brief      额外选择集条目（对标 QTextEdit::ExtraSelection 的平铺承载）。
 * @details    描述一处与光标选区无关的独立高亮区间：行号 + 行内字节
 *             偏移 + 长度 + 颜色。由 setExtraSelections 整体写入、
 *             extraSelections 借用读出。
 * @note       承载经换算委托控制器 XTextControlExtraSelection（文档
 *             绝对字节区间），绘制联动由 XTextControl_draw 渲染；
 *             跨 '\n' 的长度按文档绝对区间承载（@note 对标差异：
 *             Qt 条目携带 QTextCursor，可跨块）。
 */
typedef struct XPlainTextEditExtraSelection
{
    int line;       /**< 行号（0 起）。 */
    int col;        /**< 起始列（行内 UTF-8 字节偏移）。 */
    int length;     /**< 高亮长度（字节；0 表示空选区）。 */
    uint32_t color; /**< 高亮颜色（ARGB32）。 */
} XPlainTextEditExtraSelection;

XCLASS_DEFINE_BEGING(XPlainTextEdit)
/** @brief 资源加载虚槽（对标 QPlainTextEdit::loadResource **virtual**，
 *         qplaintextedit.h:121；〔2026-11-21 开放〕）。
 *  @details Qt 里它是 `QTextDocument::loadResource` 的扩展点：文档解析
 *           遇到外部资源时回调本函数取资源；Qt 缺省实现**返回无效
 *           QVariant**（qplaintextedit.cpp:1832-1837），派生控件可重实现
 *           以提供自己的资源来源。
 *           本框架基类缺省同样恒返回 NULL（等价无效 QVariant：平铺模型
 *           无资源存储，走控制器的 loadResource 亦恒 NULL）。
 *           〔2026-11-21 开放〕此前本入口是普通函数、不在虚表 ⇒ 派生控件
 *           无法覆写 ⇒ 矩阵 §2 登记的「能力面缺口」。现提为虚槽，派生类
 *           在 `XVTABLE_OVERLOAD_DEFAULT(EXPlainTextEdit_LoadResource, …)`
 *           挂自己的实现即可；槽内要回落基类口径用
 *           `XClass_Parent(XPlainTextEdit, EXPlainTextEdit_LoadResource,
 *           XVariant*(*)(XPlainTextEdit*, int, const char*))`。
 *  @note    槽号追加在父类（XAbstractScrollArea）之后、既有槽位序不变。 */
XCLASS_DEFINE_ENUM(XPlainTextEdit, LoadResource) = XCLASS_VTABLE_GET_SIZE(XAbstractScrollArea),
XCLASS_DEFINE_END(XPlainTextEdit)

/**
 * @brief      XPlainTextEdit 控件对象；m_base 必须是第一个成员。
 * @details    壳化后仅保留滚动联动/绘制/焦点编排等控件侧状态；
 *             行存储、光标/选区、撤销重做、IME 与命中测试全部由
 *             m_control（XTextControl，拥有）承载。
 */
typedef struct XPlainTextEdit
{
    XAbstractScrollArea m_base; /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    XTextControl* m_control;    /**< 私有文本控制器（拥有；init 创建/
                                     deinit 销毁；文档/光标/选区/撤销
                                     承载，对标 Qt control 私有指针）。 */
    XVector* m_lines;           /**< @compat 行文本镜像（char* 数组，拥
                                     有；权威在控制器，textChanged 时
                                     整体重建）。仅供不可修改的既有
                                     消费方 XTextEdit 只读借用。 */
    XString* m_placeholder;    /**< 占位文本（对象拥有）。 */
    XVector* m_undoStack;       /**< @compat 撤销可用哨兵栈（char*；仅以
                                     空/非空镜像控制器 undoAvailable，
                                     内容不访问）。仅供 XTextEdit 查询。 */
    XVector* m_redoStack;       /**< @compat 重做可用哨兵栈（同上）。 */
    XString* m_documentTitle;   /**< 文档标题**镜像**（对象拥有）。权威在
                                     文档 DocumentTitle 元信息（Qt 同源：
                                     qplaintextedit.h:83-86 直写/直读
                                     document()->…MetaInformation）；仅
                                     XTEXTDOCUMENT_ON=0 裁剪档/文档缺席或
                                     无标题时由 getter 回落本字段。 */
    XTimerId m_autoScrollTimer; /**< 拖选边缘自动滚动定时器（intptr_t；
                                     100ms 启动；XTIMER_INVALID_ID = 未启动）。 */
    XVector* m_extraSelCache;   /**< 额外选择集 (行,列,长度) 换算缓存
                                     （XPlainTextEditExtraSelection 数组，
                                     拥有；承载换算内部用）。 */
    /* [内存治理 2026-10-11] 标志位字（对标 XObject uint32_t 位域风格）：
       原分散的 bool + 2 个小值域模式枚举（换行模式 0..1、断行规则 0..4）
       合并成 1 字；2026-11-11 删除 X 独有的 m_centerCursor 位（Qt 的
       centerCursor 是**动作**不是属性，见 XPlainTextEdit_centerCursor）。 */
    uint32_t m_readOnly : 1;    /**< 只读（映射控制器可编辑交互标志）。 */
    uint32_t m_undoEnabled : 1; /**< 撤销开关（镜像控制器，默认 true）。 */
    uint32_t m_backgroundVisible : 1; /**< 背景可见（默认 true）。 */
    uint32_t m_centerOnScroll : 1; /**< 滚动跟随光标。 */
    uint32_t m_tabChangesFocus : 1; /**< Tab 切焦点（默认 false）。 */
    uint32_t m_inTrim : 1;      /**< 块数上限裁剪进行中（防重入）。 */
    uint32_t m_docRichSource : 1; /**< 文档层当前承载富文本格式（appendHtml
                                      置位）。控制器任一文本变更会经
                                      xtc_syncDocumentMirror 按纯文本重建
                                      文档 ⇒ textChanged 转发处清零。 */
    uint32_t m_wrapMode : 3;    /**< 换行模式（XPlainTextEditMode 0..3；默认
                                   WidgetWidth；四值与 Qt QTextEdit::LineWrapMode
                                   对齐——Qt 的 QPlainTextEdit::LineWrapMode
                                   只有 NoWrap/WidgetWidth 两值，本枚举取
                                   QTextEdit 四值超集，见本文件枚举注释）。 */
    uint32_t m_wordWrapMode : 3;/**< 断行规则（XTextControlWrap 0..4；对标
                                     QTextOption::WrapMode，下发控制器承载）。 */
    uint32_t m_plainTextEditFlagsUnused : 19; /**< 保留位。 */
    /* [内存治理 2026-10-11] 窄整型：交互标志位集 ≤0x1F 收 uint8_t；
       块数上限（0=无限制）/Tab 步进 px 收 uint16_t；自动滚动方向
       -1/0/+1 收 int8_t（保留符号，>=0 判断依赖有符号）。 */
    uint8_t m_textInteractionFlags; /**< 文本交互标志位集（XTextControlInteractionFlag ≤0x1F；壳存储镜像）。 */
    int     m_maxBlockCount;    /**< 块数上限（>0 生效；0/负值=无上限，Qt 原样
                                     保存含负值——本机 Qt 6.8 探针
                                     setMaximumBlockCount(-4) 后返回 -4）。 */
    double  m_tabStopDistance;  /**< Tab 步进（像素，QPlainTextEdit::tabStopDistance
                                     为 qreal；默认 80，本机 Qt 6.8 探针实测
                                     QPlainTextEdit/QTextEdit 均 80）。 */
    int8_t  m_autoScrollDir;    /**< 自动滚动方向（+1 向下 / -1 向上 / 0 无）。 */
    /* [B21 定宽换行 2026-11-20 尾部追加] 换行宽度/列数（对标
       QTextEdit::lineWrapColumnOrWidth，缺省 0）：FixedPixelWidth 模式下
       为折行像素宽、FixedColumnWidth 模式下为每行字符列数。尾部追加，
       不影响既有字段偏移。 */
    int m_lineWrapColumnOrWidth;
} XPlainTextEdit;

/** @brief XPlain文本Editclassinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XPlainTextEdit_class_init(void);
void XPlainTextEdit_init(XPlainTextEdit* self, XWidget* parent,
                         XWidgetFlags flags);
#define XPlainTextEdit_create(parent, flags) XPlainTextEdit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XPlainTextEdit* XPlainTextEdit_create_ex(XMemoryType memory,
                                         XWidget* parent, XWidgetFlags flags);

/* ==================== 文本（对标 QPlainTextEdit public API） ========== */

/**
 * @brief      设置纯文本。
 */
void XPlainTextEdit_setPlainText(XPlainTextEdit* self, const char* utf8);
/** @brief 导出纯文本（\n 连接全部块；返回堆拷贝，调用方 XFree_System）。 */
/**
 * @brief      导出纯文本。
 */
char* XPlainTextEdit_toPlainText(const XPlainTextEdit* self);
/**
 * @brief      追加纯文本行。
 */
void XPlainTextEdit_appendPlainText(XPlainTextEdit* self, const char* utf8);
/**
 * @brief      在光标处插入文本。
 */
void XPlainTextEdit_insertPlainText(XPlainTextEdit* self, const char* utf8);
/**
 * @brief      清空内容（对标 Qt 同名槽）。
 */
void XPlainTextEdit_clear(XPlainTextEdit* self);

/* ==================== 编辑与属性 ==================== */

/**
 * @brief      获取只读状态。
 */
bool XPlainTextEdit_isReadOnly(const XPlainTextEdit* self);
/**
 * @brief      设置只读。
 */
void XPlainTextEdit_setReadOnly(XPlainTextEdit* self, bool readOnly);
/**
 * @brief      获取换行模式。
 */
int XPlainTextEdit_lineWrapMode(const XPlainTextEdit* self);
/**
 * @brief      设置换行模式。
 * @details    NoWrap 整行不拆；WidgetWidth 按视口文本区宽折行；
 *             FixedPixelWidth / FixedColumnWidth 按
 *             lineWrapColumnOrWidth 给定的像素宽 / 字符列数折行
 *             （对标 QTextEdit::setLineWrapMode，qtextedit.cpp:2519-2526：
 *             切模式即重排文档）。变更后重排并刷新。
 */
void XPlainTextEdit_setLineWrapMode(XPlainTextEdit* self, int mode);
/**
 * @brief      获取换行宽度/列数（对标 QTextEdit::lineWrapColumnOrWidth）。
 * @return     存储值（缺省 0）。
 */
int XPlainTextEdit_lineWrapColumnOrWidth(const XPlainTextEdit* self);
/**
 * @brief      设置换行宽度/列数（对标 QTextEdit::setLineWrapColumnOrWidth）。
 * @details    语义随换行模式：FixedPixelWidth 下为折行像素宽、
 *             FixedColumnWidth 下为每行字符列数；其余模式仅存储
 *             （对标 Qt：值只被 relayoutDocument 消费）。变更后立即
 *             重排（下发控制器）并刷新。
 * @param      self 目标控件；NULL 直接返回。
 * @param      w    像素宽或列数（Qt 原样保存，可为负）。
 */
void XPlainTextEdit_setLineWrapColumnOrWidth(XPlainTextEdit* self, int w);
/**
 * @brief      获取最大块数（对标 QPlainTextEdit::maximumBlockCount）。
 * @details    Qt 把值原样保存在文档上（含 0 与负值；负值探针返回 -4），
 *             本库同口径——0/负值仅表示不裁剪，不是「未设置」。
 */
int XPlainTextEdit_maximumBlockCount(const XPlainTextEdit* self);
/**
 * @brief      设置最大块数（对标 QPlainTextEdit::setMaximumBlockCount）。
 * @details    Qt 6.8 语义（qplaintextedit.cpp setMaximumBlockCount ->
 *             QTextDocument::setMaximumBlockCount，qtextdocument.cpp:
 *             518-524；本机探针：max=2 裁剪旧块、max=0 与 max=-4 均
 *             **无条件关闭撤销/重做** undoRedo=0）：
 *             ① 值原样保存（负值不忽略）；② `maximum > 0` 时把超出的旧块
 *             裁掉；③ **无条件**关闭撤销/重做（任何取值，包括 0/负值）。
 *             原实现忽略负值且壳侧不联动撤销开关（仅文档侧联动）。
 * @param      self 目标控件；可为 NULL。
 * @param      maximum 块数上限（任意 int）。
 * @return     无返回值。
 */
void XPlainTextEdit_setMaximumBlockCount(XPlainTextEdit* self, int maximum);
/**
 * @brief      设置占位文本。
 */
void XPlainTextEdit_setPlaceholderText(XPlainTextEdit* self, const char* utf8);
/**
 * @brief      获取占位文本。
 */
const char* XPlainTextEdit_placeholderText(const XPlainTextEdit* self);
/**
 * @brief      获取撤销重做开关。
 */
bool XPlainTextEdit_isUndoRedoEnabled(const XPlainTextEdit* self);
/**
 * @brief      设置撤销重做开关。
 */
void XPlainTextEdit_setUndoRedoEnabled(XPlainTextEdit* self, bool enable);

/* ==================== 光标几何与查找（对标 QPlainTextEdit public API） ==== */

/**
 * @brief      查询光标竖线矩形（对标 QPlainTextEdit::cursorRect）。
 * @details    矩形取自控制器 XTextControl_cursorRect（内容坐标：行高随
 *             控制器字体度量、X 按控制器字体测量光标前列宽），壳做视口
 *             换算（行左留白 2px、扣除垂直/水平滚动取值）后输出控件
 *             局部坐标。
 * @param      self 目标控件指针；NULL 时返回零矩形。
 * @return     光标矩形（宽度取控制器 cursorWidth，高度为一行行高）。
 */
XRect XPlainTextEdit_cursorRect(const XPlainTextEdit* self);

/**
 * @brief      指定 (行, 列) 的光标矩形（对标
 *             QPlainTextEdit::cursorRect(const QTextCursor&)）。
 * @details    QTextCursor 在本库窄化为 (可视行, 行内 UTF-8 字节列)：先同步
 *             控制器字体，按 xpe_ctlLineColToPos 换成绝对位置，取
 *             XTextControl_cursorRectAt（内容坐标），再复用无参版同一套
 *             视口平移（行左留白 2px、扣水平/垂直滚动）。越界/NULL 返回
 *             零矩形；无参版行为不变。
 * @param      self 目标控件指针；NULL 时返回零矩形。
 * @param      line 可视行号（0 起）；负数或超出可视行数返回零矩形。
 * @param      col 行内 UTF-8 字节列（越界由控制器钳位）；负数返回零矩形。
 * @return     控件局部坐标的光标矩形。
 */
XRect XPlainTextEdit_cursorRectAt(const XPlainTextEdit* self, int line, int col);

/**
 * @brief      返回坐标 pos 处的超链接锚点（对标 QPlainTextEdit::anchorAt）。
 * @details    先把控件局部点做视口→内容平移（行左留白 2px + 滚动取值，
 *             与 cursorForPosition 同一 xpe_toContentPos），再委托控制器
 *             XTextControl_anchorAtExact（ExactHit，未命中返回空串）。
 *             平铺纯文本无锚点时恒返回 0 长度字符串。
 * @param      self 目标控件指针；可为 NULL。
 * @param      pos 控件局部坐标点；可为 NULL。
 * @return     堆上新建的 XString*，调用方以 XClassDelete 释放；
 *             分配失败返回 NULL。
 */
XString* XPlainTextEdit_anchorAt(const XPlainTextEdit* self,
                                 const XPoint* pos);

/**
 * @brief      从当前光标处查找文本（对标 QPlainTextEdit::find）。
 * @details    委托控制器 find：flags 支持 FindBackward（1）、
 *             FindCaseSensitively（2）、FindWholeWords（4）——数值与
 *             QTextDocument::FindFlag 逐位一致，控制器三种标志都消费。
 *             命中后选区即命中串（Qt 语义），未命中保持原位。
 * @param      self 目标控件指针；NULL 时直接返回 false。
 * @param      text UTF-8 查找串；NULL 或空串返回 false。
 * @param      flags XTextDocument::FindFlag 位组合（默认 0 = 向前、
 *             不区分大小写、非整词）。
 * @return     命中返回 true；未命中返回 false。
 */
bool XPlainTextEdit_find(XPlainTextEdit* self, const char* text, int flags);

/**
 * @brief      从当前光标处按正则查找（对标 QPlainTextEdit 继承的
 *             QTextEdit::find(const QRegularExpression&, FindFlags) 重载；
 *             qtextedit.h:132）。
 * @details    委托控制器 XTextControl_findRegex：pattern 为 UTF-8 正则，
 *             flags 三标志同布尔 find；大小写由 flags 覆盖 pattern 自带
 *             选项（对齐 Qt 6.8.3 qtextdocument.cpp:1521-1525）。命中后
 *             选区即命中串、控制器重绘；本层再刷新控件。非法 pattern
 *             恒不命中。
 * @param      self 目标控件指针；NULL 时返回 false。
 * @param      pattern UTF-8 正则；NULL/空串返回 false。
 * @param      flags XTextDocument::FindFlag 位组合。
 * @return     命中返回 true；未命中返回 false。
 */
bool XPlainTextEdit_findRegex(XPlainTextEdit* self, const char* pattern,
                              int flags);

/**
 * @brief      设置光标位置（对标 QPlainTextEdit::setTextCursor 的行列简化）。
 * @details    行列换算为文档绝对位置后委托控制器 setTextCursor（无选区
 *             收拢）；行列越界时钳位到有效范围。光标行列查询统一走
 *             XPlainTextEdit_textCursor 的 x（行）/ y（列）分量
 *             （Qt 6.8 的 QPlainTextEdit 无 textCursorLine/Column 入口）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      line 目标行（0 起）。
 * @param      col 目标列（行内 UTF-8 字节偏移）。
 * @return     无返回值。
 */
void XPlainTextEdit_setTextCursor(XPlainTextEdit* self, int line, int col);

/* 【冗余 API 清理 2026-11-11】原 XPlainTextEdit_textCursorLine /
 * XPlainTextEdit_textCursorColumn 已删除：两者分别仅转调 cursorLine /
 * cursorColumn（纯别名）；Qt 6.8 的 QPlainTextEdit 无同名入口（光标行列
 * 经 QTextCursor::blockNumber/positionInBlock 查询，qtextcursor.h:190/54）。
 * 【P2-26/27 2026-11-13】cursorLine / cursorColumn 本体也已删除，查询口统一
 * 收敛为 XPlainTextEdit_textCursor（x=行 / y=列）。 */

/* ==================== 编辑槽（对标 public slots） ==================== */

void XPlainTextEdit_undo(XPlainTextEdit* self);

/* ==================== 状态族与信号（2026-09-18 批次） ==================== */

int XPlainTextEdit_blockCount(const XPlainTextEdit* self);
/**
 * @brief      可视行数（对标 QPlainTextEdit::lineCount，可视行口径）。
 * @details    WidgetWidth 软换行时逻辑行折为多可视行，本查询返回折行
 *             后的总行数；NoWrap 时与 blockCount 相等。
 */
int XPlainTextEdit_lineCount(const XPlainTextEdit* self);
bool XPlainTextEdit_canPaste(const XPlainTextEdit* self);
void XPlainTextEdit_setCursorWidth(XPlainTextEdit* self, int width);
int XPlainTextEdit_cursorWidth(const XPlainTextEdit* self);
/**
 * @brief      把当前光标所在行竖向居中到视口（对标
 *             QPlainTextEdit::centerCursor()，qplaintextedit.h:143）。
 * @details    Qt 的实现是 `d->ensureVisible(textCursor().position(),
 *             center=true, forceCenter=true)`（qplaintextedit.cpp:3107-
 *             3111）：**只动竖条**（Qt 的 ensureVisible 只改
 *             verticalOffset），把光标行放到视口高度中央；forceCenter
 *             语义 = 光标本来就在视口内也照居中（与
 *             ensureCursorVisible 的「仅越出视口才按最小量滚动」不同）。
 *             本库以光标矩形（已扣垂直滚动取值）与视口高的差量换算：
 *             `v += cursorRect.y + cursorRect.height/2 - height/2`，
 *             再由滚动条钳位到合法区间。
 * @param      self 目标控件；NULL 或竖向滚动条不可用时无操作。
 * @return     无返回值（与 Qt 的 `void centerCursor()` 同签名同语义）。
 */
void XPlainTextEdit_centerCursor(XPlainTextEdit* self);
void XPlainTextEdit_setCenterOnScroll(XPlainTextEdit* self, bool on);
bool XPlainTextEdit_centerOnScroll(const XPlainTextEdit* self);
void XPlainTextEdit_setBackgroundVisible(XPlainTextEdit* self, bool visible);
bool XPlainTextEdit_backgroundVisible(const XPlainTextEdit* self);
void XPlainTextEdit_setTabChangesFocus(XPlainTextEdit* self, bool change);
bool XPlainTextEdit_tabChangesFocus(const XPlainTextEdit* self);
/**
 * @brief      设置 Tab 步进距离（对标 QPlainTextEdit::setTabStopDistance）。
 * @details    Qt 的参数类型是 qreal（qplaintextedit.h:135），默认 80（本机
 *             Qt 6.8 探针 QPlainTextEdit/QTextEdit 均 80.0）；本库改以
 *             double 承载同一属性（面板绘制仍按整像素取用）。取值范围同
 *             QTextOption：**负值忽略、0 原样接受**（Qt 探针
 *             setTabStopDistance(0) 返回 0.0、setTabStopDistance(-5)
 *             保持原值）。
 * @param      self 目标控件；可为 NULL。
 * @param      distance 步进距离（像素，浮点）。
 */
void XPlainTextEdit_setTabStopDistance(XPlainTextEdit* self, double distance);
/** @brief 查询 Tab 步进距离（对标 QPlainTextEdit::tabStopDistance；默认 80）。 */
double XPlainTextEdit_tabStopDistance(const XPlainTextEdit* self);
void XPlainTextEdit_setOverwriteMode(XPlainTextEdit* self, bool overwrite);
bool XPlainTextEdit_overwriteMode(const XPlainTextEdit* self);
void XPlainTextEdit_setWordWrapMode(XPlainTextEdit* self, int mode);
int XPlainTextEdit_wordWrapMode(const XPlainTextEdit* self);
void XPlainTextEdit_setTextInteractionFlags(XPlainTextEdit* self, int flags);
int XPlainTextEdit_textInteractionFlags(const XPlainTextEdit* self);
/**
 * @brief      输入法查询（带备用参数重载，对标
 *             QPlainTextEdit::inputMethodQuery(Qt::InputMethodQuery,
 *             QVariant) const；qplaintextedit.h:153）。
 * @details    Qt 6.8 的两参重载：ImEnabled 回 isEnabled&&!isReadOnly、
 *             ImHints/ImInputItemClipRectangle 走 QWidget、ImReadOnly 回
 *             isReadOnly()，其余查询把 argument 平移到内容坐标后交
 *             QWidgetTextControl（qplaintextedit.cpp:2207-2248）。
 *             本库直接问 `XTextControl_inputMethodQuery(ctl, query,
 *             argument, &value)`（同一查询口，argument 透传），
 *             结果编码与本类单参虚槽完全一致（1 整数→Int32 / 2 布尔→
 *             Bool / 3 文本→String / 4 矩形→User 的 XRectF，矩形做视口
 *             换算）；控制器缺席/不支持时回落基类默认复刻。
 *             argument 承载（两种都收）：Int32 = 文档绝对字节位置；
 *             User 的 XPointF = 控件局部点，按 FuzzyHit 命中成文档位置
 *             （同 Qt 的 cursorForPosition 口径）。**只有
 *             ImCursorPosition/ImAbsolutePosition 消费它**——QWidgetText-
 *             Control 也只在这两项读 argument 的点
 *             （qwidgettextcontrol.cpp:2168-2205）；其余查询按「无参数」
 *             转发（控制器把 argument 当长度上限，传点会错义）。
 * @param      self 目标控件；可为 NULL（返回 NULL，等价无效 QVariant）。
 * @param      property 查询项（XInputMethodQuery）。
 * @param      argument 备用参数；可为 NULL（按无参数处理）。
 * @return     新建 XVariant（调用方以 XClassDelete 释放）；不支持返回 NULL。
 */
XVariant* XPlainTextEdit_inputMethodQuery_2(const XPlainTextEdit* self,
                                            int property,
                                            const XVariant* argument);
/**
 * @brief      设置文档标题（对标 QPlainTextEdit::setDocumentTitle）。
 * @details    Qt 的实现在头文件里是 inline（qplaintextedit.h:83-84）：
 *             `document()->setMetaInformation(DocumentTitle, title)` ⇒
 *             **标题属于文档元信息，不是控件属性**。本函数经
 *             XPlainTextEdit_document() 调
 *             XTextDocument_setMetaInformation（XTextDocument.h:951）；
 *             壳字段 m_documentTitle 仅保留为镜像（XTEXTDOCUMENT_ON=0
 *             裁剪档/文档不可用时由 getter 回落，保持旧行为）。
 *             标题不参与格式化、不改变正文，也不触发重绘（Qt 的
 *             setMetaInformation 无信号）。
 * @param      self 目标控件；NULL 无操作。
 * @param      title 标题；NULL 等价空串（Qt 传空 QString）。
 */
void XPlainTextEdit_setDocumentTitle(XPlainTextEdit* self, const XString* title);
/** @brief 同 setDocumentTitle 的 UTF-8 形态（对标 QString 入参）。 */
void XPlainTextEdit_setDocumentTitle_2(XPlainTextEdit* self, const char* utf8);
/**
 * @brief      查询文档标题（对标 QPlainTextEdit::documentTitle）。
 * @details    Qt 在头文件里是 inline（qplaintextedit.h:85-86）：
 *             `document()->metaInformation(DocumentTitle)` ⇒ 真源是**文档
 *             元信息**（setHtml 从 `<title>` 导入的值、setDocumentTitle
 *             写入的值都在这里，也就是 setDocument 换入外部文档后读新
 *             文档的标题）。本函数**有文档就只读文档 meta**（空就是空串：
 *             setPlainText/clear 清掉文档标题后 getter 随之为空，Qt
 *             qplaintextedit.h:85-86 无镜像回看规则）；只有文档缺席
 *             （XTEXTDOCUMENT_ON=0 裁剪档/创建失败）才回落壳字段镜像。
 * @param      self 目标控件；可为 NULL（返回空串的新建对象）。
 * @return     新建 XString 拷贝（调用方 XClassDelete 释放）；分配失败
 *             NULL。
 */
XString* XPlainTextEdit_documentTitle(const XPlainTextEdit* self);
void XPlainTextEdit_moveCursor(XPlainTextEdit* self, int operation, int mode);
/**
 * @brief      在文档尾部追加一段 HTML（对标 QPlainTextEdit::appendHtml）。
 * @details    Qt 语义（qplaintextedit.cpp:3068-3072 →
 *             QPlainTextEditPrivate::append :2985-3045 →
 *             QWidgetTextControlPrivate::append :3237-3265）：文末新起一段，
 *             `QTextCursor::insertHtml` 把片段**按字符格式解析进文档**
 *             （rich 保留 b/i/u/s/font/… 与锚点），显示仍由
 *             QPlainTextDocumentLayout 按纯文本画——即「文档层保格式、
 *             显示纯文本」。本实现同口径：
 *             - 文档层：复用 XTextDocument 的真 HTML 解析器
 *               （XTextDocument_appendHtml → xtd_parseHtml，与 setHtml/
 *               XTextEdit_insertHtml 同源单一定义点）追加格式片段；此前
 *               已由 appendHtml 建立的格式跨多次追加保留；
 *             - 显示层：仍走 XTextControl_appendHtml（剥标签 + 锚点提取 +
 *               行模型），逐字保持既有显示行为；
 *             - maximumBlockCount>0 时与 Qt 一致：追加后裁掉最旧块
 *               （QPlainTextEditPrivate::append 的「临时关上限 → 追加 →
 *               裁首块」口径）。
 * @note       **有界差异**：① 文档镜像由控制器文本变更按纯文本重建
 *             （xtc_syncDocumentMirror）⇒ appendHtml 之后任一明文编辑会
 *             让既有格式退化为纯文本（与 Qt「文档即真源」不同）；② 多次
 *             追加的旧格式经文档 HTML 往返（toHtml→setHtml）承载，文档级
 *             `<a name>` 命名锚点不在导出子集内（控件层 anchorAt 的 href
 *             锚点仍由控制器另行登记，不受影响）；③ 文档层受
 *             XTD_MAX_BLOCKS 块数上限约束。
 * @param      self 目标控件；可为 NULL。
 * @param      html UTF-8 HTML 源；NULL 无操作（空串按 Qt：非空文档追加
 *             一个空段，空文档无变化）。
 */
void XPlainTextEdit_appendHtml(XPlainTextEdit* self, const char* html);
/**
 * @brief      打印文档（对标 QPlainTextEdit::print，qplaintextedit.h:148）。
 * @details    Qt 语义：把文档排版输出到分页打印设备。2026-11-18 B4：由
 *             「空承载」改为**真打印**——经文档级 `XTextDocument_print`
 *             （分页 + 页码）把本控件的文档输出到打印设备。
 * @note       **设备类型差异**：框架无 QPagedPaintDevice ⇒ 设备参数是
 *             通用 `XPaintDevice*`（如 `XImage_paintDevice(img)`）。
 *             本层有一道**尽力而为**的设备守卫：它**读取**设备字段做
 *             判别，**不是类型安全的**（非设备指针可能被误放行）——不
 *             放行时**不调用设备的绘制入口**、不改文档内容、不崩，
 *             但不可依赖它挡野指针；调用方必须传入真实 XPaintDevice*。
 * @param      self 目标控件指针；可为 NULL。
 * @param      printer 打印设备指针（XPaintDevice*，借用）；可为 NULL。
 * @return     无返回值。
 */
void XPlainTextEdit_print(XPlainTextEdit* self, void* printer);
void* XPlainTextEdit_undoAvailable_signal(XPlainTextEdit* self, bool available);
void* XPlainTextEdit_redoAvailable_signal(XPlainTextEdit* self, bool available);
void* XPlainTextEdit_copyAvailable_signal(XPlainTextEdit* self, bool available);
void* XPlainTextEdit_modificationChanged_signal(XPlainTextEdit* self, bool changed);
void* XPlainTextEdit_blockCountChanged_signal(XPlainTextEdit* self, int newCount);
/** @brief XPlain文本Editredo（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 无返回值。
 */
void XPlainTextEdit_redo(XPlainTextEdit* self);
/**
 * @brief      复制。
 */
void XPlainTextEdit_copy(XPlainTextEdit* self);
/**
 * @brief      剪切。
 */
void XPlainTextEdit_cut(XPlainTextEdit* self);
/**
 * @brief      粘贴。
 */
void XPlainTextEdit_paste(XPlainTextEdit* self);
/**
 * @brief      全选。
 */
void XPlainTextEdit_selectAll(XPlainTextEdit* self);
/**
 * @brief      确保光标可见。
 */
void XPlainTextEdit_ensureCursorVisible(XPlainTextEdit* self);

/* ==================== 光标/格式/文档/额外选区/缩放（2026-09-17 批次） ==== */

/**
 * @brief      返回坐标 pos 处的光标位置（对标 QPlainTextEdit::cursorForPosition）。
 * @details    壳做视口→内容坐标平移（行左留白 2px、加回垂直滚动值）
 *             后委托控制器命中测试，再换算为 (行, 列) 承载。与
 *             cursorRect/paintEvent 同一控制器度量口径。
 * @param      self 目标控件指针；NULL 时返回 {0,0}。
 * @param      pos 视口局部坐标点；NULL 时返回 {0,0}。
 * @return     光标位置承载：x = 行号（0 起），y = 列（行内 UTF-8 字节
 *             偏移）。Qt 返回 QTextCursor，此处以 XPoint 平铺承载。
 */
XPoint XPlainTextEdit_cursorForPosition(const XPlainTextEdit* self,
                                        const XPoint* pos);

#if XMENU_ON
/**
 * @brief      创建标准右键菜单（对标 QPlainTextEdit::createStandardContextMenu）。
 * @details    委托控制器 XTextControl_createStandardContextMenu：动作
 *             集合（撤销/重做/剪切/复制/粘贴/删除/全选）与灰化条件
 *             （撤销/重做栈、选区、剪贴板）全部读取控制器状态；
 *             只读时仅提供复制/全选。弹出（popup）与 DeleteOnClose 由
 *             调用方负责（参照 contextMenuEvent 用法）。
 * @param      self 目标控件指针；可为 NULL（返回 NULL）。
 * @return     新建的 XMenu*；所有权转移给调用方（用 XClassDelete
 *             释放）；创建失败返回 NULL。
 */
XMenu* XPlainTextEdit_createStandardContextMenu(XPlainTextEdit* self);

/**
 * @brief      带右键位置的标准菜单（对标
 *             QPlainTextEdit::createStandardContextMenu(const QPoint&)）。
 * @details    先把控件局部点按 xpe_toContentPos 换成内容坐标，再委托控制器
 *             XTextControl_createStandardContextMenuAt；位置敏感动作按点击
 *             处的选区/锚点启用。无参版保持旧路径（不读位置）。
 * @param      self 目标控件指针；可为 NULL（返回 NULL）。
 * @param      pos 控件局部坐标点；NULL 时退回无参版语义。
 * @return     新建的 XMenu*；所有权转移给调用方；创建失败返回 NULL。
 */
XMenu* XPlainTextEdit_createStandardContextMenu_2(XPlainTextEdit* self,
                                                  const XPoint* pos);
#endif /* XMENU_ON */

/**
 * @brief      获取当前字符格式位集（Bold/Italic/Underline 便捷映射；
 *             对标 QPlainTextEdit::currentCharFormat 的 int 简化口）。
 * @details    委托控制器：返回当前插入格式三位的投影
 *             （XTextEditCharFormatProp 位值 0x01/0x02/0x04）。族名/字号/
 *             前景背景等富属性用 XPlainTextEdit_currentCharFormatEx 读取。
 * @param      self 目标控件指针；NULL 时返回 0。
 * @return     当前字符格式位值。
 */
int XPlainTextEdit_currentCharFormat(const XPlainTextEdit* self);

/**
 * @brief      设置当前字符格式位集（替换语义；int 简化口）。
 * @details    委托控制器：三位翻译成显式属性整体替换当前插入格式
 *             （未置位 = 显式假），族名/字号等富属性随之清空。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      format 字符格式位值。
 * @return     无返回值。
 */
void XPlainTextEdit_setCurrentCharFormat(XPlainTextEdit* self, int format);

/**
 * @brief      合并字符格式位集（仅置位方向；int 简化口）。
 * @note       旧简化承载：位值是 Bold/Italic/Underline 的便捷映射，按
 *             置位方向并入当前格式（未置位位不动）。Qt 的真语义是
 *             QTextCharFormat 逐属性合并 ⇒ 见
 *             XPlainTextEdit_mergeCurrentCharFormatEx。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      format 待合并的格式位值。
 * @return     无返回值。
 */
void XPlainTextEdit_mergeCurrentCharFormat(XPlainTextEdit* self, int format);

#if XTEXTDOCUMENT_ON
/**
 * @brief      合并字符格式（对标 QPlainTextEdit::mergeCurrentCharFormat(
 *             const QTextCharFormat&)，qplaintextedit.cpp:2653-2657）。
 * @details    委托控制器 XTextControl_mergeCurrentCharFormatEx：只把
 *             modifier 中 **hasProperty 为真**的键并入当前插入格式
 *             （XTextFormat.h:337 的口径；冲突 modifier 优先），未置键
 *             保持不变；空格式 merge 不改状态。显式写入缺省值（如
 *             fontWeight=Normal）同样覆盖既有粗体。
 * @note       **选区口径（SP-05 2026-12-05 起）**：有选区时按 Qt 落选区
 *             ——modifier 合并进选区覆盖的镜像文档片段
 *             （XTextDocument_setCharFormatRange merge；对标
 *             QTextCursor::mergeCharFormat 的 setCharFormat(MergeFormat)，
 *             qtextcursor.cpp:1917-1932），可经 XPlainTextEdit_document() +
 *             XTextDocument_charFormatAt 查回。**有界差异**：本控制器是
 *             平铺纯文本模型（无逐字符格式、也不渲染富格式），内容变更时
 *             镜像文档按纯文本重建（xtc_syncDocumentMirror）⇒ 落下的格式
 *             在下次内容变更后丢失；无选区仍只改当前插入格式（后续输入的
 *             格式状态）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      modifier 待合并格式（借用；NULL 时无操作）。
 * @return     无返回值。
 */
void XPlainTextEdit_mergeCurrentCharFormatEx(XPlainTextEdit* self,
                                             const XTextCharFormat* modifier);

/**
 * @brief      设置当前字符格式（对标 QPlainTextEdit::setCurrentCharFormat(
 *             const QTextCharFormat&)，qplaintextedit.cpp:2665-2669）。
 * @details    委托控制器：**整体替换**当前插入格式（不是逐属性合并）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      format 新格式（借用；NULL 时无操作）。
 * @return     无返回值。
 */
void XPlainTextEdit_setCurrentCharFormatEx(XPlainTextEdit* self,
                                           const XTextCharFormat* format);

/**
 * @brief      取当前插入字符格式（对标 QPlainTextEdit::currentCharFormat()
 *             的 QTextCharFormat 版，qplaintextedit.cpp:2674-2678）。
 * @warning    out 必须是**已初始化**的格式（XTextCharFormat_make /
 *             XTextCharFormat_init）；拷贝进 out 后由调用方
 *             XTextFormat_deinit 释放。out 为 NULL 时无操作。
 * @param      self 目标控件指针；NULL 时把 out 置为空字符格式。
 * @param      out 输出格式。
 * @return     无返回值。
 */
void XPlainTextEdit_currentCharFormatEx(const XPlainTextEdit* self,
                                        XTextCharFormat* out);
#endif /* XTEXTDOCUMENT_ON */

#if XTEXTDOCUMENT_ON
/**
 * @brief      返回内部富文本文档（对标 QPlainTextEdit::document）。
 * @details    委托控制器：文档归属见控制器的 owned 口径（P0-28）——
 *             未经 setDocument 换入外部文档时是控制器 init 创建、
 *             由控制器拥有；换入外部文档后所有权仍在调用方。
 *             无论哪种情形，本接口返回的都是**借用**指针。
 * @note       借用指针直至控件析构或再次 setDocument 前有效。
 * @param      self 目标控件指针；NULL 时返回 NULL。
 * @return     借用的 XTextDocument*；调用方不得释放。
 */
XTextDocument* XPlainTextEdit_document(const XPlainTextEdit* self);

/**
 * @brief      设置富文本文档（对标 QPlainTextEdit::setDocument 简化版）。
 * @details    委托控制器 setDocument：**不接管所有权**（P0-28，与 Qt
 *             QPlainTextEdit::setDocument 同——Qt 的文档由调用方/父对象
 *             管理，控件文档换挂时旧文档不会 delete）。换入时把其纯文本
 *             镜像到控制器行模型，文档本身仍归调用方（借用，调用方保证
 *             生命周期覆盖使用期，并在控件仍引用它时不得释放）；传 NULL
 *             时新建空内部文档（对标 Qt 的空文档回退，内部文档由控制器
 *             拥有并在析构释放）。
 * @note       **源级契约变更**（2026-11-11）：旧实现声明「传入后所有权归
 *             控制器」并会释放旧文档；现仓调用点 0 处，库外调用方若已按
 *             「接管」使用，请改为自行释放文档（迁移说明见本批 gaps）。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      doc 新文档（借用；可为 NULL ⇒ 回退内部空文档）。
 * @return     无返回值。
 */
void XPlainTextEdit_setDocument(XPlainTextEdit* self, XTextDocument* doc);
#endif /* XTEXTDOCUMENT_ON */

/**
 * @brief      读取额外选择集（对标 QPlainTextEdit::extraSelections）。
 * @details    读控制器额外选择集并换算为 (行, 列, 长度) 承载输出。
 * @param      self 目标控件指针；NULL 时返回 0 且 *selections 置 NULL。
 * @param      selections 输出借用数组首地址；可为 NULL（只要条目数）。
 * @return     条目数（无额外选择时为 0）。
 */
int XPlainTextEdit_extraSelections(const XPlainTextEdit* self,
                                   const XPlainTextEditExtraSelection** selections);

/**
 * @brief      设置额外选择集（对标 QPlainTextEdit::setExtraSelections）。
 * @details    换算为文档绝对字节区间后整体写入控制器（拷贝语义），
 *             并请求重绘；高亮由 XTextControl_draw 渲染。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      selections 条目数组；NULL 视为清空。
 * @param      count 条目数；负值按 0 处理。
 * @return     无返回值。
 */
void XPlainTextEdit_setExtraSelections(XPlainTextEdit* self,
                                       const XPlainTextEditExtraSelection* selections,
                                       int count);

/**
 * @brief      载入资源（对标 QPlainTextEdit::loadResource **virtual**，
 *             qplaintextedit.h:121）。
 * @details    委托控制器 loadResource：平铺模型无资源存储，与 Qt
 *             默认实现"找不到返回无效 QVariant"对齐，恒返回 NULL。
 *             〔2026-11-21 开放〕本入口现为**虚槽分派入口**：派生控件在
 *             `XVTABLE_OVERLOAD_DEFAULT(EXPlainTextEdit_LoadResource, …)`
 *             挂自己的实现即可接管；未挂表时走基类缺省
 *             （VXPlainTextEdit_loadResource，行为与改造前逐条一致）。
 *             派生槽内要回落基类口径用 `XClass_Parent(XPlainTextEdit,
 *             EXPlainTextEdit_LoadResource,
 *             XVariant*(*)(XPlainTextEdit*, int, const char*))`。
 * @param      self 目标控件指针；可为 NULL。
 * @param      name 资源名称；可为 NULL。
 * @return     基类缺省恒返回 NULL（未找到）；派生实现可返回自有资源变体
 *             （调用方 XClassDelete 释放）。
 */
XVariant* XPlainTextEdit_loadResource(XPlainTextEdit* self, int type,
                                      const char* name);

/**
 * @brief      返回文本光标（对标 QPlainTextEdit::textCursor 承载版）。
 * @details    控制器光标绝对位置换算为 XPoint 承载：x = 行号（0 起），
 *             y = 列（行内 UTF-8 字节偏移）；与 setTextCursor(line, col)
 *             同源，是光标行列的唯一查询入口（P2-26/27 后 cursorLine /
 *             cursorColumn 已删）。
 * @param      self 目标控件指针；NULL 时返回 {0,0}。
 * @return     光标位置承载（x = 行，y = 列）。
 */
XPoint XPlainTextEdit_textCursor(const XPlainTextEdit* self);

/**
 * @brief      放大字体（对标 QPlainTextEdit::zoomIn）。
 * @details    控件字体点大小与像素字号同步增加 range（下限钳位 1），
 *             像素字号同步增减以保证点阵渲染路径视觉生效；字体变更
 *             同步下发控制器（行高/基线度量随字体刷新）。
 * @param      self 目标控件指针；NULL 或 range 为 0 时无操作。
 * @param      range 增量（点数）；可为 0。
 * @return     无返回值。
 */
void XPlainTextEdit_zoomIn(XPlainTextEdit* self, int range);

/**
 * @brief      缩小字体（对标 QPlainTextEdit::zoomOut）。
 * @details    等价 zoomIn(-range)：点大小与像素字号同步减少 range。
 * @param      self 目标控件指针；NULL 时无操作。
 * @param      range 减量（点数）。
 * @return     无返回值。
 */
void XPlainTextEdit_zoomOut(XPlainTextEdit* self, int range);

/* ==================== 选区查询（2026-09-17 补齐批次） ==================== */

/**
 * @brief      查询是否存在选区（对标 hasSelectedText；Qt 经
 *             textCursor().hasSelection() 承载）。
 * @details    委托控制器：光标位置与锚点不等即存在选区（锚点/位置
 *             模型，可跨行）。
 * @param      self 目标控件指针；NULL 时返回 false。
 * @return     存在选区返回 true。
 */
bool XPlainTextEdit_hasSelectedText(const XPlainTextEdit* self);

/**
 * @brief      导出选中文本（对标 selectedText 的平铺承载）。
 * @details    委托控制器选区导出（锚点到位置的文档区间，可跨行），
 *             返回堆拷贝；无选区返回 NULL。
 * @param      self 目标控件指针；NULL 或无选区时返回 NULL。
 * @return     堆拷贝（UTF-8，NUL 结尾），调用方以 XFree_System 释放；
 *             分配失败返回 NULL。
 */
char* XPlainTextEdit_selectedText(const XPlainTextEdit* self);

/* ==================== 信号 ==================== */

/**
 * @brief      文本变化信号（真发射；发射源为控制器 textChanged 转发）。
 */
void* XPlainTextEdit_textChanged_signal(XPlainTextEdit* self);
/**
 * @brief      光标位置变化信号（真发射；发射源为控制器
 *             cursorPositionChanged 转发）。
 */
void* XPlainTextEdit_cursorPositionChanged_signal(XPlainTextEdit* self);

/**
 * @brief      视口重绘请求信号（对标 QPlainTextEdit::updateRequest）。
 * @details    滚动或内容变化触发视口重绘时真发射，载荷为需要重绘的
 *             视口矩形与垂直滚动增量 dy（内容上移为正，0 表示全量）；
 *             self 非 NULL 且有已连接槽时经 XObject_emitSignal 同步
 *             通知，否则只返回信号标识。
 * @param      self 目标控件指针；可为 NULL。
 * @param      rect 需要重绘的视口区域；NULL 视为整个视口。
 * @param      dy 垂直滚动增量（像素）。
 * @return     不透明的 updateRequest 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XPlainTextEdit_updateRequest_signal(XPlainTextEdit* self,
                                          const XRect* rect, int dy);

/**
 * @brief      选区变化信号（对标 QPlainTextEdit::selectionChanged）。
 * @details    真发射：发射源为控制器 selectionChanged 转发（拖选/
 *             键盘扩选/双击选词/选区收拢等路径）。
 * @param      self 目标控件指针；可为 NULL。
 * @return     不透明的 selectionChanged 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XPlainTextEdit_selectionChanged_signal(XPlainTextEdit* self);

#endif /* XWIDGET_ON && XABSTRACTSCROLLAREA_ON && XPLAINTEXTEDIT_ON */

#endif /* XGUI_ON */

#endif /* XPLAINTEXTEDIT_H */
