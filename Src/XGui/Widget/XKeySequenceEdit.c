/**
 * @file       XKeySequenceEdit.c
 * @brief      快捷键捕获控件实现（对标 Qt 6.8 QKeySequenceEdit 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XKeySequenceEdit.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XPainter.h"
#include "XVector.h"  /* finishingKeyCombinations 动态容器（对标 QList）。 */
#include "XGuiConfig.h"
#include "XPrintf.h" /* setKeySequence 超长截断告警（对标 Qt qWarning）。 */

#include "XAlgorithm.h"
#include "XWidget_Protected.h"

#if XWIDGET_ON && XKEYSEQUENCEEDIT_ON

/* ==================== 内部工具 ==================== */

/** @brief 将整个序列渲染为文本（多组以 ", " 分隔）。
 *  @details 渲染统一走 `XKeySequence_toString`（XKeySequence.h 的单一
 *           事实源，修饰位顺序 Meta → Ctrl → Alt → Shift → Num 与键名表
 *           逐条对齐 Qt 的 encodeString/keyName）；本类不再自带一份
 *           键名映射，避免 XShortcut 与本控件的文本口径漂移。 */
static void xks_toString(const XKeySequence* seq, char* out, size_t cap)
{
    if (out && cap > 0) out[0] = '\0';
    XKeySequence_toString(seq, XKeySequenceFormat_NativeText, out, cap);
}

