#include "llvm_emitter.hpp"

namespace kith {
std::string LlvmEmitter::workerRuntime() const {
    return R"LLVM(
@kith_pool_lock = internal global [64 x i8] zeroinitializer, align 16
@kith_pool_work = internal global [64 x i8] zeroinitializer, align 16
@kith_pool_idle = internal global [64 x i8] zeroinitializer, align 16
@kith_order_lock = internal global [64 x i8] zeroinitializer, align 16
@kith_shared_lock = internal global [64 x i8] zeroinitializer, align 16
@kith_worker_slot = internal global i32 -1, align 4
@kith_workers_active = internal global i32 0, align 4
@kith_cpu_count = internal global i64 0, align 8
@kith_pool_threads = internal global i64 0, align 8
@kith_job_open = internal global i32 0, align 4
@kith_job_joined = internal global i64 0, align 8
@kith_job_wanted = internal global i64 0, align 8
@kith_job_inside = internal global i64 0, align 8
@kith_job_task = internal global ptr null, align 8
@kith_job_frame = internal global ptr null, align 8
@kith_job_first = internal global i64 0, align 8
@kith_job_size = internal global i64 0, align 8
@kith_job_extra = internal global i64 0, align 8
@kith_job_chunks = internal global i64 0, align 8
@kith_job_parts = internal global ptr null, align 8
@kith_job_seed = internal global i64 0, align 8
@kith_job_outputs = internal global ptr null, align 8
@kith_job_printed = internal global i64 0, align 8
@kith_fail_chunk = internal global i64 -1, align 8
@kith_job_next = internal global [8 x i64] zeroinitializer, align 64

define internal ptr @kith_worker_context() {
entry:
  %active = load atomic i32, ptr @kith_workers_active monotonic, align 4
  %none = icmp eq i32 %active, 0
  br i1 %none, label %outside, label %lookup
lookup:
  %slot = load i32, ptr @kith_worker_slot, align 4
  %context = call ptr @TlsGetValue(i32 %slot)
  ret ptr %context
outside:
  ret ptr null
}

define internal ptr @kith_rand_state() {
entry:
  %context = call ptr @kith_worker_context()
  %outside = icmp eq ptr %context, null
  %own = getelementptr inbounds i64, ptr %context, i64 3
  %state = select i1 %outside, ptr @kith_rand_seed, ptr %own
  ret ptr %state
}

define internal i64 @kith_chunk_seed(i64 %base, i64 %chunk) {
entry:
  %position = add i64 %chunk, 1
  %offset = mul i64 %position, -7046029254386353131
  %s0 = add i64 %base, %offset
  %s1 = lshr i64 %s0, 30
  %s2 = xor i64 %s0, %s1
  %s3 = mul i64 %s2, -4658895280553007687
  %s4 = lshr i64 %s3, 27
  %s5 = xor i64 %s3, %s4
  %s6 = mul i64 %s5, -7723592293110705685
  %s7 = lshr i64 %s6, 31
  %s8 = xor i64 %s6, %s7
  %zero = icmp eq i64 %s8, 0
  %seed = select i1 %zero, i64 88172645463325252, i64 %s8
  ret i64 %seed
}

define internal void @kith_shared_enter() {
entry:
  call void @AcquireSRWLockExclusive(ptr @kith_shared_lock)
  ret void
}

define internal void @kith_shared_leave() {
entry:
  call void @ReleaseSRWLockExclusive(ptr @kith_shared_lock)
  ret void
}

define internal void @kith_hold_output(ptr %context, i64 %kind, ptr %text, i64 %length) {
entry:
  %empty = icmp eq i64 %length, 0
  br i1 %empty, label %done, label %measure
measure:
  %used.slot = getelementptr inbounds i64, ptr %context, i64 1
  %room.slot = getelementptr inbounds i64, ptr %context, i64 2
  %last.slot = getelementptr inbounds i64, ptr %context, i64 4
  %used = load i64, ptr %used.slot, align 8
  %room = load i64, ptr %room.slot, align 8
  %header.end = add i64 %used, 8
  %needed = add i64 %header.end, %length
  %fits = icmp ule i64 %needed, %room
  br i1 %fits, label %choose, label %grow
grow:
  %doubled = shl i64 %needed, 1
  %bigger = add i64 %doubled, 256
  %heap = call ptr @GetProcessHeap()
  %old = load ptr, ptr %context, align 8
  %fresh = icmp eq ptr %old, null
  br i1 %fresh, label %create, label %extend
create:
  %created = call ptr @HeapAlloc(ptr %heap, i32 0, i64 %bigger)
  br label %grown
extend:
  %extended = call ptr @HeapReAlloc(ptr %heap, i32 0, ptr %old, i64 %bigger)
  br label %grown
grown:
  %buffer.new = phi ptr [ %created, %create ], [ %extended, %extend ]
  %failed = icmp eq ptr %buffer.new, null
  br i1 %failed, label %done, label %keep
keep:
  store ptr %buffer.new, ptr %context, align 8
  store i64 %bigger, ptr %room.slot, align 8
  br label %choose
choose:
  %buffer = load ptr, ptr %context, align 8
  %last = load i64, ptr %last.slot, align 8
  %has.last = icmp sge i64 %last, 0
  br i1 %has.last, label %compare, label %begin
compare:
  %last.header = getelementptr inbounds i8, ptr %buffer, i64 %last
  %header = load i64, ptr %last.header, align 1
  %last.kind = and i64 %header, 1
  %same = icmp eq i64 %last.kind, %kind
  br i1 %same, label %extend.entry, label %begin
extend.entry:
  %added = shl i64 %length, 1
  %header.more = add i64 %header, %added
  store i64 %header.more, ptr %last.header, align 1
  br label %copy
begin:
  %new.header = getelementptr inbounds i8, ptr %buffer, i64 %used
  %shifted = shl i64 %length, 1
  %header.new = or i64 %shifted, %kind
  store i64 %header.new, ptr %new.header, align 1
  store i64 %used, ptr %last.slot, align 8
  br label %copy
copy:
  %start = phi i64 [ %used, %extend.entry ], [ %header.end, %begin ]
  %target = getelementptr inbounds i8, ptr %buffer, i64 %start
  call void @llvm.memcpy.p0.p0.i64(ptr %target, ptr %text, i64 %length, i1 false)
  %after = add i64 %start, %length
  store i64 %after, ptr %used.slot, align 8
  br label %done
done:
  ret void
}

define internal void @kith_print_held(ptr %buffer, i64 %used) {
entry:
  br label %loop
loop:
  %at = phi i64 [ 0, %entry ], [ %after, %printed ]
  %more = icmp ult i64 %at, %used
  br i1 %more, label %record, label %done
record:
  %header.slot = getelementptr inbounds i8, ptr %buffer, i64 %at
  %header = load i64, ptr %header.slot, align 1
  %length = lshr i64 %header, 1
  %kind = and i64 %header, 1
  %start = add i64 %at, 8
  %text = getelementptr inbounds i8, ptr %buffer, i64 %start
  %normal = icmp eq i64 %kind, 0
  br i1 %normal, label %standard, label %error
standard:
  call void @kith_out_put(ptr %text, i64 %length)
  br label %printed
error:
  call void @kith_err_put(ptr %text, i64 %length)
  br label %printed
printed:
  %after = add i64 %start, %length
  br label %loop
done:
  ret void
}

define internal void @kith_together_note(ptr %place, i64 %reason) {
entry:
  %none = icmp eq ptr %place, null
  br i1 %none, label %done, label %print
print:
  %is.nested = icmp eq i64 %reason, 1
  %is.single = icmp eq i64 %reason, 2
  %is.alone = icmp eq i64 %reason, 3
  %is.short = icmp eq i64 %reason, 4
  %text.a = select i1 %is.short, ptr @kith_note_short, ptr @kith_note_probe
  %text.b = select i1 %is.alone, ptr @kith_note_alone, ptr %text.a
  %text.c = select i1 %is.single, ptr @kith_note_single, ptr %text.b
  %text = select i1 %is.nested, ptr @kith_note_nested, ptr %text.c
  call void @kith_print_err(ptr @kith_note_head)
  call void @kith_print_err(ptr %place)
  call void @kith_print_err(ptr @kith_note_middle)
  call void @kith_print_err(ptr %text)
  call void @kith_print_err(ptr @kith_note_tail)
  br label %done
done:
  ret void
}

define internal void @kith_await_turn(i64 %chunk) {
entry:
  call void @AcquireSRWLockExclusive(ptr @kith_order_lock)
  %known = load i64, ptr @kith_fail_chunk, align 8
  %earlier = icmp ult i64 %known, %chunk
  br i1 %earlier, label %other, label %claim
claim:
  store i64 %chunk, ptr @kith_fail_chunk, align 8
  call void @ReleaseSRWLockExclusive(ptr @kith_order_lock)
  br label %poll
poll:
  call void @AcquireSRWLockExclusive(ptr @kith_order_lock)
  %winner = load i64, ptr @kith_fail_chunk, align 8
  %printed = load i64, ptr @kith_job_printed, align 8
  call void @ReleaseSRWLockExclusive(ptr @kith_order_lock)
  %mine = icmp eq i64 %winner, %chunk
  br i1 %mine, label %check, label %forever
check:
  %ready = icmp uge i64 %printed, %chunk
  br i1 %ready, label %done, label %wait
wait:
  call void @Sleep(i32 1)
  br label %poll
other:
  call void @ReleaseSRWLockExclusive(ptr @kith_order_lock)
  br label %forever
forever:
  call void @Sleep(i32 1000)
  br label %forever
done:
  ret void
}

define internal void @kith_finish_chunk(i64 %chunk, ptr %context) {
entry:
  %used.slot = getelementptr inbounds i64, ptr %context, i64 1
  %room.slot = getelementptr inbounds i64, ptr %context, i64 2
  %last.slot = getelementptr inbounds i64, ptr %context, i64 4
  %used = load i64, ptr %used.slot, align 8
  %buffer = load ptr, ptr %context, align 8
  store ptr null, ptr %context, align 8
  store i64 0, ptr %used.slot, align 8
  store i64 0, ptr %room.slot, align 8
  store i64 -1, ptr %last.slot, align 8
  %heap = call ptr @GetProcessHeap()
  call void @AcquireSRWLockExclusive(ptr @kith_order_lock)
  %outputs = load ptr, ptr @kith_job_outputs, align 8
  %chunks = load i64, ptr @kith_job_chunks, align 8
  %own = shl i64 %chunk, 1
  %own.state = getelementptr inbounds i64, ptr %outputs, i64 %own
  %own.buffer = getelementptr inbounds i64, ptr %own.state, i64 1
  %state = add i64 %used, 1
  store i64 %state, ptr %own.state, align 8
  store ptr %buffer, ptr %own.buffer, align 8
  %first = load i64, ptr @kith_job_printed, align 8
  br label %loop
loop:
  %next = phi i64 [ %first, %entry ], [ %following, %advance ]
  %more = icmp ult i64 %next, %chunks
  br i1 %more, label %check, label %done
check:
  %index = shl i64 %next, 1
  %state.slot = getelementptr inbounds i64, ptr %outputs, i64 %index
  %ready.state = load i64, ptr %state.slot, align 8
  %ready = icmp ne i64 %ready.state, 0
  br i1 %ready, label %print, label %done
print:
  %buffer.slot = getelementptr inbounds i64, ptr %state.slot, i64 1
  %held = load ptr, ptr %buffer.slot, align 8
  %silent = icmp eq ptr %held, null
  br i1 %silent, label %advance, label %show
show:
  %held.used = sub i64 %ready.state, 1
  call void @kith_print_held(ptr %held, i64 %held.used)
  %freed = call i32 @HeapFree(ptr %heap, i32 0, ptr %held)
  br label %advance
advance:
  %following = add i64 %next, 1
  br label %loop
done:
  %printed = phi i64 [ %next, %loop ], [ %next, %check ]
  store i64 %printed, ptr @kith_job_printed, align 8
  call void @ReleaseSRWLockExclusive(ptr @kith_order_lock)
  ret void
}

)LLVM" R"LLVM(
define internal void @kith_run_chunk(ptr %task, ptr %frame, i64 %first, i64 %size, i64 %extra, ptr %parts, i64 %chunk) {
entry:
  %base = mul i64 %chunk, %size
  %longer = icmp ult i64 %chunk, %extra
  %skipped = select i1 %longer, i64 %chunk, i64 %extra
  %offset = add i64 %base, %skipped
  %begin = add i64 %first, %offset
  %bonus = zext i1 %longer to i64
  %rounds = add i64 %size, %bonus
  %end = add i64 %begin, %rounds
  %slot = add i64 %chunk, 3
  %part.slot = getelementptr inbounds ptr, ptr %parts, i64 %slot
  %part = load ptr, ptr %part.slot, align 8
  %ignored = call i64 %task(ptr %frame, i64 %begin, i64 %end, ptr %part)
  ret void
}

define internal void @kith_run_job() {
entry:
  %context = alloca [8 x i64], align 16
  store ptr null, ptr %context, align 8
  %attempt.slot = getelementptr inbounds i64, ptr %context, i64 6
  store ptr null, ptr %attempt.slot, align 8
  %chunk.slot = getelementptr inbounds i64, ptr %context, i64 5
  %used.slot = getelementptr inbounds i64, ptr %context, i64 1
  %room.slot = getelementptr inbounds i64, ptr %context, i64 2
  %seed.slot = getelementptr inbounds i64, ptr %context, i64 3
  %last.slot = getelementptr inbounds i64, ptr %context, i64 4
  store i64 0, ptr %used.slot, align 8
  store i64 0, ptr %room.slot, align 8
  store i64 -1, ptr %last.slot, align 8
  %worker = load i32, ptr @kith_worker_slot, align 4
  %entered = call i32 @TlsSetValue(i32 %worker, ptr %context)
  %task = load ptr, ptr @kith_job_task, align 8
  %frame = load ptr, ptr @kith_job_frame, align 8
  %first = load i64, ptr @kith_job_first, align 8
  %size = load i64, ptr @kith_job_size, align 8
  %extra = load i64, ptr @kith_job_extra, align 8
  %chunks = load i64, ptr @kith_job_chunks, align 8
  %parts = load ptr, ptr @kith_job_parts, align 8
  %base = load i64, ptr @kith_job_seed, align 8
  br label %loop
loop:
  %chunk = atomicrmw add ptr @kith_job_next, i64 1 acq_rel
  %more = icmp ult i64 %chunk, %chunks
  br i1 %more, label %work, label %done
work:
  %seed = call i64 @kith_chunk_seed(i64 %base, i64 %chunk)
  store i64 %seed, ptr %seed.slot, align 8
  store i64 %chunk, ptr %chunk.slot, align 8
  call void @kith_run_chunk(ptr %task, ptr %frame, i64 %first, i64 %size, i64 %extra, ptr %parts, i64 %chunk)
  call void @kith_finish_chunk(i64 %chunk, ptr %context)
  br label %loop
done:
  %left = call i32 @TlsSetValue(i32 %worker, ptr null)
  ret void
}

define internal void @kith_wake_more() {
entry:
  call void @WakeConditionVariable(ptr @kith_pool_work)
  call void @WakeConditionVariable(ptr @kith_pool_work)
  ret void
}

define internal i32 @kith_worker_main(ptr %unused) {
entry:
  call void @AcquireSRWLockExclusive(ptr @kith_pool_lock)
  br label %check
check:
  %open = load i32, ptr @kith_job_open, align 4
  %is.open = icmp ne i32 %open, 0
  %joined = load i64, ptr @kith_job_joined, align 8
  %wanted = load i64, ptr @kith_job_wanted, align 8
  %room = icmp ult i64 %joined, %wanted
  %next = load atomic i64, ptr @kith_job_next monotonic, align 8
  %chunks = load i64, ptr @kith_job_chunks, align 8
  %pending = icmp ult i64 %next, %chunks
  %open.room = and i1 %is.open, %room
  %join.now = and i1 %open.room, %pending
  br i1 %join.now, label %join, label %wait
wait:
  %woken = call i32 @SleepConditionVariableSRW(ptr @kith_pool_work, ptr @kith_pool_lock, i32 -1, i32 0)
  br label %check
join:
  %joined.next = add i64 %joined, 1
  store i64 %joined.next, ptr @kith_job_joined, align 8
  %inside = load i64, ptr @kith_job_inside, align 8
  %inside.next = add i64 %inside, 1
  store i64 %inside.next, ptr @kith_job_inside, align 8
  %others = icmp ult i64 %joined.next, %wanted
  call void @ReleaseSRWLockExclusive(ptr @kith_pool_lock)
  br i1 %others, label %wake, label %work
wake:
  call void @kith_wake_more()
  br label %work
work:
  call void @kith_run_job()
  call void @AcquireSRWLockExclusive(ptr @kith_pool_lock)
  %inside.now = load i64, ptr @kith_job_inside, align 8
  %inside.left = sub i64 %inside.now, 1
  store i64 %inside.left, ptr @kith_job_inside, align 8
  %last = icmp eq i64 %inside.left, 0
  br i1 %last, label %finished, label %check
finished:
  call void @WakeConditionVariable(ptr @kith_pool_idle)
  br label %check
}

define internal void @kith_start_threads(i64 %wanted) {
entry:
  %existing = load i64, ptr @kith_pool_threads, align 8
  br label %loop
loop:
  %count = phi i64 [ %existing, %entry ], [ %grown, %created ]
  %missing = icmp ult i64 %count, %wanted
  br i1 %missing, label %create, label %done
create:
  %thread = call ptr @CreateThread(ptr null, i64 0, ptr @kith_worker_main, ptr null, i32 0, ptr null)
  %failed = icmp eq ptr %thread, null
  br i1 %failed, label %done, label %created
created:
  %closed = call i32 @kith_release_thread(ptr %thread)
  %grown = add i64 %count, 1
  store i64 %grown, ptr @kith_pool_threads, align 8
  br label %loop
done:
  ret void
}

define internal void @kith_share_job(i64 %start, i64 %limit) {
entry:
  %heap = call ptr @GetProcessHeap()
  %chunks = load i64, ptr @kith_job_chunks, align 8
  %bytes = shl i64 %chunks, 4
  %outputs = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %bytes)
  store ptr %outputs, ptr @kith_job_outputs, align 8
  store i64 %start, ptr @kith_job_printed, align 8
  %slot = load i32, ptr @kith_worker_slot, align 4
  %missing = icmp slt i32 %slot, 0
  br i1 %missing, label %prepare, label %open
prepare:
  %created = call i32 @TlsAlloc()
  store i32 %created, ptr @kith_worker_slot, align 4
  br label %open
open:
  %remaining = sub i64 %chunks, %start
  %few = icmp ult i64 %remaining, %limit
  %workers = select i1 %few, i64 %remaining, i64 %limit
  %helpers = sub i64 %workers, 1
  store atomic i32 1, ptr @kith_workers_active release, align 4
  store atomic i64 %start, ptr @kith_job_next monotonic, align 8
  store i64 0, ptr @kith_job_joined, align 8
  store i64 0, ptr @kith_job_inside, align 8
  store i64 %helpers, ptr @kith_job_wanted, align 8
  store i32 1, ptr @kith_job_open, align 4
  call void @ReleaseSRWLockExclusive(ptr @kith_pool_lock)
  call void @kith_wake_more()
  call void @kith_start_threads(i64 %helpers)
  call void @kith_run_job()
  call void @AcquireSRWLockExclusive(ptr @kith_pool_lock)
  store i32 0, ptr @kith_job_open, align 4
  br label %settle
settle:
  %inside = load i64, ptr @kith_job_inside, align 8
  %busy = icmp ne i64 %inside, 0
  br i1 %busy, label %wait, label %close
wait:
  %woken = call i32 @SleepConditionVariableSRW(ptr @kith_pool_idle, ptr @kith_pool_lock, i32 -1, i32 0)
  br label %settle
close:
  call void @ReleaseSRWLockExclusive(ptr @kith_pool_lock)
  store atomic i32 0, ptr @kith_workers_active release, align 4
  %freed = call i32 @HeapFree(ptr %heap, i32 0, ptr %outputs)
  ret void
}

define internal i64 @kith_worker_cpus() {
entry:
  %known = load i64, ptr @kith_cpu_count, align 8
  %missing = icmp eq i64 %known, 0
  br i1 %missing, label %ask, label %done
ask:
  %count = call i64 @kith_sys_cpu()
  store i64 %count, ptr @kith_cpu_count, align 8
  br label %done
done:
  %cpus = phi i64 [ %known, %entry ], [ %count, %ask ]
  ret i64 %cpus
}

define internal ptr @kith_new_parts(i64 %chunks, i64 %words) {
entry:
  %part.words = mul i64 %chunks, %words
  %pointers = add i64 %chunks, 3
  %total = add i64 %pointers, %part.words
  %bytes = shl i64 %total, 3
  %heap = call ptr @GetProcessHeap()
  %parts = call ptr @HeapAlloc(ptr %heap, i32 8, i64 %bytes)
  store i64 %chunks, ptr %parts, align 8
  %items = getelementptr inbounds i64, ptr %parts, i64 3
  %items.slot = getelementptr inbounds i64, ptr %parts, i64 1
  store ptr %items, ptr %items.slot, align 8
  %room.slot = getelementptr inbounds i64, ptr %parts, i64 2
  store i64 %chunks, ptr %room.slot, align 8
  br label %loop
loop:
  %chunk = phi i64 [ 0, %entry ], [ %next, %fill ]
  %more = icmp ult i64 %chunk, %chunks
  br i1 %more, label %fill, label %done
fill:
  %next = add i64 %chunk, 1
  %skipped = mul i64 %chunk, %words
  %offset = add i64 %pointers, %skipped
  %part = getelementptr inbounds i64, ptr %parts, i64 %offset
  %slot = getelementptr inbounds ptr, ptr %items, i64 %chunk
  store ptr %part, ptr %slot, align 8
  br label %loop
done:
  ret ptr %parts
}

define internal ptr @kith_together(ptr %task, ptr %frame) {
entry:
  %started = alloca i64, align 8
  %stopped = alloca i64, align 8
  %frequency = alloca i64, align 8
  %first = load i64, ptr %frame, align 8
  %limit.slot = getelementptr inbounds i64, ptr %frame, i64 1
  %limit = load i64, ptr %limit.slot, align 8
  %words.slot = getelementptr inbounds i64, ptr %frame, i64 2
  %words = load i64, ptr %words.slot, align 8
  %flags.slot = getelementptr inbounds i64, ptr %frame, i64 3
  %flags = load i64, ptr %flags.slot, align 8
  %place.slot = getelementptr inbounds i64, ptr %frame, i64 4
  %place = load ptr, ptr %place.slot, align 8
  %some = icmp slt i64 %first, %limit
  %distance = sub i64 %limit, %first
  %rounds = select i1 %some, i64 %distance, i64 0
  %waiting.bit = and i64 %flags, 1
  %waiting = icmp ne i64 %waiting.bit, 0
  %most = select i1 %waiting, i64 4096, i64 256
  %small = icmp ult i64 %rounds, %most
  %chunks = select i1 %small, i64 %rounds, i64 %most
  %parts = call ptr @kith_new_parts(i64 %chunks, i64 %words)
  %nothing = icmp eq i64 %chunks, 0
  br i1 %nothing, label %finished, label %divide
divide:
  %size = udiv i64 %rounds, %chunks
  %extra = urem i64 %rounds, %chunks
  %state = call ptr @kith_rand_state()
  %base = load i64, ptr %state, align 8
  %context = call ptr @kith_worker_context()
  %nested = icmp ne ptr %context, null
  %light.bit = and i64 %flags, 2
  %light = icmp ne i64 %light.bit, 0
  %quick = and i1 %light, %small
  %one = icmp eq i64 %chunks, 1
  %cpus = call i64 @kith_worker_cpus()
  %workers.default = select i1 %waiting, i64 256, i64 %cpus
  %asked = lshr i64 %flags, 8
  %chosen = icmp ne i64 %asked, 0
  %workers = select i1 %chosen, i64 %asked, i64 %workers.default
  %alone = icmp ult i64 %workers, 2
  %r2 = or i1 %quick, %one
  %r3 = or i1 %nested, %r2
  %sequential = or i1 %r3, %alone
  %why.a = select i1 %quick, i64 4, i64 0
  %why.b = select i1 %alone, i64 3, i64 %why.a
  %why.c = select i1 %one, i64 2, i64 %why.b
  %why = select i1 %nested, i64 1, i64 %why.c
  br i1 %sequential, label %serial, label %probe
probe:
  %direct = or i1 %waiting, %small
  br i1 %direct, label %share, label %measure
measure:
  %seed.first = call i64 @kith_chunk_seed(i64 %base, i64 0)
  store i64 %seed.first, ptr %state, align 8
  %q1 = call i32 @QueryPerformanceCounter(ptr %started)
  call void @kith_run_chunk(ptr %task, ptr %frame, i64 %first, i64 %size, i64 %extra, ptr %parts, i64 0)
  %q2 = call i32 @QueryPerformanceCounter(ptr %stopped)
  %q3 = call i32 @QueryPerformanceFrequency(ptr %frequency)
  %from = load i64, ptr %started, align 8
  %to = load i64, ptr %stopped, align 8
  %per.second = load i64, ptr %frequency, align 8
  %elapsed = sub i64 %to, %from
  %expected = mul i64 %elapsed, 255
  %worthwhile = udiv i64 %per.second, 25000
  %tiny = icmp ult i64 %expected, %worthwhile
  br i1 %tiny, label %serial, label %share
share:
  %start = phi i64 [ 0, %probe ], [ 1, %measure ]
  call void @AcquireSRWLockExclusive(ptr @kith_pool_lock)
  store ptr %task, ptr @kith_job_task, align 8
  store ptr %frame, ptr @kith_job_frame, align 8
  store i64 %first, ptr @kith_job_first, align 8
  store i64 %size, ptr @kith_job_size, align 8
  store i64 %extra, ptr @kith_job_extra, align 8
  store i64 %chunks, ptr @kith_job_chunks, align 8
  store ptr %parts, ptr @kith_job_parts, align 8
  store i64 %base, ptr @kith_job_seed, align 8
  call void @kith_share_job(i64 %start, i64 %workers)
  br label %settle
serial:
  %serial.start = phi i64 [ 0, %divide ], [ 1, %measure ]
  %serial.why = phi i64 [ %why, %divide ], [ 5, %measure ]
  %warn.bit = and i64 %flags, 4
  %warns = icmp ne i64 %warn.bit, 0
  br i1 %warns, label %explain, label %loop
explain:
  call void @kith_together_note(ptr %place, i64 %serial.why)
  br label %loop
loop:
  %chunk = phi i64 [ %serial.start, %serial ], [ %serial.start, %explain ], [ %chunk.next, %work ]
  %more = icmp ult i64 %chunk, %chunks
  br i1 %more, label %work, label %settle
work:
  %seed = call i64 @kith_chunk_seed(i64 %base, i64 %chunk)
  store i64 %seed, ptr %state, align 8
  call void @kith_run_chunk(ptr %task, ptr %frame, i64 %first, i64 %size, i64 %extra, ptr %parts, i64 %chunk)
  %chunk.next = add i64 %chunk, 1
  br label %loop
settle:
  %seed.after = call i64 @kith_chunk_seed(i64 %base, i64 %chunks)
  store i64 %seed.after, ptr %state, align 8
  br label %finished
finished:
  ret ptr %parts
}
)LLVM";
}

