/**
 * @file       XDialogButtonBox.c
 * @brief      标准按钮盒控件实现（对标 Qt 6.8 QDialogButtonBox 全部公共 API）。
 * @details    与同名头文件的公共 API 一一对应；内部实现细节见
 *             头文件 @note 与函数级 Doxygen 注释。
 * @author     XinYueC 团队
 */

#if XGUI_ON

#include "XDialogButtonBox.h"
#include "XMemory.h"
#include "XEvent.h"
#include "XVarList.h"
#include "XGuiConfig.h"

#include "XAlgorithm.h"
#include "XWidget_Protected.h"
/* XSystem_environment 原型（§B14 平台布局策略判定读 XDG_CURRENT_DESKTOP）；
   缺原型时 MSVC 隐式声明 int 返回，Win64 下指针截断（C4047）。 */
#include "XSystem.h"
#if XDIALOG_ON
#include "XDialog.h" /* P0-E4：ensureFirstAcceptIsDefault 上溯宿主对话框。 */
#endif

#if XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON

/* ==================== 标准按钮表（对标 Qt 标准按钮的角色映射） ==================== */

typedef struct XDBStandard
{
    int standard;
    const char* text;
    int role;
} XDBStandard;

static const XDBStandard g_xdbStandards[] = {
    { (int)XDialogButtonBoxStandard_Ok,              "确定",     (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_Save,            "保存",     (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_SaveAll,         "全部保存", (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_Open,            "打开",     (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_Yes,             "是",       (int)XDialogButtonBoxRole_YesRole },
    { (int)XDialogButtonBoxStandard_YesToAll,        "全部是",   (int)XDialogButtonBoxRole_YesRole },
    { (int)XDialogButtonBoxStandard_No,              "否",       (int)XDialogButtonBoxRole_NoRole },
    { (int)XDialogButtonBoxStandard_NoToAll,         "全部否",   (int)XDialogButtonBoxRole_NoRole },
    /* 中止是 RejectRole 而非 DestructiveRole：本机 Qt 6.8.3 实测
     * （/tmp 探针 setStandardButtons(Abort) 后 buttonRole==1==RejectRole；
     * DestructiveRole 只用于 Discard，实测 role==2），旧表把 Abort 记成
     * DestructiveRole 会让 Esc/拒绝链路（XMessageBox 的 detectEscapeButton
     * 按 RejectRole 探测、XDialog 的 buttonRole→accept/reject 映射）漏掉
     * 中止按钮。 */
    { (int)XDialogButtonBoxStandard_Abort,           "中止",     (int)XDialogButtonBoxRole_RejectRole },
    { (int)XDialogButtonBoxStandard_Retry,           "重试",     (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_Ignore,          "忽略",     (int)XDialogButtonBoxRole_AcceptRole },
    { (int)XDialogButtonBoxStandard_Close,           "关闭",     (int)XDialogButtonBoxRole_RejectRole },
    { (int)XDialogButtonBoxStandard_Cancel,          "取消",     (int)XDialogButtonBoxRole_RejectRole },
    { (int)XDialogButtonBoxStandard_Discard,         "放弃",     (int)XDialogButtonBoxRole_DestructiveRole },
    { (int)XDialogButtonBoxStandard_Help,            "帮助",     (int)XDialogButtonBoxRole_HelpRole },
    { (int)XDialogButtonBoxStandard_Apply,           "应用",     (int)XDialogButtonBoxRole_ApplyRole },
    { (int)XDialogButtonBoxStandard_Reset,           "重置",     (int)XDialogButtonBoxRole_ResetRole },
    { (int)XDialogButtonBoxStandard_RestoreDefaults, "恢复默认", (int)XDialogButtonBoxRole_ResetRole }
};

#define XDB_STANDARD_COUNT (int)(sizeof(g_xdbStandards) / sizeof(g_xdbStandards[0]))

static const XDBStandard* xdb_findStandard(int standard)
{
    int i;
    for (i = 0; i < XDB_STANDARD_COUNT; ++i) {
        if (g_xdbStandards[i].standard == standard)
            return &g_xdbStandards[i];
    }
    return NULL;
}

/* ==================== 成员桥接（per-button 闭包等价物） ==================== */

XCLASS_DEFINE_BEGING(XDBBridge)
XCLASS_DEFINE_EXTEND_END(XDBBridge, XObject)

typedef struct XDBBridge
{
    XObject m_base;
    XDialogButtonBox* m_box;
    XAbstractButton* m_button;
    /** @brief 本桥接的 clicked 槽是否正在派发。
     *  @details 唯一用途是**桥接对象自身**的回收时机：clear() 一律立即删
     *           按钮，但本桥接的槽可能仍在 Direct 发射帧内，且 X 侧信号
     *           发射走"连接快照 + 不复查接收者存活"（XSignalSlot.c:536-602）
     *           ⇒ 槽在派发中的桥接改走 deleteLater，并由 clear 摘掉
     *           m_button/m_box，使同一 clicked 发射里迟到的快照副本回调
     *           变成空操作。**按钮本体不吃这个标记**（见 clear() 注）。 */
    uint8_t m_inDispatch;
} XDBBridge;

/** @brief 隐藏成员条目（对标 Qt QDialogButtonBoxPrivate::hiddenButtons 的
 *         QHash<QAbstractButton*, ButtonRole> 条目 + 本库桥/标准值承载）。
 *  @details Hide 事件时从四张平行表摘出、按此条目保存；Show 时原样放回
 *           （角色/标准掩码/桥接连接保持——Qt 的 HideEvent 分支
 *           qdialogbuttonbox.cpp:731-760 明确「keeps connections alive,
 *           standard buttons remain in standardButtonMap」）。 */
typedef struct XDBHiddenButton
{
    XAbstractButton* m_button; /**< 隐藏按钮（借用；父仍是盒）。 */
    XDBBridge* m_bridge;       /**< 原桥接（连接保持，Show 复用）。 */
    int m_role;                /**< 原 ButtonRole（buttonRole 对隐藏者仍报）。 */
    int m_standard;            /**< 原标准按钮掩码（standardButtons 保留）。 */
} XDBHiddenButton;

static void xdb_trackHide(XDialogButtonBox* self, XAbstractButton* button);
static void xdb_trackShow(XDialogButtonBox* self, XAbstractButton* button);
static int xdb_hiddenIndexOf(const XDialogButtonBox* self,
                             const XAbstractButton* button);
static void xdb_hiddenDestroyedSlot(XObject* receiver, XVarList* args);
static void xdb_syncAllButtons(XDialogButtonBox* self);
static bool VX_dialogButtonBox_eventFilter(XObject* self, XObject* watched,
                                           XEvent* event);

static XVtable* XDBBridge_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDBBridge)
    XVTABLE_INHERIT_XCLASS(XObject);
    return XVTABLE_DEFAULT;
}

static XDBBridge* xdb_bridgeCreate(XDialogButtonBox* box,
                                   XAbstractButton* button)
{
    XDBBridge* bridge =
        (XDBBridge*)XMemory_malloc(sizeof(*bridge),
                                   XCLASS_DEFAULT_MEMORY_TYPE);
    if (!bridge) return NULL;
    XMemset(bridge, 0, sizeof(*bridge));
    XObject_init(&bridge->m_base);
    XClassSetVtable(bridge, XDBBridge);
    Set_Class_Memory(bridge, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(bridge, true);
    bridge->m_box = box;
    bridge->m_button = button;
    return bridge;
}

static void xdb_emitVoid(XDialogButtonBox* self, size_t signal)
{
    XVarList* args = XVarList_create(0);
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xdb_emitButton(XDialogButtonBox* self, size_t signal,
                           XAbstractButton* button)
{
    XVarList* args = XVarList_Create(XVar(XAbstractButton*, button));
    if (!args) return;
    if (self && ((XObject*)self)->m_signalSlot) {
        XObject_emitSignal((XObject*)self, signal, args, NULL, NULL,
                           XEVENT_PRIORITY_NORMAL);
    } else {
        XVarList_delete(args);
    }
}

static void xdb_bridgeClickedSlot(XObject* receiver, XVarList* args)
{
    XDBBridge* bridge = (XDBBridge*)receiver;
    XDialogButtonBox* self;
    XAbstractButton* button;
    int role;
    if (!bridge || !bridge->m_box || !bridge->m_button) return;
    self = bridge->m_box;
    button = bridge->m_button;
    (void)args;
    /* 角色须在发射 clicked 之前取定（对标 Qt 注释 "Can't fetch this
     * *after* emitting clicked"，qdialogbuttonbox.cpp:874-877、取定处 :878：
     * clicked 的槽可能删按钮/改角色，clicked 与角色信号应按点击当时的
     * 角色原子地成组发射）。 */
    role = (int)XDialogButtonBox_buttonRole(self, button);
    /* 对标 Qt 6.8.3 QDialogButtonBoxPrivate::handleButtonClicked
     * （qdialogbuttonbox.cpp:870-901）：先发射 clicked(button)（:881），后按
     * 角色发射 accepted/rejected/helpRequested（:886-899）——依赖先收
     * clicked 再收角色信号的槽方与时序一致。
     * 帧标记 m_inDispatch 只管**桥接对象自身**的回收时机（2026-11-27）：
     * clear() 对按钮一律立即删（Qt 的 `delete button`，qdialogbuttonbox.cpp:
     * 653），但本桥接若在自身槽派发中被同步 free，同一 clicked 发射
     * 的连接快照里仍可能留着指向它的副本（X 侧发射不复查接收者存活）⇒
     * 桥接走 deleteLater 并由 clear 摘掉 m_button/m_box，迟到副本空返回。
     * 角色信号照常发射（Qt 侧 clicked 槽删掉按钮后仍发 accepted/rejected，
     * 只有**盒自身**被删才由 QPointer 守卫收手，qdialogbuttonbox.cpp:879-884）。 */
    bridge->m_inDispatch = 1;
    xdb_emitButton(self, (size_t)XDialogButtonBox_clicked_signal, button);
    if (role == (int)XDialogButtonBoxRole_AcceptRole ||
        role == (int)XDialogButtonBoxRole_YesRole)
        xdb_emitVoid(self, (size_t)XDialogButtonBox_accepted_signal);
    else if (role == (int)XDialogButtonBoxRole_RejectRole ||
             role == (int)XDialogButtonBoxRole_NoRole)
        xdb_emitVoid(self, (size_t)XDialogButtonBox_rejected_signal);
    else if (role == (int)XDialogButtonBoxRole_HelpRole)
        xdb_emitVoid(self, (size_t)XDialogButtonBox_helpRequested_signal);
    bridge->m_inDispatch = 0;
}

/* @param deferred true=事件循环归还后回收（运行期 API 路径：桥挂在
 *        clicked 的 Direct 发射链上，槽内同步删会在按钮 mouseRelease→
 *        clicked 发射帧返回途中释放结构体造成 UAF）；false=立即回收
 *        （仅限析构路径，deinit 中延迟删除会悬挂）。 */
static void xdb_bridgeDestroyDeferred(XDBBridge* bridge, bool deferred)
{
    if (!bridge) return;
    XObject_disconnect((XObject*)bridge->m_button,
                         XSignal(XAbstractButton_clicked_signal),
                         (XObject*)bridge, xdb_bridgeClickedSlot);
    if (deferred)
        XObject_deleteLater((XObject*)bridge);
    else
        XClassDelete((XClass*)bridge);
}

/* ==================== 布局策略（平台判定 + 角色序表分派） ====================
 *
 * 对标 Qt 6.8：
 *   - `QDialogButtonBoxPrivate::initLayout()`（qdialogbuttonbox.cpp:139）
 *     `layoutPolicy = QDialogButtonBox::ButtonLayout(style()->styleHint(
 *      SH_DialogButtonLayout, nullptr, q))`；
 *   - `QCommonStyle::styleHint(SH_DialogButtonLayout)`（qcommonstyle.cpp:
 *     5298-5302）：缺省 WinLayout，平台主题存在时取
 *     `themeHint(QPlatformTheme::DialogButtonBoxLayout)`；
 *   - 各平台主题事实源：qwindowstheme.cpp:537 WinLayout、
 *     qcocoatheme.mm:440 MacLayout、qandroidplatformtheme.cpp:521
 *     AndroidLayout、qgenericunixthemes.cpp:1096 KdeLayout（QKdeTheme）/
 *     :1381 GnomeLayout（QGnomeTheme）；
 *   - 桌面判定（qgenericunixthemes.cpp:1510-1545 themeNames）：
 *     `XDG_CURRENT_DESKTOP` 整体等于 "KDE" ⇒ KDE 主题；按 ':' 切出的
 *     任一段命中 GNOME/X-CINNAMON/PANTHEON/UNITY/MATE/XFCE/LXDE ⇒ GTK
 *     系 ⇒ GnomeLayout；其余（含 X11 无桌面信息、fbdev）落 generic ⇒
 *     QCommonStyle 缺省 WinLayout。
 *   - 角色序表：qplatformdialoghelper.cpp:53-138
 *     `buttonRoleLayouts[orientation == Qt::Vertical][policy]`——**横排
 *     与纵排是两张不同的表**；表项可带 Reverse（桶内反序）/
 *     AlternateRole（首枚之外的 accept）/ Stretch（弹簧，本实现由
 *     relayout 的对齐解算承担）/ EOL（终止）。
 *   - MacLayout 的「无模态按钮 ⇒ 按 Mac modeless 走 AndroidLayout」
 *     （qdialogbuttonbox.cpp:191-215）与破坏性按钮两侧的 MacGap=36-8
 *     （:247-271：前间隙 :259-261 门控 `count() > 1`，后间隙 :269-270
 *     仅门控空桶）一并复刻。 */

/** @brief 其余 accept 按钮（对标 QPlatformDialogHelper::AlternateRole）。 */
#define XDB_ALTERNATE   ((int)0x10000000)
/** @brief 布局弹簧（对标 QPlatformDialogHelper::Stretch）。 */
#define XDB_STRETCH     ((int)0x20000000)
/** @brief 桶内反序（对标 QPlatformDialogHelper::Reverse）。 */
#define XDB_REVERSE     ((int)0x40000000)
/** @brief 表终止（对标 QPlatformDialogHelper::EOL == InvalidRole）。 */
#define XDB_EOL         (-1)
/** @brief MacLayout 破坏性按钮两侧的额外间距
 *         （qdialogbuttonbox.cpp:190 `const int MacGap = 36 - 8;`）。 */
#define XDB_MAC_GAP     (28)

/** @brief 角色序表（[0]=横排、[1]=纵排；5 种策略逐项照抄
 *         qplatformdialoghelper.cpp:53-138）。 */
static const int g_xdbRoleLayouts[2][5][14] =
{
    /* ---------------- Qt::Horizontal ---------------- */
    {
        /* WinLayout */
        { (int)XDialogButtonBoxRole_ResetRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_AcceptRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_RejectRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_HelpRole, XDB_EOL, XDB_EOL, XDB_EOL },
        /* MacLayout */
        { (int)XDialogButtonBoxRole_HelpRole,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ActionRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_DestructiveRole | XDB_REVERSE,
          XDB_ALTERNATE | XDB_REVERSE,
          (int)XDialogButtonBoxRole_RejectRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_AcceptRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_NoRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_YesRole | XDB_REVERSE,
          XDB_EOL, XDB_EOL, XDB_EOL },
        /* KdeLayout */
        { (int)XDialogButtonBoxRole_HelpRole,
          (int)XDialogButtonBoxRole_ResetRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_AcceptRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_RejectRole, XDB_EOL, XDB_EOL, XDB_EOL },
        /* GnomeLayout */
        { (int)XDialogButtonBoxRole_HelpRole,
          (int)XDialogButtonBoxRole_ResetRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_ApplyRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_DestructiveRole | XDB_REVERSE,
          XDB_ALTERNATE | XDB_REVERSE,
          (int)XDialogButtonBoxRole_RejectRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_AcceptRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_NoRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_YesRole | XDB_REVERSE,
          XDB_EOL, XDB_EOL, XDB_EOL },
        /* AndroidLayout（中立 → 弹簧 → 否定组 → 肯定组） */
        { (int)XDialogButtonBoxRole_HelpRole,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ActionRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_RejectRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_NoRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_DestructiveRole | XDB_REVERSE,
          XDB_ALTERNATE | XDB_REVERSE,
          (int)XDialogButtonBoxRole_AcceptRole | XDB_REVERSE,
          (int)XDialogButtonBoxRole_YesRole | XDB_REVERSE,
          XDB_EOL, XDB_EOL, XDB_EOL }
    },
    /* ---------------- Qt::Vertical ---------------- */
    {
        /* WinLayout */
        { (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_AcceptRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_RejectRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_HelpRole, XDB_STRETCH,
          XDB_EOL, XDB_EOL, XDB_EOL },
        /* MacLayout */
        { (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_AcceptRole,
          (int)XDialogButtonBoxRole_RejectRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_DestructiveRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_HelpRole,
          XDB_EOL, XDB_EOL, XDB_EOL },
        /* KdeLayout */
        { (int)XDialogButtonBoxRole_AcceptRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_NoRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_RejectRole,
          (int)XDialogButtonBoxRole_HelpRole, XDB_EOL, XDB_EOL, XDB_EOL },
        /* GnomeLayout */
        { (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_AcceptRole,
          (int)XDialogButtonBoxRole_RejectRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ActionRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_HelpRole,
          XDB_EOL, XDB_EOL, XDB_EOL },
        /* AndroidLayout（肯定组 → 否定组 → 中立组） */
        { (int)XDialogButtonBoxRole_YesRole,
          (int)XDialogButtonBoxRole_AcceptRole, XDB_ALTERNATE,
          (int)XDialogButtonBoxRole_DestructiveRole,
          (int)XDialogButtonBoxRole_NoRole,
          (int)XDialogButtonBoxRole_RejectRole, XDB_STRETCH,
          (int)XDialogButtonBoxRole_ActionRole,
          (int)XDialogButtonBoxRole_ApplyRole,
          (int)XDialogButtonBoxRole_ResetRole,
          (int)XDialogButtonBoxRole_HelpRole, XDB_EOL, XDB_EOL, XDB_EOL }
    }
};

/** @brief 平台缺省策略缓存（-2=未判定；进程内一次判定，与 Qt 在
 *         QGuiApplication 构造期取平台主题的口径一致）。 */
static int s_xdbPlatformPolicy = -2;

/** @brief 判断 UTF-8 桌面名是否等于给定 ASCII 名（Qt 用 QByteArray 逐字节
 *         比较，故区分大小写）。 */
static bool xdb_asciiEqualsN(const char* s, size_t len, const char* name)
{
    size_t i;
    if (!s || !name) return false;
    for (i = 0; i < len; ++i) {
        if (name[i] == '\0' || s[i] != name[i]) return false;
    }
    return name[len] == '\0';
}

/** @brief 平台缺省布局策略（对标各平台主题的 DialogButtonBoxLayout
 *         themeHint；判定依据见本段头部注释）。 */
static int xdb_detectPlatformPolicy(void)
{
#if defined(_WIN32)
    return (int)XDialogButtonBoxLayout_WinLayout;
#elif defined(__ANDROID__)
    return (int)XDialogButtonBoxLayout_AndroidLayout;
#elif defined(__APPLE__)
    return (int)XDialogButtonBoxLayout_MacLayout;
#else
    /* 桌面会话（qgenericunixthemes.cpp:1510-1545 的 themeNames 口径）。 */
    const char* de = XSystem_environment("XDG_CURRENT_DESKTOP");
    bool kde = false;
    bool gtk = false;
    if (de && de[0] != '\0') {
        const char* p = de;
        size_t total = 0;
        while (p[total] != '\0') ++total;
        kde = xdb_asciiEqualsN(de, total, "KDE");
        while (*p != '\0') {
            const char* colon = p;
            size_t len;
            while (*colon != '\0' && *colon != ':') ++colon;
            len = (size_t)(colon - p);
            if (len > 0 &&
                (xdb_asciiEqualsN(p, len, "GNOME") ||
                 xdb_asciiEqualsN(p, len, "X-CINNAMON") ||
                 xdb_asciiEqualsN(p, len, "PANTHEON") ||
                 xdb_asciiEqualsN(p, len, "UNITY") ||
                 xdb_asciiEqualsN(p, len, "MATE") ||
                 xdb_asciiEqualsN(p, len, "XFCE") ||
                 xdb_asciiEqualsN(p, len, "LXDE")))
                gtk = true;
            p = (*colon == ':') ? colon + 1 : colon;
        }
    }
    if (kde) return (int)XDialogButtonBoxLayout_KdeLayout;
    if (gtk) return (int)XDialogButtonBoxLayout_GnomeLayout;
    /* 未知桌面 / 无会话（fbdev）：QCommonStyle 缺省 WinLayout。 */
    return (int)XDialogButtonBoxLayout_WinLayout;
#endif
}

/** @brief 生效布局策略：显式覆盖优先，否则平台判定。 */
static int xdb_effectivePolicy(const XDialogButtonBox* self)
{
    if (!self) return (int)XDialogButtonBoxLayout_WinLayout;
    if (self->m_layoutPolicyExplicit)
        return (int)self->m_layoutPolicy;
    if (s_xdbPlatformPolicy == -2)
        s_xdbPlatformPolicy = xdb_detectPlatformPolicy();
    return s_xdbPlatformPolicy;
}

/** @brief 角色桶成员数（AcceptRole 桶 = 全部 accept 按钮）。 */
static int64_t xdb_roleCount(const XDialogButtonBox* self, int role)
{
    int64_t i;
    int64_t n;
    int64_t count = 0;
    if (!self || !self->m_buttons) return 0;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton* b =
            *(XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (b && (int)XDialogButtonBox_buttonRole(self, b) == role)
            ++count;
    }
    return count;
}

/** @brief 角色桶的第 index 枚按钮（登记序；越界返回 NULL）。 */
static XAbstractButton* xdb_roleAt(const XDialogButtonBox* self, int role,
                                   int64_t index)
{
    int64_t i;
    int64_t n;
    int64_t seen = 0;
    if (!self || !self->m_buttons || index < 0) return NULL;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton* b =
            *(XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (!b || (int)XDialogButtonBox_buttonRole(self, b) != role) continue;
        if (seen == index) return b;
        ++seen;
    }
    return NULL;
}

/** @brief MacLayout「有模态按钮」判定（qdialogbuttonbox.cpp:204-215：
 *         Accept/Reject/Destructive/Yes/No 任一桶非空即有模态语义）。 */
static bool xdb_hasModalButton(const XDialogButtonBox* self)
{
    return xdb_roleCount(self, (int)XDialogButtonBoxRole_AcceptRole) > 0 ||
           xdb_roleCount(self, (int)XDialogButtonBoxRole_RejectRole) > 0 ||
           xdb_roleCount(self, (int)XDialogButtonBoxRole_DestructiveRole) > 0 ||
           xdb_roleCount(self, (int)XDialogButtonBoxRole_YesRole) > 0 ||
           xdb_roleCount(self, (int)XDialogButtonBoxRole_NoRole) > 0;
}

/** @brief 布局计划项：一枚按钮 + 它前面需要额外插入的间距像素。 */
typedef struct XDBPlanItem
{
    XAbstractButton* m_button; /**< 成员按钮借用指针。 */
    int m_extra;               /**< 该按钮之前额外插入的间距（MacGap）。 */
} XDBPlanItem;

/** @brief  按**生效策略 × 方向**的角色序表构建布局序列（对标 Qt
 *         `QDialogButtonBoxPrivate::layoutButtons` 的 `while (*currentLayout
 *         != EOL)` 循环，qdialogbuttonbox.cpp:217-283）。
 *  @details 与旧实现（写死 WinLayout 横排一张表）的差别：
 *           ① 表按 `[纵排?][策略]` 取（两张表，见 g_xdbRoleLayouts）；
 *           ② 支持表项的 Reverse（桶内反序）、AlternateRole（首枚之外
 *              的 accept 桶）、Stretch（不占按钮位——对齐由 relayout
 *              的居中/右对齐解算承担，Qt 里它是 QSpacerItem）；
 *           ③ MacLayout 且无模态按钮 ⇒ 按 Mac modeless 用 AndroidLayout
 *              （qdialogbuttonbox.cpp:210-215 `tmpPolicy = 4`）；
 *           ④ MacLayout 非空破坏性桶两侧插 MacGap（:246-273，条件
 *              `buttonLayout->count() > 1`——本实现按「此前已有＞1 个布局
 *              项（含弹簧）」等价判定）。
 *  @param self 目标按钮盒；NULL/无成员时返回 0。
 *  @param policy 生效布局策略（越界回落 WinLayout）。
 *  @param outPlan 输出新建的计划数组（调用方 XFree_System 释放）；失败返回 0。
 *  @param outTailExtra 输出末尾追加的额外间距（可为 NULL）。
 *  @return 计划项数（= 参与排布的按钮数）。 */
static int64_t xdb_layoutOrder(const XDialogButtonBox* self, int policy,
                               XDBPlanItem** outPlan, int* outTailExtra)
{
    int64_t n;
    int64_t count = 0;
    int64_t i;
    int orient;
    const int* table;
    XDBPlanItem* plan;
    int pendingExtra = 0;
    int tailExtra = 0;
    int priorItems = 0;   /* 已入布局的项数（含弹簧，MacGap 判定用）。 */
    bool center;
    if (outPlan) *outPlan = NULL;
    if (outTailExtra) *outTailExtra = 0;
    if (!self || !self->m_buttons || !outPlan) return 0;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    if (n <= 0) return 0;
    plan = (XDBPlanItem*)XMalloc_System((size_t)n * sizeof(XDBPlanItem));
    if (!plan) return 0;
    orient = (self->m_orientation == 2) ? 1 : 0;
    if (policy < (int)XDialogButtonBoxLayout_WinLayout ||
        policy > (int)XDialogButtonBoxLayout_AndroidLayout)
        policy = (int)XDialogButtonBoxLayout_WinLayout;   /* 未知回落、不崩 */
    /* MacLayout 的 modeless 分支：无模态按钮 ⇒ AndroidLayout。 */
    if (policy == (int)XDialogButtonBoxLayout_MacLayout &&
        !xdb_hasModalButton(self))
        policy = (int)XDialogButtonBoxLayout_AndroidLayout;
    table = g_xdbRoleLayouts[orient][policy];
    center = self->m_center != 0;
    priorItems = center ? 1 : 0;   /* Qt：center 先在头部加一根弹簧。 */
    for (i = 0; table[i] != XDB_EOL; ++i) {
        int entry = table[i];
        /* Qt：只清 Reverse 位（qdialogbuttonbox.cpp:226
         * `int role = (*currentLayout & ~QPlatformDialogHelper::Reverse);`）
         * ——Alternate/Stretch 高位**必须保留**，否则这两个特殊表项的
         * role 被掩成 0（恰等于 AcceptRole）而落入「首枚 accept」分支，
         * accept 按钮被重复插入（复核 P1 实锤）。 */
        int role = entry & ~XDB_REVERSE;
        bool reverse = (entry & XDB_REVERSE) != 0;
        int64_t bucketCount;
        int64_t k;
        if (role == XDB_STRETCH) {
            /* Qt：`case Stretch: if (!center) addStretch();`
             * （qdialogbuttonbox.cpp:230-233）——center 时表内弹簧被跳过
             * （首尾弹簧由 center 语义承担），故**不计数**，与 Qt 的
             * buttonLayout->count() 口径一致（复核 P3-3；center 头部
             * 弹簧 :220-221 对应 priorItems 初始 1）。 */
            if (!center)
                ++priorItems;
            continue;
        }
        if (role == (int)XDialogButtonBoxRole_AcceptRole) {
            XAbstractButton* first = xdb_roleAt(self, role, 0);
            if (!first) continue;  /* Qt：空桶跳过（不占项）。 */
            plan[count].m_button = first;
            plan[count].m_extra = pendingExtra;
            pendingExtra = 0;
            ++count;
            ++priorItems;
            continue;
        }
        if (role == XDB_ALTERNATE) {
            bucketCount = xdb_roleCount(self,
                                        (int)XDialogButtonBoxRole_AcceptRole);
            if (bucketCount <= 1) continue;   /* Qt：只放 mid(1)。 */
            /* Qt：addButtonsToLayout(acceptRoleList.mid(1), reverse)——
             * mid(1) 是 [idx1..idxN-1]；reverse 时 start=size-1 步进 -1，
             * 即 idx 从 N-1 递减（不是从 N-2！首枚 accept 不在桶里）。 */
            for (k = 0; k < bucketCount - 1; ++k) {
                int64_t idx = reverse ? (bucketCount - 1 - k) : (k + 1);
                XAbstractButton* b =
                    xdb_roleAt(self, (int)XDialogButtonBoxRole_AcceptRole, idx);
                if (!b) continue;
                plan[count].m_button = b;
                plan[count].m_extra = pendingExtra;
                pendingExtra = 0;
                ++count;
                ++priorItems;
            }
            continue;
        }
        bucketCount = xdb_roleCount(self, role);
        if (bucketCount <= 0) continue;
        /* 破坏性组之前插 MacGap（对标 qdialogbuttonbox.cpp:251-261）：
         * Qt 门控 `tmpPolicy == MacLayout && !list.isEmpty() &&
         * buttonLayout->count() > 1`——空桶先被 continue 排掉（=isEmpty
         * 短路），count()>1 = 左侧已有**弹簧之外的又一实项**（纯一根
         * 头部/表内弹簧时 count==1，破坏组贴左/上边缘不加前间隙；
         * center 头部弹簧计 1、表内弹簧计 1、每枚按钮计 1，与
         * priorItems 逐步同增一一对应）。 */
        if (policy == (int)XDialogButtonBoxLayout_MacLayout &&
            role == (int)XDialogButtonBoxRole_DestructiveRole &&
            priorItems > 1)
            pendingExtra += XDB_MAC_GAP;   /* 破坏性组之前的空隙 */
        for (k = 0; k < bucketCount; ++k) {
            int64_t idx = reverse ? (bucketCount - 1 - k) : k;
            XAbstractButton* b = xdb_roleAt(self, role, idx);
            if (!b) continue;
            plan[count].m_button = b;
            plan[count].m_extra = pendingExtra;
            pendingExtra = 0;
            ++count;
            ++priorItems;
        }
        /* 破坏性组之后插 MacGap（对标 qdialogbuttonbox.cpp:265-270）：
         * Qt 只门控 `tmpPolicy == MacLayout && !list.isEmpty()`（空桶已
         * 在上面 continue），**无** count 条件——即破坏组贴右/下边缘也
         * 留该间隙；余量在循环尾部并入 tailExtra。 */
        if (policy == (int)XDialogButtonBoxLayout_MacLayout &&
            role == (int)XDialogButtonBoxRole_DestructiveRole)
            pendingExtra += XDB_MAC_GAP;   /* 破坏性组之后的空隙 */
    }
    /* 角色越界（InvalidRole）按钮不再追加兜底：对标 Qt 的
     * addButton 直接拒收无效角色（本机 6.8.3 实测 "Invalid ButtonRole,
     * button not added"、buttons() 计数不变），故成员表里不存在
     * InvalidRole 条目，此处无需兜底分支。
     * pendingExtra 余量 = 末尾额外间距（破坏性组是最后一组时的后间隙）。 */
    if (pendingExtra > 0) tailExtra = pendingExtra;
    if (outTailExtra) *outTailExtra = tailExtra;
    *outPlan = plan;
    return count;
}

/** @brief  解除按钮的显式焦点链残留（unlink 语义）。
 *  @details 被移出盒的按钮不再参与闭环 relayout，但其 next/prev 残留
 *           仍指向盒内按钮；闭环覆盖不到它，邻居按钮随后被删除
 *           （clear 删盒自建标准按钮）即成悬空——后续删除该按钮时
 *           unlinkFocusChain 读已释放邻居段错误（apitest dialogs 实
 *           测）。移除时按 unlink 语义把自身从链上摘干净。 */
static void xdb_unlinkFocus(XAbstractButton* button)
{
    XWidget* w = (XWidget*)button;
    if (!w) return;
    if (w->m_focusPrev && w->m_focusPrev->m_focusNext == w)
        w->m_focusPrev->m_focusNext = w->m_focusNext;
    if (w->m_focusNext && w->m_focusNext->m_focusPrev == w)
        w->m_focusNext->m_focusPrev = w->m_focusPrev;
    w->m_focusNext = NULL;
    w->m_focusPrev = NULL;
}

/** @brief 查成员按钮下标（非成员返回 -1）。
 *  @details 四张平行表（m_buttons/m_roles/m_standards/m_bridges）同序，
 *           取 m_buttons 的下标即全部表的下标。 */
static int64_t xdb_indexOf(const XDialogButtonBox* self,
                           const XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !button || !self->m_buttons) return -1;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (item && *item == button)
            return i;
    }
    return -1;
}

/** @brief 摘除指定下标的成员登记（四表同步收缩 + 解桥 + 摘焦点链）。
 *  @details 只解除"盒内成员"关系，**不处置按钮本体**（删除/摘父由调用方
 *           按所有权分级决定：clear/setStandardButtons 删盒自建按钮，
 *           removeButton 归还调用方）。
 *  @param self 目标控件；NULL 或下标越界时为空操作。
 *  @param index 成员下标（0 起）。
 *  @param deferred 桥接对象是否延迟回收（运行期 API 路径为 true，
 *        析构路径为 false，见 xdb_bridgeDestroyDeferred 注）。
 *  @return 被摘除的按钮借用指针（调用方据此决定是否删除）；无效返回 NULL。
 */
static XAbstractButton* xdb_detachIndex(XDialogButtonBox* self, int index,
                                        bool deferred)
{
    XAbstractButton* button = NULL;
    XDBBridge** bp;
    if (!self || index < 0 || !self->m_buttons) return NULL;
    if ((int64_t)index >= XVector_size_base((const XContainer*)self->m_buttons))
        return NULL;
    bp = self->m_bridges
             ? (XDBBridge**)XVector_at_base(self->m_bridges, index)
             : NULL;
    button = *(XAbstractButton**)XVector_at_base(self->m_buttons, index);
    xdb_bridgeDestroyDeferred(bp ? *bp : NULL, deferred);
    if (self->m_bridges)
        XVector_remove_base(self->m_bridges, index, 1);
    XVector_remove_base(self->m_buttons, index, 1);
    if (self->m_roles)
        XVector_remove_base(self->m_roles, index, 1);
    if (self->m_standards)
        XVector_remove_base(self->m_standards, index, 1);
    /* 摘除即解除显式焦点链残留（见 xdb_unlinkFocus 注）。 */
    xdb_unlinkFocus(button);
    return button;
}

/** @brief 按角色分桶整理四张平行表（P0-E5，对标 Qt buttons() =
 *         allButtons()→visibleButtons() 的口径：Role 0..NRoles-1 逐桶
 *         拼接，桶内保持登记序——稳定插入排序；Qt 的 buttonLists 本就
 *         按角色分桶、桶内按添加序，qdialogbuttonbox.cpp:670-680）。
 *  @details 只重排平行表，不动按钮本体与桥接；布局不受影响
 *           （xdb_relayout 经 xdb_winLayoutOrder 另行按 WinLayout
 *           角色序排布）。成员增删后调用（摘除保序无需重排）。 */
static void xdb_sortByRole(XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_buttons || !self->m_roles) return;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 1; i < n; ++i) {
        int roleI = *(int*)XVector_at_base(self->m_roles, i);
        XAbstractButton* btnI =
            *(XAbstractButton**)XVector_at_base(self->m_buttons, i);
        int stdI = self->m_standards
                       ? *(int*)XVector_at_base(self->m_standards, i) : 0;
        XDBBridge* bridgeI = self->m_bridges
                       ? *(XDBBridge**)XVector_at_base(self->m_bridges, i)
                       : NULL;
        int64_t j = i - 1;
        while (j >= 0 &&
               *(int*)XVector_at_base(self->m_roles, j) > roleI) {
            /* 槽 j+1 ← 槽 j（四表同步平移）。 */
            *(XAbstractButton**)XVector_at_base(self->m_buttons, j + 1) =
                *(XAbstractButton**)XVector_at_base(self->m_buttons, j);
            *(int*)XVector_at_base(self->m_roles, j + 1) =
                *(int*)XVector_at_base(self->m_roles, j);
            if (self->m_standards)
                *(int*)XVector_at_base(self->m_standards, j + 1) =
                    *(int*)XVector_at_base(self->m_standards, j);
            if (self->m_bridges)
                *(XDBBridge**)XVector_at_base(self->m_bridges, j + 1) =
                    *(XDBBridge**)XVector_at_base(self->m_bridges, j);
            --j;
        }
        *(XAbstractButton**)XVector_at_base(self->m_buttons, j + 1) = btnI;
        *(int*)XVector_at_base(self->m_roles, j + 1) = roleI;
        if (self->m_standards)
            *(int*)XVector_at_base(self->m_standards, j + 1) = stdI;
        if (self->m_bridges)
            *(XDBBridge**)XVector_at_base(self->m_bridges, j + 1) = bridgeI;
    }
}

static void xdb_relayout(XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    XDBPlanItem* plan = NULL;
    int tailExtra = 0;
    int w = XWidget_width((XWidget*)self);
    int h = XWidget_height((XWidget*)self);
    int bw = 80;
    int bh = 26;
    int gap = 8;
    int total;
    int x;
    int y;
    bool vertical;
    if (!self || !self->m_buttons) return;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    if (n <= 0) return;
    /* 对标 Qt QDialogButtonBoxPrivate::initLayout
     * （qdialogbuttonbox.cpp:136-161）：按 orientation 建
     * QHBoxLayout/QVBoxLayout——水平主轴右对齐/垂直主轴底对齐
     * （同一对齐策略沿主轴镜像），交叉轴居中；centerButtons 时主轴
     * 居中。**角色序按 [方向][生效策略] 取表**（§B14：此前统一按
     * WinLayout 横排一张表，Mac/KDE/GNOME/Android 四种策略与纵排表
     * 全部未兑现）。 */
    vertical = (self->m_orientation == 2); /* 1=水平 2=垂直（见头文件）。 */
    n = xdb_layoutOrder(self, xdb_effectivePolicy(self), &plan, &tailExtra);
    if (!plan || n <= 0) {
        if (plan) XFree_System(plan);
        return;
    }
    /* 主轴总长 = 各按钮实长 + 固定间隙 + MacGap 额外间距 + 末尾余量。 */
    total = 0;
    for (i = 0; i < n; ++i)
        total += (vertical ? bh : bw) + plan[i].m_extra;
    if (n > 0) total += (int)(n - 1) * gap;
    total += tailExtra;
    if (vertical) {
        y = self->m_center ? (h - total) / 2 : h - total - 4;
        if (y < 4) y = 4;
        x = (w - bw) / 2;
        if (x < 0) x = 0;
    } else {
        x = self->m_center ? (w - total) / 2 : w - total - 4;
        if (x < 4) x = 4;
        y = (h - bh) / 2;
    }
    for (i = 0; i < n; ++i) {
        XRect r;
        if (vertical)
            y += plan[i].m_extra;
        else
            x += plan[i].m_extra;
        XRect_init(&r, x, y, bw, bh);
        if (plan[i].m_button)
            XWidget_setGeometryRect((XWidget*)plan[i].m_button, &r);
        if (vertical)
            y += bh + gap;
        else
            x += bw + gap;
    }
    /* 对标 Qt 模态对话框内 Tab 焦点链不越出对话框的窗口级语义：Qt
     * 的 QDialog 是独立原生窗口，QApplicationPrivate::focusNextPrev
     * Child_helper 的候选遍历天然以对话框窗口为界。XGui 单原生窗口
     * 模型下，XWidget 事件层 Tab 兜底按顶层窗口全域文档序移动焦点
     * （XWidget_focusChainTarget），消息框内 Tab×2 即越出模态子树
     * ——焦点落到页面触发按钮上，Esc 随即失效、对话框滞留（夜间台
     * 账 #23/#24）。以 setTabOrder 单跳链接把盒内按钮围成显式闭环
     * （i→i+1、末钮→首钮），XWidget 焦点链优先走显式链接，Tab/
     * Shift+Tab 在盒内按钮间环绕，永不越界。每次重排全量重建，增删
     * 按钮后不留悬空链接。单按钮不建链（无可环绕对象）。
     * 注意：闭环必须在 XFree_System(plan) 之前建立——plan 是本次
     * 布局的临时序列，free 后再读即 use-after-free（回归实测： phase32
     * 消息盒 addButton_2 路径 xdb_relayout 读已释放序列段错误）。 */
    if (n > 1) {
        for (i = 0; i < n; ++i) {
            XAbstractButton* a = plan[i].m_button;
            XAbstractButton* b = plan[(i + 1) % n].m_button;
            if (a && b)
                XWidget_setTabOrder((XWidget*)a, (XWidget*)b);
        }
    }
    XFree_System(plan);
}

static void VX_dialogButtonBox_resizeEvent(XWidget* self, XEvent* event)
{
    (void)event;
    xdb_relayout((XDialogButtonBox*)self);
}

/* ==================== Show 收口（P0-E4：首 AcceptRole 置 default） ==================== */

/** @brief Show 时把**首个 AcceptRole 按钮**置 default（P0-E4，对标
 *         QDialogButtonBoxPrivate::ensureFirstAcceptIsDefault
 *         qdialogbuttonbox.cpp:996-1042；event() 的 Show 分支 :1060-1061
 *         在 showEvent 派发前调用它）。
 *  @details Qt 语义：① 首个角色==AcceptRole 的成员且须是 QPushButton
 *           （qobject_cast 过滤，X 用 XObject_isA_class 同口径）；② 上溯
 *           父链找窗口级宿主 QDialog（找不到则以盒自身为扫描根）；③
 *           根下已有**其它** default 按钮时不抢；④ 仍无 default 则
 *           firstAccept->setDefault(true)，且宿主对话框存在、对话框
 *           内无 StrongFocus 子（盒子树除外）又无 focusWidget 时把焦点
 *           一并交给首 Accept 按钮（防焦点代理/首布局按钮抢 default）。 */
static void xdb_ensureFirstAcceptIsDefault(XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    XPushButton* firstAccept = NULL;
    XWidget* dialog = NULL;
    XWidget* p;
    bool hasDefault = false;
    if (!self || !self->m_buttons || !self->m_roles) return;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        int* role = (int*)XVector_at_base(self->m_roles, i);
        if (item && *item && role &&
            *role == (int)XDialogButtonBoxRole_AcceptRole) {
            /* Qt 只看 AcceptRole 桶的第一枚（YesRole 等各自成桶）。 */
            if (XObject_isA_class((XObject*)*item, XPushButton_class_init()))
                firstAccept = (XPushButton*)*item;
            break;
        }
    }
    if (!firstAccept) return;
    /* 上溯宿主对话框（Qt 的 while (!isWindow()) 父链 + qobject_cast
     * <QDialog*>；XDialogButtonBox 不继承 XDialog，按类表指针判）。 */
#if XDIALOG_ON
    p = (XWidget*)self;
    while (p && !XWidget_isWindow(p)) {
        XWidget* parent = XWidget_parentWidget(p);
        if (!parent) break;
        if (XObject_isA_class((XObject*)parent, XDialog_class_init())) {
            dialog = parent;
            break;
        }
        p = parent;
    }
#endif
    /* 扫描根下既有 default：有**别的**按钮已是 default 则不抢
     * （Qt 的 findChildren<QPushButton*> + isDefault 探测）。 */
    {
        XObjectList* list = XObject_findChildren_class(
            (XObject*)(dialog ? (XObject*)dialog : (XObject*)self), NULL,
            XPushButton_class_init(),
            XFindChildOption_ChildrenRecursively);
        if (list) {
            int64_t count = (int64_t)XContainer_size_base(
                (const XContainer*)list);
            int64_t j;
            for (j = 0; j < count; ++j) {
                XObject** child = (XObject**)XVector_at_base(list, j);
                if (child && *child && (XObject*)*child != (XObject*)firstAccept &&
                    XPushButton_isDefault((XPushButton*)*child)) {
                    hasDefault = true;
                    break;
                }
            }
            XClassDelete((XClass*)list);
        }
    }
    if (hasDefault) return;
    XPushButton_setDefault(firstAccept, true);
#if XDIALOG_ON
    /* 焦点补交（Qt :1029-1037）：宿主对话框存在、其下没有 StrongFocus
     * 子控件（盒自身子树除外）又没有已获焦控件时，把焦点交给首
     * Accept 按钮——无宿主对话框（盒裸用）不抢焦点（Qt 同口径）。 */
    if (dialog) {
        bool strongFocusChild = false;
        XObjectList* children = XObject_findChildren_class(
            (XObject*)dialog, NULL, XWidget_class_init(),
            XFindChildOption_ChildrenRecursively);
        if (children) {
            int64_t count = (int64_t)XContainer_size_base(
                (const XContainer*)children);
            int64_t j;
            for (j = 0; j < count; ++j) {
                XObject** child = (XObject**)XVector_at_base(children, j);
                if (child && *child &&
                    XWidget_isEnabled((XWidget*)*child) &&
                    !XWidget_isAncestorOf((XWidget*)self, (XWidget*)*child) &&
                    XWidget_focusPolicy((XWidget*)*child) ==
                        XWidgetFocusPolicy_StrongFocus) {
                    strongFocusChild = true;
                    break;
                }
            }
            XClassDelete((XClass*)children);
        }
        if (!strongFocusChild && !XWidget_focusWidget(dialog))
            XWidget_setFocus((XWidget*)firstAccept);
    }
#endif
}

/** @brief Show 事件槽：先按 Qt event() 的 Show 分支口径收口 default，
 *         再链父类（Qt event() 里 ensure 先于 QWidget::event 的
 *         showEvent 派发）。 */
static void VX_dialogButtonBox_showEvent(XWidget* self, XEvent* event)
{
    if (self && event && XEvent_type(event) == XEVENT_TYPE_SHOW)
        xdb_ensureFirstAcceptIsDefault((XDialogButtonBox*)self);
    XClass_Parent(XWidget, EXWidget_ShowEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/* ==================== 生命周期与虚表 ==================== */

static void VX_dialogButtonBox_deinit(XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    if (!self) return;
    /* SP-01：析构期抑制 Hide/Show 跟踪——基类随后级联删子按钮会派发
     * Hide 事件，过滤器此时不得再碰已/将释放的隐藏表。 */
    ++self->m_suppressHideTrack;
    if (self->m_hidden) {
        n = XVector_size_base((const XContainer*)self->m_hidden);
        for (i = 0; i < n; ++i) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, i);
            if (hb && hb->m_bridge)
                xdb_bridgeDestroyDeferred(hb->m_bridge, false);
        }
        XClassDelete(self->m_hidden);
        self->m_hidden = NULL;
    }
    n = self->m_bridges ? XVector_size_base(
            (const XContainer*)self->m_bridges) : 0;
    for (i = 0; i < n; ++i) {
        XDBBridge** bp =
            (XDBBridge**)XVector_at_base(self->m_bridges, i);
        xdb_bridgeDestroyDeferred(bp ? *bp : NULL, false);
    }
    if (self->m_bridges) {
        XClassDelete(self->m_bridges);
        self->m_bridges = NULL;
    }
    if (self->m_buttons) {
        XClassDelete(self->m_buttons);
        self->m_buttons = NULL;
    }
    if (self->m_roles) {
        XClassDelete(self->m_roles);
        self->m_roles = NULL;
    }
    if (self->m_standards) {
        XClassDelete(self->m_standards);
        self->m_standards = NULL;
    }
    /* SP-02：全量视图容器随盒释放（元素是借用指针，不拥有按钮本体——
     * 按钮的回收走 m_hidden/m_bridges 的既有路径）。 */
    if (self->m_allButtons) {
        XClassDelete(self->m_allButtons);
        self->m_allButtons = NULL;
    }
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/* ==================== SP-01：隐藏成员跟踪（hiddenButtons 层） ==================== */

/** @brief 隐藏表内按按钮查下标（无则 -1）。 */
static int xdb_hiddenIndexOf(const XDialogButtonBox* self,
                             const XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !button || !self->m_hidden) return -1;
    n = XVector_size_base((const XContainer*)self->m_hidden);
    for (i = 0; i < n; ++i) {
        XDBHiddenButton* hb =
            (XDBHiddenButton*)XVector_at_base(self->m_hidden, i);
        if (hb && hb->m_button == button) return (int)i;
    }
    return -1;
}

/** @brief Hide 事件：从四张平行表摘出、记入隐藏表（桥连接保持）。
 *  @details 对标 Qt QDialogButtonBoxPrivate::handleButtonHide 的
 *           HideToParent 分支（qdialogbuttonbox.cpp:925-932）：
 *           removeButton(button, HideEvent) 只摘角色桶、**保留 clicked /
 *           destroyed 连接与 standardButtonMap**，再 hiddenButtons.insert
 *           + layoutButtons。本库等价：四表摘出、桥不销毁（连接在桥上）、
 *           隐藏条目保存角色与标准掩码。父保持为盒（Qt HideEvent 分支不
 *           置 parent 0）⇒ clear() 不删隐藏者、盒析构时随子级联回收。 */
static void xdb_trackHide(XDialogButtonBox* self, XAbstractButton* button)
{
    int64_t i;
    XDBHiddenButton hb;
    if (!self || !button || !self->m_hidden || !self->m_buttons) return;
    if (self->m_suppressHideTrack) return;
    if (xdb_hiddenIndexOf(self, button) >= 0) return;
    i = xdb_indexOf(self, button);
    if (i < 0) return; /* 未登记（外部/子控件）不跟踪 */
    hb.m_button = button;
    hb.m_bridge = self->m_bridges
                      ? *(XDBBridge**)XVector_at_base(self->m_bridges, (int)i)
                      : NULL;
    hb.m_role = self->m_roles
                    ? *(int*)XVector_at_base(self->m_roles, (int)i) : 0;
    hb.m_standard = self->m_standards
                        ? *(int*)XVector_at_base(self->m_standards, (int)i)
                        : 0;
    if (!XVector_push_back_1_base(self->m_hidden, &hb)) return;
    if (self->m_bridges) XVector_remove_base(self->m_bridges, (int)i, 1);
    XVector_remove_base(self->m_buttons, (int)i, 1);
    if (self->m_roles) XVector_remove_base(self->m_roles, (int)i, 1);
    if (self->m_standards)
        XVector_remove_base(self->m_standards, (int)i, 1);
    xdb_unlinkFocus(button);
    /* 隐藏者被外部析构 ⇒ 摘隐藏表并回收桥（Qt handleButtonDestroyed 同位）。 */
    (void)XObject_connect((XObject*)button, XSignal(XObject_destroyed_signal),
                          (XObject*)self, xdb_hiddenDestroyedSlot,
                          XConnectionType_Direct);
    /* SP-02：视图同步——成员从可见段挪到隐藏段**尾部**（Qt allButtons
     * 口径：hide 不减员，只改列位）。 */
    xdb_syncAllButtons(self);
    xdb_relayout(self);
}

/** @brief Show 事件：按原角色/标准值/桥放回四表并重排（Qt :931-936 同位）。 */
static void xdb_trackShow(XDialogButtonBox* self, XAbstractButton* button)
{
    int idx;
    XDBHiddenButton hb;
    if (!self || !button || !self->m_hidden) return;
    if (self->m_suppressHideTrack) return;
    idx = xdb_hiddenIndexOf(self, button);
    if (idx < 0) return;
    hb = *(XDBHiddenButton*)XVector_at_base(self->m_hidden, idx);
    XVector_remove_base(self->m_hidden, idx, 1);
    (void)XObject_disconnect((XObject*)button,
                             XSignal(XObject_destroyed_signal),
                             (XObject*)self, xdb_hiddenDestroyedSlot);
    if (!self->m_buttons || !self->m_roles) {
        if (hb.m_bridge) xdb_bridgeDestroyDeferred(hb.m_bridge, false);
        return;
    }
    XVector_push_back_1_base(self->m_buttons, &hb.m_button);
    XVector_push_back_1_base(self->m_roles, &hb.m_role);
    if (self->m_standards)
        XVector_push_back_1_base(self->m_standards, &hb.m_standard);
    if (self->m_bridges)
        XVector_push_back_1_base(self->m_bridges, &hb.m_bridge);
    XWidget_setParent((XWidget*)hb.m_button, (XWidget*)self, 0);
    xdb_sortByRole(self);
    /* SP-02：视图同步——成员从隐藏段回到可见段桶位（Qt ShowToParent 分支
     * addButton(button, role, DoLayout, SkipConnect) 同位）。 */
    xdb_syncAllButtons(self);
    xdb_relayout(self);
}

/** @brief 隐藏按钮析构：摘隐藏表 + 回收桥（不触碰已释放按钮）。 */
static void xdb_hiddenDestroyedSlot(XObject* receiver, XVarList* args)
{
    XDialogButtonBox* self = (XDialogButtonBox*)receiver;
    XObject* obj = NULL;
    int idx;
    if (!self || !self->m_hidden) return;
    if (args) {
        XVarList_args_1(args, XObject*, o_);
        obj = (XObject*)o_;
    }
    idx = xdb_hiddenIndexOf(self, (XAbstractButton*)obj);
    if (idx < 0) return;
    {
        XDBHiddenButton hb =
            *(XDBHiddenButton*)XVector_at_base(self->m_hidden, idx);
        XVector_remove_base(self->m_hidden, idx, 1);
        if (hb.m_bridge) xdb_bridgeDestroyDeferred(hb.m_bridge, false);
    }
    /* SP-02：视图同步必须跟上——buttons() 的全量视图现含隐藏段指针，
     * 摘隐藏表后不重建会把**已析构按钮的悬空指针**留在 buttons() 里
     * （旧口径 buttons()=m_buttons 不含隐藏段，无此暴露）。 */
    xdb_syncAllButtons(self);
}

/** @brief 成员按钮事件过滤器：只跟踪 Hide/Show，其余放行。 */
static bool VX_dialogButtonBox_eventFilter(XObject* self, XObject* watched,
                                           XEvent* event)
{
    XDialogButtonBox* box = (XDialogButtonBox*)self;
    int type;
    if (!box || !watched || !event) return false;
    /* 抑制位先于任何容器解引用（deinit 期容器可能已释放）。 */
    if (box->m_suppressHideTrack) return false;
    if (!box->m_hidden) return false;
    type = XEvent_type(event);
    if (type == XEVENT_TYPE_HIDE)
        xdb_trackHide(box, (XAbstractButton*)watched);
    else if (type == XEVENT_TYPE_SHOW)
        xdb_trackShow(box, (XAbstractButton*)watched);
    return false;
}

/* ==================== SP-02：buttons() 全量视图（allButtons 层） ==================== */

/** @brief 重建全量成员视图（可见角色桶序 + 隐藏尾部追加）。
 *  @details 对标 Qt QDialogButtonBox::buttons() →
 *           QDialogButtonBoxPrivate::allButtons（qdialogbuttonbox.cpp:681-688）：
 *           `ret(visibleButtons()); for (hiddenButtons) ret.push_back(...)`
 *           ——成员 hide 后 buttons() **仍在列**（Qt 文档 "Returns a list of
 *           all buttons that have been added to the button box"，只是从角色
 *           桶位挪到尾部）。
 *           本库可见段 = m_buttons（xdb_sortByRole 维护为 Role 0..NRoles-1
 *           桶序、桶内登记序，即 Qt visibleButtons 的拼接结果，
 *           qdialogbuttonbox.cpp:670-679）；隐藏段 = m_hidden 登记序
 *           （对标 hiddenButtons 追加段）。成员每次增删/摘登记/隐藏/放回后
 *           整体重建（容器容量保留）；元素是借用指针，本表不拥有按钮本体。 */
static void xdb_syncAllButtons(XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_allButtons) return;
    XVector_clear_base((XContainer*)self->m_allButtons);
    if (self->m_buttons) {
        n = XVector_size_base((const XContainer*)self->m_buttons);
        for (i = 0; i < n; ++i)
            XVector_push_back_1_base(self->m_allButtons,
                                     XVector_at_base(self->m_buttons, i));
    }
    if (self->m_hidden) {
        n = XVector_size_base((const XContainer*)self->m_hidden);
        for (i = 0; i < n; ++i) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, i);
            if (hb && hb->m_button)
                XVector_push_back_1_base(self->m_allButtons, &hb->m_button);
        }
    }
}

