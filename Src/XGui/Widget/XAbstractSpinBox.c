/**
 * @file       XAbstractSpinBox.c
 * @brief      XAbstractSpinBox 微调框抽象基类实现（对齐 Qt 6.8
 *             QAbstractSpinBox）。
 * @details    基类职责：
 *             - 内嵌 XLineEdit 编辑区（默认占满整个控件；子类可在
 *               重绘/布局时调整 geometry，或经 setLineEdit 整体替换）；
 *             - 按钮符号/键盘跟踪/边框/修正模式/循环/加速/千分位/
 *               特殊值文本等属性存取（数值与 Qt 对齐）；
 *             - 虚槽：StepBy（基类空操作）、Validate（默认 Acceptable）、
 *               Fixup（默认空操作）、Clear（清成前缀+后缀并置 cleared）、
 *               StepEnabled（默认 StepNone）、Interpret/UpdateEdit（内部
 *               提交/刷新钩子）、PrefixText/SuffixText（前后缀借用取出，
 *               XSpinBox 重载）；
 *             - 事件：keyPressEvent（Up/Down/PageUp/PageDown 步进、
 *               Home/End 仅在 Shift 下选到前缀后/后缀前、其余交内嵌编辑框、
 *               Return/Enter 提交并发 editingFinished + 转发内嵌编辑框
 *               returnPressed）、wheelEvent（120 角度=1 步，Ctrl×10）、
 *               focusIn/focusOut（失焦提交）、close/hide/show/timer 转发父类、
 *               mouseMove 转发父类；
 *             - 步进按钮长按连发：spinButtonPress/_Release 驱动阈值+重复
 *               两枚定时器（accelerated 逐拍缩短间隔）。
 *             - editingFinished 信号（连接内嵌编辑框的 editingFinished
 *               转发，Return/失焦触发）。
 * @author     XinYueC 团队
 ******************************************************************************/
#if XGUI_ON

#include "CXinYueConfig.h"
#include "XStringUtils.h"

#include "XAlgorithm.h"
#if XWIDGET_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON

#include "XAbstractSpinBox.h"
#include "XObject_Protected.h"
#include "XString.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XCoreApplication.h"
/* XStyle/XStyleOption 无条件包含（同 XSpinBox.c）：连发定时器的样式提示
 * 常量 XStyleSH_SpinBox_ClickAutoRepeat* 在 XSTYLE_ON=0 下仍参与
 * spinbox_styleHint 的入参表达式（取不到样式时只回落缺省值）。 */
#include "XStyle.h"
#include "XStyleOption.h"
#include "XPainter.h"    /* 基类 sizeHint/minimumSizeHint 量特殊值文本宽 */
#include <limits.h>
#include "XHoverEvent.h" /* 悬停事件族：QAbstractSpinBox::event 的 Hover*
                          * 分支（qabstractspinbox.cpp:763-766）；不随
                          * XWINDOWEVENT_ON 裁剪（Event 槽恒编译）。 */
#if XWINDOWEVENT_ON
#include "XWindowEvent.h"
#endif /* XWINDOWEVENT_ON */

/** @brief 步进按钮长按的缺省节拍（样式提示不可用时的兜底，与
 *         QCommonStyle 的 SH_SpinBox_ClickAutoRepeat{Threshold,Rate}
 *         缺省值 500/150 一致，qcommonstyle.cpp:5200-5207）。 */
#define XABSTRACTSPINBOX_REPEAT_THRESHOLD_MS 500
#define XABSTRACTSPINBOX_REPEAT_RATE_MS 150
/** @brief 加速连发间隔下限（Qt `effectiveSpinRepeatRate - acceleration >= 10`）。 */
#define XABSTRACTSPINBOX_REPEAT_MIN_MS 10
/** @brief 步进按钮列缺省宽度（无样式回退口径；与 XSpinBox.c 的
 *         XSPINBOX_BUTTON_W 同值，非样式绘制几何同源）。 */
#define XABSTRACTSPINBOX_BUTTON_W 16

/* ==================== 前向声明 ==================== */
static void  VXAbstractSpinBox_deinit(XClass* obj);
static void  VXAbstractSpinBox_copy(XAbstractSpinBox* self,
                                    const XAbstractSpinBox* other);
static void  VXAbstractSpinBox_move(XAbstractSpinBox* self,
                                    XAbstractSpinBox* other);
static void  VXAbstractSpinBox_stepBy(XAbstractSpinBox* self, int steps);
static XValidatorState VXAbstractSpinBox_validate(XAbstractSpinBox* self,
                                                  const char* input,
                                                  int* pos);
static void  VXAbstractSpinBox_fixup(XAbstractSpinBox* self, char* input,
                                     size_t capacity);
static void  VXAbstractSpinBox_clear(XAbstractSpinBox* self);
static int   VXAbstractSpinBox_stepEnabled(XAbstractSpinBox* self);
static void  VXAbstractSpinBox_interpret(XAbstractSpinBox* self);
static void  VXAbstractSpinBox_updateEdit(XAbstractSpinBox* self);
static const char* VXAbstractSpinBox_prefixText(const XAbstractSpinBox* self);
static const char* VXAbstractSpinBox_suffixText(const XAbstractSpinBox* self);
static void  VXAbstractSpinBox_resizeEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_changeEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_keyPressEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_keyReleaseEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_wheelEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_focusInEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_focusOutEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_closeEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_hideEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_showEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_mouseMoveEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_enterEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_leaveEvent(XWidget* self, XEvent* event);
static void  VXAbstractSpinBox_timerEvent(XObject* self, XTimerEvent* event);

/* ==================== 内部辅助 ==================== */

static void spinbox_forwardEditingFinished(XObject* sender, XVarList* args);
static void spinbox_syncEditFieldGeometry(XAbstractSpinBox* self);
/* 基类 sizeHint/minimumSizeHint 虚槽（EXWidget_SizeHint/MinimumSizeHint，
   对标 QAbstractSpinBox::sizeHint/minimumSizeHint 在基类实现）。 */
static XSize VXAbstractSpinBox_sizeHintSlot(const XWidget* self);
static XSize VXAbstractSpinBox_minimumSizeHintSlot(const XWidget* self);

/* ==================== §validator 类型化校验器消费（对标 QSpinBoxValidator 桥） ==================== */
/*
 * Qt 6.8 取证：QAbstractSpinBoxPrivate::init 把私有 QSpinBoxValidator 装到
 * 内嵌行编辑（qabstractspinbox.cpp:1596-1597 `validator = new
 * QSpinBoxValidator(q, this); edit->setValidator(validator);`）；
 * QSpinBoxValidator::validate/fixup 转发到 `qptr->validate(input,pos)` /
 * `qptr->fixup(input)`（:1949-1971）；interpret 在解析前调
 * `q->validate(tmp,pos)`，非 Acceptable 则 `q->fixup(tmp)` 后重验
 * （:1893-1901）；setLineEdit 换新框时 `if (!d->edit->validator())
 * d->edit->setValidator(d->validator)`（:684-685）。
 *
 * 本库映射：XAbstractSpinBox_validate_base/fixup_base 是子类虚槽（对标
 * q->validate/fixup），XValidator 是新增公共基类（对标 QValidator）。
 * setValidator_2 把 XValidator* 经 XLineEdit_setValidator_2 装到内嵌行编辑
 * （编辑期 Invalid 回滚 + inputRejected、失焦 fixup 门禁由统一行编辑链消费），
 * 再在 hasAcceptableInput / interpretText 两处叠加 XValidator_validate_base
 * /fixup_base 判定（对标 interpret 的 q->validate/fixup 前置）。
 * 无类型化校验器时下列辅助全部早退 ⇒ 既有 XSpinBox/DateTimeEdit 行为零变化。
 */

/** @brief 类型化校验器的文本级可接受判定（只读，不改文本；char** 契约：
 *         槽可能替换 *input 缓冲，收尾释放的必须是替换后的指针）。 */
static bool spinbox_validatorObjectAccepts(const XAbstractSpinBox* self,
                                           const char* text)
{
    int pos = 0;
    char* buf;
    XValidatorState st;
    if (!self || !self->m_validatorObject) return true;
    buf = XStrdup(text ? text : "");
    if (!buf) return false;
    st = XValidator_validate_base(self->m_validatorObject, &buf, &pos);
    XFree_System(buf);
    return st == XValidatorState_Acceptable;
}

/** @brief interpret 前置的 validate/fixup 门禁（对标 qabstractspinbox.cpp:
 *         1893-1901）。只有装了类型化校验器才生效；修复后文本写回行编辑，
 *         供随后子类 interpret 解析。 */
static void spinbox_interpretValidatorObject(XAbstractSpinBox* self)
{
    int pos = 0;
    char* buf;
    const char* text;
    if (!self || !self->m_validatorObject || !self->m_lineEdit) return;
    text = XLineEdit_text(self->m_lineEdit);
    buf = XStrdup(text ? text : "");
    if (!buf) return;
    if (XValidator_validate_base(self->m_validatorObject, &buf, &pos)
            != XValidatorState_Acceptable) {
        XValidator_fixup_base(self->m_validatorObject, &buf);
        if (XValidator_validate_base(self->m_validatorObject, &buf, &pos)
                == XValidatorState_Acceptable &&
            XStrcmp(XLineEdit_text(self->m_lineEdit), buf) != 0) {
            XLineEdit_setText(self->m_lineEdit, buf);
        }
    }
    XFree_System(buf);
}

/** @brief 把持有的类型化校验器下发内嵌行编辑（换框/设置时共用装配点）。
 *  @details 沿用 §B10 xcombo_applyValidator 的「只摘自己装的钩子」口径：
 *          - 持有校验器 ⇒ 接管（单一事实源），记录身份
 *            m_validatorTypedInstalled；
 *          - 未持有 ⇒ 仅当行编辑上挂的**正是本壳装的那枚** XValidator*
 *            才摘除（身份比对，不解引用外部载荷）；外部行编辑自设的
 *            类型化校验器与函数指针钩子都不碰——Qt setLineEdit
 *            （qabstractspinbox.cpp:684-685）只在行编辑还没装校验器时才
 *            补装内部桥，静默清掉外部配置属丢配置。 */
static void spinbox_applyValidatorObject(XAbstractSpinBox* self)
{
    if (!self || !self->m_lineEdit) return;
    if (self->m_validatorObject) {
        XLineEdit_setValidator_2(self->m_lineEdit, self->m_validatorObject);
        self->m_validatorTypedInstalled = self->m_validatorObject;
        return;
    }
    if (self->m_validatorTypedInstalled &&
        XLineEdit_validatorObject(self->m_lineEdit) ==
            self->m_validatorTypedInstalled)
        XLineEdit_setValidator_2(self->m_lineEdit, NULL);
    self->m_validatorTypedInstalled = NULL;
}

/** @brief 失效建议尺寸缓存（对标 Qt `cachedSizeHint = QSize()`）。
 *
 *  @details Qt 的 sizeHint/minimumSizeHint 各有一枚缓存
 *           （qabstractspinbox_p.h:97），量程/前后缀/字体/样式变化时置空
 *           待下次查询重算。本库的缓存位即 m_cachedSizeHint/
 *           m_cachedMinimumSizeHint（width<0=未缓存）；失效**只清缓存**，
 *           布局通知（updateGeometry）由各 setter 按 Qt 同名函数的落点
 *           单独发——Qt 的 setPrefix/setSuffix/setRange 才带
 *           updateGeometry，setSpecialValueText 与 event(FontChange) 不带。
 *
 *  @param self        微调框对象。
 *  @param alsoMinimum true=两枚缓存都清；false=只清 sizeHint
 *                     （对标 Qt「minimumSizeHint doesn't care about
 *                     specialValueText / suffix」的单独失效口径）。 */
static void spinbox_invalidateSizeHints(XAbstractSpinBox* self,
                                        bool alsoMinimum)
{
    if (!self) return;
    XSize_init(&self->m_cachedSizeHint, -1, -1);
    if (alsoMinimum)
        XSize_init(&self->m_cachedMinimumSizeHint, -1, -1);
}

