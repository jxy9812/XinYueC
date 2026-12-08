/**
 * @file       XItemEditorFactory.h
 * @brief      条目编辑器工厂类型族（对标 Qt 6.8 QItemEditorFactory 家族）。
 * @details    Qt 事实源（本机源码树）：
 *             - `QtWidgets/qitemeditorfactory.h`：`QItemEditorCreatorBase`
 *               （抽象基类：虚 `createWidget(parent)` + `valuePropertyName()`）、
 *               `QItemEditorCreator<T>` / `QStandardItemEditorCreator<T>`
 *               （模板实现）、`QItemEditorFactory`（虚 `createEditor(userType,
 *               parent)` + 虚 `valuePropertyName(userType)` +
 *               `registerEditor(userType, creator)` 接管所有权 +
 *               静态 `defaultFactory()/setDefaultFactory()`）；
 *             - `qitemeditorfactory.cpp:138-146`：缺省 `createEditor` 先在
 *               `creatorMap` 查 userType，命中即 `creator->createWidget(parent)`；
 *               未命中时若非自身则回落 `defaultFactory()->createEditor(...)`，
 *               否则返回 nullptr；
 *             - 缺省工厂（Qt 私有 `QDefaultItemEditorFactory`，
 *               `qitemeditorfactory_p.h`）：内建常见 userType→编辑器映射；
 *             - `qitemdelegate.cpp:472-494`：委托 `createEditor` 取
 *               `d->f ?: QItemEditorFactory::defaultFactory()`，并以
 *               `index.data(Qt::EditRole).userType()` 为 userType。
 *
 *             **继承关系口径**：Qt 的 `QItemEditorFactory` **不继承 QObject**
 *             （普通多态类，靠虚函数扩展）；本框架以 XClass 作为多态/生命周期
 *             基座 ⇒ 三个类均为 `XObject` 派生（XClass vtable 承载虚槽），
 *             与 Qt 的「无 QObject 基」差异记录在此。
 *
 *             C 侧扩展方式（替代 Qt 的模板 QItemEditorCreator<T>）：
 *             `XItemEditorCreator`（本文件）以函数指针 + 属性名承载创建逻辑，
 *             是 `XItemEditorCreatorBase` 的具体子类；需要更复杂行为时按
 *             框架惯例派生并覆写两个虚槽。
 *
 *             **[SP-06 2026-12-04] 编辑器值属性编解码注册表**：Qt 的
 *             setEditorData/setModelData 按 `editor->metaObject()->
 *             userProperty()` 对**任意编辑器**读写（qitemdelegate.cpp:
 *             498-533）。本框架无 moc 静态属性层（XObject.h:682-781 明记
 *             只有运行期动态属性）⇒ 不新造反射层，改按编辑器**类表**登记
 *             getter/setter（本文件下方「值属性编解码注册表」段）：
 *             覆盖缺省工厂已知全部族（XLineEdit/XCheckBox/XSpinBox/
 *             XDateEdit/XTimeEdit/XDateTimeEdit），并允许调用方登记自定义
 *             编辑器族；未登记族仍安全跳过。委托侧只查表，不再按控件族
 *             写 if 链。
 * @note       模块开关跟随 XGUI_ON / XITEMDELEGATE_ON；无独立开关。
 * @author     XinYueC 团队
 */
#ifndef XITEMEDITORFACTORY_H
#define XITEMEDITORFACTORY_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h> /* size_t：值属性编解码回调的文本缓冲长度。 */
#include "XGuiConfig.h"
#include "XObject.h"
#include "XWidget.h"
#include "XString.h"
#include "XMap.h"
#include "XVector.h"

/* ==================== XItemEditorCreatorBase（抽象基类） ==================== */

/**
 * @brief 编辑器创建者抽象基类（对标 QItemEditorCreatorBase）。
 * @details 两个纯虚槽：
 *          - `CreateWidget`：`XWidget* (*)(const XItemEditorCreatorBase*,
 *            XWidget* parent)`——新建编辑器控件（parent 归调用方，Qt 同）；
 *          - `ValuePropertyName`：`const XString* (*)(const
 *            XItemEditorCreatorBase*)`——编辑器承载值的属性名（借用，
 *            随创建者存活；无则 NULL）。
 */
