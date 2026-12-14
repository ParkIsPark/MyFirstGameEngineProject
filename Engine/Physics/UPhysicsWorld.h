#pragma once
#include <glm/glm.hpp>
#include <memory>
#include <vector>

class UScene;
class AActor;
class UShapeComponent;
struct FPhysicsTransformGraph;
struct FPhysicsBodyState {
    AActor* actor = nullptr;
    UShapeComponent* component = nullptr;
    std::shared_ptr<FPhysicsTransformGraph> transforms;
    size_t rootNode = 0, shapeNode = 0;
    int shape = 0;
    bool dynamic = false, gravity = false, grounded = false;
    float mass = 0, restitution = 0, friction = 0;
    glm::vec3 position{0.f}, relative{0.f}, center{0.f}, extent{0.f}, velocity{0.f}, force{0.f};
};
struct FPhysicsStepParams {
    glm::vec3 gravity{0.f, -9.8f, 0.f};
    bool enableFloor = false;
    float floorY = 0.f;
};
struct FPhysicsContact { size_t first, second; };
class UPhysicsWorld {
public:
    glm::vec3 gravity = glm::vec3(0.f, -9.8f, 0.f);
    bool enableFloor = false;
    float floorY = 0.f;
    void Tick(float dt, UScene& scene);
    std::vector<FPhysicsBodyState> GatherBodies(UScene& scene);
    static void Step(std::vector<FPhysicsBodyState>& bodies, float dt, const FPhysicsStepParams& params, std::vector<FPhysicsContact>* contacts = nullptr);
    void ApplyResults(UScene& scene, const std::vector<FPhysicsBodyState>& bodies);
    FPhysicsStepParams StepParams() const { return {gravity, enableFloor, floorY}; }
};
