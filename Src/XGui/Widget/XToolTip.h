/**
 * @file       XToolTip.h
 * @brief      XToolTip 工具提示静态 API 类（对标 Qt 6.8 QToolTip 全部
 *             公共 API）。
 * @details    功能范围：
 *             - showText(pos,text,widget,rect,msecShowTime)/hideText/
 *               isVisible/text；
 *             - 外观：font/setFont、palette/setPalette（XGui 使用
 *               XPalette 值类型，可用时直接存储与应用到提示控件）；
 *             - 实现为模块级静态状态：当前文本（XString* 拥有）、可见
 *               标志、位置、关联控件（借用）、已存锚定矩形（值，
 *               tipChanged 判重）；首次 showText 时惰性创建全局顶层
 *               提示控件（XLabel 优先，XLABEL_ON=0 时退化为仅存储不
 *               显示），无窗口环境安全退化。非 NULL 锚控件上惰性装载
 *               事件过滤器（独立 XObject，不占锚控件虚槽）：鼠标移出
 *               已存 rect 或离开锚控件 ⇒ hideTip 式 300ms 淡出收提示
 *               （qtooltip.cpp:283-332 的 Leave/MouseMove 分支）。
 * @note       模块沿用 XGuiConfig.h 既有控件开关模式：无新开关，直接
 *             在 XWIDGET_ON 下编译。msecShowTime 与 Qt 同口径接入自动
 *             隐藏定时（QTipLabel::restartExpireTimer，qtooltip.cpp:167-176：
 *             `time = msecDisplayTime > 0 ? msecDisplayTime
 *                                        : 10000 + 40 * max(0, len - 100)`；
 *             实现见 XToolTip.c 的 xtooltip_restartExpire），到期立即收起。
 *             hideText 走 QTipLabel::hideTip 的 **300ms 延迟隐藏**
 *             （hideTimer，qtooltip.cpp:251-255）：淡出期间 isVisible() 仍为
 *             true，到点才隐藏并清空文本；XGui 无窗口不透明度/淡出动画
 *             子系统，故只复刻延迟与状态时序、不画透明度渐变。
 * @author     XinYueC 团队
 */
#ifndef XTOOLTIP_H
#define XTOOLTIP_H

#if XGUI_ON
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "XGuiConfig.h"
#include "XString.h"
#include "XWidget.h"
#include "XGeometry.h"
#include "XFont.h"
#include "XPalette.h"

#if XWIDGET_ON

/* ==================== 静态 API（对标 QToolTip 全部公共 API） ==================== */

