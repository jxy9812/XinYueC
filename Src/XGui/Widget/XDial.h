/**
 * @file       XDial.h
 * @brief      XDial 旋钮控件（对标 Qt 6.8 QDial）。
 * @details    圆形旋钮：继承 XAbstractSlider（范围/值/步进/翻转/
 *             wrapping 全部由基类提供），本类实现圆形绘制（凹槽圆弧
 *             + 指示针 + notches 刻度）与鼠标交互（角度拖动调值）。
 *             指示针角度以**句柄位置** sliderPosition 求值（P0-18），
 *             invertedAppearance 时镜像（P0-17，QDial 的 upsideDown =
 *             !invertedAppearance）；样式选项同口径填 m_upsideDown /
 *             m_sliderPosition + m_sliderPositionSet。
 *             附加属性：notchTarget（刻度间距目标像素）、
 *             notchesVisible（是否绘制刻度）、wrapping（越界回绕：
 *             经基类 bound 虚槽覆写生效，setValue/triggerAction/滚轮
 *             全链路环绕，对标 QDialPrivate::bound）。
 * @note       模块总开关 XDIAL_ON 定义于 XGuiConfig.h；=0 时裁剪
 *             全部公共 API。依赖 XABSTRACTSLIDER_ON。
 * @author     XinYueC 团队
 ******************************************************************************/
#ifndef XDIAL_H
#define XDIAL_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "XGuiConfig.h"
#include "XAbstractSlider.h"

#if XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON

/* ==================== 类定义 ==================== */
XCLASS_DEFINE_BEGING(XDial)
XCLASS_DEFINE_EXTEND_END(XDial, XAbstractSlider)

/**
 * @brief      XDial 旋钮控件对象；m_base 必须是第一个成员。
 * @details    字段含义：
 *             - m_notchTarget：相邻刻度的目标像素间距（默认 3.7，
 *               对标 QDial::notchTarget）；
 *             - m_notchesVisible：是否绘制刻度（默认 false）；
 *             - m_dragging：鼠标拖动中（内部）。
 *             调用者不得手工修改字段；一律走公开 API。
 */
typedef struct XDial
{
    XAbstractSlider m_base;        /**< 基类成员；必须是第一个。 */
    double  m_notchTarget;         /**< 刻度间距目标像素。 */
    /* ---- 位域组（3 个布尔打包 1 字节） ---- */
    uint8_t m_notchesVisible : 1;  /**< 刻度可见。 */
    uint8_t m_wrapping : 1;        /**< 环绕（对标 QDial::wrapping）。 */
    uint8_t m_dragging : 1;        /**< 拖动中。 */
} XDial;

/* ==================== 生命周期 ==================== */

XVtable* XDial_class_init(void);
void XDial_init(XDial* self, XWidget* parent, XWidgetFlags flags);
#define XDial_create(parent, flags) XDial_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, (parent), (flags))
XDial* XDial_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags);

/* ==================== 专属属性（对标 QDial public API） ==================== */

/** @brief 查询刻度间距目标像素（默认 3.7）。 */
double XDial_notchTarget(const XDial* self);
/** @brief 设置刻度间距目标并重绘（对标 QDial::setNotchTarget：不校验
 *         取值范围，0/负值原样接受，由 notchSize 换算自行收敛）。 */
void XDial_setNotchTarget(XDial* self, double target);
/** @brief 查询刻度可见性。 */
bool XDial_notchesVisible(const XDial* self);
/** @brief 设置刻度可见并重绘。 */
void XDial_setNotchesVisible(XDial* self, bool visible);
/** @brief 查询环绕（X 自有位字段 m_wrapping；XAbstractSlider 无 wrapping
 *         字段/API，不是基类转发）。 */
