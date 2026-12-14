# Windows / Android 四项 patch 真机执行手册（2026-12-12 批次）

> **状态声明（先读；2026-12-14 更新）**
>
> 1. 四份 patch **已全部应用**到 `Src/`、`Drive/`、`Test/`、`CMakeLists.txt`
>    （01/02/03 用 `git apply` 干净落盘；04 因本地已做 `XMemory` 迁移曾冲突，
>    已按「HEAD 副本应用 + 重新生成 patch」重基，现 `apply --reverse` 可干净
>    回滚）。工作树**未提交**。
> 2. **Linux 侧已实跑**：桌面全量重编 rc=0、`qt-align` 2178/40151/0/0、
>    `xlink-quality` 117/0、`xlink` 834/0、`xlink-demo` exit 0、
>    `hsf-regression` 1113/0、`XGuiRegression_Test` passed、ASan
>    `xlink-quality` 117/0 + 文本过滤 94/1558/0/0 + `hsf-regression` 1113/0、
>    分配器审计 2505/0。**Windows/MSVC 编译与真机 DST/UIA/GDI 验收仍未执行**。
> 3. **Android 侧已实跑（本机 arm64-v8a）**：NDK r29 配置 + `xguidemo`
>    编译出 `out/android-arm64/libxguidemo.so`（33.7 MB），
>    `build_apk.sh arm64-v8a` 打出 `platforms/android/out/XGuiDemo-debug.apk`
>    （15.4 MB，`native-code: arm64-v8a`）。**无连接设备**，`uiautomator dump`
>    与 TalkBack 真机验收未执行。
> 4. 矩阵行 **L3714**（`XDateTimeEdit::setTimeZone`）、**L7316**（台账索引；
>    当前矩阵实际 `:7326`，`XFontComboBox::setFontFilters`）、**L7407/L7408**
>    （当前矩阵实际 `:7417/:7418`，`accessibleTabName` 两行）在真机通过前
>    **继续保持“映射”分类**，不得提前翻行。
> 5. 应用/回滚只由下面的脚本和手工命令执行；本手册不触发提交。

---

## 1. 前置条件

### 1.1 Windows 侧

| 项 | 要求 | 检查命令 |
|---|---|---|
| 操作系统 | Windows 10/11 x64（Vista+ API；动态 DST 需 `GetDynamicTimeZoneInformation` / `GetTimeZoneInformationForYear`） | `ver` |
| Visual Studio | VS 2022 或 VS 18，安装“使用 C++ 的桌面开发”+ x64 MSVC | `where cl`（vcvars 后） |
| vcvars64.bat | `...\VC\Auxiliary\Build\vcvars64.bat` 存在 | 脚本用 `vswhere` 自动探测，找不到时用 `-VcVarsPath` 指定 |
| CMake / Ninja | VS 自带即可；独立安装也可 | `cmake --version` / `ninja --version` |
| Git for Windows | 必须能从 PowerShell 直接运行 `git.exe`；**不要求 Git Bash** | `git --version` |
| PowerShell | Windows PowerShell 5.1 或 PowerShell 7 | `$PSVersionTable.PSVersion` |
| 构建树 | 缺省 `out\build\x64-Debug`；已有树可复用，脚本会重新 configure 以吸收 patch ② 的 `CMakeLists.txt` 改动 | 脚本自动处理 |

### 1.2 Android 侧

| 项 | 要求 |
|---|---|
| JDK | 11+；`JAVA_HOME` 或 Android Studio 自带 JBR |
| Android SDK | 含 `build-tools\36.0.0`、`platforms\android-37.0`（`pack_apk.ps1` 会取已安装的最高 `android.jar`） |
| Android NDK | r29 或仓库 `platforms/android/README.md` 同代版本；`ANDROID_NDK_ROOT` 或 `-NdkRoot` |
| adb | SDK `platform-tools\adb.exe`；模拟器/真机已连接并解锁 |
| 设备 | API 24+（`AccessibilityNodeInfo.setSelected` API 14+；项目 minSdk 24） |
| TalkBack | 真机验收建议安装 Google TalkBack；模拟器可做 dump 抽查 |

> 环境变量口径：`ANDROID_SDK`、`ANDROID_NDK_ROOT`、`JAVA_HOME` 都可覆盖；
> **不要**把 Android 构建与桌面 MSVC 构建同时跑进同一个 `out\android-*`
> 目录（同一棵树不能并行两个 ninja）。

---

## 2. 一键脚本

### 2.1 Windows：`apply_and_check.ps1`

