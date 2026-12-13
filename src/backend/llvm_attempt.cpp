#include "llvm_emitter.hpp"
#include "../core/target.hpp"

namespace kith {
namespace {
const char* const kPosixJump = R"LLVM(
module asm ".text"
module asm ".globl kith_attempt_call"
module asm ".hidden kith_attempt_call"
module asm ".type kith_attempt_call,@function"
module asm "kith_attempt_call:"
module asm "  movq %rbx, 0(%rdx)"
module asm "  movq %rbp, 8(%rdx)"
module asm "  movq %r12, 16(%rdx)"
module asm "  movq %r13, 24(%rdx)"
module asm "  movq %r14, 32(%rdx)"
module asm "  movq %r15, 40(%rdx)"
module asm "  movq %rsp, 48(%rdx)"
module asm "  movq %rdi, %rax"
module asm "  movq %rsi, %rdi"
module asm "  subq $8, %rsp"
module asm "  callq *%rax"
module asm "  addq $8, %rsp"
module asm "  retq"
module asm ".size kith_attempt_call, .-kith_attempt_call"
module asm ".globl kith_attempt_escape"
module asm ".hidden kith_attempt_escape"
module asm ".type kith_attempt_escape,@function"
module asm "kith_attempt_escape:"
module asm "  movq 0(%rdi), %rbx"
module asm "  movq 8(%rdi), %rbp"
module asm "  movq 16(%rdi), %r12"
module asm "  movq 24(%rdi), %r13"
module asm "  movq 32(%rdi), %r14"
module asm "  movq 40(%rdi), %r15"
module asm "  movq 48(%rdi), %rsp"
module asm "  movq $-1, %rax"
module asm "  retq"
module asm ".size kith_attempt_escape, .-kith_attempt_escape"

declare i64 @malloc_usable_size(ptr)

define internal i64 @kith_attempt_block_size(ptr %block) {
entry:
  %size = call i64 @malloc_usable_size(ptr %block)
  ret i64 %size
}
)LLVM";

const char* const kWindowsJump = R"LLVM(
module asm ".text"
module asm ".globl kith_attempt_call"
module asm "kith_attempt_call:"
module asm "  movq %rbx, 0(%r8)"
module asm "  movq %rbp, 8(%r8)"
module asm "  movq %rdi, 16(%r8)"
module asm "  movq %rsi, 24(%r8)"
module asm "  movq %r12, 32(%r8)"
module asm "  movq %r13, 40(%r8)"
module asm "  movq %r14, 48(%r8)"
module asm "  movq %r15, 56(%r8)"
module asm "  movq %rsp, 64(%r8)"
module asm "  movups %xmm6, 72(%r8)"
module asm "  movups %xmm7, 88(%r8)"
module asm "  movups %xmm8, 104(%r8)"
module asm "  movups %xmm9, 120(%r8)"
module asm "  movups %xmm10, 136(%r8)"
module asm "  movups %xmm11, 152(%r8)"
module asm "  movups %xmm12, 168(%r8)"
module asm "  movups %xmm13, 184(%r8)"
module asm "  movups %xmm14, 200(%r8)"
module asm "  movups %xmm15, 216(%r8)"
module asm "  movq %rcx, %rax"
module asm "  movq %rdx, %rcx"
module asm "  subq $40, %rsp"
module asm "  callq *%rax"
module asm "  addq $40, %rsp"
module asm "  retq"
module asm ".globl kith_attempt_escape"
module asm "kith_attempt_escape:"
module asm "  movq 0(%rcx), %rbx"
module asm "  movq 8(%rcx), %rbp"
module asm "  movq 16(%rcx), %rdi"
module asm "  movq 24(%rcx), %rsi"
module asm "  movq 32(%rcx), %r12"
module asm "  movq 40(%rcx), %r13"
module asm "  movq 48(%rcx), %r14"
module asm "  movq 56(%rcx), %r15"
module asm "  movups 72(%rcx), %xmm6"
module asm "  movups 88(%rcx), %xmm7"
module asm "  movups 104(%rcx), %xmm8"
module asm "  movups 120(%rcx), %xmm9"
module asm "  movups 136(%rcx), %xmm10"
module asm "  movups 152(%rcx), %xmm11"
module asm "  movups 168(%rcx), %xmm12"
module asm "  movups 184(%rcx), %xmm13"
module asm "  movups 200(%rcx), %xmm14"
module asm "  movups 216(%rcx), %xmm15"
module asm "  movq 64(%rcx), %rsp"
module asm "  movq $-1, %rax"
module asm "  retq"

declare i64 @HeapSize(ptr, i32, ptr)

define internal i64 @kith_attempt_block_size(ptr %block) {
entry:
  %heap = call ptr @GetProcessHeap()
  %size = call i64 @HeapSize(ptr %heap, i32 0, ptr %block)
  ret i64 %size
}
)LLVM";

