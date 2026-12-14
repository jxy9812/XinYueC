# =============================================================================
# Windows 四项 patch 一键检查/应用/构建/定向测试脚本（2026-12-12 批次）
# -----------------------------------------------------------------------------
# 对应任务：
#   01-dynamic-dst.patch       Windows 动态 DST（XTimeZone / XDateTimeEdit）
#   02-per-tab-uia.patch       win32 UIA per-tab 子 provider（+ oleaut32）
#   03-gdi-fixed-pitch.patch   GDI 等宽位硬化 + Windows 验收用例
#   04-android-per-tab.patch   Android child provider / childIndex
#
# 行为：
#   缺省只做 dry-run：对四份 patch 逐个 git apply --check，不改工作树。
#   -Apply   应用尚未应用的 patch（先全部预检，冲突则不落盘；中途失败自动回滚）
#   -Build   走 vcvars64.bat + CMake/Ninja 构建（缺省全量重建 XinYueC_Static
#            与 XGuiWindowDemo_Test；-Incremental 跳过删除 .obj）
#   -Test    跑 Windows 侧定向 qt-align 用例（XTimeZone/XDateTimeEdit/
#            XFontComboBox/XTabBar per-tab 无障碍）；-UiaSmoke 追加真实 UIA 树检查
#
# 纪律：
#   - 纯 PowerShell + cmd，不假设 Git Bash；不调用任何 Linux 命令。
#   - 所有 patch 路径相对仓库根解析。
#   - 失败即非零退出；退出码 0=通过，1=硬失败，2=自动化检查不完整（需人工）。
#
# 用法（在仓库根或任意目录）：
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test
#   powershell -ExecutionPolicy Bypass -File docs\windows-batch-20261212\apply_and_check.ps1 -Apply -Build -Test -UiaSmoke
# =============================================================================
param(
    [string]$RepoRoot = "",
    [switch]$Apply,
    [switch]$Build,
    [switch]$Test,
    [switch]$UiaSmoke,
    [string]$BuildDir = "",
    [string]$VcVarsPath = "",
    [switch]$Incremental,
    [switch]$SkipDemoBuild
)

$ErrorActionPreference = 'Continue'

$script:HardFailCount = 0
$script:IncompleteCount = 0
$script:WarnCount = 0
$script:PatchStatus = @{}
$script:TestResults = @()
$script:BuildStatus = @{}
$script:UiaStatus = ""
$script:LogDir = ""
$script:ManualNeeded = @()
$script:PatchDefs = @()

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
    Write-Host " Windows batch summary" -ForegroundColor Cyan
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

    Write-Host "Build:"
    if ($script:BuildStatus.Count -eq 0) {
        Write-Host "  (not requested)"
    } else {
        foreach ($k in $script:BuildStatus.Keys) {
            Write-Host ("  {0}: {1}" -f $k, $script:BuildStatus[$k])
        }
    }

    Write-Host "Targeted tests:"
    if ($script:TestResults.Count -eq 0) {
        Write-Host "  (not requested)"
    } else {
        foreach ($r in $script:TestResults) {
            Write-Host ("  {0}: {1}" -f $r.Name, $r.Status)
            if ($r.Summary) { Write-Host ("      {0}" -f $r.Summary) }
            if ($r.Skips -gt 0) { Write-Host ("      [skip] lines: {0}" -f $r.Skips) }
        }
    }

    if ($script:UiaStatus) {
        Write-Host "UIA smoke:"
        Write-Host ("  {0}" -f $script:UiaStatus)
    }

    $manualItems = @($script:ManualNeeded)
    if ($manualItems.Count -gt 0) {
        Write-Host "Manual acceptance still required:"
        foreach ($m in $manualItems) {
            Write-Host ("  - {0}" -f $m)
        }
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
    Write-Host ("RESULT: PASS (automated checks only; {0} warning(s); see RUNBOOK for real-machine acceptance)" -f $script:WarnCount) -ForegroundColor Green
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
            ForwardRc = 0
            ReverseRc = 1
            Detail = "apply-check OK (not applied)"
        }
    }

    $reverseOut = (& git -C $script:RepoRoot -c core.autocrlf=input apply --check --reverse -- $RelPath 2>&1 | Out-String).Trim()
    $reverseRc = $LASTEXITCODE
    if ($reverseRc -eq 0) {
        return [pscustomobject]@{
            State = "AlreadyApplied"
            ForwardRc = $forwardRc
            ReverseRc = 0
            Detail = "reverse-check OK (already applied)"
        }
    }

    return [pscustomobject]@{
        State = "Conflict"
        ForwardRc = $forwardRc
        ReverseRc = $reverseRc
        Detail = "neither forward nor reverse apply-check passes: " + $forwardOut
    }
}

