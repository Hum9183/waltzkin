#define NOMINMAX
#include "environment.h"
#include "render_cache.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

namespace {
constexpr double pi = 3.14159265358979323846;

int sampleInterval(const double* cdf, int count, float sample, double& fraction)
{
    const double total = cdf[count];
    const double target = std::min(total * sample, std::nextafter(total, 0.0));
    const int index = static_cast<int>(std::upper_bound(cdf, cdf + count, target) - cdf) - 1;
    fraction = (target - cdf[index]) / (cdf[index + 1] - cdf[index]);
    return index;
}
}

bool Environment::load(const std::filesystem::path& path, const std::filesystem::path& cache, double radianceScale)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    std::vector<waltzkin::Vec3> image(width * height);
    if (renderCache::read(cache, [&](auto& cached) { return renderCache::readValues(cached, image); })) {
        pixels.swap(image);
        buildImportanceDistribution();
        return true;
    }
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
        rows <= 0 || columns < 8 || columns % 2 != 0 || rows != columns / 2) return false;

    std::fill(image.begin(), image.end(), waltzkin::Vec3{});
    std::vector<unsigned char> scanline(4 * columns);
    const auto bounds = [](int input, int output, int index) {
        if (input >= output) return std::pair{index * output / input, index * output / input + 1};
        return std::pair{(index * output + input - 1) / input, ((index + 1) * output + input - 1) / input};
    };
    const auto sourceCount = [](int input, int output, int index) {
        return input < output ? 1 : ((index + 1) * input + output - 1) / output
                                  - (index * input + output - 1) / output;
    };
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
        const auto [top, bottom] = bounds(rows, height, y);
        const float rowWeight = 1.0f / sourceCount(rows, height, top);
        for (int x = 0; x < columns; ++x) {
            const int exponent = scanline[3 * columns + x];
            if (exponent == 0) continue;
            const auto [left, right] = bounds(columns, width, x);
            const float scale = std::ldexp(rowWeight / sourceCount(columns, width, left), exponent - 136);
            for (int row = top; row < bottom; ++row) {
                for (int column = left; column < right; ++column) {
                    auto& pixel = image[row * width + column];
                    pixel.x += scanline[x] * scale;
                    pixel.y += scanline[columns + x] * scale;
                    pixel.z += scanline[2 * columns + x] * scale;
                }
            }
        }
    }
    if (radianceScale != 1.0) {
        for (auto& pixel : image) {
            pixel = {static_cast<float>(pixel.x * radianceScale),
                     static_cast<float>(pixel.y * radianceScale),
                     static_cast<float>(pixel.z * radianceScale)};
            if (!std::isfinite(pixel.x) || !std::isfinite(pixel.y) || !std::isfinite(pixel.z)) return false;
        }
    }
    renderCache::write(cache, [&](auto& cached) { return renderCache::writeValues(cached, image); });
    pixels.swap(image);
    buildImportanceDistribution();
    return true;
}

void Environment::buildImportanceDistribution()
{
    constexpr int scale = width / importanceWidth;
    columnCdfs.resize(importanceHeight * (importanceWidth + 1));
    for (int y = 0; y <= importanceHeight; ++y) {
        rowCosines[y] = std::cos(pi * y / importanceHeight);
    }
    for (int y = 0; y < importanceHeight; ++y) {
        auto* columns = columnCdfs.data() + y * (importanceWidth + 1);
        for (int x = 0; x < importanceWidth; ++x) {
            double weight = 0;
            for (int dy = 0; dy < scale; ++dy) {
                for (int dx = 0; dx < scale; ++dx) {
                    const auto pixel = pixels[(y * scale + dy) * width + x * scale + dx];
                    weight += 0.2126 * pixel.x + 0.7152 * pixel.y + 0.0722 * pixel.z;
                }
            }
            columns[x + 1] = columns[x] + weight;
        }
        const double rowArea = rowCosines[y] - rowCosines[y + 1];
        rowCdf[y + 1] = rowCdf[y] + columns[importanceWidth] * rowArea;
    }
}

float Environment::cellPdf(int x, int y) const
{
    const auto* columns = columnCdfs.data() + y * (importanceWidth + 1);
    const double mass = columns[x + 1] - columns[x];
    // Latitude band area appears in both the cell probability and its solid angle.
    return static_cast<float>(mass * (importanceWidth / (2.0 * pi)) / rowCdf.back());
}

waltzkin::Vec3 Environment::sampleDirection(float u, float v, float& pdf) const
{
    double rowFraction, columnFraction;
    const int y = sampleInterval(rowCdf.data(), importanceHeight, v, rowFraction);
    const auto* columns = columnCdfs.data() + y * (importanceWidth + 1);
    const int x = sampleInterval(columns, importanceWidth, u, columnFraction);
    const double longitude = 2.0 * pi * ((x + columnFraction) / importanceWidth - 0.5);
    const double vertical = rowCosines[y] + rowFraction * (rowCosines[y + 1] - rowCosines[y]);
    const double radius = std::sqrt(std::max(0.0, 1.0 - vertical * vertical));
    pdf = cellPdf(x, y);
    return {static_cast<float>(radius * std::sin(longitude)), static_cast<float>(vertical),
            static_cast<float>(radius * std::cos(longitude))};
}

float Environment::directionPdf(waltzkin::Vec3 direction) const
{
    const double u = 0.5 + std::atan2(direction.x, direction.z) / (2.0 * pi);
    const double v = std::acos(std::clamp(direction.y, -1.0f, 1.0f)) / pi;
    const int x = static_cast<int>(u * importanceWidth) % importanceWidth;
    const int y = std::min(static_cast<int>(v * importanceHeight), importanceHeight - 1);
    return cellPdf(x, y);
}

waltzkin::Vec3 Environment::sample(waltzkin::Vec3 direction) const
{
    constexpr float piFloat = static_cast<float>(pi);
    const float u = 0.5f + std::atan2(direction.x, direction.z) / (2.0f * piFloat);
    const float v = std::acos(std::clamp(direction.y, -1.0f, 1.0f)) / piFloat;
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
