#define _CRT_SECURE_NO_WARNINGS
#include "metadata.h"
#include <stdexcept>
#include <sstream>
#include <iomanip>

namespace static_dump {
namespace {

constexpr uint32_t kMetadataMagic = 0xFAB11BAFu;

} // namespace

Metadata::Metadata(std::vector<uint8_t> buf) : stream(std::move(buf)) {
    DetectAndLoad();
}

std::string Metadata::GetString(uint32_t index) const {
    return stream.ReadStringToNull(static_cast<size_t>(stringOffset) + index);
}

bool Metadata::GetFieldDefault(int32_t fieldIndex, FieldDefaultValue& out) const {
    auto it = fieldDefaultByIndex.find(fieldIndex);
    if (it == fieldDefaultByIndex.end()) return false;
    out = it->second;
    return true;
}

std::vector<std::string> Metadata::GetGenericParamNames(int32_t genericContainerIndex) const {
    std::vector<std::string> names;
    if (genericContainerIndex < 0 ||
        genericContainerIndex >= static_cast<int32_t>(genericContainers.size())) {
        return names;
    }
    const auto& gc = genericContainers[static_cast<size_t>(genericContainerIndex)];
    if (gc.type_argc <= 0 || gc.genericParameterStart < 0) return names;
    names.reserve(static_cast<size_t>(gc.type_argc));
    for (int32_t i = 0; i < gc.type_argc; ++i) {
        const int32_t pidx = gc.genericParameterStart + i;
        if (pidx < 0 || pidx >= static_cast<int32_t>(genericParameters.size())) {
            names.push_back("T" + std::to_string(i));
            continue;
        }
        const auto& gp = genericParameters[static_cast<size_t>(pidx)];
        std::string n = GetString(gp.nameIndex);
        if (n.empty()) n = "T" + std::to_string(i);
        names.push_back(std::move(n));
    }
    return names;
}

std::string Metadata::FormatGenericTypeName(const std::string& rawName, int32_t genericContainerIndex) const {
    if (rawName.empty()) return rawName;
    const auto params = GetGenericParamNames(genericContainerIndex);
    if (params.empty()) return rawName;

    // Strip `N arity suffix: List`1 -> List
    std::string base = rawName;
    const size_t tick = base.find('`');
    if (tick != std::string::npos) base = base.substr(0, tick);

    std::ostringstream os;
    os << base << '<';
    for (size_t i = 0; i < params.size(); ++i) {
        if (i) os << ", ";
        os << params[i];
    }
    os << '>';
    return os.str();
}

namespace {

void LoadGenericTables(Metadata& meta, uint32_t containersOff, int32_t containersSize,
                       uint32_t paramsOff, int32_t paramsSize,
                       int ownerW = 4, int constraintsW = 2) {
    meta.genericContainers.clear();
    meta.genericParameters.clear();

    constexpr int kContainerStride = 16; // 4x int32
    // owner, name, constraintsStart/Count, num, flags. v38+ narrows owner and constraintsStart.
    const int kParamStride = ownerW + 4 + constraintsW + 6;

    auto readCompact = [&](int width) -> int32_t {
        if (width == 1) { const uint8_t v = meta.stream.ReadU8(); return v == 0xFF ? -1 : v; }
        if (width == 2) { const uint16_t v = meta.stream.ReadU16(); return v == 0xFFFF ? -1 : v; }
        return meta.stream.ReadI32();
    };

    // Generic names are optional: silently skip tables that are out of range.
    const size_t fileLen = meta.stream.Length();
    auto inRange = [&](uint32_t off, int32_t size) {
        return size > 0 && static_cast<size_t>(off) <= fileLen &&
               static_cast<size_t>(size) <= fileLen - static_cast<size_t>(off);
    };

    if (containersOff && containersSize >= kContainerStride && inRange(containersOff, containersSize)) {
        const int count = containersSize / kContainerStride;
        meta.genericContainers.reserve(count);
        meta.stream.Seek(containersOff);
        for (int i = 0; i < count; ++i) {
            GenericContainer gc;
            gc.ownerIndex = meta.stream.ReadI32();
            gc.type_argc = meta.stream.ReadI32();
            gc.is_method = meta.stream.ReadI32();
            gc.genericParameterStart = meta.stream.ReadI32();
            meta.genericContainers.push_back(gc);
        }
    }

    if (paramsOff && paramsSize >= kParamStride && inRange(paramsOff, paramsSize)) {
        const int count = paramsSize / kParamStride;
        meta.genericParameters.reserve(count);
        meta.stream.Seek(paramsOff);
        for (int i = 0; i < count; ++i) {
            GenericParameter gp;
            gp.ownerIndex = readCompact(ownerW);
            gp.nameIndex = meta.stream.ReadU32();
            gp.constraintsStart = readCompact(constraintsW);
            gp.constraintsCount = static_cast<int16_t>(meta.stream.ReadI16());
            gp.num = meta.stream.ReadU16();
            gp.flags = meta.stream.ReadU16();
            meta.genericParameters.push_back(gp);
        }
    }
}

} // namespace

ImageDef Metadata::ReadImageDef() {
    ImageDef d;
    d.nameIndex = stream.ReadU32();
    d.assemblyIndex = stream.ReadI32();
    d.typeStart = stream.ReadI32();
    d.typeCount = stream.ReadU32();
    if (version >= 24.0) {
        d.exportedTypeStart = stream.ReadI32();
        d.exportedTypeCount = stream.ReadU32();
    }
    d.entryPointIndex = stream.ReadI32();
    if (version >= 19.0) d.token = stream.ReadU32();
    if (version >= 24.1) {
        d.customAttributeStart = stream.ReadI32();
        d.customAttributeCount = stream.ReadU32();
    }
    return d;
}

TypeDef Metadata::ReadTypeDef() {
    TypeDef d;
    d.nameIndex = stream.ReadU32();
    d.namespaceIndex = stream.ReadU32();
    if (version <= 24.0) stream.ReadI32(); // customAttributeIndex
    d.byvalTypeIndex = stream.ReadI32();
    if (version <= 24.5) stream.ReadI32(); // byrefTypeIndex
    d.declaringTypeIndex = stream.ReadI32();
    d.parentIndex = stream.ReadI32();
    if (version <= 31.0) d.elementTypeIndex = stream.ReadI32();
    if (version <= 24.1) {
        stream.ReadI32(); // rgctxStart
        stream.ReadI32(); // rgctxCount
    }
    d.genericContainerIndex = stream.ReadI32();
    if (version <= 22.0) {
        stream.ReadI32(); // delegateWrapper
        stream.ReadI32(); // marshalingFunctions
        if (version >= 21.0) {
            stream.ReadI32(); // ccw
            stream.ReadI32(); // guid
        }
    }
    d.flags = stream.ReadU32();
    d.fieldStart = stream.ReadI32();
    d.methodStart = stream.ReadI32();
    stream.ReadI32(); // eventStart
    stream.ReadI32(); // propertyStart
    d.nestedTypesStart = stream.ReadI32();
    d.interfacesStart = stream.ReadI32();
    stream.ReadI32(); // vtableStart
    stream.ReadI32(); // interfaceOffsetsStart
    d.method_count = stream.ReadU16();
    stream.ReadU16(); // property_count
    d.field_count = stream.ReadU16();
    stream.ReadU16(); // event_count
    d.nested_type_count = stream.ReadU16();
    stream.ReadU16(); // vtable_count
    d.interfaces_count = stream.ReadU16();
    stream.ReadU16(); // interface_offsets_count
    d.bitfield = stream.ReadU32();
    if (version >= 19.0) d.token = stream.ReadU32();
    return d;
}

MethodDef Metadata::ReadMethodDef() {
    MethodDef d;
    d.nameIndex = stream.ReadU32();
    d.declaringType = stream.ReadI32();
    d.returnType = stream.ReadI32();
    if (version >= 31.0) stream.ReadI32(); // returnParameterToken
    d.parameterStart = stream.ReadI32();
    if (version <= 24.0) stream.ReadI32(); // customAttributeIndex
    d.genericContainerIndex = stream.ReadI32();
    if (version <= 24.1) {
        d.methodIndex = stream.ReadI32();
        stream.ReadI32(); // invokerIndex
        stream.ReadI32(); // delegateWrapperIndex
        stream.ReadI32(); // rgctxStart
        stream.ReadI32(); // rgctxCount
    }
    d.token = stream.ReadU32();
    d.flags = stream.ReadU16();
    d.iflags = stream.ReadU16();
    d.slot = stream.ReadU16();
    d.parameterCount = stream.ReadU16();
    return d;
}

FieldDef Metadata::ReadFieldDef() {
    FieldDef d;
    d.nameIndex = stream.ReadU32();
    d.typeIndex = stream.ReadI32();
    if (version <= 24.0) stream.ReadI32(); // customAttributeIndex
    if (version >= 19.0) d.token = stream.ReadU32();
    return d;
}

ParamDef Metadata::ReadParamDef() {
    ParamDef d;
    d.nameIndex = stream.ReadU32();
    d.token = stream.ReadU32();
    if (version <= 24.0) stream.ReadI32(); // customAttributeIndex
    d.typeIndex = stream.ReadI32();
    return d;
}

void Metadata::DetectAndLoad() {
    stream.Seek(0);
    const uint32_t sanity = stream.ReadU32();
    if (sanity != kMetadataMagic) {
        std::ostringstream os;
        os << "global-metadata.dat is encrypted or is not IL2CPP metadata (bad magic 0x"
           << std::hex << sanity << std::dec
           << "). The static EXE cannot dump this file — inject the runtime DLL into the running game.";
        throw std::runtime_error(os.str());
    }
    const int32_t rawVersion = stream.ReadI32();
    if (rawVersion < 16 || rawVersion > 200) {
        std::ostringstream os;
        os << "unsupported metadata version " << rawVersion
           << " (expected 16-39; values up to 200 are accepted for forward compatibility)";
        throw std::runtime_error(os.str());
    }
    version = static_cast<double>(rawVersion);
    stream.Version = version;

    if (rawVersion >= 38) {
        ReadHeaderV38();
        return;
    }

    ReadHeaderClassic();
}

void Metadata::ReadHeaderClassic() {
    // Re-read full header from 0 with version-gated fields.
    stream.Seek(0);
    stream.ReadU32(); // sanity
    stream.ReadI32(); // version

    auto readOffSize = [&](uint32_t& off, int32_t& size) {
        off = stream.ReadU32();
        size = stream.ReadI32();
    };

    uint32_t stringLiteralOffset = 0; int32_t stringLiteralSize = 0;
    uint32_t stringLiteralDataOffset = 0; int32_t stringLiteralDataSize = 0;
    uint32_t stringOff = 0; int32_t stringSize = 0;
    uint32_t eventsOffset = 0; int32_t eventsSize = 0;
    uint32_t propertiesOffset = 0; int32_t propertiesSize = 0;
    uint32_t methodsOffset = 0; int32_t methodsSize = 0;
    uint32_t parameterDefaultValuesOffset = 0; int32_t parameterDefaultValuesSize = 0;
    uint32_t fieldDefaultValuesOffset = 0; int32_t fieldDefaultValuesSize = 0;
    uint32_t fieldAndParameterDefaultValueDataOffset = 0; int32_t fieldAndParameterDefaultValueDataSize = 0;
    int32_t fieldMarshaledSizesOffset = 0; int32_t fieldMarshaledSizesSize = 0;
    uint32_t parametersOffset = 0; int32_t parametersSize = 0;
    uint32_t fieldsOffset = 0; int32_t fieldsSize = 0;
    uint32_t genericParametersOffset = 0; int32_t genericParametersSize = 0;
    uint32_t genericParameterConstraintsOffset = 0; int32_t genericParameterConstraintsSize = 0;
    uint32_t genericContainersOffset = 0; int32_t genericContainersSize = 0;
    uint32_t nestedTypesOffset = 0; int32_t nestedTypesSize = 0;
    uint32_t interfacesOffset = 0; int32_t interfacesSize = 0;
    uint32_t vtableMethodsOffset = 0; int32_t vtableMethodsSize = 0;
    int32_t interfaceOffsetsOffset = 0; int32_t interfaceOffsetsSize = 0;
    uint32_t typeDefinitionsOffset = 0; int32_t typeDefinitionsSize = 0;
    uint32_t rgctxEntriesOffset = 0; int32_t rgctxEntriesCount = 0;
    uint32_t imagesOffset = 0; int32_t imagesSize = 0;
    uint32_t assembliesOffset = 0; int32_t assembliesSize = 0;
    uint32_t metadataUsageListsOffset = 0; int32_t metadataUsageListsCount = 0;
    uint32_t metadataUsagePairsOffset = 0; int32_t metadataUsagePairsCount = 0;
    uint32_t fieldRefsOffset = 0; int32_t fieldRefsSize = 0;
    int32_t referencedAssembliesOffset = 0; int32_t referencedAssembliesSize = 0;
    uint32_t attributesInfoOffset = 0; int32_t attributesInfoCount = 0;
    uint32_t attributeTypesOffset = 0; int32_t attributeTypesCount = 0;
    uint32_t attributeDataOffset = 0; int32_t attributeDataSize = 0;
    uint32_t attributeDataRangeOffset = 0; int32_t attributeDataRangeSize = 0;
    int32_t unresolvedVirtualCallParameterTypesOffset = 0; int32_t unresolvedVirtualCallParameterTypesSize = 0;
    int32_t unresolvedVirtualCallParameterRangesOffset = 0; int32_t unresolvedVirtualCallParameterRangesSize = 0;
    int32_t windowsRuntimeTypeNamesOffset = 0; int32_t windowsRuntimeTypeNamesSize = 0;
    int32_t windowsRuntimeStringsOffset = 0; int32_t windowsRuntimeStringsSize = 0;
    int32_t exportedTypeDefinitionsOffset = 0; int32_t exportedTypeDefinitionsSize = 0;

    readOffSize(stringLiteralOffset, stringLiteralSize);
    readOffSize(stringLiteralDataOffset, stringLiteralDataSize);
    readOffSize(stringOff, stringSize);
    readOffSize(eventsOffset, eventsSize);
    readOffSize(propertiesOffset, propertiesSize);
    readOffSize(methodsOffset, methodsSize);
    readOffSize(parameterDefaultValuesOffset, parameterDefaultValuesSize);
    readOffSize(fieldDefaultValuesOffset, fieldDefaultValuesSize);
    readOffSize(fieldAndParameterDefaultValueDataOffset, fieldAndParameterDefaultValueDataSize);
    fieldMarshaledSizesOffset = stream.ReadI32();
    fieldMarshaledSizesSize = stream.ReadI32();
    readOffSize(parametersOffset, parametersSize);
    readOffSize(fieldsOffset, fieldsSize);
    readOffSize(genericParametersOffset, genericParametersSize);
    readOffSize(genericParameterConstraintsOffset, genericParameterConstraintsSize);
    readOffSize(genericContainersOffset, genericContainersSize);
    readOffSize(nestedTypesOffset, nestedTypesSize);
    readOffSize(interfacesOffset, interfacesSize);
    readOffSize(vtableMethodsOffset, vtableMethodsSize);
    interfaceOffsetsOffset = stream.ReadI32();
    interfaceOffsetsSize = stream.ReadI32();
    readOffSize(typeDefinitionsOffset, typeDefinitionsSize);

    if (version <= 24.1) {
        rgctxEntriesOffset = stream.ReadU32();
        rgctxEntriesCount = stream.ReadI32();
    }

    readOffSize(imagesOffset, imagesSize);
    readOffSize(assembliesOffset, assembliesSize);

    if (version >= 19.0 && version <= 24.5) {
        metadataUsageListsOffset = stream.ReadU32();
        metadataUsageListsCount = stream.ReadI32();
        metadataUsagePairsOffset = stream.ReadU32();
        metadataUsagePairsCount = stream.ReadI32();
    }
    if (version >= 19.0) {
        fieldRefsOffset = stream.ReadU32();
        fieldRefsSize = stream.ReadI32();
    }
    if (version >= 20.0) {
        referencedAssembliesOffset = stream.ReadI32();
        referencedAssembliesSize = stream.ReadI32();
    }
    if (version >= 21.0 && version <= 27.2) {
        attributesInfoOffset = stream.ReadU32();
        attributesInfoCount = stream.ReadI32();
        attributeTypesOffset = stream.ReadU32();
        attributeTypesCount = stream.ReadI32();
    }
    if (version >= 29.0) {
        attributeDataOffset = stream.ReadU32();
        attributeDataSize = stream.ReadI32();
        attributeDataRangeOffset = stream.ReadU32();
        attributeDataRangeSize = stream.ReadI32();
    }
    if (version >= 22.0) {
        unresolvedVirtualCallParameterTypesOffset = stream.ReadI32();
        unresolvedVirtualCallParameterTypesSize = stream.ReadI32();
        unresolvedVirtualCallParameterRangesOffset = stream.ReadI32();
        unresolvedVirtualCallParameterRangesSize = stream.ReadI32();
    }
    if (version >= 23.0) {
        windowsRuntimeTypeNamesOffset = stream.ReadI32();
        windowsRuntimeTypeNamesSize = stream.ReadI32();
    }
    if (version >= 27.0) {
        windowsRuntimeStringsOffset = stream.ReadI32();
        windowsRuntimeStringsSize = stream.ReadI32();
    }
    if (version >= 24.0) {
        exportedTypeDefinitionsOffset = stream.ReadI32();
        exportedTypeDefinitionsSize = stream.ReadI32();
    }

    stringOffset = stringOff;
    defaultValueDataOffset = fieldAndParameterDefaultValueDataOffset;
    // The local variable shadows the member of the same name; assign explicitly.
    this->stringLiteralDataOffset = stringLiteralDataOffset;
    (void)stringSize;
    (void)eventsOffset; (void)eventsSize;
    (void)propertiesOffset; (void)propertiesSize;
    (void)parameterDefaultValuesOffset; (void)parameterDefaultValuesSize;
    (void)fieldMarshaledSizesOffset; (void)fieldMarshaledSizesSize;
    (void)genericParameterConstraintsOffset; (void)genericParameterConstraintsSize;
    (void)vtableMethodsOffset; (void)vtableMethodsSize;
    (void)interfaceOffsetsOffset; (void)interfaceOffsetsSize;
    (void)rgctxEntriesOffset; (void)rgctxEntriesCount;
    (void)fieldRefsOffset; (void)fieldRefsSize;
    (void)referencedAssembliesOffset; (void)referencedAssembliesSize;
    (void)attributesInfoOffset; (void)attributesInfoCount;
    (void)attributeTypesOffset; (void)attributeTypesCount;
    (void)attributeDataOffset; (void)attributeDataSize;
    (void)attributeDataRangeOffset; (void)attributeDataRangeSize;
    (void)unresolvedVirtualCallParameterTypesOffset; (void)unresolvedVirtualCallParameterTypesSize;
    (void)unresolvedVirtualCallParameterRangesOffset; (void)unresolvedVirtualCallParameterRangesSize;
    (void)windowsRuntimeTypeNamesOffset; (void)windowsRuntimeTypeNamesSize;
    (void)windowsRuntimeStringsOffset; (void)windowsRuntimeStringsSize;
    (void)exportedTypeDefinitionsOffset; (void)exportedTypeDefinitionsSize;
    (void)stringLiteralDataSize;

    // --- 24.x subversion detection (Il2CppDumper heuristics) ---
    // If stringLiteralOffset is 264, the on-disk header already omitted RGCTX slots (24.2+).
    // Our first pass used version==24 (with RGCTX fields), so offsets are wrong ÔÇö re-read header at 24.2.
    if (static_cast<int>(version) == 24 && stringLiteralOffset == 264 && version < 24.15) {
        version = 24.2;
        stream.Version = version;
        ReadHeaderClassic();
        return;
    }

    // Provisional load images to detect 24.1 (token != 1)
    if (version == 24.0) {
        const int imgCount = imagesSize / 32;
        stream.Seek(imagesOffset);
        bool anyTokenNotOne = false;
        for (int i = 0; i < imgCount; ++i) {
            ImageDef img = ReadImageDef();
            if (img.token != 1) anyTokenNotOne = true;
        }
        if (anyTokenNotOne) {
            version = 24.1;
            stream.Version = version;
        }
    }

    if (version == 24.2 && imagesSize > 0) {
        const int imgCount = imagesSize / 40;
        if (imgCount > 0 && assembliesSize / 68 < imgCount) {
            version = 24.4;
            stream.Version = version;
        }
    }

    if (version >= 19.0 && version <= 24.5) {
        // metadataUsagesCount Ôëê max decoded usage index + 1; approximate with pair count for registration search
        metadataUsagesCount = metadataUsagePairsCount > 0 ? metadataUsagePairsCount : metadataUsageListsCount;
        if (metadataUsagesCount <= 0) metadataUsagesCount = 1;
    }

    LoadTablesClassic(imagesOffset, imagesSize,
                      typeDefinitionsOffset, typeDefinitionsSize,
                      methodsOffset, methodsSize,
                      fieldsOffset, fieldsSize,
                      parametersOffset, parametersSize,
                      nestedTypesOffset, nestedTypesSize,
                      interfacesOffset, interfacesSize,
                      fieldDefaultValuesOffset, fieldDefaultValuesSize,
                      stringLiteralOffset, stringLiteralSize);
    LoadGenericTables(*this, genericContainersOffset, genericContainersSize,
                      genericParametersOffset, genericParametersSize);
}

void Metadata::LoadTablesClassic(uint32_t imagesOff, int32_t imagesSize,
                                 uint32_t typesOff, int32_t typesSize,
                                 uint32_t methodsOff, int32_t methodsSize,
                                 uint32_t fieldsOff, int32_t fieldsSize,
                                 uint32_t paramsOff, int32_t paramsSize,
                                 uint32_t nestedOff, int32_t nestedSize,
                                 uint32_t ifacesOff, int32_t ifacesSize,
                                 uint32_t fdvOff, int32_t fdvSize,
                                 uint32_t litOff, int32_t litSize) {
    // Measure one struct by reading until we know size from first element + remaining size.
    // Compute count via probing size of one record.
    const size_t fileLen = stream.Length();
    auto checkRange = [&](uint32_t off, int32_t size, const char* what) {
        if (size <= 0) return;
        if (static_cast<size_t>(off) > fileLen ||
            static_cast<size_t>(size) > fileLen - static_cast<size_t>(off)) {
            throw std::runtime_error(std::string("metadata section out of range: ") + what +
                                     " (unsupported version or corrupt/encrypted file)");
        }
    };
    checkRange(imagesOff, imagesSize, "images");
    checkRange(typesOff, typesSize, "typeDefinitions");
    checkRange(methodsOff, methodsSize, "methods");
    checkRange(fieldsOff, fieldsSize, "fields");
    checkRange(paramsOff, paramsSize, "parameters");
    checkRange(nestedOff, nestedSize, "nestedTypes");
    checkRange(ifacesOff, ifacesSize, "interfaces");
    checkRange(fdvOff, fdvSize, "fieldDefaultValues");
    checkRange(litOff, litSize, "stringLiterals");

    auto countByProbe = [&](uint32_t off, int32_t size, auto reader) -> int {
        if (size <= 0) return 0;
        stream.Seek(off);
        const size_t start = stream.Position;
        reader();
        const size_t stride = stream.Position - start;
        if (stride == 0) return 0;
        return size / static_cast<int32_t>(stride);
    };

    const int imgCount = countByProbe(imagesOff, imagesSize, [&] { ReadImageDef(); });
    images.clear();
    images.reserve(imgCount);
    stream.Seek(imagesOff);
    for (int i = 0; i < imgCount; ++i) images.push_back(ReadImageDef());

    const int typeCount = countByProbe(typesOff, typesSize, [&] { ReadTypeDef(); });
    typeDefs.clear();
    typeDefs.reserve(typeCount);
    stream.Seek(typesOff);
    for (int i = 0; i < typeCount; ++i) typeDefs.push_back(ReadTypeDef());

    const int methodCount = countByProbe(methodsOff, methodsSize, [&] { ReadMethodDef(); });
    methodDefs.clear();
    methodDefs.reserve(methodCount);
    stream.Seek(methodsOff);
    for (int i = 0; i < methodCount; ++i) methodDefs.push_back(ReadMethodDef());

    const int fieldCount = countByProbe(fieldsOff, fieldsSize, [&] { ReadFieldDef(); });
    fieldDefs.clear();
    fieldDefs.reserve(fieldCount);
    stream.Seek(fieldsOff);
    for (int i = 0; i < fieldCount; ++i) fieldDefs.push_back(ReadFieldDef());

    const int paramCount = countByProbe(paramsOff, paramsSize, [&] { ReadParamDef(); });
    parameterDefs.clear();
    parameterDefs.reserve(paramCount);
    stream.Seek(paramsOff);
    for (int i = 0; i < paramCount; ++i) parameterDefs.push_back(ReadParamDef());

    nestedTypeIndices.clear();
    if (nestedSize >= 4) {
        stream.Seek(nestedOff);
        const int n = nestedSize / 4;
        nestedTypeIndices.reserve(n);
        for (int i = 0; i < n; ++i) nestedTypeIndices.push_back(stream.ReadI32());
    }

    interfaceIndices.clear();
    if (ifacesSize >= 4) {
        stream.Seek(ifacesOff);
        const int n = ifacesSize / 4;
        interfaceIndices.reserve(n);
        for (int i = 0; i < n; ++i) interfaceIndices.push_back(stream.ReadI32());
    }

    fieldDefaultValues.clear();
    fieldDefaultByIndex.clear();
    if (fdvSize >= 12) {
        stream.Seek(fdvOff);
        const int n = fdvSize / 12;
        for (int i = 0; i < n; ++i) {
            FieldDefaultValue v;
            v.fieldIndex = stream.ReadI32();
            v.typeIndex = stream.ReadI32();
            v.dataIndex = stream.ReadI32();
            fieldDefaultValues.push_back(v);
            fieldDefaultByIndex[v.fieldIndex] = v;
        }
    }

    stringLiterals.clear();
    if (litSize > 0) {
        stream.Seek(litOff);
        if (version >= 35.0) {
            // v35+: no length field; dataIndex only (8? actually just dataIndex int + padding depending)
            // Fork: Il2CppStringLiteral has only dataIndex for Max removed length.
            // Size is typically 4 or 8. Probe: use 8 if divisible else 4.
            int stride = (litSize % 8 == 0) ? 8 : 4;
            const int n = litSize / stride;
            stringLiterals.reserve(n);
            for (int i = 0; i < n; ++i) {
                StringLiteral s;
                s.dataIndex = stream.ReadI32();
                if (stride == 8) stream.ReadI32();
                s.length = 0;
                stringLiterals.push_back(s);
            }
            for (size_t i = 0; i + 1 < stringLiterals.size(); ++i) {
                stringLiterals[i].length = static_cast<uint32_t>(
                    stringLiterals[i + 1].dataIndex - stringLiterals[i].dataIndex);
            }
        } else {
            const int n = litSize / 8;
            stringLiterals.reserve(n);
            for (int i = 0; i < n; ++i) {
                StringLiteral s;
                s.length = stream.ReadU32();
                s.dataIndex = stream.ReadI32();
                stringLiterals.push_back(s);
            }
        }
    }
}

namespace {

// Matches Il2CppDumper GetIndexSize: count < byte.MaxValue → 1, count < ushort.MaxValue → 2.
int IndexSizeFromCount(int count) {
    if (count < 255) return 1;
    if (count < 65535) return 2;
    return 4;
}

int SectionStride(const SectionMeta& s) {
    if (s.count <= 0 || s.sectionSize <= 0 || s.sectionSize % s.count != 0) return 0;
    return s.sectionSize / s.count;
}

} // namespace

int32_t Metadata::ReadMetadataIndex(BinaryStream& s, int width) {
    if (width == 1) {
        const uint8_t v = s.ReadU8();
        return v == 0xFF ? -1 : static_cast<int32_t>(v);
    }
    if (width == 2) {
        const uint16_t v = s.ReadU16();
        return v == 0xFFFF ? -1 : static_cast<int32_t>(v);
    }
    return s.ReadI32();
}

std::vector<int32_t> Metadata::ReadMetadataIndexArray(BinaryStream& s,
                                                      const SectionMeta& sec,
                                                      int defaultWidth) {
    std::vector<int32_t> out;
    if (sec.count <= 0) return out;
    int width = defaultWidth;
    const int stride = SectionStride(sec);
    if (stride == 1 || stride == 2 || stride == 4) width = stride;
    s.Seek(sec.offset);
    out.reserve(static_cast<size_t>(sec.count));
    for (int i = 0; i < sec.count; ++i) {
        out.push_back(ReadMetadataIndex(s, width));
    }
    return out;
}

void Metadata::SetupIndexLayoutV38(const SectionMeta& typeDefinitionsSec,
                                   const SectionMeta& methodsSec,
                                   const SectionMeta& fieldsSec,
                                   const SectionMeta& parametersSec,
                                   const SectionMeta& genericContainersSec,
                                   const SectionMeta& genericParamsSec,
                                   const SectionMeta& interfaceOffsetsSec,
                                   const SectionMeta& nestedSec,
                                   const SectionMeta& eventsSec,
                                   const SectionMeta& propertiesSec,
                                   const SectionMeta& defaultDataSec) {
    ix_ = {};
    // v38 always compact-encodes TypeDefinitionIndex, GenericContainerIndex, and TypeIndex.
    // ParameterIndex starts at v39. Field/method/event/property/nested stay 4-byte until v104–v106.
    ix_.typeDef = IndexSizeFromCount(typeDefinitionsSec.count);
    ix_.genericContainer = IndexSizeFromCount(genericContainersSec.count);

    const int pairStride = SectionStride(interfaceOffsetsSec);
    switch (pairStride) {
        case 8: ix_.typeIndex = 4; break;
        case 6: ix_.typeIndex = 2; break;
        case 5: ix_.typeIndex = 1; break;
        default: {
            ix_.typeIndex = 4;
            const int fieldStride = SectionStride(fieldsSec);
            const int tokenBytes = (version >= 110.0) ? 0 : 4;
            if (fieldStride > 0) {
                const int inferred = fieldStride - 4 - tokenBytes;
                if (inferred == 1 || inferred == 2 || inferred == 4) ix_.typeIndex = inferred;
            }
            break;
        }
    }

    if (version >= 39.0) ix_.parameter = IndexSizeFromCount(parametersSec.count);
    if (version >= 104.0) {
        ix_.eventIndex = IndexSizeFromCount(eventsSec.count);
        ix_.interfaces = IndexSizeFromCount(interfaceOffsetsSec.count);
        ix_.nested = IndexSizeFromCount(nestedSec.count);
        ix_.property = IndexSizeFromCount(propertiesSec.count);
    }
    if (version >= 105.0) ix_.method = IndexSizeFromCount(methodsSec.count);
    if (version >= 106.0) {
        ix_.genericParameter = IndexSizeFromCount(genericParamsSec.count);
        ix_.field = IndexSizeFromCount(fieldsSec.count);
        ix_.defaultValueData = IndexSizeFromCount(defaultDataSec.count);
    }
}

void Metadata::ReadHeaderV38() {
    stream.Seek(0);
    stream.ReadU32();
    stream.ReadI32();

    auto readSection = [&]() -> SectionMeta {
        SectionMeta s;
        s.offset = stream.ReadU32();
        s.sectionSize = stream.ReadI32();
        s.count = stream.ReadI32();
        return s;
    };

    const SectionMeta stringLiteralsSec = readSection();
    const SectionMeta stringLiteralDataSec = readSection();
    const SectionMeta stringsSec = readSection();
    const SectionMeta eventsSec = readSection();
    const SectionMeta propertiesSec = readSection();
    if (version >= 111.0) readSection(); // methodSignatures
    const SectionMeta methodsSec = readSection();
    readSection(); // parameterDefaultValues
    const SectionMeta fieldDefaultValuesSec = readSection();
    const SectionMeta defaultDataSec = readSection();
    readSection(); // fieldMarshaledSizes
    const SectionMeta parametersSec = readSection();
    const SectionMeta fieldsSec = readSection();
    const SectionMeta genericParamsSec = readSection();
    readSection(); // genericParameterConstraints
    const SectionMeta genericContainersSec = readSection();
    const SectionMeta nestedSec = readSection();
    const SectionMeta interfacesSec = readSection();
    readSection(); // vtableMethods
    const SectionMeta interfaceOffsetsSec = readSection();
    const SectionMeta typeDefinitionsSec = readSection();
    if (version >= 104.0) readSection(); // typeInlineArrays
    const SectionMeta imagesSec = readSection();
    readSection(); // assemblies
    readSection(); // fieldRefs
    readSection(); // referencedAssemblies
    readSection(); // attributeData
    readSection(); // attributeDataRanges
    readSection(); // unresolvedIndirectCallParameterTypes
    readSection(); // unresolvedIndirectCallParameterRanges
    readSection(); // windowsRuntimeTypeNames
    readSection(); // windowsRuntimeStrings
    readSection(); // exportedTypeDefinitions

    {
        const size_t fileLen = stream.Length();
        auto checkSec = [&](const SectionMeta& s, const char* what, uint64_t minStride) {
            const bool bad =
                s.count < 0 || s.sectionSize < 0 ||
                static_cast<size_t>(s.count) > fileLen ||
                (s.sectionSize > 0 &&
                 (static_cast<size_t>(s.offset) > fileLen ||
                  static_cast<size_t>(s.sectionSize) > fileLen - static_cast<size_t>(s.offset))) ||
                (s.count > 0 && static_cast<uint64_t>(s.count) * minStride > static_cast<uint64_t>(s.sectionSize));
            if (bad) {
                throw std::runtime_error(std::string("metadata section invalid: ") + what +
                                         " (unsupported metadata version, or corrupt/encrypted file)");
            }
        };
        checkSec(stringLiteralsSec, "stringLiterals", 4);
        checkSec(stringsSec, "strings", 0);
        checkSec(methodsSec, "methods", 16);
        checkSec(fieldDefaultValuesSec, "fieldDefaultValues", 3);
        checkSec(parametersSec, "parameters", 4);
        checkSec(fieldsSec, "fields", 5);
        checkSec(nestedSec, "nestedTypes", 1);
        checkSec(interfacesSec, "interfaces", 1);
        checkSec(typeDefinitionsSec, "typeDefinitions", 40);
        checkSec(imagesSec, "images", 28);
        checkSec(genericContainersSec, "genericContainers", 8);
        checkSec(genericParamsSec, "genericParameters", 13);
    }

    SetupIndexLayoutV38(typeDefinitionsSec, methodsSec, fieldsSec, parametersSec,
                        genericContainersSec, genericParamsSec, interfaceOffsetsSec,
                        nestedSec, eventsSec, propertiesSec, defaultDataSec);

    stringOffset = stringsSec.offset;
    defaultValueDataOffset = defaultDataSec.offset;
    stringLiteralDataOffset = stringLiteralDataSec.offset;

    const auto& ix = ix_;
    const int typeTokenBytes = (version >= 110.0) ? 0 : 4;

    auto layoutError = [&](const char* what, size_t got, int want) {
        std::ostringstream os;
        os << "unsupported v" << static_cast<int>(version) << " metadata layout: " << what
           << " (read " << got << " expected " << want
           << "; widths: typeIndex=" << ix.typeIndex
           << " typeDef=" << ix.typeDef
           << " gc=" << ix.genericContainer
           << " param=" << ix.parameter
           << " field=" << ix.field
           << " method=" << ix.method << ")";
        throw std::runtime_error(os.str());
    };

    auto finishRecord = [&](size_t start, int stride, const char* what, int recordIndex) {
        if (stride <= 0) return;
        const size_t consumed = stream.Position - start;
        if (consumed > static_cast<size_t>(stride)) {
            layoutError(what, consumed, stride);
        }
        // v38/v39 records have no trailing fields; a short read means the widths are wrong.
        if (recordIndex == 0 && consumed != static_cast<size_t>(stride) && version < 104.0) {
            layoutError(what, consumed, stride);
        }
        stream.Seek(start + static_cast<size_t>(stride));
    };

    images.clear();
    images.reserve(static_cast<size_t>(imagesSec.count));
    stream.Seek(imagesSec.offset);
    const int imageStride = SectionStride(imagesSec);
    for (int i = 0; i < imagesSec.count; ++i) {
        const size_t pos = stream.Position;
        ImageDef d;
        d.nameIndex = stream.ReadU32();
        d.assemblyIndex = stream.ReadI32();
        d.typeStart = ReadMetadataIndex(stream, ix.typeDef);
        d.typeCount = stream.ReadU32();
        d.exportedTypeStart = ReadMetadataIndex(stream, ix.typeDef);
        d.exportedTypeCount = stream.ReadU32();
        d.entryPointIndex = ReadMetadataIndex(stream, ix.method);
        d.token = stream.ReadU32();
        d.customAttributeStart = stream.ReadI32();
        d.customAttributeCount = stream.ReadU32();
        finishRecord(pos, imageStride, "image", i);
        images.push_back(d);
    }

    typeDefs.clear();
    typeDefs.reserve(static_cast<size_t>(typeDefinitionsSec.count));
    stream.Seek(typeDefinitionsSec.offset);
    const int typeStride = SectionStride(typeDefinitionsSec);
    for (int i = 0; i < typeDefinitionsSec.count; ++i) {
        const size_t pos = stream.Position;
        TypeDef d;
        d.nameIndex = stream.ReadU32();
        d.namespaceIndex = stream.ReadU32();
        d.byvalTypeIndex = ReadMetadataIndex(stream, ix.typeIndex);
        d.declaringTypeIndex = ReadMetadataIndex(stream, ix.typeIndex);
        d.parentIndex = ReadMetadataIndex(stream, ix.typeIndex);
        d.elementTypeIndex = -1;
        d.genericContainerIndex = ReadMetadataIndex(stream, ix.genericContainer);
        d.flags = stream.ReadU32();
        d.fieldStart = ReadMetadataIndex(stream, ix.field);
        d.methodStart = ReadMetadataIndex(stream, ix.method);
        ReadMetadataIndex(stream, ix.eventIndex);
        ReadMetadataIndex(stream, ix.property);
        d.nestedTypesStart = ReadMetadataIndex(stream, ix.nested);
        d.interfacesStart = ReadMetadataIndex(stream, ix.interfaces);
        stream.ReadI32(); // vtableStart
        ReadMetadataIndex(stream, ix.interfaces); // interfaceOffsetsStart
        d.method_count = stream.ReadU16();
        stream.ReadU16(); // property_count
        d.field_count = stream.ReadU16();
        stream.ReadU16(); // event_count
        d.nested_type_count = stream.ReadU16();
        stream.ReadU16(); // vtable_count
        d.interfaces_count = stream.ReadU16();
        stream.ReadU16(); // interface_offsets_count
        d.bitfield = stream.ReadU32();
        d.token = typeTokenBytes ? stream.ReadU32() : 0;
        finishRecord(pos, typeStride, "typeDefinition", i);
        typeDefs.push_back(d);
    }

    methodDefs.clear();
    methodDefs.reserve(static_cast<size_t>(methodsSec.count));
    stream.Seek(methodsSec.offset);
    const int methodStride = SectionStride(methodsSec);
    for (int i = 0; i < methodsSec.count; ++i) {
        const size_t pos = stream.Position;
        MethodDef d;
        d.nameIndex = stream.ReadU32();
        d.declaringType = ReadMetadataIndex(stream, ix.typeDef);
        if (version >= 111.0) {
            d.parameterStart = ReadMetadataIndex(stream, ix.parameter);
            d.genericContainerIndex = ReadMetadataIndex(stream, ix.genericContainer);
            d.flags = stream.ReadU16();
            d.iflags = stream.ReadU16();
            d.slot = stream.ReadU16();
            stream.ReadI32(); // signatureOffset
        } else {
            d.returnType = ReadMetadataIndex(stream, ix.typeIndex);
            stream.ReadI32(); // returnParameterToken
            d.parameterStart = ReadMetadataIndex(stream, ix.parameter);
            d.genericContainerIndex = ReadMetadataIndex(stream, ix.genericContainer);
            d.token = typeTokenBytes ? stream.ReadU32() : 0;
            d.flags = stream.ReadU16();
            d.iflags = stream.ReadU16();
            d.slot = stream.ReadU16();
            d.parameterCount = stream.ReadU16();
        }
        finishRecord(pos, methodStride, "method", i);
        methodDefs.push_back(d);
    }

    fieldDefs.clear();
    fieldDefs.reserve(static_cast<size_t>(fieldsSec.count));
    stream.Seek(fieldsSec.offset);
    const int fieldStride = SectionStride(fieldsSec);
    for (int i = 0; i < fieldsSec.count; ++i) {
        const size_t pos = stream.Position;
        FieldDef d;
        d.nameIndex = stream.ReadU32();
        d.typeIndex = ReadMetadataIndex(stream, ix.typeIndex);
        d.token = typeTokenBytes ? stream.ReadU32() : 0;
        finishRecord(pos, fieldStride, "field", i);
        fieldDefs.push_back(d);
    }

    parameterDefs.clear();
    parameterDefs.reserve(static_cast<size_t>(parametersSec.count));
    stream.Seek(parametersSec.offset);
    const int paramStride = SectionStride(parametersSec);
    for (int i = 0; i < parametersSec.count; ++i) {
        const size_t pos = stream.Position;
        ParamDef d;
        d.nameIndex = stream.ReadU32();
        if (version < 111.0) {
            d.token = stream.ReadU32();
            d.typeIndex = ReadMetadataIndex(stream, ix.typeIndex);
        }
        finishRecord(pos, paramStride, "parameter", i);
        parameterDefs.push_back(d);
    }

    nestedTypeIndices = ReadMetadataIndexArray(stream, nestedSec, ix.typeDef);
    interfaceIndices = ReadMetadataIndexArray(stream, interfacesSec, ix.typeIndex);

    fieldDefaultValues.clear();
    fieldDefaultByIndex.clear();
    stream.Seek(fieldDefaultValuesSec.offset);
    const int fdvStride = SectionStride(fieldDefaultValuesSec);
    for (int i = 0; i < fieldDefaultValuesSec.count; ++i) {
        const size_t pos = stream.Position;
        FieldDefaultValue v;
        v.fieldIndex = ReadMetadataIndex(stream, ix.field);
        v.typeIndex = ReadMetadataIndex(stream, ix.typeIndex);
        v.dataIndex = ReadMetadataIndex(stream, ix.defaultValueData);
        finishRecord(pos, fdvStride, "fieldDefaultValue", i);
        fieldDefaultValues.push_back(v);
        fieldDefaultByIndex[v.fieldIndex] = v;
    }

    stringLiterals.clear();
    stream.Seek(stringLiteralsSec.offset);
    for (int i = 0; i < stringLiteralsSec.count; ++i) {
        StringLiteral s;
        s.dataIndex = stream.ReadI32();
        s.length = 0;
        stringLiterals.push_back(s);
    }
    for (size_t i = 0; i + 1 < stringLiterals.size(); ++i) {
        const int32_t len = stringLiterals[i + 1].dataIndex - stringLiterals[i].dataIndex;
        stringLiterals[i].length = len > 0 ? static_cast<uint32_t>(len) : 0;
    }
    if (!stringLiterals.empty()) stringLiterals.pop_back(); // trailing sentinel

    genericContainers.clear();
    genericParameters.clear();
    const int gcStride = SectionStride(genericContainersSec);
    if (genericContainersSec.count > 0 && gcStride > 0) {
        genericContainers.reserve(static_cast<size_t>(genericContainersSec.count));
        stream.Seek(genericContainersSec.offset);
        for (int i = 0; i < genericContainersSec.count; ++i) {
            const size_t pos = stream.Position;
            GenericContainer gc;
            gc.ownerIndex = stream.ReadI32();
            if (version >= 106.0) {
                gc.type_argc = stream.ReadU16();
                gc.is_method = stream.ReadU8();
                const int prefix = 7;
                const int tail = ix.genericParameter;
                if (gcStride > prefix + tail) {
                    stream.Seek(pos + static_cast<size_t>(gcStride - tail));
                }
            } else {
                gc.type_argc = stream.ReadI32();
                gc.is_method = stream.ReadI32();
            }
            gc.genericParameterStart = ReadMetadataIndex(stream, ix.genericParameter);
            finishRecord(pos, gcStride, "genericContainer", i);
            genericContainers.push_back(gc);
        }
    }

    const int gpStride = SectionStride(genericParamsSec);
    if (genericParamsSec.count > 0 && gpStride > 0) {
        genericParameters.reserve(static_cast<size_t>(genericParamsSec.count));
        stream.Seek(genericParamsSec.offset);
        for (int i = 0; i < genericParamsSec.count; ++i) {
            const size_t pos = stream.Position;
            GenericParameter gp;
            gp.ownerIndex = ReadMetadataIndex(stream, ix.genericContainer);
            gp.nameIndex = stream.ReadU32();
            gp.constraintsStart = stream.ReadI16();
            gp.constraintsCount = stream.ReadI16();
            gp.num = stream.ReadU16();
            gp.flags = stream.ReadU16();
            finishRecord(pos, gpStride, "genericParameter", i);
            genericParameters.push_back(gp);
        }
    }
}
} // namespace static_dump
