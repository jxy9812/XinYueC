/**
 * @file       XLineEditAlignTest.c
 * @brief      XLineEdit 与 Qt 6.8 QLineEdit 的对齐契约测试。
 * @details    覆盖本轮对齐项与既有契约：
 *             - 构造默认值（qlineedit_p.h:125 的 alignment=0x81/帧/回显/
 *               只读/modified/撤销可用性/选区哨兵；maxLength 缺省 32767；
 *               acceptDrops true）；
 *             - setText/insert 的信号分流（程序化 setText 只发 textChanged，
 *               insert 视为用户编辑发 textEdited+textChanged；
 *               对照 qwidgetlinecontrol.cpp finishChange 的 edited 形参）；
 *             - maxLength：setText 截断、满长插入整体拒绝并发
 *               inputRejected、setMaxLength(0) 清空文本并禁止输入、负值
 *               原样保存并直通控制器（qlineedit.cpp:347-380；本机探针）；
 *               负值下插入整串落盘并补发 inputRejected（含空串插入，
 *               qwidgetlinecontrol.cpp:822-861 + qstring.h:369-373）；
 *               有掩码时 setMaxLength 整次忽略（qwidgetlinecontrol_p.h:
 *               259-261；maskOverridesMaxLength 用例）；
 *             - **控制器层负 maxLength 的输入路径**（本轮补齐）：
 *               XLineControl.negativeMaxLengthInputPath——负值不截断、插入
 *               整串落盘并补发 inputRejected（qwidgetlinecontrol_p.h:259-265
 *               与 qwidgetlinecontrol.cpp:836-851；本机探针逐值对齐）；
 *             - 程序化 setText 置 edited（QLineEditPrivate::setText）⇒ 失焦发
 *               editingFinished（本机探针 1 次）；**同值 setText 也清撤销史
 *               并把光标移到末尾**（2026-11-23 C3 对齐 Qt；HSF 周期回填
 *               改在调用点守卫）；
 *             - 拖放：acceptDrops + dragEnter/Move/Leave/drop 覆写（落点插入、
 *               只读拒绝）；
 *             - 密码掩码字形取 SH_LineEdit_PasswordCharacter（探针 U+25CF）；
 *             - 选区族 setSelection/hasSelectedText/selectedText/
 *               selectionStart/End/Length/deselect/selectAll；
 *             - 撤销/重做与 setText 清史；
 *             - **回显模式切换不动光标与选区**（qwidgetlinecontrol_p.h:243-256
 *               只取消密码定时器/复位 passwordEchoEditing/刷新显示文本；
 *               本机 Qt 6.8 探针：cursor 2、选区 [1,3) 切 Password 后
 *               cursor 仍 2、hasSelectedText 仍 1）；
 *             - 只读只拦键盘/IME，不拦程序化 insert（qlineedit.cpp:1279-1284
 *               直通控制器；Qt 6.8 探针 readOnly 下 insert 仍生效）；
 *             - XLineEdit_initStyleOption（qlineedit.cpp:73-92：rect 取
 *               contentsRect、State_Sunken、只读补 State_ReadOnly）；
 *             - 补全器挂接（setCompleter 即 completer->setWidget(this)）；
 *             - **光标移动风格（CursorMoveStyle）真正生效（2026-11-26）**：
 *               方向键步进按 Qt 公式
 *               `visual ? ±1 : (layoutDirection()==LTR ? ±1 : ∓1)`
 *               （qwidgetlinecontrol.cpp:1690/:1759-1780）⇒ RTL 布局下
 *               Logical 的 Right 原地、Visual 的 Right 前进 1；Shift 变体
 *               同向。Ctrl 词移按 :1782-1805 只看布局方向、不看 visual
 *               （RTL 下 Ctrl+Right=词后退、Ctrl+Left=词前进）。LTR 文本
 *               两风格同值（不回归）。
 *             - 父子析构（父析构带走子控件，泄漏门由运行器判定）。
 * @author     XinYueC 团队
 */
#include "xq_align.h"

#include "XLineEdit.h"
#include "XLineControl.h"
#include "XCompleter.h"
#include "XAbstractItemModel.h"
#include "XObject.h"
#include "XClass.h"
#include "XWidget.h"
#include "XWidget_Protected.h" /* XWidget_keyPressEvent_base（按键虚分派入口） */
#include "XEvent.h"            /* XKeyEvent_init / XKey_Right（方向键回归锁） */
#include "XMemory.h"
#include "XVarList.h"
#include "XWindowEvent.h"
#include "XCoreApplication.h"
#include "XVariant.h"
#include "XString.h"
#include "XAction.h"           /* addAction 图标通道：iconPath/iconText/trigger。 */
#include "XImage.h"            /* 造 XPM 测试图标 + XWidget_grab 像素比对。 */
#include "XImageCache.h"       /* 图标分支走缓存漏斗的计数证据。 */

#include <stdio.h>
#include <string.h>

#if XWIDGET_ON && XLINEEDIT_ON

/* ==================== 信号计数槽 ==================== */

static int s_changed;  /**< textChanged 次数。 */
static int s_edited;   /**< textEdited 次数。 */
static int s_rejected; /**< inputRejected 次数。 */
static int s_finished; /**< editingFinished 次数。 */

static void xle_slotFinished(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_finished;
}

static void xle_slotChanged(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_changed;
}

static void xle_slotEdited(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_edited;
}

static void xle_slotRejected(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_rejected;
}

/** @brief 挂接三个计数槽（receiver 取控件自身，槽不解引用载荷）。 */
static void xle_connect(XLineEdit* le)
{
    s_changed = s_edited = s_rejected = 0;
    XObject_connect((XObject*)le,
                      (size_t)XLineEdit_textChanged_signal(NULL),
                      (XObject*)le, xle_slotChanged,
                      XConnectionType_Direct);
    XObject_connect((XObject*)le,
                      (size_t)XLineEdit_textEdited_signal(NULL),
                      (XObject*)le, xle_slotEdited,
                      XConnectionType_Direct);
    XObject_connect((XObject*)le,
                      (size_t)XLineEdit_inputRejected_signal(NULL),
                      (XObject*)le, xle_slotRejected,
                      XConnectionType_Direct);
}

/** @brief 建 3 行单列词条模型（补全器挂接用）。 */
static XAbstractItemModel* xle_makeModel(void)
{
    static const char* const kWords[3] = {"alpha", "beta", "gamma"};
    XAbstractItemModel* m = XAbstractItemModel_create();
    int i;
    if (!m) return NULL;
    XAbstractItemModel_setDimension(m, 3, 1);
    for (i = 0; i < 3; ++i)
        XAbstractItemModel_setData_2(m, i, 0, kWords[i]);
    return m;
}

/* ==================== 用例 ==================== */

