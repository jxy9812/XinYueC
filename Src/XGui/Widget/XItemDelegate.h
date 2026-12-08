/**
 * @file       XItemDelegate.h
 * @brief      XItemDelegate 条目委托与编辑闭环（对标 Qt 6.8
 *             QAbstractItemDelegate/QStyledItemDelegate 编辑面）。
 * @details    承载条目编辑器生命周期五虚槽（createEditor/destroyEditor/
 *             setEditorData/setModelData/updateEditorGeometry，对标
 *             QAbstractItemDelegate 同名虚函数）与 commitData/closeEditor/
 *             sizeHintChanged 三信号（对标同名信号，
 *             EndEditHint 数值对齐 Qt）；默认实现（对标 Qt 缺省
 *             QStyledItemDelegate 的行文本编辑器路径）提供内嵌 XLineEdit
 *             编辑器：Enter/Tab 提交、Esc 放弃、失焦提交关闭（对标 Qt
 *             缺省编辑器事件过滤语义）。
 * @details    绘制面（paint/sizeHint）已实现：Paint/SizeHint 双虚槽参与
 *             **XTableView / XTableWidget / XListView / XTreeWidget** 的
 *             条目绘制与行高/列宽测算（真实调用点是这些派生类的 paintEvent
 *             与 resizeColumn/RowToContents；XAbstractItemView 基类自身不含
 *             绘制/测算消费，它只提供共用的委托解析入口
 *             XAbstractItemView_resolveDelegate）。**[delegate-gate
 *             2026-11-28] 缺省路径走委托 paint**：四视图的条目内容一律由
 *             生效委托（含未覆写 Paint 的缺省委托）绘制，视图不再自绘；
 *             **缺省 SizeHint 槽不是 0×0 哨兵**（2026-11-21 B25 对齐
 *             Qt 6.8 `QItemDelegate::sizeHint`，qitemdelegate.cpp:448-462）：
 *             按「SizeHintRole 优先 → 否则装饰/勾选/显示三矩形布局后取并集
 *             尺寸」返回**真实尺寸**（框架口径为内容尺寸，样式边距由视图侧
 *             叠加 ⇒ 既有表格的行高/列宽像素零漂移；详见 sizeHint_base
 *             @note 的逐条差异）。
 *             **缺省 Paint 槽本身是「最小真实绘制」**（2026-11-18 对齐
 *             Qt 6.8 `QItemDelegate::paint`，qitemdelegate.cpp:366-436：
 *             基类 paint 真绘制 drawBackground/drawDecoration/drawDisplay，
 *             **不是**空操作）：按 option 落墨——背景/选中态 + 勾选框
 *             （HasCheckIndicator 特征位）+ 装饰（图标）+ 文本（省略 +
 *             对齐；option.m_features 置 WrapText 时按条目宽经 XTextLayout
 *             真换行，见 XItemDelegate_drawText）+ 焦点框（State_HasFocus）。
 *             **[delegate-gate 2026-11-28] 缺省 Paint 是四视图条目内容的
 *             统一渲染路径**（对标 Qt「视图只画行底/网格/分支，条目内容
 *             一律 itemDelegateForIndex(index)->paint」的统一调用，
 *             qtableview.cpp:1054 / qlistview.cpp:1078 / qtreeview.cpp:1852）：
 *             XTableView / XTableWidget / XListView / XTreeWidget 的
 *             paintEvent 逐格解析生效委托并经 XItemDelegate_paint_base
 *             分派，**缺省委托（未覆写 Paint）同样被消费**——
 *             `paintOverridden` 闸已拆除，视图不再自绘条目内容，
 *             也不存在「自绘 + 委托」双画；裸视图装饰（role 表 XImage*）
 *             由缺省 Paint 经 view/row/col 自持取数（对标 QItemDelegate
 *             的 d->rect(option, index, DecorationRole)，qitemdelegate.cpp:382）。
 *             直接调用 `XItemDelegate_paint_base` 即等价复用整套缺省条目
 *             绘制（自绘视图/预览图）。
 *             hasClipping/setClipping 门控绘制裁剪（paint_base 在委托覆写
 *             Paint 时按位施加条目矩形裁剪）；itemEditorFactory/
 *             setItemEditorFactory **仅承载与查询**（借用指针，委托不析构）：
 *             〔2026-11-30 doc-fix 订正：旧注「框架尚无 XItemEditorFactory
 *             类型，故 createEditor 未接工厂」已过时——工厂类型已于
 *             2026-11-24 V6 落地（XItemEditorFactory.h），缺省 createEditor
 *             **已接显式工厂**（XItemDelegate.c VXItemDelegate_defaultCreateEditor
 *             ：已设置 m_itemEditorFactory 即先走
 *             XItemEditorFactory_createEditor(userType=10)，Qt
 *             qitemdelegate.cpp:472-494 口径；产出统一
 *             WheelFocus + 装提交链事件过滤器）；工厂返回 NULL 或未设工厂
 *             时回落内嵌 XItemLineEditor——后者承载 Return/Esc/Tab 的
 *             提交/放弃键处理，故不换裸缺省工厂，与 Qt「未设也走
 *             defaultFactory()」的有界差异已登记（实现注同段）。〕
 * @note       模块总开关 XTABLEWIDGET_ON；XObject 派生。委托为借用承载
 *             （视图不析构用户委托，仅析构自己懒创建的默认委托）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XITEMDELEGATE_H
#define XITEMDELEGATE_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XObject.h"

struct XItemEditorFactory; /* 编辑器工厂（XItemEditorFactory.h；借用指针）。 */
#include "XWidget.h"
#include "XAbstractItemView.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/**
 * @brief      条目文本左右内边距（像素）。
 * @details    **单行**路径的右内边距与缺省 Paint 的换行起笔侧基数
 *             （4px，本框架既有绘制与测算的既定边距，`XTableView.c` 的
 *             XTV_CONTENT_HMARGIN；XTableView.c 以编译期断言锁死两处
 *             相等，不得各写一份）。〔L4717 2026-12-01 订正〕Qt 缺省样式
 *             `PM_FocusFrameHMargin + 1` 的实测值是 **3px**（该度量缺省
 *             dpiScaled(2)，XCommonStyle.c:4520-4521；+1 先例
 *             XCommonStyle.c:4609）——本常量 4 ≠ 3，旧注释「与 Qt 实测
 *             同位」的声称有误。**换行**路径已改按 Qt textMargin 算式
 *             每侧扣 metric+1（qitemdelegate.cpp:619-620；XItemDelegate.c
 *             的 xiid_wrapHMargin 单源），本常量只服务单行右内缩，不再
 *             是换行可用宽的口径。
 */
