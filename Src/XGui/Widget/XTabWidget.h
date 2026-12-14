/**
 * @file       XTabWidget.h
 * @brief      XTabWidget 选项卡容器控件（对标 Qt 6.8 QTabWidget）。
 * @details    XTabBar（顶部页签）+ 页容器（每页一个 XWidget 子容器）
 *             的组合控件：addTab/insertTab **接管**页内容控件（reparent 到
 *             本容器的页容器，随容器析构；对标 Qt 「Ownership of page is
 *             passed on to the QTabWidget」，qtabwidget.cpp:429-430），
 *             页容器几何由本控件在 resize 时分配；removeTab 移除页签
 *             （页控件不销毁，但**仍以本容器为父并保持隐藏**——对标
 *             Qt 的「页仍挂在内部页栈上、只 hide」，随容器析构，
 *             qtabwidget.cpp:627-632 + qstackedlayout.cpp:231-252）。
 * @note       模块总开关 XTABWIDGET_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XTABWIDGET_H
#define XTABWIDGET_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#include "XTabBar.h"

#if XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XTabWidget)
/* [Qt 对齐 2026-11-11] 页增删虚槽（对标 QTabWidget::tabInserted/tabRemoved，
 * qtabwidget.h:128-129 的 protected virtual）。追加在父类槽之后。 */
XCLASS_DEFINE_ENUM(XTabWidget, TabInserted) = XCLASS_VTABLE_GET_SIZE(XWidget),
XCLASS_DEFINE_ENUM(XTabWidget, TabRemoved),
XCLASS_DEFINE_END(XTabWidget)

/** @brief XTabWidget 选项卡容器对象。 */
typedef struct XTabWidget
{
    XWidget m_base;                  /**< 基类成员；必须是第一个。 */
    XTabBar m_tabBar;                /**< 内嵌的缺省页签条（值成员；拥有）。 */
    XTabBar* m_tabBarActive;         /**< 当前生效的页签条：缺省指向
                                          m_tabBar；setTabBar 换入外部条后
                                          指向外部条（本容器接管所有权）。 */
    XWidget** m_pages;               /**< 页容器数组（每页 XWidget 拥有）。 */
    XWidget** m_clients;             /**< 用户内容控件（**接管**记录：addTab/
                                          insertTab 即 reparent 进页容器，随本
                                          容器析构；removeTab 后仍以本容器为
                                          父并隐藏，对标 Qt 页栈父关系）。 */
    XWidget* m_cornerWidgetLeft;     /**< 左上/左下角部件（登记表借用；setter
                                          reparent 为本控件子控件，按 Qt 语义
                                          随本控件析构删除，除非调用方另行
                                          reparent 接管——qtabwidget.cpp:582-584；
                                          对标 QTabWidgetPrivate::leftCornerWidget，
                                          两个「左」角共用同一槽位）。 */
    XWidget* m_cornerWidgetRight;    /**< 右上/右下角部件（同上登记借用、父子链
                                          级联释放；对标 rightCornerWidget，
                                          两个「右」角共用同一槽位）。 */
    /* [内存治理 2026-10-11] 短整型：页数/容量收 int16_t；currentIndex
       有 -1 哨兵（XTabWidget.c:326 无页时复位 -1），int16_t 保留符号。 */
    int16_t m_count;                 /**< 页数。 */
    int16_t m_capacity;              /**< 容量。 */
    int16_t m_currentIndex;          /**< 当前页（-1=无）。 */
    /* [内存治理 2026-10-11] 标志位字：2 个转发 bool + 页签位置码合并 1 字。 */
    uint32_t m_tabsClosable : 1;     /**< 可关闭（转发页签条）。 */
    uint32_t m_movable : 1;          /**< 可拖动（转发页签条）。 */
    uint32_t m_tabPosition : 3;      /**< 页签位置（North=0，其余保留字段）。 */
    uint32_t m_tabWidgetFlagsUnused : 27; /**< 保留位。 */
} XTabWidget;

/* ==================== 生命周期 ==================== */

XVtable* XTabWidget_class_init(void);
void XTabWidget_init(XTabWidget* self, XWidget* parent, XWidgetFlags flags);
#define XTabWidget_create(parent, flags) XTabWidget_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XTabWidget* XTabWidget_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* ==================== API（对标 QTabWidget public API 子集） ==================== */

