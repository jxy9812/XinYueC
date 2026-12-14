/******************************************************************************
 * @file       xgui_demo_page_remote_client.c
 * @brief      XGuiWindowDemo「远程客户端」设置页（XGuiClient 远程连接的
 *             UI 主控页, 与远程服务器页对偶）。
 * @details    契约见 xgui_demo_pages.h（demo_page_remote_client_build /
 *             demo_page_remote_client_autotest）与
 *             xgui_demo_page_remote_client.h（CLI 预置/autostart/shutdown）。
 *
 *             页面内容（2026-10-03 RS-d 结构性改造: 左视图/右控制列——
 *             镜像视图进页面容器布局, 本地控件全部可达; 旧版全页镜像
 *             盖死设置控件的缺陷见 build/xgui-remote-live/run_pairs.sh
 *             RS-d 阻塞记录。2026-10-17 布局容器化: 页内手写坐标排布
 *             全部删除, 几何改由页根盒式布局协商; 2026-10-25 adapt 增
 *             竖屏单列档: 页根宽 <RC_STACK_MAX_W 时翻垂直单列并抬触控
 *             目标到 40 逻辑像素, 见 adapt 段注记。2026-10-31 分栏改
 *             框架分割条: 视图区/控制列两页挂 XSplitter, 自造
 *             DemoSplitter 退役（拖拽/双击收展/方向光标/贴缘命中/
 *             折叠迟滞全框架接管））：
 *              - 视图区（框架分割条页 0, 伸缩占满余宽, 普通容器控件）:
 *                XGuiClient 1:1 镜像视图宿主。FB_META 后客户端
 *                setFixedSize(远端尺寸)（冻结语义保留, 布局按最值约束
 *                放行溢出）, 超出宿主的部分经绘制裁剪
 *                （XWidget_paintTree 祖先矩形交集）与命中隔离
 *                （XWidget_childAt 矩形链）收窄到宿主矩形——不覆盖任何
 *                本地控件; 断开后把视图复位为宿主尺寸, 占位文本
 *                （「未连接远端服务器」）在视图区可见;
 *              - 控制列（框架分割条页 1, 垂直盒布局贴右; 列宽由分割
 *                条拖拽/记忆, 收起=框架折叠位零宽+把手贴右缘）: IP/
 *                端口/连接/断开/档位/TLS/认证/口令/「模拟触摸」/实时
 *                统计, 全部本地可达;
 *                口令经 XGuiClient_setAccessPassword/clearAccessPassword
 *                接入连接流程（2026-10-04 访问口令: 空输入=显式清除,
 *                连接自动适配服务端挑战要求, 要求认证而无口令快速失败）;
 *              - 悬浮会话工具条（XRemoteSessionBar, 页根子控件吸附视图
 *                区顶部居中）: 连接期浮现, 断开即隐藏——「连上后怎么
 *                退出」的 UI 入口（断开不杀进程不退出应用）; 展开态
 *                带「键盘」钮（屏幕键盘显式弹收唯一入口）;
 *              - 「键盘」接管（RC 页全权接管, 2026-10-03）: build 末尾
 *                关断应用虚拟键盘单例 autoPopup——RC 页触摸点击不再
 *                自动弹屏幕键盘, 显式弹收收归悬浮条「键盘」钮;
 *              - 「模拟触摸」按钮：程序化发一轮 INPUT_TOUCH 按下-移动-
 *                抬起序列经协议转发远端（XGuiClient_sendTouchFrame 直发,
 *                覆盖触摸路径; 目标点=服务器页 RemotePing 按钮中心
 *                （页内 (102,215) → 顶层 (114,323)）——2026-10-03 由
 *                「远端画面中心」重定靶: 中心处无可响应控件, 联调矩阵
 *                需要触摸回显可断言（RemotePing 计数 +1）。
 *
 *             生效时机（显式）：
 *              - 档位 = 连接中经 requestProfileId PROFILE_SET 协商
 *                （结果以远端 FB_META 或会话维持原档为准）；未连接仅
 *                更新界面值, 下次连接握手后按需请求；
 *              - IP/端口/TLS/认证/口令 = 连接期配置：改动即下次「连接」
 *                按下时定版（连接中改动不热切, 状态行提示需断开重连）。
 *
 *             生命周期：XGuiClient 父挂 build 传入的主窗口顶层（对象树
 *             级联析构兜底）；退出经 demo_page_remote_client_shutdown()
 *             断链 + deleteLater（XObject 析构清挂起 deferred-delete,
 *             两序皆安全）。
 *
 *             autotest 口径：全程非阻塞（直呼槽/真实信号路径）, 不做
 *             真实网络连接演练（服务器页 autotest 的端口 0 演练已覆盖
 *             监听侧）, 仅断言控件装配/预置/状态机门控。
 * @author     XinYueC 团队
 ******************************************************************************/
#include <stdio.h>
#include "XMemory.h"
#include <string.h>
#include <stdlib.h> /* atoi */
#include "XGuiConfig.h"
#include "XGuiRemoteProto.h" /* XGUI_REMOTE_ON 开关单一来源——必须先于下方 #if。 */
#include "XPrintf.h"
#include "XObject.h"
#include "XWidget.h"
#include "XBoxLayout.h" /* 页面布局容器(2026-10-17 布局容器化: 几何协商唯一入口)。 */
#include "XLabel.h"
#include "XCheckBox.h"
#include "XLineEdit.h"
#include "XComboBox.h"
#include "XPushButton.h"
#include "XGuiClient.h"
#include "XRemoteSessionBar.h" /* 悬浮会话工具条(2026-10-03 断开/统计/切档入口)。 */
#include "XTimer.h"       /* 基准采样定时器(XGUI_REMOTE_BENCH_STATS)。 */
#include "XDateTime.h"    /* 单调毫秒时间戳(采样行 t= 字段)。 */
#include "XSystem.h"      /* XSystem_environment: 环境变量唯一入口。 */
#include "xgui_demo_pages.h"
#include "XSplitter.h"       /* 框架分割条（2026-10-31 迁移：视图区|控制列分栏）。 */
#include "XSplitterHandle.h" /* 把手部件（贴缘可点/命中让位）。 */
#include "xgui_demo_page_remote_client.h"

/*
 * 控件段宏守卫：与服务器页同族（XGuiRemote + PushButton/Label/CheckBox/
 * LineEdit/ComboBox）。任一模块被裁剪时降级为契约桩（build 返回 NULL、
 * autotest 返回 -1），保证契约符号始终存在、主文件可无条件链接。
 */
#if XGUI_REMOTE_ON && XWIDGET_ON && XPUSHBUTTON_ON && \
    XLABEL_ON && XCHECKBOX_ON && XLINEEDIT_ON && XCOMBOBOX_ON

/* ==================== 布局常量（2026-10-17 布局容器化收口） ============ */

/** @brief 视图区设计宽（悬浮会话条初始附着矩形用; 运行期几何由页根
 *         水平布局协商——视图段伸缩吃掉全部余宽, 不再锚此常量）。 */
#define RC_VIEW_W 504
/** @brief 视图区设计高（会话条初始附着矩形用; 800x600 镜像 1:1 超出
 *         部分经祖先矩形链裁剪, 不越出视图区, 不覆盖本地控件）。 */
#define RC_VIEW_H 458
/** @brief 控制列默认宽（框架分割条下的列宽记忆初值；拖拽后由
 *         splitterMoved 记忆改写，resize 后按 px 意图重申）。 */
#define RC_COL_W 252
/** @brief 视图区保底宽（列宽上限由此反推：列再宽也不能把镜像视图压
 *         没；拖拽区间由框架 getRange 按此钳定）。 */
#define RC_VIEW_MIN_W 160
/** @brief 视图区保底高（竖屏单列档：控制列吃内容高、视图区保底）。 */
#define RC_VIEW_MIN_H 100
/** @brief 分栏把手宽（框架 XSplitter 把手条带宽度；竖屏单列档置 0
 *         即无把手——单列下上下拖分无意义，对标导航面板紧凑档口径）。 */
#define RC_SPLIT_W 6
/** @brief 竖屏单列档阈值（页根有效宽低于此值切单列, 见 adapt）。手机
 *         竖屏逻辑宽 360~440 主流, 左右切分下视图段余宽（宽-272）被压
 *         成百像素级窄条——占位文本两端裁切、左条整条空白; 桌面
 *         1000x700 与平板横宽远高于此, 分档不影响。 */
#define RC_STACK_MAX_W 480
/** @brief 移动端触控目标下限（逻辑像素, 竖屏单列档套用）。真机口径:
 *         24~32px 高的按钮/下拉/复选框在触屏上点不准（可点控件高度
 *         普遍低于 40 的审计项）; 宽屏档维持装配原高, 桌面不动。 */
#define RC_TOUCH_H 40

/* ==================== CLI 初始默认值（进程级, build 前预置） ============ */

/** @brief CLI 预置暂存（指针借用；未预置时全零=等价默认）。 */
static DemoRemoteClientCliOptions s_rcCli;

void demo_page_remote_client_cliDefaults(const DemoRemoteClientCliOptions* opts)
{
    XMemset(&s_rcCli, 0, sizeof(s_rcCli));
    if (opts) s_rcCli = *opts;
}

/* ==================== 页面内部控件登记（demo 单实例 static 自持） ======== */

/**
 * @brief 远程客户端页内部登记表。
 * @details 控件经 *_create 堆创建挂在页面根下（父子链级联析构），本表
 *          只存借用指针；XGuiClient 父挂主窗口顶层（非页面根），退出
 *          经 demo_page_remote_client_shutdown() 显式收尾。
 */
static struct
{
    XWidget*         m_root;        /**< 页面根控件（契约返回值；堆对象）。 */
    DemoPageStatusFn m_status;      /**< 主窗口状态栏反馈回调（借用）。 */
    void*            m_user;        /**< 回调上下文（主窗口指针，借用）。 */
    bool             m_shuttingDown; /**< 退出收尾中: 标签树已析构, 状态只留
                                       静态副本不再回写(ASan 实测断链信号在
                                       标签析构后仍回写, 每次泄漏重建串 96B)。 */
    char             m_lastStatus[160]; /**< 最近一次反馈文本（自测断言用）。 */
    bool             m_ready;       /**< build 已完成且控件指针有效。 */

    /* ---- 配置区控件 ---- */
    XLineEdit* m_hostEdit;    /**< 远端 IP（默认 127.0.0.1）。 */
    XLineEdit* m_portEdit;    /**< 远端端口（默认 46000）。 */
    XComboBox* m_profileCombo;/**< 档位 performance|resource|latency。 */
    XCheckBox* m_tlsCheck;    /**< TLS 开关。 */
    XCheckBox* m_udpCheck;    /**< UDP 低延迟旁路开关(2026-10-04 加法式;
                                   *   运行期可切)。 */
    XComboBox* m_authCombo;   /**< 认证：0=无 1=SHA256 挑战应答。 */
    XLineEdit* m_passwordEdit;/**< 认证口令（密码回显）。 */
    XPushButton* m_connectBtn;   /**< 连接按钮。 */
    XPushButton* m_disconnectBtn;/**< 断开按钮。 */

    /* ---- 反馈区控件 ---- */
    XLabel*    m_stateLabel;  /**< 连接状态行。 */
    XLabel*    m_statsLabel;  /**< 实时统计多行区。 */
    XLabel*    m_titleLabel;  /**< 页标题（自适应重排需随控制列移动）。 */
    XLabel*    m_capIp;       /**< 「IP」字段标题（随列移动）。 */
    XLabel*    m_capPort;     /**< 「端口」字段标题。 */
    XLabel*    m_capProfile;  /**< 「档位」字段标题。 */
    XLabel*    m_capAuth;     /**< 「认证」字段标题。 */
    XLabel*    m_capPassword; /**< 「口令」字段标题。 */

