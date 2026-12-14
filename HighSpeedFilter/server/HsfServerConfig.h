
/**
 * @file       HsfServerConfig.h
 * @brief      服务端部署常量（编译期宏；现场改这里）。
 * @details    [两路 485] 现场有两路相互独立的 RS485 总线，各自采集一侧：
 *               - 路 A（现役）：变频器（M512）+ 温湿度变送器 共用同一条总线，
 *                 走一个串口、一个 XModbusHub，靠从站号区分；
 *               - 路 B（预留）：两台浊度仪 + 一台流量计，串口/站号先占位，
 *                 **HSF_BUS_B_ENABLED=0 时不建立任何对象**（连串口都不打开），
 *                 插上第二个 USB-485 适配器后改端口名 + 置 1 即可启用。
 *             每路总线一个独立 XModbusHub ⇒ 两路的统一虚拟地址空间互不干扰
 *             （否则两路的输入寄存器 0x0000 段必然撞车）。
 *
 *             另有一路 Modbus-TCP 模拟量模块（8 路 4-20mA），与 485 无关，
 *             自己一个 Hub。
 *
 *             运行期可覆盖项（监听端口/遥测周期）走 HsfServerSettings（落盘）。
 */
#ifndef HSFSERVERCONFIG_H
#define HSFSERVERCONFIG_H

/* ==================== 模拟设备模式（全 C 端联调开关） ==================== */

/**
 * @brief 是否用**进程内模拟设备**替代全部真实从站（1=是，0=接真设备）。
 * @details [这个开关做什么] 置 1 后，服务端装配时把每个站的 Modbus 客户端
 *          换成 XModbusVirtualClient（进程内寄存器模型应答）：
 *            · 485 两路：变频器(站2) / 温湿度(站4) / 流量计(站5) 各绑一个模型；
 *            · 数字量站：按 HSF_DIG_HOST_EXT 决定台数——非空则主 + 扩展各绑
 *              一个 16 点模型（合成 32 点）；为空（当前现场）则只绑一台 16 点；
 *            · 模拟量站：8 路 4-20mA 模型。
 *          **上层代码一行不改**——Hub 的缓存块/读组合并/写重发、链路层的
 *          role 映射、设备层的状态字/故障表/单位解析、电磁阀的超时与离线
 *          判定，全部跑真实实现。变的只有"电信号从哪来"。
 *
 *          [为什么要这个开关] 设备拆走/没接线/CI 环境里也能把整条 C 链路跑
 *          通；`HsfServer --sim` 可在任意机器上起一个"有数据"的服务端，
 *          客户端（C 或 Python）据此联调，不需要任何硬件。
 *
 *          [不模拟什么] 传输层（帧格式/分片/超时/总线仲裁）。要测传输层
 *          请起真串口或 XModbusTcpServer（现有 xmodbus-hub 套件即如此）。
 *
 * @note 默认 0（接真设备）。命令行 `--sim` 可在运行期打开，无需重新编译。
 * @warning 模拟模式下**所有写操作都只写内存模型**，不会驱动真实继电器。
 *          这正是安全默认值：不可能误动现场设备。
 */
#ifndef HSF_SIM_MODE
#define HSF_SIM_MODE            0
#endif

/** @brief 模拟模式下的数字量点数（.12 + .13 各 16 点）。 */
#define HSF_SIM_DIG_CHANNELS_PER_DEV  16

/* ==================== 485 总线（两路独立，各自一套链路参数） ==================== */

/** @brief 总线路数（数组容量；不代表全部启用）。 */
#define HSF_BUS_COUNT           2

/* ---------------- 路 A（现役：变频器 + 温湿度共用同一条 485） ---------------- */

/** @brief 路 A 串口号（换口改这一行）。
 *  @note  [可覆盖] 板端交叉构建用 -DHSF_BUS_A_PORT='"/dev/ttyS3"' 覆盖
 *        （115200 与板端一致；路 B 的 HSF_BUS_B_PORT 本就有 #ifndef 守卫，
 *         同样可用 -D 覆盖——两路端口都不必改头文件）。 */
#ifndef HSF_BUS_A_PORT
#define HSF_BUS_A_PORT          "COM17"
#endif

/** @brief 路 A 是否启用（1=装配并轮询，0=整路跳过）。 */
#define HSF_BUS_A_ENABLED       1

/** @brief 路 A 波特率（bps；M512 面板 PD-00 与温湿度 000BH=7 均 115200）。 */
#define HSF_BUS_A_BAUDRATE      115200

/** @brief 路 A 单帧请求超时（毫秒；错误帧滞留靠重试自愈）。 */
#define HSF_BUS_A_TIMEOUT_MS    400

/** @brief 路 A 重试次数（≥1 才能把滞留的错误帧冲掉）。 */
#define HSF_BUS_A_RETRIES       1

/**
 * @brief 总线节拍基准（毫秒）——自愈看门狗的停滞阈值估算与定时器重挂兜底。
 * @note  [第 4 代] 各站真实的采集节拍由品牌声明表的块期望周期与
 *        XIoDataGroup_setSchedule 决定（XModbusLink 自动折算总线拍长
 *        与从站帧间隔），本值**不再参与装配**；只在注入链路看门狗
 *        （HsfServerBus_armWatchdog）里作参考基准（停滞阈值 = 本值 × 20，
 *        夹在 2~5s）。
 */
#define HSF_BUS_A_SCAN_MS       20

/* ---------------- 路 B（电磁流量计） ---------------- */

/**
 * @brief 路 B 是否启用。
 * @note  [2026-11-04 实锅] 这是**编译期宏**，改默认值会连带改掉所有从本树
 *        编出来的 HsfServer.exe —— 包括别的会话/别人正在跑的那个。当时把
 *        默认值改成 1 之后，另一个会话启动 6100 时也去开 COM18，串口只有
 *        一根，两边互相踢（打开错误码=3）。
 *        因此默认保持 **0（关闭）**；要用路 B 的部署在构建时覆盖：
 *          cmake -DHSF_BUS_B_ENABLED=1 ...   或本文件显式打开后再编。
 *        独立验证通道见 CMakeLists 的 HsfServerFlow 目标（同源码另出 exe）。
 */
