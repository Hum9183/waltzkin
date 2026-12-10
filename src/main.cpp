#define NOMINMAX
#include <windows.h>
#include <windowsx.h>

#include "brdf.h"
#include "environment.h"
#include "viewport.h"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <string>
#include <utility>
#include <vector>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <fstream>
#include <sstream>

namespace {

constexpr wchar_t settingsKey[] = L"Software\\waltzkin";

void saveWindowPlacement(HWND window)
{
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (GetWindowPlacement(window, &placement)) {
        RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, L"WindowPlacement",
                        REG_BINARY, &placement, sizeof(placement));
    }
}

void showWindowAtPreviousPosition(HWND window, int showCommand)
{
    WINDOWPLACEMENT placement{};
    DWORD size = sizeof(placement);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, L"WindowPlacement",
                     RRF_RT_REG_BINARY, nullptr, &placement, &size) == ERROR_SUCCESS &&
        size == sizeof(placement) && placement.length == sizeof(placement)) {
        placement.showCmd = placement.showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        if (SetWindowPlacement(window, &placement)) return;
    }
    ShowWindow(window, showCommand);
}

Environment environment;
Viewport viewport;
constexpr float referenceExposureEV = -3.735f;
constexpr float pi = 3.14159265358979323846f;

bool softClip = true;
float exposureEV = referenceExposureEV;
float knee = 0.8f;

float dot(waltzkin::Vec3 a, waltzkin::Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

waltzkin::Vec3 cross(waltzkin::Vec3 a, waltzkin::Vec3 b)
{
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}

float random01(std::uint32_t& state)
{
    state = state * 747796405u + 2891336453u;
    const auto word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
    return ((word ^ (word >> 22)) >> 8) * (1.0f / 16777216.0f);
}

float yaw = 0, pitch = 0, distanceToSphere = 5.5f;
enum class Drag { none, orbit, pan, dolly };
Drag drag = Drag::none;
bool preview = false;
float panX = 0.0f, panY = 0.0f;
POINT lastMouse{};
std::atomic<unsigned> viewRevision{0};

struct Camera {
    float sy, cy, sp, cp;
    float distance, offsetX, offsetY;
    waltzkin::Vec3 rotate(float x, float y, float z) const
    {
        return {cy*x + sy*(cp*z-sp*y), cp*y+sp*z, -sy*x + cy*(cp*z-sp*y)};
    }
};

void redrawView(HWND window)
{
    ++viewRevision;
    InvalidateRect(window, nullptr, FALSE);
}

struct Sphere {
    waltzkin::Vec3 center;
    float radius;
    waltzkin::Material material;
};

constexpr auto spheres = [] {
    constexpr float roughnessByRow[]{0.10f, 0.50f, 0.80f};
    constexpr float baseColorByColumn[]{0.85f, 0.18f, 0.02f, 0.95f};
    constexpr float spacing = 1.65f;
    std::array<Sphere, 12> grid{};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
            const float baseColor = baseColorByColumn[column];
            grid[row * 4 + column] = {
                {(column - 1.5f) * spacing, (1 - row) * spacing, 0.0f},
                0.72f,
                {{baseColor, baseColor, baseColor}, column == 3 ? 1.0f : 0.0f,
                 roughnessByRow[row]}
            };
        }
    }
    return grid;
}();

const Sphere* intersectScene(waltzkin::Vec3 origin, waltzkin::Vec3 ray,
                             waltzkin::Vec3& normal, waltzkin::Vec3& position)
{
    const Sphere* closest = nullptr;
    float closestDistance = std::numeric_limits<float>::infinity();
    for (const Sphere& sphere : spheres) {
        const waltzkin::Vec3 offset{origin.x - sphere.center.x, origin.y - sphere.center.y,
                                   origin.z - sphere.center.z};
        const float b = dot(offset, ray);
        const float discriminant = b*b - (dot(offset, offset) - sphere.radius*sphere.radius);
        if (discriminant < 0.0f) continue;
        const float root = std::sqrt(discriminant);
        const float entry = -b - root;
        const float t = entry > 0.0f ? entry : -b + root;
        if (t <= 0.0f || t >= closestDistance) continue;
        closest = &sphere;
        closestDistance = t;
        normal = {(offset.x + t*ray.x) / sphere.radius,
                  (offset.y + t*ray.y) / sphere.radius,
                  (offset.z + t*ray.z) / sphere.radius};
        position = {origin.x + t*ray.x, origin.y + t*ray.y, origin.z + t*ray.z};
        if (dot(normal, ray) > 0.0f) normal = {-normal.x, -normal.y, -normal.z};
    }
    return closest;
}

