EXTERN SysDispatch:PROC
EXTERN TaskActive:DWORD
EXTERN TaskSchedule:PROC
EXTERN MouseHead:DWORD
EXTERN MouseTail:DWORD
EXTERN MouseQueue:BYTE
EXTERN KeyboardByte:BYTE
EXTERN KernelTrap:PROC
EXTERN BreakpointSeen:DWORD
EXTERN TimerTicks:QWORD

.data
ALIGN 8
GdtBegin LABEL BYTE
    DQ 0
    DQ 00209B0000000000h ; 0x08: 64-bit ring-0 code
    DQ 0000930000000000h ; 0x10: ring-0 data
    DQ 00CFF3000000FFFFh
    DQ 00AFFB000000FFFFh
TssDesc DQ 0,0
GdtLimit EQU (7 * 8 - 1)
ALIGN 16
Tss DB 104 DUP(0)
ALIGN 16
TrapStack DB 16384 DUP(0)
SavedStack DQ 0
.const

PUBLIC ExceptionEntries
ExceptionEntries LABEL QWORD
    DQ Exception0
    DQ Exception1
    DQ Exception2
    DQ BreakpointEntry
    DQ Exception4
    DQ Exception5
    DQ Exception6
    DQ Exception7
    DQ Exception8
    DQ Exception9
    DQ Exception10
    DQ Exception11
    DQ Exception12
    DQ Exception13
    DQ Exception14
    DQ Exception15
    DQ Exception16
    DQ Exception17
    DQ Exception18
    DQ Exception19
    DQ Exception20
    DQ Exception21
    DQ Exception22
    DQ Exception23
    DQ Exception24
    DQ Exception25
    DQ Exception26
    DQ Exception27
    DQ Exception28
    DQ Exception29
    DQ Exception30
    DQ Exception31

.code
EXTERN TimerEoi:QWORD
EXTERN ApIdtr:BYTE
ApLoad PROC
    lidt fword ptr [ApIdtr]
    fninit
    ret
ApLoad ENDP
ApWait PROC
    sti
    hlt
    cli
    ret
ApWait ENDP
ApWake PROC
    push rax
    mov rax,0ffff8000001e00b0h
    mov dword ptr [rax],0
    pop rax
    iretq
ApWake ENDP
ApSpurious PROC
    iretq
ApSpurious ENDP
LoadGdt PROC
    cli
    sub rsp, 16
    mov word ptr [rsp], GdtLimit
    lea rax, GdtBegin
    mov qword ptr [rsp+2], rax
    lea rax, TrapStack+16384
    mov qword ptr [Tss+4],rax
    mov word ptr [Tss+102],104
    lea rax,Tss
    mov word ptr [TssDesc],103
    mov word ptr [TssDesc+2],ax
    shr rax,16
    mov byte ptr [TssDesc+4],al
    mov byte ptr [TssDesc+5],89h
    mov byte ptr [TssDesc+7],ah
    shr rax,16
    mov dword ptr [TssDesc+8],eax
    lgdt fword ptr [rsp]
    add rsp, 16

    ; Reload CS from the new GDT with a 64-bit far return.
    push 08h
    lea rax, ReloadedCs
    push rax
    db 48h, 0CBh
ReloadedCs:
    mov ax, 10h
    mov ss, ax
    mov ds, ax
    mov es, ax
    ret
LoadGdt ENDP

LoadIdt PROC
    lidt fword ptr [rcx]
    ret
LoadIdt ENDP

LoadTaskRegister PROC
    mov ax,28h
    ltr ax
    ret
LoadTaskRegister ENDP

TestBreakpoint PROC
    int 3
    ret
TestBreakpoint ENDP

BreakpointEntry:
    mov dword ptr [BreakpointSeen], 1
    iretq

; Fatal handlers do not return. The CPU exception frame stays on the stack.
FatalException MACRO number
Exception&number:
    IF number EQ 10 OR number EQ 11 OR number EQ 12 OR number EQ 13 OR number EQ 14 OR number EQ 17 OR number EQ 21
        cmp word ptr [rsp+16],23h
    ELSE
        cmp word ptr [rsp+8],23h
    ENDIF
    jne kernel_fault_&number
    mov edx,100h+number
    jmp ReturnUser
kernel_fault_&number:
    mov ecx, number
    jmp ReportTrap
ENDM
FatalException 0
FatalException 1
FatalException 2
FatalException 4
FatalException 5
FatalException 6
FatalException 7
FatalException 8
FatalException 9
FatalException 10
FatalException 11
FatalException 12
FatalException 13
FatalException 14
FatalException 15
FatalException 16
FatalException 17
FatalException 18
FatalException 19
FatalException 20
FatalException 21
FatalException 22
FatalException 23
FatalException 24
FatalException 25
FatalException 26
FatalException 27
FatalException 28
FatalException 29
FatalException 30
FatalException 31

UnexpectedInterrupt PROC
    mov ecx, 0FFh
ReportTrap::
    cld
    and rsp, -16
    sub rsp, 32
    call KernelTrap
    jmp HaltCpu
UnexpectedInterrupt ENDP

WriteIoByte PROC
    mov al, dl
    mov dx, cx
    out dx, al
    ret
WriteIoByte ENDP

WaitForTimerIrq PROC
    ; Bound the wait even on machines without legacy IRQ routing.
    mov ecx, 5000000
    sti
wait_for_irq:
    pause
    cmp qword ptr [TimerTicks], 0
    jne timer_wait_finished
    dec ecx
    jne wait_for_irq