#ifndef HSF_BUS_B_ENABLED
#define HSF_BUS_B_ENABLED       0
#endif

/** @brief 路 B 串口号。 */
#ifndef HSF_BUS_B_PORT
#define HSF_BUS_B_PORT          "COM18"
#endif

/** @brief 路 B 波特率（bps；电磁流量计实测 9600，参数 0x0002=5）。 */
#ifndef HSF_BUS_B_BAUDRATE
#define HSF_BUS_B_BAUDRATE      9600
#endif

/** @brief 路 B 单帧请求超时（毫秒）。 */
#define HSF_BUS_B_TIMEOUT_MS    500

/** @brief 路 B 重试次数。 */
#define HSF_BUS_B_RETRIES       1

/** @brief 路 B 节拍基准（毫秒；语义同 HSF_BUS_A_SCAN_MS，仅看门狗用）。 */
#define HSF_BUS_B_SCAN_MS       20

/* ---- 每路挂哪些站（1=挂，0=跳过） ---- */

/** @brief 路 A 是否挂变频器站。 */
#define HSF_BUS_A_HAS_VFD       1

/** @brief 路 A 是否挂温湿度站。 */
#define HSF_BUS_A_HAS_TEMPHUM   1

/** @brief 路 B 是否挂变频器站（路 B 只挂流量计）。 */
#define HSF_BUS_B_HAS_VFD       0

/** @brief 路 B 是否挂温湿度站（路 B 只挂流量计）。 */
#define HSF_BUS_B_HAS_TEMPHUM   0

/** @brief 路 B 是否挂电磁流量计站。 */
#define HSF_BUS_B_HAS_FLOWMETER 1

/** @brief 路 A 是否挂电磁流量计站（路 A 是变频器总线，不挂）。 */
#define HSF_BUS_A_HAS_FLOWMETER 0

/* ==================== 变频器（M512/513，Modbus-RTU 从站） ==================== */

/** @brief 变频器从站站号（面板 PD-02=2；两路同站号，靠串口区分）。 */
#define HSF_VFD_UNIT_ID         2

/**
 * @brief 变频器站各周期采集块的**期望周期**（毫秒；运行期经
 *        XIoDataGroup_setSchedule 下发到品牌声明表的全部周期采集块）。
 * @note  [第 4 代] 0 = 不覆盖（跟随 XVfdM512_ioTable 声明的块周期，即旧
 *        「0=占满轮转」口径的第 4 代表达；注意组的 periodMs=0 是「停采」，
 *        本值 0 绝不直下发）。总线拍长与从站帧间隔由 XModbusLink 按块
 *        期望周期自动折算。当前设 0：变频器是快设备，跟随声明表节奏。
 *        停用变频器走 collect/vfdEnabled（enabled=false 停采）。
 */
#define HSF_VFD_MIN_POLL_MS     0

/** @brief 变频器动作监督超时（毫秒；28 组轮转实测需 8s 档）。 */
#define HSF_VFD_ACTION_MS       8000

/** @brief 变频器状态快照发布周期（毫秒）。 */
#define HSF_VFD_STATUS_MS       200

/**
 * @brief 变频器快照陈旧**基线**（毫秒；最终门限由通道组按实际刷新周期放大）。
 * @details [为什么要有基线 2026-11-10 现场"变频器 --- 循环"]
 *          变频器的数据刷新节拍是**总线轮转**（一圈 = 本站轮询块数 × 拍长），
 *          固定阈值短于一圈 ⇒ 每隔两拍就判陈旧、掩码清零 ⇒ 客户端变频器
 *          在「---」与真值之间来回闪。
 *          口径（第 4 代）：块基线 = max(本宏, 轮转周期 × 2)（由
 *          HsfServerIoVfd_applyStaleMs 按组内实际刷新周期算，运行期随采集
 *          配置刷新）；最终门限 = max(块基线, 实际刷新周期 × 3) 由通道组
 *          统一判，基线只能抬长、抬不短。
 */
#define HSF_VFD_STALE_MS        3000

/* ==================== 温湿度变送器（中盛 ZS-SHT30-1T-1H，Modbus-RTU 从站） ==================== */

/**
 * @brief 温湿度从站站号（实测 4；寄存器 000AH=4）。
 * @note  取数只用 FC04 读输入寄存器 0000H × 2；块读上限 20、不支持 FC10、
 *        非法请求静默丢弃——约束见 docs/温湿度采集模块_探测与验证_20261104.md。
 */
#define HSF_TEMPHUM_UNIT_ID     4

/**
 * @brief 温湿度块采集周期（毫秒；运行期经 HsfServerIoTempHum_applyCollect
 *        → XIoDataGroup_setSchedule 下发）。
 * @note  温湿度物理更新率 30Hz/通道，500ms 采样绰绰有余。周期改了，
 *        陈旧门限由通道组按「实际刷新周期 × 3」自动放大。
 */
#define HSF_TEMPHUM_MIN_POLL_MS 500

/** @brief 温湿度块陈旧**基线**（毫秒；最终门限 = max(本值, 实际刷新周期×3)
 *         由通道组判）。 */
#define HSF_TEMPHUM_STALE_MS    5000

/**
 * @brief 陈旧门限相对实际刷新周期的倍数（门限 = 实际刷新周期 × 本倍数）。
 * @details [为什么必须有这条] 陈旧阈值与采集周期是**两个独立的量**，但
 *          它们有硬约束：**门限必须 ≥ 采集周期**，否则两拍之间值必然
 *          被判陈旧 ⇒ 界面显示 "--"。
 *          实锅（2026-11-10 现场）：用户把温湿度采集周期改成 1 分钟，
 *          几秒后主界面温湿度就变成 "--" —— 周期 60000ms > 固定 stale
 *          5000ms，值在下一拍到达前必然"过期"。
 *          [第 4 代落点] 本判定已内建在通道组（XIoDataGroup.h 的
 *          XIO_STALE_PERIOD_MULT，与本宏同值 3）：门限 =
 *          max(块声明基线, 实际刷新周期 × 倍数)。本宏保留给测试推期望值
 *          与 HsfServerBus.c 的看门狗阈值（poll×20，夹在 2~5s）同思路
 *          口径参照：阈值跟着周期走，而不是写死。
 */
