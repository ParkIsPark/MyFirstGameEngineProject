#include "UPhysicsWorld.h"
#include "UShapeComponent.h"
#include "UBoxComponent.h"
#include "USphereComponent.h"
#include "../Core/UScene.h"
#include "../World/AActor.h"
#include <algorithm>
#include <functional>
#include <unordered_map>

struct FPhysicsTransformGraph {
    struct Node { glm::mat4 local{1.f}, world{1.f}; int parent = -1; };
    std::vector<Node> nodes;
};
namespace {
void Move(std::vector<FPhysicsBodyState>& bodies, FPhysicsBodyState& b, glm::vec3 displacement) {
    auto& nodes = b.transforms->nodes;
    auto& root = nodes[b.rootNode];
    if (root.parent >= 0) displacement = glm::vec3(glm::inverse(nodes[root.parent].world) * glm::vec4(displacement, 0.f));
    b.relative += displacement;
    root.local[3] = glm::vec4(b.relative, 1.f);
    for (auto& node : nodes)
        node.world = node.parent >= 0 ? nodes[node.parent].world * node.local : node.local;
    for (auto& body : bodies) {
        body.position = glm::vec3(nodes[body.rootNode].world[3]);
        body.center = glm::vec3(nodes[body.shapeNode].world[3]);
    }
}
glm::vec3 Half(const FPhysicsBodyState& b) {
    return ((b.center + b.extent) - (b.center - b.extent)) * .5f;
}
float Restitution(const FPhysicsBodyState& a, const FPhysicsBodyState& b) {
    if (a.dynamic && b.dynamic) return glm::min(a.restitution,b.restitution);
    return a.dynamic ? a.restitution : b.restitution;
}
void Impulse(std::vector<FPhysicsBodyState>& bodies, FPhysicsBodyState& a, FPhysicsBodyState& b, const glm::vec3& normal, float depth, float restitution) {
    const float ma = a.dynamic ? a.mass : 0.f, mb = b.dynamic ? b.mass : 0.f, total = ma + mb;
    if (total < 1e-6f) return;
    if (a.dynamic) Move(bodies, a, normal * depth * (b.dynamic ? mb / total : 1.f));
    if (b.dynamic) Move(bodies, b, -normal * depth * (a.dynamic ? ma / total : 1.f));
    if (normal.y > .5f && a.dynamic) a.grounded = true;
    if (normal.y < -.5f && b.dynamic) b.grounded = true;
    glm::vec3 va = a.dynamic ? a.velocity : glm::vec3(0.f), vb = b.dynamic ? b.velocity : glm::vec3(0.f);
    float relative = glm::dot(va-vb, normal);
    if (relative > 0.f) return;
    float ia = a.dynamic ? 1.f/ma : 0.f, ib = b.dynamic ? 1.f/mb : 0.f;
    float j = -(1.f+restitution)*relative/(ia+ib);
    if (a.dynamic) a.velocity += normal*(j*ia);
    if (b.dynamic) b.velocity -= normal*(j*ib);
}
bool BoxBox(std::vector<FPhysicsBodyState>& bodies, FPhysicsBodyState& a, FPhysicsBodyState& b) {
    const glm::vec3 d=a.center-b.center, over=(Half(a)+Half(b))-glm::abs(d);
    if (over.x<=0 || over.y<=0 || over.z<=0) return false;
    glm::vec3 normal; float depth;
    if (over.x<over.y && over.x<over.z) { depth=over.x; normal={d.x>0?1.f:-1.f,0,0}; }
    else if (over.y<over.z) { depth=over.y; normal={0,d.y>0?1.f:-1.f,0}; }
    else { depth=over.z; normal={0,0,d.z>0?1.f:-1.f}; }
    Impulse(bodies,a,b,normal,depth,Restitution(a,b));
    auto friction=[](FPhysicsBodyState& body,const glm::vec3& n) {
        if (!body.dynamic) return;
        auto& vel=body.velocity; vel -= n*glm::dot(vel,n)*0.f;
        glm::vec3 tang=vel-glm::dot(vel,n)*n; vel-=tang*body.friction*.016f;
    };
    friction(a,normal); friction(b,-normal);
    return true;
}
bool SphereBox(std::vector<FPhysicsBodyState>& bodies, FPhysicsBodyState& sphere, FPhysicsBodyState& box) {
    float radius=Half(sphere).x; glm::vec3 half=Half(box);
    glm::vec3 local=sphere.center-box.center, closest=glm::clamp(local,-half,half), diff=local-closest;
    float distSq=glm::dot(diff,diff); if (distSq>=radius*radius) return false;
    float dist=glm::sqrt(distSq), depth=radius-dist; glm::vec3 normal;
    if (dist<1e-4f) {
        glm::vec3 over=half-glm::abs(local);
        if (over.x<over.y && over.x<over.z) { normal={local.x>0?1.f:-1.f,0,0}; depth=over.x; }
        else if (over.y<over.z) { normal={0,local.y>0?1.f:-1.f,0}; depth=over.y; }
        else { normal={0,0,local.z>0?1.f:-1.f}; depth=over.z; }
    } else normal=diff/dist;
    Impulse(bodies,sphere,box,normal,depth,Restitution(sphere,box));
    return true;
}
bool SphereSphere(std::vector<FPhysicsBodyState>& bodies, FPhysicsBodyState& a,FPhysicsBodyState& b) {
    glm::vec3 diff=a.center-b.center; float dist=glm::length(diff), minDist=Half(a).x+Half(b).x;
    if (dist>=minDist || dist<1e-4f) return false;
    Impulse(bodies,a,b,diff/dist,minDist-dist,Restitution(a,b));
    return true;
}
}
std::vector<FPhysicsBodyState> UPhysicsWorld::GatherBodies(UScene& scene) {
    std::vector<FPhysicsBodyState> bodies;
    auto transforms = std::make_shared<FPhysicsTransformGraph>();
    std::unordered_map<USceneComponent*, size_t> indices;
    std::function<size_t(USceneComponent*)> addNode = [&](USceneComponent* component) {
        auto found = indices.find(component);
        if (found != indices.end()) return found->second;
        int parent = component->attachParent ? static_cast<int>(addNode(component->attachParent)) : -1;
        size_t index = transforms->nodes.size();
        transforms->nodes.push_back({component->GetRelativeMatrix(), component->GetWorldMatrix(), parent});
        indices.emplace(component, index);
        return index;
    };
    for (AActor* actor : scene.Actors) {
        auto* p=actor->physics; if (!p) continue;
        FPhysicsBodyState b; b.actor=actor; b.component=p; b.transforms=transforms;
        b.rootNode=addNode(actor->RootComponent); b.shapeNode=addNode(p);
        b.shape=static_cast<int>(p->GetShape()); b.dynamic=!p->IsStatic();
        b.gravity=p->bAffectedByGravity; b.mass=p->mass; b.restitution=p->restitution; b.friction=p->friction;
        b.velocity=p->velocity; b.force=p->force; b.grounded=p->isGrounded;
        b.position=actor->GetActorLocation(); b.relative=actor->RootComponent->relLocation; b.center=p->WorldCenter();
        const auto& m=p->GetWorldMatrix();
        if (auto* box=dynamic_cast<UBoxComponent*>(p))
            b.extent=glm::abs(glm::vec3(m[0]))*box->halfExtents.x + glm::abs(glm::vec3(m[1]))*box->halfExtents.y + glm::abs(glm::vec3(m[2]))*box->halfExtents.z;
        else if (auto* sphere=dynamic_cast<USphereComponent*>(p)) {
            float scale=glm::max(glm::length(glm::vec3(m[0])),glm::max(glm::length(glm::vec3(m[1])),glm::length(glm::vec3(m[2]))));
            b.extent=glm::vec3(sphere->radius*scale);
        }
        bodies.push_back(b);
    }
    return bodies;
}
void UPhysicsWorld::Step(std::vector<FPhysicsBodyState>& bodies,float dt,const FPhysicsStepParams& params,std::vector<FPhysicsContact>* contacts) {
    for (auto& b : bodies) if (b.dynamic) {
        if (b.gravity) b.force += params.gravity*b.mass;
        glm::vec3 acceleration=b.force/b.mass; b.velocity+=acceleration*dt;
        Move(bodies,b,b.velocity*dt); b.force=glm::vec3(0.f); b.grounded=false;
    }
    for (size_t i=0;i<bodies.size();++i) for (size_t j=i+1;j<bodies.size();++j) {
        auto& a=bodies[i]; auto& b=bodies[j]; if (!a.dynamic && !b.dynamic) continue;
        const int sphere=static_cast<int>(EShape::Sphere), box=static_cast<int>(EShape::Box);
        bool hit = false;
        if (a.shape==sphere && b.shape==sphere) hit=SphereSphere(bodies,a,b);
        else if (a.shape==box && b.shape==box) hit=BoxBox(bodies,a,b);
        else if (a.shape==sphere && b.shape==box) hit=SphereBox(bodies,a,b);
        else if (a.shape==box && b.shape==sphere) hit=SphereBox(bodies,b,a);
        if (hit && contacts) contacts->push_back({i,j});
    }
    if (params.enableFloor) for (auto& b : bodies) if (b.dynamic &&
        (b.shape==static_cast<int>(EShape::Sphere) || b.shape==static_cast<int>(EShape::Box))) {
        float bottom=b.position.y-(b.shape==static_cast<int>(EShape::Sphere) ? Half(b).x : Half(b).y);
        if (bottom>=params.floorY) continue;
        Move(bodies,b,glm::vec3(0.f,params.floorY-bottom,0.f)); b.grounded=true;
        if (b.velocity.y<0.f) b.velocity.y*=-b.restitution;
        b.velocity.x*=1.f-b.friction; b.velocity.z*=1.f-b.friction;
    }
}
void UPhysicsWorld::ApplyResults(UScene& scene,const std::vector<FPhysicsBodyState>& bodies) {
    for (const auto& b : bodies) if (b.dynamic &&
        std::find(scene.Actors.begin(),scene.Actors.end(),b.actor)!=scene.Actors.end()) {
        auto* p=b.actor->physics; if (p != b.component || b.actor->RootComponent != p) continue;
        b.actor->RootComponent->SetRelativeLocation(b.relative);
        p->velocity=b.velocity; p->force=b.force; p->isGrounded=b.grounded;
    }
}
void UPhysicsWorld::Tick(float dt,UScene& scene) {
    auto bodies=GatherBodies(scene); Step(bodies,dt,StepParams()); ApplyResults(scene,bodies);
}
