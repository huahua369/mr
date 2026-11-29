#include "asset/pack.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace mr::asset;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t header = 64;
constexpr std::size_t tocRow = 40;
constexpr std::size_t alignment = 4096;

int failures = 0;

void check(bool condition, std::string_view label, const std::string& detail = {})
{
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL %.*s: %s\n", static_cast<int>(label.size()),
            label.data(), detail.c_str());
    }
}

struct TempDirectory {
    fs::path path;
    TempDirectory()
    {
        std::random_device random;
        const auto root = fs::temp_directory_path();
        for (int attempt = 0; attempt < 8; ++attempt) {
            auto candidate = root / ("mr-format-test-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                path.swap(candidate);
                return;
            }
        }
        throw std::runtime_error("could not create private test directory");
    }
    ~TempDirectory()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::string utf8(const fs::path& path)
{
    const auto bytes = path.generic_u8string();
    return {bytes.begin(), bytes.end()};
}

void put(Bytes& bytes, std::size_t offset, std::uint64_t value, std::size_t width)
{
    for (std::size_t i = 0; i < width; ++i) {
        bytes.at(offset + i) = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

std::size_t offsetAt(const Bytes& bytes, std::size_t offset)
{
    std::uint64_t result = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        result |= static_cast<std::uint64_t>(bytes.at(offset + i)) << (8 * i);
    }
    return static_cast<std::size_t>(result);
}

// Generate metadata independently of PackWriter, including names it should
// refuse. Payload hashes remain valid unless the case explicitly corrupts one.
Bytes fixture(const std::vector<std::string>& names, const Bytes& payload)
{
    std::size_t toc = header;
    for (const auto& name : names) {
        toc += name.size() + 1;
    }
    Bytes file(toc + names.size() * tocRow);
    constexpr std::string_view magic = "MRPKG1";
    std::copy(magic.begin(), magic.end(), file.begin());
    put(file, 0x08, 1, 4);
    put(file, 0x0c, 1, 1);
    put(file, 0x0e, header, 2);
    put(file, 0x14, names.size(), 4);
    put(file, 0x18, toc, 8);
    put(file, 0x28, alignment, 4);
    std::size_t nameOffset = header;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& name = names[i];
        const auto slot = toc + i * tocRow;
        file.resize((file.size() + alignment - 1) / alignment * alignment);
        put(file, slot, nameOffset, 8);
        put(file, slot + 8, name.size(), 2);
        put(file, slot + 16, file.size(), 8);
        put(file, slot + 24, payload.size(), 8);
        put(file, slot + 32, packHash(payload.data(), payload.size()), 8);
        std::copy(name.begin(), name.end(), file.data() + nameOffset);
        file.insert(file.end(), payload.begin(), payload.end());
        nameOffset += name.size() + 1;
    }
    put(file, 0x20, file.size(), 8);
    return file;
}

std::string save(const fs::path& dir, std::string_view label, const Bytes& bytes)
{
    const auto path = dir / (std::string(label) + ".mrpkg");
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (!stream) {
        throw std::runtime_error("failed to write fixture " + utf8(path));
    }
    return utf8(path);
}

void refuse(const fs::path& dir, std::string_view label, const Bytes& file,
    std::string_view reason)
{
    PackReader reader;
    std::string error;
    const auto path = save(dir, label, file);
    const bool opened = reader.open(path, error);
    check(!opened && error.find(reason) != std::string::npos, label,
        opened ? "opened a malformed package" : error);
    if (!opened) {
        check(reader.count() == 0, label, "rejected package exposed entries");
    }
}

void metadata(const fs::path& dir)
{
    auto bad = fixture({}, {});
    put(bad, 0x18, 0, 8);
    refuse(dir, "toc-in-header", bad, "TOC out of bounds");
    const auto base = fixture({"prefix.bin", "else.bin"}, {'a', 'l', 'i', 'a', 's', 0});
    const auto toc = offsetAt(base, 0x18);

    bad = base;
    put(bad, 0x14, 0xffffffffu, 4);
    refuse(dir, "toc-past-eof", bad, "TOC out of bounds");

    bad = base;
    put(bad, toc, 0, 8);
    put(bad, toc + 8, 6, 2); // the magic spells a syntactically valid name
    refuse(dir, "name-in-header", bad, "name out of bounds");

    bad = base;
    put(bad, toc, offsetAt(base, toc + 16), 8);
    put(bad, toc + 8, 5, 2);
    refuse(dir, "name-in-payload", bad, "name out of bounds");

    bad = base;
    put(bad, toc + tocRow, header + 3, 8);
    put(bad, toc + tocRow + 8, 7, 2); // "fix.bin" is inside the first record
    refuse(dir, "suffix-alias", bad, "name does not start at a name boundary");

    bad = base;
    put(bad, 0x14, 1, 4);
    refuse(dir, "unreferenced-name", bad, "name block contains unreferenced bytes");

    refuse(dir, "duplicate-name-distinct-offsets", fixture({"a", "a"}, {}),
        "duplicate entry name: a");
    bad = fixture({"a", "b"}, {});
    put(bad, offsetAt(bad, 0x18) + tocRow, header, 8);
    // Both references are two bytes: their sum equals the name block's size
    // even though "b" is not referenced at all.
    refuse(dir, "duplicate-name-shared-offset", bad, "duplicate entry name: a");

    // The apparent one-byte name's NUL is the first TOC byte, not part of
    // the name block. Its offset (256) starts with a zero in little endian.
    bad = fixture({std::string(192, 'a')}, {'x'});
    const auto crossing = offsetAt(bad, 0x18);
    bad[crossing - 1] = 'x';
    put(bad, crossing, crossing - 1, 8);
    put(bad, crossing + 8, 1, 2);
    refuse(dir, "name-terminator-in-toc", bad, "name out of bounds");

    auto names = std::vector<std::string>();
    for (int i = 0; i < 128; ++i) {
        names.push_back("n" + std::to_string(i));
    }
    bad = fixture(names, {});
    // Aligned and empty, but 4096 lies inside this package's TOC.
    put(bad, offsetAt(bad, 0x18) + 16, alignment, 8);
    refuse(dir, "aligned-payload-in-toc", bad, "payload overlaps package metadata");

    PackReader reader;
    std::string error;
    auto reordered = base;
    // Swap two name references, not the payloads; name order is independent.
    for (std::size_t i = 0; i < 10; ++i) {
        std::swap(reordered[toc + i], reordered[toc + tocRow + i]);
    }
    const bool opened = reader.open(save(dir, "reordered-names", reordered), error);
    PackEntryDesc first;
    check(opened && reader.info(0, first) && first.name == "else.bin",
        "independent name order", error);
    // Choose the names block length so the TOC ends at exactly 4096.
    names.resize(90);
    std::size_t namesSize = 0;
    for (const auto& name : names) {
        namesSize += name.size() + 1;
    }
    names.front().append(alignment - header - names.size() * tocRow - namesSize, 'a');
    const auto exact = fixture(names, {'x'});
    check(offsetAt(exact, 0x18) + names.size() * tocRow == alignment &&
        offsetAt(exact, offsetAt(exact, 0x18) + 16) == alignment,
        "payload at TOC end fixture");
    check(reader.open(save(dir, "payload-at-toc-end", exact), error) &&
        reader.count() == names.size(), "accept payload at TOC end", error);

    auto corrupted = base;
    corrupted[offsetAt(base, toc + 16)] ^= 1u;
    const bool deferred = reader.open(save(dir, "hash-deferred", corrupted), error);
    Bytes bytes;
    check(deferred && !reader.entryBytes(0, bytes, error) &&
        error.find("entry hash mismatch") != std::string::npos, "hash check stays lazy", error);
    check(reader.open(save(dir, "zero-length", fixture({"empty", "also-empty"}, {})), error) &&
        reader.count() == 2 && reader.entryBytes(1, bytes, error) && bytes.empty(),
        "coincident zero-length offsets at EOF", error);
    check(reader.open(save(dir, "empty-package", fixture({}, {})), error) && reader.count() == 0,
        "empty package", error);
    PackWriter writer;
    const auto empty = utf8(dir / "writer-zero-length.mrpkg");
    check(writer.addEntry("zero", PackEntryType::other, nullptr, 0, error) &&
        writer.write(empty, error) && reader.open(empty, error) && reader.count() == 1 &&
        reader.entryBytes(0, bytes, error) && bytes.empty(),
        "writer and reader round trip a zero-length payload", error);
}

void utf8Names(const fs::path& dir)
{
    const Bytes data = {0x12, 0x34};
    const std::vector<std::string> invalid = {
        "\x80", "\xe2\x41\xa1", "\xe2\x82", "\xc0\xaf", "\xe0\x80\xaf",
        "\xf0\x80\x80\xaf", "\xed\xa0\x80", "\xed\xbf\xbf", "\xf4\x90\x80\x80",
        "\xf5\x80\x80\x80", "\xf8\x88\x80\x80\x80", "\xff", "\xef\xbf\xbd\x80"
    };
    PackWriter writer;
    std::string error;
    for (std::size_t i = 0; i < invalid.size(); ++i) {
        const auto label = "invalid-utf8-" + std::to_string(i);
        // An ASCII prefix ensures the check does not stop at a good byte.
        const auto name = "part/" + invalid[i];
        refuse(dir, label, fixture({name}, data), "name is not valid UTF-8");
        check(!writer.addEntry(name, PackEntryType::other, data.data(), data.size(), error) &&
            error.find("name is not valid UTF-8") != std::string::npos, label + " (writer)", error);
    }
    const std::vector<std::string> valid = {
        "ascii", "part/\xc2\x80", "\xe4\xb8\xad/\xf0\x9f\x98\x80",
        "\xef\xbf\xbd", "\xf4\x8f\xbf\xbf", std::string(252, 'a') + "\xef\xbf\xbd"
    };
    const auto tooLong = 'a' + valid.back();
    refuse(dir, "utf8-at-256-bytes", fixture({tooLong}, data), "name out of bounds");
    check(!writer.addEntry(tooLong, PackEntryType::other, data.data(), data.size(), error) &&
        error.find("exceeds 255 bytes") != std::string::npos, "writer UTF-8 byte limit", error);
    // A fresh writer keeps the positive test useful on an unfixed baseline.
    PackWriter good;
    for (const auto& name : valid) {
        check(good.addEntry(name, PackEntryType::other, data.data(), data.size(), error),
            "valid UTF-8 writer", error);
    }
    const auto path = utf8(dir / "unicode-good.mrpkg");
    PackReader reader;
    const bool opened = good.write(path, error) && reader.open(path, error);
    check(opened && reader.count() == valid.size(), "valid UTF-8 package", error);
    for (const auto& name : valid) {
        std::uint32_t index = 0;
        PackEntryDesc entry;
        Bytes roundtrip;
        check(reader.findEntry(name, index, error) && reader.info(index, entry) &&
            entry.name == name && reader.entryBytes(index, roundtrip, error) && roundtrip == data,
            "UTF-8 name and payload round trip", error);
    }
    const auto late = save(dir, "late-invalid-utf8",
        fixture({"valid-first-entry", "bad/\x80"}, {0xff}));
    const bool reopened = reader.open(late, error);
    PackEntryDesc first;
    Bytes previous;
    check(!reopened && error.find("entry 1: entry name is not valid UTF-8") != std::string::npos &&
        reader.count() == valid.size() && reader.info(0, first) && first.name == valid.front() &&
        reader.entryBytes(0, previous, error) && previous == data,
        "failed reopen leaves the previous validated package intact", error);
}

}

int main()
{
    try {
        TempDirectory dir;
        metadata(dir.path);
        utf8Names(dir.path);
    } catch (const std::exception& exception) {
        std::fprintf(stderr, "fixture failure: %s\n", exception.what());
        return 1;
    }
    if (failures) {
        std::fprintf(stderr, "%d package format checks failed\n", failures);
        return 1;
    }
    std::puts("package format: PASS");
}