#define HSF_STALE_FROM_POLL_MULT 3u

/**
 * @brief 温湿度采样拍周期（毫秒；**已由块周期采集取代，保留以免破坏
 *        外部引用**）。
 * @note  第 4 代起站层不再自设采样定时器：块数据经 blockUpdated 推送，
 *        静止量的「拍」由通道组按块实际刷新周期判，无需站层补拍。
 */
#define HSF_TEMPHUM_SAMPLE_MS   1000

/**
 * @brief 温湿度寄存器（FC04 输入寄存器）在本路虚拟空间的起点。
 * @note  避开 0x0000：同总线的浊度仪/流量计将来也大概率走输入寄存器低段，
 *        留 0x0000~0x00FF 给它们；变频器走保持寄存器/线圈，与 IR 区不冲突。
 */
#define HSF_TEMPHUM_VADDR       0x0100

/* ==================== 路 B · 电磁流量计（上自仪 LD / L_mag B 系列） ==================== */

/**
 * @brief 流量计从站站号（**实测 5**，非默认 1；参数 0x0001 读回 = 5）。
 * @note  实测记录见 docs/LD电磁流量计_RS485通讯实测与使用指南_20261104.md。
 */
#define HSF_FLOWMETER_UNIT_ID   5

/**
 * @brief 流量计寄存器在路 B 虚拟空间的起点。
 * @note  该路只挂流量计一台，用低段即可；避开 0x0000 留给将来可能加的站。
 */
#define HSF_FLOWMETER_VADDR     0x0200

/**
 * @brief 流量计块陈旧**基线**（毫秒；最终门限 = max(本值, 实际刷新周期×3)
 *         由通道组判）。
 * @note  管道静止时数值恒定；第 4 代「块 = 一帧」保证静止量也每拍刷新一次
 *        时刻（链路对稳定块发周期心跳），无需站层补拍。
 */
#define HSF_FLOWMETER_STALE_MS  5000

/**
 * @brief 流量计采样拍周期（毫秒；**已由块周期采集取代，保留以免破坏
 *        外部引用**）。
 * @note  第 4 代起站层不再自设采样定时器（要最新值走
 *        HsfServerIoFlowMeter_sampleNow 的显式读）。
 */
#define HSF_FLOWMETER_SAMPLE_MS 1000

/**
 * @brief 流量计块采集周期（毫秒；运行期经组 setSchedule 下发，见
 *        HsfServerIo_applyCollectConfig）。
 * @note  流量计是快设备（22 个寄存器一条帧，RTT 数毫秒），但工艺上流量
 *        不需要 20ms 级刷新；500ms 与温湿度同档，减少总线占用。
 * @note  [站 1 恢复期的关系] 流量计（IR）与浊度仪（HR）同周期时
 *        「流量计帧尾 → 站 1 帧头」很近——落在站 1 的恢复期
 *        死区（ttyS4 实测：站 5 的 49 字节帧后站 1 要 ≥125ms，200ms 稳定）。
 *        这道间隙**不靠改节拍**（改周期只会让漂移周期性扫过坏相位），
 *        而是给站 1 配了发帧前静默闸 HSF_TURBIDITY1_TX_QUIET_MS（见下）。
 *        改本值与站 1 的恢复期无耦合，可独立调整。
 */
#define HSF_FLOWMETER_MIN_POLL_MS 500

/* ==================== 路 B · 浊度仪 ×2（与流量计共用同一条 485） ==================== */

/**
 * @brief 浊度仪台数（两台，同一 485 口不同站号）。
 * @note  与 Python 侧 hsfsrv/proto.py 的 HSF_TURBIDITY_COUNT 同值。两台在
 *        工艺上分别测「原水」与「出水」，成对显示、成对刷新。
 */
#define HSF_TURBIDITY_COUNT     2

/**
 * @brief 浊度仪 1 站号（WZT-701A，仪表"机号设置"菜单里设的那个值）。
 * @brief 浊度仪 2 站号（ZHEYI-5100ZDY）。
 * @note  [2026-11-09 实测定案：1 / 2，不是 1 / 3] 板端 ttyS4 总线在线普查
 *        1~20（docs/HSF板端ttyS4三设备取数实测总表_20261109.md 附录 B）：
 *        站 1/2/5 有应答，**站 3 不存在**（零应答）；旧占位 1/3 作废。
 *        [站号要改就改这两个定义] 用户明示「站 2 这台浊度仪后面要换，
 *        站号等要可以修改」——现场在仪表面板改机号后，**只需改下面两行**
 *        重新编译即可，装配（HsfServerIo/HsfServerIoSim）与显示名全部
 *        跟着这两个宏走，没有第二处要同步。按 2026-11-05 的既定决策
 *        （见 HsfServerSettings.h「数字量/电磁阀：参数在头文件」），站号
 *        属于现场接线/部署参数，**不进 INI**，与设备一起版本化。
 */
#define HSF_TURBIDITY1_UNIT_ID  1
#define HSF_TURBIDITY2_UNIT_ID  3

/**
 * @brief 浊度仪寄存器在路 B 虚拟空间的起点（第一台 / 第二台）。
 * @note  每台占各自 HSF_TURBIDITYx_REG_COUNT 个保持寄存器，第二台起点
 *        = 本值 + 第一台的寄存器数（当前 2）⇒ 0x0302。
 *        路 B 现用段：0x0200~0x0215 流量计、0x0300 起浊度仪，互不重叠。
 */
#define HSF_TURBIDITY_VADDR     0x0300
#define HSF_TURBIDITY2_VADDR    (HSF_TURBIDITY_VADDR + (uint16_t)HSF_TURBIDITY1_REG_COUNT)

