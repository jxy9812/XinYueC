
/**
 * @file       HsfLogin.c
 * @brief      客户端登录窗口实现。
 * @details    [流程] 登录钮 → 组装 host:port → HsfLinkClient_open（注册
 *             ready/fail 回调）→ 按钮禁用等待 → ready&&isReady：记忆
 *             地址/用户 → done(true)；fail（认证失败/首连不可达）：
 *             done(false) 并恢复输入。ready 回调是多订阅表，登录窗槽位
 *             与远端 provider 互不覆盖。[快捷] 下拉「本机服务器」一键
 *             回填 127.0.0.1:6100（服务端缺省端口口径见 XhsfLinkProto.h）。
 *             [离屏截图] --shot 模式下窗口在屏外静默出图后退出（CI 用）。
 *             [主窗之上·无边框·模态] 见 HsfLogin.h 文件头：父链居中、
 *             原生 transient owner、应用模态门挡住主窗输入。
 */
#include "HsfLogin.h"

#include "HsfLinkClient.h"
#include "HsfSettingsStore.h"
#include "HsfTheme.h"
#include "HsfUi.h"          /* hsfUi_globalFontPct（全局字体缩放）。 */
#include "XFont.h"          /* 控件字号折算（XFont_setPixelSize）。 */
#include "XhsfLinkProto.h"

#include "XGuiApplication.h"
#include "XWidget.h"
#include "XBoxLayout.h"
#include "XLabel.h"
#include "XLineEdit.h"
#include "XAbstractButton.h"
#include "XComboBox.h"
#include "XCheckBox.h"
#include "XSpinBox.h"
#include "XPushButton.h"
#include "XScrollArea.h"
#include "XAbstractEventDispatcher.h"
#include "XScreen.h"           /* 主屏几何（手机铺开用） */
#include "XObject.h"
#include "XDateTime.h"
#include "XMemory.h"
#include "XPrintf.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include "XImage.h"
#include "XPainter.h"
#include "XWindowEvent.h"   /* XMouseEvent_* 访问器（自绘条拖动/关闭）。 */
#include "XWidget_Protected.h"

/** @brief 登录窗固定尺寸（竖屏小窗；够放表单即可）。 */
#define HSF_LOGIN_W  420
#define HSF_LOGIN_H  560

/** @brief 登录窗控件文本字号源码基准（默认渲染口径 16；全局字体缩放
 *         的幂等锚点——重放/建窗折算以这份常量为基准）。 */
#define HSF_LOGIN_FONT_PX 16

/** @brief 自绘标题条高度（无边框窗的拖动把手 + 关闭钮区）。 */
#define HSF_LOGIN_BAR_H  36
/** @brief 关闭钮边长（右上角 [×] 热区）。 */
#define HSF_LOGIN_CLOSE_W 36

/** @brief 标题条配色（与主窗品牌蓝同源，见 HsfTheme.h）。 */
#define HSF_LOGIN_BAR_BG     0xff1f4e79u /**< 条底色（品牌深蓝）。 */
#define HSF_LOGIN_BAR_HOVER  0xffe81123u /**< [×] 悬停/按住红（Win10 口径）。 */
#define HSF_LOGIN_FRAME      0xff5a6572u /**< 面板 1px 边框。 */

/** @brief 下拉预设：本机服务器。 */
#define HSF_LOGIN_PRESET_LOCAL   0
/** @brief 下拉预设：自定义地址（不回填）。 */
#define HSF_LOGIN_PRESET_CUSTOM  1

/** @brief 登录窗对象（m_base 必须第一成员）。 */
struct HsfLoginWindow {
    XWidget      m_base;        /**< 顶层窗口；必须是第一个成员。 */
    XVBoxLayout  m_rootLayout;  /**< 窗口根布局（只放滚动壳；边距让位自绘条）。 */
    XScrollArea  m_scroll;      /**< 滚动壳（表单装不下时可滚，见下）。 */
    XWidget*     m_form;        /**< 表单容器（滚动壳的内容视口；借用）。 */
    XVBoxLayout  m_layout;      /**< 表单垂直布局（挂在 m_form 上）。 */
    XLabel       m_title;       /**< 标题。 */
    XLabel       m_hostLabel;   /**< 「服务器地址」。 */
    XLabel       m_portLabel;   /**< 「端口」。 */
    XComboBox    m_preset;      /**< 预设下拉（本机服务器/自定义）。 */
    XLineEdit    m_hostEdit;    /**< 地址编辑框。 */
    XSpinBox     m_portSpin;    /**< 端口。 */
    XLabel       m_userLabel;   /**< 「用户名」。 */
    XLineEdit    m_userEdit;    /**< 用户名。 */
    XLabel       m_passLabel;   /**< 「密码」。 */
    XLineEdit    m_passEdit;    /**< 密码（密码回显）。 */
    XCheckBox    m_rememberUser; /**< 「记住账号」（勾选=用户名落本地并回填）。 */
    XCheckBox    m_rememberPass; /**< 「记住密码」（勾选=用户名+口令混淆落本地）。 */
    XLayout*     m_optLayout;   /**< 勾选行布局（借用；缩放后需失效重测宽度）。 */
    XPushButton  m_loginBtn;    /**< 登录钮。 */
    XLabel       m_status;      /**< 状态/错误行。 */
    /* ---- 状态 ---- */
    HsfLoginDoneFn m_done;      /**< 结果回调。 */
    void*          m_doneUser;  /**< 回调令牌。 */
    bool           m_pending;   /**< 登录在途（回调已挂，等待结果）。 */
    bool           m_finished;  /**< 已回调过（结果只发一次）。 */
    bool           m_modalGate; /**< 已登记应用模态门（关闭时要摘）。 */
    /** [切换账户不退出应用 2026-11-11] 关闭本窗是否**退出整个应用**：
     *  首启路径（尚未登录）⇒ true（取消登录即退出，符合原语义）；
     *  切换账户路径（主窗已在、只是换账号）⇒ false（只关本窗，
     *  主窗保留——对齐 Python「退出登录 ≠ 退出进程」的失败分支口径）。 */
    bool           m_quitOnClose;
    XTimerId       m_shotTimer; /**< 离屏截图拍（XTIMER_INVALID_ID=无）。 */
    const char*    m_shotPath;  /**< 截图输出路径（借用；NULL=无）。 */
    XHandle        m_focusPump; /**< 焦点跟随泵（焦点控件滚入可视区；0=无）。 */
    XWidget*       m_lastFocus; /**< 上次见到的焦点控件（用于判变化）。 */
    /* ---- 无边框窗的拖动/关闭（自绘条，见 paintEvent） ---- */
    bool           m_dragArmed; /**< 条上按下（拖动武装）。 */
    bool           m_closeHot;  /**< [×] 悬停态（重绘驱动）。 */
    bool           m_closeDown; /**< [×] 按住态。 */
    XPoint         m_dragOrigin;/**< 按下时的**全局**指针位。 */
    XPoint         m_dragWinPos;/**< 按下时的窗口全局原点。 */
    /* ---- 全局字体缩放折算落值（建窗时一次性；0=未折算回落常量） ---- */
    int            m_barH;      /**< 自绘条带高（HSF_LOGIN_BAR_H × 全局）。 */
    int            m_barFontPx; /**< 条带标题字号（基准 16 × 全局）。 */
};

XCLASS_DEFINE_BEGING(HsfLoginWindow)
XCLASS_DEFINE_EXTEND_END(HsfLoginWindow, XWidget)


/* ==================== 无头登录（CI/联调） ==================== */

/**
 * @brief 认证失败原因 → 用户可读文案。
 * @return 静态 UTF-8 文案（不释放）。
 * @details [为什么要分] 失败回调不带参数，原先登录窗一律显示
 *          「密码错误/服务器不可达/root 已在别处登录」三合一——用户照着
 *          「密码错误」重输口令，结果把服务端账户失败计数打到锁定。
 *          2026-11-09 起框架把「策略拒绝（账户已在线）」与「口令错」分成
 *          不同结果码，这里按 HsfLinkClient_lastAuthFailure() 回填准确原因。
 *          数值见 XLinkClientAuthFailure（1 BadUser / 2 BadPassword /
 *          3 Locked / 4 Rejected / 5 NoCredential / 6 Timeout /
 *          7 Proof / 8 Protocol）。
 */
