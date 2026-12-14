/**
 * @file       XVfdDevice.c
 * @brief      变频器抽象父类实现（通道点驱动）。
 * @details    [2026-12-06 XIoData 第 4 代] 本文件实现：
 *               1) 装配：XVfdDevice_mount = XIoAssembly_mount（块、点、调度
 *                  一次装完）+ 按 role 把声明表里的点绑进语义槽（参数点
 *                  role = XVFD_PARAM_ROLE_BASE + paramId，经组 pointAt 直取）；
 *               2) 数据进：订阅组 blockUpdated（按块），槽里过滤「块里有
 *                  我的语义槽」的点，把点的工程值交 DecodePoint 虚槽
 *                  （基类做通用遥测回填，品牌重写消化状态字等特有语义）；
 *               3) 控制出：写动作经组 writeInt32/writeBool 发出（返回请求号），
 *                  请求号登记在文件内在途表里；订阅组 writeFinished 按请求号
 *                  对回，走 ActionWriteDone 虚槽分派（缺省=单写动作收口）。
 *                  全异步：受理与完成分离，完成一定晚于写调用返回，监督
 *                  定时器在写请求受理之后再 arm；
 *               4) 参数：readParam = 对参数点所在块发异步读，等 readFinished
 *                  (该请求号) 后从点读出原始码发 paramReadDone；writeParam =
 *                  写参数点，writeFinished 后发 paramWriteDone；
 *               5) 质量：快照有效性由块质量决定（XIoDataGroup_quality），
 *                  本层不再自设陈旧定时判断；setStaleMs 转调组的
 *                  setStaleMs（0 = 恢复块声明基线）；
 *               6) 节拍：快照发布定时器（脏标记消费）+ 动作监督定时器。
 *             本文件只依赖 Industry/XIoData：不出现任何 XModbus/链路/编帧
 *             符号，协议细节全部在品牌声明表与品牌子类中。
 */
#include "XVfdDevice.h"
#include "XMemory.h"
#if XVFD_ON
#if XVFD_DEVICE_ON

#include "XVfdDevice_Protected.h"
#include "XVarList.h"
#include "XEvent.h"
#include "XDateTime.h"
#include "XTimer.h"
#include <string.h>
#include <stdlib.h>   /* getenv：XHSF_VFD_TRACE 诊断门控 */

/** @brief 快照发布周期缺省值（毫秒）。 */
#define XVFD_DEFAULT_STATUS_INTERVAL_MS 200u
/** @brief 写落定监督超时缺省值（毫秒）。 */
#define XVFD_DEFAULT_ACTION_TIMEOUT_MS 2000u
/**
 * @brief 电机额定转速缺省值（rpm；最大频率处的转速）。
 * @details 1440rpm@50Hz 是 4 极异步电机的额定点（同步 1500rpm 减去额定转差），
 *          现场绝大多数风机/泵都落在这个点附近。品牌 init 可覆盖（如从
 *          P1.05 读得后 setRatedRpm）。0 = 未配置（换算时回落本值）。
 */
#define XVFD_DEFAULT_RATED_RPM 1440.0

/**
 * @brief 在途请求登记表容量。
 * @details 一台设备同时挂在途上的写 = 一个动作序列的步数（CiA402 启动最多
 *          6 步 + 给定），外加异步参数读；乘以总线上挂的设备数，64 足够。
 *          满表是异常配置（几十台设备同一拍全部下发动作），此时 fail-closed：
 *          拒绝受理让上层立刻看到失败，而不是让动作悬到监督超时。
 */
#define XVFD_PENDING_CAP 64

/* 定时器事件槽（定义在文件后半，类初始化处需取其地址）。 */
static void VXVfdDevice_timerEvent(XObject* obj, XTimerEvent* event);

/* ==================== 内部工具 ==================== */

/**
 * @brief 角色是否合法（语义角色域；参数点 role 在此域之外）。
 * @param role 角色值。
 * @return 合法返回 true。
 */
static bool xvfdRoleValid(int role)
{
    return (role > (int)XVfdRole_None && role < (int)XVfdRole_Count);
}

/**
 * @brief 取语义槽（角色 → 槽；O(1) 数组下标）。
 * @param dev 设备实例；不能为 NULL。
 * @param role 角色。
 * @return 槽指针；未绑定返回 NULL。
 */
static XVfdSlot* xvfdSlot(XVfdDevice* dev, int role)
{
    if (!dev || !xvfdRoleValid(role)) return NULL;
    if (!dev->m_slots[role].m_point) return NULL;
    return &dev->m_slots[role];
}

/* ==================== 在途请求登记（请求号 → 设备） ==================== */
/*
 * [为什么需要这张表] 第 4 代的完成信号 writeFinished/readFinished 只带
 * 请求号，不带 role、也不带发送者。一台通道组上可能挂多台变频器设备，
 * A 设备写的落定会广播进所有设备的槽——不按请求号对回就会认错。请求号
 * 无法记进 XVfdDevice 结构体（公开结构体已定稿、不得加成员），故放文件内
 * 静态登记表：单线程事件循环下无并发问题；detach/析构时把该设备的条目
 * 全部摘除，防止悬垂设备指针。
 */

/**
 * @brief 在途请求条目。
 */
typedef struct XvfdPendingReq {
    uint32_t m_reqId;       /**< 组请求号（0 = 空槽；组保证受理号非 0）。 */
    XVfdDevice* m_dev;      /**< 发起设备（借用）。 */
    XIoPoint* m_point;      /**< 写动作的目标点（借用；参数读写为 NULL）。 */
    uint16_t m_paramId;     /**< 参数读写的描述表下标（其余为 0）。 */
    uint8_t m_isParamWrite; /**< 1 = 参数写落定（走 paramWriteDone 收口）。 */
    uint8_t m_isRead;       /**< 1 = 显式读（走 paramReadDone 收口）。 */
} XvfdPendingReq;

/** @brief 在途请求登记表（文件内静态；单线程事件循环，无锁）。 */
static XvfdPendingReq s_xvfdPending[XVFD_PENDING_CAP];

/**
 * @brief 登记一笔在途请求。
 * @param dev 设备实例；不能为 NULL。
 * @param reqId 组请求号（非 0）。
 * @param point 写动作目标点（可 NULL）。
 * @param paramId 参数下标（非参数请求传 0）。
 * @param isParamWrite 是否参数写。
 * @param isRead 是否显式读。
 * @return 登记成功返回 true；表满返回 false（调用方应 fail-closed）。
 */
static bool xvfdPendingAdd(XVfdDevice* dev, uint32_t reqId, XIoPoint* point,
                           uint16_t paramId, bool isParamWrite, bool isRead)
{
    int i;
    if (!dev || reqId == 0) return false;
    for (i = 0; i < XVFD_PENDING_CAP; ++i) {
        XvfdPendingReq* slot = &s_xvfdPending[i];
        if (slot->m_reqId != 0) continue;
        slot->m_reqId = reqId;
        slot->m_dev = dev;
        slot->m_point = point;
        slot->m_paramId = paramId;
        slot->m_isParamWrite = isParamWrite ? 1u : 0u;
        slot->m_isRead = isRead ? 1u : 0u;
        return true;
    }
    return false;
}

/**
 * @brief 按请求号取出并摘除登记条目。
 * @param reqId 组请求号。
 * @param outEntry 输出条目副本；不能为 NULL。
 * @return 命中返回 true；无此请求号（别人的请求/已摘除）返回 false。
 */
static bool xvfdPendingTake(uint32_t reqId, XvfdPendingReq* outEntry)
{
    int i;
    if (reqId == 0 || !outEntry) return false;
    for (i = 0; i < XVFD_PENDING_CAP; ++i) {
        XvfdPendingReq* slot = &s_xvfdPending[i];
        if (slot->m_reqId != reqId) continue;
        *outEntry = *slot;
        memset(slot, 0, sizeof(*slot));
        return true;
    }
    return false;
}

/**
 * @brief 摘除某设备的全部在途登记（detach/析构时防悬垂指针）。
 * @param dev 设备实例；可为 NULL（NULL 无操作）。
 * @return 无。
 */
static void xvfdPendingDropDev(XVfdDevice* dev)
{
    int i;
    if (!dev) return;
    for (i = 0; i < XVFD_PENDING_CAP; ++i) {
        XvfdPendingReq* slot = &s_xvfdPending[i];
        if (slot->m_reqId != 0 && slot->m_dev == dev) {
            memset(slot, 0, sizeof(*slot));
        }
    }
}

/* ==================== 语义规格合成 ==================== */

/*
 * [为什么合成] 第 4 代里原生编码（类型/符号/除率）与地址都在品牌声明表
 * （XIoTable）的数据描述里，语义槽的 XVfdPointSpec 只剩 role/tag/div/caps
 * 四个纯语义字段；mount 只拿到声明表，拿不到品牌的 XVfdPointSpec 表。
 * 而品牌子类的 DecodePoint 虚槽仍按 spec->m_role 分派（spec 为 NULL 会把
 * 解码整个掐死），故对每个绑定的 role 合成一份最小规格（role 本身 + 空
 * div/tag/caps）。内容只依赖 role ⇒ 多设备实例共享同一份静态数组安全。
 * div 的旧消费者（基类标度换算）已随第 4 代删除——标度在 XIoCodec 一处。
 */
static XVfdPointSpec s_xvfdSynthSpecs[XVFD_ROLE_CAP];

/* 编译期断言（C99 无 _Static_assert，用负数组长度 typedef）：合成规格表按
 * XVFD_ROLE_CAP 开口、按 role（< XVfdRole_Count）下标 ⇒ 容量必须盖住角色总数。
 * 不匹配时 typedef 报 C2118/C2148，在编译期拦住而不是运行期越界。 */
typedef XVfdPointSpec XvfdSynthSpecRow[XVFD_ROLE_CAP];
typedef char XvfdRoleCapAssert[(sizeof(XvfdSynthSpecRow) >=
                                sizeof(XVfdPointSpec) * (size_t)XVfdRole_Count) ? 1 : -1];

/**
 * @brief 取（并惰性初始化）某角色的合成语义规格。
 * @param role 语义角色。
 * @return 规格指针（静态存储，禁释放）；非法角色返回 NULL。
 */