/** @brief 追加页签（XString 主版本；对标 QTabWidget::addTab）。
 * @param self 目标控件指针。
 * @param page 页控件（**接管**：调用即 reparent 进本容器的页容器，随容器
 *        析构；对标 Qt「Ownership of page is passed on to the QTabWidget」，
 *        qtabwidget.cpp:429-430）；不能为 NULL。
 * @param label 借用 XString*；不能为 NULL。
 * @return 新页签索引；参数无效时返回 -1。
 */
int XTabWidget_addTab(XTabWidget* self, XWidget* page, const XString* label);
/** @brief 追加页签（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param page 页控件（**接管**：调用即 reparent 进本容器的页容器，随容器
 *        析构；对标 Qt「Ownership of page is passed on to the QTabWidget」，
 *        qtabwidget.cpp:429-430）；不能为 NULL。
 * @param label UTF-8 文本；不能为 NULL。
 * @return 新页签索引；参数无效时返回 -1。
 */
int XTabWidget_addTab_2(XTabWidget* self, XWidget* page, const char* label);
/** @brief 插入页签（XString 主版本；对标 QTabWidget::insertTab）。
 * @param self 目标控件指针。
 * @param index 索引（0 起；负数/越界一律追加到末尾，对标
 *        QStackedLayout::insertWidget）。
 * @param page 页控件（**接管**：调用即 reparent 进本容器的页容器，随容器
 *        析构；对标 Qt「Ownership of page is passed on to the QTabWidget」，
 *        qtabwidget.cpp:429-430）；不能为 NULL。
 * @param label 借用 XString*；不能为 NULL。
 * @return 插入位置索引；参数无效时返回 -1。
 */
int XTabWidget_insertTab(XTabWidget* self, int index, XWidget* page,
                         const XString* label);
/** @brief 插入页签（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起；负数/越界一律追加到末尾，对标 Qt）。
 * @param page 页控件（**接管**：调用即 reparent 进本容器的页容器，随容器
 *        析构；对标 Qt「Ownership of page is passed on to the QTabWidget」，
 *        qtabwidget.cpp:429-430）；不能为 NULL。
 * @param label UTF-8 文本；不能为 NULL。
 * @return 插入位置索引；参数无效时返回 -1。
 */
int XTabWidget_insertTab_2(XTabWidget* self, int index, XWidget* page,
                           const char* label);
/** @brief 移除一个页签（对标 QTabWidget::removeTab）。
 * @details **页控件本身不被删除**，且**仍以本容器为父、只被隐藏**——
 *          Qt 的 removeTab → QStackedLayout::takeAt 只 `hide()`、不动父
 *          关系（qtabwidget.cpp:627-632 + qstackedlayout.cpp:231-252）；
 *          本库把页 reparent 到容器本体（Qt「页栈的父」的等价层级），
 *          因此页仍随容器析构。调用方若要在容器存续期间继续使用该页，
 *          须自行 reparent 出去再 show。
 * @param self 目标控件；NULL 或索引越界无操作。
 * @param index 页签索引（0 起）。
 * @return 无返回值。
 */
void XTabWidget_removeTab(XTabWidget* self, int index);
int XTabWidget_count(const XTabWidget* self);
int XTabWidget_currentIndex(const XTabWidget* self);
void XTabWidget_setCurrentIndex(XTabWidget* self, int index);
XWidget* XTabWidget_currentWidget(const XTabWidget* self);
XWidget* XTabWidget_widget(const XTabWidget* self, int index);
int XTabWidget_indexOf(const XTabWidget* self, const XWidget* page);
/** @brief 读取页签文本（返回新建 XString*，调用方负责 delete_base；对标 QTabWidget::tabText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 新建 XString*；参数无效时返回 NULL。
 */
XString* XTabWidget_tabText(const XTabWidget* self, int index);
/** @brief 读取页签文本（UTF-8 借用；对标 QTabWidget::tabText）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @return 内部 UTF-8 借用指针；参数无效时返回空串，不得释放或修改。
 */
const char* XTabWidget_tabText_2(const XTabWidget* self, int index);
/** @brief 设置页签文本（XString 主版本；对标 QTabWidget::setTabText）。
 * @details 转发页签条后 `setUpLayout()`（qtabwidget.cpp:461-466），刷新
 *          容器首选尺寸并 `updateGeometry()`（:816-818）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param text 借用 XString*；不能为 NULL。
 * @return 无返回值。
 */
