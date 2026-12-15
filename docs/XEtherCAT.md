# XEtherCAT（主站 + 从站栈 + 适配层）契约与用法

> 版本：2026-12-14（S0~S13 批次收口，含 S13 闭环抓出的四个真缺陷根修）
> 源码：`Src/Industry/XEtherCAT/`（协议核心平铺；适配层在其下 Adapter/；
>       子模块裁剪开关见 XEtherCATConfig.h）
> 回归：`Test/XIndustryTest/xethercat_test.c`，跑法 `bin/XinYueC_Static --test xethercat`
> 门禁：layering（协议核心零 XIo*/平台头）+ 全量重编 + `--test xethercat` 全绿 +
>       EtherCAT 相关编译告警为 0

## 1. 目录与分层

```
XEtherCAT/                 协议核心（不许 include 任何 XIo*/平台头）
  XEtherCATFrame.*           帧编解码/数据报解析
  XEtherCATPort*.*           端口抽象（真实网卡 + 进程内虚拟口）
  XEtherCATVirtualNetwork.*  多台虚拟从站组成的线式网段（回归夹具）
  XEtherCATMaster.*          主站（XObject：扫描/两轮配置/周期/DC/SDO/SII/恢复）
  XEtherCATEsi.*             ESI XML 解析与自动配置
  XEtherCATSii.*             主站侧 SII 纯解析
  XEtherCATDiag.*            错误文本/错误计数器解码
  XEtherCATVirtualSlave.*    主站回归的测试从站模型（不是产品从站栈）
  XEtherCATSlave*.*          产品从站栈（可在单片机运行）：
    XEtherCATSlaveEsc         ESC 寄存器/DPRAM 访问抽象（ops 注入）
    XEtherCATSlaveSoftwareEsc 软件 ESC 后端（PC 测试/仿真：寄存器+DPRAM+帧处理）
    XEtherCATSlaveOd          对象字典（SOES 口径中止码）
    XEtherCATSlaveCoe         邮箱/CoE SDO 服务器（expedited+分段）
    XEtherCATSlaveAl          AL 状态机
    XEtherCATSlaveEmcy        EMCY 队列与 SM1 发送
    XEtherCATSlaveSii         SII/EEPROM 镜像生成器
    XEtherCATSlaveDc          DC 寄存器引擎（0x0900~0x09FF 语义单源；
                              软件 ESC 与虚拟从站共同委托）
    XEtherCATSlaveEeprom      EEPROM/SII 寄存器引擎（0x0500~0x050F 语义单源）
    XEtherCATSlaveObject      XObject 包装（定时器 run + 信号；桌面集成用）
  Adapter/                   适配层（依赖 XIoTable；layering 对本子目录豁免
                             XIo* 检查、平台头仍禁）
    XEtherCATLink.*            XIoLink 的 EtherCAT 后端
    XEtherCATIoModule.*        通用 IO 模块基类（读厂家 ESI 自动生成 setup 与 XIoTable）
    XEtherCATZsDioIo.*         厂家子类（内置 ESI 文本）
  XEtherCATConfig.h          子模块裁剪开关（MASTER/ESI/DIAG/VIRTUAL/SLAVE/
                             SLAVE_OBJECT；#ifndef 缺省派生自 XINDUSTRY_ETHERCAT_ON）
  XEtherCATSlave_config.h    从站栈容量宏（寄存器区/DPRAM/SII 字数/队列深度）
```

**从站栈裸机纪律**：`XEtherCATSlave.h` 一族是普通 C 结构体（值语义、栈上可用），
只依赖 `<stdint.h>/<stdbool.h>/<stddef.h>` 与容量配置头；不分配堆内存
（除 EMCY 队列一小块；释放走框架类析构 `XClassDeinit(&s.m_emcy.m_queue)`，
**不自写 `_deinit`**——仓库约定）、不阻塞、不建线程。桌面/服务器集成用
`XEtherCATSlaveObject`（XObject 包装，定时器驱动 run + 信号）。

## 2. S13 闭环（主站 × 产品从站栈）

回归第 21 节把 `XEtherCATSlave`（内置软件 ESC）挂进 `XEtherCATVirtualNetwork`
当节点（`node fn = XEtherCATSlaveSoftwareEsc_exchange`），主站对它跑全链路：

- **21a 基础**：扫描（OD→SII 镜像→主站 SII 引擎的身份链路）/两轮配置
  （PDO 核对读产品 OD 的 0x1C00/0x1C12/0x1C13/映射表）/过程数据（输出→SM2→
  OD 映射+输出回调；输入→SM3→主站镜像；WKC=3）/SDO 读-写-回读/SII 读身份
  8 字/AL 状态轮转。
- **21b EMCY**：从站 raise → SM1 → 主站邮箱事务收下（`lastEmcy` + 信号 +
  统计）；EMCY 在途时 SDO 不被判邮箱失败；单帧通道分批带走多条。
- **21c 看门狗**：主站配 0x0420+SM2 触发位 → 停发过程数据 → 从站超时
  OP→SAFEOP|ERR + 0x001B + 输出安全值（含全零回调）→ 主站重启恢复。
- **21d DC**：主站 DC（ESI AssignActivate 0x300）+ 从站同源假时钟 → 偏移
  收敛 0、0x0910 稳态读 = M、SYNC0 计数前进、0x0981 = 同步单元|SYNC0。
- **21e XObject**：定时器 run 推进 AL/CoE/EMCY、stateChanged/emergencyRaised
  信号、stopRun、create（堆）/init（栈）两形态，释放走 XClassDelete/XClassDeinit。

## 3. S13 闭环抓出的四个真缺陷（都已根修）

