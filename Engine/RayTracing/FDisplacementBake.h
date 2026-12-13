#pragma once

#include "Vertex.h"
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

struct FMaterialTexturePixels;
struct FRenderMeshInstance;

struct FDisplacementBakeKey
{
    struct FSlot
    {
        const FMaterialTexturePixels* pixels = nullptr;
        std::uint64_t sourceRevision = 0;
        int width = 0, height = 0;
        float magnitude = 0, center = 0;
        bool repeat = false;
        glm::vec2 tiling{1.f};
        bool operator==(const FSlot& other) const;
    };
    std::vector<FSlot> slots;
    glm::mat3 metric{1.f};
    bool Matches(const FDisplacementBakeKey& other) const;
};

struct FBakedGeometry
{
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices, slots;
    bool uniform = true;
};

// Local to a ray scene cache. Only Resolve borrows material state each frame.
// Stored pixel pointers are identity tokens, dereferenced only for a current bake.
class FDisplacementBake
{
public:
    static constexpr int PerMesh = 262144, Total = 524288;
    struct FRecipe
    {
        FDisplacementBakeKey key;
        std::uint64_t asset = 0, revision = 0;
        std::uint32_t id = 0;
        int displaced = 0, plain = 0, wanted = 1, level = 1;
        bool preview = false, used = false;
        int Count() const { return plain + displaced*level*level; }
    };
    void Begin();
    const FRecipe* Resolve(const FRenderMeshInstance& instance);
    FBakedGeometry Bake(const FRenderMeshInstance& instance, const FRecipe& recipe);
    void End();

private:
    struct FMip
    {
        int width, height;
        std::vector<unsigned char> red;
        float Sample(glm::vec2 uv) const;
    };
    using Pyramid = std::vector<FMip>;
    static Pyramid MakePyramid(const FMaterialTexturePixels& pixels);
    std::map<std::pair<const FMaterialTexturePixels*, std::uint64_t>, Pyramid> maps_;
    std::vector<FRecipe> recipes_;
    std::unordered_map<std::uint32_t, std::uint32_t> previous_, current_;
    std::uint32_t nextId_ = 1;
    int remaining_ = Total;
};
