/* xgui_demo_apitest_dialogs.c —— 控件 API 测试族：dialogs。
 *
 * 覆盖控件（对标 Qt 6.8.3）：XDialog（QDialog）/ XDialogButtonBox
 * （QDialogButtonBox）/ XMessageBox（QMessageBox）/ XInputDialog
 * （QInputDialog）/ XFileDialog（QFileDialog）/ XColorDialog
 * （QColorDialog）/ XProgressDialog（QProgressDialog）/ XWizard +
 * XWizardPage（QWizard + QWizardPage）。
 *
 * 测试口径（见 xgui_demo_apitest.h 契约）：
 *  - 属性 setter/getter 往返一致；Qt 6.8.3 文档默认值确定的直接断言，
 *    出处不确定的写注释不硬断言（防误报）；语义以本库头文件注释为准，
 *    与 Qt 冲突处在断言注释与本文件尾注中如实记录；
 *  - 信号断言：XDialog族经 XObject_event_base 直发合成键盘事件（与真实
 *    输入同路径）或 XAbstractButton_click 程序化点击（clicked→角色信号
 *    链路），直发型信号按头文件注明"手动触发供测试"口径直调信号函数；
 *  - 无头语义：控件不 show 也可调绝大多数 API；不调用 exec() 与
 *    information/warning/critical/question/about/getText/getInt/
 *    getDouble/getItem/getColor 等静态便捷函数——demo 以 --apitest 运行时
 *    存在 XCoreApplication 实例，这些入口会进入模态事件循环阻塞测试进程
 *    （见 XDialog_exec 的 WaitForMoreEvents 循环与 XInputDialog.h @note）；
 *    **唯一例外**：XFileDialog 静态入口「取消保留出参」契约（5b 小节）
 *    必须走真实模态 exec 才能观察 GUI 路径，故用 30ms 定时器在 exec 帧内
 *    改选过滤器 + 点取消，并挂 3s 兜底 reject——无人工输入、收口失效时
 *    判失败而非挂死；
 *  - 视觉边界：只断言 API 状态与几何/可见性事实，渲染效果由主线亲验。
 *
 * 【Qt 对齐偏差备忘（详见各断言注释与提交 notes）】
 *  - XDialog 默认 modal=false（对齐 QDialog::modal 默认；exec 路径显式
 *    模态化）；setSizeGripEnabled(true) 真嵌入 XSizeGrip 子控件
 *    （qdialog.cpp:1019-1049），isSizeGripEnabled 以子控件存在性为准；
 *  - XColorDialog 接受（accept/done(Accepted)）前 selectedColor 为无效色
 *    （qcolordialog.cpp:2298-2316，本机探针 C0）；customCount 恒 16
 *    （qplatformdialoghelper.cpp:362-365）；customColor/standardColor
 *    越界返回不透明白有效色（同文件 :367-371/:392-396）；色表进程级共享
 *    对齐 Qt static 语义；
 *  - XProgressDialog::setRange(min>max) 把 max 钳到 min（qprogressbar.cpp:
 *    315-327，本机探针 min==max）；value 缺省与 reset/cancel 后为
 *    minimum-1 忙态哨兵（qprogressbar.cpp:220-228/277-294）；
 *  - XInputDialog 整数范围默认 0..99、浮点范围默认 0.0..99.99
 *    （qinputdialog.cpp:786-830/894-940，本机探针 I0）；
 *  - XWizard titleFormat/subTitleFormat 默认 2=AutoText（本机 Qt 6.8.3
 *    实测）；按钮集合构造即预建（含 HelpButton，qwidget.cpp 帮助按钮仅
 *    切显隐，qwizard.cpp:661-664）；buttonText 缺省返回本地化标准文本，
 *    显式 setButtonText(which,"") 才为空串；
 *  - XErrorMessage 的 pending 队列按 qerrormessage.cpp:343-347/398-405
 *    实现：显示中 showMessage 只入队、空串短路、done 弹出下一条。
 */
#include "xgui_demo_apitest.h"
#include "XMemory.h"
#include "XObject_Protected.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "XObject.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XCoreApplication.h" /* 静态入口 GUI 取消用例：收尾排空 DeferredDelete。 */
#include "XThreadData.h"      /* 静态入口 GUI 取消用例：复位宿主遗留 quit 标记。 */

/* 容器头自带 X*_ON 内部门禁，无条件包含安全。 */
#include "XString.h"
#include "XStringList.h"
#include "XVector.h"
#include "XByteArray.h"

#if XGUIAPPLICATION_ON
#include "XApplication.h"
#endif
#if XWIDGET_ON
#include "XWidget.h"
#endif
#if XWIDGET_ON && XABSTRACTBUTTON_ON
#include "XAbstractButton.h"
#endif
#if XWIDGET_ON && XCOMBOBOX_ON
#include "XComboBox.h" /* 静态入口 GUI 取消用例：模态框内过滤器下拉（findChild 目标）。 */
#endif
#if XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON
#include "XPushButton.h"
#endif
#if XWIDGET_ON && XDIALOG_ON
#include "XDialog.h"
#endif
#if XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON
#include "XDialogButtonBox.h"
#endif
#if XWIDGET_ON && XPROGRESSBAR_ON
#include "XProgressBar.h"
#endif
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
#include "XLabel.h"
#endif
#if XWIDGET_ON && XDIALOG_ON && XDIALOGBUTTONBOX_ON && XPUSHBUTTON_ON && XLABEL_ON && XMESSAGEBOX_ON
#include "XMessageBox.h"
#if XCHECKBOX_ON
#include "XCheckBox.h"
#endif
#include "XImage.h"
#include "XIcon.h"
#endif
#if XWIDGET_ON && XDIALOG_ON
#include "XInputDialog.h"
#include "XFileDialog.h"
#include "XColorDialog.h"
#include "XProgressDialog.h"
#endif
#if XWIDGET_ON && XDIALOG_ON && XERRORMESSAGE_ON
#include "XErrorMessage.h"
#endif
#if XWIDGET_ON && XCALENDARWIDGET_ON
#include "XCalendarWidget.h"
#endif
#include "XDir.h" /* setFilter 位集断言用 XDir_Dirs/XDir_Files（自带
                   * XFILE_ON/XDIR_ON 内部门禁）。 */
#if XWIDGET_ON && XDIALOG_ON && XWIZARD_ON
#include "XWizard.h"
#endif

#if XWIDGET_ON && XDIALOG_ON

/* 按钮型槽位载荷在 XABSTRACTBUTTON_ON=0 的裁剪配置下仍可声明为不透明
 * 指针（对应小节已被裁剪，不参与断言）。 */
struct XAbstractButton;

/* ==================== 信号记录器（对标 QSignalSpy 的最小等价物） ==================== */

/** @brief 对话框族信号计数与最近载荷（跨小节复用，节首 reset）。 */
typedef struct DlgSigRec
{
    int accepted;              /**< XDialog::accepted 次数。 */
    int rejected;              /**< XDialog::rejected 次数。 */
    int finished;              /**< XDialog::finished 次数。 */
    int lastFinishedResult;    /**< 最近一次 finished(result) 载荷。 */
    char order[8];             /**< XDialog 发射顺序（'F'/'A'/'R'）。 */
    int orderLen;              /**< order 已写入长度。 */
    int boxAccepted;           /**< XDialogButtonBox::accepted 次数。 */
    int boxRejected;           /**< XDialogButtonBox::rejected 次数。 */
    int boxHelp;               /**< XDialogButtonBox::helpRequested 次数。 */
    int boxClicked;            /**< XDialogButtonBox::clicked(button) 次数。 */
    const XAbstractButton* lastBoxClicked; /**< 最近一次盒 clicked 载荷按钮。 */
    char boxOrder[8];          /**< 盒发射顺序（'C'=clicked，'A'/'R'/'H'
                                    =accepted/rejected/helpRequested）。 */
    int boxOrderLen;           /**< boxOrder 已写入长度。 */
    int msgButtonClicked;      /**< XMessageBox::buttonClicked 次数。 */
    const XAbstractButton* lastMsgButton;  /**< 最近一次消息框 buttonClicked 载荷。 */
    int currentIdChanged;      /**< XWizard::currentIdChanged 次数。 */
    int lastCurrentId;         /**< 最近一次 currentIdChanged(index) 载荷。 */
    int pageAdded;             /**< XWizard::pageAdded 次数。 */
    int pageRemoved;           /**< XWizard::pageRemoved 次数。 */
    int canceled;              /**< XProgressDialog::canceled 次数。 */
    int textValueChanged;      /**< XInputDialog::textValueChanged 次数。 */
    char lastTextValue[64];    /**< 最近一次 textValueChanged 文本载荷。 */
    int intValueChanged;       /**< XInputDialog::intValueChanged 次数。 */
    int lastIntValue;          /**< 最近一次 intValueChanged 载荷。 */
    int doubleValueChanged;    /**< XInputDialog::doubleValueChanged 次数。 */
    double lastDoubleValue;    /**< 最近一次 doubleValueChanged 载荷。 */
    int completeChanged;       /**< XWizardPage::completeChanged 次数。 */
    int fileSelected;          /**< XFileDialog::fileSelected 次数。 */
    int filesSelected;         /**< XFileDialog::filesSelected 次数。 */
    int currentChanged;        /**< XFileDialog::currentChanged 次数。 */
    int directoryEntered;      /**< XFileDialog::directoryEntered 次数。 */
    int filterSelected;        /**< XFileDialog::filterSelected 次数。 */
    int currentColorChanged;   /**< XColorDialog::currentColorChanged 次数。 */
    XColor lastColor;          /**< 最近一次颜色信号载荷。 */
    int colorSelected;         /**< XColorDialog::colorSelected 次数。 */
    int openColorFired;        /**< open_2 所连接收槽触发次数。 */
    XColor openColorPayload;   /**< open_2 所连接收槽最近载荷。 */
    int calSelectionChanged;   /**< XCalendarWidget::selectionChanged 次数。 */
} DlgSigRec;

static DlgSigRec g_dlgSig;

static void dlg_sig_reset(void)
{
    XMemset(&g_dlgSig, 0, sizeof(g_dlgSig));
}

/** @brief 信号载荷 XString* 借用拷贝进记录器（载荷由发射方释放）。 */
static void dlg_sig_storeText(const XString* text)
{
    const char* utf8 = text ? xapi_u8(text) : NULL;
    if (!utf8) utf8 = "";
    snprintf(g_dlgSig.lastTextValue, sizeof(g_dlgSig.lastTextValue), "%s",
             utf8);
}

/* ==================== 槽函数（void f(XObject*, XVarList*) 定式） ==================== */

static void dlg_acceptedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.accepted;
    if (g_dlgSig.orderLen < (int)sizeof(g_dlgSig.order) - 1)
        g_dlgSig.order[g_dlgSig.orderLen++] = 'A';
}

static void dlg_rejectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.rejected;
    if (g_dlgSig.orderLen < (int)sizeof(g_dlgSig.order) - 1)
        g_dlgSig.order[g_dlgSig.orderLen++] = 'R';
}

static void dlg_finishedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, result);
    ++g_dlgSig.finished;
    g_dlgSig.lastFinishedResult = result;
    if (g_dlgSig.orderLen < (int)sizeof(g_dlgSig.order) - 1)
        g_dlgSig.order[g_dlgSig.orderLen++] = 'F';
}

static void dlg_boxAcceptedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.boxAccepted;
    if (g_dlgSig.boxOrderLen < (int)sizeof(g_dlgSig.boxOrder) - 1)
        g_dlgSig.boxOrder[g_dlgSig.boxOrderLen++] = 'A';
}

static void dlg_boxRejectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.boxRejected;
    if (g_dlgSig.boxOrderLen < (int)sizeof(g_dlgSig.boxOrder) - 1)
        g_dlgSig.boxOrder[g_dlgSig.boxOrderLen++] = 'R';
}

static void dlg_boxHelpSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.boxHelp;
    if (g_dlgSig.boxOrderLen < (int)sizeof(g_dlgSig.boxOrder) - 1)
        g_dlgSig.boxOrder[g_dlgSig.boxOrderLen++] = 'H';
}

static void dlg_boxClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XAbstractButton*, button);
    ++g_dlgSig.boxClicked;
    g_dlgSig.lastBoxClicked = button;
    if (g_dlgSig.boxOrderLen < (int)sizeof(g_dlgSig.boxOrder) - 1)
        g_dlgSig.boxOrder[g_dlgSig.boxOrderLen++] = 'C';
}

static void dlg_msgButtonClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XAbstractButton*, button);
    ++g_dlgSig.msgButtonClicked;
    g_dlgSig.lastMsgButton = button;
}

static void dlg_currentIdChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, index);
    ++g_dlgSig.currentIdChanged;
    g_dlgSig.lastCurrentId = index;
}

static void dlg_pageAddedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.pageAdded;
}

static void dlg_pageRemovedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.pageRemoved;
}

static void dlg_canceledSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.canceled;
}

static void dlg_textValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XString*, text);
    ++g_dlgSig.textValueChanged;
    dlg_sig_storeText(text);
}

static void dlg_intValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, int, value);
    ++g_dlgSig.intValueChanged;
    g_dlgSig.lastIntValue = value;
}

static void dlg_doubleValueChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, double, value);
    ++g_dlgSig.doubleValueChanged;
    g_dlgSig.lastDoubleValue = value;
}

static void dlg_completeChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.completeChanged;
}

static void dlg_fileSelectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args; /* XString* 载荷由发射方 del 回调释放。 */
    ++g_dlgSig.fileSelected;
}

static void dlg_filesSelectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args; /* XStringList* 载荷由发射方 del 回调释放。 */
    ++g_dlgSig.filesSelected;
}

static void dlg_currentChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.currentChanged;
}

static void dlg_directoryEnteredSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.directoryEntered;
}

static void dlg_filterSelectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.filterSelected;
}

static void dlg_colorChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XColor, color);
    ++g_dlgSig.currentColorChanged;
    g_dlgSig.lastColor = color;
}

static void dlg_colorSelectedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XColor, color);
    ++g_dlgSig.colorSelected;
    g_dlgSig.lastColor = color;
}

/** @brief open_2 承载的接收槽（对标 QColorDialog::open(receiver,
 *         member) 连 colorSelected 后 member 的形态）。 */
static void dlg_openColorSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    XVarList_args_1(args, XColor, color);
    ++g_dlgSig.openColorFired;
    g_dlgSig.openColorPayload = color;
}

/** @brief XCalendarWidget::selectionChanged 计数槽。 */
static void dlg_calSelectionChangedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver; (void)args;
    ++g_dlgSig.calSelectionChanged;
}

/* ==================== 小工具 ==================== */

/** @brief 键盘按下合成事件直发（与真实输入同路径；对标
 *         QDialog::keyPressEvent 等按键处理，经 XObject_event_base）。 */
static void dlg_injectKeyPress(XWidget* target, int key)
{
    XKeyEvent kev;
    XKeyEvent_init(&kev, XEVENT_TYPE_KEY_PRESS, key, 0);
    XObject_event_base((XObject*)target, (XEvent*)&kev);
}

/** @brief 取 XString 副本内容并释放副本，与期望串比对。 */
static bool dlg_str_eq_take(XString* s, const char* want)
{
    bool eq;
    if (!s) return want && want[0] == '\0';
    eq = (want != NULL) && (strcmp(xapi_u8(s), want) == 0);
    XClassDelete((XClass*)s);
    return eq;
}

/** @brief 构造单元素 XStringList（元素为 XString 值存储，push 后释放源）。 */
static XStringList* dlg_make_list1(const char* a)
{
    XStringList* list = XStringList_create();
    XString* s = a ? XString_create_utf8(a) : XString_create();
    if (list && s) XStringList_push_back_move_base((XVector*)list, s);
    if (s) XClassDelete((XClass*)s);
    return list;
}

/** @brief 构造两元素 XStringList。 */
static XStringList* dlg_make_list2(const char* a, const char* b)
{
    XStringList* list = XStringList_create();
    XString* s;
    s = a ? XString_create_utf8(a) : XString_create();
    if (list && s) XStringList_push_back_move_base((XVector*)list, s);
    if (s) XClassDelete((XClass*)s);
    s = b ? XString_create_utf8(b) : XString_create();
    if (list && s) XStringList_push_back_move_base((XVector*)list, s);
    if (s) XClassDelete((XClass*)s);
    return list;
}

/** @brief 列表元素数（空表安全）。 */
static int dlg_list_count(const XStringList* list)
{
    if (!list) return -1;
    return (int)XStringList_size_base((const XContainer*)list);
}

/** @brief 列表第 i 个元素内容与期望串比对（空表/越界安全）。 */
static bool dlg_list_at_eq(const XStringList* list, int i, const char* want)
{
    XString* e;
    if (!list || i < 0 ||
        i >= (int)XStringList_size_base((const XContainer*)list)) {
        return (want == NULL);
    }
    e = (XString*)XStringList_at_base((const XVector*)list, (int64_t)i);
    return e && (strcmp(xapi_u8(e), want) == 0);
}

/* ==================== 静态入口 GUI 取消出参驱动 ====================
 * [2026-11-29 file-dialog 波] Qt 6.8 静态便捷入口只在 Accepted 写
 * `QString *selectedFilter`（qfiledialog.cpp:2146-2148 getOpenFileUrl /
 * :2258-2260 getOpenFileUrls / :2489-2491 getSaveFileUrl 的赋值全在
 * `if (execResult == QDialog::Accepted)` 内）⇒ **取消时调用方传入值原样
 * 保留**。X 侧对应 `int* selectedFilterIndex`；本驱动在 exec 阻塞帧内
 * 用定时器找到当前模态 XFileDialog（XApplication_activeModalWidget），
 * 改选第二条过滤器后点取消钮收口，令断言可无人工参与地验证该契约。
 * 3s 兜底 reject 防挂死（收口失效时用例判失败而不是挂住进程）。
 * 宿主前提：本驱动只在有 XGuiApplication 的 GUI 宿主成立（demo
 * --apitest）；qt-align 无头宿主进不了 GUI 模态路径，由
 * XFileDialogAlignTest.c 的 staticStubFilterIndexConvention 锁桩约定，
 * 并在该文件登记本项（无头无法自动化，GUI 宿主由本用例兑现）。 */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON && XCOMBOBOX_ON && \
    XABSTRACTBUTTON_ON && XFILE_ON && XDIR_ON

XCLASS_DEFINE_BEGING(DlgFdCancelDriver)
XCLASS_DEFINE_EXTEND_END(DlgFdCancelDriver, XObject)

/** @brief 静态入口取消驱动状态（定时器在 exec 事件循环内推进）。 */
typedef struct DlgFdCancelDriver
{
    XObject m_base;        /**< 基类；必须是第一个成员。 */
    XTimerId m_tickId;     /**< 30ms：改选过滤器 → 点取消。 */
    XTimerId m_backstopId; /**< 3000ms：兜底 reject（防挂死）。 */
    bool m_switched;       /**< 已在模态框内改选到第二条过滤器。 */
    bool m_cancelled;      /**< 取消钮 clicked 已触发（非兜底收口）。 */
    int m_backstopHits;    /**< 兜底命中次数（期望 0）。 */
} DlgFdCancelDriver;

static void VDlgFdCancelDriver_timerEvent(XObject* self, XTimerEvent* event)
{
    DlgFdCancelDriver* d = (DlgFdCancelDriver*)self;
    XTimerId id = XTimerEvent_timerId(event);
    XWidget* modal;
    XEvent_accept((XEvent*)event);
    if (!d) return;
    if (id == d->m_backstopId) {
        ++d->m_backstopHits;
        modal = XApplication_activeModalWidget();
        if (modal) XDialog_reject((XDialog*)modal);
        return;
    }
    if (id != d->m_tickId) return;
    modal = XApplication_activeModalWidget();
    if (!modal) return; /* exec 尚未 show 到置模态：下一拍再试。 */
    if (!d->m_switched) {
        /* 改选第二条过滤器（与用户在下拉里改选走同一入口）；
         * 选中结果当场取回，证明「取消前的过滤器确实变了」——若取消
         * 路径仍写出参，写出的会是 1 而不是调用方哨兵值。 */
        XString* second = XString_create_utf8("All (*)");
        if (second) {
            XFileDialog_selectNameFilter((XFileDialog*)modal, second);
            XClassDelete((XClass*)second);
        }
        d->m_switched = dlg_str_eq_take(
            XFileDialog_selectedNameFilter((XFileDialog*)modal), "All (*)");
        return;
    }
    {
        XString name;
        XWidget* cancel;
        XString_init(&name);
        XString_assign_utf8(&name, "qt_file_dialog_cancel");
        cancel = (XWidget*)XObject_findChild(
            (XObject*)modal, &name, XFindChildOption_ChildrenRecursively);
        XClassDeinit((XClass*)&name);
        if (cancel) {
            XAbstractButton_click((XAbstractButton*)cancel);
            d->m_cancelled = true;
        }
    }
}