const char* const kAttemptCore = R"LLVM(
@kith_attempt_live = internal global i32 0, align 4
@kith_attempt_main = internal global [1042 x i64] zeroinitializer, align 16
@kith_attempt_error_mark = internal constant [10 x i8] c": error: \00", align 1

declare void @llvm.memmove.p0.p0.i64(ptr, ptr, i64, i1)
declare i64 @kith_attempt_call(ptr, i64, ptr)
declare void @kith_attempt_escape(ptr) noreturn

define internal ptr @kith_attempt_state() {
entry:
  %context = call ptr @kith_worker_context()
  %primary = icmp eq ptr %context, null
  br i1 %primary, label %main, label %worker
main:
  ret ptr @kith_attempt_main
worker:
  %slot = getelementptr inbounds i64, ptr %context, i64 6
  %state = load ptr, ptr %slot, align 8
  %missing = icmp eq ptr %state, null
  br i1 %missing, label %create, label %found
found:
  ret ptr %state
create:
  %heap = call ptr @GetProcessHeap()
  %made = call ptr @HeapAlloc(ptr %heap, i32 8, i64 8336)
  store ptr %made, ptr %slot, align 8
  ret ptr %made
}

define internal ptr @kith_attempt_current() {
entry:
  %state = call ptr @kith_attempt_state()
  %depth = load i64, ptr %state, align 8
  %inside = icmp ne i64 %depth, 0
  %result = select i1 %inside, ptr %state, ptr null
  ret ptr %result
}

define internal ptr @kith_attempt_reserve(ptr %list, i64 %extra, i64 %shift) {
entry:
  %base = load ptr, ptr %list, align 8
  %used.slot = getelementptr inbounds i64, ptr %list, i64 1
  %used = load i64, ptr %used.slot, align 8
  %room.slot = getelementptr inbounds i64, ptr %list, i64 2
  %room = load i64, ptr %room.slot, align 8
  %needed = add i64 %used, %extra
  %fits = icmp ule i64 %needed, %room
  br i1 %fits, label %ready, label %grow
ready:
  ret ptr %base
grow:
  %doubled = shl i64 %room, 1
  %roomy = add i64 %doubled, 1024
  %enough = icmp uge i64 %roomy, %needed
  %wanted = add i64 %needed, 1024
  %next = select i1 %enough, i64 %roomy, i64 %wanted
  %bytes = shl i64 %next, %shift
  %heap = call ptr @GetProcessHeap()
  %fresh = icmp eq ptr %base, null
  br i1 %fresh, label %create, label %extend
create:
  %created = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %bytes)
  br label %grown
extend:
  %extended = call ptr @HeapReAlloc(ptr %heap, i32 0, ptr %base, i64 %bytes)
  br label %grown
grown:
  %moved = phi ptr [ %created, %create ], [ %extended, %extend ]
  store ptr %moved, ptr %list, align 8
  store i64 %next, ptr %room.slot, align 8
  ret ptr %moved
}

define internal void @kith_attempt_push(ptr %state, i64 %list.index, ptr %block) {
entry:
  %list = getelementptr inbounds i64, ptr %state, i64 %list.index
  %base = call ptr @kith_attempt_reserve(ptr %list, i64 1, i64 3)
  %used.slot = getelementptr inbounds i64, ptr %list, i64 1
  %used = load i64, ptr %used.slot, align 8
  %slot = getelementptr inbounds ptr, ptr %base, i64 %used
  store ptr %block, ptr %slot, align 8
  %next = add i64 %used, 1
  store i64 %next, ptr %used.slot, align 8
  ret void
}

