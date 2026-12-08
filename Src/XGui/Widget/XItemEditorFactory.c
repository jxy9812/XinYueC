/**
 * @file       XItemEditorFactory.c
 * @brief      条目编辑器工厂类型族实现（对标 Qt 6.8 QItemEditorFactory 家族）。
 * @details    Qt 事实源：QtWidgets/qitemeditorfactory.h + qitemeditorfactory.cpp
 *             （createEditor 缺省实现 :138-146、valuePropertyName :151-...、
 *             registerEditor 替换即删旧）；缺省工厂内建映射见 Qt 私有
 *             qitemeditorfactory_p.h（QDefaultItemEditorFactory）。
 *             C 侧映射：模板 QItemEditorCreator<T> ⇒ XItemEditorCreator
 *             （函数指针 + 属性名）；「不继承 QObject」的 Qt 形状在本框架
 *             以 XClass 为多态基座承载（见头文件口径注）。
 * @author     XinYueC 团队
 */
#include "XGuiConfig.h"
#if XGUI_ON

#include "XItemEditorFactory.h"

#include <stdio.h>   /* snprintf/sscanf：EditRole 文本与类型值格式互转（值属性编解码）。 */
#include <stdlib.h>  /* strtol：EditRole 文本 → 整数（Qt QVariant::toInt 口径）。 */
#include <limits.h>  /* INT_MIN/INT_MAX：strtol 越界收口。 */
#include <string.h>  /* strcmp/strlen：Bool 文本判别与日期时间拼接。 */

#include "XMap.h"
#include "XClass.h"
#include "XMemory.h"
#include "XLineEdit.h"
#include "XCheckBox.h"
#include "XSpinBox.h"
#include "XDateEdit.h"
#include "XTimeEdit.h"
#include "XDateTimeEdit.h"
#include "XDate.h"
#include "XTime.h"
#include "XDateTime.h"

/* ==================== XItemEditorCreatorBase（抽象基类） ==================== */

static XWidget* VXItemEditorCreatorBase_createWidget(
    const XItemEditorCreatorBase* self, XWidget* parent)
{
    (void)self;
    (void)parent;
    /* 抽象基类无实现（Qt 纯虚 = 0）⇒ NULL，派生类必须覆写。 */
    return NULL;
}

static const XString* VXItemEditorCreatorBase_valuePropertyName(
    const XItemEditorCreatorBase* self)
{
    (void)self;
    return NULL;
}

XVtable* XItemEditorCreatorBase_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemEditorCreatorBase)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorCreatorBase_CreateWidget,
                             VXItemEditorCreatorBase_createWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorCreatorBase_ValuePropertyName,
                             VXItemEditorCreatorBase_valuePropertyName);
    return XVTABLE_DEFAULT;
}

void XItemEditorCreatorBase_init(XItemEditorCreatorBase* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XItemEditorCreatorBase);
}

XWidget* XItemEditorCreatorBase_createWidget(const XItemEditorCreatorBase* self,
                                            XWidget* parent)
{
    if (!self) return NULL;
    if (XClassGetVtable((XClass*)self) &&
        XClassGetVirtualFunc(self, EXItemEditorCreatorBase_CreateWidget,
                             XWidget* (*)(const XItemEditorCreatorBase*,
                                          XWidget*)))
        return XClassGetVirtualFunc(self, EXItemEditorCreatorBase_CreateWidget,
                                    XWidget* (*)(const XItemEditorCreatorBase*,
                                                 XWidget*))(self, parent);
    return VXItemEditorCreatorBase_createWidget(self, parent);
}

const XString* XItemEditorCreatorBase_valuePropertyName(
    const XItemEditorCreatorBase* self)
{
    if (!self) return NULL;
    if (XClassGetVtable((XClass*)self) &&
        XClassGetVirtualFunc(self, EXItemEditorCreatorBase_ValuePropertyName,
                             const XString* (*)(const XItemEditorCreatorBase*)))
        return XClassGetVirtualFunc(
            self, EXItemEditorCreatorBase_ValuePropertyName,
            const XString* (*)(const XItemEditorCreatorBase*))(self);
    return VXItemEditorCreatorBase_valuePropertyName(self);
}

/* ==================== XItemEditorCreator（函数指针具体子类） ==================== */

static XWidget* VXItemEditorCreator_createWidget(
    const XItemEditorCreatorBase* self, XWidget* parent)
{
    const XItemEditorCreator* creator = (const XItemEditorCreator*)self;
    if (!creator || !creator->m_createWidget) return NULL;
    return creator->m_createWidget(creator->m_user, parent);
}

static const XString* VXItemEditorCreator_valuePropertyName(
    const XItemEditorCreatorBase* self)
{
    const XItemEditorCreator* creator = (const XItemEditorCreator*)self;
    return creator ? creator->m_valuePropertyName : NULL;
}

static void VXItemEditorCreator_deinit(XClass* self)
{
    XItemEditorCreator* creator = (XItemEditorCreator*)self;
    if (creator && creator->m_valuePropertyName)
    {
        XClassDelete((XClass*)creator->m_valuePropertyName);
        creator->m_valuePropertyName = NULL;
    }
    XClass_Deinit_Parent(XItemEditorCreatorBase,
                         (XItemEditorCreatorBase*)self);
}

XVtable* XItemEditorCreator_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemEditorCreator)
    XVTABLE_INHERIT_XCLASS(XItemEditorCreatorBase);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorCreatorBase_CreateWidget,
                             VXItemEditorCreator_createWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorCreatorBase_ValuePropertyName,
                             VXItemEditorCreator_valuePropertyName);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXItemEditorCreator_deinit);
    return XVTABLE_DEFAULT;
}