    /* ---- 联调断言辅助 ---- */
    XPushButton* m_touchBtn;  /**< 模拟触摸按钮（INPUT_TOUCH 序列直发）。 */
    XLabel*      m_touchLabel;/**< 模拟触摸回执计数。 */
    int          m_touchCount;/**< 已发送触摸轮数。 */

    /* ---- 客户端与运行态 ---- */
    XWidget*    m_viewHost;   /**< 视图区宿主（页根水平布局左段; 镜像视图
                               *   1:1 超出部分的绘制/命中收窄矩形,
                               *   2026-10-03）。 */
    XWidget*    m_col;        /**< 控制列容器（2026-10-17 布局容器化: 列内
                               *   控件统一挂此容器, 容器显隐=整列收展,
                               *   分割条收起/展开的承载点）。 */
    XRemoteSessionBar* m_sessionBar; /**< 悬浮会话工具条（页根子控件,
                               *   连接期浮现/断开隐藏; 断开=「退出会话
                               *   不退出应用」入口, 2026-10-03）。 */
    XGuiClient* m_client;     /**< 客户端对象（父挂视图区宿主）。 */
    XSplitter*  m_splitter;   /**< 框架分割条（2026-10-31 迁移替代自造
                               *   DemoSplitter）：页序=[视图区|控制列]，
                               *   把手居两页之间（拖左=列变宽），拖拽/
                               *   双击收展/方向光标/贴缘命中全框架接管。 */
    int         m_colW;       /**< 控制列宽记忆值（拖拽后由 splitterMoved
                               *   改写；默认 RC_COL_W，resize 后按 px 意图
                               *   重申，不随窗等比漂移）。 */
    bool        m_colCollapsed; /**< 控制列收起态（框架折叠位=列零宽，
                               *   把手贴右缘；单击把手展开）。 */
    bool        m_stackLayout; /**< 竖屏单列档生效中（宽度分档见 adapt;
                                *   留档避免每轮 adapt 重复套档）。 */
    XWidget*    m_topLevel;   /**< 主窗口顶层（借用; build 时的 parent）。 */
    XGuiRemoteProfileId m_profile; /**< 界面档位（连接后经 PROFILE_SET 协商）。 */

    /* ---- 布局器（2026-10-17 布局容器化; 静态自持——布局树按指针借用
     *      子布局, 须与页面单例同生命周期, build 入口 memset 复位） ---- */
    XBoxLayout m_layRoot;       /**< 页根水平布局: 视图区|分割条|控制列。 */
    XBoxLayout m_layView;       /**< 视图区宿主垂直布局: 镜像视图铺满。 */
    XBoxLayout m_layCol;        /**< 控制列垂直布局（统计区置顶+表单）。 */
    XBoxLayout m_layRowIp;      /**< 行: IP 标题+编辑框。 */
    XBoxLayout m_layRowPort;    /**< 行: 端口标题+编辑框。 */
    XBoxLayout m_layRowBtn;     /**< 行: 连接+断开按钮。 */
    XBoxLayout m_layRowProfile; /**< 行: 档位标题+组合框。 */
    XBoxLayout m_layRowTls;     /**< 行: TLS+UDP 开关。 */
    XBoxLayout m_layRowAuth;    /**< 行: 认证标题+组合框。 */
    XBoxLayout m_layRowPwd;     /**< 行: 口令标题+编辑框。 */

    /* ---- 基准采样辅助（XGUI_REMOTE_BENCH_STATS=1 启用; 2026-10-02
     *      延迟基准追加: 定时拉 statisticsExtended 打 stderr, 供
     *      bench_latency.sh 读 PING RTT 序列。零 UI 影响, 未启用时
     *      不建定时器） ---- */
    XTimer*    m_benchTimer;  /**< 采样定时器（启用基准时拥有）。 */
    XTimer*    m_statsTimer;  /**< 统计/UDP 状态刷新定时器(2026-10-04 加法式:
                                   *   UDP 建链/回退状态无事件驱动刷新口,
                                   *   1s 周期轻刷统计区)。 */
    bool       m_timersPaused; /**< 定时器已随页隐藏暂停（2026-10-20 UAF
                                 *   根修：定时器回调写页内统计标签，切离本页
                                 *   后页控件可能已失效，1s 周期回调写悬垂
                                 *   标签即崩——实测「进入本页→切到别的页」
                                 *   约 1s 后必崩）。 */
} s_rc;

/* 框架分割条槽前置声明（定义在文件尾段；装配点在其之前使用）。 */
static void rc_splitHandleClickedSlot(XObject* receiver, XVarList* args);
static void rc_splitMovedSlot(XObject* receiver, XVarList* args);

/* ==================== 内部辅助 ==================== */

/** @brief 基准采样定时回调（XGUI_REMOTE_BENCH_STATS=1 时启用）。
 *  @details 每 250ms 检查 XGuiClient_statisticsExtended, 仅当
 *           bytesReceived 自上次打印后有增量时输出 stderr 单行
 *           （XGUI_BENCH_STATS t=毫秒 rtt=ms fps=千分值 up=帧 bytes=收）;
 *           bytes 增量=有对端帧到达(PONG/FB_UPDATE), 避免空转刷屏。
 *           供 build/xgui-remote-live/bench_latency.sh 归档协议 RTT
 *           序列。仅演示进程 stderr 诊断流, 不触任何 UI 控件。 */
/** @brief 实时统计多行区整体刷新前置声明(定时回调先行引用)。 */
static void rc_refreshStatsLabel(void);

/** @brief 统计/UDP 状态刷新定时回调(2026-10-04): 1s 轻刷统计区。 */
static void rc_statsTimerCb(void* userData, XTimerData* timer)
{
    (void)userData; (void)timer;
    rc_refreshStatsLabel();
    /* 会话条视图区跟随已下沉框架(attachViewHost 30ms 锚定轮询,
     * 2026-10-29): 定时器只管统计区, 不再兜底同步附着矩形。 */
}

static void rc_benchStatsCb(void* userData, XTimerData* timer)
{
    static uint64_t s_lastBytes;
    XGuiClient* cli;
    XGuiRemoteStatsExtended st;
    (void)userData; (void)timer;
    cli = s_rc.m_client;
    if (!cli) return;
    XGuiClient_statisticsExtended(cli, &st);
    if (st.bytesReceived == s_lastBytes) return; /* 无新对端帧不刷。 */
    s_lastBytes = st.bytesReceived;
    fprintf(stderr, "XGUI_BENCH_STATS t=%llu rtt=%u fps=%u up=%u bytes=%llu\n",
            (unsigned long long)(uint64_t)XDateTime_currentMSecsSinceEpoch(),
            st.rttMs, st.fpsMilli, st.updateCount,
            (unsigned long long)st.bytesReceived);
}

/** @brief 向主窗口状态栏反馈并登记最近文本（autotest 断言用）。 */
static void rc_report(const char* text)
{
    if (!text) return;
    snprintf(s_rc.m_lastStatus, sizeof(s_rc.m_lastStatus), "%s", text);
    /* 退出收尾期不再回写标签: 断链信号在标签析构后仍会到达, 回写会在
     * 已析构标签上重建显示串(ASan 实测每次泄漏 96B/1obj)——静态副本
     * m_lastStatus 已留档, 活体运行期回写不受影响。 */
    if (s_rc.m_shuttingDown) return;
    if (s_rc.m_status)
        s_rc.m_status(s_rc.m_user, text);
}

/** @brief 档位组合框当前值 → 档位 id。 */
static XGuiRemoteProfileId rc_profileFromCombo(void)
{
    int idx = s_rc.m_profileCombo ? XComboBox_currentIndex(s_rc.m_profileCombo) : 0;
    if (idx == 1) return XGUI_REMOTE_PROFILE_RESOURCE;
    if (idx == 2) return XGUI_REMOTE_PROFILE_LATENCY;
    return XGUI_REMOTE_PROFILE_PERFORMANCE;
}

static const char* rc_profileName(XGuiRemoteProfileId id)
{
    switch (id) {
    case XGUI_REMOTE_PROFILE_PERFORMANCE:
        return "\xE6\x80\xA7\xE8\x83\xBD\xE4\xBC\x98\xE5\x85\x88";
        /* 性能优先 */
    case XGUI_REMOTE_PROFILE_RESOURCE:
        return "\xE8\xB5\x84\xE6\xBA\x90\xE4\xBC\x98\xE5\x85\x88";
        /* 资源优先 */
    case XGUI_REMOTE_PROFILE_LATENCY:
        return "\xE4\xBD\x8E\xE5\xBB\xB6\xE8\xBF\x9F";
        /* 低延迟 */
    case XGUI_REMOTE_PROFILE_AUTO:
        return "\xE8\x87\xAA\xE5\x8A\xA8";
        /* 自动 */
    default:
        return "\xE8\x87\xAA\xE5\xAE\x9A\xE4\xB9\x89";
        /* 自定义 */
    }
}

/** @brief 认证组合框当前值 → 认证方法。 */
static XGuiRemoteAuthMethod rc_authFromCombo(void)
{
    int idx = s_rc.m_authCombo ? XComboBox_currentIndex(s_rc.m_authCombo) : 0;
    return idx == 1 ? XGUI_REMOTE_AUTH_SHA256_CHALLENGE
                    : XGUI_REMOTE_AUTH_NONE;
}

static const char* rc_stateName(XGuiRemoteSessionState st)
{
    switch (st) {
    case XGUI_REMOTE_STATE_DISCONNECTED:   return "未连接";
    case XGUI_REMOTE_STATE_BANNER_WAIT:    return "连接横幅中";
    case XGUI_REMOTE_STATE_HANDSHAKING:    return "握手中";
    case XGUI_REMOTE_STATE_AUTHENTICATING: return "认证中";
    case XGUI_REMOTE_STATE_STREAMING:      return "已连接(流式)";
    default:                               return "?";
    }
}

/** @brief UDP 旁路状态短名(2026-10-04 加法式; 显示/回退口径)。 */
static const char* rc_udpStateName(int state)
{
    switch (state) {
    case XGUI_REMOTE_UDP_STATE_TRYING:   return "协商中";
    case XGUI_REMOTE_UDP_STATE_ACTIVE:   return "激活(低延迟)";
    case XGUI_REMOTE_UDP_STATE_FALLBACK: return "已回退TCP";
    default:                             return "关";
    }
}

/** @brief 实时统计多行区整体刷新（状态/远端尺寸/帧数/RTT/重连次数）。 */
static void rc_refreshStatsLabel(void)
{
    char buf[512];
    XGuiClient* cli = s_rc.m_client;
    if (!s_rc.m_statsLabel) return;
    if (!cli) {
        snprintf(buf, sizeof(buf), "客户端: 未创建");
    }
    else {
        XGuiRemoteStatsExtended st;
        XSize rsz;
        XGuiClient_statisticsExtended(cli, &st);
        rsz = XGuiClient_remoteSize(cli);
        snprintf(buf, sizeof(buf),
                 "状态: %s | UDP: %s\n远端画面: %ux%u | 档位: %s\n"
                 "帧数: %u | tile: %u | 实际刷新率: %u.%02u fps\n"
                 "RTT: %u ms | 收: %llu B | 发: %llu B\n"
                 "重连次数: %u",
                 rc_stateName(XGuiClient_state(cli)),
                 rc_udpStateName(XGuiClient_udpState(cli)),
                 (unsigned)rsz.width, (unsigned)rsz.height,
                 rc_profileName(s_rc.m_profile),
                 st.updateCount, st.tileCount,
                 st.fpsMilli / 100u, st.fpsMilli % 100u,
                 st.rttMs,
                 (unsigned long long)st.bytesReceived,
                 (unsigned long long)st.bytesSent,
                 st.reconnectCount);
    }
    XLabel_setText_2(s_rc.m_statsLabel, buf);
}

