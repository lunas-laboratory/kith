#include "llvm_emitter.hpp"
#include <sstream>

namespace kith {
namespace {
struct X11Function {
    const char* name;
    const char* type;
};

const X11Function kX11Functions[] = {
    {"XOpenDisplay", "ptr (ptr)"},
    {"XDefaultScreen", "i32 (ptr)"},
    {"XRootWindow", "i64 (ptr, i32)"},
    {"XDisplayWidth", "i32 (ptr, i32)"},
    {"XDisplayHeight", "i32 (ptr, i32)"},
    {"XMatchVisualInfo", "i32 (ptr, i32, i32, i32, ptr)"},
    {"XCreateColormap", "i64 (ptr, i64, ptr, i32)"},
    {"XCreateWindow", "i64 (ptr, i64, i32, i32, i32, i32, i32, i32, i32, ptr, i64, ptr)"},
    {"XMapRaised", "i32 (ptr, i64)"},
    {"XCreateGC", "ptr (ptr, i64, i64, ptr)"},
    {"XCreateImage", "ptr (ptr, ptr, i32, i32, i32, ptr, i32, i32, i32, i32)"},
    {"XPutImage", "i32 (ptr, i64, ptr, ptr, i32, i32, i32, i32, i32, i32)"},
    {"XFlush", "i32 (ptr)"},
    {"XMoveResizeWindow", "i32 (ptr, i64, i32, i32, i32, i32)"},
    {"XQueryTree", "i32 (ptr, i64, ptr, ptr, ptr, ptr)"},
    {"XFetchName", "i32 (ptr, i64, ptr)"},
    {"XFree", "i32 (ptr)"},
    {"XGetWindowAttributes", "i32 (ptr, i64, ptr)"},
    {"XTranslateCoordinates", "i32 (ptr, i64, i64, i32, i32, ptr, ptr, ptr)"},
    {"XInternAtom", "i64 (ptr, ptr, i32)"},
    {"XGetWindowProperty", "i32 (ptr, i64, i64, i64, i64, i32, i64, ptr, ptr, ptr, ptr, ptr)"},
};

std::string byteText(const std::string& label, const std::string& text) {
    std::ostringstream out;
    out << label << " = private unnamed_addr constant [" << text.size() + 1 << " x i8] c\"";
    for (const unsigned char c : text) {
        if (c >= 32 && c < 127 && c != '"' && c != '\\') out << c;
        else {
            const char* digits = "0123456789ABCDEF";
            out << '\\' << digits[c >> 4] << digits[c & 15];
        }
    }
    out << "\\00\", align 1\n";
    return out.str();
}

std::string loader() {
    std::ostringstream out;
    out << "declare ptr @dlopen(ptr, i32)\n"
        << "declare ptr @dlsym(ptr, ptr)\n"
        << "declare ptr @strstr(ptr, ptr)\n"
        << "declare ptr @calloc(i64, i64)\n"
        << byteText("@kith_x11_library", "libX11.so.6")
        << byteText("@kith_xext_library", "libXext.so.6")
        << byteText("@kith_x11_shape_name", "XShapeCombineRectangles")
        << byteText("@kith_x11_pid_atom", "_NET_WM_PID")
        << "@kith_x11_shape = internal global ptr null, align 8\n";
    for (const auto& function : kX11Functions) {
        out << byteText(std::string("@kith_x11_name_") + function.name, function.name)
            << "@kith_x11_" << function.name << " = internal global ptr null, align 8\n";
    }
    out << "\ndefine internal i64 @kith_x11_load() {\nentry:\n"
        << "  %library = call ptr @dlopen(ptr @kith_x11_library, i32 2)\n"
        << "  %none = icmp eq ptr %library, null\n"
        << "  br i1 %none, label %fail, label %find.0\n";
    int index = 0;
    for (const auto& function : kX11Functions) {
        const std::string name = function.name;
        out << "find." << index << ":\n"
            << "  %f." << index << " = call ptr @dlsym(ptr %library, ptr @kith_x11_name_" << name << ")\n"
            << "  store ptr %f." << index << ", ptr @kith_x11_" << name << ", align 8\n"
            << "  %miss." << index << " = icmp eq ptr %f." << index << ", null\n"
            << "  br i1 %miss." << index << ", label %fail, label %find." << index + 1 << "\n";
        ++index;
    }
    out << "find." << index << ":\n"
        << "  %extension = call ptr @dlopen(ptr @kith_xext_library, i32 2)\n"
        << "  %no.extension = icmp eq ptr %extension, null\n"
        << "  br i1 %no.extension, label %ok, label %shape\n"
        << "shape:\n"
        << "  %shape.function = call ptr @dlsym(ptr %extension, ptr @kith_x11_shape_name)\n"
        << "  store ptr %shape.function, ptr @kith_x11_shape, align 8\n"
        << "  br label %ok\n"
        << "ok:\n  ret i64 1\nfail:\n  ret i64 0\n}\n";
    return out.str();
}
}

std::string LlvmEmitter::posixDrawRuntime() const {
    return loader() + R"LLVM(
@kith_x11_display = internal global ptr null, align 8
@kith_x11_window = internal global i64 0, align 8
@kith_x11_root = internal global i64 0, align 8
@kith_x11_gc = internal global ptr null, align 8
@kith_x11_image = internal global ptr null, align 8
@kith_x11_target = internal global i64 0, align 8
@kith_x11_tried = internal global i32 0, align 4
@kith_draw_raw = internal global [16 x float] zeroinitializer, align 8
)LLVM" + byteText("@kith_x11_no_library", "draw: libX11 is not installed\n") +
           byteText("@kith_x11_no_display", "draw: cannot open the X display (is DISPLAY set?)\n") +
           byteText("@kith_x11_no_visual", "draw: the X server has no transparent visual\n") + R"LLVM(
define internal i64 @kith_x11_complain(ptr %text) {
entry:
  %length = call i64 @strlen(ptr %text)
  call void @kith_err_put(ptr %text, i64 %length)
  ret i64 0
}

define internal i64 @kith_draw_ensure() {
entry:
  %ready = load i32, ptr @kith_draw_ready, align 4
  %done = icmp ne i32 %ready, 0
  br i1 %done, label %ok, label %first
first:
  %tried = load i32, ptr @kith_x11_tried, align 4
  %again = icmp ne i32 %tried, 0
  br i1 %again, label %fail, label %load
load:
  store i32 1, ptr @kith_x11_tried, align 4
  %loaded = call i64 @kith_x11_load()
  %missing = icmp eq i64 %loaded, 0
  br i1 %missing, label %no.library, label %open
no.library:
  %a = call i64 @kith_x11_complain(ptr @kith_x11_no_library)
  br label %fail
open:
  %open.fn = load ptr, ptr @kith_x11_XOpenDisplay, align 8
  %display = call ptr %open.fn(ptr null)
  %no.display = icmp eq ptr %display, null
  br i1 %no.display, label %display.fail, label %screen
display.fail:
  %b = call i64 @kith_x11_complain(ptr @kith_x11_no_display)
  br label %fail
screen:
  %screen.fn = load ptr, ptr @kith_x11_XDefaultScreen, align 8
  %number = call i32 %screen.fn(ptr %display)
  %root.fn = load ptr, ptr @kith_x11_XRootWindow, align 8
  %root = call i64 %root.fn(ptr %display, i32 %number)
  %width.fn = load ptr, ptr @kith_x11_XDisplayWidth, align 8
  %width = call i32 %width.fn(ptr %display, i32 %number)
  %height.fn = load ptr, ptr @kith_x11_XDisplayHeight, align 8
  %height = call i32 %height.fn(ptr %display, i32 %number)
  %info = alloca [64 x i8], align 8
  %match.fn = load ptr, ptr @kith_x11_XMatchVisualInfo, align 8
  %matched = call i32 %match.fn(ptr %display, i32 %number, i32 32, i32 4, ptr %info)
  %no.visual = icmp eq i32 %matched, 0
  br i1 %no.visual, label %visual.fail, label %window
visual.fail:
  %c = call i64 @kith_x11_complain(ptr @kith_x11_no_visual)
  br label %fail
window:
  %visual = load ptr, ptr %info, align 8
  %colormap.fn = load ptr, ptr @kith_x11_XCreateColormap, align 8
  %colormap = call i64 %colormap.fn(ptr %display, i64 %root, ptr %visual, i32 0)
  %attributes = alloca [112 x i8], align 8
  call void @llvm.memset.p0.i64(ptr %attributes, i8 0, i64 112, i1 false)
  %redirect = getelementptr inbounds i8, ptr %attributes, i64 88
  store i32 1, ptr %redirect, align 4
  %map.slot = getelementptr inbounds i8, ptr %attributes, i64 96
  store i64 %colormap, ptr %map.slot, align 8
  %create.fn = load ptr, ptr @kith_x11_XCreateWindow, align 8
  %overlay = call i64 %create.fn(ptr %display, i64 %root, i32 0, i32 0, i32 %width, i32 %height, i32 0, i32 32, i32 1, ptr %visual, i64 8714, ptr %attributes)
  %shape.fn = load ptr, ptr @kith_x11_shape, align 8
  %no.shape = icmp eq ptr %shape.fn, null
  br i1 %no.shape, label %show, label %pass.through
pass.through:
  call void %shape.fn(ptr %display, i64 %overlay, i32 2, i32 0, i32 0, ptr null, i32 0, i32 0, i32 0)
  br label %show
show:
  %raise.fn = load ptr, ptr @kith_x11_XMapRaised, align 8
  %raised = call i32 %raise.fn(ptr %display, i64 %overlay)
  %gc.fn = load ptr, ptr @kith_x11_XCreateGC, align 8
  %gc = call ptr %gc.fn(ptr %display, i64 %overlay, i64 0, ptr null)
  %w64 = sext i32 %width to i64
  %h64 = sext i32 %height to i64
  %pixels = mul i64 %w64, %h64
  %bits = call ptr @calloc(i64 %pixels, i64 4)
  %image.fn = load ptr, ptr @kith_x11_XCreateImage, align 8
  %image = call ptr %image.fn(ptr %display, ptr %visual, i32 32, i32 2, i32 0, ptr %bits, i32 %width, i32 %height, i32 32, i32 0)
  store ptr %display, ptr @kith_x11_display, align 8
  store i64 %overlay, ptr @kith_x11_window, align 8
  store i64 %root, ptr @kith_x11_root, align 8
  store ptr %gc, ptr @kith_x11_gc, align 8
  store ptr %image, ptr @kith_x11_image, align 8
  store ptr %bits, ptr @kith_draw_bits, align 8
  store i32 %width, ptr @kith_draw_width, align 4
  store i32 %height, ptr @kith_draw_height, align 4
  %pitch = shl i32 %width, 2
  store i32 %pitch, ptr @kith_draw_pitch, align 4
  store i32 1, ptr @kith_draw_ready, align 4
  %flush.fn = load ptr, ptr @kith_x11_XFlush, align 8
  %flushed = call i32 %flush.fn(ptr %display)
  br label %ok
ok:
  ret i64 1
fail:
  ret i64 0
}

define internal void @kith_x11_follow() {
entry:
  %target = load i64, ptr @kith_x11_target, align 8
  %display = load ptr, ptr @kith_x11_display, align 8
  %attributes = alloca [136 x i8], align 8
  %get.fn = load ptr, ptr @kith_x11_XGetWindowAttributes, align 8
  %known = call i32 %get.fn(ptr %display, i64 %target, ptr %attributes)
  %gone = icmp eq i32 %known, 0
  br i1 %gone, label %lost, label %measure
lost:
  store i64 0, ptr @kith_x11_target, align 8
  ret void
measure:
  %width.slot = getelementptr inbounds i8, ptr %attributes, i64 8
  %width = load i32, ptr %width.slot, align 4
  %height.slot = getelementptr inbounds i8, ptr %attributes, i64 12
  %height = load i32, ptr %height.slot, align 4
  %x = alloca i32, align 4
  %y = alloca i32, align 4
  %child = alloca i64, align 8
  %root = load i64, ptr @kith_x11_root, align 8
  %translate.fn = load ptr, ptr @kith_x11_XTranslateCoordinates, align 8
  %moved = call i32 %translate.fn(ptr %display, i64 %target, i64 %root, i32 0, i32 0, ptr %x, ptr %y, ptr %child)
  %old.width = load i32, ptr @kith_draw_width, align 4
  %old.height = load i32, ptr @kith_draw_height, align 4
  %same.width = icmp eq i32 %width, %old.width
  %same.height = icmp eq i32 %height, %old.height
  %same = and i1 %same.width, %same.height
  %usable.width = icmp sgt i32 %width, 0
  %usable.height = icmp sgt i32 %height, 0
  %usable = and i1 %usable.width, %usable.height
  %ugly = xor i1 %usable, true
  %keep = or i1 %same, %ugly
  br i1 %keep, label %place, label %resize
resize:
  %w64 = sext i32 %width to i64
  %h64 = sext i32 %height to i64
  %pixels = mul i64 %w64, %h64
  %bits = call ptr @calloc(i64 %pixels, i64 4)
  %old = load ptr, ptr @kith_draw_bits, align 8
  call void @free(ptr %old)
  %image = load ptr, ptr @kith_x11_image, align 8
  store i32 %width, ptr %image, align 4
  %image.height = getelementptr inbounds i8, ptr %image, i64 4
  store i32 %height, ptr %image.height, align 4
  %image.data = getelementptr inbounds i8, ptr %image, i64 16
  store ptr %bits, ptr %image.data, align 8
  %pitch = shl i32 %width, 2
  %image.pitch = getelementptr inbounds i8, ptr %image, i64 44
  store i32 %pitch, ptr %image.pitch, align 4
  store ptr %bits, ptr @kith_draw_bits, align 8
  store i32 %width, ptr @kith_draw_width, align 4
  store i32 %height, ptr @kith_draw_height, align 4
  store i32 %pitch, ptr @kith_draw_pitch, align 4
  br label %place
place:
  %left = load i32, ptr %x, align 4
  %top = load i32, ptr %y, align 4
  %now.width = load i32, ptr @kith_draw_width, align 4
  %now.height = load i32, ptr @kith_draw_height, align 4
  %overlay = load i64, ptr @kith_x11_window, align 8
  %move.fn = load ptr, ptr @kith_x11_XMoveResizeWindow, align 8
  %placed = call i32 %move.fn(ptr %display, i64 %overlay, i32 %left, i32 %top, i32 %now.width, i32 %now.height)
  ret void
}

define internal i64 @kith_draw_begin() {
entry:
  %ok = call i64 @kith_draw_ensure()
  %fail = icmp eq i64 %ok, 0
  br i1 %fail, label %out, label %follow
follow:
  %target = load i64, ptr @kith_x11_target, align 8
  %attached = icmp ne i64 %target, 0
  br i1 %attached, label %track, label %clear
track:
  call void @kith_x11_follow()
  br label %clear
clear:
  %bits = load ptr, ptr @kith_draw_bits, align 8
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  %w64 = sext i32 %w to i64
  %h64 = sext i32 %h to i64
  %pixels = mul i64 %w64, %h64
  %bytes = shl i64 %pixels, 2
  call void @llvm.memset.p0.i64(ptr %bits, i8 0, i64 %bytes, i1 false)
  ret i64 1
out:
  ret i64 0
}

define internal i64 @kith_draw_present() {
entry:
  %ready = load i32, ptr @kith_draw_ready, align 4
  %ok = icmp ne i32 %ready, 0
  br i1 %ok, label %put, label %fail
put:
  %display = load ptr, ptr @kith_x11_display, align 8
  %overlay = load i64, ptr @kith_x11_window, align 8
  %gc = load ptr, ptr @kith_x11_gc, align 8
  %image = load ptr, ptr @kith_x11_image, align 8
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  %put.fn = load ptr, ptr @kith_x11_XPutImage, align 8
  %sent = call i32 %put.fn(ptr %display, i64 %overlay, ptr %gc, ptr %image, i32 0, i32 0, i32 0, i32 0, i32 %w, i32 %h)
  %flush.fn = load ptr, ptr @kith_x11_XFlush, align 8
  %flushed = call i32 %flush.fn(ptr %display)
  ret i64 1
fail:
  ret i64 0
}
)LLVM" R"LLVM(
define internal i64 @kith_x11_owner(ptr %display, i64 %window, i64 %atom) {
entry:
  %type = alloca i64, align 8
  %format = alloca i32, align 4
  %count = alloca i64, align 8
  %after = alloca i64, align 8
  %data = alloca ptr, align 8
  store ptr null, ptr %data, align 8
  store i64 0, ptr %count, align 8
  %get.fn = load ptr, ptr @kith_x11_XGetWindowProperty, align 8
  %status = call i32 %get.fn(ptr %display, i64 %window, i64 %atom, i64 0, i64 1, i32 0, i64 6, ptr %type, ptr %format, ptr %count, ptr %after, ptr %data)
  %value.ptr = load ptr, ptr %data, align 8
  %none = icmp eq ptr %value.ptr, null
  br i1 %none, label %missing, label %read
read:
  %items = load i64, ptr %count, align 8
  %some = icmp ne i64 %items, 0
  %pid.raw = load i64, ptr %value.ptr, align 8
  %pid = select i1 %some, i64 %pid.raw, i64 0
  %free.fn = load ptr, ptr @kith_x11_XFree, align 8
  %freed = call i32 %free.fn(ptr %value.ptr)
  ret i64 %pid
missing:
  ret i64 0
}

define internal i64 @kith_x11_find(ptr %display, i64 %window, ptr %title, i64 %pid, i64 %atom) {
entry:
  %overlay = load i64, ptr @kith_x11_window, align 8
  %own = icmp eq i64 %window, %overlay
  br i1 %own, label %children, label %check
check:
  %by.title = icmp ne ptr %title, null
  br i1 %by.title, label %named, label %owned
named:
  %name = alloca ptr, align 8
  store ptr null, ptr %name, align 8
  %fetch.fn = load ptr, ptr @kith_x11_XFetchName, align 8
  %fetched = call i32 %fetch.fn(ptr %display, i64 %window, ptr %name)
  %text = load ptr, ptr %name, align 8
  %no.name = icmp eq ptr %text, null
  br i1 %no.name, label %children, label %compare
compare:
  %found.text = call ptr @strstr(ptr %text, ptr %title)
  %free.fn = load ptr, ptr @kith_x11_XFree, align 8
  %freed = call i32 %free.fn(ptr %text)
  %hit = icmp ne ptr %found.text, null
  br i1 %hit, label %match, label %children
owned:
  %owner = call i64 @kith_x11_owner(ptr %display, i64 %window, i64 %atom)
  %same = icmp eq i64 %owner, %pid
  %real = icmp ne i64 %pid, 0
  %mine = and i1 %same, %real
  br i1 %mine, label %match, label %children
match:
  ret i64 %window
children:
  %root = alloca i64, align 8
  %parent = alloca i64, align 8
  %list = alloca ptr, align 8
  %count = alloca i32, align 4
  store ptr null, ptr %list, align 8
  store i32 0, ptr %count, align 4
  %tree.fn = load ptr, ptr @kith_x11_XQueryTree, align 8
  %listed = call i32 %tree.fn(ptr %display, i64 %window, ptr %root, ptr %parent, ptr %list, ptr %count)
  %items = load ptr, ptr %list, align 8
  %total = load i32, ptr %count, align 4
  %empty = icmp eq ptr %items, null
  br i1 %empty, label %nothing, label %loop
loop:
  %i = phi i32 [ %total, %children ], [ %i.next, %next ]
  %more = icmp sgt i32 %i, 0
  br i1 %more, label %visit, label %done
visit:
  %i.next = sub i32 %i, 1
  %index = sext i32 %i.next to i64
  %slot = getelementptr inbounds i64, ptr %items, i64 %index
  %child = load i64, ptr %slot, align 8
  %found = call i64 @kith_x11_find(ptr %display, i64 %child, ptr %title, i64 %pid, i64 %atom)
  %got = icmp ne i64 %found, 0
  br i1 %got, label %release.found, label %next
next:
  br label %loop
release.found:
  %free.found = load ptr, ptr @kith_x11_XFree, align 8
  %freed.found = call i32 %free.found(ptr %items)
  ret i64 %found
done:
  %free.done = load ptr, ptr @kith_x11_XFree, align 8
  %freed.done = call i32 %free.done(ptr %items)
  ret i64 0
nothing:
  ret i64 0
}

define internal i64 @kith_x11_search(ptr %title, i64 %pid) {
entry:
  %ok = call i64 @kith_draw_ensure()
  %fail = icmp eq i64 %ok, 0
  br i1 %fail, label %none, label %search
search:
  %display = load ptr, ptr @kith_x11_display, align 8
  %root = load i64, ptr @kith_x11_root, align 8
  %atom.fn = load ptr, ptr @kith_x11_XInternAtom, align 8
  %atom = call i64 %atom.fn(ptr %display, ptr @kith_x11_pid_atom, i32 1)
  %found = call i64 @kith_x11_find(ptr %display, i64 %root, ptr %title, i64 %pid, i64 %atom)
  store i64 %found, ptr @kith_x11_target, align 8
  %hit = icmp ne i64 %found, 0
  br i1 %hit, label %follow, label %none
follow:
  call void @kith_x11_follow()
  ret i64 1
none:
  ret i64 0
}

define internal i64 @kith_draw_target(ptr %title) {
entry:
  %found = call i64 @kith_x11_search(ptr %title, i64 0)
  ret i64 %found
}

define internal i64 @kith_x11_pid(i64 %handle) {
entry:
  %low = icmp slt i64 %handle, 1
  %high = icmp sgt i64 %handle, 64
  %bad = or i1 %low, %high
  br i1 %bad, label %none, label %read
read:
  %index = sub i64 %handle, 1
  %offset = mul i64 %index, 24
  %record = getelementptr inbounds i8, ptr @kith_process_records, i64 %offset
  %pid = load i64, ptr %record, align 8
  ret i64 %pid
none:
  ret i64 0
}

define internal i64 @kith_draw_attach(i64 %handle) {
entry:
  %pid = call i64 @kith_x11_pid(i64 %handle)
  %none = icmp eq i64 %pid, 0
  br i1 %none, label %fail, label %search
search:
  %found = call i64 @kith_x11_search(ptr null, i64 %pid)
  ret i64 %found
fail:
  ret i64 0
}

define internal i64 @kith_draw_load_matrix(i64 %handle, i64 %address) {
entry:
  %pid = call i64 @kith_x11_pid(i64 %handle)
  %none = icmp eq i64 %pid, 0
  br i1 %none, label %fail, label %read
read:
  %local = alloca [2 x i64], align 8
  %remote = alloca [2 x i64], align 8
  %raw = ptrtoint ptr @kith_draw_raw to i64
  store i64 %raw, ptr %local, align 8
  %local.size = getelementptr inbounds i64, ptr %local, i64 1
  store i64 64, ptr %local.size, align 8
  store i64 %address, ptr %remote, align 8
  %remote.size = getelementptr inbounds i64, ptr %remote, i64 1
  store i64 64, ptr %remote.size, align 8
  %got = call i64 (i64, ...) @syscall(i64 310, i64 %pid, ptr %local, i64 1, ptr %remote, i64 1, i64 0)
  %whole = icmp eq i64 %got, 64
  br i1 %whole, label %widen, label %fail
widen:
  %i = phi i64 [ 0, %read ], [ %i.next, %widen ]
  %from = getelementptr inbounds float, ptr @kith_draw_raw, i64 %i
  %single = load float, ptr %from, align 4
  %double = fpext float %single to double
  %to = getelementptr inbounds double, ptr @kith_draw_matrix, i64 %i
  store double %double, ptr %to, align 8
  %i.next = add i64 %i, 1
  %more = icmp ult i64 %i.next, 16
  br i1 %more, label %widen, label %done
done:
  ret i64 1
fail:
  ret i64 0
}
)LLVM";
}