static XVtable* DlgFdCancelDriver_class_init(void)
{
    XVTABLE_INIT_DEFAULT(DlgFdCancelDriver)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent,
                             VDlgFdCancelDriver_timerEvent);
    return XVTABLE_DEFAULT;
}

static DlgFdCancelDriver* DlgFdCancelDriver_create(void)
{
    DlgFdCancelDriver* d = (DlgFdCancelDriver*)XMemory_malloc(
        sizeof(DlgFdCancelDriver), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!d) return NULL;
    XObject_init(&d->m_base);
    XClassGetVtable(d) = DlgFdCancelDriver_class_init();
    Set_Class_Memory(d, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(d, true);
    d->m_tickId = XTIMER_INVALID_ID;
    d->m_backstopId = XTIMER_INVALID_ID;
    d->m_switched = false;
    d->m_cancelled = false;
    d->m_backstopHits = 0;
    return d;
}

/** @brief 清掉 apitest 宿主遗留的 quit 标记（等价 QCoreApplication::exec
 *         启动时的 quitNow 复位）。
 *  @details apitest 宿主没有主事件循环；本套件前序用例 show→close 顶层
 *  对话框会触发 XGuiApplication 的 lastWindowClosed → quit。Qt 6.8 的
 *  `QCoreApplication::exit()`/`quit()` 即使在无循环时也置
 *  `QThreadData::quitNow`（qcoreapplication.cpp），而 QDialog::exec 的
 *  QEventLoop 入口见 quitNow 即返回 -1（本库 xdlg_execShouldFinish 同
 *  口径，XDialog.c:1362）⇒ 之后的模态 exec 全部首帧秒退、定时器驱动器
 *  根本不运行（实测 5b 三项均以 m_switched=false 收 3s 兜底）。
 *  真实 GUI 宿主有常驻主窗 ⇒ 不会触发 lastWindowClosed；本用例要兑现
 *  GUI 路径的取消出参契约，故在进模态前复位该标记——与
 *  QCoreApplication::exec 启动时的 `threadData->quitNow = false`
 *  （qcoreapplication.cpp:1516；本库 XCoreApplication exec 入口
 *  XCoreApplication.c:454/466/496 同款）一致，属**宿主夹具复位**，
 *  不改产品模态语义（Qt qeventloop.cpp:136 的 `if (threadData->quitNow)
 *  return -1;` 保证 quit 之后新开的 exec 同样秒退）。 */
static void dlgFdClearStaleQuit(void)
{
    XThreadData* data = XThreadData_current();
    if (data) data->m_quitNow = false;
}

/** @brief 起驱动（30ms 改选→取消 / 3000ms 兜底 reject）。
 *  @note 定时器起不来时返回 NULL（调用方**不得**再进 exec，否则无收口
 *        来源会挂死测试进程——失败按断言记，不冒险弹窗）。 */
static DlgFdCancelDriver* dlgFdCancelBegin(void)
{
    DlgFdCancelDriver* d = NULL;
    /* 宿主夹具复位必须先于 exec：见函数注（launch 前清 quitNow）。 */
    dlgFdClearStaleQuit();
    d = DlgFdCancelDriver_create();
    if (!d) return NULL;
    d->m_tickId = XObject_startTimer((XObject*)d, 30, XTimerType_CoarseTimer);
    d->m_backstopId = XObject_startTimer((XObject*)d, 3000,
                                         XTimerType_CoarseTimer);
    if (d->m_tickId == XTIMER_INVALID_ID ||
        d->m_backstopId == XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)d, d->m_tickId);
        XObject_killTimer((XObject*)d, d->m_backstopId);
        XClassDelete((XClass*)d);
        return NULL;
    }
    return d;
}

/** @brief 停驱动；返回其统计（借用指针在返回前已释放，统计按值拷出）。 */
static void dlgFdCancelEnd(DlgFdCancelDriver* d)
{
    if (!d) return;
    XObject_killTimer((XObject*)d, d->m_tickId);
    XObject_killTimer((XObject*)d, d->m_backstopId);
    XClassDelete((XClass*)d);
}

#endif /* XAPPLICATION_ON && XGUIAPPLICATION_ON && XCOMBOBOX_ON &&
          XABSTRACTBUTTON_ON && XFILE_ON && XDIR_ON */

#endif /* XWIDGET_ON && XDIALOG_ON */

/* ==================== 入口 ==================== */

int xapi_dialogs_run(void)
{
    int failures = 0;

#if XWIDGET_ON && XDIALOG_ON

    /* ================================================================
     * 1. XDialog（对标 QDialog）：modal/result/accept/reject/done/open
     *    与 Escape→reject 键盘路径。
     *    注：exec() 为阻塞事件循环（XDialog_exec 内 WaitForMoreEvents
     *    自旋直到 done()），无头测试不调用；其模态语义由回归/autotest
     *    覆盖。
     * ================================================================ */
    {
        XDialog* dlg = XDialog_create(NULL, 0);
        XKeyEvent kev;
        if (!dlg) {
            XAPI_EXPECT(0, "XDialog 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 默认值（Qt 6.8 QDialog 构造默认） ---- */
            XAPI_EXPECT(!XDialog_isModal(dlg),
                        "XDialog 默认 modal=false（P2 批次对齐 Qt QDialog::modal 默认）");
            XAPI_EXPECT(XDialog_result(dlg) == 0,
                        "XDialog 默认 result=0（对标 QDialog 构造后 result() 为 0）");
            XAPI_EXPECT(!XDialog_isSizeGripEnabled(dlg),
                        "XDialog 默认 sizeGripEnabled=false（对标 QDialog::sizeGripEnabled 默认 false）");

            /* ---- 属性 setter/getter 往返 ---- */
            XDialog_setResult(dlg, 7);
            XAPI_EXPECT(XDialog_result(dlg) == 7,
                        "setResult(7)→result()==7（对标 QDialog::setResult/result 往返）");
            XDialog_setResult(dlg, 0);
            XDialog_setModal(dlg, false);
            XAPI_EXPECT(!XDialog_isModal(dlg),
                        "setModal(false)→isModal()==false（对标 QDialog::setModal/isModal 往返）");
            XDialog_setModal(dlg, true);
            XAPI_EXPECT(XDialog_isModal(dlg),
                        "setModal(true) 回读往返一致（对标 QDialog::setModal）");
            XDialog_setSizeGripEnabled(dlg, true);
            XAPI_EXPECT(XDialog_isSizeGripEnabled(dlg),
                        "setSizeGripEnabled(true) 回读（对标 QDialog::setSizeGripEnabled：真嵌入 XSizeGrip 子控件，isSizeGripEnabled 以子控件存在性为准，qdialog.cpp:1008-1049）");
            XDialog_setSizeGripEnabled(dlg, false);

            /* ---- 信号装配（sender==receiver 自连定式） ---- */
            XObject_connect((XObject*)dlg,
                              XSignal(XDialog_accepted_signal),
                              (XObject*)dlg, dlg_acceptedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)dlg,
                              XSignal(XDialog_rejected_signal),
                              (XObject*)dlg, dlg_rejectedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)dlg,
                              XSignal(XDialog_finished_signal),
                              (XObject*)dlg, dlg_finishedSlot,
                              XConnectionType_Direct);

            /* ---- accept：result=Accepted(1) + accepted/finished ---- */
            XWidget_show((XWidget*)dlg);
            XDialog_accept(dlg);
            XAPI_EXPECT(XDialog_result(dlg) == 1,
                        "accept() 后 result==1（对标 QDialog::Accepted==1）");
            XAPI_EXPECT(g_dlgSig.accepted == 1 && g_dlgSig.finished == 1 &&
                        g_dlgSig.lastFinishedResult == 1,
                        "accept() 发射 accepted + finished(1)（对标 QDialog::accept 的信号组）");
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)dlg),
                        "accept() 后对话框隐藏（对标 QDialog::done 内部 hide）");
            XAPI_EXPECT(g_dlgSig.orderLen == 2 &&
                        g_dlgSig.order[0] == 'A' && g_dlgSig.order[1] == 'F',
                        "accept 发射顺序 accepted 先于 finished（对标 Qt 6.8.3 QDialog::done qdialog.cpp:617-625：先按结果码发射 accepted/rejected，最后发射 finished(result)）");

            /* ---- reject：result=0 + rejected/finished(0) ---- */
            dlg_sig_reset();
            XWidget_show((XWidget*)dlg);
            XDialog_reject(dlg);
            XAPI_EXPECT(XDialog_result(dlg) == 0 && g_dlgSig.rejected == 1 &&
                        g_dlgSig.lastFinishedResult == 0 &&
                        g_dlgSig.finished == 1,
                        "reject() 后 result==0 并发射 rejected + finished(0)（对标 QDialog::reject）");

            /* ---- done(自定义码)：只发 finished，隐藏 ---- */
            dlg_sig_reset();
            XWidget_show((XWidget*)dlg);
            XDialog_done(dlg, 3);
            XAPI_EXPECT(XDialog_result(dlg) == 3 && g_dlgSig.finished == 1 &&
                        g_dlgSig.lastFinishedResult == 3 &&
                        g_dlgSig.accepted == 0 && g_dlgSig.rejected == 0,
                        "done(3) 设自定义结果码且只发射 finished(3)（对标 QDialog::done(r)）");
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)dlg),
                        "done() 后对话框隐藏（对标 QDialog::done → hide）");

            /* ---- open：显示 + 临时窗口模态，不进本地事件循环 ---- */
            /* 对标 Qt 6.8.3 QDialog::open（qdialog.cpp:509-526）：显示
             * 期间临时切换窗口模态（windowModality==WindowModal），不
             * 改 modal 属性（保持 open 前值——phase31 此前 setModal
             * (true) 往返测试已把 modal 置 true 且未复位，open 后仍应
             * 为 true）；关闭时恢复原模态值。 */
            {
                bool modalBefore = XDialog_isModal(dlg);
                XDialog_open(dlg);
                XAPI_EXPECT(XWidget_isVisible((XWidget*)dlg) &&
                            XWidget_windowModality((XWidget*)dlg) ==
                                XWindowModality_WindowModal &&
                            XDialog_isModal(dlg) == modalBefore,
                            "open() 显示并临时置窗口模态、modal 属性保持 open 前值（对标 QDialog::open 显示+WindowModal、无嵌套 exec）");
                XDialog_reject(dlg); /* 收起并恢复原模态值。 */
                XAPI_EXPECT(XWidget_windowModality((XWidget*)dlg) ==
                                XWindowModality_ApplicationModal,
                            "open 关闭后恢复原窗口模态（resetModalitySetByOpen；原值即 setModal(true) 同步的 ApplicationModal，对标 qwidget.cpp:11440-11445）");
            }
            XAPI_EXPECT(XWidget_windowModality((XWidget*)dlg) ==
                            XWindowModality_ApplicationModal,
                        "open 关闭后恢复原窗口模态（原值=ApplicationModal，setModal(true) 属性自洽同步）");

            /* ---- Escape 键 → reject（合成键盘事件直发） ---- */
            dlg_sig_reset();
            XWidget_show((XWidget*)dlg);
            XKeyEvent_init(&kev, XEVENT_TYPE_KEY_PRESS, (int)XKey_Escape, 0);
            XObject_event_base((XObject*)dlg, (XEvent*)&kev);
            XAPI_EXPECT(XDialog_result(dlg) == 0 && g_dlgSig.rejected == 1 &&
                        !XWidget_isVisible((XWidget*)dlg),
                        "Escape 键触发 reject（对标 QDialog::keyPressEvent 的 Esc→reject，XObject_event_base 直发同真实输入）");

            /* ---- 非 Esc 按键不关窗（边界） ---- */
            XWidget_show((XWidget*)dlg);
            XKeyEvent_init(&kev, XEVENT_TYPE_KEY_PRESS, (int)XKey_A, 0);
            XObject_event_base((XObject*)dlg, (XEvent*)&kev);
            XAPI_EXPECT(g_dlgSig.rejected == 1 &&
                        XWidget_isVisible((XWidget*)dlg),
                        "普通按键不触发 reject（对标 QDialog 非 Esc 分支 ignore 沿父链传播）");
            XDialog_reject(dlg); /* 收尾，解除模态登记。 */

            /* ---- NULL 边界（文档化 NULL 安全） ---- */
            XAPI_EXPECT(XDialog_result(NULL) == 0 && !XDialog_isModal(NULL) &&
                        !XDialog_isSizeGripEnabled(NULL),
                        "NULL 入参 getter 安全（文档化：result/isModal/isSizeGripEnabled(NULL) 返回 0/false）");

            XClassDelete(dlg);
        }
    }

    /* ---- exec()/静态便捷入口：模态阻塞不在此测（见文件头口径）。
     * 对标 QDialog::exec 的返回值语义由 XDialog_exec 实现自证：
     * while(m_inExec) 循环 + return m_result，与 Qt 语义一致。 ---- */

#endif /* XWIDGET_ON && XDIALOG_ON */

#if XWIDGET_ON && XDIALOG_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON

    /* ================================================================
     * 2. XDialogButtonBox（对标 QDialogButtonBox）：角色/标准按钮/
     *    成员管理与角色→信号中继。
     * ================================================================ */
    {
        XDialogButtonBox* box = XDialogButtonBox_create(NULL, 0);
        XPushButton* custom1;
        XPushButton* custom2;
        XPushButton* okBtn;
        XPushButton* cancelBtn;
        const XVector* members;
        if (!box) {
            XAPI_EXPECT(0, "XDialogButtonBox 堆构造成功");
        } else {
            dlg_sig_reset();
            custom1 = XPushButton_create(NULL, 0);
            custom2 = XPushButton_create(NULL, 0);

            /* ---- 默认值 ---- */
            XAPI_EXPECT(XDialogButtonBox_orientation(box) == 1,
                        "按钮盒默认方向=水平(1)（对标 QDialogButtonBox orientation 默认 Qt::Horizontal）");
            XAPI_EXPECT(!XDialogButtonBox_centerButtons(box),
                        "按钮盒默认不居中（对标 QDialogButtonBox 默认右对齐布局）");

            /* ---- 方向/居中往返 ---- */
            XDialogButtonBox_setOrientation(box, 2);
            XAPI_EXPECT(XDialogButtonBox_orientation(box) == 2,
                        "setOrientation(2)→orientation()==2（对标 Qt::Vertical 数值）");
            XDialogButtonBox_setOrientation(box, 1);
            XDialogButtonBox_setCenterButtons(box, true);
            XAPI_EXPECT(XDialogButtonBox_centerButtons(box),
                        "setCenterButtons(true) 回读（对标 QDialogButtonBox::setCenterButtons/centerButtons）");
            XDialogButtonBox_setCenterButtons(box, false);

            /* ---- addButton(控件, 角色) / buttonRole ---- */
            XDialogButtonBox_addButton(box, (XAbstractButton*)custom1,
                                       XDialogButtonBoxRole_ActionRole);
            members = XDialogButtonBox_buttons(box);
            XAPI_EXPECT(members != NULL &&
                        (int)XVector_size_base((const XContainer*)members) == 1,
                        "addButton(button, role) 后成员数==1（对标 QDialogButtonBox::addButton）");
            XAPI_EXPECT(XDialogButtonBox_buttonRole(
                            box, (XAbstractButton*)custom1) ==
                        XDialogButtonBoxRole_ActionRole,
                        "buttonRole(成员)==ActionRole（对标 buttonRole 返回 addButton 登记的角色）");
            XAPI_EXPECT(XDialogButtonBox_buttonRole(
                            box, (XAbstractButton*)custom2) ==
                        XDialogButtonBoxRole_InvalidRole,
                        "buttonRole(非成员)==InvalidRole(-1)（对标 QDialogButtonBox::buttonRole）");

            /* ---- addButton(文本, 角色)：创建按钮 ---- */
            XClassDelete((XWidget*)custom2); /* 探针按钮即测即毁。 */
            custom2 = XDialogButtonBox_addButton_2(
                box, "自定义帮助", XDialogButtonBoxRole_HelpRole);
            XAPI_EXPECT(custom2 != NULL,
                        "addButton_2(文本, HelpRole) 创建按钮非空（对标 addButton(QString, role) 创建 QPushButton）");
            members = XDialogButtonBox_buttons(box);
            XAPI_EXPECT(members != NULL &&
                        (int)XVector_size_base((const XContainer*)members) == 2,
                        "addButton_2 后成员数==2（对标 addButton(QString, role) 追加）");
            XAPI_EXPECT(XDialogButtonBox_buttonRole(
                            box, (XAbstractButton*)custom2) ==
                        XDialogButtonBoxRole_HelpRole,
                        "addButton_2 按钮角色==HelpRole（对标角色登记）");

            /* ---- addButton(标准按钮) + standardButton/button 反查 ---- */
            okBtn = XDialogButtonBox_addButton_3(
                box, XDialogButtonBoxStandard_Ok);
            XAPI_EXPECT(okBtn != NULL &&
                        XDialogButtonBox_standardButton(
                            box, (XAbstractButton*)okBtn) ==
                        XDialogButtonBoxStandard_Ok,
                        "addButton_3(Ok) 创建且 standardButton 反查==Ok（对标 addButton(StandardButton)/standardButton）");
            XAPI_EXPECT(XDialogButtonBox_button(
                            box, XDialogButtonBoxStandard_Ok) == okBtn,
                        "button(Ok) 反查到同一颗按钮（对标 QDialogButtonBox::button(StandardButton)）");

            /* ---- setStandardButtons 重建 + 位掩码往返 ----
             * 对标 Qt 6.8.3（qdialogbuttonbox.cpp:820-830）：只删除旧
             * 标准按钮，addButton(button,role) 登记的用户按钮原样保留
             * 在盒中（custom1/custom2 不再被摘除）。 */
            XDialogButtonBox_setStandardButtons(
                box, (int)XDialogButtonBoxStandard_Ok |
                     (int)XDialogButtonBoxStandard_Cancel);
            XAPI_EXPECT(XDialogButtonBox_standardButtons(box) ==
                        ((int)XDialogButtonBoxStandard_Ok |
                         (int)XDialogButtonBoxStandard_Cancel),
                        "setStandardButtons(Ok|Cancel) 位掩码回读（对标 setStandardButtons/standardButtons）");
            members = XDialogButtonBox_buttons(box);
            XAPI_EXPECT(members != NULL &&
                        (int)XVector_size_base((const XContainer*)members) == 4,
                        "setStandardButtons 后成员数==4：旧标准按钮删除、用户按钮 custom1/custom2 保留 + 新 Ok/Cancel（对标 qdialogbuttonbox.cpp:821-830 只 qDeleteAll 标准按钮）");
            XAPI_EXPECT(XDialogButtonBox_buttonRole(
                            box, (XAbstractButton*)custom1) ==
                        XDialogButtonBoxRole_ActionRole,
                        "setStandardButtons 后用户按钮角色保留（custom1 仍为 ActionRole 成员，对标 buttonLists 不含标准表清理）");
            okBtn = XDialogButtonBox_button(box,
                                            XDialogButtonBoxStandard_Ok);
            cancelBtn = XDialogButtonBox_button(box,
                                                XDialogButtonBoxStandard_Cancel);
            XAPI_EXPECT(okBtn != NULL && cancelBtn != NULL,
                        "button(Ok)/button(Cancel) 均反查非空（对标 button(StandardButton)）");
            {
                const XString* okText = okBtn
                    ? XAbstractButton_text((XAbstractButton*)okBtn) : NULL;
                XAPI_EXPECT(okText &&
                            strcmp(xapi_u8(okText), "确定") == 0,
                            "标准按钮 Ok 文本=确定（对标 Qt 标准按钮经翻译的显示文本，本库为中文表）");
            }
            XAPI_EXPECT(XDialogButtonBox_standardButton(
                            box, (XAbstractButton*)cancelBtn) ==
                        XDialogButtonBoxStandard_Cancel,
                        "standardButton(Cancel 按钮)==Cancel（对标标准值反查）");

            /* ---- 信号中继：角色→accepted/rejected/helpRequested ----
             * custom1/custom2 在 setStandardButtons 后仍是成员（对标
             * 修复后的所有权口径），无需重新登记。 */
            XObject_connect((XObject*)box,
                              XSignal(XDialogButtonBox_accepted_signal),
                              (XObject*)box, dlg_boxAcceptedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)box,
                              XSignal(XDialogButtonBox_rejected_signal),
                              (XObject*)box, dlg_boxRejectedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)box,
                              XSignal(XDialogButtonBox_helpRequested_signal),
                              (XObject*)box, dlg_boxHelpSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)box,
                              XSignal(XDialogButtonBox_clicked_signal),
                              (XObject*)box, dlg_boxClickedSlot,
                              XConnectionType_Direct);
            XAbstractButton_click((XAbstractButton*)okBtn);
            XAPI_EXPECT(g_dlgSig.boxAccepted == 1 && g_dlgSig.boxClicked == 1 &&
                        g_dlgSig.lastBoxClicked == (XAbstractButton*)okBtn,
                        "点击 AcceptRole 按钮（确定）发射 accepted + clicked(button)（对标 QDialogButtonBox AcceptRole 点击中继）");
            XAPI_EXPECT(g_dlgSig.boxOrderLen == 2 &&
                        g_dlgSig.boxOrder[0] == 'C' &&
                        g_dlgSig.boxOrder[1] == 'A',
                        "盒信号顺序 clicked 先于 accepted（对标 qdialogbuttonbox.cpp:868-895 handleButtonClicked：先 emit clicked(button) 再按角色发射，'Can't fetch this after emitting clicked'）");
            XAbstractButton_click((XAbstractButton*)cancelBtn);
            XAPI_EXPECT(g_dlgSig.boxRejected == 1 &&
                        g_dlgSig.boxOrder[2] == 'C' &&
                        g_dlgSig.boxOrder[3] == 'R',
                        "点击 RejectRole 按钮（取消）发射 rejected 且 clicked 先行（对标 RejectRole 点击中继次序）");

            /* YesRole→accepted、NoRole→rejected（Qt 文档口径）。 */
            XDialogButtonBox_setStandardButtons(
                box, (int)XDialogButtonBoxStandard_Yes |
                     (int)XDialogButtonBoxStandard_No);
            dlg_sig_reset();
            {
                XPushButton* yesBtn =
                    XDialogButtonBox_button(box, XDialogButtonBoxStandard_Yes);
                XPushButton* noBtn =
                    XDialogButtonBox_button(box, XDialogButtonBoxStandard_No);
                XAbstractButton_click((XAbstractButton*)yesBtn);
                XAbstractButton_click((XAbstractButton*)noBtn);
                XAPI_EXPECT(g_dlgSig.boxAccepted == 1 && g_dlgSig.boxRejected == 1,
                            "点击 Yes 发射 accepted、点击 No 发射 rejected（对标 Qt 文档：YesRole→accepted、NoRole→rejected）");
            }

            /* ---- HelpRole → helpRequested ----
             * custom1 在新口径下仍是成员（ActionRole），先摘除再按
             * HelpRole 重登记，避免一钮双桥。 */
            XDialogButtonBox_removeButton(box, (XAbstractButton*)custom1);
            XDialogButtonBox_addButton(box, (XAbstractButton*)custom1,
                                       XDialogButtonBoxRole_HelpRole);
            dlg_sig_reset();
            XAbstractButton_click((XAbstractButton*)custom1);
            XAPI_EXPECT(g_dlgSig.boxHelp == 1 && g_dlgSig.boxClicked == 1 &&
                        g_dlgSig.boxOrderLen == 2 &&
                        g_dlgSig.boxOrder[0] == 'C' &&
                        g_dlgSig.boxOrder[1] == 'H',
                        "点击 HelpRole 按钮发射 helpRequested + clicked 且 clicked 先行（对标 QDialogButtonBox HelpRole 中继次序）");

            /* ---- 垂直方向排布（对标 initLayout 按 orientation 建布局，
             *      qdialogbuttonbox.cpp:136-161）：主轴纵排底对齐、交叉
             *      轴居中；水平恢复后回横排。 ---- */
            {
                XPushButton* vYes = XDialogButtonBox_button(
                    box, XDialogButtonBoxStandard_Yes);
                XPushButton* vNo = XDialogButtonBox_button(
                    box, XDialogButtonBoxStandard_No);
                XRect ry;
                XRect rn;
                XDialogButtonBox_setOrientation(box, 2);
                XWidget_resize((XWidget*)box, 300, 200);
                ry = XWidget_geometry((XWidget*)vYes);
                rn = XWidget_geometry((XWidget*)vNo);
                XAPI_EXPECT(ry.y < rn.y && ry.x == rn.x,
                            "setOrientation(2) 后按钮纵排（Yes 在上、x 相同，对标 Qt 垂直 QVBoxLayout 主轴序）");
                XDialogButtonBox_setOrientation(box, 1);
                ry = XWidget_geometry((XWidget*)vYes);
                rn = XWidget_geometry((XWidget*)vNo);
                XAPI_EXPECT(ry.y == rn.y && ry.x < rn.x,
                            "setOrientation(1) 恢复横排且 WinLayout 角色序（Yes 先于 No 落位、y 相同，对标 WinLayout Yes→…→No 序）");
            }

            /* ---- 边界：未知标准值/NoButton 查询 ---- */
            XAPI_EXPECT(XDialogButtonBox_button(
                            box, XDialogButtonBoxStandard_NoButton) == NULL,
                        "button(NoButton)==NULL（无 NoButton 成员，对标不存在槽位返回空）");
            XAPI_EXPECT(XDialogButtonBox_addButton_3(
                            box, (XDialogButtonBoxStandardButton)0x12340000) == NULL,
                        "addButton_3(未知枚举)==NULL（头文件注明未知枚举返回 NULL）");

            /* ---- removeButton / clear ---- */
            XDialogButtonBox_removeButton(box, (XAbstractButton*)custom1);
            XAPI_EXPECT(XDialogButtonBox_buttonRole(
                            box, (XAbstractButton*)custom1) ==
                        XDialogButtonBoxRole_InvalidRole,
                        "removeButton 后 buttonRole==InvalidRole（对标 QDialogButtonBox::removeButton 摘除成员）");
            members = XDialogButtonBox_buttons(box);
            XAPI_EXPECT(members != NULL &&
                        (int)XVector_size_base((const XContainer*)members) == 3,
                        "removeButton 后成员数==3（Yes/No 标准按钮与用户按钮 custom2 保留，对标成员表收缩）");
            XDialogButtonBox_clear(box);
            XAPI_EXPECT(XDialogButtonBox_buttons(box) != NULL &&
                        (int)XVector_size_base((const XContainer*)
                            XDialogButtonBox_buttons(box)) == 0 &&
                        XDialogButtonBox_standardButtons(box) == 0,
                        "clear() 后成员/标准位掩码全空（对标 QDialogButtonBox::clear；盒自建标准按钮由盒删除）");

            /* custom1 经 removeButton 摘父归还调用方，即测即毁。
             * custom2 仍为盒成员：clear() 按 Qt 口径删除全部成员按钮
             * （qdialogbuttonbox.cpp:642-657 for each role list: delete
             * button），随后 XClassDelete(box) 亦会级联带走它 —— 再显式
             * 释放即双释放（本 apitest 实锅）。 */
            XClassDelete((XWidget*)custom1);
            XClassDelete(box);
        }
    }

