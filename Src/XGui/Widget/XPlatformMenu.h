/**
 * @file       XPlatformMenu.h
 * @brief      XPlatformMenu 平台菜单后端（对标 Qt 6.8 QPlatformMenu / QPlatformMenuItem）。
 * @details    继承关系严格对齐 Qt 6.8（qpa/qplatformmenu.h / qplatformmenubar.h）：
 *             - QPlatformMenu : public QObject  ⇒ XPlatformMenu : XObject
 *             - QPlatformMenuItem : public QObject ⇒ XPlatformMenuItem : XObject
 *             本对象是「平台后端镜像」：真持有菜单项（文本/可见性/分隔条/
 *             启用态/来源 tag），由 XMenu 在动作变化时同步；**不参与 X 自绘**
 *             （与 Qt QPA 的平台菜单不参与 widgets 绘制一致）。
 *             所有权：XPlatformMenu 拥有其 XPlatformMenuItem（析构级联释放）；
 *             XMenu 拥有挂接的 XPlatformMenu（对标 QMenuPrivate::setPlatformMenu
 *             中「旧 platformMenu 无父则 delete」与 QMenu 析构）。
 * @note       模块随 XMENU_ON 编译；调用方应在 GUI 线程访问。
 * @author     XinYueC 团队
 */
#ifndef XPLATFORMMENU_H
#define XPLATFORMMENU_H

#if XGUI_ON

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "XGuiConfig.h"
#include "XObject.h"
#include "XVector.h"
#include "XString.h"

#if XWIDGET_ON && XMENU_ON

/* ==================== 类虚函数表 ==================== */

XCLASS_DEFINE_BEGING(XPlatformMenuItem)
XCLASS_DEFINE_EXTEND_END(XPlatformMenuItem, XObject)

XCLASS_DEFINE_BEGING(XPlatformMenu)
XCLASS_DEFINE_EXTEND_END(XPlatformMenu, XObject)

/* 前置声明：XPlatformMenuItem 持有 XPlatformMenu*（子菜单借用指针），
 * 而 XPlatformMenu 的完整 typedef 在下面才定义——C 要求先声明类型名。 */
typedef struct XPlatformMenu XPlatformMenu;
typedef struct XPlatformMenuItem XPlatformMenuItem;

/* ==================== 平台菜单条目（对标 QPlatformMenuItem） ==================== */

/**
 * @brief      平台菜单条目对象（XObject 派生）；m_base 必须是第一个成员。
 * @details    字段语义对标 Qt 6.8 QPlatformMenuItem：
 *             - m_text：条目文本（对象拥有的 XString 拷贝）；
 *             - m_visible/m_separator/m_enabled：三项状态位；
 *             - m_tag：来源标记（对标 setTag/quintptr tag），XMenu 同步时
 *               记入来源 XAction*（借用，不参与所有权）；
 *             - m_subMenu：关联的平台子菜单（借用；对标 setMenu）。
 */
typedef struct XPlatformMenuItem
{
    XObject         m_base;
    XString*        m_text;      /**< 条目文本（对象拥有）；可为 NULL。 */
    void*           m_tag;       /**< 来源标记（借用；XMenu 同步写 XAction*）。 */
    XPlatformMenu*  m_subMenu;   /**< 关联平台子菜单（借用）；可为 NULL。 */
    /* ---- 位域组 ---- */
    uint8_t         m_visible : 1;    /**< 可见（默认 true）。 */
    uint8_t         m_separator : 1;  /**< 分隔条（默认 false）。 */
    uint8_t         m_enabled : 1;    /**< 启用（默认 true）。 */
    /* ---- [SP-07⑤ 2026-12-07 尾部追加] ---- */
    XString*        m_shortcutText; /**< 快捷键显示文本（对象拥有；可为 NULL）。
                                        对标 QPlatformMenuItem::setShortcut
                                        （qplatformmenu.h）的**文本形态**：Qt
                                        传 QKeySequence，本库动作侧只存显示
                                        文本 ⇒ 同步同一文本。 */
} XPlatformMenuItem;

