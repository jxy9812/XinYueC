/**
 * @file       XDialogButtonBox.h
 * @brief      XDialogButtonBox 对话框按钮排布控件（对标 Qt 6.8
 *             QDialogButtonBox 全部公共 API）。
 * @details    功能范围：
 *             - ButtonRole 枚举（InvalidRole..NRoles，数值对齐）；
 *             - StandardButton 位标志（Ok..RestoreDefaults，**位值与
 *               Qt 逐项一致**，含 FirstButton/LastButton）；
 *             - ButtonLayout 枚举（Win/Mac/Kde/Gnome/Android，数值对齐；
 *               排布**按生效布局策略的角色序表分派**：策略缺省取自平台
 *               判定（Win32→WinLayout、macOS→MacLayout、KDE 桌面→
 *               KdeLayout、GNOME 桌面→GnomeLayout、Android→
 *               AndroidLayout、其余回落 WinLayout），可经 setLayoutPolicy
 *               显式覆盖；orientation 区分横/纵排——横排与纵排是**两张
 *               不同的角色序表**（对标 Qt QPlatformDialogHelper::
 *               buttonRoleLayouts[orientation==Vertical][policy]）；
 *             - addButton 三重载（控件+角色 / 文本+角色创建
 *               QPushButton / 标准按钮枚举）；removeButton/clear；
 *             - buttons/buttonRole/setStandardButtons/standardButtons/
 *               standardButton/button(standard)；
 *             - setCenterButtons/centerButtons；
 *             - 信号：clicked(button)/accepted/helpRequested/rejected
 *               （标准按钮按角色自动发射 accepted/rejected）。
 *             标准按钮文本（中文）：确定/保存/全部保存/打开/是/全部是/
 *             否/全部否/中止/重试/忽略/关闭/取消/放弃/帮助/应用/重置/
 *             恢复默认（对标 Qt 中文翻译风格）。
 * @note       模块总开关 XDIALOGBUTTONBOX_ON 定义于 XGuiConfig.h；=0 时
 *             裁剪全部公共 API。依赖 XWIDGET_ON、XPUSHBUTTON_ON。
 * @author     XinYueC 团队
 */
#ifndef XDIALOGBUTTONBOX_H
#define XDIALOGBUTTONBOX_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XWidget.h"
#if XPUSHBUTTON_ON
#include "XPushButton.h"
#endif

#if XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON

/** @brief 按钮角色（对标 QDialogButtonBox::ButtonRole，数值一致）。
 *         单值使用，不按位组合。 */
typedef enum XDialogButtonBoxRole
{
    XDialogButtonBoxRole_InvalidRole = -1,    /**< 无效角色（查询非成员
                                                   按钮时的返回值）。 */
    XDialogButtonBoxRole_AcceptRole = 0,      /**< 接受：点击自动发射
                                                   accepted。 */
    XDialogButtonBoxRole_RejectRole = 1,      /**< 拒绝：点击自动发射
                                                   rejected。 */
    XDialogButtonBoxRole_DestructiveRole = 2, /**< 破坏性（不可恢复操作）。 */
    XDialogButtonBoxRole_ActionRole = 3,      /**< 普通动作（无自动信号）。 */
    XDialogButtonBoxRole_HelpRole = 4,        /**< 帮助：点击自动发射
                                                   helpRequested。 */
    XDialogButtonBoxRole_YesRole = 5,         /**< 是：点击自动发射
                                                   accepted。 */
    XDialogButtonBoxRole_NoRole = 6,          /**< 否：点击自动发射
                                                   rejected。 */
    XDialogButtonBoxRole_ResetRole = 7,       /**< 重置（无自动信号）。 */
    XDialogButtonBoxRole_ApplyRole = 8,       /**< 应用（无自动信号）。 */
    XDialogButtonBoxRole_NRoles = 9           /**< 角色个数上界（不含
                                                   InvalidRole）。 */
} XDialogButtonBoxRole;

