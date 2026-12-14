/**
 * @file       XSolenoidValve.c
 * @brief      电磁阀设备抽象实现。
 * @details    [2026-12-06 XIoData 第 4 代] 只依赖通道组（XIoDataGroup）
 *             与点 role：动作出口写经 XIoDataGroup_writeBool 受理（返回
 *             请求号），落定经组 writeFinished(reqId, status, nativeError)
 *             按请求号对回后走原完成路径（None 口径推断到位 / 在途失败判
 *             故障）；到位反馈读点值（限位可信度经 XIoDataGroup_isGood
 *             问询——陈旧判定本体在通道组，本类不再自带任何判陈旧定时器），
 *             数据与质量变化经组 blockUpdated / qualityChanged 主动感知。
 *             **完成永远晚于写调用返回**（全异步契约）：受理与完成分离，
 *             没有「同步链路当场落定」的特判，进程内假链路与真实总线对
 *             本类完全一个样。阀位状态机 + 在途动作监督定时器（动作超时
 *             守护，非判陈旧用途，保留）+ 双限位矛盾检测全部在本文件。
 *             信号槽遵守框架红线：槽经 connect 订阅组信号（Direct +
 *             RawReceiver，同第 4 代各设备惯用法），槽内按块 id / 请求号
 *             过滤本阀关注点。
 */
#include "XSolenoidValve.h"

#if XINDUSTRY_ON && XSOLENOID_VALVE_ON

#include <string.h>
#include "XMemory.h"
#include "XVarList.h"

/* ==================== 内部辅助 ==================== */

#define XSOLENOIDVALVE_DEFAULT_TIMEOUT_MS 5000u

/* 订阅槽前向声明：内部解挂函数的断开坐标需要引用 */
static void VXSolenoidValve_onWriteFinished(XObject* receiver, XVarList* args);
static void VXSolenoidValve_onBlockUpdated(XObject* receiver, XVarList* args);
static void VXSolenoidValve_onQualityChanged(XObject* receiver, XVarList* args);

static void valve_setState(XSolenoidValve* valve, XSolenoidValveState state)
{
    if (valve->m_state == state) return;
    valve->m_state = state;
    XSolenoidValve_stateChanged_signal(valve, state);
}

static void valve_stopGuard(XSolenoidValve* valve)
{
    if (valve->m_guardTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)valve, valve->m_guardTimer);
        valve->m_guardTimer = XTIMER_INVALID_ID;
    }
}

static void valve_startGuard(XSolenoidValve* valve)
{
    if (valve->m_timeoutMs == 0u) return;
    valve->m_guardTimer = XObject_startTimer((XObject*)valve,
                                                valve->m_timeoutMs,
                                                XTimerType_CoarseTimer);
    if (valve->m_guardTimer == XTIMER_INVALID_ID) {
        /* 监督资源启动失败：无法保证在途动作可收敛，按工业安全侧判故障 */
        XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_Internal);
        valve_setState(valve, XSolenoidValveState_Fault);
    }
}

/* 到位收敛：停监督、落稳态并按方向发 opened/closed */
static void valve_arrive(XSolenoidValve* valve, XSolenoidValveState state)
{
    valve_stopGuard(valve);
    if (valve->m_state == state) return;
    valve->m_state = state;
    XSolenoidValve_stateChanged_signal(valve, state);
    if (state == XSolenoidValveState_Open)
        XSolenoidValve_opened_signal(valve);
    else if (state == XSolenoidValveState_Closed)
        XSolenoidValve_closed_signal(valve);
}

static void valve_fault(XSolenoidValve* valve, XSolenoidValveError error)
{
    valve_stopGuard(valve);
    XSolenoidValve_errorOccurred_signal(valve, (int)error);
    valve_setState(valve, XSolenoidValveState_Fault);
}

/**
 * @brief 读一个限位点（质量门 + 点值）。
 * @param valve 阀（提供通道组）。
 * @param pt 限位点；可为 NULL。
 * @param active 输出点值。
 * @return 限位当前可信且值为真返回 true；不可信返回 false 不动 active。
 * @note 陈旧/离线判定本体在通道组（质量按块判）：质量非 Good 的限位按
 *       「取不到数据」处理——位置视为丢失/未到位，不拿过期快照驱动状态机。
 */
static bool valve_readLimit(const XSolenoidValve* valve, const XIoPoint* pt,
                            bool* active)
{
    uint16_t role;

    if (!valve->m_group || !pt) return false;
    role = XIoPoint_role(pt);
    if (!XIoDataGroup_isGood(valve->m_group, role)) return false;
    return XIoDataGroup_valueBool(valve->m_group, role, active);
}