void XTabWidget_setTabText(XTabWidget* self, int index, const XString* text);
/** @brief 设置页签文本（UTF-8 兼容重载，转发主版本）。
 * @param self 目标控件指针。
 * @param index 索引（0 起）。
 * @param text UTF-8 文本；不能为 NULL。
 * @return 无返回值。
 */
void XTabWidget_setTabText_2(XTabWidget* self, int index, const char* text);
bool XTabWidget_isTabEnabled(const XTabWidget* self, int index);
void XTabWidget_setTabEnabled(XTabWidget* self, int index, bool enabled);
XTabBar* XTabWidget_tabBar(const XTabWidget* self);
/** @brief 替换内嵌页签条（对标 QTabWidget::setTabBar，qtabwidget.h:135 的
 *         protected virtual）。
 * @details Qt 口径（qtabwidget.cpp:711-739）：
 *          - 新条 reparent 到本控件并 show；旧条被销毁（Qt `delete
 *            d->tabs`），旧条上的页签随之消失；
 *          - 焦点代理指向新条（`setFocusProxy(d->tabs)`）；
 *          - 「must be called before any tabs have been added, or the
 *            behavior is undefined」——本实现在已有页签时**拒绝替换**
 *            （返回 -1），避免出现 Qt 的未定义中间态；
 *          - 内嵌缺省条是值成员不可删，被替换时只隐藏；其残留信号连接由
 *            「发送者必须是当前生效条」的转发闸拦掉。
 * @param self 目标选项卡容器；NULL 返回 -1。
 * @param tb 新页签条（调用即接管；NULL 返回 -1，对标 Qt Q_ASSERT(tb)）。
 * @return 0=已替换；-1=参数无效或已有页签。
 */
int XTabWidget_setTabBar(XTabWidget* self, XTabBar* tb);
/** @brief 设置当前页控件（对标 QTabWidget::setCurrentWidget）。
 * @param self 目标控件。
 * @param page 页控件借用指针（**必须已是本容器的页**：按 indexOf 查找后
 *        切当前页，不在页集合中则无操作；不做 reparent、不转移所有权）。
 * @return 无返回值。
 */
void XTabWidget_setCurrentWidget(XTabWidget* self, XWidget* page);
/** @brief 设置当前页的内容控件（对标 setWidget 系列替换语义）。
 * @details 当前页已有内容时：旧控件经 XWidget_setParent(NULL) 摘除
 *          父链转独立顶层（不销毁，所有权转移调用方，Qt setWidget
 *          家族同语义），随后装入新控件（reparent 到当前页容器）并
 *          重排布局、同步显隐。widget 与现有内容同指针时幂等忽略；
 *          传 NULL 等价清空当前页内容。新控件若已登记在其它页
 *          （indexOf 命中），仅解除该页登记——控件实体随
 *          reparent 归入当前页，原页转为无内容。尚无任何页时不动作
 *          （建页须页签文本，走 addTab/insertTab）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param widget 新内容控件（**接管**：reparent 进当前页容器，随容器析构）；
 *        可为 NULL（清空当前页，原内容摘父链归还调用方）。
 * @return 无返回值。
 */
void XTabWidget_setWidget(XTabWidget* self, XWidget* widget);
/** @brief 设置页签图标路径（XString 主版本；嵌入式路径表达）。
 * @details 转发后**无条件** `setUpLayout()`（qtabwidget.cpp:481-486）：
 *          即使页签条侧只是 simpleIconChange 重画，容器首选尺寸也按 Qt
 *          刷新并 `updateGeometry()`（:816-818）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param path 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabWidget_setTabIcon(XTabWidget* self, int index, const XString* path);
/** @brief 设置页签图标路径（UTF-8 兼容重载）。 */
void XTabWidget_setTabIcon_2(XTabWidget* self, int index, const char* path);
/** @brief 读取页签图标路径（内部借用 XString*；不得释放）。 */
const XString* XTabWidget_tabIcon(const XTabWidget* self, int index);
/** @brief 读取页签图标路径（UTF-8 借用）。 */
const char* XTabWidget_tabIcon_2(const XTabWidget* self, int index);
/** @brief 设置页签提示（XString 主版本；对标 setTabToolTip）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param tip 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabWidget_setTabToolTip(XTabWidget* self, int index,
                              const XString* tip);
/** @brief 设置页签提示（UTF-8 兼容重载）。 */
void XTabWidget_setTabToolTip_2(XTabWidget* self, int index,
                                const char* tip);
