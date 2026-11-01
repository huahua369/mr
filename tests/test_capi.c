/* M7-00 S2 ABI unit test.
 *
 * This translation unit is C11, and <mr/mr.h> plus the import library are the
 * only parts of the project it can see -- that is the build-time half of the
 * "C clean" criterion: the public header needs no C++, no SDL include path and
 * no src/ header. Everything asserted here is device-free, because the CI
 * arms that run ctest have no GPU: not one call below opens a window.
 *
 * The header is pure ASCII on purpose (mr_build_options' /utf-8 does not reach
 * a target that links libmr PRIVATE), so this file keeps to ASCII too.
 */
#include <mr/mr.h>

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int condition, const char* expression, int line)
{
    if (!condition) {
        (void)printf("FAIL line %d: %s\n", line, expression);
        ++failures;
    }
}

#define CHECK(expression) check((expression), #expression, __LINE__)

/* The size-first POD rule, checked at compile time. _Static_assert is the C11
 * spelling MSVC's C mode accepts; the bare static_assert macro from
 * <assert.h> does not take offsetof there (measured: error C2057). */
_Static_assert(offsetof(MrDesc, size) == 0, "MrDesc.size must be the first field");
_Static_assert(sizeof(MrDesc) >= 4, "MrDesc must carry its own size");
_Static_assert(offsetof(MrDesc, model_path) >= 4, "the descriptor keeps size first");

/* S4 exercised the size-first rule for real: shader_dir was appended, so the v0
 * span stayed 52 bytes and the library reads the tail only above it. Pinned as
 * numbers because a host written in another language re-declares this layout and
 * cannot see the C library's reasoning. */
_Static_assert(MR_DESC_V0_SIZE == 52u, "the v0 layout span is frozen at 52 bytes");
_Static_assert(MR_DESC_LATEST_SIZE == 64u, "the tail field ends the layout at 64 bytes");
_Static_assert(offsetof(MrDesc, shader_dir) == 56u, "shader_dir is the last field");
_Static_assert(MR_DESC_V0_SIZE < MR_DESC_LATEST_SIZE, "S4 grew the layout");
_Static_assert(
    MR_DESC_LATEST_SIZE == (uint32_t)sizeof(MrDesc), "the published span is the whole struct");

/* Version numbers are derived from project(mr VERSION ...) at configure time;
 * a bump of the major to 1 is the deliberate edit that changes MR_ABI_VERSION. */
static void testVersionIsDerived(void)
{
    CHECK(MR_ABI_VERSION == 0);
    CHECK(MR_VERSION_MAJOR == 0);
    /* An unexpanded template would still hold the '@' of the placeholder. */
    CHECK(MR_VERSION_STRING[0] == '0');
    CHECK(strchr(MR_VERSION_STRING, '@') == 0);
}

/* The error model is a stable numeric contract, so the enumerators are pinned
 * by value: a host written in another language re-declares these numbers. */
static void testResultValues(void)
{
    CHECK(MR_OK == 0);
    CHECK(MR_ERR_INVALID_ARGUMENT == 1);
    CHECK(MR_ERR_OUT_OF_MEMORY == 2);
    CHECK(MR_ERR_DEVICE_LOST == 3);
    CHECK(MR_ERR_ASSET == 4);
    CHECK(MR_ERR_INTERNAL == 5);
}

static void testDescriptorInitialiser(void)
{
    MrDesc desc = MR_DESC_INIT;
    CHECK(desc.size == (uint32_t)sizeof(MrDesc));
    CHECK(desc.model_path == 0);
    CHECK(desc.asset_root == 0);
    CHECK(desc.driver == 0);
    CHECK(desc.width == 0u);
    CHECK(desc.height == 0u);
    CHECK(desc.msaa == 0u);
    CHECK(desc.scene_index == -1);
    CHECK(desc.hidden == 0u);
    CHECK(desc.shader_dir == 0);
    CHECK(desc.size == MR_DESC_LATEST_SIZE);
}

/* Runs before any failing call, so the error slot is still empty. */
static void testEmptyErrorIsAValidCopy(void)
{
    char text[64];
    text[0] = '#';
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(text[0] == '\0');
}

