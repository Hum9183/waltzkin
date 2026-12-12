#pragma once

#include "brdf.h"

#include <array>
#include <filesystem>
#include <vector>

class Environment {
public:
    bool load(const std::filesystem::path& path, const std::filesystem::path& cache, double radianceScale);
    waltzkin::Vec3 sample(waltzkin::Vec3 direction) const;
    void buildSkyboxMips();
    waltzkin::Vec3 sampleSkybox(waltzkin::Vec3 direction, float footprint) const;
    static std::array<float, 2> uv(waltzkin::Vec3 direction);
    bool hasImportanceDistribution() const { return rowCdf.back() > 0; }
    waltzkin::Vec3 sampleDirection(float u, float v, float& pdf) const;
    float directionPdf(waltzkin::Vec3 direction) const;

    const waltzkin::Vec3* data() const { return pixels.data(); }
    static constexpr int width = 4096;
    static constexpr int height = 2048;
private:
    // Each importance cell covers 4x4 texels of the radiance texture.
    static constexpr int importanceWidth = width / 4;
    static constexpr int importanceHeight = height / 4;
    void buildImportanceDistribution();
    float cellPdf(int x, int y) const;

    std::vector<waltzkin::Vec3> pixels;
    std::vector<std::vector<waltzkin::Vec3>> skyboxMips;
    std::array<double, importanceHeight + 1> rowCdf{};
    std::array<double, importanceHeight + 1> rowCosines{};
    std::vector<double> columnCdfs;
};