/**
 * @brief 浊度仪寄存器起始地址（仪表侧，FC03 读 0x0000 起）。
 * @note  站 1 手册 4.3.10.2 的测试命令即 `01 03 00 00 00 02`；站 2 实测
 *        同样从 0x0000 起（×2 浊度 / ×4 浊度+温度）。两台同址。
 */
#define HSF_TURBIDITY_REMOTE_ADDR 0x0000u

/**
 * @brief 每台浊度仪一条帧读的寄存器数。
 * @note  [2026-11-09 实测分台] 站 1（WZT-701A）只有浊度一个 32 位量
 *        = 2 个寄存器；站 2（ZHEYI-5100ZDY）**一帧读 ×4**（浊度 + 温度
 *        同刻快照，实测文档 §5.2/§5.4：前两字浊度、后两字温度）。站 2
 *        按 ×4 读是"同刻"口径——分两次读会拿到两个时刻的浊度/温度。
 *        改站号/换表时若新表不带温度，把 HSF_TURBIDITY2_REG_COUNT 改回 2
 *        即可（温度通道自然缺席，其余逻辑不变）。
 */
#define HSF_TURBIDITY1_REG_COUNT  2
#define HSF_TURBIDITY2_REG_COUNT  4

/**
 * @brief 每台浊度仪的 32 位量字序（XTurbidityMeterWordOrder 枚举值）。
 * @note  [2026-11-09 实测：两家字节序不同，不能共用一套解码]
 *          0 = LowHigh（CDAB，低字在前）——站 1 WZT-701A（手册 4.3.10.2
 *              + 实测帧 8F 5C 40 12 → 2.29 NTU）；
 *          1 = HighLow（ABCD，高字在前）；
 *          2 = Dcba（整字节反序 = 小端 float32）——站 2 ZHEYI-5100ZDY
 *              （实测帧 4F DD 37 3D → 0.0449 NTU；按旧 CDAB 口径会解出
 *              1.1e-5 的假数且不报错，实测文档 §5.3 四口径对照）。
 *        站 1 的解码语义一个比特都不能变（现有全量回归绿着）——改字序
 *        只动 HSF_TURBIDITY2_WORD_ORDER 这一类。
 */
#define HSF_TURBIDITY1_WORD_ORDER 0
#define HSF_TURBIDITY2_WORD_ORDER 2

/**
 * @brief 浊度仪功能码：FC03（读保持寄存器）。
 * @note  [手册明确是 03 不是 04] 站 1 手册 4.3.10.2 的测试命令是
 *        `01 03 00 00 00 02`；站 2 实测 FC03/FC04 都通但**应答恒回 03**
 *        （实测文档 §5.5），故两台统一走 FC03。这与温湿度（FC04）和
 *        流量计（FC04）不同，写错会被从站拒绝或静默丢弃，表现为
 *        "仪表在线但读数一直是 0"。
 */
#define HSF_TURBIDITY_FUNCTION    3

/** @brief 浊度仪块陈旧**基线**（毫秒；最终门限 = max(本值, 实际刷新周期×3)
 *         由通道组判；经站 mount 的 staleMs 形参下发）。 */
#define HSF_TURBIDITY_STALE_MS  5000

/**
 * @brief 浊度仪采样拍周期（毫秒；**已由块周期采集取代，保留以免破坏
 *        外部引用**）。
 * @note  第 4 代起站层不再自设采样定时器：块数据经 blockUpdated 推送。
 *        水样浊度是分钟级慢变量，1s 一拍绰绰有余。
 */
#define HSF_TURBIDITY_SAMPLE_MS 1000

/**
 * @brief 浊度仪块采集周期（毫秒；逐台独立，运行期经
 *        HsfServerIoTurbidity_applyCollect → 组 setSchedule 下发）。
 * @note  与 Python 侧 turbidity_poll_ms 同值（500ms）。浊度是慢变量，
 *        500ms 与温湿度/流量计同档，减少总线占用。
 */
#define HSF_TURBIDITY_MIN_POLL_MS 500

/**
 * @brief 每台浊度仪发帧前的**总线静默期**（毫秒；0=不设闸）。
 * @note  [2026-11-09 板端实测硬结论] 站 5 流量计的 49 字节长帧收完**立刻**
 *        问站 1 → 几乎零应答（0ms 间隙 2/10），≥100~125ms 才恢复，
 *        **200ms 稳定 10/10**；站 2 完全免疫（0ms 也 10/10）。
 *        （docs/HSF板端ttyS4三设备取数实测总表_20261109.md §8。）
 *        [为什么不靠轮询节拍错相] Hub 的读组序是**区优先**（流量计 IR
 *        恒排在浊度 HR 之前，与装配顺序无关），三站同周期下「流量计帧尾
 *        → 站 1 帧头」恒 ≈ 一个扫描节拍（20ms）——恰好落进恢复期死区；
 *        改各站周期只会让相对相位漂移、周期性扫过坏相位，不构成保证。
 *        故站 1 配 200ms 静默闸（第 4 代经站 mount 的 txQuietMs 形参落到
 *        链路从站约束 XModbusHubUnitLimits.m_preTxQuietMs 生效）：
 *        站 1 的帧发出前要求该串口上一笔事务收口已 ≥200ms，不足则本拍
 *        跳过、下一拍再试（站 3 不受影响照常发）。
 *        [换表时] 新表若没有恢复期问题，把 HSF_TURBIDITY1_TX_QUIET_MS
 *        改回 0 即可。
 */
#define HSF_TURBIDITY1_TX_QUIET_MS 200
#define HSF_TURBIDITY2_TX_QUIET_MS 0

/**
 * @brief 浊度仪遥测推送周期（毫秒）。
 * @note  与 Python 侧 TURBIDITY_PUSH_MS 同值。采集节拍 500ms，按 500ms 推
 *        刚好一拍一推；再快只是重复同一份缓存。
 */
#define HSF_TURBIDITY_PUSH_MS   500