/**
 * @brief      显示工具提示（对标 QToolTip::showText）。
 * @details    保存文本（深拷贝）、关联控件与锚定矩形，更新可见状态，
 *             创建/复用全局顶层提示控件并移动到落位点后显示；关联控件
 *             仅借用存储，不取得所有权。落位逐条对齐 Qt
 *             QTipLabel::placeTip（qtooltip.cpp:369-400）：**提示左上角 =
 *             兴趣点 + 光标偏移 (2, 光标尺寸高)**，再按目标屏**屏幕几何**
 *             （`screen->geometry()`，含任务栏）越右/下缘回退、逐边钳入；
 *             **rect 只用于判重与移出隐藏，
 *             不参与落位**（placeTip 全文不读 rect）。无窗口环境
 *             （XWIDGET_ON=0 或平台无窗口）下安全退化：仅存储状态不显示。
 * @param      x 兴趣点 X 坐标（全局/屏幕坐标；对标 Qt 的 pos 参数）。
 *             提示左上角 = x + 2，再按 placeTip 收边（见 rect 说明）；
 *             **不因 rect 改变而改变落位**。
 * @param      y 兴趣点 Y 坐标。提示左上角 = y + 光标尺寸高（Qt：
 *             `platformScreen->cursor()->size().height()`，
 *             qtooltip.cpp:373-378；本框架 `XCursorPlatformBackend` 无尺寸
 *             查询钩子 ⇒ 取内建箭头精灵高 19，XCURSOR_ON=0 时回落 Qt
 *             通用缺省 16；与 Qt/xcb 缺省 24 的 5px 差额属已知边界，见
 *             XToolTip.c 的 xtooltip_cursorSize），越底时
 *             `-= 24 + 提示高` 上翻，再钳进**屏幕几何**（含任务栏）。
 * @param      text 提示文本借用指针；NULL 或零长度 XString 均视为空
 *             文本（等价 hideText 语义，对标 Qt text.isEmpty() 分支）。
 *             复用判重逐条对齐 QTipLabel::tipChanged（qtooltip.cpp:402-414）：
 *             文本相同 且 关联控件相同 且 新兴趣点 (x,y) 仍落在**已存**
 *             锚定矩形内（已存矩形为空时只看前两项）⇒ 不移动不重摆、不
 *             重启到期计时。注意传入的新 rect 不参与该比较，只在确认
 *             变化/新建提示时落库（setTipRect，qtooltip.cpp:453）。
 * @param      widget 关联控件借用指针；可为 NULL（对标 QToolTip 的
 *             QWidget* w 默认 nullptr）。非 NULL 时作为**锚控件**装载
 *             事件过滤器（对标 QTipLabel 构造期的
 *             `qApp->installEventFilter`，qtooltip.cpp:160；此处收窄为
 *             只认锚自己的事件）：鼠标**离开锚控件**（Leave）或**移出
 *             已存 rect**（MouseMove，仅 rect 非空时判定）都会按
 *             QTipLabel::hideTip 的 300ms 淡出收提示
 *             （qtooltip.cpp:296-297 / 329-331）。为 NULL 时 rect 按
 *             「未提供」处理（对标 QTipLabel::setTipRect 的告警忽略
 *             分支），且无锚可装过滤器——移出/离开不收提示（残留到
 *             到期），属已知边界。
 * @param      rect 锚定矩形**借用**指针（全局/屏幕坐标）；可为 NULL。
 *             落库后**只参与 tipChanged 判重**（contains 新兴趣点）与
 *             移出隐藏（QTipLabel::eventFilter 的 MouseMove 分支，
 *             qtooltip.cpp:329-331；事件局部点经 mapToGlobal 折成全局
 *             后与已存矩形做 contains），**不再作落位锚**：Qt 的
 *             placeTip 恒以 pos 落位、全文不读 rect
 *             （qtooltip.cpp:346-400），故落位与 rect 的坐标/尺寸无关。
 *             NULL 与零宽零高矩形等价（QRect::isNull 口径，
 *             qrect.h:164-165），等价时 MouseMove 不触发移出隐藏
 *             （qtooltip.cpp:330 `!rect.isNull()` 守卫）。
 *             落位收边依据 (x,y) 所在屏的**屏幕几何**（XScreen_geometry，
 *             对标 Qt 的 `screen->geometry()`，qtooltip.cpp:385）——**含
 *             任务栏/面板区域，不被可用几何抬高**：越右缘
 *             `p.x -= 4 + 宽`、越下缘 `p.y -= 24 + 高`，再钳左/上缘，最后
 *             越下/右缘贴缘。找不到屏（无窗口系统/离屏宿主）时不做收边
 *             ——光标偏移照加，(x,y)+偏移即提示左上角。
 * @param      msecShowTime 显示时长（毫秒）；<=0 表示按 Qt 缺省公式
 *             `10000 + 40 * max(0, 文本长度 - 100)` 计算（QTipLabel::
 *             restartExpireTimer，qtooltip.cpp:167-176）。到期立即隐藏。
 * @return     无返回值。
 */
void XToolTip_showText(int x, int y, const XString* text, XWidget* widget,
                       const XRect* rect, int msecShowTime);

/**
 * @brief      显示工具提示（UTF-8 兼容重载，转发主版本）。
 * @param      x 兴趣点 X 坐标（落位 = x + 2，见主版本）。
 * @param      y 兴趣点 Y 坐标（落位 = y + 光标高，见主版本）。
 * @param      utf8 以 '\0' 结尾的 UTF-8 提示文本；NULL 或空串均视为
 *             空文本（等价 hideText 语义）。
 * @param      widget 关联控件借用指针；可为 NULL。
 * @param      rect 锚定矩形借用指针（只做判重/移出隐藏，不作落位锚）；可为 NULL。
 * @param      msecShowTime 显示时长（毫秒）；<=0 表示按 Qt 缺省公式
 *             计算（同 showText 主版本）。
 * @return     无返回值。
 */
