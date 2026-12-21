# MyOS 35-15 R3 · FTP 로컬 폴더 새로고침

FTP를 새로 열면 Files에 열려 있는 폴더가 오른쪽 **Local / MyOS**에 표시됩니다. Files가 닫혀 있으면 셸의 현재 폴더에서 시작합니다.

- **Refresh / F5**는 FTP에서 현재 보고 있는 로컬 폴더를 다시 읽습니다. 서버에 연결한 경우 왼쪽 서버 목록도 요청합니다. 전송 중에는 완료 또는 취소 후 사용하세요.
- Files에서 다른 폴더로 이동했다면 FTP 상단의 **Files** 버튼으로 오른쪽 경로를 맞추세요. 버튼이 보이지 않으면 창을 넓히세요. 새로고침만으로 다운로드 대상 폴더가 바뀌지 않습니다.
- 로컬 목록은 Files와 같은 방식으로 디스크에서 먼저 읽은 512개 항목 안에서 폴더를 우선 정렬합니다. 512개를 넘으면 하단에 안내가 표시됩니다. 서버 목록 한도는 기존 256개입니다.
- `test-ftp.cmd`는 모의 서버 전송과 FAT32 이미지에서 파일 260개 뒤에 만든 폴더 표시, 하위 폴더의 F5, Files 버튼 동작을 검사합니다.

## MP4 재생

**[영상 재생 방법과 검증 결과](docs/VIDEO-35-15.md)** · 이번 빌드는 CPU 재생이 기본값입니다. UHD 630 하드웨어 디코딩은 실기 검증 전인 선택 기능입니다. 일반 부팅과 X 명령은 가속을 켜지 않습니다.

x86-64 UEFI용 MyOS 소스와 부팅 파일을 함께 담았습니다. 부팅 후 셸에서 **`X`를 입력하면 Files, Editor, Terminal이 함께 열립니다.** `GPUOFF` 등 별도 명령을 먼저 입력할 필요가 없습니다. `Esc`로 셸에 돌아온 뒤 다시 `X`를 실행할 수 있습니다.

![가상 NVMe를 연결한 QEMU에서 X로 연 MyOS 데스크톱](docs/desktop-x.png)

## 빌드와 실행

1. ZIP을 새 폴더에 풀고 `MyOS3515`로 이동합니다. 이전 버전과 파일 배치가 달라 기존 소스 위에 덮어쓰면 같은 이름의 파일이 남을 수 있습니다.
2. Windows에서 Visual Studio의 C++ 데스크톱 개발 도구와 Windows SDK를 설치한 상태로 `build.cmd`를 실행합니다. x64 개발자 명령 프롬프트를 열었다면 해당 버전을 사용합니다. 일반 명령 프롬프트에서는 `vswhere`로 도구를 찾습니다.
3. `BUILD SUCCESS`가 뜨면 프로젝트 맨 위의 `BOOTX64.EFI`와 `build\esp\EFI\BOOT\BOOTX64.EFI`가 같은 빌드입니다. USB로 부팅할 때는 기존 파일을 백업하고 부팅용 USB의 `EFI\BOOT\BOOTX64.EFI`에 복사합니다. ZIP에는 빌드해 둔 EFI도 들어 있습니다.

**디스크 선택 화면에서 데스크톱만 보려면 `Esc`를 누르세요.** 결과 화면에서도 `Esc`로 진행할 수 있습니다. `MOUNT`는 파일 쓰기 시험을 수행하고 `FORMAT`은 기존 데이터를 지웁니다. `Esc`로 이 단계를 건너뛰어도 지원되는 FAT32 볼륨은 이후에 연결되므로 Files나 셸에서 저장·삭제하면 디스크에 반영됩니다.

## 수정할 파일 찾기

