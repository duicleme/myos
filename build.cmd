@echo off
setlocal
pushd "%~dp0" || exit /b 1
call tools\vcvars.cmd || goto failed
if not exist build\esp\EFI\BOOT mkdir build\esp\EFI\BOOT || goto failed

rem One list per compiler profile. Link only the objects built for this target.
set "CFLAGS=/nologo /TC /MP4 /c /O1 /W4 /WX /GS- /Zl /Fobuild\"
set "CORE=src\core"
set "DRIVERS=src\drivers"
set "APPS=src\apps"
set "GFX=src\graphics"
set "WM=src\desktop"
cl %CFLAGS% src\boot\boot.c ^
    %CORE%\cpu_tables.c %CORE%\smp.c %CORE%\task.c %CORE%\user.c %CORE%\syscall.c ^
    %CORE%\physical_memory.c %CORE%\virtual_memory.c %CORE%\kernel_heap.c ^
    %DRIVERS%\keyboard.c %DRIVERS%\mouse.c %DRIVERS%\pci.c %DRIVERS%\nvme.c ^
    %DRIVERS%\e1000.c %DRIVERS%\rtl8125.c ^
    src\shell\console_input.c src\shell\shell.c src\shell\system_commands.c ^
    src\storage\fat32.c src\net\network.c src\net\tcpip.c %APPS%\ftp_ui.c || goto failed

cl %CFLAGS% /DMYOS_SMP /DMYOS_VCS /DEDITOR_HOST ^
    src\boot\kernel.c src\boot\display_demos.c src\boot\matrix.c src\media\sound.c ^
    %GFX%\gpu.c %GFX%\graphics.c %GFX%\font.c %GFX%\cursor.c ^
    %WM%\window.c %WM%\wm.c %WM%\compositor.c %WM%\desktop.c %WM%\button.c %WM%\menu.c ^
    %APPS%\explorer.c %APPS%\terminal.c %APPS%\editor.c %APPS%\editor_file.c %APPS%\editor_ui.c || goto failed

rem Disable optimization for the freestanding implementations of memcpy and memset.
cl /nologo /TC /c /Od /W4 /WX /GS- /Zl /Fobuild\runtime.obj %CORE%\runtime.c || goto failed
ml64 /nologo /c /Fobuild\ftp_switch.obj src\net\ftp_switch.asm || goto failed
ml64 /nologo /c /Fobuild\cpu.obj %CORE%\cpu.asm || goto failed

call tools\oh-build.cmd || goto failed
cl /nologo /O2 /Gy /GS- /Zl /GR- /c /Fobuild\codec_os.obj src\media\codec_os.cpp || goto failed
call tools\video-build.cmd || goto failed
cl /nologo /TC /c /O2 /Gy /Gw /GS- /Zl /DNDEBUG /Fobuild\movie.obj src\media\movie.c || goto failed
cl /nologo /TC /c /O2 /W4 /WX /GS- /Zl /Fobuild\ src\media\player.c src\media\avc_vld.c src\graphics\avc_commands.c || goto failed

rem Both ELF programs must be packed before compiling their embedded resources.
call tools\editor-elf.cmd || goto failed
call tools\demo.cmd || goto failed
cl %CFLAGS% %CORE%\elf.c || goto failed

if not exist build\bear.lib call tools\tls-build.cmd || goto failed
cl /nologo /TC /c /O1 /W3 /wd4267 /GS- /Zl /Ithird_party\bearssl-0.6\inc /Fobuild\tls.obj src\net\tls.c || goto failed
lib /nologo /out:build\myos-tls.lib build\tls.obj build\bear.lib || goto failed

link @tools\efi.rsp || goto failed
copy /y build\esp\EFI\BOOT\BOOTX64.EFI BOOTX64.EFI >nul || goto failed
echo BUILD SUCCESS: %CD%\BOOTX64.EFI
if not defined MYOS_BATCH pause
popd
exit /b 0
:failed
echo BUILD FAILED. See error above.
if not defined MYOS_BATCH pause
popd
exit /b 1
