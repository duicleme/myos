@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
ml64 /nologo /c /Fobuild\host\ftp_switch.obj src\net\ftp_switch.asm || goto failed
cl /nologo /O1 /W4 /Fobuild\host\ /Febuild\ftp_test.exe tests\ftp_test.c build\host\ftp_switch.obj ^
    src\storage\fat32.c src\apps\ftp_ui.c src\graphics\graphics.c src\graphics\font.c || goto failed
build\ftp_test.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
