/**
 * @file       XKeySequenceEdit.h
 * @brief      XKeySequenceEdit 快捷键捕获控件（对标 Qt 6.8
 *             QKeySequenceEdit 核心公共 API）。
 * @details    功能范围：
 *             - 键盘捕获：控件获得焦点后，用户按下的修饰键+非修饰键
 *               组合被记录为快捷键序列（最多 4 组，对标默认值）；
 *             - 捕获态机（对标 Qt 6.8 录制语义）：捕获发起于获得焦点，
 *               退出捕获 = Esc（清空且不录 Esc）/ 失去焦点（弹窗焦点
 *               豁免）/ 释放键收口（释放已记录键后 1s，对标 Qt 的
 *               releaseTimer，qkeysequenceedit.cpp:423-434）/ 空闲超时
 *               （5s 无输入，防捕获态滞留键盘陷阱）；
 *               非捕获态不消费任何按键（Tab 走链、其余上抛）；
 *             - keySequence/setKeySequence/clear；
 *             - maximumSequenceLength/setMaximumSequenceLength；
 *             - finishingKey（**[项目有意偏差]**：Qt 6.8 只有 Tab/Backtab
 *               收口，Return/Enter/Esc/Backspace 均被当普通键录进序列，
 *               Backspace 仅在行编辑文本全选时才清空不录，
 *               qkeysequenceedit.cpp:32/311-317/336-341 —— 详见
 *               XKeySequenceEdit.c:347-360 与 :377-384 的偏差注记，权威锁
 *               Test/QtAlign/XKeySequenceEditAlignTest.c:18-19/254-265）：
 *               Return/Enter 确认序列，Esc 清空并结束捕获，Backspace 删除
 *               最后一组；
 *             - 信号：keySequenceChanged(XKeySequence*)/
 *               editingFinished()——录制期（逐键/Backspace）**不发射**
 *               keySequenceChanged（对标 Qt 录制路径只刷新内嵌行编辑
 *               文本），keySequenceChanged 与 editingFinished 在收口时
 *               （setKeySequence/clear/结束键/Return/失焦/1s 释放定时器）
 *               **成对发射**；
 *             - 绘制：当前序列文本居中显示（如 "Ctrl+S"）；聚焦态绘
 *               虚线焦点框（捕获中高亮色/非捕获灰），捕获中且空序列
 *               时绘 "Press shortcut" 占位（对标 Qt placeholderText）；
 *               clearButtonEnabled 开启且序列非空时右端绘清除「×」，
 *               点击命中即 clear（对标 Qt 委托内嵌行编辑的清除图标）；
 *             - XKeySequence 结构：{modifiers, key} 数组 + 计数，
 *               对标 QKeySequence 的 MultiKey 语义。
 * @note       模块总开关 XKEYSEQUENCEEDIT_ON 定义于 XGuiConfig.h。
 * @author     XinYueC 团队
 */
#ifndef XKEYSEQUENCEEDIT_H
#define XKEYSEQUENCEEDIT_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XKeySequence.h"
#include "XWidget.h"

#if XWIDGET_ON && XKEYSEQUENCEEDIT_ON

/** @brief 快捷键序列最大长度（对标 QKeySequenceEdit 默认值 4）。
 *  @note  与 `XKEYSEQUENCE_MAX_LENGTH`（XKeySequence.h）同值；保留本名
 *         是为了让既有调用点（测试/演示）不因值类型上移而改字。 */
#define XKEYSEQUENCEEDIT_MAX_LENGTH XKEYSEQUENCE_MAX_LENGTH
/** @brief 结束键组合的历史容量宏（**不再是上限**）。
 *  @note  Qt 6.8 的 finishingKeyCombinations 是 QList<QKeyCombination>，
 *         setFinishingKeyCombinations 直接整体赋值、**无条数上限**
 *         （qkeysequenceedit.cpp:220-225）。X 已把存储改为 XVector 动态
 *         容器（同 Qt 语义，超 8 条全部保留）；本宏仅为兼容旧调用点保留，
 *         不再参与任何截断判定。 */
#define XKEYSEQUENCEEDIT_MAX_FINISHING 8

/* XKeyCombination / XKeySequence 已上移到 XKeySequence.h（单一事实源）：
 * XShortcut / XAbstractButton / XLabel 与本类共用同一份定义与同一套
 * Qt 文本编解码（XKeySequence_toString / _fromString），不再各自维护
 * 一份渲染/解析代码。 */

XCLASS_DEFINE_BEGING(XKeySequenceEdit)
XCLASS_DEFINE_EXTEND_END(XKeySequenceEdit, XWidget)

