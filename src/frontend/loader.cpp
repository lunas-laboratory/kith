#include "loader.hpp"
#include "parser.hpp"
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace kith {
namespace {
std::string normalizePath(const fs::path& path) {
    std::error_code error;
    fs::path absolute = fs::absolute(path, error);
    if (error) absolute = path;
    fs::path canonical = fs::weakly_canonical(absolute, error);
    return (error ? absolute : canonical).string();
}

bool readFile(const fs::path& path, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::ostringstream contents;
    contents << file.rdbuf();
    if (!file.good() && !file.eof()) return false;
    out = contents.str();
    return true;
}

fs::path resolveImport(const fs::path& importerFile, const std::string& written) {
    fs::path path = fs::u8path(written);
    if (path.is_relative())
        path = importerFile.parent_path() / path;
    return path;
}

void mergeProgram(Program& into, Program& from) {
    for (auto& definition : from.structs)
        into.structs.push_back(std::move(definition));
    for (auto& definition : from.enums)
        into.enums.push_back(std::move(definition));
    for (auto& function : from.functions)
        into.functions.push_back(std::move(function));
    for (auto& constant : from.constants)
        into.constants.push_back(std::move(constant));
    for (const auto& [name, enabled] : from.modules)
        if (enabled) into.modules[name] = true;
}

struct Loader {
    Diagnostics& diagnostics;
    std::unordered_map<std::string, std::string>& sources;
    std::vector<std::string>& loadedFiles;
    std::unordered_set<std::string> done;
    std::unordered_set<std::string> active;
    Program program;

    void load(const fs::path& path, bool allowEntry, const SourcePos& fromPos) {
        const std::string key = normalizePath(path);
        if (done.count(key)) return;
        if (active.count(key)) {
            diagnostics.error(fromPos, "K117",
                "Circular # import involving '" + path.filename().string() + "'.",
                "Break the cycle so each file is only imported once on any path.");
            return;
        }
        if (!fs::exists(path) || !fs::is_regular_file(path)) {
            diagnostics.error(fromPos, "K118",
                "Source file not found: " + path.string() + ".",
                "Check the path relative to the importing file.");
            return;
        }

        std::string source;
        if (!readFile(path, source)) {
            diagnostics.error(fromPos, "K118",
                "Could not read source file: " + path.string() + ".",
                "Check file permissions and that the path is a regular file.");
            return;
        }

        sources[key] = source;
        loadedFiles.push_back(key);
        active.insert(key);

        Parser parser(key, source, diagnostics);
        Program unit = parser.parse(allowEntry);

        const fs::path importer = fs::u8path(key);
        for (const auto& import : unit.imports) {
            const fs::path target = resolveImport(importer, import.path);
            load(target, false, import.pos);
        }

        mergeProgram(program, unit);
        active.erase(key);
        done.insert(key);
    }
};
}

Program loadProgram(const fs::path& entryPath,
                    Diagnostics& diagnostics,
                    std::unordered_map<std::string, std::string>& sources,
                    std::vector<std::string>& loadedFiles) {
    Loader loader{diagnostics, sources, loadedFiles, {}, {}, {}};
    SourcePos entryPos{normalizePath(entryPath), 1, 1};
    loader.load(entryPath, true, entryPos);
    if (loader.program.functions.empty() && !diagnostics.hasErrors())
        diagnostics.error(entryPos, "K103", "No functions were declared.",
                          "Add func main() { output.line(\"Hello, Kith!\") }.");
    return std::move(loader.program);
}
}