/* ==================== 平台菜单（对标 QPlatformMenu） ==================== */

/**
 * @brief      平台菜单后端对象（XObject 派生）；m_base 必须是第一个成员。
 * @details    m_items 为对象拥有的 XPlatformMenuItem* 列表；m_visible 是
 *             菜单级可见性（对标 QPlatformMenu::setVisible）。
 */
typedef struct XPlatformMenu
{
    XObject     m_base;
    XVector*    m_items;      /**< 菜单项列表（XPlatformMenuItem*，对象拥有）。 */
    /* ---- 位域组 ---- */
    uint8_t     m_visible : 1;      /**< 菜单级可见性（默认 true）。 */
} XPlatformMenu;

/* ---------- 生命周期 ---------- */

XVtable* XPlatformMenuItem_class_init(void);
XVtable* XPlatformMenu_class_init(void);

/** @brief 初始化嵌入式 XPlatformMenuItem（对标 QPlatformMenuItem 构造）。 */
void XPlatformMenuItem_init(XPlatformMenuItem* self, XObject* parent);
/** @brief 创建平台菜单项（调用方拥有，必须 XClassDelete）。 */
#define XPlatformMenuItem_create(parent) \
    XPlatformMenuItem_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent))
XPlatformMenuItem* XPlatformMenuItem_create_ex(XMemoryType memory,
                                               XObject* parent);

/** @brief 初始化嵌入式 XPlatformMenu（对标 QPlatformMenu 构造）。 */
void XPlatformMenu_init(XPlatformMenu* self, XObject* parent);
/** @brief 创建平台菜单（调用方拥有，必须 XClassDelete）。 */
#define XPlatformMenu_create() \
    XPlatformMenu_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL)
XPlatformMenu* XPlatformMenu_create_ex(XMemoryType memory, XObject* parent);

/**
 * @brief      指针是否为**当前存活**的真实 XPlatformMenu（纯地址比对，
 *             绝不解引用入参）。
 * @details    XMenu_setPlatformMenu 的公共签名沿用对标 Qt 的 void* 句柄，
 *             历史调用方可能传入任意不透明值（如 (void*)0x1234）。本函数
 *             只在内部存活表里做地址比对，因此可安全鉴别真假句柄而不会
 *             对野指针解引用。存活表为静态数组（不经过框架分配器），
 *             不产生回归门禁的分配计数增长。
 * @param      p 待鉴别指针；可为任意值（含野值）或 NULL。
 * @return     是存活的 XPlatformMenu 返回 true。
 */
bool XPlatformMenu_isLive(const XPlatformMenu* p);

/* ---------- 菜单级状态 ---------- */

/** @brief 设置/查询菜单级可见性（对标 QPlatformMenu::setVisible）。 */
void XPlatformMenu_setVisible(XPlatformMenu* self, bool visible);
bool XPlatformMenu_isVisible(const XPlatformMenu* self);

/* ---------- 条目容器 ---------- */

/** @brief 清空并释放全部菜单项（对标 QPlatformMenu::clear 的后端语义）。 */
void XPlatformMenu_clearItems(XPlatformMenu* self);
/** @brief 追加一个空菜单项并返回（由菜单拥有）。 */
XPlatformMenuItem* XPlatformMenu_createItem(XPlatformMenu* self);
/** @brief 追加一个已存在的菜单项（所有权转交菜单；对标 insertMenuItem）。 */
void XPlatformMenu_appendItem(XPlatformMenu* self, XPlatformMenuItem* item);
/** @brief 在 before 项之前插入（before 为 NULL 等价追加）。 */
void XPlatformMenu_insertItem(XPlatformMenu* self, XPlatformMenuItem* before,
                              XPlatformMenuItem* item);