/** @brief 标准按钮位标志（对标 QDialogButtonBox::StandardButton，
 *         位值逐项一致；可按位组合传 setStandardButtons）。 */
typedef enum XDialogButtonBoxStandardButton
{
    XDialogButtonBoxStandard_NoButton = 0x00000000,        /**< 无按钮（掩码 0）。 */
    XDialogButtonBoxStandard_Ok = 0x00000400,              /**< 确定。 */
    XDialogButtonBoxStandard_Save = 0x00000800,            /**< 保存。 */
    XDialogButtonBoxStandard_SaveAll = 0x00001000,         /**< 全部保存。 */
    XDialogButtonBoxStandard_Open = 0x00002000,            /**< 打开。 */
    XDialogButtonBoxStandard_Yes = 0x00004000,             /**< 是。 */
    XDialogButtonBoxStandard_YesToAll = 0x00008000,        /**< 全部是。 */
    XDialogButtonBoxStandard_No = 0x00010000,              /**< 否。 */
    XDialogButtonBoxStandard_NoToAll = 0x00020000,         /**< 全部否。 */
    XDialogButtonBoxStandard_Abort = 0x00040000,           /**< 中止。 */
    XDialogButtonBoxStandard_Retry = 0x00080000,           /**< 重试。 */
    XDialogButtonBoxStandard_Ignore = 0x00100000,          /**< 忽略。 */
    XDialogButtonBoxStandard_Close = 0x00200000,           /**< 关闭。 */
    XDialogButtonBoxStandard_Cancel = 0x00400000,          /**< 取消。 */
    XDialogButtonBoxStandard_Discard = 0x00800000,         /**< 放弃。 */
    XDialogButtonBoxStandard_Help = 0x01000000,            /**< 帮助。 */
    XDialogButtonBoxStandard_Apply = 0x02000000,           /**< 应用。 */
    XDialogButtonBoxStandard_Reset = 0x04000000,           /**< 重置。 */
    XDialogButtonBoxStandard_RestoreDefaults = 0x08000000, /**< 恢复默认。 */
    XDialogButtonBoxStandard_FirstButton =
        XDialogButtonBoxStandard_Ok,                       /**< 位值下界（同 Ok）。 */
    XDialogButtonBoxStandard_LastButton =
        XDialogButtonBoxStandard_RestoreDefaults           /**< 位值上界（同
                                                                RestoreDefaults）。 */
} XDialogButtonBoxStandardButton;

/** @brief 按钮排布风格（对标 QDialogButtonBox::ButtonLayout，数值一致；
 *         Qt 的 `UnknownLayout = -1` 见 XDialogButtonBoxLayout_UnknownLayout）。
 *         单值使用，不按位组合。每种风格对应 Qt
 *         `QPlatformDialogHelper::buttonRoleLayouts` 的一张角色序表，
 *         且**横排与纵排各一张**（qdialogbuttonbox.cpp::layoutButtons →
 *         QPlatformDialogHelper::buttonLayout(orientation, policy)，
 *         qplatformdialoghelper.cpp:1021-1034）。排布按生效策略分派，
 *         未知/越界值回落 WinLayout（不崩）。 */
typedef enum XDialogButtonBoxLayout
{
    XDialogButtonBoxLayout_UnknownLayout = -1, /**< 未知布局（Qt
                                                   QPlatformDialogHelper::
                                                   UnknownLayout 同值；
                                                   排布回落 WinLayout）。 */
    XDialogButtonBoxLayout_WinLayout = 0,     /**< Windows 风格排布。 */
    XDialogButtonBoxLayout_MacLayout = 1,     /**< macOS 风格排布。 */
    XDialogButtonBoxLayout_KdeLayout = 2,     /**< KDE 风格排布。 */
    XDialogButtonBoxLayout_GnomeLayout = 3,   /**< GNOME 风格排布。 */
    XDialogButtonBoxLayout_AndroidLayout = 4  /**< Android 风格排布。 */
} XDialogButtonBoxLayout;

