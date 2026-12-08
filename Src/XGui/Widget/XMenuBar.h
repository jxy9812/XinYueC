/**
 * @file       XMenuBar.h
 * @brief      XMenuBar 菜单栏控件（对标 Qt 6.8 QMenuBar 全部公共 API）。
 * @details    功能范围：
 *             - addMenu(XMenu*)/addMenu(title)：注册菜单并创建关联动作
 *               （动作文本=菜单标题；动作触发时弹出对应菜单）；
 *             - addSeparator/insertSeparator/insertMenu/clear；
 *             - addAction(text)/addAction_2(utf8)/insertAction/removeAction：
 *               便捷动作族（对标 QMenuBar::addAction/insertAction/
 *               removeAction）；普通动作触发时转发菜单栏 triggered(action)
 *               （对标 qmenubar.cpp:1239-1242 对每个 ActionAdded 的连接）；
 *             - Alt 助记键：动作文本里的 `&X` 登记为窗口级快捷键
 *               （XKeySequence_mnemonic + XWidget_grabShortcut，对标
 *               QMenuBarPrivate::updateGeometries 的 grabShortcut 段，
 *               qmenubar.cpp:167-179），命中后激活/弹出对应条目
 *               （对标 qmenubar.cpp:1389-1398、1670-1691）；
 *             - activeAction/setActiveAction、setDefaultUp/isDefaultUp；
 *             - 信号 triggered(action)/hovered(action)（转发出组内动作）；
 *             - 绘制：横排菜单标题文本（简化实现，无快捷键下划线）；
 *             - cornerWidget/left/right 角落控件（P3-25 接管：换父+贴角
 *               排版+sizeHint 让位，不再是仅存储的占位）。
 *             菜单栏不拥有通过 addMenu(XMenu*) 加入的外部菜单
 *             （菜单归调用方，与 Qt `QMenuBar::addMenu(QMenu*)` 文档
 *             「does not take ownership」一致）；addMenu(title) 以菜单栏
 *             为父创建菜单（对标 `new QMenu(title, this)`，菜单栏持有）。
 * @note       动作所有权（对标 Qt 父子所有权语义）：由 addMenu/
 *             addSeparator/addAction/addAction_2/insertMenu/
 *             insertSeparator 创建的动作归菜单栏所有并随析构销毁——
 *             自建动作创建时即挂菜单栏为 QObject 父（对标 Qt 内部
 *             `new QAction(this)`），随菜单栏析构经子对象级联回收
 *             （P0-37，2026-11-11）；
 *             addMenu(XMenu*) 复用的 `menu->menuAction()` 归**菜单**所有，
 *             菜单栏仅借用登记（动作销毁经 destroyed 槽自动摘除）；
 *             insertAction 注入的外部动作同样仅为借用。removeAction/clear
 *             仅把动作从菜单栏摘除、**不释放对象**（对标 Qt：clear 只逐条
 *             removeAction），所有权归还调用方，由调用方负责释放（若该
 *             动作仍以菜单栏为父，须先释放或在父级联前显式接管）。
 *             逐项创建归属由 m_actionOwned 平行标记记录。
 * @note       模块总开关 XMENUBAR_ON 定义于 XGuiConfig.h；=0 时裁剪
 *             全部公共 API。依赖 XWIDGET_ON、XMENU_ON、XACTION_ON。
 * @author     XinYueC 团队
 */
#ifndef XMENUBAR_H
#define XMENUBAR_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#if XMENU_ON
#include "XMenu.h"
#include "XPlatformMenu.h"
#include "XPlatformMenuBar.h"
#endif

#if XWIDGET_ON && XMENU_ON && XMENUBAR_ON

XCLASS_DEFINE_BEGING(XMenuBar)
XCLASS_DEFINE_EXTEND_END(XMenuBar, XWidget)

/**
 * @brief      XMenuBar 控件对象；m_base 必须是第一个成员。
 */
