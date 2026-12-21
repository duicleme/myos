@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /W4 /WX /O1 /GS- /Fobuild\host\ tests\wm_unit.c src\desktop\wm.c src\desktop\window.c ^
    src\desktop\compositor.c src\graphics\cursor.c src\graphics\graphics.c src\graphics\font.c ^
    src\core\physical_memory.c /Febuild\wm_unit.exe || goto failed
build\wm_unit.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
