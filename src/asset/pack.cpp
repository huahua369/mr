#include "asset/pack.h"

#include <SDL3/SDL.h>

#include <cstring>
#include <memory>
#include <string_view>
#include <unordered_set>

namespace mr::asset {

namespace {

constexpr char kMagic[8] = { 'M', 'R', 'P', 'K', 'G', '1', '\0', '\0' };
constexpr std::uint32_t kVersion = 1;
constexpr std::uint8_t kHashAlgoFnv1a64 = 1;
constexpr std::uint16_t kHeaderSize = 64;
constexpr std::uint32_t kPayloadAlign = 4096;
constexpr std::size_t kTocEntrySize = 40;
constexpr std::size_t kMaxNameLen = 255;

std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

void putU16(std::uint8_t* dst, std::uint16_t value)
{
    std::memcpy(dst, &value, sizeof(value));
}

void putU32(std::uint8_t* dst, std::uint32_t value)
{
    std::memcpy(dst, &value, sizeof(value));
}

void putU64(std::uint8_t* dst, std::uint64_t value)
{
    std::memcpy(dst, &value, sizeof(value));
}

std::uint16_t getU16(const std::uint8_t* src)
{
    std::uint16_t value = 0;
    std::memcpy(&value, src, sizeof(value));
    return value;
}

std::uint32_t getU32(const std::uint8_t* src)
{
    std::uint32_t value = 0;
    std::memcpy(&value, src, sizeof(value));
    return value;
}

std::uint64_t getU64(const std::uint8_t* src)
{
    std::uint64_t value = 0;
    std::memcpy(&value, src, sizeof(value));
    return value;
}

bool rangeOk(const std::vector<std::uint8_t>& file, std::uint64_t offset,
    std::uint64_t size)
{
    return offset <= file.size() && size <= file.size() - offset;
}

} // namespace

std::uint64_t packHash(const std::uint8_t* data, std::size_t size)
{
    // FNV-1a 64: offset basis 0xcbf29ce484222325, prime 0x100000001b3.
    std::uint64_t hash = 0xcbf29ce484222325ull;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= 0x100000001b3ull;
    }
    return hash;
}

bool validPackEntryName(const std::string& name, std::string& error)
{
    if (name.empty()) {
        error = "entry name is empty";
        return false;
    }
    if (name.size() > kMaxNameLen) {
        error = "entry name exceeds 255 bytes: " + name;
        return false;
    }
    if (name.find('\\') != std::string::npos) {
        error = "entry name contains '\\' (only '/' is allowed): " + name;
        return false;
    }
    if (name.front() == '/') {
        error = "entry name is absolute: " + name;
        return false;
    }
    if (name.find('\0') != std::string::npos) {
        error = "entry name contains a NUL byte";
        return false;
    }
    std::size_t start = 0;
    while (start <= name.size()) {
        std::size_t slash = name.find('/', start);
        if (slash == std::string::npos)
            slash = name.size();
        const std::size_t segment = slash - start;
        if (segment == 0) {
            error = "entry name has an empty segment: " + name;
            return false;
        }
        if (segment == 2 && name.compare(start, 2, "..") == 0) {
            error = "entry name contains a '..' segment: " + name;
            return false;
        }
        start = slash + 1;
        if (slash == name.size())
            break;
    }
    return true;
}

bool PackWriter::addEntry(const std::string& name, PackEntryType type,
    const std::uint8_t* data, std::size_t size, std::string& error)
{
    if (!validPackEntryName(name, error))
        return false;
    for (const Staged& entry : staged_) {
        if (entry.name == name) {
            error = "duplicate entry name: " + name;
            return false;
        }
    }
    Staged& staged = staged_.emplace_back();
    staged.name = name;
    staged.type = type;
    staged.bytes.assign(data, data + size);
    return true;
}

