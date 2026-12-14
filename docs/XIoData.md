# XIoData（第 4 代 IO 抽象）契约与用法

> 版本：2026-12-11（第 4 代，全异步）
> 源码：`Src/Industry/XIoData/`（契约）、`Src/Industry/XModbus/XModbusLink.*`（Modbus 实现）
> 适用范围：任何"按块搬字节"的现场总线（Modbus RTU/TCP、CAN、EtherCAT、进程内假链路）

## 1. 为什么重构

旧 XIoData 的抽象是**照 Modbus 形状**做的：点分四种类型、原生值一律按 16 位整数解释、标度只有"分子/分母/偏移"、假链路重载的是同一套旧虚槽。结果是：

- 符号、位域、32 位浮点、字节序差异全散落在各设备自己的解码代码里；
- 质量判定有五套口径（点 `m_valid`、链路 `roleFresh`、设备陈旧定时器、HSF 各站再判一遍）；
- 离线演示与三处测试各写一个假链路，各自维护一套状态。

第 4 代把职责切成三层，每层只做一件事：

```
设备语义层（XVfdDevice / HSF 各站）
    只用 role 与块 id，不碰地址、不碰字节
        │  写/读请求（带请求号）        ▲ blockUpdated / writeFinished / readFinished
        ▼                              │
通道组 XIoDataGroup（唯一 XObject）
    点表 + 块表、解码、质量判定、延后发射
        │  XIoLinkEvent（唯一反向通道） ▲ 事件
        ▼                              │
链路 XIoLink（只搬字节）
    块 ⇄ 原生字节；在途请求；完成事件
        │
        ▼
协议实现（XModbusLink / XMemoryLink / 未来 EtherCAT、CAN）
```

**地址知识只存在于声明表**（品牌适配文件），链路负责解释 `m_native`，核心对它不透明。

## 2. 全异步契约（三条铁律）

1. **受理与完成分离**：`Read`/`Write` 立即返回"受不受理"。受理只代表链路接下了请求号，结果一律经事件回来。
2. **完成永远晚于受理**：链路可以在任何调用栈里发事件——**包括在自己的 `Write` 槽返回之前**（进程内假链路就是当场完成）。通道组先把事件放进暂存区，下一次事件循环才统一发射，所以对上层而言所有链路行为一致，不需要区分"同步链路/异步链路"。
3. **数据流入只有事件**：块数据到达 → 链路发 `BlockData` → 通道组解码进点 → 发一次 `blockUpdated`。查上次快照是纯内存读；要最新值就发异步 `read`。

链路必须兑现的义务：

- 每个受理的请求号**恰好落定一次**（`WriteDone` / `ReadDone`）；
- `BlockData` 的 `m_len` 必须等于块声明的字节数；
- `Cancel` 之后在途请求以 `XIoStatus_Canceled` 落定；
- `Stop` 之后所有在途请求落定（Canceled）；
- 槽函数内不得阻塞等待事件循环（不得自泵事件）。

### 2.1 完成语义：交付 ≠ 生效

`WriteDone` 只表示**这次写已经交付到链路**，不代表从站已经生效或已经执行：

| 链路 | `WriteDone(Ok)` 的含义 |
|---|---|
| Modbus RTU/TCP | 写帧已发出且收到正常应答 |
| CANopen SDO | 从站已确认（下载应答） |
| CANopen PDO / EtherCAT PDO | 输出镜像已更新，**下一个总线周期生效** |
| 进程内 `XMemoryLink` | 已记入写记录 / 已拷回缓冲 |

要做"写完立刻校验"的调用方，必须自己发一次显式读并等 `readFinished`；设备层
动作的"执行完成"（到位/达到给定）也要靠遥测确认，**不能拿 `WriteDone` 当到位判据**。

### 2.2 线程模型：单线程核心 + 可自持线程的链路

XIoData 核心（通道组、设备层）与框架一致运行在**单一事件循环线程**；链路**允许自持
采集线程或实时线程**（EtherCAT 周期任务、CAN 接收线程）：