#endif /* XWIDGET_ON && XDIALOG_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON */

#if XWIDGET_ON && XDIALOG_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON && XLABEL_ON && XMESSAGEBOX_ON

    /* ================================================================
     * 3. XMessageBox（对标 QMessageBox）：文本/图标/标准按钮/默认与
     *    转义按钮/复选框/选项/iconPixmap。
     *    注：exec() 与 information/warning/critical/question/about 静态
     *    便捷函数均为模态阻塞入口，无头测试不调用。
     * ================================================================ */
    {
        XMessageBox* box = XMessageBox_create(NULL, 0);
        XAbstractButton* custom;
        if (!box) {
            XAPI_EXPECT(0, "XMessageBox 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 默认值（Qt 6.8 QMessageBox 构造默认） ---- */
            XAPI_EXPECT(XMessageBox_icon(box) == XMessageBoxIcon_NoIcon,
                        "消息框默认图标==NoIcon（对标 QMessageBox 构造默认无图标）");
            XAPI_EXPECT(xapi_cstr(XMessageBox_text(box))[0] == '\0',
                        "消息框默认 text 为空串（对标 QMessageBox::text 默认空）");
            XAPI_EXPECT(xapi_cstr(XMessageBox_detailedText(box))[0] == '\0' &&
                        xapi_cstr(XMessageBox_informativeText(box))[0] == '\0',
                        "默认 detailedText/informativeText 均空（对标 QMessageBox 默认无详细/补充文本）");
            XAPI_EXPECT(XMessageBox_textFormat(box) == XLabelTextFormat_AutoText,
                        "默认 textFormat==AutoText（对标 QMessageBox::textFormat 默认 Qt::AutoText）");
            XAPI_EXPECT(XMessageBox_textInteractionFlags(box) ==
                        (XLabelTextInteractionFlags)
                        XLabelTextInteraction_LinksAccessibleByMouse,
                        "默认 textInteractionFlags==LinksAccessibleByMouse(0x4)（对标 QMessageBox 默认交互标志）");

            /* ---- 文本/标题/图标往返 ---- */
            XMessageBox_setText(box, "保存更改吗？");
            XAPI_EXPECT(strcmp(xapi_cstr(XMessageBox_text(box)), "保存更改吗？") == 0,
                        "setText→text 往返（对标 QMessageBox::setText/text）");
            /* 对标 Qt：QMessageBox 无 setTitle/title（窗口标题即
             * setWindowTitle），重复入口已删；经继承的 setWindowTitle
             * 往返。 */
            {
                XString* boxTitle = XString_create_utf8("提示");
                XWidget_setWindowTitle((XWidget*)box, boxTitle);
                /* XString* 经 xapi_u8（XString 垫片）取 UTF-8，勿入
                 * xapi_cstr（const char* 垫片）。 */
                XAPI_EXPECT(strcmp(xapi_u8(XWidget_windowTitle(
                                       (XWidget*)box)),
                                   "提示") == 0,
                            "setWindowTitle→windowTitle 往返（对标 Qt）");
                if (boxTitle)
                    XClassDelete((XClass*)boxTitle);
            }
            XMessageBox_setIcon(box, XMessageBoxIcon_Warning);
            XAPI_EXPECT(XMessageBox_icon(box) == XMessageBoxIcon_Warning,
                        "setIcon(Warning)→icon()==Warning（对标 QMessageBox::setIcon/icon）");

            /* ---- 标准按钮与角色 ---- */
            XMessageBox_setStandardButtons(
                box, (int)XDialogButtonBoxStandard_Save |
                     (int)XDialogButtonBoxStandard_Discard |
                     (int)XDialogButtonBoxStandard_Cancel);
            XAPI_EXPECT(XMessageBox_standardButtons(box) ==
                        ((int)XDialogButtonBoxStandard_Save |
                         (int)XDialogButtonBoxStandard_Discard |
                         (int)XDialogButtonBoxStandard_Cancel),
                        "setStandardButtons 位掩码回读（对标 QMessageBox::setStandardButtons/standardButtons）");
            {
                XAbstractButton* saveBtn =
                    XMessageBox_button(box, XDialogButtonBoxStandard_Save);
                XAbstractButton* cancelBtn =
                    XMessageBox_button(box, XDialogButtonBoxStandard_Cancel);
                XAbstractButton* discardBtn =
                    XMessageBox_button(box, XDialogButtonBoxStandard_Discard);
                XAPI_EXPECT(saveBtn != NULL && cancelBtn != NULL &&
                            discardBtn != NULL,
                            "button(Save/Discard/Cancel) 反查非空（对标 QMessageBox::button(StandardButton)）");
                XAPI_EXPECT(XMessageBox_buttonRole(box, saveBtn) ==
                            XMessageBoxButtonRole_AcceptRole,
                            "Save 按钮角色==AcceptRole（对标 Qt 表：Save 属 AcceptRole）");
                XAPI_EXPECT(XMessageBox_buttonRole(box, cancelBtn) ==
                            XMessageBoxButtonRole_RejectRole,
                            "Cancel 按钮角色==RejectRole（对标 Qt 表：Cancel 属 RejectRole）");

                /* ---- addButton_2 自定义按钮 ---- */
                custom = XMessageBox_addButton_2(box, "自定义操作",
                                                 XMessageBoxButtonRole_ActionRole);
                XAPI_EXPECT(custom != NULL &&
                            XMessageBox_buttonRole(box, custom) ==
                            XMessageBoxButtonRole_ActionRole,
                            "addButton_2(文本, ActionRole) 创建并登记角色（对标 QMessageBox::addButton(QString, role)）");
                XAPI_EXPECT(XMessageBox_standardButton(box, custom) ==
                            (int)XDialogButtonBoxStandard_NoButton &&
                            XMessageBox_standardButton(box, saveBtn) ==
                            (int)XDialogButtonBoxStandard_Save,
                            "standardButton 区分自定义(NoButton)/标准(Save) 按钮（对标 QMessageBox::standardButton）");

                /* ---- 默认/转义按钮 ---- */
                XMessageBox_setDefaultButton_2(
                    box, (int)XDialogButtonBoxStandard_Save);
                XAPI_EXPECT(XMessageBox_defaultButton(box) == saveBtn,
                            "setDefaultButton_2(Save) 回读同一颗（对标 QMessageBox::setDefaultButton(StandardButton)）");
                XMessageBox_setEscapeButton_2(
                    box, (int)XDialogButtonBoxStandard_Discard);
                XAPI_EXPECT(XMessageBox_escapeButton(box) == discardBtn,
                            "setEscapeButton_2(Discard) 回读（对标 QMessageBox::setEscapeButton(StandardButton)）");

                /* ---- 键盘路径：回车→默认按钮、Esc→转义按钮 ---- */
                XObject_connect((XObject*)box,
                                  XSignal(XMessageBox_buttonClicked_signal),
                                  (XObject*)box, dlg_msgButtonClickedSlot,
                                  XConnectionType_Direct);
                dlg_injectKeyPress((XWidget*)box, (int)XKey_Return);
                XAPI_EXPECT(XMessageBox_clickedButton(box) == saveBtn &&
                            g_dlgSig.msgButtonClicked == 1,
                            "回车键点击默认按钮 Save（对标 QMessageBox::keyPressEvent Enter→defaultButton，clickedButton 记录）");
                dlg_injectKeyPress((XWidget*)box, (int)XKey_Escape);
                XAPI_EXPECT(XMessageBox_clickedButton(box) == discardBtn,
                            "Esc 键点击转义按钮 Discard（对标 QMessageBox Esc→escapeButton 路径）");

                /* ---- 清显式转义按钮后 Esc 回探测转义按钮（Cancel） ---- */
                XObject_connect((XObject*)box,
                                  XSignal(XDialog_rejected_signal),
                                  (XObject*)box, dlg_rejectedSlot,
                                  XConnectionType_Direct);
                XMessageBox_setEscapeButton(box, NULL);
                dlg_sig_reset();
                dlg_injectKeyPress((XWidget*)box, (int)XKey_Escape);
                /* 对标 Qt 6.8.3 QMessageBox::keyPressEvent
                 * （qmessagebox.cpp:1568-1577）：Esc 无 reject 回退，
                 * 一律点击探测转义按钮（显式值已清 → detectEscapeButton
                 * 按 Cancel > 唯一按钮 > … 探测，命中 Cancel）；点击经
                 * done(Cancel 位值) 收口，dialogCode 按角色映射
                 * （qmessagebox.cpp:471-491，RejectRole→Rejected）发
                 * 射 rejected，result/exec 返回 0x400000 而非 0。 */
                XAPI_EXPECT(XDialog_result(&box->m_base) ==
                                (int)XDialogButtonBoxStandard_Cancel &&
                            g_dlgSig.rejected == 1 &&
                            XMessageBox_clickedButton(box) == cancelBtn,
                            "清显式转义按钮后 Esc 点击探测转义按钮 Cancel，result 回填 Cancel 位值并经角色映射发 rejected（对标 QMessageBox Esc→detectEscapeButton→done(execReturnCode)）");

                /* ---- 程序化点击 → clickedButton/buttonClicked ---- */
                /* 新语义下 (c) 段 Esc→点击探测转义按钮 Cancel 已使
                   msgButtonClicked 计 1，本次断言"本次点击发射
                   buttonClicked"，先清零再点。 */
                dlg_sig_reset();
                XAbstractButton_click(saveBtn);
                XAPI_EXPECT(XMessageBox_clickedButton(box) == saveBtn &&
                            g_dlgSig.msgButtonClicked == 1,
                            "点击 Save 后 clickedButton==Save 且发射 buttonClicked（对标 QMessageBox 按钮盒 clicked→clickedButton/buttonClicked 链路）");

                /* ---- removeButton 连带清默认/转义/最近点击 ---- */
                XMessageBox_removeButton(box, custom);
                XAPI_EXPECT(XMessageBox_buttonRole(box, custom) ==
                            XMessageBoxButtonRole_InvalidRole &&
                            XMessageBox_clickedButton(box) != custom,
                            "removeButton 摘除成员并清悬空指针（对标 QMessageBox::removeButton；头文件注明连带清理）");
            }

            /* ---- setButtonText / buttonText（Qt 弃用但保留的 API 面） ---- */
            XMessageBox_setButtonText_2(box,
                                        (int)XDialogButtonBoxStandard_Save,
                                        "保存并继续");
            XAPI_EXPECT(dlg_str_eq_take(
                            XMessageBox_buttonText(
                                box, (int)XDialogButtonBoxStandard_Save),
                            "保存并继续"),
                        "setButtonText_2(Save, 文本)→buttonText 回读（对标 QMessageBox::setButtonText/buttonText，Qt 已弃用保留）");
            XAPI_EXPECT(dlg_str_eq_take(
                            XMessageBox_buttonText(box, 0x1000), ""),
                        "buttonText(不存在标准值) 返回空文本（对标找不到按钮空串；返回副本归调用方）");

            /* ---- 选项位（本库未列 Option 枚举，仅状态往返） ---- */
            XMessageBox_setOption(box, 0x1, true);
            XAPI_EXPECT(XMessageBox_testOption(box, 0x1),
                        "setOption(0x1)/testOption 对称（对标 QMessageBox::setOption/testOption；位值本库未对齐枚举，不硬断言 Qt 常量）");
            XMessageBox_setOptions(box, 0x2 | 0x4);
            XAPI_EXPECT(XMessageBox_options(box) == (0x2 | 0x4),
                        "setOptions(0x2|0x4)→options 回读（对标 QMessageBox::setOptions/options）");

            /* ---- 复选框（所有权转移） ---- */
#if XCHECKBOX_ON
            {
                XCheckBox* cb = XCheckBox_create(NULL, 0);
                XMessageBox_setCheckBox(box, cb);
                XAPI_EXPECT(XMessageBox_checkBox(box) == cb,
                            "setCheckBox 后 checkBox 回读（对标 QMessageBox::setCheckBox，所有权转移给消息框）");
                XMessageBox_setCheckBox(box, NULL);
                XAPI_EXPECT(XMessageBox_checkBox(box) == NULL,
                            "setCheckBox(NULL) 清除并释放复选框（对标 QMessageBox 传入 NULL 仅清除；旧对象随消息框释放）");
            }
#endif /* XCHECKBOX_ON */

            /* ---- iconPixmap（深拷贝存储，暂不参与绘制） ---- */
            {
                XImage pixmap;
                XImage_init(&pixmap);
                XMessageBox_setIconPixmap(box, &pixmap);
                XAPI_EXPECT(XMessageBox_iconPixmap(box) != NULL,
                            "setIconPixmap 后 iconPixmap 回读非空（对标 QMessageBox::setIconPixmap 深拷贝存储）");
                XMessageBox_setIconPixmap(box, NULL);
                XAPI_EXPECT(XMessageBox_iconPixmap(box) == NULL,
                            "setIconPixmap(NULL) 清除位图（对标传 NULL 清空）");
                XClassDeinit(&pixmap);
            }

            /* ---- 文本格式/交互标志往返 ---- */
            XMessageBox_setTextFormat(box, XLabelTextFormat_PlainText);
            XAPI_EXPECT(XMessageBox_textFormat(box) ==
                        XLabelTextFormat_PlainText,
                        "setTextFormat(PlainText) 回读（对标 QMessageBox::setTextFormat，转发内部标签）");
            XMessageBox_setTextInteractionFlags(
                box, (XLabelTextInteractionFlags)
                     XLabelTextInteraction_TextSelectableByMouse);
            XAPI_EXPECT(XMessageBox_textInteractionFlags(box) ==
                        (XLabelTextInteractionFlags)
                        XLabelTextInteraction_TextSelectableByMouse,
                        "setTextInteractionFlags 回读（对标 QMessageBox::setTextInteractionFlags）");

            /* ---- 标准图标（对标静态 standardIcon） ---- */
            XAPI_EXPECT(XMessageBox_standardIcon(
                            XMessageBoxIcon_NoIcon) == NULL,
                        "standardIcon(NoIcon)==NULL（对标 Qt：NoIcon 映射空图标）");
            /* 回归锁（apitest-dialogs ASan 泄漏）：standardIcon 返回
             * 调用方拥有的新堆对象，须先存指针、断言后再 XClassDelete；
             * 直接在条件里丢弃即 Direct/Indirect leak。 */
            {
                XIcon* icon = XMessageBox_standardIcon(
                    XMessageBoxIcon_Information);
                XAPI_EXPECT((icon != NULL) ==
                            (XApplication_style() != NULL),
                            "standardIcon(Information) 与样式存在性一致（对标 standardIcon 经当前样式生成；无样式环境恒 NULL）");
                if (icon) XClassDelete((XClass*)icon);
            }

            /* aboutQt：已对齐 Qt 为真实阻塞弹窗（经 about/exec 收口），
             * 非阻塞 API 测试口径不直调（阻塞等待无输入源会挂起）。 */

            /* custom 经 removeButton 摘除、归调用方，即测即毁。 */
            XClassDelete(custom);
            XClassDelete(box);
        }
    }

#endif /* XWIDGET_ON && XDIALOG_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON && XLABEL_ON && XMESSAGEBOX_ON */

#if XWIDGET_ON && XDIALOG_ON

    /* ================================================================
     * 4. XInputDialog（对标 QInputDialog）：inputMode/值/范围/选项/下拉。
     *    注：getText/getInt/getDouble/getItem 等静态便捷函数有应用实例
     *    即阻塞 exec，无头测试不调用。
     * ================================================================ */
    {
        XInputDialog* input = XInputDialog_create(NULL, 0);
        if (!input) {
            XAPI_EXPECT(0, "XInputDialog 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 默认值（Qt 6.8 QInputDialog 构造默认） ---- */
            XAPI_EXPECT(XInputDialog_inputMode(input) ==
                        XInputDialog_TextInput,
                        "默认 inputMode==TextInput(0)（对标 QInputDialog 构造默认单行文本）");
            XAPI_EXPECT(XInputDialog_options(input) == 0,
                        "默认 options==0（对标 QInputDialog 默认无选项位）");
            XAPI_EXPECT(XInputDialog_intValue(input) == 0,
                        "默认 intValue==0（对标 QInputDialog::intValue 默认 0）");
            XAPI_EXPECT(XInputDialog_doubleValue(input) == 0.0,
                        "默认 doubleValue==0.0（对标 QInputDialog::doubleValue 默认 0.0）");
            XAPI_EXPECT(XInputDialog_intMinimum(input) == 0 &&
                        XInputDialog_intMaximum(input) == 99,
                        "整数范围默认 0..99（qinputdialog.cpp:786-830，本机 Qt 6.8 探针 I0 intMin=0/intMax=99）");
            XAPI_EXPECT(XInputDialog_intStep(input) == 1,
                        "默认 intStep==1（对标 QInputDialog::intStep 默认 1）");
            /* 浮点范围默认 0.0..99.99（qinputdialog.cpp:894-940，本机
             * Qt 6.8 探针 I0 dblMin=0/dblMax=99.99）。 */
            XAPI_EXPECT(XInputDialog_doubleMinimum(input) == 0.0 &&
                        XInputDialog_doubleMaximum(input) == 99.99,
                        "浮点范围默认 0.0..99.99（qinputdialog.cpp:894-940，本机探针）");
            XAPI_EXPECT(XInputDialog_doubleStep(input) == 1.0 &&
                        XInputDialog_doubleDecimals(input) == 2,
                        "默认 doubleStep==1、doubleDecimals==2（对标 Qt 文档 doubleStep 1 / decimals 默认 2）");
            XAPI_EXPECT(!XInputDialog_isComboBoxEditable(input),
                        "默认下拉不可编辑（对标 QInputDialog::isComboBoxEditable 默认 false）");
            XAPI_EXPECT(XInputDialog_textEchoMode(input) ==
                        XLineEditEchoMode_Normal,
                        "默认 textEchoMode==Normal（对标 QInputDialog::textEchoMode 默认 Normal）");

            /* ---- 输入模式/选项往返 ---- */
            XInputDialog_setInputMode(input, XInputDialog_IntInput);
            XAPI_EXPECT(XInputDialog_inputMode(input) ==
                        XInputDialog_IntInput,
                        "setInputMode(IntInput) 回读（对标 QInputDialog::setInputMode/inputMode）");
            XInputDialog_setOption(input, XInputDialog_NoButtons, true);
            XAPI_EXPECT(XInputDialog_testOption(input, XInputDialog_NoButtons),
                        "setOption(NoButtons)/testOption 对称（对标 QInputDialog::setOption/testOption）");
            XInputDialog_setOptions(
                input, (XInputDialogOptions)XInputDialog_NoButtons |
                       (XInputDialogOptions)XInputDialog_UseListViewForComboBoxItems);
            XAPI_EXPECT(XInputDialog_options(input) == 0x3,
                        "setOptions(NoButtons|UseListView)==0x3 回读（对标 setOptions/options，位值与 Qt InputDialogOption 一致）");
            XInputDialog_setOptions(input, 0);

            /* ---- 文本值 + textValueChanged（实变才发射） ---- */
            XObject_connect((XObject*)input,
                              XSignal(XInputDialog_textValueChanged_signal),
                              (XObject*)input, dlg_textValueChangedSlot,
                              XConnectionType_Direct);
            {
                XString* t = XString_create_utf8("8080");
                XInputDialog_setTextValue(input, t);
                XClassDelete((XClass*)t);
            }
            XAPI_EXPECT(dlg_str_eq_take(XInputDialog_textValue(input),
                                        "8080"),
                        "setTextValue→textValue 往返（对标 QInputDialog::setTextValue/textValue）");
            XAPI_EXPECT(g_dlgSig.textValueChanged == 1 &&
                        strcmp(g_dlgSig.lastTextValue, "8080") == 0,
                        "textValue 实际变化发射 textValueChanged 且载荷一致（对标 QInputDialog::textValueChanged；本库头文件注明实变才发射）");
            {
                XString* t = XString_create_utf8("8080");
                XInputDialog_setTextValue(input, t);
                XClassDelete((XClass*)t);
            }
            XAPI_EXPECT(g_dlgSig.textValueChanged == 1,
                        "同值重设不重复发射 textValueChanged（Qt 6.8：setTextValue 转发 QLineEdit::setText，同值早退；本机探针同值二次 set 仍为 1 次）");

            /* ---- 整数值 + intValueChanged ---- */
            XObject_connect((XObject*)input,
                              XSignal(XInputDialog_intValueChanged_signal),
                              (XObject*)input, dlg_intValueChangedSlot,
                              XConnectionType_Direct);
            XInputDialog_setIntValue(input, 42);
            XAPI_EXPECT(XInputDialog_intValue(input) == 42 &&
                        g_dlgSig.intValueChanged == 1 &&
                        g_dlgSig.lastIntValue == 42,
                        "setIntValue(42) 回读并发射 intValueChanged(42)（对标 QInputDialog::setIntValue/intValueChanged）");

            /* ---- 浮点值 + doubleValueChanged ---- */
            XObject_connect((XObject*)input,
                              XSignal(XInputDialog_doubleValueChanged_signal),
                              (XObject*)input, dlg_doubleValueChangedSlot,
                              XConnectionType_Direct);
            XInputDialog_setDoubleValue(input, 2.5);
            XAPI_EXPECT(XInputDialog_doubleValue(input) == 2.5 &&
                        g_dlgSig.doubleValueChanged == 1 &&
                        g_dlgSig.lastDoubleValue == 2.5,
                        "setDoubleValue(2.5) 回读并发射 doubleValueChanged（对标 QInputDialog::setDoubleValue/doubleValueChanged）");

            /* ---- 范围/步进/小数位 ---- */
            XInputDialog_setIntRange(input, 0, 100);
            XAPI_EXPECT(XInputDialog_intMinimum(input) == 0 &&
                        XInputDialog_intMaximum(input) == 100,
                        "setIntRange(0,100) 回读（对标 QInputDialog::setIntRange）");
            XInputDialog_setIntStep(input, 5);
            XAPI_EXPECT(XInputDialog_intStep(input) == 5,
                        "setIntStep(5) 往返（对标 QInputDialog::setIntStep）");
            XInputDialog_setIntStep(input, 0);
            XAPI_EXPECT(XInputDialog_intStep(input) == 0,
                        "setIntStep(0) 保存 0（Qt 6.8：setIntStep 转发 QSpinBox::setSingleStep，本机探针 setSingleStep(0)→0）");
            XInputDialog_setIntStep(input, -3);
            XAPI_EXPECT(XInputDialog_intStep(input) == 0,
                        "setIntStep(-3) 钳到 0（Qt 6.8 探针 setSingleStep(-5)→0：负步进钳 0，非忽略）");
            XInputDialog_setIntStep(input, 1); /* 复位，后续段不依赖步进值。 */
            XInputDialog_setDoubleRange(input, -1.0, 1.0);
            XAPI_EXPECT(XInputDialog_doubleMinimum(input) == -1.0 &&
                        XInputDialog_doubleMaximum(input) == 1.0,
                        "setDoubleRange(-1,1) 回读（对标 QInputDialog::setDoubleRange）");
            XInputDialog_setDoubleStep(input, 0.5);
            XInputDialog_setDoubleDecimals(input, 3);
            XAPI_EXPECT(XInputDialog_doubleStep(input) == 0.5 &&
                        XInputDialog_doubleDecimals(input) == 3,
                        "setDoubleStep/setDoubleDecimals 回读（对标 QInputDialog 同名属性）");
            XInputDialog_setDoubleDecimals(input, -1);
            XAPI_EXPECT(XInputDialog_doubleDecimals(input) == 0,
                        "setDoubleDecimals(-1) 钳到 0（Qt 6.8 QDoubleSpinBox::setDecimals 探针 -1→0）");
            XInputDialog_setDoubleDecimals(input, 400);
            XAPI_EXPECT(XInputDialog_doubleDecimals(input) == 323,
                        "setDoubleDecimals(400) 钳到 323（Qt 6.8 本机探针 setDecimals(400)→323）");
            XInputDialog_setDoubleStep(input, 0.0);
            XAPI_EXPECT(XInputDialog_doubleStep(input) == 0.0,
                        "setDoubleStep(0) 保存 0（Qt 6.8 QDoubleSpinBox::setSingleStep 本机探针 0.0→0）");
            XInputDialog_setDoubleStep(input, -2.5);
            XAPI_EXPECT(XInputDialog_doubleStep(input) == 0.0,
                        "setDoubleStep(-2.5) 钳到 0（Qt 6.8 探针 -2.5→0）");
            XInputDialog_setDoubleStep(input, 1.0);
            XInputDialog_setDoubleDecimals(input, 2);

            /* ---- 下拉模式：可编辑 + 条目深拷贝 ---- */
            XInputDialog_setComboBoxEditable(input, true);
            XAPI_EXPECT(XInputDialog_isComboBoxEditable(input),
                        "setComboBoxEditable(true) 回读（对标 QInputDialog::setComboBoxEditable）");
            {
                XStringList* items = dlg_make_list2("HTTP", "SOCKS");
                XStringList* got;
                XInputDialog_setComboBoxItems(input, items);
                XClassDelete((XClass*)items); /* setter 深拷贝。 */
                got = XInputDialog_comboBoxItems(input);
                XAPI_EXPECT(dlg_list_count(got) == 2 &&
                            dlg_list_at_eq(got, 0, "HTTP") &&
                            dlg_list_at_eq(got, 1, "SOCKS"),
                            "setComboBoxItems 深拷贝两元素并按序回读（对标 QInputDialog::setComboBoxItems/comboBoxItems）");
                if (got) XClassDelete((XClass*)got);
            }

            /* ---- 按钮/标签文本往返（副本 getter） ---- */
            {
                XString* t = XString_create_utf8("请输入端口");
                XInputDialog_setLabelText(input, t);
                XClassDelete((XClass*)t);
            }
            XAPI_EXPECT(dlg_str_eq_take(XInputDialog_labelText(input),
                                        "请输入端口"),
                        "setLabelText→labelText 往返（对标 QInputDialog::setLabelText/labelText）");
            {
                XString* t = XString_create_utf8("走你");
                XInputDialog_setOkButtonText(input, t);
                XClassDelete((XClass*)t);
                t = XString_create_utf8("算了");
                XInputDialog_setCancelButtonText(input, t);
                XClassDelete((XClass*)t);
            }
            XAPI_EXPECT(dlg_str_eq_take(XInputDialog_okButtonText(input),
                                        "走你") &&
                        dlg_str_eq_take(XInputDialog_cancelButtonText(input),
                                        "算了"),
                        "okButtonText/cancelButtonText 往返（对标 QInputDialog::setOkButtonText/setCancelButtonText）");
            XInputDialog_setTextEchoMode(input, XLineEditEchoMode_Password);
            XAPI_EXPECT(XInputDialog_textEchoMode(input) ==
                        XLineEditEchoMode_Password,
                        "setTextEchoMode(Password) 回读（对标 QInputDialog::setTextEchoMode）");

            /* ---- 手动直发确认信号（头文件注明测试口径） ---- */
            {
                XString* t = XString_create_utf8("abc");
                XInputDialog_textValueSelected_signal(input, t);
                XInputDialog_intValueSelected_signal(input, 9);
                /* [P2-47] comboBoxTextChanged 信号已删：Qt 6.8 与 Qt4 都没有
                 * 该信号（头注「Qt 5 有」是事实错误），原 demo 行只配恒真
                 * 断言（永不失败=零覆盖），实现还带 m_comboBoxText 副作用写。
                 * ComboBoxInput 取值口径 = textValue/textValueSelected。 */
                XClassDelete((XClass*)t);
                /* 信号函数直发冒烟：发射路径与 XObject_emitSignal 一致，
                 * 断言其可安全调用（无接收者也不崩溃）。 */
                XAPI_EXPECT(1, "textValueSelected/intValueSelected 手动触发可安全直发（头文件注明的测试口径）");
            }

            /* ---- NULL 边界（文档化 NULL 安全） ---- */
            XAPI_EXPECT(XInputDialog_inputMode(NULL) ==
                        XInputDialog_TextInput &&
                        XInputDialog_intValue(NULL) == 0 &&
                        XInputDialog_doubleValue(NULL) == 0.0 &&
                        XInputDialog_options(NULL) == 0,
                        "NULL 入参 getter 安全（文档化：inputMode/intValue/doubleValue/options(NULL) 返回默认）");

            XClassDelete(input);
        }
    }

    /* ================================================================
     * 5. XFileDialog（对标 QFileDialog）：fileMode/acceptMode/过滤器/
     *    目录/选中文件/选项/标签/MIME/历史/协议。
     *    注：getOpenFileName 等静态便捷函数有应用实例即阻塞 exec，本小节
     *    不调用（静态路径取消出参契约由 5b 小节用定时器驱动兑现）。
     * ================================================================ */
    {
        XFileDialog* file = XFileDialog_create(NULL, 0);
        if (!file) {
            XAPI_EXPECT(0, "XFileDialog 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 登记信号槽（手动直发计数前置条件；此前只发未接，
             *      计数恒 0 属测试侧缺陷） ---- */
            XObject_connect((XObject*)file,
                              XSignal(XFileDialog_fileSelected_signal),
                              (XObject*)file, dlg_fileSelectedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)file,
                              XSignal(XFileDialog_filesSelected_signal),
                              (XObject*)file, dlg_filesSelectedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)file,
                              XSignal(XFileDialog_currentChanged_signal),
                              (XObject*)file, dlg_currentChangedSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)file,
                              XSignal(XFileDialog_directoryEntered_signal),
                              (XObject*)file, dlg_directoryEnteredSlot,
                              XConnectionType_Direct);
            XObject_connect((XObject*)file,
                              XSignal(XFileDialog_filterSelected_signal),
                              (XObject*)file, dlg_filterSelectedSlot,
                              XConnectionType_Direct);

            /* ---- 默认值 ---- */
            XAPI_EXPECT(XFileDialog_fileMode(file) == XFileDialog_AnyFile,
                        "默认 fileMode==AnyFile(0)（对标 QFileDialogPrivate::init qfiledialog.cpp:2921 setFileMode(AnyFile) 与属性文档 :1678）");
            XAPI_EXPECT(XFileDialog_acceptMode(file) == XFileDialog_AcceptOpen,
                        "默认 acceptMode==AcceptOpen(0)（对标 QFileDialog 默认打开模式）");
            XAPI_EXPECT(XFileDialog_viewMode(file) == XFileDialogViewMode_Detail,
                        "默认 viewMode==Detail(0)（对标 QFileDialog 默认详细信息视图）");
            XAPI_EXPECT(XFileDialog_options(file) == 0,
                        "默认 options==0（对标 QFileDialog 默认无选项位）");
            {
                XString* defDir = XFileDialog_directory(file);
                const char* defDirU8 = defDir ? XString_toUtf8(defDir) : NULL;
                /* Qt QFileDialogArgs 缺省把空 URL 落为 lastVisited/currentPath
                 * （qfiledialog.cpp:2628-2642）⇒ 构造后 directory() 非空；
                 * 本仓无 lastVisited ⇒ cwd（2026-11-27 T 批复核订正）。 */
                XAPI_EXPECT(defDirU8 != NULL && defDirU8[0] != '\0' &&
                            dlg_str_eq_take(XFileDialog_defaultSuffix(file), ""),
                            "默认 directory=cwd（Qt 口径）/defaultSuffix 空串");
                if (defDir) XClassDelete((XClass*)defDir);
            }

            /* ---- 模式往返 ---- */
            XFileDialog_setFileMode(file, XFileDialog_ExistingFiles);
            XAPI_EXPECT(XFileDialog_fileMode(file) ==
                        XFileDialog_ExistingFiles,
                        "setFileMode(ExistingFiles) 回读（对标 QFileDialog::setFileMode/fileMode）");
            XFileDialog_setAcceptMode(file, XFileDialog_AcceptSave);
            XAPI_EXPECT(XFileDialog_acceptMode(file) == XFileDialog_AcceptSave,
                        "setAcceptMode(AcceptSave) 回读（对标 QFileDialog::setAcceptMode）");
            XFileDialog_setViewMode(file, XFileDialogViewMode_List);
            XAPI_EXPECT(XFileDialog_viewMode(file) == XFileDialogViewMode_List,
                        "setViewMode(List) 回读（对标 QFileDialog::setViewMode）");

            /* ---- 选项位（位值与 Qt 6.8.3 qfiledialog.h 一致） ---- */
            XFileDialog_setOption(file, XFileDialog_ShowDirsOnly, true);
            XAPI_EXPECT(XFileDialog_testOption(file, XFileDialog_ShowDirsOnly),
                        "setOption(ShowDirsOnly)/testOption 对称（对标 QFileDialog::setOption/testOption）");
            XFileDialog_setOptions(
                file, (XFileDialogOptions)XFileDialog_DontConfirmOverwrite |
                      (XFileDialogOptions)XFileDialog_ReadOnly);
            XAPI_EXPECT(XFileDialog_options(file) == 0x14,
                        "setOptions(DontConfirmOverwrite|ReadOnly)==0x14（对标 Qt 位值 0x00000004|0x00000010，头文件注明与 qfiledialog.h 一致）");

            /* ---- 名称过滤器 ---- */
            {
                XString* f = XString_create_utf8("Images (*.png *.jpg)");
                XFileDialog_setNameFilter(file, f);
                XClassDelete((XClass*)f);
            }
            {
                XStringList* got = XFileDialog_nameFilters(file);
                XAPI_EXPECT(dlg_list_count(got) == 1 &&
                            dlg_list_at_eq(got, 0, "Images (*.png *.jpg)"),
                            "setNameFilter 后 nameFilters 单元素回读（对标 QFileDialog::setNameFilter/nameFilters）");
                if (got) XClassDelete((XClass*)got);
            }
            {
                XStringList* filters = dlg_make_list2("C 源码 (*.c)",
                                                      "文本 (*.txt)");
                XStringList* got;
                XString* sel;
                XFileDialog_setNameFilters(file, filters);
                XClassDelete((XClass*)filters);
                got = XFileDialog_nameFilters(file);
                XAPI_EXPECT(dlg_list_count(got) == 2,
                            "setNameFilters 两元素回读（对标 QFileDialog::setNameFilters）");
                if (got) XClassDelete((XClass*)got);
                sel = XString_create_utf8("文本 (*.txt)");
                XFileDialog_selectNameFilter(file, sel);
                XClassDelete((XClass*)sel);
                XAPI_EXPECT(dlg_str_eq_take(
                                XFileDialog_selectedNameFilter(file),
                                "文本 (*.txt)"),
                            "selectNameFilter→selectedNameFilter 往返（对标 QFileDialog::selectNameFilter/selectedNameFilter）");
            }

            /* ---- 目录 / 选中文件 ---- */
            {
                XString* d = XString_create_utf8("doc");
                XFileDialog_setDirectory(file, d);
                XClassDelete((XClass*)d);
            }
            XAPI_EXPECT(dlg_str_eq_take(XFileDialog_directory(file), "doc"),
                        "setDirectory→directory 往返（对标 QFileDialog::setDirectory/directory）");
            {
                XString* a = XString_create_utf8("a.txt");
                XString* b = XString_create_utf8("b.txt");
                XFileDialog_selectFile(file, a);
                XFileDialog_selectFile(file, b);
                XClassDelete((XClass*)a);
                XClassDelete((XClass*)b);
            }
            {
                XStringList* sf = XFileDialog_selectedFiles(file);
                XAPI_EXPECT(dlg_list_count(sf) == 1 &&
                            dlg_list_at_eq(sf, 0, "doc/b.txt"),
                            "两次 selectFile 为替换而非累积：仅保留 doc/b.txt（相对名按 setDirectory('doc') 补全；qfiledialog.cpp:1058-1098，本机探针 F7）");
                XAPI_EXPECT(dlg_str_eq_take(XFileDialog_selectedFile(file),
                                            "doc/b.txt"),
                            "selectedFile 返回唯一选中项 doc/b.txt（对标 QFileDialog::selectedFile 即 selectedFiles 首元素）");
                {
                    XStringList* urls = XFileDialog_selectedUrls(file);
                    XAPI_EXPECT(dlg_list_count(urls) == 1,
                                "selectedUrls 与 selectedFiles 同数（替换后 1 条；对标 selectedUrls 由选中文件派生）");
                    if (urls) XClassDelete((XClass*)urls);
                }
                if (sf) XClassDelete((XClass*)sf);
            }

            /* ---- 默认后缀 / 标签文本 ---- */
            {
                XString* s = XString_create_utf8("png");
                XFileDialog_setDefaultSuffix(file, s);
                XClassDelete((XClass*)s);
            }
            XAPI_EXPECT(dlg_str_eq_take(XFileDialog_defaultSuffix(file), "png"),
                        "setDefaultSuffix→defaultSuffix 往返（对标 QFileDialog::setDefaultSuffix）");
            {
                XString* s = XString_create_utf8("文件名：");
                XFileDialog_setLabelText(file, XFileDialogDialogLabel_FileName,
                                         s);
                XClassDelete((XClass*)s);
            }
            XAPI_EXPECT(dlg_str_eq_take(
                            XFileDialog_labelText(
                                file, XFileDialogDialogLabel_FileName),
                            "文件名：") &&
                        dlg_str_eq_take(
                            XFileDialog_labelText(
                                file, XFileDialogDialogLabel_FileType), ""),
                        "setLabelText(FileName) 回读、未设 FileType 仍空（对标 QFileDialog::setLabelText/labelText）");

            /* ---- 目录枚举过滤位集 / MIME / 历史 / 侧栏 / 协议 ----
             * 对标 QFileDialog::setFilter(QDir::Filters)
             * （qfiledialog.h:94-95）：目录枚举位标志，非文本通配。 */
#if XFILE_ON && XDIR_ON
            XFileDialog_setFilter(file, (int)XDir_Dirs | (int)XDir_Files);
            XAPI_EXPECT(XFileDialog_filter(file) ==
                        ((int)XDir_Dirs | (int)XDir_Files),
                        "setFilter(Dirs|Files)→filter 位集回读（对标 QDir::Filters 位域语义，位值取 XDirFilter）");
            XFileDialog_setFilter(file, 0);
            XAPI_EXPECT(XFileDialog_filter(file) == 0,
                        "setFilter(0) 清空过滤位集（对标 filter() 默认无位）");
#endif
            {
                XStringList* mime = dlg_make_list2("text/plain", "text/html");
                XStringList* got;
                XString* sel = XString_create_utf8("text/html");
                XFileDialog_setMimeTypeFilters(file, mime);
                XClassDelete((XClass*)mime);
                got = XFileDialog_mimeTypeFilters(file);
                XAPI_EXPECT(dlg_list_count(got) == 2,
                            "setMimeTypeFilters 两元素回读（对标 QFileDialog::setMimeTypeFilters）");
                if (got) XClassDelete((XClass*)got);
                XFileDialog_selectMimeTypeFilter(file, sel);
                XClassDelete((XClass*)sel);
                XAPI_EXPECT(dlg_str_eq_take(
                                XFileDialog_selectedMimeTypeFilter(file),
                                "text/html"),
                            "selectMimeTypeFilter→selectedMimeTypeFilter 往返（对标 QFileDialog 同名属性）");
            }
            {
                XStringList* history = dlg_make_list1("/tmp");
                XStringList* got;
                XFileDialog_setHistory(file, history);
                XClassDelete((XClass*)history);
                got = XFileDialog_history(file);
                /* history() = 存储历史 + 当前根目录（qfiledialog.cpp:
                 * 1892-1903）：本对话框此前 setDirectory("doc")，故在
                 * ["/tmp"] 之后追加 "doc" ⇒ 2 条（2026-11-27 T 批复核）。 */
                XAPI_EXPECT(dlg_list_count(got) == 2,
                            "setHistory→history 含当前根目录（存储 1 + 目录 1）");
                if (got) XClassDelete((XClass*)got);
                got = XFileDialog_sidebarUrls(file);
                XAPI_EXPECT(got != NULL && dlg_list_count(got) == 0,
                            "sidebarUrls 默认空列表非 NULL（对标 QFileDialog::sidebarUrls 默认空）");
                if (got) XClassDelete((XClass*)got);
                got = XFileDialog_supportedSchemes(file);
                XAPI_EXPECT(got != NULL && dlg_list_count(got) == 0,
                            "supportedSchemes 默认空列表非 NULL（对标 QFileDialog::supportedSchemes 默认空）");
                if (got) XClassDelete((XClass*)got);
            }

            /* ---- 目录 URL / selectUrl ----
             * [P0-41/P0-42 口径 2026-11-12] URL 以路径串承载且与 directory
             * 单一事实源：setDirectoryUrl = setDirectory（qfiledialog.cpp:
             * 1031-1038）、directoryUrl 由 directory 派生（:1040-1044）、
             * selectUrl 转发 selectFile（:1099-1112）。旧断言锁的「file:///
             * 原串往返」是反 Qt 行为，已按台账改为「URL == 路径」。 */
            {
                XString* u = XString_create_utf8("/tmp");
                XFileDialog_setDirectoryUrl(file, u);
                XClassDelete((XClass*)u);
            }
            XAPI_EXPECT(dlg_str_eq_take(XFileDialog_directoryUrl(file), "/tmp"),
                        "setDirectoryUrl(\"/tmp\")→directoryUrl 往返且与 directory 同值（对标 QFileDialog::setDirectoryUrl 本地 URL 直接 setDirectory；qfiledialog.cpp:1031-1044）");
            XAPI_EXPECT(dlg_str_eq_take(XFileDialog_directory(file), "/tmp"),
                        "setDirectoryUrl 与 directory 单一事实源（P0-41：不再两字段各自存储）");
            {
                XString* u = XString_create_utf8("/tmp/x.c");
                XFileDialog_selectUrl(file, u);
                XClassDelete((XClass*)u);
            }
            {
                XStringList* sf = XFileDialog_selectedFiles(file);
                XAPI_EXPECT(dlg_list_count(sf) == 1 &&
                            dlg_list_at_eq(sf, 0, "/tmp/x.c"),
                            "selectUrl 转发 selectFile：仅 1 条绝对路径 /tmp/x.c（对标 QFileDialog::selectUrl→selectFile(url.toLocalFile())；qfiledialog.cpp:1099-1112）");
                if (sf) XClassDelete((XClass*)sf);
            }

            /* ---- saveState/restoreState（[P3-41/42] 私有格式往返） ---- */
#if XByteArray_ON
            {
                XByteArray* ba = XByteArray_create();
                XFileDialog_setViewMode(file, XFileDialogViewMode_List);
                XFileDialog_saveState(file, ba);
                XAPI_EXPECT(XByteArray_size_base((const XVector*)ba) > 0,
                            "saveState 输出非空私有格式（魔数 'XFD1'+version+viewMode+directory+history+sidebarUrls+表头；非 Qt 0xbe blob，双向不兼容见头注）");
                XFileDialog_setViewMode(file, XFileDialogViewMode_Detail);
                XAPI_EXPECT(XFileDialog_restoreState(file, ba),
                            "restoreState 接受同格式载荷（格式不符才 false）");
                XAPI_EXPECT(XFileDialog_viewMode(file) ==
                                XFileDialogViewMode_List,
                            "restoreState 回填 viewMode（P3-42 逐字段恢复）");
                {
                    XByteArray* bad = XByteArray_create();
                    XAPI_EXPECT(!XFileDialog_restoreState(file, bad),
                                "restoreState 对空/异格式载荷返回 false（校验先行，不做部分恢复）");
                    if (bad) XClassDelete((XClass*)bad);
                }
                XClassDelete((XClass*)ba);
            }
#endif

            /* ---- 图标提供者/代理（U 批起 iconProvider 为强类型，必须是真对象） ---- */
            {
                XAbstractFileIconProvider* prov = XAbstractFileIconProvider_create();
                XAPI_EXPECT(prov != NULL, "XAbstractFileIconProvider_create 可用");
                XFileDialog_setIconProvider(file, prov);
                XAPI_EXPECT(XFileDialog_iconProvider(file) == prov,
                            "setIconProvider/iconProvider 借用回读（保留同一指针）");
                XFileDialog_setIconProvider(file, NULL);
                XAPI_EXPECT(XFileDialog_iconProvider(file) == NULL,
                            "setIconProvider(NULL) 清除（借用不释放）");
                if (prov) XClassDelete((XClass*)prov);
            }
            XFileDialog_setItemDelegate(file, (void*)(intptr_t)0x2);
            XAPI_EXPECT(XFileDialog_itemDelegate(file) == (void*)(intptr_t)0x2,
                        "setItemDelegate/itemDelegate 回读（对标 QFileDialog::setItemDelegate）");
            XFileDialog_setItemDelegate(file, NULL);
            XFileDialog_setProxyModel(file, (void*)(intptr_t)0x3);
            XAPI_EXPECT(XFileDialog_proxyModel(file) == (void*)(intptr_t)0x3,
                        "setProxyModel/proxyModel 回读（对标 QFileDialog::setProxyModel）");
            XFileDialog_setProxyModel(file, NULL);

            /* ---- 信号手动直发（头文件注明测试口径） ---- */
            {
                XString* s = XString_create_utf8("a.txt");
                XStringList* ls = dlg_make_list1("a.txt");
                XFileDialog_fileSelected_signal(file, s);
                XFileDialog_filesSelected_signal(file, ls);
                XFileDialog_currentChanged_signal(file, s);
                XFileDialog_directoryEntered_signal(file, s);
                XFileDialog_filterSelected_signal(file, s);
                XClassDelete((XClass*)s);
                XClassDelete((XClass*)ls);
                XAPI_EXPECT(g_dlgSig.fileSelected == 1 &&
                            g_dlgSig.filesSelected == 1 &&
                            g_dlgSig.currentChanged == 1 &&
                            g_dlgSig.directoryEntered == 1 &&
                            g_dlgSig.filterSelected == 1,
                            "fileSelected/filesSelected/currentChanged/directoryEntered/filterSelected 手动直发各一次（头文件注明信号可手动触发供测试）");
            }

            /* ---- accept 收口漏斗（对标 QFileDialog::accept
             *      qfiledialog.cpp:2706-2796）：分模式校验 + 恒发
             *      filesSelected、单选补发 fileSelected。需要真实存在
             *      的文件做校验：在 /tmp 造两个临时文件（即造即删）。 */
            {
                const char* pathA = "/tmp/xgui_apitest_dlg_a.txt";
                const char* pathB = "/tmp/xgui_apitest_dlg_b.txt";
                const char* pathGhost = "/tmp/xgui_apitest_dlg_missing.txt";
                FILE* fa = fopen(pathA, "wb");
                FILE* fb = fopen(pathB, "wb");
                XString* sa = XString_create_utf8(pathA);
                XString* sb = XString_create_utf8(pathB);
                XString* sg = XString_create_utf8(pathGhost);
                if (fa) fclose(fa);
                if (fb) fclose(fb);
                XObject_connect((XObject*)file,
                                  XSignal(XDialog_finished_signal),
                                  (XObject*)file, dlg_finishedSlot,
                                  XConnectionType_Direct);
                XFileDialog_setOptions(file, 0); /* 清此前 0x14 选项位。 */
                XFileDialog_setAcceptMode(file, XFileDialog_AcceptOpen);

                /* (a) ExistingFile：不存在的名字 → 拒收不关窗。 */
                XFileDialog_setFileMode(file, XFileDialog_ExistingFile);
                if (file->m_selectedFiles)
                    XStringList_clear_base(
                        (XContainer*)file->m_selectedFiles);
                XFileDialog_selectFile(file, sg);
                dlg_sig_reset();
                XWidget_show((XWidget*)file);
                XFileDialog_accept(file);
                XAPI_EXPECT(XWidget_isVisible((XWidget*)file) &&
                            g_dlgSig.finished == 0 &&
                            g_dlgSig.fileSelected == 0 &&
                            g_dlgSig.filesSelected == 0,
                            "ExistingFile 模式 accept 不存在文件被拒（对标 qfiledialog.cpp:2778-2796：info.exists() 不成立 → itemNotFound → return 不关窗；无问询 UI 静默）");
                {
                    XStringList* sf = XFileDialog_selectedFiles(file);
                    XAPI_EXPECT(dlg_list_count(sf) == 1,
                                "被拒 accept 后选中表原样保留（Qt 拒收路径不清 selection）");
                    if (sf) XClassDelete((XClass*)sf);
                }
                XWidget_hide((XWidget*)file);

                /* (b) ExistingFiles：两真实文件 → 收口、只发
                 *     filesSelected（多选不补发 fileSelected）。 */
                XFileDialog_setFileMode(file, XFileDialog_ExistingFiles);
                if (file->m_selectedFiles)
                    XStringList_clear_base(
                        (XContainer*)file->m_selectedFiles);
                XFileDialog_selectFile(file, sa);
                XFileDialog_selectFile(file, sb);
                /* selectFile 为单选替换（qfiledialog.cpp:1058-1098；
                 * 探针 F7）。多选表由视图选择承载，此处直接补第二条以
                 * 保留本用例「多选只发 filesSelected」的前提。 */
                if (file->m_selectedFiles)
                    XStringList_push_back_utf8(file->m_selectedFiles, pathA);
                dlg_sig_reset();
                XWidget_show((XWidget*)file);
                XFileDialog_accept(file);
                XAPI_EXPECT(!XWidget_isVisible((XWidget*)file) &&
                            g_dlgSig.finished == 1 &&
                            g_dlgSig.filesSelected == 1 &&
                            g_dlgSig.fileSelected == 0,
                            "ExistingFiles accept 收口且 filesSelected 恒发、fileSelected 仅单选发（对标 emitFilesSelected qfiledialog.cpp:686-692 size==1 才补发）");

                /* (c) ExistingFile 单真实文件 → 两信号都发。 */
                XFileDialog_setFileMode(file, XFileDialog_ExistingFile);
                if (file->m_selectedFiles)
                    XStringList_clear_base(
                        (XContainer*)file->m_selectedFiles);
                XFileDialog_selectFile(file, sa);
                dlg_sig_reset();
                XWidget_show((XWidget*)file);
                XFileDialog_accept(file);
                XAPI_EXPECT(g_dlgSig.filesSelected == 1 &&
                            g_dlgSig.fileSelected == 1,
                            "ExistingFile 单选 accept 补发 fileSelected（对标 emitFilesSelected size==1 分支）");

                /* (d) AnyFile+AcceptSave+已存在目标：实例路径无问询 UI，
                 *     按已确认放行（XFileDialog.h accept 注口径，对标
                 *     Qt itemAlreadyExists 问询的 Yes 放行侧）。 */
                XFileDialog_setFileMode(file, XFileDialog_AnyFile);
                XFileDialog_setAcceptMode(file, XFileDialog_AcceptSave);
                if (file->m_selectedFiles)
                    XStringList_clear_base(
                        (XContainer*)file->m_selectedFiles);
                XFileDialog_selectFile(file, sb);
                dlg_sig_reset();
                XWidget_show((XWidget*)file);
                XFileDialog_accept(file);
                XAPI_EXPECT(!XWidget_isVisible((XWidget*)file) &&
                            g_dlgSig.finished == 1 &&
                            g_dlgSig.filesSelected == 1 &&
                            g_dlgSig.fileSelected == 1,
                            "AnyFile+AcceptSave 已存在目标按已确认放行收口（对标 qfiledialog.cpp:2766-2774 覆盖确认分支的放行侧；无问询 UI 路径）");

                /* (e) DontConfirmOverwrite：免确认直接收口。 */
                XFileDialog_setOptions(
                    file,
                    (XFileDialogOptions)XFileDialog_DontConfirmOverwrite);
                dlg_sig_reset();
                XWidget_show((XWidget*)file);
                XFileDialog_accept(file);
                XAPI_EXPECT(g_dlgSig.finished == 1 &&
                            g_dlgSig.filesSelected == 1,
                            "DontConfirmOverwrite 免覆盖确认直接收口（对标 Qt testOption(DontConfirmOverwrite) 免询问分支）");
                XFileDialog_setOptions(file, 0);

                remove(pathA);
                remove(pathB);
                XClassDelete((XClass*)sa);
                XClassDelete((XClass*)sb);
                XClassDelete((XClass*)sg);
            }

            /* ---- NULL 边界：getter 返回空副本可释放 ----
             * 回归锁（apitest-dialogs ASan 泄漏）：只取一次副本、
             * 断言后即删（同文件 nameFilters(file) 两处既有套路）；
             * 条件里再取一次而丢弃即 Direct/Indirect leak。 */
            {
                XStringList* got = XFileDialog_nameFilters(NULL);
                XAPI_EXPECT(got != NULL,
                            "nameFilters(NULL) 返回空列表非 NULL（文档化：无效时返回空列表，调用方可释放）");
                if (got) XClassDelete((XClass*)got);
            }

            XClassDelete(file);
        }
    }

    /* ================================================================
     * 5b. XFileDialog 静态入口「取消保留出参」GUI 交互（Qt 6.8 语义）
     *     qfiledialog.cpp:2146-2148 / :2258-2260 / :2489-2491：静态入口
     *     只在 `execResult == QDialog::Accepted` 内写 `*selectedFilter`
     *     ⇒ 取消时调用方传入值必须原样保留。本族在 GUI 宿主（demo
     *     --apitest，有 XGuiApplication）内用定时器驱动真实模态框：
     *     改选第二条过滤器 → 点取消 → 断言出参仍是调用方哨兵值。
     *     无头 qt-align 宿主进不了 GUI 模态路径（xff_guiReady 假 ⇒ 桩
     *     路径），该侧由 XFileDialogAlignTest.c 的
     *     staticStubFilterIndexConvention 锁桩约定，并在该文件段首登记
     *     本项（无头无法自动化，GUI 宿主由本用例兑现）。
     * ================================================================ */
