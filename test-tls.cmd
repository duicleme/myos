@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\host mkdir build\host || goto failed
pwsh -NoProfile -File tests\cert.ps1 || goto failed
node roots.js build\ca.pem || goto failed
cl /nologo /O1 /Ibuild /Ithird_party\bearssl-0.6\inc /DTLS_TEST /Fobuild\host\ tests\tls_host.c ^
    src\net\tls.c src\storage\fat32.c build\bear.lib ws2_32.lib /Febuild\trusted.exe || goto failed
cl /nologo /O1 /Ithird_party\bearssl-0.6\inc /Fobuild\host\ tests\tls_host.c src\net\tls.c ^
    src\storage\fat32.c build\bear.lib ws2_32.lib /Febuild\untrusted.exe || goto failed
node tests\tls-server.js
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
:failed
popd
exit /b 1