define internal void @kith_attempt_save(ptr %state, i64 %address, i64 %size) {
entry:
  %list = getelementptr inbounds i64, ptr %state, i64 2
  %words.part = add i64 %size, 7
  %words = lshr i64 %words.part, 3
  %extra = add i64 %words, 2
  %base = call ptr @kith_attempt_reserve(ptr %list, i64 %extra, i64 3)
  %used.slot = getelementptr inbounds i64, ptr %list, i64 1
  %used = load i64, ptr %used.slot, align 8
  %data = getelementptr inbounds i64, ptr %base, i64 %used
  %source = inttoptr i64 %address to ptr
  %single = icmp eq i64 %size, 8
  br i1 %single, label %word, label %bytes
word:
  %value = load i64, ptr %source, align 1
  store i64 %value, ptr %data, align 8
  br label %close
bytes:
  call void @llvm.memcpy.p0.p0.i64(ptr %data, ptr %source, i64 %size, i1 false)
  br label %close
close:
  %tail = add i64 %used, %words
  %address.slot = getelementptr inbounds i64, ptr %base, i64 %tail
  store i64 %address, ptr %address.slot, align 8
  %size.at = add i64 %tail, 1
  %size.slot = getelementptr inbounds i64, ptr %base, i64 %size.at
  store i64 %size, ptr %size.slot, align 8
  %next = add i64 %tail, 2
  store i64 %next, ptr %used.slot, align 8
  ret void
}

define internal i64 @kith_attempt_word(i64 %address) {
entry:
  %state = call ptr @kith_attempt_state()
  %generation.slot = getelementptr inbounds i64, ptr %state, i64 15
  %generation = load i64, ptr %generation.slot, align 8
  %hash.wide = lshr i64 %address, 3
  %hash = and i64 %hash.wide, 511
  %pair = shl i64 %hash, 1
  %entry.at = add i64 %pair, 18
  %cache = getelementptr inbounds i64, ptr %state, i64 %entry.at
  %seen = load i64, ptr %cache, align 8
  %stamp.slot = getelementptr inbounds i64, ptr %cache, i64 1
  %stamp = load i64, ptr %stamp.slot, align 8
  %same.address = icmp eq i64 %seen, %address
  %same.stamp = icmp eq i64 %stamp, %generation
  %known = and i1 %same.address, %same.stamp
  br i1 %known, label %done, label %record
record:
  store i64 %address, ptr %cache, align 8
  store i64 %generation, ptr %stamp.slot, align 8
  call void @kith_attempt_save(ptr %state, i64 %address, i64 8)
  br label %done
done:
  ret i64 %address
}

define internal i64 @kith_attempt_byte(i64 %address) {
entry:
  %state = call ptr @kith_attempt_state()
  call void @kith_attempt_save(ptr %state, i64 %address, i64 1)
  ret i64 %address
}

define internal void @kith_attempt_range(ptr %address, i64 %size) {
entry:
  %positive = icmp sgt i64 %size, 0
  br i1 %positive, label %save, label %done
save:
  %state = call ptr @kith_attempt_state()
  %at = ptrtoint ptr %address to i64
  call void @kith_attempt_save(ptr %state, i64 %at, i64 %size)
  br label %done
done:
  ret void
}

define internal i64 @kith_attempt_slot(ptr %list, i64 %index) {
entry:
  %count = load i64, ptr %list, align 8
  %inside = icmp ult i64 %index, %count
  br i1 %inside, label %save, label %done
save:
  %items.slot = getelementptr inbounds i64, ptr %list, i64 1
  %items = load ptr, ptr %items.slot, align 8
  %item = getelementptr inbounds i64, ptr %items, i64 %index
  %address = ptrtoint ptr %item to i64
  %ignored = call i64 @kith_attempt_word(i64 %address)
  br label %done
done:
  ret i64 %index
}

define internal ptr @kith_attempt_list(ptr %list, i64 %extra) {
entry:
  %address = ptrtoint ptr %list to i64
  %count.logged = call i64 @kith_attempt_word(i64 %address)
  %items.address = add i64 %address, 8
  %items.logged = call i64 @kith_attempt_word(i64 %items.address)
  %room.address = add i64 %address, 16
  %room.logged = call i64 @kith_attempt_word(i64 %room.address)
  %count = load i64, ptr %list, align 8
  %room.slot = getelementptr inbounds i64, ptr %list, i64 2
  %room = load i64, ptr %room.slot, align 8
  %all = icmp slt i64 %extra, 0
  %wanted = add i64 %count, %extra
  %past = icmp ugt i64 %wanted, %room
  %clipped = select i1 %past, i64 %room, i64 %wanted
  %end = select i1 %all, i64 %room, i64 %clipped
  %some = icmp ugt i64 %end, %count
  br i1 %some, label %save, label %done
save:
  %items.slot = getelementptr inbounds i64, ptr %list, i64 1
  %items = load ptr, ptr %items.slot, align 8
  %first = getelementptr inbounds i64, ptr %items, i64 %count
  %start = ptrtoint ptr %first to i64
  %slots = sub i64 %end, %count
  %single = icmp eq i64 %slots, 1
  br i1 %single, label %word, label %range
word:
  %slot.logged = call i64 @kith_attempt_word(i64 %start)
  br label %done
range:
  %state = call ptr @kith_attempt_state()
  %bytes = shl i64 %slots, 3
  call void @kith_attempt_save(ptr %state, i64 %start, i64 %bytes)
  br label %done
done:
  ret ptr %list
}

