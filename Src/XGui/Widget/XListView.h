/**
 * @file       XListView.h
 * @brief      XListView 列表视图（对标 Qt 6.8 QListView）。
 * @details    以 m_base 组合继承 XAbstractItemView；从数据模型
 *             （XAbstractItemModel）按单列垂直列表渲染条目（行高
 *             24px），支持间隔 spacing、选中高亮；选择/信号/命中
 *             全部复用基类数据通路。状态族（flow/gridSize/wrapping/
 *             viewMode/resizeMode/layoutMode/movement/batchSize/
 *             uniformItemSizes/itemAlignment/selectionRectVisible/
 *             wordWrap/行隐藏）对标 QListView 同名属性，在平铺行
 *             模型下为状态存取 + 轻量绘制联动
 *             （行隐藏跳过绘制与命中、网格高参与槽位、词换行与
 *             条目对齐参与文本绘制）。
 *             **[橡皮筋选择 2026-11-26] selectionRectVisible 真消费**：
 *             可多选模式下左键拖动 ⇒ 建 elasticBand 矩形 + 按
 *             DragSelectingState 命令施加矩形选区；松手清框；框用
 *             CE_RubberBand 绘制（对齐 QListView::mouseMoveEvent/
 *             setSelection/paintEvent，qlistview.cpp:749-783/:1345-1476/
 *             :1087-1101）。改前该属性只置位（拖动不改选区、不画框）。
 *             **[list-layout 2026-11-28] flow/wrapping/viewMode 真布局
 *             引擎**：裸 XListView 的布局趟在测高（B25）之后跑**段式
 *             几何排布**（对标 QListModeViewBase::doStaticLayout 的
 *             flowPositions/segmentPositions 三表模型，qlistview.cpp:
 *             2527-2687；IconMode 用 QIconModeViewBase::doDynamicLayout
 *             的初排语义 :3127-3260），产出逐行内容坐标矩形表
 *             （m_itemRects）与内容区尺寸（m_contentHeight/
 *             m_contentWidth）——setFlow 的 LeftToRight/TopToBottom、
 *             setWrapping 的行带折行、setViewMode 的两套引擎自此真实
 *             影响 visualRect/indexAt/命中/滚动范围/绘制槽位（2026-11-28
 *             前只存状态、恒为单列纵向；今由段式几何消费）。派生宿主（XListWidget/
 *             XComboPopupView）沿用既有纵向槽位几何（xlv_isBareListView
 *             闸，宿主 visualItemRect/行级部件表不随引擎走）。
 *             **[B25 2026-11-21] uniformItemSizes / batchSize 真消费**：
 *             条目尺寸取**生效委托的 SizeHint 虚槽**（对标 Qt
 *             QListViewPrivate::itemSize → delegate->sizeHint）——
 *             uniformItemSizes=false 时**逐项测量**（每行一测、缓存
 *             按行失效）；=true 时全体条目共用**缓存的统一尺寸**
 *             （对标 Qt cachedItemSize：取**末项**的测量值，原文
 *             注释「the last item is probably the largest, so we use
 *             its size」，qlistview.cpp:1922-1926）。**测量源门槛**：
 *             只有**覆写了 SizeHint 虚槽**的自定义委托才参与测算
 *             （比对虚表槽，参照 XItemDelegate_paintOverridden）——
 *             缺省委托不干预视图的槽位行高（零像素漂移）。batchSize
 *             为**每趟布局处理的项数上限**（对标 Qt doItemsLayout(
 *             batchSize)，qlistview.cpp:1547-1566）：SinglePass 一趟
 *             全量，Batched 每趟至多 batchSize 行、游标续跑。
 *             **[Qt 对齐 2026-11-22] doItemsLayout 虚槽覆写**：对标
 *             QListView::doItemsLayout（qlistview.cpp:1547-1566）——
 *             复位批式布局起点，再按模式跑一趟（SinglePass 全量 /
 *             Batched 至多 batchSize 行；余下批次由**批式续跑定时器**
 *             连跑，对齐 qlistview.cpp:817-826 的 batchLayoutTimer，
 *             2026-11-26 补齐——此前只靠下一次布局触发，无触发时余下
 *             批次永不测量），最后同步滚动范围（本库基类无
 *             updateGeometries 阶段，由 xlv_updateScrollRanges 承担）。
 *             模型维度变化后调用 `XAbstractItemView_doItemsLayout` 即可
 *             让滚动条最大值与内容尺寸同拍（此前范围滞留到下一次绘制）。
 *             **[P1 2026-11-22] 绘制面委托分派**：条目内容绘制优先交给
 *             **生效委托**（行级 → 列级 → 视图默认 → 内建缺省），对标
 *             Qt 6.8 QListView::paintEvent 的逐项
 *             `itemDelegateForIndex(index)->paint(painter, option, index)`
 *             （qlistview.cpp:993-1078）。仅当委托**覆写了 Paint 虚槽**
 *             （XItemDelegate_paintOverridden）时接管条目内容；缺省委托
 *             （未覆写）回落视图既有自绘 ⇒ 未设自定义委托时像素零漂移。
 *             选中/当前行/交替底色与行分隔线仍由视图绘制（同 XTableView
 *             的「委托接管内容、底色/网格线归视图」口径）。
 * @note       模块总开关 XTABLEWIDGET_ON；XListView 为 XWidget 派生链
 *             （XListView→XAbstractItemView→XAbstractScrollArea→XFrame）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XLISTVIEW_H
#define XLISTVIEW_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XAbstractItemView.h"

#if XWIDGET_ON && XTABLEWIDGET_ON

/* ==================== 枚举（对标 QListView 状态枚举，数值对齐 Qt） ==================== */

/**
 * @brief      模式属性标志位（对标 Qt QListViewPrivate::ModeProperties，
 *             qlistview_p.h:399-407；数值逐位一致）。
 * @details    记录"用户已显式设置"的属性：置位后 setViewMode 不再复位
 *             该属性（对标 Qt 的 `if (!(d->modeProperties & ...))`
 *             判定，qlistview.cpp:422-471）；clearPropertyFlags 清零。
 */