/** @brief 设置页签帮助文本（XString 主版本；对标 setTabWhatsThis）。
 * @param self 目标控件。
 * @param index 页签号。
 * @param text 借用 XString*；可为 NULL（清除）。
 * @return 无返回值。
 */
void XTabWidget_setTabWhatsThis(XTabWidget* self, int index,
                                const XString* text);
/** @brief 设置页签帮助文本（UTF-8 兼容重载）。 */
void XTabWidget_setTabWhatsThis_2(XTabWidget* self, int index,
                                  const char* text);
/** @brief 设置页签可见（对标 setTabVisible）。
 * @details Qt 6.8 语义（qtabwidget.cpp:553-568）：隐藏时显式隐藏对应页
 *          widget（全部隐藏后无可见页）；从全隐藏态复显任一页签时走
 *          setCurrentIndex 改选并显页。
 * @param self 目标控件。
 * @param index 页签号。
 * @param visible true 显示。
 * @return 无返回值。
 */
void XTabWidget_setTabVisible(XTabWidget* self, int index, bool visible);
/** @brief 查询页签可见。 @param self 目标控件。 @param index 页签号。 @return 可见返回 true。 */
bool XTabWidget_isTabVisible(const XTabWidget* self, int index);
/** @brief 设置页签条自动隐藏（对标 setTabBarAutoHide）。
 * @param self 目标控件。
 * @param enable true 自动隐藏。
 * @return 无返回值。
 */
void XTabWidget_setTabBarAutoHide(XTabWidget* self, bool enable);
/** @brief 查询页签条自动隐藏。 @param self 目标控件。 @return 自动隐藏返回 true。 */
bool XTabWidget_tabBarAutoHide(const XTabWidget* self);
int XTabWidget_tabPosition(const XTabWidget* self);
/** @brief 设置页签位置（对标 QTabWidget::setTabPosition；0 北/1 南/2 西/3 东）。
 * @details [P0-01] setter 立即把「页签条形状家族 × 位置」映射成页签条
 *          形状并重排（对标 QTabWidgetPrivate::updateTabBarPosition，
 *          qtabwidget.cpp:960-982）：West/East 落到 RoundedWest/East 等
 *          四形状 ⇒ XTabBar 竖排布局/命中/文本旋转 + 竖条几何
 *          （厚=barHeightHint、高=容器全高）。家族位（Rounded/
 *          Triangular）跟随页签条当前形状（本容器无独立形状档属性）。
 * @param self 目标控件。
 * @param position 位置码（0..3，越界忽略）。
 * @return 无返回值。
 */
void XTabWidget_setTabPosition(XTabWidget* self, int position);
bool XTabWidget_tabsClosable(const XTabWidget* self);
void XTabWidget_setTabsClosable(XTabWidget* self, bool closable);
bool XTabWidget_isMovable(const XTabWidget* self);
void XTabWidget_setMovable(XTabWidget* self, bool movable);
/** @brief 移除全部页签（对标 QTabWidget::clear）。
 * @details 等价于循环 removeTab（Qt 同：qtabwidget.cpp:1403-1413
 *          只摘页不删页）：内部页容器延迟销毁；页内容控件**不销毁**，
 *          仍以本容器为父并保持隐藏（Qt：页留在内部页栈上、只 hide
 *          ⇒ 随容器析构）。调用方若要在容器存续期间继续使用某页，
 *          须自行把它 reparent 出去（例如 XWidget_setParent(page, NULL, 0)）
 *          再 show。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @return 无返回值。
 */
