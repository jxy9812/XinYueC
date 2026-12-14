/******************************************************************************
 * @file       XCommandLinkButton.h
 * @brief      XCommandLinkButton 命令链接按钮（对标 Qt 6.8 QCommandLinkButton，继承 XPushButton）。
 * @details    XCommandLinkButton 继承 XPushButton（对齐 Qt 的
 *             QCommandLinkButton : QPushButton 继承关系）：
 *             - QAbstractButton/QPushButton 的文本/图标/选中/按下/自动重复/
 *               自动互斥/click/animateClick/信号，以及 autoDefault/default/
 *               flat/menu/sizeHint 等全部继承 XPushButton，本头文件以宏别名
 *               保持 XCommandLinkButton_* 名称；
 *             - 本类只实现 QCommandLinkButton 特有部分：description 描述文本
 *               属性、标题+描述双行绘制、左侧大图标（构造默认 iconSize
 *               20x20，对标 Qt 6.8 qcommandlinkbutton.cpp:189）与右侧箭头、
 *               尺寸策略 Preferred/Preferred（对标 qcommandlinkbutton.cpp:185）；
 *             - 继承 XPushButton 的 ContentChanged 机制：文本/图标/描述变化
 *               后刷新自身 sizeHint。
 *             嵌入式裁剪由 XGuiConfig.h 的 XCOMMANDLINKBUTTON_ON 控制，且
 *             依赖 XPUSHBUTTON_ON（父类裁剪时本类一并裁剪）；绘制使用
 *             XPainter，不依赖任何平台 API。
 * @note       近似边界：heightForWidth 的描述折行为 ceil 除法估算（Qt
 *             经 QTextLayout 逐词断词，见 XCommandLinkButton_heightForWidth）；
 *             SP_CommandLink 标准图标经 style()->standardIcon 接入
 *             （构造与 StyleChange 时取，QCommonStyle 映射为右向箭头；
 *             样式未提供时 drawContents 以 14x14 自绘右缘三角兜底）；
 *             标题助记符 '&' 的显示/度量与 Alt+字符 shortcut 文本已实现
 *             （激活受 XShortcut 单键注册表限制，暂不登记裸键绑定），
 *             命中区随 XPushButton 走 style()->subElementRect(
 *             SE_PushButtonBevel)（QSS margin 收窄待样式批次）。详细说明
 *             见 XGui.md。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XCOMMANDLINKBUTTON_H
#define XCOMMANDLINKBUTTON_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XPushButton.h"
#include "XPainter.h"
#include "XString.h"
#include "XStyleOption.h" /* XStyleOptionButton：XCommandLinkButton_initStyleOption
                           * 的产出选项类型（与 XFrame/XLineEdit/XProgressBar
                           * 同款公开先例）。 */

#if XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XCOMMANDLINKBUTTON_ON

/* ==================== 虚函数表（继承 XPushButton 派生槽位） ==================== */

/**
 * @brief XCommandLinkButton 虚函数表枚举。
 * @details 尾部追加 InitStyleOption 一个虚槽（对标 Qt 6.8
 *          qcommandlinkbutton.h:36 的 `void initStyleOption(QStyleOptionButton*)
 *          const override`——public virtual，样式子类可覆写，绘制经虚调用）；
 *          其余仅重载 XAbstractButton 的 ContentChanged 保护槽、XWidget 的
 *          ChangeEvent（StyleChange 重取 SP_CommandLink 标准图标）、
 *          PaintEvent 与 XClass 的 Copy/Move/Deinit。
 *          追加为尾部槽位（编号 = XCLASS_VTABLE_GET_SIZE(XPushButton)），
 *          XPushButton 既有槽序不变。
 */
XCLASS_DEFINE_BEGING(XCommandLinkButton)
XCLASS_DEFINE_ENUM(XCommandLinkButton, InitStyleOption) = XCLASS_VTABLE_GET_SIZE(XPushButton),
XCLASS_DEFINE_END(XCommandLinkButton)

/* ==================== 控件对象（对标 QCommandLinkButton : QPushButton） ==================== */

/**
 * @brief XCommandLinkButton 命令链接按钮控件对象。
 * @details 首成员 m_base 必须是 XPushButton（继承）；QAbstractButton/
 *          QPushButton 字段全部位于基类，本类只新增拥有描述文本 m_description。
 */
typedef struct XCommandLinkButton
{
    XPushButton m_base;       /**< XPushButton 基类成员；必须是第一个。 */
    XString*    m_description; /**< 描述文本（拥有，按 XString UTF-16 保存）。 */
} XCommandLinkButton;