static const char* hsfLoginFailureText(void)
{
    switch (HsfLinkClient_lastAuthFailure()) {
    case 1:  return "登录失败：用户不存在";
    case 2:  return "登录失败：口令错误";
    case 3:  return "登录失败：账户已锁定（失败次数过多）";
    case 4:  return "登录失败：服务端拒绝（该账户可能已在别处登录，"
                    "或会话数已达上限）";
    case 5:  return "登录失败：本端未配置登录凭据";
    case 6:  return "登录超时：服务器不可达或网络异常";
    case 7:  return "登录失败：服务端证明校验失败（可疑对端）";
    case 8:  return "登录失败：认证帧畸形";
    default: return "登录失败：认证失败/服务器不可达";
    }
}

static HsfLoginDoneFn g_headlessDone = NULL;    /**< 结果回调。 */
static void* g_headlessUser = NULL;             /**< 回调令牌。 */
static bool g_headlessPending = false;          /**< 在途标志。 */

/** @brief 无头登录就绪代理：转发 done(true)。 */
static void hsfHeadlessOnReadyProxy(void* userData)
{
    HsfLoginDoneFn done;
    void* user;
    (void)userData;
    if (!g_headlessPending || !HsfLinkClient_isReady()) return;
    g_headlessPending = false;
    done = g_headlessDone;
    user = g_headlessUser;
    g_headlessDone = NULL;
    if (done) done(user, true, "");
}

/**
 * @brief 无头登录失败代理：转发 done(false)；瞬时拒绝且框架仍在重试时继续等。
 * @details [2026-11-09 根修] 首登撞上服务端未回收的旧会话（账户已在线）时，
 *          框架会按 XLINK_AUTH_REJECT_RETRY_LIMIT 退避重连，通常几秒后即
 *          自动登录成功。原实现收到第一次 authFailed 就置 pending=false 并
 *          让进程退出，等于把自动恢复砍掉——现场（人或 CI 用 --login）看到
 *          的就是「有时候登不上，等一会儿再开就好」。这里在「仍在重试」时
 *          只记日志、保留 pending；真正收手（重试耗尽/永久失败）时框架状态
 *          已不是 Reconnecting，最后一次 authFailed 正常转 done(false)。
 */
static void hsfHeadlessOnFailProxy(void* userData)
{
    HsfLoginDoneFn done;
    void* user;
    (void)userData;
    if (!g_headlessPending) return;
    if (HsfLinkClient_isReconnecting()) {
        XPrintf("HsfLogin: 无头登录首试被拒（%s），框架重连中，继续等待\n",
                hsfLoginFailureText());
        return;
    }
    g_headlessPending = false;
    done = g_headlessDone;
    user = g_headlessUser;
    g_headlessDone = NULL;
    if (done) done(user, false, hsfLoginFailureText());
}

/* ==================== 内部工具 ==================== */

/**
 * @brief 摘除应用模态门（登录窗收尾的必做一步）。
 * @details 门是全局单值：登录窗登记后主窗输入被吞。登录成功（主窗接管
 *          交互）与取消/失败（退出循环）都必须解除，否则主窗永久只读。
 *          `gate==self` 守卫使重复调用幂等（XDialog 同口径）。
 */
static void hsfLoginDropGate(HsfLoginWindow* self)
{
    if (!self || !self->m_modalGate) return;
    self->m_modalGate = false;
    if (XWidget_applicationModalWidget() == (XWidget*)self)
        XWidget_setApplicationModalWidget(NULL);
}

/**
 * @brief 完成回调（一次性保护；窗口在自动模式外由调用方回收）。
 */
static void hsfLoginFinish(HsfLoginWindow* self, bool ok, const char* err)
{
    if (!self || self->m_finished) return;
    self->m_finished = true;
    self->m_pending = false;
    /* 结果已定 → 交互交还调用方（成功=主窗；失败=退出）。模态门先于此
     * 解除，回调里做的收尾动作（建主窗/退循环）不会被自己的门挡住。 */
    hsfLoginDropGate(self);
    if (self->m_done)
        self->m_done(self->m_doneUser, ok, ok ? "" : (err ? err : ""));
}

/* ==================== 口令本地混淆（XOR+hex，绑定用户名） ==================== */
/* [口径] 这不是加密：目的是 INI 里不出现口令明文（防肩窥/误拷贝泄露）。
 * 本机攻击者可逆。密钥 = "HsfLogin:" + 用户名 循环异或，换用户名即失效。 */

/** @brief 生成与用户名绑定的异或密钥流。 */
static void hsfLoginKeyStream(const char* user, uint8_t* out, size_t cap)
{
    static const char kPrefix[] = "HsfLogin:";
    size_t klen = sizeof(kPrefix) - 1;
    size_t ulen = user ? strlen(user) : 0;
    size_t total = klen + ulen;
    size_t i;
    for (i = 0; i < cap; ++i) {
        const char* src = (i < klen) ? kPrefix + i
                          : (ulen ? user + (i - klen) % ulen : kPrefix);
        out[i] = (uint8_t)*src;
        (void)total;
    }
}

/**
 * @brief 口令 → 混淆 hex 文本（INI 落盘形态）。
 * @return 成功返回 true；容量不足返回 false。
 */
static bool hsfLoginObfuscate(const char* user, const char* pass,
                              char* outHex, size_t cap)
{
    uint8_t key[64];
    size_t n = pass ? strlen(pass) : 0;
    size_t i;
    if (n * 2 + 1 > cap) return false;
    if (n > 64) return false;   /* 与密钥流容量对齐的超长防御。 */
    hsfLoginKeyStream(user, key, sizeof(key));
    for (i = 0; i < n; ++i)
        snprintf(outHex + i * 2, 3, "%02x", (unsigned)(pass[i] ^ key[i]));
    outHex[n * 2] = '\0';
    return true;
}

/**
 * @brief 混淆 hex 文本 → 口令（逆变换）。
 * @return 成功返回 true；hex 非法/容量不足返回 false。
 */
static bool hsfLoginDeobfuscate(const char* user, const char* hex,
                                char* outPass, size_t cap)
{
    uint8_t key[64];
    size_t n = hex ? strlen(hex) : 0;
    size_t i;
    if (n == 0 || (n % 2) != 0 || n / 2 >= cap) return false;
    hsfLoginKeyStream(user, key, sizeof(key));
    for (i = 0; i < n / 2; ++i) {
        char byte[3];
        unsigned v = 0;
        byte[0] = hex[i * 2];
        byte[1] = hex[i * 2 + 1];
        byte[2] = '\0';
        v = (unsigned)strtoul(byte, NULL, 16);
        outPass[i] = (char)(v ^ key[i]);
    }
    outPass[n / 2] = '\0';
    return true;
}

/**
 * @brief 记忆连接参数（设置落盘；口令按勾选决定混淆保存或清除）。
 */
static void hsfLoginRemember(const char* host, int port, const char* user,
                             const char* pass, bool rememberUser,
                             bool rememberPass)
{
    /* 联动归一（QQ 口径）：存密码必存账号；两者皆否时用户名也不留。 */
    if (rememberPass) rememberUser = true;
    if (!HsfSettingsStore_isOpen()) return;
    HsfSettingsStore_setString("server/lastHost", host);
    HsfSettingsStore_setInt("server/lastPort", port);
    HsfSettingsStore_setInt("login/rememberUser", rememberUser ? 1 : 0);
    HsfSettingsStore_setInt("login/rememberPass", rememberPass ? 1 : 0);
    if (rememberUser && user && user[0])
        HsfSettingsStore_setString("server/lastUser", user);
    else
        HsfSettingsStore_setString("server/lastUser", "");   /* 不记=清除。 */
    if (rememberPass) {
        /* [空口令=记缺省 root 2026-11-12] 登录槽对空口令补缺省 root 再
         * 发（占位承诺）——「记住密码」记住的必须是**实际用于认证的那
         * 一个**；否则空口令+记住密码的组合重启后勾选态丢失（还原条件
         * passHex 非空失败），用户观感 = 「记住了却没记住」（实锅）。
         * 填了原样记。 */
        char hex[160];
        const char* eff = (pass && pass[0]) ? pass : "root";
        if (hsfLoginObfuscate(user, eff, hex, sizeof(hex)))
            HsfSettingsStore_setString("login/passHex", hex);
        else
            HsfSettingsStore_setString("login/passHex", "");
    } else {
        HsfSettingsStore_setString("login/passHex", "");   /* 不记=清除。 */
    }
    HsfSettingsStore_sync();
}

