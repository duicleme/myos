@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /O1 /W4 /Fobuild\host\ /Febuild\https_retry_test.exe tests\https_retry_test.c ^
    src\storage\fat32.c || goto failed
build\https_retry_test.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
