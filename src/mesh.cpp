#include "mesh.h"
#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <string_view>

namespace waltzkin {
namespace {
float axis(Vec3 v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 scale(Vec3 v, float s) { return {v.x*s, v.y*s, v.z*s}; }
Vec3 cross3(Vec3 a, Vec3 b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
float dot3(Vec3 a, Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3 unitOr(Vec3 v, Vec3 fallback)
{
    const float length2 = dot3(v,v);
    return length2 > 1e-12f && std::isfinite(length2) ? scale(v,1.f/std::sqrt(length2)) : fallback;
}
void expand(Vec3& lo, Vec3& hi, Vec3 p)
{
    lo = {std::min(lo.x,p.x), std::min(lo.y,p.y), std::min(lo.z,p.z)};
    hi = {std::max(hi.x,p.x), std::max(hi.y,p.y), std::max(hi.z,p.z)};
}
constexpr float inf = std::numeric_limits<float>::infinity();
}

std::shared_ptr<const Mesh> Mesh::load(const std::filesystem::path& file, Vec3 center, float radius)
{
    Assimp::Importer importer;
    // Assimp defaults to unrestricted smoothing when vertex normals are missing.
    const auto scene = importer.ReadFile(file.u8string(), aiProcess_Triangulate |
        aiProcess_PreTransformVertices | aiProcess_GenSmoothNormals | aiProcess_ValidateDataStructure);
    if (!scene) return {};
    auto mesh = std::make_shared<Mesh>();
    Vec3 lo{inf,inf,inf}, hi{-inf,-inf,-inf};
    std::vector<unsigned> slots(scene->mNumMaterials, UINT32_MAX);
    for (unsigned m=0; m<scene->mNumMeshes; ++m) {
        const auto& part = *scene->mMeshes[m];
        if (!(part.mPrimitiveTypes & aiPrimitiveType_TRIANGLE)) continue;
        const unsigned index = part.mMaterialIndex;
        if (index >= scene->mNumMaterials) return {};
        auto& slot = slots[index];
        if (slot == UINT32_MAX) {
            // Only the source binding survives import. Shading comes from Waltzkin.
            std::string name = scene->mMaterials[index]->GetName().C_Str();
            if (name.empty() || name == AI_DEFAULT_MATERIAL_NAME) name = "Default";
            const auto base = name;
            for (unsigned suffix = 2; std::find(mesh->names.begin(), mesh->names.end(), name) != mesh->names.end(); ++suffix)
                name = base + "_" + std::to_string(suffix);
            slot = static_cast<unsigned>(mesh->names.size());
            mesh->names.push_back(name);
        }
        auto point = [&](unsigned i) {
            const auto& p = part.mVertices[i];
            return Vec3{p.x,p.y,p.z};
        };
        for (unsigned f=0; f<part.mNumFaces; ++f) {
            const auto& face = part.mFaces[f];
            if (face.mNumIndices != 3) continue;
            const auto* idx = face.mIndices;
            Triangle tri{point(idx[0]),point(idx[1]),point(idx[2]),{},slot};
            if (part.HasNormals()) {
                for (unsigned j = 0; j < 3; ++j) {
                    const auto& n = part.mNormals[idx[j]];
                    tri.normals[j] = {n.x,n.y,n.z};
                }
            }
            for (auto p : {tri.a,tri.b,tri.c}) {
                if (!std::isfinite(dot3(p,p))) return {};
                expand(lo,hi,p);
            }
            mesh->triangles.push_back(tri);
        }
    }
    if (mesh->triangles.empty()) return {};
    const auto pivot = sub(hi,scale(sub(hi,lo),0.5f));
    float extent = 0;
    for (auto& tri : mesh->triangles)
        for (auto p : {tri.a,tri.b,tri.c}) {
            const auto d = sub(p,pivot);
            extent = std::max(extent,dot3(d,d));
        }
    if (!(extent > 0 && std::isfinite(extent))) return {};
    const float factor = radius / std::sqrt(extent);
    auto& tris = mesh->triangles;
    for (auto& tri : tris) {
        for (auto p : {&tri.a,&tri.b,&tri.c}) *p = sub(center,scale(sub(pivot,*p),factor));
        const auto n = cross3(sub(tri.b,tri.a),sub(tri.c,tri.a));
        const float length = std::sqrt(dot3(n,n));
        if (length > 0) tri.normal = scale(n,1.f/length);
        for (auto& vertex : tri.normals) {
            vertex = unitOr(vertex, tri.normal);
            if (dot3(vertex,tri.normal) < 0) vertex = scale(vertex,-1);
        }
    }
    tris.erase(std::remove_if(tris.begin(),tris.end(),[](const Triangle& t) {
        return !(dot3(t.normal,t.normal)>0);
    }),tris.end());
    if (tris.empty() || tris.size()>UINT32_MAX/2) return {};
    mesh->build(0,static_cast<unsigned>(tris.size()));
    return mesh;
}

void Mesh::appendIndexed(IndexedGeometry& out, unsigned firstSlot) const
{
    // Keep triangle order for SV_PrimitiveID. Only merge exact attributes within this mesh.
    static_assert(sizeof(SharedVertex) == 28);
    std::unordered_map<std::string_view, unsigned> lookup;
    // Keys point into the vector. Reserve the worst case before inserting any views.
    out.vertices.reserve(out.vertices.size() + 3 * triangles.size());
    for (const auto& tri : triangles) {
        out.faces.push_back(tri.normal);
        unsigned corner = 0;
        for (auto p : {tri.a, tri.b, tri.c}) {
            const auto id = static_cast<unsigned>(out.vertices.size());
            out.vertices.push_back({p, tri.normals[corner++], firstSlot + tri.slot});
            const std::string_view key(reinterpret_cast<const char*>(&out.vertices.back()), sizeof(SharedVertex));
            auto entry = lookup.try_emplace(key, id);
            if (!entry.second) out.vertices.pop_back();
            out.indices.push_back(entry.first->second);
        }
    }
}

// Benchmark heuristic: retain coarse BVH locality, then grow vertex-sharing
// groups inside each window. The group sizes are not hardware guarantees.
void Mesh::IndexedGeometry::clusterTriangles()
{
    constexpr unsigned window = 256, budget = 64;
    std::vector<unsigned char> used(vertices.size());
    for (size_t base = 0; base < faces.size(); base += window) {
        const unsigned n = static_cast<unsigned>(std::min<size_t>(window, faces.size() - base));
        unsigned ids[3 * window], touched[budget];
        Vec3 normals[window];
        bool emitted[window]{};
        unsigned active = 0;
        auto clear = [&] { while (active) used[touched[--active]] = 0; };
        for (unsigned i = 0; i < n;) {
            unsigned best = n, reuse = 0;
            for (unsigned j = 0; j < n; ++j) {
                if (emitted[j]) continue;
                const auto *v = indices.data() + 3 * (base + j);
                const unsigned score = used[v[0]] + used[v[1]] + used[v[2]];
                if (active + 3 - score > budget) continue;
                if (best == n || score > reuse) {
                    best = j;
                    reuse = score;
                    if (!active || score == 3) break;
                }
            }
            if (best == n) {
                clear();
                continue;
            }
            emitted[best] = true;
            for (unsigned k = 0; k < 3; ++k) {
                const unsigned id = indices[3 * (base + best) + k];
                if (!used[id]) {
                    touched[active++] = id;
                    used[id] = 1;
                }
                ids[3 * i + k] = id;
            }
            normals[i++] = faces[base + best];
        }
        clear();
        std::copy_n(ids, 3 * n, indices.begin() + 3 * base);
        std::copy_n(normals, n, faces.begin() + base);
    }
}

void Mesh::appendRasterVertices(std::vector<RasterVertex>& vertices, unsigned firstSlot) const
{
    for (const auto& tri : triangles) {
        unsigned corner = 0;
        for (auto p : {tri.a, tri.b, tri.c})
            vertices.push_back({p, tri.normals[corner++], tri.normal, firstSlot + tri.slot});
    }
}

unsigned Mesh::build(unsigned start, unsigned count)
{
    Node node{{inf,inf,inf},{-inf,-inf,-inf},start,count,0};
    for (unsigned i=start; i<start+count; ++i) {
        const auto& t = triangles[i];
        for (auto p : {t.a,t.b,t.c}) expand(node.low,node.high,p);
    }
    const auto index = static_cast<unsigned>(nodes.size());
    nodes.push_back(node);
    if (count>6) {
        const auto d = sub(node.high,node.low);
        const int k = d.x>d.y ? (d.x>d.z ? 0 : 2) : (d.y>d.z ? 1 : 2);
        auto key = [k](const Triangle& t) { return axis(t.a,k)+axis(t.b,k)+axis(t.c,k); };
        auto first = triangles.begin()+start;
        std::nth_element(first,first+count/2,first+count,[&](const Triangle& a,const Triangle& b) {
            return key(a)<key(b);
        });
        build(start,count/2);
        const unsigned right = build(start+count/2,count-count/2);
        nodes[index].right = right;
    }
    return index;
}

bool Mesh::intersect(Vec3 origin, Vec3 direction, float& distance, Vec3& normal, unsigned* slot, Vec3* shading, unsigned* triangleId) const
{
    // Median splits bound depth by the bit width of the triangle count.
    unsigned stack[34]{}, top = 1;
    bool hit = false;
    while (top) {
        const unsigned index = stack[--top];
        const auto& node = nodes[index];
        float nearT = 0, farT = distance;
        for (int k=0; k<3; ++k) {
            const float o = axis(origin,k), d = axis(direction,k);
            const float lo = axis(node.low,k), hi = axis(node.high,k);
            if (d==0) {
                if (o<lo || o>hi) farT = -1;
                continue;
            }
            const float a = (lo-o)/d, b = (hi-o)/d;
            nearT = std::max(nearT,std::min(a,b));
            farT = std::min(farT,std::max(a,b));
        }
        if (nearT>farT) continue;
        if (node.right) {
            stack[top++] = node.right;
            stack[top++] = index+1;
            continue;
        }
        for (unsigned i=node.start; i<node.start+node.count; ++i) {
            const auto& tri = triangles[i];
            const auto e = sub(tri.b,tri.a), f = sub(tri.c,tri.a);
            const auto p = cross3(direction,f);
            const float det = dot3(e,p);
            if (det==0) continue;
            const auto s = sub(origin,tri.a);
            const float u = dot3(s,p)/det;
            if (u<0 || u>1) continue;
            const auto q = cross3(s,e);
            const float v = dot3(direction,q)/det;
            if (v<0 || u+v>1) continue;
            const float t = dot3(f,q)/det;
            if (!(t>0 && t<distance)) continue;
            distance = t;
            if (slot) *slot = tri.slot;
            if (triangleId) *triangleId = i;
            const float side = dot3(tri.normal,direction)>0 ? -1.f : 1.f;
            normal = scale(tri.normal,side);
            if (shading) {
                const auto& n = tri.normals;
                const float w = 1.f-u-v;
                const auto ns = unitOr({side*(w*n[0].x+u*n[1].x+v*n[2].x),
                                        side*(w*n[0].y+u*n[1].y+v*n[2].y),
                                        side*(w*n[0].z+u*n[1].z+v*n[2].z)}, normal);
                *shading = dot3(ns,direction) < 0 ? ns : normal;
            }
            hit = true;
        }
    }
    return hit;
}
}
