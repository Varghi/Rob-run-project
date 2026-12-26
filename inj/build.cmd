@echo off
setlocal
pushd "%~dp0.."
if not exist "out" mkdir "out"

set "COMMON=/nologo /std:c++20 /O2 /W4 /EHsc /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS"

echo [1/3] injector
cl %COMMON% /Fe:"out\injector.exe" /Fo:"out\\" inj\injector.cpp user32.lib
if errorlevel 1 goto fail

echo [2/3] payload
cl /nologo /std:c++20 /O2 /W4 /Oi- /GS- /GR- /EHs-c- /DUNICODE /D_UNICODE /LD ^
    /Fe:"out\robrun_payload.dll" /Fo:"out\\" inj\rb_payload.cpp ^
    /link /NODEFAULTLIB /ENTRY:RBEntry /SUBSYSTEM:WINDOWS /INCREMENTAL:NO ^
    /DYNAMICBASE /NXCOMPAT kernel32.lib user32.lib
if errorlevel 1 goto fail

echo [3/3] client
cl %COMMON% /Fe:"out\robrun_client.exe" /Fo:"out\\" ^
    user\client.cpp user\snapshot.cpp user\overlay.cpp user\proc.cpp src\config.cpp ^
    user32.lib gdi32.lib
if errorlevel 1 goto fail

echo [+] built out\injector.exe out\robrun_payload.dll out\robrun_client.exe
popd
exit /b 0

:fail
echo [-] build failed
popd
exit /b 1