#define XLISTVIEW_PROP_WRAP           0x01 /**< Wrap（换行排布）。 */
#define XLISTVIEW_PROP_SPACING        0x02 /**< Spacing（条目间距）。 */
#define XLISTVIEW_PROP_GRIDSIZE       0x04 /**< GridSize（网格尺寸）。 */
#define XLISTVIEW_PROP_FLOW           0x08 /**< Flow（排列方向）。 */
#define XLISTVIEW_PROP_MOVEMENT       0x10 /**< Movement（移动模式）。 */
#define XLISTVIEW_PROP_RESIZEMODE     0x20 /**< ResizeMode（尺寸调整模式）。 */
#define XLISTVIEW_PROP_SELECTIONRECT  0x40 /**< SelectionRectVisible。 */

/**
 * @brief      排列方向（对标 QListView::Flow，数值逐项一致：
 *             LeftToRight=0、TopToBottom=1；qlistview.h:37）。
 * @details    TopToBottom 自上而下逐行排布（默认）；LeftToRight 自左向右
 *             推进、（折行时）按行带换行。**[list-layout 2026-11-28]
 *             真消费**：布局引擎按流维排布条目（qlistview.cpp
 *             doStaticLayout :2563-2687 / doDynamicLayout :3127-3260），
 *             流向真实影响 visualRect/indexAt/命中/滚动范围/绘制槽位；
 *             派生宿主（XListWidget/XComboPopupView）沿用既有纵向槽位
 *             几何（见 XListView_setFlow 的 @note）。
 */
typedef enum XListViewFlow
{
    XListViewFlow_LeftToRight = 0,  /**< 自左向右（对标 QListView::Flow::LeftToRight）。 */
    XListViewFlow_TopToBottom = 1   /**< 自上而下（对标 QListView::Flow::TopToBottom）。 */
} XListViewFlow;

/**
 * @brief      视图模式（对标 QListView::ViewMode，数值逐项一致）。
 * @details    ListMode 普通列表（默认，静态布局引擎）；IconMode 图标模式
 *             （动态布局引擎：网格条目在网格步进内**居中**、尺寸收缩进
 *             网格，qlistview.cpp doDynamicLayout :3127-3260）。切换模式
 *             时按 Qt 语义联动 wrapping/flow/spacing/gridSize/movement/
 *             resizeMode/selectionRectVisible（未显式设置者复位，
 *             qlistview.cpp:422-471）。
 */
typedef enum XListViewViewMode
{
    XListViewViewMode_ListMode = 0, /**< 列表模式（对标 QListView::ListMode）。 */
    XListViewViewMode_IconMode = 1  /**< 图标模式（对标 QListView::IconMode）。 */
} XListViewViewMode;

/**
 * @brief      尺寸调整模式（对标 QListView::ResizeMode，数值逐项一致：
 *             Fixed=0、Adjust=1；qlistview.h:39）。
 * @details    Fixed 视图尺寸变化不重排（默认）；Adjust 视图尺寸变化
 *             时重排条目。XGui 为同步绘制模型，Adjust 仅作为状态声明
 *             供接入层读取（@note）。
 */
typedef enum XListViewResizeMode
{
    XListViewResizeMode_Fixed = 0,  /**< 不随视图尺寸重排（对标 Fixed）。 */
    XListViewResizeMode_Adjust = 1  /**< 随视图尺寸重排（对标 Adjust）。 */
} XListViewResizeMode;

/**
 * @brief      布局模式（对标 QListView::LayoutMode，数值逐项一致）。
 * @details    SinglePass 一次性完成布局（默认）；Batched 按批次布局，
 *             批量由 batchSize 指定。XGui 为同步绘制模型，仅存储状态
 *             供接入层读取（@note）。
 */
typedef enum XListViewLayoutMode
{
    XListViewLayoutMode_SinglePass = 0, /**< 单趟布局（对标 SinglePass）。 */
    XListViewLayoutMode_Batched = 1     /**< 批式布局（对标 Batched）。 */
} XListViewLayoutMode;

/**
 * @brief      条目移动模式（对标 QListView::Movement，数值逐项一致）。
 * @details    Static 条目不可被用户移动（默认，拖放关闭）；Free 可自由
 *             拖放移动；Snap 可拖放但对齐 gridSize 网格。
 *             **消费面（2026-11-26 补齐）**：movement != Static 时联动
 *             `setDragEnabled(true)` + `acceptDrops(true)`（对标
 *             qlistview.cpp:194-206 的 `movable` 两路），即「允许用户拖动
 *             条目」；**内部拖放按行重排**由
 *             `XAbstractItemView_setDragDropMode(…InternalMove)` 驱动——
 *             Qt 的 Movement 枚举本身**没有** InternalMove
 *             （qlistview.h:35 只有 Static/Free/Snap），InternalMove 是
 *             `QAbstractItemView::DragDropMode` 的枚举值
 *             （qabstractitemview.h:145-151）。行重排实现=
 *             `XListView.c` 的 `VXListView_dropEvent`（对标
 *             `QListView::dropEvent`，qlistview.cpp:886-951：落点在行间
 *             ⇒ 逐选中行 `moveRow`，选区/当前索引随行）。
 * @note       〔SP-09 2026-12-04〕Free/Snap 的**图标模式摆位**已接：
 *             `XListView_setPositionForIndex`（仅 Free/Snap + IconMode 生效，
 *             qlistview.cpp:1329-1340/:2869-2880）与
 *             `XListView_snapToGrid`（:3358-3363）。行序重排（InternalMove）
 *             见上，二者互不影响。
 *             〔B3 2026-12-12〕**拖放驱动摆位**已接：拖动中 Free 走
 *             indexAt（1×1 候选），Snap 按 filterDragMoveEvent 的
 *             `QRect(snapToGrid(pos+offset), gridSize())` 取相交候选集
 *             （qlistview.cpp:3005-3008）；DROP 时
 *             `delta = Snap? snap(end)-snap(start) : end-start`
 *             （:2947-2948）逐选中行落位并置 moved 位（:3353-3355）。
 *             **有界差异（不宣称完全对齐）**：完整 QBspTree 未移植，
 *             候选集以 m_itemRects 行序**线性扫描**等价实现；多条目同时
 *             相交时本库末位 = 行号最大者，Qt 末位取决于 BSP 空间遍历序；
 *             另无拖动残影、放置冲突门较 Qt DropEnabled 分支保守。
 *             详见 XListView.c 的 xlv_iconIntersectingRows /
 *             xlv_iconDropReposition 注释。
 */
