# XDeviceEth：L2 帧口统一与收包异步化

> 战役时间：2026-12-15（单日完成统一 + 异步化 + lwip 后端真跑验证）。
> 本文档是该战役的**唯一事实源**：分层契约、异步收包机制、根修清单、
> 配方速查。`AGENTS.md` 的网络条目是本档的索引与铁律摘录。

## 1. 分层与文件

```
业务/协议（Src/Industry/XEtherCAT、lwip netif、未来消费方）
  -> XDeviceEth（Src/XCore/XDevice/XDeviceEth.h/.c：平台无关门面）
     -> Drive/windows/Device/Eth/XDeviceEth_win32.c   （Npcap；m_kind 忽略）
                                        /NpcapSession.{c,h}（wpcap 动态加载会话层）
     -> Drive/Posix/Device/Eth/XDeviceEth_posix.c     （AF_PACKET + TAP 双形态）
     -> Drive/Unsupported/Device/XDeviceEth_unsupported.c（安全桩）
```

- 原 `XDeviceEtherCAT` 泛化为 `XDeviceEth`（类别名 `"eth"`）；头守卫
  `XDEVICE_ETH_H`。EtherCAT / lwip netif / 未来 L2 消费方共用同一门面。
- 门面 API：`open/close/send/receive/getMac` + 进阶三件
  `setMacFilter` / `dispatchBatch` / **`waitable`**。
- 与 CAN 子系统同款分层：协议层零平台头（`gate.ps1 layering` 把关，
  EtherCAT `Adapter/` 子目录豁免 XIo* 但平台头仍禁）。

## 2. 打开选项契约（`XDeviceEthOpenOptions`）

| 字段 | 契约 |
|---|---|
| `m_base.m_target` | 网口名：PACKET=`eth0` 类；TAP=`tap0`/`lwip0`；win32=Npcap 名/描述 |
| `m_etherType` | 过滤：**0 = 收全部**（posix PACKET 落 `ETH_P_ALL`；TAP 与 win32 本就不过滤）。缺省 `0x88A4`（EtherCAT，经 `XDeviceEthOpenOptions_init`） |
| `m_kind` | `AUTO`(0)=按口名 `tap*` 前缀判定 / `PACKET`(1)=AF_PACKET / `TAP`(2)=`/dev/net/tun`+`TUNSETIFF(IFF_TAP\|IFF_NO_PI)`。win32 忽略（Npcap 无 TAP） |
| `m_flags` | bit0 = 混杂（随机 MAC 类消费方需要） |

TAP 细节：口不存在时 TUNSETIFF **创建**（需 root/CAP_NET_ADMIN）；已附着
则 EBUSY；收发即 read/write 整帧（无 tun_pi 头、无协议过滤）；MAC 经临时
UDP socket 查 `SIOCGIFHWADDR`。

## 3. `XDeviceEth_waitable(fd)`：平台可等待内核就绪对象

- **唯一取数口**（osFd/waitable 两 API 曾并存，2026-12-15 合一）：
  - posix = 底层裸 fd（AF_PACKET socket / TAP fd，普通可 poll 对象）——
    喂 `XAbstractNetIoRing_registerPassiveWaitable`（epoll_ctl）；
  - win32 = Npcap `pcap_getevent()` 内核事件 HANDLE（有帧置位、缓冲读空
    后驱动复位；经 `NpcapSession_getEvent` 动态加载，可缺省导出=能力探测）——
    喂 RegisterWaitForSingleObject。
- **铁律**：
  - `pcap_t*` 不是 OS fd 也不是可等待对象——指针当句柄是
    `VXNetIoRingWin32_registerEvent` 注释里的历史实锅（把 `m_deviceCtx`
    当 HANDLE 传 CreateIoCompletionPort 污染完成端口）；
  - 原生句柄**不进 XFileDescriptor 表**（fd 表口径=「编号+元数据」；
    XFD_TYPE_CLASS 槽事件侧解析不出原生 fd）；socket 的
    `socketDescriptor` 同款 accessor 惯例；
  - `<0` = 平台拿不到（老 wpcap 缺 getevent）→ 消费方**回落轮询**；
  - 令牌归属主（posix fd 随设备；win32 HANDLE 归 pcap，绝不 CloseHandle，
    close 设备前必须先撤等待注册）。

## 4. 收包异步化：被动等待令牌通道

### 4.1 虚槽契约（XAbstractNetIoRing）

`RegisterPassiveOsFd(int)` 与 Windows 等待令牌通道**合一**为
`RegisterPassiveWaitable(intptr_t token, void (*notify)(intptr_t))`
（原槽位替换；fd 塞 intptr_t 无损；posix 引擎内部仍按 int 记账，入口
薄垫片 `(int)token`）。纪律（两平台同款）：

- notify 里**必须抽干**（pcap 事件读空才复位 / epoll 水平触发）——
  不抽干 = 忙唤醒；