XCLASS_DEFINE_BEGING(XDialogButtonBox)
XCLASS_DEFINE_EXTEND_END(XDialogButtonBox, XWidget)

/**
 * @brief      XDialogButtonBox 控件对象；m_base 必须是第一个成员。
 */
typedef struct XDialogButtonBox
{
    XWidget m_base;           /**< 基类成员；必须是第一个。 */
    /* ---- 指针组（8 字节对齐，置顶） ---- */
    XVector* m_buttons;       /**< 成员按钮借用指针数组（XAbstractButton*）。 */
    XVector* m_roles;         /**< 与成员顺序一致的 role 数组（int）。 */
    XVector* m_standards;     /**< 与成员顺序一致的标准按钮值（int）。 */
    XVector* m_bridges;       /**< 成员桥接对象数组（XDBBridge*，拥有）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_orientation;    /**< 方向（XGuiOrientation 复用
                                 数值：1=水平 2=垂直；默认水平）。 */
    uint8_t m_center : 1;     /**< 按钮居中（默认 false 右对齐）。 */
    /** @brief 布局策略是否已被显式覆盖（setLayoutPolicy 置位；
     *         false 时按平台判定取值，见 XDialogButtonBox_layoutPolicy）。
     *  @note  **尾部追加**（结构体初值铁律）：新增字段一律本块末尾，
     *         否则位置初始化器与既有字段顺序串位。 */
    uint8_t m_layoutPolicyExplicit : 1;
    /* ---- 4 字节组（尾部追加） ---- */
    int m_layoutPolicy;       /**< 显式覆盖的布局策略（XDialogButtonBoxLayout
                                 值；仅 m_layoutPolicyExplicit 为真时有效）。
                                 int 全域记录原值，无截断（复核 P3-2）。 */
    /** @note  **不设"发射中按钮"字段**（2026-11-27 偏差收口）：旧
     *         m_dispatchingButton 让 clear() 对发射中的按钮走 deleteLater，
     *         与 Qt 的单一 `delete button` 路径（qdialogbuttonbox.cpp:642-657，:653 是 `delete button`，
     *         无 deleteLater、无发射态判断）不符，已删除。clear() 现在对
     *         全部按钮一律立即释放；clicked 槽内自删的安全性由发射方
     *         承担（Qt 用 QPointer 守卫，本框架的点击收尾路径其后不访问
     *         self，见 XDialogButtonBox.c 的 clear() 注）。桥接对象的
     *         派发态标记落在 XDBBridge::m_inDispatch（.c 内私有）。 */
    /* ---- 尾部追加（2026-12-04 SP-01 hiddenButtons 层） ---- */
    XVector* m_hidden;         /**< 隐藏成员表（拥有）：元素为 .c 内私有
                                    XDBHiddenButton（按钮/桥/角色/标准值）；
                                    Hide 时从四张平行表摘出记入本表，Show 时
                                    按原角色放回。对标 Qt
                                    QDialogButtonBoxPrivate::hiddenButtons
                                    （qdialogbuttonbox.cpp:706/:925-932）。 */
    int m_suppressHideTrack;   /**< 隐藏跟踪抑制计数（clear/deinit 摘表/删按钮
                                    期间自增，防止 Hide/Show 事件重入跟踪）。 */
    /* ---- 尾部追加（2026-12-10 buttons 含隐藏层 allButtons 视图） ---- */
    XVector* m_allButtons;     /**< 全量成员视图（拥有容器、借用元素）：可见
                                    成员（角色桶序，与 m_buttons 同序）+ 隐藏
                                    成员（m_hidden 登记序）**尾部追加**。对标
                                    Qt QDialogButtonBox::buttons() →
                                    QDialogButtonBoxPrivate::allButtons
                                    （qdialogbuttonbox.cpp:681-688：
                                    visibleButtons() + hiddenButtons 逐条
                                    push_back——成员 hide 后 buttons() **仍在
                                    列**）。由 xdb_syncAllButtons 在成员
                                    增删/隐藏/放回路径整体重建
                                    （XDialogButtonBox_buttons 返回本表借用
                                    指针），容量随成员数增长、随盒析构释放。 */
} XDialogButtonBox;