typedef enum XListViewMovement
{
    XListViewMovement_Static = 0,   /**< 条目不可移动（对标 Static）。 */
    XListViewMovement_Free = 1,     /**< 自由拖放移动（对标 Free）。 */
    XListViewMovement_Snap = 2      /**< 拖放并吸附网格（对标 Snap）。 */
} XListViewMovement;

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XListView)
XCLASS_DEFINE_EXTEND_END(XListView, XAbstractItemView)

/** @brief 列表视图对象；m_base 必须是第一个成员（嵌 XAbstractItemView）。 */
typedef struct XListView
{
    XAbstractItemView m_base;   /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    bool* m_rowHidden;          /**< 行隐藏状态表（平行数组；对象拥有）。 */
    /* ---- 4 字节组 ---- */
    int m_modelColumn;          /**< 渲染列（默认 0；setter 拒绝负值）。 */
    int m_itemAlignment;        /**< 条目对齐位掩码（Qt::Alignment 位值，默认 0）。 */
    int m_rowStateCount;        /**< 行隐藏状态表长度（随模型行数同步）。 */
    /* ---- 2 字节组 ---- */
    int16_t m_spacing;          /**< 条目间距（像素，默认 0；setter 拒绝负值）。 */
    int16_t m_rowHeight;        /**< 行高（像素，默认 24；setter 拒绝非正值）。 */
    int16_t m_gridWidth;        /**< 网格宽（像素；**原样存储**用户值，
                                     默认 -1；<=0 该维不启用——Qt 6.8.0
                                     实测 setGridSize(0,10) 读回 (0,10)。 */
    int16_t m_gridHeight;       /**< 网格高（像素；原样存储，默认 -1）。 */
    uint16_t m_batchSize;       /**< 批式布局批量（>0，默认 100；setter 拒绝非正值）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_flow;             /**< 排列方向（XListViewFlow，默认 TopToBottom）。 */
    uint8_t m_viewMode;         /**< 视图模式（XListViewViewMode，默认 ListMode）。 */
    uint8_t m_resizeMode;       /**< 尺寸调整模式（XListViewResizeMode，默认 Fixed）。 */
    uint8_t m_layoutMode;       /**< 布局模式（XListViewLayoutMode，默认 SinglePass）。 */
    uint8_t m_movement;         /**< 条目移动模式（XListViewMovement，默认 Static）。 */
    /* ---- 模式属性标志（对标 Qt QListViewPrivate::ModeProperties，
     *     qlistview_p.h:399-407）——记录"用户已显式设置"的状态位，
     *     setViewMode 只复位未置位的那些属性。 ---- */
    uint8_t m_modeProperties;   /**< 模式属性标志位集（默认 0=全部未显式设置）。 */
    /* ---- 位域组（4 个布尔打包 1 字节） ---- */
    uint8_t m_wrapping : 1;     /**< 换行排布（默认 false）。 */
    uint8_t m_selectionRectVisible : 1; /**< 橡皮筋选择框可见（默认 false）。 */
    uint8_t m_wordWrap : 1;     /**< 文本按词换行（默认 false）。 */
    uint8_t m_uniformItemSizes : 1; /**< 均匀条目尺寸优化声明（默认 false）。 */
    /* ---- [B25 2026-11-21] 统一条目尺寸 / 批式布局（**尾部追加**；init
     *     显式清零，MSVC /RTC1 安全）。规则：结构体新增字段一律尾部
     *     追加（AGENTS.md 结构体初值铁律），文件级负数组断言锁死
     *     「追加在 m_uniformItemSizes 之后」。
     *     语义：uniformItemSizes=false 时按**生效委托的 SizeHint 虚槽**
     *     逐行测高（m_autoHeights 缓存 + m_autoStamps 生成号，生成号
     *     失配即重测）；=true 时全体条目共用 m_uniformHeight（缓存的
     *     **末项**测量值，对标 Qt cachedItemSize）。m_layoutEpoch 为
     *     结构代数（模型行增删/重置/换模型 +1 ⇒ 缓存全量作废），
     *     m_layoutGen 为布局生成号（结构代数 + 字体/视图宽/行高/网格/
     *     均匀标志/委托签名 ⇒ 任一输入变化即重排），m_layoutDirty 标
     *     脏待重排，m_layoutCursor 是批式布局游标（下一待处理行），
     *     m_contentHeight 是内容总高缓存（<0=未算）。 ---- */
    int16_t* m_autoHeights;     /**< 逐行测高缓存（像素；对象拥有；0=未测）。 */
    uint32_t* m_autoStamps;     /**< 逐行测高生成号（对象拥有；0=永不命中）。 */
    int32_t m_contentHeight;    /**< 内容总高缓存（像素；<0=未算）。 */
    int32_t m_uniformHeight;    /**< 统一条目高缓存（像素；<=0=未测）。 */
    int32_t m_layoutCursor;     /**< 批式布局游标（下一待处理行；0=从头）。 */
    uint32_t m_layoutGen;       /**< 布局生成号（0=未算；非 0 恒真）。 */
    uint32_t m_layoutEpoch;     /**< 布局结构代数（模型结构变化 +1）。 */
    uint32_t m_uniformStamp;    /**< 统一条目高的生成号（0=永不命中）。 */
    uint32_t m_measureDelegateSig; /**< 委托测高探针的委托签名（探针重做依据）。 */
    int16_t m_autoHeightCount;  /**< 测高缓存逻辑长度（行）。 */
    int16_t m_autoHeightCapacity; /**< 测高缓存容量（行）。 */
    uint8_t m_measureState;     /**< 委托测高探针态（0=未知/1=可用/2=不可用）。 */
    uint8_t m_layoutDirty;      /**< 布局待重排（1=是）。 */
    /* ---- [批式续跑 2026-11-26] 批式布局续跑定时器（**尾部追加**）。
     *     对标 Qt QListViewPrivate::batchLayoutTimer（qlistview.cpp:
     *     817-826）：Batched 布局未完 ⇒ 起表续跑下一批，跑完即注销
     *     （单发语义）。XTIMER_INVALID_ID=未挂。 ---- */
    XTimerId m_batchTimerId;    /**< 批式布局续跑定时器 id（0=未挂）。 */
    /* ---- [橡皮筋选择 2026-11-26]（**尾部追加**）+ 选择框矩形。
     *     对标 QListViewPrivate::elasticBand（qlistview_p.h:423）：
     *     **视图坐标**矩形（本库 visualRect/indexAt 同域），宽高 <=0 =
     *     无框。起点复用基类 m_dragPressX/Y（按下位置，Qt 的
     *     pressedPosition 同源），故不再单设起点字段。 ---- */
    XRect m_elasticBand;        /**< 橡皮筋矩形（视图坐标；空矩形=无框）。 */
    /* ---- [list-layout 2026-11-28] 流向/折行布局引擎（**尾部追加**）。
     *     对标 Qt QListModeViewBase 的静态布局（doStaticLayout，
     *     qlistview.cpp:2563-2687）与 QIconModeViewBase 的动态初排
     *     （doDynamicLayout，qlistview.cpp:3127-3260）：布局趟在既有
     *     测高（B25）之后跑**段式几何排布**，产出逐行**内容坐标**矩形
     *     （m_itemRects，模型行平行表；隐藏行全零）与内容区尺寸
     *     （m_contentHeight 竖维 / m_contentWidth 横维）。流方向
     *     （m_flow）/折行（m_wrapping）/网格/间距真实参与：
     *     LeftToRight 沿横向推进条目、折行按「下一条目放不下即换段」
     *     开新行带/列带；visualRect/indexAt/绘制槽位/滚动范围/命中全部
     *     读这张表（不再单列纵向累加）。 ---- */
    XRect* m_itemRects;         /**< 逐行内容坐标矩形表（对象拥有；隐藏行全零）。 */
    int32_t m_itemRectCount;    /**< 矩形表逻辑长度（=模型行数；0=未建/宿主回退）。 */
    int32_t m_itemRectCapacity; /**< 矩形表容量（行）。 */
    int32_t m_contentWidth;     /**< 内容区总宽（<0=未算；对标 contentsSize 宽维）。 */
    int32_t m_uniformWidth;     /**< 统一条目宽缓存（末项测量值；<=0=未测/未启用）。 */
    /* ---- [SP-09 2026-12-04] 图标模式自由摆位（**尾部追加**）。
     *     对标 Qt QIconModeViewBase 的 `QBitArray moved`
     *     （qlistview_p.h:260、qlistview.cpp:3158/3353-3355）：
     *     setPositionForIndex 把某行移到自定义内容坐标并置 moved 位；
     *     doDynamicLayout 的 `if (!moved.testBit(row))` 跳过已摆位行的
     *     流槽位重排（:3202-3220）。本库用 bool 平行表（行号索引，
     *     长度随模型行数同步；对象拥有）承载该位集。 ---- */
    bool* m_itemMoved;          /**< 逐行「已摆位」位表（对象拥有；NULL=无摆位）。 */
    int32_t m_itemMovedCount;   /**< 位表逻辑长度（=模型行数）。 */
    int32_t m_itemMovedCapacity;/**< 位表容量（行）。 */
    /* ---- [SP-09b 2026-12-06] 拖放驱动摆位（**尾部追加**）。
     *     对标 Qt QIconModeViewBase::draggedItemsPos / pressedPosition
     *     （qlistview.cpp:2947/3365-3372）：拖动期记录指针位置，放置时用
     *     `delta = end − start`（Snap 模式逐轴网格吸附后相减）把选中行搬到
     *     新位。坐标统一取**内容坐标**（viewport 局部 + 滚动偏移），与
     *     m_itemRects 同域；`m_dragPosValid=false` 表示尚无有效拖动起点。 ---- */
    int32_t m_dragStartX;       /**< 拖动起点内容坐标 X（= Qt pressedPosition）。 */
    int32_t m_dragStartY;       /**< 拖动起点内容坐标 Y。 */
    int32_t m_dragCurX;         /**< 拖动当前内容坐标 X（= Qt draggedItemsPos）。 */
    int32_t m_dragCurY;         /**< 拖动当前内容坐标 Y。 */
    uint8_t m_dragPosValid;     /**< 拖动起/止点是否已由 dragMove 写入（1=有效）。 */
} XListView;