| 参数 | 缺省 | 作用 |
|---|---|---|
| `-RepoRoot` | 脚本所在目录上两级（即仓库根） | 指定仓库根；也可传相对路径 |
| `-Apply` | 关（只 dry-run） | 应用尚未应用的四份 patch；先全部预检，冲突不落盘，中途失败回滚本次已应用项 |
| `-Build` | 关 | 调 `vcvars64.bat` 导入 MSVC 环境，重新 configure，删除 `.obj` 后全量构建 `XinYueC_Static` 与 `XGuiWindowDemo_Test` |
| `-Test` | 关 | 跑四组定向 qt-align 用例 + patch ② 源码/链接静态检查 |
| `-UiaSmoke` | 关 | 启动 `bin\XGuiWindowDemo_Test.exe --page 4 --tab 1`，用 .NET UIAutomation 读真实 UIA 树，要求至少 1 个 Tab、1 个 TabItem、至少 1 个 `IsSelected=true` |
| `-BuildDir` | `out\build\x64-Debug` | 构建树位置 |
| `-VcVarsPath` | 自动探测 | 指定 `vcvars64.bat` |
| `-Incremental` | 关 | 跳过删除 `.obj`。**验收不要用**：patch ① 改了 `XTimeZone.h`/`XDateTimeEdit.h` 两个公共头，本仓 ninja 无头文件依赖，旧 obj 会与新 obj 结构不一致 |
| `-SkipDemoBuild` | 关 | 不构建 `XGuiWindowDemo_Test`（只跑 headless 用例时可用；UIA 手工验收仍需要它） |

**命令（在仓库根执行）：**

```powershell
# 1) 只预检，不改工作树
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1

# 2) 应用 + 全量构建 + 定向用例
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test

# 3) 追加真实 UIA 树抽查（需要桌面会话，会短暂弹出 demo 窗口）
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test -UiaSmoke

# 4) 已应用/已构建后只复跑用例
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Test
```

**期望输出（dry-run 示例）：**

```text
== Patch preflight ==
[OK] 01 Windows dynamic DST: apply-check OK (not applied)
[OK] 02 win32 per-tab UIA: apply-check OK (not applied)
[OK] 03 GDI fixed-pitch: apply-check OK (not applied)
[OK] 04 Android per-tab a11y: apply-check OK (not applied)
...
RESULT: PASS (automated checks only; 0 warning(s); see RUNBOOK for real-machine acceptance)
Exit code 0
```

**退出码：**

| 码 | 含义 |
|---|---|
| 0 | 自动化检查通过；仍需按 §4~§7 做真机验收 |
| 1 | 硬失败：patch 冲突/应用失败/构建失败/用例失败/UIA 树不达标 |
| 2 | 自动化检查不完整：例如 Windows 字体候选族一个都没有、GDI 用例提前返回（脚本按断言数判定），或 oleaut32 链接观察需要人工复核 |

**脚本不做的事：**

- 不调用 `bash` / `chmod` / `rm -rf` 等 Linux 命令；只用 PowerShell + `cmd.exe`。
- 不自动翻矩阵、不改台账、不 `git commit`。
- 不把 `XTimeZone` 在 Windows 上的条件跳过当成通过；见 §4.1 的覆盖盲区。

### 2.2 Android：`apply_and_check_android.ps1`

| 参数 | 缺省 | 作用 |
|---|---|---|
| `-RepoRoot` | 脚本所在目录上两级 | 仓库根 |
| `-Apply` | 关（dry-run） | 同一套四份 patch 预检/事务式应用 |
| `-Build` | 关 | 用 NDK 工具链配置根工程并编译应用 `.so`，再调 `platforms\android\pack_apk.ps1` 打包 APK（**纯 PowerShell，不走 `build_apk.sh`**） |
| `-Install` | 关 | `adb install -r` + `am start` |
| `-Dump` | 关 | 写 `/data/local/tmp/xapp_args.txt`（缺省 `--page 4 --tab 1`），重启应用，`uiautomator dump` + `adb pull`，检查 `android.widget.TabWidget` 子节点与 `selected="true"`；并抓 `logcat -s XPad` |
| `-Abi` | `x86_64` | `x86_64` / `arm64-v8a` |
| `-AppDir` | `platforms/android` | 应用目录（含 `AndroidManifest.xml` + `app.env`）；HSF 客户端用 `HighSpeedFilter/client/android` |
| `-NdkRoot` | 环境变量/常见路径 | NDK 根 |
| `-SdkRoot` | 环境变量/`pack_apk.ps1` 缺省 | SDK 根；设置后同时供 `pack_apk.ps1` 与 adb 使用 |
| `-Serial` | adb 自选 | 多设备时必须指定，如 `127.0.0.1:5555` |
| `-BuildDir` | `out\<APP_BUILD_PREFIX>-<abi>` | 应用专属构建树；**不同应用必须不同树**（字体目录宏是构建树级常量） |
| `-AppArgs` | `--page 4 --tab 1` | 写进设备参数文件的 demo 参数；HSF 客户端请传空串 |

**命令：**

```powershell
# 1) 只预检 patch
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1

# 2) 应用 + NDK 构建 + 打包
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build

# 3) 应用 + 构建 + 安装 + 无障碍树抽查（x86_64 模拟器）
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build -Install -Dump -Abi x86_64 -Serial 127.0.0.1:5555

# 4) 真机 arm64
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build -Install -Dump -Abi arm64-v8a -NdkRoot D:\android-ndk\android-ndk-r29 -SdkRoot C:\Users\<you>\AppData\Local\Android\Sdk -Serial <device-serial>
```

**期望输出（`-Dump` 段）：**

```text
[INFO] UIA dump: TabWidget=1, TabWidget children=9, selected nodes=1
[INFO] tab texts: [页签1, 页签2, ...]
[OK] Android a11y tree contains TabWidget with tab children and selected state
[OK] logcat XPad contains a11y snapshot diagnostics
```