/** @brief 从菜单摘除但不释放 item（所有权归调用方）。 */
void XPlatformMenu_removeItem(XPlatformMenu* self, XPlatformMenuItem* item);
/** @brief 菜单项数量 / 按下标取项（借用指针，归菜单所有）。 */
size_t XPlatformMenu_itemCount(const XPlatformMenu* self);
XPlatformMenuItem* XPlatformMenu_itemAt(const XPlatformMenu* self, size_t index);

/**
 * @brief      从 XMenu 的动作表真同步（XMenu 侧平台后端镜像的核心消费端）。
 * @details    清空旧项后逐条拷贝 actions（XAction* 元素）的文本/可见性/
 *             分隔条/启用态/来源 tag 到新建的 XPlatformMenuItem。
 *             XPlatformMenu 自身不拥有 XAction（tag 为借用）。
 * @param      self 目标平台菜单；可为 NULL。
 * @param      actions XAction* 元素向量（对标 QMenu::actions()）；可为 NULL
 *             表示空菜单。
 */
void XPlatformMenu_syncFromMenu(XPlatformMenu* self, const XVector* actions);

/* ---------- 条目状态（对标 QPlatformMenuItem） ---------- */

void XPlatformMenuItem_setText(XPlatformMenuItem* self, const XString* text);
void XPlatformMenuItem_setText_utf8(XPlatformMenuItem* self, const char* utf8);
const XString* XPlatformMenuItem_text_const(const XPlatformMenuItem* self);

/**
 * @brief      设置平台菜单项的快捷键显示文本（对标
 *             `QPlatformMenuItem::setShortcut(const QKeySequence&)` 的文本形态）。
 * @details    Qt 的 QMenuPrivate::copyActionToPlatformItem 把
 *             `action->shortcut()` 原样交给平台后端（qmenu.cpp:246-248）；
 *             本库动作只存快捷键**显示文本**（XAction_shortcutText），
 *             同步时拷贝同一文本，供原生菜单绘制快捷键列。
 * @param      self 目标平台菜单项；可为 NULL。
 * @param      shortcut 源文本借用指针；NULL 或空串 = 清空。
 * @return     无返回值。
 */
void XPlatformMenuItem_setShortcutText(XPlatformMenuItem* self,
                                       const XString* shortcut);

/**
 * @brief      设置平台菜单项快捷键显示文本（UTF-8 兼容重载）。
 * @param      self 目标平台菜单项；可为 NULL。
 * @param      utf8 以 '\0' 结尾的 UTF-8 文本；NULL = 清空。
 * @return     无返回值。
 */
void XPlatformMenuItem_setShortcutText_utf8(XPlatformMenuItem* self,
                                            const char* utf8);

/**
 * @brief      查询平台菜单项快捷键显示文本（借用指针）。
 * @param      self 目标平台菜单项；可为 NULL。
 * @return     内部文本借用指针；未设置/self 为 NULL 返回 NULL（不得释放）。
 */
const XString* XPlatformMenuItem_shortcutText_const(
    const XPlatformMenuItem* self);

void XPlatformMenuItem_setVisible(XPlatformMenuItem* self, bool visible);
bool XPlatformMenuItem_isVisible(const XPlatformMenuItem* self);
void XPlatformMenuItem_setSeparator(XPlatformMenuItem* self, bool separator);
bool XPlatformMenuItem_isSeparator(const XPlatformMenuItem* self);
void XPlatformMenuItem_setEnabled(XPlatformMenuItem* self, bool enabled);
bool XPlatformMenuItem_isEnabled(const XPlatformMenuItem* self);
void XPlatformMenuItem_setTag(XPlatformMenuItem* self, void* tag);
void* XPlatformMenuItem_tag(const XPlatformMenuItem* self);
void XPlatformMenuItem_setSubMenu(XPlatformMenuItem* self,
                                  XPlatformMenu* subMenu);
XPlatformMenu* XPlatformMenuItem_subMenu(const XPlatformMenuItem* self);

#endif /* XWIDGET_ON && XMENU_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XPLATFORMMENU_H */