/* [B25 2026-11-21] 结构体布局锁：B25 新增字段必须**追加**在既有字段
 * 之后（AGENTS.md 结构体初值铁律：中段插字段会让位置初始化器/既有
 * 偏移整体串位）。C99/MSVC 通用式（MSVC 默认 C 模式不认
 * _Static_assert）：条件不成立时负数组长度报 C2118/C2148。
 * 断言基准取**最后一个非位域**成员 m_modeProperties（位域成员上取
 * offsetof 非标准，C99 明令只保证非位域成员）。 */
typedef char xlv_assert_b25Tail[
    (offsetof(XListView, m_autoHeights) >
     offsetof(XListView, m_modeProperties)) ? 1 : -1];
/* B25 字段块内部次序锁：测量缓存指针在前、脏标记在尾。 */
typedef char xlv_assert_b25Order[
    (offsetof(XListView, m_layoutDirty) >
     offsetof(XListView, m_autoHeights)) ? 1 : -1];
/* [批式续跑 2026-11-26] 再追加锁：m_batchTimerId 必须在 B25 块之后
 * （AGENTS.md 结构体初值铁律：新字段一律尾部追加）。 */
typedef char xlv_assert_batchTimerTail[
    (offsetof(XListView, m_batchTimerId) >
     offsetof(XListView, m_layoutDirty)) ? 1 : -1];
