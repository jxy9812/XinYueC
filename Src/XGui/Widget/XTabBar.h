/**
 * @file       XTabBar.h
 * @brief      XTabBar 选项卡条控件（对标 Qt 6.8 QTabBar）。
 * @details    选项卡条：addTab/insertTab/removeTab/moveTab/setTabText/
 *             setTabEnabled/setTabVisible/setCurrentIndex + 点击切换、拖拽
 *             换位（movable）、角按钮槽、当前项与点击/双击/关闭/换位信号；
 *             页签布局对齐 Qt（qtabbar.cpp layoutTabs）：**单行**按
 *             tabSizeHint 的自然宽排布，expanding 时把多余宽按「自然宽超过
 *             均分者保自然宽、其余均分剩余」的迭代口径摊平（本机 Qt 6.8
 *             探针：400 宽 3 签自然宽 53/163/39 ⇒ 119/163/118）；页签总宽
 *             超出条长且 usesScrollButtons 时进入溢出滚动（两端按钮 +
 *             偏移）。
 *             方向（P0-01，对标 QTabBarPrivate::verticalTabs）：无独立
 *             orientation 字段——形状 West/East 四值（2/3/6/7）即竖排，
 *             页签沿 y 堆叠、tabRect/tabAt 两轴互换、文本 ±90° 旋转
 *             （East 族 +90°、West 族 -90°）；XTabWidget 的
 *             tabPosition(West/East) 经形状映射落到这四值。
 *             sizeHint 取全部可见页签矩形并集（竖排两轴转置）；
 *             minimumSizeHint 按 Qt（qtabbar.cpp:1502-1516）分
 *             usesScrollButtons 两档（竖排同式转置）。
 *             缺省值对齐 Qt 6.8 实测：elideMode=ElideNone(3)、
 *             selectionBehaviorOnRemove=SelectRightTab(1)、
 *             iconSize=16×16（样式 PM_TabBarIconSize；QSize 口径，
 *             宽高可不同，见 XTabBar_setIconSize_2）、expanding=true、
 *             usesScrollButtons=true。
 *             tabsClosable 为**每页真实关闭按钮子控件**（对标 Qt 经
 *             setTabButton(RightSide, CloseButton) 挂按钮：本机探针
 *             tabButton(0,RightSide) 在 closable 时返回 CloseButton 类、
 *             关闭开关后返回空）；tabButton() 可读到该按钮。
 *             逐页提示（P3-61）：悬停页签弹出 tabToolTip（锚页签矩形），
 *             离开/换页/拖拽收起。
 * @note       模块总开关 XTABBAR_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XTABBAR_H
#define XTABBAR_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XString.h"
/** @brief XAbstractButton 前向声明（tabButton 借用指针）。 */
typedef struct XAbstractButton XAbstractButton;

#if XWIDGET_ON && XTABBAR_ON

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XTabBar)
/* [Qt 对齐 2026-11-11] QTabBar 的 protected virtual（qtabbar.h:159-163）：
 * 页签尺寸/最小尺寸可被子类定制，插入/移除/布局变化回调。追加在父类槽之后
 * （同 XTabWidget 的 TabInserted/TabRemoved 先例）。 */
XCLASS_DEFINE_ENUM(XTabBar, TabSizeHint) = XCLASS_VTABLE_GET_SIZE(XWidget),
XCLASS_DEFINE_ENUM(XTabBar, MinimumTabSizeHint),
XCLASS_DEFINE_ENUM(XTabBar, TabInserted),
XCLASS_DEFINE_ENUM(XTabBar, TabRemoved),
XCLASS_DEFINE_ENUM(XTabBar, TabLayoutChange),
XCLASS_DEFINE_END(XTabBar)

