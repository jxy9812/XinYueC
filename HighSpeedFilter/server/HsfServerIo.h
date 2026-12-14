
/**
 * @file       HsfServerIo.h
 * @brief      服务端工业 IO 门面：多路 485 总线 + 模拟量站的统一编排与查询。
 * @details    [两路 485] 现场两路相互独立的 485 各自采集一侧，模块化拆分：
 *               io/HsfServerBus       —— 一路串口 = 一个 Hub + 客户端（建/停/看门狗）
 *               io/HsfServerIoVfd     —— 变频器站（链路 + 声明表装配 + 通道组 + 设备）
 *               io/HsfServerIoTempHum —— 温湿度站（FC04 ×2 + 负温解码）
 *               io/HsfServerIoAnalog  —— 模拟量站（TCP 8 路 4-20mA）
 *             本文件只做**编排**：按配置宏决定启哪几路、每路挂哪些站、
 *             装配顺序（open → 挂看门狗 → 各站 mount）与反向拆除顺序。
 *
 *             [2026-12-06 XIoData 第 4 代] 各站 mount 自带完整装配：
 *             站内自建 XModbusLink（登记块时自动分配虚拟地址并登记映射段、
 *             设调度时自动折算总线节拍与轮询区、启动采集时自动
 *             startPolling）+ XIoDataGroup + 品牌声明表（XIoTable）并
 *             自启采集。本模块**不再**建映射表、不再提交 Hub 映射/放开
 *             轮询区/设节拍/启动轮询（旧 HsfServerBus_createMapping/start
 *             已删除），也不再替各站换算陈旧阈值——门限 =
 *             max(块声明基线, 实际刷新周期 × 3) 由通道组统一判。
 *
 *             [为什么每路一个 Hub] XModbusHub 内部按「统一虚拟地址空间」
 *             编址。两路若共用一个 Hub，两边的输入寄存器 0x0000 段必然
 *             撞车（映射拒绝重叠段），且单飞轮询互相排队。
 *             每路一个 Hub ⇒ 每路一套独立地址空间，同型号站点的装配参数
 *             可以完全镜像。
 *
 *             [单路内多从站] 同一条 485 上变频器（站 2）与温湿度（站 4）
 *             共用该路的 Hub——各自独立的链路 + 通道组，一台从站一个
 *             链路；虚拟地址段由各自的 XModbusLink 自动分配，互不重叠。
 *
 *             线程模型：单线程事件循环；全部 API 须在 XCoreApplication
 *             事件循环内调用。
 */
#ifndef HSFSERVERIO_H
#define HSFSERVERIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include "CXinYueConfig.h"
#include <stdbool.h>
#include <stdint.h>

#include "HsfServerConfig.h"
#include "HsfServerBus.h"
#include "HsfServerIoVfd.h"
#include "HsfServerIoTempHum.h"
#include "HsfServerIoFlowMeter.h"
#include "HsfServerIoTurbidity.h"
#include "HsfServerIoAnalog.h"
#include "HsfServerIoDigital.h"
#include "HsfServerIoValve.h"
#include "HsfServerIoPump.h"

/** @brief 现场侧标识（两路 485 各管一侧；遥测/命令按侧寻址）。 */
typedef enum HsfSide {
    HsfSide_A = 0,      /**< A 侧（路 A 总线）。 */
    HsfSide_B = 1,      /**< B 侧（路 B 总线，预留）。 */
    HsfSide_Count = 2   /**< 侧数（数组边界，不是合法侧号）。 */
} HsfSide;

/**
 * @brief 启动 IO 装配（按配置宏逐路建总线 + 各站 + 轮询）。
 * @return 至少一路装配成功返回 true；全部失败返回 false（错误经日志输出）。
 * @note  幂等保护：已启动时直接返回 true。串口打不开（适配器缺失/被占用）
 *        只跳过该路，不阻断其它路与模拟量站。
 */
bool HsfServerIo_start(void);

