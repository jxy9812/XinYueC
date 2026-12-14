# =============================================================================
# Android 四项 patch 一键检查/应用/NDK 构建/打包/安装/无障碍抽查脚本
# （2026-12-12 批次）
# -----------------------------------------------------------------------------
# 覆盖：
#   04-android-per-tab.patch  Android child provider / childIndex（本脚本主角）
#   其余三份 patch 只做 git apply --check / 可选应用（Android 构建不受其影响：
#   01/03 的 Windows 分支被 _WIN32 裁空，02 只改 Drive/windows 与 CMake 的
#   if(WIN32) 链接表）。
#
# 行为：
#   缺省 dry-run：四份 patch 逐个 git apply --check，不改工作树。
#   -Apply    应用尚未应用的 patch（事务式，冲突不落盘，中途失败回滚）
#   -Build    用 NDK 工具链编译应用 .so，并用 platforms\android\pack_apk.ps1
#             打包 APK（纯 PowerShell，不调用 build_apk.sh / 不要求 Git Bash）
#   -Install  adb install -r + am start（需要 -Build 产出 APK 或已有 APK）
#   -Dump     adb 写入 /data/local/tmp/xapp_args.txt（缺省 --page 4 --tab 1），
#             强制重启应用后 uiautomator dump + pull，检查 TabWidget/TabItem
#             节点与 selected 状态；同时抓 logcat -s XPad。
#
# 纪律：
#   - 纯 PowerShell + cmd；不假设 Git Bash。
#   - patch / AppDir / BuildDir 相对路径一律按仓库根解析。
#   - 失败即非零退出；0=通过，1=硬失败，2=检查不完整（需人工/重跑）。
#
# 用法示例：
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check_android.ps1 -Apply -Build -Install -Dump -Abi arm64-v8a -Serial 127.0.0.1:5555
# =============================================================================
param(
    [string]$RepoRoot = "",
    [switch]$Apply,
    [switch]$Build,
    [switch]$Install,
    [switch]$Dump,
    [ValidateSet('x86_64', 'arm64-v8a')]
    [string]$Abi = 'x86_64',
    [string]$AppDir = 'platforms/android',
    [string]$NdkRoot = "",
    [string]$SdkRoot = "",
    [string]$Serial = "",
    [string]$BuildDir = "",
    [string]$AppArgs = '--page 4 --tab 1'
)

$ErrorActionPreference = 'Continue'

$script:HardFailCount = 0
$script:IncompleteCount = 0
$script:WarnCount = 0
$script:PatchStatus = @{}
$script:PatchDefs = @()
$script:LogDir = ""
$script:AppEnv = @{}
$script:AppPkg = ""
$script:AppLib = ""
$script:ApkPath = ""
$script:BuildDir = ""
$script:Adb = $null
$script:AdbArgs = @()

function Write-Section {
    param([string]$Text)
    Write-Host ""
    Write-Host "== $Text ==" -ForegroundColor Cyan
}

function Write-Info {
    param([string]$Text)
    Write-Host "[INFO] $Text"
}

function Write-Ok {
    param([string]$Text)
    Write-Host "[OK] $Text" -ForegroundColor Green
}

function Write-Warn {
    param([string]$Text)
    Write-Host "[WARN] $Text" -ForegroundColor Yellow
    $script:WarnCount++
}

function Write-Incomplete {
    param([string]$Text)
    Write-Host "[INCOMPLETE] $Text" -ForegroundColor Yellow
    $script:IncompleteCount++
}

function Write-Fail {
    param([string]$Text)
    Write-Host "[FAIL] $Text" -ForegroundColor Red
    $script:HardFailCount++
}

