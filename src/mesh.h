#pragma once
#include "brdf.h"
#include <filesystem>
#include <memory>

namespace waltzkin {
class Mesh {
public:
    static std::shared_ptr<const Mesh> load(const std::filesystem::path& file, Vec3 center, float radius);
    bool intersect(Vec3 origin, Vec3 direction, float& distance, Vec3& normal, unsigned* slot = nullptr,
                   Vec3* shading = nullptr, unsigned* triangleId = nullptr) const;
    const std::vector<std::string>& slots() const { return names; }
    struct RasterVertex { Vec3 position, normal, geometric; unsigned slot; };
    struct SharedVertex { Vec3 position, normal; unsigned slot; };
    struct IndexedGeometry {
        std::vector<SharedVertex> vertices;
        std::vector<unsigned> indices;
        std::vector<Vec3> faces;
        void clusterTriangles();
    };
    void appendIndexed(IndexedGeometry& out, unsigned firstSlot) const;
    void appendRasterVertices(std::vector<RasterVertex>& vertices, unsigned firstSlot) const;
    size_t triangleCount() const { return triangles.size(); }
    // Preorder nodes address triangles in appendIndexed order.
    struct Node {
        Vec3 low, high;
        unsigned start, count, right;
    };
    const std::vector<Node>& hierarchy() const { return nodes; }
private:
    struct Triangle { Vec3 a, b, c, normal; unsigned slot; Vec3 normals[3]{}; };
    std::vector<std::string> names;
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
    unsigned build(unsigned start, unsigned count);
};
}