XCLASS_DEFINE_BEGING(XItemEditorCreatorBase)
XCLASS_DEFINE_ENUM(XItemEditorCreatorBase, CreateWidget) =
    XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XItemEditorCreatorBase, ValuePropertyName),
XCLASS_DEFINE_END(XItemEditorCreatorBase)

typedef struct XItemEditorCreatorBase
{
    XObject m_base; /**< 基类成员；必须是第一个。 */
} XItemEditorCreatorBase;

/** @brief 初始化基类共享虚表（首次调用建表并继承 XObject）。 */
XVtable* XItemEditorCreatorBase_class_init(void);
/** @brief 初始化嵌入式创建者基类对象。 */
void XItemEditorCreatorBase_init(XItemEditorCreatorBase* self);
/** @brief 虚槽分派：新建编辑器（未绑定虚表回落缺省 NULL）。 */
XWidget* XItemEditorCreatorBase_createWidget(const XItemEditorCreatorBase* self,
                                            XWidget* parent);
/** @brief 虚槽分派：值属性名（借用；缺省 NULL）。 */
const XString* XItemEditorCreatorBase_valuePropertyName(
    const XItemEditorCreatorBase* self);

/* ==================== XItemEditorCreator（函数指针具体子类） ==================== */

/** @brief 创建回调：返回新编辑器（可为 NULL）；user 为注册时透传指针。 */
typedef XWidget* (*XItemEditorCreateWidgetFn)(void* user, XWidget* parent);

/**
 * @brief 函数指针创建者（对标 QItemEditorCreator<T> 的 C 形态）。
 * @details 字段 `m_valuePropertyName` 为本类**拥有**的 XString（析构释放）；
 *          `m_user` 为借用透传指针（不释放，生命周期归注册方）。
 */
XCLASS_DEFINE_BEGING(XItemEditorCreator)
XCLASS_DEFINE_EXTEND_END(XItemEditorCreator, XItemEditorCreatorBase)

typedef struct XItemEditorCreator
{
    XItemEditorCreatorBase m_base; /**< 基类成员；必须是第一个。 */
    XItemEditorCreateWidgetFn m_createWidget; /**< 创建回调（NULL=不创建）。 */
    XString* m_valuePropertyName;             /**< 值属性名（拥有）。 */
    void* m_user;                             /**< 回调透传指针（借用）。 */
} XItemEditorCreator;

/** @brief 初始化具体创建者（create 可为 NULL；propNameUtf8 可为 NULL）。 */
void XItemEditorCreator_init(XItemEditorCreator* self,
                             XItemEditorCreateWidgetFn create,
                             const char* propNameUtf8, void* user);
/** @brief 堆分配创建者（调用方拥有；随工厂 registerEditor 移交所有权）。 */
XItemEditorCreator* XItemEditorCreator_create(XItemEditorCreateWidgetFn create,
                                              const char* propNameUtf8,
                                              void* user);

/* ==================== XItemEditorFactory（工厂） ==================== */

/**
 * @brief 编辑器工厂（对标 QItemEditorFactory）。
 * @details 虚槽：
 *          - `CreateEditor`：`XWidget* (*)(const XItemEditorFactory*,
 *            int userType, XWidget* parent)`；
 *          - `ValuePropertyName`：`const XString* (*)(const
 *            XItemEditorFactory*, int userType)`。
 *          缺省 `CreateEditor` 实现按 qitemeditorfactory.cpp:138-146：
 *          creatorMap 命中 ⇒ `creator->createWidget(parent)`；未命中 ⇒
 *          若本工厂不是 `defaultFactory()` 则回落缺省工厂，否则 NULL。
 */
XCLASS_DEFINE_BEGING(XItemEditorFactory)
XCLASS_DEFINE_ENUM(XItemEditorFactory, CreateEditor) =
    XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XItemEditorFactory, ValuePropertyName),
XCLASS_DEFINE_END(XItemEditorFactory)

