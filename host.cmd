@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /std:c11 /Itests\sound_host /Fe:build\host.exe /Fo:build\host.obj tests\sound_host\test.c || goto failed
build\host.exe TEST33.WAV TEST33.MP3
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
