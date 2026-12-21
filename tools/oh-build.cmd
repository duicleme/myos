@echo off
if not exist build\oh mkdir build\oh
setlocal
set C=third_party\oh\codec
cl /nologo /MP4 /c /w /O2 /Gy /Gw /GR- /GS- /Gs9999999 /Zl /DThreadCreate=AvThreadCreate /DNDEBUG ^
    /D_CRT_SECURE_NO_WARNINGS /I%C%\api /I%C%\api\wels /I%C%\common\inc /I%C%\decoder\core\inc ^
    /I%C%\decoder\plus\inc /Fobuild\oh\ %C%\common\src\*.cpp %C%\decoder\core\src\*.cpp ^
    %C%\decoder\plus\src\*.cpp third_party\oh\*.cpp || exit /b 1
lib /nologo /out:build\oh.lib build\oh\*.obj || exit /b 1
