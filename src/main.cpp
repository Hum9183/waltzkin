#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shobjidl.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include "brdf.h"
#include "scratches.h"
#include "mesh.h"
#include "environment.h"
#include "indirect_lighting.h"
#include "viewport.h"
#include "denoise.h"
#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <sstream>
#include <utility>
#include <vector>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <locale>
#include <fstream>
#include <cfloat>
#include <iterator>
#include <optional>
#include <future>
#include <sstream>

namespace {

constexpr wchar_t settingsKey[] = L"Software\\waltzkin";
constexpr wchar_t lookdevSectionsKey[] = L"Software\\waltzkin\\LookdevSections";

struct SettingsSection {
    const char* name;
    const wchar_t* key;
    bool open;
    bool saved = false;
};

enum class Section { renderer, postProcess, pathTracing, rasterization, debug, camera,
                     exposure, softClip, sampleLimits, diffuse, specular, directSpecular, fresnel, visibility, materials, assignments,
                     subsurface, subsurfaceExperimental, metal, rasterMetal, profiler, coat };
SettingsSection settingsSections[]{
    {"renderer", L"renderer", true}, {"post-process", L"post-process", true},
    {"path-tracing", L"path-tracing", true}, {"rasterization", L"rasterization", true},
    {"debug", L"debug", true}, {"camera", L"camera", true},
    {"exposure", L"exposure", false}, {"soft-clip", L"soft-clip", false},
    {"sample-limits", L"sample-limits", false}, {"diffuse", L"diffuse", true},
    {"specular", L"specular", true}, {"direct-specular", L"direct-specular", false},
    {"fresnel", L"fresnel", false}, {"visibility", L"visibility", false},
    {"materials", L"materials", true}, {"assignments", L"assignments", false},
    {"subsurface", L"subsurface", true}, {"sss-experimental", L"sss-experimental", false},
    {"metal", L"metal", true}, {"raster-metal", L"raster-metal", true},
    {"gpu-profiler", L"gpu-profiler", false}, {"coat", L"coat", true},
};
static_assert(std::size(settingsSections) == static_cast<unsigned>(Section::coat) + 1);

void loadSection(SettingsSection& section, const wchar_t* key)
{
    DWORD open = 0;
    DWORD size = sizeof(open);
    if (RegGetValueW(HKEY_CURRENT_USER, lookdevSectionsKey, key, RRF_RT_REG_DWORD,
                     nullptr, &open, &size) == ERROR_SUCCESS) {
        section.open = open != 0;
        section.saved = true;
    }
}

bool saveSection(SettingsSection& section, bool open)
{
    const DWORD value = open;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, lookdevSectionsKey, section.key, REG_DWORD, &value, sizeof(value))
        != ERROR_SUCCESS) return false;
    section.open = open;
    section.saved = true;
    return true;
}

bool lookdevTreeNode(Section item, const char* label, ImGuiTreeNodeFlags flags = 0)
{
    auto& section = settingsSections[static_cast<unsigned>(item)];
    if (!section.saved && ImGui::GetStateStorage()->GetInt(ImGui::GetID(label), -1) == -1) {
        // Preserve preferences written by builds that used the numeric ImGui ID.
        const auto legacy = std::to_wstring(ImGui::GetID(label));
        loadSection(section, legacy.c_str());
        if (section.saved) saveSection(section, section.open);
    }
    ImGui::SetNextItemOpen(section.open, ImGuiCond_Always);
    const bool open = ImGui::TreeNodeEx(label, flags);
    if (ImGui::IsItemToggledOpen()) {
        section.open = open;
        saveSection(section, open);
    }
    return open;
}

void saveWindowPlacement(HWND window, const wchar_t* name = L"WindowPlacement")
{
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (GetWindowPlacement(window, &placement)) {
        RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, name,
                        REG_BINARY, &placement, sizeof(placement));
    }
}

void showWindowAtPreviousPosition(HWND window, int showCommand, const wchar_t* name = L"WindowPlacement")
{
    WINDOWPLACEMENT placement{};
    DWORD size = sizeof(placement);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, name,
                     RRF_RT_REG_BINARY, nullptr, &placement, &size) == ERROR_SUCCESS &&
        size == sizeof(placement) && placement.length == sizeof(placement)) {
        if (placement.showCmd != SW_SHOWMAXIMIZED) {
            placement.showCmd = showCommand == SW_SHOWNOACTIVATE ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL;
        }
        if (SetWindowPlacement(window, &placement)) return;
    }
    ShowWindow(window, showCommand);
}

Viewport viewport;
HWND controlWindow = nullptr;
constexpr UINT showControls = 0x1100;
constexpr UINT chooseImageFile = WM_APP + 3;
std::filesystem::path pendingImagePath;
std::filesystem::path lastImageFolder;
bool imageDialogOpen = false;
bool materialMenuOpen = false;

void selectImageFile(HWND owner, bool raster)
{
    using Microsoft::WRL::ComPtr;
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t filename[64];
    swprintf_s(filename, L"Waltzkin_%ls_%04d-%02d-%02d_%02d-%02d-%02d",
               raster ? L"Raster" : L"PathTracing",
               time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond);

    ComPtr<IFileSaveDialog> dialog;
    const COMDLG_FILTERSPEC formats[]{
        {L"JPEG image (*.jpg; *.jpeg)", L"*.jpg;*.jpeg"},
        {L"PNG image (*.png)", L"*.png"}
    };
    FILEOPENDIALOGOPTIONS options{};
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST)) ||
        FAILED(dialog->SetFileTypes(ARRAYSIZE(formats), formats)) ||
        FAILED(dialog->SetFileTypeIndex(1)) ||
        FAILED(dialog->SetDefaultExtension(L"jpg")) ||
        FAILED(dialog->SetFileName(filename))) {
        MessageBoxW(owner, L"Could not open the save dialog.", L"Save Image", MB_OK | MB_ICONERROR);
        return;
    }
    dialog->SetTitle(L"Save Image");
    ComPtr<IShellItem> folder;
    if (!lastImageFolder.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(lastImageFolder.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
        dialog->SetDefaultFolder(folder.Get());
    }
    for (;;) {
        const HRESULT result = dialog->Show(owner);
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        ComPtr<IShellItem> file;
        PWSTR selected = nullptr;
        if (FAILED(result) || FAILED(dialog->GetResult(&file)) ||
            FAILED(file->GetDisplayName(SIGDN_FILESYSPATH, &selected))) {
            MessageBoxW(owner, L"Could not select the image file.", L"Save Image", MB_OK | MB_ICONERROR);
            return;
        }
        std::filesystem::path path(selected);
        CoTaskMemFree(selected);
        const auto extension = path.extension().wstring();
        if (_wcsicmp(extension.c_str(), L".jpg") == 0 || _wcsicmp(extension.c_str(), L".jpeg") == 0 ||
            _wcsicmp(extension.c_str(), L".png") == 0) {
            lastImageFolder = path.parent_path();
            pendingImagePath = std::move(path);
            return;
        }
        MessageBoxW(owner, L"Use a .jpg, .jpeg, or .png file extension.", L"Save Image", MB_OK | MB_ICONWARNING);
        dialog->SetFileName(path.stem().c_str());
    }
}
std::filesystem::path buildDirectory;
std::filesystem::path assetsDirectory;
std::filesystem::path renderCacheDirectory;
constexpr UINT_PTR automationTimer = 42;
bool automationRequest = false;
bool automationWaitingForEnvironment = false;
bool automationCapture = false;
std::filesystem::path automationImagePath;
unsigned automationMinSamples = 0;
unsigned orbitFrames = 0, orbitIndex = 0;
float orbitStep = 0;

constexpr float pi = 3.14159265358979323846f;
constexpr double sceneUnitLuminance = 1000.0;
const float referenceCameraEV = static_cast<float>(std::log2(sceneUnitLuminance * pi / 2.5));

struct EnvironmentPreset {
    std::string name;
    std::string id;
    std::filesystem::path hdr;
    std::filesystem::path lightData;
    float cameraEV;
    double unitLuminance = sceneUnitLuminance;
    float yawDegrees = 0.0f, pitchDegrees = 0.0f;

    float initialStops() const { return referenceCameraEV - cameraEV; }
};
std::vector<EnvironmentPreset> environmentPresets;
std::size_t activeEnvironment = 0;
constexpr float minExposureStops = -10.0f;
constexpr float maxExposureStops = 12.0f;

enum class RenderMode { Rasterization, PathTracing };
RenderMode renderMode = RenderMode::PathTracing;
enum class SpecularIblMode {
    SplitSum = 0, Filtered64 = 1, Multilobe = 3, Filtered4 = 4, Filtered8 = 8, Filtered16 = 16, Filtered32 = 32
};
constexpr SpecularIblMode filteredSpecularModes[]{SpecularIblMode::Filtered4, SpecularIblMode::Filtered8,
    SpecularIblMode::Filtered16, SpecularIblMode::Filtered32, SpecularIblMode::Filtered64};
bool rasterBelcour = false;
bool expensiveReflection = false;
SpecularIblMode specularIblMode = SpecularIblMode::SplitSum;
int specularLobeCount = 4;
float specularMipBias = -1.0f;

int filteredSpecularSampleCount(SpecularIblMode mode)
{
    switch (mode) {
    case SpecularIblMode::Filtered4: return 4;
    case SpecularIblMode::Filtered8: return 8;
    case SpecularIblMode::Filtered16: return 16;
    case SpecularIblMode::Filtered32: return 32;
    case SpecularIblMode::Filtered64: return 64;
    default: return 0;
    }
}

int filteredSpecularSampleCount()
{
    return filteredSpecularSampleCount(specularIblMode);
}
constexpr bool defaultSoftClip = true;
bool softClip = defaultSoftClip;
constexpr unsigned transmissionTerm = 4;
constexpr unsigned transmissionComponent = 1u << transmissionTerm;
constexpr unsigned subsurfaceTerm = 5;
constexpr unsigned subsurfaceComponent = 1u << subsurfaceTerm;
constexpr unsigned componentCount = subsurfaceTerm + 1;
// Coat AOVs share the direct and indirect specular paths and their spp limits.
constexpr unsigned directCoatTerm = componentCount;
constexpr unsigned indirectCoatTerm = directCoatTerm + 1;
constexpr unsigned lightingTermCount = indirectCoatTerm + 1;
constexpr unsigned allLightingComponents = (1u << lightingTermCount) - 1u;
constexpr unsigned sampleGroup(unsigned term)
{
    return term == directCoatTerm ? 1u : term == indirectCoatTerm ? 3u : term;
}
using SampleLimits = std::array<int, componentCount>;
SampleLimits sampleLimits{16, 32, 256, 256, 256, 256};
constexpr int cameraAaOptions[]{4, 16, 64};
int cameraAaSamples = cameraAaOptions[0];
int targetSamples = 256;

bool setCameraAa(HWND window, int samples);
unsigned lightingComponents = allLightingComponents;
constexpr unsigned diffuseComponents = 1u | 4u;
constexpr unsigned specularComponents = 2u | 8u;
bool diffuseEnabled = true;
bool specularEnabled = true;
bool coatEnabled = true;
bool directFresnel = true;
bool directDistribution = true;
bool directVisibility = true;
bool directMasking = true;
bool directVisibilityDenominator = true;
bool directF0 = true;
bool directF90 = true;
using waltzkin::MetalScattering;
MetalScattering metalScattering = MetalScattering::KullaConty;
constexpr const char* metalScatteringIds[]{"kulla", "smith", "approx"};
waltzkin::MetalFresnel metalFresnel = waltzkin::MetalFresnel::Exact;
bool metalWidthLimit = false;
bool interObjectBounces = false;
enum class SubsurfaceExit { Diffuse, Refracted };
struct SubsurfaceSettings {
    SubsurfaceExit exit = SubsurfaceExit::Diffuse;
    bool shareRgb = true;
    bool snee = false;
    bool singleMis = false;

    // The additional proposals and their MIS weights assume refracted exits.
    bool useSnee() const { return exit == SubsurfaceExit::Refracted && snee; }
    bool useSingleMis() const { return exit == SubsurfaceExit::Refracted && singleMis; }
};
SubsurfaceSettings subsurface;
bool shadowsEnabled = true;
bool skyboxVisible = true;
bool actualSize = true;
bool denoiseEnabled = true;
std::atomic<unsigned> shadowRevision{0};
bool exposureEnabled = true;
float exposureEV = 0.0f;
float knee = 0.8f;

bool sceneHasCoat();
unsigned visibleLightingComponents()
{
    const unsigned enabledGroups = (diffuseEnabled ? diffuseComponents : 0u)
                                 | (specularEnabled ? specularComponents : 0u)
                                 | (renderMode == RenderMode::PathTracing && coatEnabled && sceneHasCoat()
                                    ? (1u << directCoatTerm) | (1u << indirectCoatTerm) : 0u)
                                 | (renderMode == RenderMode::PathTracing ? (transmissionComponent | subsurfaceComponent) : 0u);
    return lightingComponents & enabledGroups;
}