static const XVfdPointSpec* xvfdSynthSpec(int role)
{
    if (!xvfdRoleValid(role)) return NULL;
    if (s_xvfdSynthSpecs[role].m_role != (uint16_t)role) {
        memset(&s_xvfdSynthSpecs[role], 0, sizeof(XVfdPointSpec));
        s_xvfdSynthSpecs[role].m_role = (uint16_t)role;
    }
    return &s_xvfdSynthSpecs[role];
}

/**
 * @brief 启动/重启快照发布定时器。
 * @param dev 设备实例；不能为 NULL。
 * @return 无。
 */
static void xvfdStatusTimerStart(XVfdDevice* dev)
{
    if (!dev) return;
    if (dev->m_statusTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)dev, dev->m_statusTimer);
        dev->m_statusTimer = XTIMER_INVALID_ID;
    }
    dev->m_statusTimer = XObject_startTimer((XObject*)dev,
        (uint64_t)dev->m_statusIntervalMs, XTimerType_CoarseTimer);
}

/* ==================== 数据进：组信号槽 ==================== */

/**
 * @brief 解码一个语义槽：把点的工程值交 DecodePoint 虚槽。
 * @param dev 设备实例；不能为 NULL。
 * @param slot 语义槽（须已绑定）。
 * @return 无。
 * @note [口径变化] 虚槽的 raw 参数现在是**点的工程值**（整数视图）——标度
 *       已由声明表的数据描述在 XIoCodec 一处完成，设备层不再做「原生值 ÷
 *       div」。小数字段的 double 精度由 decodePoint_base 直接从点取。
 */
static void xvfdDecodeSlot(XVfdDevice* dev, XVfdSlot* slot)
{
    XIoPoint* point;
    int32_t value = 0;
    if (!dev || !slot || !slot->m_point) return;
    point = slot->m_point;
    if (!XIoPoint_hasValue(point)) return;
    if (XIoPoint_valueIsNumeric(point))
        value = XVariant_toInt32(XIoPoint_value_const(point));
    XClassGetVirtualFunc(dev, EXVfdDevice_DecodePoint,
        void (*)(XVfdDevice*, const XVfdPointSpec*, int32_t))(dev, slot->m_spec, value);
}

/**
 * @brief 组 blockUpdated 槽：过滤「块里有我的语义槽」的点，逐槽解码。
 * @param receiver 连接的接收者（即本设备）；**不是**组，禁止按组强转。
 * @param args 信号参数（uint16_t blockId）。
 * @return 无。
 * @note 第 4 代按块订阅：一拍数据到齐只发一次，槽里过滤块 id 再读点。
 *       68 个语义槽的指针比较是亚微秒级，不值得再建块 → 槽索引。
 */
static void xvfdOnBlockUpdated(XObject* receiver, XVarList* args)
{
    XVfdDevice* dev = (XVfdDevice*)receiver;
    uint16_t blockId;
    int role;
    if (!dev || !args) return;
    /* 手动解包（不用 XVarList_args_N：它展开成「const T const」双限定符，
     * MSVC C 模式报 C4114——XModbusLink.c 同款纪律）。 */
    XVarList_start(args);
    blockId = XVarList_arg(args, uint16_t);
    for (role = (int)XVfdRole_None + 1; role < (int)XVfdRole_Count; ++role) {
        XVfdSlot* slot = &dev->m_slots[role];
        if (!slot->m_point) continue;
        if (XIoPoint_blockId(slot->m_point) != blockId) continue;
        xvfdDecodeSlot(dev, slot);
    }
}

/* 前向声明：参数写落定信号定义在本文件后段（信号区）。 */
void* XVfdDevice_paramWriteDone_signal(XVfdDevice* dev, uint16_t paramId, bool ok);

/**
 * @brief 组 writeFinished 槽：按请求号对回在途登记，分派落定。
 * @param receiver 连接的接收者（即本设备）；**不是**组。
 * @param args 信号参数（uint32_t reqId, int status, int32_t nativeError）。
 * @return 无。
 * @note 请求号不在登记表里的落定（别的设备发出的、或本设备已 detach 的）
 *       直接忽略。动作已收口（超时）后的迟到落定静默丢弃——对齐旧口径
 *       「无动作在途的写落定不惊动任何人」。
 */
static void xvfdOnWriteFinished(XObject* receiver, XVarList* args)
{
    XVfdDevice* dev;
    XvfdPendingReq entry;
    uint32_t reqIdArg;
    int statusArg;
    int32_t errArg;
    bool ok;
    if (!args) return;
    /* 手动解包（同 xvfdOnBlockUpdated：不用 XVarList_args_N，见其注释）。 */
    XVarList_start(args);
    reqIdArg = XVarList_arg(args, uint32_t);
    statusArg = XVarList_arg(args, int);
    errArg = XVarList_arg(args, int32_t);
    if (!xvfdPendingTake(reqIdArg, &entry)) return;
    dev = entry.m_dev;
    if (!dev || !dev->m_group) return;   /* 已解挂（防御；detach 已清登记）。 */
    /* [诊断 XHSF_VFD_TRACE] 写落定到达（动作在途与否都打）：现场"每个动作
     * 都要等满超时才放开"的唯一分水岭就是这条有没有到。 */
    {
        const char* tr = getenv("XHSF_VFD_TRACE");
        if (tr && tr[0] && tr[0] != '0')
            XPrintf("[vfd] writeFinished req=%u status=%d err=%ld busy=%d\n",
                    (unsigned)reqIdArg, statusArg, (long)errArg, (int)dev->m_busy);
    }
    ok = (statusArg == (int)XIoStatus_Ok);
    if (!dev->m_busy) return;
    if (entry.m_isParamWrite) {
        XVfdDevice_finishAction(dev, ok);
        XVfdDevice_paramWriteDone_signal(dev, entry.m_paramId, ok);
        return;
    }
    XClassGetVirtualFunc(dev, EXVfdDevice_ActionWriteDone,
        void (*)(XVfdDevice*, XIoPoint*, bool))(dev, entry.m_point, ok);
}

/**
 * @brief 组 readFinished 槽：参数读落定 → 从点读原始码 → paramReadDone。
 * @param receiver 连接的接收者（即本设备）；**不是**组。
 * @param args 信号参数（uint32_t reqId, int status）。
 * @return 无。
 * @note 成功时组先发 blockUpdated（点已更新）再发 readFinished ⇒ 此刻读点
 *       拿到的就是本次应答解码出的原始码（参数点声明无标度：值 = 原始码）。
 */
static void xvfdOnReadFinished(XObject* receiver, XVarList* args)
{
    XVfdDevice* dev;
    XvfdPendingReq entry;
    XIoPoint* point;
    uint32_t reqIdArg;
    int statusArg;
    int32_t raw = 0;
    bool ok;
    if (!args) return;
    /* 手动解包（同 xvfdOnBlockUpdated：不用 XVarList_args_N，见其注释）。 */
    XVarList_start(args);
    reqIdArg = XVarList_arg(args, uint32_t);
    statusArg = XVarList_arg(args, int);
    if (!xvfdPendingTake(reqIdArg, &entry)) return;
    dev = entry.m_dev;
    if (!dev) return;
    ok = (statusArg == (int)XIoStatus_Ok);
    point = XVfdDevice_paramPoint(dev, entry.m_paramId);
    if (ok && point) {
        if (XIoPoint_valueIsNumeric(point))
            raw = XVariant_toInt32(XIoPoint_value_const(point));
    } else {
        ok = false;   /* 点没了（参数点被摘除）= 没读到，不编造。 */
    }
    XVfdDevice_paramReadDone_signal(dev, entry.m_paramId, ok ? raw : 0, ok);
}

/* ==================== 缺省虚函数实现 ==================== */

/**
 * @brief DecodePoint 缺省实现：通用遥测回填。
 * @param dev 设备实例。
 * @param spec 点规格。
 * @param raw 工程值（整数视图）。
 * @return 无。
 */
static void VXVfdDevice_DecodePoint(XVfdDevice* dev, const XVfdPointSpec* spec, int32_t raw)
{
    XVfdDevice_decodePoint_base(dev, spec, raw);
}

/**
 * @brief ActionWriteDone 缺省实现：单写动作收口。
 * @param dev 设备实例。
 * @param point 落定的点（未用）。
 * @param ok 是否成功。
 * @return 无。
 */
static void VXVfdDevice_ActionWriteDone(XVfdDevice* dev, XIoPoint* point, bool ok)
{
    (void)point;
    if (!dev) return;
    XVfdDevice_finishAction(dev, ok);
}

/**
 * @brief ActionTimerExpired 缺省实现：动作监督超时 → 失败收口。
 * @param dev 设备实例。
 * @return 无。
 */
static void VXVfdDevice_ActionTimerExpired(XVfdDevice* dev)
{
    if (!dev) return;
    if (!dev->m_busy) return;
    dev->m_lastError = XVfdError_Timeout;
    XVfdDevice_emitError(dev, "动作监督超时：写落定未在超时内返回");
    XVfdDevice_finishAction(dev, false);
}

/**
 * @brief 置 NotSupported 的公共实现。
 * @param dev 设备实例。
 * @return 恒 false。
 */
static bool xvfdNotSupported(XVfdDevice* dev)
{
    if (dev) dev->m_lastError = XVfdError_NotSupported;
    return false;
}