static void xkse_emitChanged(XKeySequenceEdit* self)
{
    XKeySequence* seqPtr = &self->m_sequence;
    XVarList* args = XVarList_Create(
        XVar(XKeySequence*, seqPtr));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
            (size_t)XKeySequenceEdit_keySequenceChanged_signal, args,
            NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xkse_emitFinished(XKeySequenceEdit* self)
{
    XVarList* args = XVarList_create(0);
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self,
            (size_t)XKeySequenceEdit_editingFinished_signal, args,
            NULL, NULL, XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

/* ==================== 捕获态机（对标 Qt 6.8 录制语义） ==================== */

/** @brief 捕获空闲超时（毫秒）：捕获期间持续无输入达此时长自动结束
 *         捕获，防捕获态滞留形成永久键盘陷阱（本批猎获 ②）。 */
#define XKEYSEQUENCEEDIT_CAPTURE_IDLE_MS 5000

/** @brief 释放键收口定时器（毫秒）：对标 Qt keyReleaseEvent 的
 *         `d->releaseTimer = startTimer(1000)`（qkeysequenceedit.cpp:
 *         423-434）——释放已记录键后 1s 无后续输入即 finishEditing
 *         （P0-39 根修）。两个定时器职责分离：**1s=收口发射信号**（Qt
 *         「recording ends one second after the user releases the last
 *         key」），**5s=退出捕获**（防捕获态滞留的自造面扩展）。 */
#define XKEYSEQUENCEEDIT_RELEASE_MS 1000

/** @brief 启动/重启捕获空闲定时器（每次输入活动后调用）。 */
static void xkse_rearmIdleTimer(XKeySequenceEdit* edit)
{
    XObject* object = (XObject*)edit;
    if (edit->m_idleTimer != XTIMER_INVALID_ID)
        XObject_killTimer(object, edit->m_idleTimer);
    edit->m_idleTimer = XObject_startTimer(
        object, XKEYSEQUENCEEDIT_CAPTURE_IDLE_MS, XTimerType_CoarseTimer);
}

/** @brief 停止捕获空闲定时器。 */
static void xkse_disarmIdleTimer(XKeySequenceEdit* edit)
{
    if (edit->m_idleTimer == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)edit, edit->m_idleTimer);
    edit->m_idleTimer = XTIMER_INVALID_ID;
}

/** @brief 启动/重启释放键收口定时器（对标 keyReleaseEvent 的
 *         startTimer(1000)；重复释放同一键时以最新时刻重排）。 */
static void xkse_rearmReleaseTimer(XKeySequenceEdit* edit)
{
    XObject* object = (XObject*)edit;
    if (edit->m_releaseTimer != XTIMER_INVALID_ID)
        XObject_killTimer(object, edit->m_releaseTimer);
    edit->m_releaseTimer = XObject_startTimer(
        object, XKEYSEQUENCEEDIT_RELEASE_MS, XTimerType_CoarseTimer);
}

/** @brief 停止释放键收口定时器。 */
static void xkse_disarmReleaseTimer(XKeySequenceEdit* edit)
{
    if (edit->m_releaseTimer == XTIMER_INVALID_ID) return;
    XObject_killTimer((XObject*)edit, edit->m_releaseTimer);
    edit->m_releaseTimer = XTIMER_INVALID_ID;
}

/** @brief 对标 Qt resetState（qkeysequenceedit.cpp:69-80）：注销释放键
 *         收口定时器并复位 prevKey（-1=尚无按键）——finishEditing 的
 *         前置步骤；此后下一颗键按「prevKey==-1 ⇒ 先 clear 再录」处理。 */
static void xkse_resetState(XKeySequenceEdit* edit)
{
    xkse_disarmReleaseTimer(edit);
    edit->m_prevKey = -1;
}

/** @brief 进入捕获态（对标 Qt：recording 在控件获得焦点时发起）。
 *  @note  幂等：已在捕获中则仅刷新空闲计时。 */
static void xkse_startCapture(XKeySequenceEdit* edit)
{
    edit->m_capturing = true;
    xkse_rearmIdleTimer(edit);
    XWidget_update((XWidget*)edit);
}

/** @brief 退出捕获态（Esc/失焦/空闲超时共用路径）。此后控件不再吞
 *         键：Tab 交窗口级走链、其余键沿父链上抛（XWidget.c:2791）。 */
static void xkse_stopCapture(XKeySequenceEdit* edit)
{
    if (!edit->m_capturing && edit->m_idleTimer == XTIMER_INVALID_ID)
        return;
    edit->m_capturing = false;
    xkse_disarmIdleTimer(edit);
    XWidget_update((XWidget*)edit);
}

/** @brief 结束编辑（对标 Qt finishEditing）：`resetState(); emit
 *         keySequenceChanged(keySequence); emit editingFinished();`
 *         （qkeysequenceedit.cpp:76-83）。
 * @details    两个信号**成对发射**：Qt 在结束帧无条件先发
 *             keySequenceChanged（最终序列）再发 editingFinished；
 *             本机 Qt 6.8 探针：录制 Ctrl+A 后失焦 → changed+1、
 *             finished+1。旧实现只发 editingFinished，漏了收尾的
 *             keySequenceChanged（gaps 209）。捕获态保持——对标 Qt
 *             录制期可反复 finish；真正退出捕获由 Esc/失焦/空闲超时承担。 */
static void xkse_finishEditing(XKeySequenceEdit* edit)
{
    if (!edit) return;
    /* 对标 qkeysequenceedit.cpp:81-89 finishEditing：
     * `resetState(); emit keySequenceChanged(keySequence);
     *   emit editingFinished();` ——先复位录制态（注销释放键定时器、
     * prevKey=-1，P0-39），再成对发射两信号（P0-40 口径）。 */
    xkse_resetState(edit);
    if (edit->m_sequence.count > 0)
        edit->m_oldSequence = edit->m_sequence;
    xkse_emitChanged(edit);
    xkse_emitFinished(edit);
}

/* ==================== 事件处理 ==================== */

/** @brief 左键按下：点击聚焦后进入按键捕获（对标 QKeySequenceEdit 的
 *         Qt::StrongFocus 点击聚焦语义——Qt 中点击控件即获焦点并开始
 *         捕获；XGui 的点击聚焦由控件 mousePress 自请焦点（XLineEdit
 *         同款模式），此前未重载 MousePressEvent 且默认 NoFocus，点击
 *         不聚焦、Ctrl+O 等组合永不被捕获（night #31）。 */
static void VXKeySequenceEdit_mousePressEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) return;
    if (XMouseEvent_button((XMouseEvent*)event) ==
        XMouseButton_LeftButton) {
        /* 清除按钮命中（P3-35）：点击「×」清空序列后照常聚焦进捕获
         * （Qt 的清除图标在内嵌行编辑里，点击即 textChanged(empty) →
         * clear() 且焦点仍在控件上；命中矩形由 paintEvent 记账，
         * XLineEdit.c:970-982 同款判定）。 */
        if (edit->m_clearButton && edit->m_clearButtonRect.width > 0) {
            XPoint pos = XMouseEvent_position((XMouseEvent*)event);
            const XRect* br = &edit->m_clearButtonRect;
            if (pos.x >= br->x && pos.x < br->x + br->width &&
                pos.y >= br->y && pos.y < br->y + br->height) {
                XKeySequenceEdit_clear(edit);
                XWidget_setFocus_2(self, XFocusReason_Mouse);
                XWidget_update(self);
                XEvent_accept(event);
                return;
            }
        }
        XWidget_setFocus_2(self, XFocusReason_Mouse);
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    XEvent_ignore(event);
}

/** @brief 获得焦点：发起捕获（对标 Qt 文档 "The recording is initiated
 *         when the widget receives the focus"；night #31 的点击聚焦修复
 *         使点击进入同时启动捕获，捕获指示随即可见）。 */