static void testCreateGuards(void)
{
    char text[128];
    MrDesc desc = MR_DESC_INIT;

    CHECK(mr_create(0) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: desc is null.") == 0);

    desc.size = 1u;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrDesc.size is below the v0 layout size.") == 0);

    /* The last byte that is still refused. The matching acceptance arm -- a v0
     * span descriptor that gets past this gate -- cannot run here, because past
     * the gate means as far as SDL_Init; tools/abi_ctypes.py runs that half from
     * a host that is allowed to open a window. */
    desc.size = MR_DESC_V0_SIZE - 1u;
    CHECK(mr_create(&desc) == 0);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_create: MrDesc.size is below the v0 layout size.") == 0);
}

/* mr_capture answers before it touches the renderer, so both argument errors are
 * reachable without a device -- and a null path must not reach the readback. */
static void testCaptureGuards(void)
{
    char text[128];
    CHECK(mr_capture(0, "out/capi-never-written.bmp") == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_capture: renderer is null.") == 0);
}

static void testNullHandleIsRejected(void)
{
    char text[128];
    CHECK(mr_begin_frame(0, 0.016f) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(text, (uint32_t)sizeof(text)) == MR_OK);
    CHECK(strcmp(text, "mr_begin_frame: renderer is null.") == 0);
    /* Documented as allowed: destroying nothing is not an error. */
    mr_destroy(0);
}

/* The buffer contract, measured against a 33 byte message this arm plants
 * itself. Every arm refills the storage and plants a canary one byte past the
 * capacity the library is told about, so an over-write is visible instead of
 * looking like untouched padding. */
static MrResult copyError(char* storage, size_t capacity, size_t storageSize)
{
    size_t index;
    for (index = 0; index < storageSize; ++index) {
        storage[index] = '#';
    }
    if (capacity < storageSize) {
        storage[capacity] = '@';
    }
    return mr_get_last_error(storage, (uint32_t)capacity);
}

static void testErrorBufferContract(void)
{
    char storage[64];
    const char* message = "mr_begin_frame: renderer is null.";
    const size_t length = strlen(message);

    CHECK(length == 33u);
    /* Plant the message here rather than borrowing whatever the previous test
     * left in the slot, so a new guard arm cannot silently re-target this
     * contract -- the exact fit and one-byte-short arms read these bytes. */
    CHECK(mr_begin_frame(0, 0.016f) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(storage, 0u) == MR_ERR_INVALID_ARGUMENT);
    CHECK(mr_get_last_error(0, 16u) == MR_ERR_INVALID_ARGUMENT);

    /* Four bytes of a 33 byte message: capacity - 1 characters, then a NUL. */
    CHECK(copyError(storage, 4u, sizeof(storage)) == MR_ERR_OUT_OF_MEMORY);
    CHECK(strcmp(storage, "mr_") == 0);
    CHECK(storage[4] == '@');

    /* Exact fit, NUL included, is MR_OK. */
    CHECK(copyError(storage, length + 1u, sizeof(storage)) == MR_OK);
    CHECK(strcmp(storage, message) == 0);
    CHECK(storage[length + 1u] == '@');

    /* One byte short: the copy loses its last character and says so. */
    CHECK(copyError(storage, length, sizeof(storage)) == MR_ERR_OUT_OF_MEMORY);
    CHECK(storage[length - 1u] == '\0');
    CHECK(storage[length] == '@');
}

int main(void)
{
    testVersionIsDerived();
    testResultValues();
    testDescriptorInitialiser();
    testEmptyErrorIsAValidCopy();
    testCreateGuards();
    testNullHandleIsRejected();
    testCaptureGuards();
    testErrorBufferContract();

    if (failures != 0) {
        (void)printf("%d check(s) failed\n", failures);
        return 1;
    }

    (void)printf("mr_capi: ABI %d, libmr %s, MrDesc %u bytes (v0 span %u)\n",
                 MR_ABI_VERSION, MR_VERSION_STRING,
                 (unsigned)sizeof(MrDesc), (unsigned)MR_DESC_V0_SIZE);
    (void)printf("all capi checks passed\n");
    return 0;
}
