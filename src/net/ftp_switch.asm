; Cooperative Win64 context switch on the BSP. No interrupt or CR3 changes.
; Preserve all nonvolatile GPRs, x87, MXCSR and XMM state.
.code
FtpSwap PROC
    push rbp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    sub rsp,520
    fxsave64 [rsp]
    mov [rcx],rsp
    mov rsp,rdx
    test r8,r8
    jz resumeFtp
    sub rsp,32
    call r8
    int 3
resumeFtp:
    fxrstor64 [rsp]
    add rsp,520
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbx
    pop rbp
    ret
FtpSwap ENDP
END
