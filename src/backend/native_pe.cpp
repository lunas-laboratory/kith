#include "native_pe.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace kith::native {
namespace {
constexpr std::uint64_t kImageBase = 0x140000000ULL;
constexpr std::uint64_t kSectionAlign = 0x1000;
constexpr std::uint64_t kFileAlign = 0x200;

std::uint64_t alignUp(std::uint64_t value, std::uint64_t align) {
    if (align <= 1) return value;
    return (value + align - 1) / align * align;
}

template <typename T>
T readAt(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    T value{};
    if (offset + sizeof(T) <= bytes.size()) std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}

template <typename T>
void writeAt(std::vector<std::uint8_t>& bytes, std::size_t offset, T value) {
    if (offset + sizeof(T) > bytes.size()) bytes.resize(offset + sizeof(T));
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

template <typename T>
void append(std::vector<std::uint8_t>& bytes, T value) {
    const std::size_t at = bytes.size();
    bytes.resize(at + sizeof(T));
    std::memcpy(bytes.data() + at, &value, sizeof(T));
}

std::string libraryOf(const std::string& name) {
    static const std::unordered_set<std::string> sockets = {
        "accept", "bind", "closesocket", "connect", "freeaddrinfo", "getaddrinfo", "inet_ntoa",
        "listen", "recv", "send", "socket", "WSACleanup", "WSAStartup"};
    static const std::unordered_set<std::string> windows = {
        "ClientToScreen", "CreateWindowExA", "DefWindowProcA", "DispatchMessageA", "FindWindowA",
        "FindWindowExA", "GetClientRect", "GetDC", "GetSystemMetrics", "GetWindowThreadProcessId",
        "IsWindow", "IsWindowVisible", "PeekMessageA", "RegisterClassExA", "ReleaseDC", "SetWindowPos",
        "ShowWindow", "TranslateMessage", "UpdateLayeredWindow", "UpdateWindow"};
    static const std::unordered_set<std::string> graphics = {
        "CreateCompatibleDC", "CreateDIBSection", "DeleteDC", "DeleteObject", "SelectObject"};
    if (sockets.count(name)) return "WS2_32.dll";
    if (windows.count(name)) return "USER32.dll";
    if (graphics.count(name)) return "GDI32.dll";
    if (name == "ShellExecuteA") return "SHELL32.dll";
    return "KERNEL32.dll";
}

enum class Area { Text, ReadOnly, Data, Bss };

struct Section {
    std::string name;
    Area area = Area::ReadOnly;
    std::uint64_t align = 1;
    std::uint64_t size = 0;
    std::vector<std::uint8_t> bytes;
    std::uint64_t address = 0;
    bool kept = false;
    std::vector<std::array<std::uint32_t, 3>> relocations;
};

struct Symbol {
    std::string name;
    std::int16_t section = 0;
    std::uint32_t value = 0;
    std::uint8_t storage = 0;
};

class Linker {
public:
    Linker(const Module& module, const CodeOutput& code, const std::vector<std::uint8_t>& object)
        : module_(module), code_(code), object_(object) {}

    bool run(const std::string& output, std::string& error) {
        if (!readObject() || !collect()) {
            error = error_;
            return false;
        }
        layout();
        relocate();
        if (!error_.empty()) {
            error = error_;
            return false;
        }
        return write(output, error);
    }

private:
    bool readObject() {
        if (object_.size() < 20 || readAt<std::uint16_t>(object_, 0) != 0x8664) {
            error_ = "native linker: the Kith runtime is not a 64-bit Windows object file";
            return false;
        }
        const auto count = readAt<std::uint16_t>(object_, 2);
        const auto symbolTable = readAt<std::uint32_t>(object_, 8);
        const auto symbolCount = readAt<std::uint32_t>(object_, 12);
        const std::size_t strings = symbolTable + 18ull * symbolCount;
        const auto longName = [&](std::uint32_t offset) {
            return std::string(reinterpret_cast<const char*>(object_.data() + strings + offset));
        };
        const auto shortName = [&](std::size_t at) {
            char text[9] = {};
            std::memcpy(text, object_.data() + at, 8);
            return std::string(text);
        };
        sections_.resize(count + 1u);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t at = 20 + 40 * i;
            Section& section = sections_[i + 1];
            std::string name = shortName(at);
            if (!name.empty() && name[0] == '/') name = longName(static_cast<std::uint32_t>(std::stoul(name.substr(1))));
            section.name = name;
            const auto rawSize = readAt<std::uint32_t>(object_, at + 16);
            const auto rawOffset = readAt<std::uint32_t>(object_, at + 20);
            const auto relocationOffset = readAt<std::uint32_t>(object_, at + 24);
            std::uint32_t relocationCount = readAt<std::uint16_t>(object_, at + 32);
            const auto flags = readAt<std::uint32_t>(object_, at + 36);
            const std::uint32_t alignBits = (flags >> 20) & 0xF;
            section.align = alignBits ? (1ull << (alignBits - 1)) : 1;
            section.size = rawSize;
            const bool discard = (flags & 0x800) || (flags & 0x200) || (flags & 0x02000000) ||
                name == ".pdata" || name == ".xdata" || name.rfind(".debug", 0) == 0 ||
                name == ".llvm_addrsig" || !(flags & 0x40000000);
            if (discard) continue;
            section.kept = true;
            if (flags & 0x80) section.area = Area::Bss;
            else if ((flags & 0x20) || (flags & 0x20000000)) section.area = Area::Text;
            else if (flags & 0x80000000) section.area = Area::Data;
            else section.area = Area::ReadOnly;
            if (section.area != Area::Bss)
                section.bytes.assign(object_.begin() + rawOffset, object_.begin() + rawOffset + rawSize);
            std::uint32_t first = 0;
            if ((flags & 0x01000000) && relocationCount == 0xFFFF) {
                relocationCount = readAt<std::uint32_t>(object_, relocationOffset);
                first = 1;
            }
            for (std::uint32_t r = first; r < relocationCount; ++r) {
                const std::size_t entry = relocationOffset + 10ull * r;
                section.relocations.push_back({readAt<std::uint32_t>(object_, entry),
                                               readAt<std::uint32_t>(object_, entry + 4),
                                               readAt<std::uint16_t>(object_, entry + 8)});
            }
        }
        symbols_.resize(symbolCount);
        for (std::uint32_t i = 0; i < symbolCount; ++i) {
            const std::size_t at = symbolTable + 18ull * i;
            Symbol& symbol = symbols_[i];
            symbol.name = readAt<std::uint32_t>(object_, at) == 0 ? longName(readAt<std::uint32_t>(object_, at + 4))
                                                                : shortName(at);
            symbol.value = readAt<std::uint32_t>(object_, at + 8);
            symbol.section = readAt<std::int16_t>(object_, at + 12);
            symbol.storage = object_[at + 16];
            const std::uint8_t aux = object_[at + 17];
            i += aux;
        }
        return true;
    }

    bool definedByModule(const std::string& name) const {
        const auto found = moduleIndex_.find(name);
        return found != moduleIndex_.end() &&
            (moduleFunctions_.count(found->second) || moduleData_.count(found->second) ||
             found->second == code_.poolSymbol);
    }

    void addImport(const std::string& name) {
        if (importIndex_.count(name)) return;
        importIndex_[name] = static_cast<int>(imports_.size());
        imports_.push_back(name);
    }

    int sectionOf(const Symbol& symbol) const {
        if (symbol.section > 0) return symbol.section;
        const auto global = runtimeGlobals_.find(symbol.name);
        if (global == runtimeGlobals_.end()) return -1;
        return symbols_[static_cast<std::size_t>(global->second)].section;
    }

    void keepReachable() {
        std::vector<bool> reached(sections_.size(), false);
        std::vector<int> work;
        const auto reach = [&](int section) {
            if (section <= 0 || reached[static_cast<std::size_t>(section)] ||
                !sections_[static_cast<std::size_t>(section)].kept)
                return;
            reached[static_cast<std::size_t>(section)] = true;
            work.push_back(section);
        };
        const auto reachName = [&](const std::string& name) {
            const auto global = runtimeGlobals_.find(name);
            if (global != runtimeGlobals_.end()) reach(symbols_[static_cast<std::size_t>(global->second)].section);
        };
        reachName("kith_start");
        for (const auto& relocation : code_.assembler.relocations)
            reachName(module_.symbols[static_cast<std::size_t>(relocation.symbol)]);
        while (!work.empty()) {
            const int section = work.back();
            work.pop_back();
            for (const auto& relocation : sections_[static_cast<std::size_t>(section)].relocations)
                reach(sectionOf(symbols_[relocation[1]]));
        }
        for (std::size_t i = 0; i < sections_.size(); ++i)
            if (!reached[i]) sections_[i].kept = false;
    }

    bool collect() {
        for (std::size_t i = 0; i < module_.symbols.size(); ++i) moduleIndex_[module_.symbols[i]] = static_cast<int>(i);
        for (const auto& [symbol, offset] : code_.functions) moduleFunctions_[symbol] = offset;
        for (std::size_t i = 0; i < module_.data.size(); ++i) moduleData_[module_.data[i].symbol] = static_cast<int>(i);
        for (std::size_t i = 0; i < symbols_.size(); ++i) {
            const Symbol& symbol = symbols_[i];
            if (symbol.storage != 2 || symbol.section <= 0) continue;
            if (!sections_[static_cast<std::size_t>(symbol.section)].kept) continue;
            runtimeGlobals_[symbol.name] = static_cast<int>(i);
        }
        keepReachable();
        const auto need = [&](const std::string& raw) {
            std::string name = raw;
            if (name.rfind("__imp_", 0) == 0) name = name.substr(6);
            if (definedByModule(name) || runtimeGlobals_.count(name) || name == "__ImageBase") return;
            addImport(name);
        };
        for (const auto& section : sections_) {
            if (!section.kept) continue;
            for (const auto& relocation : section.relocations) {
                const Symbol& symbol = symbols_[relocation[1]];
                if (symbol.section == 0) need(symbol.name);
            }
        }
        for (const auto& relocation : code_.assembler.relocations)
            need(module_.symbols[static_cast<std::size_t>(relocation.symbol)]);
        std::stable_sort(imports_.begin(), imports_.end(), [](const std::string& a, const std::string& b) {
            return libraryOf(a) < libraryOf(b);
        });
        for (std::size_t i = 0; i < imports_.size(); ++i) importIndex_[imports_[i]] = static_cast<int>(i);
        if (!runtimeGlobals_.count("kith_start")) {
            error_ = "native linker: the Kith runtime has no entry point";
            return false;
        }
        return true;
    }

    void place(Area area, std::uint64_t& cursor) {
        for (auto& section : sections_) {
            if (!section.kept || section.area != area) continue;
            cursor = alignUp(cursor, section.align);
            section.address = cursor;
            cursor += section.size;
        }
    }

    void layout() {
        std::uint64_t cursor = kSectionAlign;
        textStart_ = cursor;
        thunks_ = cursor;
        cursor += 8 * imports_.size();
        cursor = alignUp(cursor, 16);
        codeAddress_ = cursor;
        cursor += code_.assembler.code.size();
        place(Area::Text, cursor);
        textEnd_ = cursor;

        cursor = alignUp(cursor, kSectionAlign);
        readStart_ = cursor;
        place(Area::ReadOnly, cursor);
        for (const auto& item : module_.data) {
            if (item.writable) continue;
            cursor = alignUp(cursor, static_cast<std::uint64_t>(item.align));
            dataAddress_[item.symbol] = cursor;
            cursor += std::max<std::uint64_t>(item.size, item.bytes.size());
        }
        cursor = alignUp(cursor, 16);
        poolAddress_ = cursor;
        cursor += code_.pool.size();
        cursor = alignUp(cursor, 8);
        buildImports(cursor);
        readEnd_ = cursor;

        cursor = alignUp(cursor, kSectionAlign);
        dataStart_ = cursor;
        place(Area::Data, cursor);
        for (const auto& item : module_.data) {
            if (!item.writable) continue;
            cursor = alignUp(cursor, static_cast<std::uint64_t>(item.align));
            dataAddress_[item.symbol] = cursor;
            cursor += std::max<std::uint64_t>(item.size, item.bytes.size());
        }
        dataFileEnd_ = cursor;
        place(Area::Bss, cursor);
        dataEnd_ = cursor;
        imageEnd_ = alignUp(cursor, kSectionAlign);
    }

    void buildImports(std::uint64_t& cursor) {
        std::vector<std::string> libraries;
        for (const auto& name : imports_) {
            const std::string library = libraryOf(name);
            if (libraries.empty() || libraries.back() != library) libraries.push_back(library);
        }
        const std::uint64_t descriptors = cursor;
        cursor += 20 * (libraries.size() + 1);
        cursor = alignUp(cursor, 8);
        const std::uint64_t lookup = cursor;
        cursor += 8 * (imports_.size() + libraries.size());
        iatStart_ = cursor;
        cursor += 8 * (imports_.size() + libraries.size());
        iatEnd_ = cursor;
        std::vector<std::uint64_t> names;
        for (const auto& name : imports_) {
            names.push_back(cursor);
            cursor += alignUp(2 + name.size() + 1, 2);
        }
        std::vector<std::uint64_t> libraryNames;
        for (const auto& library : libraries) {
            libraryNames.push_back(cursor);
            cursor += library.size() + 1;
        }
        importStart_ = descriptors;
        importSize_ = 20 * (libraries.size() + 1);
        importBytes_.assign(cursor - descriptors, 0);
        const auto at = [&](std::uint64_t address) { return static_cast<std::size_t>(address - descriptors); };
        std::size_t slot = 0;
        for (std::size_t l = 0; l < libraries.size(); ++l) {
            const std::size_t first = slot;
            for (std::size_t i = 0; i < imports_.size(); ++i) {
                if (libraryOf(imports_[i]) != libraries[l]) continue;
                writeAt<std::uint64_t>(importBytes_, at(lookup + 8 * slot), names[i]);
                writeAt<std::uint64_t>(importBytes_, at(iatStart_ + 8 * slot), names[i]);
                iatSlot_[imports_[i]] = iatStart_ + 8 * slot;
                ++slot;
            }
            ++slot;
            const std::size_t descriptor = at(descriptors + 20 * l);
            writeAt<std::uint32_t>(importBytes_, descriptor, static_cast<std::uint32_t>(lookup + 8 * first));
            writeAt<std::uint32_t>(importBytes_, descriptor + 12, static_cast<std::uint32_t>(libraryNames[l]));
            writeAt<std::uint32_t>(importBytes_, descriptor + 16, static_cast<std::uint32_t>(iatStart_ + 8 * first));
        }
        for (std::size_t i = 0; i < imports_.size(); ++i) {
            const std::size_t entry = at(names[i]) + 2;
            std::memcpy(importBytes_.data() + entry, imports_[i].data(), imports_[i].size());
        }
        for (std::size_t l = 0; l < libraries.size(); ++l)
            std::memcpy(importBytes_.data() + at(libraryNames[l]), libraries[l].data(), libraries[l].size());
    }

    bool addressOf(const std::string& raw, std::uint64_t& address) const {
        if (raw == "__ImageBase") {
            address = 0;
            return true;
        }
        if (raw.rfind("__imp_", 0) == 0) {
            const auto slot = iatSlot_.find(raw.substr(6));
            if (slot == iatSlot_.end()) return false;
            address = slot->second;
            return true;
        }
        const auto index = moduleIndex_.find(raw);
        if (index != moduleIndex_.end()) {
            const auto function = moduleFunctions_.find(index->second);
            if (function != moduleFunctions_.end()) {
                address = codeAddress_ + function->second;
                return true;
            }
            const auto data = dataAddress_.find(index->second);
            if (data != dataAddress_.end()) {
                address = data->second;
                return true;
            }
            if (index->second == code_.poolSymbol) {
                address = poolAddress_;
                return true;
            }
        }
        const auto global = runtimeGlobals_.find(raw);
        if (global != runtimeGlobals_.end()) {
            const Symbol& symbol = symbols_[static_cast<std::size_t>(global->second)];
            address = sections_[static_cast<std::size_t>(symbol.section)].address + symbol.value;
            return true;
        }
        const auto import = importIndex_.find(raw);
        if (import != importIndex_.end()) {
            address = thunks_ + 8 * static_cast<std::uint64_t>(import->second);
            return true;
        }
        return false;
    }

    bool symbolAddress(const Symbol& symbol, std::uint64_t& address) const {
        if (symbol.section > 0) {
            const Section& section = sections_[static_cast<std::size_t>(symbol.section)];
            if (!section.kept) return false;
            address = section.address + symbol.value;
            return true;
        }
        if (symbol.section == -1) {
            address = symbol.value;
            return true;
        }
        return addressOf(symbol.name, address);
    }

    void relocate() {
        for (auto& section : sections_) {
            if (!section.kept) continue;
            for (const auto& relocation : section.relocations) {
                const Symbol& symbol = symbols_[relocation[1]];
                std::uint64_t target = 0;
                if (!symbolAddress(symbol, target)) {
                    error_ = "native linker: unknown symbol '" + symbol.name + "' in " + section.name;
                    return;
                }
                const std::uint32_t offset = relocation[0];
                const std::uint64_t place = section.address + offset;
                switch (relocation[2]) {
                    case 1: {
                        const auto addend = readAt<std::int64_t>(section.bytes, offset);
                        writeAt<std::uint64_t>(section.bytes, offset, kImageBase + target + static_cast<std::uint64_t>(addend));
                        break;
                    }
                    case 3: {
                        const auto addend = readAt<std::int32_t>(section.bytes, offset);
                        writeAt<std::uint32_t>(section.bytes, offset, static_cast<std::uint32_t>(target + addend));
                        break;
                    }
                    case 4: case 5: case 6: case 7: case 8: case 9: {
                        const auto addend = readAt<std::int32_t>(section.bytes, offset);
                        const std::int64_t extra = relocation[2] - 4;
                        const std::int64_t value = static_cast<std::int64_t>(target) + addend -
                            static_cast<std::int64_t>(place + 4 + static_cast<std::uint64_t>(extra));
                        writeAt<std::int32_t>(section.bytes, offset, static_cast<std::int32_t>(value));
                        break;
                    }
                    default:
                        error_ = "native linker: unsupported relocation type " + std::to_string(relocation[2]) +
                            " in " + section.name;
                        return;
                }
            }
        }
        codeBytes_ = code_.assembler.code;
        for (const auto& relocation : code_.assembler.relocations) {
            const std::string& name = module_.symbols[static_cast<std::size_t>(relocation.symbol)];
            std::uint64_t target = 0;
            if (!addressOf(name, target)) {
                error_ = "native linker: unknown symbol '" + name + "'";
                return;
            }
            const std::uint64_t place = codeAddress_ + relocation.offset;
            const std::int64_t value = static_cast<std::int64_t>(target) + relocation.addend;
            if (relocation.absolute)
                writeAt<std::uint64_t>(codeBytes_, relocation.offset, kImageBase + static_cast<std::uint64_t>(value));
            else
                writeAt<std::int32_t>(codeBytes_, relocation.offset,
                                      static_cast<std::int32_t>(value - static_cast<std::int64_t>(place)));
        }
    }

    std::uint64_t fileOffset(std::uint64_t address) const {
        if (address >= dataStart_) return dataFile_ + (address - dataStart_);
        if (address >= readStart_) return readFile_ + (address - readStart_);
        return textFile_ + (address - textStart_);
    }

    void put(std::vector<std::uint8_t>& file, std::uint64_t address, const std::vector<std::uint8_t>& bytes) const {
        const std::uint64_t offset = fileOffset(address);
        if (file.size() < offset + bytes.size()) file.resize(offset + bytes.size());
        std::memcpy(file.data() + offset, bytes.data(), bytes.size());
    }

    bool write(const std::string& output, std::string& error) {
        const std::uint64_t headers = alignUp(0x40 + 4 + 20 + 240 + 40 * 3, kFileAlign);
        textFile_ = headers;
        const std::uint64_t textRaw = alignUp(textEnd_ - textStart_, kFileAlign);
        readFile_ = textFile_ + textRaw;
        const std::uint64_t readRaw = alignUp(readEnd_ - readStart_, kFileAlign);
        dataFile_ = readFile_ + readRaw;
        const std::uint64_t dataRaw = alignUp(std::max<std::uint64_t>(dataFileEnd_ - dataStart_, 1), kFileAlign);
        std::vector<std::uint8_t> file(dataFile_ + dataRaw, 0);

        std::vector<std::uint8_t> head;
        append<std::uint16_t>(head, 0x5A4D);
        head.resize(0x3C, 0);
        append<std::uint32_t>(head, 0x40);
        append<std::uint32_t>(head, 0x00004550);
        append<std::uint16_t>(head, 0x8664);
        append<std::uint16_t>(head, 3);
        append<std::uint32_t>(head, 0);
        append<std::uint32_t>(head, 0);
        append<std::uint32_t>(head, 0);
        append<std::uint16_t>(head, 240);
        append<std::uint16_t>(head, 0x0023);
        std::uint64_t entry = 0;
        addressOf("kith_start", entry);
        append<std::uint16_t>(head, 0x20B);
        head.push_back(14);
        head.push_back(0);
        append<std::uint32_t>(head, static_cast<std::uint32_t>(textRaw));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(readRaw + dataRaw));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(dataEnd_ - dataFileEnd_));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(entry));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(textStart_));
        append<std::uint64_t>(head, kImageBase);
        append<std::uint32_t>(head, static_cast<std::uint32_t>(kSectionAlign));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(kFileAlign));
        append<std::uint16_t>(head, 6);
        append<std::uint16_t>(head, 0);
        append<std::uint16_t>(head, 0);
        append<std::uint16_t>(head, 0);
        append<std::uint16_t>(head, 6);
        append<std::uint16_t>(head, 0);
        append<std::uint32_t>(head, 0);
        append<std::uint32_t>(head, static_cast<std::uint32_t>(imageEnd_));
        append<std::uint32_t>(head, static_cast<std::uint32_t>(headers));
        append<std::uint32_t>(head, 0);
        append<std::uint16_t>(head, 3);
        append<std::uint16_t>(head, 0x8100);
        append<std::uint64_t>(head, 0x800000);
        append<std::uint64_t>(head, 0x1000);
        append<std::uint64_t>(head, 0x100000);
        append<std::uint64_t>(head, 0x1000);
        append<std::uint32_t>(head, 0);
        append<std::uint32_t>(head, 16);
        for (int i = 0; i < 16; ++i) {
            std::uint32_t address = 0;
            std::uint32_t size = 0;
            if (i == 1) {
                address = static_cast<std::uint32_t>(importStart_);
                size = static_cast<std::uint32_t>(importSize_);
            } else if (i == 12) {
                address = static_cast<std::uint32_t>(iatStart_);
                size = static_cast<std::uint32_t>(iatEnd_ - iatStart_);
            }
            append<std::uint32_t>(head, address);
            append<std::uint32_t>(head, size);
        }
        const auto sectionHeader = [&](const char* name, std::uint64_t start, std::uint64_t end, std::uint64_t raw,
                                       std::uint64_t fileAt, std::uint32_t flags) {
            char text[8] = {};
            std::memcpy(text, name, std::min<std::size_t>(8, std::strlen(name)));
            head.insert(head.end(), text, text + 8);
            append<std::uint32_t>(head, static_cast<std::uint32_t>(end - start));
            append<std::uint32_t>(head, static_cast<std::uint32_t>(start));
            append<std::uint32_t>(head, static_cast<std::uint32_t>(raw));
            append<std::uint32_t>(head, static_cast<std::uint32_t>(fileAt));
            append<std::uint32_t>(head, 0);
            append<std::uint32_t>(head, 0);
            append<std::uint16_t>(head, 0);
            append<std::uint16_t>(head, 0);
            append<std::uint32_t>(head, flags);
        };
        sectionHeader(".text", textStart_, textEnd_, textRaw, textFile_, 0x60000020);
        sectionHeader(".rdata", readStart_, readEnd_, readRaw, readFile_, 0x40000040);
        sectionHeader(".data", dataStart_, std::max(dataEnd_, dataStart_ + 1), dataRaw, dataFile_, 0xC0000040);
        std::memcpy(file.data(), head.data(), head.size());

        std::vector<std::uint8_t> thunks;
        for (std::size_t i = 0; i < imports_.size(); ++i) {
            const std::uint64_t at = thunks_ + 8 * i;
            thunks.push_back(0xFF);
            thunks.push_back(0x25);
            append<std::int32_t>(thunks, static_cast<std::int32_t>(static_cast<std::int64_t>(iatSlot_.at(imports_[i])) -
                                                                   static_cast<std::int64_t>(at + 6)));
            thunks.push_back(0xCC);
            thunks.push_back(0xCC);
        }
        if (!thunks.empty()) put(file, thunks_, thunks);
        put(file, codeAddress_, codeBytes_);
        for (const auto& section : sections_)
            if (section.kept && section.area != Area::Bss && !section.bytes.empty())
                put(file, section.address, section.bytes);
        for (const auto& item : module_.data)
            if (!item.bytes.empty()) put(file, dataAddress_.at(item.symbol), item.bytes);
        if (!code_.pool.empty()) put(file, poolAddress_, code_.pool);
        put(file, importStart_, importBytes_);

        std::ofstream stream(output, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
        if (!stream) {
            error = "native linker: could not write " + output;
            return false;
        }
        return true;
    }

    const Module& module_;
    const CodeOutput& code_;
    const std::vector<std::uint8_t>& object_;
    std::vector<Section> sections_;
    std::vector<Symbol> symbols_;
    std::unordered_map<std::string, int> moduleIndex_;
    std::unordered_map<int, std::uint32_t> moduleFunctions_;
    std::unordered_map<int, int> moduleData_;
    std::unordered_map<std::string, int> runtimeGlobals_;
    std::vector<std::string> imports_;
    std::unordered_map<std::string, int> importIndex_;
    std::unordered_map<std::string, std::uint64_t> iatSlot_;
    std::unordered_map<int, std::uint64_t> dataAddress_;
    std::vector<std::uint8_t> importBytes_;
    std::vector<std::uint8_t> codeBytes_;
    std::uint64_t textStart_ = 0;
    std::uint64_t thunks_ = 0;
    std::uint64_t codeAddress_ = 0;
    std::uint64_t textEnd_ = 0;
    std::uint64_t readStart_ = 0;
    std::uint64_t poolAddress_ = 0;
    std::uint64_t importStart_ = 0;
    std::uint64_t importSize_ = 0;
    std::uint64_t iatStart_ = 0;
    std::uint64_t iatEnd_ = 0;
    std::uint64_t readEnd_ = 0;
    std::uint64_t dataStart_ = 0;
    std::uint64_t dataFileEnd_ = 0;
    std::uint64_t dataEnd_ = 0;
    std::uint64_t imageEnd_ = 0;
    std::uint64_t textFile_ = 0;
    std::uint64_t readFile_ = 0;
    std::uint64_t dataFile_ = 0;
    std::string error_;
};
}

bool linkPe(const Module& module, const CodeOutput& code, const std::vector<std::uint8_t>& runtime,
            const std::string& output, std::string& error) {
    return Linker(module, code, runtime).run(output, error);
}
}
