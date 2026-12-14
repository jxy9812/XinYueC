# 交叉编译与部署指南（RK3568 / RK3506 / MCGS armel）

> 2026-12-13 文档整理：原三份按目标板分篇的指南逐字合并为本卷；每篇保留
> 独立章节与原逐步取证链，源文件已删除。外部引用请写
> `docs/cross-compile.md#chapter-N`。

## 章节目录

1. [RK3568（aarch64）](#chapter-1)
2. [RK3506（arm）](#chapter-2)
3. [昆仑通态屏（armel）](#chapter-3)

---

<a id="chapter-1"></a>

## RK3568（aarch64）

> 原文件：`docs/cross-compile-rk3568.md`（已并入本卷）


> 2026-10-26 首次打通。目标：在 Windows/WSL 上交叉编译 XinYueC 的 aarch64 产物并部署到
> RK3568 平板（192.168.0.10），替代板端原生编译（板端 4 核 A55 全量构建约 40 分钟，
> 交叉构建约 3 分钟）。本文记录完整的踩坑过程与可复制的命令序列。

#### 0. 目标设备画像

| 项 | 值 |
| --- | --- |
| 主机名 / SoC | hd-rk3568 / RK3568（4×Cortex-A55） |
| 系统 | Debian 11.11（aarch64），glibc **2.31**，裁剪镜像（部分 -dev 包缺失） |
| 桌面 | Xfce + LightDM（DISPLAY=:0），触摸屏 ILITEK ILITEK-TP（DSI-1 1280x800）+ HDMI-1 1920x1080 |
| 板端工具链 | gcc 10.2 / cmake 3.18（可用但极慢） |
| 自启程序 | `run_test.service → /usr/bin/run.sh → /usr/bin/RK3568-IP-V2`（标题"万象奥科平板整机外设测试程序"） |
| 凭据 | root / hmklj20250803（2026-10-28 改密，旧 root/root 失效；部署脚本可用环境变量 `RK3568_PASS` 覆盖） |

#### 1. 总路线

```
Windows 仓库 (F:\Code\CMake\XinYueC)
  └─ tar 源码 → WSL Ubuntu 26.04 (/root/xinyuec-src)
       └─ aarch64-linux-gnu-gcc 15 + 板子 sysroot (/root/board-sysroot)
            └─ 产物 out-arm/XGuiWindowDemo_Test (glibc 上限 2.29)
                 └─ scp → 板子 /root/Desktop/XinYueC/bin/ → run_demo.sh
```

关键结论先行：**Ubuntu 26.04 的交叉 gcc15 自带 glibc 2.42，与板子 glibc 2.31 差距过大，
直接编译产物无法运行；必须用板子自身的库做 sysroot，且要绕过交叉 gcc 内建搜索目录的
多个陷阱**（见 §4）。

#### 2. 环境准备（一次性）

```bash
### WSL2 + Ubuntu（需管理员，首次安装后要重启一次 Windows 完成组件启用）
wsl --install -d Ubuntu --no-launch      # UAC 提权后执行；重启后 ubuntu.exe install --root 注册发行版

### WSL 内（root）
apt-get install -y gcc-aarch64-linux-gnu g++-aarch64-linux-gnu cmake make pkg-config
```

注意：仓库守卫**禁止交叉产物写入仓库 bin/**（CMakeLists.txt 配置期直接报错），
必须用 `-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=` 指到私有目录。

#### 3. 制作板子 sysroot（一次性，板子系统不变则无需重做）

在板子上打包三类内容（注意：**tar 创建归档不展开通配符**，必须让 shell 先展开，
即进入目录后用裸 glob，不要加引号）：

```bash
ssh root@192.168.0.10
### 1) 全量头文件
cd / && tar czf /tmp/sysroot-include.tgz usr/include
### 2) 运行库全量（含 .so.N 符号链接——缺失会导致链接器静默回落到宿主库！）
cd / && tar czf /tmp/sysroot-lib.tgz lib/aarch64-linux-gnu/lib*
### 3) usr/lib 下的 dev 软链与 .pc 文件（板子缺包时按需补）
cd /usr/lib/aarch64-linux-gnu && tar czf /tmp/sysroot-dev.tgz \
    libc* libm* libpthread* libdl* librt* libdbus* libfontconfig* libusb* \
    libsystemd* liblz4* libzstd* libexpat* libfreetype* libpng* libxml2* \
    libX11* libxcb* pkgconfig dbus-1.0 fontconfig
```

传到 WSL 解开并**修复断链**（板子的 dev 软链多为绝对路径 `/lib/...`，进 sysroot 必断）：

```bash
wsl -d Ubuntu -u root
mkdir -p /root/board-sysroot && tar xzf <各tgz> -C /root/board-sysroot
### 修复断链：目标在 sysroot 内的改为相对链接
find /root/board-sysroot -xtype l | while read -r l; do
    d=$(dirname "$l"); b=$(basename "$(readlink "$l")")
    [ -e "$d/$b" ] && ln -sf "$b" "$l" || \
    { [ -e "/root/board-sysroot/lib/aarch64-linux-gnu/$b" ] && \
      ln -sf "../../lib/aarch64-linux-gnu/$b" "$l"; }
done
```

#### 4. 踩坑实录（问题 → 根因 → 解法）

##### 坑①：aarch64 编译器不认 `-mfpu=neon`
- 现象：`cc: error: unrecognized command-line option '-mfpu=neon'`（板端与交叉同样报错）。
- 根因：CMakeLists 给 `XGuiRemoteCodec.c` 无条件追加 `-mfpu=neon`（ARM32 专用参数，
  NEON 在 aarch64 是标配且 gcc 直接拒绝该参数），条件里 `^(arm|aarch64)` 把 aarch64 也匹配了。
- 解法：条件改为 `MATCHES "^arm"`（已修在仓库 CMakeLists.txt，见 §7 未提交清单）。
  临时绕过：`-DXGUI_REMOTE_NEON=0`。

##### 坑②：链接大面积 undefined reference（原子/时间/设备文件符号）
- 现象：`XAtomic_load_uintptr_t`、`XDateTime_currentMSecsSinceEpoch`、`XDeviceFile_remove` 等未定义。
- 根因：这些符号实现在 `Drive/`（`Drive/Compiler/gcc/XAtomic_GCC.c`、`Drive/Posix/**`），
  源码打包时漏传了 Drive 目录。
- 解法：补齐 `Drive/`（CMakeLists 会 GLOB `Drive/*.c`）。

##### 坑③：产物要求 GLIBC_2.38+，板子 2.31 拒载
- 现象：`/lib/.../libc.so.6: version 'GLIBC_2.43' not found`。
- 根因：默认链接到 Ubuntu 交叉 glibc 2.42/2.43，符号版本被烘焙进产物。
- 解法：整条链路以板子 sysroot 为准（坑④⑤⑥⑦都是这一步的细化）。
- **验收红线**：`aarch64-linux-gnu-readelf --dyn-syms -W <产物> | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1`
  输出必须 ≤ 2.31（实测 2.29）。

##### 坑④：`--sysroot` 管不住 Ubuntu 交叉 gcc 的内建搜索目录（本案最大坑）
- 现象：`-H` 显示 stdlib.h 来自 `/usr/aarch64-linux-gnu/include`（宿主 2.42 头），
  链接 `-Wl,-t` 显示 libc.so 来自 `/usr/aarch64-linux-gnu/lib`（宿主 2.42 库），
  产物出现 `__isoc23_*`、`atan2f@GLIBC_2.43`。
- 根因：Ubuntu 交叉工具链的内建搜索目录是**绝对路径**，`--sysroot` 只重写 `=` 前缀
  目录；用户 `-L`、`LIBRARY_PATH` 都排在内建目录之后。
- 解法：头文件用 `-I/root/board-sysroot/usr/include`（排在系统目录前），
  库用 **`-B/root/board-sysroot/usr/lib/aarch64-linux-gnu/`**（`-B` 是唯一能压过
  gcc 内建库目录的手段，实测有效）。

##### 坑⑤：板子裁剪镜像的 libpthread.so 是真实 ELF 而非 ld 脚本
- 现象：`libdl.so.2: undefined reference to '_dl_sym@GLIBC_PRIVATE'`、
  `__libc_fcntl64@GLIBC_PRIVATE` 等一串私有符号未定义。
- 根因：正常发行版 `/usr/lib/libpthread.so` 是链接脚本（GROUP .so.0 + nonshared.a）；
  该板子镜像里它就是 ELF 本体，其 DT_NEEDED（`ld-linux-aarch64.so.1`、`libc.so.6`）
  位于 sysroot **顶层 `/lib`**，而交叉 ld 内建搜索目录不覆盖该处，回落到宿主 2.42
  ——2.42 已删除 `__libc_fcntl64` 等私有符号，于是雪崩。
- 解法：链接参数显式加
  `-L/root/board-sysroot/lib/aarch64-linux-gnu -L/root/board-sysroot/lib`
  与 `-Wl,-rpath-link,<同前两目录>`。
  **注意顺序**：usr/lib（有 .so 链接脚本）必须排在 /lib 之前，否则 `-lrt` 会先摸到
  `/lib` 里的静态 `librt.a`，报 `__shm_directory@@GLIBC_PRIVATE`。

##### 坑⑥：板子 dev 软链是绝对路径，入 sysroot 即断链
- 现象：`cannot find /root/board-sysroot/usr/lib/aarch64-linux-gnu/libdbus-1.so`（文件明明在）。
- 根因：软链目标 `/lib/aarch64-linux-gnu/libdbus-1.so.3.19.17` 是绝对路径，指向 WSL 自己的根。
- 解法：见 §3 的断链修复脚本；板子缺 dev 包的（libusb-1.0.so、libsystemd.so）按
  运行库文件名手工补 `../../lib/aarch64-linux-gnu/<name>.<N>` 相对软链。

##### 坑⑦：C23 的 `__isoc23_*` 符号
- 现象：`undefined reference to '__isoc23_strtol/__isoc23_sscanf/...'`。
- 根因：gcc15 默认 gnu23，glibc≥2.38 头文件把 strtol/sscanf 家族重定向到
  `__isoc23_*`（2.38 新符号），板子 2.31 头文件无此重定向、2.31 库无此符号。
- 解法：垫片对象 `/root/isoc23_shim.c`（以 sysroot 头编译，纯转发到实名函数），
  作为首个输入文件挂进 `CMAKE_EXE_LINKER_FLAGS_INIT`。语义差异仅 C23 新增的
  `0b` 二进制字面量前缀解析，demo 场景可忽略。

##### 坑⑧：pkg-config 抓宿主路径
- 现象：`fatal error: dbus/dbus.h`（XPlatformNativeWindow_posix.c 的 fcitx DBus 前端
  无条件 include；CMakeLists 的 dbus 发现走 pkg-config）。
- 根因：交叉时宿主 pkg-config 返回 x86_64 路径；WSL 甚至没装 pkg-config 时
  `find_package(PkgConfig)` 直接跳过发现。
- 解法：装宿主 pkg-config，并在工具链文件里
  `set(ENV{PKG_CONFIG_LIBDIR} "<sysroot>/usr/lib/aarch64-linux-gnu/pkgconfig")`
  与 `set(ENV{PKG_CONFIG_SYSROOT_DIR} "<sysroot>")`，让所有 .pc 解析到目标侧。

##### 坑⑨：新代码 POSIX 平台编译错误（与交叉无关，板端同样会挂）
- `XPlatformNativeWindow_posix.c:2661` `XAlignment_Center` 未声明：图标接线代码漏
  `#include "XAlignment.h"`（Win32 经其他头间接带入，POSIX 暴露）。已修在仓库。

##### 坑⑩：Git Bash tar 直读 DrvFs 静默丢文件
- 现象：mbedtls 的 37 个头只有 36 个落进 WSL（`build_info.h` 消失），编译报错却是
  间接的 `fatal error: mbedtls/build_info.h: No such file or directory`，毫无丢失痕迹。
- 根因：MSYS tar 读 DrvFs（F: 盘）时按 inode 归并归档成员（硬链接判定），
  个别文件被静默吞掉；tar 退出码只有读取失败才报错。
- 解法：源码同步一律 `git archive --format=tar HEAD | tar xf -`，并校验
  `git ls-files | wc -l` 与解出文件数一致（一键脚本已内置该校验）。

##### 坑⑪：git archive 不带 gitignore 的本地配置
- 现象：改用 git archive 后 cmake 配置期即挂：
  `CMakeLists.txt:220: include could not find requested file: CMake_Config.cmake`。
- 根因：根目录 `CMake_Config.cmake` 是 gitignore 的本地配置（仓库只有
  `_template` 模板），git archive 只打包被跟踪文件。
- 解法：归档解开后单独 `cp /mnt/<repo>/CMake_Config.cmake`；一键脚本已内置。

##### 坑⑫：wsl 独立 argv 传 POSIX 路径被 MSYS 改写
- 现象：`wsl ... bash -s "$WSL_SRC"` 里的 `/root/xinyuec-src` 变成
  `D:/Program Files/Git/root/xinyuec-src`，cmake 报源目录不存在。
- 根因：MSYS 只对「看起来像路径的独立 argv token」做改写；藏在
  `bash -c "rm -rf /root/..."` 这类大字符串里的路径反而安然无恙。
- 解法：跨 wsl.exe 传参一律把路径写死在带引号 heredoc/`bash -c` 字符串内，
  不作为独立 argv 传递（一键脚本全线如此）。

##### 附加：WSL 运维注意
- `wsl.exe` 退出会带走同会话 nohup 后台进程，WSL 内长任务要么前台同步跑，要么 `setsid`；
- WSL 的 `/tmp` 会在实例空闲回收后被清空，跨命令的中间文件放 `/root`；
- Git Bash 调 `wsl -- cp /root/...` 会被 MSYS 路径转换改写，用 `bash -c '...'` 包一层；
- cmake 失败时 `&& make` 不会执行，tail 到的是上一次的旧 make 日志，极易误判——
  每次构建先删旧日志，或失败时只看当次日志（一键脚本已按此处理）；
- `bash -s <<EOF` 的脚本里调 ssh 必须 `-n`：ssh 会把 heredoc 剩余脚本字节当自己的
  stdin 吸走，表现为首条 ssh 之后的命令全部静默消失、整体仍退出 0
  （2026-10-28 实踩：stop 生效、scp/start/pgrep 全没跑却报部署成功）。

#### 5. 工具链文件（/root/toolchain-aarch64.cmake，当前可用版本）

```cmake
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER /usr/bin/aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER /usr/bin/aarch64-linux-gnu-g++)
set(ENV{PKG_CONFIG_LIBDIR} "/root/board-sysroot/usr/lib/aarch64-linux-gnu/pkgconfig")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "/root/board-sysroot")
set(CMAKE_C_FLAGS_INIT "-B/root/board-sysroot/usr/lib/aarch64-linux-gnu/ -I/root/board-sysroot/usr/include --sysroot=/root/board-sysroot")
set(CMAKE_CXX_FLAGS_INIT "-B/root/board-sysroot/usr/lib/aarch64-linux-gnu/ -I/root/board-sysroot/usr/include --sysroot=/root/board-sysroot")
set(CMAKE_EXE_LINKER_FLAGS_INIT "/root/isoc23_shim.o -B/root/board-sysroot/usr/lib/aarch64-linux-gnu/ --sysroot=/root/board-sysroot -L/root/board-sysroot/usr/lib/aarch64-linux-gnu -L/root/board-sysroot/lib/aarch64-linux-gnu -L/root/board-sysroot/lib -Wl,-rpath-link,/root/board-sysroot/lib/aarch64-linux-gnu -Wl,-rpath-link,/root/board-sysroot/lib")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-B/root/board-sysroot/usr/lib/aarch64-linux-gnu/ --sysroot=/root/board-sysroot -L/root/board-sysroot/usr/lib/aarch64-linux-gnu -L/root/board-sysroot/lib/aarch64-linux-gnu")
set(CMAKE_SYSROOT /root/board-sysroot)
set(CMAKE_FIND_ROOT_PATH /root/board-sysroot)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
```

#### 6. 日常构建与部署

> **一键脚本**：`Tools/posix/cross-compile-rk3568.sh` 已固化本节全流程——
> git archive 同步（含 CMake_Config.cmake 补拷与文件数校验）→ 编译 →
> GLIBC 红线验收 → `--deploy` 自动部署板子并重启自启服务。
> 手工流程保留如下备查。

```bash
### —— WSL 内构建（源码更新后：先从 Windows 侧同步改动文件到 /root/xinyuec-src）——
cd /root/xinyuec-src && mkdir -p build-x && cd build-x
cmake .. -DCMAKE_BUILD_TYPE=Release \
         -DCMAKE_TOOLCHAIN_FILE=/root/toolchain-aarch64.cmake \
         -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=/root/xinyuec-src/out-arm
make -j$(nproc) XGuiWindowDemo_Test        # 增量构建约 1~3 分钟

### 验收：GLIBC 上限必须 ≤ 2.31
aarch64-linux-gnu-readelf --dyn-syms -W ../out-arm/XGuiWindowDemo_Test \
  | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1

### —— 部署到板子 ——
scp ../out-arm/XGuiWindowDemo_Test root@192.168.0.10:/root/Desktop/XinYueC/bin/

### —— 板端运行（布局见下；参数=自动退出秒数，不传则常驻）——
ssh root@192.168.0.10 '/root/Desktop/XinYueC/run_demo.sh 6'
```

板子上的部署布局（**必须保持 bin + Library 兄弟关系**：demo 按
`<exeDir>/../Library/XFont/XFontOutlineCommon` 绝对路径探测字体；码表按进程 cwd
相对路径加载，故需 `cd bin` 再启动——run_demo.sh 已封装）：

```
/root/Desktop/XinYueC/
├── bin/XGuiWindowDemo_Test    # aarch64 产物
├── bin/*.TXT *.BIN            # XCHAR_COMPACT.BIN 等码表
├── Library/XFont/             # XFontOutlineCommon.otf/.ttc 等
├── Library/VirtualKeyboard/
├── run_demo.sh                # cd bin && export DISPLAY=:0 && exec ./XGuiWindowDemo_Test "$@"
└── build-info.txt
```

运行正常的判据（stderr 观测）：

```
[0.105] phase: app created
XGuiWindowDemo: switch page=0 (按钮演示)
[0.510] phase: DemoWin_create done
xpwn: XI2 touch enabled (v2.2)
```

`[ime-dbus] CreateInputContext 失败: ... Fcitx ...` 为无害告警（板上无 fcitx portal，
自动回退），不影响运行。

#### 7. 遗留事项

1. **仓库未提交修改**（下次更新代码前先提交，否则会被覆盖）：
   - `CMakeLists.txt`：`XGUI_REMOTE_NEON` 条件 `^(arm|aarch64)` → `^arm`（坑①根修）；
   - `Drive/Posix/Graphics/XPlatformNativeWindow_posix.c`：补 `#include "XAlignment.h"`（坑⑨根修）。
2. 垫片方案的 C23 数值解析差异（`0b` 前缀）：demo 无影响；若后续板端升级 glibc ≥2.38 可删除垫片。
3. X11/OpenGL：sysroot 内未含 OpenGL，`find_package(OpenGL)` 不命中走软件路径；
   如需 GL 加速，需向 sysroot 补 Mesa arm64 dev 库。
4. 若板子系统升级（glibc 变化），需重做 §3 sysroot 并重验 §6 验收红线。

#### 8. 快速排障速查

| 症状 | 指向 |
| --- | --- |
| `unrecognized command-line option '-mfpu=neon'` | 坑①（工具链是 aarch64，NEON 选项未关/未修） |
| `undefined reference to 'XAtomic_*' / 'XDateTime_*'` | 坑②（缺 Drive/ 源码） |
| `version 'GLIBC_2.xx' not found`（板端运行时） | 坑③④（产物链接到了宿主 glibc，重查工具链 -I/-B） |
| `undefined reference to '_dl_sym@GLIBC_PRIVATE'` 等私有符号 | 坑⑤⑥（-L 顺序 / sysroot 断链） |
| `undefined reference to '__isoc23_*'` | 坑⑦（垫片缺失或未挂链接行） |
| `fatal error: dbus/dbus.h` | 坑⑧（pkg-config 未指向板子 .pc） |
| 板端启动即退、无窗口 | 检查 DISPLAY=:0、bin/Library 布局、码表是否在 cwd |

---

<a id="chapter-2"></a>

## RK3506（arm）

> 原文件：`docs/cross-compile-rk3506.md`（已并入本卷）


> 2026-10-29 打通部署与自启闭环（交叉编译链路 2026-10-25 首次跑通）。
> 目标：Windows/Git Bash 一键交叉编译 XinYueC 的 armv7 产物，经 adb 部署到
> RK3506 Buildroot 板并配置开机自启，替代出厂 LVGL 演示 `rk_demo`。
> 一键脚本：`Tools/posix/cross-compile-rk3506.sh`；本文记录完整机制、
> 踩坑与手工命令序列。

#### 0. 目标设备画像

| 项 | 值 |
| --- | --- |
| 主机名 / SoC | rk3506-buildroot / RK3506（3×Cortex-A7，armv7l，104MB 内存） |
| 系统 | Buildroot linux-6.1-stan-rkr4.2（kernel 6.1.99），glibc **2.38** |
| init | BusyBox init（**无 systemd**）：`inittab → rcS.early → rcS` |
| 根分区 | `/dev/ubiblock0_0` 挂 `/` 为 **squashfs 只读**（38.5M 全满，不可写不可删） |
| 可写分区 | `/oem`（ubifs，38M）、`/userdata`（ubifs，111M）；`/data -> userdata` 软链 |
| 显示 | 无 `/dev/fb0`，DRM `/dev/dri/card0`（KMS dumb 直写，800x480 RGB565 pitch=1600） |
| 触摸 | `/dev/input/event0` Goodix 电容屏（MT 协议 B，8 槽） |
| adb 序列号 | `94b6bbcaebf928a9`（USB；adb 在 `D:\Program Files\Android\SDK\platform-tools\`，不在 PATH） |
| 出厂自启 GUI | `/etc/init.d/pre_init/S99lv_demo` 启动 `/usr/bin/rk_demo`（LVGL 演示） |
| 用户定制钩子 | `S99appinit → sh /oem/RkLunch.sh`（rcS 收尾阶段，唯一可写开机钩子） |
| 时钟 | 无 RTC 电池，重启后时间回 2021-01-01（顶栏时钟显示异常非程序问题） |

#### 1. 总路线

```
Windows 仓库 (D:\code\CMake\XinYueC)
  └─ git archive HEAD → WSL Ubuntu-22.04 (/root/xinyuec-src)
       └─ arm-linux-gnueabihf-gcc (gcc-11) + 仓库自带工具链文件
            （Drive/Posix/arm_none_linux_gnueabihf.toolchain.cmake，Cortex-A7/NEON）
            └─ 产物 /root/out-rk/XGuiWindowDemo_Test（GLIBC 上限实测 2.34）
                 ├─ strip → adb push → 板子 /userdata/gui/XGuiWindowDemo
                 └─ 首次部署: 生成 /oem/RkLunch.sh 自启脚本（kill rk_demo + 拉起 demo）
```

关键结论先行：

- **WSL 的 armhf 交叉 glibc（2.35）低于板子 2.38**，与 RK3568 那套"必须做板子
  sysroot"的麻烦（见 docs/cross-compile-rk3568.md §4 坑③~⑧）在本板**全部不存在**，
  apt 装 `gcc-arm-linux-gnueabihf` 直接可用；
- **根分区 squashfs 只读** ⇒ "删掉自启 GUI"物理不可行，只能走 `/oem/RkLunch.sh`
  在启动收尾时 `killall rk_demo` 再拉起自己的程序（启动过程出厂界面会闪现数秒，
  不重刷镜像无法避免）；
- 产物部署在 `/userdata`（可写、111M），**必须保持 `gui/` 与 `Library/` 兄弟目录**
  （demo 按可执行文件同级的 `../Library/XFont/XFontOutlineCommon` 探测字体）。

#### 2. 环境准备（一次性）

```bash
### WSL2 发行版名固定为 Ubuntu-22.04（脚本默认值，可用环境变量 WSL_DISTRO 覆盖）
wsl -d Ubuntu-22.04 -u root -- bash -c \
  'apt-get install -y gcc-arm-linux-gnueabihf cmake ninja-build'
### 验证
wsl -d Ubuntu-22.04 -u root -- arm-linux-gnueabihf-gcc --version | head -1   # gcc-11

### Windows 侧 adb：D:\Program Files\Android\SDK\platform-tools\adb.exe
### （脚本默认此路径，可用环境变量 RK3506_ADB 覆盖；序列号 RK3506_SERIAL 覆盖）
```

#### 3. 交叉编译（手工流程备查，日常用一键脚本 §6）

```bash
### —— 同步源码：必须 git archive，禁 Git Bash tar 直读 DrvFs（静默丢文件，坑见 §7）——
cd /d/code/CMake/XinYueC
git archive --format=tar HEAD | wsl -d Ubuntu-22.04 -u root -- bash -c \
  'rm -rf /root/xinyuec-src && mkdir -p /root/xinyuec-src && tar xf - -C /root/xinyuec-src'
### 校验：解出文件数 == git 跟踪数（注意假阳性，见 §7 坑③）
git ls-files | wc -l
wsl -d Ubuntu-22.04 -u root -- bash -c 'find /root/xinyuec-src -type f | wc -l'
### gitignore 的本地配置单独补（缺了 cmake 配置期即挂）
wsl -d Ubuntu-22.04 -u root -- bash -c \
  'cp /mnt/d/code/CMake/XinYueC/CMake_Config.cmake /root/xinyuec-src/'

### —— 编译（开关与 2026-10-25 首次跑通完全一致）——
wsl -d Ubuntu-22.04 -u root -- bash -c '
cd /root/xinyuec-src && rm -rf build-rk out-rk && cmake -B build-rk -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=Drive/Posix/arm_none_linux_gnueabihf.toolchain.cmake \
  -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=/root/out-rk \
  -DXPLATFORM_FBDEV_ON=ON -DXPLATFORM_DRM_ON=ON -DXPLATFORM_FBINPUT_ON=ON \
  -DXGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16=ON \
  -DCMAKE_BUILD_TYPE=Release \
  && cmake --build build-rk --target XGuiWindowDemo_Test'

### —— GLIBC 红线验收：必须 ≤ 2.38（板子 glibc；gcc-11 交叉链构造上限 2.35）——
wsl -d Ubuntu-22.04 -u root -- bash -c \
  'arm-linux-gnueabihf-readelf --dyn-syms -W /root/out-rk/XGuiWindowDemo_Test \
   | grep -oE "GLIBC_[0-9.]+" | sort -uV | tail -1'    # 实测 2.34

### —— strip（板上无调试需求；未 strip 7.0M，strip 后 5.4M）——
wsl -d Ubuntu-22.04 -u root -- bash -c \
  'cp /root/out-rk/XGuiWindowDemo_Test /root/out-rk/xyd \
   && arm-linux-gnueabihf-strip /root/out-rk/xyd'
```

工具链文件 `Drive/Posix/arm_none_linux_gnueabihf.toolchain.cmake` 说明：

- 默认 `-mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard`，对位 RK3506；
- 编译器定位顺序：`-DXARM_LINUX_GNUEABIHF_ROOT` 显式根 → PATH（WSL apt 装的
  `arm-linux-gnueabihf-gcc` 即被此项命中）→ 常见解压位置；
- `CMAKE_FIND_ROOT_PATH_MODE_* = ONLY` 把库/头文件圈在工具链目标根内；
- **交叉产物严禁写仓库 `bin/`**（CMakeLists 配置期守卫直接报错），必须用
  `-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=` 指到私有目录（本流程指 `/root/out-rk`）。

#### 4. 板上部署布局

```
/userdata/                      # ubifs 可写 111M（= /data）
├── gui/
│   └── XGuiWindowDemo          # armhf 产物（strip 后 ~5.4M）
├── Library/
│   └── XFont/
│       └── XFontOutlineCommon.otf   # demo 字体（已预置）
└── cfg/                        # demo 配置持久化目录（页面状态等）
```

- **`gui/` 与 `Library/` 必须是兄弟目录**：demo 按 `<exeDir>/../Library/XFont/...`
  绝对路径探测字体；字体缺失时启动仍会成功但 UI 无字。
- 部署动作（先杀旧实例再覆盖，避免 text file busy）：

```bash
ADB="/d/Program Files/Android/SDK/platform-tools/adb.exe"
MSYS_NO_PATHCONV=1 "$ADB" -s 94b6bbcaebf928a9 shell 'killall XGuiWindowDemo 2>/dev/null; sleep 1'
wsl -d Ubuntu-22.04 -u root -- bash -c 'cp /root/out-rk/xyd /mnt/d/code/CMake/XinYueC/build-rk3506/xyd_new'
cd /d/code/CMake/XinYueC/build-rk3506
"$ADB" -s 94b6bbcaebf928a9 push xyd_new /data/gui/XGuiWindowDemo.new   # 注意 §7 坑②
MSYS_NO_PATHCONV=1 "$ADB" -s 94b6bbcaebf928a9 shell \
  'mv /data/gui/XGuiWindowDemo.new /data/gui/XGuiWindowDemo && chmod +x /data/gui/XGuiWindowDemo'
### md5 双侧比对（本地 md5sum xyd_new vs 设备 md5sum /data/gui/XGuiWindowDemo）
```

#### 5. 开机自启机制（squashfs 约束下的唯一解）

启动时序与改造点：

```
inittab
├─ ::sysinit:/etc/init.d/rcS.early          # 遍历 pre_init/S??*（squashfs，改不了）
│    └─ pre_init/S99lv_demo → rk_demo &     # 出厂 LVGL 演示，开机即上屏（闪现数秒）
└─ ::sysinit:/etc/init.d/rcS                # 遍历 init.d/S00..S99
     └─ S99appinit → sh /oem/RkLunch.sh     # ★ 唯一可写开机钩子，本方案在此接管
```

`/oem/RkLunch.sh` 全文（原厂内容只有一行 echo，已备份为 `/oem/RkLunch.sh.bak`）：

```sh
###!/bin/sh
echo "The user's boot script is executed here"

### ---- XGuiDemo 开机自启（2026-10-29） ----
### 出厂演示 GUI rk_demo 由 pre_init/S99lv_demo 在 rcS.early 阶段拉起，
### 根分区为 squashfs 只读镜像无法删除脚本，这里在启动收尾阶段结束它，
### 并拉起 XGuiWindowDemo（可写 userdata 分区）。
killall rk_demo 2>/dev/null
killall rk_demo_test 2>/dev/null

if [ -x /userdata/gui/XGuiWindowDemo ]; then
    (cd /userdata/gui && ./XGuiWindowDemo > /tmp/xguidemo.log 2>&1 &)
fi
```

要点：

- `killall rk_demo`：rk_demo 在 inittab 里**没有 respawn**，杀掉即不会复生；
  `rk_demo_test` 一并杀（S99lv_demo 有 SD 卡分支会起它）；
- `cd /userdata/gui` 后再启动：码表按进程 cwd 相对路径加载、字体按 exe 兄弟
  目录探测，统一锚在 gui/ 下；
- 日志固定 `/tmp/xguidemo.log`（tmpfs，重启即清，适合排障不留垃圾）；
- 手工改 RkLunch.sh 必须 **LF 行尾**（CRLF 会让 busybox sh 解析出错），push 后
  用 `grep -q $'\r'` 验一道；`S99appinit` 用 `sh` 调它，无需可执行位。

#### 6. 一键脚本（日常入口）

```bash
Tools/posix/cross-compile-rk3506.sh                    # 同步源码→WSL→编译→GLIBC 验收
Tools/posix/cross-compile-rk3506.sh --deploy           # 编译后自动部署+杀旧起新+自启检查
Tools/posix/cross-compile-rk3506.sh --deploy --reboot  # 部署后整机重启，冷启动验证自启
Tools/posix/cross-compile-rk3506.sh --deploy --shot    # 部署后抓屏转 PNG（fb_last.png）
Tools/posix/cross-compile-rk3506.sh --target XObjectTest --deploy
Tools/posix/cross-compile-rk3506.sh --worktree --deploy  # 叠加工作区未提交改动
```

脚本固化本文结论：git archive 同步（含 CMake_Config.cmake 补拷与文件数校验）→
Ninja 交叉编译 → GLIBC ≤ 2.38 红线 → strip → adb 部署（MD5 双侧比对）→
RkLunch.sh 幂等安装（带标记检测，首次安装自动备份原文件）→ 拉起并验活；
adb 调用全线 `MSYS_NO_PATHCONV=1`（坑②）。

#### 7. 踩坑实录（问题 → 根因 → 解法）

##### 坑①：根分区 squashfs 只读，自启脚本删不掉
- 现象：`rm /etc/init.d/pre_init/S99lv_demo` 报 `Read-only file system`，
  `mount -o remount,rw /` 无效（squashfs 无 rw 语义）。
- 根因：出厂镜像以 squashfs 挂 `/`，任何对根分区的修改（含删除）都不可能。
- 解法：用户态唯一开机钩子 `/oem/RkLunch.sh`（S99appinit 调）里 `killall rk_demo`。
  inittab 未给 rk_demo 配 respawn，杀掉不复生。代价：开机时出厂界面闪现数秒。

##### 坑②：Git Bash 调 adb push/pull，远端路径被 MSYS 改写（本案踩两次）
- 现象：`adb push xyd_new /data/gui/XGuiWindowDemo.new` 报
  `failed to copy ... to 'C:/Program Files/Git/data/gui/...'`；
  `adb pull /tmp/fb.raw` 报 `failed to stat remote object 'C:/Users/.../Temp/fb.raw'`。
- 根因：MSYS 对「看起来像 POSIX 绝对路径的独立 argv token」做路径改写；
  adb 的 push/pull 恰好把远端路径放在独立 token 里。引号救不了（不是引号问题）。
- 解法：每条带远端 POSIX 路径的 adb 命令前缀 `MSYS_NO_PATHCONV=1`。
  `adb shell '整串命令'` 因 token 以 `shell 子命令` 开头不被改写，可不加。

##### 坑③：同步校验的文件数对不上是假阳性，别被吓住
- 现象：`git archive | tar tf - | wc -l`(4153+目录条目) ≠ `git ls-files | wc -l`(3658)。
- 根因有三，全是"清单比对"侧的显示问题，不是真丢文件：
  1. tar 清单含目录条目（`Drive/` 等 ~495 行），`grep -v '/$'` 在行尾混入 `\r` 时
     过滤失效（MSYS 管道文本转换）；
  2. `git ls-files` 默认 `core.quotepath=on`，中文文件名显示为八进制转义
     （`"Src/.../\350\256\276..."`），与 tar 清单里的原生 UTF-8 名字比对必然 mismatch；
  3. MSYS 的 `tr -d '\r'`、`sort` 等文本工具链经管道时行为受文本模式影响。
- 解法（脚本采用）：**以 WSL 侧落地事实为准**——`find $WSL_SRC -type f | wc -l`
  必须等于 `git ls-files | wc -l`（本板实测 3658 == 3659-1 个补拷的
  CMake_Config.cmake），不做 tar 清单级比对。

##### 坑④：RkLunch.sh 行尾必须是 LF
- 现象：Windows 侧生成脚本若走 CRLF，busybox sh 逐行解析尾随 `\r`，
  轻则变量值带 `\r`，重则 `if/fi` 配对失败。
- 解法：用 bash heredoc/`printf` 生成（天然 LF），push 后
  `grep -q $'\r' /oem/RkLunch.sh && echo HAS_CR` 验一道。

##### 坑⑤：drm_dump 把裸帧打到 stdout
- 现象：直接 `adb shell drm_dump` 输出 750KB 乱码刷屏（800x480x2B=768000B）。
- 解法：设备侧重定向 `/userdata/gui/drm_dump > /tmp/fb.raw 2>/dev/null`，adb pull
  回来后转 PNG（`python raw2png.py <raw> 800 480 16 <png>`，转换器在
  gitignore 的 build-rk3506/raw2png.py，一键脚本 --shot 已内联同逻辑）。

##### 坑⑥（沿承 RK3568 文档）：源码同步必须 git archive
- Git Bash tar 直读 DrvFs 按 inode 归并成员，个别文件（如 mbedtls build_info.h）
  静默丢失且退出码 0；git archive 从对象库出流，无此问题。
  同理：CMake_Config.cmake 是 gitignore 本地文件，archive 不含，需单独补拷。

##### 坑⑦：wsl.exe 的 argv 路径改写与 stdin 吸收（沿承，脚本已规避）
- 独立 argv 传 `/root/...` 会被 MSYS 改写成 `D:/Program Files/Git/root/...`：
  WSL 侧路径一律写死在带引号 heredoc / `bash -c '...'` 字符串内；
- `wsl ... bash -s <<EOF` 时 ssh 等会吸 stdin：跨 wsl 传参用 `bash -s "$ARG"`
  位置参数，不用 stdin 传数据。

#### 8. 验收红线与运行判据

| 红线 | 判据 |
| --- | --- |
| GLIBC 版本 | readelf 取符号版本最大值 ≤ **2.38**（gcc-11 交叉链构造上限 2.35，实测 2.34） |
| 同步完整性 | WSL 侧 `find -type f | wc -l` == `git ls-files | wc -l` |
| 部署完整性 | 本地/板上 md5 一致 |
| 自启安装 | `/oem/RkLunch.sh` 含标记行且无 `\r`；重启后 `ps` 无 rk_demo、有 XGuiWindowDemo |

启动日志正常判据（`/tmp/xguidemo.log`）：

```
[0.118] phase: app created
XGuiWindowDemo: DRM 显示驱动已注册（KMS dumb 直写）       # 必须是 DRM 而非 fbdev
[fbinput] 触摸输入已接入：/dev/input/event0（Goodix ... MT 协议 B）
XGuiWindowDemo: switch page=0 (按钮演示)
[1.689] phase: postShow done
XGuiWindowDemo: 屏幕尺寸=800x480
[0.439] phase: first full paint done
```

已知无害告警：`fbdev 显示驱动不可用`（本来就没 /dev/fb0）、
`cacheSync reported NOT-synced`（缓存一致内存上无影响，日志自带说明）、
顶栏时钟显示 2021-01-01（板子无 RTC 电池，重启回出厂时间）。

#### 9. 快速排障速查

| 症状 | 指向 |
| --- | --- |
| `Read-only file system`（改 /etc 下任何文件） | 坑①，squashfs 只读，走 /oem/RkLunch.sh |
| adb push/pull 目标变 `C:/Program Files/Git/...` | 坑②，`MSYS_NO_PATHCONV=1` |
| 同步文件数对不上 | 坑③，以 WSL 侧 find 为准，比对侧全是显示假阳性 |
| 板上程序起不来 / 无字 | §4 布局（gui/ 与 Library/ 必须兄弟）+ `cat /tmp/xguidemo.log` |
| 开机仍是出厂演示界面 | RkLunch.sh 被 `--` 开头内容破坏 / 无执行到（查 S99appinit）、或 killall 名字不对 |
| `GLIBC_2.xx not found`（板上运行时） | 工具链被宿主库污染，重验 §3 红线（本板 gcc-11 链路尚未复现过） |
| cmake 配置期找不到 CMake_Config.cmake | 坑⑥，补拷 gitignore 的本地配置 |
| 黑屏但进程在 | 抓屏确认：`drm_dump > /tmp/fb.raw` → pull → raw2png；仍黑查 DRM conn 状态 |

---

<a id="chapter-3"></a>

## 昆仑通态屏（armel）

> 原文件：`docs/cross-compile-mcgs-armel.md`（已并入本卷）


> 2026-10-26 定稿。目标：在开发机上交叉编译 XinYueC 的 armel（32 位 ARM
> soft-float）产物并部署到昆仑通态 MCGS 屏（全志 A33），用于断线重连等
> 网络层修复的实机验证。本文记录完整命令序列与全部已知陷阱；构建配方中
> 的 -latomic 与 fbdev 排除逻辑已固化进 CMakeLists / 依赖探测，但环境
> 变量一步（env.sh）仍须每次手动 source。

#### 0. 目标设备画像

| 项 | 值 |
| --- | --- |
| 主机名 / SoC | 昆仑通态 MCGS 屏 / 全志 A33（4×Cortex-A7） |
| 内核 | 5.2.9（MCGS 定制；**无 io_uring 能力门以下版本 → 网络引擎默认 epoll**） |
| 系统 | 嵌入式 Linux，glibc **2.26**（交叉 glibc 须 ≤2.26 ABI 兼容） |
| 内存 | 56MB（常驻紧张，可用 ~7-15MB；诊断工具自身可能引爆 OOM，avail<4.5MB 高危） |
| 显示 | fbdev 直写 800×480（RGB565），软件自绘 CSD 标题栏 |
| 触摸 | fbinput（`XPLATFORM_FBINPUT_DEVICE=/dev/input/event0`，pointercal 逆变换） |
| 网络 | ssh root@192.168.1.252（开发机 `~/.ssh/config` 别名 **mcgs**，ed25519 免密） |
| 屏上路径 | 二进制 `/root/xguidemo/XGuiWindowDemo_Test`；启动脚本 `/root/xguidemo_run.sh`；日志 `/root/xguidemo/demo.log` |
| 屏上工具 | xinj2 / rawxy（触摸注入，pointercal 逆矩阵已内置）、fbsnap（可见缓冲抓帧，**禁裸 dd**） |
| 凭据 | root / mcgs（仅留档备免密恢复） |

**网络引擎注意**：内核 5.2.9 < 5.10 版本门，`XNetIoRingPosix` 自动落
**epoll 引擎**（引擎选择用户裁定：≥5.10 才用 io_uring）。该内核的
io_uring CONNECT 操作码实测恒 -EINVAL，代码里的能力门白名单（网络级
拒连 ≠ 内核拒操作码）即为此设计；`XNET_FORCE_IOURING=1` 仅调试用。

#### 1. 工具链（~/xtool-armel）

Rootless 解包的 Debian 交叉链：gcc 12.3.0，**gnueabi（无硬浮点）**，
libc=stretch glibc 2.24 + 内核头 4.9——设备 glibc 2.26，ABI 兼容
（deepin 宿主 glibc 2.38 的默认 64bit-time_t 与设备 ABI 不容，**不可用
宿主工具链直编**）。

```bash
. ~/xtool-armel/env.sh   # PATH 前插工具链 bin；LD_LIBRARY_PATH 指向
                         # usr/lib/x86_64-linux-gnu（汇编器 as 运行时要
                         # dlopen libbfd-2.41-armel.so，缺它直接挂）
```

⚠ **每一次编译/链接命令前都必须 source 过 env.sh**（同一 shell 内保
持即可；新开 shell 要重 source）。漏掉的报错形态：
`arm-linux-gnueabi-as: error while loading shared libraries:
libbfd-2.41-armel.so`。

#### 2. 编译命令序列（定稿配方）

```bash
cd /home/xinyue/Code/XinYueC
. ~/xtool-armel/env.sh
cmake -B /home/xinyue/armel-build \
    -DCMAKE_TOOLCHAIN_FILE=$HOME/xtool-armel/armel.cmake \
    -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=/home/xinyue/Code/XinYueC/out/armel-out \
    -DCMAKE_BUILD_TYPE=Release \
    -DXPLATFORM_FBDEV_ON=1 \
    -DXPLATFORM_FBINPUT_ON=1 \
    -DXGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16=1 \
    -DXGUI_BACKINGSTORE_RENDER_MODE=DIRECT
cmake --build /home/xinyue/armel-build --target XGuiWindowDemo_Test -j"$(nproc)"
```

要点：

- **构建树放 /home**（如 `/home/xinyue/armel-build`）。开发机 /tmp 是
  tmpfs 且长期 90%+ 满，configure 产物与归档会写爆；设备侧 /tmp 同为
  tmpfs（实测 27.4M）**铁禁部署**。
- 首次/新增源文件后必须重跑 cmake（源列表 `file(GLOB_RECURSE)`，配置
  期固化；或 `touch CMakeLists.txt` 触发）。
- 全量交叉编译 ~960 个翻译单元，-j$(nproc) 约 3-6 分钟。

##### 2.1 五个 -D 开关的语义

| 开关 | 值 | 作用 |
| --- | --- | --- |
| `XPLATFORM_FBDEV_ON` | 1 | fbdev 直写显示驱动。**同时是 dbus/fontconfig 依赖探测的排除闸**：不带它，pkg-config 误抓宿主 x86_64 的 libdbus 传给 ARM 链接器 → `libdbus-1.so: file format not recognized` 链接炸 |
| `XPLATFORM_FBINPUT_ON` | 1 | fbdev 触摸输入（读 event0 + pointercal 校准） |
| `XGUI_BACKINGSTORE_IMAGE_FORMAT_RGB16` | 1 | RGB565 屏的缓冲格式 |
| `XGUI_BACKINGSTORE_RENDER_MODE` | DIRECT | 脏区绘制 + 硬件翻页（pan+VBL 防撕裂）+ 差带同步。fbdev 下不设即默认 DIRECT，无需显式指定；**BUFFER_COUNT 保持默认 1（单缓冲映射硬件翻页），设 2 在 sun4i 全屏黑块（1026 二分实证）**。⚠ 见 §2.1.1 枚举开关铁律 |
| `XGUI_BACKINGSTORE_BUFFER_COUNT` | **不设（默认 1）** | 单缓冲映射硬件翻页（2026-10-26 屏上二分定案：设 2 在 sun4i 触发「静默吞翻页」全屏黑块回归；用户裁定口径=单缓冲） |

##### 2.1.1 枚举开关铁律（RENDER_MODE 必须用枚举名，2026-10-26 根修）

`XGUI_BACKINGSTORE_RENDER_MODE` 是**三值枚举**（`PARTIAL=0` / `DIRECT=1` /
`FULL=2`，见 `Src/XGui/XGuiConfig.h`），**不是布尔量**。CMake 的裁剪开关
转发循环原本只认 `ON/TRUE/OFF/FALSE`，`DIRECT` 两侧都不匹配 ⇒ 原样透传为
编译定义 `XGUI_BACKINGSTORE_RENDER_MODE=DIRECT`。

**这个宏在 `#if` 比较里展开成未定义标识符，预处理器按 0 处理 ⇒ 与
`PARTIAL(0)` 相等 ⇒ 嵌入构建实际编出的是 PARTIAL（tile 攒批）而非
DIRECT！** 真机症状：后备缓冲按 `min(w,160)×min(h,80)` 分配，present 把
160×80 的图往 1024×600 面板直写 ⇒ 逐行错位 ⇒ 面板上出现**阶梯状黑块 /
黑条纹**（黑带 `|x−2y|≤320`，非黑区域与正确帧逐位一致），且**首帧正常、
随后黑块覆盖已渲染界面**。

已修（`CMakeLists.txt` 顶部）：渲染模式单独做枚举名 → 数值映射
（`PARTIAL`→0 / `DIRECT`→1 / `FULL`→2），并对未识别的标识符 **FATAL_ERROR
拒收**——宁可构建失败，也不要静默编出与意图相反的模式。

**自检纪律**：构建后核对编译命令行的实际定义（唯一一条且为数值）：

```bash
grep -o "XGUI_BACKINGSTORE_RENDER_MODE=[^ ]*" \
    /home/xinyue/armel-build/CMakeFiles/XinYueCS.dir/flags.make | sort -u
### 期望输出恰好一行：XGUI_BACKINGSTORE_RENDER_MODE=1
```

出现两行（如 `=1` 与 `=DIRECT` 并存）或值为 `=DIRECT` 即为未修复/回归。

##### 2.2 -latomic（已固化 CMakeLists，此处记录因果）

32 位 ARM soft-float 的 64 位原子操作（`XAtomic_GCC.c` 的
`__atomic_store_8` 等）不在指令集内，须链 `libatomic`。两个坑：

1. **落点**：`link_libraries(atomic)` 会把 `-latomic` 放在
   `libXinYueCS.a` **之前**——静态库从左到右解析，放前面解析不到后置
   归档的符号，照样 undefined。正确做法是
   `target_link_libraries(${EXPORT_NAME}S PUBLIC atomic)`
   （消费端链接行自动置于库后）。**此修复已入库 CMakeLists**（仅
   `CMAKE_CROSSCOMPILING AND processor==arm` 时生效，桌面/安卓不受影响）。
2. 与坑 1 无关的同类报错（`__atomic_store_8` undefined）若出现，先查
   链接行里 -latomic 的位置再怀疑别的。

#### 3. 部署流程

```bash
### 0) 屏上资源预检（根分区 ubi0 须有余量；上一次部署前 64% 用 / 36MB 可用）
ssh mcgs "df /root | tail -1"

### 1) 裁剪（6.8MB 级别，勿跳过——未裁剪 8MB+ 加剧分区与内存压力）
arm-linux-gnueabi-strip out/armel-out/XGuiWindowDemo_Test -o /tmp/xfdlg/XGuiWindowDemo_Test.stripped
md5sum /tmp/xfdlg/XGuiWindowDemo_Test.stripped        # 记录本地 md5

### 2) 管道推送 + 双端 md5 核对（先落 .new，核对后再原子换名）
ssh mcgs "cat > /root/xguidemo/XGuiWindowDemo_Test.new && md5sum /root/xguidemo/XGuiWindowDemo_Test.new" \
    < /tmp/xfdlg/XGuiWindowDemo_Test.stripped
ssh mcgs "mv /root/xguidemo/XGuiWindowDemo_Test.new /root/xguidemo/XGuiWindowDemo_Test && \
          chmod 700 /root/xguidemo/XGuiWindowDemo_Test && md5sum /root/xguidemo/XGuiWindowDemo_Test"

### 3) 启动（包装脚本自动处理与 MCGS 自启应用 demo_app 的帧缓冲交接）
ssh mcgs "nohup /root/xguidemo_run.sh >/dev/null 2>&1 & sleep 4; pidof XGuiWindowDemo_Test"

### 4) 稳态核验（进程存活 + md5 + 日志）
ssh mcgs "pidof XGuiWindowDemo_Test; md5sum /root/xguidemo/XGuiWindowDemo_Test; tail -3 /root/xguidemo/demo.log"
```

##### 3.1 启动包装脚本语义（`/root/xguidemo_run.sh`）

- 运行期间对 MCGS 自启应用 **demo_app**（帧缓冲唯一所有者）做临时
  SIGSTOP，demo 退出（含崩溃）时 trap 自动 SIGCONT 恢复——**绝不
  kill、不改自启配置**。
- 前置检查：demo_app 不在运行 → 拒绝启动（帧缓冲无人释放）；已在运行
  → 打印 already running 幂等退出。
- 运行环境：`cd /root/xguidemo` + `LD_LIBRARY_PATH=/root/xguidemo/lib`
  + `XPLATFORM_FBINPUT_DEVICE=/dev/input/event0`，日志追加
  `demo.log`。

##### 3.2 部署纪律（历史教训，逐条有事故档案）

- **根分区先 df**（ubi0 容量小）；推送目标一律 `/root`，**设备 /tmp
  是 27.4M tmpfs，铁禁部署**（写爆即 OOM 自杀）。
- **先 strip 后推送**；管道 cat + 双端 md5，不裸 scp 盲传。
- 设备**无 pgrep**：用 `ps | grep | awk '{print $1}'` + kill PID。
- 抓屏用屏上 **fbsnap**（可见缓冲），**禁裸 dd /dev/fb0**（只读得到
  不可见缓冲/陈旧面板）。
- 设备侧诊断输出走 **stderr**（stdout 块缓冲——「日志无记录」常是缓
  冲假象而非没收到）。
- 设备 /tmp 写入的抓帧/临时文件用完即删（tmpfs 计入内存，累计会引爆
  56MB 板 OOM）。
- 触摸注入用屏上现成 **xinj2 / rawxy**（内置 pointercal 逆矩阵；
  自研注入器缺释放沿曾污染整条渲染证据链）。
- 换部署前记录旧 md5 作回滚点。**部署后必须核验进程实际运行的二进制**
  （`md5sum /proc/PID/exe`），不能只看文件 md5 + 进程存在——启动包装脚本
  撞「已在运行」会幂等退出，旧实例继续跑旧 inode（/proc/exe 指向 deleted）。
- 现役版本：`c1968bdc5d41f4f2173e156f70d2fc8b`（2026-10-26 渲染模式根修后
  的纯净构建，md5 由隔离树 `git archive HEAD` + 仅 CMake 根修产出，不含
  并发开发中的半成品）。回滚点：`2f032d99e1f822560324547cf4f78d68`
  （含网络四文件增量的版本）。

#### 4. 断线重连验证要点（本指南的触发战役）

屏上网络引擎为 epoll（见 §0）。2026-10-25/26 修复的 CONNECT 能力门
误判（网络级 ECONNREFUSED 被误锁成内核拒操作码 → 永久楔死在
Connecting）在屏上代码路径与桌面 epoll 一致。实机验证序列：

1. 触屏进 Modbus 主站页，连接 `192.168.1.117:502`（真实远程 IO，
   与屏同网段）。
2. 断开 117 网络供电/网线 ≥30 秒——**必须覆盖多次 connect 被拒**
   （旧 bug 正是首拒即楔死；短于一个重连周期测不出）。
3. 恢复网络，预期数十秒内自动恢复「已连接」+ 数据刷新，全程无手动操作。
4. 不符预期时抓 `/root/xguidemo/demo.log`（stderr 通道）与
   `XDEVNET_IO_DEBUG` 编译开关联查。

修复内容详见仓库根 `安卓Modbus主站断线重连失效排查录_20261025.md`
（含桌面双引擎 11 组矩阵回归记录）。

#### 5. 快速排错索引

| 症状 | 根因 | 处置 |
| --- | --- | --- |
| `as: error while loading shared libraries: libbfd-2.41-armel.so` | 编译命令未 source env.sh | `. ~/xtool-armel/env.sh` 后重跑 |
| `libdbus-1.so: file format not recognized`（链接期） | 缺 `-DXPLATFORM_FBDEV_ON=1`，dbus 探测误抓宿主库 | 带 §2 全套 -D 重配 |
| `__atomic_store_8` undefined | -latomic 缺失或落在静态库前 | CMakeLists 已固化 PUBLIC 挂法；确认构建树重配过 |
| 部署后启动即退，日志无输出 | demo_app 不在运行（包装脚本拒启） | 先启 MCGS 自启应用或接受暂不启动 |
| 触摸无响应/坐标错位 | fbinput 设备/pointercal | 查 `XPLATFORM_FBINPUT_DEVICE` 与 /etc/pointercal |
| 界面闪烁或内容缺失 | 曾误判 DIRECT 缺陷（实为注入器缺释放沿） | 维持 DIRECT+2+差带同步定版，勿改 RENDER_MODE |
| **面板出现阶梯状黑块/黑条纹（首帧正常、随后覆盖已渲染界面）** | **RENDER_MODE 枚举开关被 CMake 透传成未定义标识符 ⇒ 实际编出 PARTIAL**（见 §2.1.1） | 核对编译定义唯一且为 `=1`；重配 cmake 后重建 |
| 编译期报 `XGUI_BACKINGSTORE_RENDER_MODE 取值非法` | 新增的枚举值校验生效（有意拒收） | 只接受 `PARTIAL`/`DIRECT`/`FULL` 或数值 0/1/2 |

#### 6. 与 RK3568 指南（docs/cross-compile-rk3568.md）的差异速查

| 项 | 昆仑通态 mcgs（本文） | RK3568（hd-rk3568） |
| --- | --- | --- |
| 架构 | armel（gnueabi soft-float，**须 -latomic**） | aarch64 |
| 交叉链 | ~/xtool-armel（gcc 12.3，glibc 2.24） | WSL aarch64-linux-gnu-gcc 15 + 板 sysroot |
| 显示 | fbdev 直写（无窗口系统） | X11 + Xfce |
| 网络引擎 | epoll（内核 5.2.9 版本门） | 按内核版本门 |
| glibc 兼容 | 交叉 2.24 ≤ 设备 2.26 | 须绕 2.42→2.31 差距（sysroot） |

---
