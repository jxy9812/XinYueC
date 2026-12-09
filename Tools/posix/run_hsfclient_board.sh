#!/bin/bash
# ============================================================================
#  HSF 板端 Python 客户端启动脚本（仓库规范副本）2026-12-09
#
#  板上实际执行路径以 hsfclientpy 单元的 ExecStart 为准（历史口径
#  /usr/bin/run_hsfclient.sh）。改动后：scp 覆盖板上脚本 =>
#  systemctl restart hsfclientpy（SSH 口令走 SSH_ASKPASS，见
#  Tools/posix/hsf-board-deploy.sh 的 askpass 套路）。
#  本副本与 .zcode/tmp/run_hsfclient_board_now.sh 同源同步。
# ============================================================================
# ============================================================================
#  HSF Python 客户端启动脚本 —— 照 /usr/bin/run.sh 的结构抄
#
#  原 XGui demo 的全屏自启就是这条路径（run_test.service → run.sh），
#  它跑得正常，故这里逐条对齐，不做额外发挥：
#    ① 设 DISPLAY / QT_XCB_GL_INTEGRATION / QT_QPA_PLATFORM
#    ② xrandr 配 DSI-1 = 1280x800 主屏
#    ③ xinput 把触摸屏映射到 DSI-1
#    ④ 启动程序 --fullscreen
#  面板**不隐藏**（原来也不隐藏，全屏窗口自然盖住它）。
# ============================================================================

export DISPLAY=:0
export QT_XCB_GL_INTEGRATION=none
export QT_QPA_PLATFORM=xcb

# ---- 独立启动画面进程（tkinter；动画/进度与主程序事件循环完全解耦——
# 先重置进度文件（清掉上一轮留下的 DONE=1——否则新画面进程第一拍
# 读到就自毁，启动画面整段消失 2026-12-09 现场实锤）----
printf 'stage=正在启动…
value=0
total=19
DONE=0
' > /tmp/hsf_boot_progress 2>/dev/null || true

# 主程序建远端设置页 14.8s 阻塞不再冻结画面。退出由画面进程自管
#（进度文件 DONE=1 / 主 pid 消失 / 90s 超时）----
export HSF_BOOT_SPLASH_PROC=1
( cd /root/Desktop/XinYueC/hsf_client_py && /usr/bin/python3 -m hsfsrv_client.boot_splash > /tmp/bs_run.log 2>&1 & )

# ---- 等 X 就绪（开机时 run.sh 靠 xrandr 反复失败-重试；这里显式等）----
for i in $(seq 1 120); do
    timeout 2 xdpyinfo -display :0 >/dev/null 2>&1 && break
    sleep 0.5
done

# ---- 显示配置 ----
# [为什么不设 --mode / --rotate] 本板 DSI-1 的原生模式名是 800x1280
# （竖屏原生 + 驱动旋转成 1280x800 横屏）：
#   · 写死 "--mode 1280x800" 报 "cannot find mode 1280x800"，且会让**整条**
#     xrandr 作废（厂商 /usr/bin/run.sh 第 7 行同样如此，是已知噪音）；
#   · 写 "--rotate normal" 会把驱动旋转抹掉 ⇒ 屏幕真变成 800x1280 竖屏
#     （2026-11-10 实测，客户端窗口跟着变成 800x1280）。
# 故这里只做「定位 + 主屏」，旋转沿用开机状态（DSI-1 rotate right = 1280x800）。
xrandr --output DSI-1 --pos 0x0 2>/dev/null
xrandr --output DSI-1 --primary

# ---- 触摸映射（照 run.sh）----
xinput map-to-output "ILITEK ILITEK-TP" DSI-1
xinput map-to-output "ILITEK ILITEK-TP Mouse" DSI-1

# ---- 等窗口管理器接管（xfwm4 起来前全屏窗口会被重映射成 UnMapped）----
for i in $(seq 1 120); do
    W=$(xprop -root -notype _NET_SUPPORTING_WM_CHECK 2>/dev/null | sed -n 's/.*# //p')
    [ -n "$W" ] && [ "$W" != "0x0" ] && break
    sleep 0.5
done
sleep 1

