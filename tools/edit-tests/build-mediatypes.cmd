@echo off
rem Builds and runs the file-type / playlist test:  tools\edit-tests\build-mediatypes.cmd
setlocal
cd /d "%~dp0..\.."
if defined VCINSTALLDIR goto :have_vc
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VS=%%i"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
:have_vc
if not exist build\edit-tests\mediatypes mkdir build\edit-tests\mediatypes
cl /nologo /utf-8 /O2 /MT /EHsc /std:c++17 /permissive- /W3 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS ^
  /Fobuild\edit-tests\mediatypes\ /Fdbuild\edit-tests\mediatypes\ ^
  src\util.cpp src\mediatypes.cpp tools\edit-tests\test_mediatypes.cpp ^
  /Fe:build\edit-tests\mediatypes\test_mediatypes.exe /link user32.lib shell32.lib advapi32.lib ole32.lib || exit /b 1
build\edit-tests\mediatypes\test_mediatypes.exe