/* ==================== 模拟器保真旋钮（--sim 虚拟从站应答路径） ====================
 * [口径来源] docs/HSF板端ttyS4三设备取数实测总表_20261109.md（2026-11-09 板端
 * 全量实测）：三台仪表的应答时延（§1.1「响应时延」列）与站 1 的长帧后恢复期
 * （§8）。虚拟从站把这些行为带上，主站的站间间隙 / 发帧前静默闸才能在长稳
 * 里被真实锻炼（否则模拟器永远零时延，间隙逻辑成了只跑不验的死代码）。
 * [要压时长就 -D 覆盖] 时延会占用总线（三站合计约 140ms/轮，路 B 各站
 * 500ms 级周期下占用 ≈28%，见 HsfServerIoSim.c 注记）；需要更快联调时可用
 * -DHSF_SIM_TURBIDITY1_REPLY_MS_MIN=0 等把任一档清零，缺省=文档实测值。
 * Python 侧同款旋钮在 hsfsrv/config.py 的 sim 节（两端逐值同口径）。 */
/** @brief 站 1 WZT-701A 应答时延（毫秒区间，应答前按站号随机取值）。 */
#ifndef HSF_SIM_TURBIDITY1_REPLY_MS_MIN
#define HSF_SIM_TURBIDITY1_REPLY_MS_MIN   37
#endif
#ifndef HSF_SIM_TURBIDITY1_REPLY_MS_MAX
#define HSF_SIM_TURBIDITY1_REPLY_MS_MAX   43
#endif
/** @brief 站 2 ZHEYI-5100ZDY 应答时延（毫秒区间）。 */
#ifndef HSF_SIM_TURBIDITY2_REPLY_MS_MIN
#define HSF_SIM_TURBIDITY2_REPLY_MS_MIN   31
#endif
#ifndef HSF_SIM_TURBIDITY2_REPLY_MS_MAX
#define HSF_SIM_TURBIDITY2_REPLY_MS_MAX   33
#endif
/** @brief 站 5 LD 流量计应答时延（毫秒区间；49 字节长帧，最慢的一台）。 */
#ifndef HSF_SIM_FLOWMETER_REPLY_MS_MIN
#define HSF_SIM_FLOWMETER_REPLY_MS_MIN    68
#endif
#ifndef HSF_SIM_FLOWMETER_REPLY_MS_MAX
#define HSF_SIM_FLOWMETER_REPLY_MS_MAX    69
#endif
/**
 * @brief 站 1 的「长帧后恢复期」窗口（毫秒；0 = 关闭该建模）。
 * @note  站 5 的 49 字节帧收口后 100~125ms 内站 1 对任何请求无应答
 *        （实测 0ms 2/10、75ms 0/10、125ms 起 10/10，§8.3）——本窗口取
 *        实测门槛 125ms；主站侧的规避闸是 HSF_TURBIDITY1_TX_QUIET_MS=200
 *        （刻意大于本窗口 ⇒ 模拟联调时站 1 不掉线）。
 */
#ifndef HSF_SIM_RECOVERY_MS
#define HSF_SIM_RECOVERY_MS               125
#endif

/** @brief 路 B 是否挂浊度仪站（1=挂两台，0=跳过）。 */
#define HSF_BUS_B_HAS_TURBIDITY 1

/** @brief 路 A 是否挂浊度仪站（按现场接法，浊度仪在路 B）。 */
#define HSF_BUS_A_HAS_TURBIDITY 0


/* ==================== 模拟量输入模块（中盛 8 路 4-20mA，Modbus-TCP 从站） ==================== */

/** @brief 模拟量模块主机地址。 */
#define HSF_AI_HOST             "192.168.0.11"

/** @brief 模拟量模块 TCP 端口。 */
#define HSF_AI_TCP_PORT         8234

/** @brief 模拟量模块 Unit ID（实测 1）。 */
#define HSF_AI_UNIT_ID          1

/** @brief 模拟量轮询周期（毫秒；手册 30Hz/通道更新率，200ms 足够）。
 *  @note  运行期经站保留接口 HsfServerIoAnalog_setPollMs 下发（第 4 代
 *         内部 = 组 setSchedule；0=停采）。 */
#define HSF_AI_POLL_MS          200

/** @brief 模拟量通道数（8 路输入寄存器 0x0000~0x0007）。 */
#define HSF_AI_CHANNELS         8

/** @brief 电流换算采样电阻（Ω）：I(mA) = 寄存器毫伏值 / 249。 */
#define HSF_AI_SHUNT_OHM        249.0

/* ==================== 数字量模块（MT3A-IO1632，Modbus-TCP 从站） ==================== */

/**
 * @brief 数字量模块是否启用。
 * @note  [2026-11-05 决策] 本组参数**只写在头文件**，不进 INI 配置文件：
 *        它们是现场接线/部署的一部分（哪个 IP、几个点），跟设备一起版本化，
 *        不该让运行期随便改——改错 IP 会让整块 IO 静默失联。
 */
#define HSF_DIG_ENABLED         1

/** @brief 数字量模块主机地址（实测 192.168.0.13；.12 已于 2026-11-06 拆除）。 */
#define HSF_DIG_HOST            "192.168.0.13"

/** @brief 数字量模块 TCP 端口（标准 Modbus TCP）。 */
#define HSF_DIG_TCP_PORT        502

/** @brief 数字量模块 Unit ID（实测 1；0/2/3/255 一律超时）。 */
#define HSF_DIG_UNIT_ID         1

/**
 * @brief 进水泵/按钮组（数字量模块上的 DO/DI 点）快照 staleMs 值（毫秒）。
 * @details [2026-11-13 与 Python 对齐] 泵快照（0x0113 应答与推送）的
 *          "staleMs" 键此前 C 端漏发（Python encode_pumps 恒带）。泵没有
 *          独立通讯口（= 数字量模块 DO6 的输出回读），数据新鲜度即模块
 *          轮询新鲜度，这里与 Python 缺省 pump_stale_ms=5000 同值——键要
 *          两端同名，值口径也对齐，改一处必须同步 config.py。
 */
#define HSF_PUMP_STALE_MS       5000

