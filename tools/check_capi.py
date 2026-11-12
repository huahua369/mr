#!/usr/bin/env python3
"""M7-00 S2 libmr C ABI symbol census.

The export table is judged against the symbol list CMake registered at configure
time (api-manifest.txt), never against the DLL alone: the manifest is the frozen
record, so a symbol that appeared without being registered is a finding, not a
fact. Three sources must agree on one set of names -- the manifest, the
declarations in include/mr/mr.h and, with --dll, the export table of the built
module.

Checks: the manifest holds --expect-symbols entries with no duplicates; the
expected count is derived from the MR_CAPI_SYMBOLS list in CMakeLists.txt unless
--expect-symbols overrides it, and the derived arm also requires the two name sets
to agree, which is how a stale build directory shows up. Every
name matches the mr_* function prefix rule and carries no C++ decoration; the
header declares exactly the manifest set, keeps extern "C" for C++ hosts,
includes no SDL header and stays pure ASCII (a target that links libmr PRIVATE
does not inherit mr_build_options' /utf-8, so a non-ASCII public header is a
warning C4819 on a code-page-936 machine and a CI warning-line failure). With
--dll the export table equals the manifest set, no exported function is
ordinal-only, and no SDL symbol crosses the boundary in the wrong direction:
exports must not name SDL, public headers must not include SDL, and the only
permitted SDL import module is SDL3.dll itself (M15-02). That import is what
lets a host hand in the window or device it created: the module and the host
resolve to one SDL runtime instead of two. Any other SDL-named import module,
an SDL symbol pulled from a non-SDL module, or no SDL3.dll import at all is a
finding.

The PE reader is stdlib-only on purpose: dumpbin exists only inside a Visual
Studio developer prompt, and the census has to run from a plain shell, which is
how tools/ci_windows.sh reaches python. It reads the export and import
directories, which is all the ABI face needs; nothing here claims to validate a
container the way tools/dxil_validate.cpp does.

Linux and Apple builds are covered by the manifest and header arms. The --dll
arm is Windows-shaped: an ELF or Mach-O module is reported as a problem, because
on those platforms linking mr_core's static objects into the module publishes
their whole default-visibility symbol table, so the export set cannot equal the
manifest until a version script (or --exclude-libs) narrows it -- an edit that
has to be measured on a real runner, not guessed here
(architecture section 12, item 52).

--selftest builds its own fixtures in a temp dir, including a synthetic PE
image, and requires every failure mode above to be caught.
"""

import argparse
import os
import re
import struct
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CMAKE_LISTS = ROOT / "CMakeLists.txt"

# The list CMake writes api-manifest.txt from. The census reads it out of the
# build file instead of carrying a count of its own: M7-00 pinned five names in
# three places at once, and every batch since has had to remember to move all
# three together.
REGISTERED = re.compile(r"^set\(MR_CAPI_SYMBOLS(.*?)\)", re.S | re.M)

# The frozen prefix rule: functions are mr_*. Anything else is either a new rule
# or a mistake, and this census is what notices.
SYMBOL = re.compile(r"^mr_[a-z0-9_]+$")
# MSVC decorates C++ at the name (??x@...), Itanium ABI uses _ZN, stdcall appends
# @nn, Mach-O adds the .II/.I.FT flavor. Any of these means a non-C symbol.
DECORATED = re.compile(r"\?|_Z[ANY]|@[0-9A-Fa-f]{4,}|\.(?:II|I\.F)")
HEADER_DECL = re.compile(r"\bMR_API\b[^;{]*?\b(mr_[a-z0-9_]+)\s*\(", re.S)
INCLUDE = re.compile(r"^\s*#\s*include\s*[<\"][^>\"]*[>\"]", re.M)
# Either an SDL_ symbol or a module whose own name starts with SDL (SDL3.dll).
# The census uses it to flag SDL-named exports and to pick the import modules
# and symbols that have to be accounted for below.
SDL_NAME = re.compile(r"^SDL[0-9_.]|SDL_", re.IGNORECASE)
# The one SDL module the ABI is allowed to import from (M15-02). The SDK ships
# exactly this module, so a host that created SDL_Window / SDL_GPUDevice itself
# links the same file the module loads and the handles stay meaningful.
SDL_MODULE = "SDL3.dll"


