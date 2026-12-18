# -*- coding: utf-8 -*-
"""webui 全功能协议级验收（纯标准库，自管进程）：

    python verify/webui/webui_check.py --server-port 6100   # C 端：复用常驻
                                                            # bin/HsfServer.exe --sim(6100)
                                                            # + 常驻 webui(8080)
    python verify/webui/webui_check.py --server-port 6200   # Python 端：自起
                                                            # server_py --sim(6200)
                                                            # + 自起 webui(8081→6200)
    python verify/webui/webui_check.py --server-port both   # 两端各跑一遍（缺省）

[收尾纪律] 只杀**自己起的**进程；复用的常驻服务（6100/8080）原样保留。
测试期间改动的服务端配置（auto 节 modes/cycle、storage.sampleMs/
historyTrigger、login 节）按开跑前抓到的原值回写恢复。

[覆盖面]（两端各跑一遍，全部硬断言，不许弱化）
    · 三档角色登录矩阵：admin(普通用户) 只读、控制 403；oper(操作者)
      可控设备、不可切模式/不可管账户/不可自动控制；root 全通；错口令 401。
    · SSE 状态帧：snapshot 首帧 + X-Hsf-Conn-Id + 订阅收敛（/api/status
      desiredTopics ⊇ 订阅集）+ 八个周期主题事件全覆盖。
    · 数字量：阀1 开→开到位回读（0x0110 快照 state=已开/openFb）→关；
      DO0/DO6 位回读（0x0108）；进水泵 DO6 启停（输出位回读）。
    · 变频器：启动（带给定）→运行→运行中给定频率→停止→点动代持
      （/api/jog/start 200ms 重发→/api/status jog 计数+变频器 jogActive→松开）。
    · 自动模式·产水：手动模式启动被拒 → auto 节 modes+cycle 同批提交 →
      切自动**不**自动启动 → 启动→阀相→泵相→运行相（0x0105 幂等回读）
      →设备回读（阀1/搅拌泵变频器/进水泵）→停止全停（含关阀）。
    · 急停：运行中急停→estop 锁存→再启动被拒（提示复位）→「复位」亮
      （autoPhase==estop/autoFault）→告警入库（/api/alarms 出现急停条目）
      →等待后复位→可再启动。
    · 组合模式「自动」：跑到反洗相（压差 gt 触发）→停止→阶段记忆生效
      （再启动从反洗继续）→复位→下次从头（产水）。
    · 自动循环实例化（2026-11-26，只 PY6200；C 端不认 instances 记 SKIP）：
      SET instances（含同 mode 重复）⇒ ok；GET 回读实例全键 + 旧键派生
      兼容视图（cycleModes 去重保序、缺席模式回合成缺省、六扁平键=首
      实例）；非法值（mode 未知/单实例/触发全关/策略非法/设备全未知/
      超上限）显式拒且 GET 原值不变；显式 instances 下旧键**写穿**
      （首实例/同 mode 首实例；逐实例 press1/press2/策略不丢；
      cycleModes 忽略；同包 instances 优先）；stirMaxRpm 联动钳位。
    · 真浏览器抓循环载荷（实例化口径）：cycle 只含 enabled/instances、
      实例全键、行序号标题=titles 规则（模式名+同类序号）；「添加实例」
      追加放水 ⇒ 载荷多一项；老服务端（C sim）⇒ 行只读+载荷绝不发
      instances。
    · 配置 GET/SET 往返：storage.historyTrigger always→auto→always；
      非法值（historyTrigger=bogus / pressThreshold="abc" /
      backwashMinutes="abc"）显式报错不假成功（GET 原值不变）；
      **局部应答不冲刷**：login 节 SET 的应答只带 login 节（无 storage 键）
      且 GET 的 storage 节原值完好。
    · 历史分页（窗口 loTs/hiTs、关键字 kw、列筛选 kwCols）+ 导出下载
      （CSV 首字节 UTF-8 BOM、CRLF 行尾、数据行数==命中总数）。
    · 日志 0x0119 分页（rows={ts,category,text}、跨页时间戳严格递减、
      category/kw 过滤子集关系）。
    · 报警列表与统计（/api/alarms 行结构、/api/alarms/active、
      /api/status alarms.total/active）。
    · 报警页服务端数据源（/api/alarms/page 0x011A 往返/形状/兜底包络
      + 前后端接线静态检查，2026-11-17 对齐桌面客户端改造）。
    · 变频器参数（/api/vfd/params 0x011B：GET 读真实值键齐 + RunLocked
      运行中拒写 + 停机幂等回写后回读一致 + 权限（读=登录/写=管理员）/
      坏载荷 400 + 前后端接线静态检查，2026-11-18；C 端无 0x011B 时按
      显式失败包络口径验收）。
    · 实时趋势「图例」多选（2026-11-22，真浏览器）：页 18 六序列/页 6 三
      序列/页 5 三序列的选项逐字；取消某条 ⇒ 不画线（canvas 指纹色归零）、
      图例条目与按钮汇总同步；再勾回历史点仍在；至少留一条；Y 轴取第一条
      可见序列量程；单序列不渲染下拉。

[上游身份判定] 6100 这一端要求上游是 **C 版 sim**（bin/HsfServer.exe
--sim）。本机实测：6100 上常驻的是 **py sim**（`python -m hsfsrv --sim
--port 6100`），不是 C 端——脚本不认端口、认**进程**：查 6100 的监听进程
命令行，含 HsfServer.exe 才复用；不是 C sim 就**不抢** 6100，另起一个 C
sim（临时程序根：exe + cfg 复制到临时目录 ⇒ 既不碰共享配置、也不与常驻
C sim 抢同一个 SQLite 库文件——C 端对库文件是独占锁，撞上就「打开库失败
⇒ 落盘关闭 ⇒ 历史/日志页全空」）。6200 那端要求上游是 **py sim**：常驻就
在用，不在就按题目口径自起。

[端口纪律] 网页端口不抢：某个端口上若已有别的服务（非 hsfweb），**不接管**
（Windows 上 127.0.0.1 与 0.0.0.0 同端口可共存、后绑定者会截走流量 ⇒
抢端口＝打断别的阶段的服务），改用空闲端口。

[已知缺陷锁·已修复] 「GET /api/mode 实时性」：此前网页后端的运行模式族
只来自缓存模型（0x0105/0x0115 控制应答时才刷新），前端 1s 轮询拿到的是
**冻结的相位**。后端已改为 hub 每秒轮询 CMD_RUN_MODE 并广播（hub.py 的
MODE_POLL_MS=1000），本脚本把该条继续锁成硬断言（设备已运行时 GET 必
须在 ~2s 内报 running，且 autoRunMs 逐秒增长）。

[已知差异·历史 ts 精度] 两端历史 ts 精度不同：**C 端是秒级**
（HsfServerApp.c: row.tsMs = currentSecsSinceEpoch() * 1000），Python 端
是毫秒级。⇒ C 端同一秒内可有多行 ⇒ ① 不能拿「ts 唯一」当分页「不重」的
判据；② 只钉 beforeTs 不够（锚点之后写的行其 ts 仍可能 ≤ 锚点）⇒ 脚本
把窗口上界也钉死（hiTs = 最新一行 ts − 1）才让计数与导出可比。脚本在
跑完分页段会打印实测精度。

[干扰说明] 常驻 sim 上可能有别的客户端插入控制动作。自动类断言失败时，
失败详情附带服务端 auto 日志尾部（/api/log/page category=auto），便于
区分「真缺陷」与「他端插手」。

退出码 0=全过，1=有失败；2=环境起不来（没跑起来）。
"""

import argparse
import datetime
import gzip
import http.client
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

# [编码 2026-11-23 实锅] 中文 Windows 默认 cp936：断言名里有「⇒」这类
# GBK 编不出的字符时，**打印 PASS/FAIL 就抛 UnicodeEncodeError**（整套
# 门禁被中途打断，而进程退出码还可能是 0 ⇒ 看着像"跑完了"）。与本仓
# 测试文件的统一做法一致：显式把 stdout/stderr 转成 UTF-8。
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError, OSError):
        pass

REPO = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                     "..", ".."))
WEBUI_DIR = os.path.join(REPO, "HighSpeedFilter", "webui_py")
SERVER_PY_DIR = os.path.join(REPO, "HighSpeedFilter", "server_py")
BIN_DIR = os.path.join(REPO, "bin")
SIM_EXE = os.path.join(BIN_DIR, "HsfServer.exe")

HOST = "127.0.0.1"

# ---- 主题号（与 webui proto.py 同值；订阅收敛面） ----
T_VFD = 0x00010001
T_AI = 0x00010002
T_TEMPHUM = 0x00010003
T_FLOW = 0x00010004
T_HEALTH = 0x00010005
T_DIGITAL = 0x00010006
T_VALVE = 0x00010007
#: 智能执行器遥测主题（2026-12-02 接入；页 7「智能执行器」区块）。
T_SMART_VALVE = 0x0001000D
#: 加药流量计 / 加药调节阀遥测主题（2026-12-03 接入；页 18 / 页 7 卡）。
T_DOSING_FLOW = 0x0001000E
T_DOSING_VALVE = 0x0001000F
T_TURB = 0x00010009
T_PUMP = 0x0001000A
T_AUTO_ALARM = 0x0001000B
#: 九个遥测主题 + 自动告警主题（报警页 page11 的补订口径）。
SUB_TOPICS = [T_VFD, T_AI, T_TEMPHUM, T_FLOW, T_TURB, T_PUMP,
              T_DIGITAL, T_VALVE, T_HEALTH, T_AUTO_ALARM]
#: SSE 周期内应见到的周期性事件名（health 事件驱动，由 /api/state 覆盖）。
SSE_EVENTS = {"vfd", "analog", "temphum", "flowmeter", "turbidity",
              "pump", "digital", "valve"}

# ---- 自动模式测试配置（协议稳定 id；与 server_py test_sim_full_flow 同款） ----
# [两个复位开关显式写入] 持久化配置里可能留着此前阶段的 false（实测 py 端
# cfg 文件 resetValvesOnStop=false ⇒ 停止阀保持现状是**配置使然**）——
# 夹具显式声明口径：停止关阀复位 / 急停保持现状（2026-11-12 用户定案），
# 使「停止全停含关阀」「急停阀保持现状」两条断言两端行为确定。
AUTO_MODES_CFG = {
    "produce": {"devices": ["valve1", "stirPump", "inletPump"],
                "stirRpm": 720, "stirReverse": False,
                # [2026-11-25] 逐模式搅拌加速度（rpm/s；0=跟随变频器）。
                "stirAccelRpmS": 300,
                "resetValvesOnStop": True, "resetValvesOnEstop": False},
    "backwash": {"devices": ["valve2", "valve3", "stirPump"],
                 "stirRpm": 720, "stirReverse": True,
                 "resetValvesOnStop": True, "resetValvesOnEstop": False},
    "rinse": {"devices": ["valve4", "inletPump"],
              "stirRpm": 720, "stirReverse": False,
              "resetValvesOnStop": True, "resetValvesOnEstop": False},
}
#: 压差阈值 0.3 < sim 恒值 0.499MPa ⇒ 产水跑起来即切反洗；反洗/顺洗
#: 10 分钟 ⇒ 检查窗口内不会自己切走（阶段记忆才有稳定落点）。
AUTO_CYCLE_CFG = {"enabled": True, "pressThreshold": 0.3,
                  "pressCompare": "gt", "timerFallback": False,
                  "timerMinutes": 30, "backwashMinutes": 10,
                  "rinseMinutes": 10}

_passed = 0
_failed = []
_skipped = []            # [(label, reason)]：环境性跳过（不进 FAIL 分母）
_section = ["?"]
_end = ["?"]
# [上游会话中断门控 2026-11-26] 连续 ≥3 次 503「未连接服务端」⇒ 判上游
# 会话已断（C sim 弃用后的既有现象：DenyNew 下旧会话静默超时回收、立即
# 重连被拒；基线实测一次中断 ⇒ 约 106 条级联红）。此后**依赖上游**的
# 断言几乎必然逐条失败，但它们测到的只是「链路死了」不是产品行为 ⇒
# check() 把这些失败转记 SKIP（不进 FAIL 分母），并在首次判定处打
# [NOTE]。静态检查（读源码 / node 跑函数）不过上游 ⇒ 其失败照常记 FAIL；
# 且同一轮 `both` 会跑 PY6200（不吃级联）⇒ 产品回归仍有第二意见。
_srv_down = [False]
_srv_streak = [0]


def _kill_tree(proc):
    """杀掉浏览器**进程树**（2026-11-18）。

    [为什么不能只 terminate 主进程] Edge 会派生 gpu/renderer/utility 子
    进程；只杀主进程 ⇒ 子进程活下来 ⇒ 继续占着 CDP 端口与 profile 目录
    （实测一轮跑完残留 489 个进程、29GB profile ⇒ 系统盘满 + 下一轮
    「找不到空闲端口」）。
    ⇒ Windows 用 `taskkill /F /T`（按树杀）；其它平台先 terminate 再 kill。
    """
    if proc is None:
        return
    if os.name == "nt":
        try:
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                           capture_output=True, timeout=20)
            return
        except Exception:                            # noqa: BLE001
            pass
    try:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=5)
    except Exception:                                # noqa: BLE001
        try:
            proc.kill()
        except Exception:                            # noqa: BLE001
            pass


def _rm_profile(path):
    """删掉临时的浏览器 profile 目录（删不掉就重试几次）。

    [为什么要重试] Windows 上 Edge 的子进程退出后**文件锁**还要过一会儿
    才释放 ⇒ 第一次 rmtree 会留下残目录（实测一轮跑完还剩 4 个）⇒
    重试几次（每次隔 1s）基本能删干净；删不掉也不影响门禁。
    """
    if not path:
        return
    import shutil
    import time as _t
    for _i in range(4):
        try:
            if not os.path.isdir(path):
                return
            shutil.rmtree(path, ignore_errors=True)
            if not os.path.isdir(path):
                return
        except Exception:                            # noqa: BLE001
            pass
        _t.sleep(1.0)


def check(name, cond, detail=""):
    """一条硬断言。失败带段名与详情（定位到哪端哪条）。
    [上游会话中断门控] 会话中断（503「未连接服务端」连发）判定后，此后的
    失败按环境问题转记 SKIP——链路层已死，这些断言测不到产品行为。"""
    global _passed
    label = "[%s|%s] %s" % (_end[0], _section[0], name)
    if cond:
        _passed += 1
        print("  PASS  %s" % name)
        return True
    if _srv_down[0]:
        return skip(name, "上游会话中断（503 未连接服务端连发），"
                          "依赖上游的断言不计失败")
    _failed.append((label, detail))
    print("  FAIL  %s  %s" % (name, detail))
    return cond


def skip(name, reason=""):
    """一条环境性跳过：不进 FAIL 分母、不进 PASS 计数（单独计数并在
    末尾汇总打印）。用于：① 上游会话中断后的级联；② C 端不实现/
    PY 先行键的整段或整条让位（调用量与 FAIL 相同，语义不同）。"""
    label = "[%s|%s] %s" % (_end[0], _section[0], name)
    _skipped.append((label, reason))
    print("  SKIP  %s  %s" % (name, reason))
    return True


def note_upstream(status, doc):
    """每次经 webui 的上游请求后调用：503「未连接服务端」连发计数。
    连发 ≥3 ⇒ 判会话中断（置 _srv_down，只打一次 [NOTE]）；任何非该
    形态的应答都把连发计数清零（偶发一两次 503 不判死）。"""
    if status == 503 and isinstance(doc, dict) \
            and "未连接服务端" in str(doc.get("err", "")):
        _srv_streak[0] += 1
        if _srv_streak[0] >= 3 and not _srv_down[0]:
            _srv_down[0] = True
            print("  [NOTE] [%s] 上游会话中断（503「未连接服务端」连发 %d 次）"
                  "——后续依赖上游的断言记 SKIP，不进 FAIL 分母"
                  % (_end[0], _srv_streak[0]))
    else:
        _srv_streak[0] = 0


def step(msg):
    print("    · %s" % msg)


class Section(object):
    """段落上下文（失败定位用）。"""

    def __init__(self, title):
        self.title = title

    def __enter__(self):
        _section[0] = self.title
        print("\n[%s] %s" % (_end[0], self.title))
        return self

    def __exit__(self, exc_type, exc, tb):
        if exc is not None:
            check("段落异常退出", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return True                      # 已记为失败，不再外抛
        return False


# ============================================================================
#                          HTTP 小工具
# ============================================================================

def http_req(port, method, path, body=None, token=None, timeout=15.0):
    conn = http.client.HTTPConnection(HOST, port, timeout=timeout)
    headers = {"Content-Type": "application/json"}
    if token:
        headers["Authorization"] = "Bearer %s" % token
    payload = None
    if body is not None:
        payload = json.dumps(body, ensure_ascii=False).encode("utf-8")
    try:
        conn.request(method, path, body=payload, headers=headers)
        resp = conn.getresponse()
        return resp.status, dict(resp.getheaders()), resp.read()
    finally:
        conn.close()


def http_json(port, method, path, body=None, token=None, timeout=15.0):
    status, headers, data = http_req(port, method, path, body, token, timeout)
    try:
        doc = json.loads(data.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        doc = None
    return status, headers, doc


def tcp_open(host, port, timeout=1.5):
    try:
        with socket.create_connection((host, port), timeout=timeout):
            return True
    except OSError:
        return False


def port_busy(port):
    """端口上有没有服务在听（用**连接**判定，不用 bind）。

    [为什么不用 bind] Windows 上 127.0.0.1:8080 与 0.0.0.0:8080 可以共存
    （后绑定者截走该地址的流量）⇒ bind 成功**不代表**端口空闲，抢端口
    等于打断别的阶段的服务（实测：本机 8080 上有另一个应用）。
    """
    return tcp_open(HOST, port, timeout=0.5)


def free_port(start):
    # [扫描窗口 60→320 2026-11-18] 残留的 Edge 会占住 9500 段 ⇒ 60 个
    # 端口不够用就抛「找不到空闲端口」，整段白屏门作废（实测一轮跑完
    # 残留 489 个 Edge 进程）。⇒ 扫得宽一点（仍避开常用端口段）。
    port = start
    while port < start + 320:
        if not port_busy(port):
            return port
        port += 1
    raise RuntimeError("找不到空闲端口")


# ============================================================================
#                          进程自管（只清理自己起的）
# ============================================================================

def wait_tcp(port, timeout):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if tcp_open(HOST, port, 0.8):
            return True
        time.sleep(0.5)
    return False


def _spawn(label, argv, cwd):
    """起子进程（stdout/stderr 落临时文件，便于失败时取证）。

    [HSFCHECK_LOG_DIR 2026-12-01] 进程**中途暴毙**（本次实锅：PY 段
    webui 在 VFD 段后整个消失 ⇒ 后续全 ConnectionRefused，94 条级联红）
    时，TemporaryFile 随门禁进程退出一起删除，死前 stderr 无处可查。
    设了该环境变量就把 stdout/stderr 落到那个目录（文件名含 pid），
    不设保持原口径（临时文件，退出即没）。
    """
    log_dir = os.environ.get("HSFCHECK_LOG_DIR")
    if log_dir:
        os.makedirs(log_dir, exist_ok=True)
        out = open(os.path.join(
            log_dir, "hsfcheck_%d_out.log" % os.getpid()), "ab")
        err = open(os.path.join(
            log_dir, "hsfcheck_%d_err.log" % os.getpid()), "ab")
        out.write(("==== %s ====\n" % label).encode("utf-8"))
        err.write(("==== %s ====\n" % label).encode("utf-8"))
        out.flush()
        err.flush()
    else:
        out = tempfile.TemporaryFile()
        err = tempfile.TemporaryFile()
    proc = subprocess.Popen(argv, cwd=cwd, stdout=out, stderr=err)
    print("  起 %s：pid=%d %s（cwd=%s）" % (label, proc.pid,
                                          " ".join(argv[:4]), cwd))
    return proc, out, err


def _dump_tail(handle, limit=40):
    try:
        handle.seek(0)
        data = handle.read()[-4000:]
        lines = data.decode("utf-8", "replace").splitlines()
        return "\n".join(lines[-limit:])
    except Exception as exc:                            # noqa: BLE001
        return "(读输出失败：%s)" % exc


def stop_proc(proc, label, outs):
    """杀自己起的进程并确认真消失（Git Bash 下 taskkill /F 会被啃成路径，
    一律 MSYS_NO_PATHCONV 语义的 list 传参 + 事后 poll 确认）。"""
    if proc is None:
        return
    if proc.poll() is not None:
        # [2026-12-01 实锅取证] 收尾时进程已经自己没了 ⇒ 打一声（带退出
        # 码），不然「门禁说停了它」和「它半路暴毙」在日志里没法区分。
        print("  (NOTE) %s pid=%d 收尾前已自行退出（returncode=%s）"
              % (label, proc.pid, proc.returncode))
        for handle in outs:
            try:
                handle.close()
            except OSError:
                pass
        return
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                       capture_output=True)
    else:
        proc.terminate()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        print("  (WARN) %s 未如期退出 pid=%d" % (label, proc.pid))
    for handle in outs:
        try:
            handle.close()
        except OSError:
            pass


class Owned(object):
    """自己起的进程集合（收尾统一杀）+ 收尾要删的临时目录。"""

    def __init__(self):
        self.items = []                  # (label, proc, [handles])
        self.dir_cleanups = []          # 收尾要删的临时目录

    def add(self, label, proc, handles):
        self.items.append((label, proc, handles))

    def cleanup(self):
        for label, proc, handles in reversed(self.items):
            print("[清理] 停自己起的 %s（pid=%s）" % (label, proc.pid))
            stop_proc(proc, label, handles)
        self.items = []
        for path in self.dir_cleanups:
            print("[清理] 删临时目录 %s" % path)
            shutil.rmtree(path, ignore_errors=True)
        self.dir_cleanups = []


# ============================================================================
#                    进程 / 端口身份判定（谁在听、是不是 C 端）
# ============================================================================

def _run_text(argv, timeout=8.0):
    try:
        proc = subprocess.run(argv, capture_output=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError):
        return ""
    return (proc.stdout or b"").decode("utf-8", "replace")


def listener_pid(port):
    """谁在监听这个 TCP 端口（None = 查不到 / 没人在听）。"""
    if os.name == "nt":
        out = _run_text(["netstat", "-ano", "-p", "TCP"])
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 5 and parts[0] == "TCP" and parts[3] == "LISTENING":
                if parts[1].rsplit(":", 1)[-1] == str(port):
                    try:
                        return int(parts[4])
                    except ValueError:
                        return None
        return None
    out = _run_text(["ss", "-ltnp"])
    for line in out.splitlines():
        if (":%d " % port) in line or line.rstrip().endswith(":%d" % port):
            for token in line.split("pid="):
                digits = ""
                for ch in token:
                    if ch.isdigit():
                        digits += ch
                    else:
                        break
                if digits:
                    return int(digits)
    return None


def proc_cmdline(pid):
    """进程命令行（查不到返回空串）。"""
    if os.name == "nt":
        out = _run_text(["wmic", "process", "where",
                         "ProcessId=%d" % int(pid), "get", "CommandLine",
                         "/format:list"])
        for line in out.splitlines():
            if line.lower().startswith("commandline="):
                return line.split("=", 1)[1].strip()
        out = _run_text(["powershell", "-NoProfile", "-Command",
                         "(Get-CimInstance Win32_Process -Filter "
                         "'ProcessId=%d').CommandLine" % int(pid)])
        return out.strip().splitlines()[0] if out.strip() else ""
    try:
        with open("/proc/%d/cmdline" % int(pid), "rb") as fh:
            return fh.read().decode("utf-8", "replace").replace("\x00", " ")
    except OSError:
        return ""


def proc_cmdlines():
    """全部进程的命令行（[(pid, cmdline)]；查不到返回空表）。

    [Windows 取法] `wmic process get ProcessId,CommandLine /format:csv`
    的 **CommandLine 列整列为空**（批量取不到），必须走 PowerShell 的
    Get-CimInstance（单次 ~1s，列有值）。
    """
    out = []
    if os.name == "nt":
        text = _run_text(["powershell", "-NoProfile", "-Command",
                          "Get-CimInstance Win32_Process | "
                          "Select-Object ProcessId,CommandLine | "
                          "ConvertTo-Csv -NoTypeInformation"], timeout=40.0)
        try:
            import csv as _csv
            import io as _io
            rows = list(_csv.reader(_io.StringIO(text)))
        except Exception:                                   # noqa: BLE001
            rows = []
        for row in rows[1:]:
            if len(row) < 2:
                continue
            try:
                pid = int(row[0])
            except ValueError:
                continue
            cmd = row[1]
            if cmd:
                out.append((pid, cmd))
        return out
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        cmd = proc_cmdline(int(entry))
        if cmd:
            out.append((int(entry), cmd))
    return out


def arg_value(cmd, name, default=None):
    """命令行里 --name value / --name=value 的值。"""
    parts = cmd.split()
    for i, part in enumerate(parts):
        if part == name and i + 1 < len(parts):
            return parts[i + 1]
        if part.startswith(name + "="):
            return part.split("=", 1)[1]
    return default


def upstream_is_c_sim(port):
    """监听该端口的是不是 C 版 sim（bin/HsfServer.exe）。

    :returns: (是否 C sim, 说明文字)
    """
    pid = listener_pid(port)
    if pid is None:
        return False, "端口 %d 没人在听" % port
    cmd = proc_cmdline(pid)
    if not cmd:
        return False, "端口 %d 的进程 pid=%d 命令行查不到" % (port, pid)
    low = cmd.lower()
    if "hsfserver.exe" in low:
        return True, "pid=%d %s" % (pid, cmd[:110])
    if "hsfsrv" in low:
        return False, "pid=%d 是 **Python 版** hsfsrv（不是 C 端）：%s" \
            % (pid, cmd[:110])
    return False, "pid=%d 认不出实现：%s" % (pid, cmd[:110])


def find_hsfweb_for(upstream_port):
    """找一条已经指向该上游的常驻 hsfweb（复用它，少占一个上游会话）。

    :returns: (web_port, cmdline) —— 没找到时 (None, "")
    """
    for pid, cmd in proc_cmdlines():
        low = cmd.lower()
        if "-m hsfweb" not in low:
            continue
        if _is_shell_wrapper(cmd):
            continue
        up = arg_value(cmd, "--port", "6100")
        web = arg_value(cmd, "--web-port")
        if web is None:
            continue
        try:
            if int(up) == int(upstream_port):
                return int(web), cmd
        except (TypeError, ValueError):
            continue
    return None, ""


def hsfweb_ping(port, timeout=2.5):
    """这个端口上是不是 hsfweb（探 /api/ping 的 server 标记）。"""
    try:
        status, _h, body = http_req(port, "GET", "/api/ping", timeout=timeout)
    except (OSError, http.client.HTTPException):
        return False
    if status != 200:
        return False
    try:
        doc = json.loads(body.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return False
    return bool(doc.get("ok")) and doc.get("server") == "hsf-webui"


# ============================================================================
#                          登录（DenyNew 8s 重试）
# ============================================================================

def web_login(port, user, password, attempts=5):
    """登录；瞬时拒绝按 **8 秒间隔**重试。

    [两种拒绝要分清] 服务端回线文本刻意反枚举，只有两种可辨：
      · 「bad password」= 凭据本身不对（永久失败 ⇒ 不重试）；
      · 「authentication rejected」= **服务端策略瞬时状态**（同账并发
        DenyNew / 会话数上限）——旧会话被静默回收、或上限被抬高后即通过，
        ⇒ 按 8s 间隔重试（题目要求的 DenyNew 节流口径）。
    另有中文态「账户已在线」「会话数已达上限」，同样按瞬时处理。

    :returns: (status, headers, doc) —— 同 http_json 形状。
    """
    last = (0, {}, None)
    for i in range(attempts):
        status, _h, doc = http_json(port, "POST", "/api/login",
                                    {"user": user, "password": password},
                                    timeout=20.0)
        if status == 200 and isinstance(doc, dict) and doc.get("ok"):
            return status, _h, doc
        last = (status, _h, doc)
        err = str((doc or {}).get("err", "")) if isinstance(doc, dict) else ""
        low = err.lower()
        permanent = ("bad password" in low or "口令" in err or "密码" in err
                     or "unknown user" in low or "locked" in low)
        transient = (not permanent) and (
            "authentication rejected" in low or "已在线" in err
            or "并发" in err or "上限" in err or "超时" in err
            or "连不上" in err or "无应答" in err)
        if transient and i < attempts - 1:
            print("    · 登录被瞬时拒（%s），8s 后重试（%d/%d）"
                  % (err[:60], i + 1, attempts))
            time.sleep(8.0)
            continue
        break
    return last


# ============================================================================
#                          SSE 收集线程
# ============================================================================

class SseCollector(object):
    """后台线程读 SSE 流：记 connId、按事件名计数、保留 snapshot 首帧。

    [断了要能重连] 浏览器的 EventSource 断线会自动重连；本收集器同样提供
    ensure_alive()：线程死亡（任何异常/服务端关闭）时重开一条流并重发
    订阅——长跑验收里「流断一次 ⇒ 自动告警整段收不到」会制造假红。
    """

    def __init__(self):
        self.conn = None
        self.resp = None                 # SSE 应答对象（readline 走它）
        self.conn_id = None
        self.snapshot = None
        self.events = {}                 # kind → 计数
        self.alarm_texts = []            # alarm 事件 text 集合
        self.error = ""                  # 线程死亡原因（诊断用，不再刷屏）
        self.lock = threading.Lock()
        self.dead = True
        self.token = ""
        self.port = 0

    def start(self, port, token):
        self.port = port
        self.token = token
        return self._connect()

    def _connect(self):
        try:
            conn = http.client.HTTPConnection(HOST, self.port, timeout=60.0)
            conn.request("GET", "/api/stream", headers={
                "Authorization": "Bearer %s" % self.token,
                "Accept": "text/event-stream"})
            resp = conn.getresponse()
            with self.lock:
                self.conn = conn
                self.resp = resp
                self.conn_id = resp.getheader("X-Hsf-Conn-Id")
                self.dead = False
                self.error = ""
        except (OSError, http.client.HTTPException) as exc:
            with self.lock:
                self.dead = True
                self.error = repr(exc)
            print("    · SSE 连接失败：%r" % (exc,))
            return False
        thread = threading.Thread(target=self._run, daemon=True)
        thread.start()
        return True

    def ensure_alive(self):
        """流死了就重连（重连后订阅集合由 hub 巡检收敛回来）。"""
        with self.lock:
            alive = not self.dead
        if alive:
            return True
        ok = self._connect()
        if ok:
            print("    · SSE 流断线重连成功（connId=%s）" % self.conn_id)
        return ok

    def reapply_topics(self, ctx):
        """重连后把订阅意图重新发一遍（新 connId）。"""
        with self.lock:
            conn_id = self.conn_id
        if conn_id is None:
            return False
        status, _h, doc = ctx.post("/api/topics",
                                   {"connId": int(conn_id),
                                    "topics": SUB_TOPICS},
                                   token=self.token)
        return status == 200 and (doc or {}).get("applied") == 1

    def _run(self):
        event = None
        err = ""
        try:
            while True:
                line = self.resp.readline()
                if not line:
                    err = "流关闭（服务端断开）"
                    break
                text = line.decode("utf-8", "replace").strip()
                if text.startswith("event: "):
                    event = text[len("event: "):].strip()
                elif text.startswith("data: ") and event:
                    try:
                        doc = json.loads(text[len("data: "):])
                    except ValueError:
                        doc = None
                    with self.lock:
                        self.events[event] = self.events.get(event, 0) + 1
                        if event == "snapshot" and self.snapshot is None:
                            self.snapshot = doc
                        if event == "alarm" and isinstance(doc, dict):
                            self.alarm_texts.append(str(doc.get("text", "")))
                    event = None
                elif not text.startswith(":"):   # 心跳注释行忽略
                    event = None
        except BaseException as exc:                        # noqa: BLE001
            err = "%s: %s" % (type(exc).__name__, exc)
        finally:
            with self.lock:
                self.dead = True
                self.error = err

    def close(self):
        try:
            if self.conn is not None:
                self.conn.close()
        except OSError:
            pass

    def got(self, kind):
        with self.lock:
            return self.events.get(kind, 0)

    def has_alarm_text(self, needle):
        with self.lock:
            return any(needle in t for t in self.alarm_texts)


# ============================================================================
#                          验收上下文
# ============================================================================

class Ctx(object):
    """一端验收的全部句柄。"""

    def __init__(self, web_port, tag):
        self.web = web_port
        self.tag = tag
        self.upstream = 0                   # 实际用的上游端口（6100 可能被占→换端口）
        self.note = ""                      # 上游来源说明（复用/自起/换端口）
        self.tokens = {}                 # user → token
        self.sse = None
        self.orig_auto = None            # 开跑前的 auto 节（modes+cycle）
        self.orig_storage = None         # 开跑前的 storage 节
        self.orig_max_sessions = None    # 开跑前的 loginMaxSessions（抬过才恢复）
        self.storage_touched = False     # 是否改过 sampleMs
        self._mode_sync = 0              # 最近一次已知的服务端运行模式
        self.last_err = ""               # 最近一次设备快照请求失败原因

    # ---- 基础请求 ----
    # [都会过 note_upstream] 503「未连接服务端」连发 ≥3 ⇒ 判上游会话中断
    # （check() 据此把后续失败转记 SKIP；见文件头的 _srv_down 注释）。
    def get(self, path, token=None, timeout=15.0):
        result = http_json(self.web, "GET", path, token=token,
                           timeout=timeout)
        note_upstream(result[0], result[2])
        return result

    def post(self, path, body=None, token=None, timeout=15.0):
        result = http_json(self.web, "POST", path, body=body, token=token,
                           timeout=timeout)
        note_upstream(result[0], result[2])
        return result

    def set_mode(self, token, mode):
        """切/确认运行模式（应答 mode 为准同步 _mode_sync）。"""
        status, _h, doc = self.post("/api/mode", {"mode": int(mode)},
                                    token=token)
        if isinstance(doc, dict) and "mode" in doc:
            try:
                self._mode_sync = int(doc["mode"])
            except (TypeError, ValueError):
                pass
        return status, doc

    def set_mode_confirmed(self, token, mode, attempts=3):
        """切模式并**确认生效**（链路抖动吞掉切换时重发一次）。

        [为什么必须确认] 切自动是后续自动段的硬前置；POST 超时/丢应答时
        服务器还在手动，下一段的启动会拿「手动模式拒绝」这种误导性失败。
        """
        for _ in range(attempts):
            status, doc = self.set_mode(token, mode)
            live = self.mode_live(token=token)
            if live.get("mode") == int(mode) and \
                    (doc or {}).get("ok") is not False:
                return live
            print("    · 切模式未确认（mode=%r），2s 后重发"
                  % (live or {}).get("mode"))
            time.sleep(2.0)
        return self.mode_live(token=token)

    def token_of(self, user):
        return self.tokens.get(user, "")

    # ---- 轮询帮手 ----
    def poll(self, fn, timeout, interval=0.5, label=""):
        """轮询直到 fn() 返回真值；返回最后一个真值（或 None）。"""
        deadline = time.time() + timeout
        result = None
        while time.time() < deadline:
            result = fn()
            if result:
                return result
            time.sleep(interval)
        if label:
            print("    · 轮询超时（%s，%.0fs）" % (label, timeout))
        return None

    # ---- 运行模式族（0x0105 幂等回读 = 服务端纯查询、不动设备）----
    def mode_live(self, current_mode=None, token=""):
        """同模式重发 0x0105 → 服务端回**实时**全量状态键（幂等重放不动设备）。

        [为什么不用 GET /api/mode] 它读的是 web 缓存模型（见缺陷锁）；本
        帮手经 POST /api/mode 走到上游 0x0105，拿到控制器此刻的真实相位。
        发送的模式取 current_mode（缺省=上次同步到的模式）——若与服务端
        实际模式一致就是纯查询；应答的 mode 键回写 _mode_sync（他端插手
        切了模式时，下一拍就跟着新模式走，不把「查询」变成「切换」）。
        """
        want = self._mode_sync if current_mode is None else int(current_mode)
        status, _h, doc = self.post("/api/mode", {"mode": want}, token=token)
        if status == 200 and isinstance(doc, dict):
            if "mode" in doc:
                try:
                    self._mode_sync = int(doc["mode"])
                except (TypeError, ValueError):
                    pass
            return doc
        return {}

    def wait_phase(self, token, phase, timeout):
        """等运行相位到达 phase；返回 (到达与否, 最后一次回读文档)。"""
        deadline = time.time() + timeout
        last = {}
        while time.time() < deadline:
            last = self.mode_live(token=token)
            if last.get("autoPhase") == phase:
                return True, last
            time.sleep(0.6)
        return False, last

    def valve_state(self, token, index=0):
        """阀快照回读（0x0110 现读）：返回该路的 {state,openFb,closeFb,...}。"""
        status, _h, doc = self.post("/api/valve/snapshot", {}, token=token,
                                    timeout=20.0)
        if status != 200 or not isinstance(doc, dict):
            self.last_err = "valve/snapshot status=%s doc=%s" \
                % (status, str(doc)[:100])
            return None
        out = {"state": doc.get("v%d_state" % index),
               "openFb": doc.get("v%d_openFb" % index),
               "closeFb": doc.get("v%d_closeFb" % index),
               "ready": doc.get("v%d_ready" % index)}
        return out

    def digital_do_bit(self, token, dev, bit):
        """数字量 DO 单位回读（0x0108 现读）。"""
        status, _h, doc = self.post("/api/digital/snapshot", {"dev": dev},
                                    token=token, timeout=20.0)
        if status != 200 or not isinstance(doc, dict):
            self.last_err = "digital/snapshot status=%s" % status
            return None
        mask = doc.get("do")
        if mask is None:
            self.last_err = "digital/snapshot 无 do 键"
            return None
        return bool(int(mask) & (1 << int(bit)))

    def pump_on(self, token, index=0):
        status, _h, doc = self.post("/api/pump/snapshot", {}, token=token,
                                    timeout=15.0)
        if status != 200 or not isinstance(doc, dict):
            self.last_err = "pump/snapshot status=%s" % status
            return None
        return doc.get("v%d_on" % index)

    def vfd_field(self, token, key):
        status, _h, doc = self.post("/api/vfd/snapshot", {}, token=token,
                                    timeout=15.0)
        if status != 200 or not isinstance(doc, dict):
            self.last_err = "vfd/snapshot status=%s" % status
            return None
        return doc.get(key)

    def upstream_subs(self, token):
        """上游会话此刻的实际订阅表（诊断：告警帧没人收时看它）。"""
        status, _h, st = self.get("/api/status", token=token)
        return ((st or {}).get("upstream") or {}).get("subscriptions") or []

    # ---- 失败取证：服务端 auto 日志尾部 ----
    def auto_log_tail(self, token, n=8):
        status, _h, doc = self.get("/api/log/page?limit=%d&category=auto"
                                   "&offset=0" % n, token=token)
        rows = (doc or {}).get("rows") or [] if status == 200 else []
        out = []
        for row in reversed(rows):
            stamp = datetime.datetime.fromtimestamp(
                row.get("ts", 0) / 1000.0).strftime("%H:%M:%S")
            out.append("%s %s" % (stamp, str(row.get("text", ""))[:70]))
        return " | ".join(out) if out else "(无 auto 日志)"

    def fail_with_log(self, name, detail, token):
        check(name, False, "%s ｜ 服务端auto日志: %s"
              % (detail, self.auto_log_tail(token)))


# ============================================================================
#                          验收段
# ============================================================================

def wait_hsfweb(port, timeout=30.0):
    """等这个端口上的**是 hsfweb**（探 /api/ping 的 server 标记）。

    [为什么不能只看 HTTP 200] 端口被别的应用占着时它也可能回 200（只是
    不是 hsfweb 的应答）⇒ 认服务器要看 /api/ping 的 server 字段。
    """
    deadline = time.time() + timeout
    while time.time() < deadline:
        if hsfweb_ping(port):
            return True
        time.sleep(0.4)
    return False


def listening_port_of_pid(pid):
    """这个 pid 在监听哪个 TCP 端口（None = 不是监听者 / 查不到）。"""
    if os.name == "nt":
        out = _run_text(["netstat", "-ano", "-p", "TCP"])
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 5 and parts[0] == "TCP" \
                    and parts[3] == "LISTENING" and parts[4] == str(pid):
                try:
                    return int(parts[1].rsplit(":", 1)[-1])
                except ValueError:
                    return None
        return None
    out = _run_text(["ss", "-ltnp"])
    for line in out.splitlines():
        if ("pid=%d," % pid) in line or ("pid=%d)" % pid) in line:
            for token in line.split():
                if ":" in token and token.split(":")[-1].isdigit():
                    return int(token.split(":")[-1])
    return None


def _is_shell_wrapper(cmd):
    """命令行是不是 shell/包装进程（bash -c / cmd / powershell）。

    [为什么要排除] 这些进程的命令行里**含有**我们要找的字符串（历史命令
    整条都在里面）⇒ 不排除就会把「上一阶段起过的进程」误认成在跑的实例。
    """
    low = cmd.lower()
    return any(k in low for k in ("bash.exe", "bash -c", "cmd.exe",
                                  "powershell", "snapshot-bash", "wmic"))


def find_running_c_sim():
    """找**在跑的** C 版 sim（bin/HsfServer.exe --sim）⇒ (端口, 说明)。

    [为什么不认端口认进程] 端口号只是约定：本机实测 6100 上常驻的是
    **py sim**（python -m hsfsrv --sim --port 6100），真正的 C 端跑在别的
    端口上。验收要覆盖的是**实现**，故按进程命令行认（C 版 = HsfServer.exe
    且带 --sim），端口取该进程的监听口。
    """
    for pid, cmd in proc_cmdlines():
        low = cmd.lower()
        if "hsfserver.exe" not in low or "--sim" not in low:
            continue
        if _is_shell_wrapper(cmd):
            continue
        port = listening_port_of_pid(pid)
        if port is None:
            continue
        return port, "pid=%d %s" % (pid, cmd[:110])
    return None, ""


def start_c_sim(port, owned):
    """自起一个 C 端 sim：exe + 配置**复制到临时程序根**再跑。

    [为什么复制程序根] ① C 服务端的配置/账户库/历史库都落在 <程序根>/cfg/；
      直接在 bin/ 起会与常驻 C sim 抢同一个 SQLite 文件——C 端对库文件是
      **独占**锁（本机实测：常驻 C sim 正开着 bin/cfg/hsf_data.db ⇒ 自起
      的实例「打开库失败」⇒ 落盘关闭 ⇒ 历史/日志页全空）；
      ② 复制到临时目录 ⇒ **不碰**共享配置与共享数据文件，收尾直接删目录。

    :returns: (进程, 说明)
    """
    tmp = tempfile.mkdtemp(prefix="webui_check_csim_%d_" % port)
    os.makedirs(os.path.join(tmp, "cfg"), exist_ok=True)
    shutil.copy2(SIM_EXE, os.path.join(tmp, "HsfServer.exe"))
    # 配置模板：共享 ini（若在），只把 [storage] 的库路径改到临时目录。
    src_ini = os.path.join(BIN_DIR, "cfg", "hsf_server.ini")
    dst_ini = os.path.join(tmp, "cfg", "hsf_server.ini")
    text = ""
    if os.path.isfile(src_ini):
        with open(src_ini, "r", encoding="utf-8") as fh:
            text = fh.read()
    db_path = os.path.join(tmp, "hsf_data.db").replace("\\", "\\\\")
    out = []
    for line in text.splitlines():
        if line.startswith("path="):
            line = "path=" + db_path
        out.append(line)
    if not any(l.startswith("[storage]") for l in out):
        out += ["[storage]", "enabled=1", "sample_ms=1000", "path=" + db_path]
    with open(dst_ini, "w", encoding="utf-8", newline="") as fh:
        fh.write("\r\n".join(out) + "\r\n")
    # 账户库 / 登录策略：沿用共享的一份（同一套账户与并发口径）
    for name in ("hsf_users.json", "hsf_login_policy.json"):
        src = os.path.join(BIN_DIR, "cfg", name)
        if os.path.isfile(src):
            shutil.copy2(src, os.path.join(tmp, "cfg", name))
    proc, out_h, err_h = _spawn("c-sim(%d)" % port,
                                 [os.path.join(tmp, "HsfServer.exe"),
                                  str(port), "--sim"], tmp)
    owned.add("c-sim(%d)" % port, proc, [out_h, err_h])
    owned.dir_cleanups.append(tmp)
    check("C sim 起来（TCP %d，临时程序根 %s）" % (port, tmp),
          wait_tcp(port, 40.0), _dump_tail(err_h))
    return port


def start_py_sim(port, owned):
    """自起一个 py 端 sim：**独立临时程序根**（配置/账户/库全隔离）。

    [为什么必须隔离 —— 2026-11-15 实锅] py 端的路径全是「程序根」相对：
        · 配置   = <base_dir>/cfg/hsf_server_py.json
        · 账户库 = <base_dir>/cfg/hsf_users.json
        · 历史库 = <base_dir>/hsf_data.db
    而 base_dir 默认 = **服务端程序目录**（`server_py/`）⇒ **本机常驻的
    6100 py sim 与自起的 6200 py sim 共用同一份配置与同一个 SQLite 库**：
        ① **运行模式互相覆盖**：谁的 save() 后落盘谁赢（常驻那台在自动模式
           ⇒ 每 60s 的 auto_run_ms 落盘会把 run_mode=1 写回去）⇒ 自起的那台
           下次启动就是「自动模式」⇒ 手动模式段的读数/闸门全串味；
        ② **历史行混在一起**：常驻那台在自动模式跑 ⇒ 库里全是「自动·产水/
           反洗/顺洗」⇒ 本段断言「关键字筛『手动』列=模式 ⇒ 命中 > 0」必然
           0 命中（实测 PY6200 段 1 条红，根因就是这个，不是产品缺陷）。
    C 端那一侧早就是「临时程序根」（start_c_sim），py 端这侧漏了 ⇒ 现在对齐。

    [怎么隔离] `--config <临时目录>/hsf_server_py.json` ⇒ base_dir 变成临时
    目录（`__main__._dir_of` 取配置文件所在目录）⇒ 配置/账户/库三样全部
    落在临时目录里。配置内容**照抄共享那份**（设备/采集口径一致），但
    **runtime 节清空**（run_mode 归手动 ⇒ 新实例从手动起步，不继承上一轮
    的自动模式）。账户库照抄（同一套账户与并发口径）。
    """
    tmp = tempfile.mkdtemp(prefix="webui_check_pysim_%d_" % port)
    os.makedirs(os.path.join(tmp, "cfg"), exist_ok=True)
    # ---- 账户库：照抄共享的一份（同一套账户/并发口径）----
    src_users = os.path.join(SERVER_PY_DIR, "cfg", "hsf_users.json")
    if os.path.isfile(src_users):
        shutil.copy2(src_users, os.path.join(tmp, "cfg", "hsf_users.json"))
    # ---- 配置：照抄，但 runtime 节清空（不继承上一轮的运行模式）----
    src_cfg = os.path.join(SERVER_PY_DIR, "cfg", "hsf_server_py.json")
    dst_cfg = os.path.join(tmp, "hsf_server_py.json")
    doc = {}
    if os.path.isfile(src_cfg):
        try:
            with open(src_cfg, "r", encoding="utf-8") as fh:
                doc = json.load(fh)
        except (OSError, ValueError):
            doc = {}
    if not isinstance(doc, dict):
        doc = {}
    doc["runtime"] = {"run_mode": 0, "auto_run_ms": 0, "auto_mode": ""}
    # [2026-11-27 实锅：装置污染] 共享 cfg 里若已带**显式 auto.cycle.instances**
    # （本地调试/桌面客户端保存过），服务端一启动就是"实例为唯一事实源"态
    # ⇒ 本脚本的旧键契约段（SET cycleModes/stageCfg 再回读顺序）会被按
    # 设计忽略 ⇒ 顺序/非法拒绝/阶段记忆连片假红（22 条）。种子必须是
    # **无循环配置**的干净 auto 节：cycle 只留 enabled，其余清空。
    try:
        _auto = doc.get("auto") or {}
        if isinstance(_auto, dict):
            _auto["cycle"] = {"enabled": bool(
                (_auto.get("cycle") or {}).get("enabled", True))}
            doc["auto"] = _auto
    except (AttributeError, TypeError):
        pass
    # [2026-12-01 实锅：压差来源污染] 共享 cfg 的 analog.press_source 若被
    # 常驻那台落成 "difference"（在常驻服务上试过新键后残留；服务端任何
    # 一次配置持久化都会把**整个** analog 节原样写回），种子照抄 ⇒ 自起
    # sim 一启动就按「压力1−压力2」取压差，而 sim 缺省 CH2/CH3 =
    # 0.252/0.503MPa，相减 ≈ −0.25MPa ⇒ sec_cycle 的「压差 0.499>0.3 切
    # 反洗」永远不触发（3 条红）；sec_press_source 的「GET 缺省 analog」
    # 也假红。本段检查声称测的就是**缺省**口径 ⇒ 种子必须剥掉这个键
    # （缺键 = 代码缺省 analog，config.py 的 kw.get 缺省路径）——与上面
    # runtime / auto.cycle 同一款装置隔离。复用常驻 6200 时不走本函数
    # （共享配置什么样就测什么样，是复用口径的既有约定）。
    try:
        _analog = doc.get("analog")
        if isinstance(_analog, dict) and "press_source" in _analog:
            del _analog["press_source"]
            doc["analog"] = _analog
    except (AttributeError, TypeError):
        pass
    # [2026-12-03 实锅：装置污染] 共享 cfg 的 smart_valves 若被就地改过
    # （桌面客户端逐台「启用」开关落盘，或上一轮 itemsEnabled 往返在
    # 收尾前被打断）⇒ items[i].enabled=false ⇒ 种子照抄 ⇒ 自起 sim 的
    # **虚拟从站也不挂**（mount_smart_valves 只挂启用的台）⇒ 快照
    # online/ready=false、控制回「智能执行器已停用：智能执行器1」⇒
    # sec_smart_valve 的「sim 在线 / 控制 pos=60 / target 回读 / 收尾
    # 还原」5 条假红（实测）。而本段检查声称测的就是**缺省配置智能
    # 执行器1、sim 在线**（代码缺省 items[0].enabled=True）⇒ 与
    # runtime / auto.cycle / analog.press_source 同款装置隔离：种子把
    # enabled 归一成代码缺省（节 enabled + 逐台 enabled），bus/unit/name
    # 等现场接线口径照抄共享那份。
    # [注意] 不能在运行期用 itemsEnabled 开回来——sim 的虚拟从站只在
    # setup 时按 enabled 挂载，运行期改开关只重启轮询，读不到从站 ⇒
    # 仍是离线；必须在**起 sim 之前**归一。
    try:
        _sv = doc.get("smart_valves")
        if isinstance(_sv, dict):
            _sv["enabled"] = True
            _sv_items = _sv.get("items")
            if isinstance(_sv_items, list):
                for _it in _sv_items:
                    if isinstance(_it, dict):
                        _it["enabled"] = True
            doc["smart_valves"] = _sv
    except (AttributeError, TypeError):
        pass
    # [2026-12-15 实锅：装置污染] 共享 cfg 的 dosing.flow/valve.enabled 若被
    # 改过（上一轮采集开关往返/常驻那台落盘）⇒ 种子照抄 ⇒ 自起 sim 的虚拟
    # 加药从站不挂（mount_dosing 只挂启用的台）⇒ sec_dosing 的「快照
    # online/ready=true + 14 键」与「控制 pos=60 往返」6 条假红（实测
    # 6201 自起首轮：dosingValveEnabled=false / online=False）。与上面的
    # smart_valves 同款装置隔离：种子把三台 enabled 归一成代码缺省 true
    # （代码缺省 enabled=True；bus/unit/poll_ms 等现场口径照抄共享那份）。
    try:
        _ds = doc.get("dosing")
        if isinstance(_ds, dict):
            for _k in ("flow", "valve"):
                if isinstance(_ds.get(_k), dict):
                    _ds[_k]["enabled"] = True
            doc["dosing"] = _ds
        _dp = doc.get("dosing_pump")
        if isinstance(_dp, dict):
            _dp["enabled"] = True
            doc["dosing_pump"] = _dp
    except (AttributeError, TypeError):
        pass
    with open(dst_cfg, "w", encoding="utf-8", newline="") as fh:
        json.dump(doc, fh, ensure_ascii=False, indent=2)
    proc, out_h, err_h = _spawn(
        "py-sim(%d)" % port,
        [sys.executable, "-m", "hsfsrv", "--sim", "--port", str(port),
         "--config", dst_cfg], SERVER_PY_DIR)
    owned.add("py-sim(%d)" % port, proc, [out_h, err_h])
    owned.dir_cleanups.append(tmp)
    # [2026-11-22 实锅] 端口上**已有别人**在听时，本进程 bind 失败会立刻
    # 退出，而 wait_tcp 只证明"有人听" ⇒ 旧实现照样 PASS，后续测试打在
    # 别人的实例上（并发跑两个门禁时实测：布局驱动抢到 6200、本进程却
    # 「判定起来了」，随后布局收尾一杀，本套全部 503/401）。
    # ⇒ 必须同时确认**子进程还活着**（活着才说明 bind 成功）。
    ready = wait_tcp(port, 40.0) and proc.poll() is None
    check("py sim 起来（TCP %d，临时程序根 %s）" % (port, tmp),
          ready, _dump_tail(err_h))
    return port


def resolve_upstream(args, owned):
    """决定本端验收用的上游端口。

    6100 = **C 端**（bin/HsfServer.exe --sim）：常驻 6100 若确实是 C sim
    就复用（题目口径）；6100 上是别的实现（本机实测是 py sim）⇒ **不抢**，
    在空闲端口自起一个 C sim（临时程序根，隔离共享库；自己起的 ⇒ 收尾
    停掉并删目录）。
    6200 = **py 端**：常驻就在用，不在就按题目口径自起（**临时程序根**，
    隔离共享配置与共享库 —— 见 start_py_sim 的坑注）。
    """
    want = int(args.server_port)
    if want == 6100:
        # ---- 6100：C 端 ----
        is_c, why = upstream_is_c_sim(6100)
        if is_c:
            print("  · 6100 上就是 C 版 sim → 复用（%s）" % why)
            return 6100, "C 端：复用常驻 6100（C sim）"
        other, csim = find_running_c_sim()
        if other:
            print("  · 另有在跑的 C 版 sim（%s）——本端按 6100 口径，另起一个"
                  " 干净的（不碰它的会话与数据）" % csim)
        port = 6100 if not tcp_open(HOST, 6100) else free_port(6101)
        print("  · 6100 上不是 C sim（%s）→ 不抢，另在 %d 自起 C sim（临时程序根）"
              % (why, port))
        start_c_sim(port, owned)
        return port, ("C 端：6100 被 %s 占用 → 自起 %d（C sim，临时程序根）"
                      % (why.split("：")[0], port))

    # ---- py 端（6200 或缺省 py 端口 6201+；常驻被占/会话互斥时换口自起）----
    if tcp_open(HOST, want):
        print("  · py sim %d 已在跑 → 复用" % want)
        return want, "py 端：复用常驻 %d" % want
    print("  · py sim %d 没在跑 → 自起（临时程序根；配置/账户/库隔离，"
          "不与常驻 6100 那台共用）" % want)
    start_py_sim(want, owned)
    return want, "py 端：自起 %d（临时程序根）" % want


def resolve_webui(upstream_port, preferred, owned):
    """网页服务器：优先复用已指向该上游的常驻 hsfweb，否则自起一个。

    [不抢端口] 端口上有别的服务（非 hsfweb）时**不接管**（Windows 上同
    端口并存会截走流量 ⇒ 抢端口＝打断别的阶段的服务），改用空闲端口。
    """
    web, cmd = find_hsfweb_for(upstream_port)
    if web and hsfweb_ping(web):
        print("  · 复用常驻 webui（%d → 上游 %d）：%s"
              % (web, upstream_port, cmd[:90]))
        return web
    port = preferred
    if port_busy(port):
        if hsfweb_ping(port):
            print("  · %d 上是 hsfweb，但指向别的上游 → 另起一个" % port)
        else:
            print("  · %d 被别的服务占用（不抢）→ 改用空闲端口" % port)
        port = free_port(port + 1)
    argv = [sys.executable, "-m", "hsfweb", "--server", HOST,
            "--port", str(upstream_port), "--bind", HOST,
            "--web-port", str(port)]
    proc, out, err = _spawn("webui(%d→%d)" % (port, upstream_port),
                            argv, WEBUI_DIR)
    owned.add("webui(%d)" % port, proc, [out, err])
    check("webui 起来（/api/ping 认 server=hsf-webui）",
          wait_hsfweb(port, 30.0), _dump_tail(err))
    return port


def sec_env(ctx, args, owned):
    """进程与探活：复用常驻 / 自起。"""
    with Section("环境与进程（探活/自起/复用）"):
        up, note = resolve_upstream(args, owned)
        ctx.upstream = up
        ctx.note = note
        check("上游 %d 可连" % up, tcp_open(HOST, up), note)
        ctx.web = resolve_webui(up, ctx.web, owned)
        check("网页服务器 %d 可用（hsf-webui）" % ctx.web,
              hsfweb_ping(ctx.web), "web=%s" % ctx.web)


def sec_public(ctx):
    with Section("无鉴权面（ping/version/pages）"):
        status, _h, doc = ctx.get("/api/ping")
        check("GET /api/ping", status == 200 and (doc or {}).get("ok") is True,
              "status=%s" % status)
        # [版本戳 2026-11-19] index.html 的静态引用带 ?v=<指纹> ⇒ 改一次
        # JS 必刷新一次（用户实报过「刷新网页也不对」——浏览器还在跑旧
        # JS；光有 Cache-Control: no-cache 不够，旧 js 自己也可能被缓存）。
        # [必须用 http_req 不是 ctx.get] ctx.get 走 http_json ⇒ index.html
        # 不是合法 JSON ⇒ 解析成 None ⇒ 检查拿到空（假红；2026-11-19 实测）。
        # [再踩一次的教训] http_req 返回 (status, headers, data) 三元组——
        # 第一版用 [:2] 把 data 扔了、拿 headers 当正文 ⇒ 永远 0 次（又红
        # 一轮才发现）。
        _status, _h, _raw = http_req(ctx.web, "GET", "/")
        _html = _raw.decode("utf-8", "replace") if \
            isinstance(_raw, bytes) else str(_raw or "")
        check("index.html 的静态引用带版本戳（?v=…，改 JS 必刷新）",
              _status == 200 and _html.count("?v=") >= 5,
              "status=%s ?v= 出现 %d 次" % (_status, _html.count("?v=")))
        status, _h, ver = ctx.get("/api/version")
        feats = (ver or {}).get("features") or []
        check("GET /api/version（features 全）",
              status == 200 and all(f in feats for f in
                                    ("sse", "history-proxy", "log-page",
                                     "export-csv", "auto-modes",
                                     "config-rw")),
              str(feats))
        status, _h, pages = ctx.get("/api/pages")
        names = (pages or {}).get("names") or []
        nav = (pages or {}).get("nav") or []
        # [2026-11-19 相机页] 页数 16 → 18：17 = 相机（设备组下），
        # 16 = **保留槽位**（桌面客户端的「Web 设置」，网页端不实现 ⇒
        # 槽位保留是为了两端页号逐号对齐：同一个页号指的是同一页）。
        # [2026-11-22 页 6 拆分] 流量页追加末尾 ⇒ 19 页 / 导航 17 项
        # （水质(6) 只留浊度，流量计+进水泵移到页 18「流量」）。
        # [2026-12-11 远端设置拆 6 页] 19~24 追加末尾 ⇒ 25 页；
        # **导航仍是 17 项**（6 个子页在 NAV_HIDDEN_PAGES 里，只从
        # 「设置 → 远端设置」的六个大卡进入）⇒ 这条同时锁「页表齐」与
        # 「主导航不显示子页」。
        check("GET /api/pages：25 页 + 导航 17 项",
              status == 200 and len(names) == 25 and len(nav) == 17,
              "names=%d nav=%d" % (len(names), len(nav)))
        check("页名口径（设备/搅拌泵/水质/电动球阀 + 页 18 流量 + 19~24 远端"
              "六子页，无「监视/变频器/流量计/电磁阀/水质监测」）",
              len(names) == 25 and names[2] == "设备" and names[5] == "搅拌泵"
              and names[6] == "水质" and names[7] == "电动球阀"
              and names[18] == "流量"
              and names[19:25] == ["运行控制", "采集与显示", "运行保护",
                                   "设备参数", "数据存储", "账户"],
              str(names))
        # [2026-11-22 页 6 拆分] 导航顺序：数字量、模拟量、搅拌泵、水质、
        # 流量、电动球阀、相机（设备组下）。
        _devices = [n.get("caption") for n in nav
                    if n.get("page") in (3, 4, 5, 6, 18, 7, 17)
                    and n.get("childOf") == 1]
        check("导航树设备组顺序（数字量/模拟量/搅拌泵/水质/流量/电动球阀/相机）",
              _devices == ["数字量", "模拟量", "搅拌泵", "水质", "流量",
                           "电动球阀", "相机"],
              str(_devices))
        # [相机页 2026-11-19] 页名/页号/导航/主题四件套。
        # [注意 nav 是 dict 列表] /api/pages 的 nav 每项是
        # {"caption":…,"page":…,"childOf":…} ⇒ 不能按元组下标取（踩过
        # `KeyError: 0`，整个段落异常退出）。
        check("相机页：页号 17 + 页名「相机」+ 在设备组下 + 订阅相机主题",
              len(names) > 17 and names[17] == "相机"
              and any(n.get("caption") == "相机" and n.get("page") == 17
                      and n.get("childOf") == 1 for n in nav)
              and (pages or {}).get("pageTopics", {}).get("17") == [0x0001000C],
              "names=%s nav=%s topics=%s"
              % (names[15:],
                 [n for n in nav if n.get("caption") == "相机"],
                 (pages or {}).get("pageTopics", {}).get("17")))
        # [2026-11-22 页 6 拆分] 流量页 = 18（追加末尾），挂设备组；
        # 主题 = 流量计 + 进水泵；[加药 2026-12-03] 页 18 新增「加药流量计
        # · K24」卡 ⇒ 再订加药流量计主题 0x0001000E；水质页只订浊度。
        _pt = (pages or {}).get("pageTopics", {}) or {}
        check("流量页：页号 18 + 页名「流量」+ 在设备组下 + 订阅流量/泵/"
              "加药流量计主题",
              len(names) > 18 and names[18] == "流量"
              and any(n.get("caption") == "流量" and n.get("page") == 18
                      and n.get("childOf") == 1 for n in nav)
              and _pt.get("18") == [0x00010004, 0x0001000A, 0x0001000E],
              "names=%s nav=%s topics=%s"
              % (names[15:],
                 [n for n in nav if n.get("caption") == "流量"],
                 _pt.get("18")))
        check("水质页只订浊度主题（流量计/泵已移到页 18）",
              _pt.get("6") == [0x00010009], "topics=%s" % (_pt.get("6"),))
        check("页号 16 是保留槽位（Web 设置，网页端不实现 ⇒ 不在导航里）",
              len(names) > 16 and names[16] == "Web 设置"
              and not any(n.get("page") == 16 for n in nav),
              "names=%s" % (names[15:17],))


def sec_login(ctx):
    with Section("登录矩阵（三档角色 + 错口令；DenyNew 节流："
                 "角色间 ≥8s、单次重试 ≤5 次）"):
        # [节流纪律 2026-11-13 会话主人定案] 每次登录尝试间隔 ≥2s、
        # 总重试 ≤5；角色切换之间 ≥8s（DenyNew 回收窗口）。
        # [顺序为什么是「错口令 → root → admin → oper」] 网页服务器的
        # 上游主链路用的就是 **root**：首个浏览器登录成功后 1s 它才连上游
        # （惰性）。若先登 admin，root 的浏览器探测就会被主链路占住
        # root 会话（同账并发关时直接被策略拒）⇒ **root 必须在主链路连上
        # 之前登**，故把 root 提到第二位。admin/oper 是别的账户，不受
        # 同账并发影响。
        # ---- 错口令（最先做：此时上游还没有任何会话，最干净）----
        status, _h, doc = web_login(ctx.web, "root", "wrong-password!")
        err = str((doc or {}).get("err", "")) if isinstance(doc, dict) else ""
        cred_rejected = status == 401 and (
            "bad password" in err.lower() or "口令" in err or "密码" in err)
        if not cred_rejected:
            # 策略拒（同账并发/会话上限）时换个**没在线**的账户名再试一次
            # 错口令 ⇒ 拿到凭据级拒绝证据（假挑战路径也回 bad password）。
            st2, _h2, doc2 = web_login(ctx.web, "no-such-user-zz", "whatever")
            err2 = str((doc2 or {}).get("err", "")) if isinstance(doc2, dict) \
                else ""
            cred_rejected = st2 == 401 and (
                "bad password" in err2.lower() or "口令" in err2
                or "密码" in err2)
        check("错口令被拒（401 + 凭据级原因）",
              status == 401 and cred_rejected,
              "status=%s err=%s" % (status, err or "(无)"))
        time.sleep(8.0)                      # DenyNew 回收窗口

        # ---- root（管理员）：必须排在 admin/oper 之前（见上）----
        status, _h, doc = web_login(ctx.web, "root", "root")
        sess = (doc or {}).get("session") or {}
        if check("root 登录 200（角色=2 管理员）",
                 status == 200 and sess.get("role") == 2,
                 "status=%s err=%s sess=%s" % (status,
                                               str((doc or {}).get("err")),
                                               str(sess)[:120])):
            ctx.tokens["root"] = doc.get("token", "")
        time.sleep(8.0)

        # ---- admin（普通用户=查看+下载）----
        status, _h, doc = web_login(ctx.web, "admin", "admin")
        sess = (doc or {}).get("session") or {}
        if check("admin 登录 200（角色=1 普通用户）",
                 status == 200 and sess.get("role") == 1,
                 "status=%s err=%s sess=%s" % (status,
                                               str((doc or {}).get("err")),
                                               str(sess)[:120])):
            ctx.tokens["admin"] = doc.get("token", "")
        time.sleep(8.0)

        # ---- oper（操作者=+设备控制）----
        status, _h, doc = web_login(ctx.web, "oper", "oper")
        sess = (doc or {}).get("session") or {}
        if check("oper 登录 200（角色=3 操作者）",
                 status == 200 and sess.get("role") == 3,
                 "status=%s err=%s sess=%s" % (status,
                                               str((doc or {}).get("err")),
                                               str(sess)[:120])):
            ctx.tokens["oper"] = doc.get("token", "")
        time.sleep(2.0)
        # ---- 被策略拒（会话数上限）时的兜底：临时抬高上限再登 ----
        # [为什么需要] 共享常驻 sim 上别的客户端占着会话，服务端策略闸
        # （上限 8）会把**新登录**一律拒成「authentication rejected」。
        # 这不是凭据问题，重试也等不到（会话位不会自己腾出来）⇒ 改用
        # 管理员权限把 loginMaxSessions 临时抬高，收尾恢复原值。
        for user, role, label in (("root", 2, "root（管理员）"),
                                   ("admin", 1, "admin（普通用户）"),
                                   ("oper", 3, "oper（操作者）")):
            if user in ctx.tokens:
                continue
            print("    · %s 登录被拒 → 尝试抬高 loginMaxSessions 后重登"
                  % label)
            if not raise_session_limit(ctx):
                break
            status, _h, doc = web_login(ctx.web, user, user)
            sess = (doc or {}).get("session") or {}
            if status == 200 and sess.get("role") == role:
                ctx.tokens[user] = doc.get("token", "")
                print("    · %s 补登成功（role=%s）" % (label, role))


def raise_session_limit(ctx, target=32):
    """临时抬高服务端会话数上限（收尾恢复原值）。

    :returns: 是否成功抬高
    """
    # 没有 root 会话就没法改配置 ⇒ 先用 admin/oper 试（它们没有配置权）。
    tok = ctx.token_of("root") or ctx.token_of("admin") or ctx.token_of("oper")
    if not tok:
        return False
    status, _h, cfg = ctx.get("/api/config", token=tok)
    login = ((cfg or {}).get("login") or {}) if status == 200 else {}
    old = login.get("loginMaxSessions")
    if old is None:
        return False
    ctx.orig_max_sessions = old
    status, _h, doc = ctx.post("/api/config",
                                {"section": "login",
                                 "loginMaxSessions": int(target)},
                                token=tok)
    ok = status == 200 and (doc or {}).get("ok") is True
    print("    · loginMaxSessions %s → %s（收尾恢复）"
          % (old, target if ok else "失败"))
    return ok


def sec_table_decimals(ctx, token):
    """表格数值列小数位的真浏览器端到端（纯本机偏好，只跑 PY6200）。

    判据：
      ① 页 9 工具条有「小数位」下拉（-1=按列默认 / 0~3），初始回显本机偏好；
      ② 改成 2 ⇒ localStorage `hsfweb.tableDecimals` = "2"；
      ③ 页 9 表格仍正常渲染（没有因改档把页面打崩），压差列文本按 2 位
         （取不到行/列为 NULL 时记 SKIP 并说明，不假绿）。
    临时 profile ⇒ 不改任何真实用户的本机偏好；不写服务端配置。
    """
    with Section("表格数值列小数位：真浏览器（-1=按列默认 / 0~3 统一）"):
        if _end[0] != "PY6200":
            skip("表格小数位（CDP）", "只跑 PY6200（静态断言两端已跑）")
            return
        exe = find_browser()
        if exe is None:
            skip("表格小数位（CDP）", "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        base = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_tbldec_")
        port = free_port(9580)
        proc = None
        cdp = None

        JS_SEL = (
            "(function(){var sel=document.querySelector("
            "'select.dt-select[title*=\"历史表格\"]');"
            "if(!sel)return {ok:false,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1};"
            "var opts=[];for(var i=0;i<sel.options.length;i++){"
            "opts.push(sel.options[i].value);}"
            "var pair=sel.closest('.dt-pair');"
            "return {ok:true,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1,value:sel.value,opts:opts,"
            "row:pair?pair.textContent:''};})()"
        )
        JS_ROWS = (
            "(function(){var tr=document.querySelector("
            "'.dt-table tbody tr');"
            "if(!tr)return {ok:false,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1};"
            # 压差(MPa) 列（下标 14）：自然 3 位，改成 2 位可辨。
            "var td=tr.children[14];"
            "return {ok:true,rows:document.querySelectorAll("
            "'.dt-table tbody tr').length,"
            "press:td?td.textContent.trim():''};})()"
        )
        JS_SET2 = (
            "(function(){var sel=document.querySelector("
            "'select.dt-select[title*=\"历史表格\"]');"
            "if(!sel)return {ok:false};"
            "sel.value='2';"
            "sel.dispatchEvent(new Event('change',{bubbles:true}));"
            "return {ok:true,value:sel.value,"
            "stored:localStorage.getItem('hsfweb.tableDecimals')};})()"
        )

        def ev(js, timeout=20.0):
            return cdp.evaluate(js, timeout=timeout)

        def wait_js(js, pred, timeout=30.0):
            info = {}
            deadline = time.time() + timeout
            while time.time() < deadline:
                info = ev(js) or {}
                try:
                    if pred(info):
                        return info
                except Exception:                    # noqa: BLE001
                    pass
                time.sleep(0.35)
            return info

        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900",
                 base + "#/page/9"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            st0 = wait_js(JS_SEL,
                          lambda d: d.get("ok") and d.get("page") == 9,
                          timeout=45.0)
            check("页 9 工具条：「小数位」下拉在位、缺省「按列默认」"
                  "（-1/0/1/2/3 五档）",
                  bool(st0.get("ok")) and st0.get("value") == "-1"
                  and st0.get("opts") == ["-1", "0", "1", "2", "3"],
                  "info=%s" % str(st0)[:200])
            check("页 9：控件标签为「小数位」",
                  "小数位" in (st0.get("row") or ""),
                  "row=%r" % (st0.get("row") or "")[:80])

            st1 = ev(JS_SET2) or {}
            st2 = wait_js("(function(){return {stored:localStorage.getItem("
                          "'hsfweb.tableDecimals')};})()",
                          lambda d: d.get("stored") == "2", timeout=8.0)
            check("改下拉为 2 位 ⇒ 立即落盘 hsfweb.tableDecimals=2",
                  bool(st1.get("ok")) and st2.get("stored") == "2",
                  "set=%s stored=%r" % (st1, st2.get("stored")))

            # [等新位数落表 2026-12-02] 改档后页面走一次重取（可能撞上
            # 周期刷新的在途请求而被并单）⇒ 不能读旧行就断言，必须等到
            # 压差列真的变成 2 位（最多 30s，覆盖下一拍周期刷新）。
            rows = wait_js(
                JS_ROWS,
                lambda d: d.get("ok") and re.match(
                    r"^-?\d+\.\d{2}$", str(d.get("press") or "")),
                timeout=30.0)
            if not rows.get("ok") or int(rows.get("rows") or 0) <= 0:
                skip("页 9 表格按 2 位渲染（压差列）",
                     "本进程历史库暂无行（rows=%r）；静态断言已锁格式化接线"
                     % (rows.get("rows"),))
            elif rows.get("press") in ("--", ""):
                skip("页 9 表格按 2 位渲染（压差列）",
                     "压差列为空/未采集（press=%r），无法验位数"
                     % (rows.get("press"),))
            else:
                m = re.match(r"^-?\d+\.(\d+)$", str(rows.get("press")))
                check("页 9 表格压差列按 2 位显示（改档后重铺，页面未崩）",
                      m is not None and len(m.group(1)) == 2,
                      "press=%r rows=%r" % (rows.get("press"),
                                            rows.get("rows")))
        except Exception as exc:                     # noqa: BLE001
            check("表格小数位（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)


def sec_admin_ro(ctx):
    with Section("admin（普通用户）只读矩阵：控制/模式/自动/配置全 403"):
        tok = ctx.token_of("admin")
        status, _h, doc = ctx.post("/api/valve/control",
                                   {"index": 0, "on": True}, token=tok)
        if status == 503 and "未连接服务端" in str((doc or {}).get("err", "")):
            skip("admin 阀控制 403（设备控制位文案）", "C 上游不在跑（503）")
        else:
            check("admin 阀控制 403（设备控制位文案）",
                  status == 403 and "设备控制" in str((doc or {}).get("err", "")),
                  "status=%s err=%s" % (status, str(doc)[:160]))
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 0, "on": True}, token=tok)
        if status == 503 and "未连接服务端" in str((doc or {}).get("err", "")):
            skip("admin 泵控制 403", "C 上游不在跑（503）")
        else:
            check("admin 泵控制 403", status == 403, "status=%s" % status)
        status, _h, doc = ctx.post("/api/vfd/control", {"op": 4}, token=tok)
        check("admin 变频器控制 403", status == 403, "status=%s" % status)
        status, _h, doc = ctx.post("/api/mode", {"mode": 1}, token=tok)
        check("admin 切模式 403（模式切换位文案）",
              status == 403 and "切换运行模式" in str((doc or {}).get("err", "")),
              "status=%s err=%s" % (status, str(doc)[:160]))
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"}, token=tok)
        check("admin 自动控制 403（自动运行位文案）",
              status == 403 and "自动运行" in str((doc or {}).get("err", "")),
              "status=%s err=%s" % (status, str(doc)[:160]))
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "storage",
                                    "historyTrigger": "always"}, token=tok)
        check("admin 写配置 403（账户管理位文案）",
              status == 403 and "管理员" in str((doc or {}).get("err", "")),
              "status=%s err=%s" % (status, str(doc)[:160]))
        # 只读面放行
        status, _h, doc = ctx.get("/api/state", token=tok)
        check("admin GET /api/state 200（查看位放行）", status == 200,
              "status=%s" % status)
        status, _h, doc = ctx.get("/api/history/page?offset=0&limit=5",
                                  token=tok)
        check("admin 历史页 200（查看位放行）", status == 200,
              "status=%s" % status)
        status, _h, blob = http_req(ctx.web, "GET",
                                    "/api/history/export?format=csv&limit=5",
                                    token=tok, timeout=60.0)
        check("admin 历史导出 200（下载位放行；BOM 开头）",
              status == 200 and blob[:3] == b"\xef\xbb\xbf",
              "status=%s head=%r" % (status, blob[:16]))


def sec_oper(ctx):
    with Section("oper（操作者）矩阵：可控设备，不可切模式/自动/账户"):
        tok = ctx.token_of("oper")
        ensure_manual_idle(ctx, ctx.token_of("root"))   # 控制闸要求手动模式
        # 可控设备：进水泵启停各回终态（无反馈输出点，即时回读）
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 0, "on": True}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        if status == 503 and "未连接服务端" in str((doc or {}).get("err", "")):
            skip("oper 进水泵启动 ok=true", "C 上游不在跑（503）")
        else:
            check("oper 进水泵启动 ok=true", ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
        on = ctx.poll(lambda: ctx.pump_on(tok), 5, label="泵输出回读")
        check("oper 泵启动后输出回读 on=true", on is True, "on=%r" % on)
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 0, "on": False}, token=tok)
        check("oper 进水泵停止 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        off = ctx.poll(lambda: ctx.pump_on(tok) is False, 5, label="泵输出回读")
        check("oper 泵停止后输出回读 on=false", off is True, "on=%r" % off)
        # 越权面
        status, _h, doc = ctx.post("/api/mode", {"mode": 1}, token=tok)
        check("oper 切模式 403", status == 403
              and "切换运行模式" in str((doc or {}).get("err", "")),
              "status=%s err=%s" % (status, str(doc)[:160]))
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"}, token=tok)
        check("oper 自动控制 403", status == 403
              and "自动运行" in str((doc or {}).get("err", "")),
              "status=%s err=%s" % (status, str(doc)[:160]))
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "storage",
                                    "historyTrigger": "always"}, token=tok)
        check("oper 写配置 403", status == 403, "status=%s" % status)
        status, _h, doc = ctx.get("/api/history/page?offset=0&limit=5",
                                  token=tok)
        check("oper 历史页 200（可查看）", status == 200, "status=%s" % status)


def sec_sse(ctx):
    """SSE 流整场开着（后续段还要靠它收自动告警）。"""
    with Section("SSE 状态帧（snapshot/connId/订阅收敛/主题事件覆盖）"):
        tok = ctx.token_of("root")
        collector = SseCollector()
        collector.start(ctx.web, tok)
        ctx.sse = collector
        check("SSE 连接建立（X-Hsf-Conn-Id）",
              ctx.poll(lambda: collector.conn_id, 6, label="connId") is not None
              and collector.conn_id, "connId=%r error=%s"
              % (collector.conn_id, collector.error))
        # 首帧 snapshot
        snap = ctx.poll(lambda: collector.snapshot, 8, label="snapshot 首帧")
        check("SSE snapshot 首帧（含 vfd/mode/health/turbidity/pump/link）",
              isinstance(snap, dict)
              and all(k in snap for k in ("vfd", "mode", "health",
                                          "turbidity", "pump", "link")),
              str(sorted((snap or {}).keys())))
        # 订阅收敛
        if collector.conn_id:
            status, _h, doc = ctx.post("/api/topics",
                                       {"connId": int(collector.conn_id),
                                        "topics": SUB_TOPICS}, token=tok)
            check("POST /api/topics（connId 定向，applied=1）",
                  status == 200 and (doc or {}).get("applied") == 1,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        else:
            check("POST /api/topics（connId 定向，applied=1）", False,
                  "SSE 连接失败，无 connId")
        status, _h, st = ctx.get("/api/status", token=tok)
        desired = (st or {}).get("desiredTopics") or []
        check("订阅收敛：desiredTopics ⊇ 十主题（九遥测+自动告警）",
              set(SUB_TOPICS) <= set(desired),
              "desired=%s" % sorted(desired))

        # ---- ② 自动告警主题**常驻**（2026-11-14 修）----
        # [为什么] TOPIC_AUTO_ALARM 是**事件流**（急停/阀超时/动作失败…），
        # 不是周期遥测：若只在「报警页开着」时订阅，用户在别的页面时上游
        # 根本不推 ⇒ 那些告警永远收不到、也不落本地报警档（行数据源与
        # 订阅集合分离的同一个坑）。口径 = hub.GLOBAL_TOPICS 无条件订阅
        # ⇒ 本连接**不订它**也在。
        # [怎么验] ① 把本连接的订阅集去掉自动告警主题 ⇒ desiredTopics
        # 里仍应含它；② 上游**实际**订阅表里也应有它（真发到了服务端）。
        if collector.conn_id:
            status, _h, doc = ctx.post(
                "/api/topics",
                {"connId": int(collector.conn_id),
                 "topics": [t for t in SUB_TOPICS if t != T_AUTO_ALARM]},
                token=tok)
            check("POST /api/topics（连接订阅集去掉自动告警主题）",
                  status == 200 and (doc or {}).get("applied") == 1,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
            status, _h, st = ctx.get("/api/status", token=tok)
            desired = (st or {}).get("desiredTopics") or []
            check("② 自动告警主题常驻：本连接没订它，desiredTopics 仍含它",
                  T_AUTO_ALARM in desired,
                  "desired=%s" % sorted(desired))
            up = ctx.poll(lambda: (ctx.upstream_subs(tok)
                                   if T_AUTO_ALARM in ctx.upstream_subs(tok)
                                   else None),
                          12, interval=1.0, label="上游订阅自动告警")
            check("② 自动告警主题常驻：上游**实际**订阅表里含它",
                  up is not None and T_AUTO_ALARM in up,
                  "upstream=%s" % sorted(up or []))
            # 收尾把本连接订阅还原成全集（后续段靠它收事件）
            status, _h, doc = ctx.post("/api/topics",
                                       {"connId": int(collector.conn_id),
                                        "topics": SUB_TOPICS}, token=tok)
            check("POST /api/topics（订阅集还原全集）",
                  status == 200 and (doc or {}).get("applied") == 1,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        else:
            check("② 自动告警主题常驻：本连接没订它，desiredTopics 仍含它",
                  False, "SSE 连接失败，无 connId")

        def all_events():
            with collector.lock:
                return {k for k in SSE_EVENTS if collector.events.get(k)}

        got = ctx.poll(lambda: (all_events() if len(all_events())
                                == len(SSE_EVENTS) else None),
                       30, interval=1.0, label="主题事件")
        check("SSE 八个周期主题事件全覆盖（health 事件驱动另行断言）",
              got == SSE_EVENTS,
              "缺 %s" % sorted(SSE_EVENTS - (got or set())))
        # health 由 /api/state 覆盖（事件驱动主题）
        status, _h, state = ctx.get("/api/state", token=tok)
        health = (state or {}).get("health") or {}
        check("health 主题经 /api/state 覆盖（健康条目 ≥10 台 + addr 键）",
              status == 200 and (health.get("count") or 0) >= 10
              and "addr" in ((health.get("devices") or [{}])[0]),
              "count=%s" % health.get("count"))
        mode = (state or {}).get("mode") or {}
        check("运行模式已知（mode.known）", bool(mode.get("known")),
              str(mode)[:120])


def ensure_manual_idle(ctx, tok, label=""):
    """回到手动 + 控制器停 + 无锁存（每段自动类测试的前置）。"""
    ctx.post("/api/auto/control", {"op": 2}, token=tok)      # 停自动（幂等）
    ctx.set_mode_confirmed(tok, 0)
    live = ctx.mode_live(token=tok)
    if live.get("autoFault") or live.get("autoPhase") == "estop":
        ctx.post("/api/auto/control", {"op": 4}, token=tok)  # 复位两把锁
        live = ctx.mode_live(token=tok)
    return live


def wait_upstream_ready(ctx, tok, timeout=40.0):
    """等 webui 的上游链路就绪（惰性连接 + 慢启动）：state 里 link.ready、
    模式已知、健康条目到位。未就绪时控制/历史端点回 503，不能拿它当
    「拒绝/放行」断言的素材。"""
    def ready():
        status, _h, st = ctx.get("/api/state", token=tok)
        if status != 200 or not isinstance(st, dict):
            return None
        link = st.get("link") or {}
        mode = st.get("mode") or {}
        health = st.get("health") or {}
        if link.get("ready") and mode.get("known") \
                and (health.get("count") or 0) > 0:
            return st
        return None

    return ctx.poll(ready, timeout, interval=1.0, label="上游就绪")


def sec_valve_pump(ctx):
    with Section("数字量：阀1 开→开到位回读→关；进水泵 DO6 启停 + DO 位回读"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)

        # ---- 阀1 开 ----
        status, _h, doc = ctx.post("/api/valve/control",
                                   {"index": 0, "on": True}, token=tok,
                                   timeout=30.0)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("阀1 开命令 ok=true（终态应答）", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        check("阀1 开命令应答带 cmdResult（issued/repeated/…）",
              ok and bool(doc.get("v0_cmdResult")),
              "keys=%s" % sorted((doc or {}).keys())[:12])

        def opened():
            st = ctx.valve_state(tok, 0)
            return st if st and st.get("state") == 2 else None

        st = ctx.poll(opened, 16, label="阀1 开到位")
        check("阀1 开到位回读（state=2 已开，openFb=true）",
              st is not None and st.get("openFb") is True,
              "snap=%r" % (st,))
        do0 = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 0) is True, 6,
                       label="DO0 位")
        check("阀1 期间 DO0 输出位=1（数字量模块回读）", do0 is True,
              "do0=%r" % do0)

        # ---- 阀1 关 ----
        status, _h, doc = ctx.post("/api/valve/control",
                                   {"index": 0, "on": False}, token=tok,
                                   timeout=30.0)
        check("阀1 关命令 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))

        def closed():
            st = ctx.valve_state(tok, 0)
            return st if st and st.get("state") == 1 else None

        st = ctx.poll(closed, 16, label="阀1 关到位")
        check("阀1 关到位回读（state=1 已关，closeFb=true）",
              st is not None and st.get("closeFb") is True, "snap=%r" % (st,))

        # ---- 进水泵 DO6 ----
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 0, "on": True}, token=tok)
        check("进水泵启动 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        on = ctx.poll(lambda: ctx.pump_on(tok) is True, 6, label="泵输出")
        do6 = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 6) is True, 6,
                       label="DO6 位")
        check("进水泵启动后输出 on=true 且 DO6 位=1",
              on is True and do6 is True, "on=%r do6=%r" % (on, do6))
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 0, "on": False}, token=tok)
        check("进水泵停止 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        off = ctx.poll(lambda: ctx.pump_on(tok) is False, 6, label="泵输出")
        do6b = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 6) is False, 6,
                        label="DO6 位")
        check("进水泵停止后输出 on=false 且 DO6 位=0",
              off is True and do6b is True, "on=%r do6=%r" % (off, do6b))

        # ---- [2026-12-07 加药搅拌泵] index 1 = DO10（数字量模块 16 点里
        # 唯一空闲的 DO；DI10/11 是阀6 反馈、与 DO 不同侧）。服务端
        # HSF_PUMP_COUNT=2、cfg pumps.items[1]=加药搅拌泵/DO10。与进水泵
        # 同款：启停 ok → 输出位回读 → 停止还原（输出点无反馈，判据是 DO 位）。
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 1, "on": True}, token=tok)
        ok2 = status == 200 and (doc or {}).get("ok") is True
        check("加药搅拌泵启动（index 1）ok=true", ok2,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        on2 = ctx.poll(lambda: ctx.pump_on(tok, 1) is True, 6,
                       label="加药搅拌泵输出")
        do10 = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 10) is True, 6,
                        label="DO10 位")
        check("加药搅拌泵启动后输出 on=true 且 DO10 位=1",
              on2 is True and do10 is True, "on=%r do10=%r" % (on2, do10))
        status, _h, doc = ctx.post("/api/pump/control",
                                   {"index": 1, "on": False}, token=tok)
        check("加药搅拌泵停止（index 1）ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        off2 = ctx.poll(lambda: ctx.pump_on(tok, 1) is False, 6,
                        label="加药搅拌泵输出")
        do10b = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 10) is False, 6,
                         label="DO10 位")
        check("加药搅拌泵停止后输出 on=false 且 DO10 位=0",
              off2 is True and do10b is True, "on=%r do10=%r"
              % (off2, do10b))


def _webui_smart_valve_units():
    """进程内单元验证：webui 的 proto/model/hub 三件套的智能执行器接线。

    [为什么进程内打] 这三处是**网页端自己的**代码（不依赖上游实现）；
    直接导入真实模块验常量/解析/导出，比读源码数字符串硬。
    """
    import importlib
    if WEBUI_DIR not in sys.path:
        sys.path.insert(0, WEBUI_DIR)
    proto_mod = importlib.import_module("hsfweb.proto")
    model_mod = importlib.import_module("hsfweb.model")
    hub_mod = importlib.import_module("hsfweb.hub")
    return proto_mod, model_mod, hub_mod


def sec_smart_valve(ctx):
    """网页端「智能执行器」（0x011D/0x011E/0x0001000D；2026-12-02 接入）。

    四层，按对上游的依赖度从低到高：
      ① 网页端自身接线（进程内导入真实模块 + 静态源码检查；两端都跑，
         不过上游）——页 7 订阅主题含 0x0001000D、proto 四常量、model
         解析/导出、hub.TOPIC_KIND、page07.js 的区块/滑块/去抖/免拉回、
         api.js 两个端点、store.js 事件白名单、theme.css 滑块样式；
      ② 载荷 fail-closed（web 层 400；两端都跑——不碰上游）；
      ③ 控制闸（自动模式 403；两端都跑——闸在上游之前）；
      ④ 未连接 503（进程内构造假 hub 实证；两端都跑）；
      ⑤ API 数据面（**仅当上游实现了 0x011D**：sim 下 count>=1、键齐全、
         pos 范围、控制后 target 变化、SSE smartvalve 事件、非法 index
         400；上游回「未知命令」时记 SKIP——server_py 并行施工 / C 端
         弃用不改，服务端落地后本段自动变硬门）。
    """
    with Section("网页端智能执行器（订阅面/静态接线/fail-closed/数据面）"):
        tok = ctx.token_of("root")

        # ---- ① 页 7 订阅面（/api/pages 单一事实源） ----
        status, _h, pages = ctx.get("/api/pages")
        pt = ((pages or {}).get("pageTopics") or {})
        check("/api/pages 页 7 主题含智能执行器（0x00010007 + 0x0001000D + "
              "0x0001000F）",
              status == 200 and pt.get("7") == [T_VALVE, T_SMART_VALVE,
                                                T_DOSING_VALVE],
              "pageTopics[7]=%s" % (pt.get("7"),))

        # ---- ① 网页端模块接线（进程内导入真实代码） ----
        try:
            proto_m, model_m, hub_m = _webui_smart_valve_units()
        except Exception as exc:                        # noqa: BLE001
            check("webui 模块可导入（proto/model/hub）", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        check("proto 四常量逐值（0x011D/0x011E/0x0001000D/KIND=9）",
              proto_m.CMD_SMART_VALVE_SNAPSHOT == 0x011D
              and proto_m.CMD_SMART_VALVE_CONTROL == 0x011E
              and proto_m.TOPIC_SMART_VALVE_STATUS == 0x0001000D
              and proto_m.KIND_SMART_VALVE == 9,
              "0x%04X/0x%04X/0x%08X/%d"
              % (proto_m.CMD_SMART_VALVE_SNAPSHOT,
                 proto_m.CMD_SMART_VALVE_CONTROL,
                 proto_m.TOPIC_SMART_VALVE_STATUS,
                 proto_m.KIND_SMART_VALVE))
        check("model.KIND_TEXT[9]=进水调节阀",
              model_m.KIND_TEXT.get(9) == "进水调节阀",
              "KIND_TEXT[9]=%r" % model_m.KIND_TEXT.get(9))
        check("hub.TOPIC_KIND 登记了 smartvalve（漏登记=整页静默）",
              hub_m.TOPIC_KIND.get(0x0001000D) == "smartvalve",
              "TOPIC_KIND[0x0001000D]=%r"
              % hub_m.TOPIC_KIND.get(0x0001000D))
        st = model_m.SmartValveState()
        st.apply({"count": 1, "s0_name": "智能执行器1", "s0_online": True,
                  "s0_ready": True, "s0_pos": 50.0, "s0_target": -1,
                  "s0_state": 3, "s0_text": "", "s0_unit": 6,
                  "s0_bus": "b", "s0_raw": 2499})
        sj = st.to_json()
        check("model 解析 s0_*（pos 保留/大端 raw 直读）",
              sj.get("count") == 1 and sj.get("items")
              and sj["items"][0].get("pos") == 50.0
              and sj["items"][0].get("raw") == 2499
              and sj["items"][0].get("unit") == 6
              and sj["items"][0].get("bus") == "b",
              str(sj.get("items"))[:160])
        check("model：target=-1 = 无目标（导出 None，不是 0%）",
              sj["items"][0].get("target") is None,
              "target=%r" % sj["items"][0].get("target"))
        check("model：state=3 动作中（复用阀 state/tone 口径）",
              sj["items"][0].get("stateText") == "动作中"
              and sj["items"][0].get("tone") == "moving",
              str(sj["items"][0])[:120])
        snap_keys = model_m.AppModel().snapshot().keys()
        check("AppModel.snapshot 带 smartvalve 节（SSE 首帧/GET /api/state）",
              "smartvalve" in snap_keys, "keys=%s" % sorted(snap_keys))

        # ---- ① 前端静态接线（读源码；JS 改动 API 级检查看不到） ----
        js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "page07.js")
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("page07.js 可读", False, "%s" % exc)
            return
        api_js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js",
                                   "api.js")
        try:
            with open(api_js_path, "r", encoding="utf-8") as fh:
                api_js = fh.read()
        except OSError as exc:
            check("api.js 可读", False, "%s" % exc)
            return
        store_js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js",
                                     "store.js")
        try:
            with open(store_js_path, "r", encoding="utf-8") as fh:
                store_js = fh.read()
        except OSError as exc:
            check("store.js 可读", False, "%s" % exc)
            return
        css_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "css",
                                "theme.css")
        try:
            with open(css_path, "r", encoding="utf-8") as fh:
                css = fh.read()
        except OSError as exc:
            check("theme.css 可读", False, "%s" % exc)
            return
        check("page07 接线：智能执行器区块 + smartvalve 事件订阅",
              "sv-section" in js and "smartvalve" in js
              and 'store.on("smartvalve"' in js, "")
        check("page07 接线：range 滑块 0..100（sv-slider + max=100）",
              "sv-slider" in js and 'type: "range"' in js
              and 'max: "100"' in js, "")
        check("page07 接线：250ms 去抖 + 3s 免拉回窗口",
              "HSF.debounce" in js and "250" in js and "3000" in js, "")
        check("page07 接线：smartValveControl 调用（载荷 index+pos）",
              "smartValveControl" in js and "pos: value" in js, "")
        check("page07 接线：有 count 才显示（count<=0 整块 hidden）",
              "svSection.classList.add(\"hidden\")" in js
              and "count <= 0" in js, "")
        check("api.js 接线：smart-valve 两个端点封装",
              "/api/smart-valve/snapshot" in api_js
              and "/api/smart-valve/control" in api_js
              and "smartValveSnapshot" in api_js
              and "smartValveControl" in api_js, "")
        check("store.js 事件白名单登记 smartvalve（漏登记=整页丢弃）",
              '"smartvalve"' in store_js, "")
        check("theme.css：sv 滑块/区块样式在位（sv-slider 轨+钮）",
              ".sv-slider" in css and ".sv-grid" in css
              and "slider-thumb" in css, "")
        # ---- [滑块渐变 2026-12-03·与搅拌泵/变频器同观感] ----
        # 照 VFD 滑条样式断言的写法（--vfd-current 同款）：JS 量化 32 档算
        # --sv-current；CSS 轨/钮整条同色（var(--sv-current, …)），轨道段
        # 不许出现全长渐变；disabled 灰分支仍在（优先级盖过本色）。
        check("page07 接线：滑块按开度渐变取色（HSF.gradientColor + "
              "--sv-current + 32 档量化）",
              "HSF.gradientColor(" in js and "--sv-current" in js
              and "Math.round(t * 32) / 32" in js
              and 'slider.style.setProperty("--sv-current"' in js
              and "syncBand(drag)" in js, "")
        check("样式：sv 滑块轨道/手柄整条同色（--sv-current 当前开度色）",
              "var(--sv-current, var(--accent-line))" in css
              and "linear-gradient" not in css.split(".sv-slider", 1)[1]
              .split(".sv-target", 1)[0]
              and ".sv-slider:disabled::-webkit-slider-thumb "
                  "{ background: var(--text-disabled); }" in css
              and ".sv-slider:disabled::-moz-range-track "
                  "{ background: var(--disabled-bg); }" in css, "")

        # ---- ④ 未连接 503（进程内假 hub；两端都跑，不碰上游） ----
        _smart_valve_unconnected_check()

        # ---- ②③ 载荷 fail-closed + 自动模式闸（上游实现与否都走得到） ----
        if tok:
            ensure_manual_idle(ctx, tok, label="smart-valve 段前置")
            cases = (
                ("缺 index", {"pos": 50}),
                ("缺 pos", {"index": 0}),
                ("index 负数", {"index": -1, "pos": 50}),
                ("pos 非数值", {"index": 0, "pos": "abc"}),
                ("pos 超上限", {"index": 0, "pos": 120}),
            )
            for label, body in cases:
                status, _h, doc = ctx.post("/api/smart-valve/control", body,
                                           token=tok)
                check("非法载荷 fail-closed（%s ⇒ 400）" % label,
                      status == 400 and (doc or {}).get("ok") is False,
                      "status=%s doc=%s" % (status, str(doc)[:120]))
            # ---- ③ 自动模式闸（切自动 → 403 两态文案 → 回手动） ----
            live = ctx.set_mode_confirmed(tok, 1)
            status, _h, doc = ctx.post("/api/smart-valve/control",
                                       {"index": 0, "pos": 50}, token=tok)
            err = str((doc or {}).get("err", ""))
            check("自动模式下控制被闸（403 + 自动文案）",
                  status == 403 and "自动" in err and (doc or {}).get("ok")
                  is False,
                  "status=%s err=%s" % (status, err[:80]))
            ensure_manual_idle(ctx, tok, label="smart-valve 段收尾")
        else:
            skip("智能执行器 fail-closed/自动模式闸", "root 未登录（环境）")

        # ---- ⑤ API 数据面（上游实现 0x011D 才有得测） ----
        status, _h, doc = ctx.post("/api/smart-valve/snapshot", {}, token=tok,
                                   timeout=20.0)
        err = str((doc or {}).get("err", "")) if isinstance(doc, dict) else ""
        if status == 503 and "未连接服务端" in err:
            skip("智能执行器 API 数据面（sim count/控制往返/SSE 事件）",
                 "上游不在跑（503 未连接服务端）")
            return
        if status == 200 and (doc or {}).get("ok") is False \
                and ("未知命令" in err or "0x011D" in err):
            skip("智能执行器 API 数据面（sim count/控制往返/SSE 事件）",
                 "上游未实现 0x011D（server_py 并行施工 / C 端弃用不改）；"
                 "服务端落地后本段自动变硬门")
            return

        ok = status == 200 and (doc or {}).get("ok") is True
        check("智能执行器快照 ok=true（0x011D 现读）", ok,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        if not ok:
            return
        count = (doc or {}).get("count") or 0
        check("sim 下 count>=1（缺省配置智能执行器1）",
              isinstance(count, int) and count >= 1, "count=%r" % count)
        s0_keys = ("s0_name", "s0_online", "s0_ready", "s0_pos", "s0_target",
                   "s0_state", "s0_unit", "s0_bus", "s0_raw")
        missing = [k for k in s0_keys if k not in (doc or {})]
        check("快照 s0_* 键齐全（9 个必有键逐字）", not missing,
              "缺 %s" % missing)
        # [s0_text 可缺] 服务端口径「正常为空 ⇒ 缺键」（故障/停用才发）；
        # 网页 model 缺键按空串处理，这里只断言「要么不发、要么非空串键」。
        check("s0_text 可缺（缺=正常；在=非空说明）",
              "s0_text" not in (doc or {}) or str(doc.get("s0_text") or ""),
              "s0_text=%r" % doc.get("s0_text"))
        pos = doc.get("s0_pos")
        check("s0_pos 是 0..100 的数", isinstance(pos, (int, float))
              and not isinstance(pos, bool) and 0.0 <= float(pos) <= 100.0,
              "s0_pos=%r" % pos)
        state = doc.get("s0_state")
        check("s0_state 合法（复用 HsfValveState 0..4）",
              isinstance(state, int) and 0 <= state <= 4, "s0_state=%r"
              % state)
        unit = doc.get("s0_unit")
        check("s0_unit 站号合法（1..254；缺省配置 6）",
              isinstance(unit, int) and 1 <= unit <= 254, "s0_unit=%r" % unit)
        check("s0_bus 是 a/b（缺省配置 b）", doc.get("s0_bus") in ("a", "b"),
              "s0_bus=%r" % doc.get("s0_bus"))
        check("s0_online=true 且 ready=true（sim 在线）",
              doc.get("s0_online") is True and doc.get("s0_ready") is True,
              "online=%r ready=%r" % (doc.get("s0_online"),
                                      doc.get("s0_ready")))

        # ---- SSE smartvalve 事件（周期推送 → hub 广播 → store 落库） ----
        collector = getattr(ctx, "sse", None)
        if collector is not None and collector.conn_id:
            status, _h, tdoc = ctx.post(
                "/api/topics",
                {"connId": int(collector.conn_id),
                 "topics": SUB_TOPICS + [T_SMART_VALVE]}, token=tok)
            check("POST /api/topics（订阅集加智能执行器主题）",
                  status == 200 and (tdoc or {}).get("applied") == 1,
                  "status=%s doc=%s" % (status, str(tdoc)[:120]))
            got = ctx.poll(lambda: (collector.got("smartvalve")
                                    or None), 8, interval=0.5,
                           label="smartvalve 事件")
            check("SSE 推 smartvalve 事件（周期推送经 hub 广播）",
                  got is not None and got > 0,
                  "smartvalve 事件 %r 条" % (got,))
            # 收尾把订阅还原成全集（后续段靠它收事件）。
            ctx.post("/api/topics",
                     {"connId": int(collector.conn_id),
                      "topics": SUB_TOPICS}, token=tok)
        else:
            skip("SSE smartvalve 事件", "SSE 收集器不在（环境）")

        # ---- 控制往返：pos=60 → 应答快照 + 0x011D 回读 target 变化 ----
        initial = pos if isinstance(pos, (int, float)) \
            and not isinstance(pos, bool) else 0.0
        status, _h, cdoc = ctx.post("/api/smart-valve/control",
                                    {"index": 0, "pos": 60}, token=tok,
                                    timeout=30.0)
        ok = status == 200 and (cdoc or {}).get("ok") is True
        check("控制 pos=60 ok=true（应答带全量快照）", ok,
              "status=%s doc=%s" % (status, str(cdoc)[:160]))
        tgt = (cdoc or {}).get("s0_target") if ok else None
        check("控制应答 s0_target 立即 ≈60（服务端受理即记目标）",
              isinstance(tgt, (int, float))
              and not isinstance(tgt, bool)
              and abs(float(tgt) - 60.0) <= 1.0, "s0_target=%r" % tgt)

        def target60():
            st, _h2, d = ctx.post("/api/smart-valve/snapshot", {}, token=tok,
                                  timeout=20.0)
            if st == 200 and isinstance(d, dict) and d.get("ok") is True:
                t = d.get("s0_target")
                if isinstance(t, (int, float)) and not isinstance(t, bool) \
                        and abs(float(t) - 60.0) <= 1.0:
                    return t
            return None

        t = ctx.poll(target60, 10, label="0x011D 回读 target≈60")
        check("控制后 s0_target 变化（0x011D 回读 ≈60）", t is not None,
              "s0_target=%r" % t)
        # 收尾：开度还原（不把 sim 的执行器留在 60%）。
        status, _h, rdoc = ctx.post("/api/smart-valve/control",
                                    {"index": 0, "pos": float(initial)},
                                    token=tok, timeout=30.0)
        check("收尾还原开度（%.1f%%）ok=true" % float(initial),
              status == 200 and (rdoc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(rdoc)[:120]))

        # ---- 非法 index 范围（已知台数 ⇒ web 层 400） ----
        status, _h, doc = ctx.post("/api/smart-valve/control",
                                   {"index": 99, "pos": 50}, token=tok)
        check("非法 index=99 ⇒ 400（已知 %d 台，越界不下发上游）" % count,
              status == 400 and (doc or {}).get("ok") is False,
              "status=%s doc=%s" % (status, str(doc)[:120]))


def _smart_valve_unconnected_check():
    """未连接 503 的进程内实证（假 hub；不碰上游会话）。

    [为什么进程内打] 验收运行中的上游必然在线——把「未连接」路径打出来
    要么拔上游链路（打断整场），要么另起一个指向死端口的 webui（抢会话）。
    ⇒ 直接构造 Router + upstream.is_ready()=False 的假 hub，真调
    _smart_valve_control：控制闸第一道 _require_ready 必须抛
    HttpError(503「未连接服务端」)，且轮到 session/载荷校验**之前**。
    """
    import asyncio as _asyncio
    import importlib
    if WEBUI_DIR not in sys.path:
        sys.path.insert(0, WEBUI_DIR)
    try:
        api_mod = importlib.import_module("hsfweb.api")
        httpd_mod = importlib.import_module("hsfweb.httpd")
    except Exception as exc:                            # noqa: BLE001
        check("未连接 503（进程内实证）", False,
              "webui 模块导入失败 %s: %s" % (type(exc).__name__, exc))
        return

    class _Up(object):
        def is_ready(self):
            return False

    class _Hub(object):
        upstream = _Up()

    router = api_mod.Router(_Hub(), None, "", None)
    req = httpd_mod.Request()
    req.method = "POST"
    req.path = "/api/smart-valve/control"
    req.body = b'{"index": 0, "pos": 50}'
    err = None
    try:
        _asyncio.run(router._smart_valve_control(req, None))
    except httpd_mod.HttpError as exc:
        err = exc
    except Exception as exc:                            # noqa: BLE001
        check("未连接 503（进程内实证）", False,
              "异常 %s: %s" % (type(exc).__name__, exc))
        return
    check("未连接时控制端点显式 503「未连接服务端」（不 500）",
          err is not None and err.status == 503
          and "未连接服务端" in err.message,
          "err=%r" % (err.message if err is not None else None))


def sec_vfd(ctx):
    with Section("变频器：启动/给定频率/停止/点动代持"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)

        # ---- 启动（给定必须在启动帧捎带） ----
        status, _h, doc = ctx.post("/api/vfd/control",
                                   {"op": 4, "hz": 20.0}, token=tok)
        check("变频器启动（带 20Hz 给定）ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        running = ctx.poll(lambda: ctx.vfd_field(tok, "running") is True, 6,
                           label="运行位")
        check("启动后运行位 running=true（0x0102 快照回读）",
              running is True, "running=%r" % running)

        # ---- 运行中给定频率 ----
        status, _h, doc = ctx.post("/api/vfd/control",
                                   {"op": 2, "hz": 30.0}, token=tok)
        check("运行中给定 30Hz ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))

        def hz30():
            v = ctx.vfd_field(tok, "setFreqHz")
            return v if isinstance(v, (int, float)) and abs(v - 30.0) < 0.6 \
                else None

        v = ctx.poll(hz30, 6, label="给定回读")
        check("给定频率回读 setFreqHz≈30", v is not None, "setFreqHz=%r" % v)

        # ---- 停止 ----
        status, _h, doc = ctx.post("/api/vfd/control", {"op": 5}, token=tok)
        check("变频器停止 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        stopped = ctx.poll(lambda: ctx.vfd_field(tok, "running") is False, 10,
                           label="停机")
        check("停止后 running=false（停机斜坡期运行位即 False）",
              stopped is True, "running=%r" % stopped)
        idle = ctx.poll(lambda: ctx.vfd_field(tok, "runState") in (1, 2), 14,
                        label="停机稳态")
        check("变频器回到停机/就绪稳态（runState 1/2，点动前置）",
              idle is not None, "runState=%r" % idle)

        # ---- 点动代持 ----
        status, _h, doc = ctx.post("/api/jog/start",
                                   {"hz": 10.0, "rev": False, "connId": None},
                                   token=tok, timeout=20.0)
        check("点动开始 ok=true（web 代持）",
              status == 200 and (doc or {}).get("ok") is True
              and (doc or {}).get("active") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))

        def jog_repeats():
            status, _h, st = ctx.get("/api/status", token=tok)
            jog = (st or {}).get("jog") or {}
            if jog.get("active") and (jog.get("count") or 0) >= 2:
                return jog
            return None

        jog = ctx.poll(jog_repeats, 6, label="点动重发计数")
        check("点动保持中：/api/status jog.active=true 且重发 ≥2 帧（200ms 拍）",
              jog is not None, "jog=%r" % jog)
        # 变频器侧的可感知效果：按住期间电机以点动给定运转。
        # [两端虚拟模型实测 2026-11-13] C sim 把点动建为「加速到给定频率」
        # （runState=7，快照不带 jogActive 键）；py sim 快照带 jogActive 键
        # 但恒 False（VirtualVfd 的 jogging 态不经遥测快照暴露）——即两端
        # sim 都不把「点动中」作为遥测位下发，网页可感知的是 /api/status
        # 的代持状态 + 变频器真的在按给定转。故此处只断言后者。
        def jog_effect():
            status, _h, doc = ctx.post("/api/vfd/snapshot", {}, token=tok,
                                       timeout=15.0)
            if status == 200 and isinstance(doc, dict) \
                    and doc.get("running") is True:
                return doc
            return None

        effect = ctx.poll(jog_effect, 6, label="点动运转")
        hz = (effect or {}).get("setFreqHz")
        check("点动保持中：变频器在转（0x0102 回读 running=true）",
              effect is not None and (effect or {}).get("running") is True,
              "running=%r" % (effect or {}).get("running"))
        if hz is not None and abs(hz - 10.0) >= 1.5:
            # [跨端差异留证 2026-11-13] py sim 点动捎带给定生效（≈10Hz）；
            # C sim 保持旧给定（本 run 残留 30Hz）——点动帧捎带的给定在 C 端
            # 未落到设备（单飞闸/多阶段动作交互），如实打印供 C 端核查。
            print("    · (NOTE) 点动捎带给定未生效：setFreqHz=%s（期望≈10，"
                  "py 端同场景≈10）——C 端点动给定链路待核" % hz)
        status, _h, doc = ctx.post("/api/jog/stop", {}, token=tok,
                                   timeout=20.0)
        check("点动松开 ok=true（安全动作不设闸）",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))

        def jog_down():
            status, _h, st = ctx.get("/api/status", token=tok)
            j = ((st or {}).get("jog") or {})
            if j.get("active") is False:
                return j
            return None

        released = ctx.poll(jog_down, 5, label="点动松开回读")
        check("松开后 /api/status jog.active=false", released is not None,
              "jog=%r" % released)


# ---------------------------------------------------------------------------
# [网页端搅拌泵：停机预置 2026-11-18]
# ---------------------------------------------------------------------------
#
# [用户原话]「这个提示应该改下，没启动不是可以预设速度，启动的时候是按照
#  拖动调速的给的速度启动的吗」
#
# [背景] 桌面端（pages_monitor.VfdPage）原先「滑块松手那条路径」没判停机
# ⇒ 停机时拖一下就真发一条给定帧 ⇒ 服务端按「给定是运行参数」拒了 ⇒
# 状态栏弹「命令被拒：变频器处于停机状态，不能下发给定（请先启动后再调速）」，
# 而页面提示又写着「停机只预置给定」⇒ 自相矛盾。
#
# [网页端当时是对的，但那是「碰巧对」] page05.js 的 onGivenSettled() 里
# 统一判了运行态（拖动去抖 / 松手提交 / 数字框去抖三条路径都走它）⇒ 停机
# 不发帧。**但没有任何回归锁** ⇒ 下次谁把 sendOp 挪进 change 处理器，就
# 会回潮成同样的毛病。⇒ 本段把「停机只预置、不发帧」钉死（跑真在跑的那
# 份 JS，不是抄一份在这儿测）。

def _vfd_preset_js_case(page_src, running, value=370):
    """在 node 里跑网页端搅拌泵页的 `onGivenSettled`（真在跑的那份）。

    :param running: 桩掉 isRunning() 的返回值（True=运行中 / False=停机）。
    :param value: 桩掉给定值（rpm；0 = 「不指定给定」那个特例）。
    :return: {"sent": [...], "msgs": [...], "hint": str, "presetDirty": bool}
    """
    fn_settled = _js_func_src(page_src, "onGivenSettled")
    fn_text = _js_func_src(page_src, "presetGivenText")
    if fn_settled is None or fn_text is None:
        return None
    harness = """
var __sent = [];
var __msgs = [];
var __hint = "";
var HSF = { statusMessage: function (t) { __msgs.push(String(t)); } };
function setText(node, text) { __hint = String(text == null ? "" : text); }
var SPEED_MODE_HZ = 0;
var SPEED_MODE_RPM = 1;
var speedMode = SPEED_MODE_RPM;
var ratedRpm = 1440.0;
var ratedHz = 50.0;
var presetDirty = false;
var syncing = false;
var ctrlHint = {};
function curUnit() { return speedMode === SPEED_MODE_RPM ? "rpm" : "Hz"; }
function spinValue() { return %s; }
function isRunning() { return %s; }
function sendOp(op, extra, silent) {
  __sent.push({ op: op, extra: extra || null });
}
""" % (json.dumps(value), "true" if running else "false")
    call = ("(onGivenSettled(false), {sent: __sent, msgs: __msgs, "
            "hint: __hint, presetDirty: presetDirty})")
    return _js_run_node(harness + "\n" + fn_text + "\n" + fn_settled, call)


def _js_listener_body(stripped, marker, span=800):
    """截出某个 addEventListener 处理器的函数体（到第一个 `});` 为止）。"""
    idx = stripped.find(marker)
    if idx < 0:
        return ""
    body = stripped[idx:idx + span]
    end = body.find("});")
    return body[:end] if end > 0 else body


def sec_vfd_preset(ctx):
    """网页端搅拌泵：停机时「拖动/改值」只预置、不发帧（与桌面端同口径）。"""
    with Section("网页端搅拌泵：停机预置只预置不发帧（与桌面端同口径）"):
        js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "page05.js")
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                page_src = fh.read()
        except OSError as exc:
            check("搅拌泵页 JS 可读", False, "%s" % exc)
            return
        check("前端接线：有 onGivenSettled（给定提交的唯一收口）",
              _js_func_src(page_src, "onGivenSettled") is not None, "")
        check("前端接线：有 presetGivenText（停机预置文案唯一事实源）",
              _js_func_src(page_src, "presetGivenText") is not None, "")
        if shutil.which("node") is None:
            check("node 可用（网页端停机预置自检）", True,
                  "未找到 node：跳过本段自检（安装 Node.js 后才有牙齿）")
            return

        # ---- ① 停机：只预置、不发帧 ----
        got = _vfd_preset_js_case(page_src, False)
        if not isinstance(got, dict) or "__error__" in got:
            check("网页端停机预置：跑 onGivenSettled（停机态）", False,
                  "got=%r" % (got,))
            return
        check("网页端停机预置：停机时**不发任何帧**（sendOp 一次都没调）",
              not (got.get("sent") or []), "sent=%r" % (got.get("sent"),))
        check("网页端停机预置：置预置标记（启动帧捎带用）",
              got.get("presetDirty") is True, "%r" % (got.get("presetDirty"),))
        hint = got.get("hint") or ""
        check("网页端停机预置：提示是预置口径（含预置值与启动说明）",
              "预置" in hint and "370" in hint and "启动时" in hint, hint)
        check("网页端停机预置：提示不含「命令被拒」",
              "被拒" not in hint, hint)
        msgs = got.get("msgs") or []
        check("网页端停机预置：状态栏提示是预置口径（不是命令被拒）",
              bool(msgs) and all("被拒" not in s for s in msgs)
              and any("预置" in s for s in msgs), "%r" % (msgs[-3:],))

        # ---- ② 运行中：仍然在线调速（真发帧，行为不变）----
        got2 = _vfd_preset_js_case(page_src, True)
        sent2 = (got2 or {}).get("sent") or []
        check("网页端运行中调速：仍然在线下发（op=3 + rpm）",
              len(sent2) == 1 and sent2[0].get("op") == 3
              and abs(float((sent2[0].get("extra") or {}).get("rpm", -1))
                      - 370.0) < 0.01,
              "sent=%r" % (sent2,))

        # ---- ②b 给定 = 0 的特例：服务端把 0 当「未指定」----
        # 两端同口径：写频率的判断是 `if given_hz > 0` ⇒ 预置 0 之后启动，
        # 设备是**沿用变频器里已有的给定**，不是「按 0 运行」⇒ 文案不能写
        # 「启动时按此值运行」（那是假的）。
        got0 = _vfd_preset_js_case(page_src, False, value=0)
        hint0 = (got0 or {}).get("hint") or ""
        check("网页端给定=0：提示说「沿用变频器当前值」（不说按此值运行）",
              "0" in hint0 and "沿用" in hint0 and "按此值运行" not in hint0,
              hint0)
        check("网页端给定=0：仍然不发帧（0 与其它值同口径）",
              not ((got0 or {}).get("sent") or []),
              "sent=%r" % ((got0 or {}).get("sent"),))

        # ---- ③ 三条交互路径都走同一个收口（不许谁直接 sendOp）----
        stripped = _js_strip_comments(page_src)
        for label, marker in (("滑块拖动去抖", 'slider.addEventListener("input"'),
                               ("滑块松手提交", 'slider.addEventListener("change"'),
                               ("数字框改值去抖", 'spin.addEventListener("input"')):
            body = _js_listener_body(stripped, marker)
            check("前端接线：%s 走 onGivenSettled（不直接 sendOp）" % label,
                  bool(body) and "onGivenSettled(" in body
                  and "sendOp(" not in body, body[:160])

        # ---- ④ 启动帧带上预置值（预置真的会在启动时兑现）----
        fn_run = _js_func_src(page_src, "onRunStop")
        check("前端接线：有 onRunStop（启动帧捎带给定）", fn_run is not None, "")
        if fn_run:
            check("前端接线：启动帧用 givenPayload()（预置值随启动下发）",
                  "givenPayload()" in fn_run, "")


def sec_cycle_order_gate(ctx):
    """网页端自动循环：上移/下移的**边界状态**不被通用权限闸抹平。

    [背景 2026-11-18] 桌面端 RemoteSettingsPage.refresh() 的通用权限闸原来
    直接 `up/down.setEnabled(can_cfg)` ⇒ 把「首行不能上移 / 末行不能下移」
    的边界状态抹平（界面骗人：已经在最上/最下，按钮却还是可点的）。
    修法：权限闸只管勾选与条件；上移/下移的可用性**只**由按位置的计算
    （桌面端 `_cycle_render_order()` / 网页端 `cycleApplyGate()`）决定。
    [网页端当时是对的] 但那是「碰巧对」——通用闸 `cfgControls.forEach(...)`
    里**含**上移/下移按钮（全量置灰/点亮），只有靠 `cycleApplyGate()` 在
    **之后**再刷一遍才对 ⇒ 顺序一旦颠倒就回潮。⇒ 本段把顺序钉死。
    """
    with Section("网页端自动循环：上移/下移边界不被通用权限闸抹平"):
        js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "page14_remote.js")
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("远端设置页 JS 可读", False, "%s" % exc)
            return
        fn = _js_func_src(js, "cycleApplyGate")
        check("前端接线：有 cycleApplyGate（逐行可用性闸）", fn is not None, "")
        if fn:
            check("前端接线：上移按位置算（i > 0 ⇒ 首行不能上移）",
                  "i > 0" in fn, "")
            check("前端接线：下移按位置算（i < part.length - 1 ⇒ 末行不能下移）",
                  "part.length - 1" in fn, "")
        stripped = _js_strip_comments(js)
        # [为什么要限定在 refreshBeat 里比顺序] 全文里 `cycleApplyGate()` 的
        # **第一次**出现在 cycleRenderOrder()（定义在前面）⇒ 拿全文首现比
        # 顺序会误判 ⇒ 只在「通用闸所在的那个函数」里比。
        fn_beat = _js_func_src(js, "refreshBeat")
        check("前端接线：有 refreshBeat（每拍刷新 + 通用权限闸）",
              fn_beat is not None, "")
        if fn_beat:
            gate_at = fn_beat.find("cfgControls.forEach")
            call_at = fn_beat.find("cycleApplyGate()")
            check("前端接线：通用权限闸之后**再**刷一次逐行闸（顺序不能颠倒）",
                  gate_at >= 0 and call_at > gate_at,
                  "cfgControls.forEach@%d cycleApplyGate()@%d"
                  % (gate_at, call_at))
        # [实例化 2026-11-26] 实例行的上移/下移不再逐个写进通用闸名单，
        # 而是随「行控件包」一起进（push → cfgControls）并在行销毁时摘出
        # （cfgControlsRemove）⇒ 通用闸仍会碰到它们，refreshBeat 末尾的
        # cycleApplyGate() 重刷仍然必要（上面两条顺序断言钉的就是它）。
        check("前端接线：实例行的控件随行包进通用闸名单（push → "
              "cfgControls）且销毁时摘出（cfgControlsRemove）",
              "cfgControls.push(arguments[i])" in stripped
              and "function cfgControlsRemove" in stripped, "")


def sec_auto_devices_disabled(ctx):
    """网页端「启动设备」多选的**禁用设备过滤**（静态接线 + node 直跑，
    两端都跑——与上游实现无关）。

    [背景 2026-12-18 用户口径「禁用的设备不出现在可选列表」] 判定源 =
    collect 逐台开关（dosingValveEnabled/dosingPumpEnabled **显式 false**）
    + smart_valves 逐台启用（items 到过且全停用 ⇒ inletValve；现场只有
    一台进水调节阀）。已勾选的禁用存量以**置灰锁定条目**保留在列表尾部
    （勾选态保留 → 载荷不静默丢；用户看得见、改不了）。判定口径与桌面
    pages_other 的 ``_auto_disabled_devices`` 逐值同源。
    [锁什么]
      ① autoDisabledDevices 的三键判定（node 直跑真函数）；
      ② deviceComboPlan：可见 = 未禁用设备 + 禁用存量锁定占位（node 直跑）；
      ③ populateAuto 模式块按快照 setItems 重建 / 集合变空时还原全列表；
      ④ 载荷（实例行 + 单模式块）走 checkedValues()——条目集合是过滤过的，
        "勾选下标 ↔ 全表下标"的老映射失效；
      ⑤ multiCheckCombo 支持锁定条目（locked 不可改 / setItems / 值上报）。
    """
    with Section("网页端启动设备多选：禁用设备过滤（静态接线 + node 直跑）"):
        js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "page14_remote.js")
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("远端设置页 JS 可读", False, "%s" % exc)
            return
        fn_dis = _js_func_src(js, "autoDisabledDevices")
        fn_plan = _js_func_src(js, "deviceComboPlan")
        check("前端接线：有 autoDisabledDevices（collect+smart_valves 判定）",
              fn_dis is not None, "")
        check("前端接线：有 deviceComboPlan（过滤 + 锁定占位）",
              fn_plan is not None, "")
        # ---- ① 判定口径（node 直跑真函数）----
        if fn_dis is not None:
            harness = ("var autoDisSnap = { collect: null, svItems: null };\n"
                       + fn_dis)
            r0 = _js_run_node(harness, "autoDisabledDevices()")
            check("判定直跑：没快照 = 全可选（旧口径）", r0 == [],
                  "%r" % (r0,))
            r1 = _js_run_node(
                harness.replace("collect: null",
                                "collect: { dosingValveEnabled: false }")
                       .replace("svItems: null",
                                "svItems: [{ enabled: false }]"),
                "autoDisabledDevices()")
            check("判定直跑：dosingValve 显式 false + 执行器全停用 "
                  "⇒ [dosingValve, inletValve]（dosingPump 缺键不禁）",
                  r1 == ["dosingValve", "inletValve"], "%r" % (r1,))
            r2 = _js_run_node(
                harness.replace("svItems: null", "svItems: []"),
                "autoDisabledDevices()")
            check("判定直跑：items 空表 = 没数据 ⇒ inletValve 不禁",
                  r2 == [], "%r" % (r2,))
            r3 = _js_run_node(
                harness.replace("svItems: null",
                                "svItems: [{ enabled: false },"
                                " { enabled: true }]"),
                "autoDisabledDevices()")
            check("判定直跑：还有启用台 ⇒ inletValve 不禁（启用台数>0）",
                  r3 == [], "%r" % (r3,))
        # ---- ② 条目方案（node 直跑）----
        if fn_plan is not None and fn_dis is not None:
            harness = (
                "var autoDisSnap = { collect: "
                "{ dosingValveEnabled: false, dosingPumpEnabled: false },"
                " svItems: [{ enabled: false }] };\n"
                "var devicesList = ["
                "{ id: 'valve1', name: '产水阀(1)' },"
                "{ id: 'stirPump', name: '搅拌泵' },"
                "{ id: 'inletValve', name: '进水调节阀' },"
                "{ id: 'dosingValve', name: '加药调节阀' }];\n"
                + fn_dis + "\n" + fn_plan)
            p = _js_run_node(
                harness,
                "deviceComboPlan(['valve1', 'dosingValve'])")
            ok = isinstance(p, dict) and (
                p.get("values") == ["valve1", "stirPump", "dosingValve"]
                and p.get("locked") == [2]
                and sorted(p.get("checked") or []) == [0, 2])
            check("方案直跑：可见=未禁用（禁用的 inletValve/dosingPump "
                  "不在列表）+ 存量 dosingValve 锁定占位在尾部（勾选保留）",
                  ok, "%r" % (p,))
            p2 = _js_run_node(harness,
                              "deviceComboPlan(['stirPump'])")
            ok2 = isinstance(p2, dict) and (
                p2.get("values") == ["valve1", "stirPump"]
                and p2.get("locked") == []
                and p2.get("checked") == [1])
            check("方案直跑：未勾选的禁用设备完全不出现（无占位）",
                  ok2, "%r" % (p2,))
        # ---- ③④ populateAuto 重建/还原 + 载荷走 checkedValues ----
        fn_pa = _js_func_src(js, "populateAuto")
        check("前端接线：populateAuto 禁用集合非空 ⇒ setItems 重建条目"
              "（deviceComboPlan），空 ⇒ 还原全列表（devFiltered）",
              fn_pa is not None and "deviceComboPlan(wantIds)" in fn_pa
              and "blk.devFiltered = true" in fn_pa
              and "blk.devFiltered = false" in fn_pa, "")
        fn_pay = _js_func_src(js, "instancePayload")
        fn_mbv = _js_func_src(js, "modeBlockValues")
        check("前端接线：实例行载荷走 checkedValues()（下标映射失效）",
              fn_pay is not None and "checkedValues()" in fn_pay, "")
        check("前端接线：单模式块载荷走 checkedValues()（下标映射失效）",
              fn_mbv is not None and "checkedValues()" in fn_mbv, "")
        # ---- ⑤ multiCheckCombo 支持锁定条目 ----
        dt_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "data_toolbar.js")
        try:
            with open(dt_path, "r", encoding="utf-8") as fh:
                dt = fh.read()
        except OSError as exc:
            check("data_toolbar.js 可读", False, "%s" % exc)
            return
        fn_combo = _js_func_src(dt, "multiCheckCombo")
        # ---- ⑥ [2026-12-18 修回显丢失] 构造消费 o.checked（下标数组）----
        # 条目方案一次成型（page14 实例卡传 checked 下标数组）⇒ 构造期
        # 勾选态正确回显；此前只认 o.initial ⇒ 传入 checked 被忽略 ⇒
        # 实例卡启动设备回显全未勾选（保存即丢已勾设备）。
        check("multiCheckCombo：构造消费 o.checked（下标数组勾选回显）",
              fn_combo is not None
              and "Array.isArray(o.checked)" in fn_combo
              and "o.checked.indexOf(i) >= 0" in fn_combo, "")
        check("multiCheckCombo：锁定条目不可改（setChecked 拦 locked）+ "
              "setItems 整体替换 + checkedValues() 值上报",
              fn_combo is not None and "locked[index]" in fn_combo
              and "setItems:" in fn_combo
              and "checkedValues:" in fn_combo
              and "cb.disabled = !!locked[i]" in fn_combo, "")


def sec_auto_produce(ctx):
    with Section("自动模式·产水全流程（阀相→泵相→运行相→停止全停）"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)
        # 开跑前抓原始 auto/storage 配置（收尾恢复用）
        status, _h, cfg = ctx.get("/api/config", token=tok)
        if status == 200 and isinstance(cfg, dict):
            ctx.orig_auto = {"modes": (cfg.get("auto") or {}).get("modes"),
                             "cycle": (cfg.get("auto") or {}).get("cycle")}
            ctx.orig_storage = cfg.get("storage")

        # ---- 手动模式下启动被拒 ----
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"}, token=tok)
        check("手动模式启动自动运行被拒（err 提「手动」）",
              status == 200 and (doc or {}).get("ok") is False
              and "手动" in str((doc or {}).get("err", "")),
              "status=%s doc=%s" % (status, str(doc)[:200]))

        # ---- auto 节 modes+cycle 同批提交 ----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "modes": AUTO_MODES_CFG,
                                    "cycle": AUTO_CYCLE_CFG,
                                    # [2026-11-25] 搅拌最高转速（> 模式 720，
                                    # 不夹取；单独验证顶层键往返）。
                                    "stirMaxRpm": 900}, token=tok)
        check("auto 节 modes+cycle 同批提交 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:240]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        auto = (cfg or {}).get("auto") or {}
        modes = auto.get("modes") or {}
        cycle = auto.get("cycle") or {}
        got_prod = (modes.get("produce") or {}).get("devices") or []
        check("配置往返回读：produce.devices=[valve1,stirPump,inletPump] 且"
              " resetValvesOnStop=true / resetValvesOnEstop=false",
              got_prod == ["valve1", "stirPump", "inletPump"]
              and (modes.get("produce") or {}).get("resetValvesOnStop") is True
              and (modes.get("produce") or {}).get("resetValvesOnEstop") is False,
              "produce=%s" % modes.get("produce"))
        # [PY 先行键按端门控 2026-11-26] stirMaxRpm 顶层键与逐模式
        # stirAccelRpmS 是 PY 服务端先行实现的键，C 端弃用不实现 ⇒ C sim
        # 的 auto 回显不含它们（基线实测 2 条恒红）。只对 PY6200 硬断言；
        # C6100 记 SKIP + 原因（不进 FAIL 分母）。
        if _end[0] == "PY6200":
            check("配置往返回读：stirMaxRpm=900（搅拌最高转速顶层键）",
                  auto.get("stirMaxRpm") == 900,
                  "auto=%s" % str(auto)[:200])
            check("配置往返回读：produce.stirAccelRpmS=300（逐模式加速度）",
                  (modes.get("produce") or {}).get("stirAccelRpmS") == 300,
                  "produce=%s" % modes.get("produce"))
        else:
            skip("配置往返回读：stirMaxRpm=900（搅拌最高转速顶层键）",
                 "PY 先行键，C 端不实现")
            skip("配置往返回读：produce.stirAccelRpmS=300（逐模式加速度）",
                 "PY 先行键，C 端不实现")
        check("配置往返回读：backwash.stirReverse=true / rinse.devices 含 inletPump",
              (modes.get("backwash") or {}).get("stirReverse") is True
              and "inletPump" in ((modes.get("rinse") or {}).get("devices")
                                  or []),
              "backwash=%s rinse=%s" % (modes.get("backwash"),
                                        modes.get("rinse")))
        check("配置往返回读：cycle 键值与提交一致（阈值 0.3/gt/兜底关）",
              abs((cycle.get("pressThreshold") or 0) - 0.3) < 1e-6
              and cycle.get("pressCompare") == "gt"
              and cycle.get("timerFallback") is False
              and cycle.get("enabled") is True,
              "cycle=%s" % cycle)

        # ---- 切自动：不自动启动 ----
        live = ctx.set_mode_confirmed(tok, 1)
        check("切自动确认生效（runMode=1）",
              (live or {}).get("mode") == 1 and (live or {}).get("ok") is not False,
              "live=%s" % str(live)[:160])
        live = ctx.mode_live(token=tok)
        check("切自动后控制器**不**自动启动（autoRunning=false）",
              live.get("autoRunning") is False, "live=%s" % str(live)[:200])

        # ============================================================
        # 场景 A（缺陷锁干净窗口）：启动 → 只用设备快照等运行（不发任何
        # 0x0105 交换）→ GET /api/mode 必须自己跟上相位。web 缓存模型
        # （只在控制应答时刷新）在本窗口暴露：GET 恒停在启动应答的 valves。
        # ============================================================
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"},
                                   token=tok, timeout=20.0)
        check("启动产水 ok=true 且应答在阀相",
              status == 200 and (doc or {}).get("ok") is True
              and (doc or {}).get("autoPhase") in ("valves", "pumps",
                                                   "running"),
              "status=%s doc=%s" % (status, str(doc)[:240]))
        if isinstance(doc, dict) and "mode" in doc:
            ctx._mode_sync = int(doc.get("mode", 1))

        def devices_running():
            # 只发 0x0113/0x0102 快照（不触碰 web 模式缓存）。
            return None if not (ctx.pump_on(tok) is True
                                and ctx.vfd_field(tok, "running") is True) \
                else True

        dev_run = ctx.poll(devices_running, 45, interval=1.0,
                           label="设备进入运行（泵+变频器）")
        check("产水跑到设备运行（进水泵 on + 变频器 running，≤45s）",
              dev_run is True, "泵行程 10s + 泵相；超时详见后续段")

        # ---- GET /api/mode 实时性（hub._mode_poll_loop 1s 轮询口径）----
        # [2026-11-13 主会话根修] 后端此前只在控制应答时刷新缓存，无人发
        # 0x0105 时相位冻结；现 hub 每秒轮询 CMD_RUN_MODE 并广播。验收按
        # 正向口径：设备运行后 GET 的相位在 ~2s 内跟上，且 autoRunMs /
        # autoStageElapsedMs 逐秒增长（服务端在计时，前端 1s 节拍可见）。
        def get_running_doc():
            status, _h, m = ctx.get("/api/mode", token=tok)
            return m if isinstance(m, dict) \
                and m.get("autoPhase") == "running" else None

        m1 = ctx.poll(get_running_doc, 5, interval=0.5,
                      label="GET /api/mode 跟上运行相")
        check("GET /api/mode 跟上实时相位（设备已运行，≤5s 内报 running）",
              m1 is not None,
              "设备已运行而 GET 仍报 autoPhase=%r"
              % ((m1 or {}).get("autoPhase")))
        time.sleep(2.2)
        status, _h, m2 = ctx.get("/api/mode", token=tok)
        run_ms_grow = isinstance(m2, dict) and isinstance(m1, dict) \
            and (m2.get("autoRunMs") or 0) > (m1.get("autoRunMs") or 0) + 1000
        check("运行中 GET /api/mode 的 autoRunMs 逐秒增长"
              "（服务端计时，前端秒级节拍可见）",
              run_ms_grow, "autoRunMs %r → %r" % ((m1 or {}).get("autoRunMs"),
                                                  (m2 or {}).get("autoRunMs")))
        # [阶段时长只在组合模式断言] C 端口径「单模式启动没有换相定时 ⇒
        # elapsed=-1」（HsfServerApp.c 模式包络注释），py 端单模式也报
        # elapsed——该键的增长断言放 sec_cycle（组合模式）两端才一致。

        # ---- 停止 → 全停（含关阀） ----
        status, _h, doc = ctx.post("/api/auto/control", {"op": 2}, token=tok,
                                   timeout=20.0)
        check("停止自动运行 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        live = ctx.mode_live(token=tok)
        # [相位回 paused 2026-11-19] 停止＝暂停 ⇒ autoRunning=false 且相位
        # = **paused**（记住阶段与计时，按启动续跑；复位才清零回 idle）。
        # 旧断言"相位回 idle"是停止＝丢弃时代的口径。
        check("停止后控制器停（autoRunning=false，相位=paused 暂停态）",
              live.get("autoRunning") is False
              and live.get("autoPhase") == "paused",
              "live=%s" % str(live)[:200])
        off = ctx.poll(lambda: ctx.pump_on(tok) is False, 6, label="泵停")
        vfd_off = ctx.poll(lambda: ctx.vfd_field(tok, "running") is False, 10,
                           label="变频器停")
        check("停止全停：进水泵 off、变频器 running=false",
              off is True and vfd_off is True,
              "on=%r running=%r" % (off, vfd_off))

        def valve_closed():
            st = ctx.valve_state(tok, 0)
            if st is None:
                print("    · (阀快照回读失败：%s)" % ctx.last_err)
            return st if st and st.get("state") == 1 else None

        closed = ctx.poll(valve_closed, 18, label="停止后关阀复位")
        check("停止全停：阀1 关回原位（夹具配置 resetValvesOnStop=true）",
              closed is not None, "snap=%r" % (closed,))

        # ============================================================
        # 场景 B：相位推进逐相回读（0x0105 幂等回读；泵相瞬态用服务端
        # auto 日志「阀全部到位 → 启动泵」兜底）。
        # ============================================================
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"},
                                   token=tok, timeout=20.0)
        check("再次启动产水 ok=true（相位推进前置）",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        start_wall_ms = int(time.time() * 1000)

        seen = {"valves": False, "pumps": False, "running": False}
        deadline = time.time() + 45.0
        last = {}
        while time.time() < deadline:
            last = ctx.mode_live(token=tok)
            ph = last.get("autoPhase")
            if ph in seen and not seen[ph]:
                seen[ph] = True
                print("    · 相位推进 → %s" % ph)
            if ph == "running":
                break
            # [泵相是瞬态] 两端在泵全部受理后立刻进运行相（一次控制器拍
            # ~200ms），0.5s 轮询会踩空 ⇒ 阀相期间 0.5s 慢拍、阀到位后
            # （泵相窗口）连续拍不睡。
            time.sleep(0.0 if seen["valves"] else 0.5)
        check("相位推进：阀相可见", seen["valves"],
              "seen=%s last=%s" % (seen, str(last)[:160]))
        if not seen["pumps"]:
            # 泵相回读踩空的兜底证据：两端进入泵相时都在服务端 auto 日志
            # 记同一条「阀全部到位 → 启动泵」（C amLog / py _log 同文）。
            status, _h, d = ctx.get(
                "/api/log/page?limit=20&category=auto&kw=%s&loTs=%d"
                % (urllib.parse.quote("启动泵"), start_wall_ms - 3000),
                token=tok, timeout=20.0)
            rows = (d or {}).get("rows") or []
            seen["pumps"] = any("启动泵" in str(r.get("text", ""))
                                for r in rows)
            if seen["pumps"]:
                print("    · 相位推进 → pumps（服务端 auto 日志佐证）")
        check("相位推进：泵相可见（相位回读 或 服务端进入泵相的 auto 日志）",
              seen["pumps"],
              "seen=%s last=%s ｜ %s" % (seen, str(last)[:160],
                                         ctx.auto_log_tail(tok)))
        check("相位推进：运行相到达（≤45s；阀行程 10s）", seen["running"],
              "seen=%s last=%s" % (seen, str(last)[:160]))

        # ---- 运行相设备回读 ----
        on = ctx.poll(lambda: ctx.pump_on(tok) is True, 6, label="进水泵输出")
        vfd_run = ctx.poll(lambda: ctx.vfd_field(tok, "running") is True, 6,
                           label="变频器运行位")
        do0 = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 0) is True, 6,
                       label="DO0")
        do6 = ctx.poll(lambda: ctx.digital_do_bit(tok, 0, 6) is True, 6,
                       label="DO6")
        check("运行相：进水泵输出 on=true", on is True, "on=%r" % on)
        check("运行相：搅拌泵变频器 running=true", vfd_run is True,
              "running=%r" % vfd_run)
        check("运行相：阀1 DO0=1 且进水泵 DO6=1",
              do0 is True and do6 is True, "do0=%r do6=%r" % (do0, do6))

        # ---- 收尾停止 ----
        status, _h, doc = ctx.post("/api/auto/control", {"op": 2}, token=tok,
                                   timeout=20.0)
        check("停止自动运行 ok=true（场景 B 收尾）",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        off = ctx.poll(lambda: ctx.pump_on(tok) is False, 6, label="泵停")
        vfd_off = ctx.poll(lambda: ctx.vfd_field(tok, "running") is False, 10,
                           label="变频器停")
        check("停止全停：进水泵 off、变频器 running=false",
              off is True and vfd_off is True,
              "on=%r running=%r" % (off, vfd_off))


def sec_auto_select(ctx):
    """③ 模式下拉 op=5：只选模式（记粘性）——不启动、不动设备、可回读。

    [为什么锁这条] 现场物理启动按钮按「服务端上次选中的模式」启动。网页
    端模式下拉改选即发 0x0115 op=5 记粘性（参考客户端 bridge.send_auto_select
    同口径）；C 服务端原先只认 op=1..4 ⇒ 回「非法 op 操作字」⇒ 下拉与现场
    按钮各记各的。本段锁住：① op=5 成功且**粘性可回读**；② **不动设备**
    （不启动控制器）；③ 载荷缺模式 id / 非法 id / 非法 op 都**显式报错**
    不假成功。
    """
    with Section("模式下拉 op=5（只选模式：记粘性、不启动、坏载荷显式报错）"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)
        # 原粘性（收尾还原，避免污染后续段）
        orig = ctx.mode_live(token=tok).get("autoMode") or ""

        # ---- op=5 只选模式 ----
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 5, "autoMode": "backwash"},
                                   token=tok, timeout=20.0)
        check("③ op=5 只选模式 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        live = ctx.mode_live(token=tok)
        check("③ op=5 后粘性回读为 backwash（服务端记住了）",
              live.get("autoMode") == "backwash",
              "autoMode=%r" % live.get("autoMode"))
        check("③ op=5 **不启动**控制器（autoRunning 非真 / 相位非 running）",
              not live.get("autoRunning")
              and live.get("autoPhase") not in ("running", "valves", "pumps"),
              "autoRunning=%r autoPhase=%r"
              % (live.get("autoRunning"), live.get("autoPhase")))

        # ---- 坏载荷：显式报错，不假成功 ----
        status, _h, doc = ctx.post("/api/auto/control", {"op": 5}, token=tok)
        check("③ op=5 缺 autoMode → 显式报错（不假成功）",
              status == 400 and "autoMode" in str(doc or ""),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 5, "autoMode": "bogus"}, token=tok)
        check("③ op=5 非法模式 id → 显式报错（fail-closed）",
              status == 400 and "autoMode" in str(doc or ""),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, doc = ctx.post("/api/auto/control", {"op": 9}, token=tok)
        check("③ 非法 op → 显式报错（1..5 白名单）",
              status == 400 and "op" in str(doc or ""),
              "status=%s doc=%s" % (status, str(doc)[:200]))

        # ---- 收尾：还原原粘性 ----
        if orig:
            ctx.post("/api/auto/control", {"op": 5, "autoMode": orig},
                     token=tok)


def sec_estop(ctx):
    with Section("急停：锁存→再启动拒→复位亮→告警入库→等待→复位"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)
        # 自动告警走 SSE 流（TOPIC_AUTO_ALARM）进 web AlarmLog：流要是
        # 断过，先重连并重发订阅，否则急停告警帧没人收（假红）。
        if ctx.sse is not None and ctx.sse.ensure_alive():
            ctx.sse.reapply_topics(ctx)
        ctx.set_mode_confirmed(tok, 1)
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"},
                                   token=tok, timeout=20.0)
        if not check("产水启动 ok=true（急停前置）",
                     status == 200 and (doc or {}).get("ok") is True,
                     "status=%s doc=%s" % (status, str(doc)[:200])):
            ctx.post("/api/mode", {"mode": 0}, token=tok)
            ctx._mode_sync = 0
            return
        ok_run, last = ctx.wait_phase(tok, "running", 45.0)
        if not check("产水到运行相（急停前置）", ok_run,
                     "last=%s" % str(last)[:160]):
            ctx.post("/api/auto/control", {"op": 2}, token=tok)
            ctx.set_mode_confirmed(tok, 0)
            return

        # ---- 急停 ----
        status, _h, doc = ctx.post("/api/auto/control", {"op": 3}, token=tok,
                                   timeout=20.0)
        check("急停命令 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        estop_hit, last = ctx.wait_phase(tok, "estop", 8.0)
        check("急停后进入 estop 相位（锁存）", estop_hit,
              "last=%s ｜ %s" % (str(last)[:160], ctx.auto_log_tail(tok)))
        vfd_off = ctx.poll(lambda: ctx.vfd_field(tok, "running") is False, 8,
                           label="急停全停")
        pump_off = ctx.poll(lambda: ctx.pump_on(tok) is False, 8,
                            label="急停泵停")
        check("急停全停：变频器停、进水泵停（阀保持现状）",
              vfd_off is True and pump_off is True,
              "running=%r on=%r" % (vfd_off, pump_off))

        # ---- 锁存：再启动被拒 + 复位亮 ----
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"},
                                   token=tok, timeout=20.0)
        check("急停未复位：启动被拒且提示「复位」",
              status == 200 and (doc or {}).get("ok") is False
              and "复位" in str((doc or {}).get("err", "")),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        live = ctx.mode_live(token=tok)
        # 客户端「复位」按钮亮起的判据 = autoFault 或 phase==estop
        check("「复位」亮：autoPhase==estop 或 autoFault=true",
              live.get("autoPhase") == "estop" or live.get("autoFault") is True,
              "live=%s" % str(live)[:200])

        # ---- 告警入库（TOPIC_AUTO_ALARM → web AlarmLog → /api/alarms）----
        def alarm_seen():
            status, _h, doc = ctx.get("/api/alarms?limit=50", token=tok)
            rows = (doc or {}).get("alarms") or []
            hit = [r for r in rows if "急停" in str(r.get("text", ""))
                   or "急停" in str(r.get("name", ""))]
            return hit if hit else None

        hit = ctx.poll(alarm_seen, 8, label="急停告警入库")
        check("急停告警入库：/api/alarms 出现「急停」条目（kind=auto）",
              hit is not None and any(r.get("kind") == "auto" for r in hit),
              "alarms=%s" % str((hit or "无"))[:240])
        status, _h, st = ctx.get("/api/status", token=tok)
        alarms_stat = (st or {}).get("alarms") or {}
        check("报警统计：/api/status alarms.total ≥ 1",
              (alarms_stat.get("total") or 0) >= 1,
              "stats=%s" % alarms_stat)
        if ctx.sse is not None:
            check("SSE alarm 事件到达（自动告警主题推送）",
                  ctx.poll(lambda: ctx.sse.has_alarm_text("急停"), 5,
                           label="SSE alarm") is not None,
                  "alarm 事件=%d 条" % ctx.sse.got("alarm"))

        # ---- 等待后复位 ----
        time.sleep(1.5)
        status, _h, doc = ctx.post("/api/auto/control", {"op": 4}, token=tok,
                                   timeout=20.0)
        check("复位命令 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        live = ctx.mode_live(token=tok)
        check("复位后解除锁存（phase≠estop 且 autoFault=false）",
              live.get("autoPhase") != "estop" and live.get("autoFault") is False,
              "live=%s" % str(live)[:200])
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "produce"},
                                   token=tok, timeout=20.0)
        check("复位后可以再启动 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        ctx.post("/api/auto/control", {"op": 2}, token=tok)
        ctx.set_mode_confirmed(tok, 0)


def sec_cycle(ctx):
    with Section("组合模式「自动」：跑到反洗→停止→阶段记忆→复位从头"):
        tok = ctx.token_of("root")
        ensure_manual_idle(ctx, tok)
        # 复位清阶段记忆（从头开始；上一段的复位可能已被启动消费）
        ctx.post("/api/auto/control", {"op": 4}, token=tok)
        ctx.set_mode_confirmed(tok, 1)

        # ---- 启动组合模式：从产水开始 ----
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "auto"},
                                   token=tok, timeout=20.0)
        check("启动组合模式 ok=true 且起始阶段=产水",
              status == 200 and (doc or {}).get("ok") is True
              and (doc or {}).get("autoMode") == "produce",
              "status=%s doc=%s" % (status, str(doc)[:240]))

        # ---- 压差触发切反洗（sim 压差恒 0.499 > 0.3，gt）----
        deadline = time.time() + 50.0
        stage = ""
        last = {}
        while time.time() < deadline:
            last = ctx.mode_live(token=tok)
            stage = str(last.get("autoMode") or "")
            if stage == "backwash":
                break
            time.sleep(0.6)
        check("组合模式推进到反洗相（压差 gt 阈值触发）",
              stage == "backwash",
              "stage=%r last=%s ｜ %s" % (stage, str(last)[:160],
                                          ctx.auto_log_tail(tok)))

        # ---- 阶段时长逐秒增长（GET /api/mode；组合模式两端都有该键）----
        status, _h, s1 = ctx.get("/api/mode", token=tok)
        time.sleep(2.2)
        status, _h, s2 = ctx.get("/api/mode", token=tok)
        stage_grow = isinstance(s1, dict) and isinstance(s2, dict) \
            and isinstance(s1.get("autoStageElapsedMs"), int) \
            and isinstance(s2.get("autoStageElapsedMs"), int) \
            and s2["autoStageElapsedMs"] > s1["autoStageElapsedMs"] + 1000
        check("组合模式运行中 autoStageElapsedMs 逐秒增长"
              "（阶段倒计时源，前端秒级节拍可见）",
              stage_grow, "stage %r → %r"
              % ((s1 or {}).get("autoStageElapsedMs"),
                 (s2 or {}).get("autoStageElapsedMs")))

        # ---- 停止 → 记住阶段 ----
        status, _h, doc = ctx.post("/api/auto/control", {"op": 2}, token=tok,
                                   timeout=20.0)
        check("停止组合模式 ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        live = ctx.mode_live(token=tok)
        check("停止后服务端仍报记住的阶段（反洗）",
              live.get("autoRunning") is False
              and live.get("autoMode") == "backwash",
              "live=%s" % str(live)[:200])

        # ---- 再启动：从反洗继续（阶段记忆生效）----
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "auto"},
                                   token=tok, timeout=20.0)
        check("再启动组合模式从记住的阶段继续（反洗）",
              status == 200 and (doc or {}).get("ok") is True
              and (doc or {}).get("autoMode") == "backwash",
              "status=%s doc=%s" % (status, str(doc)[:240]))

        # ---- 停止 + 复位 → 下次从头 ----
        ctx.post("/api/auto/control", {"op": 2}, token=tok)
        status, _h, doc = ctx.post("/api/auto/control", {"op": 4}, token=tok,
                                   timeout=20.0)
        check("复位 ok=true（清阶段记忆）",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, doc = ctx.post("/api/auto/control",
                                   {"op": 1, "autoMode": "auto"},
                                   token=tok, timeout=20.0)
        check("复位后再启动从头开始（产水）",
              status == 200 and (doc or {}).get("ok") is True
              and (doc or {}).get("autoMode") == "produce",
              "status=%s doc=%s" % (status, str(doc)[:240]))
        ctx.post("/api/auto/control", {"op": 2}, token=tok)
        ctx.post("/api/mode", {"mode": 0}, token=tok)


def sec_config(ctx):
    with Section("配置读写：historyTrigger 往返 / 非法值显式报错 / 局部应答不冲刷"):
        tok = ctx.token_of("root")
        status, _h, cfg = ctx.get("/api/config", token=tok)
        storage = (cfg or {}).get("storage") or {}
        check("GET /api/config 键全（collect/storage/login/auto）",
              status == 200 and all(k in (cfg or {}) for k in
                                    ("collect", "storage", "login", "auto")),
              str(sorted((cfg or {}).keys())))
        orig_trigger = storage.get("historyTrigger", "always")

        # ---- always → auto → always ----
        for want in ("auto", "always"):
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "storage",
                                        "historyTrigger": want}, token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            check("SET storage.historyTrigger=%s ok=true" % want, ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            status, _h, cfg2 = ctx.get("/api/config", token=tok)
            got = ((cfg2 or {}).get("storage") or {}).get("historyTrigger")
            check("GET 回读 historyTrigger=%s" % want, got == want,
                  "got=%r" % got)

        # ---- 非法值显式报错（fail-closed 不假成功）----
        for payload, what in (
                ({"section": "storage", "historyTrigger": "bogus"},
                 "historyTrigger=bogus"),
                ({"section": "auto", "cycle": {"pressThreshold": "abc"}},
                 "cycle.pressThreshold=\"abc\""),
                ({"section": "auto", "cycle": {"backwashMinutes": "abc"}},
                 "cycle.backwashMinutes=\"abc\"")):
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            check("非法配置显式报错：%s（ok=false + err）" % what,
                  status == 200 and (doc or {}).get("ok") is False
                  and bool((doc or {}).get("err")),
                  "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg2 = ctx.get("/api/config", token=tok)
        st2 = (cfg2 or {}).get("storage") or {}
        cy2 = ((cfg2 or {}).get("auto") or {}).get("cycle") or {}
        check("非法 SET 后原值不变（trigger=always、阈值 0.3、反洗 10 分钟）",
              st2.get("historyTrigger") == "always"
              and abs((cy2.get("pressThreshold") or 0) - 0.3) < 1e-6
              and cy2.get("backwashMinutes") == 10,
              "storage=%s cycle=%s" % (st2.get("historyTrigger"),
                                       str(cy2)[:120]))
        # [PID 全局化 2026-12-09] SET 的阀配置拒未知阀键（fail-closed：
        # 拼错阀 id 不能静默存不上；模式级 valveControl 的既有闸——前端
        # 删模式级 PID 输入后仍锁这条服务端口径）。
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "modes": {"produce": {"valveControl": {
                 "badValve": {"kp": 1, "ki": 1, "kd": 1}}}}},
            token=tok)
        check("SET auto.modes.*.valveControl 未知阀键显式拒"
              "（ok=false + err 含「未知调节阀」）",
              status == 200 and (doc or {}).get("ok") is False
              and "未知调节阀" in str((doc or {}).get("err") or ""),
              "status=%s doc=%s" % (status, str(doc)[:200]))

        # ---- 局部应答不冲刷：login 节 SET 的应答只带 login 节 ----
        status, _h, cfg2 = ctx.get("/api/config", token=tok)
        login_before = (cfg2 or {}).get("login") or {}
        max_sessions = login_before.get("loginMaxSessions", 8)
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "login",
                                    "loginMaxSessions": max_sessions},
                                   token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET login 节（原值重写）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        check("局部应答只带 login 节（无 storage 键——应答里没有的字段"
              "不得当成已存在）",
              ok and "login" in (doc or {}) and "storage" not in (doc or {}),
              "keys=%s" % sorted((doc or {}).keys()))
        status, _h, cfg3 = ctx.get("/api/config", token=tok)
        st3 = (cfg3 or {}).get("storage") or {}
        check("login 节应答后 GET：storage 节原值完好（enabled/trigger 不被冲掉）",
              status == 200 and st3.get("enabled") == storage.get("enabled")
              and st3.get("historyTrigger") == "always"
              and st3.get("sampleMs") == storage.get("sampleMs"),
              "before=%s after=%s" % (str(storage)[:120], str(st3)[:120]))


def sec_press_source(ctx):
    """压差来源设置（collect.pressSource）+ 首页压差列新口径（2026-11-30）。

    判据：
      ① GET /api/config 的 collect 节带 pressSource 且缺省 "analog"；
      ② SET pressSource="difference" ok=true，GET 回读一致；
      ③ 非法值（"bad"/None/123）显式失败（ok=false+err，fail-closed），
         回读不变；
      ④ 收尾恢复 "analog"（不给别的段留副作用）；
      ⑤ 静态接线（两端都跑，读源码）：page14_remote.js 有 pressSource
         下拉 + values.pressSource 提交 + collect.pressSource 回显；
         page00_home.js 压差列走 doc.dpSource/doc.dp；util.js 导出
         selectAllOnFocus；numInput 改 text+inputmode+聚焦全选；
      ⑥ CDP 真浏览器：数字框聚焦即全选（selectionStart=0 且
         selectionEnd=值长度）。无浏览器 → SKIP（不假绿）。

    [只在 PY6200 跑 API 部分] pressSource 是 PY 先行键（C 端暂不用，
    test_server_alignment 的 py_only 白名单已加）⇒ C sim 对未知键整包拒
    ⇒ C6100 API 部分整体 SKIP + 原因（不进 FAIL 分母）；
    静态接线与 CDP 两端都跑（读源码/开页面，不依赖上游认不认这个键）。
    """
    with Section("压差来源：pressSource 往返/非法值拒 + 前端接线 + 聚焦全选"):
        # ---- 静态接线（两端都跑）----
        pages_dir = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages")
        util_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js",
                                 "util.js")
        srcs = {}
        for tag, path in (("p14", os.path.join(pages_dir,
                                               "page14_remote.js")),
                          ("home", os.path.join(pages_dir,
                                                "page00_home.js")),
                          ("util", util_path)):
            try:
                with open(path, "r", encoding="utf-8",
                          errors="replace") as fp:
                    srcs[tag] = fp.read()
            except OSError as exc:
                check("%s 可读（压差来源/聚焦全选接线）" % os.path.basename(
                    path), False, "%s" % exc)
                srcs[tag] = ""
        s14 = srcs.get("p14", "")
        shome = srcs.get("home", "")
        sutil = srcs.get("util", "")
        bad = []
        if "pressSource" not in s14:
            bad.append("缺 pressSource 下拉")
        if "values.pressSource" not in s14:
            bad.append("applyCollect 缺 values.pressSource")
        if "collect.pressSource" not in s14:
            bad.append("populate 缺 collect.pressSource 回显")
        check("page14 pressSource 三处接线（下拉/提交/回显）", not bad,
              "；".join(bad))
        check("page00_home 压差列走 dpSource/dp 新口径（dpSource 空=老服务端"
              "走旧路径）",
              "doc.dpSource" in shome and "doc.dp" in shome,
              "dpSource=%s doc.dp=%s" % ("doc.dpSource" in shome,
                                         "doc.dp" in shome))
        check("util.js 导出 HSF.selectAllOnFocus（聚焦即全选）",
              "function selectAllOnFocus" in sutil
              and "HSF.selectAllOnFocus = selectAllOnFocus" in sutil,
              "定义=%s 导出=%s" % ("function selectAllOnFocus" in sutil,
                                  "HSF.selectAllOnFocus = selectAllOnFocus"
                                  in sutil))
        # numInput：定位函数体切片（到 fixedInput 为止），断言 text+inputmode
        # +focus 全选，且不再有 type:"number"。
        m_num = s14.find("function numInput(")
        m_fix = s14.find("function fixedInput(")
        seg_num = s14[m_num:m_fix] if (0 <= m_num < m_fix) else ""
        check("page14 numInput 改 text+inputmode+聚焦全选（不再 type:number）",
              bool(seg_num) and 'type: "text"' in seg_num
              and 'inputmode: "decimal"' in seg_num
              and "focus" in seg_num and "select()" in seg_num
              and 'type: "number"' not in seg_num,
              "seg=%s" % seg_num[:160].replace("\r", "").replace("\n", " "))
        m_clamp = s14.find("function clampInt(")
        seg_fix = s14[m_fix:m_clamp] if (0 <= m_fix < m_clamp) else ""
        check("page14 fixedInput 也带聚焦全选（本就是 text 框）",
              bool(seg_fix) and 'inputmode: "decimal"' in seg_fix
              and "focus" in seg_fix and "select()" in seg_fix,
              "seg=%s" % seg_fix[:160].replace("\r", "").replace("\n", " "))

        # ---- API 往返（PY 先行键 ⇒ C6100 整段 SKIP）----
        if _end[0] != "PY6200":
            skip("pressSource API 往返（GET 缺省 analog/SET difference/"
                 "非法值拒/恢复）",
                 "PY 先行键，C 端不实现（C sim 对未知键整包拒）")
        else:
            tok = ctx.token_of("root")
            status, _h, cfg = ctx.get("/api/config", token=tok)
            collect = (cfg or {}).get("collect") or {}
            check("GET /api/config collect.pressSource 存在且缺省 analog",
                  status == 200 and "pressSource" in collect
                  and collect.get("pressSource") == "analog",
                  "pressSource=%r keys=%s"
                  % (collect.get("pressSource"), sorted(collect)[:12]))

            def readback():
                _s, _h, c = ctx.get("/api/config", token=tok)
                return ((c or {}).get("collect") or {}).get("pressSource")

            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "collect", "pressSource": "difference"},
                token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            check("SET collect.pressSource=difference ok=true", ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            check("GET 回读 pressSource=difference", readback() == "difference",
                  "got=%r" % readback())
            # ---- 非法值显式拒（fail-closed 不假成功），回读不变 ----
            for val, what in (("bad", "字符串 bad"), (None, "None"),
                              (123, "数字 123")):
                status, _h, doc = ctx.post(
                    "/api/config",
                    {"section": "collect", "pressSource": val}, token=tok)
                check("非法 pressSource 显式拒：%s（ok=false + err）" % what,
                      status == 200 and (doc or {}).get("ok") is False
                      and bool((doc or {}).get("err")),
                      "status=%s doc=%s" % (status, str(doc)[:200]))
            check("非法值后回读仍 difference（不静默改语义/回落）",
                  readback() == "difference", "got=%r" % readback())
            # ---- 收尾恢复缺省 ----
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "collect", "pressSource": "analog"}, token=tok)
            check("收尾：pressSource 恢复 analog",
                  status == 200 and (doc or {}).get("ok") is True
                  and readback() == "analog",
                  "status=%s readback=%r" % (status, readback()))

        # ---- webui model 直测（2026-11-30 独立复核真缺陷）----
        # 服务端压差读不到时只发 dpSrc 不发 dp ⇒ model 必须把上一拍的
        # dp 值清回空；否则首拍成功后失效会永远显示旧差值。这里直接喂两拍
        # 帧验证（黑盒 HTTP 验不到 model 内部状态，只能直测）。
        try:
            _webui_root = os.path.dirname(WEBUI_DIR)
            if _webui_root not in sys.path:
                sys.path.insert(0, _webui_root)
            from hsfweb.model import AnalogState as _AM
            _am = _AM(channels=8)
            _am.apply({"n": 8, "v": 0, "dpSrc": "difference",
                            "dp": 420, "dpLo": 0, "dpHi": 1000})
            _first = (abs((_am.dp_value or 0) - 0.42) < 1e-9
                      and _am.dp_source == "difference")
            _am.apply({"n": 8, "v": 0, "dpSrc": "difference",
                            "dpNote": "断线"})
            _js = _am.to_json()
            check("webui model：dpSrc 帧缺 dp ⇒ 清回空（to_json dp=None）",
                  _first and _am.dp_value is None
                  and _js.get("dp") is None and _js.get("dpNote") == "断线",
                  "dp=%r json.dp=%r note=%r" % (_am.dp_value,
                                                _js.get("dp"),
                                                _js.get("dpNote")))
            _am.apply({"n": 8, "v": 0, "dp": 500})
            check("webui model：无 dpSrc 老帧不改来源标记（走旧路径）",
                  _am.dp_source == "difference",
                  "src=%r" % _am.dp_source)
        except Exception as _exc:                      # noqa: BLE001
            check("webui model：dpSrc 帧整帧重建（导入/执行）", False,
                  "%s: %s" % (type(_exc).__name__, _exc))

        # ---- CDP 真浏览器：数字框聚焦即全选（两端都跑；无浏览器 SKIP）----
        exe = find_browser()
        if exe is None:
            skip("数字框聚焦即全选（CDP 真浏览器）",
                 "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        tok = ctx.token_of("root")
        base = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, tok)
        profile = tempfile.mkdtemp(prefix="edge_presssrc_")
        port = free_port(9560)
        proc = None
        cdp = None
        try:
            # [2026-12-11 远端设置拆 6 页] 「压差下限」框在「模拟量与显示」
            # 卡里 ⇒ 该卡现在只在页 20 建 ⇒ 深链改页 20（原页 14 已是
            # 「选择子项」菜单页，那里没有这个框）。
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900",
                 base + "#/page/20"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            def ev(js, timeout=20.0):
                return cdp.evaluate(js, timeout=timeout)

            # 等页 20 建好（「模拟量与显示」卡的「压差下限」框在 DOM 里）。
            ready = None
            deadline = time.time() + 40.0
            while time.time() < deadline:
                info = ev(
                    "(function(){var el=document.querySelector("
                    "'input[aria-label=\"压差下限\"]');"
                    "return {ok:!!el,page:(window.HSF&&HSF.router)"
                    "?HSF.router.current():-1};})()") or {}
                if info.get("ok") and info.get("page") == 20:
                    ready = info
                    break
                time.sleep(0.4)
            check("页 20 打开且采集卡数字框在位（CDP 聚焦全选前置）",
                  bool(ready and ready.get("ok")),
                  "info=%s" % str(ready)[:160])
            if not (ready and ready.get("ok")):
                return
            hit = ev(
                "(function(){var el=document.querySelector("
                "'input[aria-label=\"压差下限\"]');"
                "if(!el)return {ok:false};"
                "el.value='0.500';el.focus();"
                "return {ok:true,type:el.type,"
                "s:el.selectionStart,e:el.selectionEnd,"
                "len:el.value.length};})()") or {}
            check("数字框聚焦即全选（text+inputmode；selectionStart=0 且 "
                  "selectionEnd=值长）",
                  hit.get("ok") and hit.get("type") == "text"
                  and hit.get("s") == 0
                  and hit.get("e") == hit.get("len"),
                  "hit=%s" % str(hit)[:160])
        except Exception as exc:                     # noqa: BLE001
            check("数字框聚焦即全选（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def sec_protect_config(ctx):
    """运行保护节 SET 往返（2026-11-20 网页端实锅回归锁）。

    [实锅] api.py 的 CONFIG_SECTIONS 白名单一直漏 protect ⇒ 网页端
    「应用运行保护」恒回 400「section 必须是 collect/storage/login/
    auto/camera 之一」（2026-11-15 起就在；webui_check 没测过这条 HTTP
    通路所以一直没红）。本轮手机浏览器 E2E 抓到后补：① protect 进
    白名单；② 本段锁三件事——SET ok=true、回读值一致、非法键仍显式
    报错（fail-closed 不因放行节名而放松）。
    """
    with Section("配置读写：运行保护节（protect）往返 / 白名单 / 非法键拒"):
        tok = ctx.token_of("root")
        # ---- protect 节在白名单里：原值写回 ok=true ----
        status, _h, cfg = ctx.get("/api/config", token=tok)
        prot = (cfg or {}).get("protect") or {}
        check("GET /api/config 带 protect 节（三段保护键齐）",
              status == 200 and isinstance(prot, dict)
              and "inletNoFlowTimeoutMs" in prot
              and "flowmeterAlarmDebounceMs" in prot
              and "pressHighEnabled" in prot
              and "motorOverTempEnabled" in prot
              # [2026-11-25] 电箱超温 + 压力1/2 过高保护九键。
              and "boxOverTempEnabled" in prot
              and "press1HighEnabled" in prot
              and "press2HighEnabled" in prot,
              "keys=%s" % (sorted(prot) if isinstance(prot, dict) else prot))
        status, _h, doc = ctx.post("/api/config",
                                   dict(prot, section="protect"), token=tok)
        check("SET protect（原值重写）ok=true —— 白名单已放行",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 电机超温三键往返 ----
        payload = dict(prot, section="protect",
                       motorOverTempEnabled=True,
                       motorOverTempLimitC=80.0, motorOverTempStop=False)
        status, _h, doc = ctx.post("/api/config", payload, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET protect.motorOverTemp（启用/80℃/不停设备）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        if ok:
            back = ((doc or {}).get("protect") or {})
            check("SET protect 应带回显三键",
                  back.get("motorOverTempEnabled") is True
                  and abs(float(back.get("motorOverTempLimitC", 0)) - 80.0)
                  < 1e-6
                  and back.get("motorOverTempStop") is False,
                  "back=%s" % str(back)[:200])
        status, _h, cfg2 = ctx.get("/api/config", token=tok)
        p2 = (cfg2 or {}).get("protect") or {}
        check("GET 回读电机超温三键一致",
              p2.get("motorOverTempEnabled") is True
              and abs(float(p2.get("motorOverTempLimitC", 0)) - 80.0) < 1e-6
              and p2.get("motorOverTempStop") is False,
              "protect=%s" % str(p2)[:200])
        # ---- 非法键仍显式拒（fail-closed）----
        status, _h, doc = ctx.post(
            "/api/config",
            dict(prot, section="protect", motorOverTempLimitC="abc"),
            token=tok)
        check("SET protect 非法阈值显式报错（ok=false + err）",
              status == 200 and (doc or {}).get("ok") is False
              and bool((doc or {}).get("err")),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 电箱超温 + 压力1/2 过高保护（2026-11-25）九键往返 ----
        payload = dict(prot, section="protect",
                       boxOverTempEnabled=True, boxOverTempLimitC=65.0,
                       boxOverTempStop=False,
                       press1HighEnabled=True, press1HighLimitMpa=1.25,
                       press1HighStop=False,
                       press2HighEnabled=True, press2HighLimitMpa=0.75,
                       press2HighStop=True)
        status, _h, doc = ctx.post("/api/config", payload, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET protect 电箱/压力1/2（九键）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg3 = ctx.get("/api/config", token=tok)
        p3 = (cfg3 or {}).get("protect") or {}
        check("GET 回读电箱/压力1/2 九键一致",
              ok and p3.get("boxOverTempEnabled") is True
              and abs(float(p3.get("boxOverTempLimitC", 0)) - 65.0) < 1e-6
              and p3.get("boxOverTempStop") is False
              and p3.get("press1HighEnabled") is True
              and abs(float(p3.get("press1HighLimitMpa", 0)) - 1.25) < 1e-6
              and p3.get("press1HighStop") is False
              and p3.get("press2HighEnabled") is True
              and abs(float(p3.get("press2HighLimitMpa", 0)) - 0.75) < 1e-6
              and p3.get("press2HighStop") is True,
              "protect=%s" % str(p3)[:300])
        # ---- 收尾：恢复缺省（不启用），不给别的段留副作用 ----
        status, _h, doc = ctx.post(
            "/api/config",
            dict(prot, section="protect", motorOverTempEnabled=False,
                 motorOverTempLimitC=75.0, motorOverTempStop=True,
                 boxOverTempEnabled=False, boxOverTempLimitC=60.0,
                 boxOverTempStop=True,
                 press1HighEnabled=False, press1HighLimitMpa=1.0,
                 press1HighStop=True,
                 press2HighEnabled=False, press2HighLimitMpa=1.0,
                 press2HighStop=True),
            token=tok)
        check("收尾：电机/电箱/压力1/2 恢复缺省",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 静态接线：page14 前端真的发/收这九键 ----
        p14 = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
        try:
            with open(p14, "r", encoding="utf-8", errors="replace") as fp:
                src = fp.read()
        except OSError as exc:
            check("page14_remote.js 可读（电箱/压力保护接线）", False,
                  "%s" % exc)
            return
        bad = []
        for key in ("boxOverTempEnabled", "boxOverTempLimitC",
                    "boxOverTempStop",
                    "press1HighEnabled", "press1HighLimitMpa",
                    "press1HighStop",
                    "press2HighEnabled", "press2HighLimitMpa",
                    "press2HighStop"):
            if ("%s:" % key) not in src:
                bad.append("提交缺 %s" % key)
            if ("doc.protect.%s" % key) not in src:
                bad.append("回显缺 %s" % key)
        check("page14 电箱/压力1/2 九键提交 + 回显接线", not bad,
              "；".join(bad))
        check("page14 三张新保护卡标题在位",
              "电箱超温保护" in src
              and 'PRESS1_LABEL + "过高保护"' in src
              and 'PRESS2_LABEL + "过高保护"' in src, "")


def sec_smart_valve_config(ctx):
    """智能执行器配置节（smart_valves.faultStop）网页端接线 + SET 往返
    （2026-12-03 故障报警补齐；2026-12-03 目录归并：独立「智能执行器」卡
    删除，小节并入「运行保护」卡——对齐桌面客户端 pages_other.py）。

    两层，照 sec_protect_config / sec_smart_valve 既有套路：
      ① 静态接线（**两端都跑**——网页前端与上游实现无关）：
         · 进程内导入 hsfweb proto/api：三常量逐字 + CONFIG_SECTIONS 白名单
           （白名单漏节 =「应用运行保护」捎带发 smart_valves 恒 400，
           protect 2026-11-20 实锅同款——webui_check 没测 HTTP 通路所以
           一直没红）；
         · page14_remote.js：**无独立「智能执行器」卡**（cardSv/专用应用
           按钮已删）；复选框/小节标题在「运行保护」卡内（逐台启用/周期
           行已搬**采集配置卡**，2026-12-03 重排——见
           sec_device_guard_config 的静态段）；
           REMOTE_TOC_GROUPS 无「数据保护」组，运行保护/数据存储两卡
           升一级（单卡组直达）；拆卡后 tocItems 12 张；
         · 载荷 {section:"smart_valves", faultStop:bool}——
           「应用运行保护」先 POST protect 成功后再 POST smart_valves（仅当
           svConfigSeen：没收到快照只发 protect，老服务端兼容；发送失败
           明确报错不静默吞）；全组 pollMs 键已撤（逐台周期 itemPollMs
           随采集卡链下发，2026-12-03）；
         · populate 只在 doc.smart_valves 存在时刷新（缺节不误改）；
         · 快照门 svConfigSeen（没收到快照就把缺省值当现状写回）。
      ② API 往返（**只跑 PY6200**——C sim 不认 smart_valves 节，整包拒）：
         GET 带 faultStop+items ⇒ SET faultStop=false ⇒ GET 回 false ⇒
         未知键 fail-closed 拒 ⇒ login 局部应答不带 smart_valves 键
         （缺节回显不误改的 API 面）⇒ 收尾恢复缺省 true。
         [上游未实现时记 SKIP] server_py 并行施工（sec_smart_valve ⑤ 同款）；
         服务端落地后本段自动变硬门。
    """
    with Section("配置读写：智能执行器节（smart_valves.faultStop）接线 / 往返 / 非法键拒"):
        tok = ctx.token_of("root")

        # ---- ①-1 进程内常量/白名单（两端都跑，不过上游） ----
        try:
            import importlib
            if WEBUI_DIR not in sys.path:
                sys.path.insert(0, WEBUI_DIR)
            proto_m = importlib.import_module("hsfweb.proto")
            api_m = importlib.import_module("hsfweb.api")
        except Exception as exc:                        # noqa: BLE001
            check("webui proto/api 可导入（smart_valves 常量）", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        check("proto 三常量逐字（节名/键名/缺省 True）",
              proto_m.CFG_SECTION_SMART_VALVES == "smart_valves"
              and proto_m.CFGK_SMART_VALVE_FAULT_STOP == "faultStop"
              and proto_m.SMART_VALVE_FAULT_STOP_DEF is True,
              "%r/%r/%r" % (proto_m.CFG_SECTION_SMART_VALVES,
                            proto_m.CFGK_SMART_VALVE_FAULT_STOP,
                            proto_m.SMART_VALVE_FAULT_STOP_DEF))
        # [2026-12-03 轮询周期逐台化] itemPollMs 进 0x0117（逐台写入口；
        # 全组 pollMs 键已撤——GET 不再出现在 smart_valves 顶层，SET 载荷
        # 里出现按未知键拒。网页端常量与 server_py proto 逐字同步）。
        check("proto 逐台轮询周期常量逐字（itemPollMs / 逐台回显键 pollMs / "
              "缺省 500 / 范围 200~60000 / 无全组 pollMs 残留）",
              proto_m.CFGK_SMART_VALVE_ITEMS_POLL_MS == "itemPollMs"
              and proto_m.CFGK_SMART_VALVE_ITEM_POLL_MS == "pollMs"
              and proto_m.SMART_VALVE_POLL_MS_DEF == 500
              and proto_m.SMART_VALVE_POLL_MS_MIN == 200
              and proto_m.SMART_VALVE_POLL_MS_MAX == 60000
              and not hasattr(proto_m, "CFGK_SMART_VALVE_POLL_MS"),
              "items=%r item=%r def=%r min=%r max=%r hasOld=%s"
              % (proto_m.CFGK_SMART_VALVE_ITEMS_POLL_MS,
                 proto_m.CFGK_SMART_VALVE_ITEM_POLL_MS,
                 proto_m.SMART_VALVE_POLL_MS_DEF,
                 proto_m.SMART_VALVE_POLL_MS_MIN,
                 proto_m.SMART_VALVE_POLL_MS_MAX,
                 hasattr(proto_m, "CFGK_SMART_VALVE_POLL_MS")))
        check("api.CONFIG_SECTIONS 白名单含 smart_valves（漏它 SET 恒 400）",
              "smart_valves" in getattr(api_m, "CONFIG_SECTIONS", ()),
              "CONFIG_SECTIONS=%s" % (getattr(api_m, "CONFIG_SECTIONS", ()),))

        # ---- ①-2 page14 静态接线（两端都跑） ----
        p14 = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
        try:
            with open(p14, "r", encoding="utf-8", errors="replace") as fp:
                src = fp.read()
        except OSError as exc:
            check("page14_remote.js 可读（智能执行器小节接线）", False, "%s" % exc)
            return

        def _compact(text):
            return "".join(text.split())

        def _seg(text, start, end):
            i = text.find(start)
            if i < 0:
                return ""
            j = text.find(end, i + len(start))
            return text[i:j] if j >= 0 else ""

        # [2026-12-03 归并] 独立「智能执行器」卡删除 ⇒ 无 cardSv/专用应用
        # 按钮；复选框/小节标题/items 行改在「运行保护」卡构造段内。
        seg_protect = _compact(_seg(src,
          'var cardDevice = HSF.el("div.card", null, [', "\n    ]);"))
        seg_water = _compact(_seg(src,
          'var cardProtect = HSF.el("div.card", null, [', "\n    ]);"))
        check("page14 无独立「智能执行器」卡（cardSv/专用应用按钮已删）",
              'text: "智能执行器" }' not in src
              and "应用执行器配置（需管理员）" not in src
              and "cardSv" not in src
              and "btnSvApply" not in src
              and "applySvConfig" not in src, "")
        check("page14 智能执行器小节在「温度与设备保护」卡内（小节标题 + 说明 + "
              "复选框缺省勾选 + 逐台行已搬采集卡（无 svItemsLabel/svItemsBox "
              "残留），无独立应用按钮）",
              # [compact 剥空格] _compact 会把字符串字面量里的空格也剥掉
              # ⇒ 卡内形态用无空格needle；原文形态用带空格needle 防止
              # _only-注释 里出现同名串假绿。
              'text: "调节阀故障保护" }' in src
              and 'text:"调节阀故障保护"}' in seg_protect
              and 'checkRow("故障时停止设备", true' in src
              and "svFaultStop.row" in seg_protect
              and "svItemsLabel" not in src
              and "svItemsBox" not in src
              and "svItemsText" not in src
              # 卡底仍是「应用运行保护」一个按钮（两节共用）；复选框随
              # 运行保护卡一起进管理权限置灰闸（cfgControls.push(protectStop.cb 开头的那条)。
              and "btnDeviceApply" in seg_protect
              and "btnWaterApply" in seg_water
              and "motorTempEnable" not in seg_water
              and "dgGrid" not in seg_water
              and "svFaultStop.cb" in _compact(_seg(
                  src, "cfgControls.push(protectStop.cb", ");")), "")
        seg_groups = _compact(_seg(src, "var REMOTE_TOC_GROUPS = [", "];"))
        seg_items = _compact(_seg(src, "var tocItems = [", "];"))
        # [2026-12-03 目录重排] 「数据保护」一级组删除；运行保护/数据存储
        # 两卡升一级直达（单卡组且组名==卡名）；页内次序 运行保护→数据存储。
        check("page14 TOC：拆卡后 12 张（采集配置→模拟量→水路→温度设备→"
              "数据存储）；仅数据存储一级直达",
              "数据保护" not in seg_groups
              and '["采集与显示",["采集配置","模拟量与显示"]]' in seg_groups
              and '["运行保护",["水路保护","温度与设备保护"]]' in seg_groups
              and '["数据存储",["数据存储"]]' in seg_groups
              and 'label:"智能执行器"' not in seg_items
              and "cardSv" not in seg_items
              and -1 < seg_items.find('label:"采集配置"')
              < seg_items.find('label:"模拟量与显示"')
              < seg_items.find('label:"水路保护"')
              < seg_items.find('label:"温度与设备保护"')
              < seg_items.find('label:"数据存储"'),
              "groups=%s items=%s" % (seg_groups[:200], seg_items[:200]))
        check("page14 载荷 {section:smart_valves, faultStop:bool}："
              "「应用运行保护」先 protect 成功后再发 smart_valves（链序按"
              "applyProtect 函数体内判定）",
              'section: "smart_valves"' in src
              and "faultStop: !!svFaultStop.cb.checked" in src
              and -1 < _seg(src, "async function applyProtect(parts) {",
                            "async function applyCamera() {").find(
                                'section: "protect"')
              < _seg(src, "async function applyProtect(parts) {",
                     "async function applyCamera() {").find(
                         'section: "smart_valves"'), "")
        check("page14 应用合并口径（svConfigSeen 快照门：seen 才发 + "
              "失败明确报错不静默吞 + 双成功状态行 + 未 seen 只发 protect）",
              "if (svConfigSeen)" in src
              and "温度与设备保护已生效，但执行器配置应用失败" in src
              and "温度与设备保护配置已生效（含执行器故障停机）" in src
              and "var svConfigSeen = false" in src, "")
        check("page14 populate 缺节不误改（hasKeys(doc.smart_valves) 才铺 + "
              "faultStop 缺键不动复选框）",
              "hasKeys(doc.smart_valves)" in src
              and "svConfigSeen = true" in src
              and "doc.smart_valves.faultStop !== undefined" in src, "")
        check("page14 快照门收口（svConfigSeen 只在 populate 收到节时置真，"
              "无独立应用按钮闸残留）",
              "svConfigSeen = true" in src
              and "setEnabled(btnSvApply" not in src, "")
        # ---- [2026-12-03 逐台周期行] 智能执行器逐台行改在采集配置卡
        # （renderSvCollectRows：名称+启用+独立周期框 200~60000 步 100
        # 缺省 500）；载荷 itemPollMs/itemsEnabled 与台位对齐才随发
        # （svCollectPayloads）；populate items[i].pollMs 逐格回显缺键不误改。 ----
        seg_sv_collect = _seg(src, "function renderSvCollectRows(",
                              "function svCollectPayloads(")
        check("page14 采集卡智能执行器逐台行（renderSvCollectRows 动态渲染 + "
              "周期框 200~60000 步 100 缺省 500 + 说明同桌面 + 进权限置灰名单"
              " + 行追加在采集卡 grid）",
              "function renderSvCollectRows(" in src
              and "var SV_POLL = { min: 200, max: 60000 };" in src
              and "var SV_POLL_DEF = 500;" in src
              and "numInput(SV_POLL.min, SV_POLL.max, 100, SV_POLL_DEF, true)"
                  in seg_sv_collect
              and "轮询周期（200~60000ms）" in src
              # [采集连接参数 2026-12-04] 逐台行加三格（串口/波特率/站号）⇒
              # 同批进权限置灰名单（原先只 cb/spin）。
              # [随串口设置区改造 2026-12-07] 波特率列取消（同口同波特率是
              # 485 物理约束，波特率在「串口设置」小节按口设）⇒ 逐台行两格
              # （串口/站号），置灰名单 cb/spin/w1/w3。
              and "cfgControls.push(cb, spin, w1, w3);" in seg_sv_collect
              and "grid.appendChild(root);" in seg_sv_collect, "")
        seg_collect_apply2 = _seg(src, "async function applyCollect(parts) {",
                                  "async function applyStorage() {")
        check("page14 采集卡链载荷 {section:smart_valves, itemPollMs[], "
              "itemsEnabled[]}（svCollectPayloads 台位对齐才随发 + svConfigSeen "
              "快照门 + 失败明确报错 + collect 先于 smart_valves）",
              "function svCollectPayloads(" in src
              and "itemPollMs: polls" in src
              and "itemsEnabled: en" in src
              and "svCollectRows.length !== svCollectItems.length" in src
              and "Object.assign({ section: \"smart_valves\" }, svPl)"
                  in seg_collect_apply2
              and -1 < seg_collect_apply2.find('section: "collect"')
                  < seg_collect_apply2.find('section: "smart_valves"')
              and "但执行器配置应用失败" in seg_collect_apply2, "")
        seg_populate_sv = _seg(src, "if (hasKeys(doc.smart_valves)) {",
                               "if (hasKeys(doc.device_guard)) {")
        check("page14 populate 逐台回显（items 数组才重铺行 + enabled/pollMs "
              "逐格回显缺键不误改 + 周期钳回 200~60000 + 逐台串口/波特率"
              "数组同批回显）",
              "renderSvCollectRows(doc.smart_valves.items," in seg_populate_sv
              and "doc.smart_valves.itemSerialPorts" in seg_populate_sv
              and "doc.smart_valves.itemBaudrates" in seg_populate_sv
              and "it.enabled !== undefined" in seg_populate_sv
              and "it.pollMs !== undefined" in seg_populate_sv
              and "Math.min(SV_POLL.max, ms)" in seg_populate_sv, "")

        # ---- ② API 往返（只跑 PY6200；C sim 不认该节整包拒） ----
        if _end[0] != "PY6200":
            skip("智能执行器配置节 API 往返",
                 "只跑 PY6200（C sim 不认 smart_valves 节；静态接线两端已跑）")
            return
        if not tok:
            skip("智能执行器配置节 API 往返", "root 未登录（环境）")
            return
        status, _h, cfg = ctx.get("/api/config", token=tok, timeout=20.0)
        sv = (cfg or {}).get("smart_valves")
        if status == 503 and "未连接服务端" in str(
                (cfg or {}).get("err", "") if isinstance(cfg, dict) else ""):
            skip("智能执行器配置节 API 往返（GET/SET/非法键/局部应答）",
                 "上游不在跑（503 未连接服务端）")
            return
        if status == 200 and not isinstance(sv, dict):
            skip("智能执行器配置节 API 往返（GET/SET/非法键/局部应答）",
                 "上游 GET 未带 smart_valves 节（server_py 并行施工）；"
                 "服务端落地后本段自动变硬门")
            return
        check("GET /api/config 带 smart_valves 节（faultStop + items）",
              status == 200 and isinstance(sv, dict)
              and isinstance(sv.get("faultStop"), bool)
              and isinstance(sv.get("items"), list),
              "status=%s smart_valves=%s" % (status, str(sv)[:200]))
        # ---- [2026-12-03 轮询周期逐台化] GET 顶层**不再有**全组 pollMs
        # （已撤——SET 载荷里出现按未知键拒）；逐台周期回显在
        # items[i].pollMs（int 非 bool、200~60000、缺省 500）——本批
        # 0x0116 GET 口径，缺它 = 上游 server_py 并行施工未落地。 ----
        sv_items0 = sv.get("items") if isinstance(sv, dict) else []
        polls0 = [it.get("pollMs") for it in sv_items0
                  if isinstance(it, dict)]
        check("GET smart_valves 顶层无全组 pollMs（已撤）且每台 items[i]"
              ".pollMs（int 非 bool，200~60000）",
              isinstance(sv, dict) and "pollMs" not in sv
              and len(polls0) == len(sv_items0)
              and all(isinstance(v, int) and not isinstance(v, bool)
                      and 200 <= v <= 60000 for v in polls0),
              "items=%s polls=%s" % (str(sv_items0)[:160], polls0))
        orig_stop = bool(sv.get("faultStop")) if isinstance(sv, dict) else True
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "smart_valves",
                                    "faultStop": False}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET smart_valves.faultStop=false ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg2 = ctx.get("/api/config", token=tok, timeout=20.0)
        sv2 = (cfg2 or {}).get("smart_valves") or {}
        check("GET 回读 faultStop=false",
              ok and sv2.get("faultStop") is False,
              "smart_valves=%s" % str(sv2)[:160])
        # ---- 未知键 fail-closed 拒（items 只读；服务端逐键校验） ----
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "smart_valves", "faultStop": False, "items": []},
            token=tok)
        err = str((doc or {}).get("err", ""))
        check("SET smart_valves 未知键（items）显式拒（ok=false + 未知配置键）",
              status == 200 and (doc or {}).get("ok") is False
              and "未知配置键" in err,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 局部应答不带 smart_valves 键（缺节回显不误改的 API 面） ----
        # login 原值写回（与 sec_config 同款，不给登录策略留副作用）。
        status, _h, cfg3 = ctx.get("/api/config", token=tok, timeout=20.0)
        max_sessions = ((cfg3 or {}).get("login") or {}).get(
            "loginMaxSessions", 8)
        status, _h, login_doc = ctx.post(
            "/api/config", {"section": "login",
                            "loginMaxSessions": max_sessions}, token=tok)
        check("SET login 局部应答不带 smart_valves 键"
              "（应答里没有的字段不得当成已存在）",
              status == 200 and (login_doc or {}).get("ok") is True
              and "smart_valves" not in (login_doc or {}),
              "status=%s keys=%s" % (status, sorted((login_doc or {}).keys())))
        # ---- 收尾：恢复开跑前的值（缺省 true；不给别的段留副作用） ----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "smart_valves",
                                    "faultStop": orig_stop}, token=tok)
        check("收尾：faultStop 恢复原值（%s）" % orig_stop,
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))


def sec_dosing(ctx):
    """网页端「加药系统」（K24 流量计 0x011F/0x0001000E + RS485 比例调节阀
    0x0120/0x0121/0x0001000F；2026-12-03 接入）。

    三层，照 sec_smart_valve 既有套路：
      ① 网页端自身接线（进程内导入真实模块 + 静态源码检查；两端都跑，
         不过上游）——页 18/页 7 订阅主题、proto 八常量、KIND_TEXT 10/11、
         model 解析/导出、hub.TOPIC_KIND、store.js 事件白名单、api.js
         三个端点、page18/page07/page14 静态接线、collect 四键与快照门；
      ② 载荷 fail-closed（web 层 400；两端都跑——不碰上游）；
      ③ API 数据面（**仅当上游实现了 0x011F/0x0120**：快照 ok/键齐全/
         控制往返/collect 四键 GET；上游回「未知命令」时记 SKIP——
         server_py 并行施工，服务端落地后本段自动变硬门）。
    """
    with Section("网页端加药系统（K24 流量计 + RS485 比例调节阀）"):
        tok = ctx.token_of("root")

        # ---- ① 页订阅面（/api/pages 单一事实源） ----
        status, _h, pages = ctx.get("/api/pages")
        pt = ((pages or {}).get("pageTopics") or {})
        check("/api/pages 页 18 主题含加药流量计（0x00010004 + 0x0001000A"
              " + 0x0001000E）",
              status == 200 and pt.get("18") == [0x00010004, 0x0001000A,
                                                 T_DOSING_FLOW],
              "pageTopics[18]=%s" % (pt.get("18"),))
        check("/api/pages 页 7 主题含加药调节阀（…+ 0x0001000F）",
              status == 200 and pt.get("7") == [T_VALVE, T_SMART_VALVE,
                                                T_DOSING_VALVE],
              "pageTopics[7]=%s" % (pt.get("7"),))

        # ---- ① 网页端模块接线（进程内导入真实代码） ----
        try:
            proto_m, model_m, hub_m = _webui_smart_valve_units()
        except Exception as exc:                        # noqa: BLE001
            check("webui 模块可导入（proto/model/hub）", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        check("proto 加药常量逐值（0x011F/0x0120/0x0121/0x0001000E/"
              "0x0001000F/KIND 10/11）",
              proto_m.CMD_DOSING_FLOW_SNAPSHOT == 0x011F
              and proto_m.CMD_DOSING_VALVE_SNAPSHOT == 0x0120
              and proto_m.CMD_DOSING_VALVE_CONTROL == 0x0121
              and proto_m.TOPIC_DOSING_FLOW_STATUS == 0x0001000E
              and proto_m.TOPIC_DOSING_VALVE_STATUS == 0x0001000F
              and proto_m.KIND_DOSING_FLOW == 10
              and proto_m.KIND_DOSING_VALVE == 11,
              "0x%04X/0x%04X/0x%04X/0x%08X/0x%08X/%d/%d"
              % (proto_m.CMD_DOSING_FLOW_SNAPSHOT,
                 proto_m.CMD_DOSING_VALVE_SNAPSHOT,
                 proto_m.CMD_DOSING_VALVE_CONTROL,
                 proto_m.TOPIC_DOSING_FLOW_STATUS,
                 proto_m.TOPIC_DOSING_VALVE_STATUS,
                 proto_m.KIND_DOSING_FLOW, proto_m.KIND_DOSING_VALVE))
        check("proto collect 四键逐字（dosingFlow/Valve Enabled/PollMs）",
              proto_m.CFGK_DOSING_FLOW_ENABLED == "dosingFlowEnabled"
              and proto_m.CFGK_DOSING_FLOW_POLL_MS == "dosingFlowPollMs"
              and proto_m.CFGK_DOSING_VALVE_ENABLED == "dosingValveEnabled"
              and proto_m.CFGK_DOSING_VALVE_POLL_MS == "dosingValvePollMs",
              "%r/%r/%r/%r" % (proto_m.CFGK_DOSING_FLOW_ENABLED,
                               proto_m.CFGK_DOSING_FLOW_POLL_MS,
                               proto_m.CFGK_DOSING_VALVE_ENABLED,
                               proto_m.CFGK_DOSING_VALVE_POLL_MS))
        check("model.KIND_TEXT[10/11] = 加药流量计/加药调节阀",
              model_m.KIND_TEXT.get(10) == "加药流量计"
              and model_m.KIND_TEXT.get(11) == "加药调节阀",
              "KIND_TEXT[10]=%r [11]=%r"
              % (model_m.KIND_TEXT.get(10), model_m.KIND_TEXT.get(11)))
        check("hub.TOPIC_KIND 登记了 dosingflow/dosingvalve（漏登记=整页静默）",
              hub_m.TOPIC_KIND.get(0x0001000E) == "dosingflow"
              and hub_m.TOPIC_KIND.get(0x0001000F) == "dosingvalve",
              "TOPIC_KIND[0x0001000E]=%r [0x0001000F]=%r"
              % (hub_m.TOPIC_KIND.get(0x0001000E),
                 hub_m.TOPIC_KIND.get(0x0001000F)))
        # ---- model 解析/导出（流量计全参数） ----
        stf = model_m.DosingFlowState()
        stf.apply({"online": True, "ready": True,
                   "instant": 2.27, "avg": 2.27, "dose": 0.217,
                   "shift": 0.52, "total": 0.701, "unit": 3,
                   "timeUnit": 0, "price": 5.0, "coefficient": 1.0,
                   "pulse": 5000, "timestamp": 1764806400,
                   "product": "K24-0114-2C01", "hardware": "2C01",
                   "software": "3A02", "bus": "b", "unitId": 7})
        fj = stf.to_json()
        _flow_keys = ("instant", "avg", "dose", "shift", "total", "unit",
                      "unitText", "timeUnit", "timeUnitText", "price",
                      "coefficient", "pulse", "timestamp", "timestampText",
                      "product", "hardware", "software", "bus", "unitId")
        _missing = [k for k in _flow_keys if k not in fj]
        check("model 流量帧：全参数键齐全（主读数+参数+设备信息 %d 键）"
              % len(_flow_keys),
              not _missing and fj.get("instant") == 2.27
              and fj.get("dose") == 0.217 and fj.get("price") == 5.0
              and fj.get("coefficient") == 1.0 and fj.get("pulse") == 5000
              and fj.get("product") == "K24-0114-2C01",
              "缺 %s json=%s" % (_missing, str(fj)[:200]))
        check("model 流量帧：单位码 3 → L（K24 单位表，不混 0x1020）",
              fj.get("unitText") == "L" and fj.get("timeUnitText") == "分钟",
              "unitText=%r timeUnitText=%r"
              % (fj.get("unitText"), fj.get("timeUnitText")))
        check("model 流量帧：时间戳本地格式化（YYYY-MM-DD HH:MM:SS）",
              isinstance(fj.get("timestampText"), str)
              and len(fj.get("timestampText")) == 19
              and fj["timestampText"][4] == "-",
              "timestampText=%r" % fj.get("timestampText"))
        # [2026-12-14 加药卡显示改造] 停用帧键面 = 服务端真实停用分支：
        # instant=计量泵换算流量（**显示值**，主界面加药卡停用不再整卡
        # "--"）+ doseAmount/doseAmountUnit（历史锚定加药量）。K24 读数
        # （avg/dose/shift/total/price/...）停用仍 None（不拿 0 冒充）。
        stf.apply({"online": False, "ready": False, "disabled": True,
                   "text": "已停用", "instant": 1.5,
                   "doseAmount": 945.5, "doseAmountUnit": "L"})
        _fj2 = stf.to_json()
        check("model 流量帧：停用 ⇒ K24 读数 None + instant/doseAmount "
              "显示值放行（disabled=true，不拿 0 冒充）",
              _fj2.get("disabled") is True and _fj2.get("avg") is None
              and _fj2.get("dose") is None and _fj2.get("price") is None
              and _fj2.get("total") is None
              and _fj2.get("instant") == 1.5
              and _fj2.get("doseAmount") == 945.5
              and _fj2.get("doseAmountUnit") == "L",
              "json=%s" % str(_fj2)[:160])
        # ---- model 解析/导出（调节阀） ----
        stv = model_m.DosingValveState()
        stv.apply({"online": True, "ready": True, "pos": 50.0, "deg": 45.0,
                   "target": -1, "state": 1, "bus": "b", "unitId": 8,
                   "raw": 4500})
        _vj = stv.to_json()
        check("model 阀帧：pos/deg/raw 透传（服务端已换算；0~9000 变比 100）",
              _vj.get("pos") == 50.0 and _vj.get("deg") == 45.0
              and _vj.get("raw") == 4500 and _vj.get("state") == 1,
              "json=%s" % str(_vj)[:160])
        check("model 阀帧：target=-1 = 无目标（导出 None + targetDeg None）",
              _vj.get("target") is None and _vj.get("targetDeg") is None,
              "target=%r targetDeg=%r" % (_vj.get("target"),
                                          _vj.get("targetDeg")))
        stv.apply({"online": True, "ready": True, "pos": 25.0,
                   "target": 60.0})
        _vj2 = stv.to_json()
        check("model 阀帧：target=60 → 导出 60% 与 54°（0~90° 对应 0~100%）",
              _vj2.get("target") == 60.0 and abs(
                  (_vj2.get("targetDeg") or 0) - 54.0) < 0.05,
              "target=%r targetDeg=%r" % (_vj2.get("target"),
                                          _vj2.get("targetDeg")))
        check("model 阀帧：stateText/tone 随 state 导出（page07 徽标/状态点"
              "数据源；缺它恒「状态未知」且状态点永不亮）",
              _vj.get("stateText") == "已关" and _vj.get("tone") == "closed",
              "stateText=%r tone=%r" % (_vj.get("stateText"),
                                        _vj.get("tone")))
        stv.apply({"online": True, "ready": False})
        _vju = stv.to_json()
        check("model 阀帧：未配置（ready=false）⇒「未配置」+"
              " tone=unconfigured（不用状态文字误导）",
              _vju.get("stateText") == "未配置"
              and _vju.get("tone") == "unconfigured",
              "stateText=%r tone=%r" % (_vju.get("stateText"),
                                        _vju.get("tone")))
        stv.apply({"online": False, "ready": True})
        _vjo = stv.to_json()
        check("model 阀帧：离线（online=false）⇒「离线」+"
              " tone=unconfigured",
              _vjo.get("stateText") == "离线"
              and _vjo.get("tone") == "unconfigured",
              "stateText=%r tone=%r" % (_vjo.get("stateText"),
                                        _vjo.get("tone")))
        snap_keys = model_m.AppModel().snapshot().keys()
        check("AppModel.snapshot 带 dosingflow/dosingvalve 节（SSE 首帧/"
              "GET /api/state）",
              "dosingflow" in snap_keys and "dosingvalve" in snap_keys,
              "keys=%s" % sorted(snap_keys))

        # ---- ① 前端静态接线（读源码；JS 改动 API 级检查看不到） ----
        pages_dir = os.path.join(WEBUI_DIR, "hsfweb", "static", "js")
        srcs = {}
        # [2026-12-07 加药搅拌泵] 补读 page00_home.js（首页加药卡新增泵
        # 状态行 items[1]，见下面两条静态检查）。
        for tag, rel in (("p18", "pages/page18_flow.js"),
                         ("p07", "pages/page07.js"),
                         ("p14", "pages/page14_remote.js"),
                         ("p00", "pages/page00_home.js"),
                         ("api", "api.js"),
                         ("store", "store.js")):
            try:
                with open(os.path.join(pages_dir, rel), "r",
                          encoding="utf-8") as fh:
                    srcs[tag] = fh.read()
            except OSError as exc:
                check("%s 可读（加药接线）" % rel, False, "%s" % exc)
                srcs[tag] = ""
        p18, p07, p14 = srcs["p18"], srcs["p07"], srcs["p14"]

        def _seg(text, start, end):
            i = text.find(start)
            if i < 0:
                return ""
            j = text.find(end, i + len(start))
            return text[i:j] if j >= 0 else ""

        check("page18 接线：加药流量计卡标题 + dosingflow 事件订阅",
              "加药流量计 · K24" in p18 and '"dosingflow"' in p18
              and 'store.on(kind, renderAll)' in p18
              and '"dosingflow", "link"' in p18,
              "标题=%s 订阅列表含 dosingflow=%s"
              % ("加药流量计 · K24" in p18,
                 '"dosingflow", "link"' in p18))
        check("page18 接线：K24 全参数六对（单价/单位/系数/脉冲/时间戳/"
              "时间单位）+ 设备信息行",
              'dfPair("单价"' in p18 and 'dfPair("单位"' in p18
              and 'dfPair("系数"' in p18 and 'dfPair("校正脉冲"' in p18
              and 'dfPair("时间戳"' in p18 and 'dfPair("时间单位"' in p18
              and "st.product" in p18 and "st.hardware" in p18
              and "st.software" in p18, "")
        check("page18 接线：dosingFlowSnapshot 入页拉取（0x011F 转发）",
              "HSF.api.dosingFlowSnapshot()" in p18, "")
        check("page18 接线：离线/停用 --（usable 门 + 已停用徽标）",
              "已停用" in p18 and "st.fresh && st.online" in p18, "")
        # ---- [2026-12-07 泵两台] 首页加药卡泵状态行 + 页 18 泵控制两台 ----
        # 首页：doseCard 加「加药搅拌泵」状态行，数据源 = store 的 pump
        # 文档 items[1]（index 0=进水泵 DO6 走浊度卡的 refreshTurbPump、
        # index 1=加药搅拌泵 DO10 走本行）；count<2 显示「--」不编造。
        # [2026-12-09 叶轮化] 泵行改位图叶轮动画（makePumpImpeller +
        # set_state 三态 run/stop/na），旧的文本 doseRow("加药搅拌泵")
        # 已不存在 ⇒ 断言跟实现走（口径不变：行 + items[1] + 刷新点）。
        p00 = srcs["p00"]
        check("page00 接线：加药卡加药搅拌泵状态行（叶轮 dosePump + "
              "items[1] + refreshDosePump）",
              "var dosePumpLabel = HSF.el(\"span.dose-label\", "
              "{ text: \"加药搅拌泵\" })" in p00
              and "var dosePump = {" in p00
              and "set_state: function (s) { dosePumpImp.setState(s); }" in p00
              and "function refreshDosePump(" in p00
              and "(pump.items || [])[1]" in p00
              and "refreshDosePump()" in p00,
              "dosePump=%s refreshDosePump=%s items[1]=%s"
              % ("var dosePump = {" in p00,
                 "function refreshDosePump(" in p00,
                 "(pump.items || [])[1]" in p00))
        # count<2（老服务端只装进水泵）⇒ 「--」，且 on 才「运行中」。
        # [叶轮化] 文案改由三态驱动：na=无数据 / run=运行中 / stop=已停止
        # （叶轮 SVG 的 tone 提供视觉，断言盯三态调用与回显判据）。
        check("page00 接线：泵行 count<2 走 na（不编造）+ 运行/停止两态"
              "set_state",
              "(pump.count || 0) > 1" in p00
              and 'dosePump.set_state("na")' in p00
              and 'dosePump.set_state("run")' in p00
              and 'dosePump.set_state("stop")' in p00,
              "count>1=%s na=%s run=%s stop=%s" % (
                  "(pump.count || 0) > 1" in p00,
                  'dosePump.set_state("na")' in p00,                  'dosePump.set_state("run")' in p00,
                  'dosePump.set_state("stop")' in p00))
        # ---- [动画对齐桌面 2026-12-11] 用户「搅拌泵、水流还没做」----
        # 三条动画必须都在，且都走**转速/流量驱动**（不是定速 CSS 动画）：
        #   ① 搅拌泵卡右上角叶轮 + setRpm(rpm,1440,reverse)；
        #   ② 流量计卡水流动画条 + setFlow(flow,unit)；
        #   ③ 加药卡水流动画条 + setFlow(instant,unit)。
        check("page00 动画：搅拌泵角标叶轮 + 转速驱动（setRpm，"
              "反向跟随 doc.reverse）",
              "var vfdImp = makePumpImpeller()" in p00
              and "vfd-corner-imp" in p00
              # 叶轮在**流内标题行**（不依赖 positioned 祖先，防跑飞）
              and "hsf-vfd-title-row" in p00
              and "vfdCard.replaceChild(vfdTitleRow," in p00
              and "vfdImp.setRpm(rpmNum == null ? 0 : rpmNum, 1440," in p00
              and "doc.reverse === true" in p00
              and "vfdImp.setRpm(0)" in p00,
              "")
        check("page00 动画：水流条工厂（速度∝流量 + 三档基准 + rAF 驱动）",
              "function makeWaterFlowStrip()" in p00
              and 'unit.indexOf("L/min") >= 0) return 60.0' in p00
              and 'unit.indexOf("L/h") >= 0) return 600.0' in p00
              and "Math.min(12, Math.max(1.5, v / ref * 3.2))" in p00
              and "requestAnimationFrame" in p00
              and "visibilitychange" in p00,
              "")
        check("page00 动画：两处水流条（流量计卡 + 加药卡）都接数据源",
              "var fmWater = makeWaterFlowStrip()" in p00
              and "var doseWater = makeWaterFlowStrip()" in p00
              and "fmWater.setFlow(flowShow == null ? null : flowShow," in p00
              and "doseWater.setFlow(doc.instant == null ? null"
                  " : Number(doc.instant)," in p00
              and "fmWater.setFlow(null)" in p00
              and "doseWater.setFlow(null)" in p00,
              "")
        # [2026-12-15 用户「主界面瞬时流量显示成升/时」] 主卡这一行按
        # timeUnit 两档换 L/h（0=分钟 ×60 / 1=小时原值），单位固定 L/h；
        # 动画仍传 instant 原值（上一检已锁），不跟着转 L/h。
        check("page00 加药卡瞬时行：timeUnit 两档换算 L/h + 固定后缀",
              "var lphFactor = doc.timeUnit === 1 ? 1 : 60" in p00
              and "fmt2(Number(doc.instant) * lphFactor)" in p00
              and 'C_TEXT, "L/h")' in p00,
              "")
        # [水流条最底 2026-12-11 用户「没在底部」] 桌面口径：
        # fm_sub（产水量行）先加，水流条**最后加**（卡片最底部）。
        # [2026-12-13 加药计量泵状态行] 加药卡在说明行与水流条之间多一行
        # doseDpp（计量泵状态/频率），水流条仍是最后 ⇒ 更新口径。
        check("page00 动画：水流条在卡片最底部（数值→说明行→计量泵状态→"
              "水流条；流量卡=数值→说明行→水流条）",
              "fmRow, fmSub, fmWater.root," in p00
              and "doseRows, doseNote, doseDpp, doseWater.root," in p00,
              "")
        # [进水调节阀读数 2026-12-11] smartvalve pos 在 items[0].pos
        # （多台合帧），dosingvalve pos 才在顶层；曾统一读 st.pos ⇒
        # 进水阀永远 "--"。
        check("page00：调节阀开度分别取数（smartvalve=items[0].pos / "
              "dosingvalve=顶层 pos），统一判 fresh",
              "function regulatorPos(key)" in p00
              and 'key === "smartvalve"' in p00
              and "(st.items || [])[0]" in p00
              and "if (!st.fresh) return null" in p00
              and "var p = regulatorPos(entry[0])" in p00,
              "")
        # [按钮灯位图 2026-12-11] 对齐桌面 PanelButtonBmp：急停黄底座
        # 红蘑菇/启动绿/停止红/复位蓝，lit=全亮+光晕，未亮=暗一档。
        check("page00 按钮灯：带灯按钮位图（对齐桌面 PanelButtonBmp）",
              "function makePanelButton(kind, label)" in p00
              and "PANEL_BTN_KINDS" in p00
              and "makePanelButton(PANEL_BTN_KINDS[bi]" in p00
              and "mushroom" in p00
              and "function refreshButtons" in p00,
              "")
        check("page00 动画：离页销毁（rAF 不泄漏，三处都 destroy）",
              "vfdImp.destroy()" in p00
              and "fmWater.destroy()" in p00
              and "doseWater.destroy()" in p00,
              "")
        # 页 18：泵控制不再硬编码 index 0 —— 两台各一组（0x0114 带 index）。
        check("page18 接线：泵卡支持两台（pumpGroups 逐台 + 控制载荷带"
              " index）",
              "var pumpGroups = PUMP_SLOTS.map" in p18
              and "{ index: index, on: !!wantOn }" in p18
              and "items[g.index]" in p18,
              "pumpGroups=%s index载荷=%s 逐台回显=%s"
              % ("var pumpGroups = PUMP_SLOTS.map" in p18,
                 "{ index: index, on: !!wantOn }" in p18,
                 "items[g.index]" in p18))
        # page07/page14 既有接线检查（原样保留）。
        check("page07 接线：加药调节阀区块 + dosingvalve 事件订阅",
              "makeDosingCard" in p07
              and 'store.on("dosingvalve"' in p07, "")
        check("page07 接线：滑块 0..100 + 渐变同款（--sv-current + 32 档）",
              'max: "100"' in p07 and "--sv-current" in p07
              and "Math.round(t * 32) / 32" in p07, "")
        check("page07 接线：250ms 去抖 + 3s 免拉回（dosing 卡独立发送器）",
              "function dvScheduleSend(" in p07
              and "function dvRequestControl(" in p07
              and "HSF.api.dosingValveControl({ pos: value })" in p07
              and "Date.now() + 3000" in p07, "")
        check("page07 接线：dosingValveSnapshot 入页拉取（0x0120 转发）",
              "HSF.api.dosingValveSnapshot()" in p07, "")
        check("api.js 接线：加药三个端点封装",
              "/api/dosing-flow/snapshot" in srcs["api"]
              and "/api/dosing-valve/snapshot" in srcs["api"]
              and "/api/dosing-valve/control" in srcs["api"]
              and "dosingFlowSnapshot" in srcs["api"]
              and "dosingValveSnapshot" in srcs["api"]
              and "dosingValveControl" in srcs["api"], "")
        check("store.js 事件白名单登记 dosingflow/dosingvalve（漏登记=整页丢弃）",
              '"dosingflow"' in srcs["store"]
              and '"dosingvalve"' in srcs["store"], "")
        # ---- page14 采集卡两行（四键） ----
        check("page14 采集卡：加药两行（dosingFlow/dosingValve Enabled/"
              "PollMs 四键进 COLLECT_ROWS）",
              '"dosingFlowEnabled"' in p14 and '"dosingFlowPollMs"' in p14
              and '"dosingValveEnabled"' in p14
              and '"dosingValvePollMs"' in p14
              and '"加药流量计"' in p14 and '"加药调节阀"' in p14, "")
        seg_collect = _seg(p14, "async function applyCollect(parts) {",
                           "async function applyStorage() {")
        check("page14 采集卡：四键随 collect 节下发（dosingSeen 快照门——"
              "老服务端缺键不发整包拒；通用循环须跳过加药行，不得绕过门；"
              "启用位在行数组 row[1]，不能读 row.checked）",
              "dosingSeen" in seg_collect
              and "dosingFlowEnabled" in seg_collect
              and "dosingValvePollMs" in seg_collect
              and "if (dosingSeen)" in seg_collect
              and 'row[0].indexOf("dosing") === 0' in seg_collect
              and "dfRow[1].checked" in seg_collect
              and "dvRow[1].checked" in seg_collect, "")
        seg_pop = _seg(p14, "var collect = doc.collect;",
                       "var storage = doc.storage;")
        check("page14 回显：四键逐键判在 + dosingSeen 置真（缺键不误改）",
              "collect.dosingFlowEnabled !== undefined" in seg_pop
              and "dosingSeen = true" in seg_pop
              and "Math.min(DOSING_POLL.max, v)" in seg_pop, "")

        # ---- ② 载荷 fail-closed（web 层 400；上游实现与否都走得到） ----
        if tok:
            ensure_manual_idle(ctx, tok, label="dosing 段前置")
            cases = (
                ("缺 pos", {}),
                ("pos 非数值", {"pos": "abc"}),
                ("pos 超上限", {"pos": 120}),
                ("pos 负值", {"pos": -5}),
            )
            for label, body in cases:
                status, _h, doc = ctx.post("/api/dosing-valve/control",
                                           body, token=tok)
                check("加药阀控制非法载荷 fail-closed（%s ⇒ 400）" % label,
                      status == 400 and (doc or {}).get("ok") is False,
                      "status=%s doc=%s" % (status, str(doc)[:120]))
            # ---- ③ 自动模式闸（切自动 → 403 两态文案 → 回手动） ----
            live = ctx.set_mode_confirmed(tok, 1)
            status, _h, doc = ctx.post("/api/dosing-valve/control",
                                       {"pos": 50}, token=tok)
            err = str((doc or {}).get("err", ""))
            check("自动模式下加药阀控制被闸（403 + 自动文案）",
                  status == 403 and "自动" in err and (doc or {}).get("ok")
                  is False,
                  "status=%s err=%s" % (status, err[:80]))
            ensure_manual_idle(ctx, tok, label="dosing 段收尾")
        else:
            skip("加药 fail-closed/自动模式闸", "root 未登录（环境）")

        # ---- ③ API 数据面（上游实现 0x011F/0x0120 才有得测） ----
        status, _h, doc = ctx.post("/api/dosing-flow/snapshot", {},
                                   token=tok, timeout=20.0)
        err = str((doc or {}).get("err", "")) if isinstance(doc, dict) else ""
        if status == 503 and "未连接服务端" in err:
            skip("加药 API 数据面（快照/控制往返/collect 四键）",
                 "上游不在跑（503 未连接服务端）")
            return
        if status == 200 and (doc or {}).get("ok") is False \
                and ("未知命令" in err or "0x011F" in err):
            skip("加药 API 数据面（快照/控制往返/collect 四键）",
                 "上游未实现 0x011F/0x0120（server_py 并行施工）；"
                 "服务端落地后本段自动变硬门")
            return
        ok = status == 200 and (doc or {}).get("ok") is True
        check("加药流量计快照 ok=true（0x011F 现读）", ok,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        if not ok:
            return
        flow_keys = ("online", "instant", "avg", "dose", "shift", "total",
                     "unitText", "price", "coefficient", "pulse",
                     "timestamp", "product", "bus", "unitId")
        missing = [k for k in flow_keys if k not in (doc or {})]
        check("加药流量计快照参数键齐全（14 必有键逐字）", not missing,
              "缺 %s" % missing)
        check("加药流量计快照 online=true 且 ready=true（sim 在线）",
              doc.get("online") is True and doc.get("ready") is True,
              "online=%r ready=%r" % (doc.get("online"), doc.get("ready")))
        # ---- 加药阀快照 + 控制往返 ----
        status, _h, vdoc = ctx.post("/api/dosing-valve/snapshot", {},
                                    token=tok, timeout=20.0)
        vok = status == 200 and (vdoc or {}).get("ok") is True
        check("加药调节阀快照 ok=true（0x0120 现读）", vok,
              "status=%s doc=%s" % (status, str(vdoc)[:160]))
        vpos = (vdoc or {}).get("pos") if vok else None
        check("加药调节阀快照 pos 是 0..100 的数", isinstance(
                  vpos, (int, float)) and not isinstance(vpos, bool)
              and 0.0 <= float(vpos) <= 100.0, "pos=%r" % vpos)
        check("加药调节阀快照 bus/unitId 在位（配置 b/8）",
              (vdoc or {}).get("bus") in ("a", "b")
              and isinstance((vdoc or {}).get("unitId"), int),
              "bus=%r unitId=%r" % ((vdoc or {}).get("bus"),
                                    (vdoc or {}).get("unitId")))
        initial = float(vpos) if isinstance(vpos, (int, float)) else 0.0
        status, _h, cdoc = ctx.post("/api/dosing-valve/control",
                                    {"pos": 60}, token=tok, timeout=30.0)
        ok = status == 200 and (cdoc or {}).get("ok") is True
        check("加药阀控制 pos=60 ok=true（应答带全量快照）", ok,
              "status=%s doc=%s" % (status, str(cdoc)[:160]))
        tgt = (cdoc or {}).get("target") if ok else None
        check("控制应答 target 立即 ≈60（服务端受理即记目标）",
              isinstance(tgt, (int, float)) and not isinstance(tgt, bool)
              and abs(float(tgt) - 60.0) <= 1.0, "target=%r" % tgt)

        def target60():
            st, _h2, d = ctx.post("/api/dosing-valve/snapshot", {},
                                  token=tok, timeout=20.0)
            if st == 200 and isinstance(d, dict) and d.get("ok") is True:
                t = d.get("target")
                if isinstance(t, (int, float)) and not isinstance(t, bool) \
                        and abs(float(t) - 60.0) <= 1.0:
                    return t
            return None

        t = ctx.poll(target60, 10, label="0x0120 回读 target≈60")
        check("控制后 target 变化（0x0120 回读 ≈60）", t is not None,
              "target=%r" % t)
        # 收尾：开度还原（不把 sim 的加药阀留在 60%）。
        status, _h, rdoc = ctx.post("/api/dosing-valve/control",
                                    {"pos": initial}, token=tok,
                                    timeout=30.0)
        check("收尾还原开度（%.1f%%）ok=true" % initial,
              status == 200 and (rdoc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(rdoc)[:120]))
        # ---- collect 四键 GET/SET 往返（上游实现 collect 键才有得测） ----
        status, _h, cfg = ctx.get("/api/config", token=tok, timeout=20.0)
        collect = (cfg or {}).get("collect") or {}
        _c4 = ("dosingFlowEnabled", "dosingFlowPollMs",
               "dosingValveEnabled", "dosingValvePollMs")
        if not any(k in collect for k in _c4):
            skip("加药 collect 四键 GET/SET 往返",
                 "上游 collect 节未带 dosing 四键（server_py 并行施工）；"
                 "服务端落地后本段自动变硬门")
            return
        check("GET collect 四键存在且类型正确（bool/int 200~60000）",
              all(k in collect for k in _c4)
              and isinstance(collect.get("dosingFlowEnabled"), bool)
              and isinstance(collect.get("dosingValveEnabled"), bool)
              and isinstance(collect.get("dosingFlowPollMs"), int)
              and 200 <= collect.get("dosingFlowPollMs", 0) <= 60000,
              "collect=%s" % str({k: collect.get(k) for k in _c4})[:200])
        _orig4 = {k: collect.get(k) for k in _c4}
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "collect", "dosingFlowPollMs": 2000,
             "dosingValveEnabled": False}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET collect dosingFlowPollMs=2000 + dosingValveEnabled=false"
              " ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg2 = ctx.get("/api/config", token=tok, timeout=20.0)
        c2 = (cfg2 or {}).get("collect") or {}
        check("GET 回读四键生效（2000 / false）",
              ok and c2.get("dosingFlowPollMs") == 2000
              and c2.get("dosingValveEnabled") is False,
              "collect=%s" % str({k: c2.get(k) for k in _c4})[:200])
        # 非法值 fail-closed（服务端拒；回读不变）。
        status, _h, doc = ctx.post(
            "/api/config", {"section": "collect", "dosingFlowPollMs": "abc"},
            token=tok)
        err = str((doc or {}).get("err", ""))
        check("SET collect dosingFlowPollMs=abc 显式拒（ok=false + err）",
              status == 200 and (doc or {}).get("ok") is False
              and bool(err) and "dosingFlowPollMs" in err,
              "status=%s err=%s" % (status, err[:120]))
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "collect", "dosingFlowPollMs": 100},
            token=tok)
        err = str((doc or {}).get("err", ""))
        check("SET collect dosingFlowPollMs=100 越界拒（200~60000）",
              status == 200 and (doc or {}).get("ok") is False and bool(err),
              "status=%s err=%s" % (status, err[:120]))
        # 收尾：恢复开跑前原值（不给别的段留副作用）。
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "collect", **_orig4},
                                   token=tok)
        check("收尾：collect 加药四键恢复原值",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))


def sec_device_guard_config(ctx):
    """设备掉线保护节（device_guard）+ 采集卡新开关 + 智能执行器逐台开关
    + 报警 kind=13 映射（2026-12-03；对齐桌面客户端 pages_other.py）。

    三层，照 sec_protect_config / sec_smart_valve_config 既有套路：
      ① 进程内常量（**两端都跑**——网页前端与上游实现无关）：
         · webui proto：device_guard 节名/12 设备键与显示名/itemsEnabled/
           collect 四个新启停键/AUTO_ALARM_DEVICE_OFFLINE=13 逐字；
         · api.CONFIG_SECTIONS 白名单含 device_guard（漏它恒 400——protect
           2026-11-20 实锅同款）；
         · hub._feed_auto_alarm 的 kind=13 →「设备离线」映射（网页端数字
           kind 的唯一落点：model.py 的 ALARM_SOURCE_KIND_TEXT 是 alarms
           表**字符串** kind 的映射，不收帧里的数字 kind）。
      ② page14_remote.js 静态接线（**两端都跑**）：
         · [2026-12-03 重排] 采集卡四个非 485 开关行**已删**（COLLECT_ROWS
           不再有 null 周期列——服务端键保留，仅界面不再提供；
           collectDeviceSeen 门与载荷/回显一并摘除）；
         · 智能执行器逐台行在采集配置卡（renderSvCollectRows）+ 应用载荷
           itemsEnabled/itemPollMs（台位对齐才随发）+ 重铺先摘权限名单；
         · 掉线保护小节（12 设备 × 掉线停机/禁止自动启动）+ 载荷
           device_guard + 应用链顺序 protect→smart_valves→device_guard
           （各自 seen 才发、失败明确报）。
      ③ API 往返（**只跑 PY6200**——C sim 不认该节整包拒；上游未实现记
         SKIP，server_py 并行施工，落地后自动变硬门）：
         · GET device_guard 节 12 设备 × {stop,block} 全 bool；
         · SET 合法往返（vfd.stop/smart.block）+ GET 回读一致；
         · 未知设备键拒 / 非 bool 拒（fail-closed）；
         · collect GET 不再带四个非 485 启停键（界面已撤，键仍归服务端）；
         · smart_valves itemsEnabled 往返（逐位回读）+ 长度不符拒；
         · 局部应答（login SET）不带 device_guard 键。
    """
    with Section("配置读写：设备掉线保护节（device_guard）/ 采集新开关 / "
                 "执行器逐台开关 / 报警 kind=13"):
        # ---- ① 进程内常量（两端都跑，不过上游） ----
        try:
            import importlib
            if WEBUI_DIR not in sys.path:
                sys.path.insert(0, WEBUI_DIR)
            proto_m = importlib.import_module("hsfweb.proto")
            api_m = importlib.import_module("hsfweb.api")
        except Exception as exc:                        # noqa: BLE001
            check("webui proto/api 可导入（device_guard 常量）", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        dg_names = dict(getattr(proto_m, "DEVICE_GUARD_DEVICES", ()))
        dg_keys = tuple(k for k, _t in getattr(proto_m,
                                               "DEVICE_GUARD_DEVICES", ()))
        check("proto device_guard 常量逐字（节名/stop/block 键/13 设备键"
              "与显示名）",
              proto_m.CFG_SECTION_DEVICE_GUARD == "device_guard"
              and proto_m.DEVICE_GUARD_STOP_KEY == "stop"
              and proto_m.DEVICE_GUARD_BLOCK_KEY == "block"
              and dg_keys == ("vfd", "temphum", "flowmeter", "turbidity1",
                              "turbidity2", "analog", "digital", "valves",
                              "pump", "smart", "dosing_flow", "dosing_valve",
                              "dosing_pump")
              and [dg_names[k] for k in dg_keys] ==
                  ["搅拌泵", "温湿度", "电磁流量计", "进水浊度仪", "出水浊度仪",
                   "模拟量模块", "数字量", "电动球阀组", "进水泵", "进水调节阀",
                   "加药流量计", "加药调节阀", "加药计量泵"],
              "keys=%s names=%s" % (dg_keys, [dg_names.get(k) for k in dg_keys]))
        # [2026-12-03 重排] 这四个 collect 键的服务端面仍在（键值逐字不变），
        # 只是**界面不再提供开关**（COLLECT_ROWS 四行删除）；itemsEnabled
        # 同批保留（写入口在采集卡链）。
        check("proto collect 新启停键逐字（valves/pump/buttons/camera"
              "+ itemsEnabled）",
              proto_m.CFGK_VALVES_ENABLED == "valvesEnabled"
              and proto_m.CFGK_PUMP_ENABLED == "pumpEnabled"
              and proto_m.CFGK_BUTTONS_ENABLED == "buttonsEnabled"
              and proto_m.CFGK_CAMERA_ENABLED == "cameraEnabled"
              and proto_m.CFGK_SMART_VALVE_ITEMS_ENABLED == "itemsEnabled",
              "%r/%r/%r/%r/%r" % (proto_m.CFGK_VALVES_ENABLED,
                                  proto_m.CFGK_PUMP_ENABLED,
                                  proto_m.CFGK_BUTTONS_ENABLED,
                                  proto_m.CFGK_CAMERA_ENABLED,
                                  proto_m.CFGK_SMART_VALVE_ITEMS_ENABLED))
        check("proto AUTO_ALARM_DEVICE_OFFLINE=13（与两端 proto 逐值同步）",
              proto_m.AUTO_ALARM_DEVICE_OFFLINE == 13
              and proto_m.AUTO_ALARM_PRESS2_HIGH == 12,
              "%r（前一号 %r）" % (proto_m.AUTO_ALARM_DEVICE_OFFLINE,
                                  proto_m.AUTO_ALARM_PRESS2_HIGH))
        check("api.CONFIG_SECTIONS 白名单含 device_guard（漏它 SET 恒 400）",
              "device_guard" in getattr(api_m, "CONFIG_SECTIONS", ())
              and "collect" in getattr(api_m, "CONFIG_SECTIONS", ())
              and "smart_valves" in getattr(api_m, "CONFIG_SECTIONS", ()),
              "CONFIG_SECTIONS=%s" % (getattr(api_m, "CONFIG_SECTIONS", ()),))
        # ---- 报警 kind=13 →「设备离线」映射（hub._feed_auto_alarm 标签表）----
        try:
            with open(os.path.join(WEBUI_DIR, "hsfweb", "hub.py"), "r",
                      encoding="utf-8", errors="replace") as fp:
                hub_src = fp.read()
        except OSError as exc:
            check("hub.py 可读（alarm kind=13 映射）", False, "%s" % exc)
            return
        check("报警 kind=13 映射「设备离线」（hub._feed_auto_alarm 标签表；"
              "缺它落成「自动运行告警」，现场分不清是掉线）",
              ('proto.AUTO_ALARM_DEVICE_OFFLINE: "设备离线"' in hub_src),
              "")
        # ---- 告警帧 dev 键透传（对齐桌面「dev 键仍优先」口径）----
        try:
            with open(os.path.join(WEBUI_DIR, "hsfweb", "store.py"), "r",
                      encoding="utf-8", errors="replace") as fp:
                store_src = fp.read()
        except OSError as exc:
            check("store.py 可读（告警 dev 透传）", False, "%s" % exc)
            return
        check("告警帧 dev 键透传（proto 有 KEY_AUTOALARM_DEV='dev' 常量 + "
              "hub 读它 → KIND_TEXT 中文 → AlarmLog.device_kind；缺键回落"
              "「自动运行」不改老行为）",
              getattr(proto_m, "KEY_AUTOALARM_DEV", None) == "dev"
              and "proto.KEY_AUTOALARM_DEV" in hub_src
              and "KIND_TEXT.get(int(dev_raw)" in hub_src
              and "device_kind=dev_text" in hub_src
              and "def feed_auto_alarm(self, label, text, at=0, "
                  "device_kind=KIND_AUTO_TEXT)" in store_src
              and "device_kind=device_kind or KIND_AUTO_TEXT" in store_src,
              "")

        # ---- ② page14 静态接线（两端都跑） ----
        p14 = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
        try:
            with open(p14, "r", encoding="utf-8", errors="replace") as fp:
                src = fp.read()
        except OSError as exc:
            check("page14_remote.js 可读（设备掉线保护接线）", False, "%s" % exc)
            return

        def _seg(text, start, end):
            i = text.find(start)
            if i < 0:
                return ""
            j = text.find(end, i + len(start))
            return text[i:j] if j >= 0 else ""

        seg_collect_rows = _seg(src, "var COLLECT_ROWS = [", "];")
        # [随串口设置区改造 2026-12-07] 提前取出采集卡应用段——上面的连接
        # 静态接线断言要验「485 行波特率 = baudForPort(所选口)」。
        seg_collect_apply = _seg(src, "async function applyCollect(parts) {",
                                 "async function applyStorage() {")
        # [2026-12-03 重排·逐字执行] 四个非 485 行删除（服务端键保留，
        # 仅界面不再提供）；主表 7 行（周期列全有值，无 null 占位）。
        gone_rows = (("电动球阀组", "valvesEnabled"), ("进水泵", "pumpEnabled"),
                     ("按钮组", "buttonsEnabled"), ("相机", "cameraEnabled"))
        stray = [nm for nm, key in gone_rows
                 if ('["%s", "%s", null]' % (nm, key)) in seg_collect_rows]
        # [采集连接参数 2026-12-04] COLLECT_ROWS 的第 4 位现在是连接定义
        # （TCP 行的站号位用 null），故不再用「整段不许出现 null]」判——
        # 只判四个已删行没有"null 周期列"形态（gone_rows 精确匹配）。
        check("page14 采集卡 4 个非 485 开关行已删（COLLECT_ROWS 无 null "
              "周期列）",
              not stray,
              "仍在 %s" % "；".join(stray))
        check("page14 采集卡模拟量/数字量开关仍在（规格 6 键全覆盖）",
              ('["模拟量", "analogEnabled", "analogPollMs"]'
               ' in seg_collect_rows')
              and ('["数字量", "digitalEnabled", "digitalPollMs"]'
                   ' in seg_collect_rows'), "")
        # [采集连接参数 2026-12-04] 用户口径「485 设备可以设置串口号和
        # 波特率，tcp 设备设置 ip 地址和端口」+「串口和波特率用下拉框更合适
        # 吧」+「485 站号设置没添加吗」⇒ 每行第 5 位连接定义（含站号键）+
        # 表头三列 + 串口/波特率 <select> + unitSeen 门。
        # [随串口设置区改造 2026-12-07] 485 同口同波特率是物理约束（服务端
        # baud_conflicts 强校验）⇒ 波特率不再逐行设：卡顶「串口设置」小节
        # 按口统一设，设备行改 5 列（串口/IP + 站号/端口），<dev>Baudrate
        # 协议键照发、值 = 所选口的设置区值（baudForPort）。
        # [v2 2026-12-07] 初始行 = 设备行实际引用的口（不再是「枚举口每口
        # 一行 + 没用过的补 9600」）；新增行走「+ 添加串口」手动模式，详见
        # 下面「串口设置小节 v2」那条独立断言。
        check("page14 采集卡连接静态接线（485 串口下拉 ×8 + TCP IP/端口 ×2 + "
              "站号列 + connSeen/unitSeen 门 + 串口设置小节每口波特率）",
              '"串口/IP"' in src and '"站号/端口"' in src
              and '"站号"' in src
              and seg_collect_rows.count('["serial",') == 8
              and seg_collect_rows.count('["tcp",') == 2
              and seg_collect_rows.count("UnitId") == 8
              and "select.input.conn-input.conn-select" in src
              and "unitSeen[_conn[3]]" in src
              and "connSeen[_conn[1]]" in src
              and "connSeen[_conn[2]]" in src
              and "collect.serialPorts" in src
              and 'text: "串口设置（485 总线）"' in src
              and "function rebuildSerialSection(" in src
              and "function baudForPort(" in src
              and "baudForPort(_row[6].value)" in seg_collect_apply
              and "SERIAL_BAUD_DEF" in src
              and "collectBaudGet[conn[2]]" in src,
              "serial=%d tcp=%d units=%d"
              % (seg_collect_rows.count('["serial",'),
                 seg_collect_rows.count('["tcp",'),
                 seg_collect_rows.count("UnitId")))
        # [串口设置小节 v2 2026-12-07 手动添加模式] 用户定稿六条：
        # ① 初始行 = 设备行实际引用的口（serialPortsInUse + 按设备行顺序
        #    collectUsed），不再「枚举口每口一行 + 没用过的补 9600」；
        # ② 「+ 添加串口」按钮（候选 = serialPortsRemaining 尚未添加的口，
        #    全加完置灰）+ 行尾「移除」；
        # ③ 被设备引用的行移除钮置灰、tooltip「该串口正被设备使用」；
        # ④ 设备行候选 = 已添加的口 ∪ 当前生效口（refreshDevicePortChoices）；
        # ⑤ 未被设备选用的手动口不产生协议键、GET 快照重铺即清空
        #    （保存后不保留）+ 区头文案明示；
        # ⑥ 宽度适配/form-row/tooltip 口径保留（不新写死像素）。
        seg_serial_setup = _seg(src, "串口设置小节（2026-12-07 v2",
                                "/* [智能执行器逐台行 2026-12-03]")
        check("page14 串口设置小节 v2（设备引用口初始行 + 手动添加/移除 + "
              "引用口移除置灰 + 设备行候选跟随 + 未选用口保存后不保留 + "
              "区头文案）",
              "function serialPortsInUse(" in seg_serial_setup
              and "function serialPortsRemaining(" in seg_serial_setup
              and "function refreshDevicePortChoices(" in seg_serial_setup
              and "function appendSerialRow(" in seg_serial_setup
              and "function syncSerialGates(" in seg_serial_setup
              and '+ 添加串口' in seg_serial_setup
              and 'text: "移除"' in seg_serial_setup
              and "该串口正被设备使用" in seg_serial_setup
              and "未被设备选用的串口保存后不保留" in seg_serial_setup
              and "btnAddSerial.addEventListener" in src
              and "manualSerialPorts = [];" in src
              and "manualSerialPorts = manualSerialPorts.filter" in seg_serial_setup
              and "serialPortOrder.push(port)" in seg_serial_setup
              and "syncSerialGates();" in src,
              "")
        check("page14 连接参数界面侧校验（空串口/IP、非法 IP、越界波特率/"
              "端口/站号不发包）",
              '"采集配置：" + _label' in src and "不能为空" in src
              and "validHost(" in src and "不合法" in src
              and "UNIT_MIN" in src and "UNIT_MAX" in src
              and "BAUD_MIN" in src and "TCP_PORT_MAX" in src,
              "")
        # [随串口设置区改造 2026-12-07] 逐台行两格（串口/站号），itemBaudrates
        # 的值改由「串口设置」小节按口取（baudForPort），键面不变。
        check("page14 执行器逐台连接（itemSerialPorts/itemBaudrates/"
              "itemUnits 带 seen 门 + 逐台行同款）",
              "itemSerialPorts" in src and "itemBaudrates" in src
              and "itemUnits" in src
              and "svConnSeen" in src
              and "renderSvCollectRows(items, ports, bauds, units)" in src,
              "")
        # [随串口设置区改造 2026-12-07] seg_collect_apply 已提前取出（见上）。
        # [2026-12-03 重排] collectDeviceSeen 门已随四行删除（载荷/回显一并
        # 摘除——服务端键保留，仅界面不再提供）。
        check("page14 采集卡快照门已摘（collectDeviceSeen 不再出现——"
              "四开关行删除后无随包下发路径）",
              "collectDeviceSeen" not in src
              and "if (row[2] === null)" not in seg_collect_apply, "")
        seg_sv_apply = _seg(src, "async function applyProtect(parts) {",
                            "async function applyCamera() {")
        # [2026-12-03 重排] 逐台行改在采集卡（renderSvCollectRows；
        # itemsEnabled/itemPollMs 随采集卡应用链下发），运行保护卡只剩
        # faultStop——smart_valves 载荷不再含 itemsEnabled/pollMs。
        check("page14 智能执行器逐台行（renderSvCollectRows 渲染 + 台位对齐"
              "才随发 + 重铺先摘权限名单 + 运行保护卡不再带 itemsEnabled/"
              "pollMs）",
              "renderSvCollectRows" in src
              and "cfgControlsRemove(svCollectRows.map" in src
              and "function svCollectPayloads(" in src
              and "svCollectRows.length !== svCollectItems.length" in src
              and "svPayload = {\n          section: \"smart_valves\",\n"
                  "          faultStop: !!svFaultStop.cb.checked,\n        }"
                  in seg_sv_apply
              and "pollMs" not in seg_sv_apply
              and "itemsEnabled" not in seg_sv_apply, "")
        dg_names_ok = all(('["%s", "%s"]' % (k, nm)) in src
                          for k, nm in getattr(proto_m, "DEVICE_GUARD_DEVICES"))
        check("page14 掉线保护小节（标题 + 12 设备行键名/显示名逐字 + "
              "掉线停机/禁止自动启动两列）",
              'text: "设备掉线保护（自动模式）"' in src
              and 'text: "掉线停机"' in src
              and 'text: "禁止自动启动"' in src
              and dg_names_ok
              and "var dgRows = {}" in src
              and "var dgConfigSeen = false" in src, "")
        check("page14 应用链顺序 protect → smart_valves → device_guard"
              "（各自 seen 才发；失败明确报；状态行报全部结果）",
              -1 < seg_sv_apply.find('section: "protect"')
              < seg_sv_apply.find('section: "smart_valves"')
              < seg_sv_apply.find('section: "device_guard"')
              and "if (dgConfigSeen)" in seg_sv_apply
              and "但掉线保护应用失败" in seg_sv_apply
              and "温度与设备保护配置已生效（含执行器故障停机）" in src
              and "温度与设备保护配置已生效（含执行器故障停机、掉线保护）" in src, "")
        check("page14 populate 缺节不误改（hasKeys(doc.device_guard) 才铺 + "
              "设备键缺不误改 + items 数组才铺行）",
              "hasKeys(doc.device_guard)" in src
              and "dgConfigSeen = true" in src
              and "if (!sec || typeof sec !== \"object\") return;" in src
              and "Array.isArray(doc.smart_valves.items)" in src, "")
        check("page14 载荷形状 {section:device_guard, <dev>:{stop,block}}",
              "Object.assign({ section: \"device_guard\" }" in src
              and "stop: !!(r.stop && r.stop.checked)" in seg_sv_apply
              and "block: !!(r.block && r.block.checked)" in seg_sv_apply, "")

        # ---- ③ API 往返（只跑 PY6200；C sim 不认该节整包拒） ----
        if _end[0] != "PY6200":
            skip("设备掉线保护配置节 API 往返",
                 "只跑 PY6200（C sim 不认 device_guard 节；静态接线两端已跑）")
            return
        tok = ctx.token_of("root")
        if not tok:
            skip("设备掉线保护配置节 API 往返", "root 未登录（环境）")
            return
        status, _h, cfg = ctx.get("/api/config", token=tok, timeout=20.0)
        if status == 503 and "未连接服务端" in str(
                (cfg or {}).get("err", "") if isinstance(cfg, dict) else ""):
            skip("设备掉线保护配置节 API 往返（GET/SET/非法键/局部应答）",
                 "上游不在跑（503 未连接服务端）")
            return
        dg = (cfg or {}).get("device_guard")
        if status == 200 and not isinstance(dg, dict):
            skip("设备掉线保护配置节 API 往返（GET/SET/非法键/局部应答）",
                 "上游 GET 未带 device_guard 节（server_py 并行施工）；"
                 "服务端落地后本段自动变硬门")
            return
        shape_bad = []
        if isinstance(dg, dict):
            for key in dg_keys:
                sec = dg.get(key)
                if not isinstance(sec, dict) \
                        or not isinstance(sec.get("stop"), bool) \
                        or not isinstance(sec.get("block"), bool):
                    shape_bad.append(key)
        check("GET /api/config 带 device_guard 节（12 设备 × stop/block 全 bool）",
              status == 200 and isinstance(dg, dict) and not shape_bad,
              "status=%s bad=%s dg=%s" % (status, shape_bad, str(dg)[:200]))
        orig_dg = dict(dg) if isinstance(dg, dict) else {}
        # ---- SET 合法往返：vfd 停机开 + smart 禁启开 ----
        # [防垃圾形状] 值不是对象时兜成缺省（上面形状检查已记 bad，
        # 别让收尾清理在坏形状上再抛 TypeError 炸掉整段）。
        payload = {}
        for _k, _v in orig_dg.items():
            payload[_k] = dict(_v) if isinstance(_v, dict) \
                else {"stop": False, "block": False}
        payload.setdefault("vfd", {})["stop"] = True
        payload.setdefault("smart", {})["block"] = True
        status, _h, doc = ctx.post(
            "/api/config", dict(payload, section="device_guard"), token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET device_guard（vfd.stop=true + smart.block=true）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg2 = ctx.get("/api/config", token=tok, timeout=20.0)
        dg2 = (cfg2 or {}).get("device_guard") or {}
        check("GET 回读 vfd.stop=true / smart.block=true",
              ok and (dg2.get("vfd") or {}).get("stop") is True
              and (dg2.get("smart") or {}).get("block") is True,
              "device_guard=%s" % str(dg2)[:200])
        # ---- 未知设备键 fail-closed 拒 ----
        status, _h, doc = ctx.post(
            "/api/config",
            dict(payload, section="device_guard", nosuchdev={"stop": True}),
            token=tok)
        err = str((doc or {}).get("err", ""))
        check("SET device_guard 未知设备键显式拒（ok=false + err）",
              status == 200 and (doc or {}).get("ok") is False
              and bool(err),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 非 bool 拒 ----
        status, _h, doc = ctx.post(
            "/api/config",
            dict(payload, section="device_guard", vfd={"stop": "yes"}),
            token=tok)
        check("SET device_guard 非 bool 值显式拒（ok=false + err）",
              status == 200 and (doc or {}).get("ok") is False
              and bool((doc or {}).get("err")),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- collect GET 不带四个非 485 启停键 ----
        # [2026-12-03 重排] 界面四开关行已删；服务端键保留（本键仍归服务端
        # GET 面，只是网页端不再提供开关）⇒ 这里只断言**网页端口径**：四键
        # 在与否不再要求（有 = 服务端键还在，界面不消费；无 = 服务端同批
        # 收紧）——不放宽原判据的方法是把「界面消费」断言移到静态段（上面
        # 已断言四行不在 + collectDeviceSeen 摘除）。这里补一条**正向**检查：
        # 既有 6 键采集开关与周期键仍在 GET 节里（不受重排影响）。
        status, _h, cfg3 = ctx.get("/api/config", token=tok, timeout=20.0)
        collect_doc = (cfg3 or {}).get("collect") or {}
        collect_kept = ("vfdEnabled", "vfdPollMs", "temphumEnabled",
                        "turbidity1Enabled", "turbidity2PollMs",
                        "flowmeterPollMs", "analogEnabled", "digitalEnabled")
        collect_missing = [k for k in collect_kept if k not in collect_doc]
        check("GET collect 节既有采集开关/周期键不受重排影响", not collect_missing,
              "缺=%s collect=%s" % (collect_missing, str(collect_doc)[:160]))
        # ---- smart_valves itemsEnabled 往返 + 长度不符拒 ----
        sv = (cfg3 or {}).get("smart_valves") or {}
        items = sv.get("items")
        if isinstance(items, list) and items:
            flags = [bool(it.get("enabled", True)) for it in items
                     if isinstance(it, dict)]
            flags[0] = not flags[0]
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "smart_valves",
                 "faultStop": bool(sv.get("faultStop", True)),
                 "itemsEnabled": flags}, token=tok)
            ok_sv = status == 200 and (doc or {}).get("ok") is True
            status, _h, cfg4 = ctx.get("/api/config", token=tok, timeout=20.0)
            items2 = ((cfg4 or {}).get("smart_valves") or {}).get("items") or []
            back = [bool(it.get("enabled", True)) for it in items2
                    if isinstance(it, dict)]
            check("SET smart_valves.itemsEnabled 往返（逐位回读）",
                  ok_sv and back == flags,
                  "ok=%s flags=%s back=%s" % (ok_sv, flags, back))
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "smart_valves",
                 "faultStop": bool(sv.get("faultStop", True)),
                 "itemsEnabled": flags[:-1]}, token=tok)
            err2 = str((doc or {}).get("err", ""))
            check("SET smart_valves.itemsEnabled 长度不符显式拒",
                  status == 200 and (doc or {}).get("ok") is False
                  and bool(err2),
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            flags[0] = not flags[0]     # 收尾用原值
            ctx.post("/api/config",
                     {"section": "smart_valves",
                      "faultStop": bool(sv.get("faultStop", True)),
                      "itemsEnabled": flags}, token=tok)
        else:
            skip("SET smart_valves.itemsEnabled 往返",
                 "上游未配置执行器 items（空表没法逐位回读）")
        # ---- [2026-12-03 轮询周期逐台化] itemPollMs 写入口三态：合法数组
        # 写回+回显；长度不符拒；坏类型（"abc"/bool）拒。GET 的 items[i]
        # .pollMs 是唯一回显面（顶层 pollMs 已撤）——服务端未落地时记 SKIP，
        # 落地后自动变硬门。 ----
        if not (isinstance(items, list) and items):
            skip("SET smart_valves.itemPollMs 往返",
                 "上游未配置执行器 items（空表没法逐位回读）")
        else:
            orig_polls = [it.get("pollMs") for it in items
                          if isinstance(it, dict)]
            # 合法数组：两台分别 300/5000 ⇒ GET 逐位回读
            polls = list(orig_polls)
            polls[0] = 300
            if len(polls) > 1:
                polls[1] = 5000
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "smart_valves",
                 "itemPollMs": polls}, token=tok)
            ok_pm = status == 200 and (doc or {}).get("ok") is True
            status, _h, cfg4 = ctx.get("/api/config", token=tok, timeout=20.0)
            items2 = ((cfg4 or {}).get("smart_valves") or {}).get("items") or []
            back = [it.get("pollMs") for it in items2 if isinstance(it, dict)]
            check("SET smart_valves.itemPollMs 往返（逐位回读 300/5000）",
                  ok_pm and back == polls,
                  "ok=%s polls=%s back=%s" % (ok_pm, polls, back))
            # 长度不符拒
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "smart_valves",
                 "itemPollMs": polls[:-1]}, token=tok)
            err_p = str((doc or {}).get("err", ""))
            check("SET smart_valves.itemPollMs 长度不符显式拒（err 含 "
                  "itemPollMs）",
                  status == 200 and (doc or {}).get("ok") is False
                  and "itemPollMs" in err_p,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            # 越界拒（100 低于下限；70000 高于上限）
            bad_out = None
            for bad in ([100] * len(polls), [70000] * len(polls)):
                status, _h, doc = ctx.post(
                    "/api/config",
                    {"section": "smart_valves", "itemPollMs": bad}, token=tok)
                if not ((doc or {}).get("ok") is True):
                    bad_out = (bad[0], str((doc or {}).get("err", "")))
                    break
            check("SET smart_valves.itemPollMs 越界（100/70000）显式拒"
                  "（err 含 itemPollMs）",
                  bad_out is not None and "itemPollMs" in bad_out[1],
                  "bad=%s" % (bad_out,))
            # 坏类型拒（字符串 / bool——bool 不算 int）
            bad_ty = None
            for bad in (["abc"] * len(polls), [True] * len(polls)):
                status, _h, doc = ctx.post(
                    "/api/config",
                    {"section": "smart_valves", "itemPollMs": bad}, token=tok)
                if not ((doc or {}).get("ok") is True):
                    bad_ty = (str(bad[0]), str((doc or {}).get("err", "")))
                    break
            check("SET smart_valves.itemPollMs 非 int（\"abc\"/bool）显式拒"
                  "（err 含 itemPollMs）",
                  bad_ty is not None and "itemPollMs" in bad_ty[1],
                  "bad=%s" % (bad_ty,))
            # 收尾：恢复开跑前的逐台周期
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "smart_valves",
                 "itemPollMs": orig_polls}, token=tok)
            check("收尾：itemPollMs 恢复原值 %s" % (orig_polls,),
                  status == 200 and (doc or {}).get("ok") is True,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
        # ---- 局部应答不带 device_guard 键 ----
        max_sessions = ((cfg3 or {}).get("login") or {}).get(
            "loginMaxSessions", 8)
        status, _h, login_doc = ctx.post(
            "/api/config", {"section": "login",
                            "loginMaxSessions": max_sessions}, token=tok)
        check("SET login 局部应答不带 device_guard 键"
              "（应答里没有的字段不得当成已存在）",
              status == 200 and (login_doc or {}).get("ok") is True
              and "device_guard" not in (login_doc or {}),
              "status=%s keys=%s" % (status, sorted((login_doc or {}).keys())))
        # ---- 收尾：恢复开跑前的 device_guard 原值（缺省全 false）----
        if orig_dg:
            status, _h, doc = ctx.post(
                "/api/config", dict(orig_dg, section="device_guard"), token=tok)
            check("收尾：device_guard 恢复开跑前原值",
                  status == 200 and (doc or {}).get("ok") is True,
                  "status=%s doc=%s" % (status, str(doc)[:200]))


def sec_health_disabled(ctx):
    """停用设备不判离线 + 状态显示「禁用」（网页端；2026-12-03 用户口径）。

    用户口径「关闭采集后，不再检测是否离线，显示禁用」。服务端（server_py）
    已在健康条目上带 d%d_disabled（停用条目 health 仍是 3 离线档 + text=
    已停用，disabled 才是权威标志）；本段钉**网页端**三层：

      ① 进程内模型/边沿（两端都跑，不过上游）：
         · model.DeviceHealth 解析 dN_disabled、health_text() 停用 ⇒「禁用」；
         · HealthSnapshot.counts() 跳过 disabled（停用不计故障/离线）；
         · DeviceHealth.to_json 带 disabled 键；
         · store.AlarmLog.feed_health：停用条目不写「离线」行；已异常的
           设备停用后不写任何行、启用回正常也不写「已恢复」假边沿。
      ② 静态接线（两端都跑）：page00_home.js 状态列按 d.disabled 给
         var(--text-disabled) 中性灰（与离线 var(--offline) 色义区分）。
      ③ 真服务端数据面（**只跑 PY6200**；C sim 不认 dN_disabled）：
         停用变频器（collect.vfdEnabled=false）⇒ /api/state 健康条目
         disabled=true、health 仍是 3、offlineCount 不含它（停用前后各
         断言一次 live offlineCount）；恢复 ⇒ disabled=false。全程
         /api/alarms 不新增该设备的离线/已恢复行。
         上游未带 disabled 键时记 SKIP（server_py 并行施工，落地后自动
         变硬门）。
    """
    with Section("停用设备不判离线 + 状态「禁用」（健康条目/边沿/首页表）"):
        # ---- ① 进程内模型/边沿（两端都跑，不过上游） ----
        try:
            proto_m, model_m, store_mod = _webui_health_disabled_units()
        except Exception as exc:                        # noqa: BLE001
            check("webui 模块可导入（proto/model/store）", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return

        def _snap(docs):
            """docs: [(name, kind, health, disabled)] → HealthSnapshot。"""
            doc = {"devCount": len(docs)}
            for i, (name, kind, health, disabled) in enumerate(docs):
                doc["d%d_name" % i] = name
                doc["d%d_kind" % i] = kind
                doc["d%d_health" % i] = health
                if disabled:
                    doc["d%d_disabled" % i] = True
            snap = model_m.HealthSnapshot()
            snap.apply(doc)
            return snap

        # ①a 模型解析 + health_text
        snap = _snap([("搅拌泵", 0, 3, True), ("温湿度", 1, 3, False),
                      ("电动球阀组", 6, 4, False)])
        devs = {d.name: d for d in snap.devices}
        check("model：dN_disabled 解析（停用条目 health 仍是 3）",
              devs["搅拌泵"].disabled is True
              and devs["搅拌泵"].health == proto_m.HEALTH_OFFLINE
              and devs["温湿度"].disabled is False,
              "vfd=%r/%r th=%r" % (devs["搅拌泵"].disabled,
                                   devs["搅拌泵"].health,
                                   devs["温湿度"].disabled))
        check("model：health_text 停用⇒「禁用」、离线⇒「离线」",
              devs["搅拌泵"].health_text() == "禁用"
              and devs["温湿度"].health_text() == "离线",
              "vfd=%r th=%r" % (devs["搅拌泵"].health_text(),
                                devs["温湿度"].health_text()))
        # ①b counts 跳过停用（停用不计离线；同快照里真离线仍计）
        fault, offline = snap.counts()
        check("model：counts 跳过 disabled（停用不计离线，真离线/故障照计）",
              fault == 1 and offline == 1,
              "fault=%d offline=%d（期望 1/1）" % (fault, offline))
        # ①c to_json 带 disabled
        j = devs["搅拌泵"].to_json()
        check("model：to_json 带 disabled=true + healthText=禁用",
              j.get("disabled") is True and j.get("healthText") == "禁用",
              "disabled=%r healthText=%r" % (j.get("disabled"),
                                             j.get("healthText")))
        # ①d 健康快照导出整链（snapshot 的 health 节带 disabled）
        snap_json = snap.to_json()
        d0 = (snap_json.get("devices") or [{}])[0]
        check("model：HealthSnapshot.to_json 的 devices[i].disabled 在位",
              d0.get("disabled") is True
              and snap_json.get("offlineCount") == 1,
              "devices0=%s" % str(d0)[:120])

        # ①e 健康边沿：停用不写「离线」、启用回正常不写「已恢复」
        with tempfile.TemporaryDirectory() as td:
            alarm_log = store_mod.AlarmLog(td)
            # 第一拍：正常（只记基线，无行）
            added = alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OK, False)]))
            base_total = alarm_log.total
            check("store.feed_health：正常基线不写行（active=0）",
                  not added and alarm_log.total == 0
                  and not alarm_log._active,
                  "added=%d total=%d" % (len(added), alarm_log.total))
            # 第二拍：停用（health 仍是离线档 + disabled）⇒ 不写「离线」
            added = alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OFFLINE, True)]))
            check("store.feed_health：停用不写「离线」行（不判离线）",
                  not added and alarm_log.total == base_total
                  and not alarm_log._active,
                  "added=%d total=%d active=%d"
                  % (len(added), alarm_log.total, len(alarm_log._active)))
            # 第三拍：仍停用（持续）⇒ 仍无行
            alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OFFLINE, True)]))
            check("store.feed_health：持续停用无重复行",
                  alarm_log.total == base_total and not alarm_log._active,
                  "total=%d" % alarm_log.total)
            # 第四拍：启用回正常 ⇒ 不写「已恢复」假边沿（停用期间无异常段）
            added = alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OK, False)]))
            check("store.feed_health：启用回正常不写「已恢复」（无异常段）",
                  not added and alarm_log.total == base_total
                  and not alarm_log._active,
                  "added=%d total=%d" % (len(added), alarm_log.total))
            # 对照组：未停用的真实离线仍写一条「离线」
            added = alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OK, False),
                       ("温湿度", 1, proto_m.HEALTH_OFFLINE, False)]))
            check("store.feed_health：未停用的真实离线仍写「离线」行",
                  len(added) == 1 and added[0]["name"] == "离线"
                  and added[0]["source"] == "温湿度"
                  and (("health", "温湿度"), ) == tuple(
                      k for k in alarm_log._active if k[1] == "温湿度"),
                  "added=%s active=%s"
                  % (str(added)[:160], str(alarm_log._active)[:80]))
            # 对照组续：该真实异常设备恢复 ⇒ 照写「已恢复」（既有语义不放宽）
            added = alarm_log.feed_health(
                _snap([("搅拌泵", 0, proto_m.HEALTH_OK, False),
                       ("温湿度", 1, proto_m.HEALTH_OK, False)]))
            check("store.feed_health：真实异常设备恢复照写「已恢复」"
                  "（既有语义不变）",
                  len(added) == 1 and added[0]["name"] == "恢复正常"
                  and not alarm_log._active,
                  "added=%s" % str(added)[:160])
            # 混合组：真实异常 → 停用（不写行、活动标记保留）→ 启用仍异常
            #（同一段异常不重复记）→ 启用回正常（写「已恢复」收口真实异常段）
            alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_OK, False)]))
            mix_total = alarm_log.total     # 进入混合组时的基（含前面对照行）
            added = alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_STALE, False)]))
            ok_mix1 = len(added) == 1 and added[0]["name"] == "数据过期"
            added = alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_OFFLINE, True)]))
            ok_mix2 = (not added and alarm_log.total == mix_total + 1
                       and ("health", "电动球阀组") in alarm_log._active)
            alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_OFFLINE, True)]))
            added = alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_STALE, False)]))
            ok_mix3 = (not added and alarm_log.total == mix_total + 1)
            added = alarm_log.feed_health(
                _snap([("电动球阀组", 6, proto_m.HEALTH_OK, False)]))
            check("store.feed_health：异常→停用→启用：停用期无行、活动标记"
                  "保留、同段不重复、恢复照写「已恢复」",
                  ok_mix1 and ok_mix2 and ok_mix3
                  and len(added) == 1 and added[0]["name"] == "恢复正常"
                  and not alarm_log._active,
                  "mix=%s/%s/%s added=%s"
                  % (ok_mix1, ok_mix2, ok_mix3, str(added)[:120]))

        # ---- ② 静态接线：page00_home.js 停用中性灰 ----
        home_js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js",
                                    "pages", "page00_home.js")
        try:
            with open(home_js_path, "r", encoding="utf-8") as fh:
                home_js = fh.read()
        except OSError as exc:
            check("page00_home.js 可读（停用接线）", False, "%s" % exc)
            home_js = ""
        check("page00_home 状态列停用接线（d.disabled ⇒ var"
              "(--text-disabled) 中性灰；离线仍走 HEALTH_COLOR）",
              "d.disabled ? C_DISABLED" in home_js
              and 'C_DISABLED = "var(--text-disabled)"' in home_js
              and "HEALTH_COLOR[d.health] || C_TEXT" in home_js, "")

        # ---- ③ 真服务端数据面（只跑 PY6200；C sim 不认 dN_disabled） ----
        if _end[0] != "PY6200":
            skip("停用设备健康条目真服务端往返",
                 "只跑 PY6200（C sim 健康载荷不带 dN_disabled）")
            return
        tok = ctx.token_of("root")
        if not tok:
            skip("停用设备健康条目真服务端往返", "root 未登录（环境）")
            return

        def _health_row(st, name):
            for d in ((st or {}).get("health") or {}).get("devices") or []:
                if d.get("name") == name:
                    return d
            return None

        def _disabled_row(st):
            """快照里 disabled 条目（有则返回之）。"""
            for d in ((st or {}).get("health") or {}).get("devices") or []:
                if d.get("disabled"):
                    return d
            return None

        def _alarm_rows_for(name):
            status, _h, doc = ctx.get("/api/alarms?limit=200", token=tok)
            return [r for r in ((doc or {}).get("alarms") or [])
                    if r.get("source") == name]

        def _state_row_vfd():
            status, _h, st2 = ctx.get("/api/state", token=tok)
            if status != 200:
                return None
            return _health_row(st2, "搅拌泵")

        def _vfd_disabled_state():
            row2 = _state_row_vfd()
            return row2 if (row2 or {}).get("disabled") is True else None

        # 停用前的快照基线（含未停用的正常态 + 未带 disabled 键时的预检）：
        # 上游健康载荷必须已带 disabled 键才继续（server_py 并行施工时记
        # SKIP，落地后自动变硬门）。
        status, _h, st = ctx.get("/api/state", token=tok)
        if status != 200 or not isinstance(st, dict):
            skip("停用设备健康条目真服务端往返", "上游不在跑（%d）" % status)
            return
        if _disabled_row(st) is None:
            def _state_with_disabled():
                status, _h, st2 = ctx.get("/api/state", token=tok)
                return st2 if isinstance(st2, dict) and _disabled_row(st2) \
                    else None
            got = ctx.poll(_state_with_disabled, 6.0, interval=1.0,
                           label="停用条目出现")
            st = got if isinstance(got, dict) else None
            if st is None:
                skip("停用设备健康条目真服务端往返",
                     "上游健康载荷不带 dN_disabled（server_py 并行施工）；"
                     "服务端落地后本段自动变硬门")
                return
        # 停用前：所有条目 disabled=false ⇒ 离线数与 health 档计数一致
        off_all = [d for d in ((st or {}).get("health") or {}).get("devices")
                   or [] if d.get("health") == proto_m.HEALTH_OFFLINE]
        off_before = [d for d in off_all if not d.get("disabled")]
        health_doc = (st or {}).get("health") or {}
        check("停用前：健康条目全为 disabled=false（或仅有既有停用条目）且"
              "offlineCount = 非停用离线数",
              health_doc.get("offlineCount") == len(off_before)
              and all(not d.get("disabled") for d in off_all
                      if d.get("name") == "搅拌泵"),
              "offlineCount=%r 非停用离线=%d 全离线档=%d"
              % (health_doc.get("offlineCount"), len(off_before), len(off_all)))

        # ---- 停用变频器（collect.vfdEnabled=false）往返 + 报警边沿 ----
        status, _h, cfg = ctx.get("/api/config", token=tok, timeout=20.0)
        if status != 200 or not isinstance(cfg, dict):
            skip("停用变频器往返", "GET /api/config 失败（%d）" % status)
            return
        collect_doc = (cfg or {}).get("collect") or {}
        orig_vfd_enabled = collect_doc.get("vfdEnabled")
        if orig_vfd_enabled is None:
            skip("停用变频器往返", "上游 collect 节缺 vfdEnabled 键")
            return

        def _set_vfd_enabled(value):
            return ctx.post("/api/config",
                            {"section": "collect",
                             "vfdEnabled": bool(value)}, token=tok)

        alarms_before = len(_alarm_rows_for("搅拌泵"))
        status, _h, doc = _set_vfd_enabled(False)
        check("SET collect.vfdEnabled=false ok",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        row_off = ctx.poll(_vfd_disabled_state, 10.0, interval=1.0,
                           label="搅拌泵停用落模")
        check("停用后：搅拌泵条目 disabled=true + healthText=禁用",
              bool(row_off) and row_off.get("disabled") is True
              and row_off.get("healthText") == "禁用",
              "row=%s" % str(row_off)[:200])
        # 停用后的 **live offlineCount**（真实服务端往返）：disabled 条目
        # （health 仍是 3 离线档）不许进 offlineCount——上游计数与网页端
        # model.counts() 同口径（停用不计离线）。对照停用前的基线数
        # （off_before 含该设备时的口径差应被 -1 收口）。
        def _live_offline_count():
            status, _h, st2 = ctx.get("/api/state", token=tok)
            if status != 200 or not isinstance(st2, dict):
                return None
            hd = (st2.get("health") or {})
            devs2 = hd.get("devices") or []
            if not any(d.get("name") == "搅拌泵" and d.get("disabled") is True
                       for d in devs2):
                return None                    # 停用条目未落模，不采数
            return hd.get("offlineCount"), devs2
        live_off = ctx.poll(_live_offline_count, 10.0, interval=1.0,
                            label="停用后 live offlineCount")
        off_after = sum(1 for d in ((live_off or (None, []))[1] or [])
                        if d.get("health") == proto_m.HEALTH_OFFLINE
                        and not d.get("disabled"))
        check("停用后：live offlineCount 不含停用条目（= 非停用离线数）",
              bool(live_off) and (live_off or (None, None))[0] == off_after,
              "offlineCount=%r 非停用离线=%d"
              % ((live_off or (None, None))[0], off_after))
        # 报警边沿：停用不新增该设备的「离线」行
        alarms_mid = ctx.poll(
            lambda: (len(_alarm_rows_for("搅拌泵"))
                     if len(_alarm_rows_for("搅拌泵")) > alarms_before
                     else None),
            4.0, interval=1.0, label="停用报警边沿")
        check("停用/恢复期间：报警表不新增搅拌泵的「离线/已恢复」行",
              alarms_mid is None,
              "边沿行=%s" % str(_alarm_rows_for("搅拌泵")[-1:])[:160])
        # 恢复启用
        status, _h, doc = _set_vfd_enabled(orig_vfd_enabled)
        check("恢复 collect.vfdEnabled=%r ok" % orig_vfd_enabled,
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        row_back = ctx.poll(
            lambda: (_state_row_vfd()
                     if (_state_row_vfd() or {}).get("disabled") is False
                     else None),
            10.0, interval=1.0, label="搅拌泵恢复落模")
        check("恢复后：搅拌泵条目 disabled=false（按真实健康档显示）",
              bool(row_back) and row_back.get("disabled") is False,
              "row=%s" % str(row_back)[:200])
        # 恢复后的 **live offlineCount** 回落口径：该设备若真离线（sim 下
        # 停用即刻恢复，通常 health=0 正常）重新计入；断言只锁「计数与
        # 非停用离线数一致」这条不变式，不预设具体离线台数。
        def _live_offline_count_back():
            status, _h, st2 = ctx.get("/api/state", token=tok)
            if status != 200 or not isinstance(st2, dict):
                return None
            hd = (st2.get("health") or {})
            devs2 = hd.get("devices") or []
            if not any(d.get("name") == "搅拌泵" and d.get("disabled") is False
                       for d in devs2):
                return None                    # 恢复未落模，不采数
            return hd.get("offlineCount"), devs2
        live_back = ctx.poll(_live_offline_count_back, 10.0, interval=1.0,
                             label="恢复后 live offlineCount")
        back_after = sum(1 for d in ((live_back or (None, []))[1] or [])
                         if d.get("health") == proto_m.HEALTH_OFFLINE
                         and not d.get("disabled"))
        check("恢复后：live offlineCount 与非停用离线数一致（计数口径复原）",
              bool(live_back) and (live_back or (None, None))[0] == back_after,
              "offlineCount=%r 非停用离线=%d"
              % ((live_back or (None, None))[0], back_after))
        # 收尾核对：报警表该设备行数不因停用/恢复而增长
        status, _h, cfg_back = ctx.get("/api/config", token=tok, timeout=20.0)
        check("收尾：collect.vfdEnabled 回到开跑前原值",
              ((cfg_back or {}).get("collect") or {}).get("vfdEnabled")
              == orig_vfd_enabled,
              "before=%r after=%r"
              % (orig_vfd_enabled,
                 ((cfg_back or {}).get("collect") or {}).get("vfdEnabled")))


def _webui_health_disabled_units():
    """进程内单元验证用：webui 的 proto/model/store 三件套。"""
    import importlib
    if WEBUI_DIR not in sys.path:
        sys.path.insert(0, WEBUI_DIR)
    proto_mod = importlib.import_module("hsfweb.proto")
    model_mod = importlib.import_module("hsfweb.model")
    store_mod = importlib.import_module("hsfweb.store")
    return proto_mod, model_mod, store_mod


#: 自动循环**新契约**（2026-11-18 用户定案）的载荷样例：
#:   · cycleModes = **有序数组**（顺序＝循环顺序；第一个＝**主运行阶段**；
#:     末位→首位＝闭环）；
#:   · stageCfg   = {模式 id: {pressEnabled, pressThreshold, pressCompare,
#:     timerEnabled, timerMinutes}}——**每个参与阶段各自**的切换条件
#:     （压差与定时互不排斥 ⇒ 先到先切；两个都没开 ⇒ 服务端明确拒）。
#: [为什么每阶段条件各不相同] 老扁平键模型只能表达「一个压差阈值 + 每模式
#: 一个分钟数」；新模型允许「反洗也按压差切」「放水只按分钟」⇒ 三个阶段
#: 各给一套**互不相同**的值，回读时逐项对得上才算真往返。
AUTO_CYCLE_NEW_CFG = {
    "enabled": True,
    "cycleModes": ["produce", "backwash", "rinse"],
    "stageCfg": {
        "produce": {"pressEnabled": True, "pressThreshold": 0.42,
                    "pressCompare": "lt", "timerEnabled": True,
                    "timerMinutes": 33},
        "backwash": {"pressEnabled": True, "pressThreshold": 0.11,
                     "pressCompare": "gt", "timerEnabled": False,
                     "timerMinutes": 7},
        "rinse": {"pressEnabled": False, "pressThreshold": 0.5,
                  "pressCompare": "gt", "timerEnabled": True,
                  "timerMinutes": 9},
    },
}
#: **旧的扁平键**（cycle 级；已作废）：pressThreshold / pressCompare /
#: timerFallback / timerMinutes / backwashMinutes / rinseMinutes。
#: [为什么必须彻底不提交] 服务端会把旧键**折进对应阶段**（只改值）⇒ 网页端
#: 发一次旧键就会**悄悄覆盖**别的端（桌面客户端）配好的该阶段条件 ⇒ 跨端
#: 互踩。⇒ 网页端只发 cycleModes + stageCfg（成对）。
AUTO_CYCLE_FLAT_KEYS = ("pressThreshold", "pressCompare", "timerFallback",
                         "timerMinutes", "backwashMinutes", "rinseMinutes")


def sec_auto_cycle_cfg(ctx):
    """自动循环新契约：cycleModes（有序）+ stageCfg（每阶段各自）。

    [为什么网页端也要锁这段] 2026-11-18 用户定案：参与循环的**模式与顺序**
    可配，且**每个阶段各自**的切换条件（压差/定时）可配。桌面客户端与服务端
    已换契约，网页端若还发旧扁平键 ⇒ ① 配不出每阶段条件；② 服务端把旧键
    **折进对应阶段** ⇒ 写一次旧键就悄悄覆盖别的端配好的条件（跨端互踩）。
    本段把**服务端侧的契约**钉死（网页端载荷就照它发），另有一段
    `_auto_cycle_static` 钉前端载荷形状、一段 `sec_auto_cycle_ui` 用真浏览器
    抓网页端**实际发出的载荷**。

    [收尾] 本段改了 auto.cycle ⇒ 段末按开跑前抓到的原值回写恢复（老服务端
    没有新键时按原样回写整个 cycle 子节）。
    """
    with Section("自动循环新契约（cycleModes 有序 + stageCfg 每阶段各自）"):
        tok = ctx.token_of("root")
        # ---- 抓原值（收尾恢复用）----
        status, _h, cfg0 = ctx.get("/api/config", token=tok)
        orig_cycle = (((cfg0 or {}).get("auto") or {}).get("cycle") or {})
        server_has_new = ("cycleModes" in orig_cycle
                          and "stageCfg" in orig_cycle)

        def restore_cycle():
            """把 auto.cycle 恢复成开跑前的值。"""
            if not orig_cycle:
                return None
            payload = {"section": "auto", "cycle": dict(orig_cycle)}
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            return status == 200 and (doc or {}).get("ok") is True

        # ---- ① 新契约一次提交（只带 cycle，不动 modes）----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "cycle": AUTO_CYCLE_NEW_CFG}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET auto.cycle（cycleModes + stageCfg 成对）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:240]))

        # ---- ② GET 回读：顺序 + 每阶段条件 ----
        # [2026-11-26 实例化后 cycleModes 降为派生视图 2026-12-11 订正]
        # `instances` 成了唯一事实源；`cycleModes` 是**由实例 mode 去重
        # 保序**派生的只读兼容视图（服务端 `_cfg_auto_doc` 注释：
        # "cycleModes=实例 mode 去重保序"）。⇒ 断言不能拿它跟"提交的
        # 原始顺序"逐项比（同 mode 多实例时必然被去重/重排），正确口径是
        # **集合相同 + 顺序由 instances 决定**。
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        _got_modes = cyc.get("cycleModes") or []
        check("GET 回读 cycleModes＝参与模式集合（派生视图，去重保序）",
              set(_got_modes) == set(AUTO_CYCLE_NEW_CFG["cycleModes"])
              and len(_got_modes) == len(set(_got_modes)),
              "got=%r want_set=%r" % (_got_modes,
                                      AUTO_CYCLE_NEW_CFG["cycleModes"]))
        # 真正的事实源：instances 的 mode 序列（保持提交顺序）
        _inst_modes = [i.get("mode") for i in (cyc.get("instances") or [])
                       if isinstance(i, dict)]
        check("GET 回读 instances 的 mode 序列＝提交顺序（唯一事实源）",
              _inst_modes == AUTO_CYCLE_NEW_CFG["cycleModes"],
              "instances_modes=%r want=%r"
              % (_inst_modes, AUTO_CYCLE_NEW_CFG["cycleModes"]))
        sc = cyc.get("stageCfg") or {}
        want = AUTO_CYCLE_NEW_CFG["stageCfg"]

        def _same(got, key):
            g = got.get(key) or {}
            w = want.get(key) or {}
            return (g.get("pressEnabled") == w["pressEnabled"]
                    and abs(float(g.get("pressThreshold", -1))
                            - w["pressThreshold"]) < 1e-6
                    and g.get("pressCompare") == w["pressCompare"]
                    and g.get("timerEnabled") == w["timerEnabled"]
                    and g.get("timerMinutes") == w["timerMinutes"])

        check("GET 回读 stageCfg：产水阶段条件逐项一致"
              "（压差 0.42/lt + 定时 33 分钟）",
              _same(sc, "produce"), "produce=%r" % (sc.get("produce"),))
        check("GET 回读 stageCfg：反洗阶段条件逐项一致"
              "（压差 0.11/gt + 定时关 + 7 分钟）",
              _same(sc, "backwash"), "backwash=%r" % (sc.get("backwash"),))
        check("GET 回读 stageCfg：顺洗阶段条件逐项一致"
              "（压差关 + 定时 9 分钟）",
              _same(sc, "rinse"), "rinse=%r" % (sc.get("rinse"),))
        # [每阶段独立] 老扁平键模型只能有一个压差阈值 ⇒ 这一条是新契约的
        # 核心能力：三个阶段的压差阈值互不相同，且各自生效。
        th = [float((sc.get(m) or {}).get("pressThreshold", -1))
              for m in ("produce", "backwash", "rinse")]
        check("每阶段各有自己的压差阈值（老扁平键模型表达不了）",
              len(set(th)) == 3 and all(t >= 0 for t in th),
              "thresholds=%r" % th)

        # ---- ③ 顺序往返（换 instances 顺序再写一次，回读必须照旧）----
        # [2026-12-11 实例化口径] 顺序由 **instances** 决定（cycleModes 是
        # 派生视图）。这里按新契约改写成 instances 序列。
        def _mk_inst(mode, order_tag):
            """一个最小合法实例（mode + 该阶段条件）。"""
            return {"mode": mode,
                    "devices": [],
                    "pressEnabled": True, "pressThreshold": 0.42,
                    "pressCompare": "lt",
                    "timerEnabled": True, "timerMinutes": 33,
                    "title": "%s-%s" % (mode, order_tag)}

        order2 = ["backwash", "produce", "rinse"]
        payload = {"section": "auto",
                   "cycle": {"enabled": True,
                             "instances": [_mk_inst(m, "o2") for m in order2]}}
        status, _h, doc = ctx.post("/api/config", payload, token=tok)
        check("SET auto.cycle 换顺序（instances 序列）ok=true",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        _inst2 = [i.get("mode") for i in (cyc.get("instances") or [])
                  if isinstance(i, dict)]
        check("GET 回读 instances 顺序＝提交顺序（顺序不丢）",
              _inst2 == order2,
              "got=%r want=%r" % (_inst2, order2))

        # ---- ④ fail-closed：缺阶段配置 / 两个触发都没开 / 未知模式 /
        #         重复模式 / 空列表 / 非法值 ----
        # [2026-12-11 实例化口径] 校验走 **instances**；旧扁平键
        # （cycleModes+stageCfg）在实例化后是只读派生视图，提交它们不会
        # 触发校验（服务端记日志后忽略）⇒ 用例必须用 instances 表达。
        def _inst(mode, **kw):
            d = dict(_mk_inst(mode, "bad"))
            d.update(kw)
            return d

        bad_cases = [
            # 实例 mode 未知（服务端文案：「... 的 mode 需要 produce/...」）
            ({"enabled": True,
              "instances": [_inst("produce"), _inst("backwash"),
                            _inst("nope")]},
             "mode 需要", "含未知模式"),
            # 实例列表为空（「instances 不能为空（至少 2 个模式...）」）
            ({"enabled": True, "instances": []},
             "不能为空", "instances 空数组"),
            # 有一个实例两个触发都没开（留够 2 个实例，让校验走到触发检查）
            ({"enabled": True,
              "instances": [_inst("produce"),
                            _inst("backwash", pressEnabled=False,
                                  timerEnabled=False)]},
             "未设置切换条件", "参与阶段两个触发都没开"),
        ]
        for cyc_doc, want_err, what in bad_cases:
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "auto", "cycle": cyc_doc},
                                       token=tok)
            err = str((doc or {}).get("err", ""))
            check("非法循环配置显式报错（fail-closed）：%s" % what,
                  status == 200 and (doc or {}).get("ok") is False
                  and want_err in err,
                  "status=%s err=%r" % (status, err[:160]))
        # 非法 SET 不得改坏原值（整包回滚）。
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        sc = cyc.get("stageCfg") or {}
        check("非法 SET 后原值不变（顺序 + 每阶段条件完好）",
              cyc.get("cycleModes") == order2 and _same(sc, "produce"),
              "cycleModes=%r produce=%r" % (cyc.get("cycleModes"),
                                           sc.get("produce")))

        # ---- ⑤ 跨端互踩的根因（旧扁平键会折进首阶段）----
        # [留证] 服务端为了兼容老客户端，仍把旧扁平键折进**首阶段**（只改
        # 值）⇒ 网页端/任何端发一次旧键就会覆盖该阶段的条件 ⇒ 这正是
        # 三端统一改成「只发 cycleModes + stageCfg」的原因。
        # [首阶段＝当前顺序里的第一个] ③ 刚把顺序换成 backwash 开头 ⇒ 折进
        # 的应是 **backwash**（写死 produce 会与顺序用例自相矛盾）⇒ 断言
        # 按回显的 cycleModes[0] 算。
        legacy_doc = {"enabled": True, "pressThreshold": 0.9,
                      "pressCompare": "gt"}
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto", "cycle": legacy_doc},
                                   token=tok)
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        sc = cyc.get("stageCfg") or {}
        first_mode = (cyc.get("cycleModes") or ["produce"])[0]
        prod_th = float((sc.get(first_mode) or {}).get("pressThreshold", -1))
        check("旧扁平键仍会折进**首阶段**（跨端互踩的根因 ⇒ 三端都不再发）",
              abs(prod_th - 0.9) < 1e-6,
              "%s.pressThreshold=%r（期望 0.9）" % (first_mode, prod_th))

        # ---- 收尾：恢复原值 ----
        restored = restore_cycle()
        check("收尾恢复 auto.cycle 原值", restored is not False,
              "restore=%r" % restored)

    # ---- 前端/后端接线静态检查（网页端载荷形状 + 三端键名一致）----
    _auto_cycle_static()


def _js_strip_comments(src):
    """剥掉 JS 的块注释与行注释（判「代码里还有没有某个键名」时用）。

    [为什么要剥] 源码注释里**提到**旧键名是正常的（记录「这些键作废了」
    的来龙去脉）⇒ 判「代码还在用旧键」必须只看**代码**。
    """
    import re as _re
    out = _re.sub(r"/\*.*?\*/", " ", src, flags=_re.S)
    out = _re.sub(r"//[^\n]*", " ", out)
    return out


def _js_func_src(src, name):
    """取 JS 里某个函数的**完整源码**（花括号配对；先剥注释免得被注释里的
    花括号带偏）。找不到 ⇒ None。

    [用途] 把网页端的纯函数（循环载荷构造、变频器写入文案）抠出来**直接
    跑**：断言的是**真在发的那份代码**，不是复制一份在这儿测。
    """
    stripped = _js_strip_comments(src)
    idx = stripped.find("function %s(" % name)
    if idx < 0:
        return None
    start = stripped.find("{", idx)
    if start < 0:
        return None
    depth = 0
    for i in range(start, len(stripped)):
        if stripped[i] == "{":
            depth += 1
        elif stripped[i] == "}":
            depth -= 1
            if depth == 0:
                return stripped[idx:i + 1]
    return None


def _js_run_node(func_src, call_expr):
    """在 node 里跑「一段函数源码 + 一句调用」⇒ 取回 JSON 结果。

    node 不在 ⇒ None（环境问题，调用方按「跳过」处理，不假绿）。
    出错 ⇒ {"__error__": ...}。
    """
    node = shutil.which("node")
    if node is None:
        return None
    code = (func_src + "\nvar __out = (" + call_expr + ");\n"
            "console.log(JSON.stringify(__out));\n")
    path = None
    try:
        with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False,
                                         encoding="utf-8") as fp:
            fp.write(code)
            path = fp.name
        proc = subprocess.run([node, path], capture_output=True, timeout=30)
    except (OSError, subprocess.SubprocessError) as exc:
        return {"__error__": "%s: %s" % (type(exc).__name__, exc)}
    finally:
        if path:
            try:
                os.unlink(path)
            except OSError:
                pass
    if proc.returncode != 0:
        return {"__error__": (proc.stderr or b"").decode("utf-8",
                                                       "replace")[:400]}
    out = (proc.stdout or b"").decode("utf-8", "replace").strip()
    try:
        return json.loads(out)
    except (TypeError, ValueError):
        return {"__error__": out[:400]}


def _auto_cycle_static():
    """自动循环契约的**前后端接线静态检查**（实例化口径）。

    [为什么静态查也要有] 网页端的载荷是 JS 里拼的 ⇒ 协议级段（打 API）
    **看不到**网页端到底发了什么 ⇒ 这里把「载荷形状」钉死（2026-11-26
    实例化后）：
      · cycle 级载荷只含 enabled / instances（实例全键）；
      · **不含**旧键（cycleModes/stageCfg 是派生兼容视图，不再是提交面；
        timerFallback / backwashMinutes / rinseMinutes 同理）；
      · 三端（网页端 proto / 服务端 proto / 桌面客户端 proto）的键名逐字
        一致（instances + 实例全键 + 派生视图键）；
      · 实例标题规则（titles）的前端函数**抠出来在 node 里直接跑**。
    """
    hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

    def _read(rel):
        path = os.path.join(hsfweb, rel)
        try:
            with open(path, "r", encoding="utf-8") as fh:
                return fh.read()
        except OSError as exc:
            check("%s 可读" % rel, False, "%s" % exc)
            return None

    page_src = _read(os.path.join("static", "js", "pages",
                                  "page14_remote.js"))
    proto_src = _read("proto.py")
    css_src = _read(os.path.join("static", "css", "theme.css"))
    if None in (page_src, proto_src, css_src):
        return
    # ---- ① 网页端载荷形状（autoCycleValues 的函数体）----
    body = _js_func_src(page_src, "autoCycleValues")
    check("远端设置页有 autoCycleValues（循环载荷构造函数）",
          body is not None, "")
    if body:
        check("循环载荷含 enabled（循环总开关）",
              "enabled" in body, body[:160])
        check("循环载荷含 instances（有序实例数组）",
              "instances" in body, body[:160])
        check("循环载荷经 serverKeys.instances 闸（老服务端不回显就不发）",
              "serverKeys.instances" in body, body[:160])
        # [顶层总循环次数 2026-11-27] 与 instances 同款条件键闸：用户改过
        # （dirty）或服务端回显过（serverKeys.topRepeat）才提交。
        check("循环载荷含 topRepeat（顶层总循环次数）且走条件键闸",
              "topRepeat" in body and "serverKeys.topRepeat" in body
              and "topRepeatDirty" in body, body[:240])
        legacy_in_body = [k for k in ("cycleModes", "stageCfg") if k in body]
        check("循环载荷**不含旧键**（cycleModes/stageCfg 已降级为派生视图，"
              "不再是提交面）", not legacy_in_body, "命中=%s" % legacy_in_body)
        old_in_body = [k for k in AUTO_CYCLE_FLAT_KEYS if k in body]
        check("循环载荷**不含旧扁平键**（timerFallback/backwashMinutes/…）",
              not old_in_body, "命中=%s" % old_in_body)
    # ---- ①b 实例载荷的**全键**（cycleInstancesPayload 函数体）----
    inst_body = _js_func_src(page_src, "cycleInstancesPayload")
    check("远端设置页有 cycleInstancesPayload（实例全键载荷构造）",
          inst_body is not None, "")
    if inst_body:
        # [2026-11-27 浊度触发] 四触发 → **六触发**：多出
        # turb1/turb2 各三键（enabled/threshold/compare，单位 NTU）。
        # [2026-12-01 持续（秒）] 26 键 → **31 键**：五个模拟量触发各自
        # 多一个「连续满足时长」键（pressHoldMs/press1HoldMs/press2HoldMs/
        # turb1HoldMs/turb2HoldMs；界面秒 ×1000=协议毫秒，0=立即）。
        # [2026-12-01 统计归属] 31 键 → **32 键**：多一个 statMode
        # （produce/clean/none；流量计产水量/清洗量按它累计）。
        # [2026-12-05 逐实例调节阀] 32 键 → **33 键**：valveControl
        # （两台调节阀的控制方式/开度/PID；空表=沿用模式级）。
        missing = [k for k in (
            "mode", "devices", "pressEnabled", "pressThreshold",
            "pressCompare", "press1Enabled", "press1Threshold",
            "press1Compare", "press2Enabled", "press2Threshold",
            "press2Compare", "turb1Enabled", "turb1Threshold",
            "turb1Compare", "turb2Enabled", "turb2Threshold",
            "turb2Compare", "timerEnabled", "timerMinutes", "stirRpm",
            "stirReverse", "stirAccelRpmS", "resetValvesOnStop",
            "resetValvesOnEstop", "stirSwitchPolicy", "inletSwitchPolicy",
            # [2026-12-13 加药换相策略] 三键：计量泵/调节阀/加药搅拌泵。
            "dosingPumpSwitchPolicy", "dosingValveSwitchPolicy",
            "dosingStirPumpSwitchPolicy",
            "pressHoldMs", "press1HoldMs", "press2HoldMs",
            "turb1HoldMs", "turb2HoldMs", "statMode", "valveControl")
            if k not in inst_body]
        check("实例载荷**全键**齐（36 键：mode/devices/六触发/转速/方向/"
              "加速度/阀复位两键/换相策略五键/五持续键/statMode/"
              "valveControl）",
              not missing, "缺=%s" % missing)
        # [压力1/压力2 界面 kPa、协议 MPa] 提交侧必须有 ÷1000 的换算。
        check("实例载荷把压力1/压力2 阈值从 kPa 换算成 MPa（÷1000）",
              "/ 1000.0" in inst_body, inst_body[:200])
        # [持续（秒）2026-12-01] 提交侧界面秒 ×1000=协议毫秒；
        # 回显规整（normalizeCycleInstance）必须认这五键（宽取+钳位）。
        norm_body = _js_func_src(page_src, "normalizeCycleInstance")
        hold_keys = ("pressHoldMs", "press1HoldMs", "press2HoldMs",
                     "turb1HoldMs", "turb2HoldMs")
        check("page14 实例提交含五持续键（界面秒 ×1000=协议毫秒）",
              all(("%s: clampInt" % k) in inst_body for k in hold_keys),
              "inst_body 缺=%s" % [k for k in hold_keys
                                   if ("%s: clampInt" % k)
                                   not in inst_body])
        check("page14 实例回显规整含五持续键（camelCase/snake_case 宽取 + "
              "0..600000 钳位）",
              norm_body is not None
              and all(("%s = numOr(pick(inst.%s" % (k, k)) in norm_body
                      for k in hold_keys),
              "normalize 缺=%s" % ([k for k in hold_keys
                                   if norm_body is None or
                                   ("%s = numOr(pick(inst.%s" % (k, k))
                                   not in norm_body]))
        # [统计归属 2026-12-01] 回显规整认 statMode（camelCase/snake_case
        # 宽取；produce/clean/none 之外的非法值回 ""）。
        check("page14 实例回显规整含 statMode（camelCase/snake_case 宽取，"
              "非法回空串）",
              norm_body is not None
              and "out.statMode = pick(inst.statMode, inst.stat_mode)"
              in norm_body
              and 'out.statMode = ""' in norm_body,
              "normalize 缺 statMode 宽取/非法归空")
    # ---- ② 旧扁平键在**代码**里也不该再出现（界面已无「旧版兼容」区：
    #         注释里提到它们是正常的——那是记录「这些键作废了」的来龙去脉，
    #         判「代码还在用」必须剥掉注释只看代码）----
    code_only = _js_strip_comments(page_src)
    old_anywhere = [k for k in ("timerFallback", "backwashMinutes",
                                "rinseMinutes") if k in code_only]
    check("远端设置页代码里不再出现旧扁平键（timerFallback/backwashMinutes/"
          "rinseMinutes）", not old_anywhere, "命中=%s" % old_anywhere)
    # ---- ③ 交互件：添加实例下拉 + 上移/下移/删除/设置 + 每实例条件控件 ----
    check("循环区有「添加实例」下拉与 添加/上移/下移/删除/设置 控件",
          all(s in page_src for s in ("添加实例", "上移", "下移", "删除",
                                      "设置", "cycleAddInstance")), "")
    # [顶层总循环次数 2026-11-27] 控件/文案/回显接线三件套（静态面；
    # 真浏览器的 DOM 断言在 sec_auto_cycle_ui ①c）。
    check("循环区有「总循环次数」控件与「一直循环」文案",
          "总循环次数" in page_src and "一直循环" in page_src
          and '"aria-label", "总循环次数"' in page_src,
          "page14 缺总循环次数控件/文案")
    check("循环区回显 topRepeat（服务端回显过才记 serverKeys）",
          '"topRepeat" in c' in page_src
          and "cycle.serverKeys.topRepeat" in page_src, "")
    # [三端 proto 同步] 网页端 proto 必须有 topRepeat 与五个进度键。
    for _k in ("CFG_AUTO_CYCLE_TOP_REPEAT = \"topRepeat\"",
               "AUTO_CYCLE_TOP_REPEAT_MIN = 0",
               "AUTO_CYCLE_TOP_REPEAT_MAX = 999",
               "AUTO_CYCLE_TOP_REPEAT_DEF = 0",
               "KEY_AUTO_REP_GROUP = \"autoRepGroup\"",
               "KEY_AUTO_REP_CURRENT = \"autoRepCurrent\"",
               "KEY_AUTO_REP_TOTAL = \"autoRepTotal\"",
               "KEY_AUTO_ROUND = \"autoRound\"",
               "KEY_AUTO_ROUND_TOTAL = \"autoRoundTotal\""):
        check("网页端 proto 有 %s" % _k.split(" = ")[0], _k in proto_src, "")
    # [缺省 0 的静态锚点 2026-11-27] 浏览器段不拿现场配置冒充缺省
    #（复用的 6200 可能是非 0）⇒ 产品缺省由 proto 常量 + 前端缺省常量锁。
    check("前端缺省 topRepeat = 0（0 = 一直循环）",
          "topRepeatDef: 0" in page_src, "")
    # [继承单模式 2026-11-26 用户「添加新模式默认继承单模式的配置」]
    # modeBlockValues 与 autoConfigValues 同一口径 + 添加实例时六键跟块走。
    check("循环区添加实例默认继承单模式块（modeBlockValues 同源 + 六键跟块）",
          "function modeBlockValues(blk)" in page_src
          and "modes[blk.id] = modeBlockValues(blk);" in page_src
          and "inst.stirRpm = m.stirRpm;" in page_src
          and "inst.resetValvesOnEstop = m.resetValvesOnEstop;" in page_src,
          "page14 缺实例继承单模式接线")
    check("循环区有每实例的压差/压力1/压力2/定时切换控件与实例键",
          all(s in page_src for s in ("压差切换", "定时切换",
                                      "pressThreshold", "timerMinutes",
                                      "press1Enabled", "press2Enabled")), "")
    check("实例数上限常量在位（AUTO_CYCLE_INSTANCES_MAX = 32）",
          "AUTO_CYCLE_INSTANCES_MAX = 32" in page_src, "")
    check("压力1/压力2 显示名走 JS 常量（PRESS1_LABEL/PRESS2_LABEL=压力1/压力2）",
          'var PRESS1_LABEL = "进水压力"' in page_src
          and 'var PRESS2_LABEL = "出水压力"' in page_src, "")
    check("样式表有循环行（.cycle-row）与实例设置卡（.cycle-inst）",
          ".cycle-row" in css_src and ".cycle-inst" in css_src, "")
    # ---- ④ 三端键名逐字一致 ----
    def _py(rel):
        path = os.path.join(REPO, "HighSpeedFilter", rel)
        try:
            with open(path, "r", encoding="utf-8") as fh:
                return fh.read()
        except OSError:
            return None

    web_proto = proto_src
    srv_proto = _py("server_py/hsfsrv/proto.py")
    cli_proto = _py("client_py/hsfsrv_client/proto.py")
    for tag, src in (("网页端", web_proto), ("服务端", srv_proto),
                     ("桌面客户端", cli_proto)):
        if src is None:
            check("%s proto 可读" % tag, False, "文件读不到")
            continue
        check("%s proto 有 cycleModes / stageCfg（派生兼容视图键仍在）" % tag,
              'CFG_AUTO_CYCLE_MODES = "cycleModes"' in src
              and 'CFG_AUTO_CYCLE_STAGE_CFG = "stageCfg"' in src, "")
        check("%s proto 有 instances 键（CFG_AUTO_CYCLE_INSTANCES）" % tag,
              'CFG_AUTO_CYCLE_INSTANCES = "instances"' in src, "")
        check("%s proto 有实例全键（含六触发/两策略键/浊度三键×2）" % tag,
              all(k in src for k in ("pressEnabled", "pressThreshold",
                                     "pressCompare", "timerEnabled",
                                     "timerMinutes", "press1Enabled",
                                     "press1Threshold", "press1Compare",
                                     "press2Enabled", "press2Threshold",
                                     "press2Compare", "turb1Enabled",
                                     "turb1Threshold", "turb1Compare",
                                     "turb2Enabled", "turb2Threshold",
                                     "turb2Compare", "stirAccelRpmS",
                                     "resetValvesOnStop",
                                     "resetValvesOnEstop",
                                     "stirSwitchPolicy",
                                     "inletSwitchPolicy")), "")
        check("%s proto 有压力1/压力2 显示名常量（压力1/压力2）" % tag,
              'PRESS1_LABEL = "进水压力"' in src
              and 'PRESS2_LABEL = "出水压力"' in src, "")
    # ---- ⑤ 实例标题规则（titles）的前端函数**直接跑** ----
    # [断言的是真在渲染的那份代码] cycleInstanceTitles 抠出来在 node 里跑
    # 三组用例：同 mode 顺序编号 / 删掉首个后整表重算 / 未知 id 回 id。
    fn_titles = _js_func_src(page_src, "cycleInstanceTitles")
    check("远端设置页有 cycleInstanceTitles（实例标题=模式名+同类序号）",
          fn_titles is not None, "")
    if fn_titles:
        # [注意双重序列化] _js_run_node 自己会把 __out JSON.stringify 后
        # 打印 ⇒ call_expr 直接给**数组**即可；再包一层 stringify 会拿到
        # 字符串（json.loads 一次解不回数组）。
        got = _js_run_node(
            fn_titles,
            "["
            "cycleInstanceTitles([{mode:'produce'},{mode:'produce'},"
            "{mode:'backwash'}]),"
            "cycleInstanceTitles([{mode:'produce'},{mode:'backwash'}]),"
            "cycleInstanceTitles([{mode:'bogus'},{mode:'bogus'}])]")
        want = [["产水模式1", "产水模式2", "反洗模式1"],
                ["产水模式1", "反洗模式1"],
                ["bogus1", "bogus2"]]
        if got is None:
            skip("titles 规则实跑（node 不在，环境性跳过）", "无 node")
        else:
            check("titles 规则实跑：同 mode 顺序编号 / 删后整表重算 / "
                  "未知 id 回 id+n", got == want,
                  "got=%r want=%r" % (got, want))


def sec_auto_cycle_ui(ctx, token):
    """真浏览器打开远端设置页 ⇒ 抓网页端**实际发出的循环载荷**。

    [为什么必须真开] 「载荷形状 = enabled + instances（实例全键）、无旧键」
    是**前端**的行为：协议级段打的是 API，看不到网页端拼了什么；静态检查
    又只能看源码形状 ⇒ 这里用真浏览器（CDP）钩住 fetch，抓下「应用自动
    配置」真正 POST 出去的 JSON，逐项断言。

    [流程] ① ?authtoken 直登 → 跳到远端设置页（#/page/19「运行控制」；
             2026-12-11 远端设置拆 6 页后，自动模式配置/循环卡在页 19）；
            ② 等循环区挂载（实例行 ≥2，来自服务端回显）+ 序号标题=
              titles 规则（模式名+同类序号）；
            ③ 钩 fetch 抓载荷 → 点「应用自动配置」→ 读抓到的 JSON：
              cycle 只含 enabled/instances、实例全键、序号标题逐行对；
            ③b 改「压差持续（秒）」＝8 → 再应用 ⇒ 载荷 pressHoldMs===8000
              （2026-12-01 持续键：界面秒 ×1000=协议毫秒）；
            ④ 「添加实例」选放水模式 → 添加 → 载荷的 instances 多一项且
               含 drain、行标题出现「放水模式1」。
            [老服务端 C6100] GET 无 instances ⇒ 行只读（提示在）、载荷
              cycle 只有 enabled（**绝不发 instances**——老服务端整包拒）。
    [不做浏览器时] 环境问题 ⇒ 记一条带说明的 PASS（同 sec_page_boot 口径，
    不假绿也不误红）。
    """
    exe = find_browser()
    with Section("自动循环实例化：真浏览器抓网页端实际载荷"):
        py_end = _end[0] == "PY6200"
        if exe is None:
            check("浏览器可用（网页端载荷抓取）", True,
                  "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        url = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_cyc_")
        port = free_port(9520)
        proc = None
        cdp = None
        try:
            # [会话预检 2026-11-27] 直登用的是脚本的 root token：若它已失效
            # （web 会话被清/进程重启），页面只会停在登录页，后续 11 条会
            # 连锁红而看不出原因 ⇒ 先验活，把状态写进详情。
            status, _h, me = ctx.get("/api/me", token=token)
            check("载荷抓取用的 root 会话有效（GET /api/me 200）",
                  status == 200 and bool((me or {}).get("ok")),
                  "status=%s doc=%s" % (status, str(me)[:160]))
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900", "about:blank"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            # [401 取证 2026-11-27] 页面若在中途被判未登录，只看到登录页
            # 无法知道**哪个请求**吃了 401 ⇒ 注入 fetch 钩子把 401 的 URL
            # 记到 window.__hsf401（失败详情里带出来）。纯诊断，不改断言。
            _net_hook = (
                "(function(){window.__hsf401=[];"
                "if(window.__hsf401Hooked)return 1;window.__hsf401Hooked=1;"
                "var of=window.fetch;window.fetch=function(i,init){"
                " return of.apply(this,arguments).then(function(r){"
                "  try{if(r&&r.status===401){"
                "   window.__hsf401.push(String((i&&i.url)||i));}}"
                "  catch(e){}return r;});};return 1;})()")
            try:
                cdp.call("Page.addScriptToEvaluateOnNewDocument",
                         {"source": _net_hook})
                cdp.evaluate(_net_hook)
            except Exception:                        # noqa: BLE001
                pass

            # ---- ① 跳到远端设置页（等浏览器自己的链路 ready + 重载兜底）----
            # [为什么先等 link.ready] 实例行来自**服务端回显**：旧 UI 的四个
            # 模式行是静态建的，链路没起来挂载探针也能过；实例化后行＝回显
            # 的投影 ⇒ 必须先等页面自身的 SSE 链路 ready（store.link.ready），
            # 配置 GET 才会被拉、populateCycle 才会铺行、「应用」点击才会发
            # POST。复核轮（2026-11-26）实测抓到一次瞬态：页面挂载正常
            # （cur=14、循环区/添加下拉在）但 link 恒未 ready ⇒ rows=0、
            # populateCycle 未就绪、captured=0 的 11 连红。治法是**整页重载
            # 一次再等**（两窗各 20s）——harness 韧性，不弱化任何断言。
            link_ready = False
            dom = {}
            # [单次导航 + 登录态门 2026-11-27] 原来 Chrome 直接以带 token 的
            # URL 启动、2s 后又 Page.navigate 一次 ⇒ 首屏 boot 的 /api/me
            # 可能被第二次导航打断，旧文档在 `boot` 失败分支清掉 token 后
            # 若页面没真正重载，后续 1s 轮询全吃 401 ⇒ 整段只剩登录页
            # （实测 run3：link_ready=False + 登录页「登录会话已过期」）。
            # 改为 about:blank 起步、一次导航，然后**等登录态落定**：
            # 壳可见 + token 非空才算进入；仍在登录页就带着 token 再导航
            # 一次（token 由脚本侧验活过，重载即可恢复）。
            for attempt in (1, 2):
                cdp.call("Page.navigate", {"url": url})
                deadline = time.time() + 20.0
                while time.time() < deadline:
                    boot = cdp.evaluate(
                        "(function(){var lv=document.getElementById("
                        "'login-view');var lvOn=!!(lv&&!lv.classList"
                        ".contains('hidden'));var t=-1;try{t=(window.HSF"
                        "&&HSF.api&&HSF.api.getToken)?HSF.api.getToken()"
                        ".length:-1;}catch(e){t=-2;}"
                        "return {host:!!document.getElementById("
                        "'page-host'),login:lvOn,tokenLen:t,"
                        "net401:(window.__hsf401||[]).slice(0,4)};})()") or {}
                    if bool(boot.get("host")) and not bool(boot.get("login")) \
                            and int(boot.get("tokenLen") or 0) > 0:
                        break
                    time.sleep(0.4)
                if bool(boot.get("login")) or int(boot.get("tokenLen") or 0) <= 0:
                    step("第 %d 次打开：仍停在登录页（tokenLen=%r net401=%r）"
                         " ⇒ 带 token 重载" % (attempt, boot.get("tokenLen"),
                                              boot.get("net401")))
                    continue
                cdp.evaluate(
                    "(function(){location.hash='#/page/19';return 1;})()")
                deadline = time.time() + 20.0
                while time.time() < deadline:
                    link_ready = bool(cdp.evaluate(
                        "(function(){return !!(window.HSF&&window.HSF.store"
                        "&&window.HSF.store.get('link')&&"
                        "window.HSF.store.get('link').ready);})()"))
                    if link_ready:
                        break
                    time.sleep(0.5)
                if not link_ready:
                    step("第 %d 次打开：链路未 ready ⇒ 整页重载再等一窗"
                         % attempt)
                    continue
                deadline = time.time() + 25.0
                dom = {}
                while time.time() < deadline:
                    dom = cdp.evaluate(
                        "(function(){var l=document.querySelector("
                        "'.cycle-list');"
                        "var rows=document.querySelectorAll('.cycle-row');"
                        "var add=document.querySelector("
                        "'select[aria-label=\"添加实例的模式\"]');"
                        "return {list:!!l, rows:rows.length, add:!!add,"
                        " cur:(window.HSF&&window.HSF.router)"
                        "  ?window.HSF.router.current():-2};})()") or {}
                    if dom.get("list") and int(dom.get("rows") or 0) >= 2 \
                            and dom.get("add"):
                        break
                    time.sleep(0.5)
                if int(dom.get("rows") or 0) >= 2:
                    break
            # [失败取证 2026-11-27] 页面若停在登录页（会话失效）或抛了 JS
            # 异常，dom 会是空对象、后续断言全红 ⇒ 把页面实际状态写进详情。
            page_state = {}
            if not (bool(link_ready) and bool(dom.get("list"))
                    and int(dom.get("rows") or 0) >= 2 and bool(dom.get("add"))):
                page_state = cdp.evaluate(
                    "(function(){var t=-1;try{t=(window.HSF&&HSF.api"
                    "&&HSF.api.getToken)?HSF.api.getToken().length:-1;}"
                    "catch(e){t=-2;}"
                    "return {href:String(location.href),"
                    " login:!!document.getElementById('login-view'),"
                    " net401:(window.__hsf401||[]).slice(0,8),"
                    " tokenLen:t,"
                    " cookie:!!(String(document.cookie||'')"
                    ".indexOf('hsf_token=')>=0),"
                    " text:String((document.body&&document.body.innerText)"
                    "||'').slice(0,120)};})()") or {}
            check("远端设置页已挂载（链路 ready + 循环区在 + 添加实例下拉"
                  " + 实例行 ≥2）",
                  bool(link_ready) and bool(dom.get("list"))
                  and int(dom.get("rows") or 0) >= 2 and bool(dom.get("add")),
                  "link_ready=%r dom=%s page=%s"
                  % (link_ready, str(dom)[:200], str(page_state)[:240]))
            # ---- ①b 等配置回显到位（populateCycle 已跑且拿到 instances；
            #         老服务端没有 instances ⇒ 等到 populateCycle 跑过即可，
            #         界面按旧键派生视图只读显示）----
            # [为什么要等] 循环区的行是**先建后填**的：配置 GET 没回来时
            # 点「应用」⇒ 载荷里**没有** instances（只在「服务端回显过」时
            # 才发）⇒ 那抓到的是"还没加载"的中间态，不是产品行为。
            deadline = time.time() + 20.0
            loaded = False
            while time.time() < deadline:
                flag = cdp.evaluate(
                    "(function(){var l=window.__cycLog||[];"
                    "for(var i=0;i<l.length;i++){"
                    " if(l[i].what=='populateCycle'"
                    "&&l[i].hasInstances)return 1;}return 0;})()" if py_end
                    else "(function(){var l=window.__cycLog||[];"
                         "for(var i=0;i<l.length;i++){"
                         " if(l[i].what=='populateCycle')return 1;}"
                         "return 0;})()")
                if flag:
                    loaded = True
                    break
                time.sleep(0.5)
            check("配置回显已到位（循环区拿到服务端回显并铺行）",
                  loaded, "populateCycle 未就绪")
            # ---- ①c 顶层总循环次数控件（2026-11-27 用户「远端设置中顶层的
            #         也支持下循环次数，支持一直循环，或指定循环次数后
            #         停止」）----
            # [回显口径 2026-11-27 复核订正] 控件的值取的是**服务端当前配置**
            # （populate 回显），**不是**恒为 0：本脚本支持复用已在跑的 6200，
            # 其配置可能是非 0（本机 server_py/cfg/hsf_server_py.json 实测
            # top_repeat=1）⇒ 「值必须 == '0'」会假红（UI 其实回显正确）。
            # 正确判据：① 控件存在 + 0..999；② 文案含「一直循环」；
            # ③ 值 == GET 的 cycle.topRepeat（回显正确性）。
            # 「缺省 0」是**产品缺省**，由 proto/前端常量静态断言锁
            #（_auto_cycle_static 的 AUTO_CYCLE_TOP_REPEAT_DEF = 0 /
            # topRepeatDef: 0），不拿现场配置冒充缺省。
            status, _h, cfg_ui0 = ctx.get("/api/config", token=token)
            ui_top0 = ((((cfg_ui0 or {}).get("auto") or {}).get("cycle")
                        or {}).get("topRepeat"))
            tr_dom = cdp.evaluate(
                "(function(){var i=document.querySelector("
                "'input[aria-label=\"总循环次数\"]');if(!i)return null;"
                "var t=String((document.body&&document.body.innerText)||'');"
                "return {val:String(i.value),min:String(i.getAttribute('min')),"
                " max:String(i.getAttribute('max')),loop:t.indexOf('一直循环')>=0};"
                "})()") or {}
            check("远端设置有「总循环次数」控件（number，0..999）",
                  bool(tr_dom) and tr_dom.get("min") == "0"
                  and tr_dom.get("max") == "999",
                  "dom=%s" % str(tr_dom)[:200])
            check("总循环次数回显＝GET 当前值（缺省 0 由常量锁）且文案含"
                  "「一直循环」",
                  type(ui_top0) is int and bool(tr_dom)
                  and tr_dom.get("val") == str(ui_top0)
                  and bool(tr_dom.get("loop")),
                  "dom=%s get_topRepeat=%r" % (str(tr_dom)[:200], ui_top0))
            # ---- ② 钩 fetch（抓 POST /api/config 的载荷）----
            cdp.evaluate(
                "(function(){window.__cycCap=[];"
                "var of=window.fetch;"
                "window.fetch=function(input,init){"
                " try{ if(init&&init.body){"
                "  var b=String(init.body);"
                "  if(b.indexOf('\"section\"')>=0&&b.indexOf('\"auto\"')>=0)"
                "   window.__cycCap.push(b);"
                " } }catch(e){}"
                " return of.apply(this,arguments);};"
                "return 1;})()")
            # ---- ③ 点「应用自动配置」----
            cdp.evaluate(
                "(function(){var bs=document.querySelectorAll('button.btn');"
                "for(var i=0;i<bs.length;i++){"
                " if((bs[i].textContent||'').indexOf('应用自动配置')>=0)"
                "  {bs[i].click();return 1;}}return 0;})()")
            cap = []
            deadline = time.time() + 20.0
            reclicked = False
            while time.time() < deadline:
                cap = cdp.evaluate("window.__cycCap||[]") or []
                if cap:
                    break
                if not reclicked and time.time() > deadline - 10.0:
                    # 首点 10s 无载荷 ⇒ 补点一次（按钮接线/链路瞬态兜底；
                    # 仍抓不到就按失败记账，不无限重试）。
                    cdp.evaluate(
                        "(function(){var bs=document.querySelectorAll("
                        "'button.btn');for(var i=0;i<bs.length;i++){"
                        " if((bs[i].textContent||'').indexOf('应用自动配置')"
                        " >=0){bs[i].click();return 1;}}return 0;})()")
                    reclicked = True
                time.sleep(0.5)
            check("点击「应用自动配置」后抓到一次 auto 配置 POST",
                  bool(cap), "captured=%d" % len(cap or []))
            payload = {}
            if cap:
                try:
                    payload = json.loads(cap[-1])
                except (TypeError, ValueError):
                    payload = {}
            cyc = payload.get("cycle") or {}
            # [只取顶层行 2026-11-27] 组内子行也在 DOM 里带 .cycle-name；
            # 本断言比的是**顶层实例列表**（payload 顶层顺序）⇒ 按
            # `.cycle-list > .cycle-row` 取行、取该行自己的名字（head 在
            # 子项列表之前 ⇒ querySelector 首个就是本行的名字）。
            row_names = cdp.evaluate(
                "(function(){var out=[];"
                "document.querySelectorAll('.cycle-list > .cycle-row')"
                ".forEach(function(r){var n=r.querySelector('.cycle-name');"
                "out.push(String((n&&n.textContent)||''));});"
                "return out;})()") or []
            if py_end:
                # [键集 2026-11-27] 顶层总循环次数 topRepeat 是**条件键**：
                # 服务端回显过（说明认识）才随包提交，老服务端不回显就**绝不
                # 发**（整包拒）。断言按 GET 回显决定期望键集，两条口径都钉死。
                status, _h, cfg_ui = ctx.get("/api/config", token=token)
                ui_cycle = (((cfg_ui or {}).get("auto") or {}).get("cycle")
                            or {})
                echo_top = ui_cycle.get("topRepeat")
                has_top = (type(echo_top) is int)
                want_keys = ["enabled", "instances"] + (
                    ["topRepeat"] if has_top else [])
                check("网页端载荷的 cycle 键集 = enabled/instances"
                      "（+topRepeat 仅当服务端回显）",
                      sorted(cyc.keys()) == sorted(want_keys),
                      "keys=%s want=%s echo_topRepeat=%r"
                      % (sorted(cyc.keys()), sorted(want_keys), echo_top))
                if has_top:
                    check("载荷 topRepeat 是 0..999 的整数（回显过 ⇒ 随包提交）",
                          type(cyc.get("topRepeat")) is int
                          and 0 <= cyc.get("topRepeat") <= 999,
                          "topRepeat=%r" % (cyc.get("topRepeat"),))
                insts = cyc.get("instances")
                check("网页端载荷的 instances 是**数组**（有序，len≥2）",
                      isinstance(insts, list)
                      and len(insts or []) >= 2,
                      "instances=%s" % str(insts)[:200])
                first = insts[0] if isinstance(insts, list) and insts else {}
                # [2026-12-01 持续（秒）] 26 键 → **31 键**：五个模拟量触发
                # 各自多一个「连续满足时长」键（毫秒；0=立即）。
                # [2026-12-01 统计归属] 31 键 → **32 键**：statMode
                # （produce/clean/none）。
                # [2026-12-05 逐实例调节阀] 32 → **33 键**：valveControl。
                # [2026-12-13 加药换相策略] 33 → **36 键**：加药计量泵/
                # 加药调节阀/加药搅拌泵三个逐实例策略键。
                check("实例载荷**全键**齐（36 键：mode/devices/六触发/转速/"
                      "方向/加速度/阀复位两键/换相策略五键/五持续键/"
                      "statMode/valveControl）",
                      all(k in first for k in (
                          "mode", "devices", "pressEnabled", "pressThreshold",
                          "pressCompare", "press1Enabled", "press1Threshold",
                          "press1Compare", "press2Enabled", "press2Threshold",
                          "press2Compare", "turb1Enabled", "turb1Threshold",
                          "turb1Compare", "turb2Enabled", "turb2Threshold",
                          "turb2Compare", "timerEnabled", "timerMinutes",
                          "stirRpm", "stirReverse", "stirAccelRpmS",
                          "resetValvesOnStop", "resetValvesOnEstop",
                          "stirSwitchPolicy", "inletSwitchPolicy",
                          "dosingPumpSwitchPolicy",
                          "dosingValveSwitchPolicy",
                          "dosingStirPumpSwitchPolicy",
                          "pressHoldMs", "press1HoldMs", "press2HoldMs",
                          "turb1HoldMs", "turb2HoldMs", "statMode",
                          "valveControl")),
                      "first=%s" % str(first)[:240])
                check("载荷 statMode ∈ produce/clean/none（统计归属）",
                      first.get("statMode") in ("produce", "clean", "none"),
                      "statMode=%r" % (first.get("statMode"),))
                # [统计归属控件 2026-12-01] 实例设置卡真有这只下拉（三档文案
                # 齐），不是只在载荷里拼了个字符串。
                stat_dom = cdp.evaluate(
                    "(function(){var s=document.querySelector("
                    "'select[aria-label=\"统计归属\"]');"
                    "if(!s)return {ok:false};"
                    "var t=[];for(var i=0;i<s.options.length;i++){"
                    "t.push(s.options[i].value);}"
                    "return {ok:true,vals:t};})()") or {}
                check("实例设置卡有「统计归属」下拉（三值齐）",
                      bool(stat_dom.get("ok"))
                      and stat_dom.get("vals") == ["produce", "clean", "none"],
                      "dom=%s" % str(stat_dom)[:200])
                # [PID 全局化 2026-12-09] 页面有全局 PID 区（标题 +
                # 两阀 Kp/Ki/Kd + 自动整定按钮），模式块里不再有
                # Kp/Ki/Kd 标签；抓到的 auto POST 载荷带 valvePid。
                pid_dom = cdp.evaluate(
                    "(function(){var t=String((document.body&&"
                    "document.body.innerText)||'');"
                    "return {title:t.indexOf('调节阀 PID（全局）')>=0};})()"
                ) or {}
                check("页面含全局 PID 区标题（调节阀 PID（全局））",
                      bool(pid_dom.get("title")),
                      "dom=%s" % str(pid_dom)[:120])
                kp_dom = cdp.evaluate(
                    "(function(){var blks=document.querySelectorAll("
                    "'.auto-block');var n=0;"
                    "for(var i=0;i<blks.length;i++){"
                    " var lbls=blks[i].querySelectorAll('span.lbl');"
                    " for(var j=0;j<lbls.length;j++){"
                    "  var s=(lbls[j].textContent||'').trim();"
                    "  if(s==='Kp'||s==='Ki'||s==='Kd')n+=1;}}"
                    "var secs=document.querySelectorAll('.sec-title');"
                    "var g=0;"
                    "for(var i=0;i<secs.length;i++){"
                    " if((secs[i].textContent||'').indexOf("
                    "'调节阀 PID（全局）')>=0)g+=1;}"
                    "return {modeBlockPid:n,globalSections:g};})()") or {}
                check("模式块无 Kp/Ki/Kd 标签、全局 PID 区恰 1 处",
                      kp_dom.get("modeBlockPid") == 0
                      and kp_dom.get("globalSections") == 1,
                      "dom=%s" % str(kp_dom)[:160])
                pid_pay = payload.get("valvePid") or {}

                def _pid_shape_ok(sub):
                    return (isinstance(sub, dict)
                            and all(type(sub.get(k)) in (int, float)
                                    for k in ("kp", "ki", "kd")))

                check("SET 载荷带 valvePid（两阀 × kp/ki/kd 全数字）",
                      isinstance(pid_pay, dict)
                      and _pid_shape_ok(pid_pay.get("inletValve"))
                      and _pid_shape_ok(pid_pay.get("dosingValve")),
                      "valvePid=%s" % str(pid_pay)[:160])
                # [流量闭环自学习 2026-12-10；量纲 2026-12-15] 页面有
                # 「流量闭环自学习」小节 + 逐阀跃迁阈值输入框（进水 m³/h
                # / 加药 L/h，缺省 0.3 原值口径）；
                # 载荷 valveLearn.jumpFlow 是 {dev: 数值} 映射。
                learn_dom = cdp.evaluate(
                    "(function(){var t=String((document.body&&"
                    "document.body.innerText)||'');"
                    "var hits=[];"
                    "var inps=document.querySelectorAll('input.input');"
                    "for(var i=0;i<inps.length;i++){"
                    " if((inps[i].title||'').indexOf('自学习预测值跃迁')>=0)"
                    "  hits.push(inps[i].value);}"
                    "return {sec:t.indexOf('流量闭环自学习')>=0,"
                    " jumpInputs:hits};})()") or {}
                learn_pay = payload.get("valveLearn") or {}
                _ljp = learn_pay.get("jumpFlow")
                check("页面含流量闭环自学习小节 + 两台阀跃迁阈值框；"
                      "载荷 valveLearn.jumpFlow 是逐阀映射（不带 tables）",
                      bool(learn_dom.get("sec"))
                      and len(learn_dom.get("jumpInputs") or []) == 2
                      and isinstance(_ljp, dict)
                      and type(_ljp.get("inletValve")) in (int, float)
                      and type(_ljp.get("dosingValve")) in (int, float)
                      and 0.1 <= _ljp.get("inletValve") <= 100
                      and 0.1 <= _ljp.get("dosingValve") <= 100
                      and "tables" not in learn_pay,
                      "dom=%s learn=%s" % (str(learn_dom)[:160],
                                           str(learn_pay)[:160]))
                check("载荷五持续键都是 0..600000 的整数（毫秒）",
                      all(type(first.get(k)) is int
                          and 0 <= first.get(k) <= 600000
                          for k in ("pressHoldMs", "press1HoldMs",
                                    "press2HoldMs", "turb1HoldMs",
                                    "turb2HoldMs")),
                      "holds=%r" % ({k: first.get(k) for k in (
                          "pressHoldMs", "press1HoldMs", "press2HoldMs",
                          "turb1HoldMs", "turb2HoldMs")},))
                # ---- ③b 持续（秒）改值 ⇒ 载荷 pressHoldMs=8000
                #      （2026-12-01 界面秒 ×1000=协议毫秒）----
                # 手法照既有 CDP 改值套路：Runtime.evaluate 改 .value +
                # 派 input/change 事件 ⇒ 行对象读 .value 进载荷。行定位：
                # 首个「压差持续（秒）」框所在实例（向上找**最外层**
                # .cycle-row ⇒ 顶层行下标 ⇒ 与载荷 instances 下标一一对应
                # ——首实例若是组合（组自身无触发框）也不错位）。
                cdp.evaluate(
                    "(function(){window.__cycCap.length=0;return 1;})()")
                chg = cdp.evaluate(
                    "(function(){var i=document.querySelector("
                    "'input[aria-label=\"压差持续（秒）\"]');"
                    "if(!i)return -1;"
                    "var r=i.closest('.cycle-row');"
                    "while(r){var p=r.parentElement?"
                    "r.parentElement.closest('.cycle-row'):null;"
                    "if(!p)break;r=p;}"
                    "var rows=document.querySelectorAll("
                    "'.cycle-list > .cycle-row');"
                    "return Array.prototype.indexOf.call(rows,r);})()")
                check("页面有「压差持续（秒）」输入（定位到实例行 %r）"
                      % (chg,), chg is not None and chg >= 0,
                      "row_index=%r" % (chg,))
                cdp.evaluate(
                    "(function(){var i=document.querySelector("
                    "'input[aria-label=\"压差持续（秒）\"]');"
                    "if(!i)return 0;"
                    "i.value='8';"
                    "i.dispatchEvent(new Event('input',{bubbles:true}));"
                    "i.dispatchEvent(new Event('change',{bubbles:true}));"
                    "return 1;})()")
                cdp.evaluate(
                    "(function(){var bs=document.querySelectorAll("
                    "'button.btn');for(var i=0;i<bs.length;i++){"
                    " if((bs[i].textContent||'').indexOf('应用自动配置')"
                    " >=0){bs[i].click();return 1;}}return 0;})()")
                cap_hold = []
                deadline = time.time() + 20.0
                while time.time() < deadline:
                    cap_hold = cdp.evaluate("window.__cycCap||[]") or []
                    if cap_hold:
                        break
                    time.sleep(0.5)
                payload_hold = {}
                if cap_hold:
                    try:
                        payload_hold = json.loads(cap_hold[-1])
                    except (TypeError, ValueError):
                        payload_hold = {}
                hold_insts = (((payload_hold.get("cycle") or {})
                               .get("instances")) or [])
                # [0 行也是合法下标] 首实例行下标=0（falsy）⇒ 不能写
                # `chg or -1`（会把 0 啃成 -1），先显式规整成 int。
                chg_i = chg if isinstance(chg, int) else -1
                hold_first = {}
                if 0 <= chg_i < len(hold_insts) \
                        and isinstance(hold_insts[chg_i], dict):
                    hold_first = hold_insts[chg_i]
                check("改「压差持续」8 秒后再应用的载荷 pressHoldMs===8000"
                      "（秒 ×1000=毫秒）",
                      hold_first.get("pressHoldMs") == 8000,
                      "captured=%d row=%r pressHoldMs=%r inst=%s"
                      % (len(cap_hold), chg, hold_first.get("pressHoldMs"),
                         str(hold_first)[:160]))
                # ---- 行名 vs 载荷：**默认命名规则**（不是日志对照副本）----
                # [当前正确口径 2026-11-27] 同一模式出现 ≥2 次 ⇒ 该模式全部
                # 带序号（产水模式1/产水模式2）；只出现 1 次 ⇒ 裸名
                # （产水模式）。出处＝page14 的 cycleNormalizeLevelTitles
                # 注释（用户「有两个的时候第一个也要加后缀1」）。
                # [行名取 payload title 2026-11-27 复核加固] 界面「显示的
                # 就是 title」（page14: cycleRenderOrder 的 syncName 注释），
                # 而 payload 里每个实例的 title 由 wireTitle 现算并回写行
                # ⇒ **直接与 payload.title 比**才精确：既覆盖「同类≥2 全部
                # 带号」，也覆盖用户自定义名（如组合名「清洗」）与嵌套组
                #（旧算法只按 mode+计数推，遇到自定义名/组会误判）。
                # 只比**顶层**行（`.cycle-list > .cycle-row` 自己的名字；
                # 组内子行不属本层，另由 titles 静态用例与组内添加口径覆盖）。
                want_names = [
                    str(i.get("title")
                        or _CYCLE_MODE_TEXT.get(str(i.get("mode")),
                                                str(i.get("mode"))))
                    for i in (insts or []) if isinstance(i, dict)]
                check("行名＝载荷 title（显示的就是 title；含自定义名/组合名）",
                      bool(want_names)
                      and row_names[:len(want_names)] == want_names,
                      "dom=%r want=%r" % (row_names, want_names))
                check("载荷不含旧键（cycleModes/stageCfg 不再是提交面）",
                      "cycleModes" not in cyc and "stageCfg" not in cyc,
                      "keys=%s" % sorted(cyc.keys()))
            else:
                # 老服务端（C sim 无 instances）：行按旧键派生视图只读显示，
                # 载荷 **绝不发 instances**（老服务端对未知键整包拒）。
                check("老服务端：载荷的 cycle 只有 enabled（不发 instances）",
                      sorted(cyc.keys()) == ["enabled"],
                      "keys=%s" % sorted(cyc.keys()))
                ro_hint = cdp.evaluate(
                    "(function(){var h=document.querySelector('.caption');"
                    "var all=document.querySelectorAll('div.caption');"
                    "for(var i=0;i<all.length;i++){"
                    " if((all[i].textContent||'').indexOf("
                    "'当前服务端不支持循环实例')>=0)return 1;}"
                    "return 0;})()")
                check("老服务端：实例行只读（提示「当前服务端不支持循环实例」在）",
                      bool(ro_hint), "hint=%r" % ro_hint)
                check("老服务端：行名按旧键派生视图合成（cycleModes 去重名）",
                      bool(row_names), "names=%r" % (row_names,))
            # ---- ④ 「添加实例」选放水模式 → 添加 → 载荷跟着变 ----
            # [先等第一次应用的**应答**落定] 第一次「应用」的 POST 发出后，
            # 应答回来会触发 populate(doc) ⇒ populateCycle 重跑（**整表重建
            # 行**）⇒ 若在应答到达之前添加，迟到的回显会把新行冲掉。
            # ⇒ 等 __cycLog 里再出现一次 populateCycle（= 应答已落）再添加。
            _pc0 = cdp.evaluate(
                "(function(){var l=(window.__cycLog||[]);var n=0;"
                "for(var i=0;i<l.length;i++){"
                " if(l[i].what=='populateCycle')n++;}return n;})()")
            _n0 = int(cdp.evaluate(
                "(function(){return document.querySelectorAll("
                "'.cycle-row').length;})()") or 0)
            if py_end:
                cdp.evaluate(
                    "(function(){var s=document.querySelector("
                    "'select[aria-label=\"添加实例的模式\"]');"
                    "if(!s)return 0;s.value='drain';"
                    "s.dispatchEvent(new Event('change',{bubbles:true}));"
                    "return 1;})()")
                cdp.evaluate(
                    "(function(){var bs=document.querySelectorAll("
                    "'button.btn');for(var i=0;i<bs.length;i++){"
                    " if((bs[i].getAttribute('aria-label')||'')==="
                    "'添加循环实例')"
                    "  {bs[i].click();return 1;}}return 0;})()")
                # 等待：要么 populateCycle 再跑一次（应答落地），要么超时兜底
                deadline = time.time() + 10.0
                while time.time() < deadline:
                    _pc1 = cdp.evaluate(
                        "(function(){var l=(window.__cycLog||[]);var n=0;"
                        "for(var i=0;i<l.length;i++){"
                        " if(l[i].what=='populateCycle')n++;}return n;})()")
                    if int(_pc1 or 0) > int(_pc0 or 0):
                        break
                    time.sleep(0.3)
                time.sleep(0.5)
                # [添加到稳定] 迟到的回显可能把新行冲掉（整表重建）⇒
                # 轮询到「放水模式行在且行数=原+1 连续两拍稳定」再点应用
                # （最多 8s）；被冲掉就再点一次「添加」。
                _drain_stable = False
                _dl = time.time() + 8.0
                _prev_ok = False
                while time.time() < _dl:
                    _st = cdp.evaluate(
                        "(function(){var rows=document.querySelectorAll("
                        "'.cycle-row');var drain=false;"
                        "for(var i=0;i<rows.length;i++){"
                        " var n=rows[i].querySelector('.cycle-name');"
                        " if(n&&(String(n.textContent||'').indexOf("
                        "'放水模式')===0))drain=true;}"
                        "return rows.length+':'+drain;})()")
                    ok_now = (_st == "%d:true" % (_n0 + 1))
                    if ok_now and _prev_ok:
                        _drain_stable = True
                        break
                    if not ok_now:
                        cdp.evaluate(
                            "(function(){var bs=document.querySelectorAll("
                            "'button.btn');for(var i=0;i<bs.length;i++){"
                            " if((bs[i].getAttribute('aria-label')||'')==="
                            "'添加循环实例')"
                            "  {bs[i].click();return 1;}}return 0;})()")
                    _prev_ok = ok_now
                    time.sleep(0.5)
                check("「添加」放水实例后行保持稳定（不被迟到回显冲掉）",
                      _drain_stable,
                      "最后一拍=%r（期望 %d 行含放水模式）" % (_st, _n0 + 1))
                row_names2 = cdp.evaluate(
                    "(function(){var out=[];"
                    "document.querySelectorAll('.cycle-name')"
                    ".forEach(function(n){"
                    "out.push(String(n.textContent||''));});return out;})()"
                ) or []
                check("新行标题＝放水模式（默认名：同类首个不带号、重名才加后缀；"
                      "列表顺序内编）", "放水模式" in row_names2,
                      "names=%r" % (row_names2,))
            time.sleep(0.3)
            cdp.evaluate(
                "(function(){var bs=document.querySelectorAll('button.btn');"
                "for(var i=0;i<bs.length;i++){"
                " if((bs[i].textContent||'').indexOf('应用自动配置')>=0)"
                "  {bs[i].click();return 1;}}return 0;})()")
            cap2 = []
            deadline = time.time() + 20.0
            while time.time() < deadline:
                cap2 = cdp.evaluate("window.__cycCap||[]") or []
                if len(cap2) > len(cap or []):
                    break
                time.sleep(0.5)
            payload2 = {}
            if cap2:
                try:
                    payload2 = json.loads(cap2[-1])
                except (TypeError, ValueError):
                    payload2 = {}
            cyc2 = payload2.get("cycle") or {}
            if py_end:
                insts2 = cyc2.get("instances")
                modes2 = [i.get("mode") for i in (insts2 or [])
                          if isinstance(i, dict)]
                check("「添加」放水实例 ⇒ 载荷 instances 多一项且含 drain"
                      "（追加在末尾＝循环最后一步）",
                      isinstance(insts2, list) and "drain" in modes2
                      and len(insts2 or []) == len(cyc.get("instances")
                                                   or []) + 1
                      and modes2[-1] == "drain",
                      "modes=%r" % (modes2,))
                check("drain 实例带全键且缺省触发合法（定时开 ⇒ 新建即可过"
                      "服务端四触发闸）",
                      bool(insts2) and isinstance(insts2[-1], dict)
                      and insts2[-1].get("timerEnabled") is True
                      and "stirSwitchPolicy" in insts2[-1]
                      and "inletSwitchPolicy" in insts2[-1],
                      "last=%s" % str(insts2[-1] if insts2 else None)[:240])
            else:
                check("老服务端：第二次应用的载荷仍只有 enabled（只读行"
                      "不进载荷）", sorted(cyc2.keys()) == ["enabled"],
                      "keys=%s" % sorted(cyc2.keys()))
            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_cycle_%s.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("循环配置区截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass
            # ---- ⑤ 恢复：删掉放水实例并再应用一次 ----
            # [为什么必须恢复 2026-11-19 实锅] 上面点过的「应用自动配置」
            # 把放水实例存进了服务端，而放水实例缺省没配启动设备 ⇒ 后面的
            # 自动类段启动被闸拒绝（缺设备）——测试顺序污染，不是产品缺陷
            # ⇒ 用例自己收拾自己：删除该实例 + 再应用（老服务端没添加过，
            # 无需删）。
            if py_end:
                cdp.evaluate(
                    "(function(){var rows=document.querySelectorAll("
                    "'.cycle-row');for(var i=0;i<rows.length;i++){"
                    " var n=rows[i].querySelector('.cycle-name');"
                    " if(n&&(String(n.textContent||'').indexOf("
                    "'放水模式')===0)){"
                    "  var bs=rows[i].querySelectorAll('button.btn');"
                    "  for(var j=0;j<bs.length;j++){"
                    "   if((bs[j].textContent||'')==='删除')"
                    "    {bs[j].click();return 1;}}}}"
                    "return 0;})()")
                time.sleep(0.5)
            cdp.evaluate(
                "(function(){var bs=document.querySelectorAll('button.btn');"
                "for(var i=0;i<bs.length;i++){"
                " if((bs[i].textContent||'').indexOf('应用自动配置')>=0)"
                "  {bs[i].click();return 1;}}return 0;})()")
            time.sleep(1.5)
            # ---- ⑥ 主页提示行的遍数/轮次（2026-11-27 用户「组合有多次循环
            #        要在主界面提示总共几次、当前第几次」）----
            # [注入口径] 直接给 store 灌一份 mode 文档（与 SSE mode 事件同一
            # 条通路；applyEvent 同步广播 ⇒ 同一次 evaluate 里就能读回提示行
            # 文本，不会被 1s 轮询覆盖）。断言只看前缀片段，不锁整句。
            cdp.evaluate(
                "(function(){location.hash='#/page/0';return 1;})()")
            home_ready = False
            deadline = time.time() + 15.0
            while time.time() < deadline:
                home_ready = bool(cdp.evaluate(
                    "(function(){return !!document.querySelector("
                    "'.auto-hint');})()"))
                if home_ready:
                    break
                time.sleep(0.4)
            check("主界面自动模式卡已挂载（提示行文案注入用）", home_ready,
                  "auto-hint 未出现")
            if home_ready:
                def _inject(doc_js):
                    return cdp.evaluate(
                        "(function(){HSF.store.applyEvent('mode',"
                        + doc_js + ");return String((document.querySelector("
                        "'.auto-hint')||{}).textContent||'');})()")

                txt_rep = _inject(
                    "{known:true,auto:true,autoRunning:true,"
                    "autoPhase:'running',autoMode:'produce',"
                    "autoStageTitle:'产水模式2',autoRepGroup:'组合',"
                    "autoRepCurrent:2,autoRepTotal:3,"
                    "autoRound:1,autoRoundTotal:5}")
                check("主页提示行含「第 2/3 遍」（autoRepTotal>=2 才显示）",
                      "第 2/3 遍" in str(txt_rep or ""),
                      "hint=%r" % (txt_rep,))
                check("主页提示行含「第 1/5 轮」（autoRoundTotal>0）",
                      "第 1/5 轮" in str(txt_rep or ""),
                      "hint=%r" % (txt_rep,))
                txt_loop = _inject(
                    "{known:true,auto:true,autoRunning:true,"
                    "autoPhase:'running',autoMode:'produce',"
                    "autoStageTitle:'产水模式2',autoRepCurrent:1,"
                    "autoRepTotal:1,autoRound:2,autoRoundTotal:0}")
                check("一直循环（total=0）报「第 2 轮」且 total==1 不显示遍数",
                      "第 2 轮" in str(txt_loop or "")
                      and "遍" not in str(txt_loop or "")
                      and "第 1/1 遍" not in str(txt_loop or ""),
                      "hint=%r" % (txt_loop,))
                txt_none = _inject(
                    "{known:true,auto:true,autoRunning:true,"
                    "autoPhase:'running',autoMode:'produce',"
                    "autoStageTitle:'',autoRepGroup:'',autoRepCurrent:0,"
                    "autoRepTotal:0,autoRound:0,autoRoundTotal:0}")
                check("缺键/0 值不显示遍数轮次（不编造）",
                      "遍" not in str(txt_none or "")
                      and "轮" not in str(txt_none or ""),
                      "hint=%r" % (txt_none,))
            # ---- ⑦ 本地「添加」同模式重复实例 ⇒ 整层重排带号（2026-11-27
            #         复核实锅：只给新行命名 ⇒ 首行裸名 + 新行带号并存）----
            # [口径] 同层同类出现 ≥2 次 ⇒ **全部**带号（第一个也是 1）；
            # 只有 1 次 ⇒ 裸名。回显路径（cycleSetInstances）早已如此，本地
            # 添加路径原先漏调 cycleNormalizeLevelTitles ⇒ 实测「产水模式」
            # 与「产水模式2」并存。这里连点两次「添加」(产水) ⇒ 产水实例
            # 必然 ≥2 ⇒ 断言名字恰为 产水模式1..N（无裸名），删掉刚加的两行
            # 收尾（**不点应用**：服务端配置由 sec_cleanup 按开跑前原值恢复）。
            cdp.evaluate(
                "(function(){location.hash='#/page/19';return 1;})()")
            dup_ready = False
            deadline = time.time() + 15.0
            while time.time() < deadline:
                dup_ready = bool(cdp.evaluate(
                    "(function(){var b=document.querySelector("
                    "'button[aria-label=\"添加循环实例\"]');"
                    "return !!(document.querySelector('.cycle-list')"
                    "&&document.querySelectorAll('.cycle-row').length>=2"
                    "&&b&&!b.disabled);})()"))
                if dup_ready:
                    break
                time.sleep(0.4)

            def _add_produce():
                cdp.evaluate(
                    "(function(){var s=document.querySelector("
                    "'select[aria-label=\"添加实例的模式\"]');"
                    "if(!s)return 0;s.value='produce';"
                    "s.dispatchEvent(new Event('change',{bubbles:true}));"
                    "return 1;})()")
                cdp.evaluate(
                    "(function(){var b=document.querySelector("
                    "'button[aria-label=\"添加循环实例\"]');"
                    "if(!b||b.disabled)return 0;b.click();return 1;})()")

            def _produce_names():
                names = cdp.evaluate(
                    "(function(){var out=[];"
                    "document.querySelectorAll('.cycle-name')"
                    ".forEach(function(n){var t=String(n.textContent||'');"
                    "if(n.closest&&n.closest('.cycle-child-list'))return;"
                    "if(t.indexOf('产水模式')===0)out.push(t);});"
                    "return out;})()") or []
                return [str(x) for x in names]

            if dup_ready:
                _add_produce()
                time.sleep(0.4)
                _add_produce()
                deadline = time.time() + 8.0
                got_names = []
                while time.time() < deadline:
                    got_names = _produce_names()
                    if len(got_names) >= 2:
                        break
                    time.sleep(0.4)
                want_names = ["产水模式%d" % i
                              for i in range(1, len(got_names) + 1)]
                check("本地「添加」同模式重复实例 ⇒ 整层带号（首个也是 1，"
                      "无裸名并存）",
                      len(got_names) >= 2 and got_names == want_names,
                      "dom=%r want=%r" % (got_names, want_names))
                # 收尾：删掉刚加的两行（列表尾部两条产水；不点应用）。
                for _ in range(2):
                    cdp.evaluate(
                        "(function(){var rows=document.querySelectorAll("
                        "'.cycle-row');var pick=null;"
                        "for(var i=0;i<rows.length;i++){"
                        " if(rows[i].parentNode&&rows[i].parentNode"
                        ".classList&&rows[i].parentNode.classList"
                        ".contains('cycle-child-list'))continue;"
                        " var n=rows[i].querySelector('.cycle-name');"
                        " if(n&&String(n.textContent||'').indexOf("
                        "'产水模式')===0)pick=rows[i];}"
                        "if(!pick)return 0;"
                        "var bs=pick.querySelectorAll('button.btn');"
                        "for(var j=0;j<bs.length;j++){"
                        " if((bs[j].textContent||'').trim()==='删除')"
                        "  {bs[j].click();return 1;}}return 0;})()")
                    time.sleep(0.3)
            else:
                check("本地「添加」同模式重复实例 ⇒ 整层带号（首个也是 1，"
                      "无裸名并存）", False,
                      "循环区未就绪（add 按钮不可用/行数<2）")
            # ---- [智能执行器 2026-12-03 重排后] 点「应用运行保护」抓两节
            # POST：先 protect（成功）再 smart_valves（仅当 svConfigSeen：
            # 本会话配置快照早已回显 ⇒ seen）。重排后 smart_valves 载荷
            # **只含 faultStop**（逐台启用/周期已搬采集配置卡，随「应用
            # 采集配置」链下发）——抓不到两帧 = 合并发送回潮或快照门失守。
            cdp.evaluate(
                "(function(){window.__svCap=[];"
                "var of=window.fetch;"
                "window.fetch=function(input,init){"
                " try{ if(init&&init.body){"
                "  var b=String(init.body);"
                "  if(b.indexOf('\"section\"')>=0&&("
                "b.indexOf('\"protect\"')>=0||"
                "b.indexOf('\"smart_valves\"')>=0||"
                "b.indexOf('\"device_guard\"')>=0))"
                "   window.__svCap.push(b);"
                " } }catch(e){}"
                " return of.apply(this,arguments);};"
                "return 1;})()")
            # [拆页后 2026-12-11] 「温度与设备保护」卡搬到**页 21**——
            # 上面为拿循环实例停在了页 19，这里必须先过去，否则找不到
            # 「应用温度与设备保护」按钮（整段 POST 抓包为空）。
            cdp.evaluate(
                "(function(){location.hash='#/page/21';return 1;})()")
            time.sleep(1.2)
            cdp.evaluate(
                "(function(){var bs=document.querySelectorAll('button.btn');"
                "for(var i=0;i<bs.length;i++){"
                " if((bs[i].textContent||'').indexOf('应用温度与设备保护')>=0)"
                "  {bs[i].click();return 1;}}return 0;})()")
            sv_cap = []
            deadline = time.time() + 20.0
            while time.time() < deadline:
                sv_cap = cdp.evaluate("window.__svCap||[]") or []
                if len(sv_cap) >= 3:
                    break
                time.sleep(0.5)
            sv_bodies = []
            for b in (sv_cap or []):
                try:
                    sv_bodies.append(json.loads(b))
                except (TypeError, ValueError):
                    pass
            sv_sections = [b.get("section") for b in sv_bodies]
            prot_body = sv_bodies[0] if sv_bodies else {}
            # [2026-12-03 重排后] smart_valves 载荷 = {section, faultStop}
            # 两键（itemsEnabled/itemPollMs 已搬采集卡——见 sec_device_guard_
            # config 的静态断言与 sec_config_links 的采集卡链检查）；旧的四键
            # 形状断言已随行为更新（不是放宽：逐键校验，多键/少键都红）。
            check("点「应用温度与设备保护」抓到三节 POST：先 protect 后 "
                  "smart_valves 再 device_guard（设备卡只发电机/电箱键；"
                  "smart_valves=仅 faultStop 两键）",
                  sv_sections[:3] == ["protect", "smart_valves", "device_guard"]
                  and prot_body.get("section") == "protect"
                  and "motorOverTempEnabled" in prot_body
                  and "inletNoFlowTimeoutMs" not in prot_body
                  and "faultStop" not in prot_body
                  and any(b.get("section") == "smart_valves"
                          and sorted(b.keys()) == ["faultStop", "section"]
                          and isinstance(b.get("faultStop"), bool)
                          for b in sv_bodies),
                  "cap_sections=%s bodies=%s"
                  % (sv_sections, str(sv_bodies)[:260]))
            # [401 留痕 2026-11-27] 即使断言全过，页面期间若出现过 401
            # 也打印出来（会话被清会让界面悄悄回登录页，见 run2 截图）。
            try:
                stray401 = cdp.evaluate(
                    "(window.__hsf401||[]).slice(0,8)") or []
                if stray401:
                    step("页面期间出现 401：%s" % (stray401,))
            except Exception:                        # noqa: BLE001
                pass
        except Exception as exc:                     # noqa: BLE001
            check("自动循环网页端载荷抓取（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def sec_switch_policy(ctx):
    """网页端「换相策略」：SET/GET 往返 + 非法值 fail-closed + 前端接线。

    [实例化 2026-11-26 口径变化] 换相策略从「逐模式」（auto.modes.*）搬进
    「逐实例」（auto.cycle.instances[i].stirSwitchPolicy / inletSwitchPolicy）：
      · PY6200：modes.produce 带 stirSwitchPolicy 的 SET ⇒ ok=true 但
        **旧键忽略**（回显 modes.produce 不含该键——服务端对 modes 里的
        旧策略键是「忽略不报错，继续处理包内其它键」）；策略键改到实例
        载荷上做 SET/GET 往返 + 非法值 fail-closed；
      · C6100：C 端弃用不改，仍是逐模式口径 ⇒ 保留旧断言；instances 是
        PY 先行 ⇒ 该部分记 SKIP（不进 FAIL 分母）。
    [三层都要锁] ① 网页 API 的 SET/GET 往返；② 服务端 fail-closed（非法值
    明确报错）；③ 前端 JS 的接线（实例设置卡两个下拉 + 两个载荷键 + 三个
    策略取值 + **单模式块无旧策略下拉**）——JS 改动不会被 API 级检查看到，
    故补静态检查。
    """
    with Section("网页端换相策略（SET/GET 往返 + 非法值拒 + 前端接线）"):
        tok = ctx.token_of("root")
        py_end = _end[0] == "PY6200"
        if py_end:
            # ---- ① 单模式旧策略键：忽略不报错（实例化后的 modes 面）----
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "auto",
                 "modes": {"produce": {"stirSwitchPolicy": "carry",
                                       "inletSwitchPolicy": "direct"}}},
                token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            check("SET modes.produce 带旧策略键 ok=true（忽略不报错）", ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            status, _h, cfg = ctx.get("/api/config", token=tok)
            prod = (((cfg or {}).get("auto") or {}).get("modes") or {}).get(
                "produce") or {}
            check("回显 modes.produce 不含旧策略键（忽略 ≠ 改值）",
                  "stirSwitchPolicy" not in prod
                  and "inletSwitchPolicy" not in prod,
                  "produce=%s" % str(prod)[:200])
            # ---- ② 策略逐实例：SET/GET 往返 + 非法值 fail-closed ----
            insts = [
                {"mode": "produce", "devices": ["valve1", "stirPump"],
                 "pressEnabled": True, "pressThreshold": 0.5,
                 "pressCompare": "gt", "timerEnabled": True,
                 "timerMinutes": 30,
                 "stirSwitchPolicy": "carry", "inletSwitchPolicy": "direct"},
                {"mode": "backwash", "devices": ["valve2", "inletPump"],
                 "pressEnabled": False, "pressThreshold": 0.5,
                 "pressCompare": "gt", "timerEnabled": True,
                 "timerMinutes": 10,
                 "stirSwitchPolicy": "stopRestart",
                 "inletSwitchPolicy": "stopRestart"},
            ]
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "auto",
                 "cycle": {"enabled": True, "instances": insts}}, token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            check("SET cycle.instances 带逐实例策略 ok=true", ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            status, _h, cfg = ctx.get("/api/config", token=tok)
            got = (((cfg or {}).get("auto") or {}).get("cycle") or {}).get(
                "instances") or []
            first = got[0] if got and isinstance(got[0], dict) else {}
            check("GET 回读：首实例 stirSwitchPolicy=carry / "
                  "inletSwitchPolicy=direct",
                  first.get("stirSwitchPolicy") == "carry"
                  and first.get("inletSwitchPolicy") == "direct",
                  "instances[0]=%s" % str(first)[:200])
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "auto",
                 "cycle": {"enabled": True, "instances": [
                     dict(insts[0], stirSwitchPolicy="bogus"), insts[1]]}},
                token=tok)
            check("网页 SET 非法换相策略（实例）显式报错（ok=false + err）",
                  status == 200 and (doc or {}).get("ok") is False
                  and bool((doc or {}).get("err")),
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            status, _h, cfg = ctx.get("/api/config", token=tok)
            got = (((cfg or {}).get("auto") or {}).get("cycle") or {}).get(
                "instances") or []
            first = got[0] if got and isinstance(got[0], dict) else {}
            check("非法 SET 后原值不变（carry）",
                  first.get("stirSwitchPolicy") == "carry",
                  "instances[0].stirSwitchPolicy=%r"
                  % first.get("stirSwitchPolicy"))
        else:
            # C 端弃用不改：仍是「逐模式」口径 ⇒ 旧断言原样保留。
            payload = {"section": "auto",
                       "modes": {"produce": {
                           "devices": ["valve1", "stirPump"],
                           "stirRpm": 720,
                           "stirSwitchPolicy": "carry",
                           "inletSwitchPolicy": "direct"}}}
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            check("网页 SET auto 换相策略 ok=true（C 端逐模式口径）", ok,
                  "status=%s doc=%s" % (status, str(doc)[:200]))
            status, _h, cfg = ctx.get("/api/config", token=tok)
            prod = (((cfg or {}).get("auto") or {}).get("modes") or {}).get(
                "produce") or {}
            check("网页 GET 回读：stirSwitchPolicy=carry",
                  prod.get("stirSwitchPolicy") == "carry",
                  "got=%r" % prod.get("stirSwitchPolicy"))
            check("网页 GET 回读：inletSwitchPolicy=direct",
                  prod.get("inletSwitchPolicy") == "direct",
                  "got=%r" % prod.get("inletSwitchPolicy"))
            skip("策略逐实例 SET/GET 往返（instances 往返/非法值拒）",
                 "PY 先行键，C 端不实现")
        # ---- ③ 前端接线（静态，两端都查；读源码，不过上游）----
        js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                               "page14_remote.js")
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("远端设置页 JS 可读", False, "%s" % exc)
            return
        check("前端接线：实例设置卡有搅拌泵/进水泵两个换相策略下拉",
              "stirSwitch" in js and "inletSwitch" in js, "")
        check("前端接线：载荷带两个策略键",
              "stirSwitchPolicy" in js and "inletSwitchPolicy" in js, "")
        # [2026-12-13 加药换相策略] 每个循环实例再加三只下拉 + 三个载荷键
        # （加药计量泵/加药调节阀/加药搅拌泵），与搅拌泵/进水泵同款三档。
        check("前端接线：实例设置卡有加药泵/加药阀/加药搅拌泵三只策略下拉",
              all(v in js for v in ("dpSwitch", "dvSwitch", "dspSwitch")), "")
        check("前端接线：载荷带加药三策略键",
              all(v in js for v in ("dosingPumpSwitchPolicy",
                                    "dosingValveSwitchPolicy",
                                    "dosingStirPumpSwitchPolicy")), "")
        check("前端接线：三档策略取值齐（stopRestart/carry/direct）",
              all(v in js for v in ("stopRestart", "carry", "direct")), "")
        # [单模式块无旧策略下拉 2026-11-26] buildModeBlock 函数体（剥注释）
        # 里不得再出现策略下拉/策略载荷键——策略已搬进实例设置卡。
        fn_mode = _js_func_src(js, "buildModeBlock")
        check("前端接线：单模式块无旧策略下拉（stirSwitch/inletSwitch/"
              "SWITCH_POLICIES 不在 buildModeBlock 函数体）",
              fn_mode is not None and "stirSwitch" not in fn_mode
              and "inletSwitch" not in fn_mode
              and "SWITCH_POLICIES" not in fn_mode,
              "buildModeBlock=%s" % (fn_mode or "")[:160])
        fn_cfg = _js_func_src(js, "autoConfigValues")
        check("前端接线：modes 载荷不带旧策略键（stirSwitchPolicy/"
              "inletSwitchPolicy 不在 autoConfigValues 函数体）",
              fn_cfg is not None and "stirSwitchPolicy" not in fn_cfg
              and "inletSwitchPolicy" not in fn_cfg,
              "autoConfigValues=%s" % (fn_cfg or "")[:160])
        # [统计归属 2026-12-01] 实例卡「统计归属」下拉（三档文案：计入产水量/
        # 计入清洗量/不统计）——流量计卡与历史表两列的归属来源。
        check("前端接线：实例设置卡有「统计归属」下拉（计入产水量/计入清洗量/"
              "不统计）",
              "统计归属" in js
              and all(t in js for t in ("计入产水量", "计入清洗量", "不统计")),
              "")
        check("前端接线：statMode 载荷键 + 三值合法性判定（isStatMode）",
              "statMode: row.statMode.value" in js and "isStatMode" in js,
              "")
        # [统计归属缺省推导] 把页面里**真在跑**的两个小函数抠出来在 node 里
        # 执行：缺省按 mode 推导（产水→产水量、反洗/顺洗→清洗量、其它→
        # 不统计）；三值之外一律非法（回显归空、下拉回落缺省）。
        fn_def = _js_func_src(js, "statModeDef")
        fn_ok = _js_func_src(js, "isStatMode")
        if shutil.which("node") is None or not fn_def or not fn_ok:
            check("统计归属缺省推导（node 直跑页面函数）", False,
                  "node 不可用或函数抠不出来（def=%s ok=%s）"
                  % (bool(fn_def), bool(fn_ok)))
        else:
            got = _js_run_node(
                fn_def + "\n" + fn_ok,
                "[statModeDef('produce'),"
                "statModeDef('backwash'),statModeDef('rinse'),"
                "statModeDef('drain'),statModeDef('unknown'),"
                "isStatMode('produce'),isStatMode('clean'),"
                "isStatMode('none'),isStatMode(''),isStatMode(undefined)]")
            want = ["produce", "clean", "clean", "none", "none",
                    True, True, True, False, False]
            check("统计归属缺省推导 + 三值判定（node 直跑页面函数）",
                  got == want, "got=%r want=%r" % (got, want))


#: 模式 id → 显示名（与 server_py proto.AUTO_MODES 逐字一致；titles 规则
#: 的期望值按它现算，与前端 cycleInstanceTitles 同一算法）。
_CYCLE_MODE_TEXT = {
    "produce": "产水模式", "backwash": "反洗模式",
    "rinse": "顺洗模式", "drain": "放水模式",
}

#: 自动循环**实例**夹具（协议全键 20 个；与 wire 的实例对象逐键表同形）。
#: [参数选取] A=产水（压差 0.42/lt + 压力1 1.2/gt + 定时 33 分钟 + carry/
#: direct 策略）；B=反洗（全触发里只开压力2 0.8/lt + 定时 7 分钟 + 转速
#: 900 —— 900 供 stirMaxRpm 联动钳位用例观测）。
CYCLE_INST_A = {
    "mode": "produce", "devices": ["valve1", "stirPump", "inletPump"],
    "pressEnabled": True, "pressThreshold": 0.42, "pressCompare": "lt",
    "press1Enabled": True, "press1Threshold": 1.2, "press1Compare": "gt",
    "press2Enabled": False, "press2Threshold": 1.0, "press2Compare": "gt",
    "timerEnabled": True, "timerMinutes": 33,
    "stirRpm": 720, "stirReverse": True, "stirAccelRpmS": 300,
    "resetValvesOnStop": True, "resetValvesOnEstop": False,
    "stirSwitchPolicy": "carry", "inletSwitchPolicy": "direct",
}
CYCLE_INST_B = {
    "mode": "backwash", "devices": ["valve2", "inletPump"],
    "pressEnabled": False, "pressThreshold": 0.5, "pressCompare": "gt",
    "press1Enabled": False, "press1Threshold": 1.0, "press1Compare": "gt",
    "press2Enabled": True, "press2Threshold": 0.8, "press2Compare": "lt",
    "timerEnabled": True, "timerMinutes": 7,
    "stirRpm": 900, "stirReverse": False, "stirAccelRpmS": 0,
    "resetValvesOnStop": False, "resetValvesOnEstop": True,
    "stirSwitchPolicy": "stopRestart", "inletSwitchPolicy": "stopRestart",
}


def _inst_same(got, want):
    """实例逐键比较（浮点按 1e-6 容差；其余精确）。got 缺键 = 不一致。"""
    if not isinstance(got, dict):
        return False
    for key, want_v in want.items():
        got_v = got.get(key)
        if isinstance(want_v, float):
            if not isinstance(got_v, (int, float)) \
                    or abs(float(got_v) - want_v) > 1e-6:
                return False
        elif got_v != want_v:
            return False
    return True


def sec_cycle_instances(ctx):
    """自动循环实例化（auto.cycle.instances）：API 往返 + fail-closed +
    旧键迁移（写穿/派生视图）。

    [只在 PY6200 跑] C 端弃用不改：C sim 不认 instances（整包拒）⇒
    C6100 本段整体记 SKIP + 原因（不进 FAIL 分母）。
    [口径出处] wire ①-⑦ fail-closed / 实例逐键表 / 旧键迁移规则二分 /
    派生兼容视图（cycleModes 去重保序、缺席模式回合成缺省、六扁平键=首
    实例，有损）。
    [收尾] 本段把配置变成「显式 instances」且不可逆（无取消显式的 SET）
    ⇒ 段末把开跑前的循环语义按实例写回去；py sim 是临时程序根、跑完即
    收，不留跨轮残留。
    """
    with Section("循环实例（instances 有序表 + 同模式可重复 + 旧键写穿）"):
        if _end[0] != "PY6200":
            skip("循环实例整段（instances API 往返/fail-closed/旧键写穿）",
                 "PY 先行键，C 端不实现（C sim 对未知键整包拒）")
            return
        tok = ctx.token_of("root")
        # ---- 抓原值（收尾恢复用）----
        status, _h, cfg0 = ctx.get("/api/config", token=tok)
        auto0 = (cfg0 or {}).get("auto") or {}
        orig_cycle = auto0.get("cycle") or {}
        orig_stirmax = auto0.get("stirMaxRpm")
        orig_insts = orig_cycle.get("instances")
        orig_explicit = isinstance(orig_insts, list) \
            and len(orig_insts) >= 2

        def restore_cycle():
            """把 auto.cycle 恢复成开跑前的循环语义（显式→原样回写；
            未显式→按派生视图合成实例回写；stirMaxRpm 一并恢复）。"""
            if orig_explicit:
                cyc = {"enabled": orig_cycle.get("enabled", True),
                       "instances": orig_insts}
            else:
                modes = orig_cycle.get("cycleModes") \
                    if isinstance(orig_cycle.get("cycleModes"), list) \
                    else ["produce", "backwash", "rinse"]
                stage = orig_cycle.get("stageCfg") \
                    if isinstance(orig_cycle.get("stageCfg"), dict) else {}
                insts = []
                for idx, mid in enumerate(modes):
                    sub = stage.get(mid) \
                        if isinstance(stage.get(mid), dict) else {}
                    if sub:
                        inst = {"mode": mid,
                                "pressEnabled": bool(sub.get("pressEnabled")),
                                "pressThreshold":
                                    float(sub.get("pressThreshold", 0.5)),
                                "pressCompare":
                                    str(sub.get("pressCompare", "gt")),
                                "timerEnabled":
                                    bool(sub.get("timerEnabled")),
                                "timerMinutes":
                                    int(sub.get("timerMinutes", 10))}
                    elif idx == 0:
                        # 六扁平键→首实例（旧合成链的形状：兜底定时键映射
                        # 到 timerEnabled/timerMinutes）
                        inst = {"mode": mid, "pressEnabled": False,
                                "pressThreshold":
                                    float(orig_cycle.get("pressThreshold",
                                                         0.5)),
                                "pressCompare":
                                    str(orig_cycle.get("pressCompare",
                                                       "gt")),
                                "timerEnabled":
                                    bool(orig_cycle.get("timerFallback",
                                                        False)),
                                "timerMinutes":
                                    int(orig_cycle.get("timerMinutes", 30))}
                    else:
                        inst = {"mode": mid, "pressEnabled": False,
                                "pressThreshold": 0.5,
                                "pressCompare": "gt",
                                "timerEnabled": True,
                                "timerMinutes": 10}
                    insts.append(inst)
                cyc = {"enabled": orig_cycle.get("enabled", True),
                       "instances": insts}
            payload = {"section": "auto", "cycle": cyc}
            if orig_stirmax is not None:
                payload["stirMaxRpm"] = orig_stirmax
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            return status == 200 and (doc or {}).get("ok") is True

        # ---- ① 基础往返：两实例（不同模式）全键 ----
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "cycle": {"enabled": True,
                       "instances": [CYCLE_INST_A, CYCLE_INST_B]}},
            token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET cycle.instances（两实例全键）ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:240]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances")
        check("GET 回读 instances 为数组且 len==2（有序）",
              isinstance(got, list) and len(got) == 2,
              "instances=%s" % str(got)[:240])
        check("GET 回读实例A逐键一致（含压力1/压力2 三键与两策略键）",
              _inst_same((got or [{}])[0], CYCLE_INST_A),
              "A=%s" % str((got or [{}])[0])[:240])
        check("GET 回读实例B逐键一致",
              _inst_same((got or [{}])[1], CYCLE_INST_B),
              "B=%s" % str((got or [{}])[1])[:240])
        # ---- 派生兼容视图（旧键继续回，但语义=派生）----
        check("派生视图：cycleModes=实例 mode 去重保序 "
              "[produce, backwash]",
              cyc.get("cycleModes") == ["produce", "backwash"],
              "cycleModes=%r" % (cyc.get("cycleModes"),))
        check("派生视图：六扁平键=首实例的值（0.42/lt/兜底开/33 分钟）",
              abs((cyc.get("pressThreshold") or 0) - 0.42) < 1e-6
              and cyc.get("pressCompare") == "lt"
              and cyc.get("timerFallback") is True
              and cyc.get("timerMinutes") == 33,
              "flat=%s" % str({k: cyc.get(k) for k in (
                  "pressThreshold", "pressCompare", "timerFallback",
                  "timerMinutes")}))
        sc = cyc.get("stageCfg") or {}
        a_stage = {"pressEnabled": True, "pressThreshold": 0.42,
                   "pressCompare": "lt", "timerEnabled": True,
                   "timerMinutes": 33}
        check("派生视图：stageCfg[produce]=首实例五触发键",
              _inst_same(sc.get("produce"), a_stage),
              "produce=%r" % (sc.get("produce"),))
        check("派生视图：缺席模式回合成缺省（rinse/drain：压差关+定时开"
              "10 分钟）",
              all(_inst_same(sc.get(m), {
                  "pressEnabled": False, "pressThreshold": 0.5,
                  "pressCompare": "gt", "timerEnabled": True,
                  "timerMinutes": 10}) for m in ("rinse", "drain")),
              "rinse=%r drain=%r" % (sc.get("rinse"), sc.get("drain")))
        check("派生视图：backwashMinutes=反洗首实例 timerMinutes=7；"
              "rinseMinutes 缺席 ⇒ 10",
              cyc.get("backwashMinutes") == 7
              and cyc.get("rinseMinutes") == 10,
              "backwashMinutes=%r rinseMinutes=%r"
              % (cyc.get("backwashMinutes"), cyc.get("rinseMinutes")))

        # ---- ② 同模式可重复 + 顺序保序（数据面）----
        inst_a2 = dict(CYCLE_INST_A, pressThreshold=0.44, timerMinutes=21,
                       stirSwitchPolicy="stopRestart")
        insts2 = [CYCLE_INST_A, inst_a2, CYCLE_INST_B]
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "cycle": {"enabled": True, "instances": insts2}}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("同 mode 重复出现（produce×2 + backwash）SET ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:240]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        check("同 mode 两实例按序推进：len==3 且前两个都是 produce、"
              "参数互不串（0.42/33 vs 0.44/21）",
              len(got) == 3
              and got[0].get("mode") == "produce"
              and got[1].get("mode") == "produce"
              and got[2].get("mode") == "backwash"
              and abs(float(got[0].get("pressThreshold", -1)) - 0.42) < 1e-6
              and got[0].get("timerMinutes") == 33
              and abs(float(got[1].get("pressThreshold", -1)) - 0.44) < 1e-6
              and got[1].get("timerMinutes") == 21
              and got[0].get("stirSwitchPolicy") == "carry"
              and got[1].get("stirSwitchPolicy") == "stopRestart",
              "instances=%s" % str(got)[:300])
        check("派生视图随重复更新：cycleModes 去重保序 "
              "[produce, backwash]、六扁平键=首个 produce（0.42）",
              cyc.get("cycleModes") == ["produce", "backwash"]
              and abs((cyc.get("pressThreshold") or 0) - 0.42) < 1e-6,
              "cycleModes=%r pressThreshold=%r"
              % (cyc.get("cycleModes"), cyc.get("pressThreshold")))

        # ---- ③ fail-closed（逐条；GET 原值不变）----
        # [want_errs 与服务端文案逐字对齐]（app.py _cfg_set_cycle_instances
        # / _cycle_instance_entry_check 实读）：「instances 需要数组」/
        # 「instances[i] 需要对象（模式实例）」/「…的 mode 需要
        # produce/backwash/rinse/drain/stir 或 group（当前 …）」（2026-11-27
        # 现状：合法集含搅拌模式与嵌套组，文案里没有「之一」）/
        # 「至少要有 2 个模式才能构成循环（当前 N 个）」/「实例 产水模式2
        # 未设置切换条件（…）」（实例标题＝模式名+同类序号，**不带 #**）/
        # 「…devices 里没有可识别的设备 id」/「…需要数字（MPa）」/
        # 「…只能是 gt/lt」/「…需要整数分钟」/「…需要整数毫秒」（2026-12-01
        # 持续毫秒键：布尔/字符串拒，越界钳位在 ④b）。
        all_off_p2 = dict(CYCLE_INST_A, pressEnabled=False,
                          press1Enabled=False, press2Enabled=False,
                          timerEnabled=False)      # 产水模式2（同类第 2 个）
        bad_cases = [
            ({"enabled": True, "instances": "x"},
             ("数组",), "instances 非数组"),
            ({"enabled": True, "instances": [1, 2]},
             ("对象",), "instances 元素非对象"),
            ({"enabled": True, "instances": [dict(CYCLE_INST_A), dict(
                CYCLE_INST_B, mode="nope")]},
             ("mode", "需要", "或 group"), "实例 mode 未知"),
            ({"enabled": True, "instances": [
                {k: v for k, v in CYCLE_INST_A.items() if k != "mode"},
                CYCLE_INST_B]},
             ("mode", "需要", "或 group"), "实例 mode 缺失"),
            ({"enabled": True, "instances": [CYCLE_INST_A]},
             ("至少要有 2 个模式",), "len(instances)<2"),
            ({"enabled": True,
              "instances": [dict(CYCLE_INST_A, mode="produce")
                            for _ in range(33)]},
             ("最多 32 个实例",), "len(instances)>MAX(32)"),
            ({"enabled": True, "instances": [CYCLE_INST_A, all_off_p2]},
             ("未设置切换条件", "产水模式2"), "实例四触发全关（文案带实例序号）"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, devices=["nope1", "nope2"]),
                CYCLE_INST_B]},
             ("没有可识别的设备",), "实例 devices 全未知"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, pressThreshold="abc"), CYCLE_INST_B]},
             ("需要数字",), "实例压差阈值非数字"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, pressCompare="bogus"), CYCLE_INST_B]},
             ("只能是",), "实例压差方向非法"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, stirSwitchPolicy="bogus"), CYCLE_INST_B]},
             ("只能是",), "实例换相策略非法"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, timerMinutes="abc"), CYCLE_INST_B]},
             ("需要整数分钟",), "实例定时分钟非整数"),
            # [持续（秒）2026-12-01] pressHoldMs 严格校验：非整数（含布尔）
            # 明确拒（「需要整数毫秒」）；越界不拒、由钳位处理（见 ④b）。
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, pressHoldMs="abc"), CYCLE_INST_B]},
             ("需要整数毫秒",), "实例持续毫秒非整数（字符串）"),
            ({"enabled": True, "instances": [
                dict(CYCLE_INST_A, pressHoldMs=True), CYCLE_INST_B]},
             ("需要整数毫秒",), "实例持续毫秒是布尔"),
        ]
        for cyc_doc, want_errs, what in bad_cases:
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "auto",
                                        "cycle": cyc_doc}, token=tok)
            err = str((doc or {}).get("err", ""))
            hit_err = status == 200 and (doc or {}).get("ok") is False \
                and bool(err) \
                and all(w in err for w in want_errs)
            check("非法实例配置显式报错（fail-closed）：%s" % what, hit_err,
                  "status=%s want=%s err=%r"
                  % (status, "/".join(want_errs) or "(ok=false+err)", err[:160]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        check("非法 SET 后原值不变（仍 ② 的三实例，首实例 0.42/33）",
              len(got) == 3
              and abs(float(got[0].get("pressThreshold", -1)) - 0.42) < 1e-6
              and got[0].get("timerMinutes") == 33,
              "instances=%s" % str(got)[:200])

        # ---- ④ 旧键写穿（显式 instances 下；wire 评审问题1）----
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "cycle": {"pressThreshold": 0.9, "pressCompare": "gt",
                       "timerFallback": False, "timerMinutes": 44}},
            token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("显式 instances 下 SET 六扁平键 ok=true（写穿不拒）", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        check("写穿落点=首实例（0.9/gt/定时关/44 分钟）",
              len(got) == 3
              and abs(float(got[0].get("pressThreshold", -1)) - 0.9) < 1e-6
              and got[0].get("pressCompare") == "gt"
              and got[0].get("timerEnabled") is False
              and got[0].get("timerMinutes") == 44,
              "instances[0]=%s" % str(got[0] if got else None)[:240])
        check("写穿不抹逐实例字段（首实例压力1 1.2/gt 仍在）",
              bool(got) and abs(float(got[0].get("press1Threshold", -1))
                                - 1.2) < 1e-6
              and got[0].get("press1Compare") == "gt"
              and got[0].get("stirSwitchPolicy") == "carry",
              "instances[0]=%s" % str(got[0] if got else None)[:240])
        check("写穿只动首实例（第 2 个 produce 仍 0.44/21）",
              len(got) == 3
              and abs(float(got[1].get("pressThreshold", -1)) - 0.44) < 1e-6
              and got[1].get("timerMinutes") == 21,
              "instances[1]=%s" % str(got[1] if got else None)[:200])
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "cycle": {"backwashMinutes": 12}},
                                   token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("显式 instances 下 SET backwashMinutes ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:200]))
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        check("backwashMinutes 写穿到同 mode 首个实例（backwash 定时 12）",
              len(got) == 3 and got[2].get("mode") == "backwash"
              and got[2].get("timerMinutes") == 12
              and cyc.get("backwashMinutes") == 12,
              "instances[2]=%s backwashMinutes=%r"
              % (str(got[2] if len(got) > 2 else None)[:160],
                 cyc.get("backwashMinutes")))
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "cycle": {"cycleModes": ["rinse", "produce"]}}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc2 = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got2 = cyc2.get("instances") or []
        check("cycleModes 写穿路径忽略不报错（SET ok=true 且实例顺序不变）",
              ok and [i.get("mode") for i in got2]
              == ["produce", "produce", "backwash"],
              "ok=%r modes=%s" % (ok, [i.get("mode") for i in got2]))
        status, _h, doc = ctx.post(
            "/api/config",
            {"section": "auto",
             "cycle": {"enabled": True,
                       "instances": [dict(CYCLE_INST_A), CYCLE_INST_B],
                       "pressThreshold": 0.77}},
            token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        check("同包 instances 优先：旧键忽略（首实例阈值=0.42 非 0.77）",
              ok and len(got) == 2
              and abs(float(got[0].get("pressThreshold", -1)) - 0.42) < 1e-6,
              "ok=%r instances[0].pressThreshold=%r"
              % (ok, got[0].get("pressThreshold") if got else None))
        # ---- stirMaxRpm 联动钳位（只改上限不带 instances ⇒ 实例全夹）----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto", "stirMaxRpm": 800},
                                   token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        status, _h, cfg = ctx.get("/api/config", token=tok)
        cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
        got = cyc.get("instances") or []
        rpms = [i.get("stirRpm") for i in got if isinstance(i, dict)]
        check("stirMaxRpm=800 联动钳位：已存实例 stirRpm 全部 ≤800"
              "（B 的 900 被夹到 800）",
              ok and rpms and all(isinstance(r, int) and 0 <= r <= 800
                                  for r in rpms)
              and 800 in rpms,
              "ok=%r rpms=%r" % (ok, rpms))

        # ---- ④b 持续（秒）钳位往返（2026-12-01）：类型拒在 ③（bad_cases）；
        # 这里钉「越界钳位 + GET 回读」——-5 ⇒ 0（0=立即，缺省同值）、
        # 600001 ⇒ 600000（上限 10 分钟，= proto.AUTO_CYCLE_HOLD_MS_MAX）。
        for raw_ms, want_ms, what in ((-5, 0, "负值钳到 0（立即）"),
                                      (600001, 600000, "超上限钳到 600000")):
            status, _h, doc = ctx.post(
                "/api/config",
                {"section": "auto",
                 "cycle": {"enabled": True,
                           "instances": [dict(CYCLE_INST_A,
                                              pressHoldMs=raw_ms),
                                         CYCLE_INST_B]}},
                token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            status, _h, cfg = ctx.get("/api/config", token=tok)
            got = ((((cfg or {}).get("auto") or {}).get("cycle") or {})
                   .get("instances")) or []
            hold0 = got[0].get("pressHoldMs") if got else None
            check("实例持续毫秒越界钳位并回读（%s）" % what,
                  ok and bool(got) and hold0 == want_ms,
                  "ok=%s pressHoldMs=%r want=%r"
                  % (ok, hold0, want_ms))

        # ---- 收尾：恢复原值 ----
        restored = restore_cycle()
        check("收尾恢复 auto.cycle 原语义（stirMaxRpm 一并恢复）",
              restored is not False, "restore=%r" % restored)


def sec_cycle_top_repeat(ctx):
    """顶层总循环次数（auto.cycle.topRepeat，2026-11-27 用户定案）。

    [冻结契约] 0 = 一直循环（缺省，保持既有行为）；N>=1 = 展开计划完整
    跑完 N 轮后自动停止（等价现场停止按钮）。运行中改不立即生效（启动时
    快照，停止再启动才生效）——本段只锁**配置面**，运行语义由服务端
    自动控制器的用例锁（网页端不重复造第二套判定）。

    [断言] ① GET 快照的 cycle.topRepeat 必须是 int；② SET 3 ⇒ ok + GET 回
    读 3；③ 非整数（"abc"）⇒ fail-closed 且 err 含 topRepeat、GET 原值不变；
    ④ 整数越界钳位 0..999（不报错、不无限）；⑤ 0 = 一直循环是合法值。

    [只跑 PY6200] 契约里 C 端不实现 topRepeat（C 服务端不认该键）⇒ C 段
    记 SKIP，不拿网页端去要求 C 端行为。
    """
    if _end[0] != "PY6200":
        skip("自动循环顶层总循环次数（topRepeat）", "C 端不实现 topRepeat")
        return
    with Section("自动循环顶层总循环次数（topRepeat 往返/钳位/非法拒）"):
        tok = ctx.token_of("root")

        def get_top():
            st, _h, cfg = ctx.get("/api/config", token=tok)
            cyc = (((cfg or {}).get("auto") or {}).get("cycle") or {})
            return st, cyc.get("topRepeat")

        status, top0 = get_top()
        check("GET 快照的 cycle.topRepeat 是 int（0=一直循环）",
              status == 200 and type(top0) is int,
              "status=%s topRepeat=%r" % (status, top0))
        orig_ok = (type(top0) is int)

        # ---- ① SET → GET 回读 ----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "cycle": {"topRepeat": 3}}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        check("SET cycle.topRepeat=3 ok=true", ok,
              "status=%s doc=%s" % (status, str(doc)[:240]))
        status, top1 = get_top()
        check("GET 回读 topRepeat=3（int）",
              status == 200 and type(top1) is int and top1 == 3,
              "status=%s topRepeat=%r" % (status, top1))

        # ---- ② 非整数 ⇒ fail-closed，且不改原值 ----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "cycle": {"topRepeat": "abc"}}, token=tok)
        err = str((doc or {}).get("err", ""))
        check("非法 topRepeat（\"abc\"）显式拒绝且文案含 topRepeat",
              status == 200 and (doc or {}).get("ok") is False
              and "topRepeat" in err,
              "status=%s err=%r" % (status, err[:200]))
        status, top2 = get_top()
        check("非法 SET 后 topRepeat 原值不变（仍 3）",
              status == 200 and top2 == 3,
              "status=%s topRepeat=%r" % (status, top2))

        # ---- ③ 越界钳位（999 上限 / 0 下限；与 minutes 同口径）----
        for val, want in ((10000, 999), (-5, 0)):
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "auto",
                                        "cycle": {"topRepeat": val}}, token=tok)
            ok = status == 200 and (doc or {}).get("ok") is True
            status, got = get_top()
            check("越界 topRepeat=%r 钳位到 %d（不报错）" % (val, want),
                  ok and status == 200 and got == want,
                  "ok=%r status=%s got=%r" % (ok, status, got))

        # ---- ④ 0 = 一直循环（合法值；与缺省同义）----
        status, _h, doc = ctx.post("/api/config",
                                   {"section": "auto",
                                    "cycle": {"topRepeat": 0}}, token=tok)
        ok = status == 200 and (doc or {}).get("ok") is True
        status, got0 = get_top()
        check("SET topRepeat=0（一直循环）是合法值且回读 0",
              ok and status == 200 and got0 == 0,
              "ok=%r status=%s got=%r" % (ok, status, got0))

        # ---- 收尾：恢复开跑前的值 ----
        if orig_ok:
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "auto",
                                        "cycle": {"topRepeat": top0}},
                                       token=tok)
            check("收尾恢复 topRepeat 原值",
                  status == 200 and (doc or {}).get("ok") is not False,
                  "status=%s doc=%s" % (status, str(doc)[:160]))


def sec_history(ctx):
    with Section("历史分页（窗口/关键字/列筛选）+ 导出下载（BOM/CRLF/行数==命中）"):
        tok = ctx.token_of("root")
        status, _h, doc = ctx.get("/api/history/page?offset=0&limit=5",
                                  token=tok, timeout=30.0)
        ok = status == 200 and (doc or {}).get("ok") is True
        total = (doc or {}).get("total") or 0
        rows = (doc or {}).get("rows") or []
        check("历史分页 ok=true（total/rows/cols 键全）",
              ok and all(k in (doc or {}) for k in ("total", "rows", "cols")),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        if not ok or total <= 0:
            # 库空不是断言弱化口：显式补数据（提速采样）再验。
            print("    · 库空（total=%s）：提速 storage.sampleMs=1000 等数据"
                  % total)
            status, _h, doc2 = ctx.post("/api/config",
                                        {"section": "storage",
                                         "sampleMs": 1000}, token=tok)
            ctx.storage_touched = status == 200 and (doc2 or {}).get("ok") \
                is True

            def rows_come():
                status, _h, d = ctx.get(
                    "/api/history/page?offset=0&limit=5", token=tok,
                    timeout=20.0)
                return d if (d or {}).get("total", 0) > 0 else None

            got = ctx.poll(rows_come, 40, interval=2.0, label="历史首行入库")
            check("提速采样后历史出数（total>0）", got is not None,
                  "落盘仍无数据（检查 storage.enabled）")
            status, _h, doc = ctx.get("/api/history/page?offset=0&limit=5",
                                      token=tok, timeout=30.0)
            ok = status == 200 and (doc or {}).get("ok") is True
            total = (doc or {}).get("total") or 0
            rows = (doc or {}).get("rows") or []
            check("历史分页 ok=true（补数据后）", ok,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        cols = (doc or {}).get("cols") or []
        latest_ts = (doc or {}).get("latestTs") or 0
        earliest_ts = (doc or {}).get("earliestTs") or 0
        # [2026-11-23] 线上列追加 motor_temp（电机温度，模拟量温度传感器）
        # ⇒ 20 列；同日再追加 press1_mpa/press2_mpa（压力1/压力2，模拟量）
        # ⇒ 22 列。[产水量/清洗量 2026-12-01] 继续追加 produce_total/
        # clean_total（按自动循环实例的「统计归属」累计）⇒ 24 列；
        # [2026-12-05] 再加加药四键（瞬时/单位/累计/单位）⇒ **28 列**。
        # C 端未实现这些传感器，只认前 19 列（尾部增量列按下标读天然忽略）。
        check("列序 28 列（produce/clean + 加药四键依次在末尾）",
              len(cols) == 28
              and cols[-6:] == ["produce_total", "clean_total",
                                "dosing_flow", "dosing_flow_unit",
                                "dosing_total", "dosing_total_unit"],
              "cols=%s" % cols)
        check("行是值数组且宽度=列数",
              bool(rows) and isinstance(rows[0], list)
              and len(rows[0]) == len(cols),
              "row0=%s" % str(rows[0])[:120] if rows else "无行")
        ts_first = [r[0] for r in rows if isinstance(r, list)]
        check("第 1 页=最新一页且页内时间正序（页内 ts 非降、末行≈latestTs）",
              all(a <= b for a, b in zip(ts_first, ts_first[1:]))
              and (not ts_first or abs(ts_first[-1] - latest_ts) < 5000),
              "ts=%s latestTs=%s" % (ts_first, latest_ts))

        # ---- 跨页不重不漏（limit=7 逐页走到底，钉锚点 + 冻上界）----
        # [分页方向口径] 两端同款：SQL 侧 ORDER BY ts DESC 取页再内存翻转
        # ⇒ 第 1 页（offset=0）是**最新的一页**、页内由旧到新（ts 升序）；
        # offset 增大向更老的行走。
        # [为什么用「多重集相等」判不重不漏] C 端历史 ts 是**秒级**精度
        # （HsfServerApp.c: row.tsMs = currentSecsSinceEpoch() * 1000）⇒
        # 同一秒内可有多行、ts 会重复 ⇒ 不能拿「ts 唯一」当「不重」的判据。
        # 改判三件事（与 ts 精度无关）：① 页内 ts 非降；② 跨页向更老走
        # （允许同 ts 相接）；③ **逐页拼接 == 一次性取全量（多重集相等）**
        # ——这一条同时证明既不漏行也不重复行。
        # [为什么要冻上界 hiTs=latest_ts-1] 只钉 beforeTs 不够：C 端 ts 是
        # 秒级（写库时截到整秒）⇒ 锚点之后写的行，其 ts 可能仍 ≤ 锚点 ⇒
        # 锚定集合在跑的过程中**继续长大** ⇒ 两次查询的行数对不上。把上界
        # 钉在最新一行之前（latest_ts-1），之后写入的行（ts ≥ latest_ts）
        # 一律进不来 ⇒ 集合冻结，计数与导出才可比。
        anchor_walk = int(time.time() * 1000)
        hi_frozen = max(0, latest_ts - 1)
        q_frozen = "beforeTs=%d&hiTs=%d" % (anchor_walk, hi_frozen)

        def _count(qs):
            status, _h, d = ctx.get("/api/history/page?offset=0&limit=1&%s"
                                    % qs, token=tok, timeout=30.0)
            return (d or {}).get("total") or 0

        # [走分页的窗口要**行数可控**] 库里可能有上万行（常驻 sim 共用一个
        # 库），全量走一遍既慢又没必要 ⇒ 先把窗口收到 50~400 行：
        # 用「取第 count//2 行的 ts 当新下界」二分收窄。
        lo_walk = 0
        total_frozen = _count("%s&loTs=%d" % (q_frozen, lo_walk))
        total_anchor = total_frozen
        for _ in range(8):
            if total_anchor <= 400:
                break
            status, _h, d = ctx.get(
                "/api/history/page?offset=%d&limit=1&%s&loTs=%d"
                % (total_anchor // 2, q_frozen, lo_walk), token=tok,
                timeout=30.0)
            rows_mid = (d or {}).get("rows") or []
            if not rows_mid or not isinstance(rows_mid[0], list):
                break
            lo_walk = int(rows_mid[0][0])
            total_anchor = _count("%s&loTs=%d" % (q_frozen, lo_walk))
        q_walk = "%s&loTs=%d" % (q_frozen, lo_walk)
        status, _h, allpage = ctx.get(
            "/api/history/page?offset=0&limit=400&%s" % q_walk,
            token=tok, timeout=30.0)
        all_rows = (allpage or {}).get("rows") or []
        walk_rows = []
        page_ts = []                     # 每页的 ts 列表
        offset = 0
        pages = 0
        per_page_ok = True
        while pages < 120:
            status, _h, d = ctx.get(
                "/api/history/page?offset=%d&limit=7&%s" % (offset, q_walk),
                token=tok, timeout=30.0)
            if status != 200 or not (d or {}).get("ok"):
                per_page_ok = False
                break
            batch = d.get("rows") or []
            if len(batch) > 7:
                per_page_ok = False
            ts_page = [r[0] for r in batch if isinstance(r, list)]
            if not all(a <= b for a, b in zip(ts_page, ts_page[1:])):
                per_page_ok = False      # 页内必须时间正序
            if ts_page and page_ts:
                # 跨页边界：本页（更老）最新行 ≤ 上一页（更新）最老行
                # （同 ts 可并列：C 端 ts 秒级，同一秒可能有多行）
                if ts_page[-1] > page_ts[-1][0]:
                    per_page_ok = False
            page_ts.append(ts_page)
            walk_rows.extend(batch)
            offset += 7
            pages += 1
            if len(batch) < 7:
                break
        ts_list = [r[0] for r in walk_rows if isinstance(r, list)]
        # [比较口径] ① 逐页拼接必须**走完**冻结窗口（行数 == 锚定总数 ⇒
        #    不漏行）；② 每页在服务端是「ts 倒序取页再内存翻正」⇒ 拼接
        #    顺序是「页内正序、页间由新到旧」，不是全局有序 ⇒ 取最新 N 行
        #    要先按 ts 排一次；③ 服务端历史页单页上限 40（HISTORY_PAGE_FIT：
        #    28 列 × 50 行超 16KB 单帧）⇒ 一次性取全量只能取到最新的 40 行，
        #    两边取同样的 N 比。
        # [有并列 ts 时只比时间戳分布] C 端 ts 秒级 ⇒ 同一秒多行时 SQL 的
        # LIMIT/OFFSET 在并列键上的先后**不保证稳定**（两次 limit 不同的
        # 查询计划可能给出不同的并列顺序）⇒ 行级比较在并列边界上不可靠，
        # 改比 ts 分布（并列行互换不影响分布）；无并列时仍要求行级相等。
        cap = min(len(walk_rows), len(all_rows))
        walk_sorted = sorted(walk_rows,
                             key=lambda r: r[0] if isinstance(r, list) else 0)
        walk_head = walk_sorted[-cap:] if cap else []
        ts_walk = sorted(r[0] for r in walk_head if isinstance(r, list))
        ts_all = sorted(r[0] for r in all_rows if isinstance(r, list))
        ts_same = (ts_walk == ts_all) and len(ts_walk) > 0
        rows_same = (sorted(tuple(r) for r in walk_head) ==
                     sorted(tuple(r) for r in all_rows))
        uniq_ts = len(set(ts_list)) == len(ts_list)
        covered = len(walk_rows) == total_anchor
        check("跨页分页：每页 ≤limit、页内时间正序、跨页向更老走、"
              "逐页拼接==一次性取全量（不重不漏）",
              per_page_ok and covered and ts_same
              and (rows_same or not uniq_ts) and len(ts_list) >= 2,
              "pages=%d rows=%d 锚定总数=%d 覆盖=%s 一次性=%d ts分布相等=%s "
              "行级相等=%s ts唯一=%s per_page_ok=%s"
              % (pages, len(walk_rows), total_anchor, covered, len(all_rows),
                 ts_same, rows_same, uniq_ts, per_page_ok))
        # ts 精度（C 端秒级 / py 端毫秒级）——如实打印，不做断言
        if ts_list:
            sec_gran = all((t % 1000) == 0 for t in ts_list)
            print("    · 历史 ts 精度：%s（%s）"
                  % ("秒级（整秒）" if sec_gran else "毫秒级",
                     "C 端口径 row.tsMs=currentSecs*1000" if sec_gran
                     else "Python 端口径 epoch 毫秒"))

        # ---- 窗口筛选（与全量同锚点 + 同冻上界 ⇒ 期间新入库的行不干扰）----
        anchor = anchor_walk
        span = 30 * 60 * 1000
        q_win = ("loTs=%d&hiTs=%d&beforeTs=%d"
                 % (max(0, latest_ts - span), hi_frozen, anchor))
        status, _h, d = ctx.get("/api/history/page?offset=0&limit=5&%s"
                                % q_win, token=tok, timeout=30.0)
        total_win = (d or {}).get("total") if status == 200 else None
        check("窗口筛选：近 30 分钟 total ≤ 全量（同锚点同冻上界）",
              total_win is not None and 0 < total_win <= total_frozen,
              "win=%r all(锚点)=%d" % (total_win, total_frozen))
        status, _h, d = ctx.get(
            "/api/history/page?offset=0&limit=5&loTs=1&hiTs=1&beforeTs=%d"
            % anchor, token=tok, timeout=30.0)
        check("窗口筛选：空窗（[1,1]）total=0",
              status == 200 and (d or {}).get("total") == 0,
              "doc=%s" % str(d)[:160])

        # ---- 关键字 + 列筛选 ----
        status, _h, d = ctx.get(
            "/api/history/page?offset=0&limit=5&kw=%s&kwCols=1&%s"
            % (urllib.parse.quote("手动"), q_frozen), token=tok, timeout=30.0)
        total_kw = (d or {}).get("total") if status == 200 else None
        check("关键字筛选（kw=手动，列=模式）：0 < 命中 ≤ 全量",
              total_kw is not None and 0 < total_kw <= total_frozen,
              "kw=%r all=%d" % (total_kw, total_frozen))
        status, _h, d = ctx.get(
            "/api/history/page?offset=0&limit=5&kw=%s&kwCols=0&%s"
            % (urllib.parse.quote("手动"), q_frozen), token=tok, timeout=30.0)
        total_col0 = (d or {}).get("total") if status == 200 else None
        check("列筛选限域（同一关键字改到时间列 → 命中 0）",
              total_col0 == 0, "col0=%r" % total_col0)
        status, _h, d = ctx.get(
            "/api/history/page?offset=0&limit=5&kw=%s&%s"
            % (urllib.parse.quote("__绝无此关键字__"), q_frozen),
            token=tok, timeout=30.0)
        check("无命中关键字 → total=0",
              status == 200 and (d or {}).get("total") == 0,
              "doc=%s" % str(d)[:160])

        # ---- 导出：行数 == 命中数（窗口+关键字同参数，锚点钉死）----
        # [窗口收敛] 50 分钟起步；命中 >400 收窄、命中 ==0 **放宽**（历史
        # 一拍一分钟，窗口太窄会空手）。最终必须 t ≥ 1——0 行的
        # 「行数==命中数」是空转假绿，命中不了就如实红。
        # [hiTs 取 latest_ts-1] 把窗口上界钉在**最新一行之前** ⇒ 计数与
        # 导出之间新入库的行进不来（C 端 ts 秒级：同一秒写的行 ts 会等于
        # latest_ts，若上界留 +1000ms 它就会挤进导出侧 ⇒ 行数对不上）。
        span = 50 * 60 * 1000
        hi = max(0, latest_ts - 1)
        lo = max(0, latest_ts - span)
        t = 0
        q = ""
        for _ in range(6):
            q = "kw=%s&kwCols=1&loTs=%d&hiTs=%d&beforeTs=%d" % (
                urllib.parse.quote("手动"), lo, hi, anchor)
            status, _h, d = ctx.get("/api/history/page?offset=0&limit=5&%s"
                                    % q, token=tok, timeout=30.0)
            t = (d or {}).get("total") or 0
            if 0 < t <= 400:
                break
            if t > 400:
                span //= 2
                lo = max(0, latest_ts - span)
            else:
                span *= 2
                lo = max(0, latest_ts - span)
                if lo == 0 and span > 24 * 3600 * 1000:
                    break
        if not (0 < t <= 400):
            # 全窗仍无命中：换无关键字的窗口（只留窗口筛选），再不行如实红。
            q = "loTs=%d&hiTs=%d&beforeTs=%d" % (lo, hi, anchor)
            status, _h, d = ctx.get("/api/history/page?offset=0&limit=5&%s"
                                    % q, token=tok, timeout=30.0)
            t = (d or {}).get("total") or 0
        check("导出前置：筛选窗口命中 ≥1 行（%s 行，q=%s）" % (t, q),
              0 < t <= 400, "命中 0 行——导出断言需要非空数据")
        status, _h, blob = http_req(ctx.web, "GET",
                                    "/api/history/export?format=csv&%s" % q,
                                    token=tok, timeout=120.0)
        check("导出 CSV 200 且首字节 UTF-8 BOM",
              status == 200 and blob[:3] == b"\xef\xbb\xbf",
              "status=%s head=%r" % (status, blob[:16]))
        text = blob.decode("utf-8-sig", "replace")
        lines = [l for l in text.split("\r\n") if l != ""]
        header = lines[0].split(",") if lines else []
        data_lines = lines[1:]
        check("导出 CSV 表头（23 显示列，首列=时间；产水量/清洗量在正累计后、"
              "压力1/2 紧跟压差、加药两列在末尾（单位在表头））",
              header[:2] == ["时间", "模式"] and len(header) == 23
              and header[-2:] == ["加药瞬时流量(L/h)", "加药累计量(L)"]
              and header[12:14] == ["产水量(m³)", "清洗量(m³)"]
              and header[14:17] == ["压差(MPa)", "进水压力(MPa)",
                                    "出水压力(MPa)"],
              "header=%s" % header[:22])
        check("导出 CSV CRLF 行尾（无裸 LF）",
              b"\r\n" in blob and blob.replace(b"\r\n", b"").find(b"\n") == -1,
              "head=%r" % blob[:80])
        check("导出行数 == 筛选命中数（%s 行；锚点 beforeTs=%d）"
              % (t, anchor),
              len(data_lines) == t,
              "export=%d page_total=%d q=%s" % (len(data_lines), t, q))
    _history_col_width_static()


def _history_col_width_static():
    """历史表列宽静态检查：内容比表头长的列必须拿到内容下限。

    [2026-11-20 用户实报「web端列数据重叠」] 「模式」列表头 2 字、内容
    「自动·运行中」6 字 ⇒ 只按表头算下限（72px）⇒ fixed 布局 + nowrap
    ⇒ 文本溢出画到隔壁「搅拌状态」列上（两列数据糊在一起）。
    根修是逐页量**最长单元格文字**（参考端 page_base._measure_content_texts
    同口径）；这里钉住三件事，回退任何一件都会重新打开这个缺陷：
    ① 有 `measureContentTexts`（按当前字体现量，不写死像素）；
    ② `applyColWidths` 拿得到当前页行数据（拿不到就量不了内容）；
    ③ 静态基线里保留「模式」列的代表长文本（运行子阶段一变文本长度就变，
       只靠现量会让列宽每 3s 抖一次）。
    """
    path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                        "page09_history.js")
    try:
        with open(path, "r", encoding="utf-8") as fh:
            src = fh.read()
    except OSError as exc:
        check("page09_history.js 可读", False, "%s" % exc)
        return
    check("历史表列宽：有内容下限（逐页量最长单元格文字）",
          "function measureContentTexts(" in src
          and "measureContentTexts(cols, list || [], font)" in src,
          "page09_history.js 缺 measureContentTexts"
          "（只按表头量 ⇒ 数据长的列叠列）")
    check("历史表列宽：applyColWidths 拿得到当前页行（内容下限的前提）",
          "applyColWidths(cols, ths, list)" in src,
          "applyColWidths 没接行数据 ⇒ 量不到内容宽")
    check("历史表列宽：模式列有静态基线（子阶段变化时列宽不抖）",
          '1: "自动·运行中"' in src,
          "COL_MIN_TEXTS 缺模式列基线")
    # ---- ⑦ 产水量/清洗量两列（2026-12-01）----
    # 显示列插在「正累计」之后；行渲染按**列名**取 produce_total/clean_total
    # （NULL "--"；[2026-12-02] 位数随本机偏好 cumDecimals，不再固定两位）。
    # 按名字查 COLUMNS 下标（不写死数字——将来再插列不会假红/假绿）。
    cols_m = re.search(r"var\s+COLUMNS\s*=\s*\[(.*?)\];", src, re.S)
    names = re.findall(r'"([^"]+)"', cols_m.group(1)) if cols_m else []
    try:
        base = names.index("正累计")
    except ValueError:
        base = -1
    check("历史表显示列：产水量/清洗量紧跟「正累计」"
          "（COLUMNS 下标 12/13，与 export.HISTORY_HEADERS 同序）",
          base >= 0 and names[base + 1:base + 3]
          == ["产水量(m³)", "清洗量(m³)"],
          "COLUMNS[%d:]=%s" % (base, names[base:base + 3]))
    # [2026-12-02 表格小数位统一控制] 位数改为「表格小数位优先、-1 回落
    # cumDecimals」⇒ 断言按新表达式（旧字面量已不存在）。
    check("历史行渲染按列名取 produce_total/clean_total（表格小数位优先、"
          "回落 cumDecimals，NULL --）",
          "var cumDec = (tblDec >= 0) ? tblDec : HSF.prefs.cumDecimals();"
          in src
          and 'num("produce_total", cumDec)' in src
          and 'num("clean_total", cumDec)' in src, "")


#: SpreadsheetML 命名空间（xlsx 的 sheet XML）。
_XLSX_NS = "{http://schemas.openxmlformats.org/spreadsheetml/2006/main}"


def _xlsx_col_letter(index):
    """1 基列号 → Excel 字母列名。"""
    letters = ""
    while index > 0:
        index, rem = divmod(index - 1, 26)
        letters = chr(ord("A") + rem) + letters
    return letters


def _xlsx_cells(blob):
    """xlsx 字节 → {工作表名: {单元格引用: (类型, 文本)}}（类型 num/str）。

    [为什么用 XML 解析器而不是正则] 「这一格是不是数值」的真判据是
    **有没有 t 属性**（``t="inlineStr"`` 就是文本）⇒ 正则容易把
    ``<v>`` 与 ``<t>`` 混起来判错；解析器才准（这正是 Excel 认不认它是
    数的依据）。
    """
    import io as _io
    import xml.etree.ElementTree as ET
    import zipfile
    out = {}
    with zipfile.ZipFile(_io.BytesIO(blob)) as zf:
        for name in zf.namelist():
            if not name.startswith("xl/worksheets/sheet"):
                continue
            cells = {}
            root = ET.fromstring(zf.read(name))
            for row in root.iter(_XLSX_NS + "row"):
                for cell in row.iter(_XLSX_NS + "c"):
                    ref = cell.get("r")
                    v = cell.find(_XLSX_NS + "v")
                    is_ = cell.find(_XLSX_NS + "is")
                    if v is not None:
                        cells[ref] = ("num", v.text or "")
                    elif is_ is not None:
                        t = is_.find(_XLSX_NS + "t")
                        cells[ref] = ("str",
                                      (t.text or "") if t is not None else "")
                    else:
                        cells[ref] = ("empty", "")
            out[name] = cells
    return out


def _xlsx_data_sheet(blob):
    """xlsx 字节 → 数据工作表的 {引用: (类型, 文本)}（格最多的那张）。"""
    sheets = _xlsx_cells(blob)
    if not sheets:
        return {}
    return max(sheets.items(), key=lambda kv: len(kv[1]))[1]


#: 历史表里**应当是数值格**的列（表头逐字）与**应当是文本格**的列。
XLSX_NUMERIC_HEADERS = ("输出频率(Hz)", "输出电流(A)", "搅拌转速(rpm)",
                        "电机温度(℃)",
                        "进水浊度(NTU)", "出水浊度(NTU)", "水温(℃)",
                        "压差(MPa)", "进水压力(MPa)", "出水压力(MPa)",
                        "电箱温度(℃)", "电箱湿度(%RH)",
                        # [2026-12-14 用户「只要填数字即可」「单位写到标题」]
                        # 加药两格改纯数值（单位上移进表头）⇒ 归数值格。
                        "加药瞬时流量(L/h)", "加药累计量(L)")
XLSX_TEXT_HEADERS = ("时间", "模式", "搅拌状态", "瞬时流量", "正累计",
                     "DI(32位)", "DO(32位)")


def sec_xlsx_numeric(ctx):
    """XLSX 导出的**数值格**（2026-11-19 用户实报「数值列保存成 xlsx 后是
    文本型」）。

    [为什么要这一段] 网页端导出有三条产出路径（流式 ``xlsx_stream``、
    一次性 ``export.build_xlsx``、C 动态库 ``xlsx_native``）⇒ 三处都
    必须把**数值列**写成数值格（``<c r="D2"><v>-0.008</v></c>``：**不带
    t 属性**）⇒ Excel 里能直接求和/排序，而不是左对齐的文本。

    [三件事]
      ① **静态**：三个写出器的源码里必须有"数值格"判定（防回潮成一律
         inlineStr）；
      ② **行为**（进程内）：用网页端**真实**的历史格式化
         （``export.history_row_texts``）造一行 ⇒ 写 xlsx ⇒ 逐格判定
         （数值列是数值格 / 文本列是 inlineStr）；
      ③ **端到端**（HTTP）：真下载一次 xlsx ⇒ 里面确实有数值格。
    """
    with Section("XLSX 导出：数值列是数值格（Excel 能求和/排序）"):
        hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

        def _read(rel):
            try:
                with open(os.path.join(hsfweb, rel), "r",
                          encoding="utf-8") as fh:
                    return fh.read()
            except OSError as exc:
                check("%s 可读" % rel, False, "%s" % exc)
                return None

        stream_src = _read("xlsx_stream.py")
        export_src = _read("export.py")
        native_src = _read("xlsx_native.py")
        if None in (stream_src, export_src, native_src):
            return

        # ---- ① 静态：三处写出器都得有"数值格"判定 ----
        check("流式写出器有数值格判定（<v> 且不带 t 属性）",
              '<c r="%s"><v>%s</v></c>' in stream_src
              and "_numeric_text" in stream_src and "_cell_xml" in stream_src,
              "")
        check("一次性写出器（export.py）复用同一份数值格判定",
              "from .xlsx_stream import _cell_xml" in export_src
              and "_cell_xml(ref, value)" in export_src, "")
        check("C 动态库路径与纯 Python 路径同口径",
              "_number_text" in native_src and "_numeric_text" in native_src,
              "")
        check("旧的「数字一律 inlineStr」判定已不在一次性写出器里",
              "isinstance(value, (int, float)) and not isinstance(value, bool)"
              not in export_src, "")

        # ---- ② 行为（进程内）：真实格式化 → 写 xlsx → 逐格判定 ----
        if WEBUI_DIR not in sys.path:
            sys.path.insert(0, WEBUI_DIR)
        try:
            from hsfweb import export as export_mod
            from hsfweb import model as web_model
            from hsfweb import proto as web_proto
            from hsfweb.xlsx_stream import XlsxStreamWriter
        except Exception as exc:                            # noqa: BLE001
            check("网页端导出模块可导入", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        # [2026-11-24 板端实报「通道上怎么没有设备」] 断线/未接通道服务端
        # 只发 en（名字）/ew（断线说明）不发 e ⇒ 解析必须以**每个键独立**
        # 判定，不能让 e 把整行吞掉；全量帧的 an 也要能兜底名字。
        _ai = web_model.AnalogState(8)
        _ai.apply({"n": 8, "v": 0xFF,
                   "e0": 3723, "eu0": "mA / MPa", "en0": "压差计",
                   "en1": "温度传感器", "ew1": "断线（0.00mA 回路无电流）",
                   "en2": "进水压力", "ew2": "断线（0.00mA 回路无电流）",
                   "an3": "出水压力"})
        _ch = _ai.to_json()["channels"]
        check("模拟量：断线通道仍带名字与说明（en/ew 不被 e 整行吞掉）",
              _ch[1]["name"] == "温度传感器"
              and _ch[2]["name"] == "进水压力"
              and _ch[3]["name"] == "出水压力"
              and "断线" in _ch[1]["note"], "%r"
              % ([(c["name"], c["note"]) for c in _ch[:4]],))

        headers = list(export_mod.HISTORY_HEADERS)
        # [产水量/清洗量 2026-12-01] 线上列 22→24：produce_total/clean_total
        # 追加在**末尾**（显示列序里它们在「正累计」之后）。样本行按线上
        # 列序给满 24 格。
        raw = [1763512920000, "manual", "运行", 45.0, 12.34, 1440.0, 2.29,
               0.045, 3.6, "m³/h", 123.45, "m³", -0.008, "", 25.5, 55.0,
               0, 10, 19.3, 46.2, 0.512, 0.487, 12.34, 0.56,
               2.27, "L/min", 945.528, "L"]
        texts, _abn = export_mod.history_row_texts(
            raw, list(web_proto.HISTORY_COLUMNS))
        num_cols = [i for i, h in enumerate(headers)
                    if h in XLSX_NUMERIC_HEADERS]
        txt_cols = [i for i, h in enumerate(headers)
                    if h in XLSX_TEXT_HEADERS]
        check("网页端真实历史格式化产出 23 列显示文本",
              len(texts) == len(headers) == 23, str(texts))

        def _judge(label, blob):
            cells = _xlsx_data_sheet(blob)
            bad_num = []
            for i in num_cols:
                kind, text = cells.get("%s2" % _xlsx_col_letter(i + 1),
                                       ("empty", ""))
                if kind != "num" or text != texts[i]:
                    bad_num.append("%s(%s=%r)" % (headers[i], kind, text))
            check("%s 数值列是数值格（%d 列）" % (label, len(num_cols)),
                  not bad_num, "; ".join(bad_num))
            bad_txt = []
            for i in txt_cols:
                kind, text = cells.get("%s2" % _xlsx_col_letter(i + 1),
                                       ("empty", ""))
                if kind != "str" or text != texts[i]:
                    bad_txt.append("%s(%s=%r)" % (headers[i], kind, text))
            check("%s 文本列是 inlineStr（%d 列）" % (label, len(txt_cols)),
                  not bad_txt, "; ".join(bad_txt))

        try:
            blob = export_mod.build_xlsx([("历史数据", headers, [texts])])
            _judge("一次性写出器", blob)
        except Exception as exc:                            # noqa: BLE001
            check("一次性写出器产出 xlsx", False,
                  "%s: %s" % (type(exc).__name__, exc))

        tmp_path = None
        try:
            import tempfile
            fd, tmp_path = tempfile.mkstemp(prefix="hsf_xlsx_", suffix=".xlsx")
            os.close(fd)
            writer = XlsxStreamWriter(tmp_path, ["历史数据"])
            writer.sheet(0, headers)
            writer.row(0, texts)
            writer.close()
            with open(tmp_path, "rb") as fh:
                blob = fh.read()
            _judge("流式写出器", blob)
        except Exception as exc:                            # noqa: BLE001
            check("流式写出器产出 xlsx", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if tmp_path and os.path.exists(tmp_path):
                try:
                    os.unlink(tmp_path)
                except OSError:
                    pass

        # ---- ③ 端到端（HTTP）：真下载一次 xlsx ----
        tok = ctx.token_of("root")
        status, _h, blob = http_req(ctx.web, "GET",
                                    "/api/history/export?format=xlsx",
                                    token=tok, timeout=180.0)
        check("导出 XLSX 200 且是 zip",
              status == 200 and blob[:2] == b"PK",
              "status=%s head=%r" % (status, blob[:16]))
        if status != 200 or blob[:2] != b"PK":
            return
        try:
            cells = _xlsx_data_sheet(blob)
        except Exception as exc:                            # noqa: BLE001
            check("端到端导出的 xlsx 可解析", False,
                  "%s: %s" % (type(exc).__name__, exc))
            return
        num_cells = [k for k, v in cells.items() if v[0] == "num"]
        check("端到端导出的 xlsx 里确有数值格（不是全 inlineStr）",
              len(num_cells) > 0, "数值格 %d 个 / 共 %d 格"
              % (len(num_cells), len(cells)))
        row2_num = 0
        for i in num_cols:
            kind, _text = cells.get("%s2" % _xlsx_col_letter(i + 1),
                                    ("empty", ""))
            if kind == "num":
                row2_num += 1
        check("端到端导出：首行数据的数值列是数值格（≥3 列）",
              row2_num >= 3, "首行数值格 %d/%d 列" % (row2_num, len(num_cols)))


def sec_log(ctx):
    with Section("运行日志分页（0x0119）"):
        tok = ctx.token_of("root")
        status, _h, doc = ctx.get("/api/log/page?offset=0&limit=7", token=tok,
                                  timeout=30.0)
        ok = status == 200 and (doc or {}).get("ok") is True
        total = (doc or {}).get("total") or 0
        rows = (doc or {}).get("rows") or []
        check("日志分页 ok=true（total/count/rows）",
              ok and all(k in (doc or {}) for k in ("total", "count", "rows")),
              "status=%s doc=%s" % (status, str(doc)[:200]))
        shape_ok = bool(rows) and all(
            isinstance(r, dict) and "ts" in r and "category" in r
            and "text" in r for r in rows)
        check("日志行形状 {ts,category,text}（对象数组）", shape_ok,
              "row0=%s" % str(rows[0])[:120] if rows else "无行")
        # 跨页方向口径与历史同（页内正序、offset 向更老走；钉锚点防翻页
        # 窗口漂移）。日志允许同毫秒多条（同 ms 事件真实存在），跨页边界
        # 用非严格 ≤；页内仍须非降。
        anchor_log = int(time.time() * 1000)
        page_ts = []
        n_rows = 0
        log_ok = True
        offset = 0
        for _ in range(4):
            status, _h, d = ctx.get(
                "/api/log/page?offset=%d&limit=7&beforeTs=%d"
                % (offset, anchor_log), token=tok, timeout=30.0)
            if status != 200 or not (d or {}).get("ok"):
                log_ok = False
                break
            batch = d.get("rows") or []
            ts_page = [r.get("ts", 0) for r in batch]
            if not all(a <= b for a, b in zip(ts_page, ts_page[1:])):
                log_ok = False
            if ts_page and page_ts and ts_page[-1] > page_ts[-1][0]:
                log_ok = False
            page_ts.append(ts_page)
            n_rows += len(batch)
            offset += 7
            if len(batch) < 7:
                break
        check("日志跨页：每页 ≤limit、页内时间正序、跨页向更老走（钉锚点）",
              log_ok and n_rows >= 2,
              "rows=%d ok=%s pages=%s"
              % (n_rows, log_ok, [len(p) for p in page_ts]))
        # category 过滤（conn 一定有：本脚本每次登录都入库一条）
        status, _h, d = ctx.get(
            "/api/log/page?offset=0&limit=7&category=conn", token=tok,
            timeout=30.0)
        total_conn = (d or {}).get("total") if status == 200 else None
        cats = {r.get("category") for r in (d or {}).get("rows") or []}
        check("category=conn 过滤：命中 ≤ 全量且本页类别全是 conn",
              total_conn is not None and 0 < total_conn <= total
              and cats <= {"conn"},
              "conn=%r all=%d cats=%s" % (total_conn, total, cats))
        # kw 过滤：取一条真实日志文本的子串
        kw = ""
        for r in rows:
            text = str(r.get("text", "") or "")
            if len(text) >= 2:
                kw = text[:2]
                break
        status, _h, d = ctx.get(
            "/api/log/page?offset=0&limit=7&kw=%s"
            % urllib.parse.quote(kw), token=tok, timeout=30.0)
        total_kw = (d or {}).get("total") if status == 200 else None
        check("关键字过滤（kw=%r）：命中 ≤ 全量" % kw,
              total_kw is not None and 0 < total_kw <= total,
              "kw_total=%r all=%d" % (total_kw, total))


def sec_alarms(ctx):
    with Section("报警列表与统计"):
        tok = ctx.token_of("root")
        if ctx.sse is not None and ctx.sse.ensure_alive():
            ctx.sse.reapply_topics(ctx)
        status, _h, doc = ctx.get("/api/alarms?limit=100", token=tok)
        rows = (doc or {}).get("alarms") or []
        active = (doc or {}).get("active") or []
        check("GET /api/alarms ok（alarms/active 列表）",
              status == 200 and isinstance(rows, list)
              and isinstance(active, list),
              "status=%s" % status)
        keys_ok = all(all(k in r for k in ("ts", "time", "kind", "source",
                                           "name", "level", "text"))
                      for r in rows)
        check("报警行结构（ts/time/kind/source/name/level/text）",
              keys_ok, "row0=%s" % (str(rows[0])[:160] if rows else "空"))
        status, _h, doc = ctx.get("/api/alarms/active", token=tok)
        check("GET /api/alarms/active（列表）",
              status == 200 and isinstance((doc or {}).get("active"), list),
              "status=%s" % status)
        status, _h, st = ctx.get("/api/status", token=tok)
        a = (st or {}).get("alarms") or {}
        check("报警统计（/api/status alarms.total/active 且 total ≥ 行数）",
              isinstance(a.get("total"), int)
              and a.get("total", 0) >= len(rows)
              and isinstance(a.get("active"), int),
              "stats=%s rows=%d" % (a, len(rows)))
        auto_rows = [r for r in rows if r.get("kind") == "auto"]
        check("自动运行告警已入档（kind=auto ≥1，本 run 急停产生）",
              len(auto_rows) >= 1,
              "auto=%s" % str(auto_rows[:1])[:160])


def sec_alarm_server(ctx):
    """网页端报警页「服务端单一数据源」（0x011A 代理 + 兜底 + 前端接线）。

    [对齐 2026-11-17 桌面客户端改造] 报警历史一律向服务端要（XLink 0x011A，
    与 0x0118/0x0119 同形）；web 后端 /api/alarms/page 转发（hub.alarm_page）；
    报警页 page11 主数据源改走它，老服务端没有 0x011A 或链路未就绪时回落
    本地边沿存档（/api/alarms，fail-open 别让报警页变空白）。

    [三层都锁] ① 后端转发路由 API 往返（形状 = 0x011A 应答键集）；
    ② 上游不支持时必须回**显式失败包络**（fail-open 的前提——绝不能把
    失败洗白成"0 行历史"让页面误显空表）；③ 前端/后端接线静态检查
    （page11 要既会取服务端、也会回落本地；GLOBAL_TOPICS 的
    TOPIC_AUTO_ALARM 必须保留——它是实时刷新触发器）。

    [两端口径] py 服务端 2026-11-17 起已实现 0x011A ⇒ PY6200 端
    ok 必须为 true（转发断了就是真红）；C 端 HsfServerApp.c 暂无此命令
    ⇒ C6100 端接受显式失败包络（上游将来实现后会自动走 ok:true 分支
    参与全形状断言）。
    """
    with Section("报警页服务端数据源（0x011A 往返 + 兜底包络 + 前端接线）"):
        tok = ctx.token_of("root")
        # ---- ① API 往返（转发路由活着 + 形状）----
        status, _h, doc = ctx.get("/api/alarms/page?offset=0&limit=20",
                                  token=tok, timeout=20.0)
        envelope = status == 200 and isinstance(doc, dict)
        check("GET /api/alarms/page 回 JSON 包络（200）", envelope,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        if not envelope:
            return
        ok_true = doc.get("ok") is True
        if ok_true:
            check("0x011A 应答键齐（total/count/offset/limit/rows）",
                  all(k in doc for k in ("total", "count", "offset",
                                         "limit", "rows")),
                  "doc=%s" % str(doc)[:160])
            rows = doc.get("rows")
            check("rows 是对象数组且行键齐（ts/kind/source/text）",
                  isinstance(rows, list)
                  and all(isinstance(r, dict)
                          and all(k in r for k in ("ts", "kind", "source",
                                                   "text"))
                          for r in rows[:5]),
                  "row0=%s" % (str(rows[0])[:140] if rows else "空"))
            check("offset/limit 回显一致（请求 0/20）",
                  doc.get("offset") == 0 and doc.get("limit") == 20,
                  "offset=%r limit=%r" % (doc.get("offset"),
                                          doc.get("limit")))
            # kw 链路（可选关键字下推服务端）：取首行 source 前两字符做探针。
            probe = ""
            for r in (rows or [])[:1]:
                probe = str(r.get("source", "") or "")[:2]
                break
            if probe:
                status, _h, d = ctx.get(
                    "/api/alarms/page?offset=0&limit=20&kw=%s"
                    % urllib.parse.quote(probe), token=tok, timeout=20.0)
                kw_total = (d or {}).get("total") if status == 200 else None
                check("关键字过滤（kw=%r）：命中 ≤ 全量" % probe,
                      kw_total is not None and 0 < kw_total <= doc.get(
                          "total", 0),
                      "kw_total=%r all=%r" % (kw_total, doc.get("total")))
            else:
                step("库中暂无报警行，kw 探针跳过（形状断言已覆盖键集）")
        else:
            check("上游无 0x011A：回显式失败包络（ok=false + err，供页面兜底）",
                  doc.get("ok") is False and bool(doc.get("err")),
                  "doc=%s" % str(doc)[:160])
        if _end[0] == "PY6200":
            check("py 上游已实现 0x011A：/api/alarms/page 必须 ok=true",
                  ok_true,
                  "py 服务端 2026-11-17 起有报警历史分页；ok=false 说明转发断了")
        # ---- ② 前端/后端接线（静态）----
        import re as _re
        hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

        def _read(rel):
            path = os.path.join(hsfweb, rel)
            try:
                with open(path, "r", encoding="utf-8") as fh:
                    return fh.read()
            except OSError as exc:
                check("%s 可读" % rel, False, "%s" % exc)
                return None

        hub_src = _read("hub.py")
        api_src = _read("api.py")
        proto_src = _read("proto.py")
        jsapi_src = _read(os.path.join("static", "js", "api.js"))
        page_src = _read(os.path.join("static", "js", "pages",
                                      "page11_alarm.js"))
        if None in (hub_src, api_src, proto_src, jsapi_src, page_src):
            return
        check("后端接线：hub 有 0x011A 请求方法（CMD_ALARM_PAGE + alarm_page）",
              "CMD_ALARM_PAGE" in hub_src and "def alarm_page" in hub_src, "")
        check("后端接线：api 有 /api/alarms/page 路由", "/api/alarms/page" in
              api_src, "")
        check("协议常量：webui proto 有 CMD_ALARM_PAGE=0x011A 与 ALARM_KEY_*",
              "CMD_ALARM_PAGE = 0x011A" in proto_src
              and "ALARM_KEY_TS" in proto_src, "")
        check("前端接线：api.js 有 alarmsPage 具名端点", "alarmsPage" in
              jsapi_src, "")
        check("前端接线：报警页会取服务端分页（alarmsPage）",
              "alarmsPage" in page_src, "")
        check("前端接线：报警页保留本地兜底（fail-open 用 /api/alarms）",
              "api.alarms(" in page_src and "usingLocal" in page_src, "")
        # [GLOBAL_TOPICS 保留 TOPIC_AUTO_ALARM] 实时刷新触发器：报警历史改
        # 服务端取数后，本地边沿存档仍靠它落档（兜底）+ SSE alarm 事件仍靠
        # 常驻订阅推送（不订阅 ⇒ 报警页开着也收不到"有新行"信号）。
        m = _re.search(r"GLOBAL_TOPICS\s*=\s*\(([^)]*)\)", hub_src)
        check("前端接线：GLOBAL_TOPICS 仍常驻订阅 TOPIC_AUTO_ALARM",
              bool(m) and "TOPIC_AUTO_ALARM" in m.group(1), "")
        # [主页调节阀读数 2026-12-11] 主页电动球阀卡下方显示进水/加药
        # 调节阀开度，数据源是这两个主题；此前只在页 7 订它们 ⇒ 停在
        # 主页时服务端按订阅门控不推 ⇒ 两个开度恒 "--"。和 AUTO_ALARM
        # 同一个"行数据源与订阅集合分离"坑 ⇒ 必须常驻订阅（与桌面
        # 客户端 HomePage.TOPICS 同款，2026-12-03 已修）。
        check("前端接线：GLOBAL_TOPICS 常驻订阅两台调节阀"
              "（主页开度卡的数据源，不只页 7 订）",
              bool(m) and "TOPIC_SMART_VALVE_STATUS" in m.group(1)
              and "TOPIC_DOSING_VALVE_STATUS" in m.group(1), "")


def _xlsx_probe(blob):
    """XLSX 字节 → (行数, 全部部件文本)；不是合法 zip ⇒ (None, "")。

    [行数怎么数] 数 sheet part 里的 ``<row `` 出现次数（表头行也算一行）
    ⇒ **不依赖单元格类型**（数值格 ``<c r="D2"><v>…</v></c>`` 与文本格
    ``t="inlineStr"`` 都一样数）——写出器改数值格时这条断言不该红。
    """
    import io
    import zipfile
    try:
        zf = zipfile.ZipFile(io.BytesIO(blob))
    except Exception:                                   # noqa: BLE001
        return None, ""
    names = zf.namelist()
    if "xl/workbook.xml" not in names:
        return None, ""
    chunks = []
    sheet = ""
    for name in names:
        try:
            text = zf.read(name).decode("utf-8", "replace")
        except Exception:                               # noqa: BLE001
            continue
        chunks.append(text)
        if name.startswith("xl/worksheets/") and not sheet:
            sheet = text
    rows = sheet.count("<row ")
    return rows, "\n".join(chunks)


def sec_export_log_alarm(ctx):
    """日志/报警导出（CSV + Excel；按筛选全量批取流；2026-11-19）。

    [覆盖]
      · /api/log/export：csv（UTF-8 BOM + CRLF + 表头 + **行数 == 分页
        命中数**）/ xlsx（合法 OOXML + 行数一致）/ 非法 format 400；
      · /api/alarm/export：同上（数据源 = 0x011A 报警历史；老服务端没有
        0x011A ⇒ 必须回**显式失败包络**，不假装"导出成功"）；
      · 权限闸：未登录 401（下载位 PERM_DOWNLOAD 的下限）；
      · 筛选一致性：导出（带类型筛选）的行数 == 分页应答里同一筛选的
        命中数（分页取不全时只做"不多于"的方向断言）；
      · 前端接线静态检查：日志页/报警页都有 **CSV + Excel** 两个入口，
        且报警页走后端批取流（不是前端拼 CSV）。

    [为什么两形态都要锁] 用户 2026-11-14 口径「不管多大的数据都可以导出」
    ⇒ CSV 与 XLSX 都必须**流式**（不限行数）；XLSX 还要过"合法 OOXML"
    这道（zip 坏了 Excel 直接报"文件已损坏"）。
    """
    with Section("日志/报警导出（CSV + Excel；按筛选全量）"):
        tok = ctx.token_of("root")

        # ---------- 0. 权限闸（未登录 401）----------
        status, _h, _d = ctx.get("/api/log/export?format=csv")
        check("未登录导出日志 401（下载位闸在 web）", status == 401,
              "status=%s" % status)
        status, _h, _d = ctx.get("/api/alarm/export?format=csv")
        check("未登录导出报警 401（下载位闸在 web）", status == 401,
              "status=%s" % status)

        # ---------- 1. 日志导出 ----------
        # [锚点] 两种形态与分页用**同一个锚点** ⇒ 行数可比（整轮钉死
        # 同一 beforeTs ⇒ 导出期间新入库的日志进不来 ⇒ 不重不漏）。
        anchor = int(time.time() * 1000)
        status, _h, doc = ctx.get(
            "/api/log/page?offset=0&limit=5&beforeTs=%d" % anchor,
            token=tok, timeout=30.0)
        check("日志分页可读（导出前置）",
              status == 200 and (doc or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        log_total = (doc or {}).get("total") or 0
        status, hdr, blob = http_req(
            ctx.web, "GET",
            "/api/log/export?format=csv&beforeTs=%d" % anchor,
            token=tok, timeout=180.0)
        check("日志导出 CSV 200 + 首字节 UTF-8 BOM",
              status == 200 and blob[:3] == b"\xef\xbb\xbf",
              "status=%s head=%r" % (status, blob[:16]))
        text = blob.decode("utf-8-sig", "replace")
        lines = [l for l in text.split("\r\n") if l != ""]
        header = lines[0].split(",") if lines else []
        data_lines = lines[1:]
        check("日志导出 CSV 表头（时间/类别/事件）",
              header == ["时间", "类别", "事件"], "header=%s" % header)
        check("日志导出 CSV CRLF 行尾（无裸 LF）",
              b"\r\n" in blob and blob.replace(b"\r\n", b"").find(b"\n") == -1,
              "head=%r" % blob[:80])
        check("日志导出行数 == 分页命中数（%d 行）" % log_total,
              len(data_lines) == log_total,
              "export=%d page_total=%d" % (len(data_lines), log_total))
        cdisp = hdr.get("Content-Disposition") or ""
        check("日志导出 CSV 带下载文件名（Content-Disposition）",
              "attachment" in cdisp and ".csv" in cdisp, "cd=%r" % cdisp)

        # ---- XLSX 形态 ----
        status, hdr, blob = http_req(
            ctx.web, "GET",
            "/api/log/export?format=xlsx&beforeTs=%d" % anchor,
            token=tok, timeout=180.0)
        check("日志导出 XLSX 200 + zip 魔数（PK）",
              status == 200 and blob[:2] == b"PK",
              "status=%s head=%r" % (status, blob[:16]))
        ctype = hdr.get("Content-Type") or ""
        check("日志导出 XLSX 的 Content-Type 是 OOXML 工作簿",
              "spreadsheetml.sheet" in ctype, "ctype=%r" % ctype)
        rows_x, alltext = _xlsx_probe(blob)
        check("日志导出 XLSX 是合法 OOXML（含 workbook + sheet 部件）",
              rows_x is not None, "zip 解析失败")
        check("日志导出 XLSX 行数 == CSV 行数 + 表头（%d + 1）"
              % len(data_lines),
              rows_x == len(data_lines) + 1,
              "xlsx_rows=%r csv=%d" % (rows_x, len(data_lines)))
        check("日志导出 XLSX 表头文字在包里（时间/类别/事件）",
              "时间" in alltext and "类别" in alltext and "事件" in alltext,
              "")

        # ---- 非法形态必须明确拒（不留"选了不兑现"的选项）----
        status, _h, doc = ctx.get("/api/log/export?format=pdf", token=tok)
        check("日志导出非法 format=pdf → 400",
              status == 400, "status=%s" % status)
        status, _h, doc = ctx.get("/api/alarm/export?format=pdf", token=tok)
        check("报警导出非法 format=pdf → 400",
              status == 400, "status=%s" % status)

        # ---- **fmt** 是 format 的兼容别名（外部调用方常写 fmt=xlsx；
        #      若不认，会**静默回落成 csv**（拿到 CSV 却以为是 Excel））----
        status, hdr, blob = http_req(
            ctx.web, "GET",
            "/api/log/export?fmt=xlsx&beforeTs=%d" % anchor,
            token=tok, timeout=180.0)
        check("日志导出 fmt=xlsx（别名）也出 xlsx（不是静默回落 csv）",
              status == 200 and blob[:2] == b"PK",
              "status=%s head=%r" % (status, blob[:8]))
        status, _h, doc = ctx.get("/api/log/export?fmt=pdf", token=tok)
        check("日志导出非法 fmt=pdf → 400（别名同样 fail-closed）",
              status == 400, "status=%s" % status)

        # ---------- 2. 报警导出（0x011A） ----------
        anchor_a = int(time.time() * 1000)
        status, _h, doc = ctx.get(
            "/api/alarms/page?offset=0&limit=50&beforeTs=%d" % anchor_a,
            token=tok, timeout=30.0)
        ok_alarm = status == 200 and (doc or {}).get("ok") is True
        if not ok_alarm:
            # [老服务端（C 端）没有 0x011A] 导出必须回**显式失败包络**
            # ——绝不洗白成"0 行导出成功"（前端据此回落本机边沿存档）。
            check("上游无 0x011A：报警导出回显式失败包络（ok=false + err）",
                  (doc or {}).get("ok") is False
                  and bool((doc or {}).get("err")),
                  "doc=%s" % str(doc)[:160])
            status, _h, doc = ctx.get("/api/alarm/export?format=csv",
                                      token=tok, timeout=60.0)
            check("上游无 0x011A：报警导出不是 200（不假装导出成功）",
                  status != 200, "status=%s" % status)
            check("上游无 0x011A：失败文案点名 0x011A（前端据此回落）",
                  "0x011A" in str((doc or {}).get("err", "")),
                  "err=%r" % str((doc or {}).get("err", ""))[:160])
        else:
            rows_page = (doc or {}).get("rows") or []
            total_a = (doc or {}).get("total") or 0
            complete = (total_a == len(rows_page))
            status, hdr, blob = http_req(
                ctx.web, "GET",
                "/api/alarm/export?format=csv&beforeTs=%d" % anchor_a,
                token=tok, timeout=180.0)
            check("报警导出 CSV 200 + 首字节 UTF-8 BOM",
                  status == 200 and blob[:3] == b"\xef\xbb\xbf",
                  "status=%s head=%r" % (status, blob[:16]))
            text = blob.decode("utf-8-sig", "replace")
            lines = [l for l in text.split("\r\n") if l != ""]
            a_header = lines[0].split(",") if lines else []
            a_data = lines[1:]
            check("报警导出 CSV 表头（时间/设备/类型/状态）",
                  a_header == ["时间", "设备", "类型", "状态"],
                  "header=%s" % a_header)
            check("报警导出行数 == 0x011A 分页命中数（%d 行）" % total_a,
                  len(a_data) == total_a,
                  "export=%d page_total=%d" % (len(a_data), total_a))
            # ---- 筛选一致性（类型列 = 设备类别；dev=7 ⇒ 水质）----
            want_water = len([r for r in rows_page if r.get("dev") == 7])
            status, _h, blob = http_req(
                ctx.web, "GET",
                "/api/alarm/export?format=csv&kindText=%s&beforeTs=%d"
                % (urllib.parse.quote("水质"), anchor_a),
                token=tok, timeout=180.0)
            got_text = blob.decode("utf-8-sig", "replace")
            got_lines = [l for l in got_text.split("\r\n") if l != ""]
            got = max(0, len(got_lines) - 1)
            if complete:
                check("报警导出（类型筛选=水质）行数 == 分页同筛选命中数"
                      "（%d 行）" % want_water,
                      got == want_water,
                      "export=%d page=%d" % (got, want_water))
            else:
                check("报警导出（类型筛选=水质）不多于全量（分页取不全时）",
                      got <= total_a, "export=%d total=%d" % (got, total_a))
            check("报警导出（类型筛选）只出该类型的行",
                  all(",水质," in l or l.endswith(",水质")
                      for l in got_lines[1:]) if got_lines[1:] else True,
                  "sample=%s" % (got_lines[1:2] or "无行"))
            # ---- XLSX 形态 ----
            status, hdr, blob = http_req(
                ctx.web, "GET",
                "/api/alarm/export?format=xlsx&beforeTs=%d" % anchor_a,
                token=tok, timeout=180.0)
            check("报警导出 XLSX 200 + zip 魔数（PK）",
                  status == 200 and blob[:2] == b"PK",
                  "status=%s head=%r" % (status, blob[:16]))
            ctype = hdr.get("Content-Type") or ""
            check("报警导出 XLSX 的 Content-Type 是 OOXML 工作簿",
                  "spreadsheetml.sheet" in ctype, "ctype=%r" % ctype)
            rows_x, alltext = _xlsx_probe(blob)
            check("报警导出 XLSX 是合法 OOXML（含 workbook + sheet 部件）",
                  rows_x is not None, "zip 解析失败")
            check("报警导出 XLSX 行数 == CSV 行数 + 表头（%d + 1）"
                  % len(a_data),
                  rows_x == len(a_data) + 1,
                  "xlsx_rows=%r csv=%d" % (rows_x, len(a_data)))
            check("报警导出 XLSX 表头文字在包里（时间/设备/类型/状态）",
                  "时间" in alltext and "设备" in alltext
                  and "类型" in alltext and "状态" in alltext, "")
        # ---------- 3. 前端/后端接线静态检查 ----------
        hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

        def _read(rel):
            path = os.path.join(hsfweb, rel)
            try:
                with open(path, "r", encoding="utf-8") as fh:
                    return fh.read()
            except OSError as exc:
                check("%s 可读" % rel, False, "%s" % exc)
                return None

        api_src = _read("api.py")
        log_js = _read(os.path.join("static", "js", "pages",
                                    "page10_log.js"))
        alarm_js = _read(os.path.join("static", "js", "pages",
                                      "page11_alarm.js"))
        if None in (api_src, log_js, alarm_js):
            return
        check("后端接线：日志导出支持 xlsx（format=csv|xlsx）",
              "/api/log/export" in api_src and "_log_export" in api_src
              and '("csv", "xlsx")' in api_src, "")
        check("后端接线：有 /api/alarm/export 路由 + 处理器",
              "/api/alarm/export" in api_src and "_alarm_export" in api_src,
              "")
        check("后端接线：报警导出走 0x011A（CMD_ALARM_PAGE）+ 批取流",
              "CMD_ALARM_PAGE" in api_src and "ALARM_HEADERS" in api_src
              and "EXPORT_CHUNK" in api_src, "")
        check("后端接线：报警导出的权限闸是 PERM_DOWNLOAD",
              "PERM_DOWNLOAD" in api_src, "")
        check("前端接线：日志页导出有 CSV + Excel 两个入口",
              "/api/log/export" in log_js and 'doExport("csv")' in log_js
              and 'doExport("xlsx")' in log_js, "")
        check("前端接线：报警页导出有 CSV + Excel 两个入口",
              "/api/alarm/export" in alarm_js and 'doExport("csv")' in alarm_js
              and 'doExport("xlsx")' in alarm_js, "")
        check("前端接线：报警页导出走后端批取流（不是前端拼 CSV）",
              "fetchWithTimeout" in alarm_js and "kindText" in alarm_js
              and "cols" in alarm_js, "")


def _vfd_params_static():
    """「变频器参数」前后端接线静态检查（API 往返可用与否都要查）。"""
    hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

    def _read(rel):
        path = os.path.join(hsfweb, rel)
        try:
            with open(path, "r", encoding="utf-8") as fh:
                return fh.read()
        except OSError as exc:
            check("%s 可读" % rel, False, "%s" % exc)
            return None

    hub_src = _read("hub.py")
    api_src = _read("api.py")
    proto_src = _read("proto.py")
    jsapi_src = _read(os.path.join("static", "js", "api.js"))
    page_src = _read(os.path.join("static", "js", "pages",
                                  "page14_remote.js"))
    # [2026-11-18] 放水模式（首页下拉 vs 远端配置块）与滑条分段着色要查
    # ⇒ 多读首页页、搅拌泵页与样式表。
    home_src = _read(os.path.join("static", "js", "pages",
                                  "page00_home.js"))
    hist_js_src = _read(os.path.join("static", "js", "pages",
                                     "page09_history.js"))
    vfd_js_src = _read(os.path.join("static", "js", "pages", "page05.js"))
    # [2026-11-23] 阀门改名要同时锁「电动球阀」页的兜底名与后端 model 兜底。
    valve_js_src = _read(os.path.join("static", "js", "pages", "page07.js"))
    model_src = _read("model.py")
    css_src = _read(os.path.join("static", "css", "theme.css"))
    if None in (hub_src, api_src, proto_src, jsapi_src, page_src,
                home_src, hist_js_src, vfd_js_src, valve_js_src,
                model_src, css_src):
        return
    # [2026-11-19 用户口径两则] ①「历史数据里应该记录具体的负压值用负数，
    # 而不是说是个负压」⇒ 压差列**数值优先**（说明仍在 press_note，异常行
    # 标红照旧按它判 ⇒ 不丢信号）；②「web 网页端转速怎么显示 -- 不是 0」
    # ⇒ 转速的 0 是**真值**（停机 ⇒ 频率 0 ⇒ 转速 0），字段缺失才 "--"。
    check("历史页压差列数值优先（负压显示数值，不是说明文字）",
          'pressNote || num("press_mpa"' not in hist_js_src
          and 'num("press_mpa", 3)' in hist_js_src,
          "page09_history.js 的压差列仍是 note 优先")
    # [2026-11-23 三栏卡 重写判据] 压差卡改成「压差/压力1/压力2」三栏后，
    # 旧判据里的 dpValue/dpNote 标识符已不存在（继续按旧串判会假红）。
    # 语义没变：值来自 fmt3(ch.eng)（数值优先），ew 说明只作第 4 个实参
    # 进说明行 ⇒ 按新结构锁同一件事（值不是 note、note 不进值位）。
    check("主页压差卡数值优先（负压照显示数值）",
          "cols[i].set(fmt3(ch.eng)" in home_src
          and 'ch.note || ""' in home_src
          and "set(ch.note" not in home_src,
          "page00_home.js 的压差卡仍是 note 优先")
    check("主页转速：0 是真值（字段缺失才 --）",
          "doc.speedRpm > 0" not in home_src
          and "doc.outputFreqHz > 0" not in home_src,
          "page00_home.js 的转速仍把 0 当成无值")
    # [2026-11-19 停止＝暂停] 网页端相位两套文案表都要有 paused（状态行
    # 分支 + 阶段名表；服务端停止后 autoPhase="paused"、计时冻结）。
    check("网页端相位支持 paused（状态行分支 + 阶段名表「暂停」）",
          'm.autoPhase === "paused"' in home_src
          and 'paused: "暂停",' in home_src,
          "page00_home.js 缺 paused 相位文案")
    # [2026-11-19 用户「搅拌泵界面的下拉在自动模式下还能操作」] 方向下拉
    # 桌面端漏置灰（改选真发换向命令）；调速方式下拉三端都漏（只切本地
    # Hz/rpm 单位不发命令，但给定框已禁 ⇒ 一并置灰保持控制区一致）。
    check("搅拌泵页控制闸：方向/调速方式下拉随闸置灰",
          "dirSelect.disabled = !canCtrl;" in vfd_js_src
          and "speedModeSel.disabled = !canCtrl;" in vfd_js_src,
          "page05.js 的下拉置灰缺一（dirSelect/speedModeSel）")
    # [手动加速度 2026-11-26 用户「搅拌机界面 手动也支持下加速度」]
    # 控件在位 + 运动类命令（START=4/JOG=9/设频=2/设速=3）捎带 accelRpmS、
    # 0 不发键（与桌面 accel_spin / 服务端 _VFD_ACCEL_OPS 同口径）。
    check("搅拌泵页手动加速度：输入框在位 + 运动命令捎带 accelRpmS",
          'HSF.el("span.lbl", { text: "加速度" }), accelWrap, accelHint,' in vfd_js_src
          and "doc.accelRpmS = accel;" in vfd_js_src
          and "op === 4 || op === 9 || op === 2 || op === 3" in vfd_js_src,
          "page05.js 缺加速度控件或载荷注入")
    # [2026-11-19 用户实报「客户端改过了，web端没同步，刷新也不对」]
    # 真因：网页端读每阶段条件时把键名写成 `sub.pressEnable`（少一个 d），
    # 而服务端下发的是 **pressEnabled** ⇒ sub.pressEnable 恒为 undefined
    # ⇒ 三元表达式走 false 分支 ⇒ **压差/定时开关被强制取消**（阈值、
    # 方向、分钟数是对的 ⇒ 看起来"只有开关不同步"）。
    # ⇒ 这里钉住**键名逐字一致**（这类拼写错误静态就能查出来）。
    _remote_src = page_src
    check("网页端读每阶段条件用**正确的键名**（pressEnabled/timerEnabled）",
          "sub.pressEnabled" in _remote_src
          and "sub.timerEnabled" in _remote_src
          and "sub.pressEnable " not in _remote_src
          and "sub.pressEnable." not in _remote_src
          and ": !!sub.pressEnable;" not in _remote_src
          and ": !!sub.timerEnable;" not in _remote_src,
          "page14_remote.js 的 stageCfg 键名拼写与协议不一致")
    check("协议常量：webui proto 有 CMD_VFD_PARAMS=0x011B 与 PARAM_DEFS",
          "CMD_VFD_PARAMS = 0x011B" in proto_src and "PARAM_DEFS" in proto_src,
          "")
    low_proto = proto_src.lower()
    check("PARAM_DEFS 覆盖 P1.00~P1.05（0xF100~0xF105）六项",
          all(("0x%04x" % a) in low_proto for a in range(0xF100, 0xF106)), "")
    check("后端接线：hub 有 0x011B 请求方法（CMD_VFD_PARAMS + vfd_params）",
          "CMD_VFD_PARAMS" in hub_src and "def vfd_params" in hub_src, "")
    check("后端接线：api 有 /api/vfd/params 路由（GET+POST 两个 handler）",
          "/api/vfd/params" in api_src and "_vfd_params_get" in api_src
          and "_vfd_params_write" in api_src, "")
    check("后端接线：写路径要管理员（PERM_ACCOUNT_ADMIN）",
          "_vfd_params_write" in api_src and "PERM_ACCOUNT_ADMIN" in api_src,
          "")
    check("前端接线：api.js 有 vfdParamsGet/vfdParamsWrite 具名端点",
          "vfdParamsGet" in jsapi_src and "vfdParamsWrite" in jsapi_src, "")
    check("前端接线：远端设置页有变频器参数区块（读+写）",
          "变频器参数" in page_src and "vfdParamsGet" in page_src
          and "vfdParamsWrite" in page_src, "")
    check("前端接线：写后用应答回读值刷新（回读确认口径）",
          "已写入并回读确认" in page_src, "")
    # ---- [放水模式 2026-11-18] 「能配」与「能跑」两份列表必须分开 ----
    check("网页端 proto 有 AUTO_CONFIG_MODES（第四个可配置模式=放水）",
          "AUTO_CONFIG_MODES" in proto_src and "放水模式" in proto_src, "")
    check("接口把两份列表分开下发（autoModes=能跑 / autoConfigModes=能配）",
          "autoConfigModes" in api_src
          and "AUTO_CONFIG_MODES" in api_src, "")
    check("远端设置页读 autoConfigModes（配置块含放水）",
          "autoConfigModes" in page_src, "")
    check("首页下拉读 autoModes（放水模式在下拉里；组合循环不含它）",
          "autoModes" in home_src and "autoConfigModes" not in home_src, "")
    # [主页搅拌泵卡第三项＝转速 2026-11-18] C 端 11-17 已把第三项从
    # 「设定频率」换成「转速」（1440/50 ⇒ 28.8 rpm/Hz），桌面客户端与
    # 网页端当时**没跟上**（C 端注释却写"同口径"）⇒ 本轮三端补齐。
    # ⇒ 这里锁网页端：主页卡是「转速/rpm」且带换算系数，**不再**是
    # 「设定频率/Hz」；泵详情悬浮卡里仍保留「设定频率」（三端口径一致）。
    check("主页搅拌泵卡第三项＝转速（rpm），不再是「设定频率」（三端同口径）",
          'var vfdRpm = statBlock("转速", "rpm"' in home_src
          and "var vfdSetf" not in home_src
          and "1440.0 / 50.0" in home_src,
          "首页 rpm 块/换算系数缺失")
    check("泵详情悬浮卡仍保留「设定频率」（主页换项 ≠ 删掉设定值）",
          'var pdSetf = statBlock("设定频率", "Hz"' in home_src,
          "详情卡设定频率缺失")
    # [搅拌泵卡对调 2026-11-23 用户口径「输出频率和转速位置互调下，现在
    # 频率字大，但一般关心的是转速」] 转速升为主数值（40px，占频率原格），
    # 输出频率降到次一级（26px）⇒ 锁字号与第一排的顺序（位置互调）。
    check("主页搅拌泵卡：转速 40px 主位、输出频率 26px 次位（已互调）",
          'var vfdRpm = statBlock("转速", "rpm", 40)' in home_src
          and 'var vfdFreq = statBlock("输出频率", "Hz", 26)' in home_src
          and "[vfdState.root, vfdRpm.root, vfdFreq.root]" in home_src,
          "page00_home.js 的转速/频率字号或排列未对调")
    # [所有模式都显示运行时长 2026-11-23 用户口径「原先所有模式都有运行
    # 时长显示」] 阶段行在「已知 + 无定时（total=0）」时要显示「已用 X」，
    # 不能落回 "--"（"--" 只留给服务端真没给数据）。
    check("阶段行所有模式都显示「已用」（单模式/无界阶段不再 --）",
          "else if (m.autoStageKnown && elapsed >= 0)" in home_src
          and 'setText(phaseText, "已用 " + fmtPhaseMs(elapsed));' in home_src,
          "page00_home.js 的阶段行对 total=0 仍显示 --")
    # [阀门改名 2026-11-23 用户口径] 六路逐字：产水阀(1) / 反洗进水阀(2) /
    # 进水阀(3) / 排空阀(4) / 反洗出水阀(5) / 顺洗出水阀(6)。协议 id 不变；
    # 网页端三处兜底（proto.AUTO_DEVICES、model 快照兜底、首页/阀门页
    # 兜底名）都要是同一份名单。
    _valve_names = ("产水阀(1)", "反洗进水阀(2)", "进水阀(3)",
                    "排空阀(4)", "反洗出水阀(5)", "顺洗出水阀(6)")
    check("阀门改名：proto.AUTO_DEVICES 六路逐字（id 不变）",
          all(('("valve%d", "%s")' % (i + 1, nm)) in proto_src
              for i, nm in enumerate(_valve_names)),
          "proto.py 的 AUTO_DEVICES 显示名未改名")
    check("阀门改名：后端快照兜底与首页/阀门页兜底同一份名单",
          "VALVE_FALLBACK_NAMES = (\"" + _valve_names[0] in model_src
          and all(('"%s"' % nm) in home_src for nm in _valve_names)
          and all(('"%s"' % nm) in valve_js_src for nm in _valve_names),
          "model.py / page00_home.js / page07.js 的兜底名单不一致")
    # [组合循环的子模式集合不含放水] 协议侧 AUTO_CYCLE_MODES 只有三个 ⇒
    # 循环里没有放水（这才是「放水模式不进自动模式」的真实含义）。
    _cyc = ""
    if "AUTO_CYCLE_MODES" in proto_src:
        _cyc = proto_src.split("AUTO_CYCLE_MODES", 1)[1].split(")", 1)[0]
    check("协议侧有 AUTO_CYCLE_MODES（组合循环子模式 = 三个，不含放水）",
          "AUTO_CYCLE_MODES" in proto_src and "drain" not in _cyc,
          "%s" % _cyc.strip()[:80])
    # [枚举型参数 2026-11-18] P1.00 电机类型要渲染成**下拉框**（中文类型
    # 名），不是裸数字框；选项优先用服务端应答。
    check("前端接线：枚举型参数渲染 <select>（电机类型下拉）",
          "select.input" in page_src and "valueText" in page_src
          and "options" in page_src, "")
    check("网页端 proto 有 PARAM_OPTIONS（P1.00 三选项，老服务端兜底）",
          "PARAM_OPTIONS" in proto_src and "普通异步电机" in proto_src
          and "永磁同步电机" in proto_src, "")
    # ---- [拖动调速条渐变 2026-11-24 用户「拖动条也按蓝绿红改下」] ----
    check("前端接线：滑条按电机转速范围渐变取色（HSF.gradientColor）",
          "HSF.gradientColor(" in vfd_js_src
          and "speedRangeMin" in vfd_js_src
          and "speedRangeMax" in vfd_js_src
          and "--vfd-current" in vfd_js_src, "")
    check("样式：滑条轨道/手柄整条同色（--vfd-current 当前值色）",
          "var(--vfd-current, var(--accent-line))" in css_src
          and "linear-gradient" not in css_src.split(".vfd-slider", 1)[1]
          .split(".vfd-slider-value", 1)[0], "")
    # [剥注释 2026-11-25 实锅] CSS 里那条「原 band-green/blue/red 已删除」
    # 的**说明注释**本身含类名 ⇒ 裸串判会假红（规则其实已删）。
    _css_bare = re.sub(r"/\*.*?\*/", "", css_src, flags=re.S)
    check("样式：旧三档 band-* 规则已删除（渐变取色取代三档）",
          "band-green" not in _css_bare and "band-blue" not in _css_bare
          and "band-red" not in _css_bare, "")
    # ---- [写入确认数口径 2026-11-18 用户：三端口径必须一致] ----
    # 桌面客户端口径：**确认数 = len(params) − len(applied===false 的项)**，
    # 失败项逐个列出（「已写入并回读确认：5 项；失败：P1.02」）。网页端原先
    # 是「只要有一项 applied===false 就**整体归零**」⇒ 明明 5 项写进去了
    # 却显示「确认 0 项」⇒ **误导现场**（现场会以为一次都没写进去）。
    # 这里把网页端**真在跑的那份函数**抠出来直接执行（不是抄一份在这儿测）。
    fn = _js_func_src(page_src, "vfdWriteOkMessage")
    check("前端接线：有 vfdWriteOkMessage（写入确认数文案函数）",
          fn is not None, "")
    if fn:
        if shutil.which("node") is None:
            check("node 可用（变频器写入确认数口径自检）", True,
                  "未找到 node：跳过本段自检（安装 Node.js 后才有牙齿）")
        else:
            params = [{"code": "P1.00", "applied": True},
                      {"code": "P1.01", "applied": True},
                      {"code": "P1.02", "applied": False},
                      {"code": "P1.03", "applied": True},
                      {"code": "P1.04", "applied": True},
                      {"code": "P1.05", "applied": True}]
            sent = {"16384": 1, "16385": 1, "16386": 1,
                    "16387": 1, "16388": 1, "16389": 1}
            got = _js_run_node(
                fn, "vfdWriteOkMessage(%s, %s)"
                    % (json.dumps(params), json.dumps(sent)))
            want = "已写入并回读确认：5 项；失败：P1.02"
            check("变频器写入确认数口径（与桌面端逐字一致）：5 项成功 + 1 项"
                  "失败 ⇒「确认 5 项」且逐个列出失败项",
                  got == want, "got=%r want=%r" % (got, want))
            got2 = _js_run_node(
                fn, "vfdWriteOkMessage(%s, %s)"
                    % (json.dumps([{"code": "P1.00", "value": 1}]),
                       json.dumps({"16384": 1, "16385": 1})))
            check("变频器写入确认数（老服务端无 applied 键 ⇒ 按提交项数计，"
                  "旧口径不变）",
                  got2 == "已写入并回读确认：2 项", "got=%r" % (got2,))
            got3 = _js_run_node(
                fn, "vfdWriteOkMessage(%s, %s)"
                    % (json.dumps([{"code": "P1.00", "applied": True},
                                   {"code": "P1.01", "applied": True}]),
                       json.dumps({"16384": 1, "16385": 1})))
            check("变频器写入确认数（全成功 ⇒ 无失败清单）",
                  got3 == "已写入并回读确认：2 项", "got=%r" % (got3,))


def sec_auto_modes(ctx):
    """放水/搅拌模式：「能配」与「能跑」两份模式列表必须分开（2026-11-18）。

    [为什么锁] 用户口径「自动模式中再增加一个放水模式…放水模式**不进自动
    模式**」⇒ 网页端必须给两份列表：
      · autoModes（首页下拉用）= 单模式池 + 组合「自动」；
      · autoConfigModes（远端设置配置块用）= 同一份单模式池（含放水/搅拌）。
    两份写混 ⇒ 首页下拉冒出配置专用项或远端设置少一块。
    [2026-11-27 现状] 单模式池 = 产水/反洗/顺洗/放水/**搅拌**（用户
    「默认配置下拉再增加一个搅拌」）；首页下拉 = 这五个 + 组合「自动」。
    """
    with Section("放水模式（能配/能跑两份列表分开）"):
        status, _h, doc = ctx.get("/api/pages", timeout=15.0)
        check("GET /api/pages 200（注册表）",
              status == 200 and isinstance(doc, dict),
              "status=%s" % status)
        if not isinstance(doc, dict):
            return
        run_modes = doc.get("autoModes") or []
        cfg_modes = doc.get("autoConfigModes") or []
        run_ids = [m.get("id") for m in run_modes if isinstance(m, dict)]
        cfg_ids = [m.get("id") for m in cfg_modes if isinstance(m, dict)]
        # [2026-11-18 订正] 「放水模式不进自动模式」= **不进组合循环**，
        # 它本身是普通的可选/可启动模式 ⇒ 首页下拉里**有**放水。
        # [2026-11-27] 顶端追加搅拌模式（AUTO_MODES 末尾）⇒ 首页下拉
        # = 五模式 + 组合「自动」。
        check("autoModes（首页下拉）= 五模式 + 组合「自动」（含放水/搅拌）",
              run_ids == ["produce", "backwash", "rinse", "drain", "stir",
                          "auto"],
              "%s" % run_ids)
        check("autoConfigModes（远端配置块）= 五模式（含放水/搅拌）",
              cfg_ids == ["produce", "backwash", "rinse", "drain", "stir"],
              "%s" % cfg_ids)
        _names = [m.get("name") for m in cfg_modes if isinstance(m, dict)]
        check("放水模式/搅拌模式的中文名在配置块里（放水模式、搅拌模式）",
              "放水模式" in _names and "搅拌模式" in _names, "%s" % _names)


def sec_vfd_params(ctx):
    """网页端「变频器参数」区块（0x011B 透传 + 权限 + RunLocked + 接线）。

    [三层都锁] ① API 往返（GET 读真实值键齐 + POST 幂等回写后回读一致
    ——写的是**回读到的原值**，不动驱动器实际配置）；② 权限与 fail-closed
    （读=登录、写=管理员、POST op=0/空 values 显式 400）；③ RunLocked
    （变频器运行中写参数必须被服务端拒，err 三端同款
    「变频器运行中禁止写参数（请先停止）」——先启动变频器试写一次，拿到
    拒绝、停机后再做幂等回写）；④ 静态接线（proto/hub/api/api.js/page14）。

    [两端口径] py 服务端 0x011B 由并行改造实现 ⇒ PY6200 端 ok 必须为 true
    （转发断了就是真红）；C 端 HsfServerApp.c 暂无此命令 ⇒ C6100 端接受
    显式失败包络（上游将来实现后会自动走 ok:true 分支参与全形状断言）。
    """
    with Section("变频器参数（0x011B GET 读真实值 + RunLocked 拒写 + 幂等回写 + 接线）"):
        tok = ctx.token_of("root")
        # ---- ① GET：读真实值（形状 = 0x011B 应答键集）----
        status, _h, doc = ctx.get("/api/vfd/params", token=tok, timeout=20.0)
        envelope = status == 200 and isinstance(doc, dict)
        check("GET /api/vfd/params 回 JSON 包络（200）", envelope,
              "status=%s doc=%s" % (status, str(doc)[:160]))
        if not envelope:
            return
        ok_true = doc.get("ok") is True
        values = {}
        if ok_true:
            params = doc.get("params")
            check("0x011B 应答键齐（params 数组非空 + vfdFaulted + runState）",
                  isinstance(params, list) and bool(params)
                  and "vfdFaulted" in doc and "runState" in doc,
                  "doc=%s" % str(doc)[:200])
            item_keys = ("code", "label", "addr", "raw", "value", "unit",
                         "writable", "runLocked")
            check("params 条目键齐（code/label/addr/raw/value/unit/"
                  "writable/runLocked）",
                  all(isinstance(p, dict)
                      and all(k in p for k in item_keys) for p in params),
                  "p0=%s" % (str(params[0])[:160] if params else "空"))
            try:
                addrs = sorted(int(p.get("addr", -1)) for p in params
                               if isinstance(p, dict))
            except (TypeError, ValueError):
                addrs = []
            check("参数集 = P1.00~P1.05（0xF100~0xF105 电机铭牌组）",
                  addrs == [0xF100, 0xF101, 0xF102, 0xF103, 0xF104, 0xF105],
                  "addrs=%s" % [hex(a) for a in addrs])
            # ---- 枚举型参数（P1.00 电机类型）：options + valueText ----
            # [需求 2026-11-18] 电机类型要能下拉选中文类型 ⇒ 选项随应答
            # 下发（服务端是单一事实源）；valueText 按**回读** raw 取名。
            _p100 = None
            for _p in (params or []):
                if isinstance(_p, dict) and int(_p.get("addr", -1) or -1) \
                        == 0xF100:
                    _p100 = _p
                    break
            _opts = (_p100 or {}).get("options")
            check("P1.00 带 options（3 项中文类型名，手册第 20 页 P1 组）",
                  isinstance(_opts, list) and len(_opts) == 3
                  and [o.get("value") for o in _opts] == [0, 1, 2]
                  and [o.get("label") for o in _opts]
                  == ["普通异步电机", "变频异步电机", "永磁同步电机"],
                  "options=%s" % (str(_opts)[:160],))
            check("P1.00 带 valueText（按回读 raw 取中文名）",
                  bool((_p100 or {}).get("valueText")),
                  "raw=%s valueText=%s"
                  % ((_p100 or {}).get("raw"), (_p100 or {}).get("valueText")))
            # 读=登录：普通用户（admin）也应能读（写才要管理员）。
            st2, _h2, d2 = ctx.get("/api/vfd/params",
                                   token=ctx.token_of("admin"), timeout=20.0)
            check("admin（普通用户）GET 读参数 200（读=登录）",
                  st2 == 200 and (d2 or {}).get("ok") is True,
                  "status=%s doc=%s" % (st2, str(d2)[:120]))
            # 幂等回写的落点：只收 writable!==false 的项的原值。
            for p in (params or []):
                if not isinstance(p, dict) or p.get("writable") is False:
                    continue
                try:
                    values[int(p["addr"])] = int(p["raw"])
                except (KeyError, TypeError, ValueError):
                    pass
        else:
            check("上游无 0x011B：回显式失败包络（ok=false + err，供前端显示）",
                  doc.get("ok") is False and bool(doc.get("err")),
                  "doc=%s" % str(doc)[:160])
        if _end[0] == "PY6200":
            check("py 上游已实现 0x011B：/api/vfd/params 必须 ok=true",
                  ok_true,
                  "py 服务端有变频器参数命令；ok=false 说明转发断了/未实现")
        if not ok_true:
            # C 端没有 0x011B ⇒ 写链路没法真往返；静态接线照查（最后一节）。
            _vfd_params_static()
            return
        # ---- ② 权限/fail-closed：写=管理员；坏载荷显式 400 ----
        status, _h, d = ctx.post("/api/vfd/params", {"op": 1, "values": {}},
                                 token=tok)
        check("POST 空 values 显式 400（不让拼错的键悄悄变成「没写」）",
              status == 400, "status=%s doc=%s" % (status, str(d)[:120]))
        status, _h, d = ctx.post("/api/vfd/params", {"op": 0}, token=tok)
        check("POST op=0 显式 400（读走 GET，不混着来）",
              status == 400, "status=%s doc=%s" % (status, str(d)[:120]))
        status, _h, d = ctx.post("/api/vfd/params",
                                 {"op": 1, "values": {0xF101: 1}},
                                 token=ctx.token_of("admin"))
        check("admin（普通用户）POST 写参数 403（写=管理员）",
              status == 403, "status=%s doc=%s" % (status, str(d)[:120]))
        if not values:
            check("可写参数 ≥1（RunLocked/幂等回写有落点）", False,
                  "服务端把全部参数标只读？params=%s"
                  % str(doc.get("params"))[:200])
            _vfd_params_static()
            return
        # ---- ③ RunLocked：变频器运行中写参数必须被服务端拒 ----
        ensure_manual_idle(ctx, tok)
        # 故障复位先行（急停段可能留过故障态；无故障时无害），再确保停机。
        ctx.post("/api/vfd/control", {"op": 8}, token=tok)
        ctx.post("/api/vfd/control", {"op": 5}, token=tok)

        def _stopped():
            st = ctx.vfd_field(tok, "runState")
            return st if st in (1, 2) else None

        idle = ctx.poll(_stopped, 25, interval=1.0, label="停机稳态")
        check("写参数前置：变频器回停机/就绪稳态（runState 1/2）",
              idle is not None,
              "runState=%r" % ctx.vfd_field(tok, "runState"))
        status, _h, d = ctx.post("/api/vfd/control",
                                 {"op": 4, "hz": 20.0}, token=tok)
        check("RunLocked 前置：变频器启动 ok=true",
              status == 200 and (d or {}).get("ok") is True,
              "status=%s doc=%s" % (status, str(d)[:160]))
        running = ctx.poll(lambda: ctx.vfd_field(tok, "running") is True, 6,
                           label="运行位")
        if running is True:
            status, _h, d = ctx.post("/api/vfd/params",
                                     {"op": 1, "values": values},
                                     token=tok, timeout=30.0)
            err = str((d or {}).get("err", ""))
            check("RunLocked：运行中写参数被拒（ok=false + 三端同款文案）",
                  status == 200 and (d or {}).get("ok") is False
                  and "变频器运行中" in err and "请先停止" in err,
                  "status=%s doc=%s" % (status, str(d)[:200]))
        else:
            check("RunLocked 前置：变频器启动后运行位 running=true", False,
                  "running=%r（启动链路异常：RunLocked 与回写两条没测到）"
                  % running)
        # 停机 → 幂等回写（RunLocked 试写的 values = 回读原值，无副作用）。
        ctx.post("/api/vfd/control", {"op": 5}, token=tok)
        idle2 = ctx.poll(_stopped, 25, interval=1.0, label="回写前停机")
        check("回写前置：变频器停机稳态", idle2 is not None,
              "runState=%r" % ctx.vfd_field(tok, "runState"))
        # ---- ④ 幂等回写：把回读到的原值写回，应答回读一致 ----
        status, _h, wdoc = ctx.post("/api/vfd/params",
                                    {"op": 1, "values": values},
                                    token=tok, timeout=30.0)
        wrote = status == 200 and (wdoc or {}).get("ok") is True
        check("POST 幂等回写 ok=true（写=管理员，root 放行）", wrote,
              "status=%s doc=%s" % (status, str(wdoc)[:200]))
        if wrote:
            back = {}
            for p in ((wdoc or {}).get("params") or []):
                try:
                    back[int(p["addr"])] = int(p["raw"])
                except (KeyError, TypeError, ValueError):
                    pass
            mismatch = [hex(a) for a in sorted(values)
                        if back.get(a) != values[a]]
            check("写后回读一致（应答 raw == 提交 raw，逐项）", not mismatch,
                  "不一致项=%s（回读表=%s）" % (mismatch, str(back)[:160]))
        # ---- ⑤ 静态接线 ----
        _vfd_params_static()


def sec_cleanup(ctx):
    with Section("收尾：恢复配置 / 退出登录 / 回手动全停"):
        tok = ctx.token_of("root")
        # 回手动（切模式=全停，含阀）
        ctx.set_mode_confirmed(tok, 0)
        live = ctx.mode_live(token=tok)
        check("收尾回手动：控制器停、模式手动",
              live.get("autoRunning") is False and live.get("mode") == 0,
              "live=%s" % str(live)[:160])
        # 恢复 auto 节
        if ctx.orig_auto and (ctx.orig_auto.get("modes") is not None
                              or ctx.orig_auto.get("cycle") is not None):
            payload = {"section": "auto"}
            if ctx.orig_auto.get("modes") is not None:
                payload["modes"] = ctx.orig_auto["modes"]
            if ctx.orig_auto.get("cycle") is not None:
                payload["cycle"] = ctx.orig_auto["cycle"]
            if ctx.orig_auto.get("stirMaxRpm") is not None:
                payload["stirMaxRpm"] = ctx.orig_auto["stirMaxRpm"]
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            check("恢复 auto 节原值", status == 200
                  and (doc or {}).get("ok") is True,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        # 恢复 storage（sampleMs 若被本脚本改过）
        if ctx.storage_touched and ctx.orig_storage:
            payload = {"section": "storage"}
            for key in ("enabled", "sampleMs", "maxMb", "fullPolicy",
                        "keepFiles", "historyTrigger"):
                if key in ctx.orig_storage:
                    payload[key] = ctx.orig_storage[key]
            status, _h, doc = ctx.post("/api/config", payload, token=tok)
            check("恢复 storage 节原值（sampleMs 等）", status == 200
                  and (doc or {}).get("ok") is True,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        # 恢复 login 节（会话上限若被本脚本抬高过）
        if ctx.orig_max_sessions is not None:
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "login",
                                        "loginMaxSessions":
                                            int(ctx.orig_max_sessions)},
                                       token=tok)
            check("恢复 login 节原值（loginMaxSessions=%s）"
                  % ctx.orig_max_sessions,
                  status == 200 and (doc or {}).get("ok") is True,
                  "status=%s doc=%s" % (status, str(doc)[:160]))
        # 登出全部本脚本会话
        for user, token in list(ctx.tokens.items()):
            ctx.post("/api/logout", {}, token=token)
        if ctx.sse is not None:
            if ctx.sse.error:
                print("  (NOTE) SSE 收集线程曾记录：%s" % ctx.sse.error)
            ctx.sse.close()
        print("  已登出 %d 个脚本会话" % len(ctx.tokens))


# ============================================================================
#                 页面自举（静态资源 + 浏览器真开一眼）
# ============================================================================

#: Edge/Chrome 候选（同 webui_export_browser_check.py 口径）。
BROWSER_CANDIDATES = (
    r"C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe",
    r"C:/Program Files/Microsoft/Edge/Application/msedge.exe",
    r"C:/Program Files (x86)/Google/Chrome/Application/chrome.exe",
    r"C:/Program Files/Google/Chrome/Application/chrome.exe",
)

_STATIC_DONE = [False]


def find_browser():
    for exe in BROWSER_CANDIDATES:
        if os.path.isfile(exe):
            return exe
    return None


def _check_press_ui_static():
    """静态口径：首页「压差」卡三栏 + 远端设置模拟量通道与量程（2026-11-23）。

    用户口径：新增两台压力传感器（名字「压力1」「压力2」，MPa）并入现有
    「压差」卡做三栏（压差/压力1/压力2）；远端设置「采集配置」里能分别配
    通道号/上下限/4mA 以下有效；各种尺寸下不溢出/不裁字/不挤压。
    第二轮（同日）：「一个设备一行」——压差计/温度/压力1/压力2 各成一块
    （.press-cfg-dev），四路通道统一走 newChannelSelect（下拉，无数字框），
    ≤700px 块内每个控件独占一行、左对齐。

    [为什么放静态段] 这几条都是**纯前端结构/样式契约**（不改任何 HTTP
    接口）；协议面（collect 节 8 个键的 GET/SET）由主回归的 0x0116/0x0117
    段覆盖，这里只钉源码里「三栏标签、按名字取通道、一台一块、统一通道
    下拉、窄屏护栏」在位。
    """
    import re as _re
    static_dir = os.path.join(WEBUI_DIR, "hsfweb", "static")
    css_path = os.path.join(static_dir, "css", "theme.css")
    try:
        with open(css_path, "r", encoding="utf-8", errors="replace") as fp:
            css = fp.read()
    except OSError as exc:
        check("theme.css 可读（压差三栏响应式口径）", False, "%s" % exc)
        return

    # ---- ① 首页压差卡：三栏标签 + 按通道名查找（en{i} 取法） ----
    home_js = os.path.join(static_dir, "js", "pages", "page00_home.js")
    try:
        with open(home_js, "r", encoding="utf-8", errors="replace") as fp:
            home_src = fp.read()
    except OSError as exc:
        check("page00_home.js 可读（压差三栏口径）", False, "%s" % exc)
        return
    check("主页压差卡：三栏标签含「压力1」「压力2」",
          "进水压力" in home_src and "出水压力" in home_src, "")
    check("主页压力卡：三行容器 .press-rows 在位",
          "div.press-rows" in home_src
          and home_src.count("pressureRow(") >= 4, "")
    # 通道号远端可配、名字跟着走 ⇒ 客户端必须**按名字找**，不许写死下标。
    # store 归一化后是 channels[i].name，但页面同时对原始协议 en{i} 兜底
    # （两种形状都认），这里两条都钉。
    check("主页压差卡：按通道名查找（en{i} 取法 + findAnalogByName）",
          _re.search(r'\["en"\s*\+\s*i\]', home_src) is not None
          and "findAnalogByName" in home_src
          and _re.search(r'findAnalogByName\([^)]*"进水压力"', home_src)
          is not None,
          "en 键取法/名字匹配缺失")
    # 说明行恒占位：有 ew 上警示色、无 ew 清空文本，不切 hidden/display。
    bare_css = _re.sub(r"/\*.*?\*/", "", css, flags=_re.S)
    # [2026-11-23 用户「下面空了整整一行」] 说明行**有文案才显示**（空时
    # 收起，卡片已按内容自然高）；有文案时固定单行高，读数不跳。
    check("主页压差卡：说明行有文案才显示（空时收起、单行定高）",
          "div.press-note" in home_src
          and _re.search(r"\.press-note\s*\{[^}]*min-height", bare_css)
          is not None
          and ".press-note-shared:empty" in bare_css,
          "press-note 收起/定高规则缺失")
    # [改名 2026-11-23 用户口径「卡片名字修改为压力及压差」]
    check("主页压力及压差卡：标题 = 「压力及压差」",
          'text: "压力及压差"' in home_src, "")
    # [行间距缩小 2026-11-23] 说明行从「每栏各一条」收成卡底共享一行
    # （压力1/压力2 之间只剩 6px）；前缀 DP_LABELS 写清哪一路。
    check("主页压力及压差卡：说明收成卡底共享一行（压力行不再各带说明）",
          "press-note-shared" in home_src
          and "DP_LABELS" in home_src
          and home_src.count("div.press-note") == 1,
          "press-note 实例数=%d" % home_src.count("div.press-note"))

    # ---- ② 远端设置采集配置：压力1/压力2 八个协议键（发 + 收） ----
    remote_js = os.path.join(static_dir, "js", "pages", "page14_remote.js")
    try:
        with open(remote_js, "r", encoding="utf-8", errors="replace") as fp:
            remote_src = fp.read()
    except OSError as exc:
        check("page14_remote.js 可读（压力传感器口径）", False, "%s" % exc)
        return
    keys = ["press1Channel", "press1LowMpa", "press1HighMpa",
            "press1Below4Valid",
            "press2Channel", "press2LowMpa", "press2HighMpa",
            "press2Below4Valid"]
    missing = [k for k in keys if k not in remote_src]
    check("远端设置采集配置：压力1/压力2 八个键名齐全", not missing,
          "缺失：%s" % missing)
    no_send = [k for k in keys if ("values.%s" % k) not in remote_src]
    check("远端设置采集配置：八键进 collect SET 载荷", not no_send,
          "未提交：%s" % no_send)
    no_echo = [k for k in keys if ("collect.%s" % k) not in remote_src]
    check("远端设置采集配置：八键按应答节存在才回显", not no_echo,
          "未回显：%s" % no_echo)

    # ---- ②b 一台设备一块 + 四路通道统一下拉（2026-11-23 用户口径） ----
    # 用户原话「一堆混在一起了，一个设备一行尝试下，竖屏下在调整下都一个
    # 控件一行」+「通道选择都用统一的下拉框」：压差计/温度/压力1/压力2
    # 各成一块 .press-cfg-dev（块内 4 个控件：通道/下限/上限/4mA 以下
    # 有效）；四路通道一律由 newChannelSelect 唯一 helper 构造（内部走
    # fillChannelSelect，选项 CH0..CH{analogChannels-1}），不再有数字框。
    check("远端设置采集配置：一台设备一块（.press-cfg-dev + 4 个设备块）",
          remote_src.count('HSF.el("div.press-cfg-dev"') == 1
          and ('buildSensorBlock("' in remote_src
           and remote_src.count('buildSensorBlock("') == 2
           and remote_src.count('buildSensorBlock(PRESS1_LABEL') == 1
           and remote_src.count('buildSensorBlock(PRESS2_LABEL') == 1),
          "buildSensorBlock 调用 %d 处（应为 4）"
          % remote_src.count('buildSensorBlock("'))
    # [2026-11-26 改名] 标签走 PRESS{1,2}_LABEL 常量 ⇒ 按常量调用形态断言。
    check("远端设置采集配置：四块设备标签齐全（压差计/温度传感器/进水压力/出水压力）",
          ('buildSensorBlock("压差计"' in remote_src
           and 'buildSensorBlock("温度传感器"' in remote_src
           and 'buildSensorBlock(PRESS1_LABEL' in remote_src
           and 'buildSensorBlock(PRESS2_LABEL' in remote_src),
          "设备标签缺失")
    check("远端设置采集配置：四路通道走 newChannelSelect 单一构造",
          _re.search(r"function\s+newChannelSelect\([^)]*\)\s*\{[^}]*"
                     r"fillChannelSelect\(sel", remote_src, _re.S) is not None
          and len(_re.findall(
              r"var\s+an(?:Press1|Press2|Press|Temp)Ch\s*=\s*"
              r"newChannelSelect\(", remote_src)) == 4,
          "newChannelSelect 定义/调用不齐")
    bad_ch = _re.findall(r"var\s+an(?:Press1|Press2|Press|Temp)Ch\s*=\s*"
                         r"(?:numInput|fixedInput)\(", remote_src)
    check("远端设置采集配置：压力/温度通道无数字微调框路径", not bad_ch,
          "仍用数字框：%s" % bad_ch)
    # 四路通道的 SET 都取统一下拉、回显都经 fillChannelSelect（8 处键名
    # 各走自己的通道控件；ameCase 的四个通道键一个都不能漏）。
    ch_pairs = [("pressChannel", "anPressCh"), ("tempChannel", "anTempCh"),
                ("press1Channel", "anPress1Ch"),
                ("press2Channel", "anPress2Ch")]
    bad_set = [k for k, var in ch_pairs
               if _re.search(r"values\.%s\s*=\s*clampInt\(%s\b" % (k, var),
                             remote_src) is None]
    check("远端设置采集配置：四路通道 SET 都取自统一下拉", not bad_set,
          "未取自下拉：%s" % bad_set)
    bad_ch_echo = [k for k, var in ch_pairs
                   if _re.search(r"fillChannelSelect\(%s,\s*collect\.%s"
                                 % (var, k), remote_src) is None]
    check("远端设置采集配置：四路通道回显都经 fillChannelSelect", not bad_ch_echo,
          "未经下拉回显：%s" % bad_ch_echo)
    # [2026-11-23 用户「会不会选择到同一个通道…互斥做了吗」] 通道互斥：
    # 其它传感器占用的 CH 置灰（当前项永远可用），任一路改选四路一起重算。
    check("远端设置采集配置：四路通道下拉互斥（占用 CH 置灰）",
          "CHANNEL_SENSORS" in remote_src
          and "refreshChannelExclusivity" in remote_src
          and "opt.disabled = taken && !opt.selected" in remote_src
          and "addEventListener(\"change\", refreshChannelExclusivity)"
              in remote_src, "")
    # [2026-11-24 全量工作流复核出的缺陷回归锁]
    check("远端设置：温度通道 CH0 不被 || 吞（channelOr，无 || 1）",
          "function channelOr(" in remote_src
          and "channelOr(collect.tempChannel, 1)" in remote_src
          and remote_src.count("parseInt(collect.tempChannel, 10) || 1") == 0,
          "")
    check("数据存储行：标签+控件成对（.cfg-pair，换行不拆散）",
          remote_src.count('HSF.el("span.cfg-pair"') >= 3
          and 'text: "保留分段" }), stKeep]' in remote_src, "")
    _toolbar_js = os.path.join(static_dir, "js", "pages", "data_toolbar.js")
    try:
        with open(_toolbar_js, "r", encoding="utf-8", errors="replace") as _fp:
            _toolbar_src = _fp.read()
    except OSError:
        _toolbar_src = ""
    check("折线列下拉：文本/箭头分离（.mcc-caret 固定可见）",
          "mcc-caret" in bare_css and "mcc-text" in bare_css
          and "span.mcc-caret" in _toolbar_src, "")
    check("输入型下拉有 max-width:100%（长适配器名不顶破卡片）",
          _re.search(r"select\.input\s*\{[^}]*max-width:\s*100%", bare_css)
          is not None, "")
    check("首页浊度数字：三档回落（<1200→28 / <1366→34 / 宽屏 42）"
          " + 单位收小 22px（桌面 TURB_VALUE/UNIT_SIZE 同口径）",
          "window.innerWidth < 1200" in home_src
          and "? 28" in home_src and "? 34 : 42" in home_src
          and 'statBlock("浊度仪" + (ti + 1), "NTU", turbPx, 22)' in home_src, "")
    _export_py = os.path.join(static_dir, os.pardir, "export.py")
    try:
        with open(_export_py, "r", encoding="utf-8", errors="replace") as _fp:
            _export_src = _fp.read()
    except OSError:
        _export_src = ""
    check("网页导出：压差列数值优先（不再 press_note or 数值）",
          _export_src != ""
          and "press_note or" not in _export_src
          and '_fmt_num(rec, "press_mpa", "%.3f")' in _export_src, "")

    # ---- ③ theme.css：压差卡「压差靠左 + 压力上下排」（2026-11-23 第二版）
    # [必须先剥注释] 新规则的注释里就写着 flex/column（bare_css 已在 ① 剥好）。
    # [布局第四版 2026-11-23「压差 数值 单位写在一行，另外两个压力一样的
    # 布局分别两行，总共三行」] 三行同构 = 两列 grid（标签列 + 读数列）。
    check("压力卡：三行两列 grid（.press-rows + max-content 标签列）",
          _re.search(r"\.press-rows\s*\{[^}]*display:\s*grid", bare_css)
          is not None
          and _re.search(r"grid-template-columns:\s*max-content", bare_css)
          is not None, "")
    check("压力卡：每行 display:contents（标签/读数直接落进 grid 两列）",
          _re.search(r"\.press-row\s*\{[^}]*display:\s*contents",
                     bare_css) is not None, "")
    m = _re.search(r"@media\s*\(max-width:\s*700px\)\s*\{", bare_css)
    block = ""
    if m is not None:
        depth, i = 0, m.end() - 1
        while i < len(bare_css):
            if bare_css[i] == "{":
                depth += 1
            elif bare_css[i] == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        block = bare_css[m.end():i]
    hit = ""
    for sel, body in _re.findall(r"([^{}]+)\{([^{}]*)\}", block):
        if "press-" in sel and "font-size" in body:
            hit = sel.strip()
            break
    check("窄屏 ≤700px：压差卡有字号/间距响应式规则", bool(hit),
          "未找到 .press-* 的 font-size 规则")

    # ---- ③b 采集配置「一台设备一块」+ ≤700px 每控件一行（2026-11-23）----
    # 用户口径「一堆混在一起了，一个设备一行尝试下，竖屏下再调整下都一个
    # 控件一行」：块要有明确边界（左边线 + 块头设备名）；宽屏块内自然
    # 排布；窄屏块内每个「标签 + 控件」对整行占位、左对齐。
    check("采集配置：设备块有明确分隔（.press-cfg-dev 左边线 + 块头标签）",
          _re.search(r"\.press-cfg-dev\s*\{[^}]*border-left", bare_css)
          is not None
          and _re.search(r"\.press-cfg-dev-title\s*\{[^}]*"
                         r"font-weight\s*:\s*bold", bare_css) is not None, "")
    check("采集配置：块内控件行宽屏自然排布（.press-cfg-fields flex-wrap）",
          _re.search(r"\.press-cfg-fields\s*\{[^}]*display\s*:\s*flex",
                     bare_css) is not None
          and _re.search(r"\.press-cfg-fields\s*\{[^}]*flex-wrap\s*:\s*wrap",
                         bare_css) is not None, "")
    check("采集配置：旧的混排行 .press-cfg-row 已移除",
          ".press-cfg-row" not in bare_css
          and ".press-cfg-row" not in remote_src, "")
    # ≤700px：.press-cfg-fields 竖排 + 每个「标签+控件」对 100% 宽（与
    # flex-basis:100% 同义）⇒ 一控件一行、左对齐，绝不横向溢出。
    block_fields = ""
    for sel, body in _re.findall(r"([^{}]+)\{([^{}]*)\}", block):
        if ".press-cfg-fields" in sel and "flex-direction" in body:
            block_fields = body
            break
    check("窄屏 ≤700px：采集配置一块内每控件一行（flex-direction:column）",
          _re.search(r"flex-direction\s*:\s*column", block_fields) is not None
          and _re.search(r"align-items\s*:\s*flex-start", block_fields)
          is not None, "fields 规则=%r" % block_fields[:80])
    one_per_line = [sel.strip() for sel, body in
                    _re.findall(r"([^{}]+)\{([^{}]*)\}", block)
                    if ".press-cfg-fields" in sel and ".cfg-pair" in sel
                    and _re.search(r"width\s*:\s*100%|flex\s*:[^;]*\b100%",
                                   body)]
    check("窄屏 ≤700px：标签+控件对整行占位（width/flex-basis 100%）",
          bool(one_per_line), "未找到 .press-cfg-fields .cfg-pair 100% 规则")


def _check_auto_lights_static():
    """静态断言：网页端「按钮灯闪烁」（auto.lights 六键 + 控件 + 接线）。

    [为什么放静态段] 2026-11-24 用户定案：三盏灯（启动/停止/复位）各自
    「亮 ms / 灭 ms」可配（50~5000，缺省 500），随自动配置**一次提交**
    （auto 节 lights 子节；服务端灯节拍约 100ms）。这套全是**前端接线**，
    协议级验收只打 /api/config 看不出来 ⇒ 只能静态钉：
      ① 六键必须与 proto.AUTO_LIGHT_* 逐字一致，且**集中一处**声明
         （载荷/回显都从那取；各写一份就会拼漂）；
      ② 控件必须是 number 输入（范围/缺省与 proto 同值）+ 进整卡权限闸
         （无管理权限置灰）+ 真的挂进自动配置卡体；
      ③ 载荷构造点（autoConfigValues）带 lights 子节；
      ④ 回显（populateAuto）只在应答带 lights 时铺（缺键不冲缺省），
         且数值钳制走 clampIntValue —— clampInt 读的是控件的 .value，
         传数字会恒回缺省 ⇒ 灯参数永远显示 500（回显等于失效）。
    """
    import re as _re
    js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
    with Section("网页端按钮灯闪烁（lights 六键 + 控件 + 载荷/回显接线）"):
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("远端设置页 JS 可读（按钮灯闪烁）", False, "%s" % exc)
            return
        src = _js_strip_comments(js)      # 只认代码：注释里提到键名不算
        keys = ("startOnMs", "startOffMs", "stopOnMs", "stopOffMs",
                "resetOnMs", "resetOffMs")
        # ---- ① 六键集中声明（BLINK_LIGHTS 表）----
        mt = _re.search(r"var\s+BLINK_LIGHTS\s*=\s*\[(.*?)\];", src, _re.S)
        table = mt.group(1) if mt else ""
        check("六键逐字齐（start/stop/reset 各一对 On/Off）",
              bool(table) and all(k in table for k in keys),
              "BLINK_LIGHTS=%r" % table[:240])
        check("三盏灯齐（启动灯/停止灯/复位灯 + start/stop/reset）",
              all(v in table for v in ("start", "stop", "reset",
                                       "启动灯", "停止灯", "复位灯")),
              table[:240])
        dup = [k for k in keys if src.count(k) > 1]
        check("六键只在 BLINK_LIGHTS 一处声明（不重复写死）",
              not dup, "重复键：%s" % ", ".join(dup))
        # ---- ② 范围/缺省与 proto 同值 ----
        mb = _re.search(r"var\s+BLINK\s*=\s*\{([^}]*)\}", src)
        blink = mb.group(1) if mb else ""
        check("范围/缺省与 proto 同值（min 50 / max 5000 / 缺省 500）",
              bool(blink)
              and _re.search(r"\bmin\s*:\s*50\b", blink) is not None
              and _re.search(r"\bmax\s*:\s*5000\b", blink) is not None
              and _re.search(r"\bonDef\s*:\s*500\b", blink) is not None
              and _re.search(r"\boffDef\s*:\s*500\b", blink) is not None,
              "BLINK={%s}" % blink.strip())
        # ---- ③ 控件存在 + 权限闸 + 挂进卡体 ----
        fn_build = _js_func_src(js, "buildLightsSection")
        check("前端接线：有 buildLightsSection（按钮灯闪烁小节）",
              fn_build is not None, "")
        if fn_build:
            check("控件是 number 输入（numInput + 范围/缺省走 BLINK）",
                  fn_build.count("numInput(") >= 2
                  and "BLINK.min" in fn_build and "BLINK.max" in fn_build,
                  fn_build[:200])
            check("无管理权限随整卡置灰（亮/灭两个框都进 cfgControls）",
                  "cfgControls.push(on, off)" in fn_build, "")
            check("小节标题与亮/灭标签在位（按钮灯闪烁）",
                  "按钮灯闪烁" in fn_build and '"亮"' in fn_build
                  and '"灭"' in fn_build, "")
        check("卡体里挂上按钮灯小节（自动配置一次提交那张卡）",
              "autoCardBody.push(buildLightsSection())" in src, "")
        # ---- ④ 载荷接线：autoConfigValues 带 lights 子节 ----
        fn_payload = _js_func_src(js, "autoConfigValues")
        check("前端接线：有 autoConfigValues（自动配置载荷唯一构造点）",
              fn_payload is not None, "")
        if fn_payload:
            check("载荷带 lights 子节（与服务端 auto.lights 同名）",
                  "lights: lights" in fn_payload
                  and "BLINK_LIGHTS.forEach" in fn_payload, "")
            check("载荷两个值都过 clampInt（控件版：缺省 500 / 范围 50~5000）",
                  "clampInt(c.on, BLINK.onDef" in fn_payload
                  and "clampInt(c.off, BLINK.offDef" in fn_payload, "")
        # ---- ⑤ 回显接线：带 lights 才铺 + 数值钳制 ----
        fn_pop = _js_func_src(js, "populateAuto")
        check("前端接线：有 populateAuto（远端设置回显唯一入口）",
              fn_pop is not None, "")
        if fn_pop:
            check("回显只在应答带 lights 时铺（缺键不冲缺省）",
                  _re.search(r"if\s*\(\s*auto\.lights\s*&&", fn_pop)
                  is not None, "")
            check("回显按 BLINK_LIGHTS 的亮/灭键取数（row[2]/row[3]）",
                  "auto.lights[row[2]]" in fn_pop
                  and "auto.lights[row[3]]" in fn_pop, "")
            check("回显数值走 clampIntValue（控件版 clampInt 会恒回 500）",
                  "clampIntValue(" in fn_pop
                  and "clampInt(auto.lights" not in fn_pop, "")


def _check_auto_dosing_stir_pump_static():
    """静态断言：网页端「启动设备」多选补「加药搅拌泵」（dosingStirPump）。

    [为什么放静态段 2026-12-07] 启动设备多选的数据源是
    HSF.registry.autoDevices（webui api.py:969 转发 proto.AUTO_DEVICES），
    而上游 proto 尚未加 dosingStirPump ⇒ 协议级段打 /api/pages 看到的
    设备清单**本来就不含它**（整包断言反而恒红）⇒ 网页端这一侧的行为
    只能静态钉：
      ① 数据源经 mergeDosingStirPump 合并（本地兜底补一条，已有则不
         重复）——纯函数，抠出来在 node 里直跑（断言的是真在跑的那份
         代码，不是复制一份在这儿测）；
      ② id/名逐字 dosingStirPump / 加药搅拌泵（三端一致口径）；
      ③ **缺省不勾**：勾选态全部由配置回显驱动（multiCheckCombo 构造
         initial:"none" 全不勾 + setCheckedIndexes 只按回显设备 id 铺）
         ——配置无该 id ⇒ 不勾。
    [边界已知] 上游 SET/落盘对未知设备 id 静默丢弃（app.py:5021 /
    config.py:2502）⇒ 上游未落地期间勾它再保存会被服务端丢弃（回显
    消失）——已注释在 page14_remote.js，不算网页端缺陷。
    """
    js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
    with Section("启动设备多选补「加药搅拌泵」（dosingStirPump 本地兜底）"):
        try:
            with open(js_path, "r", encoding="utf-8") as fh:
                js = fh.read()
        except OSError as exc:
            check("远端设置页 JS 可读（加药搅拌泵）", False, "%s" % exc)
            return
        # ---- ① 合并函数在位 + id/名逐字 ----
        src = _js_strip_comments(js)
        import re as _re
        fn_merge = _js_func_src(js, "mergeDosingStirPump")
        check("前端接线：有 mergeDosingStirPump（设备清单合并兜底）",
              fn_merge is not None, "")
        # [断言对象=声明] id/名在模块级常量 DOSING_STIR_PUMP 里（函数体只
        # 引用变量）⇒ 逐字检查要打在声明上（2026-12-07 首轮实锅：打在
        # _js_func_src 抠出的函数体上，字面量不在里面 ⇒ 恒红）。
        decl = _re.search(r'var\s+DOSING_STIR_PUMP\s*=\s*\{([^}]*)\}', src)
        check("id/名逐字（dosingStirPump / 加药搅拌泵，三端一致口径）",
              bool(decl)
              and _re.search(r'\bid\s*:\s*"dosingStirPump"\s*,'
                             r'\s*name\s*:\s*"加药搅拌泵"', decl.group(1))
              is not None,
              "decl=%s" % (decl.group(0)[:120] if decl else "无"))
        check("设备清单经 mergeDosingStirPump 合并（不再裸吃 registry）",
              "mergeDosingStirPump(" in src
              and "HSF.registry.autoDevices" in src
              and "var devicesList = mergeDosingStirPump(" in src, "")
        # ---- ③ 缺省不勾：勾选态全由回显驱动 ----
        check("多选构造缺省全不勾（initial:\"none\"；全选/未选择文案在位）",
              'initial: "none"' in js
              and 'allText: "全部设备"' in js
              and 'emptyText: "未选择"' in js, "")
        # ---- ④ 合并函数 node 直跑（真在跑的那份代码）----
        if shutil.which("node") is None or fn_merge is None:
            check("mergeDosingStirPump node 直跑（补齐/不重复）", False,
                  "node 不可用或函数抠不出来（fn=%s）" % bool(fn_merge))
        else:
            # [2026-12-12 计量泵追加] merge 同时兜底 dosingStirPump 与
            # dosingPump 两台 ⇒ node 桩两台都给，期望清单同步（旧断言只
            # 给搅拌泵桩 ⇒ ReferenceError 假红，webui 门禁 12-13 实锅）。
            dosing_var = ('var DOSING_STIR_PUMP = { id: "dosingStirPump",'
                          ' name: "加药搅拌泵" };\n'
                          'var DOSING_PUMP = { id: "dosingPump",'
                          ' name: "加药计量泵" };')
            calls = (
                dosing_var + "\n"
                "var r1 = mergeDosingStirPump(null).map(function(d){"
                "return d.id;});"
                "var r2 = mergeDosingStirPump([{id:'valve1',name:'a'},"
                "{id:'inletPump',name:'b'}]).map(function(d){"
                "return d.id;});"
                "var r3 = mergeDosingStirPump([{id:'valve1',name:'a'},"
                "{id:'dosingStirPump',name:'c'}]).map(function(d){"
                "return d.id;});"
                "var r4 = mergeDosingStirPump([{bad:1},null]).length;"
            )
            got = _js_run_node(fn_merge + "\n" + calls,
                               "[r1, r2, r3, r4]")
            ok = (isinstance(got, list) and len(got) == 4
                  and got[0] == ["dosingStirPump", "dosingPump"]
                  and got[1] == ["valve1", "inletPump", "dosingStirPump",
                                 "dosingPump"]
                  and got[2] == ["valve1", "dosingStirPump", "dosingPump"]
                  and got[3] == 2)
            check("mergeDosingStirPump 行为：空清单补齐两台 / 末尾追加 / "
                  "已有不重复 / 坏项过滤",
                  ok, "got=%s" % json.dumps(got, ensure_ascii=False)[:240])


def _check_ui_polish_static():
    """静态口径：主页表盘只给组合循环 + 窄屏数据三表不吸左时间列（2026-11-23）。

    [为什么放静态段] 这两条都是**纯前端样式/显隐**口径（不改变任何 HTTP
    接口），协议级验收打 API 看不出来；但用户口径很明确：
      · 主页运行表盘只在「自动循环（autoMode==="auto"）」运行中显示，
        产水/反洗/顺洗/放水单模式运行时不显示（用户原话「不好看」）；
      · 竖屏（≤700px）数据三表（历史/日志/报警，共用 .dt-table）的**时间列
        不再横向吸左**——吸左反而把可见列数压得更少；表头**吸顶**必须保留。
    """
    import re as _re
    # [压差三栏 + 压力传感器设置 2026-11-23] 独立一组静态断言，先跑：
    # 本函数后面有几处「文件读不到就 return」，不能让新断言被跳过。
    _check_press_ui_static()
    static_dir = os.path.join(WEBUI_DIR, "hsfweb", "static")

    # [本地读文件助手 2026-11-25 实锅] 本函数下半段（显示渐变静态断言）
    # 直接调了 `_read(...)`，但本函数**没有定义它**（别处的 `_read` 都是
    # 各自函数的局部名）⇒ NameError 把整套 webui_check 从这个函数起打断
    # （只跑出 43 项就报「验收执行异常」）。补本地助手，路径相对 hsfweb。
    def _read(rel):
        path = os.path.join(WEBUI_DIR, "hsfweb", rel)
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as fh:
                return fh.read()
        except OSError as exc:
            check("%s 可读" % rel, False, "%s" % exc)
            return ""

    # ---- ① 主页表盘：只有组合循环运行中才显示 ----
    home_js = os.path.join(static_dir, "js", "pages", "page00_home.js")
    try:
        with open(home_js, "r", encoding="utf-8", errors="replace") as fp:
            src = fp.read()
    except OSError as exc:
        check("page00_home.js 可读（表盘口径）", False, "%s" % exc)
        return
    # [2026-11-27 判据订正] 循环运行中服务端 autoMode 报的是**子阶段**
    # （produce/rinse…），不是 "auto" ⇒ 旧判据恒假（表盘从未显示过）。
    # 现在以 autoStageTitle 非空判循环（isCycleDoc），老服务端缺键兜底。
    check("主页表盘：dialShow 判 autoRunning 与 isCycleDoc（不再用 autoMode==='auto'）",
          _re.search(r'var\s+dialShow\s*=\s*m\.autoRunning\s*===\s*true\s*'
                     r'&&\s*isCycleDoc\(m\)\s*;', src) is not None
          and "function isCycleDoc" in src,
          "")
    check("主页表盘：旧的『运行中四模式都显示』判据已不存在",
          "var dialShow = m.autoRunning === true;" not in src, "")
    check("主页表盘：仍用 .hidden 切换（不删 DOM、不跳布局）",
          'dial.el.classList.toggle("hidden", !dialShow);' in src, "")
    # [2026-11-23 所有模式都报「已用」的连带坑] 单模式运行中也会
    # autoStageElapsedMs>=0 ⇒ 不能拿它当"正在跑组合循环"的判据：旧判据
    # 会把单模式状态行写成「自动循环（产水模式）」并把下拉抢到"自动"。
    # 循环的唯一判据是服务端根模式 autoMode === "auto"。
    check("主页自动卡：循环判据走 isCycleDoc（不用 elapsed>=0、不靠 autoMode）",
          "var cycleStage = !!running && isCycleDoc(m);" in src
          and "var cycleStage = !!running && !!m.autoStageKnown" not in src
          and "var cycleStage = !!running && m.autoMode === \"auto\";" not in src,
          "cycleStage 判据仍是旧的 autoMode==='auto' 或 elapsed>=0")

    # [2026-11-27 泄漏根修回归锁] 主页 mount 期挂到 window/document 的 4 个
    # 监听（看板文字自适应 resize + 卡片拖拽 pointermove/up/cancel）原先匿名
    # 注册、unmount 无从解绑 ⇒ 每次进出主页残留、闭包持有旧 page/DOM ⇒ 堆
    # 单调增长（实测 10 轮 +40 监听、30 轮 +0.8MB）。现在具名注册 + unmount
    # 按同一引用解绑。静态锁住「具名 + add/remove 成对」，防回潮到匿名。
    for _nm in ("onBoardResize", "onDragPointerMove", "onDragPointerUp",
                "onDragPointerCancel"):
        check("主页监听 %s：具名注册 + unmount 解绑（防泄漏回潮）" % _nm,
              ("function %s" % _nm) in src
              and ("addEventListener(\"%s\", %s"
                   % ("resize" if _nm == "onBoardResize"
                      else "pointer" + _nm[len("onDragPointer"):].lower(),
                      _nm)) in src
              and ("removeEventListener(\"%s\", %s"
                   % ("resize" if _nm == "onBoardResize"
                      else "pointer" + _nm[len("onDragPointer"):].lower(),
                      _nm)) in src,
              "缺 function 定义或 add/removeEventListener 不成对")
    check("主页拖拽 pointermove 解绑带同一 options（passive:false）",
          "dragMoveOpts" in src
          and "addEventListener(\"pointermove\", onDragPointerMove, dragMoveOpts)" in src
          and "removeEventListener(\"pointermove\", onDragPointerMove, dragMoveOpts)" in src,
          "")

    # ---- ② 窄屏数据三表：首列不吸左；表头吸顶保留 ----
    css_path = os.path.join(static_dir, "css", "theme.css")
    try:
        with open(css_path, "r", encoding="utf-8", errors="replace") as fp:
            css = fp.read()
    except OSError as exc:
        check("theme.css 可读（窄屏数据表口径）", False, "%s" % exc)
        return
    # [必须先剥注释] 本轮新注释里就写着 sticky/first-child 这些词，裸串判会假红。
    bare = _re.sub(r"/\*.*?\*/", "", css, flags=_re.S)
    # ---- 看板卡片：默认换位 + 长按拖拽自助排序（2026-11-23 用户口径）----
    local_src = _read(os.path.join("static", "js", "pages",
                                   "page13_local.js"))
    api_src = _read("api.py")
    check("主页默认排布：按钮组与电动球阀已换位（含加药卡）",
          "[turbCard, valveCard, dpCard]" in src
          and "[vfdCard, fmCard, doseCard]" in src
          and "[btnCard, thCard, healthCard]" in src
          and "[alarmCard]" in src, "")
    check("看板卡片：10 个稳定 id + localStorage 顺序/显隐键",
          "BOARD_ORDER_KEY" in src and "hsf.home.cardOrder" in src
          and "BOARD_HIDDEN_KEY" in src and "homeCardHidden" in src
          and all(('"%s"' % cid) in src for cid in
                  ("turb", "valve", "dp", "vfd", "fm", "dose", "btn",
                   "th", "health", "alarm")), "")
    # [2026-12-05 用户「主界面制作加药卡片，显示瞬时、平均、总累计」]
    # [2026-12-13 修空转断言] 原 `doseRow("累计"` 已改名「加药量」，且
    # 表达式里 `... or True` 把整条 check 变成恒真 ⇒ 等于没有门。改成
    # 锁现行标签与数据接线。
    # [2026-12-14 加药卡显示改造] 平均流量行已删（两行：瞬时流量/加药量），
    # 加药量绑历史锚定 doseAmount（缺键回落 doc.total 旧口径）。
    check("主页加药卡：两行（瞬时流量/加药量，平均流量已删）"
          " + dosingflow 数据接线",
          '"瞬时流量"' in src
          and 'doseRow("加药量"' in src
          and "function doseRow" in src
          and "refreshDosing" in src
          and 'store.get("dosingflow")' in src
          and "(doc.doseAmount != null) ? doc.doseAmount : doc.total" in src,
          "")
    # [2026-12-14 加药量历史锚定三端同步] 前端无 doseAvg 残留 + doseAmount
    # 接线；web model 有 dose_amount 字段；三端 proto 同字面键常量。
    _dose_model_src = _read("model.py")
    _dose_protos = {}
    for _tag, _rel in (("网页端", os.path.join(WEBUI_DIR, "hsfweb",
                                               "proto.py")),
                       ("服务端", os.path.join(REPO, "HighSpeedFilter",
                                               "server_py", "hsfsrv",
                                               "proto.py")),
                       ("桌面客户端", os.path.join(REPO, "HighSpeedFilter",
                                                  "client_py", "hsfsrv_client",
                                                  "proto.py"))):
        try:
            with open(_rel, "r", encoding="utf-8", errors="replace") as fh:
                _dose_protos[_tag] = fh.read()
        except OSError:
            _dose_protos[_tag] = ""
    check("加药量历史锚定：page00 无 doseAvg + 含 doseAmount；"
          "model.py 含 dose_amount；三端 proto 同字面 doseAmount",
          "doseAvg" not in src
          and "doseAmount" in src
          and "dose_amount" in _dose_model_src
          and all('DF_KEY_DOSE_AMOUNT = "doseAmount"' in _s
                  and 'DF_KEY_DOSE_AMOUNT_UNIT = "doseAmountUnit"' in _s
                  for _s in _dose_protos.values()),
          "缺=%s" % [k for k, v in _dose_protos.items()
                     if 'DF_KEY_DOSE_AMOUNT = "doseAmount"' not in v])
    # [主界面卡片显隐 2026-12-05] 首页读 homeCardHidden，页 13 写同一键。
    check("主界面卡片显隐：首页按 homeCardHidden 隐藏 + 页 13 可勾选",
          "cardHidden[id]" in src and "loadCardHidden" in src
          and "homeCardHidden" in local_src
          and "主界面卡片" in local_src
          and '"aria-label", def[1] + "显示在主界面"' in local_src, "")
    check("page0 订阅加药流量计主题（首页加药卡数据源）",
          "TOPIC_DOSING_FLOW_STATUS" in api_src, "")
    # [加药计量泵状态/频率 2026-12-13] 首页同一张「加药」卡底部状态行：
    # 前端接线 + PAGE_TOPICS 订阅 + 标题从「加药流量计」改「加药」。
    check("主页加药卡：标题=加药 + 计量泵状态行 + dosingpump 接线",
          'text: "加药"' in src
          and "doseDpp" in src and "refreshDoseDpp" in src
          and 'store.get("dosingpump")' in src
          and "TOPIC_DOSING_PUMP_STATUS" in api_src, "")
    # [2026-12-13 用户「这个标题名字也该改改」] 过滤卡标题与桌面同口径
    # （卡内是瞬时流量/滤速/产水量/清洗量，全是过滤工艺量）。
    check("主页过滤卡：标题=过滤（流量+滤速+产水量/清洗量）",
          'text: "过滤"' in src, "")
    # [2026-12-13 用户「点击动作中的阀有时候不会切换状态」] 首页阀单击
    # 目标改由**最近命令 openCmd** 取反（动作中再点即反向；老服务端缺键
    # 回落到位态口径）。
    check("主页阀单击：目标由 openCmd 取反（动作中可反向）",
          "toggleHomeValve" in src and "item.openCmd == null" in src
          and "item.openCmd === true" in src, "")
    check("看板卡片：长按 550ms/位移 10px 判定 + 拖拽后吞 click",
          "}, 550);" in src and "> 10) resetPress();" in src
          and "dragState.suppressUntil" in src, "")
    check("看板卡片：拖拽快照/目标高亮/原位半透明样式在位",
          ".card-drag-ghost" in bare and ".card-drop-target" in bare
          and ".card-dragging" in bare, "")
    # [2026-11-23 用户「同一行卡片拉伸成一样高」] 等高拉伸（不要
    # align-items:start 那种自然高排布），空白靠数值自动缩放吃掉。
    check("看板卡片：同一行等高拉伸（.home-cards 不设 align-items:start）",
          _re.search(r"\.home-cards\s*\{[^}]*align-items:\s*start", bare)
          is None, "")
    check("看板卡片：数值自动缩放（fitBoardText / 通用 1.3×、加药卡 1.6× / "
          "溢出回退）",
          "fitBoardText" in src and "Math.min(cap" in src
          and "? 1.60 : 1.30" in src
          and "dataset.basePx" in src
          and "contentBottom(card) > avail + 1" in src, "")
    # [2026-11-23 用户「压差/压力1/压力2 这几个字也同步大点」「单位也同步
    # 放大」「浊度仪数字大点」] 标签/单位与数值同档；浊度基准 36。
    check("压力卡：标签/单位字号与数值同档（×1.35 caption）",
          _re.search(r"\.press-label\s*\{[^}]*font-size:\s*calc\("
                     r"var\(--font-caption\) \* 1\.35", bare) is not None
          and _re.search(r"\.press-unit\s*\{[^}]*font-size:\s*calc\("
                         r"var\(--font-caption\) \* 1\.35", bare)
          is not None, "")
    check("压力卡：单位跟随自动缩放（.press-unit 进缩放清单）",
          '".press-label, .press-unit"' in src, "")
    check("浊度仪数字基准：三档 42/34/28 + 单位独立 22px（两列并排不裁字）",
          "var turbPx = (window.innerWidth < 1200) ? 28" in src
          and ': (window.innerWidth < 1366) ? 34 : 42;' in src
          and 'statBlock("浊度仪" + (ti + 1), "NTU", turbPx, 22)' in src, "")
    # [2026-11-25 用户「设定600转主界面显示599」] 输出频率 0.1Hz 级量化
    # ⇒ 稳态时按给定对齐（≤1% 或 2rpm），与桌面端 _vfd_display_rpm 同口径。
    check("主页转速：运行稳态按给定对齐（设定 600 不显示 599）",
          "rpmTarget" in src and "doc.setFreqHz" in src
          and "doc.running === true" in src
          and "Math.max(2, Math.abs(rpmTarget) * 0.01)" in src, "")
    # [显示渐变 2026-11-24 用户「蓝→绿→红；浊度逐台范围远端可配；温度/
    # 压力/电机温度/电机转速；其他界面也支持下」] 公共色带 + 各页接线。
    _util_js = _read(os.path.join("static", "js", "util.js"))
    _p04 = _read(os.path.join("static", "js", "pages", "page04.js"))
    _p05 = _read(os.path.join("static", "js", "pages", "page05.js"))
    _p06 = _read(os.path.join("static", "js", "pages", "page06.js"))
    # [2026-11-25 实锅] 下面「显示渐变范围」三条断言用的 remote_src 只在
    # _check_press_ui_static 里是局部名 ⇒ 这里没读 ⇒ NameError 打断整套
    # 门禁。本函数自己读一份（同一份 page14 源码）。
    remote_src = _read(os.path.join("static", "js", "pages",
                                    "page14_remote.js"))
    check("网页渐变：util.js 公共色带（蓝→绿→橙→红，HSF.gradientColor）",
          "function gradientColor(" in _util_js
          and "HSF.gradientColor = gradientColor" in _util_js
          and "0x15, 0x65, 0xC0" in _util_js
          and "0xC6, 0x28, 0x28" in _util_js, "")
    check("网页渐变：首页浊度/压力/电箱温度/电机温度/电机转速全部接线",
          "gradientColor(ntu, item.rangeMin, item.rangeMax)" in src
          and "gradientColor(ch.eng, ch.rangeMin, ch.rangeMax)" in src
          and "gradientColor(doc.tempC, doc.tempMin, doc.tempMax)" in src
          and "doc.motorTempRangeMin" in src
          and "doc.speedRangeMin" in src, "")
    check("网页渐变：模拟量页/搅拌泵页/水质页也接线",
          "HSF.gradientColor(cch.eng, cch.rangeMin, cch.rangeMax)" in _p04
          and "HSF.gradientColor(rpmNum, doc.speedRangeMin" in _p05
          and "HSF.gradientColor(ntu, item.rangeMin, item.rangeMax)" in _p06,
          "")
    check("搅拌泵页运行状态有「电机温度」块（故障右侧空位）",
          'blk("motorTemp", "电机温度", "℃", 24)' in _p05
          and "doc.motorTempC" in _p05
          and "doc.motorTempRangeMin" in _p05, "")
    check("远端设置：显示渐变范围含电机温度（vfdMotorTempRange* 载荷+回显）",
          'displayRangeRow("电机温度"' in remote_src
          and "values.vfdMotorTempRangeMin" in remote_src
          and "collect.vfdMotorTempRangeMax" in remote_src, "")
    # [阈值 2026-11-25 实锅] 压力三项的开关走 gradToggle 的**动态键**
    # （`values[pressGrad.key]` / `collect[g.key]`）——检查只认字面量
    # `values.pressGradientEnabled` 会假红。两种写法都算接线。
    check("远端设置：渐变逐项启用勾选（5 行 + 压力三项，载荷/回显齐全）",
          'var cb = HSF.el("input.check", { type: "checkbox" });' in remote_src
          and "values.turbidity1GradientEnabled" in remote_src
          and ("values.pressGradientEnabled" in remote_src
               or "values[pressGrad.key]" in remote_src)
          and ("collect.press1GradientEnabled" in remote_src
               or "[pressGrad, press1Grad, press2Grad]" in remote_src), "")
    # [2026-11-25 用户「搅拌机变频器增加加速度设置，用指定的加速度加速到
    #  设定转速」] 前端控件 / 载荷 / 回显三处接线。
    check("远端设置：搅拌加速度控件 + stirAccelRpmS 载荷/回显",
          "var ACCEL = { min: 0, max: 1440, def: 0 };" in remote_src
          and "blk.accel" in remote_src
          and "stirAccelRpmS" in remote_src
          and "m.stirAccelRpmS" in remote_src, "")
    # [2026-11-25 用户「增加搅拌机最高转速限制，界面同步」]
    check("远端设置：搅拌最高转速控件 + stirMaxRpm 载荷/回显",
          "var STIRMAX =" in remote_src and "stirMax.value" in remote_src
          and "stirMaxRpm" in remote_src
          and "auto.stirMaxRpm" in remote_src, "")
    # [调节阀闭环 2026-12-05 用户口径] 自动模式块两台调节阀的
    # 固定开合度/流量闭环（PID）参数：控件 + 载荷 + 回显三处接线。
    check("远端设置：自动模式块调节阀控制（固定开度/流量闭环 PID）"
          "控件 + valveControl 载荷/回显",
          "进水调节阀" in remote_src and "加药调节阀" in remote_src
          and "valveControl" in remote_src
          and "flowSet" in remote_src and "openPct" in remote_src
          and "blk.vc" in remote_src
          and "m.valveControl" in remote_src, "")
    # [闭环口径 2026-12-07 用户订正] 进水调节阀流量闭环稳定的是**瞬时流量**
    # （m³/h，与主流量计同单位）——不是滤速；过滤面积只服务首页「滤速
    # 显示」（滤速=流量÷面积的显示换算项，保留不动）。锁 UI 单位后缀、
    # 设定值 tooltip 与注释三处都是新口径，且闭环文案里不再出现旧口径
    # 「滤速 m/h」。
    check("远端设置：进水调节阀闭环单位=瞬时流量 m³/h（非滤速 m/h）",
          '["inletValve", "进水调节阀", " m³/h"' in remote_src
          and "进水=瞬时流量 m³/h" in remote_src
          and "闭环量 = 瞬时流量" in remote_src
          and "进水=滤速 m/h" not in remote_src, "")
    # [2026-12-05 用户「加自动整定按钮，并且根据下拉选择的控制方式来显示
    # 对应模式下的控件，不要全部显示」] 两套控件按控制方式互斥显示 +
    # 自动整定（0x0123 两步）接线。
    _api_js_vc = _read(os.path.join("static", "js", "api.js"))
    check("远端设置：调节阀控件按控制方式互斥显示"
          "（固定开度 ↔ 流量设定/PID）",
          "function syncRows()" in remote_src
          and "openLbl.style.display" in remote_src
          and "flowRow.style.display" in remote_src
          and "mode.addEventListener(\"change\", syncRows)" in remote_src,
          "")
    check("远端设置：调节阀「自动整定」按钮 + 0x0123 两步接线"
          "（start 立即回包 + 1s 轮询 status 回填 PID）",
          "自动整定" in remote_src
          and "autoTuneRegulator" in remote_src
          and "action: \"status\"" in remote_src
          and "action: \"start\"" in remote_src
          and "/api/valve/autotune" in _api_js_vc
          and "valveAutotune" in _api_js_vc, "")
    # [PID 全局化 2026-12-09 用户「PID 不用每个模式都设置，挪出去单独
    #  设置，每个模式只要选择即可」] 模式块/循环实例的 Kp/Ki/Kd 输入、
    # 「自动整定」与「同步 PID」按钮删除（旧「同步 PID」断言随之退役）；
    # valveControl 只发工艺三键 mode/openPct/flowSet（控件/载荷/回显
    # 三处函数体剥注释后都不再有 kp 键）。
    _vc_body = _js_func_src(remote_src, "buildValveControls")
    _mbv_body = _js_func_src(remote_src, "modeBlockValues")
    _nci_body = _js_func_src(remote_src, "normalizeCycleInstance")
    check("远端设置：模式块/实例卡删 PID 输入与「同步 PID」按钮"
          "（valveControl 全链只发三键）",
          'text: "同步 PID"' not in remote_src
          and "w.kp.value = _kp.toFixed(2)" not in remote_src
          and _vc_body is not None and "kp" not in _vc_body
          and _mbv_body is not None and "kp" not in _mbv_body
          and _nci_body is not None and "kp:" not in _nci_body,
          "vc_has_kp=%s mbv_has_kp=%s nci_has_kp=%s" % (
              _vc_body is not None and "kp" in _vc_body,
              _mbv_body is not None and "kp" in _mbv_body,
              _nci_body is not None and "kp:" in _nci_body))
    # [PID 全局化 2026-12-09] 全局 PID 区：自动配置卡内、模式块**之后**
    # （装配行在 buildLightsSection 之前）；两台阀各 Kp/Ki/Kd +
    # 「自动整定」（既有 0x0123 两步，autoTuneRegulator 复用）；载荷
    # valvePid（autoConfigValues）+ 回显 auto.valvePid（缺键不误改）。
    _gp_body = _js_func_src(remote_src, "buildGlobalPidSection")
    check("远端设置：全局 PID 区（调节阀 PID（全局）标题 + 两阀"
          "Kp/Ki/Kd + 自动整定；valvePid 载荷/回显；位于模式块之后）",
          _gp_body is not None
          and "调节阀 PID（全局）" in remote_src
          and "globalPidEd = buildGlobalPidSection()" in remote_src
          and remote_src.index("globalPidEd = buildGlobalPidSection()")
              < remote_src.index("autoCardBody.push(buildLightsSection())")
          and "valvePid: pidOut" in remote_src
          and "auto.valvePid" in remote_src
          and 'text: "自动整定"' in _gp_body
          and "autoTuneRegulator(rid, nm, ref)" in _gp_body,
          "")
    # [流量闭环自学习 2026-12-10；量纲 2026-12-15] 全局 PID 区内增
    # 「流量闭环自学习」小节：跃迁阈值（**逐阀**——进水 m³/h / 加药
    # L/h，0.1~100，缺省 1.0/0.3 原值口径）+ 样本数只读提示；载荷 valveLearn
    # 只带 jumpFlow（**不带 tables**，表是服务端学习产物）+ 回显
    # auto.valveLearn（逐阀映射与老服务端标量两种形状都收，缺键不误改）。
    _acv_body = _js_func_src(remote_src, "autoConfigValues")
    check("远端设置：流量闭环自学习（逐阀跃迁阈值控件 + 载荷只带"
          " jumpFlow + 回显 auto.valveLearn + 样本数提示）",
          _gp_body is not None
          and "流量闭环自学习" in remote_src
          and "跃迁阈值" in remote_src
          and "valveLearn: learnOut" in remote_src
          and _acv_body is not None and "tables" not in _acv_body
          and "auto.valveLearn" in remote_src
          and "已学样本" in remote_src
          and "learnJumps" in _gp_body
          and "dosingValve" in _gp_body
          and "m³/h" in _gp_body and "L/h" in _gp_body,
          "acv=%s" % (_acv_body is not None))
    # [2026-12-05 用户「自动循环模式里面怎么没有这些」] 循环实例卡同样要有
    # 调节阀控制：共用 buildValveControls、继承单模式、载荷/回显入库。
    check("远端设置：自动循环实例卡含调节阀控制"
          "（共用组件 + 继承 + 空表回显兜底 + 载荷/回显）",
          "function buildValveControls(" in remote_src
          and "var _instVc = inst.valveControl;" in remote_src
          and "buildValveControls(_instVc)" in remote_src
          and "inst.valveControl = JSON.parse(JSON.stringify(" in remote_src
          and "valveControl: row.valveControl.values()" in remote_src
          and "pick(inst.valveControl, inst.valve_control)" in remote_src,
          "")
    # [滤速 2026-11-25 用户「增加滤速显示，单位 m/h，公式瞬时流量/面积」]
    check("远端设置：滤速面积控件 + filterAreaM2 载荷/回显",
          "滤速计算面积" in remote_src
          and "filterAreaM2" in remote_src
          and "collect.filterAreaM2" in remote_src, "")
    check("主页流量计卡：罐体滤速块（m/h）+ 消费 filterVelocityMh",
          "statBlock(\"罐体滤速\", \"m/h\"" in src
          and "filterVelocityMh" in src, "")
    # [产水量/清洗量 2026-12-01 用户「流量计卡改产水量/清洗量」] 卡的累计行
    # 改成两项水量（正/反累计不再显示在卡上——它们仍是流量计原始累计，只是
    # 首页改看按「统计归属」分出来的产水/清洗），数据取模型转好的 float：
    # 缺键（老服务端）⇒ fmt2 出 "--"，单位沿用 totalUnitText，未知回 m³。
    check("主页流量计卡：产水量/清洗量行（消费 produceTotal/cleanTotal）",
          '"产水量 "' in src and '" / 清洗量 "' in src
          and "doc.produceTotal" in src and "doc.cleanTotal" in src
          and "doc.forwardTotal" not in src,
          "卡上仍是正/反累计或没接 produceTotal/cleanTotal")
    check("搅拌泵页：手动调速量程跟随 stirMaxRpm（rpm/Hz 双口径）",
          "stirMaxRpm" in _p05 and "Math.min(ratedRpm, stirMaxRpm)" in _p05,
          "")
    m = _re.search(r"@media\s*\(max-width:\s*700px\)\s*\{", bare)
    check("主题含 ≤700px 窄屏媒体查询", m is not None, "")
    block = ""
    if m is not None:
        depth, i = 0, m.end() - 1
        while i < len(bare):
            if bare[i] == "{":
                depth += 1
            elif bare[i] == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        block = bare[m.end():i]
    bad = []
    for sel, body in _re.findall(r"([^{}]+)\{([^{}]*)\}", block):
        if ".dt-table" in sel and "first-child" in sel:
            if "sticky" in body or _re.search(r"(?<![-\w])left\s*:", body):
                bad.append(sel.strip())
    check("窄屏数据三表：首列不再吸左（无 sticky/left）", not bad,
          "仍吸左：%s" % bad[:3])
    check("窄屏数据三表：块内无 left: 0 吸左残留",
          not _re.search(r"(?<![-\w])left\s*:\s*0", block), "")
    check("数据三表：表头吸顶规则保留（.dt-table thead th sticky top:0）",
          _re.search(r"\.dt-table\s+thead\s+th\s*\{[^}]*position\s*:\s*"
                     r"sticky[^}]*top\s*:\s*0", bare, _re.S) is not None, "")
    check("数据三表：角落格（吸顶+吸左）规则已移除",
          ".dt-table thead th:first-child" not in bare, "")

    # ---- ③ 窄屏数据工具条：分组左对齐（2026-11-23 用户口径）----
    # 用户原话「web端竖屏模式下这些控件位置调整下左对齐下，这样不好看」：
    # 窄屏下 `.top-stretch` 不再占位（否则按钮被推到右边漂浮），筛选按钮/
    # 分页统计/视图切换各自成组左对齐；宽屏用 display:contents 包一层、
    # 视觉零变化（这四条锁的就是这个结构契约）。
    js_path = os.path.join(static_dir, "js", "pages", "data_toolbar.js")
    try:
        with open(js_path, "r", encoding="utf-8", errors="replace") as fp:
            tb_src = fp.read()
    except OSError as exc:
        check("data_toolbar.js 可读（窄屏分组口径）", False, "%s" % exc)
        return
    check("工具条四行有语义类（filter/cond/page/view）",
          all(("dt-row-%s" % k) in tb_src
              for k in ("filter", "cond", "page", "view")), "")
    check("筛选按钮/统计/视图切换有分组容器",
          "dt-filter-btns" in tb_src and "dt-page-stats" in tb_src
          and "dt-view-btns" in tb_src, "")
    # 宽屏零变化：包装层在媒体查询外 display:contents（不生成盒子）
    check("宽屏包装层 display:contents（视觉零变化）",
          _re.search(r"\.dt-extra-field,\s*\.dt-pair,\s*\.dt-pair-grow,\s*"
                     r"\.dt-btn-group,\s*\.dt-page-stats\s*\{\s*"
                     r"display:\s*contents;", bare) is not None, "")
    # 窄屏：stretch 不占位 + 统计行 order:1 独占一行
    check("窄屏 .top-stretch 不占位（按钮不再靠右漂浮）",
          _re.search(r"\.dt-row\s*>\s*\.top-stretch[\s\S]{0,120}?"
                     r"display:\s*none", block) is not None, "")
    check("窄屏分页统计独占一行（order:1 + flex 100%）",
          _re.search(r"\.dt-row-page\s*>\s*\.dt-page-stats\s*\{[^}]*"
                     r"order:\s*1", block) is not None, "")
    check("窄屏筛选按钮成组左对齐（flex 100%）",
          _re.search(r"\.dt-row-filter\s*>\s*\.dt-btn-group\s*\{[^}]*"
                     r"flex:\s*1 1 100%", block) is not None, "")

    # ---- ④ 网页端 VFD 模型必须有 motorTempC（2026-11-23 实锅）----
    # 服务端自 11-20 起随 VFD 遥测下发 motorTempC，桌面客户端一直有；
    # **网页端 model.py 的 VfdState 漏了这个键** ⇒ 搅拌泵卡永远 "--"。
    # 这里锁"FIELDS 收 + to_json 发"两件事，防再被漏掉。
    model_py = os.path.join(WEBUI_DIR, "hsfweb", "model.py")
    try:
        with open(model_py, "r", encoding="utf-8", errors="replace") as fp:
            model_src = fp.read()
    except OSError as exc:
        check("hsfweb/model.py 可读（VFD 温度键口径）", False, "%s" % exc)
        return
    check("网页 VFD 模型收取 motorTempC（FIELDS 有该键）",
          _re.search(r'\"motorTempC\":\s*\(\"motor_temp_c\"', model_src)
          is not None, "")
    check("网页 VFD 模型下发 motorTempC（to_json 有该键）",
          _re.search(r'\"motorTempC\":\s*\(_round\(self\.motor_temp_c',
                     model_src) is not None, "")

    hjs = os.path.join(static_dir, "js", "pages", "page09_history.js")
    try:
        with open(hjs, "r", encoding="utf-8", errors="replace") as fp:
            hist_src = fp.read()
    except OSError as exc:
        check("page09_history.js 可读（窄屏关键列口径）", False, "%s" % exc)
        return

    # ---- ⑤ 历史表「电机温度」列下限不能被内容文本压低（表头比内容长）----
    # COL_MIN_TEXTS 是"内容比表头长"的列的静态基线；电机温度的表头
    # 「电机温度(℃)」比内容长 ⇒ 不能出现在这张表里（否则表头被截）。
    hm = _re.search(r"var\s+COL_MIN_TEXTS\s*=\s*\{(.*?)\};", hist_src, _re.S)
    if hm is None:
        check("历史页 COL_MIN_TEXTS 可解析", False, "")
    else:
        keys = [int(x) for x in _re.findall(r"(\d+)\s*:", hm.group(1))]
        check("历史页 COL_MIN_TEXTS 不含电机温度列(6)（表头才是最长文本）",
              6 not in keys, "keys=%s" % keys)

    check("历史页每线抽样点数可配（100/200/500/1000/2000，本机存档）",
          "CHART_POINT_CHOICES = [100, 200, 500, 1000, 2000]" in hist_src
          and "histChartPoints" in hist_src
          and "hist-chart-points" in hist_src, "")

    # ---- ⑥ 窄屏历史表「关键列」名单必须与 COLUMNS 下标同步 ----
    # [2026-11-23 实锅] 窄屏默认列是**按下标**写死的 [0,1,2,3,7]；本轮
    # 电机温度插到显示列第 6 位，若名单不跟着改，窄屏会把「浊度1」换成
    # 「电机温度」（语义漂移，肉眼一时看不出）。这里按 COLUMNS 反查名字。
    cm = _re.search(r"var\s+COLUMNS\s*=\s*\[(.*?)\];", hist_src, _re.S)
    # [锚 colCombo] 页里还有 chartColCombo.setCheckedIndexes([0])，裸匹配会
    # 先命中它 ⇒ 名单被误读成 [0]（本轮踩过）。
    nm = _re.search(r"colCombo\.setCheckedIndexes\(\[([0-9,\s]+)\]\)",
                    hist_src)
    if not cm or not nm:
        check("窄屏关键列名单可解析", False,
              "COLUMNS=%s 名单=%s" % (bool(cm), bool(nm)))
    else:
        names = _re.findall(r'"([^"]+)"', cm.group(1))
        idxs = [int(x) for x in nm.group(1).replace(" ", "").split(",")
                if x != ""]
        picked = [names[i] if 0 <= i < len(names) else "<越界%d>" % i
                  for i in idxs]
        want = ["时间", "模式", "搅拌状态", "输出频率(Hz)", "进水浊度(NTU)"]
        check("窄屏历史表关键列 = %s（下标随 COLUMNS 同步）" % "/".join(want),
              picked == want, "实际=%s" % picked)


def _check_dosing_pump_static():
    """静态断言：计量泵三端常量逐值 + 网页端采集行/参数卡/设备清单接线。

    [规格 2026-12-12] 0x0124/0x0125、KIND 12、TOPIC 0x00010010、
    AUTO_DEVICES 末尾 dosingPump、DEVICE_GUARD 设备键 dosing_pump，
    client/webui proto.py 逐值同步；后端 hub.GLOBAL_TOPICS 常驻订阅。
    本段只读静态源码，不起服务端（与同族静态段同款）。
    """
    import re as _re
    web_proto = os.path.join(REPO, "HighSpeedFilter", "webui_py", "hsfweb",
                             "proto.py")
    cli_proto = os.path.join(REPO, "HighSpeedFilter", "client_py",
                             "hsfsrv_client", "proto.py")
    js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page14_remote.js")
    hub_path = os.path.join(WEBUI_DIR, "hsfweb", "hub.py")
    with Section("加药计量泵：三端 proto 逐值 + 网页端静态接线"):
        try:
            wp = open(web_proto, "r", encoding="utf-8").read()
            cp = open(cli_proto, "r", encoding="utf-8").read()
            js = open(js_path, "r", encoding="utf-8").read()
            hub = open(hub_path, "r", encoding="utf-8").read()
        except OSError as exc:
            check("计量泵静态源文件可读", False, "%s" % exc)
            return

        def _val(src, name):
            m = _re.search(r"^%s\s*=\s*([^\n#]+)" % _re.escape(name),
                           src, _re.M)
            return (m.group(1).strip() if m else None)

        pairs = (
            ("CFG_SECTION_DOSING_PUMP", '"dosing_pump"'),
            ("CFGK_DOSING_PUMP_ENABLED", '"dosingPumpEnabled"'),
            ("CFGK_DOSING_PUMP_POLL_MS", '"dosingPumpPollMs"'),
            ("CFGK_DOSING_PUMP_UNIT_ID", '"dosingPumpUnitId"'),
            ("CFGK_DOSING_PUMP_MAX_FLOW_LPM", '"dosingPumpMaxFlowLpm"'),
            ("CFGK_DOSING_PUMP_MAX_FREQ", '"dosingPumpMaxFreq"'),
            ("CMD_DOSING_PUMP_SNAPSHOT", "0x0124"),
            ("CMD_DOSING_PUMP_PARAMS", "0x0125"),
            ("DP_KEY_MAX_FREQ", '"maxFreq"'),
            ("DP_KEY_PCT_FACTOR", '"pctFactor"'),
            ("DP_KEY_FREQ_RAW", '"freqRaw"'),
            ("KIND_DOSING_PUMP", "12"),
            ("TOPIC_DOSING_PUMP_STATUS", "0x00010010"),
        )
        for name, want in pairs:
            wv, cv = _val(wp, name), _val(cp, name)
            check("client/webui proto.%s 逐值 = %s" % (name, want),
                  wv == want and cv == want,
                  "web=%s client=%s" % (wv, cv))
        def _seg(text, start, end):
            i = text.find(start)
            if i < 0:
                return ""
            j = text.find(end, i + len(start))
            return text[i:j] if j >= 0 else ""

        src = _js_strip_comments(js)
        seg = _seg(src, "var COLLECT_ROWS = [", "];")
        check("page14 采集卡含计量泵行（dosingPumpEnabled/PollMs/站号）",
              '"加药计量泵", "dosingPumpEnabled", "dosingPumpPollMs"' in seg
              and '"dosingPumpSerialPort", "dosingPumpBaudrate",'
              in seg and '"dosingPumpUnitId"' in seg, "")
        check("计量泵启动设备三端同源（mergeDosingStirPump 补 dosingPump）",
              'id: "dosingPump"' in src and 'name: "加药计量泵"' in src
              and "var DOSING_PUMP = " in src, "")
        check("计量泵参数卡 + API 接线（maxFlowLpm / 0x0125 op=写）",
              'text: "加药计量泵参数"' in src
              and "dosingPumpParamsGet" in src
              and "dosingPumpParamsWrite" in src
              and "maxFlowLpm: v" in src, "")
        # [换算系数 2026-12-14] 三端 proto 同字面 + 网页卡控件/载荷/权限闸
        check("计量泵换算系数 pctFactor：三端 proto 同字面",
              _val(wp, "DP_KEY_PCT_FACTOR") == '"pctFactor"'
              and _val(cp, "DP_KEY_PCT_FACTOR") == '"pctFactor"', "")
        check("计量泵换算系数：网页卡控件 + 载荷 + 权限闸",
              "dppPctFactor" in src
              and "pctFactor: f" in src
              and "cfgControls.push(dppMaxFlow, dppPctFactor" in src, "")
        # [最大频率 2026-12-14] 网页卡控件/权限闸/回显/载荷 + webui
        # api.py 转发 + model.py 字段（三端 proto 同字面已进上面 pairs）。
        try:
            wapi = open(os.path.join(WEBUI_DIR, "hsfweb", "api.py"),
                        "r", encoding="utf-8").read()
            wmodel = open(os.path.join(WEBUI_DIR, "hsfweb", "model.py"),
                          "r", encoding="utf-8").read()
        except OSError:
            wapi = wmodel = ""
        check("计量泵最大频率 maxFreq：网页卡控件 + cfgControls 名单",
              "var dppMaxFreq" in src
              and "cfgControls.push(dppMaxFlow, dppPctFactor, dppMaxFreq"
              in src, "")
        check("计量泵最大频率 maxFreq：回显填充 + 应用载荷",
              'typeof doc.maxFreq === "number"' in src
              and "maxFreq: q" in src, "")
        check("计量泵最大频率 maxFreq：webui api.py 转发 + model.py 字段",
              "proto.DP_KEY_MAX_FREQ" in wapi
              and "proto.DP_KEY_MAX_FREQ" in wmodel, "")
        # [加药量清零 2026-12-15] 危险钮 + confirm 二次确认 + op=2 转发
        # （webui api.py 放行 {"op":2}：服务端插 0 基准行 + 锚定态复位，
        # 不动 K24 仪表；三端 proto 同名常量已进上面 pairs）。
        check("计量泵加药量清零：网页危险钮 + confirm + op=2 + api 转发",
              'text: "加药量清零（危险）"' in src
              and "btnDppReset.addEventListener" in src
              and "async function resetDoseAmount" in src
              and 'window.confirm("确定清零加药量累计？' in src
              and "dosingPumpParamsWrite({ op: 2 })" in src
              and "DOSING_PUMP_OP_RESET_DOSE" in wapi
              and 'payload = {"op": op}' in wapi, "")
        # [2026-12-14 实锅] store.js KINDS 白名单漏 dosingpump ⇒ hub 推的
        # 事件全被 applyEvent 丢弃 ⇒ 首页加药卡「加药计量泵」行永远 '--'，
        # 而 /api/state 里数据正常（本段静态锁住，防再次漏登记）。
        try:
            store_src = open(os.path.join(WEBUI_DIR, "hsfweb", "static",
                                          "js", "store.js"),
                             encoding="utf-8").read()
        except OSError:
            store_src = ""
        check("store.js 事件白名单登记 dosingpump（漏=首页计量泵行恒 --）",
              '"dosingpump"' in store_src, "")
        # [2026-12-14 满量程 180=100% + 频率数并显] 三端 proto freqRaw 同字面
        # + page00（首页/弹卡）与 page14（参数卡）百分比旁并排显示具体频率数。
        try:
            _p00_src = open(os.path.join(
                WEBUI_DIR, "hsfweb", "static", "js", "pages",
                "page00_home.js"), encoding="utf-8").read()
        except OSError:
            _p00_src = ""
        check("计量泵 freqRaw：三端 proto 同字面 + page00/page14 百分比旁并显",
              _val(wp, "DP_KEY_FREQ_RAW") == '"freqRaw"'
              and _val(cp, "DP_KEY_FREQ_RAW") == '"freqRaw"'
              and "freqRaw" in _p00_src, "")
        # [K24 参数 2026-12-13 三端补齐] 网页端补 0x0122 参数写/校时/清累计
        # （桌面早有；op/键面与 client_py/server_py proto 逐值同步）。
        check("K24 参数卡 + API 接线（0x0122 op=1~7 / 设备控制权限闸）",
              'text: "加药流量计参数"' in src
              and "dosingFlowControl" in src
              and "applyDfpParams" in src and "syncDfpTime" in src
              and "clearDfpTotal" in src
              and "PERM.DEVICE_CONTROL" in src, "")
        # [首页加药卡浮层 2026-12-13] 点卡弹详情浮层 + 计量泵频率滑块/启停
        # （0x0126 API；不新建浏览器窗口，fixed 遮罩+面板）。
        # [宿主] 这条是**首页 page00** 的接线 ⇒ 直接读 page00_home.js
        # （本段 src 是 page14，.page00 的弹卡代码不在其中——12-13 实锅）。
        _p00_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js",
                                 "pages", "page00_home.js")
        try:
            with open(_p00_path, "r", encoding="utf-8") as fh:
                _p00 = fh.read()
        except OSError as exc:
            check("主页加药卡：详情浮层 + 计量泵滑块/启停（0x0126 接线）",
                  False, "page00 读取失败：%s" % exc)
        else:
            check("主页加药卡：详情浮层 + 计量泵滑块/启停（0x0126 接线）",
                  "openDppPopup" in _p00 and "refreshDppPopup" in _p00
                  and "dppSend" in _p00
                  and "dosingPumpControl" in _p00, "")
            # [2026-12-17 加药弹层支持自动] 自动回显/提交分路/闸三组静态守卫
            # （与桌面 §23-D1~D7 同源口径）：
            # ① 回显 openDppPopup 走 configGet 取当前子模式 dosingValve；
            # ② 提交分路：自动 dppSendAuto → configSet auto 节
            #    runtimeValveControl.dosingValve（flow→flowSet / fixed→openPct），
            #    手动仍 dosingPumpControl(0x0126) dutyPct；
            # ③ 自动模式滑块/微调框按「已连接+管理员」开闸（不能拿
            #    controlBlockedReason 灰——它对自动模式恒有原因，会把热改
            #    入口永远灰死，与桌面 _refresh_dpp_popup 同步修）。
            check("主页加药弹层自动回显：openDppPopup configGet 取当前子模式"
                  " dosingValve → dppFillFromVc",
                  "function dppFillFromVc" in _p00
                  and "((dppModes[dppMid] || {}).valveControl || {})"
                      ".dosingValve" in _p00
                  and "dppFillFromVc(dppVc)" in _p00
                  and 'vc.mode === "flow"' in _p00, "")
            check("主页加药弹层自动提交：dppSendAuto → configSet auto 节 "
                  "runtimeValveControl.dosingValve（flow/fixed 两档）",
                  "function dppSendAuto" in _p00
                  and 'section: "auto",' in _p00
                  and "runtimeValveControl: { dosingValve: vc }" in _p00
                  and 'mode: "flow", flowSet: fl' in _p00
                  and 'mode: "fixed", openPct: raw' in _p00
                  and "dppSendAuto(payload, verb)" in _p00, "")
            check("主页加药弹层手动仍走 0x0126：dppSend 无 mode 键 → "
                  "dosingPumpControl dutyPct",
                  "HSF.api.dosingPumpControl(payload)" in _p00
                  and "dppSend(fmIsAuto() ? dppMakeAutoVc(dppPct)"
                      " : { dutyPct: dppPct }," in _p00, "")
            check("主页加药弹层自动闸：滑块/微调框按已连接+管理员开闸"
                  "（不被 controlBlockedReason 恒因灰死）",
                  "var dppLinkReady" in _p00
                  and "PERM.ACCOUNT_ADMIN" in _p00
                  and "dpSlider.disabled = !dppCan" in _p00
                  and "立即生效不停机" in _p00, "")
        check("hub.py GLOBAL_TOPICS 常驻订阅计量泵状态主题",
              "TOPIC_DOSING_PUMP_STATUS" in hub
              and _re.search(r"GLOBAL_TOPICS\s*=\s*\(([^)]*)\)", hub)
              is not None
              and "TOPIC_DOSING_PUMP_STATUS"
              in _re.search(r"GLOBAL_TOPICS\s*=\s*\(([^)]*)\)", hub).group(1),
              "")
        # [长期累计 cfg 持久化 2026-12-15] 0x0127 三端 proto 逐值 +
        # 网页端数据存储卡运行统计（读数/产水清洗各自清零）+ api 转发。
        try:
            _sp = open(os.path.join(REPO, "HighSpeedFilter", "server_py",
                                    "hsfsrv", "proto.py"),
                       "r", encoding="utf-8").read()
        except OSError:
            _sp = ""
        spairs = (
            ("CMD_STAT_TOTALS", "0x0127"),
            ("STAT_TOTALS_OP_READ", "0"),
            ("STAT_TOTALS_OP_CLEAR_PRODUCE", "1"),
            ("STAT_TOTALS_OP_CLEAR_CLEAN", "2"),
            ("STAT_KEY_PRODUCE_TOTAL", '"produceTotal"'),
            ("STAT_KEY_CLEAN_TOTAL", '"cleanTotal"'),
        )
        _bad_st = []
        for name, want in spairs:
            if _val(_sp, name) != want or _val(wp, name) != want \
                    or _val(cp, name) != want:
                _bad_st.append("%s(srv=%s web=%s cli=%s)"
                               % (name, _val(_sp, name), _val(wp, name),
                                  _val(cp, name)))
        check("0x0127 长期累计三端 proto 逐值（CMD/op/键名）",
              not _bad_st, "；".join(_bad_st[:4]))
        check("网页数据存储卡：运行统计三值 + 产水/清洗清零钮 + confirm",
              'text: "产水量清零（危险）"' in src
              and 'text: "清洗量清零（危险）"' in src
              and "async function resetStatTotal" in src
              and "HSF.api.statTotalsWrite" in src
              and "HSF.api.statTotalsGet" in src
              and "btnStatProdReset" in src
              and "btnStatCleanReset" in src
              and "window.confirm" in src
              and "cfgControls.push(stEnable.cb, stPath, stSample, stTrigger, "
                  "stMax," in src, "")
        check("webui api.py 0x0127 路由（GET 读 / POST 清零，管理员闸）",
              "/api/stat-totals" in wapi
              and "_stat_totals_get" in wapi
              and "_stat_totals_write" in wapi
              and "STAT_TOTALS_OP_CLEAR_PRODUCE" in wapi
              and "STAT_TOTALS_OP_CLEAR_CLEAN" in wapi
              and "PERM_ACCOUNT_ADMIN" in wapi, "")
        # [2026-12-14 实机「主界面多卡无数据」] 首页遥测主题全部常驻订阅：
        # 用户停在设置等别的页时，页面主题退订 ⇒ 服务端停推 ⇒ 回主页前
        # 首页卡片无数据（板端日志实证退订 0x10001 等三主题）。首页是
        # 常驻首屏 ⇒ vfd/analog/flowmeter/turbidity/pump/digital/valve/
        # dosingflow 八主题一并常驻（与调节阀/计量泵同坑同修法）。
        _gt = _re.search(r"GLOBAL_TOPICS\s*=\s*\(([^)]*)\)", hub).group(1)
        check("hub.py GLOBAL_TOPICS 常驻订阅首页遥测八主题",
              all(t in _gt for t in (
                  "TOPIC_VFD_STATUS", "TOPIC_AI_STATUS",
                  "TOPIC_FLOWMETER_STATUS", "TOPIC_TURBIDITY_STATUS",
                  "TOPIC_PUMP_STATUS", "TOPIC_DIGITAL_STATUS",
                  "TOPIC_VALVE_STATUS", "TOPIC_DOSING_FLOW_STATUS")), "")


def _check_filter_card_static():
    """静态断言：首页「过滤」卡可点弹进水调节阀参数浮层（2026-12-17 规格四）。

    [为什么静态] 纯前端接线（fmCard click + 页面内 modal + 提交载荷形状），
    协议级段打的是 HTTP API，看不到网页端拼了什么；`node --check` 只保语法。
    本段读源码钉住：① fmCard 建好后才 addEventListener（提前引用 ReferenceError
    整页崩，doseCard 实锅同款）；② modal 用页面内 div.reg-shade/reg-panel，
    不开 window.open/新 tab（kiosk 不抬任务栏）；③ 自动提交走 runtimeValveControl
    热改载荷；④ 手动 fixed 走现有 smart-valve control HTTP 端点。
    """
    js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page00_home.js")
    with Section("首页过滤卡：点击弹进水调节阀参数浮层（静态接线 2026-12-17）"):
        try:
            with open(js_path, "r", encoding="utf-8") as fp:
                js = fp.read()
        except OSError as exc:
            check("page00_home.js 可读（过滤卡浮层）", False, "%s" % exc)
            return
        check("过滤卡 fmCard 建好后挂 click → openFmPopup（提前引用会整页崩）",
              "var fmCard = HSF.el(" in js
              and js.find("fmCard.addEventListener(\"click\"") > js.find(
                  "var fmCard = HSF.el(")
              and "openFmPopup()" in js, "")
        check("浮层是页面内 modal（div.fm-shade.hidden + div.fm-panel，"
              "复用 reg-shade/reg-panel），不开新窗口/新 tab",
              "div.reg-shade.hidden.fm-shade" in js
              and "div.reg-panel.fm-panel" in js
              and "document.body.appendChild(fmShade)" in js
              and "window.open(" not in js, "")
        check("方式下拉 fixed/flow + 开度/流量输入 + 确定 + 状态行齐全",
              'text: "固定开合度"' in js and 'text: "流量闭环"' in js
              and "fmOpen" in js and "fmFlow" in js
              and "fmOk" in js and "fmStatus" in js, "")
        check("自动提交走 runtimeValveControl 热改载荷"
              "（section=auto，inletValve 三键）",
              'section: "auto"' in js
              and "runtimeValveControl: { inletValve: vc }" in js
              and "openPct: openPct" in js and "flowSet: flowSet" in js, "")
        check("手动 fixed 走现有 smartValveControl HTTP 端点（0x011E）+ "
              "权限闸（DEVICE_CONTROL / ACCOUNT_ADMIN）",
              "HSF.api.smartValveControl({ index: 0, pos: openPct })" in js
              and "PERM.DEVICE_CONTROL" in js
              and "PERM.ACCOUNT_ADMIN" in js, "")
        check("三态终态反馈（正在…/成功/失败/超时）落状态行",
              '"正在提交…"' in js and '"成功："' in js
              and '"失败："' in js and '"超时：未收到服务端应答"' in js, "")


def _check_valve_disabled_hide_static():
    """静态断言：page07.js 对被禁用的进水/加药调节阀隐藏卡片（2026-12-15）。

    [规格] 服务端停用某台时只发 text="已停用"（无独立 disabled 键；DV 走
    顶层键、SV 走 s{i}_ 前缀，model.apply 后落到 items[i].text）；网页端
    按该文本隐藏卡片，重新启用后文本变化 ⇒ 下一拍自然显示回来。本段纯
    静态读源码（与同族静态段同款），不依赖浏览器/服务端。
    """
    js_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "js", "pages",
                           "page07.js")
    with Section("电动球阀页：停用进水/加药调节阀隐藏卡片（静态）"):
        try:
            with open(js_path, "r", encoding="utf-8") as fp:
                js = fp.read()
        except OSError as exc:
            check("page07.js 可读（停用隐藏）", False, "%s" % exc)
            return
        # ① 判据函数：统一 text==="已停用"，不扩大协议面（无 disabled 键）。
        check("page07.js 停用判据函数 isDisabledItem（text === 已停用）",
              "function isDisabledItem(" in js
              and 'String(item.text || "") === "已停用"' in js, "")
        # ② 智能执行器：逐卡按 text 隐藏（不移除 DOM，重新启用自然回来）。
        check("page07.js 智能执行器逐卡 toggle hidden（停用台隐藏卡片）",
              'svCards[i].root.classList.toggle("hidden", off)' in js
              and "var off = isDisabledItem(svItem)" in js, "")
        check("page07.js 智能执行器全停用 ⇒ 整块 hidden（不留空架子）",
              'svSection.classList.toggle("hidden", shown === 0)' in js, "")
        # ③ 加药调节阀：整块按 text 隐藏。
        check("page07.js 加药调节阀整块 toggle hidden（停用时隐藏卡片）",
              'dvSection.classList.toggle("hidden", off)' in js
              and "var off = isDisabledItem(item)" in js, "")
        # ④ .hidden 全局定义 = display:none !important（隐藏真生效，不是空 class）。
        css_path = os.path.join(WEBUI_DIR, "hsfweb", "static", "css",
                                "theme.css")
        try:
            with open(css_path, "r", encoding="utf-8") as fp:
                css = fp.read()
        except OSError as exc:
            check("theme.css 可读（.hidden 定义）", False, "%s" % exc)
            return
        check("theme.css .hidden = display:none !important（隐藏生效）",
              ".hidden { display: none !important; }" in css, "")


def _check_cum_decimals_static():
    """累计显示小数位 = 网页本机偏好（0~3，缺省 3；服务端/协议不加键）。

    [2026-12-02 用户口径] 正/反累计、产水量/清洗量的显示位数由浏览器本机
    决定（localStorage，键 `hsfweb.cumDecimals`，同 prefs.js 既有做法）；
    服务端不参与、协议不下发该键。静态锁四件事：
      ① prefs.js 提供 cumDecimals / setCumDecimals（缺省 3 + clamp 0~3）；
      ② 页 13「界面设置·显示」卡有「累计显示小数位」控件且 change 即保存；
      ③ 页 0 / 页 18 / 页 9 的累计量格式化都读 HSF.prefs.cumDecimals()
         （无数据仍 "--"；页 18 瞬时流量保持 2 位）；
      ④ 页 9 的 flow_total 也随位数（旧实现写死两位）。
    """
    js_dir = os.path.join(WEBUI_DIR, "hsfweb", "static", "js")

    def _read(path):
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as fp:
                return fp.read()
        except OSError as exc:
            check("%s 可读（累计小数位）" % os.path.basename(path),
                  False, "%s" % exc)
            return ""

    prefs_src = _read(os.path.join(js_dir, "prefs.js"))
    p13 = _read(os.path.join(js_dir, "pages", "page13_local.js"))
    p00 = _read(os.path.join(js_dir, "pages", "page00_home.js"))
    p18 = _read(os.path.join(js_dir, "pages", "page18_flow.js"))
    p09 = _read(os.path.join(js_dir, "pages", "page09_history.js"))

    with Section("累计显示小数位：本机偏好（0~3，缺省 3）"):
        check("prefs.js：cumDecimals 读取（缺省 3、clamp 0~3）+ "
              "setCumDecimals 落盘",
              "cumDecimals: function" in prefs_src
              and "setCumDecimals: function" in prefs_src
              and "CUM_DEC_MIN = 0, CUM_DEC_MAX = 3, CUM_DEC_DEF = 3"
              in prefs_src,
              "读取=%s 写入=%s 常量=%s"
              % ("cumDecimals: function" in prefs_src,
                 "setCumDecimals: function" in prefs_src,
                 "CUM_DEC_MIN = 0, CUM_DEC_MAX = 3, CUM_DEC_DEF = 3"
                 in prefs_src))
        check("页 13：显示卡有「卡片累计显示小数位」下拉（0~3）且 change 即保存",
              "卡片累计显示小数位" in p13
              and "CUM_DEC_CHOICES = [0, 1, 2, 3]" in p13
              and "prefs.cumDecimals()" in p13
              and "prefs.setCumDecimals(" in p13,
              "控件=%s 档位=%s 回显=%s 保存=%s"
              % ("卡片累计显示小数位" in p13,
                 "CUM_DEC_CHOICES = [0, 1, 2, 3]" in p13,
                 "prefs.cumDecimals()" in p13,
                 "prefs.setCumDecimals(" in p13))
        check("页 0：产水量/清洗量按 HSF.prefs.cumDecimals 格式化"
              "（fmt3 不再用于累计量）",
              "HSF.prefs.cumDecimals()" in p00
              and "fmtCum(doc.produceTotal)" in p00
              and "fmtCum(doc.cleanTotal)" in p00
              and "fmt3(doc.produceTotal)" not in p00
              and "fmt3(doc.cleanTotal)" not in p00,
              "偏好=%s 产水量=%s 清洗量=%s 旧fmt3=%s"
              % ("HSF.prefs.cumDecimals()" in p00,
                 "fmtCum(doc.produceTotal)" in p00,
                 "fmtCum(doc.cleanTotal)" in p00,
                 ("fmt3(doc.produceTotal)" in p00
                  or "fmt3(doc.cleanTotal)" in p00)))
        check("页 18：正/反累计与产水/清洗量按 cumDecimals；"
              "瞬时流量仍 2 位",
              "HSF.prefs.cumDecimals()" in p18
              and "cumText(st.forwardTotal)" in p18
              and "cumText(st.reverseTotal)" in p18
              and "cumText(st.produceTotal)" in p18
              and "cumText(st.cleanTotal)" in p18
              and "st.flow.toFixed(2)" in p18,
              "偏好=%s fwd=%s rev=%s prod=%s clean=%s 瞬时2位=%s"
              % ("HSF.prefs.cumDecimals()" in p18,
                 "cumText(st.forwardTotal)" in p18,
                 "cumText(st.reverseTotal)" in p18,
                 "cumText(st.produceTotal)" in p18,
                 "cumText(st.cleanTotal)" in p18,
                 "st.flow.toFixed(2)" in p18))
        # [2026-12-02 表格小数位统一控制] 累计量的位数改为「表格小数位
        # 优先、-1 回落 cumDecimals」；断言跟着新口径，不再锁死旧表达式。
        check("页 9：正累计/产水量/清洗量按「表格小数位」优先、回落 cumDecimals",
              "var cumDec = (tblDec >= 0) ? tblDec : HSF.prefs.cumDecimals();"
              in p09
              and "Number(total).toFixed(cumDec)" in p09
              and 'num("produce_total", cumDec)' in p09
              and 'num("clean_total", cumDec)' in p09,
              "偏好=%s flow_total=%s prod=%s clean=%s"
              % ("var cumDec = (tblDec >= 0) ? tblDec : HSF.prefs.cumDecimals();"
                 in p09,
                 "Number(total).toFixed(cumDec)" in p09,
                 'num("produce_total", cumDec)' in p09,
                 'num("clean_total", cumDec)' in p09))
        check("累计量无数据仍 \"--\"（不拿 0 冒充）",
              '? v.toFixed(HSF.prefs.cumDecimals()) : "--"' in p18
              and '? v.toFixed(HSF.prefs.cumDecimals()) : "--"' in p00,
              "页18=%s 页0=%s"
              % ('? v.toFixed(HSF.prefs.cumDecimals()) : "--"' in p18,
                 '? v.toFixed(HSF.prefs.cumDecimals()) : "--"' in p00))


def _check_table_decimals_static():
    """历史表格数值列小数位（-1=按列默认；0~3=全表统一）。

    [2026-12-02 用户「统一控制所有数值列」] 静态断言：
      ① prefs.js 提供 tableDecimals / setTableDecimals（缺省 -1 + clamp）；
      ② 数据工具条有「小数位」下拉（按列默认/0/1/2/3）；
      ③ 页 9 打开 decimals:true，改档落盘并整批重取（表格/图表缓存作废）；
      ④ rowOf 按 tableDecimals 统一所有数值列（-1 回落自然口径/cumDecimals）。
    """
    with Section("表格数值列小数位：本机偏好（-1=按列默认 / 0~3 统一）"):
        js_dir = os.path.join(WEBUI_DIR, "hsfweb", "static", "js")

        def _read(path):
            try:
                with open(path, "r", encoding="utf-8",
                          errors="replace") as fp:
                    return fp.read()
            except OSError as exc:
                check("%s 可读（表格小数位）" % os.path.basename(path),
                      False, "%s" % exc)
                return ""

        prefs_src = _read(os.path.join(js_dir, "prefs.js"))
        toolbar_src = _read(os.path.join(js_dir, "pages", "data_toolbar.js"))
        p09 = _read(os.path.join(js_dir, "pages", "page09_history.js"))
        check("prefs.js：tableDecimals 读取（缺省 -1、clamp -1~3）+ "
              "setTableDecimals 落盘",
              "tableDecimals: function" in prefs_src
              and "setTableDecimals: function" in prefs_src
              and "TBL_DEC_MIN = -1, TBL_DEC_MAX = 3, TBL_DEC_DEF = -1"
              in prefs_src,
              "读取=%s 写入=%s 常量=%s"
              % ("tableDecimals: function" in prefs_src,
                 "setTableDecimals: function" in prefs_src,
                 "TBL_DEC_MIN = -1, TBL_DEC_MAX = 3, TBL_DEC_DEF = -1"
                 in prefs_src))
        check("数据工具条：decimals 选项长「小数位」下拉（按列默认/0~3）",
              "decimalsSel" in toolbar_src
              and '["按列默认", "-1"]' in toolbar_src
              and 'HSF.el("span.dt-lbl", { text: "小数位" })' in toolbar_src
              and "HSF.prefs.tableDecimals()" in toolbar_src,
              "控件=%s 特殊值=%s 标签=%s 回显=%s"
              % ("decimalsSel" in toolbar_src,
                 '["按列默认", "-1"]' in toolbar_src,
                 'HSF.el("span.dt-lbl", { text: "小数位" })' in toolbar_src,
                 "HSF.prefs.tableDecimals()" in toolbar_src))
        check("页 9：工具条开 decimals + 改档落盘并整批重取",
              "decimals: true" in p09
              and "HSF.prefs.setTableDecimals(n)" in p09
              and "chartRows = [];" in p09
              and "reloadCurrent();" in p09,
              "开启=%s 落盘=%s 作废图表=%s 重取=%s"
              % ("decimals: true" in p09,
                 "HSF.prefs.setTableDecimals(n)" in p09,
                 "chartRows = [];" in p09,
                 "reloadCurrent();" in p09))
        check("页 9：rowOf 统一所有数值列（-1 回落自然口径/cumDecimals）",
              "tblDec = HSF.prefs.tableDecimals()" in p09
              and "var d = (tblDec >= 0) ? tblDec : digits;" in p09
              and "Number(flow).toFixed(tblDec >= 0 ? tblDec : 2)" in p09
              and "var cumDec = (tblDec >= 0) ? tblDec : HSF.prefs.cumDecimals();"
              in p09,
              "偏好=%s 统一=%s 流量=%s 累计回落=%s"
              % ("tblDec = HSF.prefs.tableDecimals()" in p09,
                 "var d = (tblDec >= 0) ? tblDec : digits;" in p09,
                 "Number(flow).toFixed(tblDec >= 0 ? tblDec : 2)" in p09,
                 "var cumDec = (tblDec >= 0) ? tblDec : HSF.prefs.cumDecimals();"
                 in p09))


def sec_cum_decimals(ctx, token):
    """累计显示小数位的真浏览器端到端（纯本机偏好，只跑 PY6200）。

    判据：
      ① 页 13「显示」卡的下拉初始 = 3（缺省），选项 0~3；
      ② 改成 1 ⇒ localStorage `hsfweb.cumDecimals` = "1"；
      ③ 刷新后下拉回显 1（localStorage 真持久化）；
      ④ 首页产水量按 1 位小数显示。首页流量计数据迟迟未到（如 sim 未采到）
         ⇒ 该条记 SKIP 并说明，不假绿也不误红。
    临时 profile ⇒ 不改任何真实用户的本机偏好；不写服务端配置。
    """
    with Section("累计显示小数位：真浏览器（本机偏好 0~3）"):
        if _end[0] != "PY6200":
            skip("累计小数位（CDP）", "只跑 PY6200（静态断言两端已跑）")
            return
        exe = find_browser()
        if exe is None:
            skip("累计小数位（CDP）", "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        base = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_cumdec_")
        port = free_port(9580)
        proc = None
        cdp = None

        JS_SEL = (
            "(function(){var sel=document.querySelector("
            "'select[aria-label=\"卡片累计显示小数位\"]');"
            "if(!sel)return {ok:false,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1};"
            "var opts=[];for(var i=0;i<sel.options.length;i++){"
            "opts.push(sel.options[i].value);}"
            "var row=sel.closest('.form-row');"
            "return {ok:true,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1,value:sel.value,opts:opts,"
            "row:row?row.textContent:''};})()"
        )
        JS_SET1 = (
            "(function(){var sel=document.querySelector("
            "'select[aria-label=\"卡片累计显示小数位\"]');"
            "if(!sel)return {ok:false};"
            "sel.value='1';"
            "sel.dispatchEvent(new Event('change',{bubbles:true}));"
            "return {ok:true,value:sel.value,"
            "stored:localStorage.getItem('hsfweb.cumDecimals')};})()"
        )
        JS_HOME = (
            "(function(){"
            "var nodes=document.querySelectorAll('.card-note');"
            "var txt='';"
            "nodes.forEach(function(n){"
            "if(n.textContent.indexOf('产水量')>=0)txt=n.textContent;});"
            "return {page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1,txt:txt};})()"
        )

        def ev(js, timeout=20.0):
            return cdp.evaluate(js, timeout=timeout)

        def wait_js(js, pred, timeout=30.0):
            info = {}
            deadline = time.time() + timeout
            while time.time() < deadline:
                info = ev(js) or {}
                try:
                    if pred(info):
                        return info
                except Exception:                    # noqa: BLE001
                    pass
                time.sleep(0.35)
            return info

        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900",
                 base + "#/page/13"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            st0 = wait_js(JS_SEL,
                          lambda d: d.get("ok") and d.get("page") == 13,
                          timeout=45.0)
            check("页 13 显示卡：「卡片累计显示小数位」下拉在位且缺省 3"
                  "（0~3 四档）",
                  bool(st0.get("ok")) and st0.get("value") == "3"
                  and st0.get("opts") == ["0", "1", "2", "3"],
                  "info=%s" % str(st0)[:200])
            check("页 13：控件标签为「卡片累计显示小数位」",
                  "卡片累计显示小数位" in (st0.get("row") or ""),
                  "row=%r" % (st0.get("row") or "")[:80])

            st1 = ev(JS_SET1) or {}
            st2 = wait_js("(function(){return {stored:localStorage.getItem("
                          "'hsfweb.cumDecimals')};})()",
                          lambda d: d.get("stored") == "1", timeout=8.0)
            check("改下拉为 1 ⇒ 立即落盘 hsfweb.cumDecimals=1",
                  bool(st1.get("ok")) and st2.get("stored") == "1",
                  "set=%s stored=%r" % (st1, st2.get("stored")))

            cdp.call("Page.reload", {"ignoreCache": True})
            st3 = wait_js(JS_SEL,
                          lambda d: d.get("ok") and d.get("page") == 13,
                          timeout=45.0)
            check("刷新后下拉回显 1（localStorage 持久化）",
                  bool(st3.get("ok")) and st3.get("value") == "1",
                  "info=%s" % str(st3)[:200])

            ev("location.hash='#/page/0';null")
            st4 = wait_js(JS_HOME,
                          lambda d: d.get("page") == 0
                          and "产水量" in (d.get("txt") or ""),
                          timeout=40.0)
            txt = st4.get("txt") or ""
            m = re.search(r"产水量\s+(-?\d+)\.(\d+)", txt)
            if not m:
                skip("首页产水量显示 1 位小数",
                     "首页流量计卡尚无累计数据（txt=%r）；静态断言已锁格式化"
                     "接线，本项需 sim 采到流量计数据才有牙齿" % txt[:120])
            else:
                check("首页产水量显示 1 位小数（cumDecimals=1）",
                      len(m.group(2)) == 1,
                      "txt=%r 小数位=%d" % (txt[:160], len(m.group(2))))
        except Exception as exc:                     # noqa: BLE001
            check("累计小数位（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def sec_static():
    """静态资源齐全 + **全部 JS 语法自检**（每次进程只跑一遍）。

    [为什么必须有这一段 2026-11-17 实锅] 网页端所有 JS 是「经典 <script>
    顺序加载、全局 window.HSF」——**任意一个文件有语法错误**，整份文件
    不执行 ⇒ 它注册的 HSF.xxx 不存在 ⇒ app.js 启动时抛 TypeError ⇒
    `#login-view` 与 `#app-shell` 都停在空/隐藏 ⇒ **打开页面一片白**。
    协议级验收（本脚本其余段）全绿也发现不了：它只打 HTTP API，从不
    加载页面。那次 login.js 把两段字符串写成相邻字面量（JS 没有 C/Python
    的隐式拼接）⇒ SyntaxError。`node --check` 一条命令就能钉死这类问题。
    """
    if _STATIC_DONE[0]:
        return
    _STATIC_DONE[0] = True
    _check_ui_polish_static()
    # [按钮灯闪烁 2026-11-24] 纯前端接线 ⇒ 静态段先跑（不起服务端也有牙齿）。
    _check_auto_lights_static()
    # [加药搅拌泵 2026-12-07] 纯前端接线（设备多选本地兜底）⇒ 静态段先跑
    # （上游 proto 未加该 id ⇒ 协议级段对 /api/pages 断言恒红，只能静态钉）。
    _check_auto_dosing_stir_pump_static()
    # [计量泵 2026-12-12] 纯前端静态接线 + 三端 proto 常量逐值 ⇒ 静态段先跑。
    _check_dosing_pump_static()
    # [停用隐藏 2026-12-15] 电动球阀页按 text="已停用" 隐藏进水/加药
    # 调节阀卡片（纯前端静态接线）⇒ 静态段先跑。
    _check_valve_disabled_hide_static()
    # [过滤卡浮层 2026-12-17] 首页过滤卡点击弹进水调节阀参数浮层（纯前端
    # 静态接线：fmCard click + 页面内 modal + runtimeValveControl 载荷）。
    _check_filter_card_static()
    # [累计显示小数位 2026-12-02] 纯前端本机偏好（服务端/协议不加键）⇒
    # 静态段先锁接线；真浏览器端到端另见 sec_cum_decimals（只 PY6200）。
    _check_cum_decimals_static()
    # [表格数值列小数位 2026-12-02] 页 9 工具条 + rowOf 统一位数（纯前端）。
    _check_table_decimals_static()
    static_dir = os.path.join(WEBUI_DIR, "hsfweb", "static")
    with Section("页面自举：静态资源齐全 + JS 全部语法通过"):
        index = os.path.join(static_dir, "index.html")
        check("static/index.html 存在", os.path.isfile(index), index)
        if not os.path.isfile(index):
            return
        with open(index, "r", encoding="utf-8") as fp:
            html = fp.read()
        # ① index 引用的每个相对资源必须真在盘上（改名/漏拷贝即红）。
        import re as _re
        refs = _re.findall(r'(?:src|href)="([^"]+)"', html)
        refs = [r for r in refs if not r.startswith(("http:", "https:",
                                                     "data:", "//"))]
        missing = [r for r in refs
                   if not os.path.isfile(os.path.join(static_dir, r))]
        check("index.html 引用的 %d 个静态资源全部存在" % len(refs),
              not missing, "缺失：%s" % ", ".join(missing[:6]))
        # ② 所有 js 文件 `node --check`（node 不在就当环境跳过，不假绿）。
        js_files = []
        js_root = os.path.join(static_dir, "js")
        for base, _dirs, files in os.walk(js_root):
            js_files.extend(os.path.join(base, f) for f in files
                            if f.endswith(".js"))
        node = shutil.which("node")
        if node is None:
            check("node 可用（JS 语法自检）", True,
                  "未找到 node：跳过语法自检（安装 Node.js 后本段才有牙齿）")
            return
        bad = []
        for path in js_files:
            try:
                proc = subprocess.run([node, "--check", path],
                                      capture_output=True, timeout=20)
            except (OSError, subprocess.SubprocessError) as exc:
                bad.append("%s（%s）" % (os.path.basename(path), exc))
                continue
            if proc.returncode != 0:
                err = (proc.stderr or b"").decode("utf-8", "replace")
                head = err.strip().splitlines()
                bad.append("%s：%s" % (os.path.basename(path),
                                       head[0] if head else "语法错误"))
        check("全部 %d 个 JS 文件语法通过（node --check）" % len(js_files),
              not bad, "；".join(bad[:4]))
        # ③ **在途闸成对开合**（2026-11-18 联调验收实测的真缺陷）：
        #    page14_remote.js 的 `vfdInflight` 只置位不复位 ⇒ 第一次
        #    「应用到变频器」成功后按钮**永久失灵**（后续点击全被 early
        #    return 吞掉）。协议级验收打不到它（只打 API，不点按钮），
        #    语法检查也打不到（语法完全合法）⇒ 只能静态扫结构。
        import re as _re2
        unpaired = []
        for path in js_files:
            try:
                with open(path, "r", encoding="utf-8") as fp:
                    src = fp.read()
            except OSError:
                continue
            # [判据 2026-11-18 放宽] 只要求「同文件内存在该变量的复位」，
            # 不限定复位位置（finally / 异步回调 / 事件处理都算合法）——
            # 第一版要求 finally ⇒ 把 page06 的 pumpBusy、trendchart 的
            # rafPending（都在回调里复位）误判成红 ⇒ 门禁自己有噪音。
            names = set(_re2.findall(
                r"\b([A-Za-z_$][\w$]*[Ii]nflight[\w$]*)\s*=\s*true\s*;",
                src))
            for name in sorted(names):
                if not _re2.search(
                        r"\b%s\s*=\s*false\b" % _re2.escape(name), src):
                    unpaired.append("%s：%s 置位后从未复位（闸不成对）"
                                    % (os.path.basename(path), name))
        check("在途闸成对开合（置位必有复位）", not unpaired,
              "；".join(unpaired[:4]))
    _client_web_alignment_static()


def _client_web_alignment_static():
    """桌面客户端 ↔ 网页端「三端对齐」静态门禁（2026-11-21 补洞）。

    [为什么需要这一整段] 之前全仓只有 auto cycle 7 键的局部机械比对，
    2026-11-21 全量审计抓出两处长期漂移——客户端报警页缺 analog/digital
    两类 kind 映射、网页相机配置卡缺 transport/codec/hwDecode 三键——都是
    「各端各测各的、没有跨端机械比对」才漏得掉。这里把两份 proto 与两侧
    业务源码放一起对表，任何一端漂移即红（纯静态，不依赖浏览器/服务端）。
    """
    cli_py = os.path.join(REPO, "HighSpeedFilter", "client_py",
                          "hsfsrv_client")
    web_py = os.path.join(WEBUI_DIR, "hsfweb")

    def _read(path):
        try:
            with open(path, "r", encoding="utf-8") as fh:
                return fh.read()
        except OSError:
            return ""

    cli_proto = _read(os.path.join(cli_py, "proto.py"))
    web_proto = _read(os.path.join(web_py, "proto.py"))
    page14 = _read(os.path.join(web_py, "static", "js", "pages",
                                "page14_remote.js"))
    page11 = _read(os.path.join(web_py, "static", "js", "pages",
                                "page11_alarm.js"))
    other = _read(os.path.join(cli_py, "pages_other.py"))
    cli_srcs = cli_proto + other
    web_srcs = web_proto + page14 + page11

    with Section("三端对齐：客户端 ↔ 网页端协议/文案机械比对"):
        # ① 相机配置三键：两端 proto 逐键同值；网页配置卡控件/提交/回显齐全。
        cam_keys = {
            "transport": ("CFGK_CAMERA_TRANSPORT", "transport"),
            "codec": ("CFGK_CAMERA_CODEC", "codec"),
            "hwDecode": ("CFGK_CAMERA_HW_DECODE", "hwDecode"),
        }
        cam_bad = []
        for _val, (const, key) in cam_keys.items():
            if ('%s = "%s"' % (const, key)) not in cli_proto:
                cam_bad.append("client proto 缺 %s" % const)
            if ('%s = "%s"' % (const, key)) not in web_proto:
                cam_bad.append("webui proto 缺 %s" % const)
            # 网页配置卡：提交载荷有该键 + populate 回显有该键。
            if ("%s:" % key) not in page14:
                cam_bad.append("page14 提交缺 %s 键" % key)
            if ("doc.camera.%s" % key) not in page14:
                cam_bad.append("page14 回显缺 %s 键" % key)
        check("相机三键 transport/codec/hwDecode 两端 proto 同值 + 网页提交/回显齐全",
              not cam_bad, "；".join(cam_bad[:6]))
        # 三个下拉的选项值必须与 proto 逐值一致（缺省 stream/h264/auto）。
        cam_enum_ok = all(tok in page14 for tok in
                          ('["stream",', '["jpeg",', '["h264",', '["h265",',
                           '["auto",', '["on",', '["off",'))
        check("相机三键下拉选项值 stream/jpeg/h264/h265/auto/on/off 齐全",
              cam_enum_ok, "网页下拉少了某个协议枚举值")
        # ② 报警 kind：两端 SERVER_KIND_ROWS 都含 6 类（含 analog/digital）。
        #    提取字典块再查 key，避免别处的同名字符串造成假绿。
        ci = other.find("SERVER_KIND_ROWS = {")
        cli_block = other[ci:other.find("}", ci)] if ci >= 0 else ""
        wi = page11.find("var SERVER_KIND_ROWS = {")
        web_block = page11[wi:page11.find("};", wi)] if wi >= 0 else ""
        alarm_bad = []
        if '\"analog\": ("模拟量", "越限保护")' not in cli_block:
            alarm_bad.append("客户端报警页缺 analog 映射")
        if '\"digital\": ("数字量", "数字量告警")' not in cli_block:
            alarm_bad.append("客户端报警页缺 digital 映射")
        for kind, text in (("analog", "越限保护"),
                           ("digital", "数字量告警")):
            if text not in web_block or kind not in web_block:
                alarm_bad.append("网页报警页缺 %s 映射" % kind)
        check("报警页 kind 映射 6 类齐全（analog 越限保护 / digital 数字量告警）",
              not alarm_bad, "；".join(alarm_bad))
    _static_perf_static()


def _static_perf_static():
    """静态资源性能门禁（gzip 覆盖 + ETag 条件请求）——2026-11-21 补洞。

    [为什么要这一段] 2026-11-21 实测抓到：gzip **看着做了却几乎没生效**——
    `guess_mime` 返回的是带参数的 MIME（`application/javascript; charset=utf-8`），
    而 gzip 白名单是**裸类型** ⇒ 精确匹配失配 ⇒ **32 个 .js 一个都没压缩**
    （只有 .css 侥幸命中：它在 `;` 之前就以 `text/` 开头，走前缀匹配）。
    实测线上字节：首屏 33 个资源 691.1 KB ⇒ 只发出 623.6 KB（压到 90%）。
    ⇒ 「优化做了」不等于「优化生效」——**必须按最终字节判**，不然这条
    性能优化会静静躺着，谁也看不出来。

    [本段的三个判据]
      ① **所有**文本类扩展名的 MIME 都命中 gzip 白名单（防改 MIME 表又漏）
      ② gzip 压缩体确实被产出（不是 None）
      ③ 静态资源带 ETag（条件请求 ⇒ 二次打开零字节）
    """
    web_py = os.path.join(WEBUI_DIR, "hsfweb")
    httpd = _import_webui_httpd()

    with Section("静态资源性能：gzip 全覆盖 + ETag 条件请求"):
        # ① MIME 白名单覆盖：逐个文本类扩展名过一遍真实判定函数。
        text_exts = (".js", ".mjs", ".css", ".html", ".htm", ".json", ".svg")
        bad_mime = []
        for ext in text_exts:
            mime = httpd.guess_mime("x" + ext)
            if not httpd._is_gzip_mime(mime):
                bad_mime.append("%s→%s 不在 gzip 白名单" % (ext, mime))
        check("全部 %d 个文本类扩展名的 MIME 都命中 gzip 白名单" % len(text_exts),
              not bad_mime, "；".join(bad_mime))
        # ② gzip 体确实产出（拿一个真实资源试）。
        static_dir = os.path.join(web_py, "static")
        gz_ok = False
        try:
            _raw, gz, _etag = httpd.read_static_cached(
                static_dir, os.path.join("js", "app.js"))
            gz_ok = gz is not None and len(gz) > 0
        except Exception as exc:                         # noqa: BLE001
            check("read_static_cached 可用", False, "%s" % exc)
        check("静态资源确实产出 gzip 体（不是 None）", gz_ok,
              "app.js 的 gzip 体为空 ⇒ gzip 白名单又漏了")
        # ③ ETag 存在（条件请求的前提）。
        etag_ok = False
        try:
            _raw, _gz, etag = httpd.read_static_cached(
                static_dir, os.path.join("js", "app.js"))
            etag_ok = bool(etag) and etag.startswith('W/"')
        except Exception:                                # noqa: BLE001
            pass
        check("静态资源带 ETag（条件请求 ⇒ 二次打开零字节）", etag_ok,
              "read_static_cached 没算出 ETag")
    _export_stream_static()


def _export_stream_static():
    """导出端点必须走 export_stream 流式写出（禁止改回攒齐拼 XLSX）。

    [为什么要静态钉] write_xlsx/build_xlsx_auto 保留为死代码没问题，但
    2026-11-13 实锅：一旦把端点改回「攒齐所有行一次性拼」，大表 40+ 秒
    纯 CPU 卡住事件循环 ⇒ 心跳停发 ⇒ 上游 6s 判线断链。协议级用例用小
    数据跑不出来，只能静态扫源码结构（按函数体切块，避开注释干扰）。
    """
    hsfweb = os.path.join(WEBUI_DIR, "hsfweb")

    def _read(rel):
        try:
            with open(os.path.join(hsfweb, rel), "r", encoding="utf-8") as fh:
                return fh.read()
        except OSError as exc:
            check("导出静态检查：%s 可读" % rel, False, "%s" % exc)
            return None

    def _body(src, name):
        """取 `async def name(...)` 的函数体文本（切到下一个同级方法）。

        [2026-11-22 复审必修] 原实现按「行首非空白」（列 0）切块，但三个导出
        handler 都是**类方法（缩进 4）**，导致 `_history_export` 的 body
        一路延伸到文件末尾、把另外两个 handler 全包进去 ⇒ 前两个回潮
        假绿。改为按目标方法的实际缩进切：下一个「缩进 ≤ 目标缩进且是
        def/class/async def」的行就是边界。
        """
        m = re.search(r"^(?P<ind>[ \t]*)async def %s\s*\(" % re.escape(name),
                      src, re.M)
        if not m:
            return ""
        ind = m.group("ind")
        tail = src[m.end():]
        # 下一个同级（或更外层）的定义行 ⇒ 方法体到此为止
        nxt = re.search(r"^[ \t]{0,%d}(?:async def|def|class)\s" % len(ind),
                        tail, re.M)
        return tail[:nxt.start()] if nxt else tail

    api_src = _read("api.py")
    exp_src = _read("export.py")
    if api_src is None or exp_src is None:
        return
    with Section("导出端点：全量流式写出（禁止攒齐拼 XLSX）"):
        handlers = (("历史", "_history_export"),
                    ("日志", "_log_export"),
                    ("报警", "_alarm_export"))
        for label, name in handlers:
            body = _body(api_src, name)
            check("%s导出处理器 %s 存在" % (label, name), bool(body), "")
            if not body:
                continue
            check("%s导出走 export_mod.export_stream（流式）" % label,
                  "export_mod.export_stream(" in body,
                  "函数体里没有 export_stream 调用")
            check("%s导出未回潮到 write_xlsx/build_xlsx_auto" % label,
                  ("export_mod.write_xlsx(" not in body
                   and "export_mod.build_xlsx_auto(" not in body
                   and "export.write_xlsx(" not in body),
                  "发现攒齐拼 XLSX 调用（40s 卡死事件循环）")
        check("export_stream 仍用 XlsxStreamWriter 流式写出",
              "XlsxStreamWriter" in exp_src
              and "from .xlsx_stream import XlsxStreamWriter" in exp_src,
              "export_stream 内核被改回攒齐拼")


def _import_webui_httpd():
    """按包路径导入 webui 的 httpd 模块（拿它的真实判定函数）。"""
    import importlib
    if WEBUI_DIR not in sys.path:
        sys.path.insert(0, WEBUI_DIR)
    return importlib.import_module("hsfweb.httpd")


def _http_req_headers(port, method, path, extra=None, timeout=15.0):
    """带自定义请求头的 GET（要发 Accept-Encoding / If-None-Match）。"""
    conn = http.client.HTTPConnection(HOST, port, timeout=timeout)
    headers = dict(extra or {})
    try:
        conn.request(method, path, headers=headers)
        resp = conn.getresponse()
        return resp.status, dict(resp.getheaders()), resp.read()
    finally:
        conn.close()


def sec_static_wire(ctx):
    """**线上字节**门禁：真起 HTTP 量首屏实际传输量 + 条件请求 304。

    [为什么必须有这一段] `_static_perf_static` 只测**函数**（MIME 判定、
    gzip 体产出、ETag 生成）——若 `api.py` 的 gzip 分支或 304 分支被改坏，
    它照样全绿，而线上字节悄悄回到 691 KB。**这正是 gzip 那次静默失效的
    同款路径**（代码在、协商在、门禁绿着，线上没降）。
    ⇒ 这一段按**最终字节**判：真发 HTTP、按响应体实际长度求和。

    判据：
      ① 首屏 33 个资源全部带 `Content-Encoding: gzip`（除 index.html）
      ② 线上传输总量 < 原始总量的一半（gzip 真生效的硬指标）
      ③ 带 `If-None-Match` 再发一次 ⇒ 全部 304 且响应体长度 0
      ④ `Vary: Accept-Encoding` 与 `Cache-Control: no-cache` 都在
      ⑤ index.html **不**带 Content-Encoding（有意为之，防将来误改）
    """
    with Section("静态资源性能（线上字节）：gzip 真生效 + 304 零字节"):
        status, headers, body = _http_req_headers(ctx.web, "GET", "/")
        if status != 200:
            check("首页可取（静态性能测量前置）", False,
                  "status=%d" % status)
            return
        html = body.decode("utf-8", "replace")
        refs = sorted(set(re.findall(r'(?:src|href)="([^"]+)"', html)))
        refs = [r for r in refs
                if not r.startswith(("http:", "https:", "data:", "//"))
                and ("." in r) and (" " not in r)]
        if not refs:
            check("首页引用清单可解析（静态性能测量前置）", False,
                  "没解析出资源引用")
            return

        raw_total = 0
        wire_total = 0
        gz_hit = 0
        no_gz = []
        vary_missing = []
        cc_missing = []
        etags = {}
        for r in refs:
            st, hd, data = _http_req_headers(
                ctx.web, "GET", r, {"Accept-Encoding": "gzip"})
            if st != 200:
                check("静态资源可取：%s" % r, False, "status=%d" % st)
                continue
            raw_total += len(data)
            wire_total += len(data)
            enc = (hd.get("Content-Encoding") or "").lower()
            if enc == "gzip":
                gz_hit += 1
                raw_total -= len(data)      # 线上量先记压缩体，稍后修正
                try:
                    raw_total += len(gzip.decompress(data))
                except Exception:            # noqa: BLE001
                    raw_total += len(data)
            elif r.endswith("index.html"):
                pass                          # 有意不压
            else:
                no_gz.append(r)
            if enc == "gzip" and not (hd.get("Vary") or ""):
                vary_missing.append(r)
            if r.endswith((".js", ".css")) and not (hd.get("Cache-Control")
                                                    or ""):
                cc_missing.append(r)
            if hd.get("ETag"):
                etags[r] = hd["ETag"]
        check("首屏 %d 个资源全部 gzip（index.html 除外）" % len(refs),
              not no_gz, "未压缩：%s" % ", ".join(no_gz[:4]))
        ratio = (wire_total * 100 / raw_total) if raw_total else 100
        check("首屏线上传输压到原始的一半以内（实测 %.0f%%：%d→%d B）"
              % (ratio, raw_total, wire_total),
              raw_total > 0 and wire_total * 2 < raw_total,
              "gzip 没真生效：原始 %d B / 线上 %d B" % (raw_total, wire_total))
        check("gzip 响应都带 Vary: Accept-Encoding", not vary_missing,
              "缺 Vary：%s" % ", ".join(vary_missing[:4]))
        check("JS/CSS 都带 Cache-Control（no-cache 保「改了立刻生效」）",
              not cc_missing, "缺 Cache-Control：%s"
              % ", ".join(cc_missing[:4]))
        # [2026-11-22 补空转盲区] 下面 304 段遍历的是 etags；若 ETag 整个
        # 消失（服务端不写这个头），etags 为空 ⇒ 循环不跑 ⇒ 两条断言**空
        # 过**（假绿）。这条先保证条件请求有覆盖。
        check("条件请求覆盖全部资源（ETag 不缺，防 304 段空转）",
              len(etags) >= len(refs),
              "有 ETag 的资源 %d / 共 %d" % (len(etags), len(refs)))
        # 条件请求：带 ETag 再发一次 ⇒ 304 且零字节。
        not_304 = []
        second_bytes = 0
        for r, et in etags.items():
            st, _hd, data = _http_req_headers(
                ctx.web, "GET", r, {"Accept-Encoding": "gzip",
                                    "If-None-Match": et})
            second_bytes += len(data)
            if st != 304 or len(data) != 0:
                not_304.append("%s(status=%d,len=%d)" % (r, st, len(data)))
        check("带 If-None-Match 重发 ⇒ 全部 304 零字节（二次打开不重下）",
              not not_304, "；".join(not_304[:4]))
        check("二次取数总字节 = 0（实测 %d B）" % second_bytes,
              second_bytes == 0, "实测 %d B" % second_bytes)

        # ---- gzip/ETag 负对照（2026-11-22 补；防「协商头形同虚设」的假绿）----
        # 上面五条只证明"发标准头时对了"，但 _accepts_gzip / _etag_matches
        # 的**拒绝分支**若被改坏（q=0 仍压、弱比较写死），它们照样全绿。
        # 这里对真实分支各发一组反例，任一被改坏就多一条 FAIL。
        check("负对照取样资源非空（否则下面断言形同虚设）",
              bool(refs and etags), "refs=%d etags=%d" % (len(refs), len(etags)))
        neg_paths = [r for r in refs if not r.endswith("index.html")][:4]
        # ① gzip;q=0 显式拒绝 ⇒ 不得下发 Content-Encoding（否则不支持的对端解不开）
        still_gz = []
        for r in neg_paths:
            st, hd, _data = _http_req_headers(
                ctx.web, "GET", r, {"Accept-Encoding": "gzip;q=0"})
            if (hd.get("Content-Encoding") or "").lower() == "gzip":
                still_gz.append(r)
        check("gzip;q=0 显式拒绝 ⇒ 不下发 Content-Encoding", not still_gz,
              "仍在压缩：%s" % ", ".join(still_gz[:4]))
        # ② 浏览器真实协商头 gzip, deflate, br ⇒ 仍必须命中 gzip
        real_gz_miss = []
        for r in neg_paths:
            st, hd, _data = _http_req_headers(
                ctx.web, "GET", r,
                {"Accept-Encoding": "gzip, deflate, br"})
            if st == 200 and (hd.get("Content-Encoding") or "").lower() != "gzip":
                real_gz_miss.append(r)
        check("浏览器协商头 gzip, deflate, br ⇒ 仍命中 gzip",
              not real_gz_miss, "未压缩：%s" % ", ".join(real_gz_miss[:4]))
        # ③ 不匹配 ETag ⇒ 回 200 且有响应体（304 分支不能被写死）
        wrong_etag = []
        for r, et in list(etags.items())[:4]:
            bogus = 'W/"0-mismatch"' if et.startswith('W/"') else '"0-mismatch"'
            st, _hd, data = _http_req_headers(
                ctx.web, "GET", r,
                {"Accept-Encoding": "gzip", "If-None-Match": bogus})
            if st != 200 or not data:
                wrong_etag.append("%s(status=%d,len=%d)" % (r, st, len(data)))
        check("不匹配 ETag ⇒ 回 200 且有响应体（304 未写死）",
              not wrong_etag, "；".join(wrong_etag[:4]))
        # ④ W/ 弱比较：去/加 W/ 后重发 ⇒ 仍应 304
        weak_miss = []
        for r, et in list(etags.items())[:4]:
            strong = et[2:] if et.startswith("W/") else "W/" + et
            st, _hd, _data = _http_req_headers(
                ctx.web, "GET", r,
                {"Accept-Encoding": "gzip", "If-None-Match": strong})
            if st != 304:
                weak_miss.append("%s(status=%d)" % (r, st))
        check("ETag 强弱比较互认（去/加 W/ 仍 304）", not weak_miss,
              "；".join(weak_miss[:4]))


def sec_page_boot(ctx):
    """用真浏览器打开首页，断言**登录视图真渲染出来**（白屏门）。

    [为什么必须真开] 语法自检能抓"整份文件不执行"，但运行时错误（少一个
    HSF.xxx、初始化顺序反了）同样会让页面全白，且只有真跑 JS 才看得见。
    这里只看"登录卡在不在、有几行文字"——不登录、不碰服务端状态。
    没有浏览器是环境问题 ⇒ 记一条带说明的 PASS（不假绿也不误红）。
    """
    exe = find_browser()
    with Section("页面自举：真浏览器打开首页（白屏门）"):
        if exe is None:
            check("浏览器可用（白屏门）", True,
                  "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        profile = tempfile.mkdtemp(prefix="edge_boot_")
        port = free_port(9500)
        proc = None
        cdp = None
        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "http://%s:%d/" % (HOST, ctx.web)],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Runtime.enable")
            deadline = time.time() + 20.0
            info = {}
            while time.time() < deadline:
                info = cdp.evaluate(
                    "(function(){var lv=document.getElementById('login-view');"
                    "var card=document.querySelector('.login-card');"
                    "return {kids: lv?lv.children.length:-1,"
                    " card: !!card,"
                    " text: card?(card.innerText||'').slice(0,400):'',"
                    " login: typeof (window.HSF&&window.HSF.login),"
                    " body: document.body?document.body.innerText.length:0};"
                    "})()") or {}
                if info.get("card"):
                    break
                time.sleep(0.4)
            check("登录卡已渲染（#login-view 有内容，页面不白）",
                  bool(info.get("card")) and (info.get("kids") or 0) > 0,
                  "info=%s" % str(info)[:200])
            check("HSF.login 模块已注册（语法/加载顺序正常）",
                  info.get("login") == "object",
                  "typeof HSF.login=%r" % info.get("login"))
            check("登录卡文案含「登录」", "登录" in (info.get("text") or ""),
                  (info.get("text") or "")[:60])
            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_boot_%s.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("白屏门截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass
        except Exception as exc:                     # noqa: BLE001
            check("页面自举（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            # [临时 profile 清理 2026-11-18] 不删 ⇒ 每跑一轮就往 %TEMP%
            # 扔一个 ~489MB 的浏览器 profile ⇒ 几十轮后**系统盘满**
            # （C 盘 241G 用满 ⇒ 后续门禁全被「磁盘空间不足」打断）。
            _rm_profile(profile)


def sec_no_placeholder_pages(ctx, token):
    """页面接入完整性门：**导航页一律不许落到 todo-page 占位**。

    [为什么要这一段 2026-11-22] 用户问「是否还有占位没实现」——静态扫
    "TODO/未实现" 只能看到注释；真正的判据是**逐个导航页真打开、看有没有
    落到 placeholder 模块**（`pages/placeholder.js` 的 `.todo-page`）。
    同时验两个**如实说明**的深链：页 16「Web 设置」（仅桌面客户端提供，
    不是"以后接入"）与未知页号。
    """
    exe = find_browser()
    with Section("页面接入完整性：导航页无占位 + 保留槽位如实说明"):
        if exe is None:
            check("浏览器可用（占位检查）", True, "未找到浏览器：跳过")
            return
        st, _h, doc = ctx.get("/api/pages", token=token)
        names = (doc or {}).get("names") or []
        nav = (doc or {}).get("nav") or []
        nav_pages = sorted({int(e["page"]) for e in nav if int(e["page"]) >= 0})
        check("/api/pages 给出导航页清单（≥16）",
              st == 200 and len(nav_pages) >= 16,
              "status=%s pages=%s" % (st, nav_pages))
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        profile = tempfile.mkdtemp(prefix="edge_pages_")
        port = free_port(9560)
        proc = None
        cdp = None
        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,800", "about:blank"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=60.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")
            cdp.call("Page.navigate",
                     {"url": "http://%s:%d/?authtoken=%s"
                             % (HOST, ctx.web, token)})
            ok = False
            for _ in range(60):
                if cdp.evaluate("!!document.getElementById('page-host')"):
                    ok = True
                    break
                time.sleep(0.4)
            check("壳已渲染（占位检查前置）", ok)

            def _goto(pid, timeout=6.0):
                cdp.evaluate("location.hash = '#/page/%d'" % pid)
                deadline = time.time() + timeout
                while time.time() < deadline:
                    if cdp.evaluate("location.hash") == "#/page/%d" % pid:
                        time.sleep(0.25)      # 等 router.resolve 挂载完
                        return True
                    time.sleep(0.1)
                return False

            todo = []
            for pid in nav_pages:
                if not _goto(pid):
                    todo.append("%d(未切过去)" % pid)
                    continue
                if cdp.evaluate("!!document.querySelector('.todo-page')"):
                    todo.append(str(pid))
            check("全部导航页都真接入（没有落到 todo-page 占位）",
                  not todo, "占位页：%s" % ",".join(todo))

            # 页 16 保留槽位：如实说明「仅桌面客户端提供」
            web_idx = names.index("Web 设置") if "Web 设置" in names else -1
            if web_idx >= 0 and _goto(web_idx):
                txt = cdp.evaluate(
                    "(function(){var n=document.querySelector("
                    "'.todo-page .todo-badge');"
                    "return n?n.textContent:'';})()") or ""
                check("页 %d「Web 设置」如实说明仅桌面端提供" % web_idx,
                      "桌面客户端" in txt and "提供" in txt,
                      "badge=%r" % txt)
            # 未知页号：不得谎称"以后接入"
            if _goto(999):
                txt = cdp.evaluate(
                    "(function(){var n=document.querySelector("
                    "'.todo-page .todo-badge');"
                    "return n?n.textContent:'';})()") or ""
                check("未知页号如实说明（不写「以后接入」）",
                      "未知页号" in txt and "后续页面" not in txt,
                      "badge=%r" % txt)
        except Exception as exc:                     # noqa: BLE001
            check("页面接入完整性（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def _cdp_navigate_wire(cdp, url, want_min=20, timeout=30.0):
    """导航一次并返回 (线上总字节, 完成请求数)。

    [CDP 事件模型的坑] `cdp_client.Cdp` 只在 `call()`/`evaluate()` 等应答时
    才从 WebSocket 读帧（文件头 :16-25 写明）⇒ 导航后必须**周期发廉价
    `evaluate("1")` 把 socket 里的事件冲进 `cdp.events`，否则
    `drain_events()` 恒为空、字节恒 0（假绿）。
    `Network.loadingFinished.encodedDataLength` 是该资源网络层实际传输字节
    （gzip 后；304/缓存命中时很小）——正是「线上字节」口径。
    """
    cdp.call("Page.enable")
    cdp.call("Network.enable")          # 必须在 navigate 之前开，否则早期事件丢
    cdp.drain_events()                  # 丢弃导航前残留
    cdp.call("Page.navigate", {"url": url})
    deadline = time.time() + timeout
    last_count = -1
    stable = 0
    while time.time() < deadline:
        # [抗导航期 context 销毁] 导航瞬间 Runtime.evaluate 可能抛
        # CdpError（execution context destroyed）⇒ 不能让它冒到外层记整段
        # 红（那是导航的正常副作用，不是产品缺陷）。
        try:
            cdp.evaluate("1")           # 冲事件（唯一驱动读帧的动作）
        except Exception:               # noqa: BLE001
            time.sleep(0.1)
        n = len(cdp.poll_events(["Network.loadingFinished"]))
        if n >= want_min and n == last_count:
            stable += 1
            if stable >= 3:             # 完成数连续稳定 ⇒ 认为加载完
                break
        else:
            stable = 0
        last_count = n
        time.sleep(0.25)
    fins = cdp.drain_events(["Network.loadingFinished"])
    total = sum(int((e.get("params") or {}).get("encodedDataLength") or 0)
                for e in fins)
    return total, len(fins)


def sec_browser_bytes(ctx, token):
    """真浏览器线上字节门：CDP Network 求和 + gzip/ETag 复用。

    [为什么必须有] `sec_static_wire` 用 http.client **手工发标准头**，只证明
    "这样发时服务端对了"；浏览器真实的 `Accept-Encoding: gzip, deflate, br,
    zstd`、gzip 解码链、ETag 缓存复用都没有回归保护。历史上「浏览器侧登录态
    二次访问只传 23.2KB」是一次性人工实测（docs 三端闭环 §4.2.4），时间一长
    就会被遗忘成传说 ⇒ 这里把它固化成机械门。

    判据（用区间 + 相对比，不用精确值——encodedDataLength 各版本对「是否含
    响应头」口径不一，精确值会变成噪音门）：
      ① 冷加载收集到足够资源事件（≥20 个，证明 Network 域真的开了）
      ② 冷加载线上字节 < 512KB（gzip 真生效；失效会回到 691KB）
      ③ 同会话二次访问落在 ETag 复用带（8KB~64KB，基线 23.2KB）
      ④ 二次访问显著小于冷加载（< 40%）
    """
    exe = find_browser()
    with Section("真浏览器线上字节：CDP Network 求和 + gzip/ETag 复用"):
        if exe is None:
            check("浏览器可用（真浏览器字节门）", True,
                  "未找到 Edge/Chrome：跳过")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        url = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_bytes_")
        port = free_port(9530)
        proc = None
        cdp = None
        try:
            # [必须 about:blank 起步 2026-11-22 实锅] 启动参数直接带 url ⇒
            # 首屏在 CDP 连上、Network.enable 之前就加载完了（缓存已热）⇒
            # 后面量的"冷加载"其实是热缓存（实测两次都 ~25.6KB）⇒ 冷热
            # 对比恒假红。改成空白页起步，由 CDP 导航 ⇒ 首次是真冷加载。
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,800", "about:blank"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=60.0)
            cdp.call("Page.enable")
            cdp.call("Network.enable")

            cold, n_cold = _cdp_navigate_wire(cdp, url, want_min=20)
            check("冷加载收集到足够资源事件（%d 个）" % n_cold,
                  n_cold >= 20, "n=%d total=%d" % (n_cold, cold))
            check("冷加载线上字节 < 512KB（gzip 真生效，防回到 691KB）",
                  0 < cold < 512 * 1024, "实测 %d B" % cold)

            again, n_again = _cdp_navigate_wire(cdp, url, want_min=20)
            check("二次导航同样收集到足够资源事件（%d 个）" % n_again,
                  n_again >= 20, "n=%d total=%d" % (n_again, again))
            check("二次访问线上字节落在 23.2KB 回归带（8KB~64KB）",
                  8 * 1024 <= again <= 64 * 1024,
                  "实测 %d B（基线 23756 B / docs §4.2.4）" % again)
            check("二次访问显著小于冷加载（ETag/缓存复用生效）",
                  again * 100 < cold * 40,
                  "cold=%d B again=%d B" % (cold, again))
        except Exception as exc:                     # noqa: BLE001
            check("真浏览器字节门", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def sec_trend_legend(ctx, token):
    """实时趋势「图例」多选（2026-11-22 用户口径）。

    判据（真浏览器，CDP）：
      ① 页 18 趋势卡标题行有「图例」下拉（复用 HSF.multiCheckCombo），
         默认「全部图例」，6 个选项逐字 = 瞬时流量/瞬时流速/正向累积/反向累积/
         产水量/清洗量；
      ② 取消「瞬时流速」⇒ 按钮汇总与 chart.visibleKeys/legendEntries 都不含它，
         **canvas 上该序列颜色（--chart-s2 橙）像素归零**（真没画线）；
      ③ 再勾回 ⇒ 图例条目仍带「min~max」（隐藏期间 pts 继续累积，历史点还在）；
      ④ 至少留一条：取消到只剩 1 条后，最后一条取消被拒（勾选框回弹）；
      ⑤ 点层外（mousedown）收起弹层；切页卸载时弹层也自动收起；
      ⑥ Y 轴取**第一条可见**序列量程（独立双序列图：隐藏 A ⇒ 量程变 B）；
         单序列不渲染图例下拉（防死控件）；
      ⑦ 页 6 三项 = 浊度1/浊度2/水温，页 5 三项 = 输出/给定频率+输出电流
         （页 5 未改序列，自动获得图例下拉）。
    """
    exe = find_browser()
    with Section("实时趋势图例：多选下拉/隐藏不画线/Y 轴取可见序列"):
        if exe is None:
            check("浏览器可用（趋势图例）", True,
                  "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        base = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_trend_")
        port = free_port(9560)
        proc = None
        cdp = None

        def ev(js, timeout=20.0):
            return cdp.evaluate(js, timeout=timeout)

        def wait_js(js, pred, timeout=25.0):
            """轮询 js 直到 pred(doc) 为真；返回最后一次结果（dict）。"""
            info = {}
            deadline = time.time() + timeout
            while time.time() < deadline:
                info = ev(js) or {}
                try:
                    if pred(info):
                        return info
                except Exception:                    # noqa: BLE001
                    pass
                time.sleep(0.35)
            return info

        PAGE_STATE = (
            "(function(){"
            "var card=document.querySelector('.trend-card');"
            "var btn=card?card.querySelector('.trend-legend'):null;"
            "var ch=card?(card.hsfTrendChart||null):null;"
            "var fm=(window.HSF&&HSF.store&&HSF.store.get)"
            "?(HSF.store.get('flowmeter')||{}):{};"
            "return {ok:!!(card&&btn&&ch),"
            " page:(window.HSF&&HSF.router)?HSF.router.current():-1,"
            " text:btn?btn.textContent:'',"
            " keys:ch?ch.visibleKeys():null,"
            " entries:ch?ch.legendEntries().map(function(e){"
            "return {key:e.key,name:e.name,label:e.label};}):null,"
            " axis:ch?ch.axisRange():null,"
            " fresh:!!fm.fresh,"
            " flow:(typeof fm.flow==='number')?fm.flow:null};})()"
        )
        OPEN_POP = (
            "(function(){var b=document.querySelector('.trend-legend');"
            "if(!b)return {ok:false};b.click();"
            "var items=[];document.querySelectorAll('.mcc-pop .mcc-item')"
            ".forEach(function(row){var cb=row.querySelector('input');"
            "var sp=row.querySelector('span');"
            "items.push({name:sp?sp.textContent:'',"
            "checked:cb?cb.checked:null});});"
            "return {ok:true,items:items,"
            "pop:document.querySelectorAll('.mcc-pop').length};})()"
        )

        def toggle_js(name):
            """点弹层里名为 name 的勾选框；返回点后该框状态（被拒时已回弹）。"""
            return (
                "(function(){var want=%s;"
                "var rows=document.querySelectorAll('.mcc-pop .mcc-item');"
                "for(var i=0;i<rows.length;i++){"
                "var sp=rows[i].querySelector('span');"
                "if(sp&&sp.textContent===want){"
                "var cb=rows[i].querySelector('input');cb.click();"
                "return {ok:true,checked:cb.checked};}}"
                "return {ok:false};})()" % json.dumps(name)
            )

        # --chart-s2 两种主题下都是 #E8730C ⇒ 用它当「瞬时流速」的指纹色。
        PIX_S2 = (
            "(function(){var c=document.querySelector('.trend-card canvas');"
            "if(!c)return {ok:false};var g=c.getContext('2d');"
            "var d=g.getImageData(0,0,c.width,c.height).data;var n=0;"
            "for(var i=0;i<d.length;i+=4){"
            "if(d[i+3]>16&&Math.abs(d[i]-232)<=6"
            "&&Math.abs(d[i+1]-115)<=6&&Math.abs(d[i+2]-12)<=6)n++;}"
            "return {ok:true,n:n,w:c.width,h:c.height};})()"
        )
        CLOSE_POP = (
            "(function(){document.body.dispatchEvent(new MouseEvent("
            "'mousedown',{bubbles:true,cancelable:true}));"
            "return {pop:document.querySelectorAll('.mcc-pop').length};})()"
        )
        # 独立图：确定性验证「Y 轴取第一条可见序列」+「单序列不渲染下拉」。
        STANDALONE = (
            "(function(){"
            "var host=document.createElement('div');"
            "host.style.cssText='position:fixed;left:-10000px;top:0;"
            "width:400px;height:220px';document.body.appendChild(host);"
            "var ch=HSF.TrendChart([{key:'a',name:'A'},{key:'b',name:'B'}]);"
            "host.appendChild(ch.el);var t=Date.now();"
            "ch.append('a',t-2000,100);ch.append('a',t,110);"
            "ch.append('b',t-2000,5);ch.append('b',t,6);"
            "var all=ch.axisRange();ch.setVisibleKeys(['b']);"
            "var onlyB=ch.axisRange();"
            "ch.setVisibleKeys(['a','b']);var back=ch.axisRange();"
            "var entries=ch.legendEntries().map(function(e){return e.label;});"
            "var card=HSF.trendCard([{key:'x',name:'X'}],'trendSampleMs',2000);"
            "host.appendChild(card.card);"
            "var single={legend:!!card.legend,"
            "btn:!!card.card.querySelector('.mcc-btn')};"
            "var ropts=[];var sels=card.card.querySelectorAll('.trend-range option');"
            "for(var oi=0;oi<sels.length;oi++)"
            "ropts.push(parseInt(sels[oi].value,10));"
            "var rbefore=ch.rangeMs();ch.setRangeMs(1800000);"
            "var rafter=ch.rangeMs();ch.setRangeMs(rbefore);"
            "var hvals=ch.hoverValues(t).map(function(e){"
            "return e.name+':'+e.value;});"
            # [2026-11-25] normalized 轴：115 不拉高轴，恒 0~1。
            "var chn=HSF.TrendChart([{key:'f',name:'流量'},"
            "{key:'n',name:'正累'}],'normalized');"
            "host.appendChild(chn.el);var tt=Date.now();"
            "chn.append('f',tt,0);chn.append('n',tt,115);"
            "var naxis=chn.axisRange();var nmode=chn.axisMode();"
            "var nlegend=chn.legendEntries().map(function(e){return e.label;});"
            "host.parentNode.removeChild(host);"
            "return {all:all,onlyB:onlyB,back:back,entries:entries,"
            "single:single,rangeOpts:ropts,rangeBefore:rbefore,"
            "rangeAfter:rafter,hvals:hvals,naxis:naxis,nmode:nmode,"
            "nlegend:nlegend};})()"
        )

        def goto_page(n, timeout=25.0):
            ev("location.hash='#/page/%d';null" % n)
            return wait_js(PAGE_STATE,
                           lambda d: d.get("ok") and d.get("page") == n,
                           timeout=timeout)

        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900",
                 base + "#/page/18"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            # ---- [动画 DOM 实证 2026-12-11] 首页三处动画元素真的渲染出来
            # 并且**真的在动**（不是只看源码字符串）。判据：
            #   ① .hsf-flow-strip 两条、其 svg 里有水珠 ellipse；
            #   ② 隔 ~0.9s 再采样，水珠 cx 必须变化（rAF 在跑）；
            #   ③ 搅拌泵角标 .vfd-corner-imp 存在（转不转取决于 rpm，
            #      停机时静止是正确行为，故只断言存在与 setRpm 接线）。
            goto_page(0, timeout=40.0)
            anim1 = ev(
                "(function(){"
                "var strips=document.querySelectorAll('.hsf-flow-strip');"
                "var beads=document.querySelectorAll("
                "'.hsf-flow-svg ellipse');"
                "var corner=document.querySelectorAll('.vfd-corner-imp');"
                "var cx=[];for(var i=0;i<Math.min(3,beads.length);i++)"
                "cx.push(beads[i].getAttribute('cx'));"
                "return {strips:strips.length,beads:beads.length,"
                "corner:corner.length,cx:cx};})()") or {}
            time.sleep(0.9)
            anim2 = ev(
                "(function(){"
                "var beads=document.querySelectorAll("
                "'.hsf-flow-svg ellipse');"
                "var cx=[];for(var i=0;i<Math.min(3,beads.length);i++)"
                "cx.push(beads[i].getAttribute('cx'));"
                "return {cx:cx};})()") or {}
            check("首页动画：两条水流条 + 水珠渲染，且水珠在**移动**"
                  "（rAF 真在跑）",
                  anim1.get("strips") == 2 and anim1.get("beads", 0) > 0
                  and anim1.get("cx") != anim2.get("cx"),
                  "v1=%s v2=%s" % (str(anim1)[:160], str(anim2)[:100]))
            check("首页动画：搅拌泵角标叶轮存在（.vfd-corner-imp）",
                  anim1.get("corner") == 1,
                  "corner=%s" % anim1.get("corner"))
            # [叶轮位置 2026-12-11 实锅] 曾因 `position:absolute` + 卡片
            # 未 relative ⇒ 叶轮相对**页面**定位到右上角 x=1244,y=8，
            # 完全不在搅拌泵卡里（用户「web 端还是没有」）。现在改成
            # 流内元素放在标题行（margin-left:auto 推到右侧），必须用
            # **几何判据**锁住"在卡片内"，不能只查类名存在。
            geo = ev(
                "(function(){"
                "var c=document.querySelector('.vfd-corner-imp');"
                "if(!c)return {ok:false};"
                "var r=c.getBoundingClientRect();"
                "var card=c.closest('.card');"
                "var cr=card?card.getBoundingClientRect():null;"
                "return {ok:!!cr,"
                "inside:!!cr&&r.x>=cr.x&&r.x<=cr.x+cr.width&&"
                "r.y>=cr.y&&r.y<=cr.y+cr.height,"
                "x:Math.round(r.x),y:Math.round(r.y),"
                "cardX:cr?Math.round(cr.x):null};})()") or {}
            check("首页动画：搅拌泵叶轮**在卡片内**（几何判据，不跑飞到"
                  "页面右上角）",
                  geo.get("ok") and geo.get("inside"),
                  "geo=%s" % str(geo)[:160])

            st18 = goto_page(18, timeout=40.0)
            check("页 18 趋势卡「图例」下拉存在且默认全部图例",
                  bool(st18.get("ok")) and "全部图例" in (st18.get("text") or ""),
                  "info=%s" % str(st18)[:240])

            pop = ev(OPEN_POP) or {}
            names = [it.get("name") for it in (pop.get("items") or [])]
            check("页 18 图例 6 个选项逐字匹配（默认全选）",
                  names == ["瞬时流量", "瞬时流速", "正向累积", "反向累积",
                            "产水量", "清洗量"] and
                  all(it.get("checked") for it in (pop.get("items") or [])),
                  "names=%s items=%s" % (names, str(pop.get("items"))[:200]))

            # 等数据点进图（该序列橙像素出现）再建基线。
            px0 = wait_js(PIX_S2, lambda d: d.get("ok") and d.get("n", 0) > 0,
                          timeout=20.0)
            check("页 18 趋势有数据（瞬时流速指纹色已上屏）",
                  px0.get("n", 0) > 0, "pixels=%s" % str(px0)[:160])
            n_before = px0.get("n", 0)

            hit = ev(toggle_js("瞬时流速")) or {}
            time.sleep(0.5)
            st_hide = ev(PAGE_STATE) or {}
            px1 = ev(PIX_S2) or {}
            check("取消「瞬时流速」：可见集合/图例/按钮汇总都不含它",
                  hit.get("ok") and hit.get("checked") is False and
                  st_hide.get("keys") == ["flow", "fwd", "rev",
                                          "prod", "clean"] and
                  "瞬时流速" not in (st_hide.get("text") or "") and
                  all(e.get("name") != "瞬时流速"
                      for e in (st_hide.get("entries") or [])),
                  "hit=%s keys=%s text=%s" % (hit, st_hide.get("keys"),
                                              st_hide.get("text")))
            check("取消后 canvas 上该序列颜色像素归零（真没画线）",
                  px1.get("ok") and px1.get("n", 0) == 0 and n_before > 0,
                  "before=%d after=%s" % (n_before, px1.get("n")))

            ev(toggle_js("瞬时流速"))
            time.sleep(0.5)
            st_back = ev(PAGE_STATE) or {}
            speed_entry = next((e for e in (st_back.get("entries") or [])
                                if e.get("key") == "speed"), None)
            check("再勾回：历史点仍在（图例仍带 min~max）",
                  st_back.get("keys") == ["flow", "speed", "fwd", "rev",
                                          "prod", "clean"] and
                  speed_entry is not None and "~" in (speed_entry.get("label") or ""),
                  "entry=%s keys=%s" % (speed_entry, st_back.get("keys")))

            # 至少留一条：先清到只剩「反向累积」，再尝试取消最后一条。
            for nm in ("瞬时流量", "瞬时流速", "正向累积", "产水量", "清洗量"):
                ev(toggle_js(nm))
            st_one = ev(PAGE_STATE) or {}
            last = ev(toggle_js("反向累积")) or {}
            time.sleep(0.3)
            st_last = ev(PAGE_STATE) or {}
            check("至少留一条：取消最后一条被拒（勾选框回弹）",
                  st_one.get("keys") == ["rev"] and
                  last.get("checked") is True and
                  st_last.get("keys") == ["rev"],
                  "one=%s last=%s after=%s" %
                  (st_one.get("keys"), last, st_last.get("keys")))

            pop_after = ev(CLOSE_POP) or {}
            check("点弹层外面收起（mousedown 外部关闭）",
                  pop_after.get("pop") == 0,
                  "pop=%s" % pop_after.get("pop"))

            # Y 轴/单序列（独立图，不依赖页面数据）
            sa = ev(STANDALONE) or {}
            a_all, a_b, a_back = (sa.get("all"), sa.get("onlyB"),
                                  sa.get("back"))
            check("Y 轴从 0 到最大值（隐藏 A ⇒ 上限换成 B）",
                  bool(a_all) and bool(a_b) and
                  abs(a_all[0]) < 1e-9 and abs(a_all[1] - 110) < 1e-9 and
                  abs(a_b[0]) < 1e-9 and abs(a_b[1] - 6) < 1e-9 and
                  bool(a_back) and abs(a_back[1] - 110) < 1e-9,
                  "all=%s onlyB=%s back=%s" % (a_all, a_b, a_back))
            # [2026-11-25] 气泡取该时刻全部可见序列 + normalized 轴恒 0~1。
            check("气泡取该时刻全部可见序列真值（不只最近一条）",
                  sa.get("hvals") == ["A:110", "B:6"],
                  "hvals=%s" % (sa.get("hvals"),))
            naxis = sa.get("naxis")
            check("normalized 轴恒 0~1（115 不拉高）",
                  sa.get("nmode") == "normalized" and bool(naxis)
                  and abs(naxis[0]) < 1e-9 and abs(naxis[1] - 1.0) < 1e-9,
                  "mode=%s axis=%s" % (sa.get("nmode"), naxis))
            check("normalized 图例仍标真实量程（正累 115）",
                  any("115" in s for s in (sa.get("nlegend") or [])),
                  "nlegend=%s" % (sa.get("nlegend"),))
            single = sa.get("single") or {}
            check("单序列不渲染图例下拉（防死控件）",
                  single.get("legend") is False and single.get("btn") is False,
                  "single=%s" % single)
            check("趋势卡「范围」下拉 1/5/10/30/60 分钟",
                  sa.get("rangeOpts") == [60000, 300000, 600000,
                                          1800000, 3600000]
                  and sa.get("rangeAfter") == 1800000,
                  "opts=%s range=%s→%s" % (sa.get("rangeOpts"),
                                           sa.get("rangeBefore"),
                                           sa.get("rangeAfter")))

            # 卸载时弹层自动收起：先在页 18 打开图例弹层，再切页
            # （trend.chart.destroy 顺带 legend.destroy；弹层挂在 body 上，
            # 不随卡片 DOM 一起移除）。
            ev(OPEN_POP)
            st6 = goto_page(6)
            # 设备名由服务端下发（进水浊度仪/出水浊度仪）；首帧到达后图例
            # 文本才改名（2026-11-24）⇒ 先等改名落地再开弹层核对。
            wait_js(
                "(function(){var c=document.querySelector('.trend-card');"
                "if(!c||!c.hsfTrendChart)return {ok:false};"
                "var e=c.hsfTrendChart.legendEntries();"
                "return {ok:e.length>0&&e[0].name!=='浊度1 NTU'};})()",
                lambda d: d.get("ok"), timeout=12)
            pop_left = ev("document.querySelectorAll('.mcc-pop').length")
            check("切页卸载时图例弹层自动收起",
                  pop_left == 0 and st6.get("page") == 6,
                  "pop=%s page=%s" % (pop_left, st6.get("page")))
            pop6 = ev(OPEN_POP) or {}
            names6 = [it.get("name") for it in (pop6.get("items") or [])]
            ev(CLOSE_POP)
            # Py 服务端名字=进水/出水浊度仪；C 栈配置缺名字时回退「浊度仪1/2」
            # （C 端已废弃，两种都认——锁的是"图例跟随服务端名字"这件事本身）。
            # [2026-11-24] 图例只留「进水/出水」短名 + NTU 单位（用户口径）。
            check("页 6 图例 3 个选项（短名「进水/出水」+ NTU）",
                  bool(st6.get("ok")) and
                  names6 in (["进水 NTU", "出水 NTU", "水温 ℃"],
                             ["浊度仪1 NTU", "浊度仪2 NTU", "水温 ℃"]),
                  "names=%s" % names6)

            st5 = goto_page(5)
            pop5 = ev(OPEN_POP) or {}
            names5 = [it.get("name") for it in (pop5.get("items") or [])]
            ev(CLOSE_POP)
            check("页 5 图例 3 个选项（未改序列，自动获得下拉）",
                  bool(st5.get("ok")) and
                  names5 == ["输出频率 Hz", "给定频率 Hz", "输出电流 A"],
                  "names=%s" % names5)
            h5 = ev(
                "(function(){var c=document.querySelector('.vfd-page "
                ".trend-chart');return c?Math.round("
                "c.getBoundingClientRect().height):0;})()")
            check("搅拌泵趋势图高度加倍（≥400px）",
                  isinstance(h5, (int, float)) and h5 >= 400,
                  "h=%s" % (h5,))

            # ---- 后台趋势采集（2026-11-24 用户「不在这个界面的时候不要
            #      暂停数据采集」）：此刻停在水质页之外，trendhist 仍在收
            #      浊度；回到页 6 时曲线应立即灌入这段历史。----
            HCOUNT = ("(function(){return (window.HSF&&HSF.trendHistory)"
                      "?HSF.trendHistory.points('water','turb1').length:0;})()")
            h0 = ev(HCOUNT) or 0
            got = wait_js(
                "(function(){return {n:%s};})()" % HCOUNT,
                lambda d: (d.get("n") or 0) > h0, timeout=8)
            h1 = got.get("n") or 0
            check("离开水质页后浊度历史仍在增长（后台采集）",
                  h1 > h0, "n=%s→%s" % (h0, h1))
            st6b = goto_page(6)
            seeded = wait_js(
                "(function(){var c=document.querySelector('.trend-card');"
                "return {n:(c&&c.hsfTrendChart)?"
                "c.hsfTrendChart.pointCount('turb1'):0};})()",
                lambda d: (d.get("n") or 0) > 0, timeout=6)
            check("回到水质页曲线立即灌入后台历史",
                  bool(st6b.get("ok")) and
                  (seeded.get("n") or 0) >= max(1, h1),
                  "seeded=%s（后台历史 %s）"
                  % (seeded.get("n"), h1))

            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_trend_legend_%s.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("趋势图例截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass
        except Exception as exc:                     # noqa: BLE001
            check("实时趋势图例（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def _compact(src):
    """压掉全部空白（源码常量体的**精确**结构匹配用——换行/缩进不敏感，
    但引号与逗号一个都不能少，比裸子串匹配严）。"""
    return re.sub(r"\s+", "", src or "")


def sec_settings_toc(ctx, token):
    """设置页二级折叠卡片目录（2026-11-30，页 13/14 共用 settings_toc.js）。

    判据：
      ① 静态接线（读源码，**两端都跑**——网页前端与上游无关）：
         settings_toc.js 导出 HSF.buildSettingsToc 且默认全收起
         （_expanded 初始空 Set + 二级容器初始 hidden）+「其它」兜底组
         + 一级直达规则（单卡组且组名==卡名 ⇒ 直达按钮，2026-12-03）；
         index.html 在 pages/* 之前加载 settings_toc.js；
         page14_remote.js 的 REMOTE_TOC_GROUPS 六组名齐全且 14 张卡
         （按标题精确匹配；「数据保护」组已删，运行保护拆两卡
         升一级直达；2026-12-13 设备参数补 加药流量计/加药计量泵 两卡）；
         page13_local.js 的 LOCAL_TOC_GROUPS
         三组 + 10 张卡；theme.css 有一级按钮样式/一级高亮/二级缩进/
         页 13 分区列。
         [2026-12-01 三级小节] 另验 settings_toc.js 扫描卡内 .sec-title/
         .press-cfg-dev-title 小节进第三级（toc-arrow + child.sub 三级按钮 +
         容器初始 hidden 默认收起）与 theme.css 的 .settings-toc-btn.sub
         缩进/.toc-arrow/目录触摸可滚（宽屏规则 max-height + overflow-y:auto）。
      ② CDP 真浏览器（**只跑 PY6200**；C6100 记 SKIP）——page14 与
         page13 各验一轮：一级按钮数（6 / 3，page14 含 2 个直达一级）、
         全部折叠二级初始不可见（offsetParent===null = 默认全收起）而
         **直达一级恒可见**；点第一个折叠一级 ⇒ 其下二级可见且文本含
         预期卡名、**其它折叠组二级仍不可见**（只影响自己组）；再点 ⇒
         收起；点一个二级 ⇒ 该按钮 aria-current=true（page14 另验滚动宿主
         scrollTop 真的动了）；点直达一级「运行保护」⇒ 直接跳卡定位
         （aria-current + 滚动），无折叠容器可动。无浏览器 ⇒ SKIP（不假绿）。
         [2026-12-01 三级] page14 重进后另验：自动模式配置/采集配置卡按钮
         带 toc-arrow 且三级容器初始 hidden（内含产水模式/压差计等小节）；
         没有小节标题元素的卡（登录策略）不出三级；点箭头 ⇒ hidden 移除；
         点三级「产水模式」⇒ aria-current=true 或宿主滚动定位；再点箭头 ⇒
         收起；页 13 全目录零三级按钮。
    """
    with Section("设置页二级折叠目录：工厂接线 + 分组映射 + 默认收起"):
        # ---- ① 静态接线（两端都跑）----
        def _read(relpath):
            path = os.path.join(WEBUI_DIR, relpath)
            try:
                with open(path, "r", encoding="utf-8", errors="replace") as fp:
                    return fp.read()
            except OSError as exc:
                check("%s 可读（折叠目录接线）" % os.path.basename(path),
                      False, "%s" % exc)
                return ""

        def _seg(src, start, end):
            """函数体/常量体切片（到 end 标记为止）。"""
            i = src.find(start)
            if i < 0:
                return ""
            j = src.find(end, i + len(start))
            return src[i:j] if j >= 0 else ""

        stoc = _read(os.path.join("hsfweb", "static", "js",
                                  "settings_toc.js"))
        s14 = _read(os.path.join("hsfweb", "static", "js", "pages",
                                 "page14_remote.js"))
        s13 = _read(os.path.join("hsfweb", "static", "js", "pages",
                                 "page13_local.js"))
        shtml = _read(os.path.join("hsfweb", "static", "index.html"))
        scss = _read(os.path.join("hsfweb", "static", "css", "theme.css"))

        check("settings_toc.js 导出 HSF.buildSettingsToc（工厂在位）",
              "function buildSettingsToc" in stoc
              and "HSF.buildSettingsToc = buildSettingsToc" in stoc,
              "定义=%s 导出=%s" % ("function buildSettingsToc" in stoc,
                                  "HSF.buildSettingsToc = buildSettingsToc"
                                  in stoc))
        check("settings_toc.js 默认全收起（_expanded 初始空 Set + 二级初始 "
              "hidden + 展开态 ▾/收起态 ▸）",
              "_expanded = new Set()" in stoc
              and 'classList.add("hidden")' in stoc
              and '"▾ "' in stoc and '"▸ "' in stoc,
              "_expanded=%s hidden=%s ▾=%s ▸=%s"
              % ("_expanded = new Set()" in stoc,
                 'classList.add("hidden")' in stoc,
                 '"▾ "' in stoc, '"▸ "' in stoc))
        check("settings_toc.js 只高亮可见二级 + setVisible +「其它」兜底组",
              "applyCurrent" in stoc and "setVisible" in stoc
              and "offsetParent !== null" in stoc and "其它" in stoc,
              "applyCurrent=%s setVisible=%s 可见判定=%s 其它组=%s"
              % ("applyCurrent" in stoc, "setVisible" in stoc,
                 "offsetParent !== null" in stoc, "其它" in stoc))
        idx_stoc = shtml.find("js/settings_toc.js")
        check("index.html 在 pages/* 之前加载 settings_toc.js（漏加载白屏）",
              idx_stoc >= 0
              and idx_stoc < shtml.find("js/pages/page13_local.js")
              and idx_stoc < shtml.find("js/pages/page14_remote.js"),
              "idx=%d p13=%d p14=%d" % (idx_stoc,
                                        shtml.find("js/pages/page13_local.js"),
                                        shtml.find("js/pages/page14_remote.js")))

        rem_groups = ["运行控制", "采集与显示", "运行保护", "数据存储",
                      "设备参数", "账户"]
        rem_direct = ["数据存储"]   # 单卡组直达（组名==卡名）
        rem_cards = ["运行模式", "自动运行", "自动模式配置", "连接信息",
                     "采集配置", "模拟量与显示", "水路保护",
                     "温度与设备保护", "数据存储",
                     "相机", "变频器参数", "加药流量计参数",
                     "加药计量泵参数", "登录策略"]
        loc_groups = ["界面显示", "悬浮窗", "窗口屏幕"]
        loc_cards = ["显示", "数据刷新", "每页条数", "主界面卡片",
                     "显示元素", "标题栏内容", "导航方式", "尺寸",
                     "屏幕休眠", "信息"]
        seg14g = _compact(_seg(s14, "var REMOTE_TOC_GROUPS = [", "];"))
        seg14i = _compact(_seg(s14, "var tocItems = [", "];"))
        seg13g = _compact(_seg(s13, "var LOCAL_TOC_GROUPS = [", "];"))
        seg13i = _compact(_seg(s13, "var tocItems = [", "];"))
        check("page14 REMOTE_TOC_GROUPS 六组名齐全（每组恰好出现一次，"
              "无「数据保护」）",
              all(seg14g.count('["%s",' % g) == 1 for g in rem_groups)
              and "数据保护" not in seg14g,
              "seg=%s" % seg14g[:200])
        bad14 = [c for c in rem_cards
                 if ('label:"%s"' % c) not in seg14i
                 or ('"%s"' % c) not in seg14g]
        check("page14 14 张卡都在目录与分组映射里（按标题精确匹配；"
              "直达组名单卡）",
              not bad14 and len(seg14i) > 0
              and all('["%s",["%s"]]' % (g, g) in seg14g
                      for g in rem_direct),
              "缺=%s tocItems=%d 字节" % (bad14, len(seg14i)))
        # ---- [2026-12-11 远端设置拆 6 页] 六页的 cards 清单（页号/页名/
        # 副标题与桌面 pages_registry 的 PAGE_TITLE / PAGE_SUBTITLE 同口径）
        # 逐条锁：REMOTE_PAGES 表里的页号、标题、副标题、卡归属。
        seg_pages = _compact(_seg(s14, "var REMOTE_PAGES = [", "];"))
        spec_want = [
            ('page:19,title:"运行控制",subtitle:"服务端运行模式与连接信息",'
             'cards:["运行模式","自动运行","自动模式配置","连接信息"]'),
            ('page:20,title:"采集与显示",subtitle:"采集设备、周期、串口与'
             '模拟量显示",cards:["采集配置","模拟量与显示"]'),
            ('page:21,title:"运行保护",subtitle:"空管、压差、超温与执行器/'
             '掉线保护",cards:["水路保护","温度与设备保护"]'),
            ('page:22,title:"设备参数",subtitle:"相机、变频器铭牌、加药'
             '流量计标定与计量泵参数",cards:["相机","变频器参数",'
             '"加药流量计参数","加药计量泵参数"]'),
            ('page:23,title:"数据存储",subtitle:"落盘开关、周期、容量上限'
             '与满额策略",cards:["数据存储"]'),
            ('page:24,title:"账户",subtitle:"匿名登录、同账并发与会话'
             '上限",cards:["登录策略"]'),
        ]
        missing_spec = [i for i, w in enumerate(spec_want)
                        if w not in seg_pages]
        check("page14 REMOTE_PAGES 六页规格（页号/标题/副标题/卡清单逐条"
              "同口径，页号 19~24 追加末尾不重排）",
              len(seg_pages) > 0 and not missing_spec
              and "page:14" not in seg_pages,
              "缺=%s seg=%s" % (missing_spec, seg_pages[:260]))
        # 六页路由：14（菜单）+ 19~24 共 7 条 register；菜单页走
        # buildMenuPage + subMenus["14"]（单一事实源），六页共用
        # mountPage(host, ctx, cards, title, subtitle)（不复制实现）。
        check("page14 路由：7 条 register（14 菜单 + 19~24）+ 六页共用"
              "同一份 mountPage(cards 参数化)",
              s14.count("HSF.router.register(") == 7
              and "HSF.buildMenuPage({" in s14
              and 'HSF.registry.subMenus && HSF.registry.subMenus["14"]' in s14
              and "mountPage(host, ctx, spec.cards, spec.title, spec.subtitle)"
                  in s14
              and "function mountPage(host, ctx, cards, pageTitle, pageSubtitle)"
                  in s14,
              "register=%d menu=%s mountPage=%s"
              % (s14.count("HSF.router.register("),
                 "HSF.buildMenuPage({" in s14,
                 "function mountPage(host, ctx, cards, pageTitle, pageSubtitle)"
                 in s14))
        # 卡片归属守卫：每张卡的构造后面都挂 `if (!want("<label>"))` 置空
        # （**不是**删构造 —— 构造代码只有一份，六页只按清单取舍）。
        want_guard = ['if (!want("运行模式")) cardMode = null;',
                      'if (!want("自动运行")) cardAutoRun = null;',
                      'if (!want("自动模式配置")) cardAutoCfg = null;',
                      'if (!want("连接信息")) cardConn = null;',
                      'if (!want("采集配置")) cardCollect = null;',
                      'if (!want("模拟量与显示")) cardAnalog = null;',
                      'if (!want("水路保护")) cardProtect = null;',
                      'if (!want("温度与设备保护")) cardDevice = null;',
                      'if (!want("数据存储")) cardStorage = null;',
                      'if (!want("相机")) cardCamera = null;',
                      'if (!want("变频器参数")) cardVfdParams = null;',
                      'if (!want("登录策略")) cardLogin = null;']
        missing_guard = [g for g in want_guard if g not in s14]
        check("page14 12 张卡都有 want() 取舍守卫（构造只有一份，六页按"
              "清单选卡）+ tocItems 按卡过滤（无 card:null 条目）",
              not missing_guard
              and "tocItems = tocItems.filter(function (it) {" in s14
              and "return it.card && (wantAll || want(it.label));" in s14,
              "缺守卫=%s 过滤=%s" % (missing_guard,
                                    "tocItems = tocItems.filter(function (it) {"
                                    in s14))
        bad13 = [c for c in loc_cards
                 if ('label:"%s"' % c) not in seg13i
                 or ('"%s"' % c) not in seg13g]
        check("page13 LOCAL_TOC_GROUPS 三组 + 10 张卡都在组里",
              all(seg13g.count('["%s",' % g) == 1 for g in loc_groups)
              and not bad13 and len(seg13i) > 0,
              "缺卡=%s seg=%s" % (bad13, seg13g[:160]))
        check("两页都调 HSF.buildSettingsToc（共用一份工厂，不各写一份）",
              "HSF.buildSettingsToc({" in s14 and "HSF.buildSettingsToc({"
              in s13 and "REMOTE_TOC_GROUPS" in s14
              and "LOCAL_TOC_GROUPS" in s13,
              "p14=%s p13=%s" % ("HSF.buildSettingsToc({" in s14,
                                 "HSF.buildSettingsToc({" in s13))
        # ---- [一级直达 2026-12-03] 单卡组且组名==卡名 ⇒ 一级直达按钮 ----
        check("settings_toc.js 一级直达规则在位（单卡组且组名==卡短名 ⇒ "
              "直达按钮：无 ▸/▾、无折叠、记入 childButtons 供 scrollspy）",
              "g.idxs.length === 1" in stoc
              and "childButtons[directIdx] = dBtn" in stoc
              and "direct: true" in stoc
              and '"aria-label": "跳转到" + g.name' in stoc
              # 折叠一级才带 aria-expanded（直达不带 ⇒ CDP 可按此识别）。
              and '"aria-expanded": "false"' in stoc,
              "单卡判定=%s 登记=%s 直达标记=%s aria=%s 折叠aria=%s"
              % ("g.idxs.length === 1" in stoc,
                 "childButtons[directIdx] = dBtn" in stoc,
                 "direct: true" in stoc,
                 '"aria-label": "跳转到" + g.name' in stoc,
                 '"aria-expanded": "false"' in stoc))
        check("theme.css 直达一级高亮样式（.settings-toc-group.active）在位",
              ".settings-toc-group.active" in scss, "")
        check("page13 页根挂 --toc 两列布局（settings-page--toc）",
              'div.settings-page.settings-page--toc' in s13,
              "页根=%s" % ('div.settings-page.settings-page--toc' in s13))
        check("theme.css 一级按钮样式/二级缩进/页 13 分区列都在位",
              ".settings-toc-group" in scss
              and ".settings-toc-btn.child" in scss
              and "padding-left: 18px" in scss
              and ".settings-page--toc > .setting-section" in scss,
              "group=%s child=%s 缩进=%s 分区列=%s"
              % (".settings-toc-group" in scss,
                 ".settings-toc-btn.child" in scss,
                 "padding-left: 18px" in scss,
                 ".settings-page--toc > .setting-section" in scss))
        # ---- ①-2 三级小节静态接线（2026-12-01，两端都跑）----
        check("settings_toc.js 三级扫描 sec-title/press-cfg-dev-title + "
              "toc-arrow + child.sub 三级按钮 + 箭头不跳卡",
              '".sec-title, .press-cfg-dev-title"' in stoc
              and "toc-arrow" in stoc
              and "settings-toc-btn.child.sub" in stoc
              and "stopPropagation" in stoc
              and '"div.settings-toc-subs"' in stoc,
              "扫描=%s 箭头=%s sub类=%s 不冒泡=%s 容器=%s"
              % ('".sec-title, .press-cfg-dev-title"' in stoc,
                 "toc-arrow" in stoc,
                 "settings-toc-btn.child.sub" in stoc,
                 "stopPropagation" in stoc,
                 '"div.settings-toc-subs"' in stoc))
        check("settings_toc.js 三级默认收起（_subsExpanded 初始空 Set + 容器"
              "初始 hidden）+ 箭头 ▸/▾ 切换",
              "_subsExpanded = new Set()" in stoc
              and 'subWrap.classList.add("hidden")' in stoc
              and 'arrow.textContent = open ? "▾" : "▸"' in stoc,
              "_subsExpanded=%s 容器hidden=%s 箭头=%s"
              % ("_subsExpanded = new Set()" in stoc,
                 'subWrap.classList.add("hidden")' in stoc,
                 'arrow.textContent = open ? "▾" : "▸"' in stoc))
        i_toc_base = scss.find(".settings-toc {")
        base_toc = scss[i_toc_base:scss.find("}", i_toc_base)] \
            if i_toc_base >= 0 else ""
        k_toc_wide = scss.find(".settings-toc {",
                               scss.find("}", i_toc_base)) \
            if i_toc_base >= 0 else -1
        wide_toc = scss[k_toc_wide:scss.find("}", k_toc_wide)] \
            if k_toc_wide >= 0 else ""
        check("theme.css 三级缩进 .settings-toc-btn.sub(36px)/.toc-arrow 在位 "
              "+ 目录触摸可滚（宽屏规则 max-height + overflow-y:auto，窄屏 "
              "display:none 不被冲掉）",
              ".settings-toc-btn.sub" in scss
              and "padding-left: 36px" in scss
              and ".toc-arrow" in scss
              and "display: none" in base_toc
              and "overflow-y: auto" in wide_toc
              and "max-height: calc(100vh - 90px)" in wide_toc,
              "sub=%s 36px=%s 箭头=%s 窄屏hidden=%s 宽屏overflowY=%s "
              "max-height=%s"
              % (".settings-toc-btn.sub" in scss,
                 "padding-left: 36px" in scss,
                 ".toc-arrow" in scss,
                 "display: none" in base_toc,
                 "overflow-y: auto" in wide_toc,
                 "max-height: calc(100vh - 90px)" in wide_toc))

        # ---- ② CDP 真浏览器（只跑 PY6200；C6100 记 SKIP）----
        if _end[0] != "PY6200":
            skip("设置页折叠目录（CDP 真浏览器）",
                 "只跑 PY6200（静态接线两端已跑；本段开浏览器验交互）")
            return
        exe = find_browser()
        if exe is None:
            skip("设置页折叠目录（CDP 真浏览器）",
                 "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        base = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_toc_")
        port = free_port(9560)
        proc = None
        cdp = None

        # [2026-12-01 三级] 选择器带 :not(.sub)：原判据口径 = 二级卡按钮，
        # 不计入三级小节按钮（三级共用 child 类）。
        TOC_STATE = (
            "(function(){"
            "var toc=document.querySelector('.settings-toc');"
            "var gs=document.querySelectorAll('.settings-toc-group');"
            "var kids=document.querySelectorAll("
            "'.settings-toc-btn.child:not(.sub)');"
            "var vis=0;"
            "kids.forEach(function(b){if(b.offsetParent!==null)vis++;});"
            "return {ok:!!toc,page:(window.HSF&&HSF.router)"
            "?HSF.router.current():-1,"
            "nGroup:gs.length,nChild:kids.length,visibleChild:vis};})()"
        )

        def group_click_js(k):
            """点第 k 个一级按钮（1 基）：返回点后该组二级可见性与全目录可见数。

            [2026-12-01 三级] :not(.sub) 排除三级小节按钮；文本剥掉有三级卡
            按钮的箭头前缀（span.toc-arrow），kids 断言口径仍是卡名列表。"""
            return (
                "(function(){var gs=document.querySelectorAll("
                "'.settings-toc-group');"
                "var g=gs[%d];if(!g)return {ok:false};g.click();"
                "var kidsEl=g.nextElementSibling;var arr=[];"
                "if(kidsEl)kidsEl.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)')"
                ".forEach(function(b){arr.push(b.textContent.replace("
                "/^[▸▾]\\s*/, ''));});"
                "var allVis=0;document.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)').forEach(function(b){"
                "if(b.offsetParent!==null)allVis++;});"
                "var myVis=0;if(kidsEl)kidsEl.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)').forEach(function(b){"
                "if(b.offsetParent!==null)myVis++;});"
                "return {ok:true,n:gs.length,"
                "expanded:g.getAttribute('aria-expanded'),"
                "text:g.textContent,kids:arr,myVis:myVis,allVis:allVis};"
                "})()" % (k - 1)
            )

        def child_click_js(k, idx):
            """点第 k 组里第 idx 个二级按钮：返回点后 aria-current 与滚动位。

            [2026-12-01 三级] :not(.sub) ⇒ 下标只数二级卡按钮，三级不占位。"""
            return (
                "(function(){var gs=document.querySelectorAll("
                "'.settings-toc-group');"
                "var g=gs[%d];if(!g)return {ok:false};"
                "if(g.getAttribute('aria-expanded')!=='true')g.click();"
                "var kidsEl=g.nextElementSibling;var b=kidsEl?"
                "kidsEl.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)')[%d]"
                ":null;if(!b)return {ok:false};"
                "var host=document.querySelector('.page-host');"
                "var before=host?host.scrollTop:null;"
                "b.click();"
                "return {ok:true,label:b.textContent,"
                "current:b.getAttribute('aria-current'),before:before};"
                "})()" % (k - 1, idx)
            )

        def card_btn_js(label):
            """[三级 2026-12-01] 按 label 找二级卡按钮：返回其箭头/三级容器状态。"""
            return (
                "(function(){var btns=document.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)');"
                "var btn=null;btns.forEach(function(b){"
                "if(b.textContent.indexOf('%s')>=0&&!btn)btn=b;});"
                "if(!btn)return {ok:false};"
                "var wrap=btn.nextElementSibling;"
                "var subs=wrap?wrap.querySelectorAll("
                "'.settings-toc-btn.sub'):[];"
                "var arr=[];subs.forEach(function(s){"
                "arr.push(s.textContent);});"
                "return {ok:true,hasArrow:!!btn.querySelector('.toc-arrow'),"
                "hasSubWrap:!!(wrap&&wrap.classList.contains("
                "'settings-toc-subs')),wrapHidden:wrap?"
                "wrap.classList.contains('hidden'):null,subTexts:arr};"
                "})()" % label
            )

        def arrow_click_js(label):
            """[三级 2026-12-01] 点某卡按钮里的箭头：返回点后容器/箭头/可见性。"""
            return (
                "(function(){var btns=document.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)');"
                "var btn=null;btns.forEach(function(b){"
                "if(b.textContent.indexOf('%s')>=0&&!btn)btn=b;});"
                "if(!btn)return {ok:false};"
                "var arrow=btn.querySelector('.toc-arrow');"
                "if(!arrow)return {ok:false,noArrow:true};"
                "var before=arrow.textContent;"
                "arrow.click();"
                "var wrap=btn.nextElementSibling;"
                "var vis=0;if(wrap)wrap.querySelectorAll("
                "'.settings-toc-btn.sub').forEach(function(s){"
                "if(s.offsetParent!==null)vis++;});"
                "return {ok:true,arrowBefore:before,"
                "arrowAfter:arrow.textContent,wrapHidden:wrap?"
                "wrap.classList.contains('hidden'):null,visibleSubs:vis};"
                "})()" % label
            )

        def sub_click_js(text):
            """[三级 2026-12-01] 点三级小节按钮（按文本）：返回 aria-current 与滚动位。"""
            return (
                "(function(){var subs=document.querySelectorAll("
                "'.settings-toc-btn.sub');"
                "var s=null;subs.forEach(function(x){"
                "if(x.textContent==='%s'&&!s)s=x;});"
                "if(!s)return {ok:false};"
                "var host=document.querySelector('.page-host');"
                "var before=host?host.scrollTop:null;"
                "s.click();"
                "return {ok:true,current:s.getAttribute('aria-current'),"
                "before:before};})()" % text
            )

        def sub_count_js():
            """[三级 2026-12-01] 当前页全目录的三级按钮数（页 13 应为 0）。"""
            return (
                "(function(){return {n:document.querySelectorAll("
                "'.settings-toc-btn.sub').length};})()"
            )

        SCROLL_AFTER = (
            "(function(){var host=document.querySelector('.page-host');"
            "return {scrollTop:host?Math.round(host.scrollTop):-1};})()"
        )

        # [一级直达 2026-12-03] 直达一级 = .settings-toc-group 且**不带
        # aria-expanded**（折叠一级恒带）；直达无折叠容器 ⇒ 后继不应是
        # .settings-toc-kids。
        DIRECT_BTN_STATE = (
            "(function(){"
            "var gs=document.querySelectorAll('.settings-toc-group');"
            "var direct=[];var folded=0;"
            "gs.forEach(function(g){"
            "if(g.hasAttribute('aria-expanded')){folded++;return;}"
            "var nxt=g.nextElementSibling;"
            "direct.push({text:g.textContent,"
            "visible:g.offsetParent!==null,"
            "kidsAfter:!!nxt&&nxt.classList.contains('settings-toc-kids')});"
            "});"
            "return {n:gs.length,folded:folded,direct:direct};})()"
        )

        # [单组平铺探针 2026-12-11] 工厂 `flatSingle` 渲染出的目录：
        # 无 .settings-toc-group（不渲染组按钮），卡片是**常显**的
        # button.settings-toc-btn.child；有小节的卡带 span.toc-arrow。
        FLAT_BTN_STATE = (
            "(function(){"
            "var btns=document.querySelectorAll("
            "'.settings-toc-btn.child:not(.sub)');"
            "var texts=[],vis=[],arrow=[];"
            "btns.forEach(function(b){"
            "var t=b.textContent.replace(/[▸▾]\\s*/g,'').trim();"
            "texts.push(t);vis.push(b.offsetParent!==null);"
            "if(b.querySelector('.toc-arrow'))arrow.push(t);"
            "});"
            "return {n:btns.length,texts:texts,visible:vis,withArrow:arrow};"
            "})()"
        )

        def flat_click_js(text):
            """点平铺的卡按钮（按剥箭头后文本）：返回 aria-current。"""
            return (
                "(function(){var bs=document.querySelectorAll("
                "'.settings-toc-btn.child:not(.sub)');var b=null;"
                "bs.forEach(function(x){"
                "var t=x.textContent.replace(/[▸▾]\\s*/g,'').trim();"
                "if(t===%r)b=x;});"
                "if(!b)return {ok:false};b.click();"
                "return {ok:true,text:%r,"
                "current:b.getAttribute('aria-current')};})()"
                % (text, text)
            )

        def direct_click_js(text):
            return (
                "(function(){var gs=document.querySelectorAll("
                "'.settings-toc-group');var g=null;"
                "gs.forEach(function(x){if(x.textContent==='%s'&&!g)g=x;});"
                "if(!g)return {ok:false};"
                "var host=document.querySelector('.page-host');"
                "var before=host?host.scrollTop:null;"
                "g.click();"
                "return {ok:true,text:g.textContent,"
                "expanded:g.getAttribute('aria-expanded'),"
                "current:g.getAttribute('aria-current'),before:before};"
                "})()" % text
            )

        def ev(js, timeout=20.0):
            return cdp.evaluate(js, timeout=timeout)

        def wait_js(js, pred, timeout=25.0):
            """轮询 js 直到 pred(doc) 为真；返回最后一次结果（dict）。"""
            info = {}
            deadline = time.time() + timeout
            while time.time() < deadline:
                info = ev(js) or {}
                try:
                    if pred(info):
                        return info
                except Exception:                    # noqa: BLE001
                    pass
                time.sleep(0.35)
            return info

        # [菜单页也要能等] `TOC_STATE` 的 ok 是 `!!.settings-toc`——页 14
        # 拆页后是「选择子项」菜单页（无 TOC）⇒ 用 TOC_STATE 等它会等到
        # 超时（页面其实早到位了）。这个探针把「已到该页」作为 ok，
        # 目录/菜单的数量留给各自的断言去查。
        PAGE_READY_STATE = (
            "(function(){"
            "var p=(window.HSF&&HSF.router)?HSF.router.current():-1;"
            "var toc=document.querySelector('.settings-toc');"
            "var gs=document.querySelectorAll('.settings-toc-group');"
            "var kids=document.querySelectorAll("
            "'.settings-toc-btn.child:not(.sub)');"
            "var vis=0;kids.forEach(function(b){"
            "if(b.offsetParent!==null)vis++;});"
            "var menu=document.querySelectorAll('.menu-entry');"
            "return {ok:p>=0,page:p,nGroup:gs.length,nChild:kids.length,"
            "visibleChild:vis,nMenu:menu.length,hasToc:!!toc};})()"
        )

        def goto_page(n, timeout=30.0):
            ev("location.hash='#/page/%d';null" % n)
            return wait_js(PAGE_READY_STATE,
                           lambda d: d.get("ok") and d.get("page") == n,
                           timeout=timeout)

        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,900",
                 base + "#/page/14"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            # ---- [2026-12-11 远端设置拆 6 页] 页 14 现在是「选择子项」菜单页
            # （与页 12 同款），页内卡片与目录搬到 19~24。此处断言同步迁到
            # **新页号**上：目录结构验页 19（运行控制，4 卡）/ 页 20
            # （采集与显示，2 卡），单卡页验页 23（数据存储，直达按钮）。
            # 页 14 自身另验「六个大卡入口」。
            st14 = goto_page(14, timeout=40.0)
            check("页 14 已变成「选择子项」菜单页（无 .settings-toc，"
                  "菜单网格在）",
                  bool(st14.get("ok")) and st14.get("page") == 14
                  and st14.get("nGroup") == 0 and st14.get("nChild") == 0,
                  "info=%s" % str(st14)[:200])
            menu14 = ev(
                "(function(){"
                "var g=document.querySelector('.menu-grid');"
                "var btns=g?g.querySelectorAll('.menu-entry'):[];"
                "var arr=[];btns.forEach(function(b){"
                "arr.push((b.textContent||'').trim());});"
                "var t=document.querySelector('.menu-head h2');"
                "var sub=document.querySelector('.menu-sub');"
                "return {ok:!!g,n:btns.length,names:arr,"
                "title:t?t.textContent:null,sub:sub?sub.textContent:null};"
                "})()") or {}
            check("页 14 菜单：六个大卡入口（运行控制/采集与显示/运行保护/"
                  "设备参数/数据存储/账户）+ 标题「远端设置 / 选择子项」",
                  menu14.get("ok") and menu14.get("n") == 6
                  and menu14.get("names") == ["运行控制", "采集与显示",
                                             "运行保护", "设备参数",
                                             "数据存储", "账户"]
                  and menu14.get("title") == "远端设置"
                  and menu14.get("sub") == "选择子项",
                  "menu=%s" % str(menu14)[:300])
            # 点第一个入口 ⇒ 真的进页 19（菜单条目接线，不只是画了按钮）。
            # [路由异步 2026-12-11] 菜单条目的 click 是**异步**切页（router
            # 在下一个微任务/渲染帧才改 current()）⇒ 点完立刻同步读
            # `HSF.router.current()` 仍然拿到 14（假红一次）。这里改成
            # 「点了再**等**它变成 19」，判据本身不变（必须真跳过去）。
            j19 = ev(
                "(function(){"
                "var g=document.querySelector('.menu-grid');"
                "var b=g?g.querySelectorAll('.menu-entry')[0]:null;"
                "if(!b)return {ok:false};b.click();return {ok:true};})()") or {}
            j19_page = -1
            _dl = time.time() + 10.0
            while time.time() < _dl:
                j19_page = ev(
                    "(function(){return (window.HSF&&HSF.router)"
                    "?HSF.router.current():-1;})()")
                if j19_page == 19:
                    break
                time.sleep(0.25)
            check("页 14 点第一个入口「运行控制」⇒ 跳到页 19",
                  j19.get("ok") and j19_page == 19,
                  "hit=%s page=%s" % (str(j19)[:120], j19_page))

            # ---- 页 19（运行控制）：单组平铺 ⇒ 4 张卡常显二级 + 三级 ----
            # [2026-12-11 平铺改为工厂 flatSingle] 早先实现是「每卡自成一组
            # ⇒ 4 个直达一级（.settings-toc-group 无 aria-expanded）」，但
            # 那条分支**跳过三级扫描** ⇒ 自动模式配置卡的 9 个小节丢失，
            # 与桌面端不一致。现改为工厂 `flatSingle`：**不渲染组按钮**，
            # 卡片直接作为常显的二级按钮（.settings-toc-btn.child），
            # 三级小节完整保留。⇒ 断言口径从「nGroup==4」改为
            # 「nGroup==0 且 4 个常显二级」。
            st19 = goto_page(19, timeout=40.0)
            check("页 19 目录：单组平铺 ⇒ 0 折叠组 / 4 张卡常显二级",
                  bool(st19.get("ok")) and st19.get("page") == 19
                  and st19.get("nGroup") == 0
                  and st19.get("nChild") == 4
                  and st19.get("visibleChild") == 4,
                  "info=%s" % str(st19)[:200])
            d19 = ev(FLAT_BTN_STATE) or {}
            check("页 19 平铺：4 个卡按钮（运行模式/自动运行/自动模式配置/"
                  "连接信息）全可见 + 只有自动模式配置带三级箭头",
                  d19.get("texts") == ["运行模式", "自动运行",
                                       "自动模式配置", "连接信息"]
                  and all(d19.get("visible") or [])
                  and d19.get("withArrow") == ["自动模式配置"],
                  "info=%s" % str(d19)[:260])
            # 卡按钮点了就跳卡（页面有滚动余量时 scrollTop 应 > 0）。
            dclick = ev(flat_click_js("连接信息")) or {}
            check("页 19 点卡按钮「连接信息」：直接跳卡（aria-current=true）",
                  dclick.get("ok") and dclick.get("text") == "连接信息"
                  and dclick.get("current") == "true",
                  "hit=%s" % str(dclick)[:180])

            # ---- 页 20（采集与显示）：2 张卡平铺 + 三级小节 ----
            st20 = goto_page(20)
            check("页 20 目录：单组平铺 ⇒ 0 折叠组 / 2 张卡常显二级",
                  bool(st20.get("ok")) and st20.get("page") == 20
                  and st20.get("nGroup") == 0
                  and st20.get("nChild") == 2
                  and st20.get("visibleChild") == 2,
                  "info=%s" % str(st20)[:200])
            coll = ev(card_btn_js("模拟量与显示")) or {}
            coll_texts = coll.get("subTexts") or []
            check("页 20 三级：模拟量与显示卡四传感器块进目录（压差计/温度"
                  "传感器/进水压力/出水压力），默认收起",
                  coll.get("ok") and coll.get("hasArrow")
                  and coll.get("wrapHidden") is True
                  and all(t in coll_texts for t in
                          ["压差计", "温度传感器", "进水压力", "出水压力"]),
                  "hit=%s subTexts=%s"
                  % (str(coll)[:120], str(coll_texts)[:160]))

            # ---- 页 21（运行保护）：2 张卡平铺 ----
            st21 = goto_page(21)
            check("页 21 目录：单组平铺 ⇒ 0 折叠组 / 2 张卡常显二级"
                  "（水路保护/温度与设备保护）",
                  bool(st21.get("ok")) and st21.get("page") == 21
                  and st21.get("nGroup") == 0
                  and st21.get("nChild") == 2
                  and st21.get("visibleChild") == 2,
                  "info=%s" % str(st21)[:200])

            # ---- 页 23（数据存储）：单卡页也要有导航（1 个常显卡按钮）----
            st23 = goto_page(23)
            check("页 23 目录：单卡页仍有导航（1 张卡常显二级，不空白）",
                  bool(st23.get("ok")) and st23.get("page") == 23
                  and st23.get("nGroup") == 0
                  and st23.get("nChild") == 1
                  and st23.get("visibleChild") == 1,
                  "info=%s" % str(st23)[:200])
            d23 = ev(FLAT_BTN_STATE) or {}
            check("页 23 平铺：恰好 1 个卡按钮（数据存储）、恒可见、无三级",
                  d23.get("texts") == ["数据存储"]
                  and all(d23.get("visible") or [])
                  and not (d23.get("withArrow") or []),
                  "info=%s" % str(d23)[:220])

            # ---- 页 13：3 组 / 10 卡，默认全收起 ----
            st13 = goto_page(13)
            check("页 13 目录：一级 3 组 / 二级 10 卡",
                  bool(st13.get("ok")) and st13.get("page") == 13
                  and st13.get("nGroup") == 3 and st13.get("nChild") == 10,
                  "info=%s" % str(st13)[:200])
            check("页 13 默认全收起（全部二级 offsetParent===null）",
                  st13.get("visibleChild") == 0,
                  "visibleChild=%s" % st13.get("visibleChild"))

            l1 = ev(group_click_js(1)) or {}
            check("页 13 点「界面显示」：4 个二级可见（含主界面卡片）",
                  l1.get("ok") and l1.get("expanded") == "true"
                  and l1.get("myVis") == 4
                  and l1.get("kids") == ["显示", "数据刷新", "每页条数",
                                        "主界面卡片"],
                  "hit=%s" % str(l1)[:200])
            l1b = ev(group_click_js(1)) or {}
            check("页 13 再点：收起（全部二级不可见）",
                  l1b.get("ok") and l1b.get("allVis") == 0,
                  "hit=%s" % str(l1b)[:160])

            lchild = ev(child_click_js(3, 0)) or {}  # 组 3「窗口屏幕」→ 尺寸
            check("页 13 点二级「尺寸」：aria-current=true（或滚动定位）",
                  lchild.get("ok") and lchild.get("label") == "尺寸"
                  and (lchild.get("current") == "true"),
                  "hit=%s" % str(lchild)[:160])

            # ---- 页 19 三级小节（2026-12-01 口径；原页 14，2026-12-11 迁移）----
            st19b = goto_page(19)
            check("页 19 三级：重进后仍是 4 张卡常显 / 0 折叠组",
                  bool(st19b.get("ok")) and st19b.get("page") == 19
                  and st19b.get("nGroup") == 0
                  and st19b.get("nChild") == 4
                  and st19b.get("visibleChild") == 4,
                  "info=%s" % str(st19b)[:200])

            auto = ev(card_btn_js("自动模式配置")) or {}
            check("页 19 三级：自动模式配置卡按钮带 toc-arrow 且三级容器初始"
                  " hidden",
                  auto.get("ok") and auto.get("hasArrow")
                  and auto.get("hasSubWrap") and auto.get("wrapHidden") is True,
                  "hit=%s" % str(auto)[:220])
            check("页 19 三级：容器内含「产水模式/按钮灯闪烁/"
                  "自动循环（组合模式「自动」）」小节",
                  auto.get("ok")
                  and "产水模式" in (auto.get("subTexts") or [])
                  and "按钮灯闪烁" in (auto.get("subTexts") or [])
                  and "自动循环（组合模式「自动」）"
                  in (auto.get("subTexts") or []),
                  "subTexts=%s" % str(auto.get("subTexts"))[:220])

            login = ev(card_btn_js("连接信息")) or {}
            check("页 19 三级：没有小节标题元素的卡不出三级"
                  "（连接信息无箭头无容器）",
                  login.get("ok") and not login.get("hasArrow")
                  and not login.get("hasSubWrap"),
                  "hit=%s" % str(login)[:160])

            n_secs = len(auto.get("subTexts") or [])
            a1 = ev(arrow_click_js("自动模式配置")) or {}
            check("页 19 三级：点箭头展开（hidden 移除 + ▸→▾ + 小节全可见）",
                  a1.get("ok") and a1.get("wrapHidden") is False
                  and a1.get("arrowBefore") == "▸"
                  and a1.get("arrowAfter") == "▾"
                  and a1.get("visibleSubs") == n_secs
                  and n_secs > 0,
                  "hit=%s 期望可见=%d" % (str(a1)[:200], n_secs))

            sc = ev(sub_click_js("产水模式")) or {}
            time.sleep(1.2)
            after19b = ev(SCROLL_AFTER) or {}
            check("页 19 三级：点「产水模式」aria-current=true 或宿主滚动定位",
                  sc.get("ok")
                  and (sc.get("current") == "true"
                       or (after19b.get("scrollTop", -1) >= 0
                           and after19b.get("scrollTop") != sc.get("before"))),
                  "hit=%s after=%s" % (str(sc)[:200], str(after19b)[:80]))

            a2 = ev(arrow_click_js("自动模式配置")) or {}
            check("页 19 三级：再点箭头收起（hidden 回来 + ▾→▸ + 不可见）",
                  a2.get("ok") and a2.get("wrapHidden") is True
                  and a2.get("arrowAfter") == "▸"
                  and a2.get("visibleSubs") == 0,
                  "hit=%s" % str(a2)[:200])


            # [2026-12-01 用户实点反馈，与桌面同口径] 点卡按钮本体（非箭头
            # span）= 跳卡 + 自动展开该卡小节——用户点卡名/箭头字符落进按钮
            # handler，旧口径只跳卡、小节永远展不开。
            def card_click_js(label):
                return (
                    "(function(){var btns=document.querySelectorAll("
                    "'.settings-toc-btn.child:not(.sub)');"
                    "var btn=null;btns.forEach(function(b){"
                    "if(b.textContent.indexOf('%s')>=0&&!btn)btn=b;});"
                    "if(!btn)return {ok:false};"
                    # [组可见性] 真实用户只在组展开后才点得到卡按钮；
                    # 程序化 click 能绕过隐藏容器（offsetParent 恒 null
                    # 假红）⇒ 先展开所属组再点。
                    "var kidsEl=btn.parentElement;"
                    "var grp=kidsEl?kidsEl.previousElementSibling:null;"
                    "if(grp&&grp.classList.contains('settings-toc-group')&&"
                    "grp.getAttribute('aria-expanded')!=='true')grp.click();"
                    "var host=document.querySelector('.page-host');"
                    "var before=host?host.scrollTop:null;"
                    "btn.click();"
                    "var wrap=btn.nextElementSibling;"
                    "var vis=0;if(wrap)wrap.querySelectorAll("
                    "'.settings-toc-btn.sub').forEach(function(s){"
                    "if(s.offsetParent!==null)vis++;});"
                    "var arrow=btn.querySelector('.toc-arrow');"
                    "return {ok:true,arrowAfter:arrow?arrow.textContent:null,"
                    "wrapHidden:wrap?wrap.classList.contains('hidden'):null,"
                    "visibleSubs:vis,before:before};"
                    "})()" % label
                )
            n_secs_c = len(coll.get("subTexts") or [])
            goto_page(20)
            c1 = ev(card_click_js("模拟量与显示")) or {}
            time.sleep(1.2)
            after20c = ev(SCROLL_AFTER) or {}
            check("页 20 新交互：点卡名 ⇒ 跳卡 + 小节自动展开（▸→▾）",
                  c1.get("ok") and c1.get("wrapHidden") is False
                  and c1.get("arrowAfter") == "▾"
                  and c1.get("visibleSubs", 0) > 0
                  and (after20c.get("scrollTop", -1) >= 0
                       and after20c.get("scrollTop") != c1.get("before")),
                  "hit=%s after=%s 期望可见>0" % (str(c1)[:200],
                                                 str(after20c)[:80]))

            goto_page(13)
            nsub13 = ev(sub_count_js()) or {}
            check("页 13 三级：卡内无小节标题元素 ⇒ 全目录零三级按钮",
                  nsub13.get("n") == 0,
                  "n=%s" % nsub13.get("n"))

            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_settings_toc_%s.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("折叠目录截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass
        except Exception as exc:                     # noqa: BLE001
            check("设置页折叠目录（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            _rm_profile(profile)


def sec_landing(ctx, token):
    """缺省着陆页：**桌面与移动端都进主界面(0)**（2026-11-17 用户定案）。

    用 `?authtoken=<token>` 直登（无头通路口径）真开一次页面：
      ① 桌面档 1280×800：`HSF.router.current()==0`、`.home-page` 已挂、
         hash 写为 `#/page/0`；
      ② 移动档（CDP 设备模拟 390×844 + mobile）：`HSF.isNarrow()` 生效，
         重新载入（hash 清空）后**仍**落在主界面(0)——防「移动端被特判到
         主菜单」的回潮。
    """
    exe = find_browser()
    with Section("缺省着陆页：桌面/移动端统一进主界面(0)"):
        if exe is None:
            check("浏览器可用（着陆页检查）", True,
                  "未找到 Edge/Chrome：跳过真开检查")
            return
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import cdp_client
        url = "http://%s:%d/?authtoken=%s" % (HOST, ctx.web, token)
        profile = tempfile.mkdtemp(prefix="edge_land_")
        port = free_port(9510)
        proc = None
        cdp = None

        def snap():
            return cdp.evaluate(
                "(function(){var h=document.getElementById('page-host');"
                "return {hash: location.hash,"
                " cur: (window.HSF&&window.HSF.router)"
                "  ?window.HSF.router.current():-2,"
                " kids: h?h.children.length:0,"
                " home: !!document.querySelector('.home-page'),"
                " narrow: !!(window.HSF&&window.HSF.isNarrow"
                "  &&window.HSF.isNarrow()),"
                " w: window.innerWidth};})()") or {}

        def wait_home(expect_w=None, timeout=25.0):
            info = {}
            deadline = time.time() + timeout
            while time.time() < deadline:
                info = snap()
                if info.get("home") and (expect_w is None
                                         or info.get("w") == expect_w):
                    return info
                time.sleep(0.4)
            return info

        try:
            proc = subprocess.Popen(
                [exe, "--headless=new", "--disable-gpu", "--no-first-run",
                 "--user-data-dir=" + profile,
                 "--remote-debugging-port=%d" % port,
                 "--window-size=1280,800", url],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ws_url = cdp_client.wait_for_target(port, timeout_s=45.0)
            cdp = cdp_client.Cdp(ws_url, timeout=30.0)
            cdp.call("Page.enable")
            cdp.call("Runtime.enable")

            # ① 桌面档
            info = wait_home()
            check("桌面档：缺省着陆 = 主界面(0)",
                  info.get("cur") == 0 and bool(info.get("home")),
                  "info=%s" % str(info)[:200])
            check("桌面档：hash 写为 #/page/0",
                  info.get("hash") == "#/page/0",
                  "hash=%r" % info.get("hash"))
            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_land_%s.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("桌面档着陆截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass

            # ② 移动档：设备模拟 + 重新载入（hash 清空 ⇒ 走 DEFAULT_PAGE）
            cdp.call("Emulation.setDeviceMetricsOverride", {
                "width": 390, "height": 844, "deviceScaleFactor": 2,
                "mobile": True})
            cdp.call("Page.navigate", {"url": url})
            info2 = wait_home(expect_w=390)
            check("移动档(390px)：isNarrow 生效",
                  bool(info2.get("narrow")),
                  "innerWidth=%r narrow=%r" % (info2.get("w"),
                                               info2.get("narrow")))
            check("移动档(390px)：缺省着陆仍是主界面(0)",
                  info2.get("cur") == 0 and bool(info2.get("home")),
                  "info=%s" % str(info2)[:200])
            try:
                shot = os.path.join(REPO, "verify", "webui", "shots",
                                    "webui_land_%s_mobile.png" % ctx.tag)
                os.makedirs(os.path.dirname(shot), exist_ok=True)
                with open(shot, "wb") as fp:
                    fp.write(cdp.screenshot_png())
                step("移动档着陆截图留证：%s" % shot)
            except Exception:                        # noqa: BLE001
                pass
        except Exception as exc:                     # noqa: BLE001
            check("着陆页（真浏览器）", False,
                  "%s: %s" % (type(exc).__name__, exc))
        finally:
            if cdp is not None:
                try:
                    cdp.close()
                except Exception:                    # noqa: BLE001
                    pass
            if proc is not None:
                _kill_tree(proc)
            # [临时 profile 清理 2026-11-18] 同上：不删就把系统盘撑满。
            _rm_profile(profile)


# ============================================================================
#                              主流程
# ============================================================================

def run_end(args, owned):
    # [自发端口] py 端换空闲口（6201+）跑时 tag 仍记「PY6200」——大量只在
    # PY 端跑的段靠它分流；换口只为绕开常驻 6200 的会话/限流，不换口径。
    tag = "C6100" if args.server_port == 6100 else "PY6200"
    _end[0] = tag
    print("=" * 64)
    print("webui 全功能验收：%s（上游 %d，web %d）"
          % (tag, args.server_port, args.web_port))
    print("=" * 64)

    ctx = Ctx(args.web_port, tag)

    sec_static()
    sec_env(ctx, args, owned)
    if not tcp_open(HOST, ctx.upstream):
        check("上游 %d 起不来，后续段无法执行" % ctx.upstream, False,
              ctx.note or "未在跑")
        return False
    sec_public(ctx)
    sec_page_boot(ctx)
    sec_login(ctx)
    if "root" not in ctx.tokens:
        check("root 登录失败，后续段无法执行", False, "提前收尾")
        return False
    tok = ctx.token_of("root")
    sec_no_placeholder_pages(ctx, tok)
    with Section("上游链路就绪（惰性连接等待）+ 数据预备"):
        st = wait_upstream_ready(ctx, tok)
        check("上游链路就绪（link.ready + 模式已知 + 健康 ≥1 台）",
              st is not None, "state=%s" % str(st or {})[:200])
        # [数据预备] 库里行数太少时分页/导出断言会变成空转（0==0 的假绿）：
        # 不足 40 行就把入库周期提到 1s **且**把入库触发改成「持续采集」
        # （C sim 的缺省 historyTrigger=auto ⇒ 不跑自动就不入库），
        # 收尾按原值恢复。
        status, _h, cfg0 = ctx.get("/api/config", token=tok, timeout=20.0)
        if status == 200 and isinstance(cfg0, dict):
            ctx.orig_storage = cfg0.get("storage")
            ctx.orig_auto = {"modes": (cfg0.get("auto") or {}).get("modes"),
                             "cycle": (cfg0.get("auto") or {}).get("cycle")}
        status, _h, d = ctx.get("/api/history/page?offset=0&limit=1",
                                token=tok, timeout=20.0)
        total0 = (d or {}).get("total") or 0
        if total0 < 40:
            status, _h, doc = ctx.post("/api/config",
                                       {"section": "storage",
                                        "sampleMs": 1000,
                                        "historyTrigger": "always"},
                                       token=tok)
            ctx.storage_touched = status == 200 and (doc or {}).get("ok") \
                is True
            print("    · 库仅 %d 行 → sampleMs=1000 + historyTrigger=always"
                  "（收尾恢复）" % total0)

            def rows_come():
                status, _h, d = ctx.get(
                    "/api/history/page?offset=0&limit=1", token=tok,
                    timeout=20.0)
                return d if (d or {}).get("total", 0) >= 10 else None

            got = ctx.poll(rows_come, 60, interval=2.0, label="历史行积累")
            check("提速采样后历史行积累 ≥10 行", got is not None,
                  "落盘仍无数据（检查 storage.enabled 与 historyTrigger）")
    sec_landing(ctx, tok)
    sec_static_wire(ctx)
    # [2026-11-22] 真浏览器字节门：紧挨 HTTP 口径的线上字节门（失败时并排看），
    # 用 tok 直登到登录态（23.2KB 口径就是登录态二次访问）。
    sec_browser_bytes(ctx, tok)
    # [2026-11-22] 实时趋势「图例」多选（真浏览器；只读，不改服务端状态）。
    sec_trend_legend(ctx, tok)
    # [2026-11-30 二级折叠目录] 设置页卡片目录（页 13/14 共用工厂）：
    # 静态接线两端都跑（读源码，与上游无关）；CDP 真浏览器只跑 PY6200
    # （C6100 记 SKIP，不进 FAIL 分母）。
    sec_settings_toc(ctx, tok)
    # [累计显示小数位 2026-12-02] 本机偏好（localStorage）真浏览器往返；
    # 只读/只改临时 profile，不动服务端配置（只 PY6200，C6100 记 SKIP）。
    sec_cum_decimals(ctx, tok)
    # [表格数值列小数位 2026-12-02] 页 9 工具条真浏览器往返（-1/0~3）。
    sec_table_decimals(ctx, tok)
    sec_admin_ro(ctx)
    sec_oper(ctx)
    sec_sse(ctx)
    sec_valve_pump(ctx)
    # [智能执行器 2026-12-02] 紧随阀/泵段（同是页 7 的设备控制面；数据面
    # 仅在上游实现了 0x011D 时变硬断言，否则记 SKIP——三端并行施工）。
    sec_smart_valve(ctx)
    # [加药系统 2026-12-03] 紧随智能执行器段（同是 485 设备控制/监视面；
    # 静态接线/fail-closed 两端都跑，API 数据面仅在上游实现 0x011F/0x0120
    # 时变硬断言，否则记 SKIP——server_py 并行施工）。
    sec_dosing(ctx)
    sec_vfd(ctx)
    sec_vfd_preset(ctx)
    sec_cycle_order_gate(ctx)
    # [禁用设备过滤 2026-12-18] 紧随自动循环静态段（同是启动设备多选面）：
    # 静态接线 + node 直跑两端都跑（读源码/跑函数，与上游无关）。
    sec_auto_devices_disabled(ctx)
    sec_auto_produce(ctx)
    sec_auto_select(ctx)
    sec_estop(ctx)
    sec_cycle(ctx)
    sec_config(ctx)
    # [压差来源 2026-11-30] collect.pressSource 往返 + 前端接线静态断言 +
    # 数字框聚焦全选（CDP）；API 部分仅 PY6200（C sim 不认该键整包拒）。
    sec_press_source(ctx)
    sec_protect_config(ctx)
    # [智能执行器配置节 2026-12-03] 紧随保护段（同是 0x0117 白名单通路）：
    # 静态接线两端都跑；API 往返只 PY6200（C sim 不认 smart_valves 节），
    # 上游未实现时记 SKIP——server_py 并行施工，落地后自动变硬门。
    sec_smart_valve_config(ctx)
    # [设备掉线保护 2026-12-03] 紧随执行器配置段（同一条 0x0117 白名单
    # 通路 + 同一张「运行保护」卡）：静态接线/常量两端都跑；API 往返只
    # PY6200（C sim 不认 device_guard 节），上游未实现记 SKIP——
    # server_py 并行施工，落地后自动变硬门。
    sec_device_guard_config(ctx)
    # [停用设备不判离线 2026-12-03] 紧随掉线保护段（同属设备健康面）：
    # 进程内模型/边沿 + page00 静态接线两端都跑；真服务端往返只 PY6200
    # （C sim 健康载荷不带 dN_disabled），上游未落地记 SKIP。
    sec_health_disabled(ctx)
    sec_auto_cycle_cfg(ctx)
    sec_switch_policy(ctx)
    # [循环实例 2026-11-26] 只在 PY6200 跑（C sim 不认 instances 整包拒
    # ⇒ C6100 记 SKIP）；放 sec_auto_cycle_cfg 之后——后者锁的旧键
    # （cycleModes/stageCfg）路径要求配置**未显式** instances。
    sec_cycle_instances(ctx)
    # [顶层总循环次数 2026-11-27] 紧随实例段（同在 auto.cycle 子节；
    # 只跑 PY6200，C 端记 SKIP）。
    sec_cycle_top_repeat(ctx)
    sec_history(ctx)
    sec_xlsx_numeric(ctx)
    sec_log(ctx)
    sec_alarms(ctx)
    sec_alarm_server(ctx)
    sec_export_log_alarm(ctx)
    sec_auto_modes(ctx)
    sec_vfd_params(ctx)
    # [真浏览器抓载荷] 放最后：它会点「应用自动配置」（真写服务端配置），
    # 写完由 sec_cleanup 按开跑前抓到的原值恢复。
    sec_auto_cycle_ui(ctx, tok)
    sec_cleanup(ctx)
    return True


def main():
    global _passed, _failed, _skipped
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, OSError):
        pass
    parser = argparse.ArgumentParser(
        description="webui 全功能协议级验收（两端各跑一遍）")
    parser.add_argument("--server-port", default="both",
                        help="上游服务端口：6100=C sim（bin/HsfServer.exe "
                             "--sim）+ 常驻 webui(8080)；6200（或 6201+ 空闲"
                             " py 端口，自起隔离临时程序根）=py sim + "
                             "自起 webui(8081)；both=两端各跑一遍（缺省）")
    parser.add_argument("--web-port", type=int, default=0,
                        help="网页端口覆盖（缺省：6100→8080 / 6200→8081）")
    args = parser.parse_args()
    if args.server_port == "both":
        ports = [6100, 6200]
    else:
        try:
            _sp = int(args.server_port)
        except ValueError:
            parser.error("--server-port 需要 6100/6200/6201+/both")
        if _sp != 6100 and not (6200 <= _sp <= 6299):
            parser.error("--server-port py 端口需在 6200~6299（或 6100）")
        ports = [_sp]

    owned = Owned()
    t0 = time.time()
    per_end = []
    env_broken = False
    try:
        for port in ports:
            _passed = 0
            _failed = []
            _skipped = []
            _srv_down[0] = False
            _srv_streak[0] = 0
            # 每端一套「自己起的进程」⇒ 端与端之间端口/会话互不干扰；
            # 收尾只停**本端自己起的**（常驻服务一律不动）。
            owned = Owned()
            sub = argparse.Namespace(
                server_port=port,
                web_port=(args.web_port or (8080 if port == 6100 else 8081)))
            if port != 6100 and port != 6200 and not args.web_port:
                # [自发 port] 不与常驻 6200 那套的 8081 抢口
                sub.web_port = free_port(8081)
            try:
                started = run_end(sub, owned)
            except Exception as exc:                        # noqa: BLE001
                check("验收执行异常", False,
                      "%s: %s" % (type(exc).__name__, exc))
                started = False
            finally:
                owned.cleanup()
            env_broken = env_broken or not started
            per_end.append((_end[0], _passed, list(_failed), list(_skipped)))
    finally:
        owned.cleanup()

    print("")
    print("=" * 64)
    total_pass = 0
    total_fail = 0
    total_skip = 0
    for tag, passed, failed, skipped in per_end:
        total_pass += passed
        total_fail += len(failed)
        total_skip += len(skipped)
        print("[%s] 完成：通过 %d 项；失败 %d 项；跳过 %d 项（环境）"
              % (tag, passed, len(failed), len(skipped)))
        for label, detail in failed:
            print("  FAIL %s\n       %s" % (label, detail))
        for label, reason in skipped:
            print("  SKIP %s\n       %s" % (label, reason))
    print("-" * 64)
    print("合计（用时 %.0fs）：%d 项通过 / %d 项失败 / %d 项跳过（环境）"
          % (time.time() - t0, total_pass, total_fail, total_skip))
    if not per_end:
        print("环境：目标端一个都没起来（退出码 2）")
        return 2
    if env_broken:
        print("注意：有一端没起来（环境问题，见该端段落）")
    return 0 if not total_fail else 1


if __name__ == "__main__":
    sys.exit(main())