/** @brief 发射 void 信号（无连接时释放参数列表）。 */
static void spinbox_emitVoidSignal(XAbstractSpinBox* self, size_t signal)
{
    XVarList* arguments;
    if (!self) return;
    arguments = XVarList_create(0);
    if (!arguments) return;
    if (((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, arguments, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(arguments);
    }
}

/** @brief 统计 UTF-8 文本的字符数（XLineEdit 光标/选区按字符索引；
 *         Qt 的 prefix.size() 是 UTF-16 码元数，本库对齐口径为字符数）。 */
static int spinbox_utf8Chars(const char* s)
{
    int chars = 0;
    if (!s) return 0;
    while (*s) {
        if (((unsigned char)*s & 0xC0) != 0x80) ++chars;
        ++s;
    }
    return chars;
}

#if XSTYLE_ON
/** @brief 取样式提示（样式模块关闭时不编译；调用方走缺省常量）。 */
static int spinbox_styleHint(XAbstractSpinBox* self, int hint, int fallback)
{
    XStyle* st;
    if (!self) return fallback;
    st = XWidget_style((const XWidget*)self);
    if (st) {
        XStyleOption opt;
        XStyleOption_init(&opt, XStyleCC_SpinBox);
        XRect_init(&opt.m_rect, 0, 0, XWidget_width((XWidget*)self),
                   XWidget_height((XWidget*)self));
        opt.m_spinFrame = self->m_frame;
        opt.m_spinSymbols = self->m_buttonSymbols;
        return XStyle_styleHint_base(st, hint, &opt, (XWidget*)self);
    }
    return fallback;
}
#endif /* XSTYLE_ON */

/* ==================== 悬停子控件（§B3） ==================== */

/** @brief 按本地坐标刷新悬停子控件（实现见头文件契约）。
 *  @details Qt 原文链路（6.8.3）：
 *           - `QAbstractSpinBox::mouseMoveEvent` → `d->updateHoverControl(
 *             pos)`（qabstractspinbox.cpp:1334），mousePressEvent 同
 *             （:1362）；
 *           - `updateHoverControl` = `style()->hitTestComplexControl(
 *             CC_SpinBox, &opt, pos, q)`（qabstractspinbox.cpp:1415-1427 的
 *             私有实现）；
 *           - `initStyleOption` 未按下时 `option->activeSubControls =
 *             d->hoverControl`（:1691-1695）——样式侧据此给被悬停的半步
 *             提亮（styles/qfusionstyle.cpp:1928-1939）。
 *           本框架的样式命中测试 VXCommonStyle_hitTestComplexControl 对
 *           CC_SpinBox 的子控件序是 Up→Down→Frame→EditField
 *           （XCommonStyle.c，与 qcommonstyle.cpp:3991-4004 的
 *           hitTestComplexControl CC_SpinBox 分支同序——`while (ctrl <=
 *           SC_SpinBoxEditField) { ... ctrl <<= 1; }`）；Qt 的
 *           SC_SpinBoxFrame 矩形是**整个 rect**（qcommonstyle.cpp:4203-
 *           4238），故 Frame 之后永远命中，EditField 到不了——这里在
 *           「样式给出 Frame/None」时再按 SC_SpinBoxEditField 矩形补判
 *           一次，把编辑区也跟踪起来（编辑区**只跟踪不画**：Qt 6.8
 *           Fusion 没有编辑区悬停视觉）。 */
void XAbstractSpinBox_updateHoverControl(XAbstractSpinBox* self, int x, int y)
{
    uint32_t hover = 0;
    int w;
    int h;
    if (!self) return;
    w = XWidget_width((XWidget*)self);
    h = XWidget_height((XWidget*)self);
    if (w > 0 && h > 0 && x >= 0 && y >= 0 && x < w && y < h) {
        bool styled = false;
        bool buttons = self->m_buttonSymbols !=
                       (uint8_t)XAbstractSpinBoxButtonSymbols_NoButtons;
        XRect field;
        XRect_init(&field, 0, 0, 0, 0);
#if XSTYLE_ON
        {
            XStyle* st = XWidget_style((const XWidget*)self);
            if (st) {
                XStyleOption opt;
                int hit;
                styled = true;
                XStyleOption_init(&opt, XStyleCC_SpinBox);
                XRect_init(&opt.m_rect, 0, 0, w, h);
                opt.m_state = XWidget_isEnabled((XWidget*)self)
                    ? (uint32_t)XStyleState_Enabled : 0;
                opt.m_spinFrame = self->m_frame;
                opt.m_spinSymbols = self->m_buttonSymbols;
                hit = XStyle_hitTestComplexControl_base(
                    st, XStyleCC_SpinBox, &opt, x, y, (const XWidget*)self);
                if (hit == (int)XStyleSC_SpinBoxUp)
                    hover = (uint32_t)XStyleSC_SpinBoxUp;
                else if (hit == (int)XStyleSC_SpinBoxDown)
                    hover = (uint32_t)XStyleSC_SpinBoxDown;
                else if (buttons) {
                    field = XStyle_subControlRect_base(
                        st, XStyleCC_SpinBox, &opt,
                        XStyleSC_SpinBoxEditField, (const XWidget*)self);
                }
            }
        }
#endif /* XSTYLE_ON */
        if (!styled) {
            /* 无样式回退：与 XSpinBox 非样式绘制几何一致（右端 16px
             * 步进列、上下各半；其余为编辑区）。 */
            if (buttons && x >= w - XABSTRACTSPINBOX_BUTTON_W)
                hover = (y < h / 2) ? (uint32_t)XStyleSC_SpinBoxUp
                                    : (uint32_t)XStyleSC_SpinBoxDown;
            else
                hover = (uint32_t)XStyleSC_SpinBoxEditField;
        } else if (hover == 0 && buttons &&
                   field.width > 0 && field.height > 0 &&
                   XRect_contains(&field, x, y)) {
            hover = (uint32_t)XStyleSC_SpinBoxEditField;
        }
    }
    if (hover != self->m_hoverSubControl) {
        self->m_hoverSubControl = hover;
        XWidget_update((XWidget*)self);
    }
}

uint32_t XAbstractSpinBox_hoverControl(const XAbstractSpinBox* self)
{
    if (!self) return 0;
    /* 悬停子控件完全由悬停事件族驱动（VXAbstractSpinBox_event 的 HOVER_*
     * 分支，与 Qt QAbstractSpinBox::event 同构，qabstractspinbox.cpp:
     * 763-766）。B3 批的「内嵌行编辑 UnderMouse」权宜闸已撤除：框架在
     * 指针移动派发路径上按 WA_Hover 父链扇出 HoverMove（XWidget.c
     * xwidget_dispatchHoverMove，对标 qapplication.cpp:2788-2806），指针
     * 落在内嵌编辑框上时微调框照样收到带坐标的悬停更新，不再需要借用
     * 子编辑框的 UnderMouse 推断「微调框是否仍被悬停」。 */
    return self->m_hoverSubControl;
}

/** @brief 连发重复间隔（ms；样式 SH_SpinBox_ClickAutoRepeatRate）。 */
static int spinbox_repeatRate(XAbstractSpinBox* self)
{
#if XSTYLE_ON
    return spinbox_styleHint(self, XStyleSH_SpinBox_ClickAutoRepeatRate,
                             XABSTRACTSPINBOX_REPEAT_RATE_MS);
#else
    (void)self;
    return XABSTRACTSPINBOX_REPEAT_RATE_MS;
#endif
}

/** @brief 连发阈值（ms；样式 SH_SpinBox_ClickAutoRepeatThreshold）。 */
static int spinbox_repeatThreshold(XAbstractSpinBox* self)
{
#if XSTYLE_ON
    return spinbox_styleHint(self, XStyleSH_SpinBox_ClickAutoRepeatThreshold,
                             XABSTRACTSPINBOX_REPEAT_THRESHOLD_MS);
#else
    (void)self;
    return XABSTRACTSPINBOX_REPEAT_THRESHOLD_MS;
#endif
}

/** @brief 复位步进连发状态（对标 Qt QAbstractSpinBoxPrivate::reset）。
 *  @details 杀两枚定时器、清按钮态与加速累计、标脏重绘（按钮按下态的
 *           凹面外观随之复原）。Qt 在 close/hide/focusOut/禁用/失焦窗口
 *           与鼠标移出按钮时调用。 */
static void spinbox_resetButtons(XAbstractSpinBox* self)
{
    if (!self) return;
    if (self->m_spinClickTimerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_spinClickTimerId);
        self->m_spinClickTimerId = XTIMER_INVALID_ID;
    }
    if (self->m_spinClickThresholdTimerId != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)self, self->m_spinClickThresholdTimerId);
        self->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
    }
    if (self->m_buttonState != (uint8_t)XAbstractSpinBoxButtonState_None)
        XWidget_update((XWidget*)self);
    self->m_buttonState = (uint8_t)XAbstractSpinBoxButtonState_None;
    self->m_acceleration = 0;
}

/** @brief 按方向做一次连发步进（Ctrl 按住时 ×10，对标 Qt timerEvent）。 */
static void spinbox_repeatStep(XAbstractSpinBox* self, bool up)
{
    int steps = self->m_stepModifierDown ? 10 : 1;
    XAbstractSpinBox_stepBy_base(self, up ? steps : -steps);
}

/** @brief 按样式同步内嵌编辑框几何（SC_SpinBoxEditField 口径）。
 * @details    修复「SpinBox 聚焦无可见指示」第二段：此前 resizeEvent/
 *             setButtonSymbols 把编辑框写死 (0,0,w-16,h)，黄底样式表
 *             （XLineEdit{background:#FFFFE0}）铺满容器自身矩形，把容器
 *             frame/虚线聚焦环整圈盖住（实测 709/724 像素黄底）。现改经
 *             样式 subControlRect(CC_SpinBox, SC_SpinBoxEditField) 取编辑
 *             区矩形——样式侧按 PM_SpinBoxFrameWidth（XCommonStyle=2/
 *             Fusion=3）四周留边距，给 frame 斜面与聚焦虚线留出可见带；
 *             按钮列宽亦由样式按高度推导，与绘制侧同源。无样式时回退
 *             既有口径（占满减固定 16px 按钮列、无边距——非样式回退
 *             绘制路径本无 frame）。 */
static void spinbox_syncEditFieldGeometry(XAbstractSpinBox* self)
{
    int w;
    int h;
    if (!self || !self->m_lineEdit) return;
    w = XWidget_width((XWidget*)self);
    h = XWidget_height((XWidget*)self);
#if XSTYLE_ON
    if (XWidget_style((const XWidget*)self) != NULL) {
        XStyleOption opt;
        XRect field;
        XStyleOption_init(&opt, XStyleCC_SpinBox);
        XRect_init(&opt.m_rect, 0, 0, w, h);
        opt.m_state = XWidget_isEnabled((XWidget*)self)
            ? (uint32_t)XStyleState_Enabled : 0;
        /* frame/按钮符号对接基类属性（与绘制侧 XSpinBox paintEvent
           同口径：m_spinFrame 裁边距、m_spinSymbols=NoButtons 时
           EditField 全宽）。 */
        opt.m_spinFrame = self->m_frame;
        opt.m_spinSymbols = self->m_buttonSymbols;
        field = XStyle_subControlRect_base(XWidget_style((const XWidget*)self),
                                           XStyleCC_SpinBox, &opt,
                                           XStyleSC_SpinBoxEditField,
                                           (XWidget*)self);
        if (field.width > 0 && field.height > 0) {
            XWidget_setGeometry((XWidget*)self->m_lineEdit,
                                field.x, field.y, field.width, field.height);
            return;
        }
    }
#endif /* XSTYLE_ON */
    {
        int ew = w;
        if (self->m_buttonSymbols !=
            XAbstractSpinBoxButtonSymbols_NoButtons)
            ew -= 16;
        if (ew < 1) ew = 1;
        XWidget_setGeometry((XWidget*)self->m_lineEdit, 0, 0, ew, h);
    }
}

/** @brief 内部创建默认编辑框。 */
static XLineEdit* spinbox_createDefaultLineEdit(XAbstractSpinBox* self)
{
    XLineEdit* edit = XLineEdit_create((XWidget*)self, 0);
    if (!edit) return NULL;
    /* 初创临时占满（此时 self->m_lineEdit 尚未挂上，样式同步须待
       resizeEvent/setButtonSymbols 收口）；真实几何随首次 RESIZE
       经 spinbox_syncEditFieldGeometry 收敛。 */
    XWidget_setGeometry((XWidget*)edit, 0, 0,
                        XWidget_width((XWidget*)self),
                        XWidget_height((XWidget*)self));
    /* 子控件默认可见（QAbstractSpinBox 内嵌编辑框语义）。 */
    XWidget_show((XWidget*)edit);
    XObject_connect_2((XObject*)edit,
                      (size_t)XLineEdit_editingFinished_signal(edit),
                      spinbox_forwardEditingFinished);
    /* 〔2026-11-21 主线程 Qt 对齐〕装事件过滤器，让 **Return/Enter 只由容器
     * 结算一次**（详见 VXAbstractSpinBox_eventFilter 的说明）。 */
    XObject_installEventFilter((XObject*)edit, (XObject*)self);
    /* 对标 Qt QAbstractSpinBoxPrivate::init 的
       d->edit->setFocusProxy(q)（qabstractspinbox.cpp:691）：容器注册
       焦点代理指向内嵌编辑框。修复「SpinBox 聚焦无可见指示」第一段：
       此前未注册，XWidget_hasFocus(容器) 只认 g_focusWidget==容器
       本体——Tab/点击后焦点实际落内嵌编辑框，容器 hasFocus 恒假，
       XSpinBox_paintEvent 的 HasFocus 位永远置不上。注册后
       hasFocus(容器) 经 deepestFocusProxy 与编辑框持焦同一真值。
       注意此处焦点代理方向与 Qt 相反（Qt 是编辑框代理到容器、焦点
       停容器本体；XGui 取容器代理到编辑框、焦点落编辑框——编辑框
       直持焦点使键入/选区/IME 走自身完整链路，容器经代理判据与
       宿主 update（XWidget_setFocus_2 三段配套）画出聚焦环）。 */
    XWidget_setFocusProxy((XWidget*)self, (XWidget*)edit);
    return edit;
}