#define XITEMDELEGATE_TEXT_HMARGIN 4

/**
 * @brief      编辑器关闭提示（对标 QAbstractItemDelegate::EndEditHint，
 *             数值一致）。
 */
typedef enum XItemDelegateEndEditHint
{
    XItemDelegateEndEditHint_NoHint = 0,            /**< 无提示（提交分支，对齐 NoHint）。 */
    XItemDelegateEndEditHint_EditNextItem = 1,      /**< 关闭后编辑下一项（对齐 EditNextItem）。 */
    XItemDelegateEndEditHint_EditPreviousItem = 2,  /**< 关闭后编辑上一项（对齐 EditPreviousItem）。 */
    XItemDelegateEndEditHint_SubmitModelCache = 3,  /**< 提交模型缓存（对齐 SubmitModelCache；本库与 NoHint 同为提交分支）。 */
    XItemDelegateEndEditHint_RevertModelCache = 4   /**< 放弃修改（对齐 RevertModelCache；唯一放弃分支）。 */
} XItemDelegateEndEditHint;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XItemDelegate)
XCLASS_DEFINE_ENUM(XItemDelegate, CreateEditor) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XItemDelegate, DestroyEditor),
XCLASS_DEFINE_ENUM(XItemDelegate, SetEditorData),
XCLASS_DEFINE_ENUM(XItemDelegate, SetModelData),
XCLASS_DEFINE_ENUM(XItemDelegate, UpdateEditorGeometry),
/** @brief 条目绘制虚槽（对标 QItemDelegate::paint；虚槽分派；缺省实现为
 *        **最小真实绘制**——背景/选中态 + 装饰（图标）+ 文本，按 option
 *        落墨，见 paint_base @note）。 */
XCLASS_DEFINE_ENUM(XItemDelegate, Paint),
/** @brief 条目尺寸提示虚槽（对标 QItemDelegate::sizeHint；虚槽分派；缺省
 *        实现按 Qt 口径返回**真实尺寸**（SizeHintRole 优先 + 布局矩形并集），
 *        不再是 0×0「无意见」哨兵——见 sizeHint_base @note）。 */
XCLASS_DEFINE_ENUM(XItemDelegate, SizeHint),
XCLASS_DEFINE_END(XItemDelegate)