void XTabWidget_clear(XTabWidget* self);
/** @brief 设置文档模式（对标 QTabWidget::setDocumentMode）。
 * @details Qt 的 setter 是**四联动**（qtabwidget.cpp:1367-1374）：
 *          页签条 documentMode=enable、expanding=!enable（文档模式按
 *          自然宽平铺）、**drawBase=enable**（文档模式画基底横条；
 *          注意方向，原文是 `setDrawBase(enabled)`）、setUpLayout 重排。
 *          本实现逐条照做；内嵌条在 init 里按 Qt 构造期口径
 *          `tabBar->setDrawBase(false)`（qtabwidget.cpp:203）初始化。
 * @note    [2026-11-18 Qt 6.8 对齐 + 复核修订] 容器边框已落地：XTabWidget
 *          的 EXWidget_PaintEvent 槽在 `documentMode==false` 时画
 *          PE_FrameTabWidget（XCommonStyle：调色板 Mid 描边 + Window
 *          填充，厚度 = PM_DefaultFrameWidth），`documentMode==true` 时
 *          不画容器边框、只为可见角部件补 PE_FrameTabBarBase 基底线
 *          （QTabWidget::paintEvent，qtabwidget.cpp:1254-1280）；页签条侧
 *          的 HasFrame 接地位由 XTabBar 按「父控件是 XTabWidget」置位
 *          （qtabbar.cpp:183-186）。页容器**客户区**在普通模式按边框厚度
 *          内缩，页内容绘制被父内容区裁剪 ⇒ 不透明页不会盖住边框；
 *          documentMode 时按 Qt 的 `lineWidth=0`（qtabwidget.cpp:244-248）
 *          把客户区 margins 归零；页容器自身几何不随 documentMode 改变
 *          （验收口径②）。
 *          仍存差异（已登记）：页签条未与容器边框做 PM_TabBarBaseOverlap
 *          重叠（qcommonstyle.cpp:2800-2830）。
 * @param self 目标控件。
 * @param enable true 进入文档模式。
 * @return 无返回值。
 */
void XTabWidget_setDocumentMode(XTabWidget* self, bool enable);
/** @brief 查询文档模式（对标 QTabWidget::documentMode；转发页签条）。 */
bool XTabWidget_documentMode(const XTabWidget* self);
/** @brief 设置省略模式（对标 QTabWidget::setElideMode；转发页签条）。 */
void XTabWidget_setElideMode(XTabWidget* self, int mode);
/** @brief 查询省略模式（对标 QTabWidget::elideMode；转发页签条）。 */
int XTabWidget_elideMode(const XTabWidget* self);
/** @brief 设置页签形状（对标 QTabWidget::setTabShape；0=圆角/非 0=三角）。
 * @details [P0-34] 形状值随绘制消费：无样式回退按形状
 *          画圆角矩形/梯形轮廓；样式分支由 XCommonStyle 的
 *          CE_TabBarTabShape 按 Rounded/Triangular × N/S/W/E 八值绘制
 *          （选项升级为派生 XStyleOptionTab 并下发 m_shape，2026-11-18
 *          交付）。Qt 的 QTabWidget::tabShape 只有 Rounded/Triangular
 *          两档（qtabwidget.h:76-85）。
 * @note    本入口只取**家族位**（0..3→Rounded、4..7→Triangular；8 值码
 *          仍接受、越界忽略），随后按「家族位 × tabPosition」合成页签条
 *          形状——对标 QTabWidget::setTabShape（qtabwidget.cpp:1074-1081）
 *          存 d->shape 后 updateTabBarPosition（:960-982）的真路径，
 *          `XTabWidget_tabShape` 亦只回读家族位（0/1），与 Qt 的
 *          `tabShape()` 只返回 d->shape（:1068-1072）一致——位置分量
 *          不会泄漏进 getter。
 *          **方向分量归 setTabPosition**：West/East 是「位置」不是
 *          「形状」（Qt 的 QTabWidget::TabShape 无 East/West），传 2/3/6/7
 *          只取家族位、方向一律由 position 决定；位置 setter 亦按「家族位
 *          × 位置」重算形状。
 * @param self 目标控件。
 * @param shape 形状码（对标 Qt::TabShape 0..7；越界值忽略）。
 * @return 无返回值。
 */