XQ_TEST(XLineEdit, defaultsAndTextSignals)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);

    /* Qt 6.8 探针：默认 text 空、echo Normal、readOnly false、modified
       false、撤销/重做均不可用、无可接受性失败、frame true、
       clearButton false、光标 0、selectionStart/End 均为 -1。 */
    XQ_CHECK_MSG(XLineEdit_text(le)[0] == '\0', "默认文本为空");
    XQ_EQ_I64(XLineEdit_echoMode(le), XLineEditEchoMode_Normal);
    XQ_CHECK(!XLineEdit_isReadOnly(le));
    XQ_CHECK(!XLineEdit_isModified(le));
    XQ_CHECK(!XLineEdit_isUndoAvailable(le));
    XQ_CHECK(!XLineEdit_isRedoAvailable(le));
    XQ_CHECK(XLineEdit_hasFrame(le));
    XQ_CHECK(!XLineEdit_isClearButtonEnabled(le));
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);
    XQ_EQ_I64(XLineEdit_selectionStart(le), -1);
    XQ_EQ_I64(XLineEdit_selectionEnd(le), -1);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 0);
    XQ_CHECK(XLineEdit_hasAcceptableInput(le));
    /* Qt 6.8 探针：maxLength 缺省 32767（qlineedit.cpp:347-375）、
       alignment 缺省 0x81=AlignLeading|AlignVCenter（qlineedit_p.h:125）、
       acceptDrops true（qlineedit_p.cpp:239）。 */
    XQ_EQ_I64(XLineEdit_maxLength(le), 32767);
    XQ_EQ_I64(XLineEdit_alignment(le),
              XAlignment_Left | XAlignment_VCenter);
    XQ_CHECK(XWidget_acceptDrops((XWidget*)le));

    xle_connect(le);
    /* 程序化 setText：只发 textChanged（Qt finishChange(edited=false)），
       光标移到末尾（Qt setText 文档语义）。 */
    XLineEdit_setText(le, "abc");
    XQ_EQ_STR(XLineEdit_text(le), "abc");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);
    XQ_EQ_I64(s_changed, 1);
    XQ_EQ_I64(s_edited, 0);
    XQ_CHECK(!XLineEdit_isModified(le));

    /* insert 视为用户编辑：textEdited + textChanged，置 modified。 */
    XLineEdit_insert(le, "d");
    XQ_EQ_STR(XLineEdit_text(le), "abcd");
    XQ_EQ_I64(s_changed, 2);
    XQ_EQ_I64(s_edited, 1);
    XQ_CHECK(XLineEdit_isModified(le));

    /* maxLength：setText 截断；满长 insert 整体拒绝并 inputRejected。 */
    XLineEdit_setMaxLength(le, 3);
    XQ_EQ_I64(XLineEdit_maxLength(le), 3);
    XLineEdit_setText(le, "abcdef");
    XQ_EQ_STR(XLineEdit_text(le), "abc");
    XLineEdit_insert(le, "z");
    XQ_EQ_STR(XLineEdit_text(le), "abc");
    XQ_EQ_I64(s_rejected, 1);

    /* 只读不拦程序化编辑（Qt 6.8 探针：readOnly 下 insert 仍写入）。 */
    XLineEdit_setReadOnly(le, true);
    XQ_CHECK(XLineEdit_isReadOnly(le));
    XLineEdit_setMaxLength(le, 5);
    XLineEdit_insert(le, "Z");
    XQ_EQ_STR(XLineEdit_text(le), "abcZ");

    /* setMaxLength(0)：Qt 探针文本被截断为空串且后续输入整体拒绝
       （qwidgetlinecontrol_p.h:259-265 ⇒ setText 走 left(0)）。 */
    XLineEdit_setMaxLength(le, 0);
    XQ_EQ_I64(XLineEdit_maxLength(le), 0);
    XQ_EQ_STR(XLineEdit_text(le), "");
    XLineEdit_insert(le, "Y");
    XQ_EQ_STR(XLineEdit_text(le), "");
    XQ_EQ_I64(s_rejected, 2);

    /* 负值原样保存并**直通控制器**（Qt 探针 setMaxLength(-3) 后返回 -3、
       文本不被截断；QString::left(负参) 的判定式 `size_t(n) >=
       size_t(size())` 无符号化恒真 ⇒ 返回整串，qstring.h:369-373）。
       本批拆除「壳字段哨兵 + 控制器按不限运行」方案：负值/0/正数一律
       直通控制器单一路径，插入溢出按 Qt 补发 inputRejected（本机探针
       maxlen=-3 时 insert("xyz") ⇒ text='xyz' + 1 次拒绝）。**控制器
       层**的逐值口径见 XLineControl.negativeMaxLengthInputPath。 */
    XLineEdit_setMaxLength(le, -3);
    XQ_EQ_I64(XLineEdit_maxLength(le), -3);
    XLineEdit_insert(le, "x");
    XQ_EQ_STR(XLineEdit_text(le), "x");
    XQ_EQ_I64(s_rejected, 3); /* 负 remaining 恒小于 s.size() ⇒ 补发 1 次 */

    /* 空串插入也发一次（Qt internalInsert 无空串守卫，`0 > 负 remaining`
       恒真；本机探针 maxlen=-3 时 insert("") ⇒ 1 次拒绝）。 */
    XLineEdit_insert(le, "");
    XQ_EQ_STR(XLineEdit_text(le), "x");
    XQ_EQ_I64(s_rejected, 4);

    /* 负值下 setText 长文本不截断（本机探针 Q2：maxlen=-3 时
       setText("0123456789") ⇒ text 原样 10 字符、0 次拒绝；internalSetText
       的 txt.left(负) 返回整串，qstring.h:369-373）。 */
    XLineEdit_setText(le, "0123456789");
    XQ_EQ_STR(XLineEdit_text(le), "0123456789");
    XQ_EQ_I64(s_rejected, 4);

    /* 负值 → 正值切换：立即重走 setText 截断（qwidgetlinecontrol_p.h
       :259-265 的 setText(m_text)；本机探针 'abc' maxlen -1→2 ⇒ 'ab'）。 */
    XLineEdit_setMaxLength(le, 1);
    XQ_EQ_I64(XLineEdit_maxLength(le), 1);
    XQ_EQ_STR(XLineEdit_text(le), "0");

    XClassDelete((XClass*)le);
}

/* ==================== XLineControl 负 maxLength 输入路径 ==================== */

/**
 * @brief 负 maxLength 的插入路径（控制器层，对标 Qt 6.8 逐值）。
 * @details 参考实现：
 *          - `QWidgetLineControl::setMaxLength` 只赋值并 `setText(m_text)`
 *            （qwidgetlinecontrol_p.h:259-265），而 `QString::left(负数)`
 *            返回整串（qstring.cpp:5270-5280）⇒ 文本不被截断；
 *          - `internalInsert` 的 `remaining = m_maxLength - m_text.size()`，
 *            remaining<0 时 `s.left(remaining)` 仍是整串 ⇒ **整串插入**，
 *            且 `s.size() > remaining` 恒真 ⇒ **补发 inputRejected**
 *            （qwidgetlinecontrol.cpp:836-851）。
 *          本机 Qt 6.8 探针（offscreen）：
 *            setMaxLength(-3) 于 "abcdef" ⇒ 文本仍 "abcdef"；
 *            insert("xy") ⇒ "abcdefxy" + 1 次 inputRejected；
 *            setMaxLength(0); insert("A") ⇒ "" + 1 次 inputRejected；
 *            setMaxLength(2) 后 setText("hello") ⇒ "he"。
 *          修复前本库把 `maxChars<=0` 一律当「取 0 字节」⇒ 负值下 setText
 *          清空文本、insert 一个字都落不下（只剩拒绝），与 Qt 相反。
 */