/**
 * @brief      条目委托对象；m_base 必须是第一个成员（嵌 XObject）。
 * @details    对标 QAbstractItemDelegate：XObject 基座承载 commitData/
 *             closeEditor 信号；编辑器四虚槽经类虚表分派，默认实现为
 *             QStyledItemDelegate 的行文本编辑器路径。调用方不得手工
 *             修改字段；派生委托按 XClass 惯例本地派生并覆写虚槽。
 */
typedef struct XItemDelegate
{
    XObject m_base; /**< 基类成员；必须是第一个，由 XClass 管理。 */
    bool m_clipPainting; /**< 绘制裁剪开关（对标 QItemDelegate::clipping，缺省 true）。
                              paint_base 在派生委托覆写 Paint 时按此位给绘制器施加
                              条目矩形裁剪（对齐 Qt `if (d->clipPainting)
                              painter->setClipRect(opt.rect)`）。 */
    struct XItemEditorFactory* m_itemEditorFactory; /**< 编辑器工厂（对标
                                    QItemDelegate::itemEditorFactory；缺省 NULL=走
                                    框架内嵌行编辑器缺省路径）。仅承载（生命周期归
                                    调用方）。 */
} XItemDelegate;

/** @brief 编辑器创建虚槽签名（对标 createEditor(parent, option, index)；
 *         parent 由 view 承载、option 以条目几何在 updateEditorGeometry
 *         阶段生效，见各虚槽 @note）。 */
typedef XWidget* (*XItemDelegate_CreateEditorFunc)(
    XItemDelegate* self, XAbstractItemView* view, int row, int col);
/** @brief 编辑器销毁虚槽签名（对标 destroyEditor(editor, index)；
 *         几何/模型索引参数在销毁路径不参与，简化为编辑器单参）。 */
typedef void (*XItemDelegate_DestroyEditorFunc)(XItemDelegate* self,
                                                XWidget* editor);
/** @brief 编辑器数据装载虚槽签名（对标 setEditorData(editor, index)）。 */
typedef void (*XItemDelegate_SetEditorDataFunc)(
    XItemDelegate* self, XWidget* editor, XAbstractItemView* view,
    int row, int col);
/** @brief 编辑器数据回写虚槽签名（对标 setModelData(editor, model, index)；
 *         model 经 view->m_model 取用）。 */
typedef void (*XItemDelegate_SetModelDataFunc)(
    XItemDelegate* self, XWidget* editor, XAbstractItemView* view,
    int row, int col);
/** @brief 编辑器几何虚槽签名（对标 updateEditorGeometry(editor, option,
 *         index)；条目矩形已按 visualRect 换算为视图局部坐标）。 */
typedef void (*XItemDelegate_UpdateEditorGeometryFunc)(
    XItemDelegate* self, XWidget* editor, const XRect* cellRect);
/** @brief 条目绘制虚槽签名（对标 paint(painter, option, index)；option 为
 *        条目样式选项——矩形/状态/字体/调色板/对齐/省略模式，由调用方按格填充）。 */
typedef void (*XItemDelegate_PaintFunc)(XItemDelegate* self, XPainter* painter,
                                       XStyleOptionViewItem* option,
                                       XAbstractItemView* view, int row,
                                       int col);
/** @brief 条目尺寸提示虚槽签名（对标 sizeHint(option, index)）。 */
typedef XSize (*XItemDelegate_SizeHintFunc)(XItemDelegate* self,
                                            XStyleOptionViewItem* option,
                                            XAbstractItemView* view, int row,
                                            int col);

/* ==================== 生命周期 ==================== */

XVtable* XItemDelegate_class_init(void);
/** @brief 初始化条目委托。 @param self 目标对象；不可为 NULL。 */
void XItemDelegate_init(XItemDelegate* self);
/** @brief 使用指定内存类型创建条目委托。
 * @param memory 内存类型。 @return 新建对象；失败 NULL。 */
XItemDelegate* XItemDelegate_create_ex(XMemoryType memory);
#define XItemDelegate_create() \
    XItemDelegate_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/* ==================== 编辑器生命周期（查表分派入口；对外唯一入口
   一律 `_base`，用户 2026-11-14 定案） ==================== */