class CensusError(Exception):
    pass


def u16(image, offset):
    return struct.unpack_from("<H", image, offset)[0]


def u32(image, offset):
    return struct.unpack_from("<I", image, offset)[0]


def cstring(image, offset):
    return image[offset : image.index(b"\0", offset)].decode("utf-8", "replace")


class PeImage:
    """Just enough of a PE image for the export and import directories."""

    def __init__(self, image):
        self.image = image
        if image[:2] != b"MZ":
            raise CensusError("not a PE image (no MZ header)")
        pe_offset = u32(image, 0x3C)
        if image[pe_offset : pe_offset + 4] != b"PE\0\0":
            raise CensusError("not a PE image (no PE signature)")
        coff = pe_offset + 4
        optional = coff + 20
        magic = u16(image, optional)
        if magic == 0x10B:
            self.address_size = 4
            directory_count = optional + 92
            self.directories = optional + 96
        elif magic == 0x20B:
            self.address_size = 8
            directory_count = optional + 108
            self.directories = optional + 112
        else:
            raise CensusError(f"unknown optional header magic 0x{magic:04x}")
        self.directory_count = u32(image, directory_count)
        section = optional + u16(image, coff + 16)
        self.sections = []
        for index in range(u16(image, coff + 2)):
            header = section + index * 40
            self.sections.append(
                {
                    "virtual_address": u32(image, header + 12),
                    "virtual_size": u32(image, header + 8),
                    "raw_size": u32(image, header + 16),
                    "raw_pointer": u32(image, header + 20),
                }
            )

    def offset(self, rva):
        for section in self.sections:
            span = max(section["virtual_size"], section["raw_size"])
            if section["virtual_address"] <= rva < section["virtual_address"] + span:
                return section["raw_pointer"] + (rva - section["virtual_address"])
        raise CensusError(f"rva 0x{rva:x} is not inside any section")

    def directory(self, index):
        if index >= self.directory_count:
            return 0, 0
        entry = self.directories + index * 8
        return u32(self.image, entry), u32(self.image, entry + 4)

    def descriptors(self, index):
        """IMAGE_IMPORT_DESCRIPTOR array: (thunk table rva, module name) per
        entry, ending at the zero terminator. The lookup table is preferred over
        the first-thunk table because binding rewrites the latter in place."""
        rva, _size = self.directory(index)
        if rva == 0:
            return []
        offset = self.offset(rva)
        found = []
        while True:
            lookup = u32(self.image, offset)
            name_rva = u32(self.image, offset + 12)
            first_thunk = u32(self.image, offset + 16)
            if lookup == 0 and name_rva == 0 and first_thunk == 0:
                return found
            module = cstring(self.image, self.offset(name_rva)) if name_rva else "<unnamed>"
            found.append((lookup or first_thunk, module))
            offset += 20

    def thunk_rvas(self, rva):
        if rva == 0:
            return []
        base = self.offset(rva)
        size = self.address_size
        mask = 1 << (8 * size - 1)
        found = []
        offset = base
        while True:
            entry = int.from_bytes(self.image[offset : offset + size], "little")
            if entry == 0 or entry & mask:
                return found
            found.append(entry & 0x7FFF_FFFF)
            offset += size

    def exports(self):
        """(exported names, ordinal-only function count)."""
        rva, size = self.directory(0)
        if rva == 0:
            return [], 0
        base = self.offset(rva)
        function_count = u32(self.image, base + 20)
        name_count = u32(self.image, base + 24)
        if name_count == 0:
            return [], function_count
        functions = self.offset(u32(self.image, base + 28))
        names = self.offset(u32(self.image, base + 32))
        ordinals = self.offset(u32(self.image, base + 36))
        found = []
        for index in range(name_count):
            target = u32(self.image, functions + u16(self.image, ordinals + index * 2) * 4)
            # A forwarder's target lies inside the export directory itself. The
            # ABI has none; one would mean a host resolving a symbol mr does not
            # implement, so it must not read as a plain export.
            if rva <= target < rva + size:
                found.append(cstring(self.image, self.offset(target)) + " (forwarded)")
            else:
                found.append(cstring(self.image, self.offset(u32(self.image, names + index * 4))))
        return found, max(function_count - name_count, 0)

    def import_symbols(self):
        """(module names, [(module, imported symbol name)])."""
        modules = []
        symbols = []
        for lookup, module in self.descriptors(1):
            modules.append(module)
            for hint_name_rva in self.thunk_rvas(lookup):
                symbols.append((module, cstring(self.image, self.offset(hint_name_rva) + 2)))
        return modules, symbols


