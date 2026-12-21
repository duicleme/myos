@echo off
setlocal
if not exist build\br mkdir build\br
set BR=/Ithird_party\bearssl-0.6\inc /Ithird_party\bearssl-0.6\src /DBR_USE_WIN32_TIME=0 /DBR_USE_WIN32_RAND=0 /DBR_RDRAND=0 /DBR_USE_UNIX_TIME=0 /DBR_USE_URANDOM=0
(for /D %%d in (third_party\bearssl-0.6\src\*) do @for %%i in (%%d\*.c) do @echo "%%i") >build\bear.rsp
(for %%i in (third_party\bearssl-0.6\src\*.c) do @echo "%%i") >>build\bear.rsp
cl /nologo /MP4 /O1 /Oi /GS- /Zl /Gs999999 /W1 /c %BR% /Fobuild\br\ @build\bear.rsp >build\bear.log 2>&1
if errorlevel 1 (type build\bear.log & exit /b 1)
lib /nologo /out:build\bear.lib build\br\*.obj || exit /b 1
