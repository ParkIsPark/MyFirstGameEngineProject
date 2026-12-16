#include "UObjImporter.h"
#include "UMesh.h"
#include "MaterialShading.h"

#include <fstream>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <glm/glm.hpp>
#include <iostream>
#include <algorithm>
#include <filesystem>
#include <iomanip>

namespace {
std::string TrimObjReference(std::string text) {
    const auto first=text.find_first_not_of(" \t\r\n"), last=text.find_last_not_of(" \t\r\n");
    if (first==std::string::npos) return {};
    text=text.substr(first,last-first+1);
    if (text.size()>=2 && text.front()=='"' && text.back()=='"') text=text.substr(1,text.size()-2);
    return text;
}
std::filesystem::path ResolveObjReference(const std::filesystem::path& base, const std::string& text) {
    namespace fs = std::filesystem;
    fs::path utf8;
    try {
        utf8 = base / fs::u8path(text);
        std::error_code ec; if (fs::is_regular_file(utf8,ec) && !ec) return utf8;
    } catch (...) {}
    try {
        const fs::path legacy = base / fs::path(text);
        std::error_code ec; if (fs::is_regular_file(legacy,ec) && !ec) return legacy;
        if (utf8.empty()) return legacy;
    } catch (...) {}
    return utf8;
}
bool ObjReferenceExists(const std::filesystem::path& base, const std::string& text) {
    std::error_code ec; return std::filesystem::is_regular_file(ResolveObjReference(base,text),ec) && !ec;
}

}

std::vector<std::string> ParseObjMaterialReferences(const std::filesystem::path& base, const std::string& text)
{
    const auto whole=TrimObjReference(text);
    if (whole.empty()) return {};
    if (ObjReferenceExists(base,whole)) return {whole};
    std::vector<std::string> result; std::istringstream stream(text); std::string value;
    while (stream >> std::quoted(value)) if (!value.empty()) result.push_back(value);
    return result;
}

std::string ParseObjMapReference(const std::filesystem::path& base, const std::string& text)
{
    for (size_t start=0; start<text.size();) {
        const auto candidate=TrimObjReference(text.substr(start));
        if (!candidate.empty() && ObjReferenceExists(base,candidate)) return candidate;
        const auto space=text.find_first_of(" \t",start); if (space==std::string::npos) break;
        start=text.find_first_not_of(" \t",space); if (start==std::string::npos) break;
    }
    return TrimObjReference(text);
}

// ---------------------------------------------------------------------------
// Face-token parser. Walks the token character by character so it handles every
// "v", "v/vt", "v//vn", "v/vt/vn" form plus negative indices without splitting.
// ---------------------------------------------------------------------------
UObjImporter::IndexTriple
UObjImporter::ParseFaceToken(const std::string& tok, int np, int nt, int nn)
{
    int  parts[3] = { 0, 0, 0 };
    bool has[3]   = { false, false, false };
    int  field = 0, sign = 1, val = 0;
    bool reading = false;

    for (char c : tok)
    {
        if (c == '/')
        {
            if (reading) { parts[field] = sign * val; has[field] = true; }
            if (field < 2) ++field;
            sign = 1; val = 0; reading = false;
        }
        else if (c == '-') { sign = -1; }
        else if (c >= '0' && c <= '9') { val = val * 10 + (c - '0'); reading = true; }
    }
    if (reading) { parts[field] = sign * val; has[field] = true; }

    auto resolve = [](int idx, int size) -> int
    {
        if (idx == 0) return -1;
        return (idx > 0) ? (idx - 1) : (size + idx);   // negative = from the end
    };

    IndexTriple r;
    r.p = has[0] ? resolve(parts[0], np) : -1;
    r.t = has[1] ? resolve(parts[1], nt) : -1;
    r.n = has[2] ? resolve(parts[2], nn) : -1;
    return r;
}

namespace
{
    struct TripleHash
    {
        size_t operator()(const UObjImporter::IndexTriple& k) const
        {
            // mix the three indices (cheap 64-bit-ish hash)
            size_t h = static_cast<size_t>(k.p) * 73856093u;
            h ^= static_cast<size_t>(k.t) * 19349663u;
            h ^= static_cast<size_t>(k.n) * 83492791u;
            return h;
        }
    };
    struct TripleEq
    {
        bool operator()(const UObjImporter::IndexTriple& a,
                        const UObjImporter::IndexTriple& b) const
        {
            return a.p == b.p && a.t == b.t && a.n == b.n;
        }
    };