std::string LlvmEmitter::windowsDrawRuntime() const {
    const std::string window = R"LLVM(
define internal i64 @kith_draw_wndproc(ptr %hwnd, i32 %msg, i64 %wp, i64 %lp) {
entry:
  %r = call i64 @DefWindowProcA(ptr %hwnd, i32 %msg, i64 %wp, i64 %lp)
  ret i64 %r
}

define internal i64 @kith_draw_ensure() {
entry:
  %ready = load i32, ptr @kith_draw_ready, align 4
  %ok = icmp ne i32 %ready, 0
  br i1 %ok, label %done, label %init
init:
  %w0 = call i32 @GetSystemMetrics(i32 0)
  %w_ok = icmp sgt i32 %w0, 0
  %w = select i1 %w_ok, i32 %w0, i32 800
  %h0 = call i32 @GetSystemMetrics(i32 1)
  %h_ok = icmp sgt i32 %h0, 0
  %h = select i1 %h_ok, i32 %h0, i32 600
  store i32 %w, ptr @kith_draw_width, align 4
  store i32 %h, ptr @kith_draw_height, align 4
  %pitch = shl i32 %w, 2
  store i32 %pitch, ptr @kith_draw_pitch, align 4
  store i32 80, ptr @kith_draw_wndclass, align 4
  store i32 3, ptr getelementptr inbounds ([80 x i8], ptr @kith_draw_wndclass, i64 0, i64 4), align 4
  store ptr @kith_draw_wndproc, ptr getelementptr inbounds ([80 x i8], ptr @kith_draw_wndclass, i64 0, i64 8), align 8
  %inst = call ptr @GetModuleHandleA(ptr null)
  store ptr %inst, ptr getelementptr inbounds ([80 x i8], ptr @kith_draw_wndclass, i64 0, i64 24), align 8
  store ptr @kith_draw_class_name, ptr getelementptr inbounds ([80 x i8], ptr @kith_draw_wndclass, i64 0, i64 64), align 8
  %atom = call i16 @RegisterClassExA(ptr @kith_draw_wndclass)
  %atom_ok = icmp ne i16 %atom, 0
  br i1 %atom_ok, label %create, label %class_check
class_check:
  %cls_err = call i32 @GetLastError()
  %reuse = icmp eq i32 %cls_err, 1410
  br i1 %reuse, label %create, label %fail
create:
  %hwnd = call ptr @CreateWindowExA(i32 524424, ptr @kith_draw_class_name, ptr @kith_draw_class_name, i32 -2147483648, i32 0, i32 0, i32 %w, i32 %h, ptr null, ptr null, ptr %inst, ptr null)
  %missing = icmp eq ptr %hwnd, null
  br i1 %missing, label %fail, label %window
window:
  store ptr %hwnd, ptr @kith_draw_hwnd, align 8
  %shown = call i32 @ShowWindow(ptr %hwnd, i32 5)
  %hdc = call ptr @GetDC(ptr null)
  %nohdc = icmp eq ptr %hdc, null
  br i1 %nohdc, label %fail, label %dc
dc:
  store ptr %hdc, ptr @kith_draw_hdc_screen, align 8
  %mem = call ptr @CreateCompatibleDC(ptr %hdc)
  %nomem = icmp eq ptr %mem, null
  br i1 %nomem, label %fail, label %bmi
bmi:
  store ptr %mem, ptr @kith_draw_hdc_mem, align 8
  store i32 40, ptr @kith_draw_bmi, align 4
  store i32 %w, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 4), align 4
  %negh = sub i32 0, %h
  store i32 %negh, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 8), align 4
  store i16 1, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 12), align 2
  store i16 32, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 14), align 2
  store i32 0, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 16), align 4
  %bmp = call ptr @CreateDIBSection(ptr %mem, ptr @kith_draw_bmi, i32 0, ptr @kith_draw_bits, ptr null, i32 0)
  %nobmp = icmp eq ptr %bmp, null
  br i1 %nobmp, label %fail, label %ready.set