/** @brief UDP 旁路开关 toggled：运行期即切(UDP_MODE 协商, 会话不断)。 */
static void rc_udpSlot(XObject* sender, XVarList* args)
{
    char buf[128];
    (void)sender; (void)args;
    if (!s_rc.m_ready) return;
    if (s_rc.m_client) {
        XGuiClient_setUdpEnabled(s_rc.m_client,
            XAbstractButton_isChecked((const XAbstractButton*)s_rc.m_udpCheck));
        snprintf(buf, sizeof(buf), "UDP 旁路: %s",
                 XAbstractButton_isChecked((const XAbstractButton*)s_rc.m_udpCheck)
                     ? "开(协商中/激活)" : "关(纯 TCP)");
        if (s_rc.m_status) s_rc.m_status(s_rc.m_user, buf);
    }
    rc_refreshStatsLabel();
}

/** @brief 连接状态单行刷新。 */
static void rc_refreshStateLabel(void)
{
    char buf[96];
    if (!s_rc.m_stateLabel) return;
    if (s_rc.m_client)
        snprintf(buf, sizeof(buf), "连接状态: %s",
                 rc_stateName(XGuiClient_state(s_rc.m_client)));
    else
        snprintf(buf, sizeof(buf), "连接状态: 未创建");
    XLabel_setText_2(s_rc.m_stateLabel, buf);
}

/** @brief 把界面当前配置登记到客户端对象（认证口令/触摸转发等）。 */
static void rc_applyConfigToClient(void)
{
    XGuiClient* cli = s_rc.m_client;
    if (!cli) return;
    /* 认证(2026-10-04 访问口令加法式): 非空即设访问口令, 空即显式清除
     * （修复: 旧口径空输入不触 setPassword, 上一连接的口令残留至重连）。
     * 连接流程自动适配: 服务端 HELLO_ACK 选定挑战应答才走认证, 选定
     * NONE 直连; 服务端要求认证而本端无口令 → 客户端快速失败断链。 */
    if (!s_rc.m_passwordEdit) return;
    if (XLineEdit_text(s_rc.m_passwordEdit)[0])
        XGuiClient_setAccessPassword(cli, XLineEdit_text(s_rc.m_passwordEdit));
    else
        XGuiClient_clearAccessPassword(cli);
}

/* ==================== 槽 ==================== */

/** @brief 「连接」clicked：按界面值定版并发起连接（异步, 状态行跟进）。 */
static void rc_connectSlot(XObject* sender, XVarList* args)
{
    char buf[192];
    int port;
    const char* host;
    (void)sender; (void)args;
    if (!s_rc.m_ready || !s_rc.m_client) return;
    host = s_rc.m_hostEdit ? XLineEdit_text(s_rc.m_hostEdit) : "";
    port = s_rc.m_portEdit ? atoi(XLineEdit_text(s_rc.m_portEdit)) : 0;
    if (!host[0]) {
        rc_report("连接失败: IP 为空");
        return;
    }
    if (port <= 0 || port > 65535) {
        rc_report("端口非法(1..65535)");
        return;
    }
    rc_applyConfigToClient();
    s_rc.m_profile = rc_profileFromCombo();
    {
        bool tls = s_rc.m_tlsCheck &&
                   XAbstractButton_isChecked((const XAbstractButton*)s_rc.m_tlsCheck);
#if XGUI_REMOTE_TLS_ON
        if (tls)
            XGuiClient_connectToHostEncrypted(s_rc.m_client, host,
                                              (uint16_t)port, NULL);
        else
            XGuiClient_connectToHost(s_rc.m_client, host, (uint16_t)port);
#else
        if (tls)
            rc_report("本构建未启用 TLS 档, 回退明文");
        XGuiClient_connectToHost(s_rc.m_client, host, (uint16_t)port);
#endif
        /* 自动重连: 断线退避重连（指数上限 30s; 与断开按钮的显式断链
         * 区分——disconnectFromServer 不触发重连, 冻结头注）。 */
        XGuiClient_setAutoReconnect(s_rc.m_client, true, 1000);
        /* 诊断走 stdout(演示 main 已置行缓冲): 供联调矩阵等待连接就绪。 */
        XPrintf("XGuiWindowDemo: remote-client connecting host=%s port=%d "
                "tls=%s auth=%s\n", host, port, tls ? "on" : "off",
                rc_authFromCombo() == XGUI_REMOTE_AUTH_SHA256_CHALLENGE
                    ? "sha256" : "none");
        snprintf(buf, sizeof(buf), "连接中: %s:%d (tls=%s 认证=%s)",
                 host, port, tls ? "on" : "off", rc_authFromCombo() ==
                 XGUI_REMOTE_AUTH_SHA256_CHALLENGE ? "sha256" : "none");
        rc_report(buf);
    }
    rc_refreshStateLabel();
    rc_refreshStatsLabel();
}

/** @brief 「断开」clicked：显式断链（BYE(NORMAL), 不触发自动重连）。
 *  @details 无条件调 disconnectFromServer（用户裁定：断开=断干净所有
 *           连接并停止自动重试）——即使状态已是 DISCONNECTED 也要调：
 *           断线退避期（重连定时器 armed、wantConnect=true）点断开时
 *           旧守卫走「未连接」短路，什么都不清，armed 的重连定时器到
 *           点即重连，表现为「断了还在自动重连」（真屏远程客户端页实
 *           测）。disconnectFromServer 幂等，重复调用无副作用。 */
static void rc_disconnectSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (!s_rc.m_ready || !s_rc.m_client) return;
    if (XGuiClient_state(s_rc.m_client) == XGUI_REMOTE_STATE_DISCONNECTED) {
        XGuiClient_disconnectFromServer(s_rc.m_client);
        rc_report("已断开(取消自动重试)");
    }
    else {
        XGuiClient_disconnectFromServer(s_rc.m_client);
        rc_report("已断开(显式, 不自动重连)");
    }
    rc_refreshStateLabel();
    rc_refreshStatsLabel();
}

/** @brief 档位 activated：连接中经 PROFILE_SET 协商热切换。 */
static void rc_profileSlot(XObject* sender, XVarList* args)
{
    char buf[128];
    (void)sender; (void)args;
    if (!s_rc.m_ready || !s_rc.m_client) return;
    s_rc.m_profile = rc_profileFromCombo();
    XGuiClient_requestProfileId(s_rc.m_client, s_rc.m_profile);
    snprintf(buf, sizeof(buf), "已请求切档 → %s (待服务端 PROFILE_RESULT/FB_META)",
             rc_profileName(s_rc.m_profile));
    rc_report(buf);
    rc_refreshStatsLabel();
}

/** @brief 配置控件变动（textEdited/toggled）：状态行提示连接期配置口径。 */
static void rc_configChangedSlot(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    if (!s_rc.m_ready) return;
    /* 显式反馈: IP/端口/TLS/认证为连接期配置, 连接中改动需重连生效。 */
    if (s_rc.m_client &&
        XGuiClient_state(s_rc.m_client) != XGUI_REMOTE_STATE_DISCONNECTED)
        rc_report("连接期配置已修改, 断开后重连生效");
}

/** @brief 「模拟触摸」clicked：程序化发一轮 INPUT_TOUCH 按下-移动-抬起
 *         序列经协议转发远端（覆盖触摸路径）。目标点 = 服务器页
 *         RemotePing 按钮中心（2026-10-03 由「远端画面中心」重定靶：
 *         中心处无可响应控件、触摸回显不可断言；RemotePing 中心在
 *         远端顶层 (114,323)，触摸经服务端 touch 注入为一次点击，
 *         计数 +1 即触摸回显的联调断言锚点，RS-d 用）。 */
static void rc_touchSlot(XObject* sender, XVarList* args)
{
    XGuiRemoteMsgInputTouch msg;
    XSize rsz;
    int cx, cy;
    (void)sender; (void)args;
    if (!s_rc.m_ready || !s_rc.m_client) return;
    rsz = XGuiClient_remoteSize(s_rc.m_client);
    cx = 114; /* 服务器页 RemotePing 中心: 页内 (102,215)+页根 (12,108)。 */
    cy = 323;
    if (cx >= (int)rsz.width) cx = (int)rsz.width / 2;   /* 防远端异常尺寸。 */
    if (cy >= (int)rsz.height) cy = (int)rsz.height / 2;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    XMemset(&msg, 0, sizeof(msg));
    msg.pointCount = 1; /* 主点必须放 points[0](§6.6)。 */
    /* BEGIN(按下, 中心) → UPDATE(移动, +16,+12) → END(抬起)。 */
    msg.action = XGUI_REMOTE_TOUCH_BEGIN;
    msg.points[0].id = 1;
    msg.points[0].state = XGUI_REMOTE_TP_PRESSED;
    msg.points[0].x = (int16_t)cx;
    msg.points[0].y = (int16_t)cy;
    msg.points[0].pressureQ8 = 255;
    XGuiClient_sendTouchFrame(s_rc.m_client, &msg);
    msg.action = XGUI_REMOTE_TOUCH_UPDATE;
    msg.points[0].state = XGUI_REMOTE_TP_UPDATED;
    msg.points[0].x = (int16_t)(cx + 16 < (int)rsz.width ? cx + 16 : cx);
    msg.points[0].y = (int16_t)(cy + 12 < (int)rsz.height ? cy + 12 : cy);
    XGuiClient_sendTouchFrame(s_rc.m_client, &msg);
    msg.action = XGUI_REMOTE_TOUCH_END;
    msg.points[0].state = XGUI_REMOTE_TP_RELEASED;
    msg.points[0].x = (int16_t)cx;
    msg.points[0].y = (int16_t)cy;
    XGuiClient_sendTouchFrame(s_rc.m_client, &msg);
    ++s_rc.m_touchCount;
    {
        char buf[96];
        snprintf(buf, sizeof(buf), "模拟触摸: 已发 %d 轮(BEGIN→UPDATE→END)",
                 s_rc.m_touchCount);
        if (s_rc.m_touchLabel) XLabel_setText_2(s_rc.m_touchLabel, buf);
        rc_report(buf);
    }
    rc_refreshStatsLabel();
}

/** @brief 信号: 已连接（进入 Streaming, 首帧 FB_META 已收到）。 */
static void rc_onConnected(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    rc_report("已连接(流式)");
    /* 诊断走 stdout(演示 main 已置行缓冲): 连接达成标志。 */
    XPrintf("XGuiWindowDemo: remote-client connected (streaming)\n");
    /* 连接达成即按界面档位请求一次协商(服务端允许时 PROFILE_RESULT/FB_META)。 */
    if (s_rc.m_client)
        XGuiClient_requestProfileId(s_rc.m_client, s_rc.m_profile);
    /* 会话条吸附矩形由框架宿主锚定自跟随(attachViewHost 30ms 轮询,
     * 2026-10-29): 浮现落点即视图区宿主当前实测几何, 页面不同步。 */
    rc_refreshStateLabel();
    rc_refreshStatsLabel();
}