/**
 * @brief 创建条目编辑器（对标 createEditor；虚槽分派）。
 *
 *        编辑器以 view 为父控件（对标 createEditor 的 parent 参数）；
 *        返回的控件指针所有权移交调用方（视图在 closeEditor 时析构，
 *        对标 Qt 视图托管编辑器生命周期）。
 *
 * @param self 目标委托。
 * @param view 发起编辑的视图（提供模型数据与父控件承载）。
 * @param row 行号。
 * @param col 列号。
 * @return 编辑器控件指针；委托为空、派生实现放弃或分配失败返回 NULL。
 * @note  虚函数入口只留 `_base`，函数体直接按 EXItemDelegate_CreateEditor
 *        虚表槽分派；不提供无后缀同名公开入口，也不通过另一函数二级
 *        转发。派生类业务实现仍是 static VX* 直挂虚表。
 */
XWidget* XItemDelegate_createEditor_base(XItemDelegate* self,
                                         XAbstractItemView* view,
                                         int row, int col);
/**
 * @brief 销毁条目编辑器（对标 QAbstractItemDelegate::destroyEditor；虚槽分派）。
 *
 *        默认实现与 Qt 一致走**延迟销毁**（Qt 原文
 *        qabstractitemdelegate.cpp:237-241：`editor->deleteLater();`）；
 *        本库对应 `XObject_deleteLater`。视图在 closeEditor 收口时应经本
 *        入口释放编辑器（Qt QAbstractItemView::closeEditor 调
 *        delegate->destroyEditor）——视图侧接线属基础层职责，见 batch
 *        baseNeeds 记录。
 *
 * @param self 目标委托（可为 NULL：无操作）。
 * @param editor 编辑器控件指针（createEditor 产物；可为 NULL：无操作）。
 * @return 无返回值。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）。
 */
void XItemDelegate_destroyEditor_base(XItemDelegate* self, XWidget* editor);
/**
 * @brief 装载编辑器初值（对标 setEditorData；虚槽分派）。
 *
 *        默认实现读取条目 EditRole 文本，经**编辑器族值属性注册表**
 *        （`XItemEditorFactory_setEditorValueText`）写入编辑器；行编辑族
 *        写入后全选（对标 Qt QExpandingLineEdit 的 selectAllOnFocus：键入
 *        即整体替换）。注册表覆盖缺省工厂已知全部族
 *        （XLineEdit/XCheckBox/XSpinBox/XDateEdit/XTimeEdit/
 *        XDateTimeEdit），调用方可用
 *        `XItemEditorFactory_registerValueProperty` 登记自定义编辑器族；
 *        未登记族安全跳过（不装初值、不碰编辑器）——对标 Qt
 *        `qitemdelegate.cpp:498-512` 的 `editor->metaObject()->
 *        userProperty()` 反射（本框架无 moc 属性层，以注册式属性描述等价
 *        替代，见 XItemEditorFactory.h 该段）。
 *
 * @param self 目标委托。
 * @param editor 编辑器控件指针（createEditor 产物）。
 * @param view 发起编辑的视图。
 * @param row 行号。
 * @param col 列号。
 * @return 无返回值。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）。
 */
void XItemDelegate_setEditorData_base(XItemDelegate* self, XWidget* editor,
                                      XAbstractItemView* view, int row,
                                      int col);
/**
 * @brief 编辑器数据回写模型（对标 setModelData；虚槽分派）。
 *
 *        默认实现经编辑器族值属性注册表
 *        （`XItemEditorFactory_editorValueText`）读出 EditRole 文本，再经
 *        条目 EditRole 通路写模型 setData（发射 dataChanged，同 Qt 提交链）；
 *        未登记族跳过（不写模型、不发尺寸提示信号）。
 *
 * @param self 目标委托。
 * @param editor 编辑器控件指针。
 * @param view 发起编辑的视图（模型经 view->m_model 取用）。
 * @param row 行号。
 * @param col 列号。
 * @return 无返回值。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）。
 */
void XItemDelegate_setModelData_base(XItemDelegate* self, XWidget* editor,
                                     XAbstractItemView* view, int row,
                                     int col);
/**
 * @brief 摆放编辑器几何（对标 updateEditorGeometry；虚槽分派）。
 *
 *        默认实现以条目矩形（视图局部坐标）整格摆放（对标 Qt 缺省的
 *        editor->setGeometry(option.rect)）。
 *
 * @param self 目标委托。
 * @param editor 编辑器控件指针。
 * @param cellRect 条目矩形（视图局部坐标；visualRect 产物）。
 * @return 无返回值。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）。
 */
void XItemDelegate_updateEditorGeometry_base(XItemDelegate* self,
                                             XWidget* editor,
                                             const XRect* cellRect);

/* ==================== 绘制面（paint/sizeHint；本批接通，对标 Qt 6.8
   QItemDelegate） ==================== */