static bool VXVfdDevice_Start(XVfdDevice* dev, bool reverse) { (void)reverse; return xvfdNotSupported(dev); }
static bool VXVfdDevice_Stop(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_FreeStop(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_QuickStop(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_Jog(XVfdDevice* dev, bool reverse) { (void)reverse; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetFrequency(XVfdDevice* dev, double hz) { (void)hz; return xvfdNotSupported(dev); }
/**
 * @brief 缺省「带给定启动/点动」：先写给定、再发命令（尽力而为）。
 * @details [第 4 代限制] 全异步契约下第一笔写的完成必晚于调用返回 ⇒ 第二笔
 *          的 beginAction 必然撞上设备级单飞闸。仅在品牌未重载本虚槽时走到
 *          这里——此时它表现为「设备忙」拒绝（fail-closed），不会错发命令；
 *          多步序列应由品牌子类在同一 busy 周期内推进（M512 已实现）。
 */
static bool VXVfdDevice_StartWithGiven(XVfdDevice* dev, XVfdOperation op,
                                       bool reverse, double hz)
{
    if (!dev) return false;
    if (op != XVfdOperation_Start && op != XVfdOperation_Jog) {
        dev->m_lastError = XVfdError_InvalidParam;
        return false;
    }
    if (hz > 0.0 && !XVfdDevice_setFrequency(dev, hz)) return false;
    return (op == XVfdOperation_Start) ? XVfdDevice_start(dev, reverse)
                                       : XVfdDevice_jog(dev, reverse);
}

bool XVfdDevice_startWithGiven(XVfdDevice* dev, XVfdOperation op, bool reverse,
                               double hz)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable"))
        return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_StartWithGiven,
        bool (*)(XVfdDevice*, XVfdOperation, bool, double))(dev, op, reverse, hz);
}

/**
 * @brief 缺省「按转速调速」：rpm → Hz 后转调本类的 SetFrequency。
 * @param dev 设备。
 * @param rpm 目标转速（负值=反转方向给定，与频率给定负值同语义）。
 * @return 受理返回 true；无频率通道（SetFrequency 未实现）返回 false。
 * @details 多数品牌只有一个频率给定寄存器，没有独立转速给定。与其每个品牌
 *          各写一遍乘法，不如在基类按
 *              hz = rpm / ratedRpm × maxFreqHz
 *          换算后交给子类的 SetFrequency——子类的源校验、标度、写序全部
 *          复用，不会被绕过。有原生转速通道的品牌（ATV61）自行覆盖本虚槽。
 */
static bool VXVfdDevice_SetSpeedRpm(XVfdDevice* dev, int rpm)
{
    double rated;
    double base;
    double hz;
    if (!dev) return false;
    rated = (dev->m_ratedRpm > 0.0) ? dev->m_ratedRpm : XVFD_DEFAULT_RATED_RPM;
    base = (dev->m_maxFreqHz > 0.0) ? dev->m_maxFreqHz : 50.0;
    hz = (double)rpm / rated * base;
    /* 转调子类频率通道：未实现时它自己会报 NotSupported（不静默吞掉）。 */
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetFrequency,
        bool (*)(XVfdDevice*, double))(dev, hz);
}
static bool VXVfdDevice_SetAccelDecel(XVfdDevice* dev, int index, double accelS, double decelS)
{ (void)index; (void)accelS; (void)decelS; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SelectPresetSpeed(XVfdDevice* dev, int index)
{ (void)index; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetPresetSpeedHz(XVfdDevice* dev, int index, double hz)
{ (void)index; (void)hz; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetPidTarget(XVfdDevice* dev, double value)
{ (void)value; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetCommandSource(XVfdDevice* dev, int source)
{ (void)source; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetFrequencySource(XVfdDevice* dev, int source)
{ (void)source; return xvfdNotSupported(dev); }
static bool VXVfdDevice_ResetFault(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_SetDigitalOutput(XVfdDevice* dev, int index, bool on)
{ (void)index; (void)on; return xvfdNotSupported(dev); }
static bool VXVfdDevice_StartMotorTuning(XVfdDevice* dev, int mode)
{ (void)mode; return xvfdNotSupported(dev); }
static bool VXVfdDevice_FactoryReset(XVfdDevice* dev, int scope)
{ (void)scope; return xvfdNotSupported(dev); }
static bool VXVfdDevice_UnlockPassword(XVfdDevice* dev, uint32_t password)
{ (void)password; return xvfdNotSupported(dev); }
static bool VXVfdDevice_SaveParameters(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_ReadNameplate(XVfdDevice* dev) { return xvfdNotSupported(dev); }
static bool VXVfdDevice_ReadFaultHistory(XVfdDevice* dev) { return xvfdNotSupported(dev); }

/* ==================== 虚函数表 ==================== */

/**
 * @brief 析构：清在途登记后走父类链。
 * @param dev 设备实例；可为 NULL。
 * @return 无。
 * @note 在途登记里存着本设备指针，不清会悬垂（下一个同地址对象被误认）。
 */
static void VXVfdDevice_deinit(XVfdDevice* dev)
{
    if (!dev) return;
    xvfdPendingDropDev(dev);
    dev->m_params = NULL;
    dev->m_paramCount = 0;
    XClass_Deinit_Parent(XObject, (XObject*)dev);
}

XVtable* XVfdDevice_class_init(void)
{
    void* table[] = {
        VXVfdDevice_DecodePoint,
        VXVfdDevice_ActionWriteDone,
        VXVfdDevice_ActionTimerExpired,
        VXVfdDevice_Start, VXVfdDevice_Stop, VXVfdDevice_FreeStop, VXVfdDevice_QuickStop,
        VXVfdDevice_Jog, VXVfdDevice_SetFrequency, VXVfdDevice_SetSpeedRpm,
        VXVfdDevice_SetAccelDecel, VXVfdDevice_SelectPresetSpeed, VXVfdDevice_SetPresetSpeedHz,
        VXVfdDevice_SetPidTarget, VXVfdDevice_SetCommandSource, VXVfdDevice_SetFrequencySource,
        VXVfdDevice_ResetFault, VXVfdDevice_SetDigitalOutput, VXVfdDevice_StartMotorTuning,
        VXVfdDevice_FactoryReset, VXVfdDevice_UnlockPassword, VXVfdDevice_SaveParameters,
        XVfdDevice_readParam_base, XVfdDevice_writeParam_base,
        VXVfdDevice_ReadNameplate, VXVfdDevice_ReadFaultHistory,
        VXVfdDevice_StartWithGiven
    };
    XVTABLE_INIT_DEFAULT(XVfdDevice)
    XVTABLE_INHERIT_XCLASS(XObject);
    XVTABLE_OVERLOAD_DEFAULT(EXClass_Deinit, VXVfdDevice_deinit);
    XVTABLE_OVERLOAD_DEFAULT(EXObject_TimerEvent, VXVfdDevice_timerEvent);
    XVTABLE_ADD_FUNC_LIST_DEFAULT(table);
    XCLASS_SET_CLASS_NAME_DEFAULT("XVfdDevice");
    XCLASS_SHOW_SIZE_DEFAULT(XVfdDevice);
    return XVTABLE_DEFAULT;
}

/* ==================== 创建 / 初始化 ==================== */

XVfdDevice* XVfdDevice_create_ex(XMemoryType memory)
{
    XVfdDevice* dev = (XVfdDevice*)XMemory_malloc(sizeof(XVfdDevice), memory);
    if (!dev) return NULL;
    XVfdDevice_init(dev);
    Set_Class_Memory(dev, memory);
    Set_Class_IsHeap(dev, true);
    return dev;
}

void XVfdDevice_init(XVfdDevice* dev)
{
    if (!dev) return;
    XMemset(dev, 0, sizeof(XVfdDevice));
    XObject_init(&dev->m_class);
    XClassGetVtable(dev) = XVfdDevice_class_init();
    dev->m_statusIntervalMs = XVFD_DEFAULT_STATUS_INTERVAL_MS;
    dev->m_actionTimeoutMs = XVFD_DEFAULT_ACTION_TIMEOUT_MS;
    dev->m_ratedRpm = XVFD_DEFAULT_RATED_RPM;   /* 转速给定换算基准 */
    dev->m_statusTimer = XTIMER_INVALID_ID;
    dev->m_actionTimer = XTIMER_INVALID_ID;
    dev->m_lastError = XVfdError_OK;
    dev->m_op = XVfdOperation_None;
    dev->m_controlEnabled = true;   /* 控制闸缺省使能（历史行为不变） */
}

/* ==================== 装配 ==================== */

bool XVfdDevice_attach(XVfdDevice* dev, XIoDataGroup* group)
{
    XConnection* c1;
    XConnection* c2;
    XConnection* c3;
    if (!dev || !group) return false;
    if (dev->m_group) XVfdDevice_detach(dev);
    dev->m_group = group;
    c1 = XObject_connect((XObject*)group, XSignal(XIoDataGroup_blockUpdated_signal),
                           (XObject*)dev, xvfdOnBlockUpdated,
                           XConnectionType_Direct | XConnectionType_RawReceiver);
    c2 = XObject_connect((XObject*)group, XSignal(XIoDataGroup_writeFinished_signal),
                           (XObject*)dev, xvfdOnWriteFinished,
                           XConnectionType_Direct | XConnectionType_RawReceiver);
    c3 = XObject_connect((XObject*)group, XSignal(XIoDataGroup_readFinished_signal),
                           (XObject*)dev, xvfdOnReadFinished,
                           XConnectionType_Direct | XConnectionType_RawReceiver);
    if (!c1 || !c2 || !c3) {
        if (c1) {
            XObject_disconnect((XObject*)group,
                                 XSignal(XIoDataGroup_blockUpdated_signal),
                                 (XObject*)dev, xvfdOnBlockUpdated);
        }
        if (c2) {
            XObject_disconnect((XObject*)group,
                                 XSignal(XIoDataGroup_writeFinished_signal),
                                 (XObject*)dev, xvfdOnWriteFinished);
        }
        if (c3) {
            XObject_disconnect((XObject*)group,
                                 XSignal(XIoDataGroup_readFinished_signal),
                                 (XObject*)dev, xvfdOnReadFinished);
        }
        dev->m_group = NULL;
        return false;
    }
    xvfdPendingDropDev(dev);   /* 换组重挂：旧组的在途对回不再认领。 */
    xvfdStatusTimerStart(dev);
    return true;
}

void XVfdDevice_detach(XVfdDevice* dev)
{
    if (!dev) return;
    if (dev->m_group) {
        XObject_disconnect((XObject*)dev->m_group,
                             XSignal(XIoDataGroup_blockUpdated_signal),
                             (XObject*)dev, xvfdOnBlockUpdated);
        XObject_disconnect((XObject*)dev->m_group,
                             XSignal(XIoDataGroup_writeFinished_signal),
                             (XObject*)dev, xvfdOnWriteFinished);
        XObject_disconnect((XObject*)dev->m_group,
                             XSignal(XIoDataGroup_readFinished_signal),
                             (XObject*)dev, xvfdOnReadFinished);
        dev->m_group = NULL;
    }
    if (dev->m_statusTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)dev, dev->m_statusTimer);
        dev->m_statusTimer = XTIMER_INVALID_ID;
    }
    XVfdDevice_stopActionTimer(dev);
    xvfdPendingDropDev(dev);   /* 在途对回表摘除本设备：悬垂指针防线。 */
    XMemset(dev->m_slots, 0, sizeof(dev->m_slots));

    dev->m_boundCount = 0;
    dev->m_busy = false;
    dev->m_op = XVfdOperation_None;
}

bool XVfdDevice_isAttached(const XVfdDevice* dev)
{
    return dev ? (dev->m_group != NULL) : false;
}

XIoDataGroup* XVfdDevice_channelGroup(const XVfdDevice* dev)
{
    return dev ? dev->m_group : NULL;
}

bool XVfdDevice_mount(XVfdDevice* dev, XIoDataGroup* group, XIoLink* link,
                      const XIoTable* table)
{
    char err[160];
    int i;
    int role;
    if (!dev || !group || !link || !table) return false;
    /* 先校验声明表：装配失败会留下「登记了一半」的组，越早拦越好。 */
    if (!XIoTable_valid(table, err, sizeof(err))) {
        XPrintf("[vfd] mount: 声明表不自洽：%s\n", (err[0] ? err : "未知原因"));
        dev->m_lastError = XVfdError_InvalidParam;
        return false;
    }
    if (dev->m_group) XVfdDevice_detach(dev);
    if (!XIoAssembly_mount(group, link, table)) {
        dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    /* 绑语义槽：声明表里的语义点（role 在 XVfdPointRole 域内）逐点认领。
     * 参数点（role >= XVFD_PARAM_ROLE_BASE）不占语义槽：paramPoint 经组
     * pointAt 直取，这里无需登记。 */
    for (i = 0; i < table->m_pointCount; ++i) {
        const XIoPointSpec* ps = &table->m_points[i];
        XIoPoint* point;
        role = (int)ps->m_role;
        if (!xvfdRoleValid(role)) continue;
        point = XIoDataGroup_pointAt(group, ps->m_role);
        if (!point) continue;   /* 装配已成功仍取不到 = 防御性跳过。 */
        if (!dev->m_slots[role].m_point) ++dev->m_boundCount;
        dev->m_slots[role].m_spec = xvfdSynthSpec(role);
        dev->m_slots[role].m_point = point;
    }
    if (!XVfdDevice_attach(dev, group)) {
        /* 订阅失败：拆掉刚装上的表，保持组干净（调用方看到 false）。 */
        XIoAssembly_unmount(group);
        return false;
    }
    /* 播种：点若已有值（重挂到采集中的组）立即解码进快照，避免「绑定后
     * 等下一拍」。首拍未到的点 hasValue=false，解码自然跳过。 */
    for (role = (int)XVfdRole_None + 1; role < (int)XVfdRole_Count; ++role) {
        if (dev->m_slots[role].m_point) {
            xvfdDecodeSlot(dev, &dev->m_slots[role]);
        }
    }
    return true;
}

const XVfdPointSpec* XVfdDevice_spec(const XVfdDevice* dev, XVfdPointRole role)
{
    if (!dev || !xvfdRoleValid((int)role)) return NULL;
    return dev->m_slots[role].m_spec;
}

bool XVfdDevice_hasPoint(const XVfdDevice* dev, XVfdPointRole role)
{
    if (!dev || !xvfdRoleValid((int)role)) return false;
    return dev->m_slots[role].m_point != NULL;
}

XIoPoint* XVfdDevice_point(const XVfdDevice* dev, XVfdPointRole role)
{
    if (!dev || !xvfdRoleValid((int)role)) return NULL;
    return dev->m_slots[role].m_point;
}

int XVfdDevice_boundCount(const XVfdDevice* dev)
{
    return dev ? dev->m_boundCount : 0;
}


XIoPoint* XVfdDevice_paramPoint(const XVfdDevice* dev, uint16_t paramId)
{
    if (!dev || !dev->m_group) return NULL;
    /* 参数点在声明表里全部预声明（第 4 代）：role = 基址 + paramId，
     * 经组 pointAt 直取；描述表边界之外的下标不合法。 */
    if ((int)paramId >= dev->m_paramCount) return NULL;
    return XIoDataGroup_pointAt(dev->m_group,
                                   (uint16_t)(XVFD_PARAM_ROLE_BASE + paramId));
}

/* ==================== 状态与配置 ==================== */

uint32_t XVfdDevice_caps(const XVfdDevice* dev)
{
    return dev ? dev->m_caps : 0;
}

bool XVfdDevice_hasCapability(const XVfdDevice* dev, uint32_t cap)
{
    return dev ? (dev->m_caps & cap) != 0 : false;
}

const XVfdStatus* XVfdDevice_status_const(const XVfdDevice* dev)
{
    /* [2026-12-06 第 4 代] 快照「还新不新鲜」由通道组的**块质量**统一判定
     * （XIoDataGroup_quality / isGood：链路报数 = Good、超过
     * max(块基线, 周期×3) 没再成功 = Stale、链路报不可达 = Offline）。
     * 本层不再自设「距上次发布超过阈值就清掩码」的陈旧定时判断——那套
     * 假定「刷新节拍 = 发布节拍」，在 Modbus 轮转（一圈 = 组数 × 拍长）
     * 下必然误判，正是现场「变频器 --- 与真值循环闪」的根因。需要判
     * 有效性的一方直接问组。m_valid 的语义收窄为「已发布过至少一次含
     * 遥测字段的快照」（见 emitStatus）。 */
    return dev ? &dev->m_status : NULL;
}

bool XVfdDevice_isBusy(const XVfdDevice* dev)
{
    return dev ? dev->m_busy : false;
}

XVfdError XVfdDevice_lastError(const XVfdDevice* dev)
{
    return dev ? dev->m_lastError : XVfdError_OK;
}

void XVfdDevice_setControlEnabled(XVfdDevice* dev, bool enabled)
{
    if (!dev) return;
    dev->m_controlEnabled = enabled;
}

bool XVfdDevice_controlEnabled(const XVfdDevice* dev)
{
    /* 未初始化/野指针按「未使能」保守处理；正常 init 的实例恒有值。 */
    return dev ? dev->m_controlEnabled : false;
}

void XVfdDevice_setStatusInterval(XVfdDevice* dev, uint32_t intervalMs)
{
    if (!dev) return;
    dev->m_statusIntervalMs = (intervalMs == 0) ? XVFD_DEFAULT_STATUS_INTERVAL_MS : intervalMs;
    if (dev->m_group) xvfdStatusTimerStart(dev);
}

uint32_t XVfdDevice_statusInterval(const XVfdDevice* dev)
{
    return dev ? dev->m_statusIntervalMs : 0;
}

/* ==================== 快照陈旧阈值（转交通道组） ==================== */

void XVfdDevice_setStaleMs(XVfdDevice* dev, uint32_t staleMs)
{
    int role;
    if (!dev) return;
    dev->m_staleMs = staleMs;
    if (!dev->m_group) return;
    /* [第 4 代] 设备层不再自判陈旧：把装配层按真实轮转周期算好的阈值
     * 落到每个绑定了语义槽的块上（同一块被多槽共享时重复设置幂等）。
     * 0 = 恢复块声明里的基线。最终门限仍由组按 max(基线, 周期×3) 算——
     * 基线只能抬长、抬不短。 */
    for (role = (int)XVfdRole_None + 1; role < (int)XVfdRole_Count; ++role) {
        XVfdSlot* slot = &dev->m_slots[role];
        if (!slot->m_point) continue;
        (void)XIoDataGroup_setStaleMs(dev->m_group,
                                         XIoPoint_blockId(slot->m_point), staleMs);
    }
}

uint32_t XVfdDevice_staleMs(const XVfdDevice* dev)
{
    /* 返回装配层设置的覆盖值；0 = 未覆盖（用各块的声明基线）。 */
    return dev ? dev->m_staleMs : 0;
}

/** @brief 阶段判定死区（Hz；与 Python VfdDevice.PHASE_DEADBAND_HZ 同值）。 */
#define XVFD_PHASE_DEADBAND_HZ  0.15

void XVfdDevice_setPhaseDerivation(XVfdDevice* dev, bool enable)
{
    if (!dev) return;
    dev->m_phaseDerive = enable;
}

void XVfdDevice_deriveRunPhase(XVfdDevice* dev)
{
    XVfdStatus* st;
    bool hasOut;
    bool hasSet;

    if (!dev) return;
    st = &dev->m_status;
    hasOut = (st->m_validMask & XVfdField_OutputFreqHz) != 0;
    hasSet = (st->m_validMask & XVfdField_SetFreqHz) != 0;

    if (st->m_faulted) {
        st->m_runState = XVfdRunState_Fault;
        return;
    }
    /* [已发停止命令 + 输出还没到 0 ⇒ 正在停机] 最可靠的判据，并补上
     * "首拍还没有历史值可比"的空档。真机停机时设定频率仍留旧给定，靠
     * 差值会判成"加速中"（实测停机全程显示加速中，完全反了）。 */
    if (dev->m_stopRequested) {
        if (hasOut && st->m_outputFreqHz > XVFD_PHASE_DEADBAND_HZ) {
            st->m_runState = XVfdRunState_Decelerating;
            /* [停机斜坡 ≠ 运行] 对齐 Python VfdDevice.field_value(bit2)：
               停机意图下即便状态字仍报"运行"（M512 虚拟模型在降到 0 前
               一直报运行），对外运行位必须报 False——客户端据此把
               「减速中」显示成「正在停机」，点动钮在停机斜坡一拍内恢复
               （停稳后点动恢复可用的时序判据就靠它），停机禁给定/运行
               禁点动两个服务端闸也同此口径。状态字每拍重解码，这里的
               覆盖不会泄漏到下一拍。 */
            st->m_running = false;
            return;
        }
        dev->m_stopRequested = false;   /* 停到位，退出停机窗口。 */
    }
    if (!st->m_running) {
        st->m_runState = (hasOut && st->m_outputFreqHz > XVFD_PHASE_DEADBAND_HZ)
                       ? XVfdRunState_Decelerating : XVfdRunState_Stopped;
        return;
    }
    /* [运行中换向减速] 命令方向 ≠ 状态字方向（状态字过零才翻）：输出在按
     * 减速时间降向 0，但设定频率镜像仍是给定——下面的差值判据会把这段
     * 误判成"加速中"（2026-11-06 换向口径实测，与 Python _derive_phase
     * 同款补丁）。过零翻向后两者一致，交回差值判据。 */
    if (dev->m_hasCmdReverse && dev->m_cmdReverse != st->m_reverse) {
        st->m_runState = XVfdRunState_Decelerating;
        return;
    }
    if (!hasOut || !hasSet) return;      /* 遥测不全：保留状态字结论。 */
    {
        const double delta = st->m_setFreqHz - st->m_outputFreqHz;
        if (delta > XVFD_PHASE_DEADBAND_HZ) {
            st->m_runState = XVfdRunState_Accelerating;
            return;
        }
        if (delta < -XVFD_PHASE_DEADBAND_HZ) {
            st->m_runState = XVfdRunState_Decelerating;
            return;
        }
    }
    st->m_runState = st->m_reverse ? XVfdRunState_RunningReverse
                                   : XVfdRunState_RunningForward;
}

void XVfdDevice_setActionTimeout(XVfdDevice* dev, uint32_t timeoutMs)
{
    if (!dev) return;
    dev->m_actionTimeoutMs = (timeoutMs == 0) ? XVFD_DEFAULT_ACTION_TIMEOUT_MS : timeoutMs;
}

uint32_t XVfdDevice_actionTimeout(const XVfdDevice* dev)
{
    return dev ? dev->m_actionTimeoutMs : 0;
}

/* ==================== 频率换算（绝对口径 / 最大频率百分比口径） ==================== */

double XVfdDevice_maxFrequency(const XVfdDevice* dev)
{
    return dev ? dev->m_maxFreqHz : 0.0;
}

void XVfdDevice_setMaxFrequency(XVfdDevice* dev, double hz)
{
    if (!dev || hz <= 0.0) return;
    dev->m_maxFreqHz = hz;
    dev->m_maxFreqKnown = true;
}

double XVfdDevice_ratedRpm(const XVfdDevice* dev)
{
    if (!dev) return 0.0;
    return (dev->m_ratedRpm > 0.0) ? dev->m_ratedRpm : XVFD_DEFAULT_RATED_RPM;
}

void XVfdDevice_setRatedRpm(XVfdDevice* dev, double rpm)
{
    if (!dev || !(rpm > 0.0)) return;
    dev->m_ratedRpm = rpm;
}

double XVfdDevice_rpmToHz(const XVfdDevice* dev, double rpm)
{
    const double base = (dev && dev->m_maxFreqHz > 0.0) ? dev->m_maxFreqHz : 50.0;
    const double rated = XVfdDevice_ratedRpm(dev);
    if (!(rated > 0.0)) return 0.0;
    return rpm / rated * base;
}

double XVfdDevice_hzToRpm(const XVfdDevice* dev, double hz)
{
    const double base = (dev && dev->m_maxFreqHz > 0.0) ? dev->m_maxFreqHz : 50.0;
    if (!(base > 0.0)) return 0.0;
    return hz / base * XVfdDevice_ratedRpm(dev);
}

int32_t XVfdDevice_frequencyToRaw(XVfdDevice* dev, XVfdFreqBasis basis, double hz,
                                  int32_t div, int32_t minRaw, int32_t maxRaw)
{
    double base;
    double percent;
    if (!dev) return 0;
    if (basis == XVfdFreqBasis_Absolute) {
        /* 绝对口径：原生码 = Hz ÷ 除率（除率由品牌点规格给出：0.1Hz 的品牌填 10）。 */
        return XVfdDevice_engineeringToRaw(hz, div, minRaw, maxRaw);
    }
    /* 相对口径：原生码表示「最大频率的百分数 × 100」。基准未知时 50Hz 兜底
     * （与 M512 历史行为一致：未读到 P0.10 时按 50Hz 算）。 */
    base = dev->m_maxFreqHz;
    if (!(base > 0.0)) base = 50.0;
    percent = hz / base * 100.0;
    return XVfdDevice_engineeringToRaw(percent, 100, minRaw, maxRaw);
}

double XVfdDevice_rawToFrequency(const XVfdDevice* dev, XVfdFreqBasis basis,
                                  int32_t raw, int32_t div)
{
    double base;
    if (!dev) return 0.0;
    if (basis == XVfdFreqBasis_Absolute) return XVfdDevice_rawToEngineering(raw, div);
    base = dev->m_maxFreqHz;
    if (!(base > 0.0)) base = 50.0;
    /* 原生码 = 百分数 × 100 → % = raw/100 → Hz = % × 基准/100 */
    return XVfdDevice_rawToEngineering(raw, div) / 100.0 * base;
}

/* ==================== 参数通道（表 + 读写基类实现） ==================== */

void XVfdDevice_setParamTable(XVfdDevice* dev, const XVfdParamDesc* table, int count)
{
    if (!dev) return;
    /* [第 4 代] 参数点在品牌声明表里全部预声明（role = 基址 + paramId），
     * 设备层不再维护点下标表——paramPoint 经组 pointAt 直取，这里只记
     * 描述表本身（边界校验用）。 */
    dev->m_params = table;
    dev->m_paramCount = (table && count > 0) ? count : 0;
}

int XVfdDevice_paramCount(const XVfdDevice* dev)
{
    return dev ? dev->m_paramCount : 0;
}

const XVfdParamDesc* XVfdDevice_paramDesc_const(const XVfdDevice* dev, uint16_t paramId)
{
    if (!dev || !dev->m_params || (int)paramId >= dev->m_paramCount) return NULL;
    return &dev->m_params[paramId];
}

bool XVfdDevice_readParam_base(XVfdDevice* dev, uint16_t paramId)
{
    XIoPoint* point;
    uint16_t blockId;
    uint32_t reqId;
    if (!dev) return false;
    if (!dev->m_group) {
        dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    point = XVfdDevice_paramPoint(dev, paramId);
    if (!point) {
        dev->m_lastError = XVfdError_ParamRejected;
        XVfdDevice_emitError(dev, "参数点未绑定：声明表里没有该参数点");
        return false;
    }
    /* [第 4 代真异步读] 旧实现读点缓存（首拍前必然 NoData）；参数点在
     * 周期为 0 的按需块里永不轮询 ⇒ 缓存只可能停留在旧值。对块发一次
     * 显式读，readFinished 后从点取原始码（参数点声明无标度）。 */
    blockId = XIoPoint_blockId(point);
    reqId = XIoDataGroup_read(dev->m_group, blockId);
    if (reqId == 0) {
        dev->m_lastError = XVfdError_ParamRejected;
        XVfdDevice_emitError(dev, "参数读请求被通道组拒绝（无链路或块未登记）");
        return false;
    }
    if (!xvfdPendingAdd(dev, reqId, NULL, paramId, false, true)) {
        (void)XIoDataGroup_cancel(dev->m_group, reqId);
        dev->m_lastError = XVfdError_ParamRejected;
        XVfdDevice_emitError(dev, "在途请求登记表已满");
        return false;
    }
    dev->m_lastError = XVfdError_OK;
    return true;
}

bool XVfdDevice_writeParam_base(XVfdDevice* dev, uint16_t paramId, int32_t raw)
{
    XIoPoint* point;
    const XVfdParamDesc* desc;
    uint32_t reqId;
    if (!dev) return false;
    point = XVfdDevice_paramPoint(dev, paramId);
    if (!point) {
        dev->m_lastError = XVfdError_ParamRejected;
        XVfdDevice_emitError(dev, "参数点未绑定：声明表里没有该参数点");
        return false;
    }
    if (!dev->m_group) {
        dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    desc = XVfdDevice_paramDesc_const(dev, paramId);
    if (desc) {
        if (desc->m_access == (uint8_t)XVfdParamAccess_Factory ||
            desc->m_access == (uint8_t)XVfdParamAccess_ReadOnly) {
            dev->m_lastError = XVfdError_ParamRunLocked;
            XVfdDevice_emitError(dev, "参数只读或厂家参数：拒绝写入");
            return false;
        }
        if (desc->m_access == (uint8_t)XVfdParamAccess_RunLocked && dev->m_status.m_running) {
            dev->m_lastError = XVfdError_ParamRunLocked;
            XVfdDevice_emitError(dev, "参数运行禁改（★）：请停机后再写");
            return false;
        }
    }
    if (!XVfdDevice_beginAction(dev, XVfdOperation_WriteParam)) return false;
    dev->m_opParamId = paramId;
    /* 写参数点：组按数据描述编码后交链路（值 = 原始码，参数点声明无标度）。 */
    reqId = XIoDataGroup_writeInt32(dev->m_group, XIoPoint_role(point), raw);
    if (reqId == 0) {
        dev->m_lastError = XVfdError_WriteRejected;
        XVfdDevice_finishAction(dev, false);
        return false;
    }
    if (!xvfdPendingAdd(dev, reqId, NULL, paramId, true, false)) {
        (void)XIoDataGroup_cancel(dev->m_group, reqId);
        dev->m_lastError = XVfdError_WriteRejected;
        XVfdDevice_finishAction(dev, false);
        return false;
    }
    /* 受理成功之后再 arm 监督：完成一定晚于本调用返回。 */
    XVfdDevice_armActionTimer(dev, dev->m_actionTimeoutMs);
    return true;
}

/* ==================== 动作 *_base 分派入口 ==================== */

/* 说明：各 *_base 入口只做虚表分派，业务实现全在品牌子类的 VXxx 槽中。 */

bool XVfdDevice_start(XVfdDevice* dev, bool reverse)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    /* [重新启动 = 退出停机窗口] 对齐 Python VfdDevice.apply_control 的
     * OP_START 分支（self._stop_requested = False）。停机斜坡期用户又按启动
     * 时，输出频率会被 START 重新拉向给定——若不清 m_stopRequested，
     * deriveRunPhase 每拍都判"输出 > 死区 ⇒ 正在停机、强制 m_running=false"，
     * 而输出已升到给定、永远降不回 0.15Hz 以下，标志也就永远清不掉，
     * 运行位被死锁在 False（runState 恒 Decelerating、点动钮不置灰）。
     * START 是明确的启动意图，之前的停止意图到此作废。 */
    dev->m_stopRequested = false;
    /* [命令方向记账] 换向减速判据用：状态字过零才翻向，这段"命令方向 ≠
     * 状态字方向"的窗口就是换向减速（见 deriveRunPhase）。 */
    dev->m_hasCmdReverse = true;
    dev->m_cmdReverse = reverse;
    return XClassGetVirtualFunc(dev, EXVfdDevice_Start,
        bool (*)(XVfdDevice*, bool))(dev, reverse);
}

bool XVfdDevice_stop(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    /* [停止窗口标记] 停机后输出频率不会瞬间归零（真机斜坡下降，现场好几
     * 秒）。这段时间状态字可能还报"运行"、输出在往下掉——正是要看的
     * "正在停机"。这个窗口靠差值判不出来（真机 0x1000 留旧给定），只能
     * 靠"已发停止命令"标记。 */
    dev->m_stopRequested = true;
    dev->m_hasCmdReverse = false;   /* 停止覆盖换向：方向命令作废。 */
    return XClassGetVirtualFunc(dev, EXVfdDevice_Stop, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_freeStop(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    dev->m_hasCmdReverse = false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_FreeStop, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_quickStop(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    dev->m_stopRequested = true;
    dev->m_hasCmdReverse = false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_QuickStop, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_jog(XVfdDevice* dev, bool reverse)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    dev->m_hasCmdReverse = true;
    dev->m_cmdReverse = reverse;
    return XClassGetVirtualFunc(dev, EXVfdDevice_Jog,
        bool (*)(XVfdDevice*, bool))(dev, reverse);
}

bool XVfdDevice_setFrequency(XVfdDevice* dev, double hz)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetFrequency,
        bool (*)(XVfdDevice*, double))(dev, hz);
}

bool XVfdDevice_setSpeedRpm(XVfdDevice* dev, int rpm)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetSpeedRpm,
        bool (*)(XVfdDevice*, int))(dev, rpm);
}

bool XVfdDevice_setAccelDecel(XVfdDevice* dev, int index, double accelS, double decelS)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetAccelDecel,
        bool (*)(XVfdDevice*, int, double, double))(dev, index, accelS, decelS);
}

bool XVfdDevice_selectPresetSpeed(XVfdDevice* dev, int index)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SelectPresetSpeed,
        bool (*)(XVfdDevice*, int))(dev, index);
}

bool XVfdDevice_setPresetSpeedHz(XVfdDevice* dev, int index, double hz)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetPresetSpeedHz,
        bool (*)(XVfdDevice*, int, double))(dev, index, hz);
}

bool XVfdDevice_setPidTarget(XVfdDevice* dev, double value)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetPidTarget,
        bool (*)(XVfdDevice*, double))(dev, value);
}

