#pragma once

#include <cstdlib>
#include <string>

namespace kith {

// Kith targets the host by default. Windows uses the Win64 ABI and links
// kernel32/user32/gdi32; every other host uses the System V ABI and libc.
// KITH_TARGET=posix forces the portable runtime on a Windows build so the
// Linux code path can be generated and inspected without a Linux machine.
inline bool portableTarget() {
#if !defined(_WIN32)
    return true;
#else
    const char* requested = std::getenv("KITH_TARGET");
    return requested != nullptr && std::string(requested) == "posix";
#endif
}

} // namespace kith