typedef struct XKeySequenceEdit
{
    XWidget m_base;          /**< 基类成员；必须是第一个。 */
    /* ---- 8 字节对齐组 ---- */
    XKeySequence m_sequence; /**< 当前快捷键序列。 */
    XKeySequence m_oldSequence; /**< 确认前的旧序列。 */
    /* 结束键组合（对标 finishingKeyCombinations；默认 Tab/Backtab）。
     * Qt 6.8 是 QList<QKeyCombination>，条数**不设上限**
     * （qkeysequenceedit.cpp:220-225 直接赋值）⇒ 此处同样用框架动态容器
     * （XVector<XKeyCombination>，对象拥有），不再有固定数组/截断。
     * [Qt6.8 对齐 2026-11-22：替换原 XKeyCombination[8] + uint8 计数]。 */
    XVector* m_finishing;    /**< 结束编辑的键组合表（XVector<XKeyCombination>，
                                  对象拥有；init 播种 Tab/Backtab）。 */
    XTimerId m_idleTimer;    /**< 捕获空闲超时定时器（XTIMER_INVALID_ID=未启动；
                                  捕获期间 X 毫秒无输入自动结束捕获，防键盘陷阱；
                                  与释放键收口定时器职责分离：5s=退捕获）。 */
    XTimerId m_releaseTimer; /**< 释放键收口定时器（XTIMER_INVALID_ID=未启动；
                                  对标 Qt releaseTimer：释放已记录键后 1s
                                  finishEditing（qkeysequenceedit.cpp:423-434
                                  startTimer(1000)）；1s=收口发射信号）。 */
    int m_prevKey;           /**< 上一颗按下键（对标 Qt prevKey，初值 -1；
                                  -1=自上次收口后尚无按键 ⇒ 下一颗键先
                                  clear 再录，qkeysequenceedit.cpp:298-301）。 */
    XRect m_clearButtonRect; /**< 清除按钮命中矩形（paintEvent 记账，控件
                                  局部坐标；宽 0=不可命中；P3-35）。 */
    /* ---- 1 字节组 ---- */
    uint8_t m_maxLength;     /**< 序列最大长度（默认 4；setter 拒绝 <1 或 >4）。 */
    /* ---- 位域组（2 个布尔打包 1 字节） ---- */
    uint8_t m_clearButton : 1; /**< 清除按钮开关（默认 false）。 */
    uint8_t m_capturing : 1; /**< 捕获态机：true=捕获中（获得焦点发起，
                                  Esc/失焦/空闲超时退出）。 */
} XKeySequenceEdit;

/** @brief XKeySequenceEditclassinit（对标 Qt 同名接口）。
 * @return 返回对象指针；无效时返回 NULL。
 */
XVtable* XKeySequenceEdit_class_init(void);
void XKeySequenceEdit_init(XKeySequenceEdit* self, XWidget* parent,
                           XWidgetFlags flags);
#define XKeySequenceEdit_create(parent, flags) XKeySequenceEdit_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
/** @brief XKeySequenceEditcreateex（对标 Qt 同名接口）。
 * @param memory XMemoryType 参数。
 * @param parent 父控件指针；可为 NULL。
 * @param flags 窗口标志位组合。
 * @return 返回对象指针；无效时返回 NULL。
 */
XKeySequenceEdit* XKeySequenceEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/**
 * @brief      带初始快捷键序列创建控件（对标
 *             `QKeySequenceEdit(const QKeySequence&, QWidget*)`，
 *             qkeysequenceedit.h:40 / qkeysequenceedit.cpp:111-115）。
 * @details    先按默认构造建立控件，再走 XKeySequenceEdit_setKeySequence
 *             ——截断到 maximumSequenceLength、同值不发 change 信号等
 *             语义与 setter 完全一致（Qt 同：构造体里直接
 *             setKeySequence(keySequence)）。
 * @param      memory 对象分配所使用的 XMemoryType。
 * @param      sequence 初始序列借用指针；可为 NULL（等价空序列）。
 * @param      parent 父控件借用指针；可为 NULL。
 * @param      flags 窗口标志位组合。
 * @return     新建对象指针；失败返回 NULL。
 */
#define XKeySequenceEdit_create_2(sequence, parent, flags) \
    XKeySequenceEdit_create_2_ex(XCLASS_DEFAULT_MEMORY_TYPE, (sequence), (parent), (flags))
XKeySequenceEdit* XKeySequenceEdit_create_2_ex(XMemoryType memory,
                                               const XKeySequence* sequence,
                                               XWidget* parent,
                                               XWidgetFlags flags);

/**
 * @brief      获取当前快捷键序列（对标 keySequence）。
 */
