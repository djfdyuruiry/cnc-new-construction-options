#include "legacy_cursor.h"

#include <cstring>
#include <string>

namespace LegacySaveParser {

void LegacyCursor::Seek(std::size_t absolute_position)
{
    if (absolute_position > Data.size()) {
        throw LegacyCursorError("LegacyCursor::Seek past end of buffer");
    }
    Position = absolute_position;
}

void LegacyCursor::Require(std::size_t count) const
{
    if (Remaining() < count) {
        throw LegacyCursorError("LegacyCursor: read past end of buffer");
    }
}

uint8_t LegacyCursor::Read_Unsigned_8()
{
    Require(1);
    return static_cast<uint8_t>(Data[Position++]);
}

int8_t LegacyCursor::Read_Signed_8()
{
    return static_cast<int8_t>(Read_Unsigned_8());
}

uint16_t LegacyCursor::Read_Unsigned_16()
{
    Require(2);
    uint16_t value = static_cast<uint16_t>(Read_Unsigned_Little_Endian(Data.data() + Position, Remaining(), 0, 2));
    Position += 2;
    return value;
}

int16_t LegacyCursor::Read_Signed_16()
{
    return static_cast<int16_t>(Read_Unsigned_16());
}

uint32_t LegacyCursor::Read_Unsigned_32()
{
    Require(4);
    uint32_t value = static_cast<uint32_t>(Read_Unsigned_Little_Endian(Data.data() + Position, Remaining(), 0, 4));
    Position += 4;
    return value;
}

int32_t LegacyCursor::Read_Signed_32()
{
    return static_cast<int32_t>(Read_Unsigned_32());
}

float LegacyCursor::Read_Float_32()
{
    uint32_t bits = Read_Unsigned_32();
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool LegacyCursor::Read_Bool_8()
{
    return Read_Unsigned_8() != 0;
}

bool LegacyCursor::Read_Bool_32()
{
    return Read_Unsigned_32() != 0;
}

std::string_view LegacyCursor::Read_Bytes(std::size_t count)
{
    Require(count);
    std::string_view view(reinterpret_cast<const char*>(Data.data() + Position), count);
    Position += count;
    return view;
}

std::vector<std::byte> LegacyCursor::Read_Raw_Block(std::size_t count)
{
    Require(count);
    std::vector<std::byte> block(Data.begin() + static_cast<std::ptrdiff_t>(Position),
                                  Data.begin() + static_cast<std::ptrdiff_t>(Position + count));
    Position += count;
    return block;
}

std::string LegacyCursor::Read_CString(std::size_t max_length)
{
    std::string_view view = Read_Bytes(max_length);
    std::size_t end = view.find('\0');
    return std::string(view.substr(0, end == std::string_view::npos ? view.size() : end));
}

uint64_t LegacyCursor::Read_Unsigned_Little_Endian(const std::byte* block, std::size_t block_size, std::size_t offset, uint32_t size)
{
    if (offset > block_size || size > block_size - offset) {
        throw LegacyCursorError("LegacyCursor::Read_Unsigned_Little_Endian past end of block");
    }
    uint64_t value = 0;
    for (uint32_t i = 0; i < size; ++i) {
        value |= static_cast<uint64_t>(std::to_integer<uint8_t>(block[offset + i])) << (8 * i);
    }
    return value;
}

int64_t LegacyCursor::Read_Signed_Little_Endian(const std::byte* block, std::size_t block_size, std::size_t offset, uint32_t size)
{
    uint64_t unsigned_value = Read_Unsigned_Little_Endian(block, block_size, offset, size);
    if (size > 0 && (unsigned_value & (uint64_t{1} << (size * 8 - 1)))) {
        unsigned_value |= ~uint64_t{0} << (size * 8);
    }
    return static_cast<int64_t>(unsigned_value);
}

} // namespace LegacySaveParser