/** @brief 读字符串键的便捷封装（空缓冲安全）。 */
static void hsfLoginRecall(const char* key, char* out, size_t cap)
{
    out[0] = '\0';
    if (HsfSettingsStore_isOpen())
        HsfSettingsStore_getString(key, out, cap);
}

/* ==================== 槽 ==================== */

/**
 * @brief 就绪回调：连接+认证成功（或断线重连翻转）。
 */
static void hsfLoginOnReady(void* userData)
{
    HsfLoginWindow* self = (HsfLoginWindow*)userData;
    if (!self || !HsfLinkClient_isReady()) return;
    if (self->m_pending) {
        hsfLoginRemember(XLineEdit_text(&self->m_hostEdit),
                         XSpinBox_value(&self->m_portSpin),
                         XLineEdit_text(&self->m_userEdit),
                         XLineEdit_text(&self->m_passEdit),
                         XCheckBox_isChecked(&self->m_rememberUser),
                         XCheckBox_isChecked(&self->m_rememberPass));
        XLabel_setText_2(&self->m_status, "登录成功，进入主界面…");
    }
    hsfLoginFinish(self, true, "");
}

/**
 * @brief 失败回调：认证失败或首连不可达。
 */
static void hsfLoginOnFail(void* userData)
{
    HsfLoginWindow* self = (HsfLoginWindow*)userData;
    if (!self || !self->m_pending) return;
    XLabel_setText_2(&self->m_status, hsfLoginFailureText());
    XWidget_setEnabled((XWidget*)&self->m_loginBtn, true);
}

/**
 * @brief 登录钮点击：收集表单发起连接。
 */
static void hsfLoginBtnSlot(XObject* receiver, XVarList* args)
{
    HsfLoginWindow* self = (HsfLoginWindow*)((char*)receiver -
                                             offsetof(HsfLoginWindow, m_loginBtn));
    const char* host;
    const char* user;
    const char* pass;
    (void)args;
    if (!self || self->m_pending) return;
    host = XLineEdit_text(&self->m_hostEdit);
    user = XLineEdit_text(&self->m_userEdit);
    pass = XLineEdit_text(&self->m_passEdit);
    /* [空口令补缺省 root 2026-11-11 对齐 Python 坑⑤] 占位符承诺「缺省
     * root」必须兑现：留空发空串 ⇒ 服务端 HMAC 比对必败报「口令错误」
     * （板端 6100 账户即 root/root，离线比对实证）。填了原样用。 */
    if (!pass[0]) pass = "root";
    if (!host[0]) {
        XLabel_setText_2(&self->m_status, "请输入服务器地址");
        return;
    }
    if (!user[0]) {
        XLabel_setText_2(&self->m_status, "请输入用户名");
        return;
    }
    /* 回调必须在 open **之后**注册：open 会重置订阅表（无头路径同款坑，
       2026-11-04 实锅——先注册被 memset 清掉，登录成功后窗口永远不跳）。 */
    if (!HsfLinkClient_open(host, (uint16_t)XSpinBox_value(&self->m_portSpin),
                            user, pass)) {
        XLabel_setText_2(&self->m_status, "连接发起失败（地址格式非法）");
        return;
    }
    HsfLinkClient_setReadyCallback(hsfLoginOnReady, self);
    HsfLinkClient_setFailCallback(hsfLoginOnFail, self);
    self->m_pending = true;
    XWidget_setEnabled((XWidget*)&self->m_loginBtn, false);
    XLabel_setText_2(&self->m_status, "正在连接服务器…");
}

/**
 * @brief 「记住密码」切换：勾上则连带勾「记住账号」。
 * @note  取消自身不连带（取消密码不影响账号记忆）；「无账号则密码无意义」
 *        由「记住账号」侧的取消联动保证。
 */
static void hsfLoginRememberPassSlot(XObject* receiver, XVarList* args)
{
    HsfLoginWindow* self = (HsfLoginWindow*)((char*)receiver -
                                             offsetof(HsfLoginWindow, m_rememberPass));
    (void)args;
    if (!self) return;
    if (XCheckBox_isChecked(&self->m_rememberPass))
        XCheckBox_setChecked(&self->m_rememberUser, true);
}

/**
 * @brief 「记住账号」切换：取消则连带取消「记住密码」。
 * @note  勾上不连带（只记账号不必记密码）。
 */
static void hsfLoginRememberUserSlot(XObject* receiver, XVarList* args)
{
    HsfLoginWindow* self = (HsfLoginWindow*)((char*)receiver -
                                             offsetof(HsfLoginWindow, m_rememberUser));
    (void)args;
    if (!self) return;
    if (!XCheckBox_isChecked(&self->m_rememberUser))
        XCheckBox_setChecked(&self->m_rememberPass, false);
}

/**
 * @brief 预设下拉切换：本机服务器一键回填（自定义不动作）。
 */
static void hsfLoginPresetSlot(XObject* receiver, XVarList* args)
{
    HsfLoginWindow* self = (HsfLoginWindow*)((char*)receiver -
                                             offsetof(HsfLoginWindow, m_preset));
    int idx;
    (void)args;
    if (!self) return;
    idx = XComboBox_currentIndex(&self->m_preset);
    if (idx == HSF_LOGIN_PRESET_LOCAL) {
        XLineEdit_setText(&self->m_hostEdit, "127.0.0.1");
        XSpinBox_setValue(&self->m_portSpin, (int)HSF_XLINK_DEFAULT_PORT);
    }
}

/**
 * @brief CloseEvent：视为取消登录（回调 success=false 并退出循环）。
 */
static void VHsfLoginWindow_closeEvent(XWidget* widget, XEvent* event)
{
    HsfLoginWindow* self = (HsfLoginWindow*)widget;
    XClass_Parent(XWidget, EXWidget_CloseEvent,
                  void (*)(XWidget*, XEvent*))(widget, event);
    if (self && !self->m_finished) {
        HsfLinkClient_close();      /* 在途连接一并撤销。 */
        hsfLoginFinish(self, false, "已取消");   /* 内含模态门摘除。 */
    }
    /* [切换账户不退出应用 2026-11-11] 只有「首次登录」才把整个应用带
     * 退出；切换账户场景（主窗已在）只收本窗，主窗保留。 */
    if (!self || self->m_quitOnClose)
        XGuiApplication_quit();
    if (event) XEvent_accept((XEvent*)event);
}

/* ==================== 自绘标题条（无边框窗的拖动/关闭） ==================== */

/** @brief 自绘条带当前生效高度（全局字体缩放折算落值；0 回落常量）。 */
static int hsfLoginBarH(const HsfLoginWindow* self)
{
    return (self && self->m_barH > 0) ? self->m_barH : HSF_LOGIN_BAR_H;
}

/**
 * @brief [×] 命中（窗口局部坐标）。
 * @details 与绘制几何严格同源：右上角 HSF_LOGIN_CLOSE_W 见方，条带内。
 */
static bool hsfLoginCloseHit(const HsfLoginWindow* self, int x, int y)
{
    if (!self) return false;
    if (y < 0 || y >= hsfLoginBarH(self)) return false;
    return x >= XWidget_width((const XWidget*)self) - HSF_LOGIN_CLOSE_W &&
           x < XWidget_width((const XWidget*)self);
}

/**
 * @brief 绘制：面板底/边框 + 顶部条带（标题 + [×]）。
 * @details 无边框窗没有 WM 装饰，标题条与关闭钮必须自绘（板端无 WM 时
 *          更是唯一出口）。条带同时是拖动把手——空白区按下即拖窗。
 */