typedef struct XItemEditorFactory
{
    XObject m_base;   /**< 基类成员；必须是第一个。 */
    XMap* m_creatorMap; /**< userType(int) → XItemEditorCreatorBase*（**借用**；
                             值侧**不**注册析构——同一 creator 可被多个
                             userType 共享，逐槽释放会双释放）。 */
    XVector* m_ownedCreators; /**< 本工厂拥有的创建者去重表（元素
                             XItemEditorCreatorBase*）：registerEditor 首次
                             见到即登记，**工厂析构时逐个释放一次**。
                             对齐 Qt 的「共享 creator 存活到最后一个引用
                             消失」语义（延迟释放为已登记的有界差异：
                             Qt 在最后一个引用解除时立即删）。 */
} XItemEditorFactory;

XVtable* XItemEditorFactory_class_init(void);
void XItemEditorFactory_init(XItemEditorFactory* self);
/** @brief 堆分配工厂（调用方拥有；setDefaultFactory 不接管所有权）。 */
XItemEditorFactory* XItemEditorFactory_create(void);

/**
 * @brief 虚槽分派：为 userType 新建编辑器（对标 createEditor）。
 * @param self 目标工厂；可为 NULL（返回 NULL）。
 * @param userType 值类型标签（Qt QMetaType 数值；本库模型 EditRole 为
 *        XString 文本 ⇒ 恒 10=QString）。
 * @param parent 父控件（借用）。
 * @return 新编辑器（调用方接管）；无匹配返回 NULL。
 */
XWidget* XItemEditorFactory_createEditor(const XItemEditorFactory* self,
                                        int userType, XWidget* parent);
/** @brief 虚槽分派：userType 的值属性名（借用；缺省 NULL）。 */
const XString* XItemEditorFactory_valuePropertyName(
    const XItemEditorFactory* self, int userType);

/**
 * @brief 注册创建者（**接管所有权**；对标 registerEditor）。
 * @details 同 userType 已存在时先释放旧创建者（Qt 同）；creator 为 NULL
 *          等价于移除该 userType 的注册。注册表懒建，失败静默（调用方
 *          仍拥有 creator——失败时**不**释放，与「成功才接管」一致）。
 */
void XItemEditorFactory_registerEditor(XItemEditorFactory* self, int userType,
                                       XItemEditorCreatorBase* creator);

/** @brief 缺省工厂（对标静态 defaultFactory；惰性创建、进程级单例、借用）。 */
const XItemEditorFactory* XItemEditorFactory_defaultFactory(void);
/** @brief 设置缺省工厂（**接管所有权**；NULL 复位为惰性内建缺省）。 */
void XItemEditorFactory_setDefaultFactory(XItemEditorFactory* factory);
/**
 * @brief 当前进程缺省工厂是否仍是**内建**缺省（未被 setDefaultFactory 替换）。
 * @details 委托 createEditor 的 Qt 回落链是
 *          `factory = d->f ?: QItemEditorFactory::defaultFactory()`
 *          （qitemdelegate.cpp:479-482）。本框架的内建缺省工厂对 QString
 *          产裸 XLineEdit，而缺省编辑路径由委托内嵌 XItemLineEditor 承载
 *          （Return/Esc/Tab 键处理与主题类名，已登记的有界差异）⇒ 委托
 *          需要区分「内建缺省（走内嵌编辑器）」与「应用经 setDefaultFactory
 *          换装的缺省工厂（按 Qt 链消费）」。Qt 侧无此探针：它的内建缺省
 *          QDefaultItemEditorFactory 本身就在工厂层，不需要区分。
 * @return 内建缺省在效返回 true；装设了自定义缺省工厂返回 false。
 * @note 只读探针：不触发内建单例的惰性创建、不分配内存。
 */
bool XItemEditorFactory_defaultFactoryIsBuiltin(void);