- 链路在自己的线程里调用 `XIoLink_emitEvent` 是允许的：框架 queued 连接按接收者线程
  判定并投递（`XSignalSlot.c` 的 `XObject_thread(conn->receiver)`），组的 flush 因此总在
  组线程发射；
- 事件里的借用指针（`m_data`）跨线程投递时必须由链路保证其生命周期覆盖到接收完成
  （最简单：链路在投递前拷贝，或使用链路自己的双缓冲）；
- **XIoData 不承诺硬实时**：组的对外信号晚于一次事件循环，适合监控/配置/普通控制。
  需要确定性周期的闭环（电流环/位置环级）应在链路/设备层线程内闭环，组只作为监控面；
- 新增链路若跨线程，必须补"跨线程投递 + 析构时无在途事件"的用例（当前只有单线程用例）。

## 3. 五个核心对象

### 3.1 XIoLink（链路）

9 个虚槽，签名 typedef 只在 `XIoLink.h` 写一次（虚表槽只是函数地址，编译器不查签名，写错只在运行时崩）：

| 槽 | 语义 |
|---|---|
| `Bind(blockId, native, byteLen)` | 登记一块的原生地址（装配期，不传输） |
| `Unbind(blockId)` | 摘除一块，在途照常落定 |
| `Start()` | 开始服务（订阅底层、按调度采集）；幂等 |
| `Stop()` | 停止服务；在途全部 Canceled |
| `Read(reqId, blockId)` | 显式读一次，与周期采集无关 |
| `Write(reqId, XIoWriteData*)` | 写一段（单位写或整段写） |
| `Cancel(reqId)` | 取消在途；已完成/未知无动作 |
| `SetSchedule(blockId, periodMs, enabled)` | 周期采集开关；`periodMs==0` 等价停采 |
| `BlockPeriod(blockId)` | **实际**刷新周期（总线轮转后的真值），供通道组算陈旧 |

`Write` 的完成语义见 §2.1（RTU=应答、SDO=确认、PDO=下周期生效）。

链路实现者只包含 `XIoLink.h` 与 `XIoLink_Protected.h`（后者提供 `XIoLink_emitEvent`），**不包含 `XIoDataGroup.h`**。

### 3.2 XIoDataGroup（通道组）

设备层唯一面对的对象，也是全组唯一的 `XObject`。四件事：

1. 持有点表（role 作下标）与块表（块 id 作下标）；
2. 挂一条链路（**借用**），把链路事件变成点值与对外信号；
3. **统一判质量**：`陈旧门限 = max(块声明基线, 实际刷新周期 × 3, 200ms)`；链路报不可达即 `Offline`；
4. 把上层的写/读变成带请求号的异步请求。

常用 API：

```c
/* 生命周期 */
XIoDataGroup* group = XIoDataGroup_create();
XIoDataGroup_setLink(group, link);        /* 登记事件接收者 */
XIoAssembly_mount(group, link, table);       /* 挂链路 → 逐块 bind → 逐点 add → 按 period 设调度 */
XIoDataGroup_start(group);                /* 启动链路 + 陈旧巡检定时器 */
...
XIoDataGroup_stop(group);                 /* 停链路、在途 Canceled、有数据的块转 Offline */

/* 纯内存读（立即返回上次快照） */
const XVariant* v = XIoDataGroup_value_const(group, role);
bool ok = XIoDataGroup_valueDouble(group, role, &d);   /* role → 值一步（另有 Bool/Int32） */
XIoQuality q = XIoDataGroup_quality(group, role);
bool fresh = XIoDataGroup_isGood(group, role);

/* 已拿到点指针时（不打 role 绕组）： */
const XIoPoint* pt = XIoDataGroup_pointAt(group, role);
if (XIoPoint_valueIsNumeric(pt))            /* 有值 ∧ 数值类型 */
    d = XVariant_toDouble(XIoPoint_value_const(pt));
/* [为什么不用 XVariant_to* 直接判] 它把字符串按十进制解析、对 NULL 返回 0，
 * 没有失败信号；valueIsNumeric 才是"工程值可做数值运算"的闸。 */

/* 请求（返回请求号；0 = 当场拒绝，之后不会有任何事件） */
uint32_t wr = XIoDataGroup_writeDouble(group, role, 25.0);
uint32_t rd = XIoDataGroup_read(group, blockId);
bool canceled = XIoDataGroup_cancel(group, wr);

/* 调度与陈旧基线 */
XIoDataGroup_setSchedule(group, blockId, 200, true);
XIoDataGroup_setStaleMs(group, blockId, 3000);

/* 遍历一块上的点（诊断用）：role = firstPointOfBlock；后续用 XIoPoint_nextInBlock */
uint16_t first = XIoDataGroup_firstPointOfBlock(group, blockId);
```