void XItemEditorCreator_init(XItemEditorCreator* self,
                             XItemEditorCreateWidgetFn create,
                             const char* propNameUtf8, void* user)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XItemEditorCreatorBase_init(&self->m_base);
    XClassSetVtable(self, XItemEditorCreator);
    self->m_createWidget = create;
    self->m_valuePropertyName =
        propNameUtf8 ? XString_create_utf8(propNameUtf8) : NULL;
    self->m_user = user;
}

XItemEditorCreator* XItemEditorCreator_create(XItemEditorCreateWidgetFn create,
                                              const char* propNameUtf8,
                                              void* user)
{
    XItemEditorCreator* self =
        (XItemEditorCreator*)XMemory_malloc(sizeof(*self),
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XItemEditorCreator_init(self, create, propNameUtf8, user);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== XItemEditorFactory（工厂） ==================== */

/** @brief 建注册表：**借用**映射，值侧不挂析构。
 *  @details Qt 6.8.3 qitemeditorfactory.cpp:164-196 的语义是「同一 creator
 *           可被多个 userType 共享；registerEditor 仅当该指针不再出现在
 *           表中的任何位置才 delete；析构先 sort+unique 再 qDeleteAll」。
 *           逐槽挂析构会在共享 creator 场景双释放（终审 high 发现 F1）。
 *           本实现改为：映射只存借用指针 + 工厂另行持有**去重所有权表**
 *           m_ownedCreators，析构时每指针只释放一次（延迟释放属已登记的
 *           有界差异：Qt 在最后一个引用解除时立即删）。 */
static XMap* xief_creatorMapCreate(void)
{
    return XMap_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, sizeof(int),
                          sizeof(XItemEditorCreatorBase*), Xint_compare,
                          false);
}

/** @brief 去重登记到所有权表（已在表中不重复登记）。 */
static void xief_creatorAdopt(XItemEditorFactory* self,
                              XItemEditorCreatorBase* creator)
{
    int64_t i;
    int64_t n;
    if (!self || !creator || !self->m_ownedCreators) return;
    n = (int64_t)XVector_size_base((const XContainer*)self->m_ownedCreators);
    for (i = 0; i < n; ++i)
        if (XVector_At_Base(self->m_ownedCreators, i, XItemEditorCreatorBase*) ==
            creator)
            return;
    XVector_push_back_1_base(self->m_ownedCreators, &creator);
}

static XWidget* VXItemEditorFactory_createEditor(const XItemEditorFactory* self,
                                                 int userType, XWidget* parent)
{
    XItemEditorCreatorBase* const* creator;
    const XItemEditorFactory* df;
    if (!self) return NULL;
    creator = self->m_creatorMap
                  ? (XItemEditorCreatorBase* const*)XMap_value_base(
                        (XMapBase*)self->m_creatorMap, &userType)
                  : NULL;
    if (creator && *creator)
        return XItemEditorCreatorBase_createWidget(*creator, parent);
    /* 未命中：非自身则回落缺省工厂（qitemeditorfactory.cpp:141-144）。 */
    df = XItemEditorFactory_defaultFactory();
    if (df && df != self)
        return XItemEditorFactory_createEditor(df, userType, parent);
    return NULL;
}

static const XString* VXItemEditorFactory_valuePropertyName(
    const XItemEditorFactory* self, int userType)
{
    XItemEditorCreatorBase* const* creator;
    const XItemEditorFactory* df;
    if (!self) return NULL;
    creator = self->m_creatorMap
                  ? (XItemEditorCreatorBase* const*)XMap_value_base(
                        (XMapBase*)self->m_creatorMap, &userType)
                  : NULL;
    if (creator && *creator)
        return XItemEditorCreatorBase_valuePropertyName(*creator);
    /* 未命中：非自身则回落缺省工厂（Qt qitemeditorfactory.cpp:151-159：
     * `return dfactory == this ? QByteArray() : dfactory->valuePropertyName(...)`）。 */
    df = XItemEditorFactory_defaultFactory();
    if (df && df != self)
        return XItemEditorFactory_valuePropertyName(df, userType);
    return NULL;
}

static void VXItemEditorFactory_deinit(XClass* self)
{
    XItemEditorFactory* f = (XItemEditorFactory*)self;
    if (f)
    {
        if (f->m_ownedCreators)
        {
            /* 每个 creator 只释放一次（对齐 Qt 析构的 sort+unique +
             * qDeleteAll；共享 creator 不会双释放）。 */
            int64_t i;
            int64_t n = (int64_t)XVector_size_base(
                (const XContainer*)f->m_ownedCreators);
            for (i = 0; i < n; ++i)
            {
                XItemEditorCreatorBase* c =
                    XVector_At_Base(f->m_ownedCreators, i,
                                    XItemEditorCreatorBase*);
                if (c) XClassDelete((XClass*)c);
            }
            XClassDelete((XClass*)f->m_ownedCreators);
            f->m_ownedCreators = NULL;
        }
        if (f->m_creatorMap)
        {
            XClassDelete((XClass*)f->m_creatorMap);
            f->m_creatorMap = NULL;
        }
    }
    XClass_Deinit_Parent(XObject, (XObject*)self);
}

XVtable* XItemEditorFactory_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XItemEditorFactory)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_CreateEditor,
                             VXItemEditorFactory_createEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_ValuePropertyName,
                             VXItemEditorFactory_valuePropertyName);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXItemEditorFactory_deinit);
    return XVTABLE_DEFAULT;
}