    // Parse a .mtl: each `newmtl` opens a block; Ka/Kd/Ks/Ns fill the Material.
    // map_Kd (texture) is recorded only as a path is not loaded here (GL upload
    // is a later concern). Missing file -> leaves `out` unchanged.
    void LoadMtl(const std::filesystem::path& path, std::unordered_map<std::string, Material>& out, const UObjImporter::ReferenceFilter& filter)
    {
        std::ifstream f(path);
        if (!f.is_open()) return;

        std::string line, cur;
        glm::vec3 kd(1.0f), ks(0.04f); float ns = 0.0f;
        auto finish = [&]() { if (!cur.empty()) FromPhong(out[cur], kd, ks, ns); };
        while (std::getline(f, line))
        {
            if (line.empty() || line[0] == '#') continue;
            std::istringstream iss(line);
            std::string tag; iss >> tag;

            if (tag == "newmtl") { finish(); iss >> cur; out[cur] = Material(); kd = glm::vec3(1.0f); ks = glm::vec3(0.04f); ns = 0.0f; }
            else if (cur.empty()) continue;
            else if (tag == "Ka") { glm::vec3 c(0.0f); iss >> c.x >> c.y >> c.z; (void)c; }
            else if (tag == "Kd") { glm::vec3 c(0.0f); iss >> c.x >> c.y >> c.z; kd = c; }
            else if (tag == "Ks") { glm::vec3 c(0.0f); iss >> c.x >> c.y >> c.z; ks = c; }
            else if (tag == "Ns") { float s = 0.0f; iss >> s; ns = s; }
            else if (tag == "map_Kd") {
                std::string name; std::getline(iss >> std::ws, name);
                try {
                    name = ParseObjMapReference(path.parent_path(), name);
                    if (!name.empty() && (!filter || filter(path.parent_path(),name))) out[cur].diffuseTexPath = ResolveObjReference(path.parent_path(), name).string();
                } catch (const std::exception& e) {
                    std::cerr << "OBJ: skipping texture reference that cannot be represented: " << e.what() << '\n';
                }
            }
        }
        finish();
    }

    void ComputeMissingNormals(UMesh& m, const std::vector<bool>& normalProvided)
    {
        std::vector<glm::vec3> accum(m.vertices.size(), glm::vec3(0.0f));
        for (size_t i = 0; i + 2 < m.indices.size(); i += 3)
        {
            const uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
            const glm::vec3 e1 = m.vertices[b].position - m.vertices[a].position;
            const glm::vec3 e2 = m.vertices[c].position - m.vertices[a].position;
            const glm::vec3 fn = glm::cross(e1, e2);
            accum[a] += fn; accum[b] += fn; accum[c] += fn;
        }
        for (size_t i = 0; i < m.vertices.size(); ++i)
            if (!normalProvided[i])
                m.vertices[i].normal = (glm::length(accum[i]) > 1e-8f)
                    ? glm::normalize(accum[i]) : glm::vec3(0, 1, 0);
    }
}

bool NormalizeImportedWinding(UMesh& mesh, const std::vector<bool>& normalProvided)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        const glm::vec3 face = glm::cross(mesh.vertices[b].position - mesh.vertices[a].position,
                                          mesh.vertices[c].position - mesh.vertices[a].position);
        if (glm::length(face) <= 1e-8f) continue;
        const glm::vec3 direction = glm::normalize(face);
        for (auto index : {a, b, c}) {
            if (index < normalProvided.size() && normalProvided[index] && glm::length(mesh.vertices[index].normal) > 1e-8f) {
                sum += glm::dot(direction, glm::normalize(mesh.vertices[index].normal));
                ++count;
            }
        }
    }
    if (!count || sum >= 0.0) return false;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
        std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
    std::clog << "Importer: reversed triangle winding to match file normals\n";
    return true;
}

UMesh* UObjImporter::Load(const char* path)
{
    if (!path) return nullptr;
    std::ifstream f(path);
    if (!f.is_open()) return nullptr;

    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<glm::vec3> normals;

    UMesh* mesh = new UMesh();
    std::unordered_map<IndexTriple, uint32_t, TripleHash, TripleEq> cache;
    std::vector<bool> normalProvided;

    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream iss(line);
        std::string tag;
        iss >> tag;

        if (tag == "v")
        {
            glm::vec3 p(0.0f); iss >> p.x >> p.y >> p.z;
            positions.push_back(p);
        }
        else if (tag == "vt")
        {
            glm::vec2 t(0.0f); iss >> t.x >> t.y;
            uvs.push_back(t);
        }
        else if (tag == "vn")
        {
            glm::vec3 n(0.0f); iss >> n.x >> n.y >> n.z;
            normals.push_back(n);
        }
        else if (tag == "f")
        {
            std::vector<uint32_t> faceIdx;
            std::string tok;
            while (iss >> tok)
            {
                const IndexTriple it = ParseFaceToken(
                    tok, static_cast<int>(positions.size()),
                         static_cast<int>(uvs.size()),
                         static_cast<int>(normals.size()));
                if (it.p < 0 || it.p >= static_cast<int>(positions.size()))
                    continue;                                    // skip malformed vertex

                auto found = cache.find(it);
                uint32_t vidx;
                if (found != cache.end())
                {
                    vidx = found->second;
                }
                else
                {
                    Vertex v;
                    v.position = positions[it.p];
                    v.uv       = (it.t >= 0 && it.t < (int)uvs.size())     ? uvs[it.t]     : glm::vec2(0.0f);
                    v.normal   = (it.n >= 0 && it.n < (int)normals.size()) ? normals[it.n] : glm::vec3(0.0f);
                    vidx = static_cast<uint32_t>(mesh->vertices.size());
                    mesh->vertices.push_back(v);
                    normalProvided.push_back(it.n >= 0 && it.n < (int)normals.size());
                    cache[it] = vidx;
                }
                faceIdx.push_back(vidx);
            }
            // fan triangulation: (0,1,2), (0,2,3), (0,3,4), ...
            for (size_t i = 1; i + 1 < faceIdx.size(); ++i)
            {
                mesh->indices.push_back(faceIdx[0]);
                mesh->indices.push_back(faceIdx[i]);
                mesh->indices.push_back(faceIdx[i + 1]);
            }
        }
        // mtllib / usemtl / o / g / s : ignored in this phase
    }

    NormalizeImportedWinding(*mesh, normalProvided);
    ComputeMissingNormals(*mesh, normalProvided);

    if (!mesh->vertices.empty() || !mesh->indices.empty()) {
        mesh->GenerateTangents();
        mesh->FinalizeGeometry();
    }

    return mesh;
}