bool XDial_wrapping(const XDial* self);
/** @brief 设置环绕。 */
void XDial_setWrapping(XDial* self, bool on);
/**
 * @brief 查询刻度间隔（对标 QDial::notchSize qdial.cpp:346-362）。
 * @details 量纲为**范围单位**（Qt 同），singleStep>0 时恒为其非零倍数
 *          （singleStep=0 时按 Qt 公式返回 0，与 qdial.cpp:346-362 的
 *          `singleStep * l` 末步一致），由样式层按 tickInterval 消费
 *          （对标 initStyleOption qdial.cpp:103 的
 *          option->tickInterval = notchSize()）；
 *          非 0 起点量程下不等于最大值。绘制端刻度数由
 *          (maximum + ns - 1 - minimum) / ns 得到（ns=0 时不画刻度，
 *          对标 QStyleHelper::calcLines qstylehelper.cpp:204-207）。
 */
int XDial_notchSize(const XDial* self);

/* ==================== 父类 API 宏转发（对齐库内 XRadioButton 惯例） ==================== */

#define XDial_minimum(self) XAbstractSlider_minimum((const XAbstractSlider*)(self))
#define XDial_maximum(self) XAbstractSlider_maximum((const XAbstractSlider*)(self))
#define XDial_setMinimum(self, min) XAbstractSlider_setMinimum((XAbstractSlider*)(self), (min))
#define XDial_setMaximum(self, max) XAbstractSlider_setMaximum((XAbstractSlider*)(self), (max))
#define XDial_setRange(self, min, max) XAbstractSlider_setRange((XAbstractSlider*)(self), (min), (max))
#define XDial_value(self) XAbstractSlider_value((const XAbstractSlider*)(self))
#define XDial_setValue(self, v) XAbstractSlider_setValue((XAbstractSlider*)(self), (v))
#define XDial_singleStep(self) XAbstractSlider_singleStep((const XAbstractSlider*)(self))
#define XDial_setSingleStep(self, s) XAbstractSlider_setSingleStep((XAbstractSlider*)(self), (s))
#define XDial_pageStep(self) XAbstractSlider_pageStep((const XAbstractSlider*)(self))
#define XDial_setPageStep(self, s) XAbstractSlider_setPageStep((XAbstractSlider*)(self), (s))
#define XDial_hasTracking(self) XAbstractSlider_hasTracking((const XAbstractSlider*)(self))
#define XDial_setTracking(self, e) XAbstractSlider_setTracking((XAbstractSlider*)(self), (e))
#define XDial_invertedAppearance(self) XAbstractSlider_invertedAppearance((const XAbstractSlider*)(self))
#define XDial_setInvertedAppearance(self, i) XAbstractSlider_setInvertedAppearance((XAbstractSlider*)(self), (i))
#define XDial_invertedControls(self) XAbstractSlider_invertedControls((const XAbstractSlider*)(self))
#define XDial_setInvertedControls(self, i) XAbstractSlider_setInvertedControls((XAbstractSlider*)(self), (i))
#define XDial_triggerAction(self, a) XAbstractSlider_triggerAction((XAbstractSlider*)(self), (a))
#define XDial_valueChanged_signal(self, value) XAbstractSlider_valueChanged_signal((XAbstractSlider*)(self), (value))
#define XDial_sliderPressed_signal(self) XAbstractSlider_sliderPressed_signal((XAbstractSlider*)(self))
#define XDial_sliderMoved_signal(self, position) XAbstractSlider_sliderMoved_signal((XAbstractSlider*)(self), (position))
#define XDial_sliderReleased_signal(self) XAbstractSlider_sliderReleased_signal((XAbstractSlider*)(self))
#define XDial_rangeChanged_signal(self, min, max) XAbstractSlider_rangeChanged_signal((XAbstractSlider*)(self), (min), (max))
#define XDial_actionTriggered_signal(self, action) XAbstractSlider_actionTriggered_signal((XAbstractSlider*)(self), (action))
/* Qt 的 QDial 公开 sizeHint()/minimumSizeHint()（qdial.h:39-40 覆写，
 * 恒 100x100 / 50x50）；本框架经 XWidget 同名接口取值。 */
#define XDial_sizeHint(self) XWidget_sizeHint_base((const XWidget*)(self))
#define XDial_minimumSizeHint(self) XWidget_minimumSizeHint_base((const XWidget*)(self))

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON && XABSTRACTSLIDER_ON && XDIAL_ON */

#ifdef __cplusplus
}
#endif

#endif /* XGUI_ON */

#endif /* XDIAL_H */
