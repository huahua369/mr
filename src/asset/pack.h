// .mrpkg resource package (M20-01). A single-file container for the baked
// scene and its dependency set: a 64-byte header, a names blob, a table of
// contents, and 4096-aligned payload entries. The format is offset-based
// (mmap/stream friendly by construction); the v0 reader slurps the file and
// slices, so streaming stays an implementation option rather than a format
// promise.
//
// Layout (integers little-endian — the only supported host shape today):
//   header  64 B   magic "MRPKG1\0\0", version 1, hash algo 1 (FNV-1a 64),
//                  header size 64, flags 0, TOC count, TOC offset, total
//                  size, payload alignment 4096
//   names   the entry names, UTF-8, NUL-terminated, concatenated
//   TOC     40 B per entry: name offset (absolute) and length (no NUL),
//                  type byte, entry offset (absolute, aligned), size, hash
//   payload each entry starts at a 4096-aligned offset at or after the TOC end
//
// Names: 1..255 bytes, '/' separators only ('\' rejected), no leading '/',
// no '..' segment, no empty segment, unique (case-sensitive). The referenced
// NUL-terminated names fill the name block; their order may differ from the TOC.
//
// Integrity model: open() validates structure (magic, version, bounds,
// alignment, payload non-overlap); an entry's hash is verified when its bytes
// are read. verifyPack() checks every entry and the alignment invariants.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mr::asset {

enum class PackEntryType : std::uint8_t {
    other = 0,
    gltf = 1,
    ktx2 = 2,
    scene = 3,
};

struct PackEntryDesc {
    std::string name;
    PackEntryType type = PackEntryType::other;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint64_t hash = 0;
};

// FNV-1a 64 over exactly `size` bytes (the package integrity hash).
std::uint64_t packHash(const std::uint8_t* data, std::size_t size);

// True when `name` satisfies the package name rules; otherwise fills `error`
// with the reason ("contains '\\'", "empty segment", ...).
bool validPackEntryName(const std::string& name, std::string& error);

class PackWriter {
public:
    // Validates the name rules, rejects duplicates, stages a copy of the
    // bytes. The entry's file position is decided by write().
    bool addEntry(const std::string& name, PackEntryType type,
        const std::uint8_t* data, std::size_t size, std::string& error);
    bool write(const std::string& path, std::string& error);

private:
    struct Staged {
        std::string name;
        PackEntryType type = PackEntryType::other;
        std::vector<std::uint8_t> bytes;
    };
    std::vector<Staged> staged_;
};

class PackReader {
public:
    // Loads the file and validates all metadata before replacing the current
    // package. The held buffer backs entryBytes(), so copying is expensive.
    bool open(const std::string& path, std::string& error);
    std::uint32_t count() const
    {
        return static_cast<std::uint32_t>(entries_.size());
    }
    bool info(std::uint32_t index, PackEntryDesc& out) const;
    // Verifies the entry's hash, then copies its bytes out.
    bool entryBytes(std::uint32_t index, std::vector<std::uint8_t>& out,
        std::string& error) const;
    bool findEntry(const std::string& name, std::uint32_t& outIndex,
        std::string& error) const;

private:
    std::vector<std::uint8_t> file_;
    std::vector<PackEntryDesc> entries_;
};

// Verifies every entry's hash plus the alignment invariants. Fails naming the
// first bad entry.
bool verifyPack(PackReader& pack, std::string& error);

}
