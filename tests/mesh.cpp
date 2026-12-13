#include "../src/mesh.h"
#include <iostream>
#include <cmath>

int main()
{
    using namespace waltzkin;
    const std::filesystem::path root = "assimp-6.0.4/test/models";
    for (auto file : {"FBX/box.fbx", "OBJ/box.obj", "glTF2/BoxTextured-glTF/BoxTextured.gltf",
                      "glTF2/BoxTextured-glTF-Binary/BoxTextured.glb", "PLY/cube.ply"}) {
        auto mesh = Mesh::load(root / file, {1,2,3}, 1);
        std::cout << file << " triangles " << (mesh ? mesh->triangleCount() : 0) << '\n';
        if (!mesh || mesh->triangleCount()<4) return 1;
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
    return Mesh::load(root/"missing.ply",{},1) ? 6 : 0;
}
