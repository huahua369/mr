// Validates DXIL containers with the DirectX validator, the same code the
// D3D12 runtime uses. dxil.dll is loaded at runtime so the tool carries no
// link-time dependency on the DXC installation.

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <unknwn.h>
#include <dxcapi.h>

namespace {

class BufferBlob final : public IDxcBlob
{
public:
    explicit BufferBlob(const std::vector<std::uint8_t>& bytes)
        : data_(bytes.data())
        , size_(bytes.size())
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (!object) {
            return E_POINTER;
        }
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDxcBlob)) {
            *object = static_cast<IDxcBlob*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG references = --references_;
        if (references == 0) {
            delete this;
        }
        return references;
    }

    LPVOID STDMETHODCALLTYPE GetBufferPointer() override
    {
        return const_cast<std::uint8_t*>(data_);
    }

    SIZE_T STDMETHODCALLTYPE GetBufferSize() override { return size_; }

private:
    ~BufferBlob() = default;

    const std::uint8_t* data_;
    SIZE_T size_;
    ULONG references_ = 1;
};

std::string formatHresult(HRESULT result)
{
    char text[32];
    std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(result));
    return text;
}

struct ResultText
{
    HRESULT call = E_FAIL;
    HRESULT status = E_FAIL;
    DWORD exception = 0;
    std::size_t length = 0;
    char text[1024] = {};
};

// dxil.dll reads past the container on some malformed inputs, so every call
// into it is contained; a crash must fail the build, not kill the tool.
HRESULT validateGuarded(
    IDxcValidator* validator, IDxcBlob* blob, IDxcOperationResult** result, DWORD& exception)
{
    exception = 0;
    __try {
        return validator->Validate(blob, DxcValidatorFlags_Default, result);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        exception = GetExceptionCode();
        *result = nullptr;
        return E_FAIL;
    }
}

void readResultGuarded(IDxcOperationResult* result, ResultText& outcome)
{
    __try {
        outcome.call = result->GetStatus(&outcome.status);
        if (SUCCEEDED(outcome.call)) {
            IDxcBlobEncoding* errors = nullptr;
            const HRESULT errorsCall = result->GetErrorBuffer(&errors);
            if (SUCCEEDED(errorsCall) && errors) {
                const SIZE_T size = errors->GetBufferSize();
                const char* data = static_cast<const char*>(errors->GetBufferPointer());
                const std::size_t copy = size < sizeof(outcome.text) - 1
                    ? static_cast<std::size_t>(size)
                    : sizeof(outcome.text) - 1;
                for (std::size_t index = 0; index < copy; ++index) {
                    outcome.text[index] = data[index];
                }
                outcome.length = copy;
                errors->Release();
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outcome.exception = GetExceptionCode();
    }
}

void releaseGuarded(IUnknown* object, DWORD& exception)
{
    exception = 0;
    __try {
        object->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        exception = GetExceptionCode();
    }
}

struct Validator
{
    HMODULE module = nullptr;
    IDxcValidator* validator = nullptr;

    ~Validator()
    {
        if (validator) {
            validator->Release();
        }
        if (module) {
            FreeLibrary(module);
        }
    }

    bool open(const char* libraryPath, std::string& error)
    {
        module = LoadLibraryA(libraryPath);
        if (!module) {
            error = "LoadLibrary failed with error " + std::to_string(GetLastError());
            return false;
        }
        const auto create = reinterpret_cast<DxcCreateInstanceProc>(
            GetProcAddress(module, "DxcCreateInstance"));
        if (!create) {
            error = "dxil.dll does not export DxcCreateInstance";
            return false;
        }
        const HRESULT result = create(
            CLSID_DxcValidator, __uuidof(IDxcValidator), reinterpret_cast<void**>(&validator));
        if (FAILED(result) || !validator) {
            error = "DxcCreateInstance(CLSID_DxcValidator) failed with " + formatHresult(result);
            return false;
        }
        return true;
    }

    bool validate(const std::vector<std::uint8_t>& bytes, std::string& error) const
    {
        if (!validator) {
            error = "validator is not initialized";
            return false;
        }
        BufferBlob* blob = new BufferBlob(bytes);
        IDxcOperationResult* result = nullptr;
        DWORD exception = 0;
        const HRESULT call = validateGuarded(validator, blob, &result, exception);
        blob->Release();
        if (exception != 0) {
            error = "validator crashed on the container (exception "
                + formatHresult(static_cast<HRESULT>(exception)) + ")";
            return false;
        }
        if (FAILED(call)) {
            error = "Validate call failed with " + formatHresult(call);
            return false;
        }
        if (!result) {
            error = "validator returned no operation result";
            return false;
        }
        ResultText outcome;
        readResultGuarded(result, outcome);
        DWORD releaseException = 0;
        releaseGuarded(result, releaseException);
        if (outcome.exception != 0 || releaseException != 0) {
            const HRESULT crashed = static_cast<HRESULT>(
                outcome.exception != 0 ? outcome.exception : releaseException);
            error = "validator crashed while reporting the result (exception "
                + formatHresult(crashed) + ")";
            return false;
        }
        if (FAILED(outcome.call)) {
            error = "reading the validator result failed with " + formatHresult(outcome.call);
            return false;
        }
        if (FAILED(outcome.status)) {
            error = "validator rejected the container with " + formatHresult(outcome.status);
            std::size_t length = outcome.length;
            while (length > 0) {
                const char last = outcome.text[length - 1];
                if (last != '\0' && last != '\n' && last != '\r') {
                    break;
                }
                --length;
            }
            if (length > 0) {
                error += ": ";
                error.append(outcome.text, length);
            }
        }
        return SUCCEEDED(outcome.status);
    }
};

bool readFile(const char* path, std::vector<std::uint8_t>& bytes, std::string& error)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        error = "cannot open file";
        return false;
    }
    const std::streamoff size = stream.tellg();
    if (size <= 0) {
        error = "file is empty";
        return false;
    }
    bytes.resize(static_cast<std::size_t>(size));
    stream.seekg(0);
    stream.read(reinterpret_cast<char*>(bytes.data()), size);
    if (!stream) {
        error = "cannot read file";
        return false;
    }
    return true;
}