static void VXKeySequenceEdit_focusInEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_FOCUS_IN) return;
    xkse_startCapture(edit);
    XClass_Parent(XWidget, EXWidget_FocusInEvent,
                  void (*)(XWidget*, XEvent*)) (self, event);
}

/** @brief 失去焦点：结束捕获并收口编辑（对标 Qt 6.8 focusOutEvent→
 *         finishEditing，弹窗焦点豁免——Qt PopupFocusReason 同口径）；
 *         此后按键不再被吞，Tab 恢复走链。 */
static void VXKeySequenceEdit_focusOutEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_FOCUS_OUT) return;
    if (((XFocusEvent*)event)->m_reason != XFocusReason_Popup) {
        xkse_finishEditing(edit);
        xkse_stopCapture(edit);
    }
    XClass_Parent(XWidget, EXWidget_FocusOutEvent,
                  void (*)(XWidget*, XEvent*)) (self, event);
}

/** @brief 定时器：两个槽位职责分离（P0-39 纪律）——
 *  ① releaseTimer（1s）：释放已记录键后无后续输入 ⇒ finishEditing +
 *     stopCapture（对标 qkeysequenceedit.cpp:437-445 timerEvent 的
 *     releaseTimer 分支：`d->finishEditing(); return;`）；
 *  ② idleTimer（5s）：捕获空闲超时 ⇒ 只退捕获、不发信号（自造面
 *     防键盘陷阱扩展）。 */
static void VXKeySequenceEdit_timerEvent(XObject* object, XTimerEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)object;
    if (!edit || !event) return;
    if (event->timerId == edit->m_releaseTimer) {
        /* 先注销再清 id（同 idleTimer 范式），随后收口并退出捕获。 */
        xkse_disarmReleaseTimer(edit);
        xkse_finishEditing(edit);
        xkse_stopCapture(edit);
        return;
    }
    if (event->timerId == edit->m_idleTimer) {
        /* 先注销再清 id（对标 XStatusBar 范式：周期定时器不会到期自清，
         * 顺序颠倒会使 killTimer 永不执行、定时器按周期持续投递）。 */
        XObject_killTimer(object, edit->m_idleTimer);
        edit->m_idleTimer = XTIMER_INVALID_ID;
        xkse_stopCapture(edit);
    }
}

/** @brief 释放已记录键（P0-39 根修，对标 qkeysequenceedit.cpp:423-434
 *         keyReleaseEvent）：`if (d->prevKey == e->key()) { if (d->keyNum
 *         < d->maximumSequenceLength) d->releaseTimer = startTimer(1000);
 *         else d->finishEditing(); }` ——录制「Ctrl+S」后不点别处、不失焦
 *         也在松键 1s 后收口（旧实现只在 Return/结束键/失焦/5s 空闲
 *         收口，且 5s 空闲只退捕获不发信号 ⇒ 永不收口）。
 *  @note  释放驱动的 finish 同步退出捕获：与 1s 定时器到期分支同口径
 *         （Qt 文档「recording ends one second after the user releases
 *         the last key」——录制会话随释放结束）。 */
static void VXKeySequenceEdit_keyReleaseEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    XKeyEvent* ke;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_RELEASE) return;
    /* 与 keyPressEvent 的捕获态门控同口径：非捕获态不消费按键。 */
    if (!edit->m_capturing) {
        XEvent_ignore(event);
        return;
    }
    ke = (XKeyEvent*)event;
    if (edit->m_prevKey == ke->m_key) {
        if (edit->m_sequence.count >= (int)edit->m_maxLength) {
            /* 序列已达 maximumSequenceLength：不再起定时器，立即收口
             * （Qt 的 else 分支 finishEditing()）。 */
            xkse_finishEditing(edit);
            xkse_stopCapture(edit);
        } else {
            xkse_rearmReleaseTimer(edit);
        }
    }
    XEvent_accept(event);
}