/** @brief 信号: 会话断开（自动重连前发射）。 */
static void rc_onDisconnected(XObject* sender, XVarList* args)
{
    (void)sender;
    if (args) {
        XVarList_args_1(args, int, reason);
        {
            char buf[128];
            /* 口径(2026-10-03 修正): 显式断开(disconnectFromServer,
             * reason=NORMAL)在 XGuiClient.c:2092 已清 wantConnect——
             * 不再自动重连, 文案不得谎报「自动重连中」; 异常断链
             * (非 NORMAL)才走退避重连。 */
            if (reason == (int)XGUI_REMOTE_BYE_NORMAL)
                snprintf(buf, sizeof(buf), "已断开(不自动重连)");
            else
                snprintf(buf, sizeof(buf), "断开(reason=%d), 自动重连中…",
                         reason);
            rc_report(buf);
            /* [2026-10-12 联调诊断] 断链原因走 stdout 供无人值守矩阵取证。 */
            XPrintf("XGuiWindowDemo: remote-client disconnected reason=%d\n",
                    reason);
        }
    }
    /* RS-d 改造: 断开即回「未连接」视图态——控件缩回视图区宿主当前
     * 可视尺寸, 占位文本（「未连接远端服务器」, XGuiClient 占位绘制）
     * 落回可视区; 悬浮条隐藏由工具条自身 disconnected 槽完成（悬浮条自管
     * 理可见性）。重连达成后悬浮条随 connected 信号复现; 画面几何由
     * 视图适配模式决定（默认 FIT: 控件保持宿主几何、信箱缩放;
     * 1:1: FB_META 后 setFixedSize(远端尺寸), 2026-10-04）。
     * [2026-10-19 根修] 复位改「解钉+缩回」而非 setFixedSize: 旧实现
     * min=max=宿主当时尺寸的钳位在重连后永残留——FIT(默认)模式页根
     * 布局从此无法随窗口 resize 改控件几何, 画面钉死在断开时刻的尺寸
     * (真机 OOM 断链→自动重连→拖窗不跟随实证)。解钉后宿主可随后
     * 自行 resize 精调(同 XGuiClient_setViewFitMode 1:1→FIT 分支);
     * 1:1 的远端尺寸钳位由下次 FB_META 重新施加(XGuiClient.c FB_META
     * 1:1 分支), 断开占位语义不变。 */
    if (s_rc.m_client && s_rc.m_viewHost) {
        int pw = XWidget_width(s_rc.m_viewHost);
        int ph = XWidget_height(s_rc.m_viewHost);
        XWidget_setMinimumSize((XWidget*)s_rc.m_client, 0, 0);
        XWidget_setMaximumSize((XWidget*)s_rc.m_client,
                               XWIDGET_MAX_SIZE, XWIDGET_MAX_SIZE);
        if (pw > 0 && ph > 0)
            XWidget_resize((XWidget*)s_rc.m_client, pw, ph);
    }
    rc_refreshStateLabel();
    rc_refreshStatsLabel();
}

/** @brief 信号: 远端元信息变化（FB_META: 尺寸/档位/标题）。 */
static void rc_onMeta(XObject* sender, XVarList* args)
{
    (void)sender; (void)args;
    rc_refreshStateLabel();
    rc_refreshStatsLabel();
}

/** @brief 信号: 会话错误（不一定断链）。 */
static void rc_onError(XObject* sender, XVarList* args)
{
    (void)sender;
    if (args) {
        XVarList_args_1(args, int, code);
        {
            char buf[128];
            snprintf(buf, sizeof(buf), "会话错误(code=%d)", code);
            rc_report(buf);
        }
    }
}

/* ==================== 构建 ==================== */

/** @brief 建字段标题标签（布局化后不定坐标: 定宽定高, 由行盒横向排）。 */
static XLabel* rc_buildCapLabel(const char* text, int capW)
{
    XLabel* label = XLabel_create(s_rc.m_col, 0);
    if (label) {
        XLabel_setText_2(label, text);
        XWidget_setFixedWidth((XWidget*)label, capW);
        XWidget_setFixedHeight((XWidget*)label, 22);
        XWidget_show((XWidget*)label);
    }
    return label;
}

/** @brief 组装一行「字段标题 + 输入控件」挂入控制列布局（旧装配口径:
 *         字段定宽 220 落在列内 +32 起——IP 标题 28 宽 + 4px 间距,
 *         CJK 标题 32 宽 + 4px 间距（2026-10-27 视觉走查 P3-D：0 间距
 *         标签贴框观感粘连，与 IP 行统一 4px）, 两式行宽均恰为 252; 字段带伸缩
 *         因子, 列若加宽由字段吸收余量）。 */
static void rc_addCapRow(XBoxLayout* row, const char* text, int capW,
                         int rowSpacing, XLabel** outCap, XWidget* field)
{
    XLabel* cap = rc_buildCapLabel(text, capW);
    XBoxLayout_init(row, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)row, rowSpacing);
    XBoxLayout_addWidget(row, (XWidget*)cap);
    XBoxLayout_addWidget(row, field);
    XBoxLayout_setStretch(row, 1, 1);
    XBoxLayout_addLayout(&s_rc.m_layCol, (XLayout*)row);
    if (outCap) *outCap = cap;
}