对外 4 个信号（**永远晚于发请求的调用返回**）：

- `blockUpdated(blockId)` —— 块数据已解码进点；
- `qualityChanged(blockId, quality)` —— 质量翻转（Good↔Stale↔Offline）；
- `writeFinished(reqId, status, nativeError)`；
- `readFinished(reqId, status)` —— 成功时 `BlockData`/`blockUpdated` 必先于它。

### 3.3 XIoCodec / XIoDataDesc（解码）

数据描述把"块里一段字节 → 工程值"收成静态声明，解码只在 `XIoCodec` 一处实现。

- **格式**：`Bit`（1 位）、`U8/S8/U16/S16/U32/S32/F32/F64`、`Bits`（位域：宿主整数内 `bitOffset` 起 `bitLength` 位）。
- **字节序**（以 4 字节值 ABCD 为基准）：2 字节只分高字节在前（ABCD/CDAB）与低字节在前（BADC/DCBA）；4 字节 ABCD=大端、CDAB=低字在前字内大端、BADC=高字在前字内小端、DCBA=小端；8 字节只允许 ABCD/DCBA。
- **标度**：`FactorOffset`（工程值 = 原生 × factor + offset，double）；`NumDen`（工程值 = 原生 × num ÷ den，整数、向零取整）；`None` 不换算。
- **位编号一律 LSB 在前**：第 n 位 = `(宿主值 >> n) & 1`。Bit 的 `bitOffset`、Bits 位域、单位写的 bit0 同一口径。
- **紧凑布局（2026-12-11）**：`XIoDataDesc` 用位域（format/order/scaleKind/bitOffset/bitLength）
  + union（标度参数对）压到 **24 字节**（x64；原 32 字节；ARM 4 字节对齐时 20），
  由 `XIoTypes.h` 的负数组断言在编译期锁住。FactorOffset 与 NumDen **共享一对 double**：
  FactorOffset = `{factor, offset}`，NumDen = `{num, den}`（**NumDen 不再带偏移**，
  需要偏移用 FactorOffset；`XIO_DESC_NUMDEN` 第 4 参必须为 0）。
  收益：每个点同时省在一份声明表（`XIoPointSpec`）和一份运行实例（`XIoPoint`）上。
- **组级脏标记位图**：`m_dirtyData`/`m_dirtyQuality` 各 `XIO_DIRTY_WORDS` 个字
  （128 块 ⇒ 每张 16 字节），替代原来每块 1 字节的两标记数组（省 96 字节/组）。

声明表里一律用宏，不手写字段：

```c
XIO_DESC(XIoFormat_U16)                        /* 无标度、ABCD */
XIO_DESC_ORDER(XIoFormat_F32, XIoByteOrder_CDAB)  /* 指定字节序 */
XIO_DESC_FACTOR(XIoFormat_U16, 0.1, 0.0)        /* 工程值 = 原生 × 0.1 */
XIO_DESC_FACTOR_ORDER(XIoFormat_U32, XIoByteOrder_CDAB, 0.01, 0.0) /* 字序 + 标度 */
XIO_DESC_NUMDEN(XIoFormat_S16, 1, 100, 0)       /* 工程值 = 原生 ÷ 100（整数） */
XIO_BIT(3)                                      /* 宿主字节第 3 位 → bool */
XIO_BITS(4, 4)                                  /* 宿主整数 bit4 起 4 位 → 无符号 */
```

