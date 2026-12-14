#define _CRT_SECURE_NO_WARNINGS
#include "metadata.h"
#include <stdexcept>
#include <sstream>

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

int Metadata::indexWidthFromCount(int count) const {
    if (count < 0) count = 0;
    if (count <= 0xFF) return 1;
    if (count <= 0xFFFF) return 2;
    return 4;
}

int32_t Metadata::ReadIndex(int width) {
    if (width == 1) return static_cast<int32_t>(stream.ReadU8());
    if (width == 2) return static_cast<int32_t>(stream.ReadU16());
    return stream.ReadI32();
}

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
        throw std::runtime_error("not a valid global-metadata.dat (bad sanity)");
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
    readSection(); // events
    readSection(); // properties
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
    readSection(); // interfaceOffsets
    const SectionMeta typeDefinitionsSec = readSection();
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
        // minStride = smallest possible record size; count*minStride must fit in the section.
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
        checkSec(methodsSec, "methods", 28);
        checkSec(fieldDefaultValuesSec, "fieldDefaultValues", 9);
        checkSec(parametersSec, "parameters", 9);
        checkSec(fieldsSec, "fields", 9);
        checkSec(nestedSec, "nestedTypes", 1);
        checkSec(interfacesSec, "interfaces", 1);
        checkSec(typeDefinitionsSec, "typeDefinitions", 76);
        checkSec(imagesSec, "images", 36);
    }

    stringOffset = stringsSec.offset;
    defaultValueDataOffset = defaultDataSec.offset;
    stringLiteralDataOffset = stringLiteralDataSec.offset;

    // v38+ stores some indices (TypeDefinitionIndex, GenericContainerIndex, ...) in the
    // smallest integer that fits their table, so record sizes vary per game. Section
    // size / count gives the exact record size; the widths are solved from it and every
    // table is re-checked against its stride after the first record.
    auto strideOf = [](const SectionMeta& s) -> int {
        if (s.count <= 0 || s.sectionSize <= 0 || s.sectionSize % s.count != 0) return 0;
        return s.sectionSize / s.count;
    };
    auto validWidth = [](int w) { return w == 1 || w == 2 || w == 4; };
    auto layoutError = [&](const char* what) {
        std::ostringstream os;
        os << "unsupported v" << static_cast<int>(version) << " metadata layout: " << what
           << " (record sizes: typeDef=" << strideOf(typeDefinitionsSec)
           << " method=" << strideOf(methodsSec)
           << " image=" << strideOf(imagesSec)
           << " genericParam=" << strideOf(genericParamsSec) << ")";
        throw std::runtime_error(os.str());
    };

    // typeDef: 80 bytes of fixed fields + the GenericContainerIndex.
    const int gcW = strideOf(typeDefinitionsSec) - 80;
    // method: 28 fixed + declaringType (TypeDefinitionIndex) + genericContainer.
    const int tdW = strideOf(methodsSec) - 28 - gcW;
    // image: 32 fixed + typeStart (TypeDefinitionIndex) + exportedTypeStart.
    const int exW = strideOf(imagesSec) - 32 - tdW;
    // genericParameter: owner(GenericContainerIndex) + name 4 + constraintsStart + 6.
    const int gpW = genericParamsSec.count > 0 ? strideOf(genericParamsSec) - 10 - gcW : 2;
    if (!validWidth(gcW) || !validWidth(tdW) || !validWidth(exW) || (genericParamsSec.count > 0 && !validWidth(gpW)))
        layoutError("could not derive index widths");

    // Compact indices store -1 as all ones in their own width.
    auto readCompact = [&](int width) -> int32_t {
        if (width == 1) { const uint8_t v = stream.ReadU8(); return v == 0xFF ? -1 : v; }
        if (width == 2) { const uint16_t v = stream.ReadU16(); return v == 0xFFFF ? -1 : v; }
        return stream.ReadI32();
    };
    auto checkStride = [&](const SectionMeta& sec, const char* what, size_t startPos) {
        const int stride = strideOf(sec);
        if (stride && stream.Position - startPos != static_cast<size_t>(stride)) layoutError(what);
    };

    images.clear();
    images.reserve(imagesSec.count);
    stream.Seek(imagesSec.offset);
    for (int i = 0; i < imagesSec.count; ++i) {
        const size_t pos = stream.Position;
        ImageDef d;
        d.nameIndex = stream.ReadU32();
        d.assemblyIndex = stream.ReadI32();
        d.typeStart = readCompact(tdW);
        d.typeCount = stream.ReadU32();
        d.exportedTypeStart = readCompact(exW);
        d.exportedTypeCount = stream.ReadU32();
        d.entryPointIndex = stream.ReadI32();
        d.token = stream.ReadU32();
        d.customAttributeStart = stream.ReadI32();
        d.customAttributeCount = stream.ReadU32();
        if (i == 0) checkStride(imagesSec, "image", pos);
        images.push_back(d);
    }

    typeDefs.clear();
    typeDefs.reserve(typeDefinitionsSec.count);
    stream.Seek(typeDefinitionsSec.offset);
    for (int i = 0; i < typeDefinitionsSec.count; ++i) {
        const size_t pos = stream.Position;
        TypeDef d;
        d.nameIndex = stream.ReadU32();
        d.namespaceIndex = stream.ReadU32();
        d.byvalTypeIndex = stream.ReadI32();
        d.declaringTypeIndex = stream.ReadI32();
        d.parentIndex = stream.ReadI32();
        d.genericContainerIndex = readCompact(gcW);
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
        d.token = stream.ReadU32();
        if (i == 0) checkStride(typeDefinitionsSec, "typeDefinition", pos);
        typeDefs.push_back(d);
    }

    methodDefs.clear();
    methodDefs.reserve(methodsSec.count);
    stream.Seek(methodsSec.offset);
    for (int i = 0; i < methodsSec.count; ++i) {
        const size_t pos = stream.Position;
        MethodDef d;
        d.nameIndex = stream.ReadU32();
        d.declaringType = readCompact(tdW);
        d.returnType = stream.ReadI32();
        stream.ReadI32(); // returnParameterToken
        d.parameterStart = stream.ReadI32();
        d.genericContainerIndex = readCompact(gcW);
        d.token = stream.ReadU32();
        d.flags = stream.ReadU16();
        d.iflags = stream.ReadU16();
        d.slot = stream.ReadU16();
        d.parameterCount = stream.ReadU16();
        if (i == 0) checkStride(methodsSec, "method", pos);
        methodDefs.push_back(d);
    }

    fieldDefs.clear();
    fieldDefs.reserve(fieldsSec.count);
    stream.Seek(fieldsSec.offset);
    for (int i = 0; i < fieldsSec.count; ++i) {
        FieldDef d;
        d.nameIndex = stream.ReadU32();
        d.typeIndex = stream.ReadI32();
        d.token = stream.ReadU32();
        fieldDefs.push_back(d);
    }

    parameterDefs.clear();
    parameterDefs.reserve(parametersSec.count);
    stream.Seek(parametersSec.offset);
    for (int i = 0; i < parametersSec.count; ++i) {
        ParamDef d;
        d.nameIndex = stream.ReadU32();
        d.token = stream.ReadU32();
        d.typeIndex = stream.ReadI32();
        parameterDefs.push_back(d);
    }

    nestedTypeIndices.clear();
    stream.Seek(nestedSec.offset);
    for (int i = 0; i < nestedSec.count; ++i) nestedTypeIndices.push_back(stream.ReadI32());

    interfaceIndices.clear();
    stream.Seek(interfacesSec.offset);
    for (int i = 0; i < interfacesSec.count; ++i) interfaceIndices.push_back(stream.ReadI32());

    fieldDefaultValues.clear();
    fieldDefaultByIndex.clear();
    stream.Seek(fieldDefaultValuesSec.offset);
    for (int i = 0; i < fieldDefaultValuesSec.count; ++i) {
        FieldDefaultValue v;
        v.fieldIndex = stream.ReadI32();
        v.typeIndex = stream.ReadI32();
        v.dataIndex = stream.ReadI32();
        fieldDefaultValues.push_back(v);
        fieldDefaultByIndex[v.fieldIndex] = v;
    }

    // String literals: one offset per literal plus a trailing sentinel; length = next - this.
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
    if (!stringLiterals.empty()) stringLiterals.pop_back(); // sentinel

    // Generic parameters have a 14-byte record here: owner and constraintsStart are compact.
    LoadGenericTables(*this, genericContainersSec.offset, genericContainersSec.sectionSize,
                      genericParamsSec.offset, genericParamsSec.sectionSize, gcW, gpW);
}
} // namespace static_dump