/**
 * @brief 采集节拍配置（各设备采集周期；单位毫秒）。
 * @details 缺省值来自 HsfServerConfig.h 的编译期宏；INI 的 `collect/*` 一旦
 *          存在就覆盖它（`HsfServerIo_collectConfig` 读的就是"当前生效值"）。
 *          [第 4 代落点] 各站周期/开关由 XIoDataGroup_setSchedule 兑现
 *          （停用 = 停采，旧"最小发送间隔顶天文数字"的 hack 已删除）；
 *          周期改了，陈旧门限 = max(块基线, 实际刷新周期 × 3) 随组自动放大。
 */
typedef struct HsfCollectConfig {
    int vfdPollMs;         /**< 变频器（站2）各周期采集块的期望周期；0=不限（跟随品牌声明表）。 */
    int temphumPollMs;     /**< 温湿度（站4）块采集周期。 */
    int turbidityPollMs;   /**< 两台浊度的**缺省**（旧键；逐台键缺省时用它）。 */
    int turbidity1PollMs;  /**< 进水浊度仪（站1）。 */
    int turbidity2PollMs;  /**< 出水浊度仪（站3）。 */
    int flowmeterPollMs;   /**< 电磁流量计（站5）。 */
    int analogPollMs;      /**< 模拟量模块轮询周期（TCP，无总线）。 */
    int digitalPollMs;     /**< 数字量模块轮询周期（TCP，无总线）。 */
    /* [逐台开关 2026-11-10] 两台浊度仪是两台独立设备（站1/站3，型号与
     * 字节序都不同）：现场可能只装一台、或单独停采一台检修。旧的共同开关
     * `collect/turbidityEnabled` 降为缺省：缺逐台键时回落到它。
     * 第 4 代停用 = 对该站的块 setSchedule(…, false) 停采（按需读保留）。 */
    bool turbidity1Enabled; /**< 进水浊度仪（站1）。 */
    bool turbidity2Enabled; /**< 出水浊度仪（站3）。 */
    /* [逐设备开关 2026-11-11] Python 服务端一直消费这 5 个开关
     * （app.py start_polling 的 enable_*，远程改后 restart_polling 立即
     * 生效）。第 4 代口径：485 各站停用 = 该站周期采集块 setSchedule 停采；
     * 模拟量/数字量（各独占一个 TCP Hub）停用 = 站保留接口 setPollMs(0)
     * （内部同为组 setSchedule 停采）。 */
    bool vfdEnabled;        /**< 变频器（站2；缺省回落路 A 装配事实）。 */
    bool temphumEnabled;    /**< 温湿度（站4；缺省回落路 A 装配事实）。 */
    bool flowmeterEnabled;  /**< 电磁流量计（站5；缺省回落路 B 装配事实）。 */
    bool analogEnabled;     /**< 模拟量模块（TCP；缺省开）。 */
    bool digitalEnabled;    /**< 数字量模块（TCP；缺省回落 HSF_DIG_ENABLED）。 */
} HsfCollectConfig;

/**
 * @brief 取**当前生效**的采集节拍（已把 INI 覆盖算进去；未启动也给宏缺省）。
 * @param out 输出（调用方提供；可为 NULL）。
 */
void HsfServerIo_collectConfig(HsfCollectConfig* out);

/**
 * @brief 应用采集节拍（**运行期生效**，不必重启）。
 * @param cfg 目标值；NULL=从 INI 重新读一次。
 * @return 至少应用了一项返回 true。
 * @details 作用点（2026-12-06 XIoData 第 4 代）：
 *          · 温湿度/浊度仪×2 —— 各站保留的调度入口
 *            （HsfServerIoTempHum_applyCollect /
 *            HsfServerIoTurbidity_applyCollect，内部 = 通道组对块的
 *            XIoDataGroup_setSchedule：周期 + 启停）；
 *          · 流量计/变频器 —— 直对站通道组的周期采集块调
 *            XIoDataGroup_setSchedule（薄封装）。变频器遍历品牌声明表
 *            （XVfdM512_ioTable）里全部周期采集块；只写块与参数块（周期 0）
 *            永不参与。vfdPollMs<=0 = 不覆盖块周期（跟随声明表，旧
 *            "0=占满轮转"口径的第 4 代表达）；开关关闭 = 停采（旧
 *            "最小发送间隔顶天文数字"的 hack 已删除）；
 *          · 模拟量/数字量 —— TCP 站保留接口 setPollMs（0=停采，内部同为
 *            组 setSchedule）；
 *          · 陈旧阈值**不再由本模块换算下发**：门限 =
 *            max(块声明基线, 实际刷新周期 × 3) 由通道组统一判，周期改了
 *            门限自动放大（旧 hsfIoStaleMs/hsfIoTurbRoundStaleMs 已删除；
 *            变频器基线仍经保留的 HsfServerIoVfd_applyStaleMs 随周期刷新）。
 *          [为什么需要这个入口] 此前 `collect/*` 只写 INI、**没有任何消费者**
 *          ⇒ 远端设置里改采集时间永远"无效"。现在装配完成后应用一次，
 *          CONFIG_SET 时再应用一次。
 * @warning 只改节拍/停采门控，不动接线/块声明；非法值（<=0）按缺省处理。
 */