ready.set:
  store ptr %bmp, ptr @kith_draw_hbmp, align 8
  %bits = load ptr, ptr @kith_draw_bits, align 8
  %nobits = icmp eq ptr %bits, null
  br i1 %nobits, label %fail, label %select
select:
  %sel = call ptr @SelectObject(ptr %mem, ptr %bmp)
  store i32 1, ptr @kith_draw_ready, align 4
  br label %done
fail:
  ret i64 0
done:
  ret i64 1
}


define internal i64 @kith_draw_begin() {
entry:
  %ok = call i64 @kith_draw_ensure()
  %fail = icmp eq i64 %ok, 0
  br i1 %fail, label %out.fail, label %follow
follow:
  %synced = call i64 @kith_draw_sync()
  %lost = icmp eq i64 %synced, 0
  br i1 %lost, label %out.fail, label %clear
clear:
  %bits = load ptr, ptr @kith_draw_bits, align 8
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  %count32 = mul i32 %w, %h
  %count = zext i32 %count32 to i64
  br label %loop
loop:
  %i = phi i64 [ 0, %clear ], [ %next, %store ]
  %more = icmp ult i64 %i, %count
  br i1 %more, label %store, label %pump
store:
  %ptr = getelementptr inbounds i32, ptr %bits, i64 %i
  store i32 0, ptr %ptr, align 4
  %next = add i64 %i, 1
  br label %loop
pump:
  %has = call i32 @PeekMessageA(ptr @kith_draw_msg, ptr null, i32 0, i32 0, i32 1)
  %any = icmp ne i32 %has, 0
  br i1 %any, label %dispatch, label %out.ok
dispatch:
  %t = call i32 @TranslateMessage(ptr @kith_draw_msg)
  %d = call i64 @DispatchMessageA(ptr @kith_draw_msg)
  br label %pump
out.ok:
  ret i64 1
out.fail:
  ret i64 0
}