/* [橡皮筋选择 2026-11-26] 同纪律：m_elasticBand 追加在续跑表之后。 */
typedef char xlv_assert_bandTail[
    (offsetof(XListView, m_elasticBand) >
     offsetof(XListView, m_batchTimerId)) ? 1 : -1];
/* [list-layout 2026-11-28] 同纪律：布局引擎字段追加在 m_elasticBand 之后。 */
typedef char xlv_assert_layoutTail[
    (offsetof(XListView, m_itemRects) >
     offsetof(XListView, m_elasticBand)) ? 1 : -1];
/* [SP-09 2026-12-04] 摆位位表追加在布局引擎字段之后（结构体初值铁律）。 */
typedef char xlv_assert_movedTail[
    (offsetof(XListView, m_itemMoved) >
     offsetof(XListView, m_uniformWidth)) ? 1 : -1];
/* [SP-09b 2026-12-06] 拖动摆位字段追加在位表之后（结构体初值铁律）。 */
typedef char xlv_assert_dragPosTail[
    (offsetof(XListView, m_dragStartX) >
     offsetof(XListView, m_itemMovedCapacity)) ? 1 : -1];

/* ==================== 生命周期 ==================== */

/**
 * @brief      获取 XListView 虚函数表（首次调用时构建单例虚表）。
 * @details    继承 XAbstractItemView 虚表，重载 deinit、PaintEvent、
 *             IndexAt、VisualRect 与 ScrollContentsBy 槽。
 * @return     虚函数表单例指针（库内部管理，借用；不得释放）。
 */
XVtable* XListView_class_init(void);
/** @brief 初始化列表视图。
 * @param self 目标视图；不可为 NULL。
 * @param parent 父控件借用指针；可为 NULL。
 * @param flags 窗口标志。
 * @return 无返回值。
 */
void XListView_init(XListView* self, XWidget* parent, XWidgetFlags flags);
/** @brief 使用指定内存类型创建列表视图。
 * @param memory 内存类型。
 * @param parent 父控件借用指针。
 * @param flags 窗口标志。
 * @return 新建对象；失败 NULL。
 */
XListView* XListView_create_ex(XMemoryType memory, XWidget* parent,
                               XWidgetFlags flags);
#define XListView_create(parent, flags) \
    XListView_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))

/* ==================== 属性（对标 QListView） ==================== */

/** @brief 设置条目间距。
 * @param self 目标视图。
 * @param spacing 间距（像素；>=0）。
 * @return 无返回值。
 */
void XListView_setSpacing(XListView* self, int spacing);
/** @brief 查询条目间距。 @param self 目标视图。 @return 间距。 */
int XListView_spacing(const XListView* self);
/** @brief 设置渲染列（对标 QListView::setModelColumn）。
 *
 *        语义（对齐 Qt 6.8 qlistview.cpp:1626-1639 与实测）：column<0、
 *        column>=模型列数、或**尚未挂模型**（Qt 空模型的 columnCount 为 0）
 *        时一律拒绝、保持原值（Qt 6.8.0 实测：空模型 setModelColumn(1) →
 *        modelColumn() 仍 0）。
 *
 * @param self 目标视图。
 * @param column 列号（>=0 且在模型列范围内）。
 * @return 无返回值。
 */
void XListView_setModelColumn(XListView* self, int column);
/** @brief 查询渲染列。 @param self 目标视图。 @return 列号。 */
int XListView_modelColumn(const XListView* self);
/** @brief 设置行高（项目库扩展：统一行高像素）。
 * @param self 目标视图。
 * @param height 行高（像素；>0）。
 * @return 无返回值。
 */
void XListView_setRowHeight(XListView* self, int height);
/** @brief 查询行高。 @param self 目标视图。 @return 行高。 */
int XListView_rowHeight(const XListView* self);

/* ==================== 几何查询（对标 QListView::visualRect） ==================== */

/**
 * @brief 查询行 row 的视觉矩形（对标 QListView::visualRect；平铺行
 *        模型下条目即行，等价 QListWidget::visualItemRect 的行承载）。
 *
 * @param self 目标视图。
 * @param row 行号。
 * @return 控件坐标下的条目矩形（**内容坐标 − 滚动偏移**）。裸 XListView
 *         走布局引擎的逐行矩形表（流向/折行/网格/间距真实参与；
 *         TopToBottom 非折行缺省口径 = x=间距、y 为该行之前可见行槽位
 *         步进累计、宽为行带、高为槽位高度——间距 0 时与既有像素基线
 *         逐位一致）；派生宿主沿用纵向槽位累加几何。self 为空、无模型、
 *         row 越界或隐藏行返回空矩形 {0,0,0,0}。
 *
 * @note 与命中测试 indexAt/绘制同一几何口径（同一张布局矩形表，列固定
 *       modelColumn）。隐藏行按默认可见口径查询（不触发状态表同步，
 *       同步入口仍在绘制/命中前）。
 */
XRect XListView_visualRect(const XListView* self, int row);

/* ==================== 状态族（对标 QListView 状态属性） ==================== */

/** @brief 设置排列方向（对标 QListView::setFlow，qlistview.cpp:225-232）。
 * @param self 目标视图。
 * @param flow 排列方向（XListViewFlow 值；非法值忽略）。
 * @return 无返回值。
 * @note **[list-layout 2026-11-28] 真消费**：置位 Flow 属性标志后安排一次
 *       重排（对标 `d->doDelayedItemsLayout()`——同值也安排，同 Qt）；
 *       布局引擎按流维排布条目，visualRect/indexAt/命中/滚动范围/绘制
 *       槽位全部跟随（LeftToRight 沿横向推进、折行按行带换行）。
 *       **派生宿主边界**：XListWidget/XComboPopupView 沿用既有纵向槽位
 *       几何（宿主自有槽位几何与行级部件表，基类测高/布局引擎不参与，
 *       同 xlv_isBareListView 闸的既有口径），flow 在宿主上仍为状态存取。
 */