- **先注销再释放令牌**（UnregisterWaitEx 同步等待线程离开 / close 前撤）；
- 失败（后端不支持/令牌拿不到）⇒ 消费方**回落轮询**，不假成功。

消费方：串口 XSerialPortPosix、fbdev 触摸 XPlatformFbInput、
X11 XPlatformNativeWindow、探针 xdevice_iou_passive_probe、lwip netif。
**这批 TU 只有 gcc 能抓类型断裂**（MSVC 门禁不编 posix TU）——改签名后
必须 WSL 逐 TU `gcc -fsyntax-only`。

### 4.2 win32 桥（XNetIoRingWin32）

```
pcap_getevent 事件置位
 → RegisterWaitForSingleObject（WT_EXECUTEINWAITTHREAD，系统线程池代等）
 → 等待线程回调只投完成包（completionKey=令牌，overlapped=&m_passiveOverlapped
   ring 私有标记——地址永不与真实 I/O OVERLAPPED 同址）
 → 主循环 processOneCompletion 识别标记 → notify(令牌)
```

- 槽容 4；`m_notify` 非空 = 在用；单令牌重复注册幂等。
- 注销 `UnregisterWaitEx(wait, INVALID_HANDLE_VALUE)` 同步等等待线程；
  **deinit 先撤全部注册再关 IOCP**。

### 4.3 lwip netif 接线（win32）

- `npcap_ctx` 存 `waitToken/registered/failed`；**惰性注册**（ring 全局
  单例在事件循环建立时才 setGlobal → pollPcap 每拍试到成功为止）；
- notify 按令牌找属主 `XDeviceEth_dispatchBatch` **抽干**；
- `pollPcap` 保留兜底抽干（空缓冲立返零开销）；拿不到令牌永久回落轮询；
- deinit 先撤注册再 close。

## 5. lwIP 协议定时器与延迟

- **协议定时器无 tick**（曾有的「LWIP_TICK_MS(~5ms) 周期 tick」是陈旧
  文档，宏全仓零消费点已删）：`LWIP_TIMERS_CUSTOM=1` 下每个周期定时器
  逐个单发挂 XTimeWheelGroup 到期精确触发，`sys_check_timeouts` 空操作。
- **延迟实测**（UDP 回环 echo 16B×300，QPC；探针
  `build-hsf/lwip_lat_main.c` + `run_lat_probe.bat lwip|socket 300`，
  同一源码编两树=跨后端对照）：

  | 后端 | 路径 | p50 | p95 | max |
  |---|---|---|---|---|
  | lwip | 纯管线（send→poll+dispatch） | **69.1µs** | 89.1µs | 506.8µs |
  | lwip | 事件泵（processEvents） | **69.1µs** | **75.3µs** | 389.1µs |
  | OS socket | 事件泵 | 77.3µs | 127.0µs | 163.2µs |

  结论：lwip 后端与 OS 栈同量级、尾延迟更平滑；无周期轮询源；外网延迟
  由网络 RTT 主导。

## 6. lwip 后端真跑验证（独立构建树）

### 6.1 配方

```
build-hsf/build_lwip_tree.bat     # 独立树 out/build/x64-lwip（Ninja +
                                  # /DXNETWORK_USE_LWIP），建 XinYueCS+XinYueCore
build-hsf/build_lwip_host.bat     # 全量测试宿主 XinYueC_Static（lwip 版）
build-hsf/run_lwip_probe.bat      # XDeviceNetworkTest + XUdpDirectedTest
build-hsf/check_lwip_win32.bat    # lwip_win32 TU 专项编译（门禁不编它）
```

要点：独立树不碰门禁树；探针链 Core/CS/Industry 三框架库 + 全三方库 +
setupapi/winusb/hid/cfgmgr32/iphlpapi；**cl 必须 /MDd** 与库对齐；exe
别落 TEMP（360 拦新编 exe 报「拒绝访问」）；宿主 exe 与门禁树同落
`bin/` 互相覆盖（门禁原版备份 `bin/XinYueC_Static.socketmode.bak`，
gate build 一次即恢复）。

### 6.2 测试结果（2026-12-15 本机，装 Npcap）

| 测试 | 结果 |
|---|---|
| `--test xdevice-network` | PASS（设备打开/属性/UDP bind/writeDatagram/TCP listen） |
| `--test udp-directed` | **14 通过 / 0 失败**（定向 writeDatagram、逐字节校验、已连接流式、回包、来源端口） |
| `--test xsocket-baidu` | DNS 解析 → TCP 80 → **HTTP/1.1 200 OK** 全页 |
| `--test xsocket-baidu-https` | DNS → TCP 443 → **TLSv1.2（ECDHE-RSA-AES128-GCM）** → HTTPS GET **200 OK** |
| `XDeviceWinWaitableProbe` | 段1 桥 PASS（就绪/自动重挂/注销摘除）；段2 pcap 端到端 PASS（11 次逐包唤醒） |

## 7. 根修清单（本战役全部真缺陷）

### 编译层（宏屏蔽的 TU，专项编译才暴露）