bool HsfServerIo_applyCollectConfig(const HsfCollectConfig* cfg);

/**
 * @brief 设置是否走模拟设备（运行期开关；须在 HsfServerIo_start 之前调用）。
 * @param enable true=全部从站换成进程内寄存器模型。
 * @details [用途] 设备拆走/没接线/CI 环境里也能把整条 C 链路跑通。
 *          上层代码一行不改：Hub 的缓存块/读组合并/写重发、链路 role 映射、
 *          设备层状态字与故障表、电磁阀超时与离线判定全部跑真实实现，
 *          变的只有"电信号从哪来"。
 * @note  默认值取编译期 HSF_SIM_MODE。命令行 `--sim` 会转调本函数。
 * @warning 模拟模式下所有写操作只写内存模型，**不会驱动真实继电器**。
 */
void HsfServerIo_setSimMode(bool enable);

/**
 * @brief 覆盖模拟阀的行程参数（须在 HsfServerIo_start 之前调用）。
 * @param moveMs 行程毫秒；0=用缺省（10000，现场真实节奏）；
 *               UINT32_MAX=阀卡死（永远不到位，验证"动作超时未到位"告警）；
 *               25000 之类超 20s 的值=行程过长（同样验证告警）。
 * @param noFeedback true=行程开关未接线（DI 恒 0，验证"无到位反馈"
 *                   检查接线"文案分支）。
 * @details [对齐 Python CLI] server_py 的 --sim-valve-move / --sim-valve-no-
 *          feedback 同款故障注入；C 侧由 main_server.c 的同名命令行转调。
 *          只影响 .13（阀挂载半区）的模型。
 */
void HsfServerIo_setSimValveOverride(uint32_t moveMs, bool noFeedback);

/**
 * @brief 当前是否处于模拟模式。
 */
bool HsfServerIo_simMode(void);

/**
 * @brief 停止并拆除全部装配（幂等；之后可重新 start）。
 */
void HsfServerIo_stop(void);

/**
 * @brief 跑一拍注入链路自愈看门狗（由服务端 tick 每拍调用）。
 * @param nowMs 当前单调毫秒（XDateTime_currentMSecsSinceEpoch）。
 * @return 本拍是否有链路执行了自愈动作（诊断用；正常恒 false）。
 *
 * @details [为什么需要] 现场实测（--sim 长时间运行 + 万次连接/断开压测）：
 *          首页温湿度变 `--℃`、流量计"无数据"、电磁阀六路间歇陈旧，重启
 *          服务端才恢复。根因是模拟/注入链路用的是进程内客户端，它**没有
 *          任何重连实现**：设备一旦被判失联（或轮询定时器被静默停摆），
 *          Hub 的泵就被 `state != Connected` 门槛永久挡住，读组再也不提交。
 *
 *          [作用范围] 只管**注入/模拟**链路：485 两路（HsfServerBus_*
 *          openWithClient 的）、数字量站、模拟量站。物理串口与真机 TCP
 *          装配不启用，行为一字不变。
 *
 *          [节奏与限频] 判据 = 设备状态 + 最后一次成功应答时刻；动作阶梯
 *          = 重开轮询总闸 → 重连 → 重挂设备定时器 → 断链重连。重试退避
 *          500ms 起指数增长、上限 10s；"重试中"日志 30s 一条，失联/恢复
 *          跃迁沿必打（现场据此确认自愈是否发生）。
 */
