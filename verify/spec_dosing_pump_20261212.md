# 施工规格（给 Flash 施工代理）：新增雷德西浦电磁计量泵 + 自动模式加药闭环支路

> 用户 2026-12-12 定案。目标：新增一台 RTU 计量泵（挂路 A 115200，站号 9），
> 远端设置可配采集，自动模式的「启动设备」列表可选它；加药流量闭环时按
> 公式给泵频率，并保留/调整加药调节阀；流量计禁用/离线时泵按公式开环，
> 阀若有则全开。必须三端（server/client/webui）同步、必须有 sim 端到端验证、
> 不得回归（改动前基线 59/60，唯一红项是基线自带的「服务端泄漏门 HealthEntry +30」）。

## 0. 硬约束 / 纪律（违反先看 AGENTS.md）
- 协议常量三端逐值同步：server `hsfsrv/proto.py`、client `hsfsrv_client/proto.py`、webui `hsfweb/proto.py`，注释互相点名。
- 不得引入新命令号冲突：0x0124~0x0127 空闲可用（0x0123=valve_autotune）。
- `AUTO_DEVICES` 三端列表（server:583、client:1168、webui:1109）必须同序同值新增一个 id。
- 新增设备对象类放 `devices.py`，虚拟从站类放 `virtualdev.py`，sim 装配在 `app.py` 路 A 的 `models` 字典加一项。
- 改公共头/结构体不存在（Python 项目），但改 proto 常量后三端回归都要跑。
- 所有 C 端文件一律不动（用户之前口径：本次只做 Python 三端和 sim）。
- stdout 编码：测试文件顶部加 `sys.stdout.reconfigure(encoding="utf-8", errors="replace")`，禁止在 GBK 环境打印「⇒」。

## 1. 设备协议（来自厂家说明书 V03，截图已核实）
```
串口：115200-N-8-1，CRC16(A001)，16 位寄存器，功能码 FC03 读 / FC06 写。
寄存器：
  0x0000 站号   R/W 1~250      -> 新设备固定站号 9（cfg 可改）
  0x0001 波特率 R/W 1=9600/2=19200/3=115200
  0x0002 运行频率 R/W 1~200    -> 用户与商家确认：这是【百分比】，200=100%
  0x0003 泵使能   R/W 0=停 1=工作
异常应答：0x83/0x86/0x83（非法功能/非法地址/非法数据）/0x86（参数设置超限）
命令间隔 > 20ms（master 已有站间 gap，不需在设备类另加）。
```
设备类命名建议 `DosingPump`（类 docstring 写清 200=100% 的订正口径，避免后人按字面"次/min"理解）。

设备类接口（必须实现，供闭环调用）：
- `async poll(now_ms)`：FC03 读 0x0002×2（频率+使能）一帧；解析为 `self.duty_pct = raw/2.0`（0~100%）、`self.running = bool(enable)`；成功写 online/last_ok_ms；失败同 DosingValve 的 fail_streak 口径（3 拍才离线）。
- `async set_frequency_pct(pct)` → (ok, err)：把 pct(0~100) 换算 `raw = clamp(round(pct*2), 1, 200)`，FC06 写 0x0002；**在设备类内部先钳位**（fail-closed），不把超限值发给总线。
- `async set_running(on)` → (ok, err)：FC06 写 0x0003 = 1/0；幂等（回读值相同则跳过写）。
- `health(now_ms, stale_ms)` 同其他 RTU 设备（OFFLINE/STALE/OK）。
- 不写 raw/online 之外的全局状态。

虚拟模型 `VirtualDosingPump` in virtualdev.py：
- `unit=9`；`_regs()` 返回 0x0000~0x0003 的 4 字视图；0x0002 初值 0、0x0003 初值 0；`read/write_single` 真写（不能假成功——见 2026-12-07 实锅）。
- `set_frequency_pct`/`set_running` 通过 master 写寄存器落值，`read` 能回读；供 sim 端到端断言。