void XTabWidget_setTabShape(XTabWidget* self, int shape);
/** @brief 查询页签形状（对标 QTabWidget::tabShape；回读家族位 0=Rounded / 1=Triangular）。 */
int XTabWidget_tabShape(const XTabWidget* self);
/** @brief 设置滚动按钮（对标 QTabWidget::setUsesScrollButtons；转发页签条）。 */
void XTabWidget_setUsesScrollButtons(XTabWidget* self, bool enable);
/** @brief 查询滚动按钮（对标 QTabWidget::usesScrollButtons；转发页签条）。 */
bool XTabWidget_usesScrollButtons(const XTabWidget* self);
/** @brief 设置页签图标尺寸（方边便捷重载，对标 QTabWidget::setIconSize；
 *         转发页签条的 XTabBar_setIconSize，宽=高）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param size 方边像素值；0=默认 16，<0 忽略。
 */
void XTabWidget_setIconSize(XTabWidget* self, int size);
/** @brief 设置页签图标尺寸（二维重载，对标
 *         QTabWidget::setIconSize(const QSize&)；转发页签条）。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param size 图标尺寸（宽高可不同）；任一轴 <0 忽略，0 表示该轴取默认 16。
 */
void XTabWidget_setIconSize_2(XTabWidget* self, XSize size);
/** @brief 查询页签图标尺寸的宽（对标 QTabWidget::iconSize；转发页签条）。
 * @note Qt 只有 QSize 版；二维尺寸用 XTabWidget_iconSize_2 读取。
 * @param self 目标控件；传入 NULL 时返回 0（旧口径）。
 * @return 图标宽像素值。
 */
int XTabWidget_iconSize(const XTabWidget* self);
/** @brief 查询页签图标尺寸（二维重载，对标 QTabWidget::iconSize 的 QSize；
 *         转发页签条）。
 * @param self 目标控件；传入 NULL 时返回 (0,0)（与旧单值入口的 NULL 口径一致）。
 * @return (width,height)。
 */
XSize XTabWidget_iconSize_2(const XTabWidget* self);
/** @brief 查询页签提示（对标 QTabWidget::tabToolTip；转发页签条）。
 * @param self 目标控件；传入 NULL 或页签号无效时返回 NULL。
 * @param index 页签号。
 * @return 借用内部 XString 指针；禁止释放或修改。
 */
const XString* XTabWidget_tabToolTip(const XTabWidget* self, int index);
/** @brief 查询页签帮助文本（对标 QTabWidget::tabWhatsThis；转发页签条）。
 * @details 帮助文本与提示是**两套独立存储**（XTabBar 的 m_tabWhatsThis /
 *          m_tabToolTips，对标 qtabwidget.cpp:1182-1226 的 setTabWhatsThis
 *          与 setTabToolTip 互不影响）。
 * @param self 目标控件；传入 NULL 或页签号无效时返回 NULL。
 * @param index 页签号。
 * @return 借用内部 XString 指针；禁止释放或修改。
 */
const XString* XTabWidget_tabWhatsThis(const XTabWidget* self, int index);

/** @brief 角部件枚举码（对标 Qt::Corner）。
 * @details 0=TopLeftCorner（左上），1=TopRightCorner（右上），
 *          2=BottomLeftCorner（左下），3=BottomRightCorner（右下）。
 *          取值与 Qt::Corner 逐位一致，且 Qt 只用「是否含 TopRightCorner
 *          位」二选一：TopLeft 与 BottomLeft 共用左槽、TopRight 与
 *          BottomRight 共用右槽（qtabwidget.cpp:592-625，本机 Qt 6.8
 *          实测一致）。
 */
#define XTABWIDGET_CORNER_TOPLEFT     0
#define XTABWIDGET_CORNER_TOPRIGHT    1
#define XTABWIDGET_CORNER_BOTTOMLEFT  2
#define XTABWIDGET_CORNER_BOTTOMRIGHT 3

/** @brief 读取指定角的角部件（对标 QTabWidget::cornerWidget；借用指针）。
 * @details 四角落两个槽位：含 TopRightCorner 位取右槽，否则取左槽
 *          （TopLeft 与 BottomLeft 返回同一控件），同 Qt。
 * @param self 目标控件；传入 NULL 时返回 NULL。
 * @param corner 角部件枚举码（0..3，对标 Qt::Corner；越界返回 NULL）。
 * @return 角部件借用指针；该角未设置时返回 NULL，不得释放。
 */