/* ==================== 生命周期 ==================== */

/**
 * @brief      初始化 XDialogButtonBox 类虚函数表。
 * @details    进程内单例：首次调用建表并继承 XWidget 虚表，重复调用
 *             返回同一份共享虚表。
 * @return     返回 XDialogButtonBox 共享虚表指针。
 */
XVtable* XDialogButtonBox_class_init(void);
/**
 * @brief      初始化对话框按钮排布控件（对标 QDialogButtonBox 构造）。
 * @details    默认水平方向、按钮右对齐；成员按钮列表为空。栈对象须与
 *             XClassDeinit 成对使用。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XDialogButtonBox_init(XDialogButtonBox* self, XWidget* parent,
                           XWidgetFlags flags);
/**
 * @brief      以完整参数初始化（对标 QDialogButtonBox(StandardButtons,
 *             Qt::Orientation, QWidget*) 带参构造）。
 * @details    方向只接受 1（水平）/2（垂直），其余值保持默认水平；
 *             standardButtons 按位掩码建标准按钮（同 setStandardButtons，
 *             中文文案 + 角色按 Qt 标准按钮表）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      standardButtons 标准按钮位组合（按位或；0=不建按钮）。
 * @param      orientation 方向（1=水平、2=垂直）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     无返回值。
 */
void XDialogButtonBox_init_full(XDialogButtonBox* self, int standardButtons,
                                int orientation, XWidget* parent,
                                XWidgetFlags flags);
/**
 * @brief      以默认内存类型创建 XDialogButtonBox 堆对象（转发
 *             XDialogButtonBox_create_ex）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
#define XDialogButtonBox_create(parent, flags) XDialogButtonBox_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/**
 * @brief      以指定内存类型创建 XDialogButtonBox 堆对象。
 * @param      memory 对象内存类型。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新对象指针，调用方拥有，须 XClassDelete；失败返回 NULL。
 */
XDialogButtonBox* XDialogButtonBox_create_ex(XMemoryType memory,
                                             XWidget* parent,
                                             XWidgetFlags flags);

/* ==================== 方向与布局 ==================== */

/**
 * @brief      设置按钮排布方向（对标 QDialogButtonBox::setOrientation；
 *             数值复用 XGuiOrientation：1=水平、2=垂直）。
 * @details    方向参与排布解算（对标 Qt initLayout 按 orientation 建
 *             水平/垂直盒，qdialogbuttonbox.cpp:136-161）：水平=主轴
 *             横排右对齐、垂直=主轴纵排底对齐，交叉轴居中，
 *             centerButtons 时主轴居中。**角色序按方向取不同表**：
 *             横排 WinLayout 是 Reset→Yes→Accept→Alternate→Destructive
 *             →No→Action→Reject→Apply→Help，纵排 WinLayout 是 Action→
 *             Yes→Accept→Alternate→Destructive→No→Reject→Apply→Reset→
 *             Help（qplatformdialoghelper.cpp:53-138 的
 *             buttonRoleLayouts[2][6][14]，按 `orientation ==
 *             Qt::Vertical` 选行）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      orientation 方向数值（1=水平、2=垂直）。
 * @return     无返回值。
 */
void XDialogButtonBox_setOrientation(XDialogButtonBox* self, int orientation);
/** @brief XDialog按钮盒orientation（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 返回对应数值；无效时返回 0 或 -1（视接口语义）。
 */
int XDialogButtonBox_orientation(const XDialogButtonBox* self);
/** @brief XDialog按钮盒set居中Buttons（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @param center bool 参数。
 * @return 无返回值。
 */