bool XVfdDevice_setCommandSource(XVfdDevice* dev, int source)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetCommandSource,
        bool (*)(XVfdDevice*, int))(dev, source);
}

bool XVfdDevice_setFrequencySource(XVfdDevice* dev, int source)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetFrequencySource,
        bool (*)(XVfdDevice*, int))(dev, source);
}

bool XVfdDevice_resetFault(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_ResetFault, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_setDigitalOutput(XVfdDevice* dev, int index, bool on)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SetDigitalOutput,
        bool (*)(XVfdDevice*, int, bool))(dev, index, on);
}

bool XVfdDevice_startMotorTuning(XVfdDevice* dev, int mode)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_StartMotorTuning,
        bool (*)(XVfdDevice*, int))(dev, mode);
}

bool XVfdDevice_factoryReset(XVfdDevice* dev, int scope)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_FactoryReset,
        bool (*)(XVfdDevice*, int))(dev, scope);
}

bool XVfdDevice_unlockPassword(XVfdDevice* dev, uint32_t password)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_UnlockPassword,
        bool (*)(XVfdDevice*, uint32_t))(dev, password);
}

bool XVfdDevice_saveParameters(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_SaveParameters, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_readParam(XVfdDevice* dev, uint16_t paramId)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_ReadParam,
        bool (*)(XVfdDevice*, uint16_t))(dev, paramId);
}

