#include "native_elf.hpp"
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace kith::native {
namespace {
constexpr std::uint64_t kBase = 0x400000;
constexpr std::uint64_t kPage = 0x1000;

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

enum class Area { Text, ReadOnly, Data, Bss, Tls };

struct Section {
    std::string name;
    Area area = Area::ReadOnly;
    std::uint64_t align = 1;
    std::uint64_t size = 0;
    std::vector<std::uint8_t> bytes;
    std::uint64_t address = 0;
    bool kept = false;
    int relocations = -1;
};

struct Symbol {
    std::string name;
    std::uint8_t bind = 0;
    std::uint8_t type = 0;
    std::uint16_t section = 0;
    std::uint64_t value = 0;
};

struct ObjectRelocation {
    std::uint64_t offset;
    std::uint32_t type;
    std::uint32_t symbol;
    std::int64_t addend;
};

class Linker {
public:
    Linker(const Module& module, const CodeOutput& code, const std::vector<std::uint8_t>& object)
        : module_(module), code_(code), object_(object) {}

    bool run(const std::string& output, std::string& error) {
        if (!readObject()) return finishError(error);
        collectSymbols();
        keepReachable();
        findImports();
        if (!error_.empty()) return finishError(error);
        layout();
        relocateObject();
        relocateCode();
        if (!error_.empty()) return finishError(error);
        return write(output, error);
    }

private:
    bool finishError(std::string& error) {
        error = error_;
        return false;
    }

    bool readObject() {
        if (object_.size() < 64 || std::memcmp(object_.data(), "\x7F" "ELF", 4) != 0 ||
            object_[4] != 2 || readAt<std::uint16_t>(object_, 16) != 1 ||
            readAt<std::uint16_t>(object_, 18) != 62) {
            error_ = "native linker: the Kith runtime object is not a 64-bit x86 ELF object";
            return false;
        }
        const auto sectionOffset = readAt<std::uint64_t>(object_, 0x28);
        const auto count = readAt<std::uint16_t>(object_, 0x3C);
        const auto names = readAt<std::uint16_t>(object_, 0x3E);
        struct Header {
            std::uint32_t name, type;
            std::uint64_t flags, address, offset, size;
            std::uint32_t link, info;
            std::uint64_t align, entry;
        };
        std::vector<Header> headers(count);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t at = sectionOffset + i * 64;
            headers[i] = {readAt<std::uint32_t>(object_, at), readAt<std::uint32_t>(object_, at + 4),
                          readAt<std::uint64_t>(object_, at + 8), readAt<std::uint64_t>(object_, at + 16),
                          readAt<std::uint64_t>(object_, at + 24), readAt<std::uint64_t>(object_, at + 32),
                          readAt<std::uint32_t>(object_, at + 40), readAt<std::uint32_t>(object_, at + 44),
                          readAt<std::uint64_t>(object_, at + 48), readAt<std::uint64_t>(object_, at + 56)};
        }
        const auto nameOf = [&](std::uint32_t offset) {
            const std::size_t at = headers[names].offset + offset;
            return std::string(reinterpret_cast<const char*>(object_.data() + at));
        };
        sections_.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const Header& header = headers[i];
            Section& section = sections_[i];
            section.name = nameOf(header.name);
            section.align = header.align ? header.align : 1;
            section.size = header.size;
            const bool alloc = header.flags & 0x2;
            const bool skip = section.name.rfind(".eh_frame", 0) == 0 ||
                section.name.rfind(".note", 0) == 0;
            if (header.type == 2) {
                symbolTable_ = i;
                stringTable_ = header.link;
            }
            if (!alloc || skip) continue;
            section.kept = true;
            const bool nobits = header.type == 8;
            if (header.flags & 0x400) section.area = Area::Tls;
            else if (header.flags & 0x4) section.area = Area::Text;
            else if (header.flags & 0x1) section.area = nobits ? Area::Bss : Area::Data;
            else section.area = Area::ReadOnly;
            if (section.area == Area::Tls && !nobits) {
                error_ = "native linker: initialized thread-local data is not supported";
                return false;
            }
            if (!nobits)
                section.bytes.assign(object_.begin() + static_cast<long>(header.offset),
                                     object_.begin() + static_cast<long>(header.offset + header.size));
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (headers[i].type != 4) continue;
            const std::size_t target = headers[i].info;
            if (target >= sections_.size() || !sections_[target].kept) continue;
            std::vector<ObjectRelocation> list;
            for (std::uint64_t at = headers[i].offset; at < headers[i].offset + headers[i].size; at += 24) {
                const auto info = readAt<std::uint64_t>(object_, at + 8);
                list.push_back({readAt<std::uint64_t>(object_, at), static_cast<std::uint32_t>(info),
                                static_cast<std::uint32_t>(info >> 32), readAt<std::int64_t>(object_, at + 16)});
            }
            sections_[target].relocations = static_cast<int>(relocations_.size());
            relocations_.push_back(std::move(list));
        }
        if (symbolTable_ == 0) {
            error_ = "native linker: the runtime object has no symbol table";
            return false;
        }
        const Header& table = headers[symbolTable_];
        const Header& strings = headers[stringTable_];
        for (std::uint64_t at = table.offset; at < table.offset + table.size; at += 24) {
            Symbol symbol;
            const auto name = readAt<std::uint32_t>(object_, at);
            symbol.name = std::string(reinterpret_cast<const char*>(object_.data() + strings.offset + name));
            const auto info = object_[at + 4];
            symbol.bind = info >> 4;
            symbol.type = info & 0xF;
            symbol.section = readAt<std::uint16_t>(object_, at + 6);
            symbol.value = readAt<std::uint64_t>(object_, at + 8);
            symbols_.push_back(symbol);
        }
        return true;
    }

    void collectSymbols() {
        for (std::size_t i = 0; i < module_.symbols.size(); ++i) moduleIndex_[module_.symbols[i]] = static_cast<int>(i);
        for (const auto& [symbol, offset] : code_.functions) moduleFunctions_[symbol] = offset;
        for (std::size_t i = 0; i < module_.data.size(); ++i) moduleData_[module_.data[i].symbol] = static_cast<int>(i);
        for (std::size_t i = 0; i < symbols_.size(); ++i) {
            const Symbol& symbol = symbols_[i];
            if (symbol.bind == 0 || symbol.section == 0 || symbol.section >= 0xFF00) continue;
            if (!sections_[symbol.section].kept) continue;
            runtimeGlobals_[symbol.name] = static_cast<int>(i);
        }
    }

    int sectionOf(const Symbol& symbol) const {
        if (symbol.section != 0 && symbol.section < 0xFF00) return symbol.section;
        const auto global = runtimeGlobals_.find(symbol.name);
        if (global == runtimeGlobals_.end()) return -1;
        return symbols_[static_cast<std::size_t>(global->second)].section;
    }

    void keepReachable() {
        std::vector<bool> reached(sections_.size(), false);
        std::vector<int> work;
        const auto reach = [&](int section) {
            if (section <= 0 || static_cast<std::size_t>(section) >= sections_.size() ||
                reached[static_cast<std::size_t>(section)] || !sections_[static_cast<std::size_t>(section)].kept)
                return;
            reached[static_cast<std::size_t>(section)] = true;
            work.push_back(section);
        };
        const auto reachName = [&](const std::string& name) {
            const auto global = runtimeGlobals_.find(name);
            if (global != runtimeGlobals_.end()) reach(symbols_[static_cast<std::size_t>(global->second)].section);
        };
        reachName("main");
        for (const auto& relocation : code_.assembler.relocations)
            reachName(module_.symbols[static_cast<std::size_t>(relocation.symbol)]);
        while (!work.empty()) {
            const int section = work.back();
            work.pop_back();
            const int list = sections_[static_cast<std::size_t>(section)].relocations;
            if (list < 0) continue;
            for (const auto& relocation : relocations_[static_cast<std::size_t>(list)])
                reach(sectionOf(symbols_[relocation.symbol]));
        }
        for (std::size_t i = 0; i < sections_.size(); ++i)
            if (!reached[i]) sections_[i].kept = false;
        std::vector<std::string> unreachable;
        for (const auto& [name, index] : runtimeGlobals_)
            if (!sections_[symbols_[static_cast<std::size_t>(index)].section].kept) unreachable.push_back(name);
        for (const auto& name : unreachable) runtimeGlobals_.erase(name);
    }

    bool definedByModule(const std::string& name) const {
        const auto found = moduleIndex_.find(name);
        if (found == moduleIndex_.end()) return false;
        return moduleFunctions_.count(found->second) || moduleData_.count(found->second) ||
            found->second == code_.poolSymbol;
    }

    bool special(const std::string& name) const {
        return name == "__executable_start" || name == "_end" || name == "__ImageBase";
    }

    void addImport(const std::string& name) {
        if (importIndex_.count(name)) return;
        importIndex_[name] = static_cast<int>(imports_.size());
        imports_.push_back(name);
    }

    void findImports() {
        addImport("__libc_start_main");
        for (const auto& section : sections_) {
            if (!section.kept || section.relocations < 0) continue;
            for (const auto& relocation : relocations_[static_cast<std::size_t>(section.relocations)]) {
                const Symbol& symbol = symbols_[relocation.symbol];
                if (symbol.section != 0 || symbol.name.empty()) continue;
                if (definedByModule(symbol.name) || runtimeGlobals_.count(symbol.name) || special(symbol.name))
                    continue;
                addImport(symbol.name);
            }
        }
        for (const auto& relocation : code_.assembler.relocations) {
            const std::string& name = module_.symbols[static_cast<std::size_t>(relocation.symbol)];
            if (definedByModule(name) || runtimeGlobals_.count(name) || special(name)) continue;
            addImport(name);
        }
    }

    void place(std::vector<int>& list, Area area, std::uint64_t& cursor) {
        for (std::size_t i = 0; i < sections_.size(); ++i) {
            Section& section = sections_[i];
            if (!section.kept || section.area != area) continue;
            cursor = alignUp(cursor, section.align);
            section.address = cursor;
            cursor += section.size;
            list.push_back(static_cast<int>(i));
        }
    }

    void layout() {
        std::uint64_t phdrCount = 7;
        bool tls = false;
        for (const auto& section : sections_) tls = tls || (section.kept && section.area == Area::Tls);
        if (tls) ++phdrCount;
        phdrCount_ = phdrCount;
        std::uint64_t cursor = kBase + 64 + 56 * phdrCount;
        interpAddress_ = cursor;
        cursor += interp().size() + 1;
        buildDynamicStrings();
        cursor = alignUp(cursor, 8);
        hashAddress_ = cursor;
        cursor += 4 * (2 + 2 * (imports_.size() + 1));
        cursor = alignUp(cursor, 8);
        dynsymAddress_ = cursor;
        cursor += 24 * (imports_.size() + 1);
        dynstrAddress_ = cursor;
        cursor += dynstr_.size();
        cursor = alignUp(cursor, 8);
        relaAddress_ = cursor;
        cursor += 24 * imports_.size();
        place(readOnly_, Area::ReadOnly, cursor);
        for (std::size_t i = 0; i < module_.data.size(); ++i) {
            const DataItem& item = module_.data[i];
            if (item.writable) continue;
            cursor = alignUp(cursor, static_cast<std::uint64_t>(item.align));
            dataAddress_[item.symbol] = cursor;
            cursor += std::max<std::uint64_t>(item.size, item.bytes.size());
        }
        cursor = alignUp(cursor, 16);
        poolAddress_ = cursor;
        cursor += code_.pool.size();
        readOnlyEnd_ = cursor;

        cursor = alignUp(cursor, kPage);
        textStart_ = cursor;
        startAddress_ = cursor;
        cursor += 48;
        pltAddress_ = cursor;
        cursor += 8 * imports_.size();
        cursor = alignUp(cursor, 16);
        codeAddress_ = cursor;
        cursor += code_.assembler.code.size();
        place(text_, Area::Text, cursor);
        textEnd_ = cursor;

        cursor = alignUp(cursor, kPage);
        dataStart_ = cursor;
        dynamicAddress_ = cursor;
        cursor += 16 * 14;
        gotAddress_ = cursor;
        cursor += 8 * imports_.size();
        place(data_, Area::Data, cursor);
        for (std::size_t i = 0; i < module_.data.size(); ++i) {
            const DataItem& item = module_.data[i];
            if (!item.writable) continue;
            cursor = alignUp(cursor, static_cast<std::uint64_t>(item.align));
            dataAddress_[item.symbol] = cursor;
            cursor += std::max<std::uint64_t>(item.size, item.bytes.size());
        }
        cursor = alignUp(cursor, 16);
        localGotAddress_ = cursor;
        dataFileEnd_ = cursor;
        cursor += 8 * localGotCapacity();
        place(bss_, Area::Bss, cursor);
        std::uint64_t tlsCursor = 0;
        tlsAlign_ = 1;
        for (std::size_t i = 0; i < sections_.size(); ++i) {
            Section& section = sections_[i];
            if (!section.kept || section.area != Area::Tls) continue;
            tlsCursor = alignUp(tlsCursor, section.align);
            section.address = tlsCursor;
            tlsCursor += section.size;
            tlsAlign_ = std::max(tlsAlign_, section.align);
        }
        tlsSize_ = tlsCursor;
        dataEnd_ = cursor;
    }

    std::size_t localGotCapacity() {
        std::size_t count = 0;
        for (const auto& list : relocations_)
            for (const auto& relocation : list)
                if (relocation.type == 9 || relocation.type == 41 || relocation.type == 42) ++count;
        return count;
    }

    static std::string interp() { return "/lib64/ld-linux-x86-64.so.2"; }

    void buildDynamicStrings() {
        dynstr_.push_back(0);
        const auto add = [&](const std::string& text) {
            const auto offset = static_cast<std::uint32_t>(dynstr_.size());
            dynstr_.insert(dynstr_.end(), text.begin(), text.end());
            dynstr_.push_back(0);
            return offset;
        };
        libcName_ = add("libc.so.6");
        libmName_ = add("libm.so.6");
        for (const auto& name : imports_) importNames_.push_back(add(name));
    }

    std::uint64_t importAddress(const std::string& name) const {
        return pltAddress_ + 8 * static_cast<std::uint64_t>(importIndex_.at(name));
    }

    bool addressOf(const std::string& name, std::uint64_t& address) const {
        if (name == "__executable_start" || name == "__ImageBase") {
            address = kBase;
            return true;
        }
        if (name == "_end") {
            address = dataEnd_;
            return true;
        }
        const auto index = moduleIndex_.find(name);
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
        const auto global = runtimeGlobals_.find(name);
        if (global != runtimeGlobals_.end()) {
            const Symbol& symbol = symbols_[static_cast<std::size_t>(global->second)];
            address = sections_[symbol.section].address + symbol.value;
            return true;
        }
        if (importIndex_.count(name)) {
            address = importAddress(name);
            return true;
        }
        return false;
    }

    bool symbolAddress(const Symbol& symbol, std::uint64_t& address) const {
        if (symbol.section != 0 && symbol.section < 0xFF00) {
            address = sections_[symbol.section].address + symbol.value;
            return true;
        }
        if (symbol.section == 0xFFF1) {
            address = symbol.value;
            return true;
        }
        return addressOf(symbol.name, address);
    }

    std::uint64_t localGot(std::uint64_t value) {
        const auto found = localGotSlots_.find(value);
        if (found != localGotSlots_.end()) return found->second;
        const std::uint64_t slot = localGotAddress_ + 8 * localGotValues_.size();
        localGotValues_.push_back(value);
        localGotSlots_.emplace(value, slot);
        return slot;
    }

    void relocateObject() {
        for (auto& section : sections_) {
            if (!section.kept || section.relocations < 0) continue;
            for (const auto& relocation : relocations_[static_cast<std::size_t>(section.relocations)]) {
                const Symbol& symbol = symbols_[relocation.symbol];
                std::uint64_t target = 0;
                if (!symbolAddress(symbol, target)) {
                    error_ = "native linker: unknown symbol '" + symbol.name + "'";
                    return;
                }
                const std::uint64_t place = section.address + relocation.offset;
                const std::int64_t value = static_cast<std::int64_t>(target) + relocation.addend;
                switch (relocation.type) {
                    case 1:
                        writeAt<std::uint64_t>(section.bytes, relocation.offset, static_cast<std::uint64_t>(value));
                        break;
                    case 2:
                    case 4:
                        writeAt<std::int32_t>(section.bytes, relocation.offset,
                                              static_cast<std::int32_t>(value - static_cast<std::int64_t>(place)));
                        break;
                    case 9:
                    case 41:
                    case 42: {
                        std::uint64_t slot = 0;
                        if (symbol.section == 0 && importIndex_.count(symbol.name))
                            slot = gotAddress_ + 8 * static_cast<std::uint64_t>(importIndex_.at(symbol.name));
                        else
                            slot = localGot(target);
                        writeAt<std::int32_t>(section.bytes, relocation.offset,
                            static_cast<std::int32_t>(static_cast<std::int64_t>(slot) + relocation.addend -
                                                      static_cast<std::int64_t>(place)));
                        break;
                    }
                    case 10:
                    case 11:
                        writeAt<std::int32_t>(section.bytes, relocation.offset, static_cast<std::int32_t>(value));
                        break;
                    case 23: {
                        const std::int64_t end = static_cast<std::int64_t>(alignUp(tlsSize_, tlsAlign_));
                        writeAt<std::int32_t>(section.bytes, relocation.offset,
                                              static_cast<std::int32_t>(value - end));
                        break;
                    }
                    default:
                        error_ = "native linker: unsupported relocation type " + std::to_string(relocation.type) +
                            " in " + section.name;
                        return;
                }
            }
        }
    }

    void relocateCode() {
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
            if (relocation.absolute) {
                writeAt<std::uint64_t>(codeBytes_, relocation.offset, static_cast<std::uint64_t>(value));
            } else {
                writeAt<std::int32_t>(codeBytes_, relocation.offset,
                                      static_cast<std::int32_t>(value - static_cast<std::int64_t>(place)));
            }
        }
    }

    std::vector<std::uint8_t> startCode() {
        std::vector<std::uint8_t> bytes = {0x31, 0xED, 0x49, 0x89, 0xD1, 0x5E, 0x48, 0x89, 0xE2,
                                           0x48, 0x83, 0xE4, 0xF0, 0x50, 0x54, 0x45, 0x31, 0xC0,
                                           0x31, 0xC9, 0x48, 0x8D, 0x3D, 0, 0, 0, 0, 0xFF, 0x15,
                                           0, 0, 0, 0, 0xF4};
        std::uint64_t main = 0;
        addressOf("main", main);
        const std::uint64_t leaEnd = startAddress_ + 27;
        writeAt<std::int32_t>(bytes, 23, static_cast<std::int32_t>(static_cast<std::int64_t>(main) -
                                                                   static_cast<std::int64_t>(leaEnd)));
        const std::uint64_t slot = gotAddress_ + 8 * static_cast<std::uint64_t>(importIndex_.at("__libc_start_main"));
        const std::uint64_t callEnd = startAddress_ + 33;
        writeAt<std::int32_t>(bytes, 29, static_cast<std::int32_t>(static_cast<std::int64_t>(slot) -
                                                                   static_cast<std::int64_t>(callEnd)));
        return bytes;
    }

    static std::uint32_t elfHash(const std::string& name) {
        std::uint32_t hash = 0;
        for (const unsigned char c : name) {
            hash = (hash << 4) + c;
            const std::uint32_t high = hash & 0xF0000000u;
            if (high) hash ^= high >> 24;
            hash &= ~high;
        }
        return hash;
    }

    void put(std::vector<std::uint8_t>& file, std::uint64_t address, const std::vector<std::uint8_t>& bytes) {
        const std::uint64_t offset = address - kBase;
        if (file.size() < offset + bytes.size()) file.resize(offset + bytes.size());
        std::memcpy(file.data() + offset, bytes.data(), bytes.size());
    }

    bool write(const std::string& output, std::string& error) {
        std::vector<std::uint8_t> file(dataFileEnd_ - kBase + 8 * localGotValues_.size(), 0);
        std::vector<std::uint8_t> header;
        header.insert(header.end(), {0x7F, 'E', 'L', 'F', 2, 1, 1, 0});
        header.resize(16, 0);
        append<std::uint16_t>(header, 2);
        append<std::uint16_t>(header, 62);
        append<std::uint32_t>(header, 1);
        append<std::uint64_t>(header, startAddress_);
        append<std::uint64_t>(header, 64);
        append<std::uint64_t>(header, 0);
        append<std::uint32_t>(header, 0);
        append<std::uint16_t>(header, 64);
        append<std::uint16_t>(header, 56);
        append<std::uint16_t>(header, static_cast<std::uint16_t>(phdrCount_));
        append<std::uint16_t>(header, 64);
        append<std::uint16_t>(header, 0);
        append<std::uint16_t>(header, 0);
        const auto phdr = [&](std::uint32_t type, std::uint32_t flags, std::uint64_t address, std::uint64_t fileSize,
                              std::uint64_t memorySize, std::uint64_t align) {
            append<std::uint32_t>(header, type);
            append<std::uint32_t>(header, flags);
            append<std::uint64_t>(header, address - kBase);
            append<std::uint64_t>(header, address);
            append<std::uint64_t>(header, address);
            append<std::uint64_t>(header, fileSize);
            append<std::uint64_t>(header, memorySize);
            append<std::uint64_t>(header, align);
        };
        phdr(6, 4, kBase + 64, 56 * phdrCount_, 56 * phdrCount_, 8);
        phdr(3, 4, interpAddress_, interp().size() + 1, interp().size() + 1, 1);
        phdr(1, 4, kBase, readOnlyEnd_ - kBase, readOnlyEnd_ - kBase, kPage);
        phdr(1, 5, textStart_, textEnd_ - textStart_, textEnd_ - textStart_, kPage);
        const std::uint64_t dataFile = dataFileEnd_ + 8 * localGotValues_.size() - dataStart_;
        phdr(1, 6, dataStart_, dataFile, dataEnd_ - dataStart_, kPage);
        phdr(2, 6, dynamicAddress_, 16 * 14, 16 * 14, 8);
        if (tlsSize_ > 0) phdr(7, 4, dataStart_, 0, tlsSize_, tlsAlign_);
        append<std::uint32_t>(header, 0x6474E551);
        append<std::uint32_t>(header, 6);
        for (int i = 0; i < 5; ++i) append<std::uint64_t>(header, 0);
        append<std::uint64_t>(header, 16);
        put(file, kBase, header);
        const std::string interpreter = interp();
        std::vector<std::uint8_t> interpBytes(interpreter.begin(), interpreter.end());
        interpBytes.push_back(0);
        put(file, interpAddress_, interpBytes);

        const std::uint32_t symbolCount = static_cast<std::uint32_t>(imports_.size() + 1);
        const std::uint32_t buckets = std::max<std::uint32_t>(1, symbolCount);
        std::vector<std::uint32_t> bucket(buckets, 0);
        std::vector<std::uint32_t> chain(symbolCount, 0);
        for (std::uint32_t i = 1; i < symbolCount; ++i) {
            const std::uint32_t slot = elfHash(imports_[i - 1]) % buckets;
            chain[i] = bucket[slot];
            bucket[slot] = i;
        }
        std::vector<std::uint8_t> hash;
        append<std::uint32_t>(hash, buckets);
        append<std::uint32_t>(hash, symbolCount);
        for (const auto value : bucket) append<std::uint32_t>(hash, value);
        for (const auto value : chain) append<std::uint32_t>(hash, value);
        put(file, hashAddress_, hash);

        std::vector<std::uint8_t> dynsym(24, 0);
        for (std::size_t i = 0; i < imports_.size(); ++i) {
            append<std::uint32_t>(dynsym, importNames_[i]);
            dynsym.push_back(static_cast<std::uint8_t>((1 << 4) | 2));
            dynsym.push_back(0);
            append<std::uint16_t>(dynsym, 0);
            append<std::uint64_t>(dynsym, 0);
            append<std::uint64_t>(dynsym, 0);
        }
        put(file, dynsymAddress_, dynsym);
        put(file, dynstrAddress_, dynstr_);
        std::vector<std::uint8_t> rela;
        for (std::size_t i = 0; i < imports_.size(); ++i) {
            append<std::uint64_t>(rela, gotAddress_ + 8 * i);
            append<std::uint64_t>(rela, (static_cast<std::uint64_t>(i + 1) << 32) | 6);
            append<std::int64_t>(rela, 0);
        }
        put(file, relaAddress_, rela);
        for (const int index : readOnly_) put(file, sections_[static_cast<std::size_t>(index)].address,
                                              sections_[static_cast<std::size_t>(index)].bytes);
        for (const auto& item : module_.data)
            if (!item.writable && !item.bytes.empty()) put(file, dataAddress_.at(item.symbol), item.bytes);
        if (!code_.pool.empty()) put(file, poolAddress_, code_.pool);

        put(file, startAddress_, startCode());
        std::vector<std::uint8_t> plt;
        for (std::size_t i = 0; i < imports_.size(); ++i) {
            const std::uint64_t at = pltAddress_ + 8 * i;
            plt.push_back(0xFF);
            plt.push_back(0x25);
            append<std::int32_t>(plt, static_cast<std::int32_t>(static_cast<std::int64_t>(gotAddress_ + 8 * i) -
                                                                static_cast<std::int64_t>(at + 6)));
            plt.push_back(0xCC);
            plt.push_back(0xCC);
        }
        put(file, pltAddress_, plt);
        put(file, codeAddress_, codeBytes_);
        for (const int index : text_) put(file, sections_[static_cast<std::size_t>(index)].address,
                                          sections_[static_cast<std::size_t>(index)].bytes);

        std::vector<std::uint8_t> dynamic;
        const auto entry = [&](std::int64_t tag, std::uint64_t value) {
            append<std::int64_t>(dynamic, tag);
            append<std::uint64_t>(dynamic, value);
        };
        entry(1, libcName_);
        entry(1, libmName_);
        entry(4, hashAddress_);
        entry(5, dynstrAddress_);
        entry(6, dynsymAddress_);
        entry(10, dynstr_.size());
        entry(11, 24);
        entry(7, relaAddress_);
        entry(8, 24 * imports_.size());
        entry(9, 24);
        entry(30, 8);
        entry(0x6FFFFFFB, 1);
        entry(21, 0);
        entry(0, 0);
        put(file, dynamicAddress_, dynamic);
        for (const int index : data_) put(file, sections_[static_cast<std::size_t>(index)].address,
                                          sections_[static_cast<std::size_t>(index)].bytes);
        for (const auto& item : module_.data)
            if (item.writable && !item.bytes.empty()) put(file, dataAddress_.at(item.symbol), item.bytes);
        std::vector<std::uint8_t> got;
        for (const auto value : localGotValues_) append<std::uint64_t>(got, value);
        if (!got.empty()) put(file, localGotAddress_, got);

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
    std::vector<std::vector<ObjectRelocation>> relocations_;
    std::vector<Symbol> symbols_;
    std::size_t symbolTable_ = 0;
    std::size_t stringTable_ = 0;
    std::unordered_map<std::string, int> moduleIndex_;
    std::unordered_map<int, std::uint32_t> moduleFunctions_;
    std::unordered_map<int, int> moduleData_;
    std::unordered_map<std::string, int> runtimeGlobals_;
    std::vector<std::string> imports_;
    std::unordered_map<std::string, int> importIndex_;
    std::vector<std::uint32_t> importNames_;
    std::vector<std::uint8_t> dynstr_;
    std::uint32_t libcName_ = 0;
    std::uint32_t libmName_ = 0;
    std::unordered_map<int, std::uint64_t> dataAddress_;
    std::vector<int> readOnly_;
    std::vector<int> text_;
    std::vector<int> data_;
    std::vector<int> bss_;
    std::vector<std::uint8_t> codeBytes_;
    std::vector<std::uint64_t> localGotValues_;
    std::unordered_map<std::uint64_t, std::uint64_t> localGotSlots_;
    std::uint64_t phdrCount_ = 0;
    std::uint64_t interpAddress_ = 0;
    std::uint64_t hashAddress_ = 0;
    std::uint64_t dynsymAddress_ = 0;
    std::uint64_t dynstrAddress_ = 0;
    std::uint64_t relaAddress_ = 0;
    std::uint64_t poolAddress_ = 0;
    std::uint64_t readOnlyEnd_ = 0;
    std::uint64_t textStart_ = 0;
    std::uint64_t startAddress_ = 0;
    std::uint64_t pltAddress_ = 0;
    std::uint64_t codeAddress_ = 0;
    std::uint64_t textEnd_ = 0;
    std::uint64_t dataStart_ = 0;
    std::uint64_t dynamicAddress_ = 0;
    std::uint64_t gotAddress_ = 0;
    std::uint64_t localGotAddress_ = 0;
    std::uint64_t dataFileEnd_ = 0;
    std::uint64_t dataEnd_ = 0;
    std::uint64_t tlsSize_ = 0;
    std::uint64_t tlsAlign_ = 1;
    std::string error_;
};
}

bool linkElf(const Module& module, const CodeOutput& code, const std::vector<std::uint8_t>& runtime,
             const std::string& output, std::string& error) {
    return Linker(module, code, runtime).run(output, error);
}
}