/** @brief XTabBar 选项卡条对象。 */
typedef struct XTabBar
{
    XWidget m_base;                  /**< 基类成员；必须是第一个。 */
    /* 指针组（8B 对齐）。 */
    XString** m_titles;              /**< 项标题数组（每项 XString* 拥有）。 */
    bool*   m_enabled;               /**< 各项启用状态。 */
    XTimerId m_scrollRepeatTimer;    /**< §8.0g11 连发定时器（intptr_t；XTIMER_INVALID_ID=无）。 */
    uint32_t* m_tabTextColors;       /**< 各项文本颜色（0=默认；平行数组）。 */
    XString** m_tabToolTips;         /**< 各项提示（平行数组；对象拥有）。 */
    XString** m_tabWhatsThis;        /**< 各项帮助文本（平行数组；对象拥有）。 */
    XString** m_tabAccessibleNames;  /**< 各项无障碍名称（平行数组；对象拥有）。 */
    XString** m_tabIcons;            /**< 各项图标路径（平行数组；对象拥有）。 */
    XString** m_tabData;             /**< 各项数据（平行数组；对象拥有）。 */
    XAbstractButton** m_tabButtons;  /**< 各项右角按钮（RightSide 槽；平行
                                          数组；reparent 归本控件）。 */
    XAbstractButton** m_tabLeftButtons; /**< 各项左角按钮（LeftSide 槽；
                                             平行数组；reparent 归本控件）。 */
    bool*   m_tabVisible;            /**< 各项可见（平行数组；默认 true）。 */
    bool*   m_tabCloseOwned;         /**< 右角按钮中由 tabsClosable 自动创建
                                         的关闭按钮标记（平行数组；析构/
                                         关闭开关时只回收这些，不误删用户经
                                         setTabButton 挂的自定义按钮）。 */
    uint16_t* m_tabWidths;           /**< 各页签布局宽缓存（平行数组；按
                                         tabSizeHint/expanding/溢出重算）。 */
    int16_t* m_lastTabs;             /**< 各页签上次停留页（平行数组；对标
                                         QTabBarPrivate::Tab::lastTab，供
                                         SelectPreviousTab 精确改选）。 */
    int16_t m_layoutBarW;            /**< 布局宽缓存对应的条宽（-1=失效）。 */
    /* [内存治理 2026-10-11] 标志位字（对标 XObject uint32_t 位域风格）：
       9 个 bool + 3 个小值域枚举（elide 0..3 / 移除行为 0..2 / 形状 0..1）
       原分散占 9B bool + 3×4B int（含对齐洞），合并后 1 字。 */
    uint32_t m_tabsClosable : 1;     /**< 可关闭（字段保留）。 */
    uint32_t m_movable : 1;          /**< 可拖动（拖拽换位 + tabMoved）。 */
    uint32_t m_dragActive : 1;       /**< 拖拽换位进行中。 */
    uint32_t m_autoHide : 1;         /**< 自动隐藏。 */
    uint32_t m_expanding : 1;        /**< 扩展。 */
    uint32_t m_changeCurrentOnDrag : 1; /**< 拖拽悬停切换（Qt QTabBar::event
                                             DragEnter/DragMove 消费：开启且
                                             acceptDrops=true 时按悬停页签
                                             起延迟定时器切当前页；见
                                             VXTabBar_drag*Event/timerEvent）。 */
    uint32_t m_usesScrollButtons : 1;/**< 滚动按钮（默认 true，对标 Qt）。 */
    uint32_t m_documentMode : 1;     /**< 文档模式（对标 QTabBar::documentMode；
                                          **样式/绘制层不直接消费**——本机
                                          Qt 6.8.0 + Fusion offscreen 探针
                                          实测独立 QTabBar 只改它 0 像素差。
                                          视觉效果由
                                          XTabWidget_setDocumentMode 的四联动
                                          下发：expanding=!enable、
                                          drawBase=**enable**（方向见
                                          qtabwidget.cpp:1372），
                                          见 XTabWidget.c 该 setter）。 */
    uint32_t m_drawBase : 1;         /**< 绘制基底（QTabBar 自身缺省 true，
                                          qtabbar_p.h:56；QTabWidget 构造期对
                                          自建条置 false，qtabwidget.cpp:203，
                                          文档模式再打开）。 */
    uint32_t m_elideMode : 3;        /**< 省略模式（Qt::TextElideMode 0..3）。 */
    uint32_t m_selectionBehavior : 3;/**< 移除行为（0..2）。 */
    uint32_t m_shape : 3;            /**< 页签形状（Qt::TabShape 0..7：
                                          RoundedNorth=0..TriangularEast=7；
                                          West/East 四值即竖排判据（P0-01），
                                          形状同时驱动无样式回退的轮廓
                                          （P0-34；圆角矩形/三角梯形）与
                                          样式分支的轮廓（样式选项升级为
                                          派生 XStyleOptionTab 并下发
                                          m_shape，XCommonStyle 的
                                          xcs_drawTabShape 消费）。 */
    uint32_t m_tabBarFlagsUnused : 14; /**< 保留位。 */
    int     m_dragPressX;            /**< 按下时鼠标 x（本地坐标；保守保留 int）。 */
    XTimerId m_switchTabTimerId;     /**< changeCurrentOnDrag 延迟切页定时器 id
                                          （XTIMER_INVALID_ID=未挂；对标
                                          QTabBarPrivate::switchTabTimerId）。 */
    int16_t m_switchTabCurrentIndex; /**< changeCurrentOnDrag 待切页签索引
                                          （-1=无；对标 switchTabCurrentIndex）。 */
    /* [内存治理 2026-10-11] 短整型值：项数/索引页签量级 ≤32767；-1 哨兵
       （currentIndex/dragIndex）用有符号 int16_t；scrollOffset 经
       xtabbar_scrollBy clamp 恒 ≥0，uint16_t 承载 px；连发方向 -1/0/+1
       用 int8_t，连发跳计数 ≤3 用 uint8_t。 */
    int16_t m_count;                 /**< 项数。 */
    int16_t m_capacity;              /**< 容量。 */
    int16_t m_currentIndex;          /**< 当前项（-1 无）。 */
    int16_t m_dragIndex;             /**< 拖拽起始页签索引（-1 无）。 */
    int16_t m_hoverIndex;            /**< 悬停页签索引（提示弹出用；
                                          -1 无；瞬态交互态）。 */
    uint16_t m_iconSizeW;            /**< 页签图标宽（px；0=默认 16）——
                                      *   对标 QTabBar::iconSize() 的 QSize.width。 */
    uint16_t m_iconSizeH;            /**< 页签图标高（px；0=默认 16）——
                                      *   对标 QTabBar::iconSize() 的 QSize.height。 */
    uint16_t m_scrollOffset;         /**< 滚动偏移（px；恒 ≥0，溢出态下最左可见内容 x）。 */
    int8_t  m_scrollRepeatDir;       /**< §8.0g11 按住连发方向（-1 左/+1 右/0 无）。 */
    uint8_t m_repeatSkip;            /**< §8.0g11 连发首段延迟计数（350ms≈3 跳）。 */
} XTabBar;

/* ==================== 生命周期 ==================== */

XVtable* XTabBar_class_init(void);
/** @brief X页签条init（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 无返回值。
 */
void XTabBar_init(XTabBar* self, XWidget* parent, XWidgetFlags flags);
#define XTabBar_create(parent, flags) XTabBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/** @brief X页签条createex（对标 Qt 同名接口）。
 * @param memory XMemoryType 参数。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 返回对象指针；无效时返回 NULL。
 */
XTabBar* XTabBar_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* ==================== API（对标 QTabBar public API 子集） ==================== */

/** @brief 追加页签（XString 主版本；对标 QTabBar::addTab）。
 * @param self 目标控件指针。
 * @param text 借用 XString*；不能为 NULL。
 * @return 新页签索引；参数无效时返回 -1。
 */
int XTabBar_addTab(XTabBar* self, const XString* text);
/** @brief 追加页签（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 新页签索引；参数无效时返回 -1。
 */
