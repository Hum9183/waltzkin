#include "../src/mesh.h"
#include <iostream>
#include <cmath>
#include <fstream>

bool matches(const waltzkin::Mesh::IndexedGeometry& data, const std::vector<waltzkin::Mesh::RasterVertex>& corners)
{
    auto same = [](waltzkin::Vec3 a, waltzkin::Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    if (data.indices.size() != corners.size() || data.faces.size() * 3 != corners.size()) return false;
    for (size_t i = 0; i < corners.size(); ++i) {
        if (data.indices[i] >= data.vertices.size()) return false;
        const auto& v = data.vertices[data.indices[i]];
        if (!same(v.position, corners[i].position) || !same(v.normal, corners[i].normal) ||
            !same(data.faces[i / 3], corners[i].geometric) || v.slot != corners[i].slot) return false;
    }
    return true;
}

int main()
{
    using namespace waltzkin;
    // Cross a window boundary and verify the triangle permutation including winding and face IDs.
    Mesh::IndexedGeometry trial;
    trial.vertices.resize(512);
    for (unsigned i = 0; i < 515; ++i) {
        unsigned a = i * 37 % 512;
        trial.indices.insert(trial.indices.end(), {a, (a+1)%512, (a+2)%512});
        trial.faces.push_back({float(i), 0, 0});
    }
    const auto original = trial.indices;
    trial.clusterTriangles();
    if (trial.indices == original) return 23;
    std::vector<bool> seenFaces(trial.faces.size());
    for (size_t i = 0; i < trial.faces.size(); ++i) {
        auto id = static_cast<size_t>(trial.faces[i].x);
        if (id >= seenFaces.size() || seenFaces[id] || id / 256 != i / 256) return 24;
        seenFaces[id] = true;
        for (size_t j = 0; j < 3; ++j)
            if (trial.indices[3*i+j] != original[3*id+j]) return 25;
    }
    const std::filesystem::path root = "assimp-6.0.4/test/models";
    for (auto file : {"FBX/box.fbx", "OBJ/box.obj", "glTF2/BoxTextured-glTF/BoxTextured.gltf",
                      "glTF2/BoxTextured-glTF-Binary/BoxTextured.glb", "PLY/cube.ply"}) {
        auto mesh = Mesh::load(root / file, {1,2,3}, 1);
        std::cout << file << " triangles " << (mesh ? mesh->triangleCount() : 0) << '\n';
        if (!mesh || mesh->triangleCount()<4) return 1;
        std::vector<Mesh::RasterVertex> vertices;
        mesh->appendRasterVertices(vertices, 7);
        Mesh::IndexedGeometry data;
        mesh->appendIndexed(data, 7);
        if (!matches(data, vertices)) return 20;
        if (vertices.size() != mesh->triangleCount() * 3) return 7;
        for (size_t i = 0; i < vertices.size(); i += 3) {
            const auto& a = vertices[i];
            if (a.slot < 7 || a.slot >= 7 + mesh->slots().size()) return 8;
            for (size_t j = i; j < i + 3; ++j) {
                const auto& v = vertices[j];
                if (v.slot != a.slot || v.geometric.x != a.geometric.x || v.geometric.y != a.geometric.y ||
                    v.geometric.z != a.geometric.z) return 9;
                const auto p = v.position;
                if ((p.x-1)*(p.x-1) + (p.y-2)*(p.y-2) + (p.z-3)*(p.z-3) > 1.00001f) return 10;
            }
        }
        Vec3 normal{};
        float t = 10;
        if (!mesh->intersect({1.01f,2.02f,6},{0,0,-1},t,normal) || t<2 || t>=3 || normal.z<=0) return 2;
        t = 10;
        if (!mesh->intersect({1.01f,2.02f,3},{0,0,-1},t,normal) || t<=0 || t>1 || normal.z<=0) return 3;
        t = 10;
        if (mesh->intersect({3,2,6},{0,0,-1},t,normal)) return 4;
        t = 1;
        if (mesh->intersect({1,2,6},{0,0,-1},t,normal)) return 5;
    }
    // The ray hits the centroid. Check authored normals and a generated 90-degree crease.
    for (bool authored : {false,true}) {
        const auto file = "test_vertex_normals.obj";
        if (std::filesystem::exists(file)) return 19;
        std::ofstream(file) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
            << (authored ? "vn 0 0 1\nvn 0.6 0 0.8\nf 1//1 2//2 3//1\n"
                         : "f 1 2 3\nf 2 1 4\n");
        auto mesh = Mesh::load(file, {}, 1);
        std::filesystem::remove(file);
        if (!mesh) return 15;
        std::vector<Mesh::RasterVertex> verts;
        mesh->appendRasterVertices(verts, 0);
        Mesh::IndexedGeometry indexed;
        mesh->appendIndexed(indexed, 0);
        if (!matches(indexed, verts) || indexed.vertices.size() != (authored ? 3u : 4u)) return 21;
        Vec3 origin{}, expected{}, ng{}, ns{};
        for (int i = 0; i < 3; ++i) {
            const auto& v = verts[i];
            origin.x += v.position.x/3;
            origin.y += v.position.y/3;
            expected.x += v.normal.x;
            expected.y += v.normal.y;
            expected.z += v.normal.z;
        }
        origin.z = 2;
        float t = 10;
        if (!mesh->intersect(origin,{0,0,-1},t,ng,nullptr,&ns) || ng.z < 0.999f) return 16;
        if (authored ? std::abs(ns.x/ns.z-0.6f/2.8f)>1e-5f : ns.y < 0.1f) return 17;
        if (std::abs(ns.x/ns.z-expected.x/expected.z)>1e-5f ||
            std::abs(ns.y/ns.z-expected.y/expected.z)>1e-5f) return 18;
    }
    auto cube = Mesh::load(root/"OBJ/cube_usemtl.obj", {}, 1);
    if (!cube || cube->slots().size() != 3) return 11;
    std::vector<Mesh::RasterVertex> combined;
    cube->appendRasterVertices(combined, 0);
    const auto split = combined.size();
    cube->appendRasterVertices(combined, 3);
    if (combined.size() != 2 * split) return 12;
    Mesh::IndexedGeometry indexed;
    cube->appendIndexed(indexed, 0);
    cube->appendIndexed(indexed, 3);
    if (!matches(indexed, combined)) return 22;
    unsigned seen = 0;
    for (size_t i = 0; i < split; ++i) {
        const auto slot = combined[i].slot;
        if (slot >= 3 || combined[i + split].slot != slot + 3) return 13;
        seen |= 1u << slot;
    }
    if (seen != 7) return 14;
    return Mesh::load(root/"missing.ply",{},1) ? 6 : 0;
}