define internal void @kith_attempt_copy(ptr %destination, ptr %source, i64 %size) {
entry:
  call void @kith_attempt_range(ptr %destination, i64 %size)
  call void @llvm.memmove.p0.p0.i64(ptr %destination, ptr %source, i64 %size, i1 false)
  ret void
}

define internal void @kith_attempt_clear(ptr %destination, i64 %size) {
entry:
  call void @kith_attempt_range(ptr %destination, i64 %size)
  call void @llvm.memset.p0.i64(ptr %destination, i8 0, i64 %size, i1 false)
  ret void
}

define internal void @kith_attempt_fill(ptr %destination, i64 %size, i64 %value) {
entry:
  call void @kith_attempt_range(ptr %destination, i64 %size)
  %byte = trunc i64 %value to i8
  call void @llvm.memset.p0.i64(ptr %destination, i8 %byte, i64 %size, i1 false)
  ret void
}

define internal i64 @kith_attempt_write_string(ptr %destination, ptr %text) {
entry:
  %length.narrow = call i32 @lstrlenA(ptr %text)
  %length = zext i32 %length.narrow to i64
  %size = add i64 %length, 1
  call void @kith_attempt_range(ptr %destination, i64 %size)
  call void @llvm.memcpy.p0.p0.i64(ptr %destination, ptr %text, i64 %size, i1 false)
  ret i64 %length
}

define internal void @kith_attempt_track(ptr %block) {
entry:
  %missing = icmp eq ptr %block, null
  br i1 %missing, label %done, label %look
look:
  %state = call ptr @kith_attempt_current()
  %outside = icmp eq ptr %state, null
  br i1 %outside, label %done, label %keep
keep:
  call void @kith_attempt_push(ptr %state, i64 5, ptr %block)
  br label %done
done:
  ret void
}

)LLVM" R"LLVM(
define internal ptr @kith_heap_alloc(ptr %heap, i32 %flags, i64 %bytes) {
entry:
  %block = call ptr @HeapAlloc(ptr %heap, i32 %flags, i64 %bytes)
  %live = load atomic i32, ptr @kith_attempt_live monotonic, align 4
  %quiet = icmp eq i32 %live, 0
  br i1 %quiet, label %done, label %track
track:
  call void @kith_attempt_track(ptr %block)
  br label %done
done:
  ret ptr %block
}

define internal i32 @kith_heap_free(ptr %heap, i32 %flags, ptr %block) {
entry:
  %live = load atomic i32, ptr @kith_attempt_live monotonic, align 4
  %quiet = icmp eq i32 %live, 0
  br i1 %quiet, label %release, label %look
look:
  %state = call ptr @kith_attempt_current()
  %outside = icmp eq ptr %state, null
  %missing = icmp eq ptr %block, null
  %direct = or i1 %outside, %missing
  br i1 %direct, label %release, label %later
later:
  call void @kith_attempt_push(ptr %state, i64 8, ptr %block)
  ret i32 1
release:
  %result = call i32 @HeapFree(ptr %heap, i32 %flags, ptr %block)
  ret i32 %result
}

define internal ptr @kith_heap_realloc(ptr %heap, i32 %flags, ptr %block, i64 %bytes) {
entry:
  %live = load atomic i32, ptr @kith_attempt_live monotonic, align 4
  %quiet = icmp eq i32 %live, 0
  br i1 %quiet, label %resize, label %look
look:
  %state = call ptr @kith_attempt_current()
  %outside = icmp eq ptr %state, null
  br i1 %outside, label %resize, label %move
resize:
  %resized = call ptr @HeapReAlloc(ptr %heap, i32 %flags, ptr %block, i64 %bytes)
  ret ptr %resized
move:
  %moved = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %bytes)
  %failed = icmp eq ptr %moved, null
  br i1 %failed, label %done, label %track
track:
  call void @kith_attempt_push(ptr %state, i64 5, ptr %moved)
  %empty = icmp eq ptr %block, null
  br i1 %empty, label %done, label %copy
copy:
  %old = call i64 @kith_attempt_block_size(ptr %block)
  %smaller = icmp ult i64 %old, %bytes
  %keep = select i1 %smaller, i64 %old, i64 %bytes
  call void @llvm.memcpy.p0.p0.i64(ptr %moved, ptr %block, i64 %keep, i1 false)
  call void @kith_attempt_push(ptr %state, i64 8, ptr %block)
  br label %done
done:
  ret ptr %moved
}