/**
 * @brief 数字量模块名（首页设备表 / 数字量快照的 "name" 键）。
 * @details [2026-11-17 用户定案] 现场只有**一台**数字量模块（.12 聚合机
 *          2026-11-06 已拆除）⇒ 直接叫「数字量」，不再沿用旧登记名
 *          "数字量2"（那个名字来自"曾经有第二台"的历史，界面上看着像
 *          还有一台不存在的模块）。与 Python 服务端 cfg 的
 *          digital.modules[0].name 同名（板端/桌面 cfg 均为「数字量」）。
 */
#define HSF_DIG_MODULE_NAME     "数字量"

/**
 * @brief 扩展模块地址（**当前为空 = 无扩展模块**）。
 * @details [2026-11-06 现场变更] .12 已下线拆除，现场只剩 .13 一台
 *          MT3A-IO1632（16DI/16DO）。原先「.12 + .13 聚合 32 点」的方案
 *          作废：本宏留空后 `HsfServerIoDigital` 跳过扩展探测，装配成
 *          **单台 16 点**（HSF_DIG_CHANNELS）。
 *
 *          [为什么保留这个宏而不是删掉聚合代码] 聚合能力是型号自带特性，
 *          将来加第二台照旧可用：填入 IP 即恢复"主模块 + 扩展"双台装配，
 *          点数自动变 32。留空只是"本现场没有扩展"。
 *
 *          [实测提醒] 单台 16 点是硬上限：2026-11-06 实测 .13 在 ms=1
 *          下读 17 点直接回 EXC03（非法数据值），不是截断。
 */
#define HSF_DIG_HOST_EXT        ""

/**
 * @brief 点数组大小（**单台模块** DI 与 DO 各多少路）。
 * @details 服务端是唯一事实源：客户端不写死点数，全部按推送的 count 显示。
 */
#define HSF_DIG_CHANNELS        16

/**
 * @brief 对外总点数上限（聚合时的逻辑点数上界）。
 * @details 客户端/服务端共用的数组容量上限是 HSF_DIGITAL_CHANNELS(32)，
 *          本值必须 ≤ 它。
 *          [当前现场只有一台] HSF_DIG_HOST_EXT 为空 ⇒ 实际点数就是
 *          HSF_DIG_CHANNELS(16)，本上限不参与装配；留着是给将来挂第二台
 *          聚合模块用（那时实际点数 = 单台 x 台数）。
 */
#define HSF_DIG_CHANNELS_MAX    32

/**
 * @brief 远端起始地址。
 * @note  [实测硬约束] 起始 ≥0x0010 或起始+点数跨出 16 点 ⇒ 模块一律回
 *        EXC02。故只能 0，且 HSF_DIG_CHANNELS ≤ 16。
 */
#define HSF_DIG_START_ADDR      0

/** @brief 轮询周期（毫秒；DI/DO 两区同拍）。
 *  @note  运行期经站保留接口 HsfServerIoDigital_setPollMs 下发（第 4 代
 *         内部 = 组 setSchedule；0=停采，主+扩展两台一起切）。 */
#define HSF_DIG_POLL_MS         200

/**
 * @brief 单帧超时（毫秒）。
 * @note  该模块应答实测 0.4~0.8s，比其它设备慢一个数量级；用缺省 1000ms
 *        会偶发假超时（超时后重发容易乱帧序）。
 */
#define HSF_DIG_TIMEOUT_MS      2000

/* ==================== 电磁阀组（6 路，每路 1 DO + 2 DI 反馈） ==================== */

/** @brief 电磁阀组是否启用（0=界面可见但控制被拒）。 */
#define HSF_VALVE_ENABLED       1

/**
 * @brief 动作超时（毫秒；超时未到位判故障 / 提示查接线）。
 * @note  [20s 的依据 — 与 Python 侧 cfg.valve_move_timeout_ms 同口径]
 *        现场实测一个阀满开→满关约 10s；20s 是两倍余量，既能容忍阀体
 *        老化/水压偏低导致的偏慢，又不至于让人等太久才看到告警。
 *        （原 8000ms 对 10s 行程根本不够，会**误报超时**。）
 */
#define HSF_VALVE_MOVE_TIMEOUT_MS  20000

/** @brief 阀路数（≤ HSF_VALVE_COUNT）。服务端下发，客户端不写死。 */
#define HSF_VALVE_ACTIVE_COUNT  6

/**
 * @brief 6 路阀的点位映射（DO 通道 / 开到位 DI / 关到位 DI）。
 * @details 返回 -1 = 该路未配置（界面显示"未配置"、控制被拒）。
 *          [为什么放头文件] 点位就是**现场接线**，与模块 IP 同性质：
 *          接线改了就重新部署，不该让运行期配置漂移。
 *
 *          [2026-11-06 点位整体减 16] .12 拆除后只剩 .13 一台 16 点模块。
 *          原先六路全在「聚合上半区」（逻辑点 16..27，那是 .12 把 .13 的
 *          16 个点映射上去的位置）。现在 .13 直接作主模块、点表从 0 起，
 *          故原逻辑点 16..27 整体减 16 → 0..11，一一对应 .13 自己的点位：
 *
 *            阀1  DO0   开到位 DI0   关到位 DI1
 *            阀2  DO1   开到位 DI2   关到位 DI3
 *            阀3  DO2   开到位 DI4   关到位 DI5
 *            阀4  DO3   开到位 DI6   关到位 DI7
 *            阀5  DO4   开到位 DI8   关到位 DI9
 *            阀6  DO5   开到位 DI10  关到位 DI11
 *
 *          [为什么不是"重新接线"] 减 16 只是把**同一批物理端子**换个编号
 *          叫法：上半区的第 n 点本来就是 .13 自己的第 n 点。硬件没动，
 *          变的只是寻址口径。
 *
 *          [开/关位序 2026-11-10 按现场接线订正] 板端 Python 服务端
 *          cfg（hsf_server_py.json 的 valves.items，用户已实机核对过
 *          设备定义）是 **openDi=0,2,4…（开在前）/ closeDi=1,3,5…（关在后）**，
 *          与本宏原来的取值**正好相反**（原来开=1+2i、关=2i）。
 *          后果不是显示问题而是**结论反了**：同一块 DI 位图，两端读出
 *          相反的阀位——板端实测 DI 位图=20482（bit1 置位）时，C 端判
 *          「阀1 开到位」、Python 判「阀1 关到位」。现场定义以 Python 服务端
 *          为准，故本宏改成开在前；DI 通道名（<阀名> 开到位/关到位）
 *          由同一份点位推导，会自动跟随。
 *
 *          [与 Python 侧的一致性] Python 配置 hsf_server_py.json 的
 *          valves.items 同步改成 do 0..5 / DI 0..11（module 仍为 0 =
 *          第一台数字量模块）。两边必须一起改，否则同一个阀在两端显示
 *          不同的实际动作口。
 */
