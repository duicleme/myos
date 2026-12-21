param([ValidateSet(1,4)][int]$Cores=4,[ValidateSet("VGA","vmware-svga")][string]$Adapter="VGA",[ValidateSet("TEST35","HIGH","MAIN","HD352")][string]$Clip="TEST35")
$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
if(!(Test-Path build\sound.obj)){throw 'Run build.cmd first'}
New-Item build\soundesp\EFI\BOOT -ItemType Directory -Force | Out-Null
([BitConverter]::ToString([IO.File]::ReadAllBytes("$pwd\TEST33.MP3")) -split "-" | ForEach-Object {"0x$_,"}) | Set-Content build\fixture.inc -Encoding ascii
$raw=[BitConverter]::ToString([IO.File]::ReadAllBytes("$pwd\$Clip.MP4"))
$raw=('0x'+$raw.Replace('-',',0x')) -replace '(.{5000},)','$1`n'
$raw.Replace('`n', [Environment]::NewLine) | Set-Content build\video.inc -Encoding ascii
$x=Get-Content src\boot\kernel.c -Raw
$x=$x.Replace('void KernelMain(',@'
#include "sound.h"
#include "movie.h"
#include "compositor.h"
#include "fat32.h"
static unsigned char *ram;
static int rr(unsigned long long n,unsigned char *p){if(n>=81920)return 0;for(int j=0;j<512;j++)p[j]=ram[n*512+j];return 1;}
static int ww(unsigned long long n,const unsigned char *p){if(n>=81920)return 0;for(int j=0;j<512;j++)ram[n*512+j]=p[j];return 1;}
static void silentTest(const char*s){(void)s;}
static int makeWave(void){
    unsigned hdr[]={0x46464952,96036,0x45564157,0x20746d66,16,0x10001,48000,96000,0x100002,0x61746164,96000};
    short data[480];
    ram=(unsigned char*)AllocatePageRun(10240);
    if(!ram||!Fat32FormatDisk(rr,ww,512,81920,silentTest)||!FatShellMount(rr,ww,512,81920))return 0;
    if(FatDownloadBegin("/TEST.WAV")||!FatDownloadWrite((unsigned char*)hdr,44))return 0;
    for(int i=0;i<480;i++)data[i]=(short)(i%120<60?6000:-6000);
    for(int i=0;i<100;i++)if(!FatDownloadWrite((unsigned char*)data,960))return 0;
    static unsigned char song[]={
#include "fixture.inc"
    };
    if(!FatDownloadFinish()||FatDownloadBegin("/TEST.MP3"))return 0;
    for(unsigned i=0;i<sizeof(song);i+=512){
        unsigned n=(unsigned)sizeof(song)-i;
        if(!FatDownloadWrite(song+i,n>512?512:n))return 0;
    }
    static unsigned char video[]={
#include "video.inc"
    };
    if(!FatDownloadFinish()||FatDownloadBegin("/TEST35.MP4"))return 0;
    if(!FatDownloadWrite(video,sizeof video))return 0;
    return FatDownloadFinish();
}
#include <intrin.h>
static void dbg(const char *s){while(*s)__outbyte(0xe9,(unsigned char)*s++);__outbyte(0xe9,10);}
void KernelMain(
'@).Replace('LoadTaskRegister();',@'
LoadTaskRegister();
    dbg("START");
    if(InitializePhysicalMemory(map,fb)&&InitializeVirtualMemory()){
        extern void SmpInit(void);extern int SmpCommand(const char*,void(*)(const char*));
        if(!VerifyTimerIrq()){dbg("PIC FAILED");__outdword(0xf4,2);}
        GpuInit(fb);GpuCommand("GPUTEST",dbg);
        Framebuffer tile=*fb;static unsigned tileData[256*256];
        tile.pixels=tileData;tile.width=tile.height=tile.stride=256;tile.size=sizeof tileData;
        GpuCommand("GPU3D",dbg);
        if(GpuCube(&tile,256)&&tileData[128*256+128]&&!tileData[0])dbg("INDEXED CUBE PASS");
        GpuCommand("GPU3D",dbg);
        SmpInit();SmpCommand("SMPTEST",dbg);
        if(VerifyTimerIrq())dbg("PIC RESTORE PASS");
        int wav=makeWave();
        unsigned long long pages=FreePhysicalPageCount();
        SoundCommand("SOUNDOUT ANALOG",dbg);
        SoundCommand("SOUNDINFO",dbg);
        SoundCommand("SOUNDTEST",dbg);
        if(wav){SoundCommand("VOLUME 10",dbg);SoundCommand("PLAY /TEST.WAV",dbg);}else dbg("WAV FIXTURE FAILED");
        SoundDesktop(1);
        SoundCommand("PLAY /TEST.MP3",dbg);
        if(SoundBusy()){
            unsigned size;unsigned char bytes[4];
            if(FatUploadBegin("/TEST.WAV",&size)&&FatUploadRead(bytes,4)==4&&bytes[0]=='R')dbg("CONCURRENT FILE PASS");
            FatUploadClose();
            SoundCommand("VOLUME 25",dbg);SoundCommand("NOWPLAYING",dbg);
            static Wm testWm;
            if(WmInit(&testWm,fb)){
                int good=1;
                for(int frame=0;frame<8;frame++){
                    Rect full={0,0,testWm.width,testWm.height};
                    Invalidate(&testWm,full);Present(&testWm);SoundPoll();
                    for(unsigned y=0;y<fb->height;y+=11)
                        for(unsigned x=0;x<fb->width;x+=61)
                            if(fb->pixels[y*fb->stride+x]!=testWm.back.pixels[y*testWm.back.stride+x])good=0;
                }
                if(good&&SoundBusy())dbg("CONCURRENT DESKTOP PASS");
                WmShutdown(&testWm);
            }
            SmpCommand("CPU",dbg);
            while(SoundBusy())_mm_pause();
            SoundCommand("NOWPLAYING",dbg);
            SoundCommand("PLAY /TEST.MP3",dbg);
            SoundCommand("STOP",dbg);
        }
        dbg("VIDEO START");
        SoundCommand("VDECON",dbg);
        SoundCommand("MP4 /TEST35.MP4",dbg);
        VideoStart();
        if(movie.yuv&&movie.samples==96&&MovieSoundActive()){
            dbg("VIDEO AUDIO OK");
            if(movie.width==1920 && movie.height==1080)dbg("FULL HD 1920x1080");
            if(!movie.hardware)dbg("CPU FALLBACK");
            Window w={0};w.scale=1;w.box.w=fb->width+4;w.box.h=fb->height+21;
            VideoPaint(&w,fb);
            WmEvent key={WM_KEY,0,0,0,57};
            VideoEvent(&w,key);if(!VideoWake())dbg("VIDEO PAUSE OK");VideoEvent(&w,key);
            unsigned long long until=__rdtsc()+320000000000ULL;
            while(movie.index<96&&__rdtsc()<until){
                SoundPoll();if(VideoTick())VideoPaint(&w,fb);
                if(!movie.samples)break;
            }
            if(movie.index==96){
                dbg("MP4 96 FRAMES PASS");
                if(MovieElapsed()>=3900)dbg("AUDIO CLOCK PASS");
            }
        }
        SoundCommand("VDECSTAT",dbg);
        VideoClose();
        SoundDesktop(0);
        dbg(FreePhysicalPageCount()==pages?"PAGES OK":"LEAK");
    }
    __outdword(0xf4,1);
'@)
$x | Set-Content build\soundprobe.c -Encoding utf8NoBOM
$link=(Get-Content tools\efi.rsp -Raw).Replace('build\kernel.obj','build\probe.obj').Replace('build\esp','build\soundesp')
$link | Set-Content build\probe.rsp -Encoding ascii
@('call tools\vcvars.cmd || exit /b 1','cl /nologo /TC /c /O1 /W4 /GS- /Zl /DEDITOR_HOST /Fobuild\probe.obj build\soundprobe.c || exit /b 1','link @build\probe.rsp') | Set-Content build\probe.cmd -Encoding ascii
cmd.exe /c build\probe.cmd
if($LASTEXITCODE){throw 'compile'}
Copy-Item 'C:\Program Files\qemu\share\edk2-i386-vars.fd' build\vars.fd -Force
Copy-Item 'C:\Program Files\qemu\share\edk2-x86_64-code.fd' build\code.fd -Force
qemu-system-x86_64.exe -smp $Cores -accel tcg -m 512 -drive 'if=pflash,format=raw,file=build/code.fd' -drive 'if=pflash,format=raw,file=build/vars.fd' -drive 'if=none,id=stick,readonly=on,format=raw,file=fat:build/soundesp' -device qemu-xhci -device usb-storage,drive=stick -display none -nodefaults -device $Adapter -device intel-hda -audiodev 'wav,id=wav0,path=build/out.wav,out.frequency=48000' -device 'hda-output,audiodev=wav0' -device 'isa-debug-exit,iobase=0xf4,iosize=4' -debugcon file:build/sound.log -no-reboot
$log=Get-Content build/sound.log
if($log -notcontains 'INDEXED CUBE PASS'){throw '3D pipeline failed'}
$log
if($log -notcontains 'MP4 96 FRAMES PASS'){throw 'MP4 test failed'}
if(($log -eq "PLAYBACK COMPLETE").Count -ne 3 -or $log -notcontains 'PAGES OK' -or ($Cores -eq 4 -and $log -notcontains 'SMP TEST PASS') -or $log -notcontains 'CONCURRENT FILE PASS' -or $log -notcontains 'PLAYBACK STOPPED' -or $log -notcontains 'PIC RESTORE PASS' -or $log -notcontains 'CONCURRENT DESKTOP PASS' -or $log -notcontains "CPU ONLINE/MADT $Cores/$Cores" -or $log -notcontains 'IOAPIC PIT PASS - PIC RESTORED'){throw 'HDA test failed'}

if($Clip -eq 'HD352' -and ($log -notcontains 'CLOCK HDA' -or $log -notcontains 'VIDEO PAUSE OK' -or $log -notcontains 'FULL HD 1920x1080' -or $log -notcontains 'CPU / NO UHD 630' -or $log -notcontains 'VCS SUBMITTED 0')){throw 'Full HD / QEMU fallback check failed'}