/** @brief 内嵌编辑框 editingFinished 转发槽（转发为自身 editingFinished）。 */
static void spinbox_forwardEditingFinished(XObject* sender, XVarList* args)
{
    XAbstractSpinBox* self;
    (void)args;
    if (!sender) return;
    self = (XAbstractSpinBox*)XWidget_parentWidget((XWidget*)sender);
    /* sender 即内嵌编辑框；parent 即本控件 */
    if (!self) return;
    /* 〔2026-11-21〕失焦路径的一次性抑制：事件过滤器已在 FOCUS_OUT 时按
       Qt 口径（qabstractspinbox.cpp:1188-1196）结算并发过 editingFinished
       ⇒ 这里若再发就是双发（编辑框自身的失焦门禁是「编辑过才提交」，
       编辑过时会走到这里）。每次只抑制紧接着的那一发。 */
    if (self->m_suppressForwardFinished) {
        self->m_suppressForwardFinished = 0;
        return;
    }
    spinbox_emitVoidSignal(
        self, (size_t)XAbstractSpinBox_editingFinished_signal(self));
}

/* [死码清理] spinbox_strdup/spinbox_strfree 已删除：与 XSpinBox.c 活本
 * 同体而本文件零调用（审计清单）。 */

/**
 * @brief      内嵌编辑框事件过滤器：让 **Return/Enter 只由容器结算一次**。
 * @details    对标 Qt 的结构：Qt 的焦点代理方向是
 *             `d->edit->setFocusProxy(this)`（qabstractspinbox.cpp:691）
 *             ⇒ **焦点停在容器上**，回车直奔 `QAbstractSpinBox::keyPressEvent`
 *             （:1045-1053：clearUndo → interpret → selectAll →
 *             `event->ignore()` → `emit editingFinished()` →
 *             `emit d->edit->returnPressed()`）⇒ 行编辑**根本看不到该键**
 *             ⇒ 各信号恰 1 次。
 *             本库的焦点代理方向相反（容器代理到编辑框、焦点落编辑框，
 *             XAbstractSpinBox.c:482 已登记）⇒ 编辑框先拿到回车 ⇒ 控制器
 *             accepted → 壳 editingFinished → 转发槽发**第 1 次**；随后
 *             事件 ignore 沿父链上抛 ⇒ 容器 Return 分支再发**第 2 次**。
 *             **修法**：在这里把「交给编辑框的那一次投递」吃掉（返回 true）
 *             并**显式 ignore**（不置 accepted）⇒ 编辑框不处理、不发射，
 *             而 `XWidget_dispatchKeyEvent` 的父链上抛（判据是
 *             `XEvent_isAccepted`）继续把事件送到容器 ⇒ 容器的 Return 分支
 *             做完整结算，各信号恰 1 次；容器那边同样 ignore ⇒ 继续上抛
 *             （对话框默认按钮等依赖该传播，与 Qt 一致）。
 * @note   只拦 KEY_PRESS 的 Return/Enter，其余键一律放行（返回 false）。
 */
static bool VXAbstractSpinBox_eventFilter(XObject* self, XObject* watched,
                                          XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !watched || !event) return false;
    if (watched != (XObject*)spin->m_lineEdit) return false;
    /* 〔2026-11-21 追加：失焦口径〕本库焦点落在**内嵌编辑框** ⇒ 焦点切走时
       FOCUS_OUT 只到编辑框、**容器收不到**（实测：容器 focusOutEvent 的
       无条件发射形同虚设 ⇒ 未编辑过时一发都不发）。Qt 是在
       `QAbstractSpinBox::focusOutEvent`（qabstractspinbox.cpp:1188-1196）
       里**无条件** `emit editingFinished()`，而 QLineEdit 自己的失焦发射
       有 `d->edited` 门禁（qlineedit.cpp:1955-1960）——两者口径不同正是
       矩阵该行残留偏差的实质。
       修法：在过滤器里按 Qt 容器口径做完整结算并发**一发**，置一次性
       抑制位挡住编辑框转发槽紧随其后的那一发（编辑过时才会出现），
       然后**不消费**事件（返回 false）让编辑框仍做自己的 UI 收尾
       （取消选择、停光标闪烁）。 */
    if (XEvent_type(event) == XEVENT_TYPE_FOCUS_OUT) {
        spinbox_resetButtons(spin);
        XAbstractSpinBox_interpretText(spin);
        XAbstractSpinBox_updateEdit_base(spin);
        spin->m_suppressForwardFinished = 1;
        spinbox_emitVoidSignal(
            spin, (size_t)XAbstractSpinBox_editingFinished_signal(spin));
        return false;
    }
    if (XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return false;
    {
        int key = XKeyEvent_key((const XKeyEvent*)event);
        if (key != XKey_Return && key != XKey_Enter) return false;
    }
    /* 吃掉「编辑框这一次」：返回 true 让 XWidget_sendEvent 不再投给编辑框；
       ignore 保证父链上抛继续（否则事件的缺省 accepted 会截断传播）。 */
    XEvent_ignore(event);
    return true;
}


/* ==================== 虚槽实现 ==================== */

/** @brief 尺寸变化：同步内嵌编辑框几何（样式 SC_SpinBoxEditField 边距
 *         口径，见 spinbox_syncEditFieldGeometry）。RESIZE 事件走
 *         ResizeEvent 虚槽（不走 changeEvent），在此同步编辑框。 */
