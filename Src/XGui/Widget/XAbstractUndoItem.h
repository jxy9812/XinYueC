/**
 * @file       XAbstractUndoItem.h
 * @brief      命令式撤销项抽象基类（对标 Qt 6.8.3 QAbstractUndoItem）。
 * @details    Qt 原文（qtextdocument.h:45-50）把 QAbstractUndoItem 定义为
 *             一个带虚析构 + 两个**纯虚**成员（undo()/redo()）的类：
 *             @code
 *             class Q_GUI_EXPORT QAbstractUndoItem
 *             {
 *             public:
 *                 virtual ~QAbstractUndoItem();
 *                 virtual void undo() = 0;
 *                 virtual void redo() = 0;
 *             };
 *             @endcode
 *             Qt 的 QTextDocument 撤销栈是**命令对象栈**
 *             （qtextdocument_p.h 的 QTextUndoCommand 继承它），文档只持有
 *             指针、撤销时按命令的 Operation 精确回滚。
 *             X 侧对齐方式：XObject 派生 + XCLASS 虚槽——两个虚槽
 *             `EXAbstractUndoItem_Undo` / `EXAbstractUndoItem_Redo`
 *             **不在基类虚表里注册缺省实现**（即 C 侧的「纯虚」标记），
 *             具体派生条目必须在自己的 class_init 里覆盖两槽，否则对外
 *             入口 `XAbstractUndoItem_undo/redo` 判空后安全返回（不假执行）。
 *             所有权由 `XTextDocument_appendUndoItem` 收归文档（〔2026-11-29
 *             单栈收口〕压入文档**单一撤销栈**的 Custom 槽，与文本快照槽共栈
 *             同游标；undo 按严格逆序消费，条目 undo 后随栈移入重做侧、
 *             redo 再压回，不提前释放）；对象本体按 XClass 惯例走
 *             `XClassDelete`（堆对象）或 `XClassDeinit`（栈对象）。
 * @note       模块开关随 XTextDocument 的 XTEXTDOCUMENT_ON（见 XGuiConfig.h）。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XABSTRACTUNDOITEM_H
#define XABSTRACTUNDOITEM_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include "XGuiConfig.h"
#include "XObject.h"
#include "XClass.h"

#if XTEXTDOCUMENT_ON

/* ==================== 虚槽枚举（两个纯虚槽） ==================== */

/**
 * @brief      XAbstractUndoItem 虚槽枚举（对标 QAbstractUndoItem 的两个纯虚
 *             成员 undo()/redo()，qtextdocument.h:48-49）。
 * @details    继承 XObject 的槽位（XObject 派生是框架 XCLASS 虚槽的载体；
 *             Qt 原文不是 QObject，此处是形态差异——但“抽象基类 + 两纯虚
 *             扩展点”的语义逐条对齐）。槽位号从 XObject 容量之后追加，
 *             派生条目直接覆盖这两槽。
 */
XCLASS_DEFINE_BEGING(XAbstractUndoItem)
XCLASS_DEFINE_ENUM(XAbstractUndoItem, Undo) = XCLASS_VTABLE_GET_SIZE(XObject),
XCLASS_DEFINE_ENUM(XAbstractUndoItem, Redo),
XCLASS_DEFINE_END(XAbstractUndoItem)

typedef struct XAbstractUndoItem XAbstractUndoItem;

/**
 * @brief      撤销项抽象基类对象；m_base 必须是首成员（多态布局铁律）。
 * @details    本类**无数据成员**（Qt 原文同样只有两个纯虚函数 + 虚析构）；
 *             具体状态由派生条目在自己的结构体尾部追加（如计数器、被改
 *             文档的指针等）。不得直接实例化本类——两槽未注册时 `isAbstract`
 *             返回 true，undo/redo 安全空转。
 */
struct XAbstractUndoItem
{
    XObject m_base; /**< 基类成员；必须是第一个（XObject 派生布局）。 */
};

/** @brief 虚槽函数签名（对标 `void QAbstractUndoItem::undo()/redo()`）。 */
typedef void (*XAbstractUndoItem_Func)(XAbstractUndoItem* self);

/* ==================== 生命周期 ==================== */

/** @brief 取得本类共享虚表（含从 XObject 继承的事件槽位；两纯虚槽留空）。 */
XVtable* XAbstractUndoItem_class_init(void);
/** @brief 栈对象初始化（XMemset 整块清零 + XObject_init + 绑定虚表）。 */
void XAbstractUndoItem_init(XAbstractUndoItem* self);
/** @brief 堆对象创建（XCLASS_DEFAULT_MEMORY_TYPE；调用方 XClassDelete）。 */
XAbstractUndoItem* XAbstractUndoItem_create_ex(XMemoryType memory);
#define XAbstractUndoItem_create() \
    XAbstractUndoItem_create_ex(XCLASS_DEFAULT_MEMORY_TYPE)

/* ==================== 纯虚入口（虚槽分派） ==================== */

/**
 * @brief 撤销（虚槽分派；对标 `QAbstractUndoItem::undo()`）。
 * @details 查对象的 `EXAbstractUndoItem_Undo` 槽并调用；派生未覆盖（抽象态）
 *          或 self/vtable 为 NULL 时安全返回，**不产生任何副作用**。
 */
void XAbstractUndoItem_undo(XAbstractUndoItem* self);
/**
 * @brief 重做（虚槽分派；对标 `QAbstractUndoItem::redo()`）。
 * @details 语义同 undo，走 `EXAbstractUndoItem_Redo` 槽。
 */
void XAbstractUndoItem_redo(XAbstractUndoItem* self);

/**
 * @brief 是否为抽象态（两个纯虚槽任一未注册即 true）。
 * @details 供装配/测试断言「派生条目真的覆盖了 undo/redo」，避免挂上一个
 *          永远不会被调用的空壳条目（本任务的核心防假要求）。
 */
bool XAbstractUndoItem_isAbstract(const XAbstractUndoItem* self);

#endif /* XTEXTDOCUMENT_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XABSTRACTUNDOITEM_H */