int XTabBar_addTab_2(XTabBar* self, const char* text);
/** @brief 插入页签（XString 主版本；对标 QTabBar::insertTab）。
 * @param self 目标控件指针。
 * @param index 索引（0 起；负数/越界一律追加到末尾，对标 Qt
 *        validIndex 判据 qtabbar.cpp:957-959）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 插入位置索引；参数无效时返回 -1。
 */
int XTabBar_insertTab(XTabBar* self, int index, const XString* text);
/** @brief 插入页签（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起；负数/越界一律追加到末尾，对标 Qt）。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 插入位置索引；参数无效时返回 -1。
 */
int XTabBar_insertTab_2(XTabBar* self, int index, const char* text);
/** @brief X页签条remove页签（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 无返回值。
 */
void XTabBar_removeTab(XTabBar* self, int index);
/** @brief X页签条count（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTabBar_count(const XTabBar* self);
/** @brief X页签条current索引（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XTabBar_currentIndex(const XTabBar* self);
/** @brief X页签条set当前索引（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 无返回值。
 */
void XTabBar_setCurrentIndex(XTabBar* self, int index);
/** @brief 读取页签文本（返回新建 XString*，调用方负责 delete_base；对标 QTabBar::tabText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 新建 XString*；参数无效时返回 NULL。
 */
XString* XTabBar_tabText(const XTabBar* self, int index);
/** @brief 读取页签文本（UTF-8 借用；对标 QTabBar::tabText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 内部 UTF-8 借用指针；参数无效时返回空串，不得释放或修改。
 */
const char* XTabBar_tabText_2(const XTabBar* self, int index);
/** @brief 设置页签文本（XString 主版本；对标 QTabBar::setTabText）。
 * @details 文本宽改变自然宽/首选尺寸 ⇒ 重排并 `updateGeometry()`
 *          （QTabBarPrivate::refresh 尾部，qtabbar.cpp:823-843）；父布局
 *          随后重算。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XTabBar_setTabText(XTabBar* self, int index, const XString* text);
/** @brief 设置页签文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XTabBar_setTabText_2(XTabBar* self, int index, const char* text);
/** @brief X页签条is页签启用（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTabBar_isTabEnabled(const XTabBar* self, int index);
/** @brief X页签条set页签启用（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param enabled bool 开关：true 启用。
 * @return 无返回值。
 */
void XTabBar_setTabEnabled(XTabBar* self, int index, bool enabled);
/** @brief X页签条tabs可关闭（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTabBar_tabsClosable(const XTabBar* self);
/** @brief X页签条setTabs可关闭（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param closable bool 参数。
 * @return 无返回值。
 */
void XTabBar_setTabsClosable(XTabBar* self, bool closable);
/** @brief X页签条is可移动（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XTabBar_isMovable(const XTabBar* self);
/** @brief X页签条set可移动（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param movable bool 参数。
 * @return 无返回值。
 */
void XTabBar_setMovable(XTabBar* self, bool movable);

/* ==================== 信号 ==================== */

void* XTabBar_currentChanged_signal(XTabBar* self, int index);
/** @brief X页签条tabCloseRequested 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XTabBar_tabCloseRequested_signal(XTabBar* self);
/** @brief 页签点击信号（对标 QTabBar::tabBarClicked(int)；载荷：页签索引）。
 * @details 任意鼠标键、滚动按钮区之外都会发射；空白区载荷 **-1**
 *          （qtabbar.cpp:2122-2137）。 */
void* XTabBar_tabBarClicked_signal(XTabBar* self, int index);
/** @brief 页签双击信号（对标 QTabBar::tabBarDoubleClicked(int)；载荷：页签索引）。
 * @details 任意鼠标键、滚动按钮区之外都会发射（空白 **-1**），随后同 Qt
 *          复派 mousePressEvent（qtabbar.cpp:2350-2360）。 */
void* XTabBar_tabBarDoubleClicked_signal(XTabBar* self, int index);
/** @brief tabMoved(int,int) 信号（对标 QTabBar::tabMoved；载荷：from,to）。 */
void* XTabBar_tabMoved_signal(XTabBar* self, int from, int to);

/* ==================== Task 2.2：QTabBar 外观/几何/项属性 ==================== */

/** @brief 设置文档模式。 @param self 目标控件。 @param enable true 开启。 */
void XTabBar_setDocumentMode(XTabBar* self, bool enable);
/** @brief 查询文档模式。 @param self 目标控件。 @return 开启返回 true。 */
bool XTabBar_documentMode(const XTabBar* self);
/** @brief 设置省略模式（对标 QTabBar::setElideMode）。
 * @details 取值 Qt::TextElideMode 0..3；绘制时按本值对页签文本省略
 *          （对标 QTabBar::initStyleOption 用 d->elideMode，qtabbar.cpp:202-210）。
 * @param self 目标控件。 @param mode 省略模式码。 */
void XTabBar_setElideMode(XTabBar* self, int mode);
/** @brief 查询省略模式（默认 ElideNone=3）。 @param self 目标控件。 @return 模式码。 */
int XTabBar_elideMode(const XTabBar* self);
/** @brief 设置扩展模式。 @param self 目标控件。 @param enable true 扩展。 */
void XTabBar_setExpanding(XTabBar* self, bool enable);
/** @brief 查询扩展模式。 @param self 目标控件。 @return 扩展返回 true。 */
bool XTabBar_expanding(const XTabBar* self);
/** @brief 设置滚动按钮（对标 QTabBar::setUsesScrollButtons；Qt 默认 true）。
 * @details 开启且页签总宽超出选项卡条时进入溢出态：单行布局 +
 *          两端滚动按钮 + 偏移滚动；关闭时维持旧换行挤压布局。
 * @param self 目标控件。 @param enable true 启用。
 */