XVtable* XDialogButtonBox_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XDialogButtonBox)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ResizeEvent,
                             VX_dialogButtonBox_resizeEvent);
    /* P0-E4：Show 收口——首个 AcceptRole 按钮置 default（对标 Qt
     * event() 的 QEvent::Show 分支）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_ShowEvent,
                             VX_dialogButtonBox_showEvent);
    /* SP-01：成员按钮的 Hide/Show 事件过滤器（盒自身作为过滤器对象）。
     * 只处理隐藏成员跟踪，其余事件放行（返回 false）。 */
    XVTABLE_OVERLOAD_DEFAULT(EXObject_EventFilter,
                             VX_dialogButtonBox_eventFilter);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VX_dialogButtonBox_deinit);
    return XVTABLE_DEFAULT;
}

void XDialogButtonBox_init(XDialogButtonBox* self, XWidget* parent,
                           XWidgetFlags flags)
{
    if (!self) return;
    XMemset(self, 0, sizeof(*self));
    XWidget_init(&self->m_base, parent, flags);
    XClassSetVtable(self, XDialogButtonBox);
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, false);
    self->m_buttons = XVector_Create(XAbstractButton*);
    self->m_roles = XVector_Create(int);
    self->m_standards = XVector_Create(int);
    self->m_bridges = XVector_Create(XDBBridge*);
    self->m_hidden = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                       sizeof(XDBHiddenButton), false);
    /* SP-02：全量视图容器（buttons() 的返回体；空表起步）。 */
    self->m_allButtons = XVector_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                           sizeof(XAbstractButton*), false);
    self->m_suppressHideTrack = 0;
    /* 默认方向 = 水平（数值沿用 Qt::Orientation：Horizontal==1、
     * Vertical==2；本机 6.8.3 实测 orientation()==1）。旧实现此处先写
     * 一个布局枚举值再改写为 1，前一行是死赋值，已删。 */
    self->m_orientation = 1;
    XWidget_resize(self, 300, 34);
}