XQ_TEST(XLineControl, negativeMaxLengthInputPath)
{
    XLineControl ctl;
    XLineControl_init(&ctl, "abcdef");
    s_rejected = 0;
    XObject_connect((XObject*)&ctl,
                      (size_t)XLineControl_inputRejected_signal(NULL),
                      (XObject*)&ctl, xle_slotRejected,
                      XConnectionType_Direct);

    /* 负值原样保存且**不截断**现有文本（Qt 探针 setMaxLength(-3)）。 */
    XQ_EQ_I64(XLineControl_maxLength(&ctl), 32767);
    XLineControl_setMaxLength(&ctl, -3);
    XQ_EQ_I64(XLineControl_maxLength(&ctl), -3);
    XQ_EQ_STR(XLineControl_text(&ctl), "abcdef");

    /* 负值下插入：整串落盘（不是取 0 字节），并补发一次 inputRejected。 */
    XLineControl_insert(&ctl, "xy");
    XQ_EQ_STR(XLineControl_text(&ctl), "abcdefxy");
    XQ_EQ_I64(s_rejected, 1);

    /* 0 仍表示禁止输入：left(0) 截成空串，插入整体拒绝。 */
    XLineControl_setMaxLength(&ctl, 0);
    XQ_EQ_STR(XLineControl_text(&ctl), "");
    XLineControl_insert(&ctl, "Z");
    XQ_EQ_STR(XLineControl_text(&ctl), "");
    XQ_EQ_I64(s_rejected, 2);

    /* 再回负值：从空串整串插入 UTF-8 多字节串，不劈半个字符。 */
    XLineControl_setMaxLength(&ctl, -1);
    XLineControl_insert(&ctl, "中文");
    XQ_EQ_STR(XLineControl_text(&ctl), "中文");
    XQ_EQ_I64(s_rejected, 3);
    XQ_EQ_I64((int)strlen(XLineControl_text(&ctl)), 6);

    /* 空串插入也补发一次（Qt internalInsert 无空串守卫：
       qwidgetlinecontrol.cpp:822-861；本机探针 maxlen=-3 时 insert("")
       ⇒ 1 次拒绝；掩码分支对空串由 `!s.isEmpty()` 守卫不发）。 */
    XLineControl_insert(&ctl, "");
    XQ_EQ_STR(XLineControl_text(&ctl), "中文");
    XQ_EQ_I64(s_rejected, 4);

    /* 正值上限回归：负值修复不得影响正向截断（Qt 探针 "hello" ⇒ "he"）。 */
    XLineControl_setMaxLength(&ctl, 2);
    XQ_EQ_STR(XLineControl_text(&ctl), "中文");  /* 恰好 2 字符，不截断 */
    XLineControl_setText(&ctl, "hello");
    XQ_EQ_STR(XLineControl_text(&ctl), "he");
    /* 基准=4（含负值下空串插入补发的 1 次）；程序化 setText 不算用户
       输入，不补发拒绝——正路径回归口径不变。 */
    XQ_EQ_I64(s_rejected, 4);

    XClassDeinit((XClass*)&ctl);
}

/* ==================== 掩码覆盖 maxLength（整次忽略口径） ==================== */

/**
 * @brief 有输入掩码时 setMaxLength 整次忽略（Qt 同口径）。
 * @details qwidgetlinecontrol_p.h:259-261：`void setMaxLength(int maxLength)
 *          { if (m_maskData) return; m_maxLength = maxLength;
 *          setText(m_text); }`——掩码存在时不存值也不重设文本；maxLength
 *          由掩码槽位数决定（internalSetMask，qwidgetlinecontrol.cpp:958-979
 *          按槽位统计）。本机 Qt 6.8.0 offscreen 探针：mask '999.999' ⇒
 *          maxLength()==7；setMaxLength(3)/(-1) 后仍 7。
 */
XQ_TEST(XLineEdit, maskOverridesMaxLength)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);

    XLineEdit_setInputMask(le, "999.999");
    /* 掩码槽位数决定 maxLength（本机探针 7：6 个输入槽 + '.' 分隔槽）。 */
    XQ_EQ_I64(XLineEdit_maxLength(le), 7);
    /* setMaxLength 整次忽略：正值/0/负值都不改写（Qt 同口径，m_maskData
       存在时直接 return，qwidgetlinecontrol_p.h:259-261）。 */
    XLineEdit_setMaxLength(le, 3);
    XQ_EQ_I64(XLineEdit_maxLength(le), 7);
    XLineEdit_setMaxLength(le, 0);
    XQ_EQ_I64(XLineEdit_maxLength(le), 7);
    XLineEdit_setMaxLength(le, -1);
    XQ_EQ_I64(XLineEdit_maxLength(le), 7);

    /* 撤掩码（空串）：maxLength 复位为控制器缺省 32767（Qt
       internalSetMask 撤掩码分支 qwidgetlinecontrol.cpp:944；X 同款
       xlc_parseInputMask）。壳层无哨兵残留，撤掩码后自动回正。 */
    XLineEdit_setInputMask(le, "");
    XQ_EQ_I64(XLineEdit_maxLength(le), 32767);

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, selectionCursorAndUndo)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    char* sel;
    XQ_REQUIRE(le != NULL);

    XLineEdit_setText(le, "abcdef");
    /* 选区：start/length 均为字符索引口径（含 UTF-8 字符边界）。 */
    XLineEdit_setSelection(le, 1, 2);
    XQ_CHECK(XLineEdit_hasSelectedText(le));
    XQ_EQ_I64(XLineEdit_selectionStart(le), 1);
    XQ_EQ_I64(XLineEdit_selectionEnd(le), 3);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 2);
    sel = XLineEdit_selectedText(le);
    XQ_REQUIRE(sel != NULL);
    XQ_EQ_STR(sel, "bc");
    XFree_System(sel);

    /* 非法起点整体忽略（qlineedit.cpp:990-995 的 Q_UNLIKELY 分支，不钳位）。 */
    XLineEdit_setSelection(le, -1, 2);
    XQ_EQ_I64(XLineEdit_selectionStart(le), 1);

    XLineEdit_deselect(le);
    XQ_CHECK(!XLineEdit_hasSelectedText(le));
    XQ_EQ_I64(XLineEdit_selectionStart(le), -1);

    XLineEdit_selectAll(le);
    XQ_EQ_I64(XLineEdit_selectionStart(le), 0);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 6);

    /* 光标：越界钳位、按 UTF-8 字符计（不是字节）。 */
    XLineEdit_setText(le, "中文");
    XLineEdit_setCursorPosition(le, 99);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 2);
    XLineEdit_setCursorPosition(le, 1);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);

    /* 撤销/重做：setText 清史，insert 一次可撤销一步。 */
    XLineEdit_setText(le, "abc");
    XQ_CHECK(!XLineEdit_isUndoAvailable(le));
    XLineEdit_insert(le, "d");
    XQ_CHECK(XLineEdit_isUndoAvailable(le));
    XLineEdit_undo(le);
    XQ_EQ_STR(XLineEdit_text(le), "abc");
    XQ_CHECK(XLineEdit_isRedoAvailable(le));
    XLineEdit_redo(le);
    XQ_EQ_STR(XLineEdit_text(le), "abcd");

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, echoModeKeepsCursorAndSelection)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    const char* display;
    XQ_REQUIRE(le != NULL);

    XLineEdit_setText(le, "abcdef");
    XLineEdit_setSelection(le, 1, 2); /* 光标落 3、选区 [1,3)。 */
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);

    /* 本机 Qt 6.8 探针：切 Password 后 cursor 仍 3、hasSelectedText 仍 1
       （qwidgetlinecontrol_p.h:243-256 的 setEchoMode 不触碰选区/光标）。 */
    XLineEdit_setEchoMode(le, XLineEditEchoMode_Password);
    XQ_EQ_I64(XLineEdit_echoMode(le), XLineEditEchoMode_Password);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);
    XQ_CHECK(XLineEdit_hasSelectedText(le));
    display = XLineEdit_displayText(le);
#if XSTYLE_ON
    /* 密码掩码字形取 SH_LineEdit_PasswordCharacter（qlineedit_p.cpp:226）。
     * 本机 Qt 6.8 探针该 hint 返回 U+25CF「●」，displayText 为 6 个 ●
     * （每个 3 字节 UTF-8，共 18 字节）。 */
    XQ_EQ_STR(display, "\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F"
                       "\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F");
#else
    /* 无样式子系统时保留控制器缺省掩码 '*'。 */
    XQ_EQ_STR(display, "******");