def manifest_symbols(path):
    names = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line:
            names.append(line)
    return names


def registered_symbols(cmake_path):
    """The MR_CAPI_SYMBOLS list as the build file holds it, which is what the
    manifest is generated from at configure time."""
    text = Path(cmake_path).read_text(encoding="utf-8")
    match = REGISTERED.search(text)
    if match is None:
        raise CensusError(f"{Path(cmake_path).name} has no set(MR_CAPI_SYMBOLS ...) list")
    return [token for token in match.group(1).split() if token]


def header_declarations(path):
    text = Path(path).read_text(encoding="utf-8")
    return HEADER_DECL.findall(text), text


def public_headers(header_path):
    """Every file a host can include: mr.h, mr_interop.h, and the template that
    generates mr.h's version header (the generated copy is a build artifact, not a
    source)."""
    directory = Path(header_path).resolve().parent
    return [
        directory / name
        for name in sorted(os.listdir(directory))
        if name.endswith(".h") or name.endswith(".h.in")
    ]


def inspect(
    manifest_path,
    header_path,
    expect_symbols=None,
    dll_path=None,
    cmake_path=str(CMAKE_LISTS),
):
    problems = []
    stats = {
        "manifest": 0,
        "header": 0,
        "exported": 0,
        "missing": 0,
        "extra": 0,
        "ordinal_only": 0,
        "decorated": 0,
        "sdl": 0,
        "sdl_module": 0,
        "sdl_imports": 0,
        "imports": 0,
        "non_ascii": 0,
    }

    if not Path(manifest_path).is_file():
        problems.append(f"manifest not found: {manifest_path}")
        return stats, problems
    names = manifest_symbols(manifest_path)
    stats["manifest"] = len(names)
    duplicates = sorted({name for name in names if names.count(name) > 1})
    if duplicates:
        problems.append(f"manifest lists duplicate(s): {' '.join(duplicates)}")
    if expect_symbols is None:
        # Derived rather than remembered. The build file is the register the
        # manifest is generated from, so a count that only the census knew would
        # go stale on every batch that adds a symbol.
        try:
            registered = registered_symbols(cmake_path)
        except (CensusError, OSError) as error:
            problems.append(f"cannot derive the expected symbol count: {error}")
            return stats, problems
        expect_symbols = len(registered)
        absent = sorted(set(registered) - set(names))
        unregistered = sorted(set(names) - set(registered))
        if absent or unregistered:
            # Both lists are internally consistent, so the only way they differ is
            # a build directory configured before the list changed.
            problems.append(
                "manifest and MR_CAPI_SYMBOLS differ: "
                f"missing={absent} extra={unregistered} (re-run cmake configure)"
            )
    if len(names) != expect_symbols:
        problems.append(f"manifest lists {len(names)} symbol(s), expected {expect_symbols}")

    for name in names:
        if DECORATED.search(name):
            stats["decorated"] += 1
            problems.append(f"manifest entry {name} is decorated, not a C name")
        elif not SYMBOL.match(name):
            problems.append(f"manifest entry {name} breaks the mr_* function prefix rule")
        if SDL_NAME.search(name):
            stats["sdl"] += 1
            problems.append(f"manifest entry {name} drags SDL across the boundary")

    if not Path(header_path).is_file():
        problems.append(f"public header not found: {header_path}")
        return stats, problems
    declared, text = header_declarations(header_path)
    stats["header"] = len(declared)
    declared_duplicates = sorted({name for name in declared if declared.count(name) > 1})
    if declared_duplicates:
        problems.append(f"header declares duplicate(s): {' '.join(declared_duplicates)}")
    missing = sorted(set(names) - set(declared))
    extra = sorted(set(declared) - set(names))
    stats["missing"] += len(missing)
    stats["extra"] += len(extra)
    if missing:
        problems.append(f"manifest symbol(s) not declared in the header: {' '.join(missing)}")
    if extra:
        problems.append(f"header declaration(s) absent from the manifest: {' '.join(extra)}")
    if 'extern "C"' not in text:
        problems.append("public header has no extern \"C\" guard for C++ hosts")

    # Every public header, not just the one named on the command line. The census
    # above compares mr.h with the manifest, so a declaration that lands in a
    # second public header would be exported without ever being registered --
    # the one way this boundary can grow quietly. mr_interop.h is the second
    # header today and it declares no function at all: it carries a struct and
    # two spans, which is what keeps the denominator of the walk above honest.
    for header in public_headers(header_path):
        try:
            header.read_bytes().decode("ascii")
        except UnicodeDecodeError:
            stats["non_ascii"] += 1
            problems.append(
                f"{header.name} is not pure ASCII (warning C4819 for a host without /utf-8)"
            )
        for include in INCLUDE.findall(header.read_text(encoding="utf-8", errors="replace")):
            if re.search(r"sdl", include, re.IGNORECASE):
                stats["sdl"] += 1
                problems.append(f"{header.name} includes SDL: {include.strip()}")
        if header.name != Path(header_path).name:
            for name in HEADER_DECL.findall(
                header.read_text(encoding="utf-8", errors="replace")
            ):
                problems.append(
                    f"{name} is declared in {header.name}, so the manifest and mr.h "
                    "no longer describe the same export set"
                )

    if not dll_path:
        return stats, problems
    dll = Path(dll_path)
    if not dll.is_file():
        problems.append(f"module not found: {dll}")
        return stats, problems
    image = dll.read_bytes()
    if image[:4] == b"\x7fELF" or image[:4] in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe"):
        problems.append(
            f"{dll.name} is not a PE image: the export-table arm is Windows-shaped, "
            "run the manifest and header arms instead"
        )
        return stats, problems
    try:
        pe = PeImage(image)
        exports, ordinal_only = pe.exports()
        modules, imports = pe.import_symbols()
    except (CensusError, struct.error, ValueError, IndexError) as error:
        problems.append(f"{dll.name}: unreadable PE image ({error})")
        return stats, problems

    stats["exported"] = len(exports)
    stats["ordinal_only"] = ordinal_only
    stats["imports"] = len(modules)
    stats["sdl_module"] = sum(1 for module in modules if module.lower() == SDL_MODULE.lower())
    stats["sdl_imports"] = sum(
        1
        for module, symbol in imports
        if module.lower() == SDL_MODULE.lower() and SDL_NAME.search(symbol)
    )
    if ordinal_only:
        problems.append(
            f"{ordinal_only} exported function(s) have no name; an unnamed export "
            "cannot be part of a C ABI a host or an FFI binding can call"
        )
    for name in exports:
        if DECORATED.search(name):
            stats["decorated"] += 1
            problems.append(f"{dll.name} exports decorated symbol {name}")
        if SDL_NAME.search(name):
            stats["sdl"] += 1
            problems.append(f"{dll.name} exports an SDL symbol: {name}")
    for module in modules:
        if not SDL_NAME.search(module):
            continue
        if module.lower() != SDL_MODULE.lower():
            stats["sdl"] += 1
            problems.append(
                f"{dll.name} depends on {module}: the only SDL module the SDK ships "
                f"and a host can link is {SDL_MODULE}"
            )
    if stats["sdl_module"] == 0:
        problems.append(
            f"{dll.name} does not import {SDL_MODULE}: the module would carry its own "
            "SDL copy, and MrDesc.interop handles created by a host could not cross"
        )
    elif stats["sdl_module"] > 1:
        stats["sdl"] += 1
        problems.append(f"{dll.name} imports {SDL_MODULE} {stats['sdl_module']} times")
    for module, symbol in imports:
        if SDL_NAME.search(symbol) and module.lower() != SDL_MODULE.lower():
            stats["sdl"] += 1
            problems.append(f"{dll.name} imports SDL symbol {symbol} from {module}")
    missing = sorted(set(names) - set(exports))
    extra = sorted(set(exports) - set(names))
    stats["missing"] += len(missing)
    stats["extra"] += len(extra)
    if missing:
        problems.append(f"manifest symbol(s) not exported: {' '.join(missing)}")
    if extra:
        problems.append(f"exported symbol(s) absent from the manifest: {' '.join(extra)}")
    return stats, problems