void XDialogButtonBox_init_full(XDialogButtonBox* self, int standardButtons,
                                int orientation, XWidget* parent,
                                XWidgetFlags flags)
{
    if (!self) return;
    XDialogButtonBox_init(self, parent, flags);
    /* 对标 Qt 的带参构造 QDialogButtonBox(StandardButtons, Qt::Orientation,
     * QWidget*)：先定方向（只接受 1/2），再按位掩码建标准按钮。 */
    if (orientation == 1 || orientation == 2)
        XDialogButtonBox_setOrientation(self, orientation);
    XDialogButtonBox_setStandardButtons(self, standardButtons);
}

XDialogButtonBox* XDialogButtonBox_create_ex(XMemoryType memory,
                                             XWidget* parent,
                                             XWidgetFlags flags)
{
    XDialogButtonBox* self =
        (XDialogButtonBox*)XMemory_malloc(sizeof(*self), memory);
    if (!self) return NULL;
    XDialogButtonBox_init(self, parent, flags);
    Set_Class_Memory(self, memory);
    Set_Class_IsHeap(self, true);
    return self;
}

/* ==================== 方向与布局 ==================== */

void XDialogButtonBox_setOrientation(XDialogButtonBox* self, int orientation)
{
    if (!self) return;
    self->m_orientation = orientation;
    xdb_relayout(self);
}