std::string LlvmEmitter::posixWorkerRuntime() const {
    return R"LLVM(
@kith_shim_worker = internal thread_local global ptr null, align 8

declare i32 @pthread_mutex_lock(ptr)
declare i32 @pthread_mutex_unlock(ptr)
declare i32 @pthread_cond_wait(ptr, ptr)
declare i32 @pthread_cond_signal(ptr)
declare i32 @pthread_create(ptr, ptr, ptr, ptr)
declare i32 @pthread_detach(ptr)

define internal void @AcquireSRWLockExclusive(ptr %lock) {
entry:
  %ignored = call i32 @pthread_mutex_lock(ptr %lock)
  ret void
}

define internal void @ReleaseSRWLockExclusive(ptr %lock) {
entry:
  %ignored = call i32 @pthread_mutex_unlock(ptr %lock)
  ret void
}

define internal i32 @SleepConditionVariableSRW(ptr %condition, ptr %lock, i32 %milliseconds, i32 %flags) {
entry:
  %ignored = call i32 @pthread_cond_wait(ptr %condition, ptr %lock)
  ret i32 1
}

define internal void @WakeConditionVariable(ptr %condition) {
entry:
  %ignored = call i32 @pthread_cond_signal(ptr %condition)
  ret void
}

define internal i32 @TlsAlloc() {
entry:
  ret i32 0
}

define internal ptr @TlsGetValue(i32 %slot) {
entry:
  %value = load ptr, ptr @kith_shim_worker, align 8
  ret ptr %value
}

define internal i32 @TlsSetValue(i32 %slot, ptr %value) {
entry:
  store ptr %value, ptr @kith_shim_worker, align 8
  ret i32 1
}

define internal ptr @CreateThread(ptr %security, i64 %stack, ptr %start, ptr %argument, i32 %flags, ptr %id) {
entry:
  %thread = alloca ptr, align 8
  %error = call i32 @pthread_create(ptr %thread, ptr null, ptr %start, ptr %argument)
  %failed = icmp ne i32 %error, 0
  %handle = load ptr, ptr %thread, align 8
  %result = select i1 %failed, ptr null, ptr %handle
  ret ptr %result
}

define internal i32 @kith_release_thread(ptr %thread) {
entry:
  %ignored = call i32 @pthread_detach(ptr %thread)
  ret i32 1
}
)LLVM";
}
}
