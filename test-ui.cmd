@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
call test-wm.cmd || goto failed
cl /nologo /W4 /WX /O1 /GS- /Fobuild\host\ tests\ui_unit.c src\desktop\button.c src\desktop\menu.c ^
    src\desktop\window.c src\graphics\graphics.c src\graphics\font.c src\core\physical_memory.c ^
    /Febuild\ui_unit.exe || goto failed
build\ui_unit.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