void XTabBar_setUsesScrollButtons(XTabBar* self, bool enable);
/** @brief 查询滚动按钮（默认 true）。 @param self 目标控件。 @return 启用返回 true。 */
bool XTabBar_usesScrollButtons(const XTabBar* self);
/** @brief 溢出态查询（页签总宽 > 选项卡条宽；与开关无关）。
 * @param self 目标控件；NULL 返回 false。
 * @return 溢出返回 true。
 */
bool XTabBar_isOverflowed(const XTabBar* self);
/** @brief 有效滚动偏移（clamp 后 px；非溢出态恒 0）。
 * @param self 目标控件；NULL 返回 0。
 * @return 当前滚动偏移。
 */
int XTabBar_scrollOffset(const XTabBar* self);
/** @brief 选项卡条布局高度提示（供容器按宽预留高度；非 Qt 对标项）。
 * @details 溢出滚动模式恒单行；否则按换行布局行数计。单行高 = 页签高
 *          （缺省 24；图标高超过默认 16 时随之撑高，见
 *          XTabBar_setIconSize_2 / XTabBar_tabHeight）。
 * @param self 目标控件；NULL 返回 0。
 * @param forWidth 假定宽度（px）。
 * @return 建议高度（行数 × 页签高）。
 */
int XTabBar_barHeightHint(const XTabBar* self, int forWidth);
/** @brief 设置基底绘制（对标 QTabBar::setDrawBase；缺省 true）。
 * @details [P3-59] 关闭后每页贴边基线不画（此前绘制无条件画、视觉零
 *          变化）；Qt 语义 = PE_FrameTabBarBase 由 drawBase 控制。
 * @param self 目标控件。 @param enable true 绘制。 */
void XTabBar_setDrawBase(XTabBar* self, bool enable);
/** @brief 查询基底绘制。 @param self 目标控件。 @return 绘制返回 true。 */
bool XTabBar_drawBase(const XTabBar* self);
/** @brief 设置页签形状（对标 QTabBar::setShape）。
 * @details 取值域为 Qt::TabShape 全 8 值（RoundedNorth=0、RoundedSouth=1、
 *          RoundedWest=2、RoundedEast=3、TriangularNorth=4、TriangularSouth=5、
 *          TriangularWest=6、TriangularEast=7）；越界值忽略，同值早退。
 *          [P0-01] West/East 四值（2/3/6/7）即竖排判据（Qt
 *          QTabBarPrivate::verticalTabs）：页签沿 y 堆叠、tabRect/tabAt
 *          两轴互换、文本 ±90° 旋转、sizeHint 转置；形状切换同步重算
 *          布局与尺寸提示（qtabbar.cpp:878 的 refresh 口径）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param shape 形状码（0..7）。
 * @return 无返回值。
 */
void XTabBar_setShape(XTabBar* self, int shape);
/** @brief 查询页签形状（对标 QTabBar::shape）。
 * @param self 目标控件；传入 NULL 时返回 0。
 * @return 形状码（0..7；缺省 0=RoundedNorth）。
 */
int XTabBar_shape(const XTabBar* self);
/** @brief 由 QTabWidget 的 TabShape × TabPosition 解析 QTabBar::Shape。
 * @details 对标 Qt 6.8.3 qtabwidget.cpp:1421-1435 `_q_tb_tabBarShapeFrom`：
 *          Rounded(0)/Triangular(1) × North(0)/South(1)/West(2)/East(3)
 *          → 0..7（Triangular 档为 4..7）；**非法方位回落 RoundedNorth=0**
 *          （Qt 原文即使 Triangular 也回落 0）。XMainWindow/XMdiArea 的
 *          setTabShape/setTabPosition 必须经此映射，不能把 TabShape 码
 *          直接喂 `XTabBar_setShape`（直接喂会把 Triangular 画成 South）。
 * @param tabShape QTabWidget::TabShape（0=Rounded，1=Triangular）。
 * @param tabPosition QTabWidget::TabPosition（0=N..3=E）。
 * @return QTabBar::Shape 0..7。
 */
int XTabBar_shapeFromTabShapePosition(int tabShape, int tabPosition);
/** @brief 设置页签图标尺寸（方边便捷重载，对标 QTabBar::setIconSize）。
 * @details 旧单值入口：宽=高 委托给 XTabBar_setIconSize_2（方边语义）。
 *          0 表示使用默认尺寸（默认 = 样式 PM_TabBarIconSize，Qt 6.8
 *          Fusion 实测 16×16），负值忽略。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param size 方边像素值；0=默认，<0 忽略。
 * @return 无返回值。
 */
void XTabBar_setIconSize(XTabBar* self, int size);
/** @brief 设置页签图标尺寸（二维重载，对标
 *         QTabBar::setIconSize(const QSize&)：宽高可不同）。
 * @details 宽高分别保存（0 表示该轴取默认 16）。图标高超过默认页签
 *          留白时按 Qt 口径撑高页签（qtabbar.cpp:1595-1599 的
 *          `qMax(fm.height(), iconSize.height()) + vframe`），页签条
 *          sizeHint/barHeightHint 随动。任一轴为负忽略整次调用（旧单值
 *          入口的负值忽略语义）；宽高均未变时早退。
 * @note 与 Qt 的差异（本机 Qt 6.8.3 探针：setIconSize(30,22) ⇒
 *       tabSizeHint 由 77×29 变 91×34；setIconSize(32,40) ⇒ 93×52；
 *       iconSize(-1,30) ⇒ iconSize() 回落 (16,16)；iconSize(0,0) ⇒
 *       合法零尺寸、图标不占位 61×29）：Qt 的「0」是合法 QSize、负值
 *       使整体失效回落样式缺省；本库沿用旧单值入口的「0=缺省」口径，
 *       以便 XTabBar_setIconSize(0) 继续表示复位。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param size 图标尺寸（宽高可不同）；任一轴为负忽略整次调用，0 表示
 *             该轴取默认 16。
 * @return 无返回值。
 */
