#include "llvm_emitter.hpp"

#include "../core/target.hpp"

namespace kith {
std::string LlvmEmitter::commandRuntime() const {
    const std::string shared = R"LLVM(
define internal ptr @kith_trim_output(ptr %buffer, i64 %length) {
entry:
  br label %loop
loop:
  %end = phi i64 [ %length, %entry ], [ %previous, %check ]
  %empty = icmp eq i64 %end, 0
  br i1 %empty, label %done, label %check
check:
  %previous = sub i64 %end, 1
  %slot = getelementptr inbounds i8, ptr %buffer, i64 %previous
  %byte = load i8, ptr %slot, align 1
  %line = icmp eq i8 %byte, 10
  %return = icmp eq i8 %byte, 13
  %break = or i1 %line, %return
  br i1 %break, label %loop, label %done
done:
  %last = getelementptr inbounds i8, ptr %buffer, i64 %end
  store i8 0, ptr %last, align 1
  ret ptr %buffer
}
)LLVM";
    if (portableTarget())
        return shared + R"LLVM(
@kith_read_mode = private unnamed_addr constant [3 x i8] c"re\00", align 1
declare ptr @popen(ptr, ptr)
declare i32 @pclose(ptr)
declare i64 @fread(ptr, i64, i64, ptr)

define internal ptr @kith_os_output(ptr %command) {
entry:
  call void @kith_out_flush()
  %pipe = call ptr @popen(ptr %command, ptr @kith_read_mode)
  %failed = icmp eq ptr %pipe, null
  br i1 %failed, label %nothing, label %start
start:
  %first = call ptr @malloc(i64 4097)
  br label %loop
loop:
  %buffer = phi ptr [ %first, %start ], [ %grown, %grow ]
  %room = phi i64 [ 4096, %start ], [ %doubled, %grow ]
  %used = phi i64 [ 0, %start ], [ %total, %grow ]
  %target = getelementptr inbounds i8, ptr %buffer, i64 %used
  %free = sub i64 %room, %used
  %got = call i64 @fread(ptr %target, i64 1, i64 %free, ptr %pipe)
  %total = add i64 %used, %got
  %full = icmp eq i64 %total, %room
  br i1 %full, label %grow, label %finish
grow:
  %doubled = shl i64 %room, 1
  %bytes = add i64 %doubled, 1
  %grown = call ptr @realloc(ptr %buffer, i64 %bytes)
  br label %loop
finish:
  %closed = call i32 @pclose(ptr %pipe)
  %text = call ptr @kith_trim_output(ptr %buffer, i64 %total)
  ret ptr %text
nothing:
  ret ptr @kith_empty_string
}
)LLVM";
    return shared + R"LLVM(
declare i32 @CreatePipe(ptr, ptr, ptr, i32)
declare i32 @SetHandleInformation(ptr, i32, i32)

define internal ptr @kith_os_output(ptr %command) {
entry:
  %startup = alloca [104 x i8], align 8
  %process = alloca [24 x i8], align 8
  %security = alloca [24 x i8], align 8
  %reader.slot = alloca ptr, align 8
  %writer.slot = alloca ptr, align 8
  %count = alloca i32, align 4
  call void @kith_out_flush()
  call void @llvm.memset.p0.i64(ptr %startup, i8 0, i64 104, i1 false)
  call void @llvm.memset.p0.i64(ptr %security, i8 0, i64 24, i1 false)
  store i32 24, ptr %security, align 8
  %inherit = getelementptr inbounds i8, ptr %security, i64 16
  store i32 1, ptr %inherit, align 4
  %piped = call i32 @CreatePipe(ptr %reader.slot, ptr %writer.slot, ptr %security, i32 0)
  %no.pipe = icmp eq i32 %piped, 0
  br i1 %no.pipe, label %nothing, label %prepare
prepare:
  %reader = load ptr, ptr %reader.slot, align 8
  %writer = load ptr, ptr %writer.slot, align 8
  %private = call i32 @SetHandleInformation(ptr %reader, i32 1, i32 0)
  store i32 104, ptr %startup, align 8
  %flags = getelementptr inbounds i8, ptr %startup, i64 60
  store i32 256, ptr %flags, align 4
  %input.slot = getelementptr inbounds i8, ptr %startup, i64 80
  %input = call ptr @GetStdHandle(i32 -10)
  store ptr %input, ptr %input.slot, align 8
  %output.slot = getelementptr inbounds i8, ptr %startup, i64 88
  store ptr %writer, ptr %output.slot, align 8
  %error.slot = getelementptr inbounds i8, ptr %startup, i64 96
  %error = call ptr @GetStdHandle(i32 -12)
  store ptr %error, ptr %error.slot, align 8
  %open = call ptr @kith_string_concat(ptr @kith_shell_open, ptr %command)
  %line = call ptr @kith_string_concat(ptr %open, ptr @kith_shell_close)
  %started = call i32 @CreateProcessA(ptr null, ptr %line, ptr null, ptr null, i32 1, i32 0, ptr null, ptr null, ptr %startup, ptr %process)
  %closed.writer = call i32 @CloseHandle(ptr %writer)
  %heap = call ptr @GetProcessHeap()
  %failed = icmp eq i32 %started, 0
  br i1 %failed, label %abandon, label %begin
begin:
  %first = call ptr @HeapAlloc(ptr %heap, i32 0, i64 4097)
  br label %loop
loop:
  %buffer = phi ptr [ %first, %begin ], [ %grown, %grow ], [ %buffer, %advance ]
  %room = phi i64 [ 4096, %begin ], [ %doubled, %grow ], [ %room, %advance ]
  %used = phi i64 [ 0, %begin ], [ %total, %grow ], [ %total, %advance ]
  %target = getelementptr inbounds i8, ptr %buffer, i64 %used
  %free = sub i64 %room, %used
  %wanted = trunc i64 %free to i32
  store i32 0, ptr %count, align 4
  %ok = call i32 @ReadFile(ptr %reader, ptr %target, i32 %wanted, ptr %count, ptr null)
  %got = load i32, ptr %count, align 4
  %none = icmp eq i32 %got, 0
  %broken = icmp eq i32 %ok, 0
  %ended = or i1 %none, %broken
  br i1 %ended, label %finish, label %advance
advance:
  %wide = zext i32 %got to i64
  %total = add i64 %used, %wide
  %full = icmp eq i64 %total, %room
  br i1 %full, label %grow, label %loop
grow:
  %doubled = shl i64 %room, 1
  %bytes = add i64 %doubled, 1
  %grown = call ptr @HeapReAlloc(ptr %heap, i32 0, ptr %buffer, i64 %bytes)
  br label %loop
finish:
  %handle = load ptr, ptr %process, align 8
  %thread.slot = getelementptr inbounds i8, ptr %process, i64 8
  %thread = load ptr, ptr %thread.slot, align 8
  %waited = call i32 @WaitForSingleObject(ptr %handle, i32 -1)
  %closed.process = call i32 @CloseHandle(ptr %handle)
  %closed.thread = call i32 @CloseHandle(ptr %thread)
  %closed.reader = call i32 @CloseHandle(ptr %reader)
  %text = call ptr @kith_trim_output(ptr %buffer, i64 %used)
  ret ptr %text
abandon:
  %closed.unused = call i32 @CloseHandle(ptr %reader)
  br label %nothing
nothing:
  ret ptr @kith_empty_string
}
)LLVM";
}
}
