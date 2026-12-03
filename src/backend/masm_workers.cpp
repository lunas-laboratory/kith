#include "masm_emitter.hpp"

namespace kith {
std::string MasmEmitter::workerImports() const {
    return R"ASM(EXTERN AcquireSRWLockExclusive:PROC
EXTERN ReleaseSRWLockExclusive:PROC
EXTERN SleepConditionVariableSRW:PROC
EXTERN WakeConditionVariable:PROC
EXTERN CreateThread:PROC
EXTERN TlsAlloc:PROC
EXTERN TlsGetValue:PROC
EXTERN TlsSetValue:PROC
)ASM";
}

std::string MasmEmitter::workerData() const {
    return R"ASM(align 8
kith_pool_lock dq 0
kith_pool_work dq 0
kith_pool_idle dq 0
kith_order_lock dq 0
kith_shared_lock dq 0
kith_cpu_count dq 0
kith_pool_threads dq 0
kith_job dq 8 dup(0)
kith_job_joined dq 0
kith_job_wanted dq 0
kith_job_inside dq 0
kith_job_outputs dq 0
kith_job_printed dq 0
kith_fail_chunk dq -1
kith_job_gap_before dq 8 dup(0)
kith_job_next dq 0
kith_job_gap_after dq 8 dup(0)
kith_worker_slot dd -1
kith_workers_active dd 0
kith_job_open dd 0
align 8
)ASM";
}

