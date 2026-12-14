#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace static_dump {

class BinaryStream {
public:
    std::vector<uint8_t> data;
    size_t Position = 0;
    double Version = 0;
    bool Is32Bit = false;

    explicit BinaryStream(std::vector<uint8_t> buf) : data(std::move(buf)) {}

    size_t Length() const { return data.size(); }
    size_t PointerSize() const { return Is32Bit ? 4u : 8u; }

    void Seek(size_t pos) {
        if (pos > data.size()) throw std::runtime_error("seek past end");
        Position = pos;
    }

    template <typename T>
    T Read() {
        if (Position + sizeof(T) > data.size()) throw std::runtime_error("read past end");
        T v{};
        std::memcpy(&v, data.data() + Position, sizeof(T));
        Position += sizeof(T);
        return v;
    }

    uint8_t ReadU8() { return Read<uint8_t>(); }
    int16_t ReadI16() { return Read<int16_t>(); }
    uint16_t ReadU16() { return Read<uint16_t>(); }
    uint32_t ReadU32() { return Read<uint32_t>(); }
    uint64_t ReadU64() { return Read<uint64_t>(); }
    int32_t ReadI32() { return Read<int32_t>(); }
    int64_t ReadI64() { return Read<int64_t>(); }

    uint64_t ReadUIntPtr() {
        return Is32Bit ? static_cast<uint64_t>(ReadU32()) : ReadU64();
    }

    int64_t ReadIntPtr() {
        return Is32Bit ? static_cast<int64_t>(ReadI32()) : ReadI64();
    }

    std::vector<uint8_t> ReadBytes(size_t n) {
        if (Position + n > data.size()) throw std::runtime_error("read bytes past end");
        std::vector<uint8_t> out(data.begin() + static_cast<std::ptrdiff_t>(Position),
                                 data.begin() + static_cast<std::ptrdiff_t>(Position + n));
        Position += n;
        return out;
    }

    std::string ReadStringToNull(size_t offset) const {
        if (offset >= data.size()) return {};
        size_t end = offset;
        while (end < data.size() && data[end] != 0) ++end;
        return std::string(reinterpret_cast<const char*>(data.data() + offset), end - offset);
    }

    // IL2CPP compressed unsigned int (Unity BinaryReaderExtensions encoding).
    //   0xxxxxxx                     1 byte
    //   10xxxxxx xxxxxxxx            2 bytes
    //   110xxxxx + 3 bytes (BE)      4 bytes (first byte carries the high bits)
    //   0xF0 + raw uint32 (LE)       5 bytes
    //   0xFE / 0xFF                  special values (UInt32.Max - 1 / UInt32.Max)
    // Returns false when the buffer is too short. `used` is bytes consumed.
    static bool DecodeCompressedUInt32(const uint8_t* p, size_t avail, uint32_t& out, size_t& used) {
        out = 0;
        used = 0;
        if (!p || avail == 0) return false;
        const uint32_t b = p[0];
        if ((b & 0x80u) == 0) { out = b; used = 1; return true; }
        if ((b & 0xC0u) == 0x80u) {
            if (avail < 2) return false;
            out = ((b & ~0x80u) << 8) | static_cast<uint32_t>(p[1]);
            used = 2;
            return true;
        }
        if ((b & 0xE0u) == 0xC0u) {
            if (avail < 4) return false;
            out = ((b & ~0xC0u) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
                  (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
            used = 4;
            return true;
        }
        if (b == 0xF0u) {
            if (avail < 5) return false;
            out = static_cast<uint32_t>(p[1]) | (static_cast<uint32_t>(p[2]) << 8) |
                  (static_cast<uint32_t>(p[3]) << 16) | (static_cast<uint32_t>(p[4]) << 24);
            used = 5;
            return true;
        }
        if (b == 0xFEu) { out = 0xFFFFFFFEu; used = 1; return true; }
        if (b == 0xFFu) { out = 0xFFFFFFFFu; used = 1; return true; }
        return false;
    }

    static int32_t DecodeCompressedInt32Value(uint32_t encoded) {
        if (encoded == 0xFFFFFFFFu) return INT32_MIN;
        const uint32_t unsignedValue = encoded >> 1;
        if (encoded & 1u) return -static_cast<int32_t>(unsignedValue) - 1;
        return static_cast<int32_t>(unsignedValue);
    }

    uint32_t ReadCompressedUInt32() {
        if (Position >= data.size()) throw std::runtime_error("read past end");
        uint32_t v = 0;
        size_t used = 0;
        if (!DecodeCompressedUInt32(data.data() + Position, data.size() - Position, v, used))
            throw std::runtime_error("bad compressed integer");
        Position += used;
        return v;
    }

    int32_t ReadCompressedInt32() {
        return DecodeCompressedInt32Value(ReadCompressedUInt32());
    }

    bool InRange(size_t off, size_t n) const {
        return off <= data.size() && n <= data.size() - off;
    }
};

inline bool InVersion(double v, double minV, double maxV) {
    return v + 1e-9 >= minV && v <= maxV + 1e-9;
}

} // namespace static_dump