static void VHsfLoginWindow_paintEvent(XWidget* self, XEvent* event)
{
    HsfLoginWindow* win = (HsfLoginWindow*)self;
    XImage* image;
    XPoint offset;
    XPainter painter;
    XRect rect;
    int w;
    int h;
    if (!self || !event || XEvent_type(event) != XEVENT_TYPE_PAINT) return;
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
    w = XWidget_width(self);
    h = XWidget_height(self);

    /* 条带：品牌蓝底 + 居中标题 + 右上 [×]（条高/标题字号随全局字体
     * 缩放折算落值，建窗时一次性；命中区 hsfLoginCloseHit 同源）。 */
    XRect_init(&rect, 0, 0, w, hsfLoginBarH(win));
    XPainter_fillRect(&painter, &rect, HSF_LOGIN_BAR_BG);
    {
        /* 条带标题字号跟随全局缩放（基准 16=默认渲染口径）。 */
        XFont barFont;
        XFont_init(&barFont);
        XFont_setPixelSize(&barFont,
                           win && win->m_barFontPx > 0
                               ? win->m_barFontPx
                               : (16 * hsfUi_globalFontPct() + 50) / 100);
        XPainter_setFont(&painter, &barFont);
        XClassDeinit(&barFont);
    }
    XPainter_setPen(&painter, 0xffffffffu);
    XRect_init(&rect, 0, 0, w - HSF_LOGIN_CLOSE_W, hsfLoginBarH(win));
    XPainter_drawTextRect(&painter, &rect,
                          XPAINTER_TEXT_ALIGN_CENTER | XPAINTER_TEXT_ALIGN_VCENTER,
                          "互嵌深层高速过滤机 - 登录", 0xffffffffu);
    /* [×] 钮（悬停/按住红底白叉）。 */
    if (win && (win->m_closeHot || win->m_closeDown)) {
        XRect_init(&rect, w - HSF_LOGIN_CLOSE_W, 0,
                   HSF_LOGIN_CLOSE_W, hsfLoginBarH(win));
        XPainter_fillRect(&painter, &rect, HSF_LOGIN_BAR_HOVER);
    }
    if (win) {
        int cx = w - HSF_LOGIN_CLOSE_W / 2;
        int cy = hsfLoginBarH(win) / 2;
        int i;
        XPainter_setPen(&painter, 0xffffffffu);
        for (i = -6; i <= 6; ++i) {
            XPainter_drawLine(&painter, cx + i, cy + i, cx + i + 1, cy + i + 1);
            XPainter_drawLine(&painter, cx + i, cy - i, cx + i + 1, cy - i - 1);
        }
    }

    /* 面板 1px 边框（无 WM 时窗口边界完全靠自绘）。 */
    XPainter_setPen(&painter, HSF_LOGIN_FRAME);
    XRect_init(&rect, 0, 0, w, h);
    XPainter_drawRect(&painter, &rect);

    XPainter_end(&painter);
    XPainter_deinit(&painter);
}

/**
 * @brief 鼠标按下：条带空白区=拖动武装；[×]=按住态。
 * @note  [×] 走「按下武装、释放命中触发」（Win10 caption 钮语义），
 *        中途移出即取消。条带外不消费，交子树（表单控件）。
 */