function Show-Summary {
    Write-Host ""
    Write-Host "============================================================" -ForegroundColor Cyan
    Write-Host " Android batch summary" -ForegroundColor Cyan
    Write-Host "============================================================" -ForegroundColor Cyan

    Write-Host "Patches:"
    foreach ($def in $script:PatchDefs) {
        $st = $script:PatchStatus[$def.Id]
        if ($st) {
            Write-Host ("  {0} {1}: {2}" -f $def.Id, $def.Title, $st)
        } else {
            Write-Host ("  {0} {1}: (not checked)" -f $def.Id, $def.Title)
        }
    }

    Write-Host "App:"
    if ($script:AppEnv.Count -gt 0) {
        Write-Host ("  AppDir={0} target={1} pkg={2} lib={3} apk={4}" -f $AppDir, $script:AppEnv['APP_TARGET'], $script:AppPkg, $script:AppLib, $script:AppEnv['APP_APK_NAME'])
        Write-Host ("  BuildDir={0}" -f $script:BuildDir)
        Write-Host ("  Apk={0}" -f $script:ApkPath)
    } else {
        Write-Host "  (not loaded)"
    }

    Write-Host ""
    if ($script:HardFailCount -gt 0) {
        Write-Host ("RESULT: FAIL ({0} hard failure(s), {1} warning(s), {2} incomplete item(s))" -f $script:HardFailCount, $script:WarnCount, $script:IncompleteCount) -ForegroundColor Red
        Write-Host "Exit code 1"
        exit 1
    }
    if ($script:IncompleteCount -gt 0) {
        Write-Host ("RESULT: INCOMPLETE ({0} item(s) require manual/re-run; {1} warning(s))" -f $script:IncompleteCount, $script:WarnCount) -ForegroundColor Yellow
        Write-Host "Exit code 2"
        exit 2
    }
    Write-Host ("RESULT: PASS (automated checks only; {0} warning(s); see RUNBOOK for TalkBack acceptance)" -f $script:WarnCount) -ForegroundColor Green
    Write-Host "Exit code 0"
    exit 0
}

function Resolve-UnderRepo {
    param([string]$PathValue)
    if ([string]::IsNullOrWhiteSpace($PathValue)) { return "" }
    if ([System.IO.Path]::IsPathRooted($PathValue)) {
        return [System.IO.Path]::GetFullPath($PathValue)
    }
    return [System.IO.Path]::GetFullPath((Join-Path $script:RepoRoot $PathValue))
}

function Get-PatchCheck {
    param([string]$RelPath)

    $forwardOut = (& git -C $script:RepoRoot -c core.autocrlf=input apply --check -- $RelPath 2>&1 | Out-String).Trim()
    $forwardRc = $LASTEXITCODE
    if ($forwardRc -eq 0) {
        return [pscustomobject]@{
            State = "ForwardOK"
            Detail = "apply-check OK (not applied)"
        }
    }

    $reverseOut = (& git -C $script:RepoRoot -c core.autocrlf=input apply --check --reverse -- $RelPath 2>&1 | Out-String).Trim()
    $reverseRc = $LASTEXITCODE
    if ($reverseRc -eq 0) {
        return [pscustomobject]@{
            State = "AlreadyApplied"
            Detail = "reverse-check OK (already applied)"
        }
    }

    return [pscustomobject]@{
        State = "Conflict"
        Detail = "neither forward nor reverse apply-check passes: " + $forwardOut
    }
}

function Read-AppEnv {
    param([string]$Path)
    $values = @{}
    if (-not (Test-Path $Path)) { throw "missing app.env: $Path" }
    foreach ($line in (Get-Content $Path)) {
        if ($line -match '^\s*([A-Za-z_][A-Za-z0-9_]*)\s*=\s*(.+?)\s*$') {
            $values[$matches[1]] = $matches[2]
        }
    }
    foreach ($need in @('APP_TARGET', 'APP_BUILD_PREFIX', 'APP_APK_NAME')) {
        if (-not $values.ContainsKey($need) -or [string]::IsNullOrWhiteSpace($values[$need])) {
            throw "app.env is missing $need: $Path"
        }
    }
    return $values
}

