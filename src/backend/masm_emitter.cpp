#include "masm_emitter.hpp"
#include "../frontend/ast_walk.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <sstream>

namespace kith {
static const char* inPlaceMnemonic(const std::string& op) {
    if (op == "+") return "add";
    if (op == "-") return "sub";
    if (op == "*") return "imul";
    if (op == "&") return "and";
    if (op == "|") return "or";
    if (op == "^") return "xor";
    return nullptr;
}

static const char* shiftMnemonic(const std::string& op) {
    if (op == "<<") return "shl";
    if (op == ">>") return "sar";
    if (op == ">>>") return "shr";
    return nullptr;
}

static bool keepsRcxUnchanged(const Expr& expression) {
    if (expression.type == ValueType::Float) return false;
    switch (expression.kind) {
        case Expr::Kind::Integer:
        case Expr::Kind::Name:
            return true;
        case Expr::Kind::Unary:
            return expression.left && keepsRcxUnchanged(*expression.left);
        default:
            return false;
    }
}

std::string MasmEmitter::emit(const Program& program) {
    code_.str(""); code_.clear();
    data_.str(""); data_.clear();
    stringLabels_.clear();
    functionParameterTypes_.clear();
    structsByName_.clear();
    functionNames_.clear();
    processModuleActive_ = program.modules.count("process") != 0;
    drawModuleActive_ = program.modules.count("draw") != 0;
    nextString_ = 0;
    nextLabel_ = 0;
    currentLoopDepth_ = 0;
    loopStack_.clear();

    for (const auto& definition : program.structs)
        structsByName_[definition.name] = definition;
    for (const auto& function : program.functions) {
        functionParameterTypes_[function.name] = function.parameterTypes;
        functionNames_.insert(function.name);
    }
    for (const auto& function : program.functions) emitFunction(function);

    std::ostringstream result;
    result << "option casemap:none\n"
           << "EXTERN __ImageBase:BYTE\n"
           << "EXTERN GetStdHandle:PROC\n"
           << "EXTERN WriteFile:PROC\n"
           << "EXTERN GetConsoleMode:PROC\n"
           << "EXTERN ReadFile:PROC\n"
           << "EXTERN CreateFileA:PROC\n"
           << "EXTERN GetFileSizeEx:PROC\n"
           << "EXTERN GetFileAttributesA:PROC\n"
           << "EXTERN SetFilePointerEx:PROC\n"
           << commandImports()
           << workerImports()
           << "EXTERN CloseHandle:PROC\n"
           << "EXTERN lstrlenA:PROC\n"
           << "EXTERN Sleep:PROC\n"
           << "EXTERN QueryPerformanceCounter:PROC\n"
           << "EXTERN QueryPerformanceFrequency:PROC\n"
           << "EXTERN GetSystemTimeAsFileTime:PROC\n"
           << "EXTERN GetLocalTime:PROC\n"
           << "EXTERN ShellExecuteA:PROC\n"
           << "EXTERN ExitProcess:PROC\n"
           << "EXTERN GetCurrentProcessId:PROC\n"
           << "EXTERN GetProcessHeap:PROC\n"
           << "EXTERN GetEnvironmentVariableA:PROC\n"
           << "EXTERN SetEnvironmentVariableA:PROC\n"
           << "EXTERN DeleteFileA:PROC\n"
           << "EXTERN CreateProcessA:PROC\n"
           << "EXTERN WaitForSingleObject:PROC\n"
           << "EXTERN GetExitCodeProcess:PROC\n"
           << "EXTERN WSAStartup:PROC\n"
           << "EXTERN getaddrinfo:PROC\n"
           << "EXTERN freeaddrinfo:PROC\n"
           << "EXTERN inet_ntoa:PROC\n"
           << "EXTERN WSACleanup:PROC\n"
           << "EXTERN socket:PROC\n"
           << "EXTERN connect:PROC\n"
           << "EXTERN send:PROC\n"
           << "EXTERN recv:PROC\n"
           << "EXTERN closesocket:PROC\n"
           << "EXTERN bind:PROC\n"
           << "EXTERN listen:PROC\n"
           << "EXTERN accept:PROC\n"
           << "EXTERN MoveFileA:PROC\n"
           << "EXTERN CopyFileA:PROC\n"
           << "EXTERN FindFirstFileA:PROC\n"
           << "EXTERN FindNextFileA:PROC\n"
           << "EXTERN FindClose:PROC\n"
           << "EXTERN GetCommandLineA:PROC\n"
           << "EXTERN lstrcpyA:PROC\n"
           << "EXTERN HeapAlloc:PROC\n"
           << "EXTERN HeapReAlloc:PROC\n"
           << "EXTERN HeapFree:PROC\n"
           << "EXTERN VirtualProtect:PROC\n"
           << "EXTERN VirtualQuery:PROC\n"
           << "EXTERN GetTickCount64:PROC\n"
           << "EXTERN GetSystemInfo:PROC\n"
           << "EXTERN GetComputerNameA:PROC\n"
           << "EXTERN PeekMessageA:PROC\n"
           << "EXTERN TranslateMessage:PROC\n"
           << "EXTERN DispatchMessageA:PROC\n";
    if (processModuleActive_)
        result << "EXTERN OpenProcess:PROC\n"
               << "EXTERN CreateToolhelp32Snapshot:PROC\n"
               << "EXTERN Process32First:PROC\n"
               << "EXTERN Process32Next:PROC\n"
               << "EXTERN K32EnumProcessModules:PROC\n"
               << "EXTERN K32GetModuleBaseNameA:PROC\n"
               << "EXTERN K32GetModuleInformation:PROC\n"
               << "EXTERN ReadProcessMemory:PROC\n"
               << "EXTERN WriteProcessMemory:PROC\n"
               << "EXTERN IsWow64Process:PROC\n"
               << "EXTERN TerminateProcess:PROC\n"
               << "EXTERN lstrcmpiA:PROC\n";
    if (drawModuleActive_)
        result << "EXTERN GetModuleHandleA:PROC\n"
               << "EXTERN GetSystemMetrics:PROC\n"
               << "EXTERN RegisterClassExA:PROC\n"
               << "EXTERN CreateWindowExA:PROC\n"
               << "EXTERN ShowWindow:PROC\n"
               << "EXTERN UpdateWindow:PROC\n"
               << "EXTERN DefWindowProcA:PROC\n"
               << "EXTERN UpdateLayeredWindow:PROC\n"
               << "EXTERN GetLastError:PROC\n"
               << "EXTERN GetDC:PROC\n"
               << "EXTERN ReleaseDC:PROC\n"
               << "EXTERN CreateCompatibleDC:PROC\n"
               << "EXTERN CreateDIBSection:PROC\n"
               << "EXTERN SelectObject:PROC\n"
               << "EXTERN DeleteObject:PROC\n"
               << "EXTERN DeleteDC:PROC\n"
               << "EXTERN FindWindowA:PROC\n"
               << "EXTERN GetClientRect:PROC\n"
               << "EXTERN ClientToScreen:PROC\n"
               << "EXTERN SetWindowPos:PROC\n"
               << "EXTERN IsWindow:PROC\n"
               << "EXTERN IsWindowVisible:PROC\n"
               << "EXTERN FindWindowExA:PROC\n"
               << "EXTERN GetWindowThreadProcessId:PROC\n"
               << "EXTERN GetProcessId:PROC\n"
               << "EXTERN ReadProcessMemory:PROC\n";
    result << "includelib kernel32.lib\n";
    result << "includelib shell32.lib\n";
    if (drawModuleActive_)
        result << "includelib user32.lib\n"
               << "includelib gdi32.lib\n";
    result << "\n.data\n";
    result << "kith_net_table dq 1024 dup(0)\n"
           << "kith_index_text_a db \": error: list position \", 0\n"
           << "kith_index_text_b db \" is outside the list of length \", 0\n"
           << "kith_index_text_c db 10, \"  help: Check the position against .length before "
              "using it.\", 10, 0\n"
           << "kith_char_index_text_a db \": error: text position \", 0\n"
           << "kith_char_index_text_b db \" is outside the text of length \", 0\n"
           << "kith_char_index_text_c db 10, \"  help: Check the position against .length "
              "before using it.\", 10, 0\n"
           << "kith_divide_text db \": error: division by zero\", 10, \"  help: Check the "
              "divisor before dividing, such as if divisor != 0.\", 10, 0\n";
    result << workerData() << data_.str();
    for (const auto& function : program.functions) {
        if (!function.topLevel) continue;
        for (std::size_t i = 0; i < function.slotGlobal.size(); ++i)
            if (function.slotGlobal[i]) result << "kith_global_" << function.slotNames[i] << " dq 0\n";
    }
    if (processModuleActive_)
        result << "\nkith_process_table dq 64 dup(0)\n"
               << "kith_process_wide dq 64 dup(0)\n"
               << "kith_process_moduleinfo dq 3 dup(0)\n";
    if (drawModuleActive_)
        result << "\nkith_draw_hwnd dq 0\n"
               << "kith_draw_host dq 0\n"
               << "kith_draw_host_pid dd 0\n"
               << "kith_draw_hdc_screen dq 0\n"
               << "kith_draw_hdc_mem dq 0\n"
               << "kith_draw_hbmp dq 0\n"
               << "kith_draw_bits dq 0\n"
               << "kith_draw_width dd 0\n"
               << "kith_draw_height dd 0\n"
               << "kith_draw_pitch dd 0\n"
               << "kith_draw_origin_x dd 0\n"
               << "kith_draw_origin_y dd 0\n"
               << "kith_draw_ready dd 0\n"
               << "kith_draw_last_error dd 0\n"
               << "kith_draw_class_atom dw 0\n"
               << "kith_draw_class_name db \"KithDrawOverlay\", 0\n"
               << "kith_draw_err_prefix db \"draw.ensure error: \", 0\n"
               << "align 8\n"
               << "kith_draw_wndclass db 80 dup(0)\n"
               << "kith_draw_bmi db 40 dup(0)\n"
               << "kith_draw_blend db 8 dup(0)\n"
               << "kith_draw_ppt db 8 dup(0)\n"
               << "kith_draw_size db 8 dup(0)\n"
               << "kith_draw_msg db 48 dup(0)\n"
               << "kith_draw_rect db 16 dup(0)\n"
               << "kith_draw_point db 8 dup(0)\n"
               << "kith_draw_matrix_raw db 64 dup(0)\n"
               << "kith_draw_matrix dq 16 dup(0)\n"
               << "kith_proj_x_value dq 0\n"
               << "kith_proj_y_value dq 0\n"
               << "kith_draw_rpm_read dq 0\n";
    result << "\nkith_sleep_msg db 48 dup(0)\n"
           << "kith_newline db 13, 10, 0\n"
           << "kith_decimal db 46, 0\n"
           << "kith_minus db 45, 0\n"
           << "kith_billion dq 041CDCD6500000000h\n"
           << "kith_half dq 03FE0000000000000h\n"
           << "kith_float_wide dq 043ABC16D674EC800h\n"

           << "kith_qpc_frequency dq 0\n"
           << "kith_timer_start_tick dq 0\n"
           << "kith_timer_unit dq 1\n"
           << "kith_timer_scale_ms dq 0408F400000000000h\n"
           << "kith_timer_scale_100 dq 04059000000000000h\n"
           << "kith_timer_prefix db \"elapsed: \", 0\n"
           << "kith_note_head db \"note: the together loop at \", 0\n"
           << "kith_note_middle db \" runs serially: \", 0\n"
           << "kith_note_tail db 13, 10, 0\n"
           << "kith_note_nested db \"it is inside another together loop\", 0\n"
           << "kith_note_single db \"it has only one round\", 0\n"
           << "kith_note_alone db \"there is only one worker (one core, or KITH_WORKERS=1)\", 0\n"
           << "kith_note_short db \"its rounds are too short to gain anything\", 0\n"
           << "kith_note_probe db \"the first round was so short that workers would not pay off\", 0\n"
           << "kith_zero db \"0\", 0\n"
           << "kith_empty_string db 0\n"
           << "kith_shell_open db \"cmd.exe /d /s /c \", 34, 0\n"
           << "kith_shell_close db 34, 0\n"
           << "kith_reply_head db \"HTTP/1.0 200 OK\", 13, 10, \"Content-Length: \", 0\n"
           << "kith_reply_tail db 13, 10, \"Connection: close\", 13, 10, 13, 10, 0\n"
           << "kith_listen_fail_head db \"error: cannot listen on port \", 0\n"
           << "kith_listen_fail_tail db \" (another program is using it, or it is not allowed)\", 13, 10, 0\n"
           << "kith_timer_ms_suffix db \" ms\", 13, 10, 0\n"
           << "kith_timer_s_suffix db \" s\", 13, 10, 0\n"
           << "kith_timer_ns_suffix db \" ns\", 13, 10, 0\n"
           << "kith_math_one dq 03FF0000000000000h\n"
           << "kith_math_pi dq 0400921FB54442D18h\n"
           << "kith_math_tau dq 0401921FB54442D18h\n"
           << "kith_math_e dq 04005BF0A8B145769h\n"
           << "kith_math_ln2 dq 03FE62E42FEFA39EFh\n"
           << "kith_math_log2e dq 03FF71547652B82FEh\n"
           << "kith_math_log10e dq 03FDBCB7B1526E50Eh\n"
           << "kith_math_deg2rad dq 03F91DF46A2529D39h\n"
           << "kith_math_rad2deg dq 0404CA5DC1A63C1F8h\n"
           << "kith_rand_seed dq 09E3779B97F4A7C15h\n"
           << "kith_rand_unit dq 03CA0000000000000h\n"
           << "kith_argc dq 0\n"
           << "kith_argv dq 64 dup(0)\n"
           << "kith_cmdline db 32768 dup(0)\n"
           << "align 16\n"
           << "kith_math_abs_mask dq 07FFFFFFFFFFFFFFFh, 07FFFFFFFFFFFFFFFh\n"
           << "kith_math_sign_mask dq 08000000000000000h, 0\n"
           << "kith_out_used dq 0\n"
           << "kith_out_mode dd -1\n\n"
           << ".data?\n"
           << "align 16\n"
           << "kith_out_buffer db 65536 dup(?)\n\n"
           << ".code\nPUBLIC kith_start, kith_fn_main\n";
    result << "kith_start PROC\n"
           << "    sub rsp, 28h\n"
           << "    call kith_init_args\n"
           << "    call " << functionLabel("main") << "\n"
           << "    mov dword ptr [rsp+20h], eax\n"
           << "    call kith_out_flush\n"
           << "    mov ecx, dword ptr [rsp+20h]\n"
           << "    call ExitProcess\n"
           << "    int 3\n"
           << "kith_start ENDP\n\n";
    result << R"ASM(
kith_init_args PROC
    sub rsp, 28h
    call GetCommandLineA
    lea rcx, kith_cmdline
    mov rdx, rax
    call lstrcpyA
    lea rsi, [kith_cmdline]
    lea rdi, [kith_cmdline]
    lea r10, [kith_argv]
    xor r8d, r8d
kith_args_next:
    mov al, byte ptr [rsi]
    cmp al, 32
    je kith_args_space
    cmp al, 9
    je kith_args_space
    test al, al
    jz kith_args_done
    cmp r8d, 64
    jae kith_args_done
    mov r9, r8
    shl r9, 3
    add r9, r10
    mov qword ptr [r9], rdi
    inc r8d
    cmp al, 34
    jne kith_args_plain
    inc rsi
kith_args_quoted:
    mov al, byte ptr [rsi]
    test al, al
    jz kith_args_end_token
    cmp al, 34
    je kith_args_end_quote
    mov byte ptr [rdi], al
    inc rsi
    inc rdi
    jmp kith_args_quoted
kith_args_end_quote:
    inc rsi
kith_args_end_token:
    mov al, byte ptr [rsi]
    mov byte ptr [rdi], 0
    inc rdi
    cmp al, 32
    je kith_args_advance
    cmp al, 9
    je kith_args_advance
    jmp kith_args_next
kith_args_advance:
    inc rsi
    jmp kith_args_next
kith_args_plain:
    mov al, byte ptr [rsi]
    test al, al
    jz kith_args_end_token
    cmp al, 32
    je kith_args_end_token
    cmp al, 9
    je kith_args_end_token
    mov byte ptr [rdi], al
    inc rsi
    inc rdi
    jmp kith_args_plain
kith_args_space:
    inc rsi
    jmp kith_args_next
kith_args_done:
    mov qword ptr [kith_argc], r8
    add rsp, 28h
    ret
kith_init_args ENDP

kith_args_count PROC
    mov rax, qword ptr [kith_argc]
    ret
kith_args_count ENDP

kith_args_at PROC
    cmp rcx, 0
    jl kith_args_at_fail
    cmp rcx, qword ptr [kith_argc]
    jae kith_args_at_fail
    lea rax, [kith_argv]
    mov rax, qword ptr [rax+rcx*8]
    ret
kith_args_at_fail:
    lea rax, kith_empty_string
    ret
kith_args_at ENDP
)ASM";
    result << code_.str();
    result << R"ASM(
kith_time_nanos PROC
    sub rsp, 48h
    lea rcx, [rsp+20h]
    call QueryPerformanceCounter
    mov rcx, qword ptr [kith_qpc_frequency]
    test rcx, rcx
    jnz kith_time_nanos_frequency_ready
    lea rcx, [rsp+28h]
    call QueryPerformanceFrequency
    mov rcx, qword ptr [rsp+28h]
    mov qword ptr [kith_qpc_frequency], rcx
kith_time_nanos_frequency_ready:
    mov rax, qword ptr [rsp+20h]
    xor edx, edx
    div rcx
    mov r8, rax
    mov rax, rdx
    mov r10, 1000000000
    mul r10
    div rcx
    mov rdx, r8
    imul rdx, rdx, 1000000000
    add rax, rdx
    add rsp, 48h
    ret
kith_time_nanos ENDP

kith_time_micros PROC
    sub rsp, 48h
    lea rcx, [rsp+20h]
    call QueryPerformanceCounter
    mov rcx, qword ptr [kith_qpc_frequency]
    test rcx, rcx
    jnz kith_time_micros_frequency_ready
    lea rcx, [rsp+28h]
    call QueryPerformanceFrequency
    mov rcx, qword ptr [rsp+28h]
    mov qword ptr [kith_qpc_frequency], rcx
kith_time_micros_frequency_ready:
    mov rax, qword ptr [rsp+20h]
    xor edx, edx
    div rcx
    mov r8, rax
    mov rax, rdx
    mov r10, 1000000
    mul r10
    div rcx
    mov rdx, r8
    imul rdx, rdx, 1000000
    add rax, rdx
    add rsp, 48h
    ret
kith_time_micros ENDP

kith_time_ticks PROC
    sub rsp, 28h
    lea rcx, [rsp+20h]
    call QueryPerformanceCounter
    mov rax, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_time_ticks ENDP

kith_time_frequency PROC
    mov rax, qword ptr [kith_qpc_frequency]
    test rax, rax
    jnz kith_time_frequency_ready
    sub rsp, 28h
    lea rcx, [rsp+20h]
    call QueryPerformanceFrequency
    mov rax, qword ptr [rsp+20h]
    mov qword ptr [kith_qpc_frequency], rax
    add rsp, 28h
kith_time_frequency_ready:
    ret
kith_time_frequency ENDP

kith_timer_start PROC
    sub rsp, 28h
    mov qword ptr [kith_timer_unit], rcx
    lea rcx, [rsp+20h]
    call QueryPerformanceCounter
    mov rax, qword ptr [rsp+20h]
    mov qword ptr [kith_timer_start_tick], rax
    add rsp, 28h
    ret
kith_timer_start ENDP

kith_timer_stop PROC
    sub rsp, 68h
    lea rcx, [rsp+20h]
    call QueryPerformanceCounter
    mov rax, qword ptr [rsp+20h]
    sub rax, qword ptr [kith_timer_start_tick]
    mov qword ptr [rsp+28h], rax
    call kith_time_frequency
    mov qword ptr [rsp+30h], rax
    lea rcx, kith_timer_prefix
    call kith_print
    mov rax, qword ptr [kith_timer_unit]
    cmp rax, 3
    je kith_timer_stop_ns
    cmp rax, 2
    je kith_timer_stop_s

kith_timer_stop_ms:
    cvtsi2sd xmm0, qword ptr [rsp+28h]
    cvtsi2sd xmm1, qword ptr [rsp+30h]
    divsd xmm0, xmm1
    mulsd xmm0, qword ptr [kith_timer_scale_ms]
    call kith_print_f64_2
    lea rcx, kith_timer_ms_suffix
    call kith_print
    jmp kith_timer_stop_done

kith_timer_stop_s:
    cvtsi2sd xmm0, qword ptr [rsp+28h]
    cvtsi2sd xmm1, qword ptr [rsp+30h]
    divsd xmm0, xmm1
    call kith_print_f64_2
    lea rcx, kith_timer_s_suffix
    call kith_print
    jmp kith_timer_stop_done

kith_timer_stop_ns:
    mov rax, qword ptr [rsp+28h]
    xor edx, edx
    div qword ptr [rsp+30h]
    mov qword ptr [rsp+38h], rax
    mov qword ptr [rsp+40h], rdx
    mov rax, qword ptr [rsp+40h]
    mov r10, 1000000000
    mul r10
    div qword ptr [rsp+30h]
    mov qword ptr [rsp+40h], rax
    mov rax, qword ptr [rsp+38h]
    imul rax, rax, 1000000000
    add rax, qword ptr [rsp+40h]
    mov rcx, rax
    call kith_print_i64
    lea rcx, kith_timer_ns_suffix
    call kith_print

kith_timer_stop_done:
    add rsp, 68h
    ret
kith_timer_stop ENDP

kith_out_write PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 40h
    mov rsi, rcx
    mov rdi, rdx
    mov ecx, -11
    call GetStdHandle
    mov rbx, rax
kith_out_write_loop:
    test rdi, rdi
    jle kith_out_write_done
    mov dword ptr [rsp+30h], 0
    mov qword ptr [rsp+20h], 0
    lea r9, [rsp+30h]
    mov r8d, edi
    mov rdx, rsi
    mov rcx, rbx
    call WriteFile
    test eax, eax
    jz kith_out_write_done
    mov eax, dword ptr [rsp+30h]
    test eax, eax
    jz kith_out_write_done
    add rsi, rax
    sub rdi, rax
    jmp kith_out_write_loop
kith_out_write_done:
    add rsp, 40h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_out_write ENDP

kith_out_flush_now PROC
    sub rsp, 28h
    mov rdx, qword ptr [kith_out_used]
    test rdx, rdx
    jz kith_out_flush_now_done
    mov qword ptr [kith_out_used], 0
    lea rcx, kith_out_buffer
    call kith_out_write
kith_out_flush_now_done:
    add rsp, 28h
    ret
kith_out_flush_now ENDP

kith_out_flush PROC
    sub rsp, 28h
    call kith_worker_context
    test rax, rax
    jnz kith_out_flush_skip
    call kith_out_flush_now
kith_out_flush_skip:
    add rsp, 28h
    ret
kith_out_flush ENDP

kith_out_line_buffered PROC
    sub rsp, 38h
    mov eax, dword ptr [kith_out_mode]
    test eax, eax
    jns kith_out_line_buffered_done
    mov ecx, -11
    call GetStdHandle
    mov rcx, rax
    lea rdx, [rsp+20h]
    call GetConsoleMode
    test eax, eax
    setne al
    movzx eax, al
    mov dword ptr [kith_out_mode], eax
kith_out_line_buffered_done:
    add rsp, 38h
    ret
kith_out_line_buffered ENDP

kith_out_put PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 30h
    mov rsi, rcx
    mov rbx, rdx
    mov rdx, 65536
    sub rdx, qword ptr [kith_out_used]
    cmp rbx, rdx
    jbe kith_out_put_append
    call kith_out_flush_now
    cmp rbx, 65536
    jbe kith_out_put_append
    mov rcx, rsi
    mov rdx, rbx
    call kith_out_write
    jmp kith_out_put_done
kith_out_put_append:
    mov rax, qword ptr [kith_out_used]
    lea rdi, kith_out_buffer
    add rdi, rax
    add rax, rbx
    mov qword ptr [kith_out_used], rax
    xor edx, edx
    test rbx, rbx
    jz kith_out_put_copy
    cmp byte ptr [rsi+rbx-1], 10
    sete dl
kith_out_put_copy:
    mov qword ptr [rsp+20h], rdx
    mov rcx, rbx
    rep movsb
    cmp qword ptr [rsp+20h], 0
    je kith_out_put_done
    call kith_out_line_buffered
    test eax, eax
    jz kith_out_put_done
    call kith_out_flush_now
kith_out_put_done:
    add rsp, 30h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_out_put ENDP

kith_print PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call lstrlenA
    mov esi, eax
    call kith_worker_context
    test rax, rax
    jnz kith_print_hold
    mov rcx, rbx
    mov rdx, rsi
    call kith_out_put
    jmp kith_print_done
kith_print_hold:
    mov rcx, rax
    xor edx, edx
    mov r8, rbx
    mov r9, rsi
    call kith_hold_output
kith_print_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_print ENDP

kith_err_put PROC
    sub rsp, 48h
    mov qword ptr [rsp+28h], rcx
    mov qword ptr [rsp+30h], rdx
    call kith_out_flush_now
    mov ecx, -12
    call GetStdHandle
    mov rcx, rax
    mov rdx, qword ptr [rsp+28h]
    mov r8d, dword ptr [rsp+30h]
    lea r9, [rsp+38h]
    mov qword ptr [rsp+20h], 0
    call WriteFile
    add rsp, 48h
    ret
kith_err_put ENDP

kith_print_err PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call lstrlenA
    mov esi, eax
    call kith_worker_context
    test rax, rax
    jnz kith_print_err_hold
    mov rcx, rbx
    mov rdx, rsi
    call kith_err_put
    jmp kith_print_err_done
kith_print_err_hold:
    mov rcx, rax
    mov edx, 1
    mov r8, rbx
    mov r9, rsi
    call kith_hold_output
kith_print_err_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_print_err ENDP

kith_sleep PROC
    push rbx
    push rsi
    sub rsp, 38h
    mov ebx, ecx
    call kith_out_flush
    call kith_worker_context
    test rax, rax
    jz kith_sleep_start
    mov ecx, ebx
    call Sleep
    jmp kith_sleep_done
kith_sleep_start:
    call GetTickCount64
    mov rsi, rax
    mov eax, ebx
    add rsi, rax
kith_sleep_loop:
    lea rcx, kith_sleep_msg
    xor edx, edx
    xor r8d, r8d
    xor r9d, r9d
    mov dword ptr [rsp+20h], 1
    call PeekMessageA
    test eax, eax
    jz kith_sleep_check
    lea rcx, kith_sleep_msg
    call TranslateMessage
    lea rcx, kith_sleep_msg
    call DispatchMessageA
    jmp kith_sleep_loop
kith_sleep_check:
    call GetTickCount64
    cmp rax, rsi
    jae kith_sleep_done
    mov rcx, rsi
    sub rcx, rax
    cmp rcx, 8
    jbe kith_sleep_short
    mov ecx, 8
    call Sleep
    jmp kith_sleep_loop
kith_sleep_short:
    test rcx, rcx
    jz kith_sleep_done
    call Sleep
    jmp kith_sleep_loop
kith_sleep_done:
    add rsp, 38h
    pop rsi
    pop rbx
    ret
kith_sleep ENDP

kith_print_i64 PROC
    sub rsp, 48h
    mov rax, rcx
    lea r9, [rsp+71]
    mov byte ptr [r9], 0
    xor r10d, r10d
    test rax, rax
    jge kith_number_magnitude
    mov r10d, 1
    neg rax
kith_number_magnitude:
kith_number_digit:
    xor edx, edx
    mov r11d, 10
    div r11
    add dl, 48
    dec r9
    mov byte ptr [r9], dl
    test rax, rax
    jne kith_number_digit
    test r10d, r10d
    jz kith_number_ready
    dec r9
    mov byte ptr [r9], 45
kith_number_ready:
    mov rcx, r9
    call kith_print
    add rsp, 48h
    ret
kith_print_i64 ENDP

kith_print_err_i64 PROC
    sub rsp, 48h
    mov rax, rcx
    lea r9, [rsp+71]
    mov byte ptr [r9], 0
    xor r10d, r10d
    test rax, rax
    jge kith_number_err_magnitude
    mov r10d, 1
    neg rax
kith_number_err_magnitude:
kith_number_err_digit:
    xor edx, edx
    mov r11d, 10
    div r11
    add dl, 48
    dec r9
    mov byte ptr [r9], dl
    test rax, rax
    jne kith_number_err_digit
    test r10d, r10d
    jz kith_number_err_ready
    dec r9
    mov byte ptr [r9], 45
kith_number_err_ready:
    mov rcx, r9
    call kith_print_err
    add rsp, 48h
    ret
kith_print_err_i64 ENDP

)ASM" R"ASM(
kith_write_digits PROC
    mov r9, rdx
    mov rax, rdx
    xor r10d, r10d
    mov r11d, 10
kith_wd_count:
    inc r10
    xor edx, edx
    div r11
    test rax, rax
    jnz kith_wd_count
    cmp r10, r8
    jae kith_wd_sized
    mov r10, r8
kith_wd_sized:
    lea r8, [rcx+r10]
    mov rax, r9
    mov r9, r8
kith_wd_fill:
    xor edx, edx
    div r11
    add dl, 48
    dec r9
    mov byte ptr [r9], dl
    cmp r9, rcx
    jne kith_wd_fill
    mov rax, r8
    ret
kith_write_digits ENDP

kith_float_text PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 170h
    mov rdi, rcx
    mov rsi, rcx
    movq rax, xmm0
    mov rdx, 7FF0000000000000h
    mov r8, rax
    and r8, rdx
    cmp r8, rdx
    jne kith_ftext_finite
    mov r8, 000FFFFFFFFFFFFFh
    test rax, r8
    jz kith_ftext_infinite
    mov dword ptr [rsi], 006E616Eh
    mov eax, 3
    jmp kith_ftext_return
kith_ftext_infinite:
    test rax, rax
    jns kith_ftext_plus
    mov dword ptr [rsi], 666E692Dh
    mov byte ptr [rsi+4], 0
    mov eax, 4
    jmp kith_ftext_return
kith_ftext_plus:
    mov dword ptr [rsi], 00666E69h
    mov eax, 3
    jmp kith_ftext_return
kith_ftext_finite:
    test rax, rax
    jns kith_ftext_unsigned
    mov byte ptr [rsi], 45
    inc rsi
    btr rax, 63
kith_ftext_unsigned:
    movq xmm0, rax
    ucomisd xmm0, qword ptr [kith_float_wide]
    jae kith_ftext_wide
    cvttsd2si rbx, xmm0
    cvtsi2sd xmm1, rbx
    subsd xmm0, xmm1
    mulsd xmm0, qword ptr [kith_billion]
    addsd xmm0, qword ptr [kith_half]
    cvttsd2si rax, xmm0
    cmp rax, 1000000000
    jne kith_ftext_narrow
    xor eax, eax
    inc rbx
kith_ftext_narrow:
    mov qword ptr [rsp+168h], rax
    mov rcx, rsi
    mov rdx, rbx
    mov r8d, 1
    call kith_write_digits
    mov rsi, rax
    jmp kith_ftext_point
kith_ftext_wide:
    mov qword ptr [rsp+168h], 0
    mov rcx, rax
    shr rcx, 52
    sub rcx, 1075
    mov qword ptr [rsp+160h], rcx
    mov rdx, 000FFFFFFFFFFFFFh
    and rax, rdx
    bts rax, 52
    xor edx, edx
    mov r8, 1000000000
    div r8
    mov qword ptr [rsp+20h], rdx
    mov qword ptr [rsp+28h], rax
    mov ebx, 2
kith_ftext_grow:
    mov rcx, qword ptr [rsp+160h]
    test rcx, rcx
    jle kith_ftext_print_wide
    cmp rcx, 29
    jbe kith_ftext_step
    mov ecx, 29
kith_ftext_step:
    sub qword ptr [rsp+160h], rcx
    xor r11d, r11d
    xor r10d, r10d
    mov r8, 1000000000
kith_ftext_limb:
    mov rax, qword ptr [rsp+20h+r10*8]
    shl rax, cl
    add rax, r11
    xor edx, edx
    div r8
    mov qword ptr [rsp+20h+r10*8], rdx
    mov r11, rax
    inc r10
    cmp r10, rbx
    jb kith_ftext_limb
    test r11, r11
    jz kith_ftext_grow
    mov qword ptr [rsp+20h+rbx*8], r11
    inc rbx
    jmp kith_ftext_grow
kith_ftext_print_wide:
    dec rbx
    mov rcx, rsi
    mov rdx, qword ptr [rsp+20h+rbx*8]
    mov r8d, 1
    call kith_write_digits
    mov rsi, rax
kith_ftext_lower:
    test rbx, rbx
    jz kith_ftext_point
    dec rbx
    mov rcx, rsi
    mov rdx, qword ptr [rsp+20h+rbx*8]
    mov r8d, 9
    call kith_write_digits
    mov rsi, rax
    jmp kith_ftext_lower
kith_ftext_point:
    mov byte ptr [rsi], 46
    lea rcx, [rsi+1]
    mov rdx, qword ptr [rsp+168h]
    mov r8d, 9
    call kith_write_digits
    lea r9, [rcx+1]
kith_ftext_trim:
    cmp rax, r9
    jbe kith_ftext_trim_done
    cmp byte ptr [rax-1], 48
    jne kith_ftext_trim_done
    dec rax
    jmp kith_ftext_trim
kith_ftext_trim_done:
    mov byte ptr [rax], 0
    sub rax, rdi
kith_ftext_return:
    add rsp, 170h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_float_text ENDP

kith_print_f64 PROC
    sub rsp, 188h
    lea rcx, [rsp+20h]
    call kith_float_text
    lea rcx, [rsp+20h]
    call kith_print
    add rsp, 188h
    ret
kith_print_f64 ENDP

kith_print_err_f64 PROC
    sub rsp, 188h
    lea rcx, [rsp+20h]
    call kith_float_text
    lea rcx, [rsp+20h]
    call kith_print_err
    add rsp, 188h
    ret
kith_print_err_f64 ENDP

kith_print_f64_2 PROC
    sub rsp, 48h
    cvttsd2si rax, xmm0
    mov qword ptr [rsp+20h], rax
    cvtsi2sd xmm1, rax
    subsd xmm0, xmm1
    mulsd xmm0, qword ptr [kith_timer_scale_100]
    addsd xmm0, qword ptr [kith_half]
    cvttsd2si rax, xmm0
    cmp rax, 100
    jne kith_print_f64_2_fraction_ready
    xor eax, eax
    inc qword ptr [rsp+20h]
kith_print_f64_2_fraction_ready:
    mov qword ptr [rsp+28h], rax
    mov rcx, qword ptr [rsp+20h]
    call kith_print_i64
    lea rcx, kith_decimal
    call kith_print
    mov rax, qword ptr [rsp+28h]
    cmp rax, 10
    jae kith_print_f64_2_no_leading_zero
    lea rcx, kith_zero
    call kith_print
kith_print_f64_2_no_leading_zero:
    mov rcx, qword ptr [rsp+28h]
    call kith_print_i64
    add rsp, 48h
    ret
kith_print_f64_2 ENDP

kith_alloc PROC
    sub rsp, 38h
    mov qword ptr [rsp+40], rcx
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, qword ptr [rsp+40]
    call HeapAlloc
    add rsp, 38h
    ret
kith_alloc ENDP

kith_array_make PROC
    push rbx
    sub rsp, 20h
    mov rbx, rcx
    lea rcx, [rbx*8+24]
    call kith_alloc
    test rax, rax
    jz kith_array_make_done
    mov qword ptr [rax], rbx
    lea rcx, [rax+24]
    mov qword ptr [rax+8], rcx
    mov qword ptr [rax+16], rbx
kith_array_make_done:
    add rsp, 20h
    pop rbx
    ret
kith_array_make ENDP

kith_array_new PROC
    push rbx
    push rdi
    push rsi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    test rbx, rbx
    jns kith_array_new_size_ok
    xor ebx, ebx
kith_array_new_size_ok:
    mov rcx, rbx
    call kith_array_make
    test rax, rax
    jz kith_array_new_done
    mov r8, rax
    lea rdi, [rax+24]
    mov rcx, rbx
    mov rax, rsi
    cld
    rep stosq
    mov rax, r8
kith_array_new_done:
    add rsp, 20h
    pop rsi
    pop rdi
    pop rbx
    ret
kith_array_new ENDP

kith_array_free PROC
    push rbx
    sub rsp, 20h
    test rcx, rcx
    jz kith_array_free_done
    mov rbx, rcx
    lea rax, [rcx+24]
    mov rcx, qword ptr [rcx+8]
    cmp rax, rcx
    je kith_array_free_header
    call kith_free
kith_array_free_header:
    mov rcx, rbx
    call kith_free
kith_array_free_done:
    add rsp, 20h
    pop rbx
    ret
kith_array_free ENDP

kith_array_read PROC
    mov rcx, qword ptr [rcx+8]
    mov rax, qword ptr [rcx+rdx*8]
    ret
kith_array_read ENDP

kith_array_write PROC
    mov rcx, qword ptr [rcx+8]
    mov qword ptr [rcx+rdx*8], r8
    mov rax, r8
    ret
kith_array_write ENDP

)ASM" R"ASM(
kith_array_at PROC
    cmp rdx, qword ptr [rcx]
    jae kith_index_fail
    mov rcx, qword ptr [rcx+8]
    mov rax, qword ptr [rcx+rdx*8]
    ret
kith_array_at ENDP

kith_array_put PROC
    cmp rdx, qword ptr [rcx]
    jae kith_array_put_bad
    mov rcx, qword ptr [rcx+8]
    mov qword ptr [rcx+rdx*8], r8
    mov rax, r8
    ret
kith_array_put_bad:
    mov r8, r9
    jmp kith_index_fail
kith_array_put ENDP

kith_divide PROC
    mov rax, rcx
    cmp rdx, -1
    je kith_divide_negate
    test rdx, rdx
    jz kith_divide_zero
    mov rcx, rdx
    cqo
    idiv rcx
    ret
kith_divide_negate:
    neg rax
    ret
kith_divide_zero:
    mov rcx, r8
    jmp kith_divide_fail
kith_divide ENDP

kith_remainder PROC
    mov rax, rcx
    cmp rdx, -1
    je kith_remainder_none
    test rdx, rdx
    jz kith_remainder_zero
    mov rcx, rdx
    cqo
    idiv rcx
    mov rax, rdx
    ret
kith_remainder_none:
    xor eax, eax
    ret
kith_remainder_zero:
    mov rcx, r8
    jmp kith_divide_fail
kith_remainder ENDP

kith_divide_fail PROC
    sub rsp, 28h
    lea rdx, kith_divide_text
    call kith_string_concat
    mov rcx, rax
    call kith_fail
    int 3
kith_divide_fail ENDP

kith_index_fail PROC
    sub rsp, 48h
    mov qword ptr [rsp+20h], r8
    mov rax, qword ptr [rcx]
    mov qword ptr [rsp+28h], rax
    mov rcx, rdx
    call kith_string_from_int
    mov qword ptr [rsp+30h], rax
    mov rcx, qword ptr [rsp+28h]
    call kith_string_from_int
    mov qword ptr [rsp+38h], rax
    mov rcx, qword ptr [rsp+20h]
    lea rdx, kith_index_text_a
    call kith_string_concat
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_index_text_b
    call kith_string_concat
    mov rcx, rax
    mov rdx, qword ptr [rsp+38h]
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_index_text_c
    call kith_string_concat
    mov rcx, rax
    call kith_fail
    int 3
kith_index_fail ENDP

kith_char_index_fail PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rdx
    mov rsi, r8
    call lstrlenA
    mov rdi, rax
    mov rcx, rbx
    call kith_string_from_int
    mov rbx, rax
    mov rcx, rdi
    call kith_string_from_int
    mov rdi, rax
    mov rcx, rsi
    lea rdx, kith_char_index_text_a
    call kith_string_concat
    mov rcx, rax
    mov rdx, rbx
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_char_index_text_b
    call kith_string_concat
    mov rcx, rax
    mov rdx, rdi
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_char_index_text_c
    call kith_string_concat
    mov rcx, rax
    call kith_fail
    int 3
kith_char_index_fail ENDP

kith_char_at PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    mov rdi, r8
    call lstrlenA
    cmp rsi, rax
    jae kith_char_at_bad
    mov rcx, 2
    call kith_alloc
    test rax, rax
    jz kith_char_at_bad2
    movzx r10d, byte ptr [rbx+rsi]
    mov byte ptr [rax], r10b
    mov byte ptr [rax+1], 0
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_char_at_bad:
    mov rcx, rbx
    mov rdx, rsi
    mov r8, rdi
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    jmp kith_char_index_fail
kith_char_at_bad2:
    xor eax, eax
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_char_at ENDP

)ASM" R"ASM(
kith_array_reserve PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    mov rax, qword ptr [rbx+8]
    mov rsi, qword ptr [rbx+16]
    cmp rsi, rdx
    jae kith_reserve_done
    lea rsi, [rsi*2+4]
    cmp rsi, rdx
    jae kith_reserve_sized
    mov rsi, rdx
kith_reserve_sized:
    lea rcx, [rbx+24]
    cmp rax, rcx
    je kith_reserve_move
    mov rcx, rax
    lea rdx, [rsi*8]
    call kith_resize
    test rax, rax
    jz kith_reserve_done
    jmp kith_reserve_store
kith_reserve_move:
    lea rcx, [rsi*8]
    call kith_alloc
    test rax, rax
    jz kith_reserve_done
    mov qword ptr [rsp+20h], rax
    mov rcx, rax
    mov rdx, qword ptr [rbx+8]
    mov r8, qword ptr [rbx]
    shl r8, 3
    call kith_memcpy
    mov rax, qword ptr [rsp+20h]
kith_reserve_store:
    mov qword ptr [rbx+8], rax
    mov qword ptr [rbx+16], rsi
kith_reserve_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_array_reserve ENDP

kith_array_push PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    mov rsi, rdx
    mov rdx, qword ptr [rcx]
    inc rdx
    call kith_array_reserve
    test rax, rax
    jz kith_push_done
    mov rcx, qword ptr [rbx]
    mov qword ptr [rax+rcx*8], rsi
    inc rcx
    mov qword ptr [rbx], rcx
    mov rax, rbx
kith_push_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_array_push ENDP

kith_array_pop PROC
    mov rax, qword ptr [rcx]
    test rax, rax
    jz kith_pop_empty
    dec rax
    mov qword ptr [rcx], rax
    mov rdx, qword ptr [rcx+8]
    mov rax, qword ptr [rdx+rax*8]
    ret
kith_pop_empty:
    test edx, edx
    jz kith_pop_zero
    lea rax, kith_empty_string
    ret
kith_pop_zero:
    xor eax, eax
    ret
kith_array_pop ENDP

kith_array_concat PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rsi, rcx
    mov rdi, rdx
    mov rbx, qword ptr [rdi]
    mov rdx, qword ptr [rsi]
    add rdx, rbx
    call kith_array_reserve
    test rax, rax
    jz kith_concat_done
    mov rcx, qword ptr [rsi]
    lea rcx, [rax+rcx*8]
    mov rdx, qword ptr [rdi+8]
    mov r8, rbx
    shl r8, 3
    call kith_memcpy
    add qword ptr [rsi], rbx
    mov rax, rsi
kith_concat_done:
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_array_concat ENDP

kith_array_slice PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    mov rdi, rdx
    mov r12, r8
    mov rbx, qword ptr [rsi]
    test rdi, rdi
    js kith_slice_empty
    test r12, r12
    jle kith_slice_empty
    cmp rdi, rbx
    jae kith_slice_empty
    mov rax, rbx
    sub rax, rdi
    cmp r12, rax
    jbe kith_slice_sized
    mov r12, rax
kith_slice_sized:
    mov rcx, r12
    call kith_array_make
    test rax, rax
    jz kith_slice_fail
    mov qword ptr [rsp+20h], rax
    mov qword ptr [rax], r12
    lea rcx, [rax+24]
    mov rdx, qword ptr [rsi+8]
    lea rdx, [rdx+rdi*8]
    mov r8, r12
    shl r8, 3
    call kith_memcpy
    mov rax, qword ptr [rsp+20h]
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_slice_empty:
    xor ecx, ecx
    call kith_array_make
    test rax, rax
    jz kith_slice_fail
    mov qword ptr [rax], 0
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_slice_fail:
    xor eax, eax
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_array_slice ENDP

kith_free PROC
    sub rsp, 38h
    mov qword ptr [rsp+40], rcx
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, qword ptr [rsp+40]
    call HeapFree
    add rsp, 38h
    ret
kith_free ENDP

kith_memcpy PROC
    push rsi
    push rdi
    mov rdi, rcx
    mov rsi, rdx
    mov rcx, r8
    cld
    rep movsb
    pop rdi
    pop rsi
    xor eax, eax
    ret
kith_memcpy ENDP

kith_resize PROC
    sub rsp, 58h
    mov qword ptr [rsp+40h], rcx
    mov qword ptr [rsp+48h], rdx
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, qword ptr [rsp+40h]
    mov r9, qword ptr [rsp+48h]
    call HeapReAlloc
    add rsp, 58h
    ret
kith_resize ENDP

kith_memset PROC
    push rdi
    mov rdi, rcx
    mov rcx, rdx
    xor eax, eax
    cld
    rep stosb
    pop rdi
    xor eax, eax
    ret
kith_memset ENDP

kith_memfill PROC
    push rdi
    mov rdi, rcx
    mov rcx, rdx
    mov rax, r8
    cld
    rep stosb
    pop rdi
    xor eax, eax
    ret
kith_memfill ENDP

kith_read_string PROC
    push rsi
    push rdi
    push rbx
    sub rsp, 20h
    mov rsi, rcx
    xor ecx, ecx
kith_read_string_scan:
    cmp rcx, 65536
    jae kith_read_string_fail
    cmp byte ptr [rsi+rcx], 0
    je kith_read_string_found
    inc rcx
    jmp kith_read_string_scan
kith_read_string_found:
    mov rbx, rcx
    lea rcx, [rbx+1]
    call kith_alloc
    test rax, rax
    jz kith_read_string_fail
    mov rdi, rax
    mov rdx, rax
    mov rcx, rbx
    inc rcx
    cld
    rep movsb
    mov rax, rdx
    add rsp, 20h
    pop rbx
    pop rdi
    pop rsi
    ret
kith_read_string_fail:
    lea rax, kith_empty_string
    add rsp, 20h
    pop rbx
    pop rdi
    pop rsi
    ret
kith_read_string ENDP

kith_write_string PROC
    push rsi
    push rdi
    push rbx
    sub rsp, 20h
    mov rsi, rdx
    mov rdi, rcx
    xor ecx, ecx
kith_write_string_len:
    cmp byte ptr [rsi+rcx], 0
    je kith_write_string_copy
    inc rcx
    cmp rcx, 65535
    jb kith_write_string_len
kith_write_string_copy:
    mov rbx, rcx
    cld
    rep movsb
    mov byte ptr [rdi], 0
    mov rax, rbx
    add rsp, 20h
    pop rbx
    pop rdi
    pop rsi
    ret
kith_write_string ENDP

kith_memcmp PROC
    push rsi
    push rdi
    mov rsi, rcx
    mov rdi, rdx
    mov rcx, r8
kith_memcmp_loop:
    test rcx, rcx
    jz kith_memcmp_equal
    movzx eax, byte ptr [rsi]
    movzx r10d, byte ptr [rdi]
    cmp eax, r10d
    jb kith_memcmp_less
    ja kith_memcmp_greater
    inc rsi
    inc rdi
    dec rcx
    jmp kith_memcmp_loop
kith_memcmp_less:
    mov rax, -1
    jmp kith_memcmp_done
kith_memcmp_greater:
    mov rax, 1
    jmp kith_memcmp_done
kith_memcmp_equal:
    xor eax, eax
kith_memcmp_done:
    pop rdi
    pop rsi
    ret
kith_memcmp ENDP
)ASM";
    result << fileRuntime();
    result << commandRuntime();
    result << workerRuntime();
    result << stringRuntime();
    result << mathRuntime();
    if (processModuleActive_) result << processRuntime();
    if (drawModuleActive_) result << drawRuntime();
    result << "END\n";
    return result.str();
}