static void VXKeySequenceEdit_keyPressEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    XKeyEvent* ke;
    XKeyboardModifiers mods;
    int key;
    if (!edit || !event ||
        XEvent_type(event) != XEVENT_TYPE_KEY_PRESS) return;
    /* 捕获态门控（本批猎获 ② 根修）：非捕获态不消费任何按键——Tab 交
     * 窗口级 focusNextPrevChild 走链（XWidget.c:2791），其余键沿父链
     * 上抛；对标 Qt 6.8「录制发起于获得焦点」，未聚焦/已退出捕获的
     * 控件不再吞键，杜绝捕获态滞留陷阱。 */
    if (!edit->m_capturing) {
        XEvent_ignore(event);
        return;
    }
    ke = (XKeyEvent*)event;
    key = ke->m_key;
    mods = ke->m_modifiers &
           (XKeyboardModifier_ControlModifier |
            XKeyboardModifier_ShiftModifier |
            XKeyboardModifier_AltModifier |
            XKeyboardModifier_MetaModifier);
    /* 对标 Qt qkeysequenceedit.cpp:328 keyPressEvent：纯修饰键按下只
     * 累积状态、不产生分组——按 XKey_* 键码（0x01000020..23）识别。
     * night #31 根修：旧码误比 XKeyboardModifier_* 位掩码（0x01..0x08，
     * 是 modifiers 属性的取值），键码永远不等于它，修饰键按下遂落入
     * 下方记录分支被记成 keyName()=="?" 的多余分组（「?, Ctrl+o」）。 */
    if (key == (int)XKey_Control ||
        key == (int)XKey_Shift ||
        key == (int)XKey_Meta ||
        key == (int)XKey_Alt ||
        key == (int)XKey_None /* 与 Qt::Key_unknown 口径同：未知键不记录。 */) {
        xkse_rearmIdleTimer(edit);
        XEvent_accept(event);
        return;
    }
    /* 对标 Qt 6.8：结束键组合（默认 Tab/Backtab）结束编辑并发射
     * editingFinished()；捕获态保持（聚焦期间可反复 finish，退出捕获
     * 走 Esc/失焦/空闲超时——见 xkse_finishEditing）。 */
    {
        int64_t fi;
        int64_t fn = edit->m_finishing
                         ? (int64_t)XVector_size_base(
                               (const XContainer*)edit->m_finishing)
                         : 0;
        for (fi = 0; fi < fn; ++fi) {
            const XKeyCombination* combo =
                (const XKeyCombination*)XVector_at_base(edit->m_finishing, fi);
            if (combo && combo->key == key && combo->modifiers == mods) {
                xkse_finishEditing(edit);
                xkse_rearmIdleTimer(edit);
                XEvent_accept(event);
                return;
            }
        }
    }
    /* [项目有意偏差 2026-11-21 复核订正] Return/Enter 作为「确认键」收口
     * （成对发射 keySequenceChanged + editingFinished，捕获态保持，可继续
     * 补录）。Qt 6.8 **没有** Return/Enter 分支：结束键组只有 Tab/Backtab
     * （qkeysequenceedit.cpp:32 `finishingKeyCombinations = {Qt::Key_Tab,
     * Qt::Key_Backtab}`；keyPressEvent 仅命中该集合才 finishEditing，
     * :311-317；全文件 grep 'Return|Enter' 零命中）——Qt 把 Return 当普通键
     * **录进序列**（本机 Qt 6.8 探针：按 A 后按 Return ⇒ keySequence=
     * "A, Return"、keySequenceChanged=0、editingFinished=0；再按 Tab 才
     * 收口 changed+1/finished+1）。此前本处注释写「对标 Qt：Return/Enter
     * 确认序列」是**错误引用**（Qt 无此分支），已按同文件 Esc 分支
     * （:377-384）的偏差写法订正；本扩展的权威锁见
     * Test/QtAlign/XKeySequenceEditAlignTest.c:18-19/254-265（Return 确认
     * → finished+1 且 changed+1）。与结束键组合同属「收口键」，置于 prevKey
     * 记账之前——确认不触发「先 clear 再录」。 */
    if (key == (int)XKey_Return || key == (int)XKey_Enter) {
        xkse_finishEditing(edit);
        xkse_rearmIdleTimer(edit);
        XEvent_accept(event);
        return;
    }
    /* 对标 Qt qkeysequenceedit.cpp:298-301：prevKey == -1（上次收口后
     * 尚无按键）⇒ 先 clear 再录——finish 后下一颗键先清旧序列，避免
     * 「Ctrl+A, Ctrl+B」式跨会话追加。X 的组合=单事件模型（键码与修饰
     * 位同帧携带，qkeysequenceedit.cpp:314-322 的两段式修饰键按压在
     * 本库不单独成组），故 prevKey 对每颗**非修饰键**记账；纯修饰键
     * 按压仍走上方早退分支（不记账、不清序列），释放匹配判定由
     * keyReleaseEvent 按 prevKey 识别（P0-39）。 */
    if (edit->m_prevKey == -1)
        XKeySequenceEdit_clear(edit);
    edit->m_prevKey = key;
    /* 对标 Qt：Esc 清空并结束捕获（不录 Esc）——任务要求的反陷阱
     * 最低保障：Esc 后按键即刻恢复走链/上抛。
     * [项目有意偏差 2026-11-11] Qt 6.8 的 keyPressEvent 没有 Escape 分支
     * （qkeysequenceedit.cpp:311-380 全函数无特判；本机探针按 Ctrl+A、
     * Return、Esc 后序列累积为 "Ctrl+A, Return, Esc"）——Esc 会被当普通
     * 键录入。本库保留「Esc = 清空 + 退出捕获」的反键盘陷阱扩展（捕获
     * 期间控件吞键，无此出口会形成永久键盘陷阱），见 XKeySequenceEdit.h
     * 的捕获态机说明与 Test/QtAlign/XKeySequenceEditAlignTest.c。 */
    if (key == (int)XKey_Escape && mods == XKeyboardModifier_NoModifier) {
        /* 会话终止收尾：注销释放键定时器并复位 prevKey（与
         * xkse_finishEditing 同款复位，防止 Esc 释放再触发一次空收口）。 */
        xkse_resetState(edit);
        XKeySequenceEdit_clear(edit);
        xkse_stopCapture(edit);
        XEvent_accept(event);
        return;
    }
    /* 对标 Qt：Backspace 删除最后一组。 */
    if (key == (int)XKey_Backspace && mods == XKeyboardModifier_NoModifier) {
        if (edit->m_sequence.count > 0) {
            --edit->m_sequence.count;
            /* P0-40：录制期（含 Backspace 删组）不再发射
             * keySequenceChanged——只改内部序列并重绘（Qt 录制路径只
             * 刷新内嵌行编辑文本，qkeysequenceedit.cpp:303-380 无 emit）。 */
            XWidget_update(self);
        }
        xkse_rearmIdleTimer(edit);
        XEvent_accept(event);
        return;
    }
    /* 记录组合：修饰键 + 非修饰键。 */
    if (edit->m_sequence.count < edit->m_maxLength) {
        int idx = edit->m_sequence.count;
        edit->m_sequence.combos[idx].modifiers = mods;
        edit->m_sequence.combos[idx].key = key;
        ++edit->m_sequence.count;
        /* P0-40：录制期不发射 keySequenceChanged；展示文本由 paintEvent
         * 直接读 m_sequence，无需信号驱动。 */
        XWidget_update(self);
    }
    xkse_rearmIdleTimer(edit);
    XEvent_accept(event);
}