timer_wait_finished:
    cli
    mov eax, dword ptr [TimerTicks]
    ret
WaitForTimerIrq ENDP

WaitForNextTimerTick PROC
    ; STI delays maskable interrupts until HLT has executed.
    sti
    hlt
    cli
    ret
WaitForNextTimerTick ENDP

; IF is clear outside this wait, so a single byte suffices.
WaitForKeyboard PROC
    sti
    hlt
    cli
    ret
WaitForKeyboard ENDP

KeyboardIrqEntry PROC
    push rax
    in al, 64h
    test al, 1
    jz kb_done
    test al, 0E0h
    jnz kb_discard
    in al, 60h
    mov KeyboardByte, al
    jmp kb_done
kb_discard:
    in al, 60h
kb_done:
    mov al, 20h
    out 20h, al
    pop rax
    iretq
KeyboardIrqEntry ENDP

WaitForMouse PROC
    sti
    hlt
    cli
    ret
WaitForMouse ENDP

MouseIrqEntry PROC
    push rax
    xor eax, eax
    in al, 64h
    test al, 1
    jz mouse_done
    and al, 0E0h
    cmp al, 20h
    jne mouse_discard
    in al, 60h
    push rcx
    mov ecx, MouseHead
    lea ecx, [rcx+1]
    and ecx, 255
    cmp ecx, MouseTail
    je mouse_full
    push rdx
    lea rdx, MouseQueue
    mov byte ptr [rdx+rcx], al
    mov MouseHead, ecx
    pop rdx
mouse_full:
    pop rcx
    jmp mouse_done
mouse_discard:
    in al, 60h
mouse_done:
    mov al, 20h
    out 0A0h, al
    out 20h, al
    pop rax
    iretq
MouseIrqEntry ENDP

TimerIrqEntry PROC
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    inc qword ptr [TimerTicks]
    mov rax, [TimerEoi]
    test rax,rax
    jz picTimer
    mov dword ptr [rax],0
    jmp TimerRestore
picTimer:
    mov al, 20h
    out 20h, al
    cmp dword ptr [TaskActive], 0
    je TimerRestore
    mov rax, rsp
    sub rsp, 528
    and rsp, -16
    mov [rsp+512], rax
    fxsave64 [rsp]
    mov rcx, rsp
    sub rsp, 32
    cld
    call TaskSchedule
    mov rsp, rax
    fxrstor64 [rsp]
    mov rsp, [rsp+512]
TimerRestore:
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    iretq
TimerIrqEntry ENDP

SpuriousMasterIrq PROC
    iretq                       ; No PIC acknowledgement for spurious IRQ7.
SpuriousMasterIrq ENDP

SpuriousSlaveIrq PROC
    push rax
    mov al, 20h
    out 20h, al                 ; Acknowledge only the master's cascade IRQ.
    pop rax
    iretq
SpuriousSlaveIrq ENDP
HaltCpu PROC
    cli
halt_loop:
    hlt
    jmp halt_loop
HaltCpu ENDP
PUBLIC EnableCpuInterrupts
PUBLIC DisableCpuInterrupts
EnableCpuInterrupts PROC
    sti
    ret
EnableCpuInterrupts ENDP
DisableCpuInterrupts PROC
    cli
    ret
DisableCpuInterrupts ENDP
PUBLIC TaskSaveFx
TaskSaveFx PROC
    fxsave64 [rcx]
    ret
TaskSaveFx ENDP
PUBLIC TaskIdleWait
TaskIdleWait PROC
    hlt
    ret
TaskIdleWait ENDP
PUBLIC InvokeSysCall
InvokeSysCall PROC
    int 80h
    ret
InvokeSysCall ENDP
PUBLIC SyscallEntry
SyscallEntry PROC
    cmp word ptr [rsp+8],23h
    jne dispatch_call
    cmp rcx,5
    jne dispatch_call
ReturnUser::
    cld
    mov rsp,SavedStack
    mov ax,10h
    mov ss,ax
    mov ds,ax
    mov es,ax
    fxrstor64 [rsp]
    add rsp,520
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    mov rax,rdx
    ret
dispatch_call:
    push rcx
    push rdx
    push r8
    push r9
    push r10
    push r11
    push rbx
    mov rbx, rsp
    sub rsp, 512
    and rsp, -16
    fxsave64 [rsp]
    sub rsp, 32
    cld
    call SysDispatch
    add rsp, 32
    fxrstor64 [rsp]
    mov rsp, rbx
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rcx
    iretq
SyscallEntry ENDP

PUBLIC RunProbe, ProbeStart, ProbeEnd
RunProbe PROC
    push rbx
    push rbp
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp,520
    fxsave64 [rsp]
    mov SavedStack,rsp
    mov ax,1bh
    mov ds,ax
    mov es,ax
    push 1bh
    push rdx
    push 2
    push 23h
    push rcx
    mov rdx,r8
    iretq
RunProbe ENDP

; Position independent. Touch only volatile registers and our own stack.
ProbeStart LABEL BYTE
    mov ax,cs
    and eax,3
    cmp eax,3
    jne bad_probe
    push rax
    mov ecx,4
    mov edx,19
    mov r8d,23
    int 80h
    pop rdx
    shl rdx,32
    or rdx,rax
    jmp exit_probe
bad_probe:
    xor edx,edx
exit_probe:
    mov ecx,5
    int 80h
    ud2
ProbeEnd LABEL BYTE
END