/**
 * @brief 绘制裁剪开关查询（对标 QItemDelegate::hasClipping）。
 * @param self 目标委托；可为 NULL（返回 false）。
 * @return 绘制裁剪是否开启（缺省 true，对齐 Qt 构造 `clipPainting=true`）。
 * @note  本位在**两条**绘制路径上都有消费方（2026-11-18 修订：此前写的
 *        「缺省委托不绘制故该位无消费方」已随缺省 Paint 改为真绘制而
 *        失真）：
 *        ① **缺省 Paint 槽**（VXItemDelegate_defaultPaint）自身读本位
 *           施加条目矩形裁剪（整体 save/restore 包裹见 paint_base @note）；
 *        ② 自定义委托覆写 Paint 虚槽 ⇒ `XItemDelegate_paint_base` 在
 *           分派前按本位施加同款裁剪（对齐 Qt
 *           `if (d->clipPainting) painter->setClipRect(opt.rect)`）。
 *        缺省委托**被四视图消费**（[delegate-gate 2026-11-28] 拆
 *        paintOverridden 闸后的统一口径）——「视图消费缺省槽」与
 *        「本位的两条裁剪路径」互不冲突（缺省槽走①，覆写槽走②）。
 */
bool XItemDelegate_hasClipping(const XItemDelegate* self);
/**
 * @brief 设置绘制裁剪开关（对标 QItemDelegate::setClipping）。
 * @param self 目标委托；可为 NULL（无操作）。
 * @param clip 裁剪开关（true=绘制时把裁剪区设为条目矩形）。
 * @return 无返回值。
 */
void XItemDelegate_setClipping(XItemDelegate* self, bool clip);

/**
 * @brief 绘制条目（对标 QItemDelegate::paint；虚槽分派）。
 *
 *        **缺省实现是「最小真实绘制」**（对齐 Qt 6.8
 *        `QItemDelegate::paint`，qitemdelegate.cpp:366-436：基类 paint
 *        真绘制 drawBackground/drawDecoration/drawDisplay，不是空操作）：
 *        按 option 落墨——① 背景（BackgroundRole 纯色优先，否则选中态
 *        用调色板 Highlight）；② 装饰（option.m_icon，按 m_decorationSize
 *        画在左缘）；③ 文本（option.m_text 优先、其次 m_base.m_text，
 *        按 m_textElideMode 省略、按 m_displayAlignment 对齐）。
 *        （Qt 的勾选框与 focus 框不在本最小子集内——本框架视图侧自绘
 *        承担勾选框。）
 *
 *        自定义委托覆写 Paint 虚槽后，本入口转发至其实现，由委托绘制该格
 *        的**条目内容**（两视图接入形态见文件头 @details；委托只拿到下方
 *        option 已填项，勾选/装饰不在其中，不能"全权"重画整格语义）；覆写
 *        Paint 时 paint_base 会先按 hasClipping() 给绘制器施加条目矩形裁剪
 *        （对齐 Qt `if (d->clipPainting) painter->setClipRect(opt.rect)`）。
 *
 * @param self 目标委托（可为 NULL：无操作）。
 * @param painter 绘制器（视图传入，已平移到视图局部原点；不可为 NULL）。
 * @param option 条目样式选项（矩形/状态/字体/调色板/对齐/省略模式等；
 *               已填项：m_rect / m_state / m_palette / m_font / m_text /
 *               m_textElideMode / m_displayAlignment；m_checkState /
 *               m_decorationSize / m_features 等尚未填充（视图侧自绘承担），
 *               自定义委托不应假设它们有效；其余字段由调用方按格填充）。
 * @param view 发起绘制的视图（提供模型数据与角色取数）。
 * @param row 行号。
 * @param col 列号。
 * @return 无返回值。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）；派生类
 *        业务实现仍是 static VX* 直挂虚表。
 * @note  **缺省实现被四视图消费**（[delegate-gate 2026-11-28] 翻新，
 *        非"视图自绘"旧口径）：XTableView / XTableWidget / XListView /
 *        XTreeWidget 的 paintEvent 逐格解析生效委托（缺省懒创建内建
 *        缺省委托）并调本入口——视图条目内容不再自绘（对标 Qt 视图对
 *        itemDelegateForIndex()->paint 的统一调用）。要脱离视图直接使用
 *        缺省绘制（例如自绘视图、绘制预览图），显式调用本入口即可。
 * @note  **状态作用域（Qt 6.8 口径）**：缺省 Paint 槽整体被一次
 *        `painter->save()` … `painter->restore()` 包裹（对齐
 *        qitemdelegate.cpp:376-378/435）⇒ 字体、画笔、裁剪与变换**原样
 *        复原**给调用方；特别地，用 option 字体画完文本后**不做**
 *        `XPainter_setFont(painter, NULL)`——那复位的是**默认**字体
 *        （XPainter.c 的 NULL 分支）而非调用方原字体，与 Qt 的
 *        save/restore 语义不符（2026-11-18 复核修订：此前版本用
 *        setFont(NULL) 复位 ⇒ 带自定义字体调用本入口会丢字体）。
 */