| 기능 | 소스 위치 | 먼저 볼 파일 |
| --- | --- | --- |
| UEFI 진입과 부팅 순서 | [src/boot](src/boot) | `boot.c`의 `EfiMain`, `kernel.c`의 `KernelMain` |
| CPU, 메모리, 스레드, 시스템 콜, ELF | [src/core](src/core) | `cpu.asm`, `task.c`, `smp.c`, `syscall.c`, `elf.c` |
| PS/2, PCI, NVMe, 랜카드 | [src/drivers](src/drivers) | `keyboard.c`, `mouse.c`, `nvme.c`, `e1000.c`, `rtl8125.c` |
| 셸 입력과 명령 처리 | [src/shell](src/shell) | `console_input.c`, `shell.c`, `system_commands.c` |
| FAT32 목록, 파일 작업, 디스크 검사 | [src/storage](src/storage) | `fat32.c`, `fat32_shell.inc`, `fat32_check.inc` |
| 그림, 글꼴, 커서, Intel GPU | [src/graphics](src/graphics) | `graphics.c`, `font.c`, `gpu.c`, `bcs.inc`, `blt.inc`, `vcs.inc`, `avc_commands.c` |
| 데스크톱 시작, 창 배치와 합성 | [src/desktop](src/desktop) | `desktop.c`, `wm.c`, `compositor.c` |
| Files, Editor, Terminal, FTP 창 | [src/apps](src/apps) | `explorer.c`, `editor*.c`, `terminal.c`, `ftp_ui.c` |
| TCP/IP, DHCP, DNS, HTTP(S), FTP | [src/net](src/net) | `network.c`, `tcpip.c`, `tls.c`, `ftp.inc` |
| 오디오와 동영상 | [src/media](src/media) | `sound.c`, `movie.c`, `player.c`, `avc_vld.c`, `movie_vcs.inc` |

### X를 누르면 어디로 갈까?

[셸의 명령표](src/shell/shell.c)에서 `LaunchDesktopCommand`가 `X`를 찾으면 [커널의 StartDesktop](src/boot/kernel.c)이 프레임버퍼와 `DESKTOP_X`를 [RunDesktop](src/desktop/desktop.c)에 전달합니다. 시작할 창과 배치를 바꾸려면 `desktop.c`에서 `DESKTOP_X`를 찾으세요. 이미 열린 Terminal에서 입력한 `X`는 [terminal.c](src/apps/terminal.c)에서 `TERM_DESKTOP`으로 전달합니다.

### 소스를 추가할 때

- 공유 함수 선언과 자료형은 [include](include)에 둡니다. `.inc` 파일은 해당 `.c` 파일에 포함되므로 따로 컴파일하지 않습니다.
- 새 `.c` 파일을 추가하면 [build.cmd](build.cmd)의 컴파일 목록과 [tools/efi.rsp](tools/efi.rsp)의 링크 목록을 함께 확인하세요. 결과물은 `build`에 모이므로 서로 다른 폴더라도 같은 이름의 오브젝트가 생기지 않게 합니다.
- 독립 실행 파일 `EDITOR.ELF`와 `DUSK.ELF`는 각각 [app](app)과 [demo](demo)에서 만듭니다. 외부 라이브러리는 [third_party](third_party)에 있습니다.
- C/C++ 코드는 프로젝트의 `.clang-format`과 `.editorconfig`를 따릅니다. `src/net/roots.h`는 자동 생성되는 인증서 데이터입니다.

## 검증과 이전 기록

기본 검사는 `test.cmd`, 로컬 TLS 검사까지 포함하려면 `test.cmd --tls`를 실행합니다. [테스트 방법과 측정 결과](docs/TESTS.md)에 필요한 프로그램과 검증 범위를 정리했습니다.

[예전 버전의 설명](docs/history), [로그](docs/logs), [화면 기록](docs/screens)과 `docs/README-*.md`는 당시의 개발 기록입니다. 현재 소스 경로와 실행 방법은 이 문서를 기준으로 보세요.
