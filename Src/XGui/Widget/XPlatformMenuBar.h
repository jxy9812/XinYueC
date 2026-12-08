/**
 * @file       XPlatformMenuBar.h
 * @brief      XPlatformMenuBar 平台菜单栏后端（对标 Qt 6.8 QPlatformMenuBar）。
 * @details    继承关系严格对齐 Qt 6.8（qpa/qplatformmenubar.h）：
 *             QPlatformMenuBar : public QObject ⇒ XPlatformMenuBar : XObject。
 *             本对象是「平台后端镜像」：持有 XPlatformMenu* 子菜单列表，由
 *             XMenuBar 在增删菜单时同步；**不参与 X 自绘**（与 Qt QPA 一致）。
 *             所有权：XPlatformMenuBar 拥有其 XPlatformMenu 子菜单；XMenuBar
 *             拥有挂接的 XPlatformMenuBar（对标 QMenuBar 析构 delete
 *             platformMenuBar，qmenubar.cpp:728-729）。
 * @note       模块随 XMENUBAR_ON 编译；调用方应在 GUI 线程访问。
 * @author     XinYueC 团队
 */
#ifndef XPLATFORMMENUBAR_H
#define XPLATFORMMENUBAR_H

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
#include "XPlatformMenu.h"

#if XWIDGET_ON && XMENU_ON && XMENUBAR_ON

XCLASS_DEFINE_BEGING(XPlatformMenuBar)
XCLASS_DEFINE_EXTEND_END(XPlatformMenuBar, XObject)

/**
 * @brief      平台菜单栏后端对象（XObject 派生）；m_base 必须是第一个成员。
 * @details    m_menus 为对象拥有的 XPlatformMenu* 列表（对标 QPlatformMenuBar
 *             的 createMenu/insertMenu/removeMenu）。
 */
typedef struct XPlatformMenuBar
{
    XObject     m_base;
    XVector*    m_menus;       /**< 平台子菜单列表（XPlatformMenu*，对象拥有）。 */
} XPlatformMenuBar;

/* ---------- 生命周期 ---------- */

XVtable* XPlatformMenuBar_class_init(void);

/** @brief 初始化嵌入式 XPlatformMenuBar 对象。 */
void XPlatformMenuBar_init(XPlatformMenuBar* self, XObject* parent);
/** @brief 创建平台菜单栏后端（调用方拥有，必须 XClassDelete）。 */
#define XPlatformMenuBar_create() \
    XPlatformMenuBar_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL)
XPlatformMenuBar* XPlatformMenuBar_create_ex(XMemoryType memory,
                                             XObject* parent);

/**
 * @brief      指针是否为**当前存活**的真实 XPlatformMenuBar（纯地址比对，
 *             绝不解引用入参）。
 */
bool XPlatformMenuBar_isLive(const XPlatformMenuBar* p);

/* ---------- 子菜单容器（对标 QPlatformMenuBar） ---------- */

/** @brief 创建并加入一个平台子菜单（对标 createMenu）；返回由本栏拥有。 */
XPlatformMenu* XPlatformMenuBar_createMenu(XPlatformMenuBar* self);
/** @brief 追加已有平台子菜单（所有权转交本栏）。 */
void XPlatformMenuBar_appendMenu(XPlatformMenuBar* self, XPlatformMenu* menu);
/** @brief 在 before 之前插入平台子菜单（before 为 NULL 等价追加）。 */
void XPlatformMenuBar_insertMenu(XPlatformMenuBar* self,
                                 XPlatformMenu* before, XPlatformMenu* menu);
/** @brief 从本栏摘除但不释放 menu（所有权归调用方）。 */
void XPlatformMenuBar_removeMenu(XPlatformMenuBar* self, XPlatformMenu* menu);
/** @brief 清空并释放全部平台子菜单。 */
void XPlatformMenuBar_clearMenus(XPlatformMenuBar* self);
/** @brief 子菜单数量 / 按下标取子菜单（借用指针，归本栏所有）。 */
size_t XPlatformMenuBar_menuCount(const XPlatformMenuBar* self);
XPlatformMenu* XPlatformMenuBar_menuAt(const XPlatformMenuBar* self,
                                       size_t index);

#endif /* XWIDGET_ON && XMENU_ON && XMENUBAR_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XPLATFORMMENUBAR_H */