function Find-VsRoot {
    $vswhereCandidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\Installer\vswhere.exe"
    )
    foreach ($vswhere in $vswhereCandidates) {
        if (-not (Test-Path $vswhere)) { continue }
        $install = (& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>&1 | Select-Object -First 1)
        if ($install) { return ("$install").Trim() }
    }
    return ""
}

function Find-CMake {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $vsRoot = Find-VsRoot
    $candidates = @()
    if (-not [string]::IsNullOrWhiteSpace($vsRoot)) {
        $candidates += (Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe")
    }
    $candidates += "$env:ProgramFiles\CMake\bin\cmake.exe"
    $candidates += "${env:ProgramFiles(x86)}\CMake\bin\cmake.exe"
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    throw "cmake.exe not found (PATH and VS-bundled locations both missed)."
}

function Find-Ninja {
    $cmd = Get-Command ninja.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $vsRoot = Find-VsRoot
    $candidates = @()
    if (-not [string]::IsNullOrWhiteSpace($vsRoot)) {
        $candidates += (Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe")
    }
    $candidates += "$env:ProgramFiles\CMake\bin\ninja.exe"
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    throw "ninja.exe not found (PATH and VS-bundled locations both missed)."
}

function Find-Adb {
    if (-not [string]::IsNullOrWhiteSpace($SdkRoot)) {
        $candidate = Join-Path $SdkRoot 'platform-tools\adb.exe'
        if (Test-Path $candidate) { return $candidate }
    }
    $sdk = $env:ANDROID_SDK
    if (-not $sdk) { $sdk = $env:ANDROID_HOME }
    if ($sdk) {
        $candidate = Join-Path $sdk 'platform-tools\adb.exe'
        if (Test-Path $candidate) { return $candidate }
    }
    $cmd = Get-Command adb.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "adb.exe not found. Set -SdkRoot or ANDROID_SDK / ANDROID_HOME, or put adb on PATH."
}

function Invoke-Adb {
    param([string[]]$AdbArgList)
    $allArgs = @($script:AdbArgs) + @($AdbArgList)
    $output = (& $script:Adb @allArgs 2>&1 | Out-String)
    return [pscustomobject]@{ Rc = $LASTEXITCODE; Output = $output }
}

# -----------------------------------------------------------------------------
# 0. 仓库根 / 日志目录 / patch 清单
# -----------------------------------------------------------------------------
$scriptDir = if ($PSScriptRoot) { $PSScriptRoot } else { Split-Path -Parent $MyInvocation.MyCommand.Path }
if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
    $script:RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $scriptDir '..\..'))
} else {
    $script:RepoRoot = [System.IO.Path]::GetFullPath($RepoRoot)
}
if (-not (Test-Path (Join-Path $script:RepoRoot '.git'))) {
    Write-Fail "RepoRoot is not a git work tree: $script:RepoRoot"
    Show-Summary
}
$script:LogDir = Join-Path $script:RepoRoot 'out\windows-batch-20261212\android'
New-Item -ItemType Directory -Path $script:LogDir -Force | Out-Null

$script:PatchDefs = @(
    [pscustomobject]@{
        Id = "01"
        File = "docs/windows-batch-20261212/01-dynamic-dst.patch"
        Title = "Windows dynamic DST"
        Files = @("Src/XCore/XCode/XDateTime/XTimeZone.c", "Src/XCore/XCode/XDateTime/XTimeZone.h", "Src/XGui/Widget/XDateTimeEdit.h")
    },
    [pscustomobject]@{
        Id = "02"
        File = "docs/windows-batch-20261212/02-per-tab-uia.patch"
        Title = "win32 per-tab UIA"
        Files = @("Drive/windows/Graphics/XPlatformAccessibility_win32.c", "Drive/windows/Graphics/XPlatformNativeWindow_win32.c", "CMakeLists.txt")
    },
    [pscustomobject]@{
        Id = "03"
        File = "docs/windows-batch-20261212/03-gdi-fixed-pitch.patch"
        Title = "GDI fixed-pitch"
        Files = @("Src/XGui/Platform/XPlatformFontDatabase.c", "Test/QtAlign/XFontComboBoxAlignTest.c")
    },
    [pscustomobject]@{
        Id = "04"
        File = "docs/windows-batch-20261212/04-android-per-tab.patch"
        Title = "Android per-tab a11y"
        Files = @("Drive/Android/Graphics/XAndroidA11yNodes.h", "Drive/Android/Graphics/XPlatformAccessibility_android.c", "Drive/Android/Graphics/XPlatformAccessibilityJNI_android.c", "Drive/Android/java/com/XGuiA11yBridge.java", "Drive/Android/java/com/XGuiA11yHost.java")
    }
)