## 2. 配置与协议键（三端同步）
新增配置节（放 `cfg` 顶层，类似 dosing）：
```
"dosing_pump": {
  "enabled": true,          # 采集开关（远端采集配置可改）
  "poll_ms": 1000,          # 采集周期（200~60000）
  "unit": 9,                # 站号（远端采集配置可改）
  "bus": "a",               # 固定路 A 115200（远端采集配置可改串口覆盖）
  "max_flow_lpm": 10.0      # 【设备参数页设置】最大流量 L/min，0.1~1000.0，缺省 10.0
}
```
协议键常量（三端 `proto.py` 同值同注释）：
```
CFG_SECTION_DOSING_PUMP = "dosing_pump"
CFGK_DOSING_PUMP_ENABLED = "dosingPumpEnabled"
CFGK_DOSING_PUMP_POLL_MS = "dosingPumpPollMs"
CFGK_DOSING_PUMP_UNIT_ID = "dosingPumpUnitId"
CFGK_DOSING_PUMP_MAX_FLOW_LPM = "dosingPumpMaxFlowLpm"
```
设备参数读写命令（新增，用 0x0125）：
```
CMD_DOSING_PUMP_PARAMS = 0x0125   # op=读/写；读返回 {maxFlowLpm, online, ...}；写仅管理员
```
注意：最大流量属于**服务端配置**（不是泵寄存器），写路径走 config 的落盘，不是 FC06。

新设备快照命令（新增，用 0x0124）：
```
CMD_DOSING_PUMP_SNAPSHOT = 0x0124
DP_KEY_* （server/client/webui proto.py 三端同步）：
  online, ready, disabled, unitId, bus, dutyPct, running, maxFlowLpm, text
```
新增设备类别 `KIND_DOSING_PUMP = 12`（三端 proto+客户端 model KIND_TEXT 映射+网页端 kind 表）。
主题 `TOPIC_DOSING_PUMP_STATUS = 0x00010010`（**2026-12-12 施工中发现并订正**：规格初版写的 0x0001000D 已与 `TOPIC_SMART_VALVE_STATUS` 冲突，0x0001000E=dosing flow、0x0001000F=dosing valve 也已占用 ⇒ 取下一个空闲值 0x00010010；三端同步，客户端订阅表+网页 hub 常驻订阅按需）。

**施工期三端接口对齐（2026-12-12，UI 代理提、主模型裁定，三端一律照此）**：
- 采集行除 4 个 CFGK_* 外，补 `CFGK_DOSING_PUMP_SERIAL_PORT="dosingPumpSerialPort"` / `CFGK_DOSING_PUMP_BAUD_RATE="dosingPumpBaudrate"`（按加药两台命名惯例，server config.device_serial/set_device_serial 的 dev='dosing_pump' 与 app GET/SET 同口径）。
- `CMD_DOSING_PUMP_PARAMS (0x0125)` 的 op：`DOSING_PUMP_OP_READ=0` / `DOSING_PUMP_OP_WRITE=1`（三端 proto 同值）。
推送闸 `DosingPump` 一个（app `_reset_gates`）。

自动模式「启动设备」新 id：
```
AUTO_DEVICE_IDS 加 "dosingPump"（显示名"加药计量泵"），三端 AUTO_MODES 下拉列表同序追加末尾。
```
`DEVICE_GUARD_DEVICE_KEYS` 追加 `"dosing_pump"`（掉线保护清单，缺省 false）。

## 3. 装配与采集（app.py / config.py）
- config.py：新增 `self.dosing_pump = {...}` 缺省；`load()`/`save()` 解析/回写；`SERIAL_DEVICE_BUS` 加 `"dosing_pump":"a"`；`device_unit()`/`set_device_unit()`/`serial_unit_conflicts()` 加该设备键；`serial.unit_ids` 的 load/save 通路若覆盖它则同步（站号 9 可由远端改）。
- app.py `build_devices()`：新增 `make_dosing_pump_master()` = `make_rtu(cfg.dosing_pump_unit, "a", "dosing_pump")`；sim 路 A 的 models 字典挂 `VirtualDosingPump(unit=9)`；真实装配 `DosingPump(make_dosing_pump_master, unit=9, ...)`，**无论开关都建对象**（与加药两台同口径）。
- `start_polling()`：新增 spec `(dosing_pump, cfg.dosing_pump_poll_ms, "加药计量泵", "dosing_pump_poll_ms", None)`，开关 `cfg.dosing_pump_enabled`，对象 `enabled` 同步。
- `_config_collect_doc()` GET 快照加四个键；`_cfg_set_collect_key()` bool/poll/unit 映射加四键（未知键整包拒的纪律不变）；`_cfg_take_snapshot` 加 `dosing_pump` 深拷贝；`_reset_gates` 加推送闸；`collect_health()` 加一条条目。
- 自动模式启动闸 `autocontrol.py` 的 `_device_ready`/`_h_auto_control` 类校验：新 id 设备就绪判据 = dev.online 且 not stale。
- `auto.mode_config_error` 若需要（`dosingPump` 与 `flowSet` 的关系）：无需改闸门，泵是"启动设备"级，不进 valveControl 配置。