如果 `TabWidget=0`，脚本按硬失败退出 1：要么 patch ④ 未生效，要么应用没有切到含
`XTabWidget` 的第 4 页。先手工确认页面，再跑 `-Dump`。

---

## 3. 定向测试命令（Windows，不依赖脚本也可手工跑）

以下命令均在仓库根执行；测试宿主产物在 `bin\XinYueC_Static.exe`（根 CMake 的
`CMAKE_RUNTIME_OUTPUT_DIRECTORY` 指向 `bin/`）。派发链来自仓库既有入口：
`main.c:204-205` 把 `--test qt-align` 交给 `xq_align_run()`，
`xq_align_run.c:241-267` 解析 `--filter=`/`--log=`。`--filter` 是**子串匹配**，
`--log=` 会把 stdout/stderr 落到文件（ASan/崩溃时仍保留）。

```bat
bin\XinYueC_Static.exe --test qt-align --filter=XTimeZone
bin\XinYueC_Static.exe --test qt-align --filter=XDateTimeEdit
bin\XinYueC_Static.exe --test qt-align --filter=XFontComboBox
bin\XinYueC_Static.exe --test qt-align --filter=XTabBar.accessibleTabNamePerTabEvents
```

判据：每组末尾必须出现

```text
Qt6.8 对齐测试汇总：用例 N/M 执行，断言 X，失败 0，失败用例 0，泄漏用例 0
```

且进程退出码为 0。Linux 本机参考实测（不是 Windows 结果）：

| 过滤 | 用例数 | 断言数 | 说明 |
|---|---|---|---|
| `XTimeZone` | 10 | 560 | Windows 上 IANA 段条件跳过（日志不打印 `[skip]`，断言数明显减少） |
| `XDateTimeEdit` | 17 | 335 | Windows 上 `LocalTimeBackend` 因无 zoneinfo 提前返回 |
| `XFontComboBox` | 18（Linux）/ 19（Windows 预期） | 2553（Linux） | Windows 多一条 `windowsGdiFixedPitchMetadata` |
| `XTabBar.accessibleTabNamePerTabEvents` | 1 | 82 | per-tab provider 语义 |

> **重要覆盖盲区（读源码实得）**：`XTimeZone.SystemLocalBackend` 的
> IANA 分支被 `xq_tzDatabaseAvailable()` 门控；Windows 上没有
> `/usr/share/zoneinfo`，该分支会被条件跳过（注意：用例里的
> `XQ_CHECK_MSG(true, "[skip]...")` 在条件为真时不打印日志，所以日志里
> **看不到 `[skip]` 字样**，只能从断言数骤降判断）。`XDateTimeEdit.LocalTimeBackend`
> 在无 zoneinfo 时**整个用例提前 return**。因此**现有回归不自动断言 patch ①
> 的 Windows 动态 DST 后端**，只能证明编译与周边回归不坏；DST 边界必须按
> §4.1 手工验收，或在下一批补 Windows-only 用例。

---

## 4. 逐项执行与验收

### 4.1 patch ①：Windows 动态 DST

**触及文件**

- `Src/XCore/XCode/XDateTime/XTimeZone.c`
- `Src/XCore/XCode/XDateTime/XTimeZone.h`
- `Src/XGui/Widget/XDateTimeEdit.h`

**参考口径核对（Qt 6.8.3 实读）**

- `/home/xinyue/Qt-src/6.8.3/Src/qtbase/src/corelib/time/qtimezoneprivate_win.cpp`
  - `:67` `FIRST_DST_YEAR = 1900`：与 patch 的 1900..2037 表首同代界。
  - `:320-425` `TransitionTimePair`：`fakesDst` 处理“无 DST 年份的标准时变更”，
    与 patch 在年初补 `isDst=0` transition 的语义一致（patch 还补了南半球
    首年年初处于 DST 的 `isDst=1`）。
  - `:518-570` Qt 通过 `QWinRegistryKey` 读注册表
    `...\Time Zones\<id>\TZI` 与 `Dynamic DST` 子键，**不是**
    `GetTimeZoneInformationForYear`；`GetTimeZoneInformation` 只在 `:220` 的
    `windowsSystemZoneId()` 里用于取当前标准名。
  - patch 改用 Vista+ 的 `GetDynamicTimeZoneInformation` /
    `GetTimeZoneInformationForYear`（这两个 API 读的也是同一份注册表
    Dynamic DST 数据）。这是**有界实现差异**，不是逐行复刻 Qt。
  - Qt 的 `windowsIdToIanaIds`（`:856`）会做 Windows key → IANA id 映射；
    patch 的 `id` 是 Windows `TimeZoneKeyName`（如 `China Standard Time`）。
    真机报告必须记录 `id` 差异，不能宣称与
    `QTimeZone::systemTimeZone().id()` 逐字一致。
- `widgets/widgets/qmainwindowlayout.cpp`：全文检索 `setTimeZone`/`TimeZone`/
  `accessible` 无相关实现，只作旁证“本 patch 与该文件无关”。
