// Apple libc++ (Xcode 16.4) ships integer std::from_chars and floating-point
// std::to_chars but not floating-point std::from_chars. The vendored vgui
// editor kit parses a float formatted by std::to_chars with
// std::from_chars(..., double&) in gradient_editor.cpp. Force-include this
// shim only when CMake detects that overload is missing, so the vendored
// submodule stays untouched and toolchains with native support are unaffected.
// _LIBCPP_VERSION is not defined yet when this header is force-included, so
// the CMake probe is the sole gate for whether the shim is needed.
#if defined(__APPLE__)
#include <charconv>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <system_error>

namespace std {
inline from_chars_result from_chars(const char* first, const char* last,
    double& value, chars_format fmt = chars_format::general) noexcept
{
    if (fmt != chars_format::general)
        return {first, errc::invalid_argument};
    if (last < first)
        return {first, errc::invalid_argument};
    const std::size_t length = static_cast<std::size_t>(last - first);
    char buffer[64];
    if (length >= sizeof(buffer))
        return {first, errc::result_out_of_range};
    std::memcpy(buffer, first, length);
    buffer[length] = '\0';
    errno = 0;
    char* end = nullptr;
    const double parsed = std::strtod(buffer, &end);
    if (end == buffer)
        return {first, errc::invalid_argument};
    if (errno == ERANGE)
        return {first, errc::result_out_of_range};
    value = parsed;
    return {first + (end - buffer), errc{}};
}
} // namespace std
#endif