std::string MasmEmitter::workerRuntime() const {
    return R"ASM(
kith_worker_context PROC
    xor eax, eax
    cmp dword ptr [kith_workers_active], 0
    je kith_worker_context_done
    sub rsp, 28h
    mov ecx, dword ptr [kith_worker_slot]
    call TlsGetValue
    add rsp, 28h
kith_worker_context_done:
    ret
kith_worker_context ENDP

kith_rand_state PROC
    sub rsp, 28h
    call kith_worker_context
    lea rcx, kith_rand_seed
    lea rdx, [rax+24]
    test rax, rax
    cmovnz rcx, rdx
    mov rax, rcx
    add rsp, 28h
    ret
kith_rand_state ENDP

kith_rand_next PROC
    sub rsp, 28h
    call kith_rand_state
    mov rdx, rax
    mov rax, qword ptr [rdx]
    mov rcx, rax
    shr rcx, 12
    xor rax, rcx
    mov rcx, rax
    shl rcx, 25
    xor rax, rcx
    mov rcx, rax
    shr rcx, 27
    xor rax, rcx
    mov qword ptr [rdx], rax
    add rsp, 28h
    ret
kith_rand_next ENDP

kith_chunk_seed PROC
    lea rax, [rdx+1]
    mov r8, 9E3779B97F4A7C15h
    imul rax, r8
    add rax, rcx
    mov rcx, rax
    shr rcx, 30
    xor rax, rcx
    mov r8, 0BF58476D1CE4E5B9h
    imul rax, r8
    mov rcx, rax
    shr rcx, 27
    xor rax, rcx
    mov r8, 94D049BB133111EBh
    imul rax, r8
    mov rcx, rax
    shr rcx, 31
    xor rax, rcx
    jnz kith_chunk_seed_done
    mov rax, 139408DCBBF7A44h
kith_chunk_seed_done:
    ret
kith_chunk_seed ENDP

kith_shared_call PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    mov rdi, r8
    lea rcx, kith_shared_lock
    call AcquireSRWLockExclusive
    mov rcx, rbx
    mov rdx, rsi
    call rdi
    mov rbx, rax
    lea rcx, kith_shared_lock
    call ReleaseSRWLockExclusive
    mov rax, rbx
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_shared_call ENDP

kith_hold_output PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    test r9, r9
    jz kith_hold_output_done
    mov rbx, rcx
    mov r12, rdx
    mov rsi, r8
    mov rdi, r9
    mov rax, qword ptr [rbx+8]
    lea rax, [rax+rdi+8]
    cmp rax, qword ptr [rbx+16]
    jbe kith_hold_output_choose
    lea rax, [rax*2+256]
    mov qword ptr [rsp+20h], rax
    mov rcx, qword ptr [rbx]
    test rcx, rcx
    jnz kith_hold_output_extend
    mov rcx, rax
    call kith_alloc
    jmp kith_hold_output_grown
kith_hold_output_extend:
    mov rdx, rax
    call kith_resize
kith_hold_output_grown:
    test rax, rax
    jz kith_hold_output_done
    mov qword ptr [rbx], rax
    mov rax, qword ptr [rsp+20h]
    mov qword ptr [rbx+16], rax
kith_hold_output_choose:
    mov rcx, qword ptr [rbx]
    mov rdx, qword ptr [rbx+8]
    mov rax, qword ptr [rbx+32]
    test rax, rax
    js kith_hold_output_begin
    add rax, rcx
    mov r8, qword ptr [rax]
    mov r9, r8
    and r9, 1
    cmp r9, r12
    jne kith_hold_output_begin
    lea r8, [r8+rdi*2]
    mov qword ptr [rax], r8
    jmp kith_hold_output_copy
kith_hold_output_begin:
    lea r8, [rdi+rdi]
    or r8, r12
    mov qword ptr [rcx+rdx], r8
    mov qword ptr [rbx+32], rdx
    add rdx, 8
kith_hold_output_copy:
    lea rax, [rdx+rdi]
    mov qword ptr [rbx+8], rax
    add rcx, rdx
    mov rdx, rsi
    mov r8, rdi
    call kith_memcpy
kith_hold_output_done:
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_hold_output ENDP

kith_print_held PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rsi, rcx
    lea rdi, [rcx+rdx]
kith_print_held_loop:
    cmp rsi, rdi
    jae kith_print_held_done
    mov rbx, qword ptr [rsi]
    mov rdx, rbx
    shr rdx, 1
    lea rcx, [rsi+8]
    lea rsi, [rsi+rdx+8]
    test bl, 1
    jnz kith_print_held_error
    call kith_out_put
    jmp kith_print_held_loop
kith_print_held_error:
    call kith_err_put
    jmp kith_print_held_loop
kith_print_held_done:
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_print_held ENDP

kith_finish_chunk PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rbx, rcx
    mov rsi, qword ptr [rdx]
    mov rdi, qword ptr [rdx+8]
    mov qword ptr [rdx], 0
    mov qword ptr [rdx+8], 0
    mov qword ptr [rdx+16], 0
    mov qword ptr [rdx+32], -1
    lea rcx, kith_order_lock
    call AcquireSRWLockExclusive
    shl rbx, 4
    add rbx, qword ptr [kith_job_outputs]
    inc rdi
    mov qword ptr [rbx], rdi
    mov qword ptr [rbx+8], rsi
    mov r12, qword ptr [kith_job_printed]
kith_finish_chunk_loop:
    cmp r12, qword ptr [kith_job+48]
    jae kith_finish_chunk_done
    mov rbx, r12
    shl rbx, 4
    add rbx, qword ptr [kith_job_outputs]
    mov rdx, qword ptr [rbx]
    test rdx, rdx
    jz kith_finish_chunk_done
    mov rsi, qword ptr [rbx+8]
    test rsi, rsi
    jz kith_finish_chunk_advance
    dec rdx
    mov rcx, rsi
    call kith_print_held
    mov rcx, rsi
    call kith_free
kith_finish_chunk_advance:
    inc r12
    jmp kith_finish_chunk_loop
kith_finish_chunk_done:
    mov qword ptr [kith_job_printed], r12
    lea rcx, kith_order_lock
    call ReleaseSRWLockExclusive
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_finish_chunk ENDP

kith_run_chunk PROC
    sub rsp, 28h
    mov r10, rcx
    mov r11, rdx
    mov rax, qword ptr [r10+24]
    mov rcx, rdx
    imul rcx, rax
    mov r9, qword ptr [r10+32]
    cmp rdx, r9
    jae kith_run_chunk_regular
    add rcx, rdx
    inc rax
    jmp kith_run_chunk_start
kith_run_chunk_regular:
    add rcx, r9
kith_run_chunk_start:
    add rcx, qword ptr [r10+16]
    lea r8, [rcx+rax]
    mov r9, qword ptr [r10+40]
    mov r9, qword ptr [r9+r11*8+24]
    mov rdx, rcx
    mov rcx, qword ptr [r10+8]
    call qword ptr [r10]
    add rsp, 28h
    ret
kith_run_chunk ENDP

kith_run_job PROC
    push rbx
    push rsi
    sub rsp, 68h
    mov qword ptr [rsp+30h], 0
    mov qword ptr [rsp+38h], 0
    mov qword ptr [rsp+40h], 0
    mov qword ptr [rsp+50h], -1
    mov qword ptr [rsp+58h], 0
    mov ecx, dword ptr [kith_worker_slot]
    lea rdx, [rsp+30h]
    call TlsSetValue
kith_run_job_loop:
    mov ebx, 1
    lock xadd qword ptr [kith_job_next], rbx
    cmp rbx, qword ptr [kith_job+48]
    jae kith_run_job_done
    mov rcx, qword ptr [kith_job+56]
    mov rdx, rbx
    call kith_chunk_seed
    mov qword ptr [rsp+48h], rax
    mov qword ptr [rsp+58h], rbx
    lea rcx, kith_job
    mov rdx, rbx
    call kith_run_chunk
    mov rcx, rbx
    lea rdx, [rsp+30h]
    call kith_finish_chunk
    jmp kith_run_job_loop
kith_run_job_done:
    mov ecx, dword ptr [kith_worker_slot]
    xor edx, edx
    call TlsSetValue
    add rsp, 68h
    pop rsi
    pop rbx
    ret
kith_run_job ENDP

kith_together_note PROC
    push rbx
    push rsi
    sub rsp, 28h
    test rcx, rcx
    jz kith_together_note_done
    mov rbx, rcx
    lea rsi, kith_note_probe
    lea rax, kith_note_short
    cmp edx, 4
    cmove rsi, rax
    lea rax, kith_note_alone
    cmp edx, 3
    cmove rsi, rax
    lea rax, kith_note_single
    cmp edx, 2
    cmove rsi, rax
    lea rax, kith_note_nested
    cmp edx, 1
    cmove rsi, rax
    lea rcx, kith_note_head
    call kith_print_err
    mov rcx, rbx
    call kith_print_err
    lea rcx, kith_note_middle
    call kith_print_err
    mov rcx, rsi
    call kith_print_err
    lea rcx, kith_note_tail
    call kith_print_err
kith_together_note_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_together_note ENDP

)ASM" R"ASM(
kith_await_turn PROC
    push rbx
    sub rsp, 30h
    mov rbx, rcx
    lea rcx, kith_order_lock
    call AcquireSRWLockExclusive
    mov rax, qword ptr [kith_fail_chunk]
    cmp rax, rbx
    jb kith_await_turn_other
    mov qword ptr [kith_fail_chunk], rbx
    lea rcx, kith_order_lock
    call ReleaseSRWLockExclusive
kith_await_turn_poll:
    lea rcx, kith_order_lock
    call AcquireSRWLockExclusive
    mov rax, qword ptr [kith_fail_chunk]
    mov qword ptr [rsp+20h], rax
    mov rax, qword ptr [kith_job_printed]
    mov qword ptr [rsp+28h], rax
    lea rcx, kith_order_lock
    call ReleaseSRWLockExclusive
    cmp qword ptr [rsp+20h], rbx
    jne kith_await_turn_forever
    cmp qword ptr [rsp+28h], rbx
    jae kith_await_turn_done
    mov ecx, 1
    call Sleep
    jmp kith_await_turn_poll
kith_await_turn_other:
    lea rcx, kith_order_lock
    call ReleaseSRWLockExclusive
kith_await_turn_forever:
    mov ecx, 1000
    call Sleep
    jmp kith_await_turn_forever
kith_await_turn_done:
    add rsp, 30h
    pop rbx
    ret
kith_await_turn ENDP

kith_wake_more PROC
    sub rsp, 28h
    lea rcx, kith_pool_work
    call WakeConditionVariable
    lea rcx, kith_pool_work
    call WakeConditionVariable
    add rsp, 28h
    ret
kith_wake_more ENDP

kith_worker_main PROC
    push rbx
    sub rsp, 20h
    lea rcx, kith_pool_lock
    call AcquireSRWLockExclusive
kith_worker_main_check:
    cmp dword ptr [kith_job_open], 0
    je kith_worker_main_wait
    mov rax, qword ptr [kith_job_joined]
    cmp rax, qword ptr [kith_job_wanted]
    jae kith_worker_main_wait
    mov rcx, qword ptr [kith_job_next]
    cmp rcx, qword ptr [kith_job+48]
    jae kith_worker_main_wait
    inc rax
    mov qword ptr [kith_job_joined], rax
    inc qword ptr [kith_job_inside]
    xor ebx, ebx
    cmp rax, qword ptr [kith_job_wanted]
    setb bl
    lea rcx, kith_pool_lock
    call ReleaseSRWLockExclusive
    test ebx, ebx
    jz kith_worker_main_work
    call kith_wake_more
kith_worker_main_work:
    call kith_run_job
    lea rcx, kith_pool_lock
    call AcquireSRWLockExclusive
    dec qword ptr [kith_job_inside]
    jnz kith_worker_main_check
    lea rcx, kith_pool_idle
    call WakeConditionVariable
    jmp kith_worker_main_check
kith_worker_main_wait:
    lea rcx, kith_pool_work
    lea rdx, kith_pool_lock
    mov r8d, -1
    xor r9d, r9d
    call SleepConditionVariableSRW
    jmp kith_worker_main_check
kith_worker_main ENDP

kith_start_threads PROC
    push rbx
    sub rsp, 30h
    mov rbx, rcx
kith_start_threads_loop:
    cmp qword ptr [kith_pool_threads], rbx
    jae kith_start_threads_done
    xor ecx, ecx
    xor edx, edx
    lea r8, kith_worker_main
    xor r9d, r9d
    mov qword ptr [rsp+20h], 0
    mov qword ptr [rsp+28h], 0
    call CreateThread
    test rax, rax
    jz kith_start_threads_done
    mov rcx, rax
    call CloseHandle
    inc qword ptr [kith_pool_threads]
    jmp kith_start_threads_loop
kith_start_threads_done:
    add rsp, 30h
    pop rbx
    ret
kith_start_threads ENDP

kith_alloc_zero PROC
    push rbx
    sub rsp, 20h
    mov rbx, rcx
    call GetProcessHeap
    mov rcx, rax
    mov edx, 8
    mov r8, rbx
    call HeapAlloc
    add rsp, 20h
    pop rbx
    ret
kith_alloc_zero ENDP

kith_new_parts PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    mov rsi, rdx
    mov rax, rcx
    imul rax, rdx
    lea rcx, [rax+rbx+3]
    shl rcx, 3
    call kith_alloc_zero
    mov qword ptr [rax], rbx
    lea rcx, [rax+24]
    mov qword ptr [rax+8], rcx
    mov qword ptr [rax+16], rbx
    lea rcx, [rax+rbx*8+24]
    shl rsi, 3
    xor edx, edx
kith_new_parts_loop:
    cmp rdx, rbx
    jae kith_new_parts_done
    mov qword ptr [rax+rdx*8+24], rcx
    add rcx, rsi
    inc rdx
    jmp kith_new_parts_loop
kith_new_parts_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_new_parts ENDP

kith_share_job PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    mov rdi, rdx
    mov rbx, r8
    mov rcx, qword ptr [rsi+48]
    shl rcx, 4
    call kith_alloc_zero
    mov r12, rax
    cmp dword ptr [kith_worker_slot], 0
    jge kith_share_job_ready
    call TlsAlloc
    mov dword ptr [kith_worker_slot], eax
kith_share_job_ready:
    mov rax, qword ptr [rsi+48]
    sub rax, rdi
    cmp rax, rbx
    cmova rax, rbx
    dec rax
    mov rbx, rax
    lea rcx, kith_pool_lock
    call AcquireSRWLockExclusive
    lea rdx, kith_job
    xor eax, eax
kith_share_job_copy:
    mov rcx, qword ptr [rsi+rax*8]
    mov qword ptr [rdx+rax*8], rcx
    inc eax
    cmp eax, 8
    jb kith_share_job_copy
    mov qword ptr [kith_job_outputs], r12
    mov qword ptr [kith_job_printed], rdi
    mov qword ptr [kith_job_next], rdi
    mov qword ptr [kith_job_joined], 0
    mov qword ptr [kith_job_inside], 0
    mov qword ptr [kith_job_wanted], rbx
    mov dword ptr [kith_workers_active], 1
    mov dword ptr [kith_job_open], 1
    lea rcx, kith_pool_lock
    call ReleaseSRWLockExclusive
    call kith_wake_more
    mov rcx, rbx
    call kith_start_threads
    call kith_run_job
    lea rcx, kith_pool_lock
    call AcquireSRWLockExclusive
    mov dword ptr [kith_job_open], 0
kith_share_job_settle:
    cmp qword ptr [kith_job_inside], 0
    je kith_share_job_close
    lea rcx, kith_pool_idle
    lea rdx, kith_pool_lock
    mov r8d, -1
    xor r9d, r9d
    call SleepConditionVariableSRW
    jmp kith_share_job_settle
kith_share_job_close:
    mov dword ptr [kith_workers_active], 0
    lea rcx, kith_pool_lock
    call ReleaseSRWLockExclusive
    mov rcx, r12
    call kith_free
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_share_job ENDP

kith_together PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    sub rsp, 88h
    mov qword ptr [rsp+20h], rcx
    mov qword ptr [rsp+28h], rdx
    mov r8, qword ptr [rdx]
    mov r9, qword ptr [rdx+8]
    mov r14, qword ptr [rdx+16]
    mov rbx, qword ptr [rdx+24]
    mov qword ptr [rsp+30h], r8
    xor r12d, r12d
    cmp r8, r9
    jge kith_together_counted
    mov r12, r9
    sub r12, r8
kith_together_counted:
    mov r13d, 256
    test bl, 1
    jz kith_together_divide
    mov r13d, 4096
kith_together_divide:
    mov rsi, r12
    cmp rsi, r13
    cmova rsi, r13
    mov rcx, rsi
    mov rdx, r14
    call kith_new_parts
    mov qword ptr [rsp+48h], rax
    test rsi, rsi
    jz kith_together_finished
    mov rax, r12
    xor edx, edx
    div rsi
    mov qword ptr [rsp+38h], rax
    mov qword ptr [rsp+40h], rdx
    mov qword ptr [rsp+50h], rsi
    call kith_rand_state
    mov rdi, rax
    mov rax, qword ptr [rdi]
    mov qword ptr [rsp+58h], rax
    xor r14d, r14d
    cmp r12, r13
    setb r14b
    xor r12d, r12d
    call kith_worker_context
    test rax, rax
    mov eax, 1
    jnz kith_together_explain
    cmp rsi, 1
    mov eax, 2
    je kith_together_explain
    test bl, 2
    jz kith_together_workers
    test r14d, r14d
    mov eax, 4
    jnz kith_together_explain
kith_together_workers:
    mov r13, rbx
    shr r13, 8
    jz kith_together_default
    cmp r13, 2
    mov eax, 3
    jb kith_together_explain
    test bl, 1
    jnz kith_together_share
    test r14d, r14d
    jnz kith_together_share
    jmp kith_together_measure
kith_together_default:
    mov r13d, 256
    test bl, 1
    jnz kith_together_share
    mov r13, qword ptr [kith_cpu_count]
    test r13, r13
    jnz kith_together_known
    call kith_sys_cpu
    mov qword ptr [kith_cpu_count], rax
    mov r13, rax
kith_together_known:
    cmp r13, 2
    mov eax, 3
    jb kith_together_explain
    test r14d, r14d
    jnz kith_together_share
kith_together_measure:
    mov rcx, qword ptr [rsp+58h]
    xor edx, edx
    call kith_chunk_seed
    mov qword ptr [rdi], rax
    lea rcx, [rsp+60h]
    call QueryPerformanceCounter
    lea rcx, [rsp+20h]
    xor edx, edx
    call kith_run_chunk
    lea rcx, [rsp+68h]
    call QueryPerformanceCounter
    lea rcx, [rsp+70h]
    call QueryPerformanceFrequency
    mov r12d, 1
    mov rax, qword ptr [rsp+70h]
    xor edx, edx
    mov r8d, 25000
    div r8
    mov rcx, qword ptr [rsp+68h]
    sub rcx, qword ptr [rsp+60h]
    imul rcx, rcx, 255
    cmp rcx, rax
    mov eax, 5
    jb kith_together_explain
kith_together_share:
    lea rcx, [rsp+20h]
    mov rdx, r12
    mov r8, r13
    call kith_share_job
    jmp kith_together_settle
kith_together_explain:
    test bl, 4
    jz kith_together_serial
    mov rcx, qword ptr [rsp+28h]
    mov rcx, qword ptr [rcx+32]
    mov edx, eax
    call kith_together_note
kith_together_serial:
    cmp r12, rsi
    jae kith_together_settle
    mov rcx, qword ptr [rsp+58h]
    mov rdx, r12
    call kith_chunk_seed
    mov qword ptr [rdi], rax
    lea rcx, [rsp+20h]
    mov rdx, r12
    call kith_run_chunk
    inc r12
    jmp kith_together_serial
kith_together_settle:
    mov rcx, qword ptr [rsp+58h]
    mov rdx, rsi
    call kith_chunk_seed
    mov qword ptr [rdi], rax
kith_together_finished:
    mov rax, qword ptr [rsp+48h]
    add rsp, 88h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_together ENDP
)ASM";
}
}