### 3.4 XIoBlock / XIoPoint（运行期实例）

- 块：`m_quality`、`m_lastOkMs`、`m_okCount`/`m_failCount`、`m_raw`（最近原始副本，位域读改写用）、`m_periodMs`（链路回报的实际周期）。
- 点：`m_value`（**内嵌** `XVariant`，原地改值不分配）、`m_timestampMs`、`m_hasValue`、`m_nextInBlock`（组内同块点链，见下）。
- **点值取法（2026-12-12 收口）**：点层只有 `XIoPoint_value_const` + `XIoPoint_valueIsNumeric`
  两个取值入口；按类型转换交给 `XVariant_to*`（点层曾有的 `XIoPoint_valueBool/Int32/...`
  五个薄封装已删——它们不提供转换失败信号，只是"有值 ∧ 数值"判定 + 转调，容易与
  `XVariant_to*` 语义混淆）。组层保留 `valueBool/valueInt32/valueDouble` 三个
  role→值一步入口（设备层主用法；无人调用的 `valueUInt32/valueInt64` 已删）。
- **组内按块点链（2026-12-11 热路径优化）**：`XIoDataGroup` 为每块维护一条点链
  （`m_blockFirstPoint[blockId]` + 点的 `m_nextInBlock`），块数据到达时只走本块链，
  解码成本 = O(块内点数)，与 `XIO_POINT_CAP` 无关。链由 `addPoint`/`removePoint`/
  `removeBlock` 维护；设备层可经 `XIoDataGroup_firstPointOfBlock` +
  `XIoPoint_nextInBlock` 只读遍历。
- 两者都是纯数据容器，值/质量只由通道组经 `XIoDataGroup_Protected.h` 写入；上层一律走 `XIoBlock_*` / `XIoPoint_*` / `XIoDataGroup_*` API。

### 3.5 XIoTable + XIoAssembly_mount（声明表与装配）

```c
typedef struct XIoBlockSpec {
    uint16_t m_id;          /* 表内唯一、从 0 起连续、< XIO_BLOCK_CAP */
    const char* m_name;
    uint16_t m_byteLen;     /* 块数据窗口字节数（>0） */
    uint32_t m_periodMs;    /* 期望刷新周期；0 = 只按需读写、不轮询 */
    uint32_t m_staleMs;     /* 陈旧基线；0 = 只按周期算 */
    const void* m_native;   /* 协议私有地址，链路解释，核心不读 */
} XIoBlockSpec;

typedef struct XIoPointSpec {
    uint16_t m_role;        /* 语义槽号，表内唯一、< XIO_POINT_CAP */
    uint16_t m_blockId;     /* 所在块 */
    uint32_t m_offset;      /* 块内字节偏移 */
    XIoAccess m_access;     /* Read / Write / ReadWrite */
    XIoDataDesc m_desc;
    const char* m_tag;
} XIoPointSpec;
```

`XIoTable_valid` 在装配前校验自洽（块 id 唯一、字节数>0、原生地址非 NULL；role 唯一、块存在、描述合法、偏移+字节数不越界、有读写方向）。

`XIoAssembly_mount(group, link, table)` 顺序：挂链路 → 每块 `addBlock` 并向链路 `Bind` → 每点 `addPoint` → 按 `m_periodMs` 设调度。启动由调用方决定。
`XIoAssembly_mountPoint` 用于低频参数点的惰性装配：块一并登记但**不设调度**（只按需读写），已存在的块保持原调度。
`XIoAssembly_unmount` 停采、摘全部点与块、解绑链路。

## 4. 声明表怎么写（以 M512 变频器为例）

块：寄存器区 `byteLen = 寄存器数 × 2`，`native` 指向品牌自己定义的地址结构；只写块（命令字/密码/参数初始化）周期一律 0：

