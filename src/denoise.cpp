#include "denoise.h"

#if __has_include(<OpenImageDenoise/oidn.h>)
#include <OpenImageDenoise/oidn.h>
#include <memory>

bool denoiseBeauty(const std::filesystem::path& directory, ImageSize size,
                   std::vector<ViewportPixel>& pixels)
{
    const auto path = directory / L"oidn" / L"bin" / L"OpenImageDenoise.dll";
    const auto module = LoadLibraryExW(path.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!module) return false;
    const std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> library(module, FreeLibrary);
#define OIDN_PROC(name) const auto name = reinterpret_cast<decltype(&::name)>(GetProcAddress(module, #name))
    OIDN_PROC(oidnNewDevice);
    OIDN_PROC(oidnReleaseDevice);
    OIDN_PROC(oidnCommitDevice);
    OIDN_PROC(oidnGetDeviceError);
    OIDN_PROC(oidnNewFilter);
    OIDN_PROC(oidnReleaseFilter);
    OIDN_PROC(oidnSetSharedFilterImage);
    OIDN_PROC(oidnSetFilterBool);
    OIDN_PROC(oidnCommitFilter);
    OIDN_PROC(oidnExecuteFilter);
#undef OIDN_PROC
    if (!oidnNewDevice || !oidnReleaseDevice || !oidnCommitDevice || !oidnGetDeviceError ||
        !oidnNewFilter || !oidnReleaseFilter || !oidnSetSharedFilterImage || !oidnSetFilterBool ||
        !oidnCommitFilter || !oidnExecuteFilter) return false;

    const auto device = oidnNewDevice(OIDN_DEVICE_TYPE_CPU);
    if (!device) return false;
    const std::unique_ptr<std::remove_pointer_t<OIDNDevice>, decltype(oidnReleaseDevice)>
        deviceOwner(device, oidnReleaseDevice);
    oidnCommitDevice(device);
    if (oidnGetDeviceError(device, nullptr) != OIDN_ERROR_NONE) return false;
    const auto filter = oidnNewFilter(device, "RT");
    if (!filter) return false;
    const std::unique_ptr<std::remove_pointer_t<OIDNFilter>, decltype(oidnReleaseFilter)>
        filterOwner(filter, oidnReleaseFilter);
    for (const char* name : {"color", "output"}) {
        oidnSetSharedFilterImage(filter, name, pixels.data(), OIDN_FORMAT_FLOAT3,
                                 size.width, size.height, 0, sizeof(ViewportPixel), 0);
    }
    oidnSetFilterBool(filter, "hdr", true);
    oidnCommitFilter(filter);
    if (oidnGetDeviceError(device, nullptr) != OIDN_ERROR_NONE) return false;
    oidnExecuteFilter(filter);
    return oidnGetDeviceError(device, nullptr) == OIDN_ERROR_NONE;
}
#else
bool denoiseBeauty(const std::filesystem::path&, ImageSize, std::vector<ViewportPixel>&)
{
    return false;
}
#endif