void XDialogButtonBox_setCenterButtons(XDialogButtonBox* self, bool center);
/** @brief XDialog按钮盒centerButtons（对标 Qt 同名接口）。
 * @param self 目标控件指针。
 * @return 条件成立返回 true，否则返回 false。
 */
bool XDialogButtonBox_centerButtons(const XDialogButtonBox* self);

/**
 * @brief      查询生效的按钮布局策略（对标 Qt 的 layoutPolicy 字段，
 *             qdialogbuttonbox_p.h:50；Qt 无公开 getter，本接口是
 *             对齐取证/测试所需的只读查询）。
 * @details    取值顺序（对标 Qt initLayout 的
 *             `layoutPolicy = style()->styleHint(SH_DialogButtonLayout)`
 *             + 平台主题 `themeHint(DialogButtonBoxLayout)`，
 *             qdialogbuttonbox.cpp:139 / qcommonstyle.cpp:5298-5302）：
 *             ① 显式 setLayoutPolicy 的值；
 *             ② 否则按平台判定：`_WIN32`→WinLayout、`__APPLE__`→
 *                MacLayout、Android（`__ANDROID__`）→AndroidLayout、
 *                桌面会话为 KDE→KdeLayout / GNOME（含 Unity/Cinnamon/
 *                MATE/Pantheon 等同 GNOME 系）→GnomeLayout，其余
 *                （含 X11 无桌面信息、fbdev）→WinLayout。
 *             **Qt 的平台事实源**：qwindowstheme.cpp:537 WinLayout、
 *             qcocoatheme.mm:440 MacLayout、qandroidplatformtheme.cpp:521
 *             AndroidLayout、qgenericunixthemes.cpp:1096 KdeLayout /
 *             :1381 GnomeLayout；`QCommonStyle::styleHint` 缺省
 *             WinLayout（qcommonstyle.cpp:5300）。
 * @param      self 目标控件指针；可为 NULL。
 * @return     生效策略（XDialogButtonBoxLayout 值）；NULL 时返回
 *             WinLayout。
 */
int XDialogButtonBox_layoutPolicy(const XDialogButtonBox* self);

/**
 * @brief      显式指定按钮布局策略并立即重排（对标 Qt 内部
 *             layoutPolicy 赋值 + layoutButtons）。
 * @details    覆盖平台判定（平台判定见 layoutPolicy 注）。**未知/越界
 *             值不拒收**——按 Qt 的 `static_cast<ButtonLayout>` 口径记录
 *             原值，排布时回落 WinLayout 角色序（不崩，见
 *             xdb_layoutOrderFor）。传 XDialogButtonBoxLayout_UnknownLayout
 *             (-1) 表示**清除显式覆盖**、回落平台判定。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      layout XDialogButtonBoxLayout 值；-1 清除覆盖。
 * @return     无返回值。
 */
void XDialogButtonBox_setLayoutPolicy(XDialogButtonBox* self, int layout);

/**
 * @brief      按当前平台判定**清除**显式布局覆盖（等价
 *             `setLayoutPolicy(self, XDialogButtonBoxLayout_UnknownLayout)`）。
 * @param      self 目标控件指针；传入 NULL 时不执行任何操作。
 * @return     无返回值。
 */
void XDialogButtonBox_clearLayoutPolicy(XDialogButtonBox* self);

/* ==================== 按钮管理 ==================== */