void XTabBar_setIconSize_2(XTabBar* self, XSize size);
/** @brief 查询页签图标尺寸的宽（方边便捷视图；对标 QTabBar::iconSize）。
 * @note Qt 只有 QSize 版；非方形尺寸用 XTabBar_iconSize_2 读取。
 * @param self 目标控件；传入 NULL 时返回 16。
 * @return 图标宽像素值；未显式设置时返回默认 16（样式口径）。
 */
int XTabBar_iconSize(const XTabBar* self);
/** @brief 查询页签图标尺寸（二维重载，对标 QTabBar::iconSize 的 QSize）。
 * @details 与 XTabBar_iconSize 读同一份记录：旧单值入口设置时宽=高；
 *          XTabBar_setIconSize_2 设置时按给定宽高分别读回。
 * @param self 目标控件；传入 NULL 时返回 (16,16)。
 * @return (width,height)；未显式设置的轴取默认 16。
 */
XSize XTabBar_iconSize_2(const XTabBar* self);
/** @brief 设置自动隐藏（对标 QTabBar::setAutoHide）。
 * @details 仅存储状态；单页自动隐藏行为尚未接入渲染/布局层。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param enable true 时仅一个页签自动隐藏页签条。
 * @return 无返回值。
 */
void XTabBar_setAutoHide(XTabBar* self, bool enable);
/** @brief 查询自动隐藏（对标 QTabBar::autoHide）。
 * @param self 目标控件；传入 NULL 时返回 false。
 * @return 自动隐藏返回 true。
 */
bool XTabBar_autoHide(const XTabBar* self);
/** @brief 设置移除页签时的选择行为（对标
 *         QTabBar::setSelectionBehaviorOnRemove）。
 * @details 移除当前页后：SelectLeftTab 取左侧首个可见页签；SelectRightTab
 *          取右侧首个可见（右侧无则左侧）；SelectPreviousTab 取该页的
 *          **lastTab**（上次停留页，逐页跟踪，qtabbar.cpp:1046-1073；本机
 *          Qt 探针：访问 0→2→3→2 后移除 2 选中原签 3），lastTab 失效时
 *          回退 SelectRightTab 口径。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param behavior 行为码（对标 SelectionBehavior：0=SelectLeftTab，
 *        1=SelectRightTab（缺省），2=SelectPreviousTab）。
 * @return 无返回值。
 */
void XTabBar_setSelectionBehaviorOnRemove(XTabBar* self, int behavior);
/** @brief 查询移除页签时的选择行为（对标
 *         QTabBar::selectionBehaviorOnRemove）。
 * @param self 目标控件；传入 NULL 时返回 1。
 * @return 行为码（0=SelectLeftTab，1=SelectRightTab，2=SelectPreviousTab）。
 */
int XTabBar_selectionBehaviorOnRemove(const XTabBar* self);
/** @brief 设置拖拽悬停切换当前页签（对标
 *         QTabBar::setChangeCurrentOnDrag）。
 * @details Qt 6.8（qtabbar.cpp:1750-1771 事件分支 + :2475-2482 定时器
 *          到期）：开启后须另置 acceptDrops=true，DragEnter 被接受、
 *          DragMove 命中启用的页签即起延迟定时器（样式
 *          SH_TabBar_ChangeCurrentDelay，Qt Fusion 缺省 500ms），到期把
 *          当前页切到悬停页签；DragLeave/Drop 取消待切。关闭时撤销未到期
 *          的切换（Qt :2774）。本端口已按此接通（XTabBar.c 的
 *          VXTabBar_drag*Event / VXTabBar_timerEvent）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param enable true 时拖拽悬停可切换当前页签。
 * @return 无返回值。
 */
void XTabBar_setChangeCurrentOnDrag(XTabBar* self, bool enable);
/** @brief 查询拖拽悬停切换（对标 QTabBar::changeCurrentOnDrag）。
 * @param self 目标控件；传入 NULL 时返回 false。
 * @return 开启返回 true。
 */
bool XTabBar_changeCurrentOnDrag(const XTabBar* self);
/** @brief 页签矩形（对标 `QTabBar::tabRect`，QRect 按值返回，
 *         qtabbar.h:101 `QRect tabRect(int index) const`）。
 * @param self 目标控件。
 * @param index 页签号。
 * @return 页签矩形（控件局部坐标）；`self` 为 NULL、`index` 越界或布局
 *         缓存不可用时返回**零矩形** `{0,0,0,0}` ⇒ 调用方以
 *         `!XRect_isNull(&r)` 判「取得几何」（原 bool 返回值的等价判定）。
 *         合法页签高恒 >= 24（`xtabbar_tabHeight` 下限），故合法矩形不会
 *         与零矩形混淆；**隐藏页签是「宽 0、高 > 0」的合法矩形**，不判无效。
 * @note  [按值返回 2026-11-25] 原 `bool(..., XRect* out)` 出参入口已删除
 *        （不保留包装）。
 */
XRect XTabBar_tabRect(const XTabBar* self, int index);
/** @brief 位置命中页签（对标 QTabBar::tabAt）。
 * @param self 目标控件。
 * @param pos 局部坐标点。
 * @return 页签号；未命中 -1。
 */
int XTabBar_tabAt(const XTabBar* self, const XPoint* pos);
/** @brief 页签高（X 扩展便捷查询；Qt 6.8 无 tabHeight 公共 API）。
 * @details 缺省 24；图标高超过默认图标(16)时按图标高撑高（Qt 口径
 *          `qMax(字体高, 图标高) + 垂直留白`，留白恒 8），未显式设置
 *          图标时恒 24。
 * @param self 目标控件。
 * @return 页签高（px）；NULL 时返回缺省 24。
 */