#endif

    /* NoEcho：显示空串，选区与光标保持（Qt 同）。 */
    XLineEdit_setEchoMode(le, XLineEditEchoMode_NoEcho);
    XQ_EQ_STR(XLineEdit_displayText(le), "");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);
    XQ_CHECK(XLineEdit_hasSelectedText(le));

    /* 非法回显值忽略（Qt 枚举只接受 0..3；本库同口径按 0..3 门禁）。 */
    XLineEdit_setEchoMode(le, 99);
    XQ_EQ_I64(XLineEdit_echoMode(le), XLineEditEchoMode_NoEcho);

    XLineEdit_setEchoMode(le, XLineEditEchoMode_Normal);
    XQ_EQ_STR(XLineEdit_displayText(le), "abcdef");

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, styleOptionAndCompleterAndParent)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XWidget* parent;
    XLineEdit* child;
    XAbstractItemModel* model;
    XCompleter* completer;
    XQ_REQUIRE(le != NULL);

#if XSTYLE_ON
    {
        XStyleOption opt;
        XLineEdit_setPlaceholderText(le, "请输入");
        XLineEdit_setReadOnly(le, true);
        XLineEdit_initStyleOption(le, &opt);
        /* qlineedit.cpp:73-92：rect=contentsRect、State_Sunken、
           只读补 State_ReadOnly、text 承载 placeholder。 */
        XQ_EQ_I64(opt.m_type, XStylePE_PanelLineEdit);
        XQ_EQ_I64(opt.m_optionType, XStyleOptionType_Frame);
        XQ_CHECK((opt.m_state & XStyleState_Sunken) != 0);
        XQ_CHECK((opt.m_state & XStyleState_ReadOnly) != 0);
        XQ_EQ_STR(opt.m_text, "请输入");
        XQ_CHECK(opt.m_rect.width == XWidget_contentsRect((XWidget*)le).width);
        XQ_CHECK(opt.m_rect.height ==
                 XWidget_contentsRect((XWidget*)le).height);
    }
#endif /* XSTYLE_ON */

    /* 补全器挂接：setCompleter 即 completer->setWidget(this)，
       解绑时清空关联位（避免悬挂借用）。 */
    model = xle_makeModel();
    completer = XCompleter_create_2(model, NULL);
    XQ_REQUIRE(model != NULL && completer != NULL);
    XLineEdit_setCompleter(le, completer);
    XQ_CHECK(XLineEdit_completer(le) == completer);
    XQ_CHECK(XCompleter_widget(completer) == (XWidget*)le);
    XLineEdit_setCompleter(le, NULL);
    XQ_CHECK(XLineEdit_completer(le) == NULL);
    XQ_CHECK(XCompleter_widget(completer) == NULL);
    XClassDelete((XClass*)completer);
    XClassDelete((XClass*)model);

    /* 父子析构：父析构带走子控件（泄漏门由运行器判定）。 */
    parent = XWidget_create(NULL, 0);
    child = XLineEdit_create(parent, 0);
    XQ_REQUIRE(parent != NULL && child != NULL);
    XQ_CHECK(XWidget_parentWidget((XWidget*)child) == parent);
    XClassDelete((XClass*)parent);

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, programmaticSetTextMarksEdited)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XFocusEvent* ev;
    XQ_REQUIRE(le != NULL);

    s_finished = 0;
    XObject_connect((XObject*)le,
                      (size_t)XLineEdit_editingFinished_signal(NULL),
                      (XObject*)le, xle_slotFinished,
                      XConnectionType_Direct);
    /* Qt QLineEditPrivate::setText 先置 edited=true（qlineedit_p.cpp:273-277）
       ⇒ 程序化 setText 后失焦会发 editingFinished（本机 Qt 6.8 探针 1 次）。 */
    XLineEdit_setText(le, "abc");
    ev = XFocusEvent_create(XEVENT_TYPE_FOCUS_OUT, XFocusReason_Other);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(s_finished, 1);

    /* 发射后 edited 复位：再失焦不重复发（Qt d->edited=false）。 */
    ev = XFocusEvent_create(XEVENT_TYPE_FOCUS_OUT, XFocusReason_Other);
    XQ_REQUIRE(ev != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, (XEvent*)ev);
    XClassDelete((XClass*)ev);
    XQ_EQ_I64(s_finished, 1);

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, sameTextSetTextClearsUndoAndMovesCursor)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);

    /* 对齐 Qt 6.8 QLineEditPrivate::setText（qlineedit_p.cpp:273-277）：
     * 同文本也清撤销史并把光标移到末尾（本机探针 undo 1→0、cursor 2→5）。
     * 〔2026-11-23 C3 撤销原「同文本早退」项目偏差；HSF 设置页的周期
     * 回填改在调用点做同值守卫（net_setTextIfChanged）〕 */
    XLineEdit_setText(le, "hello");
    XLineEdit_setCursorPosition(le, 5);
    XLineEdit_insert(le, "X"); /* 产生一步撤销，文本 helloX */
    XQ_CHECK(XLineEdit_isUndoAvailable(le));
    XLineEdit_setCursorPosition(le, 2);
    XLineEdit_setText(le, "helloX"); /* 同文本 */
    XQ_EQ_STR(XLineEdit_text(le), "helloX");
    XQ_CHECK_MSG(!XLineEdit_isUndoAvailable(le),
                 "同值 setText 也应清撤销史（Qt 口径）");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 6); /* 光标置文本末尾 */

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, dragAndDropText)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XString* mime;
    XByteArray* data; /* 载荷二进制透明（XDropEvent 载荷已 XByteArray 化）。 */
    XPoint pos;
    XPoint gpos;
    XDropEvent* drop;
    XQ_REQUIRE(le != NULL);

    XLineEdit_setText(le, "abcd");
    XLineEdit_setCursorPosition(le, 4);
    XPoint_init(&pos, 0, 0);
    XPoint_init(&gpos, 0, 0);
    mime = XString_create_utf8("text/plain");
    data = XByteArray_create_with_data("XY", 2);
    XQ_REQUIRE(mime != NULL && data != NULL);
    drop = XDropEvent_create(XEVENT_TYPE_DROP, &pos, &gpos, mime, data);
    XQ_REQUIRE(drop != NULL);
    XClassDelete((XClass*)mime);
    XClassDelete((XClass*)data);
    /* 落点 x=0 ⇒ 文本区起点，插入 "XY"（qlineedit.cpp:2136-2168 在落点
       moveCursor 后 insert）。 */
    (void)XCoreApplication_sendEvent((XObject*)le, (XEvent*)drop);
    XClassDelete((XClass*)drop);
    XQ_EQ_STR(XLineEdit_text(le), "XYabcd");

    /* 只读：dropEvent 忽略，文本不变（qlineedit.cpp:2141 的 isReadOnly 分支）。 */
    XLineEdit_setReadOnly(le, true);
    mime = XString_create_utf8("text/plain");
    data = XByteArray_create_with_data("ZZ", 2);
    XQ_REQUIRE(mime != NULL && data != NULL);
    drop = XDropEvent_create(XEVENT_TYPE_DROP, &pos, &gpos, mime, data);
    XQ_REQUIRE(drop != NULL);
    XClassDelete((XClass*)mime);
    XClassDelete((XClass*)data);
    (void)XCoreApplication_sendEvent((XObject*)le, (XEvent*)drop);
    XClassDelete((XClass*)drop);
    XQ_EQ_STR(XLineEdit_text(le), "XYabcd");

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, dragEnabledGatesDragOutFromSelection)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XRect cr;
    XPoint p;
    XEvent* me;

    XQ_REQUIRE(le != NULL);
    XWidget_setGeometry((XWidget*)le, 0, 0, 220, 24);
    XWidget_show((XWidget*)le);
    XLineEdit_setText(le, "hello world");
    /* 选区内按下 + dragEnabled ⇒ 只布防拖出定时器、**不移动光标**
     * （qlineedit.cpp:1524-1531）；释放未达阈值 ⇒ 停表 + 清选区
     * （qlineedit.cpp:1592-1598），不做 Selection 复制。 */
    XLineEdit_setDragEnabled(le, true);
    XLineEdit_setSelection(le, 0, 5);
    XQ_CHECK(XLineEdit_hasSelectedText(le));
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 5);
    cr = XLineEdit_cursorRect(le);
    XPoint_init(&p, cr.x > 3 ? cr.x - 2 : cr.x, cr.y + 1);
    me = (XEvent*)XMouseEvent_create(XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                                     XMouseButton_LeftButton,
                                     XKeyboardModifier_NoModifier, p);
    XQ_REQUIRE(me != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, me);
    XClassDelete(me);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 5);
    XQ_CHECK_MSG(XLineEdit_hasSelectedText(le),
                 "拖出布防期按下不应塌缩选区（Qt 只布防不移动光标）");
    me = (XEvent*)XMouseEvent_create(XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                     XMouseButton_LeftButton,
                                     XKeyboardModifier_NoModifier, p);
    XQ_REQUIRE(me != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, me);
    XClassDelete(me);
    XQ_CHECK_MSG(!XLineEdit_hasSelectedText(le),
                 "拖出窗口内释放应清选区（qlineedit.cpp dndTimer 分支）");

    /* dragEnabled=false：按下走普通拖选/定位路径 ⇒ 光标移动、选区塌缩。 */
    XLineEdit_setDragEnabled(le, false);
    XLineEdit_setSelection(le, 0, 5);
    cr = XLineEdit_cursorRect(le);
    XPoint_init(&p, cr.x > 3 ? cr.x - 2 : cr.x, cr.y + 1);
    me = (XEvent*)XMouseEvent_create(XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                                     XMouseButton_LeftButton,
                                     XKeyboardModifier_NoModifier, p);
    XQ_REQUIRE(me != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, me);
    XClassDelete(me);
    XQ_CHECK_MSG(!XLineEdit_hasSelectedText(le),
                 "关闭 dragEnabled 时按下应走定位路径（选区塌缩）");
    me = (XEvent*)XMouseEvent_create(XEVENT_TYPE_MOUSE_BUTTON_RELEASE,
                                     XMouseButton_LeftButton,
                                     XKeyboardModifier_NoModifier, p);
    XQ_REQUIRE(me != NULL);
    (void)XCoreApplication_sendEvent((XObject*)le, me);
    XClassDelete(me);

    XClassDelete((XClass*)le);
}