static void VXAbstractSpinBox_resizeEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event ||
        XEvent_type(event) != XEVENT_TYPE_RESIZE) return;
    if (spin->m_lineEdit)
        spinbox_syncEditFieldGeometry(spin);
    /* §B3：悬停命中几何（步进列 = f(高度、宽度)）随尺寸变化 ⇒ 旧点名
     * 作废，等下一次 enter/move 重算。 */
    spin->m_hoverSubControl = 0;
    XClass_Parent(XWidget, EXWidget_ResizeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 属性变化事件：字体/样式变化时失效两枚尺寸缓存（对标 Qt
 *         QAbstractSpinBox::event 的 QEvent::FontChange/StyleChange 分支，
 *         qabstractspinbox.cpp:756-759 `d->cachedSizeHint =
 *         d->cachedMinimumSizeHint = QSize()`）。
 *
 *  @details 只清缓存、不发 updateGeometry：字体/样式入口（XWidget_setFont
 *           / XWidget_setStyle）自身已带布局失效通知，布局下次协商时
 *           查询 sizeHint 即命中空缓存重算——与 Qt 同构（Qt 同样依赖
 *           setFont → updateGeometry 提供通知，event 分支只清缓存）。 */
static void VXAbstractSpinBox_changeEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event) return;
    switch (XEvent_type(event)) {
    case XEVENT_TYPE_FONT_CHANGE:
    case XEVENT_TYPE_STYLE_CHANGE:
        spinbox_invalidateSizeHints(spin, true);
        break;
    /* [2026-12-11 第五波 WIDGET] Qt QAbstractSpinBox::event 的
     * ApplicationLayoutDirectionChange/LayoutDirectionChange 分支
     * （qabstractspinbox.cpp:759-760）重算行编辑几何。X 侧这两个事件
     * 经 XWidget_event_base 路由到 changeEvent，故在此重算；此前无此
     * 分支 ⇒ 改读写方向后编辑框仍停在旧几何（按钮列左右不翻转）。 */
    case XEVENT_TYPE_APPLICATION_LAYOUT_DIRECTION_CHANGE:
    case XEVENT_TYPE_LAYOUT_DIRECTION_CHANGE:
        if (spin->m_lineEdit &&
            XWidget_layoutDirection((XWidget*)spin->m_lineEdit) !=
                XWidget_layoutDirection((XWidget*)spin))
            XWidget_setLayoutDirection((XWidget*)spin->m_lineEdit,
                                       XWidget_layoutDirection((XWidget*)spin));
        spinbox_syncEditFieldGeometry(spin);
        break;
    default:
        break;
    }
    XClass_Parent(XWidget, EXWidget_ChangeEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief StepBy 默认实现：空操作（子类重载）。 */
static void VXAbstractSpinBox_stepBy(XAbstractSpinBox* self, int steps)
{
    (void)self;
    (void)steps;
}

/** @brief Validate 默认实现：恒为 Acceptable（对标 Qt 基类默认）。 */
static XValidatorState VXAbstractSpinBox_validate(XAbstractSpinBox* self,
                                                  const char* input,
                                                  int* pos)
{
    (void)self;
    (void)input;
    (void)pos;
    return XValidatorState_Acceptable;
}

/** @brief Fixup 默认实现：空操作（子类重载）。 */
static void VXAbstractSpinBox_fixup(XAbstractSpinBox* self, char* input,
                                    size_t capacity)
{
    (void)self;
    (void)input;
    (void)capacity;
}

/** @brief Clear 默认实现：清成「前缀+后缀」并置内部 cleared 标志。
 *  @details 对标 QAbstractSpinBox::clear（qabstractspinbox.cpp:510-517）：
 *           setText 在前、cleared 在后——否则文本变化回调会把刚置位的
 *           标志冲掉，clear 后的失焦提交又按旧文本回填（gap 97 实锅）。
 *           前缀/后缀经虚槽取（XSpinBox 返回自有文本，其余子类为空）。 */
static void VXAbstractSpinBox_clear(XAbstractSpinBox* self)
{
    const char* prefix;
    const char* suffix;
    char buf[512];
    if (!self) return;
    prefix = XAbstractSpinBox_prefixText_base(self);
    suffix = XAbstractSpinBox_suffixText_base(self);
    if (self->m_lineEdit) {
        XSnprintf(buf, sizeof(buf), "%s%s",
                  prefix ? prefix : "", suffix ? suffix : "");
        XLineEdit_setText(self->m_lineEdit, buf);
        XLineEdit_setCursorPosition(self->m_lineEdit,
                                    spinbox_utf8Chars(prefix));
    }
    self->m_cleared = true;
}

/**
 * @brief StepEnabled 默认实现：返回 StepNone。
 * @details Qt 侧 QAbstractSpinBox::stepEnabled (qabstractspinbox.cpp:537-552)
 *          的位组合依赖私有 value/minimum/maximum 三个 QVariant 与 type
 *          字段（qabstractspinbox_p.h:92 附近），基类本身无范围/取值概念：
 *          未设置 QVariant type 的裸子类实测恒返回 StepNone（Qt 6.8.3
 *          实测：基类默认 0、readOnly 0、wrapping 0），本实现与之同。
 *          XSpinBox / XDateTimeEdit 均已覆写该虚槽（各自按范围给位）。 */
static int VXAbstractSpinBox_stepEnabled(XAbstractSpinBox* self)
{
    (void)self;
    return XAbstractSpinBoxStepEnabledFlag_StepNone;
}

/** @brief Interpret 默认实现：空操作（提交语义由子类承接）。 */
static void VXAbstractSpinBox_interpret(XAbstractSpinBox* self)
{
    (void)self;
}

/** @brief UpdateEdit 默认实现：仅重绘（显示文本刷新由子类承接）。 */
static void VXAbstractSpinBox_updateEdit(XAbstractSpinBox* self)
{
    if (self) XWidget_update((XWidget*)self);
}

/** @brief PrefixText 默认实现：空串（基类无前后缀概念）。 */
static const char* VXAbstractSpinBox_prefixText(const XAbstractSpinBox* self)
{
    (void)self;
    return "";
}

/** @brief SuffixText 默认实现：空串。 */
static const char* VXAbstractSpinBox_suffixText(const XAbstractSpinBox* self)
{
    (void)self;
    return "";
}

/** @brief 键盘按下：Up/Down/PageUp/PageDown 步进、Home/End 仅在 Shift
 *         组合下选到前缀后/后缀前、Return/Enter 提交并转发
 *         returnPressed；其余按键转发内嵌编辑框。
 *  @details 对齐 Qt 6.8 QAbstractSpinBox::keyPressEvent：
 *           - Up/Down：先 accept 再判步进使能（qabstractspinbox.cpp:
 *             1006-1010），Ctrl（stepModifier）×10；
 *           - PageUp/PageDown：恒 ±10（Ctrl 的 ×10 只作用于普通 Up/Down）；
 *           - Home/End：**仅在带 Shift 时**本控件处理——End 从光标选到
 *             后缀前、Home 从光标选到前缀后（qabstractspinbox.cpp:
 *             1074-1093）；不带 Shift 时落到内嵌编辑框做光标移动，
 *             值不变（探针实测 value 不变）；
 *           - Return/Enter：interpret + selectAll + 忽略事件 + 发
 *             editingFinished + 转发内嵌编辑框的 returnPressed
 *             （qabstractspinbox.cpp:1052）；
 *           - 其余：转发内嵌编辑框，随后 `if (!edit->text().isEmpty())`
 *             复位 cleared（qabstractspinbox.cpp:1098-1100）。
 *           此前 Home/End 被当作「跳到 minimum/maximum」的大步数步进，
 *           与 Qt 语义相反（gap 93：Home 直接改值 = 数据破坏）。 */
static void VXAbstractSpinBox_keyPressEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    XKeyEvent* ke;
    int key;
    int mods;
    int steps;
    int flags;
    if (!spin || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    ke = (XKeyEvent*)event;
    key = XKeyEvent_key(ke);
    mods = (int)XKeyEvent_modifiers(ke);

    switch (key) {
    case XKey_Up:
    case XKey_Down: {
        /* 对标 Qt：按住 stepModifier(Ctrl) 时 Up/Down 步进 ×10。
         * 事件先 accept 再看步进使能（qabstractspinbox.cpp:1006-1010：
         * `event->accept(); ... if (!(stepEnabled() & ...)) return;`）——
         * 步进被禁时按键被本控件吞掉、不转投内嵌编辑框（编辑框若收到
         * 会当成光标上/下移动）。 */
        bool up = (key == XKey_Up);
        steps = (mods & (int)XKeyboardModifier_ControlModifier) ? 10 : 1;
        XEvent_accept(event);
        flags = XAbstractSpinBox_stepEnabled_base(spin);
        if (flags & (up ? XAbstractSpinBoxStepEnabledFlag_StepUpEnabled
                        : XAbstractSpinBoxStepEnabledFlag_StepDownEnabled))
            XAbstractSpinBox_stepBy_base(spin, up ? steps : -steps);
        return;
    }
    case XKey_PageUp:
    case XKey_PageDown: {
        /* PageUp/PageDown 恒 stepBy(±10)；Qt 的 Ctrl×10 只作用于普通
         * Up/Down（qabstractspinbox.cpp:1008 `if (!isPgUpOrDown && ...)`）。 */
        bool up = (key == XKey_PageUp);
        steps = 10;
        XEvent_accept(event);
        flags = XAbstractSpinBox_stepEnabled_base(spin);
        if (flags & (up ? XAbstractSpinBoxStepEnabledFlag_StepUpEnabled
                        : XAbstractSpinBoxStepEnabledFlag_StepDownEnabled))
            XAbstractSpinBox_stepBy_base(spin, up ? steps : -steps);
        return;
    }
    case XKey_Home:
    case XKey_End: {
        /* 对标 Qt：只在 Shift 组合下处理（选到前缀后/后缀前），其余交
         * 内嵌编辑框移动光标（qabstractspinbox.cpp:1074-1093）。 */
        if (spin->m_lineEdit &&
            (mods & (int)XKeyboardModifier_ShiftModifier)) {
            const char* prefix = XAbstractSpinBox_prefixText_base(spin);
            const char* suffix = XAbstractSpinBox_suffixText_base(spin);
            int prefixChars = spinbox_utf8Chars(prefix);
            int suffixChars = spinbox_utf8Chars(suffix);
            int totalChars = spinbox_utf8Chars(
                XLineEdit_text(spin->m_lineEdit));
            int currentPos = XLineEdit_cursorPosition(spin->m_lineEdit);
            if (key == XKey_End) {
                if (!(currentPos == 0 && prefixChars > 0) &&
                    totalChars - suffixChars > currentPos) {
                    XLineEdit_setSelection(spin->m_lineEdit, currentPos,
                        totalChars - suffixChars - currentPos);
                    XEvent_accept(event);
                    return;
                }
            } else {
                if (!(currentPos == totalChars && suffixChars > 0) &&
                    currentPos > prefixChars) {
                    /* Qt 此处 setSelection(currentPos, prefix.size()-
                     * currentPos) 传负长度＝向前扩选（prefix..光标）。 */
                    XLineEdit_setSelection(spin->m_lineEdit, currentPos,
                        prefixChars - currentPos);
                    XEvent_accept(event);
                    return;
                }
            }
            /* 已在边界：交编辑框（Qt 的 break 分支）。 */
        }
        break;
    }
    case XKey_Return:
    case XKey_Enter:
        /* 提交编辑：解释文本 + 全选 + 忽略事件 + 发 editingFinished +
         * 转发内嵌编辑框的 returnPressed（qabstractspinbox.cpp:
         * 1048-1052 `emit editingFinished(); emit d->edit->returnPressed();`）。 */
        XAbstractSpinBox_interpretText(spin);
        XAbstractSpinBox_selectAll(spin);
        XEvent_ignore(event);
        spinbox_emitVoidSignal(
            spin, (size_t)XAbstractSpinBox_editingFinished_signal(spin));
        if (spin->m_lineEdit) {
            XVarList* args = XVarList_create(0);
            if (args) {
                if (((XObject*)spin->m_lineEdit)->m_signalSlot) {
                    XObject_emitSignal(
                        (XObject*)spin->m_lineEdit,
                        XSignal(XLineEdit_returnPressed_signal),
                        args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
                } else {
                    XVarList_delete(args);
                }
            }
        }
        return;
    case XKey_Tab:
    case XKey_Backtab:
        /* Tab/Backtab 不转发内嵌编辑框（单行编辑从不插 Tab）：显式忽略，
         * 让框架焦点遍历迁焦到下一候选（对标 Qt QWidget::event 对 Tab 的
         * 焦点链拦截先于 keyPressEvent，qwidget.cpp:9324 前段）。此前被
         * 编辑框消费致 SpinBox→Slider 焦点链断岛（复扫-3 #41 残）。 */
        XEvent_ignore(event);
        return;
    default:
        break;
    }

    /* 其余按键转发内嵌编辑框（对标 Qt：d->edit->event(event)）。 */
    if (spin->m_lineEdit) {
        XObject_event_base((XObject*)spin->m_lineEdit, event);
        /* 对标 Qt qabstractspinbox.cpp:1098-1100：用户键入出非空文本即
         * 复位 clear() 置的 cleared 标志（此后提交/刷新恢复正常）。 */
        if (XLineEdit_text(spin->m_lineEdit)[0] != '\0')
            spin->m_cleared = false;
        return;
    }
    XClass_Parent(XWidget, EXWidget_KeyPressEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 键盘释放：转发内嵌编辑框（长按连续步进为后续扩展）。 */
static void VXAbstractSpinBox_keyReleaseEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_RELEASE) return;
    if (spin->m_lineEdit) {
        XObject_event_base((XObject*)spin->m_lineEdit, event);
        return;
    }
    XClass_Parent(XWidget, EXWidget_KeyReleaseEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 滚轮步进：角度增量累计，每 120 角度=1 步；Ctrl 时 ×10。 */
static void VXAbstractSpinBox_wheelEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    int steps = 0;
    int flags;
    if (!spin || !event || XEvent_type(event) != XEVENT_TYPE_WHEEL) return;
#if XWINDOWEVENT_ON
    {
        XWheelEvent* we = (XWheelEvent*)event;
        XPoint delta = XWheelEvent_angleDelta(we);
        XKeyboardModifiers mods = XWheelEvent_modifiers(we);
        /* 只取纵向角度增量（对标 qabstractspinbox.cpp:1151-1158
         * `wheelDeltaRemainder += event->angleDelta().y()`；只有 macOS
         * +Shift 的合成滚轮才改读 x，本库无该平台分支）。正角度=向上
         * 步进，120=1 步，Ctrl（stepModifier）×10。 */
        spin->m_wheelDeltaRemainder += delta.y;
        steps = spin->m_wheelDeltaRemainder / 120;
        spin->m_wheelDeltaRemainder -= steps * 120;
        if (mods & XKeyboardModifier_ControlModifier) steps *= 10;
    }
#endif /* XWINDOWEVENT_ON */
    if (steps != 0) {
        flags = XAbstractSpinBox_stepEnabled_base(spin);
        if (flags & (steps > 0 ? XAbstractSpinBoxStepEnabledFlag_StepUpEnabled
                               : XAbstractSpinBoxStepEnabledFlag_StepDownEnabled))
            XAbstractSpinBox_stepBy_base(spin, steps);
    }
    XEvent_accept(event);
}

/** @brief 获得焦点：把焦点事件先转发内嵌编辑框再链父类（对标 Qt
 *         QAbstractSpinBox::focusInEvent 的 d->edit->event(event)）。
 *         编辑框收到焦点事件会同步焦点态并自行重绘——修复 night #40：
 *         Tab 进入时焦点落在微调框本体，父控件带焦重绘把子编辑框像素
 *         抹掉而无人重画，编辑区整白、值文本不可见；鼠标点击路径因
 *         mousePressEvent 直发编辑框（编辑框自取焦点重绘）故正常。
 *         随后 Tab/Backtab 原因进入时全选编辑框文本（对标 Qt 同函数
 *         的 selectAll 分支）。 */
static void VXAbstractSpinBox_focusInEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event ||
        XEvent_type(event) != XEVENT_TYPE_FOCUS_IN) return;
    if (spin->m_lineEdit)
        XObject_event_base((XObject*)spin->m_lineEdit, event);
    if (((XFocusEvent*)event)->m_reason == XFocusReason_Tab ||
        ((XFocusEvent*)event)->m_reason == XFocusReason_Backtab) {
        if (spin->m_lineEdit)
            XLineEdit_selectAll(spin->m_lineEdit);
    }
    XClass_Parent(XWidget, EXWidget_FocusInEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 失去焦点：先解释当前文本，再刷新编辑框显示并转发父类、发射
 *         editingFinished。对标 Qt QAbstractSpinBox::focusOutEvent 的
 *         d->updateEdit()：失焦后父控件无焦重绘同样会抹掉子编辑框像素，
 *         经 updateEdit 链（子类刷新编辑框文本→编辑框重绘）恢复显示。
 *         注意不把失焦事件转发编辑框：编辑框失焦门禁会经既有转发线重复
 *         发射 editingFinished（Qt 中二者是不同信号，XGui 已把编辑框
 *         editingFinished 转发为本控件同名信号，详见
 *         spinbox_forwardEditingFinished）。 */
static void VXAbstractSpinBox_focusOutEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event) return;
    /* 对标 Qt focusOutEvent：先 reset 连发定时器（qabstractspinbox.cpp:
     * 1244 `d->reset()`），再 updateEdit（cleared 期间早退）。 */
    spinbox_resetButtons(spin);
    XAbstractSpinBox_interpretText(spin);
    XAbstractSpinBox_updateEdit_base(spin);
    XClass_Parent(XWidget, EXWidget_FocusOutEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    spinbox_emitVoidSignal(
        spin, (size_t)XAbstractSpinBox_editingFinished_signal(spin));
}

/** @brief 关闭事件：先解释当前文本，再转发父类。 */
static void VXAbstractSpinBox_closeEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event) return;
    spinbox_resetButtons(spin);
    XAbstractSpinBox_interpretText(spin);
    XClass_Parent(XWidget, EXWidget_CloseEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 隐藏事件：先解释当前文本，再转发父类。 */
static void VXAbstractSpinBox_hideEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event) return;
    spinbox_resetButtons(spin);
    XAbstractSpinBox_interpretText(spin);
    XClass_Parent(XWidget, EXWidget_HideEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 显示事件：刷新显示文本后转发父类。 */
static void VXAbstractSpinBox_showEvent(XWidget* self, XEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin || !event) return;
    XAbstractSpinBox_updateEdit_base(spin);
    /* §B3：重新显示时指针位置未知 ⇒ 悬停点名作废（防隐藏前的半步提亮
     * 在重现后滞留到下一次 enter/move）。 */
    spin->m_hoverSubControl = 0;
    XClass_Parent(XWidget, EXWidget_ShowEvent,
                  void(*)(XWidget*, XEvent*))((XWidget*)self, event);
}

/** @brief 鼠标移动：转发父类（按住步进按钮期间的方向保持/取消由
 *         XSpinBox 的重载按命中区处理，见 VXSpinBox_mouseMoveEvent）。 */
static void VXAbstractSpinBox_mouseMoveEvent(XWidget* self, XEvent* event)
{
    if (self && event) {
        /* §B3 悬停子控件：未按住的移动刷新命中（对标 Qt
         * QAbstractSpinBox::mouseMoveEvent 的 d->updateHoverControl，
         * qabstractspinbox.cpp:1334）。XSpinBox 有自己的 mouseMove
         * 重载（按下期间的连发方向切换），故那条路径在本槽之外另调
         * 同一入口（XSpinBox.c）。 */
        if (XEvent_type(event) == XEVENT_TYPE_MOUSE_MOVE) {
            XPoint p = XMouseEvent_position((const XMouseEvent*)event);
            XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)self,
                                                p.x, p.y);
        }
        XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                      void(*)(XWidget*, XEvent*))((XWidget*)self, event);
    }
}