int XDialogButtonBox_orientation(const XDialogButtonBox* self)
{
    return self ? self->m_orientation : 1;
}

void XDialogButtonBox_setCenterButtons(XDialogButtonBox* self, bool center)
{
    if (!self) return;
    self->m_center = center;
    xdb_relayout(self);
}

bool XDialogButtonBox_centerButtons(const XDialogButtonBox* self)
{
    return self ? self->m_center : false;
}

int XDialogButtonBox_layoutPolicy(const XDialogButtonBox* self)
{
    return xdb_effectivePolicy(self);
}

void XDialogButtonBox_setLayoutPolicy(XDialogButtonBox* self, int layout)
{
    if (!self) return;
    if (layout == (int)XDialogButtonBoxLayout_UnknownLayout) {
        /* -1 = 清除显式覆盖、回落平台判定（对标 Qt 的
         * `layoutPolicy` 每次 initLayout 都从 styleHint 重取的口径）。 */
        self->m_layoutPolicyExplicit = 0;
        self->m_layoutPolicy = 0;
    } else {
        /* 越界值按 Qt 的 `static_cast<ButtonLayout>` 口径**记录原值**：
         * 字段 XDialogButtonBox.h:149 为 int，整宽存入**无截断**（合法域
         * -1..4：-1=Unknown、0..4=五个具名策略，见头文件枚举）；
         * 排布侧 xdb_layoutOrder 对出域值回落 WinLayout（不崩，
         * unknownLayoutFallsBackToWin 锁）。 */
        self->m_layoutPolicyExplicit = 1;
        self->m_layoutPolicy = layout;
    }
    xdb_relayout(self);
}