## 4. 自动模式加药闭环支路（autocontrol.py）
【核心口径 —— 用户 2026-12-12 定案，务必逐条实现】
1. 设备 id `dosingPump` 勾选 = 该模式运行相（和泵相）要启动这台泵；`stop_all_devices` / 急停 / 切模式全停路径也要关它（与进水泵同款，走 `set_running(False)`）。
2. 当**加药调节阀** configured as `flow` 模式（即 valveControl.dosingValve.mode == "flow"）且有 `flowSet` 时：
   - 若**加药流量计启用且在线**（`cfg.enable_dosing_flow` 且 `dosing_flow.online` 且数据新鲜）：
     - 计量泵按公式给频率：`raw = clamp(flowSet / maxFlowLpm * 200, 1, 200)` → `dosing_pump.set_frequency_pct(raw/2.0)`；
     - 加药调节阀**继续**既有 PID 闭环（`_step_regulators` 不动）。
   - 若**流量计被禁用或离线**（`not cfg.enable_dosing_flow` 或 `not dosing_flow.online` 或 stale）：
     - 计量泵仍按公式给频率（用 flowSet 和 maxFlowLpm，不依赖实测流量）；
     - **若该模式也配置了加药阀**（`dosingValve` 在 devices 里，不论 fixed/flow）⇒ 把阀**全开**（`set_position(100)`）；
     - 若没配阀 ⇒ 什么都不做（不动阀）。
3. 频率只下发**变化**的档位（与新口径"幂等"纪律一致），避免每秒 FC06 刷总线。
4. 公式在**服务端**算（单一事实源），客户端/网页只显示；不得在 UI 各自算。
5. 缺省 maxFlowLpm=10.0；0/非法值 fail-closed 回缺省并记日志（不许除零）。
6. 上述 2 的"在线"口径 = 复用现有 `dosing_flow.online` + staleMs 判定（config.apply_stale_floor 已算好）；不另造新鲜度。

## 5. 三端 UI
- 桌面客户端 pages_other.py：
  - 远端设置「采集配置」主表加一行「加药计量泵」（enabled/poll/串口/波特率/站号），同步 proto 键和 `_apply_collect`。
  - 远端设置「设备参数」子页 CARDS 加新卡「加药计量泵参数」：显示 `maxFlowLpm` 输入框 + 在线状态 + 「应用（需管理员）」按钮；写走 CMD_DOSING_PUMP_PARAMS (0x0125) op=写，读进页自动拉一次（`_dp_fetched` 闸）。
  - 自动模式配置每个模式块的「启动设备」多选（AUTO_DEVICES）自动多一项（三端 proto 同源）。
  - 首页加药卡状态栏若空间允许加一行"计量泵 xx%"，不允许则不改首页（不强求）。
- 网页端：page14_remote.js 的 COLLECT_ROWS 加同款行；加药计量泵参数卡（maxFlowLpm）；autoDevices registry 自动三端同源；hub 常驻订阅 TOPIC_DOSING_PUMP_STATUS。
- 客户端 model.py：新快照解析 + KIND_TEXT 映射；网页 model.py 同。

## 6. 测试（必须新增并注册 run_all）
1. `server_py/tests/test_dosing_pump.py`（新文件）：
   - A 配置面：缺省 unit=9/bus=a/poll=1000/max=10，SET/GET 往返，非法值回缺省，站号冲突拒绝。
   - B 设备类：FakeMaster 验证读 0x0002×2 解析、set_frequency_pct 钳位(1~200)、set_running 幂等、fail streak 3 拍离线。
   - C sim 端到端：起 sim，订阅 TOPIC_DOSING_PUMP_STATUS，设频率 50% 回读 100 raw、启停，0x0124 快照键齐。
   - D 自动模式闭环：三分支（流量计在线泵按公式+阀 PID / 流量计禁用泵按公式+阀全开 / 无阀只泵）各至少一条断言，读虚拟模型的 0x0002/0x0003 真值（不是 ok=True 假成功）。
2. 修改现有测试适配：`test_server_alignment.py` 白名单（新键），`test_dosing.py` 不受影响（不碰原 K24），`test_sim_full_flow.py` 加一条计量泵分支断言。
3. 三端回归：`client_py/tests/test_hsf_regression.py --only=remote`、网页 `webui_check.py`（若有新版门禁），server `run_all.py --units`。
4. 模拟验证硬要求：跑真 sim 的一轮完整自动模式（产水），确认计量泵按公式动了、阀按分支动了、无异常/无崩溃。