int printUsage()
{
    std::fprintf(stderr,
        "usage: dxil_validate --dxil <dxil.dll> [--selftest] <container.dxil>...\n"
        "  --dxil <path>  validator library to load\n"
        "  --selftest     also require a truncated copy of the first container to be rejected\n");
    return 2;
}

}

int main(int argc, char** argv)
{
    const char* dxilPath = nullptr;
    bool selftest = false;
    std::vector<const char*> containers;
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--dxil") {
            if (++index >= argc) {
                return printUsage();
            }
            dxilPath = argv[index];
        } else if (argument == "--selftest") {
            selftest = true;
        } else if (argument == "--help" || argument == "-h") {
            printUsage();
            return 0;
        } else if (!argument.empty() && argument[0] == '-') {
            std::fprintf(stderr, "dxil_validate: unknown option '%s'\n", argument.c_str());
            return printUsage();
        } else {
            containers.push_back(argv[index]);
        }
    }
    if (!dxilPath || containers.empty()) {
        return printUsage();
    }

    Validator validator;
    std::string error;
    if (!validator.open(dxilPath, error)) {
        std::fprintf(stderr, "dxil_validate: %s\n", error.c_str());
        return 1;
    }

    std::vector<std::uint8_t> bytes;
    std::vector<std::uint8_t> firstContainer;
    std::size_t validated = 0;
    for (const char* path : containers) {
        if (!readFile(path, bytes, error)) {
            std::fprintf(stderr, "dxil_validate: %s: %s\n", path, error.c_str());
            return 1;
        }
        if (!validator.validate(bytes, error)) {
            std::fprintf(stderr, "DXIL validation failed: %s: %s\n", path, error.c_str());
            return 1;
        }
        if (firstContainer.empty()) {
            firstContainer = bytes;
        }
        ++validated;
    }
    std::printf("DXIL validated: %zu/%zu container(s)\n", validated, containers.size());

    if (selftest) {
        if (firstContainer.size() < 2) {
            std::fprintf(stderr, "DXIL selftest failed: the first container is too small to truncate\n");
            return 1;
        }
        // A deeper cut makes dxil.dll read past the part table on some
        // containers, so the selftest removes exactly one byte.
        std::vector<std::uint8_t> truncated(firstContainer.begin(), firstContainer.end() - 1);
        std::string rejection;
        if (validator.validate(truncated, rejection)) {
            std::fprintf(stderr, "DXIL selftest failed: the validator accepted a truncated container\n");
            return 1;
        }
        std::printf("DXIL selftest: truncated container rejected (%zu -> %zu bytes): %s\n",
            firstContainer.size(), truncated.size(), rejection.c_str());
    }
    return 0;
}