int XTabBar_tabHeight(const XTabBar* self);
/* [P2-56] `XTabBar_isEmpty` 已删：与 `XTabBar_count(self)==0` 完全等价
 * （NULL 同判空，count(NULL)=0），无过渡别名——3 处调用点已本批迁改。 */
/** @brief 设置页签图标路径（XString 主版本；嵌入式以路径表达）。
 * @details 对标 QTabBar::setTabIcon（qtabbar.cpp:1249-1260）：**新旧图标
 *          都非空**时只重画该页签矩形（simpleIconChange），不重排/不
 *          updateGeometry；图标有无发生变化才走 refresh（重排 + 尺寸提示 +
 *          updateGeometry）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param path 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabBar_setTabIcon(XTabBar* self, int index, const XString* path);
/** @brief 设置页签图标路径（UTF-8 兼容重载）。 */
void XTabBar_setTabIcon_2(XTabBar* self, int index, const char* path);
/** @brief 读取页签图标路径（内部借用 XString*；不得释放）。 */
const XString* XTabBar_tabIcon(const XTabBar* self, int index);
/** @brief 读取页签图标路径（UTF-8 借用）。 */
const char* XTabBar_tabIcon_2(const XTabBar* self, int index);
/** @brief 设置页签文本颜色（对标 QTabBar::setTabTextColor）。
 * @details [P3-58 / Qt 6.8 对齐 2026-11-22] 存色即生效，且对**所有状态**
 *          生效：普通/选中/禁用页签都取该项色（Qt 在
 *          QTabBar::initBasicStyleOption 里执行
 *          `option->palette.setColor(q->foregroundRole(), tab.textColor)`，
 *          foregroundRole()=WindowText 且 setColor 覆盖全部颜色组，
 *          qtabbar.cpp:154-155 / qpalette.cpp:129-137）。实现上：非当前页
 *          照旧下发样式选项 m_textColor（样式层标签绘制优先消费），所有
 *          已设色页另按 Qt 原文把该项色写进选项 palette 的 WindowText
 *          role（全部颜色组）⇒ 选中/禁用页也带该项色；0=恢复调色板派生
 *          （未设色项不被覆盖）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param color ARGB；0=默认。
 * @return 无返回值。
 */
void XTabBar_setTabTextColor(XTabBar* self, int index, uint32_t color);
/** @brief 读取页签文本颜色。 @param self 目标控件。 @param index 页签号。 @return ARGB。 */
uint32_t XTabBar_tabTextColor(const XTabBar* self, int index);
/** @brief 设置页签提示（XString 主版本；对标 setTabToolTip）。
 * @details [P3-61] 悬停页签即弹出（MouseMove 命中变化经 XToolTip
 *          锚页签矩形弹出，离开/换页/拖拽收起）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param tip 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabBar_setTabToolTip(XTabBar* self, int index, const XString* tip);
/** @brief 设置页签提示（UTF-8 兼容重载）。 */
void XTabBar_setTabToolTip_2(XTabBar* self, int index, const char* tip);
/** @brief 读取页签提示（内部借用 XString*；不得释放）。 */
const XString* XTabBar_tabToolTip(const XTabBar* self, int index);
/** @brief 读取页签提示（UTF-8 借用）。 */
const char* XTabBar_tabToolTip_2(const XTabBar* self, int index);
/** @brief 设置页签帮助文本（XString 主版本；对标 QTabBar::setTabWhatsThis）。
 * @details What's This 为逐项独立存储（平行数组 m_tabWhatsThis），
 *          不与提示（tabToolTip）共用槽位。
 * @param self 目标控件。
 * @param index 页签号。
 * @param text 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabBar_setTabWhatsThis(XTabBar* self, int index, const XString* text);
/** @brief 设置页签帮助文本（UTF-8 兼容重载，转发主版本）。 */
void XTabBar_setTabWhatsThis_2(XTabBar* self, int index, const char* text);
/** @brief 读取页签帮助文本（内部借用 XString*；不得释放）。
 * @param self 目标控件；传入 NULL 或页签号无效时返回 NULL。
 * @param index 页签号。
 * @return 借用内部 XString 指针；无内容或参数无效时返回 NULL。
 */
const XString* XTabBar_tabWhatsThis(const XTabBar* self, int index);
/** @brief 读取页签帮助文本（UTF-8 借用；无内容时返回空串）。 */
const char* XTabBar_tabWhatsThis_2(const XTabBar* self, int index);
/** @brief 设置页签无障碍名称（XString 主版本；对标
 *         QTabBar::setAccessibleTabName）。
 * @details 每页签独立的 accessibleName 承载（平行数组
 *          m_tabAccessibleNames），并按 Qt 语义派发**per-tab** 无障碍事件：
 *          `XAccessibleEvent_NameChanged` + 子槽位 `index`
 *          （对标 qtabbar.cpp:2835-2844 的 `event.setChild(index)`）。
 *          Qt 该 setter **没有同值早退** ⇒ 同值再设也会再发一次事件；
 *          越界索引静默忽略（Qt 的 `d->at(index)` 判空）。
 *          本事件的派发**不过** isActive 闸（Qt 的 setAccessibleTabName
 *          直调 updateAccessibility，:2840-2842 无闸；切页的 Focus/
 *          Selection 才有 qtabbar.cpp:1428 的
 *          `if (QAccessible::isActive())` 闸，见
 *          XPlatformAccessibility_isDispatchActive）。
 *          平台后端据此把变更落到第 index 个页签子对象上（posix 的 AT-SPI
 *          发 `PropertyChange:accessible-name` 于子对象路径）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param name 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabBar_setAccessibleTabName(XTabBar* self, int index,
                                  const XString* name);
/** @brief 设置页签无障碍名称（UTF-8 兼容重载，转发主版本）。 */
void XTabBar_setAccessibleTabName_2(XTabBar* self, int index,
                                    const char* name);