XQ_TEST(XLineEdit, inputMethodQueryWithArgument)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XVariant* arg;
    XVariant* var;
    XPointF pt;
    XQ_REQUIRE(le != NULL);

    XLineEdit_setText(le, "abcdef");
    XLineEdit_setCursorPosition(le, 4);

    /* 无参数：等价单参查询（ImCursorPosition 返回当前光标字节偏移）。 */
    var = XLineEdit_inputMethodQuery_2(le,
                                       (int)XInputMethodQuery_ImCursorPosition,
                                       NULL);
    XQ_REQUIRE(var != NULL);
    XQ_EQ_I64(XVariant_toInt32(var), 4);
    XClassDelete((XClass*)var);

    /* 带落点：ImCursorPosition 取点位置而非当前光标
       （qlineedit.cpp:1854-1865）。x 越界钳到文末 ⇒ 6。 */
    pt.x = 10000.0f;
    pt.y = 0.0f;
    arg = XVariant_create(&pt, sizeof(pt), XVariantType_User);
    XQ_REQUIRE(arg != NULL);
    var = XLineEdit_inputMethodQuery_2(le,
                                       (int)XInputMethodQuery_ImCursorPosition,
                                       arg);
    XQ_REQUIRE(var != NULL);
    XQ_EQ_I64(XVariant_toInt32(var), 6);
    XClassDelete((XClass*)var);

    /* ImTextAfterCursor 带点：点在文末 ⇒ 空（NULL 等价无效 QVariant）。 */
    var = XLineEdit_inputMethodQuery_2(le,
                                       (int)XInputMethodQuery_ImTextAfterCursor,
                                       arg);
    XQ_CHECK(var == NULL);

    /* 点在文首 ⇒ 后文为整串。 */
    pt.x = 0.0f;
    pt.y = 0.0f;
    XClassDelete((XClass*)arg);
    arg = XVariant_create(&pt, sizeof(pt), XVariantType_User);
    XQ_REQUIRE(arg != NULL);
    var = XLineEdit_inputMethodQuery_2(le,
                                       (int)XInputMethodQuery_ImTextAfterCursor,
                                       arg);
    XQ_REQUIRE(var != NULL);
    {
        const XString* text = XString_fromVariant_const(var);
        XQ_CHECK(text != NULL && strcmp(XString_toUtf8(text), "abcdef") == 0);
    }
    XClassDelete((XClass*)var);
    XClassDelete((XClass*)arg);

    XClassDelete((XClass*)le);
}

/**
 * @brief      掩码输入下 hasAcceptableInput 按**字符数**判（Qt 口径）。
 * @details    对标 Qt QWidgetLineControl::hasAcceptableInput
 *             （qwidgetlinecontrol.cpp:1121-1148）：`if (str.size() !=
 *             m_maxLength) return false;` ⇒ Qt 比的是 **QString::size()**
 *             （UTF-16 码元数），不是字节数。此前本库比的是**字节长度**
 *             ⇒ 掩码槽位里出现多字节字符（中文进 'A' 槽——本库
 *             xlc_isLetterCp 把 cp≥0x80 判为字母）时长度必然不等 ⇒ 恒判
 *             「不可接受」⇒ 回车/失焦的 `hasAcceptableInput()||fixup()`
 *             门禁**永不发 editingFinished**。
 */
XQ_TEST(XLineEdit, maskAcceptableInputCountsCharacters)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);

    /* 掩码 'A'（一个字母槽位）：单字节字符合法。 */
    XLineEdit_setInputMask(le, "A");
    XLineEdit_setText(le, "x");
    XQ_CHECK(XLineEdit_hasAcceptableInput(le));

    /* 同一槽位放多字节字符（中文）⇒ 按**字符数**仍是一个槽位 ⇒ 合法。
       （此前按字节长度比 ⇒ 3 字节 ≠ 1 槽位 ⇒ 恒判「不可接受」
       ⇒ 回车/失焦的提交门禁永不发 editingFinished。） */
    XLineEdit_setText(le, "中");
    XQ_CHECK(XLineEdit_hasAcceptableInput(le));

    /* 超出掩码长度的输入会被掩码截断（Qt 同款）⇒ 截断后仍是一个槽位。 */
    XLineEdit_setText(le, "中中");
    XQ_EQ_STR(XLineEdit_text(le), "中");
    XQ_CHECK(XLineEdit_hasAcceptableInput(le));

    XClassDelete((XClass*)le);
}

/* ==================== 光标移动风格（CursorMoveStyle，2026-11-26 锁） ==================== */

/** @brief 向行编辑投递一次按键。
 *  @details 同 XListViewAlignTest 的按键范式：经 `XWidget_keyPressEvent_base`
 *           的虚表分派进入 XLineEdit 的 keyPress 虚槽
 *           （VXLineEdit_keyPressEvent → XLineControl_processKeyEvent），
 *           不经窗口焦点链路 ⇒ 无需 show/焦点即可复现键盘行为。 */
static void xle_pressKey(XLineEdit* le, int key, XKeyboardModifiers mods)
{
    XKeyEvent ke;
    if (!le) return;
    XKeyEvent_init(&ke, XEVENT_TYPE_KEY_PRESS, key, mods);
    XWidget_keyPressEvent_base((XWidget*)le, (XEvent*)&ke);
}

/** @brief RTL（希伯来）文本（U+05D0/05D1/05D2 三个字母）：3 个字符、
 *         各 2 字节（共 6 字节）。
 *  @note  用转义逐字节写死，源文件编码不参与。 */
#define XLE_RTL3 "\xD7\x90" "\xD7\x91" "\xD7\x92"