void MasmEmitter::emitFunction(const Function& function) {
    currentFunction_ = &function;
    pickRegs(function);
    const int frame = frameSize(function);
    code_ << functionLabel(function.name) << " PROC\n"
          << "    push rbp\n"
          << "    mov rbp, rsp\n";
    if (frame > 0)
        code_ << "    sub rsp, " << frame << "\n";
    if (usedRegs_.size() % 2) code_ << "    sub rsp, 8\n";
    for (const auto& saved : usedRegs_) code_ << "    push " << saved << "\n";
    if (needShadow_) code_ << "    sub rsp, 32\n";
    const char* argumentRegisters[] = {"rcx", "rdx", "r8", "r9"};
    const char* floatRegisters[] = {"xmm0", "xmm1", "xmm2", "xmm3"};
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        const auto slot = function.slots.at(function.parameters[i]);
        const int local = (slot + 1) * 8;
        const bool isFloat = i < function.parameterTypes.size() &&
            function.parameterTypes[i] == ValueType::Float;
        const char* home = isFloat ? nullptr : slotReg(slot);
        if (i < 4) {
            if (isFloat) {
                code_ << "    movsd qword ptr [rbp-" << local << "], "
                      << floatRegisters[i] << "\n";
            } else if (home) {
                code_ << "    mov " << home << ", " << argumentRegisters[i] << "\n";
            } else {
                code_ << "    mov qword ptr [rbp-" << local << "], "
                      << argumentRegisters[i] << "\n";
            }
        } else if (home) {
            code_ << "    mov rax, qword ptr [rbp+" << (16 + static_cast<int>(i) * 8) << "]\n"
                  << "    mov " << home << ", rax\n";
        } else {
            code_ << "    mov rax, qword ptr [rbp+" << (16 + static_cast<int>(i) * 8) << "]\n"
                  << "    mov qword ptr [rbp-" << local << "], rax\n";
        }
    }
    code_ << "\n";
    emitStatements(function, function.body);
    const bool implicitReturn = function.name != "main" &&
        !function.body.empty() &&
        function.body.back()->kind == Stmt::Kind::Expression &&
        function.body.back()->expression;
    if (!alwaysReturns(function.body)) {
        if (!implicitReturn) code_ << "    xor eax, eax\n";
        emitEpilogue();
    }
    code_ << functionLabel(function.name) << " ENDP\n\n";
}

void MasmEmitter::emitStatements(const Function& function, const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) emitStatement(function, *statement);
}

void MasmEmitter::emitNewSlots(const Function& function, const Expr& call, int depth) {
    const std::string begin = newLabel("new_slots");
    const std::string done = newLabel("new_slots_end");
    const int list = tempOffset(function, depth);
    const int index = tempOffset(function, depth + 1);
    emitExpression(function, *call.arguments[0], depth + 3);
    if (call.arguments[0]->type == ValueType::Float) code_ << "    cvttsd2si rax, xmm0\n";
    code_ << "    mov rcx, rax\n"
          << "    xor edx, edx\n"
          << "    call kith_array_new\n"
          << "    mov qword ptr [rbp-" << list << "], rax\n"
          << "    mov qword ptr [rbp-" << index << "], 0\n"
          << begin << ":\n"
          << "    mov rcx, qword ptr [rbp-" << list << "]\n"
          << "    mov rdx, qword ptr [rbp-" << index << "]\n"
          << "    cmp rdx, qword ptr [rcx]\n"
          << "    jge " << done << "\n";
    emitExpression(function, *call.arguments[1], depth + 3);
    code_ << "    mov r8, rax\n"
          << "    mov rcx, qword ptr [rbp-" << list << "]\n"
          << "    mov rdx, qword ptr [rbp-" << index << "]\n"
          << "    call kith_array_write\n"
          << "    inc qword ptr [rbp-" << index << "]\n"
          << "    jmp " << begin << "\n"
          << done << ":\n"
          << "    mov rax, qword ptr [rbp-" << list << "]\n";
}

void MasmEmitter::emitStatement(const Function& function, const Stmt& statement) {
    switch (statement.kind) {
        case Stmt::Kind::Assign: {
            if (statement.target && statement.target->kind == Expr::Kind::Index) {
                emitExpression(function, *statement.expression, 3);
                if (statement.expression->type == ValueType::Float)
                    code_ << "    movq rax, xmm0\n";
                else if (statement.target->type == ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n    movq rax, xmm0\n";
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, 0) << "], rax\n";
                emitExpression(function, *statement.target->left, 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, 1) << "], rax\n";
                emitExpression(function, *statement.target->right, 3);
                if (statement.target->right->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rdx, rax\n"
                      << "    mov r8, qword ptr [rbp-" << tempOffset(function, 0) << "]\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, 1) << "]\n"
                      << "    lea r9, " << addString(placeName(statement.target->pos)) << "\n"
                      << "    call kith_array_put\n";
                break;
            }
            if (statement.target) {
                emitExpression(function, *statement.expression, 1);
                if (statement.expression->type == ValueType::Float)
                    code_ << "    movq rax, xmm0\n";
                else if (statement.target->type == ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n    movq rax, xmm0\n";
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, 0) << "], rax\n";
                emitExpression(function, *statement.target->left, 1);
                const int fieldIndex = statement.target->fieldIndex >= 0
                    ? statement.target->fieldIndex : 0;
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, 0) << "]\n"
                      << "    mov qword ptr [rax+" << (fieldIndex * 8) << "], rcx\n";
                break;
            }
            const Expr* selfRight = nullptr;
            const char* selfOp = nullptr;
            const char* selfHome = nullptr;
            std::string selfMem;
            if (statement.expression->kind == Expr::Kind::Binary &&
                inPlaceMnemonic(statement.expression->text) &&
                statement.expression->left && statement.expression->right &&
                statement.expression->left->kind == Expr::Kind::Name &&
                statement.expression->left->text == statement.name &&
                statement.expression->type == ValueType::Integer) {
                const auto selfSlot = function.slots.find(statement.name);
                if (selfSlot != function.slots.end() &&
                    static_cast<std::size_t>(selfSlot->second) < function.slotTypes.size() &&
                    function.slotTypes[static_cast<std::size_t>(selfSlot->second)] == ValueType::Integer) {
                    const char* home = slotReg(selfSlot->second);
                    const bool rightConst = statement.expression->right->kind == Expr::Kind::Integer &&
                        statement.expression->right->integer >= -2147483648LL &&
                        statement.expression->right->integer <= 2147483647LL;
                    const char* rightHome = nameReg(function, *statement.expression->right);
                    if (home && (rightConst || rightHome)) {
                        selfOp = statement.expression->text.c_str();
                        selfHome = home;
                        selfRight = statement.expression->right.get();
                    } else if (!home && statement.expression->text != "*" &&
                        (rightConst || rightHome)) {
                        selfMem = slotMemory(selfSlot->second);
                        selfOp = statement.expression->text.c_str();
                        selfHome = selfMem.c_str();
                        selfRight = statement.expression->right.get();
                    }
                }
            }
            if (selfOp && selfRight) {
                const char* mnemonic = inPlaceMnemonic(selfOp);
                if (selfRight->kind == Expr::Kind::Integer) {
                    const auto imm = selfRight->integer;
                    if (*selfOp == '*')
                        code_ << "    imul " << selfHome << ", " << selfHome << ", " << imm << "\n";
                    else
                        code_ << "    " << mnemonic << " " << selfHome << ", " << imm << "\n";
                } else {
                    code_ << "    " << mnemonic << " " << selfHome << ", "
                          << nameReg(function, *selfRight) << "\n";
                }
                break;
            }
            if (statement.expression->kind == Expr::Kind::Unary &&
                statement.expression->text == "-" && statement.expression->left &&
                statement.expression->left->kind == Expr::Kind::Name &&
                statement.expression->left->text == statement.name &&
                statement.expression->type == ValueType::Integer) {
                const auto selfSlot = function.slots.find(statement.name);
                if (selfSlot != function.slots.end() &&
                    static_cast<std::size_t>(selfSlot->second) < function.slotTypes.size() &&
                    function.slotTypes[static_cast<std::size_t>(selfSlot->second)] == ValueType::Integer) {
                    const char* home = slotReg(selfSlot->second);
                    if (home) {
                        code_ << "    neg " << home << "\n";
                    } else {
                        code_ << "    neg " << slotMemory(selfSlot->second) << "\n";
                    }
                    break;
                }
            }
            emitExpression(function, *statement.expression);
            const auto slot = function.slots.at(statement.name);
            if (static_cast<std::size_t>(slot) < function.slotTypes.size() &&
                function.slotTypes[static_cast<std::size_t>(slot)] == ValueType::Float) {
                if (statement.expression->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                code_ << "    movsd " << slotMemory(slot) << ", xmm0\n";
            } else {
                storeSlot(slot);
            }
            break;
        }
        case Stmt::Kind::Expression:
            emitExpression(function, *statement.expression);
            break;
        case Stmt::Kind::Return: {
            const Expr* tail = statement.expression &&
                statement.expression->kind == Expr::Kind::Call &&
                functionNames_.count(statement.expression->text) &&
                !structsByName_.count(statement.expression->text) &&
                statement.expression->arguments.size() <= 4
                ? statement.expression.get() : nullptr;
            if (tail) {
                emitUserCall(function, *tail, 0, functionLabel(tail->text));
                break;
            }
            if (statement.expression) emitExpression(function, *statement.expression);
            else code_ << "    xor eax, eax\n";
            emitEpilogue();
            break;
        }
        case Stmt::Kind::Break:
            if (!loopStack_.empty())
                code_ << "    jmp " << loopStack_.back().breakLabel << "\n";
            break;
        case Stmt::Kind::Continue:
            if (!loopStack_.empty())
                code_ << "    jmp " << loopStack_.back().continueLabel << "\n";
            break;
        case Stmt::Kind::While: {
            const std::string begin = newLabel("while_begin");
            const std::string done = newLabel("while_end");
            loopStack_.push_back({begin, done});
            code_ << "    align 16\n"
                  << begin << ":\n";
            const bool condJump = statement.expression->type != ValueType::Float &&
                emitCondJump(function, *statement.expression, done, 0);
            if (!condJump) {
                emitExpression(function, *statement.expression);
                emitTruthyTest(statement.expression->type, done);
            }
            emitStatements(function, statement.body);
            code_ << "    jmp " << begin << "\n"
                  << done << ":\n";
            loopStack_.pop_back();
            break;
        }
        case Stmt::Kind::For: {
            const std::string begin = newLabel("for_begin");
            const std::string cont = newLabel("for_continue");
            const std::string done = newLabel("for_end");
            if (statement.initializer)
                emitStatement(function, *statement.initializer);
            loopStack_.push_back({cont, done});
            code_ << "    align 16\n"
                  << begin << ":\n";
            if (statement.expression) {
                const bool condJump = statement.expression->type != ValueType::Float &&
                    emitCondJump(function, *statement.expression, done, 0);
                if (!condJump) {
                    emitExpression(function, *statement.expression);
                    emitTruthyTest(statement.expression->type, done);
                }
            }
            emitStatements(function, statement.body);
            code_ << cont << ":\n";
            if (statement.step)
                emitStatement(function, *statement.step);
            code_ << "    jmp " << begin << "\n"
                  << done << ":\n";
            loopStack_.pop_back();
            break;
        }
        case Stmt::Kind::Repeat: {
            const std::string begin = newLabel("repeat_begin");
            const std::string cont = newLabel("repeat_continue");
            const std::string done = newLabel("repeat_end");
            const int offset = loopOffset(function, currentLoopDepth_);
            emitExpression(function, *statement.expression);
            code_ << "    mov qword ptr [rbp-" << offset << "], rax\n"
                  << "    align 16\n"
                  << begin << ":\n"
                  << "    cmp qword ptr [rbp-" << offset << "], 0\n"
                  << "    jle " << done << "\n";
            ++currentLoopDepth_;
            loopStack_.push_back({cont, done});
            emitStatements(function, statement.body);
            loopStack_.pop_back();
            --currentLoopDepth_;
            code_ << cont << ":\n"
                  << "    dec qword ptr [rbp-" << offset << "]\n"
                  << "    jmp " << begin << "\n"
                  << done << ":\n";
            break;
        }
        case Stmt::Kind::Block:
            emitStatements(function, statement.body);
            break;
        case Stmt::Kind::If: {
            const std::string done = newLabel("if_end");
            for (const auto& branch : statement.branches) {
                const std::string next = newLabel("if_next");
                const bool condJump = branch.condition->type != ValueType::Float &&
                    emitCondJump(function, *branch.condition, next, 0);
                if (!condJump) {
                    emitExpression(function, *branch.condition);
                    if (branch.condition->type == ValueType::Float) {
                        code_ << "    xorpd xmm1, xmm1\n"
                              << "    ucomisd xmm0, xmm1\n"
                              << "    je " << next << "\n";
                    } else {
                        code_ << "    test rax, rax\n"
                              << "    jz " << next << "\n";
                    }
                }
                emitStatements(function, branch.body);
                if (!alwaysReturns(branch.body)) code_ << "    jmp " << done << "\n";
                code_ << next << ":\n";
            }
            emitStatements(function, statement.elseBody);
            code_ << done << ":\n";
            break;
        }
    }
}