/* ==================== 生命周期（对标 QCommandLinkButton 构造/析构） ==================== */

/** @brief XCommandLinkButton 类虚函数表初始化（重载 ContentChanged/PaintEvent/Copy/Move/Deinit，并登记为 XAbstractButton 派生类）。 */
XVtable* XCommandLinkButton_class_init(void);

/**
 * @brief      初始化 XCommandLinkButton（对标 QCommandLinkButton(parent) 构造）。
 * @details    先初始化 XPushButton 基类（含 QAbstractButton/QPushButton 默认值），
 *             再挂 XCommandLinkButton 虚表并设置 QCommandLinkButton 默认值：
 *             描述为空、图标尺寸 20x20（对标 qcommandlinkbutton.cpp:189）、
 *             尺寸策略 Preferred/Preferred + PushButton + heightForWidth
 *             位（对标 :184-187）。
 * @param      self   待初始化对象；不可为 NULL。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志（可传 0 表示 Widget 类型）。
 */
void XCommandLinkButton_init(XCommandLinkButton* self, XWidget* parent,
                             XWidgetFlags flags);

/** @brief 使用默认内存类型创建命令链接按钮控件（语义同 XWidget_create）。 */
#define XCommandLinkButton_create(parent, flags)  XCommandLinkButton_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      使用指定内存类型创建命令链接按钮控件。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags  窗口标志。
 * @return     新对象指针；失败返回 NULL。
 */
XCommandLinkButton* XCommandLinkButton_create_ex(XMemoryType memory,
                                                 XWidget* parent,
                                                 XWidgetFlags flags);


/* ==================== 继承 XAbstractButton 的公共 API（宏别名保持原名称） ==================== */

/** @brief 查询按钮文本（对标 QAbstractButton::text）。 */
#define XCommandLinkButton_text(self)  XAbstractButton_text((const XAbstractButton*)(self))
/** @brief 设置按钮文本（标题，对标 QAbstractButton::setText）。 */
#define XCommandLinkButton_setText(self, text)  XAbstractButton_setText((XAbstractButton*)(self), (text))
/** @brief 设置按钮文本（UTF-8 C 字符串便利版本）。 */
#define XCommandLinkButton_setText_2(self, utf8)  XAbstractButton_setText_2((XAbstractButton*)(self), (utf8))

/** @brief 返回按钮图标（对标 QAbstractButton::icon）。 */
#define XCommandLinkButton_icon(self)  XAbstractButton_icon((const XAbstractButton*)(self))
/** @brief 设置按钮图标（对标 QAbstractButton::setIcon）。 */
#define XCommandLinkButton_setIcon(self, icon)  XAbstractButton_setIcon((XAbstractButton*)(self), (icon))
/** @brief 查询按钮图标渲染尺寸（对标 QAbstractButton::iconSize）。 */
#define XCommandLinkButton_iconSize(self)  XAbstractButton_iconSize((const XAbstractButton*)(self))
/** @brief 设置按钮图标渲染尺寸（对标 QAbstractButton::setIconSize）。 */
#define XCommandLinkButton_setIconSize(self, size)  XAbstractButton_setIconSize((XAbstractButton*)(self), (size))

/** @brief 查询是否可选中（对标 QAbstractButton::isCheckable）。 */
#define XCommandLinkButton_isCheckable(self)  XAbstractButton_isCheckable((const XAbstractButton*)(self))
/** @brief 设置是否可选中（对标 QAbstractButton::setCheckable）。 */
#define XCommandLinkButton_setCheckable(self, checkable)  XAbstractButton_setCheckable((XAbstractButton*)(self), (checkable))
/** @brief 查询是否选中（对标 QAbstractButton::isChecked）。 */
#define XCommandLinkButton_isChecked(self)  XAbstractButton_isChecked((const XAbstractButton*)(self))
/** @brief 设置是否选中（对标 QAbstractButton::setChecked）。 */
#define XCommandLinkButton_setChecked(self, checked)  XAbstractButton_setChecked((XAbstractButton*)(self), (checked))
/** @brief 切换选中状态（对标 QAbstractButton::toggle）。 */
#define XCommandLinkButton_toggle(self)  XAbstractButton_toggle((XAbstractButton*)(self))