void XDialogButtonBox_clearLayoutPolicy(XDialogButtonBox* self)
{
    XDialogButtonBox_setLayoutPolicy(self,
                                     (int)XDialogButtonBoxLayout_UnknownLayout);
}

/* ==================== 按钮管理 ==================== */

void XDialogButtonBox_addButton(XDialogButtonBox* self,
                                XAbstractButton* button,
                                XDialogButtonBoxRole role)
{
    XDBBridge* bridge;
    int zero = 0;
    int64_t existing;
    if (!self || !button || !self->m_buttons) return;
    /* 对标 Qt 6.8.3 QDialogButtonBox::addButton（qdialogbuttonbox.cpp）：
     * ① 无效角色**拒收**——本机实测 addButton(btn, InvalidRole) 打印
     *    "QDialogButtonBox::addButton: Invalid ButtonRole, button not
     *    added" 且 buttons() 计数不变；② 同一按钮重复添加时先
     *    removeButton 再以新角色登记——实测同按钮 addButton 两次后
     *    buttons().size() 仍为 1、buttonRole 返回**新**角色（旧实现会
     *    追加第二条平行表记录：按钮被布局摆两次、角色查询命中旧值）。 */
    if ((int)role < (int)XDialogButtonBoxRole_AcceptRole ||
        (int)role >= (int)XDialogButtonBoxRole_NRoles)
        return;
    existing = xdb_indexOf(self, button);
    if (existing >= 0)
        (void)xdb_detachIndex(self, (int)existing, true);
    bridge = xdb_bridgeCreate(self, button);
    if (!bridge) return;
    XVector_push_back_1_base(self->m_buttons, &button);
    XVector_push_back_1_base(self->m_roles, &role);
    XVector_push_back_1_base(self->m_standards, &zero);
    XVector_push_back_1_base(self->m_bridges, &bridge);
    XObject_connect((XObject*)button,
                      XSignal(XAbstractButton_clicked_signal),
                      (XObject*)bridge, xdb_bridgeClickedSlot,
                      XConnectionType_Direct);
    XWidget_setParent((XWidget*)button, (XWidget*)self, 0);
    /* SP-01：成员按钮装 Hide/Show 跟踪过滤器（盒自身作过滤器对象；
     * installEventFilter 幂等，重复登记/换角色不会叠加）。 */
    XObject_installEventFilter((XObject*)button, (XObject*)self);
    /* P0-E5：成员表按角色分桶（buttons() 对齐 Qt 的桶序拼接口径）。 */
    xdb_sortByRole(self);
    /* SP-02：视图同步（新增成员进可见段桶位）。 */
    xdb_syncAllButtons(self);
    xdb_relayout(self);
}