function Find-VcVars {
    if (-not [string]::IsNullOrWhiteSpace($VcVarsPath)) {
        if (Test-Path $VcVarsPath) { return (Resolve-Path $VcVarsPath).Path }
        throw "VcVarsPath does not exist: $VcVarsPath"
    }

    $vswhereCandidates = @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe",
        "$env:ProgramFiles\Microsoft Visual Studio\Installer\vswhere.exe"
    )
    foreach ($vswhere in $vswhereCandidates) {
        if (-not (Test-Path $vswhere)) { continue }
        $install = (& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>&1 | Select-Object -First 1)
        if ($install) {
            $install = ("$install").Trim()
            $vcvars = Join-Path $install "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vcvars) { return (Resolve-Path $vcvars).Path }
        }
    }

    $fallbacks = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "D:\Program Files\Microsoft Visual Studio\2022\Preview\VC\Auxiliary\Build\vcvars64.bat"
    )
    foreach ($p in $fallbacks) {
        if (Test-Path $p) { return (Resolve-Path $p).Path }
    }
    throw "vcvars64.bat not found (vswhere and known fallbacks both missed). Pass -VcVarsPath <path>."
}

function Import-VcEnvironment {
    param([string]$VcVars)

    $cmdLine = 'call "' + $VcVars + '" >nul 2>&1 && set'
    $envLines = (& cmd.exe /d /c $cmdLine 2>&1 | ForEach-Object { "$_" })
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        throw "vcvars64.bat failed (cmd exit $rc): $VcVars"
    }
    foreach ($line in $envLines) {
        if ($line -match '^([^=]+)=(.*)$') {
            $name = $matches[1]
            $value = $matches[2]
            Set-Item -Path ("env:" + $name) -Value $value
        }
    }
    $clPath = (& where.exe cl.exe 2>$null)
    if (-not $clPath) {
        throw "MSVC cl.exe is still not on PATH after importing vcvars64 environment."
    }
    Write-Ok "VC environment imported: $VcVars"
}