/**
 * @brief      VisualMoveStyle 真正生效：RTL 布局下方向键按视觉方向移动。
 * @details    Qt 6.8 `QWidgetLineControl::keyPressEvent`
 *             （qwidgetlinecontrol.cpp:1690 取 `visual`；
 *              :1759/:1763/:1776/:1780 消费）：
 *               `cursorForward(dir, visual ? ±1
 *                              : (layoutDirection()==LTR ? ±1 : ∓1))`
 *             ⇒ 布局方向 RTL 时：Logical 的 Right 为 -1（光标在 0 原地）、
 *             Visual 的 Right 恒为 +1（前进一个字符）；Left 反之。
 *             RTL 前提来自 `XLineControl_layoutDirection` 的 Auto 口径
 *             （按首字符判向；对应 QWidgetLineControl::layoutDirection()
 *             在 LayoutDirectionAuto 下按文本方向解析，
 *             qwidgetlinecontrol_p.h:325-329）。
 *             修复前 `visual` 取出后被 `(void)visual` 丢弃、四个方向键
 *             分支恒按布局方向取步进 ⇒ 本用例 ③⑤ 的 Visual 段必红。
 */
XQ_TEST(XLineEdit, cursorMoveStyleArrowKeysVisualRtl)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    char* sel;
    XQ_REQUIRE(le != NULL);
    XQ_REQUIRE(le->m_control != NULL);

    XLineEdit_setText(le, XLE_RTL3);
    XQ_EQ_STR(XLineEdit_text(le), XLE_RTL3);
    /* 前提：Auto 布局方向按首字符（U+05D0 希伯来字母 Alef）判为 RTL。 */
    XQ_EQ_I64(XLineControl_layoutDirection(le->m_control),
              (int)XLineControlLayoutDirection_RightToLeft);
    /* 缺省 LogicalMoveStyle（对标 Qt::LogicalMoveStyle = 0）。 */
    XQ_EQ_I64(XLineEdit_cursorMoveStyle(le),
              (int)XLineEditCursorMoveStyle_LogicalMoveStyle);

    /* ① Logical + RTL：Right ⇒ cursorForward(-1) ⇒ 光标在 0 原地。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ② Logical + RTL：Left ⇒ cursorForward(+1) ⇒ 前进到 1。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);

    /* ③ Visual + RTL：Right 恒 +1 ⇒ 前进到 1（修复前为 0）。 */
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_VisualMoveStyle);
    XQ_EQ_I64(XLineEdit_cursorMoveStyle(le),
              (int)XLineEditCursorMoveStyle_VisualMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);

    /* ④ Visual + RTL：Left 恒 -1 ⇒ 光标在 0 原地。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ⑤ Shift 变体同向（:1763/:1780 与无 Shift 分支同一公式）：
       Logical Shift+Right ⇒ 原地无选区；Visual Shift+Right ⇒ 选中 1 字符。 */
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_LogicalMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_ShiftModifier);
    XQ_CHECK_MSG(!XLineEdit_hasSelectedText(le),
                 "Logical+RTL 的 Shift+Right 应原地（无选区）");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_VisualMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_ShiftModifier);
    XQ_CHECK_MSG(XLineEdit_hasSelectedText(le),
                 "Visual+RTL 的 Shift+Right 应选中一个字符");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);
    XQ_EQ_I64(XLineEdit_selectionStart(le), 0);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 1);
    sel = XLineEdit_selectedText(le);
    XQ_REQUIRE(sel != NULL);
    XQ_EQ_STR(sel, "\xD7\x90");
    XFree_System(sel);

    /* ⑥ Logical Shift+Left ⇒ 选中 1 字符；Visual Shift+Left ⇒ 原地无选区。 */
    XLineEdit_deselect(le);
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_LogicalMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_ShiftModifier);
    XQ_CHECK_MSG(XLineEdit_hasSelectedText(le),
                 "Logical+RTL 的 Shift+Left 应选中一个字符");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 1);

    XLineEdit_deselect(le);
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_VisualMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_ShiftModifier);
    XQ_CHECK_MSG(!XLineEdit_hasSelectedText(le),
                 "Visual+RTL 的 Shift+Left 应原地（无选区）");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    XClassDelete((XClass*)le);
}

/**
 * @brief      Ctrl+方向键按布局方向取词移方向（Qt 的词移**不看** visual）。
 * @details    qwidgetlinecontrol.cpp:1782-1805：MoveToNextWord/
 *             MoveToPreviousWord/SelectNextWord/SelectPreviousWord 一律
 *             `layoutDirection()==LTR ? cursorWordForward : cursorWordBackward`
 *             （非 Normal 回显走 end/home 同款映射）⇒ RTL 布局下
 *             Ctrl+Right 是**词后退**、Ctrl+Left 是**词前进**；
 *             CursorMoveStyle 不参与（`visual` 只喂 :1759-1780 的单字符
 *             分支）。文本 "XLE_RTL3"（U+05D0/05D1/05D2）无空白 ⇒
 *             词前进 = 光标到文末（3 字符）、词后退 = 3 → 0。
 */
XQ_TEST(XLineEdit, cursorMoveStyleCtrlWordMoveFollowsLayoutDirection)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);
    XQ_REQUIRE(le->m_control != NULL);

    XLineEdit_setText(le, XLE_RTL3);
    XQ_EQ_I64(XLineControl_layoutDirection(le->m_control),
              (int)XLineControlLayoutDirection_RightToLeft);
    /* 用 VisualMoveStyle 跑词移：证 visual 不参与（Qt 同款）。 */
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_VisualMoveStyle);

    /* ① RTL Ctrl+Right ⇒ 词后退 ⇒ 光标在 0 原地。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ② RTL Ctrl+Left ⇒ 词前进 ⇒ 光标到文末 3。 */
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);

    /* ③ 再 Ctrl+Right ⇒ 词后退 ⇒ 回 0。 */
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ④ SelectNextWord 同口径：RTL Ctrl+Shift+Left（词前进）选到文末。 */
    xle_pressKey(le, (int)XKey_Left,
                 (XKeyboardModifiers)(XKeyboardModifier_ControlModifier
                                      | XKeyboardModifier_ShiftModifier));
    XQ_CHECK_MSG(XLineEdit_hasSelectedText(le),
                 "RTL 的 Ctrl+Shift+Left 应选中前一词");
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);
    XQ_EQ_I64(XLineEdit_selectionLength(le), 3);

    /* ⑤ LogicalMoveStyle 下同一结果（visual 不参与词移）。 */
    XLineEdit_deselect(le);
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_LogicalMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);

    XClassDelete((XClass*)le);
}

/**
 * @brief      LTR 文本（缺省）下两个移动风格的箭头/Ctrl 结果与 Qt 同值。
 * @details    LTR 时 Qt 公式 `visual ? ±1 : (LTR ? ±1 : ∓1)` 两侧同为 ±1
 *             （qwidgetlinecontrol.cpp:1759-1780）⇒ 本修复对 LTR 零行为
 *             变化；Ctrl 词移 LTR 下 Right=词前进、Left=词后退
 *             （:1783/:1789）。本用例是"不回归"侧的锁。
 */
XQ_TEST(XLineEdit, cursorMoveStyleArrowKeysLtrUnchanged)
{
    XLineEdit* le = XLineEdit_create(NULL, 0);
    XQ_REQUIRE(le != NULL);
    XQ_REQUIRE(le->m_control != NULL);

    XLineEdit_setText(le, "abc");
    XQ_EQ_I64(XLineControl_layoutDirection(le->m_control),
              (int)XLineControlLayoutDirection_LeftToRight);

    /* ① Logical：Right 0→1、Left 1→0。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ② Visual：LTR 下同值（Right 0→1、Left 1→0）。 */
    XLineEdit_setCursorMoveStyle(le,
                                 (int)XLineEditCursorMoveStyle_VisualMoveStyle);
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 1);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_NoModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    /* ③ Ctrl 词移：LTR Right=词前进（到 3）、Left=词后退（回 0）。 */
    XLineEdit_setCursorPosition(le, 0);
    xle_pressKey(le, (int)XKey_Right, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 3);
    xle_pressKey(le, (int)XKey_Left, XKeyboardModifier_ControlModifier);
    XQ_EQ_I64(XLineEdit_cursorPosition(le), 0);

    XClassDelete((XClass*)le);
}