static void VHsfLoginWindow_mousePressEvent(XWidget* self, XEvent* event)
{
    HsfLoginWindow* win = (HsfLoginWindow*)self;
    XMouseEvent* mouse = (XMouseEvent*)event;
    XPoint pos;
    if (!self || !event || !mouse ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_PRESS) {
        XClass_Parent(XWidget, EXWidget_MousePressEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    pos = XMouseEvent_position(mouse);
    if (hsfLoginCloseHit(win, pos.x, pos.y)) {
        win->m_closeDown = true;
        XWidget_update(self);
        XEvent_accept(event);
        return;
    }
    if (pos.y >= 0 && pos.y < hsfLoginBarH(win) &&
        XMouseEvent_button(mouse) == XMouseButton_LeftButton) {
        /* 拖动武装：记按下时的全局指针位与窗口原点，MOVE 里按差值搬窗。
         * 抓取鼠标——指针移出窗口后 MOVE/RELEASE 仍投本窗（否则松手在
         * 窗外时抓取态残留）。 */
        XPoint g = XMouseEvent_globalPosition(mouse);
        win->m_dragArmed = true;
        win->m_dragOrigin = g;
        win->m_dragWinPos.x = XWidget_x(self);
        win->m_dragWinPos.y = XWidget_y(self);
        XWidget_grabMouse(self);
        XEvent_accept(event);
        return;
    }
    XClass_Parent(XWidget, EXWidget_MousePressEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/**
 * @brief 鼠标移动：拖动窗 / [×] 悬停跟踪。
 * @details 拖动按**全局**指针位移搬窗（局部坐标在窗口自身移动时会跟着
 *          变，用它算差值会自激漂移）。拖到窗口上限/屏边由平台钳位。
 */
static void VHsfLoginWindow_mouseMoveEvent(XWidget* self, XEvent* event)
{
    HsfLoginWindow* win = (HsfLoginWindow*)self;
    XMouseEvent* mouse = (XMouseEvent*)event;
    XPoint pos;
    if (!self || !event || !mouse ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_MOVE) {
        XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    pos = XMouseEvent_position(mouse);
    if (win->m_dragArmed &&
        (XMouseEvent_buttons(mouse) & XMouseButton_LeftButton) != 0) {
        XPoint g = XMouseEvent_globalPosition(mouse);
        XWidget_move(self,
                     win->m_dragWinPos.x + (g.x - win->m_dragOrigin.x),
                     win->m_dragWinPos.y + (g.y - win->m_dragOrigin.y));
        XEvent_accept(event);
        return;
    }
    if (win->m_dragArmed) {
        /* 中途丢按键：收口拖动与抓取。 */
        win->m_dragArmed = false;
        if (XWidget_mouseGrabber() == self) XWidget_releaseMouse(self);
    }
    {
        bool hot = hsfLoginCloseHit(win, pos.x, pos.y);
        if (hot != win->m_closeHot) {
            win->m_closeHot = hot;
            XWidget_update(self);
        }
    }
    XClass_Parent(XWidget, EXWidget_MouseMoveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/**
 * @brief 鼠标释放：拖动收口；[×] 命中即取消登录（同标题栏关闭）。
 */
static void VHsfLoginWindow_mouseReleaseEvent(XWidget* self, XEvent* event)
{
    HsfLoginWindow* win = (HsfLoginWindow*)self;
    XMouseEvent* mouse = (XMouseEvent*)event;
    bool wasDown;
    bool inside;
    XPoint pos;
    if (!self || !event || !mouse ||
        XEvent_type(event) != XEVENT_TYPE_MOUSE_BUTTON_RELEASE) {
        XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                      void (*)(XWidget*, XEvent*))(self, event);
        return;
    }
    pos = XMouseEvent_position(mouse);
    if (win->m_dragArmed) {
        win->m_dragArmed = false;
        if (XWidget_mouseGrabber() == self) XWidget_releaseMouse(self);
        XEvent_accept(event);
        return;
    }
    wasDown = win->m_closeDown;
    inside = hsfLoginCloseHit(win, pos.x, pos.y);
    win->m_closeDown = false;
    if (wasDown) {
        XWidget_update(self);
        XEvent_accept(event);
        if (inside && !win->m_finished) {
            /* 与标题栏关闭同口径：取消登录（切换账户场景只收本窗）。 */
            HsfLinkClient_close();
            hsfLoginFinish(win, false, "已取消");
            if (win->m_quitOnClose)
                XGuiApplication_quit();
        }
        return;
    }
    XClass_Parent(XWidget, EXWidget_MouseReleaseEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/**
 * @brief 指针离开：[×] 悬停态归零（无 WM 时无自动重绘）。
 */
static void VHsfLoginWindow_leaveEvent(XWidget* self, XEvent* event)
{
    HsfLoginWindow* win = (HsfLoginWindow*)self;
    if (win && win->m_closeHot) {
        win->m_closeHot = false;
        XWidget_update(self);
    }
    XClass_Parent(XWidget, EXWidget_LeaveEvent,
                  void (*)(XWidget*, XEvent*))(self, event);
}

/**
 * @brief 离屏截图拍：后备图像出 PNG 后退出（CI 验收用）。
 */
static void VHsfLoginWindow_timerEvent(XObject* obj, XTimerEvent* event)
{
    HsfLoginWindow* self = (HsfLoginWindow*)obj;
    XTimerId id = XTimerEvent_timerId(event);
    XEvent_accept((XEvent*)event);
    if (!self || id != self->m_shotTimer || id == XTIMER_INVALID_ID) return;
    XObject_killTimer(obj, self->m_shotTimer);
    self->m_shotTimer = XTIMER_INVALID_ID;
    if (self->m_shotPath) {
        XImage* image = XWidget_paintImage(&self->m_base);
        if (image) {
            XPrintf("HsfClient: 保存登录窗截图到 %s\n", self->m_shotPath);
            if (!XImage_save_2(image, self->m_shotPath, "PNG", 95))
                XPrintf("HsfClient: 登录窗截图保存失败\n");
        }
    }
    XGuiApplication_quit();
}

/* ==================== 生命周期 ==================== */

/** @brief 析构：摘焦点跟随泵。
 *  @details 泵注册在事件调度器上、**借用**本窗指针——不摘则窗口销毁后
 *           泵仍被调用 → UAF（真机崩溃口径：悬挂回调读已释放对象）。
 *           摘泵须在父类 deinit 之前（父类会释放子控件链）。 */
static void VHsfLoginWindow_deinit(HsfLoginWindow* self)
{
    if (!self) return;
    if (self->m_focusPump) {
        XAbstractEventDispatcher_removePollCallback(self->m_focusPump);
        self->m_focusPump = 0;
    }
    self->m_lastFocus = NULL;
    XClass_Deinit_Parent(XWidget, (XWidget*)self);
}

/** @brief 登录窗类虚表初始化。 */
static XVtable* HsfLoginWindow_class_init(void)
{
    XVTABLE_INIT_DEFAULT(HsfLoginWindow)
    XVTABLE_INHERIT_XCLASS(XWidget);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VHsfLoginWindow_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_CloseEvent, VHsfLoginWindow_closeEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_PaintEvent,
                             VHsfLoginWindow_paintEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MousePressEvent,
                             VHsfLoginWindow_mousePressEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseMoveEvent,
                             VHsfLoginWindow_mouseMoveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_MouseReleaseEvent,
                             VHsfLoginWindow_mouseReleaseEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXWidget_LeaveEvent,
                             VHsfLoginWindow_leaveEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VHsfLoginWindow_deinit);
    XCLASS_SHOW_SIZE_DEFAULT(HsfLoginWindow);
    return XVTABLE_DEFAULT;
}

/* ==================== 表单装配 ==================== */

/**
 * @brief 建一行「标签 + 编辑框」。
 */
static void hsfLoginAddField(XVBoxLayout* layout, XLabel* label,
                             const char* text, XLineEdit* edit, XWidget* parent)
{
    XLabel_init(label, parent, 0);
    XLabel_setText_2(label, text);
    XWidget_show((XWidget*)label);
    XBoxLayout_addWidget(layout, (XWidget*)label);

    XLineEdit_init(edit, parent, 0);
    XWidget_setFixedHeight((XWidget*)edit, 36);
    XWidget_show((XWidget*)edit);
    XBoxLayout_addWidget(layout, (XWidget*)edit);
}

/* ==================== 公开 API ==================== */

/**
 * @brief 登录窗按全局字体缩放应用基准字号与定高（建窗时一次性）。
 * @details 登录窗在主窗之前创建、设置页改动时已销毁 ⇒ 无运行期重放，
 *          只在建窗时按当前全局 pct 折算一次（重启/重开窗即新值）。
 *          基准 = 源码常量（控件文本 16=默认渲染口径、定高 36/28/44），
 *          全局 100% 时逐位等值于原观感；从不读回当前字号当新基准
 *          （幂等锚点与其余模块一致）。
 */
static void hsfLoginApplyScaleFonts(HsfLoginWindow* self)
{
    const int pct = hsfUi_globalFontPct();
    const int fpx = (HSF_LOGIN_FONT_PX * pct + 50) / 100;
    XWidget* ws[8];
    int i;
    if (!self || pct <= 0) return;
    self->m_barH = (HSF_LOGIN_BAR_H * pct + 50) / 100;
    self->m_barFontPx = fpx;
    XLabel_setTextPixelSize(&self->m_title, fpx);
    XLabel_setTextPixelSize(&self->m_hostLabel, fpx);
    XLabel_setTextPixelSize(&self->m_portLabel, fpx);
    XLabel_setTextPixelSize(&self->m_userLabel, fpx);
    XLabel_setTextPixelSize(&self->m_passLabel, fpx);
    XLabel_setTextPixelSize(&self->m_status, fpx);
    ws[0] = (XWidget*)&self->m_preset;
    ws[1] = (XWidget*)&self->m_hostEdit;
    ws[2] = (XWidget*)&self->m_portSpin;
    ws[3] = (XWidget*)&self->m_userEdit;
    ws[4] = (XWidget*)&self->m_passEdit;
    ws[5] = (XWidget*)&self->m_rememberUser;
    ws[6] = (XWidget*)&self->m_rememberPass;
    ws[7] = (XWidget*)&self->m_loginBtn;
    for (i = 0; i < 8; ++i) {
        XFont f = XWidget_font(ws[i]);
        XFont_setPixelSize(&f, fpx);
        XWidget_setFont(ws[i], &f);
        XClassDeinit(&f);
    }
    /* 定高随字号（输入/下拉 36、勾选 28、登录钮 44；optRow 30 已在
     * 建页处折算）。 */
    XWidget_setFixedHeight((XWidget*)&self->m_preset, (36 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_hostEdit, (36 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_portSpin, (36 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_userEdit, (36 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_passEdit, (36 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_rememberUser,
                           (28 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_rememberPass,
                           (28 * pct + 50) / 100);
    XWidget_setFixedHeight((XWidget*)&self->m_loginBtn, (44 * pct + 50) / 100);
    /* [勾选框度量重取 2026-11-11] 字号放大后勾选框的 sizeHint（文字宽随
     * 字体变）要重算，否则布局仍按装配期的旧提示排布。勾选框已改竖排
     * 各占一行（宽度铺满表单），不会横向挤压；这里只失效布局提示缓存，
     * 让宽度按新字号重取（尺寸一律交布局，不写死像素）。 */
    if (self->m_optLayout)
        XLayout_invalidate(self->m_optLayout);
    XLayout_invalidate((XLayout*)&self->m_layout);
    XWidget_updateGeometry((XWidget*)&self->m_rememberUser);
    XWidget_updateGeometry((XWidget*)&self->m_rememberPass);
}

/**
 * @brief 登录窗高度按**表单内容**定（不再固定 560）。
 * @details [2026-11-11 实锅] 控件高按全局字号缩放放大（150% ⇒ 输入框
 *          54 / 登录钮 66），固定 560 的窗口装不下 ⇒ 底部「记住密码 +
 *          登录钮 + 状态行」被裁 ⇒ 用户点不到登录钮（现场截图）。
 *          口径对齐 XInputDialog 的 xid_applyExecSize：取表单布局的
 *          totalSizeHint（内容高）+ 根布局边距（标题条留白），下限取
 *          HSF_LOGIN_H（100% 缩放下与旧行为逐位一致），上限钳到屏可用
 *          高（超出部分由既有滚动壳滚）。宽仍固定 420。
 */
static void hsfLoginFitHeightToContent(HsfLoginWindow* self)
{
    XSize formHint;
    int needH;
    int screenH = 0;
    if (!self) return;
    /* 表单布局在滚动壳的视口上：其提示高＝内容高。 */
    formHint = XLayout_totalSizeHint((const XLayout*)&self->m_layout);
    needH = formHint.height > 0 ? formHint.height : 0;
    /* 根布局的上下边距（标题条留白 + 底部呼吸位）也要占窗高。 */
    needH += HSF_LOGIN_BAR_H + 16 + 20;
    if (needH < HSF_LOGIN_H) needH = HSF_LOGIN_H;
    /* 上限：屏可用高（内容再高也由滚动壳兜底）。 */
    {
        XScreen* screen = XGuiApplication_primaryScreen();
        if (screen) {
            XRect g = XScreen_availableGeometry(screen);
            if (g.width <= 0 || g.height <= 0)
                g = XScreen_geometry(screen);
            if (g.height > 0) screenH = g.height;
        }
    }
    if (screenH > 0 && needH > screenH) needH = screenH;
    XWidget_resize((XWidget*)&self->m_base, HSF_LOGIN_W, needH);
}

HsfLoginWindow* HsfLoginWindow_create(HsfLoginDoneFn onDone, void* userData)
{
    return HsfLoginWindow_createFor(NULL, onDone, userData);
}

/* ==================== 内部辅助（焦点跟随） ==================== */

/** @brief 焦点跟随泵：焦点控件变化即滚入视口（手机窄屏必需）。
 *  @details 桌面内容装得下 → ensureWidgetVisible 无滚动效果，泵只做一次
 *           指针比较（每轮一次，代价可忽略）。 */
static bool hsfLoginFocusPump(void* userData)
{
    HsfLoginWindow* self = (HsfLoginWindow*)userData;
    XWidget* focus;
    if (!self) return false;
    focus = XWidget_appFocusWidget();
    if (!focus || focus == self->m_lastFocus) return true;
    self->m_lastFocus = focus;
    /* 只滚本窗内的焦点控件（别的窗的焦点不归本窗管）。 */
    if (XWidget_isAncestorOf(self->m_form, focus))
        XScrollArea_ensureWidgetVisible(&self->m_scroll, focus, 8, 8);
    return true;
}

HsfLoginWindow* HsfLoginWindow_createFor(XWidget* owner,
                                         HsfLoginDoneFn onDone,
                                         void* userData)
{
    HsfLoginWindow* self;

    self = (HsfLoginWindow*)XMemory_malloc(sizeof(HsfLoginWindow),
                                           XCLASS_DEFAULT_MEMORY_TYPE);
    if (!self) return NULL;
    XMemset(self, 0, sizeof(*self));
    /* [无边框 + 父链] 以 owner 为父：①XWidget_init 因带 Window 位仍把
     * 本窗判为顶层（独立后备存储/原生窗）；②建窗时父链登记的 transient
     * owner 让原生窗恒在 owner 之上（XWidget_createWindow 内的 owner
     * 链路）；③首显走 xwidget_adjustPositionOnFirstShow 的「父窗口客户区
     * 居中」分支（--login-shot 无父时回落到主屏居中）。
     * FramelessWindowHint：三种形态（框架 CSD / WM 系统条 / 无 WM 板端）
     * 观感一致，不会被父窗原生装饰二次收边。
     * @note 类型位必须显式带 Window：XWidget_init 只在**无父**时自动补
     *       Window 位；带父时仅 Window/Popup 位能让控件成为顶层，单写
     *       FramelessWindowHint 会退化成父窗里的普通子控件（布局子件、
     *       无独立后备存储）。 */
    XWidget_init(&self->m_base, owner,
                 (XWidgetFlags)(XWindowType_Window |
                                XWindowType_FramelessWindowHint));
    Set_Class_Memory(self, XCLASS_DEFAULT_MEMORY_TYPE);
    Set_Class_IsHeap(self, true);
    XClassGetVtable(&self->m_base) = HsfLoginWindow_class_init();
    self->m_done = onDone;
    self->m_doneUser = userData;
    self->m_shotTimer = XTIMER_INVALID_ID;
    /* [缺省按 owner 定 2026-11-12 用户口径「登录窗是登录窗」] 有主窗
     *（owner≠NULL：首启主窗先显 / 切换账户）⇒ ×/取消只收登录窗、主窗
     * 保留（状态栏右下角账户钮可重开登录窗重试；对齐 Python「退出登录
     * ≠ 退出进程」口径）。无 owner（--login-shot 独立截图窗）⇒ 关闭即
     * 退出应用——没有第二个窗口，不退就是无窗僵尸进程。切换账户路径的
     * setQuitOnClose(false) 与本缺省同口径（显式留作意图声明）。 */
    self->m_quitOnClose = (owner == NULL);

    /* [手机竖屏 2026-11-09] 登录窗尺寸：安卓按**屏尺寸**铺开，桌面维持
     * 固定 420x560（行为零变化）。
     *   安卓为什么不能沿用固定尺寸：手机竖屏逻辑宽约 400（dpr 3），固定
     *   宽 420 直接溢出屏宽；且虚拟键盘停靠在窗口底部、把客户区压矮，
     *   固定高 560 的窗口里「密码框 + 登录钮」落在可视区之外——用户
     *   点不到登录钮。铺开后由滚动壳兜底（内容装不下时可滚）。
     *   离屏截图（--login-shot）走固定尺寸（armShot 里另设几何）。 */
    {
        int winW = HSF_LOGIN_W;
        int winH = HSF_LOGIN_H;
#if defined(__ANDROID__)
        XScreen* screen = XGuiApplication_primaryScreen();
        if (screen) {
            XRect g = XScreen_availableGeometry(screen);
            if (g.width <= 0 || g.height <= 0)
                g = XScreen_geometry(screen);
            if (g.width > 0 && g.height > 0) {
                winW = g.width;
                winH = g.height;
            }
        }
#endif
        XWidget_resize(&self->m_base, winW, winH);
    }
    /* [产品名 2026-11-19 改名] 与主窗/标题栏同源（互嵌深层高速过滤机）。 */
    XWidget_setWindowTitle_2(&self->m_base, "互嵌深层高速过滤机 - 登录");

    /* [滚动壳 2026-11-09] 窗口根布局只放滚动壳，表单内容挂滚动壳的
     * 内容视口上。缘由：框架的虚拟键盘在**宿主顶层窗口底部**停靠
     * （XVirtualKeyboard 的宿主分支③——键盘是宿主窗口的子控件浮层），
     * 键盘弹起会把宿主客户区压矮；安卓手机竖屏（逻辑宽约 400、键盘
     * 占下半屏）下固定 420x560 的登录窗装不下「密码框 + 登录钮」，
     * 尾部被裁掉 → 登录不可用。有滚动壳则内容装不下时可滚。
     * 桌面内容装得下，滚动壳不出现滚动条，形态零变化。 */
    XBoxLayout_init((XBoxLayout*)&self->m_rootLayout,
                    XBoxLayoutDirection_TopToBottom);
    /* 顶边距让位自绘标题条（无边框窗的条带画在客户区内，见
     * VHsfLoginWindow_paintEvent）；其余三边留表单呼吸位。 */
    XLayout_setContentsMargins((XLayout*)&self->m_rootLayout,
                               28, HSF_LOGIN_BAR_H + 16, 28, 20);
    XLayout_setSpacing((XLayout*)&self->m_rootLayout, 0);
    XWidget_setLayout(&self->m_base, (XLayout*)&self->m_rootLayout);

    XScrollArea_init(&self->m_scroll, (XWidget*)&self->m_base, 0);
    XWidget_setSizePolicy((XWidget*)&self->m_scroll,
                          XWidgetSizePolicy_Expanding,
                          XWidgetSizePolicy_Expanding);
    XScrollArea_setWidgetResizable(&self->m_scroll, true);
    XBoxLayout_addWidget(&self->m_rootLayout, (XWidget*)&self->m_scroll.m_base);
    /* [2026-12-08 滚动壳正名] 内容宿主改走 setWidget 正统路径：此前
       布局直接建在视口上——XScrollArea 的滚动范围/滚轮/ensureVisible
       全部挂在 m_widget 上（xsa_updateWidgetGeometry 开头
       `if (!m_widget) return`）⇒ 视口布局壳不产生滚动条，滚动壳从未
       生效（登录表单恰好放得下才没暴露）。setWidget 后内容高于视口
       即出滚动条，widgetResizable 继续负责「视口 ≥ 内容时拉伸」。 */
    self->m_form = XWidget_create((XWidget*)&self->m_scroll.m_base, 0);
    if (self->m_form) {
        XWidget_setBackgroundRole(self->m_form,
                                  XPaletteColorRole_Base);
        XWidget_setAutoFillBackground(self->m_form, true);
        XScrollArea_setWidget(&self->m_scroll, self->m_form);
    }

    XBoxLayout_init((XBoxLayout*)&self->m_layout, XBoxLayoutDirection_TopToBottom);
    XLayout_setContentsMargins((XLayout*)&self->m_layout, 0, 0, 0, 0);
    XLayout_setSpacing((XLayout*)&self->m_layout, 8);
    XWidget_setLayout(self->m_form, (XLayout*)&self->m_layout);

    /* 标题。 */
    XLabel_init(&self->m_title, self->m_form, 0);
    XLabel_setText_2(&self->m_title, "高速过滤器客户端登录");
    XLabel_setAlignment(&self->m_title, XAlignment_HCenter);
    XWidget_show((XWidget*)&self->m_title);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_title);

    /* 服务器地址（预设下拉 + 编辑框 + 端口）。 */
    XLabel_init(&self->m_hostLabel, self->m_form, 0);
    XLabel_setText_2(&self->m_hostLabel, "服务器地址");
    XWidget_show((XWidget*)&self->m_hostLabel);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_hostLabel);

    XComboBox_init(&self->m_preset, self->m_form, 0);
    XComboBox_addItem_2(&self->m_preset, "本机服务器 (127.0.0.1:6100)");
    XComboBox_addItem_2(&self->m_preset, "自定义地址");
    XComboBox_setCurrentIndex(&self->m_preset, HSF_LOGIN_PRESET_LOCAL);
    XWidget_setFixedHeight((XWidget*)&self->m_preset, 36);
    XObject_connect_2((XObject*)&self->m_preset,
                      XSignal(XComboBox_activated_signal), hsfLoginPresetSlot);
    XWidget_show((XWidget*)&self->m_preset);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_preset);

    XLineEdit_init(&self->m_hostEdit, self->m_form, 0);
    XLineEdit_setPlaceholderText(&self->m_hostEdit, "服务器 IP，如 127.0.0.1");
    XWidget_setFixedHeight((XWidget*)&self->m_hostEdit, 36);
    XWidget_show((XWidget*)&self->m_hostEdit);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_hostEdit);

    XLabel_init(&self->m_portLabel, self->m_form, 0);
    XLabel_setText_2(&self->m_portLabel, "端口");
    XWidget_show((XWidget*)&self->m_portLabel);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_portLabel);

    XSpinBox_init(&self->m_portSpin, self->m_form, 0);
    XSpinBox_setRange(&self->m_portSpin, 1, 65535);
    XSpinBox_setValue(&self->m_portSpin, (int)HSF_XLINK_DEFAULT_PORT);
    XWidget_setFixedHeight((XWidget*)&self->m_portSpin, 36);
    XWidget_show((XWidget*)&self->m_portSpin);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_portSpin);

    /* 凭据。 */
    hsfLoginAddField(&self->m_layout, &self->m_userLabel, "用户名",
                     &self->m_userEdit, self->m_form);
    XLineEdit_setPlaceholderText(&self->m_userEdit, "admin / root");
    hsfLoginAddField(&self->m_layout, &self->m_passLabel, "密码",
                     &self->m_passEdit, self->m_form);
    XLineEdit_setEchoMode(&self->m_passEdit, (int)XLineEditEchoMode_Password);
    /* [占位=必须兑现 2026-11-11 对齐 Python 坑⑤] 占位提示「缺省 root」，
     * 登录时留空就补 root——占位说了不发=骗人（Python 端同款实锅：留空
     * 发空串 ⇒ HMAC 必败报「口令错误」，账户明明是 root/root）。 */
    XLineEdit_setPlaceholderText(&self->m_passEdit, "口令（缺省 root）");

    /* 两个勾选框（QQ 口径联动）：记住账号 / 记住密码。
     *  [竖排而非横排 2026-11-11 实锅] 原来两枚**横排**在一行里：字号放大
     *  （150%）后两枚各需 96(文字)+13(indicator)+6(间距)=115px，加间距
     *  超出一行可用宽 ⇒ 布局把两枚都压到 100 ⇒ 文字溢出压到邻框的
     *  indicator 上（现场截图：「记住账号」被方块压住、看着像乱码）。
     *  改成**竖排各占一行**（宽度铺满表单，与 Python 端「记住…」独占一行
     *  同款布局）⇒ 永无横向挤压。 */
    {
        XWidget* optRow = XWidget_create(self->m_form, 0);
        XBoxLayout* optBox;
        if (optRow) {
            /* 容器高随全局字体缩放（两行 28 高勾选框 + 余量的基准）。 */
            XWidget_setFixedHeight(optRow,
                                   (60 * hsfUi_globalFontPct() + 50) / 100);
            /* [create 已含 init + setLayout(parent)] 不能再调
             * XBoxLayout_init（会重置结构体、丢掉 parent 绑定）。 */
            optBox = XBoxLayout_create(XBoxLayoutDirection_TopToBottom,
                                       optRow);
            if (optBox) {
                XLayout_setContentsMargins((XLayout*)optBox, 0, 0, 0, 0);
                XLayout_setSpacing((XLayout*)optBox, 0);
                XCheckBox_init(&self->m_rememberUser, optRow, 0);
                XCheckBox_setText_2(&self->m_rememberUser, "记住账号");
                XWidget_setFixedHeight((XWidget*)&self->m_rememberUser, 28);
                XObject_connect((XObject*)&self->m_rememberUser,
                                  XSignal(XAbstractButton_toggled_signal),
                                  (XObject*)&self->m_rememberUser,
                                  hsfLoginRememberUserSlot,
                                  XConnectionType_Direct);
                XWidget_show((XWidget*)&self->m_rememberUser);
                XBoxLayout_addWidget((XBoxLayout*)optBox,
                                     (XWidget*)&self->m_rememberUser);
                XCheckBox_init(&self->m_rememberPass, optRow, 0);
                XCheckBox_setText_2(&self->m_rememberPass, "记住密码");
                XWidget_setFixedHeight((XWidget*)&self->m_rememberPass, 28);
                XObject_connect((XObject*)&self->m_rememberPass,
                                  XSignal(XAbstractButton_toggled_signal),
                                  (XObject*)&self->m_rememberPass,
                                  hsfLoginRememberPassSlot,
                                  XConnectionType_Direct);
                XWidget_show((XWidget*)&self->m_rememberPass);
                XBoxLayout_addWidget((XBoxLayout*)optBox,
                                     (XWidget*)&self->m_rememberPass);
                /* 记住勾选行布局（缩放后需失效重测宽度，见 hsfLoginApplyScaleFonts）。 */
                self->m_optLayout = (XLayout*)optBox;
            }
            XWidget_show(optRow);
            XBoxLayout_addWidget(&self->m_layout, optRow);
        }
    }

    /* 登录钮。 */
    XPushButton_init(&self->m_loginBtn, self->m_form, 0);
    XPushButton_setText_2(&self->m_loginBtn, "登 录");
    XWidget_setFixedHeight((XWidget*)&self->m_loginBtn, 44);
    XObject_connect((XObject*)&self->m_loginBtn,
                      XSignal(XAbstractButton_clicked_signal),
                      (XObject*)&self->m_loginBtn, hsfLoginBtnSlot,
                      XConnectionType_Direct);
    XWidget_show((XWidget*)&self->m_loginBtn);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_loginBtn);

    /* 状态行。 */
    XLabel_init(&self->m_status, self->m_form, 0);
    XLabel_setAlignment(&self->m_status, XAlignment_HCenter);
    XLabel_setText_2(&self->m_status, "");
    XWidget_show((XWidget*)&self->m_status);
    XBoxLayout_addWidget(&self->m_layout, (XWidget*)&self->m_status);

    /* 上次连接参数回填（密码不记忆）。 */
    {
        char hostBuf[64];
        char userBuf[64];
        int lastPort = HsfSettingsStore_isOpen()
                           ? HsfSettingsStore_getInt("server/lastPort",
                                                     (int)HSF_XLINK_DEFAULT_PORT)
                           : (int)HSF_XLINK_DEFAULT_PORT;
        char passHexBuf[160];
        char passBuf[80];
        hsfLoginRecall("server/lastHost", hostBuf, sizeof(hostBuf));
        hsfLoginRecall("server/lastUser", userBuf, sizeof(userBuf));
        hsfLoginRecall("login/passHex", passHexBuf, sizeof(passHexBuf));
        if (hostBuf[0]) {
            XLineEdit_setText(&self->m_hostEdit, hostBuf);
            XSpinBox_setValue(&self->m_portSpin, lastPort);
            XComboBox_setCurrentIndex(&self->m_preset, HSF_LOGIN_PRESET_CUSTOM);
        } else if (XComboBox_currentIndex(&self->m_preset) ==
                   HSF_LOGIN_PRESET_LOCAL) {
            /* [首屏预设兑现 2026-11-12] 构造期 setCurrentIndex（:1013）不发
             * activated ⇒ 预设槽不跑，下拉明明显示「本机服务器」、IP 框却
             * 空着占位——「选了不兑现」的变体（用户还得手输 IP/端口）。
             * 无更近记忆地址且预设停在本机档时，按预设回填一次（与用户
             * 手点「本机服务器」同效）。 */
            XLineEdit_setText(&self->m_hostEdit, "127.0.0.1");
            XSpinBox_setValue(&self->m_portSpin, (int)HSF_XLINK_DEFAULT_PORT);
        }
        if (userBuf[0])
            XLineEdit_setText(&self->m_userEdit, userBuf);
        if (HsfSettingsStore_getInt("login/rememberUser", 1) == 1 && userBuf[0])
            XCheckBox_setChecked(&self->m_rememberUser, true);
        if (HsfSettingsStore_getInt("login/rememberPass", 0) == 1 &&
            passHexBuf[0] && userBuf[0] &&
            hsfLoginDeobfuscate(userBuf, passHexBuf, passBuf, sizeof(passBuf))) {
            XLineEdit_setText(&self->m_passEdit, passBuf);
            XCheckBox_setChecked(&self->m_rememberPass, true);
            XCheckBox_setChecked(&self->m_rememberUser, true);   /* 联动归一。 */
        }
    }

    /* 皮肤接入（统一管理）：样式表由 HsfTheme_install 全局生效，主题换肤
     * 走 XApplication_setStyleSheet_2（应用级，全部顶层窗随皮肤重绘）。
     * 主窗与登录窗同源——登录窗在主窗**之后**创建，因此拿到的是用户
     * 已选皮肤（此前登录窗先建，恒停在默认浅色）。字体经
     * HsfTheme_applyDefaultFont 逐控件装配，不在此另造 chrome。 */
    HsfTheme_applyDefaultFont(&self->m_base);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_title);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_hostLabel);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_preset);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_hostEdit);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_portLabel);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_portSpin);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_userLabel);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_userEdit);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_passLabel);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_passEdit);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_rememberUser);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_rememberPass);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_loginBtn);
    HsfTheme_applyDefaultFont((XWidget*)&self->m_status);

    /* 全局字体缩放折算（建窗一次性；全局 100% 时逐位等值零变化）。 */
    hsfLoginApplyScaleFonts(self);

    /* [内容驱动高度 2026-11-11] 窗口高不再固定 560：控件高按全局缩放
     * 放大（150% ⇒ 输入框 54 / 登录钮 66），固定高装不下 ⇒ 底部「记住
     * 密码 + 登录钮 + 状态行」被裁 ⇒ 用户点不到登录钮（现场截图）。
     * 改成按**表单布局的内容提示**定高（对齐 XInputDialog 的
     * xid_applyExecSize 范式：XLayout_totalSizeHint + 下限兜底），
     * 上限钳到屏可用高（超出部分由滚动壳滚）。宽仍固定 420。 */
    /* [反证临时] */ hsfLoginFitHeightToContent(self);

    XWidget_show(&self->m_base);    /* 顶层窗口最后显示。 */

    /* 模态门：显示后登记（对标 XDialog::exec 的显示即模态化），挡住
     * owner 主窗的输入——未登录不操作主窗。owner==NULL（离屏截图）时
     * 不登记，避免把整个应用锁死在无主窗的会话里。 */
    if (owner) {
        XWidget_setApplicationModalWidget(&self->m_base);
        self->m_modalGate = true;
    }

    /* [焦点跟随泵 2026-11-09] 焦点控件滚入可视区：手机竖屏下键盘停靠在
     * 窗口底部、把客户区压矮，焦点框（密码框常在折线以下）可能被裁在
     * 视口外——用户看不到自己正在输入什么。泵每轮比对应用焦点控件，
     * 变化即把该控件滚进视口（XScrollArea_ensureWidgetVisible）。
     * 桌面内容装得下，滚动壳不滚，泵空转（只做一次指针比较）。 */
    self->m_focusPump = XAbstractEventDispatcher_addPollCallback(
        hsfLoginFocusPump, self);
    return self;
}

