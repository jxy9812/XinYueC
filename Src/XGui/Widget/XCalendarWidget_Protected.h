/**
 * @file       XCalendarWidget_Protected.h
 * @brief      XCalendarWidget 内部观察接口（仅供本控件实现与对齐测试使用）。
 * @details    日期文本导航器是 XCalendarWidget.c 内的私有对象（对标 Qt
 *             QCalendarTextNavigator，qcalendarwidget.cpp:607-780）；这里只
 *             暴露两个**只读**观察点，把「会话是否在途」「确认定时器是否
 *             仍注册在事件调度器上」变成可断言的事实——只靠时间窗口
 *             （短延迟 + 再等一会）无法区分「kill 漏了」与「kill 正确」，
 *             因为到期槽自身会做「触发即注销」。
 *             普通应用代码不应包含或调用本文件；实现文件与对齐测试显式
 *             包含。
 * @note       本文件依赖 XCalendarWidget.h；模块开关关闭时以下接口全部
 *             裁剪。所有接口不转移所有权。
 * @author     XinYueC 团队
 */
#ifndef XCALENDARWIDGET_PROTECTED_H
#define XCALENDARWIDGET_PROTECTED_H

#if XGUI_ON

#ifdef __cplusplus
extern "C" {
#endif

#include "XCalendarWidget.h"

#if XWIDGET_ON && XCALENDARWIDGET_ON

/**
 * @brief      日期文本层是否处于会话中（对标 Qt `m_dateFrame != null`）。
 * @details    开层（首个数字键入）到提交/取消之间为 true；Enter、失焦、
 *             到期提交、Esc、禁能之后必须为 false。
 * @param      self 目标控件；NULL 返回 false。
 * @return     会话在途返回 true。
 */
bool XCalendarWidget_isDateEditActive(const XCalendarWidget* self);

/**
 * @brief      日期文本导航器的确认定时器**是否仍注册在事件调度器上**。
 * @details    直接查调度器的定时器注册表
 *             （XAbstractEventDispatcher_timersForObject），不信任导航器
 *             缓存的 timer id——「kill 缺失但缓存已置 INVALID」的漏网也能
 *             被它抓住。Enter/失焦/禁能/到期提交之后此值必须为 false；
 *             会话在途（尚未到期）时必须为 true（负向对照）。
 * @param      self 目标控件；NULL 或无导航器返回 false。
 * @return     导航器对象名下仍有注册定时器返回 true。
 */
bool XCalendarWidget_isDateEditTimerActive(const XCalendarWidget* self);

#endif /* XWIDGET_ON && XCALENDARWIDGET_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XCALENDARWIDGET_PROTECTED_H */
