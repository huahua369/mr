// .mrpkg pack tool (M20-01): pack a staged entry set, verify a package, or
// extract one entry. Entry types are inferred from the source extension
// (.glb/.gltf -> gltf, .ktx2 -> ktx2, otherwise other); --scene promotes one
// entry to the scene marker the runtime uses to find the root document.

#include <asset/pack.h>

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct StagedArg
{
    std::string name;
    std::string path;
    bool scene = false;
};

mr::asset::PackEntryType inferType(const std::string& path)
{
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return mr::asset::PackEntryType::other;
    const std::string ext = path.substr(dot);
    if (ext == ".glb" || ext == ".gltf")
        return mr::asset::PackEntryType::gltf;
    if (ext == ".ktx2")
        return mr::asset::PackEntryType::ktx2;
    return mr::asset::PackEntryType::other;
}

void usage()
{
    std::fprintf(stderr,
        "usage: mr_pack --out <file.mrpkg> (--add NAME=PATH)... [--scene NAME]\n"
        "                pack the staged entries into a new package\n"
        "       mr_pack --verify <file.mrpkg>\n"
        "                open a package, print the TOC, verify every hash\n"
        "       mr_pack --extract <file.mrpkg> NAME OUT\n"
        "                write one entry's bytes to OUT\n");
}

} // namespace

int main(int argc, char** argv)
{
    std::string out;
    std::string verifyPath;
    std::string extractPath;
    std::string extractName;
    std::string extractOut;
    std::vector<StagedArg> staged;

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--help" || a == "-?") {
            usage();
            return 0;
        } else if (a == "--out" && i + 1 < argc) {
            out = argv[++i];
        } else if (a == "--verify" && i + 1 < argc) {
            verifyPath = argv[++i];
        } else if (a == "--extract" && i + 3 < argc) {
            extractPath = argv[++i];
            extractName = argv[++i];
            extractOut = argv[++i];
        } else if (a == "--add" && i + 1 < argc) {
            const std::string pair = argv[++i];
            const std::size_t eq = pair.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= pair.size()) {
                std::fprintf(stderr, "mr_pack: --add wants NAME=PATH, got '%s'\n",
                    pair.c_str());
                return 1;
            }
            StagedArg stagedArg;
            stagedArg.name = pair.substr(0, eq);
            stagedArg.path = pair.substr(eq + 1);
            staged.push_back(stagedArg);
        } else if (a == "--scene" && i + 1 < argc) {
            const std::string name = argv[++i];
            bool found = false;
            for (StagedArg& entry : staged) {
                if (entry.name == name) {
                    entry.scene = true;
                    found = true;
                }
            }
            if (!found) {
                std::fprintf(stderr,
                    "mr_pack: --scene names '%s' which is not staged\n",
                    name.c_str());
                return 1;
            }
        } else {
            std::fprintf(stderr, "mr_pack: unknown argument '%s'\n", a.c_str());
            usage();
            return 1;
        }
    }

    const int modes = (out.empty() ? 0 : 1) + (verifyPath.empty() ? 0 : 1) +
        (extractPath.empty() ? 0 : 1);
    if (modes != 1) {
        usage();
        return 1;
    }

    mr::asset::PackWriter writer;
    if (!out.empty()) {
        for (const StagedArg& arg : staged) {
            std::size_t byteCount = 0;
            void* data = SDL_LoadFile(arg.path.c_str(), &byteCount);
            if (!data) {
                std::fprintf(stderr, "mr_pack: SDL_LoadFile failed for %s: %s\n",
                    arg.path.c_str(), SDL_GetError());
                return 1;
            }
            mr::asset::PackEntryType type = inferType(arg.path);
            if (arg.scene)
                type = mr::asset::PackEntryType::scene;
            std::string error;
            const bool ok = writer.addEntry(arg.name, type,
                static_cast<const std::uint8_t*>(data), byteCount, error);
            SDL_free(data);
            if (!ok) {
                std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
                return 1;
            }
        }
        std::string error;
        if (!writer.write(out, error)) {
            std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
            return 1;
        }
        std::fprintf(stdout, "mr_pack: wrote %s (%zu entries)\n", out.c_str(),
            staged.size());
        return 0;
    }

    mr::asset::PackReader reader;
    std::string error;
    if (!reader.open(verifyPath.empty() ? extractPath : verifyPath, error)) {
        std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
        return 1;
    }

    if (!verifyPath.empty()) {
        if (!mr::asset::verifyPack(reader, error)) {
            std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
            return 1;
        }
        for (std::uint32_t i = 0; i < reader.count(); ++i) {
            mr::asset::PackEntryDesc desc;
            reader.info(i, desc);
            std::fprintf(stdout, "entry[%u] %s type=%u offset=%llu size=%llu hash=%llu\n",
                i, desc.name.c_str(), unsigned(desc.type),
                (unsigned long long)desc.offset, (unsigned long long)desc.size,
                (unsigned long long)desc.hash);
        }
        std::fprintf(stdout, "mr_pack: verify OK (%u entries)\n", reader.count());
        return 0;
    }

    std::uint32_t index = 0;
    if (!reader.findEntry(extractName, index, error)) {
        std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
        return 1;
    }
    std::vector<std::uint8_t> bytes;
    if (!reader.entryBytes(index, bytes, error)) {
        std::fprintf(stderr, "mr_pack: %s\n", error.c_str());
        return 1;
    }
    SDL_IOStream* outFile = SDL_IOFromFile(extractOut.c_str(), "wb");
    if (!outFile) {
        std::fprintf(stderr, "mr_pack: SDL_IOFromFile failed for %s: %s\n",
            extractOut.c_str(), SDL_GetError());
        return 1;
    }
    const std::size_t written =
        bytes.empty() ? 0u : SDL_WriteIO(outFile, bytes.data(), bytes.size());
    SDL_CloseIO(outFile);
    if (written != bytes.size()) {
        std::fprintf(stderr, "mr_pack: short write for %s\n", extractOut.c_str());
        return 1;
    }
    std::fprintf(stdout, "mr_pack: extracted %s -> %s (%zu bytes)\n",
        extractName.c_str(), extractOut.c_str(), bytes.size());
    return 0;
}
