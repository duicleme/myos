@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /O1 /W4 /Fobuild\host\ /Febuild\elf_editor_layout_test.exe tests\elf_editor_layout_test.c || goto failed
build\elf_editor_layout_test.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