/* 重读双限位并重定位阀位：反馈变化/质量变化/挂接播种共用的唯一判定路径 */
static void valve_reevaluate(XSolenoidValve* valve)
{
    bool openActive = false;
    bool closeActive = false;
    bool openOk = false;
    bool closeOk = false;

    if (valve->m_feedbackMode != XSolenoidValveFeedbackMode_DualLimit)
        return;
    if (!valve->m_group) return;
    openOk = valve_readLimit(valve, valve->m_openLimitPt, &openActive);
    closeOk = valve_readLimit(valve, valve->m_closeLimitPt, &closeActive);

    if (openOk && closeOk && openActive && closeActive) {
        valve_fault(valve, XSolenoidValveError_LimitContradiction);
        return;
    }
    if (openOk && openActive) {
        valve_arrive(valve, XSolenoidValveState_Open);
        return;
    }
    if (closeOk && closeActive) {
        valve_arrive(valve, XSolenoidValveState_Closed);
        return;
    }
    /* 双限位均无效：在途动作交监督定时器收敛；稳态位置视为丢失 */
    if (valve->m_state == XSolenoidValveState_Open ||
        valve->m_state == XSolenoidValveState_Closed)
        valve_setState(valve, XSolenoidValveState_Unknown);
}

/* 反馈所在块是否为本阀关注块（限位数据/质量变化的过滤条件） */
static bool valve_isFeedbackBlock(const XSolenoidValve* valve, uint16_t blockId)
{
    if (valve->m_openLimitPt &&
        XIoPoint_blockId(valve->m_openLimitPt) == blockId) return true;
    if (valve->m_closeLimitPt &&
        XIoPoint_blockId(valve->m_closeLimitPt) == blockId) return true;
    return false;
}

/* ==================== 内部解挂（deinit 与公开 detach 共用） ==================== */

static void valve_detachOutputInternal(XSolenoidValve* valve)
{
    if (!valve->m_group || !valve->m_outputPt) return;
    XObject_disconnect((XObject*)valve->m_group,
                         XSignal(XIoDataGroup_writeFinished_signal),
                         (XObject*)valve, VXSolenoidValve_onWriteFinished);
    valve->m_outputPt = NULL;
    valve->m_pendingReq = 0u;
    valve->m_group = NULL;
}

static bool valve_detachFeedbackInternal(XSolenoidValve* valve)
{
    bool detached = false;
    if (!valve->m_group) return false;
    if (valve->m_openLimitPt || valve->m_closeLimitPt) {
        XObject_disconnect((XObject*)valve->m_group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)valve, VXSolenoidValve_onBlockUpdated);
        XObject_disconnect((XObject*)valve->m_group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)valve, VXSolenoidValve_onQualityChanged);
        valve->m_openLimitPt = NULL;
        valve->m_closeLimitPt = NULL;
        detached = true;
    }
    if (!valve->m_outputPt) valve->m_group = NULL; /* 出口也未挂：彻底解组。 */
    return detached;
}

/* ==================== 组信号槽（经 connect 连接，receiver=阀） ==================== */

/**
 * @brief 组写落定槽：按请求号对回在途写，走原完成路径。
 * @param receiver 连接的接收者（即本阀）；**不是** 组，禁止直接强转。
 * @param args 信号参数（uint32_t reqId, int status, int32_t nativeError）。
 * @return 无。
 * @note 请求号对不上（别的设备发的、或本阀已换新命令）的落定直接忽略。
 *       在途动作已被超时收口（状态 Fault）时的迟到落定同样静默——None
 *       口径只在 Opening/Closing 上推进到位。
 */
static void VXSolenoidValve_onWriteFinished(XObject* receiver, XVarList* args)
{
    XSolenoidValve* valve;
    uint32_t reqId;
    int status;
    int32_t nativeError;
    bool ok;

    if (!receiver || !args) return;
    valve = (XSolenoidValve*)receiver;
    XVarList_args_3(args, uint32_t, reqIdArg, int, statusArg, int32_t, errArg);
    reqId = reqIdArg;
    status = statusArg;
    nativeError = errArg;
    (void)nativeError;
    if (!valve->m_outputPt) return;
    if (valve->m_pendingReq == 0u || reqId != valve->m_pendingReq) return;
    valve->m_pendingReq = 0u;

    ok = (status == (int)XIoStatus_Ok);
    if (!ok) {
        /* 写落定失败只在在途动作上判故障；稳态下仅上报不动状态 */
        if (valve->m_state == XSolenoidValveState_Opening ||
            valve->m_state == XSolenoidValveState_Closing)
            valve_fault(valve, XSolenoidValveError_WriteFailed);
        else
            XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_WriteFailed);
        return;
    }
    /* None 口径：出口落定成功即推断到位；DualLimit 口径等待限位数据 */
    if (valve->m_feedbackMode == XSolenoidValveFeedbackMode_None) {
        if (valve->m_state == XSolenoidValveState_Opening)
            valve_arrive(valve, XSolenoidValveState_Open);
        else if (valve->m_state == XSolenoidValveState_Closing)
            valve_arrive(valve, XSolenoidValveState_Closed);
    }
}