/**
 * @brief      添加按钮并指定角色（对标 addButton(QAbstractButton*, role)）。
 * @details    无效角色（InvalidRole 或越界）**直接拒收**，与 Qt 6.8 一致
 *             （实测 Qt 打印 "Invalid ButtonRole, button not added" 且
 *             成员数不变）；同一按钮重复添加时先摘除旧登记再以新角色
 *             追加（对标 Qt 的 removeButton→add 语义：成员数不变、
 *             buttonRole 返回新角色，实测同按钮连加两次后 buttons().size()
 *             仍为 1）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      button 按钮指针；所有权为**接管**（与 Qt 一致）：按钮被
 *             挂成本控件子对象（XWidget_setParent），随按钮盒析构级联
 *             释放，调用方**不得**再释放该指针；归属规则见
 *             removeButton/clear 注（removeButton 经 setParent(NULL)
 *             归还所有权，不归还就再删即 Double Free）。
 * @param      role 按钮角色：AcceptRole/YesRole 点击自动发射 accepted，
 *             RejectRole/NoRole 发射 rejected，HelpRole 发射
 *             helpRequested，其余角色仅发射 clicked。
 * @return     无返回值。
 */
void XDialogButtonBox_addButton(XDialogButtonBox* self,
                                XAbstractButton* button,
                                XDialogButtonBoxRole role);
/**
 * @brief      以文本创建按钮并指定角色（对标 addButton(const QString&,
 *             role)）。
 * @param      self 目标控件指针；传入 NULL 时返回 NULL。
 * @param      utf8 按钮文本；按 UTF-8 解码；NULL 按空串处理。
 * @param      role 按钮角色（自动发射规则同 addButton）。
 * @return     新建按钮指针（父控件为本控件）；失败返回 NULL。
 */
XPushButton* XDialogButtonBox_addButton_2(XDialogButtonBox* self,
                                          const char* utf8,
                                          XDialogButtonBoxRole role);
/**
 * @brief      添加标准按钮（对标 addButton(StandardButton)）。
 * @param      self 目标控件指针；传入 NULL 时返回 NULL。
 * @param      which 标准按钮枚举（按钮文本用预置中文文案，角色按枚举
 *             预设映射）。
 * @return     新建按钮指针（父控件为本控件）；未知枚举返回 NULL。
 */
XPushButton* XDialogButtonBox_addButton_3(XDialogButtonBox* self,
                                          XDialogButtonBoxStandardButton which);
/**
 * @brief      移除按钮（对标 removeButton）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      button 要移除的成员按钮借用指针；非成员时无操作；不删除
 *             按钮本体。
 * @return     无返回值。
 */
void XDialogButtonBox_removeButton(XDialogButtonBox* self,
                                   XAbstractButton* button);
/**
 * @brief      清空全部按钮（对标 clear）。
 * @details    对标 QDialogButtonBox::clear（qdialogbuttonbox.cpp:642-657）：
 *             **删除盒内全部按钮**（标准按钮与 addButton 登记的用户按钮
 *             一并删除，本机 Qt 6.8.3 实测 clear 后 QPointer 变空），并清
 *             空标准按钮掩码与角色登记。
 *             **单一释放路径**（Qt 同口径，qdialogbuttonbox.cpp:642-657 的
 *             循环体只有 :653 一句 `delete button`）：全部按钮一律**立即**
 *             删除，不区分是否正处于自身 clicked 发射帧、不排事件——clear
 *             返回时按钮已释放、成员表已空。发射中自删的安全性由发射方保证
 *             （Qt 的 QPointer 守卫，qabstractbutton.cpp:377-389 /
 *             qdialogbuttonbox.cpp:879-884）。
 * @warning    与 removeButton 不同：clear 之后**调用方不得再释放**这些
 *             按钮（所有权在盒）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @return     无返回值。
 */
