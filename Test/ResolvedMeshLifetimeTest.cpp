// Run with Test/RunStandaloneTests.ps1 -Name ResolvedMeshLifetimeTest.
#include "UMesh.h"
#include "UMeshComponent.h"
#include "FRenderScene.h"
#include "UWorld.h"
#include "AActor.h"
#include <cassert>
#include <filesystem>
#include <memory>
#include <vector>

int main() {
    const auto path = std::filesystem::temp_directory_path() / "resolved-mesh-lifetime-test.mesh";
    auto source = std::unique_ptr<UMesh>(UMesh::GenerateCube({1.f, 1.f, 1.f}));
    assert(source && source->SaveBinary(path.string().c_str()));
    const auto ref = path.string();
    std::weak_ptr<UMesh> old;
    {
        UMeshComponent first;
        first.mesh = UMesh::Resolve(ref);
        assert(first.mesh && first.mesh.Owner());
        old = first.mesh.Owner();
        FRenderMeshInstance snapshot = MakeRenderMeshSnapshot(first);
        for (int i = 0; i < 40; ++i) {
            UMesh::InvalidateResolved(ref);
            UMeshComponent current;
            current.mesh = UMesh::Resolve(ref);
            assert(current.mesh && current.mesh.Owner() && current.mesh != first.mesh);
            assert(first.mesh->triangleCount() > 0);
            if (i != 39) {
                std::weak_ptr<UMesh> retired = current.mesh.Owner();
                UMesh::InvalidateResolved(ref);
                current.mesh = nullptr;
                assert(retired.expired());
            }
        }
        first.mesh = nullptr;
        assert(!old.expired()); // The render snapshot still borrows the geometry.
        snapshot = {};
        assert(old.expired());
    }
    UMesh::InvalidateResolved(ref);
    std::weak_ptr<UMesh> worldMesh;
    {
        UWorld world;
        auto* actor = new AActor();
        auto* component = new UMeshComponent();
        component->mesh = UMesh::Resolve(ref);
        worldMesh = component->mesh.Owner();
        actor->SetMesh(component);
        world.Spawn(actor);
        UMesh::InvalidateResolved(ref);
        assert(!worldMesh.expired());
    }
    assert(worldMesh.expired());
    std::filesystem::remove(path);
}
