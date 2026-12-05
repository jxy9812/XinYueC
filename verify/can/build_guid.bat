@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d D:\code\CMake\XinYueC
cl /nologo /MDd /utf-8 verify\can\winusb_guid_probe.c setupapi.lib winusb.lib /Fe:out\build\x64-Debug\winusb_guid_probe.exe > verify\can\guid_compile.log 2>&1
if errorlevel 1 (type verify\can\guid_compile.log & exit /b 1)
echo BUILD OK