float dot(waltzkin::Vec3 a, waltzkin::Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

waltzkin::Vec3 cross(waltzkin::Vec3 a, waltzkin::Vec3 b)
{
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}

std::uint32_t randomBits(std::uint32_t& state)
{
    state = state * 747796405u + 2891336453u;
    const auto word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
    return word ^ (word >> 22);
}

float random01(std::uint32_t& state)
{
    return (randomBits(state) >> 8) * (1.0f / 16777216.0f);
}

struct IndirectSample {
    bool environment;
    float u, v;
};

IndirectSample indirectSobolSample(unsigned index, std::uint32_t pixelSeed, unsigned active,
                                  bool hasEnvironment, unsigned cameraSample, unsigned cameraSampleCount)
{
    // Alternate between the environment and BRDF. Within BRDF samples,
    // alternate lobes when both are active.
    const bool environment = hasEnvironment && (index & 1u) != 0;
    const unsigned techniqueIndex = index / (hasEnvironment ? 2u : 1u);
    const bool bothLobes = (active & 12u) == 12u;
    const unsigned localIndex = !environment && bothLobes ? techniqueIndex / 2u : techniqueIndex;
    // Interleave camera rays in the same directional sequence so their combined
    // samples cover the domain as one Sobol net. Shuffle which ray gets each lane.
    const unsigned lane = cameraSample ^ (pixelSeed & (cameraSampleCount - 1u));
    const unsigned sequenceIndex = localIndex * cameraSampleCount + lane;
    const unsigned sequence = environment ? 1u : bothLobes ? 2u + (techniqueIndex & 1u) : 4u;

    // The first two Sobol dimensions, digitally shifted per pixel and sequence.
    std::uint32_t seed = pixelSeed ^ (sequence * 0x9e3779b9u);
    std::uint32_t x = randomBits(seed), y = randomBits(seed);
    std::uint32_t directionX = 1u << 31, directionY = directionX;
    for (unsigned bits = sequenceIndex ^ (sequenceIndex >> 1); bits != 0; bits >>= 1) {
        if (bits & 1u) {
            x ^= directionX;
            y ^= directionY;
        }
        directionX >>= 1;
        directionY ^= directionY >> 1;
    }
    constexpr float unit = 1.0f / 16777216.0f;
    return {environment, (x >> 8) * unit, (y >> 8) * unit};
}

constexpr float defaultVerticalFov = 50.0f;
constexpr ImageSize defaultRenderSize{900, 900};
constexpr int minRenderDimension = 16;
constexpr int maxRenderDimension = 4096;
float verticalFov = defaultVerticalFov;
ImageSize renderSize = defaultRenderSize;
float yaw = pi, pitch = 0, distanceToSphere = 9.0f;
enum class Drag { none, orbit, pan, dolly };
Drag drag = Drag::none;
bool preview = false;
float panX = 0.0f, panY = 0.0f;
waltzkin::Vec3 orbitPivot{};
int selectedSphere = -1;
POINT lastMouse{};
std::atomic<unsigned> viewRevision{0};

struct Camera {
    float sy, cy, sp, cp;
    float distance, offsetX, offsetY;
    waltzkin::Vec3 pivot;
    float scaleX, scaleY;
    waltzkin::Vec3 rotate(float x, float y, float z) const
    {
        return {cy*x + sy*(cp*z-sp*y), cp*y+sp*z, -sy*x + cy*(cp*z-sp*y)};
    }
    waltzkin::Vec3 eye() const
    {
        const auto offset = rotate(offsetX, offsetY, -distance);
        return {pivot.x + offset.x, pivot.y + offset.y, pivot.z + offset.z};
    }
};

Camera currentCamera()
{
    const float scaleY = std::tan(verticalFov * pi / 360.0f);
    const float scaleX = scaleY * renderSize.width / renderSize.height;
    const bool halfTurn = std::abs(yaw) == pi;
    return {halfTurn ? 0.0f : std::sin(yaw), halfTurn ? -1.0f : std::cos(yaw),
            std::sin(pitch), std::cos(pitch),
            distanceToSphere, panX, panY, orbitPivot, scaleX, scaleY};
}

void setCameraPose(waltzkin::Vec3 position, float pitchDegrees, float yawDegrees)
{
    yaw = std::remainder(yawDegrees, 360.0f) * (pi / 180.0f);
    if (std::abs(yawDegrees) == 180.0f) yaw = std::copysign(pi, yawDegrees);
    pitch = pitchDegrees * pi / 180.0f;
    const auto camera = currentCamera();
    const waltzkin::Vec3 offset{position.x-orbitPivot.x, position.y-orbitPivot.y, position.z-orbitPivot.z};
    panX = dot(offset, camera.rotate(1, 0, 0));
    panY = dot(offset, camera.rotate(0, 1, 0));
    distanceToSphere = -dot(offset, camera.rotate(0, 0, 1));
}
void redrawView(HWND window)
{
    ++viewRevision;
    InvalidateRect(window, nullptr, FALSE);
}

void setShadows(HWND window, bool enabled)
{
    if (shadowsEnabled == enabled) return;
    shadowsEnabled = enabled;
    ++shadowRevision;
    InvalidateRect(window, nullptr, FALSE);
}

bool setCameraAa(HWND window, int samples)
{
    if (std::find(std::begin(cameraAaOptions), std::end(cameraAaOptions), samples) == std::end(cameraAaOptions)) {
        return false;
    }
    if (cameraAaSamples == samples) return true;
    cameraAaSamples = samples;
    for (auto& limit : sampleLimits) limit = std::max(limit, cameraAaSamples);
    targetSamples = *std::max_element(sampleLimits.begin(), sampleLimits.end());
    redrawView(window);
    return true;
}

void selectSphere(HWND window, int x, int y);
bool switchEnvironment(HWND window, std::size_t index);
bool environmentPending();
bool rasterSupported();
bool switchAssets(HWND window, const std::string& id);
bool switchMaterial(HWND window, const std::string& id, int slot = -1);
void switchMetalFresnel(HWND window, waltzkin::MetalFresnel mode);
void switchMetalWidthLimit(HWND window, bool enabled);
bool switchPreset(HWND window, const std::string& id);

constexpr UINT_PTR profilerTimer = 43;
bool profilerRequest = false;

bool setProfiling(HWND window, bool enable)
{
    if (enable) {
        if (!viewport.profiler.available() || !SetTimer(window, profilerTimer, 16, nullptr)) return false;
    } else {
        KillTimer(window, profilerTimer);
    }
    viewport.profiler.enable(enable);
    return true;
}

bool exportProfile()
{
    if (!viewport.profiler.size()) return false;
    std::ofstream file(buildDirectory / L"gpu-profile.csv");
    viewport.profiler.csv(file);
    file.close();
    return static_cast<bool>(file);
}

void drawProfiler(HWND window)
{
    using P = gpu::Profiler;
    auto& gpuTime = viewport.profiler;
    if (!gpuTime.available()) {
        ImGui::TextDisabled("Timestamps unavailable");
        return;
    }
    bool enabled = gpuTime.enabled();
    if (ImGui::Checkbox("Live", &enabled)) setProfiling(window, enabled);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Redraw continuously. Turn off to freeze the results.");
    ImGui::SameLine();
    if (ImGui::Button("Reset##profile")) gpuTime.reset();
    ImGui::SameLine();
    ImGui::TextDisabled("%3u / %u", gpuTime.size(), P::capacity);
    if (!gpuTime.size()) {
        ImGui::TextDisabled(enabled ? "Waiting for GPU" : "Enable Live to collect GPU times");
        return;
    }
    const auto& config = gpuTime.config();
    ImGui::Text("%s  %d x %d", config.raster ? "Raster" : "Path display", config.width, config.height);
    if (config.visibleWidth != config.width || config.visibleHeight != config.height)
        ImGui::TextDisabled("Clipped to %d x %d", config.visibleWidth, config.visibleHeight);
    if (ImGui::BeginTable("##gpu", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Pass", 0, 1.6f);
        ImGui::TableSetupColumn("N", 0, 0.65f);
        ImGui::TableSetupColumn("P50 ms", 0, 1.1f);
        ImGui::TableSetupColumn("P95 ms", 0, 1.1f);
        ImGui::TableHeadersRow();
        for (unsigned i = 0; i < P::Count; ++i) {
            const auto stats = gpuTime.stats(static_cast<P::Pass>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(P::names[i]);
            ImGui::TableNextColumn();
            ImGui::Text("%3u", stats.samples);
            for (double value : {stats.median, stats.p95}) {
                ImGui::TableNextColumn();
                if (stats.samples) ImGui::Text("%.3f", value);
                else ImGui::TextDisabled("--");
            }
        }
        ImGui::EndTable();
    }
    ImGui::TextWrapped("Excludes CPU, Settings and Present");
}

void advanceOrbit()
{
    yaw = std::remainder(yaw + orbitStep, 2.0f * pi);
    automationImagePath = buildDirectory / (L"orbit-" + std::to_wstring(++orbitIndex) + L".png");
}

void pollAutomation(HWND window)
{
    if (automationRequest) return;
    const auto& directory = buildDirectory;
    const auto request = directory / L"control.request";
    std::ifstream input(request);
    if (!input) return;
    std::string command;
    std::getline(input, command);
    input.close();
    std::error_code ec;
    if (!std::filesystem::remove(request, ec)) return;

    std::istringstream args(command);
    std::string action;
    args >> action;
    bool valid = true;
    automationCapture = false;
    automationImagePath.clear();
    automationMinSamples = 0;
    profilerRequest = action == "profiler";
    if (profilerRequest) {
        std::string op;
        args >> op;
        if (op == "on" || op == "off") valid = setProfiling(window, op == "on");
        else if (op == "reset") viewport.profiler.reset();
        else if (op == "benchmark" || op == "depth" || op == "solid" || op == "depth-solid" ||
                 op == "index" || op == "index-depth" || op == "index-solid" || op == "index-shared" ||
                 op == "cluster" || op == "cluster-depth") {
            viewport.benchmarkMode = op == "cluster" ? Viewport::Benchmark::Cluster :
                                     op == "cluster-depth" ? Viewport::Benchmark::ClusterDepth :
                                     op == "index" ? Viewport::Benchmark::Index :
                                     op == "index-depth" ? Viewport::Benchmark::IndexDepth :
                                     op == "index-solid" ? Viewport::Benchmark::IndexSolid :
                                     op == "index-shared" ? Viewport::Benchmark::IndexShared :
                                     op == "depth" ? Viewport::Benchmark::Depth :
                                     op == "solid" ? Viewport::Benchmark::Solid :
                                     op == "depth-solid" ? Viewport::Benchmark::DepthSolid : Viewport::Benchmark::Settings;
            valid = renderMode == RenderMode::Rasterization && !viewport.profiler.enabled() &&
                    renderSize.width == 1920 && renderSize.height == 1080;
            viewport.benchmarkRequested = valid;
        } else if (op == "csv") {
            std::ofstream reply(directory / L"control.reply");
            if (exportProfile()) reply << "ok file=gpu-profile.csv frames=" << viewport.profiler.size() << '\n';
            else reply << "error no samples or could not write gpu-profile.csv\n";
            return;
        } else valid = op.empty() || op == "status";
    } else if (action == "section") {
        std::string name;
        std::string operation;
        args >> name >> operation;
        const auto section = std::find_if(std::begin(settingsSections), std::end(settingsSections),
            [&name](const SettingsSection& entry) { return name == entry.name; });
        args >> std::ws;
        if (section == std::end(settingsSections) || !args.eof() ||
            (!operation.empty() && operation != "open" && operation != "closed")) {
            std::ofstream(directory / L"control.reply") << "error invalid section or state\n";
        } else if (!operation.empty() && !saveSection(*section, operation == "open")) {
            std::ofstream(directory / L"control.reply") << "error could not save section state\n";
        } else {
            std::ofstream(directory / L"control.reply") << "ok section=" << section->name
                << " state=" << (section->open ? "open" : "closed") << '\n';
            InvalidateRect(window, nullptr, FALSE);
        }
        return;
    } else if (action == "raster" || action == "path") {
        if (action == "raster" && !rasterSupported()) valid = false;
        else renderMode = action == "raster" ? RenderMode::Rasterization : RenderMode::PathTracing;
    } else if (action == "environment") {
        std::string id;
        args >> id;
        const auto preset = std::find_if(std::begin(environmentPresets), std::end(environmentPresets),
            [&id](const EnvironmentPreset& item) { return id == item.id; });
        valid = preset != std::end(environmentPresets) &&
            switchEnvironment(window, static_cast<std::size_t>(preset - std::begin(environmentPresets)));
        automationWaitingForEnvironment = valid && environmentPending() &&
            static_cast<std::size_t>(preset - std::begin(environmentPresets)) != activeEnvironment;
    } else if (action == "preset") {
        std::string id;
        valid = (args >> id) && switchPreset(window, id);
    } else if (action == "materials") {
        std::string id;
        valid = (args >> id) && switchMaterial(window, id);
    } else if (action == "assets" || action == "models") {
        std::string id;
        valid = (args >> id) && switchAssets(window, id);
    } else if (action == "assign") {
        int slot;
        std::string id;
        valid = (args >> slot >> id) && slot > 0 && switchMaterial(window, id, slot - 1);
    } else if (action == "filteredspecular") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) {
            specularIblMode = value == 1 ? SpecularIblMode::Filtered64 : SpecularIblMode::SplitSum;
        } else valid = false;
    } else if (action == "specularibl") {
        std::string mode;
        args >> mode;
        if (mode == "split") specularIblMode = SpecularIblMode::SplitSum;
        else if (mode == "filtered4") specularIblMode = SpecularIblMode::Filtered4;
        else if (mode == "filtered8") specularIblMode = SpecularIblMode::Filtered8;
        else if (mode == "filtered16") specularIblMode = SpecularIblMode::Filtered16;
        else if (mode == "filtered32") specularIblMode = SpecularIblMode::Filtered32;
        else if (mode == "filtered" || mode == "filtered64") specularIblMode = SpecularIblMode::Filtered64;
        else if (mode == "multilobe") specularIblMode = SpecularIblMode::Multilobe;
        else valid = false;
    } else if (action == "specularlobes") {
        int count;
        if ((args >> count) && std::find(std::begin(indirect::specularLobeCounts),
            std::end(indirect::specularLobeCounts), count) != std::end(indirect::specularLobeCounts)) {
            specularLobeCount = count;
        } else valid = false;
    } else if (action == "specularmipbias") {
        float value;
        if ((args >> value) && value >= -4.0f && value <= 0.0f) {
            specularMipBias = value;
        } else valid = false;
    } else if (action == "visibility" || action == "geometry" || action == "denominator") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) {
            auto& enabled = action == "visibility" ? directVisibility
                : action == "geometry" ? directMasking : directVisibilityDenominator;
            enabled = value != 0;
        } else valid = false;
    } else if (action == "distribution") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) directDistribution = value != 0;
        else valid = false;
    } else if (action == "fresnel") {
        int value;
        if ((args >> value) && value >= 0 && value <= 4) {
            directFresnel = value != 0;
            directF0 = value <= 2;
            directF90 = value == 0 || value == 1 || value == 3;
        } else valid = false;
    } else if (action == "fov") {
        float degrees;
        if ((args >> degrees) && degrees >= 1.0f && degrees <= 170.0f) {
            verticalFov = degrees;
            redrawView(window);
        } else valid = false;
    } else if (action == "resolution") {
        ImageSize size{};
        if ((args >> size.width >> size.height) &&
            size.width >= minRenderDimension && size.width <= maxRenderDimension &&
            size.height >= minRenderDimension && size.height <= maxRenderDimension) {
            renderSize = size;
            redrawView(window);
        } else valid = false;
    } else if (action == "camera") {
        waltzkin::Vec3 position{};
        float pitchDegrees, yawDegrees;
        if ((args >> position.x >> position.y >> position.z >> pitchDegrees >> yawDegrees) &&
            std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) &&
            std::isfinite(pitchDegrees) && std::isfinite(yawDegrees)) {
            orbitPivot = {};
            selectedSphere = -1;
            setCameraPose(position, std::remainder(pitchDegrees, 360.0f), std::remainder(yawDegrees, 360.0f));
            redrawView(window);
        } else valid = false;
    } else if (action == "orbit") {
        float degrees;
        if ((args >> degrees) && std::isfinite(degrees)) {
            // Capture the first frame of a turn before stationary accumulation starts.
            std::string format;
            if (args >> format) {
                if (format != "png" || renderMode != RenderMode::Rasterization) {
                    std::ofstream(directory / L"control.reply") << "error expected raster orbit degrees [png]\n";
                    return;
                }
                args >> std::ws;
                if (!args.eof()) {
                    unsigned count;
                    if (!(args >> count) || count == 0 || count > 120) {
                        std::ofstream(directory / L"control.reply") << "error expected 1-120 frames\n";
                        return;
                    }
                    orbitFrames = count;
                    orbitIndex = 0;
                    orbitStep = std::remainder(degrees, 360.0f) * pi / 180.0f;
                } else automationImagePath = directory / L"render.png";
            }
            if (orbitFrames) advanceOrbit();
            else yaw = std::remainder(yaw + std::remainder(degrees, 360.0f) * pi / 180.0f, 2.0f * pi);
            redrawView(window);
        } else valid = false;
    } else if (action == "mask") {
        unsigned value;
        if ((args >> std::hex >> value) && value <= allLightingComponents) {
            lightingComponents = value;
            diffuseEnabled = true;
            specularEnabled = true;
            coatEnabled = true;
        }
        else valid = false;
    } else if (action == "exposure") {
        float value;
        if ((args >> value) && value >= minExposureStops && value <= maxExposureStops) exposureEV = value;
        else valid = false;
    } else if (action == "exposureenabled") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) exposureEnabled = value != 0;
        else valid = false;
    } else if (action == "knee") {
        float value;
        if ((args >> value) && value >= 0 && value <= 0.99f) knee = value;
        else valid = false;
    } else if (action == "softclip") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) softClip = value != 0;
        else valid = false;
    } else if (action == "denoise") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) denoiseEnabled = value != 0;
        else valid = false;
    } else if (action == "actualsize") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) actualSize = value != 0;
        else valid = false;
    } else if (action == "skybox") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) skyboxVisible = value != 0;
        else valid = false;
    } else if (action == "shadows") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) {
            setShadows(window, value != 0);
        } else valid = false;
    } else if (action == "expensive") {
        int enabled;
        if ((args >> enabled) && (enabled == 0 || enabled == 1)) {
            expensiveReflection = enabled != 0;
        }
        else valid = false;
    } else if (action == "rasterfresnel") {
        std::string mode;
        if ((args >> mode) && (mode == "schlick" || mode == "belcour")) rasterBelcour = mode == "belcour";
        else valid = false;
    } else if (action == "metalfresnel") {
        std::string mode;
        if ((args >> mode) && (mode == "exact" || mode == "approx")) {
            switchMetalFresnel(window, mode == "exact" ? waltzkin::MetalFresnel::Exact
                                                       : waltzkin::MetalFresnel::Approximate);
        } else valid = false;
    } else if (action == "metalwidthlimit") {
        std::string value;
        if ((args >> value) && (value == "0" || value == "1")) switchMetalWidthLimit(window, value == "1");
        else valid = false;
    } else if (action == "metalms") {
        std::string mode;
        args >> mode;
        const auto found = std::find(std::begin(metalScatteringIds), std::end(metalScatteringIds), mode);
        if (found != std::end(metalScatteringIds)) {
            const auto next = static_cast<MetalScattering>(found - metalScatteringIds);
            if (metalScattering != next) redrawView(window);
            metalScattering = next;
        } else valid = false;
    } else if (action == "sssexit") {
        std::string mode;
        if ((args >> mode) && (mode == "diffuse" || mode == "refracted")) {
            const auto next = mode == "diffuse" ? SubsurfaceExit::Diffuse : SubsurfaceExit::Refracted;
            if (subsurface.exit != next) redrawView(window);
            subsurface.exit = next;
        } else valid = false;
    } else if (action == "bounces" || action == "snee" || action == "ssscap" || action == "sssrgb") {
        int value;
        if ((args >> value) && (value == 0 || value == 1)) {
            const bool enabled = value != 0;
            if (enabled && (action == "snee" || action == "ssscap") && subsurface.exit == SubsurfaceExit::Diffuse) {
                std::ofstream(directory / L"control.reply") << "error select sssexit refracted first\n";
                return;
            }
            auto& setting = action == "ssscap" ? subsurface.singleMis : action == "snee" ? subsurface.snee :
                            action == "sssrgb" ? subsurface.shareRgb : interObjectBounces;
            if (setting != enabled) redrawView(window);
            setting = enabled;
        } else valid = false;
    } else if (action == "select") {
        int x, y;
        if (args >> x >> y) selectSphere(window, x, y);
        else valid = false;
    } else if (action == "cameraaa") {
        int value;
        valid = (args >> value) && setCameraAa(window, value);
    } else if (action == "samples") {
        unsigned term;
        int value;
        if ((args >> term >> value) && term < sampleLimits.size() && value >= std::max(16, cameraAaSamples) &&
            value <= 4096 && (value & (value - 1)) == 0) {
            sampleLimits[term] = value;
            targetSamples = *std::max_element(sampleLimits.begin(), sampleLimits.end());
            redrawView(window);
        } else valid = false;
    } else if (action == "capture") {
        automationCapture = true;
        args >> std::ws;
        if (!args.eof() && (!(args >> automationMinSamples) || automationMinSamples > static_cast<unsigned>(targetSamples))) valid = false;
    } else if (action == "saveimage") {
        std::string format;
        if ((args >> format) && (format == "jpg" || format == "png")) {
            automationImagePath = directory / (L"render." + std::wstring(format.begin(), format.end()));
        } else valid = false;
    } else if (action != "status") {
        valid = false;
    }
    if (!valid) {
        std::ofstream(directory / L"control.reply") << "error invalid command or argument\n";
        return;
    }
    automationRequest = true;
    InvalidateRect(window, nullptr, FALSE);
}

struct Sphere {
    waltzkin::Vec3 center;
    float radius;
    waltzkin::Material material;
    std::shared_ptr<const waltzkin::Mesh> mesh{};
    unsigned meshSlot = 0;
};

// Material edits publish a new snapshot. The raster fit never reads the
// path tracer's choice of Fresnel equation or its cached mean.
const Viewport::MetalFit* rasterMetalFits(const std::shared_ptr<const std::vector<Sphere>>& scene)
{
    static std::weak_ptr<const std::vector<Sphere>> previous;
    static std::array<Viewport::MetalFit, Viewport::maxSpheres> fits{};
    static bool hasMetal = false;
    if (previous.lock() != scene) {
        hasMetal = false;
        for (size_t i = 0; i < scene->size(); ++i) {
            const auto& material = (*scene)[i].material;
            fits[i] = {};
            if (!material.conductor) continue;
            hasMetal = true;
            const auto& ior = *material.conductor;
            const auto mean = belcour::average();
            const auto setChannel = [&](int c, float base, float n, float k) {
                const auto w = belcour::coefficients(base, n, k);
                auto& row = fits[i].channel[c];
                row[0] = w.x;
                row[1] = w.y;
                row[2] = w.z;
                row[3] = std::clamp(base + w.x*mean.x + w.y*mean.y + w.z*mean.z, 0.f, 1.f);
            };
            setChannel(0, material.baseColor.x, ior.n.x, ior.k.x);
            setChannel(1, material.baseColor.y, ior.n.y, ior.k.y);
            setChannel(2, material.baseColor.z, ior.n.z, ior.k.z);
        }
        previous = scene;
    }
    return hasMetal ? fits.data() : nullptr;
}

struct MaterialEntry {
    std::string id, name;
    waltzkin::Material value;
};

struct MaterialCategory {
    std::string id, label;
    size_t begin, end;
};

std::vector<MaterialEntry> materialLibrary;
std::vector<MaterialCategory> materialCategories;

int materialIndex(const std::string& id)
{
    for (size_t i = 0; i < materialLibrary.size(); ++i)
        if (materialLibrary[i].id == id) return static_cast<int>(i);
    return -1;
}

// Windows positions submenus against the monitor, outside the Settings client area.
HMENU createMaterialMenu(int current)
{
    const auto menu = CreatePopupMenu();
    if (!menu) return nullptr;
    for (const auto& group : materialCategories) {
        const auto child = CreatePopupMenu();
        if (!child || !AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(child),
                                   winrt::to_hstring(group.label).c_str())) {
            if (child) DestroyMenu(child);
            DestroyMenu(menu);
            return nullptr;
        }
        for (size_t k = group.begin; k < group.end; ++k) {
            auto label = materialLibrary[k].name;
            for (auto pos = label.find('&'); pos != std::string::npos; pos = label.find('&',pos+2))
                label.insert(pos,1,'&');
            const UINT flags = MF_STRING | (static_cast<int>(k) == current ? MF_CHECKED : MF_UNCHECKED);
            if (!AppendMenuW(child, flags, k+1, winrt::to_hstring(label).c_str())) {
                DestroyMenu(menu);
                return nullptr;
            }
        }
    }
    return menu;
}

bool materialButton(int value)
{
    const float h = ImGui::GetFrameHeight();
    const float w = std::max(h,ImGui::GetContentRegionAvail().x);
    const auto pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##Material", {w,h}, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered() || (!materialMenuOpen && ImGui::IsItemFocused());
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end{pos.x+w,pos.y+h};
    draw->AddRectFilled(pos,end,ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg));
    draw->AddRectFilled({end.x-h,pos.y},end,ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button));
    const auto text = ImGui::GetColorU32(ImGuiCol_Text);
    const float x = end.x-h*0.5f, y = pos.y+h*0.5f, r = h*0.24f;
    draw->AddTriangleFilled({x-r,y-r*0.7f},{x+r,y-r*0.7f},{x,y+r},text);
    const auto pad = ImGui::GetStyle().FramePadding;
    if (w > h+pad.x) {
        draw->PushClipRect(pos,{end.x-h,end.y},true);
        draw->AddText({pos.x+pad.x,pos.y+pad.y},text,
                      value < 0 ? "Select material" : materialLibrary[value].name.c_str());
        draw->PopClipRect();
    }
    return clicked;
}

struct Assignment {
    std::string label;
    int initial, current;
};

struct MaterialPreset {
    std::string id, name;
    std::vector<Assignment> slots{};
    int overrideIndex = -1;
    bool overrideAll = false;
    int assignedIndex(size_t slot) const { return overrideAll ? overrideIndex : slots[slot].current; }
};

struct AssetSet {
    std::string id, name;
    Viewport::MeshList meshes{};
    std::vector<MaterialPreset> presets{};
    size_t selected = 0;
    const MaterialPreset& preset() const { return presets[selected]; }
    std::shared_ptr<std::vector<Sphere>> spheres = std::make_shared<std::vector<Sphere>>();
};

std::vector<AssetSet> assetSets;
std::size_t activeAssets = 0;
bool rasterSupported() { return assetSets[activeAssets].spheres->size() <= Viewport::maxSpheres; }
bool sceneHasCoat()
{
    if (activeAssets >= assetSets.size()) return false;
    const auto& spheres = *assetSets[activeAssets].spheres;
    return std::any_of(spheres.begin(),spheres.end(),[](const Sphere& s) { return s.material.coat.has_value(); });
}
std::vector<std::filesystem::path> invalidAssetFiles;

// Rendering threads retain their previous snapshot. Always start from the authored widths.
void bindMaterials(AssetSet& model)
{
    auto objects = std::make_shared<std::vector<Sphere>>(*model.spheres);
    for (size_t i = 0; i < objects->size(); ++i) {
        auto& material = (*objects)[i].material;
        material = materialLibrary[model.preset().assignedIndex(i)].value;
        if (metalWidthLimit) waltzkin::limitMetalGgxWidth(material);
    }
    model.spheres = std::move(objects);
}

template<class Predicate>
void refreshMetalMaterials(HWND window, Predicate affected)
{
    for (auto& model : assetSets) {
        const auto& preset = model.preset();
        for (size_t i = 0; i < preset.slots.size(); ++i) {
            const auto& material = materialLibrary[preset.assignedIndex(i)].value;
            if (!material.conductor || !affected(material)) continue;
            bindMaterials(model);
            if (window && &model == &assetSets[activeAssets]) redrawView(window);
            break;
        }
    }
}

void switchMetalFresnel(HWND window, waltzkin::MetalFresnel mode)
{
    if (metalFresnel == mode) return;
    metalFresnel = mode;
    for (auto& entry : materialLibrary) {
        if (auto& ior = entry.value.conductor) waltzkin::setMetalFresnel(*ior, mode);
    }
    refreshMetalMaterials(window, [](const waltzkin::Material&) { return true; });
}

void switchMetalWidthLimit(HWND window, bool enabled)
{
    if (metalWidthLimit == enabled) return;
    metalWidthLimit = enabled;
    refreshMetalMaterials(window, [](const waltzkin::Material& m) {
        return m.anisotropy && m.anisotropy->alphaT > 1.f;
    });
}

constexpr int overrideSlot = -1, resetSlots = -2;
bool editMaterial(AssetSet& model, int slot, int value)
{
    if (value < -1 || value >= static_cast<int>(materialLibrary.size())) return false;
    auto& preset = model.presets[model.selected];
    if (slot == resetSlots) {
        preset.overrideAll = false;
        preset.overrideIndex = materialIndex("dielectric.gray-50");
        for (auto& a : preset.slots) a.current = a.initial;
    } else if (slot == overrideSlot) {
        preset.overrideAll = value >= 0;
        if (preset.overrideAll) preset.overrideIndex = value;
    } else {
        if (preset.overrideAll || slot < 0 || static_cast<size_t>(slot) >= preset.slots.size()) return false;
        auto& a = preset.slots[slot];
        a.current = value < 0 ? a.initial : value;
    }
    bindMaterials(model);
    return true;
}

bool selectPreset(AssetSet& model, const std::string& id)
{
    for (size_t i = 0; i < model.presets.size(); ++i) {
        const auto& preset = model.presets[i];
        if (preset.id != id) continue;
        model.selected = i;
        return editMaterial(model, overrideSlot, preset.overrideAll ? preset.overrideIndex : -1);
    }
    return false;
}

bool switchPreset(HWND window, const std::string& id)
{
    if (!selectPreset(assetSets[activeAssets], id)) return false;
    redrawView(window);
    return true;
}

bool switchMaterial(HWND window, const std::string& id, int slot)
{
    const int value = materialIndex(id);
    if (id == "reset" && slot == overrideSlot) slot = resetSlots;
    else if (value < 0 && id != "off" && id != "reset") return false;
    if (!editMaterial(assetSets[activeAssets], slot, value)) return false;
    redrawView(window);
    return true;
}

bool switchAssets(HWND window, const std::string& id)
{
    const auto found = std::find_if(assetSets.begin(), assetSets.end(),
        [&](const AssetSet& assets) { return assets.id == id; });
    if (found == assetSets.end()) return false;
    const auto index = static_cast<std::size_t>(found - assetSets.begin());
    if (index == activeAssets) return true;
    const auto camera = currentCamera();
    selectedSphere = -1;
    orbitPivot = {};
    const auto eye = camera.eye();
    panX = dot(eye, camera.rotate(1, 0, 0));
    panY = dot(eye, camera.rotate(0, 1, 0));
    distanceToSphere = -dot(eye, camera.rotate(0, 0, 1));
    activeAssets = index;
    if (!rasterSupported()) renderMode = RenderMode::PathTracing;
    redrawView(window);
    return true;
}

float intersectSphere(const Sphere& sphere, waltzkin::Vec3 origin, waltzkin::Vec3 ray)
{
    const waltzkin::Vec3 offset{origin.x - sphere.center.x, origin.y - sphere.center.y,
                                origin.z - sphere.center.z};
    const float b = dot(offset, ray);
    const float discriminant = b*b - (dot(offset, offset) - sphere.radius*sphere.radius);
    if (discriminant < 0.0f) return 0.0f;
    const float root = std::sqrt(discriminant);
    const float entry = -b - root;
    return entry > 0.0f ? entry : -b + root;
}

const Sphere* intersectScene(const std::vector<Sphere>& spheres, waltzkin::Vec3 origin, waltzkin::Vec3 ray,
                             waltzkin::Vec3& normal, waltzkin::Vec3& position, const Sphere* only = nullptr,
                             waltzkin::Vec3* shading = nullptr)
{
    const Sphere* closest = nullptr;
    float closestDistance = std::numeric_limits<float>::infinity();
    for (const Sphere& sphere : spheres) {
        // Mesh slots are contiguous. Traverse each BVH once and select the hit slot.
        if (sphere.meshSlot != 0) continue;
        if (only && only != &sphere && (!sphere.mesh || only->mesh != sphere.mesh)) continue;
        if (sphere.mesh) {
            unsigned slot = 0;
            if (sphere.mesh->intersect(origin, ray, closestDistance, normal, &slot, shading)) {
                closest = &sphere;
                if (slot && static_cast<size_t>(spheres.data()+spheres.size()-closest) > slot &&
                    closest[slot].mesh == sphere.mesh) closest += slot;
                position = {origin.x + closestDistance*ray.x, origin.y + closestDistance*ray.y,
                            origin.z + closestDistance*ray.z};
            }
            continue;
        }
        const float t = intersectSphere(sphere, origin, ray);
        if (t <= 0.0f || t >= closestDistance) continue;
        closest = &sphere;
        closestDistance = t;
        position = {origin.x + t*ray.x, origin.y + t*ray.y, origin.z + t*ray.z};
        normal = {(position.x - sphere.center.x) / sphere.radius,
                  (position.y - sphere.center.y) / sphere.radius,
                  (position.z - sphere.center.z) / sphere.radius};
        if (dot(normal, ray) > 0.0f) normal = {-normal.x, -normal.y, -normal.z};
    }
    if (closest && !closest->mesh && shading) *shading = normal;
    return closest;
}

waltzkin::Vec3 primaryRay(int x, int y, ImageSize imageSize, const Camera& camera,
                         float subpixelX, float subpixelY)
{
    const float dx = (2.0f * (x + subpixelX) / imageSize.width - 1.0f) * camera.scaleX;
    const float dy = (1.0f - 2.0f * (y + subpixelY) / imageSize.height) * camera.scaleY;
    const float invLength = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
    return camera.rotate(dx * invLength, dy * invLength, invLength);
}

const Sphere* primaryHit(const std::vector<Sphere>& spheres, int x, int y, ImageSize imageSize,
                         const Camera& camera, waltzkin::Vec3& normal, waltzkin::Vec3& wo, waltzkin::Vec3& position,
                         waltzkin::Vec3* shading = nullptr)
{
    const auto ray = primaryRay(x, y, imageSize, camera, 0.5f, 0.5f);
    wo = {-ray.x, -ray.y, -ray.z};
    const auto origin = camera.eye();

    return intersectScene(spheres, origin, ray, normal, position, nullptr, shading);
}

