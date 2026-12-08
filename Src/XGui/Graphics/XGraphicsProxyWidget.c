/******************************************************************************
 * @file       XGraphicsProxyWidget.c
 * @brief      XGraphicsProxyWidget 场景图控件代理实现。
 * @details    持有被代理 XWidget 的真所有权，并在被代理控件上写/清一条
 *              「代理回指」动态属性（键 "__xgui_proxy_widget__"，值为
 *              XVariant ptr 指向本代理），供 XWidget_graphicsProxyWidget()
 *              从控件侧回读——对应 Qt qwidget.cpp:12489-12496 的
 *              `return d->extra ? d->extra->proxyWidget : nullptr` 语义，
 *              但**不修改 XWidget 结构体**（无全树重编）：复用 XObject
 *              动态属性表这个框架现成容器。
 * @author     XinYueC 团队
 ******************************************************************************/
#include "XGuiConfig.h"
#if XGUI_ON

#include "XGraphicsProxyWidget.h"

#if XPAINTER_PATH_ON

#include "XClass.h"
#include "XMemory.h"
#include "XObject.h"
#include "XString.h"
#include "XVariant.h"
#include "XWidget.h"

/* 代理回指动态属性键（单一事实源：XWidget.c 的 graphicsProxyWidget
 * 读取同一字面量；两处注释互相点名）。对标 Qt QWidgetPrivate::ExtraData
 * 的 proxyWidget 字段——X 侧以动态属性承载，不扩 XWidget 结构体。 */
#define XGRAPHICSPROXY_BACKREF_KEY "__xgui_proxy_widget__"

/* 前向声明：写/清被代理控件的代理回指 + Deinit 覆写槽。 */
static void gproxy_setBackRef(XWidget* widget, XGraphicsProxyWidget* proxy);
static void VXGraphicsProxyWidget_deinit(XGraphicsProxyWidget* self);

/* ==================== 生命周期 ==================== */

XVtable* XGraphicsProxyWidget_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XGraphicsProxyWidget)
    XVTABLE_INHERIT_XCLASS(XGraphicsWidget);
    /* 覆写 Deinit：先摘被代理控件的回指、再按所有权释放控件，最后交
     * XGraphicsWidget→XGraphicsItem→XObject 基类清理（场景注销/父链/子项）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXGraphicsProxyWidget_deinit);
    return XVTABLE_DEFAULT;
}

void XGraphicsProxyWidget_init(XGraphicsProxyWidget* self)
{
    if (!self) return;
    /* AGENTS.md 铁律：全字段显式清零（MSVC /RTC1 栈垃圾防线）。 */
    XMemset(self, 0, sizeof(*self));
    XGraphicsWidget_init(&self->m_base);
    XClassSetVtable(self, XGraphicsProxyWidget);
    self->m_widget = NULL;
    self->m_ownsWidget = true;
}

XGraphicsProxyWidget* XGraphicsProxyWidget_create_ex(XMemoryType memory)
{
    XGraphicsProxyWidget* self =
        (XGraphicsProxyWidget*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XGraphicsProxyWidget_init(self);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 回指读写（动态属性，框架设施） ==================== */

static void gproxy_setBackRef(XWidget* widget, XGraphicsProxyWidget* proxy)
{
    XString key;
    XVariant* v;
    if (!widget) return;
    if (proxy) {
        v = XVariant_create_ptr(proxy);
        if (!v) return; /* OOM：回指缺失是可观测降级，不阻断持有关系。 */
    } else {
        v = NULL; /* setProperty(name, NULL) = 删除动态属性（Qt 口径）。 */
    }
    XString_init(&key);
    XString_assign_utf8(&key, XGRAPHICSPROXY_BACKREF_KEY);
    (void)XObject_setProperty((XObject*)widget, &key, v);
    XClassDeinit((XClass*)&key);
}

/* ==================== 公开 API ==================== */

void XGraphicsProxyWidget_setWidget(XGraphicsProxyWidget* self, XWidget* widget)
{
    XWidget* old;
    if (!self) return;
    if (self->m_widget == widget) return; /* 同值早退（Qt setWidget 同口径）。 */
    old = self->m_widget;
    if (old) {
        /* 先摘回指，再释放旧控件：避免旧控件析构时反通知又命中本代理。 */
        gproxy_setBackRef(old, NULL);
        self->m_widget = NULL;
        if (self->m_ownsWidget)
            XClassDelete((XClass*)old);
    }
    if (widget) {
        gproxy_setBackRef(widget, self);
        self->m_widget = widget;
    }
}

XWidget* XGraphicsProxyWidget_widget(const XGraphicsProxyWidget* self)
{
    return self ? self->m_widget : NULL;
}

void XGraphicsProxyWidget_widgetDestroyed(XGraphicsProxyWidget* self,
                                          XWidget* widget)
{
    if (!self || !widget) return;
    if (self->m_widget == widget)
        self->m_widget = NULL; /* 控件正在析构：只清代理侧引用，不回写、不删除。 */
}

/* ==================== Deinit（覆写槽，定义在类初始化之后） ==================== */

static void VXGraphicsProxyWidget_deinit(XGraphicsProxyWidget* self)
{
    if (!self) return;
    if (self->m_widget) {
        XWidget* widget = self->m_widget;
        self->m_widget = NULL;
        gproxy_setBackRef(widget, NULL);
        if (self->m_ownsWidget)
            XClassDelete((XClass*)widget);
    }
    XClass_Deinit_Parent(XGraphicsWidget, (XGraphicsWidget*)self);
}

#endif /* XPAINTER_PATH_ON */
#endif /* XGUI_ON */