bool HsfServerIo_watchdog(uint64_t nowMs);

/* ==================== 按侧查询 ==================== */

/**
 * @brief 某侧是否已装配（该路总线打开且至少一个站挂上）。
 * @param side 侧号。
 */
bool HsfServerIo_sideReady(HsfSide side);

/**
 * @brief 取某侧的变频器设备（借用；控制经 XVfdDevice 动作 API 或 XVfdCodec）。
 * @param side 侧号。
 * @return 设备指针；该侧未装配或未挂变频器返回 NULL。@warning 禁释放。
 */
struct XVfdDevice* HsfServerIo_vfdDevice(HsfSide side);

/**
 * @brief 某侧变频器链路是否在线（Hub 层设备状态口径）。
 * @param side 侧号。
 */
bool HsfServerIo_vfdOnline(HsfSide side);

/**
 * @brief 取某侧温湿度站（借用；遥测取值/编码走它）。
 * @param side 侧号。
 * @return 站指针；未装配返回 NULL。@warning 禁释放。
 */
const HsfServerIoTempHum* HsfServerIo_tempHum(HsfSide side);

/**
 * @brief 取某侧电磁流量计站（借用；遥测取值/编码走它）。
 * @param side 侧号。
 * @return 站指针；未装配返回 NULL。@warning 禁释放。
 */
const HsfServerIoFlowMeter* HsfServerIo_flowMeter(HsfSide side);

/**
 * @brief 取某侧第 index 台浊度仪站（借用；遥测取值/编码走它）。
 * @param side 侧号。
 * @param index 台号（0=进水浊度仪，1=出水浊度仪；范围 HSF_TURBIDITY_COUNT）。
 * @return 站指针；未启动/该台未挂返回 NULL。@warning 禁释放。
 * @details 逐台查询而不是一次给两台：现场两台是独立接线（站号 1/3），
 *          某台没接时另一台必须照常显示——调用方按 NULL 单独降级。
 */
const HsfServerIoTurbidity* HsfServerIo_turbidity(HsfSide side, int index);

/**
 * @brief 解析「浊度仪实际装在哪一侧」。
 * @param requested 客户端请求里带的侧号（只是提示，可为空/过时）。
 * @return 该侧装了浊度仪就返回它；否则回落到**实际装配的那一侧**；
 *         两侧都没装则返回 requested。
 * @details [侧号是服务端装配事实，不该由客户端指定] 浊度仪挂哪条 485
 *          总线是部署参数（现场：B 侧 /dev/ttyS4），服务端一直在采集、
 *          一直知道；客户端只该问「浊度是多少」。早先快照按请求里的 side
 *          取设备，而客户端请求不带 side（默认 A 侧）⇒ 服务端去 A 侧找
 *          浊度仪（那儿根本没装）⇒ 回空帧 ⇒ 客户端页面恒"--"
 *          （2026-11-10 板端实测：同一台服务器，带 side=1 出
 *          v0_ntu=229/v1_ntu=4，不带 side 全空）。Python 服务端是
 *          「只按装配位置答」（不看 side），本函数把 C 端对齐到同一口径。
 */
HsfSide HsfServerIo_turbiditySide(HsfSide requested);

/**
 * @brief 解析「流量计实际装在哪一侧」（口径同 HsfServerIo_turbiditySide）。
 * @param requested 客户端请求里带的侧号（提示）。
 * @return 实际装配侧；两侧都没装则返回 requested。
 */
HsfSide HsfServerIo_flowMeterSide(HsfSide requested);

/* ==================== 兼容单侧查询（A 侧） ==================== */

/**
 * @brief 查变频器故障码的品牌中文文本（与具体侧无关，品牌函数）。
 * @param code 故障码（品牌原值）。
 * @return 静态常量文本（禁释放）；未知码返回 NULL。
 */
const char* HsfServerIo_vfdFaultText(uint16_t code);

