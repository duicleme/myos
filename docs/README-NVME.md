# 13단계 NVMe SSD 읽기 전용 검증
기존 12단계 소스 기반. PCI 목록 마지막 페이지에서 Enter를 누르면 첫 NVMe 컨트롤러를 테스트합니다. 기존 EFI 파일을 백업한 후 build/esp/EFI/BOOT/BOOTX64.EFI를 USB의 EFI/BOOT/BOOTX64.EFI에 복사하세요. Windows에서는 x64 Native Tools Command Prompt에서 build.cmd로 재빌드할 수 있습니다.

검증: CAP/VS, MMIO, 컨트롤러 초기화, DMA 큐, Identify Controller, 활성 Namespace, Identify Namespace, I/O 큐, LBA 0 두 번 읽기 및 바이트 비교. 숫자는 16진수. 성공 시 NVME SSD DRIVER TEST PASSED. 실패 시 FAIL 및 가능한 CQ 상태 출력. 종료 시 컨트롤러를 비활성화하고 DMA 메모리를 반환합니다. 비활성화 실패 시 DMA 페이지를 반환하지 않습니다. 디스크 쓰기 명령은 없습니다. 단, 컨트롤러 설정 변경 및 리셋은 수행합니다. 재부팅하여 기존 OS로 돌아가세요.

제약: 첫 컨트롤러/첫 활성 namespace, 512~4096바이트 LBA, 메타데이터 및 보호정보 없는 형식, 4KiB 페이지, DMA 물리주소 직접 사용(IOMMU 변환이 없는 환경), 기존 UEFI identity mapping 유지 가정. 인터럽트 대신 polling, PIT 시간 제한과 반복 횟수 제한. 반복 읽기 비교는 데이터 일관성 확인이며 디스크 전체 검증은 아닙니다.

빌드: clang-cl Windows x64 /W4 /WX 및 LLD 링크 성공. 포함 EFI는 13단계 새 바이너리. MSVC/MASM 빌드 및 QEMU/실장비 실행은 미검증. 기존 README와 verify.ps1은 12단계 참고용이며 13단계 자동 검증은 제공하지 않습니다.

수정판: 인터럽트 활성화/비활성화 함수를 어셈블리로 구현하여 링크 오류를 해결했습니다. 전체 C 소스를 clang-cl로 다시 컴파일하고 LLD로 링크했습니다. 루트 BOOTX64.EFI와 build/esp/EFI/BOOT/BOOTX64.EFI는 동일합니다. 실장비 실행 및 MSVC/MASM 빌드는 미검증입니다.

V1.3.0 supersedes previous format instructions: see README-FAT32.md.