- `widgets/kernel/qapplication.cpp`：只在约 `:491-492` 安装
  `QAccessible::installFactory(&qAccessibleFactory)`（无障碍工厂），没有时区
  代码；与时区 patch 无关，但与 ② 的“UIA 后端由平台层提供”口径一致。
- `corelib/time/qdatetimeparser.cpp:554` 的 `case 't'`（`QDateTime` 的
  `TimeZoneSection`）确认 `'t'` 是 Qt 的时区段；patch ① 只改
  `XDateTimeEdit.h` 的说明，不改解析器，`'t'` 的既有接线（B10a）保持不变。

**构建**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test
```

重点确认：

- `[OK] build target XinYueC_Static`
- 编译日志里没有 C4133/C4028 等**本次新增行**的类型不匹配警告（AGENTS 纪律）。
- 没有 `windows.h` 的 `max` 宏冲突出错（patch 已在文件顶 `#define NOMINMAX`）。

**自动化用例**

```bat
bin\XinYueC_Static.exe --test qt-align --filter=XTimeZone
bin\XinYueC_Static.exe --test qt-align --filter=XDateTimeEdit
```

期望：两组 `失败 0 / 失败用例 0 / 泄漏用例 0`，退出码 0。
Windows 上 `XTimeZone` 的 IANA 段会被条件跳过（日志里**没有** `[skip]`
文本，断言数明显低于 Linux 的 560），这是环境跳过，不是产品红；但**不能
据此宣称动态 DST 已验证**。

**真机验收（手工，必须做）**

1. 记录并恢复原时区：

   ```bat
   tzutil /g
   ```

2. 中国标准时（无 DST）：

   ```bat
   tzutil /s "China Standard Time"
   ```

   - 2024-01-15 与 2024-07-15 的 `offsetFromUtc` 均应约 `+28800`。
   - `daylightTimeOffset` 应为 0；`hasDaylightTime` 与 Qt 探针一致。

3. 有 DST 的时区：

   ```bat
   tzutil /s "Eastern Standard Time"
   ```

   - 2024-03-10T07:00Z 起进入 EDT，偏移 `-14400`；
   - 2024-11-03T06:00Z 起回 EST，偏移 `-18000`；
   - 夏季 `daylightTimeOffset=3600`。

4. 南半球：

   ```bat
   tzutil /s "AUS Eastern Standard Time"
   ```

   - 2024-01 为 DST（悉尼 AEDT `+39600`），2024-07 为标准时（AEST `+36000`）；
   - `isDaylightTime` 与 Qt 探针逐点一致。

5. 动态历史：

   ```bat
   tzutil /s "Russia Time Zone 3"
   ```

   - 2011/2014 变更年与 Qt 6.8 探针一致（允许 `id` 不同）。

6. Qt 6.8.3 探针（手工编译，不放进仓库）：

   ```cpp
   #include <QCoreApplication>
   #include <QDateTime>
   #include <QTimeZone>
   #include <QDebug>

   static void dumpAt(const QTimeZone& tz, qint64 ms) {
       QDateTime dt = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC);
       QTimeZone::OffsetData o = tz.offsetData(dt);
       qDebug() << tz.id() << ms
                << "offset=" << o.offsetFromUtc
                << "dst=" << o.daylightTimeOffset
                << "abbr=" << o.abbreviation
                << "at=" << o.atUtc;
   }

   int main(int argc, char** argv) {
       QCoreApplication app(argc, argv);
       QTimeZone tz = QTimeZone::systemTimeZone();
       qDebug() << "system id=" << tz.id()
                << "valid=" << tz.isValid()
                << "hasDst=" << tz.hasDaylightTime();
       dumpAt(tz, 1705320000000LL); // 2024-01-15T12:00Z
       dumpAt(tz, 1721044800000LL); // 2024-07-15T12:00Z
       return 0;
   }
   ```

   用 `qmake` 或 CMake 链接 Qt 6.8.3 后运行，把输出与 Windows 时钟/本库
   `XDateTimeEdit` 的 LocalTime 显示对照并贴回台账。

7. **X 侧观察**：本批**没有新增 Windows-only 的 XTimeZone 用例**。现有
   `XTimeZone.SystemLocalBackend` 在 Windows 上跳过 IANA 分支，无法自动
   断言 `xtz_winSystemLocal`。因此本轮至少要做：
   - 用 `bin\XGuiWindowDemo_Test.exe` 打开含日期时间显示的页面，切换
     `tzutil` 前后看本地时间显示是否跟着 Windows 时区变化；
   - 记录这一项为“手工观察”，并在下一批补 `#if defined(_WIN32)` 的 DST
     边界用例后才可把 L3714 的 Windows 残差移除。
8. 恢复原时区：

   ```bat
   tzutil /s "<步骤 1 记录的原值>"
   ```

**失败注入（可选，未自动覆盖）**

`GetTimeZoneInformation` 返回 `TIME_ZONE_ID_INVALID` 时需要测试桩/临时改代码；
patch 本身没有注入点，本批不宣称覆盖。若要做，只能在临时构建里改
`xtz_winSystemLocal` 的首个返回值判断，验证 `XTimeZone_createSystemLocal()`
返回 invalid 且 `offsetFromUtc=0`（fail-closed），不得静默成 UTC。