/** @brief 查询按下面板状态（对标 QAbstractButton::isDown）。 */
#define XCommandLinkButton_isDown(self)  XAbstractButton_isDown((const XAbstractButton*)(self))
/** @brief 设置按下面板状态（对标 QAbstractButton::setDown）。 */
#define XCommandLinkButton_setDown(self, down)  XAbstractButton_setDown((XAbstractButton*)(self), (down))

/** @brief 查询是否允许按住自动重复（对标 QAbstractButton::autoRepeat）。 */
#define XCommandLinkButton_autoRepeat(self)  XAbstractButton_autoRepeat((const XAbstractButton*)(self))
/** @brief 设置是否允许按住自动重复（对标 QAbstractButton::setAutoRepeat）。 */
#define XCommandLinkButton_setAutoRepeat(self, repeat)  XAbstractButton_setAutoRepeat((XAbstractButton*)(self), (repeat))
/** @brief 查询自动重复开始延迟（毫秒）。 */
#define XCommandLinkButton_autoRepeatDelay(self)  XAbstractButton_autoRepeatDelay((const XAbstractButton*)(self))
/** @brief 设置自动重复开始延迟（毫秒）。 */
#define XCommandLinkButton_setAutoRepeatDelay(self, delay)  XAbstractButton_setAutoRepeatDelay((XAbstractButton*)(self), (delay))
/** @brief 查询自动重复间隔（毫秒）。 */
#define XCommandLinkButton_autoRepeatInterval(self)  XAbstractButton_autoRepeatInterval((const XAbstractButton*)(self))
/** @brief 设置自动重复间隔（毫秒）。 */
#define XCommandLinkButton_setAutoRepeatInterval(self, interval)  XAbstractButton_setAutoRepeatInterval((XAbstractButton*)(self), (interval))
/** @brief 查询自动互斥标志（对标 QAbstractButton::autoExclusive）。 */
#define XCommandLinkButton_autoExclusive(self)  XAbstractButton_autoExclusive((const XAbstractButton*)(self))
/** @brief 设置自动互斥标志（对标 QAbstractButton::setAutoExclusive）。 */
#define XCommandLinkButton_setAutoExclusive(self, exclusive)  XAbstractButton_setAutoExclusive((XAbstractButton*)(self), (exclusive))

/** @brief 程序化点击按钮（对标 QAbstractButton::click）。 */
#define XCommandLinkButton_click(self)  XAbstractButton_click((XAbstractButton*)(self))
/** @brief 动画点击（对标 QAbstractButton::animateClick）。 */
#define XCommandLinkButton_animateClick(self)  XAbstractButton_animateClick((XAbstractButton*)(self))

/* ==================== 信号（继承 XAbstractButton，宏别名保持原名称） ==================== */

/** @brief 按下信号（对标 QAbstractButton::pressed）。 */
#define XCommandLinkButton_pressed_signal(self)  XAbstractButton_pressed_signal((XAbstractButton*)(self))
/** @brief 释放信号（对标 QAbstractButton::released）。 */
#define XCommandLinkButton_released_signal(self)  XAbstractButton_released_signal((XAbstractButton*)(self))
/** @brief 点击信号（对标 QAbstractButton::clicked(bool)）。 */
#define XCommandLinkButton_clicked_signal(self, checked)  XAbstractButton_clicked_signal((XAbstractButton*)(self), (checked))
/** @brief 选中变化信号（对标 QAbstractButton::toggled(bool)）。 */
#define XCommandLinkButton_toggled_signal(self, checked)  XAbstractButton_toggled_signal((XAbstractButton*)(self), (checked))

/* ==================== 继承 XPushButton 特有 API（宏别名保持原名称） ==================== */