static void VXKeySequenceEdit_paintEvent(XWidget* self, XEvent* event)
{
    XKeySequenceEdit* edit = (XKeySequenceEdit*)self;
    XPainter painter;
    XImage* image;
    XPoint offset;
    XRect frame;
    char display[256];
    uint32_t textCol;
    uint32_t focusCol;
    uint32_t midCol;
    int w;
    int h;
    if (!edit || !event) return;
    w = XWidget_width(self);
    h = XWidget_height(self);
    image = XWidget_paintImage(self);
    if (!image) return;
    XPainter_init(&painter, NULL);
    if (!XPainter_begin_image(&painter, image)) {
        XPainter_deinit(&painter);
        return;
    }
    offset = XWidget_paintOffset(self);
    if (offset.x != 0 || offset.y != 0)
        XPainter_translate(&painter, (float)offset.x, (float)offset.y);
#if XPALETTE_ON
    {
        XPalette palette = XWidget_palette(self);
        XColor c = XPalette_color(&palette, XPaletteColorGroup_Current,
                                  XPaletteColorRole_WindowText);
        textCol = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Highlight);
        focusCol = XColor_rgba(&c);
        c = XPalette_color(&palette, XPaletteColorGroup_Current,
                           XPaletteColorRole_Mid);
        midCol = XColor_rgba(&c);
    }
#else
    textCol = 0xFF000000u;
    focusCol = 0xFF3080D8u;
    midCol = 0xFF808080u;
