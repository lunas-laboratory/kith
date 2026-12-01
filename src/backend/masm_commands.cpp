#include "masm_emitter.hpp"

namespace kith {
std::string MasmEmitter::commandImports() const {
    return R"ASM(EXTERN CreatePipe:PROC
EXTERN SetHandleInformation:PROC
)ASM";
}

std::string MasmEmitter::commandRuntime() const {
    return R"ASM(
kith_os_output PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    sub rsp, 100h
    mov rbx, rcx
    call kith_out_flush
    lea rdi, [rsp+50h]
    xor eax, eax
    mov ecx, 22
    rep stosq
    mov dword ptr [rsp+0D0h], 24
    mov dword ptr [rsp+0E0h], 1
    lea rcx, [rsp+0E8h]
    lea rdx, [rsp+0F0h]
    lea r8, [rsp+0D0h]
    xor r9d, r9d
    call CreatePipe
    test eax, eax
    jz kith_os_output_nothing
    mov rcx, qword ptr [rsp+0E8h]
    mov edx, 1
    xor r8d, r8d
    call SetHandleInformation
    mov dword ptr [rsp+50h], 104
    mov dword ptr [rsp+8Ch], 100h
    mov ecx, -10
    call GetStdHandle
    mov qword ptr [rsp+0A0h], rax
    mov rax, qword ptr [rsp+0F0h]
    mov qword ptr [rsp+0A8h], rax
    mov ecx, -12
    call GetStdHandle
    mov qword ptr [rsp+0B0h], rax
    lea rcx, kith_shell_open
    mov rdx, rbx
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_shell_close
    call kith_string_concat
    xor ecx, ecx
    mov rdx, rax
    xor r8d, r8d
    xor r9d, r9d
    mov qword ptr [rsp+20h], 1
    mov qword ptr [rsp+28h], 0
    mov qword ptr [rsp+30h], 0
    mov qword ptr [rsp+38h], 0
    lea rax, [rsp+50h]
    mov qword ptr [rsp+40h], rax
    lea rax, [rsp+0B8h]
    mov qword ptr [rsp+48h], rax
    call CreateProcessA
    mov ebx, eax
    mov rcx, qword ptr [rsp+0F0h]
    call CloseHandle
    test ebx, ebx
    jz kith_os_output_abandon
    mov r12d, 4096
    xor r13d, r13d
    mov ecx, 4097
    call kith_alloc
    mov rsi, rax
kith_os_output_loop:
    mov dword ptr [rsp+0F8h], 0
    mov rcx, qword ptr [rsp+0E8h]
    lea rdx, [rsi+r13]
    mov r8, r12
    sub r8, r13
    lea r9, [rsp+0F8h]
    mov qword ptr [rsp+20h], 0
    call ReadFile
    test eax, eax
    jz kith_os_output_finish
    mov eax, dword ptr [rsp+0F8h]
    test eax, eax
    jz kith_os_output_finish
    add r13, rax
    cmp r13, r12
    jne kith_os_output_loop
    add r12, r12
    mov rcx, rsi
    lea rdx, [r12+1]
    call kith_resize
    mov rsi, rax
    jmp kith_os_output_loop
kith_os_output_finish:
    mov rcx, qword ptr [rsp+0B8h]
    mov edx, 0FFFFFFFFh
    call WaitForSingleObject
    mov rcx, qword ptr [rsp+0B8h]
    call CloseHandle
    mov rcx, qword ptr [rsp+0C0h]
    call CloseHandle
    mov rcx, qword ptr [rsp+0E8h]
    call CloseHandle
kith_os_output_trim:
    test r13, r13
    jz kith_os_output_end
    mov al, byte ptr [rsi+r13-1]
    cmp al, 10
    je kith_os_output_shorter
    cmp al, 13
    jne kith_os_output_end
kith_os_output_shorter:
    dec r13
    jmp kith_os_output_trim
kith_os_output_end:
    mov byte ptr [rsi+r13], 0
    mov rax, rsi
    jmp kith_os_output_done
kith_os_output_abandon:
    mov rcx, qword ptr [rsp+0E8h]
    call CloseHandle
kith_os_output_nothing:
    lea rax, kith_empty_string
kith_os_output_done:
    add rsp, 100h
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_os_output ENDP
)ASM";
}
}
