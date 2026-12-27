#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

/**
 * Bounds-checked little-endian cursor over an in-memory buffer.
 *
 * Legacy saves are 32-bit little-endian Win32 dumps regardless of host ABI,
 * so all reads decode explicitly instead of memcpy-ing into host types.
 * Every read throws LegacyCursorError on truncation; callers convert that
 * into a failed load rather than misaligning subsequent sections.
 */
namespace LegacySaveParser {

class LegacyCursorError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

class LegacyCursor
{
public:
    explicit LegacyCursor(std::span<const std::byte> data) : Data(data) {}

    std::size_t Get_Position() const { return Position; }
    std::size_t Size() const { return Data.size(); }
    bool At_End() const { return Position >= Data.size(); }
    std::size_t Remaining() const { return Data.size() - Position; }

    void Seek(std::size_t absolute_position);

    uint8_t Read_Unsigned_8();
    int8_t Read_Signed_8();
    uint16_t Read_Unsigned_16();
    int16_t Read_Signed_16();
    uint32_t Read_Unsigned_32();
    int32_t Read_Signed_32();
    float Read_Float_32();
    bool Read_Bool_8(); // one byte, non-zero is true
    bool Read_Bool_32(); // 4-byte bool as written by file.Write(&bool, sizeof(bool))
    std::string_view Read_Bytes(std::size_t count);
    std::vector<std::byte> Read_Raw_Block(std::size_t count);
    std::string Read_CString(std::size_t max_length); // NUL-trimmed, max_length bytes consumed

    /**
     * Decode a scalar of the given size from a raw block at an offset.
     * Throws LegacyCursorError when the read would run past block_size:
     * schema layouts can describe fields a shipped binary never had
     * (e.g. BulletClass::IsLocked exists in the patched source but not
     * in retail saves), and decoding must default those, not read
     * whatever follows the block in memory.
     */
    static uint64_t Read_Unsigned_Little_Endian(const std::byte* block, std::size_t block_size, std::size_t offset, uint32_t size);
    static int64_t Read_Signed_Little_Endian(const std::byte* block, std::size_t block_size, std::size_t offset, uint32_t size);

private:
    void Require(std::size_t count) const;
    std::span<const std::byte> Data;
    std::size_t Position = 0;
};

} // namespace LegacySaveParser