1. posix `CreateContext` 的 etherType/promisc 赋值误落在 `if (!platform)`
   失败分支内——从未生效（真机 AF_PACKET 会绑成 ETH_P_ALL）；
2. lwip_posix `gen_lwip_mac` 误用 `(uint8_t)XRandomGenerator_system()`
   （单例指针——六字节全同）→ `XRandomGenerator_fillSecure`；
3. lwip_win32 三处迁移残留：`pcapif_input_callback` 旧签名 `hdr` 引用、
   枚举循环 `pcap_if_t*`（→`NpcapSessionDev*`）、`errbuf` ×2；
4. lwip 胶水 4 处成员名脱节（`XEvent.type→m_type`、
   `XNetworkAddressEntry.ip/netmask/broadcast/broadcastIsValid→m_*`）；
5. lwip 胶水缺 2 平台钩子（`platformLastError`=GetLastError/errno；
   `gssapiRelease`=no-op——lwip 不支持 GSSAPI 代理）；
6. 胶水 `XDeviceNetwork_lastError(void)` 死函数经 XDeviceNetwork.h:577
   宏映射展开成 `XDevice_lastError` 与 Core 冲突（删）；
7. EtherCAT 告警清零顺修 6 条（SlaveEeprom 缺 `<string.h>`；VirtualSlave
   const 从站 DC 读的 setRawNs 去 const 收敛；未用变量 ×3）。

### 运行层（真跑才暴露）

8. `NpcapSession_open/close` 从未维护 `m_open` 标志 → `getEvent` 守卫挡掉
   一切零初始化会话（open 置 1/close 清 0）；
9. NO_SYS 回环交付缺 `netif_poll_all()`（lwIP core 明文用户主循环负责）→
   补进胶水 `XDeviceNetwork_poll()`；
10. 回环 netif 的 input 误挂 `ethernet_input`（回环队列交付的是 **IP 层
    pbuf**，缺帧头整包静默丢弃）→ 改挂 `ip_input`；
11. 双栈 Any 绑定（bindAny 走 Qt6.8 对齐「Any=双栈 v6 型 ::」）在 Raw pcb
    单地址族下：v4 目的 `udp_sendto` ERR_VAL（udp.c:540 版本匹配）+ v4 包
    demux 跳过 v6 型 pcb → `addr_to_ip` 把「IPv6 型全零」归一为
    **`IPADDR_TYPE_ANY`**（Raw 层双栈等价物）；
12. `push_socket_cq` 硬编码 `.m_fdType=XFD_TYPE_SOCKET` 而网络设备 fd 实为
    XFD_TYPE_CLASS（XDeviceNetwork.c:310）⇒ dispatchCQEntry 类型比对静默
    丢事件 ⇒ readyRead 永不发 → 改 `XFd_type(fd)`。

另：lwip 后端无 WSA 层可劫持 ⇒ 错误码注入五件套
（`socketFault{Supported,InjectRepeat,Inject,ClearAll,Query}`）显式报
不支持（与 IOCP 对照后端同口径，防假绿），落 `XDeviceNetwork_lwip_win32.c`。

## 8. 铁律与教训

1. **「宏关闭的子系统」两层脱节都能全绿藏住**：编译层
   （`check_lwip_win32.bat` 单 TU 专项编译）+ 运行层（真跑既有测试）
   都要拉进门禁视野。
2. **posix TU 只有 gcc 能验**：改跨平台签名后必须 WSL 逐 TU
   `gcc -fsyntax-only`。
3. **指针当句柄**是本目录的历史实锅家族（污染完成端口/ERR_VAL）——
   可等待能力只经 `pcap_getevent` 事件句柄出。
4. 探针/验证件 exe **别落 TEMP**（360 等杀软拦新编 exe 报「拒绝访问」），
   放仓库目录；中文输出经管道重定向会 GBK 乱码，诊断以英文行为准。
5. 隐式声明（C4013）的函数调用在缺原型时会以缺参调用 → 野指针必崩
   （`processReady` 探针实测）；`processReady` 只投递事件，还需
   `processEvents` 派发到套接字对象——纯管线模式两者缺一不可。
6. lwip_posix _STATIC_ 模式显式命名 tap0..tap3（内核自动命名经门面拿不
   回来）；`XDeviceNetworkLwip_pollPcap` 入口名不变（胶水定时器驱动它）。

## 9. 遗留待办

- Linux 板 TAP（root/tun）跑 lwip、AF_PACKET 跑 EtherCAT 真机复验；
- posix 侧 lwip 接线对称补齐（`registerPassiveWaitable` 通道已就绪，约
  10 行 + 兜底回落）；
- Linux `--test xiodata` 崩溃（`free(): invalid pointer`，第 4 代 XIoData
  既有问题，与本战役无关）；
- wpcap 老版本（缺 pcap_getevent）环境 = 自动回落轮询，行为正确但无
  就绪唤醒（已按能力探测处理，无待办）。
