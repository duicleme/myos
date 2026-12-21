@echo off
if not exist build\avc mkdir build\avc
cl /nologo /TC /c /O2 /Gy /Gw /W1 /GS- /Gs9999999 /wd4068 /Zl /DNDEBUG /Ithird_party\avc /FIport.h ^
    /Fobuild\avc\ third_party\avc\*.c || exit /b 1
lib /nologo /out:build\avc.lib build\avc\*.obj || exit /b 1