void XToolTip_showText_2(int x, int y, const char* utf8, XWidget* widget,
                         const XRect* rect, int msecShowTime);

/**
 * @brief      隐藏当前工具提示（对标 QToolTip::hideText）。
 * @details    Qt 的 hideText 调 QTipLabel::hideTip()，后者启动 **300ms**
 *             hideTimer，到点才 hideTipImmediately（qtooltip.cpp:251-262）。
 *             因此本函数调用后 isVisible() 在淡出窗口内仍为 true、text()
 *             仍可取；300ms 后（定时器线程到点）才隐藏并清空。本机 Qt
 *             6.8 探针同口径。已在淡出中/不可见时重复调用无操作。
 * @return     无返回值。
 */
void XToolTip_hideText(void);

/**
 * @brief      查询工具提示当前是否可见（对标 QToolTip::isVisible）。
 * @return     可见返回 true；未显示或已隐藏返回 false。
 */
bool XToolTip_isVisible(void);

/**
 * @brief      获取当前提示文本的拷贝（对标 QToolTip::text）。
 * @return     新建的 XString 拷贝，由调用方拥有，使用后必须
 *             XClassDelete；未显示或无文本时返回 NULL。
 */
XString* XToolTip_text(void);

/**
 * @brief      获取当前提示字体副本（对标 QToolTip::font）。
 * @return     XFont 值副本（含深拷贝资源），调用方使用后必须
 *             XClassDeinit 释放。
 */
XFont XToolTip_font(void);

/**
 * @brief      设置提示字体（对标 QToolTip::setFont）。
 * @details    深拷贝存储；若全局提示控件已创建则同步应用。Qt 入参为
 *             引用无 NULL 概念（无条件赋值，qtooltip.cpp:570-573）；
 *             本实现的 NULL 扩展语义为显式忽略并保持原状态——需表达
 *             Qt「默认构造 QFont 回落应用默认字体」语义时，传默认
 *             构造 XFont 即可。
 * @param      font 源字体借用指针；可为 NULL（忽略，状态不变）。
 * @return     无返回值。
 */
void XToolTip_setFont(const XFont* font);

/**
 * @brief      获取当前提示调色板副本（对标 QToolTip::palette）。
 * @return     XPalette 值副本（无堆资源，无需释放）。
 */
XPalette XToolTip_palette(void);

/**
 * @brief      设置提示调色板（对标 QToolTip::setPalette）。
 * @details    深拷贝存储；若全局提示控件已创建则同步应用。Qt 入参为
 *             引用无 NULL 概念（无条件赋值，qtooltip.cpp:558-563）；
 *             本实现的 NULL 扩展语义为显式忽略并保持原状态——需表达
 *             Qt「默认构造 QPalette 回落默认配色」语义时，传
 *             XPalette_create() 默认值即可。
 * @param      palette 源调色板借用指针；可为 NULL（忽略，状态不变）。
 * @return     无返回值。
 */
void XToolTip_setPalette(const XPalette* palette);

/* ==================== X 扩展（QToolTip 无对应 API） ==================== */

/**
 * @brief      获取全局提示控件的借用指针（X 扩展，非 Qt 对齐面）。
 * @details    QToolTip 不暴露提示控件；Qt 的对齐测试经
 *             `QApplication::topLevelWidgets()` 找 `qtooltip_label`。本框架
 *             的顶层控件注册表挂在 XGuiApplication 实例上，而 qt-align
 *             宿主只建 XCoreApplication（无 GUI 应用实例）⇒ 注册表不可用，
 *             故提供本观察面（对齐测试读 XWidget_geometry/XWidget_x/y，
 *             诊断工具亦可）。没有对应 Qt 语义，**不计入 Qt 6.8 API 对齐
 *             矩阵的 Qt 项**（属 X 独有扩展，需在矩阵中单独登记）。
 * @return     全局提示控件的借用指针；尚未惰性创建时返回 NULL。
 *             控件归 XToolTip 模块所有，**调用方不得释放、隐藏或移动**。
 */
XWidget* XToolTip_tipWidget(void);

#ifdef __cplusplus
}
#endif
#endif /* XWIDGET_ON */

#endif /* XGUI_ON */

#endif /* XTOOLTIP_H */