/** @brief 查询自动默认按钮是否生效（对标 QPushButton::autoDefault）。 */
#define XCommandLinkButton_autoDefault(self)  XPushButton_autoDefault((const XPushButton*)(self))
/** @brief 设置自动默认按钮（对标 QPushButton::setAutoDefault）。 */
#define XCommandLinkButton_setAutoDefault(self, enable)  XPushButton_setAutoDefault((XPushButton*)(self), (enable))
/** @brief 查询是否为默认按钮（对标 QPushButton::isDefault）。 */
#define XCommandLinkButton_isDefault(self)  XPushButton_isDefault((const XPushButton*)(self))
/** @brief 设置是否为默认按钮（对标 QPushButton::setDefault）。 */
#define XCommandLinkButton_setDefault(self, enable)  XPushButton_setDefault((XPushButton*)(self), (enable))
/** @brief 查询是否为扁平按钮（对标 QPushButton::isFlat）。 */
#define XCommandLinkButton_isFlat(self)  XPushButton_isFlat((const XPushButton*)(self))
/** @brief 设置是否为扁平按钮（对标 QPushButton::setFlat）。 */
#define XCommandLinkButton_setFlat(self, flat)  XPushButton_setFlat((XPushButton*)(self), (flat))
/** @brief 关联弹出菜单（对标 QPushButton::setMenu）。 */
#define XCommandLinkButton_setMenu(self, menu)  XPushButton_setMenu((XPushButton*)(self), (menu))
/** @brief 返回关联弹出菜单（对标 QPushButton::menu）。 */
#define XCommandLinkButton_menu(self)  XPushButton_menu((const XPushButton*)(self))
/** @brief 显示关联菜单（对标 QPushButton::showMenu）。 */
#define XCommandLinkButton_showMenu(self)  XPushButton_showMenu((XPushButton*)(self))
/** @brief 判断局部坐标是否命中按钮（对标 QPushButton::hitButton）。 */
#define XCommandLinkButton_hitButton(self, pos)  XPushButton_hitButton((const XPushButton*)(self), (pos))

/* ==================== 描述文本（对标 QCommandLinkButton description） ==================== */

/**
 * @brief      查询描述文本（对标 QCommandLinkButton::description）。
 * @param      self 命令链接按钮对象；可为 NULL。
 * @return     描述文本的借用指针；NULL 或无描述返回 NULL。返回指针不能
 *             释放、不能修改。
 */
const XString* XCommandLinkButton_description(const XCommandLinkButton* self);
/**
 * @brief      设置描述文本（对标 QCommandLinkButton::setDescription）。
 * @details    深拷贝 description；变化后刷新 sizeHint 并重绘。NULL 视为空。
 * @param      self 待修改的命令链接按钮对象；可为 NULL。
 * @param      description 源文本借用指针；可为 NULL。
 * @return     无返回值。
 */
void XCommandLinkButton_setDescription(XCommandLinkButton* self,
                                       const XString* description);
/** @brief 使用 UTF-8 C 字符串设置描述文本。 */
void XCommandLinkButton_setDescription_2(XCommandLinkButton* self,
                                         const char* utf8);

/* ==================== 尺寸（对标 QCommandLinkButton sizeHint/minimumSizeHint） ==================== */

/**
 * @brief      按类型名调用 sizeHint 的**别名宏**：实际是 XWidget 虚分派
 *             入口 `XWidget_sizeHint_base`（落到本类 VXCommandLinkButton_
 *             sizeHint 实现）——《api命名风格》`*_base` 契约，sizeHint 族
 *             无独立公开函数。
 * @details    按标题+描述两行文本与左侧大图标计算：宽取标题/描述文本宽与
 *             图标宽的最大值加边距；高为图标高与两行文本高之和。无描述时
 *             高度只含标题行。
 * @param      self 命令链接按钮对象；NULL 返回无效尺寸 (-1,-1)。
 * @return     建议尺寸。
 */
#define XCommandLinkButton_sizeHint_base(self) \
    XWidget_sizeHint_base((const XWidget*)(self))
/**
 * @brief      按类型名调用 minimumSizeHint 的**别名宏**（同上，XWidget
 *             虚分派入口别名）。
 * @details    **不是** sizeHint() 的副本（QPushButton/QCheckBox 才是）：Qt
 *             6.8 qcommandlinkbutton.cpp:222-230 保留 sizeHint 的宽度，
 *             高度压到 max(标题行 + 上下边距, 图标高 + 上边距)，因此最小高
 *             恒小于双行 sizeHint 高（本机 Qt 6.8 探针：带描述
 *             172x60 / minHint 172x37；无描述 172x41 / minHint 172x37）。
 * @param      self 命令链接按钮对象；NULL 返回无效尺寸 (-1,-1)。
 * @return     最小建议尺寸。
 */
#define XCommandLinkButton_minimumSizeHint_base(self) \
    XWidget_minimumSizeHint_base((const XWidget*)(self))

/**
 * @brief      按宽度计算建议高度（对标 QCommandLinkButton::heightForWidth，
 *             qcommandlinkbutton.h:41 / qcommandlinkbutton.cpp:309-317）。
 * @details    高度 = max(标题行 + 上下边距 + 描述按可用宽度折行的行高,
 *             图标高 + 上下边距)。折行以 ceil(描述宽/可用宽) 估算行数
 *             （Qt 经 QTextLayout 精确断词，行边界可能有出入）；width < 0
 *             或 self 为 NULL 返回 -1。构造时已置尺寸策略 heightForWidth
 *             位（对标 qcommandlinkbutton.cpp:185-186），布局经
 *             XWidget_heightForWidth 透明生效。
 * @param      self 命令链接按钮对象；可为 NULL。
 * @param      width 可用宽度（像素）；<0 返回 -1。
 * @return     该宽度下的建议高度；无效输入返回 -1。
 */