Write-Section "Environment"
Write-Info "RepoRoot: $script:RepoRoot"
Write-Info "LogDir  : $script:LogDir"
$modeText = if ($Apply) { "APPLY" } else { "DRY-RUN (apply-check only)" }
Write-Info ("Mode    : " + $modeText)

$gitCmd = Get-Command git.exe -ErrorAction SilentlyContinue
if (-not $gitCmd) {
    Write-Fail "git.exe not found; install Git for Windows (PowerShell must be able to run git)."
    Show-Summary
}
Write-Ok "git: $($gitCmd.Source)"

# -----------------------------------------------------------------------------
# 1. patch 预检 + 可选应用
# -----------------------------------------------------------------------------
Write-Section "Patch preflight"
$hasConflict = $false
foreach ($def in $script:PatchDefs) {
    $st = Get-PatchCheck $def.File
    $script:PatchStatus[$def.Id] = $st.Detail
    if ($st.State -eq "ForwardOK" -or $st.State -eq "AlreadyApplied") {
        Write-Ok ("{0} {1}: {2}" -f $def.Id, $def.Title, $st.Detail)
    } else {
        Write-Fail ("{0} {1}: {2}" -f $def.Id, $def.Title, $st.Detail)
        $hasConflict = $true
    }
}
if ($hasConflict) {
    Write-Fail "Patch preflight failed; no file was modified."
    Show-Summary
}

if ($Apply) {
    Write-Section "Apply patches"
    $appliedNow = @()
    foreach ($def in $script:PatchDefs) {
        $st = Get-PatchCheck $def.File
        if ($st.State -eq "AlreadyApplied") {
            Write-Info ("{0}: already applied, skip" -f $def.Id)
            continue
        }
        if ($st.State -ne "ForwardOK") {
            Write-Fail ("{0}: patch state changed unexpectedly: {1}" -f $def.Id, $st.Detail)
            foreach ($undo in $appliedNow) {
                & git -C $script:RepoRoot -c core.autocrlf=input apply --reverse -- $undo 2>&1 | Out-Null
            }
            Show-Summary
        }
        $out = (& git -C $script:RepoRoot -c core.autocrlf=input apply -- $def.File 2>&1 | Out-String).Trim()
        $rc = $LASTEXITCODE
        if ($rc -ne 0) {
            Write-Fail ("{0}: git apply failed (exit {1}): {2}" -f $def.Id, $rc, $out)
            foreach ($undo in $appliedNow) {
                & git -C $script:RepoRoot -c core.autocrlf=input apply --reverse -- $undo 2>&1 | Out-Null
            }
            Write-Warn "Applied patches from this run were rolled back."
            Show-Summary
        }
        $appliedNow += $def.File
        $script:PatchStatus[$def.Id] = "APPLIED (this run)"
        Write-Ok ("{0}: applied {1}" -f $def.Id, $def.File)
    }

    foreach ($def in $script:PatchDefs) {
        $st = Get-PatchCheck $def.File
        if ($st.State -ne "AlreadyApplied") {
            Write-Fail ("{0}: post-apply reverse-check failed: {1}" -f $def.Id, $st.Detail)
        }
    }
    if ($script:HardFailCount -eq 0) {
        Write-Ok "Post-apply reverse-check: all four patches applied coherently"
    }
} else {
    Write-Section "Apply patches (skipped: dry-run)"
    Write-Info "No -Apply: working tree is unchanged."
}