void XListView_setFlow(XListView* self, int flow);
/** @brief 查询排列方向。
 * @param self 目标视图。
 * @return XListViewFlow 值；对象无效返回 0（LeftToRight）。
 */
int XListView_flow(const XListView* self);
/** @brief 设置布局网格尺寸（对标 QListView::setGridSize；XGui 无 QSize，宽高分开）。
 * @param self 目标视图。
 * @param width 网格宽（像素；<=0 表示该维未启用，按 -1 存储）。
 * @param height 网格高（像素；<=0 表示该维未启用，按 -1 存储）。
 * @return 无返回值。
 * @note 默认 (-1,-1)；网格高参与绘制槽位与命中步进（取与行高的较大值），
 *       网格宽收缩条目单元宽度；Qt 默认 QSize(-1,0) 的“未启用”语义一致。
 */
void XListView_setGridSize(XListView* self, int width, int height);
/**
 * @brief 查询网格尺寸（双输出 getter；与 setGridSize 配对，C 无 QSize，
 *        以双指针输出代替）。
 * @param self 目标视图。
 * @param width 网格宽输出（像素；可为 NULL 忽略该维）。
 * @param height 网格高输出（像素；可为 NULL 忽略该维）。
 * @return 无返回值。
 * @note 未启用维度输出 -1（<=0 一律按 -1 存储）；self 为 NULL 时同样
 *       输出 -1。
 */
void XListView_gridSize(const XListView* self, int* width, int* height);
/** @brief 设置换行排布（对标 QListView::setWrapping，qlistview.cpp:260-266）。
 * @param self 目标视图。
 * @param enable true 允许条目换行排布。
 * @return 无返回值。
 * @note **[list-layout 2026-11-28] 真消费**：置位 Wrap 属性标志后安排一次
 *       重排（对标 `d->doDelayedItemsLayout()`——同值也安排，同 Qt）。
 *       折行语义 = Qt 的**行带折行**（布局引擎在流维放不下下一条目时开
 *       新段：qlistview.cpp doStaticLayout 的
 *       `flowPosition + deltaFlowPosition >= segEndPosition` 判定，
 *       :2664-2671）——**与 wordWrap（条目文本换行，不扩行高）无关**，
 *       两属性各管一层。折行边界：TopToBottom 折进**右列**（内容区横向
 *       生长，出横向滚动条）、LeftToRight 折进**下行**（内容区纵向
 *       生长，出纵向滚动条）。派生宿主边界同 XListView_setFlow 的 @note。
 */
void XListView_setWrapping(XListView* self, bool enable);
/** @brief 查询换行排布。 @param self 目标视图。 @return 已启用返回 true。 */
bool XListView_isWrapping(const XListView* self);
/** @brief 设置视图模式（对标 QListView::setViewMode，qlistview.cpp:420-471）。
 * @param self 目标视图。
 * @param mode 视图模式（XListViewViewMode 值；非法值忽略）。
 * @return 无返回值。
 * @note 对齐 Qt 复位链（只复位**未显式设置**的属性，qlistview.cpp:
 *       434-461）：ListMode 复位 wrapping=false / **spacing=0** /
 *       **gridSize=(-1,-1)** / flow=TopToBottom / movement=Static /
 *       resizeMode=Fixed / selectionRectVisible=false；IconMode 复位
 *       wrapping=true / **spacing=0** / **gridSize=(-1,-1)** /
 *       flow=LeftToRight / movement=Free / resizeMode=Fixed /
 *       selectionRectVisible=true（〔list-layout 2026-11-28〕补齐
 *       Spacing/GridSize 两路复位——此前缺失，Qt 两种模式都复位它们）。
 *       复位后安排一次重排（对标收尾的 `d->clear();
 *       d->doDelayedItemsLayout()`）；movement 的 dragEnabled/acceptDrops
 *       联动照旧（:464-468）。布局引擎按模式分派：ListMode=静态布局、
 *       IconMode=动态初排（网格居中/尺寸收缩，qlistview.cpp:3127-3260）。
 */
void XListView_setViewMode(XListView* self, int mode);
/** @brief 查询视图模式。
 * @param self 目标视图。
 * @return XListViewViewMode 值；对象无效返回 0（ListMode）。
 */
int XListView_viewMode(const XListView* self);
/** @brief 设置尺寸调整模式（对标 QListView::setResizeMode）。
 * @param self 目标视图。
 * @param mode 尺寸调整模式（XListViewResizeMode 值；非法值忽略）。
 * @return 无返回值。
 * @note 真消费端在布局生成号（XListView.c xlv_layoutGen）：Adjust 模式下
 *       视图高纳入生成号 ⇒ 纯高度 resize（流方向 TopToBottom 的流维）
 *       令尺寸缓存作废、下一次布局触发按新视口重测（对标 Qt
 *       QListView::resizeEvent qlistview.cpp:831-854 的 Adjust 延迟重排，
 *       XGui 同步布局故折算为生成号即时生效）。Fixed 模式视图高不计入
 *       ⇒ 纯高度变化不重排。setter 切换模式时主动置脏布局。
 */
void XListView_setResizeMode(XListView* self, int mode);
/** @brief 查询尺寸调整模式。
 * @param self 目标视图。
 * @return XListViewResizeMode 值；对象无效返回 0（Static）。
 */
int XListView_resizeMode(const XListView* self);
/** @brief 设置布局模式（对标 QListView::setLayoutMode）。
 * @param self 目标视图。
 * @param mode 布局模式（XListViewLayoutMode 值；非法值忽略）。
 * @return 无返回值。
 * @note [B25 2026-11-21] Batched **真消费**：布局趟按 batchSize 分批
 *       处理条目（对标 Qt QListView::doItemsLayout，qlistview.cpp:
 *       1547-1566——SinglePass 一趟 doItemsLayout(rowCount) 全量，
 *       Batched 每趟 doItemsLayout(batchSize)）；SinglePass 仍一趟
 *       全量。横向流式重排布局不实现（@note）。
 */