void MasmEmitter::emitExpression(const Function& function, const Expr& expression, int depth) {
    switch (expression.kind) {
        case Expr::Kind::Integer:
            if (expression.integer == std::numeric_limits<std::int64_t>::min())
                code_ << "    mov rax, 8000000000000000h\n";
            else
                code_ << "    mov rax, " << expression.integer << "\n";
            break;
        case Expr::Kind::Float: {
            const std::uint64_t bits = std::bit_cast<std::uint64_t>(expression.floating);
            std::ostringstream hexadecimal;
            hexadecimal << std::uppercase << std::hex << std::setw(16)
                        << std::setfill('0') << bits;
            const std::string digits = hexadecimal.str();
            code_ << "    mov rax, ";
            if (digits.front() >= 'A' && digits.front() <= 'F') code_ << "0";
            code_ << digits << "h\n"
                  << "    movq xmm0, rax\n";
            break;
        }
        case Expr::Kind::String: {
            if (expression.stringParts.size() == 1 && !expression.stringParts[0].expression) {
                code_ << "    lea rax, " << addString(expression.stringParts[0].text) << "\n";
            } else {
                emitStringValue(function, expression, depth);
            }
            break;
        }
        case Expr::Kind::Name: {
            const auto found = function.slots.find(expression.text);
            if (found != function.slots.end()) {
                const auto slot = static_cast<std::size_t>(found->second);
                if (slot < function.slotTypes.size() &&
                    function.slotTypes[slot] == ValueType::Float)
                    code_ << "    movsd xmm0, " << slotMemory(found->second) << "\n";
                else
                    loadSlot(found->second);
            } else code_ << "    xor eax, eax\n";
            break;
        }
        case Expr::Kind::Unary:
            emitExpression(function, *expression.left, depth);
            if (expression.text == "-") {
                if (expression.left->type == ValueType::Float)
                    code_ << "    pcmpeqd xmm1, xmm1\n    psllq xmm1, 63\n    xorpd xmm0, xmm1\n";
                else
                    code_ << "    neg rax\n";
            } else if (expression.text == "!") {
                code_ << "    test rax, rax\n    sete al\n    movzx rax, al\n";
            } else if (expression.text == "~") {
                code_ << "    not rax\n";
            }
            break;
        case Expr::Kind::Binary: {
            if (expression.text == "&&") {
                const std::string falseLabel = newLabel("and_false");
                const std::string doneLabel = newLabel("and_done");
                emitExpression(function, *expression.left, depth);
                emitTruthyTest(expression.left->type, falseLabel);
                emitExpression(function, *expression.right, depth);
                emitTruthyTest(expression.right->type, falseLabel);
                code_ << "    mov rax, 1\n"
                      << "    jmp " << doneLabel << "\n"
                      << falseLabel << ":\n"
                      << "    xor eax, eax\n"
                      << doneLabel << ":\n";
                break;
            }
            if (expression.text == "||") {
                const std::string trueLabel = newLabel("or_true");
                const std::string doneLabel = newLabel("or_done");
                const auto jumpIfTrue = [&](ValueType type) {
                    if (type == ValueType::Float)
                        code_ << "    xorpd xmm1, xmm1\n"
                              << "    ucomisd xmm0, xmm1\n"
                              << "    jne " << trueLabel << "\n";
                    else
                        code_ << "    test rax, rax\n"
                              << "    jnz " << trueLabel << "\n";
                };
                emitExpression(function, *expression.left, depth);
                jumpIfTrue(expression.left->type);
                emitExpression(function, *expression.right, depth);
                jumpIfTrue(expression.right->type);
                code_ << "    xor eax, eax\n"
                      << "    jmp " << doneLabel << "\n"
                      << trueLabel << ":\n"
                      << "    mov rax, 1\n"
                      << doneLabel << ":\n";
                break;
            }
            const bool floatOperands = expression.left->type == ValueType::Float ||
                                       expression.right->type == ValueType::Float;
            if (floatOperands) {
                emitExpression(function, *expression.left, depth);
                if (expression.left->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth) << "], xmm0\n";
                emitExpression(function, *expression.right, depth + 1);
                if (expression.right->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                code_ << "    movsd xmm1, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
                const bool comparison = expression.text == "==" || expression.text == "!=" ||
                    expression.text == "<" || expression.text == "<=" ||
                    expression.text == ">" || expression.text == ">=";
                if (comparison) {
                    const bool flipped = expression.text == "<" || expression.text == "<=";
                    code_ << (flipped ? "    ucomisd xmm0, xmm1\n" : "    ucomisd xmm1, xmm0\n");
                    if (expression.text == "==") code_ << "    sete al\n    setnp cl\n    and al, cl\n";
                    else if (expression.text == "!=") code_ << "    setne al\n    setp cl\n    or al, cl\n";
                    else if (expression.text == "<" || expression.text == ">") code_ << "    seta al\n";
                    else code_ << "    setae al\n";
                    code_ << "    movzx rax, al\n";
                } else {
                    if (expression.text == "+") code_ << "    addsd xmm1, xmm0\n";
                    else if (expression.text == "-") code_ << "    subsd xmm1, xmm0\n";
                    else if (expression.text == "*") code_ << "    mulsd xmm1, xmm0\n";
                    else if (expression.text == "/") code_ << "    divsd xmm1, xmm0\n";
                    code_ << "    movapd xmm0, xmm1\n";
                }
            } else {
                const bool stringOperands = expression.left->type == ValueType::String &&
                    expression.right->type == ValueType::String;
                if (stringOperands) {
                    emitExpression(function, *expression.left, depth);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.right, depth + 1);
                    code_ << "    mov rdx, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    call kith_string_compare\n"
                          << "    test rax, rax\n";
                    if (expression.text == "==") code_ << "    sete al\n";
                    else if (expression.text == "!=") code_ << "    setne al\n";
                    else if (expression.text == "<") code_ << "    setl al\n";
                    else if (expression.text == "<=") code_ << "    setle al\n";
                    else if (expression.text == ">") code_ << "    setg al\n";
                    else if (expression.text == ">=") code_ << "    setge al\n";
                    code_ << "    movzx rax, al\n";
                    break;
                }
                const bool rightConst = expression.right->kind == Expr::Kind::Integer &&
                    expression.right->integer >= -2147483648LL &&
                    expression.right->integer <= 2147483647LL;
                const bool constRightOp = rightConst && expression.text != "/" &&
                    expression.text != "%";
                if (constRightOp) {
                    const bool checkOp = expression.text == "==" || expression.text == "!=" ||
                        expression.text == "<" || expression.text == "<=" ||
                        expression.text == ">" || expression.text == ">=";
                    const char* leftHome = checkOp ? nameReg(function, *expression.left) : nullptr;
                    const auto imm = expression.right->integer;
                    if (leftHome) {
                        code_ << "    cmp " << leftHome << ", " << imm << "\n";
                    } else {
                        emitExpression(function, *expression.left, depth);
                        if (checkOp) code_ << "    cmp rax, " << imm << "\n";
                    }
                    if (checkOp) {
                        if (expression.text == "==") code_ << "    sete al\n";
                        else if (expression.text == "!=") code_ << "    setne al\n";
                        else if (expression.text == "<") code_ << "    setl al\n";
                        else if (expression.text == "<=") code_ << "    setle al\n";
                        else if (expression.text == ">") code_ << "    setg al\n";
                        else if (expression.text == ">=") code_ << "    setge al\n";
                        code_ << "    movzx rax, al\n";
                    } else if (expression.text == "+") {
                        code_ << "    add rax, " << imm << "\n";
                    } else if (expression.text == "-") {
                        code_ << "    sub rax, " << imm << "\n";
                    } else if (expression.text == "*") {
                        code_ << "    imul rax, rax, " << imm << "\n";
                    } else if (expression.text == "&") {
                        code_ << "    and rax, " << imm << "\n";
                    } else if (expression.text == "|") {
                        code_ << "    or rax, " << imm << "\n";
                    } else if (expression.text == "^") {
                        code_ << "    xor rax, " << imm << "\n";
                    } else if (const char* shift = shiftMnemonic(expression.text)) {
                        code_ << "    " << shift << " rax, " << (imm & 63) << "\n";
                    }
                    break;
                }
                const bool keepLeftInRcx =
                    expression.text != "/" && expression.text != "%" &&
                    keepsRcxUnchanged(*expression.right);
                const char* spare = (depth == 0 && !keepLeftInRcx && spillReg() &&
                    expression.text != "/" && expression.text != "%") ? spillReg() : nullptr;
                emitExpression(function, *expression.left, depth);
                if (keepLeftInRcx) {
                    code_ << "    mov rcx, rax\n";
                } else if (spare) {
                    code_ << "    mov " << spare << ", rax\n";
                } else {
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                }
                emitExpression(function, *expression.right, depth + 1);
                if (expression.text == "/" || expression.text == "%") {
                    code_ << "    mov rdx, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    lea r8, " << addString(placeName(expression.pos)) << "\n"
                          << "    call " << (expression.text == "/" ? "kith_divide" : "kith_remainder")
                          << "\n";
                } else {
                    const char* leftOp = "rcx";
                    if (spare) {
                        leftOp = spare;
                    } else if (!keepLeftInRcx) {
                        code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
                    }
                    if (expression.text == "+") code_ << "    add rax, " << leftOp << "\n";
                    else if (expression.text == "-") {
                        if (spare)
                            code_ << "    sub " << spare << ", rax\n"
                                  << "    mov rax, " << spare << "\n";
                        else
                            code_ << "    sub rcx, rax\n    mov rax, rcx\n";
                    }
                    else if (expression.text == "*") code_ << "    imul rax, " << leftOp << "\n";
                    else if (expression.text == "&") code_ << "    and rax, " << leftOp << "\n";
                    else if (expression.text == "|") code_ << "    or rax, " << leftOp << "\n";
                    else if (expression.text == "^") code_ << "    xor rax, " << leftOp << "\n";
                    else if (const char* shift = shiftMnemonic(expression.text)) {
                        if (std::string(leftOp) == "rcx")
                            code_ << "    xchg rax, rcx\n";
                        else
                            code_ << "    mov rcx, rax\n    mov rax, " << leftOp << "\n";
                        code_ << "    " << shift << " rax, cl\n";
                    }
                    else {
                        code_ << "    cmp " << leftOp << ", rax\n";
                        if (expression.text == "==") code_ << "    sete al\n";
                        else if (expression.text == "!=") code_ << "    setne al\n";
                        else if (expression.text == "<") code_ << "    setl al\n";
                        else if (expression.text == "<=") code_ << "    setle al\n";
                        else if (expression.text == ">") code_ << "    setg al\n";
                        else if (expression.text == ">=") code_ << "    setge al\n";
                        code_ << "    movzx rax, al\n";
                    }
                }
            }
            break;
        }
        case Expr::Kind::ArrayLiteral: {
            const int count = static_cast<int>(expression.arguments.size());
            code_ << "    mov rcx, " << count << "\n"
                  << "    call kith_array_make\n"
                  << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
            for (int i = 0; i < count; ++i) {
                emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 1);
                if (expression.type.elementType() == ValueType::Float &&
                    expression.arguments[static_cast<std::size_t>(i)]->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                if (expression.type.elementType() == ValueType::Float)
                    code_ << "    movq rax, xmm0\n";
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov qword ptr [rcx+" << ((i + 3) * 8) << "], rax\n";
            }
            code_ << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
            break;
        }
        case Expr::Kind::Index: {
            if (expression.left->type == ValueType::String) {
                emitExpression(function, *expression.left, depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.right, depth + 2);
                if (expression.right->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    lea r8, " << addString(placeName(expression.pos)) << "\n"
                      << "    call kith_char_at\n";
                break;
            }
            emitExpression(function, *expression.left, depth + 2);
            code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
            emitExpression(function, *expression.right, depth + 2);
            if (expression.right->type == ValueType::Float)
                code_ << "    cvttsd2si rax, xmm0\n";
            code_ << "    mov rdx, rax\n"
                  << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                  << "    lea r8, " << addString(placeName(expression.pos)) << "\n"
                  << "    call kith_array_at\n";
            if (expression.type == ValueType::Float)
                code_ << "    movq xmm0, rax\n";
            break;
        }
        case Expr::Kind::Member:
            emitExpression(function, *expression.left, depth);
            if (expression.text == "length") {
                if (expression.left->type == ValueType::String)
                    code_ << "    mov rcx, rax\n"
                          << "    call lstrlenA\n";
                else
                    code_ << "    mov rax, qword ptr [rax]\n";
            } else if (expression.left->type == ValueType::Struct && expression.fieldIndex >= 0) {
                code_ << "    mov rax, qword ptr [rax+" << (expression.fieldIndex * 8) << "]\n";
                if (expression.type == ValueType::Float)
                    code_ << "    movq xmm0, rax\n";
            } else
                code_ << "    xor eax, eax\n";
            break;
        case Expr::Kind::Call: {
            if (structsByName_.count(expression.text)) {
                const auto found = structsByName_.find(expression.text);
                const int count = found == structsByName_.end()
                    ? static_cast<int>(expression.arguments.size())
                    : static_cast<int>(found->second.fields.size());
                code_ << "    mov rcx, " << (count * 8) << "\n"
                      << "    call kith_alloc\n"
                      << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                for (int i = 0; i < count && i < static_cast<int>(expression.arguments.size()); ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 1);
                    ValueType fieldType = ValueType::Integer;
                    if (found != structsByName_.end() &&
                        static_cast<std::size_t>(i) < found->second.fieldTypes.size())
                        fieldType = found->second.fieldTypes[static_cast<std::size_t>(i)];
                    if (expression.arguments[static_cast<std::size_t>(i)]->type == ValueType::Float)
                        code_ << "    movq rax, xmm0\n";
                    else if (fieldType == ValueType::Float)
                        code_ << "    cvtsi2sd xmm0, rax\n    movq rax, xmm0\n";
                    code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    mov qword ptr [rcx+" << (i * 8) << "], rax\n";
                }
                code_ << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
                break;
            }
            if (expression.text == "array") {
                if (expression.arguments.size() >= 2 &&
                    makesNewContainer(*expression.arguments[1])) {
                    emitNewSlots(function, expression, depth);
                } else if (expression.arguments.size() >= 2) {
                    emitExpression(function, *expression.arguments[0], depth + 2);
                    if (expression.arguments[0]->type == ValueType::Float)
                        code_ << "    cvttsd2si rax, xmm0\n";
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 2);
                    if (expression.arguments[1]->type == ValueType::Float)
                        code_ << "    movq rax, xmm0\n";
                    code_ << "    mov rdx, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    call kith_array_new\n";
                } else {
                    emitExpression(function, *expression.arguments.front(), depth);
                    if (expression.arguments.front()->type == ValueType::Float)
                        code_ << "    cvttsd2si rax, xmm0\n";
                    code_ << "    mov rcx, rax\n"
                          << "    xor edx, edx\n"
                          << "    call kith_array_new\n";
                }
                break;
            }
            if ((expression.text == "read" || expression.text == "write") &&
                !expression.arguments.empty() &&
                expression.arguments.front()->type == ValueType::Array) {
                if (expression.text == "read") {
                    emitExpression(function, *expression.arguments[0], depth + 2);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 2);
                    if (expression.arguments[1]->type == ValueType::Float)
                        code_ << "    cvttsd2si rax, xmm0\n";
                    code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    mov rdx, rax\n"
                          << "    lea r8, " << addString(placeName(expression.pos)) << "\n"
                          << "    call kith_array_at\n";
                    if (expression.type == ValueType::Float)
                        code_ << "    movq xmm0, rax\n";
                } else {
                    emitExpression(function, *expression.arguments[0], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 3);
                    if (expression.arguments[1]->type == ValueType::Float)
                        code_ << "    cvttsd2si rax, xmm0\n";
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n";
                    emitExpression(function, *expression.arguments[2], depth + 3);
                    const ValueType elementType = expression.arguments.front()->type.elementType();
                    if (expression.arguments[2]->type == ValueType::Float)
                        code_ << "    movq rax, xmm0\n";
                    else if (elementType == ValueType::Float)
                        code_ << "    cvtsi2sd xmm0, rax\n    movq rax, xmm0\n";
                    code_ << "    mov r8, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                          << "    lea r9, " << addString(placeName(expression.pos)) << "\n"
                          << "    call kith_array_put\n";
                    if (elementType == ValueType::Float)
                        code_ << "    movq xmm0, rax\n";
                }
                break;
            }
            if (expression.text == "array.push" || expression.text == "array.pop") {
                if (expression.text == "array.push") {
                    emitExpression(function, *expression.arguments[0], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 3);
                    const ValueType elementType = expression.arguments.front()->type.elementType();
                    if (expression.arguments[1]->type == ValueType::Float)
                        code_ << "    movq rax, xmm0\n";
                    else if (elementType == ValueType::Float)
                        code_ << "    cvtsi2sd xmm0, rax\n    movq rax, xmm0\n";
                    code_ << "    mov rdx, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    call kith_array_push\n";
                } else {
                    emitExpression(function, *expression.arguments.front(), depth);
                    code_ << "    mov rcx, rax\n"
                          << "    mov edx, " << (expression.type == ValueType::String ? 1 : 0) << "\n"
                          << "    call kith_array_pop\n";
                    if (expression.type == ValueType::Float)
                        code_ << "    movq xmm0, rax\n";
                }
                break;
            }
            if (expression.text == "array.concat") {
                emitExpression(function, *expression.arguments[0], depth + 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 3);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_array_concat\n";
                break;
            }
            const BuiltinInfo processCall = resolveProcess(expression.text);
            if (processCall.op != BuiltinOp::None) {
                emitProcessCall(function, expression, processCall.op, depth);
                break;
            }
            const BuiltinInfo drawCall = resolveDraw(expression.text, expression.arguments.size());
            if (drawCall.op != BuiltinOp::None) {
                emitDrawCall(function, expression, drawCall.op, depth);
                break;
            }
            if (expression.text == "_kith.release" || expression.text == "_kith.copy") {
                emitExpression(function, *expression.arguments[0], depth);
                code_ << "    mov rcx, rax\n"
                      << (expression.text == "_kith.copy" ? "    call kith_text_copy\n"
                                                          : "    call kith_text_free\n");
                break;
            }
            if (expression.text == "_kith.keep") {
                emitExpression(function, *expression.arguments[1], depth + 1);
                if (expression.arguments.size() > 2) {
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth)
                          << "], rax\n";
                    emitExpression(function, *expression.arguments[2], depth + 1);
                    code_ << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth)
                          << "]\n";
                }
                storeSlot(function.slots.at(expression.arguments[0]->text));
                break;
            }
            if (expression.text == "_kith.bits" || expression.text == "_kith.value") {
                emitExpression(function, *expression.arguments[0], depth);
                if (expression.arguments[0]->type == ValueType::Float)
                    code_ << "    movq rax, xmm0\n";
                if (expression.type == ValueType::Float) code_ << "    movq xmm0, rax\n";
                break;
            }
            if (expression.text == "_kith.fail") {
                emitExpression(function, *expression.arguments[0], depth);
                code_ << "    mov rcx, rax\n    call kith_fail\n";
                break;
            }
            if (expression.text == "_kith.together") {
                emitExpression(function, *expression.arguments[1], depth);
                code_ << "    mov rdx, rax\n"
                      << "    lea rcx, " << functionLabel(expression.arguments[0]->text) << "\n"
                      << "    call kith_together\n";
                break;
            }
            if (expression.text == "float") {
                emitAsFloat64(function, *expression.arguments.front(), depth);
                break;
            }
            if (expression.text == "int" || expression.text == "_kith.address") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float) {
                    const std::string nanLabel = newLabel("int_nan");
                    const std::string doneLabel = newLabel("int_done");
                    code_ << "    cvttsd2si rax, xmm0\n"
                          << "    mov rcx, 8000000000000000h\n"
                          << "    cmp rax, rcx\n"
                          << "    jne " << doneLabel << "\n"
                          << "    ucomisd xmm0, xmm0\n"
                          << "    jp " << nanLabel << "\n"
                          << "    xorpd xmm1, xmm1\n"
                          << "    ucomisd xmm0, xmm1\n"
                          << "    jb " << doneLabel << "\n"
                          << "    mov rax, 7FFFFFFFFFFFFFFFh\n"
                          << "    jmp " << doneLabel << "\n"
                          << nanLabel << ":\n"
                          << "    xor eax, eax\n"
                          << doneLabel << ":\n";
                }
                break;
            }
            if (expression.text == "compiler.black_box") {
                if (!expression.arguments.empty())
                    emitExpression(function, *expression.arguments.front(), depth);
                else
                    code_ << "    xor eax, eax\n";
            } else if (expression.text == "time.start") {
                const Expr& unit = *expression.arguments.front();
                const long long selector = unit.text == "0_ms" ? 1
                    : unit.text == "0_s" ? 2 : 3;
                code_ << "    mov rcx, " << selector << "\n"
                      << "    call kith_timer_start\n"
                      << "    xor eax, eax\n";
            } else if (expression.text == "time.stop") {
                code_ << "    call kith_timer_stop\n"
                      << "    xor eax, eax\n";
            } else if (expression.text == "time.nanos") {
                code_ << "    call kith_time_nanos\n";
            } else if (expression.text == "time.now") {
                code_ << "    call kith_time_now\n";
            } else if (expression.text == "time.micros") {
                code_ << "    call kith_time_micros\n";
            } else if (expression.text == "time.ticks") {
                code_ << "    call kith_time_ticks\n";
            } else if (expression.text == "time.frequency") {
                code_ << "    call kith_time_frequency\n";
            } else if (expression.text == "process.current_id") {
                code_ << "    sub rsp, 20h\n"
                      << "    call GetCurrentProcessId\n"
                      << "    add rsp, 20h\n";
            } else if (expression.text == "sys.args_count") {
                code_ << "    call kith_args_count\n";
            } else if (expression.text == "sys.args") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rcx, rax\n"
                      << "    call kith_args_at\n";
            } else if (expression.text == "output.line") {
                if (!expression.arguments.empty()) emitOutput(function, *expression.arguments.front(), depth);
                emitText("\r\n");
                code_ << "    xor eax, eax\n";
            } else if (expression.text == "output.write") {
                if (!expression.arguments.empty()) emitOutput(function, *expression.arguments.front(), depth);
                code_ << "    xor eax, eax\n";
            } else if (expression.text == "output.error") {
                if (!expression.arguments.empty()) emitError(function, *expression.arguments.front(), depth);
                code_ << "    lea rcx, " << addString("\r\n") << "\n"
                      << "    call kith_print_err\n"
                      << "    xor eax, eax\n";
            } else if (expression.text == "file.read") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_read\n";
            } else if (expression.text == "file.write" || expression.text == "file.append") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    lea r8, " << (expression.text == "file.write"
                                               ? "kith_file_write" : "kith_file_append")
                      << "\n    call kith_shared_call\n";
            } else if (expression.text == "file.exists") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_exists\n";
            } else if (expression.text == "file.size") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_size\n";
            } else if (expression.text == "file.isdir") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_isdir\n";
            } else if (expression.text == "memory.info") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_memory_info\n";
            } else if (expression.text == "os.run" || expression.text == "os.output") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call " << (expression.text == "os.run" ? "kith_os_run" : "kith_os_output")
                      << "\n";
            } else if (expression.text == "sys.exec") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_sys_exec\n";
            } else if (expression.text == "net.resolve") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n"
                      << "    call kith_out_flush\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_net_resolve\n";
            } else if (expression.text == "net.connect" ||
                       expression.text == "net.send" ||
                       expression.text == "net.reply") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                if (expression.arguments[1]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                if (expression.text == "net.connect")
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n"
                          << "    call kith_out_flush\n"
                          << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth + 1)
                          << "]\n";
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call " << (expression.text == "net.connect" ? "kith_net_connect"
                                            : expression.text == "net.send" ? "kith_net_send"
                                                                            : "kith_net_reply")
                      << "\n";
            } else if (expression.text == "net.recv" ||
                       expression.text == "net.close" ||
                       expression.text == "net.listen" ||
                       expression.text == "net.accept") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                if (expression.text == "net.recv" || expression.text == "net.accept")
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n"
                          << "    call kith_out_flush\n"
                          << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
                code_ << "    mov rcx, rax\n"
                      << "    call "
                      << (expression.text == "net.recv" ? "kith_net_recv"
                          : expression.text == "net.close" ? "kith_net_close"
                          : expression.text == "net.listen" ? "kith_net_listen_or_stop"
                                                            : "kith_net_accept")
                      << "\n";
            } else if (expression.text == "file.lines") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_lines\n";
            } else if (expression.text == "string.chars") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_chars\n";
            } else if (expression.text == "string.encode64" ||
                       expression.text == "string.decode64" ||
                       expression.text == "string.encode_hex" ||
                       expression.text == "string.decode_hex" ||
                       expression.text == "string.lines" ||
                       expression.text == "string.hash") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call " << (expression.text == "string.encode64"
                                            ? "kith_string_encode64"
                                            : expression.text == "string.decode64"
                                                  ? "kith_string_decode64"
                                                  : expression.text == "string.encode_hex"
                                                        ? "kith_string_encode_hex"
                                                        : expression.text == "string.decode_hex"
                                                              ? "kith_string_decode_hex"
                                                              : expression.text == "string.lines"
                                                                    ? "kith_string_lines"
                                                                    : "kith_string_hash")
                      << "\n";
            } else if (expression.text == "sys.cpu") {
                code_ << "    call kith_sys_cpu\n";
            } else if (expression.text == "sys.uptime") {
                code_ << "    call kith_sys_uptime\n";
            } else if (expression.text == "sys.hostname") {
                code_ << "    call kith_sys_hostname\n";
            } else if (expression.text == "time.date") {
                code_ << "    call kith_time_date\n";
            } else if (expression.text == "time.clock") {
                code_ << "    call kith_time_clock\n";
            } else if (expression.text == "sys.open") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_sys_open\n";
            } else if (expression.text == "string.starts_with" ||
                       expression.text == "string.ends_with") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call " << (expression.text == "string.starts_with"
                                            ? "kith_string_starts_with"
                                            : "kith_string_ends_with")
                      << "\n";
            } else if (expression.text == "file.list") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_list\n";
            } else if (expression.text == "file.list") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_list\n";
            } else if (expression.text == "file.remove") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_file_remove\n";
            } else if (expression.text == "file.rename") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_file_rename\n";
            } else if (expression.text == "env.set") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_env_set\n";
            } else if (expression.text == "file.copy") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_file_copy\n";
            } else if (expression.text == "env.get") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_env_get\n";
            } else if (expression.text == "rand.int") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                if (expression.arguments[0]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                if (expression.arguments[1]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_rand_int\n";
            } else if (expression.text == "rand.float") {
                code_ << "    call kith_rand_float\n";
            } else if (expression.text == "input.line") {
                code_ << "    call kith_input_line\n";
            } else if (expression.text == "string.length") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call lstrlenA\n";
            } else if (expression.text == "string.compare") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_compare\n";
            } else if (expression.text == "string.concat") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_concat\n";
            } else if (expression.text == "string.slice") {
                emitExpression(function, *expression.arguments[0], depth + 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 3);
                if (expression.arguments[1]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n";
                emitExpression(function, *expression.arguments[2], depth + 3);
                if (expression.arguments[2]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov r8, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    call kith_string_slice\n";
            } else if (expression.text == "string.split") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_split\n";
            } else if (expression.text == "string.join") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_join\n";
            } else if (expression.text == "string.trim") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_trim\n";
            } else if (expression.text == "string.upper") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_upper\n";
            } else if (expression.text == "string.lower") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_lower\n";
            } else if (expression.text == "string.has") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_has\n";
            } else if (expression.text == "string.find") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_find\n";
            } else if (expression.text == "string.repeat") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                if (expression.arguments[1]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_string_repeat\n";
            } else if (expression.text == "string.from_int") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_from_int\n";
            } else if (expression.text == "string.from_float") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                code_ << "    call kith_string_from_f64\n";
            } else if (expression.text == "string.replace") {
                emitExpression(function, *expression.arguments[0], depth + 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n";
                emitExpression(function, *expression.arguments[2], depth + 3);
                code_ << "    mov r8, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    call kith_string_replace\n";
            } else if (expression.text == "string.from_int") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov rcx, rax\n"
                      << "    call kith_string_from_int\n";
            } else if (expression.text == "string.from_float") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type != ValueType::Float)
                    code_ << "    cvtsi2sd xmm0, rax\n";
                code_ << "    call kith_string_from_f64\n";
            } else if (expression.text == "array.slice") {
                emitExpression(function, *expression.arguments[0], depth + 3);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 3);
                if (expression.arguments[1]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n";
                emitExpression(function, *expression.arguments[2], depth + 3);
                if (expression.arguments[2]->type == ValueType::Float)
                    code_ << "    cvttsd2si rax, xmm0\n";
                code_ << "    mov r8, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    call kith_array_slice\n";
            } else if (expression.text == "math.pi") {
                code_ << "    movsd xmm0, qword ptr [kith_math_pi]\n";
            } else if (expression.text == "math.tau") {
                code_ << "    movsd xmm0, qword ptr [kith_math_tau]\n";
            } else if (expression.text == "math.e") {
                code_ << "    movsd xmm0, qword ptr [kith_math_e]\n";
            } else if (expression.text == "math.abs") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.type == ValueType::Float) {
                    if (expression.arguments.front()->type != ValueType::Float)
                        code_ << "    cvtsi2sd xmm0, rax\n";
                    code_ << "    call kith_math_abs_f64\n";
                } else {
                    code_ << "    mov rcx, rax\n"
                          << "    call kith_math_abs_i64\n";
                }
            } else if (expression.text == "math.sign") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.arguments.front()->type == ValueType::Float)
                    code_ << "    call kith_math_sign_f64\n";
                else
                    code_ << "    mov rcx, rax\n"
                          << "    call kith_math_sign_i64\n";
            } else if (expression.text == "math.min" || expression.text == "math.max") {
                const char* helper = expression.text == "math.min"
                    ? (expression.type == ValueType::Float ? "kith_math_min_f64" : "kith_math_min_i64")
                    : (expression.type == ValueType::Float ? "kith_math_max_f64" : "kith_math_max_i64");
                if (expression.type == ValueType::Float) {
                    emitAsFloat64(function, *expression.arguments[0], depth + 2);
                    code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth) << "], xmm0\n";
                    emitAsFloat64(function, *expression.arguments[1], depth + 2);
                    code_ << "    movsd xmm1, xmm0\n"
                          << "    movsd xmm0, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    call " << helper << "\n";
                } else {
                    emitExpression(function, *expression.arguments[0], depth + 2);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 2);
                    code_ << "    mov rdx, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    call " << helper << "\n";
                }
            } else if (expression.text == "math.clamp") {
                if (expression.type == ValueType::Float) {
                    emitAsFloat64(function, *expression.arguments[0], depth + 3);
                    code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth) << "], xmm0\n";
                    emitAsFloat64(function, *expression.arguments[1], depth + 3);
                    code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth + 1) << "], xmm0\n";
                    emitAsFloat64(function, *expression.arguments[2], depth + 3);
                    code_ << "    movsd xmm2, xmm0\n"
                          << "    movsd xmm0, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    movsd xmm1, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                          << "    call kith_math_clamp_f64\n";
                } else {
                    emitExpression(function, *expression.arguments[0], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                    emitExpression(function, *expression.arguments[1], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + 1) << "], rax\n";
                    emitExpression(function, *expression.arguments[2], depth + 3);
                    code_ << "    mov r8, rax\n"
                          << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                          << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                          << "    call kith_math_clamp_i64\n";
                }
            } else if (expression.text == "math.sqrt" || expression.text == "math.floor" ||
                       expression.text == "math.ceil" || expression.text == "math.round" ||
                       expression.text == "math.trunc" || expression.text == "math.fract" ||
                       expression.text == "math.sin" || expression.text == "math.cos" ||
                       expression.text == "math.tan" || expression.text == "math.asin" ||
                       expression.text == "math.acos" || expression.text == "math.atan" ||
                       expression.text == "math.log" || expression.text == "math.log2" ||
                       expression.text == "math.log10" || expression.text == "math.exp" ||
                       expression.text == "math.to_degrees" || expression.text == "math.to_radians") {
                std::string symbol = expression.text;
                for (char& character : symbol)
                    if (character == '.') character = '_';
                emitAsFloat64(function, *expression.arguments.front(), depth);
                code_ << "    call kith_" << symbol << "\n";
            } else if (expression.text == "math.atan2" || expression.text == "math.pow" ||
                       expression.text == "math.hypot" || expression.text == "math.copy_sign") {
                std::string symbol = expression.text;
                for (char& character : symbol)
                    if (character == '.') character = '_';
                emitAsFloat64(function, *expression.arguments[0], depth + 2);
                code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth) << "], xmm0\n";
                emitAsFloat64(function, *expression.arguments[1], depth + 2);
                code_ << "    movsd xmm1, xmm0\n"
                      << "    movsd xmm0, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_" << symbol << "\n";
            } else if (expression.text == "math.lerp") {
                emitAsFloat64(function, *expression.arguments[0], depth + 3);
                code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth) << "], xmm0\n";
                emitAsFloat64(function, *expression.arguments[1], depth + 3);
                code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth + 1) << "], xmm0\n";
                emitAsFloat64(function, *expression.arguments[2], depth + 3);
                code_ << "    movsd xmm2, xmm0\n"
                      << "    movsd xmm0, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    movsd xmm1, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    call kith_math_lerp\n";
            } else if (expression.text == "sleep") {
                if (!expression.arguments.empty()) {
                    emitExpression(function, *expression.arguments.front(), depth);
                    if (expression.arguments.front()->type == ValueType::Float) {
                        code_ << "    mov rax, 1000\n"
                              << "    cvtsi2sd xmm1, rax\n"
                              << "    mulsd xmm0, xmm1\n"
                              << "    cvttsd2si rcx, xmm0\n";
                    } else {
                        code_ << "    imul rcx, rax, 1000\n";
                    }
                }
                code_ << "    call kith_sleep\n"
                      << "    xor eax, eax\n";
            } else if (expression.text == "memory.alloc" || expression.text == "memory.allocate") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_alloc\n";
            } else if (expression.text == "memory.resize") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_resize\n";
            } else if (expression.text == "memory.free" || expression.text == "_kith.free") {
                emitExpression(function, *expression.arguments.front(), depth);
                const bool list = expression.arguments.front()->type == ValueType::Array;
                code_ << "    mov rcx, rax\n"
                      << "    call " << (list ? "kith_array_free" : "kith_free") << "\n"
                      << "    xor eax, eax\n";
            } else if (expression.text == "memory.read" || expression.text == "memory.read8" || expression.text == "memory.read64") {
                emitExpression(function, *expression.arguments.front(), depth);
                if (expression.text == "memory.read8")
                    code_ << "    movzx eax, byte ptr [rax]\n";
                else
                    code_ << "    mov rax, qword ptr [rax]\n";
            } else if (expression.text == "memory.read_string") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov rcx, rax\n"
                      << "    call kith_read_string\n";
            } else if (expression.text == "memory.write" || expression.text == "memory.write8" || expression.text == "memory.write64") {
                const int count = 2;
                for (int i = 0; i < count; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + count);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n";
                if (expression.text == "memory.write8")
                    code_ << "    mov byte ptr [rcx], al\n";
                else
                    code_ << "    mov qword ptr [rcx], rax\n";
                code_ << "    xor eax, eax\n";
            } else if (expression.text == "memory.write_string") {
                emitExpression(function, *expression.arguments[0], depth + 2);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
                emitExpression(function, *expression.arguments[1], depth + 2);
                code_ << "    mov rdx, rax\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call kith_write_string\n";
            } else if (expression.text == "memory.copy") {
                const int count = 3;
                for (int i = 0; i < count; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + count);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                const char* registers[] = {"rcx", "rdx", "r8"};
                for (int i = 0; i < count; ++i)
                    code_ << "    mov " << registers[i] << ", qword ptr [rbp-"
                          << tempOffset(function, depth + i) << "]\n";
                code_ << "    call kith_memcpy\n";
            } else if (expression.text == "memory.clear") {
                for (int i = 0; i < 2; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 2);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    call kith_memset\n";
            } else if (expression.text == "memory.fill") {
                for (int i = 0; i < 3; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    mov r8, qword ptr [rbp-" << tempOffset(function, depth + 2) << "]\n"
                      << "    call kith_memfill\n";
            } else if (expression.text == "memory.compare") {
                for (int i = 0; i < 3; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 3);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    mov r8, qword ptr [rbp-" << tempOffset(function, depth + 2) << "]\n"
                      << "    call kith_memcmp\n";
            } else if (expression.text == "memory.protect") {
                for (int i = 0; i < 2; ++i) {
                    emitExpression(function, *expression.arguments[static_cast<std::size_t>(i)], depth + 2);
                    code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                          << "], rax\n";
                }
                const auto mode = [](const Expr& item) -> std::string {
                    if (item.text == "read") return "2";
                    if (item.text == "write") return "4";
                    if (item.text == "execute") return "32";
                    if (item.text == "noaccess") return "1";
                    return "1";
                };
                std::string protection = mode(*expression.arguments[2]);
                if (expression.arguments.size() == 4) {
                    const std::string first = expression.arguments[2]->text;
                    const std::string second = expression.arguments[3]->text;
                    if ((first == "read" && second == "write") ||
                        (first == "write" && second == "read")) protection = "4";
                    else if ((first == "execute" && second == "write") ||
                             (first == "write" && second == "execute")) protection = "64";
                    else if ((first == "execute" && second == "read") ||
                             (first == "read" && second == "execute")) protection = "32";
                }
                code_ << "    sub rsp, 20h\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    mov rdx, qword ptr [rbp-" << tempOffset(function, depth + 1) << "]\n"
                      << "    mov r8, " << protection << "\n"
                      << "    lea r9, [rbp-" << tempOffset(function, depth + 2) << "]\n"
                      << "    call VirtualProtect\n"
                      << "    add rsp, 20h\n";
            } else if (expression.text == "sys.exit") {
                emitExpression(function, *expression.arguments.front(), depth);
                code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n"
                      << "    call kith_out_flush\n"
                      << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n"
                      << "    call ExitProcess\n"
                      << "    int 3\n";
            } else {
                emitUserCall(function, expression, depth, "");
            }
            break;
        }
    }
}