void XItemDelegate_paint_base(XItemDelegate* self, XPainter* painter,
                              XStyleOptionViewItem* option,
                              XAbstractItemView* view, int row, int col);

/**
 * @brief 判定委托是否覆写了 Paint 虚槽（「自带绘制 vs 继承缺省槽」判定）。
 * @param self 目标委托；可为 NULL（返回 false）。
 * @return 委托的 Paint 虚槽已被派生类覆写返回 true；缺省委托或未覆写返回 false。
 * @note  [delegate-gate 2026-11-28] **不再是视图 paintEvent 的消费闸**：
 *        四视图的条目内容绘制一律走 `XItemDelegate_paint_base`（缺省槽
 *        同样被消费，视图自绘已拆除），本判定降级为信息性查询——
 *        `XItemDelegate_paint_base` 按它决定是否给覆写者额外施加条目
 *        裁剪（缺省槽自持裁剪，两层不叠加）。
 *        精确比对虚表槽与缺省实现，无"子类即接管"的误判（子类可只覆写
 *        createEditor 等而不改变绘制行为归属）。
 */
bool XItemDelegate_paintOverridden(const XItemDelegate* self);
/**
 * @brief 计算条目尺寸提示（对标 QItemDelegate::sizeHint；虚槽分派）。
 *
 *        缺省委托（未覆写 SizeHint 虚槽）此入口按 **Qt 6.8
 *        `QItemDelegate::sizeHint`**（qitemdelegate.cpp:448-462）返回**真实
 *        尺寸**：① SizeHintRole 优先；② 否则按装饰/勾选/显示三矩形布局后
 *        返回并集尺寸（本机 Qt 6.8.0 offscreen 探针：QFontMetrics::height()
 *        =17（ascent 14+descent 3）、horizontalAdvance("Hello")=29，Qt 内部
 *        QTextLayout 行高/自然宽 18/30 ⇒ QItemDelegate::sizeHint("Hello")
 *        = **42×18**、QStyledItemDelegate = **36×18**，**都非 0×0**）。
 *        自定义委托覆写 SizeHint 虚槽后，本入口转发至其实现，返回值参与该格
 *        的行高/列宽测算。
 *
 * @param self 目标委托（可为 NULL：返回 0×0，交视图既有测算）。
 * @param option 条目样式选项（矩形/字体/文本/装饰/状态等；由调用方按格填充）。
 * @param view 发起测算的视图（提供模型数据与角色取数）。
 * @param row 行号。
 * @param col 列号。
 * @return 条目尺寸（像素）；委托/选项为空返回 0×0。
 * @note  虚函数入口只留 `_base`（同 createEditor_base 定案口径）。
 * @note  **与 Qt 的差异（保留框架子集，逐条写明）**：
 *        ① **SizeHintRole**〔2026-11-24 V1 接线〕：经**视图模型**读 role 13
 *           （`XAbstractItemModel_dataRole(view->m_model, row, col,
 *           XItemDataRole_SizeHintRole)`），值按 UTF-8 文本 **"宽x高"**
 *           （如 `"123x45"`，'x'/'X' 分隔、两侧空白忽略）解析成功即**直接
 *           返回该尺寸**——对齐 Qt「模型声明尺寸直接返回」。Qt 的通道是
 *           `QVariant<QSize>`，本库模型 role 通道只承载 XString ⇒ 以文本
 *           编码承载；不可解析/未写该 role ⇒ 落 ② 布局分支。此前本分支
 *           不可达的旧注记已作废。XTableWidgetItem 的 SizeHintRole
 *           （XTableWidget.c:1107-1129）仍由 XTableWidget 自绘侧消费
 *           （收窄文本可用宽，XTableWidget.c:5742），不经本委托。
 *        ② **边距归属不同**（＝XItemDelegate.c 的实现 @note ③）：Qt 把样式
 *           边距（`PM_FocusFrameHMargin + 1`）算进**委托**的 sizeHint
 *           （QItemDelegate 为 4×textMargin），视图直接采用该尺寸作段宽；
 *           本框架的视图在委托尺寸之外**自己**叠加
 *           单元格内边距（XTableView 的 2×XTV_CONTENT_HMARGIN=8，且
 *           XTV_CONTENT_HMARGIN == XITEMDELEGATE_TEXT_HMARGIN == 4）⇒ 缺省
 *           sizeHint 报**内容尺寸**（不含样式边距），避免与视图内边距重复
 *           计入（否则每列宽 +2×textMargin，框架表格整体横向漂移）。两侧
 *           相加后的段宽与 Qt 的 QStyledItemDelegate（视图缺省委托）同量级。
 *        ③ **勾选矩形不计**（＝XItemDelegate.c 的实现 @note ② 内）：框架的
 *           委托绘制路径不画勾选框（勾选框由视图侧
 *           自绘承担），故并集尺寸里没有勾选占位。
 *        ④ **无字体可依时返回 0×0**（度量接口不接受空字体——无字体对象时
 *           量的是字体单位而非像素）：此时「无从测尺寸」，视图侧沿用既有
 *           测算（消费口径 `if (sh.width > content) content = sh.width;`
 *           ——0 即不干预）。
 *        ⑤ **WrapText 时只给单行字体行高**（＝XItemDelegate.c 的实现
 *           @note ⑤）：Qt 的 sizeHint 在 wrapText 下
 *           按 `option.rect.width()` 返**排版总高**（qitemdelegate.cpp:112-136
 *           的 textLayoutBounds + :817-819 的 doLayout 高度调整）；框架缺省
 *           槽只给**单行**字体行高——换行文本的总高由**视图侧**测出
 *           （`XItemDelegate_textHeight`，与绘制同源的 XTextLayout）并与
 *           委托高度取最大（XTableView.c 的 xtv_measureRowContentHeight /
 *           XTreeView.c 的同名函数），故**最终行高与 Qt 一致**，且委托不把
 *           同一行文本再排版一次（不新写第二套布局）。
 */