XPushButton* XDialogButtonBox_addButton_2(XDialogButtonBox* self,
                                          const char* utf8,
                                          XDialogButtonBoxRole role)
{
    XPushButton* button;
    if (!self) return NULL;
    if ((int)role < (int)XDialogButtonBoxRole_AcceptRole ||
        (int)role >= (int)XDialogButtonBoxRole_NRoles)
        return NULL; /* 无效角色不建按钮（对标 Qt 拒收无效角色）。 */
    button = XPushButton_create(self, 0);
    if (!button) return NULL;
    XPushButton_setText_2(button, utf8 ? utf8 : "");
    XDialogButtonBox_addButton(self, (XAbstractButton*)button, role);
    return button;
}

XPushButton* XDialogButtonBox_addButton_3(
    XDialogButtonBox* self, XDialogButtonBoxStandardButton which)
{
    const XDBStandard* std;
    XPushButton* button;
    int role;
    int stdVal;
    if (!self) return NULL;
    std = xdb_findStandard((int)which);
    if (!std) return NULL;
    button = XPushButton_create(self, 0);
    if (!button) return NULL;
    XPushButton_setText_2(button, std->text);
    role = std->role;
    stdVal = (int)which;
    {
        XDBBridge* bridge = xdb_bridgeCreate(self, (XAbstractButton*)button);
        if (!bridge) {
            XClassDelete(button);
            return NULL;
        }
        XVector_push_back_1_base(self->m_buttons, &button);
        XVector_push_back_1_base(self->m_roles, &role);
        XVector_push_back_1_base(self->m_standards, &stdVal);
        XVector_push_back_1_base(self->m_bridges, &bridge);
        XObject_connect((XObject*)button,
                          XSignal(XAbstractButton_clicked_signal),
                          (XObject*)bridge, xdb_bridgeClickedSlot,
                          XConnectionType_Direct);
        XWidget_setParent((XWidget*)button, (XWidget*)self, 0);
        /* SP-01：装 Hide/Show 跟踪过滤器（同 addButton）。 */
        XObject_installEventFilter((XObject*)button, (XObject*)self);
        /* P0-E5：成员表按角色分桶（同 addButton）。 */
        xdb_sortByRole(self);
        /* SP-02：视图同步（同 addButton）。 */
        xdb_syncAllButtons(self);
        xdb_relayout(self);
    }
    return button;
}