**回滚**

```bat
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\01-dynamic-dst.patch
```

或仅在确认这些文件没有其它本地改动时：

```bat
git checkout -- Src/XCore/XCode/XDateTime/XTimeZone.c Src/XCore/XCode/XDateTime/XTimeZone.h Src/XGui/Widget/XDateTimeEdit.h
```

> `git checkout --` 会把整个文件恢复到索引版本，可能丢掉同文件上其他人的
> 未提交修改；优先用 `git apply --reverse`。

---

### 4.2 patch ②：win32 UIA per-tab 子 provider

**触及文件**

- `Drive/windows/Graphics/XPlatformAccessibility_win32.c`
- `Drive/windows/Graphics/XPlatformNativeWindow_win32.c`
- `CMakeLists.txt`（只在 `if(WIN32)` 的 `XINYUE_WIN32_LIBS` 增加 `oleaut32`）

**参考口径核对（Qt 6.8.3 实读）**

- `.../plugins/platforms/windows/uiautomation/qwindowsuiamainprovider.cpp`
  - `notifyNameChange`（约 `:159-173`）：`UiaRaiseAutomationPropertyChangedEvent`，
    old=`VT_EMPTY`、new=`VT_BSTR`；Qt 只对 ComboBox 发（`role()==ComboBox`）。
    patch 对页签子槽位发 NameChanged，是 **per-tab 需求的有意扩展**。
  - `notifySelectionChange`：`UiaRaiseAutomationEvent(...,
    UIA_SelectionItem_ElementSelectedEventId)`。
- `.../qwindowsuiaaccessibility.cpp:50`：`WM_GETOBJECT` 调
  `UiaReturnRawElementProvider(hwnd, wParam, lParam, provider.Get())`；
  与 patch 的 `XPlatformAccessibilityWin32_handleGetObject` 同形。
- `.../qwindowsuiamainprovider.cpp:226` 用 `__uuidof(IRawElementProviderFragmentRoot)`
  识别 fragment root；patch 用
  `IRawElementProviderFragmentRoot`/`IRawElementProviderFragment` 的 vtable
  前缀布局。**Windows SDK 版本若改变 vtable 字段顺序，MSVC 会报初始化错**，
  这正是必须真机编译的原因。
- patch 的 `get_BoundingRectangle` 返回逻辑全局坐标，未做 DPR 屏幕物理像素
  换算；高 DPI 下矩形会偏小，属于本草案已声明的下一波边界。

**构建**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test -UiaSmoke
```

重点确认：

- `[OK] patch 02 markers present ...`
- `[OK] patch 02 WM_GETOBJECT hook present ...`
- `[OK] oleaut32 import present ...`（若 dumpbin 看不到，脚本给 `[WARN]`，
  需人工用 `dumpbin /dependents bin\XinYueC_Static.exe` 复核）
- `[OK] build target XGuiWindowDemo_Test`

**自动化用例**

```bat
bin\XinYueC_Static.exe --test qt-align --filter=XTabBar.accessibleTabNamePerTabEvents
```

期望：1 个用例、82 断言上下、失败 0、泄漏 0、退出码 0。
该用例验证的是 `XAccessibleChildProvider`（页签+滚动按钮、角色/名称/矩形/
状态、pressChild），**不覆盖 UIA COM 层**。

**UIA 冒烟（`-UiaSmoke`）**

脚本会：

1. 启动 `bin\XGuiWindowDemo_Test.exe --page 4 --tab 1`（demo 第 4 页含
   `XTabWidget`；“--page 4” 是 demo 的切页参数，“--tab 1” 选中第 2 个页签）；
2. 等 6 秒；
3. 用 .NET `UIAutomationClient` 找该 PID 的窗口，统计
   `ControlType.Tab` / `ControlType.TabItem`，并读
   `SelectionItemPattern.Current.IsSelected`；
4. 期望 `Tab>=1`、`TabItem>=1`、`selected>=1`；否则硬失败。

如果机器没有桌面会话（纯 SSH/无头 CI），`-UiaSmoke` 会失败；这是环境限制，
不是 patch 的自动判据，改走下面的手工验收。

**手工验收（Accessibility Insights / inspect.exe + Narrator）**

1. 启动 demo：

   ```bat
   bin\XGuiWindowDemo_Test.exe --page 4
   ```

2. 打开 Windows SDK 的 `inspect.exe` 或 Accessibility Insights for Windows：
   - 窗口根下应出现 `Tab`（TabControl）→ 每个页签 `TabItem`；
   - `Name` 等于 `XTabBar_accessibleTabName`；为空时回落 tabText 去 `&`；
   - 当前页 `UIA_SelectionItemIsSelectedPropertyId=true`，其它 false；
   - 未溢出时不应出现滚动按钮节点；溢出时才出现。
3. 用 `Tab` 键进页签条、方向键切页；Narrator（Win+Ctrl+Enter）或 NVDA
   应念出页签名/选中态。
4. 用 `--tab N` 切页签后，`inspect.exe` 的选中态应跟随。
5. 关闭 demo，确认无 UIA 崩溃/悬挂 provider；退出后无进程残留。
6. A/B 杀力：`git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\02-per-tab-uia.patch`
   → 全量重编 → `inspect.exe` 中子节点数为 0（只剩窗口级 host provider）；
   再 `git -c core.autocrlf=input apply docs\windows-batch-20261212\02-per-tab-uia.patch` 恢复。

> 现有 GUI 应用里只有 `Test/XGuiDemo` 第 4 页使用 `XTabWidget`；HSF 客户端
> 没有页签页。手工验收请用 demo，不要拿 HSF 客户端当 UIA per-tab 证据。

**回滚**

```bat
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\02-per-tab-uia.patch
```

`CMakeLists.txt` 的 `oleaut32` 会随反向 patch 一并撤销。不要用
`git checkout -- CMakeLists.txt` 整文件回滚（仓库可能有其它 CMake 本地改动）。

---

### 4.3 patch ③：GDI 等宽位（`TMPF_FIXED_PITCH` 反语义）

**触及文件**

- `Src/XGui/Platform/XPlatformFontDatabase.c`
- `Test/QtAlign/XFontComboBoxAlignTest.c`（新增 `#if defined(_WIN32)` 用例）