XWidget* demo_page_remote_client_build(XWidget* parent,
                                       DemoPageStatusFn status, void* user)
{
    /* demo 单实例：重复 build 前清空登记表（旧页面随旧父链析构;
     * CLI 预置 s_rcCli 不清, 由 demo_page_remote_client_cliDefaults
     * 显式重置）。 */
    XMemset(&s_rc, 0, sizeof(s_rc));
    s_rc.m_status = status;
    s_rc.m_user = user;
    s_rc.m_topLevel = parent; /* 主窗顶层（ext 页面注册以 m_base 为父）。 */
    s_rc.m_profile = XGUI_REMOTE_PROFILE_PERFORMANCE;

    if (!parent) return (XWidget*)0;
    s_rc.m_root = XWidget_create(parent, 0);
    if (!s_rc.m_root) return (XWidget*)0;

    /* ---- 框架分割条（2026-10-31 迁移: 视图区|控制列分栏改由框架
     *     XSplitter 承担——把手拖拽/双击收展/方向光标/贴缘命中/折叠
     *     迟滞全框架接管, demo 侧不再自造分割条）。页序=[视图区,
     *     控制列], 把手居两页之间（拖左=列变宽, 对标 QSplitter）。 */
    s_rc.m_splitter = XSplitter_create_ex(XCLASS_DEFAULT_MEMORY_TYPE,
                                           s_rc.m_root, 0);
    if (!s_rc.m_splitter) return s_rc.m_root;
    XSplitter_setHandleWidth(s_rc.m_splitter, RC_SPLIT_W);
    XWidget_show((XWidget*)s_rc.m_splitter);

    /* ---- 视图区宿主（RS-d 改造: 镜像视图进页面容器, 1:1 超出部分经
     *     祖先矩形链收窄——绘制裁剪 XWidget_paintTree / 命中隔离
     *     XWidget_childAt 均按父链矩形, 无需遮罩; 先建=z 底, 后建控件
     *     全在其上, 本地控件永不被镜像覆盖。布局容器化: 几何由页根
     *     水平布局左段伸缩协商, 不再手写坐标）。 ---- */
    s_rc.m_viewHost = XWidget_create(s_rc.m_root, 0);
    if (!s_rc.m_viewHost) return s_rc.m_root;
    /* 入分割条为页 0（视图区）：addWidget 同步改父到分割条并登记页序。 */
    XSplitter_addWidget(s_rc.m_splitter, s_rc.m_viewHost);
    /* 视图区保底宽（宽屏档口径；竖屏档由 rc_applyLayoutTier 改为主轴
     * 保底高）——拖拽列宽时镜像视图不被压没。 */
    XWidget_setMinimumSize(s_rc.m_viewHost, RC_VIEW_MIN_W, 0);
    XWidget_show(s_rc.m_viewHost);

    /* ---- 控制列容器（2026-10-17 布局容器化: 列内控件统一挂此容器,
     *     收展=框架折叠位（列零宽, 把手贴右缘）——双击把手收起/单击
     *     把手展开的承载点, 见 rc_splitHandleClickedSlot）。 ---- */
    s_rc.m_col = XWidget_create(s_rc.m_root, 0);
    if (!s_rc.m_col) return s_rc.m_root;
    /* 入分割条为页 1（控制列）：第二页入列即生成把手部件（分隔点 0）。 */
    XSplitter_addWidget(s_rc.m_splitter, s_rc.m_col);
    XWidget_show(s_rc.m_col);

    /* ---- 标题 + 连接状态行（控制列顶部; 布局容器化: 定高行, 宽随列）。 ---- */
    {
        XLabel* title = XLabel_create(s_rc.m_col, 0);
        if (title) {
            XLabel_setText_2(title, "\xE8\xBF\x9C\xE7\xA8\x8B\xE5\xAE\xA2\xE6\x88\xB7"
                            "\xE7\xAB\xAF\xE8\xAE\xBE\xE7\xBD\xAE");
                            /* 远程客户端设置 */
            XLabel_setTextPixelSize(title, 15);
            XWidget_setFixedHeight((XWidget*)title, 22);
            XWidget_show((XWidget*)title);
        }
        s_rc.m_titleLabel = title;
    }
    s_rc.m_stateLabel = XLabel_create(s_rc.m_col, 0);
    if (!s_rc.m_stateLabel) return s_rc.m_root;
    XLabel_setText_2(s_rc.m_stateLabel, "连接状态: 未连接");
    XWidget_setFixedHeight((XWidget*)s_rc.m_stateLabel, 22);
    XWidget_show((XWidget*)s_rc.m_stateLabel);

    /* ---- IP / 端口（标题+字段行装配见布局装配段） ---- */
    s_rc.m_hostEdit = XLineEdit_create(s_rc.m_col, 0);
    if (!s_rc.m_hostEdit) return s_rc.m_root;
    XLineEdit_setText(s_rc.m_hostEdit, "127.0.0.1");
    XWidget_setFixedWidth((XWidget*)s_rc.m_hostEdit, 220);
    XWidget_setFixedHeight((XWidget*)s_rc.m_hostEdit, 24);
    XObject_connect_2((XObject*)s_rc.m_hostEdit,
                      XSignal(XLineEdit_textEdited_signal),
                      rc_configChangedSlot);
    XWidget_show((XWidget*)s_rc.m_hostEdit);

    s_rc.m_portEdit = XLineEdit_create(s_rc.m_col, 0);
    if (!s_rc.m_portEdit) return s_rc.m_root;
    XLineEdit_setText(s_rc.m_portEdit, "46000");
    XWidget_setFixedWidth((XWidget*)s_rc.m_portEdit, 220);
    XWidget_setFixedHeight((XWidget*)s_rc.m_portEdit, 24);
    XObject_connect_2((XObject*)s_rc.m_portEdit,
                      XSignal(XLineEdit_textEdited_signal),
                      rc_configChangedSlot);
    XWidget_show((XWidget*)s_rc.m_portEdit);

    /* ---- 连接 / 断开按钮（定宽同排, 装配见布局装配段） ---- */
    s_rc.m_connectBtn = XPushButton_create(s_rc.m_col, 0);
    if (!s_rc.m_connectBtn) return s_rc.m_root;
    XPushButton_setText_2(s_rc.m_connectBtn,
                          "\xE8\xBF\x9E\xE6\x8E\xA5"); /* 连接 */
    XWidget_setFixedWidth((XWidget*)s_rc.m_connectBtn, 80);
    XWidget_setFixedHeight((XWidget*)s_rc.m_connectBtn, 28);
    XObject_connect_2((XObject*)s_rc.m_connectBtn,
                      XSignal(XAbstractButton_clicked_signal), rc_connectSlot);
    XWidget_show((XWidget*)s_rc.m_connectBtn);

    s_rc.m_disconnectBtn = XPushButton_create(s_rc.m_col, 0);
    if (!s_rc.m_disconnectBtn) return s_rc.m_root;
    XPushButton_setText_2(s_rc.m_disconnectBtn,
                          "\xE6\x96\xAD\xE5\xBC\x80"); /* 断开 */
    XWidget_setFixedWidth((XWidget*)s_rc.m_disconnectBtn, 80);
    XWidget_setFixedHeight((XWidget*)s_rc.m_disconnectBtn, 28);
    XObject_connect_2((XObject*)s_rc.m_disconnectBtn,
                      XSignal(XAbstractButton_clicked_signal),
                      rc_disconnectSlot);
    XWidget_show((XWidget*)s_rc.m_disconnectBtn);

    /* ---- 档位 ---- */
    s_rc.m_profileCombo = XComboBox_create(s_rc.m_col, 0);
    if (!s_rc.m_profileCombo) return s_rc.m_root;
    XComboBox_addItem_2(s_rc.m_profileCombo,
                        "\xE6\x80\xA7\xE8\x83\xBD\xE4\xBC\x98\xE5\x85\x88");
                        /* 性能优先 */
    XComboBox_addItem_2(s_rc.m_profileCombo,
                        "\xE8\xB5\x84\xE6\xBA\x90\xE4\xBC\x98\xE5\x85\x88");
                        /* 资源优先 */
    XComboBox_addItem_2(s_rc.m_profileCombo,
                        "\xE4\xBD\x8E\xE5\xBB\xB6\xE8\xBF\x9F");
                        /* 低延迟 */
    XComboBox_setCurrentIndex(s_rc.m_profileCombo, 0);
    XWidget_setFixedWidth((XWidget*)s_rc.m_profileCombo, 220);
    XWidget_setFixedHeight((XWidget*)s_rc.m_profileCombo, 26);
    XObject_connect_2((XObject*)s_rc.m_profileCombo,
                      XSignal(XComboBox_activated_signal), rc_profileSlot);
    XWidget_show((XWidget*)s_rc.m_profileCombo);

    /* ---- TLS 开关（与服务器页对等选项; 定宽, UDP 开关同行伸缩） ---- */
    s_rc.m_tlsCheck = XCheckBox_create(s_rc.m_col, 0);
    if (!s_rc.m_tlsCheck) return s_rc.m_root;
    XAbstractButton_setText_2((XAbstractButton*)s_rc.m_tlsCheck,
                              "TLS \xE5\x8A\xA0\xE5\xAF\x86"); /* TLS 加密 */
    XWidget_setFixedWidth((XWidget*)s_rc.m_tlsCheck, 96);
    XWidget_setFixedHeight((XWidget*)s_rc.m_tlsCheck, 24);
    XObject_connect_2((XObject*)s_rc.m_tlsCheck,
                      XSignal(XAbstractButton_toggled_signal),
                      rc_configChangedSlot);
    XWidget_show((XWidget*)s_rc.m_tlsCheck);

    /* ---- UDP 低延迟旁路开关(2026-10-04 加法式; 默认开, 运行期可切;
     *     与 TLS 同排右段伸缩, 不叠印) ---- */
    s_rc.m_udpCheck = XCheckBox_create(s_rc.m_col, 0);
    if (!s_rc.m_udpCheck) return s_rc.m_root;
    XAbstractButton_setText_2((XAbstractButton*)s_rc.m_udpCheck,
                              "UDP \xE4\xBD\x8E\xE5\xBB\xB6\xE8\xBF"
                              "\x9F");
                              /* UDP 低延迟 */
    XAbstractButton_setChecked((XAbstractButton*)s_rc.m_udpCheck, true);
    XWidget_setFixedHeight((XWidget*)s_rc.m_udpCheck, 24);
    XObject_connect_2((XObject*)s_rc.m_udpCheck,
                      XSignal(XAbstractButton_toggled_signal), rc_udpSlot);
    XWidget_show((XWidget*)s_rc.m_udpCheck);

    /* ---- 认证方式 + 口令（与服务器页对等选项） ---- */
    s_rc.m_authCombo = XComboBox_create(s_rc.m_col, 0);
    if (!s_rc.m_authCombo) return s_rc.m_root;
    XComboBox_addItem_2(s_rc.m_authCombo,
                        "\xE6\x97\xA0\xE8\xAE\xA4\xE8\xAF\x81");
                        /* 无认证 */
    XComboBox_addItem_2(s_rc.m_authCombo,
                        "SHA256 \xE6\x8C\x91\xE6\x88\x98");
                        /* SHA256 挑战 */
    XComboBox_setCurrentIndex(s_rc.m_authCombo, 0);
    XWidget_setFixedWidth((XWidget*)s_rc.m_authCombo, 220);
    XWidget_setFixedHeight((XWidget*)s_rc.m_authCombo, 26);
    XObject_connect_2((XObject*)s_rc.m_authCombo,
                      XSignal(XComboBox_activated_signal),
                      rc_configChangedSlot);
    XWidget_show((XWidget*)s_rc.m_authCombo);

    s_rc.m_passwordEdit = XLineEdit_create(s_rc.m_col, 0);
    if (!s_rc.m_passwordEdit) return s_rc.m_root;
    XLineEdit_setEchoMode(s_rc.m_passwordEdit, XLineEditEchoMode_Password);
    XWidget_setFixedWidth((XWidget*)s_rc.m_passwordEdit, 220);
    XWidget_setFixedHeight((XWidget*)s_rc.m_passwordEdit, 24);
    XObject_connect_2((XObject*)s_rc.m_passwordEdit,
                      XSignal(XLineEdit_textEdited_signal),
                      rc_configChangedSlot);
    XWidget_show((XWidget*)s_rc.m_passwordEdit);

    /* ---- 模拟触摸联调断言辅助（INPUT_TOUCH 序列直发远端; RS-d 改造后
     *     控制列固定可达——不再被全页镜像盖死）。 ---- */
    s_rc.m_touchBtn = XPushButton_create(s_rc.m_col, 0);
    if (!s_rc.m_touchBtn) return s_rc.m_root;
    XPushButton_setText_2(s_rc.m_touchBtn,
                          "\xE6\xA8\xA1\xE6\x8B\x9F\xE8\xA7\xA6\xE6\x91\xB8");
                          /* 模拟触摸 */
    XWidget_setFixedWidth((XWidget*)s_rc.m_touchBtn, 150);
    XWidget_setFixedHeight((XWidget*)s_rc.m_touchBtn, 32);
    XObject_connect_2((XObject*)s_rc.m_touchBtn,
                      XSignal(XAbstractButton_clicked_signal), rc_touchSlot);
    XWidget_show((XWidget*)s_rc.m_touchBtn);

    s_rc.m_touchLabel = XLabel_create(s_rc.m_col, 0);
    if (!s_rc.m_touchLabel) return s_rc.m_root;
    XLabel_setText_2(s_rc.m_touchLabel,
                     "\xE6\xA8\xA1\xE6\x8B\x9F\xE8\xA7\xA6\xE6\x91\xB8: 0 \xE8\xBD\xAE");
                     /* 模拟触摸: 0 轮 */
    XWidget_setFixedHeight((XWidget*)s_rc.m_touchLabel, 22);
    XWidget_show((XWidget*)s_rc.m_touchLabel);

    /* ---- 实时统计多行区（布局化后置控制列顶, 见布局装配段; 2026-10-03
     *     裁定「选中的信息放到首行」——贴底时右半被 FPS 悬浮层盖住）。 ---- */
    s_rc.m_statsLabel = XLabel_create(s_rc.m_col, 0);
    if (!s_rc.m_statsLabel) return s_rc.m_root;
    XLabel_setText_2(s_rc.m_statsLabel, "\xE5\xAE\xA2\xE6\x88\xB7\xE7\xAB\xAF: "
                     "\xE6\x9C\xAA\xE8\xBF\x9E\xE6\x8E\xA5"); /* 客户端: 未连接 */
    /* 13px 小字：默认 16px 下「帧数|tile|实际刷新率」行 ~270px 超列宽
       252，尾字被列右缘裁切（目验二轮）；小字后 ~220px 行宽留余量。 */
    XLabel_setTextPixelSize(s_rc.m_statsLabel, 13);
    XLabel_setAlignment(s_rc.m_statsLabel,
                        XAlignment_Left | XAlignment_Top);
    XWidget_setFixedHeight((XWidget*)s_rc.m_statsLabel, 88);
    XWidget_show((XWidget*)s_rc.m_statsLabel);

    /* ---- 客户端对象: 父挂视图区宿主（RS-d 改造; 对象树级联析构兜底）。
     *     几何由视图区宿主垂直布局铺满协商（布局容器化, 不再手写坐标）:
     *     占位文本充满视图区。默认 FIT 模式下 FB_META 不再改几何: 远端
     *     画面按 contain 信箱缩放进本视图区(2026-10-04 视图适配缩放);
     *     1:1 模式才恢复 setFixedSize(远端尺寸) 旧口径(布局按最值约束
     *     放行, 溢出经祖先矩形链裁剪)。 ---- */
    s_rc.m_client = XGuiClient_create(s_rc.m_viewHost, 0);
    if (s_rc.m_client) {
        XGuiClient_setAutoReconnect(s_rc.m_client, false, 1000); /* 连接时再开。 */
        XObject_connect_2((XObject*)s_rc.m_client,
                          XSignal(XGuiClient_connected_signal), rc_onConnected);
        XObject_connect_2((XObject*)s_rc.m_client,
                          XSignal(XGuiClient_disconnected_signal),
                          rc_onDisconnected);
        XObject_connect_2((XObject*)s_rc.m_client,
                          XSignal(XGuiClient_remoteMetaChanged_signal),
                          rc_onMeta);
        XObject_connect_2((XObject*)s_rc.m_client,
                          XSignal(XGuiClient_errorOccurred_signal), rc_onError);
    }

    /* ---- 悬浮会话工具条（页根子控件, z 顶; 连接期浮现/断开隐藏,
     *     断开=「退出会话不退出应用」的 UI 入口, 2026-10-03）。吸附
     *     参照锚定视图区宿主控件(attachViewHost, 2026-10-29): 宿主
     *     Move/Resize/Show/Hide 由框架条内 30ms 跟随轮询自动重贴,
     *     页面不再手写/定时同步附着矩形。 ---- */
    s_rc.m_sessionBar = XRemoteSessionBar_create(s_rc.m_root, 0);
    if (s_rc.m_sessionBar) {
        XRemoteSessionBar_setClient(s_rc.m_sessionBar, s_rc.m_client);
        XRemoteSessionBar_attachViewHost(s_rc.m_sessionBar, s_rc.m_viewHost);
        XWidget_hide((XWidget*)s_rc.m_sessionBar); /* 未连接: 隐藏。 */
    }

    /* ---- 分割条接线（框架 XSplitter）：把手贴缘命中让位 + 两槽。
     *     收起态列零宽、把手贴右缘——桌面 CSD 改尺寸带会吞掉贴缘命中
     *     件（唯一展开入口），声明 HitEdgeBand 让装饰层边缘带让位
     *     （对标导航面板同款处置）。 ---- */
    s_rc.m_colW = RC_COL_W;
    s_rc.m_colCollapsed = false;
    {
        XSplitterHandle* h = XSplitter_handle(s_rc.m_splitter, 0);
        if (h)
            XWidget_setAttribute((XWidget*)h,
                                 XWidgetAttribute_HitEdgeBand, true);
    }
    XObject_connect_2((XObject*)s_rc.m_splitter,
                      (size_t)XSplitter_handleClicked_signal(NULL, 0, 0),
                      rc_splitHandleClickedSlot);
    XObject_connect_2((XObject*)s_rc.m_splitter,
                      (size_t)XSplitter_splitterMoved_signal(NULL, 0, 0),
                      rc_splitMovedSlot);

    /* ---- 页面布局装配（2026-10-17 布局容器化: 页内不再手写坐标,
     *     几何全部由盒式布局协商; 装配式参照 xgui_window_demo 页根
     *     布局——内容段 setStretch 铺满, 固定高条目贴边）。 ---- */
    /* 视图区宿主垂直布局: 镜像视图单条目伸缩铺满（1:1 定径时布局按
     * 最值约束放行, 溢出仍经祖先矩形链裁剪）。 */
    XBoxLayout_init(&s_rc.m_layView, XBoxLayoutDirection_TopToBottom);
    XLayout_setSpacing((XLayout*)&s_rc.m_layView, 0);
    XLayout_setContentsMargins((XLayout*)&s_rc.m_layView, 0, 0, 0, 0);
    if (s_rc.m_client)
        XBoxLayout_addWidget(&s_rc.m_layView, (XWidget*)s_rc.m_client);
    XBoxLayout_setStretch(&s_rc.m_layView, 0, 1);
    XWidget_setLayout(s_rc.m_viewHost, (XLayout*)&s_rc.m_layView);
    /* 控制列垂直布局: 实时统计块置顶（2026-10-03 裁定「选中的信息放到
     * 首行」——贴底时右半被 FPS 悬浮层盖住）, 其后标题/状态行/配置
     * 表单/联调辅助; 行距 8、顶缘 8 对齐旧 adapt 纵向节奏。 */
    XBoxLayout_init(&s_rc.m_layCol, XBoxLayoutDirection_TopToBottom);
    XLayout_setSpacing((XLayout*)&s_rc.m_layCol, 8);
    XLayout_setContentsMargins((XLayout*)&s_rc.m_layCol, 0, 8, 0, 0);
    if (s_rc.m_statsLabel)
        XBoxLayout_addWidget(&s_rc.m_layCol, (XWidget*)s_rc.m_statsLabel);
    if (s_rc.m_titleLabel)
        XBoxLayout_addWidget(&s_rc.m_layCol, (XWidget*)s_rc.m_titleLabel);
    if (s_rc.m_stateLabel)
        XBoxLayout_addWidget(&s_rc.m_layCol, (XWidget*)s_rc.m_stateLabel);
    rc_addCapRow(&s_rc.m_layRowIp, "IP", 28, 4, &s_rc.m_capIp,
                 (XWidget*)s_rc.m_hostEdit);
    rc_addCapRow(&s_rc.m_layRowPort,
                 "\xE7\xAB\xAF\xE5\x8F\xA3", 32, 0, &s_rc.m_capPort, /* 端口 */
                 (XWidget*)s_rc.m_portEdit);
    /* 连接/断开按钮行: 定宽并排左贴（旧装配: 88px 步进）, 行尾伸缩
     * 空白吸收余量——qGeomCalc 会把行内富余均匀摊进条目空档, 无空白
     * 则按钮间距被撑开（与旧装配不符）。 */
    XBoxLayout_init(&s_rc.m_layRowBtn, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_rc.m_layRowBtn, 8);
    XBoxLayout_addWidget(&s_rc.m_layRowBtn, (XWidget*)s_rc.m_connectBtn);
    XBoxLayout_addWidget(&s_rc.m_layRowBtn, (XWidget*)s_rc.m_disconnectBtn);
    XBoxLayout_addStretch(&s_rc.m_layRowBtn, 1);
    XBoxLayout_addLayout(&s_rc.m_layCol, (XLayout*)&s_rc.m_layRowBtn);
    rc_addCapRow(&s_rc.m_layRowProfile,
                 "\xE6\xA1\xA3\xE4\xBD\x8D", 32, 4,                  /* 档位 */
                 &s_rc.m_capProfile, (XWidget*)s_rc.m_profileCombo);
    /* TLS+UDP 开关行: TLS 定宽 96, UDP 伸缩占行内余宽 148（旧装配同排
     * 右段; 96+8+148=252 恰满, 无需行尾空白）。 */
    XBoxLayout_init(&s_rc.m_layRowTls, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_rc.m_layRowTls, 8);
    XBoxLayout_addWidget(&s_rc.m_layRowTls, (XWidget*)s_rc.m_tlsCheck);
    XBoxLayout_addWidget(&s_rc.m_layRowTls, (XWidget*)s_rc.m_udpCheck);
    XBoxLayout_setStretch(&s_rc.m_layRowTls, 1, 1);
    XBoxLayout_addLayout(&s_rc.m_layCol, (XLayout*)&s_rc.m_layRowTls);
    rc_addCapRow(&s_rc.m_layRowAuth,
                 "\xE8\xAE\xA4\xE8\xAF\x81", 32, 4,                  /* 认证 */
                 &s_rc.m_capAuth, (XWidget*)s_rc.m_authCombo);
    rc_addCapRow(&s_rc.m_layRowPwd,
                 "\xE5\x8F\xA3\xE4\xBB\xA4", 32, 4,                  /* 口令 */
                 &s_rc.m_capPassword, (XWidget*)s_rc.m_passwordEdit);
    if (s_rc.m_touchBtn)
        XBoxLayout_addWidget(&s_rc.m_layCol, (XWidget*)s_rc.m_touchBtn);
    if (s_rc.m_touchLabel)
        XBoxLayout_addWidget(&s_rc.m_layCol, (XWidget*)s_rc.m_touchLabel);
    /* 列尾伸缩空白: 吸收列高富余并钉住内容节奏——qGeomCalc 把主轴
     * 富余均匀摊进条目空档(含链首), 无空白则 8px 行距被均匀撑大、
     * 统计块离开列顶(与旧 adapt 顶置口径不符)。 */
    XBoxLayout_addStretch(&s_rc.m_layCol, 1);
    /* 控制列容器: 列宽交框架分割条管理（拖拽可调, 意图由
     * rc_applySplitSizes 按 px 重申）——此处不设定宽（定宽会把分割条
     * 的页几何钳死, 拖拽失效）; 列内垂直布局挂容器——容器几何随分割
     * 条落位后内部自动级联激活。 */
    if (s_rc.m_col) {
        XWidget_setMinimumSize((XWidget*)s_rc.m_col, 0, 0);
        XWidget_setMaximumSize((XWidget*)s_rc.m_col, XWIDGET_MAX_SIZE,
                               XWIDGET_MAX_SIZE);
        XWidget_setLayout(s_rc.m_col, (XLayout*)&s_rc.m_layCol);
    }
    /* 页根水平布局: 单条目=框架分割条（其内页序=[视图区|控制列],
     * 把手居两页之间分隔）; 右缘留 8px——旧 adapt 横向节奏
     * (colX=rootW-colW-8) 的布局化等价。 */
    XBoxLayout_init(&s_rc.m_layRoot, XBoxLayoutDirection_LeftToRight);
    XLayout_setSpacing((XLayout*)&s_rc.m_layRoot, 0);
    XLayout_setContentsMargins((XLayout*)&s_rc.m_layRoot, 0, 0, 8, 0);
    XBoxLayout_addWidget(&s_rc.m_layRoot, (XWidget*)s_rc.m_splitter);
    XBoxLayout_setStretch(&s_rc.m_layRoot, 0, 1); /* 分割条吃掉全部余宽。 */
    XWidget_setLayout(s_rc.m_root, (XLayout*)&s_rc.m_layRoot);

    /* ---- 虚拟键盘接管（历史记录）: RC 页曾在此全局关断应用虚拟键盘
     *     单例的 autoPopup（「点编辑框自动弹键盘/点空白自动收起」失效,
     *     屏幕键盘唯一入口=悬浮会话工具条的「键盘」钮, 显式 popup/
     *     closePopup, 见 XRemoteSessionBar.c）。但全局关断导致键盘页等
     *     其余页面点击不弹（2026-10-03 用户反馈），已改为随页切换:
     *     见主文件 xgui_window_demo.c 的 demo_switchPage——进入远程客户
     *     端页(index==11)关断、离开恢复，本页装配期不再动单例状态。 ---- */

    /* ---- CLI 初始默认值预置（UI 主控; 不在此连接——自动连接经首帧
     *     autostart 钩子走同一条 UI 连接路径）。 */
    if (s_rcCli.host && s_rcCli.host[0])
        XLineEdit_setText(s_rc.m_hostEdit, s_rcCli.host);
    if (s_rcCli.port > 0 && s_rcCli.port <= 65535) {
        char portText[16];
        snprintf(portText, sizeof(portText), "%d", s_rcCli.port);
        XLineEdit_setText(s_rc.m_portEdit, portText);
    }
    if (s_rcCli.profile && strcmp(s_rcCli.profile, "resource") == 0)
        XComboBox_setCurrentIndex(s_rc.m_profileCombo, 1);
    else if (s_rcCli.profile && strcmp(s_rcCli.profile, "latency") == 0)
        XComboBox_setCurrentIndex(s_rc.m_profileCombo, 2);
    if (s_rcCli.tls)
        XAbstractButton_setChecked((XAbstractButton*)s_rc.m_tlsCheck, true);
    if (s_rcCli.auth && strcmp(s_rcCli.auth, "sha256") == 0)
        XComboBox_setCurrentIndex(s_rc.m_authCombo, 1);
    if (s_rcCli.password && s_rcCli.password[0])
        XLineEdit_setText(s_rc.m_passwordEdit, s_rcCli.password);
    s_rc.m_profile = rc_profileFromCombo();

    s_rc.m_ready = true;
    rc_refreshStateLabel();
    rc_refreshStatsLabel();

    /* ---- 统计/UDP 状态刷新定时器(2026-10-04 加法式): UDP 建链/回退无
     *      事件刷新口, 1s 周期轻刷统计区(未连接时空转近零成本)。
     *      [2026-10-20 退出段 UAF 根修] 定时器挂页根之下（随页根级联
     *      析构）：回调写页内统计标签，页控件一旦释放而定时器仍在跑，
     *      1s 周期回调即写悬垂标签 → 读取访问权限冲突（崩点
     *      XLabel_setText 读 self->m_text）。挂页根后定时器与标签同生
     *      共死，不可能再写已释放控件。 ---- */
    s_rc.m_statsTimer = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
    if (s_rc.m_statsTimer) {
        XTimer_setInterval(s_rc.m_statsTimer, 1000);
        XTimer_setTimerCallback(s_rc.m_statsTimer, rc_statsTimerCb);
        XTimer_setUserData(s_rc.m_statsTimer, NULL);
        XObject_setParent((XObject*)s_rc.m_statsTimer, (XObject*)s_rc.m_root);
        XTimer_start_base(s_rc.m_statsTimer);
    }

    /* ---- 基准采样定时器（XGUI_REMOTE_BENCH_STATS=1 才建; 延迟基准
     *      专用, 常规演示零开销）。 ---- */
    if (XSystem_environment("XGUI_REMOTE_BENCH_STATS")) {
        s_rc.m_benchTimer = XTimer_create_ex(XCLASS_DEFAULT_MEMORY_TYPE);
        if (s_rc.m_benchTimer) {
            XTimer_setInterval(s_rc.m_benchTimer, 250);
            XTimer_setTimerCallback(s_rc.m_benchTimer, rc_benchStatsCb);
            XTimer_setUserData(s_rc.m_benchTimer, NULL);
            XObject_setParent((XObject*)s_rc.m_benchTimer, (XObject*)s_rc.m_root);
            XTimer_start_base(s_rc.m_benchTimer);
        }
    }
    return s_rc.m_root;
}