void XItemEditorFactory_init(XItemEditorFactory* self)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XObject_init((XObject*)self);
    XClassSetVtable(self, XItemEditorFactory);
    self->m_creatorMap = xief_creatorMapCreate();
    self->m_ownedCreators = XVector_Create(XItemEditorCreatorBase*);
}

XItemEditorFactory* XItemEditorFactory_create(void)
{
    XItemEditorFactory* self =
        (XItemEditorFactory*)XMemory_malloc(sizeof(*self),
                                            XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XItemEditorFactory_init(self);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

XWidget* XItemEditorFactory_createEditor(const XItemEditorFactory* self,
                                        int userType, XWidget* parent)
{
    if (!self) return NULL;
    if (XClassGetVtable((XClass*)self) &&
        XClassGetVirtualFunc(self, EXItemEditorFactory_CreateEditor,
                             XWidget* (*)(const XItemEditorFactory*, int,
                                          XWidget*)))
        return XClassGetVirtualFunc(
            self, EXItemEditorFactory_CreateEditor,
            XWidget* (*)(const XItemEditorFactory*, int,
                         XWidget*))(self, userType, parent);
    return VXItemEditorFactory_createEditor(self, userType, parent);
}

const XString* XItemEditorFactory_valuePropertyName(
    const XItemEditorFactory* self, int userType)
{
    if (!self) return NULL;
    if (XClassGetVtable((XClass*)self) &&
        XClassGetVirtualFunc(self, EXItemEditorFactory_ValuePropertyName,
                             const XString* (*)(const XItemEditorFactory*,
                                                int)))
        return XClassGetVirtualFunc(
            self, EXItemEditorFactory_ValuePropertyName,
            const XString* (*)(const XItemEditorFactory*,
                               int))(self, userType);
    return VXItemEditorFactory_valuePropertyName(self, userType);
}

void XItemEditorFactory_registerEditor(XItemEditorFactory* self, int userType,
                                       XItemEditorCreatorBase* creator)
{
    if (!self) return;
    if (!self->m_creatorMap)
    {
        self->m_creatorMap = xief_creatorMapCreate();
        if (!self->m_creatorMap) return; /* 失败：调用方仍拥有 creator。 */
    }
    if (!creator)
    {
        /* 移除注册：只摘映射，创建者仍由本工厂持有到析构（Qt 在最后引用
         * 解除时立即删；本实现延迟释放，已登记为有界差异）。 */
        XMap_remove_base((XMapBase*)self->m_creatorMap, &userType);
        return;
    }
    /* 先取得所有权（去重），再写映射：覆盖旧槽不释放旧 creator（可能仍被
     * 其它 userType 引用——Qt :189-190 同口径）。 */
    xief_creatorAdopt(self, creator);
    (void)XMap_insert_base((XMapBase*)self->m_creatorMap, &userType, &creator);
}

/* ---- 进程级缺省工厂（惰性建；setDefaultFactory **接管所有权**） ---- */

static XItemEditorFactory* s_defaultItemEditorFactory = NULL;
static XDefaultItemEditorFactory* s_builtinItemEditorFactory = NULL;

const XItemEditorFactory* XItemEditorFactory_defaultFactory(void)
{
    if (s_defaultItemEditorFactory) return s_defaultItemEditorFactory;
    if (!s_builtinItemEditorFactory)
        s_builtinItemEditorFactory = XDefaultItemEditorFactory_create();
    return (const XItemEditorFactory*)s_builtinItemEditorFactory;
}

void XItemEditorFactory_setDefaultFactory(XItemEditorFactory* factory)
{
    /* 对标 Qt qitemeditorfactory.cpp:328-333：`delete q_default_factory;
     * q_default_factory = factory;`——**接管传入指针**（换新删旧；置 NULL
     * 即删旧并回到惰性内建缺省）。进程退出时 Qt 由静态 cleaner 删当前值；
     * 本框架不做退出期清理（内建缺省同为进程级单例，已登记为有界差异）。 */
    if (s_defaultItemEditorFactory == factory) return;
    if (s_defaultItemEditorFactory)
        XClassDelete((XClass*)s_defaultItemEditorFactory);
    s_defaultItemEditorFactory = factory;
}

bool XItemEditorFactory_defaultFactoryIsBuiltin(void)
{
    /* 对标 Qt qitemeditorfactory.cpp:314-321 的
     * `if (q_default_factory) return q_default_factory; return &factory;`
     * ——本探针只回答「当前返回的是不是内建那份」：s_default 为 NULL 即
     * 惰性内建缺省（含已被 setDefaultFactory(NULL) 复位的情形）。
     * [B7 2026-12-08] 委托 createEditor 的回落链用它区分「内建缺省
     * （走内嵌 XItemLineEditor，已登记的有界差异）」与「应用换装的缺省
     * 工厂（按 Qt 链消费）」。只读：不触发内建单例创建、不分配。 */
    return s_defaultItemEditorFactory == NULL;
}

/* ==================== XDefaultItemEditorFactory（缺省工厂） ==================== */

static XWidget* VXDefaultItemEditorFactory_createEditor(
    const XItemEditorFactory* self, int userType, XWidget* parent)
{
    (void)self;
    /* Qt 缺省表（qitemeditorfactory_p.h）的本仓可用子集；本仓无
     * XDoubleSpinBox ⇒ 6(Double) 如实返回 NULL，不拿类型不符的控件冒充。 */
    switch (userType)
    {
    case 10: /* QString */
        return (XWidget*)XLineEdit_create(parent, 0);
    case 1: /* Bool */
        return (XWidget*)XCheckBox_create(parent, 0);
    case 2:  /* Int */
    case 3:  /* UInt */
    case 4:  /* LongLong */
    case 5:  /* ULongLong */
        return (XWidget*)XSpinBox_create(parent, 0);
    case 14: /* QDate */
        return (XWidget*)XDateEdit_create(parent, 0);
    case 15: /* QTime */
        return (XWidget*)XTimeEdit_create(parent, 0);
    case 16: /* QDateTime */
        return (XWidget*)XDateTimeEdit_create(parent, 0);
    default:
        /* 未命中 ⇒ 回落缺省实现的「自身即缺省 ⇒ NULL」口径（Qt 同）。 */
        return NULL;
    }
}

/** @brief 缺省工厂的值属性名（对标 QDefaultItemEditorFactory::
 *         valuePropertyName，qitemeditorfactory.cpp:274-299）。
 *  @note 属性名逐字取 Qt 内建表（Bool→"currentIndex"、Int/UInt/Double→
 *        "value"、QDate→"date"、QTime→"time"、QDateTime→"dateTime"、
 *        其余→"text"）。本框架控件无 QMetaProperty 式反射 ⇒ 该名是
 *        **声明性契约**（与 Qt 的表对齐）。
 *        [SP-06 2026-12-04 订正旧注] 本表**不再由委托 setModelData 回落
 *        消费**（Qt qitemdelegate.cpp:528-532 的 fallback 分支）：委托侧的
 *        值读写已改为按编辑器**类表**查注册表（本文件下方的
 *        xievp_findEditorEntry / XItemEditorFactory_editorValueText），
 *        属性名随每条登记一起声明（XItemEditorFactory_editorValuePropertyName
 *        可查）。读取仍不走 QMetaProperty 反射而走类型化回调 + EditRole
 *        格式串编码，与 Qt 的有界差异见值属性编解码注册表段。 */
static const XString* VXDefaultItemEditorFactory_valuePropertyName(
    const XItemEditorFactory* self, int userType)
{
    (void)self;
    /* 内建名表按 Qt 6.8.3 qitemeditorfactory.cpp:274-299 逐字对齐。字符串
     * 为进程级惰性单例（Qt 侧同为静态表；首次调用后不再变化）。 */
    switch (userType)
    {
    case 1: /* Bool */
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("currentIndex");
        return v;
    }
    case 2:  /* Int */
    case 3:  /* UInt */
    case 4:  /* LongLong */
    case 5:  /* ULongLong */
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("value");
        return v;
    }
    case 14: /* QDate */
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("date");
        return v;
    }
    case 15: /* QTime */
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("time");
        return v;
    }
    case 16: /* QDateTime */
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("dateTime");
        return v;
    }
    case 10: /* QString */
    default:
    {
        static XString* v = NULL;
        if (!v) v = XString_create_utf8("text");
        return v;
    }
    }
}