/** @brief 指针进入：按 ENTER 携带的局部坐标刷新悬停子控件（§B3）。
 *  @details 悬停主路径是悬停事件族（见 VXAbstractSpinBox_event 的 HOVER_*
 *           分支；Qt QAbstractSpinBox::event 同口径，qabstractspinbox.cpp:
 *           763-766）。本槽保留为**兜底**：直接注入 ENTER 的旧测试与未
 *           合成 hover 事件的平台路径仍能更新命中（ENTER 带坐标，语义
 *           等价 Qt dispatchEnterLeave 给 WA_Hover 控件补发的 HoverEnter）。 */
static void VXAbstractSpinBox_enterEvent(XWidget* self, XEvent* event)
{
    if (!self || !event) return;
#if XWINDOWEVENT_ON
    if (XEvent_type(event) == XEVENT_TYPE_ENTER) {
        XPoint p = XEnterEvent_position((const XEnterEvent*)event);
        XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)self,
                                            p.x, p.y);
    }
#else
    (void)event;
#endif /* XWINDOWEVENT_ON */
}

/** @brief 指针离开：清悬停子控件（Qt 侧 HoverLeave 的 (-1,-1) 落 SC_None）。 */
static void VXAbstractSpinBox_leaveEvent(XWidget* self, XEvent* event)
{
    (void)event;
    if (!self) return;
    XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)self, -1, -1);
}

/** @brief 事件总入口：悬停事件族 → 悬停子控件（对标 QAbstractSpinBox::event
 *         的 HoverEnter/HoverLeave/HoverMove 分支，qabstractspinbox.cpp:
 *         763-766：`d->updateHoverControl(static_cast<const QHoverEvent *>
 *         (event)->position().toPoint());`）。
 *  @details Qt 的悬停子控件由 hover 事件族驱动（mouseMoveEvent 只在按下
 *           拖动时调用 :1334）；本框架的悬停合成器在指针移动派发上按
 *           WA_Hover 父链扇出 HoverMove（XWidget.c
 *           xwidget_dispatchHoverMove，Qt qapplication.cpp:2788-2806），
 *           ENTER/LEAVE 链上补 HoverEnter/HoverLeave
 *           （XWindowSystemInterface.c），故指针进入内嵌编辑框后本控件
 *           仍持续收到带坐标的悬停更新。MOUSE_MOVE/ENTER 兜底槽保留
 *           （见 VXAbstractSpinBox_enterEvent 注）。 */
static bool VXAbstractSpinBox_event(XWidget* self, XEvent* event)
{
    if (self && event) {
        XEventType type = XEvent_type(event);
        if (type == XEVENT_TYPE_HOVER_ENTER ||
            type == XEVENT_TYPE_HOVER_LEAVE ||
            type == XEVENT_TYPE_HOVER_MOVE) {
            XPoint pos = XHoverEvent_position((const XHoverEvent*)event);
            XAbstractSpinBox_updateHoverControl((XAbstractSpinBox*)self,
                                                pos.x, pos.y);
            XEvent_accept(event);
        }
    }
    return XClass_Parent(XWidget, EXObject_Event,
                         bool(*)(XObject*, XEvent*))((XObject*)self, event);
}

/** @brief 定时器事件：消费长按阈值/重复两枚定时器，其余转发父类。
 *  @details 对标 Qt QAbstractSpinBox::timerEvent（qabstractspinbox.cpp:
 *           1228-1268）：
 *           - 阈值定时器到期 ⇒ 杀阈值、记 effectiveSpinRepeatRate（鼠标
 *             按用样式 SH_SpinBox_ClickAutoRepeatRate）、起重复定时器、
 *             立即步进一拍；
 *           - 重复定时器到期 ⇒ accelerated 时 `acceleration +=
 *             rate*0.05`，若 `rate-acceleration >= 10` 则按缩短后的间隔
 *             重起定时器；随后步进一拍；
 *           - 步进方向不可用（stepEnabled 关）⇒ reset 停发。 */
static void VXAbstractSpinBox_timerEvent(XObject* self, XTimerEvent* event)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    XTimerId id;
    bool doStep = false;
    bool up;
    if (!spin || !event) return;
    id = XTimerEvent_timerId(event);
    if (id != XTIMER_INVALID_ID && id == spin->m_spinClickThresholdTimerId) {
        XObject_killTimer(self, spin->m_spinClickThresholdTimerId);
        spin->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
        spin->m_effectiveSpinRepeatRate = spinbox_repeatRate(spin);
        spin->m_acceleration = 0;
        spin->m_spinClickTimerId = XObject_startTimer(
            self, (uint64_t)(spin->m_effectiveSpinRepeatRate > 0
                                 ? spin->m_effectiveSpinRepeatRate
                                 : XABSTRACTSPINBOX_REPEAT_RATE_MS),
            XTimerType_CoarseTimer);
        doStep = true;
    } else if (id != XTIMER_INVALID_ID && id == spin->m_spinClickTimerId) {
        if (spin->m_accelerated) {
            int interval = spin->m_effectiveSpinRepeatRate > 0
                ? spin->m_effectiveSpinRepeatRate
                : XABSTRACTSPINBOX_REPEAT_RATE_MS;
            spin->m_acceleration += (int)((double)interval * 0.05);
            if (interval - spin->m_acceleration >=
                XABSTRACTSPINBOX_REPEAT_MIN_MS) {
                XObject_killTimer(self, spin->m_spinClickTimerId);
                spin->m_spinClickTimerId = XObject_startTimer(
                    self, (uint64_t)(interval - spin->m_acceleration),
                    XTimerType_CoarseTimer);
            }
        }
        doStep = true;
    }
    if (doStep) {
        const int flags = XAbstractSpinBox_stepEnabled_base(spin);
        up = (spin->m_buttonState &
              (uint8_t)XAbstractSpinBoxButtonState_Up) != 0;
        if (!(flags & (up ? XAbstractSpinBoxStepEnabledFlag_StepUpEnabled
                          : XAbstractSpinBoxStepEnabledFlag_StepDownEnabled))) {
            spinbox_resetButtons(spin);
        } else {
            spinbox_repeatStep(spin, up);
        }
        return;
    }
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void(*)(XObject*, XTimerEvent*))(self, event);
}

/** @brief 深拷贝：基类深拷贝后复制编辑框指针语义（拷贝为重建默认编辑框）。 */
static void VXAbstractSpinBox_copy(XAbstractSpinBox* self,
                                   const XAbstractSpinBox* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XAbstractSpinBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Copy,
                  void(*)(XWidget*, const XWidget*))((XWidget*)self,
                                                     (const XWidget*)other);
    self->m_buttonSymbols = other->m_buttonSymbols;
    self->m_keyboardTracking = other->m_keyboardTracking;
    self->m_frame = other->m_frame;
    self->m_correctionMode = other->m_correctionMode;
    self->m_wrapping = other->m_wrapping;
    self->m_accelerated = other->m_accelerated;
    self->m_groupSeparatorShown = other->m_groupSeparatorShown;
    self->m_cleared = other->m_cleared;
    self->m_wheelDeltaRemainder = other->m_wheelDeltaRemainder;
    /* 连发定时器/按钮态不随拷贝迁移（新对象无按住会话）。 */
    self->m_buttonState = (uint8_t)XAbstractSpinBoxButtonState_None;
    self->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
    self->m_spinClickTimerId = XTIMER_INVALID_ID;
    self->m_effectiveSpinRepeatRate = XABSTRACTSPINBOX_REPEAT_RATE_MS;
    self->m_acceleration = 0;
    self->m_stepModifierDown = false;
    /* §B3 悬停子控件为瞬态：不随拷贝/移动继承（同滚动条口径）。 */
    self->m_hoverSubControl = 0;
    /* 尺寸缓存不随拷贝迁移（新对象属性域未定，置未缓存待重算）。 */
    XSize_init(&self->m_cachedSizeHint, -1, -1);
    XSize_init(&self->m_cachedMinimumSizeHint, -1, -1);
    if (self->m_specialValueText) {
        XClassDelete(self->m_specialValueText);
        self->m_specialValueText = NULL;
    }
    if (other->m_specialValueText)
        self->m_specialValueText =
            XString_create_copy(other->m_specialValueText);
    /* §validator：类型化校验器是借用，不跨拷贝继承（§B10 组合框同口径：
     * 残指针接钩即 UAF）。目标壳自己的旧类型化借用作废，且下方重建的
     * 默认编辑框不带校验器 ⇒ 两读取面一致。 */
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    /* 编辑框不可复制：重建默认编辑框（父控件指针指向自身）。 */
    if (self->m_lineEdit)
        XClassDelete(self->m_lineEdit);
    self->m_lineEdit = spinbox_createDefaultLineEdit(self);
}

/** @brief 移动语义：转移编辑框指针与字符串，源对象归构造默认值。 */
static void VXAbstractSpinBox_move(XAbstractSpinBox* self,
                                   XAbstractSpinBox* other)
{
    if (!self || !other || self == other) return;
    if (XClassIsVtableNull(self)) XAbstractSpinBox_init(self, NULL, 0);
    XClass_Parent(XWidget, EXClass_Move,
                  void(*)(XWidget*, XWidget*))((XWidget*)self,
                                               (XWidget*)other);
    if (self->m_lineEdit)
        XClassDelete(self->m_lineEdit);
    self->m_lineEdit = other->m_lineEdit;
    other->m_lineEdit = NULL;
    /* §validator：类型化校验器是借用，move 不转移（§B10 组合框「两字段
     * 同批清」同口径）。搬过来的行编辑若装着 other 的类型化面，按身份
     * 摘掉再让目标壳按自己的（已清空的）事实源重挂，避免两个壳共享一个
     * 借用指针或目标壳留悬垂调用点；外部行编辑自设的类型化校验器不碰。 */
    if (self->m_lineEdit && other->m_validatorTypedInstalled &&
        XLineEdit_validatorObject(self->m_lineEdit) ==
            other->m_validatorTypedInstalled)
        XLineEdit_setValidator_2(self->m_lineEdit, NULL);
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    other->m_validatorObject = NULL;
    other->m_validatorTypedInstalled = NULL;
    if (self->m_specialValueText) {
        XClassDelete(self->m_specialValueText);
        self->m_specialValueText = NULL;
    }
    self->m_specialValueText = other->m_specialValueText;
    other->m_specialValueText = NULL;
    self->m_buttonSymbols = other->m_buttonSymbols;
    self->m_keyboardTracking = other->m_keyboardTracking;
    self->m_frame = other->m_frame;
    self->m_correctionMode = other->m_correctionMode;
    self->m_wrapping = other->m_wrapping;
    self->m_accelerated = other->m_accelerated;
    self->m_groupSeparatorShown = other->m_groupSeparatorShown;
    self->m_cleared = other->m_cleared;
    self->m_wheelDeltaRemainder = other->m_wheelDeltaRemainder;
    /* 连发定时器随内容搬家但源件已无按住会话：源侧复位、目标侧
     * 只搬状态位不搬定时器 ID（定时器归源对象所有）。 */
    self->m_buttonState = other->m_buttonState;
    self->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
    self->m_spinClickTimerId = XTIMER_INVALID_ID;
    self->m_effectiveSpinRepeatRate = other->m_effectiveSpinRepeatRate;
    self->m_acceleration = other->m_acceleration;
    self->m_stepModifierDown = other->m_stepModifierDown;
    /* §B3 悬停子控件为瞬态：不随迁，两侧都归零。 */
    self->m_hoverSubControl = 0;
    other->m_hoverSubControl = 0;
    /* 尺寸缓存随值域一起转移（值域/前后缀域同属内容域；Qt 无此语义，
       本库 move 惯例=内容整体搬家，缓存与内容保持一致）。 */
    self->m_cachedSizeHint = other->m_cachedSizeHint;
    self->m_cachedMinimumSizeHint = other->m_cachedMinimumSizeHint;
    XSize_init(&other->m_cachedSizeHint, -1, -1);
    XSize_init(&other->m_cachedMinimumSizeHint, -1, -1);
    other->m_buttonSymbols = (uint8_t)XAbstractSpinBoxButtonSymbols_UpDownArrows;
    other->m_keyboardTracking = true;
    other->m_frame = true;
    other->m_correctionMode = (uint8_t)XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue;
    other->m_wrapping = false;
    other->m_accelerated = false;
    other->m_groupSeparatorShown = false;
    other->m_cleared = false;
    other->m_wheelDeltaRemainder = 0;
    other->m_buttonState = (uint8_t)XAbstractSpinBoxButtonState_None;
    other->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
    other->m_spinClickTimerId = XTIMER_INVALID_ID;
    other->m_effectiveSpinRepeatRate = XABSTRACTSPINBOX_REPEAT_RATE_MS;
    other->m_acceleration = 0;
    other->m_stepModifierDown = false;
}

