/**
 * @file       XAction.h
 * @brief      XAction 动作类公开 API（对标 Qt 6.8 QAction）。
 * @details    XAction 继承 XObject，实现 QAction 的核心语义：
 *             - 文本族：text、iconText、toolTip、statusTip、whatsThis；
 *             - 字体：font/setFont（值成员 XFont + 显式位 fontSet，对标
 *               QActionPrivate::font/fontSet，qaction_p.h:76/82）；
 *             - 状态属性：checkable/checked、enabled（含显式启用位、
 *               resetEnabled、visible 联动与所属组启用裁决）、visible、
 *               separator、priority、menuRole、iconVisibleInMenu、
 *               shortcutVisibleInContextMenu；
 *             - 用户数据：data/setData（拷贝语义）/setData_move
 *               （XVariant* 所有权转移）；
 *             - 激活行为：trigger/activate(Trigger|Hover)/hover；
 *             - 信号：changed、enabledChanged(bool)、checkableChanged(bool)、
 *               visibleChanged()、triggered(bool)、hovered()、toggled(bool)。
 *             本类不提供任何函数指针回调字段；「测试菜单动作绑定并运行
 *             测试函数」由 Test/XTestMenu 层的 XTestMenu_setActionFunction
 *             通过 triggered 信号完成。
 * @note       模块总开关 XACTION_ON 定义于 CXinYueConfig.h；关闭时裁剪
 *             本头文件全部公共声明。对象字段由 XClass 生命周期管理，不
 *             保证线程安全，调用方应在所属事件线程访问。
 * @note       按项目约束，XCode 层不依赖 XGui：本类通过前向声明的
 *             XMenu* 提供 menu/setMenu 关联（对标 QAction::menu/setMenu，
 *             菜单对象由 XGui 层创建），通过前向声明的
 *             struct XActionGroup* 提供组回指（对标 QActionPrivate::group，
 *             qaction_p.h:55；组对象由 XGui 层 XActionGroup 创建并维护，
 *             本类只保存借用指针与「组 enabled / 组策略 Exclusive /
 *             组选中位」三个缓存（P0-38 反选守卫用），不反向调用 XGui）；
 *             QAction 的 font **在内**（值成员 XFont + m_fontSet 显式位，
 *             字体类型来自 XCore/XData/XFont，不引入 XGui 依赖）；
 *             QKeySequence 的解析/注册/按键激活（shortcut(s)）、
 *             associatedObjects 的**对象列表**与 showStatusText 不在本类
 *             提供，作为裁剪边界在 XGui.md 记录。QActionPrivate::
 *             associatedObjects 的空判定语义以**计数形态**提供
 *             （XAction_add/removeAssociatedObject 与
 *             XAction_associatedObjectCount，供 QMenu::clear 的删除判据；
 *             由 XMenu/XToolBar 的动作列表维护）。
 * @note       [SP-07 2026-12-04 / 2026-12-08 契约更新] 本类只承载**快捷键
 *             显示文本**：Qt 的 QAction::shortcut() 是 QKeySequence，XMenu
 *             的快捷键列取 `shortcut().toString(NativeText)` 的文本；XCore
 *             不依赖 XGui 的 XKeySequence ⇒ 本类改存「已格式化的 UTF-8
 *             文本」（XString*，见 XAction_setShortcutText_utf8）。
 *             **该文本不只是装饰**：XGui 的 XMenu 会把该文本作为动作的
 *             快捷键**声明**解析（XKeySequence_fromString），并在菜单挂到
 *             菜单栏时登记 WindowShortcut（XMenu.c 的
 *             xmenu_actionShortcutSync），按键匹配后触发本动作——等价 Qt
 *             `QAction::setShortcut` + `QShortcutMap` 的激活语义。XCore
 *             仍不依赖 XGui，解析/登记/激活全部落在 XGui 层；调用方应按
 *             「设置快捷键」的语义使用该接口。未挂菜单栏的
 *             standalone/上下文菜单动作按 Qt 语义**不可达**（菜单动作经
 *             menuAction→菜单栏 的 associatedObjects 链判定，
 *             qshortcut_widgets.cpp:251-297）。
 * @author     XinYueC 团队
 */
#ifndef XACTION_H
#define XACTION_H