/* ==================== action 图标绘制（L3967 对齐，2026-12-01 锁） ==================== */

/** @brief 造一个 8×8 纯色 XPM 图标（纯文本编解码、无 zlib 依赖；同
 *         XToolBoxIconAlignTest 的 xtb2_makeIcon 套路）。 */
static void xle_makeActionIcon(const char* path, uint32_t color)
{
    XImage image;
    XImage_init_ex(&image, 8, 8, XImageFormat_ARGB32);
    XImage_fill(&image, color);
    (void)XImage_save_2(&image, path, "xpm", 100);
    XClassDeinit((XClass*)&image);
}

/** @brief 两张等尺寸抓图在 [x0,x1)×[y0,y1) 区间的差异像素数。 */
static int xle_regionDiff(const XImage* a, const XImage* b,
                          int x0, int y0, int x1, int y1)
{
    int diff = 0;
    int x;
    int y;
    int w;
    int h;
    if (!a || !b) return -1;
    w = XImage_width(a);
    h = XImage_height(a);
    if (w != XImage_width(b) || h != XImage_height(b)) return -1;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            if (XImage_pixel(a, x, y) != XImage_pixel(b, x, y)) ++diff;
        }
    }
    return diff;
}

/** @brief 末位 trailing action 的格位区间（与 XLineEdit.c 绘制公式
 *         同源：ax = w − XLINEEDIT_ACTION_W×(idx+1) ⇒ 首条 [w−16,w)；
 *         竖带 ay=(h−14)/2、高 14；外扩 1px 容边框/居中偏差）。 */
static void xle_actionSlotRect(int w, int h, int* x0, int* x1,
                               int* y0, int* y1)
{
    int ay = (h - 14) / 2;
    *x0 = w - 16;
    *x1 = w;
    *y0 = ay - 1;
    *y1 = ay + 15;
}

/** @brief 建一只挂在宿主下、指定几何的行编辑（宿主 show 后可抓图）。 */
static XLineEdit* xle_makeActionEdit(XWidget* host, int w, int h)
{
    XLineEdit* le;
    if (!host) return NULL;
    le = XLineEdit_create(host, 0);
    if (!le) return NULL;
    XWidget_setGeometry((XWidget*)le, 0, 0, w, h);
    return le;
}

/** @brief triggered 计数槽（命中/触发链回归锁用）。 */
static int s_leActionTrig;
static void xle_slotActionTriggered(XObject* receiver, XVarList* args)
{
    (void)receiver;
    (void)args;
    ++s_leActionTrig;
}

/**
 * @brief      带 iconPath 的 action 必须真画图标（图像分支 + 缓存证据）。
 * @details    对标 Qt 6.8：两个 addAction 入口在 Qt 侧都汇入
 *             QLineEditPrivate::addAction（qlineedit.cpp:421/:436 →
 *             qlineedit_p.cpp:574），非 QWidgetAction 一律 new
 *             QLineEditIconButton + setIcon（qlineedit_p.cpp:593-594），
 *             其 paintEvent 画 icon().pixmap（qlineedit_p.cpp:352-365）
 *             ⇒ 图标像素是两形态的共同绘制面。变量隔离法（同
 *             XToolBoxIcon.iconDrawnInHeader）：同尺寸行编辑，唯一差别
 *             是 action 的 iconPath ⇒ 抓图差异只能来自图标像素。
 *             ① 格位差异 > 0（图像分支真画图）；
 *             ② 图标在场时 iconText 被抑制（图标+文本 与 仅图标 全图
 *                逐像素一致——Qt IconButton 只画图标，文本回落是本库
 *                「无图标路径」时的 affordance，不得叠加）；
 *             ③ 缓存证据：解码经 XImage_load_2 单一漏斗（内部
 *                XImageCache_lookup→未命中解码→XImageCache_insert，
 *                XImage.c:4928-4937/:4999）恰好登记本路径 1 条；
 *             ④ 命中/触发链不动：点击格位仍触发 action。
 */
XQ_TEST(XLineEdit, actionIconDrawnInSlot)
{
    XWidget* hostWith = XWidget_create(NULL, 0);
    XWidget* hostWithout = XWidget_create(NULL, 0);
    XWidget* hostBoth = XWidget_create(NULL, 0);
    XLineEdit* withIcon;
    XLineEdit* without;
    XLineEdit* withBoth;
    XAction* action = NULL;
    XAction* actionBoth = NULL;
    XImage* gWith;
    XImage* gWithout;
    XImage* gBoth;
    size_t cacheBytes;
    int countBefore;
    int countAfter;
    int sx0;
    int sx1;
    int sy0;
    int sy1;
    int diffSlot;
    int diffFull;
    const int W = 200;
    const int H = 24;
    const char* iconPath = "/tmp/xle_action_icon.xpm";

    XQ_REQUIRE(hostWith != NULL && hostWithout != NULL && hostBoth != NULL);
    xle_makeActionIcon(iconPath, 0xFF3366CCu); /* 蓝底，与面板底高对比。 */
    {
        XImage probe;
        XImage_init(&probe);
        /* 前置：XPM 必须可解码——不可解码会得到恒 0 差异的假绿。 */
        XQ_CHECK_MSG(XImage_load_2(&probe, iconPath, NULL),
                     "XPM 测试图标必须可解码（%s）", iconPath);
        XClassDeinit((XClass*)&probe);
    }
    /* 探针解码已入缓存：清掉本路径条目再取基线，计数只反映本用例。 */
    XImageCache_invalidate(iconPath, NULL);
    XImageCache_stats(&cacheBytes, &countBefore);

    withIcon = xle_makeActionEdit(hostWith, W, H);
    without = xle_makeActionEdit(hostWithout, W, H);
    withBoth = xle_makeActionEdit(hostBoth, W, H);
    XQ_REQUIRE(withIcon != NULL && without != NULL && withBoth != NULL);
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "");
    XQ_REQUIRE(action != NULL);
    XAction_setIcon_2(action, iconPath);
    XLineEdit_addAction(withIcon, action, XLineEditActionPosition_Trailing);
    actionBoth = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "");
    XQ_REQUIRE(actionBoth != NULL);
    XAction_setIcon_2(actionBoth, iconPath);
    XAction_setIconText_2(actionBoth, "W");
    XLineEdit_addAction(withBoth, actionBoth,
                        XLineEditActionPosition_Trailing);

    /* 必须 show：隐藏控件不进入 paintTree（XWidget.c:12987）。 */
    XWidget_show(hostWith);
    XWidget_show(hostWithout);
    XWidget_show(hostBoth);

    gWithout = XWidget_grab((XWidget*)without);
    XQ_REQUIRE(gWithout != NULL);
    gWith = XWidget_grab((XWidget*)withIcon);
    XQ_REQUIRE(gWith != NULL);
    gBoth = XWidget_grab((XWidget*)withBoth);
    XQ_REQUIRE(gBoth != NULL);

    xle_actionSlotRect(W, H, &sx0, &sx1, &sy0, &sy1);
    /* ① 图标分支真画图：格位必须有图标像素差异。 */
    diffSlot = xle_regionDiff(gWith, gWithout, sx0, sy0, sx1, sy1);
    XQ_CHECK_MSG(diffSlot > 0,
                 "带 iconPath 的 action 必须画出图标像素（格位差异 %d）",
                 diffSlot);
    /* ② 图标在场时 iconText 被抑制：图标+文本 与 仅图标 全图一致。 */
    diffFull = xle_regionDiff(gBoth, gWith, 0, 0,
                              XImage_width(gWith), XImage_height(gWith));
    XQ_CHECK_MSG(diffFull == 0,
                 "带 iconPath 时不得再画 iconText（全图差异 %d）", diffFull);
    /* ③ 缓存证据：paint 走图像分支 ⇒ 解码漏斗登记本路径 ≥1 条
       （重复帧命中浅共享，不再重复登记）。 */
    XImageCache_stats(&cacheBytes, &countAfter);
    XQ_CHECK_MSG(countAfter - countBefore >= 1,
                 "图标解码必须经 XImageCache 登记（Δ=%d）",
                 countAfter - countBefore);
    /* ④ 命中/触发链不动：图标在场不改变命中，点击格位仍触发。 */
    {
        XPoint pos;
        XMouseEvent me;
        s_leActionTrig = 0;
        XObject_connect((XObject*)action,
                          (size_t)XAction_triggered_signal(NULL, true),
                          (XObject*)action, xle_slotActionTriggered,
                          XConnectionType_Direct);
        XPoint_init(&pos, W - 8, H / 2);
        XMouseEvent_init(&me, XEVENT_TYPE_MOUSE_BUTTON_PRESS,
                         XMouseButton_LeftButton,
                         XKeyboardModifier_NoModifier, pos);
        XObject_event_base((XObject*)withIcon, (XEvent*)&me);
        XQ_EQ_I64(s_leActionTrig, 1);
    }

    XClassDelete((XClass*)gWith);
    XClassDelete((XClass*)gWithout);
    XClassDelete((XClass*)gBoth);
    XClassDelete((XClass*)action);
    XClassDelete((XClass*)actionBoth);
    XClassDelete((XClass*)withIcon);
    XClassDelete((XClass*)without);
    XClassDelete((XClass*)withBoth);
    XClassDelete((XClass*)hostWith);
    XClassDelete((XClass*)hostWithout);
    XClassDelete((XClass*)hostBoth);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    /* 收自己的账：测试自建的 /tmp 图标与缓存条目还到基线（泄漏门）。 */
    remove(iconPath);
    XImageCache_invalidate(iconPath, NULL);
}