/** @brief 析构：释放内嵌编辑框与特殊值文本。 */
static void VXAbstractSpinBox_deinit(XClass* obj)
{
    XAbstractSpinBox* self = (XAbstractSpinBox*)obj;
    if (!self) return;
    /* 先停连发定时器（定时器节点挂在事件分发器上，对象析构后回调即
     * 悬垂；Qt 析构同样 reset）。 */
    spinbox_resetButtons(self);
    if (self->m_lineEdit)
        XClassDelete(self->m_lineEdit);
    self->m_lineEdit = NULL;
    if (self->m_specialValueText) {
        XClassDelete(self->m_specialValueText);
        self->m_specialValueText = NULL;
    }
    /* §validator：借用指针不随对象入土（行编辑已先删）；显式归零，
     * 全生命周期路径 init/设/清/拷/移/deinit 无悬垂借用。 */
    self->m_validatorObject = NULL;
    self->m_validatorTypedInstalled = NULL;
    XClass_Deinit_Parent(XWidget, (XWidget*)obj);
}

/* ==================== 生命周期 ==================== */

#if XINPUTMETHOD_ON
/** @brief 输入法查询（P3-04，对标 QAbstractSpinBox::inputMethodQuery，
 *         qabstractspinbox.cpp:732-743）。
 *  @details Qt 语义：先把查询**转发给内嵌行编辑**（`d->edit->
 *           inputMethodQuery(query)`），随后 `query == ImHints` 且自身
 *           hints 非零时返回 `hints | lineEditValue.toInt()`，其余原样
 *           返回行编辑结果。
 *           影响面：`XDateTimeEdit` 壳持 WA_InputMethodEnabled 且把行编辑
 *           设为 NoFocus/鼠标穿透（鼠标/焦点都在壳上）⇒ 壳才是 IM 目标；
 *           补上本转发后壳能给出 ImSurroundingText/ImCursorPosition/
 *           ImCurrentSelection/ImAbsolutePosition 等真实值（此前落到
 *           XWidget 的默认实现，只有 ImCursorRectangle=w/2 与 ImHints）。
 *           无内嵌行编辑（替换为 NULL）时按 Qt 口径返回无效变体 NULL。 */
static XVariant* VXAbstractSpinBox_inputMethodQuery(const XWidget* self,
                                                    XInputMethodQuery query)
{
    const XAbstractSpinBox* box = (const XAbstractSpinBox*)self;
    XVariant* lineEditValue;
    if (!self) return NULL;
    lineEditValue = box->m_lineEdit
        ? XWidget_inputMethodQuery_base((const XWidget*)box->m_lineEdit, query)
        : NULL;
    /* 对标 Qt：只合并 ImHints，且**自身 hints 非零**时才合并
     * （`if (const int hints = inputMethodHints())`；零 hints 原样透传，
     * 不把行编辑的 hints 抹成 0）。 */
    if (query == XInputMethodQuery_ImHints) {
        const int hints = (int)XWidget_inputMethodHints(self);
        if (hints) {
            int merged = hints;
            if (lineEditValue)
                merged |= XVariant_toInt(lineEditValue);
            if (lineEditValue)
                XClassDelete((XClass*)lineEditValue);
            {
                int32_t value = (int32_t)merged;
                return XVariant_create(&value, sizeof(value),
                                       XVariantType_Int32);
            }
        }
    }
    return lineEditValue;
}
#endif /* XINPUTMETHOD_ON */

XVtable* XAbstractSpinBox_class_init(void)
{
    void* protectedSlots[] = {
        VXAbstractSpinBox_stepBy,
        VXAbstractSpinBox_validate,
        VXAbstractSpinBox_fixup,
        VXAbstractSpinBox_clear,
        VXAbstractSpinBox_stepEnabled,
        VXAbstractSpinBox_interpret,
        VXAbstractSpinBox_updateEdit,
        VXAbstractSpinBox_prefixText,
        VXAbstractSpinBox_suffixText
    };

    XVTABLE_INIT_DEFAULT(XAbstractSpinBox)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_ADD_FUNC_LIST_DEFAULT(protectedSlots);

    /* [2026-12-11 第五波 WIDGET] 基类 sizeHint/minimumSizeHint：Qt 在
     * QAbstractSpinBox 实现并注册为虚函数（qabstractspinbox.cpp:866/904），
     * 未覆写的派生类可直接回落；此前只有 XSpinBox/XDateTimeEdit 自己注册。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_SizeHint, VXAbstractSpinBox_sizeHintSlot);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MinimumSizeHint,
                             VXAbstractSpinBox_minimumSizeHintSlot);

    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent, VXAbstractSpinBox_resizeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ChangeEvent, VXAbstractSpinBox_changeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXAbstractSpinBox_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyReleaseEvent, VXAbstractSpinBox_keyReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_WheelEvent, VXAbstractSpinBox_wheelEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent, VXAbstractSpinBox_focusInEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent, VXAbstractSpinBox_focusOutEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_CloseEvent, VXAbstractSpinBox_closeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_HideEvent, VXAbstractSpinBox_hideEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent, VXAbstractSpinBox_showEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent, VXAbstractSpinBox_mouseMoveEvent);
    /* §B3 悬停子控件：悬停事件族是主路径（Qt QAbstractSpinBox::event 的
     * HoverEnter/Leave/Move 分支，qabstractspinbox.cpp:763-766）；
     * ENTER/LEAVE 为无 hover 合成平台的兜底。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_Event, VXAbstractSpinBox_event);
    /* 〔2026-11-21〕Return 只由容器结算一次（见 VXAbstractSpinBox_eventFilter）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter,
                             VXAbstractSpinBox_eventFilter);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_EnterEvent, VXAbstractSpinBox_enterEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent, VXAbstractSpinBox_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXAbstractSpinBox_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_StepBy, VXAbstractSpinBox_stepBy);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_Validate, VXAbstractSpinBox_validate);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_Fixup, VXAbstractSpinBox_fixup);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_Clear, VXAbstractSpinBox_clear);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_StepEnabled, VXAbstractSpinBox_stepEnabled);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_Interpret, VXAbstractSpinBox_interpret);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_UpdateEdit, VXAbstractSpinBox_updateEdit);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_PrefixText, VXAbstractSpinBox_prefixText);
    XVTABLE_OVERLOAD_DEFAULT(EXAbstractSpinBox_SuffixText, VXAbstractSpinBox_suffixText);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXAbstractSpinBox_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Copy, VXAbstractSpinBox_copy);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Move, VXAbstractSpinBox_move);
#if XINPUTMETHOD_ON
    /* P3-04：inputMethodQuery 转发内嵌行编辑 + ImHints 按位或
     * （对标 QAbstractSpinBox::inputMethodQuery 重载）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_InputMethodQuery,
                             VXAbstractSpinBox_inputMethodQuery);
#endif

    return XVTABLE_DEFAULT;
}

void XAbstractSpinBox_init(XAbstractSpinBox* self, XWidget* parent,
                           XWidgetFlags flags)
{
    if (!self) return;
    XWidget_init((XWidget*)self, parent, flags);
    XClassSetVtable(self, XAbstractSpinBox);
    /* 对标 QAbstractSpinBoxPrivate::init 的 setFocusPolicy
     * （qabstractspinbox.cpp:1605 `q->setFocusPolicy(Qt::WheelFocus)`）：
     * Tab/点击/滚轮都可聚焦；Tab/方向键由 keyPressEvent 分工（Tab 显式
     * ignore 交焦点遍历，见 VXAbstractSpinBox_keyPressEvent）。此前本库
     * 设 StrongFocus（缺滚轮聚焦位 0x4，取值 0x0b）；Qt 为 WheelFocus
     * （0x0f），现按 Qt 对齐。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_WheelFocus);
    /* 对标 QAbstractSpinBoxPrivate::init 的尺寸策略
     * （qabstractspinbox.cpp:1606 `q->setSizePolicy(QSizePolicy(
     * QSizePolicy::Minimum, QSizePolicy::Fixed, QSizePolicy::SpinBox))`）：
     * 水平取最小提示（可增长）、垂直固定（高度锁在 sizeHint，不随布局
     * 纵向拉伸）。 */
    XWidget_setSizePolicy((XWidget*)self, XWidgetSizePolicy_Minimum,
                          XWidgetSizePolicy_Fixed);

    self->m_lineEdit = NULL;
    self->m_buttonSymbols = (uint8_t)XAbstractSpinBoxButtonSymbols_UpDownArrows;
    self->m_keyboardTracking = true;
    self->m_frame = true;
    self->m_correctionMode = (uint8_t)XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue;
    self->m_wrapping = false;
    self->m_accelerated = false;
    self->m_groupSeparatorShown = false;
    self->m_specialValueText = NULL;
    self->m_cleared = false;
    self->m_validatorObject = NULL;  /* §validator 尾部字段：init 显式清零。 */
    self->m_validatorTypedInstalled = NULL; /* §validator 身份快照，显式清零。 */
    self->m_wheelDeltaRemainder = 0;
    self->m_buttonState = (uint8_t)XAbstractSpinBoxButtonState_None;
    self->m_spinClickThresholdTimerId = XTIMER_INVALID_ID;
    self->m_spinClickTimerId = XTIMER_INVALID_ID;
    self->m_effectiveSpinRepeatRate = XABSTRACTSPINBOX_REPEAT_RATE_MS;
    self->m_acceleration = 0;
    self->m_stepModifierDown = false;
    self->m_hoverSubControl = 0;     /* §B3 悬停子控件，init 显式清零。 */
    self->m_suppressForwardFinished = 0; /* 2026-11-21 尾部字段，init 显式清零。 */
    /* 尺寸缓存置「未缓存」（width<0 哨兵；Qt 构造态缓存即空 QSize）。 */
    XSize_init(&self->m_cachedSizeHint, -1, -1);
    XSize_init(&self->m_cachedMinimumSizeHint, -1, -1);
    self->m_lineEdit = spinbox_createDefaultLineEdit(self);
}