#define HSF_VALVE_DO(i)         (((i) >= 0 && (i) < 6) ? (0 + (i)) : (-1))  /**< 第 i 路动作出口 DO 通道号。 */
#define HSF_VALVE_OPEN_DI(i)    (((i) >= 0 && (i) < 6) ? (0 + 2 * (i)) : (-1)) /**< 第 i 路开到位 DI 通道号（现场：开在前）。 */
#define HSF_VALVE_CLOSE_DI(i)   (((i) >= 0 && (i) < 6) ? (1 + 2 * (i)) : (-1)) /**< 第 i 路关到位 DI 通道号（现场：关在后）。 */

/* ==================== 进水泵（1 台，只有输出、无反馈） ==================== */

/** @brief 进水泵组是否启用（0=界面可见但控制被拒）。 */
#define HSF_PUMP_ENABLED        1

/**
 * @brief 进水泵点位映射（输出 DO 通道）。
 * @details [DO6 的依据 — 与 Python 侧 cfg.pump_items 同口径] 电磁阀 6 路
 *          占 DO0..5（2026-11-06 点位整体减 16 后的口径），进水泵占**紧邻
 *          的下一个口 DO6**（现场接线约定："6 路阀的下一个口就是泵"）。
 *          模块 .13（单台 16 点，.12 已拆除）。
 *          返回 -1 = 未配置（界面显示"未配置"、控制被拒）。
 *          [泵与阀的口径差异] 泵**没有行程反馈**——只有输出、无到位信号，
 *          故无超时判定、无告警；状态=命令状态（经 DO 回显校准）。要真正
 *          监视泵运行，得现场加反馈点（接触器辅助触点/流量开关）。
 */
#define HSF_PUMP_DO(i)          (((i) >= 0 && (i) < HSF_PUMP_COUNT) ? (6 + (i)) : (-1)) /**< 第 i 台输出 DO 通道号。 */

/** @brief 进水泵显示名（缺省"进水泵"；与 Python cfg.pump_items[0].name 同）。 */
#define HSF_PUMP_NAME(i)        "\xE8\xBF\x9B\xE6\xB0\xB4\xE6\xB3\xB5"  /* 进水泵 */

/* ==================== 按钮组（现场操作柱：4 触点 + 3 灯） ==================== */

/**
 * @brief 按钮组点位映射（与 Python 侧 cfg.button_items 同口径）。
 * @details [为什么要有这一组] 现场操作柱的四个按键（急停/启动/停止/复位）
 *          与三盏灯（启动/停止/复位）挂在数字量模块上 ⇒ 它们是**设备**
 *          的一部分，首页设备表要有一行（"按钮组"），否则设备台数与
 *          Python 端对不上（现场按台数点设备，差一台就要解释半天）。
 *
 *          [急停的极性] 急停是**常闭**触点：DI=1 表示回路通（急停未按、
 *          回路正常）；DI=0 表示被按下或断线 ⇒ **禁止启动**（安全侧
 *          默认）。与 Python 侧 buttons.py 的 estop_ok 判定同口径。
 *
 *          [与阀/泵的分区] 阀占 DO0..5、泵占 DO6、灯占 DO7..9；
 *          DI0..11 是六路阀的到位反馈、DI12..15 是这四个按键。
 *
 *          [通道名跟着这里走] 这 4 个 DI 与 3 个 DO 的显示名由
 *          HsfServerApp.c 的 hsfAppBuildDigitalNames 按本组宏登记（覆盖
 *          顺序在阀/泵之后，与 Python 侧 _button_channel_names 同序），
 *          改点位号名字自动跟到新口，不需要另改名字表。
 */
#define HSF_BTN_ESTOP_DI        12  /**< 急停触点（常闭：1=回路通=正常）。 */
#define HSF_BTN_START_DI        13  /**< 启动按键触点。 */
#define HSF_BTN_STOP_DI         14  /**< 停止按键触点。 */
#define HSF_BTN_RESET_DI        15  /**< 复位按键触点。 */
#define HSF_BTN_START_LAMP_DO   7   /**< 启动灯（1=亮=运行中）。 */
#define HSF_BTN_STOP_LAMP_DO    8   /**< 停止灯（1=亮=已停止）。 */
#define HSF_BTN_RESET_LAMP_DO   9   /**< 复位灯（点动镜像按键）。 */

/* ==================== 通道名（**服务端是名字的唯一事实源**） ==================== */

/*
 * [设计] 通道名是**现场语义**（"进水阀反馈""1#泵运行"这类），只有服务端
 * 知道它跟物理接线的对应关系。故名字一律写在服务端宏里：
 *   · 客户端首次连上 ⇒ 拉一次全量快照，其中带全部通道名；
 *   · 之后周期推送只带状态/数值（不带名字，省带宽）；
 *   · 名字改了 ⇒ 服务端**主动**下发一个只含名字的帧，客户端就地更新。
 * 客户端因此**不知道也不该知道**有几个点、每个点叫什么、哪个口对应什么。
 *
 * 改名字只改这里；HSF_DIG_CHANNELS 个 DI + 同样多个 DO。
 */

