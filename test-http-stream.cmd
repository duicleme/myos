@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /O1 /W4 /Fobuild\host\ /Febuild\http_stream_test.exe tests\http_stream_test.c ^
    src\storage\fat32.c || goto failed
build\http_stream_test.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
