@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
ml64 /nologo /c /Fobuild\host\ftp_switch.obj src\net\ftp_switch.asm || goto failed
cl /nologo /O1 /W4 /WX /Fobuild\host\ /Febuild\files_unit.exe /DHOST_TEST build\host\ftp_switch.obj ^
    src\net\tcpip.c tests\files_unit.c tests\terminal_unit.c tests\desktop_input.c ^
    src\desktop\desktop.c src\desktop\wm.c src\desktop\compositor.c src\graphics\cursor.c ^
    src\storage\fat32.c src\apps\editor.c src\apps\editor_ui.c src\apps\editor_file.c ^
    src\apps\explorer.c src\apps\terminal.c src\apps\ftp_ui.c src\desktop\menu.c ^
    src\desktop\button.c src\desktop\window.c src\graphics\graphics.c src\graphics\font.c ^
    src\core\physical_memory.c tests\ip_clock.c build\myos-tls.lib || goto failed
build\files_unit.exe %*
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
