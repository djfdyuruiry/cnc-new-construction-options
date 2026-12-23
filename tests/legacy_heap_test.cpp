// Standalone test for the legacy binary heap decoder (no game linkage).
// Builds a synthetic heap in the legacy framing (count, idx, size prefix,
// raw block incl. 4-byte vtable) and verifies schema-driven decoding,
// enum mapping, target pass-through, size-prefix assertion and EOF bounds.

#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>

#include <nlohmann/json.hpp>

#include "legacy-save-parser/legacy_cursor.h"
#include "legacy-save-parser/legacy_heap_reader.h"

namespace {

using namespace LegacySaveParser;

std::vector<std::byte> Heap_Buffer()
{
    // Object: vtable(4) | int32 Health=80 | HousesType ordinal 1 | int32 Target=0x01000002 | bool32 Active=1
    std::vector<std::byte> buffer;
    auto put_u32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) buffer.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFF));
    };
    auto put_i32 = [&](int32_t v) { put_u32(static_cast<uint32_t>(v)); };
    put_i32(1);   // count
    put_i32(7);   // heap index
    put_i32(20);  // size prefix == total_size
    put_u32(0xDEADBEEFu); // vtable
    put_i32(80);  // Health
    buffer.push_back(static_cast<std::byte>(1)); // House ordinal (Int8 enum)
    buffer.insert(buffer.end(), 3, std::byte{0}); // padding to next int32 boundary
    put_i32(0x00004005); // coded pointer slot: legacy TARGET kind=4 (BUILDING), value=5
    put_u32(1);  // Active (Bool32)
    return buffer;
}

ClassLayout Test_Layout()
{
    ClassLayout layout;
    layout.name = "TestClass";
    layout.total_size = 20;
    layout.vtable_size = 4;
    layout.fields = {
        {8, 4, FieldKind::Int32, "Health", "", 0, FieldKind::Int32, {}, std::nullopt},
        {12, 1, FieldKind::Enum, "House", "HousesType", 0, FieldKind::Int32, {}, std::nullopt},
        {16, 4, FieldKind::CodedPointer, "TargetRef", "", 0, FieldKind::Int32, {}, std::nullopt},
    };
    // Active is at offset 16? No: block is vtable(4) Health(4) House(1) pad(3) Target(4) Active(4) = 20.
    // Correct offsets: Health=4, House=8, Target=12, Active=16.
    layout.fields[0].offset = 4;
    layout.fields[1].offset = 8;
    layout.fields[2].offset = 12;
    layout.fields.push_back({16, 4, FieldKind::Bool, "Active", "", 0, FieldKind::Int32, {}, std::nullopt});
    return layout;
}

LegacySchema Test_Schema()
{
    LegacySchema schema;
    schema.savegame_version = 0x1234;
    schema.enums.push_back({"HousesType", {"NONE", "GOOD", "BAD"}, {}, "NONE"});
    return schema;
}

void Test_Decode_Heap()
{
    auto buffer = Heap_Buffer();
    std::span<const std::byte> span(buffer.data(), buffer.size());
    LegacyCursor cursor(span);
    std::vector<std::string> warnings;
    auto heap = Read_Heap(cursor, Test_Layout(), Test_Schema(),
                          [&](const std::string& w) { warnings.push_back(w); });
    assert(cursor.At_End());
    assert(heap.contains("7"));
    assert(heap["7"]["Health"] == 80);
    assert(heap["7"]["House"] == "GOOD");
    assert(heap["7"]["TargetRef"] == 0x04000005); // re-encoded: (kind 4 << 24) | 5
    assert(heap["7"]["Active"] == true);
    std::cout << "decode heap OK\n";
}

void Test_Size_Prefix_Mismatch_Warns_But_Uses_File_Framing()
{
    // The size prefix is ground truth for how many bytes an object occupies
    // (the generated schema can be off by a byte, e.g. MouseClass); a
    // mismatch warns but decoding continues with the file's framing.
    auto buffer = Heap_Buffer();
    buffer[8] = static_cast<std::byte>(19); // corrupt size prefix low byte
    std::span<const std::byte> span(buffer.data(), buffer.size());
    LegacyCursor cursor(span);
    std::vector<std::string> warnings;
    auto heap = Read_Heap(cursor, Test_Layout(), Test_Schema(),
                          [&](const std::string& w) { warnings.push_back(w); });
    assert(heap["7"]["Health"] == 80);
    // The 19-byte block is one byte short of the layout's trailing
    // 4-byte Active field: it now defaults (with a warning) instead
    // of reading past the block.
    assert(heap["7"].contains("Active") && heap["7"]["Active"] == false);
    assert(warnings.size() == 2);
    std::cout << "size-prefix warning OK\n";
}

void Test_Enum_Out_Of_Range_Uses_Default_And_Warns()
{
    auto buffer = Heap_Buffer();
    buffer[20] = static_cast<std::byte>(9); // House byte: block offset 8 + header 12
    std::span<const std::byte> span(buffer.data(), buffer.size());
    LegacyCursor cursor(span);
    std::vector<std::string> warnings;
    auto heap = Read_Heap(cursor, Test_Layout(), Test_Schema(),
                          [&](const std::string& w) { warnings.push_back(w); });
    assert(heap["7"]["House"] == "NONE");
    assert(!warnings.empty());
    std::cout << "enum fallback OK\n";
}

void Test_Oversized_Field_Defaults_Instead_Of_Reading_Past_Block()
{
    // Schema describes a trailing field the file's block never had
    // (retail BulletClass is 60 bytes; the patched source adds a
    // 4-byte IsLocked bitfield group at offset 60). Decoding must
    // default it, not read whatever follows the block in memory.
    auto buffer = Heap_Buffer(); // size prefix 20, block is 20 bytes
    auto layout = Test_Layout();
    layout.total_size = 24; // schema claims the extra field exists
    layout.fields.push_back({18, 4, FieldKind::Bool, "Extra", "", 0, FieldKind::Int32, {}, std::nullopt});
    std::span<const std::byte> span(buffer.data(), buffer.size());
    LegacyCursor cursor(span);
    std::vector<std::string> warnings;
    auto heap = Read_Heap(cursor, layout, Test_Schema(),
                          [&](const std::string& w) { warnings.push_back(w); });
    assert(heap["7"]["Health"] == 80);
    assert(heap["7"].contains("Extra") && heap["7"]["Extra"] == false);
    assert(!warnings.empty());
    std::cout << "oversized field defaults OK\n";
}

} // namespace

int main()
{
    Test_Decode_Heap();
    Test_Size_Prefix_Mismatch_Warns_But_Uses_File_Framing();
    Test_Enum_Out_Of_Range_Uses_Default_And_Warns();
    Test_Oversized_Field_Defaults_Instead_Of_Reading_Past_Block();
    std::cout << "legacy_heap_test: all passed\n";
    return 0;
}