#ifdef __cplusplus
extern "C" {
#endif

/* 模块总开关（第③段）：在 CXinYueConfig.h 中统一定义，此处仅兜底默认值，
 * 保证开关先于包含依赖生效。 */
#ifndef XACTION_ON
#define XACTION_ON 1
#endif

#if XACTION_ON

#include <stdbool.h>
#include <stdint.h>

#include "CXinYueConfig.h"
#include "XObject.h"
#include "XFont.h"
#include "XString.h"
#include "XTypes.h"

/* ==================== 枚举（对标 Qt 6.8 QAction） ==================== */

/**
 * @brief      动作激活事件类型（对标 Qt 6.8 QAction::ActionEvent）。
 * @details    与 QAction::ActionEvent 取值一致；Trigger 触发动作，
 *             Hover 表示动作被高亮（悬停），二者不可按位组合。
 */
typedef enum XActionEvent
{
    XActionEvent_Trigger = 0,             /**< 触发动作（对标 QAction::Trigger）。 */
    XActionEvent_Hover   = 1              /**< 动作被悬停高亮（对标 QAction::Hover）。 */
} XActionEvent;

/**
 * @brief      菜单角色（对标 Qt 6.8 QAction::MenuRole，取值一致）。
 * @details    用于 macOS 应用菜单的角色分类；其余平台仅作为属性存储，
 *             不影响触发行为。取值与 QAction::MenuRole 逐项一致。
 */
typedef enum XActionMenuRole
{
    XActionMenuRole_NoRole = 0,           /**< 无角色（对标 QAction::NoRole）。 */
    XActionMenuRole_TextHeuristicRole = 1,/**< 按文本启发式分配（默认，对标 QAction::TextHeuristicRole）。 */
    XActionMenuRole_ApplicationSpecificRole = 2, /**< 应用特定角色（对标 QAction::ApplicationSpecificRole）。 */
    XActionMenuRole_AboutQtRole = 3,      /**< 关于 Qt 角色（对标 QAction::AboutQtRole）。 */
    XActionMenuRole_AboutRole = 4,        /**< 关于应用角色（对标 QAction::AboutRole）。 */
    XActionMenuRole_PreferencesRole = 5,  /**< 偏好设置角色（对标 QAction::PreferencesRole）。 */
    XActionMenuRole_QuitRole = 6          /**< 退出角色（对标 QAction::QuitRole）。 */
} XActionMenuRole;

/**
 * @brief      动作优先级（对标 Qt 6.8 QAction::Priority，取值一致）。
 * @details    用于工具栏溢出策略；本类仅作为属性存储并参与 changed 通知。
 */
typedef enum XActionPriority
{
    XActionPriority_Low = 0,              /**< 低优先级（对标 QAction::LowPriority）。 */
    XActionPriority_Normal = 128,         /**< 正常优先级（默认，对标 QAction::NormalPriority）。 */
    XActionPriority_High = 256            /**< 高优先级（对标 QAction::HighPriority）。 */
} XActionPriority;

/* ==================== 类虚函数表 ==================== */

/**
 * @brief      XAction 类虚函数表。
 * @details    XAction 不新增虚函数槽位，直接继承 XObject 的事件槽位，
 *             并重载 XClass 的 Copy/Move/Deinit 以管理文本/数据资源。
 */
XCLASS_DEFINE_BEGING(XAction)
XCLASS_DEFINE_EXTEND_END(XAction, XObject)

/* ==================== 动作对象（对标 Qt 6.8 QAction） ==================== */

/**
 * @brief      动作组不完整类型（对标 QActionGroup）。
 * @details    XActionGroup 定义在 XGui 层（Src/XGui/Widget/XActionGroup.h），
 *             XCore 层只保存其借用回指，不依赖 XGui 的完整定义。
 */
struct XActionGroup;

/**
 * @brief      XAction 动作对象。
 * @details    m_class 是第一个成员，因此对象可向上转换为 XObject；文本
 *             族字段为对象拥有的 XString，m_data 为对象拥有的 XVariant
 *             （默认经 setData 拷贝写入，setData_move 转移所有权）。
 *             所有成员均属于实现状态，调用方
 *             不得直接修改，应通过本文件声明的 API 访问。
 */
typedef struct XAction
{
    XObject      m_class;                 /**< 基类成员；必须是第一个，由 XClass 管理，禁止手工修改。 */
    XActionPriority m_priority;           /**< 优先级（对标 QAction::priority）。 */
    XActionMenuRole  m_menuRole;          /**< 菜单角色（对标 QAction::menuRole）。 */
    XString*     m_text;                  /**< 主文本（对标 QAction::text）；对象拥有。 */
    XString*     m_iconText;              /**< 图标文本（对标 QAction::iconText）；对象拥有。 */
    XString*     m_iconPath;              /**< 图标路径（对标 QAction::icon；XGui §8.1 图标以路径字符串承载）；对象拥有。 */
    XString*     m_toolTip;               /**< 工具提示（对标 QAction::toolTip）；对象拥有。 */
    XString*     m_statusTip;             /**< 状态栏提示（对标 QAction::statusTip）；对象拥有。 */
    XString*     m_whatsThis;             /**< What's This 帮助文本（对标 QAction::whatsThis）；对象拥有。 */
    XString*     m_shortcutText;          /**< 快捷键显示文本（对标 QAction::shortcut().toString() 的文本形态；
                                               QKeySequence 形状差异见头注「SP-07」；对象拥有，NULL=无快捷键列）。 */
    XVariant*    m_data;                  /**< 用户数据（对标 QAction::data）；对象拥有，setData 拷贝写入、setData_move 转移所有权。 */
    XMenu*       m_menu;                  /**< 关联弹出菜单（对标 QAction::menu）；借用指针，不拥有。 */
    struct XActionGroup* m_group;         /**< 所属动作组回指（对标 QActionPrivate::group 的 QPointer，qaction_p.h:55）；借用指针，由 XGui 层 XActionGroup 维护，组销毁时自动置空。 */
    XFont        m_font;                  /**< 动作字体（对标 QActionPrivate::font，qaction_p.h:76；值成员，缺省 XFont_init 的应用默认字体口径）。 */
    /* 标志位域：13 个布尔标志合并为 1 个 uint16_t 存储（3 位保留）；
     * 全库无对这些成员的取址（红线核查通过），禁止再改回独立 bool。 */
    uint16_t     m_checkable              : 1; /**< 是否可选中（对标 QAction::checkable）。 */
    uint16_t     m_checked                : 1; /**< 原始选中位；仅 m_checkable 为 true 时对外有效。 */
    uint16_t     m_enabled                : 1; /**< 有效启用状态（对标 QAction::enabled 有效值）。 */
    uint16_t     m_explicitEnabled        : 1; /**< 是否经 setEnabled/setDisabled 显式设置。 */
    uint16_t     m_explicitEnabledValue   : 1; /**< 显式设置记录的目标启用值。 */
    uint16_t     m_groupEnabled           : 1; /**< 所属组 enabled 的缓存（组状态的事实源在 XActionGroup；XCore 不反向依赖 XGui，故由组在绑定/变更时同步）。 */
    uint16_t     m_groupExclusive         : 1; /**< 所属组策略为 Exclusive 的缓存（P0-38 反选守卫；事实源在 XActionGroup::exclusionPolicy，由组在绑定/setExclusionPolicy 时同步，脱离组清位）。 */
    uint16_t     m_groupChecked           : 1; /**< 「组当前选中动作是本动作」的缓存（对标 group->checkedAction()==this；事实源在 XActionGroup::checkedAction，由组在缓存变化时同步，脱离组清位）。 */
    uint16_t     m_visible                : 1; /**< 是否可见（对标 QAction::visible）。 */
    uint16_t     m_separator              : 1; /**< 是否为分隔条（对标 QAction::separator）。 */
    uint16_t     m_iconVisibleInMenu      : 1; /**< 菜单中是否显示图标（对标 QAction::iconVisibleInMenu）。 */
    uint16_t     m_shortcutVisibleInContextMenu : 1; /**< 上下文菜单中是否显示快捷键（对标 QAction::shortcutVisibleInContextMenu）。 */
    uint16_t     m_fontSet                : 1; /**< 是否经 setFont 显式设置过字体（对标 QActionPrivate::fontSet，qaction_p.h:82；QToolButton 据此决定是否把动作字体镜像到按钮）。 */
    uint16_t     m_reserved               : 3; /**< 保留位。 */
    uint32_t     m_associatedObjectCount; /**< 当前展示本动作的动作容器数（对标
                                               QActionPrivate::associatedObjects 的
                                               非空判定；由 XMenu/XToolBar 在动作
                                               列表 add/remove 时维护，0=无容器展示）。
                                               **尾部追加字段**：不得前移（既有字段
                                               布局不变）。 */
} XAction;

/* ==================== 类初始化与生命周期 ==================== */

/**
 * @brief      初始化并返回 XAction 类的共享虚函数表。
 * @return     类共享的 XVtable 指针；虚表创建或注册失败时返回 NULL。
 * @note       返回指针具有静态生命周期，调用方不得释放、修改或保存为
 *             可写的派生虚表。
 */
XVtable* XAction_class_init(void);

/**
 * @brief      默认初始化嵌入式 XAction 对象（对标 QAction 默认构造）。
 * @details    初始化 XObject 基类并设置默认属性值：enabled/visible=true、
 *             priority=XActionPriority_Normal、
 *             menuRole=XActionMenuRole_TextHeuristicRole，文本族为空、
 *             checkable/checked/separator 等为 false、data 为 NULL。
 * @param      self 待初始化的可写对象存储；不可为 NULL，且必须尚未初始化。
 * @return     无返回值；self 不满足初始化前提时调用方不得继续使用对象。
 * @note       init 不分配 self；初始化后的栈/外部存储对象应使用
 *             XClassDeinit，堆对象应使用 XClassDelete。
 */
void XAction_init(XAction* self);

/**
 * @brief      带父对象与初始文本的初始化重载（对标 QAction 构造）。
 * @details    在默认初始化基础上建立与 parent 的父子关系（parent 释放
 *             时级联释放本堆对象，栈对象仅 deinit）并以 UTF-8 文本作为
 *             初始主文本。
 * @param      self 待初始化的可写对象存储；不可为 NULL，且必须尚未初始化。
 * @param      parent 父对象借用指针；可为 NULL，动作不取得其所有权。
 * @param      utf8Text 初始文本；按 UTF-8 解码，可为 NULL 表示空文本，
 *             函数复制内容，返回后不保留调用方缓冲。
 * @return     无返回值；self 不满足初始化前提时调用方不得继续使用对象。
 */
void XAction_init_2(XAction* self, XObject* parent, const char* utf8Text);

/**
 * @brief      使用默认内存类型创建并初始化动作对象（对标 QAction 默认
 *             构造）。
 * @return     新建的已初始化对象指针；分配失败返回 NULL。成功返回的
 *             对象由调用方拥有，必须使用 XClassDelete 释放。
 */
XAction* XAction_create(void);

/**
 * @brief      使用指定内存类型创建并初始化动作对象（对标 QAction 构造）。
 * @param      memory 对象分配所使用的 XMemoryType；只影响对象分配与释放。
 * @param      parent 父对象借用指针；可为 NULL，函数不取得其所有权。
 * @param      utf8Text 初始文本；按 UTF-8 解码，可为 NULL 表示空文本。
 * @return     新建的已初始化对象指针；分配或初始化失败返回 NULL。成功
 *             返回的堆对象由调用方拥有，必须使用 XClassDelete
 *             释放。
 */
XAction* XAction_create_ex(XMemoryType memory, XObject* parent,
                           const char* utf8Text);

/**
 * @brief      拷贝创建动作对象（对标 QAction 值语义拷贝）。
 * @param      other 源动作对象借用指针；不可为 NULL。
 * @return     新建的已初始化对象指针；分配失败或 other 为 NULL 时返回
 *             NULL。成功返回的堆对象由调用方拥有，必须使用
 *             XClassDelete 释放。
 * @note       只复制属性字段，不复制信号连接与父子关系（XObject 基类
 *             无拷贝语义）。
 */
XAction* XAction_create_copy(const XAction* other);

/**
 * @brief      移动创建动作对象（资源所有权转移）。
 * @param      other 源动作对象借用指针；不可为 NULL，移动后其属性字段
 *             复位为默认值，仍可由创建者按分配方式释放。
 * @return     新建的已初始化对象指针；分配失败或 other 为 NULL 时返回
 *             NULL。成功返回的堆对象由调用方拥有，必须使用
 *             XClassDelete 释放。
 */
XAction* XAction_create_move(XAction* other);

/* 复制/移动统一使用全局 XClassCopy/XClassMove（经虚表分派到 VXAction_copy/
 * VXAction_move），本类不再单独声明 *_copy_base/*_move_base 宏。 */

/* ==================== 文本族属性（对标 QAction） ==================== */

/**
 * @brief      获取动作主文本的拷贝（对标 QAction::text）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置文本时返回 NULL。
 */
XString* XAction_text(const XAction* self);

/**
 * @brief      获取动作主文本的内部借用指针（对标 QAction::text 的只读
 *             访问）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；self 为 NULL 或未设置文本时返回 NULL。
 *             返回指针不能释放、不能修改，生命周期与 self 及下一次文本
 *             修改前的对象状态相关。
 */
const XString* XAction_text_const(const XAction* self);

/**
 * @brief      设置动作主文本（对标 QAction::setText）。
 * @details    深拷贝 text，不取得调用方字符串所有权；内容真正变化时
 *             替换并发射 changed 信号。XString 内容按 UTF-16 代码单元
 *             处理。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      text 源文本借用指针；可为 NULL 表示空文本，函数返回后
 *             调用方仍可释放或修改源对象。
 * @return     无返回值；内存分配失败或 self 为 NULL 时保持原文本不变。
 */
void XAction_setText(XAction* self, const XString* text);

/**
 * @brief      使用 UTF-8 字符串设置动作主文本（UTF-8 兼容重载）。
 * @details    utf8 按 UTF-8 解码为 XString 后转发 XAction_setText；函数
 *             复制解码结果，返回后不保留调用方字符缓冲区。NULL 按空
 *             文本处理。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 字符串；可为 NULL 表示空文本。
 * @return     无返回值；解码或内存分配失败时保持原文本不变。
 */
void XAction_setText_2(XAction* self, const char* utf8);

/**
 * @brief      获取图标文本的拷贝（对标 QAction::iconText）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置时返回 NULL。
 */
XString* XAction_iconText(const XAction* self);

/**
 * @brief      获取图标文本的内部借用指针。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改。
 */
const XString* XAction_iconText_const(const XAction* self);

/**
 * @brief      设置图标文本（对标 QAction::setIconText）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      text 源文本借用指针；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setIconText(XAction* self, const XString* text);

/**
 * @brief      使用 UTF-8 字符串设置图标文本（UTF-8 兼容重载）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 字符串；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setIconText_2(XAction* self, const char* utf8);

/**
 * @brief      获取工具提示的拷贝（对标 QAction::toolTip）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置时返回 NULL。
 */
XString* XAction_toolTip(const XAction* self);

/**
 * @brief      获取工具提示的内部借用指针。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改。
 */
const XString* XAction_toolTip_const(const XAction* self);

/**
 * @brief      设置工具提示（对标 QAction::setToolTip）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      tip 源文本借用指针；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setToolTip(XAction* self, const XString* tip);

/**
 * @brief      使用 UTF-8 字符串设置工具提示（UTF-8 兼容重载）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 字符串；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setToolTip_2(XAction* self, const char* utf8);

/**
 * @brief      获取图标路径的拷贝（对标 QAction::icon；XGui §8.1 图标
 *             以路径字符串承载，故 icon() 返回路径文本）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置时返回 NULL。
 */
XString* XAction_icon(const XAction* self);

/**
 * @brief      获取图标路径的内部借用指针。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部路径借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改。
 */
const XString* XAction_icon_const(const XAction* self);

/**
 * @brief      设置图标路径（对标 QAction::setIcon）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      path 源路径借用指针；可为 NULL 表示清空图标。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setIcon(XAction* self, const XString* path);

/**
 * @brief      使用 UTF-8 字符串设置图标路径（UTF-8 兼容重载）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 路径；可为 NULL 表示清空图标。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setIcon_2(XAction* self, const char* utf8);

/**
 * @brief      获取状态栏提示的拷贝（对标 QAction::statusTip）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置时返回 NULL。
 */
XString* XAction_statusTip(const XAction* self);

/**
 * @brief      获取状态栏提示的内部借用指针。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改。
 */
const XString* XAction_statusTip_const(const XAction* self);

/**
 * @brief      设置状态栏提示（对标 QAction::setStatusTip）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      tip 源文本借用指针；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setStatusTip(XAction* self, const XString* tip);

/**
 * @brief      使用 UTF-8 字符串设置状态栏提示（UTF-8 兼容重载）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 字符串；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setStatusTip_2(XAction* self, const char* utf8);

/**
 * @brief      获取 What's This 帮助文本的拷贝（对标 QAction::whatsThis）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；self 为 NULL 或未设置时返回 NULL。
 */
XString* XAction_whatsThis(const XAction* self);

/**
 * @brief      获取 What's This 帮助文本的内部借用指针。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改。
 */
const XString* XAction_whatsThis_const(const XAction* self);

/**
 * @brief      设置 What's This 帮助文本（对标 QAction::setWhatsThis）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      text 源文本借用指针；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setWhatsThis(XAction* self, const XString* text);

/**
 * @brief      使用 UTF-8 字符串设置 What's This 帮助文本（UTF-8 兼容
 *             重载）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 字符串；可为 NULL 表示空文本。
 * @return     无返回值；内容真正变化时发射 changed 信号。
 */
void XAction_setWhatsThis_2(XAction* self, const char* utf8);

/* ============ 快捷键显示文本（形状差异，见头注「SP-07」） ============ */

/**
 * @brief      获取快捷键显示文本的拷贝（对标
 *             QAction::shortcut().toString(QKeySequence::NativeText)）。
 * @details    形状差异登记：Qt 存 QKeySequence、显示时格式化为文本；本类
 *             （XCore，不依赖 XGui/XKeySequence）直接存**已格式化的 UTF-8
 *             文本**。XMenu 用它做快捷键列宽实测与绘制（对齐
 *             qmenu.cpp:417-426 的 tabWidth 与 qmenu.cpp:1634-1644 的
 *             textAndAccel/reservedShortcutWidth）；**同时**由 XGui 层
 *             XMenu 把它作为动作快捷键声明解析（XKeySequence_fromString）
 *             并在菜单挂到菜单栏时登记 WindowShortcut/触发动作（见头注
 *             「SP-07」的 2026-12-08 契约更新）。XCore 自身仍不解析、不
 *             依赖 XGui。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须 XClassDelete；
 *             self 为 NULL 或未设置快捷键文本时返回 NULL。
 */
XString* XAction_shortcutText(const XAction* self);

/**
 * @brief      获取快捷键显示文本的内部借用指针（显示路径零拷贝读取用）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部文本借用指针；未设置或 self 为 NULL 时返回 NULL，不得
 *             释放或修改，生命周期与 self 及下一次设置调用相关。
 */
const XString* XAction_shortcutText_const(const XAction* self);

/**
 * @brief      设置快捷键显示文本（UTF-8 兼容入口）。
 * @details    形状差异登记见 XAction_shortcutText 与头注「SP-07」：本类只存
 *             文本；解析成按键序列/登记快捷键/触发激活由 XGui 层 XMenu 承担
 *             （对标 QAction::setShortcut + QShortcutMap；XCore 仍不依赖
 *             XGui）。内容真正变化时替换并发射 changed 信号（对齐 QAction::
 *             setShortcut 的 changed 通知面；XMenu 的快捷键列宽与按键登记
 *             均随该信号重同步）。NULL 或空串 = 清空快捷键列与按键登记。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      utf8 以 '\0' 结尾的 UTF-8 显示文本；可为 NULL 表示清空。
 * @return     无返回值；解码或内存分配失败时保持原文本不变。
 */
void XAction_setShortcutText_utf8(XAction* self, const char* utf8);

/* ==================== 字体（对标 QAction::font） ==================== */

/**
 * @brief      获取动作字体的副本（对标 QAction::font，qaction.cpp:437-441）。
 * @details    Qt 返回 `d->font` 的 QFont 值拷贝；本库 XFont 值拷贝共享家族
 *             串，故按 XWidget_font 的既有契约返回独立副本。未 setFont 时
 *             返回 XFont 缺省构造（Qt 口径：属性缺省是应用默认字体）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     字体副本；self 为 NULL 时返回缺省构造字体。调用方使用后
 *             必须 XClassDeinit（与 XWidget_font 相同的深拷贝契约）。
 */
XFont XAction_font(const XAction* self);

/**
 * @brief      设置动作字体（对标 QAction::setFont，qaction.cpp:426-435）。
 * @details    与 Qt 逐行同口径：
 *             ```
 *             if (d->font == font) return;   // 同值早退，且**不**置 fontSet
 *             d->fontSet = true;
 *             d->font = font;
 *             d->sendDataChanged();
 *             ```
 *             ——同值调用（含「从未 setFont 时传入与缺省等价的字体」）严格
 *             早退、不置显式位、不发 changed；真正变化才置 m_fontSet 并发
 *             changed。changed 是 QToolButton 等消费方重新镜像字体的唯一
 *             触发点（qtoolbutton.cpp:435-437 的 ActionChanged ⇒
 *             setDefaultAction ⇒ `if (fontSet) setFont(font())`）。
 * @param      self 待修改的动作对象；可为 NULL 或 font 为 NULL 时不执行。
 * @param      font 源字体借用指针；函数深拷贝，返回后调用方可释放/修改。
 * @return     无返回值。
 */
void XAction_setFont(XAction* self, const XFont* font);

/**
 * @brief      查询动作字体是否经 setFont 显式设置过（对标
 *             QActionPrivate::fontSet，qaction_p.h:82）。
 * @details    Qt 无公开 isFontSet，QToolButton::setDefaultAction 直接读私有
 *             `action->d_func()->fontSet` 决定是否 `setFont(action->font())`
 *             （qtoolbutton.cpp:952-953）。本库无私有访问，故公开该查询供
 *             XGui 层按同一判据镜像：未显式设置 ⇒ 不动按钮自有字体。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     已显式设置返回 true；self 为 NULL 或从未 setFont 返回 false。
 */
bool XAction_isFontSet(const XAction* self);

/* ==================== 选中状态（对标 QAction） ==================== */

/**
 * @brief      查询动作是否可选中（对标 QAction::isCheckable）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     可选中返回 true；self 为 NULL 或不可选中返回 false。
 */
bool XAction_isCheckable(const XAction* self);

/**
 * @brief      设置动作是否可选中（对标 QAction::setCheckable）。
 * @details    状态真正变化时发射 changed 与 checkableChanged(bool)；按 Qt
 *             语义保留 m_checked 原始位不变（isChecked 需可选中才为 true），
 *             不隐式清除选中位。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      checkable true 表示允许选中，false 表示禁止选中。
 * @return     无返回值；self 为 NULL 时保持所有对象状态不变。
 */
void XAction_setCheckable(XAction* self, bool checkable);

/**
 * @brief      查询动作当前是否选中（对标 QAction::isChecked）。
 * @details    与 Qt 一致：只有可选中动作才返回 true。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     当前选中状态；self 为 NULL、不可选中或未选中时返回 false。
 */
bool XAction_isChecked(const XAction* self);

/**
 * @brief      设置动作选中状态（对标 QAction::setChecked）。
 * @details    只有可选中动作接受状态变更；状态真正变化时发射 changed 与
 *             toggled(bool)。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      checked 目标选中状态。
 * @return     无返回值；动作不可选中、状态未变化或 self 为 NULL 时，原
 *             状态保持不变且不重复发射信号。
 */
void XAction_setChecked(XAction* self, bool checked);

/**
 * @brief      反转动作选中状态（对标 QAction::toggle）。
 * @param      self 待操作的动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值；不可选中动作不改变状态；状态变化时发射 toggled。
 */
void XAction_toggle(XAction* self);

/* ==================== 启用/可见（对标 QAction） ==================== */

/**
 * @brief      查询动作有效启用状态（对标 QAction::isEnabled）。
 * @details    返回有效启用值；按 Qt 语义，动作不可见时有效启用被强制为
 *             false。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     有效启用状态；self 为 NULL 时返回 false。
 */
bool XAction_isEnabled(const XAction* self);

/**
 * @brief      设置动作显式启用状态（对标 QAction::setEnabled）。
 * @details    记录显式目标值并重算有效启用状态；有效状态真正变化时发射
 *             changed 与 enabledChanged(bool)。
 *             与 Qt 6.8 qaction.cpp:940-951 同口径：
 *             - 显式值相同且已显式设置过时早退，不重复通知；
 *             - 所属组被禁用时，显式启用**不会**立即生效（组禁用优先，
 *               `b && !byGroup && group && !group->isEnabled()`）；
 *               组重新启用后按显式值恢复；
 *             - 动作不可见时显式启用同样被强制为禁用。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      enabled true 表示启用，false 表示禁用。
 * @return     无返回值；self 为 NULL 时保持所有对象状态不变。
 */
void XAction_setEnabled(XAction* self, bool enabled);

/**
 * @brief      清除显式启用设置，恢复到默认启用（对标 QAction::resetEnabled）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值；有效状态变化时发射 changed 与 enabledChanged。
 */
void XAction_resetEnabled(XAction* self);

/**
 * @brief      便捷禁用接口（对标 QAction::setDisabled）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      disabled true 表示禁用，false 表示启用。
 * @return     无返回值；等价于 XAction_setEnabled(self, !disabled)。
 */
void XAction_setDisabled(XAction* self, bool disabled);

/**
 * @brief      查询动作是否可见（对标 QAction::isVisible）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     可见返回 true；self 为 NULL 时返回 false。
 */
bool XAction_isVisible(const XAction* self);

/**
 * @brief      设置动作是否可见（对标 QAction::setVisible）。
 * @details    可见性变化会联动重算有效启用状态（不可见则强制禁用），并
 *             发射 visibleChanged；有效启用变化时同时发射 changed 与
 *             enabledChanged。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      visible true 表示可见，false 表示不可见。
 * @return     无返回值；self 为 NULL 时保持所有对象状态不变。
 */
void XAction_setVisible(XAction* self, bool visible);

/* ==================== 动作组回指（对标 QAction::actionGroup） ==================== */

/**
 * @brief      查询动作所属的动作组（对标 QAction::actionGroup，
 *             qaction.cpp:493-497）。
 * @details    回指与 QActionPrivate::group（qaction_p.h:55，QPointer）同口径：
 *             动作加入 XActionGroup 时由组写入，removeAction / 组析构时
 *             由组置空。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     所属组借用指针；未加入任何组或 self 为 NULL 时返回 NULL。
 *             返回指针归 XActionGroup 所有，调用方不得释放；组析构后
 *             该动作的回指由组自动清空，不会悬垂。
 */
struct XActionGroup* XAction_actionGroup(const XAction* self);

/**
 * @brief      绑定/解绑动作组回指并联动重算启用态（框架内部接口）。
 * @details    唯一调用方为 XGui 层 XActionGroup（addAction / removeAction）；
 *             组析构走不发射信号的 XAction_detachGroupQuiet。
 *             对齐 qactiongroup.cpp:127-137 的加入流程与
 *             QActionPrivate::group 的 QPointer 自动置空语义：
 *             - group 非 NULL：记录回指与组状态缓存（enabled/exclusion
 *               策略/组选中位），按 `setEnabled(groupEnabled, byGroup=true)`
 *               裁决有效启用态（显式启用过的成员以显式值为准，见
 *               XAction_setEnabledByGroup）；回指真正变化时发射 changed
 *               （对齐 addAction 的 sendDataChanged）。
 *             - group 为 NULL：解除回指与全部组状态缓存，**启用态保持
 *               现状**——逐字对齐 Qt 6.8 QActionGroup::removeAction
 *               （qactiongroup.cpp:184-195：只断连接与清 `group` 回指，
 *               不调用 setEnabled；本机 Qt 6.8.3 探针实测：组禁用期间
 *               移除成员后成员保持禁用）。〔2026-11-23 C1 起撤销原
 *               「按无组重算启用态」的 XGui 扩展，恢复 Qt 语义〕
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      group 目标组借用指针；可为 NULL 表示脱离组。
 * @param      groupEnabled group 非 NULL 时该组当前的 enabled 值（组状态
 *             的事实源在 XActionGroup，本类只缓存）。
 * @param      groupExclusive group 非 NULL 时该组 exclusionPolicy 是否为
 *             Exclusive（P0-38 反选守卫缓存；仅 Exclusive 为真，
 *             ExclusiveOptional 不设守卫——Qt qaction.cpp:1093-1099 只对
 *             Exclusive 拒绝反选）。
 * @param      groupChecked group 非 NULL 时该组 checkedAction() 是否为本
 *             动作（守卫的另一半条件，对标 qaction.cpp:1095-1097）。
 * @return     无返回值；有效启用状态真正变化时发射 changed 与
 *             enabledChanged(bool)。
 * @note       本函数不改变 group 的成员表；加入/移除成员仍由
 *             XActionGroup_addAction / XActionGroup_removeAction 负责。
 */
void XAction_bindGroup(XAction* self, struct XActionGroup* group,
                       bool groupEnabled, bool groupExclusive,
                       bool groupChecked);

/**
 * @brief      组路径同步「组策略为 Exclusive」缓存位（框架内部接口，
 *             P0-38 反选守卫）。
 * @details    唯一调用方为 XGui 层 XActionGroup（setExclusionPolicy /
 *             setExclusive 策略变化时逐成员下发）。组状态的事实源在
 *             XActionGroup，本类只缓存（同 m_groupEnabled 的「XCore 不
 *             反向依赖 XGui」模式）；缓存写入不发射任何信号（Qt 的策略
 *             变化也不通知成员，守卫在 activate 时即时生效）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      exclusive 组当前策略是否为 Exclusive。
 * @return     无返回值。
 */
void XAction_setGroupExclusiveByGroup(XAction* self, bool exclusive);

/**
 * @brief      组路径同步「组当前选中动作是本动作」缓存位（框架内部接口，
 *             P0-38 反选守卫的另一半）。
 * @details    唯一调用方为 XGui 层 XActionGroup：其选中缓存
 *             （对标 qactiongroup.cpp:296-301 的 d->current）写入/清空时，
 *             对新旧选中动作各下发一次（旧位清 0、新位置 1）。缓存写入
 *             不发射任何信号；守卫条件在 XAction_activate 里与本动作自身
 *             的 m_checked、m_groupExclusive 合取（对标 qaction.cpp:
 *             1092-1099：`checked && group && policy==Exclusive &&
 *             group->checkedAction()==this`）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      checked 本动作是否为组当前选中动作。
 * @return     无返回值。
 */
void XAction_setGroupCheckedByGroup(XAction* self, bool checked);

/**
 * @brief      组路径设置启用状态（框架内部接口，对标
 *             QActionPrivate::setEnabled(b, byGroup=true)）。
 * @details    不写入显式启用位（显式位只由 XAction_setEnabled 记录）；
 *             裁决顺序与 Qt 6.8 qaction.cpp:940-951 一致：
 *             ① 动作不可见时强制禁用；
 *             ② 组传入「启用」时，若动作显式设置过启用态，则按显式值
 *                裁决（显式禁用的成员不会被组启用覆盖）；
 *             ③ 组传入「禁用」一律生效（显式启用不豁免组禁用）。
 *             同时把入参同步到「组 enabled」缓存位——唯一调用方
 *             （XActionGroup_setEnabled / addAction）传入的正是组状态，
 *             非组路径的 XAction_setEnabled 与 XAction_activate 依赖该
 *             缓存判定组禁用。组路径不写显式启用位。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      enabled 组目标启用状态。
 * @return     无返回值；有效状态变化时发射 changed 与 enabledChanged。
 */
void XAction_setEnabledByGroup(XAction* self, bool enabled);

/**
 * @brief      静默解除组回指（框架内部接口，仅供 XActionGroup 析构使用）。
 * @details    只清回指与组状态缓存（enabled/exclusive/checked），**不重算
 *             有效启用态**：对标 Qt 6.8 `QActionGroup::~QActionGroup()
 *             = default`（gui/kernel/qactiongroup.cpp:114）——组析构只由
 *             QPointer<QActionGroup>（qaction_p.h:55）自动清回指，成员
 *             的 enabled 保持组生前的现状（组禁用期间被禁用的成员在组
 *             析构后仍禁用）。旧实现按「无组」重算 enabled=true 属 XGui
 *             扩展，已撤销。
 *             **不发射任何信号**——组析构期间若发射 changed/enabledChanged，
 *             外部槽可能重入组操作（删动作/改成员表）导致迭代失效，
 *             故此处与 Qt QPointer 的自动置空一样保持静默。
 *             显式 removeAction 走 XAction_bindGroup（带通知）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
void XAction_detachGroupQuiet(XAction* self);

/* ==================== 其它属性（对标 QAction） ==================== */

/**
 * @brief      查询是否为分隔条（对标 QAction::isSeparator）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     是分隔条返回 true；self 为 NULL 时返回 false。
 */
bool XAction_isSeparator(const XAction* self);

/**
 * @brief      设置是否为分隔条（对标 QAction::setSeparator）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      separator true 表示分隔条，false 表示普通动作。
 * @return     无返回值；状态真正变化时发射 changed 信号。
 */
void XAction_setSeparator(XAction* self, bool separator);

/**
 * @brief      查询动作优先级（对标 QAction::priority）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     优先级枚举值；self 为 NULL 时返回 XActionPriority_Normal。
 */
XActionPriority XAction_priority(const XAction* self);

/**
 * @brief      设置动作优先级（对标 QAction::setPriority）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      priority 目标优先级枚举值。
 * @return     无返回值；值真正变化时发射 changed 信号。
 */
void XAction_setPriority(XAction* self, XActionPriority priority);

/**
 * @brief      查询动作菜单角色（对标 QAction::menuRole）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     菜单角色枚举值；self 为 NULL 时返回
 *             XActionMenuRole_TextHeuristicRole。
 */
XActionMenuRole XAction_menuRole(const XAction* self);

/**
 * @brief      设置动作菜单角色（对标 QAction::setMenuRole）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      role 目标菜单角色枚举值。
 * @return     无返回值；值真正变化时发射 changed 信号。
 */
void XAction_setMenuRole(XAction* self, XActionMenuRole role);

/**
 * @brief      查询菜单中是否显示图标（对标 QAction::isIconVisibleInMenu）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     显示图标返回 true；self 为 NULL 时返回 false。
 */
bool XAction_isIconVisibleInMenu(const XAction* self);

/**
 * @brief      设置菜单中是否显示图标（对标 QAction::setIconVisibleInMenu）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      visible true 显示图标，false 隐藏图标。
 * @return     无返回值；状态真正变化时发射 changed 信号。
 */
void XAction_setIconVisibleInMenu(XAction* self, bool visible);

/**
 * @brief      查询上下文菜单中是否显示快捷键（对标
 *             QAction::isShortcutVisibleInContextMenu）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     显示快捷键返回 true；self 为 NULL 时返回 false。
 */
bool XAction_isShortcutVisibleInContextMenu(const XAction* self);

/**
 * @brief      设置上下文菜单中是否显示快捷键（对标
 *             QAction::setShortcutVisibleInContextMenu）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      show true 显示快捷键，false 隐藏。
 * @return     无返回值；状态真正变化时发射 changed 信号。
 */
void XAction_setShortcutVisibleInContextMenu(XAction* self, bool show);

/* ==================== 用户数据（对标 QAction::data） ==================== */

/**
 * @brief      查询动作用户数据（对标 QAction::data）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     内部数据借用指针；未设置或 self 为 NULL 时返回 NULL。返回
 *             指针归动作对象所有，调用方不得释放。
 */
XVariant* XAction_data(const XAction* self);

/**
 * @brief      设置动作用户数据（对标 QAction::setData）。
 * @details    默认拷贝语义：内部经 XVariant_create_copy 深拷贝 data，
 *             调用者保留原指针所有权并自行释放；动作对象拥有写入后的
 *             副本，并在替换或清空时释放旧值（Qt 为 QVariant 值拷贝）。
 *             数据真正变化时发射 changed 信号；需要转移所有权请使用
 *             XAction_setData_move。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      data 新数据；按拷贝语义借用，可为 NULL 表示清空。
 * @return     无返回值；self 为 NULL 或拷贝失败时保持原数据不变。
 */
void XAction_setData(XAction* self, const XVariant* data);

/**
 * @brief      设置动作用户数据的移动版本（对标 QAction::setData）。
 * @details    _move 后缀为所有权转移语义：释放旧数据并直接接管新 data
 *             指针，调用者此后不得再访问或释放该指针；仅需拷贝时使用
 *             XAction_setData。指针发生变化时发射 changed 信号。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      data 新数据指针；所有权转移给动作对象，可为 NULL 表示
 *             清空。
 * @return     无返回值；self 为 NULL 时保持原数据不变。
 */
void XAction_setData_move(XAction* self, XVariant* data);

/* ==================== 关联控件计数（框架内部接口） ==================== */

/**
 * @brief      登记一个展示本动作的动作容器（关联计数 +1）。
 * @details    对标 Qt QActionPrivate::associatedObjects 的登记面
 *             （QWidget::insertAction 调用 addAssociatedWidget）的**计数形态**。
 *             唯一动机是复刻 QMenu::clear 的删除判据
 *             （qmenu.cpp:2216-2225：`acts[i]->parent() == this &&
 *             acts[i]->d_func()->associatedObjects.isEmpty()` 才 delete）——
 *             XAction 位于 XCore，不保存 XGui 控件指针，故只记录非空/数量。
 *             **当前维护点**：XMenu（add/insert/remove/clear）、
 *             XToolBar（add/insert/remove/clear）、XWidget 通用动作列表
 *             （insert/remove/deinit）与 XMenuBar（add/insert/remove/
 *             clear/deinit）的动作列表。四类容器对同一动作各登记一次。
 *             调用方必须与 XAction_removeAssociatedObject 成对，
 *             同一容器对同一动作只登记一次。
 * @param      self 目标动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值；计数饱和于 UINT32_MAX。
 */
void XAction_addAssociatedObject(XAction* self);

/**
 * @brief      注销一个展示本动作的动作容器（关联计数 -1，下限 0）。
 * @details    与 XAction_addAssociatedObject 成对；不得重复注销
 *             （重复调用在 0 处饱和，不产生负数）。
 * @param      self 目标动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
void XAction_removeAssociatedObject(XAction* self);

/**
 * @brief      查询当前展示本动作的动作容器数。
 * @details    对标 QActionPrivate::associatedObjects.size()（Qt 只消费
 *             isEmpty()）；0 表示没有任何动作容器展示本动作。
 * @param      self 目标动作对象；可为 NULL。
 * @return     关联计数；self 为 NULL 时返回 0。
 */
uint32_t XAction_associatedObjectCount(const XAction* self);

/* ==================== 菜单关联（对标 QAction::menu/setMenu） ==================== */

/**
 * @brief      查询关联的弹出菜单（对标 QAction::menu）。
 * @param      self 动作对象的借用指针；可为 NULL。
 * @return     关联菜单借用指针；未设置或 self 为 NULL 时返回 NULL。返回
 *             指针归菜单所有，调用方不得释放。
 */
XMenu* XAction_menu(const XAction* self);

/**
 * @brief      关联一个弹出菜单（对标 QAction::setMenu）。
 * @details    仅保存菜单借用指针，不取得所有权；菜单销毁时本动作自动
 *             解除关联。该关联用于菜单项的子菜单入口（XMenu_addMenu）。
 * @param      self 待修改的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      menu 目标菜单借用指针；可为 NULL 表示解除关联。
 * @return     无返回值；指针变化时发射 changed 信号。
 */
void XAction_setMenu(XAction* self, XMenu* menu);

/* ==================== 激活行为（对标 QAction） ==================== */

/**
 * @brief      触发动作（对标 QAction::trigger）。
 * @details    等价于 XAction_activate(self, XActionEvent_Trigger)：显式
 *             禁用时忽略触发；可选中动作先翻转 checked（发 toggled/
 *             changed），再发射 triggered(bool)。
 * @param      self 待触发的动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
void XAction_trigger(XAction* self);

/**
 * @brief      高亮动作（对标 QAction::hover）。
 * @details    等价于 XAction_activate(self, XActionEvent_Hover)：发射
 *             hovered 信号。
 * @param      self 待高亮的动作对象；可为 NULL，NULL 时不执行操作。
 * @return     无返回值。
 */
void XAction_hover(XAction* self);

/**
 * @brief      激活动作（对标 QAction::activate）。
 * @param      self 待激活的动作对象；可为 NULL，NULL 时不执行操作。
 * @param      event 激活事件类型：XActionEvent_Trigger 或
 *             XActionEvent_Hover。
 * @return     无返回值。
 */
void XAction_activate(XAction* self, XActionEvent event);

/* ==================== 信号（对标 QAction signals） ==================== */

/**
 * @brief      发射 changed 信号（对标 QAction::changed）。
 * @details    文本族、data、checkable、enabled、visible、separator、
 *             priority、menuRole 等属性变化时发射，无参数。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @return     不透明的 changed 信号标识；返回值不指向可释放对象，也不得
 *             解引用。
 */
void* XAction_changed_signal(XAction* self);

/**
 * @brief      发射 enabledChanged(bool) 信号（对标 QAction::enabledChanged）。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @param      enabled 新的有效启用状态。
 * @return     不透明的 enabledChanged 信号标识。
 */
void* XAction_enabledChanged_signal(XAction* self, bool enabled);

/**
 * @brief      发射 checkableChanged(bool) 信号（对标 QAction::checkableChanged）。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @param      checkable 新的可选中状态。
 * @return     不透明的 checkableChanged 信号标识。
 */
void* XAction_checkableChanged_signal(XAction* self, bool checkable);

/**
 * @brief      发射 visibleChanged 信号（对标 QAction::visibleChanged）。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @return     不透明的 visibleChanged 信号标识。
 */
void* XAction_visibleChanged_signal(XAction* self);

/**
 * @brief      发射 triggered(bool) 信号（对标 QAction::triggered）。
 * @details    trigger 时发射；可选中动作的 bool 参数为翻转后的选中状态。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @param      checked 触发完成后的选中状态。
 * @return     不透明的 triggered 信号标识。
 */
void* XAction_triggered_signal(XAction* self, bool checked);

/**
 * @brief      发射 hovered 信号（对标 QAction::hovered）。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @return     不透明的 hovered 信号标识。
 */
void* XAction_hovered_signal(XAction* self);

/**
 * @brief      发射 toggled(bool) 信号（对标 QAction::toggled）。
 * @details    可选中动作选中状态变化时发射。
 * @param      self 发射信号的动作对象；可为 NULL。
 * @param      checked 新的选中状态。
 * @return     不透明的 toggled 信号标识。
 */
void* XAction_toggled_signal(XAction* self, bool checked);

#endif /* XACTION_ON */

#ifdef __cplusplus
}
#endif

#endif /* XACTION_H */