#if XAPPLICATION_ON && XGUIAPPLICATION_ON && XCOMBOBOX_ON && \
    XABSTRACTBUTTON_ON && XFILE_ON && XDIR_ON
    {
        XString* filters = XString_create_utf8("Text (*.txt);;All (*)");
        XString* initial = XString_create_utf8("Text (*.txt)");
        if (!filters || !initial) {
            XAPI_EXPECT(0, "GUI 取消用例夹具创建成功");
        } else {
            /* ① getOpenFileName_3（单选打开公共体）。 */
            {
                DlgFdCancelDriver* drv = dlgFdCancelBegin();
                if (!drv) {
                    XAPI_EXPECT(0, "GUI 取消①：取消驱动（定时器）创建成功"
                                   "——驱动缺失不得进 exec（无收口来源）");
                } else {
                    XString* out = NULL;
                    int outIndex = 7; /* 调用方传入值（哨兵：被改写即回归）。 */
                    out = XFileDialog_getOpenFileName_3(NULL, NULL, NULL,
                                                        filters, initial,
                                                        &outIndex, NULL);
                    XAPI_EXPECT(out != NULL &&
                                    XString_isEmpty_base((XContainer*)out),
                                "GUI 取消①：静态 getOpenFileName_3 返回空串");
                    XAPI_EXPECT(outIndex == 7,
                                "GUI 取消①：*selectedFilterIndex 保持调用方传入值 7（Qt 6.8 只在 Accepted 写出；qfiledialog.cpp:2146-2148）");
                    XAPI_EXPECT(drv->m_switched,
                                "GUI 取消①：取消前过滤器已改选为 All (*)（若取消路径仍写值，出参会是 1 而非 7）");
                    XAPI_EXPECT(drv->m_cancelled && drv->m_backstopHits == 0,
                                "GUI 取消①：经取消钮 clicked 收口（非 3s 兜底 reject）");
                    if (out) XClassDelete((XClass*)out);
                    dlgFdCancelEnd(drv);
                }
            }
            /* ② getOpenFileNames_3（多选公共体，qfiledialog.cpp:2258-2260）。 */
            {
                DlgFdCancelDriver* drv = dlgFdCancelBegin();
                if (!drv) {
                    XAPI_EXPECT(0, "GUI 取消②：取消驱动（定时器）创建成功");
                } else {
                    XStringList* out = NULL;
                    int outIndex = 7;
                    out = XFileDialog_getOpenFileNames_3(NULL, NULL, NULL,
                                                         filters, initial,
                                                         &outIndex, NULL);
                    XAPI_EXPECT(out != NULL &&
                                    XStringList_size_base(
                                        (const XContainer*)out) == 0,
                                "GUI 取消②：静态 getOpenFileNames_3 返回空列表");
                    XAPI_EXPECT(outIndex == 7,
                                "GUI 取消②：*selectedFilterIndex 保持调用方传入值 7（qfiledialog.cpp:2258-2260）");
                    XAPI_EXPECT(drv->m_switched && drv->m_cancelled &&
                                    drv->m_backstopHits == 0,
                                "GUI 取消②：改选过滤器后经取消钮正常收口");
                    if (out) XClassDelete((XClass*)out);
                    dlgFdCancelEnd(drv);
                }
            }
            /* ③ getSaveFileName_3（保存公共体，qfiledialog.cpp:2489-2491）。 */
            {
                DlgFdCancelDriver* drv = dlgFdCancelBegin();
                if (!drv) {
                    XAPI_EXPECT(0, "GUI 取消③：取消驱动（定时器）创建成功");
                } else {
                    XString* out = NULL;
                    int outIndex = 7;
                    out = XFileDialog_getSaveFileName_3(NULL, NULL, NULL,
                                                        filters, initial, 0,
                                                        &outIndex, NULL);
                    XAPI_EXPECT(out != NULL &&
                                    XString_isEmpty_base((XContainer*)out),
                                "GUI 取消③：静态 getSaveFileName_3 返回空串");
                    XAPI_EXPECT(outIndex == 7,
                                "GUI 取消③：*selectedFilterIndex 保持调用方传入值 7（qfiledialog.cpp:2489-2491）");
                    XAPI_EXPECT(drv->m_switched && drv->m_cancelled &&
                                    drv->m_backstopHits == 0,
                                "GUI 取消③：改选过滤器后经取消钮正常收口");
                    if (out) XClassDelete((XClass*)out);
                    dlgFdCancelEnd(drv);
                }
            }
            /* 静态路径 teardown 走 deleteLater：排空 DeferredDelete 再
             * 继续后续小节（与 qt-align 运行器同纪律，防延迟析构串场）。 */
            XCoreApplication_sendPostedEvents(NULL,
                                              XEVENT_TYPE_DEFERRED_DELETE);
        }
        if (filters) XClassDelete((XClass*)filters);
        if (initial) XClassDelete((XClass*)initial);
    }