typedef struct XMenuBar
{
    XWidget m_base;         /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XVector* m_actions;     /**< 菜单栏动作数组（XAction*）；逐项所有权由
                                 m_actionOwned 标记（addAction 系创建的为
                                 拥有，insertAction 注入的为借用）。 */
    XVector* m_menus;       /**< 与动作顺序关联的菜单（XMenu*，借用）。 */
    XVector* m_bridges;     /**< 与动作顺序关联的弹出桥（XMBBridge*，
                                 拥有；addMenu/insertMenu 创建，菜单栏作为
                                 QObject 父持有）。 */
    XVector* m_actionOwned; /**< 与 m_actions 平行的创建归属标记（bool）：
                                 true=菜单栏创建并拥有（以菜单栏为父，随析构
                                 级联回收），false=借用（insertAction 注入
                                 或 addMenu 复用的 menuAction，摘表即归还）。
                                 [P0-37 后] 生命周期走父子链，本表仅作归属
                                 登记，不再决定是否 XClassDelete。 */
    XAction* m_activeAction;/**< 当前激活动作（借用）。 */
    XWidget* m_cornerWidgetL; /**< 左上角控件（对标 cornerWidget(TopLeft)；
                                   [P3-25] 菜单栏接管：换父+贴角排版+让位。 */
    XWidget* m_cornerWidgetR; /**< 右上角控件（对标 cornerWidget(TopRight)；
                                   [P3-25] 同上。 */
    XVector* m_mnemonicIds; /**< 与 m_actions 平行的 Alt 助记键登记 id 表
                                 （`XWidget_grabShortcut` 返回值，int；0=文本
                                 无 & 助记键）。对标 QMenuBarPrivate::
                                 shortcutIndexMap（qmenubar.cpp:167-179）。 */
    XPlatformMenuBar* m_platformMenuBar; /**< 平台菜单栏后端（对标
                                 QMenuBarPrivate::platformMenuBar，XObject 派生）；
                                 缺省 NULL（X 平台无原生菜单栏主题），经
                                 XMenuBar_ensurePlatformMenuBar 惰性创建，
                                 由本菜单栏拥有；增删菜单时真同步。 */
    /* ---- 4 字节组 ---- */
    XSize m_cachedHint;     /**< 尺寸提示缓存。 */
    /* ---- 位域组（1 个布尔占 1 字节；[P3-27] m_nativeMenuBar 已删） ---- */
    uint8_t m_defaultUp : 1; /**< 弹出菜单默认向上（默认 false）。 */
} XMenuBar;

/** @brief 菜单栏角落位置（对标 Qt::Corner，数值一致）。 */
typedef enum XMenuBarCorner
{
    XMenuBarCorner_TopLeft = 0x1,      /**< 左上角。 */
    XMenuBarCorner_TopRight = 0x2,     /**< 右上角。 */
    XMenuBarCorner_BottomLeft = 0x3,   /**< 左下角。 */
    XMenuBarCorner_BottomRight = 0x4   /**< 右下角。 */
} XMenuBarCorner;

/* ==================== 生命周期 ==================== */

XVtable* XMenuBar_class_init(void);
void XMenuBar_init(XMenuBar* self, XWidget* parent, XWidgetFlags flags);
#define XMenuBar_create(parent, flags) XMenuBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XMenuBar* XMenuBar_create_ex(XMemoryType memory, XWidget* parent,
                             XWidgetFlags flags);

/* ==================== 菜单管理（对标 QMenuBar public API） ==================== */

/** @brief 注册菜单并加入其 `menuAction()`（对标
 *         `QMenuBar::addMenu(QMenu*)`：`addAction(menu->menuAction())`，
 *         菜单栏**不**取得菜单所有权）。返回该 menuAction（归菜单所有，
 *         可用来隐藏对应菜单）。 */
XAction* XMenuBar_addMenu(XMenuBar* self, XMenu* menu);
/** @brief 以标题创建空菜单并注册（对标 `addMenu(const QString&)`：
 *         `new QMenu(title, this)`，返回的菜单归**菜单栏**所有并随其
 *         析构级联释放）。 */
XMenu* XMenuBar_addMenu_2(XMenuBar* self, const char* utf8Title);
/** @brief 追加分隔条动作（对标 addSeparator）。 */
XAction* XMenuBar_addSeparator(XMenuBar* self);
/**
 * @brief      以文本创建动作并追加（对标 QMenuBar::addAction(const QString&)）。
 * @details    Qt 6.8 中 QMenuBar 重载了 QWidget::addAction：创建带文本的
 *             新动作、加入菜单栏并返回该动作；XGui 中动作归菜单栏所有，
 *             该动作不关联子菜单（m_menus 不含对应项，与 addSeparator
 *             同一约定）。
 *             动作触发时转发菜单栏 triggered(action)（对标 qmenubar.cpp:
 *             1239-1242 的 ActionAdded 连接 + :496-502 sender() 发射）；
 *             文本里的 `&X` 登记为 Alt 助记键（见文件头）。
 * @param      self 目标菜单栏。
 * @param      text 动作文本；可为 NULL（空文本）。
 * @return     新建动作借用指针（归菜单栏所有）；失败返回 NULL。
 */
