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
    glm::vec4 tangent = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
};