```c
static const XIoBlockSpec s_m512Blocks[] = {
    /* id                      name        byteLen  period        stale         native */
    { M512_BLK_CMD_TELE,       "cmd+tele", 18,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[0] },
    { M512_BLK_STATE,          "state",     2,      M512_POLL_MS, M512_STALE_MS, &s_m512BlockAddr[5] },
    { M512_BLK_CMDW,           "cmdw",     10,      0,            0,             &s_m512BlockAddr[10] },
    { M512_BLK_PG_P0X01,       "P0.01~04",  8,      M512_POLL_MS, M512_STALE_MS, &s_m512ParamGroupAddr[0] },
    { M512_BLK_PG_P0X08,       "P0.08~15", 16,      0,            0,             &s_m512ParamGroupAddr[1] },
};
```

点：`offset = 寄存器序 × 2`；同一寄存器可以有**两个语义视图**（命令源 P0.02 既是 `XVfdRole_CommandSource` 又是 `paramId 1`），块按地址划分、点按语义声明，互不冲突；参数点统一 `role = XVFD_PARAM_ROLE_BASE + paramId`、值 = 原始码（无标度）：

```c
static const XIoPointSpec s_m512Points[] = {
    { XVfdRole_FreqSet,     M512_BLK_CMD_TELE,  0, XIoAccess_ReadWrite, M512_DESC_S16(100), "FREQ%"   },
    { XVfdRole_StatusWord,  M512_BLK_STATE,     0, XIoAccess_Read,      M512_DESC_U16(1),   "STATE"   },
    { XVfdRole_CommandWord, M512_BLK_CMDW,      0, XIoAccess_Write,     M512_DESC_RAW_U16,  "CMD"     },
    { XVfdRole_CommandSource, M512_BLK_PG_P0X01, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "CMDSRC"  },
    { XVFD_PARAM_ROLE_BASE + 1, M512_BLK_PG_P0X01, 2, XIoAccess_ReadWrite, M512_DESC_RAW_U16, "P0.02" },
};
```

## 5. 装配与释放（所有权约定）

**组托管点与块**（`addBlock`/`addPoint` 创建，摘除/析构时释放）；**链路是借用**（调用方创建并保证生命周期覆盖组）。

```c
XModbusLink* link = XModbusLink_create(hub, deviceId, unitId);
XIoDataGroup* group = XIoDataGroup_create();
XVfdDevice* dev = XVfdM512_create();

XVfdDevice_mount(dev, group, (XIoLink*)link, XVfdM512_ioTable());  /* 内部 setLink + mount */
XIoDataGroup_start(group);
...
XIoDataGroup_stop(group);
XVfdDevice_detach(dev);              /* 退订组信号、停设备定时器 */
XIoAssembly_unmount(group);          /* 摘点/块（或由设备 detach 完成） */
XIoDataGroup_setLink(group, NULL);/* 先解绑，再删链路 */
XClassDelete((XClass*)link);
XClassDelete((XClass*)group);
XClassDelete((XClass*)dev);
```

`XModbusLink` 的构造参数是 `(Hub, 设备号, 站号)`：同一条总线上的多台从站各建一条链路、共享同一个 Hub。虚拟地址由链路在 Hub 的统一空间里分配，调用方不再手工编排；需要查询时用 `XModbusLink_queryBlock`。

**一条链路 = 一台设备在总线上的接入点**：CAN/CANopen 一条总线挂多个节点时，每节点各建一条
链路，共享的总线驱动对象（Hub 的等价物）由装配层创建并借给这些链路——与 `XModbusLink` 借
`XModbusHub` 同构。**不要做成"一条总线一个链路"**，否则多设备的点表、质量、在途请求会纠缠在一起。

## 6. 周期、轮转与陈旧

