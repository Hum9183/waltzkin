#pragma once

#include "brdf.h"

#include <filesystem>
#include <vector>

class Environment {
public:
    bool load(const std::filesystem::path& path);
    waltzkin::Vec3 sample(waltzkin::Vec3 direction) const;

    const waltzkin::Vec3* data() const { return pixels.data(); }
    static constexpr int width = 4096;
    static constexpr int height = 2048;
private:
    std::vector<waltzkin::Vec3> pixels;
};