#endif /* XPALETTE_ON */
    /* 边框（对标 QLineEdit 样式）。 */
    XRect_init(&frame, 0, 0, w, h);
    XPainter_fillRect(&painter, &frame, 0xFFFFFFFFu);
    {
        XRect top; XRect bottom; XRect left; XRect right;
        XRect_init(&top, 0, 0, w, 1);
        XRect_init(&bottom, 0, h - 1, w, 1);
        XRect_init(&left, 0, 0, 1, h);
        XRect_init(&right, w - 1, 0, 1, h);
        XPainter_fillRect(&painter, &top, 0xFF808080u);
        XPainter_fillRect(&painter, &bottom, 0xFF808080u);
        XPainter_fillRect(&painter, &left, 0xFF808080u);
        XPainter_fillRect(&painter, &right, 0xFF808080u);
    }
    xks_toString(&edit->m_sequence, display, sizeof(display));
    /* 焦点/捕获指示（对标 QKeySequenceEdit 聚焦态与 Qt 虚线焦点框，
     * 本批猎获 ①）：聚焦即画虚线焦点框——捕获中用高亮色（点击进入
     * 捕获指示即刻可见），非捕获聚焦态用灰色（空态聚焦不再零指示）；
     * 捕获中且序列为空时另绘 "Press shortcut" 占位提示（对标 Qt
     * QKeySequenceEdit 的 placeholderText 默认文案）。 */
    if (XWidget_hasFocus(self)) {
        XRect focusRect;
        XRect_init(&focusRect, 2, 2, w - 4, h - 4);
        XPainter_setPen(&painter,
                        edit->m_capturing ? focusCol : 0xFF606060u);
        XPainter_setPenStyle(&painter, XPainterPenStyle_DashLine);
        XPainter_drawRect(&painter, &focusRect);
    }
    if (edit->m_capturing && display[0] == '\0') {
        XFont hintFont = XWidget_font(self);
        XPainter_setFont(&painter, &hintFont);
        XPainter_drawText(&painter, 6, h / 2 + 5, "Press shortcut",
                          0xFF909090u);
        XClassDeinit(&hintFont);
    }
    /* 清除按钮（P3-35，对标 QKeySequenceEdit::setClearButtonEnabled：
     * Qt 把开关委托给内嵌行编辑的清除图标——序列非空才显示；此处按
     * XLineEdit 同款简笔「×」在右端绘制并记命中矩形，点击命中由
     * mousePressEvent 处理 → XKeySequenceEdit_clear）。 */
    edit->m_clearButtonRect.x = 0;
    edit->m_clearButtonRect.y = 0;
    edit->m_clearButtonRect.width = 0;
    edit->m_clearButtonRect.height = 0;
    if (edit->m_clearButton && edit->m_sequence.count > 0) {
        XRect* br = &edit->m_clearButtonRect;
        br->width = 16;
        br->height = 14;
        br->x = w - 4 - br->width;
        br->y = (h - br->height) / 2;
        XPainter_setPen(&painter, midCol);
        XPainter_drawLine(&painter, br->x + 3, br->y + 3,
                          br->x + br->width - 4, br->y + br->height - 4);
        XPainter_drawLine(&painter, br->x + br->width - 4, br->y + 3,
                          br->x + 3, br->y + br->height - 4);
    }
    if (display[0] != '\0') {
        XFont font = XWidget_font(self);
        XPainter_setFont(&painter, &font);
        if (edit->m_clearButtonRect.width > 0) {
            /* 序列文本与清除按钮不重叠（XLineEdit 的文本裁剪同款）。 */
            XRect textClip;
            XRect_init(&textClip, 0, 0, edit->m_clearButtonRect.x, h);
            XPainter_save(&painter);
            XPainter_setClipRect(&painter, &textClip,
                                 XPainterClipOperation_IntersectClip);
            XPainter_drawText(&painter, 6, h / 2 + 5, display, textCol);
            XPainter_restore(&painter);
        } else {
            XPainter_drawText(&painter, 6, h / 2 + 5, display, textCol);
        }
        XClassDeinit(&font);
    }
    XPainter_deinit(&painter);
}

/* ==================== 生命周期与虚表 ==================== */

/** @brief 析构：注销捕获空闲/释放键收口两个定时器，防止对象释放后
 *         定时器悬空派发。 */
static void VXKeySequenceEdit_deinit(XKeySequenceEdit* self)
{
    if (!self) return;
    xkse_disarmIdleTimer(self);
    xkse_disarmReleaseTimer(self);
    if (self->m_finishing) {
        XClassDelete((XClass*)self->m_finishing);
        self->m_finishing = NULL;
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

XVtable* XKeySequenceEdit_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XKeySequenceEdit)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyPressEvent, VXKeySequenceEdit_keyPressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_KeyReleaseEvent, VXKeySequenceEdit_keyReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent, VXKeySequenceEdit_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent, VXKeySequenceEdit_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusInEvent, VXKeySequenceEdit_focusInEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_FocusOutEvent, VXKeySequenceEdit_focusOutEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXKeySequenceEdit_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXKeySequenceEdit_deinit);
    return XVTABLE_DEFAULT;
}

