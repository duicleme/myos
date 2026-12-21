@echo off
if not exist build\app mkdir build\app
cl /nologo /TC /c /DEDITOR_APP /O1 /W4 /WX /GS- /Zl /Fobuild\app\ src\apps\editor.c app\main.c || exit /b 1
cl /nologo /TC /c /Od /GS- /Zl /Fobuild\app\runtime.obj src\core\runtime.c || exit /b 1
ml64 /nologo /c /Fobuild\app\entry.obj app\entry.asm || exit /b 1
link /nologo /nodefaultlib /machine:x64 /subsystem:native /entry:StartEditor /fixed:no /dynamicbase ^
    /Brepro /out:build\app\editor.exe build\app\entry.obj build\app\main.obj build\app\editor.obj ^
    build\app\runtime.obj || exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File app\pack.ps1 || exit /b 1
