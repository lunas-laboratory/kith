#include "native.hpp"
#include "native_codegen.hpp"
#include "native_elf.hpp"
#include "native_pe.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace kith::native {
namespace {
double millisecondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
}

bool buildExecutable(const std::string& irText, const std::string& runtimePath,
                     const std::string& outputPath, std::string& error, BuildTimes& times,
                     Platform platform) {
    auto start = std::chrono::steady_clock::now();
    Module module;
    if (!parseModule(irText, module, error)) return false;
    times.parse = millisecondsSince(start);
    start = std::chrono::steady_clock::now();
    CodeOutput code;
    const bool windows = platform == Platform::Windows;
    if (!generateCode(module, code, error, windows ? Target::Windows : Target::Linux)) return false;
    times.generate = millisecondsSince(start);
    start = std::chrono::steady_clock::now();
    std::ifstream runtimeFile(runtimePath, std::ios::binary);
    if (!runtimeFile) {
        error = "error: the Kith runtime was not found at " + runtimePath +
                "\n        help: run the build script (scripts/build.sh or scripts/build.ps1) to build it next to the kith "
                "program, or use --backend llvm.";
        return false;
    }
    const std::vector<std::uint8_t> runtime((std::istreambuf_iterator<char>(runtimeFile)),
                                            std::istreambuf_iterator<char>());
    std::error_code ignored;
    std::filesystem::remove(outputPath, ignored);
    if (windows ? !linkPe(module, code, runtime, outputPath, error)
                : !linkElf(module, code, runtime, outputPath, error))
        return false;
    std::filesystem::permissions(outputPath,
        std::filesystem::perms::owner_all | std::filesystem::perms::group_read |
            std::filesystem::perms::group_exec | std::filesystem::perms::others_read |
            std::filesystem::perms::others_exec,
        std::filesystem::perm_options::replace, ignored);
    times.link = millisecondsSince(start);
    return true;
}
}
