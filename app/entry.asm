EXTERN AppMain:PROC
.code
PUBLIC StartEditor,FileGate
StartEditor PROC
    mov rcx,rdx
    sub rsp,40
    call AppMain
    mov edx,eax
    mov ecx,5
    int 80h
    ud2
StartEditor ENDP
FileGate PROC
    mov edx,ecx
    mov ecx,7
    xor r8d,r8d
    int 80h
    ret
FileGate ENDP
END