void XListView_setLayoutMode(XListView* self, int mode);
/** @brief 查询布局模式。
 * @param self 目标视图。
 * @return XListViewLayoutMode 值；对象无效返回 0（SinglePass）。
 */
int XListView_layoutMode(const XListView* self);
/** @brief 设置条目移动模式（对标 QListView::setMovement）。
 * @param self 目标视图。
 * @param movement 移动模式（XListViewMovement 值；非法值忽略）。
 * @return 无返回值。
 * @note **真消费（2026-11-26 补齐）**：逐行对标 qlistview.cpp:194-206——
 *       `movement != Static` 联动 `setDragEnabled(true)` **与**
 *       `acceptDrops(true)`（`d->viewport->setAcceptDrops(movable)`，本框架
 *       拖放定靶沿父链找 acceptDrops 控件 ⇒ 打在视图本体上等价），并置布局
 *       脏标记（= `d->doDelayedItemsLayout()`）。**modeProperties 门控**：
 *       m_modeProperties 位集在**任何**调用（含同值）时置位（同 Qt），
 *       setViewMode 只复位未置位的属性；setSpacing/setFlow/setGridSize/
 *       setWordWrap 逐项置位，clearPropertyFlags 真清零。
 *       内部拖放**行重排**另由 `setDragDropMode(InternalMove)` 驱动（Qt 的
 *       Movement 无 InternalMove 值）——见 XListViewMovement 的 @details。
 */
void XListView_setMovement(XListView* self, int movement);
/** @brief 查询条目移动模式。
 * @param self 目标视图。
 * @return XListViewMovement 值；对象无效返回 0（Static）。
 */
int XListView_movement(const XListView* self);
/** @brief 设置批式布局批量（对标 QListView::setBatchSize）。
 * @param self 目标视图。
 * @param batchSize 每批条目数（>0；<=0 忽略，对标 Qt 拒绝非正值）。
 * @return 无返回值。
 * @note [B25 2026-11-21] **真消费**：布局模式下为 Batched 时，每趟
 *       布局至多处理 batchSize 个条目（对标 Qt doItemsLayout(batchSize)，
 *       qlistview.cpp:1547-1566）；SinglePass 一趟全量。非法值（<=0）
 *       **拒绝并保持原值**（Qt 6.8.0 实测：qWarning「Invalid batchSize
 *       (0)」+ 值不变，qlistview.cpp:362-370）。
 */
void XListView_setBatchSize(XListView* self, int batchSize);
/** @brief 查询批式布局批量。
 * @param self 目标视图。
 * @return 每批条目数（默认 100）；对象无效返回 0。
 */
int XListView_batchSize(const XListView* self);
/** @brief 设置均匀条目尺寸（对标 QListView::setUniformItemSizes）。
 * @param self 目标视图。
 * @param enable true 声明所有条目尺寸相同。
 * @return 无返回值。
 * @note [B25 2026-11-21] **真消费**：true 时全体条目共用**缓存的统一
 *       尺寸**（对标 Qt cachedItemSize：取**末项**的测量值——原文注释
 *       「the last item is probably the largest, so we use its size」，
 *       qlistview.cpp:1922-1926）；false 时**逐项测量**（每行取生效
 *       委托 SizeHint 虚槽的高度）。**测量源门槛**：只有**覆写了
 *       SizeHint 虚槽**的自定义委托参与测算（缺省委托不干预槽位行高，
 *       零像素漂移）。测量值随模型数据/结构、字体、视图宽、委托变化
 *       失效（缓存生成号）。默认 false。
 */
void XListView_setUniformItemSizes(XListView* self, bool enable);
/** @brief 查询均匀条目尺寸。 @param self 目标视图。 @return 已启用返回 true。 */
bool XListView_uniformItemSizes(const XListView* self);
/** @brief 清空 QListView 专属属性标志（对标 QListView::clearPropertyFlags）。
 * @param self 目标视图。
 * @return 无返回值。
 * @note 本库**有**属性标志体系：m_modeProperties 位集（XListView.c 的
 *       setSpacing/setFlow/setGridSize/setWordWrap 逐项置位，
 *       qlistview.cpp:422-471 的 modeProperties 口径）⇒ clearPropertyFlags
 *       真清零（qlistview.cpp:488-492），使后续 setViewMode 的属性复位
 *       生效。原注「XGui 项目无属性标志体系…本接口为无操作」已过时
 *       （2026-11-21 订正）。
 */
void XListView_clearPropertyFlags(XListView* self);
/** @brief 设置条目对齐（对标 QListView::setItemAlignment；按位存取）。
 * @param self 目标视图。
 * @param alignment 对齐位掩码（Qt::Alignment 位值，可组合）。
 * @return 无返回值。
 * @note 非 0 时条目文本按该掩码在行单元内对齐绘制（水平/垂直位均
 *       参与，未指定的维度回退左对齐/底对齐，@note）。
 */
void XListView_setItemAlignment(XListView* self, int alignment);
/** @brief 查询条目对齐位掩码。
 * @param self 目标视图。
 * @return 对齐位掩码；对象无效返回 0。
 */
int XListView_itemAlignment(const XListView* self);
/** @brief 设置橡皮筋选择框可见（对标 QListView::setSelectionRectVisible）。
 * @param self 目标视图。
 * @param show true 显示橡皮筋框。
 * @return 无返回值。
 * @note 〔2026-11-26 真消费〕可多选模式下左键拖动建框 + 施加矩形选区，
 *       框按 CE_RubberBand 绘制；SingleSelection/NoSelection 不画（Qt 属性
 *       文档 qlistview.cpp:1702-1707）。关掉时清残框并重绘（Qt 私有
 *       setSelectionRectVisible 的 `if (!visible) viewport->update()`，
 *       qlistview_p.h:354）。改前仅存储状态、框不绘制。
 */
