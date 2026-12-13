#include "core/diagnostic.hpp"
#include "frontend/loader.hpp"
#include "frontend/parser.hpp"
#include "semantic/analyzer.hpp"
#include "semantic/attempt.hpp"
#include "semantic/constants.hpp"
#include "semantic/free.hpp"
#include "semantic/library.hpp"
#include "semantic/linux_memory.hpp"
#include "semantic/maps.hpp"
#include "semantic/release.hpp"
#include "semantic/together.hpp"
#include "optimizer/optimizer.hpp"
#include "backend/masm_emitter.hpp"
#include "backend/llvm_emitter.hpp"
#include "backend/native.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(_WIN32)
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static int spawnProcess(const fs::path& executable, const std::vector<std::string>& arguments) {
#if defined(_WIN32)
    std::vector<std::string> storage;
    storage.reserve(arguments.size() + 1);
    const auto quoteArgument = [](const std::string& value) {
        std::string quoted = "\"";
        for (const char character : value) {
            if (character == '"') quoted += '\\';
            quoted += character;
        }
        quoted += '"';
        return quoted;
    };
    storage.push_back(quoteArgument(executable.string()));
    for (const auto& argument : arguments) storage.push_back(quoteArgument(argument));
    std::vector<const char*> nativeArguments;
    nativeArguments.reserve(storage.size() + 1);
    for (const auto& argument : storage) nativeArguments.push_back(argument.c_str());
    nativeArguments.push_back(nullptr);
    return static_cast<int>(_spawnv(_P_WAIT, executable.string().c_str(), nativeArguments.data()));
#else
    std::vector<std::string> storage;
    storage.push_back(executable.string());
    for (const auto& argument : arguments) storage.push_back(argument);
    std::vector<char*> nativeArguments;
    nativeArguments.reserve(storage.size() + 1);
    for (auto& argument : storage) nativeArguments.push_back(argument.data());
    nativeArguments.push_back(nullptr);
    const pid_t child = fork();
    if (child < 0) return -1;
    if (child == 0) {
        execvp(nativeArguments[0], nativeArguments.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(child, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
#endif
}

static bool spawnTool(const fs::path& executable, const std::vector<std::string>& arguments) {
    return spawnProcess(executable, arguments) == 0;
}

static fs::path compilerExecutable(const char* argv0) {
#if defined(_WIN32)
    char* path = nullptr;
    if (_get_pgmptr(&path) == 0 && path != nullptr && *path != '\0') return fs::u8path(path);
#else
    std::error_code error;
    const fs::path self = fs::read_symlink("/proc/self/exe", error);
    if (!error) return self;
#endif
    return fs::absolute(fs::u8path(argv0));
}

static std::string runtimeObjectTicks(const char* argv0) {
#if defined(_WIN32)
    const char* name = "kith-runtime-windows.obj";
#else
    const char* name = "kith-runtime-linux.o";
#endif
    std::error_code error;
    const auto time = fs::last_write_time(compilerExecutable(argv0).parent_path() / name, error);
    return error ? std::string("0") : std::to_string(time.time_since_epoch().count());
}

static void writeBuildMetadata(const char* argv0, const fs::path& outputPath,
                               const std::string& backend, const std::string& optimizationLevel,
                               const std::vector<std::string>& loadedFiles) {
    const fs::path compilerPath = compilerExecutable(argv0);
    std::error_code compilerCacheError;
    const auto compilerTime = fs::last_write_time(compilerPath, compilerCacheError);
    if (compilerCacheError) return;
    fs::path metadataPath = outputPath;
    metadataPath += ".kithmeta";
    std::ofstream metadataFile(metadataPath, std::ios::binary | std::ios::trunc);
    metadataFile << backend << '\n' << optimizationLevel << '\n'
                 << compilerTime.time_since_epoch().count() << '\n'
                 << runtimeObjectTicks(argv0) << '\n'
                 << loadedFiles.size() << '\n';
    for (const auto& loaded : loadedFiles) {
        std::error_code sourceCacheError;
        const auto sourceTime = fs::last_write_time(loaded, sourceCacheError);
        metadataFile << loaded << '\n'
                     << (sourceCacheError ? 0 : sourceTime.time_since_epoch().count()) << '\n';
    }
}

static std::string quoteArgument(const std::string& value) {
    std::string quoted = "\"";
    for (const char character : value) {
        if (character == '"') quoted += '\\';
        quoted += character;
    }
    quoted += '"';
    return quoted;
}

static std::vector<std::string> splitLines(const std::string& source) {
    std::vector<std::string> lines;
    std::istringstream input(source);
    std::string line;
    while (std::getline(input, line)) lines.push_back(line);
    return lines;
}

static void printDiagnostics(
    const kith::Diagnostics& diagnostics,
    const std::unordered_map<std::string, std::string>& sources,
    const std::string& fallbackFile) {
    std::unordered_map<std::string, std::vector<std::string>> lineCache;
    for (const auto& item : diagnostics.all()) {
        const auto& pos = item.pos;
        const std::string& file = pos.file.empty() ? fallbackFile : pos.file;
        std::cerr << file << "(" << pos.line << "," << pos.column << "): error "
                  << item.code << ": " << item.message << "\n";
        auto sourceIt = sources.find(file);
        if (sourceIt == sources.end() && !fallbackFile.empty())
            sourceIt = sources.find(fallbackFile);
        if (sourceIt != sources.end()) {
            auto cacheIt = lineCache.find(sourceIt->first);
            if (cacheIt == lineCache.end())
                cacheIt = lineCache.emplace(sourceIt->first, splitLines(sourceIt->second)).first;
            const auto& lines = cacheIt->second;
            if (pos.line > 0 && static_cast<std::size_t>(pos.line) <= lines.size()) {
                const std::string& sourceLine = lines[static_cast<std::size_t>(pos.line - 1)];
                std::cerr << "  " << pos.line << " | " << sourceLine << "\n"
                          << "    | " << std::string(static_cast<std::size_t>(
                              std::max(0, pos.column - 1)), ' ') << "^\n";
            }
        }
        if (!item.hint.empty()) std::cerr << "  help: " << item.hint << "\n";
        std::cerr << "\n";
    }
}

static fs::path findVcvars64() {
#if !defined(_WIN32)
    return {};
#else
    if (const char* custom = std::getenv("KITH_VCVARS64")) {
        if (fs::exists(custom)) return fs::path(custom);
    }
    const fs::path vswhere =
        R"(C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe)";
    if (fs::exists(vswhere)) {
        const std::string query = "\"" + vswhere.string() +
            "\" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath";
        FILE* pipe = _popen(query.c_str(), "r");
        if (pipe) {
            char buffer[512]{};
            std::string path;
            while (std::fgets(buffer, sizeof(buffer), pipe)) path += buffer;
            _pclose(pipe);
            while (!path.empty() && (path.back() == '\r' || path.back() == '\n'))
                path.pop_back();
            if (!path.empty()) {
                fs::path candidate = fs::path(path) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat";
                if (fs::exists(candidate)) return candidate;
            }
        }
    }
    const std::vector<fs::path> fallbacks = {
        R"(C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat)",
        R"(C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat)",
        R"(C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat)",
        R"(C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat)"
    };
    for (const auto& candidate : fallbacks)
        if (fs::exists(candidate)) return candidate;
    return {};
#endif
}

static bool runNativeToolchain(const fs::path& assembly, const fs::path& output,
                               const fs::path& tempDirectory, const fs::path& vcvars) {
#if !defined(_WIN32)
    (void)assembly; (void)output; (void)tempDirectory; (void)vcvars;
    std::cerr << "[KITH] error: the MASM backend requires Windows.\n";
    return false;
#else
    const fs::path object = tempDirectory / "program.obj";
    const fs::path vsRoot = vcvars.parent_path().parent_path()
        .parent_path().parent_path();
    const fs::path msvcRoot = vsRoot / "VC" / "Tools" / "MSVC";

    fs::path assembler;
    fs::path linker;
    std::string bestVer;
    std::error_code fsErr;
    for (const auto& entry : fs::directory_iterator(msvcRoot, fsErr)) {
        if (fsErr || !entry.is_directory()) continue;
        const std::string version = entry.path().filename().string();
        const fs::path bin = entry.path() / "bin" / "HostX64" / "x64";
        const fs::path asmTry = bin / "ml64.exe";
        const fs::path linkTry = bin / "link.exe";
        if (fs::exists(asmTry) && fs::exists(linkTry) && version > bestVer) {
            bestVer = version;
            assembler = asmTry;
            linker = linkTry;
        }
    }
    if (assembler.empty() || linker.empty()) {
        std::cerr << "[KITH] error: could not locate the native x64 assembler and linker.\n"
                  << "        Expected ml64.exe and link.exe below " << msvcRoot.string() << "\n";
        return false;
    }

    fs::path sdkLib;
    if (const char* sdkDir = std::getenv("WindowsSdkDir")) {
        const fs::path candidate = fs::path(sdkDir) / "Lib";
        if (fs::exists(candidate)) sdkLib = candidate;
    }
    if (sdkLib.empty()) {
        if (const char* prog86 = std::getenv("ProgramFiles(x86)"))
            sdkLib = fs::path(prog86) / "Windows Kits" / "10" / "Lib";
        else
            sdkLib = R"(C:\Program Files (x86)\Windows Kits\10\Lib)";
    }

    fs::path kernLib;
    std::string bestSdk;
    fsErr.clear();
    for (const auto& entry : fs::directory_iterator(sdkLib, fsErr)) {
        if (fsErr || !entry.is_directory()) continue;
        const std::string version = entry.path().filename().string();
        const fs::path candidate = entry.path() / "um" / "x64" / "kernel32.lib";
        if (fs::exists(candidate) && version > bestSdk) {
            bestSdk = version;
            kernLib = candidate;
        }
    }
    if (kernLib.empty()) {
        std::cerr << "[KITH] error: Windows SDK kernel32.lib was not found.\n"
                  << "        Search location: " << sdkLib.string() << "\n"
                  << "        help: install the Windows 10/11 SDK with Visual Studio.\n";
        return false;
    }

    const auto runTool = [&assembly](const fs::path& executable,
                            const std::vector<std::string>& arguments,
                            const char* label) -> bool {
        std::vector<std::string> storage;
        storage.reserve(arguments.size() + 1);
        const auto quoteArgument = [](const std::string& value) {
            std::string quoted = "\"";
            for (const char character : value) {
                if (character == '"') quoted += '\\';
                quoted += character;
            }
            quoted += '"';
            return quoted;
        };
        storage.push_back(quoteArgument(executable.string()));
        for (const auto& argument : arguments)
            storage.push_back(quoteArgument(argument));

        std::vector<const char*> nativeArguments;
        nativeArguments.reserve(storage.size() + 1);
        for (const auto& argument : storage) nativeArguments.push_back(argument.c_str());
        nativeArguments.push_back(nullptr);

        const int exitCode = static_cast<int>(
            _spawnv(_P_WAIT, executable.string().c_str(), nativeArguments.data()));
        if (exitCode == -1) {
            std::cerr << "[KITH] error: could not start " << label << ": "
                      << executable.string() << "\n";
            return false;
        }
        if (exitCode != 0) {
            std::cerr << "[KITH] error: " << label << " failed with exit code "
                      << exitCode << ".\n"
                      << "        Source: " << assembly.string() << "\n";
            return false;
        }
        return true;
    };

    if (!runTool(assembler,
                 {"/nologo", "/c", "/Fo" + object.string(), assembly.string()},
                 "ml64.exe"))
        return false;

    const fs::path userLib = kernLib.parent_path() / "user32.lib";
    const fs::path gdiLib = kernLib.parent_path() / "gdi32.lib";
    const fs::path netLib = kernLib.parent_path() / "ws2_32.lib";
    const fs::path shellLib = kernLib.parent_path() / "shell32.lib";
    if (!runTool(linker,
                 {"/nologo", "/SUBSYSTEM:CONSOLE", "/ENTRY:kith_start", "/NODEFAULTLIB",
                  "/MACHINE:X64", "/OPT:REF", "/OPT:ICF", "/INCREMENTAL:NO",
                  "/STACK:8388608",
                  "/OUT:" + output.string(), object.string(), kernLib.string(),
                  userLib.string(), gdiLib.string(), netLib.string(), shellLib.string()},
                 "link.exe"))
        return false;

    return fs::exists(output);
#endif
}

#if !defined(_WIN32)
static bool existsOnPath(const std::string& name) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    const std::string search = path;
    std::size_t start = 0;
    while (start <= search.size()) {
        std::size_t end = search.find(':', start);
        if (end == std::string::npos) end = search.size();
        const fs::path candidate = fs::path(search.substr(start, end - start)) / name;
        std::error_code error;
        if (fs::is_regular_file(candidate, error) && access(candidate.c_str(), X_OK) == 0)
            return true;
        start = end + 1;
    }
    return false;
}
#endif

static bool runLlvmToolchain(const fs::path& irInput, const fs::path& output,
                             const fs::path& tempDirectory, const fs::path& vcvars,
                             const std::string& optimizationLevel,
                             const fs::path& retainedOptimizedIr) {
#if !defined(_WIN32)
    (void)vcvars;
    if (!existsOnPath("clang")) {
        std::cerr << "[KITH] error: clang is required for the LLVM backend but was not found.\n"
                  << "        help: install clang, or run ./scripts/build.sh with clang installed "
                     "so that Kith can use its own code generator (kith-runtime-linux.o next to "
                     "the kith program).\n";
        return false;
    }
    const std::string optimizationFlag = "-" + optimizationLevel;
    fs::path compileIr = irInput;
    if (!retainedOptimizedIr.empty()) {
        if (!spawnTool("clang", {"-Wno-override-module", "-x", "ir", optimizationFlag, "-S",
                                 "-emit-llvm", irInput.string(), "-o",
                                 retainedOptimizedIr.string()}))
            return false;
        compileIr = retainedOptimizedIr;
    }
    const fs::path object = tempDirectory / "program-llvm.o";
    if (!spawnTool("clang", {"-Wno-override-module", "-x", "ir", optimizationFlag, "-c",
                             compileIr.string(), "-o", object.string()}))
        return false;
    if (!spawnTool("clang", {"-o", output.string(), object.string(), "-lm", "-pthread"})) return false;
    if (!fs::exists(output)) {
        std::cerr << "[KITH] error: clang did not produce " << output.string() << ".\n";
        return false;
    }
    return true;
#else
    const fs::path vsRoot = vcvars.parent_path().parent_path()
        .parent_path().parent_path();
    fs::path clang = vsRoot / "VC" / "Tools" / "Llvm" / "bin" / "clang.exe";
    if (!fs::exists(clang)) {
        const char* pathVariable = std::getenv("PATH");
        std::string search = pathVariable ? pathVariable : "";
        std::size_t start = 0;
        while (start <= search.size() && clang.empty()) {
            const std::size_t end = search.find(';', start);
            const std::string entry = search.substr(start,
                end == std::string::npos ? std::string::npos : end - start);
            if (!entry.empty()) {
                const fs::path candidate = fs::path(entry) / "clang.exe";
                if (fs::exists(candidate)) clang = candidate;
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    if (!fs::exists(clang)) {
        const std::vector<fs::path> known = {
            R"(C:\Program Files\LLVM\bin\clang.exe)",
            R"(C:\Program Files (x86)\LLVM\bin\clang.exe)",
        };
        for (const auto& candidate : known)
            if (fs::exists(candidate)) clang = candidate;
    }
    const fs::path msvcRoot = vsRoot / "VC" / "Tools" / "MSVC";
    if (!fs::exists(clang)) {
        std::cerr << "[KITH] LLVM backend requires clang.exe. Install LLVM "
                  << "(https://releases.llvm.org) or put clang on PATH.\n";
        return false;
    }

    fs::path linker;
    std::string bestVer;
    std::error_code fsErr;
    for (const auto& entry : fs::directory_iterator(msvcRoot, fsErr)) {
        if (fsErr || !entry.is_directory()) continue;
        const std::string version = entry.path().filename().string();
        const fs::path candidate = entry.path() / "bin" / "HostX64" / "x64" / "link.exe";
        if (fs::exists(candidate) && version > bestVer) {
            bestVer = version;
            linker = candidate;
        }
    }
    if (linker.empty()) {
        std::cerr << "[KITH] LLVM backend could not locate the MSVC x64 linker.\\n";
        return false;
    }
    const fs::path msvcRuntime = msvcRoot / bestVer / "lib" / "x64" /
        "libvcruntime.lib";
    if (!fs::exists(msvcRuntime)) {
        std::cerr << "[KITH] LLVM backend could not locate libvcruntime.lib: "
                  << msvcRuntime.string() << "\\n";
        return false;
    }

    fs::path sdkLib;
    if (const char* sdkDir = std::getenv("WindowsSdkDir")) {
        const fs::path candidate = fs::path(sdkDir) / "Lib";
        if (fs::exists(candidate)) sdkLib = candidate;
    }
    if (sdkLib.empty()) {
        if (const char* prog86 = std::getenv("ProgramFiles(x86)"))
            sdkLib = fs::path(prog86) / "Windows Kits" / "10" / "Lib";
        else
            sdkLib = R"(C:\Program Files (x86)\Windows Kits\10\Lib)";
    }

    fs::path kernLib;
    std::string bestSdk;
    fsErr.clear();
    for (const auto& entry : fs::directory_iterator(sdkLib, fsErr)) {
        if (fsErr || !entry.is_directory()) continue;
        const std::string version = entry.path().filename().string();
        const fs::path candidate = entry.path() / "um" / "x64" / "kernel32.lib";
        if (fs::exists(candidate) && version > bestSdk) {
            bestSdk = version;
            kernLib = candidate;
        }
    }
    if (kernLib.empty()) {
        std::cerr << "[KITH] LLVM backend could not locate Windows SDK kernel32.lib under "
                  << sdkLib.string() << "\\n";
        return false;
    }

    const auto runTool = [](const fs::path& executable,
                            const std::vector<std::string>& arguments,
                            const char* label) -> bool {
        std::vector<std::string> storage;
        storage.reserve(arguments.size() + 1);
        const auto quoteArgument = [](const std::string& value) {
            std::string quoted = "\"";
            for (const char character : value) {
                if (character == '"') quoted += '\\';
                quoted += character;
            }
            quoted += '"';
            return quoted;
        };
        storage.push_back(quoteArgument(executable.string()));
        for (const auto& argument : arguments) storage.push_back(quoteArgument(argument));
        std::vector<const char*> nativeArguments;
        nativeArguments.reserve(storage.size() + 1);
        for (const auto& argument : storage) nativeArguments.push_back(argument.c_str());
        nativeArguments.push_back(nullptr);

        const intptr_t exitCode = _spawnv(_P_WAIT, executable.string().c_str(),
                                          nativeArguments.data());
        if (exitCode == -1) {
            std::cerr << "[KITH] error: could not start " << label << ": "
                      << executable.string() << "\\n";
            return false;
        }
        if (exitCode != 0) {
            std::cerr << "[KITH] error: " << label << " failed with exit code "
                      << exitCode << ".\\n";
            return false;
        }
        return true;
    };

    const std::string optimizationFlag = "-" + optimizationLevel;
    fs::path compileIr = irInput;
    if (!retainedOptimizedIr.empty()) {
        if (!runTool(clang,
                     {"-target", "x86_64-pc-windows-msvc", "-Wno-override-module",
                      "-mno-stack-arg-probe", "-msse4.1", "-x", "ir", optimizationFlag, "-S", "-emit-llvm",
                      irInput.string(), "-o", retainedOptimizedIr.string()},
                     "Clang LLVM optimization pipeline"))
            return false;
        compileIr = retainedOptimizedIr;
    }

    const fs::path object = tempDirectory / "program-llvm.obj";
    if (!runTool(clang,
                 {"-target", "x86_64-pc-windows-msvc", "-Wno-override-module",
                  "-mno-stack-arg-probe", "-msse4.1", "-x", "ir", optimizationFlag, "-c", compileIr.string(),
                  "-o", object.string()},
                 "Clang LLVM IR backend"))
        return false;

    const fs::path userLib = kernLib.parent_path() / "user32.lib";
    const fs::path gdiLib = kernLib.parent_path() / "gdi32.lib";
    const fs::path netLib = kernLib.parent_path() / "ws2_32.lib";
    const fs::path shellLib = kernLib.parent_path() / "shell32.lib";
    if (!runTool(linker,
                 {"/nologo", "/SUBSYSTEM:CONSOLE", "/ENTRY:kith_start", "/NODEFAULTLIB",
                  "/MACHINE:X64", "/OPT:REF", "/OPT:ICF", "/INCREMENTAL:NO",
                  "/STACK:8388608",
                  "/OUT:" + output.string(), object.string(), kernLib.string(),
                  userLib.string(), gdiLib.string(), netLib.string(), shellLib.string(),
                  msvcRuntime.string()},
                 "MSVC linker"))
        return false;
    return fs::exists(output);
#endif
}

static int runSource(int argc, char** argv) {
    const fs::path source = fs::u8path(argv[2]);
    if (!fs::exists(source) || !fs::is_regular_file(source)) {
        std::cerr << "[KITH] error: source file not found: " << fs::absolute(source).string()
                  << "\n        help: check the path and make sure the file exists.\n";
        return 2;
    }
    std::error_code error;
    const fs::path directory = fs::temp_directory_path() / ("kith_run_" + std::to_string(
#if defined(_WIN32)
        ::_getpid()
#else
        ::getpid()
#endif
        ));
    fs::create_directories(directory, error);
#if defined(_WIN32)
    const fs::path program = directory / "program.exe";
#else
    const fs::path program = directory / "program";
#endif
    const int built = spawnProcess(compilerExecutable(argv[0]),
        {"--build", source.string(), "-out", program.string(), "--force", "--quiet"});
    int result = built == 0 ? 0 : 1;
    if (built == 0) {
        std::vector<std::string> arguments;
        for (int i = 3; i < argc; ++i) arguments.push_back(argv[i]);
        result = spawnProcess(program, arguments);
        if (result < 0) {
            std::cerr << "[KITH] error: could not start the built program.\n";
            result = 1;
        }
    }
    fs::remove_all(directory, error);
    return result;
}

int main(int argc, char** argv) {
    const auto start = std::chrono::steady_clock::now();
    if (argc >= 3 && std::string(argv[1]) == "run") return runSource(argc, argv);
    if (argc == 2 && (std::string(argv[1]) == "--version" ||
                      std::string(argv[1]) == "-v")) {
        std::cout << "Kith compiler 0.1.0-alpha (native x64, Windows + Linux)\n";
        return 0;
    }
    if (argc == 2 && (std::string(argv[1]) == "--help" ||
                      std::string(argv[1]) == "-h")) {
        std::cout << "Kith - a native compiler for the Kith language\n\n"
                  << "Usage:\n"
                  << "  kith --build <file.kth> -out <program> [--backend native|llvm|masm]\n"
                  << "             [--opt-level O2|O3] [--emit-asm | --emit-ir] [--force]\n"
                  << "             [--warn-together]\n"
                  << "  kith run <file.kth> [arguments...]\n"
                  << "  kith --check <file.kth>\n"
                  << "  kith --version\n\n"
                  << "run builds the program in a temporary folder, starts it with the arguments\n"
                  << "and removes it afterwards; the exit code is the program's.\n"
                  << "-out names the program (--out works too). --quiet hides the progress lines.\n"
                  << "--force rebuilds even when nothing changed. Backends: native (default when\n"
                  << "kith-runtime-*.o/.obj sits next to kith), llvm (needs clang) and masm\n"
                  << "(Windows only).\n"
                  << "--warn-together makes the program print a note to standard error, with\n"
                  << "file and line, whenever a together loop runs serially and why\n"
                  << "(same as KITH_WARN_TOGETHER=1 when building).\n";
        return 0;
    }

    bool build = false;
    bool checkOnly = false;
    bool keepAssembly = false;
    bool keepLlvmIr = false;
    bool forceBuild = false;
    bool warnTogether = false;
    if (const char* warn = std::getenv("KITH_WARN_TOGETHER")) warnTogether = warn[0] != 0 && std::string(warn) != "0";
#if defined(_WIN32)
    std::string backend = "masm";
#else
    std::string backend = "llvm";
#endif
    std::string optimizationLevel = "O2";
    fs::path sourcePath;
    fs::path outputPath;
    bool backendChosen = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--emit-runtime") {
            if (i + 1 >= argc) {
                std::cerr << "[KITH] --emit-runtime requires an output path.\n";
                return 2;
            }
            kith::Program stub;
            kith::Function entry;
            entry.name = "main";
            stub.functions.push_back(std::move(entry));
#if defined(_WIN32)
            stub.modules["process"] = true;
#endif
            stub.modules["draw"] = true;
            kith::addWholeLibrary(stub);
            kith::lowerLinuxMemory(stub);
            kith::addAttemptLibrary(stub);
            kith::Optimizer().optimize(stub);
            kith::LlvmEmitter emitter;
            const std::string runtimeText = emitter.emit(stub, kith::EmitMode::Runtime);
            std::ofstream runtimeFile(fs::u8path(argv[i + 1]), std::ios::binary);
            runtimeFile << runtimeText;
            return runtimeFile ? 0 : 2;
        }
        if (argument == "--build") {
            build = true;
            if (i + 1 < argc) sourcePath = fs::u8path(argv[++i]);
        } else if (argument == "--check") {
            checkOnly = true;
            if (i + 1 < argc) sourcePath = fs::u8path(argv[++i]);
        } else if (argument == "-out" || argument == "--out") {
            if (i + 1 < argc) outputPath = fs::u8path(argv[++i]);
        } else if (argument == "--emit-asm") {
            keepAssembly = true;
        } else if (argument == "--emit-ir") {
            keepLlvmIr = true;
        } else if (argument == "--backend") {
            if (i + 1 >= argc) {
                std::cerr << "[KITH] --backend requires native, llvm or masm.\n";
                return 2;
            }
            backend = argv[++i];
            backendChosen = true;
        } else if (argument == "--opt-level") {
            if (i + 1 >= argc) {
                std::cerr << "[KITH] --opt-level requires O2 or O3.\n";
                return 2;
            }
            optimizationLevel = argv[++i];
        } else if (argument == "--force") {
            forceBuild = true;
        } else if (argument == "--warn-together") {
            warnTogether = true;
        } else if (argument == "--quiet") {
            std::cout.rdbuf(nullptr);
        } else {
            std::cerr << "[KITH] unknown argument: " << argument << "\n"
                      << "        Use kith --help to see supported commands.\n";
            return 2;
        }
    }
#if defined(_WIN32)
    const fs::path nativeRuntime = compilerExecutable(argv[0]).parent_path() / "kith-runtime-windows.obj";
    if (!backendChosen && !keepAssembly && !keepLlvmIr && fs::exists(nativeRuntime)) backend = "native";
#else
    const fs::path nativeRuntime = compilerExecutable(argv[0]).parent_path() / "kith-runtime-linux.o";
    if (!backendChosen && !keepLlvmIr && fs::exists(nativeRuntime)) backend = "native";
#endif
    if (backend != "masm" && backend != "llvm" && backend != "native") {
        std::cerr << "[KITH] error: --backend must be 'native', 'llvm' or 'masm'.\n";
        return 2;
    }

#if !defined(_WIN32)
    if (backend == "masm") {
        std::cerr << "[KITH] error: the MASM backend targets Windows only.\n"
                  << "        Use --backend llvm on this host.\n";
        return 2;
    }
#endif
    if (optimizationLevel != "O2" && optimizationLevel != "O3") {
        std::cerr << "[KITH] error: --opt-level must be O2 or O3.\n";
        return 2;
    }
    if (keepAssembly && backend != "masm") {
        std::cerr << "[KITH] error: --emit-asm is only available with --backend masm.\n";
        return 2;
    }
    if (keepLlvmIr && backend != "llvm") {
        std::cerr << "[KITH] error: --emit-ir requires --backend llvm.\n";
        return 2;
    }
    if ((!build && !checkOnly) || sourcePath.empty()) {
        std::cerr << "[KITH] missing command or source file.\n"
                  << "        Usage: kith --build <file.kth> -out <program.exe>\n";
        return 2;
    }
    if (!fs::exists(sourcePath) || !fs::is_regular_file(sourcePath)) {
        std::cerr << "[KITH] error: source file not found: "
                  << fs::absolute(sourcePath).string() << "\n"
                  << "        help: check the path and make sure the file exists.\n";
        return 2;
    }

    if (build && !checkOnly) {
        if (outputPath.empty()) {
            outputPath = sourcePath;
#if defined(_WIN32)
            outputPath.replace_extension(".exe");
#else
            outputPath.replace_extension("");
#endif
        }
#if defined(_WIN32)
        else if (outputPath.extension().empty()) {
            outputPath.replace_extension(".exe");
        }
#endif
        if (outputPath.is_relative()) outputPath = fs::current_path() / outputPath;
        outputPath = fs::absolute(outputPath);

        const fs::path compilerPath = compilerExecutable(argv[0]);
        fs::path metadataPath = outputPath;
        metadataPath += ".kithmeta";
        if (!forceBuild && !warnTogether && !keepAssembly && !keepLlvmIr &&
            fs::exists(outputPath) && fs::exists(compilerPath) &&
            fs::exists(metadataPath)) {
            std::ifstream metadataFile(metadataPath, std::ios::binary);
            std::string metaBackend;
            std::string metaOpt;
            std::string metaCompilerTicks;
            std::string metaRuntimeTicks;
            std::string metaCountText;
            if (std::getline(metadataFile, metaBackend) &&
                std::getline(metadataFile, metaOpt) &&
                std::getline(metadataFile, metaCompilerTicks) &&
                std::getline(metadataFile, metaRuntimeTicks) &&
                std::getline(metadataFile, metaCountText) &&
                metaBackend == backend && metaOpt == optimizationLevel) {
                std::error_code outputTimeError, compilerTimeError;
                const auto outputTime = fs::last_write_time(outputPath, outputTimeError);
                const auto compilerTime = fs::last_write_time(compilerPath, compilerTimeError);
                const auto compilerTicks = std::to_string(compilerTime.time_since_epoch().count());
                bool fresh = !outputTimeError && !compilerTimeError &&
                    outputTime >= compilerTime && metaCompilerTicks == compilerTicks &&
                    metaRuntimeTicks == runtimeObjectTicks(argv[0]);
                std::size_t metaCount = 0;
                try { metaCount = static_cast<std::size_t>(std::stoull(metaCountText)); }
                catch (...) { fresh = false; }
                for (std::size_t i = 0; fresh && i < metaCount; ++i) {
                    std::string metaFile;
                    std::string metaTicks;
                    if (!std::getline(metadataFile, metaFile) ||
                        !std::getline(metadataFile, metaTicks)) {
                        fresh = false;
                        break;
                    }
                    std::error_code sourceTimeError;
                    const auto sourceTime = fs::last_write_time(metaFile, sourceTimeError);
                    if (sourceTimeError || outputTime < sourceTime ||
                        metaTicks != std::to_string(sourceTime.time_since_epoch().count()))
                        fresh = false;
                }
                if (fresh) {
                    const auto elapsedMicros =
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - start).count();
                    std::cout << "[KITH] up-to-date " << outputPath.string() << "\n"
                              << "[KITH] time       " << elapsedMicros
                              << " us (incremental; front end and native toolchain skipped)\n";
                    return 0;
                }
            }
        }
    }

    const std::string absoluteSource = fs::absolute(sourcePath).string();
    kith::Diagnostics diagnostics;
    std::unordered_map<std::string, std::string> sources;
    std::vector<std::string> loadedFiles;
    kith::Program program = kith::loadProgram(sourcePath, diagnostics, sources, loadedFiles);
    kith::resolveConstants(program, diagnostics);
    const std::size_t checkedFunctions = program.functions.size();
    kith::addLinuxMemory(program, diagnostics);
    const kith::LibraryCode libraryCode = backend == "native"
        ? kith::LibraryCode::Declarations : kith::LibraryCode::Bodies;
    kith::addMapRuntime(program, diagnostics, libraryCode == kith::LibraryCode::Declarations);
    kith::addFreeRuntime(program, diagnostics, libraryCode == kith::LibraryCode::Declarations);
    kith::addLibraryRuntime(program, diagnostics, libraryCode);
    kith::Analyzer analyzer(diagnostics);
    analyzer.analyze(program);
    kith::checkFreedUses(program, diagnostics);
    if (!diagnostics.hasErrors()) kith::lowerTogetherLoops(program, diagnostics, warnTogether);
    if (diagnostics.hasErrors()) {
        printDiagnostics(diagnostics, sources, absoluteSource);
        std::cerr << "[KITH] compilation stopped: " << diagnostics.all().size()
                  << " error(s).\n";
        return 1;
    }
    if (checkOnly) {
        std::cout << "[KITH] OK  " << absoluteSource << "\n"
                  << "       " << checkedFunctions << " function(s) checked"
                  << (loadedFiles.size() > 1
                          ? (" across " + std::to_string(loadedFiles.size()) + " files")
                          : "")
                  << ".\n";
        return 0;
    }

    kith::showWholeValues(program, libraryCode);
    kith::buildTextInLoops(program, libraryCode);
    kith::addReleases(program);
    kith::lowerLibraryCalls(program, libraryCode);
    kith::lowerLinuxMemory(program);
    kith::lowerMaps(program);
    if (backend == "masm" && kith::usesAttempt(program)) {
        std::cerr << "[KITH] error: attempt blocks need the native or llvm backend.\n"
                  << "        Build with --backend native or --backend llvm.\n";
        return 2;
    }
    kith::lowerAttempts(program);
    kith::Optimizer optimizer;
    optimizer.optimize(program);

    if (backend == "native") {
        if (outputPath.empty()) {
            outputPath = sourcePath;
#if defined(_WIN32)
            outputPath.replace_extension(".exe");
#else
            outputPath.replace_extension("");
#endif
        }
#if defined(_WIN32)
        else if (outputPath.extension().empty()) {
            outputPath.replace_extension(".exe");
        }
#endif
        if (outputPath.is_relative()) outputPath = fs::current_path() / outputPath;
        outputPath = fs::absolute(outputPath);
        std::error_code directoryError;
        fs::create_directories(outputPath.parent_path(), directoryError);
        std::cout << "[KITH] source    " << absoluteSource << "\n"
                  << "[KITH] backend   native\n";
        kith::LlvmEmitter emitter;
        const std::string programText = emitter.emit(program, kith::EmitMode::Program);
        if (emitter.hasError()) {
            std::cerr << "[KITH] code generation failed: " << emitter.error() << "\n";
            return 1;
        }
        std::string nativeError;
        kith::native::BuildTimes times;
#if defined(_WIN32)
        const auto platform = kith::native::Platform::Windows;
#else
        const auto platform = kith::native::Platform::Linux;
#endif
        if (!kith::native::buildExecutable(programText, nativeRuntime.string(), outputPath.string(),
                                           nativeError, times, platform)) {
            std::cerr << "[KITH] " << nativeError << "\n";
            return 1;
        }
        writeBuildMetadata(argv[0], outputPath, backend, optimizationLevel, loadedFiles);
        const auto elapsedMicros = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
        const double total = elapsedMicros / 1000.0;
        const double backendTime = times.parse + times.generate + times.link;
        std::cout << std::fixed << std::setprecision(1)
                  << "[KITH] success   " << outputPath.string() << "\n"
                  << "[KITH] time      " << total << " ms (front end " << (total - backendTime)
                  << ", code " << (times.parse + times.generate) << ", link " << times.link << ")\n";
        return 0;
    }

    if (outputPath.empty()) {
        outputPath = sourcePath;
#if defined(_WIN32)
        outputPath.replace_extension(".exe");
#else
        outputPath.replace_extension("");
#endif
    }
    if (outputPath.is_relative()) outputPath = fs::current_path() / outputPath;
    outputPath = fs::absolute(outputPath);
    std::error_code fsErr;
    fs::create_directories(outputPath.parent_path(), fsErr);

#if defined(_WIN32)
    const fs::path tempDirectory = fs::temp_directory_path() /
        ("kith_build_" + std::to_string(::_getpid()));
    fs::create_directories(tempDirectory, fsErr);

    const fs::path vcvars = findVcvars64();
    if (vcvars.empty()) {
        std::cerr << "[KITH] error: Visual Studio x64 build tools were not found.\n"
                  << "        Install the C++ build tools or set KITH_VCVARS64 to vcvars64.bat.\n";
        return 2;
    }
#else
    const fs::path tempDirectory = fs::temp_directory_path() /
        ("kith_build_" + std::to_string(::getpid()));
    fs::create_directories(tempDirectory, fsErr);
    const fs::path vcvars;
#endif

    std::cout << "[KITH] source    " << absoluteSource << "\n";
    if (backend == "llvm") {
        kith::LlvmEmitter emitter;
        const std::string irText = emitter.emit(program);
        if (emitter.hasError()) {
            std::cerr << "[KITH] LLVM IR generation failed: " << emitter.error() << "\n";
            return 1;
        }

        const fs::path irPath = tempDirectory / "program.ll";
        {
            std::ofstream irFile(irPath, std::ios::binary);
            irFile << irText;
            if (!irFile) {
                std::cerr << "[KITH] error: could not write generated LLVM IR.\n";
                return 2;
            }
        }

        fs::path retainedIr;
        if (keepLlvmIr) {
            retainedIr = outputPath;
            retainedIr.replace_extension(".ll");
        }
        std::cout << "[KITH] backend   llvm, " << optimizationLevel << "\n";
        if (!runLlvmToolchain(irPath, outputPath, tempDirectory, vcvars,
                              optimizationLevel, retainedIr))
            return 1;
    } else {
        kith::MasmEmitter emitter;
        const std::string assemblyText = emitter.emit(program);
        const fs::path assemblyPath = tempDirectory / "program.asm";
        {
            std::ofstream assemblyFile(assemblyPath, std::ios::binary);
            assemblyFile << assemblyText;
            if (!assemblyFile) {
                std::cerr << "[KITH] error: could not write generated MASM assembly.\n";
                return 2;
            }
        }

        if (keepAssembly) {
            fs::path retained = outputPath;
            retained.replace_extension(".asm");
            fs::copy_file(assemblyPath, retained,
                          fs::copy_options::overwrite_existing, fsErr);
            if (fsErr) {
                std::cerr << "[KITH] warning: could not preserve assembly: "
                          << fsErr.message() << "\n";
            }
        }
        std::cout << "[KITH] backend   masm\n";
        if (!runNativeToolchain(assemblyPath, outputPath, tempDirectory, vcvars))
            return 1;
    }
    fs::remove_all(tempDirectory, fsErr);

    writeBuildMetadata(argv[0], outputPath, backend, optimizationLevel, loadedFiles);

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    std::cout << "[KITH] success   " << outputPath.string() << "\n"
              << "[KITH] time      " << elapsed << " ms (front end + native toolchain)\n";
    return 0;
}
