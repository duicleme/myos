@echo off
cl /nologo /TC /c /O1 /Gy- /GS- /Zl /W4 /WX /Fobuild\dusk.obj demo\dusk.c || exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File demo\pack.ps1 || exit /b 1