/* ==================== 编辑器值属性编解码注册表（对标 Qt userProperty 反射） ====================
 *
 * Qt 事实源（本机源码树）：`qitemdelegate.cpp:498-512` 的 setEditorData
 * 取 `editor->metaObject()->userProperty().name()` 后 `setProperty(n, v)`；
 * `:521-533` 的 setModelData 取同一 userProperty 读值，编辑器无 userProperty
 * 时回落 `factory->valuePropertyName(EditRole.userType())`（缺省表见
 * `qitemeditorfactory.cpp:274-299`）。即「按编辑器**对象所属类**反射读写
 * 类型值」。
 *
 * 本框架没有 moc/静态属性表（XObject.h:682-781 明记「静态属性层未实现」，
 * 只有运行期动态属性 setProperty/property）⇒ 按任务书口径**不新造大反射层**，
 * 改为**注册式属性描述**：调用方按编辑器类表登记一对
 * getter/setter（类型值 ↔ EditRole 文本），委托的 setEditorData/setModelData
 * 统一查表；未登记族安全跳过（不崩、不碰模型——等价 Qt「无 userProperty
 * 则不写」）。缺省工厂已知族由本模块**惰性内建登记**（见 XItemEditorFactory.c）。
 *
 * 键是**编辑器类表**（XVtable*）而不是 userType：Qt 的 userProperty 也按
 * 编辑器对象的类解析；本库模型 EditRole 只承载 XString 文本 ⇒ 委托
 * createEditor 的 userType 恒 10（QString），拿 userType 区分不了族。
 * 查找沿 vtable 父链**从派生类向基类**（XClassGetVtable → XVtable_parent，
 * 等价 Qt 沿 superClass() 找属性，qobjectdefs.h:676-677）：派生族未单独
 * 登记时命中基类登记。
 *
 * 注册表是**进程级**（等价 Qt 属性属于类而非实例）且非线程安全——按框架
 * 惯例只在 GUI/主线程使用。容量按需**倍增扩容**（初始 32 项、上限 512 项；
 * 到顶后登记返回 false 并打印错误，不再静默丢弃）；属性名按需**堆分配**
 * 完整复制（无 31 字节截断），替换/注销时释放，不保留调用方指针。
 */

/**
 * @brief 读编辑器当前值 → EditRole 文本（对标 Qt userProperty 读侧）。
 * @param editor 编辑器控件（非 NULL）。
 * @param buf    调用方文本缓冲（返回 buf 时内容写在这里）。
 * @param cap    buf 容量（字节，含结尾 NUL）。
 * @return UTF-8 文本（buf 内或编辑器自持的借用串）；无值返回 NULL。
 * @note **公共入口保证**：`XItemEditorFactory_editorValueText` 对
 *       `buf == NULL` 或 `cap == 0` 一律返回 NULL 并**不调用回调**（不写
 *       调用方内存）——「无缓冲」不是合法的值查询，但没有副作用的空查询
 *       必须安全（2026-12-04 复核：DateTime 族旧实现 cap==0 时先
 *       snprintf(buf,0) 再 strlen 无终止符缓冲 ⇒ 越界读/SIGSEGV，已根修）。
 *       回调本身仍应假定 buf 非 NULL 且 cap>0。
 * @note 有界差异：Qt 往返 QVariant 类型值，本库 EditRole 只有 XString 文本
 *       通道 ⇒ 本回调即「类型值 → Qt6.8 QVariant::toString 格式串」的等价
 *       编码点（内建族：Int 十进制 / Bool true|false / QDate yyyy-MM-dd /
 *       QTime HH:mm:ss.zzz / QDateTime yyyy-MM-ddTHH:mm:ss.zzz）。
 */
typedef const char* (*XItemEditorValueTextFn)(const XWidget* editor,
                                              char* buf, size_t cap);

/**
 * @brief EditRole 文本 → 写入编辑器（对标 Qt `setProperty(userProperty, v)`）。
 * @param editor 编辑器控件（非 NULL）。
 * @param text   EditRole 文本（非 NULL；调用方已把缺失值折成空串）。
 * @return true=已写入；false=文本不可解析（**保持编辑器原值**，等价 Qt
 *         类型不匹配的 QVariant 写静态属性被拒）。
 */
typedef bool (*XItemEditorValueSetFn)(XWidget* editor, const char* text);

/**
 * @brief 登记/替换某编辑器族的 EditRole 值编解码（对标 Qt 的 userProperty
 *        可达性；替代按控件族硬编码 if 链）。
 * @param editorClass    编辑器类表（如 `XSpinBox_class_init()`）；NULL 失败。
 * @param propertyNameUtf8 声明性属性名（对齐 Qt qitemeditorfactory.cpp:
 *        274-299 的表，如 "value"/"currentIndex"/"date"/"text"）；可为 NULL。
 *        该名只作**声明/诊断**用途（本框架无按名反射），按完整长度
 *        动态复制进注册表。
 * @param get 读侧回调（可为 NULL：只写不读）。
 * @param set 写侧回调（可为 NULL：只读不写）。
 * @return 成功返回 true；容量到硬上限（512 项）、属性名分配失败或参数
 *         非法返回 false（前者打印错误行，不静默丢弃）。
 * @note `get==NULL && set==NULL` 等价于**注销**该族（对齐 registerEditor
 *       传 NULL 的移除语义），已注册则摘除并返回 true。
 * @note 同一类表重复登记**后者生效**（对齐 registerEditor 覆盖旧 creator）。
 * @note 内建族在首次读写时惰性登记：若调用方在首次读写**之前**登记同名类，
 *       内建登记不会覆盖（调用方优先）；首次读写之后再登记才替换内建。
 */