// ---------------------------------------------------------------------------
// Material-aware load: split faces into one UMesh per active usemtl group.
// ---------------------------------------------------------------------------
std::vector<UMesh*> UObjImporter::LoadMulti(const char* path, const ReferenceFilter& filter)
{
    if (!path) return {};
    std::ifstream f(path);
    if (!f.is_open()) return {};

    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<glm::vec3> normals;
    std::unordered_map<std::string, Material> matMap;
    const std::filesystem::path baseDir = std::filesystem::path(path).parent_path();

    struct Group
    {
        std::string mat;
        UMesh*      mesh;
        std::unordered_map<IndexTriple, uint32_t, TripleHash, TripleEq> cache;
        std::vector<bool> normalProvided;
    };
    std::vector<Group> groups;

    auto getGroup = [&](const std::string& mat) -> Group&
    {
        for (Group& g : groups) if (g.mat == mat) return g;
        groups.push_back(Group{ mat, new UMesh(), {}, {} });
        return groups.back();
    };

    std::string curMat;     // "" until the first usemtl

    std::string line;
    while (std::getline(f, line))
    {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream iss(line);
        std::string tag; iss >> tag;

        if      (tag == "v")  { glm::vec3 p(0.0f); iss >> p.x >> p.y >> p.z; positions.push_back(p); }
        else if (tag == "vt") { glm::vec2 t(0.0f); iss >> t.x >> t.y;        uvs.push_back(t); }
        else if (tag == "vn") { glm::vec3 n(0.0f); iss >> n.x >> n.y >> n.z; normals.push_back(n); }
        else if (tag == "mtllib") { std::string names; std::getline(iss >> std::ws,names); for (const auto& mtl:ParseObjMaterialReferences(baseDir,names)) if (!filter || filter(baseDir,mtl)) LoadMtl(ResolveObjReference(baseDir,mtl), matMap,filter); }
        else if (tag == "usemtl") { iss >> curMat; }
        else if (tag == "f")
        {
            Group& g = getGroup(curMat);
            std::vector<uint32_t> faceIdx;
            std::string tok;
            while (iss >> tok)
            {
                const IndexTriple it = ParseFaceToken(
                    tok, (int)positions.size(), (int)uvs.size(), (int)normals.size());
                if (it.p < 0 || it.p >= (int)positions.size()) continue;

                auto found = g.cache.find(it);
                uint32_t vidx;
                if (found != g.cache.end()) { vidx = found->second; }
                else
                {
                    Vertex v;
                    v.position = positions[it.p];
                    v.uv       = (it.t >= 0 && it.t < (int)uvs.size())     ? uvs[it.t]     : glm::vec2(0.0f);
                    v.normal   = (it.n >= 0 && it.n < (int)normals.size()) ? normals[it.n] : glm::vec3(0.0f);
                    vidx = (uint32_t)g.mesh->vertices.size();
                    g.mesh->vertices.push_back(v);
                    g.normalProvided.push_back(it.n >= 0 && it.n < (int)normals.size());
                    g.cache[it] = vidx;
                }
                faceIdx.push_back(vidx);
            }
            for (size_t i = 1; i + 1 < faceIdx.size(); ++i)
            {
                g.mesh->indices.push_back(faceIdx[0]);
                g.mesh->indices.push_back(faceIdx[i]);
                g.mesh->indices.push_back(faceIdx[i + 1]);
            }
        }
    }

    std::vector<UMesh*> out;
    out.reserve(groups.size());
    for (Group& g : groups)
    {
        auto it = matMap.find(g.mat);
        if (it != matMap.end()) g.mesh->material = it->second;
        NormalizeImportedWinding(*g.mesh, g.normalProvided);
        ComputeMissingNormals(*g.mesh, g.normalProvided);
        if (!g.mesh->vertices.empty() || !g.mesh->indices.empty()) {
            g.mesh->GenerateTangents();
            g.mesh->FinalizeGeometry();
        }
        out.push_back(g.mesh);
    }
    return out;
}