- 块的 `m_periodMs` 是**期望**周期；实际周期 = Hub 每拍间隔 × 本设备读组数（**总线轮转一圈**），由 `BlockPeriod` 如实回报。
- 通道组的陈旧门限取 `max(声明基线, 实际周期 × 3, 200ms)`：**必须按轮转周期算，不能按"发布周期 × N"**（2026-11-10 现场"变频器 --- 与真值循环闪"事故：按发布周期算的阈值盖不住一圈）。
- 采集周期改长时，设备层要同步抬高基线（HSF 的 `XVfdDevice_setStaleMs` / `HsfServerIoVfd_applyStaleMs`；两处都要改：设备层 + 站级质量判定）。
- `periodMs == 0` 或 `enabled == false` = 停采：Hub 映射段切 WriteOnly、不轮询，只保留按需读写。**停采块不因总线合并粒度被伪装成有数据**（数据到达时链路按 `m_scheduled/onDemand` 过滤）。
- 显式读（`XIoDataGroup_read`）在组轮转很长的设备上会等一整圈；实现层应让"按需读优先"（`XModbusHub` 的 `refreshRequested` 插队），否则设备层动作前置校验/参数读会等到轮转才看到值。

### 6.1 周期粒度与多总线

- `periodMs` 是**毫秒**（`uint32`）。约定 `periodMs <= 1` = "链路能提供的最快周期"；
- EtherCAT 这类**周期全量刷新**的总线：链路按自己的总线周期（1ms/2ms…）刷新全部块，
  忽略块间 `periodMs` 差异；`BlockPeriod` 如实回报周期时间（ms 取整）；
- 若将来需要亚毫秒周期（250µs 级），再给声明表加 `m_periodUs` 扩展字段，**不改
  `SetSchedule` 签名**（避免所有既有链路被动改接口）；
- `XIO_POINT_CAP`（256）/`XIO_BLOCK_CAP`（128）是 `#ifndef` 可覆盖的编译期常量：接大点数
  IO 模块（EtherCAT 从站几百点）时按目标调大，代价是每组的点/块表内存 × 组数。

## 7. 实现一条新链路（检查清单）

1. 继承 `XIoLink`，把本类结构作为第一成员；
2. `class_init` 里用 **`EXIoLink_*` 基类槽枚举** 登记：`XVTABLE_OVERLOAD_DEFAULT(EXIoLink_Bind, VXxxxLink_Bind)`（用本类新增枚举会写进无人分派的死区，槽静默落空）；
3. 槽签名一律用 `XIoLink.h` 的 `XIoLink*Fn` typedef；
4. `Bind` 解析 `m_native` → 分配/登记；`Unbind` 摘登记并把该块在途落定；
5. `Read`/`Write` 受理即返回（**先登记在途，再交底层**，见坑 2）；未受理返回 false 且之后不发任何事件；
6. `Cancel`/`Stop` 把在途以 `Canceled` 落定；`Stop` 不要求可重入；
7. 发事件只用 `XIoLink_emitEvent`（`XIoLink_Protected.h`）；
8. `BlockPeriod` 回报**实际**周期（轮转一圈），不是声明周期。

`XMemoryLink` 是参考实现：往里 `XMemoryLink_pushBlock(link, blockId, data, len)` 等于"设备上报了一帧"；写记录用 `XMemoryLink_writeAt` 读取；`setWriteDelayMs` 可模拟慢链路。演示与测试共用它，不再各写一套假链路。

## 8. 已知坑（全是实锅）

1. **多链路共享一帧信号：`XVarList_arg` 游标复位**（2026-12-08）
   同一 Hub 的多条链路都直连 `valueChanged` 时，第一个槽读完参数后游标已到尾，第二个槽读到越界垃圾 ⇒ 该链路永远收不到 `BlockData`（现场：多站共 Hub 时第二站整体无数据、动作全部监督超时）。**解包前必须 `XVarList_start(args)`**。