define internal i64 @kith_draw_present() {
entry:
  %ready = load i32, ptr @kith_draw_ready, align 4
  %ok = icmp ne i32 %ready, 0
  br i1 %ok, label %blit, label %fail
blit:
  %origin.x = load i32, ptr @kith_draw_origin_x, align 4
  %origin.y = load i32, ptr @kith_draw_origin_y, align 4
  store i32 %origin.x, ptr @kith_draw_ppt, align 4
  store i32 %origin.y, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_ppt, i64 0, i64 4), align 4
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  store i32 %w, ptr @kith_draw_size, align 4
  store i32 %h, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_size, i64 0, i64 4), align 4
  store i8 0, ptr @kith_draw_blend, align 1
  store i8 0, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_blend, i64 0, i64 1), align 1
  store i8 -1, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_blend, i64 0, i64 2), align 1
  store i8 1, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_blend, i64 0, i64 3), align 1
  %hwnd = load ptr, ptr @kith_draw_hwnd, align 8
  %hdc = load ptr, ptr @kith_draw_hdc_screen, align 8
  %mem = load ptr, ptr @kith_draw_hdc_mem, align 8
  %r = call i32 @UpdateLayeredWindow(ptr %hwnd, ptr %hdc, ptr null, ptr @kith_draw_size, ptr %mem, ptr @kith_draw_ppt, i32 0, ptr @kith_draw_blend, i32 2)
  ret i64 1