function Find-CMake {
    $where = (& where.exe cmake.exe 2>$null)
    if ($LASTEXITCODE -eq 0 -and $where) { return @($where)[0] }
    $vsRoot = $script:VcVars -replace '\\VC\\Auxiliary\\Build\\vcvars64.bat$', ''
    $candidates = @(
        (Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"),
        "$env:ProgramFiles\CMake\bin\cmake.exe",
        "${env:ProgramFiles(x86)}\CMake\bin\cmake.exe"
    )
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    throw "cmake.exe not found (PATH and VS-bundled locations both missed)."
}

function Find-Ninja {
    $where = (& where.exe ninja.exe 2>$null)
    if ($LASTEXITCODE -eq 0 -and $where) { return @($where)[0] }
    $vsRoot = $script:VcVars -replace '\\VC\\Auxiliary\\Build\\vcvars64.bat$', ''
    $candidates = @(
        (Join-Path $vsRoot "Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"),
        "$env:ProgramFiles\CMake\bin\ninja.exe"
    )
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    throw "ninja.exe not found (PATH and VS-bundled locations both missed)."
}

function Assert-BinaryFresh {
    param(
        [string]$ExePath,
        [string]$Label
    )
    if (-not (Test-Path $ExePath)) {
        Write-Fail "$Label missing: $ExePath"
        return $false
    }
    $inputs = @()
    foreach ($def in $script:PatchDefs) {
        foreach ($rel in $def.Files) {
            $full = Join-Path $script:RepoRoot $rel
            if (Test-Path $full) { $inputs += (Get-Item $full) }
        }
    }
    $mainC = Join-Path $script:RepoRoot 'main.c'
    if (Test-Path $mainC) { $inputs += (Get-Item $mainC) }
    if ($inputs.Count -gt 0) {
        $newest = ($inputs | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1)
        $exeItem = Get-Item $ExePath
        if ($exeItem.LastWriteTimeUtc -lt $newest.LastWriteTimeUtc) {
            Write-Fail ("{0} is older than {1}; run with -Build (full rebuild) before testing." -f $Label, $newest.FullName)
            return $false
        }
    }
    Write-Ok "$Label is newer than batch-touched sources: $ExePath"
    return $true
}

function Get-CacheGenerator {
    param([string]$CachePath)
    if (-not (Test-Path $CachePath)) { return "" }
    $line = (Select-String -Path $CachePath -Pattern '^CMAKE_GENERATOR:INTERNAL=' | Select-Object -First 1)
    if (-not $line) { return "" }
    return ($line.Line -replace '^CMAKE_GENERATOR:INTERNAL=', '').Trim()
}

function Invoke-BuildTarget {
    param(
        [string]$CMakeExe,
        [string]$Dir,
        [string]$Target,
        [string]$LogPath
    )
    Write-Info "cmake --build $Dir --target $Target"
    $output = (& $CMakeExe --build $Dir --target $Target --config Debug 2>&1 | Tee-Object -FilePath $LogPath)
    $rc = $LASTEXITCODE
    if ($rc -ne 0) {
        Write-Fail "build target $Target failed (exit $rc); log: $LogPath"
        $script:BuildStatus[$Target] = "FAIL"
        return $false
    }
    Write-Ok "build target $Target"
    $script:BuildStatus[$Target] = "PASS"
    return $true
}

function Invoke-TestCase {
    param(
        [string]$Exe,
        [string]$Name,
        [string]$Filter
    )
    $safe = $Name -replace '[^A-Za-z0-9_.-]', '_'
    $log = Join-Path $script:LogDir ("test_" + $safe + ".log")
    Write-Info "test: --filter=$Filter (log: $log)"
    $output = (& $Exe --test qt-align --filter=$Filter --log=$log 2>&1 | Out-String)
    $rc = $LASTEXITCODE

    $summary = ""
    $skips = 0
    if (Test-Path $log) {
        $summaryLine = (Select-String -Path $log -Pattern 'Qt6.8 对齐测试汇总' -ErrorAction SilentlyContinue | Select-Object -Last 1)
        if ($summaryLine) { $summary = $summaryLine.Line.Trim() }
        $skipMatches = @(Select-String -Path $log -Pattern '[skip]' -SimpleMatch -ErrorAction SilentlyContinue)
        $skips = $skipMatches.Count
    }

    $status = "PASS"
    if ($rc -ne 0) { $status = "FAIL" }
    if (-not (Test-Path $log)) { $status = "FAIL"; $summary = "log file missing" }

    $script:TestResults += [pscustomobject]@{
        Name = $Name
        Filter = $Filter
        Rc = $rc
        Status = $status
        Summary = $summary
        Skips = $skips
        Log = $log
    }

    if ($status -eq "FAIL") {
        Write-Fail "test $Name failed (exit $rc); log: $log"
    } else {
        Write-Ok "test $Name ($summary)"
    }

    if ($Name -eq "XTimeZone") {
        $assertCount = 0
        if ($summary -match '断言 (\d+)') { $assertCount = [int]$matches[1] }
        if ($assertCount -gt 0 -and $assertCount -lt 400) {
            Write-Warn ("XTimeZone ran only {0} assertions (Linux baseline is 560); the IANA/DST sections were conditionally skipped on this machine. Dynamic DST still requires the manual probe in RUNBOOK." -f $assertCount)
        }
    }

    if ($Name -eq "XFontComboBox") {
        $gdiLines = @(Select-String -Path $log -Pattern 'windowsGdiFixedPitchMetadata' -ErrorAction SilentlyContinue)
        $gdiOkLines = @($gdiLines | Where-Object { $_.Line -match '\[ OK \]' })
        if ($gdiLines.Count -eq 0 -or $gdiOkLines.Count -eq 0) {
            Write-Fail "Windows-only case windowsGdiFixedPitchMetadata did not run successfully; patch 03 acceptance is incomplete."
        } else {
            # 该用例在“候选族一个都没有”时走 XQ_CHECK_MSG(true, "[skip]...") 后
            # 立即 return；通过的 true 断言不打印 [skip]，日志里只有 1 项断言。
            # 正常路径至少有已知等宽/比例对拍 + 不存在族/NULL/空串 + 过滤筛等
            # 8 项以上，故用断言数区分“真跑了”和“环境跳过”。
            $gdiAssertions = 0
            if ($gdiOkLines[0].Line -match '（(\d+) 项断言') {
                $gdiAssertions = [int]$matches[1]
            }
            if ($gdiAssertions -lt 4) {
                Write-Incomplete ("windowsGdiFixedPitchMetadata appears skipped (only {0} assertion(s)); no candidate Windows font family installed. Record installed families and re-run." -f $gdiAssertions)
            } else {
                Write-Ok ("windowsGdiFixedPitchMetadata executed ({0} assertions)" -f $gdiAssertions)
            }
        }
    }
}

function Invoke-UiaSmokeTest {
    param([string]$DemoExe)

    if (-not (Test-Path $DemoExe)) {
        Write-Fail "UIA smoke requested but demo exe is missing: $DemoExe (build XGuiWindowDemo_Test or omit -SkipDemoBuild)"
        return
    }

    Write-Info "UIA smoke: launching $DemoExe --page 4 --tab 1"
    $proc = $null
    try {
        Add-Type -AssemblyName UIAutomationClient
        Add-Type -AssemblyName UIAutomationTypes
        $proc = Start-Process -FilePath $DemoExe -ArgumentList '--page','4','--tab','1' -WorkingDirectory $script:RepoRoot -PassThru
        Start-Sleep -Seconds 6

        $root = [System.Windows.Automation.AutomationElement]::RootElement
        $pidCond = New-Object -TypeName System.Windows.Automation.PropertyCondition -ArgumentList @(
            [System.Windows.Automation.AutomationElement]::ProcessIdProperty, $proc.Id)
        $tabCond = New-Object -TypeName System.Windows.Automation.PropertyCondition -ArgumentList @(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::Tab)
        $itemCond = New-Object -TypeName System.Windows.Automation.PropertyCondition -ArgumentList @(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::TabItem)

        $win = $null
        $wins = $root.FindAll([System.Windows.Automation.TreeScope]::Children, $pidCond)
        for ($wi = 0; $wi -lt $wins.Count; $wi++) {
            $candidate = $wins.Item($wi)
            if ($candidate.FindAll([System.Windows.Automation.TreeScope]::Descendants, $tabCond).Count -gt 0) {
                $win = $candidate
                break
            }
            if ($null -eq $win) { $win = $candidate }
        }
        if ($null -eq $win) {
            $win = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $pidCond)
        }
        if ($null -eq $win) {
            Write-Fail "UIA smoke: window for PID $($proc.Id) not found"
            $script:UiaStatus = "FAIL (window not found)"
            return
        }

        $tabs = $win.FindAll([System.Windows.Automation.TreeScope]::Descendants, $tabCond)
        $items = $win.FindAll([System.Windows.Automation.TreeScope]::Descendants, $itemCond)
        $tabCount = $tabs.Count
        $itemCount = $items.Count
        $selected = 0
        $names = @()
        for ($i = 0; $i -lt $itemCount; $i++) {
            $el = $items.Item($i)
            $name = $el.Current.Name
            $names += $name
            try {
                $pat = $el.GetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern)
                if ($pat.Current.IsSelected) { $selected++ }
            } catch {
                # SelectionItem pattern is optional; absence is not fatal here.
            }
        }
        Write-Info ("UIA tree: Tab={0}, TabItem={1}, selected={2}, names=[{3}]" -f $tabCount, $itemCount, $selected, ($names -join ", "))

        if ($tabCount -lt 1 -or $itemCount -lt 1) {
            Write-Fail "UIA smoke: no Tab/TabItem in UIA tree (per-tab provider patch not effective?)"
            $script:UiaStatus = "FAIL (Tab=$tabCount, TabItem=$itemCount)"
        } elseif ($selected -lt 1) {
            Write-Fail "UIA smoke: no TabItem reported IsSelected=true"
            $script:UiaStatus = "FAIL (Tab=$tabCount, TabItem=$itemCount, selected=0)"
        } else {
            Write-Ok "UIA smoke: Tab=$tabCount, TabItem=$itemCount, selected=$selected"
            $script:UiaStatus = "PASS (Tab=$tabCount, TabItem=$itemCount, selected=$selected)"
        }
    } catch {
        Write-Fail "UIA smoke exception: $($_.Exception.Message)"
        $script:UiaStatus = "FAIL (exception)"
    } finally {
        if ($proc -and -not $proc.HasExited) {
            try {
                $proc.Kill()
                $proc.WaitForExit(3000) | Out-Null
            } catch {
                # Process may have exited between the check and Kill().
            }
        }
    }
}

