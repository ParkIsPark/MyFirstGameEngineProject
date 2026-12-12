#include "UFbxImporter.h"
#include "UMesh.h"
#include "MaterialShading.h"
#include "UObjImporter.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <utility>
#include <glm/glm.hpp>

#define ASSIMP_DLL              // consume Assimp as a DLL (ASSIMP_API = dllimport)
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/material.h>

namespace
{
    void ConvertMaterial(const aiMaterial* am, Material& out)
    {
        aiColor4D base;
        ai_real metallic = out.metallic;
        ai_real roughness = out.roughness;
        const bool hasBaseColor = am->Get(AI_MATKEY_BASE_COLOR, base) == AI_SUCCESS;
        const bool hasMetallic = am->Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS;
        const bool hasRoughness = am->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS;
        if (hasBaseColor || hasMetallic || hasRoughness) {
            // One workflow per material. Missing PBR values keep the engine defaults.
            if (hasBaseColor) out.baseColor = glm::clamp(glm::vec3(base.r, base.g, base.b), 0.0f, 1.0f);
            if (hasMetallic) out.metallic = glm::clamp(static_cast<float>(metallic), 0.0f, 1.0f);
            if (hasRoughness) out.roughness = glm::clamp(static_cast<float>(roughness), 0.0f, 1.0f);
        } else {
            aiColor3D c;
            glm::vec3 kd(1.0f), ks(0.0f);
            ai_real shininess = 0.0f;
            if (am->Get(AI_MATKEY_COLOR_DIFFUSE, c) == AI_SUCCESS) kd = glm::vec3(c.r, c.g, c.b);
            if (am->Get(AI_MATKEY_COLOR_SPECULAR, c) == AI_SUCCESS) ks = glm::vec3(c.r, c.g, c.b);
            am->Get(AI_MATKEY_SHININESS, shininess);
            FromPhong(out, kd, ks, static_cast<float>(shininess));
        }
        aiColor3D emissive;
        if (am->Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS) {
            ai_real intensity = 1.0f;
            am->Get(AI_MATKEY_EMISSIVE_INTENSITY, intensity);
            out.emissive = glm::max(glm::vec3(emissive.r, emissive.g, emissive.b), 0.0f) *
                std::max(static_cast<float>(intensity), 0.0f);
        }
        // map_Kd texture path resolution / stb_image upload is a later concern.
    }