void MasmEmitter::emitUserCall(const Function& function, const Expr& expression,
                               int depth, const std::string& tailJump) {
                const int count = static_cast<int>(expression.arguments.size());
                const auto signature = functionParameterTypes_.find(expression.text);
                const char* registers[] = {"rcx", "rdx", "r8", "r9"};
                const char* floatRegisters[] = {"xmm0", "xmm1", "xmm2", "xmm3"};
                int directMask = 0;
                for (int i = 0; i < count; ++i) {
                    const Expr& argument = *expression.arguments[static_cast<std::size_t>(i)];
                    if (i < 4 && argument.kind == Expr::Kind::Binary && argument.left && argument.right &&
                        (argument.text == "+" || argument.text == "-") &&
                        argument.type != ValueType::Float) {
                        const bool wantFloatArg = signature != functionParameterTypes_.end() &&
                            static_cast<std::size_t>(i) < signature->second.size() &&
                            signature->second[static_cast<std::size_t>(i)] == ValueType::Float;
                        const bool rightInt = argument.right->kind == Expr::Kind::Integer &&
                            argument.right->integer >= -2147483648LL &&
                            argument.right->integer <= 2147483647LL;
                        const bool leftInt = argument.left->kind == Expr::Kind::Integer &&
                            argument.left->integer >= -2147483648LL &&
                            argument.left->integer <= 2147483647LL;
                        const char* leftReg = nameReg(function, *argument.left);
                        const char* rightReg = nameReg(function, *argument.right);
                        const char* base = nullptr;
                        long long off = 0;
                        if (rightInt && leftReg) {
                            base = leftReg;
                            off = argument.text == "+" ? argument.right->integer : -argument.right->integer;
                        } else if (argument.text == "+" && leftInt && rightReg) {
                            base = rightReg;
                            off = argument.left->integer;
                        }
                        bool restPure = true;
                        for (int j = i + 1; j < count; ++j) {
                            if (!keepsRcxUnchanged(*expression.arguments[static_cast<std::size_t>(j)])) {
                                restPure = false;
                                break;
                            }
                        }
                        if (base && restPure && !wantFloatArg) {
                            code_ << "    lea " << registers[i] << ", [" << base
                                  << (off < 0 ? "-" : "+") << (off < 0 ? -off : off) << "]\n";
                            directMask |= 1 << i;
                            continue;
                        }
                    }
                    emitExpression(function, argument, depth + count);
                    const bool wantsFloat = signature != functionParameterTypes_.end() &&
                        static_cast<std::size_t>(i) < signature->second.size() &&
                        signature->second[static_cast<std::size_t>(i)] == ValueType::Float;
                    bool laterPure = true;
                    for (int j = i + 1; j < count; ++j) {
                        if (!keepsRcxUnchanged(*expression.arguments[static_cast<std::size_t>(j)])) {
                            laterPure = false;
                            break;
                        }
                    }
                    const char* home = nullptr;
                    if (i < 4 && laterPure) {
                        home = wantsFloat ? floatRegisters[i] : registers[i];
                        directMask |= 1 << i;
                    }
                    if (wantsFloat) {
                        if (argument.type != ValueType::Float)
                            code_ << "    cvtsi2sd xmm0, rax\n";
                        if (home)
                            code_ << "    movsd " << home << ", xmm0\n";
                        else
                            code_ << "    movsd qword ptr [rbp-" << tempOffset(function, depth + i)
                                  << "], xmm0\n";
                    } else {
                        if (home)
                            code_ << "    mov " << home << ", rax\n";
                        else
                            code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth + i)
                                  << "], rax\n";
                    }
                }
                int callFrame = 0;
                if (count > 4) callFrame = (0x20 + (count - 4) * 8 + 15) & ~15;
                if (callFrame) code_ << "    sub rsp, " << callFrame << "\n";
                for (int i = 4; i < count; ++i) {
                    code_ << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth + i) << "]\n"
                          << "    mov qword ptr [rsp+" << (0x20 + (i - 4) * 8) << "], rax\n";
                }
                for (int i = 0; i < count && i < 4; ++i) {
                    if (directMask & (1 << i)) continue;
                    const bool wantsFloat = signature != functionParameterTypes_.end() &&
                        static_cast<std::size_t>(i) < signature->second.size() &&
                        signature->second[static_cast<std::size_t>(i)] == ValueType::Float;
                    if (wantsFloat) {
                        code_ << "    movsd " << floatRegisters[i] << ", qword ptr [rbp-"
                              << tempOffset(function, depth + i) << "]\n";
                    } else {
                        code_ << "    mov " << registers[i] << ", qword ptr [rbp-"
                              << tempOffset(function, depth + i) << "]\n";
                    }
                }
                if (tailJump.empty()) {
                    code_ << "    call " << functionLabel(expression.text) << "\n";
                    if (callFrame) code_ << "    add rsp, " << callFrame << "\n";
                } else {
                    emitFrameDown();
                    code_ << "    jmp " << tailJump << "\n";
                }
}

void MasmEmitter::emitFrameDown() {
    if (needShadow_) code_ << "    add rsp, 32\n";
    for (auto it = usedRegs_.rbegin(); it != usedRegs_.rend(); ++it)
        code_ << "    pop " << *it << "\n";
    if (usedRegs_.size() % 2) code_ << "    add rsp, 8\n";
    code_ << "    mov rsp, rbp\n"
          << "    pop rbp\n";
}

BuiltinInfo MasmEmitter::resolveProcess(const std::string& name) const {
    const bool userDeclared = functionNames_.count(name) != 0;
    return lookupProcessBuiltin(name, processModuleActive_, userDeclared);
}

BuiltinInfo MasmEmitter::resolveDraw(const std::string& name, std::size_t arity) const {
    const bool userDeclared = functionNames_.count(name) != 0;
    BuiltinInfo info = lookupDrawBuiltin(name, drawModuleActive_, userDeclared);
    if (info.op == BuiltinOp::None) return info;
    if (name == "color" || name == "draw.color") return refineColorBuiltin(arity);
    return info;
}

void MasmEmitter::emitDrawCall(const Function& function, const Expr& expression,
                               BuiltinOp op, int depth) {
    const auto kinds = processBuiltinArgs(op);
    const int count = static_cast<int>(expression.arguments.size());
    for (int i = 0; i < count; ++i) {
        const Expr& argument = *expression.arguments[static_cast<std::size_t>(i)];
        const BuiltinArgKind kind = static_cast<std::size_t>(i) < kinds.size()
            ? kinds[static_cast<std::size_t>(i)] : BuiltinArgKind::Value;
        emitExpression(function, argument, depth + count);
        const std::string slot = "[rbp-" + std::to_string(tempOffset(function, depth + i)) + "]";
        if (kind == BuiltinArgKind::FloatValue) {
            if (argument.type != ValueType::Float) code_ << "    cvtsi2sd xmm0, rax\n";
            code_ << "    movsd qword ptr " << slot << ", xmm0\n";
        } else if (kind != BuiltinArgKind::Name && kind != BuiltinArgKind::Buffer &&
                   argument.type == ValueType::Float) {
            code_ << "    cvttsd2si rax, xmm0\n"
                  << "    mov qword ptr " << slot << ", rax\n";
        } else {
            code_ << "    mov qword ptr " << slot << ", rax\n";
        }
    }
    int frame = 0;
    if (count > 4) frame = (0x20 + (count - 4) * 8 + 15) & ~15;
    if (frame) code_ << "    sub rsp, " << frame << "\n";
    for (int i = 4; i < count; ++i) {
        code_ << "    mov rax, qword ptr [rbp-" << tempOffset(function, depth + i) << "]\n"
              << "    mov qword ptr [rsp+" << (0x20 + (i - 4) * 8) << "], rax\n";
    }
    const char* registers[] = {"rcx", "rdx", "r8", "r9"};
    const char* floatRegisters[] = {"xmm0", "xmm1", "xmm2", "xmm3"};
    for (int i = 0; i < count && i < 4; ++i) {
        const BuiltinArgKind kind = static_cast<std::size_t>(i) < kinds.size()
            ? kinds[static_cast<std::size_t>(i)] : BuiltinArgKind::Value;
        if (kind == BuiltinArgKind::FloatValue) {
            code_ << "    movsd " << floatRegisters[i] << ", qword ptr [rbp-"
                  << tempOffset(function, depth + i) << "]\n";
        } else {
            code_ << "    mov " << registers[i] << ", qword ptr [rbp-"
                  << tempOffset(function, depth + i) << "]\n";
        }
    }
    code_ << "    call " << drawHelperSymbol(op) << "\n";
    if (frame) code_ << "    add rsp, " << frame << "\n";
}

void MasmEmitter::emitProcessCall(const Function& function, const Expr& expression,
                                  BuiltinOp op, int depth) {
    const auto kinds = processBuiltinArgs(op);
    const int count = static_cast<int>(expression.arguments.size());
    for (int i = 0; i < count; ++i) {
        const Expr& argument = *expression.arguments[static_cast<std::size_t>(i)];
        const BuiltinArgKind kind = static_cast<std::size_t>(i) < kinds.size()
            ? kinds[static_cast<std::size_t>(i)] : BuiltinArgKind::Value;
        emitExpression(function, argument, depth + count);
        const std::string slot = "[rbp-" + std::to_string(tempOffset(function, depth + i)) + "]";
        if (kind == BuiltinArgKind::FloatValue) {
            if (argument.type != ValueType::Float) code_ << "    cvtsi2sd xmm0, rax\n";
            code_ << "    movsd qword ptr " << slot << ", xmm0\n";
        } else {
            if (argument.type == ValueType::Float) code_ << "    cvttsd2si rax, xmm0\n";
            code_ << "    mov qword ptr " << slot << ", rax\n";
        }
    }

    const char* registers[] = {"rcx", "rdx", "r8", "r9"};
    for (std::size_t i = 0; i < kinds.size() && i < 4; ++i) {
        if (kinds[i] != BuiltinArgKind::FloatValue) continue;
        const std::string slot = "[rbp-" +
            std::to_string(tempOffset(function, depth + static_cast<int>(i))) + "]";
        if (op == BuiltinOp::ProcessWriteFloat)
            code_ << "    cvtsd2ss xmm2, qword ptr " << slot << "\n";
        else
            code_ << "    movsd xmm2, qword ptr " << slot << "\n";
    }
    for (int i = 0; i < count && i < 4; ++i) {
        if (static_cast<std::size_t>(i) < kinds.size() &&
            kinds[static_cast<std::size_t>(i)] == BuiltinArgKind::FloatValue) continue;
        code_ << "    mov " << registers[i] << ", qword ptr [rbp-"
              << tempOffset(function, depth + i) << "]\n";
    }
    code_ << "    call " << processHelperSymbol(op) << "\n";
    if (op == BuiltinOp::ProcessReadFloat) code_ << "    cvtss2sd xmm0, xmm0\n";
}

void MasmEmitter::emitAsFloat64(const Function& function, const Expr& expression, int depth) {
    emitExpression(function, expression, depth);
    if (expression.type != ValueType::Float)
        code_ << "    cvtsi2sd xmm0, rax\n";
}

bool MasmEmitter::emitCondJump(const Function& function, const Expr& expression, const std::string& falseLabel, int depth) {
    if (expression.kind != Expr::Kind::Binary || !expression.left || !expression.right) return false;
    const char* jump = nullptr;
    if (expression.text == "==") jump = "jne";
    else if (expression.text == "!=") jump = "je";
    else if (expression.text == "<") jump = "jge";
    else if (expression.text == "<=") jump = "jg";
    else if (expression.text == ">") jump = "jle";
    else if (expression.text == ">=") jump = "jl";
    else return false;
    if (expression.left->type == ValueType::Float || expression.right->type == ValueType::Float ||
        expression.left->type == ValueType::String || expression.right->type == ValueType::String) return false;
    const bool rightConst = expression.right->kind == Expr::Kind::Integer &&
        expression.right->integer >= -2147483648LL &&
        expression.right->integer <= 2147483647LL;
    const bool keepLeftInRcx = !rightConst && keepsRcxUnchanged(*expression.right);
    const char* spare = (depth == 0 && !keepLeftInRcx && !rightConst && spillReg()) ? spillReg() : nullptr;
    const char* leftHome = nameReg(function, *expression.left);
    if (leftHome && rightConst) {
        code_ << "    cmp " << leftHome << ", " << expression.right->integer << "\n";
    } else if (leftHome) {
        const char* rightHome = nameReg(function, *expression.right);
        if (rightHome) {
            code_ << "    cmp " << leftHome << ", " << rightHome << "\n";
        } else {
            emitExpression(function, *expression.right, depth + 1);
            code_ << "    cmp " << leftHome << ", rax\n";
        }
    } else if (rightConst) {
        emitExpression(function, *expression.left, depth);
        code_ << "    cmp rax, " << expression.right->integer << "\n";
    } else {
        emitExpression(function, *expression.left, depth);
        if (keepLeftInRcx) code_ << "    mov rcx, rax\n";
        else if (spare) code_ << "    mov " << spare << ", rax\n";
        else code_ << "    mov qword ptr [rbp-" << tempOffset(function, depth) << "], rax\n";
        emitExpression(function, *expression.right, depth + 1);
        if (!spare && !keepLeftInRcx)
            code_ << "    mov rcx, qword ptr [rbp-" << tempOffset(function, depth) << "]\n";
        code_ << "    cmp " << (spare ? spare : "rcx") << ", rax\n";
    }
    code_ << "    " << jump << " " << falseLabel << "\n";
    return true;
}

void MasmEmitter::emitTruthyTest(ValueType type, const std::string& falseLabel) {
    if (type == ValueType::Float) {
        code_ << "    xorpd xmm1, xmm1\n"
              << "    ucomisd xmm0, xmm1\n"
              << "    je " << falseLabel << "\n";
    } else {
        code_ << "    test rax, rax\n"
              << "    jz " << falseLabel << "\n";
    }
}

void MasmEmitter::emitOutput(const Function& function, const Expr& expression, int depth) {
    if (expression.kind == Expr::Kind::String) {
        emitString(function, expression, depth);
        return;
    }
    emitExpression(function, expression, depth);
    if (expression.type == ValueType::Float) {
        code_ << "    call kith_print_f64\n";
    } else if (expression.type == ValueType::String) {
        code_ << "    mov rcx, rax\n    call kith_print\n";
    } else {
        code_ << "    mov rcx, rax\n    call kith_print_i64\n";
    }
}

void MasmEmitter::emitStringValue(const Function& function, const Expr& expression, int depth) {
    const std::string accumulator = "qword ptr [rbp-" + std::to_string(tempOffset(function, depth)) + "]";
    bool started = false;
    bool temporary = false;
    const auto append = [&](bool temporaryPiece) {
        if (!started) {
            code_ << "    mov " << accumulator << ", rax\n";
            started = true;
            temporary = temporaryPiece;
            return;
        }
        code_ << "    mov rdx, rax\n"
              << "    mov rcx, " << accumulator << "\n"
              << "    mov r8d, " << (temporary ? 1 : 0) + (temporaryPiece ? 2 : 0) << "\n"
              << "    call kith_text_append\n"
              << "    mov " << accumulator << ", rax\n";
        temporary = true;
    };
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) {
            code_ << "    lea rax, " << addString(part.text) << "\n";
            append(false);
        }
        if (!part.expression) continue;
        emitExpression(function, *part.expression, depth + 1);
        if (part.expression->type == ValueType::Float) {
            code_ << "    call kith_string_from_f64\n";
        } else if (part.expression->type != ValueType::String) {
            code_ << "    mov rcx, rax\n"
                  << "    call kith_string_from_int\n";
        }
        append(part.expression->type != ValueType::String);
    }
    if (!temporary) {
        code_ << "    lea rax, kith_empty_string\n";
        append(false);
    }
    code_ << "    mov rax, " << accumulator << "\n";
}

void MasmEmitter::emitString(const Function& function, const Expr& expression, int depth) {
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) {
            code_ << "    lea rcx, " << addString(part.text) << "\n"
                  << "    call kith_print\n";
        }
        if (part.expression) {
            emitExpression(function, *part.expression, depth + 1);
            if (part.expression->type == ValueType::Float) {
                code_ << "    call kith_print_f64\n";
            } else if (part.expression->type == ValueType::String) {
                code_ << "    mov rcx, rax\n    call kith_print\n";
            } else {
                code_ << "    mov rcx, rax\n    call kith_print_i64\n";
            }
        }
    }
}

void MasmEmitter::emitError(const Function& function, const Expr& expression, int depth) {
    if (expression.kind == Expr::Kind::String) {
        emitStringErr(function, expression, depth);
        return;
    }
    emitExpression(function, expression, depth);
    if (expression.type == ValueType::Float) {
        code_ << "    call kith_print_err_f64\n";
    } else if (expression.type == ValueType::String) {
        code_ << "    mov rcx, rax\n    call kith_print_err\n";
    } else {
        code_ << "    mov rcx, rax\n    call kith_print_err_i64\n";
    }
}

void MasmEmitter::emitStringErr(const Function& function, const Expr& expression, int depth) {
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) {
            code_ << "    lea rcx, " << addString(part.text) << "\n"
                  << "    call kith_print_err\n";
        }
        if (part.expression) {
            emitExpression(function, *part.expression, depth + 1);
            if (part.expression->type == ValueType::Float) {
                code_ << "    call kith_print_err_f64\n";
            } else if (part.expression->type == ValueType::String) {
                code_ << "    mov rcx, rax\n    call kith_print_err\n";
            } else {
                code_ << "    mov rcx, rax\n    call kith_print_err_i64\n";
            }
        }
    }
}

void MasmEmitter::emitText(const std::string& text) {
    code_ << "    lea rcx, " << addString(text) << "\n"
          << "    call kith_print\n";
}

std::string MasmEmitter::addString(const std::string& text) {
    const auto found = stringLabels_.find(text);
    if (found != stringLabels_.end()) return found->second;
    const std::string label = "kith_str_" + std::to_string(nextString_++);
    stringLabels_.emplace(text, label);
    data_ << label << " db ";
    if (text.empty()) {
        data_ << "0\n";
        return label;
    }
    std::size_t done = 0;
    while (done < text.size()) {
        if (done > 0) data_ << "\n db ";
        const std::size_t take = std::min<std::size_t>(16, text.size() - done);
        for (std::size_t i = 0; i < take; ++i) {
            if (i > 0) data_ << ", ";
            data_ << static_cast<unsigned int>(static_cast<unsigned char>(text[done + i]));
        }
        done += take;
    }
    data_ << ", 0\n";
    return label;
}

std::string MasmEmitter::newLabel(const std::string& prefix) {
    return "kith_" + prefix + "_" + std::to_string(nextLabel_++);
}

int MasmEmitter::tempOffset(const Function& function, int depth) const {
    return (static_cast<int>(function.slotNames.size()) + depth + 1) * 8;
}

int MasmEmitter::loopOffset(const Function& function, int depth) const {
    return (static_cast<int>(function.slotNames.size()) + tempCount(function) + depth + 1) * 8;
}

int MasmEmitter::frameSize(const Function& function) const {
    const int slots = static_cast<int>(function.slotNames.size()) + tempCount(function) +
                      maxLoop(function.body);
    const int requested = 32 + slots * 8;
    return (requested + 15) & ~15;
}

void MasmEmitter::countUses(const Function& function, const Expr& expression,
                            std::unordered_map<int, int>& counts) {
    switch (expression.kind) {
        case Expr::Kind::Name: {
            const auto found = function.slots.find(expression.text);
            if (found != function.slots.end()) counts[found->second]++;
            break;
        }
        case Expr::Kind::Unary:
            if (expression.left) countUses(function, *expression.left, counts);
            break;
        case Expr::Kind::Binary:
            if (expression.right && !keepsRcxUnchanged(*expression.right)) needSpill_ = true;
            if (expression.left) countUses(function, *expression.left, counts);
            if (expression.right) countUses(function, *expression.right, counts);
            break;
        case Expr::Kind::Call:
        case Expr::Kind::ArrayLiteral:
            for (const auto& argument : expression.arguments)
                countUses(function, *argument, counts);
            break;
        case Expr::Kind::Member:
        case Expr::Kind::Index:
            if (expression.left) countUses(function, *expression.left, counts);
            if (expression.right) countUses(function, *expression.right, counts);
            break;
        case Expr::Kind::String:
            for (const auto& part : expression.stringParts)
                if (part.expression) countUses(function, *part.expression, counts);
            break;
        default:
            break;
    }
}

void MasmEmitter::countUses(const Function& function, const Stmt& statement,
                            std::unordered_map<int, int>& counts) {
    if (!statement.target && !statement.name.empty()) {
        const auto found = function.slots.find(statement.name);
        if (found != function.slots.end()) counts[found->second]++;
    }
    if (statement.expression) countUses(function, *statement.expression, counts);
    if (statement.target) {
        if (statement.target->left) countUses(function, *statement.target->left, counts);
        if (statement.target->right) countUses(function, *statement.target->right, counts);
    }
    if (statement.initializer) countUses(function, *statement.initializer, counts);
    if (statement.step) countUses(function, *statement.step, counts);
    for (const auto& branch : statement.branches) {
        if (branch.condition) countUses(function, *branch.condition, counts);
        for (const auto& body : branch.body) countUses(function, *body, counts);
    }
    for (const auto& body : statement.elseBody) countUses(function, *body, counts);
    for (const auto& body : statement.body) countUses(function, *body, counts);
}

void MasmEmitter::pickRegs(const Function& function) {
    slotRegs_.clear();
    usedRegs_.clear();
    needSpill_ = false;
    needShadow_ = false;
    for (const auto& body : function.body) {
        if (makesCall(*body)) {
            needShadow_ = true;
            break;
        }
    }
    std::unordered_map<int, int> counts;
    for (const auto& body : function.body) countUses(function, *body, counts);
    static const char* const pool[] = {"rbx", "rsi", "rdi", "r12", "r13", "r14"};
    for (const char* const reg : pool) {
        int best = -1;
        int bestCount = 0;
        for (const auto& entry : counts) {
            const int slot = entry.first;
            if (slotRegs_.count(slot)) continue;
            if (static_cast<std::size_t>(slot) < function.slotGlobal.size() &&
                function.slotGlobal[static_cast<std::size_t>(slot)]) continue;
            if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotTypes.size()) continue;
            if (function.slotTypes[static_cast<std::size_t>(slot)] == ValueType::Float) continue;
            if (entry.second > bestCount || (entry.second == bestCount && slot < best)) {
                best = slot;
                bestCount = entry.second;
            }
        }
        if (best < 0) break;
        slotRegs_[best] = reg;
        usedRegs_.push_back(reg);
    }
    if (needSpill_) usedRegs_.push_back("r15");
}

const char* MasmEmitter::spillReg() const {
    return needSpill_ ? "r15" : nullptr;
}

const char* MasmEmitter::slotReg(int slot) const {
    const auto found = slotRegs_.find(slot);
    return found == slotRegs_.end() ? nullptr : found->second.c_str();
}

const char* MasmEmitter::nameReg(const Function& function, const Expr& expression) const {
    if (expression.kind != Expr::Kind::Name) return nullptr;
    if (expression.type == ValueType::Float) return nullptr;
    const auto found = function.slots.find(expression.text);
    if (found == function.slots.end()) return nullptr;
    const int slot = found->second;
    if (slot < 0 || static_cast<std::size_t>(slot) >= function.slotTypes.size()) return nullptr;
    if (function.slotTypes[static_cast<std::size_t>(slot)] == ValueType::Float) return nullptr;
    return slotReg(slot);
}

bool MasmEmitter::makesCall(const Expr& expression) const {
    switch (expression.kind) {
        case Expr::Kind::Call:
        case Expr::Kind::ArrayLiteral:
        case Expr::Kind::Index:
        case Expr::Kind::Member:
        case Expr::Kind::String:
            return true;
        case Expr::Kind::Unary:
            return expression.left && makesCall(*expression.left);
        case Expr::Kind::Binary:
            return (expression.left && makesCall(*expression.left)) ||
                (expression.right && makesCall(*expression.right));
        default:
            return false;
    }
}

bool MasmEmitter::makesCall(const Stmt& statement) const {
    if (statement.expression && makesCall(*statement.expression)) return true;
    if (statement.target) {
        if (statement.target->left && makesCall(*statement.target->left)) return true;
        if (statement.target->right && makesCall(*statement.target->right)) return true;
    }
    if (statement.initializer && makesCall(*statement.initializer)) return true;
    if (statement.step && makesCall(*statement.step)) return true;
    for (const auto& branch : statement.branches) {
        if (branch.condition && makesCall(*branch.condition)) return true;
        for (const auto& body : branch.body)
            if (makesCall(*body)) return true;
    }
    for (const auto& body : statement.elseBody)
        if (makesCall(*body)) return true;
    for (const auto& body : statement.body)
        if (makesCall(*body)) return true;
    return false;
}

bool MasmEmitter::alwaysReturns(const Stmt& statement) const {
    if (statement.kind == Stmt::Kind::Return) return true;
    if (statement.kind == Stmt::Kind::Block) return alwaysReturns(statement.body);
    if (statement.kind == Stmt::Kind::If) {
        if (statement.elseBody.empty()) return false;
        for (const auto& branch : statement.branches)
            if (!alwaysReturns(branch.body)) return false;
        return alwaysReturns(statement.elseBody);
    }
    return false;
}

bool MasmEmitter::alwaysReturns(const std::vector<StmtPtr>& statements) const {
    if (statements.empty()) return false;
    return alwaysReturns(*statements.back());
}

std::string MasmEmitter::slotMemory(int slot) const {
    const auto index = static_cast<std::size_t>(slot);
    if (currentFunction_ && index < currentFunction_->slotGlobal.size() &&
        currentFunction_->slotGlobal[index])
        return "qword ptr [kith_global_" + currentFunction_->slotNames[index] + "]";
    return "qword ptr [rbp-" + std::to_string((slot + 1) * 8) + "]";
}

void MasmEmitter::storeSlot(int slot) {
    const char* reg = slotReg(slot);
    if (reg) code_ << "    mov " << reg << ", rax\n";
    else code_ << "    mov " << slotMemory(slot) << ", rax\n";
}

void MasmEmitter::loadSlot(int slot) {
    const char* reg = slotReg(slot);
    if (reg) code_ << "    mov rax, " << reg << "\n";
    else code_ << "    mov rax, " << slotMemory(slot) << "\n";
}

int MasmEmitter::tempCount(const Function& function) const {
    return maxTemp(function.body);
}

int MasmEmitter::maxTemp(const Expr& expression) const {
    int need = 0;
    if (expression.kind == Expr::Kind::Binary) {
        need = std::max(1 + maxTemp(*expression.right), maxTemp(*expression.left));
        if (expression.text == "/" || expression.text == "%") need = std::max(need, 2);
    } else if (expression.kind == Expr::Kind::Unary && expression.left) {
        need = maxTemp(*expression.left);
    } else if (expression.kind == Expr::Kind::Call ||
               expression.kind == Expr::Kind::ArrayLiteral) {
        const int count = static_cast<int>(expression.arguments.size());
        need = std::max(need, count + 1);
        for (const auto& argument : expression.arguments)
            need = std::max(need, count + 1 + maxTemp(*argument));
    } else if (expression.kind == Expr::Kind::Member && expression.left) {
        need = maxTemp(*expression.left);
    } else if (expression.kind == Expr::Kind::Index && expression.left && expression.right) {
        need = 2 + std::max(maxTemp(*expression.left), maxTemp(*expression.right));
        need = std::max(need, 3);
    } else if (expression.kind == Expr::Kind::String) {
        for (const auto& part : expression.stringParts)
            if (part.expression) need = std::max(need, 1 + maxTemp(*part.expression));
    }
    return need;
}

int MasmEmitter::maxTemp(const std::vector<StmtPtr>& statements) const {
    int need = 0;
    for (const auto& statement : statements) {
        const auto clauseTemp = [&](const Stmt* clause) {
            if (!clause || !clause->expression) return 0;
            int deepest = maxTemp(*clause->expression);
            if (!clause->target) return deepest;
            if (clause->target->left)
                deepest = std::max(deepest, maxTemp(*clause->target->left));
            if (clause->target->right)
                deepest = std::max(deepest, maxTemp(*clause->target->right));
            return 3 + deepest;
        };
        need = std::max(need, clauseTemp(statement.get()));
        need = std::max(need, clauseTemp(statement->initializer.get()));
        need = std::max(need, clauseTemp(statement->step.get()));
        for (const auto& branch : statement->branches) {
            if (branch.condition) need = std::max(need, maxTemp(*branch.condition));
            need = std::max(need, maxTemp(branch.body));
        }
        need = std::max(need, maxTemp(statement->elseBody));
        need = std::max(need, maxTemp(statement->body));
    }
    return need;
}