if ($Build -or $Install -or $Dump) {
    $notApplied = @()
    foreach ($def in $script:PatchDefs) {
        $st = Get-PatchCheck $def.File
        if ($st.State -ne "AlreadyApplied") { $notApplied += $def.Id }
    }
    if ($notApplied.Count -gt 0) {
        Write-Fail ("Build/Install/Dump requires all patches applied; missing: {0}. Re-run with -Apply." -f ($notApplied -join ", "))
        Show-Summary
    }
    Write-Ok "All four patches are applied in the working tree"
}

# -----------------------------------------------------------------------------
# 2. 应用目录（manifest 是应用 id 的唯一事实源）
# -----------------------------------------------------------------------------
$appDirFull = Resolve-UnderRepo $AppDir
$appEnvPath = Join-Path $appDirFull 'app.env'
$manifestPath = Join-Path $appDirFull 'AndroidManifest.xml'
if (-not (Test-Path $appEnvPath)) { Write-Fail "missing app.env: $appEnvPath"; Show-Summary }
if (-not (Test-Path $manifestPath)) { Write-Fail "missing AndroidManifest.xml: $manifestPath"; Show-Summary }
try {
    $script:AppEnv = Read-AppEnv $appEnvPath
    $manifestText = Get-Content $manifestPath -Raw
} catch {
    Write-Fail $_.Exception.Message
    Show-Summary
}
if ($manifestText -notmatch 'package="([^"]+)"') {
    Write-Fail "cannot read package from $manifestPath"
    Show-Summary
}
$script:AppPkg = $matches[1]
if ($manifestText -notmatch 'android\.app\.lib_name[\s\S]{0,160}?android:value="([^"]+)"') {
    Write-Fail "cannot read android.app.lib_name from $manifestPath"
    Show-Summary
}
$script:AppLib = $matches[1]
Write-Ok ("app: target={0} pkg={1} lib={2} apk={3}" -f $script:AppEnv['APP_TARGET'], $script:AppPkg, $script:AppLib, $script:AppEnv['APP_APK_NAME'])

$abiDir = if ($Abi -eq 'arm64-v8a') { 'arm64' } else { $Abi }
$buildDirectory = if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    Join-Path $script:RepoRoot ("out\" + $script:AppEnv['APP_BUILD_PREFIX'] + "-" + $abiDir)
} else {
    Resolve-UnderRepo $BuildDir
}
$script:BuildDir = $buildDirectory