bool PackWriter::write(const std::string& path, std::string& error)
{
    // Layout: header | names blob | TOC | payload (each entry aligned).
    std::uint64_t namesSize = 0;
    for (const Staged& entry : staged_)
        namesSize += entry.name.size() + 1; // NUL-terminated
    const std::uint64_t tocOffset = kHeaderSize + namesSize;
    const std::uint64_t tocSize =
        static_cast<std::uint64_t>(staged_.size()) * kTocEntrySize;
    std::uint64_t cursor = alignUp(tocOffset + tocSize, kPayloadAlign);

    struct Layout {
        std::uint64_t offset = 0;
    };
    std::vector<Layout> layouts(staged_.size());
    for (std::size_t i = 0; i < staged_.size(); ++i) {
        cursor = alignUp(cursor, kPayloadAlign);
        layouts[i].offset = cursor;
        cursor += staged_[i].bytes.size();
    }
    const std::uint64_t totalSize = cursor;

    std::vector<std::uint8_t> file;
    file.resize(static_cast<std::size_t>(totalSize));

    // Header.
    std::memcpy(file.data(), kMagic, sizeof(kMagic));
    putU32(file.data() + 0x08, kVersion);
    file[0x0C] = kHashAlgoFnv1a64;
    file[0x0D] = 0;
    putU16(file.data() + 0x0E, kHeaderSize);
    putU32(file.data() + 0x10, 0); // flags
    putU32(file.data() + 0x14, static_cast<std::uint32_t>(staged_.size()));
    putU64(file.data() + 0x18, tocOffset);
    putU64(file.data() + 0x20, totalSize);
    putU32(file.data() + 0x28, kPayloadAlign);
    putU32(file.data() + 0x2C, 0);

    // Names blob, then TOC, then payloads.
    std::uint64_t nameCursor = kHeaderSize;
    std::uint8_t* toc = file.data() + tocOffset;
    for (std::size_t i = 0; i < staged_.size(); ++i) {
        const Staged& entry = staged_[i];
        std::memcpy(file.data() + nameCursor, entry.name.c_str(),
            entry.name.size() + 1);

        std::uint8_t* slot = toc + i * kTocEntrySize;
        putU64(slot + 0, nameCursor);
        putU16(slot + 8, static_cast<std::uint16_t>(entry.name.size()));
        slot[10] = static_cast<std::uint8_t>(entry.type);
        slot[11] = 0;
        putU32(slot + 12, 0);
        putU64(slot + 16, layouts[i].offset);
        putU64(slot + 24, entry.bytes.size());
        putU64(slot + 32,
            packHash(entry.bytes.data(), entry.bytes.size()));

        std::memcpy(file.data() + layouts[i].offset, entry.bytes.data(),
            entry.bytes.size());
        nameCursor += entry.name.size() + 1;
    }

    SDL_IOStream* out = SDL_IOFromFile(path.c_str(), "wb");
    if (!out) {
        error = std::string("SDL_IOFromFile (write) failed for ") + path +
            ": " + SDL_GetError();
        return false;
    }
    const std::size_t written =
        SDL_WriteIO(out, file.data(), file.size());
    const bool flushOk = SDL_FlushIO(out);
    SDL_CloseIO(out);
    if (written != file.size() || !flushOk) {
        error = std::string("short write or flush failed for ") + path +
            ": " + SDL_GetError();
        return false;
    }
    return true;
}

