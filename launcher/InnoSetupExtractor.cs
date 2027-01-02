using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace InnoSetupExtractor
{
    /// <summary>
    /// Extracts files from an unencrypted, single-slice Inno Setup 5.5.0 (unicode)
    /// installer. Version-locked port of the relevant innoextract loaders
    /// (dscharrer/innoextract, zlib licence). Supports only the LZMA1 and
    /// stored chunk compressions used by that installer format.
    /// </summary>
    public class InnoSetupPackage : IDisposable
    {
        public readonly record struct DataEntry(
            uint FirstSlice, uint LastSlice, uint Offset,
            ulong FileOffset, ulong FileSize, ulong ChunkSize,
            ulong Compression);

        public string Name { get; }
        public IEnumerable<string> Contents => index.Keys;

        private readonly byte[] data;
        private readonly Dictionary<string, (string Destination, DataEntry Entry)> index;
        private readonly Dictionary<(uint Offset, ulong ChunkSize), byte[]> chunkCache = new();
        private long dataOffset;

        public InnoSetupPackage(Stream stream, string filename)
        {
            Name = filename;
            data = new byte[stream.Length];
            using (var ms = new MemoryStream(data))
            {
                stream.CopyTo(ms);
            }

            var reader = new Reader(data);
            var (headerOffset, dataOffset) = ParseOffsets(reader);
            this.dataOffset = dataOffset;

            reader.Position = headerOffset;
            var versionString = Encoding.ASCII.GetString(reader.ReadBytes(64)).TrimEnd('\0');
            if (versionString != "Inno Setup Setup Data (5.5.0) (u)")
                throw new InvalidDataException($"Unsupported Inno Setup version: {versionString}");

            var primary = ReadBlock(reader);
            var primaryReader = new Reader(primary);
            var header = ParseHeader(primaryReader);

            ParseLanguages(primaryReader, header.LanguageCount);
            ParseMessages(primaryReader, header.MessageCount);
            ParsePermissions(primaryReader, header.PermissionCount);
            ParseTypes(primaryReader, header.TypeCount);
            ParseComponents(primaryReader, header.ComponentCount);
            ParseTasks(primaryReader, header.TaskCount);
            ParseDirectories(primaryReader, header.DirectoryCount);
            var files = ParseFiles(primaryReader, header.FileCount);
            ParseIcons(primaryReader, header.IconCount);
            ParseIniEntries(primaryReader, header.IniEntryCount);
            ParseRegistryEntries(primaryReader, header.RegistryEntryCount);
            ParseDeleteEntries(primaryReader, header.DeleteEntryCount);
            ParseDeleteEntries(primaryReader, header.UninstallDeleteEntryCount);
            ParseRunEntries(primaryReader, header.RunEntryCount);
            ParseRunEntries(primaryReader, header.UninstallRunEntryCount);
            primaryReader.ReadBinaryString(); // wizard image
            primaryReader.ReadBinaryString(); // small wizard image
            if (primaryReader.Position != primary.Length)
                throw new InvalidDataException("Primary setup header block not consumed exactly");

            var secondary = ReadBlock(reader);
            var secondaryReader = new Reader(secondary);
            var dataEntries = new List<DataEntry>();
            for (var i = 0; i < header.DataEntryCount; i++)
                dataEntries.Add(ParseDataEntry(secondaryReader, header.Compression));
            if (secondaryReader.Position != secondary.Length)
                throw new InvalidDataException("Secondary setup header block not consumed exactly");

            index = new Dictionary<string, (string, DataEntry)>(files.Count);
            for (var i = 0; i < files.Count; i++)
            {
                var destination = files[i];
                var baseName = destination.Split('\\')[^1];
                index[baseName] = (destination, dataEntries[i]);
            }
        }

        public Stream? GetStream(string filename)
        {
            if (!index.TryGetValue(filename, out var entry))
                return null;

            var blob = DecompressChunk(entry.Entry);
            var slice = new byte[checked((int)entry.Entry.FileSize)];
            Array.Copy(blob, checked((int)entry.Entry.FileOffset), slice, 0, slice.Length);
            return new MemoryStream(slice);
        }

        public bool Contains(string filename)
        {
            return index.ContainsKey(filename);
        }

        public void Dispose()
        {
            GC.SuppressFinalize(this);
        }

        private byte[] DecompressChunk(DataEntry entry)
        {
            if (entry.FirstSlice != 0 || entry.LastSlice != 0)
                throw new InvalidDataException("Multi-slice installers are not supported");

            // Many files share one chunk; decompress it once.
            var cacheKey = (entry.Offset, entry.ChunkSize);
            if (chunkCache.TryGetValue(cacheKey, out var cached))
                return cached;

            var decompressed = DecompressChunkUncached(entry);
            chunkCache[cacheKey] = decompressed;
            return decompressed;
        }

        private byte[] DecompressChunkUncached(DataEntry entry)
        {
            var start = checked((int)(dataOffset + entry.Offset));
            if (data[start] != (byte)'z' || data[start + 1] != (byte)'l' ||
                data[start + 2] != (byte)'b' || data[start + 3] != 0x1a)
                throw new InvalidDataException("Bad file chunk magic");

            var payload = new byte[entry.ChunkSize];
            Array.Copy(data, start + 4, payload, 0, (int)entry.ChunkSize);

            if (entry.Compression == 0)
                return payload;

            if (entry.Compression != 3) // stored_compression_method_3: 3 = LZMA1
                throw new NotSupportedException($"Unsupported chunk compression {entry.Compression}");
            return LzmaDecode(payload);
        }

        private byte[] LzmaDecode(byte[] stream)
        {
            // stream starts with the 5-byte LZMA1 header: 1 props byte + 4-byte dictionary size
            var decoder = new SevenZip.Compression.LZMA.Decoder();
            decoder.SetDecoderProperties(stream[..5]);
            using var input = new MemoryStream(stream, 5, stream.Length - 5);
            using var output = new MemoryStream();
            decoder.Code(input, output, input.Length, -1, null);
            return output.ToArray();
        }

        private byte[] ReadBlock(Reader reader)
        {
            reader.Skip(4); // block CRC
            var storedSize = reader.ReadUInt32();
            var flag = reader.ReadByte();
            var payload = reader.ReadBytes(storedSize);

            // payload is made of 4096-byte chunks, each preceded by a CRC32
            var reassembled = new MemoryStream();
            var pos = 0;
            while (pos < payload.Length)
            {
                var expectedCrc = BitConverter.ToUInt32(payload, pos);
                pos += 4;
                var length = Math.Min(4096, payload.Length - pos);
                var chunk = payload.AsSpan(pos, length);
                if (Crc32(chunk) != expectedCrc)
                    throw new InvalidDataException("Setup header block CRC mismatch");
                reassembled.Write(chunk);
                pos += length;
            }

            var raw = reassembled.ToArray();
            if (flag == 0)
                return raw;
            if (flag != 1)
                throw new NotSupportedException($"Unsupported setup header block compression flag {flag}");
            return LzmaDecode(raw);
        }

        private (long HeaderOffset, long DataOffset) ParseOffsets(Reader reader)
        {
            // PE resource 11111 (Inno Setup >= 5.1.5): walk the .rsrc directory
            var pe = reader.ReadUInt32At(0x3c);
            var numberOfSections = reader.ReadUInt16At(pe + 6);
            var optionalSize = reader.ReadUInt16At(pe + 20);
            var optional = pe + 24;
            var rsrcVa = reader.ReadUInt32At(optional + 96 + 2 * 8);

            var sections = new List<(uint Va, uint VirtualSize, uint RawPtr, uint RawSize)>();
            for (var i = 0; i < numberOfSections; i++)
            {
                var off = pe + 24 + optionalSize + i * 40;
                // VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData
                sections.Add((reader.ReadUInt32At(off + 12), reader.ReadUInt32At(off + 8),
                              reader.ReadUInt32At(off + 20), reader.ReadUInt32At(off + 16)));
            }

            uint VaToOffset(uint va)
            {
                foreach (var (sectionVa, virtualSize, rawPtr, rawSize) in sections)
                {
                    if (va >= sectionVa && va < sectionVa + Math.Max(virtualSize, rawSize))
                        return rawPtr + (va - sectionVa);
                }
                throw new InvalidDataException($"VA {va:X} not mapped");
            }

            (uint Name, uint Target)[] ReadDirectory(long off)
            {
                var count = reader.ReadUInt16At(off + 12) + reader.ReadUInt16At(off + 14);
                var entries = new (uint, uint)[count];
                for (var i = 0; i < count; i++)
                {
                    entries[i] = (reader.ReadUInt32At(off + 16 + i * 8),
                                  reader.ReadUInt32At(off + 20 + i * 8));
                }
                return entries;
            }

            void Walk(long off, List<uint> path, Action<List<uint>, long> found)
            {
                foreach (var (name, target) in ReadDirectory(off))
                {
                    path.Add(name);
                    if ((target & 0x80000000) != 0)
                    {
                        Walk(VaToOffset(rsrcVa) + (target & 0x7fffffff), path, found);
                    }
                    else
                    {
                        // leaf: IMAGE_RESOURCE_DATA_ENTRY, first field is the data VA
                        var entryOff = VaToOffset(rsrcVa) + target;
                        found(path, VaToOffset(reader.ReadUInt32At(entryOff)));
                    }
                    path.RemoveAt(path.Count - 1);
                }
            }

            (long HeaderOffset, long DataOffset)? result = null;
            Walk(VaToOffset(rsrcVa), new List<uint>(), (path, dataOff) =>
            {
                if (path.Count == 3 && path[0] == 10 && path[1] == 11111)
                {
                    var p = dataOff;
                    ReadOnlySpan<byte> magic = [0x72, 0x44, 0x6C, 0x50, 0x74, 0x53,
                                                0xCD, 0xE6, 0xD7, 0x7B, 0x0B, 0x2A];
                    if (!data.AsSpan((int)p, 12).SequenceEqual(magic))
                        throw new InvalidDataException("Bad offset table magic");
                    p += 12;
                    var revision = reader.ReadUInt32At(p);
                    if (revision != 1)
                        throw new InvalidDataException($"Unsupported offset table revision {revision}");
                    p += 8; // revision + discarded field
                    reader.ReadUInt32At(p); p += 4; // exe offset
                    reader.ReadUInt32At(p); p += 4; // exe uncompressed size
                    reader.ReadUInt32At(p); p += 4; // exe checksum
                    result = (reader.ReadUInt32At(p), reader.ReadUInt32At(p + 4));
                }
            });
            return result ?? throw new InvalidDataException("Offset table resource 11111 not found");
        }

        private record Header(
            int LanguageCount, int MessageCount, int PermissionCount, int TypeCount,
            int ComponentCount, int TaskCount, int DirectoryCount, int FileCount,
            int DataEntryCount, int IconCount, int IniEntryCount, int RegistryEntryCount,
            int DeleteEntryCount, int UninstallDeleteEntryCount, int RunEntryCount,
            int UninstallRunEntryCount, int Compression);

        private static Header ParseHeader(Reader r)
        {
            // 27 app strings, then license / info_before / info_after / compiled_code
            for (var i = 0; i < 31; i++)
                r.ReadUnicodeString();

            var counts = new int[16];
            for (var i = 0; i < 16; i++)
                counts[i] = (int)r.ReadUInt32();

            r.Skip(20); // windows_version_range: begin + end
            r.Skip(12); // back_color, back_color2, image_back_color
            r.Skip(20); // SHA1 password hash (>= 5.3.9)
            r.Skip(8);  // password salt (>= 4.2.2)
            r.Skip(12); // extra_disk_space_required (i64) + slices_per_disk (u32)

            // uninstall_log_mode, dir_exists_warning, privileges_required,
            // show_language_dialog, language_detection
            r.Skip(5);
            var compression = r.ReadByte(); // stored_compression_method_3: 3 = LZMA1
            r.ReadFlagSet(4); // architectures_allowed (stored_architectures_0)
            r.ReadFlagSet(4); // architectures_installed_in_64bit_mode
            r.Skip(2);  // disable_dir_page, disable_program_group_page
            r.Skip(8);  // uninstall_display_size (u64)
            // load_flags: 46 `add` calls whose version conditions hold for 5.5.0 unicode
            r.ReadFlagSet(46);
            return new Header(counts[0], counts[1], counts[2], counts[3], counts[4], counts[5],
                              counts[6], counts[7], counts[8], counts[9], counts[10], counts[11],
                              counts[12], counts[13], counts[14], counts[15], compression);
        }

        private static void ParseLanguages(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 10; j++)
                    r.ReadUnicodeString();
                r.Skip(4 * 5); // language_id + 4 font sizes
                r.ReadByte();   // right_to_left
            }
        }

        private static void ParseMessages(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                r.ReadUnicodeString();
                r.ReadBinaryString();
                r.Skip(4); // language
            }
        }

        private static void ParsePermissions(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
                r.ReadBinaryString();
        }

        private static void ParseTypes(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 4; j++)
                    r.ReadUnicodeString();
                r.Skip(20); // windows_version_range
                r.ReadFlagSet(1);
                r.Skip(9); // type enum (u8) + size (u64)
            }
        }

        private static void ParseComponents(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 5; j++)
                    r.ReadUnicodeString();
                r.Skip(8 + 4 + 1); // extra_disk_space_required, level, used
                r.Skip(20); // windows_version_range
                r.ReadFlagSet(5);
                r.Skip(8); // size
            }
        }

        private static void ParseTasks(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 6; j++)
                    r.ReadUnicodeString();
                r.Skip(4 + 1); // level, used
                r.Skip(20); // windows_version_range
                r.ReadFlagSet(5); // Exclusive, Unchecked, Restart, CheckedOnce, DontInheritCheck
            }
        }

        private static void ParseDirectories(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                r.ReadUnicodeString();      // name
                ReadConditionData(r);
                r.Skip(4); // attributes
                r.Skip(20); // windows_version_range
                r.Skip(2); // permission
                r.ReadFlagSet(5); // stored_inno_directory_options_1
            }
        }

        private static List<string> ParseFiles(Reader r, int count)
        {
            var destinations = new List<string>(count);
            for (var i = 0; i < count; i++)
            {
                r.ReadUnicodeString();      // source
                var destination = r.ReadUnicodeString();
                r.ReadUnicodeString();      // install_font_name
                r.ReadUnicodeString();      // strong_assembly_name
                ReadConditionData(r);
                r.Skip(20); // windows_version_range
                r.Skip(4 + 4 + 8 + 2); // location, attributes, external_size, permission
                r.ReadFlagSet(32);
                r.Skip(1); // type
                destinations.Add(destination);
            }
            return destinations;
        }

        private static void ParseIcons(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 6; j++)
                    r.ReadUnicodeString();
                ReadConditionData(r);
                r.ReadUnicodeString();      // app_user_model_id
                r.Skip(20); // windows_version_range
                r.Skip(4 + 4 + 1 + 2); // icon_index, show_command, close_on_exit, hotkey
                r.ReadFlagSet(6);
            }
        }

        private static void ParseIniEntries(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 4; j++)
                    r.ReadUnicodeString();
                ReadConditionData(r);
                r.Skip(20); // windows_version_range
                r.ReadFlagSet(5);
            }
        }

        private static void ParseRegistryEntries(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                r.ReadUnicodeString(); // key
                r.ReadUnicodeString(); // name
                r.ReadBinaryString();  // value
                ReadConditionData(r);
                r.Skip(20); // windows_version_range
                r.Skip(4 + 2 + 1); // hive, permission, type
                r.ReadFlagSet(12);
            }
        }

        private static void ParseDeleteEntries(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                r.ReadUnicodeString();
                ReadConditionData(r);
                r.Skip(20); // windows_version_range
                r.Skip(1); // type
            }
        }

        private static void ParseRunEntries(Reader r, int count)
        {
            for (var i = 0; i < count; i++)
            {
                for (var j = 0; j < 7; j++)
                    r.ReadUnicodeString();
                ReadConditionData(r);
                r.Skip(20); // windows_version_range
                r.Skip(4 + 1); // show_command, wait
                r.ReadFlagSet(10);
            }
        }

        private static void ReadConditionData(Reader r)
        {
            // components, tasks, languages, check, after_install, before_install
            for (var i = 0; i < 6; i++)
                r.ReadUnicodeString();
        }

        private static DataEntry ParseDataEntry(Reader r, int headerCompression)
        {
            var firstSlice = r.ReadUInt32();
            var lastSlice = r.ReadUInt32();
            var offset = r.ReadUInt32();
            var fileOffset = r.ReadUInt64();
            var fileSize = r.ReadUInt64();
            var chunkSize = r.ReadUInt64();
            r.Skip(20); // SHA1 checksum (>= 5.3.9)
            r.Skip(8);  // timestamp FILETIME
            r.Skip(8);  // file_version_ms/ls
            var options = r.ReadFlagSet(9);
            var compression = (options[0] & (1 << 7)) != 0 ? (ulong)headerCompression : 0; // ChunkCompressed
            return new DataEntry(firstSlice, lastSlice, offset, fileOffset, fileSize, chunkSize, compression);
        }

        private static uint Crc32(ReadOnlySpan<byte> data)
        {
            uint crc = 0xFFFFFFFF;
            foreach (var b in data)
            {
                crc ^= b;
                for (var i = 0; i < 8; i++)
                    crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xEDB88320 : crc >> 1;
            }
            return crc ^ 0xFFFFFFFF;
        }

        private sealed class Reader(byte[] data)
        {
            public long Position { get; set; }

            public byte ReadByte()
            {
                var value = data[Position];
                Position++;
                return value;
            }

            public byte[] ReadBytes(long count)
            {
                var result = new byte[count];
                Array.Copy(data, Position, result, 0, count);
                Position += count;
                return result;
            }

            public void Skip(long count)
            {
                Position += count;
            }

            public uint ReadUInt32()
            {
                var value = BitConverter.ToUInt32(data, (int)Position);
                Position += 4;
                return value;
            }

            public ushort ReadUInt16At(long position)
            {
                return BitConverter.ToUInt16(data, (int)position);
            }

            public uint ReadUInt32At(long position)
            {
                return BitConverter.ToUInt32(data, (int)position);
            }

            public ulong ReadUInt64()
            {
                var value = BitConverter.ToUInt64(data, (int)Position);
                Position += 8;
                return value;
            }

            public byte[] ReadBinaryString()
            {
                return ReadBytes((long)ReadUInt32());
            }

            public string ReadUnicodeString()
            {
                return Encoding.Unicode.GetString(ReadBinaryString());
            }

            public byte[] ReadFlagSet(int count)
            {
                // stored_flag_reader / stored_flags: LSB-first, ceil(count/8) bytes,
                // 3-byte sets padded to 4 bytes (32-bit installers)
                var byteCount = (count + 7) / 8;
                var raw = ReadBytes(byteCount);
                if (byteCount == 3)
                    Skip(1);
                return raw;
            }
        }
    }
}