/**
 * @brief 组块更新槽：限位所在块有新数据时重读双限位。
 * @param receiver 连接的接收者（即本阀）；**不是**组，禁止直接强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 */
static void VXSolenoidValve_onBlockUpdated(XObject* receiver, XVarList* args)
{
    XSolenoidValve* valve;
    uint16_t blockId;

    if (!receiver || !args) return;
    valve = (XSolenoidValve*)receiver;
    XVarList_args_1(args, uint16_t, blockIdArg);
    blockId = blockIdArg;
    if (!valve_isFeedbackBlock(valve, blockId)) return;
    /* 统一重读双限位：到位、矛盾、位置丢失一条判定路径 */
    valve_reevaluate(valve);
}

/**
 * @brief 组质量变化槽：限位所在块掉线/恢复时重读双限位（安全侧收敛）。
 * @param receiver 连接的接收者（即本阀）。
 * @param args 信号参数（uint16_t blockId, int quality）。
 * @return 无。质量值不直接用：统一经 isGood 查询评估。
 */
static void VXSolenoidValve_onQualityChanged(XObject* receiver, XVarList* args)
{
    XSolenoidValve* valve;
    uint16_t blockId;
    int quality;

    if (!receiver || !args) return;
    valve = (XSolenoidValve*)receiver;
    XVarList_args_2(args, uint16_t, blockIdArg, int, qualityArg);
    blockId = blockIdArg;
    quality = qualityArg;
    (void)quality;
    if (!valve_isFeedbackBlock(valve, blockId)) return;
    valve_reevaluate(valve);
}

static void VXSolenoidValve_timerEvent(XObject* obj, XTimerEvent* event)
{
    XSolenoidValve* valve = (XSolenoidValve*)obj;
    XTimerId id;

    if (!valve || !event) return;
    id = XTimerEvent_timerId(event);
    XEvent_accept((XEvent*)event);   /* 首成员上行转换（XTimerEvent.m_base）。 */
    if (id == valve->m_guardTimer) {
        /* [触发即注销 2026-11-03] startTimer 注册的是重复型定时器：触发≠注销，
         * fd 槽与调度节点都存续到 killTimer 才释放。旧实现只把存储 id 置
         * INVALID ⇒ 后续 valve_stopGuard 因 id 失效杀不掉它 ⇒ **每次命令超时
         * 泄漏一个 fd**（fd 表 128 槽）。与串口服务/变频器设备的同源缺陷
         * 一并收口。 */
        XObject_killTimer((XObject*)valve, id);
        valve->m_guardTimer = XTIMER_INVALID_ID;
        XSolenoidValve_commandTimeout_signal(valve);
        valve_setState(valve, XSolenoidValveState_Fault);
        XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_Timeout);
        return;
    }
    /* 未知 id 交父类，不吞 */
    XClass_Parent(XObject, EXObject_TimerEvent,
                  void (*)(XObject*, XTimerEvent*))((XObject*)valve, event);
}

static void VXSolenoidValve_deinit(XObject* obj)
{
    XSolenoidValve* valve = (XSolenoidValve*)obj;

    if (!valve) return;
    valve_stopGuard(valve);
    valve_detachOutputInternal(valve);
    valve_detachFeedbackInternal(valve);
    XClass_Deinit_Parent(XObject, obj);
}

/* ==================== 虚函数表初始化（单例） ==================== */

XVtable* XSolenoidValve_class_init(void)
{
    XVTABLE_INIT_DEFAULT(XSolenoidValve)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXSolenoidValve_timerEvent);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXSolenoidValve_deinit);
    return XVTABLE_DEFAULT;
}

/* ==================== 构造函数 ==================== */

