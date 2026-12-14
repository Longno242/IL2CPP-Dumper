#define _CRT_SECURE_NO_WARNINGS
#include "il2cpp_binary.h"
#include <algorithm>
#include <cstring>
#include <sstream>
#include <stdexcept>

namespace static_dump {
namespace {

enum Il2CppTypeEnum : uint8_t {
    IL2CPP_TYPE_END = 0x00,
    IL2CPP_TYPE_VOID = 0x01,
    IL2CPP_TYPE_BOOLEAN = 0x02,
    IL2CPP_TYPE_CHAR = 0x03,
    IL2CPP_TYPE_I1 = 0x04,
    IL2CPP_TYPE_U1 = 0x05,
    IL2CPP_TYPE_I2 = 0x06,
    IL2CPP_TYPE_U2 = 0x07,
    IL2CPP_TYPE_I4 = 0x08,
    IL2CPP_TYPE_U4 = 0x09,
    IL2CPP_TYPE_I8 = 0x0a,
    IL2CPP_TYPE_U8 = 0x0b,
    IL2CPP_TYPE_R4 = 0x0c,
    IL2CPP_TYPE_R8 = 0x0d,
    IL2CPP_TYPE_STRING = 0x0e,
    IL2CPP_TYPE_PTR = 0x0f,
    IL2CPP_TYPE_BYREF = 0x10,
    IL2CPP_TYPE_VALUETYPE = 0x11,
    IL2CPP_TYPE_CLASS = 0x12,
    IL2CPP_TYPE_VAR = 0x13,
    IL2CPP_TYPE_ARRAY = 0x14,
    IL2CPP_TYPE_GENERICINST = 0x15,
    IL2CPP_TYPE_TYPEDBYREF = 0x16,
    IL2CPP_TYPE_I = 0x18,
    IL2CPP_TYPE_U = 0x19,
    IL2CPP_TYPE_FNPTR = 0x1b,
    IL2CPP_TYPE_OBJECT = 0x1c,
    IL2CPP_TYPE_SZARRAY = 0x1d,
    IL2CPP_TYPE_MVAR = 0x1e,
};

const uint8_t kMscorlibFeature[] = {
    'm','s','c','o','r','l','i','b','.','d','l','l',0
};
const uint8_t kUnityCoreFeature[] = {
    'U','n','i','t','y','E','n','g','i','n','e','.','C','o','r','e','M','o','d','u','l','e','.','d','l','l',0
};

std::vector<size_t> FindPattern(const uint8_t* hay, size_t hayLen, const uint8_t* needle, size_t nlen) {
    std::vector<size_t> hits;
    if (nlen == 0 || hayLen < nlen) return hits;
    // memchr on the first byte skips most positions in a vectorised loop.
    const uint8_t first = needle[0];
    const uint8_t* p = hay;
    const uint8_t* const last = hay + (hayLen - nlen); // last valid start
    while (p <= last) {
        p = static_cast<const uint8_t*>(std::memchr(p, first, static_cast<size_t>(last - p) + 1));
        if (!p) break;
        if (std::memcmp(p, needle, nlen) == 0) hits.push_back(static_cast<size_t>(p - hay));
        ++p;
    }
    return hits;
}

} // namespace

static SearchSection MakeSearchSection(uint64_t imageBase, const PeSection& s) {
    SearchSection ss;
    ss.offset = s.PointerToRawData;
    ss.offsetEnd = s.PointerToRawData + s.SizeOfRawData;
    ss.address = imageBase + s.VirtualAddress;
    ss.addressEnd = imageBase + s.VirtualAddress + std::max(s.VirtualSize, s.SizeOfRawData);
    return ss;
}

Il2CppBinary::Il2CppBinary(std::vector<uint8_t> buf) : BinaryStream(std::move(buf)) {
    ParsePE();
}

void Il2CppBinary::ParsePE() {
    Seek(0);
    if (ReadU16() != 0x5A4D) throw std::runtime_error("not a PE file (missing MZ)");
    Seek(0x3C);
    const uint32_t lfanew = ReadU32();
    Seek(lfanew);
    if (ReadU32() != 0x00004550) throw std::runtime_error("not a PE file (missing PE signature)");

    const uint16_t machine = ReadU16();
    const uint16_t numberOfSections = ReadU16();
    TimeDateStamp = ReadU32();
    ReadU32(); // PointerToSymbolTable
    ReadU32(); // NumberOfSymbols
    const uint16_t sizeOfOptionalHeader = ReadU16();
    ReadU16(); // Characteristics

    const size_t optStart = Position;
    const uint16_t magic = ReadU16();
    Seek(optStart);
    if (magic == 0x10B) {
        Is32Bit = true;
        ReadU16(); // magic
        ReadU8(); ReadU8(); // linker version
        ReadU32(); ReadU32(); ReadU32(); // SizeOfCode / SizeOfInitializedData / SizeOfUninitializedData
        ReadU32(); // AddressOfEntryPoint
        ReadU32(); // BaseOfCode
        ReadU32(); // BaseOfData
        ImageBase = ReadU32();
        ReadU32(); ReadU32(); // SectionAlignment / FileAlignment
        ReadU16(); ReadU16(); ReadU16(); ReadU16(); ReadU16(); ReadU16();
        ReadU32(); // Win32VersionValue
        SizeOfImage = ReadU32();
    } else if (magic == 0x20B) {
        Is32Bit = false;
        ReadU16(); // magic
        ReadU8(); ReadU8();
        ReadU32(); ReadU32(); ReadU32();
        ReadU32(); // AddressOfEntryPoint
        ReadU32(); // BaseOfCode
        ImageBase = ReadU64();
        ReadU32(); ReadU32();
        ReadU16(); ReadU16(); ReadU16(); ReadU16(); ReadU16(); ReadU16();
        ReadU32();
        SizeOfImage = ReadU32();
    } else {
        throw std::runtime_error("unsupported PE optional header");
    }
    (void)machine;

    Seek(optStart + sizeOfOptionalHeader);
    sections.clear();
    sections.reserve(numberOfSections);
    execSecs.clear();
    dataSecs.clear();
    for (uint16_t i = 0; i < numberOfSections; ++i) {
        PeSection s;
        auto nameBytes = ReadBytes(8);
        std::memcpy(s.name, nameBytes.data(), 8);
        s.name[8] = 0;
        s.VirtualSize = ReadU32();
        s.VirtualAddress = ReadU32();
        s.SizeOfRawData = ReadU32();
        s.PointerToRawData = ReadU32();
        ReadU32(); // relocs
        ReadU32(); // linenumbers
        ReadU16(); ReadU16();
        s.Characteristics = ReadU32();
        sections.push_back(s);

        if (s.SizeOfRawData == 0 || s.PointerToRawData == 0) continue;
        SearchSection ss = MakeSearchSection(ImageBase, s);
        const uint32_t c = s.Characteristics;
        const bool executable = (c & 0x20000000u) != 0;
        const bool readable = (c & 0x40000000u) != 0;
        if (executable) {
            execSecs.push_back(ss);
        } else if (readable || (c & 0x00000040u) != 0) {
            dataSecs.push_back(ss);
        }
    }

    if (dataSecs.empty() || execSecs.empty()) {
        for (const auto& s : sections) {
            if (s.SizeOfRawData == 0 || s.PointerToRawData == 0) continue;
            SearchSection ss = MakeSearchSection(ImageBase, s);
            const bool executable = (s.Characteristics & 0x20000000u) != 0;
            if (executable) {
                if (execSecs.empty()) execSecs.push_back(ss);
            } else {
                bool already = false;
                for (const auto& d : dataSecs) {
                    if (d.offset == ss.offset) { already = true; break; }
                }
                if (!already) dataSecs.push_back(ss);
            }
        }
    }
}

uint64_t Il2CppBinary::MapVATR(uint64_t absAddr) const {
    if (absAddr < ImageBase) return 0;
    const uint64_t rva = absAddr - ImageBase;
    for (const auto& s : sections) {
        if (rva >= s.VirtualAddress && rva < static_cast<uint64_t>(s.VirtualAddress) + std::max(s.VirtualSize, s.SizeOfRawData)) {
            const uint64_t delta = rva - s.VirtualAddress;
            // Zero-filled tail (virtual size > raw size) has no file backing.
            if (s.PointerToRawData == 0 || delta >= s.SizeOfRawData) return 0;
            const uint64_t off = delta + s.PointerToRawData;
            return off < data.size() ? off : 0;
        }
    }
    return 0;
}

uint64_t Il2CppBinary::GetRVA(uint64_t pointer) const {
    if (pointer < ImageBase) return pointer;
    return pointer - ImageBase;
}

bool Il2CppBinary::InExecVa(uint64_t va) const {
    for (const auto& s : execSecs) if (va >= s.address && va < s.addressEnd) return true;
    return false;
}

bool Il2CppBinary::InDataVa(uint64_t va) const {
    for (const auto& s : dataSecs) if (va >= s.address && va < s.addressEnd) return true;
    return false;
}

bool Il2CppBinary::InMappedVa(uint64_t va) const {
    if (InDataVa(va) || InExecVa(va)) return true;
    for (const auto& s : sections) {
        if (s.SizeOfRawData == 0) continue;
        const uint64_t a = ImageBase + s.VirtualAddress;
        const uint64_t e = a + std::max(s.VirtualSize, s.SizeOfRawData);
        if (va >= a && va < e) return true;
    }
    return false;
}

bool Il2CppBinary::CheckPointerRangeExecVa(const std::vector<uint64_t>& ptrs) const {
    for (auto p : ptrs) if (p && !InExecVa(p)) return false;
    return true;
}

bool Il2CppBinary::CheckPointerRangeDataVa(const std::vector<uint64_t>& ptrs) const {
    for (auto p : ptrs) if (p && !InDataVa(p)) return false;
    return true;
}

bool Il2CppBinary::CheckPointerRangeMappedVa(const std::vector<uint64_t>& ptrs) const {
    size_t ok = 0, total = 0;
    for (auto p : ptrs) {
        if (!p) continue;
        ++total;
        if (InMappedVa(p)) ++ok;
    }
    if (total == 0) return false;
    return ok * 2 >= total;
}

bool Il2CppBinary::CheckPointerRangeDataRa(uint64_t fileOff) const {
    for (const auto& s : dataSecs) {
        if (fileOff >= s.offset && fileOff < s.offsetEnd) return true;
    }
    for (const auto& s : sections) {
        if (s.SizeOfRawData == 0) continue;
        if (fileOff >= s.PointerToRawData && fileOff < s.PointerToRawData + s.SizeOfRawData) return true;
    }
    return false;
}

std::vector<SearchSection> Il2CppBinary::SearchableSections() const {
    std::vector<SearchSection> out = dataSecs;
    for (const auto& s : execSecs) {
        bool already = false;
        for (const auto& d : out) {
            if (d.offset == s.offset) { already = true; break; }
        }
        if (!already) out.push_back(s);
    }
    if (!out.empty()) return out;
    for (const auto& s : sections) {
        if (s.SizeOfRawData == 0 || s.PointerToRawData == 0) continue;
        out.push_back(MakeSearchSection(ImageBase, s));
    }
    return out;
}

// One pass over the searchable sections builds a sorted (value -> address) table of every
// pointer-sized word that points inside the image. Each FindReferences() call is then a
// binary search instead of a full scan of the (often 100MB+) binary.
void Il2CppBinary::BuildReferenceIndex() const {
    if (refIndexBuilt_) return;
    refIndexBuilt_ = true;
    refIndex_.clear();

    const size_t step = PointerSize();
    const uint64_t lo = ImageBase;
    const uint64_t hi = ImageBase + static_cast<uint64_t>(SizeOfImage);
    if (hi <= lo || hi - lo > 0xFFFFFFFFull) return; // RVAs must fit in 32 bits

    for (const auto& sec : SearchableSections()) {
        if (sec.offsetEnd <= sec.offset) continue;
        const uint64_t end = std::min(sec.offsetEnd, static_cast<uint64_t>(data.size()));
        for (uint64_t off = sec.offset; off + step <= end; off += step) {
            uint64_t val = 0;
            if (Is32Bit) {
                uint32_t v;
                std::memcpy(&v, data.data() + off, 4);
                val = v;
            } else {
                std::memcpy(&val, data.data() + off, 8);
            }
            if (val < lo || val >= hi) continue;
            const uint64_t addr = sec.address + (off - sec.offset);
            if (addr < lo || addr >= hi) continue;
            refIndex_.push_back({static_cast<uint32_t>(val - lo), static_cast<uint32_t>(addr - lo)});
        }
    }
    std::sort(refIndex_.begin(), refIndex_.end(), [](const RefEntry& a, const RefEntry& b) {
        return a.value != b.value ? a.value < b.value : a.addr < b.addr;
    });
}

std::vector<uint64_t> Il2CppBinary::FindReferences(uint64_t va) const {
    std::vector<uint64_t> refs;
    if (va < ImageBase || va - ImageBase >= SizeOfImage) return refs;
    BuildReferenceIndex();

    const uint32_t key = static_cast<uint32_t>(va - ImageBase);
    auto it = std::lower_bound(refIndex_.begin(), refIndex_.end(), key,
                               [](const RefEntry& e, uint32_t k) { return e.value < k; });
    for (; it != refIndex_.end() && it->value == key; ++it) {
        refs.push_back(ImageBase + static_cast<uint64_t>(it->addr));
    }
    return refs;
}

uint64_t Il2CppBinary::FindCodeRegistrationOld(int methodCount) {
    const size_t step = PointerSize();
    for (const auto& section : SearchableSections()) {
        for (uint64_t addr = section.offset; addr + step <= section.offsetEnd; addr += step) {
            Position = static_cast<size_t>(addr);
            try {
                if (ReadIntPtr() != methodCount) continue;
                const uint64_t pointer = MapVATR(ReadUIntPtr());
                if (!CheckPointerRangeDataRa(pointer)) continue;
                Position = static_cast<size_t>(pointer);
                std::vector<uint64_t> pointers;
                pointers.reserve(methodCount);
                for (int i = 0; i < methodCount; ++i) pointers.push_back(ReadUIntPtr());
                if (CheckPointerRangeExecVa(pointers) || CheckPointerRangeMappedVa(pointers)) {
                    return addr - section.offset + section.address;
                }
            } catch (...) {
            }
            Position = static_cast<size_t>(addr + step);
        }
    }
    return 0;
}

uint64_t Il2CppBinary::FindCodeRegistration2019(const std::vector<SearchSection>& secs, int imageCount, double ver,
                                                 const uint8_t* feature, size_t featureLen) {
    for (const auto& sec : secs) {
        if (sec.offsetEnd <= sec.offset) continue;
        const size_t len = static_cast<size_t>(sec.offsetEnd - sec.offset);
        if (sec.offset + len > data.size()) continue;
        auto hits = FindPattern(data.data() + sec.offset, len, feature, featureLen);
        for (size_t index : hits) {
            const uint64_t dllva = sec.address + index;
            for (uint64_t refva : FindReferences(dllva)) {
                for (uint64_t refva2 : FindReferences(refva)) {
                    for (int i = imageCount - 1; i >= 0; --i) {
                        const uint64_t maybeModules = refva2 - static_cast<uint64_t>(i) * PointerSize();
                        for (uint64_t refva3 : FindReferences(maybeModules)) {
                            std::vector<int> backs;
                            if (ver >= 35.0) backs = {16, 15, 14};
                            else if (ver >= 29.0) backs = {14, 15, 13, 16};
                            else if (ver >= 27.0) backs = {13, 14, 12, 15};
                            else backs = {13, 14, 12, 15, 16, 11};
                            for (int back : backs) {
                                try {
                                    Position = static_cast<size_t>(MapVATR(refva3 - PointerSize()));
                                    if (ReadIntPtr() != imageCount) continue;
                                    const uint64_t candidate = refva3 - PointerSize() * static_cast<uint64_t>(back);
                                    if (MapVATR(candidate) == 0) continue;
                                    return candidate;
                                } catch (...) {
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return 0;
}

uint64_t Il2CppBinary::FindCodeRegistration2019Any(const Metadata& meta, const std::vector<SearchSection>& secs, bool& pointerInExec) {
    pointerInExec = false;
    const int imageCount = static_cast<int>(meta.images.size());
    if (imageCount <= 0) return 0;

    struct Feat { const uint8_t* bytes; size_t len; };
    std::vector<Feat> features;
    features.push_back({kMscorlibFeature, sizeof(kMscorlibFeature)});
    features.push_back({kUnityCoreFeature, sizeof(kUnityCoreFeature)});

    std::vector<std::string> nameBlobs;
    for (size_t i = 0; i < meta.images.size() && i < 8; ++i) {
        std::string n = meta.GetString(meta.images[i].nameIndex);
        if (n.empty()) continue;
        n.push_back('\0');
        nameBlobs.push_back(std::move(n));
    }
    for (const auto& n : nameBlobs) {
        features.push_back({reinterpret_cast<const uint8_t*>(n.data()), n.size()});
    }

    auto trySecs = [&](const std::vector<SearchSection>& set, bool inExec) -> uint64_t {
        for (const auto& f : features) {
            uint64_t cr = FindCodeRegistration2019(set, imageCount, Version, f.bytes, f.len);
            if (cr) {
                pointerInExec = inExec;
                return cr;
            }
        }
        return 0;
    };

    uint64_t cr = trySecs(secs, false);
    if (cr) return cr;
    cr = trySecs(execSecs, true);
    if (cr) return cr;
    return trySecs(SearchableSections(), false);
}

uint64_t Il2CppBinary::FindMetadataRegistrationOld(int typeDefinitionsCount, long usagesCount) {
    const size_t step = PointerSize();
    for (const auto& section : SearchableSections()) {
        if (section.offsetEnd <= section.offset + step) continue;
        const uint64_t end = std::min(section.offsetEnd, static_cast<uint64_t>(data.size())) - step;
        for (uint64_t addr = section.offset; addr < end; addr += step) {
            Position = static_cast<size_t>(addr);
            try {
                if (ReadIntPtr() != typeDefinitionsCount) continue;
                Position += PointerSize() * 2;
                const uint64_t pointer = MapVATR(ReadUIntPtr());
                if (!CheckPointerRangeDataRa(pointer)) continue;
                Position = static_cast<size_t>(pointer);
                std::vector<uint64_t> pointers;
                pointers.reserve(static_cast<size_t>(usagesCount));
                for (long i = 0; i < usagesCount; ++i) pointers.push_back(ReadUIntPtr());
                bool ok = true;
                for (auto p : pointers) {
                    if (p && InExecVa(p)) { ok = false; break; }
                }
                if (ok) return addr - PointerSize() * 12 - section.offset + section.address;
            } catch (...) {
            }
        }
    }
    return 0;
}

uint64_t Il2CppBinary::FindMetadataRegistrationV21(int typeDefinitionsCount, bool pointerInExec) {
    const size_t step = PointerSize();
    for (const auto& section : SearchableSections()) {
        if (section.offsetEnd <= section.offset + step) continue;
        const uint64_t end = std::min(section.offsetEnd, static_cast<uint64_t>(data.size())) - step;
        for (uint64_t addr = section.offset; addr < end; addr += step) {
            Position = static_cast<size_t>(addr);
            try {
                if (ReadIntPtr() != typeDefinitionsCount) continue;
                Position += PointerSize();
                if (ReadIntPtr() != typeDefinitionsCount) continue;
                const uint64_t pointer = MapVATR(ReadUIntPtr());
                if (!CheckPointerRangeDataRa(pointer)) continue;
                Position = static_cast<size_t>(pointer);
                std::vector<uint64_t> pointers;
                pointers.reserve(typeDefinitionsCount);
                for (int i = 0; i < typeDefinitionsCount; ++i) pointers.push_back(ReadUIntPtr());
                bool flag = pointerInExec ? CheckPointerRangeExecVa(pointers) : CheckPointerRangeDataVa(pointers);
                if (!flag) flag = CheckPointerRangeMappedVa(pointers);
                if (flag) return addr - PointerSize() * 10 - section.offset + section.address;
            } catch (...) {
            }
        }
    }
    return 0;
}

uint64_t Il2CppBinary::FindCodeRegistration(const Metadata& meta, bool& pointerInExec) {
    pointerInExec = false;
    if (Version >= 24.2) {
        return FindCodeRegistration2019Any(meta, dataSecs, pointerInExec);
    }
    return FindCodeRegistrationOld(static_cast<int>(meta.methodDefs.size()));
}

uint64_t Il2CppBinary::FindMetadataRegistration(const Metadata& meta, bool pointerInExec) {
    if (Version < 19.0) return 0;
    if (Version >= 27.0) {
        return FindMetadataRegistrationV21(static_cast<int>(meta.typeDefs.size()), pointerInExec);
    }
    long usages = meta.metadataUsagesCount > 0 ? meta.metadataUsagesCount : 1;
    return FindMetadataRegistrationOld(static_cast<int>(meta.typeDefs.size()), usages);
}

Il2CppBinary::CodeReg Il2CppBinary::ReadCodeRegistration(uint64_t va) {
    CodeReg r;
    Position = static_cast<size_t>(MapVATR(va));
    if (Version <= 24.1) {
        r.methodPointersCount = static_cast<uint64_t>(ReadIntPtr());
        r.methodPointers = ReadUIntPtr();
    }
    if (Version <= 21.0) {
        ReadIntPtr(); ReadUIntPtr(); // delegateWrappersFromNativeToManaged
    }
    if (Version >= 22.0) {
        r.reversePInvokeWrapperCount = static_cast<uint64_t>(ReadIntPtr());
        ReadUIntPtr(); // reversePInvokeWrappers
    }
    if (Version <= 22.0) {
        ReadIntPtr(); ReadUIntPtr(); // managedToNative
        ReadIntPtr(); ReadUIntPtr(); // marshalingFunctions
        if (Version >= 21.0) {
            ReadIntPtr(); ReadUIntPtr(); // ccw
        }
    }
    r.genericMethodPointersCount = static_cast<uint64_t>(ReadIntPtr());
    r.genericMethodPointers = ReadUIntPtr();
    if ((Version >= 24.5 && Version <= 24.5) || Version >= 27.1) {
        ReadUIntPtr(); // genericAdjustorThunks
    }
    r.invokerPointersCount = static_cast<uint64_t>(ReadIntPtr());
    r.invokerPointers = ReadUIntPtr();
    if (Version <= 24.5) {
        r.customAttributeCount = static_cast<uint64_t>(ReadIntPtr());
        r.customAttributeGenerators = ReadUIntPtr();
    }
    if (Version >= 21.0 && Version <= 22.0) {
        ReadIntPtr(); ReadUIntPtr(); // guids
    }
    if (Version >= 22.0) {
        r.unresolvedVirtualCallCount = static_cast<uint64_t>(ReadIntPtr());
        ReadUIntPtr(); // unresolvedVirtualCallPointers
        if (Version >= 29.1) {
            ReadUIntPtr(); // unresolvedInstance
            ReadUIntPtr(); // unresolvedStatic
        }
    }
    if (Version >= 23.0) {
        r.interopDataCount = static_cast<uint64_t>(ReadIntPtr());
        ReadUIntPtr();
    }
    if (Version >= 24.3) {
        ReadIntPtr(); ReadUIntPtr(); // windowsRuntimeFactory
    }
    if (Version >= 24.2) {
        r.codeGenModulesCount = static_cast<uint64_t>(ReadIntPtr());
        r.codeGenModules = ReadUIntPtr();
    }
    return r;
}

Il2CppBinary::MetaReg Il2CppBinary::ReadMetadataRegistration(uint64_t va) {
    MetaReg r;
    Position = static_cast<size_t>(MapVATR(va));
    r.genericClassesCount = ReadIntPtr();
    r.genericClasses = ReadUIntPtr();
    r.genericInstsCount = ReadIntPtr();
    r.genericInsts = ReadUIntPtr();
    r.genericMethodTableCount = ReadIntPtr();
    r.genericMethodTable = ReadUIntPtr();
    r.typesCount = ReadIntPtr();
    r.types = ReadUIntPtr();
    r.methodSpecsCount = ReadIntPtr();
    r.methodSpecs = ReadUIntPtr();
    if (Version <= 16.0) {
        ReadIntPtr(); ReadUIntPtr(); // methodReferences
    }
    r.fieldOffsetsCount = ReadIntPtr();
    r.fieldOffsets = ReadUIntPtr();
    r.typeDefinitionsSizesCount = ReadIntPtr();
    r.typeDefinitionsSizes = ReadUIntPtr();
    if (Version >= 19.0) {
        r.metadataUsagesCount = static_cast<uint64_t>(ReadIntPtr());
        r.metadataUsages = ReadUIntPtr();
    }
    return r;
}

bool Il2CppBinary::PlusSearch(Metadata& meta) {
    last_error_.clear();
    Version = meta.version;
    bool pointerInExec = false;
    uint64_t codeRegistration = FindCodeRegistration(meta, pointerInExec);
    if (codeRegistration == 0) {
        last_error_ = "CodeRegistration not found in binary (section layout or Unity version may be unsupported)";
        return false;
    }
    uint64_t metadataRegistration = FindMetadataRegistration(meta, pointerInExec);
    if (Version >= 19.0 && metadataRegistration == 0) {
        last_error_ = "MetadataRegistration not found in binary (try runtime DLL if tables are only filled at runtime)";
        return false;
    }
    if (!InitRegistrations(codeRegistration, metadataRegistration, meta)) {
        last_error_ = "registrations located but type/method tables are empty or invalid";
        return false;
    }
    return true;
}

bool Il2CppBinary::InitRegistrations(uint64_t codeRegistration, uint64_t metadataRegistration, Metadata& meta) {
    const uint64_t limit = 0x50000;
    auto bump = [&](double newVer, uint64_t adjustPtrs) {
        Version = newVer;
        meta.version = newVer;
        codeRegistration -= PointerSize() * adjustPtrs;
    };

    CodeReg cr = ReadCodeRegistration(codeRegistration);
    if (Version == 31.0) {
        if (cr.genericMethodPointersCount > limit) {
            codeRegistration -= PointerSize() * 2;
            cr = ReadCodeRegistration(codeRegistration);
        } else {
            Version = 29.0;
            meta.version = 29.0;
            cr = ReadCodeRegistration(codeRegistration);
        }
    }
    if (Version == 29.0 && cr.genericMethodPointersCount > limit) {
        bump(29.1, 2);
        cr = ReadCodeRegistration(codeRegistration);
    }
    if (Version == 27.0 && (cr.reversePInvokeWrapperCount > limit || cr.invokerPointersCount > limit)) {
        bump(27.1, 1);
        cr = ReadCodeRegistration(codeRegistration);
    }
    if (Version == 24.4 && cr.invokerPointersCount > limit) {
        bump(24.5, 0);
        // adjust address: Il2CppDumper subtracts then re-reads; approximate
        codeRegistration -= PointerSize() * 2;
        cr = ReadCodeRegistration(codeRegistration);
    }
    if (Version == 24.2 && cr.codeGenModules == 0) {
        bump(24.3, 2);
        cr = ReadCodeRegistration(codeRegistration);
    }

    MetaReg mr = ReadMetadataRegistration(metadataRegistration);

    // A table of `count` elements of `elemSize` bytes cannot be larger than the file itself.
    auto saneCount = [&](uint64_t count, uint64_t elemSize) {
        return count <= data.size() / (elemSize ? elemSize : 1);
    };
    const uint64_t ptrSize = PointerSize();

    methodPointers.clear();
    moduleMethodPointers.clear();
    if (Version <= 24.1) {
        const auto off = MapVATR(cr.methodPointers);
        if (off && saneCount(cr.methodPointersCount, ptrSize)) {
            Position = static_cast<size_t>(off);
            methodPointers.resize(static_cast<size_t>(cr.methodPointersCount));
            for (auto& p : methodPointers) p = ReadUIntPtr();
        }
    } else if (cr.codeGenModules && cr.codeGenModulesCount &&
               saneCount(cr.codeGenModulesCount, ptrSize)) {
        const auto modsOff = MapVATR(cr.codeGenModules);
        if (modsOff) {
            Position = static_cast<size_t>(modsOff);
            std::vector<uint64_t> modPtrs(static_cast<size_t>(cr.codeGenModulesCount));
            for (auto& p : modPtrs) p = ReadUIntPtr();
            for (uint64_t mp : modPtrs) {
                const uint64_t modOff = MapVATR(mp);
                if (!modOff) continue;
                Position = static_cast<size_t>(modOff);
                const uint64_t moduleNamePtr = ReadUIntPtr();
                const int64_t methodPointerCount = ReadIntPtr();
                const uint64_t methodPointersPtr = ReadUIntPtr();
                const uint64_t nameOff = MapVATR(moduleNamePtr);
                if (!nameOff) continue;
                // skip adjustor/invoker/etc. - only need name + pointers
                std::string moduleName = ReadStringToNull(static_cast<size_t>(nameOff));
                std::vector<uint64_t> ptrs;
                if (methodPointerCount > 0 && methodPointersPtr &&
                    saneCount(static_cast<uint64_t>(methodPointerCount), ptrSize)) {
                    const uint64_t mpOff = MapVATR(methodPointersPtr);
                    if (mpOff) {
                        try {
                            Position = static_cast<size_t>(mpOff);
                            ptrs.resize(static_cast<size_t>(methodPointerCount));
                            for (auto& p : ptrs) p = ReadUIntPtr();
                        } catch (const std::exception&) {
                            ptrs.assign(static_cast<size_t>(methodPointerCount), 0);
                        }
                    }
                }
                moduleMethodPointers.emplace(std::move(moduleName), std::move(ptrs));
            }
        }
    }

    types.clear();
    typeIndexByKey.clear();
    byvalToTypeDef.clear();
    if (mr.types && mr.typesCount > 0 && saneCount(static_cast<uint64_t>(mr.typesCount), ptrSize)) {
        const uint64_t typesOff = MapVATR(mr.types);
        if (typesOff) {
            Position = static_cast<size_t>(typesOff);
            std::vector<uint64_t> typePtrs(static_cast<size_t>(mr.typesCount));
            for (auto& p : typePtrs) p = ReadUIntPtr();
            types.reserve(typePtrs.size());
            for (uint64_t tp : typePtrs) {
                types.push_back(ReadTypeAt(MapVATR(tp)));
            }
            for (size_t i = 0; i < types.size(); ++i) {
                typeIndexByKey.emplace(std::make_pair(types[i].datapoint, types[i].bits),
                                       static_cast<int32_t>(i));
            }
        }
    }
    for (size_t i = 0; i < meta.typeDefs.size(); ++i) {
        byvalToTypeDef.emplace(meta.typeDefs[i].byvalTypeIndex, static_cast<int32_t>(i));
    }

    fieldOffsetsFlat.clear();
    fieldOffsetPointers.clear();
    fieldOffsetsArePointers = Version > 21.0;
    if (mr.fieldOffsets && mr.fieldOffsetsCount > 0) {
        const uint64_t elem = fieldOffsetsArePointers ? ptrSize : 4;
        const uint64_t foOff = MapVATR(mr.fieldOffsets);
        if (foOff && saneCount(static_cast<uint64_t>(mr.fieldOffsetsCount), elem)) {
            Position = static_cast<size_t>(foOff);
            if (!fieldOffsetsArePointers) {
                fieldOffsetsFlat.resize(static_cast<size_t>(mr.fieldOffsetsCount));
                for (auto& v : fieldOffsetsFlat) v = ReadU32();
            } else {
                fieldOffsetPointers.resize(static_cast<size_t>(mr.fieldOffsetsCount));
                for (auto& p : fieldOffsetPointers) p = ReadUIntPtr();
            }
        }
    }

    meta.version = Version;
    return !types.empty() || !methodPointers.empty() || !moduleMethodPointers.empty();
}

Il2CppTypeData Il2CppBinary::ReadTypeAt(uint64_t fileOff) const {
    Il2CppTypeData t;
    if (fileOff == 0) return t; // unmapped pointer
    if (fileOff + (Is32Bit ? 8u : 12u) > data.size()) return t;
    if (Is32Bit) {
        uint32_t dp;
        std::memcpy(&dp, data.data() + fileOff, 4);
        t.datapoint = dp;
        std::memcpy(&t.bits, data.data() + fileOff + 4, 4);
    } else {
        std::memcpy(&t.datapoint, data.data() + fileOff, 8);
        std::memcpy(&t.bits, data.data() + fileOff + 8, 4);
    }
    t.attrs = t.bits & 0xffff;
    t.type = static_cast<uint8_t>((t.bits >> 16) & 0xff);
    if (Version >= 27.2) {
        t.byref = (t.bits >> 29) & 1;
    } else {
        t.byref = (t.bits >> 30) & 1;
    }
    return t;
}

uint64_t Il2CppBinary::GetMethodPointer(const std::string& imageName, const MethodDef& method) const {
    if (Version >= 24.2) {
        auto it = moduleMethodPointers.find(imageName);
        if (it == moduleMethodPointers.end()) return 0;
        const uint32_t idx = (method.token & 0x00FFFFFFu);
        if (idx == 0 || idx > it->second.size()) return 0;
        return it->second[idx - 1];
    }
    if (method.methodIndex >= 0 && static_cast<size_t>(method.methodIndex) < methodPointers.size()) {
        return methodPointers[static_cast<size_t>(method.methodIndex)];
    }
    return 0;
}

uint64_t Il2CppBinary::GetMethodRVA(const std::string& imageName, const MethodDef& method) const {
    const uint64_t ptr = GetMethodPointer(imageName, method);
    return ptr ? GetRVA(ptr) : 0;
}

int32_t Il2CppBinary::GetFieldOffset(int typeDefIndex, int fieldIndexInType, const Metadata& meta) const {
    if (typeDefIndex < 0 || typeDefIndex >= static_cast<int>(meta.typeDefs.size())) return -1;
    const auto& td = meta.typeDefs[static_cast<size_t>(typeDefIndex)];
    const int globalField = td.fieldStart + fieldIndexInType;
    if (!fieldOffsetsArePointers) {
        if (globalField < 0 || globalField >= static_cast<int>(fieldOffsetsFlat.size())) return -1;
        return static_cast<int32_t>(fieldOffsetsFlat[static_cast<size_t>(globalField)]);
    }
    if (typeDefIndex >= static_cast<int>(fieldOffsetPointers.size())) return -1;
    const uint64_t ptr = fieldOffsetPointers[static_cast<size_t>(typeDefIndex)];
    if (!ptr) return -1;
    const uint64_t off = MapVATR(ptr);
    if (off == 0) return -1;
    if (fieldIndexInType < 0) return -1;
    if (off + static_cast<uint64_t>(fieldIndexInType + 1) * 4 > data.size()) return -1;
    int32_t value = 0;
    std::memcpy(&value, data.data() + off + static_cast<size_t>(fieldIndexInType) * 4, 4);
    return value;
}

std::string Il2CppBinary::GetTypeName(int32_t typeIndex, const Metadata& meta, int depth) const {
    if (depth > 8) return "?";
    if (typeIndex < 0 || typeIndex >= static_cast<int32_t>(types.size())) return "Unknown";
    const auto& t = types[static_cast<size_t>(typeIndex)];
    auto wrapByref = [&](std::string s) {
        if (t.byref) s += "&";
        return s;
    };
    switch (t.type) {
        case IL2CPP_TYPE_VOID: return wrapByref("System.Void");
        case IL2CPP_TYPE_BOOLEAN: return wrapByref("System.Boolean");
        case IL2CPP_TYPE_CHAR: return wrapByref("System.Char");
        case IL2CPP_TYPE_I1: return wrapByref("System.SByte");
        case IL2CPP_TYPE_U1: return wrapByref("System.Byte");
        case IL2CPP_TYPE_I2: return wrapByref("System.Int16");
        case IL2CPP_TYPE_U2: return wrapByref("System.UInt16");
        case IL2CPP_TYPE_I4: return wrapByref("System.Int32");
        case IL2CPP_TYPE_U4: return wrapByref("System.UInt32");
        case IL2CPP_TYPE_I8: return wrapByref("System.Int64");
        case IL2CPP_TYPE_U8: return wrapByref("System.UInt64");
        case IL2CPP_TYPE_R4: return wrapByref("System.Single");
        case IL2CPP_TYPE_R8: return wrapByref("System.Double");
        case IL2CPP_TYPE_STRING: return wrapByref("System.String");
        case IL2CPP_TYPE_OBJECT: return wrapByref("System.Object");
        case IL2CPP_TYPE_TYPEDBYREF: return wrapByref("System.TypedReference");
        case IL2CPP_TYPE_I: return wrapByref("System.IntPtr");
        case IL2CPP_TYPE_U: return wrapByref("System.UIntPtr");
        case IL2CPP_TYPE_CLASS:
        case IL2CPP_TYPE_VALUETYPE: {
            auto nameFromTd = [&](const TypeDef& td) {
                const std::string ns = meta.GetString(td.namespaceIndex);
                std::string name = meta.GetString(td.nameIndex);
                if (td.genericContainerIndex >= 0) {
                    name = meta.FormatGenericTypeName(name, td.genericContainerIndex);
                }
                return ns.empty() ? name : (ns + "." + name);
            };
            const int64_t idx = static_cast<int64_t>(t.datapoint);
            if (Version >= 27.0) {
                // runtime typeHandle - resolve through the byval type index map
                auto it = byvalToTypeDef.find(typeIndex);
                if (it != byvalToTypeDef.end() &&
                    it->second >= 0 && it->second < static_cast<int32_t>(meta.typeDefs.size())) {
                    return wrapByref(nameFromTd(meta.typeDefs[static_cast<size_t>(it->second)]));
                }
                // Same class under a different Il2CppType entry (e.g. other attrs): static
                // binaries keep the TypeDefinitionIndex in the data word.
                if (idx >= 0 && idx < static_cast<int64_t>(meta.typeDefs.size())) {
                    return wrapByref(nameFromTd(meta.typeDefs[static_cast<size_t>(idx)]));
                }
                return wrapByref("TypeHandle");
            }
            if (idx >= 0 && idx < static_cast<int64_t>(meta.typeDefs.size())) {
                return wrapByref(nameFromTd(meta.typeDefs[static_cast<size_t>(idx)]));
            }
            return wrapByref("UnknownClass");
        }
        case IL2CPP_TYPE_SZARRAY: {
            // datapoint -> Il2CppType*
            const uint64_t innerOff = MapVATR(t.datapoint);
            if (!innerOff) return wrapByref("Array");
            const auto inner = ReadTypeAt(innerOff);
            auto it = typeIndexByKey.find(std::make_pair(inner.datapoint, inner.bits));
            if (it != typeIndexByKey.end()) {
                return wrapByref(GetTypeName(it->second, meta, depth + 1) + "[]");
            }
            return wrapByref("Array");
        }
        case IL2CPP_TYPE_PTR:
            return wrapByref("Ptr");
        case IL2CPP_TYPE_GENERICINST: {
            // datapoint -> Il2CppGenericClass { type/def, context { class_inst*, method_inst* } }
            // Read straight from the PE buffer (no copies of the whole image).
            const size_t ps = PointerSize();
            auto readU32At = [&](uint64_t off, uint32_t& out) -> bool {
                if (off == 0 || off + 4 > data.size()) return false;
                std::memcpy(&out, data.data() + off, 4);
                return true;
            };
            auto readPtrAt = [&](uint64_t off, uint64_t& out) -> bool {
                if (off == 0 || off + ps > data.size()) return false;
                if (Is32Bit) {
                    uint32_t v = 0;
                    std::memcpy(&v, data.data() + off, 4);
                    out = v;
                } else {
                    std::memcpy(&out, data.data() + off, 8);
                }
                return true;
            };

            const uint64_t gcFile = MapVATR(t.datapoint);
            if (!gcFile) return wrapByref("GenericInst");

            // Il2CppGenericClass { type | typeDefinitionIndex, context { class_inst*, method_inst* } }
            int32_t defTypeDef = -1;
            uint64_t classInstAt = 0;
            if (Version >= 27.0) {
                uint64_t typePtr = 0;
                if (!readPtrAt(gcFile, typePtr) || !typePtr) return wrapByref("GenericInst");
                const auto defType = ReadTypeAt(MapVATR(typePtr));
                auto k = typeIndexByKey.find(std::make_pair(defType.datapoint, defType.bits));
                if (k != typeIndexByKey.end()) {
                    auto d = byvalToTypeDef.find(k->second);
                    if (d != byvalToTypeDef.end()) defTypeDef = d->second;
                }
                classInstAt = gcFile + ps;
            } else {
                uint32_t idx = 0;
                if (!readU32At(gcFile, idx)) return wrapByref("GenericInst");
                defTypeDef = static_cast<int32_t>(idx);
                // x64 pads the 4-byte index up to pointer alignment.
                classInstAt = gcFile + (Is32Bit ? 4u : 8u);
            }

            uint64_t classInstPtr = 0;
            if (!readPtrAt(classInstAt, classInstPtr) || !classInstPtr) return wrapByref("GenericInst");

            // Il2CppGenericInst { uint32 type_argc; (pad on x64) Il2CppType** type_argv }
            const uint64_t instFile = MapVATR(classInstPtr);
            uint32_t argc = 0;
            uint64_t argvPtr = 0;
            if (!readU32At(instFile, argc) ||
                !readPtrAt(instFile + (Is32Bit ? 4u : 8u), argvPtr) ||
                !argvPtr || argc == 0 || argc > 32) {
                return wrapByref("GenericInst");
            }

            // Definition name from the generic class' own type definition.
            std::string defName = "Generic";
            if (defTypeDef >= 0 && defTypeDef < static_cast<int32_t>(meta.typeDefs.size())) {
                const auto& td = meta.typeDefs[static_cast<size_t>(defTypeDef)];
                defName = meta.GetString(td.nameIndex);
                const size_t tick = defName.find('`');
                if (tick != std::string::npos) defName = defName.substr(0, tick);
                const std::string ns = meta.GetString(td.namespaceIndex);
                if (!ns.empty()) defName = ns + "." + defName;
            }

            const uint64_t argvFile = MapVATR(argvPtr);
            if (!argvFile) return wrapByref(defName + "<>");
            std::ostringstream os;
            os << defName << '<';
            for (uint32_t i = 0; i < argc; ++i) {
                if (i) os << ", ";
                uint64_t typePtr = 0;
                if (!readPtrAt(argvFile + static_cast<uint64_t>(i) * ps, typePtr) || !typePtr) {
                    os << "?";
                    continue;
                }
                const auto inner = ReadTypeAt(MapVATR(typePtr));
                auto it = typeIndexByKey.find(std::make_pair(inner.datapoint, inner.bits));
                os << (it != typeIndexByKey.end() ? GetTypeName(it->second, meta, depth + 1) : std::string("?"));
            }
            os << '>';
            return wrapByref(os.str());
        }
        case IL2CPP_TYPE_VAR:
        case IL2CPP_TYPE_MVAR: {
            const int64_t gpIndex = static_cast<int64_t>(t.datapoint);
            if (gpIndex >= 0 && gpIndex < static_cast<int64_t>(meta.genericParameters.size())) {
                const std::string n = meta.GetString(meta.genericParameters[static_cast<size_t>(gpIndex)].nameIndex);
                if (!n.empty()) return wrapByref(n);
            }
            return wrapByref(t.type == IL2CPP_TYPE_MVAR ? "TM" : "T");
        }
        case IL2CPP_TYPE_ARRAY:
            return wrapByref("Array");
        case IL2CPP_TYPE_FNPTR:
            return wrapByref("FnPtr");
        default:
            return wrapByref("Unknown");
    }
}

} // namespace static_dump