# -----------------------------------------------------------------------------
# 3. NDK 构建 + APK 打包
# -----------------------------------------------------------------------------
if ($Build) {
    Write-Section "NDK build"

    $ndk = $NdkRoot
    if ([string]::IsNullOrWhiteSpace($ndk)) { $ndk = $env:ANDROID_NDK_ROOT }
    if ([string]::IsNullOrWhiteSpace($ndk)) { $ndk = $env:ANDROID_NDK }
    if ([string]::IsNullOrWhiteSpace($ndk)) {
        $candidates = @(
            "D:\android-ndk\android-ndk-r29",
            "C:\android-ndk\android-ndk-r29"
        )
        foreach ($p in $candidates) {
            if (Test-Path $p) { $ndk = $p; break }
        }
    }
    if ([string]::IsNullOrWhiteSpace($ndk)) {
        Write-Fail "NDK not found. Pass -NdkRoot or set ANDROID_NDK_ROOT / ANDROID_NDK."
        Show-Summary
    }
    $ndk = [System.IO.Path]::GetFullPath($ndk)
    $toolchain = Join-Path $ndk 'build\cmake\android.toolchain.cmake'
    if (-not (Test-Path $toolchain)) {
        Write-Fail "NDK toolchain missing: $toolchain"
        Show-Summary
    }
    Write-Ok "NDK: $ndk"

    try {
        $cmakeExe = Find-CMake
        $ninjaExe = Find-Ninja
        Write-Ok "cmake: $cmakeExe"
        Write-Ok "ninja: $ninjaExe"
    } catch {
        Write-Fail $_.Exception.Message
        Show-Summary
    }

    Write-Info "BuildDir: $buildDirectory"
    $configureArgs = @(
        '-S', $script:RepoRoot,
        '-B', $buildDirectory,
        '-G', 'Ninja',
        "-DCMAKE_MAKE_PROGRAM=$ninjaExe",
        "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
        "-DANDROID_ABI=$Abi",
        '-DANDROID_PLATFORM=android-24',
        "-DANDROID_APP_PKG=$($script:AppPkg)",
        "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$buildDirectory",
        '-DCMAKE_BUILD_TYPE=Debug'
    )
    Write-Info "Configure root project for Android"
    $configureLog = Join-Path $script:LogDir 'android_configure.log'
    $out = (& $cmakeExe @configureArgs 2>&1 | Tee-Object -FilePath $configureLog)
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        Write-Fail "Android cmake configure failed (exit $rc); log: $configureLog"
        Show-Summary
    }
    Write-Ok "Android cmake configure"

    $buildLog = Join-Path $script:LogDir 'android_build.log'
    $out = (& $cmakeExe --build $buildDirectory --target $script:AppEnv['APP_TARGET'] --config Debug 2>&1 | Tee-Object -FilePath $buildLog)
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        Write-Fail "Android build failed (exit $rc); log: $buildLog"
        Show-Summary
    }
    $soPath = Join-Path $buildDirectory ("lib" + $script:AppLib + ".so")
    if (-not (Test-Path $soPath)) {
        Write-Fail "Android .so missing after build: $soPath"
        Show-Summary
    }
    Write-Ok "native lib: $soPath"

    # pack_apk.ps1 固定从 out\<APP_BUILD_PREFIX>-<abi>\lib<lib>.so 取原生库；
    # 自定义 -BuildDir 时把产物补到该约定位置，避免打包与构建树脱节。
    $packLookupDir = Join-Path $script:RepoRoot ("out\" + $script:AppEnv['APP_BUILD_PREFIX'] + "-" + $abiDir)
    $packLookupSo = Join-Path $packLookupDir ("lib" + $script:AppLib + ".so")
    if ([System.IO.Path]::GetFullPath($buildDirectory) -ne [System.IO.Path]::GetFullPath($packLookupDir)) {
        New-Item -ItemType Directory -Path $packLookupDir -Force | Out-Null
        Copy-Item -Path $soPath -Destination $packLookupSo -Force
        Write-Info "copied native lib for packer: $packLookupSo"
    }

    Write-Section "Pack APK"
    $packScript = Join-Path $script:RepoRoot 'platforms\android\pack_apk.ps1'
    if (-not (Test-Path $packScript)) {
        Write-Fail "missing pack script: $packScript"
        Show-Summary
    }
    if (-not [string]::IsNullOrWhiteSpace($SdkRoot)) {
        $env:ANDROID_SDK = (Resolve-UnderRepo $SdkRoot)
        Write-Info "ANDROID_SDK=$env:ANDROID_SDK"
    } elseif (-not $env:ANDROID_SDK -and $env:ANDROID_HOME) {
        $env:ANDROID_SDK = $env:ANDROID_HOME
        Write-Info "ANDROID_SDK=$env:ANDROID_SDK (from ANDROID_HOME)"
    }
    $packLog = Join-Path $script:LogDir 'android_pack.log'
    $out = (& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $packScript -Abi $Abi -AppDir $AppDir 2>&1 | Tee-Object -FilePath $packLog)
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        Write-Fail "APK packing failed (exit $rc); log: $packLog"
        Show-Summary
    }
    $script:ApkPath = Join-Path $script:RepoRoot ('platforms\android\out\' + $script:AppEnv['APP_APK_NAME'])
    if (-not (Test-Path $script:ApkPath)) {
        Write-Fail "APK missing after packing: $script:ApkPath"
        Show-Summary
    }
    Write-Ok "APK: $script:ApkPath"
} else {
    $script:ApkPath = Join-Path $script:RepoRoot ('platforms\android\out\' + $script:AppEnv['APP_APK_NAME'])
}

# -----------------------------------------------------------------------------
# 4. adb 安装 / 启动 / uiautomator 抽查
# -----------------------------------------------------------------------------
if ($Install -or $Dump) {
    Write-Section "adb"
    try {
        $script:Adb = Find-Adb
    } catch {
        Write-Fail $_.Exception.Message
        Show-Summary
    }
    Write-Ok "adb: $script:Adb"
    $script:AdbArgs = @()
    if (-not [string]::IsNullOrWhiteSpace($Serial)) {
        $script:AdbArgs = @('-s', $Serial)
        Write-Info "device: $Serial"
    } else {
        Write-Info "device: (adb default; single device only)"
    }

    $ver = Invoke-Adb -AdbArgList @('version')
    if ($ver.Rc -ne 0) {
        Write-Fail "adb version failed: $($ver.Output)"
        Show-Summary
    }
    Write-Ok ("adb version: " + (($ver.Output -split "`r?`n")[0]))

    if ($Install) {
        if (-not (Test-Path $script:ApkPath)) {
            Write-Fail "APK missing: $script:ApkPath (run with -Build or build it first)"
            Show-Summary
        }
        Write-Info "adb install -r $script:ApkPath"
        $inst = Invoke-Adb -AdbArgList @('install', '-r', $script:ApkPath)
        if ($inst.Rc -ne 0 -or $inst.Output -notmatch 'Success') {
            Write-Fail ("adb install failed (exit {0}): {1}" -f $inst.Rc, $inst.Output)
            Show-Summary
        }
        Write-Ok "adb install"

        $stop = Invoke-Adb -AdbArgList @('shell', 'am', 'force-stop', $script:AppPkg)
        if ($stop.Rc -ne 0) { Write-Warn "am force-stop failed: $($stop.Output)" }
        $start = Invoke-Adb -AdbArgList @('shell', 'am', 'start', '-n', ($script:AppPkg + '/com.xinyuec.android.XGuiNativeActivity'))
        if ($start.Rc -ne 0) {
            Write-Fail ("am start failed (exit {0}): {1}" -f $start.Rc, $start.Output)
            Show-Summary
        }
        Write-Ok "am start"
    }

    if ($Dump) {
        Write-Section "uiautomator dump"
        if (-not [string]::IsNullOrWhiteSpace($AppArgs)) {
            $writeArgs = Invoke-Adb -AdbArgList @('shell', ('echo ' + $AppArgs + ' > /data/local/tmp/xapp_args.txt'))
            if ($writeArgs.Rc -ne 0) {
                Write-Fail "failed to write /data/local/tmp/xapp_args.txt: $($writeArgs.Output)"
                Show-Summary
            }
            Write-Ok "app args: $AppArgs"
        } else {
            $rmArgs = Invoke-Adb -AdbArgList @('shell', 'rm', '-f', '/data/local/tmp/xapp_args.txt')
            Write-Info "app args: (none; removed args file)"
        }

        $stop = Invoke-Adb -AdbArgList @('shell', 'am', 'force-stop', $script:AppPkg)
        if ($stop.Rc -ne 0) { Write-Warn "am force-stop failed: $($stop.Output)" }
        $start = Invoke-Adb -AdbArgList @('shell', 'am', 'start', '-n', ($script:AppPkg + '/com.xinyuec.android.XGuiNativeActivity'))
        if ($start.Rc -ne 0) {
            Write-Fail ("am start failed (exit {0}): {1}" -f $start.Rc, $start.Output)
            Show-Summary
        }
        Start-Sleep -Seconds 5
        $dump = $null
        for ($attempt = 0; $attempt -lt 3; $attempt++) {
            if ($attempt -gt 0) { Start-Sleep -Seconds 3 }
            $dump = Invoke-Adb -AdbArgList @('shell', 'uiautomator', 'dump', '/sdcard/window_dump.xml')
            if ($dump.Rc -eq 0) { break }
            Write-Warn ("uiautomator dump attempt {0} failed: {1}" -f ($attempt + 1), $dump.Output)
        }
        if (-not $dump -or $dump.Rc -ne 0) {
            Write-Fail "uiautomator dump failed after 3 attempts"
            Show-Summary
        }
        $localDump = Join-Path $script:LogDir 'window_dump.xml'
        $pull = Invoke-Adb -AdbArgList @('pull', '/sdcard/window_dump.xml', $localDump)
        if ($pull.Rc -ne 0) {
            Write-Fail ("adb pull dump failed (exit {0}): {1}" -f $pull.Rc, $pull.Output)
            Show-Summary
        }
        Write-Ok "dump: $localDump"

        try {
            [xml]$xml = Get-Content $localDump -Raw
        } catch {
            Write-Fail "uiautomator dump is not valid XML: $localDump ($($_.Exception.Message))"
            Show-Summary
        }
        $tabWidgets = @($xml.SelectNodes("//node[@class='android.widget.TabWidget']"))
        $tabChildren = @($xml.SelectNodes("//node[@class='android.widget.TabWidget']//node"))
        $selectedNodes = @($xml.SelectNodes("//node[@class='android.widget.TabWidget']//node[@selected='true']"))
        Write-Info ("UIA dump: TabWidget={0}, TabWidget children={1}, selected nodes={2}" -f $tabWidgets.Count, $tabChildren.Count, $selectedNodes.Count)
        $childTexts = @()
        foreach ($n in $tabChildren) {
            $t = $n.GetAttribute('text')
            if ($t) { $childTexts += $t }
        }
        if ($childTexts.Count -gt 0) { Write-Info ("tab texts: [{0}]" -f ($childTexts -join ", ")) }

        if ($tabWidgets.Count -lt 1) {
            Write-Fail "no android.widget.TabWidget node in dump (patch 04 not effective, or app did not reach the tab page)"
        } elseif ($tabChildren.Count -lt 1) {
            Write-Fail "TabWidget has zero child nodes (XAccessibleChildProvider child slots missing)"
        } elseif ($selectedNodes.Count -lt 1) {
            Write-Fail "no selected=true node in dump (selection state not exposed)"
        } else {
            Write-Ok "Android a11y tree contains TabWidget with tab children and selected state"
        }

        $logcatPath = Join-Path $script:LogDir 'android_logcat_XPad.txt'
        $logcat = Invoke-Adb -AdbArgList @('logcat', '-d', '-s', 'XPad')
        if ($logcat.Rc -ne 0) { Write-Warn "adb logcat failed: $($logcat.Output)" }
        $logcat.Output | Out-File -FilePath $logcatPath -Encoding UTF8
        if ($logcat.Output -match 'a11y snapshot') {
            Write-Ok "logcat XPad contains a11y snapshot diagnostics"
        } else {
            Write-Incomplete "logcat XPad has no 'a11y snapshot' line; verify the app started and the snapshot tick ran"
        }
        Write-Info "logcat: $logcatPath"
    }
}

# Android TalkBack walk-through is inherently interactive.
$script:ManualNote = "TalkBack walk-through (page tabs spoken, double-tap switches tab, selected follows) is manual; see RUNBOOK."
Write-Host ""
Write-Host "[MANUAL] $script:ManualNote" -ForegroundColor Yellow

Show-Summary