int XCommandLinkButton_heightForWidth(const XCommandLinkButton* self,
                                      int width);

/* ==================== 样式选项填充（对标 QCommandLinkButton::initStyleOption） ==================== */

/** @brief initStyleOption 虚槽函数指针（对标 Qt public virtual 覆写点）。 */
typedef void (*XCommandLinkButtonInitStyleOptionSlot)(
    const XCommandLinkButton* self, XStyleOptionButton* option);

/**
 * @brief      填充按钮样式选项（对标 QCommandLinkButton::initStyleOption，
 *             qcommandlinkbutton.h:36 / qcommandlinkbutton.cpp:232-236）。
 * @details    Qt 的 initStyleOption 声明在 **public** 段（Qt 6.8
 *             qcommandlinkbutton.h:36），是 public virtual（`override`），
 *             绘制路径经虚调用（`paintEvent` qcommandlinkbutton.cpp:326、
 *             `event`/图标刷新 :281 都调 `initStyleOption(&opt)`）。
 *             本函数为**默认填充体**（虚槽默认实现，语义同
 *             XFrame/XLineEdit/XProgressBar 的 X*_initStyleOption）；
 *             需要虚分派时走 XCommandLinkButton_initStyleOption_base。
 *             填充内容：initFrom 承载 state/rect/palette/字体度量；
 *             features 按 XStyleOptionButtonFeature 位序
 *             （qstyleoption.h:219-222）落 Flat/HasMenu/
 *             AutoDefaultButton/DefaultButton，末尾置 CommandLinkButton
 *             位（Qt 的 QCommandLinkButton::initStyleOption 只做
 *             「QPushButton::initStyleOption + |= CommandLinkButton」，
 *             qcommandlinkbutton.cpp:232-236）；Sunken/On/Raised 三分支
 *             按 Qt 逐条拆开（qpushbutton.cpp:400-403）。
 * @note       m_text 与 m_base.m_text 同源同值（按钮文本 UTF-8 借用
 *             指针，生命周期随控件文本）；m_icon 借 XAbstractButton 的
 *             XIcon 值成员；m_iconSize 取控件图标尺寸。
 * @note       Qt 的 menuOpen→Sunken 分支未承载：XPushButton 无菜单
 *             打开镜像位（弹出路径只在按压置 down）。
 * @param      self   命令链接按钮对象；NULL 无操作。
 * @param      option 目标选项；NULL 无操作。
 */
void XCommandLinkButton_initStyleOption(const XCommandLinkButton* self,
                                        XStyleOptionButton* option);

/**
 * @brief      initStyleOption 的**虚分派入口**（对标 Qt 绘制路径的虚调用）。
 * @details    经尾部追加的 EXCommandLinkButton_InitStyleOption 槽取实现：
 *             派生类（样式/子类）在自身虚表重载该槽即可改变选项填充，
 *             绘制路径（drawContents / 图标刷新）与本入口一致经槽调用。
 *             槽未注册时回落到默认填充体 XCommandLinkButton_initStyleOption。
 * @param      self 命令链接按钮对象；NULL 无操作。
 * @param      option 目标选项；NULL 无操作。
 */
void XCommandLinkButton_initStyleOption_base(const XCommandLinkButton* self,
                                             XStyleOptionButton* option);

/* ==================== 离屏绘制入口（对标 QCommandLinkButton::paintEvent 内容） ==================== */
/**
 * @brief      把命令链接按钮内容绘制到给定绘制器。
 * @details    与重绘事件中的绘制路径一致：填充 Window 背景色、绘制左侧
 *             大图标、标题与描述双行文本（描述使用次要角色色）、右侧箭头。
 *             供离屏渲染与回归测试直接调用；不设置任何平台资源。
 * @param      self 命令链接按钮对象；NULL 无操作。
 * @param      painter 目标绘制器；NULL 无操作。
 */
void XCommandLinkButton_drawContents(XCommandLinkButton* self,
                                     XPainter* painter);

#endif /* XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XCOMMANDLINKBUTTON_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XCOMMANDLINKBUTTON_H */