bool XVfdDevice_writeParam(XVfdDevice* dev, uint16_t paramId, int32_t raw)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_WriteParam,
        bool (*)(XVfdDevice*, uint16_t, int32_t))(dev, paramId, raw);
}

bool XVfdDevice_readNameplate(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_ReadNameplate, bool (*)(XVfdDevice*))(dev);
}

bool XVfdDevice_readFaultHistory(XVfdDevice* dev)
{
    if (ISNULL(dev, "XVfdDevice") || ISNULL(XClassGetVtable(dev), "Vtable")) return false;
    return XClassGetVirtualFunc(dev, EXVfdDevice_ReadFaultHistory, bool (*)(XVfdDevice*))(dev);
}

/* ==================== 子类内部辅助（Protected） ==================== */

XVfdStatus* XVfdDevice_status(XVfdDevice* dev)
{
    return dev ? &dev->m_status : NULL;
}

void XVfdDevice_markDirty(XVfdDevice* dev)
{
    if (dev) dev->m_dirty = true;
}

void XVfdDevice_emitStatus(XVfdDevice* dev)
{
    if (!dev) return;
    /* [2026-11-05 空快照误判在线根修] 判据取**遥测字段**的有效位，不能直接
     * 用 m_validMask 整体非零：掩码里还包含 RawStateWord 这类"非遥测"位，
     * 它们使掩码非零但遥测字段全空 → 快照编码为只剩 "vm":0，客户端一无所获。
     * [第 4 代] m_valid 只说「发过含遥测的快照」；新鲜度由块质量判定（见
     * status_const），不再在这里做过期回收。 */
    if ((dev->m_status.m_validMask & XVfdField_TelemetryMask) != 0) {
        dev->m_status.m_valid = true;
        dev->m_haveStatus = true;
        dev->m_status.m_timestampMs = XDateTime_currentMSecsSinceEpoch();
    } else {
        dev->m_status.m_valid = false;
    }
    dev->m_dirty = false;
    XVfdDevice_statusUpdated_signal(dev);
}

