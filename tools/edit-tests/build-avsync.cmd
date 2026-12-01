@echo off
rem Builds the audio delay test harness:  tools\edit-tests\build-avsync.cmd   ->  build\edit-tests\avsync\test_avsync.exe
setlocal
cd /d "%~dp0..\.."
if defined VCINSTALLDIR goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:have_vc
if not exist build\edit-tests\avsync mkdir build\edit-tests\avsync
cl /nologo /utf-8 /O2 /MT /EHsc /std:c++17 /permissive- /W3 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS ^
  /Ithird_party\mpv\include /Fobuild\edit-tests\avsync\ /Fdbuild\edit-tests\avsync\ ^
  src\util.cpp src\settings.cpp src\mp4index.cpp src\mkvindex.cpp src\edit\common.cpp src\edit\ffrun.cpp src\edit\media.cpp ^
  src\edit\segio.cpp src\edit\avsync.cpp tools\edit-tests\test_avsync.cpp ^
  /Fe:build\edit-tests\avsync\test_avsync.exe /link user32.lib shell32.lib advapi32.lib ole32.lib || exit /b 1
echo Built build\edit-tests\avsync\test_avsync.exe