# -----------------------------------------------------------------------------
# 0. 参数与仓库根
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
$script:LogDir = Join-Path $script:RepoRoot 'out\windows-batch-20261212'
New-Item -ItemType Directory -Path $script:LogDir -Force | Out-Null

$script:PatchDefs = @(
    [pscustomobject]@{
        Id = "01"
        File = "docs/windows-batch-20261212/01-dynamic-dst.patch"
        Title = "Windows dynamic DST"
        Files = @(
            "Src/XCore/XCode/XDateTime/XTimeZone.c",
            "Src/XCore/XCode/XDateTime/XTimeZone.h",
            "Src/XGui/Widget/XDateTimeEdit.h"
        )
    },
    [pscustomobject]@{
        Id = "02"
        File = "docs/windows-batch-20261212/02-per-tab-uia.patch"
        Title = "win32 per-tab UIA"
        Files = @(
            "Drive/windows/Graphics/XPlatformAccessibility_win32.c",
            "Drive/windows/Graphics/XPlatformNativeWindow_win32.c",
            "CMakeLists.txt"
        )
    },
    [pscustomobject]@{
        Id = "03"
        File = "docs/windows-batch-20261212/03-gdi-fixed-pitch.patch"
        Title = "GDI fixed-pitch"
        Files = @(
            "Src/XGui/Platform/XPlatformFontDatabase.c",
            "Test/QtAlign/XFontComboBoxAlignTest.c"
        )
    },
    [pscustomobject]@{
        Id = "04"
        File = "docs/windows-batch-20261212/04-android-per-tab.patch"
        Title = "Android per-tab a11y"
        Files = @(
            "Drive/Android/Graphics/XAndroidA11yNodes.h",
            "Drive/Android/Graphics/XPlatformAccessibility_android.c",
            "Drive/Android/Graphics/XPlatformAccessibilityJNI_android.c",
            "Drive/Android/java/com/XGuiA11yBridge.java",
            "Drive/Android/java/com/XGuiA11yHost.java"
        )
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
# 1. 四份 patch 预检（全部通过才允许应用）
# -----------------------------------------------------------------------------
Write-Section "Patch preflight"
$hasConflict = $false
foreach ($def in $script:PatchDefs) {
    $st = Get-PatchCheck $def.File
    $script:PatchStatus[$def.Id] = $st.Detail
    if ($st.State -eq "ForwardOK") {
        Write-Ok ("{0} {1}: {2}" -f $def.Id, $def.Title, $st.Detail)
    } elseif ($st.State -eq "AlreadyApplied") {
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

# -----------------------------------------------------------------------------
# 2. 可选应用（事务式：中途失败回滚本次已应用的 patch）
# -----------------------------------------------------------------------------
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

    # 应用后复核：四份都应能 reverse-check（说明工作树与补丁内容一致）。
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
    Write-Info "No -Apply: working tree is unchanged. Use -Apply to apply the four patches."
}

if ($Build -or $Test -or $UiaSmoke) {
    $notApplied = @()
    foreach ($def in $script:PatchDefs) {
        $st = Get-PatchCheck $def.File
        if ($st.State -ne "AlreadyApplied") { $notApplied += $def.Id }
    }
    if ($notApplied.Count -gt 0) {
        Write-Fail ("Build/Test requires all patches applied, but these are not applied: {0}. Re-run with -Apply." -f ($notApplied -join ", "))
        Show-Summary
    }
    Write-Ok "All four patches are applied in the working tree"
}

# -----------------------------------------------------------------------------
# 3. 可选构建（vcvars64 -> CMake -> target(s)）
# -----------------------------------------------------------------------------
if ($Build) {
    Write-Section "MSVC build"
    try {
        $script:VcVars = Find-VcVars
        Import-VcEnvironment $script:VcVars
    } catch {
        Write-Fail $_.Exception.Message
        Show-Summary
    }
    try {
        $cmakeExe = Find-CMake
        Write-Ok "cmake: $cmakeExe"
    } catch {
        Write-Fail $_.Exception.Message
        Show-Summary
    }

    $buildDirectory = if ([string]::IsNullOrWhiteSpace($BuildDir)) {
        Join-Path $script:RepoRoot 'out\build\x64-Debug'
    } else {
        Resolve-UnderRepo $BuildDir
    }
    Write-Info "BuildDir: $buildDirectory"

    $cachePath = Join-Path $buildDirectory 'CMakeCache.txt'
    if (-not (Test-Path $cachePath)) {
        try {
            $ninjaExe = Find-Ninja
            Write-Ok "ninja: $ninjaExe"
        } catch {
            Write-Fail $_.Exception.Message
            Show-Summary
        }
        Write-Info "Configure fresh build tree (Ninja)"
        $configureLog = Join-Path $script:LogDir 'configure.log'
        $out = (& $cmakeExe -S $script:RepoRoot -B $buildDirectory -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninjaExe" -DCMAKE_BUILD_TYPE=Debug 2>&1 | Tee-Object -FilePath $configureLog)
        $rc = $LASTEXITCODE
        if ($rc -ne 0) {
            Write-Fail "cmake configure failed (exit $rc); log: $configureLog"
            Show-Summary
        }
        Write-Ok "cmake configure"
    } else {
        $generator = Get-CacheGenerator $cachePath
        Write-Info "Existing build tree generator: $generator"
        if ([string]::IsNullOrWhiteSpace($generator)) {
            Write-Fail "CMakeCache.txt exists but CMAKE_GENERATOR could not be read: $cachePath"
            Show-Summary
        }
        Write-Info "Re-run cmake configure (picks up patched CMakeLists.txt)"
        $configureLog = Join-Path $script:LogDir 'configure.log'
        $out = (& $cmakeExe -S $script:RepoRoot -B $buildDirectory 2>&1 | Tee-Object -FilePath $configureLog)
        $rc = $LASTEXITCODE
        if ($rc -ne 0) {
            Write-Fail "cmake configure failed (exit $rc); log: $configureLog"
            Show-Summary
        }
        Write-Ok "cmake configure"
    }

    if (-not $Incremental) {
        $objFiles = @(Get-ChildItem -Path $buildDirectory -Recurse -Filter '*.obj' -File -ErrorAction SilentlyContinue)
        if ($objFiles.Count -gt 0) {
            Write-Info ("Full rebuild: deleting {0} stale .obj files (public headers changed; ninja has no header deps)" -f $objFiles.Count)
            $objFiles | Remove-Item -Force -ErrorAction SilentlyContinue
        } else {
            Write-Info "Full rebuild: no .obj files to delete"
        }
    } else {
        Write-Warn "Incremental build requested (-Incremental). Patch 01 changes public headers; stale objects can produce layout/behavior mismatch. Use full rebuild for acceptance."
    }

    $targets = @('XinYueC_Static')
    if (-not $SkipDemoBuild) { $targets += 'XGuiWindowDemo_Test' }
    foreach ($target in $targets) {
        $log = Join-Path $script:LogDir ("build_" + $target + ".log")
        Invoke-BuildTarget -CMakeExe $cmakeExe -Dir $buildDirectory -Target $target -LogPath $log | Out-Null
    }

    $staticExe = Join-Path $script:RepoRoot 'bin\XinYueC_Static.exe'
    if (-not (Test-Path $staticExe)) {
        Write-Fail "build finished but $staticExe is missing"
    } else {
        Write-Ok "test host: $staticExe"
    }
    $demoExe = Join-Path $script:RepoRoot 'bin\XGuiWindowDemo_Test.exe'
    if (-not $SkipDemoBuild) {
        if (-not (Test-Path $demoExe)) {
            Write-Fail "build finished but $demoExe is missing"
        } else {
            Write-Ok "UIA host: $demoExe"
        }
    }

    if ($script:HardFailCount -gt 0) {
        Write-Warn "Build had failures; skipping targeted tests and UIA smoke."
        Show-Summary
    }
}

# -----------------------------------------------------------------------------
# 4. 可选定向测试 + 源码/链接静态检查
# -----------------------------------------------------------------------------
if ($Test) {
    Write-Section "Targeted qt-align tests"
    $staticExe = Join-Path $script:RepoRoot 'bin\XinYueC_Static.exe'
    if (-not (Test-Path $staticExe)) {
        Write-Fail "test host missing: $staticExe (run with -Build first)"
        Show-Summary
    }
    if (-not (Assert-BinaryFresh -ExePath $staticExe -Label 'test host')) {
        Show-Summary
    }

    Push-Location $script:RepoRoot
    try {
        Invoke-TestCase -Exe $staticExe -Name 'XTimeZone' -Filter 'XTimeZone'
        Invoke-TestCase -Exe $staticExe -Name 'XDateTimeEdit' -Filter 'XDateTimeEdit'
        Invoke-TestCase -Exe $staticExe -Name 'XFontComboBox' -Filter 'XFontComboBox'
        Invoke-TestCase -Exe $staticExe -Name 'XTabBar-accessible' -Filter 'XTabBar.accessibleTabNamePerTabEvents'
    } finally {
        Pop-Location
    }

    # Patch 02 source markers (UIA fragment root / WM_GETOBJECT).
    $a11ySource = Join-Path $script:RepoRoot 'Drive\windows\Graphics\XPlatformAccessibility_win32.c'
    $nativeSource = Join-Path $script:RepoRoot 'Drive\windows\Graphics\XPlatformNativeWindow_win32.c'
    $a11yText = if (Test-Path $a11ySource) { Get-Content $a11ySource -Raw } else { "" }
    $nativeText = if (Test-Path $nativeSource) { Get-Content $nativeSource -Raw } else { "" }
    if ($a11yText -match 'IRawElementProviderFragmentRoot' -and
        $a11yText -match 'UiaReturnRawElementProvider') {
        Write-Ok "patch 02 markers present in XPlatformAccessibility_win32.c"
    } else {
        Write-Fail "patch 02 markers missing in XPlatformAccessibility_win32.c"
    }
    if ($nativeText -match 'WM_GETOBJECT' -and
        $nativeText -match 'XPlatformAccessibilityWin32_handleGetObject') {
        Write-Ok "patch 02 WM_GETOBJECT hook present in XPlatformNativeWindow_win32.c"
    } else {
        Write-Fail "patch 02 WM_GETOBJECT hook missing in XPlatformNativeWindow_win32.c"
    }

    $dumpbinWhere = (& where.exe dumpbin.exe 2>$null)
    $dumpbin = if ($LASTEXITCODE -eq 0 -and $dumpbinWhere) { @($dumpbinWhere)[0] } else { $null }
    if ($dumpbin) {
        $deps = (& $dumpbin /dependents $staticExe 2>&1 | Out-String)
        if ($deps -match 'OLEAUT32\.dll') {
            Write-Ok "oleaut32 import present in $staticExe"
        } else {
            Write-Warn "oleaut32 was not observed in dumpbin /dependents; patch 02 link check needs manual review (UIA VARIANT/BSTR path)."
        }
    } else {
        Write-Warn "dumpbin.exe not on PATH; skipped oleaut32 import check"
    }

    $manual = @(
        "Patch 01 dynamic DST: existing qt-align cases skip the Windows backend on machines without /usr/share/zoneinfo; run the tzutil + Qt 6.8 probe checklist in RUNBOOK.",
        "Patch 02 UIA: run Accessibility Insights/inspect.exe + Narrator on bin\XGuiWindowDemo_Test.exe --page 4 (or use -UiaSmoke for the automated tree check).",
        "Patch 03 GDI: compare QFontDatabase::isFixedPitch per family with the Qt 6.8 probe in RUNBOOK and record actual installed families."
    )
    foreach ($m in $manual) { $script:ManualNeeded += $m }
}

if ($UiaSmoke) {
    Write-Section "UIA smoke"
    $demoExe = Join-Path $script:RepoRoot 'bin\XGuiWindowDemo_Test.exe'
    $demoFresh = $false
    if (Test-Path $demoExe) {
        $demoFresh = Assert-BinaryFresh -ExePath $demoExe -Label 'UIA host'
    }
    if ($demoFresh) {
        Invoke-UiaSmokeTest -DemoExe $demoExe
    } else {
        $script:UiaStatus = "FAIL (UIA host missing or stale)"
        if (Test-Path $demoExe) {
            Write-Fail "UIA smoke not run: UIA host is stale; rebuild XGuiWindowDemo_Test."
        } else {
            Write-Fail "UIA smoke not run: UIA host is missing ($demoExe); run with -Build."
        }
    }
}

# If only dry-run/apply was requested, still record that manual acceptance is pending.
if (-not $Test -and -not $UiaSmoke) {
    $script:ManualNeeded += "Real-machine DST/UIA/GDI acceptance has not been performed by this run."
}

Show-Summary