void XDialogButtonBox_clear(XDialogButtonBox* self);
/**
 * @brief      成员按钮数组（XAbstractButton* 元素；对标 buttons()）。
 * @details    **全量口径（2026-12-10）**：对标 Qt QDialogButtonBox::
 *             buttons() → QDialogButtonBoxPrivate::allButtons
 *             （qdialogbuttonbox.cpp:681-688：visibleButtons() + 隐藏表
 *             逐条 push_back）——顺序 = 按 Role 0..NRoles-1 **分桶拼接**
 *             的可见成员（qdialogbuttonbox.cpp:670-679 的 visibleButtons
 *             口径，桶内保持登记序——不是登记序原表）+ **隐藏成员按
 *             隐藏次序尾部追加**。成员 hide 后仍在本数组（Qt 文档
 *             "Returns a list of all buttons that have been added to the
 *             button box"），show 后回到桶位。removeButton/clear 摘除的
 *             成员不在数组（Qt removeButton 同步摘两表）。布局不受影响
 *             （布局走生效策略的角色序表）。
 * @param      self 目标控件指针；可为 NULL。
 * @return     内部全量视图的借用指针（元素为按钮借用指针），禁止释放或
 *             修改；两次调用之间无成员变动时指针稳定；无效时返回 NULL。
 */
const XVector* XDialogButtonBox_buttons(const XDialogButtonBox* self);
/**
 * @brief      查询按钮角色（对标 buttonRole）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      button 待查询的按钮借用指针。
 * @return     成员按钮的角色；非成员或无效时返回 InvalidRole。
 */
XDialogButtonBoxRole XDialogButtonBox_buttonRole(
    const XDialogButtonBox* self, XAbstractButton* button);

/* ==================== 标准按钮 ==================== */

/**
 * @brief      按位掩码批量创建标准按钮（对标 setStandardButtons）。
 * @param      self 目标控件指针；传入 NULL 时函数不执行任何操作。
 * @param      buttons 标准按钮位组合（XDialogButtonBoxStandardButton
 *             按位或）。
 * @return     无返回值。
 */
void XDialogButtonBox_setStandardButtons(
    XDialogButtonBox* self, int buttons);
/**
 * @brief      查询当前标准按钮位掩码（对标 standardButtons）。
 * @param      self 目标控件指针；可为 NULL。
 * @return     当前成员标准按钮位组合；无效时返回 0。
 */
int XDialogButtonBox_standardButtons(const XDialogButtonBox* self);
/**
 * @brief      查询成员按钮对应的标准按钮枚举（对标 standardButton）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      button 待查询的按钮借用指针。
 * @return     该按钮的标准按钮枚举；非标准按钮或无效时返回 NoButton。
 */
XDialogButtonBoxStandardButton XDialogButtonBox_standardButton(
    const XDialogButtonBox* self, XAbstractButton* button);
/**
 * @brief      查询标准按钮对应的成员按钮
 *             （对标 button(StandardButton)）。
 * @param      self 目标控件指针；可为 NULL。
 * @param      which 标准按钮枚举。
 * @return     匹配的成员按钮指针；不存在返回 NULL。
 */
XPushButton* XDialogButtonBox_button(
    const XDialogButtonBox* self, XDialogButtonBoxStandardButton which);

/* ==================== 信号 ==================== */

/**
 * @brief      点击信号（真发射；任一成员按钮点击都发射，载荷为按钮）。
 * @param      self 目标控件指针。
 * @param      button 被点击的按钮借用指针。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialogButtonBox_clicked_signal(XDialogButtonBox* self,
                                      XAbstractButton* button);
/**
 * @brief      接受信号（真发射；AcceptRole/YesRole 按钮点击时发射）。
 * @param      self 目标控件指针。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialogButtonBox_accepted_signal(XDialogButtonBox* self);
/** @brief XDialog按钮盒helpRequested 信号地址（发射经 XObject_emitSignal）。
 * @param self 目标控件指针。
 * @return 返回对象指针；无效时返回 NULL。
 */
void* XDialogButtonBox_helpRequested_signal(XDialogButtonBox* self);
/**
 * @brief      拒绝信号（真发射；RejectRole/NoRole 按钮点击时发射）。
 * @param      self 目标控件指针。
 * @return     信号标识地址（发射经 XObject_emitSignal）。
 */
void* XDialogButtonBox_rejected_signal(XDialogButtonBox* self);

#endif /* XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XDIALOGBUTTONBOX_H */