/** @brief 读取页签无障碍名称（内部借用 XString*；不得释放）。
 * @param self 目标控件；传入 NULL 或页签号无效时返回 NULL。
 * @param index 页签号。
 * @return 借用内部 XString 指针；无内容或参数无效时返回 NULL。
 */
const XString* XTabBar_accessibleTabName(const XTabBar* self, int index);
/** @brief 读取页签无障碍名称（UTF-8 借用；无内容时返回空串）。
 * @note 越界/未设时返回 ""，对标 QTabBar::accessibleTabName 的
 *       「越界返回空 QString」（qtabbar.cpp:2849-2855）。
 */
const char* XTabBar_accessibleTabName_2(const XTabBar* self, int index);
/* 无障碍子对象模型（自述；实现见 XTabBar.c「页签无障碍子对象」段）：
 * 每页建模为**可访问子对象**（对标 Qt 的 QAccessibleTabBar /
 * QAccessibleTabButton，complexwidgets.cpp:48-270）——子槽位
 * 0..count-1 = 页签，count/count+1 = 左右滚动按钮；子对象面
 * （角色/名称/描述/帮助/全局矩形/状态/press 动作）由 XTabBar.c 实现的
 * XAccessibleChildProvider 提供，平台后端经
 * XPlatformAccessibility_childProviderFor 取用。
 * **公共头不放实例级子对象查询入口**——与 Qt 一致，子对象面属于无障碍
 * 接口层而不是 QTabBar 的公共 API。 */
/** @brief 页签角按钮槽位（对标 QTabBar::ButtonPosition，qtabbar.h:47-50）。
 * @details 枚举名/值按全树惯例 <Class><Enum> / X<Class><Enum>_*；
 *          LeftSide=0（页签左角），RightSide=1（页签右角）。
 *          [P1-38] 原 `int position` 参数自本版起改用本具名枚举。
 */
typedef enum XTabBarButtonPosition
{
    XTabBarButtonPosition_LeftSide = 0,  /**< 左角槽位（Qt LeftSide=0）。 */
    XTabBarButtonPosition_RightSide = 1  /**< 右角槽位（Qt RightSide=1）。 */
} XTabBarButtonPosition;
/* 过渡别名宏 XTABBAR_BUTTON_LEFTSIDE / XTABBAR_BUTTON_RIGHTSIDE 已删除；
 * XTabBar.c 的 5 处调用点已全部迁移为枚举项
 * XTabBarButtonPosition_LeftSide / _RightSide（值 0/1 不变）。 */

/** @brief 设置页签角按钮（对标 QTabBar::setTabButton(int,ButtonPosition,
 *         QWidget*)，qtabbar.cpp:2791-2815）。
 * @details [P1-38] Qt 名主入口（原 `XTabBar_setTabButtonAt` 让名后由本
 *          入口接管；旧名已随主线程终轮删除）。接管语义（Qt 同）：
 *          按钮 reparent 为本控件子控件并 show，同槽位旧按钮隐藏
 *          （不销毁，仍挂本控件父子链）；removeTab 移除页签时该页签的
 *          两槽位按钮经 deleteLater 延迟销毁。本控件销毁时按钮随父子链
 *          级联释放。[Qt 对齐 2026-12-10] 挂接/清除后**立即重排**
 *          （qtabbar.cpp:2812-2814 layoutTabs+refresh+update）：该页页签
 *          随按钮宽变宽/缩回（每非空槽 +4 padding 并加按钮宽，
 *          qtabbar.cpp:1583-1593），按钮以**自身尺寸**落位（右钮右缘
 *          对齐、左钮左缘对齐、垂直居中；tabsClosable 自动关闭钮保持
 *          14×14 档不变）。
 * @param self 目标控件；传入 NULL 或页签号越界时函数不执行任何操作。
 * @param index 页签号。
 * @param position 槽位（XTabBarButtonPosition_LeftSide/RightSide）。
 * @param button 按钮指针；可为 NULL（隐藏并清空该槽位）。
 * @return 无返回值。
 */
void XTabBar_setTabButton(XTabBar* self, int index,
                          XTabBarButtonPosition position,
                          XAbstractButton* button);
/** @brief 读取页签角按钮（对标 QTabBar::tabButton(int,ButtonPosition)）。
 * @details [P1-39] Qt 名主入口（原 `XTabBar_tabButtonAt` 让名后由本
 *          入口接管）。接管语义（Qt 同）：按钮 reparent 为本控件子控件
 *          并 show，同槽位旧按钮隐藏。
 * @param self 目标控件；NULL 或页签号越界返回 NULL。
 * @param index 页签号。
 * @param position 槽位（XTabBarButtonPosition_LeftSide/RightSide）。
 * @return 按钮借用指针；该槽位未设置时返回 NULL，不得释放。
 */
XAbstractButton* XTabBar_tabButton(const XTabBar* self, int index,
                                   XTabBarButtonPosition position);
/** @brief 设置页签右角按钮（RightSide 槽便捷版；语义同
 *         setTabButton(RightSide)，对标 Qt 关闭按钮默认槽位）。
 * @details [P1-38] 原 `XTabBar_setTabButton(index,button)` 双参便捷版
 *          让出 Qt 名后改名；RightSide 版按台账 §P2-3 保留（不删）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param button 按钮指针；可为 NULL（隐藏并清空该槽位）。
 * @return 无返回值。
 */
void XTabBar_setTabButtonRight(XTabBar* self, int index,
                               XAbstractButton* button);
/** @brief 读取页签右角按钮（RightSide 槽便捷版）。
 *  @details [P1-39] 原 `XTabBar_tabButton(index)` 单参便捷版让出 Qt 名
 *           后改名（tabsClosable 自动关闭按钮的公开读取口，保留）。
 *  @param self 目标控件。 @param index 页签号。 @return 借用指针。 */