void XSolenoidValve_init(XSolenoidValve* obj)
{
    if (!obj) return;
    XMemset(obj, 0, sizeof(XSolenoidValve));
    XObject_init((XObject*)obj);
    XClassSetVtable(obj, XSolenoidValve);
    obj->m_group = NULL;
    obj->m_outputPt = NULL;
    obj->m_openLimitPt = NULL;
    obj->m_closeLimitPt = NULL;
    obj->m_feedbackMode = XSolenoidValveFeedbackMode_None;
    obj->m_state = XSolenoidValveState_Unknown;
    obj->m_timeoutMs = XSOLENOIDVALVE_DEFAULT_TIMEOUT_MS;
    obj->m_guardTimer = XTIMER_INVALID_ID;
    obj->m_pendingReq = 0u;
}

XSolenoidValve* XSolenoidValve_create(void)
{
    XSolenoidValve* obj = (XSolenoidValve*)XMemory_calloc(1, sizeof(XSolenoidValve), XCLASS_DEFAULT_MEMORY_TYPE);
    if (!obj) return NULL;
    XSolenoidValve_init(obj);
    Set_Class_IsHeap(obj, true);
    return obj;
}

/* ==================== 装配 ==================== */

bool XSolenoidValve_attachOutput(XSolenoidValve* valve, XIoDataGroup* group,
                                 XIoPoint* outputPt)
{
    XConnection* conn;

    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (!group || !outputPt) return false;
    if (valve->m_group == group && valve->m_outputPt == outputPt) return true;
    valve_detachOutputInternal(valve);
    valve->m_group = group;
    valve->m_outputPt = outputPt;
    valve->m_pendingReq = 0u;
    conn = XObject_connect((XObject*)group,
                             XSignal(XIoDataGroup_writeFinished_signal),
                             (XObject*)valve, VXSolenoidValve_onWriteFinished,
                             XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!conn) {
        valve->m_group = NULL;
        valve->m_outputPt = NULL;
        return false;
    }
    valve_setState(valve, XSolenoidValveState_Unknown);
    return true;
}

bool XSolenoidValve_attachFeedback_2(XSolenoidValve* valve, XIoDataGroup* group,
                                     XIoPoint* openLimitPt, XIoPoint* closeLimitPt)
{
    bool attached = false;
    XConnection* conn1;
    XConnection* conn2;

    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (!group || (!openLimitPt && !closeLimitPt)) return false;
    valve_detachFeedbackInternal(valve);
    valve->m_group = group;
    conn1 = XObject_connect((XObject*)group,
                              XSignal(XIoDataGroup_blockUpdated_signal),
                              (XObject*)valve, VXSolenoidValve_onBlockUpdated,
                              XConnectionType_Direct | XConnectionType_RawReceiver);
    conn2 = NULL;
    if (conn1) {
        conn2 = XObject_connect((XObject*)group,
                                  XSignal(XIoDataGroup_qualityChanged_signal),
                                  (XObject*)valve, VXSolenoidValve_onQualityChanged,
                                  XConnectionType_Direct | XConnectionType_RawReceiver);
    }
    if (!conn1 || !conn2) {
        /* 任一订阅失败：整组退订，阀不保留半挂接状态 */
        XObject_disconnect((XObject*)group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)valve, VXSolenoidValve_onBlockUpdated);
        XObject_disconnect((XObject*)group,
                             XSignal(XIoDataGroup_qualityChanged_signal),
                             (XObject*)valve, VXSolenoidValve_onQualityChanged);
        if (!valve->m_outputPt) valve->m_group = NULL;
        return false;
    }
    if (openLimitPt) {
        valve->m_openLimitPt = openLimitPt;
        attached = true;
    }
    if (closeLimitPt) {
        valve->m_closeLimitPt = closeLimitPt;
        attached = true;
    }
    if (attached)
        valve_reevaluate(valve);   /* 播种：按点快照落初始阀位（纯内存读） */
    return attached;
}

bool XSolenoidValve_detachOutput(XSolenoidValve* valve)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (!valve->m_group || !valve->m_outputPt) return false;
    valve_detachOutputInternal(valve);
    return true;
}

bool XSolenoidValve_detachFeedback(XSolenoidValve* valve)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    return valve_detachFeedbackInternal(valve);
}

/* ==================== 配置 ==================== */

bool XSolenoidValve_setFeedbackMode(XSolenoidValve* valve,
                                    XSolenoidValveFeedbackMode mode)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (mode != XSolenoidValveFeedbackMode_None &&
        mode != XSolenoidValveFeedbackMode_DualLimit)
        return false;
    valve->m_feedbackMode = mode;
    return true;
}

XSolenoidValveFeedbackMode XSolenoidValve_feedbackMode(const XSolenoidValve* valve)
{
    if (!valve) return XSolenoidValveFeedbackMode_None;
    return valve->m_feedbackMode;
}