def print_report(stats, problems):
    print(
        "capi census: manifest={manifest} header={header} exported={exported} "
        "missing={missing} extra={extra} ordinal-only={ordinal_only} "
        "decorated={decorated} sdl={sdl} sdl-module={sdl_module} "
        "sdl-imports={sdl_imports} imports={imports} "
        "non-ascii={non_ascii}".format(**stats)
    )
    for problem in problems:
        print(f"capi census: problem: {problem}")
    print("capi census: FAIL" if problems else "capi census: PASS")


def build_pe(exports, imports, ordinal_only=0):
    """A synthetic PE32+ image with just the structure the census reads: one
    section holding the export directory, its three tables, the import
    descriptors and the strings they point at."""
    section_rva = 0x1000
    raw_pointer = 0x400
    body = bytearray()

    def put(data):
        offset = len(body)
        body.extend(data)
        return section_rva + offset

    def cstr(text):
        return put(text.encode("utf-8") + b"\0")

    def hinted(symbol):
        """IMAGE_IMPORT_HINT_NAME: a two-byte ordinal, then the name."""
        return put(struct.pack("<H", 0) + symbol.encode("utf-8") + b"\0")

    name_strings = [cstr(name) for name in exports]
    code = put(b"\xc3" * 16)
    module_strings = []
    lookup_tables = []
    for module, symbols in imports:
        entries = bytearray()
        for symbol in symbols:
            entries.extend(struct.pack("<Q", hinted(symbol)))
        entries.extend(b"\0" * 8)
        module_strings.append(cstr(module))
        lookup_tables.append(put(bytes(entries)))

    export_directory = len(body)
    body.extend(b"\0" * 40)
    names_table = put(struct.pack(f"<{len(exports)}I", *name_strings)) if exports else put(b"\0")
    ordinals_table = (
        put(struct.pack(f"<{len(exports)}H", *range(len(exports)))) if exports else put(b"\0")
    )
    function_count = len(exports) + ordinal_only
    functions_table = (
        put(struct.pack(f"<{function_count}I", *[code] * function_count))
        if function_count
        else put(b"\0")
    )
    struct.pack_into("<I", body, export_directory + 12, name_strings[0] if exports else 0)
    struct.pack_into("<I", body, export_directory + 16, 1)
    struct.pack_into("<I", body, export_directory + 20, function_count)
    struct.pack_into("<I", body, export_directory + 24, len(exports))
    struct.pack_into("<I", body, export_directory + 28, functions_table)
    struct.pack_into("<I", body, export_directory + 32, names_table)
    struct.pack_into("<I", body, export_directory + 36, ordinals_table)

    import_directory = len(body)
    body.extend(b"\0" * (20 * (len(imports) + 1)))
    for index, (_module, _symbols) in enumerate(imports):
        descriptor = import_directory + index * 20
        struct.pack_into("<I", body, descriptor + 0, lookup_tables[index])
        struct.pack_into("<I", body, descriptor + 12, module_strings[index])
        struct.pack_into("<I", body, descriptor + 16, lookup_tables[index])

    optional = 0x44 + 20
    first_section = optional + 240
    headers = first_section + 40
    assert headers <= raw_pointer, "fixture headers must fit before the section body"

    image = bytearray(b"\0" * raw_pointer)
    image[0:2] = b"MZ"
    struct.pack_into("<I", image, 0x3C, 0x40)
    image[0x40:0x44] = b"PE\0\0"
    struct.pack_into("<H", image, 0x44, 0x8664)
    struct.pack_into("<H", image, 0x46, 1)
    struct.pack_into("<H", image, 0x54, 240)
    struct.pack_into("<H", image, optional, 0x20B)
    struct.pack_into("<I", image, optional + 108, 16)
    struct.pack_into("<I", image, optional + 112, section_rva + export_directory)
    struct.pack_into("<I", image, optional + 116, 40)
    struct.pack_into("<I", image, optional + 120, section_rva + import_directory)
    struct.pack_into("<I", image, optional + 124, 20 * (len(imports) + 1))
    image[first_section : first_section + 8] = b".text\0\0\0"
    struct.pack_into("<I", image, first_section + 8, len(body))
    struct.pack_into("<I", image, first_section + 12, section_rva)
    struct.pack_into("<I", image, first_section + 16, len(body))
    struct.pack_into("<I", image, first_section + 20, raw_pointer)
    return bytes(image) + bytes(body)