XSize XItemDelegate_sizeHint_base(XItemDelegate* self,
                                  XStyleOptionViewItem* option,
                                  XAbstractItemView* view, int row, int col);

/* ==================== 条目文本布局（WrapText；XTableView setWordWrap 共用） ==================== */

/**
 * @brief 绘制条目文本（按 option 的 WrapText 特征位决定换行/单行省略）。
 *
 *        换行路径对齐 Qt 6.8 `QItemDelegate::drawDisplay`
 *        （qitemdelegate.cpp:609-651）：文本选项
 *        `setWrapMode(QTextOption::WordWrap)` 后由文本布局按可用宽逐行
 *        排布；本框架按任务书口径取 `QTextOption::WrapAtWordBoundaryOrAnywhere`
 *        （超长不可断词按任意码点边界硬断，XTextLayout 已实现该模式）。
 *        布局引擎复用 **XTextLayout**（行表 / 总高 / 行内对齐），本函数
 *        只负责「按行切分 + 落墨」，不手搓逐字符断行。
 *
 *        单行路径保持既有口径：`XCommonStyle_elideText` 按
 *        `option->m_textElideMode` 省略后 `XPainter_drawTextRect` 对齐绘制
 *        （像素零漂移）。
 *
 * @param painter   绘制器；NULL 无操作。
 * @param option    条目选项：必用 `m_base.m_rect`（条目矩形）、
 *                  `m_features`（WrapText 位）、`m_displayAlignment`、
 *                  `m_textElideMode`、`m_text`/`m_base.m_text`。
 * @param textColor ARGB32 文本色（选中态由调用方给 HighlightedText）。
 * @param contentX  文本区左缘 x（调用方已扣除勾选框/装饰占位；给
 *                  `rect.x` 即整格文本区）。文本区右缘为
 *                  `rect.x + rect.width - XITEMDELEGATE_TEXT_HMARGIN`。
 * @param font      文本字体（借用；NULL=option->m_font，再 NULL=绘制器
 *                  当前字体）。
 * @return 无返回值。
 * @note  换行路径不做行级省略号：Qt 在「布局仍放不下」时对每行再省略，
 *        最终仍以裁剪收口（qitemdelegate.cpp:641-650 的 clip 分支）；
 *        本函数直接由调用方/委托的条目矩形裁剪收口（与 Qt 终态一致）。
 *        行高由调用方按 `XItemDelegate_textHeight` 预留（XTableView 的
 *        wordWrap 自动行高即该口径）。
 * @note  本函数是**纯绘制**：不改绘制器剪裁栈（字体由内部 save/restore
 *        范围外的调用方负责；缺省 Paint 的整体 save/restore 已覆盖）。
 */