2. **同步完成先于在途登记**（2026-12-10/11）
   注入式虚拟客户端在 `sendReadRequest`/`writeValues` 的**调用栈内**同步应答 ⇒ `writeFinished` 早于 `xmodbusInFlightAdd` ⇒ 查无在途被丢弃 ⇒ 请求永不落定 ⇒ 设备层 `m_busy` 永挂（首个 P0.02 切源写把整台变频器锁死，S 段 17 红）。**先登记在途，再交底层；底层拒绝时撤销登记**。

3. **Hub 定时器反复 kill/restart**（2026-12-06）
   `XModbusHub_setPollInterval` 在已轮询时会 kill+restart 定时器（相位清零）。`SetSchedule` 每块调用一次重算，无条件重设会让设备永远等不到下一拍（"轮询停滞 成功=0 失败=0"）。**节拍值与当前相同就不重设**；全部停采时目标值 0 也要下发。

4. **陈旧阈值按轮转算**（2026-11-10）
   见 §6。设备层按"发布周期×5"算会每隔两拍把快照判陈旧、掩码清零 ⇒ 界面闪 `--`。

5. **停采块与总线合并粒度**
   Hub 会把同区同从站远端连续的段合并成一帧读回；停采段恰好与启用段连续时会被"顺便读回"。链路必须按 `m_scheduled/onDemand` 过滤，不能把合并读伪装成该块采集（否则停采点初态就有值、停采后点值跟总线走）。

6. **显式读要按需优先**（2026-12-11）
   M512 29 个读组 × 50ms ≈ 1.45s 一圈；状态字块在第 10 组，被动等轮转时 5 秒窗口实测偶发等不到（S1 搅拌泵运行位/方向断言假红）。Hub 组扫描前应先服务覆盖 `refreshRequested` 块的组（静默/退避/物理恢复期闸照旧保留）。

7. **先解绑再删链路**
   `XIoDataGroup_setLink(group, NULL)` 注销事件接收者后再 `XClassDelete(link)`；组析构前若链路悬垂，链路事件会打到已释放的组。

8. **class_init 槽枚举用基类区**
   见 §7.2。用错枚举不报编译错，只表现为"所有槽静默落空"。

## 9. 回归锁

| 命令 | 覆盖 |
|---|---|
| `XinYueC_Static.exe --test hsf-regression` | 1138 条检查：§M 读组活性（超时收口/异常不牵连/静默闸逃逸）、§N 现场口径（阀位序/流量计/浊度/水温/节拍运行期生效）、§S 自动模式全链（序列/告警/锁存/保护）、K1 块点链覆盖（无孤立点/断链）、表头排序等框架级锁 |
| `--test xvfd-m512` | 声明表装配、双站隔离、参数读写、命令源 fail-closed、全异步时序 |
| `--test xvfd-bus485` / `xvfd-atv61` | 真实链路组合与品牌命令模型 |
| `--test xvfd-hub-limits` | 从站级约束（单帧上限/组边界/只许单写/分级节拍） |
| `--test xiodata` | 第 4 代核心回归（进程内 `XMemoryLink` 自跑：编解码向量/异步落定/质量/声明表装配） |
| `--test xmodbus-coverage` | Modbus 服务端 FC 全量覆盖 |

**改 Hub / 链路 / 组 / 排序视图路径后必须跑 hsf-regression**（AGENTS 2026-11-22 实抓：常规门禁不含该套件，改动了也不报警）。

## 10. 相关文档

- `Src/Industry/XIoData/*.h` 文件头注释（契约原文，比本文更细）
- `AGENTS.md`：Hub 读组活性三条契约、陈旧阈值口径、同步完成与游标复位等实锅记录
- `Test/XProtocolTest/hsf_regression_test.c` §M/§N/§S：口径的可执行版本
- 旧代（第 3 代「通道」抽象）设计快照：`docs/XChannel_通道层设计_20261102.md`
  —— **历史文档，勿当作现行契约**；第 4 代以本文与头文件注释为准
- 编译开关沿用历史宏名 `XINDUSTRY_CHANNEL_ON`（见 `Src/Industry/XIndustry_config.h`：
  "数据接口子模块开关"；宏名不随模块改名而变，避免全树配置面改动）
