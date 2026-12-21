# FAT32 1.4.1 / Step 17 Shell
Steps 15 and 16 intentionally omitted. PS/2 input retained.
Use MOUNT or ESC on existing dedicated test disk; ESC at result proceeds to network test; Enter opens shell. No automatic format. Shell runs while NVMe queues remain active. EXIT or ESC leaves shell, releases NVMe resources and halts. NETTEST reruns the RTL8125 internal loopback; external LAN/IP is not implemented. Shell also opens without a supported FAT32 volume.
HELP, DIR, TYPE TEST.TXT, WRITE A.TXT HELLO, REN A.TXT B.TXT, DEL B.TXT, MKDIR DOCS, CD DOCS, CD .., RMDIR DOCS, BIG LARGE.TXT, FREE, CLS, EXIT.
BIG creates a patterned file spanning two clusters. FREE reports hexadecimal free cluster count. WRITE creates new files only, uppercase keyboard input, 80 character command limit. Short 8.3 names only; RMDIR supports empty single-cluster directories. No crash recovery, long names, overwrite, or general external FAT32 volume support. Use only disposable OS test disk; backup first. Output pages clear when full. Shell is integrated into NVMe test lifetime, not yet a persistent kernel service.
V1.4.1 Clang/LLD EFI build passed; physical boot, repeated network test and MSVC build not tested.