/* ==================== 模拟量站（与 485 无关） ==================== */

/**
 * @brief 读全部模拟量通道（工程值换算后）。
 * @param outMA 输出数组（调用方提供，至少 HSF_AI_CHANNELS 个；mA）。
 * @param outValid 输出各通道有效标志（调用方提供；可为 NULL）。
 * @param maxCount 输出数组容量。
 * @return 实际写入的通道数（0=未装配）。
 */
int HsfServerIo_aiValues(double* outMA, bool* outValid, int maxCount);

/**
 * @brief 读全部模拟量通道原始寄存器值（毫伏口径，排查真相用）。
 * @param outRaw 输出数组（调用方提供）。
 * @param outValid 输出各通道有效标志（可为 NULL）。
 * @param maxCount 输出数组容量。
 * @return 实际写入的通道数（0=未装配）。
 */
int HsfServerIo_aiRawValues(int32_t* outRaw, bool* outValid, int maxCount);

/* ==================== 数字量模块（16DI/16DO，Modbus-TCP） ==================== */

/**
 * @brief 数字量站是否已装配。
 */
bool HsfServerIo_digitalReady(void);

/**
 * @brief 读 DI / DO 位图（bit n = 通道 n）。
 * @param outDi 输出 DI 位图（可为 NULL）；outDo 输出 DO 位图（可为 NULL）。
 * @param outValid 输出数据是否有效（可为 NULL）。
 * @return 至少一个位图有有效数据返回 true。
 */
bool HsfServerIo_digitalMasks(uint32_t* outDi, uint32_t* outDo, bool* outValid);

/**
 * @brief 读 DI 位图（**只看 DI 自己的有效性**；自动模式按钮/急停闸用）。
 * @param outDi 输出 DI 位图（bit n = DI 通道 n；可为 NULL）。
 * @param outValid 输出 DI 数据是否有效（可为 NULL；从未采到 = false）。
 * @return 有有效 DI 数据返回 true。
 * @details [为什么不等同于 digitalMasks] 后者的 valid = DI || DO——DO 回显
 *          先到也会把 valid 顶成 true，按钮/急停这类**只吃 DI**的判据若
 *          拿它当真，会在 DI 首帧未到时把"未知"读成 0（急停被当成按下）。
 *          与 HsfServerIo_valvePoll 的 DI 取数同源（HsfServerIoDigital_readDi）。
 */
bool HsfServerIo_digitalDi(uint32_t* outDi, bool* outValid);

/**
 * @brief 写单路 DO（走 FC05 单点写；通道号按配置的起始地址换算）。
 * @param channel 通道号（0..channels-1）。
 * @param on 目标值。
 * @return 已受理返回 true。
 */
bool HsfServerIo_digitalWrite(int channel, bool on);

/**
 * @brief 读 DO 位图（Hub 缓存；按钮组**灯回读**用，2026-11-12 灯跟随）。
 * @param outDo 输出 DO 位图（bit n = DO 通道 n；可为 NULL）。
 * @param outValid 输出 DO 数据是否有效（可为 NULL）。
 * @return 有有效 DO 数据返回 true。
 * @details 与 Python buttons._apply_lamps 的 ctx.read_do() 同源同义——
 *          每拍回读实际电平、与目标不一致才补写（外部把 DO 清零后灯能
 *          自愈，不会"灭一次就永远不亮"；板端 2026-11-06 实锅口径）。
 */
bool HsfServerIo_digitalDo(uint32_t* outDo, bool* outValid);

/** @brief 数字量站点数（未装配返回 0）。 */
int HsfServerIo_digitalCount(void);

/**
 * @brief 用当前 DI 刷新电磁阀组状态（含动作超时判定）。
 * @note  由服务端 tick 每拍调用；内部读 DI 位图 → poll →（可选）写动作。
 */
void HsfServerIo_valvePoll(uint64_t nowMs);

/**
 * @brief 电磁阀组读取入口（借用；未装配返回 NULL）。
 */
const HsfServerIoValve* HsfServerIo_valves(void);