/* ---- 框架分割条辅助（直接操作 s_rc 单例） ---- */

/** @brief 依当前档位重申分割条尺寸意图（列宽记忆/收起态）。
 *  @details 框架 setSizes=像素意图（按 contentLen=轴长−把手条带 归一落
 *           位），故意图之和必须等于 contentLen，否则每轮重申累积
 *           漂移；意图先钳到框架钳位区间之外沿（列宽≥列内容最小宽、
 *           视图区≥保底宽），避免框架二次钳位再打折。
 *           - 宽屏档：意图=[视图区余宽|列宽记忆]；收起态=[全长|0]
 *             （列页折叠位→零宽，把手贴右缘可点可展开）；
 *           - 竖屏档：意图=[视图区余高|列内容高]（列内容优先、视图
 *             区保底）。 */
static void rc_applySplitSizes(void)
{
    XSplitter* sp = s_rc.m_splitter;
    int total;
    int sizes[2];
    bool vertical;
    if (!sp) return;
    vertical = (XSplitter_orientation(sp) == XGuiOrientation_Vertical);
    total = vertical ? XWidget_height((XWidget*)sp)
                     : XWidget_width((XWidget*)sp);
    total -= XSplitter_handleWidth(sp); /* contentLen 口径。 */
    if (total < 1) return;
    if (vertical) {
        int colH = s_rc.m_col ? XWidget_sizeHint_base((XWidget*)s_rc.m_col).height
                              : 0;
        if (colH < 0) colH = 0;
        if (colH > total - RC_VIEW_MIN_H) colH = total - RC_VIEW_MIN_H;
        if (colH < 0) colH = 0;
        sizes[0] = total - colH;
        sizes[1] = colH;
    }
    else {
        int colW = s_rc.m_colW;
        int colMin = s_rc.m_col
                         ? XWidget_minimumSizeHint_base((XWidget*)s_rc.m_col).width
                         : 0;
        if (colMin < 1) colMin = 1;
        /* 列宽下限=列内容最小宽（表单可读），上限=视图区保底宽。 */
        if (colW < colMin) colW = colMin;
        if (colW > total - RC_VIEW_MIN_W) colW = total - RC_VIEW_MIN_W;
        if (colW < 0) colW = 0;
        if (s_rc.m_colCollapsed) {
            sizes[0] = total;
            sizes[1] = 0; /* 列页折叠（框架折叠位）→ 零宽。 */
        }
        else {
            sizes[0] = total - colW;
            sizes[1] = colW;
        }
    }
    XSplitter_setSizes(sp, sizes, 2);
}