fail:
  ret i64 0
}


define internal i64 @kith_draw_target(ptr %title) {
entry:
  %window = call ptr @FindWindowA(ptr null, ptr %title)
  %none = icmp eq ptr %window, null
  br i1 %none, label %fail, label %found
found:
  store ptr %window, ptr @kith_draw_host, align 8
  ret i64 1
fail:
  ret i64 0
}

define internal i64 @kith_draw_reset() {
entry:
  %w = load i32, ptr @kith_draw_width, align 4
  %h = load i32, ptr @kith_draw_height, align 4
  %pitch = shl i32 %w, 2
  store i32 %pitch, ptr @kith_draw_pitch, align 4
  store i32 %w, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 4), align 4
  %negh = sub i32 0, %h
  store i32 %negh, ptr getelementptr inbounds ([40 x i8], ptr @kith_draw_bmi, i64 0, i64 8), align 4
  %mem = load ptr, ptr @kith_draw_hdc_mem, align 8
  %bmp = call ptr @CreateDIBSection(ptr %mem, ptr @kith_draw_bmi, i32 0, ptr @kith_draw_bits, ptr null, i32 0)
  %nobmp = icmp eq ptr %bmp, null
  br i1 %nobmp, label %fail, label %swap
swap:
  %selected = call ptr @SelectObject(ptr %mem, ptr %bmp)
  %old = load ptr, ptr @kith_draw_hbmp, align 8
  %deleted = call i32 @DeleteObject(ptr %old)
  store ptr %bmp, ptr @kith_draw_hbmp, align 8
  ret i64 1