/* [死码清理] xdb_bridgeIndexOf 已删除：全仓无调用点（见审计清单）。
 */

void XDialogButtonBox_removeButton(XDialogButtonBox* self,
                                   XAbstractButton* button)
{
    int64_t index;
    if (!self || !button || !self->m_bridges) return;
    index = xdb_indexOf(self, button);
    if (index < 0) return;
    /* 只解除成员登记，不删除按钮本体（对标 Qt removeButton：按钮交还
     * 调用方）；桥接按运行期路径延迟回收，焦点链随之摘净。
     * Qt 6.8.3 QDialogButtonBoxPrivate::removeButton 的 ManualRemove 分支
     * 明确 `button->setParent(nullptr)`（qdialogbuttonbox.cpp:731-760），
     * 归还后 parentWidget()==NULL、调用方自行释放；不摘父会让按钮随盒
     * 级联析构（调用方再删即 Double Free）。 */
    (void)xdb_detachIndex(self, (int)index, true);
    XWidget_setParent_2((XWidget*)button, NULL);
    /* SP-02：视图同步——removeButton 是**真摘除**（Qt removeButton 同时清
     * 角色桶与 hiddenButtons，qdialogbuttonbox.cpp:736-739），按钮从
     * buttons() 消失（与 hide 不同）。 */
    xdb_syncAllButtons(self);
    xdb_relayout(self);
}

void XDialogButtonBox_clear(XDialogButtonBox* self)
{
    int64_t n;
    if (!self || !self->m_bridges) return;
    /* 对标 QDialogButtonBox::clear（qdialogbuttonbox.cpp:642-657）：
     *   standardButtonMap.clear();
     *   for (int i = 0; i < NRoles; ++i) {
     *       QList<QAbstractButton*>& list = d->buttonLists[i];
     *       for (auto button : std::as_const(list)) {
     *           QObjectPrivate::disconnect(button, destroyed, ...);
     *           delete button;
     *       }
     *       list.clear();
     *   }
     * ——**删除全部按钮**（标准按钮与用户 addButton 登记的按钮一并删除，
     * 不是"摘登记归还调用方"；本机 6.8.3 实测 clear 后 QPointer 变空）。
     * 本库按 Qt 所有权口径收口（r2 对齐，账本 234）：盒自建与用户登记
     * 的按钮都由盒删除，调用方不得再释放。
     * **销毁顺序（2026-12-03 对齐）**：Qt 外层按 ButtonRole **升序**
     * （:648 `for (int i = 0; i < NRoles; ++i)`）、内层按桶内**登记正序**
     * （:650 `for (auto button : std::as_const(list))`）逐个 `delete
     * button`（:653）。本库四张平行表由 xdb_sortByRole 的**稳定**插入
     * 排序维护为「角色升序 + 桶内登记序」⇒ **每轮摘除下标 0** 的删除
     * 次序与 Qt 的（角色, 桶内登记序）遍历次序一一对应。旧实现从尾到
     * 头删（角色降序、桶内逆序）⇒ 析构可见顺序与 Qt 相反（probe 锁：
     * clearDeletesInRoleAscendingRegistrationOrder）。
     * 每轮**先摘登记再 XClassDelete**：该项被删除后不再被读取（四表已
     * 摘走该槽，数组内容失效不会波及后续轮次），无悬空读。
     * **单一释放路径（2026-11-27 偏差收口）**：Qt 的 clear 对全部按钮走
     * 同一个立即 `delete button`，**不区分**"是否正处于自身 clicked
     * 发射帧"（qdialogbuttonbox.cpp:642-657 里只有 :653 的 `delete button`，
     * 没有 deleteLater、也没有任何发射态判断）⇒ 本函数一律 `XClassDelete`
     * （旧口径「发射中按钮 deleteLater、其余立即删」的双路径已废）。
     * clear 返回即按钮已释放、成员表已空（Qt 的 QPointer 变空）。
     * 发射中自删的安全性由**发射方**保证，Qt 的做法是 QPointer 守卫
     * （QAbstractButtonPrivate::emitClicked qabstractbutton.cpp:377-389、
     * QDialogButtonBoxPrivate::handleButtonClicked qdialogbuttonbox.cpp:879-884）；
     * 本框架对应链条：abstractbutton_clickInternal 把 clicked 放在收尾
     * 语句（XAbstractButton.c:872-874，其后无 self 访问）、鼠标/键盘释放
     * 路径其后只 `XEvent_accept`（XAbstractButton.c:1669-1671、1785-1787）、
     * VXCoreApplication_notify 分发后只用预捕获值（XCoreApplication.c:
     * 1008-1023）⇒ 标准点击路径（click()/鼠标/键盘）在 clicked 槽里 clear
     * 不再触碰已释放内存。
     * 桥接对象是内部实现物（不进 buttons()、调用方不可见）：其槽仍在派发
     * 时改走 deleteLater 并摘掉借用的 m_button/m_box——那是桥接自身的回收
     * 时机，不是按钮的释放路径（见 XDBBridge::m_inDispatch 注）。
     * **不调 xdb_relayout**：Qt 的 clear 不调 layoutButtons
     * （qdialogbuttonbox.cpp:642-657 只有删除；Qt 的 QLayout 由子控件
     * ChildRemoved 自动摘项，但 clear 返回前不重排）。本实现走完循环后
     * 成员表必空，而 xdb_relayout 在 n<=0 时本就早退（无按钮几何可清），
     * 盒自身几何不变 ⇒ 与 Qt 的「布局项已空、几何未重排」等价；旧实现
     * 末尾那一次调用是空转，还会让人误以为 clear 承担排布职责。若将来
     * 引入布局缓存/几何快照，须由按钮增删路径自行失效，不能依赖 clear
     * 重排。 */
    /* SP-01：clear 删除可见按钮会派发 Hide——抑制跟踪，隐藏表条目
     * （不在 m_buttons 内）不受影响、隐藏者存活（Qt clear 只删角色桶）。 */
    ++self->m_suppressHideTrack;
    while ((n = XVector_size_base((const XContainer*)self->m_bridges)) > 0) {
        /* 先按**值**取出首项再摘登记：remove 会把后续元素 memcpy 前移
         * （末槽保留原值的残影），若保存的是槽位指针 XAbstractButton**
         * 再解引用，删到的是"下一枚"、末轮重复删最后一枚（首枚泄漏 +
         * 二次释放实锤）。 */
        XAbstractButton* button =
            self->m_buttons
                ? *(XAbstractButton**)XVector_at_base(self->m_buttons, 0)
                : NULL;
        XDBBridge** bp =
            (XDBBridge**)XVector_at_base(self->m_bridges, 0);
        XDBBridge* bridge = bp ? *bp : NULL;
        bool bridgeInDispatch = bridge && bridge->m_inDispatch;
        xdb_bridgeDestroyDeferred(bridge, bridgeInDispatch);
        if (bridge && bridgeInDispatch) {
            /* 桥接延迟回收期间去借用：同一 clicked 发射的快照里若还留着
             * 指向本桥接的副本，槽入口的 !m_button 守卫让这次回调空返回
             * （不再以悬空按钮指针发盒的 clicked）。 */
            bridge->m_button = NULL;
            bridge->m_box = NULL;
        }
        XVector_remove_base(self->m_bridges, 0, 1);
        if (self->m_buttons)
            XVector_remove_base(self->m_buttons, 0, 1);
        if (self->m_roles)
            XVector_remove_base(self->m_roles, 0, 1);
        if (self->m_standards)
            XVector_remove_base(self->m_standards, 0, 1);
        if (button) {
            /* 删除前先解除显式焦点链残留（见 xdb_unlinkFocus 注）：闭环
             * 覆盖不到已移出成员表的按钮，邻居删除后其 next/prev 悬空，
             * 后续 delete 该按钮即读已释放内存。 */
            xdb_unlinkFocus(button);
            XClassDelete((XClass*)button);
        }
    }
    --self->m_suppressHideTrack;
    /* SP-02：视图同步——clear 只遍历角色桶（隐藏表不触，qdialogbuttonbox
     * .cpp:642-657 无 hiddenButtons 清理），buttons() 只剩隐藏成员（Qt
     * allButtons 同口径：隐藏段不因 clear 减员）。 */
    xdb_syncAllButtons(self);
}

const XVector* XDialogButtonBox_buttons(const XDialogButtonBox* self)
{
    /* SP-02（2026-12-10 对齐修）：返回**全量视图**（可见角色桶序 + 隐藏
     * 成员尾部追加），对标 Qt QDialogButtonBox::buttons() →
     * QDialogButtonBoxPrivate::allButtons（qdialogbuttonbox.cpp:664-668 与
     * :681-688：`ret(visibleButtons()); for (hiddenButtons) ret.push_back`
     * ——hide 后成员**仍在列**，只从桶位挪到尾部）。旧口径直接返回
     * m_buttons（只含可见），与 Qt 的增员语义不符。视图在成员增删
     * （addButton/addButton_3/removeButton/clear/setStandardButtons）与
     * 隐藏/放回（trackHide/trackShow）路径由 xdb_syncAllButtons 整体重建。
     * 借用指针契约不变：禁止释放或修改；两次调用之间无成员变动时指针
     * 稳定（同一容器，容量保留）。 */
    return self ? self->m_allButtons : NULL;
}