    UMesh* ConvertMesh(const aiMesh* m, const aiScene* sc,
                       const UFbxImporter::LoadOptions& opt)
    {
        UMesh* mesh = new UMesh();
        mesh->vertices.reserve(m->mNumVertices);

        const bool hasUV = m->mTextureCoords[0] != nullptr;
        for (unsigned v = 0; v < m->mNumVertices; ++v)
        {
            Vertex vx;
            vx.position = glm::vec3(m->mVertices[v].x, m->mVertices[v].y, m->mVertices[v].z) * opt.globalScale;
            if (opt.swapYZ) { std::swap(vx.position.y, vx.position.z); vx.position.z = -vx.position.z; }

            vx.normal = m->HasNormals()
                ? glm::vec3(m->mNormals[v].x, m->mNormals[v].y, m->mNormals[v].z)
                : glm::vec3(0, 1, 0);
            if (opt.swapYZ) { std::swap(vx.normal.y, vx.normal.z); vx.normal.z = -vx.normal.z; }

            vx.uv = hasUV
                ? glm::vec2(m->mTextureCoords[0][v].x, m->mTextureCoords[0][v].y)
                : glm::vec2(0.0f);

            mesh->vertices.push_back(vx);
        }

        mesh->indices.reserve(static_cast<size_t>(m->mNumFaces) * 3);
        for (unsigned f = 0; f < m->mNumFaces; ++f)
        {
            const aiFace& face = m->mFaces[f];
            if (face.mNumIndices != 3) continue;          // post-Triangulate: always 3
            mesh->indices.push_back(face.mIndices[0]);
            mesh->indices.push_back(face.mIndices[1]);
            mesh->indices.push_back(face.mIndices[2]);
        }

        const bool hasFileNormals = m->HasNormals();
        NormalizeImportedWinding(*mesh, std::vector<bool>(mesh->vertices.size(), hasFileNormals));
        if (!hasFileNormals) {
            std::vector<glm::vec3> normals(mesh->vertices.size(), glm::vec3(0.0f));
            for (std::size_t i = 0; i + 2 < mesh->indices.size(); i += 3) {
                const auto a = mesh->indices[i], b = mesh->indices[i + 1], c = mesh->indices[i + 2];
                const auto face = glm::cross(mesh->vertices[b].position - mesh->vertices[a].position,
                                             mesh->vertices[c].position - mesh->vertices[a].position);
                normals[a] += face; normals[b] += face; normals[c] += face;
            }
            for (std::size_t i = 0; i < normals.size(); ++i)
                mesh->vertices[i].normal = glm::length(normals[i]) > 1e-8f ? glm::normalize(normals[i]) : glm::vec3(0, 1, 0);
        }

        if (m->mMaterialIndex < sc->mNumMaterials)
            ConvertMaterial(sc->mMaterials[m->mMaterialIndex], mesh->material);

        if (!mesh->vertices.empty() || !mesh->indices.empty()) {
            mesh->GenerateTangents();
            if (m->HasTangentsAndBitangents()) {
                for (unsigned i = 0; i < m->mNumVertices; ++i) {
                    glm::vec3 t(m->mTangents[i].x, m->mTangents[i].y, m->mTangents[i].z);
                    glm::vec3 b(m->mBitangents[i].x, m->mBitangents[i].y, m->mBitangents[i].z);
                    if (opt.swapYZ) { std::swap(t.y, t.z); t.z = -t.z; std::swap(b.y, b.z); b.z = -b.z; }
                    const glm::vec3 normal = mesh->vertices[i].normal;
                    const float n2 = glm::dot(normal, normal);
                    const float b2 = glm::dot(b, b);
                    if (!std::isfinite(n2) || n2 < 1e-20f || !std::isfinite(b2) || b2 < 1e-20f) continue;
                    const glm::vec3 n = glm::normalize(normal);
                    t -= n * glm::dot(n, t);
                    const float t2 = glm::dot(t, t);
                    if (!std::isfinite(t2) || t2 < 1e-20f) continue;
                    t = glm::normalize(t);
                    mesh->vertices[i].tangent = glm::vec4(t, glm::dot(glm::cross(n, t), b) < 0.f ? -1.f : 1.f);
                }
            }
            mesh->FinalizeGeometry();
        }

        return mesh;
    }
}

std::vector<UMesh*> UFbxImporter::Load(const char* path, const LoadOptions& opt)
{
    if (!path) return {};

    Assimp::Importer importer;
    unsigned flags = aiProcess_Triangulate
                   | aiProcess_CalcTangentSpace
                   | aiProcess_JoinIdenticalVertices
                   | aiProcess_GlobalScale
                   | aiProcess_PreTransformVertices;
    if (opt.flipUV) flags |= aiProcess_FlipUVs;

    const aiScene* sc = importer.ReadFile(path, flags);
    if (!sc || (sc->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !sc->mRootNode)
    {
        std::cerr << "UFbxImporter: failed to load '" << path << "': "
                  << importer.GetErrorString() << "\n";
        return {};
    }

    std::vector<UMesh*> out;
    out.reserve(sc->mNumMeshes);
    for (unsigned i = 0; i < sc->mNumMeshes; ++i)
        out.push_back(ConvertMesh(sc->mMeshes[i], sc, opt));
    return out;
}

std::vector<UMesh*> UFbxImporter::Load(const char* path)
{
    return Load(path, LoadOptions{});
}