int MasmEmitter::maxLoop(const std::vector<StmtPtr>& statements, int depth) const {
    int need = depth;
    for (const auto& statement : statements) {
        if (statement->kind == Stmt::Kind::Repeat)
            need = std::max(need, maxLoop(statement->body, depth + 1));
        else
            need = std::max(need, maxLoop(statement->body, depth));
        for (const auto& branch : statement->branches)
            need = std::max(need, maxLoop(branch.body, depth));
        need = std::max(need, maxLoop(statement->elseBody, depth));
    }
    return need;
}

std::string MasmEmitter::functionLabel(const std::string& name) const {
    std::string label = "kith_fn_" + name;
    std::replace(label.begin(), label.end(), '.', '$');
    return label;
}

std::string MasmEmitter::fileRuntime() const {
    std::string out = R"ASM(
kith_file_read PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 60h
    mov rsi, rcx
    mov edx, 80000000h
    mov r8d, 1
    xor r9d, r9d
    mov dword ptr [rsp+20h], 3
    mov dword ptr [rsp+28h], 80h
    mov qword ptr [rsp+30h], 0
    call CreateFileA
    cmp rax, -1
    je kith_file_read_fail
    mov rbx, rax
    lea rdx, [rsp+40h]
    mov rcx, rbx
    call GetFileSizeEx
    test eax, eax
    jz kith_file_read_close_fail
    mov rdi, qword ptr [rsp+40h]
    test rdi, rdi
    jz kith_file_read_empty
    mov rax, 4000000h
    cmp rdi, rax
    ja kith_file_read_close_fail
    lea rcx, [rdi+1]
    call kith_alloc
    test rax, rax
    jz kith_file_read_close_fail
    mov rsi, rax
    lea r9, [rsp+48h]
    mov dword ptr [rsp+48h], 0
    mov rcx, rbx
    mov rdx, rsi
    mov r8, rdi
    mov qword ptr [rsp+20h], 0
    call ReadFile
    test eax, eax
    jz kith_file_read_free_fail
    mov eax, dword ptr [rsp+48h]
    mov byte ptr [rsi+rax], 0
    mov rcx, rbx
    call CloseHandle
    mov rax, rsi
    add rsp, 60h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_file_read_empty:
    mov rcx, rbx
    call CloseHandle
    lea rax, kith_empty_string
    add rsp, 60h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_file_read_free_fail:
    mov rdi, rsi
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, rdi
    call HeapFree
kith_file_read_close_fail:
    mov rcx, rbx
    call CloseHandle
kith_file_read_fail:
    lea rax, kith_empty_string
    add rsp, 60h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_file_read ENDP

kith_file_write PROC
    push rbx
    push rsi
    sub rsp, 48h
    mov rsi, rdx
    mov edx, 40000000h
    xor r8d, r8d
    xor r9d, r9d
    mov dword ptr [rsp+20h], 2
    mov dword ptr [rsp+28h], 80h
    mov qword ptr [rsp+30h], 0
    call CreateFileA
    cmp rax, -1
    je kith_file_write_fail
    mov rbx, rax
    mov rcx, rsi
    call lstrlenA
    lea r9, [rsp+40h]
    mov dword ptr [rsp+40h], 0
    mov r8d, eax
    mov rcx, rbx
    mov rdx, rsi
    mov qword ptr [rsp+20h], 0
    call WriteFile
    mov esi, eax
    mov rcx, rbx
    call CloseHandle
    test esi, esi
    jz kith_file_write_fail
    mov eax, 1
    add rsp, 48h
    pop rsi
    pop rbx
    ret
kith_file_write_fail:
    xor eax, eax
    add rsp, 48h
    pop rsi
    pop rbx
    ret
kith_file_write ENDP

kith_file_append PROC
    push rbx
    push rsi
    sub rsp, 58h
    mov rsi, rdx
    mov edx, 40000004h
    mov r8d, 1
    xor r9d, r9d
    mov dword ptr [rsp+20h], 4
    mov dword ptr [rsp+28h], 80h
    mov qword ptr [rsp+30h], 0
    call CreateFileA
    cmp rax, -1
    je kith_file_append_fail
    mov rbx, rax
    xor edx, edx
    lea r8, [rsp+40h]
    mov r9d, 2
    mov rcx, rbx
    call SetFilePointerEx
    test eax, eax
    jz kith_file_append_close_fail
    mov rcx, rsi
    call lstrlenA
    lea r9, [rsp+48h]
    mov dword ptr [rsp+48h], 0
    mov r8d, eax
    mov rcx, rbx
    mov rdx, rsi
    mov qword ptr [rsp+20h], 0
    call WriteFile
    mov esi, eax
    mov rcx, rbx
    call CloseHandle
    test esi, esi
    jz kith_file_append_fail
    mov eax, 1
    add rsp, 58h
    pop rsi
    pop rbx
    ret
kith_file_append_close_fail:
    mov rcx, rbx
    call CloseHandle
kith_file_append_fail:
    xor eax, eax
    add rsp, 58h
    pop rsi
    pop rbx
    ret
kith_file_append ENDP

kith_file_exists PROC
    sub rsp, 28h
    call GetFileAttributesA
    cmp eax, -1
    je kith_file_exists_no
    mov eax, 1
    add rsp, 28h
    ret
kith_file_exists_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_file_exists ENDP

kith_file_list PROC
    push rbx
    push rsi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 1A8h
    mov rsi, rcx
    mov rcx, rsi
    call lstrlenA
    mov rbx, rax
    test rbx, rbx
    jz kith_list_empty
    mov al, byte ptr [rsi+rbx-1]
    cmp al, 92
    je kith_list_star
    cmp al, 47
    je kith_list_star
    mov byte ptr [rsp+20h], 92
    mov byte ptr [rsp+21h], 42
    mov r15, 2
    jmp kith_list_pattern
kith_list_star:
    mov byte ptr [rsp+20h], 42
    mov r15, 1
kith_list_pattern:
    lea rcx, [rbx+r15+1]
    call kith_alloc
    test rax, rax
    jz kith_list_fail
    mov r12, rax
    mov rcx, rax
    mov rdx, rsi
    mov r8, rbx
    call kith_memcpy
    mov rax, r12
    add rax, rbx
    mov rdx, qword ptr [rsp+20h]
    mov word ptr [rax], dx
    mov byte ptr [rax+r15], 0
    mov rsi, r12
    lea rdx, [rsp+60h]
    mov rcx, rsi
    call FindFirstFileA
    cmp rax, -1
    je kith_list_empty
    mov qword ptr [rsp+28h], rax
    xor r13d, r13d
    lea rbx, [rsp+60h+44]
kith_list_count:
    mov al, byte ptr [rbx]
    cmp al, 46
    jne kith_list_hit
    mov al, byte ptr [rbx+1]
    test al, al
    jz kith_list_next
    cmp al, 46
    jne kith_list_hit
    mov al, byte ptr [rbx+2]
    test al, al
    jz kith_list_next
kith_list_hit:
    inc r13
kith_list_next:
    mov rcx, qword ptr [rsp+28h]
    lea rdx, [rsp+60h]
    call FindNextFileA
    test eax, eax
    jnz kith_list_count
    mov rcx, qword ptr [rsp+28h]
    call FindClose
    mov rcx, r13
    call kith_array_make
    test rax, rax
    jz kith_list_fail
    mov r12, rax
    mov qword ptr [r12], r13
    xor r14d, r14d
    mov rcx, rsi
    lea rdx, [rsp+60h]
    call FindFirstFileA
    cmp rax, -1
    je kith_list_shrunk
    mov qword ptr [rsp+28h], rax
kith_list_fill:
    cmp r14, r13
    jae kith_list_bump
    mov al, byte ptr [rbx]
    cmp al, 46
    jne kith_list_take
    mov al, byte ptr [rbx+1]
    test al, al
    jz kith_list_bump
    cmp al, 46
    jne kith_list_take
    mov al, byte ptr [rbx+2]
    test al, al
    jz kith_list_bump
kith_list_take:
    mov rcx, rbx
    call lstrlenA
    mov r15, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_list_noclose
    mov qword ptr [rsp+30h], rax
    mov rcx, rax
    mov rdx, rbx
    mov r8, r15
    call kith_memcpy
    mov rax, qword ptr [rsp+30h]
    mov byte ptr [rax+r15], 0
    mov qword ptr [r12+r14*8+24], rax
    inc r14
kith_list_bump:
    mov rcx, qword ptr [rsp+28h]
    lea rdx, [rsp+60h]
    call FindNextFileA
    test eax, eax
    jnz kith_list_fill
    mov rcx, qword ptr [rsp+28h]
    call FindClose
    mov qword ptr [r12], r14
    mov rax, r12
    add rsp, 1A8h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_list_noclose:
    mov rcx, qword ptr [rsp+28h]
    call FindClose
    jmp kith_list_fail
kith_list_shrunk:
    mov qword ptr [r12], r14
    mov rax, r12
    add rsp, 1A8h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_list_empty:
    xor ecx, ecx
    call kith_array_make
    test rax, rax
    jz kith_list_fail
    mov qword ptr [rax], 0
    add rsp, 1A8h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_list_fail:
    xor eax, eax
    add rsp, 1A8h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_file_list ENDP

kith_file_remove PROC
    sub rsp, 28h
    call DeleteFileA
    test eax, eax
    jz kith_file_remove_no
    mov eax, 1
    add rsp, 28h
    ret
kith_file_remove_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_file_remove ENDP

kith_file_rename PROC
    sub rsp, 28h
    call MoveFileA
    test eax, eax
    jz kith_file_rename_no
    mov eax, 1
    add rsp, 28h
    ret
kith_file_rename_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_file_rename ENDP

kith_file_copy PROC
    sub rsp, 28h
    xor r8d, r8d
    call CopyFileA
    test eax, eax
    jz kith_file_copy_no
    mov eax, 1
    add rsp, 28h
    ret
kith_file_copy_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_file_copy ENDP
kith_file_size PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 60h
    mov rsi, rcx
    mov edx, 80000000h
    mov r8d, 1
    xor r9d, r9d
    mov dword ptr [rsp+20h], 3
    mov dword ptr [rsp+28h], 80h
    mov qword ptr [rsp+30h], 0
    call CreateFileA
    cmp rax, -1
    je kith_file_size_zero
    mov rbx, rax
    lea rdx, [rsp+40h]
    mov rcx, rbx
    call GetFileSizeEx
    test eax, eax
    jz kith_file_size_close_zero
    mov rcx, rbx
    call CloseHandle
    mov rax, qword ptr [rsp+40h]
    add rsp, 60h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_file_size_close_zero:
    mov rcx, rbx
    call CloseHandle
kith_file_size_zero:
    xor eax, eax
    add rsp, 60h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_file_size ENDP
kith_file_isdir PROC
    sub rsp, 28h
    call GetFileAttributesA
    cmp eax, -1
    je kith_file_isdir_no
    test eax, 10h
    jz kith_file_isdir_no
    mov eax, 1
    add rsp, 28h
    ret
kith_file_isdir_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_file_isdir ENDP
)ASM";
    out += R"ASM(
kith_string_starts_with PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    call lstrlenA
    mov rdi, rax
    mov rcx, rsi
    call lstrlenA
    cmp rax, rdi
    ja kith_string_starts_with_no
    test rax, rax
    jz kith_string_starts_with_yes
    mov r8, rax
    mov rcx, rbx
    mov rdx, rsi
    call kith_memcmp
    test eax, eax
    jnz kith_string_starts_with_no
kith_string_starts_with_yes:
    mov eax, 1
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_starts_with_no:
    xor eax, eax
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_starts_with ENDP
kith_string_ends_with PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    call lstrlenA
    mov rdi, rax
    mov rcx, rsi
    call lstrlenA
    cmp rax, rdi
    ja kith_string_ends_with_no
    test rax, rax
    jz kith_string_ends_with_yes
    mov r8, rax
    lea rcx, [rbx+rdi]
    sub rcx, rax
    mov rdx, rsi
    call kith_memcmp
    test eax, eax
    jnz kith_string_ends_with_no
kith_string_ends_with_yes:
    mov eax, 1
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_ends_with_no:
    xor eax, eax
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_ends_with ENDP
kith_os_run PROC
    push rbx
    sub rsp, 20h
    mov rdx, rcx
    lea rcx, kith_shell_open
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_shell_close
    call kith_string_concat
    mov rcx, rax
    mov edx, 1
    call kith_start_command
    add rsp, 20h
    pop rbx
    ret
kith_os_run ENDP

kith_fail PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call kith_worker_context
    mov rsi, rax
    test rsi, rsi
    jz kith_fail_report
    mov rcx, qword ptr [rsi+40]
    call kith_await_turn
    mov rcx, qword ptr [rsi]
    test rcx, rcx
    jz kith_fail_report
    mov rdx, qword ptr [rsi+8]
    call kith_print_held
kith_fail_report:
    lea rcx, kith_order_lock
    call AcquireSRWLockExclusive
    mov rcx, rbx
    call lstrlenA
    mov edx, eax
    mov rcx, rbx
    call kith_err_put
    mov ecx, 1
    call ExitProcess
    int 3
kith_fail ENDP

kith_sys_exec PROC
    sub rsp, 28h
    xor edx, edx
    call kith_start_command
    add rsp, 28h
    ret
kith_sys_exec ENDP

kith_start_command PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 0E0h
    mov dword ptr [rsp+0D4h], edx
    mov rsi, rcx
    call kith_out_flush
    mov rcx, rsi
    call lstrlenA
    mov rbx, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_sys_exec_neg
    mov rdi, rax
    mov qword ptr [rsp+0D8h], rax
    mov rcx, rax
    mov rdx, rsi
    mov r8, rbx
    call kith_memcpy
    mov rax, qword ptr [rsp+0D8h]
    mov byte ptr [rax+rbx], 0
    lea rax, [rsp+50h]
    mov rcx, 104
kith_sys_exec_zero:
    mov byte ptr [rax], 0
    inc rax
    dec rcx
    jnz kith_sys_exec_zero
    mov dword ptr [rsp+50h], 104
    xor ecx, ecx
    mov rdx, rdi
    xor r8d, r8d
    xor r9d, r9d
    mov eax, dword ptr [rsp+0D4h]
    mov qword ptr [rsp+20h], rax
    xor eax, 1
    shl eax, 27
    mov dword ptr [rsp+28h], eax
    mov qword ptr [rsp+30h], 0
    mov qword ptr [rsp+38h], 0
    lea rax, [rsp+50h]
    mov qword ptr [rsp+40h], rax
    lea rax, [rsp+0B8h]
    mov qword ptr [rsp+48h], rax
    call CreateProcessA
    test eax, eax
    jz kith_sys_exec_free_neg
    mov rcx, qword ptr [rsp+0B8h]
    mov edx, 0FFFFFFFFh
    call WaitForSingleObject
    mov rcx, qword ptr [rsp+0B8h]
    lea rdx, [rsp+0D0h]
    call GetExitCodeProcess
    mov rcx, qword ptr [rsp+0B8h]
    call CloseHandle
    mov rcx, qword ptr [rsp+0C0h]
    call CloseHandle
    mov rcx, qword ptr [rsp+0D8h]
    call kith_free
    mov eax, dword ptr [rsp+0D0h]
    add rsp, 0E0h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_sys_exec_free_neg:
    mov rcx, qword ptr [rsp+0D8h]
    call kith_free
kith_sys_exec_neg:
    mov rax, -1
    add rsp, 0E0h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_start_command ENDP
kith_net_resolve PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 260h
    mov rsi, rcx
    mov ecx, 202h
    lea rdx, [rsp+20h]
    call WSAStartup
    test eax, eax
    jnz kith_net_resolve_empty
    lea rax, [rsp+220h]
    mov ecx, 48
kith_net_resolve_zero:
    mov byte ptr [rax], 0
    inc rax
    dec ecx
    jnz kith_net_resolve_zero
    mov dword ptr [rsp+224h], 2
    mov rcx, rsi
    xor edx, edx
    lea r8, [rsp+220h]
    lea r9, [rsp+250h]
    mov qword ptr [rsp+250h], 0
    call getaddrinfo
    test eax, eax
    jnz kith_net_resolve_started_empty
    mov rbx, qword ptr [rsp+250h]
    test rbx, rbx
    jz kith_net_resolve_started_empty
    mov rax, qword ptr [rbx+32]
    mov ecx, dword ptr [rax+4]
    call inet_ntoa
    test rax, rax
    jz kith_net_resolve_free_empty
    mov rsi, rax
    mov rcx, rax
    call lstrlenA
    mov rdi, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_net_resolve_free_empty
    mov qword ptr [rsp+258h], rax
    mov rcx, rax
    mov rdx, rsi
    mov r8, rdi
    call kith_memcpy
    mov rax, qword ptr [rsp+258h]
    mov byte ptr [rax+rdi], 0
    mov rcx, rbx
    call freeaddrinfo
    call WSACleanup
    mov rax, qword ptr [rsp+258h]
    add rsp, 260h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_resolve_free_empty:
    mov rcx, rbx
    call freeaddrinfo
kith_net_resolve_started_empty:
    call WSACleanup
kith_net_resolve_empty:
    lea rax, kith_empty_string
    add rsp, 260h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_resolve ENDP
)ASM";
    out += R"ASM(
kith_net_handle PROC
    sub rsp, 28h
    test rcx, rcx
    jz kith_net_handle_zero
    cmp rcx, 1024
    ja kith_net_handle_zero
    lea rax, kith_net_table
    mov rax, qword ptr [rax+rcx*8-8]
    add rsp, 28h
    ret
kith_net_handle_zero:
    xor eax, eax
    add rsp, 28h
    ret
kith_net_handle ENDP
kith_net_store PROC
    push rbx
    sub rsp, 20h
    test rcx, rcx
    jz kith_net_store_zero
    cmp rcx, -1
    je kith_net_store_zero
    mov rbx, rcx
    lea rcx, kith_shared_lock
    call AcquireSRWLockExclusive
    lea rax, kith_net_table
    mov ecx, 1
kith_net_store_loop:
    cmp qword ptr [rax+rcx*8-8], 0
    jne kith_net_store_next
    mov qword ptr [rax+rcx*8-8], rbx
    mov rbx, rcx
    jmp kith_net_store_leave
kith_net_store_next:
    inc rcx
    cmp rcx, 1024
    jbe kith_net_store_loop
    xor ebx, ebx
kith_net_store_leave:
    lea rcx, kith_shared_lock
    call ReleaseSRWLockExclusive
    mov rax, rbx
    add rsp, 20h
    pop rbx
    ret
kith_net_store_zero:
    xor eax, eax
    add rsp, 20h
    pop rbx
    ret
kith_net_store ENDP
kith_net_connect PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 260h
    mov rsi, rcx
    mov edi, edx
    mov ecx, 202h
    lea rdx, [rsp+20h]
    call WSAStartup
    test eax, eax
    jnz kith_net_connect_zero
    lea rax, [rsp+220h]
    mov ecx, 48
kith_net_connect_zerohints:
    mov byte ptr [rax], 0
    inc rax
    dec ecx
    jnz kith_net_connect_zerohints
    mov dword ptr [rsp+224h], 2
    mov rcx, rsi
    xor edx, edx
    lea r8, [rsp+220h]
    lea r9, [rsp+250h]
    mov qword ptr [rsp+250h], 0
    call getaddrinfo
    test eax, eax
    jnz kith_net_connect_started_empty
    mov ecx, 2
    mov edx, 1
    mov r8d, 6
    call socket
    cmp rax, -1
    je kith_net_connect_free_empty
    mov rbx, rax
    mov rax, qword ptr [rsp+250h]
    mov rax, qword ptr [rax+32]
    mov ecx, edi
    xchg cl, ch
    mov word ptr [rax+2], cx
    mov rax, qword ptr [rsp+250h]
    mov rdx, qword ptr [rax+32]
    mov r8d, dword ptr [rax+16]
    mov rcx, rbx
    call connect
    test eax, eax
    jz kith_net_connected
    mov rcx, rbx
    call closesocket
kith_net_connect_free_empty:
    mov rcx, qword ptr [rsp+250h]
    call freeaddrinfo
kith_net_connect_started_empty:
    call WSACleanup
kith_net_connect_zero:
    xor eax, eax
    add rsp, 260h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_connected:
    mov rcx, qword ptr [rsp+250h]
    call freeaddrinfo
    mov rcx, rbx
    call kith_net_store
    add rsp, 260h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_connect ENDP
kith_net_send PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rsi, rdx
    call kith_net_handle
    test rax, rax
    jz kith_net_send_zero
    mov rbx, rax
    mov rcx, rsi
    call lstrlenA
    mov rcx, rbx
    mov rdx, rsi
    mov r8d, eax
    xor r9d, r9d
    call send
    cmp eax, 0
    jl kith_net_send_zero
    movsxd rax, eax
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_send_zero:
    xor eax, eax
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_send ENDP
kith_net_recv PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call kith_net_handle
    test rax, rax
    jz kith_net_recv_empty
    mov rbx, rax
    mov rcx, 65536
    call kith_alloc
    test rax, rax
    jz kith_net_recv_empty
    mov rsi, rax
    mov rcx, rbx
    mov rdx, rsi
    mov r8d, 65536
    xor r9d, r9d
    call recv
    test eax, eax
    jle kith_net_recv_free_empty
    mov byte ptr [rsi+rax], 0
    mov rax, rsi
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_recv_free_empty:
    mov rcx, rsi
    call kith_free
kith_net_recv_empty:
    lea rax, kith_empty_string
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_recv ENDP
kith_net_close PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call kith_net_handle
    test rax, rax
    jz kith_net_close_zero
    mov rsi, rax
    dec rbx
    shl rbx, 3
    lea rax, kith_net_table
    mov qword ptr [rax+rbx], 0
    mov rcx, rsi
    call closesocket
    test eax, eax
    jnz kith_net_close_zero
    mov eax, 1
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_close_zero:
    xor eax, eax
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_close ENDP

kith_net_listen_or_stop PROC
    push rbx
    sub rsp, 20h
    mov rbx, rcx
    call kith_net_listen
    test rax, rax
    jz kith_net_listen_or_stop_fail
    add rsp, 20h
    pop rbx
    ret
kith_net_listen_or_stop_fail:
    lea rcx, kith_listen_fail_head
    call kith_print_err
    mov rcx, rbx
    call kith_print_err_i64
    lea rcx, kith_listen_fail_tail
    call kith_print_err
    mov ecx, 1
    call ExitProcess
    int 3
kith_net_listen_or_stop ENDP

kith_net_reply PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    mov rsi, rdx
    mov rcx, rsi
    call lstrlenA
    mov ecx, eax
    call kith_string_from_int
    mov rdx, rax
    lea rcx, kith_reply_head
    call kith_string_concat
    mov rcx, rax
    lea rdx, kith_reply_tail
    call kith_string_concat
    mov rcx, rax
    mov rdx, rsi
    call kith_string_concat
    mov rdx, rax
    mov rcx, rbx
    call kith_net_send
    mov rdi, rax
    mov rcx, rbx
    call kith_net_close
    mov rax, rdi
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_reply ENDP
kith_net_listen PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 230h
    mov edi, ecx
    mov ecx, 202h
    lea rdx, [rsp+20h]
    call WSAStartup
    test eax, eax
    jnz kith_net_listen_zero
    mov ecx, 2
    mov edx, 1
    mov r8d, 6
    call socket
    cmp rax, -1
    je kith_net_listen_started_empty
    mov rbx, rax
    mov qword ptr [rsp+220h], 0
    mov qword ptr [rsp+228h], 0
    mov word ptr [rsp+220h], 2
    mov eax, edi
    xchg al, ah
    mov word ptr [rsp+222h], ax
    mov rcx, rbx
    lea rdx, [rsp+220h]
    mov r8d, 16
    call bind
    test eax, eax
    jnz kith_net_listen_bind_fail
    mov rcx, rbx
    mov edx, 128
    call listen
    test eax, eax
    jnz kith_net_listen_bind_fail
    mov rcx, rbx
    call kith_net_store
    add rsp, 230h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_listen_bind_fail:
    mov rcx, rbx
    call closesocket
kith_net_listen_started_empty:
    call WSACleanup
kith_net_listen_zero:
    xor eax, eax
    add rsp, 230h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_net_listen ENDP
kith_net_accept PROC
    push rbx
    push rsi
    sub rsp, 28h
    mov rbx, rcx
    call kith_net_handle
    test rax, rax
    jz kith_net_accept_zero
    mov rcx, rax
    xor edx, edx
    xor r8d, r8d
    call accept
    cmp rax, -1
    je kith_net_accept_zero
    mov rbx, rax
    mov rcx, rax
    call kith_net_store
    test rax, rax
    jnz kith_net_accept_done
    mov rcx, rbx
    call closesocket
kith_net_accept_zero:
    xor eax, eax
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_accept_done:
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_net_accept ENDP
kith_file_lines PROC
    push rbx
    push rsi
    sub rsp, 28h
    call kith_file_read
    mov rbx, rax
    mov rcx, rax
    call kith_string_lines
    mov rsi, rax
    lea rax, kith_empty_string
    cmp rbx, rax
    je kith_file_lines_done
    mov rcx, rbx
    call kith_free
kith_file_lines_done:
    mov rax, rsi
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_file_lines ENDP
kith_string_chars PROC
    push rbx
    push r12
    push r13
    push r14
    sub rsp, 28h
    mov rbx, rcx
    call lstrlenA
    mov r13, rax
    mov rcx, rax
    call kith_array_make
    test rax, rax
    jz kith_schars_fail
    mov r12, rax
    mov qword ptr [r12], r13
    xor r14d, r14d
kith_schars_fill:
    cmp r14, r13
    jae kith_schars_done
    mov rcx, 2
    call kith_alloc
    test rax, rax
    jz kith_schars_partial
    movzx r10d, byte ptr [rbx+r14]
    mov byte ptr [rax], r10b
    mov byte ptr [rax+1], 0
    mov qword ptr [r12+r14*8+24], rax
    inc r14
    jmp kith_schars_fill
kith_schars_partial:
    mov qword ptr [r12], r14
kith_schars_done:
    mov rax, r12
    add rsp, 28h
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_schars_fail:
    xor eax, eax
    add rsp, 28h
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_string_chars ENDP
)ASM";
    out += R"ASM(
kith_hex_digit PROC
    movzx eax, cl
    cmp al, 48
    jb kith_hex_digit_bad
    cmp al, 57
    jbe kith_hex_digit_dec
    cmp al, 65
    jb kith_hex_digit_bad
    cmp al, 70
    jbe kith_hex_digit_up
    cmp al, 97
    jb kith_hex_digit_bad
    cmp al, 102
    ja kith_hex_digit_bad
    sub eax, 87
    ret
kith_hex_digit_up:
    sub eax, 55
    ret
kith_hex_digit_dec:
    sub eax, 48
    ret
kith_hex_digit_bad:
    mov eax, -1
    ret
kith_hex_digit ENDP
kith_string_encode_hex PROC
    push rbx
    push rsi
    push r12
    push r14
    sub rsp, 28h
    mov rbx, rcx
    call lstrlenA
    mov rsi, rax
    lea rcx, [rsi*2+1]
    call kith_alloc
    test rax, rax
    jz kith_string_encode_hex_empty
    mov r12, rax
    xor r14d, r14d
kith_string_encode_hex_loop:
    cmp r14, rsi
    jae kith_string_encode_hex_done
    movzx ecx, byte ptr [rbx+r14]
    mov eax, ecx
    shr eax, 4
    cmp al, 10
    jb kith_string_encode_hex_hi_d
    add al, 87
    jmp kith_string_encode_hex_hi_s
kith_string_encode_hex_hi_d:
    add al, 48
kith_string_encode_hex_hi_s:
    mov byte ptr [r12+r14*2], al
    and cl, 15
    cmp cl, 10
    jb kith_string_encode_hex_lo_d
    add cl, 87
    jmp kith_string_encode_hex_lo_s
kith_string_encode_hex_lo_d:
    add cl, 48
kith_string_encode_hex_lo_s:
    mov byte ptr [r12+r14*2+1], cl
    inc r14
    jmp kith_string_encode_hex_loop
kith_string_encode_hex_done:
    lea rax, [rsi*2]
    mov byte ptr [r12+rax], 0
    mov rax, r12
    add rsp, 28h
    pop r14
    pop r12
    pop rsi
    pop rbx
    ret
kith_string_encode_hex_empty:
    lea rax, kith_empty_string
    add rsp, 28h
    pop r14
    pop r12
    pop rsi
    pop rbx
    ret
kith_string_encode_hex ENDP
kith_string_decode_hex PROC
    push rbx
    push rsi
    push r12
    push r13
    push r14
    sub rsp, 20h
    mov rbx, rcx
    call lstrlenA
    mov rsi, rax
    test rsi, 1
    jnz kith_string_decode_hex_empty
    mov r13, rsi
    shr r13, 1
    lea rcx, [r13+1]
    call kith_alloc
    test rax, rax
    jz kith_string_decode_hex_fail
    mov r12, rax
    xor r14d, r14d
kith_string_decode_hex_loop:
    cmp r14, r13
    jae kith_string_decode_hex_done
    lea rax, [r14*2]
    movzx rcx, byte ptr [rbx+rax]
    call kith_hex_digit
    cmp eax, -1
    je kith_string_decode_hex_free_empty
    mov r10d, eax
    lea rax, [r14*2]
    movzx rcx, byte ptr [rbx+rax+1]
    call kith_hex_digit
    cmp eax, -1
    je kith_string_decode_hex_free_empty
    shl r10d, 4
    or r10d, eax
    mov byte ptr [r12+r14], r10b
    inc r14
    jmp kith_string_decode_hex_loop
kith_string_decode_hex_done:
    mov byte ptr [r12+r13], 0
    mov rax, r12
    add rsp, 20h
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_string_decode_hex_free_empty:
    mov rcx, r12
    call kith_free
kith_string_decode_hex_empty:
    lea rax, kith_empty_string
    add rsp, 20h
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_string_decode_hex_fail:
    xor eax, eax
    add rsp, 20h
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rbx
    ret
kith_string_decode_hex ENDP
kith_string_lines PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    sub rsp, 38h
    mov rbx, rcx
    mov rsi, rcx
    call lstrlenA
    mov rsi, rax
    test rsi, rsi
    jz kith_slines_empty
    xor r13d, r13d
    mov rdi, rbx
kith_slines_count:
    cmp byte ptr [rdi], 10
    jne kith_slines_count_next
    inc r13
kith_slines_count_next:
    inc rdi
    lea rax, [rbx+rsi]
    cmp rdi, rax
    jb kith_slines_count
    lea rax, [rbx+rsi-1]
    cmp byte ptr [rax], 10
    je kith_slines_sized
    inc r13
kith_slines_sized:
    mov rcx, r13
    call kith_array_make
    test rax, rax
    jz kith_slines_fail
    mov r12, rax
    mov qword ptr [r12], r13
    xor r14d, r14d
    mov rdi, rbx
kith_slines_fill:
    cmp r14, r13
    jae kith_slines_done
    mov rax, rdi
kith_slines_scan:
    lea rdx, [rbx+rsi]
    cmp rax, rdx
    jae kith_slines_seg
    cmp byte ptr [rax], 10
    je kith_slines_seg
    inc rax
    jmp kith_slines_scan
kith_slines_seg:
    mov qword ptr [rsp+30h], rax
    mov rdx, rax
    sub rdx, rdi
    test rdx, rdx
    jz kith_slines_copy
    cmp byte ptr [rax-1], 13
    jne kith_slines_copy
    dec rdx