XWidget* XTabWidget_cornerWidget(const XTabWidget* self, int corner);
/** @brief 设置指定角的角部件（对标 QTabWidget::setCornerWidget）。
 * @details 角部件 reparent 为本控件子控件：按 Qt 文档「All widgets set here
 *          will be deleted by the tab widget when it is destroyed unless you
 *          separately reparent the widget」（qtabwidget.cpp:582-584）——登记表
 *          是借用记录，但本体经父子链随本控件析构级联释放，调用方要保留须在
 *          设置其它角/NULL 后另行 reparent 接管；不再是旧文案「生命期归调用
 *          方管理」。同槽旧部件只 hide 不销毁（Qt 同语义）；widget 传 NULL
 *          等价于清除该角。
 * @note    槽位按 Qt 二选一：含 TopRightCorner 位落右槽，否则落左槽
 *          （故 setCornerWidget(w, BottomLeftCorner) 会替换掉原先的
 *          TopLeft 部件——Qt 本机实测同）。内部几何：左右槽都放在页签条
 *          行内（左贴左缘、右贴右缘，高度截到页签条高），South 时随条
 *          行沉底。
 * @param self 目标控件；传入 NULL 时函数不执行任何操作。
 * @param widget 角部件借用指针；可为 NULL（清除该角）。
 * @param corner 角部件枚举码（0..3，对标 Qt::Corner；越界忽略）。
 * @return 无返回值。
 */
void XTabWidget_setCornerWidget(XTabWidget* self, XWidget* widget, int corner);

/* ==================== 信号（转发页签条） ==================== */

void* XTabWidget_currentChanged_signal(XTabWidget* self, int index);
/** @brief tabCloseRequested(int) 信号地址（对标 QTabWidget::
 *         tabCloseRequested；载荷：页签索引）。
 * @details 发射点为“tabsClosable 且点击页签关闭按钮”——发射路径在
 *          XTabBar 侧（QTabBar::tabCloseRequested 对标位；每页真实
 *          CloseButton 子控件，XTabBar_setTabsClosable(true) 即创建），
 *          本控件经 init 中的 connect_2 转发真发射，订阅者直接可用。
 * @param self 目标选项卡容器指针；可为 NULL。
 * @return 不透明的 tabCloseRequested 信号标识；返回值不指向可释放
 *         对象，也不得解引用。
 */
void* XTabWidget_tabCloseRequested_signal(XTabWidget* self);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XTABBAR_ON && XTABWIDGET_ON */
#ifdef __cplusplus
}
#endif

/* ==================== 信号 ==================== */

/**
 * @brief      tabBarClicked(int) 信号地址（对标 QTabWidget::
 *             tabBarClicked）。
 * @details    页签条上左键单击某页签时由 XTabBar 点击事件转发真发射；
 *             self 非 NULL 且有已连接槽时经 XObject_emitSignal 同步
 *             通知，否则只返回信号标识。
 * @param      self 目标选项卡容器指针；可为 NULL。
 * @return     不透明的 tabBarClicked 信号标识；返回值不指向可释放
 *             对象，也不得解引用。
 */
void* XTabWidget_tabBarClicked_signal(XTabWidget* self);

/**
 * @brief      tabBarDoubleClicked(int) 信号地址（对标 QTabWidget::
 *             tabBarDoubleClicked）。
 * @details    页签条上双击某页签时由 XTabBar 双击事件转发真发射；
 *             self 非 NULL 且有已连接槽时经 XObject_emitSignal 同步
 *             通知，否则只返回信号标识。
 * @param      self 目标选项卡容器指针；可为 NULL。
 * @return     不透明的 tabBarDoubleClicked 信号标识；返回值不指向
 *             可释放对象，也不得解引用。
 */
void* XTabWidget_tabBarDoubleClicked_signal(XTabWidget* self);

/* ==================== 保护虚槽（对标 Qt protected virtual） ==================== */

/* 页插入/页移除钩子（对标 QTabWidget::tabInserted/tabRemoved，
 * qtabwidget.h:128-129）是 Qt 的 protected virtual：本库不设公开入口，
 * 唯一入口 XTabWidget_tabInserted_base / XTabWidget_tabRemoved_base
 * 声明在 XTabWidget_Protected.h（2026-11-14 契约收口：_base 只做
 * 守卫 + 一次查槽分派，缺省空操作在挂表的 static VXTabWidget_*）。 */

#endif /* XGUI_ON */

#endif /* XTABWIDGET_H */