void HsfLoginWindow_armShot(HsfLoginWindow* self, const char* path,
                            int w, int h)
{
    if (!self || !path || !path[0]) return;
    self->m_shotPath = path;
    XWidget_setGeometry(&self->m_base, -3000, -3000,
                        w > 0 ? w : HSF_LOGIN_W, h > 0 ? h : HSF_LOGIN_H);
    self->m_shotTimer = XObject_startTimer((XObject*)self, 900u,
                                              XTimerType_CoarseTimer);
    if (self->m_shotTimer == XTIMER_INVALID_ID)
        XPrintf("HsfClient: 登录窗截图定时器创建失败\n");
}

/**
 * @brief 设置「关闭本窗是否退出整个应用」。
 * @param self  登录窗。
 * @param quit  true=关闭时退出应用（首次登录缺省）；false=只关本窗
 *              （切换账户：主窗保留，用户可继续用未登录主窗或再登录）。
 * @note  对齐 Python「退出登录 ≠ 退出进程」的失败分支口径。
 */
void HsfLoginWindow_setQuitOnClose(HsfLoginWindow* self, bool quit)
{
    if (!self) return;
    self->m_quitOnClose = quit;
}

bool HsfLogin_startHeadless(const char* spec, HsfLoginDoneFn onDone, void* userData)
{
    char buf[256];
    char* pass = NULL;
    char* host = NULL;
    char* portSep = NULL;
    uint16_t port = (uint16_t)HSF_XLINK_DEFAULT_PORT;
    bool ok;

    if (!spec || !spec[0] || !onDone) return false;
    snprintf(buf, sizeof(buf), "%s", spec);
    pass = strchr(buf, ':');
    host = strchr(buf, '@');
    if (!pass || !host || pass > host) return false;
    *pass = '\0';
    *host = '\0';
    /* host+1 = "host:port"，按最后一个 ':' 拆端口（无冒号取缺省）。 */
    portSep = strrchr(host + 1, ':');
    if (portSep) {
        int p;
        *portSep = '\0';
        p = atoi(portSep + 1);
        if (p <= 0 || p > 65535) return false;
        port = (uint16_t)p;
    }
    if (!((host + 1)[0])) return false;
    /* spec 解析完成后 buf=user，pass+1=password，host+1=host。
     * @note 回调必须在 open **之后**注册：open 会重置订阅表。 */
    ok = HsfLinkClient_open(host + 1, port, buf, pass + 1);
    if (!ok) return false;
    g_headlessDone = onDone;
    g_headlessUser = userData;
    g_headlessPending = true;
    HsfLinkClient_setFailCallback(hsfHeadlessOnFailProxy, NULL);
    HsfLinkClient_setReadyCallback(hsfHeadlessOnReadyProxy, NULL);
    return true;
}