#endif /* 静态入口取消出参 GUI 交互 */

    /* ================================================================
     * 6. XColorDialog（对标 QColorDialog）：当前色/选中色/选项/自定义与
     *    标准色表。
     *    注：getColor 静态便捷有应用实例即阻塞 exec，无头测试不调用。
     * ================================================================ */
    {
        XColor red = XColor_create_rgb(255, 0, 0, 255);
        XColor blue = XColor_create_rgb(0, 0, 255, 255);
        XColor green = XColor_create_rgb(0, 128, 0, 255);
        XColor fallbackWhite;
        XColorDialog* color;
        XColorDialog plain;
        XColor_init_rgb(&fallbackWhite, 255, 255, 255, 255);
        color = XColorDialog_create_ex(XCLASS_DEFAULT_MEMORY_TYPE, red,
                                       NULL, 0);
        XColorDialog_init_default(&plain, NULL); /* 栈实例：默认白。 */
        if (!color) {
            XAPI_EXPECT(0, "XColorDialog 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 初值 ---- */
            {
                XColor got = XColorDialog_currentColor(color);
                XAPI_EXPECT(XColor_equals(&got, &red),
                            "构造指定初色后 currentColor==红（对标 QColorDialog(parent, initial) 语义）");
            }
            {
                XColor white = XColor_create_rgb(255, 255, 255, 255);
                XColor got = XColorDialog_currentColor(&plain);
                XAPI_EXPECT(XColor_equals(&got, &white),
                            "init_default 后 currentColor==白（对标 QColorDialog 默认白色）");
            }
            {
                XColor got = XColorDialog_selectedColor(color);
                XAPI_EXPECT(!XColor_isValid(&got),
                            "构造后 selectedColor 为无效色（接受前无选中；qcolordialog.cpp:2298-2316，本机探针 C0）");
            }

            /* ---- setCurrentColor + currentColorChanged（实变才发射） ---- */
            XObject_connect((XObject*)color,
                              XSignal(XColorDialog_currentColorChanged_signal),
                              (XObject*)color, dlg_colorChangedSlot,
                              XConnectionType_Direct);
            XColorDialog_setCurrentColor(color, blue);
            {
                XColor got = XColorDialog_currentColor(color);
                XAPI_EXPECT(XColor_equals(&got, &blue) &&
                            g_dlgSig.currentColorChanged == 1 &&
                            XColor_equals(&g_dlgSig.lastColor, &blue),
                            "setCurrentColor(蓝) 回读并发射 currentColorChanged（对标 QColorDialog::setCurrentColor/currentColorChanged）");
            }
            XColorDialog_setCurrentColor(color, blue);
            XAPI_EXPECT(g_dlgSig.currentColorChanged == 1,
                        "等色重设不重复发射 currentColorChanged（对标 Qt 同色 setCurrentColor 不发信号）");

            /* ---- colorSelected 手动触发（头文件注明测试口径） ---- */
            XObject_connect((XObject*)color,
                              XSignal(XColorDialog_colorSelected_signal),
                              (XObject*)color, dlg_colorSelectedSlot,
                              XConnectionType_Direct);
            XColorDialog_colorSelected_signal(color, green);
            {
                XColor got = XColorDialog_selectedColor(color);
                XAPI_EXPECT(XColor_equals(&got, &green) &&
                            g_dlgSig.colorSelected == 1,
                            "colorSelected 手动触发置 selectedColor==绿（头文件注明由应用在接受动作处触发）");
            }

            /* ---- 选项位（位值与 Qt 6.8.3 qcolordialog.h 一致） ---- */
            XAPI_EXPECT(XColorDialog_options(&plain) == 0,
                        "默认 options==0（对标 QColorDialog 默认无选项位）");
            XColorDialog_setOption(&plain, XColorDialog_ShowAlphaChannel, true);
            XAPI_EXPECT(XColorDialog_testOption(&plain,
                                                XColorDialog_ShowAlphaChannel),
                        "setOption(ShowAlphaChannel)/testOption 对称（对标 QColorDialog::setOption/testOption）");
            XColorDialog_setOptions(&plain,
                                    (XColorDialogOptions)XColorDialog_NoButtons |
                                    (XColorDialogOptions)XColorDialog_DontUseNativeDialog);
            XAPI_EXPECT(XColorDialog_options(&plain) == 0x6,
                        "setOptions(NoButtons|DontUseNative)==0x6（对标 Qt 位值 0x2|0x4，头文件注明与 qcolordialog.h 一致）");

            /* ---- 自定义颜色表（16 槽） ---- */
            XAPI_EXPECT(XColorDialog_customCount(color) == 16,
                        "customCount 恒 16（qplatformdialoghelper.cpp:362-365 CustomColorCount；与已设槽数无关）");
            XColorDialog_setCustomColor(color, 0, green);
            {
                XColor got = XColorDialog_customColor(color, 0);
                XAPI_EXPECT(XColorDialog_customCount(color) == 16 &&
                            XColor_equals(&got, &green),
                            "setCustomColor(0) 后回读一致且 customCount 仍 16（对标 QColorDialog::setCustomColor/customColor）");
            }
            {
                XColor got = XColorDialog_customColor(&plain, -1);
                XColor got2 = XColorDialog_customColor(&plain, 99);
                XAPI_EXPECT(XColor_equals(&got, &fallbackWhite) &&
                            XColor_equals(&got2, &fallbackWhite) &&
                            XColor_isValid(&got) && XColor_isValid(&got2),
                            "customColor(-1/99) 越界返回不透明白有效色（qplatformdialoghelper.cpp:367-371）");
            }

            /* ---- 标准颜色表（48 槽） ---- */
            XColorDialog_setStandardColor(&plain, 0, red);
            {
                XColor got = XColorDialog_standardColor(&plain, 0);
                XAPI_EXPECT(XColor_equals(&got, &red),
                            "setStandardColor(0) 后 standardColor 回读（对标 QColorDialog::setStandardColor/standardColor）");
            }
            {
                XColor got = XColorDialog_standardColor(&plain, -1);
                XAPI_EXPECT(XColor_equals(&got, &fallbackWhite) &&
                            XColor_isValid(&got),
                            "standardColor(-1) 越界返回不透明白有效色（qplatformdialoghelper.cpp:392-396）");
            }

            /* ---- 色表进程级共享（对标 Qt 五函数 static 语义，
             *      qcolordialog.h:60-64：自定义颜色全进程共享）---- */
            {
                XColor got = XColorDialog_customColor(&plain, 0);
                XAPI_EXPECT(XColor_equals(&got, &green) &&
                            XColorDialog_customCount(&plain) == 16,
                            "customColor 跨实例共享：实例 A 写入、实例 B 读回同色（customCount 恒 16；对标 Qt static 表）");
            }
            {
                XColor got = XColorDialog_standardColor(color, 0);
                XAPI_EXPECT(XColor_equals(&got, &red),
                            "standardColor 跨实例共享：实例 B 写入、实例 A 读回同色（对标 Qt static 表）");
            }

            /* ---- done 收口（对标 QColorDialog::done，
             *      qcolordialog.cpp:2303-2316）---- */
            XColorDialog_done(color, 0);
            {
                XColor got = XColorDialog_selectedColor(color);
                XAPI_EXPECT(!XColor_isValid(&got) &&
                            XDialog_result(&color->m_base) == 0,
                            "done(Rejected) 复位 selectedColor 为失效色且转发结果码（对标 else 分支 selectedQColor=QColor()）");
            }
            XColorDialog_setCurrentColor(color, blue);
            dlg_sig_reset();
            XColorDialog_done(color, 1);
            {
                XColor got = XColorDialog_selectedColor(color);
                XAPI_EXPECT(XColor_equals(&got, &blue) &&
                            g_dlgSig.colorSelected >= 1 &&
                            XColor_equals(&g_dlgSig.lastColor, &blue),
                            "done(Accepted) 把 currentColor 写入 selectedColor 并发射 colorSelected（对标 if 分支 emit colorSelected）");
            }

            /* ---- open_2：连 colorSelected（对标 QColorDialog::open，
             *      qcolordialog.cpp:2179-2186）+ 关闭自动断开 ---- */
            XColorDialog_open_2(color, (XObject*)color, dlg_openColorSlot);
            XAPI_EXPECT(XWidget_isVisible((XWidget*)color) &&
                        g_dlgSig.openColorFired == 0,
                        "open_2 显示对话框且未误触发（open 只连接不发射）");
            dlg_sig_reset();
            XColorDialog_done(color, 1);
            XAPI_EXPECT(g_dlgSig.openColorFired == 1 &&
                        XColor_equals(&g_dlgSig.openColorPayload, &blue),
                        "open_2 连接的 member 收到 colorSelected 颜色载荷（对标 Qt 文档 'connects its colorSelected() signal'）");
            XColorDialog_done(color, 1);
            XAPI_EXPECT(g_dlgSig.openColorFired == 1,
                        "done 收口后 open_2 连接自动断开（对标 receiverToDisconnectOnClose 关闭断开）");

            /* ---- open：窗口模态显示并立即返回（对标 QDialog::open，
             *      qdialog.cpp:509-526；不进本地事件循环） ---- */
            XColorDialog_open(color);
            XAPI_EXPECT(XWidget_isVisible((XWidget*)color),
                        "open() 显示对话框（对标 QDialog::open：临时窗口模态显示并立即返回，qdialog.cpp:509-526）");
            XWidget_hide((XWidget*)color);

            /* ---- NULL 边界：返回无效色 ---- */
            {
                XColor got = XColorDialog_currentColor(NULL);
                XAPI_EXPECT(!XColor_isValid(&got),
                            "currentColor(NULL) 返回无效色（文档化：无效时返回无效 XColor）");
            }

            XClassDelete(color);
        }
        XClassDeinit(&plain); /* 栈实例反初始化。 */
    }

    /* ================================================================
     * 7. XProgressDialog（对标 QProgressDialog）：范围/值/autoReset/
     *    autoClose/取消/自定义子控件。
     * ================================================================ */
    {
        XProgressDialog* pd = XProgressDialog_create(NULL, 0);
        if (!pd) {
            XAPI_EXPECT(0, "XProgressDialog 堆构造成功");
        } else {
            dlg_sig_reset();

            /* ---- 默认值（Qt 6.8 QProgressDialog 构造默认） ---- */
            XAPI_EXPECT(XProgressDialog_minimum(pd) == 0 &&
                        XProgressDialog_maximum(pd) == 100 &&
                        XProgressDialog_value(pd) == -1,
                        "默认范围 [0,100]、value==minimum-1==-1 忙态哨兵（qprogressbar.cpp:220-228；账本 230）");
            XAPI_EXPECT(XProgressDialog_autoReset(pd) &&
                        XProgressDialog_autoClose(pd),
                        "默认 autoReset/autoClose 均 true（对标 QProgressDialog 默认）");
            XAPI_EXPECT(XProgressDialog_minimumDuration(pd) == 4000,
                        "默认 minimumDuration==4000ms（对标 QProgressDialog 默认 4 秒）");
            XAPI_EXPECT(!XProgressDialog_wasCanceled(pd),
                        "默认 wasCanceled==false（对标 QProgressDialog::wasCanceled 初始 false）");

            /* ---- 范围往返与钳制 ---- */
            XProgressDialog_setRange(pd, 10, 20);
            XAPI_EXPECT(XProgressDialog_minimum(pd) == 10 &&
                        XProgressDialog_maximum(pd) == 20,
                        "setRange(10,20) 回读（对标 QProgressDialog::setRange）");
            XProgressDialog_setRange(pd, 50, 20);
            XAPI_EXPECT(XProgressDialog_minimum(pd) == 50 &&
                        XProgressDialog_maximum(pd) == 50,
                        "setRange(50,20) 后 min==max==50（max 钳到 min，不是交换；qprogressbar.cpp:315-327，本机探针）");
            XProgressDialog_setRange(pd, 0, 100);

            /* ---- setValue 越界忽略与达最大值复位 ---- */
            XProgressDialog_setValue(pd, 40);
            XAPI_EXPECT(XProgressDialog_value(pd) == 40,
                        "setValue(40) 区间内写入生效（对标 QProgressDialog::setValue）");
            XProgressDialog_setValue(pd, 150);
            XAPI_EXPECT(XProgressDialog_value(pd) == 40,
                        "setValue(150) 越界不改变当前值（qprogressbar.cpp:277-294 outside range has no effect）");
            XProgressDialog_setValue(pd, -5);
            XAPI_EXPECT(XProgressDialog_value(pd) == 40,
                        "setValue(-5) 越界不改变当前值（同上）");
            XProgressDialog_setValue(pd, 100);
            XAPI_EXPECT(XProgressDialog_value(pd) == -1,
                        "setValue(100) 达最大值且 autoReset 时复位为 minimum-1==-1（对标 Qt reset 哨兵）");
            XProgressDialog_setValue(pd, 60);
            XProgressDialog_setAutoReset(pd, false);
            XProgressDialog_setValue(pd, 100);
            XAPI_EXPECT(XProgressDialog_value(pd) == 100,
                        "autoReset=false 时 setValue(100) 保持 100 不复位（对标 Qt autoReset=false 关闭达峰复位）");
            XProgressDialog_setAutoReset(pd, true);

            /* ---- reset：复位到 minimum-1；autoClose 隐藏 ---- */
            XProgressDialog_setValue(pd, 50);
            XProgressDialog_reset(pd);
            XAPI_EXPECT(XProgressDialog_value(pd) == -1 &&
                        !XProgressDialog_wasCanceled(pd),
                        "reset() 值复位为 minimum-1 忙态哨兵且清取消标记（qprogressbar.cpp:220-228）");
            XWidget_show((XWidget*)pd);
            XProgressDialog_reset(pd);
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)pd),
                        "autoClose=true 时 reset() 隐藏对话框（对标 Qt reset 在 autoClose 时 hide）");

            /* ---- cancel()：**不发信号**（Qt qprogressdialog.cpp:580-587：
             *      cancel 只做 forceHide/reset/cancellationFlag），置
             *      wasCanceled + 复位 + 强制隐藏 ---- */
            XObject_connect((XObject*)pd,
                              XSignal(XProgressDialog_canceled_signal),
                              (XObject*)pd, dlg_canceledSlot,
                              XConnectionType_Direct);
            XProgressDialog_setValue(pd, 70);
            XWidget_show((XWidget*)pd);
            XProgressDialog_cancel(pd);
            XAPI_EXPECT(XProgressDialog_wasCanceled(pd) &&
                        g_dlgSig.canceled == 0 &&
                        XProgressDialog_value(pd) == -1,
                        "cancel() 置 wasCanceled 并复位到 minimum-1，且**不发射 canceled()**（对齐 QProgressDialog::cancel，信号只由按钮/快捷键发）");
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)pd),
                        "cancel() 无条件隐藏（对标 Qt 取消时 forceHide，即使 autoClose=false）");

            /* ---- 取消按钮点击：clicked → canceled() → cancel() ----
             * Qt 构造期 connect(d->cancel, clicked, this, canceled) +
             * connect(canceled, cancel())（qprogressdialog.cpp:80/373）。 */
            {
                XPushButton* cb = XPushButton_create(NULL, 0);
                XAPI_EXPECT(cb != NULL, "自定义取消按钮构造");
                if (cb) {
                    XProgressDialog_setCancelButton(pd, cb);
                    dlg_sig_reset();
                    XProgressDialog_setValue(pd, 30);
                    XWidget_show((XWidget*)pd);
                    XAbstractButton_click((XAbstractButton*)cb);
                    XAPI_EXPECT(g_dlgSig.canceled == 1 &&
                                XProgressDialog_wasCanceled(pd) &&
                                XProgressDialog_value(pd) == -1,
                                "取消按钮点击发一次 canceled() 并收口 cancel()（点击链路对齐 Qt）");
                    XAPI_EXPECT(!XWidget_isVisible((XWidget*)pd),
                                "取消按钮点击后对话框隐藏");
                }
            }

            /* ---- init_full 完整构造（栈实例，避免对已构造堆对象二次
             *      init；对标 QProgressDialog 完整参构造） ---- */
            {
                XProgressDialog pd2;
                XString* lt = XString_create_utf8("处理中");
                XString* ct = XString_create_utf8("停止");
                XProgressDialog_init_full(&pd2, lt, ct, 10, 20, NULL);
                XClassDelete((XClass*)lt);
                XClassDelete((XClass*)ct);
                XAPI_EXPECT(XProgressDialog_minimum(&pd2) == 10 &&
                            XProgressDialog_maximum(&pd2) == 20,
                            "init_full(标签,取消文本,10,20) 设置范围（对标 QProgressDialog 完整参构造）");
                XClassDeinit(&pd2);
            }

            /* ---- 标签文本往返 ---- */
            {
                XString* t = XString_create_utf8("复制中...");
                XProgressDialog_setLabelText(pd, t);
                XClassDelete((XClass*)t);
            }
            XAPI_EXPECT(dlg_str_eq_take(XProgressDialog_labelText(pd),
                                        "复制中..."),
                        "setLabelText→labelText 往返（对标 QProgressDialog::setLabelText/labelText）");

            /* ---- 自定义标签（所有权转移 + 文本转发） ---- */