bool XSolenoidValve_setTimeoutMs(XSolenoidValve* valve, uint32_t timeoutMs)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    valve->m_timeoutMs = timeoutMs;
    return true;
}

uint32_t XSolenoidValve_timeoutMs(const XSolenoidValve* valve)
{
    if (!valve) return 0u;
    return valve->m_timeoutMs;
}

/* ==================== 动作 ==================== */

/**
 * @brief 驱动动作出口（open/close 共用）：受理即返回请求号，落定经信号。
 * @param valve 阀（出口已挂接、已落在途态、监督已挂）。
 * @param on true=开阀，false=关阀。
 * @return 受理 true（请求号已记，等 writeFinished 对回）；被当场拒绝 false
 *         （已发 WriteRejected 并判 Fault）。
 * @note 受理与完成分离（全异步契约）：写调用返回时落定**尚未**发生——
 *       没有「同步链路当场落定」的特判，状态机只按信号推进。
 */
static bool valve_driveOutput(XSolenoidValve* valve, bool on)
{
    uint32_t req;

    req = XIoDataGroup_writeBool(valve->m_group,
                                    XIoPoint_role(valve->m_outputPt), on);
    if (req == 0u) {
        valve_stopGuard(valve);
        XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_WriteRejected);
        valve_setState(valve, XSolenoidValveState_Fault);
        return false;
    }
    valve->m_pendingReq = req;
    return true;
}

bool XSolenoidValve_open(XSolenoidValve* valve)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (!valve->m_group || !valve->m_outputPt) {
        XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_NotAttached);
        return false;
    }
    if (valve->m_state == XSolenoidValveState_Open) return true;
    /* 先落在途态、先挂监督，再受理写请求；落定（无论多快）都在本调用栈
     * 退出后经信号到达，状态口径天然先于完成就绪 */
    valve_stopGuard(valve);
    valve_setState(valve, XSolenoidValveState_Opening);
    valve_startGuard(valve);
    if (valve->m_state == XSolenoidValveState_Fault)
        return false;   /* startGuard 失败已判故障 */
    return valve_driveOutput(valve, true);
}

bool XSolenoidValve_close(XSolenoidValve* valve)
{
    if (ISNULL(valve, "XSolenoidValve")) return false;
    if (!valve->m_group || !valve->m_outputPt) {
        XSolenoidValve_errorOccurred_signal(valve, XSolenoidValveError_NotAttached);
        return false;
    }
    if (valve->m_state == XSolenoidValveState_Closed) return true;
    valve_stopGuard(valve);
    valve_setState(valve, XSolenoidValveState_Closing);
    valve_startGuard(valve);
    if (valve->m_state == XSolenoidValveState_Fault)
        return false;
    return valve_driveOutput(valve, false);
}

/* ==================== 查询 ==================== */

XSolenoidValveState XSolenoidValve_state(const XSolenoidValve* valve)
{
    if (!valve) return XSolenoidValveState_Unknown;
    return valve->m_state;
}

bool XSolenoidValve_isFullyOpen(const XSolenoidValve* valve)
{
    return XSolenoidValve_state(valve) == XSolenoidValveState_Open;
}

bool XSolenoidValve_isFullyClosed(const XSolenoidValve* valve)
{
    return XSolenoidValve_state(valve) == XSolenoidValveState_Closed;
}

/* ==================== 信号 ==================== */

void* XSolenoidValve_stateChanged_signal(XSolenoidValve* valve,
                                         XSolenoidValveState state)
{
    XEmitSignal(valve, XSolenoidValve_stateChanged_signal,
                XVarList_Create(XVar(XSolenoidValveState, state)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XSolenoidValve_opened_signal(XSolenoidValve* valve)
{
    XEmitSignal(valve, XSolenoidValve_opened_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XSolenoidValve_closed_signal(XSolenoidValve* valve)
{
    XEmitSignal(valve, XSolenoidValve_closed_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XSolenoidValve_commandTimeout_signal(XSolenoidValve* valve)
{
    XEmitSignal(valve, XSolenoidValve_commandTimeout_signal, NULL, NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

void* XSolenoidValve_errorOccurred_signal(XSolenoidValve* valve, int error)
{
    XEmitSignal(valve, XSolenoidValve_errorOccurred_signal,
                XVarList_Create(XVar(int, error)), NULL, NULL,
                XEVENT_PRIORITY_NORMAL);
}

#endif /* XINDUSTRY_ON && XSOLENOID_VALVE_ON */
