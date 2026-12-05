# 在指定显示器上跑 GPU 基准（把窗口移过去再测）
# 用法: bench_on_display.ps1 -X <窗口左上X> -Y <Y> -Backend <software|gpu|vulkan> -Seconds <n> -Mode <inc|full>
param(
  [int]$X = -2048,
  [int]$Y = 0,
  [string]$Backend = "vulkan",
  [int]$Seconds = 8,
  [string]$Mode = "full",
  [string]$Root = "D:\code\CMake\XinYueC"
)

Add-Type @'
using System;
using System.Runtime.InteropServices;
public class Win {
  [DllImport("user32.dll", SetLastError=true)]
  public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hgt, uint flags);
  [DllImport("user32.dll")]
  public static extern bool ShowWindow(IntPtr h, int cmd);
}
'@

$exe = Join-Path $Root "bin\XGuiWindowDemo_Test.exe"
$args = @("--benchmark", "$Seconds", "--page", "4", "--tab", "20")
if ($Mode -eq "full") { $args += "--benchmark-full" }

$env:XGUI_RENDER_BACKEND = $Backend
$out = Join-Path $env:TEMP ("bench_" + $Backend + "_" + $X + ".txt")
$err = Join-Path $env:TEMP ("bench_" + $Backend + "_" + $X + ".err")

$p = Start-Process -FilePath $exe -ArgumentList $args -PassThru -NoNewWindow `
        -RedirectStandardOutput $out -RedirectStandardError $err

# 等窗口出现（最多 6s），然后移到目标显示器
$moved = $false
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Milliseconds 100
    $p.Refresh()
    if ($p.HasExited) { break }
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) {
        # SWP_NOSIZE(0x1) | SWP_NOZORDER(0x4) | SWP_NOACTIVATE(0x10)
        $ok = [Win]::SetWindowPos($p.MainWindowHandle, [IntPtr]::Zero, $X, $Y, 0, 0, 0x15)
        $moved = $ok
        break
    }
}
$p.WaitForExit()

$fps = ""
if (Test-Path $out) {
    $line = Select-String -Path $out -Pattern "benchmark mode=" | Select-Object -Last 1
    if ($line) { $fps = $line.Line }
}
Write-Output ("backend=" + $Backend + " target=(" + $X + "," + $Y + ") moved=" + $moved)
Write-Output $fps