kith_slines_copy:
    mov qword ptr [rsp+20h], rdx
    lea rcx, [rdx+1]
    call kith_alloc
    test rax, rax
    jz kith_slines_partial
    mov qword ptr [rsp+28h], rax
    mov rcx, rax
    mov rdx, rdi
    mov r8, qword ptr [rsp+20h]
    call kith_memcpy
    mov rax, qword ptr [rsp+28h]
    mov rdx, qword ptr [rsp+20h]
    mov byte ptr [rax+rdx], 0
    mov qword ptr [r12+r14*8+24], rax
    inc r14
    mov rdi, qword ptr [rsp+30h]
    lea rax, [rbx+rsi]
    cmp rdi, rax
    jae kith_slines_fill
    cmp byte ptr [rdi], 10
    jne kith_slines_fill
    inc rdi
    jmp kith_slines_fill
kith_slines_partial:
    mov qword ptr [r12], r14
kith_slines_done:
    mov rax, r12
    add rsp, 38h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_slines_empty:
    xor ecx, ecx
    call kith_array_make
    test rax, rax
    jz kith_slines_fail
    mov qword ptr [rax], 0
    add rsp, 38h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_slines_fail:
    xor eax, eax
    add rsp, 38h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_lines ENDP
kith_time_date PROC
    sub rsp, 38h
    lea rcx, [rsp+20h]
    call GetLocalTime
    mov rcx, 12
    call kith_alloc
    test rax, rax
    jz kith_time_date_fail
    mov r10, rax
    movzx eax, word ptr [rsp+20h]
    mov ecx, 1000
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10], al
    mov eax, edx
    mov ecx, 100
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+1], al
    mov eax, edx
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+2], al
    add dl, 48
    mov byte ptr [r10+3], dl
    mov byte ptr [r10+4], 45
    movzx eax, word ptr [rsp+22h]
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+5], al
    add dl, 48
    mov byte ptr [r10+6], dl
    mov byte ptr [r10+7], 45
    movzx eax, word ptr [rsp+26h]
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+8], al
    add dl, 48
    mov byte ptr [r10+9], dl
    mov byte ptr [r10+10], 0
    mov rax, r10
    add rsp, 38h
    ret
kith_time_date_fail:
    xor eax, eax
    add rsp, 38h
    ret
kith_time_date ENDP
kith_time_clock PROC
    sub rsp, 38h
    lea rcx, [rsp+20h]
    call GetLocalTime
    mov rcx, 9
    call kith_alloc
    test rax, rax
    jz kith_time_clock_fail
    mov r10, rax
    movzx eax, word ptr [rsp+28h]
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10], al
    add dl, 48
    mov byte ptr [r10+1], dl
    mov byte ptr [r10+2], 58
    movzx eax, word ptr [rsp+2Ah]
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+3], al
    add dl, 48
    mov byte ptr [r10+4], dl
    mov byte ptr [r10+5], 58
    movzx eax, word ptr [rsp+2Ch]
    mov ecx, 10
    xor edx, edx
    div ecx
    add al, 48
    mov byte ptr [r10+6], al
    add dl, 48
    mov byte ptr [r10+7], dl
    mov byte ptr [r10+8], 0
    mov rax, r10
    add rsp, 38h
    ret
kith_time_clock_fail:
    xor eax, eax
    add rsp, 38h
    ret
kith_time_clock ENDP
kith_sys_open PROC
    sub rsp, 38h
    mov r8, rcx
    xor ecx, ecx
    xor edx, edx
    xor r9d, r9d
    mov qword ptr [rsp+20h], 0
    mov dword ptr [rsp+28h], 1
    call ShellExecuteA
    cmp rax, 32
    jbe kith_sys_open_zero
    mov eax, 1
    add rsp, 38h
    ret
kith_sys_open_zero:
    xor eax, eax
    add rsp, 38h
    ret
kith_sys_open ENDP
)ASM";
    out += R"ASM(
kith_b64_encode PROC
    cmp cl, 26
    jb kith_b64_encode_up
    cmp cl, 52
    jb kith_b64_encode_lo
    cmp cl, 62
    jb kith_b64_encode_digit
    je kith_b64_encode_plus
    mov al, 47
    ret
kith_b64_encode_plus:
    mov al, 43
    ret
kith_b64_encode_digit:
    mov al, cl
    sub al, 4
    ret
kith_b64_encode_lo:
    mov al, cl
    add al, 71
    ret
kith_b64_encode_up:
    mov al, cl
    add al, 65
    ret
kith_b64_encode ENDP
kith_b64_decode PROC
    cmp cl, 65
    jb kith_b64_decode_high
    cmp cl, 91
    jb kith_b64_decode_up
    cmp cl, 97
    jb kith_b64_decode_high
    cmp cl, 123
    jb kith_b64_decode_lo
kith_b64_decode_high:
    cmp cl, 48
    jb kith_b64_decode_bad
    cmp cl, 58
    jb kith_b64_decode_digit
    cmp cl, 43
    je kith_b64_decode_plus
    cmp cl, 47
    je kith_b64_decode_slash
    cmp cl, 61
    je kith_b64_decode_pad
kith_b64_decode_bad:
    mov eax, -1
    ret
kith_b64_decode_up:
    movzx eax, cl
    sub eax, 65
    ret
kith_b64_decode_lo:
    movzx eax, cl
    sub eax, 71
    ret
kith_b64_decode_digit:
    movzx eax, cl
    add eax, 4
    ret
kith_b64_decode_plus:
    mov eax, 62
    ret
kith_b64_decode_slash:
    mov eax, 63
    ret
kith_b64_decode_pad:
    xor eax, eax
    ret
kith_b64_decode ENDP
kith_string_encode64 PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    sub rsp, 28h
    mov rbx, rcx
    call lstrlenA
    mov rsi, rax
    lea rax, [rax+2]
    xor edx, edx
    mov ecx, 3
    div rcx
    shl rax, 2
    mov r13, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_string_encode64_fail
    mov r12, rax
    xor edi, edi
    xor r14d, r14d
kith_string_encode64_loop:
    cmp rdi, rsi
    jae kith_string_encode64_done
    mov rax, rsi
    sub rax, rdi
    movzx r8d, byte ptr [rbx+rdi]
    cmp rax, 1
    ja kith_string_encode64_b1
    xor r9d, r9d
    jmp kith_string_encode64_b2
kith_string_encode64_b1:
    movzx r9d, byte ptr [rbx+rdi+1]
kith_string_encode64_b2:
    cmp rax, 2
    ja kith_string_encode64_b3
    xor r10d, r10d
    jmp kith_string_encode64_pack
kith_string_encode64_b3:
    movzx r10d, byte ptr [rbx+rdi+2]
kith_string_encode64_pack:
    mov r11, rax
    mov ecx, r8d
    shr ecx, 2
    call kith_b64_encode
    mov byte ptr [r12+r14], al
    mov ecx, r8d
    and ecx, 3
    shl ecx, 4
    mov edx, r9d
    shr edx, 4
    or ecx, edx
    call kith_b64_encode
    mov byte ptr [r12+r14+1], al
    mov ecx, r9d
    and ecx, 15
    shl ecx, 2
    mov edx, r10d
    shr edx, 6
    or ecx, edx
    call kith_b64_encode
    mov byte ptr [r12+r14+2], al
    mov ecx, r10d
    and ecx, 63
    call kith_b64_encode
    mov byte ptr [r12+r14+3], al
    cmp r11, 1
    ja kith_string_encode64_second
    mov byte ptr [r12+r14+2], 61
    mov byte ptr [r12+r14+3], 61
    jmp kith_string_encode64_next
kith_string_encode64_second:
    cmp r11, 2
    ja kith_string_encode64_next
    mov byte ptr [r12+r14+3], 61
kith_string_encode64_next:
    add rdi, 3
    add r14, 4
    jmp kith_string_encode64_loop
kith_string_encode64_done:
    mov byte ptr [r12+r13], 0
    mov rax, r12
    add rsp, 28h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_encode64_fail:
    xor eax, eax
    add rsp, 28h
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_encode64 ENDP
kith_string_decode64 PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 20h
    mov rbx, rcx
    call lstrlenA
    mov rsi, rax
    test rsi, rsi
    jz kith_string_decode64_empty
    test rsi, 3
    jnz kith_string_decode64_empty
    xor edi, edi
kith_string_decode64_findpad:
    cmp rdi, rsi
    jae kith_string_decode64_nopad
    cmp byte ptr [rbx+rdi], 61
    jne kith_string_decode64_nextpad
    jmp kith_string_decode64_gotpad
kith_string_decode64_nextpad:
    inc rdi
    jmp kith_string_decode64_findpad
kith_string_decode64_gotpad:
    mov rax, rdi
kith_string_decode64_checkpad:
    cmp rax, rsi
    jae kith_string_decode64_padok
    cmp byte ptr [rbx+rax], 61
    jne kith_string_decode64_empty
    inc rax
    jmp kith_string_decode64_checkpad
kith_string_decode64_padok:
    mov rax, rsi
    sub rax, rdi
    cmp rax, 2
    ja kith_string_decode64_empty
    mov rax, rsi
    shr rax, 2
    lea rax, [rax*2+rax]
    sub rax, rsi
    add rax, rdi
    mov r13, rax
    jmp kith_string_decode64_sized
kith_string_decode64_nopad:
    mov rax, rsi
    shr rax, 2
    lea rax, [rax*2+rax]
    mov r13, rax
kith_string_decode64_sized:
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_string_decode64_fail
    mov r12, rax
    xor r14d, r14d
    xor r15d, r15d
kith_string_decode64_loop:
    cmp r14, rsi
    jae kith_string_decode64_done
    movzx rcx, byte ptr [rbx+r14]
    call kith_b64_decode
    cmp eax, -1
    je kith_string_decode64_free_empty
    mov r8d, eax
    movzx rcx, byte ptr [rbx+r14+1]
    call kith_b64_decode
    cmp eax, -1
    je kith_string_decode64_free_empty
    mov r9d, eax
    movzx rcx, byte ptr [rbx+r14+2]
    call kith_b64_decode
    cmp eax, -1
    je kith_string_decode64_free_empty
    mov r10d, eax
    movzx rcx, byte ptr [rbx+r14+3]
    call kith_b64_decode
    cmp eax, -1
    je kith_string_decode64_free_empty
    mov ecx, r8d
    shl ecx, 2
    mov edx, r9d
    shr edx, 4
    or ecx, edx
    mov byte ptr [r12+r15], cl
    inc r15
    mov ecx, r9d
    and ecx, 15
    shl ecx, 4
    mov edx, r10d
    shr edx, 2
    or ecx, edx
    mov edx, r15d
    cmp rdx, r13
    jae kith_string_decode64_skip1
    mov byte ptr [r12+r15], cl
    inc r15
kith_string_decode64_skip1:
    mov ecx, r10d
    and ecx, 3
    shl ecx, 6
    or ecx, eax
    mov edx, r15d
    cmp rdx, r13
    jae kith_string_decode64_next
    mov byte ptr [r12+r15], cl
    inc r15
kith_string_decode64_next:
    add r14, 4
    jmp kith_string_decode64_loop
kith_string_decode64_done:
    mov byte ptr [r12+r13], 0
    mov rax, r12
    add rsp, 20h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_decode64_free_empty:
    mov rcx, r12
    call kith_free
kith_string_decode64_empty:
    lea rax, kith_empty_string
    add rsp, 20h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_decode64_fail:
    xor eax, eax
    add rsp, 20h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_decode64 ENDP
kith_string_hash PROC
    sub rsp, 38h
    mov qword ptr [rsp+20h], rcx
    call lstrlenA
    mov qword ptr [rsp+28h], rax
    mov rax, 100000001B3h
    mov qword ptr [rsp+30h], rax
    mov rcx, qword ptr [rsp+20h]
    mov rax, 0CBF29CE484222325h
    xor r8d, r8d
kith_string_hash_loop:
    cmp r8, qword ptr [rsp+28h]
    jae kith_string_hash_done
    xor al, byte ptr [rcx+r8]
    mul qword ptr [rsp+30h]
    inc r8
    jmp kith_string_hash_loop
kith_string_hash_done:
    add rsp, 38h
    ret
kith_string_hash ENDP
kith_sys_cpu PROC
    sub rsp, 58h
    lea rcx, [rsp+20h]
    call GetSystemInfo
    mov eax, dword ptr [rsp+40h]
    add rsp, 58h
    ret
kith_sys_cpu ENDP
kith_sys_uptime PROC
    sub rsp, 28h
    call GetTickCount64
    add rsp, 28h
    ret
kith_sys_uptime ENDP
kith_sys_hostname PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 70h
    mov dword ptr [rsp+60h], 64
    lea rcx, [rsp+20h]
    lea rdx, [rsp+60h]
    call GetComputerNameA
    test eax, eax
    jz kith_sys_hostname_empty
    lea rcx, [rsp+20h]
    call lstrlenA
    mov rsi, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_sys_hostname_empty
    mov rdi, rax
    mov rcx, rax
    lea rdx, [rsp+20h]
    mov r8, rsi
    call kith_memcpy
    mov rax, rdi
    mov byte ptr [rax+rsi], 0
    add rsp, 70h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_sys_hostname_empty:
    lea rax, kith_empty_string
    add rsp, 70h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_sys_hostname ENDP
kith_memory_info PROC
    sub rsp, 68h
    mov qword ptr [rsp+60h], rcx
    mov rcx, qword ptr [rsp+60h]
    lea rdx, [rsp+20h]
    mov r8d, 30h
    call VirtualQuery
    test eax, eax
    jz kith_memory_info_zero
    mov eax, dword ptr [rsp+44h]
    add rsp, 68h
    ret
kith_memory_info_zero:
    xor eax, eax
    add rsp, 68h
    ret
kith_memory_info ENDP
kith_env_get PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rbx, rcx
    xor edx, edx
    xor r8d, r8d
    call GetEnvironmentVariableA
    test eax, eax
    jz kith_env_get_fail
    mov edi, eax
    mov rcx, rdi
    call kith_alloc
    test rax, rax
    jz kith_env_get_fail
    mov rsi, rax
    mov rcx, rbx
    mov rdx, rsi
    mov r8d, edi
    call GetEnvironmentVariableA
    test eax, eax
    jz kith_env_get_free
    mov rax, rsi
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_env_get_free:
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, rsi
    call HeapFree
kith_env_get_fail:
    lea rax, kith_empty_string
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_env_get ENDP

kith_env_set PROC
    sub rsp, 28h
    call SetEnvironmentVariableA
    test eax, eax
    jz kith_env_set_no
    mov eax, 1
    add rsp, 28h
    ret
kith_env_set_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_env_set ENDP

kith_input_line PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 48h
    call kith_out_flush
    mov ecx, -10
    call GetStdHandle
    cmp rax, -1
    je kith_input_line_fail
    test rax, rax
    jz kith_input_line_fail
    mov r12, rax
    mov ebx, 256
    mov ecx, 256
    call kith_alloc
    test rax, rax
    jz kith_input_line_fail
    mov rsi, rax
    xor edi, edi
kith_input_line_loop:
    lea r9, [rsp+40h]
    mov dword ptr [rsp+40h], 0
    lea rdx, [rsp+44h]
    mov rcx, r12
    mov r8d, 1
    mov qword ptr [rsp+20h], 0
    call ReadFile
    test eax, eax
    jz kith_input_line_done
    cmp dword ptr [rsp+40h], 0
    je kith_input_line_done
    movzx eax, byte ptr [rsp+44h]
    cmp al, 10
    je kith_input_line_done
    cmp al, 13
    je kith_input_line_loop
    mov byte ptr [rsp+45h], al
    cmp edi, ebx
    jl kith_input_line_store
    add ebx, ebx
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, rsi
    mov r9d, ebx
    call HeapReAlloc
    test rax, rax
    jz kith_input_line_done
    mov rsi, rax
kith_input_line_store:
    mov al, byte ptr [rsp+45h]
    mov byte ptr [rsi+rdi], al
    inc edi
    jmp kith_input_line_loop
kith_input_line_done:
    test edi, edi
    jnz kith_input_line_finish
    call GetProcessHeap
    mov rcx, rax
    xor edx, edx
    mov r8, rsi
    call HeapFree
    jmp kith_input_line_fail
kith_input_line_finish:
    mov byte ptr [rsi+rdi], 0
    mov rax, rsi
    add rsp, 48h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_input_line_fail:
    lea rax, kith_empty_string
    add rsp, 48h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_input_line ENDP
)ASM";
    return out;
}

std::string MasmEmitter::stringRuntime() const {
    return R"ASM(
kith_string_compare PROC
    movzx eax, byte ptr [rcx]
    movzx r8d, byte ptr [rdx]
    cmp eax, r8d
    jne kith_string_compare_differ
    test eax, eax
    jz kith_string_compare_zero
    inc rcx
    inc rdx
    jmp kith_string_compare
kith_string_compare_differ:
    mov eax, 1
    jae kith_string_compare_done
    mov rax, -1
    ret
kith_string_compare_zero:
    xor eax, eax
kith_string_compare_done:
    ret
kith_string_compare ENDP

kith_is_static PROC
    lea rax, __ImageBase
    cmp rcx, rax
    jb kith_is_static_no
    mov edx, dword ptr [rax+3Ch]
    mov edx, dword ptr [rax+rdx+50h]
    add rax, rdx
    cmp rcx, rax
    jae kith_is_static_no
    mov eax, 1
    ret
kith_is_static_no:
    xor eax, eax
    ret
kith_is_static ENDP

kith_text_free PROC
    push rbx
    sub rsp, 20h
    mov rbx, rcx
    test rcx, rcx
    jz kith_text_free_done
    call kith_is_static
    test eax, eax
    jnz kith_text_free_done
    mov rcx, rbx
    call kith_free
kith_text_free_done:
    add rsp, 20h
    pop rbx
    ret
kith_text_free ENDP

kith_text_copy PROC
    push rbx
    sub rsp, 20h
    mov rbx, rcx
    call kith_is_static
    test eax, eax
    mov rax, rbx
    jnz kith_text_copy_done
    mov rcx, rbx
    lea rdx, kith_empty_string
    call kith_string_concat
kith_text_copy_done:
    add rsp, 20h
    pop rbx
    ret
kith_text_copy ENDP

kith_text_append PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rbx, rcx
    mov rsi, rdx
    mov edi, r8d
    call kith_string_concat
    mov r12, rax
    test edi, 1
    jz kith_text_append_piece
    mov rcx, rbx
    call kith_text_free
kith_text_append_piece:
    test edi, 2
    jz kith_text_append_done
    mov rcx, rsi
    call kith_text_free
kith_text_append_done:
    mov rax, r12
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_text_append ENDP

kith_string_concat PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rsi, rcx
    mov rdi, rdx
    call lstrlenA
    mov ebx, eax
    mov rcx, rdi
    call lstrlenA
    lea ecx, [rbx+rax+1]
    call kith_alloc
    test rax, rax
    jz kith_string_concat_fail
    mov r8, rax
    mov rcx, rax
    mov rdx, rsi
kith_string_concat_copy_left:
    mov al, byte ptr [rdx]
    mov byte ptr [rcx], al
    test al, al
    jz kith_string_concat_left_done
    inc rdx
    inc rcx
    jmp kith_string_concat_copy_left
kith_string_concat_left_done:
    mov rdx, rdi
kith_string_concat_copy_right:
    mov al, byte ptr [rdx]
    mov byte ptr [rcx], al
    test al, al
    jz kith_string_concat_ok
    inc rdx
    inc rcx
    jmp kith_string_concat_copy_right
kith_string_concat_ok:
    mov rax, r8
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_concat_fail:
    lea rax, kith_empty_string
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_concat ENDP

kith_string_slice PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    mov rdi, rdx
    mov r12, r8
    call lstrlenA
    mov ebx, eax
    test rdi, rdi
    js kith_string_slice_empty
    test r12, r12
    jle kith_string_slice_empty
    cmp rdi, rbx
    jge kith_string_slice_empty
    mov rax, rbx
    sub rax, rdi
    cmp r12, rax
    jbe kith_string_slice_len_ok
    mov r12, rax
kith_string_slice_len_ok:
    lea rcx, [r12+1]
    call kith_alloc
    test rax, rax
    jz kith_string_slice_empty
    mov r8, rax
    lea rdx, [rsi+rdi]
    mov rcx, rax
    mov r9, r12
kith_string_slice_copy:
    test r9, r9
    jz kith_string_slice_done
    mov al, byte ptr [rdx]
    mov byte ptr [rcx], al
    inc rdx
    inc rcx
    dec r9
    jmp kith_string_slice_copy
kith_string_slice_done:
    mov byte ptr [rcx], 0
    mov rax, r8
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_slice_empty:
    lea rax, kith_empty_string
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_slice ENDP

kith_string_split PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 40h
    mov rsi, rcx
    mov rdi, rdx
    mov rcx, rdi
    call lstrlenA
    mov r12d, eax
    mov rcx, rsi
    call lstrlenA
    mov ebx, eax
    test r12d, r12d
    jz kith_split_bytes
    xor r13d, r13d
    xor r10, r10
kith_split_count:
    mov rax, r10
    add rax, r12
    cmp rax, rbx
    ja kith_split_sized
    xor r11, r11
kith_split_check:
    cmp r11, r12
    jae kith_split_hit
    lea rax, [r10+r11]
    mov al, byte ptr [rsi+rax]
    mov dl, byte ptr [rdi+r11]
    cmp al, dl
    jne kith_split_miss
    inc r11
    jmp kith_split_check
kith_split_hit:
    inc r13
    add r10, r12
    jmp kith_split_count
kith_split_miss:
    inc r10
    jmp kith_split_count
kith_split_sized:
    inc r13
    mov rcx, r13
    call kith_array_make
    test rax, rax
    jz kith_split_fail
    mov r14, rax
    mov qword ptr [r14], r13
    xor r15, r15
    mov qword ptr [rsp+30h], r15
    mov qword ptr [rsp+38h], r15
kith_split_fill:
    mov r11, qword ptr [rsp+38h]
    cmp r11, r13
    jae kith_split_done
    mov r10, qword ptr [rsp+30h]
    mov rax, r10
    add rax, r12
    cmp rax, rbx
    ja kith_split_rest
    xor rax, rax
kith_split_refind:
    cmp rax, r12
    jae kith_split_piece
    lea rdx, [r10+rax]
    mov cl, byte ptr [rsi+rdx]
    mov dl, byte ptr [rdi+rax]
    cmp cl, dl
    jne kith_split_bump
    inc rax
    jmp kith_split_refind
kith_split_bump:
    inc r10
    mov qword ptr [rsp+30h], r10
    jmp kith_split_fill
kith_split_rest:
    mov r10, rbx
kith_split_piece:
    mov qword ptr [rsp+28h], r10
    mov r8, r10
    sub r8, r15
    lea rcx, [r8+1]
    call kith_alloc
    test rax, rax
    jz kith_split_fail
    mov qword ptr [rsp+20h], rax
    mov rcx, rax
    lea rdx, [rsi+r15]
    mov r8, qword ptr [rsp+28h]
    sub r8, r15
    call kith_memcpy
    mov rax, qword ptr [rsp+20h]
    mov r10, qword ptr [rsp+28h]
    mov byte ptr [rax+r8], 0
    mov r11, qword ptr [rsp+38h]
    mov qword ptr [r14+r11*8+24], rax
    inc r11
    mov qword ptr [rsp+38h], r11
    add r10, r12
    mov qword ptr [rsp+30h], r10
    mov r15, r10
    cmp r11, r13
    jb kith_split_fill
    jmp kith_split_done
kith_split_bytes:
    mov r13, rbx
    mov rcx, rbx
    call kith_array_make
    test rax, rax
    jz kith_split_fail
    mov r14, rax
    mov qword ptr [r14], r13
    xor r11, r11
    mov qword ptr [rsp+38h], r11
kith_split_byte_loop:
    mov r11, qword ptr [rsp+38h]
    cmp r11, r13
    jae kith_split_done
    mov rcx, 2
    call kith_alloc
    test rax, rax
    jz kith_split_fail
    mov r11, qword ptr [rsp+38h]
    mov dl, byte ptr [rsi+r11]
    mov byte ptr [rax], dl
    mov byte ptr [rax+1], 0
    mov qword ptr [r14+r11*8+24], rax
    inc r11
    mov qword ptr [rsp+38h], r11
    jmp kith_split_byte_loop
kith_split_done:
    mov rax, r14
    add rsp, 40h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_split_fail:
    xor eax, eax
    add rsp, 40h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_split ENDP

kith_string_join PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 30h
    mov rsi, rcx
    mov rdi, rdx
    mov rbx, qword ptr [rsi]
    test rbx, rbx
    jz kith_join_empty
    mov rsi, qword ptr [rsi+8]
    mov rcx, rdi
    call lstrlenA
    mov r12d, eax
    xor r13, r13
    xor r14, r14
kith_join_size:
    cmp r14, rbx
    jae kith_join_alloc
    mov rax, qword ptr [rsi+r14*8]
    mov rcx, rax
    call lstrlenA
    add r13, rax
    inc r14
    jmp kith_join_size
kith_join_alloc:
    mov rax, rbx
    dec rax
    imul rax, r12
    add r13, rax
    lea rcx, [r13+1]
    call kith_alloc
    test rax, rax
    jz kith_join_empty
    mov r14, rax
    mov qword ptr [rsp+20h], rax
    xor r15, r15
kith_join_loop:
    cmp r15, rbx
    jae kith_join_nul
    mov rax, qword ptr [rsi+r15*8]
    mov rcx, rax
    call lstrlenA
    mov rdx, qword ptr [rsi+r15*8]
    mov rcx, qword ptr [rsp+20h]
    mov r8d, eax
    call kith_memcpy
    add qword ptr [rsp+20h], r8
    inc r15
    cmp r15, rbx
    jae kith_join_nul
    mov rdx, rdi
    mov rcx, qword ptr [rsp+20h]
    mov r8, r12
    call kith_memcpy
    add qword ptr [rsp+20h], r12
    jmp kith_join_loop
kith_join_nul:
    mov rax, qword ptr [rsp+20h]
    mov byte ptr [rax], 0
    mov rax, r14
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_join_empty:
    lea rax, kith_empty_string
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_join ENDP

)ASM" R"ASM(
kith_string_trim PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    call lstrlenA
    mov ebx, eax
    xor rdi, rdi
kith_trim_lead:
    cmp rdi, rbx
    jae kith_trim_trail
    mov al, byte ptr [rsi+rdi]
    cmp al, 32
    ja kith_trim_trail
    inc rdi
    jmp kith_trim_lead
kith_trim_trail:
    mov r12, rbx
kith_trim_back:
    cmp r12, rdi
    jbe kith_trim_sized
    mov al, byte ptr [rsi+r12-1]
    cmp al, 32
    ja kith_trim_sized
    dec r12
    jmp kith_trim_back
kith_trim_sized:
    mov r8, r12
    sub r8, rdi
    lea rcx, [r8+1]
    call kith_alloc
    test rax, rax
    jz kith_trim_empty
    mov qword ptr [rsp+20h], rax
    mov rcx, rax
    lea rdx, [rsi+rdi]
    mov r8, r12
    sub r8, rdi
    call kith_memcpy
    mov rax, qword ptr [rsp+20h]
    mov byte ptr [rax+r8], 0
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_trim_empty:
    lea rax, kith_empty_string
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_trim ENDP

kith_string_upper PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rsi, rcx
    call lstrlenA
    mov ebx, eax
    lea rcx, [rbx+1]
    call kith_alloc
    test rax, rax
    jz kith_upper_fail
    mov rdi, rax
    xor r10, r10
kith_upper_loop:
    cmp r10, rbx
    jae kith_upper_done
    mov al, byte ptr [rsi+r10]
    cmp al, 97
    jb kith_upper_store
    cmp al, 122
    ja kith_upper_store
    sub al, 32
kith_upper_store:
    mov byte ptr [rdi+r10], al
    inc r10
    jmp kith_upper_loop
kith_upper_done:
    mov byte ptr [rdi+rbx], 0
    mov rax, rdi
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_upper_fail:
    xor eax, eax
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_upper ENDP

kith_string_lower PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 20h
    mov rsi, rcx
    call lstrlenA
    mov ebx, eax
    lea rcx, [rbx+1]
    call kith_alloc
    test rax, rax
    jz kith_lower_fail
    mov rdi, rax
    xor r10, r10
kith_lower_loop:
    cmp r10, rbx
    jae kith_lower_done
    mov al, byte ptr [rsi+r10]
    cmp al, 65
    jb kith_lower_store
    cmp al, 90
    ja kith_lower_store
    add al, 32
kith_lower_store:
    mov byte ptr [rdi+r10], al
    inc r10
    jmp kith_lower_loop
kith_lower_done:
    mov byte ptr [rdi+rbx], 0
    mov rax, rdi
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_lower_fail:
    xor eax, eax
    add rsp, 20h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_lower ENDP

kith_string_repeat PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    sub rsp, 30h
    mov rsi, rcx
    mov rdi, rdx
    mov rcx, rsi
    call lstrlenA
    mov ebx, eax
    test rdi, rdi
    jle kith_repeat_empty
    test ebx, ebx
    jz kith_repeat_empty
    mov rax, rbx
    imul rax, rdi
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_repeat_empty
    mov r13, rax
    xor r12d, r12d
kith_repeat_loop:
    cmp r12, rdi
    jae kith_repeat_done
    mov rax, r12
    imul rax, rbx
    lea rcx, [r13+rax]
    mov rdx, rsi
    mov r8d, ebx
    call kith_memcpy
    inc r12
    jmp kith_repeat_loop
kith_repeat_done:
    mov rax, r12
    imul rax, rbx
    mov byte ptr [r13+rax], 0
    mov rax, r13
    add rsp, 30h
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_repeat_empty:
    lea rax, kith_empty_string
    add rsp, 30h
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_repeat ENDP

kith_string_replace PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 30h
    mov rsi, rcx
    mov rdi, rdx
    mov rbx, r8
    mov rcx, rdi
    call lstrlenA
    mov r12d, eax
    mov rcx, rbx
    call lstrlenA
    mov r13d, eax
    mov rcx, rsi
    call lstrlenA
    mov r14d, eax
    test r12d, r12d
    jz kith_replace_copy
    xor r15, r15
    xor r10, r10
kith_replace_count:
    mov rax, r10
    add rax, r12
    cmp rax, r14
    ja kith_replace_sized
    xor r11, r11
kith_replace_check:
    cmp r11, r12
    jae kith_replace_hit
    lea rax, [r10+r11]
    mov al, byte ptr [rsi+rax]
    mov dl, byte ptr [rdi+r11]
    cmp al, dl
    jne kith_replace_miss
    inc r11
    jmp kith_replace_check
kith_replace_hit:
    inc r15
    add r10, r12
    jmp kith_replace_count
kith_replace_miss:
    inc r10
    jmp kith_replace_count
kith_replace_sized:
    mov rax, r13
    sub rax, r12
    imul rax, r15
    add rax, r14
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_replace_fail
    mov r15, rax
    mov qword ptr [rsp+28h], rax
    xor r10d, r10d
    mov qword ptr [rsp+20h], r10
kith_replace_fill:
    mov r10, qword ptr [rsp+20h]
    mov rax, r10
    add rax, r12
    cmp rax, r14
    ja kith_replace_rest
    xor rax, rax
kith_replace_refind:
    cmp rax, r12
    jae kith_replace_emit
    lea rdx, [r10+rax]
    mov cl, byte ptr [rsi+rdx]
    mov dl, byte ptr [rdi+rax]
    cmp cl, dl
    jne kith_replace_bump
    inc rax
    jmp kith_replace_refind
kith_replace_bump:
    mov rax, qword ptr [rsp+28h]
    mov cl, byte ptr [rsi+r10]
    mov byte ptr [rax], cl
    inc rax
    mov qword ptr [rsp+28h], rax
    inc r10
    mov qword ptr [rsp+20h], r10
    jmp kith_replace_fill
kith_replace_rest:
    mov rax, r14
    sub rax, r10
    jz kith_replace_nul
    mov r8, rax
    mov rax, qword ptr [rsp+28h]
    lea rdx, [rsi+r10]
    mov rcx, rax
    call kith_memcpy
    mov rax, qword ptr [rsp+28h]
    add rax, r8
    mov qword ptr [rsp+28h], rax
kith_replace_nul:
    mov rax, qword ptr [rsp+28h]
    mov byte ptr [rax], 0
    mov rax, r15
    jmp kith_replace_done
kith_replace_emit:
    mov rax, qword ptr [rsp+28h]
    mov rdx, rbx
    mov r8, r13
    mov rcx, rax
    call kith_memcpy
    mov rax, qword ptr [rsp+28h]
    add rax, r13
    mov qword ptr [rsp+28h], rax
    mov r10, qword ptr [rsp+20h]
    add r10, r12
    mov qword ptr [rsp+20h], r10
    cmp r10, r14
    jb kith_replace_fill
    mov rax, qword ptr [rsp+28h]
    mov byte ptr [rax], 0
    mov rax, r15
    jmp kith_replace_done
kith_replace_copy:
    lea rcx, [r14+1]
    call kith_alloc
    test rax, rax
    jz kith_replace_fail
    mov qword ptr [rsp+20h], rax
    mov rcx, rax
    mov rdx, rsi
    mov r8, r14
    call kith_memcpy
    mov rax, qword ptr [rsp+20h]
    mov byte ptr [rax+r14], 0
    jmp kith_replace_done
kith_replace_done:
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_replace_fail:
    xor eax, eax
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_replace ENDP

kith_string_from_int PROC
    push rbx
    push rsi
    sub rsp, 48h
    mov rax, rcx
    lea rsi, [rsp+40h]
    xor r10d, r10d
    test rax, rax
    jge kith_from_int_magnitude
    mov r10d, 1
    neg rax
kith_from_int_magnitude:
kith_from_int_digit:
    xor edx, edx
    mov r11d, 10
    div r11
    add dl, 48
    dec rsi
    mov byte ptr [rsi], dl
    test rax, rax
    jne kith_from_int_digit
    test r10d, r10d
    jz kith_from_int_ready
    dec rsi
    mov byte ptr [rsi], 45
kith_from_int_ready:
    lea rbx, [rsp+40h]
    sub rbx, rsi
    lea rcx, [rbx+1]
    call kith_alloc
    test rax, rax
    jz kith_from_int_fail
    mov qword ptr [rsp+40h], rax
    mov rcx, rax
    mov rdx, rsi
    mov r8, rbx
    call kith_memcpy
    mov rax, qword ptr [rsp+40h]
    mov byte ptr [rax+rbx], 0
    add rsp, 48h
    pop rsi
    pop rbx
    ret
kith_from_int_fail:
    xor eax, eax
    add rsp, 48h
    pop rsi
    pop rbx
    ret
kith_string_from_int ENDP

kith_string_from_f64 PROC
    push rbx
    push rsi
    sub rsp, 188h
    lea rcx, [rsp+20h]
    call kith_float_text
    lea rsi, [rax+1]
    mov rcx, rsi
    call kith_alloc
    test rax, rax
    jz kith_from_float_done
    mov rbx, rax
    mov rcx, rax
    lea rdx, [rsp+20h]
    mov r8, rsi
    call kith_memcpy
    mov rax, rbx
kith_from_float_done:
    add rsp, 188h
    pop rsi
    pop rbx
    ret
kith_string_from_f64 ENDP

kith_string_has PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    mov rdi, rdx
    mov rcx, rdi
    call lstrlenA
    mov r12d, eax
    mov rcx, rsi
    call lstrlenA
    mov ebx, eax
    test r12d, r12d
    jz kith_has_yes
    cmp r12, rbx
    ja kith_has_no
    xor r10, r10
kith_has_scan:
    mov rax, r10
    add rax, r12
    cmp rax, rbx
    ja kith_has_no
    xor r11, r11
kith_has_check:
    cmp r11, r12
    jae kith_has_yes
    lea rax, [r10+r11]
    mov al, byte ptr [rsi+rax]
    mov dl, byte ptr [rdi+r11]
    cmp al, dl
    jne kith_has_next
    inc r11
    jmp kith_has_check
kith_has_next:
    inc r10
    jmp kith_has_scan
kith_has_yes:
    mov eax, 1
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_has_no:
    xor eax, eax
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_has ENDP
)ASM" R"ASM(
kith_string_find PROC
    push rbx
    push rsi
    push rdi
    push r12
    sub rsp, 28h
    mov rsi, rcx
    mov rdi, rdx
    mov rcx, rdi
    call lstrlenA
    mov r12d, eax
    mov rcx, rsi
    call lstrlenA
    mov ebx, eax
    test r12d, r12d
    jz kith_find_zero
    cmp r12, rbx
    ja kith_find_missed
    xor r10, r10
kith_find_scan:
    mov rax, r10
    add rax, r12
    cmp rax, rbx
    ja kith_find_missed
    xor r11, r11
kith_find_check:
    cmp r11, r12
    jae kith_find_hit
    lea rax, [r10+r11]
    mov al, byte ptr [rsi+rax]
    mov dl, byte ptr [rdi+r11]
    cmp al, dl
    jne kith_find_next
    inc r11
    jmp kith_find_check
kith_find_hit:
    mov rax, r10
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_find_next:
    inc r10
    jmp kith_find_scan
kith_find_zero:
    xor eax, eax
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_find_missed:
    mov rax, -1
    add rsp, 28h
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_string_find ENDP

kith_time_now PROC
    sub rsp, 28h
    lea rcx, [rsp+20h]
    call GetSystemTimeAsFileTime
    mov rax, qword ptr [rsp+20h]
    mov rdx, 116444736000000000
    sub rax, rdx
    mov rcx, 10000
    xor edx, edx
    div rcx
    add rsp, 28h
    ret
kith_time_now ENDP
)ASM";
}