## 7. 验收条件
- 基线 A/B：`run_all.py --units` 保持 **59/60**（唯一红项仍是「泄漏门 HealthEntry +30」），不得新增红项。
- 新测试全绿（test_dosing_pump.py）。
- 三端 proto 常量同值（grep 核对）。
- sim 端到端日志出现计量泵一帧读成功 + 自动模式频率码与公式一致。
- 不提交（用户没让提交）。

## 8. 2026-12-13 追加（三端补齐/优化）
- 加药搅拌泵换相策略：逐循环实例 `dosingStirPumpSwitchPolicy`（stopRestart/carry/direct，缺省先停再启）；carry 且目标实例不选它 ⇒ 待停集合由泵相收尾停（只停 PumpBank index1）。
- 首页「加药」卡（原「加药流量计」）：底部新增**加药计量泵状态/频率行**（运行/停止 · 频率 %；离线红/停用灰/未就绪橙/无数据 --）；桌面补订 TOPIC_DOSING_PUMP_STATUS，网页 PAGE_TOPICS + dosingpump 事件同批。
- 首页「流量计」卡改名「过滤」（卡内是瞬时流量/罐体滤速/产水量/清洗量）；本地设置「主界面卡片」显示名同步（fm=过滤、dose=加药）。
- 网页端补 **K24 参数写**（0x0122 转发）：`POST /api/dosing-flow/control`（PERM_DEVICE_CONTROL，op=1~7 fail-closed）+ page14「加药流量计参数」卡（逐项变更才发、485 校时、清总累计二次确认）；`webui proto` 补 CMD_DOSING_FLOW_CONTROL/OP_*。
- 桌面 K24 卡三个按钮文案改为与实际闸一致（操作者及以上；清总累计标「危险」），校时钮挪第二行修 A6s 窄窗横滚。

## 9. 2026-12-14 追加（满量程 180=100% + 系数 + 频率数并显）
- **满量程口径变更（用户拍板）**：运行频率寄存器 0x0002 满量程 **180=100%**
  （原厂家口径 200 实测被固件钳到 180：写 200 回显 `00b4`）。换算链全改：
  duty% = raw/1.8×factor；raw = duty%/factor×1.8，clamp(1,180)。
  devices.DosingPump.RAW_FULL=180（原 RAW_MAX=180 与 RAW_FULL=200 合并）。
  autocontrol 频率公式改引用 DosingPump.RAW_FULL 单源（`*180`）。
- **百分比换算系数**：`dosing_pump.pct_factor`（0.1~10，缺省 1.0），
  0x0125 可写（缺键沿用）、写后设备实例立即生效；三端 proto 键 `pctFactor`。
- **freqRaw 频率数并显**：快照新键 `freqRaw`（0x0002 原值），主界面加药卡
  状态行/弹卡/参数卡在百分比旁并排显示「（160）」形式；三端 proto 键
  `freqRaw`；客户端 model/网页 model 落 `freq_raw`。
- **UI 滑块上限**：90% → 100%（满量程口径变更后 100%=180 不再被固件钳）。
- **sim 固件钳位模拟**：VirtualDosingPump 写 0x0002 钳 1~180（真机同款）。
- 门禁：test_dosing_pump 42/0（B/C/D 段换算断言全改 180 口径 + freqRaw）；
  客户端回归 D1h/i 补 freqRaw；webui_check pairs 表 + freqRaw 并显静态锁。
- 不提交（用户没让提交）。

## 10. 2026-12-14 追加二（180 口径部署实测 + 服务端收尾卡死处置）
- **板上受控写实测（180 口径全链）**：写 dutyPct=30 → 设备回显 raw=54
  （30×1.8=54 ✓ 180=100% 换算全链正确）；快照 `freqRaw=54 dutyPct=30.0`
  与设备寄存器逐项一致。**freqRaw 并显**：主界面加药卡「停止 · 频率
  30.0%（54）」实证（本机 CDP + 板端 /api/state 双端）。
- **部署中断事故处置**：deploy 脚本被取消时远端 ssh 残留会话**延迟送达
  restart 指令**，服务端重启后又被 systemd stop 卡 deactivating（相机
  收尾慢）。处置：再 restart + 观察 20s 零退出信号 + 三单元 active +
  fresh 11 类恢复。教训：**取消本地 Bash 不终止远端 ssh 命令**——部署
  复合命令取消后必须复查远端残留会话执行进度，不能假定"取消了=没执行"。
- 不提交（用户没让提交）。