void XVfdDevice_emitDone(XVfdDevice* dev, XVfdOperation op, bool ok)
{
    uint16_t paramId;
    if (!dev) return;
    paramId = dev->m_opParamId;
    dev->m_busy = false;
    dev->m_op = XVfdOperation_None;
    if (op == XVfdOperation_WriteParam) {
        XVfdDevice_paramWriteDone_signal(dev, paramId, ok);
        return;
    }
    if (op == XVfdOperation_ReadParam) {
        XVfdDevice_paramReadDone_signal(dev, paramId, 0, ok);
        return;
    }
    XVfdDevice_commandCompleted_signal(dev, op, ok);
}

/**
 * @brief 只留存失败文本（不发射 errorOccurred 信号）。
 * @param dev 设备实例。
 * @param text 中文原因。
 * @note  给「不发射信号也要留痕」的失败闸用（如控制闸未使能、设备忙）——
 *        这些是**预期内**的拒绝，不必惊动日志监听者，但操作员仍要看到
 *        为什么被拒。
 */
static void xvfdKeepErrorText(XVfdDevice* dev, const char* text)
{
    if (!dev || !text || !text[0]) return;
    size_t n = strlen(text);
    if (n >= sizeof(dev->m_lastErrorText)) n = sizeof(dev->m_lastErrorText) - 1;
    XMemcpy(dev->m_lastErrorText, text, n);
    dev->m_lastErrorText[n] = '\0';
    dev->m_hasErrorText = true;
}

void XVfdDevice_emitError(XVfdDevice* dev, const char* message)
{
    if (!dev) return;
    /* [留住最后失败原因 2026-11-10] errorOccurred 信号是**瞬时**的：没挂
     *   监听者就丢了。上层（HSF 服务端）要把「为什么拒绝」回给操作员，
     *   靠的就是这份留存文本——此前设备层只留错误**枚举**（XVfdError_*），
     *   具体原因（如「命令源未切到通讯」）随信号消失 ⇒ 服务端只能回笼统
     *   文案（设备拒绝（在途动作/控制闸/能力不符）），现场无从判断。 */
    if (message && message[0]) {
        size_t n = strlen(message);
        if (n >= sizeof(dev->m_lastErrorText)) n = sizeof(dev->m_lastErrorText) - 1;
        XMemcpy(dev->m_lastErrorText, message, n);
        dev->m_lastErrorText[n] = '\0';
        dev->m_hasErrorText = true;
    }
    XVfdDevice_errorOccurred_signal(dev, message);
}

void XVfdDevice_setLastError(XVfdDevice* dev, XVfdError error)
{
    if (!dev) return;
    dev->m_lastError = error;
    /* 错误枚举变了 ⇒ 旧的文本不再对应（除非本次也带了具体原因）。 */
    if (error == XVfdError_OK) dev->m_hasErrorText = false;
}

const char* XVfdDevice_lastErrorText(const XVfdDevice* dev)
{
    if (!dev || !dev->m_hasErrorText) return NULL;
    return dev->m_lastErrorText;
}

const char* XVfdDevice_errorText(XVfdError error)
{
    switch (error) {
    case XVfdError_OK:                return "无错误";
    case XVfdError_NotAttached:       return "设备未挂接通道组或语义槽未绑定";
    case XVfdError_Busy:              return "设备忙（上一动作在途）";
    case XVfdError_WriteRejected:     return "写入被拒（点未实现/未登记/类型不符）";
    case XVfdError_WriteFailed:       return "写落定失败";
    case XVfdError_Timeout:           return "写落定监督超时";
    case XVfdError_NoData:            return "所需点尚无数据（未首拍/数据源离线）";
    case XVfdError_ParamRejected:     return "参数被拒绝（无绑定/越界）";
    case XVfdError_ParamRunLocked:    return "参数运行禁改";
    case XVfdError_NotSupported:      return "该品牌不支持此操作";
    case XVfdError_InvalidParam:      return "调用参数非法";
    case XVfdError_ControlDisabled:   return "控制闸未使能（设备被锁在只读）";
    default:                          return "未知错误";
    }
}

void XVfdDevice_setCapability(XVfdDevice* dev, uint32_t cap)
{
    if (dev) dev->m_caps |= cap;
}