const XKeySequence* XKeySequenceEdit_keySequence(const XKeySequenceEdit* self);
/**
 * @brief      设置快捷键序列（对标 setKeySequence）。
 */
void XKeySequenceEdit_setKeySequence(XKeySequenceEdit* self,
                                     const XKeySequence* sequence);
/**
 * @brief      清空内容（对标 Qt 同名槽）。
 */
void XKeySequenceEdit_clear(XKeySequenceEdit* self);
/**
 * @brief      获取最大序列长度。
 */
int XKeySequenceEdit_maximumSequenceLength(const XKeySequenceEdit* self);
/**
 * @brief      设置最大序列长度。
 */
void XKeySequenceEdit_setMaximumSequenceLength(XKeySequenceEdit* self, int count);
/**
 * @brief      获取清除按钮开关。
 */
bool XKeySequenceEdit_isClearButtonEnabled(const XKeySequenceEdit* self);
/**
 * @brief      设置清除按钮开关。
 */
void XKeySequenceEdit_setClearButtonEnabled(XKeySequenceEdit* self, bool enable);

/* ==================== 捕获态控制（自造面：Qt 6.8.3 无 capturing
   公开 API；仅保留有消费者的进入/查询两口） ============ */

/**
 * @brief      程序化进入捕获态（自造口；捕获通常由获得焦点自动发起，
 *             对标 Qt「recording is initiated when the widget receives
 *             the focus」）。
 *
 * @details    供 Esc 退出/空闲超时后重新武装捕获（等价用户再次点击
 *             控件）。
 */
void XKeySequenceEdit_startCapturing(XKeySequenceEdit* self);

/**
 * @brief      查询捕获态。
 * @return     true=捕获中；self 为 NULL 时返回 false。
 */
bool XKeySequenceEdit_isCapturing(const XKeySequenceEdit* self);

/* ==================== 结束键组合（对标 Qt 6.8 finishingKeyCombinations） ==== */

/**
 * @brief      获取结束键组合数量（对标 finishingKeyCombinations().size()）。
 *
 * @param      self 目标控件；可为 NULL。
 * @return     组合数量；self 为 NULL 时返回 0。
 */
int XKeySequenceEdit_finishingKeyCombinationCount(
    const XKeySequenceEdit* self);

/**
 * @brief      获取结束键组合数组（对标 finishingKeyCombinations）。
 *
 * @details    XGui 无 QList：返回内部借用数组（XVector 连续元素），元素
 *             个数由 XKeySequenceEdit_finishingKeyCombinationCount 给出；
 *             默认为 Qt 的 {Tab, Backtab}（无修饰键）。任何命中该列表的
 *             组合按下时结束编辑并发射 editingFinished()。
 *
 * @param      self 目标控件；可为 NULL。
 * @return     借用只读数组指针（空表/NULL 时返回 NULL，与
 *             XVector_constData 口径一致）；不得释放，容器修改后失效。
 */
const XKeyCombination* XKeySequenceEdit_finishingKeyCombinations(
    const XKeySequenceEdit* self);

/**
 * @brief      设置结束键组合（对标 setFinishingKeyCombinations）。
 *
 * @details    XGui 无 QList<QKeyCombination>：以 (数组, 数量) 承载，
 *             内部存入动态容器（XVector）。与 Qt 6.8
 *             qkeysequenceedit.cpp:220-225 直接整体赋 QList 同口径：
 *             **不设条数上限**（旧实现超 8 条静默截断，已修）；count<=0
 *             或 combos 为 NULL 时清空（此后仅 Return/Enter 结束编辑）。
 *
 * @param      self 目标控件。
 * @param      combos 组合数组（借用读取，不接管所有权）；可为 NULL。
 * @param      count 组合数量（任意非负值；不再受
 *             XKEYSEQUENCEEDIT_MAX_FINISHING 限制）。
 * @return     无返回值。
 */
void XKeySequenceEdit_setFinishingKeyCombinations(
    XKeySequenceEdit* self, const XKeyCombination* combos, int count);

/* ==================== 信号 ==================== */

/**
 * @brief      快捷键序列变化信号（真发射）。
 */
void* XKeySequenceEdit_keySequenceChanged_signal(XKeySequenceEdit* self,
                                                 const XKeySequence* sequence);
/**
 * @brief      编辑完成信号（真发射）。
 */
void* XKeySequenceEdit_editingFinished_signal(XKeySequenceEdit* self);

#endif /* XWIDGET_ON && XKEYSEQUENCEEDIT_ON */

#endif /* XGUI_ON */

#endif /* XKEYSEQUENCEEDIT_H */