XAction* XMenuBar_addAction(XMenuBar* self, const XString* text);
/**
 * @brief      以 UTF-8 文本创建动作并追加（对标 addAction 的字符串重载）。
 * @details    triggered 转发与 Alt 助记键口径同 XMenuBar_addAction。
 * @param      self 目标菜单栏。
 * @param      utf8Text UTF-8 动作文本；可为 NULL（空文本）。
 * @return     新建动作借用指针（归菜单栏所有）；失败返回 NULL。
 */
XAction* XMenuBar_addAction_2(XMenuBar* self, const char* utf8Text);
/** @brief 在 before 动作之前插入菜单（对标 insertMenu；before 为 NULL
 *         时等价追加）。 */
XAction* XMenuBar_insertMenu(XMenuBar* self, XAction* before, XMenu* menu);
/** @brief 在 before 动作之前插入分隔条（对标 insertSeparator）。 */
XAction* XMenuBar_insertSeparator(XMenuBar* self, XAction* before);
/**
 * @brief      在 before 动作之前插入既有动作（对标 QMenuBar::insertAction，
 *             即 QWidget::insertAction）。
 * @details    借用语义：菜单栏仅保存动作指针，不取得所有权（与 Qt 一致，
 *             除非动作以菜单栏为父对象，否则由调用方负责释放）；本函数
 *             创建的挂接关系随 removeAction 摘除。若 action 已在菜单栏中，
 *             先摘除再插入（移动语义，对标 Qt 的 contains+removeAction）。
 *             before 为 NULL 或不在菜单栏中时等价于追加到末尾。不关联
 *             子菜单（m_menus 不新增对应项）。
 * @param      self 目标菜单栏。
 * @param      before 参照动作借用指针；可为 NULL（等价追加）。
 * @param      action 待插入的动作借用指针；不可为 NULL。
 * @return     返回 action 本身便于链式使用；参数无效返回 NULL。
 */
XAction* XMenuBar_insertAction(XMenuBar* self, XAction* before,
                               XAction* action);
/**
 * @brief      从菜单栏摘除动作但不释放（对标 QMenuBar::removeAction，即
 *             QWidget::removeAction）。
 * @details    仅解除菜单栏对该动作的持有关系（从 m_actions/m_menus/
 *             m_actionOwned 同步移除，若为当前激活动作则一并清空），
 *             不调用任何释放接口；所有权归还调用方：
 *             - addAction/addMenu 等创建的动作：移除后归调用方负责
 *               （此后菜单栏不再销毁它，也不再弹出其关联菜单）；
 *             - insertAction 注入的动作：移除即恢复原有借用关系。
 *             action 不在菜单栏中时为无操作。
 * @param      self 目标菜单栏。
 * @param      action 待摘除的动作；可为 NULL（无操作）。
 * @return     无返回值。
 */
void XMenuBar_removeAction(XMenuBar* self, XAction* action);
/**
 * @brief      清空全部动作（对标 QWidget::clear；不销毁外部菜单对象）。
 * @details    [P0-37 对标 Qt 语义] 只逐条摘除动作、**不 delete** 任何动作
 *             （Qt 的 clear 只逐条 removeAction）：addMenu(XMenu*) 复用的
 *             menuAction 归菜单、insertAction 注入动作归调用方、本栏创建
 *             的动作此后仍存活且随菜单栏析构级联回收（以菜单栏为父）；
 *             若调用方在清空后仍需使用本栏创建的动作，须自行接管其生命
 *             周期。同时复位激活动作并联动几何失效。
 */
void XMenuBar_clear(XMenuBar* self);
/** @brief 查询激活动作。 */
XAction* XMenuBar_activeAction(const XMenuBar* self);
/** @brief 设置激活动作（高亮）。同值早退；变化时只重绘旧/新条目的
 *         actionRect（对标 QMenuBarPrivate::setCurrentAction，
 *         qmenubar.cpp:360-372），不整条重绘——结构面变化（增删/重排/
 *         字体）仍由各自 setter 整块 update。 */