1. **主站 SDO 轮询重试读陈旧快照**（真机级）：每个邮箱请求只发**一帧**
   SM1 状态读；超时重试路径直接复用 `m_cfgData[0]` 旧值 ⇒ 异步应答的从站
   （真机、两段式从站栈：exchange 置 pending、协议层稍后产应答）永远等不到
   「满」位 ⇒ SDO 必超时。VirtualSlave 的应答全同步，主站回归从未暴露。
   修法：POLL 相的定时器重发状态轮询帧（`xethercatMasterSdoSendPoll`），
   完成回调带新状态回到 POLL 分支（`xethercat_test.c` 21a 在两段式从站上
   复现了 91 次陈旧轮询后超时）。
2. **从站看门狗超时 OP 不降级**：OP 态下 SM 看门狗过期原来只打错误位
   （留在 OP）；ETG/SOES 口径是 **OP→SAFEOP|ERR**。修法照
   `xethercatSlaveAlFailTo` 语义降级，并同步 `m_al.m_status` 镜像（否则
   落盘的还是 OP|ERR）。11c-a6/a7 两条锁旧缺陷行为的用例随订正改口径。
3. **从站 SM1 满时覆写未读走帧**：邮箱请求的处理原来无条件把应答写进
   SM1——上一帧（如 EMCY）还没被主站读走就被覆掉。真实 ESC 的 PDI 写不进
   满邮箱。修法：SM1 满时扣住请求不消费（留在 pending），下一拍再处理。
4. **主站没有 EMCY 通道**：邮箱是单帧通道，主站只在邮箱事务里读 SM1；
   EMCY（CoE 服务 0x01）原来会被当「非 SDO 应答」判邮箱失败。修法：SDO 读
   回里识别 EMCY → 记入 `m_lastEmcy`（`XEtherCATEmcyInfo`）+ 发
   `emcyReceived_signal` + `stats.m_emcyReceived` 计数 → 回 POLL 继续等
   真正的应答（轮询预算重置）。API：`XEtherCATMaster_lastEmcy` /
   `XEtherCATMaster_emcyReceived_signal`。

## 4. S13 XObject 包装（XEtherCATSlaveObject）

- `XEtherCATSlaveObject_init/create`（栈/堆两形态；释放走框架类析构：
  堆 `XClassDelete`、栈 `XClassDeinit`，**不自写 _deinit/_delete**）；内嵌
  `XEtherCATSlave`，`XEtherCATSlaveObject_slave()` 拿普通结构体出口。
- `startRun(runMs)`/`stopRun`：定时器到期只是调 `XEtherCATSlave_run`——
  **同一 run 入口**，与手工推进可混用；已在跑时 startRun 拒绝（不静默换周期）。
- 信号：`stateChanged`（AL 状态切换）、`emergencyRaised`（EMCY 受理，核心
  新增 `XEtherCATSlave_setEmcyHook` 回调）、`syncPulse(syncIndex, count)`。
  过程数据输出保持 `setOutputHook` 转发（每周期一帧的数据不适合无参信号）。
- 注意：包装在 init 里接管 AL/EMCY/SYNC 三类钩子做信号桥；需要原始回调的
  场合（如 11b/11c 的 AL 钩子用例）直接走 `XEtherCATSlaveObject_slave()`。

## 5. 从站栈快查（真机/仿真共用口径）

- **PREOP 迁移校验**：SM0/SM1 激活 + 长度 ≥ 下限 + 窗口合法 + EEPROM 0x0500
  bit0=1（PDI 持有 EEPROM；主站启动序列在请求 PREOP 前写）。
- **SAFEOP→OP 门槛**：见过至少一帧过程数据（软件 ESC 的 exchange 自动维护，
  外部后端调 `XEtherCATSlave_notifyProcessData`）。
- **DC**：时间源可注入（`setTimeFn`；缺省软件 ESC 内部计数）。0x0900 写锁存
  → 0x0918 原始计数；0x0920 偏移 → 0x0910 稳态读 = 本地+偏移；SYNC0/1 惰性
  计数（激活位 + 周期非 0 + 时间过起始；SYNC1 周期 0 跟随 SYNC0）。
- **SII**：init 由身份四元组（OD 0x1018）生成 128 字缺省镜像写进软件 ESC
  （主站 SII 引擎直接可读）；`XEtherCATSlaveSii_buildImage` 可再生成。
- **EMCY**：`raiseEmergency` 进容量 8 队列（队满丢最旧计数）；run 在 SM1
  空闲且 AL≥PREOP 时发出；SM1 放不下最长帧时扣住不发。
- **邮箱长度口径**：请求/应答缓冲固定 128（SM 窗口配得更大也按 128 夹取，
  主站同口径）。

## 6. 测试写法备忘（闭环用例的确定性时序）

- 主站整个邮箱事务链（写 SM0→轮询→读应答）在**一个事件切片内同步跑完**；
  两段式从站栈的应答要等下一拍 `run`。要覆盖「EMCY 挡路」的互操作路径，
  必须**先 pump 到 `emcySent` 前进**（EMCY 已进 SM1）再发 SDO。
- 从站栈 run 的处理顺序：AL 控制值 → SM0 邮箱请求 → 输出映射/看门狗 →
  SYNC → EMCY。邮箱请求先于 EMCY 发送 ⇒ run 顺序依赖对时序敏感的断言。
- 闭环夹具的等待必须走「pump + 从站栈 run」的自定义泵
  （`xethercatTestLoopPump`），通用等待助手只泵主站事件。
- `XEtherCATVirtualNetwork` 是普通结构体：释放用
  `XEtherCATVirtualNetwork_delete`，`XClassDelete` 会崩（无虚表）。