bool XItemEditorFactory_registerValueProperty(const XVtable* editorClass,
                                              const char* propertyNameUtf8,
                                              XItemEditorValueTextFn get,
                                              XItemEditorValueSetFn set);

/**
 * @brief 注销某编辑器族的注册（等价 registerValueProperty(类, NULL, NULL, NULL)）。
 * @return 该族原有登记被摘除返回 true；未登记返回 false。
 */
bool XItemEditorFactory_unregisterValueProperty(const XVtable* editorClass);

/**
 * @brief 查编辑器族的值编解码：读当前值 → EditRole 文本。
 * @return UTF-8 文本（buf 内或借用）；编辑器 NULL、该族未登记、buf 为
 *         NULL 或 cap==0 返回 NULL（委托据此安全跳过回写；无缓冲查询不写
 *         调用方内存，见 XItemEditorValueTextFn 注）。
 */
const char* XItemEditorFactory_editorValueText(const XWidget* editor,
                                               char* buf, size_t cap);

/**
 * @brief 查编辑器族的值编解码：把 EditRole 文本写进编辑器。
 * @return 已写入 true；编辑器 NULL、该族未登记或该族未提供写侧返回 false
 *         （委托据此安全跳过装初值）。
 */
bool XItemEditorFactory_setEditorValueText(XWidget* editor, const char* text);

/**
 * @brief 查编辑器族登记的声明性属性名（对标 Qt `userProperty().name()`）。
 * @return 借用 UTF-8 名；编辑器 NULL、该族未登记或未声明名字返回 NULL。
 * @note 本框架没有按名反射（XObject.h「静态属性层未实现」），该名只用于
 *       诊断/对齐声明；实际读写走 editorValueText/setEditorValueText。
 * @note [B7 2026-12-08] 返回值指向注册表拥有的堆副本：在该族被替换登记
 *       或注销之前保持有效（不截断，完整长度）。
 */
const char* XItemEditorFactory_editorValuePropertyName(const XWidget* editor);


/* ==================== XDefaultItemEditorFactory（缺省工厂） ==================== */

/**
 * @brief 缺省编辑器工厂（对标 Qt 私有 QDefaultItemEditorFactory）。
 * @details 覆写 `CreateEditor` 内建映射（Qt qitemeditorfactory.cpp 缺省表
 *          的本仓可用子集）：
 *          - 10 QString   ⇒ XLineEdit
 *          - 1  Bool      ⇒ XCheckBox
 *          - 2  Int / 3 UInt / 4 LongLong / 5 ULongLong ⇒ XSpinBox
 *          - 14 QDate ⇒ XDateEdit、15 QTime ⇒ XTimeEdit、16 QDateTime ⇒
 *            XDateTimeEdit
 *          其余（如 6 Double——本仓无 XDoubleSpinBox）返回 NULL（如实缺失，
 *          不拿类型不符的控件冒充）。
 */
XCLASS_DEFINE_BEGING(XDefaultItemEditorFactory)
XCLASS_DEFINE_EXTEND_END(XDefaultItemEditorFactory, XItemEditorFactory)

typedef struct XDefaultItemEditorFactory
{
    XItemEditorFactory m_base; /**< 基类成员；必须是第一个。 */
} XDefaultItemEditorFactory;

XVtable* XDefaultItemEditorFactory_class_init(void);
void XDefaultItemEditorFactory_init(XDefaultItemEditorFactory* self);
XDefaultItemEditorFactory* XDefaultItemEditorFactory_create(void);

#ifdef __cplusplus
}
#endif
#endif /* XGUI_ON */
#endif /* XITEMEDITORFACTORY_H */