const Sphere* primaryHit(int x, int y, int imageSize, const Camera& camera,
                         waltzkin::Vec3& normal, waltzkin::Vec3& wo, waltzkin::Vec3& position)
{
    const float dx = 2.0f * (x + 0.5f) / imageSize - 1.0f;
    const float dy = 1.0f - 2.0f * (y + 0.5f) / imageSize;
    const float invLength = 1.0f / std::sqrt(dx * dx + dy * dy + 1.0f);
    const auto ray = camera.rotate(dx * invLength, dy * invLength, invLength);
    wo = {-ray.x, -ray.y, -ray.z};
    const auto origin = camera.rotate(camera.offsetX, camera.offsetY, -camera.distance);

    return intersectScene(origin, ray, normal, position);
}

struct SunLight {
    waltzkin::Vec3 direction{}, tangent{}, bitangent{};
    waltzkin::Vec3 illuminanceLux{};
    static constexpr float angularRadius = 0.265f * pi / 180.0f;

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

SunLight sun;

waltzkin::Vec3 traceSurface(waltzkin::Vec3 position, waltzkin::Vec3 normal, waltzkin::Vec3 wo,
                        const waltzkin::Material& material, bool specular, int depth, std::uint32_t& rng)
{

    // Sample a mixture of cosine-weighted diffuse and GGX half vectors.
    const auto axis = std::abs(normal.y) < 0.99f
    ? waltzkin::Vec3{0, 1, 0} : waltzkin::Vec3{1, 0, 0};
    auto tangent = cross(axis, normal);
    const float invLength = 1.0f / std::sqrt(dot(tangent, tangent));
    tangent = {tangent.x * invLength, tangent.y * invLength, tangent.z * invLength};
    const auto bitangent = cross(normal, tangent);
    const float alpha = material.roughness * material.roughness;
    const float alphaSquared = alpha * alpha;
    waltzkin::Vec3 color{};
    const float u = random01(rng);
    const float phi = 2.0f * pi * random01(rng);
    // Sample the sun explicitly. Uniform projected-disk sampling gives
    // L / pdf = perpendicular illuminance / cos(angle from the sun axis).
    const float sunU = random01(rng);
    const float sunV = random01(rng);
    float axialCosine;
    const auto sunDirection = sun.sample(sunU, sunV, axialCosine);
    // Offset toward the outgoing hemisphere to avoid hitting the origin surface.
    constexpr float offset = 0.0001f;
    const waltzkin::Vec3 origin{position.x + offset * normal.x,
                                position.y + offset * normal.y,
                                position.z + offset * normal.z};
    waltzkin::Vec3 blockerNormal{}, blockerPosition{};
    const float sunCosine = dot(normal, sunDirection);
    if (sunCosine > 0.0f && !intersectScene(origin, sunDirection, blockerNormal, blockerPosition)) {
        const auto brdf = waltzkin::evaluateBrdf(material, normal, sunDirection, wo);
        // L1000 HDRI stores 1000 cd/m^2 as 1. Apply the same scale to lux.
        const float weight = sunCosine / (1000.0f * axialCosine);
        color.x += brdf.x * sun.illuminanceLux.x * weight;
        color.y += brdf.y * sun.illuminanceLux.y * weight;
        color.z += brdf.z * sun.illuminanceLux.z * weight;
    }
    if (depth == 0) return color;
    const float z = specular ? std::sqrt((1.0f-u)/(1.0f+(alphaSquared-1.0f)*u))
                             : std::sqrt(1.0f-u);
    const float r = std::sqrt(std::max(0.0f, 1.0f-z*z));
    const float localX = r * std::cos(phi), localY = r * std::sin(phi);
    waltzkin::Vec3 wi{
        tangent.x*localX + bitangent.x*localY + normal.x*z,
        tangent.y*localX + bitangent.y*localY + normal.y*z,
        tangent.z*localX + bitangent.z*localY + normal.z*z
    };
    if (specular) {
        const float twiceDot = 2.0f * dot(wo, wi);
        if (twiceDot <= 0.0f) return color;
        wi = {twiceDot*wi.x-wo.x, twiceDot*wi.y-wo.y, twiceDot*wi.z-wo.z};
    }
    const float cosine = dot(normal, wi);
    if (cosine <= 0.0f) return color;

    const waltzkin::Vec3 sum{wi.x+wo.x, wi.y+wo.y, wi.z+wo.z};
    const float length = std::sqrt(dot(sum, sum));
    const float nDotH = std::clamp(dot(normal, sum) / length, 0.0f, 1.0f);
    const float h2 = nDotH * nDotH;
    const float d = (1.0f-h2) + alphaSquared*h2;
    const float ggxPdf = (alphaSquared / (pi*d*d)) * nDotH / (2.0f*length);
    const float pdf = 0.5f * (cosine/pi + ggxPdf);

    waltzkin::Vec3 nextNormal{}, nextPosition{};
    const Sphere* hit = intersectScene(origin, wi, nextNormal, nextPosition);
    const auto radiance = hit
        ? traceSurface(nextPosition, nextNormal, {-wi.x, -wi.y, -wi.z},
                       hit->material, random01(rng) < 0.5f, depth - 1, rng)
        : environment.sample(wi);
    const auto brdf = waltzkin::evaluateBrdf(material, normal, wi, wo);
    const float weight = cosine / pdf;
    color.x += brdf.x * radiance.x * weight;
    color.y += brdf.y * radiance.y * weight;
    color.z += brdf.z * radiance.z * weight;
    return color;
}

waltzkin::Vec3 sampleSurface(waltzkin::Vec3 position, waltzkin::Vec3 normal,
                            waltzkin::Vec3 wo, const waltzkin::Material& material,
                            int firstSample, int sampleCount, std::uint32_t& rng)
{
    constexpr int maxBounces = 8;
    waltzkin::Vec3 sum{};
    for (int sample = 0; sample < sampleCount; ++sample) {
        const auto color = traceSurface(position, normal, wo, material,
                                        (firstSample + sample) % 2 == 0, maxBounces, rng);
        sum.x += color.x;
        sum.y += color.y;
        sum.z += color.z;
    }
    return sum;
}

constexpr UINT frameReady = WM_APP + 1;

struct RenderJob {
    Camera camera{};
    int size = 0;
    int samples = 0;
    unsigned revision = 0;
};

struct Frame {
    int size = 0;
    unsigned revision = 0;
    int samples = 0;
    int targetSamples = 0;
    std::vector<ViewportPixel> pixels;
};

std::mutex renderMutex;
std::condition_variable renderRequested;
RenderJob nextJob;
bool pendingJob = false;
bool stopping = false;
Frame completedFrame;

void renderWorker(HWND window)
{
    for (;;) {
        RenderJob job;
        {
            std::unique_lock<std::mutex> lock(renderMutex);
            renderRequested.wait(lock, [] { return pendingJob || stopping; });
            if (stopping) return;
            job = nextJob;
            pendingJob = false;
        }

        const auto pixelCount = static_cast<std::size_t>(job.size) * job.size;
        struct SurfacePixel {
            std::size_t index;
            waltzkin::Vec3 normal, wo, position;
            waltzkin::Vec3 sum;
            std::uint32_t randomState;
            const Sphere* sphere;
        };
        std::vector<SurfacePixel> surfaces;
        const std::vector<ViewportPixel> transparent(pixelCount);
        for (int y = 0; y < job.size && viewRevision == job.revision; ++y) {
            for (int x = 0; x < job.size; ++x) {
                const auto index = static_cast<std::size_t>(y) * job.size + x;
                waltzkin::Vec3 normal{}, wo{}, position{};
                if (const Sphere* sphere = primaryHit(x, y, job.size, job.camera, normal, wo, position)) {
                    surfaces.push_back({index, normal, wo, position, {}, static_cast<std::uint32_t>(index), sphere});
                }
            }
        }

        // Publish each completed pass. Start with both BRDF sampling lobes.
        for (int done = 0; done < job.samples && viewRevision == job.revision;) {
            const int batch = job.samples <= 8 ? job.samples : std::min(std::max(2, done), 16);
            const int total = done + batch;
            Frame frame{job.size, job.revision, total, job.samples, transparent};
            const float inverseTotal = 1.0f / total;
            for (auto& pixel : surfaces) {
                if (viewRevision != job.revision) break;
                const auto batchSum = sampleSurface(pixel.position, pixel.normal, pixel.wo, pixel.sphere->material, done, batch, pixel.randomState);
                pixel.sum.x += batchSum.x;
                pixel.sum.y += batchSum.y;
                pixel.sum.z += batchSum.z;
                frame.pixels[pixel.index] = {pixel.sum.x * inverseTotal, pixel.sum.y * inverseTotal,
                                             pixel.sum.z * inverseTotal, 1.0f};
            }

            std::lock_guard<std::mutex> lock(renderMutex);
            if (viewRevision != job.revision || stopping) break;
            completedFrame = std::move(frame);
            PostMessageW(window, frameReady, 0, 0);
            done = total;
        }
    }
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    const bool mouseMessage = message >= WM_MOUSEFIRST && message <= WM_MOUSELAST;
    const bool cameraPress = (message == WM_LBUTTONDOWN || message == WM_MBUTTONDOWN ||
                              message == WM_RBUTTONDOWN) && (GetKeyState(VK_MENU) & 0x8000);
    // A camera gesture owns its mouse capture until its matching button is released.
    const bool cameraMouse = mouseMessage && (drag != Drag::none || cameraPress);
    if (ImGui::GetCurrentContext() && !cameraMouse) {
        const LRESULT handled = ImGui_ImplWin32_WndProcHandler(window, message, wParam, lParam);
        const bool keyboard = message >= WM_KEYFIRST && message <= WM_KEYLAST;
        if (mouseMessage || keyboard) InvalidateRect(window, nullptr, FALSE);
        if (handled) return handled;
        const auto& io = ImGui::GetIO();
        if ((mouseMessage && drag == Drag::none && io.WantCaptureMouse) ||
            (keyboard && io.WantCaptureKeyboard)) return 0;
    }
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_RBUTTONDOWN:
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
                const float scale = 2.0f * distanceToSphere /
                    std::max(1L, std::min(client.right, client.bottom));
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
        if (wParam == 'H' && (lParam & (1L << 30)) == 0) {
            softClip = !softClip;
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        return DefWindowProcW(window, message, wParam, lParam);
    case frameReady:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_SIZE:
        redrawView(window);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);

        // A 32-bit Windows bitmap stores each pixel as blue, green, red, unused.
        RECT client{};
        GetClientRect(window, &client);
        const int side = client.right < client.bottom ? client.right : client.bottom;
        if (side <= 0) {
            EndPaint(window, &paint);
            return 0;
        }
        static Frame displayed;
        static int requestedSize = 0;
        static unsigned requestedRevision = 0;
        const int resolution = preview ? std::min(side, 128) : side;
        const unsigned revision = viewRevision.load();
        const Camera camera{std::sin(yaw), std::cos(yaw), std::sin(pitch),
                            std::cos(pitch), distanceToSphere, panX, panY};
        bool upload = false;
        {
            std::lock_guard<std::mutex> lock(renderMutex);
            if (completedFrame.size != 0) {
                Frame ready = std::exchange(completedFrame, {});
                if (ready.revision == revision) {
                    displayed = std::move(ready);
                    upload = true;
                }
            }
            if (requestedSize != resolution || requestedRevision != revision) {
                nextJob = {camera, resolution, preview ? 2 : 256, revision};
                pendingJob = true;
                requestedSize = resolution;
                requestedRevision = revision;
                renderRequested.notify_one();
            }
        }

        if (displayed.size != 0 && displayed.revision == revision) {
            const auto title = L"waltzkin | " + std::to_wstring(displayed.samples) +
                L" / " + std::to_wstring(displayed.targetSamples) + (softClip ? L" spp | Soft Clip" : L" spp | Hard Clip");
            SetWindowTextW(window, title.c_str());
        }
        // Trace a small frame immediately for this camera. The worker replaces it
        // with a sharper frame for the same revision as soon as one is available.
        static Frame immediate;
        const Frame* frame = &displayed;
        if (displayed.size == 0 || displayed.revision != revision) {
            if (immediate.size == 0 || immediate.revision != revision) {
                const int size = std::min(side, 64);
                constexpr int samples = 2;
                immediate = {size, revision, samples, samples,
                             std::vector<ViewportPixel>(static_cast<std::size_t>(size) * size)};
                for (int y = 0; y < size; ++y) {
                    for (int x = 0; x < size; ++x) {
                        auto index = static_cast<std::uint32_t>(y * size + x);
                        waltzkin::Vec3 normal{}, wo{}, position{};
                        if (const Sphere* sphere = primaryHit(x, y, size, camera, normal, wo, position)) {
                            auto rng = index;
                            const auto sum = sampleSurface(position, normal, wo, sphere->material, 0, samples, rng);
                            immediate.pixels[index] = {sum.x / samples, sum.y / samples, sum.z / samples, 1.0f};
                        }
                    }
                }
                upload = true;
            }
            frame = &immediate;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_Once);
        ImGui::SetNextWindowSize(ImVec2(300, 0), ImGuiCond_Once);
        if (ImGui::Begin("LookDev")) {
            ImGui::SliderFloat("Exposure (EV)", &exposureEV, -10.0f, 3.0f, "%.3f",
                               ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox("Soft Clip", &softClip);
            ImGui::BeginDisabled(!softClip);
            ImGui::SliderFloat("Knee", &knee, 0.0f, 0.99f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            if (ImGui::Button("Reset display")) {
                exposureEV = referenceExposureEV;
                knee = 0.8f;
                softClip = true;
            }
            ImGui::Text("%d / %d spp", frame->samples, preview ? 2 : 256);
        }
        ImGui::End();
        ImGui::Render();

        const float view[8]{camera.sy, camera.cy, camera.sp, camera.cp, std::exp2(exposureEV),
                            1.0f, softClip ? 1.0f : 0.0f, knee};
        const bool presented = viewport.draw(client.right, client.bottom, view,
            frame->pixels.data(), frame->size, upload);

        EndPaint(window, &paint);
        if (!presented) PostMessageW(window, WM_CLOSE, 0, 0);
        return 0;
    }
    case WM_CLOSE:
        saveWindowPlacement(window);
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    SetProcessDPIAware();
    wchar_t executable[32768];
    const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    if (length == 0 || length == _countof(executable) ||
        !environment.load(std::filesystem::path(executable).parent_path().parent_path() /
            L"assets/truehdri/TrueHDRI_EitaiBridge_20190111_1215_L1000_Clipped_sRGB.hdr")) {
        MessageBoxW(nullptr, L"Could not load the TrueHDRI environment in assets/truehdri.",
                    L"waltzkin", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!sun.load(std::filesystem::path(executable).parent_path().parent_path() /
                  L"assets/truehdri/TrueHDRI_EitaiBridge_20190111_1215_LightData.csv")) {
        MessageBoxW(nullptr, L"Could not load the TrueHDRI sunlight CSV in assets/truehdri.",
                    L"waltzkin", MB_OK | MB_ICONERROR);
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

    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"waltzkin",
                                  WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                  900, 930, nullptr, nullptr, instance, nullptr);
    if (!window) {
        return 1;
    }

    if (!viewport.initialize(window, environment)) {
        MessageBoxW(window, L"Could not initialize the GPU viewport.",
                    L"waltzkin", MB_OK | MB_ICONERROR);
        DestroyWindow(window);
        return 1;
    }
    std::thread worker(renderWorker, window);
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
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return status == -1 ? 1 : static_cast<int>(message.wParam);
}