void XMenuBar_setActiveAction(XMenuBar* self, XAction* action);
/** @brief 查询弹出方向默认向上（默认 false）。
 * @details [P3-23/24][B17] 方向真实生效：触发弹出桥按
 *          QMenuBarPrivate::popupAction 上翻段逐字落位（Qt 6.8.3
 *          qmenubar.cpp:298/:307/:308/:309/:331-332）——缺省在动作
 *          矩形下方；defaultUp=true **无条件**翻到动作矩形上方（上方
 *          放不下时 y 钳到屏顶，菜单会盖住菜单栏）；defaultUp=false
 *          仅在下方放不下且上方放得下（fitUp && !fitDown）时自动
 *          上翻。m_defaultUp 存储位语义不变（Qt 侧为
 *          defaultPopDown=!defaultUp，qmenubar.cpp:871）。 */
bool XMenuBar_isDefaultUp(const XMenuBar* self);
/** @brief 设置弹出方向默认向上。 */
void XMenuBar_setDefaultUp(XMenuBar* self, bool up);
/** @brief 查询动作总数（动作+分隔条）。 */
int XMenuBar_actionCount(const XMenuBar* self);

/* ==================== 几何/角落/尺寸（对标 QMenuBar public API） ==== */

/** @brief 返回局部坐标处的动作（对标 QMenuBar::actionAt）。
 * @param self 目标菜单栏；可为 NULL。
 * @param pos 局部坐标借用指针；可为 NULL。
 * @return 命中返回对应动作；未命中或参数无效返回 NULL。
 */
XAction* XMenuBar_actionAt(const XMenuBar* self, const XPoint* pos);
/** @brief 返回动作在局部坐标中的几何（对标 QMenuBar::actionGeometry）。
 * @note 几何按统一布局模型（文本宽+16 或固定 60px 间距）计算，与无样式
 *       绘制的固定间距存在轻微视觉偏差，头文件已注明简化。
 * @param self 目标菜单栏；可为 NULL。
 * @param action 目标动作借用指针；可为 NULL。
 * @return 命中返回动作矩形；未命中返回空矩形 (0,0,0,0)。
 */
XRect XMenuBar_actionGeometry(const XMenuBar* self, XAction* action);
/** @brief 查询角落控件（对标 QMenuBar::cornerWidget）。
 * @details [P3-25/26] 角件为菜单栏真实接管件：参与排版（贴左上/右上、
 *          sizeHint 让位），不再是只存不排的占位指针。
 *          [corner 校验 2026-11-22 对标 qmenubar.cpp:1750-1767] 仅
 *          TopLeft/TopRight 有槽位，其余角值告警并返回 NULL（旧实现
 *          对任意非 TopLeft 值都返回右槽）。
 * @param self 目标菜单栏；可为 NULL。
 * @param corner 角落位置（XMenuBarCorner）。
 * @return 借用指针；未设置或角值非法返回 NULL。
 */
XWidget* XMenuBar_cornerWidget(const XMenuBar* self, int corner);
/** @brief 设置角落控件（对标 QMenuBar::setCornerWidget）。
 * @details [P3-25 对标 qmenubar.cpp:1716-1741] 菜单栏**接管**角件：
 *          换父到菜单栏（随菜单栏级联回收）+ 按 Qt 公式贴左上/右上
 *          （hmargin/vmargin + PanelWidth；不 show/raise，显隐由角件自身
 *          状态决定，对齐 qmenubar.cpp:1716-1741）；条目区起点与 sizeHint
 *          让出角件宽度。被替换或清除
 *          的旧角件与 Qt 同：不再管理、仍为菜单栏可见子件。仅
 *          TopLeft/TopRight 有槽位，其余角值告警并返回。
 *          [角件显隐监视 2026-11-22] 角件安装 Show/Hide 事件过滤器
 *          （对标 qmenubar.cpp:1441-1449）：显式隐藏的角件**不占条目区
 *          宽度、也不会被菜单栏强制 show**（对标 QMenuBarPrivate::
 *          updateGeometries 的 isVisible 闸）；重新显示时自动重排。
 * @param self 目标菜单栏；可为 NULL。
 * @param widget 角落控件；可为 NULL 表示清除该角。
 * @param corner 角落位置（XMenuBarCorner）。
 * @return 无返回值。
 */
void XMenuBar_setCornerWidget(XMenuBar* self, XWidget* widget, int corner);
/** @brief 给定宽度下的期望高度（对标 QMenuBar::heightForWidth）。
 * @param self 目标菜单栏；可为 NULL。
 * @param width 宽度（忽略，菜单栏高度固定）。
 * @return 期望高度。
 */