/**
 * @brief DI 通道名表（长度 = HSF_DIG_CHANNELS_MAX；NULL 项按"输入<n+1>"缺省）。
 * @note  前 16 项属主模块(.12)，后 16 项属扩展模块(.13)。点位尚未现场定名，
 *        先给"输入1..32"的通用名；接线定名后改这里。
 *        **[必须写满 MAX 项]** 数组按 HSF_DIGITAL_CHANNELS 编译，少写的尾部
 *        会被填成 NULL（C 语义）——CH 号照常显示但永远没名字，且不报错。
 */
#define HSF_DIG_DI_NAMES   { \
    "输入1",  "输入2",  "输入3",  "输入4", \
    "输入5",  "输入6",  "输入7",  "输入8", \
    "输入9",  "输入10", "输入11", "输入12", \
    "输入13", "输入14", "输入15", "输入16", \
    "输入17", "输入18", "输入19", "输入20", \
    "输入21", "输入22", "输入23", "输入24", \
    "输入25", "输入26", "输入27", "输入28", \
    "输入29", "输入30", "输入31", "输入32" }

/**
 * @brief DO 通道名表（长度 = HSF_DIG_CHANNELS_MAX；NULL 项按"输出<n+1>"缺省）。
 */
#define HSF_DIG_DO_NAMES   { \
    "输出1",  "输出2",  "输出3",  "输出4", \
    "输出5",  "输出6",  "输出7",  "输出8", \
    "输出9",  "输出10", "输出11", "输出12", \
    "输出13", "输出14", "输出15", "输出16", \
    "输出17", "输出18", "输出19", "输出20", \
    "输出21", "输出22", "输出23", "输出24", \
    "输出25", "输出26", "输出27", "输出28", \
    "输出29", "输出30", "输出31", "输出32" }

/**
 * @brief 模拟量通道名表（长度 = HSF_AI_CHANNELS；NULL 项=该通道**无标定**，
 *        客户端显示"通道 N"而不是编造名字）。
 * @details [2026-11-06 对齐 Python 侧口径] 现场通道 0 接 EJA110A 差压
 *          变送器（0~1MPa、2 线制 4~20mA）⇒ 通道 0 有名字与工程量换算；
 *          其余通道是通用 4~20mA 输入（未标定），只显示电流。原表给全部
 *          通道编了"模拟量1..8"的名字，与现场实际不符（Python 端早就是
 *          "只有标定通道才有名"），本轮对齐。
 */
#define HSF_AI_NAMES       { \
    "压差计", NULL, NULL, NULL, \
    NULL, NULL, NULL, NULL }

/**
 * @brief 模拟量**工程量标定**表（长度 = HSF_AI_CHANNELS；NULL=未标定）。
 * @details 每项 = {通道名, 单位, 满量程, 零点mA, 满点mA}。
 *          [为什么标定放服务端] 量程是**设备本身的口径**（变送器铭牌），
 *          与接线同性质：放客户端意味着每台机器都要配一遍、改一次要升
 *          客户端；放服务端则一处生效、客户端只负责显示（与 Python 侧
 *          config.analog.scales 同款取舍）。
 *          [零点容差] 4~20mA 变送器活零点实测略低于 4.000mA（现场
 *          995mV/249Ω = 3.996mA），那是正常零点抖动不是断线；严格按
 *          <4.0 判会把最正常的工作点天天报"断线"。容差 0.05mA。
 */
#define HSF_AI_SCALES      { \
    { "压差计", "MPa", 1.0, 4.0, 20.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 }, \
    { NULL, NULL, 0.0, 0.0, 0.0 } }

/** @brief 模拟量零点容差（mA）：活零点抖动容差（低于 lowMa-容差 才算断线）。 */
#define HSF_AI_ZERO_TOL_MA  0.05

/* ==================== 遥测推送（XLink publish → 已订阅客户端） ==================== */

/**
 * @brief 遥测推送基准间隔（毫秒）。
 * @details [2026-11-04 提速] 基准节拍 200→100ms：客户端变频器页要求
 *          "数值连续变化"的观感，200ms 在 8 位小字下仍显迟滞；100ms 与
 *          变频器设备状态发布节拍（HSF_VFD_STATUS_MS）对齐。
 *          服务端唯一 tick 槽的周期：每拍向各主题 publish 一次，只有
 *          **订阅了该主题**的客户端会收到（XLinkServer_publish_ex 按订阅
 *          关系投递，无人订阅时静默返回 0，不视为错误）。
 *          改这里 = 改全部主题的推送频率；要按主题分频见下面两个宏。
 * @note   实际投递间隔还受总线采集节拍约束：数据没更新时推的是同一份
 *         快照（变频器侧额外要求 m_valid，未就绪该拍不推）。
 */
#define HSF_TELEMETRY_MS        100

/**
 * @brief 温湿度推送间隔（毫秒；0 = 跟随 HSF_TELEMETRY_MS）。
 * @details 温湿度是慢变量（采集节拍 HSF_TEMPHUM_MIN_POLL_MS=500ms），
 *          按 200ms 推会推四遍同一份值。设为 ≥ 采集节拍即可。
 */
#define HSF_TEMPHUM_PUSH_MS     500

/**
 * @brief 模拟量推送间隔（毫秒；0 = 跟随 HSF_TELEMETRY_MS）。
 * @details 采集节拍 HSF_AI_POLL_MS=200ms，按 200ms 推刚好每拍一份。
 */
#define HSF_AI_PUSH_MS          100

/**
 * @brief 变频器推送间隔（毫秒；0 = 跟随 HSF_TELEMETRY_MS）。
 * @details 设备状态发布节拍 HSF_VFD_STATUS_MS=200ms，与基准对齐。
 */
#define HSF_VFD_PUSH_MS         100

/**
 * @brief 流量计推送间隔（毫秒；0 = 跟随 HSF_TELEMETRY_MS）。
 * @details 采集节拍 HSF_FLOWMETER_MIN_POLL_MS=500ms；按 500ms 推刚好
 *          每拍一份，与工艺刷新需求匹配。
 */
#define HSF_FLOWMETER_PUSH_MS   500

#endif /* HSFSERVERCONFIG_H */