#if XWIDGET_ON && XFRAME_ON && XLABEL_ON
            {
                XLabel* label = XLabel_create(NULL, 0);
                XProgressDialog_setLabel(pd, label);
                XAPI_EXPECT(XProgressDialog_label(pd) == label,
                            "setLabel 后 label 回读（对标 QProgressDialog::setLabel 接管所有权）");
                {
                    XString* t = XString_create_utf8("自定义标签文本");
                    XProgressDialog_setLabelText(pd, t);
                    XClassDelete((XClass*)t);
                }
                XAPI_EXPECT(dlg_str_eq_take(XProgressDialog_labelText(pd),
                                            "自定义标签文本"),
                            "存在自定义标签时 labelText 转发到标签（对标 Qt：setLabel 后 labelText 读标签文本）");
                /* label 所有权已转移给对话框，随 pd 释放，不再手动删。 */
            }
#endif /* XWIDGET_ON && XFRAME_ON && XLABEL_ON */

            /* ---- 自定义取消按钮（所有权转移 + 点击→cancel 链） ---- */
#if XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON
            {
                XPushButton* btn = XPushButton_create(NULL, 0);
                XProgressDialog_setCancelButton(pd, btn);
                XAPI_EXPECT(XProgressDialog_cancelButton(pd) == btn,
                            "setCancelButton 后 cancelButton 回读（对标 QProgressDialog::setCancelButton 接管所有权）");
                {
                    XString* t = XString_create_utf8("停止");
                    XProgressDialog_setCancelButtonText(pd, t);
                    XClassDelete((XClass*)t);
                }
                XAPI_EXPECT(strcmp(xapi_u8(
                                 XAbstractButton_text((XAbstractButton*)btn)),
                                 "停止") == 0,
                            "setCancelButtonText 转发到自定义按钮文本（对标 Qt：存在取消按钮时文本转发）");
                dlg_sig_reset();
                XProgressDialog_setValue(pd, 30);
                XAbstractButton_click((XAbstractButton*)btn);
                XAPI_EXPECT(XProgressDialog_wasCanceled(pd) &&
                            g_dlgSig.canceled == 1 &&
                            XProgressDialog_value(pd) == -1,
                            "点击自定义取消按钮走 cancel() 链并复位 minimum-1（对标 Qt clicked→canceled→cancel 链路）");
                XProgressDialog_setCancelButton(pd, NULL);
                XAPI_EXPECT(XProgressDialog_cancelButton(pd) == NULL,
                            "setCancelButton(NULL) 移除取消按钮（对标 Qt：NULL 表示不再显示取消按钮；旧按钮随对话框释放）");
            }