XVtable* XDefaultItemEditorFactory_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDefaultItemEditorFactory)
    XVTABLE_INHERIT_XCLASS(XItemEditorFactory);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_CreateEditor,
                             VXDefaultItemEditorFactory_createEditor);
    XVTABLE_OVERLOAD_DEFAULT(EXItemEditorFactory_ValuePropertyName,
                             VXDefaultItemEditorFactory_valuePropertyName);
    return XVTABLE_DEFAULT;
}

void XDefaultItemEditorFactory_init(XDefaultItemEditorFactory* self)
{
    if (!self) return;
    XItemEditorFactory_init(&self->m_base);
    XClassSetVtable(self, XDefaultItemEditorFactory);
}

XDefaultItemEditorFactory* XDefaultItemEditorFactory_create(void)
{
    XDefaultItemEditorFactory* self =
        (XDefaultItemEditorFactory*)XMemory_malloc(
            sizeof(*self), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XDefaultItemEditorFactory_init(self);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 编辑器值属性编解码注册表 ====================
 *
 * 对标 Qt `qitemdelegate.cpp:498-533`：setEditorData 取
 * `editor->metaObject()->userProperty().name()` 后 setProperty，setModelData
 * 取同一 userProperty 读值（编辑器无 userProperty 时回落
 * `factory->valuePropertyName(EditRole.userType())`，缺省表
 * `qitemeditorfactory.cpp:274-299`）。本框架没有 moc 静态属性层
 * （XObject.h:682-781 只有运行期动态属性）⇒ 按任务书口径改用「按编辑器类表
 * 注册 getter/setter」：委托只查表，已知族由本段内建登记，自定义族由调用方
 * 经 XItemEditorFactory_registerValueProperty 登记；未登记族返回 NULL/false
 * ⇒ 委托安全跳过（等价 Qt 无 userProperty 时不写模型）。
 *
 * 查找口径：沿 vtable 父链**从派生类向基类**逐级找第一个登记（等价 Qt 沿
 * superClass() 找属性，qobjectdefs.h:676-677）；派生族未单独登记时命中基类
 * 登记（如自定义的 XSpinBox 子类沿用 "value" 编解码）。
 *
 * 注册表为进程级静态表（等价「属性属于类」），非线程安全（框架惯例：
 * 只在 GUI/主线程读写）。
 * [B7 2026-12-08 容量与名字] 旧实现是 32 项**定长**静态数组 + 32 字节
 * 定长名字缓冲：第 33 个族起登记被丢弃（内部注册静默 return、公开注册
 * 返回 false 但无诊断），长属性名被截到 31 字节。现改为：
 *   - 容量 32 起**倍增**（32→64→…→512），到上限 512 后登记**明确报错**
 *     返回 false（XERROR_PRINTF 一行，不静默丢弃）；
 *   - 属性名按需**堆分配**完整复制（不截断），替换/注销时释放。
 * 条目数组与名字是进程级懒分配（首次登记时），qt-align 泄漏门按
 * 「首遍增长、复核遍零增长」判为懒初始化（[INIT]），不是泄漏。
 */

/** @brief 注册表初始容量（族数；满后倍增扩容）。 */
#define XIEF_VALUE_PROP_CAPACITY 32
/** @brief 注册表容量上限（族数；到顶后登记报错返回 false，不静默丢弃）。 */
#define XIEF_VALUE_PROP_CAPACITY_MAX 512

/** @brief 一条「编辑器族 → 值编解码」登记。 */
typedef struct XiefValuePropertyEntry
{
    const XVtable* m_editorClass;          /**< 编辑器类表（族键；借用）。 */
    XItemEditorValueTextFn m_get;          /**< 读侧（可为 NULL）。 */
    XItemEditorValueSetFn m_set;           /**< 写侧（可为 NULL）。 */
    char* m_propertyName;                  /**< 声明性属性名副本（堆，本表拥有；
                                                NULL=未声明；动态分配、不截断）。 */
} XiefValuePropertyEntry;

static XiefValuePropertyEntry* s_xiefValueProps = NULL;
static int s_xiefValuePropCount = 0;
static int s_xiefValuePropCapacity = 0;
static bool s_xiefValuePropsReady = false;

/* ---- 文本编解码助手（Qt 6.8 QVariant::toString 格式串，逐字沿用
 *      2026-12-03 A 批的委托侧助手） ---- */

/** @brief Bool 文本：Qt QVariant::toString 的 "true"/"false" 口径。 */
static const char* xievp_boolText(bool checked)
{
    return checked ? "true" : "false";
}

/** @brief Bool 文本解析：true/1/checked/on（大小写不敏感）认真，其余假。 */
static bool xievp_parseBool(const char* text)
{
    char buf[16];
    size_t i;
    size_t n;
    if (!text) return false;
    for (i = 0, n = 0; text[i] && n + 1 < sizeof(buf); ++i) {
        char c = text[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        buf[n++] = c;
    }
    buf[n] = '\0';
    return strcmp(buf, "true") == 0 || strcmp(buf, "1") == 0 ||
           strcmp(buf, "checked") == 0 || strcmp(buf, "on") == 0;
}

/** @brief 整数 → Qt QVariant::toString 的十进制文本。 */
static void xievp_intText(int value, char* buf, size_t cap)
{
    (void)snprintf(buf, cap, "%d", value);
}

/** @brief Qt 十进制文本 → 整数（strtol 越界按 INT_MIN/INT_MAX 饱和）。 */
static int xievp_textToInt(const char* text)
{
    char* end = NULL;
    long v;
    if (!text || !*text) return 0;
    v = strtol(text, &end, 10);
    if (end == text) return 0;           /* 全非数字 ⇒ 0（Qt toInt 口径）。 */
    if (v > INT_MAX) return INT_MAX;
    if (v < INT_MIN) return INT_MIN;
    return (int)v;
}

/** @brief 时间 → Qt QVariant::toString 的 "HH:mm:ss.zzz"（毫秒恒 3 位）。 */
static void xievp_timeText(const XTime* t, char* buf, size_t cap)
{
    (void)snprintf(buf, cap, "%02d:%02d:%02d.%03d", XTime_hour(t),
                   XTime_minute(t), XTime_second(t), XTime_msec(t));
}

/** @brief "HH:mm:ss.zzz" → XTime（Qt QTime::fromString(Qt::ISODate) 口径）。 */
static XTime xievp_textToTime(const char* text)
{
    int h = 0;
    int m = 0;
    int s = 0;
    int ms = 0;
    char frac[8];
    int matched;
    if (!text) return XTime_create();
    /* [复核修复 2026-12-03，随助手搬移保留] frac 先清零：sscanf 对无小数部分
     * 输入只匹配 3 项、不写 frac，旧实现直接读 frac[0] 是未初始化局部量
     * （gcc 下随机毫秒、MSVC Debug /RTCu 下 DebugBreak）。Qt 6.8 默认
     * QTime::toString() 不带毫秒（qdatetime.cpp:2135-2148），无小数是常态。
     * %7s 截到 7 字符（'.' + 6 位，按 3 位毫秒截断）。 */
    frac[0] = '\0';
    matched = sscanf(text, "%d:%d:%d%7s", &h, &m, &s, frac);
    if (matched >= 3) {
        if (matched >= 4 && frac[0] == '.') {
            int i;
            int digits = 0;
            int val = 0;
            for (i = 1; frac[i] && digits < 3 && frac[i] >= '0' &&
                        frac[i] <= '9'; ++i) {
                val = val * 10 + (frac[i] - '0');
                ++digits;
            }
            while (digits < 3) { val *= 10; ++digits; }
            ms = val;
        }
    }
    return XTime_create_time(h, m, s, ms);
}

/** @brief 日期 → Qt QVariant::toString 的 ISO "yyyy-MM-dd"。 */
static void xievp_dateText(const XDate* d, char* buf, size_t cap)
{
    (void)snprintf(buf, cap, "%04d-%02d-%02d", XDate_year(d), XDate_month(d),
                   XDate_day(d));
}

/** @brief "yyyy-MM-dd" → XDate（Qt::ISODate 口径）。 */
static XDate xievp_textToDate(const char* text)
{
    int y = 0;
    int m = 0;
    int d = 0;
    if (!text || sscanf(text, "%d-%d-%d", &y, &m, &d) != 3)
        return XDate_create();
    return XDate_create_date(y, m, d);
}

/** @brief 日期时间 → Qt QVariant::toString 的 "yyyy-MM-ddTHH:mm:ss.zzz"。
 *  @note [复核修复 2026-12-04] buf==NULL 或 cap==0 直接返回：旧实现先
 *        snprintf(buf,0,...)（不写终止符）再 strlen(buf) ⇒ 越界读/空指针
 *        解引用（公共入口 editorValueText(editor,NULL,0) 实测 SIGSEGV）。 */
static void xievp_dateTimeText(const XDateTime* dt, char* buf, size_t cap)
{
    XDate date = XDateTime_date(dt);
    XTime time = XDateTime_time(dt);
    char timeBuf[32];
    if (!buf || cap == 0) return;
    xievp_dateText(&date, buf, cap);
    xievp_timeText(&time, timeBuf, sizeof(timeBuf));
    (void)snprintf(buf + strlen(buf), cap - strlen(buf), "T%s", timeBuf);
}

/** @brief "yyyy-MM-ddTHH:mm:ss.zzz" → XDateTime（Qt::ISODate 口径）。 */
static XDateTime xievp_textToDateTime(const char* text)
{
    char dateBuf[16];
    size_t i;
    size_t n = 0;
    XDate date;
    XTime time;
    if (!text) return XDateTime_create();
    for (i = 0; text[i] && text[i] != 'T' && text[i] != ' ' &&
                n + 1 < sizeof(dateBuf); ++i)
        dateBuf[n++] = text[i];
    dateBuf[n] = '\0';
    date = xievp_textToDate(dateBuf);
    time = xievp_textToTime(text[i] ? text + i + 1 : "");
    if (!XDate_isValid(&date) || !XTime_isValid(&time))
        return XDateTime_create();
    return XDateTime_create_datetime(date, time);
}

/* ---- 内建族编解码（缺省工厂 XDefaultItemEditorFactory 的已知族） ---- */

/** @brief XLineEdit：EditRole 文本直读直写 + 装初值后全选。 */
static const char* xievp_getLineEdit(const XWidget* editor, char* buf,
                                     size_t cap)
{
    (void)buf;
    (void)cap;
    return XLineEdit_text((const XLineEdit*)editor);
}

static bool xievp_setLineEdit(XWidget* editor, const char* text)
{
    XLineEdit_setText((XLineEdit*)editor, text);
    /* 装初值后全选：对齐 Qt QExpandingLineEdit 的 selectAllOnFocus
     * （QStyledItemDelegate::eventFilter 在编辑会话开始时全选，键入即整体
     * 替换）。旧委托路径即 setText + selectAll，此处逐位保留。 */
    XLineEdit_selectAll((XLineEdit*)editor);
    return true;
}

#if XCHECKBOX_ON && XABSTRACTBUTTON_ON
/** @brief XCheckBox：bool（"true"/"false"，Qt Bool 口径）。 */
static const char* xievp_getCheckBox(const XWidget* editor, char* buf,
                                     size_t cap)
{
    (void)buf;
    (void)cap;
    return xievp_boolText(XCheckBox_checkState((const XCheckBox*)editor) !=
                          XCheckState_Unchecked);
}

static bool xievp_setCheckBox(XWidget* editor, const char* text)
{
    XCheckBox_setCheckState((XCheckBox*)editor,
                            xievp_parseBool(text) ? XCheckState_Checked
                                                  : XCheckState_Unchecked);
    return true;
}
#endif /* XCHECKBOX_ON && XABSTRACTBUTTON_ON */

#if XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON
/** @brief XSpinBox：int 十进制文本（Qt Int 口径）。 */
static const char* xievp_getSpinBox(const XWidget* editor, char* buf,
                                    size_t cap)
{
    if (!buf || cap == 0) return NULL; /* 无缓冲：不做查询（见公共入口注）。 */
    xievp_intText(XSpinBox_value((const XSpinBox*)editor), buf, cap);
    return buf;
}

static bool xievp_setSpinBox(XWidget* editor, const char* text)
{
    XSpinBox_setValue((XSpinBox*)editor, xievp_textToInt(text));
    return true;
}
#endif /* XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON */

#if XDATETIMEEDIT_ON && XABSTRACTSPINBOX_ON
/** @brief XDateEdit：ISO 日期 "yyyy-MM-dd"。 */
static const char* xievp_getDateEdit(const XWidget* editor, char* buf,
                                     size_t cap)
{
    XDate d;
    if (!buf || cap == 0) return NULL;
    d = XDateTimeEdit_date((const XDateTimeEdit*)editor);
    xievp_dateText(&d, buf, cap);
    return buf;
}

static bool xievp_setDateEdit(XWidget* editor, const char* text)
{
    XDate d = xievp_textToDate(text);
    if (!XDate_isValid(&d)) return false; /* 不可解析：保持原值（Qt 拒写）。 */
    XDateTimeEdit_setDate((XDateTimeEdit*)editor, &d);
    return true;
}

/** @brief XTimeEdit：ISO 时间 "HH:mm:ss.zzz"。 */
static const char* xievp_getTimeEdit(const XWidget* editor, char* buf,
                                     size_t cap)
{
    XTime t;
    if (!buf || cap == 0) return NULL;
    t = XDateTimeEdit_time((const XDateTimeEdit*)editor);
    xievp_timeText(&t, buf, cap);
    return buf;
}

static bool xievp_setTimeEdit(XWidget* editor, const char* text)
{
    XTime t = xievp_textToTime(text);
    if (!XTime_isValid(&t)) return false;
    XDateTimeEdit_setTime((XDateTimeEdit*)editor, &t);
    return true;
}

/** @brief XDateTimeEdit：ISO 日期时间 "yyyy-MM-ddTHH:mm:ss.zzz"。 */
static const char* xievp_getDateTimeEdit(const XWidget* editor, char* buf,
                                         size_t cap)
{
    const XDateTime* dt;
    if (!buf || cap == 0) return NULL;
    dt = XDateTimeEdit_dateTime((const XDateTimeEdit*)editor);
    if (!dt) return NULL;
    xievp_dateTimeText(dt, buf, cap);
    return buf;
}

static bool xievp_setDateTimeEdit(XWidget* editor, const char* text)
{
    XDateTime dt = xievp_textToDateTime(text);
    if (!XDateTime_isValid(&dt)) return false;
    XDateTimeEdit_setDateTime((XDateTimeEdit*)editor, &dt);
    return true;
}
#endif /* XDATETIMEEDIT_ON && XABSTRACTSPINBOX_ON */

/** @brief 按类表查登记下标；未登记返回 -1。 */
static int xievp_indexOfClass(const XVtable* editorClass)
{
    int i;
    if (!editorClass) return -1;
    for (i = 0; i < s_xiefValuePropCount; ++i)
        if (s_xiefValueProps[i].m_editorClass == editorClass)
            return i;
    return -1;
}

/** @brief 释放一条登记持有的属性名并清零条目（值侧所有权随条目）。 */
static void xievp_entryReset(XiefValuePropertyEntry* e)
{
    if (!e) return;
    if (e->m_propertyName)
        XMemory_free(e->m_propertyName, XCLASS_DEFAULT_MEMORY_TYPE);
    XMemset(e, 0, sizeof(*e));
}

/** @brief 复制声明性属性名（**动态分配，完整长度不截断**；NULL/空串 ⇒ NULL）。 */
static char* xievp_dupName(const char* src)
{
    size_t n;
    char* dst;
    if (!src || !*src) return NULL;
    n = strlen(src);
    dst = (char*)XMemory_malloc(n + 1, XCLASS_DEFAULT_MEMORY_TYPE);
    if (!dst) return NULL;
    XMemcpy(dst, src, n + 1);
    return dst;
}

/** @brief 保证注册表能容纳 need 条（满则容量**倍增**，上限 MAX）。
 *  @return 能容纳 true；need 超过硬上限或分配失败 false（调用方报错）。 */
static bool xievp_ensureCapacity(int need)
{
    int newCap;
    XiefValuePropertyEntry* grown;
    if (need <= s_xiefValuePropCapacity) return true;
    if (need > XIEF_VALUE_PROP_CAPACITY_MAX) return false;
    newCap = s_xiefValuePropCapacity > 0 ? s_xiefValuePropCapacity
                                         : XIEF_VALUE_PROP_CAPACITY;
    while (newCap < need) {
        newCap *= 2;
        if (newCap > XIEF_VALUE_PROP_CAPACITY_MAX)
            newCap = XIEF_VALUE_PROP_CAPACITY_MAX;
    }
    /* 不用 XMemory_realloc：其 isMalloc 回退实现按**新尺寸** memcpy 旧块
     * （XMemory.c:705-719），扩容时会读越界；这里按旧条数拷贝后换块。 */
    grown = (XiefValuePropertyEntry*)XMemory_malloc(
        (size_t)newCap * sizeof(*grown), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!grown) return false;
    XMemset(grown, 0, (size_t)newCap * sizeof(*grown));
    if (s_xiefValueProps && s_xiefValuePropCount > 0)
        XMemcpy(grown, s_xiefValueProps,
                (size_t)s_xiefValuePropCount * sizeof(*grown));
    if (s_xiefValueProps)
        XMemory_free(s_xiefValueProps, XCLASS_DEFAULT_MEMORY_TYPE);
    s_xiefValueProps = grown;
    s_xiefValuePropCapacity = newCap;
    return true;
}

/** @brief 底层登记（replace=false 时已存在则不覆盖）。
 *  @return 成功 true；容量到顶/属性名分配失败 false（**不静默丢弃**）。 */
static bool xievp_registerRaw(const XVtable* editorClass, const char* name,
                              XItemEditorValueTextFn get,
                              XItemEditorValueSetFn set, bool replace)
{
    int i = xievp_indexOfClass(editorClass);
    char* nameCopy = NULL;
    if (!editorClass) return false;
    if (i >= 0 && !replace) return true;
    if (name && !(nameCopy = xievp_dupName(name))) {
        XERROR_PRINTF("XItemEditorFactory 值属性注册表：属性名分配失败，"
                      "登记被拒\n");
        return false;
    }
    if (i < 0) {
        if (!xievp_ensureCapacity(s_xiefValuePropCount + 1)) {
            XERROR_PRINTF("XItemEditorFactory 值属性注册表已满（上限 %d 族），"
                          "登记被拒（不静默丢弃）\n",
                          (int)XIEF_VALUE_PROP_CAPACITY_MAX);
            if (nameCopy)
                XMemory_free(nameCopy, XCLASS_DEFAULT_MEMORY_TYPE);
            return false;
        }
        i = s_xiefValuePropCount;
    } else if (s_xiefValueProps[i].m_propertyName) {
        /* 覆盖登记：旧名先释放（新名已在上方独立分配，失败时旧条目不变）。 */
        XMemory_free(s_xiefValueProps[i].m_propertyName,
                     XCLASS_DEFAULT_MEMORY_TYPE);
    }
    s_xiefValueProps[i].m_editorClass = editorClass;
    s_xiefValueProps[i].m_get = get;
    s_xiefValueProps[i].m_set = set;
    s_xiefValueProps[i].m_propertyName = nameCopy;
    if (i == s_xiefValuePropCount) ++s_xiefValuePropCount;
    return true;
}

/** @brief 首次使用时惰性登记内建族（已登记项不覆盖 ⇒ 调用方先行登记优先）。 */
static void xievp_ensureBuiltins(void)
{
    if (s_xiefValuePropsReady) return;
    s_xiefValuePropsReady = true;
    /* propertyName 取 Qt 6.8.3 qitemeditorfactory.cpp:274-299 的缺省表名
     * （Bool→"currentIndex"、Int/UInt/Double→"value"、QDate→"date"、
     * QTime→"time"、QDateTime→"dateTime"、其余→"text"）。 */
    (void)xievp_registerRaw(XLineEdit_class_init(), "text", xievp_getLineEdit,
                            xievp_setLineEdit, false);
#if XCHECKBOX_ON && XABSTRACTBUTTON_ON
    (void)xievp_registerRaw(XCheckBox_class_init(), "currentIndex",
                            xievp_getCheckBox, xievp_setCheckBox, false);
#endif
#if XSPINBOX_ON && XLINEEDIT_ON && XABSTRACTSPINBOX_ON
    (void)xievp_registerRaw(XSpinBox_class_init(), "value", xievp_getSpinBox,
                            xievp_setSpinBox, false);
#endif
#if XDATETIMEEDIT_ON && XABSTRACTSPINBOX_ON
    (void)xievp_registerRaw(XDateEdit_class_init(), "date", xievp_getDateEdit,
                            xievp_setDateEdit, false);
    (void)xievp_registerRaw(XTimeEdit_class_init(), "time", xievp_getTimeEdit,
                            xievp_setTimeEdit, false);
    (void)xievp_registerRaw(XDateTimeEdit_class_init(), "dateTime",
                            xievp_getDateTimeEdit, xievp_setDateTimeEdit,
                            false);
#endif
}

/** @brief 沿 vtable 父链（派生 → 基类）找编辑器族的登记。 */
static XiefValuePropertyEntry* xievp_findEditorEntry(const XWidget* editor)
{
    const XVtable* vt;
    if (!editor) return NULL;
    xievp_ensureBuiltins();
    /* 等价 XClassGetVtable；此处直读 m_vtable 以保持入参 const
     * （XClass.h:52 的宏做的是同样的字段读取）。 */
    vt = ((const XClass*)editor)->m_vtable;
    for (; vt; vt = XVtable_parent((XVtable*)vt)) {
        int i = xievp_indexOfClass(vt);
        if (i >= 0) return &s_xiefValueProps[i];
    }
    return NULL;
}

bool XItemEditorFactory_registerValueProperty(const XVtable* editorClass,
                                              const char* propertyNameUtf8,
                                              XItemEditorValueTextFn get,
                                              XItemEditorValueSetFn set)
{
    if (!editorClass) return false;
    xievp_ensureBuiltins();
    if (!get && !set)
        return XItemEditorFactory_unregisterValueProperty(editorClass);
    /* [B7 2026-12-08] 覆盖/新增统一走带扩容的底层登记：容量倍增到 512，
     * 到顶或名字分配失败**报错返回 false**（不静默丢弃）。 */
    return xievp_registerRaw(editorClass, propertyNameUtf8, get, set, true);
}

bool XItemEditorFactory_unregisterValueProperty(const XVtable* editorClass)
{
    int i;
    int j;
    xievp_ensureBuiltins();
    i = xievp_indexOfClass(editorClass);
    if (i < 0) return false;
    /* [B7 2026-12-08] 先释放被摘除条目的属性名（堆副本），再左移覆盖；
     * 左移后的尾槽是移动后的重复副本，只清零、不重复释放。 */
    xievp_entryReset(&s_xiefValueProps[i]);
    for (j = i; j + 1 < s_xiefValuePropCount; ++j)
        s_xiefValueProps[j] = s_xiefValueProps[j + 1];
    --s_xiefValuePropCount;
    XMemset(&s_xiefValueProps[s_xiefValuePropCount], 0,
            sizeof(s_xiefValueProps[0]));
    return true;
}

const char* XItemEditorFactory_editorValueText(const XWidget* editor,
                                               char* buf, size_t cap)
{
    const XiefValuePropertyEntry* e;
    /* [复核修复 2026-12-04] 无缓冲即无查询：NULL 缓冲或零容量一律返回
     * NULL 且**不写调用方内存**。公共入口统一前置守卫，避免各族 getter
     * 各写一份（DateTime 族旧实现在 cap==0 下 strlen 无终止符缓冲实崩）。 */
    if (!editor || !buf || cap == 0) return NULL;
    e = xievp_findEditorEntry(editor);
    if (!e || !e->m_get) return NULL;
    return e->m_get(editor, buf, cap);
}

bool XItemEditorFactory_setEditorValueText(XWidget* editor, const char* text)
{
    const XiefValuePropertyEntry* e = xievp_findEditorEntry(editor);
    if (!e || !e->m_set) return false;
    return e->m_set(editor, text ? text : "");
}

const char* XItemEditorFactory_editorValuePropertyName(const XWidget* editor)
{
    const XiefValuePropertyEntry* e = xievp_findEditorEntry(editor);
    if (!e) return NULL;
    /* [B7 2026-12-08] 名字是堆副本（完整长度）；未声明名 ⇒ NULL。 */
    return e->m_propertyName;
}

#endif /* XGUI_ON */