bool XVfdDevice_readRole(XVfdDevice* dev, XVfdPointRole role, int32_t* outValue)
{
    XVfdSlot* slot = xvfdSlot(dev, (int)role);
    if (!slot) {
        if (dev) dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    /* [第 4 代] 读的是点的工程值（整数视图）：标度已由声明表的数据描述在
     * 通道层完成。品牌子类按工程值语义消费（如最大频率 50.0 → 50）。 */
    if (!XIoPoint_valueIsNumeric(slot->m_point)) {
        if (dev) dev->m_lastError = XVfdError_NoData;
        return false;
    }
    *outValue = XVariant_toInt32(XIoPoint_value_const(slot->m_point));
    return true;
}

bool XVfdDevice_writeRole(XVfdDevice* dev, XVfdPointRole role, int32_t nativeValue)
{
    XVfdSlot* slot = xvfdSlot(dev, (int)role);
    uint32_t reqId;
    if (!slot) {
        if (dev) dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    if (!dev->m_group) {
        if (dev) dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    /* [第 4 代] 统一经 writeInt32 下发：组按点的数据描述反向编码成原生
     * 字节，不再有「按点类型选写入口」的分支（isAsync 也没有了——受理
     * 即返回，落定必经 writeFinished）。 */
    reqId = XIoDataGroup_writeInt32(dev->m_group, (uint16_t)role, nativeValue);
    if (reqId == 0) {
        if (dev) dev->m_lastError = XVfdError_WriteRejected;
        return false;
    }
    if (!xvfdPendingAdd(dev, reqId, slot->m_point, 0, false, false)) {
        (void)XIoDataGroup_cancel(dev->m_group, reqId);
        if (dev) dev->m_lastError = XVfdError_WriteRejected;
        return false;
    }
    return true;
}

bool XVfdDevice_writeRoleDouble(XVfdDevice* dev, XVfdPointRole role, double value)
{
    XVfdSlot* slot = xvfdSlot(dev, (int)role);
    uint32_t reqId;
    if (!slot) {
        if (dev) dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    if (!dev->m_group) {
        if (dev) dev->m_lastError = XVfdError_NotAttached;
        return false;
    }
    /* [为什么要有 double 入口] 带标度的点（声明表 desc 的 NumDen den≠1）
     * 写入值是**点的工程值**（组经 XIoCodec 反向编码成原生字节）。用
     * int32 承载会先截掉小数、再编码——原生码精度损失一截（如 M512
     * 频率给定的 0.01% 码被量化到 1%）。double 全程保精度，取整交给
     * XIoCodec 的四舍五入（与旧 engineeringToRaw 同口径）。 */
    reqId = XIoDataGroup_writeDouble(dev->m_group, (uint16_t)role, value);
    if (reqId == 0) {
        if (dev) dev->m_lastError = XVfdError_WriteRejected;
        return false;
    }
    if (!xvfdPendingAdd(dev, reqId, slot->m_point, 0, false, false)) {
        (void)XIoDataGroup_cancel(dev->m_group, reqId);
        if (dev) dev->m_lastError = XVfdError_WriteRejected;
        return false;
    }
    return true;
}

bool XVfdDevice_beginAction(XVfdDevice* dev, XVfdOperation op)
{
    if (!dev) return false;
    if (!dev->m_controlEnabled) {
        /* 控制闸未使能：全部修改动作在咽喉处拒绝（读路径不经过本函数）。 */
        dev->m_lastError = XVfdError_ControlDisabled;
        xvfdKeepErrorText(dev, "控制闸未使能（设备被锁在只读，或运行模式是自动）");
        return false;
    }
    if (!dev->m_group) {
        dev->m_lastError = XVfdError_NotAttached;
        xvfdKeepErrorText(dev, "设备未挂接通道组或语义槽未绑定");
        return false;
    }
    if (dev->m_busy) {
        dev->m_lastError = XVfdError_Busy;
        xvfdKeepErrorText(dev, "设备忙（上一动作在途）");
        return false;
    }
    dev->m_busy = true;
    dev->m_op = op;
    dev->m_opParamId = 0;
    dev->m_lastError = XVfdError_OK;
    return true;
}

void XVfdDevice_finishAction(XVfdDevice* dev, bool ok)
{
    XVfdOperation op;
    if (!dev || !dev->m_busy) return;
    op = dev->m_op;
    XVfdDevice_stopActionTimer(dev);
    if (ok) dev->m_lastError = XVfdError_OK;
    else if (dev->m_lastError == XVfdError_OK) dev->m_lastError = XVfdError_WriteFailed;
    XVfdDevice_emitDone(dev, op, ok);
}

XVfdOperation XVfdDevice_currentOp(const XVfdDevice* dev)
{
    return dev ? dev->m_op : XVfdOperation_None;
}

uint16_t XVfdDevice_currentParamId(const XVfdDevice* dev)
{
    return dev ? dev->m_opParamId : 0;
}

void XVfdDevice_armActionTimer(XVfdDevice* dev, uint32_t delayMs)
{
    if (!dev) return;
    XVfdDevice_stopActionTimer(dev);
    if (delayMs == 0) delayMs = 1;
    dev->m_actionTimer = XObject_startTimer((XObject*)dev, (uint64_t)delayMs,
                                               XTimerType_CoarseTimer);
}

void XVfdDevice_stopActionTimer(XVfdDevice* dev)
{
    if (!dev) return;
    if (dev->m_actionTimer != XTIMER_INVALID_ID) {
        XObject_killTimer((XObject*)dev, dev->m_actionTimer);
        dev->m_actionTimer = XTIMER_INVALID_ID;
    }
}

bool XVfdDevice_actionWrite(XVfdDevice* dev, XVfdOperation op,
                            XVfdPointRole role, int32_t nativeValue)
{
    const char* tr;
    if (!dev) return false;
    if (!XVfdDevice_beginAction(dev, op)) return false;
    tr = getenv("XHSF_VFD_TRACE");
    if (tr && tr[0] && tr[0] != '0')
        XPrintf("[vfd] actionWrite op=%d role=%d raw=%ld -> writeRole\n",
                (int)op, (int)role, (long)nativeValue);
    if (!XVfdDevice_writeRole(dev, role, nativeValue)) {
        xvfdKeepErrorText(dev, XVfdDevice_errorText(dev->m_lastError));
        XVfdDevice_finishAction(dev, false);
        return false;
    }
    /* 受理成功之后再 arm：完成一定晚于写调用返回（第 4 代契约）。 */
    XVfdDevice_armActionTimer(dev, dev->m_actionTimeoutMs);
    return true;
}

bool XVfdDevice_actionWriteDouble(XVfdDevice* dev, XVfdOperation op,
                                  XVfdPointRole role, double value)
{
    if (!dev) return false;
    if (!XVfdDevice_beginAction(dev, op)) return false;
    if (!XVfdDevice_writeRoleDouble(dev, role, value)) {
        xvfdKeepErrorText(dev, XVfdDevice_errorText(dev->m_lastError));
        XVfdDevice_finishAction(dev, false);
        return false;
    }
    /* 受理成功之后再 arm：完成一定晚于写调用返回（第 4 代契约）。 */
    XVfdDevice_armActionTimer(dev, dev->m_actionTimeoutMs);
    return true;
}

double XVfdDevice_rawToEngineering(int32_t raw, int32_t div)
{
    int32_t d = (div == 0) ? 1 : div;
    return (double)raw / (double)d;
}

int32_t XVfdDevice_engineeringToRaw(double value, int32_t div, int32_t minRaw, int32_t maxRaw)
{
    double d = (double)((div == 0) ? 1 : div);
    double v = value * d;
    int32_t raw;
    if (!(v == v)) return minRaw; /* NaN 防护 */
    if (v >= (double)maxRaw) return maxRaw;
    if (v <= (double)minRaw) return minRaw;
    raw = (int32_t)((v >= 0.0) ? (v + 0.5) : (v - 0.5));
    if (raw > maxRaw) raw = maxRaw;
    if (raw < minRaw) raw = minRaw;
    return raw;
}

const XVfdFaultEntry* XVfdDevice_faultEntry_const(const XVfdFaultEntry* table, int count,
                                                  uint16_t code)
{
    int i;
    if (!table || count <= 0) return NULL;
    for (i = 0; i < count; ++i) {
        if (table[i].m_code == code) return &table[i];
    }
    return NULL;
}

/**
 * @brief 转速是**换算值**：由输出频率按铭牌额定点线性换算（50Hz ↔ 1440rpm）。
 * @details 变频器本体没有转速寄存器时（M512 只有频率），转速只能由频率按
 *          额定点比例换算——滑差随负载变化，故这是**估算**，界面上必须标明
 *          "换算值"，不能当实测转速。与 Python 侧 VfdDevice.rpm_of 同一口径。
 *          [谁优先] 设备**真带**转速寄存器时（如 ATV61 的 RFRD）以寄存器
 *          为准，本函数不覆盖——寄存器值是实测，比换算可信。
 * @param dev 设备实例。
 * @return 无。
 */
static void xvfdDeriveSpeedRpm(XVfdDevice* dev)
{
    XVfdStatus* st;

    if (!dev) return;
    st = &dev->m_status;
    /* 设备自带转速寄存器 ⇒ 实测值优先，不覆盖。 */
    if (dev->m_slots[XVfdRole_SpeedRpm].m_spec) return;
    if (!(st->m_validMask & XVfdField_OutputFreqHz)) return;
    st->m_speedRpm = XVfdDevice_hzToRpm(dev, st->m_outputFreqHz);
    st->m_validMask |= XVfdField_SpeedRpm;
}

void XVfdDevice_decodePoint_base(XVfdDevice* dev, const XVfdPointSpec* spec, int32_t raw)
{
    XVfdStatus* st;
    double eng;
    XIoPoint* point;
    if (!dev || !spec) return;
    st = &dev->m_status;
    /* [第 4 代标度归属] raw 是点的**工程值**（整数视图）——标度换算已由
     * 声明表的数据描述在 XIoCodec 一处完成，本层不再做「原生值 ÷ div」。
     * 小数字段的 double 精度直接从点取（XIoPoint_valueIsNumeric +
     * XVariant_toDouble）；点不可得或无值时回落整数视图，保证品牌显式调用
     * 本入口（传自造值）仍可用。 */
    eng = (double)raw;
    point = xvfdRoleValid((int)spec->m_role) ? dev->m_slots[spec->m_role].m_point : NULL;
    if (point && XIoPoint_valueIsNumeric(point))
        eng = XVariant_toDouble(XIoPoint_value_const(point));
    switch (spec->m_role) {    case XVfdRole_StatusWord:
        st->m_rawStateWord = (uint16_t)raw;
        st->m_validMask |= XVfdField_RawStateWord;
        break;
    case XVfdRole_FaultCode:
        st->m_faultCode = (uint16_t)raw;
        st->m_validMask |= XVfdField_FaultCode;
        break;
    case XVfdRole_OutputFreq:
        st->m_outputFreqHz = eng;
        st->m_validMask |= XVfdField_OutputFreqHz;
        /* 频率一变，换算出来的转速也跟着变（见 xvfdDeriveSpeedRpm）。 */
        xvfdDeriveSpeedRpm(dev);
        break;
    case XVfdRole_SetFreq:
        st->m_setFreqHz = eng;
        st->m_validMask |= XVfdField_SetFreqHz;
        break;
    case XVfdRole_OutputCurrent:
        st->m_outputCurrentA = eng;
        st->m_validMask |= XVfdField_OutputCurrent;
        break;
    case XVfdRole_OutputVoltage:
        st->m_outputVoltageV = eng;
        st->m_validMask |= XVfdField_OutputVoltage;
        break;
    case XVfdRole_BusVoltage:
        st->m_busVoltageV = eng;
        st->m_validMask |= XVfdField_BusVoltage;
        break;
    case XVfdRole_MainsVoltage:
        st->m_mainsVoltageV = eng;
        st->m_validMask |= XVfdField_MainsVoltage;
        break;
    case XVfdRole_OutputPower:
        st->m_outputPowerKw = eng;
        st->m_validMask |= XVfdField_OutputPowerKw;
        break;
    case XVfdRole_OutputPowerPercent:
        st->m_outputPowerPercent = eng;
        st->m_validMask |= XVfdField_OutputPowerPercent;
        break;
    case XVfdRole_Torque:
        st->m_torquePercent = eng;
        st->m_validMask |= XVfdField_TorquePercent;
        break;
    case XVfdRole_SpeedRpm:
        st->m_speedRpm = eng;
        st->m_validMask |= XVfdField_SpeedRpm;
        break;
    case XVfdRole_DriveTemp:
        st->m_driveTempC = eng;
        st->m_validMask |= XVfdField_DriveTempC;
        break;
    case XVfdRole_MotorTemp:
        st->m_motorTempC = eng;
        st->m_validMask |= XVfdField_MotorTempC;
        break;
    case XVfdRole_DriveThermal:
        st->m_driveThermalPercent = eng;
        st->m_validMask |= XVfdField_DriveThermalPercent;
        break;
    case XVfdRole_MotorThermal:
        st->m_motorThermalPercent = eng;
        st->m_validMask |= XVfdField_MotorThermalPercent;
        break;
    case XVfdRole_DiBits:
        st->m_diBits = (uint16_t)raw;
        st->m_validMask |= XVfdField_DiBits;
        break;
    case XVfdRole_DoBits:
        st->m_doBits = (uint16_t)raw;
        st->m_validMask |= XVfdField_DoBits;
        break;
    case XVfdRole_Ai1:
        st->m_ai1 = eng;
        st->m_validMask |= XVfdField_Ai1;
        break;
    case XVfdRole_Ai2:
        st->m_ai2 = eng;
        st->m_validMask |= XVfdField_Ai2;
        break;
    case XVfdRole_Ai3:
        st->m_ai3 = eng;
        st->m_validMask |= XVfdField_Ai3;
        break;
    case XVfdRole_PidSetpoint:
        st->m_pidSetpoint = eng;
        st->m_validMask |= XVfdField_PidSetpoint;
        break;
    case XVfdRole_PidFeedback:
        st->m_pidFeedback = eng;
        st->m_validMask |= XVfdField_PidFeedback;
        break;
    case XVfdRole_Counter:
        st->m_counterValue = raw;
        st->m_validMask |= XVfdField_CounterValue;
        break;
    case XVfdRole_Length:
        st->m_lengthValue = eng;
        st->m_validMask |= XVfdField_LengthValue;
        break;
    case XVfdRole_RunHours:
        st->m_runHoursTotal = eng;
        st->m_validMask |= XVfdField_RunHours;
        break;
    case XVfdRole_PowerOnHours:
        st->m_powerOnHoursTotal = eng;
        st->m_validMask |= XVfdField_PowerOnHours;
        break;
    case XVfdRole_Energy:
        st->m_energyKwhTotal = eng;
        st->m_validMask |= XVfdField_EnergyKwh;
        break;
    case XVfdRole_MaxFreq:
        /* [换算基准] 最大频率不进快照，但缓存下来供相对口径频率换算。 */
        dev->m_maxFreqHz = eng;
        dev->m_maxFreqKnown = true;
        break;
    default:
        return; /* 写角色/辅助字/铭牌与故障历史角色：由品牌读编排消费。 */
    }
    /* [阶段推导] 输出频率/设定频率/状态字任一变化都重算一次运行阶段
     * （加速中/减速中/正在停机）。只有开了推导的品牌才做（ATV61 的状态字
     * 自带加/减速位，基类推导会覆盖它更准的结论）。 */
    if (dev->m_phaseDerive) XVfdDevice_deriveRunPhase(dev);
    dev->m_dirty = true;
}

/* ==================== 定时器事件 ==================== */

/**
 * @brief 定时器事件：快照发布到期 / 动作监督到期分派。
 * @param obj 本设备对象。
 * @param event 定时器事件。
 * @return 无。
 */
static void VXVfdDevice_timerEvent(XObject* obj, XTimerEvent* event)
{
    XVfdDevice* dev = (XVfdDevice*)obj;
    XTimerId id;
    if (!obj || !event) return;
    id = XTimerEvent_timerId(event);
    /* [触发即注销 2026-11-03] XObject_startTimer_ms 注册的是**重复型**定时器：
     * 触发 ≠ 注销 —— fd 槽位与调度节点都存续到 killTimer 才释放
     * （XAbstractEventDispatcher_registerTimer 分配 XFd 槽，
     *  unregisterTimer 才 XFd_free）。旧实现只把存储 id 置 INVALID：
     *   ① 下一拍 xvfdStatusTimerStart 因 id 已失效**杀不掉**旧定时器，
     *      而每拍又 start 一个新定时器 ⇒ **每拍永久泄漏一个 fd**；
     *   ② fd 表只有 128 槽，占满后全应用再无定时器可用 ⇒
     *      RTU 客户端的帧间定时器注册失败（id 变 -1）⇒ 完整应答帧滞留
     *      接收缓冲永不解析 ⇒ **所有请求超时**（真机实测 200ms 状态间隔
     *      约 25s、1000ms 约 36s 耗尽 128 槽）。
     * 这与 XModbusRtuSerialServer「485 从站 timerEvent 触发不注销泄漏
     * 定时器占满 128 槽 XFD 表」是同一类缺陷的另一处复发，故此处同样
     * 「触发即注销」。 */
    if (dev->m_statusTimer != XTIMER_INVALID_ID && id == dev->m_statusTimer) {
        XEvent_accept((XEvent*)event);
        XObject_killTimer(obj, id);          /* 触发即注销：释放 fd 槽 */
        dev->m_statusTimer = XTIMER_INVALID_ID;
        if (dev->m_dirty) XVfdDevice_emitStatus(dev);
        if (dev->m_group) xvfdStatusTimerStart(dev);
        return;
    }
    if (dev->m_actionTimer != XTIMER_INVALID_ID && id == dev->m_actionTimer) {
        XEvent_accept((XEvent*)event);
        XObject_killTimer(obj, id);          /* 同上：动作监督定时器也是重复型 */
        dev->m_actionTimer = XTIMER_INVALID_ID;
        XClassGetVirtualFunc(dev, EXVfdDevice_ActionTimerExpired,
            void (*)(XVfdDevice*))(dev);
        return;
    }
    /* 未知定时器 id 交父类链处理：第一参=直接父类（XClass_Parent 语义）。
     * **这里不 killTimer**：本类的两个定时器在各自分支里已「触发即注销」，
     * 走到这里的只可能是已注销的迟到事件（id 槽位已被复用时误杀活定时器
     * 会把动作监督掐掉，比泄漏一个已死定时器更糟）。 */
    XClass_Parent(XObject, EXObject_TimerEvent, void (*)(XObject*, XTimerEvent*))(obj, event);
}

/* ==================== 信号 ==================== */

void* XVfdDevice_statusUpdated_signal(XVfdDevice* dev)
{
    if (dev) {
        const XVfdStatus* snap = &dev->m_status;
        XVarList* args = XVarList_Create(XVar(const XVfdStatus*, snap));
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_statusUpdated_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_statusUpdated_signal;
}

void* XVfdDevice_commandCompleted_signal(XVfdDevice* dev, XVfdOperation op, bool ok)
{
    if (dev) {
        XVfdOperation opCopy = op;
        bool okCopy = ok;
        XVarList* args = XVarList_Create(XVar(XVfdOperation, opCopy), XVar(bool, okCopy));
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_commandCompleted_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_commandCompleted_signal;
}

void* XVfdDevice_paramReadDone_signal(XVfdDevice* dev, uint16_t paramId, int32_t raw, bool ok)
{
    if (dev) {
        uint16_t idCopy = paramId;
        int32_t rawCopy = raw;
        bool okCopy = ok;
        XVarList* args = XVarList_Create(XVar(uint16_t, idCopy), XVar(int32_t, rawCopy),
                                         XVar(bool, okCopy));
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_paramReadDone_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_paramReadDone_signal;
}

void* XVfdDevice_paramWriteDone_signal(XVfdDevice* dev, uint16_t paramId, bool ok)
{
    if (dev) {
        uint16_t idCopy = paramId;
        bool okCopy = ok;
        XVarList* args = XVarList_Create(XVar(uint16_t, idCopy), XVar(bool, okCopy));
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_paramWriteDone_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_paramWriteDone_signal;
}

void* XVfdDevice_nameplateUpdated_signal(XVfdDevice* dev)
{
    if (dev) {
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_nameplateUpdated_signal,
                           NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_nameplateUpdated_signal;
}

void* XVfdDevice_faultHistoryUpdated_signal(XVfdDevice* dev)
{
    if (dev) {
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_faultHistoryUpdated_signal,
                           NULL, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_faultHistoryUpdated_signal;
}

void* XVfdDevice_errorOccurred_signal(XVfdDevice* dev, const char* message)
{
    if (dev) {
        const char* msg = message ? message : "未知错误";
        XVarList* args = XVarList_Create(XVar(const char*, msg));
        XObject_emitSignal((XObject*)dev, (size_t)XVfdDevice_errorOccurred_signal,
                           args, NULL, NULL, XEVENT_PRIORITY_NORMAL);
    }
    return (void*)(size_t)XVfdDevice_errorOccurred_signal;
}

#endif /* XVFD_DEVICE_ON */
#endif /* XVFD_ON */