XAbstractSpinBox* XAbstractSpinBox_create_ex(XMemoryType memory,
                                             XWidget* parent,
                                             XWidgetFlags flags)
{
    XAbstractSpinBox* self =
        (XAbstractSpinBox*)XMemory_malloc(sizeof(XAbstractSpinBox), memory);
    if (!self) return NULL;
    XAbstractSpinBox_init(self, parent, flags);
    Set_Class_Memory(self, memory); Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 属性（对标 QAbstractSpinBox public API） ==================== */

XLineEdit* XAbstractSpinBox_lineEdit(const XAbstractSpinBox* self)
{
    return self ? self->m_lineEdit : NULL;
}

/** @brief 替换内嵌编辑框（对标 QAbstractSpinBox::setLineEdit）。
 *  @note  NULL 语义（P3-04 定版）：Qt 对 NULL 是拒绝（Q_ASSERT+return，
 *         内嵌编辑框永不落空）；本库 C API 无错误返回通道，且本类全部
 *         编辑框消费点（text/validate/stepBy/sizeHint/inputMethodQuery）
 *         均按 m_lineEdit==NULL 守卫，故把 NULL 定为「清空内嵌编辑框」
 *         ——进入无内嵌行编辑态，inputMethodQuery 转发随之无源、返回
 *         无效变体 NULL（VXAbstractSpinBox_inputMethodQuery 同口径）。
 *         清空时容器焦点代理一并撤销，避免指向待删旧编辑框悬垂。
 *  @note  不变量警示（缺陷⑥ 2026-10-02 定版）：日期时间家族
 *         （XDateTimeEdit/XDateEdit/XTimeEdit）不得经此换编辑框——
 *         XDateTimeEdit_init 在 init 链上对默认编辑框置鼠标穿透
 *         （TransparentForMouseEvents）+NoFocus+反向焦点代理（编辑框
 *         →壳），配合壳 WA14+DigitsOnly 构成「字段直点→notifyPress
 *         穿透上溯到壳→Digits 数字盘」整链；经此换上的新编辑框三样
 *         全无（hints=ImhNone），childAt 重新命中编辑框、vtable 短路
 *         放行（xkb_supportedTarget 行编辑分支）直弹 QWERTY，缺陷⑥
 *         复发。当前全仓库无调用点（仅 XSpinBox 宏别名），留作契约
 *         锚点。 */
void XAbstractSpinBox_setLineEdit(XAbstractSpinBox* self, XLineEdit* lineEdit)
{
    if (!self) return;
    if (lineEdit == self->m_lineEdit) return;
    if (self->m_lineEdit) {
        /* 旧编辑框可能在自身按键/输入法回调链中被换；延迟回收
           （对标 Qt QAbstractSpinBox::setLineEdit）。 */
        XObject_deleteLater((XObject*)self->m_lineEdit);
    }
    self->m_lineEdit = lineEdit;
    if (!self->m_lineEdit) {
        /* NULL＝清空（进入「无内嵌行编辑」态，见头注 NULL 语义）：
           容器焦点代理原指向旧编辑框，随清空一并撤销防悬垂；
           不再重建默认编辑框（重建会让「无源转发」分支不可达）。 */
        XWidget_setFocusProxy((XWidget*)self, NULL);
    }
    else {
        /* 对标 Qt QAbstractSpinBox::setLineEdit 的
           d->edit->setFocusProxy(q)：替换编辑框后焦点代理跟迁，
           保持「容器 hasFocus ⇔ 编辑框持焦」判据（与
           spinbox_createDefaultLineEdit 注册点同口径）。 */
        spinbox_syncEditFieldGeometry(self);
        XWidget_setFocusProxy((XWidget*)self, (XWidget*)self->m_lineEdit);
        /* 〔2026-11-21〕换框后重装「Return 只由容器结算」的过滤器
           （旧框已 deleteLater，新框需同款接线，见 createDefaultLineEdit）。 */
        XObject_installEventFilter((XObject*)self->m_lineEdit,
                                   (XObject*)self);
        /* §validator：换框后把持有的类型化校验器重挂到新框（对标 Qt
         * setLineEdit 的 `if (!d->edit->validator())
         * d->edit->setValidator(d->validator)`，qabstractspinbox.cpp:684-685）。
         * 未持有校验器时只摘本壳装的类型化面，外部钩子原样保留。 */
        spinbox_applyValidatorObject(self);
    }
}

int XAbstractSpinBox_buttonSymbols(const XAbstractSpinBox* self)
{
    return self ? self->m_buttonSymbols
                : XAbstractSpinBoxButtonSymbols_UpDownArrows;
}

void XAbstractSpinBox_setButtonSymbols(XAbstractSpinBox* self, int symbols)
{
    if (!self || self->m_buttonSymbols == symbols) return;
    if (symbols != XAbstractSpinBoxButtonSymbols_NoButtons &&
        symbols != XAbstractSpinBoxButtonSymbols_UpDownArrows &&
        symbols != XAbstractSpinBoxButtonSymbols_PlusMinus)
        return;
    self->m_buttonSymbols = (uint8_t)symbols;
    XWidget_update((XWidget*)self);
    /* 编辑框几何与绘制同源（样式 SC_SpinBoxEditField；NoButtons 全宽）。 */
    spinbox_syncEditFieldGeometry(self);
    /* 对标 Qt setButtonSymbols（qabstractspinbox.cpp:177-185）：改符号后
     * 通知布局重新协商（updateGeometry）。注意 Qt 此处**不清**尺寸缓存
     * （缓存只在字体/样式/量程/前后缀/特殊值变化时失效）——布局再协商时
     * sizeHint 返回的仍是旧符号下算出的缓存值，Qt 行为原样保留。 */
    XWidget_updateGeometry((XWidget*)self);
}

void XAbstractSpinBox_setCorrectionMode(XAbstractSpinBox* self, int mode)
{
    if (!self) return;
    if (mode != XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue &&
        mode != XAbstractSpinBoxCorrectionMode_CorrectToNearestValue)
        return;
    self->m_correctionMode = (uint8_t)mode;
}

int XAbstractSpinBox_correctionMode(const XAbstractSpinBox* self)
{
    return self ? self->m_correctionMode
                : XAbstractSpinBoxCorrectionMode_CorrectToPreviousValue;
}

bool XAbstractSpinBox_hasAcceptableInput(const XAbstractSpinBox* self)
{
    const char* text;
    int pos = 0;
    if (!self || !self->m_lineEdit) return false;
    text = XLineEdit_text(self->m_lineEdit);
    /* 两层校验：子类 Validate 虚槽（对标 q->validate）+ 类型化校验器
     * （对标 QSpinBoxValidator 装到行编辑的 QValidator::validate）。
     * 未装类型化校验器时 spinbox_validatorObjectAccepts 恒 true ⇒ 既有
     * 行为逐字不变。 */
    if (XAbstractSpinBox_validate_base((XAbstractSpinBox*)self,
                                       text, &pos) !=
        XValidatorState_Acceptable)
        return false;
    return spinbox_validatorObjectAccepts(self, text);
}

void XAbstractSpinBox_setValidator_2(XAbstractSpinBox* self,
                                     XValidator* validator)
{
    if (!self) return;
    /* 借用，不取得所有权、不解引用派生字段（编译期按 XValidator* 把关）。
     * 与 XLineEdit/XComboBox 的 setValidator_2 同款；NULL 清除接线。 */
    self->m_validatorObject = validator;
    spinbox_applyValidatorObject(self);
}

XValidator* XAbstractSpinBox_validatorObject(const XAbstractSpinBox* self)
{
    return self ? self->m_validatorObject : NULL;
}

const char* XAbstractSpinBox_text(const XAbstractSpinBox* self)
{
    if (!self || !self->m_lineEdit) return "";
    return XLineEdit_text(self->m_lineEdit);
}

const char* XAbstractSpinBox_specialValueText(const XAbstractSpinBox* self)
{
    const char* text;
    if (!self || !self->m_specialValueText) return "";
    text = XString_toUtf8(self->m_specialValueText);
    return text ? text : "";
}

void XAbstractSpinBox_setSpecialValueText(XAbstractSpinBox* self,
                                          const char* text)
{
    if (!self) return;
    if (!text) text = "";
    /* [2026-12-11 第五波 WIDGET] Qt 的 setSpecialValueText 无同值早退
     * （qabstractspinbox.cpp:241-249）：无条件赋值 → 清 cachedSizeHint →
     * clearCache → updateEdit。同值调用仍刷新显示，故不做早退；此前本库
     * 的同值 return 会让「外部改乱行编辑文本后再 setSpecialValueText(同值)」
     * 无法收敛回特殊值文本（Qt 会收敛）。 */
    if (!self->m_specialValueText)
        self->m_specialValueText = XString_create();
    if (self->m_specialValueText)
        XString_assign_utf8(self->m_specialValueText, text);
    /* 对标 Qt setSpecialValueText（qabstractspinbox.cpp:246）：只失效
     * sizeHint 缓存（minimumSizeHint 不量特殊值文本，注释原文
     * "minimumSizeHint doesn't care about specialValueText"），且不发
     * updateGeometry——布局通知 Qt 也不发，下次协商自然重算。 */
    spinbox_invalidateSizeHints(self, false);
    /* 值==minimum 时显示刷新（经 UpdateEdit 虚槽）。 */
    XAbstractSpinBox_updateEdit_base(self);
}

bool XAbstractSpinBox_wrapping(const XAbstractSpinBox* self)
{
    return self ? self->m_wrapping : false;
}

void XAbstractSpinBox_setWrapping(XAbstractSpinBox* self, bool wrapping)
{
    if (self) self->m_wrapping = wrapping;
}

bool XAbstractSpinBox_isReadOnly(const XAbstractSpinBox* self)
{
    return self && self->m_lineEdit
        ? XLineEdit_isReadOnly(self->m_lineEdit) : false;
}

void XAbstractSpinBox_setReadOnly(XAbstractSpinBox* self, bool readOnly)
{
    if (self && self->m_lineEdit)
        XLineEdit_setReadOnly(self->m_lineEdit, readOnly);
}

bool XAbstractSpinBox_keyboardTracking(const XAbstractSpinBox* self)
{
    return self ? self->m_keyboardTracking : true;
}

void XAbstractSpinBox_setKeyboardTracking(XAbstractSpinBox* self,
                                          bool tracking)
{
    if (self) self->m_keyboardTracking = tracking;
}

int XAbstractSpinBox_alignment(const XAbstractSpinBox* self)
{
    return self && self->m_lineEdit
        ? XLineEdit_alignment(self->m_lineEdit) : 0;
}

void XAbstractSpinBox_setAlignment(XAbstractSpinBox* self, int alignment)
{
    if (self && self->m_lineEdit)
        XLineEdit_setAlignment(self->m_lineEdit, alignment);
}

bool XAbstractSpinBox_hasFrame(const XAbstractSpinBox* self)
{
    return self ? self->m_frame : true;
}

void XAbstractSpinBox_setFrame(XAbstractSpinBox* self, bool on)
{
    /* 对标 Qt setFrame（qabstractspinbox.cpp:355-361）：置位后立即重绘 +
     * 重排内嵌编辑框几何（EditField 边距按 PM_SpinBoxFrameWidth 收放，
     * frame 关→编辑区吃满全宽；此前缺同步，边框变化要等下一次 RESIZE
     * 才可见；XSpinBox 转发层用逗号宏补的 update 已并入此处基类 setter，
     * 其它子类直呼基类亦生效）。Qt 同样不清尺寸缓存。 */
    if (!self || self->m_frame == on) return;
    self->m_frame = on;
    XWidget_update((XWidget*)self);
    spinbox_syncEditFieldGeometry(self);
}

void XAbstractSpinBox_setAccelerated(XAbstractSpinBox* self, bool on)
{
    if (self) self->m_accelerated = on;
}

bool XAbstractSpinBox_isAccelerated(const XAbstractSpinBox* self)
{
    return self ? self->m_accelerated : false;
}

void XAbstractSpinBox_setGroupSeparatorShown(XAbstractSpinBox* self,
                                             bool shown)
{
    if (!self || self->m_groupSeparatorShown == shown) return;
    self->m_groupSeparatorShown = shown;
    /* 显示文本刷新（经 UpdateEdit 虚槽）。 */
    XAbstractSpinBox_updateEdit_base(self);
}

bool XAbstractSpinBox_isGroupSeparatorShown(const XAbstractSpinBox* self)
{
    return self ? self->m_groupSeparatorShown : false;
}

void XAbstractSpinBox_interpretText(XAbstractSpinBox* self)
{
    if (!self) return;
    /* 对标 Qt QAbstractSpinBoxPrivate::interpret 的 validate/fixup 前置
     * （qabstractspinbox.cpp:1893-1901）：类型化校验器不可接受时先 fixup，
     * 修复后文本写回行编辑供子类 interpret 解析。无类型化校验器时早退
     * ⇒ 既有 interpret 行为零变化。 */
    spinbox_interpretValidatorObject(self);
    XAbstractSpinBox_interpret_base(self);
}

/* ==================== 公共槽 ==================== */

void XAbstractSpinBox_stepUp(XAbstractSpinBox* self)
{
    XAbstractSpinBox_stepBy_base(self, 1);
}

void XAbstractSpinBox_stepDown(XAbstractSpinBox* self)
{
    XAbstractSpinBox_stepBy_base(self, -1);
}

void XAbstractSpinBox_selectAll(XAbstractSpinBox* self)
{
    /* 〔2026-11-21 主线程 Qt 对齐〕对标 Qt `QAbstractSpinBox::selectAll`
     * （qabstractspinbox.cpp:493-504）：非 specialValue 时选区 =
     * **[prefix 长度, displayText 长度 - suffix 长度]**——**排除前后缀**
     * （`setSelection(tmp, -(tmp - prefix.size()))`）；只有 specialValue
     * 时才整段全选。X 无 specialValue 开关（只有 specialValueText）⇒
     * 走非特殊分支。
     * 旧实现整段 `XLineEdit_selectAll` ⇒ 前缀/后缀被一并选中（可观察差异）。
     * 长度口径：本库选区按 UTF-8 字符数（spinbox_utf8Chars，与上方
     * Home/End 分支同口径），Qt 按 UTF-16 码元。 */
    const char* prefix;
    const char* suffix;
    int prefixChars;
    int suffixChars;
    int totalChars;
    int end;
    if (!self) return;
    if (!self->m_lineEdit) return;
    prefix = XAbstractSpinBox_prefixText_base(self);
    suffix = XAbstractSpinBox_suffixText_base(self);
    prefixChars = spinbox_utf8Chars(prefix);
    suffixChars = spinbox_utf8Chars(suffix);
    totalChars = spinbox_utf8Chars(XLineEdit_text(self->m_lineEdit));
    end = totalChars - suffixChars;
    if (end > prefixChars) {
        XLineEdit_setSelection(self->m_lineEdit, prefixChars,
                               end - prefixChars);
        return;
    }
    /* 无正文可选（end <= prefixChars）⇒ 回落整段全选（等同 Qt specialValue 分支效果）。 */
    XLineEdit_selectAll(self->m_lineEdit);
}

/* ==================== 步进按钮长按连发 ==================== */

void XAbstractSpinBox_spinButtonPress(XAbstractSpinBox* self, bool up)
{
    uint8_t dir = (uint8_t)(up ? XAbstractSpinBoxButtonState_Up
                               : XAbstractSpinBoxButtonState_Down);
    int flags;
    if (!self) return;
    /* 对标 Qt updateState：同向已按住 ⇒ 幂等返回。 */
    if (self->m_buttonState & dir) return;
    spinbox_resetButtons(self);
    flags = XAbstractSpinBox_stepEnabled_base(self);
    if (!(flags & (up ? XAbstractSpinBoxStepEnabledFlag_StepUpEnabled
                      : XAbstractSpinBoxStepEnabledFlag_StepDownEnabled)))
        return;
    self->m_buttonState = (uint8_t)(dir |
                                    XAbstractSpinBoxButtonState_Mouse);
    XWidget_update((XWidget*)self);
    spinbox_repeatStep(self, up);
    self->m_effectiveSpinRepeatRate = spinbox_repeatRate(self);
    self->m_acceleration = 0;
    self->m_spinClickThresholdTimerId = XObject_startTimer(
        (XObject*)self, (uint64_t)spinbox_repeatThreshold(self),
        XTimerType_CoarseTimer);
}

void XAbstractSpinBox_spinButtonRelease(XAbstractSpinBox* self)
{
    if (!self) return;
    spinbox_resetButtons(self);
}

bool XAbstractSpinBox_isSpinButtonActive(const XAbstractSpinBox* self)
{
    return self &&
           (self->m_buttonState &
            (uint8_t)XAbstractSpinBoxButtonState_ButtonMask) != 0;
}

int XAbstractSpinBox_buttonState(const XAbstractSpinBox* self)
{
    return self ? (int)self->m_buttonState
                : (int)XAbstractSpinBoxButtonState_None;
}

void XAbstractSpinBox_setStepModifierDown(XAbstractSpinBox* self, bool down)
{
    if (self) self->m_stepModifierDown = down;
}

void XAbstractSpinBox_clear(XAbstractSpinBox* self)
{
    /* 对标 QAbstractSpinBox::clear 公共虚槽（qabstractspinbox.cpp:510-
     * 517）：经 EXAbstractSpinBox_Clear 虚槽分派，基类默认清空全部文本并
     * 置内部 cleared 标志；XSpinBox 保留前缀/后缀，XDateTimeEdit 只清
     * 当前分段（两者的 Override 与 Qt 完全同构）。 */
    XAbstractSpinBox_clear_base(self);
}

/* ==================== 虚槽调度入口（*_base） ==================== */

void XAbstractSpinBox_stepBy_base(XAbstractSpinBox* self, int steps)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    XClassGetVirtualFunc(self, EXAbstractSpinBox_StepBy,
                         void(*)(XAbstractSpinBox*, int))(self, steps);
}