/**
 * @brief      无 iconPath 仍画 iconText 文本（回落 affordance 不回潮）。
 * @details    Qt 侧 action 无图标时 QLineEditIconButton 只画空图标；
 *             本库既有口径是 iconText 文本回落——本锁把「无路径 ⇒ 文本」
 *             钉死，图标通道接线后不得把无路径的 action 画成空。
 */
XQ_TEST(XLineEdit, actionIconTextFallbackWithoutPath)
{
    XWidget* hostText = XWidget_create(NULL, 0);
    XWidget* hostPlain = XWidget_create(NULL, 0);
    XLineEdit* withText;
    XLineEdit* plain;
    XAction* action = NULL;
    XImage* gText;
    XImage* gPlain;
    int sx0;
    int sx1;
    int sy0;
    int sy1;
    int diffSlot;
    const int W = 200;
    const int H = 24;

    XQ_REQUIRE(hostText != NULL && hostPlain != NULL);
    withText = xle_makeActionEdit(hostText, W, H);
    plain = xle_makeActionEdit(hostPlain, W, H);
    XQ_REQUIRE(withText != NULL && plain != NULL);
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "");
    XQ_REQUIRE(action != NULL);
    XAction_setIconText_2(action, "A"); /* 无 iconPath，只有文本。 */
    XLineEdit_addAction(withText, action, XLineEditActionPosition_Trailing);

    XWidget_show(hostText);
    XWidget_show(hostPlain);
    gPlain = XWidget_grab((XWidget*)plain);
    XQ_REQUIRE(gPlain != NULL);
    gText = XWidget_grab((XWidget*)withText);
    XQ_REQUIRE(gText != NULL);

    xle_actionSlotRect(W, H, &sx0, &sx1, &sy0, &sy1);
    diffSlot = xle_regionDiff(gText, gPlain, sx0, sy0, sx1, sy1);
    XQ_CHECK_MSG(diffSlot > 0,
                 "无 iconPath 必须回落画 iconText（格位差异 %d）", diffSlot);

    XClassDelete((XClass*)gText);
    XClassDelete((XClass*)gPlain);
    XClassDelete((XClass*)action);
    XClassDelete((XClass*)withText);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)hostText);
    XClassDelete((XClass*)hostPlain);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
}

/**
 * @brief      图标加载失败回落文本且不崩（fail-open 到既有 affordance）。
 * @details    iconPath 指向不存在的文件 ⇒ XImage_load_2 失败（并按
 *             QImage::load 口径把目标置空，XImage.c 失败分支）⇒ 绘制
 *             必须回落 iconText 文本（不空格位、不崩），且失败加载不得
 *             向 XImageCache 登记（缓存只收成功解码，XImage.c 仅
 *             result 为真才 insert）。 */
XQ_TEST(XLineEdit, actionIconLoadFailureFallsBack)
{
    XWidget* hostBad = XWidget_create(NULL, 0);
    XWidget* hostPlain = XWidget_create(NULL, 0);
    XLineEdit* withBad;
    XLineEdit* plain;
    XAction* action = NULL;
    XImage* gBad;
    XImage* gPlain;
    size_t cacheBytes;
    int countBefore;
    int countAfter;
    int sx0;
    int sx1;
    int sy0;
    int sy1;
    int diffSlot;
    const int W = 200;
    const int H = 24;
    const char* missing = "/tmp/xle_action_missing.xpm";

    XQ_REQUIRE(hostBad != NULL && hostPlain != NULL);
    /* 保证目标确实不存在（上轮残留则先删）。 */
    remove(missing);
    XImageCache_invalidate(missing, NULL);
    XImageCache_stats(&cacheBytes, &countBefore);

    withBad = xle_makeActionEdit(hostBad, W, H);
    plain = xle_makeActionEdit(hostPlain, W, H);
    XQ_REQUIRE(withBad != NULL && plain != NULL);
    action = XAction_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, NULL, "");
    XQ_REQUIRE(action != NULL);
    XAction_setIcon_2(action, missing);   /* 指向不存在的文件。 */
    XAction_setIconText_2(action, "F");
    XLineEdit_addAction(withBad, action, XLineEditActionPosition_Trailing);

    XWidget_show(hostBad);
    XWidget_show(hostPlain);
    gPlain = XWidget_grab((XWidget*)plain);
    XQ_REQUIRE(gPlain != NULL);
    gBad = XWidget_grab((XWidget*)withBad); /* 加载失败 + 回落：不得崩。 */
    XQ_REQUIRE(gBad != NULL);

    xle_actionSlotRect(W, H, &sx0, &sx1, &sy0, &sy1);
    diffSlot = xle_regionDiff(gBad, gPlain, sx0, sy0, sx1, sy1);
    XQ_CHECK_MSG(diffSlot > 0,
                 "加载失败必须回落画 iconText（格位差异 %d）", diffSlot);
    /* 失败加载不得入缓存（XImage.c 仅解码成功才 insert）。 */
    XImageCache_stats(&cacheBytes, &countAfter);
    XQ_CHECK_MSG(countAfter - countBefore == 0,
                 "加载失败不得向 XImageCache 登记（Δ=%d）",
                 countAfter - countBefore);

    XClassDelete((XClass*)gBad);
    XClassDelete((XClass*)gPlain);
    XClassDelete((XClass*)action);
    XClassDelete((XClass*)withBad);
    XClassDelete((XClass*)plain);
    XClassDelete((XClass*)hostBad);
    XClassDelete((XClass*)hostPlain);
    XCoreApplication_sendPostedEvents(NULL, XEVENT_TYPE_DEFERRED_DELETE);
    XImageCache_invalidate(missing, NULL);
}

#endif /* XWIDGET_ON && XLINEEDIT_ON */