def selftest():
    names = ["mr_alpha", "mr_beta_frame", "mr_destroy"]

    def header_text(extra=""):
        return (
            "extern \"C\"\n{\n" + extra
            + "MR_API int mr_alpha(void);\n"
            "MR_API void mr_beta_frame(int x);\n"
            "MR_API void mr_destroy(void* h);\n"
            "}\n"
        )

    def expect(condition, label):
        if not condition:
            print(f"selftest: FAIL ({label})")
            sys.exit(1)

    with tempfile.TemporaryDirectory(prefix="mr-ci-capi-") as temp:
        root = Path(temp)
        manifest = root / "api-manifest.txt"
        header = root / "mr.h"

        def write_manifest(entries):
            manifest.write_text("\n".join(entries) + "\n", encoding="utf-8")

        write_manifest(names)
        header.write_text(header_text(), encoding="utf-8")

        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(not problems, "clean fixture must pass")

        # The second public header, in mr_interop.h's shape. The census walks every
        # file a host can include, so a function or an SDL include that lands there
        # -- outside the register mr.h and the manifest agree on -- has to be named,
        # or the export set could grow without a single count changing.
        sibling = root / "mr_interop.h"
        sibling.write_text("typedef struct MrX { unsigned s; } MrX;\n", encoding="utf-8")
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(not problems, "a second header with a struct and no include stays clean")
        sibling.write_text(
            "#include <SDL3/SDL.h>\nMR_API void mr_interop_thing(void);\n", encoding="utf-8"
        )
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(
            any("mr_interop_thing" in problem and "mr_interop.h" in problem for problem in problems),
            "a function declared in a second public header must be named",
        )
        expect(
            any("mr_interop.h includes SDL" in problem for problem in problems),
            "an SDL include in a second public header must be named",
        )
        sibling.unlink()

        cmake = root / "CMakeLists.txt"
        cmake.write_text(
            "set(MR_CAPI_SYMBOLS\n  mr_alpha\n  mr_beta_frame\n  mr_destroy)\n",
            encoding="utf-8",
        )
        _, problems = inspect(manifest, header, cmake_path=str(cmake))
        expect(not problems, "the derived count must pass a manifest from the same list")

        write_manifest(names + ["mr_gamma"])
        header.write_text(header_text("MR_API void mr_gamma(void);\n"), encoding="utf-8")
        _, problems = inspect(manifest, header, cmake_path=str(cmake))
        expect(problems, "a manifest ahead of the build file must fail the derivation")
        write_manifest(names)
        header.write_text(header_text(), encoding="utf-8")

        cmake.write_text("project(x)\n", encoding="utf-8")
        _, problems = inspect(manifest, header, cmake_path=str(cmake))
        expect(problems, "a build file without the symbol list must fail with the reason")
        cmake.write_text(
            "set(MR_CAPI_SYMBOLS\n  mr_alpha\n  mr_beta_frame\n  mr_destroy)\n",
            encoding="utf-8",
        )

        dll = root / "mr.dll"
        clean_dll = build_pe(
            names,
            [("KERNEL32.dll", ["GetProcAddress", "LoadLibraryA"]),
             ("SDL3.dll", ["SDL_CreateGPUDevice", "SDL_GetError"])],
        )
        dll.write_bytes(clean_dll)
        stats, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(not problems, "clean fixture with a PE export table must pass")
        expect(
            stats["manifest"] == 3 and stats["header"] == 3 and stats["exported"] == 3,
            "clean fixture counts",
        )
        expect(
            stats["imports"] == 2 and stats["sdl_module"] == 1
            and stats["sdl_imports"] == 2 and stats["sdl"] == 0
            and stats["non_ascii"] == 0,
            "clean fixture import and hygiene counts",
        )

        write_manifest(names + ["mr_extra"])
        _, problems = inspect(manifest, header, expect_symbols=4)
        expect(problems, "a manifest symbol the header does not declare must fail")
        write_manifest(names)
        renamed = header_text("#include <stdint.h>\n").replace("mr_destroy", "mr_gone")
        header.write_text(renamed, encoding="utf-8")
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a header declaration absent from the manifest must fail")
        header.write_text(header_text("#include <stdint.h>\n"), encoding="utf-8")

        write_manifest(names + [names[0]])
        _, problems = inspect(manifest, header, expect_symbols=4)
        expect(problems, "a duplicate manifest entry must fail")

        write_manifest(names[:1])
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a short manifest must fail")

        write_manifest(["MrCreate"] + names[1:])
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a name outside the mr_* prefix rule must fail")

        write_manifest(["??0Session@@QAE@XZ"] + names[1:])
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a decorated manifest entry must fail")

        write_manifest(["SDL_CreateWindow"] + names[1:])
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "an SDL manifest entry must fail")

        write_manifest(names)
        header.write_text(header_text().replace('extern "C"', "extern"), encoding="utf-8")
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a header without an extern C guard must fail")

        header.write_text(header_text("#include <SDL3/SDL_gpu.h>\n"), encoding="utf-8")
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a header that includes SDL must fail")

        header.write_text(header_text("/* \u4e2d\u6587 */\n"), encoding="utf-8")
        _, problems = inspect(manifest, header, expect_symbols=3)
        expect(problems, "a non-ASCII public header must fail")

        header.write_text(header_text(), encoding="utf-8")
        dll.write_bytes(build_pe(names + ["?leak@@YAXXZ"], []))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "an export absent from the manifest must fail")

        dll.write_bytes(build_pe(names[:1], [("mr.dll", ["mr_alpha"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a manifest symbol the module does not export must fail")

        dll.write_bytes(build_pe(names, [], ordinal_only=2))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "an ordinal-only export must fail")

        dll.write_bytes(build_pe(names, [("user32.dll", ["SDL_CreateWindow"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "an imported SDL symbol must fail")

        dll.write_bytes(build_pe(names, [("SDL3.dll", ["SDL_GetError"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(not problems, "an SDL3.dll import is the permitted shared-runtime shape")

        dll.write_bytes(build_pe(names, [("SDL2.dll", ["SDL_GetError"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "an SDL module other than SDL3.dll must fail")

        dll.write_bytes(build_pe(names, [("SDL3.dll", ["__guard_fids_table"]),
                                        ("SDL3.dll", ["SDL_GetError"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a duplicated SDL3.dll import must fail")

        dll.write_bytes(build_pe(names, [("KERNEL32.dll", ["GetProcAddress"])]))
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a module that carries its own SDL copy must fail")

        dll.write_bytes(b"\x7fELF\x02\x01\x01" + b"\0" * 64)
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a non-PE module must fail with the reason")

        dll.write_bytes(b"not an image at all")
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a file without an MZ header must fail")

        dll.write_bytes(clean_dll[:-8])
        _, problems = inspect(manifest, header, expect_symbols=3, dll_path=dll)
        expect(problems, "a truncated module must fail instead of reading past its end")

    print("selftest: PASS")
    return 0


def main():
    parser = argparse.ArgumentParser(description="M7-00 S2 libmr C ABI symbol census")
    parser.add_argument("--manifest", help="api-manifest.txt written by CMake at configure time")
    parser.add_argument(
        "--header",
        default=str(ROOT / "include" / "mr" / "mr.h"),
        help="public header to read declarations from (default: include/mr/mr.h)",
    )
    parser.add_argument("--dll", help="built module whose export table is compared (Windows only)")
    parser.add_argument(
        "--expect-symbols",
        type=int,
        default=None,
        help="count the manifest must hold (default: derive it from MR_CAPI_SYMBOLS)",
    )
    parser.add_argument(
        "--cmake-list",
        default=str(CMAKE_LISTS),
        help="build file the MR_CAPI_SYMBOLS list is read from (default: CMakeLists.txt)",
    )
    parser.add_argument(
        "--selftest", action="store_true", help="prove the census catches its failure modes"
    )
    args = parser.parse_args()

    if args.selftest:
        return selftest()
    if not args.manifest:
        parser.error("--manifest is required unless --selftest is used")

    stats, problems = inspect(
        args.manifest, args.header, args.expect_symbols, args.dll, args.cmake_list
    )
    print_report(stats, problems)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
