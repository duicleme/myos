@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
cl /nologo /TC /c /O2 /Gy /DNDEBUG /Fobuild\host\ src\media\movie.c src\media\avc_vld.c src\graphics\avc_commands.c || goto failed
cl /nologo /O2 /Fobuild\movie-main.obj /Febuild\movie-test.exe tests\movie_test.c ^
    build\host\movie.obj build\host\avc_vld.obj build\host\avc_commands.obj build\avc.lib build\oh.lib || goto failed
build\movie-test.exe || goto failed
build\movie-test.exe HIGH.MP4 || goto failed
build\movie-test.exe MAIN.MP4 || goto failed

build\movie-test.exe HD352.MP4 || goto failed
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