define internal i1 @kith_attempt_hold(i64 %kind, ptr %text, i64 %length) {
entry:
  %state = call ptr @kith_attempt_current()
  %outside = icmp eq ptr %state, null
  br i1 %outside, label %pass, label %hold
pass:
  ret i1 false
hold:
  %list = getelementptr inbounds i64, ptr %state, i64 11
  %extra = add i64 %length, 8
  %base = call ptr @kith_attempt_reserve(ptr %list, i64 %extra, i64 0)
  %used.slot = getelementptr inbounds i64, ptr %list, i64 1
  %used = load i64, ptr %used.slot, align 8
  %header.slot = getelementptr inbounds i8, ptr %base, i64 %used
  %shifted = shl i64 %length, 1
  %header = or i64 %shifted, %kind
  store i64 %header, ptr %header.slot, align 1
  %body.at = add i64 %used, 8
  %body = getelementptr inbounds i8, ptr %base, i64 %body.at
  call void @llvm.memcpy.p0.p0.i64(ptr %body, ptr %text, i64 %length, i1 false)
  %next = add i64 %body.at, %length
  store i64 %next, ptr %used.slot, align 8
  ret i1 true
}

define internal void @kith_attempt_show(ptr %state) {
entry:
  %list = getelementptr inbounds i64, ptr %state, i64 11
  %base = load ptr, ptr %list, align 8
  %used.slot = getelementptr inbounds i64, ptr %list, i64 1
  %used = load i64, ptr %used.slot, align 8
  store i64 0, ptr %used.slot, align 8
  br label %loop
loop:
  %at = phi i64 [ 0, %entry ], [ %after, %shown ]
  %more = icmp ult i64 %at, %used
  br i1 %more, label %record, label %done
record:
  %header.slot = getelementptr inbounds i8, ptr %base, i64 %at
  %header = load i64, ptr %header.slot, align 1
  %kind = and i64 %header, 1
  %length = lshr i64 %header, 1
  %body.at = add i64 %at, 8
  %body = getelementptr inbounds i8, ptr %base, i64 %body.at
  %context = call ptr @kith_worker_context()
  %primary = icmp eq ptr %context, null
  br i1 %primary, label %direct, label %held
held:
  call void @kith_hold_output(ptr %context, i64 %kind, ptr %body, i64 %length)
  br label %shown
direct:
  %error = icmp ne i64 %kind, 0
  br i1 %error, label %err, label %out
err:
  call void @kith_err_put(ptr %body, i64 %length)
  br label %shown
out:
  call void @kith_out_put(ptr %body, i64 %length)
  br label %shown
shown:
  %after = add i64 %body.at, %length
  br label %loop
done:
  ret void
}

)LLVM" R"LLVM(
define internal void @kith_attempt_undo(ptr %state, ptr %level) {
entry:
  %log.slot = getelementptr inbounds i64, ptr %state, i64 2
  %log = load ptr, ptr %log.slot, align 8
  %log.used.slot = getelementptr inbounds i64, ptr %state, i64 3
  %log.top = load i64, ptr %log.used.slot, align 8
  %log.mark.slot = getelementptr inbounds i64, ptr %level, i64 1
  %log.mark = load i64, ptr %log.mark.slot, align 8
  br label %undo
undo:
  %top = phi i64 [ %log.top, %entry ], [ %below, %restored ]
  %more = icmp ugt i64 %top, %log.mark
  br i1 %more, label %entry.read, label %drop
entry.read:
  %size.at = sub i64 %top, 1
  %size.slot = getelementptr inbounds i64, ptr %log, i64 %size.at
  %size = load i64, ptr %size.slot, align 8
  %address.at = sub i64 %top, 2
  %address.slot = getelementptr inbounds i64, ptr %log, i64 %address.at
  %address = load i64, ptr %address.slot, align 8
  %words.part = add i64 %size, 7
  %words = lshr i64 %words.part, 3
  %below = sub i64 %address.at, %words
  %data = getelementptr inbounds i64, ptr %log, i64 %below
  %target = inttoptr i64 %address to ptr
  %single = icmp eq i64 %size, 8
  br i1 %single, label %word, label %bytes
word:
  %value = load i64, ptr %data, align 8
  store i64 %value, ptr %target, align 1
  br label %restored
bytes:
  call void @llvm.memcpy.p0.p0.i64(ptr %target, ptr %data, i64 %size, i1 false)
  br label %restored
restored:
  br label %undo
drop:
  store i64 %log.mark, ptr %log.used.slot, align 8
  %heap = call ptr @GetProcessHeap()
  %made.slot = getelementptr inbounds i64, ptr %state, i64 5
  %made = load ptr, ptr %made.slot, align 8
  %made.used.slot = getelementptr inbounds i64, ptr %state, i64 6
  %made.top = load i64, ptr %made.used.slot, align 8
  %made.mark.slot = getelementptr inbounds i64, ptr %level, i64 2
  %made.mark = load i64, ptr %made.mark.slot, align 8
  br label %release
release:
  %at = phi i64 [ %made.top, %drop ], [ %at.below, %free ]
  %left = icmp ugt i64 %at, %made.mark
  br i1 %left, label %free, label %finish
free:
  %at.below = sub i64 %at, 1
  %block.slot = getelementptr inbounds ptr, ptr %made, i64 %at.below
  %block = load ptr, ptr %block.slot, align 8
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %block)
  br label %release
finish:
  store i64 %made.mark, ptr %made.used.slot, align 8
  %freed.mark.slot = getelementptr inbounds i64, ptr %level, i64 3
  %freed.mark = load i64, ptr %freed.mark.slot, align 8
  %freed.used.slot = getelementptr inbounds i64, ptr %state, i64 9
  store i64 %freed.mark, ptr %freed.used.slot, align 8
  %held.mark.slot = getelementptr inbounds i64, ptr %level, i64 4
  %held.mark = load i64, ptr %held.mark.slot, align 8
  %held.used.slot = getelementptr inbounds i64, ptr %state, i64 12
  store i64 %held.mark, ptr %held.used.slot, align 8
  ret void
}

