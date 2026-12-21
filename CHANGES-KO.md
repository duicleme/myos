# 2D 및 MP4 변경 사항

- GfxFill은 화면 밖을 잘라낸 뒤 가속 여부를 결정합니다. BLT는 같은 표면에서 겹치지 않는 사각형 복사를 허용합니다. 겹치는 영역은 기존 CPU 경로로 넘깁니다.
- 192 MiB 초과 MP4는 FAT32 클러스터 목록과 256 KiB 캐시를 사용합니다. 작은 파일은 기존 메모리 방식을 유지합니다. 재생 중 원본을 변경하거나 볼륨을 교체하지 마세요.
- H.264 Baseline/Main/High, 최대 1920×1088, 100만 샘플, 스트리밍 영상 샘플당 4 MiB 한도입니다. 오디오는 여전히 전체 버퍼(최대 128 MiB)를 사용합니다. 인덱스와 오디오 준비에 시간이 걸릴 수 있습니다.
- 셸에서 MP4 /HD352.MP4 로 확인합니다. 2D는 BLTON 후 X, 상태는 BLTSTAT으로 확인합니다. Intel GPU 실기 검증 전이므로 기본 CPU 경로를 유지했습니다.
- build.cmd, test-display.cmd, test-movie.cmd 및 tests/bulk352.c 호스트 테스트 통과. 대용량 파일의 실제 부팅 환경 재생과 UHD 630 실기 검증은 남아 있습니다.

## MP4 가로줄 완화판
Coffee Lake의 GOP 선형 화면을 확인한 경우 영상 재생 중 CPU 및 BLT 화면 복사 전에 주사 위치를 확인합니다. 대기 제한은 20ms이며 시간 초과 시 대기를 중단합니다. GPUSTATUS에서 VIDEO SCAN READY 및 VIDEO SCAN TIMEOUT 누적 횟수를 확인할 수 있습니다. 페이지 플립 사용 시 기존 동기화 경로가 우선합니다.