void selectSphere(HWND window, int x, int y)
{
    RECT client{};
    GetClientRect(window, &client);
    if (client.right <= 0 || client.bottom <= 0) return;
    const auto fitted = actualSize ? renderSize :
        fitImage(renderSize, {static_cast<int>(client.right), static_cast<int>(client.bottom)});
    x -= (client.right - fitted.width) / 2;
    y -= (client.bottom - fitted.height) / 2;
    const auto camera = currentCamera();
    const auto& spheres = *assetSets[activeAssets].spheres;
    waltzkin::Vec3 normal{}, wo{}, hit{};
    const Sphere* sphere = nullptr;
    if (x >= 0 && y >= 0 && x < fitted.width && y < fitted.height) {
        sphere = primaryHit(spheres, x, y, fitted, camera, normal, wo, hit);
    }
    const auto eye = camera.eye();
    selectedSphere = sphere && !sphere->mesh ? static_cast<int>(sphere - spheres.data()) : -1;
    orbitPivot = sphere ? sphere->center : waltzkin::Vec3{};
    const waltzkin::Vec3 offset{eye.x-orbitPivot.x, eye.y-orbitPivot.y, eye.z-orbitPivot.z};
    panX = dot(offset, camera.rotate(1, 0, 0));
    panY = dot(offset, camera.rotate(0, 1, 0));
    distanceToSphere = -dot(offset, camera.rotate(0, 0, 1));
    InvalidateRect(window, nullptr, FALSE);
}

struct DirectLight {
    waltzkin::Vec3 direction{}, tangent{}, bitangent{};
    waltzkin::Vec3 illuminanceLux{};
    static constexpr float angularRadius = 0.265f * pi / 180.0f;

    bool enabled() const { return illuminanceLux.x + illuminanceLux.y + illuminanceLux.z > 0.0f; }

    bool load(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        std::string line;
        bool directionFound = false, illuminanceFound = false, srgb = false;
        while (std::getline(file, line)) {
            std::istringstream row(line);
            std::string label;
            std::getline(row, label, ',');
            if (label == "photoshopXY(panorama uv[%])") {
                float u, v;
                char comma;
                if (!(row >> u >> comma >> v) || comma != ',' ||
                    !(u >= 0 && u <= 100 && v >= 0 && v <= 100)) return false;
                const float phi = (u / 100.0f - 0.5f) * 2.0f * pi;
                const float theta = v * pi / 100.0f;
                direction = {std::sin(theta) * std::sin(phi), std::cos(theta),
                             std::sin(theta) * std::cos(phi)};
                tangent = {std::cos(phi), 0.0f, -std::sin(phi)};
                bitangent = cross(direction, tangent);
                directionFound = true;
            } else if (label.compare(0, 15, "----Light color") == 0) {
                srgb = label == "----Light color sRGB----";
            } else if (srgb && label == "color illuminance") {
                char rg, gb;
                auto& rgb = illuminanceLux;
                if (!(row >> rgb.x >> rg >> rgb.y >> gb >> rgb.z) ||
                    rg != ',' || gb != ',' || !(rgb.x >= 0 && rgb.y >= 0 && rgb.z >= 0) ||
                    !std::isfinite(rgb.x + rgb.y + rgb.z)) return false;
                illuminanceFound = true;
            }
        }
        return directionFound && illuminanceFound;
    }

    waltzkin::Vec3 sample(float u, float v, float& axialCosine) const
    {
        static const float radius = std::sin(angularRadius);
        const float r = radius * std::sqrt(u);
        const float x = r * std::cos(2.0f * pi * v);
        const float y = r * std::sin(2.0f * pi * v);
        axialCosine = std::sqrt(1.0f - r * r);
        return {direction.x * axialCosine + tangent.x * x + bitangent.x * y,
                direction.y * axialCosine + tangent.y * x + bitangent.y * y,
                direction.z * axialCosine + tangent.z * x + bitangent.z * y};
    }
};

struct EnvironmentRotation {
    float sy, cy, sp, cp;

    waltzkin::Vec3 toEnvironment(waltzkin::Vec3 direction) const
    {
        const float z = cp * direction.z - sp * direction.y;
        return {cy * direction.x + sy * z, cp * direction.y + sp * direction.z,
                -sy * direction.x + cy * z};
    }

    waltzkin::Vec3 toWorld(waltzkin::Vec3 direction) const
    {
        const float z = sy * direction.x + cy * direction.z;
        return {cy * direction.x - sy * direction.z, cp * direction.y - sp * z,
                sp * direction.y + cp * z};
    }
};

struct EnvironmentLighting {
    Environment sky;
    DirectLight direct;
    Viewport::EnvironmentTextures textures;
    EnvironmentRotation rotation{};
};
std::vector<std::optional<EnvironmentLighting>> environments;
std::future<std::optional<EnvironmentLighting>> pendingEnvironment;
std::size_t pendingEnvironmentIndex = 0;
bool environmentLoadFailed = false;

bool environmentPending() { return pendingEnvironment.valid(); }

namespace jsonApi = winrt::Windows::Data::Json;

waltzkin::Vec3 readVector(const jsonApi::JsonArray& values, float low, float high)
{
    if (values.Size() != 3) throw winrt::hresult_invalid_argument();
    const auto channel = [&](unsigned index) {
        const double value = values.GetNumberAt(index);
        if (!(value >= low && value <= high)) throw winrt::hresult_invalid_argument();
        return static_cast<float>(value);
    };
    return waltzkin::Vec3{channel(0), channel(1), channel(2)};
}

std::shared_ptr<const waltzkin::ScratchPattern> readScratches(const jsonApi::JsonObject& pattern, float ior)
{
    const double length = pattern.GetNamedNumber(L"maxLength");
    const double width = pattern.GetNamedNumber(L"width");
    const double density = pattern.GetNamedNumber(L"density");
    const double seed = pattern.HasKey(L"seed") ? pattern.GetNamedNumber(L"seed") : 0;
    const double r = pattern.GetNamedNumber(L"roughness");
    const double amount = pattern.GetNamedNumber(L"anisotropy");
    if (!(length >= .0001 && length <= 2 && width >= 1.e-6 && width <= length &&
          density >= 0 && density <= 32 && seed >= 0 && seed <= UINT32_MAX && seed == std::floor(seed) &&
          r >= 0 && r <= 1 && amount >= 0 && amount <= 1)) throw winrt::hresult_invalid_argument();
    const auto ggx = waltzkin::prepareGgx(float(r),float(amount),0,ior);
    return std::make_shared<waltzkin::ScratchPattern>(waltzkin::ScratchPattern{
        float(length),float(width),float(density),std::uint32_t(seed),float(r),ggx});
}

std::optional<waltzkin::ClearCoat> readCoat(const jsonApi::JsonObject& coat)
{
    const auto number = [&](const wchar_t* key, double fallback) {
        return coat.HasKey(key) ? coat.GetNamedNumber(key) : fallback;
    };
    const double weight = number(L"weight",1);
    const double ior = number(L"ior",1.5);
    const double roughness = number(L"roughness",.1);
    const double anisotropy = number(L"anisotropy",0);
    const double rotation = number(L"anisotropyRotationDegrees",0);
    if (!(weight >= 0 && weight <= 1 && ior >= 1 && ior <= 3 && roughness >= 0 && roughness <= 1 &&
          anisotropy >= 0 && anisotropy <= 1 && std::isfinite(rotation)))
        throw winrt::hresult_invalid_argument();
    auto scratches = coat.HasKey(L"scratches") ? readScratches(coat.GetNamedObject(L"scratches"),float(ior)) : nullptr;
    if (float(weight) == 0 || float(ior) == 1) return std::nullopt;
    const auto ggx = waltzkin::prepareGgx(float(roughness),float(anisotropy),float(std::remainder(rotation,180.0)),float(ior));
    return waltzkin::ClearCoat{float(weight),float(ior),ggx,std::move(scratches)};
}

waltzkin::Material readMaterial(const jsonApi::JsonObject& definition, double roughness)
{
    if (definition.HasKey(L"n") || definition.HasKey(L"k") || definition.HasKey(L"specularColor"))
        throw winrt::hresult_invalid_argument();
    const double metallic = definition.GetNamedNumber(L"metallic", 0.0);
    const double ior = definition.GetNamedNumber(L"ior", 1.5);
    const double transmission = definition.GetNamedNumber(L"transmission", 0.0);
    const double anisotropy = definition.HasKey(L"anisotropy") ? definition.GetNamedNumber(L"anisotropy") : 0;
    const double rotation = definition.HasKey(L"anisotropyRotationDegrees")
        ? definition.GetNamedNumber(L"anisotropyRotationDegrees") : 0;
    if (!(roughness >= 0 && roughness <= 1 &&
          anisotropy >= 0 && anisotropy <= 1 && (anisotropy == 0 || metallic == 1) &&
          std::isfinite(rotation) &&
          metallic >= 0 && metallic <= 1 && ior >= 1 && ior <= 3 &&
          transmission >= 0 && transmission <= 1 && (transmission == 0 || metallic == 0)))
        throw winrt::hresult_invalid_argument();
    waltzkin::Material material;
    material.metallic = static_cast<float>(metallic);
    material.roughness = static_cast<float>(roughness);
    material.ior = static_cast<float>(ior);
    material.transmission = static_cast<float>(transmission);
    material.thinWalled = definition.HasKey(L"thinWalled") && definition.GetNamedBoolean(L"thinWalled");
    if (material.thinWalled && (transmission != 1 || definition.HasKey(L"transmissionDepth")))
        throw winrt::hresult_invalid_argument();
    if (definition.HasKey(L"transmissionColor") || definition.HasKey(L"transmissionDepth")) {
        const auto color = readVector(definition.GetNamedArray(L"transmissionColor"), 0, 1);
        // A sheet uses its own thickness as the unit of absorption distance.
        const double depth = material.thinWalled ? 1.0 : definition.GetNamedNumber(L"transmissionDepth");
        if (transmission == 0 || !(depth >= 0.0001 && depth <= 10000)) throw winrt::hresult_invalid_argument();
        const auto absorption = [depth](float channel) {
            return channel == 0 ? std::numeric_limits<float>::infinity()
                                : static_cast<float>(-std::log(channel) / depth);
        };
        material.absorption = {absorption(color.x), absorption(color.y), absorption(color.z)};
    }
    material.baseColor = readVector(definition.GetNamedArray(L"baseColor"), 0, 1);
    if (definition.HasKey(L"scratches")) {
        if (metallic != 0 || transmission != 0 || definition.HasKey(L"subsurface"))
            throw winrt::hresult_invalid_argument();
        material.scratches = readScratches(definition.GetNamedObject(L"scratches"),material.ior);
    }
    if (definition.HasKey(L"coat")) {
        if (transmission != 0 || definition.HasKey(L"subsurface") || material.scratches)
            throw winrt::hresult_invalid_argument();
        material.coat = readCoat(definition.GetNamedObject(L"coat"));
    }
    if (definition.HasKey(L"subsurface")) {
        if (material.thinWalled || transmission != 0 || metallic != 0)
            throw winrt::hresult_invalid_argument();
        const auto medium = definition.GetNamedObject(L"subsurface");
        const auto distance = medium.GetNamedValue(L"meanFreePath");
        if (distance.ValueType() == jsonApi::JsonValueType::Array) {
            material.meanFreePath = readVector(distance.GetArray(), .0001f, 10000.f);
        } else {
            const double value = distance.GetNumber();
            if (!(value >= .0001 && value <= 10000)) throw winrt::hresult_invalid_argument();
            const float m = static_cast<float>(value);
            material.meanFreePath = {m,m,m};
        }
        material.scatteringAlbedo = medium.HasKey(L"albedo")
            ? readVector(medium.GetNamedArray(L"albedo"), 0, 1)
            : waltzkin::vanDeHulstAlbedo(material.baseColor);
    }
    if (metallic > 0) {
        const auto edgeTint = definition.HasKey(L"edgeTint")
            ? readVector(definition.GetNamedArray(L"edgeTint"), 0, 1)
            : waltzkin::Vec3{1, 1, 1};
        material.conductor = waltzkin::conductorIorFromColors(material.baseColor, edgeTint);
        waltzkin::setMetalAnisotropy(material,static_cast<float>(anisotropy),
                                    static_cast<float>(std::remainder(rotation,180.0)));
    }
    return material;
}

jsonApi::JsonObject readJson(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) throw winrt::hresult_invalid_argument();
    std::string text{std::istreambuf_iterator<char>(file), {}};
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    return jsonApi::JsonObject::Parse(winrt::to_hstring(text));
}

bool loadMaterials(const std::filesystem::path& path)
{
    const auto before = materialLibrary.size();
    try {
        const auto root = readJson(path);
        const auto category = path.stem().u8string();
        const auto validPart = [](const std::string& text) {
            return !text.empty() && text.find_first_of("., \t\r\n") == std::string::npos;
        };
        if (!validPart(category) || std::any_of(materialCategories.begin(), materialCategories.end(),
            [&](const auto& group){ return group.id == category; })) return false;
        const auto add = [&](const std::string& key, const jsonApi::JsonObject& definition, double roughness,
                             const std::string& name) {
            if (!validPart(key) || name.empty()) throw winrt::hresult_invalid_argument();
            const auto id = category + "." + key;
            const auto material = readMaterial(definition,roughness);
            std::ostringstream label;
            label << name << " (Roughness " << material.roughness << ")";
            materialLibrary.push_back({id,label.str(),material});
        };
        if (root.HasKey(L"presets")) return false;
        if (!root.HasKey(L"materials")) {
            add("default",root,root.GetNamedNumber(L"roughness"),
                winrt::to_string(root.GetNamedString(L"name")));
        } else {
            const auto definitions = root.GetNamedObject(L"materials");
            for (const auto& item : definitions) {
                const auto def = item.Value().GetObject();
                add(winrt::to_string(item.Key()),def,def.GetNamedNumber(L"roughness"),
                    winrt::to_string(def.GetNamedString(L"name",item.Key())));
            }
        }
        if (materialLibrary.size() == before) return false;
        auto label = category;
        if (label[0] >= 'a' && label[0] <= 'z') label[0] = static_cast<char>(label[0] - 'a' + 'A');
        materialCategories.push_back({category,label,before,materialLibrary.size()});
        return true;
    } catch (const winrt::hresult_error&) {
        materialLibrary.resize(before);
        return false;
    }
}

bool readMaterialPresets(const jsonApi::JsonObject& model, const MaterialPreset& base, AssetSet& set)
{
    const auto initial = winrt::to_string(model.GetNamedString(L"defaultMaterialPreset", L""));
    if (initial.empty()) {
        set.presets.push_back(base);
        set.presets.back().id = "default";
    }
    if (model.HasKey(L"materialPresets")) {
        for (const auto& item : model.GetNamedObject(L"materialPresets")) {
            auto preset = base;
            preset.id = winrt::to_string(item.Key());
            if (preset.id.empty() || preset.id.find_first_of(" \t\r\n") != std::string::npos ||
                (initial.empty() && preset.id == "default")) return false;
            const auto definition = item.Value().GetObject();
            preset.name = winrt::to_string(definition.GetNamedString(L"name"));
            const auto map = definition.GetNamedObject(L"assignments");
            if (preset.name.empty() || map.Size() != preset.slots.size()) return false;
            for (auto& slot : preset.slots) {
                const auto key = winrt::to_hstring(slot.label);
                const int index = materialIndex(winrt::to_string(map.GetNamedString(key)));
                if (index < 0) return false;
                slot.initial = slot.current = index;
            }
            set.presets.push_back(std::move(preset));
        }
    }
    if (!initial.empty()) return selectPreset(set, initial);
    bindMaterials(set);
    return true;
}

std::optional<AssetSet> readAssetSet(const std::filesystem::path& path)
{
    try {
        const auto object = readJson(path);
        AssetSet set{path.stem().u8string(), winrt::to_string(object.GetNamedString(L"name"))};
        MaterialPreset base{"", "Default"};
        base.overrideIndex = materialIndex("dielectric.gray-50");
        if (object.HasKey(L"layout") || object.HasKey(L"materials") || object.HasKey(L"assignments"))
            return std::nullopt;
        const bool meshes = object.HasKey(L"meshes");
        if (meshes && object.HasKey(L"spheres")) return std::nullopt;
        const auto entries = object.GetNamedArray(meshes ? L"meshes" : L"spheres");
        if (set.name.empty() || set.id.empty() || set.id.find_first_of(" \t\r\n") != std::string::npos ||
            entries.Size() == 0 || entries.Size() > Viewport::maxSpheres) return std::nullopt;
        std::vector<std::string> meshIds;
        for (unsigned i = 0; i < entries.Size(); ++i) {
            const auto entry = entries.GetObjectAt(i);
            const auto center = readVector(entry.GetNamedArray(L"center"), -10000, 10000);
            const double radius = entry.GetNamedNumber(L"radius");
            if (!(radius >= 0.0001 && radius <= 10000)) return std::nullopt;
            Sphere shape{center,static_cast<float>(radius),{}};
            if (meshes) {
                const auto id = winrt::to_string(entry.GetNamedString(L"id", L""));
                if ((entries.Size() > 1 && id.empty()) || id.find('/') != std::string::npos ||
                    std::find(meshIds.begin(),meshIds.end(),id) != meshIds.end()) return std::nullopt;
                meshIds.push_back(id);
                const auto file = path.parent_path() / std::filesystem::path(std::wstring_view(entry.GetNamedString(L"file")));
                shape.mesh = waltzkin::Mesh::load(file,center,shape.radius);
                if (!shape.mesh) return std::nullopt;
                set.meshes.push_back(shape.mesh);
            }
            const auto fallback = entry.GetNamedString(L"material", L"dielectric.gray-50");
            const auto mapping = entry.HasKey(L"materials") ? entry.GetNamedObject(L"materials") : jsonApi::JsonObject{};
            const auto count = meshes ? shape.mesh->slots().size() : 1;
            for (const auto& item : mapping)
                if (!meshes || std::find(shape.mesh->slots().begin(),shape.mesh->slots().end(),
                    winrt::to_string(item.Key())) == shape.mesh->slots().end()) return std::nullopt;
            for (unsigned j = 0; j < count; ++j) {
                shape.meshSlot = j;
                std::string label = meshes ? shape.mesh->slots()[j] : "Sphere " + std::to_string(i+1);
                const auto id = mapping.GetNamedString(winrt::to_hstring(label),fallback);
                const int index = materialIndex(winrt::to_string(id));
                if (index < 0) return std::nullopt;
                if (meshes && !meshIds[i].empty()) label = meshIds[i] + " / " + label;
                if (!meshes && entry.HasKey(L"materialSlot"))
                    label = winrt::to_string(entry.GetNamedString(L"materialSlot"));
                if (label.empty() || std::any_of(base.slots.begin(),base.slots.end(),
                    [&](const Assignment& a){ return a.label == label; })) return std::nullopt;
                base.slots.push_back({label,index,index});
                set.spheres->push_back(shape);
            }
        }
        if (!readMaterialPresets(object,base,set)) return std::nullopt;
        return set;
    } catch (const winrt::hresult_error&) {
        return std::nullopt;
    }
}

std::filesystem::path configuredAssetPath(const wchar_t* key)
{
    const auto path = assetsDirectory / L"settings.json";
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::string json{std::istreambuf_iterator<char>(file), {}};
    if (json.compare(0, 3, "\xEF\xBB\xBF") == 0) json.erase(0, 3);
    try {
        namespace jsonApi = winrt::Windows::Data::Json;
        const auto object = jsonApi::JsonObject::Parse(winrt::to_hstring(json));
        const auto value = object.GetNamedString(key, L"");
        if (value.empty()) return {};
        return assetsDirectory / std::filesystem::path(std::wstring_view(value));
    } catch (const winrt::hresult_error&) {
        if (std::find(invalidAssetFiles.begin(), invalidAssetFiles.end(), path.filename()) == invalidAssetFiles.end())
            invalidAssetFiles.push_back(path.filename());
        return {};
    }
}

bool loadAssetSets()
{
    std::vector<AssetSet> loaded;
    std::vector<std::filesystem::path> invalid;
    enum class Kind { models, materials };
    const auto scan = [&](const std::filesystem::path& directory, Kind kind) {
        std::error_code error;
        std::vector<std::filesystem::path> files;
        for (std::filesystem::directory_iterator entry(directory, error), end;
             !error && entry != end; entry.increment(error)) {
            std::error_code fileError;
            if (entry->path().extension() == L".json" && entry->is_regular_file(fileError))
                files.push_back(entry->path());
        }
        std::sort(files.begin(), files.end());
        for (const auto& path : files) {
            if (kind == Kind::materials) {
                if (!loadMaterials(path)) invalid.push_back(path.filename());
                continue;
            }
            auto set = readAssetSet(path);
            const auto matching = [&](const AssetSet& existing) { return set->id == existing.id; };
            if (!set || std::any_of(loaded.begin(), loaded.end(), matching)) {
                invalid.push_back(path.filename());
            } else {
                loaded.push_back(std::move(*set));
            }
        }
    };
    scan(assetsDirectory / L"builtin" / L"materials", Kind::materials);
    const auto userMaterials = configuredAssetPath(L"userMaterialsFolder");
    scan(userMaterials.empty() ? assetsDirectory / L"user" / L"materials" : userMaterials, Kind::materials);
    scan(assetsDirectory / L"builtin" / L"models", Kind::models);
    const auto standard = std::find_if(loaded.begin(), loaded.end(),
        [](const AssetSet& set) { return set.id == "spheres"; });
    if (standard == loaded.end()) return false;
    std::rotate(loaded.begin(), standard, standard + 1);
    const auto userModels = configuredAssetPath(L"userModelsFolder");
    scan(userModels.empty() ? assetsDirectory / L"user" / L"models" : userModels, Kind::models);
    assetSets = std::move(loaded);
    invalidAssetFiles.insert(invalidAssetFiles.end(), invalid.begin(), invalid.end());
    return true;
}

