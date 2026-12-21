@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "MYOS_BATCH=1"
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed

rem Rebuild first so the ELF, codecs and TLS library match the source tree.
call build.cmd || goto failed
call tests\components.cmd || goto failed
for %%T in (test-display test-editor-layout test-ui test-files test-ftp test-http-stream test-https-retry test-ip host test-movie) do (
    echo [CHECK] %%T
    call %%T.cmd || goto failed
    echo [PASS] %%T
)
if /I "%~1"=="--tls" (
    call test-tls.cmd || goto failed
    echo [PASS] test-tls
)
echo All requested tests passed.
popd
exit /b 0

:failed
echo Test run stopped. See the first error above.
popd
exit /b 1