#endif /* XWIDGET_ON && XABSTRACTBUTTON_ON && XPUSHBUTTON_ON */

            /* ---- setBar：接管所有权（qprogressdialog.cpp:425-444：
             *      if (!bar) qWarning + return; delete d->bar; d->bar = bar;
             *      adoptChildWidget(bar)） ---- */
            {
                XProgressBar* bar = XProgressBar_create(NULL, 0);
                XAPI_EXPECT(bar != NULL, "setBar 用例：堆进度条创建成功");
                if (bar) {
                    XProgressDialog_setBar(pd, bar);
                    XAPI_EXPECT(XWidget_parentWidget((XWidget*)bar) ==
                                    (XWidget*)pd,
                                "setBar 接管所有权并挂为对话框子控件（qprogressdialog.cpp adoptChildWidget）");
                    XProgressDialog_setBar(pd, NULL);
                    XAPI_EXPECT(XWidget_parentWidget((XWidget*)bar) ==
                                    (XWidget*)pd,
                                "setBar(NULL) 为无操作（Qt qWarning 后 return，不清除已设进度条）");
                    /* bar 随 pd 析构级联释放，不再手动 XClassDeinit/Delete。 */
                }
            }

            /* ---- forceShow ---- */
            XWidget_hide((XWidget*)pd);
            XProgressDialog_forceShow(pd);
            XAPI_EXPECT(XWidget_isVisible((XWidget*)pd),
                        "forceShow 立即显示（对标 QProgressDialog::forceShow）");
            XWidget_hide((XWidget*)pd);

            /* ---- NULL 边界（文档化 NULL 安全） ---- */
            XAPI_EXPECT(XProgressDialog_minimum(NULL) == 0 &&
                        XProgressDialog_maximum(NULL) == 100 &&
                        XProgressDialog_value(NULL) == 0 &&
                        !XProgressDialog_wasCanceled(NULL) &&
                        XProgressDialog_autoReset(NULL) &&
                        XProgressDialog_autoClose(NULL) &&
                        XProgressDialog_minimumDuration(NULL) == 4000,
                        "NULL 入参 getter 安全（NULL 返回各 getter 的文档化缺省：minimum 0/maximum 100/value 0；value 的忙态哨兵只适用于实例）");

            XClassDelete(pd);
        }
    }

#if XWIDGET_ON && XWIZARD_ON

    /* ================================================================
     * 8. XWizard + XWizardPage（对标 QWizard/QWizardPage）：页属性、
     *    四虚槽默认、导航（next/back/restart）、访问史、字段、按钮。
     * ================================================================ */
    {
        XWizardPage* p0 = XWizardPage_create(NULL, 0);
        XWizardPage* p1 = NULL;
        XWizardPage* p2 = NULL;
        XWizardPage* p3 = NULL;
        XWizard* wiz;
        int ids[4];
        if (!p0) {
            XAPI_EXPECT(0, "XWizardPage 堆构造成功");
            wiz = NULL;
        } else {
            /* ---- XWizardPage 默认值与页属性 ---- */
            XAPI_EXPECT(xapi_cstr(XWizardPage_title(p0))[0] == '\0' &&
                        xapi_cstr(XWizardPage_subTitle(p0))[0] == '\0',
                        "页默认 title/subTitle 空串（对标 QWizardPage 默认无标题）");
            XWizardPage_setTitle(p0, "第 1 步");
            XWizardPage_setSubTitle(p0, "请填写资料");
            XAPI_EXPECT(strcmp(xapi_cstr(XWizardPage_title(p0)), "第 1 步") == 0 &&
                        strcmp(xapi_cstr(XWizardPage_subTitle(p0)), "请填写资料") == 0,
                        "setTitle/setSubTitle 回读（对标 QWizardPage::setTitle/setSubTitle）");
            XAPI_EXPECT(XWizardPage_isComplete_base(p0),
                        "页默认 isComplete==true（对标 Qt 6.8.3 QWizardPage::isComplete 默认 true）");
            XWizardPage_setComplete(p0, false);
            XAPI_EXPECT(!XWizardPage_isComplete_base(p0),
                        "setComplete(false) 回读（对标 QWizardPage::setComplete）");
            XWizardPage_setComplete(p0, true);
            XAPI_EXPECT(!XWizardPage_isCommitPage(p0) &&
                        XWizardPage_isFinalPage(p0),
                        "页默认非提交页；独立页 isFinalPage()==true（无向导 nextId()==-1 推导，qwizard.cpp:3664-3680）");
            XWizardPage_setCommitPage(p0, true);
            XWizardPage_setFinalPage(p0, true);
            XAPI_EXPECT(XWizardPage_isCommitPage(p0) &&
                        XWizardPage_isFinalPage(p0),
                        "setCommitPage/setFinalPage 回读（对标 QWizardPage 同名属性；本库仅存储状态）");
            XWizardPage_setCommitPage(p0, false);
            XWizardPage_setFinalPage(p0, false);
            /* Qt 的 explicitlyFinal=false 回落 nextId()==-1 推导；独立页
             * 的默认 nextId() 为 -1 ⇒ isFinalPage()==true（qwizard.cpp:
             * 3664-3680，本机探针 standalone==1；账本 239）。 */
            XAPI_EXPECT(XWizardPage_isFinalPage(p0),
                        "未加入向导的独立页 isFinalPage()==true（nextId()==-1 推导；qwizard.cpp:3664-3680）");
            XAPI_EXPECT(XWizardPage_validatePage_base(p0),
                        "validatePage 默认实现返回 true（对标 Qt 6.8.3 默认校验通过）");
            XAPI_EXPECT(XWizardPage_nextId_base(p0) == -1,
                        "无所属向导时 nextId 默认 -1（对标 QWizardPage::nextId 无 wizard 返回 -1）");
            XAPI_EXPECT(XWizardPage_wizard(p0) == NULL,
                        "页默认 wizard()==NULL（对标 QWizardPage::wizard 未加入向导）");
            XAPI_EXPECT(xapi_cstr(XWizardPage_buttonText(p0,
                                                XWizardButton_NextButton))[0] == '\0',
                        "页默认无自定义按钮文本（对标 QWizardPage::buttonText 未设为空）");
            XWizardPage_setButtonText(p0, XWizardButton_NextButton, "前进");
            XAPI_EXPECT(strcmp(XWizardPage_buttonText(p0,
                                                      XWizardButton_NextButton),
                               "前进") == 0,
                        "setButtonText(Next, 前进) 页级回读（对标 QWizardPage::setButtonText/buttonText）");
            XWizardPage_setPixmap_2(p0, 0, "banner.png");
            {
                const XString* px = XWizardPage_pixmap(
                    p0, (int)XWizardPixmap_WatermarkPixmap);
                /* 四槽独立存储（qwizard.cpp:3485-3515）：which=0 是
                 * Watermark，其它槽未设时回落向导同槽（未挂向导 ⇒ NULL）。 */
                XAPI_EXPECT(px && strcmp(xapi_u8(px), "banner.png") == 0,
                            "setPixmap_2(Watermark) 回读页面槽（qwizard.cpp:3485-3515 四槽独立）");
                XAPI_EXPECT(XWizardPage_pixmap(
                                p0, (int)XWizardPixmap_LogoPixmap) == NULL &&
                            XWizardPage_pixmap(
                                p0, (int)XWizardPixmap_BannerPixmap) == NULL,
                            "未设槽位不串到 Watermark：Logo/Banner 回落向导槽且未挂向导 ⇒ NULL（qwizard.cpp:3503-3515；账本 244/292）");
            }
            /* completeChanged：setComplete 实变时发射（对标
             * QWizardPage::completeChanged 联动向导按钮刷新）。 */
            XObject_connect((XObject*)p0,
                              XSignal(XWizardPage_completeChanged_signal),
                              (XObject*)p0, dlg_completeChangedSlot,
                              XConnectionType_Direct);
            XWizardPage_setComplete(p0, false);
            XWizardPage_setComplete(p0, true);
            XAPI_EXPECT(g_dlgSig.completeChanged == 2,
                        "setComplete 两次实变发射 completeChanged 两次（对标 completeChanged 由 setComplete 触发）");

            /* ---- XWizard 默认值 ---- */
            wiz = XWizard_create(NULL, 0);
            if (!wiz) {
                XAPI_EXPECT(0, "XWizard 堆构造成功");
                XClassDelete(p0); /* 无父堆页对象失败分支自释（对标 1755 行 XClassDelete 惯用法）。 */
                p0 = NULL;
            } else {
                dlg_sig_reset();
                XObject_connect((XObject*)wiz,
                                  XSignal(XWizard_currentIdChanged_signal),
                                  (XObject*)wiz, dlg_currentIdChangedSlot,
                                  XConnectionType_Direct);
                XObject_connect((XObject*)wiz,
                                  XSignal(XWizard_pageAdded_signal),
                                  (XObject*)wiz, dlg_pageAddedSlot,
                                  XConnectionType_Direct);
                XObject_connect((XObject*)wiz,
                                  XSignal(XWizard_pageRemoved_signal),
                                  (XObject*)wiz, dlg_pageRemovedSlot,
                                  XConnectionType_Direct);
                XAPI_EXPECT(XWizard_wizardStyle(wiz) ==
                            XWizardStyle_ClassicStyle,
                            "向导默认样式==ClassicStyle(0)（对标 QWizard 默认 ClassicStyle）");
                XWizard_setWizardStyle(wiz, XWizardStyle_AeroStyle);
                XAPI_EXPECT(XWizard_wizardStyle(wiz) == XWizardStyle_AeroStyle,
                            "setWizardStyle(AeroStyle) 回读（对标 QWizard::setWizardStyle）");
                XAPI_EXPECT(XWizard_options(wiz) == 0,
                            "向导默认 options==0（对标 QWizard 默认无选项）");
                XWizard_setOption(wiz, XWizardOption_HaveHelpButton, true);
                XAPI_EXPECT(XWizard_testOption(wiz,
                                               XWizardOption_HaveHelpButton),
                            "setOption(HaveHelpButton)/testOption 对称（对标 QWizard::setOption/testOption）");
                XWizard_setOptions(wiz, 0);
                XAPI_EXPECT(XWizard_options(wiz) == 0,
                            "setOptions(0) 整体复位（对标 QWizard::setOptions 覆盖式）");

                /* ---- 内建按钮与登记按钮（内建按钮依赖 XPUSHBUTTON_ON） ---- */
#if XPUSHBUTTON_ON
                XAPI_EXPECT(XWizard_button(wiz, XWizardButton_BackButton) != NULL &&
                            XWizard_button(wiz, XWizardButton_NextButton) != NULL &&
                            XWizard_button(wiz, XWizardButton_FinishButton) != NULL &&
                            XWizard_button(wiz, XWizardButton_CancelButton) != NULL,
                            "内建 上一页/下一页/完成/取消 按钮反查非空（对标 QWizard::button 返回内建导航按钮）");
                {
                    struct XAbstractButton* custom =
                        (struct XAbstractButton*)XPushButton_create(NULL, 0);
                    XWizard_setButton(wiz, XWizardButton_CommitButton, custom);
                    XAPI_EXPECT(XWizard_button(wiz,
                                               XWizardButton_CommitButton) == custom,
                                "setButton 登记 Commit 槽后 button 反查（对标 QWizard::setButton/button）");
                    /* [C5] Qt 接管语义：setButton(NULL) 会 delete 旧登记按钮并
                     * ensureButton 重建预建按钮 ⇒ 旧按钮不再归调用方，不能手工释放
                     * （指针地址可能被新按钮复用）。 */
                    XWizard_setButton(wiz, XWizardButton_CommitButton, NULL);
                    XAPI_EXPECT(XWizard_button(wiz,
                                               XWizardButton_CommitButton) != NULL,
                                "setButton(NULL) 重建内建按钮（对齐 qwizard.cpp:2710-2711 ensureButton）");
                }
                {
                    struct XAbstractButton* nextBtn =
                        XWizard_button(wiz, XWizardButton_NextButton);
                    const XString* nextText = nextBtn
                        ? XAbstractButton_text(nextBtn) : NULL;
                    XAPI_EXPECT(nextText &&
                                strcmp(xapi_u8(nextText),
                                       "下一页 >") == 0,
                                "内建下一页按钮回退文本=下一页 >（本库中文默认文本表，对标 Qt 经翻译的默认按钮文本）");
                }
                XAPI_EXPECT(XWizard_button(wiz, XWizardButton_CommitButton) != NULL,
                            "button(CommitButton) 构造即非空（qwizard.cpp:661-664 ensureButton 预建九槽；账本 242）");
                {
                    struct XAbstractButton* helpBtn =
                        XWizard_button(wiz, XWizardButton_HelpButton);
                    XAPI_EXPECT(helpBtn != NULL &&
                                XWidget_isHidden((XWidget*)helpBtn),
                                "button(HelpButton) 构造即非空且缺省隐藏（HaveHelpButton 只切显隐；账本 242）");
                }
#endif /* XPUSHBUTTON_ON */
                XAPI_EXPECT(strcmp(XWizard_buttonText(wiz,
                                               XWizardButton_CancelButton),
                                   "取消") == 0,
                            "向导级 buttonText 缺省返回本地化标准文本「取消」（qwizard.cpp:620-641 buttonDefaultText，账本 241）");
                XWizard_setButtonText(wiz, XWizardButton_NextButton, "继续");
                XAPI_EXPECT(strcmp(XWizard_buttonText(wiz,
                                                      XWizardButton_NextButton),
                                   "继续") == 0,
                            "setButtonText(Next, 继续) 向导级回读（对标 QWizard::setButtonText/buttonText）");
                XWizard_setButtonText(wiz, XWizardButton_NextButton, "");
                XAPI_EXPECT(xapi_cstr(XWizard_buttonText(wiz,
                                               XWizardButton_NextButton))[0] == '\0',
                            "显式 setButtonText(which,\"\") 返回空串（m_buttonTextCustom 区分「设过空」与「未设」；账本 241）");

                /* ---- 页登记与导航 ---- */
                XAPI_EXPECT(XWizard_addPage(wiz, p0) == 0,
                            "addPage(p0) 返回页索引 0（对标 QWizard::addPage 返回页 id）");
                p1 = XWizardPage_create(NULL, 0);
                p2 = XWizardPage_create(NULL, 0);
                XWizard_addPage(wiz, p1);
                XWizard_addPage(wiz, p2);
                XAPI_EXPECT(XWizard_pageIds(wiz, NULL, 0) == 3 &&
                            XWizard_page(wiz, 1) == p1,
                            "addPage×3 后 pageCount==3 且 page(1) 反查（对标 QWizard::pageCount/page）");
                XAPI_EXPECT(XWizardPage_wizard(p1) == wiz,
                            "addPage 后页 wizard()==向导（对标 QWizardPage::wizard 登记归属）");
                XAPI_EXPECT(XWizard_currentId(wiz) == -1 &&
                            XWizard_currentPage(wiz) == NULL &&
                            !XWizard_hasVisitedPage(wiz, 0) &&
                            !p0->m_initialized,
                            "addPage 不进入页面（对齐 Qt：show 前 currentId==-1、页未初始化/未访问）");
                /* [2026-11-23 C4] 首显（restart 等价）才进入起始页。 */
                XWizard_restart(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 0 &&
                            XWizard_currentPage(wiz) == p0 &&
                            XWizard_hasVisitedPage(wiz, 0),
                            "首显进入起始页：currentId==0 且已访问（对齐 QWizard::setVisible→restart）");
                XAPI_EXPECT(p0->m_initialized,
                            "首显进入触发 initializePage（对标 QWizard showEvent 首进触发 initializePage；经公开结构字段观察）");
                XAPI_EXPECT(g_dlgSig.pageAdded == 3,
                            "pageAdded(index) 发射三次（对标 QWizard::pageAdded，Qt 6.5+ 信号）");
                g_dlgSig.currentIdChanged = 0;
                XWizard_setCurrentId(wiz, 1);
                XAPI_EXPECT(XWizard_currentId(wiz) == 1 &&
                            g_dlgSig.currentIdChanged == 1 &&
                            g_dlgSig.lastCurrentId == 1,
                            "setCurrentIndex(1) 切页并发射 currentIdChanged(1)（对标 QWizard::currentIdChanged 载荷）");
                XWizard_setCurrentId(wiz, -1);
                XWizard_setCurrentId(wiz, 99);
                XAPI_EXPECT(XWizard_currentId(wiz) == 1,
                            "setCurrentIndex 越界索引被忽略（头文件注明越界忽略，对标 setCurrentId 非法 id 不动）");
                XAPI_EXPECT(XWizard_hasVisitedPage(wiz, 0) &&
                            XWizard_hasVisitedPage(wiz, 1) &&
                            !XWizard_hasVisitedPage(wiz, 2),
                            "访问史：0/1 已访问、2 未访问（对标 QWizard::hasVisitedPage）");
                XAPI_EXPECT(XWizard_visitedIds(wiz, NULL, 0) == 2,
                            "visitedIds 计数模式==2（对标 QWizard::visitedIds 数量）");
                XAPI_EXPECT(XWizard_visitedIds(wiz, ids, 4) == 2 &&
                            ids[0] == 0 && ids[1] == 1,
                            "visitedIds 写入模式按升序 {0,1}（头文件注明按索引升序）");
                XAPI_EXPECT(XWizard_pageIds(wiz, NULL, 0) == 3,
                            "pageIds 计数==3（对标 QWizard::pageIds 全部页 id）");
                XAPI_EXPECT(XWizard_pageIds(wiz, ids, 4) == 3 &&
                            ids[2] == 2,
                            "pageIds 写入模式 {0,1,2}（头文件注明覆盖全部已登记页）");

                /* ---- next/back 与校验 ---- */
                XWizard_next(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 2,
                            "next() 经校验后进至页 2（对标 QWizard::next：validateCurrentPage→nextId→前进）");
                XWizard_next(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 2,
                            "末页 next() 不再前进（对标 QWizard 末页 next 无后续页不动）");
                XWizardPage_setComplete(p2, false);
                XAPI_EXPECT(!XWizard_validateCurrentPage(wiz),
                            "当前页 isComplete=false 时校验判负（对标 QWizard::validateCurrentPage 先查 complete）");
                XWizard_next(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 2,
                            "校验不过 next() 停留当前页（对标 QWizard next 被校验阻塞）");
                XWizardPage_setComplete(p2, true);
                XAPI_EXPECT(XWizard_validateCurrentPage(wiz),
                            "恢复 complete 后校验通过（分派 validatePage 默认 true）");
                XWizard_back(wiz);
                XWizard_back(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 0,
                            "back() 两步回到页 0（对标 QWizard::back 逐页后退）");
                XWizard_back(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 0,
                            "首页 back() 不动（对标 QWizard 首页无上页）");
                XAPI_EXPECT(!p1->m_initialized,
                            "back 离开页 1 时 cleanupPage 并复位初始化标记（对标 QWizard 后退触发 cleanupPage；结构字段观察）");
                XWizard_setOption(wiz, XWizardOption_IndependentPages, true);
                XWizard_setCurrentId(wiz, 1);
                XWizard_back(wiz);
                XAPI_EXPECT(p1->m_initialized,
                            "IndependentPages 时 back 跳过 cleanupPage（对标 Qt 该选项下页面独立不清理；头文件注明）");
                XWizard_setOption(wiz, XWizardOption_IndependentPages, false);

                /* ---- restart 与起始页 ---- */
                XWizard_setStartId(wiz, 1);
                XAPI_EXPECT(XWizard_startId(wiz) == 1,
                            "setStartIndex(1)/startIndex 回读（对标 QWizard::setStartId/startId；宏别名同一实现）");
                XWizard_restart(wiz);
                XAPI_EXPECT(XWizard_currentId(wiz) == 1 &&
                            !XWizard_hasVisitedPage(wiz, 0) &&
                            XWizard_hasVisitedPage(wiz, 1),
                            "restart 后回到起始页 1 且访问史清零（对标 QWizard::restart 复位历史）");
                XAPI_EXPECT(p1->m_initialized,
                            "restart 重新触发起始页 initializePage（对标 restart 复位 initialized 后重进）");
                XWizard_setStartId(wiz, 0);

                /* ---- removePage / setPage ---- */
                p3 = XWizardPage_create(NULL, 0);
                XWizard_addPage(wiz, p3);
                XWizard_removePage(wiz, 0);
                XAPI_EXPECT(XWizard_pageIds(wiz, NULL, 0) == 3 &&
                            XWizard_page(wiz, 0) == NULL &&
                            XWizard_page(wiz, 1) == p1 &&
                            XWizardPage_wizard(p0) == NULL,
                            "removePage(0) 按 id 删除且不左移页 id：page(0)==NULL、page(1)==p1（qwizard.cpp removePage/pageMap，账本 236）");
                XAPI_EXPECT(g_dlgSig.pageRemoved == 1,
                            "pageRemoved(index) 发射（对标 QWizard 移除页通知）");
                XWizard_setPage(wiz, 3, p0);
                XAPI_EXPECT(XWizard_pageIds(wiz, NULL, 0) == 3 &&
                            XWizard_page(wiz, 3) == p3,
                            "setPage(3, p0) 在 id 3 已存在时整份忽略（pageCount 仍 3、page(3)==p3；qwizard.cpp duplicate ID ignored，账本 236）");
                XWizard_removePage(wiz, 3);

                /* ---- 字段 / 横幅 / 侧边 / 格式 ---- */
                /* Qt 的 setField 对未登记字段为空操作（qwizard.cpp:
                 * 3598-3629 打印 "No such field"）；先经页 registerField
                 * 登记再读写（账本 290）。 */
                XWizardPage_registerField(p1, "user", NULL, NULL, 0);
                XWizard_setField_2(wiz, "user", "xinyue");
                XAPI_EXPECT(XWizard_field_2(wiz, "user") &&
                            strcmp(XWizard_field_2(wiz, "user"),
                                   "xinyue") == 0,
                            "setField_2/field_2 往返（对标 QWizard::setField/field 跨页字段）");
                XAPI_EXPECT(XWizard_field_2(wiz, "缺失") == NULL,
                            "field_2 未登记字段返回 NULL（对标 Qt field 未知字段）");
                XWizard_setField_2(wiz, "user", NULL);
                XAPI_EXPECT(XWizard_field_2(wiz, "user") == NULL,
                            "setField_2(NULL) 清空字段（头文件注明可为 NULL 清空）");
                XWizard_setPixmap_2(wiz, 0, "wizard.png");
                {
                    const XString* px = XWizard_pixmap(wiz, 0);
                    XAPI_EXPECT(px && strcmp(xapi_u8(px),
                                             "wizard.png") == 0,
                                "setPixmap_2/pixmap 横幅路径回读（对标 QWizard::setPixmap/pixmap）");
                }
                {
                    /* 2026-11-23 C8b：setSideWidget 为 Qt **所有权转移**
                     * 语义（reparent 到向导、向导析构删除），故侧件必须
                     * 堆分配；置 NULL 只隐藏旧件、所有权仍归向导。 */
                    XWidget* side = XWidget_create(NULL, 0);
                    XAPI_EXPECT(side != NULL,
                                "setSideWidget 侧件构造成功");
                    XWizard_setSideWidget(wiz, side);
                    XAPI_EXPECT(XWizard_sideWidget(wiz) == side,
                                "setSideWidget 接管回读（对标 QWizard::setSideWidget）");
                    XAPI_EXPECT(XWidget_parentWidget(side) == (XWidget*)wiz,
                                "setSideWidget 侧件 reparent 到向导（Qt 拥有）");
                    XWizard_setSideWidget(wiz, NULL);
                    XAPI_EXPECT(XWizard_sideWidget(wiz) == NULL,
                                "setSideWidget(NULL) 清除查询指针（旧侧件仍由向导拥有）");
                    /* 不手工释放：所有权已归向导，随向导析构删除。 */
                }
                XAPI_EXPECT(XWizard_titleFormat(wiz) == 2 &&
                            XWizard_subTitleFormat(wiz) == 2,
                            "标题/子标题格式默认 2=AutoText（本机 Qt 6.8.3 探针 DTE/向导默认；账本 240）");
                XWizard_setTitleFormat(wiz, 1);
                XWizard_setSubTitleFormat(wiz, 1);
                XAPI_EXPECT(XWizard_titleFormat(wiz) == 1 &&
                            XWizard_subTitleFormat(wiz) == 1,
                            "setTitleFormat/setSubTitleFormat 回读（对标 QWizard 同名属性）");
                {
                    /* 对标 QWizard::setButtonLayout(QList<WizardButton>)：
                     * C 侧映射为 (const int* layout, int count)，序列含
                     * Stretch 弹簧占位（XWizard.h 契约）。 */
                    const int layout[] = {
                        (int)XWizardButton_HelpButton,
                        (int)XWizardButton_Stretch,
                        (int)XWizardButton_BackButton,
                        (int)XWizardButton_NextButton,
                        (int)XWizardButton_CancelButton
                    };
                    XWizard_setButtonLayout(
                        wiz, layout,
                        (int)(sizeof(layout) / sizeof(layout[0])));
                }
                XAPI_EXPECT(1, "setButtonLayout 冒烟通过（对标 QWizard::setButtonLayout；本库无 getter，头文件注明仅存储序列）");
                /* 对标 QWizard::setDefaultProperty(className, property,
                 * changedSignal)：同名（类名+属性）重复登记覆盖旧信号。 */
                XWizard_setDefaultProperty(wiz, "XLineEdit", "text", 0);
                XWizard_setDefaultProperty(wiz, "XLineEdit", "text", (size_t)1);
                XAPI_EXPECT(1, "setDefaultProperty 同名重复登记冒烟通过（对标 QWizard::setDefaultProperty 覆盖语义；本库无 getter 且容量 16）");

                /* ---- 手动直发信号（头文件注明测试口径） ---- */
                dlg_sig_reset();
                XWizard_helpRequested_signal(wiz);
                XWizard_customButtonClicked_signal(wiz, 1);
                XAPI_EXPECT(1, "helpRequested/customButtonClicked 手动直发可安全调用（对标 QWizard 同名信号，发射经 XObject_emitSignal）");

                /* ---- done(Rejected)：d->reset() 语义（qwizard.cpp:
                 *      688-704/3218-3230）：current=-1、访问史清空 ---- */
                XObject_connect((XObject*)wiz,
                                  XSignal(XDialog_finished_signal),
                                  (XObject*)wiz, dlg_finishedSlot,
                                  XConnectionType_Direct);
                XWizard_setCurrentId(wiz, 2);
                dlg_sig_reset();
                XWidget_show((XWidget*)wiz);
                XWizard_done(wiz, 0);
                XAPI_EXPECT(XDialog_result(&wiz->m_base) == 0 &&
                            !XWidget_isVisible((XWidget*)wiz) &&
                            g_dlgSig.finished == 1,
                            "done(0) 收口 result==0 并隐藏（对标 QDialog::done(Rejected) 信号组）");
                XAPI_EXPECT(XWizard_currentId(wiz) == -1 &&
                            XWizard_visitedIds(wiz, NULL, 0) == 0 &&
                            !XWizard_hasVisitedPage(wiz, 0) &&
                            !XWizard_hasVisitedPage(wiz, 2),
                            "done(Rejected) 按 d->reset() 收口：currentId==-1、访问史清空（qwizard.cpp:688-704；账本 237）");

                /* ---- done(Accepted)：validateCurrentPage 门 ---- */
                {
                    XWizardPage* cur = XWizard_page(wiz, 2);
                    XWizardPage_setComplete(cur, false);
                    XWizard_setCurrentId(wiz, 2);
                    dlg_sig_reset();
                    XWidget_show((XWidget*)wiz);
                    XWizard_done(wiz, 1);
                    XAPI_EXPECT(XWidget_isVisible((XWidget*)wiz) &&
                                XDialog_result(&wiz->m_base) == 0 &&
                                g_dlgSig.finished == 0,
                                "done(1) 当前页校验不过不关窗（对标 QWizard::done 的 validateCurrentPage 门：false 直接 return，finish 不再绕过校验）");
                    XWizardPage_setComplete(cur, true);
                    XWizard_done(wiz, 1);
                    XAPI_EXPECT(!XWidget_isVisible((XWidget*)wiz) &&
                                XDialog_result(&wiz->m_base) == 1 &&
                                g_dlgSig.finished == 1,
                                "校验恢复后 done(1) 收口并隐藏（对标过门后 QDialog::done(Accepted)）");
                }

                /* ---- done：结果码 + 隐藏 ---- */
                XWidget_show((XWidget*)wiz);
                XWizard_done(wiz, 1);
                XAPI_EXPECT(XDialog_result(&wiz->m_base) == 1 &&
                            !XWidget_isVisible((XWidget*)wiz),
                            "done(1) 设置结果码并隐藏（过 validateCurrentPage 门后走 QDialog::done 收口）");

                XClassDelete(wiz); /* 页 p0..p3 已入向导子树，级联释放。 */
                wiz = NULL;
                p0 = NULL;
                p1 = NULL;
                p2 = NULL;
                p3 = NULL;
            }
        }
        (void)ids;
    }