void XListView_setSelectionRectVisible(XListView* self, bool show);
/** @brief 查询橡皮筋选择框可见。 @param self 目标视图。 @return 已启用返回 true。 */
bool XListView_isSelectionRectVisible(const XListView* self);
/** @brief 设置文本按词换行（对标 QListView::setWordWrap）。
 * @param self 目标视图。
 * @param on true 按词换行。
 * @return 无返回值。
 * @note 语义（对齐 Qt 6.8.3，源码+文档口径）：**换行不扩行高**——
 *       `QListView::wordWrap` 文档（qlistview.cpp:1671-1684）明写
 *       "the cell will not be expanded to make room for the text. It will
 *       print ellipsis for text that cannot be shown"。绘制走
 *       `XItemDelegate_drawText` 的 WrapText 分支：**装得下** ⇒ 逐行
 *       全画（多行可见）；**装不下** ⇒ 按 rect.height 截行 + 末可见行
 *       打省略号（[LISTWRAP 2026-12-10] 对标缺省链
 *       QCommonStylePrivate::calculateElidedText，qcommonstyle.cpp:889-962
 *       ——旧口径「装不下整段退化为单行省略」的绘制路径已不存在，
 *       本条为该口径的订正）；单行文本始终走单行路径（像素零漂移）。
 *       行高本身保持槽位下限（Qt 缺省链经委托 sizeHint 扩到整段高，
 *       viewItemSize，qcommonstyle.cpp:970-1024——「行高不扩」为登记
 *       的有界差异，见 XListView.c xlv_rowHeightAt 备注）。
 */
void XListView_setWordWrap(XListView* self, bool on);
/** @brief 查询文本按词换行。 @param self 目标视图。 @return 已启用返回 true。 */
bool XListView_wordWrap(const XListView* self);
/** @brief 设置行隐藏（对标 QListView::setRowHidden；平行数组随模型行数同步）。
 * @param self 目标视图。
 * @param row 行号（越界或未同步忽略）。
 * @param hide true 隐藏该行。
 * @return 无返回值。
 * @note 隐藏行不参与绘制与命中测试；数组长度与模型行数同步，
 *       新增行默认可见（参照 XTreeView 行状态数组模式）。
 */
void XListView_setRowHidden(XListView* self, int row, bool hide);
/** @brief 查询行隐藏（对标 QListView::isRowHidden）。
 * @param self 目标视图。
 * @param row 行号。
 * @return 已隐藏返回 true；越界、未同步或对象无效返回 false。
 */
bool XListView_isRowHidden(const XListView* self, int row);

/* ==================== [SP-09] 图标模式摆位（对标 QListView） ==================== */

/**
 * @brief 设置某行的**内容坐标**位置（对标 QListView::setPositionForIndex，
 *        qlistview.cpp:1329-1340 → QIconModeViewBase::setPositionForIndex
 *        :2869-2880 → moveItem :3338-3356）。
 * @param self 目标视图（NULL 无操作）。
 * @param x 目标内容坐标 x（像素）。
 * @param y 目标内容坐标 y（像素）。
 * @param row 模型行号（越界无操作）。
 * @return 无返回值。
 * @note **生效闸**（逐条对标 :1332-1336）：movement==Static、非 IconMode、
 *       row 越界/无模型 ⇒ 直接返回；ListMode 下 Qt 的
 *       QCommonListViewBase::setPositionForIndex 是空实现（qlistview_p.h:109）。
 *       生效时：先确保布局趟就位（Qt executePostedLayout），改该行矩形
 *       topLeft（尺寸不变，moveItem :3346）、置「已摆位」位（:3353-3355），
 *       内容区包围盒按新旧矩形并集重算（:3350）——超出视口则滚动范围跟随
 *       （:2878-2879 viewUpdateGeometries）⇒ visualRect/indexAt/绘制同源。
 *       **moved 位**使该行在后续布局趟跳过流槽位重排（doDynamicLayout
 *       :3202），直到 reset()/setViewMode()/setRootIndex() 清位
 *       （Qt clear() :3394-3399 / setViewMode :427 / setRootIndex :661）。
 */
void XListView_setPositionForIndex(XListView* self, int x, int y, int row);

/**
 * @brief 把坐标吸附到布局网格（对标 QIconModeViewBase::snapToGrid，
 *        qlistview.cpp:3358-3363：`x - x % grid.width()` 逐轴）。
 * @param self 目标视图（NULL 返回零坐标）。
 * @param x 输入 x（像素）。
 * @param y 输入 y（像素）。
 * @return 吸附后的坐标（XPoint 值语义）。
 * @note 网格维度 <=0（未启用）时该轴**原样返回**（Qt 无网格时除零未定义，
 *       本库作安全钳位，属有界差异）。取余为 C/Qt 的向零截断口径
 *       （负坐标吸附到 0 方向，qlistview.cpp:3360-3361 同款）。
 */
XPoint XListView_snapToGrid(const XListView* self, int x, int y);

/* ==================== 信号（对标 QListView） ==================== */

/** @brief indexesMoved 信号（对标 QListView::indexesMoved；条目被拖动
 *         移动完成后发射，携带被移动索引列表）。
 * @param self 目标视图。
 * @param rows 被移动行号数组（借用指针，仅在信号发射期间有效；可为 NULL）。
 * @param count 行号数量（<0 或 rows 为 NULL 按 0 处理）。
 * @return 信号句柄（函数地址，用作信号标识）。
 * @note 参数对标 QModelIndexList：平铺行模型下列固定为 modelColumn，
 *       以行号数组 + 数量传递。真实发射点已接：IconMode + Free/Snap 的
 *       内部拖放落位完成后由 `xlv_iconDropReposition` 经本信号发射
 *       （对标 QListView::filterDropEvent 末段 emitIndexesMoved，
 *       qlistview.cpp:2961-2968）；载荷 = 本次实际移动的选中行。派生宿主
 *       与 Static/ListMode 不进入该链（InternalMove 行重排按 Qt 口径
 *       不发本信号）。接入层仍可手工调用触发。
 */
void* XListView_indexesMoved_signal(XListView* self, const int* rows,
                                    int count);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABLEWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XLISTVIEW_H */