std::string MasmEmitter::mathRuntime() const {
    return R"ASM(
kith_math_abs_i64 PROC
    mov rax, rcx
    cqo
    xor rax, rdx
    sub rax, rdx
    ret
kith_math_abs_i64 ENDP

kith_rand_int PROC
    push rbx
    push rdi
    sub rsp, 28h
    mov rax, rdx
    sub rax, rcx
    js kith_rand_int_low
    inc rax
    jz kith_rand_int_low
    mov rbx, rcx
    mov rdi, rax
    call kith_rand_next
    mov rcx, 02545F4914F6CDD1Dh
    mul rcx
    xor edx, edx
    div rdi
    mov rax, rdx
    add rax, rbx
    add rsp, 28h
    pop rdi
    pop rbx
    ret
kith_rand_int_low:
    mov rax, rcx
    add rsp, 28h
    pop rdi
    pop rbx
    ret
kith_rand_int ENDP

kith_rand_float PROC
    sub rsp, 28h
    call kith_rand_next
    shr rax, 11
    cvtsi2sd xmm0, rax
    mulsd xmm0, qword ptr [kith_rand_unit]
    add rsp, 28h
    ret
kith_rand_float ENDP

kith_math_abs_f64 PROC
    andpd xmm0, xmmword ptr [kith_math_abs_mask]
    ret
kith_math_abs_f64 ENDP

kith_math_sign_i64 PROC
    test rcx, rcx
    jz kith_math_sign_i64_zero
    mov rax, 1
    jg kith_math_sign_i64_done
    mov rax, -1
    ret
kith_math_sign_i64_zero:
    xor eax, eax
kith_math_sign_i64_done:
    ret
kith_math_sign_i64 ENDP

kith_math_sign_f64 PROC
    xorpd xmm1, xmm1
    ucomisd xmm0, xmm1
    jp kith_math_sign_f64_zero
    je kith_math_sign_f64_zero
    mov eax, 1
    ja kith_math_sign_f64_done
    mov rax, -1
    ret
kith_math_sign_f64_zero:
    xor eax, eax
kith_math_sign_f64_done:
    ret
kith_math_sign_f64 ENDP

kith_math_min_i64 PROC
    mov rax, rcx
    cmp rax, rdx
    jle kith_math_min_i64_done
    mov rax, rdx
kith_math_min_i64_done:
    ret
kith_math_min_i64 ENDP

kith_math_max_i64 PROC
    mov rax, rcx
    cmp rax, rdx
    jge kith_math_max_i64_done
    mov rax, rdx
kith_math_max_i64_done:
    ret
kith_math_max_i64 ENDP

kith_math_min_f64 PROC
    ucomisd xmm1, xmm1
    jp kith_math_min_f64_done
    minsd xmm0, xmm1
kith_math_min_f64_done:
    ret
kith_math_min_f64 ENDP

kith_math_max_f64 PROC
    ucomisd xmm1, xmm1
    jp kith_math_max_f64_done
    maxsd xmm0, xmm1
kith_math_max_f64_done:
    ret
kith_math_max_f64 ENDP

kith_math_clamp_i64 PROC
    mov rax, rcx
    cmp rax, rdx
    jge kith_math_clamp_i64_hi
    mov rax, rdx
kith_math_clamp_i64_hi:
    cmp rax, r8
    jle kith_math_clamp_i64_done
    mov rax, r8
kith_math_clamp_i64_done:
    ret
kith_math_clamp_i64 ENDP

kith_math_clamp_f64 PROC
    maxsd xmm0, xmm1
    minsd xmm0, xmm2
    ret
kith_math_clamp_f64 ENDP

kith_math_sqrt PROC
    sqrtsd xmm0, xmm0
    ret
kith_math_sqrt ENDP

kith_math_floor PROC
    roundsd xmm0, xmm0, 1
    ret
kith_math_floor ENDP

kith_math_ceil PROC
    roundsd xmm0, xmm0, 2
    ret
kith_math_ceil ENDP

kith_math_round PROC
    movq rax, xmm0
    mov rdx, 8000000000000000h
    and rax, rdx
    mov rdx, 3FDFFFFFFFFFFFFFh
    or rax, rdx
    movq xmm1, rax
    addsd xmm0, xmm1
    roundsd xmm0, xmm0, 3
    ret
kith_math_round ENDP

kith_math_trunc PROC
    roundsd xmm0, xmm0, 3
    ret
kith_math_trunc ENDP

kith_math_fract PROC
    movapd xmm1, xmm0
    roundsd xmm1, xmm1, 1
    subsd xmm0, xmm1
    ret
kith_math_fract ENDP

kith_math_to_degrees PROC
    mulsd xmm0, qword ptr [kith_math_rad2deg]
    ret
kith_math_to_degrees ENDP

kith_math_to_radians PROC
    mulsd xmm0, qword ptr [kith_math_deg2rad]
    ret
kith_math_to_radians ENDP

kith_math_copy_sign PROC
    andpd xmm0, xmmword ptr [kith_math_abs_mask]
    andpd xmm1, xmmword ptr [kith_math_sign_mask]
    orpd xmm0, xmm1
    ret
kith_math_copy_sign ENDP

kith_math_hypot PROC
    movq rax, xmm0
    btr rax, 63
    movq xmm0, rax
    movq rax, xmm1
    btr rax, 63
    movq xmm1, rax
    ucomisd xmm0, xmm1
    ja kith_hypot_ordered
    movapd xmm2, xmm0
    movapd xmm0, xmm1
    movapd xmm1, xmm2
kith_hypot_ordered:
    ucomisd xmm0, xmm0
    jp kith_hypot_plain
    mov rax, 5F138D352E5096AFh
    movq xmm2, rax
    ucomisd xmm0, xmm2
    ja kith_hypot_scaled
    mov rax, 20CA2FE76A3F9475h
    movq xmm2, rax
    ucomisd xmm0, xmm2
    jb kith_hypot_scaled
kith_hypot_plain:
    mulsd xmm0, xmm0
    mulsd xmm1, xmm1
    addsd xmm0, xmm1
    sqrtsd xmm0, xmm0
    ret
kith_hypot_scaled:
    xorpd xmm2, xmm2
    ucomisd xmm0, xmm2
    je kith_hypot_done
    mov rax, 7FF0000000000000h
    movq xmm2, rax
    ucomisd xmm0, xmm2
    je kith_hypot_done
    divsd xmm1, xmm0
    mulsd xmm1, xmm1
    mov rax, 3FF0000000000000h
    movq xmm2, rax
    addsd xmm1, xmm2
    sqrtsd xmm1, xmm1
    mulsd xmm0, xmm1
kith_hypot_done:
    ret
kith_math_hypot ENDP

kith_math_lerp PROC
    subsd xmm1, xmm0
    mulsd xmm1, xmm2
    addsd xmm0, xmm1
    ret
kith_math_lerp ENDP
)ASM" R"ASM(
kith_math_sin PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fsin
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_sin ENDP

kith_math_cos PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fcos
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_cos ENDP

kith_math_tan PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fptan
    fstp st(0)
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_tan ENDP

kith_math_atan PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fld1
    fpatan
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_atan ENDP

kith_math_atan2 PROC
    sub rsp, 38h
    movsd qword ptr [rsp+20h], xmm0
    movsd qword ptr [rsp+28h], xmm1
    fld qword ptr [rsp+20h]
    fld qword ptr [rsp+28h]
    fpatan
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 38h
    ret
kith_math_atan2 ENDP

kith_math_asin PROC
    sub rsp, 28h
    movapd xmm1, xmm0
    mulsd xmm1, xmm1
    movsd xmm2, qword ptr [kith_math_one]
    subsd xmm2, xmm1
    sqrtsd xmm2, xmm2
    divsd xmm0, xmm2
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fld1
    fpatan
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_asin ENDP

kith_math_acos PROC
    sub rsp, 38h
    movapd xmm1, xmm0
    mulsd xmm1, xmm1
    movsd xmm2, qword ptr [kith_math_one]
    subsd xmm2, xmm1
    sqrtsd xmm2, xmm2
    movsd qword ptr [rsp+20h], xmm2
    movsd qword ptr [rsp+28h], xmm0
    fld qword ptr [rsp+20h]
    fld qword ptr [rsp+28h]
    fpatan
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 38h
    ret
kith_math_acos ENDP

kith_math_log PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fldln2
    fld qword ptr [rsp+20h]
    fyl2x
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_log ENDP

kith_math_log2 PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld1
    fld qword ptr [rsp+20h]
    fyl2x
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_log2 ENDP

kith_math_log10 PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fldlg2
    fld qword ptr [rsp+20h]
    fyl2x
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_log10 ENDP

kith_math_exp PROC
    sub rsp, 28h
    movsd qword ptr [rsp+20h], xmm0
    fld qword ptr [rsp+20h]
    fldl2e
    fmulp st(1), st(0)
    fld st(0)
    frndint
    fsub st(1), st(0)
    fxch st(1)
    f2xm1
    fld1
    faddp st(1), st(0)
    fscale
    fstp st(1)
    fstp qword ptr [rsp+20h]
    movsd xmm0, qword ptr [rsp+20h]
    add rsp, 28h
    ret
kith_math_exp ENDP

kith_math_pow PROC
    sub rsp, 38h
    xorpd xmm2, xmm2
    ucomisd xmm1, xmm2
    jp kith_pow_base
    je kith_pow_one
kith_pow_base:
    ucomisd xmm0, xmm2
    jp kith_pow_general
    jne kith_pow_general
    ucomisd xmm1, xmm2
    ja kith_pow_zero
    mov rax, 7FF0000000000000h
    movq xmm0, rax
    jmp kith_pow_done
kith_pow_zero:
    xorpd xmm0, xmm0
    jmp kith_pow_done
kith_pow_one:
    mov rax, 3FF0000000000000h
    movq xmm0, rax
    jmp kith_pow_done
kith_pow_general:
    movsd qword ptr [rsp+20h], xmm0
    movsd qword ptr [rsp+28h], xmm1
    fld qword ptr [rsp+28h]
    fld qword ptr [rsp+20h]
    fabs
    fyl2x
    fld st(0)
    frndint
    fsub st(1), st(0)
    fxch st(1)
    f2xm1
    fld1
    faddp st(1), st(0)
    fscale
    fstp st(1)
    fstp qword ptr [rsp+30h]
    movsd xmm0, qword ptr [rsp+30h]
    movsd xmm3, qword ptr [rsp+20h]
    ucomisd xmm3, xmm2
    jae kith_pow_done
    movsd xmm3, xmm1
    roundsd xmm3, xmm3, 3
    ucomisd xmm3, xmm1
    jp kith_pow_nan
    jne kith_pow_nan
    mov rax, 3FE0000000000000h
    movq xmm4, rax
    mulsd xmm4, xmm1
    movsd xmm3, xmm4
    roundsd xmm3, xmm3, 3
    ucomisd xmm3, xmm4
    je kith_pow_done
    mov rax, 8000000000000000h
    movq xmm4, rax
    xorpd xmm0, xmm4
    jmp kith_pow_done
kith_pow_nan:
    mov rax, 7FF8000000000000h
    movq xmm0, rax
kith_pow_done:
    add rsp, 38h
    ret
kith_math_pow ENDP
)ASM";
}

std::string MasmEmitter::processRuntime() const {
    std::string out = R"ASM(
kith_process_handle PROC
    test rcx, rcx
    jz kith_process_handle_invalid
    cmp rcx, 64
    ja kith_process_handle_invalid
    lea rax, kith_process_table
    mov rax, qword ptr [rax + rcx*8 - 8]
    ret
kith_process_handle_invalid:
    xor eax, eax
    ret
kith_process_handle ENDP

kith_process_store PROC
    sub rsp, 38h
    test rcx, rcx
    jz kith_process_store_fail
    mov qword ptr [rsp+28h], rcx
    lea rdx, [rsp+30h]
    mov dword ptr [rsp+30h], 0
    call IsWow64Process
    mov r8d, dword ptr [rsp+30h]
    mov rcx, qword ptr [rsp+28h]
    lea r9, kith_process_table
    mov r10d, 1
kith_process_store_loop:
    mov rax, qword ptr [r9 + r10*8 - 8]
    test rax, rax
    jz kith_process_store_slot
    inc r10d
    cmp r10d, 64
    jle kith_process_store_loop
kith_process_store_fail:
    xor eax, eax
    add rsp, 38h
    ret
kith_process_store_slot:
    mov qword ptr [r9 + r10*8 - 8], rcx
    lea r9, kith_process_wide
    movzx r8d, r8b
    mov qword ptr [r9 + r10*8 - 8], r8
    mov rax, r10
    add rsp, 38h
    ret
kith_process_store ENDP

kith_process_target_is_32 PROC
    test rcx, rcx
    jz kith_process_target_is_32_no
    cmp rcx, 64
    ja kith_process_target_is_32_no
    lea rax, kith_process_wide
    mov rax, qword ptr [rax + rcx*8 - 8]
    ret
kith_process_target_is_32_no:
    xor eax, eax
    ret
kith_process_target_is_32 ENDP

kith_process_open_by_id PROC
    sub rsp, 28h
    mov r8, rcx
    mov ecx, 439h
    xor edx, edx
    call OpenProcess
    mov rcx, rax
    call kith_process_store
    add rsp, 28h
    ret
kith_process_open_by_id ENDP

kith_process_open_by_name PROC
    sub rsp, 1A8h
    mov qword ptr [rsp+30h], rcx
    mov ecx, 2
    xor edx, edx
    call CreateToolhelp32Snapshot
    cmp rax, -1
    je kith_process_open_name_fail
    mov qword ptr [rsp+28h], rax
    mov dword ptr [rsp+40h], 130h
    mov rcx, rax
    lea rdx, [rsp+40h]
    call Process32First
    test eax, eax
    jz kith_process_open_name_close
kith_process_open_name_loop:
    lea rcx, [rsp+6ch]
    mov rdx, qword ptr [rsp+30h]
    call lstrcmpiA
    test eax, eax
    jz kith_process_open_name_found
    mov rcx, qword ptr [rsp+28h]
    lea rdx, [rsp+40h]
    call Process32Next
    test eax, eax
    jnz kith_process_open_name_loop
kith_process_open_name_close:
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
kith_process_open_name_fail:
    xor eax, eax
    add rsp, 1A8h
    ret
kith_process_open_name_found:
    mov eax, dword ptr [rsp+48h]
    mov qword ptr [rsp+38h], rax
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
    mov r8, qword ptr [rsp+38h]
    mov ecx, 439h
    xor edx, edx
    call OpenProcess
    mov rcx, rax
    call kith_process_store
    add rsp, 1A8h
    ret
kith_process_open_by_name ENDP

kith_process_close PROC
    sub rsp, 28h
    call kith_process_handle
    test rax, rax
    jz kith_process_close_fail
    mov qword ptr [rsp+20h], rax
    lea r10, kith_process_table
    mov qword ptr [r10 + rcx*8 - 8], 0
    lea r10, kith_process_wide
    mov qword ptr [r10 + rcx*8 - 8], 0
    mov rcx, qword ptr [rsp+20h]
    call CloseHandle
    mov eax, 1
    add rsp, 28h
    ret
kith_process_close_fail:
    xor eax, eax
    add rsp, 28h
    ret
kith_process_close ENDP

kith_process_read_auto PROC
    sub rsp, 38h
    mov qword ptr [rsp+20h], rdx
    mov qword ptr [rsp+28h], rcx
    call kith_process_target_is_32
    mov rcx, qword ptr [rsp+28h]
    mov rdx, qword ptr [rsp+20h]
    test rax, rax
    jz kith_process_read_auto_wide
    call kith_process_read32
    add rsp, 38h
    ret
kith_process_read_auto_wide:
    call kith_process_read64
    add rsp, 38h
    ret
kith_process_read_auto ENDP

kith_process_write_auto PROC
    sub rsp, 38h
    mov qword ptr [rsp+20h], rdx
    mov qword ptr [rsp+28h], rcx
    mov qword ptr [rsp+30h], r8
    call kith_process_target_is_32
    mov rcx, qword ptr [rsp+28h]
    mov rdx, qword ptr [rsp+20h]
    mov r8, qword ptr [rsp+30h]
    test rax, rax
    jz kith_process_write_auto_wide
    call kith_process_write32
    test eax, eax
    jz kith_process_write_auto_fail
    mov eax, dword ptr [rsp+30h]
    add rsp, 38h
    ret
kith_process_write_auto_wide:
    call kith_process_write64
    test eax, eax
    jz kith_process_write_auto_fail
    mov rax, qword ptr [rsp+30h]
    add rsp, 38h
    ret
kith_process_write_auto_fail:
    xor eax, eax
    add rsp, 38h
    ret
kith_process_write_auto ENDP
)ASM" R"ASM(

kith_process_find_module PROC
    sub rsp, 1428h
    mov qword ptr [rsp+20h], rdx
    call kith_process_handle
    mov qword ptr [rsp+28h], rax
    test rax, rax
    jz kith_process_find_module_fail
    mov rcx, rax
    lea rdx, [rsp+208h]
    mov r8d, 1000h
    lea r9, [rsp+30h]
    call K32EnumProcessModules
    test eax, eax
    jz kith_process_find_module_fail
    mov eax, dword ptr [rsp+30h]
    shr eax, 3
    mov dword ptr [rsp+38h], eax
    mov dword ptr [rsp+40h], 0
kith_process_find_module_loop:
    mov eax, dword ptr [rsp+40h]
    cmp eax, dword ptr [rsp+38h]
    jae kith_process_find_module_fail
    lea r10, [rsp+208h]
    mov rdx, qword ptr [r10 + rax*8]
    mov qword ptr [rsp+48h], rdx
    mov rcx, qword ptr [rsp+28h]
    lea r8, [rsp+100h]
    mov r9d, 104h
    call K32GetModuleBaseNameA
    test eax, eax
    jz kith_process_find_module_next
    lea rcx, [rsp+100h]
    mov rdx, qword ptr [rsp+20h]
    call lstrcmpiA
    test eax, eax
    jz kith_process_find_module_found
kith_process_find_module_next:
    inc dword ptr [rsp+40h]
    jmp kith_process_find_module_loop
kith_process_find_module_found:
    mov rcx, qword ptr [rsp+28h]
    mov rdx, qword ptr [rsp+48h]
    lea r8, [rsp+50h]
    mov r9d, 18h
    call K32GetModuleInformation
    test eax, eax
    jz kith_process_find_module_fail
    mov rax, qword ptr [rsp+50h]
    mov qword ptr [kith_process_moduleinfo], rax
    mov eax, dword ptr [rsp+58h]
    mov qword ptr [kith_process_moduleinfo+8], rax
    mov rax, qword ptr [rsp+60h]
    mov qword ptr [kith_process_moduleinfo+16], rax
    mov eax, 1
    add rsp, 1428h
    ret
kith_process_find_module_fail:
    xor eax, eax
    add rsp, 1428h
    ret
kith_process_find_module ENDP

kith_process_module PROC
    sub rsp, 28h
    call kith_process_find_module
    test eax, eax
    jz kith_process_module_fail
    mov rax, qword ptr [kith_process_moduleinfo]
    add rsp, 28h
    ret
kith_process_module_fail:
    xor eax, eax
    add rsp, 28h
    ret
kith_process_module ENDP

kith_process_module_size PROC
    sub rsp, 28h
    call kith_process_find_module
    test eax, eax
    jz kith_process_module_size_fail
    mov rax, qword ptr [kith_process_moduleinfo+8]
    add rsp, 28h
    ret
kith_process_module_size_fail:
    xor eax, eax
    add rsp, 28h
    ret
kith_process_module_size ENDP

kith_process_main_module PROC
    sub rsp, 48h
    call kith_process_handle
    test rax, rax
    jz kith_process_main_module_fail
    mov rcx, rax
    lea rdx, [rsp+30h]
    mov r8d, 8
    lea r9, [rsp+38h]
    call K32EnumProcessModules
    test eax, eax
    jz kith_process_main_module_fail
    mov rax, qword ptr [rsp+30h]
    add rsp, 48h
    ret
kith_process_main_module_fail:
    xor eax, eax
    add rsp, 48h
    ret
kith_process_main_module ENDP

kith_process_read64 PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read64_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 8
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read64_fail
    mov rax, qword ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read64_fail:
    xor eax, eax
    add rsp, 48h
    ret
kith_process_read64 ENDP

kith_process_read32 PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read32_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 4
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read32_fail
    mov eax, dword ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read32_fail:
    xor eax, eax
    add rsp, 48h
    ret
kith_process_read32 ENDP

kith_process_read16 PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read16_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 2
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read16_fail
    movzx eax, word ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read16_fail:
    xor eax, eax
    add rsp, 48h
    ret
kith_process_read16 ENDP

kith_process_read8 PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read8_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 1
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read8_fail
    movzx eax, byte ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read8_fail:
    xor eax, eax
    add rsp, 48h
    ret
kith_process_read8 ENDP

kith_process_read_float PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read_float_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 4
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read_float_fail
    movss xmm0, dword ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read_float_fail:
    xorps xmm0, xmm0
    add rsp, 48h
    ret
kith_process_read_float ENDP

kith_process_read_double PROC
    sub rsp, 48h
    mov qword ptr [rsp+30h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read_double_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 8
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read_double_fail
    movsd xmm0, qword ptr [rsp+38h]
    add rsp, 48h
    ret
kith_process_read_double_fail:
    xorpd xmm0, xmm0
    add rsp, 48h
    ret
kith_process_read_double ENDP

kith_process_write64 PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    mov qword ptr [rsp+38h], r8
    call kith_process_handle
    test rax, rax
    jz kith_process_write64_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 8
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write64_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write64_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write64 ENDP

kith_process_write32 PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    mov qword ptr [rsp+38h], r8
    call kith_process_handle
    test rax, rax
    jz kith_process_write32_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 4
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write32_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write32_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write32 ENDP

kith_process_write16 PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    mov qword ptr [rsp+38h], r8
    call kith_process_handle
    test rax, rax
    jz kith_process_write16_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 2
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write16_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write16_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write16 ENDP

kith_process_write8 PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    mov qword ptr [rsp+38h], r8
    call kith_process_handle
    test rax, rax
    jz kith_process_write8_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 1
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write8_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write8_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write8 ENDP

kith_process_write_float PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    movss dword ptr [rsp+38h], xmm2
    mov dword ptr [rsp+40h], 0
    call kith_process_handle
    test rax, rax
    jz kith_process_write_float_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 4
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write_float_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write_float_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write_float ENDP

kith_process_write_double PROC
    sub rsp, 58h
    mov qword ptr [rsp+30h], rdx
    movsd qword ptr [rsp+38h], xmm2
    call kith_process_handle
    test rax, rax
    jz kith_process_write_double_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+30h]
    lea r8, [rsp+38h]
    mov r9d, 8
    lea rax, [rsp+28h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write_double_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write_double_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write_double ENDP

kith_process_read_bytes PROC
    sub rsp, 58h
    mov qword ptr [rsp+28h], r8
    mov qword ptr [rsp+30h], r9
    mov qword ptr [rsp+38h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_read_bytes_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+38h]
    mov r8, qword ptr [rsp+28h]
    mov r9, qword ptr [rsp+30h]
    lea rax, [rsp+40h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_process_read_bytes_fail
    mov rax, qword ptr [rsp+40h]
    add rsp, 58h
    ret
kith_process_read_bytes_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_read_bytes ENDP

kith_process_write_bytes PROC
    sub rsp, 58h
    mov qword ptr [rsp+28h], r8
    mov qword ptr [rsp+30h], r9
    mov qword ptr [rsp+38h], rdx
    call kith_process_handle
    test rax, rax
    jz kith_process_write_bytes_fail
    mov rcx, rax
    mov rdx, qword ptr [rsp+38h]
    mov r8, qword ptr [rsp+28h]
    mov r9, qword ptr [rsp+30h]
    lea rax, [rsp+40h]
    mov qword ptr [rsp+20h], rax
    call WriteProcessMemory
    test eax, eax
    jz kith_process_write_bytes_fail
    mov eax, 1
    add rsp, 58h
    ret
kith_process_write_bytes_fail:
    xor eax, eax
    add rsp, 58h
    ret
kith_process_write_bytes ENDP
kith_process_kill PROC
    sub rsp, 28h
    call kith_process_handle
    test rax, rax
    jz kith_process_kill_no
    mov rcx, rax
    mov edx, 1
    call TerminateProcess
    test eax, eax
    jz kith_process_kill_no
    mov eax, 1
    add rsp, 28h
    ret
kith_process_kill_no:
    xor eax, eax
    add rsp, 28h
    ret
kith_process_kill ENDP
)ASM";
    out += R"ASM(
kith_process_id PROC
    sub rsp, 168h
    mov qword ptr [rsp+28h], rcx
    mov ecx, 2
    xor edx, edx
    call CreateToolhelp32Snapshot
    cmp rax, -1
    je kith_process_id_zero
    mov qword ptr [rsp+20h], rax
    mov dword ptr [rsp+30h], 130h
    mov rcx, rax
    lea rdx, [rsp+30h]
    call Process32First
    test eax, eax
    jz kith_process_id_close_zero
kith_process_id_loop:
    lea rcx, [rsp+5ch]
    mov rdx, qword ptr [rsp+28h]
    call lstrcmpiA
    test eax, eax
    jz kith_process_id_found
    mov rcx, qword ptr [rsp+20h]
    lea rdx, [rsp+30h]
    call Process32Next
    test eax, eax
    jnz kith_process_id_loop
kith_process_id_close_zero:
    mov rcx, qword ptr [rsp+20h]
    call CloseHandle
kith_process_id_zero:
    xor eax, eax
    add rsp, 168h
    ret
kith_process_id_found:
    mov eax, dword ptr [rsp+38h]
    mov qword ptr [rsp+28h], rax
    mov rcx, qword ptr [rsp+20h]
    call CloseHandle
    mov rax, qword ptr [rsp+28h]
    add rsp, 168h
    ret
kith_process_id ENDP
kith_process_list PROC
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 180h
    mov ecx, 2
    xor edx, edx
    call CreateToolhelp32Snapshot
    cmp rax, -1
    je kith_plist_empty
    mov qword ptr [rsp+28h], rax
    mov dword ptr [rsp+40h], 130h
    mov rcx, rax
    lea rdx, [rsp+40h]
    call Process32First
    test eax, eax
    jz kith_plist_first_close_empty
    xor r13d, r13d
kith_plist_count:
    inc r13
    mov rcx, qword ptr [rsp+28h]
    lea rdx, [rsp+40h]
    call Process32Next
    test eax, eax
    jnz kith_plist_count
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
    mov rcx, r13
    call kith_array_make
    test rax, rax
    jz kith_plist_fail
    mov r12, rax
    mov qword ptr [r12], r13
    xor r14d, r14d
    mov ecx, 2
    xor edx, edx
    call CreateToolhelp32Snapshot
    cmp rax, -1
    je kith_plist_shrunk
    mov qword ptr [rsp+28h], rax
    mov dword ptr [rsp+40h], 130h
    mov rcx, rax
    lea rdx, [rsp+40h]
    call Process32First
    test eax, eax
    jz kith_plist_second_close_shrunk
kith_plist_fill:
    cmp r14, r13
    jae kith_plist_bump
    lea rbx, [rsp+6Ch]
    mov rcx, rbx
    call lstrlenA
    mov r15, rax
    lea rcx, [rax+1]
    call kith_alloc
    test rax, rax
    jz kith_plist_noclose
    mov qword ptr [rsp+30h], rax
    mov rcx, rax
    mov rdx, rbx
    mov r8, r15
    call kith_memcpy
    mov rax, qword ptr [rsp+30h]
    mov byte ptr [rax+r15], 0
    mov qword ptr [r12+r14*8+24], rax
    inc r14
kith_plist_bump:
    mov rcx, qword ptr [rsp+28h]
    lea rdx, [rsp+40h]
    call Process32Next
    test eax, eax
    jnz kith_plist_fill
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
    mov qword ptr [r12], r14
    mov rax, r12
    add rsp, 180h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_plist_noclose:
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
    jmp kith_plist_fail
kith_plist_second_close_shrunk:
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
kith_plist_shrunk:
    mov qword ptr [r12], r14
    mov rax, r12
    add rsp, 180h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_plist_first_close_empty:
    mov rcx, qword ptr [rsp+28h]
    call CloseHandle
kith_plist_empty:
    xor ecx, ecx
    call kith_array_make
    test rax, rax
    jz kith_plist_fail
    mov qword ptr [rax], 0
    add rsp, 180h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_plist_fail:
    xor eax, eax
    add rsp, 180h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_process_list ENDP
kith_memory_find PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 140h
    mov qword ptr [rsp+100h], rcx
    mov qword ptr [rsp+108h], rdx
    mov qword ptr [rsp+110h], r8
    mov qword ptr [rsp+118h], r9
    mov rsi, r9
    xor r10d, r10d
kith_mfind_parse:
    cmp r10, 64
    jae kith_mfind_parsed
    mov al, byte ptr [rsi]
    test al, al
    jz kith_mfind_parsed
    cmp al, 32
    je kith_mfind_parse_blank
    cmp al, 9
    je kith_mfind_parse_blank
    cmp al, 63
    je kith_mfind_parse_wild
    movzx rcx, byte ptr [rsi]
    call kith_hex_digit
    cmp eax, -1
    je kith_mfind_zero
    mov r11d, eax
    movzx rcx, byte ptr [rsi+1]
    call kith_hex_digit
    cmp eax, -1
    je kith_mfind_zero
    shl r11d, 4
    or r11d, eax
    mov byte ptr [rsp+40h+r10], r11b
    mov byte ptr [rsp+80h+r10], 0
    inc r10
    add rsi, 2
    jmp kith_mfind_parse
kith_mfind_parse_blank:
    inc rsi
    jmp kith_mfind_parse
kith_mfind_parse_wild:
    mov byte ptr [rsp+80h+r10], 1
    mov byte ptr [rsp+40h+r10], 0
    inc rsi
    cmp byte ptr [rsi], 63
    jne kith_mfind_wild_done
    inc rsi
kith_mfind_wild_done:
    inc r10
    jmp kith_mfind_parse
kith_mfind_parsed:
    test r10, r10
    jz kith_mfind_zero
    mov qword ptr [rsp+120h], r10
    mov r8, qword ptr [rsp+110h]
    test r8, r8
    jz kith_mfind_zero
    cmp r8, 10000000h
    ja kith_mfind_zero
    mov rcx, r8
    call kith_alloc
    test rax, rax
    jz kith_mfind_zero
    mov rbx, rax
    mov rcx, qword ptr [rsp+100h]
    call kith_process_handle
    test rax, rax
    jz kith_mfind_free_zero
    mov r15, rax
    mov rcx, rax
    mov rdx, qword ptr [rsp+108h]
    mov r8, rbx
    mov r9, qword ptr [rsp+110h]
    lea rax, [rsp+0c0h]
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_mfind_free_zero
    mov rdi, qword ptr [rsp+0c0h]
    mov r10, qword ptr [rsp+120h]
    cmp rdi, r10
    jb kith_mfind_free_zero
    mov rsi, qword ptr [rsp+108h]
    mov r12, r10
    sub rdi, r10
    inc rdi
    xor r14d, r14d
kith_mfind_outer:
    cmp r14, rdi
    jae kith_mfind_free_zero
    xor r11d, r11d
kith_mfind_inner:
    cmp r11, r12
    je kith_mfind_hit
    cmp byte ptr [rsp+80h+r11], 1
    je kith_mfind_inner_next
    lea rax, [r14+r11]
    mov al, byte ptr [rbx+rax]
    cmp al, byte ptr [rsp+40h+r11]
    jne kith_mfind_outer_next
kith_mfind_inner_next:
    inc r11
    jmp kith_mfind_inner
kith_mfind_outer_next:
    inc r14
    jmp kith_mfind_outer
kith_mfind_hit:
    lea r15, [rsi+r14]
    mov rcx, rbx
    call kith_free
    mov rax, r15
    add rsp, 140h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_mfind_free_zero:
    mov rcx, rbx
    call kith_free
kith_mfind_zero:
    xor eax, eax
    add rsp, 140h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_memory_find ENDP
)ASM";
    return out;
}

