#pragma once
#include <glm/glm.hpp>

// Single vertex format shared by the rasterizer, the ray tracer, and every
// importer (OBJ / FBX). Keeping one POD layout means no conversion between
// stages. The tangent w component stores bitangent handedness.
struct Vertex
{
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
    // Derived at geometry finalization. The patch layout reads both UVs as
    // one vec4. Ordinary draws still read only the original UV and normal.
    glm::vec2 displacementUV{};
    glm::vec4 tangent = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    glm::vec3 displacementNormal{};

    Vertex() = default;
    Vertex(glm::vec3 p, glm::vec3 n, glm::vec2 tex,
           glm::vec4 t = glm::vec4(1,0,0,1))
        : position(p), normal(n), uv(tex), displacementUV(tex), tangent(t), displacementNormal(n) {}
};