XValidatorState XAbstractSpinBox_validate_base(XAbstractSpinBox* self,
                                               const char* input, int* pos)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return XValidatorState_Invalid;
    return XClassGetVirtualFunc(self, EXAbstractSpinBox_Validate,
                                XValidatorState(*)(XAbstractSpinBox*,
                                                   const char*, int*))(
        self, input, pos);
}

void XAbstractSpinBox_fixup_base(XAbstractSpinBox* self, char* input,
                                 size_t capacity)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_Fixup, bool)) return;
    XClassGetVirtualFunc(self, EXAbstractSpinBox_Fixup,
                         void(*)(XAbstractSpinBox*, char*, size_t))(
        self, input, capacity);
}

void XAbstractSpinBox_clear_base(XAbstractSpinBox* self)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_Clear, bool)) return;
    XClassGetVirtualFunc(self, EXAbstractSpinBox_Clear,
                         void(*)(XAbstractSpinBox*))(self);
}

int XAbstractSpinBox_stepEnabled_base(XAbstractSpinBox* self)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return XAbstractSpinBoxStepEnabledFlag_StepNone;
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_StepEnabled, bool))
        return XAbstractSpinBoxStepEnabledFlag_StepNone;
    return XClassGetVirtualFunc(self, EXAbstractSpinBox_StepEnabled,
                                int(*)(XAbstractSpinBox*))(self);
}

void XAbstractSpinBox_interpret_base(XAbstractSpinBox* self)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_Interpret, bool))
        return;
    XClassGetVirtualFunc(self, EXAbstractSpinBox_Interpret,
                         void(*)(XAbstractSpinBox*))(self);
}

void XAbstractSpinBox_updateEdit_base(XAbstractSpinBox* self)
{
    if (ISNULL(self, "XAbstractSpinBox") ||
        ISNULL(XClassGetVtable(self), "Vtable"))
        return;
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_UpdateEdit, bool))
        return;
    XClassGetVirtualFunc(self, EXAbstractSpinBox_UpdateEdit,
                         void(*)(XAbstractSpinBox*))(self);
}

const char* XAbstractSpinBox_prefixText_base(const XAbstractSpinBox* self)
{
    const char* text;
    if (!self || !XClassGetVtable(self)) return "";
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_PrefixText, bool))
        return "";
    text = XClassGetVirtualFunc(self, EXAbstractSpinBox_PrefixText,
                                const char*(*)(const XAbstractSpinBox*))(
        self);
    return text ? text : "";
}

const char* XAbstractSpinBox_suffixText_base(const XAbstractSpinBox* self)
{
    const char* text;
    if (!self || !XClassGetVtable(self)) return "";
    if (!XClassGetVirtualFunc(self, EXAbstractSpinBox_SuffixText, bool))
        return "";
    text = XClassGetVirtualFunc(self, EXAbstractSpinBox_SuffixText,
                                const char*(*)(const XAbstractSpinBox*))(
        self);
    return text ? text : "";
}

/* ==================== 信号 ==================== */

void* XAbstractSpinBox_editingFinished_signal(XAbstractSpinBox* self)
{
    return (void*)(size_t)XAbstractSpinBox_editingFinished_signal;
}

/* ==================== 基类尺寸提示虚槽（对标 QAbstractSpinBox 基类实现） ==================== */

/** @brief 按 Qt QAbstractSpinBox::sizeHint/minimumSizeHint 口径算基类提示。
 *  @details Qt 两函数都在基类实现（qabstractspinbox.cpp:866/904），派生类
 *           不重载即可回落。本库此前基类无 EXWidget_SizeHint/MinimumSizeHint
 *           覆写，只有 XSpinBox/XDateTimeEdit 各自注册 ⇒ 裸基类（及未覆写
 *           的派生类）只能读 XWidget 的推送缓存（构造期未设 ⇒ -1），特殊值
 *           文本变化对尺寸完全不可见。现经本槽补齐基类语义：宽取内嵌行编辑
 *           提示与特殊值文本度量者，加光标 2px 与外框；高取行编辑提示高。
 *           数值量程探针（textFromValue(min/max)）属派生类值域，由 XSpinBox
 *           等自己覆写，与本基类槽互不冲突。 */
static XSize spinbox_baseBuildHint(const XAbstractSpinBox* self, bool minimum)
{
    XSize out;
    XSize editHint;
    XLineEdit* edit;
    int w;
    int h;
    if (!self) { XSize_init(&out, -1, -1); return out; }
    edit = self->m_lineEdit;
    if (edit)
        editHint = minimum ? XWidget_minimumSizeHint_base((XWidget*)edit)
                           : XWidget_sizeHint_base((XWidget*)edit);
    else
        XSize_init(&editHint, 0, 0);
    w = editHint.width > 0 ? editHint.width : 0;
    /* 特殊值文本单独量（Qt sizeHint :886-889 / minimumSizeHint :926-929：
     * 不追加前后缀，整段替换显示时前后缀让位）。 */
    if (self->m_specialValueText) {
        const char* sp = XString_toUtf8(self->m_specialValueText);
        if (sp && sp[0]) {
            XFont font = XWidget_font((const XWidget*)self);
            int sw = XPainter_textWidth(&font, sp);
            XClassDeinit(&font);
            if (sw > w) w = sw;
        }
    }
    w += 2; /* 光标闪烁位（Qt sizeHint :890 / minimumSizeHint :930 `w += 2`）。 */
    h = editHint.height > 0 ? editHint.height : 14;
    {
        int fw = XAbstractSpinBox_frameWidthFor(self);
        XSize_init(&out, w + 2 * fw, h + 2 * fw);
    }
    return out;
}

static XSize VXAbstractSpinBox_sizeHintSlot(const XWidget* self)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin) { XSize out; XSize_init(&out, -1, -1); return out; }
    if (spin->m_cachedSizeHint.width < 0)
        spin->m_cachedSizeHint = spinbox_baseBuildHint(spin, false);
    return spin->m_cachedSizeHint;
}

static XSize VXAbstractSpinBox_minimumSizeHintSlot(const XWidget* self)
{
    XAbstractSpinBox* spin = (XAbstractSpinBox*)self;
    if (!spin) { XSize out; XSize_init(&out, -1, -1); return out; }
    if (spin->m_cachedMinimumSizeHint.width < 0)
        spin->m_cachedMinimumSizeHint = spinbox_baseBuildHint(spin, true);
    return spin->m_cachedMinimumSizeHint;
}

/* ==================== 尺寸提示族共用预算 ==================== */

int XAbstractSpinBox_frameWidthFor(const XAbstractSpinBox* self)
{
    XStyle* st = NULL;
    if (!self) return 1;
#if XSTYLE_ON
    st = XWidget_style((const XWidget*)self);
    if (st) {
        XStyleOption opt;
        int fw;
        XStyleOption_init(&opt, XStyleCT_SpinBox);
        XRect_init(&opt.m_rect, 0, 0, 0, 0);
        opt.m_spinFrame = self->m_frame;
        fw = XStyle_pixelMetric_base(st, XStylePM_SpinBoxFrameWidth, &opt);
        return fw >= 0 ? fw : 1;
    }
#endif /* XSTYLE_ON */
    (void)st;
    return 1;
}

int XAbstractSpinBox_hintWidthFor(const XAbstractSpinBox* self,
                                  int probeWidth)
{
    XStyle* st;
    XLineEdit* edit;
    int fw;
    int hEff;
    int w;
    int i;
    if (!self) return probeWidth > 0 ? probeWidth : 0;
    if (probeWidth < 0) probeWidth = 0;
    fw = XAbstractSpinBox_frameWidthFor(self);
    /* 高度基线：编辑框提示高夹进 min/max 高度约束——列宽公式
       （bh=h/2−fw）吃的是**控件最终高度**，固定高控件（HSF 各页
       setFixedHeight(40)）必须按约束高预算，否则列宽少 4~6px、
       首位数字被步进列压掉（走查实锅）。 */
    edit = self->m_lineEdit;
    hEff = edit ? XWidget_sizeHint_base((XWidget*)edit).height : 14;
    if (hEff <= 0) hEff = 14;
    {
        XSize mn = XWidget_minimumSize((const XWidget*)self);
        XSize mx = XWidget_maximumSize((const XWidget*)self);
        if (mn.height > hEff) hEff = mn.height;
        if (mx.height < XWIDGET_MAX_SIZE && mx.height > 0 &&
            hEff > mx.height)
            hEff = mx.height;
    }
    if (self->m_buttonSymbols ==
        (uint8_t)XAbstractSpinBoxButtonSymbols_NoButtons)
        return probeWidth + 2 * fw;
#if XSTYLE_ON
    /* 不动点迭代：列宽取样式 subControlRect 实量（与绘制同一条
       xcs_spinBoxColumn 几何），w/4 上限使列随宽长——迭代 4 轮必收敛
       （列增长 ≤ Δw/4，几何级数收缩）。 */
    st = XWidget_style((const XWidget*)self);
    if (st) {
        w = probeWidth + 16 + 2 * fw; /* 起步：16px 最小列（同公式的下限）。 */
        for (i = 0; i < 4; ++i) {
            XStyleOption opt;
            XRect rUp;
            int colW;
            int nw;
            XStyleOption_init(&opt, XStyleCT_SpinBox);
            XRect_init(&opt.m_rect, 0, 0, w, hEff);
            opt.m_spinFrame = self->m_frame;
            opt.m_spinSymbols = self->m_buttonSymbols;
            rUp = XStyle_subControlRect_base(st, XStyleCC_SpinBox, &opt,
                                             XStyleSC_SpinBoxUp, NULL);
            colW = rUp.width;
            if (colW < 16) colW = 16;
            nw = probeWidth + colW + 2 * fw;
            if (nw == w) break;
            w = nw;
        }
        return w;
    }
#else
    (void)hEff;
#endif /* XSTYLE_ON */
    return probeWidth + 16 + 2 * fw;
}


























#endif /* XWIDGET_ON && XABSTRACTSPINBOX_ON && XLINEEDIT_ON */

#endif /* XGUI_ON */