define internal void @kith_attempt_settle(ptr %state) {
entry:
  %log.used.slot = getelementptr inbounds i64, ptr %state, i64 3
  store i64 0, ptr %log.used.slot, align 8
  %made.used.slot = getelementptr inbounds i64, ptr %state, i64 6
  store i64 0, ptr %made.used.slot, align 8
  %heap = call ptr @GetProcessHeap()
  %freed.slot = getelementptr inbounds i64, ptr %state, i64 8
  %freed = load ptr, ptr %freed.slot, align 8
  %freed.used.slot = getelementptr inbounds i64, ptr %state, i64 9
  %freed.used = load i64, ptr %freed.used.slot, align 8
  store i64 0, ptr %freed.used.slot, align 8
  br label %loop
loop:
  %at = phi i64 [ 0, %entry ], [ %next, %free ]
  %more = icmp ult i64 %at, %freed.used
  br i1 %more, label %free, label %show
free:
  %block.slot = getelementptr inbounds ptr, ptr %freed, i64 %at
  %block = load ptr, ptr %block.slot, align 8
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %block)
  %next = add i64 %at, 1
  br label %loop
show:
  call void @kith_attempt_show(ptr %state)
  ret void
}

)LLVM" R"LLVM(
define internal i64 @kith_attempt_run(ptr %task, i64 %frame) {
entry:
  %level = alloca [40 x i64], align 16
  %state = call ptr @kith_attempt_state()
  %level.slot = getelementptr inbounds i64, ptr %state, i64 1
  %outer = load ptr, ptr %level.slot, align 8
  store ptr %outer, ptr %level, align 8
  %log.used.slot = getelementptr inbounds i64, ptr %state, i64 3
  %log.used = load i64, ptr %log.used.slot, align 8
  %mark.log = getelementptr inbounds i64, ptr %level, i64 1
  store i64 %log.used, ptr %mark.log, align 8
  %made.used.slot = getelementptr inbounds i64, ptr %state, i64 6
  %made.used = load i64, ptr %made.used.slot, align 8
  %mark.made = getelementptr inbounds i64, ptr %level, i64 2
  store i64 %made.used, ptr %mark.made, align 8
  %freed.used.slot = getelementptr inbounds i64, ptr %state, i64 9
  %freed.used = load i64, ptr %freed.used.slot, align 8
  %mark.freed = getelementptr inbounds i64, ptr %level, i64 3
  store i64 %freed.used, ptr %mark.freed, align 8
  %held.used.slot = getelementptr inbounds i64, ptr %state, i64 12
  %held.used = load i64, ptr %held.used.slot, align 8
  %mark.held = getelementptr inbounds i64, ptr %level, i64 4
  store i64 %held.used, ptr %mark.held, align 8
  store ptr %level, ptr %level.slot, align 8
  %depth = load i64, ptr %state, align 8
  %deeper = add i64 %depth, 1
  store i64 %deeper, ptr %state, align 8
  %generation.slot = getelementptr inbounds i64, ptr %state, i64 15
  %generation = load i64, ptr %generation.slot, align 8
  %generation.next = add i64 %generation, 1
  store i64 %generation.next, ptr %generation.slot, align 8
  %primary = icmp eq ptr %state, @kith_attempt_main
  br i1 %primary, label %enter.main, label %enter.worker
enter.main:
  %main.live = load i32, ptr @kith_attempt_live, align 4
  %main.more = add i32 %main.live, 1
  store atomic i32 %main.more, ptr @kith_attempt_live monotonic, align 4
  br label %run
enter.worker:
  %entered = atomicrmw add ptr @kith_attempt_live, i32 1 seq_cst, align 4
  br label %run
run:
  %buffer = getelementptr inbounds i64, ptr %level, i64 8
  %result = call i64 @kith_attempt_call(ptr %task, i64 %frame, ptr %buffer)
  %failed = icmp slt i64 %result, 0
  br i1 %failed, label %rollback, label %leave
rollback:
  call void @kith_attempt_undo(ptr %state, ptr %level)
  br label %leave
leave:
  store ptr %outer, ptr %level.slot, align 8
  store i64 %depth, ptr %state, align 8
  %generation.after = load i64, ptr %generation.slot, align 8
  %generation.last = add i64 %generation.after, 1
  store i64 %generation.last, ptr %generation.slot, align 8
  %outermost = icmp eq i64 %depth, 0
  br i1 %outermost, label %check, label %done
check:
  %freed.left = load i64, ptr %freed.used.slot, align 8
  %held.left = load i64, ptr %held.used.slot, align 8
  %pending = or i64 %freed.left, %held.left
  %quiet = icmp eq i64 %pending, 0
  store i64 0, ptr %log.used.slot, align 8
  store i64 0, ptr %made.used.slot, align 8
  br i1 %quiet, label %done, label %settle
settle:
  call void @kith_attempt_settle(ptr %state)
  br label %done
done:
  br i1 %primary, label %leave.main, label %leave.worker
leave.main:
  %main.now = load i32, ptr @kith_attempt_live, align 4
  %main.less = sub i32 %main.now, 1
  store atomic i32 %main.less, ptr @kith_attempt_live monotonic, align 4
  ret i64 %result
leave.worker:
  %left = atomicrmw sub ptr @kith_attempt_live, i32 1 seq_cst, align 4
  ret i64 %result
}

)LLVM" R"LLVM(
define internal void @kith_attempt_fail(ptr %text) {
entry:
  %state = call ptr @kith_attempt_current()
  %outside = icmp eq ptr %state, null
  br i1 %outside, label %pass, label %escape
pass:
  ret void
escape:
  %length.narrow = call i32 @lstrlenA(ptr %text)
  %length = zext i32 %length.narrow to i64
  br label %scan
scan:
  %at = phi i64 [ 0, %escape ], [ %at.next, %advance ]
  %room = sub i64 %length, %at
  %fits = icmp uge i64 %room, 9
  br i1 %fits, label %compare, label %whole
compare:
  %spot = getelementptr inbounds i8, ptr %text, i64 %at
  br label %match
match:
  %i = phi i64 [ 0, %compare ], [ %i.next, %same ]
  %matched = icmp eq i64 %i, 9
  br i1 %matched, label %found, label %check
check:
  %have.slot = getelementptr inbounds i8, ptr %spot, i64 %i
  %have = load i8, ptr %have.slot, align 1
  %want.slot = getelementptr inbounds [10 x i8], ptr @kith_attempt_error_mark, i64 0, i64 %i
  %want = load i8, ptr %want.slot, align 1
  %equal = icmp eq i8 %have, %want
  br i1 %equal, label %same, label %advance
same:
  %i.next = add i64 %i, 1
  br label %match
advance:
  %at.next = add i64 %at, 1
  br label %scan
found:
  %start.found = add i64 %at, 9
  br label %begin
whole:
  br label %begin
begin:
  %start = phi i64 [ %start.found, %found ], [ 0, %whole ]
  br label %end.scan
end.scan:
  %end = phi i64 [ %start, %begin ], [ %end.next, %end.step ]
  %ended = icmp uge i64 %end, %length
  br i1 %ended, label %copy, label %end.look
end.look:
  %char.slot = getelementptr inbounds i8, ptr %text, i64 %end
  %char = load i8, ptr %char.slot, align 1
  %newline = icmp eq i8 %char, 10
  %return = icmp eq i8 %char, 13
  %stop = or i1 %newline, %return
  br i1 %stop, label %copy, label %end.step
end.step:
  %end.next = add i64 %end, 1
  br label %end.scan
copy:
  %size = sub i64 %end, %start
  %bytes = add i64 %size, 1
  %heap = call ptr @GetProcessHeap()
  %why.slot = getelementptr inbounds i64, ptr %state, i64 14
  %old = load ptr, ptr %why.slot, align 8
  %had = icmp ne ptr %old, null
  br i1 %had, label %forget, label %make
forget:
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %old)
  br label %make
make:
  %why = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %bytes)
  %from = getelementptr inbounds i8, ptr %text, i64 %start
  call void @llvm.memcpy.p0.p0.i64(ptr %why, ptr %from, i64 %size, i1 false)
  %terminator = getelementptr inbounds i8, ptr %why, i64 %size
  store i8 0, ptr %terminator, align 1
  store ptr %why, ptr %why.slot, align 8
  %level.slot = getelementptr inbounds i64, ptr %state, i64 1
  %level = load ptr, ptr %level.slot, align 8
  %buffer = getelementptr inbounds i64, ptr %level, i64 8
  call void @kith_attempt_escape(ptr %buffer)
  unreachable
}

