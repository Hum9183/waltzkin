#include "environment.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

bool Environment::load(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    std::string line;
    bool rgbe = false;
    while (std::getline(file, line) && line != "" && line != "\r") {
        if (line == "FORMAT=32-bit_rle_rgbe" || line == "FORMAT=32-bit_rle_rgbe\r") {
            rgbe = true;
        }
    }
    if (!rgbe || !std::getline(file, line)) return false;
    std::istringstream size(line);
    std::string yAxis, xAxis;
    int rows, columns;
    if (!(size >> yAxis >> rows >> xAxis >> columns) ||
        yAxis != "-Y" || xAxis != "+X" || columns > 32767 ||
        rows <= 0 || columns < 8 || rows % height || columns % width) return false;

    std::vector<waltzkin::Vec3> image(width * height);
    std::vector<unsigned char> scanline(4 * columns);
    const int blockWidth = columns / width;
    const int blockHeight = rows / height;
    const float weight = 1.0f / (blockWidth * static_cast<float>(blockHeight));
    for (int y = 0; y < rows; ++y) {
        const int a = file.get(), b = file.get(), hi = file.get(), lo = file.get();
        if (a != 2 || b != 2 || hi < 0 || lo < 0 || hi * 256 + lo != columns) return false;
        for (int channel = 0; channel < 4; ++channel) {
            auto* data = scanline.data() + channel * columns;
            for (int x = 0; x < columns;) {
                const int code = file.get();
                const int count = code > 128 ? code - 128 : code;
                if (count <= 0 || count > columns - x) return false;
                if (code > 128) {
                    const int value = file.get();
                    if (value < 0) return false;
                    std::fill_n(data + x, count, static_cast<unsigned char>(value));
                } else if (!file.read(reinterpret_cast<char*>(data + x), count)) {
                    return false;
                }
                x += count;
            }
        }
        for (int x = 0; x < columns; ++x) {
            const int exponent = scanline[3 * columns + x];
            if (exponent == 0) continue;
            const float scale = std::ldexp(weight, exponent - 136);
            auto& pixel = image[(y / blockHeight) * width + x / blockWidth];
            pixel.x += scanline[x] * scale;
            pixel.y += scanline[columns + x] * scale;
            pixel.z += scanline[2 * columns + x] * scale;
        }
    }
    pixels.swap(image);
    return true;
}

waltzkin::Vec3 Environment::sample(waltzkin::Vec3 direction) const
{
    constexpr float pi = 3.14159265358979323846f;
    const float u = 0.5f + std::atan2(direction.x, direction.z) / (2.0f * pi);
    const float v = std::acos(std::clamp(direction.y, -1.0f, 1.0f)) / pi;
    const float x = u * width - 0.5f;
    const float y = std::clamp(v * height - 0.5f, 0.0f, float(height - 1));
    const int left = static_cast<int>(std::floor(x));
    const int top = static_cast<int>(y);
    const int x0 = (left + width) % width;
    const int x1 = (x0 + 1) % width;
    const int bottom = std::min(top + 1, height - 1);
    const float tx = x - left;
    const float ty = y - top;
    const auto a = pixels[top * width + x0];
    const auto b = pixels[top * width + x1];
    const auto c = pixels[bottom * width + x0];
    const auto d = pixels[bottom * width + x1];
    const auto interpolate = [tx, ty](float a, float b, float c, float d) {
        const float upper = a + tx * (b - a);
        const float lower = c + tx * (d - c);
        return upper + ty * (lower - upper);
    };
    return {interpolate(a.x, b.x, c.x, d.x),
            interpolate(a.y, b.y, c.y, d.y),
            interpolate(a.z, b.z, c.z, d.z)};
}