fail:
  ret i64 0
}

define internal i64 @kith_draw_sync() {
entry:
  %host = load ptr, ptr @kith_draw_host, align 8
  %none = icmp eq ptr %host, null
  br i1 %none, label %ok, label %check
check:
  %alive = call i32 @IsWindow(ptr %host)
  %gone = icmp eq i32 %alive, 0
  br i1 %gone, label %lost, label %measure
lost:
  store ptr null, ptr @kith_draw_host, align 8
  ret i64 1
measure:
  %got = call i32 @GetClientRect(ptr %host, ptr @kith_draw_rect)
  %left = load i32, ptr @kith_draw_rect, align 4
  %top = load i32, ptr getelementptr inbounds ([16 x i8], ptr @kith_draw_rect, i64 0, i64 4), align 4
  %right = load i32, ptr getelementptr inbounds ([16 x i8], ptr @kith_draw_rect, i64 0, i64 8), align 4
  %bottom = load i32, ptr getelementptr inbounds ([16 x i8], ptr @kith_draw_rect, i64 0, i64 12), align 4
  %w = sub i32 %right, %left
  %h = sub i32 %bottom, %top
  %wide = icmp sgt i32 %w, 0
  %tall = icmp sgt i32 %h, 0
  %usable = and i1 %wide, %tall
  br i1 %usable, label %place, label %ok
place:
  store i32 0, ptr @kith_draw_ppt, align 4
  store i32 0, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_ppt, i64 0, i64 4), align 4
  %moved = call i32 @ClientToScreen(ptr %host, ptr @kith_draw_ppt)
  %x = load i32, ptr @kith_draw_ppt, align 4
  %y = load i32, ptr getelementptr inbounds ([8 x i8], ptr @kith_draw_ppt, i64 0, i64 4), align 4
  store i32 %x, ptr @kith_draw_origin_x, align 4
  store i32 %y, ptr @kith_draw_origin_y, align 4
  %hwnd = load ptr, ptr @kith_draw_hwnd, align 8
  %topmost = inttoptr i64 -1 to ptr
  %positioned = call i32 @SetWindowPos(ptr %hwnd, ptr %topmost, i32 %x, i32 %y, i32 %w, i32 %h, i32 80)
  %old.w = load i32, ptr @kith_draw_width, align 4
  %old.h = load i32, ptr @kith_draw_height, align 4
  %same.w = icmp eq i32 %w, %old.w
  %same.h = icmp eq i32 %h, %old.h
  %same = and i1 %same.w, %same.h
  br i1 %same, label %ok, label %resize
