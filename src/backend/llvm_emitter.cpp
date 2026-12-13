#include "llvm_emitter.hpp"

#include "../core/target.hpp"
#include "../frontend/ast_walk.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace kith {
namespace {
std::string functionSymbol(const std::string& name) {
    return "@kith_fn_" + name;
}

const char* lineEnding() {
    return portableTarget() ? "\n" : "\r\n";
}

std::string byteConstant(const std::string& label, const std::string& text) {
    std::ostringstream definition;
    definition << label << " = private unnamed_addr constant [" << (text.size() + 1)
               << " x i8] c\"";
    for (const unsigned char byte : text)
        definition << "\\" << std::uppercase << std::hex << std::setw(2)
                   << std::setfill('0') << static_cast<unsigned int>(byte);
    definition << "\\00\", align 1\n";
    return definition.str();
}

std::string doubleConstant(double value) {
    std::ostringstream out;
    out << "0x" << std::uppercase << std::hex << std::setw(16)
        << std::setfill('0') << std::bit_cast<std::uint64_t>(value);
    return out.str();
}
}

namespace {
void replaceAll(std::string& text, const std::string& from, const std::string& to) {
    std::size_t at = 0;
    while ((at = text.find(from, at)) != std::string::npos) {
        text.replace(at, from.size(), to);
        at += to.size();
    }
}

std::string visibleRuntime(std::string text) {
    replaceAll(text, "define internal ", "define hidden ");
    replaceAll(text, " = internal ", " = hidden ");
    replaceAll(text, " = private unnamed_addr constant ", " = hidden constant ");
    replaceAll(text, " = private constant ", " = hidden constant ");
    return text + "declare i64 @kith_fn_main()\n";
}
}

std::string LlvmEmitter::withAttempts(std::string text, bool runtime) const {
    replaceAll(text, "call ptr @HeapAlloc(", "call ptr @kith_heap_alloc(");
    replaceAll(text, "call ptr @HeapReAlloc(", "call ptr @kith_heap_realloc(");
    replaceAll(text, "call i32 @HeapFree(", "call i32 @kith_heap_free(");
    if (!runtime) return text;
    std::string wrappers;
    const auto hook = [&](const std::string& name, const std::string& parameters,
                          const std::string& arguments, const std::string& check) {
        const std::string header = "define internal void @" + name + "(" + parameters + ") {\n";
        if (text.find(header) == std::string::npos) return;
        replaceAll(text, header, "define internal void @" + name + ".plain(" + parameters + ") {\n");
        wrappers += header + "entry:\n"
            "  %attempt.live = load atomic i32, ptr @kith_attempt_live monotonic, align 4\n"
            "  %attempt.quiet = icmp eq i32 %attempt.live, 0\n"
            "  br i1 %attempt.quiet, label %attempt.pass, label %attempt.check\n"
            "attempt.check:\n" + check +
            "attempt.pass:\n"
            "  call void @" + name + ".plain(" + arguments + ")\n"
            "  ret void\n"
            "}\n\n";
    };
    const auto holding = [](const std::string& kind) {
        return "  %attempt.held = call i1 @kith_attempt_hold(i64 " + kind +
            ", ptr %text, i64 %length)\n"
            "  br i1 %attempt.held, label %attempt.done, label %attempt.pass\n"
            "attempt.done:\n"
            "  ret void\n";
    };
    hook("kith_out_put", "ptr %text, i64 %length", "ptr %text, i64 %length", holding("0"));
    hook("kith_err_put", "ptr %text, i64 %length", "ptr %text, i64 %length", holding("1"));
    hook("kith_hold_output", "ptr %context, i64 %kind, ptr %text, i64 %length",
         "ptr %context, i64 %kind, ptr %text, i64 %length", holding("%kind"));
    hook("kith_fail", "ptr %text", "ptr %text",
         "  call void @kith_attempt_fail(ptr %text)\n  br label %attempt.pass\n");
    replaceAll(text, "done:\n  %left = call i32 @TlsSetValue(i32 %worker, ptr null)\n",
               "done:\n  %attempt.state = load ptr, ptr %attempt.slot, align 8\n"
               "  call void @kith_attempt_drop(ptr %attempt.state)\n"
               "  %left = call i32 @TlsSetValue(i32 %worker, ptr null)\n");
    return text + wrappers + attemptRuntime();
}

std::string LlvmEmitter::emit(const Program& program, EmitMode mode) {
    functions_.str(""); functions_.clear();
    stringLabels_.clear();
    functionParameterTypes_.clear();
    functionReturnTypes_.clear();
    structsByName_.clear();
    functionNames_.clear();
    stringDefinitions_.clear();
    processModuleActive_ = program.modules.count("process") != 0;
    drawModuleActive_ = program.modules.count("draw") != 0;
    nextString_ = nextValue_ = nextLabel_ = nextAlloca_ = 0;
    loopStack_.clear();
    error_.clear();

    for (const auto& definition : program.structs)
        structsByName_[definition.name] = definition;
    for (const auto& function : program.functions) {
        functionParameterTypes_[function.name] = function.parameterTypes;
        functionReturnTypes_[function.name] =
            function.name == "main" ? ValueType::Integer : function.returnType.kind;
        functionNames_.insert(function.name);
    }
    for (const auto& function : program.functions) {
        const bool library = isPrecompiledName(function.name);
        if (mode == EmitMode::Runtime ? library : !(mode == EmitMode::Program && library))
            emitFunction(function);
    }
    if (hasError()) return {};

    std::ostringstream out;
    if (mode == EmitMode::Program) {
        for (const auto& function : program.functions) {
            if (!function.topLevel) continue;
            for (std::size_t i = 0; i < function.slotGlobal.size(); ++i)
                if (function.slotGlobal[i])
                    out << "@kith_global_" << function.slotNames[i] << " = internal global "
                        << llvmType(function.slotTypes[i]) << " zeroinitializer, align 8\n";
        }
        for (const auto& definition : stringDefinitions_) out << definition;
        out << functions_.str();
        if (out.str().find("@kith_attempt_run(") != std::string::npos)
            return withAttempts(out.str(), false);
        return out.str();
    }
    out << "source_filename = \"kith-generated\"\n";
    if (!portableTarget())
        out << "target triple = \"x86_64-pc-windows-msvc\"\n\n"
        << "declare ptr @GetStdHandle(i32)\n"
        << "declare i32 @WriteFile(ptr, ptr, i32, ptr, ptr)\n"
        << "declare i32 @GetConsoleMode(ptr, ptr)\n"
        << "declare i32 @ReadFile(ptr, ptr, i32, ptr, ptr)\n"
        << "declare ptr @CreateFileA(ptr, i32, i32, ptr, i32, i32, ptr)\n"
        << "declare i32 @GetFileSizeEx(ptr, ptr)\n"
        << "declare i32 @GetFileAttributesA(ptr)\n"
        << "declare i32 @SetFilePointerEx(ptr, i64, ptr, i32)\n"
        << "declare i32 @CloseHandle(ptr)\n"
        << "declare i32 @lstrlenA(ptr)\n"
        << "declare void @Sleep(i32)\n"
        << "declare void @AcquireSRWLockExclusive(ptr)\n"
        << "declare void @ReleaseSRWLockExclusive(ptr)\n"
        << "declare i32 @SleepConditionVariableSRW(ptr, ptr, i32, i32)\n"
        << "declare void @WakeConditionVariable(ptr)\n"
        << "declare ptr @CreateThread(ptr, i64, ptr, ptr, i32, ptr)\n"
        << "declare i32 @TlsAlloc()\n"
        << "declare ptr @TlsGetValue(i32)\n"
        << "declare i32 @TlsSetValue(i32, ptr)\n"
        << "declare i32 @QueryPerformanceCounter(ptr)\n"
        << "declare i64 @GetTickCount64()\n"
        << "declare void @GetSystemInfo(ptr)\n"
        << "declare i32 @GetComputerNameA(ptr, ptr)\n"
        << "declare void @GetLocalTime(ptr)\n"
        << "declare i64 @ShellExecuteA(ptr, ptr, ptr, ptr, ptr, i32)\n"
        << "declare i32 @QueryPerformanceFrequency(ptr)\n"
        << "declare void @GetSystemTimeAsFileTime(ptr)\n"
        << "declare void @ExitProcess(i32) noreturn\n"
        << "declare i32 @GetCurrentProcessId()\n"
        << "declare ptr @GetProcessHeap()\n"
        << "declare ptr @HeapAlloc(ptr, i32, i64)\n"
        << "declare ptr @HeapReAlloc(ptr, i32, ptr, i64)\n"
        << "declare i32 @HeapFree(ptr, i32, ptr)\n"
        << R"LLVM(
@__ImageBase = external global i8

define internal i1 @kith_is_static(ptr %text) {
entry:
  %header.slot = getelementptr i8, ptr @__ImageBase, i64 60
  %header = load i32, ptr %header.slot, align 4
  %header.at = zext i32 %header to i64
  %size.offset = add i64 %header.at, 80
  %size.slot = getelementptr i8, ptr @__ImageBase, i64 %size.offset
  %size32 = load i32, ptr %size.slot, align 4
  %size = zext i32 %size32 to i64
  %at = ptrtoint ptr %text to i64
  %start = ptrtoint ptr @__ImageBase to i64
  %offset = sub i64 %at, %start
  %inside = icmp ult i64 %offset, %size
  ret i1 %inside
}
)LLVM";
    else
        out << "target triple = \"x86_64-pc-linux-gnu\"\n\n"
        << "declare ptr @fopen(ptr, ptr)\n"
        << "declare ptr @fdopen(i32, ptr)\n"
        << "declare ptr @fgets(ptr, i32, ptr)\n"
        << "declare i32 @fputs(ptr, ptr)\n"
        << "declare i32 @fflush(ptr)\n"
        << "declare i32 @fclose(ptr)\n"
        << "declare i32 @fileno(ptr)\n"
        << "declare i32 @getchar()\n";
    if (!portableTarget())
        out
        << "declare i32 @VirtualProtect(ptr, i64, i32, ptr)\n"
        << "declare i64 @VirtualQuery(ptr, ptr, i64)\n"
        << "declare i32 @CreateProcessA(ptr, ptr, ptr, ptr, i32, i32, ptr, ptr, ptr, ptr)\n"
        << "declare i32 @WaitForSingleObject(ptr, i32)\n"
        << "declare i32 @GetExitCodeProcess(ptr, ptr)\n"
        << "declare i32 @WSAStartup(i32, ptr)\n"
        << "declare i32 @getaddrinfo(ptr, ptr, ptr, ptr)\n"
        << "declare void @freeaddrinfo(ptr)\n"
        << "declare ptr @inet_ntoa(i32)\n"
        << "declare i32 @WSACleanup()\n";
    else
        out
        << "declare i32 @getaddrinfo(ptr, ptr, ptr, ptr)\n"
        << "declare void @freeaddrinfo(ptr)\n"
        << "declare ptr @inet_ntoa(i32)\n";
    if (!portableTarget())
        out << "declare ptr @socket(i32, i32, i32)\n"
            << "declare i32 @connect(ptr, ptr, i32)\n"
            << "declare i32 @send(ptr, ptr, i32, i32)\n"
            << "declare i32 @recv(ptr, ptr, i32, i32)\n"
            << "declare i32 @closesocket(ptr)\n"
            << "declare i32 @bind(ptr, ptr, i32)\n"
            << "declare i32 @listen(ptr, i32)\n"
            << "declare ptr @accept(ptr, ptr, ptr)\n"
            << "declare i32 @GetEnvironmentVariableA(ptr, ptr, i32)\n"
            << "declare i32 @SetEnvironmentVariableA(ptr, ptr)\n"
            << "declare i32 @DeleteFileA(ptr)\n"
            << "declare i32 @MoveFileA(ptr, ptr)\n"
            << "declare i32 @CopyFileA(ptr, ptr, i32)\n"
            << "declare ptr @GetCommandLineA()\n"
            << "declare ptr @lstrcpyA(ptr, ptr)\n"
            << "declare ptr @FindFirstFileA(ptr, ptr)\n"
            << "declare i32 @FindNextFileA(ptr, ptr)\n"
            << "declare i32 @FindClose(ptr)\n";
    out
        << "@kith_net_table = internal global [1024 x i64] zeroinitializer, align 8\n"
        << "@kith_find_data = internal global [320 x i8] zeroinitializer, align 1\n"
        << "\n"
        << "@kith_qpc_frequency = internal global i64 0, align 8\n"
        << "@kith_rand_seed = internal global i64 11400714819323198485, align 8\n"
        << "@kith_argc = internal global i64 0, align 8\n"
        << "@kith_argv = internal global [64 x ptr] zeroinitializer, align 8\n"
        ;
    if (portableTarget())
        out << "define internal void @kith_init_args(i32 %argc, ptr %argv) {\n"
            << "entry:\n"
            << "  %wide = sext i32 %argc to i64\n"
            << "  %fits = icmp ult i64 %wide, 64\n"
            << "  %count = select i1 %fits, i64 %wide, i64 64\n"
            << "  br label %loop\n"
            << "loop:\n"
            << "  %i = phi i64 [ 0, %entry ], [ %next, %copy ]\n"
            << "  %more = icmp ult i64 %i, %count\n"
            << "  br i1 %more, label %copy, label %done\n"
            << "copy:\n"
            << "  %from = getelementptr inbounds ptr, ptr %argv, i64 %i\n"
            << "  %arg = load ptr, ptr %from, align 8\n"
            << "  %to = getelementptr inbounds [64 x ptr], ptr @kith_argv, i64 0, i64 %i\n"
            << "  store ptr %arg, ptr %to, align 8\n"
            << "  %next = add i64 %i, 1\n"
            << "  br label %loop\n"
            << "done:\n"
            << "  store i64 %count, ptr @kith_argc, align 8\n"
            << "  ret void\n"
            << "}\n";
    else
        out << "@kith_cmdline = internal global [32768 x i8] zeroinitializer, align 1\n"
        << "define internal void @kith_init_args() {\n"
        << "entry:\n"
        << "  %cmd = call ptr @GetCommandLineA()\n"
        << "  %dst = getelementptr inbounds [32768 x i8], ptr @kith_cmdline, i64 0, i64 0\n"
        << "  %copied = call ptr @lstrcpyA(ptr %dst, ptr %cmd)\n"
        << "  br label %preskip\n"
        << "preskip:\n"
        << "  %r.pre = phi ptr [ %dst, %entry ], [ %r.pre.next, %preskip ]\n"
        << "  %ch.pre = load i8, ptr %r.pre, align 1\n"
        << "  %sp.pre = icmp eq i8 %ch.pre, 32\n"
        << "  %tab.pre = icmp eq i8 %ch.pre, 9\n"
        << "  %blank.pre = or i1 %sp.pre, %tab.pre\n"
        << "  %r.pre.next = getelementptr inbounds i8, ptr %r.pre, i64 1\n"
        << "  br i1 %blank.pre, label %preskip, label %dispatch\n"
        << "dispatch:\n"
        << "  %r = phi ptr [ %r.pre, %preskip ], [ %r.post, %postskip ]\n"
        << "  %w = phi ptr [ %dst, %preskip ], [ %w.next, %postskip ]\n"
        << "  %n = phi i64 [ 0, %preskip ], [ %n.next, %postskip ]\n"
        << "  %ch = load i8, ptr %r, align 1\n"
        << "  %is.nul = icmp eq i8 %ch, 0\n"
        << "  br i1 %is.nul, label %done, label %check.full\n"
        << "check.full:\n"
        << "  %full = icmp uge i64 %n, 64\n"
        << "  br i1 %full, label %done, label %open\n"
        << "open:\n"
        << "  %slot = getelementptr inbounds [64 x ptr], ptr @kith_argv, i64 0, i64 %n\n"
        << "  store ptr %w, ptr %slot, align 8\n"
        << "  %n.next = add i64 %n, 1\n"
        << "  %r.adv = getelementptr inbounds i8, ptr %r, i64 1\n"
        << "  %is.quote = icmp eq i8 %ch, 34\n"
        << "  br i1 %is.quote, label %quoted, label %plain\n"
        << "quoted:\n"
        << "  %qr = phi ptr [ %r.adv, %open ], [ %qr.next, %quote.next ]\n"
        << "  %qw = phi ptr [ %w, %open ], [ %qw.next, %quote.next ]\n"
        << "  %qc = load i8, ptr %qr, align 1\n"
        << "  %q.nul = icmp eq i8 %qc, 0\n"
        << "  br i1 %q.nul, label %quote.end, label %quote.check\n"
        << "quote.check:\n"
        << "  %q.quote = icmp eq i8 %qc, 34\n"
        << "  br i1 %q.quote, label %quote.close, label %quote.next\n"
        << "quote.next:\n"
        << "  store i8 %qc, ptr %qw, align 1\n"
        << "  %qr.next = getelementptr inbounds i8, ptr %qr, i64 1\n"
        << "  %qw.next = getelementptr inbounds i8, ptr %qw, i64 1\n"
        << "  br label %quoted\n"
        << "quote.close:\n"
        << "  %qr.close = getelementptr inbounds i8, ptr %qr, i64 1\n"
        << "  br label %quote.end\n"
        << "quote.end:\n"
        << "  %r2 = phi ptr [ %qr, %quoted ], [ %qr.close, %quote.close ]\n"
        << "  %w2 = phi ptr [ %qw, %quoted ], [ %qw, %quote.close ]\n"
        << "  br label %end.token\n"
        << "plain:\n"
        << "  %pr = phi ptr [ %r, %open ], [ %pr.next, %plain.next ]\n"
        << "  %pw = phi ptr [ %w, %open ], [ %pw.next, %plain.next ]\n"
        << "  %pc = load i8, ptr %pr, align 1\n"
        << "  %p.nul = icmp eq i8 %pc, 0\n"
        << "  br i1 %p.nul, label %end.token, label %plain.check\n"
        << "plain.check:\n"
        << "  %p.space = icmp eq i8 %pc, 32\n"
        << "  %p.tab = icmp eq i8 %pc, 9\n"
        << "  %p.blank = or i1 %p.space, %p.tab\n"
        << "  br i1 %p.blank, label %end.token, label %plain.next\n"
        << "plain.next:\n"
        << "  store i8 %pc, ptr %pw, align 1\n"
        << "  %pr.next = getelementptr inbounds i8, ptr %pr, i64 1\n"
        << "  %pw.next = getelementptr inbounds i8, ptr %pw, i64 1\n"
        << "  br label %plain\n"
        << "end.token:\n"
        << "  %r.end = phi ptr [ %pr, %plain ], [ %pr, %plain.check ], [ %r2, %quote.end ]\n"
        << "  %w.end = phi ptr [ %pw, %plain ], [ %pw, %plain.check ], [ %w2, %quote.end ]\n"
        << "  %sep = load i8, ptr %r.end, align 1\n"
        << "  %sep.space = icmp eq i8 %sep, 32\n"
        << "  %sep.tab = icmp eq i8 %sep, 9\n"
        << "  %sep.blank = or i1 %sep.space, %sep.tab\n"
        << "  %r.after = getelementptr inbounds i8, ptr %r.end, i64 1\n"
        << "  %r.resume = select i1 %sep.blank, ptr %r.after, ptr %r.end\n"
        << "  store i8 0, ptr %w.end, align 1\n"
        << "  %w.next = getelementptr inbounds i8, ptr %w.end, i64 1\n"
        << "  br label %postskip\n"
        << "postskip:\n"
        << "  %r.post = phi ptr [ %r.resume, %end.token ], [ %r.post.next, %postskip ]\n"
        << "  %ch.post = load i8, ptr %r.post, align 1\n"
        << "  %sp.post = icmp eq i8 %ch.post, 32\n"
        << "  %tab.post = icmp eq i8 %ch.post, 9\n"
        << "  %blank.post = or i1 %sp.post, %tab.post\n"
        << "  %r.post.next = getelementptr inbounds i8, ptr %r.post, i64 1\n"
        << "  br i1 %blank.post, label %postskip, label %dispatch\n"
        << "done:\n"
        << "  store i64 %n, ptr @kith_argc, align 8\n"
        << "  ret void\n"
        << "}\n";
    out << "define internal i64 @kith_args_count() {\n"
        << "entry:\n"
        << "  %n = load i64, ptr @kith_argc, align 8\n"
        << "  ret i64 %n\n"
        << "}\n"
        << "define internal ptr @kith_args_at(i64 %index) {\n"
        << "entry:\n"
        << "  %neg = icmp slt i64 %index, 0\n"
        << "  br i1 %neg, label %fail, label %check\n"
        << "check:\n"
        << "  %total = load i64, ptr @kith_argc, align 8\n"
        << "  %past = icmp uge i64 %index, %total\n"
        << "  br i1 %past, label %fail, label %hit\n"
        << "hit:\n"
        << "  %slot = getelementptr inbounds [64 x ptr], ptr @kith_argv, i64 0, i64 %index\n"
        << "  %addr = load ptr, ptr %slot, align 8\n"
        << "  ret ptr %addr\n"
        << "fail:\n"
        << "  ret ptr @kith_empty_string\n"
        << "}\n"
        << "@kith_rand_unit = private unnamed_addr constant double 1.1102230246251565e-16, align 8\n"
        << "@kith_timer_start_tick = internal global i64 0, align 8\n"
        << "@kith_timer_unit = internal global i64 1, align 8\n"
        << "@kith_empty_string = private unnamed_addr constant [1 x i8] c\"\\00\", align 1\n"
        << "@_fltused = global i32 0, align 4\n"
        << "@kith_math_one = private unnamed_addr constant double 1.000000e+00, align 8\n"
        << "@kith_math_pi = private unnamed_addr constant double 0x400921FB54442D18, align 8\n"
        << "@kith_math_tau = private unnamed_addr constant double 0x401921FB54442D18, align 8\n"
        << "@kith_math_e = private unnamed_addr constant double 0x4005BF0A8B145769, align 8\n"
        << "@kith_math_deg2rad = private unnamed_addr constant double 0x3F91DF46A2529D39, align 8\n"
        << "@kith_math_rad2deg = private unnamed_addr constant double 0x404CA5DC1A63C1F8, align 8\n"
        << "declare double @llvm.fabs.f64(double)\n"
        << "declare double @llvm.sqrt.f64(double)\n"
        << "declare double @llvm.floor.f64(double)\n"
        << "declare double @llvm.ceil.f64(double)\n"
        << "declare double @llvm.trunc.f64(double)\n"
        << "declare double @llvm.round.f64(double)\n"
        << "declare i16 @llvm.bswap.i16(i16)\n"
        << "declare double @llvm.minnum.f64(double, double)\n"
        << "declare double @llvm.maxnum.f64(double, double)\n"
        << "declare i64 @llvm.fptosi.sat.i64.f64(double)\n"
        << "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n"
        << "declare void @llvm.memset.p0.i64(ptr, i8, i64, i1)\n";
    if (processModuleActive_)
        out << "declare ptr @OpenProcess(i32, i32, i32)\n"
            << "declare ptr @CreateToolhelp32Snapshot(i32, i32)\n"
            << "declare i32 @Process32First(ptr, ptr)\n"
            << "declare i32 @Process32Next(ptr, ptr)\n"
            << "declare i32 @K32EnumProcessModules(ptr, ptr, i32, ptr)\n"
            << "declare i32 @K32GetModuleBaseNameA(ptr, ptr, ptr, i32)\n"
            << "declare i32 @K32GetModuleInformation(ptr, ptr, ptr, i32)\n"
            << "declare i32 @ReadProcessMemory(ptr, ptr, ptr, i64, ptr)\n"
            << "declare i32 @WriteProcessMemory(ptr, ptr, ptr, i64, ptr)\n"
            << "declare i32 @lstrcmpiA(ptr, ptr)\n"
            << "declare i32 @IsWow64Process(ptr, ptr)\n"
            << "declare i32 @TerminateProcess(ptr, i32)\n"
            << "@kith_process_table = internal global [64 x i64] zeroinitializer, align 8\n"
            << "@kith_process_wide = internal global [64 x i64] zeroinitializer, align 8\n"
            ;
    if (drawModuleActive_)
        out << "@kith_draw_bits = internal global ptr null, align 8\n"
            << "@kith_draw_width = internal global i32 0, align 4\n"
            << "@kith_draw_height = internal global i32 0, align 4\n"
            << "@kith_draw_pitch = internal global i32 0, align 4\n"
            << "@kith_draw_ready = internal global i32 0, align 4\n";
    if (drawModuleActive_ && !portableTarget())
        out << "declare ptr @GetModuleHandleA(ptr)\n"
            << "declare i32 @GetSystemMetrics(i32)\n"
            << "declare i16 @RegisterClassExA(ptr)\n"
            << "declare ptr @CreateWindowExA(i32, ptr, ptr, i32, i32, i32, i32, i32, ptr, ptr, ptr, ptr)\n"
            << "declare i32 @ShowWindow(ptr, i32)\n"
            << "declare i32 @UpdateWindow(ptr)\n"
            << "declare i32 @PeekMessageA(ptr, ptr, i32, i32, i32)\n"
            << "declare i32 @TranslateMessage(ptr)\n"
            << "declare i64 @DispatchMessageA(ptr)\n"
            << "declare i64 @DefWindowProcA(ptr, i32, i64, i64)\n"
            << "declare i32 @UpdateLayeredWindow(ptr, ptr, ptr, ptr, ptr, ptr, i32, ptr, i32)\n"
            << "declare i32 @GetLastError()\n"
            << "declare ptr @GetDC(ptr)\n"
            << "declare i32 @ReleaseDC(ptr, ptr)\n"
            << "declare ptr @CreateCompatibleDC(ptr)\n"
            << "declare ptr @CreateDIBSection(ptr, ptr, i32, ptr, ptr, i32)\n"
            << "declare ptr @SelectObject(ptr, ptr)\n"
            << "declare i32 @DeleteObject(ptr)\n"
            << "declare ptr @FindWindowA(ptr, ptr)\n"
            << "declare ptr @FindWindowExA(ptr, ptr, ptr, ptr)\n"
            << "declare i32 @IsWindow(ptr)\n"
            << "declare i32 @IsWindowVisible(ptr)\n"
            << "declare i32 @GetWindowThreadProcessId(ptr, ptr)\n"
            << "declare i32 @GetClientRect(ptr, ptr)\n"
            << "declare i32 @ClientToScreen(ptr, ptr)\n"
            << "declare i32 @SetWindowPos(ptr, ptr, i32, i32, i32, i32, i32)\n"
            << "declare i32 @GetProcessId(ptr)\n"
            << "@kith_draw_host = internal global ptr null, align 8\n"
            << "@kith_draw_origin_x = internal global i32 0, align 4\n"
            << "@kith_draw_origin_y = internal global i32 0, align 4\n"
            << "@kith_draw_rect = internal global [16 x i8] zeroinitializer, align 4\n"
            << "@kith_draw_raw = internal global [16 x float] zeroinitializer, align 8\n"
            << "@kith_draw_hwnd = internal global ptr null, align 8\n"
            << "@kith_draw_hdc_screen = internal global ptr null, align 8\n"
            << "@kith_draw_hdc_mem = internal global ptr null, align 8\n"
            << "@kith_draw_hbmp = internal global ptr null, align 8\n"
            << "@kith_draw_class_name = private unnamed_addr constant [16 x i8] c\"KithDrawOverlay\\00\", align 1\n"
            << "@kith_draw_wndclass = internal global [80 x i8] zeroinitializer, align 8\n"
            << "@kith_draw_bmi = internal global [40 x i8] zeroinitializer, align 4\n"
            << "@kith_draw_blend = internal global [8 x i8] zeroinitializer, align 4\n"
            << "@kith_draw_ppt = internal global [8 x i8] zeroinitializer, align 4\n"
            << "@kith_draw_size = internal global [8 x i8] zeroinitializer, align 4\n"
            << "@kith_draw_msg = internal global [48 x i8] zeroinitializer, align 8\n"
            ;
    if (processModuleActive_ || drawModuleActive_)
        out << "@kith_process_moduleinfo = internal global [3 x i64] zeroinitializer, align 8\n"
            << "@kith_process_modules = internal global [256 x ptr] zeroinitializer, align 8\n"
            << "@kith_process_needed = internal global i32 0, align 4\n"
            << "@kith_process_name = internal global [260 x i8] zeroinitializer, align 1\n";
    for (const auto& function : program.functions) {
        if (!function.topLevel) continue;
        for (std::size_t i = 0; i < function.slotGlobal.size(); ++i) {
            if (!function.slotGlobal[i]) continue;
            out << "@kith_global_" << function.slotNames[i] << " = internal global "
                << llvmType(function.slotTypes[i]) << " zeroinitializer, align 8\n";
        }
    }
    for (const auto& definition : stringDefinitions_) out << definition;
    out << "\n";
    if (portableTarget())
        out << "@kith_process_records = internal global [192 x i64] zeroinitializer, align 8\n"
            << posixRuntime() << "\n";
    else
        out << "define internal i32 @kith_byte_order(ptr %left, ptr %right) {\n"
            << "entry:\n"
            << "  br label %loop\n"
            << "loop:\n"
            << "  %at = phi i64 [ 0, %entry ], [ %next, %step ]\n"
            << "  %left.at = getelementptr inbounds i8, ptr %left, i64 %at\n"
            << "  %right.at = getelementptr inbounds i8, ptr %right, i64 %at\n"
            << "  %a = load i8, ptr %left.at, align 1\n"
            << "  %b = load i8, ptr %right.at, align 1\n"
            << "  %same = icmp eq i8 %a, %b\n"
            << "  br i1 %same, label %check, label %differ\n"
            << "check:\n"
            << "  %ended = icmp eq i8 %a, 0\n"
            << "  br i1 %ended, label %equal, label %step\n"
            << "step:\n"
            << "  %next = add i64 %at, 1\n"
            << "  br label %loop\n"
            << "equal:\n"
            << "  ret i32 0\n"
            << "differ:\n"
            << "  %less = icmp ult i8 %a, %b\n"
            << "  %order = select i1 %less, i32 -1, i32 1\n"
            << "  ret i32 %order\n"
            << "}\n\n";
    out << runtimeFunctions() << "\n";
    out << commandRuntime() << "\n";
    out << workerRuntime() << "\n";
    out << "define internal i64 @kith_os_run(ptr %command) {\n"
        << "entry:\n";
    if (portableTarget())
        out << "  %code = call i64 @kith_start_command(ptr %command, i32 1, i32 0)\n";
    else
        out << "  %open = call ptr @kith_string_concat(ptr @kith_shell_open, ptr %command)\n"
            << "  %line = call ptr @kith_string_concat(ptr %open, ptr @kith_shell_close)\n"
            << "  %code = call i64 @kith_start_command(ptr %line, i32 1, i32 0)\n";
    out << "  ret i64 %code\n"
        << "}\n\n"
        << byteConstant("@kith_shell_open", "cmd.exe /d /s /c \"")
        << byteConstant("@kith_shell_close", "\"")
        << "define internal void @kith_index_fail(ptr %place, i64 %index, i64 %length) "
           "cold noinline noreturn {\n"
        << "entry:\n"
        << "  %position = call ptr @kith_string_from_int(i64 %index)\n"
        << "  %count = call ptr @kith_string_from_int(i64 %length)\n"
        << "  %a = call ptr @kith_string_concat(ptr %place, ptr @kith_index_text_a)\n"
        << "  %b = call ptr @kith_string_concat(ptr %a, ptr %position)\n"
        << "  %c = call ptr @kith_string_concat(ptr %b, ptr @kith_index_text_b)\n"
        << "  %d = call ptr @kith_string_concat(ptr %c, ptr %count)\n"
        << "  %e = call ptr @kith_string_concat(ptr %d, ptr @kith_index_text_c)\n"
        << "  call void @kith_fail(ptr %e)\n"
        << "  unreachable\n"
        << "}\n\n"
        << "define internal void @kith_divide_fail(ptr %place) cold noinline noreturn {\n"
        << "entry:\n"
        << "  %text = call ptr @kith_string_concat(ptr %place, ptr @kith_divide_text)\n"
        << "  call void @kith_fail(ptr %text)\n"
        << "  unreachable\n"
        << "}\n\n"
        << byteConstant("@kith_divide_text", ": error: division by zero\n"
                        "  help: Check the divisor before dividing, such as if divisor != 0.\n")
        << byteConstant("@kith_index_text_a", ": error: list position ")
        << byteConstant("@kith_index_text_b", " is outside the list of length ")
        << byteConstant("@kith_index_text_c", "\n"
                        "  help: Check the position against .length before using it.\n")
        << "define internal void @kith_char_index_fail(ptr %place, i64 %index, i64 %length) "
           "cold noinline noreturn {\n"
        << "entry:\n"
        << "  %position = call ptr @kith_string_from_int(i64 %index)\n"
        << "  %count = call ptr @kith_string_from_int(i64 %length)\n"
        << "  %a = call ptr @kith_string_concat(ptr %place, ptr @kith_char_index_text_a)\n"
        << "  %b = call ptr @kith_string_concat(ptr %a, ptr %position)\n"
        << "  %c = call ptr @kith_string_concat(ptr %b, ptr @kith_char_index_text_b)\n"
        << "  %d = call ptr @kith_string_concat(ptr %c, ptr %count)\n"
        << "  %e = call ptr @kith_string_concat(ptr %d, ptr @kith_char_index_text_c)\n"
        << "  call void @kith_fail(ptr %e)\n"
        << "  unreachable\n"
        << "}\n\n"
        << byteConstant("@kith_char_index_text_a", ": error: text position ")
        << byteConstant("@kith_char_index_text_b", " is outside the text of length ")
        << byteConstant("@kith_char_index_text_c", "\n"
                        "  help: Check the position against .length before using it.\n")
        << "define internal void @kith_fail(ptr %text) {\n"
        << "entry:\n"
        << "  %context = call ptr @kith_worker_context()\n"
        << "  %outside = icmp eq ptr %context, null\n"
        << "  br i1 %outside, label %report, label %ordered\n"
        << "ordered:\n"
        << "  %chunk.slot = getelementptr inbounds i64, ptr %context, i64 5\n"
        << "  %chunk = load i64, ptr %chunk.slot, align 8\n"
        << "  call void @kith_await_turn(i64 %chunk)\n"
        << "  %used.slot = getelementptr inbounds i64, ptr %context, i64 1\n"
        << "  %used = load i64, ptr %used.slot, align 8\n"
        << "  %held = load ptr, ptr %context, align 8\n"
        << "  %silent = icmp eq ptr %held, null\n"
        << "  br i1 %silent, label %report, label %show\n"
        << "show:\n"
        << "  call void @kith_print_held(ptr %held, i64 %used)\n"
        << "  br label %report\n"
        << "report:\n"
        << "  call void @AcquireSRWLockExclusive(ptr @kith_order_lock)\n"
        << "  %length = call i32 @lstrlenA(ptr %text)\n"
        << "  %wide = zext i32 %length to i64\n"
        << "  call void @kith_err_put(ptr %text, i64 %wide)\n"
        << (portableTarget() ? "  call void @exit(i32 1)\n" : "  call void @ExitProcess(i32 1)\n")
        << "  unreachable\n"
        << "}\n\n";
    if (portableTarget())
        out << posixWorkerRuntime() << "\n";
    else
        out << "define internal i32 @kith_release_thread(ptr %thread) {\n"
            << "entry:\n"
            << "  %closed = call i32 @CloseHandle(ptr %thread)\n"
            << "  ret i32 %closed\n"
            << "}\n\n";
    out << byteConstant("@kith_note_head", "note: the together loop at ")
        << byteConstant("@kith_note_middle", " runs serially: ")
        << byteConstant("@kith_note_tail", lineEnding())
        << byteConstant("@kith_note_nested", "it is inside another together loop")
        << byteConstant("@kith_note_single", "it has only one round")
        << byteConstant("@kith_note_alone", "there is only one worker (one core, or KITH_WORKERS=1)")
        << byteConstant("@kith_note_short", "its rounds are too short to gain anything")
        << byteConstant("@kith_note_probe", "the first round was so short that workers would not pay off")
        << byteConstant("@kith_timer_ms_suffix", std::string(" ms") + lineEnding())
        << byteConstant("@kith_timer_s_suffix", std::string(" s") + lineEnding())
        << byteConstant("@kith_timer_ns_suffix", std::string(" ns") + lineEnding())
        << byteConstant("@kith_reply_head", "HTTP/1.0 200 OK\r\nContent-Length: ")
        << byteConstant("@kith_reply_tail", "\r\nConnection: close\r\n\r\n")
        << byteConstant("@kith_listen_fail_head", "error: cannot listen on port ")
        << byteConstant("@kith_listen_fail_tail", std::string(" (another program is using it, or it is not allowed)") + lineEnding())
        << "\n";
    out << "define internal void @kith_exit(i32 %code) noreturn {\n"
        << "entry:\n"
        << "  call void @kith_out_flush()\n"
        << (portableTarget() ? "  call void @exit(i32 %code)\n"
                             : "  call void @ExitProcess(i32 %code)\n")
        << "  unreachable\n"
        << "}\n\n";
    out << "define internal ptr @kith_addrinfo_address(ptr %info) {\n"
        << "entry:\n"
        << "  %field = getelementptr inbounds i8, ptr %info, i64 "
        << (portableTarget() ? 24 : 32) << "\n"
        << "  %address = load ptr, ptr %field, align 8\n"
        << "  ret ptr %address\n"
        << "}\n\n";
    out << mathRuntime() << "\n";
    if (processModuleActive_) out << processRuntime() << "\n";
    if (drawModuleActive_)
        out << drawRuntime() << (portableTarget() ? posixDrawRuntime() : windowsDrawRuntime()) << "\n";
    out << (portableTarget() ? "define i32 @main(i32 %argc, ptr %argv) {\n"
                             : "define void @kith_start() {\n")
        << "entry:\n"
        << (portableTarget() ? "  call void @kith_init_args(i32 %argc, ptr %argv)\n"
                             : "  call void @kith_init_args()\n")
        << "  %exit.code.i64 = call i64 @kith_fn_main()\n"
        << "  %exit.code = trunc i64 %exit.code.i64 to i32\n"
        << "  call void @kith_out_flush()\n";
    out << (portableTarget()
        ? "  call void @exit(i32 %exit.code)\n"
        : "  call void @ExitProcess(i32 %exit.code)\n");
    out << "  unreachable\n"
        << "}\n\n"
        << functions_.str()
        << "!0 = !{!\"kith\"}\n"
        << "!1 = !{!\"list header\", !0, i64 0}\n"
        << "!2 = !{!1, !1, i64 0}\n"
        << "!3 = !{!\"list item\", !0, i64 0}\n"
        << "!4 = !{!3, !3, i64 0}\n"
        << "!5 = !{!\"struct field\", !0, i64 0}\n"
        << "!6 = !{!5, !5, i64 0}\n";
    if (mode == EmitMode::Runtime) return visibleRuntime(withAttempts(out.str(), true));
    if (functions_.str().find("@kith_attempt_run(") != std::string::npos)
        return withAttempts(out.str(), true);
    return out.str();
}

std::string LlvmEmitter::llvmType(ValueType type) const {
    switch (type) {
        case ValueType::Float: return "double";
        case ValueType::String:
        case ValueType::Pointer:
        case ValueType::Array:
        case ValueType::Map:
        case ValueType::Struct: return "ptr";
        case ValueType::Unknown:
        case ValueType::Integer: return "i64";
    }
    return "i64";
}

std::string LlvmEmitter::slotPointer(int slot) const {
    const auto index = static_cast<std::size_t>(slot);
    if (index < currentFunction_->slotGlobal.size() && currentFunction_->slotGlobal[index])
        return "@kith_global_" + currentFunction_->slotNames[index];
    return "%slot." + std::to_string(slot);
}

std::string LlvmEmitter::newValue() {
    return "%v" + std::to_string(nextValue_++);
}

std::string LlvmEmitter::newLabel(const std::string& prefix) {
    return prefix + "." + std::to_string(nextLabel_++);
}

std::string LlvmEmitter::newAlloca(const std::string& type, const std::string& prefix) {
    const std::string name = "%" + prefix + "." + std::to_string(nextAlloca_++);
    allocas_ << "  " << name << " = alloca " << type << ", align 8\n";
    return name;
}

void LlvmEmitter::branchTo(const std::string& label) {
    if (!terminated_) {
        body_ << "  br label %" << label << "\n";
        terminated_ = true;
    }
}

std::string LlvmEmitter::addString(const std::string& text) {
    const auto found = stringLabels_.find(text);
    if (found != stringLabels_.end()) return found->second;

    const std::string label = "@kith_str_" + std::to_string(nextString_++);
    stringDefinitions_.push_back(byteConstant(label, text));
    stringLabels_.emplace(text, label);
    return label;
}

std::string LlvmEmitter::stringPointer(const std::string& text) {
    const std::string label = addString(text);
    return "getelementptr inbounds ([" + std::to_string(text.size() + 1) +
        " x i8], ptr " + label + ", i64 0, i64 0)";
}

LlvmEmitter::Value LlvmEmitter::castValue(Value value, ValueType target) {
    if (value.type == target || llvmType(value.type) == llvmType(target)) {
        value.type = target;
        return value;
    }
    const std::string converted = newValue();
    if (target == ValueType::Float && value.type == ValueType::Integer) {
        body_ << "  " << converted << " = sitofp i64 " << value.operand << " to double\n";
    } else if (target == ValueType::Integer && value.type == ValueType::Float) {
        body_ << "  " << converted << " = fptosi double " << value.operand << " to i64\n";
    } else if ((target == ValueType::Pointer || target == ValueType::String ||
                target == ValueType::Array || target == ValueType::Struct) &&
               value.type == ValueType::Integer) {
        body_ << "  " << converted << " = inttoptr i64 " << value.operand << " to ptr\n";
    } else if (target == ValueType::Integer &&
               (value.type == ValueType::Pointer || value.type == ValueType::String ||
                value.type == ValueType::Array || value.type == ValueType::Struct)) {
        body_ << "  " << converted << " = ptrtoint ptr " << value.operand << " to i64\n";
    } else if ((target == ValueType::Pointer || target == ValueType::Array ||
                target == ValueType::Struct) &&
               (value.type == ValueType::Pointer || value.type == ValueType::Array ||
                value.type == ValueType::Struct)) {
        value.type = target;
        return value;
    } else {
        error_ = "Unsupported LLVM type conversion in the current AST.";
        return {"0", target};
    }
    return {converted, target};
}

void LlvmEmitter::emitFunction(const Function& function) {
    currentFunction_ = &function;
    allocas_.str(""); allocas_.clear();
    body_.str(""); body_.clear();
    nextValue_ = 0;
    nextLabel_ = 0;
    nextAlloca_ = 0;
    terminated_ = false;

    for (std::size_t i = 0; i < function.slotNames.size(); ++i) {
        if (i < function.slotGlobal.size() && function.slotGlobal[i]) continue;
        const ValueType slotType = i < function.slotTypes.size()
            ? function.slotTypes[i].kind : ValueType::Integer;
        allocas_ << "  %slot." << i << " = alloca " << llvmType(slotType) << ", align 8\n";
    }

    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        const auto slot = function.slots.find(function.parameters[i]);
        if (slot == function.slots.end()) continue;
        const ValueType type = i < function.parameterTypes.size()
            ? function.parameterTypes[i].kind : ValueType::Integer;
        body_ << "  store " << llvmType(type) << " %arg" << i
              << ", ptr " << slotPointer(slot->second) << ", align 8\n";
    }

    const bool implicitReturn = function.name != "main" &&
        !function.body.empty() &&
        function.body.back()->kind == Stmt::Kind::Expression &&
        function.body.back()->expression;
    if (implicitReturn) {
        for (std::size_t i = 0; i + 1 < function.body.size() && !terminated_; ++i)
            emitStatement(*function.body[i]);
        if (!terminated_) {
            Value result = emitExpression(*function.body.back()->expression);
            result = castValue(result, function.returnType);
            body_ << "  ret " << llvmType(function.returnType) << " "
                  << result.operand << "\n";
            terminated_ = true;
        }
    } else {
        emitStatements(function.body);
        if (!terminated_) {
            const ValueType type = function.name == "main"
                ? ValueType::Integer : function.returnType.kind;
            const std::string zero = type == ValueType::Float ? "0.000000e+00"
                : (type == ValueType::Pointer || type == ValueType::String ||
                   type == ValueType::Array || type == ValueType::Struct ? "null" : "0");
            body_ << "  ret " << llvmType(type) << " " << zero << "\n";
            terminated_ = true;
        }
    }

    std::ostringstream signature;
    const ValueType returnType = function.name == "main"
        ? ValueType::Integer : function.returnType.kind;
    signature << "define internal " << llvmType(returnType) << " "
              << functionSymbol(function.name) << "(";
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        if (i) signature << ", ";
        const ValueType type = i < function.parameterTypes.size()
            ? function.parameterTypes[i].kind : ValueType::Integer;
        signature << llvmType(type) << " %arg" << i;
    }
    signature << ") nounwind {\nentry:\n" << allocas_.str() << body_.str() << "}\n\n";
    functions_ << signature.str();
}

std::string LlvmEmitter::divide(const Value& left, const Value& right, bool quotient,
                                const SourcePos& pos) {
    const char* operation = quotient ? "sdiv" : "srem";
    char* end = nullptr;
    const long long divisor = std::strtoll(right.operand.c_str(), &end, 10);
    const bool constant = !right.operand.empty() && end && *end == '\0';
    const std::string result = newValue();
    if (constant && divisor != 0 && divisor != -1) {
        body_ << "  " << result << " = " << operation << " i64 " << left.operand << ", "
              << right.operand << "\n";
        return result;
    }
    const std::string shifted = newValue();
    const std::string rare = newValue();
    const std::string zero = newValue();
    const std::string plain = newValue();
    const std::string flipped = newValue();
    const std::string fast = newLabel("divide.fast");
    const std::string odd = newLabel("divide.rare");
    const std::string bad = newLabel("divide.bad");
    const std::string negative = newLabel("divide.negative");
    const std::string done = newLabel("divide.done");
    body_ << "  " << shifted << " = add i64 " << right.operand << ", 1\n"
          << "  " << rare << " = icmp ule i64 " << shifted << ", 1\n"
          << "  br i1 " << rare << ", label %" << odd << ", label %" << fast << "\n"
          << fast << ":\n"
          << "  " << plain << " = " << operation << " i64 " << left.operand << ", "
          << right.operand << "\n"
          << "  br label %" << done << "\n"
          << odd << ":\n"
          << "  " << zero << " = icmp eq i64 " << right.operand << ", 0\n"
          << "  br i1 " << zero << ", label %" << bad << ", label %" << negative << "\n"
          << bad << ":\n"
          << "  call void @kith_divide_fail(ptr " << stringPointer(placeName(pos)) << ")\n"
          << "  unreachable\n"
          << negative << ":\n";
    if (quotient) body_ << "  " << flipped << " = sub i64 0, " << left.operand << "\n";
    body_ << "  br label %" << done << "\n"
          << done << ":\n"
          << "  " << result << " = phi i64 [ " << plain << ", %" << fast << " ], [ "
          << (quotient ? flipped : std::string("0")) << ", %" << negative << " ]\n";
    return result;
}

std::string LlvmEmitter::listSlot(const Value& list, const Value& index, const SourcePos& pos) {
    const std::string length = newValue();
    const std::string inside = newValue();
    const std::string good = newLabel("index.ok");
    const std::string bad = newLabel("index.bad");
    body_ << "  " << length << " = load i64, ptr " << list.operand << ", align 8, !tbaa !2\n"
          << "  " << inside << " = icmp ult i64 " << index.operand << ", " << length << "\n"
          << "  br i1 " << inside << ", label %" << good << ", label %" << bad << "\n"
          << bad << ":\n"
          << "  call void @kith_index_fail(ptr " << stringPointer(placeName(pos)) << ", i64 "
          << index.operand << ", i64 " << length << ")\n"
          << "  unreachable\n"
          << good << ":\n";
    const std::string itemsSlot = newValue();
    const std::string items = newValue();
    const std::string slot = newValue();
    body_ << "  " << itemsSlot << " = getelementptr inbounds i64, ptr " << list.operand
          << ", i64 1\n"
          << "  " << items << " = load ptr, ptr " << itemsSlot << ", align 8, !tbaa !2\n"
          << "  " << slot << " = getelementptr inbounds i64, ptr " << items << ", i64 "
          << index.operand << "\n";
    return slot;
}

void LlvmEmitter::emitStatements(const std::vector<StmtPtr>& statements) {
    for (const auto& statement : statements) {
        if (terminated_) break;
        emitStatement(*statement);
    }
}

void LlvmEmitter::emitStatement(const Stmt& statement) {
    if (terminated_) return;
    switch (statement.kind) {
        case Stmt::Kind::Assign: {
            if (statement.target && statement.target->kind == Expr::Kind::Index) {
                Value value = emitExpression(*statement.expression);
                ValueType elementType = statement.target->type == ValueType::Unknown
                    ? ValueType::Integer : statement.target->type.kind;
                value = castValue(value, elementType);
                std::string bits = value.operand;
                if (elementType == ValueType::Float) {
                    bits = newValue();
                    body_ << "  " << bits << " = bitcast double " << value.operand << " to i64\n";
                } else if (elementType == ValueType::String || elementType == ValueType::Pointer ||
                           elementType == ValueType::Array || elementType == ValueType::Struct) {
                    bits = castValue(value, ValueType::Integer).operand;
                } else {
                    bits = castValue(value, ValueType::Integer).operand;
                }
                Value array = castValue(emitExpression(*statement.target->left), ValueType::Array);
                Value index = castValue(emitExpression(*statement.target->right), ValueType::Integer);
                const std::string slot = listSlot(array, index, statement.target->pos);
                body_ << "  store i64 " << bits << ", ptr " << slot << ", align 8, !tbaa !4\n";
                break;
            }
            if (statement.target) {
                Value value = emitExpression(*statement.expression);
                ValueType fieldType = statement.target->type == ValueType::Unknown
                    ? ValueType::Integer : statement.target->type.kind;
                value = castValue(value, fieldType);
                std::string bits = value.operand;
                if (fieldType == ValueType::Float) {
                    bits = newValue();
                    body_ << "  " << bits << " = bitcast double " << value.operand << " to i64\n";
                } else if (fieldType == ValueType::String || fieldType == ValueType::Pointer ||
                           fieldType == ValueType::Array || fieldType == ValueType::Struct) {
                    bits = castValue(value, ValueType::Integer).operand;
                } else {
                    bits = castValue(value, ValueType::Integer).operand;
                }
                Value base = castValue(emitExpression(*statement.target->left), ValueType::Struct);
                const int fieldIndex = statement.target->fieldIndex >= 0
                    ? statement.target->fieldIndex : 0;
                const std::string slot = newValue();
                body_ << "  " << slot << " = getelementptr inbounds i64, ptr " << base.operand
                      << ", i64 " << fieldIndex << "\n"
                      << "  store i64 " << bits << ", ptr " << slot
                      << ", align 8, !tbaa !6\n";
                break;
            }
            const auto slot = currentFunction_->slots.find(statement.name);
            if (slot == currentFunction_->slots.end()) {
                error_ = "LLVM backend: missing local slot for '" + statement.name + "'.";
                return;
            }
            const std::size_t index = static_cast<std::size_t>(slot->second);
            const ValueType target = index < currentFunction_->slotTypes.size()
                ? currentFunction_->slotTypes[index].kind : ValueType::Integer;
            Value value = castValue(emitExpression(*statement.expression), target);
            body_ << "  store " << llvmType(target) << " " << value.operand
                  << ", ptr " << slotPointer(slot->second) << ", align 8\n";
            break;
        }
        case Stmt::Kind::Expression:
            (void)emitExpression(*statement.expression);
            break;
        case Stmt::Kind::Return: {
            const ValueType returnType = currentFunction_->name == "main"
                ? ValueType::Integer : currentFunction_->returnType.kind;
            Value value = statement.expression
                ? castValue(emitExpression(*statement.expression), returnType)
                : Value{returnType == ValueType::Float ? "0.000000e+00"
                    : (returnType == ValueType::Pointer || returnType == ValueType::String ? "null" : "0"),
                    returnType};
            if (!terminated_) {
                body_ << "  ret " << llvmType(returnType) << " " << value.operand << "\n";
                terminated_ = true;
            }
            break;
        }
        case Stmt::Kind::Break:
            if (!loopStack_.empty()) branchTo(loopStack_.back().breakLabel);
            break;
        case Stmt::Kind::Continue:
            if (!loopStack_.empty()) branchTo(loopStack_.back().continueLabel);
            break;
        case Stmt::Kind::While: {
            const std::string conditionLabel = newLabel("while.cond");
            const std::string bodyLabel = newLabel("while.body");
            const std::string doneLabel = newLabel("while.done");
            loopStack_.push_back({conditionLabel, doneLabel});
            branchTo(conditionLabel);
            body_ << conditionLabel << ":\n";
            terminated_ = false;
            Value conditionValue = emitExpression(*statement.expression);
            std::string condition;
            if (conditionValue.type == ValueType::Float) {
                condition = newValue();
                body_ << "  " << condition << " = fcmp une double "
                      << conditionValue.operand << ", 0.000000e+00\n";
            } else if (conditionValue.type == ValueType::Pointer ||
                       conditionValue.type == ValueType::String ||
                       conditionValue.type == ValueType::Array) {
                condition = newValue();
                body_ << "  " << condition << " = icmp ne ptr "
                      << conditionValue.operand << ", null\n";
            } else {
                condition = newValue();
                body_ << "  " << condition << " = icmp ne i64 "
                      << conditionValue.operand << ", 0\n";
            }
            body_ << "  br i1 " << condition << ", label %" << bodyLabel
                  << ", label %" << doneLabel << "\n";
            terminated_ = true;
            body_ << bodyLabel << ":\n";
            terminated_ = false;
            emitStatements(statement.body);
            if (!terminated_) branchTo(conditionLabel);
            body_ << doneLabel << ":\n";
            terminated_ = false;
            loopStack_.pop_back();
            break;
        }
        case Stmt::Kind::For: {
            if (statement.initializer)
                emitStatement(*statement.initializer);
            const std::string conditionLabel = newLabel("for.cond");
            const std::string bodyLabel = newLabel("for.body");
            const std::string continueLabel = newLabel("for.continue");
            const std::string doneLabel = newLabel("for.done");
            loopStack_.push_back({continueLabel, doneLabel});
            branchTo(conditionLabel);
            body_ << conditionLabel << ":\n";
            terminated_ = false;
            if (statement.expression) {
                Value conditionValue = emitExpression(*statement.expression);
                std::string condition;
                if (conditionValue.type == ValueType::Float) {
                    condition = newValue();
                    body_ << "  " << condition << " = fcmp une double "
                          << conditionValue.operand << ", 0.000000e+00\n";
                } else if (conditionValue.type == ValueType::Pointer ||
                           conditionValue.type == ValueType::String ||
                           conditionValue.type == ValueType::Array) {
                    condition = newValue();
                    body_ << "  " << condition << " = icmp ne ptr "
                          << conditionValue.operand << ", null\n";
                } else {
                    condition = newValue();
                    body_ << "  " << condition << " = icmp ne i64 "
                          << conditionValue.operand << ", 0\n";
                }
                body_ << "  br i1 " << condition << ", label %" << bodyLabel
                      << ", label %" << doneLabel << "\n";
                terminated_ = true;
            } else {
                branchTo(bodyLabel);
            }
            body_ << bodyLabel << ":\n";
            terminated_ = false;
            emitStatements(statement.body);
            if (!terminated_) branchTo(continueLabel);
            body_ << continueLabel << ":\n";
            terminated_ = false;
            if (statement.step)
                emitStatement(*statement.step);
            if (!terminated_) branchTo(conditionLabel);
            body_ << doneLabel << ":\n";
            terminated_ = false;
            loopStack_.pop_back();
            break;
        }
        case Stmt::Kind::Repeat: {
            const std::string counter = newAlloca("i64", "loop.counter");
            Value count = castValue(emitExpression(*statement.expression), ValueType::Integer);
            body_ << "  store i64 " << count.operand << ", ptr " << counter << ", align 8\n";
            const std::string conditionLabel = newLabel("repeat.cond");
            const std::string bodyLabel = newLabel("repeat.body");
            const std::string continueLabel = newLabel("repeat.continue");
            const std::string doneLabel = newLabel("repeat.done");
            loopStack_.push_back({continueLabel, doneLabel});
            branchTo(conditionLabel);
            body_ << conditionLabel << ":\n";
            terminated_ = false;
            const std::string currentCount = newValue();
            const std::string condition = newValue();
            body_ << "  " << currentCount << " = load i64, ptr " << counter << ", align 8\n"
                  << "  " << condition << " = icmp sgt i64 " << currentCount << ", 0\n"
                  << "  br i1 " << condition << ", label %" << bodyLabel
                  << ", label %" << doneLabel << "\n";
            terminated_ = true;
            body_ << bodyLabel << ":\n";
            terminated_ = false;
            emitStatements(statement.body);
            if (!terminated_) branchTo(continueLabel);
            body_ << continueLabel << ":\n";
            terminated_ = false;
            {
                const std::string loopValue = newValue();
                const std::string decremented = newValue();
                body_ << "  " << loopValue << " = load i64, ptr " << counter << ", align 8\n"
                      << "  " << decremented << " = sub i64 " << loopValue << ", 1\n"
                      << "  store i64 " << decremented << ", ptr " << counter << ", align 8\n";
                branchTo(conditionLabel);
            }
            body_ << doneLabel << ":\n";
            terminated_ = false;
            loopStack_.pop_back();
            break;
        }
        case Stmt::Kind::Block:
            emitStatements(statement.body);
            break;
        case Stmt::Kind::If: {
            const std::string mergeLabel = newLabel("if.end");
            for (std::size_t i = 0; i < statement.branches.size(); ++i) {
                const auto& branch = statement.branches[i];
                Value conditionValue = emitExpression(*branch.condition);
                std::string condition;
                if (conditionValue.type == ValueType::Float) {
                    condition = newValue();
                    body_ << "  " << condition << " = fcmp une double "
                          << conditionValue.operand << ", 0.000000e+00\n";
                } else if (conditionValue.type == ValueType::Pointer ||
                           conditionValue.type == ValueType::String) {
                    condition = newValue();
                    body_ << "  " << condition << " = icmp ne ptr "
                          << conditionValue.operand << ", null\n";
                } else {
                    condition = newValue();
                    body_ << "  " << condition << " = icmp ne i64 "
                          << conditionValue.operand << ", 0\n";
                }
                const std::string thenLabel = newLabel("if.then");
                const std::string nextLabel = newLabel("if.next");
                body_ << "  br i1 " << condition << ", label %" << thenLabel
                      << ", label %" << nextLabel << "\n";
                terminated_ = true;
                body_ << thenLabel << ":\n";
                terminated_ = false;
                emitStatements(branch.body);
                if (!terminated_) branchTo(mergeLabel);
                body_ << nextLabel << ":\n";
                terminated_ = false;
            }
            emitStatements(statement.elseBody);
            if (!terminated_) branchTo(mergeLabel);
            body_ << mergeLabel << ":\n";
            terminated_ = false;
            break;
        }
    }
}

LlvmEmitter::Value LlvmEmitter::emitExpression(const Expr& expression) {
    switch (expression.kind) {
        case Expr::Kind::Integer:
            return {std::to_string(expression.integer), ValueType::Integer};
        case Expr::Kind::Float:
            return {doubleConstant(expression.floating), ValueType::Float};
        case Expr::Kind::String: {
            const bool interpolated = std::any_of(expression.stringParts.begin(),
                expression.stringParts.end(), [](const StringPart& part) {
                    return static_cast<bool>(part.expression);
                });
            if (!interpolated && expression.stringParts.size() == 1)
                return {stringPointer(expression.stringParts.front().text), ValueType::String};
            if (interpolated) return emitStringValue(expression);
            return {stringPointer(""), ValueType::String};
        }
        case Expr::Kind::Name: {
            const auto found = currentFunction_->slots.find(expression.text);
            if (found == currentFunction_->slots.end()) {
                error_ = "LLVM backend: unknown local '" + expression.text + "'.";
                return {"0", ValueType::Integer};
            }
            const std::size_t index = static_cast<std::size_t>(found->second);
            const ValueType type = index < currentFunction_->slotTypes.size()
                ? currentFunction_->slotTypes[index].kind : ValueType::Integer;
            const std::string value = newValue();
            body_ << "  " << value << " = load " << llvmType(type)
                  << ", ptr " << slotPointer(found->second) << ", align 8\n";
            return {value, type};
        }
        case Expr::Kind::Unary: {
            Value operand = emitExpression(*expression.left);
            const std::string result = newValue();
            if (expression.text == "-") {
                if (operand.type == ValueType::Float)
                    body_ << "  " << result << " = fneg double " << operand.operand << "\n";
                else
                    body_ << "  " << result << " = sub i64 0, " << operand.operand << "\n";
                return {result, operand.type};
            }
            if (expression.text == "~") {
                operand = castValue(operand, ValueType::Integer);
                body_ << "  " << result << " = xor i64 " << operand.operand << ", -1\n";
                return {result, ValueType::Integer};
            }
            if (expression.text == "!") {
                const std::string condition = newValue();
                if (operand.type == ValueType::Float) {
                    body_ << "  " << condition << " = fcmp oeq double "
                          << operand.operand << ", 0.000000e+00\n";
                } else if (operand.type == ValueType::Pointer || operand.type == ValueType::String) {
                    body_ << "  " << condition << " = icmp eq ptr "
                          << operand.operand << ", null\n";
                } else {
                    body_ << "  " << condition << " = icmp eq i64 " << operand.operand << ", 0\n";
                }
                body_ << "  " << result << " = zext i1 " << condition << " to i64\n";
                return {result, ValueType::Integer};
            }
            error_ = "LLVM backend: unsupported unary operator '" + expression.text + "'.";
            return {"0", ValueType::Integer};
        }
        case Expr::Kind::Binary: {
            if (expression.text == "&&" || expression.text == "||") {
                const bool isAnd = expression.text == "&&";
                const std::string rhsLabel = newLabel(isAnd ? "and.rhs" : "or.rhs");
                const std::string shortLabel = newLabel(isAnd ? "and.false" : "or.true");
                const std::string mergeLabel = newLabel(isAnd ? "and.merge" : "or.merge");
                Value left = emitExpression(*expression.left);
                std::string leftCond;
                if (left.type == ValueType::Float) {
                    leftCond = newValue();
                    body_ << "  " << leftCond << " = fcmp une double "
                          << left.operand << ", 0.000000e+00\n";
                } else {
                    left = castValue(left, ValueType::Integer);
                    leftCond = newValue();
                    body_ << "  " << leftCond << " = icmp ne i64 " << left.operand << ", 0\n";
                }
                if (isAnd) {
                    body_ << "  br i1 " << leftCond << ", label %" << rhsLabel
                          << ", label %" << shortLabel << "\n";
                } else {
                    body_ << "  br i1 " << leftCond << ", label %" << shortLabel
                          << ", label %" << rhsLabel << "\n";
                }
                terminated_ = true;
                body_ << rhsLabel << ":\n";
                terminated_ = false;
                Value right = emitExpression(*expression.right);
                std::string rightCond;
                if (right.type == ValueType::Float) {
                    rightCond = newValue();
                    body_ << "  " << rightCond << " = fcmp une double "
                          << right.operand << ", 0.000000e+00\n";
                } else {
                    right = castValue(right, ValueType::Integer);
                    rightCond = newValue();
                    body_ << "  " << rightCond << " = icmp ne i64 " << right.operand << ", 0\n";
                }
                const std::string rightBool = newValue();
                body_ << "  " << rightBool << " = zext i1 " << rightCond << " to i64\n";
                const std::string rightEnd = newLabel(isAnd ? "and.end" : "or.end");
                branchTo(rightEnd);
                body_ << rightEnd << ":\n";
                terminated_ = false;
                branchTo(mergeLabel);
                body_ << shortLabel << ":\n";
                terminated_ = false;
                branchTo(mergeLabel);
                body_ << mergeLabel << ":\n";
                terminated_ = false;
                const std::string result = newValue();
                if (isAnd) {
                    body_ << "  " << result << " = phi i64 [ " << rightBool << ", %" << rightEnd
                          << " ], [ 0, %" << shortLabel << " ]\n";
                } else {
                    body_ << "  " << result << " = phi i64 [ 1, %" << shortLabel
                          << " ], [ " << rightBool << ", %" << rightEnd << " ]\n";
                }
                return {result, ValueType::Integer};
            }
            Value left = emitExpression(*expression.left);
            Value right = emitExpression(*expression.right);
            const std::string result = newValue();
            const bool comparison = expression.text == "==" || expression.text == "!=" ||
                expression.text == "<" || expression.text == "<=" ||
                expression.text == ">" || expression.text == ">=";
            if (left.type == ValueType::Float || right.type == ValueType::Float) {
                left = castValue(left, ValueType::Float);
                right = castValue(right, ValueType::Float);
                if (comparison) {
                    const char* predicate = "oeq";
                    if (expression.text == "==") predicate = "oeq";
                    else if (expression.text == "!=") predicate = "une";
                    else if (expression.text == "<") predicate = "olt";
                    else if (expression.text == "<=") predicate = "ole";
                    else if (expression.text == ">") predicate = "ogt";
                    else if (expression.text == ">=") predicate = "oge";
                    const std::string cmp = newValue();
                    body_ << "  " << cmp << " = fcmp " << predicate << " double "
                          << left.operand << ", " << right.operand << "\n"
                          << "  " << result << " = zext i1 " << cmp << " to i64\n";
                    return {result, ValueType::Integer};
                }
                const char* operation = nullptr;
                if (expression.text == "+") operation = "fadd";
                else if (expression.text == "-") operation = "fsub";
                else if (expression.text == "*") operation = "fmul";
                else if (expression.text == "/") operation = "fdiv";
                if (!operation) {
                    error_ = "LLVM backend: unsupported floating-point operator '" + expression.text + "'.";
                    return {"0", ValueType::Float};
                }
                body_ << "  " << result << " = " << operation << " double "
                      << left.operand << ", " << right.operand << "\n";
                return {result, ValueType::Float};
            }

            if (left.type == ValueType::Pointer && right.type == ValueType::Integer &&
                (expression.text == "+" || expression.text == "-")) {
                const std::string address = newValue();
                const std::string offset = expression.text == "-" ? newValue() : right.operand;
                if (expression.text == "-")
                    body_ << "  " << offset << " = sub i64 0, " << right.operand << "\n";
                body_ << "  " << address << " = ptrtoint ptr " << left.operand << " to i64\n";
                const std::string sum = newValue();
                body_ << "  " << sum << " = add i64 " << address << ", " << offset << "\n";
                body_ << "  " << result << " = inttoptr i64 " << sum << " to ptr\n";
                return {result, ValueType::Pointer};
            }

            if (left.type == ValueType::Pointer || right.type == ValueType::Pointer) {
                left = castValue(left, ValueType::Pointer);
                right = castValue(right, ValueType::Pointer);
                if (comparison) {
                    const char* predicate = "eq";
                    if (expression.text == "==") predicate = "eq";
                    else if (expression.text == "!=") predicate = "ne";
                    else if (expression.text == "<") predicate = "ult";
                    else if (expression.text == "<=") predicate = "ule";
                    else if (expression.text == ">") predicate = "ugt";
                    else if (expression.text == ">=") predicate = "uge";
                    const std::string cmp = newValue();
                    body_ << "  " << cmp << " = icmp " << predicate << " ptr "
                          << left.operand << ", " << right.operand << "\n"
                          << "  " << result << " = zext i1 " << cmp << " to i64\n";
                    return {result, ValueType::Integer};
                }
            }

            if (left.type == ValueType::String && right.type == ValueType::String && comparison) {
                left = castValue(left, ValueType::String);
                right = castValue(right, ValueType::String);
                const std::string order = newValue();
                body_ << "  " << order << " = call i64 @kith_string_compare(ptr "
                      << left.operand << ", ptr " << right.operand << ")\n";
                const char* predicate = "eq";
                if (expression.text == "==") predicate = "eq";
                else if (expression.text == "!=") predicate = "ne";
                else if (expression.text == "<") predicate = "slt";
                else if (expression.text == "<=") predicate = "sle";
                else if (expression.text == ">") predicate = "sgt";
                else if (expression.text == ">=") predicate = "sge";
                const std::string cmp = newValue();
                body_ << "  " << cmp << " = icmp " << predicate << " i64 "
                      << order << ", 0\n"
                      << "  " << result << " = zext i1 " << cmp << " to i64\n";
                return {result, ValueType::Integer};
            }

            left = castValue(left, ValueType::Integer);
            right = castValue(right, ValueType::Integer);
            if (comparison) {
                const char* predicate = "eq";
                if (expression.text == "==") predicate = "eq";
                else if (expression.text == "!=") predicate = "ne";
                else if (expression.text == "<") predicate = "slt";
                else if (expression.text == "<=") predicate = "sle";
                else if (expression.text == ">") predicate = "sgt";
                else if (expression.text == ">=") predicate = "sge";
                const std::string cmp = newValue();
                body_ << "  " << cmp << " = icmp " << predicate << " i64 "
                      << left.operand << ", " << right.operand << "\n"
                      << "  " << result << " = zext i1 " << cmp << " to i64\n";
                return {result, ValueType::Integer};
            }
            const char* operation = nullptr;
            if (expression.text == "+") operation = "add";
            else if (expression.text == "-") operation = "sub";
            else if (expression.text == "*") operation = "mul";
            else if (expression.text == "/") operation = "sdiv";
            else if (expression.text == "%") operation = "srem";
            else if (expression.text == "&") operation = "and";
            else if (expression.text == "|") operation = "or";
            else if (expression.text == "^") operation = "xor";
            else if (expression.text == "<<" || expression.text == ">>" ||
                     expression.text == ">>>") {
                operation = expression.text == "<<" ? "shl"
                    : expression.text == ">>" ? "ashr" : "lshr";
                const std::string count = newValue();
                body_ << "  " << count << " = and i64 " << right.operand << ", 63\n";
                right.operand = count;
            }
            if (!operation) {
                error_ = "LLVM backend: unsupported integer operator '" + expression.text + "'.";
                return {"0", ValueType::Integer};
            }
            if (expression.text == "/" || expression.text == "%")
                return {divide(left, right, expression.text == "/", expression.pos), ValueType::Integer};
            body_ << "  " << result << " = " << operation << " i64 "
                  << left.operand << ", " << right.operand << "\n";
            return {result, ValueType::Integer};
        }
        case Expr::Kind::Index: {
            if (expression.left->type == ValueType::String) {
                Value text = castValue(emitExpression(*expression.left), ValueType::String);
                Value index = castValue(emitExpression(*expression.right), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_char_at(ptr " << text.operand
                      << ", i64 " << index.operand << ", ptr "
                      << stringPointer(placeName(expression.pos)) << ")\n";
                return {result, ValueType::String};
            }
            Value array = castValue(emitExpression(*expression.left), ValueType::Array);
            Value index = castValue(emitExpression(*expression.right), ValueType::Integer);
            const std::string slot = listSlot(array, index, expression.pos);
            const std::string bits = newValue();
            body_ << "  " << bits << " = load i64, ptr " << slot << ", align 8, !tbaa !4\n";
            if (expression.type == ValueType::Float) {
                const std::string value = newValue();
                body_ << "  " << value << " = bitcast i64 " << bits << " to double\n";
                return {value, ValueType::Float};
            }
            if (expression.type == ValueType::String || expression.type == ValueType::Pointer ||
                expression.type == ValueType::Array || expression.type == ValueType::Struct)
                return {castValue({bits, ValueType::Integer}, expression.type).operand,
                        expression.type};
            return {bits, ValueType::Integer};
        }
        case Expr::Kind::ArrayLiteral: {
            const int count = static_cast<int>(expression.arguments.size());
            const std::string base = newValue();
            body_ << "  " << base << " = call ptr @kith_array_make(i64 " << count
                  << ", i32 0)\n";
            for (int i = 0; i < count; ++i) {
                Value element = emitExpression(*expression.arguments[static_cast<std::size_t>(i)]);
                std::string bits = element.operand;
                if (expression.type.elementType() == ValueType::Float) {
                    element = castValue(element, ValueType::Float);
                    bits = newValue();
                    body_ << "  " << bits << " = bitcast double " << element.operand << " to i64\n";
                } else if (element.type == ValueType::Float) {
                    bits = castValue(element, ValueType::Integer).operand;
                } else if (element.type == ValueType::String || element.type == ValueType::Pointer ||
                           element.type == ValueType::Array) {
                    bits = castValue(element, ValueType::Integer).operand;
                } else {
                    element = castValue(element, ValueType::Integer);
                    bits = element.operand;
                }
                const std::string slot = newValue();
                body_ << "  " << slot << " = getelementptr inbounds i64, ptr " << base
                      << ", i64 " << (i + 3) << "\n"
                      << "  store i64 " << bits << ", ptr " << slot << ", align 8, !tbaa !4\n";
            }
            return {base, ValueType::Array};
        }
        case Expr::Kind::Member: {
            if (expression.text == "length") {
                if (expression.left->type == ValueType::String) {
                    Value text = castValue(emitExpression(*expression.left), ValueType::String);
                    const std::string length32 = newValue();
                    const std::string length = newValue();
                    body_ << "  " << length32 << " = call i32 @lstrlenA(ptr " << text.operand << ")\n"
                          << "  " << length << " = zext i32 " << length32 << " to i64\n";
                    return {length, ValueType::Integer};
                }
                Value array = castValue(emitExpression(*expression.left), ValueType::Array);
                const std::string length = newValue();
                body_ << "  " << length << " = load i64, ptr " << array.operand
                      << ", align 8, !tbaa !2\n";
                return {length, ValueType::Integer};
            }
            if (expression.left->type == ValueType::Struct && expression.fieldIndex >= 0) {
                Value base = castValue(emitExpression(*expression.left), ValueType::Struct);
                const std::string slot = newValue();
                const std::string bits = newValue();
                body_ << "  " << slot << " = getelementptr inbounds i64, ptr " << base.operand
                      << ", i64 " << expression.fieldIndex << "\n"
                      << "  " << bits << " = load i64, ptr " << slot << ", align 8, !tbaa !6\n";
                if (expression.type == ValueType::Float) {
                    const std::string value = newValue();
                    body_ << "  " << value << " = bitcast i64 " << bits << " to double\n";
                    return {value, ValueType::Float};
                }
                if (expression.type == ValueType::String || expression.type == ValueType::Pointer ||
                    expression.type == ValueType::Array || expression.type == ValueType::Struct)
                    return {castValue({bits, ValueType::Integer}, expression.type).operand,
                            expression.type};
                return {bits, ValueType::Integer};
            }
            return {"0", ValueType::Integer};
        }
        case Expr::Kind::Call: {
            const auto& name = expression.text;
            if (structsByName_.count(name)) {
                const auto found = structsByName_.find(name);
                const int count = found == structsByName_.end()
                    ? static_cast<int>(expression.arguments.size())
                    : static_cast<int>(found->second.fields.size());
                const std::string bytes = std::to_string(count * 8);
                const std::string heap = newValue();
                const std::string base = newValue();
                body_ << "  " << heap << " = call ptr @GetProcessHeap()\n"
                      << "  " << base << " = call ptr @HeapAlloc(ptr " << heap
                      << ", i32 8, i64 " << bytes << ")\n";
                for (int i = 0; i < count && i < static_cast<int>(expression.arguments.size()); ++i) {
                    Value element = emitExpression(*expression.arguments[static_cast<std::size_t>(i)]);
                    ValueType fieldType = ValueType::Integer;
                    if (found != structsByName_.end() &&
                        static_cast<std::size_t>(i) < found->second.fieldTypes.size())
                        fieldType = found->second.fieldTypes[static_cast<std::size_t>(i)];
                    std::string bits = element.operand;
                    if (fieldType == ValueType::Float) {
                        element = castValue(element, ValueType::Float);
                        bits = newValue();
                        body_ << "  " << bits << " = bitcast double " << element.operand << " to i64\n";
                    } else if (element.type == ValueType::String || element.type == ValueType::Pointer ||
                               element.type == ValueType::Array || element.type == ValueType::Struct) {
                        bits = castValue(element, ValueType::Integer).operand;
                    } else {
                        element = castValue(element, ValueType::Integer);
                        bits = element.operand;
                    }
                    const std::string slot = newValue();
                    body_ << "  " << slot << " = getelementptr inbounds i64, ptr " << base
                          << ", i64 " << i << "\n"
                          << "  store i64 " << bits << ", ptr " << slot
                          << ", align 8, !tbaa !6\n";
                }
                return {base, ValueType::Struct};
            }
            if (name == "array") {
                Value length = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                std::string fillBits = "0";
                const bool newSlots = expression.arguments.size() >= 2 &&
                    makesNewContainer(*expression.arguments[1]);
                if (expression.arguments.size() >= 2 && !newSlots) {
                    Value fill = emitExpression(*expression.arguments[1]);
                    if (expression.type.elementType() == ValueType::Float || fill.type == ValueType::Float) {
                        fill = castValue(fill, ValueType::Float);
                        fillBits = newValue();
                        body_ << "  " << fillBits << " = bitcast double " << fill.operand
                              << " to i64\n";
                    } else if (fill.type == ValueType::String || fill.type == ValueType::Pointer ||
                               fill.type == ValueType::Array || fill.type == ValueType::Struct) {
                        fillBits = castValue(fill, ValueType::Integer).operand;
                    } else {
                        fillBits = castValue(fill, ValueType::Integer).operand;
                    }
                }
                const std::string clamped = newValue();
                const std::string negative = newValue();
                const std::string base = newValue();
                body_ << "  " << negative << " = icmp slt i64 " << length.operand << ", 0\n"
                      << "  " << clamped << " = select i1 " << negative << ", i64 0, i64 "
                      << length.operand << "\n"
                      << "  " << base << " = call ptr @kith_array_make(i64 " << clamped
                      << ", i32 " << (expression.arguments.size() >= 2 ? 0 : 8) << ")\n";
                if (expression.arguments.size() >= 2) {
                    const std::string loop = newLabel("array.fill");
                    const std::string bodyLabel = newLabel("array.fill.body");
                    const std::string done = newLabel("array.fill.done");
                    const std::string counter = newAlloca("i64", "array.fill.i");
                    body_ << "  store i64 0, ptr " << counter << ", align 8\n";
                    branchTo(loop);
                    body_ << loop << ":\n";
                    terminated_ = false;
                    const std::string i = newValue();
                    const std::string cont = newValue();
                    body_ << "  " << i << " = load i64, ptr " << counter << ", align 8\n"
                          << "  " << cont << " = icmp slt i64 " << i << ", " << clamped << "\n"
                          << "  br i1 " << cont << ", label %" << bodyLabel << ", label %"
                          << done << "\n";
                    terminated_ = true;
                    body_ << bodyLabel << ":\n";
                    terminated_ = false;
                    if (newSlots)
                        fillBits = castValue(emitExpression(*expression.arguments[1]),
                                             ValueType::Integer).operand;
                    const std::string offset = newValue();
                    const std::string slot = newValue();
                    const std::string next = newValue();
                    body_ << "  " << offset << " = add i64 " << i << ", 3\n"
                          << "  " << slot << " = getelementptr inbounds i64, ptr " << base
                          << ", i64 " << offset << "\n"
                          << "  store i64 " << fillBits << ", ptr " << slot
                          << ", align 8, !tbaa !4\n"
                          << "  " << next << " = add i64 " << i << ", 1\n"
                          << "  store i64 " << next << ", ptr " << counter << ", align 8\n";
                    branchTo(loop);
                    body_ << done << ":\n";
                    terminated_ = false;
                }
                return {base, ValueType::Array};
            }
            if ((name == "read" || name == "write") &&
                !expression.arguments.empty() &&
                expression.arguments.front()->type == ValueType::Array) {
                Value array = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value index = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string slot = listSlot(array, index, expression.pos);
                if (name == "read") {
                    const std::string bits = newValue();
                    body_ << "  " << bits << " = load i64, ptr " << slot
                          << ", align 8, !tbaa !4\n";
                    if (expression.type == ValueType::Float) {
                        const std::string value = newValue();
                        body_ << "  " << value << " = bitcast i64 " << bits << " to double\n";
                        return {value, ValueType::Float};
                    }
                    if (expression.type == ValueType::String || expression.type == ValueType::Pointer) {
                        return {castValue({bits, ValueType::Integer}, expression.type).operand,
                                expression.type};
                    }
                    return {bits, ValueType::Integer};
                }
                Value value = emitExpression(*expression.arguments[2]);
                const ValueType elementType = expression.arguments.front()->type.elementType();
                std::string bits = value.operand;
                if (elementType == ValueType::Float) {
                    value = castValue(value, ValueType::Float);
                    bits = newValue();
                    body_ << "  " << bits << " = bitcast double " << value.operand << " to i64\n";
                    body_ << "  store i64 " << bits << ", ptr " << slot
                          << ", align 8, !tbaa !4\n";
                    return {value.operand, ValueType::Float};
                }
                if (value.type == ValueType::String || value.type == ValueType::Pointer ||
                    value.type == ValueType::Array) {
                    bits = castValue(value, ValueType::Integer).operand;
                } else {
                    value = castValue(value, ValueType::Integer);
                    bits = value.operand;
                }
                body_ << "  store i64 " << bits << ", ptr " << slot << ", align 8, !tbaa !4\n";
                return {bits, ValueType::Integer};
            }
            if (name == "array.push" || name == "array.pop") {
                Value array = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                if (name == "array.push") {
                    Value value = emitExpression(*expression.arguments[1]);
                    const ValueType elementType = expression.arguments.front()->type.elementType();
                    std::string bits = value.operand;
                    if (elementType == ValueType::Float || value.type == ValueType::Float) {
                        value = castValue(value, ValueType::Float);
                        bits = newValue();
                        body_ << "  " << bits << " = bitcast double " << value.operand
                              << " to i64\n";
                    } else if (value.type == ValueType::String || value.type == ValueType::Pointer ||
                               value.type == ValueType::Array || value.type == ValueType::Struct) {
                        bits = castValue(value, ValueType::Integer).operand;
                    } else {
                        value = castValue(value, ValueType::Integer);
                        bits = value.operand;
                    }
                    const std::string result = newValue();
                    body_ << "  " << result << " = call ptr @kith_array_push(ptr "
                          << array.operand << ", i64 " << bits << ")\n";
                    return {result, ValueType::Array};
                }
                const std::string kind = expression.type == ValueType::String ? "1" : "0";
                const std::string result = newValue();
                const std::string bits = newValue();
                body_ << "  " << bits << " = call i64 @kith_array_pop(ptr " << array.operand
                      << ", i64 " << kind << ")\n";
                if (expression.type == ValueType::String || expression.type == ValueType::Pointer ||
                    expression.type == ValueType::Array || expression.type == ValueType::Struct)
                    return {castValue({bits, ValueType::Integer}, expression.type).operand,
                            expression.type};
                if (expression.type == ValueType::Float) {
                    const std::string value = newValue();
                    body_ << "  " << value << " = bitcast i64 " << bits << " to double\n";
                    return {value, ValueType::Float};
                }
                return {bits, ValueType::Integer};
            }
            if (name == "array.concat") {
                Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::Array);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_array_concat(ptr " << left.operand
                      << ", ptr " << right.operand << ")\n";
                return {result, ValueType::Array};
            }
            const BuiltinInfo processCall = resolveProcess(name);
            if (processCall.op != BuiltinOp::None) return emitProcessCall(expression, processCall.op);
            const BuiltinInfo drawCall = resolveDraw(name, expression.arguments.size());
            if (drawCall.op != BuiltinOp::None) return emitDrawCall(expression, drawCall.op);
            if (name == "compiler.black_box") {
                if (expression.arguments.empty()) {
                    error_ = "LLVM backend: compiler.black_box expects one argument.";
                    return {"0", ValueType::Integer};
                }
                Value value = emitExpression(*expression.arguments.front());
                const std::string result = newValue();
                const char* constraints = value.type == ValueType::Float ? "=x,0" : "=r,0";
                body_ << "  " << result << " = call " << llvmType(value.type)
                      << " asm sideeffect \"\", \"" << constraints << "\"("
                      << llvmType(value.type) << " " << value.operand << ")\n";
                return {result, value.type};
            }
            if (name == "time.start") {
                const Expr& unit = *expression.arguments.front();
                const std::int64_t selector = unit.text == "0_ms" ? 1
                    : unit.text == "0_s" ? 2 : 3;
                body_ << "  call void @kith_timer_start(i64 " << selector << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "time.stop") {
                body_ << "  call void @kith_timer_stop()\n";
                return {"0", ValueType::Integer};
            }
            if (name == "process.current_id") {
                const std::string result = newValue();
                body_ << "  " << result << " = call i32 @GetCurrentProcessId()\n";
                const std::string widened = newValue();
                body_ << "  " << widened << " = zext i32 " << result << " to i64\n";
                return {widened, ValueType::Integer};
            }
            if (name == "sys.args_count") {
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_args_count()\n";
                return {result, ValueType::Integer};
            }
            if (name == "sys.args") {
                Value at = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_args_at(i64 " << at.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "time.nanos" || name == "time.micros" ||
                name == "time.ticks" || name == "time.frequency") {
                const std::string result = newValue();
                const char* helper = name == "time.nanos" ? "kith_time_nanos"
                    : name == "time.micros" ? "kith_time_micros"
                    : name == "time.ticks" ? "kith_time_ticks" : "kith_time_frequency";
                body_ << "  " << result << " = call i64 @" << helper << "()\n";
                return {result, ValueType::Integer};
            }
            if (name == "output.line") {
                if (!expression.arguments.empty()) emitOutput(*expression.arguments.front());
                body_ << "  call void @kith_print(ptr " << stringPointer(lineEnding()) << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "output.write") {
                if (!expression.arguments.empty()) emitOutput(*expression.arguments.front());
                return {"0", ValueType::Integer};
            }
            if (name == "output.error") {
                if (!expression.arguments.empty()) emitOutputErr(*expression.arguments.front());
                body_ << "  call void @kith_print_err(ptr " << stringPointer(lineEnding()) << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "file.read") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_file_read(ptr " << path.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "file.write" || name == "file.append") {
                Value path = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value text = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                const char* helper = name == "file.write" ? "kith_file_write" : "kith_file_append";
                body_ << "  call void @kith_shared_enter()\n"
                      << "  " << result << " = call i64 @" << helper << "(ptr " << path.operand
                      << ", ptr " << text.operand << ")\n"
                      << "  call void @kith_shared_leave()\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.exists") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_exists(ptr " << path.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.remove") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_remove(ptr " << path.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.rename") {
                Value from = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value to = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_rename(ptr " << from.operand
                      << ", ptr " << to.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "env.set") {
                Value key = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value val = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_env_set(ptr " << key.operand
                      << ", ptr " << val.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "rand.float") {
                const std::string result = newValue();
                body_ << "  " << result << " = call double @kith_rand_float()\n";
                return {result, ValueType::Float};
            }
            if (name == "env.get") {
                Value key = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_env_get(ptr " << key.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "rand.int") {
                Value lo = castValue(emitExpression(*expression.arguments[0]), ValueType::Integer);
                Value hi = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_rand_int(i64 " << lo.operand
                      << ", i64 " << hi.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "input.line") {
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_input_line()\n";
                return {result, ValueType::String};
            }
            if (name == "string.length") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string length32 = newValue();
                const std::string length = newValue();
                body_ << "  " << length32 << " = call i32 @lstrlenA(ptr " << text.operand << ")\n"
                      << "  " << length << " = zext i32 " << length32 << " to i64\n";
                return {length, ValueType::Integer};
            }
            if (name == "string.compare") {
                Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_string_compare(ptr " << left.operand
                      << ", ptr " << right.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "string.concat") {
                Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_concat(ptr " << left.operand
                      << ", ptr " << right.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.slice") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value start = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                Value length = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_slice(ptr " << text.operand
                      << ", i64 " << start.operand << ", i64 " << length.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.split") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value sep = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_split(ptr " << text.operand
                      << ", ptr " << sep.operand << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "string.join") {
                Value parts = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value sep = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_join(ptr " << parts.operand
                      << ", ptr " << sep.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.trim") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_trim(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.repeat") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value count = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_repeat(ptr " << text.operand
                      << ", i64 " << count.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.find") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value needle = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_string_find(ptr " << text.operand
                      << ", ptr " << needle.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.list") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  call void @kith_shared_enter()\n"
                      << "  " << result << " = call ptr @kith_file_list(ptr " << path.operand
                      << ")\n"
                      << "  call void @kith_shared_leave()\n";
                return {result, ValueType::Array};
            }
            if (name == "file.size") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_size(ptr " << path.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.isdir") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_isdir(ptr " << path.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "memory.info") {
                Value address = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_memory_info(i64 " << address.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "os.output") {
                Value command = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_os_output(ptr " << command.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "os.run") {
                Value command = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_os_run(ptr " << command.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "sys.exec") {
                Value command = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_sys_exec(ptr " << command.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "net.resolve") {
                Value host = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  call void @kith_out_flush()\n";
                body_ << "  " << result << " = call ptr @kith_net_resolve(ptr " << host.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "net.recv" || name == "net.close" || name == "net.listen" ||
                name == "net.accept") {
                Value first = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string result = newValue();
                const std::string helper = name == "net.recv" ? "@kith_net_recv"
                    : name == "net.close" ? "@kith_net_close"
                    : name == "net.listen" ? "@kith_net_listen_or_stop" : "@kith_net_accept";
                if (name == "net.recv" || name == "net.accept")
                    body_ << "  call void @kith_out_flush()\n";
                if (name == "net.recv")
                    body_ << "  " << result << " = call ptr " << helper << "(i64 " << first.operand
                          << ")\n";
                else
                    body_ << "  " << result << " = call i64 " << helper << "(i64 " << first.operand
                          << ")\n";
                return {result, name == "net.recv" ? ValueType::String : ValueType::Integer};
            }
            if (name == "net.connect") {
                Value host = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value port = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  call void @kith_out_flush()\n";
                body_ << "  " << result << " = call i64 @kith_net_connect(ptr "
                      << host.operand << ", i64 " << port.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "net.send" || name == "net.reply") {
                Value handle = castValue(emitExpression(*expression.arguments[0]), ValueType::Integer);
                Value text = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @"
                      << (name == "net.send" ? "kith_net_send" : "kith_net_reply") << "(i64 "
                      << handle.operand << ", ptr " << text.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.lines") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_file_lines(ptr " << path.operand
                      << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "string.chars") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_chars(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "string.encode_hex" || name == "string.decode_hex" ||
                name == "string.lines") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                const std::string helper = name == "string.encode_hex" ? "@kith_string_encode_hex"
                    : name == "string.decode_hex" ? "@kith_string_decode_hex" : "@kith_string_lines";
                if (name == "string.lines") {
                    body_ << "  " << result << " = call ptr " << helper << "(ptr " << text.operand
                          << ")\n";
                    return {result, ValueType::Array};
                }
                body_ << "  " << result << " = call ptr " << helper << "(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "time.date" || name == "time.clock" || name == "sys.hostname") {
                const std::string result = newValue();
                const std::string helper = name == "time.date" ? "@kith_time_date"
                    : name == "time.clock" ? "@kith_time_clock" : "@kith_sys_hostname";
                body_ << "  " << result << " = call ptr " << helper << "()\n";
                return {result, ValueType::String};
            }
            if (name == "sys.open") {
                Value path = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_sys_open(ptr " << path.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "string.encode64" || name == "string.decode64") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                const std::string helper = name == "string.encode64" ? "@kith_string_encode64"
                                                                     : "@kith_string_decode64";
                body_ << "  " << result << " = call ptr " << helper << "(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.hash") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_string_hash(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "sys.cpu" || name == "sys.uptime") {
                const std::string result = newValue();
                if (name == "sys.cpu")
                    body_ << "  " << result << " = call i64 @kith_sys_cpu()\n";
                else
                    body_ << "  " << result << " = call i64 @kith_sys_uptime()\n";
                return {result, ValueType::Integer};
            }
            if (name == "string.starts_with" || name == "string.ends_with") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value part = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                const std::string helper = name == "string.starts_with"
                    ? "@kith_string_starts_with" : "@kith_string_ends_with";
                body_ << "  " << result << " = call i64 " << helper << "(ptr " << text.operand
                      << ", ptr " << part.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "time.now") {
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_time_now()\n";
                return {result, ValueType::Integer};
            }
            if (name == "string.replace") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value old = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                Value part = castValue(emitExpression(*expression.arguments[2]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_replace(ptr " << text.operand
                      << ", ptr " << old.operand << ", ptr " << part.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "array.slice") {
                Value array = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value start = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                Value length = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_array_slice(ptr " << array.operand
                      << ", i64 " << start.operand << ", i64 " << length.operand << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "string.upper" || name == "string.lower") {
                Value text = castValue(emitExpression(*expression.arguments.front()), ValueType::String);
                const std::string result = newValue();
                const std::string helper = name == "string.upper" ? "@kith_string_upper"
                                                                 : "@kith_string_lower";
                body_ << "  " << result << " = call ptr " << helper << "(ptr " << text.operand
                      << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.from_int") {
                Value value = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_from_int(i64 "
                      << value.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.from_float") {
                Value value = castValue(emitExpression(*expression.arguments.front()), ValueType::Float);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_string_from_f64(double "
                      << value.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "string.has") {
                Value text = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value needle = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_string_has(ptr " << text.operand
                      << ", ptr " << needle.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.release") {
                Value text = castValue(emitExpression(*expression.arguments[0]),
                                       ValueType::Pointer);
                body_ << "  call void @kith_text_free(ptr " << text.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "_kith.copy") {
                Value text = castValue(emitExpression(*expression.arguments[0]),
                                       ValueType::Pointer);
                const std::string copy = newValue();
                body_ << "  " << copy << " = call ptr @kith_text_copy(ptr " << text.operand
                      << ")\n";
                return castValue({copy, ValueType::Pointer}, ValueType::Integer);
            }
            if (name == "_kith.keep") {
                const auto slot = static_cast<std::size_t>(
                    currentFunction_->slots.at(expression.arguments[0]->text));
                const ValueType type = currentFunction_->slotTypes[slot].kind;
                Value value = castValue(emitExpression(*expression.arguments[1]), type);
                if (expression.arguments.size() > 2) emitExpression(*expression.arguments[2]);
                body_ << "  store " << llvmType(type) << " " << value.operand << ", ptr "
                      << slotPointer(static_cast<int>(slot)) << ", align 8\n";
                return value;
            }
            if (name == "_kith.bits" || name == "_kith.value") {
                Value value = emitExpression(*expression.arguments[0]);
                const bool toBits = name == "_kith.bits";
                if ((toBits ? value.type : expression.type.kind) != ValueType::Float)
                    return castValue(value, expression.type);
                const std::string result = newValue();
                body_ << "  " << result << (toBits ? " = bitcast double " : " = bitcast i64 ")
                      << value.operand << (toBits ? " to i64\n" : " to double\n");
                return {result, expression.type};
            }
            if (name == "_kith.syscall") {
                std::string arguments;
                for (const auto& argument : expression.arguments) {
                    const Value value = castValue(emitExpression(*argument), ValueType::Integer);
                    arguments += (arguments.empty() ? "i64 " : ", i64 ") + value.operand;
                }
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 (i64, ...) @syscall(" << arguments << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.table")
                return castValue({"@kith_process_records", ValueType::Pointer}, ValueType::Integer);
            if (name == "_kith.bits32" || name == "_kith.value32") {
                const bool toBits = name == "_kith.bits32";
                const Value value = emitExpression(*expression.arguments[0]);
                const std::string narrow = newValue();
                const std::string cast = newValue();
                const std::string result = newValue();
                body_ << "  " << narrow << (toBits ? " = fptrunc double " : " = trunc i64 ")
                      << value.operand << (toBits ? " to float\n" : " to i32\n")
                      << "  " << cast << (toBits ? " = bitcast float " : " = bitcast i32 ")
                      << narrow << (toBits ? " to i32\n" : " to float\n")
                      << "  " << result << (toBits ? " = zext i32 " : " = fpext float ")
                      << cast << (toBits ? " to i64\n" : " to double\n");
                return {result, toBits ? ValueType::Integer : ValueType::Float};
            }
            if (name == "_kith.fail") {
                Value text = emitExpression(*expression.arguments[0]);
                body_ << "  call void @kith_fail(ptr " << text.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "_kith.attempt") {
                Value frame = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_attempt_run(ptr "
                      << functionSymbol(expression.arguments[0]->text) << ", i64 "
                      << frame.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.attempt_word" || name == "_kith.attempt_byte") {
                Value address = castValue(emitExpression(*expression.arguments[0]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_" << name.substr(6) << "(i64 "
                      << address.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.attempt_slot") {
                Value list = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value index = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_attempt_slot(ptr " << list.operand
                      << ", i64 " << index.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.attempt_list") {
                Value list = castValue(emitExpression(*expression.arguments[0]), ValueType::Array);
                Value extra = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_attempt_list(ptr " << list.operand
                      << ", i64 " << extra.operand << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "_kith.attempt_copy" || name == "_kith.attempt_clear" ||
                name == "_kith.attempt_fill") {
                std::string arguments;
                for (std::size_t i = 0; i < expression.arguments.size(); ++i) {
                    const ValueType kind = name == "_kith.attempt_copy" && i < 2
                        ? ValueType::Pointer : (i == 0 ? ValueType::Pointer : ValueType::Integer);
                    const Value value = castValue(emitExpression(*expression.arguments[i]), kind);
                    arguments += std::string(i ? ", " : "") +
                        (kind == ValueType::Pointer ? "ptr " : "i64 ") + value.operand;
                }
                const char* helper = name == "_kith.attempt_copy" ? "@kith_attempt_copy"
                    : name == "_kith.attempt_clear" ? "@kith_attempt_clear" : "@kith_attempt_fill";
                body_ << "  call void " << helper << "(" << arguments << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "_kith.attempt_write_string") {
                Value destination = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value text = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_attempt_write_string(ptr "
                      << destination.operand << ", ptr " << text.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.frame") {
                const std::string frame = newAlloca(
                    "[" + std::to_string(expression.arguments[0]->integer) + " x i64]",
                    "attempt.frame");
                const std::string result = newValue();
                body_ << "  " << result << " = ptrtoint ptr " << frame << " to i64\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.global") {
                const auto slot = currentFunction_->slots.at(expression.arguments[0]->text);
                const std::string result = newValue();
                body_ << "  " << result << " = ptrtoint ptr " << slotPointer(slot) << " to i64\n";
                return {result, ValueType::Integer};
            }
            if (name == "_kith.why") {
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_attempt_why()\n";
                return {result, ValueType::String};
            }
            if (name == "_kith.together_alone") {
                Value frame = castValue(emitExpression(*expression.arguments[1]), ValueType::Struct);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_together_alone(ptr "
                      << functionSymbol(expression.arguments[0]->text) << ", ptr "
                      << frame.operand << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "_kith.together") {
                Value frame = castValue(emitExpression(*expression.arguments[1]), ValueType::Struct);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_together(ptr "
                      << functionSymbol(expression.arguments[0]->text) << ", ptr "
                      << frame.operand << ")\n";
                return {result, ValueType::Array};
            }
            if (name == "int" || name == "_kith.address") {
                Value arg = emitExpression(*expression.arguments.front());
                if (arg.type != ValueType::Float) return castValue(arg, ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @llvm.fptosi.sat.i64.f64(double "
                      << arg.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "float")
                return castValue(emitExpression(*expression.arguments.front()), ValueType::Float);
            if (name == "math.pi" || name == "math.tau" || name == "math.e") {
                const char* global = name == "math.pi" ? "@kith_math_pi"
                    : name == "math.tau" ? "@kith_math_tau" : "@kith_math_e";
                const std::string result = newValue();
                body_ << "  " << result << " = load double, ptr " << global << ", align 8\n";
                return {result, ValueType::Float};
            }
            if (name == "math.abs") {
                Value arg = emitExpression(*expression.arguments.front());
                const std::string result = newValue();
                if (expression.type == ValueType::Float) {
                    arg = castValue(arg, ValueType::Float);
                    body_ << "  " << result << " = call double @kith_math_abs_f64(double "
                          << arg.operand << ")\n";
                    return {result, ValueType::Float};
                }
                arg = castValue(arg, ValueType::Integer);
                body_ << "  " << result << " = call i64 @kith_math_abs_i64(i64 " << arg.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "math.sign") {
                Value arg = emitExpression(*expression.arguments.front());
                const std::string result = newValue();
                if (arg.type == ValueType::Float) {
                    body_ << "  " << result << " = call i64 @kith_math_sign_f64(double "
                          << arg.operand << ")\n";
                } else {
                    arg = castValue(arg, ValueType::Integer);
                    body_ << "  " << result << " = call i64 @kith_math_sign_i64(i64 "
                          << arg.operand << ")\n";
                }
                return {result, ValueType::Integer};
            }
            if (name == "math.min" || name == "math.max") {
                const bool isMin = name == "math.min";
                if (expression.type == ValueType::Float) {
                    Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::Float);
                    Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::Float);
                    const std::string result = newValue();
                    body_ << "  " << result << " = call double @"
                          << (isMin ? "kith_math_min_f64" : "kith_math_max_f64")
                          << "(double " << left.operand << ", double " << right.operand << ")\n";
                    return {result, ValueType::Float};
                }
                Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::Integer);
                Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @"
                      << (isMin ? "kith_math_min_i64" : "kith_math_max_i64")
                      << "(i64 " << left.operand << ", i64 " << right.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "math.clamp") {
                if (expression.type == ValueType::Float) {
                    Value value = castValue(emitExpression(*expression.arguments[0]), ValueType::Float);
                    Value lo = castValue(emitExpression(*expression.arguments[1]), ValueType::Float);
                    Value hi = castValue(emitExpression(*expression.arguments[2]), ValueType::Float);
                    const std::string result = newValue();
                    body_ << "  " << result << " = call double @kith_math_clamp_f64(double "
                          << value.operand << ", double " << lo.operand << ", double "
                          << hi.operand << ")\n";
                    return {result, ValueType::Float};
                }
                Value value = castValue(emitExpression(*expression.arguments[0]), ValueType::Integer);
                Value lo = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                Value hi = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_math_clamp_i64(i64 "
                      << value.operand << ", i64 " << lo.operand << ", i64 " << hi.operand
                      << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "math.sqrt" || name == "math.floor" || name == "math.ceil" ||
                name == "math.round" || name == "math.trunc" || name == "math.fract" ||
                name == "math.sin" || name == "math.cos" || name == "math.tan" ||
                name == "math.asin" || name == "math.acos" || name == "math.atan" ||
                name == "math.log" || name == "math.log2" || name == "math.log10" ||
                name == "math.exp" || name == "math.to_degrees" || name == "math.to_radians") {
                std::string symbol = name;
                for (char& character : symbol)
                    if (character == '.') character = '_';
                Value arg = castValue(emitExpression(*expression.arguments.front()), ValueType::Float);
                const std::string result = newValue();
                body_ << "  " << result << " = call double @kith_" << symbol << "(double "
                      << arg.operand << ")\n";
                return {result, ValueType::Float};
            }
            if (name == "math.atan2" || name == "math.pow" || name == "math.hypot" ||
                name == "math.copy_sign") {
                std::string symbol = name;
                for (char& character : symbol)
                    if (character == '.') character = '_';
                Value left = castValue(emitExpression(*expression.arguments[0]), ValueType::Float);
                Value right = castValue(emitExpression(*expression.arguments[1]), ValueType::Float);
                const std::string result = newValue();
                body_ << "  " << result << " = call double @kith_" << symbol << "(double "
                      << left.operand << ", double " << right.operand << ")\n";
                return {result, ValueType::Float};
            }
            if (name == "math.lerp") {
                Value a = castValue(emitExpression(*expression.arguments[0]), ValueType::Float);
                Value b = castValue(emitExpression(*expression.arguments[1]), ValueType::Float);
                Value t = castValue(emitExpression(*expression.arguments[2]), ValueType::Float);
                const std::string result = newValue();
                body_ << "  " << result << " = call double @kith_math_lerp(double " << a.operand
                      << ", double " << b.operand << ", double " << t.operand << ")\n";
                return {result, ValueType::Float};
            }
            if (name == "sleep") {
                if (expression.arguments.empty()) return {"0", ValueType::Integer};
                Value duration = emitExpression(*expression.arguments.front());
                if (duration.type == ValueType::Float) {
                    const std::string millis = newValue();
                    const std::string rounded = newValue();
                    body_ << "  " << millis << " = fmul double " << duration.operand
                          << ", 0x408F400000000000\n"
                          << "  " << rounded << " = fptosi double " << millis << " to i32\n"
                          << "  call void @kith_out_flush()\n"
                          << "  call void @Sleep(i32 " << rounded << ")\n";
                } else {
                    duration = castValue(duration, ValueType::Integer);
                    const std::string millis = newValue();
                    const std::string truncated = newValue();
                    body_ << "  " << millis << " = mul i64 " << duration.operand << ", 1000\n"
                          << "  " << truncated << " = trunc i64 " << millis << " to i32\n"
                          << "  call void @kith_out_flush()\n"
                          << "  call void @Sleep(i32 " << truncated << ")\n";
                }
                return {"0", ValueType::Integer};
            }
            if (name == "memory.alloc" || name == "memory.allocate") {
                Value bytes = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string heap = newValue();
                const std::string pointer = newValue();
                body_ << "  " << heap << " = call ptr @GetProcessHeap()\n"
                      << "  " << pointer << " = call ptr @HeapAlloc(ptr " << heap
                      << ", i32 0, i64 " << bytes.operand << ")\n";
                return {pointer, ValueType::Pointer};
            }
            if (name == "memory.resize") {
                Value pointer = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                const std::string heap = newValue();
                const std::string resized = newValue();
                body_ << "  " << heap << " = call ptr @GetProcessHeap()\n"
                      << "  " << resized << " = call ptr @HeapReAlloc(ptr " << heap
                      << ", i32 0, ptr " << pointer.operand << ", i64 " << bytes.operand << ")\n";
                return {resized, ValueType::Pointer};
            }
            if ((name == "memory.free" || name == "_kith.free") &&
                expression.arguments.front()->type == ValueType::Array) {
                Value list = castValue(emitExpression(*expression.arguments.front()),
                                       ValueType::Array);
                body_ << "  call void @kith_array_free(ptr " << list.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "memory.free" || name == "_kith.free") {
                Value pointer = castValue(emitExpression(*expression.arguments.front()), ValueType::Pointer);
                const std::string heap = newValue();
                const std::string ignored = newValue();
                body_ << "  " << heap << " = call ptr @GetProcessHeap()\n"
                      << "  " << ignored << " = call i32 @HeapFree(ptr " << heap
                      << ", i32 0, ptr " << pointer.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "memory.read" || name == "memory.read8" || name == "memory.read64") {
                Value pointer = castValue(emitExpression(*expression.arguments.front()), ValueType::Pointer);
                const std::string value = newValue();
                if (name == "memory.read8") {
                    const std::string byte = newValue();
                    body_ << "  " << byte << " = load i8, ptr " << pointer.operand << ", align 1\n"
                          << "  " << value << " = zext i8 " << byte << " to i64\n";
                } else {
                    body_ << "  " << value << " = load i64, ptr " << pointer.operand << ", align 1\n";
                }
                return {value, ValueType::Integer};
            }
            if (name == "memory.read_string") {
                Value pointer = castValue(emitExpression(*expression.arguments.front()), ValueType::Pointer);
                const std::string result = newValue();
                body_ << "  " << result << " = call ptr @kith_read_string(ptr " << pointer.operand << ")\n";
                return {result, ValueType::String};
            }
            if (name == "memory.write" || name == "memory.write8" || name == "memory.write64") {
                Value pointer = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value value = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                if (name == "memory.write8") {
                    const std::string byte = newValue();
                    body_ << "  " << byte << " = trunc i64 " << value.operand << " to i8\n"
                          << "  store i8 " << byte << ", ptr " << pointer.operand << ", align 1\n";
                } else {
                    body_ << "  store i64 " << value.operand << ", ptr "
                          << pointer.operand << ", align 1\n";
                }
                return {"0", ValueType::Integer};
            }
            if (name == "memory.copy") {
                Value destination = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value source = castValue(emitExpression(*expression.arguments[1]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                body_ << "  call void @kith_memcpy(ptr " << destination.operand
                      << ", ptr " << source.operand << ", i64 " << bytes.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "memory.clear") {
                Value destination = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                body_ << "  call void @kith_memset(ptr " << destination.operand
                      << ", i64 " << bytes.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "memory.fill") {
                Value destination = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                Value fill = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                body_ << "  call void @kith_memfill(ptr " << destination.operand
                      << ", i64 " << bytes.operand << ", i64 " << fill.operand << ")\n";
                return {"0", ValueType::Integer};
            }
            if (name == "memory.write_string") {
                Value destination = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value text = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_write_string(ptr " << destination.operand
                      << ", ptr " << text.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "file.copy") {
                Value from = castValue(emitExpression(*expression.arguments[0]), ValueType::String);
                Value to = castValue(emitExpression(*expression.arguments[1]), ValueType::String);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_file_copy(ptr " << from.operand
                      << ", ptr " << to.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "memory.compare") {
                Value first = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value second = castValue(emitExpression(*expression.arguments[1]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[2]), ValueType::Integer);
                const std::string result = newValue();
                body_ << "  " << result << " = call i64 @kith_memcmp(ptr " << first.operand
                      << ", ptr " << second.operand << ", i64 " << bytes.operand << ")\n";
                return {result, ValueType::Integer};
            }
            if (name == "memory.protect") {
                Value address = castValue(emitExpression(*expression.arguments[0]), ValueType::Pointer);
                Value bytes = castValue(emitExpression(*expression.arguments[1]), ValueType::Integer);
                auto mode = [](const Expr& item) -> int {
                    if (item.text == "read") return 2;
                    if (item.text == "write") return 4;
                    if (item.text == "execute") return 32;
                    if (item.text == "noaccess") return 1;
                    return 1;
                };
                int protection = mode(*expression.arguments[2]);
                if (expression.arguments.size() == 4) {
                    const std::string first = expression.arguments[2]->text;
                    const std::string second = expression.arguments[3]->text;
                    if ((first == "read" && second == "write") ||
                        (first == "write" && second == "read")) protection = 4;
                    else if ((first == "execute" && second == "write") ||
                             (first == "write" && second == "execute")) protection = 64;
                    else if ((first == "execute" && second == "read") ||
                             (first == "read" && second == "execute")) protection = 32;
                }
                const std::string oldProtection = newAlloca("i32", "old.protection");
                const std::string result32 = newValue();
                const std::string result64 = newValue();
                body_ << "  " << result32 << " = call i32 @VirtualProtect(ptr " << address.operand
                      << ", i64 " << bytes.operand << ", i32 " << protection
                      << ", ptr " << oldProtection << ")\n"
                      << "  " << result64 << " = zext i32 " << result32 << " to i64\n";
                return {result64, ValueType::Integer};
            }
            if (name == "sys.exit") {
                Value code = castValue(emitExpression(*expression.arguments.front()), ValueType::Integer);
                const std::string exitCode = newValue();
                body_ << "  " << exitCode << " = trunc i64 " << code.operand << " to i32\n"
                      << "  call void @kith_out_flush()\n"
                      << "  call void " << (portableTarget() ? "@exit" : "@ExitProcess")
                      << "(i32 " << exitCode << ")\n"
                      << "  unreachable\n";
                terminated_ = true;
                return {"0", ValueType::Integer};
            }
            const auto returnFound = functionReturnTypes_.find(name);
            if (returnFound == functionReturnTypes_.end()) {
                error_ = "LLVM backend: unknown function '" + name + "'.";
                return {"0", ValueType::Integer};
            }
            const auto params = functionParameterTypes_.find(name);
            std::vector<Value> args;
            args.reserve(expression.arguments.size());
            for (std::size_t i = 0; i < expression.arguments.size(); ++i) {
                Value argument = emitExpression(*expression.arguments[i]);
                const ValueType target = params != functionParameterTypes_.end() &&
                    i < params->second.size() ? params->second[i].kind : argument.type;
                args.push_back(castValue(argument, target));
            }
            const ValueType resultType = returnFound->second;
            std::ostringstream call;
            const std::string result = newValue();
            call << "  " << result << " = call " << llvmType(resultType) << " "
                 << functionSymbol(name) << "(";
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (i) call << ", ";
                call << llvmType(args[i].type) << " " << args[i].operand;
            }
            call << ")\n";
            body_ << call.str();
            return {result, resultType};
        }
    }
    error_ = "LLVM backend: unknown AST expression kind.";
    return {"0", ValueType::Integer};
}

LlvmEmitter::Value LlvmEmitter::emitStringValue(const Expr& expression) {
    std::string text;
    bool temporary = false;
    const auto append = [&](const std::string& piece, bool temporaryPiece) {
        if (text.empty()) {
            text = piece;
            temporary = temporaryPiece;
            return;
        }
        const std::string joined = newValue();
        body_ << "  " << joined << " = call ptr @kith_text_append(ptr " << text
              << ", ptr " << piece << ", i32 " << (temporary ? 1 : 0) + (temporaryPiece ? 2 : 0)
              << ")\n";
        text = joined;
        temporary = true;
    };
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) append(stringPointer(part.text), false);
        if (!part.expression) continue;
        Value value = emitExpression(*part.expression);
        if (value.type == ValueType::String) {
            append(value.operand, false);
            continue;
        }
        const std::string converted = newValue();
        if (value.type == ValueType::Float) {
            body_ << "  " << converted << " = call ptr @kith_string_from_f64(double "
                  << value.operand << ")\n";
        } else {
            value = castValue(value, ValueType::Integer);
            body_ << "  " << converted << " = call ptr @kith_string_from_int(i64 "
                  << value.operand << ")\n";
        }
        append(converted, true);
    }
    if (!temporary) append(stringPointer(""), false);
    return {text, ValueType::String};
}

void LlvmEmitter::emitStringParts(const Expr& expression) {
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) {
            body_ << "  call void @kith_print(ptr " << stringPointer(part.text) << ")\n";
        }
        if (part.expression) emitValuePrint(emitExpression(*part.expression));
    }
}

BuiltinInfo LlvmEmitter::resolveProcess(const std::string& name) const {
    const bool userDeclared = functionNames_.count(name) != 0;
    return lookupProcessBuiltin(name, processModuleActive_, userDeclared);
}

BuiltinInfo LlvmEmitter::resolveDraw(const std::string& name, std::size_t arity) const {
    const bool userDeclared = functionNames_.count(name) != 0;
    BuiltinInfo info = lookupDrawBuiltin(name, drawModuleActive_, userDeclared);
    if (info.op == BuiltinOp::None) return info;
    if (name == "color" || name == "draw.color") return refineColorBuiltin(arity);
    return info;
}

LlvmEmitter::Value LlvmEmitter::emitDrawCall(const Expr& expression, BuiltinOp op) {
    const auto kinds = processBuiltinArgs(op);
    std::vector<Value> arguments;
    arguments.reserve(expression.arguments.size());
    for (std::size_t i = 0; i < expression.arguments.size(); ++i) {
        Value argument = emitExpression(*expression.arguments[i]);
        const BuiltinArgKind kind = i < kinds.size() ? kinds[i] : BuiltinArgKind::Value;
        if (kind == BuiltinArgKind::Name || kind == BuiltinArgKind::Buffer)
            argument = castValue(argument, ValueType::Pointer);
        else if (kind == BuiltinArgKind::FloatValue)
            argument = castValue(argument, ValueType::Float);
        else
            argument = castValue(argument, ValueType::Integer);
        arguments.push_back(argument);
    }
    std::ostringstream call;
    const std::string result = newValue();
    const bool floatResult = op == BuiltinOp::ProjX || op == BuiltinOp::ProjY;
    call << "  " << result << " = call " << (floatResult ? "double" : "i64")
         << " @" << drawHelperSymbol(op) << "(";
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (i) call << ", ";
        const BuiltinArgKind kind = i < kinds.size() ? kinds[i] : BuiltinArgKind::Value;
        if (kind == BuiltinArgKind::Name || kind == BuiltinArgKind::Buffer)
            call << "ptr " << arguments[i].operand;
        else if (kind == BuiltinArgKind::FloatValue)
            call << "double " << arguments[i].operand;
        else
            call << "i64 " << arguments[i].operand;
    }
    call << ")\n";
    body_ << call.str();
    return {result, floatResult ? ValueType::Float : ValueType::Integer};
}

LlvmEmitter::Value LlvmEmitter::emitProcessCall(const Expr& expression, BuiltinOp op) {
    const auto kinds = processBuiltinArgs(op);
    std::vector<Value> arguments;
    arguments.reserve(expression.arguments.size());
    for (std::size_t i = 0; i < expression.arguments.size(); ++i) {
        Value argument = emitExpression(*expression.arguments[i]);
        const BuiltinArgKind kind = i < kinds.size() ? kinds[i] : BuiltinArgKind::Value;
        if (kind == BuiltinArgKind::FloatValue)
            argument = castValue(argument, ValueType::Float);
        else if (kind == BuiltinArgKind::Name || kind == BuiltinArgKind::Buffer)
            argument = castValue(argument, ValueType::Pointer);
        else
            argument = castValue(argument, ValueType::Integer);
        arguments.push_back(argument);
    }
    const auto argumentType = [&](std::size_t index) -> std::string {
        const BuiltinArgKind kind = index < kinds.size() ? kinds[index] : BuiltinArgKind::Value;
        if (kind == BuiltinArgKind::FloatValue) return "double";
        if (kind == BuiltinArgKind::Name || kind == BuiltinArgKind::Buffer) return "ptr";
        return "i64";
    };

    std::ostringstream call;
    const std::string result = newValue();
    std::string returnType = "i64";
    ValueType resultKind = ValueType::Integer;
    if (op == BuiltinOp::ProcessReadFloat || op == BuiltinOp::ProcessReadDouble) {
        returnType = "double";
        resultKind = ValueType::Float;
    } else if (op == BuiltinOp::ProcessModuleBase || op == BuiltinOp::ProcessMainModule ||
               op == BuiltinOp::ProcessList) {
        returnType = "ptr";
        resultKind = ValueType::Pointer;
    }
    call << "  " << result << " = call " << returnType << " @"
         << processHelperSymbol(op) << "(";
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        if (i) call << ", ";
        call << argumentType(i) << " " << arguments[i].operand;
    }
    call << ")\n";
    body_ << call.str();
    return {result, resultKind};
}

void LlvmEmitter::emitOutput(const Expr& expression) {
    if (expression.kind == Expr::Kind::String) {
        emitStringParts(expression);
        return;
    }
    emitValuePrint(emitExpression(expression));
}

void LlvmEmitter::emitOutputErr(const Expr& expression) {
    if (expression.kind == Expr::Kind::String) {
        emitStringPartsErr(expression);
        return;
    }
    emitValuePrintErr(emitExpression(expression));
}

void LlvmEmitter::emitValuePrintErr(const Value& value) {
    if (value.type == ValueType::Float) {
        body_ << "  call void @kith_print_err_f64(double " << value.operand << ")\n";
    } else if (value.type == ValueType::String) {
        body_ << "  call void @kith_print_err(ptr " << value.operand << ")\n";
    } else {
        Value integer = castValue(value, ValueType::Integer);
        body_ << "  call void @kith_print_err_i64(i64 " << integer.operand << ")\n";
    }
}

void LlvmEmitter::emitStringPartsErr(const Expr& expression) {
    for (const auto& part : expression.stringParts) {
        if (!part.text.empty()) {
            body_ << "  call void @kith_print_err(ptr " << stringPointer(part.text) << ")\n";
        }
        if (part.expression) emitValuePrintErr(emitExpression(*part.expression));
    }
}

void LlvmEmitter::emitValuePrint(const Value& value) {
    if (value.type == ValueType::Float) {
        body_ << "  call void @kith_print_f64(double " << value.operand << ")\n";
    } else if (value.type == ValueType::String) {
        body_ << "  call void @kith_print(ptr " << value.operand << ")\n";
    } else {
        Value integer = value.type == ValueType::Pointer
            ? castValue(value, ValueType::Integer)
            : castValue(value, ValueType::Integer);
        body_ << "  call void @kith_print_i64(i64 " << integer.operand << ")\n";
    }
}

std::string LlvmEmitter::processRuntime() const {
    return R"LLVM(
define internal ptr @kith_process_handle(i64 %index) {
entry:
  %too.small = icmp ult i64 %index, 1
  %too.large = icmp ugt i64 %index, 64
  %invalid = or i1 %too.small, %too.large
  br i1 %invalid, label %fail, label %lookup
lookup:
  %slot = sub i64 %index, 1
  %address = getelementptr inbounds [64 x i64], ptr @kith_process_table, i64 0, i64 %slot
  %raw = load i64, ptr %address, align 8
  %handle = inttoptr i64 %raw to ptr
  ret ptr %handle
fail:
  ret ptr null
}

define internal i64 @kith_process_store(ptr %handle) {
entry:
  %bits = alloca i32, align 4
  store i32 0, ptr %bits, align 4
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %detect
detect:
  %asked = call i32 @IsWow64Process(ptr %handle, ptr %bits)
  %value = load i32, ptr %bits, align 4
  %is32 = icmp ne i32 %value, 0
  %wide = zext i1 %is32 to i64
  br label %loop
loop:
  %index = phi i64 [ 0, %detect ], [ %next, %occupied ]
  %full = icmp uge i64 %index, 64
  br i1 %full, label %fail, label %inspect
inspect:
  %address = getelementptr inbounds [64 x i64], ptr @kith_process_table, i64 0, i64 %index
  %current = load i64, ptr %address, align 8
  %used = icmp ne i64 %current, 0
  %next = add i64 %index, 1
  br i1 %used, label %occupied, label %take
occupied:
  br label %loop
take:
  %raw = ptrtoint ptr %handle to i64
  store i64 %raw, ptr %address, align 8
  %wide.slot = getelementptr inbounds [64 x i64], ptr @kith_process_wide, i64 0, i64 %index
  store i64 %wide, ptr %wide.slot, align 8
  %result = add i64 %index, 1
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_target_is_32(i64 %index) {
entry:
  %too.small = icmp ult i64 %index, 1
  %too.large = icmp ugt i64 %index, 64
  %invalid = or i1 %too.small, %too.large
  br i1 %invalid, label %no, label %lookup
lookup:
  %slot = sub i64 %index, 1
  %address = getelementptr inbounds [64 x i64], ptr @kith_process_wide, i64 0, i64 %slot
  %value = load i64, ptr %address, align 8
  ret i64 %value
no:
  ret i64 0
}

define internal i64 @kith_process_read_auto(i64 %index, i64 %target) {
entry:
  %is32 = call i64 @kith_process_target_is_32(i64 %index)
  %narrow = icmp ne i64 %is32, 0
  br i1 %narrow, label %read32, label %read64
read32:
  %small = call i64 @kith_process_read32(i64 %index, i64 %target)
  ret i64 %small
read64:
  %large = call i64 @kith_process_read64(i64 %index, i64 %target)
  ret i64 %large
}

define internal i64 @kith_process_write_auto(i64 %index, i64 %target, i64 %value) {
entry:
  %is32 = call i64 @kith_process_target_is_32(i64 %index)
  %narrow = icmp ne i64 %is32, 0
  br i1 %narrow, label %write32, label %write64
write32:
  %ok32 = call i64 @kith_process_write32(i64 %index, i64 %target, i64 %value)
  %failed32 = icmp eq i64 %ok32, 0
  br i1 %failed32, label %fail, label %ok32.done
ok32.done:
  %truncated = and i64 %value, 4294967295
  ret i64 %truncated
write64:
  %ok64 = call i64 @kith_process_write64(i64 %index, i64 %target, i64 %value)
  %failed64 = icmp eq i64 %ok64, 0
  br i1 %failed64, label %fail, label %ok64.done
ok64.done:
  ret i64 %value
fail:
  ret i64 0
}

define internal i64 @kith_process_open_by_id(i64 %id) {
entry:
  %truncated = trunc i64 %id to i32
  %handle = call ptr @OpenProcess(i32 1081, i32 0, i32 %truncated)
  %index = call i64 @kith_process_store(ptr %handle)
  ret i64 %index
}

define internal i64 @kith_process_open_by_name(ptr %name) {
entry:
  %entry.buffer = alloca [632 x i8], align 8
  %snapshot = call ptr @CreateToolhelp32Snapshot(i32 2, i32 0)
  %invalid.snapshot = icmp eq ptr %snapshot, inttoptr (i64 -1 to ptr)
  br i1 %invalid.snapshot, label %fail, label %first
first:
  store i32 632, ptr %entry.buffer, align 4
  %ok = call i32 @Process32First(ptr %snapshot, ptr %entry.buffer)
  %has.entry = icmp ne i32 %ok, 0
  br i1 %has.entry, label %loop, label %close
loop:
  %names = getelementptr inbounds [632 x i8], ptr %entry.buffer, i64 0, i64 44
  %equal = call i32 @lstrcmpiA(ptr %names, ptr %name)
  %matched = icmp eq i32 %equal, 0
  br i1 %matched, label %found, label %advance
advance:
  %more = call i32 @Process32Next(ptr %snapshot, ptr %entry.buffer)
  %has.more = icmp ne i32 %more, 0
  br i1 %has.more, label %loop, label %close
found:
  %pid.pointer = getelementptr inbounds [632 x i8], ptr %entry.buffer, i64 0, i64 8
  %pid = load i32, ptr %pid.pointer, align 4
  %ignored = call i32 @CloseHandle(ptr %snapshot)
  %widened = zext i32 %pid to i64
  %handle = call ptr @OpenProcess(i32 1081, i32 0, i32 %pid)
  %index = call i64 @kith_process_store(ptr %handle)
  ret i64 %index
close:
  %released = call i32 @CloseHandle(ptr %snapshot)
  br label %fail
fail:
  ret i64 0
}

define internal i32 @kith_process_find_module(i64 %index, ptr %name) {
entry:
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %enumerate
enumerate:
  store i32 2048, ptr @kith_process_needed, align 4
  %ok = call i32 @K32EnumProcessModules(ptr %handle, ptr @kith_process_modules, i32 2048, ptr @kith_process_needed)
  %listed = icmp ne i32 %ok, 0
  br i1 %listed, label %count, label %fail
count:
  %bytes = load i32, ptr @kith_process_needed, align 4
  %count64 = zext i32 %bytes to i64
  %total = udiv i64 %count64, 8
  br label %loop
loop:
  %index.i = phi i64 [ 0, %count ], [ %next.index, %advance ]
  %done = icmp uge i64 %index.i, %total
  br i1 %done, label %fail, label %inspect
inspect:
  %slot = getelementptr inbounds [256 x ptr], ptr @kith_process_modules, i64 0, i64 %index.i
  %base = load ptr, ptr %slot, align 8
  %copied = call i32 @K32GetModuleBaseNameA(ptr %handle, ptr %base, ptr @kith_process_name, i32 260)
  %hasName = icmp ne i32 %copied, 0
  br i1 %hasName, label %compare, label %advance
compare:
  %equal = call i32 @lstrcmpiA(ptr @kith_process_name, ptr %name)
  %matched = icmp eq i32 %equal, 0
  br i1 %matched, label %found, label %advance
advance:
  %next.index = add i64 %index.i, 1
  br label %loop
found:
  %info = call i32 @K32GetModuleInformation(ptr %handle, ptr %base, ptr @kith_process_moduleinfo, i32 24)
  %hasInfo = icmp ne i32 %info, 0
  %result = select i1 %hasInfo, i32 1, i32 0
  ret i32 %result
fail:
  ret i32 0
}

define internal ptr @kith_process_module(i64 %index, ptr %name) {
entry:
  %ok = call i32 @kith_process_find_module(i64 %index, ptr %name)
  %found = icmp ne i32 %ok, 0
  %base = load i64, ptr @kith_process_moduleinfo, align 8
  %address = inttoptr i64 %base to ptr
  %result = select i1 %found, ptr %address, ptr null
  ret ptr %result
}

define internal i64 @kith_process_module_size(i64 %index, ptr %name) {
entry:
  %ok = call i32 @kith_process_find_module(i64 %index, ptr %name)
  %found = icmp ne i32 %ok, 0
  %size.pointer = getelementptr inbounds [3 x i64], ptr @kith_process_moduleinfo, i64 0, i64 1
  %size = load i64, ptr %size.pointer, align 8
  %result = select i1 %found, i64 %size, i64 0
  ret i64 %result
}

define internal i64 @kith_process_main_module(i64 %index) {
entry:
  %first = alloca [1 x ptr], align 8
  %needed = alloca i32, align 4
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %enumerate
enumerate:
  store i32 8, ptr %needed, align 4
  %ok = call i32 @K32EnumProcessModules(ptr %handle, ptr %first, i32 8, ptr %needed)
  %listed = icmp ne i32 %ok, 0
  br i1 %listed, label %load, label %fail
load:
  %base = load ptr, ptr %first, align 8
  %address = ptrtoint ptr %base to i64
  ret i64 %address
fail:
  ret i64 0
}

define internal i64 @kith_process_read64(i64 %index, i64 %target) {
entry:
  %buffer = alloca i64, align 8
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store i64 0, ptr %buffer, align 8
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 8, ptr %read)
  %success = icmp ne i32 %ok, 0
  %value = load i64, ptr %buffer, align 8
  %result = select i1 %success, i64 %value, i64 0
  ret i64 %result
fail:
  ret i64 0
}
)LLVM" R"LLVM(

define internal i64 @kith_process_read32(i64 %index, i64 %target) {
entry:
  %buffer = alloca i32, align 4
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store i32 0, ptr %buffer, align 4
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 4, ptr %read)
  %success = icmp ne i32 %ok, 0
  %value = load i32, ptr %buffer, align 4
  %widened = zext i32 %value to i64
  %result = select i1 %success, i64 %widened, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_read16(i64 %index, i64 %target) {
entry:
  %buffer = alloca i16, align 2
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store i16 0, ptr %buffer, align 2
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 2, ptr %read)
  %success = icmp ne i32 %ok, 0
  %value = load i16, ptr %buffer, align 2
  %widened = zext i16 %value to i64
  %result = select i1 %success, i64 %widened, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_read8(i64 %index, i64 %target) {
entry:
  %buffer = alloca i8, align 1
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store i8 0, ptr %buffer, align 1
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 1, ptr %read)
  %success = icmp ne i32 %ok, 0
  %value = load i8, ptr %buffer, align 1
  %widened = zext i8 %value to i64
  %result = select i1 %success, i64 %widened, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal double @kith_process_read_float(i64 %index, i64 %target) {
entry:
  %buffer = alloca float, align 4
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store float 0.0, ptr %buffer, align 4
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 4, ptr %read)
  %success = icmp ne i32 %ok, 0
  %raw = load float, ptr %buffer, align 4
  %value = fpext float %raw to double
  %result = select i1 %success, double %value, double 0.000000e+00
  ret double %result
fail:
  ret double 0.000000e+00
}

define internal double @kith_process_read_double(i64 %index, i64 %target) {
entry:
  %buffer = alloca double, align 8
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store double 0.000000e+00, ptr %buffer, align 8
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 8, ptr %read)
  %success = icmp ne i32 %ok, 0
  %value = load double, ptr %buffer, align 8
  %result = select i1 %success, double %value, double 0.000000e+00
  ret double %result
fail:
  ret double 0.000000e+00
}

define internal i64 @kith_process_write64(i64 %index, i64 %target, i64 %value) {
entry:
  %buffer = alloca i64, align 8
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store i64 %value, ptr %buffer, align 8
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 8, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write32(i64 %index, i64 %target, i64 %value) {
entry:
  %buffer = alloca i32, align 4
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %narrowed = trunc i64 %value to i32
  store i32 %narrowed, ptr %buffer, align 4
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 4, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write16(i64 %index, i64 %target, i64 %value) {
entry:
  %buffer = alloca i16, align 2
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %narrowed = trunc i64 %value to i16
  store i16 %narrowed, ptr %buffer, align 2
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 2, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write8(i64 %index, i64 %target, i64 %value) {
entry:
  %buffer = alloca i8, align 1
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %narrowed = trunc i64 %value to i8
  store i8 %narrowed, ptr %buffer, align 1
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 1, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write_float(i64 %index, i64 %target, double %value) {
entry:
  %buffer = alloca float, align 4
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %narrowed = fptrunc double %value to float
  store float %narrowed, ptr %buffer, align 4
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 4, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write_double(i64 %index, i64 %target, double %value) {
entry:
  %buffer = alloca double, align 8
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  store double %value, ptr %buffer, align 8
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 8, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_read_bytes(i64 %index, i64 %target, ptr %buffer, i64 %bytes) {
entry:
  %read = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 %bytes, ptr %read)
  %success = icmp ne i32 %ok, 0
  %count = load i64, ptr %read, align 8
  %result = select i1 %success, i64 %count, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_write_bytes(i64 %index, i64 %target, ptr %buffer, i64 %bytes) {
entry:
  %written = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %transfer
transfer:
  %address = inttoptr i64 %target to ptr
  %ok = call i32 @WriteProcessMemory(ptr %handle, ptr %address, ptr %buffer, i64 %bytes, ptr %written)
  %success = icmp ne i32 %ok, 0
  %result = select i1 %success, i64 1, i64 0
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_process_close(i64 %index) {
entry:
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %fail, label %release
release:
  %slot = sub i64 %index, 1
  %address = getelementptr inbounds [64 x i64], ptr @kith_process_table, i64 0, i64 %slot
  store i64 0, ptr %address, align 8
  %wide.slot = getelementptr inbounds [64 x i64], ptr @kith_process_wide, i64 0, i64 %slot
  store i64 0, ptr %wide.slot, align 8
  %ignored = call i32 @CloseHandle(ptr %handle)
)LLVM" R"LLVM(
  ret i64 1
fail:
  ret i64 0
}

define internal i64 @kith_process_id(ptr %name) {
entry:
  %entry.buffer = alloca [632 x i8], align 8
  %snapshot = call ptr @CreateToolhelp32Snapshot(i32 2, i32 0)
  %bad = icmp eq ptr %snapshot, inttoptr (i64 -1 to ptr)
  br i1 %bad, label %zero, label %first
first:
  store i32 632, ptr %entry.buffer, align 4
  %ok = call i32 @Process32First(ptr %snapshot, ptr %entry.buffer)
  %has = icmp ne i32 %ok, 0
  br i1 %has, label %loop, label %close.zero
loop:
  %names = getelementptr inbounds [632 x i8], ptr %entry.buffer, i64 0, i64 44
  %equal = call i32 @lstrcmpiA(ptr %names, ptr %name)
  %matched = icmp eq i32 %equal, 0
  br i1 %matched, label %found, label %advance
advance:
  %more = call i32 @Process32Next(ptr %snapshot, ptr %entry.buffer)
  %has.more = icmp ne i32 %more, 0
  br i1 %has.more, label %loop, label %close.zero
found:
  %pid.pointer = getelementptr inbounds [632 x i8], ptr %entry.buffer, i64 0, i64 8
  %pid32 = load i32, ptr %pid.pointer, align 4
  %pid = zext i32 %pid32 to i64
  %released = call i32 @CloseHandle(ptr %snapshot)
  ret i64 %pid
close.zero:
  %ignored = call i32 @CloseHandle(ptr %snapshot)
  br label %zero
zero:
  ret i64 0
}

define internal ptr @kith_process_list() {
entry:
  %entry.buffer = alloca [632 x i8], align 8
  %snapshot = call ptr @CreateToolhelp32Snapshot(i32 2, i32 0)
  %bad = icmp eq ptr %snapshot, inttoptr (i64 -1 to ptr)
  br i1 %bad, label %blank, label %first
first:
  store i32 632, ptr %entry.buffer, align 4
  %ok = call i32 @Process32First(ptr %snapshot, ptr %entry.buffer)
  %has = icmp ne i32 %ok, 0
  br i1 %has, label %count, label %close.blank
count:
  %total = phi i64 [ 0, %first ], [ %next, %count ]
  %next = add i64 %total, 1
  %more = call i32 @Process32Next(ptr %snapshot, ptr %entry.buffer)
  %has.more = icmp ne i32 %more, 0
  br i1 %has.more, label %count, label %sized
sized:
  %released = call i32 @CloseHandle(ptr %snapshot)
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @kith_array_make(i64 %total, i32 0)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %second
second:
  store i64 0, ptr %out, align 8
  %snapshot2 = call ptr @CreateToolhelp32Snapshot(i32 2, i32 0)
  %bad2 = icmp eq ptr %snapshot2, inttoptr (i64 -1 to ptr)
  br i1 %bad2, label %shrunk, label %first2
first2:
  store i32 632, ptr %entry.buffer, align 4
  %okb = call i32 @Process32First(ptr %snapshot2, ptr %entry.buffer)
  %hasb = icmp ne i32 %okb, 0
  br i1 %hasb, label %fill, label %fin.close
fill:
  %slot = load i64, ptr %out, align 8
  %full = icmp uge i64 %slot, %total
  br i1 %full, label %bump, label %take
take:
  %name = getelementptr inbounds [632 x i8], ptr %entry.buffer, i64 0, i64 44
  %nlen32 = call i32 @lstrlenA(ptr %name)
  %nlen = zext i32 %nlen32 to i64
  %nsize = add i64 %nlen, 1
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %nsize)
  %buf.null = icmp eq ptr %buf, null
  br i1 %buf.null, label %noclose, label %copy
copy:
  call void @kith_memcpy(ptr %buf, ptr %name, i64 %nlen)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %nlen
  store i8 0, ptr %nnul, align 1
  %sloti = add i64 %slot, 3
  %dest = getelementptr i64, ptr %out, i64 %sloti
  %bufint = ptrtoint ptr %buf to i64
  store i64 %bufint, ptr %dest, align 8
  %slot.next = add i64 %slot, 1
  store i64 %slot.next, ptr %out, align 8
  br label %bump
bump:
  %more2 = call i32 @Process32Next(ptr %snapshot2, ptr %entry.buffer)
  %ok2 = icmp ne i32 %more2, 0
  br i1 %ok2, label %fill, label %fin
fin:
  %done = call i32 @CloseHandle(ptr %snapshot2)
  ret ptr %out
fin.close:
  %done2 = call i32 @CloseHandle(ptr %snapshot2)
  br label %shrunk
shrunk:
  store i64 0, ptr %out, align 8
  ret ptr %out
noclose:
  %done3 = call i32 @CloseHandle(ptr %snapshot2)
  br label %fail
close.blank:
  %rel0 = call i32 @CloseHandle(ptr %snapshot)
  br label %blank
blank:
  %bare = call ptr @kith_array_make(i64 0, i32 0)
  %bare.null = icmp eq ptr %bare, null
  br i1 %bare.null, label %fail, label %zero
zero:
  store i64 0, ptr %bare, align 8
  ret ptr %bare
fail:
  ret ptr null
}

define internal i64 @kith_memory_find(i64 %index, i64 %base, i64 %size, ptr %pattern) {
entry:
  %bytes = alloca [64 x i8], align 1
  %mask = alloca [64 x i8], align 1
  %ppos = alloca i64, align 8
  %ptok = alloca i64, align 8
  %done.slot = alloca i64, align 8
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %zero, label %parse
parse:
  store i64 0, ptr %ppos, align 8
  store i64 0, ptr %ptok, align 8
  br label %ploop
ploop:
  %pos = load i64, ptr %ppos, align 8
  %tok = load i64, ptr %ptok, align 8
  %capped = icmp uge i64 %tok, 64
  br i1 %capped, label %parsed, label %pread
pread:
  %ch.ptr = getelementptr inbounds i8, ptr %pattern, i64 %pos
  %ch = load i8, ptr %ch.ptr, align 1
  %is.nul = icmp eq i8 %ch, 0
  br i1 %is.nul, label %parsed, label %pclass
pclass:
  %is.sp = icmp eq i8 %ch, 32
  %is.tab = icmp eq i8 %ch, 9
  %is.blank = or i1 %is.sp, %is.tab
  %is.q = icmp eq i8 %ch, 63
  br i1 %is.blank, label %pspace, label %pnotblank
pnotblank:
  br i1 %is.q, label %pwild, label %phex
pspace:
  %pos.next = add i64 %pos, 1
  store i64 %pos.next, ptr %ppos, align 8
  br label %ploop
pwild:
  %m.slot = getelementptr inbounds [64 x i8], ptr %mask, i64 0, i64 %tok
  store i8 1, ptr %m.slot, align 1
  %b.slot = getelementptr inbounds [64 x i8], ptr %bytes, i64 0, i64 %tok
  store i8 0, ptr %b.slot, align 1
  %tok.next = add i64 %tok, 1
  store i64 %tok.next, ptr %ptok, align 8
  %pos.q1 = add i64 %pos, 1
  %pos.q2 = add i64 %pos, 2
  %q2.ptr = getelementptr inbounds i8, ptr %pattern, i64 %pos.q1
  %q2 = load i8, ptr %q2.ptr, align 1
  %is.q2 = icmp eq i8 %q2, 63
  %pos.wnext = select i1 %is.q2, i64 %pos.q2, i64 %pos.q1
  store i64 %pos.wnext, ptr %ppos, align 8
  br label %ploop
phex:
  %c0 = zext i8 %ch to i64
  %c0.ge0 = icmp uge i64 %c0, 48
  %c0.le9 = icmp ule i64 %c0, 57
  %c0.is09 = and i1 %c0.ge0, %c0.le9
  %c0.v09 = sub i64 %c0, 48
  %c0.geA = icmp uge i64 %c0, 65
  %c0.leF = icmp ule i64 %c0, 70
  %c0.isAF = and i1 %c0.geA, %c0.leF
  %c0.vAF = sub i64 %c0, 55
  %c0.gea = icmp uge i64 %c0, 97
  %c0.lef = icmp ule i64 %c0, 102
  %c0.isaf = and i1 %c0.gea, %c0.lef
  %c0.vaf = sub i64 %c0, 87
  %c0.v1 = select i1 %c0.is09, i64 %c0.v09, i64 0
  %c0.v2 = select i1 %c0.isAF, i64 %c0.vAF, i64 %c0.v1
  %c0.v = select i1 %c0.isaf, i64 %c0.vaf, i64 %c0.v2
  %c0.ok1 = or i1 %c0.is09, %c0.isAF
  %c0.ok = or i1 %c0.ok1, %c0.isaf
  %c1.pos = add i64 %pos, 1
  %c1.ptr = getelementptr inbounds i8, ptr %pattern, i64 %c1.pos
  %c1.ch = load i8, ptr %c1.ptr, align 1
  %c1 = zext i8 %c1.ch to i64
  %c1.ge0 = icmp uge i64 %c1, 48
  %c1.le9 = icmp ule i64 %c1, 57
  %c1.is09 = and i1 %c1.ge0, %c1.le9
  %c1.v09 = sub i64 %c1, 48
  %c1.geA = icmp uge i64 %c1, 65
  %c1.leF = icmp ule i64 %c1, 70
  %c1.isAF = and i1 %c1.geA, %c1.leF
  %c1.vAF = sub i64 %c1, 55
  %c1.gea = icmp uge i64 %c1, 97
  %c1.lef = icmp ule i64 %c1, 102
  %c1.isaf = and i1 %c1.gea, %c1.lef
  %c1.vaf = sub i64 %c1, 87
  %c1.v1 = select i1 %c1.is09, i64 %c1.v09, i64 0
  %c1.v2 = select i1 %c1.isAF, i64 %c1.vAF, i64 %c1.v1
  %c1.v = select i1 %c1.isaf, i64 %c1.vaf, i64 %c1.v2
  %c1.ok1 = or i1 %c1.is09, %c1.isAF
  %c1.ok = or i1 %c1.ok1, %c1.isaf
  %hex.ok = and i1 %c0.ok, %c1.ok
  br i1 %hex.ok, label %pstore, label %zero
pstore:
  %hi.sh = shl i64 %c0.v, 4
  %byte.i64 = or i64 %hi.sh, %c1.v
  %byte = trunc i64 %byte.i64 to i8
  %bs.slot = getelementptr inbounds [64 x i8], ptr %bytes, i64 0, i64 %tok
  store i8 %byte, ptr %bs.slot, align 1
  %ms.slot = getelementptr inbounds [64 x i8], ptr %mask, i64 0, i64 %tok
  store i8 0, ptr %ms.slot, align 1
  %tok.hnext = add i64 %tok, 1
  store i64 %tok.hnext, ptr %ptok, align 8
  %pos.hnext = add i64 %pos, 2
  store i64 %pos.hnext, ptr %ppos, align 8
  br label %ploop
parsed:
  %n = load i64, ptr %ptok, align 8
  %empty = icmp eq i64 %n, 0
  br i1 %empty, label %zero, label %sized
sized:
  %size.zero = icmp eq i64 %size, 0
  %size.big = icmp ugt i64 %size, 268435456
  %size.bad = or i1 %size.zero, %size.big
  br i1 %size.bad, label %zero, label %grab
grab:
  %heap = call ptr @GetProcessHeap()
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %buf.null = icmp eq ptr %buf, null
  br i1 %buf.null, label %zero, label %read
read:
  store i64 0, ptr %done.slot, align 8
  %addr = inttoptr i64 %base to ptr
  %ok = call i32 @ReadProcessMemory(ptr %handle, ptr %addr, ptr %buf, i64 %size, ptr %done.slot)
  %good = icmp ne i32 %ok, 0
  br i1 %good, label %scan.setup, label %free.zero
scan.setup:
  %done = load i64, ptr %done.slot, align 8
  %short = icmp ult i64 %done, %n
  br i1 %short, label %free.zero, label %scan
scan:
  %limit = sub i64 %done, %n
  %past = add i64 %limit, 1
  br label %outer
outer:
  %i = phi i64 [ 0, %scan ], [ %i.next, %nexti ]
  %over = icmp uge i64 %i, %past
  br i1 %over, label %free.zero, label %inner
inner:
  %j = phi i64 [ 0, %outer ], [ %j.next, %inner.next ]
  %full = icmp eq i64 %j, %n
  br i1 %full, label %hit, label %cmp
cmp:
  %m.ptr = getelementptr inbounds [64 x i8], ptr %mask, i64 0, i64 %j
  %m = load i8, ptr %m.ptr, align 1
  %wild = icmp eq i8 %m, 1
  br i1 %wild, label %inner.next, label %loadb
loadb:
  %off = add i64 %i, %j
  %d.ptr = getelementptr inbounds i8, ptr %buf, i64 %off
  %d = load i8, ptr %d.ptr, align 1
  %p.ptr = getelementptr inbounds [64 x i8], ptr %bytes, i64 0, i64 %j
  %p = load i8, ptr %p.ptr, align 1
  %same = icmp eq i8 %d, %p
  br i1 %same, label %inner.next, label %nexti
inner.next:
  %j.next = add i64 %j, 1
  br label %inner
nexti:
  %i.next = add i64 %i, 1
  br label %outer
hit:
  %found = add i64 %base, %i
  %freed = call i32 @HeapFree(ptr %heap, i32 0, ptr %buf)
  ret i64 %found
free.zero:
  %freed0 = call i32 @HeapFree(ptr %heap, i32 0, ptr %buf)
  br label %zero
zero:
  ret i64 0
}

define internal i64 @kith_process_kill(i64 %index) {
entry:
  %handle = call ptr @kith_process_handle(i64 %index)
  %missing = icmp eq ptr %handle, null
  br i1 %missing, label %zero, label %fire
fire:
  %ok = call i32 @TerminateProcess(ptr %handle, i32 1)
  %good = icmp ne i32 %ok, 0
  %result = zext i1 %good to i64
  ret i64 %result
zero:
  ret i64 0
}
)LLVM";
}

std::string LlvmEmitter::drawRuntime() const {
    return R"LLVM(
define internal i64 @kith_color_hex(i64 %rgb) {
entry:
  %has_alpha = and i64 %rgb, 4278190080
  %keep = icmp ne i64 %has_alpha, 0
  br i1 %keep, label %as_is, label %opaque
opaque:
  %masked = and i64 %rgb, 16777215
  %packed = or i64 %masked, 4278190080
  ret i64 %packed
as_is:
  ret i64 %rgb
}

define internal i64 @kith_color_rgb(i64 %r, i64 %g, i64 %b) {
entry:
  %rc = and i64 %r, 255
  %gc = and i64 %g, 255
  %bc = and i64 %b, 255
  %rs = shl i64 %rc, 16
  %gs = shl i64 %gc, 8
  %rg = or i64 %rs, %gs
  %rgb = or i64 %rg, %bc
  %packed = or i64 %rgb, 4278190080
  ret i64 %packed
}

define internal i64 @kith_color_rgba(i64 %r, i64 %g, i64 %b, i64 %a) {
entry:
  %rc = and i64 %r, 255
  %gc = and i64 %g, 255
  %bc = and i64 %b, 255
  %ac = and i64 %a, 255
  %as = shl i64 %ac, 24
  %rs = shl i64 %rc, 16
  %gs = shl i64 %gc, 8
  %ag = or i64 %as, %rs
  %ag2 = or i64 %ag, %gs
  %packed = or i64 %ag2, %bc
  ret i64 %packed
}

define internal void @kith_draw_pixel(i64 %x, i64 %y, i64 %color) {
entry:
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  %xi = trunc i64 %x to i32
  %yi = trunc i64 %y to i32
  %xok = icmp sge i32 %xi, 0
  %yok = icmp sge i32 %yi, 0
  %xb = icmp slt i32 %xi, %w
  %yb = icmp slt i32 %yi, %h
  %a = and i1 %xok, %yok
  %b = and i1 %xb, %yb
  %ok = and i1 %a, %b
  br i1 %ok, label %plot, label %done
plot:
  %pitch = load i32, ptr @kith_draw_pitch, align 4
  %row = mul i32 %yi, %pitch
  %col = shl i32 %xi, 2
  %off32 = add i32 %row, %col
  %off = zext i32 %off32 to i64
  %bits = load ptr, ptr @kith_draw_bits, align 8
  %ptr = getelementptr inbounds i8, ptr %bits, i64 %off
  %c32 = trunc i64 %color to i32
  store i32 %c32, ptr %ptr, align 4
  br label %done
done:
  ret void
}

define internal i64 @kith_draw_circle(i64 %x, i64 %y, i64 %radius, i64 %color) {
entry:
  %r = trunc i64 %radius to i32
  %bad = icmp sle i32 %r, 0
  br i1 %bad, label %done, label %init
init:
  %err.start = sub i32 1, %r
  br label %loop
loop:
  %bx = phi i32 [ 0, %init ], [ %bx.next, %advance ]
  %by = phi i32 [ %r, %init ], [ %by.next, %advance ]
  %err = phi i32 [ %err.start, %init ], [ %err.next, %advance ]
  %cont = icmp sle i32 %bx, %by
  br i1 %cont, label %plot, label %done
plot:
  %x0 = trunc i64 %x to i32
  %y0 = trunc i64 %y to i32
  %p0x = add i32 %x0, %bx
  %p0y = add i32 %y0, %by
  %p1y = sub i32 %y0, %by
  %p2x = sub i32 %x0, %bx
  %p3x = add i32 %x0, %by
  %p3y = add i32 %y0, %bx
  %p4y = sub i32 %y0, %bx
  %p5x = sub i32 %x0, %by
  %s0x = sext i32 %p0x to i64
  %s0y = sext i32 %p0y to i64
  %s1y = sext i32 %p1y to i64
  %s2x = sext i32 %p2x to i64
  %s3x = sext i32 %p3x to i64
  %s3y = sext i32 %p3y to i64
  %s4y = sext i32 %p4y to i64
  %s5x = sext i32 %p5x to i64
  call void @kith_draw_pixel(i64 %s0x, i64 %s0y, i64 %color)
  call void @kith_draw_pixel(i64 %s0x, i64 %s1y, i64 %color)
  call void @kith_draw_pixel(i64 %s2x, i64 %s0y, i64 %color)
  call void @kith_draw_pixel(i64 %s2x, i64 %s1y, i64 %color)
  call void @kith_draw_pixel(i64 %s3x, i64 %s3y, i64 %color)
  call void @kith_draw_pixel(i64 %s3x, i64 %s4y, i64 %color)
  call void @kith_draw_pixel(i64 %s5x, i64 %s3y, i64 %color)
  call void @kith_draw_pixel(i64 %s5x, i64 %s4y, i64 %color)
  %neg = icmp sge i32 %err, 0
  br i1 %neg, label %dec, label %inc
inc:
  %e1 = add i32 %bx, %bx
  %e2 = add i32 %e1, 3
  %err.inc = add i32 %err, %e2
  br label %advance
dec:
  %by.d = sub i32 %by, 1
  %d0 = sub i32 %bx, %by.d
  %d1 = add i32 %d0, %d0
  %d2 = add i32 %d1, 5
  %err.dec = add i32 %err, %d2
  br label %advance
advance:
  %err.next = phi i32 [ %err.inc, %inc ], [ %err.dec, %dec ]
  %by.next = phi i32 [ %by, %inc ], [ %by.d, %dec ]
  %bx.next = add i32 %bx, 1
  br label %loop
done:
  ret i64 0
}

define internal i64 @kith_draw_line(i64 %x0, i64 %y0, i64 %x1, i64 %y1, i64 %color) {
entry:
  %ready = load i32, ptr @kith_draw_ready, align 4
  %ok = icmp ne i32 %ready, 0
  br i1 %ok, label %bits.check, label %out
bits.check:
  %bits = load ptr, ptr @kith_draw_bits, align 8
  %has = icmp ne ptr %bits, null
  br i1 %has, label %setup, label %out
setup:
  %ix0 = trunc i64 %x0 to i32
  %iy0 = trunc i64 %y0 to i32
  %ix1 = trunc i64 %x1 to i32
  %iy1 = trunc i64 %y1 to i32
  %dx.raw = sub i32 %ix1, %ix0
  %dx.neg = icmp slt i32 %dx.raw, 0
  %dx.abs = sub i32 0, %dx.raw
  %dx = select i1 %dx.neg, i32 %dx.abs, i32 %dx.raw
  %dy.raw = sub i32 %iy1, %iy0
  %dy.neg = icmp slt i32 %dy.raw, 0
  %dy.abs = sub i32 0, %dy.raw
  %dy.pos = select i1 %dy.neg, i32 %dy.abs, i32 %dy.raw
  %dy = sub i32 0, %dy.pos
  %sx.le = icmp sle i32 %ix0, %ix1
  %sx = select i1 %sx.le, i32 1, i32 -1
  %sy.le = icmp sle i32 %iy0, %iy1
  %sy = select i1 %sy.le, i32 1, i32 -1
  %err0 = add i32 %dx, %dy
  br label %loop
loop:
  %x = phi i32 [ %ix0, %setup ], [ %x.next, %advance ]
  %y = phi i32 [ %iy0, %setup ], [ %y.next, %advance ]
  %err = phi i32 [ %err0, %setup ], [ %err.next, %advance ]
  %px = sext i32 %x to i64
  %py = sext i32 %y to i64
  call void @kith_draw_pixel(i64 %px, i64 %py, i64 %color)
  %x.done = icmp eq i32 %x, %ix1
  %y.done = icmp eq i32 %y, %iy1
  %finished = and i1 %x.done, %y.done
  br i1 %finished, label %out, label %step
step:
  %e2 = shl i32 %err, 1
  %ge.dy = icmp sge i32 %e2, %dy
  %le.dx = icmp sle i32 %e2, %dx
  br label %advance
advance:
  %err.x = add i32 %err, %dy
  %err.after.x = select i1 %ge.dy, i32 %err.x, i32 %err
  %x.step = add i32 %x, %sx
  %x.next = select i1 %ge.dy, i32 %x.step, i32 %x
  %err.y = add i32 %err.after.x, %dx
  %err.next = select i1 %le.dx, i32 %err.y, i32 %err.after.x
  %y.step = add i32 %y, %sy
  %y.next = select i1 %le.dx, i32 %y.step, i32 %y
  br label %loop
out:
  ret i64 1
}

define internal i64 @kith_draw_width_get() {
entry:
  %w = load i32, ptr @kith_draw_width, align 4
  %ext = zext i32 %w to i64
  ret i64 %ext
}

define internal i64 @kith_draw_height_get() {
entry:
  %h = load i32, ptr @kith_draw_height, align 4
  %ext = zext i32 %h to i64
  ret i64 %ext
}

define internal i64 @kith_draw_box(i64 %x1, i64 %y1, i64 %x2, i64 %y2, i64 %color) {
entry:
  %a = call i64 @kith_draw_line(i64 %x1, i64 %y1, i64 %x2, i64 %y1, i64 %color)
  %b = call i64 @kith_draw_line(i64 %x2, i64 %y1, i64 %x2, i64 %y2, i64 %color)
  %c = call i64 @kith_draw_line(i64 %x2, i64 %y2, i64 %x1, i64 %y2, i64 %color)
  %d = call i64 @kith_draw_line(i64 %x1, i64 %y2, i64 %x1, i64 %y1, i64 %color)
  ret i64 1
}

@kith_proj_x_value = internal global double 0.000000e+00, align 8
@kith_proj_y_value = internal global double 0.000000e+00, align 8

define internal double @kith_proj_x() {
entry:
  %v = load double, ptr @kith_proj_x_value, align 8
  ret double %v
}

define internal double @kith_proj_y() {
entry:
  %v = load double, ptr @kith_proj_y_value, align 8
  ret double %v
}
@kith_draw_matrix = internal global [16 x double] zeroinitializer, align 8

define internal i64 @kith_draw_project(double %x, double %y, double %z) {
entry:
  %m0.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 0
  %m0 = load double, ptr %m0.slot, align 8
  %m1.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 1
  %m1 = load double, ptr %m1.slot, align 8
  %m3.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 3
  %m3 = load double, ptr %m3.slot, align 8
  %m4.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 4
  %m4 = load double, ptr %m4.slot, align 8
  %m5.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 5
  %m5 = load double, ptr %m5.slot, align 8
  %m7.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 7
  %m7 = load double, ptr %m7.slot, align 8
  %m8.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 8
  %m8 = load double, ptr %m8.slot, align 8
  %m9.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 9
  %m9 = load double, ptr %m9.slot, align 8
  %m11.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 11
  %m11 = load double, ptr %m11.slot, align 8
  %m12.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 12
  %m12 = load double, ptr %m12.slot, align 8
  %m13.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 13
  %m13 = load double, ptr %m13.slot, align 8
  %m15.slot = getelementptr inbounds [16 x double], ptr @kith_draw_matrix, i64 0, i64 15
  %m15 = load double, ptr %m15.slot, align 8
  %cx.a = fmul double %m0, %x
  %cx.b = fmul double %m4, %y
  %cx.c = fmul double %m8, %z
  %cx.ab = fadd double %cx.a, %cx.b
  %cx.abc = fadd double %cx.ab, %cx.c
  %cx = fadd double %cx.abc, %m12
  %cy.a = fmul double %m1, %x
  %cy.b = fmul double %m5, %y
  %cy.c = fmul double %m9, %z
  %cy.ab = fadd double %cy.a, %cy.b
  %cy.abc = fadd double %cy.ab, %cy.c
  %cy = fadd double %cy.abc, %m13
  %cw.a = fmul double %m3, %x
  %cw.b = fmul double %m7, %y
  %cw.c = fmul double %m11, %z
  %cw.ab = fadd double %cw.a, %cw.b
  %cw.abc = fadd double %cw.ab, %cw.c
  %cw = fadd double %cw.abc, %m15
  %visible = fcmp oge double %cw, 0x3FB999999999999A
  br i1 %visible, label %seen, label %hidden
seen:
  %inverse = fdiv double 1.000000e+00, %cw
  %nx = fmul double %cx, %inverse
  %ny = fmul double %cy, %inverse
  %w32 = load i32, ptr @kith_draw_width, align 4
  %h32 = load i32, ptr @kith_draw_height, align 4
  %wf = sitofp i32 %w32 to double
  %hf = sitofp i32 %h32 to double
  %half.w = fmul double %wf, 5.000000e-01
  %half.h = fmul double %hf, 5.000000e-01
  %right = fadd double 1.000000e+00, %nx
  %down = fsub double 1.000000e+00, %ny
  %px = fmul double %half.w, %right
  %py = fmul double %half.h, %down
  store double %px, ptr @kith_proj_x_value, align 8
  store double %py, ptr @kith_proj_y_value, align 8
  ret i64 1
hidden:
  ret i64 0
}

)LLVM";
}


std::string LlvmEmitter::runtimeFunctions() const {
    return R"LLVM(
@kith_out_buffer = internal global [65536 x i8] zeroinitializer, align 16
@kith_out_used = internal global i64 0, align 8
@kith_out_mode = internal global i32 -1, align 4

define internal void @kith_out_write(ptr %data, i64 %length) {
entry:
  %written = alloca i32, align 4
  %handle = call ptr @GetStdHandle(i32 -11)
  br label %loop
loop:
  %done = phi i64 [ 0, %entry ], [ %next, %advance ]
  %left = sub i64 %length, %done
  %more = icmp sgt i64 %left, 0
  br i1 %more, label %write, label %exit
write:
  %chunk.ptr = getelementptr inbounds i8, ptr %data, i64 %done
  %chunk = trunc i64 %left to i32
  store i32 0, ptr %written, align 4
  %ok = call i32 @WriteFile(ptr %handle, ptr %chunk.ptr, i32 %chunk, ptr %written, ptr null)
  %count.narrow = load i32, ptr %written, align 4
  %count = zext i32 %count.narrow to i64
  %failed = icmp eq i32 %ok, 0
  %stalled = icmp eq i64 %count, 0
  %stop = or i1 %failed, %stalled
  br i1 %stop, label %exit, label %advance
advance:
  %next = add i64 %done, %count
  br label %loop
exit:
  ret void
}

define internal void @kith_out_flush() {
entry:
  %context = call ptr @kith_worker_context()
  %outside = icmp eq ptr %context, null
  br i1 %outside, label %flush, label %done
flush:
  call void @kith_out_flush_now()
  br label %done
done:
  ret void
}

define internal void @kith_out_flush_now() {
entry:
  %used = load i64, ptr @kith_out_used, align 8
  %empty = icmp eq i64 %used, 0
  br i1 %empty, label %done, label %write
write:
  store i64 0, ptr @kith_out_used, align 8
  call void @kith_out_write(ptr @kith_out_buffer, i64 %used)
  br label %done
done:
  ret void
}

define internal i32 @kith_out_line_buffered() {
entry:
  %console.mode = alloca i32, align 4
  %mode = load i32, ptr @kith_out_mode, align 4
  %known = icmp sge i32 %mode, 0
  br i1 %known, label %done, label %probe
probe:
  %handle = call ptr @GetStdHandle(i32 -11)
  %console = call i32 @GetConsoleMode(ptr %handle, ptr %console.mode)
  %is.console = icmp ne i32 %console, 0
  %probed = zext i1 %is.console to i32
  store i32 %probed, ptr @kith_out_mode, align 4
  br label %done
done:
  %result = phi i32 [ %mode, %entry ], [ %probed, %probe ]
  ret i32 %result
}

define internal void @kith_print(ptr %text) {
entry:
  %length.narrow = call i32 @lstrlenA(ptr %text)
  %length = zext i32 %length.narrow to i64
  %context = call ptr @kith_worker_context()
  %outside = icmp eq ptr %context, null
  br i1 %outside, label %direct, label %hold
direct:
  call void @kith_out_put(ptr %text, i64 %length)
  ret void
hold:
  call void @kith_hold_output(ptr %context, i64 0, ptr %text, i64 %length)
  ret void
}

define internal void @kith_out_put(ptr %text, i64 %length) {
entry:
  %used = load i64, ptr @kith_out_used, align 8
  %room = sub i64 65536, %used
  %fits = icmp ule i64 %length, %room
  br i1 %fits, label %append, label %overflow
overflow:
  call void @kith_out_flush_now()
  %small = icmp ule i64 %length, 65536
  br i1 %small, label %append, label %direct
direct:
  call void @kith_out_write(ptr %text, i64 %length)
  ret void
append:
  %base = load i64, ptr @kith_out_used, align 8
  %dest = getelementptr inbounds [65536 x i8], ptr @kith_out_buffer, i64 0, i64 %base
  call void @llvm.memcpy.p0.p0.i64(ptr %dest, ptr %text, i64 %length, i1 false)
  %grown = add i64 %base, %length
  store i64 %grown, ptr @kith_out_used, align 8
  %has.text = icmp ne i64 %length, 0
  br i1 %has.text, label %check.end, label %finish
check.end:
  %last.index = sub i64 %length, 1
  %last.ptr = getelementptr inbounds i8, ptr %text, i64 %last.index
  %last = load i8, ptr %last.ptr, align 1
  %newline = icmp eq i8 %last, 10
  br i1 %newline, label %check.mode, label %finish
check.mode:
  %line = call i32 @kith_out_line_buffered()
  %interactive = icmp ne i32 %line, 0
  br i1 %interactive, label %flush, label %finish
flush:
  call void @kith_out_flush_now()
  br label %finish
finish:
  ret void
}

define internal void @kith_print_err(ptr %text) {
entry:
  %length.narrow = call i32 @lstrlenA(ptr %text)
  %length = zext i32 %length.narrow to i64
  %context = call ptr @kith_worker_context()
  %outside = icmp eq ptr %context, null
  br i1 %outside, label %direct, label %hold
direct:
  call void @kith_err_put(ptr %text, i64 %length)
  ret void
hold:
  call void @kith_hold_output(ptr %context, i64 1, ptr %text, i64 %length)
  ret void
}

define internal void @kith_err_put(ptr %text, i64 %length) {
entry:
  %written = alloca i32, align 4
  call void @kith_out_flush_now()
  %handle = call ptr @GetStdHandle(i32 -12)
  %narrow = trunc i64 %length to i32
  store i32 0, ptr %written, align 4
  %ignored = call i32 @WriteFile(ptr %handle, ptr %text, i32 %narrow, ptr %written, ptr null)
  ret void
}

define internal ptr @kith_file_read(ptr %path) {
entry:
  %size.buf = alloca i64, align 8
  %read.n = alloca i32, align 4
  %handle = call ptr @CreateFileA(ptr %path, i32 -2147483648, i32 1, ptr null, i32 3, i32 128, ptr null)
  %invalid = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)
  br i1 %invalid, label %fail, label %size
size:
  store i64 0, ptr %size.buf, align 8
  %sized = call i32 @GetFileSizeEx(ptr %handle, ptr %size.buf)
  %sized.ok = icmp ne i32 %sized, 0
  br i1 %sized.ok, label %check, label %close.fail
check:
  %bytes = load i64, ptr %size.buf, align 8
  %empty = icmp eq i64 %bytes, 0
  br i1 %empty, label %empty.file, label %cap
empty.file:
  %ignored.close.empty = call i32 @CloseHandle(ptr %handle)
  ret ptr @kith_empty_string
cap:
  %too.big = icmp ugt i64 %bytes, 67108864
  br i1 %too.big, label %close.fail, label %alloc
alloc:
  %total = add i64 %bytes, 1
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %total)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %close.fail, label %read
read:
  store i32 0, ptr %read.n, align 4
  %amount32 = trunc i64 %bytes to i32
  %ok = call i32 @ReadFile(ptr %handle, ptr %buffer, i32 %amount32, ptr %read.n, ptr null)
  %ok.nz = icmp ne i32 %ok, 0
  br i1 %ok.nz, label %finish, label %free.fail
finish:
  %got = load i32, ptr %read.n, align 4
  %got64 = zext i32 %got to i64
  %nul = getelementptr inbounds i8, ptr %buffer, i64 %got64
  store i8 0, ptr %nul, align 1
  %ignored.close = call i32 @CloseHandle(ptr %handle)
  ret ptr %buffer
free.fail:
  %ignored.free = call i32 @HeapFree(ptr %heap, i32 0, ptr %buffer)
  br label %close.fail
close.fail:
  %ignored.close.fail = call i32 @CloseHandle(ptr %handle)
  br label %fail
fail:
  ret ptr @kith_empty_string
}
)LLVM" R"LLVM(

define internal ptr @kith_file_lines(ptr %path) {
entry:
  %cursor = alloca i64, align 8
  %text = call ptr @kith_file_read(ptr %path)
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %empty = icmp eq i64 %len, 0
  br i1 %empty, label %blank, label %count.setup
count.setup:
  br label %count
count:
  %i = phi i64 [ 0, %count.setup ], [ %i.next, %count.next ]
  %n = phi i64 [ 0, %count.setup ], [ %n.next, %count.next ]
  %past = icmp uge i64 %i, %len
  br i1 %past, label %trail, label %probe
probe:
  %ch.ptr = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %ch.ptr, align 1
  %nl.probe = icmp eq i8 %ch, 10
  %n.plus = add i64 %n, 1
  %n.next = select i1 %nl.probe, i64 %n.plus, i64 %n
  %i.next = add i64 %i, 1
  br label %count.next
count.next:
  br label %count
trail:
  %last = sub i64 %len, 1
  %last.ptr = getelementptr inbounds i8, ptr %text, i64 %last
  %last.ch = load i8, ptr %last.ptr, align 1
  %trail.nl = icmp eq i8 %last.ch, 10
  br i1 %trail.nl, label %sized, label %bump
bump:
  %total.b = add i64 %n, 1
  br label %sized
sized:
  %total = phi i64 [ %n, %trail ], [ %total.b, %bump ]
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @kith_array_make(i64 %total, i32 0)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill.setup
fill.setup:
  store i64 0, ptr %out, align 8
  store i64 0, ptr %cursor, align 8
  br label %fill
fill:
  %slot = load i64, ptr %out, align 8
  %full = icmp uge i64 %slot, %total
  br i1 %full, label %fin, label %take
take:
  %cur = load i64, ptr %cursor, align 8
  br label %scan
scan:
  %p = phi i64 [ %cur, %take ], [ %p.next, %scan.next ]
  %over = icmp uge i64 %p, %len
  br i1 %over, label %seg, label %check.nl
check.nl:
  %c.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %c = load i8, ptr %c.ptr, align 1
  %nl.check = icmp eq i8 %c, 10
  br i1 %nl.check, label %seg, label %scan.next
scan.next:
  %p.next = add i64 %p, 1
  br label %scan
seg:
  %seglen0 = sub i64 %p, %cur
  %has.bytes = icmp ne i64 %seglen0, 0
  br i1 %has.bytes, label %strip, label %copy
strip:
  %last.seg = sub i64 %p, 1
  %ls.ptr = getelementptr inbounds i8, ptr %text, i64 %last.seg
  %ls = load i8, ptr %ls.ptr, align 1
  %is.cr = icmp eq i8 %ls, 13
  %seglen1 = sub i64 %seglen0, 1
  %seglen = select i1 %is.cr, i64 %seglen1, i64 %seglen0
  br label %copy
copy:
  %seglen.f = phi i64 [ %seglen0, %seg ], [ %seglen, %strip ]
  %nsize = add i64 %seglen.f, 1
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %nsize)
  %buf.null = icmp eq ptr %buf, null
  br i1 %buf.null, label %partial, label %store
store:
  %csrc = getelementptr inbounds i8, ptr %text, i64 %cur
  call void @kith_memcpy(ptr %buf, ptr %csrc, i64 %seglen.f)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %seglen.f
  store i8 0, ptr %nnul, align 1
  %sloti = add i64 %slot, 3
  %dest = getelementptr i64, ptr %out, i64 %sloti
  %bufint = ptrtoint ptr %buf to i64
  store i64 %bufint, ptr %dest, align 8
  %slot.next = add i64 %slot, 1
  store i64 %slot.next, ptr %out, align 8
  br label %adv
adv:
  %in.range = icmp ult i64 %p, %len
  br i1 %in.range, label %maybe.nl, label %store.cur
maybe.nl:
  %n.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %nch = load i8, ptr %n.ptr, align 1
  %at.nl = icmp eq i8 %nch, 10
  %p.plus = add i64 %p, 1
  %next.cur = select i1 %at.nl, i64 %p.plus, i64 %p
  br label %store.cur
store.cur:
  %final.cur = phi i64 [ %p, %adv ], [ %next.cur, %maybe.nl ]
  store i64 %final.cur, ptr %cursor, align 8
  br label %fill
partial:
  ret ptr %out
fin:
  ret ptr %out
blank:
  %bare = call ptr @kith_array_make(i64 0, i32 0)
  %bare.null = icmp eq ptr %bare, null
  br i1 %bare.null, label %fail, label %zero
zero:
  store i64 0, ptr %bare, align 8
  ret ptr %bare
fail:
  ret ptr null
}

define internal i64 @kith_file_write(ptr %path, ptr %text) {
entry:
  %written = alloca i32, align 4
  %handle = call ptr @CreateFileA(ptr %path, i32 1073741824, i32 0, ptr null, i32 2, i32 128, ptr null)
  %invalid = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)
  br i1 %invalid, label %fail, label %write
write:
  %length = call i32 @lstrlenA(ptr %text)
  store i32 0, ptr %written, align 4
  %ok = call i32 @WriteFile(ptr %handle, ptr %text, i32 %length, ptr %written, ptr null)
  %ignored = call i32 @CloseHandle(ptr %handle)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
fail:
  ret i64 0
}

define internal i64 @kith_file_append(ptr %path, ptr %text) {
entry:
  %pos = alloca i64, align 8
  %written = alloca i32, align 4
  %handle = call ptr @CreateFileA(ptr %path, i32 1073741828, i32 1, ptr null, i32 4, i32 128, ptr null)
  %invalid = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)
  br i1 %invalid, label %fail, label %seek
seek:
  store i64 0, ptr %pos, align 8
  %moved = call i32 @SetFilePointerEx(ptr %handle, i64 0, ptr %pos, i32 2)
  %moved.ok = icmp ne i32 %moved, 0
  br i1 %moved.ok, label %write, label %close.fail
write:
  %length = call i32 @lstrlenA(ptr %text)
  store i32 0, ptr %written, align 4
  %ok = call i32 @WriteFile(ptr %handle, ptr %text, i32 %length, ptr %written, ptr null)
  %ignored = call i32 @CloseHandle(ptr %handle)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
close.fail:
  %ignored.close = call i32 @CloseHandle(ptr %handle)
  br label %fail
fail:
  ret i64 0
}

define internal i64 @kith_file_exists(ptr %path) {
entry:
  %attrs = call i32 @GetFileAttributesA(ptr %path)
  %missing = icmp eq i32 %attrs, -1
  %present = xor i1 %missing, true
  %result = zext i1 %present to i64
  ret i64 %result
}

define internal i64 @kith_file_remove(ptr %path) {
entry:
  %ok = call i32 @DeleteFileA(ptr %path)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
}

define internal i64 @kith_file_rename(ptr %from, ptr %to) {
entry:
  %ok = call i32 @MoveFileA(ptr %from, ptr %to)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
}

define internal i64 @kith_file_copy(ptr %from, ptr %to) {
entry:
  %ok = call i32 @CopyFileA(ptr %from, ptr %to, i32 0)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
}

define internal i64 @kith_file_size(ptr %path) {
entry:
  %size.slot = alloca i64, align 8
  %handle = call ptr @CreateFileA(ptr %path, i32 -2147483648, i32 7, ptr null, i32 3, i32 128, ptr null)
  %bad = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)
  br i1 %bad, label %zero, label %query
query:
  store i64 0, ptr %size.slot, align 8
  %ok = call i32 @GetFileSizeEx(ptr %handle, ptr %size.slot)
  %good = icmp ne i32 %ok, 0
  %size = load i64, ptr %size.slot, align 8
  %ignored = call i32 @CloseHandle(ptr %handle)
  %result = select i1 %good, i64 %size, i64 0
  ret i64 %result
zero:
  ret i64 0
}

define internal i64 @kith_file_isdir(ptr %path) {
entry:
  %attrs = call i32 @GetFileAttributesA(ptr %path)
  %missing = icmp eq i32 %attrs, -1
  br i1 %missing, label %zero, label %check
check:
  %dir = and i32 %attrs, 16
  %isdir = icmp ne i32 %dir, 0
  %result = zext i1 %isdir to i64
  ret i64 %result
zero:
  ret i64 0
}

)LLVM" R"LLVM(

define internal i64 @kith_sys_exec(ptr %command) {
entry:
  %code = call i64 @kith_start_command(ptr %command, i32 0, i32 134217728)
  ret i64 %code
}

define internal i64 @kith_start_command(ptr %command, i32 %inherit, i32 %flags) {
entry:
  %si = alloca [104 x i8], align 8
  %pi = alloca [24 x i8], align 8
  %code.slot = alloca i32, align 4
  call void @kith_out_flush()
  %len32 = call i32 @lstrlenA(ptr %command)
  %len = zext i32 %len32 to i64
  %size = add i64 %len, 1
  %heap = call ptr @GetProcessHeap()
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %null.buf = icmp eq ptr %buf, null
  br i1 %null.buf, label %neg, label %copy
copy:
  call void @kith_memcpy(ptr %buf, ptr %command, i64 %len)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %len
  store i8 0, ptr %nnul, align 1
  br label %zloop
zloop:
  %z = phi i64 [ 0, %copy ], [ %z.next, %zbody ]
  %zmore = icmp ult i64 %z, 104
  br i1 %zmore, label %zbody, label %launch
zbody:
  %zp = getelementptr inbounds [104 x i8], ptr %si, i64 0, i64 %z
  store i8 0, ptr %zp, align 1
  %z.next = add i64 %z, 1
  br label %zloop
launch:
  store i32 104, ptr %si, align 4
  %ok = call i32 @CreateProcessA(ptr null, ptr %buf, ptr null, ptr null, i32 %inherit, i32 %flags, ptr null, ptr null, ptr %si, ptr %pi)
  %good = icmp ne i32 %ok, 0
  br i1 %good, label %wait, label %free.neg
wait:
  %proc.ptr = getelementptr inbounds [24 x i8], ptr %pi, i64 0, i64 0
  %proc = load ptr, ptr %proc.ptr, align 8
  %thread.ptr = getelementptr inbounds [24 x i8], ptr %pi, i64 0, i64 8
  %thread = load ptr, ptr %thread.ptr, align 8
  %w = call i32 @WaitForSingleObject(ptr %proc, i32 -1)
  %code.ok = call i32 @GetExitCodeProcess(ptr %proc, ptr %code.slot)
  %c1 = call i32 @CloseHandle(ptr %proc)
  %c2 = call i32 @CloseHandle(ptr %thread)
  %code = load i32, ptr %code.slot, align 4
  %freed = call i32 @HeapFree(ptr %heap, i32 0, ptr %buf)
  %result = zext i32 %code to i64
  ret i64 %result
free.neg:
  %freed0 = call i32 @HeapFree(ptr %heap, i32 0, ptr %buf)
  br label %neg
neg:
  ret i64 -1
}

define internal ptr @kith_net_resolve(ptr %host) {
entry:
  %wsa = alloca [512 x i8], align 8
  %hints = alloca [48 x i8], align 8
  %res.slot = alloca ptr, align 8
  %started = call i32 @WSAStartup(i32 514, ptr %wsa)
  %ok.start = icmp eq i32 %started, 0
  br i1 %ok.start, label %zloop.pre, label %empty
zloop.pre:
  br label %zloop
zloop:
  %z = phi i64 [ 0, %zloop.pre ], [ %z.next, %zbody ]
  %zmore = icmp ult i64 %z, 48
  br i1 %zmore, label %zbody, label %lookup
zbody:
  %zp = getelementptr inbounds [48 x i8], ptr %hints, i64 0, i64 %z
  store i8 0, ptr %zp, align 1
  %z.next = add i64 %z, 1
  br label %zloop
lookup:
  %fam.ptr = getelementptr inbounds [48 x i8], ptr %hints, i64 0, i64 4
  store i32 2, ptr %fam.ptr, align 4
  store ptr null, ptr %res.slot, align 8
  %err = call i32 @getaddrinfo(ptr %host, ptr null, ptr %hints, ptr %res.slot)
  %ok.dns = icmp eq i32 %err, 0
  br i1 %ok.dns, label %read, label %cleanup.empty
read:
  %res = load ptr, ptr %res.slot, align 8
  %missing = icmp eq ptr %res, null
  br i1 %missing, label %cleanup.empty, label %addr
addr:
  %sa = call ptr @kith_addrinfo_address(ptr %res)
  %ip.ptr = getelementptr inbounds i8, ptr %sa, i64 4
  %ip = load i32, ptr %ip.ptr, align 4
  %dotted = call ptr @inet_ntoa(i32 %ip)
  %null.dot = icmp eq ptr %dotted, null
  br i1 %null.dot, label %cleanup.empty, label %copy
copy:
  %dlen32 = call i32 @lstrlenA(ptr %dotted)
  %dlen = zext i32 %dlen32 to i64
  %dsize = add i64 %dlen, 1
  %heap = call ptr @GetProcessHeap()
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %dsize)
  %null.buf = icmp eq ptr %buf, null
  br i1 %null.buf, label %cleanup.empty, label %finish
finish:
  call void @kith_memcpy(ptr %buf, ptr %dotted, i64 %dlen)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %dlen
  store i8 0, ptr %nnul, align 1
  call void @freeaddrinfo(ptr %res)
  %done = call i32 @WSACleanup()
  ret ptr %buf
cleanup.empty:
  %res2 = load ptr, ptr %res.slot, align 8
  %has = icmp ne ptr %res2, null
  br i1 %has, label %free.then, label %clean
free.then:
  call void @freeaddrinfo(ptr %res2)
  br label %clean
clean:
  %done2 = call i32 @WSACleanup()
  br label %empty
empty:
  ret ptr @kith_empty_string
}

define internal i64 @kith_env_set(ptr %name, ptr %value) {
entry:
  %ok = call i32 @SetEnvironmentVariableA(ptr %name, ptr %value)
  %ok.nz = icmp ne i32 %ok, 0
  %result = zext i1 %ok.nz to i64
  ret i64 %result
}

define internal ptr @kith_env_get(ptr %name) {
entry:
  %need = call i32 @GetEnvironmentVariableA(ptr %name, ptr null, i32 0)
  %missing = icmp eq i32 %need, 0
  br i1 %missing, label %fail, label %alloc
alloc:
  %size = zext i32 %need to i64
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %size)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %fail, label %fetch
fetch:
  %got = call i32 @GetEnvironmentVariableA(ptr %name, ptr %buffer, i32 %need)
  %ok = icmp ne i32 %got, 0
  br i1 %ok, label %done, label %free.fail
done:
  ret ptr %buffer
free.fail:
  %ignored.free = call i32 @HeapFree(ptr %heap, i32 0, ptr %buffer)
  br label %fail
fail:
  ret ptr @kith_empty_string
}

define internal ptr @kith_input_line() {
entry:
  %byte.buf = alloca i8, align 1
  %read.n = alloca i32, align 4
  call void @kith_out_flush()
  %handle = call ptr @GetStdHandle(i32 -10)
  %bad = icmp eq ptr %handle, inttoptr (i64 -1 to ptr)
  br i1 %bad, label %fail, label %alloc
alloc:
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 4096)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %fail, label %loop
loop:
  %length = phi i32 [ 0, %alloc ], [ %length.next, %store ], [ %length, %cr ]
  store i32 0, ptr %read.n, align 4
  %ok = call i32 @ReadFile(ptr %handle, ptr %byte.buf, i32 1, ptr %read.n, ptr null)
  %ok.nz = icmp ne i32 %ok, 0
  %got = load i32, ptr %read.n, align 4
  %got.nz = icmp ne i32 %got, 0
  %alive = and i1 %ok.nz, %got.nz
  br i1 %alive, label %inspect, label %after
inspect:
  %ch = load i8, ptr %byte.buf, align 1
  %is.nl = icmp eq i8 %ch, 10
  br i1 %is.nl, label %after, label %crcheck
crcheck:
  %is.cr = icmp eq i8 %ch, 13
  br i1 %is.cr, label %cr, label %room
cr:
  br label %loop
room:
  %full = icmp uge i32 %length, 4095
  br i1 %full, label %after, label %store
store:
  %slot = getelementptr inbounds i8, ptr %buffer, i32 %length
  store i8 %ch, ptr %slot, align 1
  %length.next = add i32 %length, 1
  br label %loop
after:
  %final.length = phi i32 [ %length, %loop ], [ %length, %inspect ], [ %length, %room ]
  %has = icmp ne i32 %final.length, 0
  br i1 %has, label %finish, label %free.empty
finish:
  %nul = getelementptr inbounds i8, ptr %buffer, i32 %final.length
  store i8 0, ptr %nul, align 1
  ret ptr %buffer
free.empty:
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %buffer)
  br label %fail
fail:
  ret ptr @kith_empty_string
}

define internal i64 @kith_string_compare(ptr %left, ptr %right) {
entry:
  %raw = call i32 @kith_byte_order(ptr %left, ptr %right)
  %is.zero = icmp eq i32 %raw, 0
  br i1 %is.zero, label %eq, label %sign
eq:
  ret i64 0
sign:
  %neg = icmp slt i32 %raw, 0
  %result = select i1 %neg, i64 -1, i64 1
  ret i64 %result
}

define internal void @kith_text_free(ptr %text) {
entry:
  %missing = icmp eq ptr %text, null
  br i1 %missing, label %done, label %look
look:
  %fixed = call i1 @kith_is_static(ptr %text)
  br i1 %fixed, label %done, label %free
free:
  %heap = call ptr @GetProcessHeap()
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %text)
  br label %done
done:
  ret void
}

define internal ptr @kith_text_copy(ptr %text) {
entry:
  %fixed = call i1 @kith_is_static(ptr %text)
  br i1 %fixed, label %same, label %copy
same:
  ret ptr %text
copy:
  %copied = call ptr @kith_string_concat(ptr %text, ptr @kith_empty_string)
  ret ptr %copied
}

define internal ptr @kith_text_append(ptr %text, ptr %piece, i32 %temporary) {
entry:
  %joined = call ptr @kith_string_concat(ptr %text, ptr %piece)
  %text.bit = and i32 %temporary, 1
  %free.text = icmp ne i32 %text.bit, 0
  br i1 %free.text, label %first, label %check
first:
  call void @kith_text_free(ptr %text)
  br label %check
check:
  %piece.bit = and i32 %temporary, 2
  %free.piece = icmp ne i32 %piece.bit, 0
  br i1 %free.piece, label %second, label %done
second:
  call void @kith_text_free(ptr %piece)
  br label %done
done:
  ret ptr %joined
}

define internal ptr @kith_string_concat(ptr %left, ptr %right) {
entry:
  %left.len32 = call i32 @lstrlenA(ptr %left)
  %right.len32 = call i32 @lstrlenA(ptr %right)
  %left.len = zext i32 %left.len32 to i64
  %right.len = zext i32 %right.len32 to i64
  %sum = add i64 %left.len, %right.len
  %total = add i64 %sum, 1
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %total)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %fail, label %left.loop
left.loop:
  %li = phi i64 [ 0, %entry ], [ %li.next, %left.body ]
  %ldone = icmp eq i64 %li, %left.len
  br i1 %ldone, label %right.loop, label %left.body
left.body:
  %lsrc = getelementptr inbounds i8, ptr %left, i64 %li
  %ldst = getelementptr inbounds i8, ptr %buffer, i64 %li
  %lch = load i8, ptr %lsrc, align 1
  store i8 %lch, ptr %ldst, align 1
  %li.next = add i64 %li, 1
  br label %left.loop
right.loop:
  %ri = phi i64 [ 0, %left.loop ], [ %ri.next, %right.body ]
  %rdone = icmp eq i64 %ri, %right.len
  br i1 %rdone, label %finish, label %right.body
right.body:
  %rsrc = getelementptr inbounds i8, ptr %right, i64 %ri
  %roff = add i64 %left.len, %ri
  %rdst = getelementptr inbounds i8, ptr %buffer, i64 %roff
  %rch = load i8, ptr %rsrc, align 1
  store i8 %rch, ptr %rdst, align 1
  %ri.next = add i64 %ri, 1
  br label %right.loop
finish:
  %nul = getelementptr inbounds i8, ptr %buffer, i64 %sum
  store i8 0, ptr %nul, align 1
  ret ptr %buffer
fail:
  ret ptr @kith_empty_string
}

define internal ptr @kith_string_slice(ptr %text, i64 %start, i64 %length) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %start.neg = icmp slt i64 %start, 0
  %len.nonpos = icmp sle i64 %length, 0
  %start.past = icmp uge i64 %start, %len
  %bad0 = or i1 %start.neg, %len.nonpos
  %bad = or i1 %bad0, %start.past
  br i1 %bad, label %fail, label %clamp
clamp:
  %remain = sub i64 %len, %start
  %too.long = icmp ugt i64 %length, %remain
  %take = select i1 %too.long, i64 %remain, i64 %length
  %total = add i64 %take, 1
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %total)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %fail, label %copy
copy:
  br label %loop
loop:
  %i = phi i64 [ 0, %copy ], [ %i.next, %loop ]
  %src.off = add i64 %start, %i
  %src = getelementptr inbounds i8, ptr %text, i64 %src.off
  %dst = getelementptr inbounds i8, ptr %buffer, i64 %i
  %ch = load i8, ptr %src, align 1
  store i8 %ch, ptr %dst, align 1
  %i.next = add i64 %i, 1
  %done = icmp eq i64 %i.next, %take
  br i1 %done, label %finish, label %loop
finish:
  %nul = getelementptr inbounds i8, ptr %buffer, i64 %take
  store i8 0, ptr %nul, align 1
  ret ptr %buffer
fail:
  ret ptr @kith_empty_string
}

define internal ptr @kith_string_split(ptr %text, ptr %sep) {
entry:
  %heap = call ptr @GetProcessHeap()
  %sepLen32 = call i32 @lstrlenA(ptr %sep)
  %sepLen = zext i32 %sepLen32 to i64
  %textLen32 = call i32 @lstrlenA(ptr %text)
  %textLen = zext i32 %textLen32 to i64
  %noSep = icmp eq i64 %sepLen, 0
  br i1 %noSep, label %bytes, label %scan
bytes:
  %barray = call ptr @kith_array_make(i64 %textLen, i32 0)
  %barray.null = icmp eq ptr %barray, null
  br i1 %barray.null, label %fail, label %bstore
bstore:
  store i64 %textLen, ptr %barray, align 8
  br label %bloop
bloop:
  %bi = phi i64 [ 0, %bstore ], [ %bi.next, %bcopy ]
  %bdone = icmp eq i64 %bi, %textLen
  br i1 %bdone, label %bok, label %bmake
bmake:
  %bbuf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 2)
  %bbuf.null = icmp eq ptr %bbuf, null
  br i1 %bbuf.null, label %fail, label %bcopy
bcopy:
  %bsrc = getelementptr inbounds i8, ptr %text, i64 %bi
  %bch = load i8, ptr %bsrc, align 1
  store i8 %bch, ptr %bbuf, align 1
  %bnul = getelementptr inbounds i8, ptr %bbuf, i64 1
  store i8 0, ptr %bnul, align 1
  %bint = ptrtoint ptr %bbuf to i64
  %bi.1 = add i64 %bi, 3
  %bslot = getelementptr inbounds i64, ptr %barray, i64 %bi.1
  store i64 %bint, ptr %bslot, align 8
  %bi.next = add i64 %bi, 1
  br label %bloop
bok:
  ret ptr %barray
)LLVM" R"LLVM(
scan:
  br label %cloop
cloop:
  %pos = phi i64 [ 0, %scan ], [ %pos.hit, %chit ], [ %pos.next, %cmiss ]
  %occ = phi i64 [ 0, %scan ], [ %occ.hit, %chit ], [ %occ, %cmiss ]
  %end = add i64 %pos, %sepLen
  %past = icmp ugt i64 %end, %textLen
  br i1 %past, label %sized, label %cmp
cmp:
  br label %kloop
kloop:
  %k = phi i64 [ 0, %cmp ], [ %k.next, %kbyte ]
  %kfull = icmp eq i64 %k, %sepLen
  br i1 %kfull, label %chit, label %kbyte
kbyte:
  %tp = add i64 %pos, %k
  %tsrc = getelementptr inbounds i8, ptr %text, i64 %tp
  %tch = load i8, ptr %tsrc, align 1
  %ssrc = getelementptr inbounds i8, ptr %sep, i64 %k
  %sch = load i8, ptr %ssrc, align 1
  %same = icmp eq i8 %tch, %sch
  %k.next = add i64 %k, 1
  br i1 %same, label %kloop, label %cmiss
chit:
  %pos.hit = add i64 %pos, %sepLen
  %occ.hit = add i64 %occ, 1
  br label %cloop
cmiss:
  %pos.next = add i64 %pos, 1
  br label %cloop
)LLVM" R"LLVM(
sized:
  %pieces = add i64 %occ, 1
  %array = call ptr @kith_array_make(i64 %pieces, i32 0)
  %array.null = icmp eq ptr %array, null
  br i1 %array.null, label %fail, label %fstore
fstore:
  store i64 %pieces, ptr %array, align 8
  br label %floop
floop:
  %fpos = phi i64 [ 0, %fstore ], [ %fpos.hit, %pcopy ], [ %fpos.next, %fbump ]
  %fstart = phi i64 [ 0, %fstore ], [ %fpos.hit, %pcopy ], [ %fstart, %fbump ]
  %fslot = phi i64 [ 0, %fstore ], [ %fslot.next, %pcopy ], [ %fslot, %fbump ]
  %fdone = icmp eq i64 %fslot, %pieces
  br i1 %fdone, label %fok, label %fscan
fscan:
  %fend = add i64 %fpos, %sepLen
  %fpast = icmp ugt i64 %fend, %textLen
  br i1 %fpast, label %frest, label %fcmp
fcmp:
  br label %gloop
gloop:
  %g = phi i64 [ 0, %fcmp ], [ %g.next, %gbyte ]
  %gfull = icmp eq i64 %g, %sepLen
  br i1 %gfull, label %fpiece, label %gbyte
gbyte:
  %gtp = add i64 %fpos, %g
  %gtsrc = getelementptr inbounds i8, ptr %text, i64 %gtp
  %gtch = load i8, ptr %gtsrc, align 1
  %gssrc = getelementptr inbounds i8, ptr %sep, i64 %g
  %gsch = load i8, ptr %gssrc, align 1
  %gsame = icmp eq i8 %gtch, %gsch
  %g.next = add i64 %g, 1
  br i1 %gsame, label %gloop, label %fbump
fbump:
  %fpos.next = add i64 %fpos, 1
  br label %floop
frest:
  br label %fpiece
fpiece:
  %pend = phi i64 [ %fpos, %gloop ], [ %textLen, %frest ]
  %plen = sub i64 %pend, %fstart
  %ptotal = add i64 %plen, 1
  %pbuf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %ptotal)
  %pbuf.null = icmp eq ptr %pbuf, null
  br i1 %pbuf.null, label %fail, label %pcopy
pcopy:
  %psrc = getelementptr inbounds i8, ptr %text, i64 %fstart
  call void @kith_memcpy(ptr %pbuf, ptr %psrc, i64 %plen)
  %pnul = getelementptr inbounds i8, ptr %pbuf, i64 %plen
  store i8 0, ptr %pnul, align 1
  %pint = ptrtoint ptr %pbuf to i64
  %pslot.i = add i64 %fslot, 3
  %pslot = getelementptr inbounds i64, ptr %array, i64 %pslot.i
  store i64 %pint, ptr %pslot, align 8
  %fslot.next = add i64 %fslot, 1
  %fpos.hit = add i64 %pend, %sepLen
  br label %floop
fok:
  ret ptr %array
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal ptr @kith_string_join(ptr %array, ptr %sep) {
entry:
  %heap = call ptr @GetProcessHeap()
  %count = load i64, ptr %array, align 8
  %empty = icmp eq i64 %count, 0
  br i1 %empty, label %blank, label %seplen
seplen:
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8
  %sepLen32 = call i32 @lstrlenA(ptr %sep)
  %sepLen = zext i32 %sepLen32 to i64
  br label %tloop
tloop:
  %ti = phi i64 [ 0, %seplen ], [ %ti.next, %tsize ]
  %total = phi i64 [ 0, %seplen ], [ %total.next, %tsize ]
  %tdone = icmp eq i64 %ti, %count
  br i1 %tdone, label %alloc, label %tsize
tsize:
  %tslot = getelementptr inbounds i64, ptr %items, i64 %ti
  %teint = load i64, ptr %tslot, align 8
  %teptr = inttoptr i64 %teint to ptr
  %telen32 = call i32 @lstrlenA(ptr %teptr)
  %telen = zext i32 %telen32 to i64
  %total.next = add i64 %total, %telen
  %ti.next = add i64 %ti, 1
  br label %tloop
alloc:
  %gaps = sub i64 %count, 1
  %seps = mul i64 %gaps, %sepLen
  %full = add i64 %total, %seps
  %size = add i64 %full, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %blank, label %floop
floop:
  %fi = phi i64 [ 0, %alloc ], [ %fi.next, %fnext ]
  %fdst = phi ptr [ %out, %alloc ], [ %fdst.next, %fnext ]
  %fdone = icmp eq i64 %fi, %count
  br i1 %fdone, label %fin, label %felem
felem:
  %fslot = getelementptr inbounds i64, ptr %items, i64 %fi
  %feint = load i64, ptr %fslot, align 8
  %feptr = inttoptr i64 %feint to ptr
  %felen32 = call i32 @lstrlenA(ptr %feptr)
  %felen = zext i32 %felen32 to i64
  call void @kith_memcpy(ptr %fdst, ptr %feptr, i64 %felen)
  %fdst.e = getelementptr inbounds i8, ptr %fdst, i64 %felen
  %fi.next = add i64 %fi, 1
  %flast = icmp eq i64 %fi.next, %count
  br i1 %flast, label %fnext, label %fsep
fsep:
  call void @kith_memcpy(ptr %fdst.e, ptr %sep, i64 %sepLen)
  %fdst.s = getelementptr inbounds i8, ptr %fdst.e, i64 %sepLen
  br label %fnext
fnext:
  %fdst.next = phi ptr [ %fdst.e, %felem ], [ %fdst.s, %fsep ]
  br label %floop
fin:
  %fend = getelementptr inbounds i8, ptr %out, i64 %full
  store i8 0, ptr %fend, align 1
  ret ptr %out
blank:
  ret ptr @kith_empty_string
}
)LLVM" R"LLVM(
define internal ptr @kith_string_trim(ptr %text) {
entry:
  %heap = call ptr @GetProcessHeap()
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  br label %lead
lead:
  %start = phi i64 [ 0, %entry ], [ %start.next, %lbyte ]
  %ldone = icmp uge i64 %start, %len
  br i1 %ldone, label %ts, label %lbyte
lbyte:
  %lsrc = getelementptr inbounds i8, ptr %text, i64 %start
  %lch = load i8, ptr %lsrc, align 1
  %lblank = icmp ule i8 %lch, 32
  %start.next = add i64 %start, 1
  br i1 %lblank, label %lead, label %ts
ts:
  %keep = phi i64 [ %start, %lead ], [ %start, %lbyte ]
  br label %trail
trail:
  %end = phi i64 [ %len, %ts ], [ %end.next, %tback ]
  %shrink = icmp ugt i64 %end, %keep
  br i1 %shrink, label %tbyte, label %sized
tbyte:
  %end.next = sub i64 %end, 1
  %esrc = getelementptr inbounds i8, ptr %text, i64 %end.next
  %ech = load i8, ptr %esrc, align 1
  %eblank = icmp ule i8 %ech, 32
  br i1 %eblank, label %tback, label %sized
tback:
  br label %trail
sized:
  %fout = phi i64 [ %end, %trail ], [ %end, %tbyte ]
  %tlen = sub i64 %fout, %keep
  %size = add i64 %tlen, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %blank, label %copy
copy:
  %csrc = getelementptr inbounds i8, ptr %text, i64 %keep
  call void @kith_memcpy(ptr %out, ptr %csrc, i64 %tlen)
  %nul = getelementptr inbounds i8, ptr %out, i64 %tlen
  store i8 0, ptr %nul, align 1
  ret ptr %out
blank:
  ret ptr @kith_empty_string
}

define internal i64 @kith_string_has(ptr %text, ptr %needle) {
entry:
  %nlen32 = call i32 @lstrlenA(ptr %needle)
  %nlen = zext i32 %nlen32 to i64
  %tlen32 = call i32 @lstrlenA(ptr %text)
  %tlen = zext i32 %tlen32 to i64
  %empty = icmp eq i64 %nlen, 0
  br i1 %empty, label %yes, label %cmp
cmp:
  %toolong = icmp ugt i64 %nlen, %tlen
  br i1 %toolong, label %no, label %scan
scan:
  br label %pos
pos:
  %p = phi i64 [ 0, %scan ], [ %p.next, %miss ]
  %end = add i64 %p, %nlen
  %past = icmp ugt i64 %end, %tlen
  br i1 %past, label %no, label %inner
inner:
  br label %k
k:
  %i = phi i64 [ 0, %inner ], [ %i.next, %kbyte ]
  %full = icmp eq i64 %i, %nlen
  br i1 %full, label %yes, label %kbyte
kbyte:
  %tp = add i64 %p, %i
  %tsrc = getelementptr inbounds i8, ptr %text, i64 %tp
  %tch = load i8, ptr %tsrc, align 1
  %nsrc = getelementptr inbounds i8, ptr %needle, i64 %i
  %nch = load i8, ptr %nsrc, align 1
  %same = icmp eq i8 %tch, %nch
  %i.next = add i64 %i, 1
  br i1 %same, label %k, label %miss
miss:
  %p.next = add i64 %p, 1
  br label %pos
yes:
  ret i64 1
no:
  ret i64 0
}
)LLVM" R"LLVM(
define internal ptr @kith_string_upper(ptr %text) {
entry:
  %heap = call ptr @GetProcessHeap()
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %size = add i64 %len, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %store ]
  %done = icmp eq i64 %i, %len
  br i1 %done, label %fin, label %load
load:
  %src = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %src, align 1
  %lo = icmp uge i8 %ch, 97
  %hi = icmp ule i8 %ch, 122
  %fold = and i1 %lo, %hi
  %up = sub i8 %ch, 32
  %pick = select i1 %fold, i8 %up, i8 %ch
  br label %store
store:
  %dst = getelementptr inbounds i8, ptr %out, i64 %i
  store i8 %pick, ptr %dst, align 1
  %i.next = add i64 %i, 1
  br label %loop
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %len
  store i8 0, ptr %nul, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_string_lower(ptr %text) {
entry:
  %heap = call ptr @GetProcessHeap()
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %size = add i64 %len, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %store ]
  %done = icmp eq i64 %i, %len
  br i1 %done, label %fin, label %load
load:
  %src = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %src, align 1
  %lo = icmp uge i8 %ch, 65
  %hi = icmp ule i8 %ch, 90
  %fold = and i1 %lo, %hi
  %down = add i8 %ch, 32
  %pick = select i1 %fold, i8 %down, i8 %ch
  br label %store
store:
  %dst = getelementptr inbounds i8, ptr %out, i64 %i
  store i8 %pick, ptr %dst, align 1
  %i.next = add i64 %i, 1
  br label %loop
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %len
  store i8 0, ptr %nul, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal void @kith_print_i64(i64 %value) {
entry:
  %buffer = alloca [32 x i8], align 1
  %end = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 31
  store i8 0, ptr %end, align 1
  %negative = icmp slt i64 %value, 0
  %negated = sub i64 0, %value
  %magnitude = select i1 %negative, i64 %negated, i64 %value
  br label %digit.loop
digit.loop:
  %current = phi i64 [ %magnitude, %entry ], [ %quotient, %digit.loop ]
  %index = phi i64 [ 31, %entry ], [ %next.index, %digit.loop ]
  %quotient = udiv i64 %current, 10
  %remainder = urem i64 %current, 10
  %next.index = sub i64 %index, 1
  %digit.int = add i64 %remainder, 48
  %digit = trunc i64 %digit.int to i8
  %digit.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %next.index
  store i8 %digit, ptr %digit.ptr, align 1
  %done = icmp eq i64 %quotient, 0
  br i1 %done, label %digit.done, label %digit.loop
digit.done:
  %digits.start = phi i64 [ %next.index, %digit.loop ]
  %sign.index = sub i64 %digits.start, 1
  br i1 %negative, label %sign, label %no.sign
sign:
  %sign.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %sign.index
  store i8 45, ptr %sign.ptr, align 1
  br label %print
no.sign:
  br label %print
print:
  %start.index = phi i64 [ %sign.index, %sign ], [ %digits.start, %no.sign ]
  %start.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %start.index
  call void @kith_print(ptr %start.ptr)
  ret void
}

define internal void @kith_print_err_i64(i64 %value) {
entry:
  %buffer = alloca [32 x i8], align 1
  %end = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 31
  store i8 0, ptr %end, align 1
  %negative = icmp slt i64 %value, 0
  %negated = sub i64 0, %value
  %magnitude = select i1 %negative, i64 %negated, i64 %value
  br label %digit.loop
digit.loop:
  %current = phi i64 [ %magnitude, %entry ], [ %quotient, %digit.loop ]
  %index = phi i64 [ 31, %entry ], [ %next.index, %digit.loop ]
  %quotient = udiv i64 %current, 10
  %remainder = urem i64 %current, 10
  %next.index = sub i64 %index, 1
  %digit.int = add i64 %remainder, 48
  %digit = trunc i64 %digit.int to i8
  %digit.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %next.index
  store i8 %digit, ptr %digit.ptr, align 1
  %done = icmp eq i64 %quotient, 0
  br i1 %done, label %digit.done, label %digit.loop
digit.done:
  %digits.start = phi i64 [ %next.index, %digit.loop ]
  %sign.index = sub i64 %digits.start, 1
  br i1 %negative, label %sign, label %no.sign
sign:
  %sign.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %sign.index
  store i8 45, ptr %sign.ptr, align 1
  br label %print
no.sign:
  br label %print
print:
  %start.index = phi i64 [ %sign.index, %sign ], [ %digits.start, %no.sign ]
  %start.ptr = getelementptr inbounds [32 x i8], ptr %buffer, i64 0, i64 %start.index
  call void @kith_print_err(ptr %start.ptr)
  ret void
}

define internal ptr @kith_write_digits(ptr %at, i64 %value, i64 %least) {
entry:
  br label %count
count:
  %n = phi i64 [ %value, %entry ], [ %n.next, %count ]
  %digits = phi i64 [ 0, %entry ], [ %digits.next, %count ]
  %n.next = udiv i64 %n, 10
  %digits.next = add i64 %digits, 1
  %counted = icmp eq i64 %n.next, 0
  br i1 %counted, label %sized, label %count
sized:
  %short = icmp ult i64 %digits.next, %least
  %width = select i1 %short, i64 %least, i64 %digits.next
  %end = getelementptr inbounds i8, ptr %at, i64 %width
  br label %fill
fill:
  %v = phi i64 [ %value, %sized ], [ %v.next, %fill ]
  %p = phi ptr [ %end, %sized ], [ %p.next, %fill ]
  %p.next = getelementptr inbounds i8, ptr %p, i64 -1
  %d = urem i64 %v, 10
  %c = add i64 %d, 48
  %ch = trunc i64 %c to i8
  store i8 %ch, ptr %p.next, align 1
  %v.next = udiv i64 %v, 10
  %filled = icmp eq ptr %p.next, %at
  br i1 %filled, label %written, label %fill
written:
  ret ptr %end
}

define internal i64 @kith_float_text(double %x, ptr %out) {
entry:
  %limbs = alloca [40 x i64], align 8
  %bits = bitcast double %x to i64
  %negative = icmp slt i64 %bits, 0
  %exponent = and i64 %bits, 9218868437227405312
  %special = icmp eq i64 %exponent, 9218868437227405312
  br i1 %special, label %special.value, label %finite
special.value:
  %mantissa = and i64 %bits, 4503599627370495
  %nan = icmp ne i64 %mantissa, 0
  br i1 %nan, label %not.number, label %infinite
not.number:
  store i32 7233902, ptr %out, align 1
  ret i64 3
infinite:
  br i1 %negative, label %below, label %above
below:
  store i32 1718511917, ptr %out, align 1
  %below.end = getelementptr inbounds i8, ptr %out, i64 4
  store i8 0, ptr %below.end, align 1
  ret i64 4
above:
  store i32 6712937, ptr %out, align 1
  ret i64 3
finite:
  %sign = zext i1 %negative to i64
  store i8 45, ptr %out, align 1
  %start = getelementptr inbounds i8, ptr %out, i64 %sign
  %magnitude = call double @llvm.fabs.f64(double %x)
  %large = fcmp oge double %magnitude, 1.000000e+18
  br i1 %large, label %wide, label %narrow
narrow:
  %whole = fptoui double %magnitude to i64
  %whole.fp = uitofp i64 %whole to double
  %fraction = fsub double %magnitude, %whole.fp
  %scaled.base = fmul double %fraction, 1.000000e+09
  %scaled.fp = fadd double %scaled.base, 5.000000e-01
  %scaled = fptoui double %scaled.fp to i64
  %carry = icmp eq i64 %scaled, 1000000000
  %whole.next = add i64 %whole, 1
  %whole.final = select i1 %carry, i64 %whole.next, i64 %whole
  %fraction.final = select i1 %carry, i64 0, i64 %scaled
  %narrow.end = call ptr @kith_write_digits(ptr %start, i64 %whole.final, i64 1)
  br label %point
wide:
  %biased = lshr i64 %exponent, 52
  %shift.total = sub i64 %biased, 1075
  %low = and i64 %bits, 4503599627370495
  %significand = or i64 %low, 4503599627370496
  %limb0 = urem i64 %significand, 1000000000
  %limb1 = udiv i64 %significand, 1000000000
  %slot0 = getelementptr inbounds i64, ptr %limbs, i64 0
  store i64 %limb0, ptr %slot0, align 8
  %slot1 = getelementptr inbounds i64, ptr %limbs, i64 1
  store i64 %limb1, ptr %slot1, align 8
  br label %grow
grow:
  %remaining = phi i64 [ %shift.total, %wide ], [ %remaining.next, %grown ]
  %count = phi i64 [ 2, %wide ], [ %count.next, %grown ]
  %more = icmp sgt i64 %remaining, 0
  br i1 %more, label %grow.step, label %print.wide
grow.step:
  %big.step = icmp ugt i64 %remaining, 29
  %step = select i1 %big.step, i64 29, i64 %remaining
  %remaining.next = sub i64 %remaining, %step
  br label %limb
limb:
  %index = phi i64 [ 0, %grow.step ], [ %index.next, %limb ]
  %carry.in = phi i64 [ 0, %grow.step ], [ %carry.out, %limb ]
  %limb.slot = getelementptr inbounds i64, ptr %limbs, i64 %index
  %limb.value = load i64, ptr %limb.slot, align 8
  %shifted = shl i64 %limb.value, %step
  %total = add i64 %shifted, %carry.in
  %kept = urem i64 %total, 1000000000
  %carry.out = udiv i64 %total, 1000000000
  store i64 %kept, ptr %limb.slot, align 8
  %index.next = add i64 %index, 1
  %limbs.left = icmp ult i64 %index.next, %count
  br i1 %limbs.left, label %limb, label %spill
spill:
  %spills = icmp ne i64 %carry.out, 0
  br i1 %spills, label %append, label %grown
append:
  %new.slot = getelementptr inbounds i64, ptr %limbs, i64 %count
  store i64 %carry.out, ptr %new.slot, align 8
  %count.grown = add i64 %count, 1
  br label %grown
grown:
  %count.next = phi i64 [ %count, %spill ], [ %count.grown, %append ]
  br label %grow
print.wide:
  %top.index = sub i64 %count, 1
  %top.slot = getelementptr inbounds i64, ptr %limbs, i64 %top.index
  %top = load i64, ptr %top.slot, align 8
  %top.end = call ptr @kith_write_digits(ptr %start, i64 %top, i64 1)
  br label %lower
lower:
  %lower.index = phi i64 [ %top.index, %print.wide ], [ %lower.next, %lower.body ]
  %cursor = phi ptr [ %top.end, %print.wide ], [ %cursor.next, %lower.body ]
  %lower.more = icmp ugt i64 %lower.index, 0
  br i1 %lower.more, label %lower.body, label %wide.done
lower.body:
  %lower.next = sub i64 %lower.index, 1
  %lower.slot = getelementptr inbounds i64, ptr %limbs, i64 %lower.next
  %lower.value = load i64, ptr %lower.slot, align 8
  %cursor.next = call ptr @kith_write_digits(ptr %cursor, i64 %lower.value, i64 9)
  br label %lower
wide.done:
  br label %point
point:
  %end = phi ptr [ %narrow.end, %narrow ], [ %cursor, %wide.done ]
  %part = phi i64 [ %fraction.final, %narrow ], [ 0, %wide.done ]
  store i8 46, ptr %end, align 1
  %part.start = getelementptr inbounds i8, ptr %end, i64 1
  %part.end = call ptr @kith_write_digits(ptr %part.start, i64 %part, i64 9)
  %trimmed = call ptr @kith_trim_fraction(ptr %part.start, ptr %part.end)
  store i8 0, ptr %trimmed, align 1
  %trimmed.int = ptrtoint ptr %trimmed to i64
  %out.int = ptrtoint ptr %out to i64
  %length = sub i64 %trimmed.int, %out.int
  ret i64 %length
}

define internal ptr @kith_trim_fraction(ptr %start, ptr %end) {
entry:
  %least = getelementptr inbounds i8, ptr %start, i64 1
  br label %back
back:
  %p = phi ptr [ %end, %entry ], [ %p.prev, %back.step ]
  %at.least = icmp ule ptr %p, %least
  br i1 %at.least, label %done.min, label %check
check:
  %before = getelementptr inbounds i8, ptr %p, i64 -1
  %c = load i8, ptr %before, align 1
  %zero = icmp eq i8 %c, 48
  br i1 %zero, label %back.step, label %done
back.step:
  %p.prev = getelementptr inbounds i8, ptr %p, i64 -1
  br label %back
done.min:
  ret ptr %least
done:
  ret ptr %p
}

define internal void @kith_print_f64(double %value) {
entry:
  %buffer = alloca [352 x i8], align 1
  %length = call i64 @kith_float_text(double %value, ptr %buffer)
  call void @kith_print(ptr %buffer)
  ret void
}
)LLVM" R"LLVM(

define internal void @kith_print_err_f64(double %value) {
entry:
  %buffer = alloca [352 x i8], align 1
  %length = call i64 @kith_float_text(double %value, ptr %buffer)
  call void @kith_print_err(ptr %buffer)
  ret void
}

define internal void @kith_print_f64_2(double %value) {
entry:
  %whole = fptoui double %value to i64
  %whole.fp = uitofp i64 %whole to double
  %fraction = fsub double %value, %whole.fp
  %scaled.base = fmul double %fraction, 1.000000e+02
  %scaled.fp = fadd double %scaled.base, 5.000000e-01
  %scaled = fptoui double %scaled.fp to i64
  %carry = icmp eq i64 %scaled, 100
  %whole.next = add i64 %whole, 1
  %whole.final = select i1 %carry, i64 %whole.next, i64 %whole
  %fraction.final = select i1 %carry, i64 0, i64 %scaled
  call void @kith_print_i64(i64 %whole.final)
  call void @kith_print(ptr getelementptr inbounds ([2 x i8], ptr @kith_decimal, i64 0, i64 0))
  %needs.leading.zero = icmp ult i64 %fraction.final, 10
  br i1 %needs.leading.zero, label %leading.zero, label %fraction.print
leading.zero:
  call void @kith_print(ptr getelementptr inbounds ([2 x i8], ptr @kith_zero, i64 0, i64 0))
  br label %fraction.print
fraction.print:
  call void @kith_print_i64(i64 %fraction.final)
  ret void
}

define internal i64 @kith_time_ticks() {
entry:
  %counter = alloca i64, align 8
  %ignored = call i32 @QueryPerformanceCounter(ptr %counter)
  %value = load i64, ptr %counter, align 8
  ret i64 %value
}

define internal i64 @kith_time_frequency() {
entry:
  %counter = alloca i64, align 8
  %current = load i64, ptr @kith_qpc_frequency, align 8
  %missing = icmp eq i64 %current, 0
  br i1 %missing, label %query, label %ready
query:
  %ignored = call i32 @QueryPerformanceFrequency(ptr %counter)
  %frequency = load i64, ptr %counter, align 8
  store i64 %frequency, ptr @kith_qpc_frequency, align 8
  br label %ready
ready:
  %value = phi i64 [ %current, %entry ], [ %frequency, %query ]
  ret i64 %value
}

define internal i64 @kith_time_nanos() {
entry:
  %ticks = call i64 @kith_time_ticks()
  %frequency = call i64 @kith_time_frequency()
  %seconds = udiv i64 %ticks, %frequency
  %remainder = urem i64 %ticks, %frequency
  %seconds.ns = mul i64 %seconds, 1000000000
  %remainder.ns = mul i64 %remainder, 1000000000
  %fraction.ns = udiv i64 %remainder.ns, %frequency
  %result = add i64 %seconds.ns, %fraction.ns
  ret i64 %result
}

define internal i64 @kith_time_micros() {
entry:
  %ticks = call i64 @kith_time_ticks()
  %frequency = call i64 @kith_time_frequency()
  %seconds = udiv i64 %ticks, %frequency
  %remainder = urem i64 %ticks, %frequency
  %seconds.us = mul i64 %seconds, 1000000
  %remainder.us = mul i64 %remainder, 1000000
  %fraction.us = udiv i64 %remainder.us, %frequency
  %result = add i64 %seconds.us, %fraction.us
  ret i64 %result
}

define internal void @kith_timer_start(i64 %unit) {
entry:
  %ticks = call i64 @kith_time_ticks()
  store i64 %ticks, ptr @kith_timer_start_tick, align 8
  store i64 %unit, ptr @kith_timer_unit, align 8
  ret void
}

define internal void @kith_timer_stop() {
entry:
  %now = call i64 @kith_time_ticks()
  %start = load i64, ptr @kith_timer_start_tick, align 8
  %elapsed = sub i64 %now, %start
  %frequency = call i64 @kith_time_frequency()
  %unit = load i64, ptr @kith_timer_unit, align 8
  call void @kith_print(ptr getelementptr inbounds ([10 x i8], ptr @kith_timer_prefix, i64 0, i64 0))
  switch i64 %unit, label %milliseconds [
    i64 2, label %seconds
    i64 3, label %nanoseconds
  ]
milliseconds:
  %elapsed.fp = uitofp i64 %elapsed to double
  %frequency.fp = uitofp i64 %frequency to double
  %seconds.fp = fdiv double %elapsed.fp, %frequency.fp
  %milliseconds.fp = fmul double %seconds.fp, 0x408F400000000000
  call void @kith_print_f64_2(double %milliseconds.fp)
  call void @kith_print(ptr getelementptr inbounds ([6 x i8], ptr @kith_timer_ms_suffix, i64 0, i64 0))
  ret void
seconds:
  %seconds.elapsed = uitofp i64 %elapsed to double
  %seconds.frequency = uitofp i64 %frequency to double
  %seconds.value = fdiv double %seconds.elapsed, %seconds.frequency
  call void @kith_print_f64_2(double %seconds.value)
  call void @kith_print(ptr getelementptr inbounds ([5 x i8], ptr @kith_timer_s_suffix, i64 0, i64 0))
  ret void
nanoseconds:
  %whole.seconds = udiv i64 %elapsed, %frequency
  %remainder.ticks = urem i64 %elapsed, %frequency
  %whole.ns = mul i64 %whole.seconds, 1000000000
  %remainder.scaled = mul i64 %remainder.ticks, 1000000000
  %fraction.ns = udiv i64 %remainder.scaled, %frequency
  %total.ns = add i64 %whole.ns, %fraction.ns
  call void @kith_print_i64(i64 %total.ns)
  call void @kith_print(ptr getelementptr inbounds ([6 x i8], ptr @kith_timer_ns_suffix, i64 0, i64 0))
  ret void
}

define ptr @memset(ptr %dst, i32 %val, i64 %len) nobuiltin {
entry:
  %byte = trunc i32 %val to i8
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %fill ]
  %more = icmp ult i64 %index, %len
  br i1 %more, label %fill, label %done
fill:
  %slot = getelementptr inbounds i8, ptr %dst, i64 %index
  store i8 %byte, ptr %slot, align 1
  %next = add i64 %index, 1
  br label %loop
done:
  ret ptr %dst
}

define ptr @memcpy(ptr %dst, ptr %src, i64 %len) nobuiltin {
entry:
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %copy ]
  %more = icmp ult i64 %index, %len
  br i1 %more, label %copy, label %done
copy:
  %from = getelementptr inbounds i8, ptr %src, i64 %index
  %to = getelementptr inbounds i8, ptr %dst, i64 %index
  %byte = load i8, ptr %from, align 1
  store i8 %byte, ptr %to, align 1
  %next = add i64 %index, 1
  br label %loop
done:
  ret ptr %dst
}

define internal void @kith_memcpy(ptr %destination, ptr %source, i64 %bytes) {
entry:
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %copy ]
  %more = icmp ult i64 %index, %bytes
  br i1 %more, label %copy, label %done
copy:
  %src.ptr = getelementptr inbounds i8, ptr %source, i64 %index
  %dst.ptr = getelementptr inbounds i8, ptr %destination, i64 %index
  %byte = load i8, ptr %src.ptr, align 1
  store i8 %byte, ptr %dst.ptr, align 1
  %next = add i64 %index, 1
  br label %loop
done:
  ret void
}

define internal void @kith_memset(ptr %destination, i64 %bytes) {
entry:
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %clear ]
  %more = icmp ult i64 %index, %bytes
  br i1 %more, label %clear, label %done
clear:
  %dst.ptr = getelementptr inbounds i8, ptr %destination, i64 %index
  store i8 0, ptr %dst.ptr, align 1
  %next = add i64 %index, 1
  br label %loop
done:
  ret void
}

define internal void @kith_memfill(ptr %destination, i64 %bytes, i64 %value) {
entry:
  %byte = trunc i64 %value to i8
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %fill ]
  %more = icmp ult i64 %index, %bytes
  br i1 %more, label %fill, label %done
fill:
  %slot = getelementptr inbounds i8, ptr %destination, i64 %index
  store i8 %byte, ptr %slot, align 1
  %next = add i64 %index, 1
  br label %loop
done:
  ret void
}
)LLVM" R"LLVM(
define internal ptr @kith_array_make(i64 %count, i32 %zeroed) {
entry:
  %heap = call ptr @GetProcessHeap()
  %words = add i64 %count, 3
  %bytes = shl i64 %words, 3
  %array = call ptr @HeapAlloc(ptr %heap, i32 %zeroed, i64 %bytes)
  %failed = icmp eq ptr %array, null
  br i1 %failed, label %done, label %fill
fill:
  store i64 %count, ptr %array, align 8, !tbaa !2
  %items = getelementptr inbounds i64, ptr %array, i64 3
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  store ptr %items, ptr %items.slot, align 8, !tbaa !2
  %room.slot = getelementptr inbounds i64, ptr %array, i64 2
  store i64 %count, ptr %room.slot, align 8, !tbaa !2
  br label %done
done:
  ret ptr %array
}

define internal ptr @kith_array_grow(ptr %array, i64 %needed) noinline {
entry:
  %heap = call ptr @GetProcessHeap()
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8, !tbaa !2
  %room.slot = getelementptr inbounds i64, ptr %array, i64 2
  %room = load i64, ptr %room.slot, align 8, !tbaa !2
  %double = shl i64 %room, 1
  %roomy = add i64 %double, 4
  %enough = icmp uge i64 %roomy, %needed
  %next = select i1 %enough, i64 %roomy, i64 %needed
  %bytes = shl i64 %next, 3
  %own = getelementptr inbounds i64, ptr %array, i64 3
  %inside = icmp eq ptr %items, %own
  br i1 %inside, label %move, label %extend
move:
  %moved = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %bytes)
  %move.failed = icmp eq ptr %moved, null
  br i1 %move.failed, label %fail, label %copy
copy:
  %count = load i64, ptr %array, align 8, !tbaa !2
  %used = shl i64 %count, 3
  call void @kith_memcpy(ptr %moved, ptr %items, i64 %used)
  br label %store
extend:
  %extended = call ptr @HeapReAlloc(ptr %heap, i32 0, ptr %items, i64 %bytes)
  %extend.failed = icmp eq ptr %extended, null
  br i1 %extend.failed, label %fail, label %store
store:
  %fresh = phi ptr [ %moved, %copy ], [ %extended, %extend ]
  store ptr %fresh, ptr %items.slot, align 8, !tbaa !2
  store i64 %next, ptr %room.slot, align 8, !tbaa !2
  ret ptr %fresh
fail:
  ret ptr null
}

define internal ptr @kith_array_reserve(ptr %array, i64 %needed) {
entry:
  %room.slot = getelementptr inbounds i64, ptr %array, i64 2
  %room = load i64, ptr %room.slot, align 8, !tbaa !2
  %fits = icmp uge i64 %room, %needed
  br i1 %fits, label %ready, label %grow
ready:
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8, !tbaa !2
  ret ptr %items
grow:
  %grown = call ptr @kith_array_grow(ptr %array, i64 %needed)
  ret ptr %grown
}

define internal ptr @kith_array_push(ptr %array, i64 %value) {
entry:
  %count = load i64, ptr %array, align 8, !tbaa !2
  %next = add i64 %count, 1
  %items = call ptr @kith_array_reserve(ptr %array, i64 %next)
  %failed = icmp eq ptr %items, null
  br i1 %failed, label %fail, label %store
store:
  %slot = getelementptr inbounds i64, ptr %items, i64 %count
  store i64 %value, ptr %slot, align 8, !tbaa !4
  store i64 %next, ptr %array, align 8, !tbaa !2
  ret ptr %array
fail:
  ret ptr null
}

define internal void @kith_array_free(ptr %array) {
entry:
  %heap = call ptr @GetProcessHeap()
  %missing = icmp eq ptr %array, null
  br i1 %missing, label %done, label %look
look:
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8
  %own = getelementptr inbounds i64, ptr %array, i64 3
  %inside = icmp eq ptr %items, %own
  br i1 %inside, label %header, label %outside
outside:
  %ignored.items = call i32 @HeapFree(ptr %heap, i32 0, ptr %items)
  br label %header
header:
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %array)
  br label %done
done:
  ret void
}

define internal i64 @kith_array_pop(ptr %array, i64 %kind) {
entry:
  %len = load i64, ptr %array, align 8
  %empty = icmp eq i64 %len, 0
  br i1 %empty, label %blank, label %take
take:
  %next = sub i64 %len, 1
  store i64 %next, ptr %array, align 8, !tbaa !2
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8, !tbaa !2
  %slot = getelementptr inbounds i64, ptr %items, i64 %next
  %bits = load i64, ptr %slot, align 8, !tbaa !4
  ret i64 %bits
blank:
  %wantstr = icmp ne i64 %kind, 0
  br i1 %wantstr, label %str, label %zero
str:
  %ptr = ptrtoint ptr @kith_empty_string to i64
  ret i64 %ptr
zero:
  ret i64 0
}
)LLVM" R"LLVM(
define internal ptr @kith_array_concat(ptr %a, ptr %b) {
entry:
  %lena = load i64, ptr %a, align 8
  %lenb = load i64, ptr %b, align 8
  %grown = add i64 %lena, %lenb
  %items = call ptr @kith_array_reserve(ptr %a, i64 %grown)
  %failed = icmp eq ptr %items, null
  br i1 %failed, label %fail, label %store
store:
  %slot = getelementptr inbounds i64, ptr %items, i64 %lena
  %src.slot = getelementptr inbounds i64, ptr %b, i64 1
  %src = load ptr, ptr %src.slot, align 8
  %copy = shl i64 %lenb, 3
  call void @kith_memcpy(ptr %slot, ptr %src, i64 %copy)
  store i64 %grown, ptr %a, align 8
  ret ptr %a
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal ptr @kith_file_list(ptr %path) {
entry:
  %heap = call ptr @GetProcessHeap()
  %len32 = call i32 @lstrlenA(ptr %path)
  %len = zext i32 %len32 to i64
  %empty = icmp eq i64 %len, 0
  br i1 %empty, label %blank, label %tail
tail:
  %last.i = sub i64 %len, 1
  %last.p = getelementptr inbounds i8, ptr %path, i64 %last.i
  %last = load i8, ptr %last.p, align 1
  %isback = icmp eq i8 %last, 92
  %isslash = icmp eq i8 %last, 47
  %trailed = or i1 %isback, %isslash
  %seplen = select i1 %trailed, i64 1, i64 2
  %patlen = add i64 %len, %seplen
  %patsize = add i64 %patlen, 1
  %pat = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %patsize)
  %pat.null = icmp eq ptr %pat, null
  br i1 %pat.null, label %fail, label %pbuild
pbuild:
  call void @kith_memcpy(ptr %pat, ptr %path, i64 %len)
  %sepdst = getelementptr inbounds i8, ptr %pat, i64 %len
  br i1 %trailed, label %star1, label %star2
star1:
  store i8 42, ptr %sepdst, align 1
  br label %nul
star2:
  store i8 92, ptr %sepdst, align 1
  %secdst = getelementptr inbounds i8, ptr %sepdst, i64 1
  store i8 42, ptr %secdst, align 1
  br label %nul
nul:
  %nulat = getelementptr inbounds i8, ptr %pat, i64 %patlen
  store i8 0, ptr %nulat, align 1
  br label %scan
scan:
  %h = call ptr @FindFirstFileA(ptr %pat, ptr @kith_find_data)
  %bad = icmp eq ptr %h, inttoptr (i64 -1 to ptr)
  br i1 %bad, label %blank, label %count
count:
  %cnt = phi i64 [ 0, %scan ], [ %cnt.next, %next ]
  br label %check
check:
  %c0 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 44), align 1
  %c1 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 45), align 1
  %c2 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 46), align 1
  %dot0 = icmp eq i8 %c0, 46
  %nul1 = icmp eq i8 %c1, 0
  %dot1 = icmp eq i8 %c1, 46
  %nul2 = icmp eq i8 %c2, 0
  %t1 = and i1 %dot1, %nul2
  %t2 = or i1 %nul1, %t1
  %skip = and i1 %dot0, %t2
  %cnt.hit = add i64 %cnt, 1
  %cnt.next = select i1 %skip, i64 %cnt, i64 %cnt.hit
  br label %next
next:
  %more = call i32 @FindNextFileA(ptr %h, ptr @kith_find_data)
  %ok = icmp ne i32 %more, 0
  br i1 %ok, label %count, label %done
done:
  call i32 @FindClose(ptr %h)
  %out = call ptr @kith_array_make(i64 %cnt.next, i32 0)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %zero
zero:
  store i64 0, ptr %out, align 8
  %h2 = call ptr @FindFirstFileA(ptr %pat, ptr @kith_find_data)
  %bad2 = icmp eq ptr %h2, inttoptr (i64 -1 to ptr)
  br i1 %bad2, label %shrunk, label %fill
fill:
  %slot = load i64, ptr %out, align 8
  %over = icmp uge i64 %slot, %cnt.next
  br i1 %over, label %bump, label %dcheck
dcheck:
  %d0 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 44), align 1
  %d1 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 45), align 1
  %d2 = load i8, ptr getelementptr inbounds ([320 x i8], ptr @kith_find_data, i64 0, i64 46), align 1
  %e0 = icmp eq i8 %d0, 46
  %n1 = icmp eq i8 %d1, 0
  %e1 = icmp eq i8 %d1, 46
  %n2 = icmp eq i8 %d2, 0
  %u1 = and i1 %e1, %n2
  %u2 = or i1 %n1, %u1
  %skip2 = and i1 %e0, %u2
  br i1 %skip2, label %bump, label %take
take:
  %name = getelementptr inbounds [320 x i8], ptr @kith_find_data, i64 0, i64 44
  %nlen32 = call i32 @lstrlenA(ptr %name)
  %nlen = zext i32 %nlen32 to i64
  %nsize = add i64 %nlen, 1
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %nsize)
  %buf.null = icmp eq ptr %buf, null
  br i1 %buf.null, label %noclose, label %copy
copy:
  call void @kith_memcpy(ptr %buf, ptr %name, i64 %nlen)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %nlen
  store i8 0, ptr %nnul, align 1
  %sloti = add i64 %slot, 3
  %dest = getelementptr i64, ptr %out, i64 %sloti
  %bufint = ptrtoint ptr %buf to i64
  store i64 %bufint, ptr %dest, align 8
  %slot.next = add i64 %slot, 1
  store i64 %slot.next, ptr %out, align 8
  br label %bump
bump:
  %more2 = call i32 @FindNextFileA(ptr %h2, ptr @kith_find_data)
  %ok2 = icmp ne i32 %more2, 0
  br i1 %ok2, label %fill, label %fin
fin:
  call i32 @FindClose(ptr %h2)
  ret ptr %out
shrunk:
  store i64 0, ptr %out, align 8
  ret ptr %out
noclose:
  call i32 @FindClose(ptr %h2)
  br label %fail
blank:
  %bare = call ptr @kith_array_make(i64 0, i32 0)
  %bare.null = icmp eq ptr %bare, null
  br i1 %bare.null, label %fail, label %zeroed
zeroed:
  store i64 0, ptr %bare, align 8
  ret ptr %bare
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal ptr @kith_string_repeat(ptr %text, i64 %count) {
entry:
  %heap = call ptr @GetProcessHeap()
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %live = icmp sgt i64 %count, 0
  %has.text = icmp ne i64 %len, 0
  %go = and i1 %live, %has.text
  br i1 %go, label %size, label %blank
size:
  %total = mul i64 %len, %count
  %room = add i64 %total, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %room)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %blank, label %loop
loop:
  %i = phi i64 [ 0, %size ], [ %i.next, %copy ]
  %done = icmp eq i64 %i, %count
  br i1 %done, label %fin, label %copy
copy:
  %off = mul i64 %i, %len
  %dst = getelementptr inbounds i8, ptr %out, i64 %off
  call void @kith_memcpy(ptr %dst, ptr %text, i64 %len)
  %i.next = add i64 %i, 1
  br label %loop
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %total
  store i8 0, ptr %nul, align 1
  ret ptr %out
blank:
  ret ptr @kith_empty_string
}

define internal ptr @kith_array_slice(ptr %array, i64 %start, i64 %length) {
entry:
  %count = load i64, ptr %array, align 8
  %neg = icmp slt i64 %start, 0
  %nolead = icmp sle i64 %length, 0
  %past = icmp uge i64 %start, %count
  %bad0 = or i1 %neg, %nolead
  %bad = or i1 %bad0, %past
  br i1 %bad, label %blank, label %clamp
clamp:
  %remain = sub i64 %count, %start
  %toolong = icmp ugt i64 %length, %remain
  %take = select i1 %toolong, i64 %remain, i64 %length
  %out = call ptr @kith_array_make(i64 %take, i32 0)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %fill
fill:
  store i64 %take, ptr %out, align 8
  %copy = shl i64 %take, 3
  %dst = getelementptr inbounds i64, ptr %out, i64 3
  %items.slot = getelementptr inbounds i64, ptr %array, i64 1
  %items = load ptr, ptr %items.slot, align 8
  %src = getelementptr inbounds i64, ptr %items, i64 %start
  call void @kith_memcpy(ptr %dst, ptr %src, i64 %copy)
  ret ptr %out
blank:
  %bare = call ptr @kith_array_make(i64 0, i32 0)
  %bare.null = icmp eq ptr %bare, null
  br i1 %bare.null, label %fail, label %zero
zero:
  store i64 0, ptr %bare, align 8
  ret ptr %bare
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal ptr @kith_string_replace(ptr %text, ptr %old, ptr %part) {
entry:
  %heap = call ptr @GetProcessHeap()
  %oldLen32 = call i32 @lstrlenA(ptr %old)
  %oldLen = zext i32 %oldLen32 to i64
  %newLen32 = call i32 @lstrlenA(ptr %part)
  %newLen = zext i32 %newLen32 to i64
  %textLen32 = call i32 @lstrlenA(ptr %text)
  %textLen = zext i32 %textLen32 to i64
  %noOld = icmp eq i64 %oldLen, 0
  br i1 %noOld, label %copyall, label %scan
copyall:
  %csize = add i64 %textLen, 1
  %cbuf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %csize)
  %cbuf.null = icmp eq ptr %cbuf, null
  br i1 %cbuf.null, label %fail, label %ccopy
ccopy:
  call void @kith_memcpy(ptr %cbuf, ptr %text, i64 %textLen)
  %cnul = getelementptr inbounds i8, ptr %cbuf, i64 %textLen
  store i8 0, ptr %cnul, align 1
  ret ptr %cbuf
scan:
  br label %count
count:
  %pos = phi i64 [ 0, %scan ], [ %pos.hit, %hit ], [ %pos.next, %miss ]
  %occ = phi i64 [ 0, %scan ], [ %occ.hit, %hit ], [ %occ, %miss ]
  %end = add i64 %pos, %oldLen
  %past = icmp ugt i64 %end, %textLen
  br i1 %past, label %sized, label %inner
inner:
  br label %k
k:
  %i = phi i64 [ 0, %inner ], [ %i.next, %kbyte ]
  %full = icmp eq i64 %i, %oldLen
  br i1 %full, label %hit, label %kbyte
kbyte:
  %tp = add i64 %pos, %i
  %tsrc = getelementptr inbounds i8, ptr %text, i64 %tp
  %tch = load i8, ptr %tsrc, align 1
  %osrc = getelementptr inbounds i8, ptr %old, i64 %i
  %och = load i8, ptr %osrc, align 1
  %same = icmp eq i8 %tch, %och
  %i.next = add i64 %i, 1
  br i1 %same, label %k, label %miss
hit:
  %pos.hit = add i64 %pos, %oldLen
  %occ.hit = add i64 %occ, 1
  br label %count
miss:
  %pos.next = add i64 %pos, 1
  br label %count
sized:
  %grow = sub i64 %newLen, %oldLen
  %extra = mul i64 %grow, %occ
  %total = add i64 %textLen, %extra
  %room = add i64 %total, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %room)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %fill
fill:
  %fpos = phi i64 [ 0, %sized ], [ %fpos.next, %byte ], [ %fpos.e, %emit ]
  %fdst = phi ptr [ %out, %sized ], [ %fdst.next, %byte ], [ %fdst.e, %emit ]
  %fend = add i64 %fpos, %oldLen
  %fpast = icmp ugt i64 %fend, %textLen
  br i1 %fpast, label %rest, label %finner
finner:
  br label %g
g:
  %gi = phi i64 [ 0, %finner ], [ %gi.next, %gbyte ]
  %gfull = icmp eq i64 %gi, %oldLen
  br i1 %gfull, label %emit, label %gbyte
gbyte:
  %gtp = add i64 %fpos, %gi
  %gtsrc = getelementptr inbounds i8, ptr %text, i64 %gtp
  %gtch = load i8, ptr %gtsrc, align 1
  %gssrc = getelementptr inbounds i8, ptr %old, i64 %gi
  %gsch = load i8, ptr %gssrc, align 1
  %gsame = icmp eq i8 %gtch, %gsch
  %gi.next = add i64 %gi, 1
  br i1 %gsame, label %g, label %byte
byte:
  %bsrc = getelementptr inbounds i8, ptr %text, i64 %fpos
  %bch = load i8, ptr %bsrc, align 1
  store i8 %bch, ptr %fdst, align 1
  %fdst.next = getelementptr inbounds i8, ptr %fdst, i64 1
  %fpos.next = add i64 %fpos, 1
  br label %fill
emit:
  call void @kith_memcpy(ptr %fdst, ptr %part, i64 %newLen)
  %fdst.e = getelementptr inbounds i8, ptr %fdst, i64 %newLen
  %fpos.e = add i64 %fpos, %oldLen
  %more = icmp ult i64 %fpos.e, %textLen
  br i1 %more, label %fill, label %fin
rest:
  %tail = sub i64 %textLen, %fpos
  %rsrc = getelementptr inbounds i8, ptr %text, i64 %fpos
  call void @kith_memcpy(ptr %fdst, ptr %rsrc, i64 %tail)
  %fdst.t = getelementptr inbounds i8, ptr %fdst, i64 %tail
  br label %fin
fin:
  %fdone = phi ptr [ %fdst.e, %emit ], [ %fdst.t, %rest ]
  store i8 0, ptr %fdone, align 1
  ret ptr %out
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal i64 @kith_string_find(ptr %text, ptr %needle) {
entry:
  %nlen32 = call i32 @lstrlenA(ptr %needle)
  %nlen = zext i32 %nlen32 to i64
  %tlen32 = call i32 @lstrlenA(ptr %text)
  %tlen = zext i32 %tlen32 to i64
  %empty = icmp eq i64 %nlen, 0
  br i1 %empty, label %zero, label %cmp
cmp:
  %toolong = icmp ugt i64 %nlen, %tlen
  br i1 %toolong, label %missed, label %scan
scan:
  br label %pos
pos:
  %p = phi i64 [ 0, %scan ], [ %p.next, %miss ]
  %end = add i64 %p, %nlen
  %past = icmp ugt i64 %end, %tlen
  br i1 %past, label %missed, label %inner
inner:
  br label %k
k:
  %i = phi i64 [ 0, %inner ], [ %i.next, %kbyte ]
  %full = icmp eq i64 %i, %nlen
  br i1 %full, label %hit, label %kbyte
kbyte:
  %tp = add i64 %p, %i
  %tsrc = getelementptr inbounds i8, ptr %text, i64 %tp
  %tch = load i8, ptr %tsrc, align 1
  %nsrc = getelementptr inbounds i8, ptr %needle, i64 %i
  %nch = load i8, ptr %nsrc, align 1
  %same = icmp eq i8 %tch, %nch
  %i.next = add i64 %i, 1
  br i1 %same, label %k, label %miss
hit:
  ret i64 %p
miss:
  %p.next = add i64 %p, 1
  br label %pos
zero:
  ret i64 0
missed:
  ret i64 -1
}

define internal i64 @kith_string_starts_with(ptr %text, ptr %part) {
entry:
  %tlen32 = call i32 @lstrlenA(ptr %text)
  %tlen = zext i32 %tlen32 to i64
  %plen32 = call i32 @lstrlenA(ptr %part)
  %plen = zext i32 %plen32 to i64
  %toolong = icmp ugt i64 %plen, %tlen
  br i1 %toolong, label %zero, label %check
check:
  %empty = icmp eq i64 %plen, 0
  br i1 %empty, label %one, label %cmp
cmp:
  %diff = call i64 @kith_memcmp(ptr %text, ptr %part, i64 %plen)
  %same = icmp eq i64 %diff, 0
  %result = zext i1 %same to i64
  ret i64 %result
one:
  ret i64 1
zero:
  ret i64 0
}

define internal i64 @kith_string_ends_with(ptr %text, ptr %part) {
entry:
  %tlen32 = call i32 @lstrlenA(ptr %text)
  %tlen = zext i32 %tlen32 to i64
  %plen32 = call i32 @lstrlenA(ptr %part)
  %plen = zext i32 %plen32 to i64
  %toolong = icmp ugt i64 %plen, %tlen
  br i1 %toolong, label %zero, label %check
check:
  %empty = icmp eq i64 %plen, 0
  br i1 %empty, label %one, label %cmp
cmp:
  %off = sub i64 %tlen, %plen
  %start = getelementptr inbounds i8, ptr %text, i64 %off
  %diff = call i64 @kith_memcmp(ptr %start, ptr %part, i64 %plen)
  %same = icmp eq i64 %diff, 0
  %result = zext i1 %same to i64
  ret i64 %result
one:
  ret i64 1
zero:
  ret i64 0
}

define internal ptr @kith_string_chars(ptr %text) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @kith_array_make(i64 %len, i32 0)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %setup
setup:
  store i64 %len, ptr %out, align 8
  br label %fill
fill:
  %i = phi i64 [ 0, %setup ], [ %i.next, %copy ]
  %done = icmp uge i64 %i, %len
  br i1 %done, label %fin, label %take
take:
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 2)
  %null.buf = icmp eq ptr %buf, null
  br i1 %null.buf, label %partial, label %copy
copy:
  %src = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %src, align 1
  store i8 %ch, ptr %buf, align 1
  %nnul = getelementptr inbounds i8, ptr %buf, i64 1
  store i8 0, ptr %nnul, align 1
  %sloti = add i64 %i, 3
  %dest = getelementptr i64, ptr %out, i64 %sloti
  %bufint = ptrtoint ptr %buf to i64
  store i64 %bufint, ptr %dest, align 8
  %i.next = add i64 %i, 1
  br label %fill
partial:
  store i64 %i, ptr %out, align 8
  ret ptr %out
fin:
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_char_at(ptr %text, i64 %index, ptr %place) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %inside = icmp ult i64 %index, %len
  br i1 %inside, label %good, label %bad
bad:
  call void @kith_char_index_fail(ptr %place, i64 %index, i64 %len)
  unreachable
good:
  %heap = call ptr @GetProcessHeap()
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 2)
  %src = getelementptr inbounds i8, ptr %text, i64 %index
  %ch = load i8, ptr %src, align 1
  store i8 %ch, ptr %buf, align 1
  %nul = getelementptr inbounds i8, ptr %buf, i64 1
  store i8 0, ptr %nul, align 1
  ret ptr %buf
}

define internal ptr @kith_net_handle(i64 %index) {
entry:
  %bad.lo = icmp eq i64 %index, 0
  %bad.hi = icmp ugt i64 %index, 1024
  %bad = or i1 %bad.lo, %bad.hi
  br i1 %bad, label %zero, label %load
load:
  %slot = sub i64 %index, 1
  %addr = getelementptr inbounds [1024 x i64], ptr @kith_net_table, i64 0, i64 %slot
  %raw = load i64, ptr %addr, align 8
  %sock = inttoptr i64 %raw to ptr
  %gone = icmp eq ptr %sock, null
  br i1 %gone, label %zero, label %have
have:
  ret ptr %sock
zero:
  ret ptr null
}

define internal i64 @kith_net_store(ptr %sock) {
entry:
  %bad = icmp eq ptr %sock, null
  br i1 %bad, label %zero, label %scan
scan:
  call void @kith_shared_enter()
  br label %loop
loop:
  %i = phi i64 [ 1, %scan ], [ %i.next, %next ]
  %over = icmp ugt i64 %i, 1024
  br i1 %over, label %full, label %check
full:
  call void @kith_shared_leave()
  br label %zero
check:
  %slot = sub i64 %i, 1
  %addr = getelementptr inbounds [1024 x i64], ptr @kith_net_table, i64 0, i64 %slot
  %raw = load i64, ptr %addr, align 8
  %free = icmp eq i64 %raw, 0
  br i1 %free, label %take, label %next
next:
  %i.next = add i64 %i, 1
  br label %loop
take:
  %bits = ptrtoint ptr %sock to i64
  store i64 %bits, ptr %addr, align 8
  call void @kith_shared_leave()
  ret i64 %i
zero:
  ret i64 0
}

define internal i64 @kith_net_connect(ptr %host, i64 %port) {
entry:
  %wsa = alloca [512 x i8], align 8
  %hints = alloca [48 x i8], align 8
  %res.slot = alloca ptr, align 8
  %started = call i32 @WSAStartup(i32 514, ptr %wsa)
  %ok.start = icmp eq i32 %started, 0
  br i1 %ok.start, label %zloop.pre, label %zero
zloop.pre:
  br label %zloop
zloop:
  %z = phi i64 [ 0, %zloop.pre ], [ %z.next, %zbody ]
  %zmore = icmp ult i64 %z, 48
  br i1 %zmore, label %zbody, label %lookup
zbody:
  %zp = getelementptr inbounds [48 x i8], ptr %hints, i64 0, i64 %z
  store i8 0, ptr %zp, align 1
  %z.next = add i64 %z, 1
  br label %zloop
lookup:
  %fam.ptr = getelementptr inbounds [48 x i8], ptr %hints, i64 0, i64 4
  store i32 2, ptr %fam.ptr, align 4
  store ptr null, ptr %res.slot, align 8
  %err = call i32 @getaddrinfo(ptr %host, ptr null, ptr %hints, ptr %res.slot)
  %ok.dns = icmp eq i32 %err, 0
  br i1 %ok.dns, label %socket, label %cleanup.zero
socket:
  %sock = call ptr @socket(i32 2, i32 1, i32 6)
  %bad.sock = icmp eq ptr %sock, inttoptr (i64 -1 to ptr)
  br i1 %bad.sock, label %cleanup.res.zero, label %setport
setport:
  %res = load ptr, ptr %res.slot, align 8
  %sa = call ptr @kith_addrinfo_address(ptr %res)
  %port.ptr = getelementptr inbounds i8, ptr %sa, i64 2
  %port16 = trunc i64 %port to i16
  %swapped = call i16 @llvm.bswap.i16(i16 %port16)
  store i16 %swapped, ptr %port.ptr, align 2
  %len.ptr = getelementptr inbounds i8, ptr %res, i64 16
  %len = load i32, ptr %len.ptr, align 4
  %ok = call i32 @connect(ptr %sock, ptr %sa, i32 %len)
  %good = icmp eq i32 %ok, 0
  br i1 %good, label %connected, label %close.zero
connected:
  call void @freeaddrinfo(ptr %res)
  %index = call i64 @kith_net_store(ptr %sock)
  ret i64 %index
close.zero:
  %c0 = call i32 @closesocket(ptr %sock)
  br label %cleanup.res.zero
cleanup.res.zero:
  %res2 = load ptr, ptr %res.slot, align 8
  %has = icmp ne ptr %res2, null
  br i1 %has, label %free.then.zero, label %clean.zero
free.then.zero:
  call void @freeaddrinfo(ptr %res2)
  br label %clean.zero
clean.zero:
  %done = call i32 @WSACleanup()
  br label %zero
cleanup.zero:
  %done2 = call i32 @WSACleanup()
  br label %zero
zero:
  ret i64 0
}

define internal i64 @kith_net_send(i64 %index, ptr %text) {
entry:
  %sock = call ptr @kith_net_handle(i64 %index)
  %missing = icmp eq ptr %sock, null
  br i1 %missing, label %zero, label %send
send:
  %len32 = call i32 @lstrlenA(ptr %text)
  %ok = call i32 @send(ptr %sock, ptr %text, i32 %len32, i32 0)
  %bad = icmp slt i32 %ok, 0
  br i1 %bad, label %zero, label %done
done:
  %count = zext i32 %ok to i64
  ret i64 %count
zero:
  ret i64 0
}

define internal ptr @kith_net_recv(i64 %index) {
entry:
  %sock = call ptr @kith_net_handle(i64 %index)
  %missing = icmp eq ptr %sock, null
  br i1 %missing, label %empty, label %grab
grab:
  %heap = call ptr @GetProcessHeap()
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 65536)
  %null.buf = icmp eq ptr %buf, null
  br i1 %null.buf, label %empty, label %read
read:
  %got32 = call i32 @recv(ptr %sock, ptr %buf, i32 65536, i32 0)
  %closed = icmp sle i32 %got32, 0
  br i1 %closed, label %free.empty, label %finish
finish:
  %got = zext i32 %got32 to i64
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %got
  store i8 0, ptr %nnul, align 1
  ret ptr %buf
free.empty:
  %freed = call i32 @HeapFree(ptr %heap, i32 0, ptr %buf)
  br label %empty
empty:
  ret ptr @kith_empty_string
}

define internal i64 @kith_net_listen_or_stop(i64 %port) {
entry:
  %server = call i64 @kith_net_listen(i64 %port)
  %failed = icmp eq i64 %server, 0
  br i1 %failed, label %stop, label %done
stop:
  call void @kith_print_err(ptr @kith_listen_fail_head)
  call void @kith_print_err_i64(i64 %port)
  call void @kith_print_err(ptr @kith_listen_fail_tail)
  call void @kith_exit(i32 1)
  unreachable
done:
  ret i64 %server
}

define internal i64 @kith_net_reply(i64 %index, ptr %text) {
entry:
  %length.narrow = call i32 @lstrlenA(ptr %text)
  %length = zext i32 %length.narrow to i64
  %digits = call ptr @kith_string_from_int(i64 %length)
  %head = call ptr @kith_string_concat(ptr @kith_reply_head, ptr %digits)
  %header = call ptr @kith_string_concat(ptr %head, ptr @kith_reply_tail)
  %message = call ptr @kith_string_concat(ptr %header, ptr %text)
  %sent = call i64 @kith_net_send(i64 %index, ptr %message)
  %closed = call i64 @kith_net_close(i64 %index)
  ret i64 %sent
}

define internal i64 @kith_net_close(i64 %index) {
entry:
  %sock = call ptr @kith_net_handle(i64 %index)
  %missing = icmp eq ptr %sock, null
  br i1 %missing, label %zero, label %clear
clear:
  %slot = sub i64 %index, 1
  %addr = getelementptr inbounds [1024 x i64], ptr @kith_net_table, i64 0, i64 %slot
  store i64 0, ptr %addr, align 8
  %ok = call i32 @closesocket(ptr %sock)
  %good = icmp eq i32 %ok, 0
  %result = zext i1 %good to i64
  ret i64 %result
zero:
  ret i64 0
}

define internal i64 @kith_net_listen(i64 %port) {
entry:
  %wsa = alloca [512 x i8], align 8
  %sa = alloca [16 x i8], align 2
  %started = call i32 @WSAStartup(i32 514, ptr %wsa)
  %ok.start = icmp eq i32 %started, 0
  br i1 %ok.start, label %socket, label %zero
socket:
  %sock = call ptr @socket(i32 2, i32 1, i32 6)
  %bad.sock = icmp eq ptr %sock, inttoptr (i64 -1 to ptr)
  br i1 %bad.sock, label %cleanup.zero, label %bind
bind:
  %fam.ptr = getelementptr inbounds [16 x i8], ptr %sa, i64 0, i64 0
  store i16 2, ptr %fam.ptr, align 2
  %port16 = trunc i64 %port to i16
  %swapped = call i16 @llvm.bswap.i16(i16 %port16)
  %port.ptr = getelementptr inbounds [16 x i8], ptr %sa, i64 0, i64 2
  store i16 %swapped, ptr %port.ptr, align 2
  %addr.ptr = getelementptr inbounds [16 x i8], ptr %sa, i64 0, i64 4
  store i32 0, ptr %addr.ptr, align 4
  %tail.ptr = getelementptr inbounds [16 x i8], ptr %sa, i64 0, i64 8
  store i64 0, ptr %tail.ptr, align 8
  %bound = call i32 @bind(ptr %sock, ptr %sa, i32 16)
  %ok.bind = icmp eq i32 %bound, 0
  br i1 %ok.bind, label %listen, label %close.zero
listen:
  %heard = call i32 @listen(ptr %sock, i32 128)
  %ok.hear = icmp eq i32 %heard, 0
  br i1 %ok.hear, label %store, label %close.zero
store:
  %index = call i64 @kith_net_store(ptr %sock)
  ret i64 %index
close.zero:
  %c0 = call i32 @closesocket(ptr %sock)
  br label %cleanup.zero
cleanup.zero:
  %done = call i32 @WSACleanup()
  br label %zero
zero:
  ret i64 0
}

define internal i64 @kith_net_accept(i64 %index) {
entry:
  %sock = call ptr @kith_net_handle(i64 %index)
  %missing = icmp eq ptr %sock, null
  br i1 %missing, label %zero, label %take
take:
  %peer = call ptr @accept(ptr %sock, ptr null, ptr null)
  %bad.peer = icmp eq ptr %peer, inttoptr (i64 -1 to ptr)
  br i1 %bad.peer, label %zero, label %store
store:
  %slot.index = call i64 @kith_net_store(ptr %peer)
  %full = icmp eq i64 %slot.index, 0
  br i1 %full, label %shut.zero, label %fin
fin:
  ret i64 %slot.index
shut.zero:
  %c0 = call i32 @closesocket(ptr %peer)
  br label %zero
zero:
  ret i64 0
}

)LLVM" R"LLVM(

define internal ptr @kith_string_encode_hex(ptr %text) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %outlen = shl i64 %len, 1
  %size = add i64 %outlen, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %loop.pre
loop.pre:
  br label %loop
loop:
  %i = phi i64 [ 0, %loop.pre ], [ %i.next, %take ]
  %done = icmp uge i64 %i, %len
  br i1 %done, label %fin, label %take
take:
  %src = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %src, align 1
  %b = zext i8 %ch to i64
  %hi = lshr i64 %b, 4
  %lo = and i64 %b, 15
  %hi.dig = icmp ult i64 %hi, 10
  %hi.vd = add i64 %hi, 48
  %hi.va = add i64 %hi, 87
  %hi.v = select i1 %hi.dig, i64 %hi.vd, i64 %hi.va
  %lo.dig = icmp ult i64 %lo, 10
  %lo.vd = add i64 %lo, 48
  %lo.va = add i64 %lo, 87
  %lo.v = select i1 %lo.dig, i64 %lo.vd, i64 %lo.va
  %o = shl i64 %i, 1
  %d0 = getelementptr inbounds i8, ptr %out, i64 %o
  %hi.8 = trunc i64 %hi.v to i8
  store i8 %hi.8, ptr %d0, align 1
  %o.1 = add i64 %o, 1
  %d1 = getelementptr inbounds i8, ptr %out, i64 %o.1
  %lo.8 = trunc i64 %lo.v to i8
  store i8 %lo.8, ptr %d1, align 1
  %i.next = add i64 %i, 1
  br label %loop
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %outlen
  store i8 0, ptr %nul, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_string_decode_hex(ptr %text) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %odd = and i64 %len, 1
  %bad.len = icmp ne i64 %odd, 0
  br i1 %bad.len, label %blank, label %setup
setup:
  %outlen = lshr i64 %len, 1
  %size = add i64 %outlen, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill.pre
fill.pre:
  br label %fill
fill:
  %i = phi i64 [ 0, %fill.pre ], [ %i.next, %store ]
  %done = icmp uge i64 %i, %outlen
  br i1 %done, label %fin, label %take
take:
  %p = shl i64 %i, 1
  %p.1 = add i64 %p, 1
  %h0.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %h0.ch = load i8, ptr %h0.ptr, align 1
  %h0 = zext i8 %h0.ch to i64
  %h1.ptr = getelementptr inbounds i8, ptr %text, i64 %p.1
  %h1.ch = load i8, ptr %h1.ptr, align 1
  %h1 = zext i8 %h1.ch to i64
  %h0.09 = icmp ult i64 %h0, 58
  %h0.ge0 = icmp uge i64 %h0, 48
  %h0.is09 = and i1 %h0.ge0, %h0.09
  %h0.v09 = sub i64 %h0, 48
  %h0.geA = icmp uge i64 %h0, 65
  %h0.leF = icmp ult i64 %h0, 71
  %h0.isAF = and i1 %h0.geA, %h0.leF
  %h0.vAF = sub i64 %h0, 55
  %h0.gea = icmp uge i64 %h0, 97
  %h0.lef = icmp ult i64 %h0, 103
  %h0.isaf = and i1 %h0.gea, %h0.lef
  %h0.vaf = sub i64 %h0, 87
  %h0.ok1 = or i1 %h0.is09, %h0.isAF
  %h0.ok = or i1 %h0.ok1, %h0.isaf
  %h0.v1 = select i1 %h0.is09, i64 %h0.v09, i64 -1
  %h0.v2 = select i1 %h0.isAF, i64 %h0.vAF, i64 %h0.v1
  %h0.v = select i1 %h0.isaf, i64 %h0.vaf, i64 %h0.v2
  %h1.09 = icmp ult i64 %h1, 58
  %h1.ge0 = icmp uge i64 %h1, 48
  %h1.is09 = and i1 %h1.ge0, %h1.09
  %h1.v09 = sub i64 %h1, 48
  %h1.geA = icmp uge i64 %h1, 65
  %h1.leF = icmp ult i64 %h1, 71
  %h1.isAF = and i1 %h1.geA, %h1.leF
  %h1.vAF = sub i64 %h1, 55
  %h1.gea = icmp uge i64 %h1, 97
  %h1.lef = icmp ult i64 %h1, 103
  %h1.isaf = and i1 %h1.gea, %h1.lef
  %h1.vaf = sub i64 %h1, 87
  %h1.ok1 = or i1 %h1.is09, %h1.isAF
  %h1.ok = or i1 %h1.ok1, %h1.isaf
  %h1.v1 = select i1 %h1.is09, i64 %h1.v09, i64 -1
  %h1.v2 = select i1 %h1.isAF, i64 %h1.vAF, i64 %h1.v1
  %h1.v = select i1 %h1.isaf, i64 %h1.vaf, i64 %h1.v2
  %bad.0 = icmp eq i64 %h0.v, -1
  %bad.1 = icmp eq i64 %h1.v, -1
  %bad = or i1 %bad.0, %bad.1
  br i1 %bad, label %free.blank, label %store
store:
  %b.hi = shl i64 %h0.v, 4
  %b = or i64 %b.hi, %h1.v
  %b.8 = trunc i64 %b to i8
  %dst = getelementptr inbounds i8, ptr %out, i64 %i
  store i8 %b.8, ptr %dst, align 1
  %i.next = add i64 %i, 1
  br label %fill
free.blank:
  %heapb = call ptr @GetProcessHeap()
  %freed = call i32 @HeapFree(ptr %heapb, i32 0, ptr %out)
  br label %blank
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %outlen
  store i8 0, ptr %nul, align 1
  ret ptr %out
blank:
  ret ptr @kith_empty_string
fail:
  ret ptr null
}

define internal i64 @kith_b64_digit(i64 %c) {
entry:
  %is.up = icmp ult i64 %c, 26
  %v.up = add i64 %c, 65
  %ge.lo = icmp uge i64 %c, 26
  %lt.lo = icmp ult i64 %c, 52
  %is.lo = and i1 %ge.lo, %lt.lo
  %v.lo = add i64 %c, 71
  %ge.d = icmp uge i64 %c, 52
  %lt.d = icmp ult i64 %c, 62
  %is.dig = and i1 %ge.d, %lt.d
  %v.dig = sub i64 %c, 4
  %is.plus = icmp eq i64 %c, 62
  %v1 = select i1 %is.up, i64 %v.up, i64 47
  %v2 = select i1 %is.lo, i64 %v.lo, i64 %v1
  %v3 = select i1 %is.dig, i64 %v.dig, i64 %v2
  %v = select i1 %is.plus, i64 43, i64 %v3
  ret i64 %v
}

define internal i64 @kith_b64_value(i8 %ch) {
entry:
  %c = zext i8 %ch to i64
  %ge.u = icmp uge i64 %c, 65
  %lt.u = icmp ult i64 %c, 91
  %is.up = and i1 %ge.u, %lt.u
  %v.up = sub i64 %c, 65
  %ge.l = icmp uge i64 %c, 97
  %lt.l = icmp ult i64 %c, 123
  %is.lo = and i1 %ge.l, %lt.l
  %v.lo = sub i64 %c, 71
  %ge.d = icmp uge i64 %c, 48
  %lt.d = icmp ult i64 %c, 58
  %is.dig = and i1 %ge.d, %lt.d
  %v.dig = add i64 %c, 4
  %is.plus = icmp eq i64 %c, 43
  %is.slash = icmp eq i64 %c, 47
  %is.pad = icmp eq i64 %c, 61
  %ok.up = or i1 %is.up, %is.lo
  %ok.d = or i1 %ok.up, %is.dig
  %ok.p = or i1 %ok.d, %is.plus
  %ok.s = or i1 %ok.p, %is.slash
  %ok = or i1 %ok.s, %is.pad
  %v1 = select i1 %is.up, i64 %v.up, i64 0
  %v2 = select i1 %is.lo, i64 %v.lo, i64 %v1
  %v3 = select i1 %is.dig, i64 %v.dig, i64 %v2
  %v4 = select i1 %is.plus, i64 62, i64 %v3
  %v5 = select i1 %is.slash, i64 63, i64 %v4
  %result = select i1 %ok, i64 %v5, i64 -1
  ret i64 %result
}

define internal ptr @kith_string_encode64(ptr %text) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %groups.p = add i64 %len, 2
  %groups = udiv i64 %groups.p, 3
  %outlen = shl i64 %groups, 2
  %size = add i64 %outlen, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %loop.pre
loop.pre:
  br label %loop
loop:
  %i = phi i64 [ 0, %loop.pre ], [ %i.next, %next ]
  %o = phi i64 [ 0, %loop.pre ], [ %o.next, %next ]
  %done = icmp uge i64 %i, %len
  br i1 %done, label %fin, label %load
load:
  %rem = sub i64 %len, %i
  %b0.ptr = getelementptr inbounds i8, ptr %text, i64 %i
  %b0.8 = load i8, ptr %b0.ptr, align 1
  %b0 = zext i8 %b0.8 to i64
  %i.1 = add i64 %i, 1
  %b1.ptr = getelementptr inbounds i8, ptr %text, i64 %i.1
  %b1.8 = load i8, ptr %b1.ptr, align 1
  %b1 = zext i8 %b1.8 to i64
  %i.2 = add i64 %i, 2
  %over.2 = icmp uge i64 %i.2, %len
  %idx.2 = select i1 %over.2, i64 %len, i64 %i.2
  %b2.ptr = getelementptr inbounds i8, ptr %text, i64 %idx.2
  %b2.8 = load i8, ptr %b2.ptr, align 1
  %b2 = zext i8 %b2.8 to i64
  %b0.hi = lshr i64 %b0, 2
  %c0 = call i64 @kith_b64_digit(i64 %b0.hi)
  %b0.lo = and i64 %b0, 3
  %c1.a = shl i64 %b0.lo, 4
  %b1.hi = lshr i64 %b1, 4
  %c1.b = or i64 %c1.a, %b1.hi
  %c1 = call i64 @kith_b64_digit(i64 %c1.b)
  %b1.lo = and i64 %b1, 15
  %c2.a = shl i64 %b1.lo, 2
  %b2.hi = lshr i64 %b2, 6
  %c2.b = or i64 %c2.a, %b2.hi
  %c2 = call i64 @kith_b64_digit(i64 %c2.b)
  %c3.b = and i64 %b2, 63
  %c3 = call i64 @kith_b64_digit(i64 %c3.b)
  %d0 = getelementptr inbounds i8, ptr %out, i64 %o
  %d0.8 = trunc i64 %c0 to i8
  store i8 %d0.8, ptr %d0, align 1
  %o.1 = add i64 %o, 1
  %d1 = getelementptr inbounds i8, ptr %out, i64 %o.1
  %d1.8 = trunc i64 %c1 to i8
  store i8 %d1.8, ptr %d1, align 1
  %o.2 = add i64 %o, 2
  %pad.2 = icmp eq i64 %rem, 1
  br i1 %pad.2, label %put.pad2, label %put.c2
put.pad2:
  %q2 = getelementptr inbounds i8, ptr %out, i64 %o.2
  store i8 61, ptr %q2, align 1
  br label %put.c3.pad
put.c2:
  %d2 = getelementptr inbounds i8, ptr %out, i64 %o.2
  %d2.8 = trunc i64 %c2 to i8
  store i8 %d2.8, ptr %d2, align 1
  br label %put.c3
put.c3:
  %o.3 = add i64 %o, 3
  %pad.1 = icmp eq i64 %rem, 2
  br i1 %pad.1, label %put.pad1, label %put.c3v
put.pad1:
  %q3 = getelementptr inbounds i8, ptr %out, i64 %o.3
  store i8 61, ptr %q3, align 1
  br label %next
put.c3.pad:
  %o.3b = add i64 %o, 3
  %q3b = getelementptr inbounds i8, ptr %out, i64 %o.3b
  store i8 61, ptr %q3b, align 1
  br label %next
put.c3v:
  %d3 = getelementptr inbounds i8, ptr %out, i64 %o.3
  %d3.8 = trunc i64 %c3 to i8
  store i8 %d3.8, ptr %d3, align 1
  br label %next
next:
  %i.next = add i64 %i, 3
  %o.next = add i64 %o, 4
  br label %loop
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %outlen
  store i8 0, ptr %nul, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_string_decode64(ptr %text) {
entry:
  %pad.slot = alloca i64, align 8
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %empty = icmp eq i64 %len, 0
  br i1 %empty, label %blank, label %modulo
modulo:
  %rem4 = and i64 %len, 3
  %bad.len = icmp ne i64 %rem4, 0
  br i1 %bad.len, label %blank, label %scan.pre
scan.pre:
  br label %scan
scan:
  %f = phi i64 [ 0, %scan.pre ], [ %f.next, %scan.next ]
  %past = icmp uge i64 %f, %len
  br i1 %past, label %novalidate, label %probe
probe:
  %ch.ptr = getelementptr inbounds i8, ptr %text, i64 %f
  %ch = load i8, ptr %ch.ptr, align 1
  %is.pad = icmp eq i8 %ch, 61
  br i1 %is.pad, label %validate, label %scan.next
scan.next:
  %f.next = add i64 %f, 1
  br label %scan
novalidate:
  store i64 0, ptr %pad.slot, align 8
  br label %sized
validate:
  %pad.len = sub i64 %len, %f
  %too.much = icmp ugt i64 %pad.len, 2
  br i1 %too.much, label %blank, label %check.last
check.last:
  %is.one = icmp eq i64 %pad.len, 1
  br i1 %is.one, label %store.pad, label %check.two
check.two:
  %last = sub i64 %len, 1
  %last.ptr = getelementptr inbounds i8, ptr %text, i64 %last
  %last.ch = load i8, ptr %last.ptr, align 1
  %last.pad = icmp eq i8 %last.ch, 61
  br i1 %last.pad, label %store.pad, label %blank
store.pad:
  store i64 %pad.len, ptr %pad.slot, align 8
  br label %sized
sized:
  %quads = lshr i64 %len, 2
  %full = shl i64 %quads, 1
  %rawlen = add i64 %full, %quads
  %pad.here = load i64, ptr %pad.slot, align 8
  %outlen = sub i64 %rawlen, %pad.here
  %size = add i64 %outlen, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill.pre
fill.pre:
  br label %fill
fill:
  %p = phi i64 [ 0, %fill.pre ], [ %p.next, %adv.2 ]
  %w = phi i64 [ 0, %fill.pre ], [ %w.2u, %adv.2 ]
  %over = icmp uge i64 %p, %len
  br i1 %over, label %fin, label %take
take:
  %v0.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %v0.ch = load i8, ptr %v0.ptr, align 1
  %v0 = call i64 @kith_b64_value(i8 %v0.ch)
  %p.1 = add i64 %p, 1
  %v1.ptr = getelementptr inbounds i8, ptr %text, i64 %p.1
  %v1.ch = load i8, ptr %v1.ptr, align 1
  %v1 = call i64 @kith_b64_value(i8 %v1.ch)
  %p.2 = add i64 %p, 2
  %v2.ptr = getelementptr inbounds i8, ptr %text, i64 %p.2
  %v2.ch = load i8, ptr %v2.ptr, align 1
  %v2 = call i64 @kith_b64_value(i8 %v2.ch)
  %p.3 = add i64 %p, 3
  %v3.ptr = getelementptr inbounds i8, ptr %text, i64 %p.3
  %v3.ch = load i8, ptr %v3.ptr, align 1
  %v3 = call i64 @kith_b64_value(i8 %v3.ch)
  %bad.0 = icmp eq i64 %v0, -1
  %bad.1 = icmp eq i64 %v1, -1
  %bad.2 = icmp eq i64 %v2, -1
  %bad.3 = icmp eq i64 %v3, -1
  %bad.a = or i1 %bad.0, %bad.1
  %bad.b = or i1 %bad.a, %bad.2
  %bad = or i1 %bad.b, %bad.3
  br i1 %bad, label %free.blank, label %emit
emit:
  %b0.a = shl i64 %v0, 2
  %b0.b = lshr i64 %v1, 4
  %b0 = or i64 %b0.a, %b0.b
  %b0.8 = trunc i64 %b0 to i8
  %d0 = getelementptr inbounds i8, ptr %out, i64 %w
  store i8 %b0.8, ptr %d0, align 1
  %w.1 = add i64 %w, 1
  %b1.a = shl i64 %v1, 4
  %b1.m = and i64 %b1.a, 255
  %v2.hi = lshr i64 %v2, 2
  %b1 = or i64 %b1.m, %v2.hi
  %b1.8 = trunc i64 %b1 to i8
  %room.1 = icmp ult i64 %w.1, %outlen
  br i1 %room.1, label %emit.1, label %adv.1
emit.1:
  %d1 = getelementptr inbounds i8, ptr %out, i64 %w.1
  store i8 %b1.8, ptr %d1, align 1
  br label %adv.1
adv.1:
  %w.1p1 = add i64 %w.1, 1
  %c2 = select i1 %room.1, i64 %w.1p1, i64 %w.1
  %b2.a = shl i64 %v2, 6
  %b2.m = and i64 %b2.a, 255
  %b2 = or i64 %b2.m, %v3
  %b2.8 = trunc i64 %b2 to i8
  %room.2 = icmp ult i64 %c2, %outlen
  br i1 %room.2, label %emit.2, label %adv.2
emit.2:
  %d2 = getelementptr inbounds i8, ptr %out, i64 %c2
  store i8 %b2.8, ptr %d2, align 1
  br label %adv.2
adv.2:
  %c3 = add i64 %c2, 1
  %w.2u = select i1 %room.2, i64 %c3, i64 %c2
  %p.next = add i64 %p, 4
  br label %fill
fin:
  %nul = getelementptr inbounds i8, ptr %out, i64 %outlen
  store i8 0, ptr %nul, align 1
  ret ptr %out
free.blank:
  %heapb = call ptr @GetProcessHeap()
  %freed = call i32 @HeapFree(ptr %heapb, i32 0, ptr %out)
  br label %blank
blank:
  ret ptr @kith_empty_string
fail:
  ret ptr null
}

define internal i64 @kith_string_hash(ptr %text) {
entry:
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  br label %loop
loop:
  %h = phi i64 [ -3750763034362895579, %entry ], [ %h.next, %body ]
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp uge i64 %i, %len
  br i1 %done, label %fin, label %body
body:
  %bp = getelementptr inbounds i8, ptr %text, i64 %i
  %b = load i8, ptr %bp, align 1
  %bw = zext i8 %b to i64
  %fold = xor i64 %h, %bw
  %h.next = mul i64 %fold, 1099511628211
  %i.next = add i64 %i, 1
  br label %loop
fin:
  ret i64 %h
}

define internal i64 @kith_sys_cpu() {
entry:
  %info = alloca [48 x i8], align 8
  call void @GetSystemInfo(ptr %info)
  %count.ptr = getelementptr inbounds [48 x i8], ptr %info, i64 0, i64 32
  %count32 = load i32, ptr %count.ptr, align 4
  %count = zext i32 %count32 to i64
  ret i64 %count
}

define internal i64 @kith_sys_uptime() {
entry:
  %ms = call i64 @GetTickCount64()
  ret i64 %ms
}

define internal ptr @kith_sys_hostname() {
entry:
  %buf = alloca [64 x i8], align 1
  %size.slot = alloca i32, align 4
  store i32 64, ptr %size.slot, align 4
  %ok = call i32 @GetComputerNameA(ptr %buf, ptr %size.slot)
  %good = icmp ne i32 %ok, 0
  br i1 %good, label %copy, label %blank
copy:
  %nlen32 = call i32 @lstrlenA(ptr %buf)
  %nlen = zext i32 %nlen32 to i64
  %nsize = add i64 %nlen, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %nsize)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %blank, label %finish
finish:
  call void @kith_memcpy(ptr %out, ptr %buf, i64 %nlen)
  %nnul = getelementptr inbounds i8, ptr %out, i64 %nlen
  store i8 0, ptr %nnul, align 1
  ret ptr %out
blank:
  ret ptr @kith_empty_string
}

)LLVM" R"LLVM(

define internal ptr @kith_string_lines(ptr %text) {
entry:
  %cursor = alloca i64, align 8
  %len32 = call i32 @lstrlenA(ptr %text)
  %len = zext i32 %len32 to i64
  %empty = icmp eq i64 %len, 0
  br i1 %empty, label %blank, label %count.setup
count.setup:
  br label %count
count:
  %i = phi i64 [ 0, %count.setup ], [ %i.next, %count.next ]
  %n = phi i64 [ 0, %count.setup ], [ %n.next, %count.next ]
  %past = icmp uge i64 %i, %len
  br i1 %past, label %trail, label %probe
probe:
  %ch.ptr = getelementptr inbounds i8, ptr %text, i64 %i
  %ch = load i8, ptr %ch.ptr, align 1
  %is.nl = icmp eq i8 %ch, 10
  %n.plus = add i64 %n, 1
  %n.next = select i1 %is.nl, i64 %n.plus, i64 %n
  %i.next = add i64 %i, 1
  br label %count.next
count.next:
  br label %count
trail:
  %last = sub i64 %len, 1
  %last.ptr = getelementptr inbounds i8, ptr %text, i64 %last
  %last.ch = load i8, ptr %last.ptr, align 1
  %trail.nl = icmp eq i8 %last.ch, 10
  br i1 %trail.nl, label %sized, label %bump
bump:
  %total.b = add i64 %n, 1
  br label %sized
sized:
  %total = phi i64 [ %n, %trail ], [ %total.b, %bump ]
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @kith_array_make(i64 %total, i32 0)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill.setup
fill.setup:
  store i64 0, ptr %out, align 8
  store i64 0, ptr %cursor, align 8
  br label %fill
fill:
  %slot = load i64, ptr %out, align 8
  %full = icmp uge i64 %slot, %total
  br i1 %full, label %fin, label %take
take:
  %cur = load i64, ptr %cursor, align 8
  br label %scan
scan:
  %p = phi i64 [ %cur, %take ], [ %p.next, %scan.next ]
  %over = icmp uge i64 %p, %len
  br i1 %over, label %seg, label %check.nl
check.nl:
  %c.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %c = load i8, ptr %c.ptr, align 1
  %nl.here = icmp eq i8 %c, 10
  br i1 %nl.here, label %seg, label %scan.next
scan.next:
  %p.next = add i64 %p, 1
  br label %scan
seg:
  %seglen0 = sub i64 %p, %cur
  %has.bytes = icmp ne i64 %seglen0, 0
  br i1 %has.bytes, label %strip, label %copy
strip:
  %last.seg = sub i64 %p, 1
  %ls.ptr = getelementptr inbounds i8, ptr %text, i64 %last.seg
  %ls = load i8, ptr %ls.ptr, align 1
  %is.cr = icmp eq i8 %ls, 13
  %seglen1 = sub i64 %seglen0, 1
  %seglen = select i1 %is.cr, i64 %seglen1, i64 %seglen0
  br label %copy
copy:
  %seglen.f = phi i64 [ %seglen0, %seg ], [ %seglen, %strip ]
  %nsize = add i64 %seglen.f, 1
  %buf = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %nsize)
  %buf.null = icmp eq ptr %buf, null
  br i1 %buf.null, label %partial, label %store
store:
  %csrc = getelementptr inbounds i8, ptr %text, i64 %cur
  call void @kith_memcpy(ptr %buf, ptr %csrc, i64 %seglen.f)
  %nnul = getelementptr inbounds i8, ptr %buf, i64 %seglen.f
  store i8 0, ptr %nnul, align 1
  %sloti = add i64 %slot, 3
  %dest = getelementptr i64, ptr %out, i64 %sloti
  %bufint = ptrtoint ptr %buf to i64
  store i64 %bufint, ptr %dest, align 8
  %slot.next = add i64 %slot, 1
  store i64 %slot.next, ptr %out, align 8
  br label %adv
adv:
  %in.range = icmp ult i64 %p, %len
  br i1 %in.range, label %maybe.nl, label %store.cur
maybe.nl:
  %n.ptr = getelementptr inbounds i8, ptr %text, i64 %p
  %n.ch = load i8, ptr %n.ptr, align 1
  %at.nl = icmp eq i8 %n.ch, 10
  %p.plus = add i64 %p, 1
  %next.cur = select i1 %at.nl, i64 %p.plus, i64 %p
  br label %store.cur
store.cur:
  %final.cur = phi i64 [ %p, %adv ], [ %next.cur, %maybe.nl ]
  store i64 %final.cur, ptr %cursor, align 8
  br label %fill
partial:
  ret ptr %out
fin:
  ret ptr %out
blank:
  %bare = call ptr @kith_array_make(i64 0, i32 0)
  %bare.null = icmp eq ptr %bare, null
  br i1 %bare.null, label %fail, label %zero
zero:
  store i64 0, ptr %bare, align 8
  ret ptr %bare
fail:
  ret ptr null
}

)LLVM" R"LLVM(

define internal ptr @kith_time_date() {
entry:
  %st = alloca [16 x i8], align 2
  call void @GetLocalTime(ptr %st)
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 12)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill
fill:
  %y.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 0
  %y.16 = load i16, ptr %y.ptr, align 2
  %y = zext i16 %y.16 to i64
  %d0 = udiv i64 %y, 1000
  %r0 = urem i64 %y, 1000
  %d1 = udiv i64 %r0, 100
  %r1 = urem i64 %r0, 100
  %d2 = udiv i64 %r1, 10
  %d3 = urem i64 %r1, 10
  %m.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 2
  %m.16 = load i16, ptr %m.ptr, align 2
  %m = zext i16 %m.16 to i64
  %dm.0 = udiv i64 %m, 10
  %dm.1 = urem i64 %m, 10
  %d.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 6
  %d.16 = load i16, ptr %d.ptr, align 2
  %dd = zext i16 %d.16 to i64
  %dd.0 = udiv i64 %dd, 10
  %dd.1 = urem i64 %dd, 10
  %c0 = add i64 %d0, 48
  %c1 = add i64 %d1, 48
  %c2 = add i64 %d2, 48
  %c3 = add i64 %d3, 48
  %c4 = add i64 %dm.0, 48
  %c5 = add i64 %dm.1, 48
  %c6 = add i64 %dd.0, 48
  %c7 = add i64 %dd.1, 48
  %p0 = getelementptr inbounds i8, ptr %out, i64 0
  %b0 = trunc i64 %c0 to i8
  store i8 %b0, ptr %p0, align 1
  %p1 = getelementptr inbounds i8, ptr %out, i64 1
  %b1 = trunc i64 %c1 to i8
  store i8 %b1, ptr %p1, align 1
  %p2 = getelementptr inbounds i8, ptr %out, i64 2
  %b2 = trunc i64 %c2 to i8
  store i8 %b2, ptr %p2, align 1
  %p3 = getelementptr inbounds i8, ptr %out, i64 3
  %b3 = trunc i64 %c3 to i8
  store i8 %b3, ptr %p3, align 1
  %p4 = getelementptr inbounds i8, ptr %out, i64 4
  store i8 45, ptr %p4, align 1
  %p5 = getelementptr inbounds i8, ptr %out, i64 5
  %b5 = trunc i64 %c4 to i8
  store i8 %b5, ptr %p5, align 1
  %p6 = getelementptr inbounds i8, ptr %out, i64 6
  %b6 = trunc i64 %c5 to i8
  store i8 %b6, ptr %p6, align 1
  %p7 = getelementptr inbounds i8, ptr %out, i64 7
  store i8 45, ptr %p7, align 1
  %p8 = getelementptr inbounds i8, ptr %out, i64 8
  %b8 = trunc i64 %c6 to i8
  store i8 %b8, ptr %p8, align 1
  %p9 = getelementptr inbounds i8, ptr %out, i64 9
  %b9 = trunc i64 %c7 to i8
  store i8 %b9, ptr %p9, align 1
  %p10 = getelementptr inbounds i8, ptr %out, i64 10
  store i8 0, ptr %p10, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_time_clock() {
entry:
  %st = alloca [16 x i8], align 2
  call void @GetLocalTime(ptr %st)
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 9)
  %null.out = icmp eq ptr %out, null
  br i1 %null.out, label %fail, label %fill
fill:
  %h.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 8
  %h.16 = load i16, ptr %h.ptr, align 2
  %h = zext i16 %h.16 to i64
  %h.0 = udiv i64 %h, 10
  %h.1 = urem i64 %h, 10
  %m.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 10
  %m.16 = load i16, ptr %m.ptr, align 2
  %m = zext i16 %m.16 to i64
  %m.0 = udiv i64 %m, 10
  %m.1 = urem i64 %m, 10
  %s.ptr = getelementptr inbounds [16 x i8], ptr %st, i64 0, i64 12
  %s.16 = load i16, ptr %s.ptr, align 2
  %s = zext i16 %s.16 to i64
  %s.0 = udiv i64 %s, 10
  %s.1 = urem i64 %s, 10
  %c0 = add i64 %h.0, 48
  %c1 = add i64 %h.1, 48
  %c3 = add i64 %m.0, 48
  %c4 = add i64 %m.1, 48
  %c6 = add i64 %s.0, 48
  %c7 = add i64 %s.1, 48
  %p0 = getelementptr inbounds i8, ptr %out, i64 0
  %b0 = trunc i64 %c0 to i8
  store i8 %b0, ptr %p0, align 1
  %p1 = getelementptr inbounds i8, ptr %out, i64 1
  %b1 = trunc i64 %c1 to i8
  store i8 %b1, ptr %p1, align 1
  %p2 = getelementptr inbounds i8, ptr %out, i64 2
  store i8 58, ptr %p2, align 1
  %p3 = getelementptr inbounds i8, ptr %out, i64 3
  %b3 = trunc i64 %c3 to i8
  store i8 %b3, ptr %p3, align 1
  %p4 = getelementptr inbounds i8, ptr %out, i64 4
  %b4 = trunc i64 %c4 to i8
  store i8 %b4, ptr %p4, align 1
  %p5 = getelementptr inbounds i8, ptr %out, i64 5
  store i8 58, ptr %p5, align 1
  %p6 = getelementptr inbounds i8, ptr %out, i64 6
  %b6 = trunc i64 %c6 to i8
  store i8 %b6, ptr %p6, align 1
  %p7 = getelementptr inbounds i8, ptr %out, i64 7
  %b7 = trunc i64 %c7 to i8
  store i8 %b7, ptr %p7, align 1
  %p8 = getelementptr inbounds i8, ptr %out, i64 8
  store i8 0, ptr %p8, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal i64 @kith_sys_open(ptr %path) {
entry:
  %h = call i64 @ShellExecuteA(ptr null, ptr null, ptr %path, ptr null, ptr null, i32 1)
  %good = icmp ugt i64 %h, 32
  %result = zext i1 %good to i64
  ret i64 %result
}

define internal i64 @kith_time_now() {
entry:
  %ft = alloca i64, align 8
  call void @GetSystemTimeAsFileTime(ptr %ft)
  %raw = load i64, ptr %ft, align 8
  %adj = sub i64 %raw, 116444736000000000
  %ms = udiv i64 %adj, 10000
  ret i64 %ms
}
)LLVM" R"LLVM(
define internal ptr @kith_string_from_int(i64 %value) {
entry:
  %heap = call ptr @GetProcessHeap()
  %neg = icmp slt i64 %value, 0
  %mag = sub i64 0, %value
  %abs = select i1 %neg, i64 %mag, i64 %value
  br label %count
count:
  %n = phi i64 [ %abs, %entry ], [ %n.next, %count ]
  %digits = phi i64 [ 0, %entry ], [ %digits.next, %count ]
  %n.next = udiv i64 %n, 10
  %digits.next = add i64 %digits, 1
  %cdone = icmp eq i64 %n.next, 0
  br i1 %cdone, label %sized, label %count
sized:
  %neglen = select i1 %neg, i64 1, i64 0
  %total = add i64 %digits.next, %neglen
  %size = add i64 %total, 1
  %out = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %size)
  %out.null = icmp eq ptr %out, null
  br i1 %out.null, label %fail, label %go
go:
  %end = getelementptr inbounds i8, ptr %out, i64 %total
  br label %fill
fill:
  %v = phi i64 [ %abs, %go ], [ %v.next, %fill ]
  %p = phi ptr [ %end, %go ], [ %p.next, %fill ]
  %k = phi i64 [ %digits.next, %go ], [ %k.next, %fill ]
  %p.next = getelementptr i8, ptr %p, i64 -1
  %d = urem i64 %v, 10
  %digit = add i64 %d, 48
  %ch = trunc i64 %digit to i8
  store i8 %ch, ptr %p.next, align 1
  %v.next = udiv i64 %v, 10
  %k.next = sub i64 %k, 1
  %kdone = icmp eq i64 %k.next, 0
  br i1 %kdone, label %fin, label %fill
fin:
  %start = phi ptr [ %p.next, %fill ]
  %withsign = getelementptr i8, ptr %start, i64 -1
  %negged = icmp eq i1 %neg, true
  br i1 %negged, label %sign, label %nul
sign:
  store i8 45, ptr %withsign, align 1
  br label %nul
nul:
  %nulat = getelementptr inbounds i8, ptr %out, i64 %total
  store i8 0, ptr %nulat, align 1
  ret ptr %out
fail:
  ret ptr null
}

define internal ptr @kith_string_from_f64(double %x) {
entry:
  %buffer = alloca [352 x i8], align 1
  %length = call i64 @kith_float_text(double %x, ptr %buffer)
  %size = add i64 %length, 1
  %heap = call ptr @GetProcessHeap()
  %out = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %size)
  %failed = icmp eq ptr %out, null
  br i1 %failed, label %fail, label %copy
copy:
  call void @kith_memcpy(ptr %out, ptr %buffer, i64 %size)
  ret ptr %out
fail:
  ret ptr null
}
)LLVM" R"LLVM(
define internal ptr @kith_read_string(ptr %source) {
entry:
  br label %scan
scan:
  %index = phi i64 [ 0, %entry ], [ %next, %scan.next ]
  %capped = icmp uge i64 %index, 65536
  br i1 %capped, label %fail, label %probe
scan.next:
  %next = add i64 %index, 1
  br label %scan
probe:
  %slot = getelementptr inbounds i8, ptr %source, i64 %index
  %byte = load i8, ptr %slot, align 1
  %is.nul = icmp eq i8 %byte, 0
  br i1 %is.nul, label %copy, label %scan.next
copy:
  %total = add i64 %index, 1
  %heap = call ptr @GetProcessHeap()
  %buffer = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %total)
  %null.buf = icmp eq ptr %buffer, null
  br i1 %null.buf, label %fail, label %write
write:
  %at = phi i64 [ 0, %copy ], [ %after, %write.next ]
  %left = icmp ult i64 %at, %total
  br i1 %left, label %write.next, label %done
write.next:
  %from = getelementptr inbounds i8, ptr %source, i64 %at
  %ch = load i8, ptr %from, align 1
  %to = getelementptr inbounds i8, ptr %buffer, i64 %at
  store i8 %ch, ptr %to, align 1
  %after = add i64 %at, 1
  br label %write
done:
  ret ptr %buffer
fail:
  ret ptr @kith_empty_string
}

define internal i64 @kith_write_string(ptr %destination, ptr %text) {
entry:
  br label %scan
scan:
  %index = phi i64 [ 0, %entry ], [ %next, %scan.next ]
  %capped = icmp uge i64 %index, 65535
  br i1 %capped, label %copy, label %probe
scan.next:
  %next = add i64 %index, 1
  br label %scan
probe:
  %slot = getelementptr inbounds i8, ptr %text, i64 %index
  %byte = load i8, ptr %slot, align 1
  %is.nul = icmp eq i8 %byte, 0
  br i1 %is.nul, label %copy, label %scan.next
copy:
  %at = phi i64 [ 0, %scan ], [ 0, %probe ]
  %left = phi i64 [ %index, %scan ], [ %index, %probe ]
  br label %loop
loop:
  %pos = phi i64 [ %at, %copy ], [ %bump, %store ]
  %more = icmp ult i64 %pos, %left
  br i1 %more, label %store, label %finish
store:
  %from = getelementptr inbounds i8, ptr %text, i64 %pos
  %ch = load i8, ptr %from, align 1
  %to = getelementptr inbounds i8, ptr %destination, i64 %pos
  store i8 %ch, ptr %to, align 1
  %bump = add i64 %pos, 1
  br label %loop
finish:
  %nul.at = getelementptr inbounds i8, ptr %destination, i64 %left
  store i8 0, ptr %nul.at, align 1
  ret i64 %left
}

define internal i64 @kith_memcmp(ptr %first, ptr %second, i64 %bytes) {
entry:
  br label %loop
loop:
  %index = phi i64 [ 0, %entry ], [ %next, %advance ]
  %more = icmp ult i64 %index, %bytes
  br i1 %more, label %compare, label %equal
compare:
  %first.ptr = getelementptr inbounds i8, ptr %first, i64 %index
  %second.ptr = getelementptr inbounds i8, ptr %second, i64 %index
  %first.byte = load i8, ptr %first.ptr, align 1
  %second.byte = load i8, ptr %second.ptr, align 1
  %same = icmp eq i8 %first.byte, %second.byte
  br i1 %same, label %advance, label %different
advance:
  %next = add i64 %index, 1
  br label %loop
different:
  %first.unsigned = zext i8 %first.byte to i16
  %second.unsigned = zext i8 %second.byte to i16
  %less = icmp ult i16 %first.unsigned, %second.unsigned
  %result = select i1 %less, i64 -1, i64 1
  ret i64 %result
equal:
  ret i64 0
}

define internal i64 @kith_memory_info(i64 %address) {
entry:
  %info = alloca [48 x i8], align 8
  %addr = inttoptr i64 %address to ptr
  %ok = call i64 @VirtualQuery(ptr %addr, ptr %info, i64 48)
  %good = icmp ne i64 %ok, 0
  br i1 %good, label %read, label %zero
read:
  %prot.ptr = getelementptr inbounds [48 x i8], ptr %info, i64 0, i64 36
  %prot32 = load i32, ptr %prot.ptr, align 4
  %prot = zext i32 %prot32 to i64
  ret i64 %prot
zero:
  ret i64 0
}

@kith_minus = private unnamed_addr constant [2 x i8] c"\2D\00", align 1
@kith_decimal = private unnamed_addr constant [2 x i8] c"\2E\00", align 1
@kith_zero = private unnamed_addr constant [2 x i8] c"0\00", align 1
@kith_timer_prefix = private unnamed_addr constant [10 x i8] c"elapsed: \00", align 1
)LLVM";
}

std::string LlvmEmitter::posixRuntime() const {
    return R"LLVM(
@kith_shim_dir = internal global ptr null, align 8
@kith_shim_ent = internal global ptr null, align 8
)LLVM" R"LLVM(

declare i64 @strlen(ptr)
declare i32 @strcmp(ptr, ptr)
declare i64 @write(i32, ptr, i64)
declare i64 @read(i32, ptr, i64)
declare ptr @malloc(i64)
declare ptr @realloc(ptr, i64)

@__executable_start = external global i8
@_end = external global i8

define internal i1 @kith_is_static(ptr %text) {
entry:
  %at = ptrtoint ptr %text to i64
  %start = ptrtoint ptr @__executable_start to i64
  %end = ptrtoint ptr @_end to i64
  %after = icmp uge i64 %at, %start
  %before = icmp ult i64 %at, %end
  %inside = and i1 %after, %before
  ret i1 %inside
}
declare void @free(ptr)
declare ptr @getenv(ptr)
declare i32 @setenv(ptr, ptr, i32)
declare i32 @open(ptr, i32, i32)
declare i32 @close(i32)
declare i64 @lseek(i32, i64, i32)
declare i64 @readlink(ptr, ptr, i64)
declare i32 @unlink(ptr)
declare i32 @rename(ptr, ptr)
declare i32 @stat(ptr, ptr)
declare i64 @clock_gettime(i32, ptr)
declare ptr @opendir(ptr)
declare ptr @readdir(ptr)
declare i32 @closedir(ptr)
declare i32 @fork()
declare i32 @waitpid(i32, ptr, i32)
declare i32 @execvp(ptr, ptr)
declare i32 @dup2(i32, i32)
declare void @_exit(i32) noreturn
declare void @exit(i32) noreturn
declare i32 @gethostname(ptr, i64)
declare i64 @sysconf(i32)
declare i32 @getpid()
declare i32 @gettimeofday(ptr, ptr)
declare ptr @localtime_r(ptr, ptr)
declare i64 @time(ptr)
declare i32 @usleep(i32)

define internal ptr @GetProcessHeap() {
entry:
  ret ptr null
}

define internal ptr @HeapAlloc(ptr %heap, i32 %flags, i64 %bytes) {
entry:
  %size = select i1 true, i64 %bytes, i64 %bytes
  %block = call ptr @malloc(i64 %size)
  %have = icmp ne ptr %block, null
  br i1 %have, label %zero, label %done
zero:
  %want.zero = icmp ne i32 %flags, 0
  br i1 %want.zero, label %clear, label %done
clear:
  call void @kith_memset(ptr %block, i64 %bytes)
  br label %done
done:
  ret ptr %block
}

define internal ptr @HeapReAlloc(ptr %heap, i32 %flags, ptr %block, i64 %bytes) {
entry:
  %next = call ptr @realloc(ptr %block, i64 %bytes)
  ret ptr %next
}

define internal i32 @HeapFree(ptr %heap, i32 %flags, ptr %block) {
entry:
  call void @free(ptr %block)
  ret i32 1
}

define internal ptr @GetStdHandle(i32 %which) {
entry:
  %is.in = icmp eq i32 %which, -10
  br i1 %is.in, label %in, label %out
in:
  ret ptr inttoptr (i64 0 to ptr)
out:
  %is.err = icmp eq i32 %which, -12
  br i1 %is.err, label %err, label %plain
err:
  ret ptr inttoptr (i64 2 to ptr)
plain:
  ret ptr inttoptr (i64 1 to ptr)
}

define internal i32 @WriteFile(ptr %handle, ptr %buffer, i32 %length, ptr %written, ptr %overlapped) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %want = zext i32 %length to i64
  %got = call i64 @write(i32 %fd, ptr %buffer, i64 %want)
  %ok = icmp sge i64 %got, 0
  %count = trunc i64 %got to i32
  %stored = select i1 %ok, i32 %count, i32 0
  store i32 %stored, ptr %written, align 4
  %result = select i1 %ok, i32 1, i32 0
  ret i32 %result
}

declare i32 @isatty(i32)

define internal i32 @GetConsoleMode(ptr %handle, ptr %mode) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %terminal = call i32 @isatty(i32 %fd)
  ret i32 %terminal
}

define internal i32 @ReadFile(ptr %handle, ptr %buffer, i32 %length, ptr %read.n, ptr %overlapped) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %want = zext i32 %length to i64
  %got = call i64 @read(i32 %fd, ptr %buffer, i64 %want)
  %ok = icmp sge i64 %got, 0
  br i1 %ok, label %good, label %bad
good:
  %narrow = trunc i64 %got to i32
  store i32 %narrow, ptr %read.n, align 4
  ret i32 1
bad:
  store i32 0, ptr %read.n, align 4
  ret i32 0
}

define internal ptr @CreateFileA(ptr %path, i32 %access, i32 %share, ptr %security, i32 %disposition, i32 %flags, ptr %template) {
entry:
  %is.read = icmp eq i32 %access, -2147483648
  %is.create = icmp eq i32 %disposition, 2
  %is.append = icmp eq i32 %disposition, 4
  br i1 %is.read, label %read.mode, label %write.mode
read.mode:
  %ro = call i32 @open(ptr %path, i32 0, i32 0)
  br label %check
write.mode:
  br i1 %is.create, label %truncate, label %maybe.append
truncate:
  %wt = call i32 @open(ptr %path, i32 577, i32 438)
  br label %check
maybe.append:
  br i1 %is.append, label %append, label %plain
append:
  %ap = call i32 @open(ptr %path, i32 1089, i32 438)
  br label %check
plain:
  %rw = call i32 @open(ptr %path, i32 578, i32 438)
  br label %check
check:
  %fd = phi i32 [ %ro, %read.mode ], [ %wt, %truncate ], [ %ap, %append ], [ %rw, %plain ]
  %failed = icmp slt i32 %fd, 0
  br i1 %failed, label %bad, label %good
good:
  %wide = sext i32 %fd to i64
  %handle = inttoptr i64 %wide to ptr
  ret ptr %handle
bad:
  ret ptr inttoptr (i64 -1 to ptr)
}

define internal i32 @CloseHandle(ptr %handle) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %ok = call i32 @close(i32 %fd)
  %good = icmp eq i32 %ok, 0
  %result = zext i1 %good to i32
  ret i32 %result
}

define internal i32 @GetFileSizeEx(ptr %handle, ptr %size.out) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %now = call i64 @lseek(i32 %fd, i64 0, i32 1)
  %end = call i64 @lseek(i32 %fd, i64 0, i32 2)
  %restored = call i64 @lseek(i32 %fd, i64 %now, i32 0)
  %ok = icmp sge i64 %end, 0
  br i1 %ok, label %good, label %bad
good:
  store i64 %end, ptr %size.out, align 8
  ret i32 1
bad:
  ret i32 0
}

define internal i32 @SetFilePointerEx(ptr %handle, i64 %distance, ptr %newpos, i32 %method) {
entry:
  %fd = ptrtoint ptr %handle to i32
  %moved = call i64 @lseek(i32 %fd, i64 %distance, i32 %method)
  %ok = icmp sge i64 %moved, 0
  br i1 %ok, label %good, label %bad
good:
  %has.out = icmp ne ptr %newpos, null
  br i1 %has.out, label %store, label %done
store:
  store i64 %moved, ptr %newpos, align 8
  br label %done
done:
  ret i32 1
bad:
  ret i32 0
}

define internal i32 @lstrlenA(ptr %text) {
entry:
  %length = call i64 @strlen(ptr %text)
  %narrow = trunc i64 %length to i32
  ret i32 %narrow
}

define internal i32 @kith_byte_order(ptr %left, ptr %right) {
entry:
  %raw = call i32 @strcmp(ptr %left, ptr %right)
  ret i32 %raw
}

define internal i32 @lstrcmpiA(ptr %left, ptr %right) {
entry:
  %raw = call i32 @kith_shim_strcasecmp(ptr %left, ptr %right)
  ret i32 %raw
}

define internal ptr @lstrcpyA(ptr %destination, ptr %source) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %next, %body ]
  %src.slot = getelementptr inbounds i8, ptr %source, i64 %i
  %dst.slot = getelementptr inbounds i8, ptr %destination, i64 %i
  %ch = load i8, ptr %src.slot, align 1
  store i8 %ch, ptr %dst.slot, align 1
  %done = icmp eq i8 %ch, 0
  br i1 %done, label %end, label %body
body:
  %next = add i64 %i, 1
  br label %loop
end:
  ret ptr %destination
}

define internal i32 @GetFileAttributesA(ptr %path) {
entry:
  %buffer = alloca [144 x i8], align 8
  %ok = call i32 @stat(ptr %path, ptr %buffer)
  %failed = icmp ne i32 %ok, 0
  br i1 %failed, label %bad, label %look
look:
  %mode.pointer = getelementptr inbounds [144 x i8], ptr %buffer, i64 0, i64 24
  %mode = load i32, ptr %mode.pointer, align 4
  %kind = and i32 %mode, 61440
  %is.dir = icmp eq i32 %kind, 16384
  %flags = select i1 %is.dir, i32 16, i32 32
  ret i32 %flags
bad:
  ret i32 -1
}

define internal i32 @DeleteFileA(ptr %path) {
entry:
  %ok = call i32 @unlink(ptr %path)
  %good = icmp eq i32 %ok, 0
  %result = zext i1 %good to i32
  ret i32 %result
}

define internal i32 @MoveFileA(ptr %from, ptr %to) {
entry:
  %ok = call i32 @rename(ptr %from, ptr %to)
  %good = icmp eq i32 %ok, 0
  %result = zext i1 %good to i32
  ret i32 %result
}

)LLVM" R"LLVM(
define internal i32 @CopyFileA(ptr %from, ptr %to, i32 %fail.if.exists) {
entry:
  %ok = call i64 @kith_shim_copy(ptr %from, ptr %to)
  %narrow = trunc i64 %ok to i32
  ret i32 %narrow
}

define internal i32 @GetEnvironmentVariableA(ptr %name, ptr %buffer, i32 %size) {
entry:
  %value = call ptr @getenv(ptr %name)
  %missing = icmp eq ptr %value, null
  br i1 %missing, label %none, label %have
have:
  %length64 = call i64 @strlen(ptr %value)
  %length = trunc i64 %length64 to i32
  %needed = add i32 %length, 1
  %has.buffer = icmp ne ptr %buffer, null
  br i1 %has.buffer, label %copy, label %report
copy:
  %room = icmp ult i32 %size, %needed
  br i1 %room, label %report, label %do.copy
do.copy:
  %ignored = call ptr @lstrcpyA(ptr %buffer, ptr %value)
  br label %report
report:
  ret i32 %needed
none:
  ret i32 0
}

define internal i32 @SetEnvironmentVariableA(ptr %name, ptr %value) {
entry:
  %ok = call i32 @setenv(ptr %name, ptr %value, i32 1)
  %good = icmp eq i32 %ok, 0
  %result = zext i1 %good to i32
  ret i32 %result
}

define internal i32 @GetCurrentProcessId() {
entry:
  %pid = call i32 @getpid()
  ret i32 %pid
}

define internal void @Sleep(i32 %milliseconds) {
entry:
  %us64 = mul i32 %milliseconds, 1000
  call i32 @usleep(i32 %us64)
  ret void
}

define internal i32 @QueryPerformanceCounter(ptr %counter.out) {
entry:
  %now = call i64 @kith_shim_nanos()
  store i64 %now, ptr %counter.out, align 8
  ret i32 1
}

define internal i32 @QueryPerformanceFrequency(ptr %frequency.out) {
entry:
  store i64 1000000000, ptr %frequency.out, align 8
  ret i32 1
}

define internal i64 @GetTickCount64() {
entry:
  %now = call i64 @kith_shim_nanos()
  %millis = udiv i64 %now, 1000000
  ret i64 %millis
}

define internal void @GetSystemTimeAsFileTime(ptr %out) {
entry:
  %clock = alloca [2 x i64], align 8
  %read = call i64 @clock_gettime(i32 0, ptr %clock)
  %seconds = load i64, ptr %clock, align 8
  %nanos.slot = getelementptr inbounds [2 x i64], ptr %clock, i64 0, i64 1
  %nanos = load i64, ptr %nanos.slot, align 8
  %whole = mul i64 %seconds, 10000000
  %part = udiv i64 %nanos, 100
  %hundreds = add i64 %whole, %part
  %bias = add i64 %hundreds, 116444736000000000
  store i64 %bias, ptr %out, align 8
  ret void
}

define internal void @GetLocalTime(ptr %out) {
entry:
  %now = alloca i64, align 8
  %tick = call i64 @time(ptr %now)
  %tm = alloca [56 x i8], align 8
  %ok = call ptr @localtime_r(ptr %now, ptr %tm)
  %sec.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 0
  %min.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 4
  %hour.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 8
  %mday.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 12
  %mon.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 16
  %year.p = getelementptr inbounds [56 x i8], ptr %tm, i64 0, i64 20
  %sec = load i32, ptr %sec.p, align 4
  %min = load i32, ptr %min.p, align 4
  %hour = load i32, ptr %hour.p, align 4
  %mday = load i32, ptr %mday.p, align 4
  %mon = load i32, ptr %mon.p, align 4
  %year = load i32, ptr %year.p, align 4
  %mon1 = add i32 %mon, 1
  %year.base = add i32 %year, 1900
  %year.w = trunc i32 %year.base to i16
  %sec.w = trunc i32 %sec to i16
  %min.w = trunc i32 %min to i16
  %hour.w = trunc i32 %hour to i16
  %mday.w = trunc i32 %mday to i16
  %mon.w = trunc i32 %mon1 to i16
  store i16 %year.w, ptr %out, align 2
  %p1 = getelementptr inbounds i8, ptr %out, i64 2
  store i16 %mon.w, ptr %p1, align 2
  %p2 = getelementptr inbounds i8, ptr %out, i64 6
  store i16 %mday.w, ptr %p2, align 2
  %p3 = getelementptr inbounds i8, ptr %out, i64 8
  store i16 %hour.w, ptr %p3, align 2
  %p4 = getelementptr inbounds i8, ptr %out, i64 10
  store i16 %min.w, ptr %p4, align 2
  %p5 = getelementptr inbounds i8, ptr %out, i64 12
  store i16 %sec.w, ptr %p5, align 2
  ret void
}

define internal void @GetSystemInfo(ptr %out) {
entry:
  %page = call i64 @sysconf(i32 30)
  %page32 = trunc i64 %page to i32
  call void @kith_memset(ptr %out, i64 48)
  store i32 %page32, ptr %out, align 4
  %online = call i64 @sysconf(i32 84)
  %known = icmp sgt i64 %online, 0
  %count = select i1 %known, i64 %online, i64 1
  %count32 = trunc i64 %count to i32
  %count.slot = getelementptr inbounds i8, ptr %out, i64 32
  store i32 %count32, ptr %count.slot, align 4
  ret void
}

define internal i32 @GetComputerNameA(ptr %buffer, ptr %size.inout) {
entry:
  %size = load i32, ptr %size.inout, align 4
  %want = zext i32 %size to i64
  %ok = call i32 @gethostname(ptr %buffer, i64 %want)
  %good = icmp eq i32 %ok, 0
  br i1 %good, label %measure, label %bad
measure:
  %length = call i64 @strlen(ptr %buffer)
  %narrow = trunc i64 %length to i32
  store i32 %narrow, ptr %size.inout, align 4
  ret i32 1
bad:
  ret i32 0
}

define internal i64 @VirtualQuery(ptr %address, ptr %buffer, i64 %length) {
entry:
  call void @kith_memset(ptr %buffer, i64 %length)
  %regionsize = getelementptr inbounds i8, ptr %buffer, i64 24
  store i64 4096, ptr %regionsize, align 8
  ret i64 48
}

define internal i32 @WSAStartup(i32 %version, ptr %data) {
entry:
  ret i32 0
}

define internal i32 @WSACleanup() {
entry:
  ret i32 0
}

define internal i32 @ShellExecuteA(ptr %hwnd, ptr %operation, ptr %file, ptr %parameters, ptr %directory, i32 %show) {
entry:
  %ok = call i64 @kith_sys_exec(ptr %file)
  %narrow = trunc i64 %ok to i32
  ret i32 %narrow
}

define internal i64 @kith_shim_nanos() {
entry:
  %ts = alloca [16 x i8], align 8
  %ignored = call i64 @clock_gettime(i32 1, ptr %ts)
  %sec.p = getelementptr inbounds [16 x i8], ptr %ts, i64 0, i64 0
  %nsec.p = getelementptr inbounds [16 x i8], ptr %ts, i64 0, i64 8
  %sec = load i64, ptr %sec.p, align 8
  %nsec = load i64, ptr %nsec.p, align 8
  %base = mul i64 %sec, 1000000000
  %total = add i64 %base, %nsec
  ret i64 %total
}

define internal i64 @kith_shim_copy(ptr %from, ptr %to) {
entry:
  %source = call ptr @CreateFileA(ptr %from, i32 -2147483648, i32 1, ptr null, i32 3, i32 128, ptr null)
  %bad.source = icmp eq ptr %source, inttoptr (i64 -1 to ptr)
  br i1 %bad.source, label %fail, label %dest
dest:
  %target = call ptr @CreateFileA(ptr %to, i32 1073741824, i32 0, ptr null, i32 2, i32 128, ptr null)
  %bad.target = icmp eq ptr %target, inttoptr (i64 -1 to ptr)
  br i1 %bad.target, label %close.source, label %loop
loop:
  %chunk = alloca [8192 x i8], align 8
  %read.n = alloca i32, align 4
  br label %copy
copy:
  store i32 0, ptr %read.n, align 4
  %got.ok = call i32 @ReadFile(ptr %source, ptr %chunk, i32 8192, ptr %read.n, ptr null)
  %got = load i32, ptr %read.n, align 4
  %empty = icmp eq i32 %got, 0
  br i1 %empty, label %finish, label %write
write:
  store i32 0, ptr %read.n, align 4
  %wrote = call i32 @WriteFile(ptr %target, ptr %chunk, i32 %got, ptr %read.n, ptr null)
  br label %copy
finish:
  %ignored.close.target = call i32 @CloseHandle(ptr %target)
  %ignored.close.finished = call i32 @CloseHandle(ptr %source)
  ret i64 1
close.source:
  %ignored.close.source = call i32 @CloseHandle(ptr %source)
  br label %fail
fail:
  ret i64 0
}

define internal i32 @kith_shim_strcasecmp(ptr %left, ptr %right) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %next, %step ]
  %left.slot = getelementptr inbounds i8, ptr %left, i64 %i
  %right.slot = getelementptr inbounds i8, ptr %right, i64 %i
  %lc = load i8, ptr %left.slot, align 1
  %rc = load i8, ptr %right.slot, align 1
  %lf = call i8 @kith_shim_lower(i8 %lc)
  %rf = call i8 @kith_shim_lower(i8 %rc)
  %diff = icmp ne i8 %lf, %rf
  br i1 %diff, label %differ, label %same
same:
  %end = icmp eq i8 %lf, 0
  br i1 %end, label %equal, label %step
differ:
  %li = zext i8 %lf to i32
  %ri = zext i8 %rf to i32
  %less = icmp slt i32 %li, %ri
  %value = select i1 %less, i32 -1, i32 1
  ret i32 %value
step:
  %next = add i64 %i, 1
  br label %loop
equal:
  ret i32 0
}

define internal i8 @kith_shim_lower(i8 %ch) {
entry:
  %upper = icmp uge i8 %ch, 65
  %low = icmp ule i8 %ch, 90
  %is.upper = and i1 %upper, %low
  %shifted = add i8 %ch, 32
  %result = select i1 %is.upper, i8 %shifted, i8 %ch
  ret i8 %result
}

)LLVM" R"LLVM(

define internal ptr @FindFirstFileA(ptr %pattern, ptr %data) {
entry:
  call void @kith_shim_close_dir()
  %slash = call ptr @kith_shim_dirname(ptr %pattern)
  %dir = call ptr @opendir(ptr %slash)
  %failed = icmp eq ptr %dir, null
  br i1 %failed, label %bad, label %have
have:
  store ptr %dir, ptr @kith_shim_dir, align 8
  %found = call i32 @kith_shim_next_entry(ptr %data)
  %missing = icmp eq i32 %found, 0
  br i1 %missing, label %empty, label %good
empty:
  call void @kith_shim_close_dir()
  ret ptr inttoptr (i64 -1 to ptr)
good:
  ret ptr inttoptr (i64 1 to ptr)
bad:
  ret ptr inttoptr (i64 -1 to ptr)
}

define internal i32 @FindNextFileA(ptr %handle, ptr %data) {
entry:
  %found = call i32 @kith_shim_next_entry(ptr %data)
  ret i32 %found
}

define internal i32 @FindClose(ptr %handle) {
entry:
  call void @kith_shim_close_dir()
  ret i32 1
}

define internal void @kith_shim_close_dir() {
entry:
  %dir = load ptr, ptr @kith_shim_dir, align 8
  %none = icmp eq ptr %dir, null
  br i1 %none, label %done, label %close
close:
  %ignored = call i32 @closedir(ptr %dir)
  store ptr null, ptr @kith_shim_dir, align 8
  br label %done
done:
  ret void
}

define internal ptr @kith_shim_dirname(ptr %pattern) {
entry:
  %length = call i64 @strlen(ptr %pattern)
  %bytes = add i64 %length, 2
  %buffer = call ptr @malloc(i64 %bytes)
  %copied = call ptr @lstrcpyA(ptr %buffer, ptr %pattern)
  %separator = sub i64 %length, 2
  %root = icmp eq i64 %separator, 0
  %cut = select i1 %root, i64 1, i64 %separator
  %end = getelementptr inbounds i8, ptr %buffer, i64 %cut
  store i8 0, ptr %end, align 1
  ret ptr %buffer
}

define internal i32 @kith_shim_next_entry(ptr %data) {
entry:
  %dir = load ptr, ptr @kith_shim_dir, align 8
  %none = icmp eq ptr %dir, null
  br i1 %none, label %no, label %loop
loop:
  %entry.ptr = call ptr @readdir(ptr %dir)
  %end = icmp eq ptr %entry.ptr, null
  br i1 %end, label %no, label %copy
copy:
  %name.ptr = getelementptr inbounds i8, ptr %entry.ptr, i64 19
  %slot = getelementptr inbounds i8, ptr %data, i64 44
  %ignored = call ptr @lstrcpyA(ptr %slot, ptr %name.ptr)
  ret i32 1
no:
  ret i32 0
}

)LLVM" R"LLVM(
define internal i32 @VirtualProtect(ptr %address, i64 %bytes, i32 %newProtect, ptr %oldProtect) {
entry:
  %addr = ptrtoint ptr %address to i64
  %page = and i64 %addr, -4096
  %base = inttoptr i64 %page to ptr
  %offset = and i64 %addr, 4095
  %reach = add i64 %bytes, %offset
  %rounded = add i64 %reach, 4095
  %span = and i64 %rounded, -4096
  %writable = and i32 %newProtect, 68
  %can.write = icmp ne i32 %writable, 0
  %executable = and i32 %newProtect, 112
  %can.execute = icmp ne i32 %executable, 0
  %readable = icmp ne i32 %newProtect, 1
  %read.bit = zext i1 %readable to i32
  %write.bit = select i1 %can.write, i32 2, i32 0
  %execute.bit = select i1 %can.execute, i32 4, i32 0
  %some = or i32 %read.bit, %write.bit
  %mode = or i32 %some, %execute.bit
  %result = call i32 @mprotect(ptr %base, i64 %span, i32 %mode)
  %ok = icmp eq i32 %result, 0
  %wide = zext i1 %ok to i32
  ret i32 %wide
}

declare i32 @mprotect(ptr, i64, i32)
)LLVM" R"LLVM(
define internal i32 @CreateProcessA(ptr %app, ptr %command, ptr %pa, ptr %ta, i32 %inherit, i32 %flags, ptr %env, ptr %dir, ptr %startup, ptr %info) {
entry:
  %pid = call i32 @kith_shim_spawn(ptr %command)
  %failed = icmp slt i32 %pid, 0
  br i1 %failed, label %bad, label %good
good:
  %wide = sext i32 %pid to i64
  %handle = inttoptr i64 %wide to ptr
  store ptr %handle, ptr %info, align 8
  ret i32 1
bad:
  ret i32 0
}

define internal i32 @WaitForSingleObject(ptr %handle, i32 %milliseconds) {
entry:
  %pid = ptrtoint ptr %handle to i32
  ret i32 0
}

define internal i32 @GetExitCodeProcess(ptr %handle, ptr %code.out) {
entry:
  %pid = ptrtoint ptr %handle to i32
  %status = alloca i32, align 4
  store i32 0, ptr %status, align 4
  %ignored = call i32 @waitpid(i32 %pid, ptr %status, i32 0)
  %raw = load i32, ptr %status, align 4
  %shifted = lshr i32 %raw, 8
  %masked = and i32 %shifted, 255
  %signal = and i32 %raw, 127
  %stopped = icmp ne i32 %signal, 0
  %signal.code = add i32 %signal, 128
  %final = select i1 %stopped, i32 %signal.code, i32 %masked
  store i32 %final, ptr %code.out, align 4
  ret i32 1
}

define internal i32 @kith_shim_spawn(ptr %command) {
entry:
  %pid = call i32 @fork()
  %is.child = icmp eq i32 %pid, 0
  br i1 %is.child, label %run, label %parent
run:
  %args = call ptr @malloc(i64 32)
  store ptr @kith_shim_sh, ptr %args, align 8
  %p1 = getelementptr inbounds i8, ptr %args, i64 8
  store ptr @kith_shim_c, ptr %p1, align 8
  %p2 = getelementptr inbounds i8, ptr %args, i64 16
  store ptr %command, ptr %p2, align 8
  %p3 = getelementptr inbounds i8, ptr %args, i64 24
  store ptr null, ptr %p3, align 8
  %ignored = call i32 @execvp(ptr @kith_shim_sh, ptr %args)
  call void @_exit(i32 127)
  unreachable
parent:
  ret i32 %pid
}

@kith_shim_sh = private unnamed_addr constant [3 x i8] c"sh\00", align 1
@kith_shim_c = private unnamed_addr constant [3 x i8] c"-c\00", align 1
)LLVM" R"LLVM(

define internal ptr @socket(i32 %domain, i32 %type, i32 %protocol) {
entry:
  %fd = call i32 @kith_shim_socket(i32 %domain, i32 %type, i32 %protocol)
  %failed = icmp slt i32 %fd, 0
  br i1 %failed, label %bad, label %good
good:
  %wide = sext i32 %fd to i64
  %handle = inttoptr i64 %wide to ptr
  ret ptr %handle
bad:
  ret ptr inttoptr (i64 -1 to ptr)
}

define internal i32 @connect(ptr %sock, ptr %address, i32 %length) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %result = call i32 @kith_shim_connect(i32 %fd, ptr %address, i32 %length)
  ret i32 %result
}

define internal i32 @bind(ptr %sock, ptr %address, i32 %length) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %result = call i32 @kith_shim_bind(i32 %fd, ptr %address, i32 %length)
  ret i32 %result
}

define internal i32 @listen(ptr %sock, i32 %backlog) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %result = call i32 @kith_shim_listen(i32 %fd, i32 %backlog)
  ret i32 %result
}

define internal ptr @accept(ptr %sock, ptr %address, ptr %length) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %client = call i32 @kith_shim_accept(i32 %fd, ptr null, ptr null)
  %failed = icmp slt i32 %client, 0
  br i1 %failed, label %bad, label %good
good:
  %wide = sext i32 %client to i64
  %handle = inttoptr i64 %wide to ptr
  ret ptr %handle
bad:
  ret ptr inttoptr (i64 -1 to ptr)
}

define internal i32 @send(ptr %sock, ptr %buffer, i32 %length, i32 %flags) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %want = zext i32 %length to i64
  %got = call i64 @write(i32 %fd, ptr %buffer, i64 %want)
  %narrow = trunc i64 %got to i32
  ret i32 %narrow
}

define internal i32 @recv(ptr %sock, ptr %buffer, i32 %length, i32 %flags) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %want = zext i32 %length to i64
  %got = call i64 @read(i32 %fd, ptr %buffer, i64 %want)
  %narrow = trunc i64 %got to i32
  ret i32 %narrow
}

define internal i32 @closesocket(ptr %sock) {
entry:
  %fd = ptrtoint ptr %sock to i32
  %ignored = call i32 @close(i32 %fd)
  ret i32 0
}

declare i64 @syscall(i64, ...)

define internal i32 @kith_shim_socket(i32 %domain, i32 %type, i32 %protocol) {
entry:
  %d = sext i32 %domain to i64
  %t = sext i32 %type to i64
  %p = sext i32 %protocol to i64
  %r = call i64 (i64, ...) @syscall(i64 41, i64 %d, i64 %t, i64 %p)
  %n = trunc i64 %r to i32
  ret i32 %n
}

define internal i32 @kith_shim_connect(i32 %fd, ptr %address, i32 %length) {
entry:
  %f = sext i32 %fd to i64
  %l = zext i32 %length to i64
  %r = call i64 (i64, ...) @syscall(i64 42, i64 %f, ptr %address, i64 %l)
  %n = trunc i64 %r to i32
  ret i32 %n
}

define internal i32 @kith_shim_accept(i32 %fd, ptr %address, ptr %length) {
entry:
  %f = sext i32 %fd to i64
  %r = call i64 (i64, ...) @syscall(i64 43, i64 %f, ptr %address, ptr %length)
  %n = trunc i64 %r to i32
  ret i32 %n
}

define internal i32 @kith_shim_bind(i32 %fd, ptr %address, i32 %length) {
entry:
  %one = alloca i32, align 4
  store i32 1, ptr %one, align 4
  %f = sext i32 %fd to i64
  %l = zext i32 %length to i64
  %reuse = call i64 (i64, ...) @syscall(i64 54, i64 %f, i64 1, i64 2, ptr %one, i64 4)
  %r = call i64 (i64, ...) @syscall(i64 49, i64 %f, ptr %address, i64 %l)
  %n = trunc i64 %r to i32
  ret i32 %n
}

define internal i32 @kith_shim_listen(i32 %fd, i32 %backlog) {
entry:
  %f = sext i32 %fd to i64
  %b = sext i32 %backlog to i64
  %r = call i64 (i64, ...) @syscall(i64 50, i64 %f, i64 %b)
  %n = trunc i64 %r to i32
  ret i32 %n
}
)LLVM";
}

std::string LlvmEmitter::mathRuntime() const {
    return R"LLVM(
define internal i64 @kith_math_abs_i64(i64 %x) {
entry:
  %neg = icmp slt i64 %x, 0
  %negated = sub i64 0, %x
  %result = select i1 %neg, i64 %negated, i64 %x
  ret i64 %result
}

define internal i64 @kith_rand_int(i64 %min, i64 %max) {
entry:
  %below = icmp slt i64 %max, %min
  br i1 %below, label %low, label %span
span:
  %width = sub i64 %max, %min
  %range = add i64 %width, 1
  %wrapped = icmp eq i64 %range, 0
  br i1 %wrapped, label %low, label %gen
gen:
  %state = call ptr @kith_rand_state()
  %s0 = load i64, ptr %state, align 8
  %s1 = lshr i64 %s0, 12
  %s2 = xor i64 %s0, %s1
  %s3 = shl i64 %s2, 25
  %s4 = xor i64 %s2, %s3
  %s5 = lshr i64 %s4, 27
  %s6 = xor i64 %s4, %s5
  store i64 %s6, ptr %state, align 8
  %mixed = mul i64 %s6, 2685821657736338717
  %slot = urem i64 %mixed, %range
  %result = add i64 %slot, %min
  ret i64 %result
low:
  ret i64 %min
}

define internal double @kith_rand_float() {
entry:
  %state = call ptr @kith_rand_state()
  %s0 = load i64, ptr %state, align 8
  %s1 = lshr i64 %s0, 12
  %s2 = xor i64 %s0, %s1
  %s3 = shl i64 %s2, 25
  %s4 = xor i64 %s2, %s3
  %s5 = lshr i64 %s4, 27
  %s6 = xor i64 %s4, %s5
  store i64 %s6, ptr %state, align 8
  %top = lshr i64 %s6, 11
  %as.float = uitofp i64 %top to double
  %unit = load double, ptr @kith_rand_unit, align 8
  %result = fmul double %as.float, %unit
  ret double %result
}

define internal double @kith_math_abs_f64(double %x) {
entry:
  %result = call double @llvm.fabs.f64(double %x)
  ret double %result
}

define internal i64 @kith_math_sign_i64(i64 %x) {
entry:
  %zero = icmp eq i64 %x, 0
  br i1 %zero, label %done, label %nonzero
nonzero:
  %neg = icmp slt i64 %x, 0
  %signed = select i1 %neg, i64 -1, i64 1
  ret i64 %signed
done:
  ret i64 0
}

define internal i64 @kith_math_sign_f64(double %x) {
entry:
  %ord = fcmp ord double %x, 0.000000e+00
  %nz = fcmp one double %x, 0.000000e+00
  %valid = and i1 %ord, %nz
  br i1 %valid, label %nonzero, label %done
nonzero:
  %neg = fcmp olt double %x, 0.000000e+00
  %signed = select i1 %neg, i64 -1, i64 1
  ret i64 %signed
done:
  ret i64 0
}

define internal i64 @kith_math_min_i64(i64 %a, i64 %b) {
entry:
  %lt = icmp sle i64 %a, %b
  %result = select i1 %lt, i64 %a, i64 %b
  ret i64 %result
}

define internal i64 @kith_math_max_i64(i64 %a, i64 %b) {
entry:
  %gt = icmp sge i64 %a, %b
  %result = select i1 %gt, i64 %a, i64 %b
  ret i64 %result
}

define internal double @kith_math_min_f64(double %a, double %b) {
entry:
  %result = call double @llvm.minnum.f64(double %a, double %b)
  ret double %result
}

define internal double @kith_math_max_f64(double %a, double %b) {
entry:
  %result = call double @llvm.maxnum.f64(double %a, double %b)
  ret double %result
}

define internal i64 @kith_math_clamp_i64(i64 %x, i64 %lo, i64 %hi) {
entry:
  %below = icmp slt i64 %x, %lo
  %raised = select i1 %below, i64 %lo, i64 %x
  %above = icmp sgt i64 %raised, %hi
  %result = select i1 %above, i64 %hi, i64 %raised
  ret i64 %result
}

define internal double @kith_math_clamp_f64(double %x, double %lo, double %hi) {
entry:
  %raised = call double @llvm.maxnum.f64(double %x, double %lo)
  %result = call double @llvm.minnum.f64(double %raised, double %hi)
  ret double %result
}

define internal double @kith_math_sqrt(double %x) {
entry:
  %result = call double @llvm.sqrt.f64(double %x)
  ret double %result
}

define internal double @kith_math_floor(double %x) {
entry:
  %result = call double @llvm.floor.f64(double %x)
  ret double %result
}

define internal double @kith_math_ceil(double %x) {
entry:
  %result = call double @llvm.ceil.f64(double %x)
  ret double %result
}

define internal double @kith_math_round(double %x) {
entry:
  %result = call double @llvm.round.f64(double %x)
  ret double %result
}

define internal double @kith_math_trunc(double %x) {
entry:
  %result = call double @llvm.trunc.f64(double %x)
  ret double %result
}

define internal double @kith_math_fract(double %x) {
entry:
  %whole = call double @llvm.floor.f64(double %x)
  %result = fsub double %x, %whole
  ret double %result
}

define internal double @kith_math_to_degrees(double %x) {
entry:
  %scale = load double, ptr @kith_math_rad2deg, align 8
  %result = fmul double %x, %scale
  ret double %result
}

define internal double @kith_math_to_radians(double %x) {
entry:
  %scale = load double, ptr @kith_math_deg2rad, align 8
  %result = fmul double %x, %scale
  ret double %result
}

define internal double @kith_math_copy_sign(double %mag, double %sign) {
entry:
  %abs = call double @llvm.fabs.f64(double %mag)
  %neg = fcmp olt double %sign, 0.000000e+00
  %negated = fneg double %abs
  %result = select i1 %neg, double %negated, double %abs
  ret double %result
}

define internal double @kith_math_hypot(double %x, double %y) {
entry:
  %ax = call double @llvm.fabs.f64(double %x)
  %ay = call double @llvm.fabs.f64(double %y)
  %xbig = fcmp ogt double %ax, %ay
  %big = select i1 %xbig, double %ax, double %ay
  %small = select i1 %xbig, double %ay, double %ax
  %huge = fcmp ogt double %big, 0x5F138D352E5096AF
  %tiny = fcmp olt double %big, 0x20CA2FE76A3F9475
  %odd = or i1 %huge, %tiny
  br i1 %odd, label %scaled, label %plain
plain:
  %xx = fmul double %x, %x
  %yy = fmul double %y, %y
  %sum = fadd double %xx, %yy
  %result = call double @llvm.sqrt.f64(double %sum)
  ret double %result
scaled:
  %none = fcmp oeq double %big, 0.000000e+00
  %endless = fcmp oeq double %big, 0x7FF0000000000000
  %stop = or i1 %none, %endless
  br i1 %stop, label %edge, label %ratio
edge:
  ret double %big
ratio:
  %r = fdiv double %small, %big
  %rr = fmul double %r, %r
  %one = fadd double %rr, 1.000000e+00
  %root = call double @llvm.sqrt.f64(double %one)
  %scaled.result = fmul double %big, %root
  ret double %scaled.result
}

define internal double @kith_math_lerp(double %a, double %b, double %t) {
entry:
  %delta = fsub double %b, %a
  %scaled = fmul double %delta, %t
  %result = fadd double %a, %scaled
  ret double %result
}

define internal double @kith_math_sin(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fsin\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_cos(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fcos\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_tan(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fptan\0A\09fstp st(0)\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_atan(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fld1\0A\09fpatan\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_atan2(double %y, double %x) {
entry:
  %ys = alloca double, align 8
  %xs = alloca double, align 8
  store double %y, ptr %ys, align 8
  store double %x, ptr %xs, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fld qword ptr $1\0A\09fpatan\0A\09fstp qword ptr $0", "*m,*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %ys, ptr elementtype(double) %xs)
  %result = load double, ptr %ys, align 8
  ret double %result
}

define internal double @kith_math_asin(double %x) {
entry:
  %xx = fmul double %x, %x
  %one = load double, ptr @kith_math_one, align 8
  %diff = fsub double %one, %xx
  %root = call double @llvm.sqrt.f64(double %diff)
  %ratio = fdiv double %x, %root
  %result = call double @kith_math_atan(double %ratio)
  ret double %result
}

define internal double @kith_math_acos(double %x) {
entry:
  %xx = fmul double %x, %x
  %one = load double, ptr @kith_math_one, align 8
  %diff = fsub double %one, %xx
  %root = call double @llvm.sqrt.f64(double %diff)
  %result = call double @kith_math_atan2(double %root, double %x)
  ret double %result
}

define internal double @kith_math_log(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fldln2\0A\09fld qword ptr $0\0A\09fyl2x\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_log2(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld1\0A\09fld qword ptr $0\0A\09fyl2x\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_log10(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fldlg2\0A\09fld qword ptr $0\0A\09fyl2x\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_exp(double %x) {
entry:
  %slot = alloca double, align 8
  store double %x, ptr %slot, align 8
  call void asm sideeffect inteldialect "fld qword ptr $0\0A\09fldl2e\0A\09fmulp st(1), st(0)\0A\09fld st(0)\0A\09frndint\0A\09fsub st(1), st(0)\0A\09fxch st(1)\0A\09f2xm1\0A\09fld1\0A\09faddp st(1), st(0)\0A\09fscale\0A\09fstp st(1)\0A\09fstp qword ptr $0", "*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %slot)
  %result = load double, ptr %slot, align 8
  ret double %result
}

define internal double @kith_math_pow(double %base, double %exp) {
entry:
  %value = alloca double, align 8
  %times = alloca double, align 8
  %none = fcmp oeq double %exp, 0.000000e+00
  br i1 %none, label %one, label %check
one:
  ret double 1.000000e+00
check:
  %zero = fcmp oeq double %base, 0.000000e+00
  br i1 %zero, label %at.zero, label %general
at.zero:
  %up = fcmp ogt double %exp, 0.000000e+00
  %edge = select i1 %up, double 0.000000e+00, double 0x7FF0000000000000
  ret double %edge
general:
  %size = call double @llvm.fabs.f64(double %base)
  store double %size, ptr %value, align 8
  store double %exp, ptr %times, align 8
  call void asm sideeffect inteldialect "fld qword ptr $1\0A\09fld qword ptr $0\0A\09fyl2x\0A\09fld st(0)\0A\09frndint\0A\09fsub st(1), st(0)\0A\09fxch st(1)\0A\09f2xm1\0A\09fld1\0A\09faddp st(1), st(0)\0A\09fscale\0A\09fstp st(1)\0A\09fstp qword ptr $0", "*m,*m,~{dirflag},~{fpsr},~{flags},~{st},~{st(1)},~{st(2)},~{st(3)},~{st(4)},~{st(5)},~{st(6)},~{st(7)}"(ptr elementtype(double) %value, ptr elementtype(double) %times)
  %magnitude = load double, ptr %value, align 8
  %negative = fcmp olt double %base, 0.000000e+00
  br i1 %negative, label %signed, label %done
signed:
  %whole = call double @llvm.trunc.f64(double %exp)
  %integral = fcmp oeq double %whole, %exp
  br i1 %integral, label %parity, label %invalid
invalid:
  ret double 0x7FF8000000000000
parity:
  %half = fmul double %exp, 5.000000e-01
  %half.whole = call double @llvm.trunc.f64(double %half)
  %odd = fcmp une double %half, %half.whole
  %flipped = fneg double %magnitude
  %signed.result = select i1 %odd, double %flipped, double %magnitude
  ret double %signed.result
done:
  ret double %magnitude
}
)LLVM";
}
}
