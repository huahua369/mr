#pragma once

#include <string>

namespace mr::gpu {

class Device;

// Submits a batch of buffer and texture uploads without waiting, then reads
// every destination back and compares it with the CPU reference. Used by
// --upload-probe; not on any frame path.
bool runUploadProbe(const Device& device, std::string& error);

}