define internal ptr @kith_attempt_why() {
entry:
  %state = call ptr @kith_attempt_state()
  %why.slot = getelementptr inbounds i64, ptr %state, i64 14
  %why = load ptr, ptr %why.slot, align 8
  %missing = icmp eq ptr %why, null
  %source = select i1 %missing, ptr @kith_empty_string, ptr %why
  %length.narrow = call i32 @lstrlenA(ptr %source)
  %length = zext i32 %length.narrow to i64
  %bytes = add i64 %length, 1
  %heap = call ptr @GetProcessHeap()
  %copy = call ptr @kith_heap_alloc(ptr %heap, i32 0, i64 %bytes)
  call void @llvm.memcpy.p0.p0.i64(ptr %copy, ptr %source, i64 %bytes, i1 false)
  ret ptr %copy
}

define internal void @kith_attempt_drop(ptr %state) {
entry:
  %missing = icmp eq ptr %state, null
  br i1 %missing, label %done, label %free
free:
  %heap = call ptr @GetProcessHeap()
  br label %loop
loop:
  %index = phi i64 [ 2, %free ], [ %next, %step ]
  %more = icmp ult i64 %index, 12
  br i1 %more, label %look, label %last
look:
  %slot = getelementptr inbounds i64, ptr %state, i64 %index
  %block = load ptr, ptr %slot, align 8
  %have = icmp ne ptr %block, null
  br i1 %have, label %release, label %step
release:
  %ignored = call i32 @HeapFree(ptr %heap, i32 0, ptr %block)
  br label %step
step:
  %next = add i64 %index, 3
  br label %loop
last:
  %why.slot = getelementptr inbounds i64, ptr %state, i64 14
  %why = load ptr, ptr %why.slot, align 8
  %why.have = icmp ne ptr %why, null
  br i1 %why.have, label %why.free, label %state.free
why.free:
  %ignored.why = call i32 @HeapFree(ptr %heap, i32 0, ptr %why)
  br label %state.free
state.free:
  %ignored.state = call i32 @HeapFree(ptr %heap, i32 0, ptr %state)
  br label %done
done:
  ret void
}

define internal ptr @kith_together_alone(ptr %task, ptr %frame) {
entry:
  %flags.slot = getelementptr inbounds i64, ptr %frame, i64 3
  %flags = load i64, ptr %flags.slot, align 8
  %kept = and i64 %flags, 3
  %alone = or i64 %kept, 256
  store i64 %alone, ptr %flags.slot, align 8
  %parts = call ptr @kith_together(ptr %task, ptr %frame)
  ret ptr %parts
}
)LLVM";
}

std::string LlvmEmitter::attemptRuntime() const {
    return std::string(portableTarget() ? kPosixJump : kWindowsJump) + kAttemptCore;
}
}
