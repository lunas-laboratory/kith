#pragma once

#include <cstdlib>
#include <string>

namespace kith {

inline bool portableTarget() {
#if !defined(_WIN32)
    return true;
#else
    const char* requested = std::getenv("KITH_TARGET");
    return requested != nullptr && std::string(requested) == "posix";
#endif
}

}