bool loadEnvironmentPresets()
{
    auto path = configuredAssetPath(L"lightingFile");
    if (path.empty()) {
        path = assetsDirectory / L"user" / L"lighting.json";
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::string json{std::istreambuf_iterator<char>(file), {}};
    if (json.compare(0, 3, "\xEF\xBB\xBF") == 0) json.erase(0, 3);
    namespace jsonApi = winrt::Windows::Data::Json;
    try {
        const auto entries = jsonApi::JsonArray::Parse(winrt::to_hstring(json));
        for (const auto& entry : entries) {
            const auto object = entry.GetObject();
            EnvironmentPreset preset;
            preset.id = winrt::to_string(object.GetNamedString(L"id"));
            preset.name = winrt::to_string(object.GetNamedString(L"name"));
            preset.hdr = std::wstring_view(object.GetNamedString(L"hdr"));
            preset.lightData = std::wstring_view(object.GetNamedString(L"lightData", L""));
            preset.cameraEV = static_cast<float>(object.GetNamedNumber(L"cameraEV", referenceCameraEV));
            preset.unitLuminance = object.GetNamedNumber(L"unitLuminance", sceneUnitLuminance);
            preset.yawDegrees = static_cast<float>(object.GetNamedNumber(L"yawDegrees", 0.0));
            preset.pitchDegrees = static_cast<float>(object.GetNamedNumber(L"pitchDegrees", 0.0));
            if (preset.id.empty() || preset.id.find_first_of(" \t\r\n") != std::string::npos || preset.name.empty() ||
                !std::isfinite(preset.cameraEV) || !std::isfinite(preset.unitLuminance) || preset.unitLuminance <= 0.0 ||
                !std::isfinite(preset.yawDegrees) || !std::isfinite(preset.pitchDegrees) ||
                preset.initialStops() < minExposureStops || preset.initialStops() > maxExposureStops ||
                preset.hdr.extension() != L".hdr" || (!preset.lightData.empty() && preset.lightData.extension() != L".csv") ||
                std::any_of(environmentPresets.begin(), environmentPresets.end(),
                    [&preset](const EnvironmentPreset& existing) { return existing.id == preset.id; })) return false;
            environmentPresets.push_back(std::move(preset));
        }
    } catch (const winrt::hresult_error&) {
        return false;
    }
    environments.resize(environmentPresets.size());
    return !environments.empty();
}

std::filesystem::path environmentCacheKey(const std::filesystem::path& hdr)
{
    std::error_code error;
    const auto path = std::filesystem::canonical(hdr, error);
    if (error) return {};
    const auto size = std::filesystem::file_size(path, error);
    if (error) return {};
    const auto modified = std::filesystem::last_write_time(path, error);
    if (error) return {};

    std::uint64_t hash = 14695981039346656037ull;
    for (const wchar_t character : path.native()) {
        hash ^= static_cast<std::uint16_t>(character);
        hash *= 1099511628211ull;
    }
    // Advance the version when HDR decoding changes.
    return renderCacheDirectory / (L"env-v1-" + std::to_wstring(hash) + L"-" +
        std::to_wstring(size) + L"-" + std::to_wstring(modified.time_since_epoch().count()));
}

std::optional<EnvironmentLighting> prepareEnvironment(std::size_t index)
{
    const auto& preset = environmentPresets[index];
    const auto hdr = assetsDirectory / preset.hdr;
    const auto key = environmentCacheKey(hdr);
    auto decoded = key;
    auto filtered = key;
    if (!key.empty()) {
        if (preset.unitLuminance != sceneUnitLuminance) {
            std::wostringstream unit;
            unit.imbue(std::locale::classic());
            unit.precision(std::numeric_limits<double>::max_digits10);
            unit << preset.unitLuminance;
            decoded += L"-unit-" + unit.str();
            filtered = decoded;
        }
        decoded += L".rgb";
        // Advance this version when environment filtering changes.
        filtered += L".ibl-v2";
    }
    EnvironmentLighting lighting;
    if ((!preset.lightData.empty() && !lighting.direct.load(assetsDirectory / preset.lightData)) ||
        !lighting.sky.load(hdr, decoded, preset.unitLuminance / sceneUnitLuminance) ||
        !viewport.prepareEnvironment(lighting.sky, filtered, lighting.textures)) {
        return std::nullopt;
    }
    lighting.sky.buildSkyboxMips();
    const float environmentYaw = std::remainder(preset.yawDegrees, 360.0f) * (pi / 180.0f);
    const float environmentPitch = std::remainder(preset.pitchDegrees, 360.0f) * (pi / 180.0f);
    lighting.rotation = {std::sin(environmentYaw), std::cos(environmentYaw),
                         std::sin(environmentPitch), std::cos(environmentPitch)};
    auto& light = lighting.direct;
    light.direction = lighting.rotation.toWorld(light.direction);
    light.tangent = lighting.rotation.toWorld(light.tangent);
    light.bitangent = lighting.rotation.toWorld(light.bitangent);
    return lighting;
}

bool environmentAvailable(std::size_t index)
{
    if (environments[index]) return true;
    const auto& preset = environmentPresets[index];
    std::error_code error;
    return std::filesystem::is_regular_file(assetsDirectory / preset.hdr, error) &&
           (preset.lightData.empty() || std::filesystem::is_regular_file(assetsDirectory / preset.lightData, error));
}

void applyEnvironment(std::size_t index)
{
    viewport.setEnvironment(environments[index]->textures);
    activeEnvironment = index;
    exposureEV = environmentPresets[index].initialStops();
}

bool switchEnvironment(HWND window, std::size_t index)
{
    if (index == activeEnvironment) return true;
    if (environmentPending()) return pendingEnvironmentIndex == index;
    if (environments[index]) {
        applyEnvironment(index);
        redrawView(window);
        return true;
    }
    pendingEnvironmentIndex = index;
    try {
        pendingEnvironment = std::async(std::launch::async, prepareEnvironment, index);
    } catch (const std::system_error&) {
        return false;
    }
    InvalidateRect(window, nullptr, FALSE);
    return true;
}

void finishEnvironmentSwitch(HWND window)
{
    if (!environmentPending() || pendingEnvironment.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    std::optional<EnvironmentLighting> lighting;
    try {
        lighting = pendingEnvironment.get();
    } catch (const std::exception&) {
        // Keep the active environment if preparation fails.
    }
    environmentLoadFailed = !lighting;
    if (lighting) {
        environments[pendingEnvironmentIndex] = std::move(lighting);
        applyEnvironment(pendingEnvironmentIndex);
        redrawView(window);
    } else {
        if (automationWaitingForEnvironment) {
            std::ofstream(buildDirectory / L"control.reply") << "error could not load environment\n";
            automationRequest = false;
        }
        InvalidateRect(window, nullptr, FALSE);
    }
    automationWaitingForEnvironment = false;
}

waltzkin::Vec3 selectBrdf(const waltzkin::Material& material, waltzkin::Vec3 n,
                          waltzkin::Vec3 wi, waltzkin::Vec3 wo, unsigned lobes,
                          MetalScattering scattering, std::uint32_t& rng)
{
    if (lobes == 1) return waltzkin::evaluateDiffuseBrdf(material, n, wi, wo);
    const auto seed = scattering == MetalScattering::Smith && material.conductor && material.transmission == 0
        ? randomBits(rng) : 0u;
    return waltzkin::evaluateSpecularBrdf(material, n, wi, wo, scattering, seed);
}

unsigned directSpecularDebugMask()
{
    return (directFresnel ? 4u + (directF0 ? 1u : 0u) + (directF90 ? 2u : 0u) : 0u)
         | (directDistribution ? 0u : 8u) | (directVisibility ? 0u : 16u)
         | (directMasking ? 0u : 32u) | (directVisibilityDenominator ? 0u : 64u);
}

struct Lighting {
    std::array<waltzkin::Vec3, lightingTermCount> terms{};
    // D on/off times four visibility variants, with Fresnel debug components.
    std::array<waltzkin::Vec3, 8> directSpecular{};
    std::array<waltzkin::Vec3, 8> directSpecularF0{};
    std::array<waltzkin::Vec3, 8> directSpecularF90{};
    float coverage = 0.0f; // Number of paths whose camera ray hit geometry.

    void add(const Lighting& other)
    {
        for (std::size_t i = 0; i < directSpecular.size(); ++i) {
            directSpecular[i].x += other.directSpecular[i].x;
            directSpecular[i].y += other.directSpecular[i].y;
            directSpecular[i].z += other.directSpecular[i].z;
            directSpecularF0[i].x += other.directSpecularF0[i].x;
            directSpecularF0[i].y += other.directSpecularF0[i].y;
            directSpecularF0[i].z += other.directSpecularF0[i].z;
            directSpecularF90[i].x += other.directSpecularF90[i].x;
            directSpecularF90[i].y += other.directSpecularF90[i].y;
            directSpecularF90[i].z += other.directSpecularF90[i].z;
        }
        for (std::size_t i = 0; i < terms.size(); ++i) {
            terms[i].x += other.terms[i].x;
            terms[i].y += other.terms[i].y;
            terms[i].z += other.terms[i].z;
        }
    }

    waltzkin::Vec3 sum(unsigned mask, unsigned debug = 7u) const
    {
        waltzkin::Vec3 result{};
        for (std::size_t i = 0; i < terms.size(); ++i) {
            if ((mask & (1u << i)) == 0) continue;
            if (i == 1 && debug != 7u) {
                const unsigned visibility = (debug & 16u) ? 3u : (debug >> 5) & 3u;
                const unsigned index = (debug & 8u ? 4u : 0u) + visibility;
                const unsigned fresnel = debug & 7u;
                const auto grazing = (fresnel & 2u) ? directSpecularF90[index] : waltzkin::Vec3{};
                const auto base = fresnel == 0 ? directSpecular[index]
                    : (fresnel & 1u) ? directSpecularF0[index] : waltzkin::Vec3{};
                const auto lux = environments[activeEnvironment]->direct.illuminanceLux;
                result.x += (base.x + grazing.x) * lux.x;
                result.y += (base.y + grazing.y) * lux.y;
                result.z += (base.z + grazing.z) * lux.z;
                continue;
            }
            result.x += terms[i].x;
            result.y += terms[i].y;
            result.z += terms[i].z;
        }
        return result;
    }
};

constexpr int maxBounces = 8;
namespace snee { struct Sampler; }

// Once a walk splits, subsequent surface products cannot restore discarded colors.
enum class PathChannel { All, Red, Green, Blue };

Lighting traceSurface(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                      waltzkin::Vec3 position, waltzkin::Vec3 geometric, waltzkin::Vec3 shading, waltzkin::Vec3 wo,
                      const Sphere& sphere, bool specular, int depth, std::uint32_t& rng,
                      bool allowBounces, bool castShadows, MetalScattering scattering, bool cacheDirect = false, unsigned active = allLightingComponents,
                      const IndirectSample* indirectSample = nullptr, bool includeDisk = true,
                      snee::Sampler* sampler = nullptr, PathChannel channel = PathChannel::All,
                      const waltzkin::Material* resolved = nullptr);

struct DielectricScatter {
    waltzkin::Vec3 direction;
    bool transmitted;
    int microfacetHits;
};

waltzkin::Vec3 unitVector(waltzkin::Vec3 v)
{
    const float scale = 1.0f / std::sqrt(dot(v, v));
    return {v.x * scale, v.y * scale, v.z * scale};
}

bool scatterDielectricFacet(waltzkin::Vec3 view, waltzkin::Vec3 facet, float relativeIor,
                            std::uint32_t& rng, waltzkin::Vec3& ray)
{
    const float cosine = std::clamp(dot(facet, view), 0.0f, 1.0f);
    const bool transmit = random01(rng) >= waltzkin::dielectricFresnelValue(cosine, relativeIor);
    float viewScale = -1.0f;
    float normalScale = 2.0f * cosine;
    if (transmit) {
        const float eta = 1.0f / relativeIor;
        const float sinSquared = eta*eta*(1.0f - cosine*cosine);
        viewScale = -eta;
        normalScale = eta*cosine - std::sqrt(std::max(0.0f, 1.0f - sinSquared));
    }
    ray = unitVector({viewScale*view.x + normalScale*facet.x, viewScale*view.y + normalScale*facet.y,
                      viewScale*view.z + normalScale*facet.z});
    return transmit;
}

// Heitz et al. 2016, equations 34 and 41. Evaluate the phase function
// at one collision and weight it by the probability of escaping the interface.
double dielectricEscapeDensity(waltzkin::Vec3 view, waltzkin::Vec3 target, float alpha,
                               float relativeIor, double heightCdf)
{
    if (target.z == 0.0f) return 0.0;
    const bool reflect = target.z > 0.0f;
    const double eta = reflect ? 1.0 : relativeIor;
    double hx = view.x + eta*target.x, hy = view.y + eta*target.y, hz = view.z + eta*target.z;
    const double lengthSquared = hx*hx + hy*hy + hz*hz;
    if (lengthSquared == 0.0 || hz == 0.0) return 0.0;
    const double invLength = std::copysign(1.0 / std::sqrt(lengthSquared), hz);
    hx *= invLength;
    hy *= invLength;
    hz *= invLength;
    const double vh = view.x*hx + view.y*hy + view.z*hz;
    const double lh = target.x*hx + target.y*hy + target.z*hz;
    if (vh <= 0.0 || (reflect ? lh <= 0.0 : lh >= 0.0)) return 0.0;

    const double alphaSquared = static_cast<double>(alpha)*alpha;
    const double vz = view.z;
    const double viewSinTerm = alphaSquared * std::max(0.0, 1.0 - vz*vz);
    const double viewRoot = std::sqrt(vz*vz + viewSinTerm);
    const double projectedArea = vz < 0.0 ? viewSinTerm / (2.0*(viewRoot - vz)) : (viewRoot + vz)*0.5;
    if (projectedArea == 0.0) return 0.0;
    const double ggx = hx*hx + hy*hy + alphaSquared*hz*hz;
    const double density = alphaSquared / (pi*ggx*ggx*projectedArea);
    const float fresnel = waltzkin::dielectricFresnelValue(static_cast<float>(std::min(1.0, vh)), relativeIor);
    const double z = std::abs(target.z);
    const double sinTerm = alphaSquared * std::max(0.0, 1.0 - z*z);
    const double lambda = sinTerm / (2.0*z*(std::sqrt(z*z + sinTerm) + z));
    const double escape = std::pow(reflect ? heightCdf : 1.0 - heightCdf, lambda);
    if (reflect) return density * escape * fresnel * 0.25;
    const double jacobian = lh + vh/eta;
    return jacobian == 0.0 ? 0.0 : density * escape * (1.0-fresnel) * vh * -lh / (jacobian*jacobian);
}

struct DielectricLightSample {
    waltzkin::Vec3 direction;
    double escapeDensity = 0.0;
    double firstDensity = 0.0;
};

std::optional<DielectricScatter> sampleDielectricBoundary(waltzkin::Vec3 normal, waltzkin::Vec3 view,
                                                          float alpha, float relativeIor, std::uint32_t& rng,
                                                          DielectricLightSample* lightSample = nullptr)
{
    if (alpha == 0.0f || relativeIor == 1.0f) {
        waltzkin::Vec3 ray;
        const bool transmitted = scatterDielectricFacet(view, normal, relativeIor, rng, ray);
        return DielectricScatter{ray, transmitted, 1};
    }

    const auto axis = std::abs(normal.y) < 0.99f ? waltzkin::Vec3{0, 1, 0} : waltzkin::Vec3{1, 0, 0};
    const auto tangent = unitVector(cross(axis, normal));
    const auto bitangent = cross(normal, tangent);
    const auto localLight = lightSample ? waltzkin::Vec3{dot(tangent, lightSample->direction),
        dot(bitangent, lightSample->direction), dot(normal, lightSample->direction)} : waltzkin::Vec3{};
    waltzkin::Vec3 ray{-dot(tangent, view), -dot(bitangent, view), -std::clamp(dot(normal, view), 0.0f, 1.0f)};
    // Heitz et al. 2016, Algorithms 1, 3 and 7, using CDF height coordinates.
    // A symmetric height distribution flips C(h) to 1-C(h) on refraction.
    double heightCdf = 1.0;
    float side = 1.0f;
    constexpr int maxMicrofacetHits = 128;
    for (int hits = 0; hits <= maxMicrofacetHits; ++hits) {
        const double z = ray.z;
        const double sinSquared = std::max(0.0, 1.0 - z*z);
        const double alphaSinSquared = static_cast<double>(alpha)*alpha*sinSquared;
        const double root = std::sqrt(z*z + alphaSinSquared);
        const double u = std::max(1.0e-12, static_cast<double>(random01(rng)));
        if (z > 0.0) {
            const double lambda = alphaSinSquared / (2.0*z*(root + z));
            const double logHeight = std::log(heightCdf);
            const double logSurvival = std::log1p(-u);
            if (logSurvival <= lambda*logHeight) {
                const float worldZ = side*ray.z;
                const auto direction = unitVector({tangent.x*ray.x + bitangent.x*ray.y + normal.x*worldZ,
                                                   tangent.y*ray.x + bitangent.y*ray.y + normal.y*worldZ,
                                                   tangent.z*ray.x + bitangent.z*ray.y + normal.z*worldZ});
                return DielectricScatter{direction, side < 0.0f, hits};
            }
            heightCdf *= std::exp(-logSurvival / lambda);
        } else if (z < 0.0) {
            const double lambda = (root - z) / (2.0*z);
            heightCdf *= std::exp(-std::log1p(-u) / lambda);
        }
        if (hits == maxMicrofacetHits) break;
        if (lightSample) {
            lightSample->escapeDensity += dielectricEscapeDensity({-ray.x, -ray.y, -ray.z},
                {localLight.x, localLight.y, side*localLight.z}, alpha, relativeIor, heightCdf);
            if (!hits) lightSample->firstDensity=lightSample->escapeDensity;
        }

        // Dupuy and Benyoub 2023. The spherical cap also covers views below
        // the macrosurface when the ray is still between microfacets.
        const auto stretched = unitVector({-alpha*ray.x, -alpha*ray.y, -ray.z});
        const float elevation = static_cast<float>(1.0 - (1.0 - random01(rng)) * (1.0 + stretched.z));
        const float radial = std::sqrt(std::max(0.0f, 1.0f - elevation*elevation));
        const float phi = 2.0f*pi*random01(rng);
        const auto facet = unitVector({alpha*(radial*std::cos(phi) + stretched.x),
                                       alpha*(radial*std::sin(phi) + stretched.y), elevation + stretched.z});
        if (scatterDielectricFacet({-ray.x, -ray.y, -ray.z}, facet, relativeIor, rng, ray)) {
            ray.z = -ray.z;
            heightCdf = 1.0 - heightCdf;
            side = -side;
            relativeIor = 1.0f / relativeIor;
        }
        heightCdf = std::clamp(heightCdf, 1.0e-14, 1.0 - 1.0e-14);
    }
    return std::nullopt;
}

#ifdef WALTZKIN_MESH_FURNACE
thread_local int meshVisits, meshMiss, meshRoulette;
float meshBiasScale = 1.f;
#endif
#ifdef WALTZKIN_COMPARE_SPHERES
struct SpherePath {
    unsigned volumeHits = 0;
    waltzkin::Vec3 exitPosition{};
    int segments = 0;
    double length = 0;
    waltzkin::Vec3 exit{};
};
thread_local SpherePath spherePath;
thread_local bool countUnweightedWalk = false;
enum class WalkPolicy { Fixed, Weight, Sparse, Early, SparseBoundary };
thread_local WalkPolicy walkPolicy = WalkPolicy::Fixed;
int comparisonRouletteStart = 8;
#endif

float thinReflectance(float cosine, float ior)
{
    // Sum the incoherent internal reflections of two parallel interfaces.
    const float f = waltzkin::dielectricFresnelValue(std::clamp(cosine, 0.f, 1.f), ior);
    return 2.f * f / (1.f + f);
}

waltzkin::Vec3 product(waltzkin::Vec3 a, waltzkin::Vec3 b)
{
    return {a.x*b.x, a.y*b.y, a.z*b.z};
}

bool hasEnergy(waltzkin::Vec3 rgb)
{
    return rgb.x > 0 || rgb.y > 0 || rgb.z > 0;
}

waltzkin::Vec3 beerLambert(waltzkin::Vec3 sigma, float distance)
{
    return {std::exp(-sigma.x*distance), std::exp(-sigma.y*distance), std::exp(-sigma.z*distance)};
}

struct SheetWeights {
    waltzkin::Vec3 reflection, transmission;
};

SheetWeights smoothSheetWeights(float cosine, const waltzkin::Material& material)
{
    cosine = std::clamp(cosine, 0.f, 1.f);
    const float ior = material.ior;
    if (!hasEnergy(material.absorption)) {
        const float r = thinReflectance(cosine, ior);
        return {{r,r,r}, {1-r,1-r,1-r}};
    }
    const float f = waltzkin::dielectricFresnelValue(cosine, ior);
    if (f >= 1) return {{1,1,1}, {}};
    const float internalCosine = std::sqrt(std::max(0.f, (ior*ior - 1 + cosine*cosine)/(ior*ior)));
    const auto a = beerLambert(material.absorption, 1.f/std::max(internalCosine, 1.e-8f));
    // A round trip adds two reflections and two absorbing segments.
    const auto through = [f](float channel) {
        const float fa = f*channel;
        return (1-f)*(1-f)*channel / ((1-fa)*(1+fa));
    };
    const waltzkin::Vec3 t{through(a.x), through(a.y), through(a.z)};
    return {{f + f*a.x*t.x, f + f*a.y*t.y, f + f*a.z*t.z}, t};
}

bool roughDielectric(const waltzkin::Material& material)
{
    return material.roughness > 0.01f && material.ior != 1.f;
}

// Straight visibility to the directional light, including transmission through sheets.
waltzkin::Vec3 shadowTransmission(const std::vector<Sphere>& spheres, waltzkin::Vec3 origin, waltzkin::Vec3 direction)
{
    waltzkin::Vec3 weight{1,1,1};
    waltzkin::Vec3 normal{}, position{};
    for (int layer = 0; layer <= 8; ++layer) {
        const auto* hit = intersectScene(spheres, origin, direction, normal, position);
        if (!hit) return weight;
        // Rough transmission has no straight delta. Its scattered paths
        // sample the disk at the sheet instead.
        if (!hit->material.thinWalled || roughDielectric(hit->material)) return {};
        weight = product(weight, smoothSheetWeights(-dot(direction, normal), hit->material).transmission);
        const float bias = hit->radius * 1.e-6f;
        origin = {position.x - bias*normal.x, position.y - bias*normal.y, position.z - bias*normal.z};
    }
    return {};
}

#include "subsurface_rgb.h"
#include "subsurface_snee.h"
#ifdef WALTZKIN_SSS_EXIT_TEST
#include "../tests/subsurface/subsurface_dwivedi.h"
#include "../tests/subsurface/subsurface_probes.h"
#endif
#include "subsurface_walk.h"

waltzkin::Vec3 dielectricRadiance(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                                  const Sphere& sphere, waltzkin::Vec3 origin, waltzkin::Vec3 wi,
                                  int depth, std::uint32_t& rng, bool allowBounces, bool castShadows,
                                  MetalScattering scattering, bool includeDisk, PathChannel channel)
{
    waltzkin::Vec3 radiance{};
    waltzkin::Vec3 nextNormal{}, nextPosition{}, nextShading{};
    const auto* hit = (allowBounces || sphere.mesh || sphere.material.thinWalled)
        ? intersectScene(spheres, origin, wi, nextNormal, nextPosition, allowBounces ? nullptr : &sphere, &nextShading)
        : nullptr;
#ifdef WALTZKIN_SSS_EXIT_TEST
    if ((exitParts || clearEnvironment) && depth==maxBounces) rehitAtExit = hit!=nullptr;
    if (rehitTest::active && depth==maxBounces-1) rehitTest::active->further = hit!=nullptr;
#endif
    if (hit) {
        const auto next = traceSurface(lighting, spheres, nextPosition, nextNormal, nextShading, {-wi.x, -wi.y, -wi.z},
                                *hit, random01(rng) < 0.5f, depth - 1, rng, allowBounces, castShadows, scattering,
                                false, allLightingComponents, nullptr, includeDisk, nullptr, channel);
        radiance = next.sum(allLightingComponents);
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (rehitTest::active && depth==maxBounces)
            rehitTest::active->add(rehitTest::SurfaceDirect,next.terms[1]);
#endif
    } else {
        radiance = lighting.sky.sample(lighting.rotation.toEnvironment(wi));
        const auto& light = lighting.direct;
        if (includeDisk && light.enabled() && dot(wi, light.direction) >= std::cos(DirectLight::angularRadius)) {
            // The same uniform-radiance disk used by direct-light sampling.
            const float sine = std::sin(DirectLight::angularRadius);
            const float scale = 1.0f / (static_cast<float>(sceneUnitLuminance) * pi * sine * sine);
            radiance.x += light.illuminanceLux.x * scale;
            radiance.y += light.illuminanceLux.y * scale;
            radiance.z += light.illuminanceLux.z * scale;
        }
    }
    return radiance;
}

Lighting traceThinSheet(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                        const Sphere& sphere, waltzkin::Vec3 position, waltzkin::Vec3 n, waltzkin::Vec3 wo,
                        int depth, std::uint32_t& rng, bool allowBounces, bool castShadows,
                        MetalScattering scattering, unsigned active, bool includeDisk, PathChannel channel)
{
    Lighting result{};
    if (depth == 0) return result;
    const float cosine = dot(n, wo);
    const auto weights = smoothSheetWeights(cosine, sphere.material);
    const auto add = [&](unsigned term, waltzkin::Vec3 weight, float side, waltzkin::Vec3 wi) {
        if (!(active & (1u << term)) || !hasEnergy(weight)) return;
        const float bias = side * sphere.radius * 1.e-6f;
        const waltzkin::Vec3 origin{position.x + bias*n.x, position.y + bias*n.y, position.z + bias*n.z};
        const auto l = dielectricRadiance(lighting, spheres, sphere, origin, wi, depth, rng,
                                          allowBounces, castShadows, scattering, term == 3 || includeDisk, channel);
        result.terms[term] = product(weight, l);
    };
    // Evaluate both delta lobes. No net change of medium or lateral displacement.
    add(3, weights.reflection, 1, {2*cosine*n.x - wo.x, 2*cosine*n.y - wo.y, 2*cosine*n.z - wo.z});
    add(transmissionTerm, weights.transmission, -1, {-wo.x, -wo.y, -wo.z});
    return result;
}

void traceDielectricPath(float meanFreePath, waltzkin::Vec3 attenuation,
                         const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                         waltzkin::Vec3 position, waltzkin::Vec3 normal, waltzkin::Vec3 wo,
                         const Sphere& sphere, int depth, std::uint32_t& rng,
                         bool allowBounces, bool castShadows, MetalScattering scattering, unsigned active, Lighting& color,
                         snee::Sampler* sampler, PathChannel channel)
{
    snee::Segment path{};
    const bool medium = meanFreePath > 0;
    const bool sheet = sphere.material.thinWalled;
    const float offset = sheet ? sphere.radius * 1.e-6f : 0.0001f;
#ifdef WALTZKIN_MESH_FURNACE
    ++meshVisits;
#endif
    const float ior = sphere.material.ior;
    const float roughness = sphere.material.roughness;
    const bool rough = roughDielectric(sphere.material);
    const float clampedRoughness = std::max(0.045f, roughness);
    const float alpha = rough ? clampedRoughness * clampedRoughness : 0.0f;
    const waltzkin::Vec3 outward{position.x - sphere.center.x, position.y - sphere.center.y,
                                 position.z - sphere.center.z};
    bool inside = !sheet && !sphere.mesh && dot(outward, wo) < 0.0f;
    float throughput = 1.0f;
    const auto sigma = sphere.material.absorption;
    unsigned term = 3;
#ifdef WALTZKIN_COMPARE_SPHERES
    const int rouletteStart = countUnweightedWalk ? INT_MAX : comparisonRouletteStart;
#else
    constexpr int rouletteStart = 8;
#endif
    constexpr float survival = 0.9f;
#ifdef WALTZKIN_SSS_EXIT_TEST
    // The counter is shared across paths. Measure deltas per channel and segment.
    const unsigned initialHits=spherePath.volumeHits;
    unsigned segmentHits=initialHits;
    bool reflectedBeforeScatter=false;
#endif
    for (int boundary = 0; ; ++boundary) {
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (medium && boundaryAudit) {
            auto& high = depth == maxBounces ? boundaryAudit->first : boundaryAudit->later;
            high = std::max(high, boundary);
        }
#endif
        bool checkBoundary = boundary >= rouletteStart;
#ifdef WALTZKIN_COMPARE_SPHERES
        if (medium && walkPolicy != WalkPolicy::Fixed && !countUnweightedWalk)
            checkBoundary = walkPolicy != WalkPolicy::Weight &&
                            boundary >= (walkPolicy == WalkPolicy::Early ? 16 : 64) && !(boundary & (boundary-1));
#endif
        if (checkBoundary) {
            if (random01(rng) >= survival) {
#ifdef WALTZKIN_MESH_FURNACE
                ++meshRoulette;
#endif
                return;
            }
            throughput /= survival;
#ifdef WALTZKIN_SSS_EXIT_TEST
            if (medium && boundaryAudit) ++boundaryAudit->survived;
#endif
        }
        const float relativeIor = inside ? 1.0f / ior : ior;
        const auto& light = lighting.direct;
        // For parallel sheets odd boundaries face the far side, even ones
        // the incident side. Route both exit NEE and escaped rays by side.
        if (sheet && inside) term = (boundary % 2) ? transmissionTerm : 3;
        bool diffuseExit = inside && medium && term == subsurfaceTerm &&
                           rgbWalk::exitMode == SubsurfaceExit::Diffuse;
#ifdef WALTZKIN_SSS_EXIT_TEST
        // Count volume collisions across internal reflections in this medium.
        if (diffuseMultipleOnly && spherePath.volumeHits-initialHits < 2) diffuseExit = false;
#endif
        const bool sampleExitLight = (rough || diffuseExit) && inside && boundary > 0 && light.enabled() &&
                                     (active & (1u << term));
        float axialCosine = 1.0f;
        waltzkin::Vec3 exitTransmission{1,1,1};
        std::optional<DielectricLightSample> exitLight;
        if (sampleExitLight) {
            const float u = random01(rng), v = random01(rng);
            const auto direction = light.sample(u, v, axialCosine);
            if (dot(normal, direction) < 0.0f) {
                const waltzkin::Vec3 outside{position.x - offset*normal.x, position.y - offset*normal.y,
                                             position.z - offset*normal.z};
                if (castShadows || allowBounces)
                    exitTransmission = shadowTransmission(spheres, outside, direction);
                if (hasEnergy(exitTransmission))
                    exitLight = DielectricLightSample{direction};
            }
        }
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (exitProbe && sampleExitLight && term==subsurfaceTerm)
            exitTest::replayLight(light,spheres,position,normal,wo,offset,alpha,relativeIor,throughput,attenuation,rng);
#endif
        // Retain Fresnel, total internal reflection and the random walk. Only
        // transmitted paths that scattered in the medium get a cosine exit.
        auto scatter =
#ifdef WALTZKIN_SSS_EXIT_TEST
            diffuseExit && forceDiffuseExit ? std::optional<DielectricScatter>{{{},true,0}} :
#endif
            sampleDielectricBoundary(normal, wo, alpha, relativeIor, rng,
                                     !diffuseExit && exitLight ? &*exitLight : nullptr);
        if (diffuseExit && scatter && scatter->transmitted)
            sampleDiffuseExit(normal, *scatter, exitLight, rng);
        auto& result = color.terms[term];
        if (exitLight) {
#ifdef WALTZKIN_SSS_EXIT_TEST
            // Keep the ordinary estimator at the same exit for a paired
            // comparison. The added connections use a separate RNG.
            if (rehitTest::active && depth==maxBounces-1 && spherePath.volumeHits-segmentHits>=2) {
                const auto w = static_cast<float>(throughput * exitLight->escapeDensity /
                    (relativeIor * relativeIor * sceneUnitLuminance * axialCosine));
                rehitTest::active->add(boundary==1 ? rehitTest::OriginalFirst : rehitTest::OriginalLater,
                    {light.illuminanceLux.x*w*attenuation.x*exitTransmission.x,
                     light.illuminanceLux.y*w*attenuation.y*exitTransmission.y,
                     light.illuminanceLux.z*w*attenuation.z*exitTransmission.z});
            }
#endif
            const bool cap=sampler && sampler->lightCap && sphere.mesh && boundary==1 && path.hits==1;
            if (sampler && term == subsurfaceTerm && (cap || (sampler->rate>0 && path.hits>=2))) {
                [[maybe_unused]] const double reduction = balanceSubsurfaceExit(
                    sphere, path, *sampler, meanFreePath, alpha, position, normal, wo, *exitLight, cap);
#ifdef WALTZKIN_SSS_EXIT_TEST
                const auto rgb=product(attenuation,product(light.illuminanceLux,exitTransmission));
                sampler->removed=snee::advance(sampler->removed,rgb,float(throughput*reduction/
                    (relativeIor*relativeIor*sceneUnitLuminance*axialCosine)));
                if (cap) sampler->capRemoved=snee::advance(sampler->capRemoved,rgb,float(throughput*reduction/
                    (relativeIor*relativeIor*sceneUnitLuminance*axialCosine)));
#endif
            }
            const auto weight = static_cast<float>(throughput * exitLight->escapeDensity /
                (relativeIor * relativeIor * sceneUnitLuminance * axialCosine));
            result.x += light.illuminanceLux.x * weight * attenuation.x * exitTransmission.x;
            result.y += light.illuminanceLux.y * weight * attenuation.y * exitTransmission.y;
            result.z += light.illuminanceLux.z * weight * attenuation.z * exitTransmission.z;
#ifdef WALTZKIN_SSS_EXIT_TEST
            exitTest::recordLight(light, *exitLight, exitTransmission, attenuation, normal, wo,
                                  weight, alpha, throughput, relativeIor, axialCosine, depth, boundary,
                                  term, initialHits, segmentHits, reflectedBeforeScatter, path, sampler);
#endif
        }
        if (!scatter) return;
        const bool transmit = scatter->transmitted;
        if (boundary == 0) {
            term = transmit ? transmissionTerm : 3;
            const bool canScatter = medium && transmit && (active & subsurfaceComponent);
            if ((!sheet || !transmit) && !canScatter && !(active & (1u << term))) return;
        }
        if (transmit) {
            // Only the net change of medium carries the radiance eta factor.
            throughput /= relativeIor * relativeIor;
            inside = !inside;
        }
        auto wi = scatter->direction;
        if (inside && medium) {
#ifdef WALTZKIN_SSS_EXIT_TEST
            if (!transmit && boundaryAudit) ++boundaryAudit->reflected;
#endif
            // Orient the normal into the medium for the initial offset.
            if (transmit) normal = {-normal.x,-normal.y,-normal.z};
#ifdef WALTZKIN_SSS_EXIT_TEST
            segmentHits=spherePath.volumeHits;
            if (boundary>0 && segmentHits==initialHits) reflectedBeforeScatter=true;
#endif
            if (!walkSubsurface(sphere,meanFreePath,position,normal,wi,attenuation,term,active,rng,
                                alpha,throughput,light,spheres,color.terms[subsurfaceTerm],path,sampler,boundary==0)) return;
            wo = {-wi.x,-wi.y,-wi.z};
            continue;
        }
        if (inside && sheet) {
            // Independent GGX interfaces. Ignore lateral travel and reuse
            // the hit position. After a reflection the next face is opposite.
            if (!transmit) normal = {-normal.x, -normal.y, -normal.z};
            if (hasEnergy(sigma)) {
                const float distance = 1.f / std::max(-dot(normal, wi), 1.e-8f);
                attenuation = product(attenuation, beerLambert(sigma, distance));
            }
            wo = {-wi.x, -wi.y, -wi.z};
            continue;
        }
        if (inside) {
            float t;
            if (sphere.mesh) {
                float bias = (transmit ? -1.f : 1.f) * sphere.radius * 1.e-6f;
#ifdef WALTZKIN_MESH_FURNACE
                bias *= meshBiasScale;
#endif
                const waltzkin::Vec3 start{position.x + bias*normal.x, position.y + bias*normal.y,
                                           position.z + bias*normal.z};
                t = std::numeric_limits<float>::infinity();
                if (!sphere.mesh->intersect(start, wi, t, normal)) {
#ifdef WALTZKIN_MESH_FURNACE
                    ++meshMiss;
#endif
                    return;
                }
                position = {start.x + t*wi.x, start.y + t*wi.y, start.z + t*wi.z};
            } else {
                // From the surface the nonzero intersection is a chord. Work in
                // unit-sphere coordinates so ray bias never changes its length.
                const float sign = transmit ? -1.f : 1.f;
                const waltzkin::Vec3 inward{sign*normal.x, sign*normal.y, sign*normal.z};
                const float chord = 2.f * dot(inward, wi);
                t = sphere.radius * chord;
                if (t <= 0.0f) return;
                normal = unitVector({inward.x - chord*wi.x, inward.y - chord*wi.y, inward.z - chord*wi.z});
                position = {sphere.center.x - sphere.radius*normal.x,
                            sphere.center.y - sphere.radius*normal.y,
                            sphere.center.z - sphere.radius*normal.z};
            }
#ifdef WALTZKIN_COMPARE_SPHERES
            ++spherePath.segments;
            spherePath.length += t;
#endif
            // Attenuate each interior segment before sampling light at the next interface.
            if (sigma.x != 0 || sigma.y != 0 || sigma.z != 0) {
                attenuation.x *= std::exp(-sigma.x * t);
                attenuation.y *= std::exp(-sigma.y * t);
                attenuation.z *= std::exp(-sigma.z * t);
            }
            wo = {-wi.x, -wi.y, -wi.z};
            continue;
        }

#ifdef WALTZKIN_COMPARE_SPHERES
        spherePath.exit = wi;
        spherePath.exitPosition = position;
#endif
        if (!(active & (1u << term))) return;
        const float side = transmit ? -offset : offset;
        const waltzkin::Vec3 origin{position.x + side*normal.x, position.y + side*normal.y,
                                    position.z + side*normal.z};
        // The other matching strategies own these disk hits.
        const bool sampledReflection = rough && boundary == 0 && !transmit && scatter->microfacetHits == 1;
#ifdef WALTZKIN_SSS_EXIT_TEST
        // Save before recursive tracing can increment the volume counter.
        const bool multiple = spherePath.volumeHits-initialHits>1;
        rehitTest::Scope probe(depth==maxBounces && term==subsurfaceTerm, multiple, throughput, attenuation);
#endif
        const auto radiance = dielectricRadiance(lighting, spheres, sphere, origin, wi, depth, rng,
            allowBounces, castShadows, scattering, !sampledReflection && !sampleExitLight, channel);
        auto& terminal = color.terms[term];
        terminal.x += radiance.x * throughput * attenuation.x;
        terminal.y += radiance.y * throughput * attenuation.y;
        terminal.z += radiance.z * throughput * attenuation.z;
#ifdef WALTZKIN_SSS_EXIT_TEST
        exitTest::recordContinuation(depth, term, multiple, radiance, throughput, attenuation);
#endif
        return;
    }
}

void traceDielectric(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                     waltzkin::Vec3 position, waltzkin::Vec3 normal, waltzkin::Vec3 wo,
                     const Sphere& sphere, int depth, std::uint32_t& rng,
                     bool allowBounces, bool castShadows, MetalScattering scattering, unsigned active, Lighting& color,
                     snee::Sampler* sampler = nullptr, PathChannel channel = PathChannel::All)
{
    const auto m = sphere.material.meanFreePath;
    const auto trace = [&](float distance, waltzkin::Vec3 weight, std::uint32_t& sequence, PathChannel next) {
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (channelAudit && (m.x != m.y || m.x != m.z) && !rgbWalk::enabled) ++channelAudit->walks;
#endif
        traceDielectricPath(distance, weight, lighting, spheres, position, normal, wo, sphere,
                            depth, sequence, allowBounces, castShadows, scattering, active, color, sampler, next);
    };
    if (m.x == m.y && m.x == m.z) {
        // Preserve the original RGB roulette weights, even below a single-color parent.
        trace(m.x, {1,1,1}, rng, channel);
        return;
    }
    // Advance the caller once. Each color starts from its own copy of the same seed.
    const auto seed = randomBits(rng);
    if (rgbWalk::enabled) {
        // Both proposals use the longest mean free path for connection thinning.
        auto sequence = seed;
        trace(std::max({m.x,m.y,m.z}), {1,1,1}, sequence, channel);
        return;
    }
#ifdef WALTZKIN_SSS_EXIT_TEST
    if (channelAudit && channelAudit->splitAll) channel = PathChannel::All;
#endif
    auto red = seed, green = seed, blue = seed;
    if (channel == PathChannel::All || channel == PathChannel::Red)
        trace(m.x, {1,0,0}, red, PathChannel::Red);
    if (channel == PathChannel::All || channel == PathChannel::Green)
        trace(m.y, {0,1,0}, green, PathChannel::Green);
    if (channel == PathChannel::All || channel == PathChannel::Blue)
        trace(m.z, {0,0,1}, blue, PathChannel::Blue);
}

Lighting traceSurface(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                      waltzkin::Vec3 position, waltzkin::Vec3 geometric, waltzkin::Vec3 shading, waltzkin::Vec3 wo,
                      const Sphere& sphere, bool specular, int depth, std::uint32_t& rng,
                      bool allowBounces, bool castShadows, MetalScattering scattering, bool cacheDirect, unsigned active,
                      const IndirectSample* indirectSample, bool includeDisk, snee::Sampler* sampler, PathChannel channel,
                      const waltzkin::Material* resolved)
{
    std::optional<waltzkin::Material> scratch;
    const auto& material = resolved ? *resolved : waltzkin::resolveScratches(
        sphere.material,position,sphere.center,sphere.radius,shading,scratch);
    if (material.thinWalled && !roughDielectric(material))
        return traceThinSheet(lighting, spheres, sphere, position, geometric, wo, depth, rng,
                              allowBounces, castShadows, scattering, active, includeDisk, channel);
    const bool dielectricPath = material.meanFreePath.x > 0 || (material.transmission > 0.0f &&
        (material.transmission == 1.0f || random01(rng) < material.transmission));
    // Keep both sides of dielectric boundaries on the actual triangle.
    const auto normal = dielectricPath ? geometric : shading;
    std::optional<waltzkin::GgxFrame> frame;
    if (material.anisotropy) frame.emplace(normal,*material.anisotropy);
    std::optional<waltzkin::GgxFrame> coatFrame;
    if (material.coat) coatFrame.emplace(normal,material.coat->ggx);
    const auto layer = [&](waltzkin::Vec3 wi) {
        return coatFrame ? waltzkin::evaluateCoat(*material.coat,*coatFrame,wi,wo) : waltzkin::CoatResponse{};
    };
    if (dielectricPath) {
        active &= ~5u;
        if (!roughDielectric(material)) active &= ~2u;
    }
    const auto& directLight = lighting.direct;

    if ((active & 12u) == 4u) specular = false;
    if ((active & 12u) == 8u) specular = true;
    Lighting color{};
    const float u = indirectSample ? indirectSample->u : random01(rng);
    const float azimuthSample = indirectSample ? indirectSample->v : random01(rng);
    // Sample the direct light explicitly. Uniform projected-disk sampling gives
    // L / pdf = perpendicular illuminance / cos(angle from the light axis).
    const float directU = random01(rng);
    const float directV = random01(rng);
    float axialCosine;
    const auto directDirection = directLight.sample(directU, directV, axialCosine);
    // Offset toward the outgoing hemisphere to avoid hitting the origin surface.
    constexpr float offset = 0.0001f;
    const waltzkin::Vec3 origin{position.x + offset * geometric.x,
                                position.y + offset * geometric.y,
                                position.z + offset * geometric.z};
    const float directCosine = dot(normal, directDirection);
    const bool lit = (active & 3u) && directLight.enabled() && directCosine > 0 && dot(geometric, directDirection) > 0;
    const auto transmission = lit && castShadows ? shadowTransmission(spheres, origin, directDirection)
                                                  : waltzkin::Vec3{1,1,1};
    if (lit && hasEnergy(transmission)) {

        // L1000 HDRI stores 1000 cd/m^2 as 1. Apply the same scale to lux.
        const auto coat = layer(directDirection);
        const auto lux = product(directLight.illuminanceLux, transmission);
        const float lightWeight = directCosine / (static_cast<float>(sceneUnitLuminance) * axialCosine);
        if (coatFrame && (active & 2u)) {
            const float scale = lightWeight*coat.specular;
            color.terms[directCoatTerm] = {lux.x*scale,lux.y*scale,lux.z*scale};
        }
        const float weight = lightWeight*coat.baseScale;
        const float nv = std::clamp(dot(normal, wo), 0.0f, 1.0f);
        if (cacheDirect && (active & 2u) && nv > 0) {
            const auto l = directDirection;
            const waltzkin::Vec3 sum{l.x + wo.x, l.y + wo.y, l.z + wo.z};
            const float inverseLength = 1.0f / std::sqrt(dot(sum, sum));
            const float nh = std::clamp(dot(normal, sum) * inverseLength, 0.0f, 1.0f);
            const auto fresnel = waltzkin::fresnelComponents(material,
                std::clamp(dot(l, sum) * inverseLength, 0.0f, 1.0f));
            const float roughness = std::clamp(material.roughness, 0.045f, 1.0f);
            const float a2 = roughness*roughness*roughness*roughness;
            const float nl = std::min(directCosine, 1.0f);
            const float denominator = 4.0f * nl * nv;
            const float v = frame ? frame->visibility(l,wo) : waltzkin::smithVisibilityValue(nl, nv, a2);
            const float visibility[]{v, 1.0f / denominator, v * denominator, 1.0f};
            const float distribution = frame
                ? frame->distribution({sum.x*inverseLength,sum.y*inverseLength,sum.z*inverseLength})
                : waltzkin::ggxDistributionValue(nh, a2);
            for (unsigned i = 0; i < 8; ++i) {
                const float scale = weight * visibility[i % 4] * (i < 4 ? distribution : 1.0f);
                const waltzkin::Vec3 rgb{scale*transmission.x, scale*transmission.y, scale*transmission.z};
                color.directSpecular[i] = rgb;
                color.directSpecularF90[i] = product(rgb, fresnel.grazing);
                color.directSpecularF0[i] = product(rgb, fresnel.normal);
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            if ((active & (1u << i)) == 0) continue;
            const auto brdf = selectBrdf(material, normal, directDirection, wo, 1u << i, scattering, rng);
            color.terms[i] = {brdf.x * lux.x * weight, brdf.y * lux.y * weight,
                              brdf.z * lux.z * weight};
        }
    }
    if (depth == 0) return color;
    if (dielectricPath) {
#ifdef WALTZKIN_SSS_EXIT_TEST
        // Only the first re-hit following a primary SSS exit. Never advance
        // the ordinary walk or the primary connection stream for this test.
        std::optional<snee::Sampler> nextSampler;
        if (rehitTest::active && depth==maxBounces-1) {
            const auto rate=snee::connectionRate(sphere,directLight,active);
            auto stream=rng^0x90c3dca5u;
            nextSampler.emplace(snee::Sampler{rate,randomBits(stream),castShadows || allowBounces});
            sampler=&*nextSampler;
        }
#endif
        if (active & (8u | transmissionComponent | (material.meanFreePath.x > 0 ? subsurfaceComponent : 0u)))
            traceDielectric(lighting, spheres, position, normal, wo, sphere, depth,
                            rng, allowBounces, castShadows, scattering, active, color, sampler, channel);
        return color;
    }
    if ((active & 12u) == 0) return color;
    const float roughness = std::clamp(material.roughness, 0.045f, 1.0f);
    const float alpha = roughness * roughness;
    const float alphaSquared = alpha * alpha;
    const float nDotView = std::clamp(dot(normal, wo), 0.0f, 1.0f);
    const float environmentProbability = lighting.sky.hasImportanceDistribution() ? 0.5f : 0.0f;
    const bool sampleEnvironment = indirectSample ? indirectSample->environment : random01(rng) < environmentProbability;
    // Partition the specular sample without spending an extra ray. Evaluate
    // the same mixture PDF for every proposal, including environment samples.
    const float coatProbability = coatFrame ? .5f*material.coat->weight : 0.f;
    waltzkin::Vec3 wi;
    float environmentPdf = 0.0f;
    if (sampleEnvironment) {
        wi = lighting.rotation.toWorld(lighting.sky.sampleDirection(u, azimuthSample, environmentPdf));
    } else {
        waltzkin::Vec3 tangent, bitangent;
        const auto* proposal = frame ? &*frame : nullptr;
        float sampleU = u;
        if (specular && coatProbability > 0) {
            if (u < coatProbability) {
                proposal = &*coatFrame;
                sampleU = u/coatProbability;
            } else {
                sampleU = (u-coatProbability)/(1-coatProbability);
            }
            sampleU = std::min(sampleU,1.f-0x1p-24f);
        }
        if (proposal) {
            tangent = proposal->t;
            bitangent = proposal->b;
        } else {
            const auto axis = std::abs(normal.y) < 0.99f
                ? waltzkin::Vec3{0, 1, 0} : waltzkin::Vec3{1, 0, 0};
            tangent = unitVector(cross(axis, normal));
            bitangent = cross(normal, tangent);
        }
        const float phi = 2.0f * pi * azimuthSample;
        waltzkin::Vec3 local;
        if (specular) {
            local = waltzkin::sampleVisibleGgx({dot(tangent, wo), dot(bitangent, wo), nDotView},
                                               proposal ? proposal->alphaT : alpha, proposal ? proposal->alphaB : alpha,
                                               sampleU, phi);
        } else {
            const float radius = std::sqrt(u);
            local = {radius * std::cos(phi), radius * std::sin(phi), std::sqrt(1.0f-u)};
        }
        wi = {tangent.x*local.x + bitangent.x*local.y + normal.x*local.z,
              tangent.y*local.x + bitangent.y*local.y + normal.y*local.z,
              tangent.z*local.x + bitangent.z*local.y + normal.z*local.z};
        if (specular) {
            const float twiceDot = 2.0f * dot(wo, wi);
            if (twiceDot <= 0.0f) return color;
            wi = {twiceDot*wi.x-wo.x, twiceDot*wi.y-wo.y, twiceDot*wi.z-wo.z};
        }
    }
    const float cosine = dot(normal, wi);
    if (cosine <= 0.0f || dot(geometric, wi) <= 0) return color;

    const waltzkin::Vec3 sum{wi.x+wo.x, wi.y+wo.y, wi.z+wo.z};
    const float length = std::sqrt(dot(sum, sum));
    const float nDotH = std::clamp(dot(normal, sum) / length, 0.0f, 1.0f);
    // VNDF divided by the reflection Jacobian. Algebraically cancel V dot H
    // and evaluate G1 / (4 * N dot V) without dividing by a grazing cosine.
    const float smithRoot = std::sqrt(alphaSquared + (1.0f-alphaSquared)*nDotView*nDotView);
    const waltzkin::Vec3 halfway{sum.x/length,sum.y/length,sum.z/length};
    float ggxPdf = frame ? frame->reflectionPdf(halfway,wo)
        : waltzkin::ggxDistributionValue(nDotH, alphaSquared) / (2.0f * (nDotView + smithRoot));
    if (coatFrame) ggxPdf = (1-coatProbability)*ggxPdf + coatProbability*coatFrame->reflectionPdf(halfway,wo);
    const float brdfPdf = (active & 12u) == 4u ? cosine/pi
                        : (active & 12u) == 8u ? ggxPdf : 0.5f * (cosine/pi + ggxPdf);

    waltzkin::Vec3 nextNormal{}, nextPosition{}, nextShading{};
    // In comparison mode, sample the environment without tracing object reflections.
    const Sphere* hit = allowBounces ? intersectScene(spheres, origin, wi, nextNormal, nextPosition, nullptr, &nextShading)
            : sphere.mesh ? intersectScene(spheres, origin, wi, nextNormal, nextPosition, &sphere, &nextShading) : nullptr;
    if (hit && sampleEnvironment) return color;
    float pdf = (1.0f - environmentProbability) * brdfPdf;
    // Only sky hits can be generated by both techniques. Object paths continue via the BRDF.
    if (!hit && environmentProbability > 0.0f) {
        if (!sampleEnvironment) environmentPdf = lighting.sky.directionPdf(lighting.rotation.toEnvironment(wi));
        pdf += environmentProbability * environmentPdf;
    }
    if (pdf <= 0.0f) return color;
    // Direct sampling already accounts for disk hits through straight sheets.
    const auto radiance = hit
        ? traceSurface(lighting, spheres, nextPosition, nextNormal, nextShading, {-wi.x, -wi.y, -wi.z},
                       *hit, random01(rng) < 0.5f, depth - 1, rng, allowBounces, castShadows, scattering,
                       false, allLightingComponents, nullptr, false, nullptr, channel).sum(allLightingComponents)
        : lighting.sky.sample(lighting.rotation.toEnvironment(wi));
    const auto coat = layer(wi);
    const float pathWeight = cosine / pdf;
    if (coatFrame && (active & 8u)) {
        const float scale = pathWeight*coat.specular;
        color.terms[indirectCoatTerm] = {radiance.x*scale,radiance.y*scale,radiance.z*scale};
    }
    const float weight = pathWeight*coat.baseScale;
    for (unsigned i = 0; i < 2; ++i) {
        if ((active & (4u << i)) == 0) continue;
        const auto brdf = selectBrdf(material, normal, wi, wo, 1u << i, scattering, rng);
        color.terms[2+i] = {brdf.x * radiance.x * weight, brdf.y * radiance.y * weight,
                            brdf.z * radiance.z * weight};
    }
    return color;
}

Lighting sampleSurface(const EnvironmentLighting& lighting, const std::vector<Sphere>& spheres,
                            waltzkin::Vec3 position, waltzkin::Vec3 normal, waltzkin::Vec3 shading,
                            waltzkin::Vec3 wo, const Sphere& sphere,
                            int firstSample, int sampleCount, std::uint32_t pixelSeed, std::uint32_t& rng,
                            bool allowBounces, bool castShadows, MetalScattering scattering, unsigned active = allLightingComponents,
                            unsigned cameraSample = 0, unsigned cameraSampleCount = 1,
                            snee::Sampler* sampler = nullptr)
{
    Lighting sum{};
    const bool hasEnvironment = lighting.sky.hasImportanceDistribution();
    // Paths sharing a camera ray hit the same point on the pattern.
    std::optional<waltzkin::Material> scratch;
    const auto& material = waltzkin::resolveScratches(
        sphere.material,position,sphere.center,sphere.radius,shading,scratch);
    for (int sample = 0; sample < sampleCount; ++sample) {
        const auto index = static_cast<unsigned>(firstSample + sample);
        const bool progressiveSobol = sampleCount >= 4;
        const unsigned brdfIndex = progressiveSobol && hasEnvironment ? index / 2u : index;
        const bool specular = sampleCount == 1 ? random01(rng) < 0.5f : (brdfIndex & 1u) == 0;
        const auto direction = indirectSobolSample(index, pixelSeed, active, hasEnvironment,
                                                   cameraSample, cameraSampleCount);
#ifdef WALTZKIN_SSS_EXIT_TEST
        BoundaryAudit audit{};
        if (recordBoundaryPath) boundaryAudit = &audit;
#endif
        const auto color = traceSurface(lighting, spheres, position, normal, shading, wo, sphere,
                                        specular, maxBounces, rng, allowBounces, castShadows, scattering, true, active,
                                        progressiveSobol ? &direction : nullptr, true, sampler, PathChannel::All, &material);
#ifdef WALTZKIN_SSS_EXIT_TEST
        if (recordBoundaryPath) {
            boundaryAudit = nullptr;
            recordBoundaryPath(audit, color.terms[subsurfaceTerm]);
        }
#endif
        sum.add(color);
    }
    return sum;
}

constexpr UINT frameReady = WM_APP + 1;
constexpr UINT changeEnvironment = WM_APP + 2;
constexpr UINT changeAssets = WM_APP + 4;
constexpr UINT changeMaterial = WM_APP + 5;
constexpr UINT changePreset = WM_APP + 6;
constexpr UINT chooseMaterial = WM_APP + 7;
POINT materialMenuAnchor{};

struct RenderJob {
    const EnvironmentLighting* lighting = nullptr;
    std::shared_ptr<const std::vector<Sphere>> spheres;
    SampleLimits limits{};
    bool allowBounces = false;
    bool castShadows = true;
    Camera camera{};
    ImageSize size{};
    int samples = 0;
    int cameraSamples = 1;
    unsigned revision = 0;
    unsigned shadowGeneration = 0;
    bool traceSkybox = false;
    MetalScattering scattering = MetalScattering::KullaConty;

    SubsurfaceSettings sss{};

    bool current() const
    {
        return revision == viewRevision && shadowGeneration == shadowRevision;
    }
};

struct Frame {
    ImageSize size{};
    unsigned revision = 0;
    int samples = 0;
    int targetSamples = 0;
    std::vector<Lighting> pixels;
    SampleLimits counts{};
    std::vector<waltzkin::Vec3> skybox{};
};

std::future<std::vector<ViewportPixel>> denoiseJob;
std::weak_ptr<const Frame> denoiseSource;
unsigned denoiseMask = 0;
unsigned denoiseDebug = 0;
std::vector<ViewportPixel> denoisedImage;

std::mutex renderMutex;
std::condition_variable renderRequested;
RenderJob nextJob;
bool pendingJob = false;
bool stopping = false;
std::array<std::shared_ptr<const Frame>, 2> shadowFrames;

template<class RenderRange>
void renderPixelRanges(std::size_t pixelCount, RenderRange renderRange)
{
    constexpr std::size_t pixelsPerRange = 128;
    const auto rangeCount = (pixelCount + pixelsPerRange - 1) / pixelsPerRange;
    static const auto cpuCount = std::max(1u, std::thread::hardware_concurrency());
    const auto workers = std::min<std::size_t>(rangeCount, cpuCount > 2 ? cpuCount - 1 : cpuCount);
    if (workers <= 1) {
        renderRange(0, pixelCount);
        return;
    }

    std::atomic<std::size_t> nextRange{0};
    auto render = [&] {
        for (;;) {
            const auto begin = nextRange.fetch_add(1, std::memory_order_relaxed) * pixelsPerRange;
            if (begin >= pixelCount || !renderRange(begin, std::min(begin + pixelsPerRange, pixelCount))) break;
        }
    };
    const auto callback = [](PTP_CALLBACK_INSTANCE, void* data, PTP_WORK) {
        (*static_cast<decltype(render)*>(data))();
    };
    if (const auto work = CreateThreadpoolWork(callback, &render, nullptr)) {
        for (std::size_t i = 1; i < workers; ++i) SubmitThreadpoolWork(work);
        render();
        WaitForThreadpoolWorkCallbacks(work, FALSE);
        CloseThreadpoolWork(work);
    } else {
        renderRange(0, pixelCount);
    }
}

void renderWorker(HWND window)
{
    for (;;) {
        RenderJob job;
        std::shared_ptr<const Frame> previous;
        {
            std::unique_lock<std::mutex> lock(renderMutex);
            renderRequested.wait(lock, [] { return pendingJob || stopping; });
            if (stopping) return;
            job = nextJob;
            pendingJob = false;
            const auto& cached = shadowFrames[job.castShadows];
            if (cached && cached->revision == job.revision) previous = cached;
        }
        const int start = previous ? previous->samples : 0;
        if (!job.current() || start >= job.samples) continue;

        const auto pixelCount = static_cast<std::size_t>(job.size.width) * job.size.height;
        const auto& spheres = *job.spheres;
        const int cameraSampleCount = job.cameraSamples;
        const int grid = static_cast<int>(std::sqrt(cameraSampleCount));
        const auto eye = job.camera.eye();
        // The pixel's half-diagonal on the projection plane bounds the angle
        // from its center ray. Enlarge each sphere by that cone's radius at
        // the sphere center so pixels touching a silhouette are still traced.
        const float pixelAngle = std::hypot(job.camera.scaleX / job.size.width,
                                            job.camera.scaleY / job.size.height);
        struct CameraBound {
            waltzkin::Vec3 offset;
            float discriminantTerm;
        };
        std::vector<CameraBound> bounds(spheres.size());
        for (std::size_t i = 0; i < spheres.size(); ++i) {
            const auto& sphere = spheres[i];
            const waltzkin::Vec3 offset{sphere.center.x - eye.x, sphere.center.y - eye.y,
                                       sphere.center.z - eye.z};
            const float distanceSquared = dot(offset, offset);
            const float radius = sphere.radius + std::sqrt(distanceSquared) * pixelAngle + 0.0001f;
            bounds[i] = {offset, distanceSquared - radius * radius};
        }
        std::vector<unsigned char> mayHitSphere(pixelCount);
        std::vector<float> skyboxFootprints(job.traceSkybox ? pixelCount : 0);
        const auto skyboxUv = [&](waltzkin::Vec3 ray) {
            return Environment::uv(job.lighting->rotation.toEnvironment(ray));
        };
        const auto texelDistance = [](std::array<float, 2> a, std::array<float, 2> b) {
            const float du = a[0] - b[0];
            const float wrapped = std::min(std::abs(du), 1.0f - std::abs(du));
            const float dx = Environment::width * wrapped;
            const float dy = Environment::height * (a[1] - b[1]);
            return dx * dx + dy * dy;
        };
        for (int y = 0; y < job.size.height && job.current(); ++y) {
            for (int x = 0; x < job.size.width; ++x) {
                const auto index = static_cast<std::size_t>(y) * job.size.width + x;
                const auto ray = primaryRay(x, y, job.size, job.camera, 0.5f, 0.5f);
                mayHitSphere[index] = std::any_of(bounds.begin(), bounds.end(), [&](const CameraBound& bound) {
                    const float along = dot(ray, bound.offset);
                    return bound.discriminantTerm <= 0.0f ||
                           (along > 0.0f && along * along >= bound.discriminantTerm);
                });
                if (job.traceSkybox) {
                    const auto center = skyboxUv(ray);
                    const auto right = skyboxUv(primaryRay(x + 1, y, job.size, job.camera, 0.5f, 0.5f));
                    const auto below = skyboxUv(primaryRay(x, y + 1, job.size, job.camera, 0.5f, 0.5f));
                    skyboxFootprints[index] = std::sqrt(std::max(texelDistance(center, right),
                                                                texelDistance(center, below)));
                }
            }
        }
        if (!job.current()) continue;

        // Each full pass divides the existing spp budget across the camera rays.
        for (int done = start; done < job.samples && job.current();) {
            const int batch = std::min(job.samples - done, std::max(16, cameraSampleCount));
            const int total = done + batch;
            unsigned active = 0;
            for (unsigned i = 0; i < job.limits.size(); ++i) {
                if (done < job.limits[i]) active |= 1u << i;
            }
            auto frame = previous ? std::make_shared<Frame>(*previous) : std::make_shared<Frame>();
            frame->size = job.size;
            frame->revision = job.revision;
            frame->samples = total;
            frame->targetSamples = job.samples;
            frame->pixels.resize(pixelCount);
            if (job.traceSkybox) frame->skybox.resize(pixelCount);
            const int pathsPerCameraRay = batch / cameraSampleCount;
            for (unsigned i = 0; i < job.limits.size(); ++i) frame->counts[i] = std::min(total, job.limits[i]);

            // Each pixel keeps its sample sequence and sum on one worker per pass.
            renderPixelRanges(pixelCount, [&](std::size_t begin, std::size_t end) {
                const rgbWalk::Scope walk(job.sss);
                for (auto index = begin; index < end; ++index) {
                    if (!job.current()) return false;
                    if (!mayHitSphere[index] && !job.traceSkybox) continue;
                    auto& pixel = frame->pixels[index];
                    const int x = static_cast<int>(index % job.size.width);
                    const int y = static_cast<int>(index / job.size.width);
                    const auto seed = static_cast<std::uint32_t>(index);
                    for (int sample = 0; sample < cameraSampleCount; ++sample) {
                        // Keep the camera and path random sequences independent.
                        auto cameraRng = seed ^ (0x85ebca6bu * (done + 1u)) ^ (0xc2b2ae35u * (sample + 1u));
                        const float offsetX = cameraSampleCount == 1 ? 0.5f : random01(cameraRng);
                        const float offsetY = cameraSampleCount == 1 ? 0.5f : random01(cameraRng);
                        const auto ray = primaryRay(x, y, job.size, job.camera,
                            (sample % grid + offsetX) / grid, (sample / grid + offsetY) / grid);
                        waltzkin::Vec3 normal{}, position{}, shading{};
                        const auto* sphere = mayHitSphere[index] ? intersectScene(spheres, eye, ray, normal, position, nullptr, &shading) : nullptr;
                        if (!sphere) {
                            if (job.traceSkybox) {
                                const auto radiance = job.lighting->sky.sampleSkybox(
                                    job.lighting->rotation.toEnvironment(ray), skyboxFootprints[index]);
                                auto& sky = frame->skybox[index];
                                sky.x += radiance.x * pathsPerCameraRay;
                                sky.y += radiance.y * pathsPerCameraRay;
                                sky.z += radiance.z * pathsPerCameraRay;
                            }
                            continue;
                        }
                        const waltzkin::Vec3 wo{-ray.x, -ray.y, -ray.z};
                        pixel.coverage += pathsPerCameraRay;
                        auto rng = seed ^ (0x9e3779b9u * (done + sample + 1u));
                        auto sampler = snee::cameraSampler(job.sss, *sphere, job.lighting->direct, active,
                                                           rng, job.castShadows || job.allowBounces);
                        pixel.add(sampleSurface(*job.lighting, spheres, position, normal, shading, wo,
                            *sphere, done / cameraSampleCount, pathsPerCameraRay,
                            seed, rng, job.allowBounces, job.castShadows, job.scattering, active, sample, cameraSampleCount,
                            sampler ? &*sampler : nullptr));
                    }
                }
                return true;
            });

            std::lock_guard<std::mutex> lock(renderMutex);
            if (!job.current() || stopping) break;
            previous = frame;
            shadowFrames[job.castShadows] = std::move(frame);
            PostMessageW(window, frameReady, 0, 0);
            done = total;
        }
    }
}

// Keep the selected window in front and its companion above other applications.
void raiseCompanion(HWND active, HWND companion, WPARAM activation)
{
    if (LOWORD(activation) == WA_INACTIVE || HIWORD(activation) || !companion ||
        !IsWindowVisible(companion) || IsIconic(companion) || !IsWindowEnabled(companion))
        return;
    SetWindowPos(companion, active, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    const bool cameraPress = (message == WM_LBUTTONDOWN || message == WM_MBUTTONDOWN ||
                              message == WM_RBUTTONDOWN) && (GetKeyState(VK_MENU) & 0x8000);
    switch (message) {
    case WM_ACTIVATE:
        raiseCompanion(window, controlWindow, wParam);
        return DefWindowProcW(window, message, wParam, lParam);
    case WM_TIMER:
        if (wParam == profilerTimer && viewport.profiler.enabled() && !IsIconic(window))
            InvalidateRect(window, nullptr, FALSE);
        if (wParam == automationTimer) {
            finishEnvironmentSwitch(window);
            pollAutomation(window);
            if (denoiseJob.valid() && denoiseJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
        if (message == WM_LBUTTONDOWN && drag == Drag::none && !cameraPress) {
            selectSphere(window, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        }
        if (drag == Drag::none && (GetKeyState(VK_MENU) & 0x8000)) {
            drag = message == WM_LBUTTONDOWN ? Drag::orbit
                 : message == WM_MBUTTONDOWN ? Drag::pan : Drag::dolly;
            lastMouse = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            SetCapture(window);
            preview = true;
            redrawView(window);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (drag != Drag::none) {
            const POINT mouse{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const float dx = static_cast<float>(mouse.x - lastMouse.x);
            const float dy = static_cast<float>(mouse.y - lastMouse.y);
            lastMouse = mouse;
            if (drag == Drag::orbit) {
                yaw = std::remainder(yaw + 0.008f * dx, 2.0f * pi);
                pitch = std::clamp(pitch - 0.008f * dy, -1.55f, 1.55f);
            } else if (drag == Drag::pan) {
                RECT client{};
                GetClientRect(window, &client);
                const auto fitted = actualSize ? renderSize :
                    fitImage(renderSize, {static_cast<int>(client.right), static_cast<int>(client.bottom)});
                const float scale = 2.0f * currentCamera().scaleY * distanceToSphere / fitted.height;
                panX -= dx * scale;
                panY += dy * scale;
            } else {
                distanceToSphere = std::clamp(distanceToSphere *
                    std::exp2(-0.008f * (dx - dy)), 1.45f, 12.0f);
            }
            preview = true;
            redrawView(window);
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
    case WM_RBUTTONUP:
        if ((message == WM_LBUTTONUP && drag == Drag::orbit) ||
            (message == WM_MBUTTONUP && drag == Drag::pan) ||
            (message == WM_RBUTTONUP && drag == Drag::dolly)) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        if (drag != Drag::none) {
            drag = Drag::none;
            preview = false;
            redrawView(window);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_F2 && controlWindow) {
            SendMessageW(window, WM_SYSCOMMAND, showControls, 0);
        }
        if (wParam == 'H' && (lParam & (1L << 30)) == 0) {
            softClip = !softClip;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_SYSCOMMAND:
        if (wParam == showControls && controlWindow) {
            ShowWindow(controlWindow, IsIconic(controlWindow) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(controlWindow);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        return DefWindowProcW(window, message, wParam, lParam);
    case frameReady:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case chooseImageFile:
        selectImageFile(controlWindow, renderMode == RenderMode::Rasterization);
        imageDialogOpen = false;
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case changePreset:
        if (lParam == static_cast<LPARAM>(activeAssets) && wParam < assetSets[activeAssets].presets.size())
            switchPreset(window, assetSets[activeAssets].presets[wParam].id);
        return 0;
    case chooseMaterial: {
        const auto model = activeAssets;
        const auto preset = assetSets[model].selected;
        const auto menu = createMaterialMenu(static_cast<int>(wParam));
        if (!menu) return 0;
        materialMenuOpen = true;
        InvalidateRect(window,nullptr,FALSE);
        const auto choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
            materialMenuAnchor.x, materialMenuAnchor.y, controlWindow, nullptr);
        materialMenuOpen = false;
        DestroyMenu(menu);
        if (choice && model == activeAssets && preset == assetSets[model].selected &&
            editMaterial(assetSets[model],static_cast<int>(lParam),choice-1))
            redrawView(window);
        InvalidateRect(window,nullptr,FALSE);
        return 0;
    }
    case changeMaterial:
        if (editMaterial(assetSets[activeAssets], static_cast<int>(lParam), static_cast<int>(wParam)))
            redrawView(window);
        return 0;
    case changeAssets:
        if (wParam < assetSets.size()) switchAssets(window, assetSets[wParam].id);
        return 0;
    case changeEnvironment:
        environmentLoadFailed = !switchEnvironment(window, static_cast<std::size_t>(wParam));
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);

        // A 32-bit Windows bitmap stores each pixel as blue, green, red, unused.
        RECT client{};
        GetClientRect(window, &client);
        if (client.right <= 0 || client.bottom <= 0) {
            EndPaint(window, &paint);
            return 0;
        }
        static std::shared_ptr<const Frame> displayed;
        static ImageSize requestedSize{};
        static unsigned requestedRevision = 0;
        static unsigned requestedShadowRevision = 0;
        const auto resolution = preview ? fitImage(renderSize, {128, 128}) : renderSize;
        const unsigned revision = viewRevision.load();
        const unsigned shadow = shadowRevision.load();
        const auto& lighting = *environments[activeEnvironment];
        const auto& preset = environmentPresets[activeEnvironment];
        const auto& assets = assetSets[activeAssets];
        const auto sceneSnapshot = assets.spheres;
        // Material changes replace the immutable scene. Keep camera motion in the same history.
        static std::weak_ptr<const std::vector<Sphere>> profiledScene;
        if (viewport.profiler.enabled() && profiledScene.lock() != sceneSnapshot) {
            viewport.profiler.reset();
            profiledScene = sceneSnapshot;
        }
        const auto& spheres = *sceneSnapshot;
        const Camera camera = currentCamera();
        const bool imported = !assets.meshes.empty();
        auto supportsReflection = [&] {
            return imported && spheres.size() == 1 && spheres[0].material.metallic == 1.f &&
                   spheres[0].material.conductor && specularIblMode == SpecularIblMode::SplitSum &&
                   lighting.direct.enabled() && directSpecularDebugMask() == 7u;
        };
        static const AssetSet* uploadFailure = nullptr;
        if (uploadFailure != &assets) uploadFailure = nullptr;
        const bool requestedRaster = renderMode == RenderMode::Rasterization;
        if (requestedRaster) {
            uploadFailure = viewport.setMeshes(assets.meshes) ? nullptr : &assets;
            if (uploadFailure) renderMode = RenderMode::PathTracing;
        }
        const bool raster = renderMode == RenderMode::Rasterization;
        bool upload = false;
        if (!raster) {
            std::lock_guard<std::mutex> lock(renderMutex);
            for (auto& cached : shadowFrames) {
                if (cached && cached->revision != revision) cached.reset();
            }
            const auto& cached = shadowFrames[shadowsEnabled];
            if (displayed != cached) {
                displayed = cached;
                upload = true;
            }
            if (requestedSize != resolution || requestedRevision != revision || requestedShadowRevision != shadow) {
                requestedSize = resolution;
                requestedRevision = revision;
                requestedShadowRevision = shadow;
                const int samples = preview ? 2 : targetSamples;
                if (!cached || cached->samples < samples) {
                    nextJob = {&lighting, assets.spheres, preview ? SampleLimits{2,2,2,2,2,2} : sampleLimits, interObjectBounces,
                               shadowsEnabled, camera, resolution, samples, preview ? 1 : cameraAaSamples,
                               revision, shadow, !preview, metalScattering, subsurface};
                    pendingJob = true;
                    renderRequested.notify_one();
                }
            }
        }

        if (raster) {
            SetWindowTextW(window, L"Waltzkin | Raster");
        } else if (displayed) {
            const auto title = L"Waltzkin | " + std::to_wstring(displayed->samples) +
                L" / " + std::to_wstring(displayed->targetSamples) + (softClip ? L" spp | Soft Clip" : L" spp | Hard Clip");
            SetWindowTextW(window, title.c_str());
        }
        // Trace a small frame immediately for this camera. The worker replaces it
        // with a sharper frame for the same revision as soon as one is available.
        static Frame immediate;
        static unsigned immediateShadowRevision = 0;
        const Frame* frame = displayed ? displayed.get() : &immediate;
        if (!raster && !displayed) {
            if (immediate.pixels.empty() || immediate.revision != revision || immediateShadowRevision != shadow) {
                const auto size = fitImage(renderSize, {64, 64});
                constexpr int samples = 2;
                immediate = {size, revision, samples, samples,
                             std::vector<Lighting>(static_cast<std::size_t>(size.width) * size.height)};
                immediateShadowRevision = shadow;
                const rgbWalk::Scope walk(subsurface);
                for (int y = 0; y < size.height; ++y) {
                    for (int x = 0; x < size.width; ++x) {
                        auto index = static_cast<std::uint32_t>(y * size.width + x);
                        waltzkin::Vec3 normal{}, wo{}, position{}, shading{};
                        if (const Sphere* sphere = primaryHit(spheres, x, y, size, camera, normal, wo, position, &shading)) {
                            auto rng = index;
                            auto sampler = snee::cameraSampler(subsurface, *sphere, lighting.direct, allLightingComponents,
                                                               rng, shadowsEnabled || interObjectBounces);
                            auto sum = sampleSurface(lighting, spheres, position, normal, shading, wo, *sphere,
                                0, samples, index, rng, interObjectBounces, shadowsEnabled, metalScattering,
                                allLightingComponents, 0, 1, sampler ? &*sampler : nullptr);
                            sum.coverage = samples;
                            immediate.pixels[index] = sum;
                        }
                    }
                }
                upload = true;
            }
            frame = &immediate;
        }
        RECT controlsClient{};
        if (IsWindowVisible(controlWindow) && !IsIconic(controlWindow) &&
            GetClientRect(controlWindow, &controlsClient) &&
            controlsClient.right > 0 && controlsClient.bottom > 0) {
            ImGui_ImplDX12_NewFrame();
            ImGui_ImplWin32_NewFrame();
            // The Win32 backend polls the cursor even while TrackPopupMenuEx owns it.
            if (materialMenuOpen) ImGui::GetIO().AddMousePosEvent(-FLT_MAX,-FLT_MAX);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("Lookdev", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            const auto section = [](Section item, const char* label, bool inactive = false) {
                if (inactive) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                const bool open = lookdevTreeNode(item, label, ImGuiTreeNodeFlags_Framed |
                    ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen);
                if (inactive) ImGui::PopStyleColor();
                return open;
            };
            ImGui::PushItemWidth(-175.0f);
            if (section(Section::renderer, "Renderer")) {
                constexpr float presetLabelFraction = 0.25f;
                const float presetOffset = ImGui::GetCursorPosX() +
                    ImGui::GetContentRegionAvail().x * presetLabelFraction;
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Models");
                ImGui::SameLine(presetOffset);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##Models", assets.name.c_str())) {
                    for (std::size_t i = 0; i < assetSets.size(); ++i) {
                        const auto& entry = assetSets[i];
                        ImGui::PushID(entry.id.c_str());
                        if (ImGui::Selectable(entry.name.c_str(), i == activeAssets))
                            PostMessageW(window, changeAssets, static_cast<WPARAM>(i), 0);
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("Lighting");
                ImGui::SameLine(presetOffset);
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::BeginDisabled(environmentPending());
                if (ImGui::BeginCombo("##Lighting", environmentPending() ? "Loading..." : preset.name.c_str())) {
                    for (std::size_t i = 0; i < environmentPresets.size(); ++i) {
                        ImGui::PushID(environmentPresets[i].id.c_str());
                        ImGui::BeginDisabled(!environmentAvailable(i));
                        if (ImGui::Selectable(environmentPresets[i].name.c_str(), i == activeEnvironment)) {
                            PostMessageW(window, changeEnvironment, static_cast<WPARAM>(i), 0);
                        }
                        ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                if (environmentLoadFailed) ImGui::TextUnformatted("Could not load the selected lighting preset.");
                ImGui::BeginDisabled(!rasterSupported());
                bool rasterPreview = raster;
                if (ImGui::Checkbox("Raster preview", &rasterPreview)) {
                    renderMode = rasterPreview ? RenderMode::Rasterization : RenderMode::PathTracing;
                    InvalidateRect(window, nullptr, FALSE);
                }
                ImGui::EndDisabled();
                if (!rasterSupported()) ImGui::TextWrapped("Raster preview supports up to 64 material slots.");
                if (uploadFailure) ImGui::TextWrapped("Mesh upload failed. Using path tracing.");
                if (raster && std::any_of(spheres.begin(), spheres.end(),
                        [](const Sphere& s) { return s.material.transmission > 0 || s.material.meanFreePath.x > 0; }))
                    ImGui::TextWrapped("Raster preview omits transmission and subsurface scattering.");
                if (raster && std::any_of(spheres.begin(), spheres.end(),
                        [](const Sphere& s) { return s.material.anisotropy.has_value(); }))
                    ImGui::TextWrapped("Raster preview uses isotropic roughness for brushed metals.");
                if (raster && std::any_of(spheres.begin(), spheres.end(),
                        [](const Sphere& s) { return s.material.scratches != nullptr; }))
                    ImGui::TextWrapped("Raster preview omits scratches.");
                if (raster && sceneHasCoat()) ImGui::TextWrapped("Raster preview omits clear coat.");
                bool shadows = shadowsEnabled;
                if (ImGui::Checkbox("Shadows", &shadows)) setShadows(window, shadows);
                ImGui::SameLine();
                ImGui::Checkbox("Skybox", &skyboxVisible);
                ImGui::SameLine();
                ImGui::Checkbox("1:1", &actualSize);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Display one render pixel per screen pixel.");
                ImGui::BeginDisabled(imageDialogOpen || !pendingImagePath.empty());
                if (ImGui::Button("Save Image")) {
                    imageDialogOpen = PostMessageW(window, chooseImageFile, 0, 0) != FALSE;
                }
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
            if (section(Section::materials, "Materials")) {
                {
                    ImGui::BeginDisabled(assets.presets.size() <= 1);
                    const auto& current = assets.preset();
                    const bool modified = std::any_of(current.slots.begin(), current.slots.end(),
                        [](const Assignment& slot){ return slot.initial != slot.current; });
                    const auto previewName = current.name + (modified ? " *" : "");
                    const float offset = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x * 0.25f;
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted("Preset");
                    ImGui::SameLine(offset);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (ImGui::BeginCombo("##MaterialPreset", previewName.c_str())) {
                        for (size_t i = 0; i < assets.presets.size(); ++i) {
                            const auto& item = assets.presets[i];
                            ImGui::PushID(item.id.c_str());
                            if (ImGui::Selectable(item.name.c_str(), i == assets.selected) && i != assets.selected)
                                PostMessageW(window, changePreset, i, static_cast<LPARAM>(activeAssets));
                            if (i == assets.selected) ImGui::SetItemDefaultFocus();
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::EndDisabled();
                }
                const auto postEdit = [&](int slot, int value) {
                    PostMessageW(window, changeMaterial, static_cast<WPARAM>(value), static_cast<LPARAM>(slot));
                };
                const auto combo = [&](int slot, int value) {
                    ImGui::PushID(slot);
                    if (materialButton(value)) {
                        materialMenuAnchor = {static_cast<LONG>(ImGui::GetItemRectMin().x),
                                              static_cast<LONG>(ImGui::GetItemRectMax().y)};
                        ClientToScreen(controlWindow,&materialMenuAnchor);
                        // Enter the native menu loop only after the ImGui frame has finished.
                        PostMessageW(window,chooseMaterial,static_cast<WPARAM>(value),static_cast<LPARAM>(slot));
                    }
                    ImGui::PopID();
                };
                bool enabled = assets.preset().overrideAll;
                if (ImGui::Checkbox("Override All", &enabled))
                    postEdit(overrideSlot, enabled ? assets.preset().overrideIndex : -1);
                ImGui::SameLine();
                ImGui::BeginDisabled(!enabled);
                combo(overrideSlot,assets.preset().overrideIndex);
                ImGui::EndDisabled();
                if (lookdevTreeNode(Section::assignments, "Assignments")) {
                    ImGui::BeginDisabled(enabled);
                    if (ImGui::BeginTable("##slots",2,ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) {
                        ImGui::TableSetupColumn("Slot",ImGuiTableColumnFlags_WidthStretch,0.38f);
                        ImGui::TableSetupColumn("Material",ImGuiTableColumnFlags_WidthStretch,0.62f);
                        for (int i = 0; i < static_cast<int>(assets.preset().slots.size()); ++i) {
                            const auto& a = assets.preset().slots[i];
                            ImGui::TableNextColumn();
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(a.label.c_str());
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",a.label.c_str());
                            ImGui::TableNextColumn();
                            combo(i,a.current);
                        }
                        ImGui::EndTable();
                    }
                    ImGui::EndDisabled();
                    ImGui::TreePop();
                }
                if (ImGui::Button("Reset##Materials")) postEdit(resetSlots,-1);
                ImGui::TreePop();
            }
            const float checkboxRowIndent = ImGui::GetTreeNodeToLabelSpacing();
            const float checkboxInset = std::min(1.0f, ImGui::GetStyle().FramePadding.y);
            const auto checkboxHeader = [checkboxRowIndent, checkboxInset](Section item, const char* label, bool& enabled,
                                                                        ImGuiTreeNodeFlags flags = 0, bool available = true) {
                ImGui::PushID(label);
                const ImGuiStyle& style = ImGui::GetStyle();
                const ImVec2 rowStart = ImGui::GetCursorScreenPos();
                const bool open = lookdevTreeNode(item, "##Settings", flags | ImGuiTreeNodeFlags_AllowOverlap |
                                                 ImGuiTreeNodeFlags_CollapsingHeader);
                const float rowHeight = ImGui::GetItemRectSize().y;
                ImGui::SameLine();
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                    ImVec2(style.FramePadding.x, style.FramePadding.y - checkboxInset));
                ImGui::SetCursorScreenPos(ImVec2(rowStart.x + checkboxRowIndent,
                    rowStart.y + (rowHeight - ImGui::GetFrameHeight()) * 0.5f));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(19, 35, 54, 255));
                ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(85, 96, 111, 255));
                ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(104, 116, 132, 255));
                ImGui::BeginDisabled(!available);
                ImGui::Checkbox("##Enabled", &enabled);
                ImGui::PopStyleColor(3);
                ImGui::PopStyleVar();
                ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
                ImGui::TextUnformatted(label);
                ImGui::EndDisabled();
                ImGui::PopID();
                return open;
            };
            if (section(Section::postProcess, "Post Process")) {
                ImGui::PushItemWidth(128.0f);
                if (checkboxHeader(Section::exposure, "Exposure", exposureEnabled)) {
                    ImGui::Indent(checkboxRowIndent);
                    ImGui::BeginDisabled(!exposureEnabled);
                    const float exposureOffset = referenceCameraEV;
                    float cameraEV = exposureOffset - exposureEV;
                    if (ImGui::SliderFloat("Camera EV", &cameraEV, exposureOffset - maxExposureStops,
                                           exposureOffset - minExposureStops, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                        exposureEV = exposureOffset - cameraEV;
                    }
                    ImGui::SliderFloat("Stops", &exposureEV, minExposureStops, maxExposureStops, "%.3f",
                                       ImGuiSliderFlags_AlwaysClamp);
                    float multiplier = std::exp2(exposureEV);
                    if (ImGui::SliderFloat("Multiplier", &multiplier, std::exp2(minExposureStops),
                                           std::exp2(maxExposureStops), "%.4f",
                                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) {
                        exposureEV = std::log2(multiplier);
                    }
                    ImGui::EndDisabled();
                    ImGui::Unindent(checkboxRowIndent);
                }
                if (checkboxHeader(Section::softClip, "Soft Clip", softClip)) {
                    ImGui::Indent(checkboxRowIndent);
                    ImGui::BeginDisabled(!softClip);
                    ImGui::SliderFloat("Knee", &knee, 0.0f, 0.99f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                    ImGui::EndDisabled();
                    ImGui::Unindent(checkboxRowIndent);
                }
                ImGui::PopItemWidth();
                if (ImGui::Button("Reset")) {
                    exposureEnabled = true;
                    exposureEV = preset.initialStops();
                    knee = 0.8f;
                    softClip = defaultSoftClip;
                }
                ImGui::TreePop();
            }
            if (section(Section::pathTracing, "Path Tracing", raster)) {
                ImGui::BeginDisabled(raster);
                ImGui::Checkbox("Denoise (OIDN)", &denoiseEnabled);
                if (denoiseEnabled && !denoiseJob.valid() && !denoiseSource.expired() && denoisedImage.empty()) {
                    ImGui::TextDisabled("OIDN unavailable");
                }
                if (ImGui::Checkbox("Inter-object bounces", &interObjectBounces)) {
                    redrawView(window);
                }
                if (lookdevTreeNode(Section::subsurface, "Subsurface")) {
                    int mode = static_cast<int>(subsurface.exit);
                    if (ImGui::Combo("Exit", &mode, "Diffuse (approx.)\0Refracted (reference)\0")) {
                        subsurface.exit = static_cast<SubsurfaceExit>(mode);
                        redrawView(window);
                    }
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Diffuse reduces blotches after scattering but changes backlighting.\n"
                                          "Both modes preserve internal reflections and clear transmission.");
                    if (ImGui::Checkbox("RGB sharing", &subsurface.shareRgb)) redrawView(window);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Share one scattering path across RGB using distance MIS.");
                    if (lookdevTreeNode(Section::subsurfaceExperimental, "Experimental")) {
                        const bool diffuse = subsurface.exit == SubsurfaceExit::Diffuse;
                        ImGui::BeginDisabled(diffuse);
                        if (ImGui::Checkbox("Single scattering MIS", &subsurface.singleMis)) redrawView(window);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip(diffuse ? "Requires a refracted exit." :
                                "Sample the directional light at the first collision in closed rough meshes.");
                        if (ImGui::Checkbox("SNEE", &subsurface.snee)) redrawView(window);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip(diffuse ? "Requires a refracted exit." :
                                "Extra directional light samples for rough spheres and closed meshes.");
                        ImGui::EndDisabled();
                        ImGui::TreePop();
                    }
                    ImGui::TreePop();
                }
                if (lookdevTreeNode(Section::metal, "Metal")) {
                    int fresnel = static_cast<int>(metalFresnel);
                    if (ImGui::Combo("Fresnel", &fresnel, "Exact\0Approximate (Arnold-like)\0")) {
                        switchMetalFresnel(window, static_cast<waltzkin::MetalFresnel>(fresnel));
                    }
                    int metalMode = static_cast<int>(metalScattering);
                    if (ImGui::Combo("Multiple scattering", &metalMode, "Kulla-Conty\0Smith random walk\0Approximate (Arnold-like)\0")) {
                        metalScattering = static_cast<MetalScattering>(metalMode);
                        redrawView(window);
                    }
                    if (metalScattering == MetalScattering::Approximate && ImGui::IsItemHovered())
                        ImGui::SetTooltip("Comparison only. Non-reciprocal fit for white edge tint.");
                    bool limitWidth = metalWidthLimit;
                    if (ImGui::Checkbox("Limit GGX width (Arnold-like)", &limitWidth))
                        switchMetalWidthLimit(window, limitWidth);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Cap the broad axis of anisotropic metals at 1.\n"
                                          "Try Brushed Copper at roughness 0.9.");
                    ImGui::TreePop();
                }
                const int limits[]{16, 32, 64, 128, 256, 512, 1024, 2048, 4096};
                const char* labels[]{"16","32","64","128","256","512","1024","2048","4096"};
                const char* names[]{"Direct Diffuse spp", "Direct Specular spp",
                                    "Indirect Diffuse spp", "Indirect Specular spp", "Transmission spp", "Subsurface spp"};
                if (lookdevTreeNode(Section::sampleLimits, "Sample limits")) {
                    const char* aaLabels[]{"4", "16", "64"};
                    int aaIndex = static_cast<int>(std::find(std::begin(cameraAaOptions), std::end(cameraAaOptions),
                                                             cameraAaSamples) - std::begin(cameraAaOptions));
                    if (ImGui::Combo("Camera AA", &aaIndex, aaLabels, IM_ARRAYSIZE(aaLabels))) {
                        setCameraAa(window, cameraAaOptions[aaIndex]);
                    }
                    const int firstLimit = cameraAaSamples == 64 ? 2 : 0;
                    for (unsigned i = 0; i < sampleLimits.size(); ++i) {
                        const auto* first = std::begin(limits) + firstLimit;
                        int index = static_cast<int>(std::find(first, std::end(limits), sampleLimits[i]) - first);
                        if (ImGui::Combo(names[i], &index, labels + firstLimit, IM_ARRAYSIZE(labels) - firstLimit)) {
                            sampleLimits[i] = first[index];
                            targetSamples = *std::max_element(sampleLimits.begin(), sampleLimits.end());
                            redrawView(window);
                        }
                        if (!preview && frame == displayed.get())
                            ImGui::TextDisabled("%d / %d", frame->counts[i], sampleLimits[i]);
                    }
                    ImGui::TreePop();
                }
                ImGui::Separator();
                const bool fullFrame = !raster && !preview && frame == displayed.get();
                const int target = preview || fullFrame ? frame->targetSamples : targetSamples;
                const int done = preview || fullFrame ? frame->samples : 0;
                const bool complete = fullFrame && done >= target;
                const ImVec4 color = complete ? ImVec4(0.40f, 0.85f, 0.48f, 1.0f)
                    : preview ? ImVec4(0.45f, 0.72f, 1.0f, 1.0f)
                              : ImVec4(1.0f, 0.43f, 0.35f, 1.0f);
                const auto pos = ImGui::GetCursorScreenPos();
                const float lineHeight = ImGui::GetTextLineHeight();
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    ImVec2(pos.x + 4.0f, pos.y + lineHeight * 0.5f), 4.0f,
                    ImGui::GetColorU32(color));
                ImGui::Dummy(ImVec2(8.0f, lineHeight));
                ImGui::SameLine();
                ImGui::TextColored(color, "%s", complete ? "Complete"
                                    : preview ? "Camera preview" : "Accumulating");
                if (!preview) {
                    const float labelWidth = ImGui::CalcTextSize("0000 / 0000 spp").x;
                    const float barWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x
                        - ImGui::GetStyle().ItemSpacing.x - labelWidth);
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
                    ImGui::ProgressBar(static_cast<float>(done) / target, ImVec2(barWidth, 0.0f), "");
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ImGui::Text("%4d / %d spp", done, target);
                }
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
            if (section(Section::rasterization, "Rasterization", !raster)) {
                ImGui::BeginDisabled(!raster);
                    ImGui::BeginDisabled(!supportsReflection());
                    ImGui::Checkbox("Self Reflection (Expensive)", &expensiveReflection);
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Up to 8 mesh reflections. Indirect Fresnel: %s.\nSingle-slot metal mesh, Split-Sum, directional light, default BRDF.",
                                          rasterBelcour ? "Belcour" : "Exact");
                    ImGui::EndDisabled();
                    if (lookdevTreeNode(Section::rasterMetal, "Metal")) {
                        int fresnel = rasterBelcour ? 1 : 0;
                        if (ImGui::Combo("Fresnel", &fresnel, "Schlick\0Belcour\0")) rasterBelcour = fresnel == 1;
                        ImGui::TreePop();
                    }
                    static SpecularIblMode lastFilteredMode = SpecularIblMode::Filtered16;
                    if (filteredSpecularSampleCount() != 0) lastFilteredMode = specularIblMode;
                    constexpr const char* modes[]{"Split-Sum", "Filtered", "Precomputed"};
                    const SpecularIblMode modeValues[]{SpecularIblMode::SplitSum, lastFilteredMode, SpecularIblMode::Multilobe};
                    int mode = static_cast<int>(std::find(std::begin(modeValues), std::end(modeValues), specularIblMode)
                                                - std::begin(modeValues));
                    if (ImGui::Combo("Specular IBL", &mode, modes, IM_ARRAYSIZE(modes))) {
                        specularIblMode = modeValues[mode];
                    }
                    ImGui::Indent();
                    if (filteredSpecularSampleCount() != 0) {
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted("Samples");
                        for (const auto filteredMode : filteredSpecularModes) {
                            ImGui::SameLine();
                            const std::string label = std::to_string(filteredSpecularSampleCount(filteredMode));
                            if (ImGui::RadioButton(label.c_str(), specularIblMode == filteredMode)) {
                                specularIblMode = filteredMode;
                            }
                        }
                        ImGui::SetNextItemWidth(128.0f);
                        ImGui::SliderFloat("Mip Bias", &specularMipBias, -4.0f, 0.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
                    } else if (specularIblMode == SpecularIblMode::Multilobe) {
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted("Lobes");
                        for (const int count : indirect::specularLobeCounts) {
                            ImGui::SameLine();
                            const std::string label = std::to_string(count);
                            if (ImGui::RadioButton(label.c_str(), specularLobeCount == count)) specularLobeCount = count;
                        }
                    }
                    ImGui::Unindent();
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
            if (section(Section::debug, "Debug")) {
                const float groupIndent = checkboxRowIndent - checkboxInset;
                const float treeIndent = checkboxRowIndent + ImGui::GetStyle().ItemSpacing.x;
                const auto alignLeaf = [treeIndent] {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + treeIndent);
                };
                if (checkboxHeader(Section::diffuse, "Diffuse", diffuseEnabled, ImGuiTreeNodeFlags_DefaultOpen)) {
                    ImGui::Indent(groupIndent);
                    ImGui::BeginDisabled(!diffuseEnabled);
                    alignLeaf();
                    ImGui::CheckboxFlags("Direct##Diffuse", &lightingComponents, 1u);
                    alignLeaf();
                    ImGui::CheckboxFlags("Indirect##Diffuse", &lightingComponents, 4u);
                    ImGui::EndDisabled();
                    ImGui::Unindent(groupIndent);
                }
                if (checkboxHeader(Section::specular, "Specular", specularEnabled, ImGuiTreeNodeFlags_DefaultOpen)) {
                    const auto disclosure = [](Section item, const char* id) {
                        const bool open = lookdevTreeNode(item, id, ImGuiTreeNodeFlags_NoTreePushOnOpen |
                            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_FramePadding);
                        ImGui::SameLine();
                        return open;
                    };
                    ImGui::Indent(groupIndent);
                    ImGui::BeginDisabled(!specularEnabled);
                    const bool specularOpen = disclosure(Section::directSpecular, "##DirectSpecular");
                    ImGui::CheckboxFlags("Direct##Specular", &lightingComponents, 2u);
                    if (specularOpen) {
                        ImGui::Indent(treeIndent);
                        ImGui::BeginDisabled((lightingComponents & 2u) == 0);
                        alignLeaf();
                        ImGui::Checkbox("D (GGX Distribution)", &directDistribution);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: use D = 1.");
                        const bool fresnelOpen = disclosure(Section::fresnel, "##Fresnel");
                        ImGui::Checkbox("F (Fresnel)", &directFresnel);
                        if (fresnelOpen) {
                            ImGui::Indent(treeIndent);
                            alignLeaf();
                            ImGui::BeginDisabled(!directFresnel);
                            ImGui::Checkbox("F0 (Normal Incidence)", &directF0);
                            alignLeaf();
                            ImGui::Checkbox("F90 (Grazing Incidence)", &directF90);
                            ImGui::EndDisabled();
                            ImGui::Unindent(treeIndent);
                        }
                        const bool visibilityOpen = disclosure(Section::visibility, "##Visibility");
                        ImGui::Checkbox("V (Smith Visibility)", &directVisibility);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: use V = 1.");
                        if (visibilityOpen) {
                            ImGui::Indent(treeIndent);
                            alignLeaf();
                            ImGui::BeginDisabled(!directVisibility);
                            ImGui::Checkbox("G (Masking-Shadowing)", &directMasking);
                            alignLeaf();
                            ImGui::Checkbox("Denominator", &directVisibilityDenominator);
                            ImGui::EndDisabled();
                            ImGui::Unindent(treeIndent);
                        }
                        ImGui::EndDisabled();
                        ImGui::Unindent(treeIndent);
                    }
                    alignLeaf();
                    ImGui::CheckboxFlags("Indirect##Specular", &lightingComponents, 8u);
                    ImGui::EndDisabled();
                    ImGui::Unindent(groupIndent);
                }
                const bool coatAvailable = !raster && sceneHasCoat();
                if (checkboxHeader(Section::coat, "Coat", coatEnabled, ImGuiTreeNodeFlags_DefaultOpen, coatAvailable)) {
                    ImGui::Indent(groupIndent);
                    ImGui::BeginDisabled(!coatAvailable || !coatEnabled);
                    alignLeaf();
                    ImGui::CheckboxFlags("Direct##Coat", &lightingComponents, 1u << directCoatTerm);
                    alignLeaf();
                    ImGui::CheckboxFlags("Indirect##Coat", &lightingComponents, 1u << indirectCoatTerm);
                    ImGui::EndDisabled();
                    ImGui::Unindent(groupIndent);
                }
                ImGui::BeginDisabled(raster);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + checkboxRowIndent);
                ImGui::CheckboxFlags("Transmission", &lightingComponents, transmissionComponent);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + checkboxRowIndent);
                ImGui::CheckboxFlags("Subsurface", &lightingComponents, subsurfaceComponent);
                ImGui::EndDisabled();
                if (ImGui::Button("All")) {
                    lightingComponents = allLightingComponents;
                    diffuseEnabled = true;
                    specularEnabled = true;
                    coatEnabled = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("None")) lightingComponents = 0;
                ImGui::SameLine();
                ImGui::Text("Mask 0x%X", visibleLightingComponents());
                ImGui::TreePop();
            }
            if (section(Section::profiler, "GPU Profiler")) {
                drawProfiler(window);
                ImGui::TreePop();
            }
            if (section(Section::camera, "Camera")) {
                const auto eye = camera.eye();
                float position[]{eye.x, eye.y, eye.z};
                float angles[]{pitch * (180.0f / pi), yaw * (180.0f / pi)};
                bool poseChanged = ImGui::InputFloat3("Position (X, Y, Z)", position, "%.3f");
                poseChanged |= ImGui::InputFloat2("Rotation (Pitch, Yaw)", angles, "%.2f");
                if (poseChanged && std::isfinite(position[0]) && std::isfinite(position[1]) &&
                    std::isfinite(position[2]) && std::isfinite(angles[0]) && std::isfinite(angles[1])) {
                    setCameraPose({position[0], position[1], position[2]}, std::remainder(angles[0], 360.0f),
                                  std::remainder(angles[1], 360.0f));
                    redrawView(window);
                }
                float fov = verticalFov;
                if (ImGui::InputFloat("Vertical FOV (deg)", &fov, 0, 0, "%.2f") && std::isfinite(fov)) {
                    verticalFov = std::clamp(fov, 1.0f, 170.0f);
                    redrawView(window);
                }
                int dimensions[]{renderSize.width, renderSize.height};
                if (ImGui::InputInt2("Resolution (W, H)", dimensions)) {
                    renderSize = {std::clamp(dimensions[0], minRenderDimension, maxRenderDimension),
                                  std::clamp(dimensions[1], minRenderDimension, maxRenderDimension)};
                    redrawView(window);
                }
                if (ImGui::Button("Reset")) {
                    orbitPivot = {};
                    selectedSphere = -1;
                    setCameraPose({0, 0, 9}, 0, 180);
                    verticalFov = defaultVerticalFov;
                    renderSize = defaultRenderSize;
                    redrawView(window);
                }
                ImGui::TreePop();
            }
            ImGui::PopItemWidth();
            ImGui::End();
            ImGui::Render();
            if (!viewport.drawControls(controlsClient.right, controlsClient.bottom)) {
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
        }

        const unsigned visibleComponents = visibleLightingComponents();
        const auto& rotation = lighting.rotation;
        const bool tracedSkybox = skyboxVisible && !raster && !preview && !frame->skybox.empty();
        const float view[Viewport::viewConstantCount]{
            camera.sy, camera.cy, camera.sp, camera.cp, exposureEnabled ? std::exp2(exposureEV) : 1.0f,
            raster ? 0.0f : 1.0f, softClip ? 1.0f : 0.0f, knee,
            rotation.sy, rotation.cy, rotation.sp, rotation.cp, skyboxVisible && !tracedSkybox ? 1.0f : 0.0f,
            camera.scaleX, camera.scaleY};
        float scene[Viewport::sceneConstantCount][4]{};
        const auto* fits = raster && rasterBelcour ? rasterMetalFits(sceneSnapshot) : nullptr;
        if (raster || selectedSphere >= 0) {
            const auto& directLight = lighting.direct;
            const auto eye = camera.eye();
            scene[0][0] = eye.x;
            scene[0][1] = eye.y;
            scene[0][2] = eye.z;
            scene[0][3] = static_cast<float>(selectedSphere);
            scene[1][0] = directLight.direction.x;
            scene[1][1] = directLight.direction.y;
            scene[1][2] = directLight.direction.z;
            scene[1][3] = static_cast<float>(directSpecularDebugMask());
            scene[2][0] = directLight.illuminanceLux.x / static_cast<float>(sceneUnitLuminance);
            scene[2][1] = directLight.illuminanceLux.y / static_cast<float>(sceneUnitLuminance);
            scene[2][2] = directLight.illuminanceLux.z / static_cast<float>(sceneUnitLuminance);
            const unsigned componentMask = visibleComponents & (directLight.enabled() ? 15u : 12u);
            const bool reflectDirect = expensiveReflection && supportsReflection() && (componentMask & 8u);
            const unsigned shadowMode = shadowsEnabled && ((componentMask & 3u) || reflectDirect)
                ? (imported ? 32u : 16u) : 0u;
            scene[2][3] = static_cast<float>(componentMask | shadowMode);
            scene[Viewport::sceneConstantCount - 2][0] = static_cast<float>(spheres.size());
            if (reflectDirect && !rasterBelcour) {
                // One metal slot. Keep path tracer comparison settings out of the raster BRDF.
                auto ior = *spheres.front().material.conductor;
                if (ior.fresnel != waltzkin::MetalFresnel::Exact)
                    waltzkin::setMetalFresnel(ior, waltzkin::MetalFresnel::Exact);
                const waltzkin::Vec3 values[]{ior.n, ior.k, ior.averageFresnel};
                for (int j = 0; j < 3; ++j) {
                    auto& row = scene[Viewport::sceneConstantCount - 5 + j];
                    row[0] = values[j].x;
                    row[1] = values[j].y;
                    row[2] = values[j].z;
                }
            }
            scene[Viewport::sceneConstantCount - 1][0] = static_cast<float>(specularIblMode);
            scene[Viewport::sceneConstantCount - 1][1] = static_cast<float>(filteredSpecularSampleCount());
            scene[Viewport::sceneConstantCount - 1][2] = specularMipBias;
            scene[Viewport::sceneConstantCount - 1][3] = static_cast<float>(specularLobeCount);
            for (std::size_t i = 0; i < spheres.size(); ++i) {
                const auto& ball = spheres[i];
                auto& geometry = scene[3 + i];
                geometry[0] = ball.center.x;
                geometry[1] = ball.center.y;
                geometry[2] = ball.center.z;
                geometry[3] = ball.radius;
                auto& material = scene[3 + Viewport::maxSpheres + i];
                material[0] = ball.material.baseColor.x;
                material[1] = ball.material.baseColor.y;
                material[2] = ball.material.baseColor.z;
                material[3] = ball.material.metallic;
                scene[3 + 2 * Viewport::maxSpheres + i][0] = ball.material.roughness;
                scene[3 + 2 * Viewport::maxSpheres + i][1] = ball.material.ior;
            }
        }
        const auto& directory = buildDirectory;
        const auto capture = directory / L"viewport.bmp";
        const int accumulatedSamples = displayed ? displayed->samples : 0;
        const bool accumulating = !raster && !preview && accumulatedSamples < targetSamples;
        bool captured = false;
        static std::vector<ViewportPixel> composed;
        static unsigned shownMask = 0;
        static unsigned shownDebug = 0;
        static bool showingDenoised = false;
        static bool showingTracedSkybox = false;
        static std::vector<ViewportPixel> composedWithSkybox;
        const unsigned debug = directSpecularDebugMask();
        const bool wantsDenoised = denoiseEnabled && !raster && !preview && displayed &&
            displayed->revision == viewRevision && displayed->samples == displayed->targetSamples &&
            visibleComponents != 0;
        // A job can finish after a Debug change on the same accumulated frame.
        const unsigned relevantDebug = (visibleComponents & 2u) ? debug : 0u;
        const auto matchesDenoise = [&] {
            return denoiseSource.lock() == displayed && denoiseMask == visibleComponents &&
                   denoiseDebug == relevantDebug;
        };
        if (denoiseJob.valid() && denoiseJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            denoisedImage = denoiseJob.get();
        }
        if (!raster && (upload || shownMask != visibleComponents || shownDebug != debug)) {
            composed.resize(frame->pixels.size());

            for (std::size_t i = 0; i < composed.size(); ++i) {
                const auto& pixel = frame->pixels[i];
                waltzkin::Vec3 color{};
                if (pixel.coverage > 0.0f) {
                    for (unsigned term = 0; term < pixel.terms.size(); ++term) {
                        if ((visibleComponents & (1u << term)) == 0) continue;
                        const int count = frame == displayed.get() ? frame->counts[sampleGroup(term)] : frame->samples;
                        const auto sum = pixel.sum(1u << term, debug);
                        color.x += sum.x / count;
                        color.y += sum.y / count;
                        color.z += sum.z / count;
                    }
                }
                composed[i] = {color.x, color.y, color.z, pixel.coverage / frame->samples};
            }
            shownMask = visibleComponents;
            shownDebug = debug;
            upload = true;
        }
        if (wantsDenoised && !denoiseJob.valid() && !matchesDenoise()) {
            denoiseSource = displayed;
            denoiseMask = visibleComponents;
            denoiseDebug = relevantDebug;
            denoisedImage.clear();
            denoiseJob = std::async(std::launch::async, [directory, size = frame->size, pixels = composed]() mutable {
                if (!denoiseHdr(directory, size, pixels)) return std::vector<ViewportPixel>{};
                for (auto& pixel : pixels) {
                    if (pixel.alpha == 0.0f) pixel = {};
                }
                return pixels;
            });
        }
        const bool showDenoised = wantsDenoised && matchesDenoise() && !denoisedImage.empty();
        upload |= showDenoised != showingDenoised;
        const auto& foreground = showDenoised ? denoisedImage : composed;
        if (!raster) {
            upload |= tracedSkybox != showingTracedSkybox;
            if (upload && tracedSkybox) {
                composedWithSkybox = foreground;
                const float inverseSamples = 1.0f / frame->samples;
                for (std::size_t i = 0; i < composedWithSkybox.size(); ++i) {
                    const auto& sky = frame->skybox[i];
                    auto& pixel = composedWithSkybox[i];
                    pixel.red += sky.x * inverseSamples;
                    pixel.green += sky.y * inverseSamples;
                    pixel.blue += sky.z * inverseSamples;
                }
            }
            showingDenoised = showDenoised;
            showingTracedSkybox = tracedSkybox;
        }
        const bool automationReady = automationRequest && !automationWaitingForEnvironment &&
            (automationImagePath.empty() || !wantsDenoised || !denoiseJob.valid()) &&
            (!automationCapture || raster || (!preview &&
                static_cast<unsigned>(frame->samples) >= automationMinSamples &&
                (!wantsDenoised || !denoiseJob.valid())));
        const auto& image = tracedSkybox ? composedWithSkybox : foreground;
        const std::filesystem::path noImage;
        const auto& imagePath = wantsDenoised && denoiseJob.valid() ? noImage :
            !pendingImagePath.empty() ? pendingImagePath : automationImagePath;
        bool imageSaved = false;
        viewport.selfReflection = raster && expensiveReflection && supportsReflection() && (visibleComponents & 8u);
        const bool presented = viewport.draw(client.right, client.bottom, view,
            raster || selectedSphere >= 0 ? scene : nullptr, raster,
            renderSize, actualSize, raster ? nullptr : image.data(), frame->size, upload,
            accumulatedSamples, accumulating ? targetSamples : 0,
            automationReady && automationCapture ? &capture : nullptr, captured,
            imagePath.empty() ? nullptr : &imagePath, imageSaved, fits);
        if (automationReady && (automationImagePath.empty() || pendingImagePath.empty())) {
            if (orbitFrames && --orbitFrames && imageSaved && presented && raster) {
                advanceOrbit();
                EndPaint(window, &paint);
                redrawView(window);
                return 0;
            }
            orbitFrames = 0;
            std::ofstream reply(directory / L"control.reply");
            reply << (presented && (!viewport.benchmarkRequested || viewport.benchmarkSaved) &&
                      !(requestedRaster && uploadFailure) && (!automationCapture || captured) &&
                      (automationImagePath.empty() || imageSaved) ? "ok" : "error")
                  << " mode=" << (raster ? "raster" : "path")
                  << " environment=" << preset.id
                  << " assets=" << assets.id << " preset=" << assets.preset().id << " materials=" << (assets.preset().overrideAll ? materialLibrary[assets.preset().overrideIndex].id : "off")
                  << " slots=" << assets.preset().slots.size() << " assignments=";
            for (size_t i = 0; i < assets.preset().slots.size(); ++i) {
                const auto index = assets.preset().slots[i].current;
                reply << (i ? "," : "") << materialLibrary[index].id;
            }
            reply << " spheres=" << (imported ? 0 : spheres.size())
                  << " resolution=" << renderSize.width << 'x' << renderSize.height << " fov=" << verticalFov
                  << " camera=" << camera.eye().x << ',' << camera.eye().y << ',' << camera.eye().z
                  << " rotation=" << pitch * (180.0f / pi) << ',' << yaw * (180.0f / pi)
                  << " spp=" << (raster ? 0 : frame->samples)
                  << " mask=" << std::hex << visibleComponents << std::dec
                  << " exposure=" << exposureEV << " exposureenabled=" << exposureEnabled << " knee=" << knee
                  << " softclip=" << softClip << " selected=" << selectedSphere << " bounces=" << interObjectBounces
                  << " expensive=" << viewport.selfReflection
                  << " reflectionGrid=" << viewport.reflectionGrid().width << 'x' << viewport.reflectionGrid().height
                  << " rasterfresnel=" << (rasterBelcour ? "belcour" : "schlick")
                  << " sssexit=" << (subsurface.exit == SubsurfaceExit::Diffuse ? "diffuse" : "refracted")
                  << " ssscap=" << subsurface.useSingleMis() << " snee=" << subsurface.useSnee()
                  << " sssrgb=" << subsurface.shareRgb
                  << " metalms=" << metalScatteringIds[static_cast<int>(metalScattering)]
                  << " metalfresnel=" << (metalFresnel == waltzkin::MetalFresnel::Exact ? "exact" : "approx")
                  << " metalwidthlimit=" << metalWidthLimit
                  << " shadows=" << shadowsEnabled << " skybox=" << skyboxVisible
                  << " actualsize=" << actualSize
                  << " denoise=" << denoiseEnabled << " denoised=" << showDenoised
                  << " filteredspecular=" << (filteredSpecularSampleCount() != 0)
                  << " specularibl=" << static_cast<int>(specularIblMode)
                  << " filteredsamples=" << filteredSpecularSampleCount() << " specularmipbias=" << specularMipBias
                  << " specularlobes=" << specularLobeCount << " cameraaa=" << cameraAaSamples;
            if (captured) reply << " capture=viewport.bmp";
            if (!automationImagePath.empty() && imageSaved) reply << " image=" << automationImagePath.filename().string();
            if (!raster && frame == displayed.get()) {
                reply << " counts=" << frame->counts[0] << ',' << frame->counts[1]
                      << ',' << frame->counts[2] << ',' << frame->counts[3] << ',' << frame->counts[transmissionTerm] << ',' << frame->counts[subsurfaceTerm];
            }
            if (viewport.benchmarkRequested) {
                if (viewport.benchmarkSaved) reply << " benchmark=gpu-benchmark.csv";
                viewport.benchmarkRequested = false;
            }
            if (profilerRequest) viewport.profiler.report(reply);
            reply << '\n';
            automationRequest = false;
            automationImagePath.clear();
        }

        EndPaint(window, &paint);
        if (!pendingImagePath.empty() && !imagePath.empty()) {
            const auto path = std::exchange(pendingImagePath, std::filesystem::path{});
            if (!imageSaved) {
                const auto saveResult = L"Could not save image:\n" + path.wstring();
                MessageBoxW(controlWindow, saveResult.c_str(), L"Save Image", MB_OK | MB_ICONERROR);
            }
        }
        if (!presented) PostMessageW(window, WM_CLOSE, 0, 0);
        return 0;
    }
    case WM_CLOSE:
        if (controlWindow && IsWindowVisible(controlWindow)) {
            saveWindowPlacement(controlWindow, L"ControlsPlacement");
        }
        saveWindowPlacement(window);
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        if (controlWindow) {
            DestroyWindow(controlWindow);
            controlWindow = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

LRESULT CALLBACK controlsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ACTIVATE:
        raiseCompanion(window, reinterpret_cast<HWND>(GetWindowLongPtrW(window, GWLP_USERDATA)), wParam);
        break;
    case WM_NCCREATE: {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        break;
    }
    case WM_CLOSE:
        saveWindowPlacement(window, L"ControlsPlacement");
        ShowWindow(window, SW_HIDE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        if (const auto renderWindow = reinterpret_cast<HWND>(GetWindowLongPtrW(window, GWLP_USERDATA))) {
            InvalidateRect(renderWindow, nullptr, FALSE);
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    if (ImGui::GetCurrentContext() && ImGui::GetIO().BackendPlatformUserData) {
        const auto handled = ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
        if ((message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) ||
            (message >= WM_KEYFIRST && message <= WM_KEYLAST) ||
            message == WM_MOUSELEAVE || message == WM_SETFOCUS || message == WM_KILLFOCUS) {
            if (const auto renderWindow = reinterpret_cast<HWND>(GetWindowLongPtrW(window, GWLP_USERDATA))) {
                InvalidateRect(renderWindow, nullptr, FALSE);
            }
        }
        if (handled) return handled;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    SetProcessDPIAware();
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    wchar_t executable[32768];
    const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    if (length == 0 || length == _countof(executable)) return 1;
    buildDirectory = std::filesystem::path(executable).parent_path();
    assetsDirectory = buildDirectory.parent_path() / L"assets";
    renderCacheDirectory = buildDirectory / L"render-cache";
    if (!loadAssetSets()) {
        MessageBoxW(nullptr, L"Could not load the built-in models or materials. See README.md.",
                    L"Waltzkin", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!loadEnvironmentPresets()) {
        MessageBoxW(nullptr, L"Check lightingFile in assets/settings.json and the lighting preset file. See README.md.",
                    L"Waltzkin", MB_OK | MB_ICONERROR);
        return 1;
    }
    WNDCLASSW windowClass{};
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"WaltzkinWindow";
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    if (!RegisterClassW(&windowClass)) {
        return 1;
    }

    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"Waltzkin",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  900, 930, nullptr, nullptr, instance, nullptr);
    if (!window) {
        return 1;
    }

    windowClass.lpfnWndProc = controlsProc;
    windowClass.lpszClassName = L"WaltzkinControls";
    if (!RegisterClassW(&windowClass)) {
        DestroyWindow(window);
        return 1;
    }
    RECT renderBounds{};
    GetWindowRect(window, &renderBounds);
    MONITORINFO monitor{sizeof(MONITORINFO)};
    int controlsX = renderBounds.right + 8;
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        controlsX = std::max(monitor.rcWork.left, std::min<LONG>(controlsX, monitor.rcWork.right - 480));
    }
    controlWindow = CreateWindowExW(WS_EX_APPWINDOW, windowClass.lpszClassName, L"Waltzkin | Settings",
                                    WS_OVERLAPPEDWINDOW, controlsX, renderBounds.top,
                                    480, 650, nullptr, nullptr, instance, window);
    if (!controlWindow) {
        DestroyWindow(window);
        return 1;
    }
    AppendMenuW(GetSystemMenu(window, FALSE), MF_STRING, showControls, L"Settings\tF2");

    const auto shader = buildDirectory / L"viewport.hlsl";
    if (!viewport.initialize(window, controlWindow, shader)) {
        MessageBoxW(window, L"Could not initialize the GPU viewport.",
                    L"Waltzkin", MB_OK | MB_ICONERROR);
        DestroyWindow(window);
        return 1;
    }
    for (; activeEnvironment < environments.size(); ++activeEnvironment) {
        environments[activeEnvironment] = prepareEnvironment(activeEnvironment);
        if (environments[activeEnvironment]) break;
    }
    if (activeEnvironment == environments.size()) {
        MessageBoxW(window, L"Could not load any lighting preset. Check lightingFile in assets/settings.json.",
                    L"Waltzkin", MB_OK | MB_ICONERROR);
        DestroyWindow(window);
        viewport.shutdownUI();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return 1;
    }
    applyEnvironment(activeEnvironment);
    for (auto& section : settingsSections) loadSection(section, section.key);
    SetTimer(window, automationTimer, 100, nullptr);
    std::thread worker(renderWorker, window);
    showWindowAtPreviousPosition(controlWindow, SW_SHOWNOACTIVATE, L"ControlsPlacement");
    showWindowAtPreviousPosition(window, showCommand);
    MSG message{};
    BOOL status;
    while ((status = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    {
        std::lock_guard<std::mutex> lock(renderMutex);
        stopping = true;
        ++viewRevision;
    }
    renderRequested.notify_one();
    worker.join();
    if (denoiseJob.valid()) denoiseJob.wait();
    if (environmentPending()) pendingEnvironment.wait();
    viewport.shutdownUI();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return status == -1 ? 1 : static_cast<int>(message.wParam);
}