/** @brief 置位/切换控制列收起态（框架折叠位落位：列零宽、把手贴缘）。 */
static void rc_splitSetCollapsed(bool collapsed)
{
    s_rc.m_colCollapsed = collapsed;
    if (!collapsed && s_rc.m_colW < 1) s_rc.m_colW = RC_COL_W;
    rc_applySplitSizes();
}

/** @brief 框架分割条把手点击（handleClicked 信号）：双击=收起/展开切换；
 *  空闲点击=仅收起态展开（对标导航面板口径——框架只发信号不内置折
 *  叠策略，列零宽/折叠位由本页落位）。 */
static void rc_splitHandleClickedSlot(XObject* receiver, XVarList* args)
{
    (void)receiver;
    if (!args) return;
    XVarList_args_2(args, int, index, int, doubleClick);
    (void)index;
    if (doubleClick) rc_splitSetCollapsed(!s_rc.m_colCollapsed);
    else if (s_rc.m_colCollapsed) rc_splitSetCollapsed(false);
}

/** @brief 框架分割条拖拽落位（splitterMoved 信号，仅真实拖拽触发）：记忆
 *  控制列宽（框架已按 getRange 钳位：下限=列内容最小宽、上限=视图区
 *  保底宽），供 resize 后按 px 意图重申——不记忆则每轮重申按旧意图
 *  把拖拽结果掰回（闪烁源）。 */
static void rc_splitMovedSlot(XObject* receiver, XVarList* args)
{
    int sizes[2] = {0, 0};
    (void)receiver;
    if (!args) return;
    XVarList_args_2(args, int, pos, int, index);
    (void)pos;
    (void)index;
    if (!s_rc.m_splitter) return;
    if (XSplitter_orientation(s_rc.m_splitter) == XGuiOrientation_Vertical)
        return; /* 竖屏单列档无列宽概念。 */
    XSplitter_sizes(s_rc.m_splitter, sizes, 2);
    if (sizes[1] > 0) {
        s_rc.m_colW = sizes[1];
        if (s_rc.m_colCollapsed) s_rc.m_colCollapsed = false;
    }
    else {
        /* 拖到零宽=框架 farMin 迟滞吸附折叠：记收起态，避免下次重申
         * 按记忆宽把列弹回（弹回=拖拽结果被覆盖）。 */
        s_rc.m_colCollapsed = true;
    }
}

/** @brief 套用指定档位的布局口径（越档时由 adapt 调用一次）。
 *  @details 宽屏档逐项恢复 build 装配段原定径（列定宽/字段 220/原行高）,
 *           保证桌面 1000x700 与装配现状逐像素同口径; 竖屏单列档则:
 *           - 页根水平布局翻转垂直单列——镜像视图居首吃余高、占位文本
 *             与信箱画面不再被压进窄条, 控制列跟在其下;
 *           - 分割条隐藏（单列下左右拖宽无意义, 6px magic 空白条目由
 *             setDirection 自动翻成横纵间隙, 条目顺序不变）;
 *           - 控制列解除定宽铺满全宽并补呼吸边距, 竖屏无分割条入口,
 *             进入前若整列处于收起态须强制展开, 否则表单永久不可达;
 *           - 字段列解除 220 定宽, 行内既有伸缩因子把余宽让给字段,
 *             400 宽下行内不再留大片尾空白;
 *           - 可点击控件（按钮/下拉/复选框）统一抬到 RC_TOUCH_H 触控
 *             目标; IP/端口/口令编辑框维持 24 原高——单列档纵轴预算
 *             紧张（列内容高 ≈530）, 再抬会把视图区压剩不足百像素。 */
static void rc_applyLayoutTier(bool stack)
{
    int hBtn;
    int hCombo;
    int hCheck;
    int hTouch;
    XWidget* fields[5];
    int i;

    /* 分割条方向: 宽屏档=水平（视图区|控制列左右分栏），竖屏档=垂直
     * （视图区在上、控制列在下）——页序不变，换向由框架 setOrientation
     * 承担（把手方向光标/绘制随之切换）；竖屏档把手宽置 0 即无把手
     * （单列下上下拖分无意义，对标导航面板紧凑档口径）。 */
    if (s_rc.m_splitter) {
        XSplitter_setOrientation(s_rc.m_splitter,
                                 stack ? XGuiOrientation_Vertical
                                       : XGuiOrientation_Horizontal);
        XSplitter_setHandleWidth(s_rc.m_splitter, stack ? 0 : RC_SPLIT_W);
    }
    /* 视图区主轴保底（拖拽区间由框架 getRange 按 smartMin 钳定；竖屏
     * 档视图区保底高=列内容不被压没的前提）。 */
    if (s_rc.m_viewHost) {
        if (stack) XWidget_setMinimumSize(s_rc.m_viewHost, 0, RC_VIEW_MIN_H);
        else XWidget_setMinimumSize(s_rc.m_viewHost, RC_VIEW_MIN_W, 0);
    }
    if (s_rc.m_col) {
        /* 列宽/列高一律交框架分割条管理（定宽会把页几何钳死，拖拽失
         * 效）；竖屏档强制展开（单列下表单不可达即死态）。 */
        if (stack && s_rc.m_colCollapsed) s_rc.m_colCollapsed = false;
        XWidget_setMinimumSize(s_rc.m_col, 0, 0);
        XWidget_setMaximumSize(s_rc.m_col, XWIDGET_MAX_SIZE, XWIDGET_MAX_SIZE);
        XLayout_setContentsMargins((XLayout*)&s_rc.m_layCol,
                                    stack ? 8 : 0, 8, stack ? 8 : 0, 0);
    }

    fields[0] = (XWidget*)s_rc.m_hostEdit;
    fields[1] = (XWidget*)s_rc.m_portEdit;
    fields[2] = (XWidget*)s_rc.m_profileCombo;
    fields[3] = (XWidget*)s_rc.m_authCombo;
    fields[4] = (XWidget*)s_rc.m_passwordEdit;
    for (i = 0; i < (int)(sizeof(fields) / sizeof(fields[0])); ++i) {
        if (!fields[i]) continue;
        if (stack) {
            XWidget_setMinimumSize(fields[i], 0, 0);
            XWidget_setMaximumSize(fields[i], XWIDGET_MAX_SIZE,
                                   XWIDGET_MAX_SIZE);
        }
        else {
            XWidget_setFixedWidth(fields[i], 220);
        }
    }

    hBtn   = stack ? RC_TOUCH_H : 28;
    hCombo = stack ? RC_TOUCH_H : 26;
    hCheck = stack ? RC_TOUCH_H : 24;
    hTouch = stack ? RC_TOUCH_H : 32;
    if (s_rc.m_connectBtn)
        XWidget_setFixedHeight((XWidget*)s_rc.m_connectBtn, hBtn);
    if (s_rc.m_disconnectBtn)
        XWidget_setFixedHeight((XWidget*)s_rc.m_disconnectBtn, hBtn);
    if (s_rc.m_profileCombo)
        XWidget_setFixedHeight((XWidget*)s_rc.m_profileCombo, hCombo);
    if (s_rc.m_authCombo)
        XWidget_setFixedHeight((XWidget*)s_rc.m_authCombo, hCombo);
    if (s_rc.m_tlsCheck)
        XWidget_setFixedHeight((XWidget*)s_rc.m_tlsCheck, hCheck);
    if (s_rc.m_udpCheck)
        XWidget_setFixedHeight((XWidget*)s_rc.m_udpCheck, hCheck);
    if (s_rc.m_touchBtn)
        XWidget_setFixedHeight((XWidget*)s_rc.m_touchBtn, hTouch);
    /* 会话条视图区跟随已下沉框架(attachViewHost 锚定轮询, 2026-10-29):
     * 跨档重排后宿主几何一变即被跟随拍重贴, 此处不再手动同步。 */
}

/** @brief 自适应重排（xgui_demo_pages.h 契约）：宽度分档唯一入口。
 *  @details [2026-10-17 布局容器化] 页内手写坐标排布已全部删除, 几何由
 *           页根盒式布局协商; [2026-10-25 竖屏分档] 在此按页根有效宽
 *           分档（主文件 demo_layout_content 在切页/resize/startup/
 *           停靠全路径的几何分配之后调用本函数, 根尺寸保证新鲜）:
 *           - 宽屏档（≥RC_STACK_MAX_W）: 框架分割条水平分栏——视图区|
 *             把手|控制列, 桌面 1000x700 视觉零变化;
 *           - 竖屏单列档（<RC_STACK_MAX_W, 手机 ≈400 逻辑宽）: 分割条
 *             转垂直（视图区在上、控制列在下铺全宽, 把手宽置 0 无把
 *             手）+ 触控目标抬 RC_TOUCH_H, 见 rc_applyLayoutTier。
 *           档位留档 m_stackLayout, 未越档时只重申分割条尺寸意图（列
 *           宽记忆/收起态, 按 px 落位不随窗等比漂移）; 宽 0（几何未
 *           分配）时等下一轮有效宽再套档。 */
void demo_page_remote_client_adapt(XWidget* page)
{
    int w;
    bool stack;
    if (!s_rc.m_ready || !s_rc.m_root) return;
    if (page && page != s_rc.m_root) return;
    w = XWidget_width(s_rc.m_root);
    if (w <= 0) return;
    stack = w < RC_STACK_MAX_W;
    if (stack != s_rc.m_stackLayout) {
        s_rc.m_stackLayout = stack;
        rc_applyLayoutTier(stack);
        /* 档位切换改了视图区/控制列的主轴约束 → 页根布局度量缓存作废,
         * 显式重激活一次（否则跨档瞬间分割条仍按旧最小宽撑出页根）。 */
        XLayout_activate((XLayout*)&s_rc.m_layRoot);
    }
    /* 每轮重申分割条尺寸意图（列宽记忆/收起态）——框架 setSizes 为
     * 像素语义, 不重申则窗口缩放时列宽按比例漂移。 */
    rc_applySplitSizes();
}

