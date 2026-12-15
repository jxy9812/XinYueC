/**
 * @file       xethercat_test.c
 * @brief      XEtherCAT 主站/链路回归（纯软件：虚拟以太网口 + ZS-DIO 虚拟从站）。
 * @details    覆盖：
 *             1) EtherCAT 帧编解码（单/双数据报、地址字段、WKC 视图）；
 *             2) ESI XML 解析（文本路径 XXmlStreamReader）；
 *             3) ESI 文件路径加载（XEtherCATEsi_loadFile：结果与文本路径一致，
 *                不存在的路径 fail-closed）；
 *             4) 主站全流程（广播 INIT → 自增扫描 → 站地址 → 邮箱/PDO/FMMU
 *                → PREOP/SAFEOP/OP → 周期 LRW）；
 *             5) 过程数据写/读；
 *             6) CoE SDO expedited 读写（0x1018 身份 / 0x1C12 分配；写入值真的
 *                存进虚拟从站对象字典，读回一致）；
 *             7) XEtherCATLink 的 XIoLink 契约（Bind/Write 完成/BlockData/Read；
 *                只依赖 XIoData，仅 XINDUSTRY_CHANNEL_ON 时编译）；
 *             8) 丢帧重试与周期连续失败进 Error；
 *             9) SII/EEPROM：纯解析（身份/邮箱/类别/字符串 + 越界边界）、OP 后
 *                异步读（忙等/NACK 重试/R64/参数校验/在途拒绝/读完后周期恢复/
 *                受理后停止再启动）；
 *             10) 多从站：3 台虚拟从站经虚拟网段组成一条线式拓扑（自增地址
 *                线上值 = -position、逐跳 +1、到达值 0 被寻址、应答目的 MAC =
 *                请求源 MAC）、一份配置对多台生效的过程数据镜像/WKC、纯写
 *                WKC（APWR/FPWR 命中 1 台 =1、3 台 BWR=3）、SDO 与 SII 定向到
 *                指定从站、中途掉线进 Error；另有站地址冲突闸与多从站用例的
 *                堆在用字节数回基线（不泄漏）。
 *             11) 启动期身份校验与两轮配置：单从站身份四元组/邮箱字段写进
 *                slaveInfo；身份与配置不符/没有匹配的 ESI 配置/SII 读取失败
 *                三种 fail-closed 文本；多份配置按身份选配（slaveSetup 返回
 *                实际选中的配置；2 份配置 + 3 台从站可共用，不再要求条数）；
 *                两轮顺序用虚拟从站共享序号轨迹锁死（第一轮全部 PREOP 后才
 *                第二轮、全部 SAFEOP 后才 OP）；OP 轮前预发一拍过程数据
 *                （requireFirstFrame 钩子下能进 OP 才证明发过；LRW WKC 与期望
 *                不符时按 Config fail-closed）；AL 错误文本带从站号与状态码；
 *                SM0/SM1 按 SII 固定区编程且 SDO 邮箱访问与 SM 同源（SM1 长度
 *                字为 0 时借用 SM0 长度；SII 邮箱区为 0 时回落 ESI）；0x0500
 *                EEPROM 归主站/PDI 的启动序列（PDI 持有时读回 NACK 的钩子下
 *                仍能启动，且交还 PDI 早于 PREOP 请求）；第一轮汇合前布局为 0
 *                （layoutReady）。
 *             12) 启动期 PDO 核对（第一轮每台到 PREOP 之后、第二轮之前）：
 *                配置态 SDO 读回 0x1C00:0/:3/:4（按 nSM 上界读，nSM 封顶 4）、
 *                0x1C12/0x1C13 分配与映射对象，位数（(位+7)/8 ≤ SM 长度）与
 *                条目逐值比对；手工 Zs-DIO 与 ESI 两种配置都通过，slavePdo/
 *                slaveInfo 记录位数与 PDO 索引；位数不符（文本「PDO 长度」）/
 *                条目不符（「PDO 映射」）/分配到不存在的 PDO / 0x1C13 被 abort
 *                （「PDO 核对失败」+「从站 N」）四种 fail-closed；输出 12 位对
 *                SM 2 字节按 ≤ 规则通过且 m_pdoVerified = 2（仅位数）。
 *                另覆盖 nSM=8 封顶、nSM=3/2 不读越界类型、SM 类型 0 规避成 3/4、
 *                无邮箱跳过核对、分配/条目个数超上限 fail-closed、ESI 多 PDO
 *                只核位数（不声明条目）、读回 0 个 PDO 按「PDO 映射」拒绝；
 *                首个 SDO 请求记一条轨迹事件（每台每次启动一条）；核对途中
 *                停止时公开 SDO 结果被恢复（删掉静默收口块即红）。
 *             13) SDO 分段传输（照 SOEM ec_coe.c / SOES esc_coe.c）：
 *                expedited/普通/分段上传下载（发起帧带首段、段按邮箱容量分片、
 *                末段不足 7 字节的空字节指示）、翻转位校验与中止码
 *                （0x05030000/0x05040001）、从站对象字典与中止码
 *                （0x06010001/0x06010002/0x06020000/0x06090011）、从站分段
 *                计数与收到主站中止帧的参数、SM0/SM1 容量不对称（128/64 与
 *                64/128）下的 256 字节上传/下载逐字节核对；另用虚拟从站的
 *                响应注入钩子逐条覆盖主站协议错误分支（索引不符、上传/下载
 *                命令字、声明总长超上限/为 0、累计超总长、末段少发、空字节
 *                指示、长末段空字节位兼容、下载段翻转位），并直发邮箱覆盖
 *                从站超容量中止 0x06070010、上传段翻转位重复与「新发起清掉
 *                在途分段状态」。
 *             14) 分布式时钟（DC）：主站启动时测传播延时/写系统时间偏移并按 ESI
 *                的 AssignActivate 激活 SYNC0/SYNC1；虚拟网段按逐跳时间模型给
 *                每台从站算 A/R/原始计数（Dc=500ns、De=20ns、时间冻结、假时钟
 *                M=1e12）。覆盖：三台传播延时 0/520/1040（推导写在用例注释里）、
 *                0x0910 三台都等于 M、全部不支持 DC 时跳过 DC 轮且寄存器读回 0、
 *                中间一台不支持 DC 时父节点跨过它（2 号仍 1040）、ESI #x300 激活
 *                SYNC0（0x0981=0x03、0x09A0=主站周期、0x0990 为周期整数倍且大于
 *                本地时间）、手工 SYNC0+SYNC1（0x07/2ms/4ms）、AssignActivate=0
 *                不同步（0x0981=0）、SYNC0 计数惰性计算（0→1→3）、1 号 DC 配置写
 *                不计 WKC 时主站 Config 失败（文本含「分布式时钟」「从站 1」）、
 *                配置冻结后 setDcEnabled 返回 false、启动前 setDcEnabled(false)
 *                跳过 DC 轮（0x0910 仍是原始计数、0x0900 一次都没写）、SYNC1 只看
 *                AssignActivate 位而不看 CycleTimeSync1 是否非 0、0x0918 读回
 *                0x0900 锁存的原始本地时间（500/1020/1540，证明 M-t1 的 t1 不是假 0）、
 *                SYNC1 起始时间按 TrueCyclTime 取整且严格大于本地时间+100ms、
 *                广播 WKC=0 重发后收口（从站号 0）、逐台 0x0928 不应答按事务超时
 *                收口（从站 1）、DC 轮成功后 SYNC 激活失败（从站 0）、逐台写
 *                WKC=2 走「WKC 不符」分支、SYNC1 周期为 0 时跟随 SYNC0 计数、
 *                SYNC 激活整帧无应答按事务超时收口、广播写整帧无应答按超时重发
 *                后收口、ESI 多 OpMode 取第一个非 0 的且周期字段不跨 OpMode 继承；
 *                本组用例的堆字节数回基线。
 *             15) 运行期分布式时钟（FRMW 周期分发）：OP 后每个周期帧是 LRW + FRMW
 *                两个数据报（参考从站 0x0910 读进数据报、其余支持 DC 的从站写进
 *                自己的同一 ADO（0x0910，ecx_FRMW 语义））；按「命令 + 索引」逐个
 *                对回，数量/命令/索引不符按整帧失败。
 *                覆盖：m_dcFrames > 0 / 参考从站 = 0 / 三台 0x0910 相等；1 号拨快
 *                5000 ns 后先观察差值、pump 两周期被拉回；参考从站 0x0910 读失败时
 *                m_dcWkcErrors 增加而 m_dcFrames 不增加、m_cycles 照常增长且主站
 *                仍是 OP；关掉后恢复；dcTime/dcOffset/dcRefSlave 三 API 与冻结假时钟
 *                的等式；SYNC0 随网段时间推进三台计数同步 +2；没有 DC 从站时
 *                m_dcFrames=0、三 API 不可用、lastWkc 仍是过程数据期望值；只有
 *                1 号支持 DC 时参考从站 = 1 且照样有 FRMW；ARMW/FRMW 直接数据报
 *                语义与 WKC（FRMW 读 1 + 写 N、非 DC 不参与、写落在数据报 ADO
 *                指向的寄存器（用 ADO=0x0920 可观测）、ARMW 多写把拨快的
 *                从站拉回、setDcReadFail 让寻址读不计 WKC）；周期帧在途注入
 *                不匹配帧（单数据报命令/索引错、缺 FRMW/AL 的数量不符、数量对但
 *                第 2 个命令或索引错）→ 周期错误 +1、成功周期不增、主站保持
 *                OP、后续周期继续。
 *             16) 运行期健壮性（Al 状态监视 / 异步寄存器读写 / 错误计数器 /
 *                看门狗 / 掉线恢复）：周期帧里第 3 个数据报是 FPRD 0x0130 起
 *                6 字节的 AL 状态轮转读（每帧一台）；覆盖 2 台都读到 OP/状态码 0、
 *                某台不应答轮读记为未知并计 m_pollErrors、slaveStateChanged 信号、
 *                掉到 SAFEOP 后先通知再按连续失败进 Error（文本「从站 1」+
 *                「0x001A」）、Error 态仍受理只读 readRegs、reset 后 recover
 *                （站地址写回 2 / EEPROM 交还 PDI / DC 0x0920 与 0x0928 重做 /
 *                eepromConfigAtPreop=1）、Operational 态 recover 返回 false、
 *                自动恢复 m_recovers +1 且全程无 Error；readRegs/writeRegs 的
 *                0x0000 读/别名往返/长度校验/周期帧在途仍受理/WKC 不符→
 *                WorkingCounter/丢帧→Timeout/非 OP 拒绝；errorCounters 注入原始
 *                字节按真实偏移解码（相邻项为 0、写任意值清零）；看门狗
 *                0x0410=pdiMs×10 / 0x0420=smMs×10 / SM2 控制字节 bit6，未配置时
 *                读回 0（虚拟从站缺省；真机复位值 1000）；AL 状态码文本逐条照
 *                SOEM 且互不相同/未知码文案、decodeErrorCounters 纯函数；
 *                forceAlState 持续置位时自动恢复有限次后进 Error（退避）；
 *                开 50ms 看门狗的从站掉线仍能恢复并重写 0x0420；恢复入口把
 *                「一条在途 + 一条排队」的寄存器读整条以超时收口（否则新帧被
 *                恢复状态机的 AL 轮读吃掉、m_regActive 卡 1）；恢复的从站就是
 *                参考时钟从站时按主站时钟重写其 0x0920（恢复后 0 号 0x0910 == M、
 *                再 pump 后 0 号/1 号经 FRMW 一致，参考台 0x0928 保持 0）；
 *                自动恢复入口恰有「排队的公开 SDO + 非空寄存器队列」时，SDO
 *                不被恢复状态机消费（保持排队、恢复后完成），寄存器读以 Timeout
 *                收口，周期恢复增长；自动恢复在 SYNC 阶段失败后的重试必须把
 *                m_phase 拉回 PHASE_RECOVER（否则延时定时器空转、主站卡在
 *                Configuring）：两台都做 SYNC 激活、1 号 reset + SYNC 写不计
 *                WKC → 有限次重试后进 Error（文本含「恢复」/「从站」，m_recovers
 *                有界）；关掉失败后手动 recover 回 OP 且周期继续；
 *                regCompleted_signal 在成功/失败完成时
 *                都发出（reqId/status 与 lastRegResult 一致）。
 *             17) 通用 IO 模块基类 + 厂家子类（ESI 自动配置，2026-12-13）：
 *                ESI 的 PDO/条目 `<Name>` 解析；`XEtherCATEsi_fillSetup` 公共入口
 *                （单 PDO 条目逐值、多 PDO 与 9 条目降级 + canary 不被写）；
 *                `XEtherCATZsDioIo` 从内置 ESI 自动生成 setup（含 DC 0x300）与
 *                28 点声明表（位展开 role 0~7/8~15/16~23 + 整字节 25~28，
 *                XIoTable_valid）；build 的 setup 与裸 ESI fillSetup 逐字节一致，
 *                扰动 ESI（ProductCode/SM 起始长度/条目名）后 setup 与点跟着变；
 *                基类缺省 role 0..3 全局单调且每次 build 复位；多 PDO / 12 位
 *                条目 / identity 不匹配三条 fail-closed；setEsiPath 读临时文件
 *                成功、不存在路径与超长路径失败并写 err；主站发现从站后 bind(1)
 *                把 slaveInfo 的镜像偏移填进块原生地址（未 bind 为 0、2 台时非 0），
 *                mount 后经 1 号站链路写继电器字节真的落到 1 号虚拟从站；ESI DC
 *                0x300 传到主站启动（从站 0x0981=0x03、周期仍正常）。
 *             18) 从站协议栈骨架（11a）：ESC 访问抽象（ops/ctx 为空与地址越界
 *                fail-closed、8/16/32 位读写往返）；对象字典（ZS-DIO 缺省 26 条
 *                字典、0x1018 身份、0x1C12/0x1C13 分配、0x1A00/0x1600 映射、
 *                0x6000/0x7000 过程数据宿主、RO/WO/子索引/对象/长度五种中止码、
 *                (index,0xFF) 索引级回退）；软件 ESC（APRD/APWR/FPRD/BRD 裸帧
 *                与 WKC、应答 MAC 交换、两台一线 ADP 逐跳 +1 只命中位置 1、
 *                FMMU+LRW 过程数据落到 0x7000/0x6000 变量且 WKC=3、FMMU 未激活
 *                的边界、SM0/SM1 邮箱满位与激活位、短帧/非 EtherCAT/容量不足/
 *                16 位地址越界/32 位逻辑地址越界收口）。
 *             19) 从站邮箱 / CoE SDO 服务器 / AL 状态机（11b）：AL 状态机按
 *                INIT→PREOP→SAFEOP→OP 推进（SM0/SM1 激活 + EEPROM 0x0500 归
 *                PDI 才进 PREOP；SM2/SM3 激活 + 输出/输入 FMMU 才进 SAFEOP；
 *                过程数据见过一帧才进 OP）；缺 EEPROM → 0x001D、缺 SM2 →
 *                0x001D、缺 SM3 → 0x001E、缺输出 FMMU → 0x0019、缺输入 FMMU
 *                → 0x0018、无过程数据 → 0x002B、非法切换 → 0x0011、BOOT →
 *                0x0013；ACK 位清错误位与状态码；状态变化回调只发一次。
 *                SAFEOP→SAFEOP 同状态重校失败照 SOES 降到 PREOP|ERR；裸
 *                INIT（0x01 不带 ACK）兼作错误确认；回 INIT 清“见过过程
 *                数据”，第二轮进 OP 重新要求过程数据；SM1 窗口配 >128 时
 *                应答按 XETHERCAT_MAX_MAILBOX 夹取（首段 112 字节）；写
 *                SM0 起始地址不足 6 字节不置邮箱 pending。
 *                邮箱路径：SM0 请求 → CoE 服务器 → SM1 应答（满位/长度/
 *                计数器回显）；expedited 上传 0x1018:1（0x43）与 0x1C12:1
 *                （0x4B）以及下载 0x1C12:1（0x60，对象变量真的改写）；0x1008（23 字节）与
 *                0x2000（200 字节）分段上传逐段核对 toggle/数据/末段空字节，
 *                段请求翻转位重复 → 0x05030000；新发起清残留分段状态；
 *                200/113/256 字节分段下载（发起帧带首段、段请求正好 7 字节
 *                按 bit1~3 扣空字节、末段不足 7 字节置空字节位）逐字节读回
 *                一致；声明 300 > 256 字节 → 0x06070010；下载段翻转位不符
 *                → 0x05030000；读 0x9999 → 0x06020000、越界子索引 0x1C12:5 →
 *                0x06090011、写只读 0x1000 → 0x06010002、读只写 0x2003 →
 *                0x06010001、未知命令/未知 CoE 服务 → 0x05040001；五类固件侧
 *                计数（sdoReads/sdoWrites/abortSent/segments/abortReceived）
 *                各一条断言。
 *             20) 从站过程数据 / 看门狗 / DC / SII 镜像 / EMCY（11c，S12）：
 *                过程数据（裸帧 LRW 2 出 2 入：OD 0x7000 映射与输出回调、
 *                0x6000 输入经 setInputs 进应答、WKC=3、快照；setInputs 超
 *                窗口/未配 SM3 拒绝）；SM 看门狗（SM2 bit6 + 0x0420 拍数、
 *                注入时间推进超时 → AL 错误位 + 0x001B + OD 输出清零 +
 *                安全值回调；重发 LRW 清错误；bit6 未置/0x0420=0 不超时、
 *                0x0410/0x0420 u16 读写往返与主站 S8 同口径）；DC（注入
 *                时间源、0x0900 锁存 → 0x0918 原始计数、0x0920 偏移 →
 *                0x0910 本地+偏移、0x0910 稳态写、0x0928/0x092C/0x0930/
 *                0x0934/0x0980 存值、0x0008 bit2、SYNC0/SYNC1 惰性计数
 *                0→1→3 与脉冲回调、SYNC1 周期 0 跟随 SYNC0、DC 关闭时
 *                计数为 0）；SII（默认 128 字镜像经 0x0500/0x0502/0x0508
 *                读身份 8 字与邮箱 5 字、类别 10/30 布局与型号字符串、
 *                General 占位区 PDO 声明、BUSY/NACK/R64 钩子各一条、
 *                镜像外字地址读 0、buildImage 参数/容量 fail-closed）；
 *                EMCY（raise → run → SM1 邮箱服务 0x01/错误码/寄存器/数据/
 *                计数器回显、容量 8 队满丢最旧并计数、超长/空数据拒绝）。
 *             21) S13 闭环：主站 × 产品从站栈（XEtherCATSlave 的软件 ESC 挂
 *                虚拟网段，不是 VirtualSlave 测试模型）——扫描/两轮配置/
 *                过程数据（输出→SM2→OD 映射+回调、输入→SM3→主站镜像、
 *                WKC=3）/SDO 读-写-回读（产品 CoE 服务器）/SII 身份 8 字
 *                （OD→镜像→主站 SII 引擎）/EMCY（raise → SM1 → 主站邮箱
 *                事务收下：信号+记录+统计，SDO 不被邮箱失败打断，单帧通道
 *                分批带走）/SM 看门狗（主站停发 → 从站栈超时 SAFEOP|ERR +
 *                0x001B + 输出安全值回调 → 主站重启恢复）/DC（同源假时钟
 *                偏移收敛 0、0x0910 稳态读 = M、SYNC0/1 计数前进、0x0981
 *                激活位）。21e 从站栈包 XObject（XEtherCATSlaveObject）：
 *                定时器 run 推进 AL/CoE/EMCY、stateChanged 与
 *                emergencyRaised 信号、stopRun、create/delete 两形态与
 *                setIdentity 转发。
 */
#include "XIndustry_config.h"
#include "XEtherCATConfig.h"
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XETHERCAT_TEST_ON
#include "XEtherCATFrame.h"
#include "XEtherCATMaster.h"
#include "XEtherCATPortVirtual.h"
#include "XEtherCATVirtualSlave.h"
#include "XEtherCATVirtualNetwork.h"
#include "XEtherCATEsi.h"
#include "XEtherCATSii.h"
#include "XEtherCATSlaveEsc.h"
#include "XEtherCATSlaveOd.h"
#include "XEtherCATSlaveSoftwareEsc.h"
#include "XEtherCATSlave.h"
#include "XEtherCATSlaveObject.h"
#include "XCoreApplication.h"
#include "XPrintf.h"
#include "XFile.h"
#include "XString.h"
#include "XMemory.h"
#include "XIndustryTest.h"
#include "XStringUtils.h"
#include <string.h>

#if XINDUSTRY_CHANNEL_ON
#include "XEtherCATLink.h"
#include "XEtherCATIoModule.h"
#include "XEtherCATZsDioIo.h"
#include "XIoDataGroup.h"
#include "XIoTable.h"
#include "XIoLink.h"
#endif

/* 断言宏显式携带计数器指针：helper 里传函数参数，runAll 里传局部变量地址。
 * 旧宏体直接 ++pass/++fail，而 helper 的参数是指针 → 递增的是指针本身，
 * 断言既没计入末尾统计、*fail 也读错位置（helper 的 31 条断言全部假绿）。 */
#define XETHERCAT_CHECK(passPtr, failPtr, cond, desc) \
    do { if (cond) { XPrintf("  [OK] %s\n", desc); ++(*(passPtr)); } \
         else { XPrintf("  [FAIL] %s\n", desc); ++(*(failPtr)); } } while (0)

static void xethercatTestPumpMs(int ms)
{
    int left = ms;
    while (left > 0) {
        int slice = left > 5 ? 5 : left;
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, slice);
        left -= slice;
    }
}

static bool xethercatTestWaitOperational(XEtherCATMaster* master, int timeoutMs)
{
    int waited = 0;
    while (waited < timeoutMs) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_isOperational(master)) return true;
    }
    return false;
}

#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON
/** @brief runAll 共用的 ZS-DIO 模块：内置 ESI 只 build 一次，声明表指针跨用例复用。 */
static XEtherCATZsDioIo* g_zsDioIo = NULL;
#endif

/**
 * @brief 取 ZS-DIO 的从站主站配置（既有用例的统一入口）。
 * @details 通道层开启且模块就绪时，配置来自 `XEtherCATIoModule_build`（即厂家 ESI
 *          自动生成）；既有用例按旧手工配置口径把 DC 三字段清零（DC 用例自己覆盖），
 *          其余字段与旧 `XEtherCATZsDio_setup` 逐值一致。通道层关闭的构建用本地
 *          夹具回退，保证测试仍可编译。
 */
static void xethercatTestZsDioSetup(XEtherCATSlaveSetup* setup)
{
    if (!setup) return;
#if XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON && XINDUSTRY_CHANNEL_ON
    if (g_zsDioIo) {
        *setup = *XEtherCATIoModule_setup(&g_zsDioIo->m_base);
        setup->m_dcAssignActivate = 0u;
        setup->m_dcCycle0Ns = 0u;
        setup->m_dcCycle1Ns = 0u;
        return;
    }
#endif
    /* 通道层关闭：回退到旧手工配置（与删掉的 XEtherCATZsDio_setup 逐值一致）。 */
    memset(setup, 0, sizeof(*setup));
    setup->m_vendorId = 0x00000B95u;
    setup->m_productCode = 0x00000008u;
    setup->m_revisionNo = 0x00000001u;
    setup->m_stationAddress = 0u;
    setup->m_hasMailbox = 1u;
    setup->m_mailboxOutStart = 0x1000u;
    setup->m_mailboxOutLen = 128u;
    setup->m_mailboxOutCtrl = 0x26u;
    setup->m_mailboxInStart = 0x1080u;
    setup->m_mailboxInLen = 128u;
    setup->m_mailboxInCtrl = 0x22u;
    setup->m_outputStart = 0x1100u;
    setup->m_outputLen = 2u;
    setup->m_outputCtrl = 0x24u;
    setup->m_inputStart = 0x1180u;
    setup->m_inputLen = 2u;
    setup->m_inputCtrl = 0x20u;
    setup->m_rxPdoIndex = 0x1A00u;
    setup->m_rxPdoEntryCount = 2u;
    setup->m_rxPdoEntries[0] = 0x70000108u;
    setup->m_rxPdoEntries[1] = 0x70000208u;
    setup->m_txPdoIndex = 0x1600u;
    setup->m_txPdoEntryCount = 2u;
    setup->m_txPdoEntries[0] = 0x60000108u;
    setup->m_txPdoEntries[1] = 0x00000008u;
}

/** @brief 等一次 SII 完成（按 reqId 归属）；超时返回 false（out 归零，避免读未初始化栈）。 */
static bool xethercatTestWaitSii(XEtherCATMaster* master, uint32_t reqId,
                                 XEtherCATSiiResult* out, int timeoutMs)
{
    int waited = 0;
    XEtherCATSiiResult tmp;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_lastSiiResult(master, &tmp) && tmp.m_reqId == reqId) {
            if (out) *out = tmp;
            return true;
        }
    }
    return false;
}

/** @brief 等一次 SDO 完成（按 reqId 归属）；超时返回 false（out 归零，避免读未初始化栈）。 */
static bool xethercatTestWaitSdo(XEtherCATMaster* master, uint32_t reqId,
                                 XEtherCATSdoResult* out, int timeoutMs)
{
    int waited = 0;
    XEtherCATSdoResult tmp;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_lastSdoResult(master, &tmp) && tmp.m_reqId == reqId) {
            if (out) *out = tmp;
            return true;
        }
    }
    return false;
}

/** @brief 等主站进入 Error（带超时 pump；定义在 7b 之后，先声明）。 */
static bool xethercatTestWaitError(XEtherCATMaster* master, int timeoutMs);

/**
 * @brief 从应答帧取第一个数据报的 WKC、数据首字节与 ADP（供网段契约用例）。
 * @return 解析成功 true；失败不写输出。
 */
static bool xethercatTestFirstReply(const uint8_t* frame, uint32_t len,
                                    uint16_t* wkcOut, uint8_t* firstDataOut,
                                    uint16_t* adpOut)
{
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    if (!frame || !XEtherCATFrameParser_init(&parser, frame, len)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (wkcOut) *wkcOut = dg.m_wkc;
    if (firstDataOut) *firstDataOut = dg.m_dataLen > 0u ? dg.m_data[0] : 0u;
    if (adpOut) *adpOut = dg.m_adp;
    return true;
}

/**
 * @brief 直接经虚拟网段发一帧单数据报并取回 WKC/数据首字节（不经过主站与虚拟口）。
 * @details 用于纯写 WKC 与自增地址契约：调用方自己决定命令/ADP/ADO/数据。
 * @return 取到应答且解析成功 true。
 */
static bool xethercatTestNetDatagram(XEtherCATVirtualNetwork* net, const uint8_t* srcMac,
                                     uint8_t command, uint16_t adp, uint16_t ado,
                                     const uint8_t* data, uint16_t dataLen,
                                     uint16_t* wkcOut, uint8_t* firstDataOut,
                                     uint16_t* adpOut)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    uint32_t frameLen = 0u;
    uint32_t respLen;

    if (!net || !srcMac) return false;
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, srcMac)) return false;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, command, 0x50u, adp, ado,
                                           data, dataLen, NULL)) return false;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return false;
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    if (respLen != frameLen) return false;
    return xethercatTestFirstReply(resp, respLen, wkcOut, firstDataOut, adpOut);
}

/**
 * @brief 直接经虚拟网段读一台从站的一段寄存器（FPRD，按站地址定向）。
 * @details DC 用例读 0x0910/0x0928/0x0981/0x0990/0x09A0/0x09A4 需要完整数据，
 *          不用 xethercatTestNetDatagram 的「首字节」视图。不经过主站，故可在
 *          主站 OP 周期进行期间直接用。
 * @return 应答长度一致、首个数据报定向到 station 且数据长度足够 true。
 */
static bool xethercatTestNetRegRead(XEtherCATVirtualNetwork* net, const uint8_t* srcMac,
                                    uint16_t station, uint16_t ado,
                                    uint8_t* outData, uint16_t dataLen, uint16_t* wkcOut)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint32_t frameLen = 0u;
    uint32_t respLen;

    if (!net || !srcMac || !outData || dataLen == 0u) return false;
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, srcMac)) return false;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_FPRD, 0x51u,
                                           station, ado, NULL, dataLen, NULL)) return false;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return false;
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    if (respLen != frameLen) return false;
    if (!XEtherCATFrameParser_init(&parser, resp, respLen)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (dg.m_command != (uint8_t)XEtherCATCommand_FPRD || dg.m_adp != station ||
        dg.m_ado != ado || dg.m_dataLen != dataLen)
        return false;
    memcpy(outData, dg.m_data, dataLen);
    if (wkcOut) *wkcOut = dg.m_wkc;
    return true;
}

/**
 * @brief 直接经虚拟网段发一帧单数据报并取回完整数据区与 WKC（ARMW/FRMW 用例）。
 * @details 不检查 ADP：ARMW 经过网段后应答里的 ADP 已被逐跳加 1，不能拿请求值比对。
 * @return 应答长度一致、命令/数据长度符合 true。
 */
static bool xethercatTestNetDatagramFull(XEtherCATVirtualNetwork* net, const uint8_t* srcMac,
                                         uint8_t command, uint16_t adp, uint16_t ado,
                                         const uint8_t* data, uint16_t dataLen,
                                         uint8_t* outData, uint16_t dataCap,
                                         uint16_t* wkcOut)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint32_t frameLen = 0u;
    uint32_t respLen;

    if (!net || !srcMac || !data || dataLen == 0u || dataLen > dataCap) return false;
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, srcMac)) return false;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, command, 0x60u, adp, ado,
                                           data, dataLen, NULL)) return false;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return false;
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    if (respLen != frameLen) return false;
    if (!XEtherCATFrameParser_init(&parser, resp, respLen)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (dg.m_command != command || dg.m_dataLen != dataLen) return false;
    if (outData) memcpy(outData, dg.m_data, dataLen);
    if (wkcOut) *wkcOut = dg.m_wkc;
    return true;
}

/**
 * @brief 尝试受理一次 SII 读；周期帧在途导致 false 时 pump 一拍再试。
 * @details 周期帧与 SII 共用单飞闸，SII 随时可能撞上周期帧在途而返回 false
 *          （API 契约就是"忙时拒绝"），调用方按拍重试。
 */
static bool xethercatTestSiiReadRetry(XEtherCATMaster* master, int slaveIndex, uint32_t reqId,
                                      uint16_t wordAddress, uint16_t wordCount,
                                      uint32_t timeoutMs, int waitMs)
{
    int waited = 0;
    while (waited < waitMs) {
        if (XEtherCATMaster_siiRead(master, slaveIndex, reqId, wordAddress, wordCount,
                                    timeoutMs))
            return true;
        xethercatTestPumpMs(1);
        ++waited;
    }
    return false;
}

/**
 * @brief SII 纯解析：手工构造字数组（不借助生成器），逐项核对身份/邮箱/类别/字符串。
 * @details 类别区刻意先放一个零长类别（41），验证 findCategory 会跳过它继续找；
 *          另用两个畸形数组验证长度越界与半个头都 fail-closed 且循环会退出。
 */
static bool xethercatTestSiiParse(int* pass, int* fail)
{
    uint16_t words[96];
    uint16_t bad[96];
    XEtherCATSiiIdentity ident;
    XEtherCATSiiMailbox mbx;
    uint32_t off = 0u;
    uint32_t cnt = 0u;
    char text[16];

    XPrintf("========== 6. SII 纯解析（身份/邮箱/类别/字符串） ==========\n");
    memset(words, 0, sizeof(words));
    /* 身份固定区（字 0x08~0x0F）：vendor=0x0B95, product=8, rev=1, serial=0x12345678。 */
    words[0x08] = 0x0B95u; words[0x09] = 0x0000u;
    words[0x0A] = 0x0008u; words[0x0B] = 0x0000u;
    words[0x0C] = 0x0001u; words[0x0D] = 0x0000u;
    words[0x0E] = 0x5678u; words[0x0F] = 0x1234u;
    /* 邮箱固定区（字 0x18~0x1C）。 */
    words[0x18] = 0x1000u; words[0x19] = 128u;
    words[0x1A] = 0x1080u; words[0x1B] = 128u;
    words[0x1C] = 0x0004u;
    /* 类别区：0x40 = 零长类别 41（应被跳过），0x42 = 类别 10（两条字符串）。 */
    words[0x40] = 41u; words[0x41] = 0u;
    words[0x42] = 10u; words[0x43] = 7u;
    words[0x44] = (uint16_t)(2u | (5u << 8)); /* [条数=2][长度=5] */
    words[0x45] = (uint16_t)('F' | ('I' << 8));
    words[0x46] = (uint16_t)('R' | ('S' << 8));
    words[0x47] = (uint16_t)('T' | (6u << 8));
    words[0x48] = (uint16_t)('S' | ('E' << 8));
    words[0x49] = (uint16_t)('C' | ('O' << 8));
    words[0x4A] = (uint16_t)('N' | ('D' << 8));
    /* 0x4B = 类别 30（General），数据 2 字。 */
    words[0x4B] = 30u; words[0x4C] = 2u;
    words[0x4D] = 0xAAAAu; words[0x4E] = 0xBBBBu;
    /* 0x4F = 结束标记。 */
    words[0x4F] = 0xFFFFu; words[0x50] = 0xFFFFu;

    memset(&ident, 0, sizeof(ident));
    memset(&mbx, 0, sizeof(mbx));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATSii_parseIdentity(words, 96u, &ident),
                "parseIdentity 数组足够时成功");
    XETHERCAT_CHECK(pass, fail,
                ident.m_vendorId == 0x00000B95u && ident.m_productCode == 0x00000008u &&
                ident.m_revisionNo == 0x00000001u && ident.m_serialNo == 0x12345678u,
                "parseIdentity 四元组逐值");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSii_parseIdentity(words, 0x0Fu, &ident),
                "只给 0x0F 个字时 parseIdentity 返回 false");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATSii_parseMailbox(words, 96u, &mbx),
                "parseMailbox 数组足够时成功");
    XETHERCAT_CHECK(pass, fail,
                mbx.m_outOffset == 0x1000u && mbx.m_outSize == 128u &&
                mbx.m_inOffset == 0x1080u && mbx.m_inSize == 128u &&
                mbx.m_protocol == 0x0004u, "parseMailbox 取值逐项");

    off = 0u; cnt = 0u;
    XETHERCAT_CHECK(pass, fail,
                XEtherCATSii_findCategory(words, 96u, 10u, &off, &cnt),
                "findCategory(10)：跳过前置零长类别仍找到");
    XETHERCAT_CHECK(pass, fail, off == 0x44u && cnt == 7u,
                "类别 10 数据首字 0x44 / 字数 7");
    off = 0u; cnt = 0u;
    XETHERCAT_CHECK(pass, fail,
                XEtherCATSii_findCategory(words, 96u, 30u, &off, &cnt),
                "findCategory(30) 找到");
    XETHERCAT_CHECK(pass, fail, off == 0x4Du && cnt == 2u,
                "类别 30 数据首字 0x4D / 字数 2");
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATSii_findCategory(words, 96u, 50u, &off, &cnt),
                "findCategory(50) 不存在返回 false");

    text[0] = '\0';
    XETHERCAT_CHECK(pass, fail, XEtherCATSii_string(words, 96u, 1u, text, sizeof(text)),
                "string(1) 找到");
    XETHERCAT_CHECK(pass, fail, strcmp(text, "FIRST") == 0, "string(1)=FIRST");
    XETHERCAT_CHECK(pass, fail, XEtherCATSii_string(words, 96u, 2u, text, sizeof(text)),
                "string(2) 找到");
    XETHERCAT_CHECK(pass, fail, strcmp(text, "SECOND") == 0, "string(2)=SECOND");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSii_string(words, 96u, 3u, text, sizeof(text)),
                "string(3) 越界返回 false");

    /* 畸形 1：类别 10 的长度字段 256 字，越过 96 字数组。 */
    memcpy(bad, words, sizeof(words));
    bad[0x43] = 0x0100u;
    off = 0u; cnt = 0u;
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATSii_findCategory(bad, 96u, 10u, &off, &cnt),
                "类别长度越过数组时 findCategory 返回 false");
    /* 畸形 2：只剩类别类型字、长度字缺失（wordCount 停在 0x41）。 */
    memset(bad, 0, sizeof(bad));
    bad[0x40] = 10u;
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATSii_findCategory(bad, 0x41u, 10u, &off, &cnt),
                "只剩半个类别头时 findCategory 返回 false");
    /* 畸形 3：整段零长类别、无目标、无结束标记——必须返回 false 且不死循环。 */
    memset(bad, 0, sizeof(bad));
    bad[0x40] = 41u; bad[0x41] = 0u;
    bad[0x42] = 41u; bad[0x43] = 0u;
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATSii_findCategory(bad, 0x60u, 10u, &off, &cnt),
                "零长类别段无目标时返回 false（不死循环）");
    return (*fail == 0);
}

#if XINDUSTRY_CHANNEL_ON
static int g_blockData;
static int g_writeDone;
static int g_readDone;
static int g_offline;
static uint8_t g_block[8];
static int g_blockLen;
static uint32_t g_writeReq;
static int g_writeStatus;
static uint32_t g_readReq;
static int g_readStatus;

static void xethercatTestSink(void* user, const XIoLinkEvent* ev)
{
    (void)user;
    if (!ev) return;
    switch (ev->m_type) {
    case XIoLinkEvent_BlockData:
        ++g_blockData;
        g_blockLen = (int)ev->m_len;
        if (ev->m_len <= sizeof(g_block) && ev->m_data)
            memcpy(g_block, ev->m_data, ev->m_len);
        break;
    case XIoLinkEvent_WriteDone:
        ++g_writeDone;
        g_writeReq = ev->m_reqId;
        g_writeStatus = ev->m_status;
        break;
    case XIoLinkEvent_ReadDone:
        ++g_readDone;
        g_readReq = ev->m_reqId;
        g_readStatus = ev->m_status;
        break;
    case XIoLinkEvent_BlockOffline:
        ++g_offline;
        break;
    default:
        break;
    }
}
#endif /* XINDUSTRY_CHANNEL_ON */

static bool xethercatTestFrameCodec(int* pass, int* fail)
{
    XEtherCATFrameBuilder builder;
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t src[6] = { 1u, 2u, 3u, 4u, 5u, 6u };
    uint8_t dst[6] = { 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    uint8_t data[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
    uint32_t len = 0u;
    bool ok;

    XPrintf("========== 1. EtherCAT 帧编解码 ==========\n");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), dst, src),
                "帧组装器初始化");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_APRD,
                                               7u, 3u, 0x0010u, NULL, 4u, NULL),
                "追加 APRD 数据报");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameBuilder_finish(&builder, &len), "帧收尾");
    XETHERCAT_CHECK(pass, fail, len == 32u, "单数据报帧长 32");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrame_isEtherCAT(frame, len), "帧识别为 EtherCAT");
    ok = XEtherCATFrameParser_init(&parser, frame, len);
    XETHERCAT_CHECK(pass, fail, ok, "解析器初始化");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameParser_next(&parser, &dg), "解析第一个数据报");
    XETHERCAT_CHECK(pass, fail, dg.m_command == (uint8_t)XEtherCATCommand_APRD, "命令=APRD");
    XETHERCAT_CHECK(pass, fail, dg.m_index == 7u && dg.m_adp == 3u && dg.m_ado == 0x10u,
                "索引/ADP/ADO 往返");
    XETHERCAT_CHECK(pass, fail, dg.m_dataLen == 4u && dg.m_wkc == 0u, "数据长度/WKC 零值");

    /* 双数据报：前一个 dlength 的 bit15 应置 "还有后续"；解析顺序不变。 */
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), dst, src),
                "双数据报重组装");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_FPWR,
                                               1u, 1u, 0x0800u, data, 4u, NULL),
                "追加 FPWR");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_FPRD,
                                               2u, 1u, 0x0130u, NULL, 2u, NULL),
                "追加 FPRD");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameBuilder_finish(&builder, &len), "双数据报收尾");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameParser_init(&parser, frame, len),
                "双数据报解析初始化");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameParser_next(&parser, &dg) &&
                dg.m_command == (uint8_t)XEtherCATCommand_FPWR &&
                dg.m_index == 1u && dg.m_dataLen == 4u, "双数据报第 1 个");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameParser_next(&parser, &dg) &&
                dg.m_command == (uint8_t)XEtherCATCommand_FPRD &&
                dg.m_index == 2u && dg.m_dataLen == 2u, "双数据报第 2 个");
    XETHERCAT_CHECK(pass, fail, !XEtherCATFrameParser_next(&parser, &dg), "数据报迭代收口");

    frame[12] = 0x00u; frame[13] = 0x00u; /* 非 EtherType 0x88A4 */
    XETHERCAT_CHECK(pass, fail, !XEtherCATFrame_isEtherCAT(frame, len), "错误 EtherType 拒绝");
    return (*fail == 0);
}

static const char s_zsDioEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">ZS-DIO-R-5A-8-ETHERCAT</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Relay output</Name></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen><Name>Linking</Name></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Digital input</Name></Entry>"
    "        <Entry><Index>#x0</Index><SubIndex>0</SubIndex><BitLen>8</BitLen><Name>Test input</Name></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "      <Dc><OpMode><Name>DcSync</Name><AssignActivate>#x300</AssignActivate></OpMode></Dc>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 声明了多个 RxPdo/TxPdo 的 ESI 夹具（订正 2：多 PDO 只能做位数核对）。
 * @details 同一方向两个 PDO（0x1A00/0x1A01 与 0x1600/0x1601），SM 窗口仍 2 字节：
 *          解析器只保留最后一个 PDO，applyToMaster 不应声明条目（否则会拿最后
 *          一个 PDO 的条目去逐值比较而误判）。
 */
static const char s_multiPdoEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">ZS-DIO-MULTI-PDO</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen></Entry>"
    "      </RxPdo>"
    "      <RxPdo Sm=\"2\"><Index>#x1a01</Index>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen></Entry>"
    "      </TxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1601</Index>"
    "        <Entry><Index>#x0</Index><SubIndex>0</SubIndex><BitLen>8</BitLen></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 多个 OpMode（FreeRun 在前、DC-Sync 在后）的 ESI：锁定选择规则与字段独立。
 * @details 第一个 OpMode AssignActivate=0 且带 CycleTimeSync1=2000000；第二个
 *          OpMode AssignActivate=#x300、CycleTimeSync0=1000000、没有 CycleTimeSync1。
 *          正确实现取第一个非 0 的 OpMode（#x300/1000000），且 CycleTimeSync1 为 0
 *          （不继承前一个 OpMode 的 2000000）。若实现「最后一个 OpMode 生效且字段
 *          残留」，会得到 #x300/1000000/2000000；若「第一个 OpMode 生效」则
 *          AssignActivate 为 0——两种错误都会红。
 */
static const char s_multiOpEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">DC-MULTI-OP</Type>"
    "      <Dc>"
    "        <OpMode><Name>FreeRun</Name><AssignActivate>#x0</AssignActivate>"
    "          <CycleTimeSync0>4000000</CycleTimeSync0>"
    "          <CycleTimeSync1>2000000</CycleTimeSync1>"
    "        </OpMode>"
    "        <OpMode><Name>DcSync</Name><AssignActivate>#x300</AssignActivate>"
    "          <CycleTimeSync0>1000000</CycleTimeSync0>"
    "        </OpMode>"
    "      </Dc>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 12 位条目的 ESI：锁定「位长只支持 1/8/16/32」的 fail-closed。
 * @details 其余与 ZS-DIO 相同；第二个输出条目 BitLen=12。若实现静默按 12 位
 *          生成/截断点，build 会成功 → 断言红。
 */
static const char s_bitLen12Esi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">ZS-DIO-BAD-BITLEN</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"3\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Relay output</Name></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>12</BitLen><Name>Linking</Name></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Digital input</Name></Entry>"
    "        <Entry><Index>#x0</Index><SubIndex>0</SubIndex><BitLen>8</BitLen><Name>Test input</Name></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 9 条目 ESI：锁定 fillSetup 对超 XETHERCAT_PDO_DECL_ENTRIES 的降级口径。
 * @details 输出 PDO 一个、9 个映射条目（> 8）；fillSetup 必须只写索引 0x1A00、
 *          把 m_rxPdoEntryCount 留 0 且一个条目都不写（截断写 8 条会红）。
 */
static const char s_nineEntryEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">ZS-DIO-NINE-ENTRIES</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"9\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>3</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>4</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>5</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>6</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>7</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>8</SubIndex><BitLen>8</BitLen></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>9</SubIndex><BitLen>8</BitLen></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 扰动 ESI：ProductCode、输入 SM 起始/长度、条目名各改一处。
 * @details 用来证明父类 build 真的跟着 ESI 走而不是写死 ZS-DIO 常量：
 *          ProductCode 9、输入 SM 0x1190/4、首条目名 "Relay output X"。
 *          只有扰动用例能让「写死实现」变红（纯相等只能证明两处一致）。
 */
static const char s_perturbedEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000009\" RevisionNo=\"#x00000001\">ZS-DIO-PERTURBED</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <Sm DefaultSize=\"4\" StartAddress=\"#x1190\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Relay output X</Name></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen><Name>Linking</Name></Entry>"
    "      </RxPdo>"
    "      <TxPdo Sm=\"3\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Digital input</Name></Entry>"
    "        <Entry><Index>#x0</Index><SubIndex>0</SubIndex><BitLen>8</BitLen><Name>Test input</Name></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "      <Dc><OpMode><Name>DcSync</Name><AssignActivate>#x300</AssignActivate></OpMode></Dc>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 只有输入方向的 ESI：没有 Outputs SM / RxPdo。
 * @details 施工单订正 5：byteLen 为 0 的方向不生成块；输入-only 是合法形态
 *          （表里只有块 id 1，点 role 从 0 起按输入条目顺序分配）。
 */
static const char s_inputOnlyEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000010\" RevisionNo=\"#x00000001\">ZS-ONLY-IN</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1180\" ControlByte=\"#x20\" Enable=\"1\">Inputs</Sm>"
    "      <TxPdo Sm=\"2\"><Index>#x1600</Index><Name>Inputs</Name>"
    "        <Entry><Index>#x6000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Digital input</Name></Entry>"
    "        <Entry><Index>#x6000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen><Name>Digital input 2</Name></Entry>"
    "      </TxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

/**
 * @brief 只有输出方向的 ESI：没有 Inputs SM / TxPdo。
 * @details 输出-only 同样合法：表里只有块 id 0（period 0，只写命令区）。
 */
static const char s_outputOnlyEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000011\" RevisionNo=\"#x00000001\">ZS-ONLY-OUT</Type>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1000\" ControlByte=\"#x26\" Enable=\"1\">MBoxOut</Sm>"
    "      <Sm DefaultSize=\"128\" StartAddress=\"#x1080\" ControlByte=\"#x22\" Enable=\"1\">MBoxIn</Sm>"
    "      <Sm DefaultSize=\"2\" StartAddress=\"#x1100\" ControlByte=\"#x24\" Enable=\"1\">Outputs</Sm>"
    "      <RxPdo Sm=\"2\"><Index>#x1a00</Index><Name>Outputs</Name>"
    "        <Entry><Index>#x7000</Index><SubIndex>1</SubIndex><BitLen>8</BitLen><Name>Relay output</Name></Entry>"
    "        <Entry><Index>#x7000</Index><SubIndex>2</SubIndex><BitLen>8</BitLen><Name>Linking</Name></Entry>"
    "      </RxPdo>"
    "      <Mailbox><CoE/></Mailbox>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

static XEtherCATEsiDevice g_esiDevice;

/** @brief 只用于锁定 Dc/OpMode 周期解析的极小 ESI（字母序/元素顺序照 ESI 惯例）。 */
static const char s_dcCycleEsi[] =
    "<?xml version=\"1.0\"?>"
    "<EtherCATInfo Version=\"1.2\">"
    "  <Vendor><Id>#x00000b95</Id><Name>ZHONGSHENGKEJI</Name></Vendor>"
    "  <Descriptions><Devices>"
    "    <Device Physics=\"YY\">"
    "      <Type ProductCode=\"#x00000008\" RevisionNo=\"#x00000001\">DC-CYCLE</Type>"
    "      <Dc><OpMode><Name>DcSync</Name><AssignActivate>#x0700</AssignActivate>"
    "        <CycleTimeSync0>1000000</CycleTimeSync0>"
    "        <CycleTimeSync1>2000000</CycleTimeSync1>"
    "      </OpMode></Dc>"
    "    </Device>"
    "  </Devices></Descriptions>"
    "</EtherCATInfo>";

static bool xethercatTestEsi(int* pass, int* fail)
{
    XEtherCATEsiDevice devs[2];
    char err[128];
    int count;

    XPrintf("========== 0. ESI XML 解析（XXmlStreamReader） ==========\n");
    memset(devs, 0, sizeof(devs));
    count = XEtherCATEsi_loadText(s_zsDioEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "ESI 解析到 1 台 Device");
    if (count != 1) return false;
    g_esiDevice = devs[0];
    XETHERCAT_CHECK(pass, fail, strcmp(devs[0].m_name, "ZS-DIO-R-5A-8-ETHERCAT") == 0, "型号名");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_vendorId == 0x00000B95u, "VendorId");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_productCode == 0x00000008u &&
                devs[0].m_setup.m_revisionNo == 0x00000001u,
                "ProductCode/RevisionNo");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_mailboxOutStart == 0x1000u &&
                devs[0].m_setup.m_mailboxOutLen == 128u &&
                devs[0].m_setup.m_mailboxOutCtrl == 0x26u, "SM0 邮箱");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_mailboxInStart == 0x1080u &&
                devs[0].m_setup.m_mailboxInLen == 128u &&
                devs[0].m_setup.m_mailboxInCtrl == 0x22u, "SM1 邮箱");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_outputStart == 0x1100u &&
                devs[0].m_setup.m_outputLen == 2u &&
                devs[0].m_setup.m_outputCtrl == 0x24u, "SM2 输出");
    XETHERCAT_CHECK(pass, fail, devs[0].m_setup.m_inputStart == 0x1180u &&
                devs[0].m_setup.m_inputLen == 2u &&
                devs[0].m_setup.m_inputCtrl == 0x20u, "SM3 输入");
    XETHERCAT_CHECK(pass, fail, devs[0].m_hasCoE == 1u && devs[0].m_setup.m_hasMailbox == 1u,
                "CoE 邮箱");
    XETHERCAT_CHECK(pass, fail, devs[0].m_hasDc == 1u, "DC 声明");
    XETHERCAT_CHECK(pass, fail,
                devs[0].m_setup.m_dcAssignActivate == 0x0300u &&
                devs[0].m_setup.m_dcCycle0Ns == 0u &&
                devs[0].m_setup.m_dcCycle1Ns == 0u,
                "Dc/OpMode 的 AssignActivate/周期写进配置（#x300，周期 0）");
    XETHERCAT_CHECK(pass, fail, devs[0].m_rxPdo.m_index == 0x1A00u && devs[0].m_rxPdo.m_sm == 2u &&
                devs[0].m_rxPdo.m_entryCount == 2u && devs[0].m_rxPdo.m_bits == 16u,
                "RxPdo 0x1A00/2 条/16 位");
    XETHERCAT_CHECK(pass, fail, devs[0].m_txPdo.m_index == 0x1600u && devs[0].m_txPdo.m_sm == 3u &&
                devs[0].m_txPdo.m_entryCount == 2u && devs[0].m_txPdo.m_bits == 16u,
                "TxPdo 0x1600/2 条/16 位");
    XETHERCAT_CHECK(pass, fail,
                devs[0].m_rxPdoElements == 1u && devs[0].m_txPdoElements == 1u,
                "单 PDO ESI：RxPdo/TxPdo 元素计数各 1");
    /* PDO / 条目的 <Name>（施工单 §1；缺失则不写 → 空串断言会红）。 */
    XETHERCAT_CHECK(pass, fail,
                strcmp(devs[0].m_rxPdo.m_name, "Outputs") == 0 &&
                strcmp(devs[0].m_txPdo.m_name, "Inputs") == 0,
                "PDO 名解析（Outputs / Inputs）");
    XETHERCAT_CHECK(pass, fail,
                strcmp(devs[0].m_rxPdo.m_entries[0].m_name, "Relay output") == 0 &&
                strcmp(devs[0].m_rxPdo.m_entries[1].m_name, "Linking") == 0 &&
                strcmp(devs[0].m_txPdo.m_entries[0].m_name, "Digital input") == 0 &&
                strcmp(devs[0].m_txPdo.m_entries[1].m_name, "Test input") == 0,
                "条目名解析（Relay output/Linking/Digital input/Test input）");
    /* Dc/OpMode 的周期字段（fixture 没有 → 0；另一个极小 ESI 有 → 逐值）。 */
    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadText(s_dcCycleEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "DC 周期 ESI 解析到 1 台 Device");
    if (count == 1) {
        XETHERCAT_CHECK(pass, fail,
                    devs[0].m_hasDc == 1u &&
                    devs[0].m_setup.m_dcAssignActivate == 0x0700u &&
                    devs[0].m_setup.m_dcCycle0Ns == 1000000u &&
                    devs[0].m_setup.m_dcCycle1Ns == 2000000u,
                    "AssignActivate #x700 / CycleTimeSync0 / CycleTimeSync1 逐值解析");
    }
    /* 多个 OpMode：取第一个 AssignActivate 非 0 的；周期字段不跨 OpMode 继承。 */
    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadText(s_multiOpEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "多 OpMode ESI 解析到 1 台 Device");
    if (count == 1) {
        XETHERCAT_CHECK(pass, fail,
                    devs[0].m_hasDc == 1u &&
                    devs[0].m_setup.m_dcAssignActivate == 0x0300u &&
                    devs[0].m_setup.m_dcCycle0Ns == 1000000u &&
                    devs[0].m_setup.m_dcCycle1Ns == 0u,
                    "多 OpMode：取第一个非 0 的 #x300/1ms，SYNC1 周期不继承前一个");
    }
    return (*fail == 0);
}

static bool xethercatTestEsiLoadFile(int* pass, int* fail)
{
    const char* pathText = "xethercat_esi_tmp.xml";
    const char* missingText = "xethercat_esi_missing_tmp.xml";
    XString* path;
    XFile* file;
    XEtherCATEsiDevice devs[2];
    char err[128];
    int count;

    XPrintf("========== 0b. ESI 文件路径加载（XEtherCATEsi_loadFile） ==========\n");
    path = XString_create_utf8(pathText);
    file = path ? XFile_create_2(path) : NULL;
    if (!path || !file) {
        XETHERCAT_CHECK(pass, fail, false, "临时 ESI 文件对象创建");
        if (file) XFile_deleteLater((XObject*)file);
        if (path) { XFile_remove_static(path); XClassDelete(path); }
        return false;
    }
    if (!XFile_open_2(file, XIODevice_WriteOnly | XIODevice_Create | XIODevice_Truncate, 0)) {
        XETHERCAT_CHECK(pass, fail, false, "临时 ESI 文件打开（写）");
        XFile_deleteLater((XObject*)file);
        XFile_remove_static(path);
        XClassDelete(path);
        return false;
    }
    XETHERCAT_CHECK(pass, fail,
                XIODevice_write_3((XIODevice*)file, s_zsDioEsi) == (int64_t)strlen(s_zsDioEsi),
                "临时 ESI 文件写入完整");
    XIODevice_close_base((XIODevice*)file);
    XFile_deleteLater((XObject*)file);

    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadFile(XString_toUtf8(path), devs, 2, err,
                                  (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "loadFile 解析到 1 台 Device");
    if (count == 1) {
        XETHERCAT_CHECK(pass, fail, strcmp(devs[0].m_name, g_esiDevice.m_name) == 0,
                    "loadFile 型号名与 loadText 一致");
        XETHERCAT_CHECK(pass, fail,
                    devs[0].m_setup.m_mailboxOutStart == g_esiDevice.m_setup.m_mailboxOutStart &&
                    devs[0].m_setup.m_mailboxOutLen == g_esiDevice.m_setup.m_mailboxOutLen &&
                    devs[0].m_setup.m_mailboxOutCtrl == g_esiDevice.m_setup.m_mailboxOutCtrl,
                    "loadFile SM0 起始/长度/控制字与 loadText 一致");
    }

    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadFile(missingText, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 0, "不存在的路径返回 0");
    XETHERCAT_CHECK(pass, fail, err[0] != '\0', "不存在的路径 err 文本非空");

    XFile_remove_static(path);
    XClassDelete(path);
    return (*fail == 0);
}

/**
 * @brief fillSetup：ESI 设备 → 主站配置（含 PDO 声明）的公共入口。
 * @details 覆盖单 PDO 正常路径、多 PDO 降级（索引/条目都 0）、9 条目降级
 *          （只写索引、条目计数 0、canary 未被写）。applyToMaster 复用本函数，
 *          既有 PDO 核对用例继续验证该路径。
 */
static bool xethercatTestEsiFillSetup(int* pass, int* fail)
{
    typedef struct SetupGuard {
        uint32_t m_before;
        XEtherCATSlaveSetup m_setup;
        uint32_t m_after;
    } SetupGuard;
    XEtherCATEsiDevice devs[2];
    XEtherCATSlaveSetup setup;
    SetupGuard guard;
    char err[128];
    int count;
    int i;

    XPrintf("========== 0c. ESI fillSetup（PDO 声明公共入口） ==========\n");
    memset(devs, 0, sizeof(devs));
    count = XEtherCATEsi_loadText(s_zsDioEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "fillSetup 夹具解析到 1 台 Device");
    if (count != 1) return false;
    memset(&setup, 0, sizeof(setup));
    XETHERCAT_CHECK(pass, fail, XEtherCATEsi_fillSetup(&devs[0], &setup),
                    "fillSetup 单 PDO 返回 true");
    XETHERCAT_CHECK(pass, fail,
                    setup.m_rxPdoIndex == 0x1A00u && setup.m_rxPdoEntryCount == 2u &&
                    setup.m_rxPdoEntries[0] == 0x70000108u &&
                    setup.m_rxPdoEntries[1] == 0x70000208u,
                    "fillSetup 输出 PDO 索引/2 条目逐值");
    XETHERCAT_CHECK(pass, fail,
                    setup.m_txPdoIndex == 0x1600u && setup.m_txPdoEntryCount == 2u &&
                    setup.m_txPdoEntries[0] == 0x60000108u &&
                    setup.m_txPdoEntries[1] == 0x00000008u,
                    "fillSetup 输入 PDO 索引/2 条目逐值");
    XETHERCAT_CHECK(pass, fail,
                    setup.m_vendorId == 0x00000B95u && setup.m_outputStart == 0x1100u &&
                    setup.m_inputStart == 0x1180u && setup.m_dcAssignActivate == 0x0300u,
                    "fillSetup 保留 ESI 的 identity/SM/DC");

    /* 多 PDO：一个方向 >1 个 PDO 时只留位数、索引与条目都 0（行为不变）。 */
    memset(devs, 0, sizeof(devs));
    count = XEtherCATEsi_loadText(s_multiPdoEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "多 PDO 夹具解析到 1 台 Device");
    if (count == 1) {
        memset(&setup, 0, sizeof(setup));
        XETHERCAT_CHECK(pass, fail, XEtherCATEsi_fillSetup(&devs[0], &setup),
                        "fillSetup 多 PDO 仍返回 true");
        XETHERCAT_CHECK(pass, fail,
                        setup.m_rxPdoIndex == 0u && setup.m_rxPdoEntryCount == 0u &&
                        setup.m_txPdoIndex == 0u && setup.m_txPdoEntryCount == 0u,
                        "fillSetup 多 PDO：索引/条目都不声明（降级为只核位数）");
    }

    /* 9 条目（> XETHERCAT_PDO_DECL_ENTRIES=8）：只写索引、不写条目。 */
    memset(devs, 0, sizeof(devs));
    count = XEtherCATEsi_loadText(s_nineEntryEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "9 条目夹具解析到 1 台 Device");
    if (count == 1) {
        memset(&guard, 0, sizeof(guard));
        guard.m_before = 0xDEADBEEFu;
        guard.m_after = 0xFEEDFACEu;
        XETHERCAT_CHECK(pass, fail, XEtherCATEsi_fillSetup(&devs[0], &guard.m_setup),
                        "fillSetup 9 条目仍返回 true");
        XETHERCAT_CHECK(pass, fail,
                        guard.m_before == 0xDEADBEEFu && guard.m_after == 0xFEEDFACEu,
                        "9 条目：out 前后的 canary 字段未被写");
        XETHERCAT_CHECK(pass, fail,
                        guard.m_setup.m_rxPdoIndex == 0x1A00u &&
                        guard.m_setup.m_rxPdoEntryCount == 0u,
                        "9 条目：只置索引 0x1A00、条目计数仍为 0");
        for (i = 0; i < (int)XETHERCAT_PDO_DECL_ENTRIES; ++i) {
            /* 只看超限的那一侧（RxPdo 9 条）；TxPdo 只 1 条，按正常口径写 0 号槽。 */
            XETHERCAT_CHECK(pass, fail,
                            guard.m_setup.m_rxPdoEntries[i] == 0u,
                            "9 条目：rx 条目数组未被截断写入");
        }
    }
    return (*fail == 0);
}

#if XINDUSTRY_CHANNEL_ON
static bool xethercatTestLinkContract(XEtherCATMaster* master,
                                      XEtherCATVirtualSlave* slave,
                                      int* pass, int* fail)
{
    XEtherCATLink* link;
    XIoWriteData wd;
    uint8_t one = 1u;
    uint64_t t;
    const XIoBlockSpec* outBlock;
    const XIoBlockSpec* inBlock;

    XPrintf("========== 4. XEtherCATLink（XIoLink） ==========\n");
    outBlock = XIoTable_block(XEtherCATIoModule_table(&g_zsDioIo->m_base), 0u);
    inBlock = XIoTable_block(XEtherCATIoModule_table(&g_zsDioIo->m_base), 1u);
    link = XEtherCATLink_create(master);
    XETHERCAT_CHECK(pass, fail, link != NULL && outBlock && inBlock, "链路/声明表创建");
    if (link && outBlock && inBlock) {
        XIoLink_setSink(&link->m_base, xethercatTestSink, NULL);
        XETHERCAT_CHECK(pass, fail,
                    XIoLink_bind_base(&link->m_base, 0u, outBlock->m_native,
                                      outBlock->m_byteLen), "绑定输出块");
        XETHERCAT_CHECK(pass, fail,
                    XIoLink_bind_base(&link->m_base, 1u, inBlock->m_native,
                                      inBlock->m_byteLen), "绑定输入块");
        XETHERCAT_CHECK(pass, fail, XIoLink_start_base(&link->m_base), "链路 Start");
        XETHERCAT_CHECK(pass, fail,
                    XIoLink_setSchedule_base(&link->m_base, 1u, 4u, true),
                    "输入块 4ms 调度");
        memset(&wd, 0, sizeof(wd));
        wd.m_blockId = 0u;
        wd.m_bitOffset = 2u;
        wd.m_bitLength = 1u;
        wd.m_data = &one;
        wd.m_len = 1u;
        XETHERCAT_CHECK(pass, fail, XIoLink_write_base(&link->m_base, 21u, &wd),
                    "写继电器 bit2 受理");
        t = 0u;
        while (t < 500u && g_writeDone == 0) { xethercatTestPumpMs(1); ++t; }
        XETHERCAT_CHECK(pass, fail, g_writeDone > 0 && g_writeReq == 21u &&
                    g_writeStatus == (int)XIoStatus_Ok, "写完成 Ok（下一周期）");
        XETHERCAT_CHECK(pass, fail, (XEtherCATVirtualSlave_outputs(slave) & 0x04u) != 0u,
                    "从站继电器 bit2 置位");

        XEtherCATVirtualSlave_setInputs(slave, 0x81u);
        g_blockData = 0;
        t = 0u;
        while (t < 500u && g_blockData == 0) { xethercatTestPumpMs(1); ++t; }
        XETHERCAT_CHECK(pass, fail, g_blockData > 0 && g_blockLen == 2 &&
                    (g_block[0] & 0x81u) == 0x81u, "输入 BlockData 0x81");

        g_readDone = 0;
        XETHERCAT_CHECK(pass, fail, XIoLink_read_base(&link->m_base, 22u, 1u),
                    "显式读输入块受理");
        t = 0u;
        while (t < 200u && g_readDone == 0) { xethercatTestPumpMs(1); ++t; }
        XETHERCAT_CHECK(pass, fail, g_readDone > 0 && g_readReq == 22u &&
                    g_readStatus == (int)XIoStatus_Ok, "显式读完成 Ok");
        XIoLink_stop_base(&link->m_base);
        XClassDelete(link);
    } else if (link) {
        XClassDelete(link);   /* 声明表无效时也收口，不留悬挂对象。 */
    }
    return (*fail == 0);
}

/** @brief 声明表里某 role 的点是否逐项匹配（block/offset/方向/格式/位偏移/名字）。 */
static bool xethercatTestPointIs(const XIoTable* table, uint16_t role, uint16_t blockId,
                                 uint32_t offset, XIoAccess access, XIoFormat format,
                                 uint32_t bitOffset, const char* tag)
{
    const XIoPointSpec* p = XIoTable_point(table, role);
    if (!p || !tag) return false;
    return p->m_blockId == blockId && p->m_offset == offset && p->m_access == access &&
           p->m_desc.m_format == (unsigned)format &&
           p->m_desc.m_bitOffset == (bitOffset & 0x3Fu) &&
           p->m_tag && strcmp(p->m_tag, tag) == 0;
}

/**
 * @brief 4b-a/b/d/e：通用 IO 模块父类读 ESI 自动生成配置与声明表。
 * @details a) ZsDioIo 内置 ESI → setup/table（28 点，含位展开 0~23 与整字节
 *              25~28）+ XIoTable_valid；
 *          b) 与裸 ESI `XEtherCATEsi_fillSetup` 逐字节一致，并用扰动 ESI 证明
 *              build 跟着 ESI 变（不是写死）；基类缺省 role 0..3 全局单调；
 *          d) 多 PDO / 12 位条目 / identity 不匹配三条 fail-closed；
 *          e) setEsiPath 读文件成功、不存在路径失败并写 err、清空后回落内置文本。
 */
static bool xethercatTestIoModule(int* pass, int* fail)
{
    XEtherCATZsDioIo io;
    XEtherCATIoModule* base;
    XEtherCATIoModule perturbed;
    const XEtherCATSlaveSetup* setup;
    const XIoTable* table;
    const XEtherCATEsiDevice* dev;
    XEtherCATEsiDevice rawDevs[2];
    XEtherCATSlaveSetup expected;
    const XIoBlockSpec* blk;
    char err[128];
    char pathText[260];
    const char* longPath;
    XString* path;
    XFile* file;
    int count;

    XPrintf("========== 4b. 通用 IO 模块父类 + ZS-DIO 子类（ESI 自动配置） ==========\n");
    XEtherCATZsDioIo_init(&io);
    base = &io.m_base;
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                "ZsDioIo 内置 ESI 构建成功");
    XETHERCAT_CHECK(pass, fail, XEtherCATZsDioIo_esiText()[0] &&
                strcmp(s_zsDioEsi, XEtherCATZsDioIo_esiText()) == 0,
                "子类内置 ESI 与夹具逐字节一致");

    /* ---- a. setup 与配置项 ---- */
    setup = XEtherCATIoModule_setup(base);
    XETHERCAT_CHECK(pass, fail,
                setup &&
                setup->m_vendorId == 0x00000B95u &&
                setup->m_productCode == 0x00000008u &&
                setup->m_revisionNo == 0x00000001u,
                "setup：vendor 0x0B95 / product 8 / rev 1");
    XETHERCAT_CHECK(pass, fail,
                setup &&
                setup->m_mailboxOutStart == 0x1000u && setup->m_mailboxOutLen == 128u &&
                setup->m_outputStart == 0x1100u && setup->m_outputLen == 2u &&
                setup->m_inputStart == 0x1180u && setup->m_inputLen == 2u,
                "setup：SM0 0x1000/128、SM2 0x1100/2、SM3 0x1180/2");
    XETHERCAT_CHECK(pass, fail,
                setup &&
                setup->m_rxPdoIndex == 0x1A00u && setup->m_rxPdoEntryCount == 2u &&
                setup->m_rxPdoEntries[0] == 0x70000108u &&
                setup->m_rxPdoEntries[1] == 0x70000208u &&
                setup->m_txPdoIndex == 0x1600u && setup->m_txPdoEntryCount == 2u &&
                setup->m_txPdoEntries[0] == 0x60000108u &&
                setup->m_txPdoEntries[1] == 0x00000008u,
                "setup：PDO 声明 0x1A00/2 条与 0x1600/2 条");
    XETHERCAT_CHECK(pass, fail, setup && setup->m_dcAssignActivate == 0x0300u,
                "setup：m_dcAssignActivate = 0x0300（ESI 的 DC 声明）");

    dev = XEtherCATIoModule_device(base);
    XETHERCAT_CHECK(pass, fail,
                dev &&
                strcmp(dev->m_rxPdo.m_name, "Outputs") == 0 &&
                strcmp(dev->m_txPdo.m_name, "Inputs") == 0 &&
                strcmp(dev->m_rxPdo.m_entries[0].m_name, "Relay output") == 0 &&
                strcmp(dev->m_txPdo.m_entries[1].m_name, "Test input") == 0,
                "device：PDO/条目 <Name> 进入 ESI 设备副本");

    table = XEtherCATIoModule_table(base);
    XETHERCAT_CHECK(pass, fail, table && table->m_blockCount == 2 && table->m_pointCount == 28,
                "table：2 块 + 28 点（位展开 24 + 整字节 4）");
    blk = XIoTable_block(table, 0u);
    XETHERCAT_CHECK(pass, fail,
                blk && blk->m_id == 0u && strcmp(blk->m_name, "outputs") == 0 &&
                blk->m_byteLen == 2u && blk->m_periodMs == 0u && blk->m_native,
                "块 0 = 输出：2 字节、period 0");
    blk = XIoTable_block(table, 1u);
    XETHERCAT_CHECK(pass, fail,
                blk && blk->m_id == 1u && strcmp(blk->m_name, "inputs") == 0 &&
                blk->m_byteLen == 2u && blk->m_periodMs == 4u && blk->m_native,
                "块 1 = 输入：2 字节、period 4ms");
    XETHERCAT_CHECK(pass, fail, XIoTable_valid(table, err, (uint32_t)sizeof(err)),
                "XIoTable_valid 通过");
    /* 位展开点：role 0~7 / 8~15 / 16~23（施工单订正 1 的完整 28 点表）。 */
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 0u, 0u, 0u, XIoAccess_Write,
                                     XIoFormat_Bit, 0u, "继电器1") &&
                xethercatTestPointIs(table, 7u, 0u, 0u, XIoAccess_Write,
                                     XIoFormat_Bit, 7u, "继电器8"),
                "role 0/7 = 继电器 1/8（输出字节 0 的 bit0/bit7）");
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 8u, 0u, 1u, XIoAccess_Write,
                                     XIoFormat_Bit, 0u, "联动1") &&
                xethercatTestPointIs(table, 15u, 0u, 1u, XIoAccess_Write,
                                     XIoFormat_Bit, 7u, "联动8"),
                "role 8/15 = 联动 1/8（输出字节 1 的 bit0/bit7）");
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 16u, 1u, 0u, XIoAccess_Read,
                                     XIoFormat_Bit, 0u, "DI1") &&
                xethercatTestPointIs(table, 23u, 1u, 0u, XIoAccess_Read,
                                     XIoFormat_Bit, 7u, "DI8"),
                "role 16/23 = DI 1/8（输入字节 0 的 bit0/bit7）");
    /* 整字节视图：25/26 写输出、27/28 读输入。 */
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 25u, 0u, 0u, XIoAccess_Write,
                                     XIoFormat_U8, 0u, "继电器位图") &&
                xethercatTestPointIs(table, 26u, 0u, 1u, XIoAccess_Write,
                                     XIoFormat_U8, 0u, "联动位图"),
                "role 25/26 = 继电器/联动整字节（U8 写）");
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 27u, 1u, 0u, XIoAccess_Read,
                                     XIoFormat_U8, 0u, "DI位图") &&
                xethercatTestPointIs(table, 28u, 1u, 1u, XIoAccess_Read,
                                     XIoFormat_U8, 0u, "Test input（占位）"),
                "role 27/28 = DI/Test input 整字节（U8 读）");

    /* ---- b. 与裸 ESI fillSetup 逐字节一致 ---- */
    memset(rawDevs, 0, sizeof(rawDevs));
    err[0] = '\0';
    count = XEtherCATEsi_loadText(XEtherCATZsDioIo_esiText(), rawDevs, 2,
                                  err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1,
                "裸 ESI 解析到 1 台 Device（与内置文本同源）");
    if (count == 1) {
        memset(&expected, 0, sizeof(expected));
        XETHERCAT_CHECK(pass, fail, XEtherCATEsi_fillSetup(&rawDevs[0], &expected),
                    "裸 ESI fillSetup 成功");
        XETHERCAT_CHECK(pass, fail,
                    setup && memcmp(&expected, setup, sizeof(expected)) == 0,
                    "build 的 setup 与裸 ESI fillSetup 逐字节一致（证明按 ESI 生成）");
    }

    /* ---- b2. 扰动 ESI：ProductCode / 输入 SM / 条目名跟着变 ---- */
    XEtherCATIoModule_init(&perturbed);
    XEtherCATIoModule_setEsiText(&perturbed, s_perturbedEsi);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&perturbed),
                "扰动 ESI（基类，2 输出 + 2 输入）构建成功");
    setup = XEtherCATIoModule_setup(&perturbed);
    table = XEtherCATIoModule_table(&perturbed);
    XETHERCAT_CHECK(pass, fail,
                setup && setup->m_productCode == 0x00000009u &&
                setup->m_inputStart == 0x1190u && setup->m_inputLen == 4u,
                "扰动后 setup 跟着 ESI 变（product 9 / 输入 0x1190/4）");
    blk = XIoTable_block(table, 1u);
    XETHERCAT_CHECK(pass, fail,
                blk && blk->m_byteLen == 4u && blk->m_periodMs == 4u,
                "扰动后输入块字节数跟着变成 4");
    XETHERCAT_CHECK(pass, fail,
                table && table->m_pointCount == 4 &&
                XIoTable_point(table, 0u) && XIoTable_point(table, 1u) &&
                XIoTable_point(table, 2u) && XIoTable_point(table, 3u) &&
                XIoTable_point(table, 4u) == NULL,
                "基类缺省 RoleForEntry：2 输出 + 2 输入 → role 0..3 唯一");
    XETHERCAT_CHECK(pass, fail,
                xethercatTestPointIs(table, 0u, 0u, 0u, XIoAccess_Write,
                                     XIoFormat_U8, 0u, "Relay output X") &&
                xethercatTestPointIs(table, 2u, 1u, 0u, XIoAccess_Read,
                                     XIoFormat_U8, 0u, "Digital input"),
                "扰动后点名字/接口跟着 ESI 变（Relay output X）");
    XETHERCAT_CHECK(pass, fail, XIoTable_valid(table, err, (uint32_t)sizeof(err)),
                "扰动表 XIoTable_valid 通过");
    /* 再 build 一次：缺省 role 计数器必须复位（否则会得到 4..7 或 role 重复）。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&perturbed) &&
                XIoTable_point(XEtherCATIoModule_table(&perturbed), 0u) != NULL &&
                XIoTable_point(XEtherCATIoModule_table(&perturbed), 4u) == NULL,
                "重复 build：缺省 role 计数器复位（role 仍从 0 起）");

    /* ---- 订正 5：输入-only / 输出-only 都是合法构建（只生成非空方向的块）。 ---- */
    XEtherCATIoModule_setEsiText(&perturbed, s_inputOnlyEsi);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&perturbed),
                "输入-only ESI：合法构建");
    table = XEtherCATIoModule_table(&perturbed);
    XETHERCAT_CHECK(pass, fail,
                table && table->m_blockCount == 1 &&
                XIoTable_block(table, 0u) == NULL && XIoTable_block(table, 1u) != NULL &&
                XIoTable_block(table, 1u)->m_byteLen == 2u &&
                XIoTable_block(table, 1u)->m_periodMs == 4u,
                "输入-only：只有块 id 1（2 字节 / period 4ms）");
    XETHERCAT_CHECK(pass, fail,
                table && table->m_pointCount == 2 &&
                xethercatTestPointIs(table, 0u, 1u, 0u, XIoAccess_Read,
                                     XIoFormat_U8, 0u, "Digital input") &&
                xethercatTestPointIs(table, 1u, 1u, 1u, XIoAccess_Read,
                                     XIoFormat_U8, 0u, "Digital input 2") &&
                XIoTable_valid(table, err, (uint32_t)sizeof(err)),
                "输入-only：role 0..1 落在块 1 且表自洽");
    XEtherCATIoModule_setEsiText(&perturbed, s_outputOnlyEsi);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&perturbed),
                "输出-only ESI：合法构建");
    table = XEtherCATIoModule_table(&perturbed);
    XETHERCAT_CHECK(pass, fail,
                table && table->m_blockCount == 1 &&
                XIoTable_block(table, 0u) != NULL && XIoTable_block(table, 1u) == NULL &&
                XIoTable_block(table, 0u)->m_byteLen == 2u &&
                XIoTable_block(table, 0u)->m_periodMs == 0u,
                "输出-only：只有块 id 0（2 字节 / period 0）");
    XETHERCAT_CHECK(pass, fail,
                table && table->m_pointCount == 2 &&
                xethercatTestPointIs(table, 0u, 0u, 0u, XIoAccess_Write,
                                     XIoFormat_U8, 0u, "Relay output") &&
                XIoTable_valid(table, err, (uint32_t)sizeof(err)),
                "输出-only：role 0..1 落在块 0 且表自洽");
    XEtherCATIoModule_deinit(&perturbed);

    /* ---- d. 失败路径 ---- */
    XEtherCATIoModule_setEsiText(base, s_multiPdoEsi);   /* 非空文本优先于虚槽。 */
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATIoModule_build(base) &&
                strstr(XEtherCATIoModule_errorText(base), "多 PDO") != NULL,
                "多 PDO ESI → build false + err 含「多 PDO」");
    XEtherCATIoModule_setEsiText(base, NULL);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                "清空 setEsiText 后回落内置 ESI 并重建成功");
    XEtherCATIoModule_setEsiText(base, s_bitLen12Esi);
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATIoModule_build(base) &&
                strstr(XEtherCATIoModule_errorText(base), "位长") != NULL,
                "12 位条目 → build false + err 含「位长」");
    XEtherCATIoModule_setEsiText(base, NULL);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                "恢复内置 ESI 重建成功");
    XEtherCATIoModule_setIdentityFilter(base, 0x00001234u, 0x00000008u, 0x00000001u);
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATIoModule_build(base) &&
                XEtherCATIoModule_errorText(base)[0] != '\0',
                "identity filter 不匹配 → build false + err 非空");
    XEtherCATIoModule_setIdentityFilter(base, 0u, 0u, 0u);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                "清空 identity filter 后重建成功");

    /* ---- e. setEsiPath 读文件 ---- */
    XStrncpy(pathText, "xethercat_io_module_tmp.xml", sizeof(pathText) - 1u);
    pathText[sizeof(pathText) - 1u] = '\0';
    path = XString_create_utf8(pathText);
    file = path ? XFile_create_2(path) : NULL;
    if (path && file &&
        XFile_open_2(file, XIODevice_WriteOnly | XIODevice_Create | XIODevice_Truncate, 0)) {
        XETHERCAT_CHECK(pass, fail,
                    XIODevice_write_3((XIODevice*)file, XEtherCATZsDioIo_esiText()) ==
                    (int64_t)strlen(XEtherCATZsDioIo_esiText()),
                    "IO 模块路径夹具写入完整");
        XIODevice_close_base((XIODevice*)file);
        XFile_deleteLater((XObject*)file);
        /* path > text 优先级：文本故意设成扰动 ESI（若文本优先，product 会变 9、
         * 输入 SM 变 0x1190/4），路径指向内置 ESI —— build 成功且 setup 必须是
         * 路径那份；错误实现（text 优先）会让下面的字段断言红。 */
        XEtherCATIoModule_setEsiText(base, s_perturbedEsi);
        XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_setEsiPath(base, pathText),
                    "setEsiPath 受理（临时文件；同时保留冲突的 ESI 文本）");
        XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                    "path > text：build 成功（路径优先于冲突文本）");
        XETHERCAT_CHECK(pass, fail,
                    XEtherCATIoModule_setup(base)->m_productCode == 0x00000008u &&
                    XEtherCATIoModule_setup(base)->m_inputStart == 0x1180u &&
                    XEtherCATIoModule_setup(base)->m_inputLen == 2u,
                    "path > text：setup 取路径那份（product 8 / 输入 0x1180/2）");
        XETHERCAT_CHECK(pass, fail,
                    XEtherCATIoModule_setEsiPath(base, "xethercat_io_module_missing.xml") &&
                    !XEtherCATIoModule_build(base) &&
                    XEtherCATIoModule_errorText(base)[0] != '\0',
                    "路径非空时不回落文本：不存在路径 → build false + err 非空");
        XEtherCATIoModule_setEsiPath(base, "");
        XEtherCATIoModule_setEsiText(base, NULL);
        XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(base),
                    "清空路径与冲突文本后回落内置 ESI 并重建成功");
        /* 超长路径：明确拒绝（cap 260）。 */
        longPath = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                   "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                   "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                   "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                   "xxxxxxxx";
        XETHERCAT_CHECK(pass, fail, !XEtherCATIoModule_setEsiPath(base, longPath) &&
                    XEtherCATIoModule_errorText(base)[0] != '\0',
                    "超长 ESI 路径被拒绝（err 非空）");
    } else {
        XETHERCAT_CHECK(pass, fail, false, "IO 模块路径夹具创建/打开");
    }
    if (file) XFile_deleteLater((XObject*)file);
    if (path) {
        XFile_remove_static(path);
        XClassDelete(path);
    }

    XClassDeinit((XClass*)&io);
    return (*fail == 0);
}

/**
 * @brief 4b-c：bind 在 slaveInfo 可用后把镜像偏移填进块原生地址。
 * @details 2 台从站、主站 start 并发现从站后 bind(1)：块原生 offset 必须等于
 *          slaveInfo(1) 的 outputOffset/inputOffset（多台时非 0）；未 bind 时为 0。
 *          再经 XIoAssembly_mount 把表装进通道组，用 1 号站链路写继电器整字节，
 *          断言字节落在 1 号虚拟从站的输出（不是只比 native 字段）。
 */
static bool xethercatTestIoModuleBind(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAEu, 0x00u, 0x00u, 0x00u, 0xE1u };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE3u }
    };
    XEtherCATPort* vport = XEtherCATPortVirtual_create();
    XEtherCATVirtualNetwork* net = XEtherCATVirtualNetwork_create();
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATZsDioIo* io = XEtherCATZsDioIo_create();
    XEtherCATLink* link = NULL;
    XIoDataGroup* group = NULL;
    const XIoTable* table;
    const XIoBlockSpec* block;
    const XEtherCATBlockAddr* native;
    XEtherCATSlaveInfo info;
    uint64_t c0;
    uint64_t windowT;
    bool sawWindow;
    uint32_t reqId;
    uint32_t waited;
    int i;

    XPrintf("========== 4b-c. IO 模块 bind：镜像偏移与 mount 后写落到 1 号从站 ==========\n");
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                vport && net && slaves[0] && slaves[1] && io,
                "bind 用例：虚拟口/网段/2 从站/模块创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !io) goto cleanup;

    XEtherCATVirtualNetwork_setNodeCount(net, 2u);
    for (i = 0; i < 2; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualSlave_setMac(slaves[i], kMacs[i]);
        XEtherCATVirtualSlave_setDcCapable(slaves[i], false);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
    }
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "bind 用例：主站创建");
    if (!master) goto cleanup;
    /* 本用例只锁偏移/写入，不需要 DC 同步；显式关闭避免虚拟网段时间源干扰。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setDcEnabled(master, false),
                "bind 用例：启动前关闭 DC（只观测镜像偏移）");
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&io->m_base),
                "bind 用例：模块 build");
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATIoModule_bind(&io->m_base, master, 0) &&
                XEtherCATIoModule_errorText(&io->m_base)[0] != '\0',
                "主站未 start（布局未计算）时 bind 失败并写 err（不静默留 0）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_setSlaveSetups(master, XEtherCATIoModule_setup(&io->m_base), 1),
                "bind 用例：模块 setup 写进主站（1 份配置对 2 台生效）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "bind 用例：启动主站");
    /* 「已发现从站、布局未计算」窗口：m_slaveCount 扫描期就非 0，偏移要等第一轮
     * 配置后才算。此时 bind 必须被拒（若只看 slaveInfo 会拿到 0 偏移静默成功）。 */
    sawWindow = false;
    for (windowT = 0u; windowT < 2000u; ++windowT) {
        if (XEtherCATMaster_slaveCount(master) >= 1 &&
            !XEtherCATMaster_layoutReady(master)) {
            sawWindow = true;
            break;
        }
        if (XEtherCATMaster_layoutReady(master)) break;
        xethercatTestPumpMs(1);
    }
    XETHERCAT_CHECK(pass, fail, sawWindow,
                "抓到「已发现从站、布局未计算」窗口（slaveCount>0 且 !layoutReady）");
    if (sawWindow) {
        XETHERCAT_CHECK(pass, fail,
                    !XEtherCATIoModule_bind(&io->m_base, master, 0) &&
                    strstr(XEtherCATIoModule_errorText(&io->m_base), "布局") != NULL,
                    "布局未计算时 bind 被拒 + err 含「布局」（不写 0 偏移）");
    }
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                "bind 用例：2 台从站进入 OP");

    table = XEtherCATIoModule_table(&io->m_base);
    block = XIoTable_block(table, 0u);
    native = block ? (const XEtherCATBlockAddr*)block->m_native : NULL;
    XETHERCAT_CHECK(pass, fail, native && native->m_offset == 0u,
                "未 bind 时输出块镜像偏移为 0");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveInfo(master, 1, &info),
                "读 1 号从站信息");
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_bind(&io->m_base, master, 1),
                "bind(1) 受理（slaveInfo 可用）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATIoModule_slaveIndex(&io->m_base) == 1 &&
                XEtherCATIoModule_master(&io->m_base) == master,
                "bind 记录主站与从站下标");
    block = XIoTable_block(table, 0u);
    native = block ? (const XEtherCATBlockAddr*)block->m_native : NULL;
    XETHERCAT_CHECK(pass, fail,
                native && native->m_offset == (uint32_t)info.m_outputOffset &&
                native->m_offset != 0u,
                "输出块 offset == slaveInfo(1).outputOffset（2 台时非 0）");
    block = XIoTable_block(table, 1u);
    native = block ? (const XEtherCATBlockAddr*)block->m_native : NULL;
    XETHERCAT_CHECK(pass, fail,
                native && native->m_offset == (uint32_t)info.m_inputOffset &&
                native->m_offset != 0u,
                "输入块 offset == slaveInfo(1).inputOffset（2 台时非 0）");

    /* 集成观测：mount 后经链路写 1 号站输出，字节必须落到 slave 1 而不是 slave 0。 */
    link = XEtherCATLink_create(master);
    group = XIoDataGroup_create();
    XETHERCAT_CHECK(pass, fail, link && group, "bind 用例：链路/通道组创建");
    if (link && group) {
        XETHERCAT_CHECK(pass, fail,
                    XIoAssembly_mount(group, &link->m_base, table),
                    "XIoAssembly_mount 装表成功");
        XETHERCAT_CHECK(pass, fail, XIoDataGroup_start(group),
                    "通道组启动");
        c0 = XEtherCATMaster_cycleCount(master);
        xethercatTestPumpMs(30);
        XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleCount(master) > c0,
                    "mount 后主站周期继续前进");
        reqId = XIoDataGroup_writeInt32(group, XETHERCAT_ZSDIO_ROLE_RELAY_MASK, 0x5Au);
        XETHERCAT_CHECK(pass, fail, reqId != 0u, "写继电器整字节 0x5A 受理");
        waited = 0u;
        while (waited < 500u &&
               XEtherCATVirtualSlave_outputs(slaves[1]) != 0x5Au) {
            xethercatTestPumpMs(1);
            ++waited;
        }
        XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_outputs(slaves[1]) == 0x5Au,
                    "写落到 1 号从站输出（镜像偏移真的生效）");
        XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_outputs(slaves[0]) == 0u,
                    "0 号从站输出不受影响（不是写成全镜像首字节）");
        XIoAssembly_unmount(group);
        XClassDelete((XClass*)group);
        group = NULL;
        XClassDelete((XClass*)link);
        link = NULL;
    }

    /* re-build 必须把绑定记录一并清掉：否则 master()/slaveIndex() 仍报已绑定、
     * 块 offset 却是 0（mount 会按 0 偏移读写 0 号从站）。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&io->m_base),
                "bind 后 re-build 成功");
    table = XEtherCATIoModule_table(&io->m_base);
    block = XIoTable_block(table, 0u);
    native = block ? (const XEtherCATBlockAddr*)block->m_native : NULL;
    XETHERCAT_CHECK(pass, fail,
                XEtherCATIoModule_slaveIndex(&io->m_base) == -1 &&
                XEtherCATIoModule_master(&io->m_base) == NULL &&
                native && native->m_offset == 0u,
                "re-build 清绑定记录且块偏移归零（不留下不一致状态）");

    /* stop 不清 slaveCount/layoutReady/offsets：对已停主站 bind 必须被状态闸拒绝，
     * 不能拿上一轮的陈旧偏移静默成功。 */
    XEtherCATMaster_stop(master);
    XETHERCAT_CHECK(pass, fail,
                !XEtherCATIoModule_bind(&io->m_base, master, 1) &&
                XEtherCATIoModule_errorText(&io->m_base)[0] != '\0',
                "主站 stop 后 bind 被拒（不拿上一轮陈旧偏移）");
    XClassDelete(master);
    master = NULL;

cleanup:
    if (group) {
        XIoAssembly_unmount(group);
        XClassDelete((XClass*)group);
    }
    if (link) XClassDelete((XClass*)link);
    if (master) {
        XEtherCATMaster_stop(master);
        XClassDelete(master);
    }
    if (io) XClassDelete((XClass*)io);
    if (slaves[0]) XEtherCATVirtualSlave_delete(slaves[0]);
    if (slaves[1]) XEtherCATVirtualSlave_delete(slaves[1]);
    if (net) XEtherCATVirtualNetwork_delete(net);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 4b-C（订正 8）：ESI 的 DC 声明真的传到主站启动。
 * @details build 后配置 AssignActivate=0x300（4b-a 已断言），这里再用这份配置
 *          启动主站：从站 0x0981 == 0x03（周期单元 + SYNC0），周期仍正常前进。
 *          旧手工配置恒 0（不同步）；本用例锁住「ZsDio 从无 DC 变有 DC」这一
 *          显式行为变更。
 */
static bool xethercatTestIoModuleDc(int* pass, int* fail)
{
    XEtherCATPort* vport = XEtherCATPortVirtual_create();
    XEtherCATVirtualSlave* slave = XEtherCATVirtualSlave_create();
    XEtherCATMaster* master = NULL;
    XEtherCATZsDioIo* io = XEtherCATZsDioIo_create();
    uint64_t c0;

    XPrintf("========== 4b-C. IO 模块的 ESI DC 声明传到主站（SYNC0） ==========\n");
    XETHERCAT_CHECK(pass, fail, vport && slave && io,
                "DC 用例：虚拟口/从站/模块创建");
    if (!vport || !slave || !io) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    XETHERCAT_CHECK(pass, fail, XEtherCATIoModule_build(&io->m_base) &&
                XEtherCATIoModule_setup(&io->m_base)->m_dcAssignActivate == 0x0300u,
                "DC 用例：build 后配置带 AssignActivate 0x300");
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 用例：主站创建");
    if (!master) goto cleanup;
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_setSlaveSetups(master, XEtherCATIoModule_setup(&io->m_base), 1),
                "DC 用例：模块 setup 写进主站");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u) &&
                xethercatTestWaitOperational(master, 3000),
                "DC 用例：进入 OP");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_activate(XEtherCATVirtualSlave_dc(slave)) == 0x03u,
                "从站 0x0981 == 0x03（周期单元 + SYNC0 已激活）");
    c0 = XEtherCATMaster_cycleCount(master);
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master) &&
                XEtherCATMaster_cycleCount(master) > c0,
                "DC 激活后周期仍正常前进");

cleanup:
    if (master) {
        XEtherCATMaster_stop(master);
        XClassDelete(master);
    }
    if (io) XClassDelete((XClass*)io);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}
#endif /* XINDUSTRY_CHANNEL_ON */

/**
 * @brief 多从站：3 台虚拟从站经虚拟网段组成一条线式拓扑。
 * @details 锁定：自增地址按真机语义（线上值 = -position、逐跳 +1、到达值 0
 *          被寻址、应答目的 MAC = 请求源 MAC）、一份配置对多台生效（镜像按
 *          从站顺序连续排布、WKC 逐台累加）、SDO/SII 定向到指定从站、中途
 *          掉线进 Error。既有单从站链路（直接挂虚拟口）不受影响。
 */
static bool xethercatTestMultiSlave(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x12u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x13u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x14u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATFrameBuilder builder;
    XEtherCATSlaveInfo info;
    XEtherCATSdoResult sdo;
    XEtherCATSiiResult sii;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    uint8_t out[6];
    uint8_t in[6];
    uint8_t writeVal[2];
    uint32_t frameLen = 0u;
    uint32_t respLen = 0u;
    uint16_t wkcValue = 0u;
    uint16_t adpValue = 0u;
    uint8_t firstData = 0u;
    uint64_t t;
    bool ok;
    int i;

    XPrintf("========== 7. 多从站虚拟网段（3 台一线） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                vport != NULL && net != NULL &&
                slaves[0] != NULL && slaves[1] != NULL && slaves[2] != NULL,
                "虚拟口/网段/3 台虚拟从站创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) goto cleanup;

    XEtherCATVirtualNetwork_setNodeCount(net, 3u);
    for (i = 0; i < 3; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualSlave_setMac(slaves[i], kMacs[i]);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
    }
    XEtherCATVirtualNetwork_setHopDelayNs(net, 250u);
    XEtherCATVirtualNetwork_setTimeNs(net, 123456789u);
    XETHERCAT_CHECK(pass, fail,
                net->m_hopDelayNs == 250u && XEtherCATVirtualNetwork_timeNs(net) == 123456789u,
                "虚拟时间源接口可存取（本阶段不自动推进）");

    /* ---- 自增地址契约 ------ 只留 1 号位有效，应答源 MAC 可证明是哪一台。 */
    XEtherCATVirtualNetwork_setNode(net, 0u, NULL, NULL);
    XEtherCATVirtualNetwork_setNode(net, 2u, NULL, NULL);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, kSrcMac),
                "自增地址用例帧组装初始化");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_APRD,
                                                  0x31u, 1u, 0x0000u, NULL, 4u, NULL),
                "追加 APRD（ADP=1）");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameBuilder_finish(&builder, &frameLen),
                "自增地址用例帧收尾");
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    XETHERCAT_CHECK(pass, fail, respLen == frameLen, "ADP=1 网段应答长度一致");
    ok = xethercatTestFirstReply(resp, respLen, &wkcValue, &firstData, NULL);
    XETHERCAT_CHECK(pass, fail, ok && wkcValue == 0u,
                "位置 1 从站对 ADP=1 的 APRD 不应答（WKC=0）");

    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, kSrcMac),
                "自增地址用例帧重组装");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_APRD,
                                                  0x32u, 0xFFFFu, 0x0000u, NULL, 4u, NULL),
                "追加 APRD（ADP=0xFFFF）");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameBuilder_finish(&builder, &frameLen),
                "自增地址用例帧收尾（0xFFFF）");
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    XETHERCAT_CHECK(pass, fail, respLen == frameLen, "ADP=0xFFFF 网段应答长度一致");
    ok = xethercatTestFirstReply(resp, respLen, &wkcValue, &firstData, NULL);
    XETHERCAT_CHECK(pass, fail, ok && wkcValue == 1u && firstData == 0x08u,
                "位置 1 从站对 ADP=0xFFFF 应答并读回类型 0x08");
    /* 只留 1 号位有效时 [0..5] 本来就是请求源，这条单独看恒真；
     * 真正有判别力的是下面三台全有效的链路用例。 */
    XETHERCAT_CHECK(pass, fail,
                respLen == frameLen && memcmp(resp, kSrcMac, 6u) == 0,
                "应答目的 MAC == 请求源 MAC");
    XETHERCAT_CHECK(pass, fail,
                respLen == frameLen && memcmp(resp + 6u, kMacs[1], 6u) == 0,
                "应答源 MAC == 最后一个有效节点（1 号位）的 MAC");
    XEtherCATVirtualNetwork_setNode(net, 0u, XEtherCATVirtualSlave_exchange, slaves[0]);
    XEtherCATVirtualNetwork_setNode(net, 2u, XEtherCATVirtualSlave_exchange, slaves[2]);

    /* 三台都有效时的回环 MAC：中间节点会把上一台的 MAC 带进缓冲，网段必须
     * 保证最终目的 MAC 仍是请求源 MAC、源 MAC 是最后一台的 MAC。 */
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, kSrcMac),
                "三台链路 MAC 用例帧组装初始化");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATFrameBuilder_addDatagram(&builder, (uint8_t)XEtherCATCommand_APRD,
                                                  0x33u, 0u, 0x0000u, NULL, 4u, NULL),
                "追加 APRD（ADP=0，0 号位被寻址）");
    XETHERCAT_CHECK(pass, fail, XEtherCATFrameBuilder_finish(&builder, &frameLen),
                "三台链路 MAC 用例帧收尾");
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp, sizeof(resp));
    XETHERCAT_CHECK(pass, fail, respLen == frameLen, "三台链路 MAC 用例应答长度一致");
    XETHERCAT_CHECK(pass, fail,
                respLen == frameLen && memcmp(resp, kSrcMac, 6u) == 0,
                "三台链路应答目的 MAC == 请求源 MAC");
    XETHERCAT_CHECK(pass, fail,
                respLen == frameLen && memcmp(resp + 6u, kMacs[2], 6u) == 0,
                "三台链路应答源 MAC == 最后一个节点（2 号位）的 MAC");
    ok = xethercatTestFirstReply(resp, frameLen, &wkcValue, &firstData, NULL);
    XETHERCAT_CHECK(pass, fail, ok && wkcValue == 1u && firstData == 0x08u,
                "三台链路只有 0 号位应答（WKC=1）");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualNetwork_timeNs(net) == 123456789u,
                "多次 exchange 后虚拟时间源不变（本阶段不自动推进）");

    /* ---- 纯写 WKC（ETG 口径）：APWR/FPWR/BWR 写成功每台 +1，不是 +2。 ---- */
    writeVal[0] = 0x34u; writeVal[1] = 0x12u;
    XETHERCAT_CHECK(pass, fail,
                xethercatTestNetDatagram(net, kSrcMac, (uint8_t)XEtherCATCommand_APWR,
                                         0u, 0x0012u, writeVal, 2u, &wkcValue, NULL, NULL) &&
                wkcValue == 1u,
                "命中 1 台的 APWR 纯写 WKC=1（不是 2）");
    XETHERCAT_CHECK(pass, fail,
                slaves[0]->m_alias == 0x1234u && slaves[1]->m_alias == 0u &&
                slaves[2]->m_alias == 0u,
                "APWR 只写到 0 号位（别台别名不变）");
    writeVal[0] = 0x78u; writeVal[1] = 0x56u;
    XETHERCAT_CHECK(pass, fail,
                xethercatTestNetDatagram(net, kSrcMac, (uint8_t)XEtherCATCommand_BWR,
                                         0u, 0x0012u, writeVal, 2u, &wkcValue, NULL,
                                         &adpValue) &&
                wkcValue == 3u && adpValue == 3u,
                "3 台 BWR 纯写 WKC=3、回环 ADP=3（逐台 +1，不是 6）");
    XETHERCAT_CHECK(pass, fail,
                slaves[0]->m_alias == 0x5678u && slaves[1]->m_alias == 0x5678u &&
                slaves[2]->m_alias == 0x5678u,
                "BWR 写到全部 3 台");

    /* ---- 主站：一份 ZS-DIO 配置对 3 台从站生效。 ---- */
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "多从站主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "一份从站配置（count=1）设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u), "多从站主站启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                "3 台从站 3 秒内全部进入 OP");

    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveCount(master) == 3,
                "发现 3 台从站");
    ok = true;
    for (i = 0; i < 3; ++i) {
        ok = ok && XEtherCATMaster_slaveInfo(master, i, &info) &&
             info.m_position == (uint16_t)i &&
             info.m_stationAddress == (uint16_t)(i + 1) &&
             info.m_operational == 1u;
    }
    XETHERCAT_CHECK(pass, fail, ok, "3 台站地址依次 1/2/3 且全部进入 OP");
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleCount(master) > 0u,
                "多从站周期计数前进");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_lastWkc(master) == 9u,
                "3 台 LRW WKC=9（逐台累加）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_outputBytes(master) == 6u &&
                XEtherCATMaster_inputBytes(master) == 6u,
                "输出/输入镜像总字节各 6");
    ok = true;
    for (i = 0; i < 3; ++i) {
        ok = ok && XEtherCATMaster_slaveInfo(master, i, &info) &&
             info.m_outputOffset == (uint16_t)(2 * i) &&
             info.m_inputOffset == (uint16_t)(2 * i);
    }
    XETHERCAT_CHECK(pass, fail, ok, "镜像偏移按从站顺序 2*i 连续排布");

    /* 站地址已分配为 1/2/3：FPWR 命中 1 台的纯写 WKC 同样应为 1。 */
    writeVal[0] = 0xAAu; writeVal[1] = 0x55u;
    XETHERCAT_CHECK(pass, fail,
                xethercatTestNetDatagram(net, kSrcMac, (uint8_t)XEtherCATCommand_FPWR,
                                         1u, 0x0012u, writeVal, 2u, &wkcValue, NULL, NULL) &&
                wkcValue == 1u,
                "命中 1 台的 FPWR 纯写 WKC=1（不是 2）");
    XETHERCAT_CHECK(pass, fail,
                slaves[0]->m_alias == 0x55AAu && slaves[1]->m_alias == 0x5678u &&
                slaves[2]->m_alias == 0x5678u,
                "FPWR 只写到站地址 1（别台别名不变）");

    /* LWR（纯逻辑写）命中 0 号位输出 FMMU（逻辑地址 0 起）→ WKC 也应为 1。 */
    writeVal[0] = 0x5Au; writeVal[1] = 0x00u;
    XETHERCAT_CHECK(pass, fail,
                xethercatTestNetDatagram(net, kSrcMac, (uint8_t)XEtherCATCommand_LWR,
                                         0u, 0u, writeVal, 2u, &wkcValue, NULL, NULL) &&
                wkcValue == 1u,
                "命中 1 台的 LWR 纯写 WKC=1（不是 2）");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_outputs(slaves[0]) == 0x5Au,
                "LWR 逻辑写落到 0 号位继电器输出");

    out[0] = 0x01u; out[1] = 0x00u;
    out[2] = 0x02u; out[3] = 0x00u;
    out[4] = 0x04u; out[5] = 0x00u;
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_writeOutputs(master, 0u, out, 6u),
                "写 6 字节输出镜像");
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATVirtualSlave_outputs(slaves[0]) == 0x01u &&
                XEtherCATVirtualSlave_outputs(slaves[1]) == 0x02u &&
                XEtherCATVirtualSlave_outputs(slaves[2]) == 0x04u,
                "三台从站输出依次 0x01/0x02/0x04");

    XEtherCATVirtualSlave_setInputs(slaves[0], 0x11u);
    XEtherCATVirtualSlave_setInputs(slaves[1], 0x22u);
    XEtherCATVirtualSlave_setInputs(slaves[2], 0x33u);
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_readInputs(master, 0u, in, 6u) == 6u &&
                in[0] == 0x11u && in[1] == 0x00u &&
                in[2] == 0x22u && in[3] == 0x00u &&
                in[4] == 0x33u && in[5] == 0x00u,
                "输入镜像按从站顺序 0x11/0x22/0x33");

    /* ---- 定向 SDO：第 3 台的序列号先改成可区分值，再改一次证明打到 2 号位。 ---- */
    XEtherCATVirtualSlave_setIdentity(slaves[2], 0x00000B95u, 0x00000008u,
                                      0x00000001u, 0x0BADF00Du);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_sdoReadSlave(master, 2, 41u, 0x1018u, 4u, 200u),
                "定向 SDO 读第 3 台入队（slaveIndex=2）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 41u, &sdo, 1000),
                "定向 SDO 读 1 秒内完成");
    XETHERCAT_CHECK(pass, fail,
                sdo.m_status == 0 && sdo.m_slaveIndex == 2u && sdo.m_len == 4u &&
                XEtherCAT_readU32(sdo.m_data) == 0x0BADF00Du,
                "SDO 结果是 2 号从站的序列号 0x0BADF00D（不是 0 号）");
    XEtherCATVirtualSlave_setIdentity(slaves[2], 0x00000B95u, 0x00000008u,
                                      0x00000001u, 0xAABBCCDDu);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_sdoReadSlave(master, 2, 51u, 0x1018u, 4u, 200u),
                "改序列号后定向 SDO 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 51u, &sdo, 1000),
                "改序列号后定向 SDO 完成");
    XETHERCAT_CHECK(pass, fail,
                sdo.m_status == 0 && sdo.m_slaveIndex == 2u &&
                XEtherCAT_readU32(sdo.m_data) == 0xAABBCCDDu,
                "定向 SDO 读到新序列号 0xAABBCCDD");

    /* ---- 定向 SII：第 2 台的厂商 ID 先改成可区分值，再改一次证明打到 1 号位。 ---- */
    XEtherCATVirtualSlave_setIdentity(slaves[1], 0x00001357u, 0x00000008u,
                                      0x00000001u, 0x12345678u);
    XETHERCAT_CHECK(pass, fail,
                xethercatTestSiiReadRetry(master, 1, 42u, 0x0008u, 2u, 500u, 40),
                "定向 SII 读第 2 台受理（slaveIndex=1）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSii(master, 42u, &sii, 1000),
                "定向 SII 读 1 秒内完成");
    XETHERCAT_CHECK(pass, fail,
                sii.m_status == 0 && sii.m_slaveIndex == 1u && sii.m_wordsDone == 2u &&
                sii.m_words[0] == 0x1357u && sii.m_words[1] == 0x0000u,
                "SII 结果是 1 号从站的厂商 ID 0x1357（不是 0 号）");
    XEtherCATVirtualSlave_setIdentity(slaves[1], 0x00002468u, 0x00000008u,
                                      0x00000001u, 0x12345678u);
    XETHERCAT_CHECK(pass, fail,
                xethercatTestSiiReadRetry(master, 1, 52u, 0x0008u, 2u, 500u, 40),
                "改厂商 ID 后定向 SII 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSii(master, 52u, &sii, 1000),
                "改厂商 ID 后定向 SII 完成");
    XETHERCAT_CHECK(pass, fail,
                sii.m_status == 0 && sii.m_slaveIndex == 1u && sii.m_words[0] == 0x2468u,
                "定向 SII 读到新厂商 ID 0x2468");

    /* ---- 中途掉线：1 号位变成空槽位 → 周期 WKC 少 3 → 连续 3 拍进 Error。 ---- */
    XEtherCATVirtualNetwork_setNode(net, 1u, NULL, NULL);
    t = 0u;
    while (t < 1000u && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++t;
    }
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                "1 号节点掉线后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_WorkingCounter,
                "掉线错误码 = WorkingCounter");

    XEtherCATMaster_stop(master);

cleanup:
    if (master) XClassDelete(master);
    for (i = 0; i < 3; ++i) {
        if (slaves[i]) XEtherCATVirtualSlave_delete(slaves[i]);
    }
    if (net) XEtherCATVirtualNetwork_delete(net);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 多从站配置：按身份选配后多台可共用一份配置；无匹配身份仍 fail-closed。
 * @details 取代旧的「配置条数少于从站数就报错」闸：2 份配置 + 3 台从站（身份
 *          A/B/A）全部按身份选配并进 OP；站地址冲突的闸保留；身份 A/C/A
 *          时 1 号位没有匹配的 ESI 配置 → Error 文本带「从站 1」。
 */
static bool xethercatTestMultiSlaveGuards(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setups[2];
    XEtherCATSlaveSetup chosen;
    XEtherCATSlaveInfo info;
    uint64_t t;
    int i;
    bool ok;
    const char* text;

    XPrintf("========== 7b. 多从站配置（按身份选配 / 站地址冲突 / 无匹配） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                vport != NULL && net != NULL &&
                slaves[0] != NULL && slaves[1] != NULL && slaves[2] != NULL,
                "配置用例：虚拟口/网段/3 台虚拟从站创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) goto cleanup;
    XEtherCATVirtualNetwork_setNodeCount(net, 3u);
    for (i = 0; i < 3; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
    }
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "配置用例：主站创建");
    if (!master) goto cleanup;

    /* A. 2 份配置 + 3 台从站（身份 A/B/A）：不再按条数报错，按身份选配后共用。 */
    xethercatTestZsDioSetup(&setups[0]);
    xethercatTestZsDioSetup(&setups[1]);
    setups[1].m_productCode = 0x00000077u;
    XEtherCATVirtualSlave_setIdentity(slaves[1], 0x00000B95u, 0x00000077u,
                                      0x00000001u, 0x12345678u);
    memset(&chosen, 0, sizeof(chosen));
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, setups, 2),
                "配置用例：2 份配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "配置用例（身份 A/B/A）启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "2 份配置 + 3 台从站（身份 A/B/A）全部进入 OP（不再要求配置条数足够）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveCount(master) == 3,
                "配置用例：发现 3 台从站");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveSetup(master, 1, &chosen) &&
                chosen.m_productCode == 0x00000077u,
                "slaveSetup(1) 按身份选中 ProductCode 0x77 的第 2 份配置");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_outputBytes(master) == 6u &&
                XEtherCATMaster_inputBytes(master) == 6u,
                "布局 = 3 × 单台输出/输入字节（2/2 → 6/6）");
    ok = true;
    for (i = 0; i < 3; ++i) {
        ok = ok && XEtherCATMaster_slaveInfo(master, i, &info) &&
             info.m_stationAddress == (uint16_t)(i + 1) && info.m_operational == 1u;
    }
    XETHERCAT_CHECK(pass, fail, ok, "3 台站地址依次 1/2/3 且全部进入 OP");
    XEtherCATMaster_stop(master);

    /* B. 单份配置 + 固定站地址：3 台会解析出同一个地址 -> 拒绝。 */
    xethercatTestZsDioSetup(&setups[0]);
    setups[0].m_stationAddress = (uint16_t)7u;
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setups[0], 1),
                "配置用例：单份固定站地址配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "配置用例（同址）启动");
    t = 0u;
    while (t < 2000u && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++t;
    }
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                "单份配置固定站地址用于 3 台时进入 Error（站地址冲突）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "站地址冲突错误码 = Config");
    XEtherCATMaster_stop(master);

    /* C. 身份 A/C/A：1 号位没有匹配的 ESI 配置 -> fail-closed，文本带从站 1。
     *    重新构造两份干净配置（B 段往 setups[0] 里塞过固定站地址 7）。 */
    xethercatTestZsDioSetup(&setups[0]);
    xethercatTestZsDioSetup(&setups[1]);
    setups[1].m_productCode = 0x00000077u;
    XEtherCATVirtualSlave_setIdentity(slaves[1], 0x00000B95u, 0x00000099u,
                                      0x00000001u, 0x12345678u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, setups, 2),
                "无匹配用例：2 份配置重新设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "无匹配用例（身份 A/C/A）启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "身份 0x99 无匹配配置 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "无匹配配置错误码 = Config");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                strstr(text, "ESI 配置") != NULL && strstr(text, "从站 1") != NULL,
                "无匹配配置文本含「ESI 配置」与「从站 1」");
    XEtherCATMaster_stop(master);

cleanup:
    if (master) XClassDelete(master);
    for (i = 0; i < 3; ++i) {
        if (slaves[i]) XEtherCATVirtualSlave_delete(slaves[i]);
    }
    if (net) XEtherCATVirtualNetwork_delete(net);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 等主站进入 Error（带超时 pump）。 */
static bool xethercatTestWaitError(XEtherCATMaster* master, int timeoutMs)
{
    int waited = 0;
    while (waited < timeoutMs) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_state(master) == XEtherCATMasterState_Error) return true;
    }
    return false;
}

/**
 * @brief 直接经虚拟从站的 exchange 发一帧单数据报（不经过主站与虚拟口）。
 * @details 用于测试钩子：手工写 0x0500/0x0502 再读状态，验证 PDI 持有时 NACK。
 * @return 收到应答且解析成功 true；wkcOut/dataOut 可空。
 */
static bool xethercatTestSlaveDirect(XEtherCATVirtualSlave* slave, uint8_t command,
                                     uint16_t adp, uint16_t ado, const uint8_t* data,
                                     uint16_t dataLen, uint16_t* wkcOut,
                                     uint8_t* dataOut, uint16_t dataOutCap)
{
    XEtherCATFrameBuilder builder;
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint8_t src[6] = { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x31u };
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    uint32_t frameLen = 0u;
    uint32_t respLen;
    uint16_t n;

    if (!slave) return false;
    if (!XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame), NULL, src))
        return false;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, command, 0x66u, adp, ado,
                                           data, dataLen, NULL))
        return false;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return false;
    respLen = XEtherCATVirtualSlave_exchange(slave, frame, frameLen, resp, sizeof(resp));
    if (respLen != frameLen) return false;
    if (!XEtherCATFrameParser_init(&parser, resp, respLen)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (wkcOut) *wkcOut = dg.m_wkc;
    if (dataOut && dataOutCap > 0u) {
        n = dg.m_dataLen < dataOutCap ? dg.m_dataLen : dataOutCap;
        if (n > 0u) memcpy(dataOut, dg.m_data, n);
    }
    return true;
}

/**
 * @brief 启动期身份校验 fail-closed：SII 读回的身份与配置里的非 0 项不符。
 */
static bool xethercatTestIdentityMismatch(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;

    XPrintf("========== 8. 启动期身份校验（身份不符） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "身份不符用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATVirtualSlave_setIdentity(slave, 0x00000B95u, 0x00000077u, 0x00000001u, 0u);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "身份不符用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "身份不符用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "身份不符用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "身份不符 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "身份不符错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "身份") != NULL &&
                strstr(XEtherCATMaster_lastErrorText(master), "从站 0") != NULL,
                "身份不符文本含「身份」与「从站 0」");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 启动期 SII 读取失败（NACK 用尽）必须 fail-closed 为 Config。
 */
static bool xethercatTestSiiReadFailure(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;

    XPrintf("========== 8b. 启动期 SII 读取失败 ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "SII 失败用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATVirtualSlave_setEepromNackLeft(slave, 1000u);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SII 失败用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "SII 失败用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "SII 失败用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "SII NACK 耗尽后 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "SII 读取失败错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "SII") != NULL,
                "SII 读取失败文本含「SII」");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 从站拒绝进 PREOP：AL 错误文本必须带从站号、AL Status 与状态码。
 */
static bool xethercatTestAlErrorText(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    const char* text;

    XPrintf("========== 8c. AL 错误文本（从站号/状态/状态码） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "AL 错误用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATVirtualSlave_setRejectState(slave, XEtherCATState_PreOp);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "AL 错误用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "AL 错误用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "AL 错误用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "拒绝进 PREOP 后 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_StateChange,
                "AL 错误错误码 = StateChange");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                strstr(text, "从站 0") != NULL && strstr(text, "AL Status") != NULL &&
                strstr(text, "状态码") != NULL,
                "AL 错误文本含「从站 0」/「AL Status」/「状态码」");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_alStatusCode == 0x001Du,
                "slaveInfo 记录 AL 状态码 0x001D");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 多份配置按 SII 身份选配：命中第一条 ProductCode 吻合的；都不吻合 fail-closed。
 */
static bool xethercatTestSetupSelection(int* pass, int* fail)
{
    XEtherCATEsiDevice devs[2];
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup chosen;
    XEtherCATSlaveInfo info;
    char err[128];
    int count;

    XPrintf("========== 8d. 按身份选配（两份 ESI 配置） ==========\n");
    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadText(s_zsDioEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail, count == 1, "选配用例：ESI 解析到 1 台 Device");
    if (count != 1) return false;
    devs[1] = devs[0];
    devs[1].m_setup.m_productCode = 0x00000077u;
    /* 让第 2 份配置的布局也与第 1 份不同：选中后过程数据长度应为 4/2。
     * 若后续阶段仍按预置下标取配置，下面的布局断言会红。 */
    devs[1].m_setup.m_outputLen = 4u;
    XStrncpy(devs[1].m_name, "ZS-DIO-R-5A-8-ETHERCAT-77",
             sizeof(devs[1].m_name));

    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "选配用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "选配用例：主站创建");
    if (!master) goto cleanup;
    XETHERCAT_CHECK(pass, fail, XEtherCATEsi_applyToMaster(master, devs, 2),
                "选配用例：两份配置设置");

    /* A. 身份 ProductCode=0x77 → 选中第 2 条。 */
    XEtherCATVirtualSlave_setIdentity(slave, 0x00000B95u, 0x00000077u,
                                      0x00000001u, 0x12345678u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "身份 0x77 启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                "身份 0x77 命中第 2 条配置并进入 OP");
    memset(&chosen, 0, sizeof(chosen));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveSetup(master, 0, &chosen) &&
                chosen.m_productCode == 0x00000077u,
                "slaveSetup(0) = 身份命中的第 2 条（ProductCode 0x77）");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_setupIndex == 1u,
                "slaveInfo(0).m_setupIndex = 1（选中第 2 条）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_outputBytes(master) == 4u &&
                XEtherCATMaster_inputBytes(master) == 2u &&
                info.m_outputBytes == 4u && info.m_inputBytes == 2u,
                "布局与过程数据长度取自选中的第 2 条配置（4/2，不是第 1 条的 2/2）");
    XEtherCATMaster_stop(master);

    /* B. 身份 ProductCode=0x99 → 两份都不吻合 → Error。 */
    XEtherCATVirtualSlave_setIdentity(slave, 0x00000B95u, 0x00000099u,
                                      0x00000001u, 0x12345678u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "身份 0x99 启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "身份 0x99 无匹配配置 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "无匹配配置错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "ESI 配置") != NULL,
                "无匹配配置文本含「ESI 配置」");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 两轮配置顺序：2 台从站共享序号轨迹，锁死「第一轮全部 PREOP→第二轮→
 *        全部 SAFEOP→预发过程数据→OP 轮」的先后关系。
 * @details 旧「逐台一口气配到 OP」流程下第 2/3 条断言会红。requireFirstFrame
 *          钩子打开后能进 OP，证明 OP 轮前确实发过一拍落在各台 FMMU 范围的 LRW。
 */
static bool xethercatTestTwoRoundTrace(int* pass, int* fail)
{
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x22u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x23u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    uint32_t seq = 0u;
    uint32_t s0Pre;
    uint32_t s0Sdo;
    uint32_t s0Sm2;
    uint32_t s0Safe;
    uint32_t s0Op;
    uint32_t s1Pre;
    uint32_t s1Sdo;
    uint32_t s1Sm2;
    uint32_t s1Safe;
    int i;

    XPrintf("========== 8e. 两轮配置顺序（2 台从站共享序号） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                vport != NULL && net != NULL && slaves[0] != NULL && slaves[1] != NULL,
                "两轮用例：虚拟口/网段/2 台虚拟从站创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) goto cleanup;
    XEtherCATVirtualNetwork_setNodeCount(net, 2u);
    for (i = 0; i < 2; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualSlave_setMac(slaves[i], kMacs[i]);
        XEtherCATVirtualSlave_setSeq(slaves[i], &seq);
        XEtherCATVirtualSlave_setRequireFirstFrame(slaves[i], true);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
    }
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "两轮用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "两轮用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "两轮用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "2 台从站 5 秒内进入 OP（预发过程数据满足 requireFirstFrame）");

    s0Pre = XEtherCATVirtualSlave_traceSeq(slaves[0], XETHERCAT_VT_AL_PREOP);
    s0Sdo = XEtherCATVirtualSlave_traceSeq(slaves[0], XETHERCAT_VT_SDO_FIRST);
    s0Sm2 = XEtherCATVirtualSlave_traceSeq(slaves[0], XETHERCAT_VT_SM2);
    s0Safe = XEtherCATVirtualSlave_traceSeq(slaves[0], XETHERCAT_VT_AL_SAFEOP);
    s0Op = XEtherCATVirtualSlave_traceSeq(slaves[0], XETHERCAT_VT_AL_OP);
    s1Pre = XEtherCATVirtualSlave_traceSeq(slaves[1], XETHERCAT_VT_AL_PREOP);
    s1Sdo = XEtherCATVirtualSlave_traceSeq(slaves[1], XETHERCAT_VT_SDO_FIRST);
    s1Sm2 = XEtherCATVirtualSlave_traceSeq(slaves[1], XETHERCAT_VT_SM2);
    s1Safe = XEtherCATVirtualSlave_traceSeq(slaves[1], XETHERCAT_VT_AL_SAFEOP);
    XETHERCAT_CHECK(pass, fail,
                s0Pre != UINT32_MAX && s0Sm2 != UINT32_MAX && s0Pre < s0Sm2,
                "从站0：AL_PREOP 先于本台 SM2（第一轮先到 PREOP）");
    XETHERCAT_CHECK(pass, fail,
                s0Pre != UINT32_MAX && s0Sdo != UINT32_MAX && s0Sm2 != UINT32_MAX &&
                s0Pre < s0Sdo && s0Sdo < s0Sm2,
                "从站0：AL_PREOP < 第一个 SDO 请求 < SM2（PREOP 后、第二轮前核对 PDO）");
    XETHERCAT_CHECK(pass, fail,
                s1Pre != UINT32_MAX && s0Sm2 != UINT32_MAX && s1Pre < s0Sm2,
                "从站1：AL_PREOP 先于从站0 的 SM2（第一轮先覆盖全部从站）");
    XETHERCAT_CHECK(pass, fail,
                s1Sdo != UINT32_MAX && s1Pre != UINT32_MAX && s1Pre < s1Sdo,
                "从站1：本台 AL_PREOP 先于本台第一个 SDO 请求");
    XETHERCAT_CHECK(pass, fail,
                s0Safe != UINT32_MAX && s1Sm2 != UINT32_MAX && s0Safe < s1Sm2,
                "从站0：AL_SAFEOP 先于从站1 的 SM2（第二轮逐台到 SAFEOP）");
    XETHERCAT_CHECK(pass, fail,
                s1Safe != UINT32_MAX && s0Op != UINT32_MAX && s1Safe < s0Op,
                "从站1：AL_SAFEOP 先于从站0 的 AL_OP（全部 SAFEOP 后才 OP 轮）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATVirtualSlave_traceCount(slaves[0]) == 10u &&
                XEtherCATVirtualSlave_traceCount(slaves[1]) == 10u &&
                !XEtherCATVirtualSlave_traceOverflowed(slaves[0]) &&
                !XEtherCATVirtualSlave_traceOverflowed(slaves[1]),
                "两台轨迹各 10 条事件（9 条配置 + 1 条首个 SDO）且未溢出");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATVirtualSlave_traceSeq(slaves[0], (XEtherCATVirtualTraceKind)0) ==
                UINT32_MAX,
                "未记录的事件返回 UINT32_MAX 哨兵（不是 0）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_outputBytes(master) == 4u &&
                XEtherCATMaster_inputBytes(master) == 4u,
                "进 OP 后布局 4/4（2 台各 2 字节）");
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_lastWkc(master) == 6u,
                "2 台 LRW WKC=6");

cleanup:
    if (master) XClassDelete(master);
    for (i = 0; i < 2; ++i) {
        if (slaves[i]) XEtherCATVirtualSlave_delete(slaves[i]);
    }
    if (net) XEtherCATVirtualNetwork_delete(net);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 启动期 PDO 核对：读回 0x1C00/0x1C12/0x1C13/映射并与配置比对。
 * @details 覆盖：
 *          A. 手工 Zs-DIO 配置 + B. ESI 配置各启动一次：核对通过，slavePdo 与
 *             slaveInfo 的位数/PDO 索引/核对级别正确（配置态 SDO 不计统计、不覆盖
 *             公开结果）；
 *          C. 位长 8→9（输出 17 位）→ Error_Config 文本含「PDO 长度」；
 *          D. 位长不变但映射对象变了 → 文本含「PDO 映射」；
 *          E. 分配到不存在的 PDO → 读 0x1A01:0 被中止 → 文本含「PDO 核对失败」；
 *          F. 0x1C13 一律回 abort → 文本含「PDO 核对失败」与「从站 0」；
 *          G. 输出 12 位对 SM 2 字节 → 通过且 m_rxPdoBits == 12（订正 1 的 ≤ 规则）；
 *          H. 0x1C00:0 读回 8 → 按 4 封顶（只读 :3/:4）；
 *          I. nSM=3 → 不读 0x1C00:4（无 SM3 的合法从站不因越界子索引被中止）；
 *          J. nSM=2：声明条目但读回 0 个 PDO → 「PDO 映射」拒绝；0/0 位配置照样进 OP；
 *          K. SM2/SM3 类型 0 → 按 SOEM 规避成 3/4 后仍能核对 16/16；
 *          L. m_hasMailbox=0 → 跳过核对（从站映射故意不符也不报错）；
 *          M. 分配个数 5 / 映射条目 17 → fail-closed（不静默截断后放行）；
 *          N. 多 RxPdo/TxPdo 的 ESI → 不声明条目、只核位数（订正 2）；
 *          O. 核对途中停止：公开 SDO 结果被恢复（删掉静默收口块即红）。
 */
static bool xethercatTestPdoVerify(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    XEtherCATPdoInfo pdo;
    XEtherCATEsiDevice devs[2];
    XEtherCATSdoResult last;
    char err[128];
    uint32_t seq = 0u;
    int waited;
    int count;
    bool ok;

    XPrintf("========== 8i. 启动期 PDO 核对（读回分配/映射并与配置比对） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "PDO 核对用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "PDO 核对用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);

    /* A. 手工 Zs-DIO 配置：0x1C12→0x1A00、0x1C13→0x1600，各 16 位、2 条目。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "PDO 核对用例：手工配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "PDO 核对用例（手工配置）启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "手工配置 + PDO 核对通过后进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    ok = XEtherCATMaster_slavePdo(master, 0, &pdo);
    XETHERCAT_CHECK(pass, fail,
                ok && pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 16u &&
                pdo.m_rxPdoCount == 1u && pdo.m_txPdoCount == 1u &&
                pdo.m_rxPdoIndices[0] == 0x1A00u && pdo.m_txPdoIndices[0] == 0x1600u,
                "slavePdo(0)：Rx=16 位/1 个/0x1A00，Tx=16 位/1 个/0x1600");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_rxPdoBits == 16u && info.m_txPdoBits == 16u &&
                info.m_pdoVerified == 1u,
                "slaveInfo(0)：位数 16/16、m_pdoVerified=1（条目已核对）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_stats(master)->m_sdoOk == 0u &&
                XEtherCATMaster_stats(master)->m_sdoFail == 0u,
                "PDO 核对的配置态 SDO 不计入公开 SDO 统计（Ok/Fail 仍为 0）");
    {
        XEtherCATSdoResult last;
        memset(&last, 0, sizeof(last));
        XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_lastSdoResult(master, &last),
                    "PDO 核对的配置态 SDO 不覆盖公开 SDO 结果（lastSdoResult=false）");
    }
    XEtherCATMaster_stop(master);

    /* B. ESI 配置：PDO 声明来自 ESI 的 RxPdo/TxPdo，结果同样通过。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATEsi_applyToMaster(master, &g_esiDevice, 1),
                "PDO 核对用例：ESI 配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "PDO 核对用例（ESI 配置）启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "ESI 配置 + PDO 核对通过后进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 16u &&
                pdo.m_rxPdoCount == 1u && pdo.m_rxPdoIndices[0] == 0x1A00u &&
                pdo.m_txPdoIndices[0] == 0x1600u &&
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_pdoVerified == 1u,
                "ESI 配置：slavePdo(0) 位数/PDO 索引与 ESI 一致且条目已核对");
    XEtherCATMaster_stop(master);

    /* C. 位数不符：0x1A00:1 位长 8→9（映射值 0x70000109；输出 17 位
     *    →（17+7)/8 = 3 字节 > 2）。 */
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70000109u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "PDO 长度不符用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "PDO 长度不符用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "输出 17 位（3 字节 > SM 2 字节）时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "PDO 长度不符错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 长度") != NULL,
                "PDO 长度不符文本含「PDO 长度」");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70000108u);

    /* D. 位数相同但映射对象不同：0x70010108（16 位，条目值变了）。 */
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70010108u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "PDO 映射不符用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "PDO 映射不符用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "输出位数相同但映射对象不同时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "PDO 映射不符错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 映射") != NULL,
                "PDO 映射不符文本含「PDO 映射」");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70000108u);

    /* E. 分配到不存在的 PDO：0x1C12:1 = 0x1A01 → 读 0x1A01:0 被中止。 */
    XEtherCATVirtualSlave_setPdoAssign(slave, 0x1C12u, 1u, 0x1A01u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "PDO 分配失效用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "PDO 分配失效用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "分配到不存在的 PDO 时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "PDO 分配失效错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 核对失败") != NULL,
                "PDO 分配失效文本含「PDO 核对失败」");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setPdoAssign(slave, 0x1C12u, 1u, 0x1A00u);

    /* F. 0x1C13 一律回 abort（0x06020000）→ 文本带从站号。 */
    XEtherCATVirtualSlave_setSdoAbortIndex(slave, 0x1C13u, 0x06020000u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "SDO 中止用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "SDO 中止用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "读 0x1C13 被中止时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "SDO 中止错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 核对失败") != NULL &&
                strstr(XEtherCATMaster_lastErrorText(master), "从站 0") != NULL,
                "SDO 中止文本含「PDO 核对失败」与「从站 0」");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setSdoAbortIndex(slave, 0x1C13u, 0u);

    /* G. 订正 1：输出 12 位对 SM 2 字节 → 通过（(12+7)/8 = 2 ≤ 2），只核位数。 */
    setup.m_rxPdoEntryCount = 0u;
    setup.m_txPdoEntryCount = 0u;
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x7000010Cu);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 2u, 0x70000200u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "12 位映射用例：配置设置（不声明条目）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "12 位映射用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "输出 12 位（2 字节 ≤ SM 2 字节）核对通过并进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) && pdo.m_rxPdoBits == 12u &&
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_rxPdoBits == 12u && info.m_pdoVerified == 2u,
                "输出 12 位写进结果、m_pdoVerified=2（仅位数核对）");
    XEtherCATMaster_stop(master);

    /* H. 0x1C00:0 读回 8 → 按 4 封顶：只读 :3/:4，不去读不存在的 :5..:8。 */
    xethercatTestZsDioSetup(&setup);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70000108u);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 2u, 0x70000208u);
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 8u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "nSM 封顶用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "nSM 封顶用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "nSM=8 按 4 封顶（不读越界类型）仍进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 16u,
                "nSM=8 封顶后仍按 :3/:4 核对出 16/16 位");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 4u);

    /* I. nSM=3（只有 SM2 输出，没有 SM3）：不读 0x1C00:4，输入方向按无 PDO 跳过。 */
    xethercatTestZsDioSetup(&setup);
    setup.m_inputLen = 0u;
    setup.m_inputStart = 0u;
    setup.m_txPdoIndex = 0u;
    setup.m_txPdoEntryCount = 0u;
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 3u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "nSM=3 用例：配置设置（无输入方向）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "nSM=3 用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "nSM=3 不读 0x1C00:4，合法从站进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 0u &&
                pdo.m_txPdoCount == 0u &&
                XEtherCATMaster_slaveInfo(master, 0, &info) && info.m_pdoVerified == 1u,
                "nSM=3：输出 16 位/1 个，输入方向无 PDO（0 位/0 个）");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 4u);

    /* J1. nSM=2 + 配置声明了 PDO 条目：从站读回 0 个 PDO 必须 fail-closed，
     *    不能当成「仅位数」（0 位 ≤ SM 长度）放行。 */
    xethercatTestZsDioSetup(&setup);
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 2u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "读回 0 个 PDO 用例：配置设置（声明了条目）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "读回 0 个 PDO 用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "配置声明了条目但从站读回 0 个 PDO 时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 映射") != NULL,
                "读回 0 个 PDO 错误码 = Config 且文本含「PDO 映射」");
    XEtherCATMaster_stop(master);

    /* J2. nSM=2（没有过程数据 SM）：一个类型都不读，0/0 位配置照样进 OP。 */
    xethercatTestZsDioSetup(&setup);
    setup.m_outputLen = 0u;
    setup.m_outputStart = 0u;
    setup.m_inputLen = 0u;
    setup.m_inputStart = 0u;
    setup.m_rxPdoIndex = 0u;
    setup.m_txPdoIndex = 0u;
    setup.m_rxPdoEntryCount = 0u;
    setup.m_txPdoEntryCount = 0u;
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 2u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "nSM=2 用例：配置设置（0/0 位）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "nSM=2 用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "nSM=2 不读 SM 类型，0/0 位从站进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 0u && pdo.m_txPdoBits == 0u &&
                XEtherCATMaster_slaveInfo(master, 0, &info) && info.m_pdoVerified == 2u,
                "nSM=2：位数 0/0、m_pdoVerified=2（没有映射可核对）");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setSmCommType(slave, 0u, 4u);

    /* K. SM2/SM3 类型 0 → SOEM 缺陷规避成 3/4 后仍能核对 16/16。 */
    xethercatTestZsDioSetup(&setup);
    XEtherCATVirtualSlave_setSmCommType(slave, 3u, 0u);
    XEtherCATVirtualSlave_setSmCommType(slave, 4u, 0u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "类型 0 用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "类型 0 用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "SM2/SM3 类型 0 按 3/4 规避后仍进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 16u,
                "类型 0 规避后核对出 16/16 位");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setSmCommType(slave, 3u, 3u);
    XEtherCATVirtualSlave_setSmCommType(slave, 4u, 4u);

    /* L. 选中的配置 m_hasMailbox=0 → 跳过核对：从站映射故意不符也不报错。 */
    xethercatTestZsDioSetup(&setup);
    setup.m_hasMailbox = 0u;
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70010108u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "无邮箱跳过用例：配置设置（m_hasMailbox=0）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "无邮箱跳过用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "m_hasMailbox=0 跳过核对，映射不符的从站仍进入 OP");
    memset(&info, 0, sizeof(info));
    memset(&pdo, 0, sizeof(pdo));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_pdoVerified == 0u &&
                !XEtherCATMaster_slavePdo(master, 0, &pdo),
                "跳过核对：m_pdoVerified=0 且 slavePdo 返回 false");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setPdoMapEntry(slave, 0x1A00u, 1u, 0x70000108u);

    /* M. 0x1C12:0 读到 5（超过上限 4）→ fail-closed（不静默截断后放行）。 */
    xethercatTestZsDioSetup(&setup);
    XEtherCATVirtualSlave_setPdoAssign(slave, 0x1C12u, 0u, 5u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "分配超限用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "分配超限用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "PDO 分配个数超过 4 时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 核对失败") != NULL,
                "分配超限错误码 = Config 且文本含「PDO 核对失败」");
    XEtherCATMaster_stop(master);
    XEtherCATVirtualSlave_setPdoAssign(slave, 0x1C12u, 0u, 1u);

    /* M2. 单个 PDO 映射条目数读到 17（超过上限 16）→ 同样 fail-closed
     *     （不静默截断成 16 再按位数/条目比较）。 */
    xethercatTestZsDioSetup(&setup);
    slave->m_obj1A00Count = 17u;
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "映射条目超限用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "映射条目超限用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 5000),
                "PDO 映射条目数超过 16 时进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                strstr(XEtherCATMaster_lastErrorText(master), "PDO 核对失败") != NULL,
                "映射条目超限错误码 = Config 且文本含「PDO 核对失败」");
    XEtherCATMaster_stop(master);
    slave->m_obj1A00Count = 2u;

    /* N. 多 RxPdo/TxPdo 的 ESI：不声明条目（只核位数），不拿最后一个 PDO 误比。 */
    memset(devs, 0, sizeof(devs));
    err[0] = '\0';
    count = XEtherCATEsi_loadText(s_multiPdoEsi, devs, 2, err, (uint32_t)sizeof(err));
    XETHERCAT_CHECK(pass, fail,
                count == 1 && devs[0].m_rxPdoElements == 2u && devs[0].m_txPdoElements == 2u,
                "多 PDO ESI：解析到 1 台、RxPdo/TxPdo 元素计数各 2");
    XETHERCAT_CHECK(pass, fail, XEtherCATEsi_applyToMaster(master, devs, count),
                "多 PDO ESI：配置设置");
    memset(&setup, 0, sizeof(setup));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveSetup(master, 0, &setup) &&
                setup.m_rxPdoEntryCount == 0u && setup.m_txPdoEntryCount == 0u &&
                setup.m_rxPdoIndex == 0u && setup.m_txPdoIndex == 0u,
                "多 PDO ESI：apply 不声明条目/索引（只按位数核对）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "多 PDO ESI：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "多 PDO ESI + 单 PDO 从站按位数核对通过并进入 OP");
    memset(&pdo, 0, sizeof(pdo));
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slavePdo(master, 0, &pdo) &&
                pdo.m_rxPdoBits == 16u && pdo.m_txPdoBits == 16u &&
                XEtherCATMaster_slaveInfo(master, 0, &info) && info.m_pdoVerified == 2u,
                "多 PDO ESI：位数 16/16、m_pdoVerified=2（仅位数）");
    XEtherCATMaster_stop(master);

    /* O. 核对途中停止：在途配置态 SDO 静默收口，公开 SDO 结果被恢复。
     *    先正常进 OP 做一次公开 SDO（reqId 0x55），再在核对途中停止；若 stop()
     *    没有把配置态 SDO 的 m_lastSdo 恢复，lastSdoResult 会读回配置态的空结果。 */
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "核对途中停止用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "核对途中停止用例：首次启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "核对途中停止用例：首次启动进入 OP");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_sdoRead(master, 0x55u, 0x1018u, 1u, 200u),
                "核对途中停止用例：公开 SDO 读入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x55u, &last, 1000),
                "核对途中停止用例：公开 SDO 完成");
    XETHERCAT_CHECK(pass, fail,
                last.m_status == 0 && XEtherCAT_readU32(last.m_data) == 0x00000B95u,
                "核对途中停止用例：公开 SDO 读回厂商 ID");
    XEtherCATMaster_stop(master);

    XEtherCATVirtualSlave_setSeq(slave, &seq);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "核对途中停止用例：再次启动");
    waited = 0;
    while (waited < 3000 &&
           XEtherCATVirtualSlave_traceSeq(slave, XETHERCAT_VT_SDO_FIRST) == UINT32_MAX) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                XEtherCATVirtualSlave_traceSeq(slave, XETHERCAT_VT_SDO_FIRST) != UINT32_MAX,
                "核对途中停止用例：已观测到首个 SDO 请求（核对确实开始）");
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_isOperational(master),
                "核对途中停止用例：停止前主站尚未进入 OP");
    XEtherCATMaster_stop(master);
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_state(master) == XEtherCATMasterState_Stopped,
                "在途配置态 SDO 静默收口：状态 Stopped（不置 Error）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_None,
                "在途配置态 SDO 静默收口：lastError 仍为 None");
    memset(&last, 0, sizeof(last));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastSdoResult(master, &last) && last.m_reqId == 0x55u &&
                last.m_status == 0 && XEtherCAT_readU32(last.m_data) == 0x00000B95u,
                "静默收口恢复公开 SDO 结果（reqId=0x55，删掉恢复块即红）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "核对途中停止后再启动受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 5000),
                "核对途中停止后再启动仍能进入 OP");
    XEtherCATMaster_stop(master);

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief SM0/SM1 按 SII 固定区（0x18/0x1A）编程；SDO 邮箱访问与 SM 同源。
 * @details SII 的 SM1 长度字（0x1B）故意写 0：按 SOEM 口径地址仍取 SII 的
 *          0x2080、长度借用 SM0 的 32。随后用 SDO 读 0x1018:1 证明主站把
 *          SDO 报文发到 SII 编程的邮箱地址（虚拟从站只按 SM0/SM1 实际窗口
 *          收发邮箱）；若 SDO 仍用 ESI 的 0x1000/0x1080，该读会超时。
 */
static bool xethercatTestSiiMailboxProgram(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    XEtherCATSdoResult sdo;
    uint16_t words[0x1D];

    XPrintf("========== 8f. SM0/SM1 按 SII 邮箱固定区编程 ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "SII 邮箱用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    memset(words, 0, sizeof(words));
    words[0x08] = 0x0B95u; words[0x09] = 0x0000u;
    words[0x0A] = 0x0008u; words[0x0B] = 0x0000u;
    words[0x0C] = 0x0001u; words[0x0D] = 0x0000u;
    words[0x0E] = 0x5678u; words[0x0F] = 0x1234u;
    words[0x18] = 0x2000u; words[0x19] = 32u;
    words[0x1A] = 0x2080u; words[0x1B] = 0u; /* 长度字为 0：借用 SM0 长度 */
    words[0x1C] = 0x0004u;
    XEtherCATVirtualSlave_setSii(slave, words, 0x1Du);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SII 邮箱用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "SII 邮箱用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "SII 邮箱用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                "改 SII 邮箱地址后仍进入 OP");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_slaveInfo(master, 0, &info) &&
                info.m_siiMbxOut == 0x2000u && info.m_siiMbxOutLen == 32u &&
                info.m_siiMbxIn == 0x2080u && info.m_siiMbxInLen == 0u &&
                info.m_siiMbxProtocol == 0x0004u,
                "slaveInfo 记录 SII 邮箱固定区（0x2000/32、0x2080/长度字=0、CoE）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCAT_readU16(slave->m_sm[0]) == 0x2000u &&
                XEtherCAT_readU16(slave->m_sm[0] + 2u) == 32u &&
                (slave->m_sm[0][6] & 0x01u) != 0u,
                "SM0 按 SII 起始/长度编程并激活");
    XETHERCAT_CHECK(pass, fail,
                XEtherCAT_readU16(slave->m_sm[1]) == 0x2080u &&
                XEtherCAT_readU16(slave->m_sm[1] + 2u) == 32u &&
                (slave->m_sm[1][6] & 0x01u) != 0u,
                "SM1 地址取 SII 0x2080、长度借用 SM0 的 32 并激活");
    /* SDO 往返：报文必须落在 SII 编程的邮箱窗口（否则虚拟从站收不到 → 超时）。 */
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_sdoRead(master, 0x88u, 0x1018u, 1u, 500u),
                "SDO 读 0x1018:1 入队（走 SII 编程的邮箱）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x88u, &sdo, 1500),
                "SDO 读经 SII 邮箱完成");
    XETHERCAT_CHECK(pass, fail,
                sdo.m_status == 0 && sdo.m_len == 4u &&
                XEtherCAT_readU32(sdo.m_data) == 0x00000B95u,
                "SDO 读回厂商 ID 0x00000B95（邮箱与 SM 同源）");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 0x0500 EEPROM 归属序列：PDI 持有时读回 NACK 的钩子下仍能启动。
 * @details 先手工验证钩子：PDI 持有（0x0500=1）时读 EEPROM 状态带 NACK；
 *          主站 start 必须先写 0x0500=2 再写 0 拿回主站才能读通 SII，写完
 *          SM0/SM1 后写 0x0500=1 交还 PDI（进 OP 后配置值应为 1）。
 */
static bool xethercatTestPdiEepromRelease(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    uint8_t one = 1u;
    uint8_t cmd[6];
    uint8_t status[2];
    uint16_t wkc = 0u;

    XPrintf("========== 8g. 0x0500 EEPROM 归属（PDI↔主站） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "EEPROM 归属用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATVirtualSlave_setEepromPdiNack(slave, true);
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_eepromConfig(slave) == 1u,
                "上电缺省 EEPROM 归 PDI（0x0500=1）");
    XEtherCATVirtualSlave_setStationAddress(slave, 9u);
    XETHERCAT_CHECK(pass, fail,
                xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPWR, 9u,
                                         (uint16_t)XEtherCATReg_EepromConfig,
                                         &one, 1u, &wkc, NULL, 0u) && wkc == 1u,
                "手工写 0x0500=1（PDI 持有）");
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = 0x00u; cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
    cmd[2] = 0x08u; cmd[3] = 0x00u; /* 字地址 0x0008 */
    XETHERCAT_CHECK(pass, fail,
                xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPWR, 9u,
                                         (uint16_t)XEtherCATReg_EepromControl,
                                         cmd, 6u, &wkc, NULL, 0u) && wkc == 1u,
                "手工发 EEPROM 读命令（PDI 持有）");
    memset(status, 0, sizeof(status));
    XETHERCAT_CHECK(pass, fail,
                xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPRD, 9u,
                                         (uint16_t)XEtherCATReg_EepromStatus,
                                         NULL, 2u, &wkc, status, 2u) && wkc == 1u &&
                (XEtherCAT_readU16(status) & XETHERCAT_EEPROM_NACK) != 0u,
                "PDI 持有时读状态回 NACK（钩子有效）");

    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    XEtherCATVirtualSlave_setStationAddress(slave, 0u);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "EEPROM 归属用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "EEPROM 归属用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "EEPROM 归属用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                "PDI 持有时主站先拿回 EEPROM 再读 SII，3 秒内进 OP");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_eepromConfig(slave) == 1u,
                "进 OP 前 EEPROM 已交还 PDI（0x0500=1）");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATVirtualSlave_eepromConfigAtPreop(slave) == 1u,
                "请求 PREOP 那一刻 0x0500=1（交还 PDI 早于 PREOP 请求）");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_eepromReads(slave) > 0u,
                "启动期确实执行过 EEPROM 读命令");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief OP 轮前预发过程数据 WKC 不符 → XEtherCATError_Config（fail-closed）。
 * @details 用虚拟从站的 setLrwWkcExtra 钩子给 LRW 应答额外加 3 个 WKC：
 *          预发帧实际 6、期望 3 ⇒ 必须在请求 OP 之前报 Config。
 */
static bool xethercatTestPreRunWkcMismatch(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;

    XPrintf("========== 8h. OP 前预发过程数据 WKC 不符 ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                "WKC 不符用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "WKC 不符用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                "WKC 不符用例：配置设置");
    XEtherCATVirtualSlave_setLrwWkcExtra(slave, 3u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                "WKC 不符用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                "预发过程数据 WKC 不符 3 秒内进入 Error");
    XETHERCAT_CHECK(pass, fail,
                XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                "WKC 不符错误码 = Config");
    XETHERCAT_CHECK(pass, fail,
                strstr(XEtherCATMaster_lastErrorText(master), "OP 前过程数据") != NULL &&
                strstr(XEtherCATMaster_lastErrorText(master), "WKC") != NULL,
                "WKC 不符文本含「OP 前过程数据」与「WKC」");
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_isOperational(master),
                "WKC 不符时不进入 OP");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 直接向虚拟从站 SM0 写一条 SDO 请求（邮箱请求头 10 字节）。
 * @param hasTotal 1 = +12 放总长 u32（下载发起）；0 = 上传请求/上传段请求。
 * @note  用于绕过主站 API 注入「声明总长超过对象容量」等主站入口拒绝的场景。
 */
static bool xethercatTestSdoMbxRequest(XEtherCATVirtualSlave* slave, uint8_t command,
                                       uint16_t index, uint8_t sub, bool hasTotal,
                                       uint32_t total)
{
    uint8_t mbx[XETHERCAT_MAX_MAILBOX];
    uint16_t sm0;
    uint16_t wkc = 0u;

    if (!slave) return false;
    sm0 = XEtherCAT_readU16(slave->m_sm[0]);
    if (sm0 == 0u) return false;
    memset(mbx, 0, sizeof(mbx));
    XEtherCAT_writeU16(mbx + 0u, 10u);
    mbx[5] = (uint8_t)XETHERCAT_MBXT_COE;
    XEtherCAT_writeU16(mbx + 6u, (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    mbx[8] = command;
    XEtherCAT_writeU16(mbx + 9u, index);
    mbx[11] = sub;
    if (hasTotal) XEtherCAT_writeU32(mbx + 12u, total);
    if (!xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPWR,
                                  slave->m_stationAddress, sm0, mbx, 16u,
                                  &wkc, NULL, 0u))
        return false;
    return wkc == 1u;
}

/**
 * @brief 直接读虚拟从站 SM1 的邮箱应答（按 SM1 实际窗口长度读）。
 * @param mbxLenOut 输出邮箱头里的数据长度；可空。
 */
static bool xethercatTestSdoMbxResponse(XEtherCATVirtualSlave* slave, uint8_t* out,
                                        uint16_t cap, uint16_t* mbxLenOut)
{
    uint16_t sm1;
    uint16_t winLen;
    uint16_t readLen;
    uint16_t wkc = 0u;

    if (!slave || !out || cap == 0u) return false;
    sm1 = XEtherCAT_readU16(slave->m_sm[1]);
    winLen = XEtherCAT_readU16(slave->m_sm[1] + 2u);
    if (sm1 == 0u || winLen < XETHERCAT_MBX_HEADER_LEN) return false;
    readLen = winLen > cap ? cap : winLen;
    if (!xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPRD,
                                  slave->m_stationAddress, sm1, NULL, readLen,
                                  &wkc, out, readLen))
        return false;
    if (wkc != 1u) return false;
    if (mbxLenOut) *mbxLenOut = XEtherCAT_readU16(out);
    return true;
}

/**
 * @brief 直接向虚拟从站 SM0 写一条普通下载发起（首段数据随发起帧携带）。
 */
static bool xethercatTestSdoMbxDownloadInit(XEtherCATVirtualSlave* slave, uint16_t index,
                                            uint8_t sub, uint32_t total,
                                            const uint8_t* first, uint16_t firstLen)
{
    uint8_t mbx[XETHERCAT_MAX_MAILBOX];
    uint16_t sm0;
    uint16_t payloadLen = (uint16_t)(10u + firstLen);
    uint16_t wkc = 0u;

    if (!slave || (!first && firstLen > 0u)) return false;
    if (payloadLen + XETHERCAT_MBX_HEADER_LEN > XETHERCAT_MAX_MAILBOX) return false;
    sm0 = XEtherCAT_readU16(slave->m_sm[0]);
    if (sm0 == 0u) return false;
    memset(mbx, 0, sizeof(mbx));
    XEtherCAT_writeU16(mbx + 0u, payloadLen);
    mbx[5] = (uint8_t)XETHERCAT_MBXT_COE;
    XEtherCAT_writeU16(mbx + 6u, (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    mbx[8] = (uint8_t)XEtherCATSdoCommand_DownloadInit;
    XEtherCAT_writeU16(mbx + 9u, index);
    mbx[11] = sub;
    XEtherCAT_writeU32(mbx + 12u, total);
    if (firstLen > 0u) memcpy(mbx + 16u, first, firstLen);
    if (!xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPWR,
                                  slave->m_stationAddress, sm0, mbx,
                                  (uint16_t)(XETHERCAT_MBX_HEADER_LEN + payloadLen),
                                  &wkc, NULL, 0u))
        return false;
    return wkc == 1u;
}

/**
 * @brief 直接向虚拟从站 SM0 写一条下载段请求（数据从 +9 起）。
 */
static bool xethercatTestSdoMbxDownloadSeg(XEtherCATVirtualSlave* slave, uint8_t toggle,
                                           const uint8_t* data, uint16_t len, bool last)
{
    uint8_t mbx[XETHERCAT_MAX_MAILBOX];
    uint16_t sm0;
    uint16_t payloadLen;
    uint8_t command;
    uint16_t wkc = 0u;

    if (!slave || (!data && len > 0u)) return false;
    command = (uint8_t)((last ? XETHERCAT_SDO_LAST_SEGMENT : 0u) | toggle);
    if (last && len < 7u) {
        payloadLen = 10u;
        command = (uint8_t)(command | ((7u - len) << XETHERCAT_SDO_UNUSED_SHIFT));
    } else {
        payloadLen = (uint16_t)(3u + len);
    }
    if (payloadLen + XETHERCAT_MBX_HEADER_LEN > XETHERCAT_MAX_MAILBOX) return false;
    sm0 = XEtherCAT_readU16(slave->m_sm[0]);
    if (sm0 == 0u) return false;
    memset(mbx, 0, sizeof(mbx));
    XEtherCAT_writeU16(mbx + 0u, payloadLen);
    mbx[5] = (uint8_t)XETHERCAT_MBXT_COE;
    XEtherCAT_writeU16(mbx + 6u, (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    mbx[8] = command;
    if (len > 0u) memcpy(mbx + 9u, data, len);
    if (!xethercatTestSlaveDirect(slave, (uint8_t)XEtherCATCommand_FPWR,
                                  slave->m_stationAddress, sm0, mbx,
                                  (uint16_t)(XETHERCAT_MBX_HEADER_LEN + payloadLen),
                                  &wkc, NULL, 0u))
        return false;
    return wkc == 1u;
}

/**
 * @brief 发一次 SDO 并要求它以指定的中止码失败（3 条断言：受理/完成/中止码）。
 */
static bool xethercatTestSdoExpectAbort(XEtherCATMaster* master, uint32_t reqId,
                                        bool isWrite, uint16_t index, uint8_t sub,
                                        const uint8_t* data, uint32_t len,
                                        uint32_t expectAbort, const char* tag,
                                        int* pass, int* fail)
{
    XEtherCATSdoResult sdo;
    char desc[128];
    bool accepted;

    if (isWrite)
        accepted = XEtherCATMaster_sdoWrite(master, reqId, index, sub, data, len, 3000u);
    else
        accepted = XEtherCATMaster_sdoRead(master, reqId, index, sub, 3000u);
    XSnprintf(desc, sizeof(desc), "%s：请求受理", tag);
    XETHERCAT_CHECK(pass, fail, accepted, desc);
    if (!accepted) return false;
    XSnprintf(desc, sizeof(desc), "%s：完成", tag);
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, reqId, &sdo, 4000), desc);
    XSnprintf(desc, sizeof(desc), "%s：Sdo 且中止码 0x%08X", tag,
              (unsigned)expectAbort);
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == (int)XEtherCATError_Sdo &&
                    sdo.m_abortCode == expectAbort, desc);
    return sdo.m_status == (int)XEtherCATError_Sdo && sdo.m_abortCode == expectAbort;
}

/**
 * @brief 主站 SDO 协议错误分支逐条注入（含直发邮箱触发从站超容量中止）。
 * @details 覆盖：索引不符、上传发起/段命令字、声明总长超上限/为 0、上传段超总长、
 *          末段少发、空字节位、下载发起/段命令字、下载段翻转位；另覆盖从站
 *          超容量 0x06070010、上传段翻转位重复、非分段发起清掉在途分段状态。
 */
static bool xethercatTestSdoProtocolErrors(int* pass, int* fail)
{
    XEtherCATPort* vport = NULL;
    XEtherCATVirtualSlave* slave = NULL;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSdoResult sdo;
    uint8_t sendBuf[256];
    uint8_t resp[128];
    uint16_t mbxLen = 0u;
    uint32_t i;
    const uint32_t cmdAbort = XETHERCAT_SDO_ABORT_COMMAND;
    const uint32_t toggleAbort = XETHERCAT_SDO_ABORT_TOGGLE;

    XPrintf("========== 8l. SDO 主站协议错误分支（注入） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                    "协议错误用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "协议错误用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                    "协议错误用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                    "协议错误用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "协议错误用例：3 秒内进入 OP");
    if (!XEtherCATMaster_isOperational(master)) goto cleanup;

    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(i * 3u + 5u);

    /* 1) 发起响应索引不符（expedited 上传）。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_INIT_INDEX);
    (void)xethercatTestSdoExpectAbort(master, 0x401u, false, 0x1018u, 1u,
                                      NULL, 0u, cmdAbort, "索引不符", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 2) 上传发起响应命令字不认识。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_INIT_COMMAND);
    (void)xethercatTestSdoExpectAbort(master, 0x402u, false, 0x1008u, 0u,
                                      NULL, 0u, cmdAbort, "上传发起命令字", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 3) 上传段响应命令字不认识。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_SEG_COMMAND);
    (void)xethercatTestSdoExpectAbort(master, 0x403u, false, 0x2000u, 0u,
                                      NULL, 0u, cmdAbort, "上传段命令字", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 4) 普通上传发起声明的总长超过上限（256 字节对象声明 257）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_HIGH);
    (void)xethercatTestSdoExpectAbort(master, 0x404u, false, 0x2000u, 0u,
                                      NULL, 0u, cmdAbort, "声明总长超上限", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 5) 声明总长为 0。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_TOTAL_ZERO);
    (void)xethercatTestSdoExpectAbort(master, 0x405u, false, 0x1008u, 0u,
                                      NULL, 0u, cmdAbort, "声明总长为 0", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 6) 上传段累计字节超过声明总长（200 字节对象，段多发 1 字节）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_OVERRUN);
    (void)xethercatTestSdoExpectAbort(master, 0x406u, false, 0x2000u, 0u,
                                      NULL, 0u, cmdAbort, "累计字节超总长", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 7) 最后段提前置位（少发 1 字节）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_SHORT_LAST);
    (void)xethercatTestSdoExpectAbort(master, 0x407u, false, 0x2000u, 0u,
                                      NULL, 0u, cmdAbort, "末段少发", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 8) 空字节指示大于实际数据（113 字节上传的末段被压成 2 字节仍置最后位）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 113u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_BIG);
    (void)xethercatTestSdoExpectAbort(master, 0x408u, false, 0x2000u, 0u,
                                      NULL, 0u, cmdAbort, "末段空字节指示", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 9) 长最后段带空字节位：合规主站应忽略该字段并成功（SOEM 同款）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    XEtherCATVirtualSlave_setSdoResponseBug(slave,
                                            XETHERCAT_VS_SDO_BUG_UPLOAD_UNUSED_ON_LONG);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x409u, 0x2000u, 0u, 3000u),
                    "长末段空字节位：入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x409u, &sdo, 4000),
                    "长末段空字节位：完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 200u &&
                    memcmp(sdo.m_data, sendBuf, 200u) == 0,
                    "长末段空字节位：忽略空字节字段并逐字节相等");
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 10) expedited 下载响应命令字不认识。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave,
                                            XETHERCAT_VS_SDO_BUG_DOWNLOAD_INIT_COMMAND);
    (void)xethercatTestSdoExpectAbort(master, 0x40Au, true, 0x2000u, 0u,
                                      sendBuf, 2u, cmdAbort, "expedited 下载命令字", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 11) 普通下载发起响应命令字不认识。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave,
                                            XETHERCAT_VS_SDO_BUG_DOWNLOAD_INIT_COMMAND);
    (void)xethercatTestSdoExpectAbort(master, 0x40Bu, true, 0x2000u, 0u,
                                      sendBuf, 200u, cmdAbort, "普通下载发起命令字", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 12) 下载段响应命令字不认识。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave,
                                            XETHERCAT_VS_SDO_BUG_DOWNLOAD_SEG_COMMAND);
    (void)xethercatTestSdoExpectAbort(master, 0x40Cu, true, 0x2000u, 0u,
                                      sendBuf, 200u, cmdAbort, "下载段命令字", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 13) 下载段响应翻转位不符。 */
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_DOWNLOAD_TOGGLE);
    (void)xethercatTestSdoExpectAbort(master, 0x40Du, true, 0x2000u, 0u,
                                      sendBuf, 200u, toggleAbort, "下载段翻转位", pass, fail);
    XEtherCATVirtualSlave_setSdoResponseBug(slave, XETHERCAT_VS_SDO_BUG_NONE);

    /* 14) 从站对象容量中止（直发邮箱：声明 300 字节 > 0x2000 的 256）。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, (uint8_t)XEtherCATSdoCommand_DownloadInit,
                                               0x2000u, 0u, true, 300u),
                    "超容量下载发起（直发 SM0）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == XETHERCAT_SDO_ABORT_TYPEMISMATCH,
                    "从站对超容量下载回中止 0x06070010");

    /* 15) 上传段请求翻转位与上一段相同：从站中止 0x05030000。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, (uint8_t)XEtherCATSdoCommand_UploadRequest,
                                               0x2000u, 0u, false, 0u),
                    "直发上传发起（256 字节）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u &&
                    (resp[8] & XETHERCAT_SDO_COMMAND_MASK) ==
                        (uint8_t)XEtherCATSdoCommand_UploadResponse,
                    "直发上传发起响应为普通格式");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, 0x60u, 0x2000u, 0u, false, 0u),
                    "上传段请求（翻转位 0）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 3u &&
                    (resp[8] & XETHERCAT_SDO_COMMAND_MASK) == 0u &&
                    (resp[8] & XETHERCAT_SDO_TOGGLE_BIT) == 0u,
                    "上传段响应（翻转位 0，非中止）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, 0x60u, 0x2000u, 0u, false, 0u),
                    "上传段请求重复翻转位 0");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == toggleAbort,
                    "重复翻转位的上传段被中止 0x05030000");

    /* 16) 新的上传发起必须清掉上一次未完成的分段在途状态。 */
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, (uint8_t)XEtherCATSdoCommand_UploadRequest,
                                               0x2000u, 0u, false, 0u),
                    "状态卫生：先发起 0x2000 分段上传");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u,
                    "状态卫生：分段上传发起响应");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, (uint8_t)XEtherCATSdoCommand_UploadRequest,
                                               0x1008u, 0u, false, 0u),
                    "状态卫生：再发起不分段的 0x1008 上传");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] ==
                        (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadResponse |
                                  XETHERCAT_SDO_SIZE_INDICATOR),
                    "状态卫生：0x1008 普通响应（说明旧状态已清）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, 0x60u, 0x2000u, 0u, false, 0u),
                    "状态卫生：再发 0x2000 上传段请求");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == cmdAbort,
                    "状态卫生：无在途分段时上传段被中止 0x05040001");

    /* 17) 从站对未知命令字回 0x05040001。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxRequest(slave, 0xC0u, 0x2000u, 0u, false, 0u),
                    "从站未知命令字请求（直发 SM0）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == cmdAbort,
                    "从站对未知命令字回中止 0x05040001");

    /* 18) 无在途下载时下载段请求被中止 0x05040001。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxDownloadSeg(slave, 0u, sendBuf, 25u, true),
                    "无在途分段时下载段请求（直发 SM0）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == cmdAbort,
                    "从站对无在途下载段回中止 0x05040001");

    /* 19) 下载段请求翻转位与上一段相同：中止 0x05030000。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxDownloadInit(slave, 0x2000u, 0u, 256u,
                                                    sendBuf, 112u),
                    "直发下载发起（256 字节，首段 112）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_DownloadResponse,
                    "下载发起响应 0x60");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxDownloadSeg(slave, 0u, sendBuf + 112u, 119u, false),
                    "下载段请求（翻转位 0，119 字节）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u &&
                    (resp[8] & XETHERCAT_SDO_COMMAND_MASK) ==
                        (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse &&
                    (resp[8] & XETHERCAT_SDO_TOGGLE_BIT) == 0u,
                    "下载段响应 0x20 翻转位 0");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxDownloadSeg(slave, 0u, sendBuf + 231u, 25u, true),
                    "下载段请求重复翻转位 0");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSdoMbxResponse(slave, resp, sizeof(resp), &mbxLen) &&
                    mbxLen >= 10u && resp[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(resp + 12u) == toggleAbort,
                    "重复翻转位的下载段被中止 0x05030000");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief SDO 分段传输（施工单 a~k）：expedited/普通/分段上传下载 + 中止码。
 * @details 邮箱 128 字节 ⇒ 数据区 122 ⇒ 上传发起带 112、段 119；下载发起带 112、
 *          段 119。逐条核对字节内容、从站分段计数与主站中止码。
 */
static bool xethercatTestSdoSegmented(int* pass, int* fail)
{
    XEtherCATPort* vport = NULL;
    XEtherCATVirtualSlave* slave = NULL;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSdoResult sdo;
    uint8_t sendBuf[256];
    uint8_t recvBuf[256];
    uint64_t seg0;
    uint64_t abort0;
    uint32_t i;
    int waited;
    const char kName[] = "ZS-DIO-R-5A-8-ETHERCAT";

    XPrintf("========== 8j. SDO 分段传输（上传/下载/中止码） ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                    "SDO 分段用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SDO 分段用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                    "SDO 分段用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u),
                    "SDO 分段用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "SDO 分段用例：3 秒内进入 OP");
    if (!XEtherCATMaster_isOperational(master)) goto cleanup;

    /* a. 上传设备型号名（普通响应，23 字节，不分段）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x201u, 0x1008u, 0u, 2000u),
                    "a. 上传 0x1008 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x201u, &sdo, 3000),
                    "a. 上传 0x1008 完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u &&
                    sdo.m_len == (uint32_t)(sizeof(kName)) &&
                    memcmp(sdo.m_data, kName, sizeof(kName)) == 0,
                    "a. 0x1008 长度 = strlen+1 且内容逐字节相等");

    /* b. 上传 200 字节模式数据（发起 112 + 段 88，只用 1 个上传段）。 */
    for (i = 0u; i < 200u; ++i) sendBuf[i] = (uint8_t)i;
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 200u);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x202u, 0x2000u, 0u, 2000u),
                    "b. 上传 0x2000（200 字节）入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x202u, &sdo, 3000),
                    "b. 上传 200 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 200u &&
                    memcmp(sdo.m_data, sendBuf, 200u) == 0,
                    "b. 200 字节逐字节相等");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 1u,
                    "b. 200 字节上传只用 1 个上传段（发起 112 + 段 88）");

    /* c. 上传 113 字节（最后一段 1 字节，命令字带空字节指示）。 */
    for (i = 0u; i < 113u; ++i) sendBuf[i] = (uint8_t)(0x30u + i);
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 113u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x203u, 0x2000u, 0u, 2000u),
                    "c. 上传 113 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x203u, &sdo, 3000),
                    "c. 上传 113 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 113u &&
                    memcmp(sdo.m_data, sendBuf, 113u) == 0,
                    "c. 113 字节逐字节相等（最后一段按空字节指示扣减）");

    /* d. 上传 256 字节（2 个上传段）。 */
    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(0xFFu - i);
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x204u, 0x2000u, 0u, 2000u),
                    "d. 上传 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x204u, &sdo, 4000),
                    "d. 上传 256 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 256u &&
                    memcmp(sdo.m_data, sendBuf, 256u) == 0,
                    "d. 256 字节逐字节相等");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 2u,
                    "d. 256 字节上传用 2 个上传段（112 + 119 + 25）");

    /* e. 下载 200 字节（发起 112 + 段 88，1 个下载段）。 */
    for (i = 0u; i < 200u; ++i) sendBuf[i] = (uint8_t)(i * 7u + 3u);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x205u, 0x2000u, 0u,
                                             sendBuf, 200u, 2000u),
                    "e. 下载 200 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x205u, &sdo, 3000),
                    "e. 下载 200 字节完成");
    XETHERCAT_CHECK(pass, fail, sdo.m_status == 0 && sdo.m_abortCode == 0u,
                    "e. 下载 200 字节成功");
    memset(recvBuf, 0, sizeof(recvBuf));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_testBuffer(slave, recvBuf, sizeof(recvBuf)) == 200u &&
                    memcmp(recvBuf, sendBuf, 200u) == 0,
                    "e. 测试对象读回 200 字节逐字节相等");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 1u,
                    "e. 200 字节下载只增 1 个下载段");

    /* f. 下载 113 / 112 / 256 字节（末段 1 字节 / 0 段 / 2 段），257 字节 API 拒绝。 */
    for (i = 0u; i < 113u; ++i) sendBuf[i] = (uint8_t)(0x11u + i);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x206u, 0x2000u, 0u,
                                             sendBuf, 113u, 2000u),
                    "f1. 下载 113 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x206u, &sdo, 3000),
                    "f1. 下载 113 字节完成");
    memset(recvBuf, 0, sizeof(recvBuf));
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u &&
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 1u &&
                    XEtherCATVirtualSlave_testBuffer(slave, recvBuf, sizeof(recvBuf)) == 113u &&
                    memcmp(recvBuf, sendBuf, 113u) == 0,
                    "f1. 113 字节下载用 1 段且内容相等");

    for (i = 0u; i < 112u; ++i) sendBuf[i] = (uint8_t)(0x90u + i);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x207u, 0x2000u, 0u,
                                             sendBuf, 112u, 2000u),
                    "f2. 下载 112 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x207u, &sdo, 3000),
                    "f2. 下载 112 字节完成");
    memset(recvBuf, 0, sizeof(recvBuf));
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u &&
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 0u &&
                    XEtherCATVirtualSlave_testBuffer(slave, recvBuf, sizeof(recvBuf)) == 112u &&
                    memcmp(recvBuf, sendBuf, 112u) == 0,
                    "f2. 112 字节下载 0 段且内容相等");

    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(i ^ 0x5Au);
    seg0 = XEtherCATVirtualSlave_sdoSegments(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x208u, 0x2000u, 0u,
                                             sendBuf, 256u, 2000u),
                    "f3. 下载 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x208u, &sdo, 4000),
                    "f3. 下载 256 字节完成");
    memset(recvBuf, 0, sizeof(recvBuf));
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u &&
                    XEtherCATVirtualSlave_sdoSegments(slave) - seg0 == 2u &&
                    XEtherCATVirtualSlave_testBuffer(slave, recvBuf, sizeof(recvBuf)) == 256u &&
                    memcmp(recvBuf, sendBuf, 256u) == 0,
                    "f3. 256 字节下载用 2 段且内容相等");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_sdoWrite(master, 0x209u, 0x2000u, 0u,
                                              sendBuf, 257u, 2000u),
                    "f4. 下载 257 字节 API 返回 false（超过请求上限）");

    /* g. 往返：下载 256 字节模式 → 上传读回 → 逐字节相等。 */
    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(i * 3u + 1u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x20Au, 0x2000u, 0u,
                                             sendBuf, 256u, 2000u),
                    "g. 往返下载 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Au, &sdo, 4000),
                    "g. 往返下载 256 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x20Bu, 0x2000u, 0u, 4000u),
                    "g. 往返上传读回入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Bu, &sdo, 4000),
                    "g. 往返上传读回完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 256u &&
                    memcmp(sdo.m_data, sendBuf, 256u) == 0,
                    "g. 往返 256 字节逐字节相等");

    /* h. 中止码：对象不存在 / 只读对象写 / 只写对象读。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x20Cu, 0x9999u, 0u, 2000u),
                    "h1. 读 0x9999 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Cu, &sdo, 3000),
                    "h1. 读 0x9999 完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == (int)XEtherCATError_Sdo &&
                    sdo.m_abortCode == XETHERCAT_SDO_ABORT_NOOBJECT,
                    "h1. 读 0x9999 中止码 = 0x06020000");
    sendBuf[0] = 1u; sendBuf[1] = 2u; sendBuf[2] = 3u; sendBuf[3] = 4u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x20Du, 0x2001u, 0u,
                                             sendBuf, 4u, 2000u),
                    "h2. 写只读对象 0x2001 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Du, &sdo, 3000),
                    "h2. 写 0x2001 完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == (int)XEtherCATError_Sdo &&
                    sdo.m_abortCode == XETHERCAT_SDO_ABORT_READONLY,
                    "h2. 写 0x2001 中止码 = 0x06010002");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x20Eu, 0x2002u, 0u, 2000u),
                    "h3. 读只写对象 0x2002 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Eu, &sdo, 3000),
                    "h3. 读 0x2002 完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == (int)XEtherCATError_Sdo &&
                    sdo.m_abortCode == XETHERCAT_SDO_ABORT_WRITEONLY,
                    "h3. 读 0x2002 中止码 = 0x06010001");

    /* i. 从站翻转位错误：主站判 0x05030000 并发中止帧（从站收到同参数）。 */
    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(0x60u + i);
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    XEtherCATVirtualSlave_setSdoToggleBug(slave, true);
    abort0 = XEtherCATVirtualSlave_abortReceived(slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x20Fu, 0x2000u, 0u, 2000u),
                    "i. 翻转位错误用例：上传 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x20Fu, &sdo, 4000),
                    "i. 翻转位错误用例：上传完成（失败收口）");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == (int)XEtherCATError_Sdo &&
                    sdo.m_abortCode == XETHERCAT_SDO_ABORT_TOGGLE,
                    "i. 主站判翻转位不符并填中止码 0x05030000");
    waited = 0;
    while (waited < 1000 && XEtherCATVirtualSlave_abortReceived(slave) == abort0) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_abortReceived(slave) - abort0 == 1u,
                    "i. 从站收到 1 帧主站中止");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_abortReceivedIndex(slave) == 0x2000u &&
                    XEtherCATVirtualSlave_abortReceivedSub(slave) == 0u &&
                    XEtherCATVirtualSlave_abortReceivedCode(slave) ==
                        XETHERCAT_SDO_ABORT_TOGGLE,
                    "i. 从站收到的索引/子索引/中止码与主站发出的一致");
    XEtherCATVirtualSlave_setSdoToggleBug(slave, false);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x210u, 0x2000u, 0u, 5000u),
                    "i. 关掉翻转位错误后上传入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x210u, &sdo, 5000),
                    "i. 关掉翻转位错误后上传完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 256u &&
                    memcmp(sdo.m_data, sendBuf, 256u) == 0,
                    "i. 关掉钩子后 256 字节读回正确");

    /* j. 不丢发起响应里的首段：120 字节 = 发起 112 + 段 8。 */
    for (i = 0u; i < 120u; ++i)
        sendBuf[i] = (uint8_t)(i < 112u ? i : (0x80u + (i - 112u)));
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 120u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x211u, 0x2000u, 0u, 2000u),
                    "j. 上传 120 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x211u, &sdo, 3000),
                    "j. 上传 120 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 120u &&
                    memcmp(sdo.m_data, sendBuf, 120u) == 0 &&
                    sdo.m_data[112] == 0x80u && sdo.m_data[119] == 0x87u,
                    "j. 120 字节逐字节相等（前 112 来自发起响应、后 8 来自段）");

    /* k. expedited 读写仍正常（0x1C12:1 两字节）。 */
    sendBuf[0] = 0x00u; sendBuf[1] = 0x1Au;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x212u, 0x1C12u, 1u,
                                             sendBuf, 2u, 2000u),
                    "k. expedited 写 0x1C12:1 入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x212u, &sdo, 3000),
                    "k. expedited 写完成");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x213u, 0x1C12u, 1u, 2000u),
                    "k. expedited 读回入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x213u, &sdo, 3000),
                    "k. expedited 读回完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 2u &&
                    XEtherCAT_readU16(sdo.m_data) == 0x1A00u,
                    "k. expedited 读回 0x1C12:1 = 0x1A00");

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief SDO 邮箱容量不对称（SM0/SM1 各 128/64 与 64/128）。
 * @details 主站下载按 SM0 长度分片、上传按 SM1 实际读回长度解析；虚拟从站
 *          响应按自己的 SM1 窗口长度分片。两种组合都做 256 字节上传/下载。
 */
static bool xethercatTestSdoMailboxCase(int* pass, int* fail, uint16_t outLen,
                                        uint16_t inLen, const char* tag)
{
    XEtherCATPort* vport = NULL;
    XEtherCATVirtualSlave* slave = NULL;
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSdoResult sdo;
    uint16_t words[0x1Du];
    uint8_t sendBuf[256];
    uint8_t recvBuf[256];
    uint32_t i;
    bool ok = false;

    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                    "SM 不对称用例：虚拟口/虚拟从站创建");
    if (!vport || !slave) goto cleanup;
    memset(words, 0, sizeof(words));
    words[0x08] = 0x0B95u; words[0x09] = 0x0000u;
    words[0x0A] = 0x0008u; words[0x0B] = 0x0000u;
    words[0x0C] = 0x0001u; words[0x0D] = 0x0000u;
    words[0x0E] = 0x5678u; words[0x0F] = 0x1234u;
    words[0x18] = 0x1000u; words[0x19] = outLen;
    words[0x1A] = 0x1080u; words[0x1B] = inLen;
    words[0x1C] = 0x0004u;
    XEtherCATVirtualSlave_setSii(slave, words, 0x1Du);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SM 不对称用例：主站创建");
    if (!master) goto cleanup;
    xethercatTestZsDioSetup(&setup);
    setup.m_mailboxOutLen = outLen;
    setup.m_mailboxInLen = inLen;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_setSlaveSetups(master, &setup, 1) &&
                    XEtherCATMaster_start(master, 2u) &&
                    xethercatTestWaitOperational(master, 4000),
                    "SM 不对称用例：配置/启动/进入 OP");
    if (!XEtherCATMaster_isOperational(master)) goto cleanup;

    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(i * 5u + 11u);
    XEtherCATVirtualSlave_setTestBuffer(slave, sendBuf, 256u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 0x301u, 0x2000u, 0u, 4000u),
                    "SM 不对称用例：上传 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x301u, &sdo, 5000),
                    "SM 不对称用例：上传 256 字节完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u && sdo.m_len == 256u &&
                    memcmp(sdo.m_data, sendBuf, 256u) == 0,
                    "SM 不对称用例：上传 256 字节逐字节相等");
    for (i = 0u; i < 256u; ++i) sendBuf[i] = (uint8_t)(0xFFu - (i * 3u));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoWrite(master, 0x302u, 0x2000u, 0u,
                                             sendBuf, 256u, 4000u),
                    "SM 不对称用例：下载 256 字节入队");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitSdo(master, 0x302u, &sdo, 5000),
                    "SM 不对称用例：下载 256 字节完成");
    memset(recvBuf, 0, sizeof(recvBuf));
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_abortCode == 0u &&
                    XEtherCATVirtualSlave_testBuffer(slave, recvBuf, sizeof(recvBuf)) == 256u &&
                    memcmp(recvBuf, sendBuf, 256u) == 0,
                    "SM 不对称用例：下载 256 字节读回逐字节相等");
    XPrintf("       [诊断] %s：SM0=%u SM1=%u\n", tag, (unsigned)outLen, (unsigned)inLen);
    ok = true;

cleanup:
    if (master) XClassDelete(master);
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);
    return ok;
}

static bool xethercatTestSdoMailboxAsymmetric(int* pass, int* fail)
{
    XPrintf("========== 8k. SDO 邮箱容量不对称（SM0/SM1） ==========\n");
    (void)xethercatTestSdoMailboxCase(pass, fail, 128u, 64u, "SM0=128 SM1=64");
    (void)xethercatTestSdoMailboxCase(pass, fail, 64u, 128u, "SM0=64 SM1=128");
    return (*fail == 0);
}

/* ==================== 分布式时钟（DC） ==================== */

/** @brief 假时钟（纳秒，EtherCAT 纪元）；三台从站共用一个主站参考时间 M。 */
static uint64_t g_xethercatDcClockNs = 1000000000000ULL;

static uint64_t xethercatTestDcClock(void* user)
{
    (void)user;
    return g_xethercatDcClockNs;
}

/**
 * @brief 按 DC 用例的统一定义接线：3 台一线、Dc=500ns、De=20ns、时间冻结在 0。
 * @param capable 三台是否支持 DC（false 的台 0x0900~0x09FF 读回 0、不锁存）。
 */
static void xethercatTestDcWire(XEtherCATVirtualNetwork* net, XEtherCATVirtualSlave* slaves[3],
                                const uint8_t macs[3][6], const bool capable[3])
{
    int i;
    XEtherCATVirtualNetwork_setNodeCount(net, 3u);
    XEtherCATVirtualNetwork_setHopDelayNs(net, 500u);
    XEtherCATVirtualNetwork_setEscDelayNs(net, 20u);
    XEtherCATVirtualNetwork_setTimeNs(net, 0u);
    for (i = 0; i < 3; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualSlave_setMac(slaves[i], macs[i]);
        XEtherCATVirtualSlave_setDcCapable(slaves[i], capable[i]);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
        XEtherCATVirtualNetwork_bindClock(net, slaves[i]);
    }
}

/** @brief 挂虚拟口、建主站、注入假时钟与配置并启动；失败返回 NULL。
 *  @param outDcAccepted 非 NULL 时回收「启动前 setDcEnabled(true)」的受理结果。 */
static XEtherCATMaster* xethercatTestDcStart(XEtherCATPort* vport, XEtherCATVirtualNetwork* net,
                                             const XEtherCATSlaveSetup* setup, uint32_t cycleMs,
                                             bool* outDcAccepted)
{
    XEtherCATMaster* master;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    if (!master) return NULL;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    if (outDcAccepted) *outDcAccepted = XEtherCATMaster_setDcEnabled(master, true);
    if (!XEtherCATMaster_setSlaveSetups(master, setup, 1)) {
        XClassDelete(master);
        return NULL;
    }
    if (!XEtherCATMaster_start(master, cycleMs)) {
        XClassDelete(master);
        return NULL;
    }
    return master;
}

/** @brief 经虚拟网段读一台从站 0x0910（8 字节）系统时间；WKC 必须为 1。 */
static bool xethercatTestDcReadSysTime(XEtherCATVirtualNetwork* net, const uint8_t* srcMac,
                                       uint16_t station, uint64_t* out)
{
    uint8_t buf[8];
    uint16_t wkc = 0u;
    if (!out) return false;
    memset(buf, 0, sizeof(buf));
    if (!xethercatTestNetRegRead(net, srcMac, station,
                                 (uint16_t)XEtherCATReg_DcSysTime, buf, 8u, &wkc) ||
        wkc != 1u)
        return false;
    *out = (uint64_t)XEtherCAT_readU32(buf) |
          ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    return true;
}

/**
 * @brief ARMW / FRMW 数据报语义与 WKC（不经主站，直接驱动虚拟网段）。
 * @details 时间模型与 DC 用例同一套（Dc=500、De=20、网段时间冻结）：初始偏移为 0，
 *          三台 0x0910 分别读回原始计数 500 / 1020 / 1540。
 *          - FRMW（ADP = 1 号站地址、ADO = 0x0910）：1 号读 → 数据报 = 500；
 *            2/3 号把 500 写进同一 ADO（0x0910，模型「本地时间 = 写入值」）⇒
 *            三台都 500，WKC = 3（读 1 + 写 2）。若只读不写，后两台仍 1020/1540。
 *          - 中间一台不支持 DC：不参与 FRMW ⇒ WKC = 2，且只有 3 号被拉回 500。
 *          - ARMW（线上 ADP = 0 指向 1 号）：1 号读、2/3 号写 0x0910 ⇒ 三台一致，
 *            WKC = 3。先给 2 号加 7777 ns，若 ARMW 的「多写」没实现，2 号不会回来。
 *          - setDcReadFail：FPRD 0x0910 与 FRMW 寻址读都不执行且不计 WKC
 *            （FPRD WKC=0；FRMW WKC=2）。
 *          - FRMW 的写落在数据报 ADO 指向的寄存器：把参考从站 0x0920 写成 0x1234
 *            后发 FRMW(ADO=0x0920)，参考读回 0x1234、其余从站 0x0920 直存 0x1234。
 *            若实现硬编码写 0x0910，其余从站 0x0920 会变成「本地时间=写入值」的
 *            后果而不是 0x1234（本组断言红）。
 */
static bool xethercatTestDcArmwFrmw(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF9u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB3u }
    };
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    bool capable[3] = { true, true, true };
    uint8_t payload[8];
    uint8_t reply[8];
    uint16_t wkc = 0u;
    uint64_t local[3];
    uint64_t t0;
    int i;

    XPrintf("========== 9j. ARMW/FRMW 数据报语义与 WKC ==========\n");
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, net && slaves[0] && slaves[1] && slaves[2],
                    "ARMW/FRMW 用例：网段/3 台虚拟从站创建");
    if (!net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    for (i = 0; i < 3; ++i)
        XEtherCATVirtualSlave_setStationAddress(slaves[i], (uint16_t)(i + 1));

    /* FRMW：1 号读、2/3 号写 ⇒ 三台本地时间都等于 1 号的 500。 */
    memset(payload, 0x11, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_FRMW, 1u,
                                                 (uint16_t)XEtherCATReg_DcSysTime,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 3u && XEtherCAT_readU32(reply) == 500u,
                    "FRMW: WKC=3（读 1 + 写 2），数据报读回 1 号的 0x0910=500");
    for (i = 0; i < 3; ++i) {
        local[i] = 0u;
        XETHERCAT_CHECK(pass, fail, xethercatTestDcReadSysTime(net, kSrcMac,
                                                              (uint16_t)(i + 1), &local[i]) &&
                    local[i] == 500u,
                    "FRMW 后三台 0x0910 都为 500（对应台）");
    }

    /* 中间一台不支持 DC：不参与 FRMW ⇒ WKC=2，只有 3 号被写。 */
    XEtherCATVirtualSlave_setDcCapable(slaves[1], false);
    XEtherCATVirtualSlave_adjustDcOffsetNs(slaves[1], 12345);
    t0 = XEtherCATSlaveDc_offsetNs(XEtherCATVirtualSlave_dc(slaves[1]));
    memset(payload, 0x22, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_FRMW, 1u,
                                                 (uint16_t)XEtherCATReg_DcSysTime,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 2u,
                    "不支持 DC 的从站不参与 FRMW：WKC=2（读 1 + 写 1）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_offsetNs(XEtherCATVirtualSlave_dc(slaves[1])) == t0,
                    "不支持 DC 的中间台未被 FRMW 写（本地偏移不变）");
    t0 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 3u, &t0) && t0 == 500u,
                    "参与 FRMW 的 3 号被写回 500");

    /* ARMW：线上 ADP=0 指向 1 号（网段逐跳 +1）；1 号读、2/3 号写 0x0910。
     * 2 号此前已被人为拨快（非 DC 段的 +12345 保留在偏移里，再 +7777）
     * ⇒ 读回 500 + 12345 + 7777；ARMW 后应回到 500（证明「多写」部分真的执行）。 */
    XEtherCATVirtualSlave_setDcCapable(slaves[1], true);
    XEtherCATVirtualSlave_adjustDcOffsetNs(slaves[1], 7777);
    t0 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &t0) &&
                    t0 == 500u + 12345u + 7777u,
                    "人为拨快 2 号（累计 +20122 ns）后读回 20622");
    memset(payload, 0x33, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_ARMW, 0u,
                                                 (uint16_t)XEtherCATReg_DcSysTime,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 3u && XEtherCAT_readU32(reply) == 500u,
                    "ARMW: WKC=3（读 1 + 写 2），数据报读回 1 号 0x0910=500");
    t0 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &t0) && t0 == 500u,
                    "ARMW 的写把 2 号本地时间拉回 500");

    /* ARMW 的边界：中间台不支持 DC → 不参与读多写 ⇒ WKC=2（读 1 + 写 1）。 */
    XEtherCATVirtualSlave_setDcCapable(slaves[1], false);
    memset(payload, 0x55, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_ARMW, 0u,
                                                 (uint16_t)XEtherCATReg_DcSysTime,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 2u,
                    "ARMW：不支持 DC 的中间台不参与（WKC=2）");
    XEtherCATVirtualSlave_setDcCapable(slaves[1], true);

    /* setDcReadFail：FPRD 0x0910 与 FRMW 寻址读都不执行且不计 WKC。 */
    XEtherCATVirtualSlave_setDcReadFail(slaves[0], true);
    {
        uint8_t buf[8];
        uint16_t w = 0xFFFFu;
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, 1u,
                                                (uint16_t)XEtherCATReg_DcSysTime,
                                                buf, 8u, &w) && w == 0u,
                        "setDcReadFail 打开：FPRD 0x0910 不计 WKC（WKC=0）");
    }
    memset(payload, 0x44, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_FRMW, 1u,
                                                 (uint16_t)XEtherCATReg_DcSysTime,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 2u && reply[0] == 0x44u,
                    "setDcReadFail 打开：FRMW 寻址读不执行（WKC=2、数据报保持种子）");
    XEtherCATVirtualSlave_setDcReadFail(slaves[0], false);
    t0 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &t0) && t0 == 500u,
                    "关掉 setDcReadFail 后 0x0910 读恢复正常（500）");

    /* FRMW 必须把数据报的 8 字节落到 ADO 指向的寄存器（不是硬编码 0x0910）：
     * 先把参考从站 0x0920 写成 0x1234，再用 FRMW(ADO=0x0920) 分发 ⇒ 参考从站
     * 读回 0x1234、其余从站把自己的 0x0920 直接存 0x1234（偏移直存语义）。
     * 若实现无视 ADO 硬写 0x0910（本地时间=写入值），其余从站的 0x0920 会变成
     * 0x1234 - 原始计数，读回不是 0x1234——本组断言红。 */
    memset(payload, 0, sizeof(payload));
    XEtherCAT_writeU32(payload, 0x1234u);
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_FPWR, 1u,
                                                 (uint16_t)XEtherCATReg_DcSysOffset,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 1u,
                    "把参考从站 0x0920 写成 0x1234");
    memset(payload, 0, sizeof(payload));
    memset(reply, 0, sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetDatagramFull(net, kSrcMac,
                                                 (uint8_t)XEtherCATCommand_FRMW, 1u,
                                                 (uint16_t)XEtherCATReg_DcSysOffset,
                                                 payload, 8u, reply, 8u, &wkc) &&
                    wkc == 3u && XEtherCAT_readU32(reply) == 0x1234u,
                    "FRMW(ADO=0x0920)：参考从站读回自己的 0x0920=0x1234");
    for (i = 1; i < 3; ++i) {
        uint8_t reg[8];
        memset(reg, 0, sizeof(reg));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysOffset,
                                                reg, 8u, &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(reg) == 0x1234u,
                        "FRMW 按 ADO 落寄存器：从站 0x0920 读回 0x1234（对应台）");
    }

    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    return (*fail == 0);
}

/**
 * @brief DC 用例 a/b/d：传播延时与系统时间偏移（线式逐跳时间模型）。
 * @details 时间推导（T0 = 0、Dc = 500、De = 20）：
 *            A(i) = (i + 1) × 500 + i × 20 → A(0)=500、A(1)=1020、A(2)=1540；
 *            R(2) = A(2) + 2 × 20 = 1580；
 *            R(1) = R(2) + 500 + 20 = 2100；
 *            R(0) = R(1) + 500 + 20 = 2620；
 *            1 号（父 0）：dt3 = R(0) - A(0) = 2120、dt1 = R(1) - A(1) = 1080，
 *                          pdelay = (2120 - 1080) / 2 = 520；
 *            2 号（父 1）：dt3 = R(1) - A(1) = 1080、dt1 = R(2) - A(2) = 40，
 *                          pdelay = (1080 - 40) / 2 + 520 = 1040；
 *            用例 d（1 号不支持 DC）：2 号的父节点仍是 0 号，dt3 = 2620 - 500 = 2120、
 *                          dt1 = 1580 - 1540 = 40 → (2120 - 40) / 2 = 1040。
 *          系统时间：主站把每台的 0x0920 写成 M - t1（64 位），本地时间随之为 M。
 */
static bool xethercatTestDcDelays(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF1u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x21u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x22u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x23u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint32_t expected[3] = { 0u, 520u, 1040u };
    uint64_t expectedRaw[3] = { 500u, 1020u, 1540u };
    bool dcAccepted = false;
    int i;

    XPrintf("========== 9a/9b. DC 传播延时与系统时间偏移（3 台一线） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC 用例：虚拟口/网段/3 台虚拟从站创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, &dcAccepted);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 用例：主站创建并启动");
    XETHERCAT_CHECK(pass, fail, dcAccepted,
                    "启动前 setDcEnabled(true) 受理（缺省已经是 true）");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_setDcEnabled(master, false),
                    "已启动后 setDcEnabled 返回 false（配置冻结）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "DC 轮后 3 台全部进入 OP");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveCount(master) == 3,
                    "DC 用例：发现 3 台从站");

    /* a. 0x0928 三台依次 0/520/1040，且 slaveInfo 记录同一值。 */
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        memset(&info, 0, sizeof(info));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysDelay, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == expected[i],
                        "0x0928 传播延时正确（0/520/1040 之对应项）");
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_slaveInfo(master, i, &info) &&
                        info.m_hasDc == 1u && info.m_dcDelayNs == (int32_t)expected[i],
                        "slaveInfo.m_hasDc=1 且 m_dcDelayNs 与 0x0928 一致");
    }

    /* b. 三台 0x0910 读回都等于主站参考时间 M。 */
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u &&
                        ((uint64_t)XEtherCAT_readU32(buf) |
                         ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32)) ==
                            g_xethercatDcClockNs,
                        "0x0910 系统时间读回 = M（三台任一）");
    }
    /* b2. 0x0918 是写 0x0900 那一帧锁存的原始本地时间（不含偏移、非实时系统时间）：
     *     三台应为 A(0)/A(1)/A(2) = 500/1020/1540。若把 0x0918 当实时系统时间读回，
     *     这里会读到 M（1e12）而不是原始计数，用例红——也证明主站写 M - t1 时
     *     t1 不是恒 0 的假值。 */
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTimeLatched, buf, 8u,
                                                &wkc) &&
                        wkc == 1u &&
                        ((uint64_t)XEtherCAT_readU32(buf) |
                         ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32)) == expectedRaw[i],
                        "0x0918 读回锁存的原始本地时间（500/1020/1540，不含偏移）");
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATVirtualSlave_dcLatchWrites(slaves[i]) == 1u,
                        "DC 轮对每台恰好锁存一次（0x0900 写 1 次）");
    }

    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 c：三台都不支持 DC → 跳过 DC 轮，0x0928/0x0910 都读回 0。 */
static bool xethercatTestDcNoCapable(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF2u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x31u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x32u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x33u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    bool capable[3] = { false, false, false };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    int i;

    XPrintf("========== 9c. DC：没有支持 DC 的从站 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "无 DC 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "无 DC 用例：照样进入 OP");
    if (!master) return false;
    for (i = 0; i < 3; ++i) {
        memset(&info, 0, sizeof(info));
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_slaveInfo(master, i, &info) && info.m_hasDc == 0u,
                        "slaveInfo.m_hasDc == 0（无 DC 支持）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysDelay, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == 0u,
                        "不支持 DC：0x0928 读回 0");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u &&
                        ((uint64_t)XEtherCAT_readU32(buf) |
                         ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32)) == 0u,
                        "不支持 DC：0x0910 读回 0");
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATVirtualSlave_dcLatchWrites(slaves[i]) == 0u,
                        "无 DC 支持时跳过 DC 轮（0x0900 一次都没写）");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 d：中间一台不支持 DC → 父节点跨过它，2 号传播延时仍等于 1040。 */
static bool xethercatTestDcMiddleNoCapable(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF3u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x41u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x42u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x43u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    bool capable[3] = { true, false, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint32_t expected[3] = { 0u, 0u, 1040u };

    XPrintf("========== 9d. DC：中间一台不支持 DC ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "中间无 DC 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "中间无 DC 用例：进入 OP");
    if (!master) return false;
    {
        int i;
        for (i = 0; i < 3; ++i) {
            memset(buf, 0, sizeof(buf));
            memset(&info, 0, sizeof(info));
            XETHERCAT_CHECK(pass, fail,
                            xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                    (uint16_t)XEtherCATReg_DcSysDelay, buf, 4u,
                                                    &wkc) &&
                            wkc == 1u && XEtherCAT_readU32(buf) == expected[i],
                            "0x0928：0 号=0、1 号（无 DC）=0、2 号=1040 之对应项");
            XETHERCAT_CHECK(pass, fail,
                            XEtherCATMaster_slaveInfo(master, i, &info) &&
                            info.m_hasDc == (capable[i] ? 1u : 0u),
                            "slaveInfo.m_hasDc 与能力一致（1 号为 0）");
        }
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 用例 e：ESI 声明 AssignActivate = #x300（无 CycleTimeSync0）→ SYNC0 用主站周期。
 */
static bool xethercatTestDcSyncEsi(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF4u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x51u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x52u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x53u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint64_t startNs;
    uint64_t localNs;
    uint32_t cycleNs = 2u * 1000000u;
    int i;

    XPrintf("========== 9e. DC：ESI 的 AssignActivate 激活 SYNC0 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC0 ESI 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    g_xethercatDcClockNs = 1000000000000ULL;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SYNC0 ESI 用例：主站创建");
    if (!master) return false;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    XETHERCAT_CHECK(pass, fail, g_esiDevice.m_setup.m_dcAssignActivate == 0x0300u,
                    "ESI 夹具 AssignActivate = #x300");
    XETHERCAT_CHECK(pass, fail, XEtherCATEsi_applyToMaster(master, &g_esiDevice, 1),
                    "ESI 自动配置写进主站（含 DC 同步设置）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u), "SYNC0 ESI 用例：启动");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "SYNC0 ESI 用例：进入 OP");
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSyncActivate, buf, 1u,
                                                &wkc) &&
                        wkc == 1u && buf[0] == 0x03u,
                        "0x0981 == 0x03（周期单元 + SYNC0）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync0Cycle, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == cycleNs,
                        "0x09A0 == cycleMs × 1000000（CycleTimeSync0 为 0 取主站周期）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync0StartTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u,
                        "0x0990 SYNC0 起始时间可读");
        startNs = (uint64_t)XEtherCAT_readU32(buf) |
                  ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u,
                        "0x0910 本地时间可读（激活时刻参照）");
        localNs = (uint64_t)XEtherCAT_readU32(buf) |
                  ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
        XETHERCAT_CHECK(pass, fail,
                        startNs > localNs + 100000000ULL &&
                        (startNs % (uint64_t)cycleNs) == 0u,
                        "0x0990 是周期整数倍、且严格大于「本地时间 + 100ms」（锁住 +T）");
        XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[i]) == 0u,
                        "未推进时间前 SYNC0 计数为 0");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 f：手工配置 SYNC0 + SYNC1（0x0700、2ms/4ms）→ 0x0981 == 0x07。 */
static bool xethercatTestDcSync1(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF5u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x61u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x62u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x63u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint64_t startNs;
    uint64_t localNs;
    int i;

    XPrintf("========== 9f. DC：手工配置 SYNC0 + SYNC1 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC1 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0700u;
    setup.m_dcCycle0Ns = 2000000u;
    setup.m_dcCycle1Ns = 4000000u;
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SYNC1 用例：进入 OP");
    if (!master) return false;
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSyncActivate, buf, 1u,
                                                &wkc) &&
                        wkc == 1u && buf[0] == 0x07u,
                        "0x0981 == 0x07（周期单元 + SYNC0 + SYNC1）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync0Cycle, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == 2000000u,
                        "0x09A0 == 2000000");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync1Cycle, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == 4000000u,
                        "0x09A4 == 4000000");
        /* 起始时间按 TrueCyclTime = ((4000000 / 2000000) + 1) × 2000000 = 6ms
         * 取整（SOEM ecx_dcsync01）；若误用 SYNC0 周期 2ms，% 6ms 不为 0。 */
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync0StartTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u,
                        "SYNC1 用例：0x0990 起始时间可读");
        startNs = (uint64_t)XEtherCAT_readU32(buf) |
                  ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u,
                        "SYNC1 用例：0x0910 本地时间可读");
        localNs = (uint64_t)XEtherCAT_readU32(buf) |
                  ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
        XETHERCAT_CHECK(pass, fail,
                        (startNs % 6000000ULL) == 0u &&
                        startNs > localNs + 100000000ULL,
                        "0x0990 按 TrueCyclTime(6ms) 取整且严格大于本地时间+100ms");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 g：AssignActivate = 0（不同步）→ 0x0981 读回 0。 */
static bool xethercatTestDcSyncOff(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF6u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x71u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x72u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x73u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    int i;

    XPrintf("========== 9g. DC：AssignActivate = 0（不同步） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "不同步用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup); /* 手工配置 AssignActivate 留 0。 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "不同步用例：进入 OP");
    if (!master) return false;
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSyncActivate, buf, 1u,
                                                &wkc) &&
                        wkc == 1u && buf[0] == 0x00u,
                        "0x0981 读回 0（不同步）");
        XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[i]) == 0u &&
                        XEtherCATVirtualSlave_sync1Count(slaves[i]) == 0u,
                        "未激活时 SYNC0/SYNC1 计数都为 0");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 用例 h：SYNC0 脉冲计数惰性计算（推进网段时间 → 1 → 3）。
 * @details 起始时间 t 是整周期向上取整且 t > M；本地时间在时间冻结时为 M，
 *          故未推进前计数 0；推进 t - M 后本地时间 = t → 计数 1；
 *          再推进 2 × T → 计数 3。
 */
static bool xethercatTestDcSyncCount(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF7u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x81u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x82u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x83u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint64_t startNs;
    uint64_t localNs;
    uint32_t cycleNs = 2u * 1000000u;

    XPrintf("========== 9h. DC：SYNC0 脉冲计数（惰性计算） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC 计数用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u; /* SYNC0；CycleTimeSync0 = 0 → 主站周期 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SYNC 计数用例：进入 OP");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[0]) == 0u,
                    "时间冻结在 M：SYNC0 计数为 0");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSync0StartTime, buf, 8u,
                                            &wkc) &&
                    wkc == 1u,
                    "读出 0x0990 起始时间");
    startNs = (uint64_t)XEtherCAT_readU32(buf) |
              ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                            &wkc) &&
                    wkc == 1u,
                    "读出 0x0910 本地时间");
    localNs = (uint64_t)XEtherCAT_readU32(buf) |
              ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    XETHERCAT_CHECK(pass, fail,
                    localNs == g_xethercatDcClockNs &&
                    startNs > localNs + 100000000ULL,
                    "本地时间 = M 且起始时间严格大于「本地时间 + 100ms」（锁住 +T）");
    XEtherCATVirtualNetwork_advanceNs(net, startNs - g_xethercatDcClockNs);
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[0]) == 1u,
                    "推进到起始时间：SYNC0 计数 == 1");
    XEtherCATVirtualNetwork_advanceNs(net, 2u * (uint64_t)cycleNs);
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[0]) == 3u,
                    "再推进两个周期：SYNC0 计数 == 3");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync1Count(slaves[0]) == 0u,
                    "SYNC1 未激活：计数保持 0");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 边界：启动前 setDcEnabled(false) → 跳过整个 DC 轮，0x0910 保持原始计数。
 * @details 若主站无视开关仍跑 DC 轮，0x0910 会被写成 M（1e12），本用例即红。
 *          时间冻结在 0 时三台的原始计数 = 500 / 1020 / 1540。
 */
static bool xethercatTestDcDisabled(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF8u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint64_t expectedRaw[3] = { 500u, 1020u, 1540u };
    int i;

    XPrintf("========== 9g2. DC 总开关关闭（setDcEnabled(false)） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC 关闭用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 关闭用例：主站创建");
    if (!master) return false;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setSlaveSetups(master, &setup, 1),
                    "DC 关闭用例：配置设置");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setDcEnabled(master, false),
                    "启动前 setDcEnabled(false) 受理");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 2u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "DC 关闭用例：照样进入 OP");
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysDelay, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == 0u,
                        "DC 关闭：0x0928 未被写（0）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                                &wkc) &&
                        wkc == 1u &&
                        ((uint64_t)XEtherCAT_readU32(buf) |
                         ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32)) == expectedRaw[i],
                        "DC 关闭：0x0910 仍是原始计数（未被写成 M）");
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATVirtualSlave_dcLatchWrites(slaves[i]) == 0u,
                        "DC 关闭：0x0900 一次都没写（整轮跳过）");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 边界：SYNC1 是否生成只看 AssignActivate bit10，不看 CycleTimeSync1 非 0。
 * @details 配置 AssignActivate = #x300（只有 SYNC0 位）+ CycleTimeSync1 = 4ms：
 *          正确实现 0x0981 == 0x03 且不写 0x09A4（读回 0）；若按
 *          「CycleTimeSync1 非 0 就启用 SYNC1」实现，0x0981 会变 0x07、0x09A4 变
 *          4000000，本用例即红。
 */
static bool xethercatTestDcSync1BitGate(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xF9u };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    int i;

    XPrintf("========== 9g3. DC：SYNC1 只看 AssignActivate 位（不按周期非 0） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC1 位闸用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u; /* 只有 SYNC0 位 */
    setup.m_dcCycle0Ns = 2000000u;
    setup.m_dcCycle1Ns = 4000000u;      /* 非 0，但 SYNC1 位没置 → 不应写 0x09A4 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SYNC1 位闸用例：进入 OP");
    if (!master) return false;
    for (i = 0; i < 3; ++i) {
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSyncActivate, buf, 1u,
                                                &wkc) &&
                        wkc == 1u && buf[0] == 0x03u,
                        "0x0981 == 0x03（SYNC1 位没置，不激活 SYNC1）");
        memset(buf, 0, sizeof(buf));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestNetRegRead(net, kSrcMac, (uint16_t)(i + 1),
                                                (uint16_t)XEtherCATReg_DcSync1Cycle, buf, 4u,
                                                &wkc) &&
                        wkc == 1u && XEtherCAT_readU32(buf) == 0u,
                        "0x09A4 保持 0（CycleTimeSync1 非 0 也不启用 SYNC1）");
    }
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：三台对广播 DC 写的 WKC 都不计 → 重发两次后收口，文本取从站 0。
 */
static bool xethercatTestDcBroadcastFail(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;
    int i;

    XPrintf("========== 9j. DC：广播步骤无 WKC（重发后收口） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC 广播失败用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    for (i = 0; i < 3; ++i) XEtherCATVirtualSlave_setDcConfigFail(slaves[i], true);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 广播失败用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "广播写 WKC=0 后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                    "广播失败错误码 == XEtherCATError_Config");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_stats(master)->m_retries >= 2u,
                    "广播步骤先重发（至少 2 次）再收口");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 0") != NULL,
                    "广播失败文本的从站号取 0");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_dcLatchWrites(slaves[0]) == 0u,
                    "广播清零阶段就失败：0x0900 尚未写过");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：1 号对 0x0928 的定向 FPWR 整帧不应答 → 逐台事务超时收口。
 */
static bool xethercatTestDcSlaveTimeout(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;

    XPrintf("========== 9k. DC：逐台步骤事务超时 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC 超时用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    XEtherCATVirtualSlave_setDcDropWriteReg(slaves[1], (uint16_t)XEtherCATReg_DcSysDelay);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 超时用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "1 号 0x0928 无应答后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                    XEtherCATMaster_stats(master)->m_timeouts > 0u,
                    "逐台超时 → Config 且超时计数前进");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 1") != NULL && strstr(text, "超时") != NULL,
                    "超时文本带「从站 1」与「超时」");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：DC 轮成功、SYNC 激活写不计 WKC → 在 SYNC 阶段按 Config 收口。
 */
static bool xethercatTestDcSyncFail(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;

    XPrintf("========== 9l. DC：SYNC 激活阶段失败 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC 失败用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    XEtherCATVirtualSlave_setDcSyncFail(slaves[0], true);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u;
    setup.m_dcCycle0Ns = 2000000u;
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SYNC 失败用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "SYNC 激活写失败后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                    "SYNC 失败错误码 == XEtherCATError_Config");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 0") != NULL,
                    "SYNC 失败文本带「从站 0」");
    /* 证明失败发生在 SYNC 阶段而非 DC 轮：DC 轮已完成（锁存 1 次、1 号延时 520）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_dcLatchWrites(slaves[0]) == 1u &&
                    XEtherCATSlaveDc_delayNs(XEtherCATVirtualSlave_dc(slaves[1])) == 520,
                    "DC 轮已完成（SYNC 阶段才失败）");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：逐台 FPWR 的 WKC 为 2（期望 1）→ 「WKC 不符」分支收口。
 */
static bool xethercatTestDcWkcMismatch(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;

    XPrintf("========== 9m. DC：逐台写 WKC 不符 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC WKC 不符用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    XEtherCATVirtualSlave_setDcWriteWkcExtra(slaves[0], 1u);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC WKC 不符用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "逐台写 WKC=2 后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                    "WKC 不符错误码 == XEtherCATError_Config");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 0") != NULL && strstr(text, "WKC") != NULL,
                    "WKC 不符文本带「从站 0」与「WKC」");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 边界：SYNC1 激活但周期为 0 → 真机口径跟随 SYNC0（计数用 SYNC0 周期）。
 * @details 配置 #x0700 / Cycle0=2ms / Cycle1=0：0x09A4 写 0、0x0981=0x07；
 *          推进到起始时间后 sync0Count 与 sync1Count 都应为 1。若 sync1Count
 *          在周期 0 时直接返回 0（旧模型），sync1 那条红。
 */
static bool xethercatTestDcSync1ZeroCycle(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xFAu };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x01u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x02u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x03u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint64_t startNs;
    uint64_t localNs;

    XPrintf("========== 9n. DC：SYNC1 周期为 0 时跟随 SYNC0 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC1 零周期用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0700u;
    setup.m_dcCycle0Ns = 2000000u;
    setup.m_dcCycle1Ns = 0u; /* SYNC1 跟随 SYNC0 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SYNC1 零周期用例：进入 OP");
    if (!master) return false;
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSync1Cycle, buf, 4u,
                                            &wkc) &&
                    wkc == 1u && XEtherCAT_readU32(buf) == 0u,
                    "0x09A4 == 0（SYNC1 周期为 0）");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSyncActivate, buf, 1u,
                                            &wkc) &&
                    wkc == 1u && buf[0] == 0x07u,
                    "0x0981 == 0x07（SYNC1 仍激活）");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSync0StartTime, buf, 8u,
                                            &wkc) &&
                    wkc == 1u,
                    "读出 0x0990 起始时间");
    startNs = (uint64_t)XEtherCAT_readU32(buf) |
              ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                            &wkc) &&
                    wkc == 1u,
                    "读出 0x0910 本地时间");
    localNs = (uint64_t)XEtherCAT_readU32(buf) |
              ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    XETHERCAT_CHECK(pass, fail, startNs > localNs,
                    "起始时间大于本地时间");
    XEtherCATVirtualNetwork_advanceNs(net, startNs - localNs);
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[0]) == 1u,
                    "推进到起始时间：SYNC0 计数 == 1");
    XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync1Count(slaves[0]) == 1u,
                    "SYNC1 周期 0 跟随 SYNC0：计数 == 1");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：SYNC 激活写整帧不应答 → SYNC 阶段按事务超时收口。
 */
static bool xethercatTestDcSyncTimeout(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x11u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x12u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x13u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;

    XPrintf("========== 9o. DC：SYNC 激活事务超时 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "SYNC 超时用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    XEtherCATVirtualSlave_setDcDropWriteReg(slaves[0], (uint16_t)XEtherCATReg_DcSyncActivate);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u;
    setup.m_dcCycle0Ns = 2000000u;
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "SYNC 超时用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "SYNC 激活无应答后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                    XEtherCATMaster_stats(master)->m_timeouts > 0u,
                    "SYNC 超时 → Config 且超时计数前进");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 0") != NULL && strstr(text, "超时") != NULL,
                    "SYNC 超时文本带「从站 0」与「超时」");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_dcLatchWrites(slaves[0]) == 1u &&
                    XEtherCATSlaveDc_delayNs(XEtherCATVirtualSlave_dc(slaves[1])) == 520,
                    "DC 轮已完成（SYNC 超时才失败）");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 失败路径：广播测试写整帧无应答 → 广播步骤超时重发后按从站 0 收口。
 */
static bool xethercatTestDcBroadcastTimeout(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x21u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x22u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x23u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;
    int i;

    XPrintf("========== 9p. DC：广播步骤事务超时 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "广播超时用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    /* 三台都丢弃 BWR 0x0981 → 整帧无应答；其余广播写不受影响但第一帧就超时。 */
    for (i = 0; i < 3; ++i)
        XEtherCATVirtualSlave_setDcDropBroadcastReg(slaves[i],
                                                    (uint16_t)XEtherCATReg_DcSyncActivate);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "广播超时用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "广播写无应答后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config &&
                    XEtherCATMaster_stats(master)->m_timeouts >= 2u,
                    "广播超时 → Config 且至少超时 2 次（有重发）");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 0") != NULL && strstr(text, "超时") != NULL,
                    "广播超时文本带「从站 0」与「超时」");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 i：1 号从站 DC 配置写不计 WKC → 主站 Config 失败，文本带从站号。 */
static bool xethercatTestDcFail(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x91u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x92u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x93u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[3] = { true, true, true };
    const char* text;

    XPrintf("========== 9i. DC：从站配置失败（WKC 不符） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "DC 失败用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    XEtherCATVirtualSlave_setDcConfigFail(slaves[1], true);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL, "DC 失败用例：主站创建并启动");
    if (!master) return false;
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitError(master, 3000),
                    "1 号 DC 配置失败后主站进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error &&
                    XEtherCATMaster_lastError(master) == XEtherCATError_Config,
                    "错误码 == XEtherCATError_Config");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && strstr(text, "分布式时钟") != NULL &&
                    strstr(text, "从站 1") != NULL,
                    "错误文本含「分布式时钟」与「从站 1」");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 运行期 FRMW 同步总用例（施工单 4a/4b/4e/4f/4g）。
 * @details 3 台 DC 从站、假时钟冻结在 M=1e12、SYNC0 周期 2ms（AssignActivate=0x0300）。
 *          a) 进 OP 后周期帧带 FRMW：m_dcFrames > 0、dcRefSlave()==0；三台 0x0910
 *             相等只是配套检查——DC 轮进 OP 前已把每台的本地时间设成 M，即使
 *             FRMW 分发不工作它们也会相等；分发本身由 m_dcFrames>0、9j 的直接
 *             FRMW 数据报用例和下面的漂移补偿（b）证明；
 *          g) dcTime == 参考从站 0x0910 读回、dcOffset == dcTime − M；再把主站时钟源
 *             拨快 123456789 ns（网段仍冻结）⇒ dcOffset == −123456789，锁住减法
 *             本身（冻结时钟下 0 == 0 抓不到恒返回 0 的实现）；
 *          b) 1 号拨快 5000 ns 后读回比 0 号大 5000，pump 两周期后三台又一致
 *             （只有真的把参考时间写进 1 号的同一 ADO（0x0910）才会回来）；
 *          e) 参考从站 0x0910 读失败：FRMW WKC 少 1 → m_dcWkcErrors 增加、
 *             m_dcFrames 不增加、m_cycles 照常增长、主站仍是 OP；关掉后恢复；
 *          f) SYNC0 随网段时间推进：推到起始时间后三台计数 1，再推两个周期变 3
 *             （FRMW 让三台本地时间一起走）。
 */
static bool xethercatTestDcRuntime(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xFAu };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xC3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    bool capable[3] = { true, true, true };
    uint64_t local[3];
    uint64_t dcTime = 0u;
    int64_t dcOffset = 0;
    uint64_t dcFrames0;
    uint64_t dcErrors0;
    uint64_t cycles0;
    uint64_t startNs = 0u;
    uint64_t local0 = 0u;
    uint32_t cycleNs = 2u * 1000000u;
    uint8_t buf[8];
    uint16_t wkc = 0u;
    int i;

    XPrintf("========== 9k. DC 运行期 FRMW 同步（参考时钟/漂移补偿/时间 API） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "运行期 FRMW 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u; /* SYNC0；CycleTimeSync0 = 0 → 主站周期 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "运行期 FRMW 用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);

    /* a. 周期帧带 FRMW；三台 0x0910 相等。 */
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail, stats->m_dcFrames > 0u,
                    "进入 OP 后周期帧带 FRMW（m_dcFrames > 0）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcRefSlave(master) == 0,
                    "dcRefSlave() == 0（第一台支持 DC 的从站）");
    local[0] = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &local[0]) &&
                    local[0] == g_xethercatDcClockNs,
                    "参考从站 0x0910 读回 = M（FRMW 读成功）");
    for (i = 1; i < 3; ++i) {
        local[i] = 0u;
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestDcReadSysTime(net, kSrcMac, (uint16_t)(i + 1),
                                                   &local[i]) &&
                        local[i] == local[0],
                        "配套检查：FRMW 后从站 0x0910 与参考从站相等（对应台）");
    }

    /* g. DC 时间 API。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcTime(master, &dcTime),
                    "dcTime() 可用（有成功 FRMW 周期）");
    XETHERCAT_CHECK(pass, fail, dcTime == local[0],
                    "dcTime == 参考从站 0x0910 的读回值");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcOffset(master, &dcOffset),
                    "dcOffset() 可用");
    XETHERCAT_CHECK(pass, fail,
                    dcOffset == (int64_t)(dcTime - g_xethercatDcClockNs),
                    "dcOffset == 参考时钟时间 − 主站时钟源读数（冻结时 = dcTime − M）");

    /* g2. 冻结时钟下 dcOffset 恒 0，测不出减法本身；把主站时钟源拨快
     * 123456789 ns（网段仍冻结、参考从站本地时间不变）⇒ dcOffset 必须是
     * −123456789。若实现恒返回 0 或用了别的时钟读数，这里红。 */
    {
        uint64_t advanced = g_xethercatDcClockNs + 123456789ULL;
        uint64_t dcTime2 = 0u;
        int64_t dcOffset2 = 0;
        g_xethercatDcClockNs = advanced;
        xethercatTestPumpMs(10);
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_dcTime(master, &dcTime2) &&
                        dcTime2 == local[0],
                        "主站时钟源拨快后 dcTime 仍是参考从站本地时间（网段冻结）");
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_dcOffset(master, &dcOffset2) &&
                        dcOffset2 == (int64_t)(dcTime2 - advanced) &&
                        dcOffset2 == -123456789,
                        "dcOffset 真按「参考时间 − 主站时钟源读数」做减法（非 0）");
        g_xethercatDcClockNs = 1000000000000ULL;
        xethercatTestPumpMs(10);
    }

    /* b. 漂移补偿：1 号拨快 5000 ns → 先看到差值，pump 两个周期后又一致。 */
    XEtherCATVirtualSlave_adjustDcOffsetNs(slaves[1], 5000);
    local[1] = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &local[1]) &&
                    local[1] == local[0] + 5000u,
                    "拨快 1 号 5000 ns 后读回比 0 号大 5000");
    xethercatTestPumpMs(10); /* 2ms 周期 → 至少两个周期 */
    local[1] = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &local[1]) &&
                    local[1] == local[0],
                    "pump 两个周期后 1 号被 FRMW 拉回参考时间");
    local[2] = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 3u, &local[2]) &&
                    local[2] == local[0],
                    "漂移补偿后三台 0x0910 又一致");

    /* e. FRMW 失败不影响过程数据。 */
    dcErrors0 = stats->m_dcWkcErrors;
    dcFrames0 = stats->m_dcFrames;
    cycles0 = stats->m_cycles;
    XEtherCATVirtualSlave_setDcReadFail(slaves[0], true);
    xethercatTestPumpMs(20);
    XETHERCAT_CHECK(pass, fail, stats->m_dcWkcErrors > dcErrors0,
                    "参考从站读失败 → FRMW WKC 少 1 → m_dcWkcErrors 增加");
    XETHERCAT_CHECK(pass, fail, stats->m_dcFrames == dcFrames0,
                    "FRMW 失败周期不计 m_dcFrames");
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0,
                    "FRMW 失败时过程数据周期照常增长（m_cycles 增加）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master),
                    "FRMW 失败不进 Error，主站仍是 OP");
    XEtherCATVirtualSlave_setDcReadFail(slaves[0], false);
    dcErrors0 = stats->m_dcWkcErrors;
    dcFrames0 = stats->m_dcFrames;
    xethercatTestPumpMs(20);
    XETHERCAT_CHECK(pass, fail, stats->m_dcWkcErrors == dcErrors0,
                    "关掉读失败后 m_dcWkcErrors 不再增加");
    XETHERCAT_CHECK(pass, fail, stats->m_dcFrames > dcFrames0,
                    "关掉读失败后 FRMW 重新成功（m_dcFrames 增加）");

    /* f. SYNC0 随网段时间推进（三台本地时间由 FRMW 一起走）。 */
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSync0StartTime,
                                            buf, 8u, &wkc) && wkc == 1u,
                    "读出 0x0990 SYNC0 起始时间");
    startNs = (uint64_t)XEtherCAT_readU32(buf) |
              ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32);
    local0 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &local0) &&
                    local0 == g_xethercatDcClockNs,
                    "推进前参考从站本地时间仍是 M");
    XETHERCAT_CHECK(pass, fail,
                    startNs > local0 + 100000000ULL &&
                    (startNs % (uint64_t)cycleNs) == 0u,
                    "SYNC0 起始时间是周期整数倍且严格大于本地时间+100ms");
    XEtherCATVirtualNetwork_advanceNs(net, startNs - g_xethercatDcClockNs);
    xethercatTestPumpMs(10);
    for (i = 0; i < 3; ++i) {
        XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[i]) == 1u,
                        "推到起始时间后 SYNC0 计数 == 1（对应台）");
    }
    XEtherCATVirtualNetwork_advanceNs(net, 2u * (uint64_t)cycleNs);
    xethercatTestPumpMs(10);
    for (i = 0; i < 3; ++i) {
        XETHERCAT_CHECK(pass, fail, XEtherCATVirtualSlave_sync0Count(slaves[i]) == 3u,
                        "再推进两个周期后 SYNC0 计数 == 3（对应台，增加 2）");
    }

    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 c：没有 DC 从站 → 不出现 FRMW，DC 时间 API 全部不可用。 */
static bool xethercatTestDcRuntimeNoCapable(int* pass, int* fail)
{
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xD3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    bool capable[3] = { false, false, false };
    uint64_t ns = 1u;
    int64_t off = 1;
    uint64_t cycles0;

    XPrintf("========== 9l. DC 运行期：没有支持 DC 的从站 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "无 DC 运行期用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "无 DC 运行期用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    xethercatTestPumpMs(30);
    cycles0 = stats->m_cycles;
    XETHERCAT_CHECK(pass, fail, stats->m_dcFrames == 0u && stats->m_dcWkcErrors == 0u,
                    "没有 FRMW 周期（m_dcFrames/m_dcWkcErrors 都是 0）");
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_dcTime(master, &ns),
                    "dcTime() 返回 false");
    XETHERCAT_CHECK(pass, fail, ns == 1u, "dcTime() 失败时不写输出（保持调用方值）");
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_dcOffset(master, &off),
                    "dcOffset() 返回 false");
    XETHERCAT_CHECK(pass, fail, off == 1, "dcOffset() 失败时不写输出（保持调用方值）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcRefSlave(master) == -1,
                    "dcRefSlave() == -1");
    XETHERCAT_CHECK(pass, fail,
                    cycles0 > 0u && XEtherCATMaster_lastWkc(master) == 9u,
                    "周期照常运行且 lastWkc 仍是过程数据期望值 9");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 d：只有 1 号从站支持 DC → 参考从站 = 1，照样有 FRMW 周期。 */
static bool xethercatTestDcRuntimeRefOnly(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xFBu };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    bool capable[3] = { false, true, false };
    uint64_t local[3];
    int i;

    XPrintf("========== 9m. DC 运行期：只有 1 号从站支持 DC ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "单台 DC 用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 2u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "单台 DC 用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcRefSlave(master) == 1,
                    "dcRefSlave() == 1（第一台支持 DC 的是 1 号）");
    XETHERCAT_CHECK(pass, fail, stats->m_dcFrames > 0u,
                    "单台 DC 从站照样有 FRMW 周期（期望 WKC=1）");
    XETHERCAT_CHECK(pass, fail, stats->m_dcWkcErrors == 0u,
                    "单台 DC 从站 FRMW WKC 无误差");
    for (i = 0; i < 3; ++i) {
        local[i] = 1u;
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestDcReadSysTime(net, kSrcMac, (uint16_t)(i + 1),
                                                   &local[i]),
                        "0x0910 可读（对应台）");
        if (i == 1) {
            XETHERCAT_CHECK(pass, fail, local[i] == g_xethercatDcClockNs,
                            "1 号（参考时钟）本地时间 = M");
        } else {
            XETHERCAT_CHECK(pass, fail, local[i] == 0u,
                            "不支持 DC 的台 0x0910 读回 0（对应台）");
        }
    }
    XETHERCAT_CHECK(pass, fail,
                    stats->m_cycles > 0u && XEtherCATMaster_lastWkc(master) == 9u,
                    "过程数据周期照常运行，lastWkc 仍是 9");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 9n 辅助：注入「数量对、命令或索引错」的两数据报帧。
 * @details 第 1 个数据报是与在途周期帧一致的 LRW（命令/索引正确、WKC 手工填成
 *          过程数据期望值）；第 2 个数据报按 wrongCommand 取：
 *          - true：命令错（APRD、索引正确）——删掉命令比对才会被当成成功；
 *          - false：命令对（FRMW）、索引错——删掉索引比对才会被当成成功。
 *          正确实现按整帧失败：周期错误 +1、成功周期不增。若 XEtherCATMaster.c
 *          的命令/索引比对整段缺失，第 1 个 LRW 会被当成功 ⇒ m_cycles 增加、本断言红。
 * @return 抓到在途帧并注入 true；抓不到 false。
 */
static bool xethercatTestDcInjectWrongCommandOrIndex(XEtherCATMaster* master,
                                                     XEtherCATPort* vport,
                                                     const uint8_t* srcMac,
                                                     bool wrongCommand,
                                                     int* pass, int* fail)
{
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t data[XETHERCAT_MAX_IMAGE_BYTES * 2u];
    uint8_t second[8];
    uint32_t frameLen = 0u;
    uint16_t len;
    uint8_t secondCmd;
    uint8_t secondIndex;
    uint64_t errors0;
    uint64_t cycles0;
    int waited = 0;

    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
    while (waited < 100 && !XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_cycleInFlight(master) &&
                    master->m_cycleDgCount == 3u,
                    wrongCommand ? "抓到带 FRMW + AL 状态轮转读的周期帧在途（命令错用例）"
                                 : "抓到带 FRMW + AL 状态轮转读的周期帧在途（索引错用例）");
    if (!XEtherCATMaster_cycleInFlight(master) || master->m_cycleDgCount != 3u) {
        XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
        return false;
    }
    len = (uint16_t)(XEtherCATMaster_outputBytes(master) +
                     XEtherCATMaster_inputBytes(master));
    if (len == 0u || len > sizeof(data)) {
        XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
        return false;
    }
    secondCmd = wrongCommand ? (uint8_t)XEtherCATCommand_APRD
                             : (uint8_t)XEtherCATCommand_FRMW;
    secondIndex = wrongCommand ? master->m_cycleIndex[1]
                               : (uint8_t)(master->m_cycleIndex[1] + 1u);
    memset(data, 0, sizeof(data));
    memset(second, 0, sizeof(second));
    memset(frame, 0, sizeof(frame));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                               NULL, srcMac) &&
                    XEtherCATFrameBuilder_addDatagram(&builder,
                                                      master->m_cycleCmd[0],
                                                      master->m_cycleIndex[0],
                                                      0u, 0u, data, len, NULL) &&
                    (wrongCommand
                         ? XEtherCATFrameBuilder_addDatagram(&builder, secondCmd,
                                                             secondIndex, 0u,
                                                             (uint16_t)XEtherCATReg_DcSysTime,
                                                             NULL, 8u, NULL)
                         : XEtherCATFrameBuilder_addDatagram(&builder, secondCmd,
                                                             secondIndex, 0u,
                                                             (uint16_t)XEtherCATReg_DcSysTime,
                                                             second, 8u, NULL)) &&
                    /* 第 3 个是 AL 状态轮转读（命令/索引与主站记录一致）：数量
                     * 对齐后，失败只能来自第 2 个的命令/索引不符。 */
                    XEtherCATFrameBuilder_addDatagram(&builder,
                                                      master->m_cycleCmd[2],
                                                      master->m_cycleIndex[2],
                                                      0u,
                                                      (uint16_t)XEtherCATReg_AlStatus,
                                                      NULL, 6u, NULL) &&
                    XEtherCATFrameBuilder_finish(&builder, &frameLen),
                    wrongCommand ? "构造三数据报帧：LRW 正确 + 第 2 个命令错 + AL 读正确"
                                 : "构造三数据报帧：LRW 正确 + 第 2 个索引错 + AL 读正确");
    /* 第 1 个数据报的 WKC 在「Ethernet 头 + 帧头 + 第 1 个数据报头 + 数据」之后。 */
    XEtherCAT_writeU16(frame + XETHERCAT_ETH_HEADER_LEN +
                       XETHERCAT_FRAME_HEADER_LEN +
                       XETHERCAT_DATAGRAM_HEADER_LEN + len,
                       master->m_expectedWkc);
    errors0 = XEtherCATMaster_stats(master)->m_cycleErrors;
    cycles0 = XEtherCATMaster_stats(master)->m_cycles;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATPortVirtual_injectFrame((XEtherCATPortVirtual*)vport,
                                                     frame, frameLen),
                    "注入数量对、命令/索引错的两数据报帧");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_stats(master)->m_cycleErrors == errors0 + 1u &&
                    XEtherCATMaster_stats(master)->m_cycles == cycles0,
                    wrongCommand ? "数量对但第 2 个命令错 → 整帧失败（不计成功周期）"
                                 : "数量与命令对但第 2 个索引错 → 整帧失败（不计成功周期）");
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
    return true;
}

/* ==================== 运行期健壮性（AL 状态监视 / 寄存器读写 / 错误计数器 /
 *                        看门狗 / 掉线恢复） ==================== */

/** @brief 连接信号用的计数槽（单线程测试，文件级静态即可）。 */
static int g_xethercatSlaveStateSignalCount;
static void xethercatTestOnSlaveStateChanged(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++g_xethercatSlaveStateSignalCount;
}

/** @brief stateChanged 记录槽：发生过的状态与「是否见过 Error」。 */
static int g_xethercatStateRecord[8];
static int g_xethercatStateRecordCount;
static int g_xethercatStateSeenError;

static void xethercatTestOnStateChangedRecord(XObject* sender, XVarList* args)
{
    int state;
    (void)args;
    state = (int)XEtherCATMaster_state((XEtherCATMaster*)sender);
    if (g_xethercatStateRecordCount <
        (int)(sizeof(g_xethercatStateRecord) / sizeof(g_xethercatStateRecord[0])))
        g_xethercatStateRecord[g_xethercatStateRecordCount++] = state;
    if (state == (int)XEtherCATMasterState_Error) g_xethercatStateSeenError = 1;
}

/** @brief 寄存器完成信号记录槽（施工单要求完成经 regCompleted_signal）。 */
static int g_xethercatRegCompletedCount;
static uint32_t g_xethercatRegCompletedReqId;
static int g_xethercatRegCompletedStatus;
static void xethercatTestOnRegCompleted(XObject* sender, XVarList* args)
{
    XEtherCATRegResult r;
    (void)args;
    ++g_xethercatRegCompletedCount;
    if (XEtherCATMaster_lastRegResult((XEtherCATMaster*)sender, &r)) {
        g_xethercatRegCompletedReqId = r.m_reqId;
        g_xethercatRegCompletedStatus = r.m_status;
    }
}

/** @brief 等一次异步寄存器读写完成（按 reqId 归属）；超时返回 false。 */
static bool xethercatTestWaitReg(XEtherCATMaster* master, uint32_t reqId,
                                 XEtherCATRegResult* out, int timeoutMs)
{
    int waited = 0;
    XEtherCATRegResult tmp;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_lastRegResult(master, &tmp) && tmp.m_reqId == reqId) {
            if (out) *out = tmp;
            return true;
        }
    }
    return false;
}

/** @brief 按统一定义接线 N 台（Dc=500ns、De=20ns、网段时间冻结在 0）。 */
static void xethercatTestWireN(XEtherCATVirtualNetwork* net, XEtherCATVirtualSlave* slaves[],
                               const uint8_t macs[][6], int count, const bool* capable)
{
    int i;
    XEtherCATVirtualNetwork_setNodeCount(net, (uint16_t)count);
    XEtherCATVirtualNetwork_setHopDelayNs(net, 500u);
    XEtherCATVirtualNetwork_setEscDelayNs(net, 20u);
    XEtherCATVirtualNetwork_setTimeNs(net, 0u);
    for (i = 0; i < count; ++i) {
        XEtherCATVirtualSlave_setPosition(slaves[i], (uint16_t)i);
        XEtherCATVirtualSlave_setMac(slaves[i], macs[i]);
        XEtherCATVirtualSlave_setDcCapable(slaves[i], capable[i]);
        XEtherCATVirtualNetwork_setNode(net, (uint16_t)i,
                                        XEtherCATVirtualSlave_exchange, slaves[i]);
        XEtherCATVirtualNetwork_bindClock(net, slaves[i]);
    }
}

/** @brief 挂虚拟口、建主站、注入假时钟与配置并启动（DC 开关可指定）；失败 NULL。 */
static XEtherCATMaster* xethercatTestStartNetEx(XEtherCATPort* vport,
                                                XEtherCATVirtualNetwork* net,
                                                const XEtherCATSlaveSetup* setup,
                                                uint32_t cycleMs, bool dcEnabled)
{
    XEtherCATMaster* master;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    if (!master) return NULL;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    (void)XEtherCATMaster_setDcEnabled(master, dcEnabled);
    if (!XEtherCATMaster_setSlaveSetups(master, setup, 1)) {
        XClassDelete(master);
        return NULL;
    }
    if (!XEtherCATMaster_start(master, cycleMs)) {
        XClassDelete(master);
        return NULL;
    }
    return master;
}

/**
 * @brief 用例 a~e：周期帧轮转读 AL 状态、掉到 SAFEOP 的收口、手动恢复、
 *        自动恢复与恢复的受理条件。
 */
static bool xethercatTestRobustMonitorRecover(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xA1u };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    XEtherCATRegResult reg;
    const XEtherCATMasterStats* stats;
    bool capable[2] = { true, true };
    uint8_t state = 0xFFu;
    uint16_t code = 0xFFFFu;
    uint64_t cycles0;
    uint64_t poll0;
    uint64_t recover0;
    uint64_t t0 = 0u;
    uint64_t t1 = 0u;
    int signals0;
    int waited;

    XPrintf("========== 10a. AL 状态监视 + 掉线恢复（2 台一线） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "状态监视用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, true);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "状态监视用例：进入 OP");
    if (!master) return false;
    (void)XObject_connect_2((XObject*)master,
                            XSignal(XEtherCATMaster_slaveStateChanged_signal),
                            xethercatTestOnSlaveStateChanged);
    (void)XObject_connect_2((XObject*)master,
                            XSignal(XEtherCATMaster_stateChanged_signal),
                            xethercatTestOnStateChangedRecord);
    stats = XEtherCATMaster_stats(master);

    /* a. 轮转读：2 台都读到 OP / 状态码 0；没有轮读失败。 */
    xethercatTestPumpMs(60);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > 0u, "周期计数前进（状态监视用例）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 0, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op && code == 0u,
                    "slaveState(0) == OP / 状态码 0");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op && code == 0u,
                    "slaveState(1) == OP / 状态码 0");
    XETHERCAT_CHECK(pass, fail, stats->m_pollErrors == 0u,
                    "正常周期里 AL 状态轮读失败计数为 0");
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_slaveState(master, 2, &state, &code),
                    "越界从站下标 slaveState 返回 false");

    /* a2. 某台不应答轮读（站地址被清零但 LRW 照常）→ 状态记为未知 + m_pollErrors++。 */
    poll0 = stats->m_pollErrors;
    signals0 = g_xethercatSlaveStateSignalCount;
    XEtherCATVirtualSlave_setStationAddress(slaves[1], 0u);
    waited = 0;
    while (waited < 500 && stats->m_pollErrors == poll0) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, stats->m_pollErrors > poll0,
                    "从站不应答轮读 → m_pollErrors 增加");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == 0u && code == 0u,
                    "轮读失败 → slaveState(1) 记为未知（状态 0 / 状态码 0）");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatSlaveStateSignalCount > signals0,
                    "状态变化发 slaveStateChanged 信号（未知状态）");
    XEtherCATVirtualSlave_setStationAddress(slaves[1], 2u);
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op && code == 0u,
                    "站地址恢复后 slaveState(1) 回到 OP");

    /* b. 掉到 SAFEOP：先通知、后按连续失败收口（文本带从站号与状态码）。 */
    signals0 = g_xethercatSlaveStateSignalCount;
    XEtherCATVirtualSlave_forceAlState(slaves[1], XEtherCATState_SafeOp, 0x001Au);
    waited = 0;
    while (waited < 500) {
        xethercatTestPumpMs(1);
        ++waited;
        if (XEtherCATMaster_slaveState(master, 1, &state, &code) &&
            state == (uint8_t)XEtherCATState_SafeOp && code == 0x001Au)
            break;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_SafeOp && code == 0x001Au,
                    "slaveState(1) 读到 SAFEOP / 状态码 0x001A");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatSlaveStateSignalCount > signals0,
                    "离开 OP 时发 slaveStateChanged 信号");
    waited = 0;
    while (waited < 2000 &&
           XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "WKC 连续失败达上限 → 进入 Error");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastError(master) == XEtherCATError_WorkingCounter,
                    "离开 OP 的错误码 == WorkingCounter");
    XETHERCAT_CHECK(pass, fail,
                    strstr(XEtherCATMaster_lastErrorText(master), "从站 1") != NULL &&
                    strstr(XEtherCATMaster_lastErrorText(master), "0x001A") != NULL,
                    "错误文本含从站号与状态码（从站 1 / 0x001A）");
    /* 订正 7：Error 态仍受理只读寄存器请求（事后诊断）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, (uint16_t)XEtherCATReg_AlStatus,
                                             6u, 61u, 200u),
                    "Error 态受理只读 readRegs");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 61u, &reg, 1000),
                    "Error 态 readRegs 完成");
    XETHERCAT_CHECK(pass, fail, reg.m_status == 0 && reg.m_len == 6u,
                    "Error 态 readRegs 成功读回 6 字节");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_writeRegs(master, 0, 0x0012u, (const uint8_t*)"\x00\x00",
                                               2u, 62u, 200u),
                    "Error 态 writeRegs 返回 false（只放行只读）");
    /* 恢复入口必须把「一条在途 + 一条排队」的只读请求整条以超时收口：若收口
     * 时又启动下一条，新发的 REG_RW 帧会被恢复状态机的 AL 轮读逻辑吃掉，
     * 请求永不完成、m_regActive 卡 1，恢复后周期帧全被挡（本块与后面
     * 「m_cycles 比恢复前增长」一起变红）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, (uint16_t)XEtherCATReg_AlStatus,
                                             6u, 63u, 200u) &&
                    XEtherCATMaster_readRegs(master, 0, (uint16_t)XEtherCATReg_Type,
                                             4u, 64u, 200u),
                    "Error 态连续两条只读请求（一条在途、一条排队）");

    /* c. 对 1 号模拟断电重启（寄存器清零/站地址清零）后恢复。 */
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveInfo(master, 1, &info),
                    "恢复前取 1 号从站信息");
    XEtherCATVirtualSlave_reset(slaves[1]);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_state(slaves[1]) == (uint8_t)XEtherCATState_Init &&
                    slaves[1]->m_stationAddress == 0u &&
                    slaves[1]->m_eepromCfg == 0u,
                    "reset 后回 INIT / 站地址清零 / EEPROM 归主站");
    recover0 = stats->m_recovers;
    cycles0 = stats->m_cycles;
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_recover(master),
                    "Error 态受理 recover");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastRegResult(master, &reg) &&
                    reg.m_reqId == 64u && reg.m_status == (int)XEtherCATError_Timeout,
                    "恢复入口把在途/排队的只读请求以超时收口（reqId 64/Timeout）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "恢复后 3 秒内回到 Operational");
    XETHERCAT_CHECK(pass, fail, stats->m_recovers == recover0,
                    "手动恢复不计入 m_recovers");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op,
                    "恢复后 slaveState(1) == OP");
    XETHERCAT_CHECK(pass, fail, slaves[1]->m_stationAddress == 2u,
                    "恢复后站地址写回 2");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATVirtualSlave_eepromConfigAtPreop(slaves[1]) == 1u,
                    "恢复序列在请求 PREOP 前把 EEPROM 交还 PDI（0x0500=1）");
    /* 恢复重做了 DC：读回系统时间等于参考时钟（此时还没发第一个带 FRMW 的周期帧），
     * 传播延时等于启动期算出的值。 */
    t0 = 0u;
    t1 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &t0) &&
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &t1) &&
                    t1 == t0 && t1 == g_xethercatDcClockNs,
                    "恢复重写 0x0920：1 号系统时间等于参考时钟（= M）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveDc_delayNs(XEtherCATVirtualSlave_dc(slaves[1])) == info.m_dcDelayNs &&
                    XEtherCATSlaveDc_delayNs(XEtherCATVirtualSlave_dc(slaves[1])) != 0,
                    "恢复重写 0x0928 传播延时（等于启动期算出的值，非 0）");
    xethercatTestPumpMs(60);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0,
                    "恢复后周期重新跑起来（m_cycles 比恢复前增长）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastWkc(master) == master->m_expectedWkc,
                    "恢复后 lastWkc 等于期望值");

    /* d. 受理条件：Operational 态调用 recover 返回 false。 */
    XETHERCAT_CHECK(pass, fail, !XEtherCATMaster_recover(master),
                    "Operational 态 recover 返回 false");

    /* e. 自动恢复：周期失败不进 Error，恢复成功后 m_recovers +1、无 Error 状态。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setAutoRecover(master, true),
                    "受理 setAutoRecover(true)");
    recover0 = stats->m_recovers;
    g_xethercatStateRecordCount = 0;
    g_xethercatStateSeenError = 0;
    signals0 = g_xethercatSlaveStateSignalCount;
    XEtherCATVirtualSlave_forceAlState(slaves[1], XEtherCATState_SafeOp, 0x001Au);
    waited = 0;
    while (waited < 3000) {
        xethercatTestPumpMs(1);
        ++waited;
        if (stats->m_recovers > recover0 &&
            XEtherCATMaster_state(master) == XEtherCATMasterState_Operational)
            break;
    }
    XETHERCAT_CHECK(pass, fail,
                    stats->m_recovers == recover0 + 1u,
                    "自动恢复一次 → m_recovers +1");
    XETHERCAT_CHECK(pass, fail, !g_xethercatStateSeenError,
                    "自动恢复全程没有出现 Error 状态");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Operational,
                    "自动恢复后主站仍是 Operational");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op,
                    "自动恢复后 slaveState(1) == OP");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatSlaveStateSignalCount > signals0,
                    "自动恢复期间状态变化照常发信号");
    cycles0 = stats->m_cycles;
    xethercatTestPumpMs(50);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0 &&
                    XEtherCATMaster_lastWkc(master) == master->m_expectedWkc,
                    "自动恢复后周期继续、lastWkc 等于期望值");

    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 用例 f/g：异步寄存器读写（readRegs/writeRegs）与错误计数器便捷读。
 */
static bool xethercatTestRobustRegsCounters(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xA4u };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA5u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA6u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATRegResult reg;
    XEtherCATErrorCounters counters;
    const XEtherCATMasterStats* stats;
    bool capable[2] = { true, true };
    uint8_t alias[2];
    uint8_t raw[20];
    uint16_t wkc = 0u;
    int waited;

    XPrintf("========== 10b. 异步寄存器读写 + 错误计数器 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "寄存器读写用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, false);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "寄存器读写用例：进入 OP");
    if (!master) return false;
    (void)XObject_connect_2((XObject*)master,
                            XSignal(XEtherCATMaster_regCompleted_signal),
                            xethercatTestOnRegCompleted);
    stats = XEtherCATMaster_stats(master);

    /* f1. 读 0x0000 起 4 字节（类型寄存器首字节 0x08）。 */
    g_xethercatRegCompletedCount = 0;
    g_xethercatRegCompletedReqId = 0u;
    g_xethercatRegCompletedStatus = -1;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0000u, 4u, 101u, 200u),
                    "readRegs 0x0000 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 101u, &reg, 1000),
                    "readRegs 0x0000 完成");
    XETHERCAT_CHECK(pass, fail,
                    reg.m_status == 0 && reg.m_len == 4u && reg.m_data[0] == 0x08u &&
                    reg.m_slaveIndex == 0u && reg.m_ado == 0u && reg.m_isWrite == 0u,
                    "readRegs 结果：status 0 / 4 字节 / 首字节 0x08 / 归属字段正确");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatRegCompletedCount == 1 &&
                    g_xethercatRegCompletedReqId == 101u &&
                    g_xethercatRegCompletedStatus == 0,
                    "完成经 regCompleted_signal 通知（reqId 101 / status 0）");

    /* f2. 写 0x0012 别名再读回相等。 */
    alias[0] = 0x5Au;
    alias[1] = 0xA5u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_writeRegs(master, 1, 0x0012u, alias, 2u, 102u, 200u),
                    "writeRegs 0x0012 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 102u, &reg, 1000),
                    "writeRegs 0x0012 完成");
    XETHERCAT_CHECK(pass, fail,
                    reg.m_status == 0 && reg.m_isWrite == 1u && reg.m_len == 2u &&
                    XEtherCAT_readU16(reg.m_data) == 0xA55Au,
                    "writeRegs 结果：status 0 / 写方向 / 数据副本往返");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 1, 0x0012u, 2u, 103u, 200u),
                    "readRegs 读回别名受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 103u, &reg, 1000),
                    "readRegs 读回别名完成");
    XETHERCAT_CHECK(pass, fail,
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 0xA55Au,
                    "写 0x0012 后再读回相等（0xA55A）");

    /* f3. 参数校验。 */
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_readRegs(master, 0, 0x0000u, 0u, 104u, 200u),
                    "readRegs len=0 拒绝");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_readRegs(master, 0, 0x0000u, 65u, 105u, 200u),
                    "readRegs len=65 拒绝");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_writeRegs(master, 0, 0x0012u, alias, 65u, 106u, 200u),
                    "writeRegs len=65 拒绝");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_writeRegs(master, 0, 0x0012u, NULL, 2u, 107u, 200u),
                    "writeRegs data=NULL 拒绝");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_readRegs(master, 2, 0x0000u, 2u, 108u, 200u),
                    "readRegs 越界从站下标拒绝");

    /* f4. 周期帧刚发出（在途）时调用也被受理，并最终完成（订正 7）。 */
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
    waited = 0;
    while (waited < 100 && !XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleInFlight(master),
                    "抓到周期帧在途（寄存器用例）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0000u, 4u, 109u, 200u),
                    "周期帧在途时 readRegs 仍被受理");
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 109u, &reg, 1500),
                    "在途受理的 readRegs 最终完成");
    XETHERCAT_CHECK(pass, fail, reg.m_status == 0 && reg.m_len == 4u,
                    "在途受理的 readRegs 结果正确");

    /* f5. WKC 不为 1 → WorkingCounter（目标从站不应答这次定向访问）。 */
    XEtherCATVirtualSlave_setStationAddress(slaves[1], 0u);
    {
        int regSignals0 = g_xethercatRegCompletedCount;
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_readRegs(master, 1, 0x0000u, 4u, 110u, 200u),
                        "WKC 不符场景 readRegs 受理");
        XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 110u, &reg, 1000),
                        "WKC 不符场景完成（不是挂住）");
        XETHERCAT_CHECK(pass, fail,
                        reg.m_status == (int)XEtherCATError_WorkingCounter,
                        "WKC 不为 1 → XEtherCATError_WorkingCounter");
        XETHERCAT_CHECK(pass, fail,
                        g_xethercatRegCompletedCount == regSignals0 + 1 &&
                        g_xethercatRegCompletedReqId == 110u &&
                        g_xethercatRegCompletedStatus == (int)XEtherCATError_WorkingCounter,
                        "失败完成也经 regCompleted 通知（reqId 110 / WorkingCounter）");
    }
    XEtherCATVirtualSlave_setStationAddress(slaves[1], 2u);
    xethercatTestPumpMs(30);

    /* f6. 超时 → Timeout（丢帧）。 */
    waited = 0;
    while (waited < 100 && XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XEtherCATPortVirtual_setDropCount((XEtherCATPortVirtual*)vport, 1u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0000u, 4u, 111u, 50u),
                    "超时场景 readRegs 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 111u, &reg, 1500),
                    "超时场景完成");
    XETHERCAT_CHECK(pass, fail,
                    reg.m_status == (int)XEtherCATError_Timeout,
                    "无应答 → XEtherCATError_Timeout");
    XEtherCATPortVirtual_setDropCount((XEtherCATPortVirtual*)vport, 0u);
    xethercatTestPumpMs(20);

    /* g. 错误计数器：按真实偏移注入原始字节，断言相邻项为 0。 */
    memset(raw, 0, sizeof(raw));
    raw[0x00] = 3u;      /* 0x0300：端口 0 无效帧 */
    raw[0x03] = 0x02u;   /* 0x0303：端口 1 接收错误 */
    raw[0x08] = 7u;      /* 0x0308：端口 0 转发接收错误 */
    raw[0x0C] = 5u;      /* 0x030C：ECAT 处理单元错误 */
    raw[0x0D] = 6u;      /* 0x030D：PDI 错误 */
    raw[0x0E] = 0x02u;   /* 0x030E:0x030F：PDI 错误码 = 0x0102 */
    raw[0x0F] = 0x01u;
    raw[0x10] = 9u;      /* 0x0310：端口 0 丢失链路 */
    XEtherCATVirtualSlave_setErrorCounters(slaves[0], raw);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_errorCounters(master, 0, 112u),
                    "errorCounters 便捷读受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 112u, &reg, 1000),
                    "errorCounters 便捷读完成");
    XETHERCAT_CHECK(pass, fail, reg.m_status == 0 && reg.m_len == 20u,
                    "errorCounters 读回 20 字节");
    memset(&counters, 0xFF, sizeof(counters));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastErrorCounters(master, 0, &counters),
                    "lastErrorCounters(0) 可用");
    XETHERCAT_CHECK(pass, fail,
                    counters.m_invalidFrames[0] == 3u &&
                    counters.m_rxError[1] == 0x02u &&
                    counters.m_fwdRxError[0] == 7u &&
                    counters.m_ecatError == 5u &&
                    counters.m_pdiError == 6u &&
                    counters.m_pdiErrorCode == 0x0102u &&
                    counters.m_lostLink[0] == 9u,
                    "错误计数器逐项：无效帧=3 / RX 错误[1]=2 / 转发[0]=7 / "
                    "EPU=5 / PDI=6 / PDI 码=0x0102 / 丢失链路[0]=9");
    XETHERCAT_CHECK(pass, fail,
                    counters.m_invalidFrames[1] == 0u &&
                    counters.m_invalidFrames[2] == 0u &&
                    counters.m_invalidFrames[3] == 0u &&
                    counters.m_rxError[0] == 0u &&
                    counters.m_rxError[2] == 0u &&
                    counters.m_rxError[3] == 0u &&
                    counters.m_fwdRxError[1] == 0u &&
                    counters.m_fwdRxError[2] == 0u &&
                    counters.m_fwdRxError[3] == 0u &&
                    counters.m_lostLink[1] == 0u &&
                    counters.m_lostLink[2] == 0u &&
                    counters.m_lostLink[3] == 0u,
                    "按真实偏移解码：相邻计数器项为 0（没有错位）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastErrorCounters(master, 1, &counters) == false,
                    "没读过的从站 lastErrorCounters 返回 false");
    /* 写 0x0300 起 20 字节任意值清整组计数器（真机 group-wise 清零口径），
     * 再读回全 0。 */
    memset(raw, 0, sizeof(raw));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_writeRegs(master, 0, 0x0300u, raw, 20u, 113u, 200u),
                    "写 0x0300 起 20 字节清零受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitReg(master, 113u, &reg, 1000),
                    "写 0x0300 清零完成");
    XETHERCAT_CHECK(pass, fail, reg.m_status == 0, "写 0x0300 成功");
    memset(raw, 0xFF, sizeof(raw));
    wkc = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u, 0x0300u, raw, 20u, &wkc) &&
                    wkc == 1u && raw[0] == 0u && raw[0x03] == 0u && raw[0x10] == 0u &&
                    raw[0x0C] == 0u && raw[0x0D] == 0u,
                    "写任意值清零错误计数器（读回 0）");

    /* 非 OP 态：只读/只写都拒绝。 */
    XEtherCATMaster_stop(master);
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_readRegs(master, 0, 0x0000u, 4u, 114u, 200u),
                    "非 OP 态 readRegs 返回 false");
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATMaster_writeRegs(master, 0, 0x0012u, alias, 2u, 115u, 200u),
                    "非 OP 态 writeRegs 返回 false");

    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 用例 h：看门狗配置（0x0410 = pdiMs × 10、0x0420 = smMs × 10、
 *        SM2 控制字节 bit6）；不配置时两个寄存器读回 0（虚拟从站缺省；
 *        真机复位值是 1000）。
 */
static bool xethercatTestRobustWatchdog(int* pass, int* fail)
{
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    XEtherCATRegResult reg;
    uint8_t sm2[8];

    XPrintf("========== 10c. 看门狗配置（0x0410/0x0420 + SM2 触发位） ==========\n");
    /* 配置了看门狗：sm=25ms → 0x0420=250；pdi=50ms → 0x0410=500。 */
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport != NULL && slave != NULL,
                    "看门狗用例：虚拟口/从站创建");
    if (!vport || !slave) return false;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "看门狗用例：主站创建");
    if (!master) {
        XEtherCATVirtualSlave_delete(slave);
        XClassDelete(vport);
        return false;
    }
    xethercatTestZsDioSetup(&setup);
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    (void)XEtherCATMaster_setDcEnabled(master, false);
    (void)XEtherCATMaster_setSlaveSetups(master, &setup, 1);
    XEtherCATMaster_setWatchdogMs(master, 25u, 50u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 5u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "看门狗用例：进入 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0410u, 2u, 201u, 200u) &&
                    xethercatTestWaitReg(master, 201u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 500u,
                    "0x0410 读回 pdiMs × 10（50ms → 500）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0420u, 2u, 202u, 200u) &&
                    xethercatTestWaitReg(master, 202u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 250u,
                    "0x0420 读回 smMs × 10（25ms → 250）");
    memset(sm2, 0, sizeof(sm2));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0810u, 8u, 203u, 200u) &&
                    xethercatTestWaitReg(master, 203u, &reg, 1000) &&
                    reg.m_status == 0 && reg.m_len == 8u &&
                    memcpy(sm2, reg.m_data, 8u) != NULL &&
                    (sm2[4] & 0x40u) != 0u,
                    "启用 SM 看门狗时 SM2 控制字节 bit6（0x0814）为 1");
    /* 配置过之后改回 0：下一次启动要把 0x0420 写成 0 关掉从站缺省看门狗，
     * SM2 控制字节也不再带触发位。 */
    XEtherCATMaster_stop(master);
    XEtherCATMaster_setWatchdogMs(master, 0u, 0u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 5u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "看门狗改回 0 后再启动进入 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0420u, 2u, 207u, 200u) &&
                    xethercatTestWaitReg(master, 207u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 0u,
                    "配置过之后改回 0 → 0x0420 写 0（关掉缺省看门狗）");
    memset(sm2, 0, sizeof(sm2));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0810u, 8u, 208u, 200u) &&
                    xethercatTestWaitReg(master, 208u, &reg, 1000) &&
                    reg.m_status == 0 && reg.m_len == 8u &&
                    memcpy(sm2, reg.m_data, 8u) != NULL &&
                    (sm2[4] & 0x40u) == 0u,
                    "看门狗改回 0 后 SM2 控制字节 bit6 为 0");
    XEtherCATMaster_stop(master);
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slave);
    XClassDelete(vport);

    /* 从未调用 setWatchdogMs：缺省一个寄存器都不写（从站照真实缺省 1000 保留）；
     * 显式调用 setWatchdogMs(0,0) 才是「关闭」，下一次启动写 0x0420 = 0。 */
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    if (!vport || !slave) {
        XETHERCAT_CHECK(pass, fail, false, "缺省不写看门狗用例：对象创建");
        if (slave) XEtherCATVirtualSlave_delete(slave);
        if (vport) XClassDelete(vport);
        return *fail == 0;
    }
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    slave->m_watchdogSm = 1000u; /* 模拟真机缺省 1000 拍（100ms） */
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "缺省不写看门狗用例：主站创建");
    if (!master) return *fail == 0;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    (void)XEtherCATMaster_setDcEnabled(master, false);
    (void)XEtherCATMaster_setSlaveSetups(master, &setup, 1);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 5u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "缺省不写看门狗用例：进入 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0410u, 2u, 204u, 200u) &&
                    xethercatTestWaitReg(master, 204u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 0u,
                    "未调用 setWatchdogMs：0x0410 保持虚拟从站缺省 0");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0420u, 2u, 205u, 200u) &&
                    xethercatTestWaitReg(master, 205u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 1000u,
                    "未调用 setWatchdogMs：0x0420 保持从站缺省 1000（缺省不写）");
    memset(sm2, 0, sizeof(sm2));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0810u, 8u, 206u, 200u) &&
                    xethercatTestWaitReg(master, 206u, &reg, 1000) &&
                    reg.m_status == 0 && reg.m_len == 8u &&
                    memcpy(sm2, reg.m_data, 8u) != NULL &&
                    (sm2[4] & 0x40u) == 0u,
                    "未调用 setWatchdogMs：SM2 控制字节 bit6 为 0");
    /* 显式 setWatchdogMs(0,0) = 关闭：下一次启动把从站缺省 1000 写成 0。 */
    XEtherCATMaster_stop(master);
    XEtherCATMaster_setWatchdogMs(master, 0u, 0u);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 5u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "显式关闭看门狗后再启动进入 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 0, 0x0420u, 2u, 209u, 200u) &&
                    xethercatTestWaitReg(master, 209u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 0u,
                    "显式 setWatchdogMs(0,0) → 0x0420 写 0（从站缺省 1000 被关闭）");
    XEtherCATMaster_stop(master);
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slave);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 用例 i：AL 状态码文本与错误计数器纯解码。 */
static bool xethercatTestRobustDiag(int* pass, int* fail)
{
    char textA[96];
    char textB[96];
    char textC[96];
    char textUnknown[96];
    char textTiny[4];
    uint8_t raw[20];
    uint8_t zeros[20];
    XEtherCATErrorCounters counters;

    XPrintf("========== 10d. AL 状态码文本 + 错误计数器纯解码 ==========\n");
    textA[0] = '\0';
    textB[0] = '\0';
    textC[0] = '\0';
    textUnknown[0] = '\0';
    textTiny[0] = '\0';
    XEtherCAT_alStatusText(0x001Au, textA, (uint32_t)sizeof(textA));
    XEtherCAT_alStatusText(0x001Du, textB, (uint32_t)sizeof(textB));
    XEtherCAT_alStatusText(0x0030u, textC, (uint32_t)sizeof(textC));
    XEtherCAT_alStatusText(0xFFFFu, textUnknown, (uint32_t)sizeof(textUnknown));
    XETHERCAT_CHECK(pass, fail,
                    textA[0] != '\0' && textB[0] != '\0' && textC[0] != '\0' &&
                    strcmp(textA, textB) != 0 && strcmp(textA, textC) != 0 &&
                    strcmp(textB, textC) != 0,
                    "0x001A / 0x001D / 0x0030 文本非空且互不相同");
    XETHERCAT_CHECK(pass, fail,
                    strstr(textUnknown, "未知状态码") != NULL,
                    "0xFFFF 的文本含「未知状态码」");
    XETHERCAT_CHECK(pass, fail,
                    strstr(textA, "Synchronization error") != NULL &&
                    strstr(textB, "Invalid output configuration") != NULL,
                    "文本逐条照 SOEM（0x001A/0x001D 原文）");
    {
        char t17[96];
        char t1B[96];
        char t51[96];
        t17[0] = '\0';
        t1B[0] = '\0';
        t51[0] = '\0';
        XEtherCAT_alStatusText(0x0017u, t17, (uint32_t)sizeof(t17));
        XEtherCAT_alStatusText(0x001Bu, t1B, (uint32_t)sizeof(t1B));
        XEtherCAT_alStatusText(0x0051u, t51, (uint32_t)sizeof(t51));
        XETHERCAT_CHECK(pass, fail,
                        strcmp(t17, "Invalid sync manager configuration") == 0 &&
                        strcmp(t1B, "Sync manager watchdog") == 0 &&
                        strcmp(t51, "EEPROM error") == 0,
                        "表内其余条目抽样照 SOEM（0x0017/0x001B/0x0051 原文）");
    }
    /* 容量过小时不越界、不崩溃；NULL 缓冲直接返回。 */
    XEtherCAT_alStatusText(0x001Au, textTiny, 1u);
    XETHERCAT_CHECK(pass, fail, textTiny[0] == '\0', "cap=1 时只写结尾 0（不越界）");
    XEtherCAT_alStatusText(0x001Au, NULL, 16u);

    /* 纯解码：全 0 → 全 0。 */
    memset(zeros, 0, sizeof(zeros));
    memset(&counters, 0xFF, sizeof(counters));
    XETHERCAT_CHECK(pass, fail, XEtherCAT_decodeErrorCounters(zeros, &counters),
                    "decode(全 0) 成功");
    XETHERCAT_CHECK(pass, fail,
                    counters.m_invalidFrames[0] == 0u && counters.m_invalidFrames[1] == 0u &&
                    counters.m_invalidFrames[2] == 0u && counters.m_invalidFrames[3] == 0u &&
                    counters.m_rxError[0] == 0u && counters.m_rxError[1] == 0u &&
                    counters.m_rxError[2] == 0u && counters.m_rxError[3] == 0u &&
                    counters.m_fwdRxError[0] == 0u && counters.m_fwdRxError[1] == 0u &&
                    counters.m_fwdRxError[2] == 0u && counters.m_fwdRxError[3] == 0u &&
                    counters.m_ecatError == 0u && counters.m_pdiError == 0u &&
                    counters.m_pdiErrorCode == 0u &&
                    counters.m_lostLink[0] == 0u && counters.m_lostLink[1] == 0u &&
                    counters.m_lostLink[2] == 0u && counters.m_lostLink[3] == 0u,
                    "decode(全 0) 所有项为 0");
    memset(raw, 0, sizeof(raw));
    raw[0x00] = 0xAAu;
    raw[0x02] = 0x01u;
    raw[0x03] = 0xBBu;
    raw[0x0E] = 0x34u;
    raw[0x0F] = 0x12u;
    memset(&counters, 0, sizeof(counters));
    XETHERCAT_CHECK(pass, fail, XEtherCAT_decodeErrorCounters(raw, &counters),
                    "decode(注入) 成功");
    XETHERCAT_CHECK(pass, fail,
                    counters.m_invalidFrames[0] == 0xAAu &&
                    counters.m_invalidFrames[1] == 0x01u &&
                    counters.m_rxError[1] == 0xBBu &&
                    counters.m_pdiErrorCode == 0x1234u &&
                    counters.m_rxError[0] == 0u,
                    "decode 按 0x0300+2p / 0x0301+2p / 0x030E 真实偏移取值");
    XETHERCAT_CHECK(pass, fail, !XEtherCAT_decodeErrorCounters(NULL, &counters),
                    "decode(NULL) 返回 false");
    (void)zeros;
    return (*fail == 0);
}

/**
 * @brief 订正 8 的自动恢复退避：forceAlState 持续置位时自动恢复有限次后进 Error。
 * @details 纯 CPU 循环里每次 pump 前都把 1 号从站强置回 SAFEOP（模拟「这台一直在
 *          掉」）：自动恢复要么被下一次强制打断、要么重配后又被强制带回 SAFEOP，
 *          最终按「同一从站窗口内次数超限」或「连续 3 次自动恢复失败」收口。
 */
static bool xethercatTestRobustAutoBackoff(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xA7u };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA8u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA9u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    bool capable[2] = { true, true };
    uint64_t recover0;
    int waited;

    XPrintf("========== 10e. 自动恢复退避（某台持续掉线 → 有限次数后进 Error） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "退避用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, true);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "退避用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setAutoRecover(master, true),
                    "退避用例：打开自动恢复");
    recover0 = stats->m_recovers;
    waited = 0;
    while (waited < 4000 && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        XEtherCATVirtualSlave_forceAlState(slaves[1], XEtherCATState_SafeOp, 0x001Au);
        xethercatTestPumpMs(2);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "持续掉线 → 自动恢复有限次后进 Error");
    XETHERCAT_CHECK(pass, fail,
                    stats->m_recovers > recover0 && stats->m_recovers <= 12u,
                    "m_recovers 有界（尝试过但没无限重试）");
    XETHERCAT_CHECK(pass, fail,
                    strstr(XEtherCATMaster_lastErrorText(master), "从站 1") != NULL ||
                    strstr(XEtherCATMaster_lastErrorText(master), "自动恢复") != NULL,
                    "退避收口文本带从站号或自动恢复说明");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/** @brief 订正 8：恢复期间开 50 ms 看门狗的从站掉线仍能恢复（看门狗寄存器被重写）。 */
static bool xethercatTestRobustRecoverWatchdog(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xAAu };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xABu },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xACu }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    bool capable[2] = { true, true };
    XEtherCATRegResult reg;
    int waited;

    XPrintf("========== 10f. 恢复期间开 50ms 看门狗的从站掉线仍能恢复 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "恢复+看门狗用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualNetwork_exchange, net);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(pass, fail, master != NULL, "恢复+看门狗用例：主站创建");
    if (!master) return false;
    XEtherCATMaster_setDcClock(master, xethercatTestDcClock, NULL);
    (void)XEtherCATMaster_setDcEnabled(master, true);
    (void)XEtherCATMaster_setSlaveSetups(master, &setup, 1);
    XEtherCATMaster_setWatchdogMs(master, 50u, 0u); /* SM 看门狗 50ms → 0x0420=500 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(master, 5u) &&
                    xethercatTestWaitOperational(master, 3000),
                    "恢复+看门狗用例：进入 OP");
    /* 1 号从站掉线（断电重启），主站进入 Error。 */
    XEtherCATVirtualSlave_reset(slaves[1]);
    waited = 0;
    while (waited < 2000 && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "1 号掉线 → 周期失败进 Error");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_recover(master),
                    "带 50ms 看门狗的从站掉线：recover 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "恢复成功（看门狗配置不挡恢复）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 1, 0x0420u, 2u, 211u, 200u) &&
                    xethercatTestWaitReg(master, 211u, &reg, 1000) &&
                    reg.m_status == 0 && XEtherCAT_readU16(reg.m_data) == 500u,
                    "恢复重写看门狗 0x0420（50ms → 500 拍）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readRegs(master, 1, 0x0814u, 1u, 212u, 200u) &&
                    xethercatTestWaitReg(master, 212u, &reg, 1000) &&
                    reg.m_status == 0 && (reg.m_data[0] & 0x40u) != 0u,
                    "恢复后 SM2 控制字节仍带看门狗触发位（0x0814 bit6）");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 订正 3：被恢复的从站本身就是参考时钟从站时，0x0920 = 主站时钟 − 其 0x0918。
 * @details reset 参考从站（0 号）→ 进 Error → recover；恢复完成后、第一个带 FRMW
 *          的周期帧之前直读：0 号 0x0910 == 主站时钟 M；pump 若干周期后 0 号与
 *          1 号 0x0910 都被 FRMW 拉回 M；参考台的 0x0928 不重写（保持 reset 后的 0）。
 *          若 i==m_dcRefSlave 分支错用「参考 0x0918 + 参考 0x0920」公式（参考台
 *          自己的 0x0920 已随 reset 清零），0 号 0x0910 会是 0 而不是 M，本用例红。
 */
static bool xethercatTestRobustRecoverRefClock(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xADu };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xAEu },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xAFu }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATSlaveInfo info;
    const XEtherCATMasterStats* stats;
    bool capable[2] = { true, true };
    uint64_t t0 = 0u;
    uint64_t t1 = 0u;
    uint64_t cycles0;
    uint8_t state = 0xFFu;
    uint16_t code = 0xFFFFu;
    uint8_t buf[4];
    uint16_t wkc = 0u;
    int waited;

    XPrintf("========== 10g. 恢复参考时钟从站（0x0920 = 主站时钟 − 自身 0x0918） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "参考时钟恢复用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, true);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "参考时钟恢复用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveInfo(master, 0, &info) &&
                    info.m_dcDelayNs == 0,
                    "参考时钟从站启动期传播延时为 0");
    XEtherCATVirtualSlave_reset(slaves[0]);
    waited = 0;
    while (waited < 2000 && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "参考时钟从站掉线 → 周期失败进 Error");
    cycles0 = stats->m_cycles;
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_recover(master),
                    "参考时钟从站掉线：recover 受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "参考时钟从站恢复成功（回到 Operational）");
    t0 = 0u;
    t1 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &t0) &&
                    t0 == g_xethercatDcClockNs,
                    "参考台自身恢复：0 号 0x0910 == 主站时钟 M（0x0920 = M − 其 0x0918）");
    /* 掉线期间的失败周期里 FRMW 已把 1 号写成参考台的旧值（0）；恢复后的
     * 第一个 FRMW 周期帧会把它拉回 M（与参考台一致）。 */
    xethercatTestPumpMs(20);
    t0 = 0u;
    t1 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestDcReadSysTime(net, kSrcMac, 1u, &t0) &&
                    xethercatTestDcReadSysTime(net, kSrcMac, 2u, &t1) &&
                    t0 == t1 && t0 == g_xethercatDcClockNs,
                    "参考台恢复后 FRMW 周期帧把 1 号拉回 M（0 号/1 号一致）");
    memset(buf, 0xFF, sizeof(buf));
    wkc = 0u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSysDelay,
                                            buf, 4u, &wkc) &&
                    wkc == 1u && XEtherCAT_readU32(buf) == 0u,
                    "参考台的 0x0928 不重写（保持 reset 后的 0）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_dcRefSlave(master) == 0,
                    "恢复后参考时钟从站仍是 0 号");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 0, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op && slaves[0]->m_stationAddress == 1u,
                    "恢复后 0 号站地址写回 1 / slaveState OP");
    xethercatTestPumpMs(50);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0 &&
                    XEtherCATMaster_lastWkc(master) == master->m_expectedWkc,
                    "参考台恢复后周期继续、lastWkc 等于期望值");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 评审 ① 的 SDO 同款路径：自动恢复入口恰有「排队的公开 SDO + 非空寄存器队列」。
 * @details 连续失败到 2 次时趁周期帧在途同时入队一条公开 SDO 与一条寄存器读
 *          （两条都排在周期帧后面，不启动）。第 3 个周期失败达上限 → 自动恢复；
 *          恢复入口会把寄存器队列以 Timeout 收口，此时若 SdoBeginNext 没被
 *          recoverActive 闸住，就会发出邮箱帧并被恢复状态机的 AL 轮读消费：
 *          m_sdoActive 卡 1 → 恢复后周期帧永久停摆、SDO 永不完成（本用例红）。
 *          正确实现：SDO 保持排队，恢复成功后第一个成功周期启动并完成；
 *          寄存器读以 Timeout 收口；m_cycles 恢复增长。
 */
static bool xethercatTestRobustRecoverSdoPending(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xB0u };
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB2u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    XEtherCATRegResult reg;
    XEtherCATSdoResult sdo;
    const XEtherCATMasterStats* stats;
    bool capable[2] = { true, true };
    uint64_t recover0;
    uint64_t cycles0;
    int waited;

    XPrintf("========== 10h. 自动恢复入口：排队的公开 SDO + 寄存器队列 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "SDO+寄存器恢复用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, true);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SDO+寄存器恢复用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setAutoRecover(master, true),
                    "SDO+寄存器恢复用例：打开自动恢复");
    XEtherCATVirtualSlave_forceAlState(slaves[1], XEtherCATState_SafeOp, 0x001Au);
    waited = 0;
    while (waited < 2000 && master->m_consecutiveErrors < 2u) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, master->m_consecutiveErrors == 2u,
                    "连续失败到 2 次（第 3 次前插入排队请求）");
    /* 趁周期帧在途把 SDO 与寄存器读都排进队（两者都不立即启动）。 */
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
    waited = 0;
    while (waited < 100 && !XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleInFlight(master),
                    "抓到第 3 个周期帧在途");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_sdoRead(master, 71u, 0x1018u, 1u, 500u) &&
                    XEtherCATMaster_readRegs(master, 0, 0x0000u, 4u, 72u, 500u),
                    "在途时入队公开 SDO(71) 与寄存器读(72)");
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
    recover0 = stats->m_recovers;
    waited = 0;
    while (waited < 3000) {
        xethercatTestPumpMs(1);
        ++waited;
        if (stats->m_recovers > recover0 &&
            XEtherCATMaster_state(master) == XEtherCATMasterState_Operational &&
            XEtherCATMaster_cycleCount(master) > 0u)
            break;
    }
    XETHERCAT_CHECK(pass, fail,
                    stats->m_recovers == recover0 + 1u,
                    "第 3 个周期失败触发一次自动恢复（m_recovers +1）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Operational,
                    "自动恢复后回到 Operational");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastRegResult(master, &reg) &&
                    reg.m_reqId == 72u && reg.m_status == (int)XEtherCATError_Timeout,
                    "恢复入口把排队的寄存器读以 Timeout 收口（72/Timeout）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestWaitSdo(master, 71u, &sdo, 3000),
                    "排队的公开 SDO 没有被恢复入口启动/消费，恢复后完成");
    XETHERCAT_CHECK(pass, fail,
                    sdo.m_status == 0 && sdo.m_len == 4u &&
                    XEtherCAT_readU32(sdo.m_data) == 0x00000B95u,
                    "SDO 完成且数据正确（0x1018:1 = 0x0B95）");
    XETHERCAT_CHECK(pass, fail, master->m_sdoActive == 0u,
                    "SDO 完成收口，m_sdoActive 不卡 1");
    cycles0 = stats->m_cycles;
    xethercatTestPumpMs(40);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0 &&
                    XEtherCATMaster_lastWkc(master) == master->m_expectedWkc,
                    "恢复后周期继续（m_cycles 增长、lastWkc 等于期望值）");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 自动恢复在 SYNC 阶段失败后的重试不得死锁（回归锁 RecoverFail 重试分支）。
 * @details 2 台都做 SYNC 激活（AssignActivate=0x0300）；进 OP 后 reset 1 号
 *          （它要重做 DC 轮与 SYNC 激活）并让它的 SYNC 配置写不计 WKC。
 *          自动恢复在 SYNC 阶段失败 → RecoverFail 的自动重试分支。若该分支
 *          只设 REC_RETRY 而不把 m_phase 从 SYNC 拉回 PHASE_RECOVER：
 *          延时到点时 timerEvent 的恢复分派闸（m_phase != SYNC）不成立，
 *          xethercatMasterStep 又没有 SYNC 分支 → 一帧都不发、m_recoverActive
 *          永久为 1、主站永远停在 Configuring，既不恢复也不进 Error。
 *          正确实现：每次重试回到轮读，最终按从站退避/连续失败上限进 Error；
 *          关掉 SYNC 失败后手动 recover 能回 OP 且周期继续增长。
 */
static bool xethercatTestRobustRecoverSyncRetry(int* pass, int* fail)
{
    static const uint8_t kMacs[2][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB3u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xB4u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[2];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    const char* text;
    bool capable[2] = { true, true };
    uint64_t recover0;
    uint64_t cycles0;
    uint8_t state = 0xFFu;
    uint16_t code = 0xFFFFu;
    int waited;

    XPrintf("========== 10i. 自动恢复在 SYNC 阶段失败后的重试（不死锁） ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail, vport && net && slaves[0] && slaves[1],
                    "SYNC 重试用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1]) return false;
    xethercatTestWireN(net, slaves, kMacs, 2, capable);
    xethercatTestZsDioSetup(&setup);
    setup.m_dcAssignActivate = 0x0300u; /* 两台都做 SYNC 激活。 */
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestStartNetEx(vport, net, &setup, 5u, true);
    XETHERCAT_CHECK(pass, fail,
                    master != NULL && xethercatTestWaitOperational(master, 3000),
                    "SYNC 重试用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_setAutoRecover(master, true),
                    "SYNC 重试用例：打开自动恢复");
    /* 1 号掉线（要重做 DC + SYNC），且恢复时 SYNC 激活写不计 WKC。 */
    XEtherCATVirtualSlave_reset(slaves[1]);
    XEtherCATVirtualSlave_setDcSyncFail(slaves[1], true);
    recover0 = stats->m_recovers;
    waited = 0;
    while (waited < 3000 && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "SYNC 阶段持续失败 → 自动恢复有限次后进 Error（不死锁在 Configuring）");
    XETHERCAT_CHECK(pass, fail,
                    stats->m_recovers > recover0 && stats->m_recovers <= recover0 + 4u,
                    "m_recovers 有界（Begin + 至多两次 Restart 后收口）");
    text = XEtherCATMaster_lastErrorText(master);
    XETHERCAT_CHECK(pass, fail,
                    text && text[0] != '\0' &&
                    (strstr(text, "恢复") != NULL || strstr(text, "从站") != NULL),
                    "错误文本非空且含「恢复」或「从站」");
    /* 收口证据：SetError 会清 m_recoverActive；若重试分支死锁，主站停在
     * Configuring（recover 只受理 state==Error）——所以「Error 态下 recover
     * 受理 + 随后能回 OP」在收口路径上是辅助证据（不是 m_recoverActive 的
     * 直接读数，本用例没有为此加查询 API）。 */
    XEtherCATVirtualSlave_setDcSyncFail(slaves[1], false);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_recover(master),
                    "关掉 SYNC 失败后 Error 态 recover 受理（收口证据）");
    XETHERCAT_CHECK(pass, fail, xethercatTestWaitOperational(master, 3000),
                    "手动恢复 3 秒内回到 Operational");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveState(master, 1, &state, &code) &&
                    state == (uint8_t)XEtherCATState_Op,
                    "恢复后 1 号从站状态 OP");
    cycles0 = stats->m_cycles;
    xethercatTestPumpMs(40);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0 &&
                    XEtherCATMaster_lastWkc(master) == master->m_expectedWkc,
                    "恢复后周期继续（m_cycles 增长、lastWkc 等于期望值）");
    if (!XEtherCATMaster_isOperational(master))
        XPrintf("       [diag] state=%d error=%d text=%s\n",
                (int)XEtherCATMaster_state(master), (int)XEtherCATMaster_lastError(master),
                XEtherCATMaster_lastErrorText(master));
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/**
 * @brief 周期帧数据报对不上（数量/命令/索引）按这一帧失败处理。
 * @details 周期 10ms、虚拟口应答延迟 3ms；在周期帧在途时注入一帧单数据报 APRD
 *          （命令与索引都对不上多数据报的 LRW/FRMW/AL 轮转读）。实现若仍用 find
 *          只挑对的数据报、或干脆忽略不匹配帧，周期错误计数不会 +1（本用例红）。
 *          另注入两种「数量对、命令或索引错」的三数据报帧（第 1 个 LRW 的 WKC
 *          手工填成期望值）：只按数量收口、不比对命令/索引的实现会被当成成功。
 */
static bool xethercatTestDcCycleFrameMismatch(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xFCu };
    static const uint8_t kMacs[3][6] = {
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF1u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF2u },
        { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0xF3u }
    };
    XEtherCATPort* vport;
    XEtherCATVirtualNetwork* net;
    XEtherCATVirtualSlave* slaves[3];
    XEtherCATMaster* master = NULL;
    XEtherCATSlaveSetup setup;
    const XEtherCATMasterStats* stats;
    XEtherCATFrameBuilder builder;
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint32_t frameLen = 0u;
    bool capable[3] = { true, true, true };
    uint64_t cycles0;
    uint64_t errors0;
    int waited;

    XPrintf("========== 9n. 周期帧数据报不匹配按帧失败 ==========\n");
    vport = XEtherCATPortVirtual_create();
    net = XEtherCATVirtualNetwork_create();
    slaves[0] = XEtherCATVirtualSlave_create();
    slaves[1] = XEtherCATVirtualSlave_create();
    slaves[2] = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(pass, fail,
                    vport && net && slaves[0] && slaves[1] && slaves[2],
                    "帧不匹配用例：对象创建");
    if (!vport || !net || !slaves[0] || !slaves[1] || !slaves[2]) return false;
    xethercatTestDcWire(net, slaves, kMacs, capable);
    xethercatTestZsDioSetup(&setup);
    g_xethercatDcClockNs = 1000000000000ULL;
    master = xethercatTestDcStart(vport, net, &setup, 10u, NULL);
    XETHERCAT_CHECK(pass, fail, master != NULL && xethercatTestWaitOperational(master, 3000),
                    "帧不匹配用例：进入 OP");
    if (!master) return false;
    stats = XEtherCATMaster_stats(master);
    xethercatTestPumpMs(30);
    cycles0 = stats->m_cycles;

    /* 虚拟口延迟 3ms < 周期 10ms：抓到在途周期帧后注入不匹配帧。 */
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
    waited = 0;
    while (waited < 100 && !XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleInFlight(master),
                    "抓到周期帧在途");
    if (!XEtherCATMaster_cycleInFlight(master)) {
        XClassDelete(master);
        XEtherCATVirtualSlave_delete(slaves[0]);
        XEtherCATVirtualSlave_delete(slaves[1]);
        XEtherCATVirtualSlave_delete(slaves[2]);
        XEtherCATVirtualNetwork_delete(net);
        XClassDelete(vport);
        return (*fail == 0);
    }
    errors0 = stats->m_cycleErrors;
    memset(frame, 0, sizeof(frame));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                               NULL, kSrcMac) &&
                    XEtherCATFrameBuilder_addDatagram(&builder,
                                                      (uint8_t)XEtherCATCommand_APRD,
                                                      0x7Eu, 0u,
                                                      (uint16_t)XEtherCATReg_StationAddress,
                                                      NULL, 4u, NULL) &&
                    XEtherCATFrameBuilder_finish(&builder, &frameLen),
                    "构造单数据报不匹配帧（APRD/索引 0x7E）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATPortVirtual_injectFrame((XEtherCATPortVirtual*)vport,
                                                     frame, frameLen),
                    "注入不匹配帧");
    XETHERCAT_CHECK(pass, fail, stats->m_cycleErrors == errors0 + 1u,
                    "数据报对不上按这一帧失败（周期错误 +1）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master),
                    "单次不匹配后主站仍是 OP");
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
    xethercatTestPumpMs(50);
    XETHERCAT_CHECK(pass, fail, stats->m_cycles > cycles0,
                    "不匹配帧之后周期继续成功（m_cycles 增长）");
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master) &&
                    stats->m_cycleErrors == errors0 + 1u,
                    "后续周期不再产生错误（不匹配只算这一次）");

    /* 第二轮：只发第 1 个数据报（命令/索引都对、WKC 也填成期望值），但少了
     * FRMW 与 AL 轮转读 ⇒ 数量不符必须按帧失败。若实现只按命令+索引找数据报、
     * 不看数量，这一帧会被当成成功周期 ⇒ m_cycles 增加且周期错误不增加，本用例红。 */
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
    waited = 0;
    while (waited < 100 && !XEtherCATMaster_cycleInFlight(master)) {
        xethercatTestPumpMs(1);
        ++waited;
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_cycleInFlight(master) &&
                    master->m_cycleDgCount == 3u,
                    "抓到带 FRMW + AL 状态轮转读的周期帧在途（期望 3 个数据报）");
    if (XEtherCATMaster_cycleInFlight(master) && master->m_cycleDgCount == 3u) {
        uint8_t data[XETHERCAT_MAX_IMAGE_BYTES * 2u];
        uint16_t len = (uint16_t)(XEtherCATMaster_outputBytes(master) +
                                  XEtherCATMaster_inputBytes(master));
        errors0 = stats->m_cycleErrors;
        cycles0 = stats->m_cycles;
        memset(data, 0, sizeof(data));
        memset(frame, 0, sizeof(frame));
        XETHERCAT_CHECK(pass, fail,
                        len > 0u && len <= sizeof(data) &&
                        XEtherCATFrameBuilder_init(&builder, frame, sizeof(frame),
                                                   NULL, kSrcMac) &&
                        XEtherCATFrameBuilder_addDatagram(&builder,
                                                          master->m_cycleCmd[0],
                                                          master->m_cycleIndex[0],
                                                          0u, 0u, data, len, NULL) &&
                        XEtherCATFrameBuilder_finish(&builder, &frameLen) &&
                        frameLen == XETHERCAT_ETH_HEADER_LEN +
                                       XETHERCAT_FRAME_HEADER_LEN +
                                       XETHERCAT_DATAGRAM_HEADER_LEN + len +
                                       XETHERCAT_WKC_LEN,
                        "构造只有 LRW 的单数据报帧（命令/索引匹配、WKC 填期望值）");
        /* 手工填 WKC = 过程数据期望值：只有「数量检查」才能让这帧失败。 */
        XEtherCAT_writeU16(frame + frameLen - XETHERCAT_WKC_LEN,
                           master->m_expectedWkc);
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATPortVirtual_injectFrame((XEtherCATPortVirtual*)vport,
                                                         frame, frameLen),
                        "注入缺 FRMW/AL 的单数据报帧");
        XETHERCAT_CHECK(pass, fail, stats->m_cycleErrors == errors0 + 1u &&
                        stats->m_cycles == cycles0,
                        "数据报数量不符按帧失败（不计成功周期）");
    }
    XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
    xethercatTestPumpMs(50);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master) &&
                    stats->m_cycles > cycles0,
                    "数量不符帧之后周期继续成功");

    /* 第三/四轮：数量对、但第 2 个数据报的命令或索引错（第 1 个 LRW 的 WKC 已填
     * 成期望值）。只按数量收口、不逐个比对命令/索引的实现会把这一帧当成功。 */
    (void)xethercatTestDcInjectWrongCommandOrIndex(master, vport, kSrcMac, true,
                                                   pass, fail);
    xethercatTestPumpMs(50);
    (void)xethercatTestDcInjectWrongCommandOrIndex(master, vport, kSrcMac, false,
                                                   pass, fail);
    xethercatTestPumpMs(50);
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_isOperational(master) &&
                    stats->m_cycles > cycles0,
                    "命令/索引错帧之后周期继续成功");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slaves[0]);
    XEtherCATVirtualSlave_delete(slaves[1]);
    XEtherCATVirtualSlave_delete(slaves[2]);
    XEtherCATVirtualNetwork_delete(net);
    XClassDelete(vport);
    return (*fail == 0);
}

/* ==================== 从站协议栈骨架（11a） ==================== */

/** @brief 11a 的 ESC 抽象假后端：32 字节寄存器区（越界由后端拒绝）。 */
typedef struct XEtherCATTestEscMem {
    uint8_t m_bytes[32]; /**< 假寄存器内容。 */
} XEtherCATTestEscMem;

/** @brief 11a 各帧用例共用的请求源 MAC（与网段回环断言同源）。 */
static const uint8_t kXethercatTestSlaveSrcMac[6] = {
    0x02u, 0xAEu, 0x00u, 0x00u, 0x00u, 0xE2u
};

static bool xethercatTestEscMemRead(void* ctx, uint16_t addr, uint8_t* data, uint32_t len)
{
    XEtherCATTestEscMem* mem = (XEtherCATTestEscMem*)ctx;
    uint32_t i;

    if (!mem || !data || len == 0u) return false;
    if ((uint32_t)addr + len > (uint32_t)sizeof(mem->m_bytes)) return false;
    for (i = 0u; i < len; ++i) data[i] = mem->m_bytes[(uint32_t)addr + i];
    return true;
}

static bool xethercatTestEscMemWrite(void* ctx, uint16_t addr, const uint8_t* data,
                                     uint32_t len)
{
    XEtherCATTestEscMem* mem = (XEtherCATTestEscMem*)ctx;
    uint32_t i;

    if (!mem || !data || len == 0u) return false;
    if ((uint32_t)addr + len > (uint32_t)sizeof(mem->m_bytes)) return false;
    for (i = 0u; i < len; ++i) mem->m_bytes[(uint32_t)addr + i] = data[i];
    return true;
}

/**
 * @brief 不设地址上限的后端：用来隔离“越界由 ESC 抽象层拒绝”这条判据。
 * @details 若抽象层漏了 addr + len 越过 16 位空间的检查，这两个后端会照单全收
 *          → 测试变红（普通假后端自带 32 字节上限，无法区分是谁拒绝的）。
 */
static bool xethercatTestEscMemReadAny(void* ctx, uint16_t addr, uint8_t* data, uint32_t len)
{
    uint32_t i;

    (void)ctx;
    (void)addr;
    if (!data || len == 0u) return false;
    for (i = 0u; i < len; ++i) data[i] = 0u;
    return true;
}

static bool xethercatTestEscMemWriteAny(void* ctx, uint16_t addr, const uint8_t* data,
                                        uint32_t len)
{
    (void)ctx;
    (void)addr;
    (void)data;
    return len != 0u;
}

/**
 * @brief 测试辅助：直接写软件 ESC 的寄存器/DPRAM 块（只用于搭 SM/FMMU 布局）。
 * @return 地址落在镜像内并写完 true。
 */
static bool xethercatTestSoftEscSetBlock(XEtherCATSlaveSoftwareEsc* esc, uint16_t addr,
                                         const uint8_t* data, uint32_t len)
{
    uint32_t i;

    if (!esc || !data || len == 0u) return false;
    for (i = 0u; i < len; ++i) {
        uint32_t a = (uint32_t)addr + i;
        if (a >= 0x1000u) {
            uint32_t index = a - 0x1000u;
            if (index >= (uint32_t)XETHERCAT_SLAVE_DPRAM_BYTES) return false;
            esc->m_dpram[index] = data[i];
        } else {
            if (a >= (uint32_t)XETHERCAT_SLAVE_REG_BYTES) return false;
            esc->m_regs[a] = data[i];
        }
    }
    return true;
}

/** @brief 构造一帧单数据报（返回帧长；0 = 失败）。 */
static uint32_t xethercatTestSoftEscBuild(uint8_t* frame, uint32_t cap,
                                          uint8_t command, uint16_t adp, uint16_t ado,
                                          const uint8_t* data, uint16_t dataLen)
{
    XEtherCATFrameBuilder builder;
    uint32_t frameLen = 0u;

    if (!frame) return 0u;
    if (!XEtherCATFrameBuilder_init(&builder, frame, cap, NULL,
                                    kXethercatTestSlaveSrcMac)) return 0u;
    if (!XEtherCATFrameBuilder_addDatagram(&builder, command, 0x71u, adp, ado,
                                           data, dataLen, NULL)) return 0u;
    if (!XEtherCATFrameBuilder_finish(&builder, &frameLen)) return 0u;
    return frameLen;
}

/**
 * @brief 构造单数据报帧直接交给软件 ESC，取回应答首数据报的 WKC/数据/MAC。
 * @return 应答长度与请求一致且解析成功 true。
 */
static bool xethercatTestSoftEscExchange(XEtherCATSlaveSoftwareEsc* esc, uint8_t command,
                                         uint16_t adp, uint16_t ado, const uint8_t* data,
                                         uint16_t dataLen, uint16_t* wkcOut,
                                         uint8_t* outData, uint16_t outCap,
                                         uint8_t* dstMacOut, uint8_t* srcMacOut)
{
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint32_t frameLen;
    uint32_t respLen;
    uint16_t n;

    frameLen = xethercatTestSoftEscBuild(frame, (uint32_t)sizeof(frame), command,
                                         adp, ado, data, dataLen);
    if (frameLen == 0u) return false;
    respLen = XEtherCATSlaveSoftwareEsc_exchange(esc, frame, frameLen, resp,
                                                 (uint32_t)sizeof(resp));
    if (respLen != frameLen) return false;
    if (!XEtherCATFrameParser_init(&parser, resp, respLen)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (wkcOut) *wkcOut = dg.m_wkc;
    if (outData) {
        n = dg.m_dataLen < outCap ? dg.m_dataLen : outCap;
        memcpy(outData, dg.m_data, n);
    }
    if (dstMacOut) memcpy(dstMacOut, resp + 0u, 6u);
    if (srcMacOut) memcpy(srcMacOut, resp + 6u, 6u);
    return true;
}

/**
 * @brief 构造单数据报帧交给虚拟网段（多台软件 ESC 一线排布），取应答首数据报。
 * @return 应答长度与请求一致且解析成功 true。
 */
static bool xethercatTestSoftEscNetExchange(XEtherCATVirtualNetwork* net, uint8_t command,
                                            uint16_t adp, uint16_t ado, const uint8_t* data,
                                            uint16_t dataLen, uint16_t* wkcOut,
                                            uint8_t* outData, uint16_t outCap,
                                            uint8_t* dstMacOut, uint8_t* srcMacOut)
{
    uint8_t frame[XETHERCAT_MAX_FRAME_LEN];
    uint8_t resp[XETHERCAT_MAX_FRAME_LEN];
    XEtherCATFrameParser parser;
    XEtherCATDatagram dg;
    uint32_t frameLen;
    uint32_t respLen;
    uint16_t n;

    frameLen = xethercatTestSoftEscBuild(frame, (uint32_t)sizeof(frame), command,
                                         adp, ado, data, dataLen);
    if (frameLen == 0u) return false;
    respLen = XEtherCATVirtualNetwork_exchange(net, frame, frameLen, resp,
                                               (uint32_t)sizeof(resp));
    if (respLen != frameLen) return false;
    if (!XEtherCATFrameParser_init(&parser, resp, respLen)) return false;
    if (!XEtherCATFrameParser_next(&parser, &dg)) return false;
    if (wkcOut) *wkcOut = dg.m_wkc;
    if (outData) {
        n = dg.m_dataLen < outCap ? dg.m_dataLen : outCap;
        memcpy(outData, dg.m_data, n);
    }
    if (dstMacOut) memcpy(dstMacOut, resp + 0u, 6u);
    if (srcMacOut) memcpy(srcMacOut, resp + 6u, 6u);
    return true;
}

/**
 * @brief 11a：从站协议栈骨架（ESC 抽象 / 对象字典 / 软件 ESC）。
 * @details 不依赖主站与虚拟从站模型：裸帧直接交给软件 ESC；对象字典用缺省
 *          ZS-DIO 演示字典。每条断言都对应一个可被错误实现打红的行为。
 */
static bool xethercatTestSlaveStack(int* pass, int* fail)
{
    XEtherCATSlaveSoftwareEsc esc;
    XEtherCATSlaveSoftwareEsc esc1;
    XEtherCATSlaveEsc emptyApi;
    XEtherCATSlaveEsc escApi;
    XEtherCATSlaveEsc anyApi;
    XEtherCATTestEscMem mem;
    XEtherCATSlaveEscOps ops;
    XEtherCATSlaveEscOps anyOps;
    XEtherCATVirtualNetwork* net = NULL;
    XEtherCATSlaveOd* od = NULL;
    XEtherCATSlaveOd woOd;
    XEtherCATSlaveOdEntry woEntries[2];
    const XEtherCATSlaveOdEntry* found = NULL;
    uint8_t buf[8];
    uint8_t data[16];
    uint8_t out[16];
    uint8_t dstMac[6];
    uint8_t srcMac[6];
    uint8_t sm[8];
    uint8_t fmmu[16];
    uint8_t frame[64];
    uint8_t resp[64];
    uint8_t mac1[6] = { 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x03u };
    uint8_t woData[4];
    uint16_t v16 = 0u;
    uint16_t wkc = 0u;
    uint16_t station = 0u;
    uint16_t siiWords[2] = { 0x1234u, 0x5678u };
    uint32_t v32 = 0u;
    uint32_t bits = 0u;
    uint32_t abortCode = 0u;
    uint32_t frameLen = 0u;
    uint8_t woHost[4];
    uint64_t value = 0u;
    uint8_t v8 = 0u;

    XPrintf("========== 11a. 从站协议栈骨架（ESC 抽象/对象字典/软件 ESC） ==========\n");

    /* ---- 11a-a. ESC 访问抽象（fail-closed + 定宽读写往返） ---- */
    memset(&mem, 0, sizeof(mem));
    memset(&ops, 0, sizeof(ops));
    memset(&anyOps, 0, sizeof(anyOps));
    memset(&emptyApi, 0, sizeof(emptyApi));
    memset(&escApi, 0, sizeof(escApi));
    memset(&anyApi, 0, sizeof(anyApi));
    memset(buf, 0, sizeof(buf));
    memset(data, 0, sizeof(data));
    memset(out, 0, sizeof(out));
    ops.read = xethercatTestEscMemRead;
    ops.write = xethercatTestEscMemWrite;
    anyOps.read = xethercatTestEscMemReadAny;
    anyOps.write = xethercatTestEscMemWriteAny;
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_init(&escApi, NULL, &mem),
                    "ESC 抽象：ops 为空 init 失败");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_init(&escApi, &ops, NULL),
                    "ESC 抽象：ctx 为空 init 失败");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_read8(&emptyApi, 0u, &v8),
                    "ESC 抽象：未初始化时读 fail-closed");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_init(&escApi, &ops, &mem),
                    "ESC 抽象：正常 init");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_readBlock(&escApi, 0xFFFFu, buf, 2u),
                    "ESC 抽象：地址+长度越过 16 位空间 false");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_readBlock(&escApi, 0x1Fu, buf, 2u),
                    "ESC 抽象：后端越界读 false");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_writeBlock(&escApi, 0x1Fu, buf, 2u),
                    "ESC 抽象：后端越界写 false");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_init(&anyApi, &anyOps, &mem),
                    "ESC 抽象：不设限后端 init");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_readBlock(&anyApi, 0xFFFFu, buf, 2u),
                    "ESC 抽象：地址+长度越过 16 位空间由抽象层拒绝（后端不设限）");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_writeBlock(&anyApi, 0xFFFFu, buf, 2u),
                    "ESC 抽象：写地址越过 16 位空间由抽象层拒绝（后端不设限）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_write8(&escApi, 0x02u, 0x5Au),
                    "ESC 抽象：写 8 位");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_read8(&escApi, 0x02u, &v8) &&
                    v8 == 0x5Au, "ESC 抽象：8 位读写往返");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_write16(&escApi, 0x04u, 0x1234u) &&
                    XEtherCATSlaveEsc_read16(&escApi, 0x04u, &v16) && v16 == 0x1234u,
                    "ESC 抽象：16 位读写往返（小端）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_write32(&escApi, 0x08u, 0x89ABCDEFu) &&
                    XEtherCATSlaveEsc_read32(&escApi, 0x08u, &v32) && v32 == 0x89ABCDEFu,
                    "ESC 抽象：32 位读写往返（小端）");
    data[0] = 0x11u;
    data[1] = 0x22u;
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveEsc_writeBlock(&escApi, 0x0Cu, data, 2u) &&
                    XEtherCATSlaveEsc_readBlock(&escApi, 0x0Cu, out, 2u) &&
                    out[0] == 0x11u && out[1] == 0x22u,
                    "ESC 抽象：块读写往返");

    /* ---- 11a-b. 对象字典（ZS-DIO 缺省字典 + 五类中止码 + 索引级回退） ---- */
    memset(&esc, 0, sizeof(esc));
    XEtherCATSlaveSoftwareEsc_init(&esc);
    od = &esc.m_odState.m_od;
    XETHERCAT_CHECK(pass, fail, od->m_count == (uint16_t)XETHERCAT_SLAVE_OD_DEFAULT_ENTRY_COUNT,
                    "对象字典：缺省 ZS-DIO 字典 26 条");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x1018u, 1u, &value, &bits, &abortCode) &&
                    value == 0x00000B95u && bits == 32u && abortCode == 0u,
                    "对象字典：0x1018:1 读回缺省身份（Vendor 0x00000B95）");
    XEtherCATSlaveOd_setIdentity(&esc.m_odState, 0x11223344u, 0x55667788u,
                                 0x99AABBCCu, 0xDDEEFF00u);
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x1018u, 2u, &value, &bits, &abortCode) &&
                    value == 0x55667788u,
                    "对象字典：setIdentity 写在字典变量的宿主上（0x1018:2 读回新值）");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x1C12u, 1u, &value, &bits, &abortCode) &&
                    value == 0x1A00u && bits == 16u,
                    "对象字典：0x1C12:1 缺省分配 0x1A00");
    data[0] = 0x01u;
    data[1] = 0x1Au; /* 0x1A01 */
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_write(od, 0x1C12u, 1u, data, 2u, &abortCode) &&
                    abortCode == 0u,
                    "对象字典：0x1C12:1 写 2 字节受理");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x1C12u, 1u, &value, &bits, &abortCode) &&
                    value == 0x1A01u,
                    "对象字典：0x1C12:1 读写往返（变量真的改在宿主上）");
    *esc.m_odState.m_input = 0x5Au;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x6000u, 1u, &value, &bits, &abortCode) &&
                    value == 0x5Au && bits == 8u,
                    "对象字典：0x6000:1 读走应用输入变量");
    data[0] = 0xA5u;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_write(od, 0x7000u, 1u, data, 1u, &abortCode) &&
                    abortCode == 0u,
                    "对象字典：0x7000:1 写 1 字节受理");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x7000u, 1u, &value, &bits, &abortCode) &&
                    value == 0xA5u && esc.m_dpram[0x100u] == 0xA5u,
                    "对象字典：0x7000:1 写落应用变量（DPRAM 同源）");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x1000u, 0u, &value, &bits, &abortCode) &&
                    value == 8u && bits == 32u,
                    "对象字典：0x1000:0 常量 8（RO 正路）");
    memset(data, 0, sizeof(data));
    data[0] = 0x08u;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveOd_write(od, 0x1000u, 0u, data, 4u, &abortCode) &&
                    abortCode == (uint32_t)XETHERCAT_SDO_ABORT_READONLY,
                    "对象字典：写只读对象 0x1000 中止 0x06010002");
    memset(data, 0, sizeof(data));
    data[0] = 0x01u;
    data[1] = 0x02u;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveOd_write(od, 0x7000u, 1u, data, 2u, &abortCode) &&
                    abortCode == (uint32_t)XETHERCAT_SDO_ABORT_TYPEMISMATCH,
                    "对象字典：长度与位长不符 0x06070010");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveOd_read(od, 0x1018u, 5u, &value, &bits, &abortCode) &&
                    abortCode == (uint32_t)XETHERCAT_SDO_ABORT_NOSUBINDEX,
                    "对象字典：越界子索引 0x06090011");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveOd_read(od, 0x4000u, 0u, &value, &bits, &abortCode) &&
                    abortCode == (uint32_t)XETHERCAT_SDO_ABORT_NOOBJECT,
                    "对象字典：不存在对象 0x06020000");
    /* 临时字典：0x2000 只写（32 位）、0x2001 索引级 (index,0xFF) 回退。 */
    memset(&woEntries, 0, sizeof(woEntries));
    memset(&woOd, 0, sizeof(woOd));
    memset(woData, 0, sizeof(woData));
    memset(woHost, 0, sizeof(woHost));
    woEntries[0].m_index = 0x2000u;
    woEntries[0].m_subIndex = 0u;
    woEntries[0].m_maxSub = 0u;
    woEntries[0].m_bitLen = 32u;
    woEntries[0].m_access = (uint8_t)XEtherCATSlaveOdAccess_WriteOnly;
    woEntries[0].m_data = woHost;
    woEntries[1].m_index = 0x2001u;
    woEntries[1].m_subIndex = (uint8_t)XETHERCAT_SLAVE_OD_INDEX_WILDCARD;
    woEntries[1].m_maxSub = 0u;
    woEntries[1].m_bitLen = 16u;
    woEntries[1].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadWrite;
    woEntries[1].m_value = 0x1234u;
    woOd.m_entries = woEntries;
    woOd.m_count = 2u;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveOd_read(&woOd, 0x2000u, 0u, &value, &bits, &abortCode) &&
                    abortCode == (uint32_t)XETHERCAT_SDO_ABORT_WRITEONLY,
                    "对象字典：读只写对象中止 0x06010001");
    woData[0] = 0x44u;
    woData[1] = 0x33u;
    woData[2] = 0x22u;
    woData[3] = 0x11u;
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_write(&woOd, 0x2000u, 0u, woData, 4u, &abortCode) &&
                    abortCode == 0u &&
                    woHost[0] == 0x44u && woHost[1] == 0x33u &&
                    woHost[2] == 0x22u && woHost[3] == 0x11u,
                    "对象字典：只写对象写入落到宿主（小端逐字节）");
    found = NULL;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_find(&woOd, 0x2001u, 7u, &found) &&
                    found == &woEntries[1],
                    "对象字典：find 先精确再 (index,0xFF) 索引级回退");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(&woOd, 0x2001u, 7u, &value, &bits, &abortCode) &&
                    value == 0x1234u && bits == 16u,
                    "对象字典：索引级条目按回退路径读回常量");
    found = NULL;
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveOd_find(&woOd, 0x2002u, 0u, &found),
                    "对象字典：不存在的索引 find 失败");

    /* ---- 11a-c. 软件 ESC 裸帧（APRD/APWR/FPRD/BRD + 两台一线自增地址） ---- */
    memset(out, 0, sizeof(out));
    memset(dstMac, 0, sizeof(dstMac));
    memset(srcMac, 0, sizeof(srcMac));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_APRD, 0u,
                                                 0x0000u, NULL, 4u, &wkc, out, 4u,
                                                 dstMac, srcMac),
                    "软件 ESC：APRD（ADP=0）0x0000 受理");
    XETHERCAT_CHECK(pass, fail, wkc == 1u && out[0] == 0x08u,
                    "软件 ESC：APRD 读回类型 0x08 且 WKC=1");
    XETHERCAT_CHECK(pass, fail,
                    memcmp(dstMac, kXethercatTestSlaveSrcMac, 6u) == 0 &&
                    memcmp(srcMac, esc.m_mac, 6u) == 0,
                    "软件 ESC：应答目的 MAC = 请求源、源 MAC = 本站 MAC");
    data[0] = 0x34u;
    data[1] = 0x12u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_APWR, 0u,
                                                 0x0010u, data, 2u, &wkc, NULL, 0u,
                                                 NULL, NULL) && wkc == 1u,
                    "软件 ESC：APWR 0x0010 写站地址 WKC=1");
    station = XEtherCATSlaveSoftwareEsc_stationAddress(&esc);
    XETHERCAT_CHECK(pass, fail, station == 0x1234u,
                    "软件 ESC：站地址真的落到 0x0010");
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_FPRD,
                                                 0x1234u, 0x0010u, NULL, 2u, &wkc,
                                                 out, 2u, NULL, NULL) &&
                    wkc == 1u && out[0] == 0x34u && out[1] == 0x12u,
                    "软件 ESC：FPRD 按站地址读回 0x0010");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_FPRD,
                                                 0x1235u, 0x0010u, NULL, 2u, &wkc,
                                                 out, 2u, NULL, NULL) && wkc == 0u,
                    "软件 ESC：FPRD 站地址不匹配不计 WKC");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_BRD, 0u,
                                                 0x0000u, NULL, 4u, &wkc, out, 4u,
                                                 NULL, NULL) &&
                    wkc == 1u && out[0] == 0x08u,
                    "软件 ESC：BRD 0x0000 WKC=1");
    /* 两台一线：位置 0/1，MAC 不同；位置 1 的类型改成 0x09 便于识别应答来源。 */
    memset(&esc1, 0, sizeof(esc1));
    XEtherCATSlaveSoftwareEsc_init(&esc1);
    XEtherCATSlaveSoftwareEsc_setMac(&esc1, mac1);
    esc1.m_regs[0x0000u] = 0x09u;
    net = XEtherCATVirtualNetwork_create();
    if (net) {
        XEtherCATVirtualNetwork_setNodeCount(net, 2u);
        XEtherCATVirtualNetwork_setNode(net, 0u, XEtherCATSlaveSoftwareEsc_exchange, &esc);
        XEtherCATVirtualNetwork_setNode(net, 1u, XEtherCATSlaveSoftwareEsc_exchange, &esc1);
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestSoftEscNetExchange(net, (uint8_t)XEtherCATCommand_BRD,
                                                        0u, 0x0000u, NULL, 4u, &wkc,
                                                        out, 4u, NULL, NULL) && wkc == 2u,
                        "软件 ESC：两台一线 BRD WKC 逐台累加 = 2");
        memset(srcMac, 0, sizeof(srcMac));
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestSoftEscNetExchange(net, (uint8_t)XEtherCATCommand_APRD,
                                                        0xFFFFu, 0x0000u, NULL, 4u, &wkc,
                                                        out, 4u, NULL, srcMac) &&
                        wkc == 1u && out[0] == 0x09u,
                        "软件 ESC：线上 ADP=0xFFFF 只命中位置 1（WKC=1、类型 0x09）");
        XETHERCAT_CHECK(pass, fail, memcmp(srcMac, esc1.m_mac, 6u) == 0,
                        "软件 ESC：多节点应答源 MAC = 最后命中节点（位置 1）的 MAC");
        XETHERCAT_CHECK(pass, fail,
                        xethercatTestSoftEscNetExchange(net, (uint8_t)XEtherCATCommand_APRD,
                                                        0xFFFEu, 0x0000u, NULL, 4u, &wkc,
                                                        out, 4u, NULL, NULL) && wkc == 0u,
                        "软件 ESC：线上 ADP=0xFFFE 两台都不命中（WKC=0，逐跳 +1 语义）");
        XEtherCATVirtualNetwork_delete(net);
        net = NULL;
    } else {
        XETHERCAT_CHECK(pass, fail, false, "软件 ESC：虚拟网段创建失败");
    }

    /* ---- 11a-c2. ARMW/FRMW：读多写（寻址台读、其余支持 DC 的台写同一 ADO） ---- */
    XEtherCATSlaveSoftwareEsc_setLocalTime(&esc, 0x11223344u);
    memset(data, 0, sizeof(data));
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_ARMW, 0u,
                                                 0x0910u, data, 4u, &wkc, out, 4u,
                                                 NULL, NULL) && wkc == 1u &&
                    XEtherCAT_readU32(out) == 0x11223344u,
                    "软件 ESC：ARMW 到达值 0 的从站读 0x0910（WKC=1）");
    memset(data, 0, sizeof(data));
    data[0] = 0x78u;
    data[1] = 0x56u;
    data[2] = 0x34u;
    data[3] = 0x12u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_ARMW, 1u,
                                                 0x0920u, data, 4u, &wkc, NULL, 0u,
                                                 NULL, NULL) && wkc == 1u &&
                    XEtherCATSlaveDc_offsetNs(XEtherCATSlaveSoftwareEsc_dc(&esc)) == 0x12345678u,
                    "软件 ESC：ARMW 非寻址从站写同一 ADO（0x0920 偏移）");
    memset(out, 0, sizeof(out));
    memset(data, 0, sizeof(data));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_FRMW,
                                                 0x1234u, 0x0910u, data, 4u, &wkc,
                                                 out, 4u, NULL, NULL) && wkc == 1u &&
                    XEtherCAT_readU32(out) == 0x235689BCu,
                    "软件 ESC：FRMW 按站地址读（本地时间 + 偏移）");
    memset(data, 0, sizeof(data));
    data[0] = 0xAAu;
    data[1] = 0xBBu;
    data[2] = 0xCCu;
    data[3] = 0xDDu;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_FRMW,
                                                 0x9999u, 0x0920u, data, 4u, &wkc,
                                                 NULL, 0u, NULL, NULL) && wkc == 1u &&
                    XEtherCATSlaveDc_offsetNs(XEtherCATSlaveSoftwareEsc_dc(&esc)) == 0xDDCCBBAAu,
                    "软件 ESC：FRMW 其余支持 DC 的从站写同一 ADO");
    XEtherCATSlaveSoftwareEsc_setDcCapable(&esc, false);
    memset(data, 0, sizeof(data));
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_ARMW, 0u,
                                                 0x0910u, data, 4u, &wkc, out, 4u,
                                                 NULL, NULL) && wkc == 0u &&
                    XEtherCAT_readU32(out) == 0u,
                    "软件 ESC：不支持 DC 的从站不参与 ARMW/FRMW（WKC=0）");
    XEtherCATSlaveSoftwareEsc_setDcCapable(&esc, true);

    /* ---- 11a-d. FMMU + LRW：过程数据落到 0x7000/0x6000 变量，WKC=3 ---- */
    memset(sm, 0, sizeof(sm));
    XEtherCAT_writeU16(sm + 0u, XETHERCAT_SLAVE_DEMO_OUTPUT_ADDR);
    XEtherCAT_writeU16(sm + 2u, 2u);
    sm[4] = 0x24u;
    sm[6] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0810u, sm, 8u),
                    "软件 ESC：写 SM2 寄存器块（输出 0x1100/2）");
    memset(sm, 0, sizeof(sm));
    XEtherCAT_writeU16(sm + 0u, XETHERCAT_SLAVE_DEMO_INPUT_ADDR);
    XEtherCAT_writeU16(sm + 2u, 2u);
    sm[4] = 0x20u;
    sm[6] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0818u, sm, 8u),
                    "软件 ESC：写 SM3 寄存器块（输入 0x1180/2）");
    memset(fmmu, 0, sizeof(fmmu));
    XEtherCAT_writeU32(fmmu + 0u, 0u); /* 逻辑起始 0 */
    XEtherCAT_writeU16(fmmu + 4u, 2u);
    fmmu[7] = 7u;
    XEtherCAT_writeU16(fmmu + 8u, XETHERCAT_SLAVE_DEMO_OUTPUT_ADDR);
    fmmu[11] = 2u; /* 类型 2 = 写（输出） */
    fmmu[12] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0600u, fmmu, 16u),
                    "软件 ESC：写 FMMU0（逻辑 0/2 → 物理 0x1100，输出）");
    memset(fmmu, 0, sizeof(fmmu));
    XEtherCAT_writeU32(fmmu + 0u, 2u); /* 逻辑起始 2 */
    XEtherCAT_writeU16(fmmu + 4u, 2u);
    fmmu[7] = 7u;
    XEtherCAT_writeU16(fmmu + 8u, XETHERCAT_SLAVE_DEMO_INPUT_ADDR);
    fmmu[11] = 1u; /* 类型 1 = 读（输入） */
    fmmu[12] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0610u, fmmu, 16u),
                    "软件 ESC：写 FMMU1（逻辑 2/2 → 物理 0x1180，输入）");
    /* 输入变量从 0x6000:1 宿主写；第二个输入字节是映射填充（0x0000:8）。 */
    *esc.m_odState.m_input = 0x12u;
    esc.m_dpram[0x181u] = 0x34u;
    memset(data, 0, sizeof(data));
    data[0] = 0xAAu;
    data[1] = 0x55u;
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_LRW, 0u,
                                                 0u, data, 4u, &wkc, out, 4u,
                                                 NULL, NULL),
                    "软件 ESC：LRW 逻辑 0 起 4 字节受理");
    XETHERCAT_CHECK(pass, fail,
                    wkc == 3u && out[0] == 0xAAu && out[1] == 0x55u &&
                    out[2] == 0x12u && out[3] == 0x34u,
                    "软件 ESC：LRW 读+写 WKC=3，输入从 0x6000 变量取回");
    XETHERCAT_CHECK(pass, fail,
                    esc.m_dpram[0x100u] == 0xAAu && esc.m_dpram[0x101u] == 0x55u,
                    "软件 ESC：输出写落 SM2 DPRAM 窗口");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x7000u, 1u, &value, &bits, &abortCode) &&
                    value == 0xAAu && abortCode == 0u,
                    "软件 ESC：LRW 输出落到 0x7000:1 变量");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(od, 0x7000u, 2u, &value, &bits, &abortCode) &&
                    value == 0x55u && abortCode == 0u,
                    "软件 ESC：LRW 输出落到 0x7000:2 变量");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_LRW,
                                                 0x1000u, 0u, data, 4u, &wkc,
                                                 out, 4u, NULL, NULL) && wkc == 0u,
                    "软件 ESC：逻辑地址未命中任何 FMMU 时 WKC=0");
    /* FMMU0 未激活：输出字节不落、读映射照常（WKC=1）。 */
    esc.m_regs[0x0600u + 12u] = 0u;
    data[0] = 0x66u;
    data[1] = 0x77u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_LRW, 0u,
                                                 0u, data, 4u, &wkc, out, 4u,
                                                 NULL, NULL) &&
                    wkc == 1u && out[2] == 0x12u && esc.m_dpram[0x100u] == 0xAAu,
                    "软件 ESC：FMMU0 未激活时只读映射（WKC=1，输出不落）");
    esc.m_regs[0x0600u + 12u] = 0x01u; /* 恢复激活 */

    /* ---- 11a-d2. SM 邮箱状态（S11 用：SM0 写置满、SM1 读清满、激活位门控） ---- */
    memset(sm, 0, sizeof(sm));
    XEtherCAT_writeU16(sm + 0u, 0x1000u);
    XEtherCAT_writeU16(sm + 2u, 128u);
    sm[4] = 0x26u;
    sm[6] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0800u, sm, 8u),
                    "软件 ESC：写 SM0 邮箱窗口（0x1000/128）");
    memset(sm, 0, sizeof(sm));
    XEtherCAT_writeU16(sm + 0u, 0x1080u);
    XEtherCAT_writeU16(sm + 2u, 128u);
    sm[4] = 0x22u;
    sm[6] = 0x01u;
    XETHERCAT_CHECK(pass, fail, xethercatTestSoftEscSetBlock(&esc, 0x0808u, sm, 8u),
                    "软件 ESC：写 SM1 邮箱窗口（0x1080/128）");
    memset(data, 0, sizeof(data));
    data[0] = 0x02u; /* 邮箱头：长度 2 */
    data[5] = 0x03u; /* 类型 CoE */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_APWR, 0u,
                                                 0x1000u, data, 6u, &wkc, NULL, 0u,
                                                 NULL, NULL) && wkc == 1u,
                    "软件 ESC：APWR 写 SM0 邮箱窗口 WKC=1");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveSoftwareEsc_mailboxPending(&esc) &&
                    (esc.m_regs[0x0805u] & 0x08u) != 0u,
                    "软件 ESC：写 SM0 起始地址后置邮箱满与 pending");
    XEtherCATSlaveSoftwareEsc_clearMailboxPending(&esc);
    XETHERCAT_CHECK(pass, fail,
                    !XEtherCATSlaveSoftwareEsc_mailboxPending(&esc) &&
                    (esc.m_regs[0x0805u] & 0x08u) == 0u,
                    "软件 ESC：清 pending 同时清 SM0 状态 bit3");
    XEtherCATSlaveSoftwareEsc_setMailboxInFull(&esc, true);
    XETHERCAT_CHECK(pass, fail, (esc.m_regs[0x080Du] & 0x08u) != 0u,
                    "软件 ESC：置 SM1 邮箱满位");
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_FPRD,
                                                 0x1234u, 0x1080u, NULL, 4u, &wkc,
                                                 out, 4u, NULL, NULL) &&
                    wkc == 1u && (esc.m_regs[0x080Du] & 0x08u) == 0u,
                    "软件 ESC：读走 SM1 窗口清邮箱满位");
    esc.m_regs[0x0806u] = 0u; /* SM0 activate bit0 = 0 */
    memset(data, 0, sizeof(data));
    data[0] = 0x02u;
    data[5] = 0x03u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_APWR, 0u,
                                                 0x1000u, data, 6u, &wkc, NULL, 0u,
                                                 NULL, NULL) && wkc == 1u &&
                    !XEtherCATSlaveSoftwareEsc_mailboxPending(&esc),
                    "软件 ESC：SM0 未激活时写窗口不触发邮箱 pending");
    esc.m_regs[0x0806u] = 0x01u; /* 恢复激活 */

    /* ---- 11a-e. 软件 ESC 挂到 ESC 抽象 + EEPROM/SII 读写桩 ---- */
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveSoftwareEsc_bindEsc(&esc, &escApi),
                    "软件 ESC：绑定 ESC 访问抽象");
    v16 = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read16(&escApi, 0x0006u, &v16) && v16 == 8u,
                    "ESC 抽象：读软件 ESC 的 RAM 大小 8KB");
    XEtherCATSlaveSoftwareEsc_setSiiImage(&esc, siiWords, 2u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&escApi, 0x0500u, 2u) &&
                    XEtherCATSlaveEsc_read8(&escApi, 0x0500u, &v8) && v8 == 2u,
                    "ESC 抽象：0x0500 EEPROM 配置读写");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write16(&escApi, 0x0504u, 0x0000u) &&
                    XEtherCATSlaveEsc_read32(&escApi, 0x0508u, &v32) &&
                    v32 == 0x56781234u,
                    "ESC 抽象：0x0508 SII 数据按字地址读固定镜像");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveEsc_readBlock(&escApi, 0xFFFFu, buf, 2u),
                    "ESC 抽象→软件 ESC：地址越过 16 位空间 false");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_readBlock(&escApi, 0x13FEu, buf, 4u) &&
                    buf[0] == 0u && buf[1] == 0u && buf[2] == 0u && buf[3] == 0u,
                    "ESC 抽象→软件 ESC：DPRAM 尾部越界字节读回 0");

    /* ---- 11a-f. 帧长度/地址边界（短帧、非 EtherCAT、容量不足、越界读） ---- */
    memset(frame, 0, sizeof(frame));
    memset(resp, 0, sizeof(resp));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveSoftwareEsc_exchange(&esc, frame, 10u, resp,
                                                       (uint32_t)sizeof(resp)) == 0u,
                    "软件 ESC：短帧不应答");
    memset(frame, 0, sizeof(frame));
    frame[12] = 0x08u; /* EtherType 0x0800（IPv4），不是 EtherCAT */
    frame[13] = 0x00u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveSoftwareEsc_exchange(&esc, frame, 64u, resp,
                                                       (uint32_t)sizeof(resp)) == 0u,
                    "软件 ESC：非 EtherCAT 帧不应答");
    frameLen = xethercatTestSoftEscBuild(frame, (uint32_t)sizeof(frame),
                                         (uint8_t)XEtherCATCommand_APRD, 0u, 0x0000u,
                                         NULL, 4u);
    XETHERCAT_CHECK(pass, fail,
                    frameLen > 0u &&
                    XEtherCATSlaveSoftwareEsc_exchange(&esc, frame, frameLen, resp,
                                                       frameLen - 1u) == 0u,
                    "软件 ESC：应答缓冲容量不足不应答");
    memset(out, 0, sizeof(out));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_APRD, 0u,
                                                 0xFFFFu, NULL, 4u, &wkc, out, 4u,
                                                 NULL, NULL) &&
                    out[0] == 0u && out[1] == 0u && out[2] == 0u && out[3] == 0u,
                    "软件 ESC：ADO=0xFFFF 越界读回 0 不崩");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSoftEscExchange(&esc, (uint8_t)XEtherCATCommand_LRD,
                                                 0xFF00u, 0xFFFFu, NULL, 4u, &wkc,
                                                 out, 4u, NULL, NULL) && wkc == 0u,
                    "软件 ESC：32 位逻辑地址越界不命中（WKC=0）");

    return (*fail == 0);
}

/* ==================== 从站邮箱 / SDO 服务器 / AL 状态机（11b） ==================== */

/** @brief 11b 的 AL 状态变化回调记录。 */
static int g_slaveAlHookCount = 0;
static XEtherCATState g_slaveAlHookFrom = XEtherCATState_Init;
static XEtherCATState g_slaveAlHookTo = XEtherCATState_Init;

static void xethercatTestSlaveAlHook(void* ctx, XEtherCATState from, XEtherCATState to)
{
    (void)ctx;
    ++g_slaveAlHookCount;
    g_slaveAlHookFrom = from;
    g_slaveAlHookTo = to;
}

/** @brief 11b：写一个 SM 寄存器块（起始/长度/控制字/激活位 bit0）。 */
static bool xethercatTestSlaveSmBlock(XEtherCATSlave* slave, uint16_t smBase, uint16_t start,
                                      uint16_t len, uint8_t control)
{
    uint8_t sm[8];

    memset(sm, 0, sizeof(sm));
    XEtherCAT_writeU16(sm + 0u, start);
    XEtherCAT_writeU16(sm + 2u, len);
    sm[4] = control;
    sm[6] = 0x01u; /* SM 激活位 bit0 */
    return XEtherCATSlaveEsc_writeBlock(&slave->m_esc, smBase, sm, 8u);
}

/** @brief 11b：写一个 FMMU 块（逻辑起始/长度/物理起始/类型/激活）。 */
static bool xethercatTestSlaveFmmuBlock(XEtherCATSlave* slave, uint16_t fmmuBase,
                                        uint32_t logStart, uint16_t logLen,
                                        uint16_t physStart, uint8_t type)
{
    uint8_t fmmu[16];

    memset(fmmu, 0, sizeof(fmmu));
    XEtherCAT_writeU32(fmmu + 0u, logStart);
    XEtherCAT_writeU16(fmmu + 4u, logLen);
    fmmu[7] = 7u;
    XEtherCAT_writeU16(fmmu + 8u, physStart);
    fmmu[11] = type; /* 1 = 读（输入）、2 = 写（输出） */
    fmmu[12] = 0x01u;
    return XEtherCATSlaveEsc_writeBlock(&slave->m_esc, fmmuBase, fmmu, 16u);
}

/**
 * @brief 11b：写 AL 控制 + 推进 + 断言状态/状态码/原始 0x0130。
 * @details 四条判据合成一条断言（写受理、状态、状态码、寄存器原始值）。
 */
static void xethercatTestSlaveAlStep(int* pass, int* fail, XEtherCATSlave* slave,
                                     uint16_t control, XEtherCATState expectState,
                                     uint16_t expectCode, uint16_t expectStatus,
                                     const char* desc)
{
    uint16_t status = 0u;
    bool wrote = XEtherCATSlaveEsc_write16(&slave->m_esc, (uint16_t)XEtherCATReg_AlControl,
                                           control);

    XEtherCATSlave_run(slave);
    (void)XEtherCATSlaveEsc_read16(&slave->m_esc, (uint16_t)XEtherCATReg_AlStatus, &status);
    if (!(wrote && XEtherCATSlave_state(slave) == expectState &&
          XEtherCATSlave_stateCode(slave) == expectCode && status == expectStatus))
        XPrintf("       [diag] AL control=0x%04X 实际 state=%d code=0x%04X status=0x%04X"
                "（期望 state=%d code=0x%04X status=0x%04X）\n",
                (unsigned)control, (int)XEtherCATSlave_state(slave),
                (unsigned)XEtherCATSlave_stateCode(slave), (unsigned)status, (int)expectState,
                (unsigned)expectCode, (unsigned)expectStatus);
    XETHERCAT_CHECK(pass, fail,
                    wrote && XEtherCATSlave_state(slave) == expectState &&
                    XEtherCATSlave_stateCode(slave) == expectCode && status == expectStatus,
                    desc);
}

/** @brief 11b：SM1 邮箱“满”位（状态寄存器 bit3）。 */
static bool xethercatTestSlaveMailboxFull(XEtherCATSlave* slave)
{
    uint8_t status = 0u;

    if (!XEtherCATSlaveEsc_read8(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1Status, &status))
        return false;
    return (status & XETHERCAT_SM_STATUS_MAILBOX_FULL) != 0u;
}

/** @brief 11b：组一条 CoE SDO 邮箱请求帧（含邮箱头；数据从偏移 12 起）。 */
static void xethercatTestSlaveMbxFrame(uint8_t* frame, uint16_t payloadLen, uint8_t counter,
                                       uint16_t service, uint8_t command, uint16_t index,
                                       uint8_t subIndex, const uint8_t* data, uint16_t dataLen)
{
    memset(frame, 0, XETHERCAT_MAX_MAILBOX);
    XEtherCAT_writeU16(frame + 0u, payloadLen);
    XEtherCAT_writeU16(frame + 2u, 0u);
    frame[4] = 0u;
    frame[5] = (uint8_t)(XETHERCAT_MBXT_COE | (uint8_t)((counter << 4) & 0xF0u));
    XEtherCAT_writeU16(frame + 6u, (uint16_t)(service << 12));
    frame[8] = command;
    XEtherCAT_writeU16(frame + 9u, index);
    frame[11] = subIndex;
    if (data != NULL && dataLen > 0u) memcpy(frame + 12u, data, (size_t)dataLen);
}

/** @brief 11b：组一条 SDO 段请求帧（CoE 头 2 + 命令 1 + 数据从偏移 9 起）。 */
static void xethercatTestSlaveMbxSegmentFrame(uint8_t* frame, uint16_t payloadLen,
                                              uint8_t counter, uint8_t command,
                                              const uint8_t* data, uint16_t dataLen)
{
    memset(frame, 0, XETHERCAT_MAX_MAILBOX);
    XEtherCAT_writeU16(frame + 0u, payloadLen);
    XEtherCAT_writeU16(frame + 2u, 0u);
    frame[4] = 0u;
    frame[5] = (uint8_t)(XETHERCAT_MBXT_COE | (uint8_t)((counter << 4) & 0xF0u));
    XEtherCAT_writeU16(frame + 6u,
                       (uint16_t)((uint16_t)XEtherCATCoeService_SdoRequest << 12));
    frame[8] = command;
    if (data != NULL && dataLen > 0u) memcpy(frame + 9u, data, (size_t)dataLen);
}

/** @brief 11b：expedited 下载命令字（1..4 字节 → 0x2F/0x2B/0x27/0x23）。 */
static uint8_t xethercatTestSlaveExpeditedCommand(uint32_t size)
{
    return (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadExpedited |
                     (uint8_t)(((4u - size) & 0x03u) << 2));
}

/** @brief 11b：把请求帧写进 SM0 窗口并推进一次协议栈。 */
static bool xethercatTestSlaveMbxSend(XEtherCATSlave* slave, const uint8_t* frame,
                                      uint16_t payloadLen)
{
    uint8_t block[8];
    uint16_t start;

    if (!slave || !frame) return false;
    memset(block, 0, sizeof(block));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, (uint16_t)XEtherCATReg_Sm0, block, 8u))
        return false;
    start = XEtherCAT_readU16(block + 0u);
    if (start < 0x1000u) return false;
    if (!XEtherCATSlaveEsc_writeBlock(&slave->m_esc, start, frame,
                                      (uint32_t)XETHERCAT_MBX_HEADER_LEN + payloadLen))
        return false;
    XEtherCATSlave_run(slave);
    return true;
}

/** @brief 11b：从 SM1 窗口取应答（返回邮箱长度字段，整帧拷贝到 out）。 */
static uint16_t xethercatTestSlaveMbxRecv(XEtherCATSlave* slave, uint8_t* out, uint32_t cap)
{
    uint8_t block[8];
    uint8_t header[6];
    uint16_t start;
    uint16_t len;
    uint16_t payload;

    if (!slave || !out) return 0u;
    memset(block, 0, sizeof(block));
    memset(header, 0, sizeof(header));
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, (uint16_t)XEtherCATReg_Sm1, block, 8u))
        return 0u;
    start = XEtherCAT_readU16(block + 0u);
    len = XEtherCAT_readU16(block + 2u);
    if (start < 0x1000u || len < XETHERCAT_MBX_HEADER_LEN) return 0u;
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, start, header, 6u)) return 0u;
    payload = XEtherCAT_readU16(header + 0u);
    if (payload < 2u || payload > (uint16_t)(len - XETHERCAT_MBX_HEADER_LEN)) return 0u;
    if ((uint32_t)XETHERCAT_MBX_HEADER_LEN + payload > cap) return 0u;
    if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc, start, out,
                                     (uint32_t)XETHERCAT_MBX_HEADER_LEN + payload))
        return 0u;
    return payload;
}

/**
 * @brief 11b：完整的 SDO 分段上传（发起 + 逐段读回 + 末段空字节核对）。
 * @param index 对象索引（子索引固定 0）。
 * @param expectData/expectSize 对象应有的内容。
 * @return 全部断言通过 true（任何一条红返回 false，调用方不再接着跑）。
 */
static bool xethercatTestSlaveUploadSegmented(int* pass, int* fail, XEtherCATSlave* slave,
                                              uint16_t index, const uint8_t* expectData,
                                              uint32_t expectSize)
{
    uint8_t frame[XETHERCAT_MAX_MAILBOX];
    uint8_t reply[XETHERCAT_MAX_MAILBOX];
    uint8_t got[XETHERCAT_MAX_SDO_BYTES];
    char text[160];
    uint16_t payload;
    uint32_t total = 0u;
    uint32_t first = 0u;
    uint32_t offset = 0u;
    uint8_t toggle = 0u;
    uint32_t segNo = 0u;
    bool cond;
    bool ok = true;

    memset(got, 0, sizeof(got));
    xethercatTestSlaveMbxFrame(frame, 10u, 0x04u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, index, 0u, NULL, 0u);
    if (!xethercatTestSlaveMbxSend(slave, frame, 10u)) return false;
    payload = xethercatTestSlaveMbxRecv(slave, reply, (uint32_t)sizeof(reply));
    if (payload >= 10u) total = XEtherCAT_readU32(reply + 12u);
    if (payload >= 16u) first = (uint32_t)(payload - 10u); /* 发起响应自带的首段 */
    XSnprintf(text, sizeof(text), "11b-c 上传发起 0x%04X：命令 0x41 / 总长 %u / 首段 %u",
              (unsigned)index, (unsigned)total, (unsigned)first);
    cond = payload >= 10u && payload <= 128u && reply[8] == 0x41u &&
           XEtherCAT_readU16(reply + 9u) == index && reply[11] == 0u &&
           total == expectSize && expectSize > 4u;
    XETHERCAT_CHECK(pass, fail, cond, text);
    if (!cond) return false;
    if (first > 0u && first <= expectSize) memcpy(got, reply + 16u, (size_t)first);
    offset = first;

    while (offset < total && ok) {
        uint32_t chunk = (total - offset) > 7u ? 7u : (total - offset);
        bool last = (offset + chunk == total);
        uint32_t dataBytes;
        uint8_t unused = (last && chunk < 7u) ? (uint8_t)(7u - chunk) : 0u;
        uint8_t cmdExpect;

        xethercatTestSlaveMbxSegmentFrame(frame, 10u, 0x05u,
                                          (uint8_t)((uint8_t)XEtherCATSdoCommand_UploadSegment |
                                                    toggle),
                                          NULL, 0u);
        ok = xethercatTestSlaveMbxSend(slave, frame, 10u);
        if (!ok) break;
        payload = xethercatTestSlaveMbxRecv(slave, reply, (uint32_t)sizeof(reply));
        dataBytes = payload >= 3u ? (uint32_t)(payload - 3u) : 0u;
        if (payload == 10u && dataBytes == 7u)
            dataBytes = 7u - ((uint32_t)(reply[8] >> 1) & 0x07u);
        cmdExpect = (uint8_t)(toggle | (uint8_t)(last ? XETHERCAT_SDO_LAST_SEGMENT : 0u) |
                              (uint8_t)(unused << XETHERCAT_SDO_UNUSED_SHIFT));
        if (payload >= 3u && dataBytes > 0u && offset + dataBytes <= total)
            memcpy(got + offset, reply + 9u, (size_t)dataBytes);
        XSnprintf(text, sizeof(text),
                  "11b-c 上传段 %u（0x%04X）：响应 0x%02X / %u 字节 / toggle",
                  (unsigned)segNo, (unsigned)index, (unsigned)reply[8],
                  (unsigned)dataBytes);
        cond = payload >= 3u && reply[8] == cmdExpect && dataBytes == chunk;
        XETHERCAT_CHECK(pass, fail, cond, text);
        if (!cond) {
            ok = false;
            break;
        }
        offset += chunk;
        toggle ^= (uint8_t)XETHERCAT_SDO_TOGGLE_BIT;
        ++segNo;
    }
    XSnprintf(text, sizeof(text), "11b-c 上传 0x%04X：%u 段逐字节与对象字典一致",
              (unsigned)index, (unsigned)segNo);
    cond = ok && offset == total && total == expectSize &&
           memcmp(got, expectData, (size_t)expectSize) == 0;
    XETHERCAT_CHECK(pass, fail, cond, text);
    return cond;
}

/**
 * @brief 11b：完整的 SDO 分段下载（发起可带首段 + 逐段写 + 末段空字节 + 读回比对）。
 * @param firstBytes 发起帧里携带的首段字节数（0..8）。
 */
static bool xethercatTestSlaveDownloadSegmented(int* pass, int* fail, XEtherCATSlave* slave,
                                                uint16_t index, uint8_t* host, uint32_t size,
                                                const uint8_t* source, uint32_t firstBytes)
{
    uint8_t frame[XETHERCAT_MAX_MAILBOX];
    uint8_t reply[XETHERCAT_MAX_MAILBOX];
    uint8_t initData[4u + 8u];
    char text[160];
    uint16_t payload;
    uint32_t offset;
    uint32_t remaining;
    uint8_t toggle = 0u;
    uint32_t segNo = 0u;
    bool cond;
    bool ok = true;

    if (firstBytes > 8u) firstBytes = 8u;
    memset(initData, 0, sizeof(initData));
    XEtherCAT_writeU32(initData, size);
    if (firstBytes > 0u) memcpy(initData + 4u, source, (size_t)firstBytes);
    payload = (uint16_t)(10u + firstBytes);
    xethercatTestSlaveMbxFrame(frame, payload, 0x06u, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadInit, index, 0u, initData,
                               (uint16_t)(4u + firstBytes));
    if (!xethercatTestSlaveMbxSend(slave, frame, payload)) return false;
    payload = xethercatTestSlaveMbxRecv(slave, reply, (uint32_t)sizeof(reply));
    XSnprintf(text, sizeof(text), "11b-d 下载发起 0x%04X：响应 0x60 / 总长 %u",
              (unsigned)index, (unsigned)size);
    cond = payload == 10u && reply[8] == 0x60u &&
           XEtherCAT_readU16(reply + 9u) == index && reply[11] == 0u;
    XETHERCAT_CHECK(pass, fail, cond, text);
    if (!cond) return false;

    offset = firstBytes;
    remaining = size - firstBytes;
    while (remaining > 0u && ok) {
        uint32_t chunk;
        bool last;
        uint8_t unused;
        uint8_t cmd;

        if (remaining > 23u) {
            chunk = 23u;
            last = false;
        } else if (remaining > 7u) {
            /* 留 5 字节给末段，专门走“末段不足 7 字节”的空字节指示。 */
            chunk = remaining - 5u;
            last = false;
        } else {
            chunk = remaining;
            last = true;
        }
        unused = (last && chunk < 7u) ? (uint8_t)(7u - chunk) : 0u;
        cmd = (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadSegment | toggle |
                        (uint8_t)(last ? XETHERCAT_SDO_LAST_SEGMENT : 0u) |
                        (uint8_t)(unused << XETHERCAT_SDO_UNUSED_SHIFT));
        payload = (uint16_t)((last && chunk < 7u) ? 10u : (3u + chunk));
        xethercatTestSlaveMbxSegmentFrame(frame, payload, 0x07u, cmd, source + offset,
                                          (uint16_t)chunk);
        ok = xethercatTestSlaveMbxSend(slave, frame, payload);
        if (!ok) break;
        payload = xethercatTestSlaveMbxRecv(slave, reply, (uint32_t)sizeof(reply));
        XSnprintf(text, sizeof(text), "11b-d 下载段 %u（0x%04X）：响应 0x%02X / %u 字节",
                  (unsigned)segNo, (unsigned)index, (unsigned)reply[8], (unsigned)chunk);
        cond = payload == 10u &&
               reply[8] == (uint8_t)((uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse |
                                     toggle);
        XETHERCAT_CHECK(pass, fail, cond, text);
        if (!cond) {
            ok = false;
            break;
        }
        offset += chunk;
        remaining -= chunk;
        toggle ^= (uint8_t)XETHERCAT_SDO_TOGGLE_BIT;
        ++segNo;
    }
    XSnprintf(text, sizeof(text), "11b-d 下载 0x%04X：%u 段逐字节读回一致", (unsigned)index,
              (unsigned)segNo);
    cond = ok && offset == size && remaining == 0u &&
           memcmp(host, source, (size_t)size) == 0;
    XETHERCAT_CHECK(pass, fail, cond, text);
    return cond;
}

/** @brief 11b：断言一次 SDO 中止响应（命令 0x80 + 索引/子索引 + 中止码）。 */
static void xethercatTestSlaveAbortCheck(int* pass, int* fail, XEtherCATSlave* slave,
                                         const uint8_t* frame, uint16_t payloadLen,
                                         uint16_t index, uint8_t subIndex, uint32_t code,
                                         const char* desc)
{
    uint8_t reply[XETHERCAT_MAX_MAILBOX];
    uint16_t payload;
    bool cond;

    if (!xethercatTestSlaveMbxSend(slave, frame, payloadLen)) {
        XETHERCAT_CHECK(pass, fail, false, desc);
        return;
    }
    payload = xethercatTestSlaveMbxRecv(slave, reply, (uint32_t)sizeof(reply));
    cond = payload == 10u && reply[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
           XEtherCAT_readU16(reply + 9u) == index && reply[11] == subIndex &&
           XEtherCAT_readU32(reply + 12u) == code;
    XETHERCAT_CHECK(pass, fail, cond, desc);
}

/**
 * @brief 11b：从站邮箱 / CoE SDO 服务器 / AL 状态机回归。
 * @details 覆盖：AL 状态推进与 SM/FMMU/EEPROM/过程数据就绪判定、错误码与
 *          ACK 清错；SM0→CoE→SM1 邮箱路径；expedited / 分段上传下载、
 *          翻转位、末段空字节、容量与对象访问中止码；固件侧五类计数。
 */
static bool xethercatTestSlaveMailbox(int* pass, int* fail)
{
    XEtherCATSlave slave;
    XEtherCATSlave slave2;
    XEtherCATSlaveOdEntry entries[11];
    XEtherCATSlaveOd od;
    uint32_t identity[4] = { 0x00000B95u, 0x00000008u, 0x00000001u, 0x12345678u };
    uint16_t rxAssign = 0x1A00u;
    uint8_t host200[256];
    uint8_t host113[113];
    uint8_t host256[256];
    uint8_t woHost[4];
    uint8_t src200[256];
    uint8_t src113[113];
    uint8_t src256[256];
    const char name[] = "ZS-DIO-R-5A-8-ETHERCAT";
    uint8_t frame[XETHERCAT_MAX_MAILBOX];
    uint8_t reply[XETHERCAT_MAX_MAILBOX];
    uint8_t data[16];
    uint16_t payload = 0u;
    uint32_t reads0;
    uint32_t writes0;
    uint32_t aborts0;
    uint32_t segs0;
    uint32_t recvAborts0;
    uint32_t i;
    bool cond;

    XPrintf("========== 11b. 从站邮箱 / CoE SDO / AL 状态机 ==========\n");

    /* ---- 夹具：自定义字典（身份 + 0x1008 名字 + 0x1C12 + 200/113/256 字节对象
     *      + 只写对象 0x2003）。0x2000 的 200 字节对象放在 256 字节缓冲里。 ---- */
    memset(entries, 0, sizeof(entries));
    memset(host200, 0, sizeof(host200));
    memset(host113, 0, sizeof(host113));
    memset(host256, 0, sizeof(host256));
    memset(woHost, 0, sizeof(woHost));
    for (i = 0u; i < 256u; ++i) {
        src200[i] = (uint8_t)(i * 3u + 1u);
        src256[i] = (uint8_t)(i * 5u + 2u);
    }
    for (i = 0u; i < 113u; ++i) src113[i] = (uint8_t)(i * 7u + 3u);

    entries[0].m_index = 0x1000u;
    entries[0].m_bitLen = 32u;
    entries[0].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadOnly;
    entries[0].m_value = 8u;
    entries[1].m_index = 0x1008u;
    entries[1].m_bitLen = (uint16_t)(sizeof(name) * 8u);
    entries[1].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadOnly;
    entries[1].m_data = (void*)name;
    for (i = 0u; i < 4u; ++i) {
        entries[2u + i].m_index = 0x1018u;
        entries[2u + i].m_subIndex = (uint8_t)(i + 1u);
        entries[2u + i].m_maxSub = 4u;
        entries[2u + i].m_bitLen = 32u;
        entries[2u + i].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadOnly;
        entries[2u + i].m_data = &identity[i];
    }
    entries[6].m_index = 0x1C12u;
    entries[6].m_subIndex = 1u;
    entries[6].m_maxSub = 1u;
    entries[6].m_bitLen = 16u;
    entries[6].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadWrite;
    entries[6].m_data = &rxAssign;
    entries[7].m_index = 0x2000u;
    entries[7].m_bitLen = (uint16_t)(200u * 8u);
    entries[7].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadWrite;
    entries[7].m_data = host200;
    entries[8].m_index = 0x2001u;
    entries[8].m_bitLen = (uint16_t)(113u * 8u);
    entries[8].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadWrite;
    entries[8].m_data = host113;
    entries[9].m_index = 0x2002u;
    entries[9].m_bitLen = (uint16_t)(256u * 8u);
    entries[9].m_access = (uint8_t)XEtherCATSlaveOdAccess_ReadWrite;
    entries[9].m_data = host256;
    entries[10].m_index = 0x2003u;
    entries[10].m_bitLen = 32u;
    entries[10].m_access = (uint8_t)XEtherCATSlaveOdAccess_WriteOnly;
    entries[10].m_data = woHost;
    memset(&od, 0, sizeof(od));
    od.m_entries = entries;
    od.m_count = 11u;

    /* ---- 11b-a. AL 状态机（软件 ESC + 自定义字典） ---- */
    memset(&slave, 0, sizeof(slave));
    memset(&slave2, 0, sizeof(slave2));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_init(&slave, &od, NULL, NULL),
                    "11b-a1 协议栈初始化（内置软件 ESC + 对象字典）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_state(&slave) == XEtherCATState_Init &&
                    XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_NONE,
                    "11b-a1 初始状态 INIT / 状态码 0");

    /* setIdentity：传入与宿主初值不同的一组身份——OD 半边（宿主就是
     * identity[]）只有真的写宿主才可能变绿，SII 镜像字同批核对。 */
    XEtherCATSlave_setIdentity(&slave, 0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u);
    cond = identity[0] == 0x11111111u && identity[1] == 0x22222222u &&
           identity[2] == 0x33333333u && identity[3] == 0x44444444u &&
           slave.m_softEsc.m_sii[0x08] == 0x1111u && slave.m_softEsc.m_sii[0x09] == 0x1111u &&
           slave.m_softEsc.m_sii[0x0A] == 0x2222u && slave.m_softEsc.m_sii[0x0B] == 0x2222u &&
           slave.m_softEsc.m_sii[0x0C] == 0x3333u && slave.m_softEsc.m_sii[0x0D] == 0x3333u &&
           slave.m_softEsc.m_sii[0x0E] == 0x4444u && slave.m_softEsc.m_sii[0x0F] == 0x4444u;
    if (!cond)
        XPrintf("       [diag] setIdentity id=0x%08X/0x%08X/0x%08X/0x%08X "
                "sii=0x%04X/0x%04X/0x%04X/0x%04X/0x%04X/0x%04X/0x%04X/0x%04X usesSoft=%u\n",
                (unsigned)identity[0], (unsigned)identity[1], (unsigned)identity[2],
                (unsigned)identity[3], (unsigned)slave.m_softEsc.m_sii[0x08],
                (unsigned)slave.m_softEsc.m_sii[0x09], (unsigned)slave.m_softEsc.m_sii[0x0A],
                (unsigned)slave.m_softEsc.m_sii[0x0B], (unsigned)slave.m_softEsc.m_sii[0x0C],
                (unsigned)slave.m_softEsc.m_sii[0x0D], (unsigned)slave.m_softEsc.m_sii[0x0E],
                (unsigned)slave.m_softEsc.m_sii[0x0F], (unsigned)slave.m_usesSoftEsc);
    XETHERCAT_CHECK(pass, fail, cond,
                    "11b-a1 setIdentity 同时写 OD 0x1018 变量与 SII 镜像字");

    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm0, 0x1000u, 32u,
                                              0x26u),
                    "11b-a2 写 SM0 邮箱窗口（0x1000/32、控制字 0x26）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm1, 0x1020u, 16u,
                                              0x22u),
                    "11b-a2 写 SM1 邮箱窗口（0x1020/16、控制字 0x22）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc, (uint16_t)XEtherCATReg_EepromConfig,
                                             0x01u),
                    "11b-a2 EEPROM 配置 0x0500 写 1（归 PDI）");

    g_slaveAlHookCount = 0;
    XEtherCATSlave_setAlHook(&slave, xethercatTestSlaveAlHook, NULL);
    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0002u, XEtherCATState_PreOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                             "11b-a3 SM0/SM1 激活 + EEPROM 归 PDI → PREOP 受理、码 0");
    XETHERCAT_CHECK(pass, fail,
                    g_slaveAlHookCount == 1 && g_slaveAlHookFrom == XEtherCATState_Init &&
                    g_slaveAlHookTo == XEtherCATState_PreOp,
                    "11b-a3 状态变化回调（INIT→PREOP）只发一次");

    /* 软件 ESC 邮箱 pending 的负向口径：从 SM0 起始地址起的写事务覆盖不足
     * 6 字节邮箱头（或起点不在 SM0 起始地址）都不算收到一帧。 */
    memset(data, 0, sizeof(data));
    data[0] = 0x02u;
    data[5] = 0x03u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave.m_esc, 0x1000u, data, 5u) &&
                    !XEtherCATSlaveSoftwareEsc_mailboxPending(&slave.m_softEsc) &&
                    (slave.m_softEsc.m_regs[0x0805u] & 0x08u) == 0u,
                    "11b-a8 写 SM0 起 5 字节（不足邮箱头）不置 pending/满位");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc, 0x1005u, 0x00u) &&
                    !XEtherCATSlaveSoftwareEsc_mailboxPending(&slave.m_softEsc) &&
                    (slave.m_softEsc.m_regs[0x0805u] & 0x08u) == 0u,
                    "11b-a8 补写第 6 字节（起点不在 SM0 起始地址）也不置 pending");

    /* 第二实例：缺 EEPROM 0x0500=1 时拒绝 PREOP（0x001D），ACK 清错误位。
     * AL 用例按施工单用“软件 ESC + 默认 ZS-DIO 对象字典”（od = NULL）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_init(&slave2, NULL, NULL, NULL),
                    "11b-a4 第二实例初始化（缺 EEPROM 场景）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave2, (uint16_t)XEtherCATReg_Sm0, 0x1000u,
                                              32u, 0x26u) &&
                    xethercatTestSlaveSmBlock(&slave2, (uint16_t)XEtherCATReg_Sm1, 0x1020u,
                                              16u, 0x22u),
                    "11b-a4 第二实例写 SM0/SM1 窗口（不写 EEPROM 0x0500）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0002u, XEtherCATState_Init,
                             0x001Du, 0x0011u,
                             "11b-a4 缺 EEPROM 0x0500=1 请求 PREOP → 错误位 + 0x001D");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0011u, XEtherCATState_Init,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0001u,
                              "11b-a4 写 0x11（INIT+ACK）清错误位与状态码（不改状态）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave2.m_esc, (uint16_t)XEtherCATReg_EepromConfig,
                                             0x01u),
                    "11b-a4 补写 EEPROM 0x0500=1");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0002u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a4 ACK 后重试 PREOP 受理");

    /* SAFEOP 就绪判定：SM2/SM3 激活 + 输出/输入 FMMU。 */
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_PreOp,
                              0x001Du, 0x0012u,
                              "11b-a5 缺 SM2 请求 SAFEOP → 错误位 + 0x001D");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0012u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a5 写 0x12（PREOP+ACK）清错误位");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave2, (uint16_t)XEtherCATReg_Sm2, 0x1100u, 2u,
                                              0x24u),
                    "11b-a5 写 SM2（0x1100/2、控制字 0x24）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_PreOp,
                              0x001Eu, 0x0012u,
                              "11b-a5 缺 SM3 请求 SAFEOP → 错误位 + 0x001E");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0012u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a5 写 0x12（PREOP+ACK）清错误位（缺 SM3 场景）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave2, (uint16_t)XEtherCATReg_Sm3, 0x1180u, 2u,
                                              0x20u),
                    "11b-a5 写 SM3（0x1180/2、控制字 0x20）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_PreOp,
                              0x0019u, 0x0012u,
                              "11b-a5 SM2/SM3 有但缺输出 FMMU → 错误位 + 0x0019");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0012u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a5 写 0x12（PREOP+ACK）清错误位（缺输出 FMMU 场景）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveFmmuBlock(&slave2, (uint16_t)XEtherCATReg_Fmmu0, 0u, 2u,
                                                0x1100u, 2u),
                    "11b-a5 写输出 FMMU0（逻辑 0/2 → 物理 0x1100、类型 2）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_PreOp,
                              0x0018u, 0x0012u,
                              "11b-a5 缺输入 FMMU 请求 SAFEOP → 错误位 + 0x0018");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0012u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a5 写 0x12（PREOP+ACK）清错误位（缺输入 FMMU 场景）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveFmmuBlock(&slave2, (uint16_t)(XEtherCATReg_Fmmu0 + 16u),
                                                2u, 2u, 0x1180u, 1u),
                    "11b-a5 写输入 FMMU1（逻辑 2/2 → 物理 0x1180、类型 1）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_SafeOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0004u,
                              "11b-a5 SM2/SM3 + 输出/输入 FMMU 齐 → SAFEOP 受理");

    /* SAFEOP→SAFEOP 同状态重校（SOES 口径）：SM3 被关掉后降到 PREOP|ERR。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave2.m_esc,
                                             (uint16_t)(XEtherCATReg_Sm3 + 6u), 0x00u),
                    "11b-a6 清 SM3 激活位（0x081E bit0 = 0）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0014u, XEtherCATState_PreOp,
                              0x001Eu, 0x0012u,
                              "11b-a6 同状态重校失败 → 降到 PREOP|ERR + 0x001E");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0012u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a6 写 0x12（PREOP+ACK）清错误位（重校失败后）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave2, (uint16_t)XEtherCATReg_Sm3, 0x1180u, 2u,
                                              0x20u),
                    "11b-a6 恢复 SM3 激活位");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_SafeOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0004u,
                              "11b-a6 SM3 恢复后重进 SAFEOP");

    /* SAFEOP→OP：过程数据至少见过一帧。 */
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0008u, XEtherCATState_SafeOp,
                              0x002Bu, 0x0014u,
                              "11b-a6 没见过过程数据请求 OP → 错误位 + 0x002B");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0014u, XEtherCATState_SafeOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0004u,
                              "11b-a6 写 0x14（SAFEOP+ACK）清错误位");
    data[0] = 0x5Au;
    data[1] = 0x00u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave2.m_esc, 0x1100u, data, 2u),
                    "11b-a6 写 SM2 过程数据窗口（0x1100/2）");
    XEtherCATSlave_run(&slave2); /* 同步“见过过程数据”标志 */
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0008u, XEtherCATState_Op,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0008u,
                              "11b-a6 见过过程数据后请求 OP → OP 受理");

    /* 非法切换 / BOOT 不支持；回 INIT 清“见过过程数据”，第二轮进 OP 重新
     * 要求过程数据（SOES requireFirstFrame 同款语义）。 */
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0001u, XEtherCATState_Init,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0001u,
                              "11b-a7 OP→INIT 回退受理（裸 INIT 兼作错误确认）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0002u, XEtherCATState_PreOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0002u,
                              "11b-a7 第二轮 INIT→PREOP（SM0/SM1 + EEPROM 仍在位）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_SafeOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0004u,
                              "11b-a7 第二轮 PREOP→SAFEOP（SM2/SM3 + FMMU 仍在位）");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0008u, XEtherCATState_SafeOp,
                              0x002Bu, 0x0014u,
                              "11b-a7 第二轮无新过程数据请求 OP → 仍拒 0x002B");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0014u, XEtherCATState_SafeOp,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0004u,
                              "11b-a7 写 0x14（SAFEOP+ACK）清错误位（第二轮）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave2.m_esc, 0x1100u, data, 2u),
                    "11b-a7 第二轮写 SM2 过程数据窗口");
    XEtherCATSlave_run(&slave2);
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0008u, XEtherCATState_Op,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0008u,
                              "11b-a7 第二轮见过过程数据后进 OP");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0001u, XEtherCATState_Init,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0001u,
                              "11b-a7 第二轮 OP→INIT");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0004u, XEtherCATState_Init,
                              0x0011u, 0x0011u,
                              "11b-a7 INIT→SAFEOP 非法切换 → 错误位 + 0x0011");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0011u, XEtherCATState_Init,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0001u,
                              "11b-a7 写 0x11（INIT+ACK）清错误位");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0003u, XEtherCATState_Init,
                              0x0013u, 0x0011u,
                              "11b-a7 请求 BOOT（不支持）→ 错误位 + 0x0013");
    xethercatTestSlaveAlStep(pass, fail, &slave2, 0x0001u, XEtherCATState_Init,
                              XETHERCAT_SLAVE_ALERR_NONE, 0x0001u,
                              "11b-a7 裸 INIT（0x01，不带 ACK）也清错误位");

    /* ---- 11b-b. 邮箱 + SDO expedited（上传 0x1018:1 / 下载 0x1C12:1） ---- */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x05u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1018u, 1u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u) &&
           xethercatTestSlaveMailboxFull(&slave) &&
           XEtherCATSlave_mailboxLength(&slave) == 10u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11b-b 上传发起 0x1018:1：SM1 满位 + 记录长度 10");
    payload = xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == 0x43u &&
                    XEtherCAT_readU16(reply + 9u) == 0x1018u && reply[11] == 1u &&
                    XEtherCAT_readU32(reply + 12u) == identity[0] &&
                    (reply[5] & 0x0Fu) == XETHERCAT_MBXT_COE &&
                    (reply[5] & 0xF0u) == 0x50u,
                    "11b-b 上传 0x1018:1 应答：命令 0x43 / 索引/子索引 / VendorId / 计数器回显");
    XETHERCAT_CHECK(pass, fail, !xethercatTestSlaveMailboxFull(&slave),
                    "11b-b 读走 SM1 邮箱后“满”位清除");

    /* 2 字节对象的 expedited 上传：命令 0x4B（尺寸指示 2 字节 / 空 2 字节）。 */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x1Cu, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1C12u, 1u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == 0x4Bu &&
                    XEtherCAT_readU16(reply + 9u) == 0x1C12u && reply[11] == 1u &&
                    XEtherCAT_readU16(reply + 12u) == rxAssign,
                    "11b-b 上传 0x1C12:1（2 字节 expedited）：命令 0x4B / 分配值");

    data[0] = 0x01u;
    data[1] = 0x1Au; /* 0x1A01 */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x06u, 2u,
                               xethercatTestSlaveExpeditedCommand(2u), 0x1C12u, 1u,
                               data, 2u);
    XETHERCAT_CHECK(pass, fail, xethercatTestSlaveMbxSend(&slave, frame, 10u),
                    "11b-b 下载发起 0x1C12:1=0x1A01 受理");
    payload = xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply));
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == 0x60u &&
                    XEtherCAT_readU16(reply + 9u) == 0x1C12u && reply[11] == 1u &&
                    rxAssign == 0x1A01u,
                    "11b-b 下载 0x1C12:1 应答 0x60 且对象变量真的写成 0x1A01");
    data[0] = 0x00u;
    data[1] = 0x1Au; /* 恢复 0x1A00 */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x07u, 2u,
                               xethercatTestSlaveExpeditedCommand(2u), 0x1C12u, 1u,
                               data, 2u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveMbxSend(&slave, frame, 10u) &&
                    xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) == 10u &&
                    reply[8] == 0x60u,
                    "11b-b 下载 0x1C12:1=0x1A00 恢复受理");
    /* 边界：4 字节写 16 位对象 → 0x06070010。 */
    memset(data, 0, sizeof(data));
    xethercatTestSlaveMbxFrame(frame, 10u, 0x08u, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadExpedited, 0x1C12u, 1u,
                               data, 4u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x1C12u, 1u,
                                 0x06070010u,
                                 "11b-b 写 4 字节到 16 位对象 → 中止 0x06070010");

    /* ---- 11b-c. 分段上传（0x1008 名字 / 0x2000 200 字节） ---- */
    memcpy(host200, src200, 200u); /* 对象内容 = 期望上传的数据 */
    (void)xethercatTestSlaveUploadSegmented(pass, fail, &slave, 0x1008u,
                                            (const uint8_t*)name, (uint32_t)sizeof(name));
    (void)xethercatTestSlaveUploadSegmented(pass, fail, &slave, 0x2000u, src200, 200u);

    /* 段请求翻转位重复 → 中止 0x05030000（同一段请求发两次）。 */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x09u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x2000u, 0u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == 0x41u,
                    "11b-c 翻转位重复用例：上传发起（0x2000）受理");
    xethercatTestSlaveMbxSegmentFrame(frame, 10u, 0x0Au,
                                      (uint8_t)XEtherCATSdoCommand_UploadSegment, NULL, 0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload >= 3u && reply[8] == 0x00u,
                    "11b-c 首段请求（toggle 0）受理：响应 0x00");
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU16(reply + 9u) == 0x2000u &&
                    XEtherCAT_readU32(reply + 12u) == 0x05030000u,
                    "11b-c 段请求翻转位重复 → 中止 0x05030000（索引回显）");

    /* 新发起清残留：先开一个分段下载，再用上传发起打断；随后下载段请求
     * 必须报“无在途”（0x05040001）而不是继续写对象。 */
    XEtherCAT_writeU32(data, 200u);
    xethercatTestSlaveMbxFrame(frame, 10u, 0x0Bu, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadInit, 0x2000u, 0u, data,
                               4u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveMbxSend(&slave, frame, 10u) &&
                    xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) == 10u,
                    "11b-c 新发起清理用例：分段下载发起受理");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x0Cu, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1018u, 1u, NULL,
                               0u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveMbxSend(&slave, frame, 10u) &&
                    xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) == 10u &&
                    reply[8] == 0x43u,
                    "11b-c 新上传发起受理（expedited）");
    xethercatTestSlaveMbxSegmentFrame(frame, 10u, 0x0Du,
                                      (uint8_t)XEtherCATSdoCommand_DownloadSegment, NULL, 0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU32(reply + 12u) == 0x05040001u,
                    "11b-c 新发起清掉残留分段状态（下载段请求报无在途 0x05040001）");

    /* ---- 11b-d. 分段下载（200 / 113 / 256 字节，读回逐字节一致） ---- */
    (void)xethercatTestSlaveDownloadSegmented(pass, fail, &slave, 0x2000u, host200, 200u,
                                              src200, 0u);
    (void)xethercatTestSlaveDownloadSegmented(pass, fail, &slave, 0x2001u, host113, 113u,
                                              src113, 5u);
    (void)xethercatTestSlaveDownloadSegmented(pass, fail, &slave, 0x2002u, host256, 256u,
                                              src256, 0u);

    /* 超容量：声明 300 > 256 → 中止 0x06070010。 */
    memset(reply, 0, sizeof(reply));
    XEtherCAT_writeU32(data, 300u);
    xethercatTestSlaveMbxFrame(frame, 10u, 0x0Eu, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadInit, 0x2002u, 0u, data,
                               4u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x2002u, 0u, 0x06070010u,
                                 "11b-d 声明 300 字节 > 对象 256 字节 → 中止 0x06070010");

    /* 下载段翻转位不符：发起后首个段请求用 toggle 0x10（期望 0）→ 0x05030000。 */
    XEtherCAT_writeU32(data, 113u);
    xethercatTestSlaveMbxFrame(frame, 10u, 0x0Fu, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadInit, 0x2001u, 0u, data,
                               4u);
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveMbxSend(&slave, frame, 10u) &&
                    xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) == 10u,
                    "11b-d 翻转位用例：下载发起（0x2001）受理");
    xethercatTestSlaveMbxSegmentFrame(frame, 26u, 0x10u,
                                      (uint8_t)(XEtherCATSdoCommand_DownloadSegment |
                                                XETHERCAT_SDO_TOGGLE_BIT),
                                      src113, 23u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 26u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    XEtherCAT_readU16(reply + 9u) == 0x2001u &&
                    XEtherCAT_readU32(reply + 12u) == 0x05030000u,
                    "11b-d 下载首段翻转位不符（0x10，期望 0）→ 中止 0x05030000");

    /* ---- 11b-e. 对象访问中止码 / 未知命令与服务 ---- */
    xethercatTestSlaveMbxFrame(frame, 10u, 0x11u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x9999u, 0u, NULL,
                               0u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x9999u, 0u, 0x06020000u,
                                 "11b-e 读不存在的对象 0x9999 → 中止 0x06020000");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x1Du, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1C12u, 5u, NULL,
                               0u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x1C12u, 5u, 0x06090011u,
                                 "11b-e 越界子索引 0x1C12:5 → 中止 0x06090011");
    memset(data, 0, sizeof(data));
    xethercatTestSlaveMbxFrame(frame, 10u, 0x12u, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadExpedited, 0x1000u, 0u,
                               data, 4u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x1000u, 0u, 0x06010002u,
                                 "11b-e 写只读对象 0x1000 → 中止 0x06010002");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x13u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x2003u, 0u, NULL,
                               0u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x2003u, 0u, 0x06010001u,
                                 "11b-e 读只写对象 0x2003 → 中止 0x06010001");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x14u, 2u, 0xE0u, 0u, 0u, NULL, 0u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0u, 0u, 0x05040001u,
                                 "11b-e 未知 SDO 命令 0xE0 → 中止 0x05040001");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x15u, (uint16_t)XEtherCATCoeService_TxPdo,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1018u, 1u, NULL,
                               0u);
    xethercatTestSlaveAbortCheck(pass, fail, &slave, frame, 10u, 0x1018u, 1u, 0x05040001u,
                                 "11b-e 未知 CoE 服务（TxPDO）→ 中止 0x05040001");

    /* ---- 11b-f. 固件侧计数（每类各一条） ---- */
    reads0 = slave.m_coe.m_sdoReads;
    writes0 = slave.m_coe.m_sdoWrites;
    aborts0 = slave.m_coe.m_abortSent;
    segs0 = slave.m_coe.m_segments;
    recvAborts0 = slave.m_coe.m_abortReceived;

    xethercatTestSlaveMbxFrame(frame, 10u, 0x16u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x1018u, 1u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && slave.m_coe.m_sdoReads == reads0 + 1u,
                    "11b-f sdoReads：一次上传发起 +1（段请求不计）");

    memset(data, 0, sizeof(data));
    data[1] = 0x1Au;
    xethercatTestSlaveMbxFrame(frame, 10u, 0x17u, 2u,
                               xethercatTestSlaveExpeditedCommand(2u), 0x1C12u, 1u,
                               data, 2u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && slave.m_coe.m_sdoWrites == writes0 + 1u,
                    "11b-f sdoWrites：一次完成的下载 +1");

    /* 分段下载 0x2001：首段一条 → segments +1；随后主站中止帧收口。 */
    XEtherCAT_writeU32(data, 113u);
    xethercatTestSlaveMbxFrame(frame, 10u, 0x18u, 2u,
                               (uint8_t)XEtherCATSdoCommand_DownloadInit, 0x2001u, 0u, data,
                               4u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail, payload == 10u && reply[8] == 0x60u,
                    "11b-f 计数用例：分段下载发起受理");
    xethercatTestSlaveMbxSegmentFrame(frame, 26u, 0x19u,
                                      (uint8_t)XEtherCATSdoCommand_DownloadSegment, src113,
                                      23u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 26u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u &&
                    reply[8] == (uint8_t)XEtherCATSdoCommand_DownloadSegmentResponse &&
                    slave.m_coe.m_segments == segs0 + 1u,
                    "11b-f segments：一次成功下载段 +1");

    XEtherCAT_writeU32(data, 0x06010000u);
    xethercatTestSlaveMbxFrame(frame, 10u, 0x1Au, 2u,
                               (uint8_t)XEtherCATSdoCommand_Abort, 0x2001u, 0u, data, 4u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    XETHERCAT_CHECK(pass, fail,
                    cond && !xethercatTestSlaveMailboxFull(&slave) &&
                    slave.m_coe.m_abortReceived == recvAborts0 + 1u &&
                    slave.m_coe.m_lastAbortCode == 0x06010000u,
                    "11b-f abortReceived：主站中止帧 +1 且不回帧（SM1 不满）");

    xethercatTestSlaveMbxFrame(frame, 10u, 0x1Bu, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x9999u, 0u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    XETHERCAT_CHECK(pass, fail,
                    payload == 10u && reply[8] == (uint8_t)XEtherCATSdoCommand_Abort &&
                    slave.m_coe.m_abortSent == aborts0 + 1u,
                    "11b-f abortSent：一次中止响应 +1");

    /* ---- 11b-g. SM1 窗口大于邮箱缓冲：应答按 XETHERCAT_MAX_MAILBOX 夹取 ----
     * （主站可按 SII/ESI 把 SM1 配到 >128；不夹取的话 CoE 服务器会按 SM1
     *   实际长度写 128 字节应答缓冲之外的内存。） */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm1, 0x1020u,
                                              256u, 0x22u),
                    "11b-g 重配 SM1 窗口为 0x1020/256（DPRAM 内合法）");
    xethercatTestSlaveMbxFrame(frame, 10u, 0x20u, 2u,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest, 0x2000u, 0u, NULL,
                               0u);
    cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
    /* 夹取后邮箱数据容量 122：首段 = 112，普通响应 payload = 10+112 = 122。 */
    cond = payload == 122u && reply[8] == 0x41u &&
           XEtherCAT_readU32(reply + 12u) == 200u &&
           memcmp(reply + 16u, src200, 112u) == 0;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11b-g SM1=256 按 128 夹取：首段 112 字节（payload 122）");
    if (cond) {
        xethercatTestSlaveMbxSegmentFrame(frame, 10u, 0x21u,
                                          (uint8_t)XEtherCATSdoCommand_UploadSegment, NULL,
                                          0u);
        cond = xethercatTestSlaveMbxSend(&slave, frame, 10u);
        payload =
            cond ? xethercatTestSlaveMbxRecv(&slave, reply, (uint32_t)sizeof(reply)) : 0u;
        /* 剩余 88 字节 ≤ 122−3：一段发完并置最后段位（payload 3+88 = 91）。 */
        cond = payload == 91u && reply[8] == 0x01u &&
               memcmp(reply + 9u, src200 + 112u, 88u) == 0;
        XETHERCAT_CHECK(pass, fail, cond,
                        "11b-g 末段 88 字节一段发完（payload 91，最后段位）");
    }

    /* S12 起实例持有 EMCY 队列缓冲（XCircularQueue）：测试结束显式释放。 */
    XClassDeinit(&slave.m_emcy.m_queue);
    XClassDeinit(&slave2.m_emcy.m_queue);

    return (*fail == 0);
}

/* ==================== 从站过程数据 / 看门狗 / DC / SII / EMCY（11c） ==================== */

/** @brief 11c 的注入时间源（ns；用例直接改这个变量推进时间）。 */
static uint64_t g_xethercatSlaveTimeNs = 0u;

static uint64_t xethercatTestSlaveTime(void* ctx)
{
    (void)ctx;
    return g_xethercatSlaveTimeNs;
}

/** @brief 11c 输出回调记录（每次调用覆盖；len 取 min(len, 快照容量)）。 */
static int g_outHookCount = 0;
static uint16_t g_outHookLen = 0u;
static uint8_t g_outHookData[XETHERCAT_SLAVE_PD_SNAPSHOT];

static void xethercatTestSlaveOutHook(void* ctx, const uint8_t* data, uint16_t len)
{
    (void)ctx;
    ++g_outHookCount;
    g_outHookLen = len;
    memset(g_outHookData, 0, sizeof(g_outHookData));
    if (data != NULL && len > 0u) {
        uint16_t n = len < (uint16_t)XETHERCAT_SLAVE_PD_SNAPSHOT
                         ? len : (uint16_t)XETHERCAT_SLAVE_PD_SNAPSHOT;
        memcpy(g_outHookData, data, (size_t)n);
    }
}

/** @brief 11c SYNC 脉冲回调记录。 */
static int g_syncHookCount = 0;
static uint8_t g_syncHookLastIdx = 0u;
static uint32_t g_syncHookLastCount = 0u;

static void xethercatTestSlaveSyncHook(void* ctx, uint8_t syncIndex, uint32_t count)
{
    (void)ctx;
    ++g_syncHookCount;
    g_syncHookLastIdx = syncIndex;
    g_syncHookLastCount = count;
}

/** @brief 11c 复位回调记录（每个用例开头调）。 */
static void xethercatTestSlaveHooksReset(void)
{
    g_outHookCount = 0;
    g_outHookLen = 0u;
    memset(g_outHookData, 0, sizeof(g_outHookData));
    g_syncHookCount = 0;
    g_syncHookLastIdx = 0u;
    g_syncHookLastCount = 0u;
    g_xethercatSlaveTimeNs = 0u;
}

/** @brief 11c：读 64 位小端（DC 时间寄存器缓冲用）。 */
static uint64_t xethercatSlaveTestReadU64(const uint8_t* p)
{
    if (!p) return 0u;
    return (uint64_t)XEtherCAT_readU32(p) | ((uint64_t)XEtherCAT_readU32(p + 4u) << 32);
}

/** @brief 11c：写 64 位小端（DC 时间寄存器缓冲用）。 */
static void xethercatSlaveTestWriteU64(uint8_t* p, uint64_t v)
{
    if (!p) return;
    XEtherCAT_writeU32(p, (uint32_t)(v & 0xFFFFFFFFu));
    XEtherCAT_writeU32(p + 4u, (uint32_t)((v >> 32) & 0xFFFFFFFFu));
}

/**
 * @brief 11c-c：按主站 S1 SII 引擎口径读一段 SII 字（0x0502 命令 + 0x0508 数据）。
 * @details 每两个字一次读命令：6 字节命令写 → 状态读（推进忙/NACK 一次）→
 *          4 字节数据读。镜像外字地址读回 0（软件 ESC fail-closed 口径）。
 */
static bool xethercatTestSlaveSiiWords(XEtherCATSlave* slave, uint16_t wordAddr,
                                       uint16_t* outWords, uint32_t count)
{
    uint8_t cmd[6];
    uint8_t status[2];
    uint8_t data[4];
    uint32_t i;

    if (!slave || !outWords) return false;
    for (i = 0u; i < count; i += 2u) {
        memset(cmd, 0, sizeof(cmd));
        cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
        XEtherCAT_writeU16(cmd + 2u, (uint16_t)(wordAddr + i));
        if (!XEtherCATSlaveEsc_writeBlock(&slave->m_esc,
                                          (uint16_t)XEtherCATReg_EepromControl, cmd, 6u))
            return false;
        if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc,
                                         (uint16_t)XEtherCATReg_EepromStatus, status, 2u))
            return false;
        if ((XEtherCAT_readU16(status) &
             (XETHERCAT_EEPROM_BUSY | XETHERCAT_EEPROM_NACK)) != 0u)
            return false;
        memset(data, 0, sizeof(data));
        if (!XEtherCATSlaveEsc_readBlock(&slave->m_esc,
                                         (uint16_t)XEtherCATReg_EepromData, data, 4u))
            return false;
        outWords[i] = XEtherCAT_readU16(data);
        if (i + 1u < count) outWords[i + 1u] = XEtherCAT_readU16(data + 2u);
    }
    return true;
}

/**
 * @brief 11c-a：过程数据（SM2/SM3 + FMMU → OD 映射/输出回调/setInputs/快照）
 *        与 SM 看门狗（超时 0x001B + 输出安全值 + 重发 LRW 清错误）。
 */
static bool xethercatTestSlavePdoWatchdog(int* pass, int* fail)
{
    XEtherCATSlave slave;
    XEtherCATSlave slave2;
    uint8_t data[8];
    uint8_t out[8];
    uint8_t snap[8];
    uint16_t wkc = 0u;
    uint64_t value = 0u;
    uint32_t bits = 0u;
    uint32_t abortCode = 0u;
    uint16_t status = 0u;
    uint16_t ticks = 0u;
    bool cond;

    XPrintf("========== 11c-a. 从站过程数据（LRW→OD 映射/回调）与 SM 看门狗 ==========\n");
    xethercatTestSlaveHooksReset();
    memset(&slave, 0, sizeof(slave));
    memset(&slave2, 0, sizeof(slave2));
    memset(data, 0, sizeof(data));
    memset(out, 0, sizeof(out));
    memset(snap, 0, sizeof(snap));
    g_xethercatSlaveTimeNs = 1000000u; /* 1 ms */

    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_init(&slave, NULL, NULL, NULL),
                    "11c-a1 协议栈初始化（内置软件 ESC + 缺省 ZS-DIO 字典）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm0, 0x1000u,
                                              32u, 0x26u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm1, 0x1020u,
                                              16u, 0x22u),
                    "11c-a1 写 SM0/SM1 邮箱窗口");
    /* SM2 控制字 0x64 = 0x24 | bit6（看门狗触发位）。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm2, 0x1100u,
                                              2u, 0x64u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm3, 0x1180u,
                                              2u, 0x20u),
                    "11c-a1 写 SM2（控制字 0x64 带 bit6）/SM3 过程数据窗口");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveFmmuBlock(&slave, (uint16_t)XEtherCATReg_Fmmu0, 0u,
                                                2u, 0x1100u, 2u) &&
                    xethercatTestSlaveFmmuBlock(&slave,
                                                (uint16_t)(XEtherCATReg_Fmmu0 + 16u), 2u,
                                                2u, 0x1180u, 1u),
                    "11c-a1 写输出 FMMU0 / 输入 FMMU1");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_EepromConfig, 0x01u),
                    "11c-a1 EEPROM 0x0500 = 1（归 PDI）");
    XEtherCATSlave_setOutputHook(&slave, xethercatTestSlaveOutHook, NULL);
    XEtherCATSlave_setTimeFn(&slave, xethercatTestSlaveTime, NULL);

    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0002u, XEtherCATState_PreOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0002u, "11c-a2 PREOP 受理");
    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0004u, XEtherCATState_SafeOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0004u, "11c-a3 SAFEOP 受理");

    data[0] = 0xA5u;
    data[1] = 0x3Cu;
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_setInputs(&slave, data, 2u),
                    "11c-a3 setInputs 2 字节受理（SM3 窗口内）");
    abortCode = 0u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveOd_read(slave.m_od, 0x6000u, 1u, &value, &bits,
                                          &abortCode) &&
                    abortCode == 0u && value == 0xA5u,
                    "11c-a3 setInputs 字节 0 映射进 OD 0x6000:01");

    /* 裸帧 LRW 4 字节：逻辑 0..1 → SM2（出）、2..3 → SM3（入）。 */
    data[0] = 0x12u;
    data[1] = 0x34u;
    data[2] = 0x00u;
    data[3] = 0x00u;
    cond = xethercatTestSoftEscExchange(&slave.m_softEsc,
                                        (uint8_t)XEtherCATCommand_LRW, 0u, 0u, data, 4u,
                                        &wkc, out, (uint16_t)sizeof(out), NULL, NULL);
    cond = cond && wkc == 3u && out[0] == 0x12u && out[1] == 0x34u &&
           out[2] == 0xA5u && out[3] == 0x3Cu;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-a4 LRW 4 字节：WKC=3、输出回显 + setInputs 输入进应答");
    XEtherCATSlave_run(&slave);
    cond = g_outHookCount == 1 && g_outHookLen == 2u && g_outHookData[0] == 0x12u &&
           g_outHookData[1] == 0x34u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-a4 LRW 后 run：输出回调带 SM2 内容（2 字节）");
    abortCode = 0u;
    cond = XEtherCATSlaveOd_read(slave.m_od, 0x7000u, 1u, &value, &bits, &abortCode) &&
           abortCode == 0u && value == 0x12u;
    abortCode = 0u;
    cond = cond && XEtherCATSlaveOd_read(slave.m_od, 0x7000u, 2u, &value, &bits,
                                         &abortCode) &&
           abortCode == 0u && value == 0x34u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-a4 SM2 字节映射进 OD 0x7000:01/:02（0x12/0x34）");
    memset(snap, 0, sizeof(snap));
    cond = XEtherCATSlave_processData(&slave, snap, (uint32_t)sizeof(snap)) == 2u &&
           snap[0] == 0x12u && snap[1] == 0x34u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-a4 过程数据快照 = 最近一次输出");

    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0008u, XEtherCATState_Op,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0008u,
                             "11c-a5 见过过程数据后进 OP");

    /* 看门狗：0x0420 = 10 拍（1 ms，主站 S8 口径 ms×10）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM,
                                              10u) &&
                    XEtherCATSlaveEsc_read16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM,
                                             &ticks) &&
                    ticks == 10u,
                    "11c-a5 0x0420 写 10 拍读回（u16，主站 S8 同口径）");
    g_xethercatSlaveTimeNs += 1000001u; /* 超过 10 拍（1 ms） */
    XEtherCATSlave_run(&slave);
    (void)XEtherCATSlaveEsc_read16(&slave.m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                   &status);
    cond = XEtherCATSlave_state(&slave) == XEtherCATState_SafeOp &&
           XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_WATCHDOG &&
           status == 0x0014u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-a6 看门狗超时：OP 降级 SAFEOP|ERR + 0x001B（ETG/SOES 口径，S13 订正）");
    abortCode = 0u;
    cond = XEtherCATSlaveOd_read(slave.m_od, 0x7000u, 1u, &value, &bits, &abortCode) &&
           abortCode == 0u && value == 0u;
    abortCode = 0u;
    cond = cond && XEtherCATSlaveOd_read(slave.m_od, 0x7000u, 2u, &value, &bits,
                                         &abortCode) &&
           abortCode == 0u && value == 0u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-a6 输出安全值：OD 0x7000:01/:02 清零");
    memset(snap, 0, sizeof(snap));
    (void)XEtherCATSlave_processData(&slave, snap, (uint32_t)sizeof(snap));
    XETHERCAT_CHECK(pass, fail, snap[0] == 0u && snap[1] == 0u,
                    "11c-a6 快照同步清零");
    cond = g_outHookCount == 2 && g_outHookLen == 2u && g_outHookData[0] == 0u &&
           g_outHookData[1] == 0u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-a6 安全值也通知应用（回调带全零）");

    /* 重发 LRW 清错误：新一轮输出过程数据 + 输出恢复。 */
    data[0] = 0x56u;
    data[1] = 0x78u;
    cond = xethercatTestSoftEscExchange(&slave.m_softEsc,
                                        (uint8_t)XEtherCATCommand_LRW, 0u, 0u, data, 4u,
                                        &wkc, out, (uint16_t)sizeof(out), NULL, NULL);
    XEtherCATSlave_run(&slave);
    (void)XEtherCATSlaveEsc_read16(&slave.m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                   &status);
    abortCode = 0u;
    cond = cond && XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_NONE &&
           status == 0x0004u &&
           XEtherCATSlaveOd_read(slave.m_od, 0x7000u, 1u, &value, &bits, &abortCode) &&
           abortCode == 0u && value == 0x56u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-a7 重发 LRW 清 0x001B 且输出恢复（0x56；状态留 SAFEOP，回 OP 走主站 AL 控制）");
    cond = g_outHookCount == 3 && g_outHookData[0] == 0x56u && g_outHookData[1] == 0x78u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-a7 输出回调第三次带恢复后的数据");

    /* 负路径：len 超窗口拒绝、未配 SM3 的实例拒绝。 */
    data[0] = 0x01u;
    data[1] = 0x02u;
    data[2] = 0x03u;
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlave_setInputs(&slave, data, 3u),
                    "11c-a8 setInputs 3 字节 > SM3 窗口 2 字节拒绝");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_init(&slave2, NULL, NULL, NULL) &&
                    !XEtherCATSlave_setInputs(&slave2, data, 1u),
                    "11c-a8 未配 SM3 的实例 setInputs 拒绝");

    XClassDeinit(&slave.m_emcy.m_queue);
    XClassDeinit(&slave2.m_emcy.m_queue);
    return (*fail == 0);
}

/**
 * @brief 11c-b：DC（注入时间源 / 0x0900 锁存 / 0x0918 原始 / 0x0920 偏移 /
 *        0x0910 稳态写 / DC 存值寄存器 / SYNC0/1 惰性计数与脉冲回调）。
 */
static bool xethercatTestSlaveDc(int* pass, int* fail)
{
    XEtherCATSlave slave;
    uint8_t buf[8];
    uint32_t v32 = 0u;
    uint8_t v8 = 0u;
    bool cond;

    XPrintf("========== 11c-b. 从站 DC（时间源/锁存/偏移/SYNC） ==========\n");
    xethercatTestSlaveHooksReset();
    memset(&slave, 0, sizeof(slave));
    memset(buf, 0, sizeof(buf));
    g_xethercatSlaveTimeNs = 5000u;

    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_init(&slave, NULL, NULL, NULL),
                    "11c-b1 协议栈初始化");
    XEtherCATSlave_setTimeFn(&slave, xethercatTestSlaveTime, NULL);
    XEtherCATSlave_run(&slave); /* 注入时间推进软件 ESC 本地计数 */

    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write32(&slave.m_esc,
                                              (uint16_t)XEtherCATReg_DcTime0, 0u),
                    "11c-b2 写 0x0900（锁存接收时间）");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                                (uint16_t)XEtherCATReg_DcSysTimeLatched,
                                                buf, 8u) &&
                    xethercatSlaveTestReadU64(buf) == 5000u,
                    "11c-b2 0x0918 读回锁存的原始本地时间 5000");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read32(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_DcTime0, &v32) &&
                    v32 == 5000u,
                    "11c-b2 端口 0 接收时间 = 锁存值低 32 位");

    /* 0x0920 系统时间偏移：0x0910 = 本地 + 偏移。 */
    memset(buf, 0, sizeof(buf));
    xethercatSlaveTestWriteU64(buf, 70000u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                                 (uint16_t)XEtherCATReg_DcSysOffset, buf,
                                                 8u),
                    "11c-b3 写 0x0920 偏移 = 70000");
    memset(buf, 0, sizeof(buf));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                                (uint16_t)XEtherCATReg_DcSysTime, buf,
                                                8u) &&
                    xethercatSlaveTestReadU64(buf) == 75000u,
                    "11c-b3 0x0910 = 本地 5000 + 偏移 70000");

    /* 0x0910 稳态写：本地时间被设为写入值（控制环稳态抽象）。 */
    memset(buf, 0, sizeof(buf));
    xethercatSlaveTestWriteU64(buf, 100000u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                                 (uint16_t)XEtherCATReg_DcSysTime, buf,
                                                 8u),
                    "11c-b4 写 0x0910 = 100000（稳态抽象）");
    memset(buf, 0, sizeof(buf));
    cond = XEtherCATSlaveEsc_readBlock(&slave.m_esc, (uint16_t)XEtherCATReg_DcSysTime,
                                       buf, 8u) &&
           xethercatSlaveTestReadU64(buf) == 170000u;
    memset(buf, 0, sizeof(buf));
    cond = cond &&
           XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                       (uint16_t)XEtherCATReg_DcSysTimeLatched, buf, 8u) &&
           xethercatSlaveTestReadU64(buf) == 5000u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b4 0x0910 = 170000（本地 100000 + 偏移），0x0918 锁存不受影响");

    /* 其余 DC 寄存器存值口径。 */
    {
        uint16_t v16 = 0u;
        cond = XEtherCATSlaveEsc_write32(&slave.m_esc, (uint16_t)XEtherCATReg_DcSysDelay,
                                         1234u) &&
               XEtherCATSlaveEsc_read32(&slave.m_esc, (uint16_t)XEtherCATReg_DcSysDelay,
                                        &v32) &&
               v32 == 1234u;
        cond = cond &&
               XEtherCATSlaveEsc_write32(&slave.m_esc,
                                         (uint16_t)XEtherCATReg_DcSysDiff, 5678u) &&
               XEtherCATSlaveEsc_read32(&slave.m_esc, (uint16_t)XEtherCATReg_DcSysDiff,
                                        &v32) &&
               v32 == 5678u;
        cond = cond &&
               XEtherCATSlaveEsc_write16(
                   &slave.m_esc, (uint16_t)XEtherCATReg_DcSpeedCountStart, 11u) &&
               XEtherCATSlaveEsc_read16(
                   &slave.m_esc, (uint16_t)XEtherCATReg_DcSpeedCountStart, &v16) &&
               v16 == 11u;
        cond = cond &&
               XEtherCATSlaveEsc_write16(&slave.m_esc,
                                         (uint16_t)XEtherCATReg_DcTimeFilter, 22u) &&
               XEtherCATSlaveEsc_read16(&slave.m_esc,
                                        (uint16_t)XEtherCATReg_DcTimeFilter, &v16) &&
               v16 == 22u;
        cond = cond &&
               XEtherCATSlaveEsc_write8(
                   &slave.m_esc, (uint16_t)XEtherCATReg_DcCyclicUnitControl, 7u) &&
               XEtherCATSlaveEsc_read8(
                   &slave.m_esc, (uint16_t)XEtherCATReg_DcCyclicUnitControl, &v8) &&
               v8 == 7u;
    }
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b5 0x0928/0x092C/0x0930/0x0934/0x0980 存值往返");

    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read8(&slave.m_esc, (uint16_t)XEtherCATReg_Features,
                                            &v8) &&
                    (v8 & 0x04u) != 0u,
                    "11c-b6 0x0008 bit2 = 1（DC 能力）");

    /* SYNC0：激活位 + 周期 + 起始时间 → 惰性计数 0→1→3 与脉冲回调。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_DcSyncActivate,
                                             XETHERCAT_DC_ACT_SYNC0) &&
                    XEtherCATSlaveEsc_write32(&slave.m_esc,
                                              (uint16_t)XEtherCATReg_DcSync0Cycle,
                                              1000u),
                    "11c-b7 激活 SYNC0、周期 1000 ns");
    memset(buf, 0, sizeof(buf));
    xethercatSlaveTestWriteU64(buf, 200000u);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                                 (uint16_t)XEtherCATReg_DcSync0StartTime,
                                                 buf, 8u),
                    "11c-b7 SYNC0 起始时间 = 200000");
    XEtherCATSlave_setSyncHook(&slave, xethercatTestSlaveSyncHook, NULL);
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_sync0Count(&slave) == 0u,
                    "11c-b7 本地时间 100000 < 起始：SYNC0 计数 0");
    g_xethercatSlaveTimeNs = 200000u;
    XEtherCATSlave_run(&slave);
    cond = XEtherCATSlave_sync0Count(&slave) == 1u && g_syncHookCount == 1 &&
           g_syncHookLastIdx == 0u && g_syncHookLastCount == 1u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b8 推进到起始：计数 1、脉冲回调 1 次（SYNC0）");
    g_xethercatSlaveTimeNs = 200000u + 2000u;
    XEtherCATSlave_run(&slave);
    cond = XEtherCATSlave_sync0Count(&slave) == 3u && g_syncHookCount == 2 &&
           g_syncHookLastIdx == 0u && g_syncHookLastCount == 3u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b8 再推进两个周期：计数 3、回调累计 2 次（每次前进通知一次、报当前计数）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_sync1Count(&slave) == 0u,
                    "11c-b9 SYNC1 未激活：计数 0");

    /* SYNC1 激活（周期 0 → 跟随 SYNC0 周期）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_DcSyncActivate,
                                             XETHERCAT_DC_ACT_SYNC0 |
                                                 XETHERCAT_DC_ACT_SYNC1),
                    "11c-b9 激活 SYNC1（0x09A4 = 0 → 跟随 SYNC0 周期）");
    XEtherCATSlave_run(&slave);
    cond = XEtherCATSlave_sync1Count(&slave) == 3u && g_syncHookCount == 3 &&
           g_syncHookLastIdx == 1u && g_syncHookLastCount == 3u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b9 SYNC1 计数 3（跟随 SYNC0）、回调第 3 次（SYNC1，报当前计数）");

    /* DC 关闭：能力位清 → SYNC 计数 0。 */
    XEtherCATSlaveSoftwareEsc_setDcCapable(&slave.m_softEsc, false);
    cond = XEtherCATSlave_sync0Count(&slave) == 0u &&
           XEtherCATSlave_sync1Count(&slave) == 0u;
    XEtherCATSlaveSoftwareEsc_setDcCapable(&slave.m_softEsc, true);
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-b10 DC 能力关闭：SYNC0/1 计数为 0（负路径）");

    XClassDeinit(&slave.m_emcy.m_queue);
    return (*fail == 0);
}

/**
 * @brief 11c-c：SII 默认镜像（经 0x0500/0x0502/0x0508 的 EEPROM 寄存器协议读）
 *        与 BUSY/NACK/R64 钩子、buildImage fail-closed。
 */
static bool xethercatTestSlaveSiiImage(int* pass, int* fail)
{
    XEtherCATSlave slave;
    XEtherCATSlaveSiiConfig cfg;
    uint16_t words[0x72];
    uint16_t idWords[8];
    uint16_t mbxWords[5];
    char name[32];
    uint8_t v8 = 0u;
    uint8_t data[8];
    uint32_t off = 0u;
    uint32_t cnt = 0u;
    bool cond;

    XPrintf("========== 11c-c. 从站 SII 镜像与 EEPROM 寄存器协议 ==========\n");
    xethercatTestSlaveHooksReset();
    memset(&slave, 0, sizeof(slave));
    memset(&cfg, 0, sizeof(cfg));
    memset(words, 0, sizeof(words));
    memset(idWords, 0, sizeof(idWords));
    memset(mbxWords, 0, sizeof(mbxWords));
    memset(data, 0, sizeof(data));
    name[0] = '\0';

    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_init(&slave, NULL, NULL, NULL),
                    "11c-c1 协议栈初始化（缺省镜像随 init 生成）");
    /* 施工单口径的缺省身份是 ZS-DIO 全量四元组（serial 0x12345678）；缺省
     * 字典的 serial 是 0（XEtherCATSlaveOd_defaultDio，本阶段范围外文件），
     * 故用公开 API 写入规范身份——这一步同时锁「SII 身份字写 → EEPROM
     * 寄存器协议读回」整条链（setIdentity 若不同步镜像，下一断言即红）。 */
    XEtherCATSlave_setIdentity(&slave, 0x00000B95u, 0x00000008u, 0x00000001u,
                               0x12345678u);

    /* 0x0500 配置读写。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_EepromConfig, 0x01u) &&
                    XEtherCATSlaveEsc_read8(&slave.m_esc,
                                            (uint16_t)XEtherCATReg_EepromConfig, &v8) &&
                    v8 == 0x01u,
                    "11c-c2 0x0500 写 1 读回（EEPROM 归 PDI）");

    /* 身份固定区 8 字（0x08~0x0F）。 */
    cond = xethercatTestSlaveSiiWords(&slave, 0x0008u, idWords, 8u) &&
           idWords[0] == 0x0B95u && idWords[1] == 0x0000u &&
           idWords[2] == 0x0008u && idWords[3] == 0x0000u &&
           idWords[4] == 0x0001u && idWords[5] == 0x0000u &&
           idWords[6] == 0x5678u && idWords[7] == 0x1234u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c3 经 0x0502/0x0508 读身份 8 字（0x0B95/8/1/0x12345678）");

    /* 邮箱固定区 5 字（0x18~0x1C）。 */
    cond = xethercatTestSlaveSiiWords(&slave, 0x0018u, mbxWords, 5u) &&
           mbxWords[0] == 0x1000u && mbxWords[1] == 128u &&
           mbxWords[2] == 0x1080u && mbxWords[3] == 128u &&
           mbxWords[4] == 0x0004u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c3 邮箱固定区 5 字（0x1000/128、0x1080/128、CoE）");

    /* 类别区（0x40 起 50 字到结束标记）+ 解析工具闭环。 */
    cond = xethercatTestSlaveSiiWords(&slave, XETHERCAT_SII_CATEGORY_START,
                                      words + XETHERCAT_SII_CATEGORY_START, 0x32u);
    if (cond) {
        off = 0u;
        cnt = 0u;
        cond = XEtherCATSii_findCategory(words, 0x72u, 10u, &off, &cnt) &&
               off == 0x42u && cnt == 12u;
        cond = cond &&
               XEtherCATSii_string(words, 0x72u, 1u, name, (uint32_t)sizeof(name)) &&
               strcmp(name, XETHERCAT_SLAVE_MODEL_DEFAULT) == 0;
        off = 0u;
        cnt = 0u;
        cond = cond && XEtherCATSii_findCategory(words, 0x72u, 30u, &off, &cnt) &&
               off == 0x50u && cnt == 32u;
        /* 结束标记在字 0x70/0x71。 */
        cond = cond && words[0x70u] == XETHERCAT_SII_CAT_END &&
               words[0x71u] == XETHERCAT_SII_CAT_END;
    }
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c4 类别 10 = 型号字符串、类别 30 占位 32 字、结束标记 0xFFFF");

    /* General 占位区的 PDO 声明（数据字节 16..22）。 */
    cond = words[0x58u] == 0x1A00u && words[0x59u] == 0x0002u &&
           words[0x5Au] == 0x1600u && words[0x5Bu] == 0x0002u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c4 General 占位区带 PDO 声明（0x1A00×2 / 0x1600×2）");

    /* BUSY 钩子：每条读命令 1 次忙状态读。 */
    XEtherCATSlaveSoftwareEsc_setEepromBusyReads(&slave.m_softEsc, 1u);
    {
        uint8_t cmd[6];
        memset(cmd, 0, sizeof(cmd));
        cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
        XEtherCAT_writeU16(cmd + 2u, 0x0008u);
        cond = XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                            (uint16_t)XEtherCATReg_EepromControl, cmd,
                                            6u);
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromStatus, data,
                                           2u) &&
               (XEtherCAT_readU16(data) & XETHERCAT_EEPROM_BUSY) != 0u;
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromStatus, data,
                                           2u) &&
               (XEtherCAT_readU16(data) & XETHERCAT_EEPROM_BUSY) == 0u;
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromData, data, 4u) &&
               XEtherCAT_readU16(data) == 0x0B95u;
    }
    XEtherCATSlaveSoftwareEsc_setEepromBusyReads(&slave.m_softEsc, 0u);
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c5 BUSY 钩子：首读忙、次读空闲、数据正确");

    /* NACK 钩子：一次 NACK 后恢复。 */
    XEtherCATSlaveSoftwareEsc_setEepromNackLeft(&slave.m_softEsc, 1u);
    {
        uint8_t cmd[6];
        memset(cmd, 0, sizeof(cmd));
        cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
        XEtherCAT_writeU16(cmd + 2u, 0x0018u);
        cond = XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                            (uint16_t)XEtherCATReg_EepromControl, cmd,
                                            6u);
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromStatus, data,
                                           2u) &&
               (XEtherCAT_readU16(data) & XETHERCAT_EEPROM_NACK) != 0u;
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromStatus, data,
                                           2u) &&
               (XEtherCAT_readU16(data) & XETHERCAT_EEPROM_NACK) == 0u;
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromData, data, 4u) &&
               XEtherCAT_readU16(data) == 0x1000u;
    }
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c5 NACK 钩子：首读 NACK、次读空闲、数据正确");

    /* R64 钩子：状态字带 R64，一次读出 4 个字（邮箱区 0x1A 起 4 字）。 */
    XEtherCATSlaveSoftwareEsc_setEepromR64(&slave.m_softEsc, true);
    {
        uint8_t cmd[6];
        memset(cmd, 0, sizeof(cmd));
        cmd[1] = (uint8_t)XETHERCAT_EEPROM_CMD_READ;
        XEtherCAT_writeU16(cmd + 2u, 0x001Au);
        cond = XEtherCATSlaveEsc_writeBlock(&slave.m_esc,
                                            (uint16_t)XEtherCATReg_EepromControl, cmd,
                                            6u);
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromStatus, data,
                                           2u) &&
               (XEtherCAT_readU16(data) & XETHERCAT_EEPROM_R64) != 0u;
        memset(data, 0, sizeof(data));
        cond = cond &&
               XEtherCATSlaveEsc_readBlock(&slave.m_esc,
                                           (uint16_t)XEtherCATReg_EepromData, data, 8u) &&
               XEtherCAT_readU16(data) == 0x1080u &&
               XEtherCAT_readU16(data + 2u) == 128u &&
               XEtherCAT_readU16(data + 4u) == 0x0004u &&
               XEtherCAT_readU16(data + 6u) == 0u;
    }
    XEtherCATSlaveSoftwareEsc_setEepromR64(&slave.m_softEsc, false);
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-c6 R64 钩子：状态带 R64、一次读 4 字（0x1A 起）");

    /* 镜像外字地址：读回 0（不越界）。 */
    cond = xethercatTestSlaveSiiWords(&slave, 0x0090u, mbxWords, 2u) &&
           mbxWords[0] == 0u && mbxWords[1] == 0u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-c7 镜像外字地址 0x90 读回 0（fail-closed）");

    /* buildImage 参数/容量 fail-closed。 */
    memset(&cfg, 0, sizeof(cfg));
    cfg.m_model = XETHERCAT_SLAVE_MODEL_DEFAULT;
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveSii_buildImage(&cfg, words, 16u),
                    "11c-c8 buildImage 容量不足（16 字）失败");
    cfg.m_model = NULL;
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveSii_buildImage(&cfg, words, 128u),
                    "11c-c8 buildImage 缺型号字符串失败");

    XClassDeinit(&slave.m_emcy.m_queue);
    return (*fail == 0);
}

/**
 * @brief 11c-d：EMCY（raise → run → SM1 邮箱帧布局 / 计数器回显、队满丢最旧
 *        与计数、参数非法拒绝）。
 */
static bool xethercatTestSlaveEmcy(int* pass, int* fail)
{
    XEtherCATSlave slave;
    uint8_t frame[XETHERCAT_MAX_MAILBOX];
    uint8_t data[4];
    uint16_t payload = 0u;
    uint32_t k;
    bool cond;

    XPrintf("========== 11c-d. 从站 Emergency（EMCY） ==========\n");
    xethercatTestSlaveHooksReset();
    memset(&slave, 0, sizeof(slave));
    memset(frame, 0, sizeof(frame));
    memset(data, 0, sizeof(data));

    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_init(&slave, NULL, NULL, NULL),
                    "11c-d1 协议栈初始化");
    /* SM1 配 32 字节（放得下最长 EMCY 帧 19 字节）；SM0/SM1 不重叠。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm0, 0x1000u,
                                              32u, 0x26u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm1, 0x1040u,
                                              32u, 0x22u) &&
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_EepromConfig, 0x01u),
                    "11c-d1 写 SM0/SM1 邮箱窗口 + EEPROM 归 PDI");
    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0002u, XEtherCATState_PreOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0002u, "11c-d1 PREOP 受理");

    /* INIT 时不发（邮箱没起来）——先在另一实例上验扣住行为。 */
    {
        XEtherCATSlave slaveHold;
        memset(&slaveHold, 0, sizeof(slaveHold));
        cond = XEtherCATSlave_init(&slaveHold, NULL, NULL, NULL) &&
               xethercatTestSlaveSmBlock(&slaveHold, (uint16_t)XEtherCATReg_Sm0, 0x1000u,
                                         32u, 0x26u) &&
               xethercatTestSlaveSmBlock(&slaveHold, (uint16_t)XEtherCATReg_Sm1, 0x1040u,
                                         32u, 0x22u) &&
               XEtherCATSlave_raiseEmergency(&slaveHold, 0x1234u, 0x01u, NULL, 0u);
        XEtherCATSlave_run(&slaveHold);
        cond = cond && !xethercatTestSlaveMailboxFull(&slaveHold) &&
               XEtherCATSlave_emcySent(&slaveHold) == 0u;
        XETHERCAT_CHECK(pass, fail, cond,
                        "11c-d2 INIT 状态扣住不发（SM1 不满、发送计数 0）");
        XClassDeinit(&slaveHold.m_emcy.m_queue);
    }

    /* 第一条：服务 0x01 + 错误码/寄存器/数据 + 计数器 1。 */
    data[0] = 0x01u;
    data[1] = 0x02u;
    data[2] = 0x03u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_raiseEmergency(&slave, 0x1122u, 0x05u, data, 3u),
                    "11c-d3 raise 第一条受理");
    XEtherCATSlave_run(&slave);
    cond = xethercatTestSlaveMailboxFull(&slave);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, frame, (uint32_t)sizeof(frame)) : 0u;
    cond = payload == 8u &&
           (frame[5] & 0x0Fu) == XETHERCAT_MBXT_COE && (frame[5] & 0xF0u) == 0x10u &&
           frame[6] == 0x00u && frame[7] == 0x10u &&
           frame[8] == 0x22u && frame[9] == 0x11u &&
           frame[10] == 0x05u && frame[11] == 0x01u && frame[12] == 0x02u &&
           frame[13] == 0x03u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-d3 run 后 SM1 帧：服务 0x01、码 0x1122、寄存器 0x05、数据、计数器 1");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_mailboxLength(&slave) == 8u,
                    "11c-d3 mailboxLength 记 8（不含邮箱头）");

    /* 第二条：计数器 2。 */
    data[0] = 0xAAu;
    cond = XEtherCATSlave_raiseEmergency(&slave, 0x3344u, 0x02u, data, 1u);
    XEtherCATSlave_run(&slave);
    payload = cond ? xethercatTestSlaveMbxRecv(&slave, frame, (uint32_t)sizeof(frame)) : 0u;
    cond = payload == 6u && (frame[5] & 0xF0u) == 0x20u &&
           frame[8] == 0x44u && frame[9] == 0x33u && frame[10] == 0x02u &&
           frame[11] == 0xAAu;
    XETHERCAT_CHECK(pass, fail, cond, "11c-d4 第二条：计数器 2、码 0x3344");

    /* 队满丢最旧：容量 8，再压 10 条 → 丢 2 条、保留最新 8 条。 */
    for (k = 0u; k < 10u; ++k) {
        data[0] = (uint8_t)(0x10u + k);
        (void)XEtherCATSlave_raiseEmergency(&slave, (uint16_t)(0x0100u + k), 0x01u, data,
                                            1u);
    }
    cond = XEtherCATSlaveEmcy_count(&slave.m_emcy) == 8u &&
           XEtherCATSlave_emcyDropped(&slave) == 2u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-d5 队满丢最旧：队列 8 条、dropped=2");

    /* 逐条发出（SM1 空闲才发一条），保留的是第 3~10 条。 */
    cond = true;
    for (k = 0u; k < 8u; ++k) {
        XEtherCATSlave_run(&slave);
        payload = xethercatTestSlaveMbxRecv(&slave, frame, (uint32_t)sizeof(frame));
        if (payload != 6u ||
            (uint16_t)((uint16_t)frame[8] | ((uint16_t)frame[9] << 8)) !=
                (uint16_t)(0x0100u + 2u + k)) {
            cond = false;
            break;
        }
    }
    cond = cond && XEtherCATSlave_emcySent(&slave) == 10u &&
           XEtherCATSlaveEmcy_count(&slave.m_emcy) == 0u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-d6 逐条发出 8 条（保留最新）且发送计数 = 10");

    /* 参数非法：超长数据/空数据指针拒绝。 */
    memset(data, 0, sizeof(data));
    cond = !XEtherCATSlave_raiseEmergency(&slave, 0x0001u, 0x01u, data,
                                          XETHERCAT_SLAVE_EMCY_DATA_MAX + 1u) &&
           !XEtherCATSlave_raiseEmergency(&slave, 0x0001u, 0x01u, NULL, 1u) &&
           XEtherCATSlaveEmcy_count(&slave.m_emcy) == 0u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-d7 len 超上限 / NULL 数据指针拒绝（队列不变）");

    XClassDeinit(&slave.m_emcy.m_queue);
    return (*fail == 0);
}

/**
 * @brief 11c-e：看门狗寄存器读法与触发条件（0x0410/0x0420 u16 往返；bit6
 *        未置或 0x0420 = 0 时不超时；受控时注入时间推进必超时）。
 */
static bool xethercatTestSlaveWdRegs(int* pass, int* fail)
{
    XEtherCATSlave slave;
    uint8_t data[8];
    uint8_t out[8];
    uint16_t wkc = 0u;
    uint16_t ticks = 0u;
    uint16_t pdiTicks = 0u;
    uint16_t status = 0u;
    bool cond;

    XPrintf("========== 11c-e. 看门狗寄存器（主站 S8 口径）与触发条件 ==========\n");
    xethercatTestSlaveHooksReset();
    memset(&slave, 0, sizeof(slave));
    memset(data, 0, sizeof(data));
    memset(out, 0, sizeof(out));
    g_xethercatSlaveTimeNs = 0u;

    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_init(&slave, NULL, NULL, NULL),
                    "11c-e1 协议栈初始化");
    XEtherCATSlave_setTimeFn(&slave, xethercatTestSlaveTime, NULL);

    /* 缺省 0 + u16 往返（主站 S8 读法：FPRD 0x0410/0x0420 各 2 字节）。 */
    cond = XEtherCATSlaveEsc_read16(&slave.m_esc, 0x0410u, &pdiTicks) &&
           pdiTicks == 0u;
    cond = cond && XEtherCATSlaveEsc_read16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM,
                                            &ticks) &&
           ticks == 0u;
    XETHERCAT_CHECK(pass, fail, cond, "11c-e2 0x0410/0x0420 缺省 0");
    cond = XEtherCATSlaveEsc_write16(&slave.m_esc, 0x0410u, 500u) &&
           XEtherCATSlaveEsc_write16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM, 250u) &&
           XEtherCATSlaveEsc_read16(&slave.m_esc, 0x0410u, &pdiTicks) &&
           pdiTicks == 500u &&
           XEtherCATSlaveEsc_read16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM, &ticks) &&
           ticks == 250u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-e2 0x0410=500 / 0x0420=250 u16 读写往返（主站 S8 同口径）");

    /* 过程数据布局（SM2 不带 bit6）：PREOP + SAFEOP + 一轮 LRW。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm0, 0x1000u,
                                              32u, 0x26u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm1, 0x1020u,
                                              16u, 0x22u) &&
                    XEtherCATSlaveEsc_write8(&slave.m_esc,
                                             (uint16_t)XEtherCATReg_EepromConfig, 0x01u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm2, 0x1100u,
                                              2u, 0x24u) &&
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm3, 0x1180u,
                                              2u, 0x20u) &&
                    xethercatTestSlaveFmmuBlock(&slave, (uint16_t)XEtherCATReg_Fmmu0, 0u,
                                                2u, 0x1100u, 2u) &&
                    xethercatTestSlaveFmmuBlock(&slave,
                                                (uint16_t)(XEtherCATReg_Fmmu0 + 16u), 2u,
                                                2u, 0x1180u, 1u),
                    "11c-e3 写 SM0/SM1/EEPROM + SM2（无 bit6）/SM3/FMMU");
    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0002u, XEtherCATState_PreOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0002u, "11c-e3 PREOP 受理");
    xethercatTestSlaveAlStep(pass, fail, &slave, 0x0004u, XEtherCATState_SafeOp,
                             XETHERCAT_SLAVE_ALERR_NONE, 0x0004u, "11c-e3 SAFEOP 受理");
    data[0] = 0x01u;
    data[1] = 0x00u;
    data[2] = 0x00u;
    data[3] = 0x00u;
    cond = xethercatTestSoftEscExchange(&slave.m_softEsc,
                                        (uint8_t)XEtherCATCommand_LRW, 0u, 0u, data, 4u,
                                        &wkc, out, (uint16_t)sizeof(out), NULL, NULL) &&
           wkc == 3u;
    XEtherCATSlave_run(&slave);
    XETHERCAT_CHECK(pass, fail, cond, "11c-e3 LRW 一轮（启动看门狗计时基准）");

    /* bit6 未置：时间大幅推进也不超时。 */
    g_xethercatSlaveTimeNs += 100000000u; /* 100 ms */
    XEtherCATSlave_run(&slave);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_NONE,
                    "11c-e4 SM2 无 bit6：时间推进不触发看门狗");

    /* 0x0420 = 0：即使 bit6 置上也不超时。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&slave, (uint16_t)XEtherCATReg_Sm2, 0x1100u,
                                              2u, 0x64u) &&
                    XEtherCATSlaveEsc_write16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM,
                                              0u),
                    "11c-e5 SM2 置 bit6、0x0420 写 0（显式关闭）");
    data[0] = 0x02u;
    data[1] = 0x00u;
    cond = xethercatTestSoftEscExchange(&slave.m_softEsc,
                                        (uint8_t)XEtherCATCommand_LRW, 0u, 0u, data, 4u,
                                        &wkc, out, (uint16_t)sizeof(out), NULL, NULL);
    XEtherCATSlave_run(&slave);
    g_xethercatSlaveTimeNs += 100000000u;
    XEtherCATSlave_run(&slave);
    XETHERCAT_CHECK(pass, fail,
                    cond && XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_NONE,
                    "11c-e5 0x0420 = 0：不触发看门狗");

    /* 受控场景：0x0420 = 2 拍（0.2 ms），推进 1 ms 必超时（SAFEOP|ERR + 0x001B）。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_write16(&slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM, 2u),
                    "11c-e6 0x0420 写 2 拍");
    data[0] = 0x03u;
    data[1] = 0x00u;
    (void)xethercatTestSoftEscExchange(&slave.m_softEsc,
                                       (uint8_t)XEtherCATCommand_LRW, 0u, 0u, data, 4u,
                                       &wkc, out, (uint16_t)sizeof(out), NULL, NULL);
    XEtherCATSlave_run(&slave);
    g_xethercatSlaveTimeNs += 1000000u;
    XEtherCATSlave_run(&slave);
    (void)XEtherCATSlaveEsc_read16(&slave.m_esc, (uint16_t)XEtherCATReg_AlStatus,
                                   &status);
    cond = XEtherCATSlave_stateCode(&slave) == XETHERCAT_SLAVE_ALERR_WATCHDOG &&
           status == 0x0014u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "11c-e6 受控场景超时：SAFEOP|ERR + 0x001B");

    XClassDeinit(&slave.m_emcy.m_queue);
    return (*fail == 0);
}

/* ==================== S13 闭环：主站 × 产品从站栈（XEtherCATSlave） ==================== */

/** @brief 21c 看门狗用例的注入时间源（ns；用例手动推进）。 */
static uint64_t g_xethercatLoopClockNs = 0u;

static uint64_t xethercatTestLoopTimeWd(void* ctx)
{
    (void)ctx;
    return g_xethercatLoopClockNs;
}

/** @brief 21a 输出回调记录（SM2 → OD 映射后由从站 run 调用）。 */
static uint8_t g_xethercatLoopOut[16];
static uint16_t g_xethercatLoopOutLen;
static uint32_t g_xethercatLoopOutCalls;

static void xethercatTestLoopOutput(void* ctx, const uint8_t* data, uint16_t len)
{
    (void)ctx;
    ++g_xethercatLoopOutCalls;
    g_xethercatLoopOutLen = 0u;
    if (data && len > 0u) {
        g_xethercatLoopOutLen = (uint16_t)(len < 16u ? len : 16u);
        memcpy(g_xethercatLoopOut, data, (size_t)g_xethercatLoopOutLen);
    }
}

/** @brief EMCY 信号计数槽（21b）。 */
static int g_xethercatLoopEmcySignals;
static void xethercatTestLoopOnEmcy(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++g_xethercatLoopEmcySignals;
}

/**
 * @brief S13 闭环夹具：产品从站栈（内置软件 ESC）挂虚拟网段 1 号位 + 主站。
 * @note  与 2/7~10 号用例的差别只有一处：网段节点不是 XEtherCATVirtualSlave
 *        测试模型，而是产品从站栈 XEtherCATSlave 的软件 ESC——扫描/两轮配置/
 *        过程数据/邮箱/DC 全链路对的是将来要上真机的同一份协议栈。
 */
typedef struct XethercatLoopFixture {
    XEtherCATPort* m_vport;
    XEtherCATVirtualNetwork* m_net;
    XEtherCATMaster* m_master;
    XEtherCATSlave m_slave;
    int m_slaveOk;
} XethercatLoopFixture;

/** @brief 推进主站事件循环并推进从站栈 run（所有等待都必须走这里）。 */
static void xethercatTestLoopPump(XethercatLoopFixture* fx, int ms)
{
    int left = ms;
    while (left > 0) {
        int slice = left > 5 ? 5 : left;
        XCoreApplication_processEventsWithMaxTime(XEventLoop_AllEvents, slice);
        XEtherCATSlave_run(&fx->m_slave);
        left -= slice;
    }
}

static bool xethercatTestLoopWaitOp(XethercatLoopFixture* fx, int timeoutMs)
{
    int waited = 0;
    while (waited < timeoutMs) {
        xethercatTestLoopPump(fx, 1);
        ++waited;
        if (XEtherCATMaster_isOperational(fx->m_master) &&
            XEtherCATSlave_state(&fx->m_slave) == XEtherCATState_Op)
            return true;
    }
    return false;
}

/** @brief 等一次 SDO 完成（按 reqId 归属；等待期间持续推进从站栈 run）。 */
static bool xethercatTestLoopWaitSdo(XethercatLoopFixture* fx, uint32_t reqId,
                                     XEtherCATSdoResult* out, int timeoutMs)
{
    int waited = 0;
    XEtherCATSdoResult tmp;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        xethercatTestLoopPump(fx, 1);
        ++waited;
        if (XEtherCATMaster_lastSdoResult(fx->m_master, &tmp) && tmp.m_reqId == reqId) {
            if (out) *out = tmp;
            return true;
        }
    }
    return false;
}

/** @brief 受理并等待一次 SDO 读（忙/在途按拍重试；每次 pump 推进从站栈）。 */
static bool xethercatTestLoopSdoRead(XethercatLoopFixture* fx, uint32_t reqId,
                                     uint16_t index, uint8_t sub,
                                     XEtherCATSdoResult* out, int timeoutMs)
{
    int waited = 0;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        if (XEtherCATMaster_sdoRead(fx->m_master, reqId, index, sub, 1000u))
            return xethercatTestLoopWaitSdo(fx, reqId, out, timeoutMs);
        xethercatTestLoopPump(fx, 1);
        ++waited;
    }
    return false;
}

/** @brief 受理并等待一次 SDO 写（忙/在途按拍重试；每次 pump 推进从站栈）。 */
static bool xethercatTestLoopSdoWrite(XethercatLoopFixture* fx, uint32_t reqId,
                                      uint16_t index, uint8_t sub,
                                      const uint8_t* data, uint32_t len,
                                      XEtherCATSdoResult* out, int timeoutMs)
{
    int waited = 0;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        if (XEtherCATMaster_sdoWrite(fx->m_master, reqId, index, sub, data, len, 1000u))
            return xethercatTestLoopWaitSdo(fx, reqId, out, timeoutMs);
        xethercatTestLoopPump(fx, 1);
        ++waited;
    }
    return false;
}

/** @brief 等一次 SII 完成（等待期间持续推进从站栈 run）。 */
static bool xethercatTestLoopWaitSii(XethercatLoopFixture* fx, uint32_t reqId,
                                     XEtherCATSiiResult* out, int timeoutMs)
{
    int waited = 0;
    XEtherCATSiiResult tmp;
    if (out) memset(out, 0, sizeof(*out));
    while (waited < timeoutMs) {
        xethercatTestLoopPump(fx, 1);
        ++waited;
        if (XEtherCATMaster_lastSiiResult(fx->m_master, &tmp) && tmp.m_reqId == reqId) {
            if (out) *out = tmp;
            return true;
        }
    }
    return false;
}

/**
 * @brief 夹具构建：产品从站栈挂网段 + 主站启动（DC/看门狗触发位可指定）。
 * @param srcMac 主站口 MAC（各用例独占，避免网段层串味）。
 * @param nodeMac 从站节点 MAC。
 * @param dcEnabled true = 带 ESI 的 AssignActivate 0x0300 启动 DC。
 * @param watchdogTrigger true = SM2 控制字补看门狗触发位（bit6）。
 * @param wdSmMs 过程数据看门狗毫秒（0 = 不配置）。
 */
static bool xethercatTestLoopInit(XethercatLoopFixture* fx, const uint8_t srcMac[6],
                                  const uint8_t nodeMac[6], bool dcEnabled,
                                  bool watchdogTrigger, uint32_t wdSmMs)
{
    XEtherCATSlaveSetup setup;

    memset(fx, 0, sizeof(*fx));
    fx->m_vport = XEtherCATPortVirtual_create();
    fx->m_net = XEtherCATVirtualNetwork_create();
    if (!fx->m_vport || !fx->m_net) return false;
    /* 产品从站栈：缺省对象字典（ZS-DIO 布局）+ 内置软件 ESC + SII 缺省镜像。 */
    if (!XEtherCATSlave_init(&fx->m_slave, NULL, NULL, NULL)) return false;
    fx->m_slaveOk = 1;
    XEtherCATSlaveSoftwareEsc_setMac(&fx->m_slave.m_softEsc, nodeMac);
    XEtherCATSlave_setOutputHook(&fx->m_slave, xethercatTestLoopOutput, NULL);
    if (watchdogTrigger) XEtherCATSlave_setTimeFn(&fx->m_slave, xethercatTestLoopTimeWd, NULL);
    XEtherCATVirtualNetwork_setNodeCount(fx->m_net, 1u);
    XEtherCATVirtualNetwork_setNode(fx->m_net, 0u, XEtherCATSlaveSoftwareEsc_exchange,
                                    &fx->m_slave.m_softEsc);
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)fx->m_vport,
                                  XEtherCATVirtualNetwork_exchange, fx->m_net);
    fx->m_master = XEtherCATMaster_create(fx->m_vport);
    if (!fx->m_master) return false;
    XEtherCATMaster_setDcClock(fx->m_master, xethercatTestDcClock, NULL);
    (void)XEtherCATMaster_setDcEnabled(fx->m_master, dcEnabled);
    xethercatTestZsDioSetup(&setup);
    if (dcEnabled) {
        /* 既有用例的口径把 DC 三字段清零；DC 闭环用例补回 ESI 的 AssignActivate。 */
        setup.m_dcAssignActivate = 0x0300u;
        setup.m_dcCycle0Ns = 0u;
        setup.m_dcCycle1Ns = 0u;
    }
    if (watchdogTrigger) setup.m_outputCtrl = (uint8_t)(setup.m_outputCtrl | 0x40u);
    if (!XEtherCATMaster_setSlaveSetups(fx->m_master, &setup, 1)) return false;
    if (wdSmMs > 0u) XEtherCATMaster_setWatchdogMs(fx->m_master, wdSmMs, 0u);
    if (!XEtherCATMaster_start(fx->m_master, 2u)) return false;
    return true;
}

static void xethercatTestLoopDeinit(XethercatLoopFixture* fx)
{
    /* 网段是普通结构体（无虚表），要用它自己的 delete（XClassDelete 会崩）。 */
    if (fx->m_master) XClassDelete(fx->m_master);
    if (fx->m_slaveOk) XClassDeinit(&fx->m_slave.m_emcy.m_queue);
    if (fx->m_net) XEtherCATVirtualNetwork_delete(fx->m_net);
    if (fx->m_vport) XClassDelete(fx->m_vport);
    memset(fx, 0, sizeof(*fx));
}

/**
 * @brief 21a 扫描/两轮配置/过程数据/SDO/SII 全链路闭环（DC 关）。
 */
static bool xethercatTestClosedLoopBasic(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x01u };
    static const uint8_t kNodeMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x02u };
    XethercatLoopFixture fx;
    XEtherCATSlaveInfo info;
    XEtherCATSdoResult sdo;
    XEtherCATSiiResult sii;
    uint8_t out[2];
    uint8_t in[4];
    uint8_t wd;
    bool ok;

    XPrintf("========== 21a. 闭环：扫描/两轮配置/过程数据/SDO/SII（产品从站栈） ==========\n");
    g_xethercatLoopOutCalls = 0u;
    ok = xethercatTestLoopInit(&fx, kSrcMac, kNodeMac, false, false, 0u);
    XETHERCAT_CHECK(pass, fail, ok, "21a 夹具：从站栈/网段/主站创建并启动");
    if (!ok) {
        xethercatTestLoopDeinit(&fx);
        return false;
    }
    XETHERCAT_CHECK(pass, fail, xethercatTestLoopWaitOp(&fx, 3000),
                    "21a 两轮配置后主站与从站栈都进入 OP");

    /* a. 扫描结果：1 台、身份四元组来自 OD→SII 链路。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_slaveCount(fx.m_master) == 1,
                    "21a 发现 1 台从站");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveInfo(fx.m_master, 0, &info) &&
                    info.m_vendorId == 0x00000B95u && info.m_productCode == 0x00000008u &&
                    info.m_revisionNo == 0x00000001u,
                    "21a 身份四元组（OD 0x1018 → SII 镜像 → 主站扫描）一致");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_state(&fx.m_slave) == XEtherCATState_Op &&
                    XEtherCATSlave_stateCode(&fx.m_slave) == 0u,
                    "21a 从站栈 AL 状态 OP / 状态码 0");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_outputBytes(fx.m_master) == 2u &&
                    XEtherCATMaster_inputBytes(fx.m_master) == 2u,
                    "21a 布局：输出/输入镜像各 2 字节（ZS-DIO 声明）");

    /* b. 过程数据闭环：主站写输出 → SM2 → OD 映射 + 输出回调；从站写输入 →
     *    SM3 → 主站输入镜像。 */
    out[0] = 0xA5u;
    out[1] = 0x3Cu;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_writeOutputs(fx.m_master, 0u, out, 2u),
                    "21a 主站写输出镜像 2 字节");
    xethercatTestLoopPump(&fx, 10);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_processData(&fx.m_slave, in, sizeof(in)) == 2u &&
                    in[0] == 0xA5u && in[1] == 0x3Cu,
                    "21a 输出经 LRW 落到从站 SM2（快照逐字节一致）");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatLoopOutCalls >= 1u && g_xethercatLoopOutLen == 2u &&
                    g_xethercatLoopOut[0] == 0xA5u && g_xethercatLoopOut[1] == 0x3Cu,
                    "21a 输出回调（应用面）收到同样的 2 字节");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read8(&fx.m_slave.m_esc, 0x1101u, &wd) && wd == 0x3Cu,
                    "21a OD 0x7000:02 变量与 SM2 同源（别名落 DPRAM）");
    in[0] = 0x5Au;
    in[1] = 0x81u;
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_setInputs(&fx.m_slave, in, 2u),
                    "21a 从站应用更新输入 2 字节");
    xethercatTestLoopPump(&fx, 10);
    memset(in, 0, sizeof(in));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_readInputs(fx.m_master, 0u, in, 2u) == 2u &&
                    in[0] == 0x5Au && in[1] == 0x81u,
                    "21a 输入经 LRW 回到主站镜像（逐字节一致）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastWkc(fx.m_master) == 3u &&
                    XEtherCATMaster_cycleCount(fx.m_master) > 0u,
                    "21a 周期 WKC = 3（2 写 + 1 读）且周期计数前进");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlave_setInputs(&fx.m_slave, in, 5u),
                    "21a setInputs 超出 SM3 窗口被拒（fail-closed）");

    /* c. CoE 闭环：产品 CoE 服务器 ↔ 主站 SDO（expedited 读/写/回读）。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x411u, 0x1018u, 1u, &sdo, 2000) &&
                    sdo.m_status == 0 && sdo.m_len == 4u &&
                    XEtherCAT_readU32(sdo.m_data) == 0x00000B95u,
                    "21a SDO 读 0x1018:1 厂商 ID = 0x0B95（产品 CoE 服务器）");
    in[0] = 0x01u;
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoWrite(&fx, 0x412u, 0x1C00u, 1u, in, 1u, &sdo, 2000) &&
                    sdo.m_status == 0,
                    "21a SDO 写 0x1C00:1（SM 通信类型 RW 对象）受理");
    memset(in, 0, sizeof(in));
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x413u, 0x1C00u, 1u, &sdo, 2000) &&
                    sdo.m_status == 0 && sdo.m_len == 1u && sdo.m_data[0] == 0x01u,
                    "21a SDO 回读 0x1C00:1 = 1（写读往返一致）");

    /* d. SII 闭环：主站 SII 引擎读从站栈的缺省 EEPROM 镜像（身份 8 字）。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSiiReadRetry(fx.m_master, 0, 0x414u, 0x0008u, 8u,
                                              1000u, 5) &&
                    xethercatTestLoopWaitSii(&fx, 0x414u, &sii, 2000) &&
                    sii.m_status == 0 && sii.m_wordsDone == 8u,
                    "21a SII 读身份 8 字完成");
    XETHERCAT_CHECK(pass, fail,
                    sii.m_words[0] == 0x0B95u && sii.m_words[1] == 0x0000u &&
                    sii.m_words[2] == 0x0008u && sii.m_words[3] == 0x0000u &&
                    sii.m_words[4] == 0x0001u,
                    "21a SII 身份字与 OD 四元组一致（vendor/product/revision）");

    /* e. 运行期监视：主站轮转读 AL 状态与从站栈一致。 */
    xethercatTestLoopPump(&fx, 30);
    wd = 0xFFu;
    {
        uint16_t code = 0xFFFFu;
        XETHERCAT_CHECK(pass, fail,
                        XEtherCATMaster_slaveState(fx.m_master, 0, &wd, &code) &&
                        wd == (uint8_t)XEtherCATState_Op && code == 0u,
                        "21a 主站轮转读 AL 状态 = OP / 码 0");
    }

    xethercatTestLoopDeinit(&fx);
    return (*fail == 0);
}

/**
 * @brief 21b EMCY 闭环：从站栈 raise → SM1 → 主站邮箱事务收下（信号+记录）。
 */
static bool xethercatTestClosedLoopEmcy(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x03u };
    static const uint8_t kNodeMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x04u };
    XethercatLoopFixture fx;
    XEtherCATSdoResult sdo;
    XEtherCATEmcyInfo emcy;
    uint8_t data3[3];
    bool ok;

    XPrintf("========== 21b. 闭环：EMCY（从站栈 raise → 主站邮箱事务收下） ==========\n");
    g_xethercatLoopEmcySignals = 0;
    ok = xethercatTestLoopInit(&fx, kSrcMac, kNodeMac, false, false, 0u);
    XETHERCAT_CHECK(pass, fail, ok, "21b 夹具创建并启动");
    if (!ok) {
        xethercatTestLoopDeinit(&fx);
        return false;
    }
    XETHERCAT_CHECK(pass, fail, xethercatTestLoopWaitOp(&fx, 3000), "21b 进入 OP");
    (void)XObject_connect_2((XObject*)fx.m_master,
                            XSignal(XEtherCATMaster_emcyReceived_signal),
                            xethercatTestLoopOnEmcy);

    /* a. 从站 raise 一条 EMCY；随后一次 SDO 读（邮箱事务）把它带回来：
     *    主站收下 EMCY（不判邮箱失败），继续轮询拿到 SDO 应答。 */
    data3[0] = 0x11u;
    data3[1] = 0x22u;
    data3[2] = 0x33u;
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_raiseEmergency(&fx.m_slave, 0x5002u, 0x11u, data3, 3u),
                    "21b 从站 raise EMCY（0x5002/0x11/3 字节数据）");
    /* 等从站 run 把 EMCY 写进 SM1（emcySent 前进）——这样后面的 SDO 请求
     * 才会撞上「SM1 满」的互操作路径：主站先读走 EMCY（emcyReceived），从站
     * 扣住请求（SM1 满不消费），EMCY 排空后再应答。 */
    {
        int wait3 = 0;
        while (wait3 < 500 && XEtherCATSlave_emcySent(&fx.m_slave) == 0u) {
            xethercatTestLoopPump(&fx, 1);
            ++wait3;
        }
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_emcySent(&fx.m_slave) == 1u,
                    "21b EMCY 已写进 SM1（emcySent=1，等主站读走）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x421u, 0x1000u, 0u, &sdo, 2000) &&
                    sdo.m_status == 0,
                    "21b EMCY 在途时 SDO 读照常完成（不被邮箱失败打断）");
    memset(&emcy, 0, sizeof(emcy));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastEmcy(fx.m_master, &emcy) &&
                    emcy.m_serial == 1u && emcy.m_slaveIndex == 0u &&
                    emcy.m_code == 0x5002u && emcy.m_reg == 0x11u && emcy.m_len == 3u &&
                    emcy.m_data[0] == 0x11u && emcy.m_data[1] == 0x22u &&
                    emcy.m_data[2] == 0x33u && emcy.m_counter >= 1u,
                    "21b lastEmcy：序号/来源/错误码/寄存器/数据/计数器逐项一致");
    {
        const XEtherCATMasterStats* stats = XEtherCATMaster_stats(fx.m_master);
        XETHERCAT_CHECK(pass, fail,
                        stats->m_emcyReceived == 1u && g_xethercatLoopEmcySignals == 1,
                        "21b 统计 m_emcyReceived=1 且 emcyReceived 信号发过 1 次");
    }
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_emcySent(&fx.m_slave) == 1u &&
                    XEtherCATSlave_emcyDropped(&fx.m_slave) == 0u,
                    "21b 从站侧 emcySent=1 / dropped=0");

    /* b. 队列语义：连 raise 两条，SM1 单帧通道下分两次邮箱事务各带走一条。 */
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_raiseEmergency(&fx.m_slave, 0x2200u, 0x01u, NULL, 0u) &&
                    XEtherCATSlave_raiseEmergency(&fx.m_slave, 0x8110u, 0x20u, data3, 2u),
                    "21b 再 raise 两条（0x2200 无数据 / 0x8110 带 2 字节）");
    /* 与第一条同款确定性时序：先等 0x2200 进 SM1（emcySent=2），SDO 才会
     * 撞上「SM1 满」的互操作路径（主站先收 EMCY、从站扣住请求）。 */
    {
        int wait4 = 0;
        while (wait4 < 500 && XEtherCATSlave_emcySent(&fx.m_slave) < 2u) {
            xethercatTestLoopPump(&fx, 1);
            ++wait4;
        }
    }
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x422u, 0x1000u, 0u, &sdo, 2000) &&
                    sdo.m_status == 0,
                    "21b 第一次 SDO：带走队头 0x2200");
    memset(&emcy, 0, sizeof(emcy));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastEmcy(fx.m_master, &emcy) &&
                    emcy.m_serial == 2u && emcy.m_code == 0x2200u &&
                    emcy.m_reg == 0x01u && emcy.m_len == 0u,
                    "21b lastEmcy = 0x2200/0x01/无数据");
    {
        int wait5 = 0;
        while (wait5 < 500 && XEtherCATSlave_emcySent(&fx.m_slave) < 3u) {
            xethercatTestLoopPump(&fx, 1);
            ++wait5;
        }
    }
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x423u, 0x1000u, 0u, &sdo, 2000) &&
                    sdo.m_status == 0,
                    "21b 第二次 SDO：带走 0x8110");
    memset(&emcy, 0, sizeof(emcy));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_lastEmcy(fx.m_master, &emcy) &&
                    emcy.m_serial == 3u && emcy.m_code == 0x8110u &&
                    emcy.m_len == 2u && emcy.m_data[0] == 0x11u && emcy.m_data[1] == 0x22u,
                    "21b lastEmcy = 0x8110/2 字节数据");
    {
        const XEtherCATMasterStats* stats = XEtherCATMaster_stats(fx.m_master);
        XETHERCAT_CHECK(pass, fail,
                        stats->m_emcyReceived == 3u && g_xethercatLoopEmcySignals == 3,
                        "21b 三条 EMCY 全部送达（统计与信号各 3）");
    }

    /* 连接挂在主站对象上，deinit 随对象一起销毁，无需显式断开。 */
    xethercatTestLoopDeinit(&fx);
    return (*fail == 0);
}

/**
 * @brief 21c 看门狗闭环：主站配置 0x0420 → 停发过程数据 → 从站栈超时落安全值
 *        → 主站重启 → 重配恢复 OP。
 */
static bool xethercatTestClosedLoopWatchdog(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x05u };
    static const uint8_t kNodeMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x06u };
    XethercatLoopFixture fx;
    XEtherCATSdoResult sdo;
    uint8_t out[2];
    uint8_t in[2];
    uint16_t wdTicks;
    uint16_t alStatus;
    bool ok;

    XPrintf("========== 21c. 闭环：SM 看门狗（主站停发 → 从站栈超时安全值 → 重启恢复） ==========\n");
    g_xethercatLoopClockNs = 0u;
    g_xethercatLoopOutCalls = 0u;
    ok = xethercatTestLoopInit(&fx, kSrcMac, kNodeMac, false, true, 50u);
    XETHERCAT_CHECK(pass, fail, ok, "21c 夹具（SM2 触发位 + 0x0420=50ms）");
    if (!ok) {
        xethercatTestLoopDeinit(&fx);
        return false;
    }
    XETHERCAT_CHECK(pass, fail, xethercatTestLoopWaitOp(&fx, 3000), "21c 进入 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read16(&fx.m_slave.m_esc, XETHERCAT_SLAVE_REG_WD_SM,
                                             &wdTicks) &&
                    wdTicks != 0u,
                    "21c 主站把 0x0420 写成非 0（看门狗生效）");

    /* a. 停发过程数据：主站 stop 后从站栈按注入时钟超时 → SAFEOP|ERR + 0x001B
     *    + 输出安全值（OD 输出与 SM2 清零 + 带全零的输出回调）。 */
    out[0] = 0x11u;
    out[1] = 0x22u;
    (void)XEtherCATMaster_writeOutputs(fx.m_master, 0u, out, 2u);
    xethercatTestLoopPump(&fx, 10);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_processData(&fx.m_slave, in, sizeof(in)) == 2u &&
                    in[0] == 0x11u,
                    "21c 基线：输出已到从站");
    XEtherCATMaster_stop(fx.m_master);
    g_xethercatLoopClockNs += 100000000u; /* 100 ms = 2× 50ms 超时 */
    xethercatTestLoopPump(&fx, 10);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveEsc_read16(&fx.m_slave.m_esc,
                                             (uint16_t)XEtherCATReg_AlStatus,
                                             &alStatus) &&
                    alStatus == 0x0014u,
                    "21c 超时后 AL 状态 = SAFEOP|ERR");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_stateCode(&fx.m_slave) == XETHERCAT_SLAVE_ALERR_WATCHDOG,
                    "21c 状态码 0x001B（SM 看门狗）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_processData(&fx.m_slave, in, sizeof(in)) == 2u &&
                    in[0] == 0u && in[1] == 0u,
                    "21c 输出安全值：SM2 快照清零");
    XETHERCAT_CHECK(pass, fail,
                    g_xethercatLoopOutCalls >= 1u && g_xethercatLoopOutLen == 2u &&
                    g_xethercatLoopOut[0] == 0u && g_xethercatLoopOut[1] == 0u,
                    "21c 输出回调收到全零安全值");

    /* b. 主站重启：重新扫描/配置（重写 0x0420）→ 回 OP；恢复后的 LRW 清
     *    看门狗错误，输出恢复跟随。 */
    XETHERCAT_CHECK(pass, fail, XEtherCATMaster_start(fx.m_master, 2u),
                    "21c 主站重启受理");
    XETHERCAT_CHECK(pass, fail, xethercatTestLoopWaitOp(&fx, 3000),
                    "21c 重启后回到 OP");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_stateCode(&fx.m_slave) == XETHERCAT_SLAVE_ALERR_NONE,
                    "21c 看门狗错误已清（状态码 0）");
    out[0] = 0x33u;
    out[1] = 0x44u;
    (void)XEtherCATMaster_writeOutputs(fx.m_master, 0u, out, 2u);
    xethercatTestLoopPump(&fx, 10);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlave_processData(&fx.m_slave, in, sizeof(in)) == 2u &&
                    in[0] == 0x33u && in[1] == 0x44u,
                    "21c 恢复后输出重新跟随");
    /* SDO 也照常（重启后邮箱通道完好）。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestLoopSdoRead(&fx, 0x431u, 0x1018u, 1u, &sdo, 2000) &&
                    sdo.m_status == 0,
                    "21c 重启后 SDO 通道照常");

    xethercatTestLoopDeinit(&fx);
    return (*fail == 0);
}

/**
 * @brief 21d DC 闭环：主站 DC（ESI 0x300）+ 从站栈同源时钟 → 偏移收敛、
 *        0x0910 稳态读 = 主站时间、SYNC0/SYNC1 惰性计数随周期前进。
 */
static bool xethercatTestClosedLoopDc(int* pass, int* fail)
{
    static const uint8_t kSrcMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x07u };
    static const uint8_t kNodeMac[6] = { 0x02u, 0xE1u, 0x00u, 0x00u, 0x00u, 0x08u };
    XethercatLoopFixture fx;
    XEtherCATSlaveInfo info;
    uint64_t dcTime = 0u;
    int64_t dcOffset = 0;
    uint8_t buf[8];
    uint16_t wkc = 0u;
    uint32_t sync0a;
    uint32_t sync0b;
    bool ok;

    XPrintf("========== 21d. 闭环：分布式时钟（主站 DC × 从站栈同源时钟） ==========\n");
    g_xethercatDcClockNs = 1000000000000ULL;
    ok = xethercatTestLoopInit(&fx, kSrcMac, kNodeMac, true, false, 0u);
    XETHERCAT_CHECK(pass, fail, ok, "21d 夹具（DC 开 + AssignActivate 0x300）");
    if (!ok) {
        xethercatTestLoopDeinit(&fx);
        return false;
    }
    /* 从站栈时间源 = 主站同一只假时钟：DC 收敛后偏移应为 0。 */
    XEtherCATSlave_setTimeFn(&fx.m_slave, xethercatTestDcClock, NULL);
    XETHERCAT_CHECK(pass, fail, xethercatTestLoopWaitOp(&fx, 3000), "21d DC 配置后进入 OP");
    memset(&info, 0, sizeof(info));
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_slaveInfo(fx.m_master, 0, &info) &&
                    info.m_hasDc == 1u,
                    "21d slaveInfo.m_hasDc = 1（0x0008 bit2 来自从站栈）");
    xethercatTestLoopPump(&fx, 10);

    /* a. 系统时间稳态读 = 主站参考时间 M（偏移收敛为 0：两端同一只钟）。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(fx.m_net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSysTime, buf, 8u,
                                            &wkc) &&
                    wkc == 1u,
                    "21d 读从站栈 0x0910（FPRD 经网段）");
    XETHERCAT_CHECK(pass, fail,
                    ((uint64_t)XEtherCAT_readU32(buf) |
                     ((uint64_t)XEtherCAT_readU32(buf + 4u) << 32)) ==
                        g_xethercatDcClockNs,
                    "21d 0x0910 稳态读 = 主站时间 M（同钟收敛，偏移 0）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATMaster_dcTime(fx.m_master, &dcTime) &&
                    XEtherCATMaster_dcOffset(fx.m_master, &dcOffset) &&
                    dcTime == g_xethercatDcClockNs && dcOffset == 0,
                    "21d dcTime = M 且 dcOffset = 0");

    /* b. SYNC0 惰性计数：推进假时钟后计数前进（起始时间在激活后 +100ms 的整
     *    周期边界，周期 = 主站周期 2ms；ESI AssignActivate 0x300 = 仅 SYNC0，
     *    0x0981 高字节 = 0x03（同步单元 + SYNC0），SYNC1 位不置）。 */
    sync0a = XEtherCATSlave_sync0Count(&fx.m_slave);
    g_xethercatDcClockNs += 400000000u; /* 400 ms = 200 个 2ms 周期（跨过 +100ms 起始） */
    xethercatTestLoopPump(&fx, 10);
    sync0b = XEtherCATSlave_sync0Count(&fx.m_slave);
    XETHERCAT_CHECK(pass, fail, sync0b > sync0a,
                    "21d SYNC0 计数随时钟前进");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlave_sync1Count(&fx.m_slave) == 0u,
                    "21d SYNC1 未激活（AssignActivate 0x300 无 bit10）");
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestNetRegRead(fx.m_net, kSrcMac, 1u,
                                            (uint16_t)XEtherCATReg_DcSyncActivate,
                                            buf, 1u, &wkc) &&
                    wkc == 1u && (buf[0] & 0x03u) == 0x03u && (buf[0] & 0x04u) == 0u,
                    "21d 0x0981 = 同步单元|SYNC0（bit0|bit1），SYNC1 位清");

    xethercatTestLoopDeinit(&fx);
    return (*fail == 0);
}

/**
 * @brief 21e 从站栈包 XObject（XEtherCATSlaveObject）：定时器 run + 信号桥 +
 *        堆/栈两形态。协议层推进语义不变（同一 run 入口）。
 */
static int g_loopObjStateSignals;
static int g_loopObjEmcySignals;

static void xethercatTestLoopObjOnState(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++g_loopObjStateSignals;
}

static void xethercatTestLoopObjOnEmcy(XObject* sender, XVarList* args)
{
    (void)sender;
    (void)args;
    ++g_loopObjEmcySignals;
}

static bool xethercatTestSlaveObjectWrap(int* pass, int* fail)
{
    XEtherCATSlaveObject obj;
    XEtherCATSlaveObject* heap;
    uint8_t frame[XETHERCAT_MAX_MAILBOX];
    uint8_t recv[XETHERCAT_MAX_MAILBOX];
    uint16_t service;
    uint16_t got;
    uint64_t value = 0u;
    uint32_t bits = 0u;
    uint32_t abortCode = 0u;
    bool cond;

    XPrintf("========== 21e. 闭环：从站栈包 XObject（定时器 run + 信号桥） ==========\n");
    g_loopObjStateSignals = 0;
    g_loopObjEmcySignals = 0;
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveObject_init(&obj, NULL, NULL, NULL),
                    "21e 栈上 init（缺省 ZS-DIO 字典 + 软件 ESC）");
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveObject_state(&obj) == XEtherCATState_Init &&
                    !XEtherCATSlaveObject_running(&obj),
                    "21e 初态 INIT 且 run 定时器未启动");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveObject_startRun(&obj, 1u),
                    "21e startRun(1ms) 受理");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveObject_startRun(&obj, 5u),
                    "21e 已在跑时 startRun 拒绝（不静默换周期）");

    (void)XObject_connect_2((XObject*)&obj,
                            XSignal(XEtherCATSlaveObject_stateChanged_signal),
                            xethercatTestLoopObjOnState);
    (void)XObject_connect_2((XObject*)&obj,
                            XSignal(XEtherCATSlaveObject_emergencyRaised_signal),
                            xethercatTestLoopObjOnEmcy);

    /* 真 ESC 口径：INIT→PREOP 迁移校验 SM0/SM1 配置与 EEPROM 归属，先编程。 */
    XETHERCAT_CHECK(pass, fail,
                    xethercatTestSlaveSmBlock(&obj.m_slave, (uint16_t)XEtherCATReg_Sm0,
                                              0x1000u, 128u, 0x26u) &&
                    xethercatTestSlaveSmBlock(&obj.m_slave, (uint16_t)XEtherCATReg_Sm1,
                                              0x1080u, 128u, 0x22u) &&
                    XEtherCATSlaveEsc_write8(&obj.m_slave.m_esc,
                                             (uint16_t)XEtherCATReg_EepromConfig, 0x01u),
                    "21e 先编程 SM0/SM1 邮箱窗口 + EEPROM 归 PDI（PREOP 校验前提）");

    /* a. 定时器驱动的 run：写 AL 控制后不手工调 run，pump 等定时器推进。 */
    (void)XEtherCATSlaveEsc_write16(&obj.m_slave.m_esc,
                                    (uint16_t)XEtherCATReg_AlControl, 0x0002u);
    xethercatTestPumpMs(20);
    XETHERCAT_CHECK(pass, fail,
                    XEtherCATSlaveObject_state(&obj) == XEtherCATState_PreOp &&
                    g_loopObjStateSignals >= 1,
                    "21e 定时器 run 推进 AL 到 PREOP 且 stateChanged 信号发出");

    /* b. 邮箱路径也由定时器 run 推进：写 SM0 请求（不手工 run）→ pump →
     *    SM1 出现 expedited 上传应答。 */
    /* 请求帧长 10 = CoE 头 2 + 命令 1 + 索引 2 + 子索引 1 + expedited 数据 4。 */
    xethercatTestSlaveMbxFrame(frame, 10u, 1u,
                               (uint16_t)XEtherCATCoeService_SdoRequest,
                               (uint8_t)XEtherCATSdoCommand_UploadRequest,
                               0x1000u, 0u, NULL, 0u);
    cond = XEtherCATSlaveEsc_writeBlock(&obj.m_slave.m_esc, 0x1000u, frame,
                                        (uint32_t)XETHERCAT_MBX_HEADER_LEN + 10u);
    xethercatTestPumpMs(20);
    cond = cond && xethercatTestSlaveMailboxFull(&obj.m_slave) &&
           (got = xethercatTestSlaveMbxRecv(&obj.m_slave, recv, sizeof(recv))) >= 10u &&
           (service = (uint16_t)((XEtherCAT_readU16(recv + 6u) >> 12) & 0x0Fu)) ==
               (uint16_t)XEtherCATCoeService_SdoResponse &&
           recv[11] == 0u && XEtherCAT_readU32(recv + 12u) == 0x00000008u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "21e 定时器 run 推进 CoE：0x1000:0 expedited 应答（值 8）");

    /* c. EMCY 受理信号 + 由 run 发进 SM1：先读走上一帧 CoE 应答腾出 SM1，
     *    再 raise → 信号 → run 把 EMCY 打包写进 SM1。 */
    (void)xethercatTestSlaveMbxRecv(&obj.m_slave, recv, sizeof(recv)); /* 腾 SM1 */
    cond = XEtherCATSlaveObject_raiseEmergency(&obj, 0x5002u, 0x11u, NULL, 0u) &&
           g_loopObjEmcySignals == 1;
    xethercatTestPumpMs(20);
    got = xethercatTestSlaveMbxRecv(&obj.m_slave, recv, sizeof(recv));
    /* 无厂商数据的 EMCY：负载 = 固定 5 字节（服务 + 错误码 + 寄存器）。 */
    cond = cond && got >= 5u &&
           ((XEtherCAT_readU16(recv + 6u) >> 12) & 0x0Fu) ==
               (uint16_t)XEtherCATCoeService_Emergency &&
           XEtherCAT_readU16(recv + 8u) == 0x5002u && recv[10] == 0x11u &&
           XEtherCATSlave_emcySent(&obj.m_slave) == 1u;
    XETHERCAT_CHECK(pass, fail, cond,
                    "21e raise → emergencyRaised 信号 → run 写 SM1（CoE 服务 0x01）");

    XEtherCATSlaveObject_stopRun(&obj);
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveObject_running(&obj),
                    "21e stopRun 停定时器");
    XClassDeinit((XClass*)&obj);

    /* d. 堆形态 create/delete + setIdentity 转发（OD 0x1018 同步）。 */
    heap = XEtherCATSlaveObject_create(NULL, NULL, NULL);
    XETHERCAT_CHECK(pass, fail, heap != NULL, "21e create 堆对象");
    if (heap) {
        XEtherCATSlaveObject_setIdentity(heap, 0x00000111u, 2u, 3u, 4u);
        cond = XEtherCATSlaveOd_read(XEtherCATSlaveObject_slave(heap)->m_od, 0x1018u, 1u,
                                     &value, &bits, &abortCode) &&
               abortCode == 0u && value == 0x00000111u;
        XETHERCAT_CHECK(pass, fail, cond,
                        "21e setIdentity 转发写进 OD 0x1018:1");
        XClassDelete((XClass*)heap);
    }
    heap = XEtherCATSlaveObject_create(NULL, NULL, NULL);
    XETHERCAT_CHECK(pass, fail, heap != NULL, "21e 重建堆对象（前一个已释放）");
    if (heap) XClassDelete((XClass*)heap);
    return (*fail == 0);
}

/**
 * @brief S13 闭环分派：21a 基础 / 21b EMCY / 21c 看门狗 / 21d DC / 21e XObject。
 */
static bool xethercatTestClosedLoop(int* pass, int* fail)
{
    (void)xethercatTestClosedLoopBasic(pass, fail);
    (void)xethercatTestClosedLoopEmcy(pass, fail);
    (void)xethercatTestClosedLoopWatchdog(pass, fail);
    (void)xethercatTestClosedLoopDc(pass, fail);
    (void)xethercatTestSlaveObjectWrap(pass, fail);
    return (*fail == 0);
}

/* ==================== 11d：SlaveDc / SlaveEeprom 引擎单元回归 ==================== */

/**
 * @brief 11d：DC 寄存器引擎与 EEPROM 引擎的直接单元回归。
 * @details 两引擎是软件 ESC 与虚拟从站共同委托的语义单源（2026-12-15 抽取），
 *          这里不搭网段、直接构造引擎实例验证寄存器语义——任何一条都能独立
 *          变红（对应实现口径被改动时）。
 */
static bool xethercatTestSlaveEngines(int* pass, int* fail)
{
    XEtherCATSlaveDc dc;
    XEtherCATSlaveEeprom ee;
    uint16_t siiImage[4];
    uint8_t b = 0u;

    XPrintf("========== 11d. SlaveDc / SlaveEeprom 引擎单元回归 ==========\n");

    /* ---- 11d-a. DC：锁存与系统时间（RawWrite 模式） ---- */
    XEtherCATSlaveDc_init(&dc);
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveDc_capable(&dc), "DC 引擎缺省不支持 DC");
    XEtherCATSlaveDc_setCapable(&dc, true);
    XEtherCATSlaveDc_setRawNs(&dc, 1000u);
    XEtherCATSlaveDc_latch(&dc, NULL);
    (void)XEtherCATSlaveDc_readByte(&dc, 0x0918u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0xE8u, "0x0918 锁存原始计数低字节（1000=0x3E8）");
    (void)XEtherCATSlaveDc_readByte(&dc, 0x0900u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0xE8u, "0x0900 端口锁存 = 原始计数低 32 位（NULL 口径）");
    XEtherCATSlaveDc_setSysTime(&dc, 5000u);
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_rawNs(&dc) == 5000u,
                "RawWrite 模式：0x0910 写改原始计数（偏移不动）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_systemTime(&dc) == 5000u,
                "系统时间 = 原始计数 + 偏移（0x0910 读出口径）");

    /* ---- 11d-b. DC：OffsetAdjust 模式与 0x0920 偏移 ---- */
    XEtherCATSlaveDc_init(&dc);
    XEtherCATSlaveDc_setCapable(&dc, true);
    XEtherCATSlaveDc_setSysTimeMode(&dc, XEtherCATSlaveDcSysTime_OffsetAdjust);
    XEtherCATSlaveDc_setRawNs(&dc, 1000u);
    XEtherCATSlaveDc_setSysTime(&dc, 7000u);
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_rawNs(&dc) == 1000u,
                "OffsetAdjust 模式：原始计数不变");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_offsetNs(&dc) == 6000u,
                "偏移 = 写入值 − 原始计数（虚拟从端口径）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_systemTime(&dc) == 7000u,
                "0x0910 读回 = 写入值");

    /* ---- 11d-c. DC：事务写副作用 / 计算值区忽略 / 不归引擎字节 ---- */
    XEtherCATSlaveDc_init(&dc);
    XEtherCATSlaveDc_setCapable(&dc, true);
    {
        uint8_t w[8] = { 0x10u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u };
        XEtherCATSlaveDc_onWriteTx(&dc, 0x0920u, w, 8u);   /* 0x0920 = 0x10 */
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_offsetNs(&dc) == 0x10u,
                "onWriteTx 覆盖 0x0920 → 偏移收口");
    (void)XEtherCATSlaveDc_writeByte(&dc, 0x0910u, 0xABu);
    (void)XEtherCATSlaveDc_readByte(&dc, 0x0910u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0x10u, "计算值区接受写但忽略（0x0910 仍为偏移口径）");
    XETHERCAT_CHECK(pass, fail, !XEtherCATSlaveDc_writeByte(&dc, 0x092Cu, 0xAAu),
                "0x092C 不归引擎（委托方回落自己的存储）");
    {
        uint8_t w1[1] = { 0x07u };
        XEtherCATSlaveDc_onWriteTx(&dc, 0x0981u, w1, 1u);
    }
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_activate(&dc) == 0x07u,
                "0x0981 同步激活位收口");
    XEtherCATSlaveDc_setCapable(&dc, false);
    (void)XEtherCATSlaveDc_readByte(&dc, 0x0910u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0u, "不支持 DC：0x09xx 读一律 0");
    XEtherCATSlaveDc_setCapable(&dc, true);

    /* ---- 11d-d. DC：SYNC 脉冲计数纯数学（边界） ---- */
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_pulseCount(999u, 1000u, 500u) == 0u,
                "now < start → 0 个脉冲");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_pulseCount(2000u, 1000u, 500u) == 3u,
                "首拍即计数 1（真机口径）");
    XETHERCAT_CHECK(pass, fail, XEtherCATSlaveDc_pulseCount(2000u, 1000u, 0u) == 0u,
                "周期 0 → 不计数");

    /* ---- 11d-e. EEPROM：状态机推进 / NACK / R64 / 数据窗 ----
     * @note  BUSY(0x8000)/NACK(0x2000) 在状态字高字节（0x0503）、
     *        R64(0x0040) 在低字节（0x0502）——按位所在字节分别取。 */
    XEtherCATSlaveEeprom_init(&ee, siiImage, 4u);
    siiImage[0] = 0x1234u;
    siiImage[1] = 0x5678u;
    XEtherCATSlaveEeprom_setR64(&ee, true);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0502u, &b);
    XETHERCAT_CHECK(pass, fail, (b & XETHERCAT_EEPROM_R64) != 0u, "R64 钩子 → 状态字带 R64");
    XEtherCATSlaveEeprom_setNackLeft(&ee, 0u);   /* 本段不装 NACK：专测 busy 递减 */
    XEtherCATSlaveEeprom_setBusyReads(&ee, 2u);
    {
        /* 命令写布局（引擎 off=0）：data[0]=0x0502 状态低字节、data[1]=命令、
         * data[2..3]=字地址。CMD_READ = 0x01。 */
        uint8_t w[4] = { 0x00u, XETHERCAT_EEPROM_CMD_READ, 0x00u, 0x00u };
        XEtherCATSlaveEeprom_onWriteTx(&ee, 0x0502u, w, 4u);   /* READ，字地址 0 */
    }
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0503u, &b);
    XETHERCAT_CHECK(pass, fail, (b & (uint8_t)(XETHERCAT_EEPROM_BUSY >> 8u)) != 0u,
                "读命令装 busy：第一次状态读带 BUSY");
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0502u, &b);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0503u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0u, "busy 递减完毕 → 状态干净");
    XEtherCATSlaveEeprom_setNackLeft(&ee, 1u);
    {
        uint8_t w[2] = { 0x00u, XETHERCAT_EEPROM_CMD_READ };
        XEtherCATSlaveEeprom_onWriteTx(&ee, 0x0502u, w, 2u);   /* READ 装一次 NACK */
        w[1] = XETHERCAT_EEPROM_CMD_NOP;                       /* NOP：清 pending NACK */
        XEtherCATSlaveEeprom_onWriteTx(&ee, 0x0502u, w, 2u);
    }
    /* busy(2 次) 排干后第三次状态读才轮到 NACK 位——NOP 已清，读到 0。 */
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0502u, &b);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0503u, &b);
    XETHERCAT_CHECK(pass, fail, (b & (uint8_t)(XETHERCAT_EEPROM_NACK >> 8u)) == 0u,
                "NOP 清掉 pending NACK（不再报出）");
    XEtherCATSlaveEeprom_setNackLeft(&ee, 1u);
    {
        uint8_t w[2] = { 0x00u, XETHERCAT_EEPROM_CMD_READ };
        XEtherCATSlaveEeprom_onWriteTx(&ee, 0x0502u, w, 2u);   /* READ 不 NOP：NACK 报出 */
    }
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    XEtherCATSlaveEeprom_onReadTx(&ee, 0x0502u, 1u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0503u, &b);
    XETHERCAT_CHECK(pass, fail, (b & (uint8_t)(XETHERCAT_EEPROM_NACK >> 8u)) != 0u,
                "未 NOP 的对照：NACK 真的报出（缺它上一条恒绿）");
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0508u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0x34u, "0x0508 数据窗按字地址取镜像低字节（0x1234）");
    (void)XEtherCATSlaveEeprom_writeByte(&ee, 0x0508u, 0x78u);
    (void)XEtherCATSlaveEeprom_readByte(&ee, 0x0508u, &b);
    XETHERCAT_CHECK(pass, fail, b == 0x78u, "0x0508 数据写落镜像（读回验证）");

    XPrintf("========== 11d 完成（累计通过 %d / 失败 %d）==========\n", *pass, *fail);
    return *fail == 0;
}

bool XEtherCATTest_runAll(void)
{
    int pass = 0;
    int fail = 0;
    XEtherCATPort* vport;
    XEtherCATVirtualSlave* slave;
    XEtherCATMaster* master;
    XEtherCATSlaveSetup setup;
    uint8_t out[2];
    uint8_t in[2];
    uint8_t sdoData[4];
    uint64_t t;
    uint64_t c0;
    XMemoryStatistics memBase;
    XMemoryStatistics memNow;
    bool memStatsOn;
#if XINDUSTRY_CHANNEL_ON
    XEtherCATZsDioIo zsIo;   /**< 全 runAll 共用的模块（内置 ESI；栈上，末尾 deinit）。 */
#endif

    XPrintf("========== XEtherCAT 主站/链路回归 ==========\n");
    (void)xethercatTestFrameCodec(&pass, &fail);
    (void)xethercatTestEsi(&pass, &fail);
    (void)xethercatTestEsiLoadFile(&pass, &fail);
    (void)xethercatTestEsiFillSetup(&pass, &fail);
    (void)xethercatTestSiiParse(&pass, &fail);

    /* ---- 2. 主站全流程（虚拟从站） ---- */
    XPrintf("========== 2. 主站扫描/配置/周期 ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    XETHERCAT_CHECK(&pass, &fail, vport != NULL && slave != NULL, "虚拟口/虚拟从站创建");
    if (!vport || !slave) {
        if (vport) XClassDelete(vport);
        if (slave) XEtherCATVirtualSlave_delete(slave);
        XPrintf("========== 完成：通过 %d / 失败 %d ==========\n", pass, fail);
        return fail == 0;
    }
#if XINDUSTRY_CHANNEL_ON
    /* 既有用例沿用旧手工配置口径（DC 关）；模块本身按 ESI 构建一次，声明表复用。 */
    XEtherCATZsDioIo_init(&zsIo);
    XEtherCATIoModule_setEsiDcEnabled(&zsIo.m_base, false);
    {
        bool zsBuilt = XEtherCATIoModule_build(&zsIo.m_base);
        if (!zsBuilt)
            XPrintf("       [diag] ZS-DIO 模块构建失败：%s\n",
                    XEtherCATIoModule_errorText(&zsIo.m_base));
        XETHERCAT_CHECK(&pass, &fail, zsBuilt,
                    "ZS-DIO 模块构建（既有用例的 DC 关口径）");
    }
    g_zsDioIo = &zsIo;
#endif
    XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
    master = XEtherCATMaster_create(vport);
    XETHERCAT_CHECK(&pass, &fail, master != NULL, "主站创建");
    xethercatTestZsDioSetup(&setup);
    XETHERCAT_CHECK(&pass, &fail, g_esiDevice.m_setup.m_vendorId == setup.m_vendorId &&
                g_esiDevice.m_setup.m_productCode == setup.m_productCode &&
                g_esiDevice.m_setup.m_outputStart == setup.m_outputStart &&
                g_esiDevice.m_setup.m_inputStart == setup.m_inputStart,
                "ESI 自动配置与静态表一致");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATEsi_applyToMaster(master, &g_esiDevice, 1),
                "ESI 自动配置主站");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_start(master, 2u), "启动主站");
    /* 两轮配置：第一轮（逐台到 PREOP）全部完成前布局尚未计算。 */
    t = 0u;
    while (t < 2000u && !XEtherCATMaster_layoutReady(master) &&
           XEtherCATMaster_slaveCount(master) < 1) {
        xethercatTestPumpMs(1);
        ++t;
    }
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_slaveCount(master) == 1 &&
                !XEtherCATMaster_layoutReady(master) &&
                XEtherCATMaster_outputBytes(master) == 0u &&
                XEtherCATMaster_inputBytes(master) == 0u,
                "第一轮进行中布局未计算（output/input 都是 0）");
    XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitOperational(master, 3000),
                "3 秒内进入 OP");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_layoutReady(master),
                "进 OP 后布局已计算（layoutReady）");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_slaveCount(master) == 1,
                "发现 1 台从站");
    {
        XEtherCATSlaveInfo info;
        XEtherCATSlaveSetup chosen;
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_slaveInfo(master, 0, &info),
                    "读从站信息");
        XETHERCAT_CHECK(&pass, &fail, info.m_stationAddress == 1u, "站地址=1");
        XETHERCAT_CHECK(&pass, &fail,
                    info.m_vendorId == 0x00000B95u && info.m_productCode == 0x00000008u &&
                    info.m_revisionNo == 0x00000001u &&
                    info.m_serialNo == 0x12345678u,
                    "SII 身份四元组写进 slaveInfo（0x0B95/8/1/0x12345678）");
        XETHERCAT_CHECK(&pass, &fail,
                    info.m_siiMbxOut == 0x1000u && info.m_siiMbxOutLen == 128u &&
                    info.m_siiMbxIn == 0x1080u && info.m_siiMbxInLen == 128u &&
                    info.m_siiMbxProtocol == 0x0004u,
                    "SII 邮箱固定区写进 slaveInfo（0x1000/128、0x1080/128、CoE）");
        memset(&chosen, 0, sizeof(chosen));
        XETHERCAT_CHECK(&pass, &fail,
                    XEtherCATMaster_slaveSetup(master, 0, &chosen) &&
                    chosen.m_vendorId == g_esiDevice.m_setup.m_vendorId &&
                    chosen.m_productCode == g_esiDevice.m_setup.m_productCode &&
                    chosen.m_revisionNo == g_esiDevice.m_setup.m_revisionNo &&
                    chosen.m_mailboxOutStart == g_esiDevice.m_setup.m_mailboxOutStart &&
                    chosen.m_outputStart == g_esiDevice.m_setup.m_outputStart,
                    "slaveSetup(0) 与 ESI 解析出的配置一致");
    }
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_cycleCount(master) > 0u, "周期计数前进");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_lastWkc(master) == 3u, "单从站 LRW WKC=3");
    /* 单从站直连虚拟口（没有网段时间源）也要在周期帧里带 FRMW：参考从站 = 0，
     * FRMW 期望 WKC = 1；主站取的是 LRW 的 WKC（上一行仍是 3）。 */
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_stats(master)->m_dcFrames > 0u &&
                XEtherCATMaster_dcRefSlave(master) == 0,
                "单从站直连：周期帧带 FRMW（m_dcFrames > 0）且 dcRefSlave=0");

    out[0] = 0x05u; out[1] = 0x00u;
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_writeOutputs(master, 0u, out, 2u),
                "写输出镜像");
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATVirtualSlave_outputs(slave) == 0x05u,
                "从站收到继电器位图 0x05");

    XEtherCATVirtualSlave_setInputs(slave, 0xA5u);
    xethercatTestPumpMs(30);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_readInputs(master, 0u, in, 1u) == 1u &&
                in[0] == 0xA5u, "主站读到 DI 位图 0xA5");

    /* ---- 3. CoE SDO ---- */
    XPrintf("========== 3. CoE SDO ==========\n");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_sdoRead(master, 11u, 0x1018u, 1u, 200u),
                "SDO 读身份入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 11u) {
            XETHERCAT_CHECK(&pass, &fail, r.m_status == 0, "SDO 读 0x1018:1 成功");
            XETHERCAT_CHECK(&pass, &fail, r.m_len == 4u &&
                        XEtherCAT_readU32(r.m_data) == 0x00000B95u,
                        "厂商 ID=0x00000B95");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 读超时");

    sdoData[0] = 0x00u; sdoData[1] = 0x1Au;
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoWrite(master, 12u, 0x1C12u, 1u, sdoData, 2u, 200u),
                "SDO 写入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 12u) {
            XETHERCAT_CHECK(&pass, &fail, r.m_status == 0, "SDO 写 0x1C12:1 成功");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 写超时");

    /* 写入值是真的存下来了（写回原值 0x1A00，不是改掉分配）。 */
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoRead(master, 13u, 0x1C12u, 1u, 200u),
                "SDO 读回 0x1C12:1 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 13u) {
            XETHERCAT_CHECK(&pass, &fail,
                        r.m_status == 0 && r.m_len == 2u &&
                        XEtherCAT_readU16(r.m_data) == 0x1A00u,
                        "SDO 读回 0x1C12:1 = 0x1A00（写入值真的存起来）");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 读回超时");

    /* 写一个与缺省（0x1A00）不同的值再读回，证明「写入真的存下来」（写回原值
     * 恒真不算证据）；随后恢复原来的分配，后面的重启仍要过 PDO 核对。 */
    sdoData[0] = 0x01u; sdoData[1] = 0x1Au; /* 0x1A01 */
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoWrite(master, 14u, 0x1C12u, 1u, sdoData, 2u, 200u),
                "SDO 写入不同值 0x1A01 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 14u) {
            XETHERCAT_CHECK(&pass, &fail, r.m_status == 0,
                        "SDO 写 0x1C12:1=0x1A01 成功");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 写 0x1A01 超时");
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoRead(master, 15u, 0x1C12u, 1u, 200u),
                "SDO 读回 0x1A01 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 15u) {
            XETHERCAT_CHECK(&pass, &fail,
                        r.m_status == 0 && r.m_len == 2u &&
                        XEtherCAT_readU16(r.m_data) == 0x1A01u,
                        "SDO 读回 0x1A01（与缺省值不同，证明写入真的存起来）");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 读回 0x1A01 超时");
    sdoData[0] = 0x00u; sdoData[1] = 0x1Au; /* 恢复 0x1A00 */
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoWrite(master, 16u, 0x1C12u, 1u, sdoData, 2u, 200u),
                "SDO 写回原分配 0x1A00 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 16u) {
            XETHERCAT_CHECK(&pass, &fail, r.m_status == 0,
                        "SDO 恢复 0x1C12:1=0x1A00 成功");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 恢复 0x1A00 超时");

    /* 虚拟从站的 abort 码：对象存在但子索引越界 = 0x06090011；
     * 对象不存在 = 0x06020000（SOES ABORT_NOSUBINDEX / ABORT_NOOBJECT）。 */
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoRead(master, 17u, 0x1C12u, 5u, 200u),
                "SDO 读越界子索引 0x1C12:5 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 17u) {
            XETHERCAT_CHECK(&pass, &fail,
                        r.m_status == (int)XEtherCATError_Sdo &&
                        XEtherCAT_readU32(r.m_data) == 0x06090011u,
                        "越界子索引 abort 码 = 0x06090011（不是 0x06020000）");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 越界子索引超时");
    XETHERCAT_CHECK(&pass, &fail,
                XEtherCATMaster_sdoRead(master, 18u, 0x1234u, 0u, 200u),
                "SDO 读不存在的对象 0x1234 入队");
    t = 0u;
    while (t < 1000u) {
        XEtherCATSdoResult r;
        xethercatTestPumpMs(1);
        ++t;
        if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 18u) {
            XETHERCAT_CHECK(&pass, &fail,
                        r.m_status == (int)XEtherCATError_Sdo &&
                        XEtherCAT_readU32(r.m_data) == 0x06020000u,
                        "不存在的对象 abort 码 = 0x06020000");
            break;
        }
    }
    if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "SDO 不存在对象超时");

    /* ---- 3b. SII / EEPROM 读取（OP 之后） ---- */
    XPrintf("========== 3b. SII/EEPROM 读取（OP 之后） ==========\n");
    {
        XEtherCATSiiResult sii;
        uint64_t reads0;
        uint64_t readsB;
        uint64_t readsG;
        uint64_t timeouts0;

        /* b. 正常读：身份固定区 8 个字。 */
        reads0 = XEtherCATVirtualSlave_eepromReads(slave);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 31u, 0x0008u, 8u, 500u, 40),
                    "SII 读受理（字 0x08 起 8 字）");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 31u, &sii, 1000),
                    "SII 读 1 秒内完成");
        XETHERCAT_CHECK(&pass, &fail, sii.m_reqId == 31u && sii.m_status == 0,
                    "SII 结果 reqId=31 / status=0");
        XETHERCAT_CHECK(&pass, &fail, sii.m_wordsDone == 8u, "SII 读回 8 字");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_words[0] == 0x0B95u && sii.m_words[1] == 0x0000u &&
                    sii.m_words[2] == 0x0008u && sii.m_words[3] == 0x0000u &&
                    sii.m_words[4] == 0x0001u && sii.m_words[5] == 0x0000u &&
                    sii.m_words[6] == 0x5678u && sii.m_words[7] == 0x1234u,
                    "SII 身份 8 字逐值（0x0B95,0,8,0,1,0,0x5678,0x1234）");
        readsB = XEtherCATVirtualSlave_eepromReads(slave) - reads0;
        XETHERCAT_CHECK(&pass, &fail, readsB == 4u, "非 R64 时 8 字需 4 条读命令");

        /* b2. 缺省 SII 镜像：类别 10（字符串）与类别 30（General 32 字）。 */
        {
            uint16_t image[0x72];
            uint32_t off2 = 0u;
            uint32_t cnt2 = 0u;
            char name[32];

            memset(image, 0, sizeof(image));
            XETHERCAT_CHECK(&pass, &fail,
                        xethercatTestSiiReadRetry(master, 0, 36u, 0x0040u, 0x0032u, 500u, 40),
                        "SII 读类别区受理（字 0x40 起 50 字）");
            XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 36u, &sii, 1000),
                        "类别区读取完成");
            if (sii.m_status == 0 && sii.m_wordsDone == 0x0032u)
                memcpy(image + 0x40, sii.m_words, 0x0032u * sizeof(uint16_t));
            name[0] = '\0';
            off2 = 0u; cnt2 = 0u;
            XETHERCAT_CHECK(&pass, &fail,
                        sii.m_status == 0 &&
                        XEtherCATSii_findCategory(image, 0x72u, 10u, &off2, &cnt2) &&
                        off2 == 0x42u && cnt2 == 12u,
                        "缺省镜像类别 10 数据首字 0x42 / 12 字");
            XETHERCAT_CHECK(&pass, &fail,
                        sii.m_status == 0 &&
                        XEtherCATSii_string(image, 0x72u, 1u, name, sizeof(name)) &&
                        strcmp(name, "ZS-DIO-R-5A-8-ETHERCAT") == 0,
                        "缺省镜像字符串 = ZS-DIO-R-5A-8-ETHERCAT");
            off2 = 0u; cnt2 = 0u;
            XETHERCAT_CHECK(&pass, &fail,
                        sii.m_status == 0 &&
                        XEtherCATSii_findCategory(image, 0x72u, 30u, &off2, &cnt2) &&
                        off2 == 0x50u && cnt2 == 32u,
                        "缺省镜像类别 30 数据首字 0x50 / 32 字");
        }

        /* e. 读完立即恢复周期。 */
        c0 = XEtherCATMaster_cycleCount(master);
        xethercatTestPumpMs(30);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_cycleCount(master) > c0,
                    "SII 完成后周期计数继续增长");

        /* c. 忙等路径：每条读命令产生 3 次忙状态读。 */
        XEtherCATVirtualSlave_setEepromBusyReads(slave, 3u);
        timeouts0 = XEtherCATMaster_stats(master)->m_timeouts;
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 32u, 0x0008u, 8u, 500u, 40),
                    "SII 读受理（忙等场景）");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 32u, &sii, 1000),
                    "忙等后 SII 完成");
        XETHERCAT_CHECK(&pass, &fail, sii.m_status == 0 && sii.m_wordsDone == 8u,
                    "忙等路径 success / 8 字");
        XETHERCAT_CHECK(&pass, &fail,
                    XEtherCATMaster_stats(master)->m_timeouts == timeouts0,
                    "忙等路径不产生事务超时计数");
        XEtherCATVirtualSlave_setEepromBusyReads(slave, 0u);

        /* d1. NACK 2 次后成功。 */
        XEtherCATVirtualSlave_setEepromNackLeft(slave, 2u);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 33u, 0x0008u, 8u, 500u, 40),
                    "SII 读受理（NACK×2 场景）");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 33u, &sii, 1000),
                    "NACK×2 后 SII 完成");
        XETHERCAT_CHECK(&pass, &fail, sii.m_status == 0 && sii.m_wordsDone == 8u,
                    "NACK×2 后重试成功");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_words[0] == 0x0B95u && sii.m_words[7] == 0x1234u,
                    "NACK×2 后数据正确");

        /* d2. NACK 50 次：重试用尽 → Error_Eeprom；主站留在 OP、周期继续。 */
        XEtherCATVirtualSlave_setEepromNackLeft(slave, 50u);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 34u, 0x0008u, 8u, 500u, 40),
                    "SII 读受理（NACK 耗尽场景）");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 34u, &sii, 1000),
                    "NACK 耗尽后 SII 仍收口（有完成事件）");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_status == (int)XEtherCATError_Eeprom && sii.m_wordsDone == 0u,
                    "NACK 重试用尽 → Error_Eeprom / 0 字");
        XEtherCATVirtualSlave_setEepromNackLeft(slave, 0u);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_isOperational(master),
                    "SII 失败后主站仍在 OP");
        c0 = XEtherCATMaster_cycleCount(master);
        xethercatTestPumpMs(30);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_cycleCount(master) > c0,
                    "SII 失败后周期继续");

        /* g. R64：每次读 4 字 → 8 字只需 2 条读命令。 */
        XEtherCATVirtualSlave_setEepromR64(slave, true);
        reads0 = XEtherCATVirtualSlave_eepromReads(slave);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 35u, 0x0008u, 8u, 500u, 40),
                    "SII 读受理（R64 场景）");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 35u, &sii, 1000),
                    "R64 场景 SII 完成");
        XETHERCAT_CHECK(&pass, &fail, sii.m_status == 0 && sii.m_wordsDone == 8u,
                    "R64 场景 success / 8 字");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_words[0] == 0x0B95u && sii.m_words[6] == 0x5678u &&
                    sii.m_words[7] == 0x1234u, "R64 场景数据与 2 字模式一致");
        readsG = XEtherCATVirtualSlave_eepromReads(slave) - reads0;
        XETHERCAT_CHECK(&pass, &fail, readsG == 2u && readsG < readsB,
                    "R64 读命令数（2）少于非 R64（4）");
        XEtherCATVirtualSlave_setEepromR64(slave, false);

        /* b3. setIdentity：SII 固定区与 CoE 0x1018 同源。 */
        XEtherCATVirtualSlave_setIdentity(slave, 0x1111u, 0x2222u, 0x3333u, 0x4444u);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 38u, 0x0008u, 8u, 500u, 40),
                    "改身份后 SII 读受理");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 38u, &sii, 1000),
                    "改身份后 SII 读完成");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_status == 0 && sii.m_words[0] == 0x1111u &&
                    sii.m_words[2] == 0x2222u && sii.m_words[4] == 0x3333u &&
                    sii.m_words[6] == 0x4444u,
                    "setIdentity 同步 SII 固定区身份字");
        XETHERCAT_CHECK(&pass, &fail,
                    XEtherCATMaster_sdoRead(master, 39u, 0x1018u, 1u, 200u),
                    "改身份后 SDO 读入队");
        t = 0u;
        while (t < 1000u) {
            XEtherCATSdoResult r;
            xethercatTestPumpMs(1);
            ++t;
            if (XEtherCATMaster_lastSdoResult(master, &r) && r.m_reqId == 39u) {
                XETHERCAT_CHECK(&pass, &fail, r.m_status == 0 && r.m_len == 4u &&
                            XEtherCAT_readU32(r.m_data) == 0x00001111u,
                            "setIdentity 同步 CoE 0x1018:1");
                break;
            }
        }
        if (t >= 1000u) XETHERCAT_CHECK(&pass, &fail, false, "改身份后 SDO 读超时");
        XEtherCATVirtualSlave_setIdentity(slave, 0x00000B95u, 0x00000008u,
                                          0x00000001u, 0x12345678u);

        /* 5d. 总截止：从站一直忙 → 请求以 Timeout 收口（不是永远挂住）。 */
        XEtherCATVirtualSlave_setEepromBusyReads(slave, 1000u);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 47u, 0x0008u, 8u, 30u, 40),
                    "忙等超时场景受理");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 47u, &sii, 1000),
                    "忙等超时后 SII 收口");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_status == (int)XEtherCATError_Timeout && sii.m_wordsDone == 0u,
                    "总截止超时 → Error_Timeout / 0 字");
        XEtherCATVirtualSlave_setEepromBusyReads(slave, 0u);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_isOperational(master),
                    "SII 超时后主站仍在 OP");

        /* 5e. WKC=0（从站站地址改成不匹配）→ 立即失败收口，不走配置重试。 */
        XEtherCATVirtualSlave_setStationAddress(slave, 5u);
        XETHERCAT_CHECK(&pass, &fail,
                    xethercatTestSiiReadRetry(master, 0, 48u, 0x0008u, 2u, 500u, 40),
                    "WKC=0 场景受理");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 48u, &sii, 1000),
                    "WKC=0 后 SII 收口");
        XETHERCAT_CHECK(&pass, &fail,
                    sii.m_status == (int)XEtherCATError_Timeout && sii.m_wordsDone == 0u,
                    "帧 WKC=0 → Error_Timeout / 0 字");
        XEtherCATVirtualSlave_setStationAddress(slave, 1u);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_isOperational(master),
                    "SII WKC=0 后主站仍在 OP");

        /* f. 参数校验。 */
        XETHERCAT_CHECK(&pass, &fail,
                    !XEtherCATMaster_siiRead(master, 0, 40u, 0x0008u, 0u, 500u),
                    "wordCount=0 拒绝");
        XETHERCAT_CHECK(&pass, &fail,
                    !XEtherCATMaster_siiRead(master, 0, 41u, 0x0008u,
                                             (uint16_t)(XETHERCAT_SII_MAX_WORDS + 1u), 500u),
                    "wordCount 超过上限拒绝");
        XETHERCAT_CHECK(&pass, &fail,
                    !XEtherCATMaster_siiRead(master, -1, 42u, 0x0008u, 1u, 500u),
                    "slaveIndex=-1 拒绝");
        XETHERCAT_CHECK(&pass, &fail,
                    !XEtherCATMaster_siiRead(master, 1, 43u, 0x0008u, 1u, 500u),
                    "slaveIndex 越界（只有 1 台）拒绝");

        /* 订正 2：周期帧在途时直接拒绝（虚拟口应答 3ms < 周期超时 5ms）。 */
        XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 3u);
        t = 0u;
        while (t < 100u && !XEtherCATMaster_cycleInFlight(master)) {
            xethercatTestPumpMs(1);
            ++t;
        }
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_cycleInFlight(master),
                    "抓到周期帧在途");
        XETHERCAT_CHECK(&pass, &fail,
                    !XEtherCATMaster_siiRead(master, 0, 44u, 0x0008u, 1u, 500u),
                    "周期帧在途时 SII 受理被拒");
        XEtherCATPortVirtual_setDelayMs((XEtherCATPortVirtual*)vport, 0u);
        xethercatTestPumpMs(20);

        /* 5c. setSii：整体替换镜像；镜像外字地址读回 0（不越界）。 */
        {
            uint16_t custom[2];
            custom[0] = 0xDEADu;
            custom[1] = 0xBEEFu;
            XEtherCATVirtualSlave_setSii(slave, custom, 2u);
            XETHERCAT_CHECK(&pass, &fail,
                        xethercatTestSiiReadRetry(master, 0, 45u, 0x0000u, 2u, 500u, 40),
                        "setSii 后 SII 读受理");
            XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 45u, &sii, 1000),
                        "setSii 后 SII 读完成");
            XETHERCAT_CHECK(&pass, &fail,
                        sii.m_status == 0 && sii.m_words[0] == 0xDEADu &&
                        sii.m_words[1] == 0xBEEFu, "setSii 镜像内容逐字");
            XETHERCAT_CHECK(&pass, &fail,
                        xethercatTestSiiReadRetry(master, 0, 46u, 0x0100u, 2u, 500u, 40),
                        "镜像外字地址读受理");
            XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitSii(master, 46u, &sii, 1000),
                        "镜像外字地址读完成");
            XETHERCAT_CHECK(&pass, &fail,
                        sii.m_status == 0 && sii.m_words[0] == 0u && sii.m_words[1] == 0u,
                        "镜像外字地址读回 0（不越界）");
        }

        /* setSii 是整体替换镜像：后续「停止→再启动」要过启动期身份校验，
         * 这里把缺省身份写回 SII 固定区（邮箱区留 0，主站回落 ESI 值）。 */
        XEtherCATVirtualSlave_setIdentity(slave, 0x00000B95u, 0x00000008u,
                                          0x00000001u, 0x12345678u);
    }

    /* ---- 4. XEtherCATLink 契约（只依赖 XIoData 层） ---- */
#if XINDUSTRY_CHANNEL_ON
    (void)xethercatTestLinkContract(master, slave, &pass, &fail);
    /* ---- 4b. 通用 IO 模块父类 + ZS-DIO 子类（ESI 自动配置） ---- */
    (void)xethercatTestIoModule(&pass, &fail);
    (void)xethercatTestIoModuleBind(&pass, &fail);
    (void)xethercatTestIoModuleDc(&pass, &fail);
#endif

    /* ---- 5. SII 受理后停止 → 再启动（订正 7） ---- */
    XETHERCAT_CHECK(&pass, &fail,
                xethercatTestSiiReadRetry(master, 0, 77u, 0x0040u, 4u, 500u, 40),
                "SII 读受理（随后立即停止）");
    XEtherCATMaster_stop(master);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_state(master) == XEtherCATMasterState_Stopped,
                "主站停止后状态 Stopped");
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_start(master, 2u), "停止后再启动受理");
    XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitOperational(master, 3000),
                "再启动后 3 秒内进入 OP");
    if (!XEtherCATMaster_isOperational(master))
        XPrintf("       [diag] 再启动 state=%d error=%d text=%s\n",
                (int)XEtherCATMaster_state(master), (int)XEtherCATMaster_lastError(master),
                XEtherCATMaster_lastErrorText(master));
    {
        /* setSii 后邮箱固定区为 0：主站必须回落 ESI 值编程 SM0（订正 4 的回落路径）。 */
        XEtherCATSlaveInfo info5;
        memset(&info5, 0, sizeof(info5));
        XETHERCAT_CHECK(&pass, &fail,
                    XEtherCATMaster_slaveInfo(master, 0, &info5) &&
                    info5.m_siiMbxOut == 0u && info5.m_siiMbxOutLen == 0u,
                    "SII 邮箱区为 0 时 slaveInfo 按 0 记录");
        XETHERCAT_CHECK(&pass, &fail,
                    XEtherCAT_readU16(slave->m_sm[0]) == 0x1000u &&
                    XEtherCAT_readU16(slave->m_sm[0] + 2u) == 128u,
                    "SII 邮箱区为 0 → SM0 回落 ESI 值 0x1000/128");
    }
    c0 = XEtherCATMaster_cycleCount(master);
    xethercatTestPumpMs(40);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_cycleCount(master) > c0,
                "SII 中止后周期恢复增长");

    /* ---- 5b. 最终停止 ---- */
    XEtherCATMaster_stop(master);
    XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_state(master) == XEtherCATMasterState_Stopped,
                "最终停止后状态 Stopped");
    XClassDelete(master);
    XEtherCATVirtualSlave_delete(slave);
    XClassDelete(vport);

    /* ---- 6. 丢帧重试 / 周期连续失败 ---- */
    XPrintf("========== 5. 丢帧重试与错误收口 ==========\n");
    vport = XEtherCATPortVirtual_create();
    slave = XEtherCATVirtualSlave_create();
    if (vport && slave) {
        XEtherCATPortVirtual_setSlave((XEtherCATPortVirtual*)vport,
                                  XEtherCATVirtualSlave_exchange, slave);
        master = XEtherCATMaster_create(vport);
        xethercatTestZsDioSetup(&setup);
        (void)XEtherCATMaster_setSlaveSetups(master, &setup, 1);
        XEtherCATPortVirtual_setDropCount((XEtherCATPortVirtual*)vport, 2u);
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_start(master, 2u), "丢帧场景启动");
        XETHERCAT_CHECK(&pass, &fail, xethercatTestWaitOperational(master, 3000),
                    "丢 2 帧后重试仍进 OP");
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_stats(master)->m_retries >= 1u,
                    "重试计数前进");
        XEtherCATPortVirtual_setDropCount((XEtherCATPortVirtual*)vport, 10u);
        t = 0u;
        while (t < 500u && XEtherCATMaster_state(master) != XEtherCATMasterState_Error) {
            xethercatTestPumpMs(1);
            ++t;
        }
        XETHERCAT_CHECK(&pass, &fail, XEtherCATMaster_state(master) == XEtherCATMasterState_Error,
                    "周期连续丢帧进入 Error");
        XClassDelete(master);
    }
    if (slave) XEtherCATVirtualSlave_delete(slave);
    if (vport) XClassDelete(vport);

    /* ---- 10. 运行期健壮性：AL 状态监视 / 寄存器读写 / 错误计数器 /
     *         看门狗 / 掉线恢复（含自动恢复退避） ---- */
    (void)xethercatTestRobustMonitorRecover(&pass, &fail);
    (void)xethercatTestRobustRegsCounters(&pass, &fail);
    (void)xethercatTestRobustWatchdog(&pass, &fail);
    (void)xethercatTestRobustDiag(&pass, &fail);
    (void)xethercatTestRobustAutoBackoff(&pass, &fail);
    (void)xethercatTestRobustRecoverWatchdog(&pass, &fail);
    (void)xethercatTestRobustRecoverRefClock(&pass, &fail);
    (void)xethercatTestRobustRecoverSdoPending(&pass, &fail);
    (void)xethercatTestRobustRecoverSyncRetry(&pass, &fail);
    xethercatTestPumpMs(30);

    /* ---- 7. 多从站虚拟网段（3 台一线） ---- */
    xethercatTestPumpMs(20); /* 先跑完前序用例的延迟释放/定时器事件，再取堆基线 */
    memStatsOn = XMemory_statisticsEnabled();
    memset(&memBase, 0, sizeof(memBase));
    memset(&memNow, 0, sizeof(memNow));
    if (memStatsOn) memBase = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
    (void)xethercatTestMultiSlave(&pass, &fail);
    (void)xethercatTestMultiSlaveGuards(&pass, &fail);
    (void)xethercatTestIdentityMismatch(&pass, &fail);
    (void)xethercatTestSiiReadFailure(&pass, &fail);
    (void)xethercatTestAlErrorText(&pass, &fail);
    (void)xethercatTestSetupSelection(&pass, &fail);
    (void)xethercatTestTwoRoundTrace(&pass, &fail);
    (void)xethercatTestPdoVerify(&pass, &fail);
    (void)xethercatTestSiiMailboxProgram(&pass, &fail);
    (void)xethercatTestPdiEepromRelease(&pass, &fail);
    (void)xethercatTestPreRunWkcMismatch(&pass, &fail);
    (void)xethercatTestSdoSegmented(&pass, &fail);
    (void)xethercatTestSdoProtocolErrors(&pass, &fail);
    (void)xethercatTestSdoMailboxAsymmetric(&pass, &fail);
    /* ---- 9. 分布式时钟：传播延时 / 系统时间偏移 / SYNC 激活 ---- */
    (void)xethercatTestDcDelays(&pass, &fail);
    (void)xethercatTestDcNoCapable(&pass, &fail);
    (void)xethercatTestDcMiddleNoCapable(&pass, &fail);
    (void)xethercatTestDcSyncEsi(&pass, &fail);
    (void)xethercatTestDcSync1(&pass, &fail);
    (void)xethercatTestDcSyncOff(&pass, &fail);
    (void)xethercatTestDcSyncCount(&pass, &fail);
    (void)xethercatTestDcDisabled(&pass, &fail);
    (void)xethercatTestDcSync1BitGate(&pass, &fail);
    (void)xethercatTestDcBroadcastFail(&pass, &fail);
    (void)xethercatTestDcSlaveTimeout(&pass, &fail);
    (void)xethercatTestDcSyncFail(&pass, &fail);
    (void)xethercatTestDcWkcMismatch(&pass, &fail);
    (void)xethercatTestDcSync1ZeroCycle(&pass, &fail);
    (void)xethercatTestDcSyncTimeout(&pass, &fail);
    (void)xethercatTestDcBroadcastTimeout(&pass, &fail);
    (void)xethercatTestDcFail(&pass, &fail);
    /* ---- 10. 运行期分布式时钟：ARMW/FRMW、漂移补偿、DC 时间 API ---- */
    (void)xethercatTestDcArmwFrmw(&pass, &fail);
    (void)xethercatTestDcRuntime(&pass, &fail);
    (void)xethercatTestDcRuntimeNoCapable(&pass, &fail);
    (void)xethercatTestDcRuntimeRefOnly(&pass, &fail);
    (void)xethercatTestDcCycleFrameMismatch(&pass, &fail);
    xethercatTestPumpMs(20);
    if (memStatsOn) {
        memNow = XMemory_statistics(XMEMORY_TYPE_SYSTEM);
        XETHERCAT_CHECK(&pass, &fail, memNow.systemBytes == memBase.systemBytes,
                    "多从站用例对象全部释放后堆在用字节数回基线（不泄漏）");
        if (memNow.systemBytes != memBase.systemBytes)
            XPrintf("       基线=%llu 现在=%llu（差 %lld）\n",
                    (unsigned long long)memBase.systemBytes,
                    (unsigned long long)memNow.systemBytes,
                    (long long)memNow.systemBytes - (long long)memBase.systemBytes);
    } else {
        XPrintf("  [SKIP] 内存统计被构建裁剪（XMEMORY_STATISTICS_ON=0）\n");
    }

    /* ---- 11a. 从站协议栈骨架（ESC 抽象/对象字典/软件 ESC；纯栈对象，无堆分配） ---- */
    (void)xethercatTestSlaveStack(&pass, &fail);

    /* ---- 11b. 从站邮箱 / CoE SDO 服务器 / AL 状态机 ---- */
    (void)xethercatTestSlaveMailbox(&pass, &fail);

    /* ---- 11c. 从站过程数据 / SM 看门狗 / DC / SII 镜像 / EMCY（S12） ---- */
    (void)xethercatTestSlavePdoWatchdog(&pass, &fail);
    (void)xethercatTestSlaveDc(&pass, &fail);
    (void)xethercatTestSlaveSiiImage(&pass, &fail);
    (void)xethercatTestSlaveEmcy(&pass, &fail);
    (void)xethercatTestSlaveWdRegs(&pass, &fail);

    /* ---- 11d. SlaveDc/SlaveEeprom 引擎单元回归（0x0900/0x0500 语义单源） ---- */
    (void)xethercatTestSlaveEngines(&pass, &fail);

    /* ---- 21. S13 闭环：主站 × 产品从站栈（扫描/过程数据/SDO/SII/EMCY/看门狗/DC） ---- */
    (void)xethercatTestClosedLoop(&pass, &fail);

#if XINDUSTRY_CHANNEL_ON
    g_zsDioIo = NULL;
    XClassDeinit((XClass*)&zsIo);
#endif

    XPrintf("========== XEtherCAT 测试完成：通过 %d / 失败 %d ==========\n", pass, fail);
    return fail == 0;
}

void XEtherCATTest(XVariant* data)
{
    const bool ok = XEtherCATTest_runAll();
    (void)data;
    XPrintf("=== XEtherCATTest: %s ===\n", ok ? "PASS" : "FAIL");
}

#endif /* XINDUSTRY_ON && XINDUSTRY_ETHERCAT_ON */
