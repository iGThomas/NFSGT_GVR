@echo off
REM Build the NFS GT shim and launcher (32-bit, static CRT: the hosts are 2004 x86 programs).
REM   build\GVRInputRaw.dll   GtInputShim (forwards to GVRInputRaw_oem.dll + private registry)
REM   build\NfsgtLaunch.exe   launcher

setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars32.bat
if not exist "%VCVARS%" ( echo ERROR: vcvars32.bat not found at "%VCVARS%" & exit /b 1 )
call "%VCVARS%" >nul 2>&1
if errorlevel 1 ( echo ERROR: vcvars32 failed & exit /b 1 )

cd /d "%~dp0"
if not exist build mkdir build

cl /nologo /LD /MT /EHsc /O2 /W3 /Fo:build\ /Fd:build\ ^
   GtInputShim\GtInputShim.cpp GtInputShim\GtPad.cpp GtInputShim\GtInput.cpp GtInputShim\GtGuard.cpp GtInputShim\GtVideo.cpp GtInputShim\GtDiag.cpp GtInputShim\GtWheel.cpp GtInputShim\GtNet.cpp GtInputShim\GtSound.cpp GtInputShim\GtLobby.cpp GtInputShim\GtOnline.cpp GtInputShim\GtOverlay.cpp GtInputShim\GtRumble.cpp GvrPrivReg\GvrPrivReg.cpp /IGvrPrivReg ^
   /link /OUT:build\GVRInputRaw.dll /IMPLIB:build\GtInputShim.lib ^
   user32.lib gdi32.lib advapi32.lib hid.lib setupapi.lib vfw32.lib dinput8.lib dxguid.lib ws2_32.lib iphlpapi.lib
if errorlevel 1 ( echo BUILD FAILED: GVRInputRaw.dll & exit /b 1 )

cl /nologo /MT /EHsc /O2 /W3 /Fo:build\ /Fd:build\ NfsgtLaunch\NfsgtLaunch.cpp ^
   /link /SUBSYSTEM:WINDOWS /OUT:build\NfsgtLaunch.exe user32.lib advapi32.lib gdi32.lib
if errorlevel 1 ( echo BUILD FAILED: NfsgtLaunch.exe & exit /b 1 )

echo BUILD_OK
endlocal