resize:
  store i32 %w, ptr @kith_draw_width, align 4
  store i32 %h, ptr @kith_draw_height, align 4
  %reset = call i64 @kith_draw_reset()
  ret i64 %reset
ok:
  ret i64 1
}
)LLVM";
    if (!processModuleActive_) return window + R"LLVM(
define internal i64 @kith_draw_attach(i64 %handle) {
entry:
  ret i64 0
}

define internal i64 @kith_draw_load_matrix(i64 %handle, i64 %address) {
entry:
  ret i64 0
}
)LLVM";
    return window + R"LLVM(
define internal i64 @kith_draw_attach(i64 %handle) {
entry:
  %owner.slot = alloca i32, align 4
  %process = call ptr @kith_process_handle(i64 %handle)
  %no.process = icmp eq ptr %process, null
  br i1 %no.process, label %fail, label %pid
pid:
  %id = call i32 @GetProcessId(ptr %process)
  %no.id = icmp eq i32 %id, 0
  br i1 %no.id, label %fail, label %scan
scan:
  %previous = phi ptr [ null, %pid ], [ %window, %next ]
  %window = call ptr @FindWindowExA(ptr null, ptr %previous, ptr null, ptr null)
  %end = icmp eq ptr %window, null
  br i1 %end, label %fail, label %visible
visible:
  %shown = call i32 @IsWindowVisible(ptr %window)
  %hidden = icmp eq i32 %shown, 0
  br i1 %hidden, label %next, label %owner
owner:
  store i32 0, ptr %owner.slot, align 4
  %thread = call i32 @GetWindowThreadProcessId(ptr %window, ptr %owner.slot)
  %owner.id = load i32, ptr %owner.slot, align 4
  %mine = icmp eq i32 %owner.id, %id
  br i1 %mine, label %found, label %next
next:
  br label %scan
found:
  store ptr %window, ptr @kith_draw_host, align 8
  ret i64 1
fail:
  ret i64 0
}

define internal i64 @kith_draw_load_matrix(i64 %handle, i64 %address) {
entry:
  %process = call ptr @kith_process_handle(i64 %handle)
  %no.process = icmp eq ptr %process, null
  br i1 %no.process, label %fail, label %read
read:
  %from = inttoptr i64 %address to ptr
  %ok = call i32 @ReadProcessMemory(ptr %process, ptr %from, ptr @kith_draw_raw, i64 64, ptr null)
  %failed = icmp eq i32 %ok, 0
  br i1 %failed, label %fail, label %widen
widen:
  %i = phi i64 [ 0, %read ], [ %i.next, %widen ]
  %single.slot = getelementptr inbounds float, ptr @kith_draw_raw, i64 %i
  %single = load float, ptr %single.slot, align 4
  %double = fpext float %single to double
  %to = getelementptr inbounds double, ptr @kith_draw_matrix, i64 %i
  store double %double, ptr %to, align 8
  %i.next = add i64 %i, 1
  %more = icmp ult i64 %i.next, 16
  br i1 %more, label %widen, label %done
done:
  ret i64 1
fail:
  ret i64 0
}
)LLVM";
}
}