# ---- 面板配置（2026-12-07 首修；2026-12-09 晚回原配置 + 幂等硬化）----
# [真根因 2026-12-09 定位] 远端设置页每次进页的 populate 在 UI 线程阻塞
# 数百毫秒（板端 ARM）=> Qt 应答不了 X11 焦点/状态握手 => xfce4-panel 的
# 「全屏窗在用」判决失效抬面板——12-07 的 autohide=2 只是遮罩。客户端
# 已在 _populate_if_changed（pages_other.py）拆掉同文档重铺，panel 恢复
# **原配置 autohide=0**（常显、被全屏窗自然盖住；用户 12-09 拍板「我就是
# 想原来的配置」）。要回遮罩口径：HSF_PANEL_AUTOHIDE=2 或改下面缺省值。
# [幂等硬化] 等 xfconfd 就绪（开机时序曾让 xfconf-query 写失败被
# || true 静默吞掉）=> 动态枚举全部 panel 号（此前写死 1 2）=> 逐块写入
# +回读校验，失败落 $HSF_PANEL_LOG（默认 /root/hsf_panel_fix.log）=>
# 重复/孤儿 xfce4-panel 进程取证+清理（孤儿不吃 xfconf 配置；
# HSF_PANEL_KILL_DUP=0 关闭清理）。
PANEL_LOG="${HSF_PANEL_LOG:-/root/hsf_panel_fix.log}"
PANEL_AUTOHIDE="${HSF_PANEL_AUTOHIDE:-0}"
panel_log() { echo "$(date '+%F %T') $*" >> "$PANEL_LOG"; }
if command -v xfconf-query >/dev/null 2>&1; then
    # 等 xfconfd 就绪（最多 60s；本单元可能比它先起）
    for i in $(seq 1 60); do
        xfconf-query -c xfce4-panel -p /panels >/dev/null 2>&1 && break
        sleep 1
    done
    # 动态枚举全部 panel 号（写死 1 2 的教训：panel 布局会变）
    PANELS="$(xfconf-query -c xfce4-panel -p /panels 2>/dev/null | tr '\n' ' ')"
    if [ -z "$PANELS" ]; then
        PANELS="$(xfconf-query -c xfce4-panel -l 2>/dev/null |
            sed -n 's#^/panels/panel-\([0-9][0-9]*\)/.*#\1#p' |
            sort -u | tr '\n' ' ')"
    fi
    [ -z "$PANELS" ] && PANELS="1 2"
    for P in $PANELS; do
        xfconf-query -c xfce4-panel -p /panels/panel-$P/autohide-behavior \
            -s $PANEL_AUTOHIDE --type int 2>/dev/null \
            || xfconf-query -c xfce4-panel -p /panels/panel-$P/autohide-behavior \
            -n -t int -s $PANEL_AUTOHIDE 2>/dev/null
        V="$(xfconf-query -c xfce4-panel -p /panels/panel-$P/autohide-behavior 2>/dev/null)"
        if [ "$V" != "$PANEL_AUTOHIDE" ]; then
            panel_log "panel-$P autohide-behavior 写入失败（读到 '$V'，期望 $PANEL_AUTOHIDE）"
        else
            panel_log "panel-$P autohide-behavior=$PANEL_AUTOHIDE OK"
        fi
    done
else
    panel_log "xfconf-query 不可用——面板隐藏配置未设置"
fi

# ---- 部署目录（2026-11-10 起：/root/Desktop/XinYueC/hsf_client_py，
#      旧的 /root/hsfcli 是上一代部署，保留但不再使用）----
cd /root/Desktop/XinYueC/hsf_client_py

# ---- 连**本机** Python 服务端（cfg: server.port=6100）----
# [为什么写死 127.0.0.1] 客户端与服务端同机跑；旧单元里的
# "--auto 192.168.1.249" 是板子换网卡前的旧地址（现 eth1=192.168.0.10），
# 照抄会直接登录失败退出、被 Restart=on-failure 拉成重启循环。
export HSF_WEB_DIR=/root/Desktop/XinYueC/hsf_webui
# ---- 启动窗口追踪（残留窗排查取证，抓完撤）----
exec /usr/bin/python3 -m hsfsrv_client --port 6100 --fullscreen