/**
 * @brief 电磁阀控制：查配置 → 校验 → 写 DO。
 * @param index 路序。
 * @param wantOpen true=开阀。
 * @param outErr 失败原因（UTF-8；容量 cap）。
 * @return 已下发返回 true。
 * @note  动作出口是"单点写对应 DO"：开=写 1，关=写 0。
 *        反馈到位由 HsfServerIo_valvePoll 判读，本函数不阻塞等待。
 */
bool HsfServerIo_valveSet(int index, bool wantOpen, char* outErr, int cap);

/**
 * @brief 取走某一路**本拍新产生**的阀告警（取走即消费）。
 * @param index 路序（0..HSF_VALVE_COUNT-1）。
 * @param outKind 输出告警类型（HsfValveAlarmKind）。
 * @param outText 输出告警文字缓冲；可为 NULL。
 * @param cap outText 容量。
 * @return 有告警返回 true（并已消费该条）。
 * @note 告警是**事件**：一条只该推一次。调用方在每拍 valvePoll 之后遍历
 *       各路取一遍，取到就推 HSF_TOPIC_VALVE_ALARM。取走语义天然防重复，
 *       故这里无需调用方另记"已推过"。
 */
bool HsfServerIo_valveTakeAlarm(int index, int* outKind, char* outText, int cap);

/* ==================== 进水泵（1 台，只有输出、无反馈） ==================== */

/**
 * @brief 进水泵组读取入口（借用；未装配返回 NULL）。
 */
const HsfServerIoPump* HsfServerIo_pumps(void);

/**
 * @brief 用当前 DO 回显刷新泵组命令状态（含外部改动接管）。
 * @note  由服务端 tick 每拍调用（先 poll 再编码，同一拍数据自洽）。
 */
void HsfServerIo_pumpPoll(void);

/**
 * @brief 进水泵控制：查配置 → 校验（幂等/离线/未配置）→ 写 DO。
 * @param index 泵号（0 起）。
 * @param on true=启动（接触器吸合）。
 * @param outErr 失败原因（UTF-8；容量 cap；"已处于该状态"属幂等成功，
 *               本函数返回 true 且不再写）。
 * @param cap outErr 容量。
 * @return 受理返回 true（含幂等"已是该状态"）。
 */
bool HsfServerIo_pumpSet(int index, bool on, char* outErr, int cap);

/* ==================== 诊断 ==================== */
/**
 * @brief 取某路总线的 Hub（借用；缓存读/抓帧排查用）。@warning 禁释放。
 */
struct XModbusHub* HsfServerIo_busHub(HsfSide side);

/**
 * @brief 取某路总线在 Hub 里的设备句柄（统计口径用；未装配/未就绪返回 -1）。
 */
int HsfServerIo_busDeviceId(HsfSide side);

/**
 * @brief 某侧 485 总线是否通讯在线（该路 Hub 的串口设备处于 Connected）。
 * @param side 侧号。
 * @return 在线返回 true；未装配/串口断开返回 false。
 * @note 用总线自己的设备句柄（不是硬编码 0），避免误报"串口断开"。
 */
bool HsfServerIo_busOnline(HsfSide side);

/**
 * @brief 取模拟量站的 Hub（借用）。@warning 禁释放。
 */
struct XModbusHub* HsfServerIo_hub(void);

/**
 * @brief 取数字量站的 Hub（借用；与 HsfServerIo_hub 同款诊断口径）。
 * @return 未装配返回 NULL。@warning 禁释放。
 * @details [为什么补 2026-11-11] 采集配置回归锁要断言「digitalPollMs/
 *          digitalEnabled 真的落到了数字量 Hub 的设备节拍上」，而数字量站
 *          实例在 HsfServerIo.c 的私有 s_io 里——没有这个访问器就够不着。
 */
struct XModbusHub* HsfServerIo_digitalHub(void);

/**
 * @brief 直读某侧总线 Hub 缓存的保持寄存器字（诊断用）。
 * @return 值；未装配或未命中返回 -1。
 */
int HsfServerIo_debugHubHr(HsfSide side, uint16_t vaddr);

#ifdef __cplusplus
}
#endif
#endif /* HSFSERVERIO_H */