void XKeySequenceEdit_init(XKeySequenceEdit* self, XWidget* parent,
                           XWidgetFlags flags)
{
    XSize hint;
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XKeySequenceEdit);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_maxLength = XKEYSEQUENCEEDIT_MAX_LENGTH;
    self->m_clearButton = false;
    self->m_capturing = false;
    self->m_idleTimer = XTIMER_INVALID_ID;
    /* 释放键收口定时器（对标 Qt releaseTimer=0 未启动）与 prevKey（对标
     * QKeySequenceEditPrivate::init 的 prevKey = -1）。 */
    self->m_releaseTimer = XTIMER_INVALID_ID;
    self->m_prevKey = -1;
    XMemset(&self->m_clearButtonRect, 0, sizeof(self->m_clearButtonRect));
    /* 对标 Qt 6.8：默认结束键组合 {Qt::Key_Tab, Qt::Key_Backtab}。
     * [Qt6.8 对齐 2026-11-22] 动态容器承载（对标 QList，无条数上限）。 */
    self->m_finishing = XVector_Create(XKeyCombination);
    if (self->m_finishing) {
        XKeyCombination combo;
        XMemset(&combo, 0, sizeof(combo));
        combo.modifiers = XKeyboardModifier_NoModifier;
        combo.key = (int)XKey_Tab;
        XVector_push_back_1_base(self->m_finishing, &combo);
        combo.key = (int)XKey_Backtab;
        XVector_push_back_1_base(self->m_finishing, &combo);
    }
    /* 对标 QKeySequenceEditPrivate::init 的 setFocusPolicy(Qt::StrongFocus)：
     * 可经 Tab 与点击取得焦点（night #31：默认 NoFocus 使点击/Tab 均
     * 无法聚焦，捕获功能整体不可用）。 */
    XWidget_setFocusPolicy((XWidget*)self, XWidgetFocusPolicy_StrongFocus);
    XWidget_resize(self, 120, 26);
    hint.width = 120;
    hint.height = 26;
    XWidget_setSizeHint((XWidget*)self, &hint);
    /* [minimumSizeHint 补齐 2026-10-27 框架对齐] Qt 同类控件的
     * minimumSizeHint 不低于其 sizeHint（对标 Qt 6.8.3 各控件
     * minimumSizeHint 实现）：补齐后布局竖排收缩有真实下界，
     * 此前 min=0 控件可被压塌至不可见。 */
    XWidget_setMinimumSizeHint((XWidget*)self, &hint);
}