**参考口径核对（Qt 6.8.3 实读）**

- `.../gui/text/windows/qwindowsfontdatabase.cpp:466`：
  `const bool fixed = !(textmetric->tmPitchAndFamily & TMPF_FIXED_PITCH);`
- `.../gui/text/windows/qwindowsfontdatabase_ft.cpp:152`：同式。
- `.../gui/text/windows/qwindowsfontengine.cpp:212`：同式。
- 三处一致证明 **`TMPF_FIXED_PITCH` 置位=非等宽、清零=等宽**；patch 的
  `(tmPitchAndFamily & TMPF_FIXED_PITCH) == 0` 正确。
- Qt 还有 `unreliableTextMetrics = type == 0`（`EnumFontFamiliesEx` 的字体
  type）分支；本库没有 `type` 信息，点阵/设备字体可能误判，属于 patch 已
  登记的有界风险，不宣称逐位一致。

**构建与用例**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test
```

```bat
bin\XinYueC_Static.exe --test qt-align --filter=XFontComboBox
```

期望日志里必须出现：

```text
[ OK ] XFontComboBox.windowsGdiFixedPitchMetadata（... 项断言）
```

- 候选等宽族：Consolas / Courier New / Lucida Console / MS Gothic；
- 候选比例族：Arial / Times New Roman / Segoe UI / Microsoft YaHei；
- 一个都找不到时用例走 `XQ_CHECK_MSG(true, ...)` 后提前返回：`[skip]`
  说明文字只在断言失败时打印，因此**日志里看不到 `[skip]`**，该用例只剩
  1 项断言。脚本按“`windowsGdiFixedPitchMetadata` 的断言数 < 4”识别这种
  环境跳过，标为 `RESULT: INCOMPLETE`（退出码 2），要求安装字体/记录命中的
  族后重跑。
- 同时 `[ OK ] XFontComboBox.setFontFiltersUsesPlatformFixedPitchMetadata`
  必须在 Windows 上 0 失败。

**Qt 探针（逐族对照）**

```cpp
#include <QCoreApplication>
#include <QFontDatabase>
#include <QDebug>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const char* families[] = {
        "Consolas", "Courier New", "Lucida Console", "MS Gothic",
        "Arial", "Times New Roman", "Segoe UI", "Microsoft YaHei",
        "XAlignNoSuchFamily#GDI"
    };
    QFontDatabase db;
    for (const char* f : families)
        qDebug() << f << "fixedPitch=" << db.isFixedPitch(QString::fromUtf8(f));
    return 0;
}
```

把输出与 `windowsGdiFixedPitchMetadata` 的断言逐族对照（允许系统未安装族
的差异，但必须在报告里记录实际命中族）。

**A/B 杀力**

把 `XPlatformFontDatabase.c` 的
`((metrics.tmPitchAndFamily & TMPF_FIXED_PITCH) == 0)` 临时改成 `!= 0`
（或让 `XPlatformFontDatabase_isFixedPitch` 恒 false）→ 重编 →
`windowsGdiFixedPitchMetadata` 至少 3 条断言变红；改回。

**回滚**

```bat
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\03-gdi-fixed-pitch.patch
```

---

### 4.4 patch ④：Android child provider / childIndex

**触及文件**

- `Drive/Android/Graphics/XAndroidA11yNodes.h`
- `Drive/Android/Graphics/XPlatformAccessibility_android.c`
- `Drive/Android/Graphics/XPlatformAccessibilityJNI_android.c`
- `Drive/Android/java/com/XGuiA11yBridge.java`
- `Drive/Android/java/com/XGuiA11yHost.java`

**参考口径**

- 本 patch 不依赖 Qt 的某个具体源文件；它复用仓库既有的
  `XAccessibleChildProvider`（与 posix AT-SPI 后端同源）和 `XTabBar` 的
  per-tab provider。
- `AccessibilityNodeInfo.setSelected` 是 Android API 14+；项目 minSdk 24。
- Java 侧 `nativeNodeInfo` 仍是 `(I)[Ljava/lang/String;`，只把数组从 11 元
  扩到 12 元；**native 与 Java 必须同包发布**，不承诺老 APK 跨版本兼容
  （老 native 只返 11 项时 Java `fields[11]` 会越界）。

**构建 / 安装 / 抽查**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build -Install -Dump -Abi x86_64 -Serial 127.0.0.1:5555
```

重点确认：

- `[OK] native lib: out\android-x86_64\libxguidemo.so`
- `[OK] APK: platforms\android\out\XGuiDemo-debug.apk`
- `[OK] adb install` / `[OK] am start`
- `[INFO] UIA dump: TabWidget=1, TabWidget children>=9, selected nodes=1`（demo 页签页有 9 个页签；溢出时还可能有 2 个滚动按钮）
- `[OK] Android a11y tree contains TabWidget with tab children and selected state`
- `[OK] logcat XPad contains a11y snapshot diagnostics`

**手工等价命令（不用脚本时）**

```bat
adb shell "echo --page 4 --tab 1 > /data/local/tmp/xapp_args.txt"
adb shell am force-stop com.xinyuec.xguidemo
adb shell am start -n com.xinyuec.xguidemo/com.xinyuec.android.XGuiNativeActivity
adb shell uiautomator dump /sdcard/window_dump.xml
adb pull /sdcard/window_dump.xml
adb logcat -d -s XPad
```

用文本编辑器检查 dump：

- 存在 `class="android.widget.TabWidget"` 的节点；
- 其下每个页签有 `class="android.widget.Button"`（或页签语义）的虚拟子节点，
  `text` 等于 `accessibleTabName`（为空则 tabText 去 `&`）；
- 当前页 `selected="true"`，其它页签 false；
- 未溢出时没有 Scroll Left/Right 节点；溢出时才出现。

**TalkBack 走查（手工）**

```bat
adb shell settings put secure enabled_accessibility_services com.google.android.marvin.talkback/com.google.android.marvin.talkback.TalkBackService
adb shell settings put secure accessibility_enabled 1
```

1. 打开 app，切到第 4 页（页签页）；
2. 左右滑到页签条，逐页应念出页签名；
3. 双击页签 → `currentIndex` 改变、选中态跟随；
4. 用 app 内可改 `accessibleTabName` 的入口（若有）改名后，读屏应念新名；
5. 关闭 TalkBack 恢复设置：
   `adb shell settings put secure accessibility_enabled 0`。

**A/B 杀力**

`git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\04-android-per-tab.patch` →
重编 APK → dump 里 `TabWidget` 子节点数应为 0（或没有 per-tab 虚拟节点）；
再正向应用恢复。

**回滚**

```bat
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\04-android-per-tab.patch
```

若确认这些文件没有其它本地改动，也可：

```bat
git checkout -- Drive/Android/Graphics/XAndroidA11yNodes.h Drive/Android/Graphics/XPlatformAccessibility_android.c Drive/Android/Graphics/XPlatformAccessibilityJNI_android.c Drive/Android/java/com/XGuiA11yBridge.java Drive/Android/java/com/XGuiA11yHost.java
```

> patch ④ **不覆盖** Android 时区半边（`persist.sys.timezone` /
> `java.util.TimeZone`）。SP-13 的时区残差仍在，不能把本 patch 说成
> “SP-13 全闭合”。

---

## 5. 回滚总表

> **CRLF 说明**：Windows 工作树的文本文件可能是 CRLF（`core.autocrlf=true`），
> 而本批 patch 是 LF 生成的。实测在 CRLF 工作树上裸 `git apply` 会报上下文
> 空白冲突；加 `-c core.autocrlf=input` 后可正常应用，并把文件规范化为 LF
> （不会留下混行）。本批两个 PowerShell 脚本已对所有 `git apply`/`--check`
> 调用内置该参数；下面手工命令也带上了它。

按 patch 编号：

| # | 回滚（首选） | 整文件恢复（仅当该文件无其它本地改动） |
|---|---|---|
| ① | `git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\01-dynamic-dst.patch` | `git checkout -- Src/XCore/XCode/XDateTime/XTimeZone.c Src/XCore/XCode/XDateTime/XTimeZone.h Src/XGui/Widget/XDateTimeEdit.h` |
| ② | `git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\02-per-tab-uia.patch` | `git checkout -- Drive/windows/Graphics/XPlatformAccessibility_win32.c Drive/windows/Graphics/XPlatformNativeWindow_win32.c CMakeLists.txt` |
| ③ | `git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\03-gdi-fixed-pitch.patch` | `git checkout -- Src/XGui/Platform/XPlatformFontDatabase.c Test/QtAlign/XFontComboBoxAlignTest.c` |
| ④ | `git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\04-android-per-tab.patch` | `git checkout -- Drive/Android/Graphics/XAndroidA11yNodes.h Drive/Android/Graphics/XPlatformAccessibility_android.c Drive/Android/Graphics/XPlatformAccessibilityJNI_android.c Drive/Android/java/com/XGuiA11yBridge.java Drive/Android/java/com/XGuiA11yHost.java` |

整批回滚（若四份都按 01→04 应用）：

```bat
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\04-android-per-tab.patch
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\03-gdi-fixed-pitch.patch
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\02-per-tab-uia.patch
git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\01-dynamic-dst.patch
```

> 四份 patch 触及文件互不重叠（②/④ 都没改共享头
> `XPlatformAccessibility.h`），可任意顺序应用/反向回滚。台账建议的施工顺序
> 是 ③→①→②→④；脚本按 01→04 应用，只是编号顺序，不影响内容。

回滚后必须**全量重编**（删除 `out\build\x64-Debug\*.obj` 或
`-Incremental` 不要用），再跑一遍基线用例，确认回到应用前状态。

---

## 6. 已做的 Linux 侧静态检查（2026-12-12）

在交付本手册的工作区（工作树未应用 patch）实跑：

```bash
cd /home/xinyue/Code/XinYueC
git apply --check docs/windows-batch-20261212/01-dynamic-dst.patch; echo "01 rc=$?"
git apply --check docs/windows-batch-20261212/02-per-tab-uia.patch; echo "02 rc=$?"
git apply --check docs/windows-batch-20261212/03-gdi-fixed-pitch.patch; echo "03 rc=$?"
git apply --check docs/windows-batch-20261212/04-android-per-tab.patch; echo "04 rc=$?"
```

四份均 `rc=0`，`--check` 不改工作树。另在 `/tmp` 里把 13 个被触及文件
全部转成 CRLF 后，用脚本同款命令
`git -c core.autocrlf=input apply --check <patch>` 复跑：**四份也全部 rc=0**
（证明 Win 典型 CRLF 工作树不会在预检阶段误红）。另核对：

- 两份 PowerShell 脚本内没有 C 块注释终止序列（不会触发 AGENTS 记载的注释
  截断类编译/解析问题）；不含 `bash`/`chmod`/`rm -rf` 等 Linux 主机命令；
- 脚本里的 patch 路径全部相对仓库根（`docs/windows-batch-20261212/...`）；
- Android 脚本的 `adb shell rm -f` 是**设备内**命令，不是 Windows 主机命令；
- 四份 patch 对源码树零改动，`git status` 不包含本批的源码改动。

本手册**不**声称 Linux `gcc -fsyntax-only` 的结果能替代 MSVC：patch ② 的
COM vtable、patch ① 的 `windows.h` 宏与 `GetTimeZoneInformationForYear`
声明都只能在 Windows SDK 下真正验证。

---

## 7. 未验项清单（真机报告必须逐条打勾）

- [ ] Windows MSVC 全量编译 `XinYueC_Static` + `XGuiWindowDemo_Test`（0 error，新增行无 C4133/C4028）
- [ ] Windows `XTimeZone` / `XDateTimeEdit` 回归 0 失败（注意 IANA 段条件跳过、日志无 `[skip]` 文本、断言数减少）
- [ ] Windows 动态 DST：China/Eastern/AUS Eastern/Russia 至少四组 `tzutil` 切换 + Qt 6.8.3 探针逐点对照
- [ ] Windows `XFontComboBox` 回归 + `windowsGdiFixedPitchMetadata` 非提前返回（断言数 >= 4），记录实际命中族
- [ ] Windows GDI A/B（临时反转 `TMPF_FIXED_PITCH` 判定）至少 3 条红
- [ ] Windows UIA：`-UiaSmoke` 或 Accessibility Insights/inspect.exe 看到 Tab/TabItem/selected；Narrator 走查
- [ ] Windows UIA A/B（反向 patch ②）子节点数回落为 0
- [ ] Android NDK 编译 + `pack_apk.ps1` 打包成功
- [ ] Android `adb install -r` + `am start` 成功
- [ ] Android `uiautomator dump` 出现 TabWidget 子节点、tab 文本、`selected=true`
- [ ] Android TalkBack 走查：页签名可念、双击切页、选中态跟随
- [ ] Android A/B（反向 patch ④）页签虚拟子节点数回落为 0
- [ ] 回滚后全量重编，基线用例恢复全绿
- [ ] 只有以上全部通过，才讨论矩阵 L3714 / L7316 / L7407 / L7408 的分类调整

---

## 8. 速查

```text
Windows 预检：
  powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1
Windows 全套：
  powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test -UiaSmoke
Windows 手工用例：
  bin\XinYueC_Static.exe --test qt-align --filter=XTimeZone
  bin\XinYueC_Static.exe --test qt-align --filter=XDateTimeEdit
  bin\XinYueC_Static.exe --test qt-align --filter=XFontComboBox
  bin\XinYueC_Static.exe --test qt-align --filter=XTabBar.accessibleTabNamePerTabEvents
Android 预检：
  powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1
Android 构建+安装+dump：
  powershell -NoProfile -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build -Install -Dump -Abi x86_64 -Serial 127.0.0.1:5555
单份回滚：
  git -c core.autocrlf=input apply --reverse docs\windows-batch-20261212\<patch>
```

> 最后再强调一次：四份 patch **尚未应用**，Windows/Android **真机未验**；
> 本手册的作用是把“真机要做的事、命令、期望、回滚、未验项”固定下来，
> 而不是替真机下结论。