std::string MasmEmitter::drawRuntime() const {
    std::string runtime;
    if (!processModuleActive_) {
        runtime += R"ASM(
kith_process_handle PROC
    xor eax, eax
    ret
kith_process_handle ENDP
)ASM";
    }
    runtime += R"ASM(
kith_color_hex PROC
    mov eax, ecx
    test eax, 0FF000000h
    jnz kith_color_hex_done
    and eax, 00FFFFFFh
    or eax, 0FF000000h
kith_color_hex_done:
    ret
kith_color_hex ENDP

kith_color_rgb PROC
    movzx eax, cl
    shl eax, 16
    movzx r9d, dl
    shl r9d, 8
    or eax, r9d
    movzx r9d, r8b
    or eax, r9d
    or eax, 0FF000000h
    ret
kith_color_rgb ENDP

kith_color_rgba PROC
    movzx eax, r9b
    shl eax, 24
    movzx r10d, cl
    shl r10d, 16
    or eax, r10d
    movzx r10d, dl
    shl r10d, 8
    or eax, r10d
    movzx r10d, r8b
    or eax, r10d
    ret
kith_color_rgba ENDP

kith_draw_wndproc PROC
    sub rsp, 28h
    call DefWindowProcA
    add rsp, 28h
    ret
kith_draw_wndproc ENDP

kith_draw_width_get PROC
    mov eax, dword ptr [kith_draw_width]
    ret
kith_draw_width_get ENDP

kith_draw_height_get PROC
    mov eax, dword ptr [kith_draw_height]
    ret
kith_draw_height_get ENDP

kith_draw_target PROC
    sub rsp, 28h
    xor edx, edx
    mov r8, rcx
    xor ecx, ecx
    call FindWindowA
    test rax, rax
    jz kith_draw_target_fail
    mov qword ptr [kith_draw_host], rax
    mov rcx, rax
    lea rdx, [rsp+20h]
    mov dword ptr [rsp+20h], 0
    call GetWindowThreadProcessId
    mov eax, dword ptr [rsp+20h]
    mov dword ptr [kith_draw_host_pid], eax
    mov eax, 1
    add rsp, 28h
    ret
kith_draw_target_fail:
    xor eax, eax
    add rsp, 28h
    ret
kith_draw_target ENDP

kith_draw_attach PROC
    push rbx
    push rsi
    sub rsp, 28h
    call kith_process_handle
    test rax, rax
    jz kith_draw_attach_fail
    mov rcx, rax
    call GetProcessId
    test eax, eax
    jz kith_draw_attach_fail
    mov ebx, eax
    mov dword ptr [kith_draw_host_pid], ebx
    xor esi, esi
kith_draw_attach_scan:
    xor ecx, ecx
    mov rdx, rsi
    xor r8d, r8d
    xor r9d, r9d
    call FindWindowExA
    test rax, rax
    jz kith_draw_attach_fail
    mov rsi, rax
    mov rcx, rsi
    call IsWindowVisible
    test eax, eax
    jz kith_draw_attach_scan
    mov rcx, rsi
    lea rdx, [rsp+20h]
    mov dword ptr [rsp+20h], 0
    call GetWindowThreadProcessId
    cmp dword ptr [rsp+20h], ebx
    jne kith_draw_attach_scan
    mov qword ptr [kith_draw_host], rsi
    mov eax, 1
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_draw_attach_fail:
    xor eax, eax
    add rsp, 28h
    pop rsi
    pop rbx
    ret
kith_draw_attach ENDP

kith_draw_reset_dib PROC
    push rdi
    sub rsp, 30h
    mov rcx, qword ptr [kith_draw_hbmp]
    test rcx, rcx
    jz kith_draw_reset_dib_make
    call DeleteObject
    mov qword ptr [kith_draw_hbmp], 0
    mov qword ptr [kith_draw_bits], 0
kith_draw_reset_dib_make:
    lea rdi, kith_draw_bmi
    mov ecx, 40
    xor eax, eax
    rep stosb
    mov dword ptr [kith_draw_bmi], 40
    mov eax, dword ptr [kith_draw_width]
    mov dword ptr [kith_draw_bmi+4], eax
    mov eax, dword ptr [kith_draw_height]
    neg eax
    mov dword ptr [kith_draw_bmi+8], eax
    mov word ptr [kith_draw_bmi+12], 1
    mov word ptr [kith_draw_bmi+14], 32
    mov dword ptr [kith_draw_bmi+16], 0
    mov eax, dword ptr [kith_draw_width]
    shl eax, 2
    mov dword ptr [kith_draw_pitch], eax
    mov rcx, qword ptr [kith_draw_hdc_mem]
    lea rdx, kith_draw_bmi
    xor r8d, r8d
    lea r9, kith_draw_bits
    mov qword ptr [rsp+20h], 0
    mov qword ptr [rsp+28h], 0
    call CreateDIBSection
    test rax, rax
    jz kith_draw_reset_dib_fail
    mov qword ptr [kith_draw_hbmp], rax
    cmp qword ptr [kith_draw_bits], 0
    je kith_draw_reset_dib_fail
    mov rcx, qword ptr [kith_draw_hdc_mem]
    mov rdx, rax
    call SelectObject
    mov eax, 1
    add rsp, 30h
    pop rdi
    ret
kith_draw_reset_dib_fail:
    xor eax, eax
    add rsp, 30h
    pop rdi
    ret
kith_draw_reset_dib ENDP

kith_draw_sync PROC
    push rbx
    push r12
    sub rsp, 38h
    mov rax, qword ptr [kith_draw_host]
    test rax, rax
    jz kith_draw_sync_ok
    mov rcx, rax
    call IsWindow
    test eax, eax
    jz kith_draw_sync_lost

    mov rcx, qword ptr [kith_draw_host]
    lea rdx, kith_draw_rect
    call GetClientRect
    mov eax, dword ptr [kith_draw_rect+8]
    sub eax, dword ptr [kith_draw_rect]
    mov ebx, eax
    mov eax, dword ptr [kith_draw_rect+12]
    sub eax, dword ptr [kith_draw_rect+4]
    mov r12d, eax
    test ebx, ebx
    jle kith_draw_sync_ok
    test r12d, r12d
    jle kith_draw_sync_ok

    mov dword ptr [kith_draw_point], 0
    mov dword ptr [kith_draw_point+4], 0
    mov rcx, qword ptr [kith_draw_host]
    lea rdx, kith_draw_point
    call ClientToScreen
    mov eax, dword ptr [kith_draw_point]
    mov dword ptr [kith_draw_origin_x], eax
    mov eax, dword ptr [kith_draw_point+4]
    mov dword ptr [kith_draw_origin_y], eax

    mov rcx, qword ptr [kith_draw_hwnd]
    mov edx, -1
    mov r8d, dword ptr [kith_draw_origin_x]
    mov r9d, dword ptr [kith_draw_origin_y]
    mov dword ptr [rsp+20h], ebx
    mov dword ptr [rsp+28h], r12d
    mov dword ptr [rsp+30h], 0050h
    call SetWindowPos

    cmp ebx, dword ptr [kith_draw_width]
    jne kith_draw_sync_resize
    cmp r12d, dword ptr [kith_draw_height]
    je kith_draw_sync_ok
kith_draw_sync_resize:
    mov dword ptr [kith_draw_width], ebx
    mov dword ptr [kith_draw_height], r12d
    call kith_draw_reset_dib
    test eax, eax
    jz kith_draw_sync_fail
kith_draw_sync_ok:
    mov eax, 1
    add rsp, 38h
    pop r12
    pop rbx
    ret
kith_draw_sync_lost:
    mov qword ptr [kith_draw_host], 0
    mov eax, 1
    add rsp, 38h
    pop r12
    pop rbx
    ret
kith_draw_sync_fail:
    xor eax, eax
    add rsp, 38h
    pop r12
    pop rbx
    ret
kith_draw_sync ENDP

kith_draw_ensure PROC
    cmp dword ptr [kith_draw_ready], 0
    jne kith_draw_ensure_ok
    push rdi
    sub rsp, 70h
    xor ecx, ecx
    call GetSystemMetrics
    test eax, eax
    jg kith_draw_ensure_w_ok
    mov eax, 800
kith_draw_ensure_w_ok:
    mov dword ptr [kith_draw_width], eax
    mov ecx, 1
    call GetSystemMetrics
    test eax, eax
    jg kith_draw_ensure_h_ok
    mov eax, 600
kith_draw_ensure_h_ok:
    mov dword ptr [kith_draw_height], eax
    mov eax, dword ptr [kith_draw_width]
    shl eax, 2
    mov dword ptr [kith_draw_pitch], eax

    lea rdi, kith_draw_wndclass
    mov ecx, 80
    xor eax, eax
    rep stosb
    mov dword ptr [kith_draw_wndclass], 80
    mov dword ptr [kith_draw_wndclass+4], 3
    lea rax, kith_draw_wndproc
    mov qword ptr [kith_draw_wndclass+8], rax
    xor ecx, ecx
    call GetModuleHandleA
    mov qword ptr [kith_draw_wndclass+24], rax
    lea rax, kith_draw_class_name
    mov qword ptr [kith_draw_wndclass+64], rax
    lea rcx, kith_draw_wndclass
    call RegisterClassExA
    mov word ptr [kith_draw_class_atom], ax
    test ax, ax
    jnz kith_draw_ensure_class_ok
    call GetLastError
    cmp eax, 1410
    jne kith_draw_ensure_fail_store
kith_draw_ensure_class_ok:

    mov ecx, 00080088h
    lea rdx, kith_draw_class_name
    lea r8, kith_draw_class_name
    mov r9d, 80000000h
    mov qword ptr [rsp+20h], 0
    mov qword ptr [rsp+28h], 0
    mov eax, dword ptr [kith_draw_width]
    mov qword ptr [rsp+30h], rax
    mov eax, dword ptr [kith_draw_height]
    mov qword ptr [rsp+38h], rax
    mov qword ptr [rsp+40h], 0
    mov qword ptr [rsp+48h], 0
    mov rax, qword ptr [kith_draw_wndclass+24]
    mov qword ptr [rsp+50h], rax
    mov qword ptr [rsp+58h], 0
    call CreateWindowExA
    test rax, rax
    jnz kith_draw_ensure_window_ok
    call GetLastError
    jmp kith_draw_ensure_fail_store
kith_draw_ensure_window_ok:
    mov qword ptr [kith_draw_hwnd], rax
    mov rcx, rax
    mov edx, 5
    call ShowWindow

    xor ecx, ecx
    call GetDC
    test rax, rax
    jnz kith_draw_ensure_screen_ok
    call GetLastError
    jmp kith_draw_ensure_fail_store
kith_draw_ensure_screen_ok:
    mov qword ptr [kith_draw_hdc_screen], rax
    mov rcx, rax
    call CreateCompatibleDC
    test rax, rax
    jnz kith_draw_ensure_dc_ok
    call GetLastError
    jmp kith_draw_ensure_fail_store
kith_draw_ensure_dc_ok:
    mov qword ptr [kith_draw_hdc_mem], rax

    lea rdi, kith_draw_bmi
    mov ecx, 40
    xor eax, eax
    rep stosb
    mov dword ptr [kith_draw_bmi], 40
    mov eax, dword ptr [kith_draw_width]
    mov dword ptr [kith_draw_bmi+4], eax
    mov eax, dword ptr [kith_draw_height]
    neg eax
    mov dword ptr [kith_draw_bmi+8], eax
    mov word ptr [kith_draw_bmi+12], 1
    mov word ptr [kith_draw_bmi+14], 32
    mov dword ptr [kith_draw_bmi+16], 0

    mov rcx, qword ptr [kith_draw_hdc_mem]
    lea rdx, kith_draw_bmi
    xor r8d, r8d
    lea r9, kith_draw_bits
    mov qword ptr [rsp+20h], 0
    mov qword ptr [rsp+28h], 0
    call CreateDIBSection
    test rax, rax
    jnz kith_draw_ensure_dib_ok
    call GetLastError
    jmp kith_draw_ensure_fail_store
kith_draw_ensure_dib_ok:
    mov qword ptr [kith_draw_hbmp], rax
    cmp qword ptr [kith_draw_bits], 0
    jne kith_draw_ensure_bits_ok
    mov eax, 87
    jmp kith_draw_ensure_fail_store
kith_draw_ensure_bits_ok:
    mov rcx, qword ptr [kith_draw_hdc_mem]
    mov rdx, qword ptr [kith_draw_hbmp]
    call SelectObject

    mov dword ptr [kith_draw_ready], 1
    add rsp, 70h
    pop rdi
kith_draw_ensure_ok:
    mov eax, 1
    ret
kith_draw_ensure_fail_store:
    mov dword ptr [kith_draw_last_error], eax
    lea rcx, kith_draw_err_prefix
    call kith_print
    mov ecx, dword ptr [kith_draw_last_error]
    call kith_print_i64
    lea rcx, kith_newline
    call kith_print
kith_draw_ensure_fail:
    add rsp, 70h
    pop rdi
    xor eax, eax
    ret
kith_draw_ensure ENDP

kith_draw_begin PROC
    push rdi
    sub rsp, 30h
    call kith_draw_ensure
    test eax, eax
    jz kith_draw_begin_fail
    call kith_draw_sync
    test eax, eax
    jz kith_draw_begin_fail
    mov rdi, qword ptr [kith_draw_bits]
    test rdi, rdi
    jz kith_draw_begin_fail
    mov eax, dword ptr [kith_draw_width]
    imul eax, dword ptr [kith_draw_height]
    mov ecx, eax
    xor eax, eax
    rep stosd
kith_draw_begin_pump:
    lea rcx, kith_draw_msg
    xor edx, edx
    xor r8d, r8d
    xor r9d, r9d
    mov dword ptr [rsp+20h], 1
    call PeekMessageA
    test eax, eax
    jz kith_draw_begin_done
    lea rcx, kith_draw_msg
    call TranslateMessage
    lea rcx, kith_draw_msg
    call DispatchMessageA
    jmp kith_draw_begin_pump
kith_draw_begin_done:
    mov eax, 1
    add rsp, 30h
    pop rdi
    ret
kith_draw_begin_fail:
    xor eax, eax
    add rsp, 30h
    pop rdi
    ret
kith_draw_begin ENDP
)ASM" R"ASM(

kith_draw_pixel PROC
    cmp ecx, 0
    jl kith_draw_pixel_skip
    cmp edx, 0
    jl kith_draw_pixel_skip
    cmp ecx, dword ptr [kith_draw_width]
    jge kith_draw_pixel_skip
    cmp edx, dword ptr [kith_draw_height]
    jge kith_draw_pixel_skip
    mov eax, edx
    imul eax, dword ptr [kith_draw_pitch]
    mov r9d, ecx
    shl r9d, 2
    add eax, r9d
    mov r10, qword ptr [kith_draw_bits]
    mov dword ptr [r10 + rax], r8d
kith_draw_pixel_skip:
    ret
kith_draw_pixel ENDP

kith_draw_circle PROC
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 30h
    cmp dword ptr [kith_draw_ready], 0
    je kith_draw_circle_done
    cmp qword ptr [kith_draw_bits], 0
    je kith_draw_circle_done
    mov r12d, ecx
    mov r13d, edx
    mov r14d, r8d
    mov r15d, r9d
    test r14d, r14d
    jle kith_draw_circle_done
    xor ebx, ebx
    mov esi, r14d
    mov edi, 1
    sub edi, r14d
kith_draw_circle_loop:
    cmp ebx, esi
    jg kith_draw_circle_done

    mov ecx, r12d
    add ecx, ebx
    mov edx, r13d
    add edx, esi
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    add ecx, ebx
    mov edx, r13d
    sub edx, esi
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    sub ecx, ebx
    mov edx, r13d
    add edx, esi
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    sub ecx, ebx
    mov edx, r13d
    sub edx, esi
    mov r8d, r15d
    call kith_draw_pixel

    mov ecx, r12d
    add ecx, esi
    mov edx, r13d
    add edx, ebx
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    add ecx, esi
    mov edx, r13d
    sub edx, ebx
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    sub ecx, esi
    mov edx, r13d
    add edx, ebx
    mov r8d, r15d
    call kith_draw_pixel
    mov ecx, r12d
    sub ecx, esi
    mov edx, r13d
    sub edx, ebx
    mov r8d, r15d
    call kith_draw_pixel

    test edi, edi
    jns kith_draw_circle_dec
    lea eax, [rbx+rbx+3]
    add edi, eax
    jmp kith_draw_circle_next
kith_draw_circle_dec:
    dec esi
    mov eax, ebx
    sub eax, esi
    add eax, eax
    add eax, 5
    add edi, eax
kith_draw_circle_next:
    inc ebx
    jmp kith_draw_circle_loop
kith_draw_circle_done:
    mov eax, 1
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_draw_circle ENDP

kith_draw_line PROC
    mov r10d, dword ptr [rsp+28h]
    push rbx
    push rsi
    push rdi
    push r12
    push r13
    push r14
    push r15
    sub rsp, 30h
    cmp dword ptr [kith_draw_ready], 0
    je kith_draw_line_done
    cmp qword ptr [kith_draw_bits], 0
    je kith_draw_line_done

    mov r12d, ecx
    mov r13d, edx
    mov r14d, r8d
    mov r15d, r9d
    mov ebx, r10d

    mov esi, r14d
    sub esi, r12d
    jns kith_draw_line_dx_pos
    neg esi
kith_draw_line_dx_pos:
    mov edi, r15d
    sub edi, r13d
    jns kith_draw_line_dy_pos
    neg edi
kith_draw_line_dy_pos:
    neg edi

    mov eax, 1
    cmp r12d, r14d
    jle kith_draw_line_sx_ok
    mov eax, -1
kith_draw_line_sx_ok:
    mov dword ptr [rsp+20h], eax

    mov eax, 1
    cmp r13d, r15d
    jle kith_draw_line_sy_ok
    mov eax, -1
kith_draw_line_sy_ok:
    mov dword ptr [rsp+24h], eax

    mov eax, esi
    add eax, edi
    mov dword ptr [rsp+28h], eax

kith_draw_line_loop:
    mov ecx, r12d
    mov edx, r13d
    mov r8d, ebx
    call kith_draw_pixel

    cmp r12d, r14d
    jne kith_draw_line_step
    cmp r13d, r15d
    je kith_draw_line_done

kith_draw_line_step:
    mov eax, dword ptr [rsp+28h]
    add eax, eax
    mov r9d, eax

    cmp r9d, edi
    jl kith_draw_line_skip_x
    mov eax, dword ptr [rsp+28h]
    add eax, edi
    mov dword ptr [rsp+28h], eax
    mov eax, dword ptr [rsp+20h]
    add r12d, eax
kith_draw_line_skip_x:

    cmp r9d, esi
    jg kith_draw_line_skip_y
    mov eax, dword ptr [rsp+28h]
    add eax, esi
    mov dword ptr [rsp+28h], eax
    mov eax, dword ptr [rsp+24h]
    add r13d, eax
kith_draw_line_skip_y:
    jmp kith_draw_line_loop

kith_draw_line_done:
    mov eax, 1
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    pop rsi
    pop rbx
    ret
kith_draw_line ENDP

kith_draw_box PROC
    mov eax, dword ptr [rsp+28h]
    push rbx
    push r12
    push r13
    push r14
    push r15
    sub rsp, 30h
    mov r12d, ecx
    mov r13d, edx
    mov r14d, r8d
    mov r15d, r9d
    mov ebx, eax
    mov ecx, r12d
    mov edx, r13d
    mov r8d, r14d
    mov r9d, r13d
    mov dword ptr [rsp+20h], ebx
    call kith_draw_line
    mov ecx, r14d
    mov edx, r13d
    mov r8d, r14d
    mov r9d, r15d
    mov dword ptr [rsp+20h], ebx
    call kith_draw_line
    mov ecx, r14d
    mov edx, r15d
    mov r8d, r12d
    mov r9d, r15d
    mov dword ptr [rsp+20h], ebx
    call kith_draw_line
    mov ecx, r12d
    mov edx, r15d
    mov r8d, r12d
    mov r9d, r13d
    mov dword ptr [rsp+20h], ebx
    call kith_draw_line
    mov eax, 1
    add rsp, 30h
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    ret
kith_draw_box ENDP

kith_draw_load_matrix PROC
    push rbx
    push rsi
    push rdi
    sub rsp, 30h
    mov rsi, rdx
    call kith_process_handle
    test rax, rax
    jz kith_draw_load_matrix_fail
    mov rcx, rax
    mov rdx, rsi
    lea r8, kith_draw_matrix_raw
    mov r9d, 64
    lea rax, kith_draw_rpm_read
    mov qword ptr [rsp+20h], rax
    call ReadProcessMemory
    test eax, eax
    jz kith_draw_load_matrix_fail
    xor ebx, ebx
    lea rsi, kith_draw_matrix_raw
    lea rdi, kith_draw_matrix
kith_draw_load_matrix_widen:
    cmp ebx, 16
    jge kith_draw_load_matrix_ok
    mov eax, dword ptr [rsi + rbx*4]
    movd xmm0, eax
    cvtss2sd xmm0, xmm0
    movsd qword ptr [rdi + rbx*8], xmm0
    inc ebx
    jmp kith_draw_load_matrix_widen
kith_draw_load_matrix_ok:
    mov eax, 1
    add rsp, 30h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_draw_load_matrix_fail:
    xor eax, eax
    add rsp, 30h
    pop rdi
    pop rsi
    pop rbx
    ret
kith_draw_load_matrix ENDP

kith_draw_project PROC
    sub rsp, 38h
    movsd qword ptr [rsp+20h], xmm0
    movsd qword ptr [rsp+28h], xmm1
    movsd qword ptr [rsp+30h], xmm2

    movsd xmm3, qword ptr [kith_draw_matrix]
    mulsd xmm3, qword ptr [rsp+20h]
    movsd xmm0, qword ptr [kith_draw_matrix+32]
    mulsd xmm0, qword ptr [rsp+28h]
    addsd xmm3, xmm0
    movsd xmm0, qword ptr [kith_draw_matrix+64]
    mulsd xmm0, qword ptr [rsp+30h]
    addsd xmm3, xmm0
    addsd xmm3, qword ptr [kith_draw_matrix+96]

    movsd xmm4, qword ptr [kith_draw_matrix+8]
    mulsd xmm4, qword ptr [rsp+20h]
    movsd xmm0, qword ptr [kith_draw_matrix+40]
    mulsd xmm0, qword ptr [rsp+28h]
    addsd xmm4, xmm0
    movsd xmm0, qword ptr [kith_draw_matrix+72]
    mulsd xmm0, qword ptr [rsp+30h]
    addsd xmm4, xmm0
    addsd xmm4, qword ptr [kith_draw_matrix+104]

    movsd xmm5, qword ptr [kith_draw_matrix+24]
    mulsd xmm5, qword ptr [rsp+20h]
    movsd xmm0, qword ptr [kith_draw_matrix+56]
    mulsd xmm0, qword ptr [rsp+28h]
    addsd xmm5, xmm0
    movsd xmm0, qword ptr [kith_draw_matrix+88]
    mulsd xmm0, qword ptr [rsp+30h]
    addsd xmm5, xmm0
    addsd xmm5, qword ptr [kith_draw_matrix+120]

    mov rax, 3FB999999999999Ah
    movq xmm0, rax
    comisd xmm5, xmm0
    jb kith_draw_project_fail

    mov rax, 3FF0000000000000h
    movq xmm1, rax
    divsd xmm1, xmm5
    mulsd xmm3, xmm1
    mulsd xmm4, xmm1
    mov eax, dword ptr [kith_draw_width]
    cvtsi2sd xmm0, eax
    mov rax, 3FE0000000000000h
    movq xmm2, rax
    mulsd xmm0, xmm2
    mov eax, dword ptr [kith_draw_height]
    cvtsi2sd xmm2, eax
    mov rax, 3FE0000000000000h
    movq xmm1, rax
    mulsd xmm2, xmm1
    mov rax, 3FF0000000000000h
    movq xmm1, rax
    addsd xmm1, xmm3
    mulsd xmm0, xmm1
    movsd qword ptr [kith_proj_x_value], xmm0
    mov rax, 3FF0000000000000h
    movq xmm1, rax
    subsd xmm1, xmm4
    mulsd xmm2, xmm1
    movsd qword ptr [kith_proj_y_value], xmm2
    mov eax, 1
    add rsp, 38h
    ret
kith_draw_project_fail:
    xor eax, eax
    add rsp, 38h
    ret
kith_draw_project ENDP

kith_proj_x PROC
    movsd xmm0, qword ptr [kith_proj_x_value]
    ret
kith_proj_x ENDP

kith_proj_y PROC
    movsd xmm0, qword ptr [kith_proj_y_value]
    ret
kith_proj_y ENDP

kith_draw_present PROC
    sub rsp, 68h
    cmp dword ptr [kith_draw_ready], 0
    je kith_draw_present_fail
    mov dword ptr [kith_draw_ppt], 0
    mov dword ptr [kith_draw_ppt+4], 0
    mov eax, dword ptr [kith_draw_width]
    mov dword ptr [kith_draw_size], eax
    mov eax, dword ptr [kith_draw_height]
    mov dword ptr [kith_draw_size+4], eax
    mov byte ptr [kith_draw_blend], 0
    mov byte ptr [kith_draw_blend+1], 0
    mov byte ptr [kith_draw_blend+2], 255
    mov byte ptr [kith_draw_blend+3], 1

    mov rcx, qword ptr [kith_draw_hwnd]
    mov rdx, qword ptr [kith_draw_hdc_screen]
    xor r8d, r8d
    lea r9, kith_draw_size
    mov rax, qword ptr [kith_draw_hdc_mem]
    mov qword ptr [rsp+20h], rax
    lea rax, kith_draw_ppt
    mov qword ptr [rsp+28h], rax
    mov dword ptr [rsp+30h], 0
    lea rax, kith_draw_blend
    mov qword ptr [rsp+38h], rax
    mov dword ptr [rsp+40h], 2
    call UpdateLayeredWindow

    lea rcx, kith_draw_msg
    xor edx, edx
    xor r8d, r8d
    xor r9d, r9d
    mov dword ptr [rsp+20h], 1
    call PeekMessageA
    test eax, eax
    jz kith_draw_present_ok
    lea rcx, kith_draw_msg
    call TranslateMessage
    lea rcx, kith_draw_msg
    call DispatchMessageA
kith_draw_present_ok:
    mov eax, 1
    add rsp, 68h
    ret
kith_draw_present_fail:
    xor eax, eax
    add rsp, 68h
    ret
kith_draw_present ENDP
)ASM";
    return runtime;
}

void MasmEmitter::emitEpilogue() {
    emitFrameDown();
    code_ << "    ret\n";
}
}