void XItemDelegate_drawText(XPainter* painter,
                            const XStyleOptionViewItem* option,
                            uint32_t textColor, int contentX,
                            const XFont* font);

/**
 * @brief 测算条目文本在给定可用宽度下的布局高度（WrapText 感知）。
 *
 * @param option 条目选项（取 `m_features` 的 WrapText 位、对齐、文本、
 *               `m_font`）。
 * @param width  文本可用宽（像素；调用方已扣内边距。<=0 或非 WrapText
 *               按单行口径）。
 * @param font   文本字体（借用；NULL=option->m_font，再 NULL=缺省字体）。
 * @return 布局高度（像素）；空文本返回 0；单行返回字体行高
 *         （`XPainter_textHeight`）。
 * @note  WrapText 时高度 = XTextLayout 总高（行数 × 字体行高），与
 *        `XItemDelegate_drawText` 的换行路径同源同参——绘制与测高不会
 *        两套口径。Qt 侧对应 `QItemDelegatePrivate::textLayoutBounds`
 *        （qitemdelegate.cpp:114-145）的 wrap 分支。
 */
int XItemDelegate_textHeight(const XStyleOptionViewItem* option, int width,
                             const XFont* font);

/**
 * @brief 查询编辑器工厂（对标 QItemDelegate::itemEditorFactory）。
 * @param self 目标委托；可为 NULL（返回 NULL）。
 * @return 编辑器工厂（NULL=未设置，走内嵌行编辑器缺省路径）。
 * @warning 返回指针为借用承载，生命周期归设置方；调用方不得释放。
 */
struct XItemEditorFactory* XItemDelegate_itemEditorFactory(
    const XItemDelegate* self);
/**
 * @brief 设置编辑器工厂（对标 QItemDelegate::setItemEditorFactory）。
 * @param self 目标委托；可为 NULL（无操作）。
 * @param factory 编辑器工厂（NULL=清除，回落内嵌行编辑器缺省路径）。
 * @return 无返回值。
 * @warning 仅承载（借用），生命周期归调用方；委托不析构工厂。
 */
void XItemDelegate_setItemEditorFactory(
    XItemDelegate* self, struct XItemEditorFactory* factory);

/* ==================== 信号（对标 QAbstractItemDelegate） ==================== */

/**
 * @brief commitData(editor) 信号（编辑器请求提交时发射；视图槽据此走
 *        setModelData → 模型 setData 提交通路，对标 Qt 同名信号）。
 * @param self 目标委托。
 * @param editor 编辑器控件指针。
 * @return 信号句柄（函数地址，用作信号标识）。
 */
void* XItemDelegate_commitData_signal(XItemDelegate* self, XWidget* editor);
/**
 * @brief closeEditor(editor, hint) 信号（编辑器请求关闭时发射；hint 为
 *        XItemDelegateEndEditHint 枚举，RevertModelCache 为放弃分支，
 *        对标 Qt 同名信号）。
 * @param self 目标委托。
 * @param editor 编辑器控件指针。
 * @param hint 关闭提示（XItemDelegateEndEditHint）。
 * @return 信号句柄（函数地址，用作信号标识）。
 */
void* XItemDelegate_closeEditor_signal(XItemDelegate* self, XWidget* editor,
                                       int hint);
/**
 * @brief sizeHintChanged(row,col) 信号（条目尺寸提示变化时发射；对标
 *        QAbstractItemDelegate::sizeHintChanged，Qt 载荷为 QModelIndex，
 *        C 端以行/列平面承载）。
 * @note 发射点：默认 setModelData 完成模型回写之后（回写可能改变条目
 *       文本进而改变尺寸提示；Qt 在委托确知尺寸提示变化时发射）。
 *       自定义委托覆写 setModelData 后应自行在尺寸提示变化处发射。
 * @param self 目标委托。
 * @param row 行号。
 * @param col 列号。
 * @return 信号句柄（函数地址，用作信号标识）。
 */
void* XItemDelegate_sizeHintChanged_signal(XItemDelegate* self, int row,
                                           int col);

#endif /* XWIDGET_ON && XTABLEWIDGET_ON */
#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XITEMDELEGATE_H */