int XMenuBar_heightForWidth(const XMenuBar* self, int width);
/* ==================== 父类 API 宏转发（《api命名风格》`*_base` 契约） ==================== */

/* sizeHint/minimumSizeHint 是 XWidget 虚函数（对标 QMenuBar::
 * sizeHint/minimumSizeHint 覆写）：业务体在 XMenuBar.c 的 static
 * VXMenuBar_sizeHint/minimumSizeHint 槽内并经 class_init 注册虚表，
 * 对外统一走基类 `*_base` 入口虚分派，本类不再另设无后缀公开函数。 */
#define XMenuBar_sizeHint_base(self) \
    XWidget_sizeHint_base((const XWidget*)(self))
#define XMenuBar_minimumSizeHint_base(self) \
    XWidget_minimumSizeHint_base((const XWidget*)(self))

/** @brief 查询是否挂接真实平台菜单栏后端（对标 QMenuBar::isNativeMenuBar，
 *         qmenubar.cpp:1808-1809：`return bool(d->platformMenuBar)`）。
 * @details 未创建后端时返回 false（X 软件渲染缺省），经
 *          XMenuBar_ensurePlatformMenuBar 创建后返回 true——与 Qt 的
 *          「platformMenuBar 存在即原生」口径逐字一致。
 * @param self 目标菜单栏；可为 NULL。
 * @return 挂接真实后端返回 true，否则 false。
 */
bool XMenuBar_isNativeMenuBar(const XMenuBar* self);
/** @brief 设置原生菜单栏开关（对标 QMenuBar::setNativeMenuBar）。
 * @details 本平台为非原生菜单栏：依 Qt 文档口径（qmenubar.cpp:1781-1783）
 *          「setting this attribute has no effect」⇒ setter 空操作。
 *          真实平台后端经 XMenuBar_ensurePlatformMenuBar 显式创建
 *          （对应 Qt 平台主题在构造期调 createPlatformMenuBar，而非由本
 *          属性设置器驱动）。
 * @param self 目标菜单栏；可为 NULL。
 * @param nativeMenuBar 任意值（被忽略）。
 * @return 无返回值。
 */
void XMenuBar_setNativeMenuBar(XMenuBar* self, bool nativeMenuBar);
/** @brief 查询平台菜单栏后端（对标 QMenuBar::platformMenuBar，
 *         qmenubar.cpp:1814-1818）。
 * @return 真实 XPlatformMenuBar*（XObject 派生）；未创建返回 NULL。
 */
void* XMenuBar_platformMenuBar(const XMenuBar* self);
/** @brief 类型化入口：与 XMenuBar_platformMenuBar 同源，返回真实后端指针。 */
XPlatformMenuBar* XMenuBar_platformMenuBar_typed(const XMenuBar* self);

/**
 * @brief      确保菜单栏挂接真实平台后端（对标 QMenuBarPrivate::init 的
 *             createPlatformMenuBar，qmenubar.cpp:677-680）。
 * @details    缺省未创建时惰性创建 XPlatformMenuBar，由本菜单栏拥有；
 *             并把当前已有的全部菜单同步进去（逐个创建平台子菜单）。
 *             幂等：已存在直接返回。
 * @param      self 目标菜单栏；可为 NULL。
 * @return     真实后端借用指针；分配失败返回 NULL。
 */
XPlatformMenuBar* XMenuBar_ensurePlatformMenuBar(XMenuBar* self);

/**
 * @brief      把当前菜单表真同步进平台后端（增删菜单的收敛点）。
 * @details    未创建后端时为无操作（不lazy创建，避免改变 isNativeMenuBar
 *             缺省读回）；已创建则逐条重建平台子菜单镜像（数量/顺序与
 *             m_menus 对齐）。一般由 addMenu/insertMenu/removeAction/clear
 *             自动调用，特殊情况可手工调用。
 * @param      self 目标菜单栏；可为 NULL。
 */
void XMenuBar_syncPlatformMenuBar(XMenuBar* self);

/* ==================== 信号 ==================== */

void* XMenuBar_triggered_signal(XMenuBar* self, XAction* action);
void* XMenuBar_hovered_signal(XMenuBar* self, XAction* action);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XMENU_ON && XMENUBAR_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XMENUBAR_H */
