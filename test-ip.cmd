@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /O1 /W4 /WX /Fobuild\host\ /Febuild\ip_test.exe tests\ip_test.c tests\ip_clock.c ^
    src\storage\fat32.c build\tls.obj build\bear.lib || goto failed
build\ip_test.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