XKeySequenceEdit* XKeySequenceEdit_create_ex(XMemoryType memory, XWidget* parent, XWidgetFlags flags)
{
    XKeySequenceEdit* self =
        (XKeySequenceEdit*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XKeySequenceEdit_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

XKeySequenceEdit* XKeySequenceEdit_create_2_ex(XMemoryType memory,
                                               const XKeySequence* sequence,
                                               XWidget* parent,
                                               XWidgetFlags flags)
{
    XKeySequenceEdit* self = XKeySequenceEdit_create_ex(memory, parent, flags);
    if (!self) return NULL;
    /* 对标 qkeysequenceedit.cpp:111-115
       `QKeySequenceEdit(const QKeySequence &keySequence, QWidget *parent)
        : QKeySequenceEdit(parent) { setKeySequence(keySequence); }`
       ——先构造再走 setter（截断/早退/信号语义与 setter 完全一致）。 */
    if (sequence)
        XKeySequenceEdit_setKeySequence(self, sequence);
    return self;
}

/* ==================== 公共 API ==================== */

const XKeySequence* XKeySequenceEdit_keySequence(const XKeySequenceEdit* self)
{
    return self ? &self->m_sequence : NULL;
}

void XKeySequenceEdit_setKeySequence(XKeySequenceEdit* self,
                                     const XKeySequence* sequence)
{
    int desired;
    int keyNum;
    if (!self || !sequence) return;
    /* 对标 qkeysequenceedit.cpp:238 `d->resetState();`：程序化设值先复位
     * 录制态（注销释放键收口定时器、prevKey=-1 ⇒ 此后下一颗键按
     * 「先 clear 再录」处理）；复位不发射信号。 */
    xkse_resetState(self);
    desired = sequence->count > 0 ? sequence->count : 0;
    /* 对标 qkeysequenceedit.cpp:241 setKeySequence：相同序列早退（不
     * 发射 keySequenceChanged，resetState 亦不扰动捕获态）。 */
    if (self->m_sequence.count == desired &&
        XMemcmp(self->m_sequence.combos, sequence->combos,
                sizeof(XKeyCombination) * (size_t)desired) == 0)
        return;
    /* 对标 qkeysequenceedit.cpp:243-247：超出 maximumSequenceLength 时
     * 告警并截断到上限（keyNum = min(desiredCount, max)）。 */
    keyNum = desired > self->m_maxLength ? self->m_maxLength : desired;
    if (desired > self->m_maxLength) {
        XPrintf("QKeySequenceEdit: setting a key sequence of length %d "
                "when maximumSequenceLength is %d, truncating.\n",
                desired, (int)self->m_maxLength);
    }
    self->m_sequence = *sequence;
    self->m_sequence.count = keyNum;
    xkse_emitChanged(self);
    XWidget_update((XWidget*)self);
}

void XKeySequenceEdit_clear(XKeySequenceEdit* self)
{
    if (!self) return;
    /* 对标 Qt clear() = setKeySequence(空)（qkeysequenceedit.cpp:275-278）
     * ⇒ 含 resetState（注销释放键收口定时器、prevKey 复位）；清除按钮
     * 点击（P3-35）与 Esc 路径同款收口。复位不发射信号。 */
    xkse_resetState(self);
    if (self->m_sequence.count == 0) return;
    XMemset(&self->m_sequence, 0, sizeof(XKeySequence));
    xkse_emitChanged(self);
    XWidget_update((XWidget*)self);
}

int XKeySequenceEdit_maximumSequenceLength(const XKeySequenceEdit* self)
{
    return self ? self->m_maxLength : 0;
}

void XKeySequenceEdit_setMaximumSequenceLength(XKeySequenceEdit* self, int count)
{
    if (!self || count < 1 || count > XKEYSEQUENCEEDIT_MAX_LENGTH) return;
    self->m_maxLength = count;
    /* 对标 qkeysequenceedit.cpp:198-206 setMaximumSequenceLength：已捕获
     * 序列超出新上限时截断到 count 并清零被丢弃的分组（d->keyNum = count
     * + key[i] 复位）；Qt 的 rebuildKeySequence 仅重建序列值不发射信号
     * （qkeysequenceedit_p.h:39-41），本实现同口径不发射。不收缩则
     * m_sequence.count 恒 >= 新上限，后续按键的 count < maxLength 判定
     * 恒假、捕获永久封死。 */
    if (self->m_sequence.count > count) {
        int i;
        for (i = count; i < self->m_sequence.count; ++i) {
            self->m_sequence.combos[i].modifiers = XKeyboardModifier_NoModifier;
            self->m_sequence.combos[i].key = 0;
        }
        self->m_sequence.count = count;
        XWidget_update((XWidget*)self);
    }
}

bool XKeySequenceEdit_isClearButtonEnabled(const XKeySequenceEdit* self)
{
    return self ? self->m_clearButton : false;
}

void XKeySequenceEdit_setClearButtonEnabled(XKeySequenceEdit* self, bool enable)
{
    if (!self) return;
    self->m_clearButton = enable;
    XWidget_update((XWidget*)self);
}

/* ============ 捕获态控制（自造面：Qt 6.8 无任何 capturing 公开 API；
   startCapturing/isCapturing 保留供捕获态机重武装/查询，stop/cancel
   两个零消费者自造口已随冗余面清理移除） ============ */

void XKeySequenceEdit_startCapturing(XKeySequenceEdit* self)
{
    if (!self) return;
    xkse_startCapture(self);
}

bool XKeySequenceEdit_isCapturing(const XKeySequenceEdit* self)
{
    return self ? self->m_capturing : false;
}

/* ============ 结束键组合（对标 Qt 6.8 finishingKeyCombinations） ============ */

int XKeySequenceEdit_finishingKeyCombinationCount(
    const XKeySequenceEdit* self)
{
    if (!self || !self->m_finishing) return 0;
    return (int)XVector_size_base((const XContainer*)self->m_finishing);
}

const XKeyCombination* XKeySequenceEdit_finishingKeyCombinations(
    const XKeySequenceEdit* self)
{
    if (!self || !self->m_finishing) return NULL;
    if (XVector_size_base((const XContainer*)self->m_finishing) == 0)
        return NULL;
    return (const XKeyCombination*)XVector_constData(self->m_finishing);
}

void XKeySequenceEdit_setFinishingKeyCombinations(
    XKeySequenceEdit* self, const XKeyCombination* combos, int count)
{
    int i;
    if (!self) return;
    if (!self->m_finishing) {
        self->m_finishing = XVector_Create(XKeyCombination);
        if (!self->m_finishing) return;
    }
    /* 对标 qkeysequenceedit.cpp:220-225：`d->finishingKeyCombinations =
     * finishingKeyCombinations;` —— 整体替换、**无条数上限**（旧实现
     * 在 8 条处静默截断，已修）。 */
    XVector_clear_base((XContainer*)self->m_finishing);
    if (!combos || count <= 0) return;
    for (i = 0; i < count; ++i)
        XVector_push_back_1_base(self->m_finishing, (void*)&combos[i]);
}

/* ==================== 信号 ==================== */

void* XKeySequenceEdit_keySequenceChanged_signal(XKeySequenceEdit* self,
                                                 const XKeySequence* sequence)
{
    (void)self; (void)sequence;
    return (void*)(size_t)XKeySequenceEdit_keySequenceChanged_signal;
}

void* XKeySequenceEdit_editingFinished_signal(XKeySequenceEdit* self)
{
    (void)self;
    return (void*)(size_t)XKeySequenceEdit_editingFinished_signal;
}




#endif /* XWIDGET_ON && XKEYSEQUENCEEDIT_ON */

#endif /* XGUI_ON */
