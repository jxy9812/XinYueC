@echo off
rem ======================================================================
rem CANopen 真机联调探针编译脚本（仿 build_probe.bat / compile.rsp 套路；
rem MSVC 经 vcvars64；INC 复用 compile.rsp 全集并追加 CanOpen 新目录）。
rem 用法：build_xcanopen_probe.bat [接口名]
rem   可传接口名给探针 argv（如 vcan0 / can0 / gs_usb 序号），不传则探针
rem   内部依次探测 vcan0/can0。
rem ======================================================================
call "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d D:\code\CMake\XinYueC

set BUILD=out\build\x64-Debug
set IFNAME=%1
rem 追加目录：CanOpen（协议栈头）——compile.rsp 已含 XCore 全叶目录与
rem Src\Industry\XCan（XCanBusDevice/XCanBusFrame），仅缺新建的 CanOpen。
set EXTRA_INC=-I"D:\code\CMake\XinYueC\Src\Industry\CanOpen"

echo [1/2] compile xcanopen_hw_probe.c ...
cl @verify\can\compile.rsp %EXTRA_INC% -c verify\can\xcanopen_hw_probe.c -Fo"%BUILD%\xcanopen_hw_probe.obj" > verify\can\compile.log 2>&1
if errorlevel 1 (type verify\can\compile.log & exit /b 1)

echo [2/2] link xcanopen_hw_probe.exe ...
link /nologo /DEBUG ^
  "%BUILD%\xcanopen_hw_probe.obj" ^
  "%BUILD%\Drive\XinYueCSd.lib" ^
  "%BUILD%\Src\XCore\XinYueCored.lib" ^
  "%BUILD%\Src\Industry\XinYueIndustryd.lib" ^
  "%BUILD%\Src\XGui\XinYueGuid.lib" ^
  "%BUILD%\HighSpeedFilter\XHsfServerIoLibd.lib" ^
  "%BUILD%\Library\mbedtls\mbedtlsd.lib" ^
  "%BUILD%\Library\lwip\lwipd.lib" ^
  "%BUILD%\Library\zlib\zlibd.lib" ^
  "%BUILD%\Library\Fatfs\fatfsd.lib" ^
  "%BUILD%\Library\pcre2\pcre2d.lib" ^
  "%BUILD%\Library\sqlite\sqlited.lib" ^
  "%BUILD%\Library\freetype\freetyped.lib" ^
  "%BUILD%\Library\xxHash\xxhashd.lib" ^
  "%CD%\Tools\windows\vulkan\importlib\x64-msvc\vulkan-1.lib" ^
  advapi32.lib user32.lib gdi32.lib opengl32.lib imm32.lib shell32.lib ole32.lib uiautomationcore.lib setupapi.lib winusb.lib cfgmgr32.lib hid.lib wlanapi.lib ^
  /OUT:"%BUILD%\xcanopen_hw_probe.exe" > verify\can\link.log 2>&1
if errorlevel 1 (type verify\can\link.log & exit /b 2)

echo BUILD OK: %BUILD%\xcanopen_hw_probe.exe
rem 运行示例（真机联调；接口名/位速率/回环/从站节点透传探针 argv）：
rem   %BUILD%\xcanopen_hw_probe.exe -i %IFNAME% -r 500000 -l          （M1~M4）
rem   %BUILD%\xcanopen_hw_probe.exe -i %IFNAME% -r 500000 -n -s 5     （M1~M5，实物模块）
exit /b 0