/* ==================== 首帧自动连接（--remote-client 预置） ============= */

void demo_page_remote_client_autostart(void)
{
    static int s_retry = 0;
    if (!s_rc.m_ready || !s_rcCli.enabled) return; /* 未预置: 零开销。 */
    if (!s_rc.m_client) {
        /* 控件树未就绪/创建失败: ~1s(60fps 口径)后如实放弃（不静默）。 */
        if (++s_retry > 60) {
            rc_report("远程客户端自动连接失败(客户端控件未就绪)");
            s_rcCli.enabled = false;
        }
        return;
    }
    s_rcCli.enabled = false; /* 终态: 只发一次（重试由会话自动重连承载）。 */
    rc_connectSlot(NULL, NULL);
}

/* ==================== 退出清理 ==================== */

/* ---- 定时器随页可见性启停（2026-10-20 退出段 UAF 根修）----
 * 本页两个定时器的回调都会写页内控件（统计标签 / 基准采样输出）。
 * 页面切离后其控件可能已失效，而定时器仍以 1s/250ms 周期被事件循环
 * 派发 → 回调写已释放控件 → 读取访问权限冲突（崩点
 * XLabel_setText 读 self->m_text，self=已释放 XLabel）。
 * 口径：定时器只在「本页为当前页」时运行（demo_switchPage 在
 * 切离/切入本页时调 pause/resume）。 */
static void rc_pauseTimers(void)
{
    if (s_rc.m_timersPaused) return;
    if (s_rc.m_statsTimer) XTimer_stop_base(s_rc.m_statsTimer);
    if (s_rc.m_benchTimer) XTimer_stop_base(s_rc.m_benchTimer);
    s_rc.m_timersPaused = true;
}

static void rc_resumeTimers(void)
{
    if (!s_rc.m_timersPaused) return;
    if (s_rc.m_statsTimer) XTimer_start_base(s_rc.m_statsTimer);
    if (s_rc.m_benchTimer) XTimer_start_base(s_rc.m_benchTimer);
    s_rc.m_timersPaused = false;
}

void demo_page_remote_client_pause(void)
{
    rc_pauseTimers();
}

void demo_page_remote_client_resume(void)
{
    rc_resumeTimers();
}

void demo_page_remote_client_shutdown(void)
{
    /* 先停本页自有定时器：回调会写页内统计标签，而页控件随窗口级联
     * 析构释放——定时器不摘即在窗口拆除后仍被派发，回调写已释放标签
     * 即崩（2026-10-20 根修）。定时器已挂页根之下（随页根级联析构），
     * 此处只停表并置空指针，不得 XClassDelete（否则与级联析构重复
     * 释放）。 */
    if (s_rc.m_statsTimer) {
        XTimer_stop_base(s_rc.m_statsTimer);
        s_rc.m_statsTimer = NULL;
    }
    if (s_rc.m_benchTimer) {
        XTimer_stop_base(s_rc.m_benchTimer);
        s_rc.m_benchTimer = NULL;
    }
    s_rc.m_timersPaused = true;
    if (!s_rc.m_client) return;
    s_rc.m_shuttingDown = true; /* 断链信号将到达, 此后状态只留静态副本。 */
    /* 悬浮条先解绑（信号连接持有本页/客户端借用, 随后客户端
     * deleteLater——先断链防析构窗口期悬垂回调, 2026-10-03）。 */
    if (s_rc.m_sessionBar)
        XRemoteSessionBar_setClient(s_rc.m_sessionBar, NULL);
    XGuiClient_disconnectFromServer(s_rc.m_client); /* BYE(NORMAL) 干净断链。 */
    XGuiClient_deleteLater((XObject*)s_rc.m_client); /* 仓库约定延迟释放;
                                             * 窗口级联析构先行时,
                                             * XObject_deinit 清挂起事件,
                                             * 两序皆安全。 */
    s_rc.m_client = NULL;
}

/* ==================== autotest ==================== */

/** @brief 远程客户端页自测（非阻塞; 不做真实网络演练）。 */
int demo_page_remote_client_autotest(XWidget* page)
{
    int failures = 0;
#define RC_EXPECT(cond, what) \
    do { if (cond) XPrintf("XGuiAutoTest: [PASS] %s\n", what); \
         else { XPrintf("XGuiAutoTest: [FAIL] %s\n", what); ++failures; } } while (0)

    if (!page || !s_rc.m_ready || page != s_rc.m_root)
        return -1;

    /* ---- 控件登记完整 ---- */
    RC_EXPECT(s_rc.m_hostEdit && s_rc.m_portEdit && s_rc.m_profileCombo &&
              s_rc.m_tlsCheck && s_rc.m_authCombo && s_rc.m_passwordEdit &&
              s_rc.m_connectBtn && s_rc.m_disconnectBtn && s_rc.m_touchBtn &&
              s_rc.m_touchLabel && s_rc.m_statsLabel && s_rc.m_stateLabel &&
              s_rc.m_client && s_rc.m_viewHost && s_rc.m_sessionBar,
              "远程客户端页: 配置/反馈控件全部登记(含视图宿主+悬浮条)");

    /* ---- RS-d 布局: 镜像视图入页面容器 + 悬浮条初始隐藏 ---- */
    RC_EXPECT(XObject_parent((XObject*)s_rc.m_client) ==
                  (XObject*)s_rc.m_viewHost,
              "远程客户端页: 镜像视图父挂视图区宿主(进页面容器)");
    RC_EXPECT(!XWidget_isVisible((XWidget*)s_rc.m_sessionBar) &&
                  !XRemoteSessionBar_isExpanded(s_rc.m_sessionBar) &&
                  XRemoteSessionBar_client(s_rc.m_sessionBar) == s_rc.m_client,
              "远程客户端页: 悬浮条初始隐藏收起且已绑定客户端");
    RC_EXPECT(XRemoteSessionBar_disconnectButton(s_rc.m_sessionBar) != NULL,
              "远程客户端页: 悬浮条断开按钮就位(连上后退出会话入口)");
    /* 「模拟触摸」按钮可达性: 布局容器化后不再断言页内坐标（几何由
     * 布局协商, 旧断言 XWidget_x>=视图区宽随之失效）——改为断言控件
     * 可见、挂控制列容器、且布局协商出的尺寸有效(>0)。 */
    RC_EXPECT(XWidget_isVisible((XWidget*)s_rc.m_touchBtn) &&
                  XObject_parent((XObject*)s_rc.m_touchBtn) ==
                      (XObject*)s_rc.m_col &&
                  XWidget_width((XWidget*)s_rc.m_touchBtn) > 0 &&
                  XWidget_height((XWidget*)s_rc.m_touchBtn) > 0,
              "远程客户端页: 模拟触摸按钮可见挂列且尺寸有效(可达)");

    /* ---- 框架分割条装配（2026-10-31 迁移: 自造分割条退役, 分栏由
     *     框架 XSplitter 承担——两页 + 把手部件就位即契约成立）。 ---- */
    RC_EXPECT(s_rc.m_splitter &&
                  XSplitter_count(s_rc.m_splitter) == 2 &&
                  XSplitter_widget(s_rc.m_splitter, 0) == s_rc.m_viewHost &&
                  XSplitter_widget(s_rc.m_splitter, 1) == s_rc.m_col,
              "远程客户端页: 框架分割条就位(视图区|控制列两页)");
    RC_EXPECT(s_rc.m_splitter &&
                  XSplitter_handle(s_rc.m_splitter, 0) != NULL,
              "远程客户端页: 分割条把手部件就位(拖拽/双击收展入口)");

    /* ---- 初始默认值 ---- */
    RC_EXPECT(strcmp(XLineEdit_text(s_rc.m_hostEdit), "127.0.0.1") == 0,
              "远程客户端页: 默认 IP 127.0.0.1");
    RC_EXPECT(strcmp(XLineEdit_text(s_rc.m_portEdit), "46000") == 0,
              "远程客户端页: 默认端口 46000");
    RC_EXPECT(XGuiClient_state(s_rc.m_client) ==
                  XGUI_REMOTE_STATE_DISCONNECTED,
              "远程客户端页: 初始未连接");

    /* ---- 端口定版门控: 空/超界拒连（不静默） ---- */
    {
        char saved[16];
        snprintf(saved, sizeof(saved), "%s", XLineEdit_text(s_rc.m_portEdit));
        XLineEdit_setText(s_rc.m_portEdit, "99999");
        rc_connectSlot(NULL, NULL);
        RC_EXPECT(strstr(s_rc.m_lastStatus,
                         "\xE7\xAB\xAF\xE5\x8F\xA3\xE9\x9D\x9E\xE6\xB3\x95")
                  != NULL, /* 端口非法 */
                  "远程客户端页: 非法端口拒连(不静默)");
        XLineEdit_setText(s_rc.m_portEdit, saved);
    }

    /* ---- 统计 API: 扩展统计可读回且重连计数初始为 0 ---- */
    {
        XGuiRemoteStatsExtended st;
        XGuiClient_statisticsExtended(s_rc.m_client, &st);
        RC_EXPECT(st.reconnectCount == 0 && st.updateCount == 0 &&
                  st.rttMs == 0,
                  "远程客户端页: statisticsExtended 初始计数全零");
    }

    /* ---- 模拟触摸槽: 未连接时直发为无操作(门控), 计数照走 UI 路径 ---- */
    {
        int before = s_rc.m_touchCount;
        rc_touchSlot(NULL, NULL);
        RC_EXPECT(s_rc.m_touchCount == before + 1,
                  "远程客户端页: 模拟触摸点击计数 +1(无会话门控不崩)");
        RC_EXPECT(strstr(s_rc.m_lastStatus, "\xE6\xA8\xA1\xE6\x8B\x9F\xE8\xA7\xA6"
                         "\xE6\x91\xB8") != NULL, /* 模拟触摸 */
                  "远程客户端页: 模拟触摸反馈文本已更新");
    }

    /* ---- 档位槽: 未连接时 requestProfileId 为无操作(门控), 不崩 ---- */
    {
        XComboBox_setCurrentIndex(s_rc.m_profileCombo, 1);
        rc_profileSlot(NULL, NULL);
        RC_EXPECT(s_rc.m_profile == XGUI_REMOTE_PROFILE_RESOURCE,
                  "远程客户端页: 档位切换 resource 生效(待连接后协商)");
        XComboBox_setCurrentIndex(s_rc.m_profileCombo, 0);
        rc_profileSlot(NULL, NULL);
        RC_EXPECT(s_rc.m_profile == XGUI_REMOTE_PROFILE_PERFORMANCE,
                  "远程客户端页: 档位切回 performance");
    }

#undef RC_EXPECT
    XPrintf("XGuiAutoTest: 远程客户端设置页 %s\n",
            failures == 0 ? "PASS" : "FAIL");
    return failures;
}

#else /* 裁剪: 契约桩（符号常在, 主文件可无条件链接） */

XWidget* demo_page_remote_client_build(XWidget* parent,
                                       DemoPageStatusFn status, void* user)
{
    (void)parent; (void)status; (void)user;
    XPrintf("XGuiAutoTest: [FAIL] 远程客户端页依赖 XGuiRemote/控件被裁剪，"
            "无法构建\n");
    return (XWidget*)0;
}

int demo_page_remote_client_autotest(XWidget* page)
{
    (void)page;
    XPrintf("XGuiAutoTest: [FAIL] 远程客户端页被裁剪，无法自测\n");
    return -1;
}

#endif /* XGUI_REMOTE_ON && 控件段 */