XAbstractButton* XTabBar_tabButtonRight(const XTabBar* self, int index);
/** @brief 设置页签数据（XString 主版本；对标 setTabData）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param data 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabBar_setTabData(XTabBar* self, int index, const XString* data);
/** @brief 设置页签数据（UTF-8 兼容重载）。 */
void XTabBar_setTabData_2(XTabBar* self, int index, const char* data);
/** @brief 读取页签数据（内部借用 XString*；不得释放）。 */
const XString* XTabBar_tabData(const XTabBar* self, int index);
/** @brief 读取页签数据（UTF-8 借用）。 */
const char* XTabBar_tabData_2(const XTabBar* self, int index);
/** @brief 设置页签可见（对标 QTabBar::setTabVisible）。
 * @details 同值早退并重算尺寸提示（隐藏页签不参与 sizeHint 并集）。
 *          隐藏**当前页**时按 Qt 改选可见页（qtabbar.cpp:1149-1166 本机
 *          探针：tabs 0..3 当前 1 隐藏 1 ⇒ current=2；仅剩 0/1 时 ⇒ 0；
 *          全部隐藏时 Qt 不改选、也不发 currentChanged(-1)——探针 current
 *          仍为 0 且无信号，本实现同口径）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param visible true 显示。
 * @return 无返回值。
 */
void XTabBar_setTabVisible(XTabBar* self, int index, bool visible);
/** @brief 查询页签可见（对标 QTabBar::isTabVisible）。
 * @param self 目标控件。
 * @param index 页签号。
 * @return 可见返回 true；**越界返回 false**（qtabbar.cpp:1136-1140）。
 */
bool XTabBar_isTabVisible(const XTabBar* self, int index);
/** @brief 移动页签（对标 QTabBar::moveTab；发射 tabMoved(from,to)）。
 * @param self 目标控件。
 * @param from 源页签号。
 * @param to 目标页签号。
 * @return 无返回值。
 */
void XTabBar_moveTab(XTabBar* self, int from, int to);

/* ==================== protected 虚函数入口（对标 qtabbar.h:159-163） ====================
 * Qt 的 QTabBar 把下列函数声明为 protected virtual，子类重载后可定制页签
 * 尺寸并在插入/移除/重排时收到回调。C 侧以本类自有虚槽承载（不侵入
 * XWidget 虚表），子类在 class_init 里
 * `XVTABLE_OVERLOAD_DEFAULT(EXTabBar_TabSizeHint, ...)` 重载；需要基类口径
 * 时经 `_base` 入口直调（不经虚表，重载无递归）。 */

/** @brief 单个页签的首选尺寸（虚函数**调度入口**，对标
 *         QTabBar::tabSizeHint；《api命名风格》`*_base` 契约：只查虚表
 *         分派，业务在 `VXTabBar_tabSizeHint`（虚表默认槽）；子类槽内
 *         回落用 `XClass_Parent(XTabBar, EXTabBar_TabSizeHint, ...)`）。
 * @details 自然宽口径取自 Qt Fusion 实测比例：文字宽 + 左右留白
 *          （`XTABBAR_TAB_PADDING`），有图标加图标宽 + 间距，tabsClosable
 *          再加关闭按钮位；槽位按钮按 Qt 口径计入（每**非空**槽
 *          `+4 padding` 并加按钮自身几何宽，双侧累加；qtabbar.cpp:1583-1593
 *          ——自动关闭钮仍按既有 16px 固定档）；高取条高。
 * @param self 目标控件；NULL 返回 (0,0)。
 * @param index 页签号。
 * @return 首选尺寸（XSize）。
 */
XSize XTabBar_tabSizeHint_base(const XTabBar* self, int index);
/** @brief 单个页签的最小尺寸（虚函数**调度入口**，对标
 *         QTabBar::minimumTabSizeHint；`*_base` 契约同上；Qt 6.8 Fusion
 *         实测与 tabSizeHint 相等——空文本 24x29、带图标 53x29）。
 * @param self 目标控件；NULL 返回 (0,0)。
 * @param index 页签号。
 * @return 最小尺寸。
 */
XSize XTabBar_minimumTabSizeHint_base(const XTabBar* self, int index);
/** @brief 页签插入回调虚槽（对标 QTabBar::tabInserted；Qt 6.8 为
 *         protected virtual）。本族对外唯一入口（2026-11-14 契约收口）：
 *         `_base` 只做空/虚表守卫 + 一次查槽分派，缺省空操作在挂表的
 *         static VXTabBar_tabInserted；不再有无后缀同名公开入口，子类
 *         槽内回落基类口径用 XClass_Parent(XTabBar, EXTabBar_TabInserted,
 *         void(*)(XTabBar*, int))。
 * @param self 目标控件。
 * @param index 新页签索引。
 * @return 无返回值。
 */
void XTabBar_tabInserted_base(XTabBar* self, int index);
/** @brief 页签移除回调虚槽（对标 QTabBar::tabRemoved；契约同
 *         tabInserted；回落用 XClass_Parent(XTabBar, EXTabBar_TabRemoved,
 *         void(*)(XTabBar*, int))）。
 * @param self 目标控件。
 * @param index 被移除页签的原索引。
 * @return 无返回值。
 */
void XTabBar_tabRemoved_base(XTabBar* self, int index);
/** @brief 页签布局变化回调虚槽（对标 QTabBar::tabLayoutChange；契约同
 *         tabInserted；回落用 XClass_Parent(XTabBar,
 *         EXTabBar_TabLayoutChange, void(*)(XTabBar*))）。
 * @details 页签尺寸/顺序/可见集合/宽度变化导致重排时调用（Qt 在
 *          layoutTabs 后 dispatch）。
 * @param self 目标控件。
 * @return 无返回值。
 */
void XTabBar_tabLayoutChange_base(XTabBar* self);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABBAR_ON */

#endif /* XGUI_ON */

#endif /* XTABBAR_H */