#endif /* XWIDGET_ON && XWIZARD_ON */

#if XWIDGET_ON && XDIALOG_ON && XERRORMESSAGE_ON

    /* ================================================================
     * 9. XErrorMessage（对标 QErrorMessage）：消息弹出/类型维度/
     *    "不再显示" 抑制记忆链。
     *    注：静态 qtHandler() 依赖的 qInstallMessageHandler 消息处理器
     *    安装设施已由 XCore XMessageHandler 提供（契约锁在
     *    Test/QtAlign/XMessageHandlerAlignTest.c）；本文件只覆盖上述
     *    基础入口，qtHandler 不在此重复断言。
     * ================================================================ */
    {
        XErrorMessage* em = XErrorMessage_create(NULL, 0);
        if (!em) {
            XAPI_EXPECT(0, "XErrorMessage 堆构造成功");
        } else {
            /* ---- 默认值 ---- */
            XAPI_EXPECT(XErrorMessage_isDoneShown(em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)), "") == 0,
                        "默认 doneShown==true（\"再次显示\"复选框勾选等价位，对标 againCheckBox 默认勾选）且当前消息空");

            /* ---- showMessage 显示 ---- */
            XErrorMessage_showMessage(em, "磁盘空间不足");
            XAPI_EXPECT(XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)),
                            "磁盘空间不足") == 0,
                        "showMessage 显示消息并更新 currentMessage（对标 QErrorMessage::showMessage 立即显示）");

            /* ---- done：默认 doneShown=true 不记抑制 ---- */
            XErrorMessage_done(em, 0);
            XAPI_EXPECT(XDialog_result(&em->m_base) == 0 &&
                        !XWidget_isVisible((XWidget*)em),
                        "done(0) 转发结果码并隐藏（对标 QDialog::done 收口）");
            XErrorMessage_showMessage(em, "磁盘空间不足");
            XAPI_EXPECT(XWidget_isVisible((XWidget*)em),
                        "doneShown=true 时 done 不记抑制表：同消息再次弹出（对标复选框勾选默认）");

            /* ---- done：勾掉"再次显示" → 同消息被抑制 ---- */
            XErrorMessage_setDoneShown(em, false);
            XErrorMessage_done(em, 0); /* 当前消息记入抑制表并清空 currentMessage。 */
            XAPI_EXPECT(strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)), "") == 0,
                        "setDoneShown(false) 后 done 清空 currentMessage（qerrormessage.cpp:292-307 置空后转发 done）");
            XErrorMessage_showMessage(em, "磁盘空间不足");
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)), "") == 0,
                        "setDoneShown(false) 后 done 记抑制：同消息不再弹出且当前消息保持空（isMessageToBeShown 入队前过滤）");
            XErrorMessage_showMessage(em, "网络已断开");
            XAPI_EXPECT(XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)),
                            "网络已断开") == 0,
                        "未抑制的其他消息仍弹出（对标去重集按消息文本过滤）");

            /* ---- 类型维度：done 记类型后同类型全部抑制 ----
             * 队列语义（qerrormessage.cpp:398-405）：显示中 showMessage
             * 只入队，需先 done 弹出队首才成为 currentMessage。 */
            XErrorMessage_setDoneShown(em, true);
            XErrorMessage_done(em, 0); /* 排空前一条，队列为空。 */
            XErrorMessage_showMessage_2(em, "校验失败", "auth");
            XAPI_EXPECT(XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)),
                            "校验失败") == 0,
                        "showMessage_2(msg, type) 在队列空时立即显示（对标 showMessage(message, type) 双参重载，qerrormessage.h:29）");
            XErrorMessage_setDoneShown(em, false);
            XErrorMessage_done(em, 0); /* 类型 auth 记入抑制表并清空。 */
            XAPI_EXPECT(strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)), "") == 0,
                        "类型维度 done 同样清空 currentMessage（qerrormessage.cpp:292-307）");
            XErrorMessage_showMessage_2(em, "完全不同的消息", "auth");
            XAPI_EXPECT(!XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)), "") == 0,
                        "同类型不同文本被抑制且不入队（对标 isMessageToBeShown 的 doNotShowType 维度，qerrormessage.cpp:376-381）");
            XErrorMessage_showMessage_2(em, "校验失败", "net");
            XAPI_EXPECT(XWidget_isVisible((XWidget*)em) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(em)),
                            "校验失败") == 0,
                        "同文本不同类型不被抑制（对标 type 非空只查类型维度）");
            XErrorMessage_setDoneShown(em, true);
            XErrorMessage_done(em, 0);

            /* ---- NULL 边界 ---- */
            XAPI_EXPECT(!XErrorMessage_isDoneShown(NULL) &&
                        strcmp(xapi_cstr(
                            XErrorMessage_currentMessage(NULL)), "") == 0,
                        "NULL 入参 getter 安全（文档化）");
            XErrorMessage_done(NULL, 0);
            XErrorMessage_showMessage(NULL, "x");
            XErrorMessage_showMessage_2(NULL, "x", "t");
            XAPI_EXPECT(1, "done/showMessage/showMessage_2(NULL) 零操作不崩溃（文档化 NULL 安全）");

            XClassDelete(em);
        }
    }

#endif /* XWIDGET_ON && XDIALOG_ON && XERRORMESSAGE_ON */

#if XWIDGET_ON && XCALENDARWIDGET_ON

    /* ================================================================
     * 10. XCalendarWidget（对标 QCalendarWidget）：范围钳位联动
     *     selectionChanged（dialogs 批次对齐项；其余日历 API 由其他
     *     测试族覆盖）。
     * ================================================================ */
    {
        XCalendarWidget* cal = XCalendarWidget_create(NULL, 0);
        if (!cal) {
            XAPI_EXPECT(0, "XCalendarWidget 堆构造成功");
        } else {
            XDate dsel;
            XDate dmin;
            XMemset(&dsel, 0, sizeof(dsel));
            XMemset(&dmin, 0, sizeof(dmin));
            /* ---- NULL getter 与 init 默认自洽 ---- */
            XAPI_EXPECT(XCalendarWidget_isNavigationBarVisible(NULL),
                        "isNavigationBarVisible(NULL)==true（与 init 默认 true 自洽，对标默认显示导航条）");
            /* ---- 下界钳位联动 selectionChanged ---- */
            XObject_connect((XObject*)cal,
                              XSignal(XCalendarWidget_selectionChanged_signal),
                              (XObject*)cal, dlg_calSelectionChangedSlot,
                              XConnectionType_Direct);
            XDate_setDate(&dsel, 2020, 6, 15);
            XCalendarWidget_setSelectedDate(cal, &dsel);
            dlg_sig_reset();
            XDate_setDate(&dmin, 2021, 1, 1);
            XCalendarWidget_setMinimumDate(cal, &dmin);
            {
                XDate got = XCalendarWidget_selectedDate(cal);
                XAPI_EXPECT(g_dlgSig.calSelectionChanged == 1 &&
                            XDate_compare(&got, &dmin) == 0 &&
                            XCalendarWidget_yearShown(cal) == 2021 &&
                            XCalendarWidget_monthShown(cal) == 1,
                            "setMinimumDate 钳位吃掉选中值时发射 selectionChanged 并翻到新选中月（对标 qcalendarwidget.cpp:2512-2531 oldDate!=newDate 分支）");
            }
            dlg_sig_reset();
            XCalendarWidget_setMinimumDate(cal, &dmin);
            XAPI_EXPECT(g_dlgSig.calSelectionChanged == 0,
                        "钳位未改写选中值时零信号（同值重设不动选中）");
            /* ---- 上界钳位同口径 ---- */
            {
                XDate dmax;
                XMemset(&dmax, 0, sizeof(dmax));
                XDate_setDate(&dmax, 2021, 3, 1);
                XCalendarWidget_setMaximumDate(cal, &dmax);
                XAPI_EXPECT(g_dlgSig.calSelectionChanged == 0,
                            "setMaximumDate 未触及选中值时零信号（选中在界内）");
                XDate_setDate(&dmax, 2020, 1, 1);
                XCalendarWidget_setMaximumDate(cal, &dmax);
                {
                    XDate got = XCalendarWidget_selectedDate(cal);
                    XAPI_EXPECT(g_dlgSig.calSelectionChanged == 1 &&
                                XDate_compare(&got, &dmax) == 0,
                                "setMaximumDate 钳位吃掉选中值时发射 selectionChanged（对标 qcalendarwidget.cpp:2568-2587）");
                }
            }
            XClassDelete(cal);
        }
    }

#endif /* XWIDGET_ON && XCALENDARWIDGET_ON */

#endif /* XWIDGET_ON && XDIALOG_ON */

#if !XWIDGET_ON || !XDIALOG_ON
    /* 对话框模块整体裁剪时的哨兵断言：保持入口语义（0=全过）。 */
    XAPI_EXPECT(1, "dialogs 族：XDIALOG_ON 裁剪环境下无可用 API，哨兵通过");
    (void)failures;
#endif

    XPrintf("XGuiApiTest: [dialogs 族] %s\n",
            failures == 0 ? "PASS" : "FAIL");
    return failures;
}
