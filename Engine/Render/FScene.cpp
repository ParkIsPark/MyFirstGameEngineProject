#include "FScene.h"
#include "FPrimitiveSceneProxy.h"
#include "RenderCommand.h"
#include "../Physics/UPrimitiveComponent.h"
#include "../Mesh/UMeshComponent.h"
#include <cmath>
#include <utility>
#include <cassert>

namespace {
glm::mat3 NormalTransform(const glm::mat4& transform) {
    const glm::mat3 model(transform);
    return std::abs(glm::determinant(model)) > 0.000001f ? glm::transpose(glm::inverse(model)) : glm::mat3(1.0f);
}
}
FScene::~FScene() {
    const auto release = [this] {
        assert(IsInRenderingThread());
        for (auto* proxy : Proxies) delete proxy;
        Proxies.clear();
    };
    if (IsRenderingThreadRunning() && IsInRenderingThread()) release();
    else { EnqueueRenderCommand("ReleaseSceneProxies", release); FlushRenderingCommands(); }
}
void FScene::AddPrimitive(UPrimitiveComponent* component) {
    assert(IsInGameThread());
    if (!component || component->SceneProxy) return;
    if (auto* mesh = dynamic_cast<UMeshComponent*>(component)) if (!mesh->IsVisible()) return;
    auto* proxy = component->CreateSceneProxy();
    if (!proxy) return;
    component->SceneProxy = proxy; component->RenderScene = this;
    const glm::mat4 transform = component->GetWorldMatrix();
    EnqueueRenderCommand("AddPrimitive", [this, proxy, transform] {
        assert(IsInRenderingThread());
        proxy->GetPrimitiveSceneInfo()->PackedIndex = static_cast<int32_t>(Proxies.size());
        if (auto* mesh = dynamic_cast<FMeshSceneProxy*>(proxy)) {
            const auto index = static_cast<std::uint32_t>(Proxies.size());
            mesh->DrawCommands = FMeshDrawCommandBuilder::Build(mesh->Snapshot, index);
            mesh->DrawCommandGeometryRevision = mesh->Snapshot.mesh ? mesh->Snapshot.mesh->GeometryRevision() : 0;
            mesh->DrawCommandsInitialized = true;
            mesh->DrawCommandRebuildUnreported = mesh->Snapshot.mesh != nullptr;
        }
        Proxies.push_back(proxy); PrimitiveTransforms.push_back(transform);
        PrevPrimitiveTransforms.push_back(transform); NormalTransforms.push_back(NormalTransform(transform)); ++stats_.adds;
    });
}
void FScene::RemovePrimitive(UPrimitiveComponent* component) {
    assert(IsInGameThread());
    if (!component || component->RenderScene != this || !component->SceneProxy) return;
    auto* proxy = component->SceneProxy; component->SceneProxy = nullptr; component->RenderScene = nullptr;
    EnqueueRenderCommand("RemovePrimitive", [this, proxy] {
        assert(IsInRenderingThread());
        const auto index = static_cast<size_t>(proxy->GetPrimitiveSceneInfo()->PackedIndex);
        const auto last = Proxies.size() - 1;
        if (index != last) {
            Proxies[index] = Proxies[last]; Proxies[index]->GetPrimitiveSceneInfo()->PackedIndex = static_cast<int32_t>(index);
            if (auto* mesh = dynamic_cast<FMeshSceneProxy*>(Proxies[index]))
                for (auto& command : mesh->DrawCommands) command.instanceSlot = static_cast<std::uint32_t>(index);
            PrimitiveTransforms[index] = PrimitiveTransforms[last]; PrevPrimitiveTransforms[index] = PrevPrimitiveTransforms[last]; NormalTransforms[index] = NormalTransforms[last];
        }
        Proxies.pop_back(); PrimitiveTransforms.pop_back(); PrevPrimitiveTransforms.pop_back(); NormalTransforms.pop_back();
        delete proxy; ++stats_.removes;
    });
}
void FScene::UpdatePrimitiveTransform(UPrimitiveComponent* component) {
    assert(IsInGameThread());
    if (!component || component->RenderScene != this || !component->SceneProxy) return;
    auto* proxy = component->SceneProxy; const glm::mat4 transform = component->GetWorldMatrix();
    EnqueueRenderCommand("UpdateTransform", [this, proxy, transform] {
        assert(IsInRenderingThread());
        const auto index = static_cast<size_t>(proxy->GetPrimitiveSceneInfo()->PackedIndex);
        PrevPrimitiveTransforms[index] = PrimitiveTransforms[index]; PrimitiveTransforms[index] = transform;
        NormalTransforms[index] = NormalTransform(transform); ++stats_.transformUpdates;
    });
}
void FScene::RecreatePrimitive(UPrimitiveComponent* component) {
    assert(IsInGameThread());
    if (!component || component->RenderScene != this) return;
    RemovePrimitive(component); AddPrimitive(component);
    EnqueueRenderCommand("RecreatePrimitive", [this] { assert(IsInRenderingThread()); ++stats_.renderStateRecreates; });
}
