#pragma once
#include "brdf.h"
#include <filesystem>
#include <memory>

namespace waltzkin {
class Mesh {
public:
    static std::shared_ptr<const Mesh> load(const std::filesystem::path& file, Vec3 center, float radius);
    bool intersect(Vec3 origin, Vec3 direction, float& distance, Vec3& normal, unsigned* slot = nullptr) const;
    const std::vector<std::string>& slots() const { return names; }
    size_t triangleCount() const { return triangles.size(); }
private:
    struct Triangle { Vec3 a, b, c, normal; unsigned slot; };
    struct Node {
        Vec3 low, high;
        unsigned start, count, right;
    };
    std::vector<std::string> names;
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
    unsigned build(unsigned start, unsigned count);
};
}