XDialogButtonBoxRole XDialogButtonBox_buttonRole(
    const XDialogButtonBox* self, XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !button || !self->m_buttons || !self->m_roles) return -1;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        int* role = (int*)XVector_at_base(self->m_roles, i);
        if (item && *item == button && role)
            return (XDialogButtonBoxRole)*role;
    }
    /* SP-01：隐藏成员仍报角色（Qt buttonRole 查 hiddenButtons，:706）。 */
    {
        int hi = xdb_hiddenIndexOf(self, (const XAbstractButton*)button);
        if (hi >= 0) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, hi);
            if (hb) return (XDialogButtonBoxRole)hb->m_role;
        }
    }
    return XDialogButtonBoxRole_InvalidRole;
}

void XDialogButtonBox_setStandardButtons(
    XDialogButtonBox* self, int buttons)
{
    int i;
    int64_t j;
    int64_t n;
    if (!self) return;
    /* 对标 Qt 6.8.3 QDialogButtonBox::setStandardButtons
     * （qdialogbuttonbox.cpp:820-830，注释 "Clear out all the old
     * standard buttons, then recreate them"）：只
     * qDeleteAll(standardButtonMap.keys()) 即只删除标准按钮；用户经
     * addButton(button, role) 登记的自定义按钮在 buttonLists 里原样
     * 保留。此前走 clear() 把用户按钮一并摘父移出，混合使用两种
     * addButton 的对话框重设标准按钮后用户按钮消失（对齐修复）。 */
    if (self->m_bridges && self->m_buttons) {
        n = XVector_size_base((const XContainer*)self->m_bridges);
        for (j = n - 1; j >= 0; --j) {
            XAbstractButton** btnSlot;
            XAbstractButton* button;
            int* stdVal = self->m_standards
                      ? (int*)XVector_at_base(self->m_standards, j)
                      : NULL;
            XDBBridge** bp =
                (XDBBridge**)XVector_at_base(self->m_bridges, j);
            btnSlot = self->m_buttons
                      ? (XAbstractButton**)XVector_at_base(self->m_buttons, j)
                      : NULL;
            /* 先按**值**取出按钮再摘表（对齐 clear 的同类订正，.c:1515）：
             * XVector_remove_base 会把后续元素 memcpy 前移，旧实现保存槽位
             * 指针、在 remove 之后才解引用（靠"末槽残影"才成立）⇒ 同步删
             * 改为显式取真值，先摘表/信号再同步 delete，全程无悬空读。 */
            button = btnSlot ? *btnSlot : NULL;
            if (!stdVal || *stdVal == 0)
                continue; /* 用户按钮：保留成员资格与父级。 */
            /* 先断开桥接 clicked 连接并把本项从四张平行表摘除（下四行），
             * 再同步释放按钮本体（下文 XClassDelete）——与 clear 同一顺序。 */
            xdb_bridgeDestroyDeferred(bp ? *bp : NULL, true);
            XVector_remove_base(self->m_bridges, j, 1);
            if (self->m_buttons)
                XVector_remove_base(self->m_buttons, j, 1);
            if (self->m_roles)
                XVector_remove_base(self->m_roles, j, 1);
            if (self->m_standards)
                XVector_remove_base(self->m_standards, j, 1);
            if (button) {
                /* 摘除即解除显式焦点链残留（见 xdb_unlinkFocus 注）。 */
                xdb_unlinkFocus(button);
                /* 盒自建标准按钮归盒所有（§8.0g6）。对标 Qt 6.8.3
                 * QDialogButtonBox::setStandardButtons 的同步
                 * `qDeleteAll(oldButtons)`（qdialogbuttonbox.cpp:825-827：
                 * `const auto oldButtons = d->standardButtonMap.keys();
                 *  d->standardButtonMap.clear(); qDeleteAll(oldButtons);`）
                 * ⇒ 在**先摘表、桥接已 disconnect 之后**同步 XClassDelete，
                 * 函数返回即旧按钮已析构，不再留在对象树里被同拍的默认
                 * 按钮遍历命中（F2 登记的相邻偏差源头）。与 clear 的
                 * `delete button`（qdialogbuttonbox.cpp:642-657）同属单一
                 * 立即释放路径；旧 deleteLater 口径（XObject_deleteLater）
                 * 已废，断言见 setStandardButtonsDeletesOldStandardsSync。 */
                XClassDelete((XClass*)button);
            }
        }
        xdb_relayout(self);
        /* SP-02：视图同步——先按"删除后"收口（setStandardButtons(0) 即
         * 全空、不再走下方重建循环），随后每枚重建按钮经 addButton_3
         * 再同步。 */
        xdb_syncAllButtons(self);
    }
    for (i = 0; i < XDB_STANDARD_COUNT; ++i) {
        if (g_xdbStandards[i].standard & buttons)
            XDialogButtonBox_addButton_3(
                self, (XDialogButtonBoxStandardButton)g_xdbStandards[i].standard);
    }
}

int XDialogButtonBox_standardButtons(const XDialogButtonBox* self)
{
    int64_t i;
    int64_t n;
    int mask = 0;
    if (!self || !self->m_standards) return 0;
    n = XVector_size_base((const XContainer*)self->m_standards);
    for (i = 0; i < n; ++i) {
        int* std = (int*)XVector_at_base(self->m_standards, i);
        if (std) mask |= *std;
    }
    /* SP-01：隐藏的**标准**按钮仍计入掩码（Qt HideEvent 保留
     * standardButtonMap，qdialogbuttonbox.cpp:731-760）。 */
    if (self->m_hidden) {
        n = XVector_size_base((const XContainer*)self->m_hidden);
        for (i = 0; i < n; ++i) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, i);
            if (hb) mask |= hb->m_standard;
        }
    }
    return mask;
}

XDialogButtonBoxStandardButton XDialogButtonBox_standardButton(
    const XDialogButtonBox* self, XAbstractButton* button)
{
    int64_t i;
    int64_t n;
    if (!self || !button || !self->m_buttons || !self->m_standards)
        return XDialogButtonBoxStandard_NoButton;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        int* std = (int*)XVector_at_base(self->m_standards, i);
        if (item && *item == button && std)
            return (XDialogButtonBoxStandardButton)*std;
    }
    /* SP-01：隐藏的标准按钮仍可反查掩码（Qt standardButtonMap 保留）。 */
    {
        int hi = xdb_hiddenIndexOf(self, (const XAbstractButton*)button);
        if (hi >= 0) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, hi);
            if (hb) return (XDialogButtonBoxStandardButton)hb->m_standard;
        }
    }
    return XDialogButtonBoxStandard_NoButton;
}

XPushButton* XDialogButtonBox_button(
    const XDialogButtonBox* self, XDialogButtonBoxStandardButton which)
{
    int64_t i;
    int64_t n;
    if (!self || !self->m_buttons || !self->m_standards) return NULL;
    /* 对标 Qt QDialogButtonBox::button：查的是"标准按钮槽位"，NoButton
     * 永不存在成员 → 返回 NULL。addButton(button, role) 登记的自定义
     * 按钮在 m_standards 平行表里以 0（NoButton）哨兵占位，此前查询
     * NoButton 会误命中该哨兵返回自定义按钮，偏离 Qt 文档口径。 */
    if (which == XDialogButtonBoxStandard_NoButton) return NULL;
    n = XVector_size_base((const XContainer*)self->m_buttons);
    for (i = 0; i < n; ++i) {
        int* std = (int*)XVector_at_base(self->m_standards, i);
        XAbstractButton** item =
            (XAbstractButton**)XVector_at_base(self->m_buttons, i);
        if (std && *std == (int)which && item && *item)
            return (XPushButton*)*item;
    }
    /* 〔FIX-MBX B2C 2026-12-08 对齐修〕隐藏的标准按钮仍按原指针返回。
     * Qt 依据：QDialogButtonBox::button 查 standardButtonMap
     * （qdialogbuttonbox.cpp:847-856），而 HideEvent 分支**保留**该表
     * （:725-727「HideEvent keeps connections alive, standard buttons
     * remain in standardButtonMap」；removeButton 的 HideEvent case
     * :731-760 直接 break，不执行 standardButtonMap.remove）⇒ 按标准值
     * 查按钮与可见性无关。本库 SP-01 在成员按钮 HideToParent 时把它摘
     * 进 m_hidden（xdb_trackHide；2026-12-10 SP-02 起 buttons() 的全量
     * 视图含隐藏者，角色桶登记 m_buttons 仍只含可见——两条口径各自对齐
     * Qt 的 standardButtonMap / buttonLists），标准掩码寄存在隐藏条目里；
     * standardButton()/buttonRole()/standardButtons() 三个同族查询均已
     * 回查隐藏表，唯 button() 漏了
     * ⇒ 消息盒收口隐藏后 XMessageBox_button（纯委托本函数）返回 NULL
     * （B2C 复核登记的偏差；xgui_regression_test 钉桩自注「产品修复
     * （button() 也查 hidden 表）后翻转为 != NULL」即指此处）。此处与
     * 三个同族查询对齐：回查隐藏表，Hide 跟踪语义零改动。 */
    if (self->m_hidden) {
        n = XVector_size_base((const XContainer*)self->m_hidden);
        for (i = 0; i < n; ++i) {
            XDBHiddenButton* hb =
                (XDBHiddenButton*)XVector_at_base(self->m_hidden, i);
            if (hb && hb->m_standard == (int)which && hb->m_button)
                return (XPushButton*)hb->m_button;
        }
    }
    return NULL;
}

/* ==================== 信号 ==================== */

void* XDialogButtonBox_clicked_signal(XDialogButtonBox* self,
                                      XAbstractButton* button)
{
    (void)self;
    (void)button;
    return (void*)(size_t)XDialogButtonBox_clicked_signal;
}

void* XDialogButtonBox_accepted_signal(XDialogButtonBox* self)
{
    (void)self;
    return (void*)(size_t)XDialogButtonBox_accepted_signal;
}

void* XDialogButtonBox_helpRequested_signal(XDialogButtonBox* self)
{
    (void)self;
    return (void*)(size_t)XDialogButtonBox_helpRequested_signal;
}

void* XDialogButtonBox_rejected_signal(XDialogButtonBox* self)
{
    (void)self;
    return (void*)(size_t)XDialogButtonBox_rejected_signal;
}




#endif /* XWIDGET_ON && XPUSHBUTTON_ON && XDIALOGBUTTONBOX_ON */

#endif /* XGUI_ON */
