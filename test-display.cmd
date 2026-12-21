@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /O2 /Gy /Fobuild\host\ /Febuild\display353.exe tests\display353.c src\graphics\avc_commands.c src\media\avc_vld.c /link /opt:ref || goto failed
build\display353.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