bool PackReader::open(const std::string& path, std::string& error)
{
    std::size_t byteCount = 0;
    std::unique_ptr<void, decltype(&SDL_free)> data(
        SDL_LoadFile(path.c_str(), &byteCount), SDL_free);
    if (!data) {
        error = std::string("SDL_LoadFile failed for ") + path + ": " +
            SDL_GetError();
        return false;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data.get());
    file_.assign(bytes, bytes + byteCount);
    data.reset();
    entries_.clear();

    if (file_.size() < kHeaderSize) {
        error = path + ": shorter than the 64-byte header";
        return false;
    }
    if (std::memcmp(file_.data(), kMagic, sizeof(kMagic)) != 0) {
        error = path + ": not an mr package (bad magic)";
        return false;
    }
    if (getU32(file_.data() + 0x08) != kVersion) {
        error = path + ": unsupported package version";
        return false;
    }
    if (file_[0x0C] != kHashAlgoFnv1a64) {
        error = path + ": unsupported hash algorithm";
        return false;
    }
    if (getU16(file_.data() + 0x0E) != kHeaderSize) {
        error = path + ": unsupported header size";
        return false;
    }
    const std::uint32_t tocCount = getU32(file_.data() + 0x14);
    const std::uint64_t tocOffset = getU64(file_.data() + 0x18);
    const std::uint64_t totalSize = getU64(file_.data() + 0x20);
    const std::uint32_t payloadAlign = getU32(file_.data() + 0x28);
    if (totalSize != file_.size()) {
        error = path + ": header total size " +
            std::to_string(totalSize) + " != file size " +
            std::to_string(file_.size());
        return false;
    }
    if (payloadAlign != kPayloadAlign) {
        error = path + ": unsupported payload alignment";
        return false;
    }
    if (!rangeOk(file_, tocOffset,
            static_cast<std::uint64_t>(tocCount) * kTocEntrySize)) {
        error = path + ": TOC out of bounds";
        return false;
    }

    entries_.resize(tocCount);
    std::unordered_set<std::string_view> names;
    std::uint64_t previousEnd = 0;
    for (std::uint32_t i = 0; i < tocCount; ++i) {
        const std::uint8_t* slot =
            file_.data() + tocOffset + static_cast<std::size_t>(i) * kTocEntrySize;
        PackEntryDesc& entry = entries_[i];
        const std::uint64_t nameOffset = getU64(slot + 0);
        const std::uint16_t nameLen = getU16(slot + 8);
        const std::uint8_t typeByte = slot[10];
        entry.offset = getU64(slot + 16);
        entry.size = getU64(slot + 24);
        entry.hash = getU64(slot + 32);

        if (typeByte > 3) {
            error = path + ": entry " + std::to_string(i) +
                " has an unknown type byte";
            return false;
        }
        entry.type = static_cast<PackEntryType>(typeByte);

        if (nameLen == 0 || nameLen > kMaxNameLen ||
            !rangeOk(file_, nameOffset, nameLen + 1)) {
            error = path + ": entry " + std::to_string(i) +
                " name out of bounds";
            return false;
        }
        entry.name.assign(reinterpret_cast<const char*>(
            file_.data() + nameOffset), nameLen);
        if (file_[static_cast<std::size_t>(nameOffset) + nameLen] != 0) {
            error = path + ": entry " + std::to_string(i) +
                " name is not NUL-terminated";
            return false;
        }
        std::string nameError;
        if (!validPackEntryName(entry.name, nameError)) {
            error = path + ": entry " + std::to_string(i) + ": " + nameError;
            return false;
        }
        if (!names.insert(entry.name).second) {
            error = path + ": duplicate entry name: " + entry.name;
            return false;
        }

        if (entry.offset % kPayloadAlign != 0) {
            error = path + ": entry " + entry.name +
                " payload is not aligned";
            return false;
        }
        if (!rangeOk(file_, entry.offset, entry.size)) {
            error = path + ": entry " + entry.name + " out of bounds";
            return false;
        }
        if (entry.offset < previousEnd) {
            error = path + ": entry " + entry.name + " overlaps or is "
                "unordered against the previous payload";
            return false;
        }
        previousEnd = entry.offset + entry.size;
    }
    return true;
}

bool PackReader::info(std::uint32_t index, PackEntryDesc& out) const
{
    if (index >= entries_.size())
        return false;
    out = entries_[index];
    return true;
}

bool PackReader::entryBytes(std::uint32_t index,
    std::vector<std::uint8_t>& out, std::string& error) const
{
    if (index >= entries_.size()) {
        error = "entry index out of range";
        return false;
    }
    const PackEntryDesc& entry = entries_[index];
    const std::uint8_t* begin = file_.data() + entry.offset;
    const std::uint64_t actual =
        packHash(begin, static_cast<std::size_t>(entry.size));
    if (actual != entry.hash) {
        error = "entry hash mismatch for " + entry.name +
            " (stored " + std::to_string(entry.hash) + ", actual " +
            std::to_string(actual) + ") — the package is corrupt or was "
            "tampered with";
        return false;
    }
    out.assign(begin, begin + entry.size);
    return true;
}

bool PackReader::findEntry(const std::string& name, std::uint32_t& outIndex,
    std::string& error) const
{
    for (std::uint32_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].name == name) {
            outIndex = i;
            return true;
        }
    }
    error = "no entry named " + name;
    return false;
}

bool verifyPack(PackReader& pack, std::string& error)
{
    for (std::uint32_t i = 0; i < pack.count(); ++i) {
        std::vector<std::uint8_t> bytes;
        if (!pack.entryBytes(i, bytes, error))
            return false;
    }
    return true;
}

}
